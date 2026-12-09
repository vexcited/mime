#include "crt.h"

/* the routines below that exist for narrow and wide text share one body, which reads and writes either width. */
static inline unsigned tget(const void *s, size_t i, bool wide)
{
    return wide ? ((const WCHAR *)s)[i] : ((const UCHAR *)s)[i];
}

static inline void tset(void *s, size_t i, unsigned c, bool wide)
{
    if (wide)
        ((WCHAR *)s)[i] = (WCHAR)c;
    else
        ((char *)s)[i] = (char)c;
}

static inline const void *tadd(const void *s, size_t i, bool wide)
{
    return (const UCHAR *)s + i * (wide ? sizeof(WCHAR) : 1);
}

int __cdecl memcpy_s(void *dst, size_t size, const void *src, size_t count)
{
    if (!count)
        return 0;
    if (!dst)
        return CRT_EINVAL;
    if (src && size >= count) {
        memmove(dst, src, count);
        return 0;
    }
    memset(dst, 0, size);
    return src ? CRT_ERANGE : CRT_EINVAL;
}

int __cdecl memmove_s(void *dst, size_t size, const void *src, size_t count)
{
    if (!count)
        return 0;
    if (!dst || !src)
        return CRT_EINVAL;
    if (size < count)
        return CRT_ERANGE;
    memmove(dst, src, count);
    return 0;
}

void *__cdecl memchr(const void *buf, int c, size_t count)
{
    const UCHAR *p = buf;
    for (; count; count--, p++)
        if (*p == (UCHAR)c)
            return (void *)p;
    return nullptr;
}

int __cdecl strcat_s(char *dst, size_t size, const char *src)
{
    if (!dst || !size)
        return CRT_EINVAL;
    if (!src) {
        dst[0] = 0;
        return CRT_EINVAL;
    }
    char *p = dst;
    while (*p) {
        p++;
        if (!--size) {
            dst[0] = 0;
            return CRT_EINVAL;
        }
    }
    for (;;) {
        if (!(*p++ = *src++))
            return 0;
        if (!--size) {
            dst[0] = 0;
            return CRT_ERANGE;
        }
    }
}

char *__cdecl strncat(char *dst, const char *src, size_t count)
{
    if (!count)
        return dst;
    char *p = dst;
    while (*p)
        p++;
    for (; count; count--)
        if (!(*p++ = *src++))
            return dst;
    *p = 0;
    return dst;
}

static int ncat_s(void *dst, size_t size, const void *src, size_t count, bool wide)
{
    if (!dst)
        return count || size ? CRT_EINVAL : 0;
    if (!size)
        return CRT_EINVAL;
    if (count && !src) {
        tset(dst, 0, 0, wide);
        return CRT_EINVAL;
    }
    size_t at = 0, left = size, from = 0;
    while (tget(dst, at, wide)) {
        at++;
        if (!--left) {
            tset(dst, 0, 0, wide);
            return CRT_EINVAL;
        }
    }
    if (count == CRT_TRUNCATE) {
        for (;;) {
            unsigned c = tget(src, from++, wide);
            tset(dst, at++, c, wide);
            if (!c || !--left)
                break;
        }
    } else {
        if (count)
            for (;;) {
                unsigned c = tget(src, from++, wide);
                tset(dst, at++, c, wide);
                if (!c)
                    return 0;
                if (!--left || !--count)
                    break;
            }
        if (!count)
            tset(dst, at, 0, wide);
    }
    if (left)
        return 0;
    if (count == CRT_TRUNCATE) {
        tset(dst, size - 1, 0, wide);
        return CRT_STRUNCATE;
    }
    tset(dst, 0, 0, wide);
    return CRT_ERANGE;
}

int __cdecl strncat_s(char *dst, size_t size, const char *src, size_t count)
{
    return ncat_s(dst, size, src, count, false);
}

