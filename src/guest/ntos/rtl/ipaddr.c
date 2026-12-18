#include "../ntos.h"

/*
 * the text forms of ip addresses, as the rtl of windows reads and writes them. the readers stop at the first character
 * that cannot continue an address and hand it back as the terminator; the writers return the end of what they wrote.
 */
#define STATUS_INVALID_PARAMETER_ ((NTSTATUS)0xC000000DL)

typedef struct {
    UCHAR Bytes[4];
} IPV4;
typedef struct {
    UCHAR Bytes[16];
} IPV6;

static int digit(WCHAR c, int base)
{
    int d = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : c >= L'A' && c <= L'F' ? c - L'A' + 10 : 99;
    return d < base ? d : -1;
}

/*
 * strict: four decimal parts of at most 255. otherwise as inet_addr reads: one to four parts, each decimal, octal
 * with a leading 0 or hex with 0x, the last filling the bytes the others left.
 */
static NTSTATUS parse_ipv4(const WCHAR *s, BOOLEAN strict, const WCHAR **end, IPV4 *out)
{
    ULONG parts[4];
    ULONG count = 0;
    for (;;) {
        int base = 10;
        if (s[0] == L'0' && (s[1] == L'x' || s[1] == L'X')) {
            base = 16;
            s += 2;
        } else if (s[0] == L'0' && digit(s[1], 10) >= 0) {
            base = 8;
            s++;
        }
        /* a strict address has no prefix, and fails right after one. */
        if (strict && base != 10) {
            *end = s;
            return STATUS_INVALID_PARAMETER_;
        }
        const WCHAR *start = s;
        ULONG64 value = 0;
        int d;
        while ((d = digit(*s, base)) >= 0) {
            value = value * base + d;
            if (value > 0xFFFFFFFFull) {
                *end = s;
                return STATUS_INVALID_PARAMETER_;
            }
            s++;
        }
        if (s == start && base != 8) {
            /* an empty part before a dot fails past the dot. */
            *end = *s == L'.' ? s + 1 : s;
            return STATUS_INVALID_PARAMETER_;
        }
        parts[count++] = (ULONG)value;
        if (*s != L'.')
            break;
        if (count == 4) {
            *end = s;
            return STATUS_INVALID_PARAMETER_;
        }
        s++;
    }
    *end = s;
    if (strict && count != 4)
        return STATUS_INVALID_PARAMETER_;
    for (ULONG i = 0; i + 1 < count; i++)
        if (parts[i] > 255)
            return STATUS_INVALID_PARAMETER_;
    ULONG last = parts[count - 1];
    if (count > 1 && (ULONG64)last >> (8 * (5 - count)))
        return STATUS_INVALID_PARAMETER_;
    ULONG address = 0;
    for (ULONG i = 0; i + 1 < count; i++)
        address |= parts[i] << (24 - 8 * i);
    address |= last;
    out->Bytes[0] = (UCHAR)(address >> 24);
    out->Bytes[1] = (UCHAR)(address >> 16);
    out->Bytes[2] = (UCHAR)(address >> 8);
    out->Bytes[3] = (UCHAR)address;
    return STATUS_SUCCESS;
}

/* groups of up to four hex digits, one :: for a run of zero groups, an ipv4 address in the last two. */
static NTSTATUS parse_ipv6(const WCHAR *s, const WCHAR **end, IPV6 *out)
{
    USHORT groups[8];
    int count = 0, gap = -1;
    if (s[0] == L':' && s[1] == L':') {
        gap = 0;
        s += 2;
    }
    while (count < 8) {
        const WCHAR *start = s;
        ULONG value = 0;
        int d, n = 0;
        while ((d = digit(*s, 16)) >= 0 && n < 4) {
            value = value * 16 + d;
            s++, n++;
        }
        if (!n)
            break;
        if (*s == L'.' && count <= 6) {
            IPV4 v4;
            const WCHAR *after;
            if (!NT_SUCCESS(parse_ipv4(start, TRUE, &after, &v4))) {
                *end = after;
                return STATUS_INVALID_PARAMETER_;
            }
            groups[count++] = (USHORT)(v4.Bytes[0] << 8 | v4.Bytes[1]);
            groups[count++] = (USHORT)(v4.Bytes[2] << 8 | v4.Bytes[3]);
            s = after;
            break;
        }
        if (digit(*s, 16) >= 0) {
            *end = start;
            return STATUS_INVALID_PARAMETER_;
        }
        groups[count++] = (USHORT)value;
        if (*s != L':')
            break;
        if (s[1] == L':') {
            /* a second :: ends the address. */
            if (gap >= 0)
                break;
            gap = count;
            s += 2;
            continue;
        }
        if (count == 8)
            break;
        s++;
    }
    *end = s;
    if ((gap < 0 && count != 8) || (gap >= 0 && count > 7))
        return STATUS_INVALID_PARAMETER_;
    USHORT full[8] = {};
    if (gap < 0) {
        memcpy(full, groups, sizeof(full));
    } else {
        memcpy(full, groups, gap * sizeof(USHORT));
        memcpy(full + 8 - (count - gap), groups + gap, (count - gap) * sizeof(USHORT));
    }
    for (int i = 0; i < 8; i++) {
        out->Bytes[2 * i] = (UCHAR)(full[i] >> 8);
        out->Bytes[2 * i + 1] = (UCHAR)full[i];
    }
    return STATUS_SUCCESS;
}

