#ifndef MIME_PRINTING_H
#define MIME_PRINTING_H

#include <mime/win32/winspool.h>

#define MIME_DATATYPE_BITMAP L"NT EMF 1.008"
#define MIME_PRINT_PAGE_MAGIC 0x4D504731

/* starts each page; BGRA rows follow. */
typedef struct _MIME_PRINT_PAGE {
    DWORD Magic;
    DWORD Width, Height;
    DWORD XDpi, YDpi;
    /* 32 bits per pixel, rows top first. */
    DWORD Stride;
    DWORD Reserved;
} MIME_PRINT_PAGE;

#endif
