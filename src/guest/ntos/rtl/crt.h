#ifndef MIME_NTOS_RTL_CRT_H
#define MIME_NTOS_RTL_CRT_H

#include "../ntos.h"

#define CRT_EINVAL 22
#define CRT_ERANGE 34
#define CRT_STRUNCATE 80
#define CRT_TRUNCATE ((size_t)-1)

#define CRT_UPPER 0x1
#define CRT_LOWER 0x2
#define CRT_DIGIT 0x4
#define CRT_SPACE 0x8
#define CRT_PUNCT 0x10
#define CRT_HEX 0x80
#define CRT_ALPHA 0x103

/* the c locale tables of the kernel. the narrow one starts at the entry of eof. */
extern const unsigned short CrtpCtype[257];
extern const unsigned short CrtpWideType[256];

static inline unsigned CrtpCharType(unsigned char c)
{
    return CrtpCtype[1 + c];
}

static inline unsigned CrtpWideCharType(wchar_t c, unsigned mask)
{
    return c < 0x100 ? CrtpWideType[c] & mask : 0;
}

void *__cdecl memchr(const void *buf, int c, size_t count);
int strncpy_s(char *dst, size_t size, const char *src, size_t count);
int wcsncpy_s(wchar_t *dst, size_t size, const wchar_t *src, size_t count);

#endif