static PWSTR put(PWSTR p, PCWSTR text)
{
    while (*text)
        *p++ = *text++;
    *p = 0;
    return p;
}

static PWSTR put_number(PWSTR p, ULONG value, int base)
{
    WCHAR digits[12];
    int n = 0;
    do {
        digits[n++] = L"0123456789abcdef"[value % base];
        value /= base;
    } while (value);
    while (n)
        *p++ = digits[--n];
    *p = 0;
    return p;
}

static PWSTR format_ipv4(PWSTR p, const IPV4 *a)
{
    for (int i = 0; i < 4; i++) {
        if (i)
            *p++ = L'.';
        p = put_number(p, a->Bytes[i], 10);
    }
    return p;
}

/*
 * the longest run of two or more zero groups, the first of equal ones, written as ::. the forms that carry an ipv4
 * address end with it in dotted form: mapped, translated, compatible past ::1, and isatap.
 */
static PWSTR format_ipv6(PWSTR p, const IPV6 *a)
{
    USHORT g[8];
    for (int i = 0; i < 8; i++)
        g[i] = (USHORT)(a->Bytes[2 * i] << 8 | a->Bytes[2 * i + 1]);
    int words = 8;
    BOOLEAN zero5 = !g[0] && !g[1] && !g[2] && !g[3] && !g[4];
    if ((zero5 && (g[5] == 0xFFFF || (!g[5] && g[6]))) || (zero5 && g[5] == 0 && g[6] == 0xFFFF) ||
        (!g[0] && !g[1] && !g[2] && !g[3] && g[4] == 0xFFFF && !g[5]) || ((g[4] & 0xFDFF) == 0 && g[5] == 0x5EFE))
        words = 6;
    int best = -1, best_length = 1;
    for (int i = 0; i < words;) {
        if (g[i]) {
            i++;
            continue;
        }
        int j = i;
        while (j < words && !g[j])
            j++;
        if (j - i > best_length) {
            best = i;
            best_length = j - i;
        }
        i = j;
    }
    for (int i = 0; i < words; i++) {
        if (i == best) {
            *p++ = L':';
            if (!i)
                *p++ = L':';
            i += best_length - 1;
            continue;
        }
        p = put_number(p, g[i], 16);
        if (i < words - 1)
            *p++ = L':';
    }
    if (words == 6) {
        if (best + best_length != 6)
            *p++ = L':';
        p = format_ipv4(p, (const IPV4 *)(a->Bytes + 12));
    }
    *p = 0;
    return p;
}

/* ---------------------------------------------------------------- wide forms */

NTSTATUS NTAPI RtlIpv4StringToAddressW(PCWSTR s, BOOLEAN strict, PCWSTR *terminator, IPV4 *address)
{
    return parse_ipv4(s, strict, terminator, address);
}

/* a port after a colon, network order. */
static BOOLEAN parse_port(PCWSTR s, PUSHORT port)
{
    ULONG value = 0;
    int base = 10;
    if (s[0] == L'0' && (s[1] == L'x' || s[1] == L'X'))
        base = 16, s += 2;
    else if (s[0] == L'0' && s[1])
        base = 8, s++;
    if (!*s)
        return FALSE;
    for (; *s; s++) {
        int d = digit(*s, base);
        if (d < 0 || (value = value * base + d) > 0xFFFF)
            return FALSE;
    }
    *port = (USHORT)(value >> 8 | (value & 0xFF) << 8);
    return TRUE;
}

NTSTATUS NTAPI RtlIpv4StringToAddressExW(PCWSTR s, BOOLEAN strict, IPV4 *address, PUSHORT port)
{
    if (!s || !address || !port)
        return STATUS_INVALID_PARAMETER_;
    PCWSTR end;
    NTSTATUS status = parse_ipv4(s, strict, &end, address);
    if (!NT_SUCCESS(status))
        return status;
    *port = 0;
    if (*end == L':')
        return parse_port(end + 1, port) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER_;
    return *end ? STATUS_INVALID_PARAMETER_ : STATUS_SUCCESS;
}

PWSTR NTAPI RtlIpv4AddressToStringW(const IPV4 *address, PWSTR s)
{
    return format_ipv4(s, address);
}