int __cdecl wcsncat_s(wchar_t *dst, size_t size, const wchar_t *src, size_t count)
{
    return ncat_s(dst, size, src, count, true);
}

int __cdecl wcsncpy_s(wchar_t *dst, size_t size, const wchar_t *src, size_t count)
{
    if (!dst)
        return count || size ? CRT_EINVAL : 0;
    if (!size)
        return CRT_EINVAL;
    if (!count) {
        dst[0] = 0;
        return 0;
    }
    if (!src) {
        dst[0] = 0;
        return CRT_EINVAL;
    }
    WCHAR *p = dst;
    size_t left = size;
    if (count == CRT_TRUNCATE) {
        while ((*p++ = *src++))
            if (!--left)
                break;
    } else {
        for (;;) {
            if (!(*p++ = *src++))
                return 0;
            if (!--left)
                break;
            if (!--count) {
                *p = 0;
                break;
            }
        }
    }
    if (left)
        return 0;
    if (count == CRT_TRUNCATE) {
        dst[size - 1] = 0;
        return CRT_STRUNCATE;
    }
    dst[0] = 0;
    return CRT_ERANGE;
}

wchar_t *__cdecl wcsncpy(wchar_t *dst, const wchar_t *src, size_t count)
{
    size_t n = wcsnlen(src, count);
    memmove(dst, src, n * sizeof(WCHAR));
    if (n < count)
        memset(dst + n, 0, (count - n) * sizeof(WCHAR));
    return dst;
}

size_t __cdecl wcsspn(const wchar_t *s, const wchar_t *set)
{
    const wchar_t *p = s;
    while (*p && wcschr(set, *p))
        p++;
    return (size_t)(p - s);
}

size_t __cdecl wcscspn(const wchar_t *s, const wchar_t *set)
{
    const wchar_t *p = s;
    while (*p && !wcschr(set, *p))
        p++;
    return (size_t)(p - s);
}

static inline bool in_map(const UCHAR map[32], UCHAR c)
{
    return map[c >> 3] & 1 << (c & 7);
}

size_t __cdecl strspn(const char *s, const char *set)
{
    UCHAR map[32] = {};
    for (; *set; set++)
        map[(UCHAR)*set >> 3] |= (UCHAR)(1 << (*set & 7));
    size_t n = 0;
    while (s[n] && in_map(map, (UCHAR)s[n]))
        n++;
    return n;
}

char *__cdecl strtok_s(char *s, const char *delimiters, char **context)
{
    if (!context || !delimiters || (!s && !*context))
        return nullptr;
    UCHAR map[32] = {};
    const char *d = delimiters;
    do
        map[(UCHAR)*d >> 3] |= (UCHAR)(1 << (*d & 7));
    while (*d++);
    if (!s)
        s = *context;
    while (*s && in_map(map, (UCHAR)*s))
        s++;
    char *token = s;
    for (; *s; s++) {
        if (in_map(map, (UCHAR)*s)) {
            *s++ = 0;
            break;
        }
    }
    *context = s;
    return token == s ? nullptr : token;
}

