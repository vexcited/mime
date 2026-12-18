#include "crt.h"

WCHAR NTAPI RtlAnsiCharToUnicodeChar(PUCHAR *source);
NTSTATUS NTAPI RtlUnicodeToMultiByteSize(PULONG bytes, PCWCH source, ULONG source_bytes);

#define NUM_UNSIGNED 1
#define NUM_NEGATIVE 2
#define NUM_OVERFLOW 4
#define NUM_READ 8

static ULONG g_rand_seed = 1;

int __cdecl rand(void)
{
    g_rand_seed = g_rand_seed * 214013 + 2531011;
    return (int)(g_rand_seed >> 16) & 0x7FFF;
}

void __cdecl srand(unsigned seed)
{
    g_rand_seed = seed;
}

/* the kernel has no floating point support to pull in, so the bits of the double are read in its register. */
[[gnu::naked]] int __cdecl _finite(double x)
{
#ifdef __x86_64__
    __asm__("movq %xmm0, %rax\n"
            "shlq $1, %rax\n"
            "movabsq $0xFFE0000000000000, %rcx\n"
            "cmpq %rcx, %rax\n"
            "setb %al\n"
            "movzbl %al, %eax\n"
            "ret\n");
#else
    __asm__("fmov x0, d0\n"
            "lsl x0, x0, #1\n"
            "movz x1, #0xFFE0, lsl #48\n"
            "cmp x0, x1\n"
            "cset w0, lo\n"
            "ret\n");
#endif
}

static int narrow_digit(unsigned char c)
{
    unsigned type = CrtpCharType(c);
    if (type & CRT_DIGIT)
        return c - '0';
    if (!(type & CRT_ALPHA))
        return -1;
    return (c >= 'a' && c <= 'z' ? c - 0x20 : c) - 'A' + 10;
}

/* the digit of any of the unicode decimal ranges the c runtime knows, or -1. */
static int wide_decimal(wchar_t c)
{
    static const USHORT zeros[] = {0x30, 0x660, 0x6F0, 0x966, 0x9E6, 0xA66, 0xAE6, 0xB66, 0xC66, 0xCE6, 0xD66, 0xE50,
                                   0xED0, 0xF20, 0x1040, 0x17E0, 0x1810, 0xFF10};
    for (unsigned i = 0; i < ARRAYSIZE(zeros); i++)
        if (c >= zeros[i] && c < zeros[i] + 10)
            return c - zeros[i];
    return -1;
}

static int wide_digit(wchar_t c)
{
    int d = wide_decimal(c);
    if (d >= 0)
        return d;
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10;
    return -1;
}

/*
 * the parser behind strtol and friends, for narrow or wide text into 32 or 64 bits. wrap keeps the low bits of a
 * value that does not fit, as atol does, where the others clamp it.
 */
static ULONG64 parse_number(const void *text, bool wide, void **end, int base, int flags, bool bits64, bool wrap)
{
    const UCHAR *n = text;
    const WCHAR *w = text;
    size_t at = 0;
#define CH(i) (wide ? (unsigned)w[(i)] : (unsigned)n[(i)])
    if (end)
        *end = (void *)text;
    if (!text || (base && (unsigned)(base - 2) > 34))
        return 0;
    while (wide ? CrtpWideCharType((wchar_t)CH(at), CRT_SPACE) : CrtpCharType((UCHAR)CH(at)) & CRT_SPACE)
        at++;
    if (CH(at) == '-') {
        flags |= NUM_NEGATIVE;
        at++;
    } else if (CH(at) == '+') {
        at++;
    }
    bool zero = wide ? wide_decimal((wchar_t)CH(at)) == 0 : CH(at) == '0';
    bool x = zero && (CH(at + 1) | 0x20) == 'x';
    if (!base)
        base = !zero ? 10 : x ? 16 : 8;
    if (base == 16 && x)
        at += 2;
    ULONG64 top = bits64 ? ~0ull : 0xFFFFFFFFull;
    ULONG64 limit = top / (unsigned)base, value = 0;
    unsigned rest = (unsigned)(top % (unsigned)base);
    for (;; at++) {
        int d = wide ? wide_digit((wchar_t)CH(at)) : narrow_digit((UCHAR)CH(at));
        if (d < 0 || d >= base)
            break;
        flags |= NUM_READ;
        if (wrap || value < limit || (value == limit && (unsigned)d <= rest)) {
            value = (value * (unsigned)base + (unsigned)d) & top;
        } else {
            flags |= NUM_OVERFLOW;
            if (!end)
                break;
        }
    }
#undef CH
    if (!(flags & NUM_READ))
        return 0;
    if (end)
        *end = wide ? (void *)(w + at) : (void *)(n + at);
    ULONG64 sign = top / 2 + 1;
    bool fits = !(flags & NUM_OVERFLOW) &&
                (flags & NUM_UNSIGNED || value <= (flags & NUM_NEGATIVE ? sign : sign - 1));
    if (!fits && !wrap)
        value = flags & NUM_UNSIGNED ? top : flags & NUM_NEGATIVE ? sign : sign - 1;
    return (flags & NUM_NEGATIVE ? 0 - value : value) & top;
}

