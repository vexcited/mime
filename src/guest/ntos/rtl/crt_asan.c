#include "crt.h"

/*
 * the address sanitizer entries of the kernel, for drivers built with kasan. without kasan the kernel keeps no shadow
 * memory: the checks pass, the wrapped routines only do their work, and a report bugchecks.
 */
#define KASAN_ILLEGAL_ACCESS 0x1F2

#define ASAN_CHECK(name)                                                                                               \
    void __asan_##name(ULONG_PTR address)                                                                              \
    {                                                                                                                  \
    }                                                                                                                  \
    void __asan_##name##_volatile(ULONG_PTR address)                                                                   \
    {                                                                                                                  \
    }

ASAN_CHECK(load1)
ASAN_CHECK(load2)
ASAN_CHECK(load4)
ASAN_CHECK(load8)
ASAN_CHECK(load16)
ASAN_CHECK(store1)
ASAN_CHECK(store2)
ASAN_CHECK(store4)
ASAN_CHECK(store8)
ASAN_CHECK(store16)

void __asan_loadN(ULONG_PTR address, SIZE_T size)
{
}

void __asan_loadN_volatile(ULONG_PTR address, SIZE_T size)
{
}

void __asan_storeN(ULONG_PTR address, SIZE_T size)
{
}

void __asan_storeN_volatile(ULONG_PTR address, SIZE_T size)
{
}

void __asan_alloca_poison(ULONG_PTR address, SIZE_T size)
{
}

void __asan_allocas_unpoison(ULONG_PTR top, ULONG_PTR bottom)
{
}

[[gnu::noinline]] static DECLSPEC_NORETURN void asan_report(ULONG_PTR address, SIZE_T size, bool store,
                                                             ULONG_PTR caller)
{
    KeBugCheckEx(KASAN_ILLEGAL_ACCESS, address, size, caller, 0x80 | (ULONG_PTR)store << 8);
}

#define ASAN_REPORT(kind, size, store)                                                                                 \
    void __asan_report_##kind##size(ULONG_PTR address)                                                                 \
    {                                                                                                                  \
        asan_report(address, size, store, (ULONG_PTR)__builtin_return_address(0));                                     \
    }

ASAN_REPORT(load, 1, false)
ASAN_REPORT(load, 2, false)
ASAN_REPORT(load, 4, false)
ASAN_REPORT(load, 8, false)
ASAN_REPORT(load, 16, false)
ASAN_REPORT(store, 1, true)
ASAN_REPORT(store, 2, true)
ASAN_REPORT(store, 4, true)
ASAN_REPORT(store, 8, true)
ASAN_REPORT(store, 16, true)

void __asan_report_loadN(ULONG_PTR address, SIZE_T size)
{
    asan_report(address, size, false, (ULONG_PTR)__builtin_return_address(0));
}

void __asan_report_storeN(ULONG_PTR address, SIZE_T size)
{
    asan_report(address, size, true, (ULONG_PTR)__builtin_return_address(0));
}

/* the caller passes the shadow bytes to fill. */
void *__asan_set_shadow_00(void *shadow, SIZE_T size)
{
    return memset(shadow, 0, size);
}

void *__asan_set_shadow_f8(void *shadow, SIZE_T size)
{
    return memset(shadow, 0xF8, size);
}

void *__asan_memcpy(void *dst, const void *src, SIZE_T size)
{
    return memmove(dst, src, size);
}

void *__asan_memmove(void *dst, const void *src, SIZE_T size)
{
    return memmove(dst, src, size);
}

void *__asan_memset(void *dst, int c, SIZE_T size)
{
    return memset(dst, c, size);
}

void *__asan_wrap_memchr(const void *buf, int c, SIZE_T size)
{
    return memchr(buf, c, size);
}

int __asan_wrap_memcmp(const void *a, const void *b, SIZE_T size)
{
    return memcmp(a, b, size);
}

char *__asan_wrap_strcat(char *dst, const char *src)
{
    return strcat(dst, src);
}

int __asan_wrap_strcmp(const char *a, const char *b)
{
    return strcmp(a, b);
}

char *__asan_wrap_strcpy(char *dst, const char *src)
{
    return strcpy(dst, src);
}

SIZE_T __asan_wrap_strlen(const char *s)
{
    return strlen(s);
}

int __asan_wrap_strncmp(const char *a, const char *b, SIZE_T size)
{
    return strncmp(a, b, size);
}

char *__asan_wrap_strncpy(char *dst, const char *src, SIZE_T size)
{
    return strncpy(dst, src, size);
}

SIZE_T __asan_wrap_wcslen(const wchar_t *s)
{
    return wcslen(s);
}

void __misaligned_access(void)
{
}
