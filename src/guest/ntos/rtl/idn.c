#include "../ntos.h"

/*
 * internationalized domain names for the kernel: xn-- labels decoded from rfc 3492 punycode, and the nameprep mapping
 * of a name. the compatibility composition windows applies in both needs normalization tables the kernel does not
 * carry, so a name it would change is kept as it is.
 */
#define IDN_WORK 1024
#define STATUS_INVALID_IDN_NORMALIZATION_ ((NTSTATUS)0xC0000716L)

enum { BASE = 36, TMIN = 1, TMAX = 26, SKEW = 38, DAMP = 700, INITIAL_BIAS = 72, INITIAL_N = 128 };

static ULONG adapt(ULONG delta, ULONG points, BOOLEAN first)
{
    delta = first ? delta / DAMP : delta / 2;
    delta += delta / points;
    ULONG k = 0;
    while (delta > ((BASE - TMIN) * TMAX) / 2) {
        delta /= BASE - TMIN;
        k += BASE;
    }
    return k + (BASE - TMIN + 1) * delta / (delta + SKEW);
}

static LONG digit_value(WCHAR c)
{
    if (c >= L'0' && c <= L'9')
        return c - L'0' + 26;
    if (c >= L'a' && c <= L'z')
        return c - L'a';
    if (c >= L'A' && c <= L'Z')
        return c - L'A';
    return -1;
}

/* the label after xn-- in utf-16, the code points worked out in cp; -1 when it is no punycode or too long. */
static LONG punycode_decode(const WCHAR *in, LONG length, WCHAR *out, LONG room, ULONG *cp)
{
    LONG count = 0, basic = 0;
    for (LONG i = 0; i < length; i++)
        if (in[i] == L'-')
            basic = i;
    for (LONG i = 0; i < basic; i++) {
        if (in[i] >= 0x80 || count >= IDN_WORK)
            return -1;
        cp[count++] = in[i];
    }
    ULONG n = INITIAL_N, i = 0, bias = INITIAL_BIAS;
    for (LONG at = basic ? basic + 1 : 0; at < length; count++) {
        ULONG old = i, w = 1;
        for (ULONG k = BASE;; k += BASE) {
            if (at >= length)
                return -1;
            LONG d = digit_value(in[at++]);
            if (d < 0 || (ULONG)d > (0xFFFFFFFFu - i) / w)
                return -1;
            i += (ULONG)d * w;
            ULONG t = k <= bias ? TMIN : k >= bias + TMAX ? TMAX : k - bias;
            if ((ULONG)d < t)
                break;
            if (w > 0xFFFFFFFFu / (BASE - t))
                return -1;
            w *= BASE - t;
        }
        bias = adapt(i - old, (ULONG)count + 1, old == 0);
        if (i / ((ULONG)count + 1) > 0xFFFFFFFFu - n)
            return -1;
        n += i / ((ULONG)count + 1);
        i %= (ULONG)count + 1;
        if (n < 0x80 || n > 0x10FFFF || (n >= 0xD800 && n < 0xE000) || count >= IDN_WORK)
            return -1;
        memmove(cp + i + 1, cp + i, (SIZE_T)(count - (LONG)i) * sizeof(ULONG));
        cp[i++] = n;
    }
    LONG written = 0;
    for (LONG j = 0; j < count; j++) {
        ULONG c = cp[j];
        LONG units = c >= 0x10000 ? 2 : 1;
        if (written + units > room)
            return -1;
        if (units == 2) {
            c -= 0x10000;
            out[written++] = (WCHAR)(0xD800 + (c >> 10));
            out[written++] = (WCHAR)(0xDC00 + (c & 0x3FF));
        } else {
            out[written++] = (WCHAR)c;
        }
    }
    return written;
}

static BOOLEAN is_dot(WCHAR c)
{
    return c == L'.' || c == 0x3002 || c == 0xFF0E || c == 0xFF61;
}

