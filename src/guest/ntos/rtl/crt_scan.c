#include "crt.h"
#include <stdarg.h>

/*
 * the secure scanf of the kernel's crt over a narrow or wide string: integers in any base, characters, strings and
 * scan sets, each string conversion followed by the size of its buffer in elements. a buffer too small gets an empty
 * string and ends the scan. there are no floating point conversions in the kernel's scanf.
 */
typedef struct {
    const void *At;
    const void *End;
    BOOLEAN Wide;
    ULONG Read;
} SCAN_SOURCE;

#define SCAN_EOF (-1)

static int peek(SCAN_SOURCE *s)
{
    if (s->At >= s->End)
        return SCAN_EOF;
    int c = s->Wide ? *(const wchar_t *)s->At : *(const unsigned char *)s->At;
    return c ? c : SCAN_EOF;
}

static void next(SCAN_SOURCE *s)
{
    s->At = (const UCHAR *)s->At + (s->Wide ? sizeof(wchar_t) : 1);
    s->Read++;
}

static BOOLEAN space(int c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static int digit_value(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10;
    return 99;
}

/* the format read as its own width, as one character. */
typedef struct {
    const void *At;
    BOOLEAN Wide;
} SCAN_FORMAT;

static int fmt_peek(SCAN_FORMAT *f)
{
    return f->Wide ? *(const wchar_t *)f->At : *(const unsigned char *)f->At;
}

static void fmt_next(SCAN_FORMAT *f)
{
    f->At = (const UCHAR *)f->At + (f->Wide ? sizeof(wchar_t) : 1);
}

/* a scan set as 256 bits for narrow characters, the wide ones above 0xFF matched only by negation. */
typedef struct {
    UCHAR Bits[32];
    BOOLEAN Negate;
} SCAN_SET;

static BOOLEAN set_has(const SCAN_SET *set, int c)
{
    BOOLEAN in = c < 256 && (set->Bits[c >> 3] & (1 << (c & 7)));
    return set->Negate ? !in : in;
}

static BOOLEAN parse_set(SCAN_FORMAT *f, SCAN_SET *set)
{
    memset(set, 0, sizeof(*set));
    if (fmt_peek(f) == '^') {
        set->Negate = TRUE;
        fmt_next(f);
    }
    BOOLEAN first = TRUE;
    int previous = -1;
    for (;;) {
        int c = fmt_peek(f);
        if (!c)
            return FALSE;
        if (c == ']' && !first)
            break;
        fmt_next(f);
        if (c == '-' && previous >= 0 && fmt_peek(f) != ']' && fmt_peek(f)) {
            int last = fmt_peek(f);
            fmt_next(f);
            for (int k = previous < last ? previous : last; k <= (previous < last ? last : previous) && k < 256; k++)
                set->Bits[k >> 3] |= (UCHAR)(1 << (k & 7));
            previous = -1;
        } else {
            if (c < 256)
                set->Bits[c >> 3] |= (UCHAR)(1 << (c & 7));
            previous = c;
        }
        first = FALSE;
    }
    fmt_next(f);
    return TRUE;
}

enum { SIZE_DEFAULT, SIZE_CHAR, SIZE_SHORT, SIZE_LONG, SIZE_LONGLONG, SIZE_PTR };

static void store_integer(void *p, int size, ULONGLONG v)
{
    switch (size) {
    case SIZE_CHAR:
        *(UCHAR *)p = (UCHAR)v;
        break;
    case SIZE_SHORT:
        *(USHORT *)p = (USHORT)v;
        break;
    case SIZE_LONGLONG:
        *(ULONGLONG *)p = v;
        break;
    case SIZE_PTR:
        *(ULONG_PTR *)p = (ULONG_PTR)v;
        break;
    default:
        *(ULONG *)p = (ULONG)v;
        break;
    }
}

static int scan(SCAN_SOURCE *s, SCAN_FORMAT *f, va_list ap)
{
    int assigned = 0;
    BOOLEAN converted = FALSE;
    for (;;) {
        int fc = fmt_peek(f);
        if (!fc)
            return assigned;
        if (space(fc)) {
            while (space(fmt_peek(f)))
                fmt_next(f);
            while (space(peek(s)))
                next(s);
            continue;
        }
        if (fc != '%' || (fmt_next(f), fmt_peek(f) == '%')) {
            if (fc == '%')
                fmt_next(f);
            if (peek(s) == SCAN_EOF)
                return converted || assigned ? assigned : SCAN_EOF;
            if (peek(s) != fc)
                return assigned;
            next(s);
            if (fc != '%')
                fmt_next(f);
            continue;
        }
        BOOLEAN suppress = FALSE;
        if (fmt_peek(f) == '*') {
            suppress = TRUE;
            fmt_next(f);
        }
        ULONG width = 0;
        while (fmt_peek(f) >= '0' && fmt_peek(f) <= '9') {
            width = width * 10 + (ULONG)(fmt_peek(f) - '0');
            fmt_next(f);
        }
        int size = SIZE_DEFAULT;
        BOOLEAN wide_arg = s->Wide, size_given = FALSE;
        for (BOOLEAN more = TRUE; more;) {
            switch (fmt_peek(f)) {
            case 'h':
                fmt_next(f);
                size = size == SIZE_SHORT ? SIZE_CHAR : SIZE_SHORT;
                wide_arg = FALSE;
                size_given = TRUE;
                break;
            case 'l':
                fmt_next(f);
                size = size == SIZE_LONG ? SIZE_LONGLONG : SIZE_LONG;
                wide_arg = TRUE;
                size_given = TRUE;
                break;
            case 'w':
                fmt_next(f);
                wide_arg = TRUE;
                size_given = TRUE;
                break;
            case 'L':
            case 'q':
                fmt_next(f);
                size = SIZE_LONGLONG;
                break;
            case 'z':
            case 'j':
            case 't':
                fmt_next(f);
                size = fmt_peek(f) == 'j' ? SIZE_LONGLONG : SIZE_PTR;
                break;
            case 'I': {
                fmt_next(f);
                int a = fmt_peek(f);
                if (a == '6') {
                    fmt_next(f);
                    fmt_next(f);
                    size = SIZE_LONGLONG;
                } else if (a == '3') {
                    fmt_next(f);
                    fmt_next(f);
                    size = SIZE_DEFAULT;
                } else {
                    size = SIZE_PTR;
                }
                break;
            }
            default:
                more = FALSE;
            }
        }
        int conversion = fmt_peek(f);
        if (!conversion)
            return assigned;
        fmt_next(f);
        if (conversion == 'S' || conversion == 'C') {
            if (!size_given)
                wide_arg = !s->Wide;
            conversion = conversion == 'S' ? 's' : 'c';
        }
        if (conversion == 'n') {
            if (!suppress)
                store_integer(va_arg(ap, void *), size, s->Read);
            continue;
        }
        if (conversion != 'c' && conversion != '[')
            while (space(peek(s)))
                next(s);
        if (peek(s) == SCAN_EOF)
            return converted || assigned ? assigned : SCAN_EOF;
        if (conversion == 'c' || conversion == 's' || conversion == '[') {
            SCAN_SET set;
            if (conversion == '[' && !parse_set(f, &set))
                return assigned;
            void *out = suppress ? nullptr : va_arg(ap, void *);
            ULONG capacity = suppress ? 0 : va_arg(ap, unsigned int);
            ULONG limit = width ? width : conversion == 'c' ? 1 : ~0u;
            ULONG n = 0;
            for (int c; n < limit && (c = peek(s)) != SCAN_EOF; n++) {
                if (conversion == 's' && space(c))
                    break;
                if (conversion == '[' && !set_has(&set, c))
                    break;
                if (out) {
                    if (n >= capacity) {
                        if (capacity) {
                            if (wide_arg)
                                *(wchar_t *)out = 0;
                            else
                                *(char *)out = 0;
                        }
                        return assigned;
                    }
                    if (wide_arg)
                        ((wchar_t *)out)[n] = (wchar_t)c;
                    else
                        ((char *)out)[n] = (char)c;
                }
                next(s);
            }
            if (!n)
                return assigned;
            if (out && conversion != 'c') {
                if (n >= capacity) {
                    if (capacity) {
                        if (wide_arg)
                            *(wchar_t *)out = 0;
                        else
                            *(char *)out = 0;
                    }
                    return assigned;
                }
                if (wide_arg)
                    ((wchar_t *)out)[n] = 0;
                else
                    ((char *)out)[n] = 0;
            }
            converted = TRUE;
            if (out)
                assigned++;
            continue;
        }
        int base;
        switch (conversion) {
        case 'd':
        case 'u':
            base = 10;
            break;
        case 'i':
            base = 0;
            break;
        case 'o':
            base = 8;
            break;
        case 'x':
        case 'X':
            base = 16;
            break;
        case 'p':
            base = 16;
            size = SIZE_PTR;
            break;
        default:
            return assigned;
        }
        ULONG limit = width ? width : ~0u, n = 0;
        BOOLEAN negative = FALSE;
        int c = peek(s);
        if (c == '-' || c == '+') {
            negative = c == '-';
            next(s);
            n++;
        }
        if (n < limit && peek(s) == '0' && (base == 0 || base == 16)) {
            next(s);
            n++;
            int x = peek(s);
            if (n < limit && (x == 'x' || x == 'X')) {
                next(s);
                n++;
                base = 16;
            } else {
                base = base ? base : 8;
                if (n >= limit || digit_value(peek(s)) >= base) {
                    if (!suppress)
                        store_integer(va_arg(ap, void *), size, 0);
                    converted = TRUE;
                    assigned += !suppress;
                    continue;
                }
            }
        }
        if (!base)
            base = 10;
        ULONGLONG value = 0;
        ULONG digits = 0;
        while (n < limit && digit_value(peek(s)) < base) {
            value = value * (ULONG)base + (ULONG)digit_value(peek(s));
            next(s);
            n++;
            digits++;
        }
        if (!digits) {
            /* a sign or 0x the input ends after is a failure of the input, any other a failure to match. */
            if (peek(s) == SCAN_EOF && n)
                return converted || assigned ? assigned : SCAN_EOF;
            return assigned;
        }
        if (negative)
            value = (ULONGLONG)-(LONGLONG)value;
        if (!suppress)
            store_integer(va_arg(ap, void *), size, value);
        converted = TRUE;
        assigned += !suppress;
    }
}

static int scan_narrow(const char *buffer, size_t count, const char *format, va_list ap)
{
    if (!buffer || !format)
        return SCAN_EOF;
    SCAN_SOURCE s = {buffer, buffer + count, FALSE, 0};
    SCAN_FORMAT f = {format, FALSE};
    return scan(&s, &f, ap);
}

static int scan_wide(const wchar_t *buffer, size_t count, const wchar_t *format, va_list ap)
{
    if (!buffer || !format)
        return SCAN_EOF;
    SCAN_SOURCE s = {buffer, buffer + count, TRUE, 0};
    SCAN_FORMAT f = {format, TRUE};
    return scan(&s, &f, ap);
}

int __cdecl sscanf_s(const char *buffer, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int r = scan_narrow(buffer, buffer ? strlen(buffer) : 0, format, ap);
    va_end(ap);
    return r;
}

int __cdecl _snscanf_s(const char *buffer, size_t count, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int r = scan_narrow(buffer, count, format, ap);
    va_end(ap);
    return r;
}

int __cdecl swscanf_s(const wchar_t *buffer, const wchar_t *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int r = scan_wide(buffer, buffer ? wcslen(buffer) : 0, format, ap);
    va_end(ap);
    return r;
}

int __cdecl _snwscanf_s(const wchar_t *buffer, size_t count, const wchar_t *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int r = scan_wide(buffer, count, format, ap);
    va_end(ap);
    return r;
}