NTSTATUS NTAPI RtlIpv4AddressToStringExW(const IPV4 *address, USHORT port, PWSTR s, PULONG length)
{
    if (!address || !length)
        return STATUS_INVALID_PARAMETER_;
    WCHAR text[32];
    PWSTR p = format_ipv4(text, address);
    if (port) {
        *p++ = L':';
        p = put_number(p, (USHORT)(port >> 8 | port << 8), 10);
    }
    ULONG need = (ULONG)(p - text) + 1;
    if (!s || *length < need) {
        *length = need;
        return STATUS_INVALID_PARAMETER_;
    }
    memcpy(s, text, need * sizeof(WCHAR));
    *length = need;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlIpv6StringToAddressW(PCWSTR s, PCWSTR *terminator, IPV6 *address)
{
    return parse_ipv6(s, terminator, address);
}

/* "[address%scope]:port", the brackets only with a port, the scope a decimal number. */
NTSTATUS NTAPI RtlIpv6StringToAddressExW(PCWSTR s, IPV6 *address, PULONG scope, PUSHORT port)
{
    if (!s || !address || !scope || !port)
        return STATUS_INVALID_PARAMETER_;
    BOOLEAN bracket = *s == L'[';
    PCWSTR end;
    NTSTATUS status = parse_ipv6(s + bracket, &end, address);
    if (!NT_SUCCESS(status))
        return status;
    *scope = 0;
    *port = 0;
    if (*end == L'%') {
        ULONG value = 0;
        PCWSTR start = ++end;
        while (digit(*end, 10) >= 0)
            value = value * 10 + digit(*end++, 10);
        if (end == start)
            return STATUS_INVALID_PARAMETER_;
        *scope = value;
    }
    if (bracket) {
        if (*end++ != L']')
            return STATUS_INVALID_PARAMETER_;
        if (*end == L':')
            return parse_port(end + 1, port) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER_;
    }
    return *end ? STATUS_INVALID_PARAMETER_ : STATUS_SUCCESS;
}

PWSTR NTAPI RtlIpv6AddressToStringW(const IPV6 *address, PWSTR s)
{
    return format_ipv6(s, address);
}

NTSTATUS NTAPI RtlIpv6AddressToStringExW(const IPV6 *address, ULONG scope, USHORT port, PWSTR s, PULONG length)
{
    if (!address || !length)
        return STATUS_INVALID_PARAMETER_;
    WCHAR text[72];
    PWSTR p = text;
    if (port)
        *p++ = L'[';
    p = format_ipv6(p, address);
    if (scope) {
        *p++ = L'%';
        p = put_number(p, scope, 10);
    }
    if (port) {
        p = put(p, L"]:");
        p = put_number(p, (USHORT)(port >> 8 | port << 8), 10);
    }
    ULONG need = (ULONG)(p - text) + 1;
    if (!s || *length < need) {
        *length = need;
        return STATUS_INVALID_PARAMETER_;
    }
    memcpy(s, text, need * sizeof(WCHAR));
    *length = need;
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- ansi forms, through the wide ones */

static void widen(PCSTR s, PWSTR out, ULONG chars)
{
    ULONG i = 0;
    for (; s[i] && i + 1 < chars; i++)
        out[i] = (UCHAR)s[i];
    out[i] = 0;
}

static void narrow(PCWSTR s, PSTR out)
{
    while ((*out++ = (CHAR)*s++))
        ;
}

NTSTATUS NTAPI RtlIpv4StringToAddressA(PCSTR s, BOOLEAN strict, PCSTR *terminator, IPV4 *address)
{
    WCHAR wide[64];
    widen(s, wide, RTL_NUMBER_OF(wide));
    PCWSTR end;
    NTSTATUS status = parse_ipv4(wide, strict, &end, address);
    *terminator = s + (end - wide);
    return status;
}

NTSTATUS NTAPI RtlIpv4StringToAddressExA(PCSTR s, BOOLEAN strict, IPV4 *address, PUSHORT port)
{
    if (!s)
        return STATUS_INVALID_PARAMETER_;
    WCHAR wide[64];
    widen(s, wide, RTL_NUMBER_OF(wide));
    return RtlIpv4StringToAddressExW(wide, strict, address, port);
}

PSTR NTAPI RtlIpv4AddressToStringA(const IPV4 *address, PSTR s)
{
    WCHAR wide[32];
    PWSTR end = format_ipv4(wide, address);
    narrow(wide, s);
    return s + (end - wide);
}

NTSTATUS NTAPI RtlIpv4AddressToStringExA(const IPV4 *address, USHORT port, PSTR s, PULONG length)
{
    WCHAR wide[32];
    ULONG n = RTL_NUMBER_OF(wide);
    NTSTATUS status = RtlIpv4AddressToStringExW(address, port, wide, &n);
    if (!NT_SUCCESS(status) || !s || *length < n) {
        *length = n;
        return NT_SUCCESS(status) ? STATUS_INVALID_PARAMETER_ : status;
    }
    narrow(wide, s);
    *length = n;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlIpv6StringToAddressA(PCSTR s, PCSTR *terminator, IPV6 *address)
{
    WCHAR wide[96];
    widen(s, wide, RTL_NUMBER_OF(wide));
    PCWSTR end;
    NTSTATUS status = parse_ipv6(wide, &end, address);
    *terminator = s + (end - wide);
    return status;
}

NTSTATUS NTAPI RtlIpv6StringToAddressExA(PCSTR s, IPV6 *address, PULONG scope, PUSHORT port)
{
    if (!s)
        return STATUS_INVALID_PARAMETER_;
    WCHAR wide[96];
    widen(s, wide, RTL_NUMBER_OF(wide));
    return RtlIpv6StringToAddressExW(wide, address, scope, port);
}

PSTR NTAPI RtlIpv6AddressToStringA(const IPV6 *address, PSTR s)
{
    WCHAR wide[48];
    PWSTR end = format_ipv6(wide, address);
    narrow(wide, s);
    return s + (end - wide);
}

NTSTATUS NTAPI RtlIpv6AddressToStringExA(const IPV6 *address, ULONG scope, USHORT port, PSTR s, PULONG length)
{
    WCHAR wide[72];
    ULONG n = RTL_NUMBER_OF(wide);
    NTSTATUS status = RtlIpv6AddressToStringExW(address, scope, port, wide, &n);
    if (!NT_SUCCESS(status) || !s || *length < n) {
        *length = n;
        return NT_SUCCESS(status) ? STATUS_INVALID_PARAMETER_ : status;
    }
    narrow(wide, s);
    *length = n;
    return STATUS_SUCCESS;
}

typedef struct _ETH_ADDR {
  UCHAR Byte[6];
} ETH_ADDR;

static const CHAR eth_hex[] = "0123456789ABCDEF";

PSTR NTAPI RtlEthernetAddressToStringA(const ETH_ADDR *addr, PSTR s)
{
  PSTR p = s;

  for (int i = 0; i < 6; i++) {
    if (i) {
      *p++ = '-';
    }
    *p++ = eth_hex[addr->Byte[i] >> 4];
    *p++ = eth_hex[addr->Byte[i] & 0x0F];
  }
  *p = 0;
  return p;
}

PWSTR NTAPI RtlEthernetAddressToStringW(const ETH_ADDR *addr, PWSTR s)
{
  PWSTR p = s;

  for (int i = 0; i < 6; i++) {
    if (i) {
      *p++ = L'-';
    }
    *p++ = (WCHAR)eth_hex[addr->Byte[i] >> 4];
    *p++ = (WCHAR)eth_hex[addr->Byte[i] & 0x0F];
  }
  *p = 0;
  return p;
}

static NTSTATUS parse_ethernet(const WCHAR *s, const WCHAR **end, ETH_ADDR *out)
{
  UCHAR bytes[6];
  WCHAR sep = 0;

  for (int i = 0; i < 6; i++) {
    int hi = digit(*s, 16);
    if (hi < 0) {
      *end = s;
      return STATUS_INVALID_PARAMETER_;
    }
    s++;

    int lo = digit(*s, 16);
    if (lo >= 0) {
      bytes[i] = (UCHAR)((hi << 4) | lo);
      s++;
    }
    else {
      bytes[i] = (UCHAR)hi;
    }

    if (i < 5) {
      if (*s == L'-' || *s == L':') {
        if (!sep) {
          sep = *s;
        }
        else if (*s != sep) {
          *end = s;
          return STATUS_INVALID_PARAMETER_;
        }
        s++;
      }
      else if (sep || digit(*s, 16) < 0) {
        *end = s;
        return STATUS_INVALID_PARAMETER_;
      }
    }
  }

  *end = s;
  memcpy(out->Byte, bytes, sizeof(bytes));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlEthernetStringToAddressW(PCWSTR s, PCWSTR *terminator,
                                           ETH_ADDR *addr)
{
  if (!s || !terminator || !addr) {
    return STATUS_INVALID_PARAMETER_;
  }

  return parse_ethernet(s, terminator, addr);
}

NTSTATUS NTAPI RtlEthernetStringToAddressA(PCSTR s, PCSTR *terminator,
                                           ETH_ADDR *addr)
{
  if (!s || !terminator || !addr) {
    return STATUS_INVALID_PARAMETER_;
  }

  WCHAR wide[32];
  widen(s, wide, RTL_NUMBER_OF(wide));
  PCWSTR end;
  NTSTATUS status = parse_ethernet(wide, &end, addr);
  *terminator = s + (end - wide);
  return status;
}