/* the length of the source without its terminator, which the result keeps when the source had it. */
static NTSTATUS source_of(ULONG flags, PCWSTR source, LONG length, PLONG chars, PBOOLEAN terminated, PWSTR out,
                          PLONG out_length)
{
    if (!source || !out_length || *out_length < 0 || length < -1 || (*out_length > 0 && !out) || (flags & ~0xFu))
        return STATUS_INVALID_PARAMETER;
    if (length == -1) {
        SIZE_T n = 0;
        while (n < 0x203 && source[n])
            n++;
        if (n == 0x203)
            return STATUS_INVALID_IDN_NORMALIZATION_;
        length = (LONG)n + 1;
    }
    *terminated = length > 0 && !source[length - 1];
    *chars = *terminated ? length - 1 : length;
    return STATUS_SUCCESS;
}

static NTSTATUS finish(const WCHAR *result, LONG length, BOOLEAN terminated, PWSTR out, PLONG out_length)
{
    LONG total = length + (terminated ? 1 : 0);
    if (out && *out_length) {
        if (total > *out_length)
            return STATUS_BUFFER_TOO_SMALL;
        memcpy(out, result, (SIZE_T)length * sizeof(WCHAR));
        if (terminated)
            out[length] = 0;
    }
    *out_length = total;
    return STATUS_SUCCESS;
}