long __cdecl atol(const char *s)
{
    return s ? (long)parse_number(s, false, nullptr, 10, 0, false, true) : 0;
}

int __cdecl atoi(const char *s)
{
    return atol(s);
}

LONG64 __cdecl _atoi64(const char *s)
{
    return s ? (LONG64)parse_number(s, false, nullptr, 10, 0, true, false) : 0;
}

ULONG64 __cdecl _strtoui64(const char *s, char **end, int base)
{
    return parse_number(s, false, (void **)end, base, NUM_UNSIGNED, true, false);
}

unsigned long __cdecl wcstoul(const wchar_t *s, wchar_t **end, int base)
{
    return (unsigned long)parse_number(s, true, (void **)end, base, NUM_UNSIGNED, false, false);
}

long __cdecl _wtol(const wchar_t *s)
{
    return s ? (long)parse_number(s, true, nullptr, 10, 0, false, true) : 0;
}

int __cdecl _wtoi(const wchar_t *s)
{
    return _wtol(s);
}

static void put_digits(void *buf, bool wide, ULONG64 v, unsigned radix, bool negative)
{
    char tmp[64];
    int n = 0;
    do {
        unsigned d = (unsigned)(v % radix);
        v /= radix;
        tmp[n++] = (char)(d <= 9 ? '0' + d : 'a' + d - 10);
    } while (v);
    size_t at = 0;
    if (negative) {
        if (wide)
            ((WCHAR *)buf)[at++] = '-';
        else
            ((char *)buf)[at++] = '-';
    }
    while (n) {
        if (wide)
            ((WCHAR *)buf)[at++] = (UCHAR)tmp[--n];
        else
            ((char *)buf)[at++] = tmp[--n];
    }
    if (wide)
        ((WCHAR *)buf)[at] = 0;
    else
        ((char *)buf)[at] = 0;
}

static int digit_count(ULONG64 v, unsigned radix)
{
    int n = 0;
    do {
        v /= radix;
        n++;
    } while (v);
    return n;
}

/* v is the magnitude. an empty destination and erange when the text and its terminator do not fit. */
static int to_text_s(ULONG64 v, void *buf, size_t size, int radix, bool negative, bool wide)
{
    if (!buf || !size)
        return CRT_EINVAL;
    if (wide)
        *(WCHAR *)buf = 0;
    else
        *(char *)buf = 0;
    if (size <= (size_t)negative + 1)
        return CRT_ERANGE;
    if ((unsigned)(radix - 2) > 34)
        return CRT_EINVAL;
    if ((size_t)digit_count(v, (unsigned)radix) + negative >= size)
        return CRT_ERANGE;
    put_digits(buf, wide, v, (unsigned)radix, negative);
    return 0;
}

int __cdecl _itoa_s(int value, char *buf, size_t size, int radix)
{
    bool negative = radix == 10 && value < 0;
    return to_text_s(negative ? 0 - (ULONG)value : (ULONG)value, buf, size, radix, negative, false);
}

int __cdecl _ltoa_s(long value, char *buf, size_t size, int radix)
{
  bool negative = radix == 10 && value < 0;
  ULONG mag = negative ? 0u - (ULONG)value : (ULONG)value;

  return to_text_s(mag, buf, size, radix, negative, false);
}

int __cdecl _ultoa_s(unsigned long value, char *buf, size_t size, int radix)
{
    return to_text_s(value, buf, size, radix, false, false);
}

int __cdecl _i64toa_s(LONG64 value, char *buf, size_t size, int radix)
{
    bool negative = radix == 10 && value < 0;
    return to_text_s(negative ? 0 - (ULONG64)value : (ULONG64)value, buf, size, radix, negative, false);
}