char *__cdecl _strupr(char *s)
{
    if (!s)
        return nullptr;
    for (char *p = s; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            *p -= 0x20;
    return s;
}

char *__cdecl _strlwr(char *s)
{
    for (char *p = s; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p += 0x20;
    return s;
}

wchar_t *__cdecl _wcsupr(wchar_t *s)
{
    for (wchar_t *p = s; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            *p -= 0x20;
    return s;
}

int __cdecl _wcslwr_s(wchar_t *s, size_t size)
{
    if (!s)
        return CRT_EINVAL;
    if (wcsnlen(s, size) >= size) {
        s[0] = 0;
        return CRT_EINVAL;
    }
    for (; *s; s++)
        if (*s >= 'A' && *s <= 'Z')
            *s += 0x20;
    return 0;
}

char *__cdecl _strnset(char *s, int c, size_t count)
{
    for (char *p = s; count-- && *p; p++)
        *p = (char)c;
    return s;
}

wchar_t *__cdecl _wcsnset(wchar_t *s, wchar_t c, size_t count)
{
    for (wchar_t *p = s; count-- && *p; p++)
        *p = c;
    return s;
}

char *__cdecl _strset(char *s, int c)
{
    for (char *p = s; *p; p++)
        *p = (char)c;
    return s;
}

/* sets up to count characters, then checks the string still ends inside the buffer. */
static int nset_s(void *s, size_t size, unsigned c, size_t count, bool wide)
{
    if (!s)
        return count || size ? CRT_EINVAL : 0;
    if (!size)
        return CRT_EINVAL;
    size_t at = 0;
    if (tget(s, 0, wide)) {
        while (count) {
            if (!--size)
                goto check;
            tset(s, at++, c, wide);
            count--;
            if (!tget(s, at, wide))
                goto ended;
        }
        goto scan;
    }
ended:
    if (count)
        goto check;
scan:
    while (tget(s, at, wide) && --size)
        at++;
check:
    if (size)
        return 0;
    tset(s, 0, 0, wide);
    return CRT_EINVAL;
}

int __cdecl _strnset_s(char *s, size_t size, int c, size_t count)
{
    return nset_s(s, size, (UCHAR)c, count, false);
}

int __cdecl _wcsnset_s(wchar_t *s, size_t size, wchar_t c, size_t count)
{
    return nset_s(s, size, c, count, true);
}

static int set_s(void *s, size_t size, unsigned c, bool wide)
{
    if (!s || !size)
        return CRT_EINVAL;
    for (size_t at = 0; tget(s, at, wide);) {
        if (!--size) {
            tset(s, 0, 0, wide);
            return CRT_EINVAL;
        }
        tset(s, at++, c, wide);
    }
    return 0;
}

int __cdecl _strset_s(char *s, size_t size, int c)
{
    return set_s(s, size, (UCHAR)c, false);
}

int __cdecl _wcsset_s(wchar_t *s, size_t size, wchar_t c)
{
    return set_s(s, size, c, true);
}

char *__cdecl _strrev(char *s)
{
    char *end = s + strlen(s) - 1;
    for (char *p = s; p < end; p++, end--) {
        char t = *p;
        *p = *end;
        *end = t;
    }
    return s;
}

wchar_t *__cdecl _wcsrev(wchar_t *s)
{
    wchar_t *end = s + wcslen(s) - 1;
    for (wchar_t *p = s; p < end; p++, end--) {
        wchar_t t = *p;
        *p = *end;
        *end = t;
    }
    return s;
}

static int copy_part(void *dst, size_t size, const void *src, size_t count, bool wide)
{
    return wide ? wcsncpy_s(dst, size, src, count) : strncpy_s(dst, size, src, count);
}

static int splitpath_s(const void *path, void *drive, size_t drive_size, void *dir, size_t dir_size, void *name,
                           size_t name_size, void *ext, size_t ext_size, bool wide)
{
    bool invalid = !path || !drive != !drive_size || !dir != !dir_size || !name != !name_size || !ext != !ext_size;
    if (invalid)
        goto fail;
    if (tget(path, 0, wide) && tget(path, 1, wide) == ':') {
        if (drive) {
            if (drive_size < 3)
                goto fail;
            copy_part(drive, drive_size, path, 2, wide);
        }
        path = tadd(path, 2, wide);
    } else if (drive) {
        tset(drive, 0, 0, wide);
    }
    size_t slash = 0, dot = 0, end = 0;
    bool has_dot = false;
    for (unsigned c; (c = tget(path, end, wide)); end++) {
        if (c == '/' || c == '\\')
            slash = end + 1;
        else if (c == '.')
            dot = end, has_dot = true;
    }
    if (slash) {
        if (dir) {
            if (dir_size <= slash)
                goto fail;
            copy_part(dir, dir_size, path, slash, wide);
        }
    } else if (dir) {
        tset(dir, 0, 0, wide);
    }
    if (has_dot && dot >= slash) {
        if (name) {
            if (name_size <= dot - slash)
                goto fail;
            copy_part(name, name_size, tadd(path, slash, wide), dot - slash, wide);
        }
        if (ext) {
            if (ext_size <= end - dot)
                goto fail;
            copy_part(ext, ext_size, tadd(path, dot, wide), end - dot, wide);
        }
        return 0;
    }
    if (name) {
        if (name_size <= end - slash)
            goto fail;
        copy_part(name, name_size, tadd(path, slash, wide), end - slash, wide);
    }
    if (ext)
        tset(ext, 0, 0, wide);
    return 0;
fail:
    if (drive && drive_size)
        tset(drive, 0, 0, wide);
    if (dir && dir_size)
        tset(dir, 0, 0, wide);
    if (name && name_size)
        tset(name, 0, 0, wide);
    if (ext && ext_size)
        tset(ext, 0, 0, wide);
    return invalid ? CRT_EINVAL : CRT_ERANGE;
}

int __cdecl _splitpath_s(const char *path, char *drive, size_t drive_size, char *dir, size_t dir_size, char *name,
                             size_t name_size, char *ext, size_t ext_size)
{
    return splitpath_s(path, drive, drive_size, dir, dir_size, name, name_size, ext, ext_size, false);
}

int __cdecl _wsplitpath_s(const wchar_t *path, wchar_t *drive, size_t drive_size, wchar_t *dir, size_t dir_size,
                              wchar_t *name, size_t name_size, wchar_t *ext, size_t ext_size)
{
    return splitpath_s(path, drive, drive_size, dir, dir_size, name, name_size, ext, ext_size, true);
}

static int makepath_s(void *path, size_t size, const void *drive, const void *dir, const void *name,
                          const void *ext, bool wide)
{
    if (!path || !size)
        return CRT_EINVAL;
    size_t n = 0;
    if (drive && tget(drive, 0, wide)) {
        if (size <= 2)
            goto fail;
        tset(path, n++, tget(drive, 0, wide), wide);
        tset(path, n++, ':', wide);
    }
    if (dir && tget(dir, 0, wide)) {
        unsigned c = 0;
        for (size_t i = 0; tget(dir, i, wide); i++) {
            if (n + 1 >= size)
                goto fail;
            c = tget(dir, i, wide);
            tset(path, n++, c, wide);
        }
        if (c != '/' && c != '\\') {
            if (n + 1 >= size)
                goto fail;
            tset(path, n++, '\\', wide);
        }
    }
    if (name)
        for (size_t i = 0; tget(name, i, wide); i++) {
            if (n + 1 >= size)
                goto fail;
            tset(path, n++, tget(name, i, wide), wide);
        }
    if (ext) {
        unsigned first = tget(ext, 0, wide);
        if (first && first != '.') {
            if (n + 1 >= size)
                goto fail;
            tset(path, n++, '.', wide);
        }
        for (size_t i = 0; tget(ext, i, wide); i++) {
            if (n + 1 >= size)
                goto fail;
            tset(path, n++, tget(ext, i, wide), wide);
        }
    }
    if (n + 1 > size)
        goto fail;
    tset(path, n, 0, wide);
    return 0;
fail:
    tset(path, 0, 0, wide);
    return CRT_ERANGE;
}

int __cdecl _makepath_s(char *path, size_t size, const char *drive, const char *dir, const char *name,
                            const char *ext)
{
    return makepath_s(path, size, drive, dir, name, ext, false);
}

int __cdecl _wmakepath_s(wchar_t *path, size_t size, const wchar_t *drive, const wchar_t *dir, const wchar_t *name,
                             const wchar_t *ext)
{
    return makepath_s(path, size, drive, dir, name, ext, true);
}