static BOOLEAN std3_ascii(const WCHAR *s, LONG n)
{
    for (LONG i = 0; i < n; i++) {
        WCHAR c = s[i];
        if (c < 0x80 && !((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') ||
                          c == L'-' || is_dot(c)))
            return FALSE;
    }
    return TRUE;
}

/*
 * each xn-- label as the unicode it encodes, its letters in lower case as windows decodes them, the other labels as
 * they are. a label that does not decode, or an empty one but the last, fails the name; an address keeps what comes
 * before its last at sign. on failure the length is left as it was.
 */
NTSTATUS NTAPI RtlIdnToUnicode(ULONG flags, PCWSTR source, LONG length, PWSTR out, PLONG out_length)
{
    LONG chars;
    BOOLEAN terminated;
    NTSTATUS status = source_of(flags, source, length, &chars, &terminated, out, out_length);
    if (!NT_SUCCESS(status))
        return status;
    PWSTR result = ExAllocatePool2(POOL_FLAG_PAGED, IDN_WORK * (sizeof(WCHAR) + sizeof(ULONG)), KI_TAG('I', 'd', 'n', 'E'));
    if (!result)
        return STATUS_NO_MEMORY;
    ULONG *cp = (ULONG *)(result + IDN_WORK);
    LONG at = 0, start = 0;
    if (flags & 4) {
        for (LONG i = chars - 1; i >= 0; i--)
            if (source[i] == L'@') {
                start = i + 1;
                break;
            }
        if (start > IDN_WORK / 2)
            status = STATUS_INVALID_IDN_NORMALIZATION_;
        else
            memcpy(result, source, (SIZE_T)start * sizeof(WCHAR));
        at = start;
    }
    if ((flags & 2) && !std3_ascii(source + start, chars - start))
        status = STATUS_INVALID_IDN_NORMALIZATION_;
    for (LONG i = start; i <= chars && NT_SUCCESS(status); i++) {
        if (i < chars && !is_dot(source[i]))
            continue;
        const WCHAR *label = source + start;
        LONG n = i - start;
        if (!n && !(i == chars && start > 0)) {
            status = STATUS_INVALID_IDN_NORMALIZATION_;
            break;
        }
        if (n > 4 && (label[0] | 32) == L'x' && (label[1] | 32) == L'n' && label[2] == L'-' && label[3] == L'-') {
            LONG decoded = punycode_decode(label + 4, n - 4, result + at, IDN_WORK - at, cp);
            if (decoded < 0) {
                status = STATUS_INVALID_IDN_NORMALIZATION_;
                break;
            }
            for (LONG k = 0; k < decoded; k++)
                if (result[at + k] >= L'A' && result[at + k] <= L'Z')
                    result[at + k] += 32;
            at += decoded;
        } else if (at + n <= IDN_WORK) {
            memcpy(result + at, label, (SIZE_T)n * sizeof(WCHAR));
            at += n;
        } else {
            status = STATUS_INVALID_IDN_NORMALIZATION_;
        }
        if (i < chars && NT_SUCCESS(status)) {
            if (at >= IDN_WORK)
                status = STATUS_INVALID_IDN_NORMALIZATION_;
            else
                result[at++] = source[i];
        }
        start = i + 1;
    }
    if (NT_SUCCESS(status))
        status = finish(result, at, terminated, out, out_length);
    ExFreePool(result);
    return status;
}

/*
 * the nameprep mapping: a name all of ascii stays as it is, one with other characters goes to lower case with every
 * dot a full stop. with the std3 rules only letters, digits and hyphens may be ascii. a failure tells no length.
 */
NTSTATUS NTAPI RtlIdnToNameprepUnicode(ULONG flags, PCWSTR source, LONG length, PWSTR out, PLONG out_length)
{
    LONG chars;
    BOOLEAN terminated;
    NTSTATUS status = source_of(flags, source, length, &chars, &terminated, out, out_length);
    if (!NT_SUCCESS(status))
        return status;
    if (!chars || chars > 255 || ((flags & 2) && !std3_ascii(source, chars))) {
        *out_length = 0;
        return STATUS_INVALID_IDN_NORMALIZATION_;
    }
    WCHAR result[256];
    BOOLEAN ascii = TRUE;
    for (LONG i = 0; i < chars; i++)
        ascii = ascii && source[i] < 0x80;
    for (LONG i = 0; i < chars; i++)
        result[i] = ascii ? source[i] : is_dot(source[i]) ? L'.' : RtlDowncaseUnicodeChar(source[i]);
    return finish(result, chars, terminated, out, out_length);
}

static WCHAR digit_char(ULONG d)
{
    return (WCHAR)(d < 26 ? L'a' + d : L'0' + d - 26);
}

/* a utf-16 label as punycode; -1 when it does not fit. */
static LONG punycode_encode(const WCHAR *label, LONG length, WCHAR *out, LONG room, ULONG *cp)
{
    LONG count = 0;
    for (LONG i = 0; i < length && count < IDN_WORK; i++) {
        ULONG c = label[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < length && label[i + 1] >= 0xDC00 && label[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (label[++i] - 0xDC00);
        cp[count++] = c;
    }
    LONG at = 0;
    for (LONG i = 0; i < count; i++) {
        if (cp[i] < 0x80) {
            if (at >= room)
                return -1;
            out[at++] = (WCHAR)cp[i];
        }
    }
    ULONG basic = (ULONG)at, handled = basic;
    if (basic) {
        if (at >= room)
            return -1;
        out[at++] = L'-';
    }
    ULONG n = INITIAL_N, delta = 0, bias = INITIAL_BIAS;
    while (handled < (ULONG)count) {
        ULONG m = 0xFFFFFFFFu;
        for (LONG i = 0; i < count; i++)
            if (cp[i] >= n && cp[i] < m)
                m = cp[i];
        if (m - n > (0xFFFFFFFFu - delta) / (handled + 1))
            return -1;
        delta += (m - n) * (handled + 1);
        n = m;
        for (LONG i = 0; i < count; i++) {
            if (cp[i] < n && ++delta == 0)
                return -1;
            if (cp[i] != n)
                continue;
            ULONG q = delta;
            for (ULONG k = BASE;; k += BASE) {
                ULONG t = k <= bias ? TMIN : k >= bias + TMAX ? TMAX : k - bias;
                if (q < t)
                    break;
                if (at >= room)
                    return -1;
                out[at++] = digit_char(t + (q - t) % (BASE - t));
                q = (q - t) / (BASE - t);
            }
            if (at >= room)
                return -1;
            out[at++] = digit_char(q);
            bias = adapt(delta, handled + 1, handled == basic);
            delta = 0;
            handled++;
        }
        delta++;
        n++;
    }
    return at;
}

/*
 * a label not all of ascii as an ace: the prefix and the punycode of the label in lower case; -1 when it does not
 * encode or is longer than 63 characters.
 */
static LONG ace_label(const WCHAR *label, LONG n, PCWSTR prefix, PWSTR out, LONG room, PWSTR mapped, ULONG *cp)
{
    if (room < 4)
        return -1;
    for (LONG k = 0; k < n; k++)
        mapped[k] = RtlDowncaseUnicodeChar(label[k]);
    memcpy(out, prefix, 4 * sizeof(WCHAR));
    LONG p = punycode_encode(mapped, n, out + 4, room - 4, cp);
    return p < 0 || p + 4 > 63 ? -1 : p + 4;
}

/*
 * each label not all of ascii written as xn-- punycode. a name with any such label is mapped to lower case whole,
 * one all of ascii is kept as it is; the local part of an address becomes an xl-- ace the same way. a failure tells
 * no length.
 */
NTSTATUS NTAPI RtlIdnToAscii(ULONG flags, PCWSTR source, LONG length, PWSTR out, PLONG out_length)
{
    LONG chars;
    BOOLEAN terminated;
    NTSTATUS status = source_of(flags, source, length, &chars, &terminated, out, out_length);
    if (!NT_SUCCESS(status))
        return status;
    PWSTR result = ExAllocatePool2(POOL_FLAG_PAGED, IDN_WORK * (2 * sizeof(WCHAR) + sizeof(ULONG)), KI_TAG('I', 'd', 'n', 'E'));
    if (!result)
        return STATUS_NO_MEMORY;
    PWSTR mapped = result + IDN_WORK;
    ULONG *cp = (ULONG *)(mapped + IDN_WORK);
    LONG at = 0, start = 0;
    if (flags & 4) {
        for (LONG i = chars - 1; i >= 0; i--)
            if (source[i] == L'@') {
                start = i + 1;
                break;
            }
        BOOLEAN ascii = TRUE;
        for (LONG k = 0; k + 1 < start; k++)
            ascii = ascii && source[k] < 0x80;
        if (ascii) {
            memcpy(result, source, (SIZE_T)start * sizeof(WCHAR));
            at = start;
        } else {
            LONG units = ace_label(source, start - 1, L"xl--", result, IDN_WORK, mapped, cp);
            if (units < 0)
                status = STATUS_INVALID_IDN_NORMALIZATION_;
            else {
                at = units;
                result[at++] = L'@';
            }
        }
    }
    BOOLEAN whole_ascii = TRUE;
    for (LONG k = start; k < chars; k++)
        whole_ascii = whole_ascii && source[k] < 0x80;
    if ((flags & 2) && !std3_ascii(source + start, chars - start))
        status = STATUS_INVALID_IDN_NORMALIZATION_;
    for (LONG i = start; i <= chars && NT_SUCCESS(status); i++) {
        if (i < chars && !is_dot(source[i]))
            continue;
        const WCHAR *label = source + start;
        LONG n = i - start;
        if (!n && !(i == chars && start > 0)) {
            status = STATUS_INVALID_IDN_NORMALIZATION_;
            break;
        }
        BOOLEAN ascii = TRUE;
        for (LONG k = 0; k < n; k++)
            ascii = ascii && label[k] < 0x80;
        LONG units = n;
        if (ascii) {
            if (at + n > IDN_WORK || n > 63)
                status = STATUS_INVALID_IDN_NORMALIZATION_;
            else
                for (LONG k = 0; k < n; k++)
                    result[at + k] = whole_ascii ? label[k] : RtlDowncaseUnicodeChar(label[k]);
        } else {
            units = ace_label(label, n, L"xn--", result + at, IDN_WORK - at, mapped, cp);
            if (units < 0)
                status = STATUS_INVALID_IDN_NORMALIZATION_;
        }
        at += units;
        if (i < chars && NT_SUCCESS(status)) {
            if (at >= IDN_WORK)
                status = STATUS_INVALID_IDN_NORMALIZATION_;
            else
                result[at++] = L'.';
        }
        start = i + 1;
    }
    if (NT_SUCCESS(status))
        status = finish(result, at, terminated, out, out_length);
    else
        *out_length = 0;
    ExFreePool(result);
    return status;
}