int __cdecl _ui64toa_s(ULONG64 value, char *buf, size_t size, int radix)
{
    return to_text_s(value, buf, size, radix, false, false);
}

int __cdecl _itow_s(int value, wchar_t *buf, size_t size, int radix)
{
    bool negative = radix == 10 && value < 0;
    return to_text_s(negative ? 0 - (ULONG)value : (ULONG)value, buf, size, radix, negative, true);
}

int __cdecl _ltow_s(long value, wchar_t *buf, size_t size, int radix)
{
  bool negative = radix == 10 && value < 0;
  ULONG mag = negative ? 0u - (ULONG)value : (ULONG)value;

  return to_text_s(mag, buf, size, radix, negative, true);
}

int __cdecl _ultow_s(unsigned long value, wchar_t *buf, size_t size, int radix)
{
    return to_text_s(value, buf, size, radix, false, true);
}

int __cdecl _i64tow_s(LONG64 value, wchar_t *buf, size_t size, int radix)
{
    bool negative = radix == 10 && value < 0;
    return to_text_s(negative ? 0 - (ULONG64)value : (ULONG64)value, buf, size, radix, negative, true);
}

int __cdecl _ui64tow_s(ULONG64 value, wchar_t *buf, size_t size, int radix)
{
    return to_text_s(value, buf, size, radix, false, true);
}

char *__cdecl _itoa(int value, char *buf, int radix)
{
    bool negative = radix == 10 && value < 0;
    put_digits(buf, false, negative ? 0 - (ULONG)value : (ULONG)value, (unsigned)radix, negative);
    return buf;
}

wchar_t *__cdecl _itow(int value, wchar_t *buf, int radix)
{
    bool negative = radix == 10 && value < 0;
    put_digits(buf, true, negative ? 0 - (ULONG)value : (ULONG)value, (unsigned)radix, negative);
    return buf;
}

size_t __cdecl mbstowcs(wchar_t *dst, const char *src, size_t count)
{
    if (dst && !count)
        return 0;
    if (count > 0x7FFFFFFF)
        return (size_t)-1;
    if (!dst)
        return strlen(src);
    PUCHAR p = (PUCHAR)src;
    while (RtlAnsiCharToUnicodeChar(&p))
        ;
    ULONG bytes = (ULONG)(p - (PUCHAR)src);
    if (!NT_SUCCESS(RtlMultiByteToUnicodeN(dst, (ULONG)count * sizeof(WCHAR), &bytes, src, bytes))) {
        dst[0] = 0;
        return (size_t)-1;
    }
    int n = (int)(bytes / sizeof(WCHAR));
    if (!dst[n - 1])
        n--;
    return (size_t)(LONG_PTR)n;
}

size_t __cdecl wcstombs(char *dst, const wchar_t *src, size_t count)
{
    ULONG bytes = 0;
    ULONG size = (ULONG)(wcslen(src) + 1) * sizeof(WCHAR);
    NTSTATUS status = dst ? RtlUnicodeToMultiByteN(dst, (ULONG)count, &bytes, src, size)
                          : RtlUnicodeToMultiByteSize(&bytes, src, size);
    return NT_SUCCESS(status) ? (size_t)bytes - 1 : (size_t)-1;
}

int __cdecl mbtowc(wchar_t *pwc, const char *s, size_t n)
{
  if (!s || !n) {
    return 0;
  }

  if (!*s) {
    if (pwc) {
      *pwc = 0;
    }
    return 0;
  }

  UCHAR tmp[5] = {};
  size_t avail = n < 4 ? n : 4;

  for (size_t i = 0; i < avail; i++) {
    tmp[i] = (UCHAR)s[i];
    if (!tmp[i]) {
      break;
    }
  }

  PUCHAR cur = tmp;
  WCHAR wc = RtlAnsiCharToUnicodeChar(&cur);
  size_t consumed = (size_t)(cur - tmp);

  if (!consumed || consumed > n) {
    return -1;
  }

  if (pwc) {
    *pwc = wc;
  }

  return (int)consumed;
}

int __cdecl wctomb(char *s, wchar_t wc)
{
  if (!s) {
    return 0;
  }

  if (!wc) {
    *s = 0;
    return 1;
  }

  ULONG bytes = 0;
  WCHAR in = wc;
  NTSTATUS st = RtlUnicodeToMultiByteN(s, 4, &bytes, &in, sizeof(in));

  if (!NT_SUCCESS(st) || !bytes) {
    return -1;
  }

  return (int)bytes;
}
