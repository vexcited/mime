#include "crt.h"

#define CRT_PRINTF_MAX 0x7FFFFFFF

/* like the kernel's string streams: -2 when the text and its terminator do not fit in size characters. */
static int narrow_s(char *buf, size_t size, const char *fmt, va_list ap)
{
    if (size != (size_t)-1 && size > CRT_PRINTF_MAX)
        return -1;
    size_t cap = size == (size_t)-1 ? (size_t)CRT_PRINTF_MAX + 1 : size;
    int n = mime_vformat(buf, cap, fmt, ap);
    return (size_t)n >= cap ? -2 : n;
}

static int wide_s(wchar_t *buf, size_t size, const wchar_t *fmt, va_list ap)
{
    if (size != (size_t)-1 && size > CRT_PRINTF_MAX / sizeof(WCHAR))
        return -1;
    size_t cap = size == (size_t)-1 ? (size_t)CRT_PRINTF_MAX / sizeof(WCHAR) + 1 : size;
    int n = _vsnwprintf(buf, cap - 1, fmt, ap);
    return n < 0 ? -2 : n;
}

int __cdecl vsprintf(char *buf, const char *fmt, va_list ap)
{
    if (!buf || !fmt)
        return -1;
    return mime_vformat(buf, (size_t)CRT_PRINTF_MAX + 1, fmt, ap);
}

int __cdecl sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsprintf(buf, fmt, ap);
    va_end(ap);
    return n;
}

int __cdecl vsprintf_s(char *buf, size_t size, const char *fmt, va_list ap)
{
    if (!buf || !size || !fmt)
        return -1;
    int n = narrow_s(buf, size, fmt, ap);
    if (n >= 0)
        return n;
    buf[0] = 0;
    return -1;
}

int __cdecl sprintf_s(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsprintf_s(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int __cdecl _vswprintf(wchar_t *buf, const wchar_t *fmt, va_list ap)
{
    if (!buf || !fmt)
        return -1;
    return _vsnwprintf(buf, CRT_PRINTF_MAX, fmt, ap);
}

int __cdecl swprintf(wchar_t *buf, const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = _vswprintf(buf, fmt, ap);
    va_end(ap);
    return n;
}

int __cdecl _swprintf(wchar_t *buf, const wchar_t *fmt, ...)
{
  va_list ap;

  va_start(ap, fmt);
  int n = _vswprintf(buf, fmt, ap);
  va_end(ap);
  return n;
}

/* count of _TRUNCATE cuts the text to the buffer, a smaller count cuts it to count characters. */
int __cdecl _vsnwprintf_s(wchar_t *buf, size_t size, size_t count, const wchar_t *fmt, va_list ap)
{
    if (!fmt)
        return -1;
    if (!buf)
        return !count && !size ? 0 : -1;
    if (!size)
        return -1;
    int n;
    if (size <= count) {
        n = wide_s(buf, size, fmt, ap);
        if (n == -2) {
            if (count != CRT_TRUNCATE)
                buf[0] = 0;
            return -1;
        }
    } else {
        n = wide_s(buf, count + 1, fmt, ap);
        if (n == -2)
            return -1;
    }
    if (n >= 0)
        return n;
    buf[0] = 0;
    return -1;
}

int __cdecl _snwprintf_s(wchar_t *buf, size_t size, size_t count, const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnwprintf_s(buf, size, count, fmt, ap);
    va_end(ap);
    return n;
}
