/*
 * the logical color spaces of CreateColorSpace, which gdi32 builds its color management on: an object of type 9 with
 * the LOGCOLORSPACEW it was made of, and the stock one in srgb that every dc starts with, whose handle gdi32 reads at
 * 0x10 of the attributes. the kernel converts no colors, gdi32 does with mscms.
 */
#include "../win32k.h"

typedef struct COLOR_SPACE {
    GDI_OBJECT Header;
    LOGCOLORSPACEW Log;
    DWORD Flags; /* LOGCOLORSPACEEXW.dwFlags. */
} COLOR_SPACE;

static COLOR_SPACE *g_stock_space;

/* as windows 11 shows the stock one: srgb by its profile in the color directory, for images. */
GDI_OBJECT *ColorSpaceStock(void)
{
    if (g_stock_space)
        return &g_stock_space->Header;
    COLOR_SPACE *c = W32Alloc(sizeof(COLOR_SPACE));
    if (!c)
        return nullptr;
    memset(c, 0, sizeof(*c));
    /* LCS_SIGNATURE, version 0x400, LCS_sRGB, LCS_GM_IMAGES. */
    c->Log = (LOGCOLORSPACEW){0x50534F43, 0x400, sizeof(LOGCOLORSPACEW), 0x73524742, 4};
    static const WCHAR profile[] = L"C:\\WINDOWS\\system32\\spool\\drivers\\color\\sRGB Color Space Profile.icm";
    memcpy(c->Log.lcsFilename, profile, sizeof(profile));
    if (!GdiCreateHandle(&c->Header, GDI_TYPE_COLORSPACE)) {
        W32Free(c);
        return nullptr;
    }
    c->Header.Flags |= GDI_FLAG_STOCK;
    c->Header.OwnerPid = 0;
    GdiMakeStockHandle(&c->Header);
    g_stock_space = c;
    return &c->Header;
}

HANDLE NTAPI NtGdiCreateColorSpace(const void *user_log)
{
    struct {
        LOGCOLORSPACEW Log;
        DWORD Flags;
    } in;
    if (!user_log || !NT_SUCCESS(MimeCopyFromUser(&in, user_log, sizeof(in))))
        return nullptr;
    COLOR_SPACE *c = W32Alloc(sizeof(COLOR_SPACE));
    if (!c)
        return nullptr;
    memset(c, 0, sizeof(*c));
    c->Log = in.Log;
    c->Log.lcsFilename[MAX_PATH - 1] = 0;
    c->Flags = in.Flags;
    UserEnter();
    HANDLE h = GdiCreateHandle(&c->Header, GDI_TYPE_COLORSPACE);
    UserLeave();
    if (!h)
        W32Free(c);
    return h;
}

/* the stock one stays and answers TRUE, one selected into a dc is not deleted. */
BOOL NTAPI NtGdiDeleteColorSpace(HANDLE handle)
{
    UserEnter();
    GDI_OBJECT *o = GdiLookup(handle, GDI_TYPE_COLORSPACE);
    BOOL ok = o && !o->SelectCount;
    if (ok)
        GdiDeleteObject(o);
    UserLeave();
    return ok;
}

BOOL NTAPI NtGdiSetColorSpace(HDC hdc, HANDLE handle)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    GDI_OBJECT *o = GdiLookup(handle, GDI_TYPE_COLORSPACE);
    BOOL ok = dc && o;
    if (ok)
        DcSelectColorSpace(dc, o);
    UserLeave();
    return ok;
}

const LOGCOLORSPACEW *ColorSpaceLog(GDI_OBJECT *o)
{
    return &((COLOR_SPACE *)o)->Log;
}
