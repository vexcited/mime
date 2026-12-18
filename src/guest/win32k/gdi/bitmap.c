/*
 * bitmaps: surfaces in every dib format, dib sections and the dib
 * transfer services.
 */
#include "../win32k.h"
#include <mime/win32/d3dkmthk.h>

static const RGBQUAD g_mono[2] = {{0, 0, 0, 0}, {255, 255, 255, 0}};

static LONG dib_stride(LONG width, UCHAR bpp)
{
    return ((width * bpp + 31) / 32) * 4;
}

/* device dependent bitmaps are word aligned like windows reports them. */
static LONG ddb_stride(LONG width, UCHAR bpp)
{
    return ((width * bpp + 15) / 16) * 2;
}

static void default_masks(SURFACE *s)
{
    if (s->Bpp == 16) {
        s->Masks[0] = 0x7C00;
        s->Masks[1] = 0x03E0;
        s->Masks[2] = 0x001F;
    } else if (s->Bpp == 32 || s->Bpp == 24) {
        s->Masks[0] = 0x00FF0000;
        s->Masks[1] = 0x0000FF00;
        s->Masks[2] = 0x000000FF;
    }
}

SURFACE *SurfaceCreate(LONG width, LONG height, UCHAR bpp, ULONG flags)
{
    if (width <= 0 || height <= 0 || width > 32768 || height > 32768)
        return nullptr;
    SURFACE *s = W32Alloc(sizeof(SURFACE));
    if (!s)
        return nullptr;
    s->Width = width;
    s->Height = height;
    s->Bpp = bpp;
    s->Flags = (UCHAR)flags;
    s->Stride = (flags & SURF_DEVICE) ? width * 4 : ddb_stride(width, bpp);
    if (bpp == 32 || (flags & SURF_DEVICE))
        s->Stride = width * 4;
    SIZE_T size = (SIZE_T)s->Stride * (SIZE_T)height;
    if (flags & SURF_CONTIGUOUS) {
        PHYSICAL_ADDRESS highest;
        highest.QuadPart = -1;
        s->Bits = MmAllocateContiguousMemory(size, highest);
        if (s->Bits)
            memset(s->Bits, 0, size);
    } else {
        s->Bits = W32Alloc(size);
    }
    if (!s->Bits) {
        W32Free(s);
        return nullptr;
    }
    s->Flags |= SURF_OWNS_BITS;
    if (bpp == 1) {
        memcpy(s->Colors, g_mono, sizeof(g_mono));
        s->ColorCount = 2;
    }
    default_masks(s);
    s->Info.biSize = sizeof(BITMAPINFOHEADER);
    s->Info.biWidth = width;
    s->Info.biHeight = height;
    s->Info.biPlanes = 1;
    s->Info.biBitCount = bpp;
    return s;
}

/* a temporary surface over caller memory, typically dib bits captured from user mode. */
SURFACE *SurfaceWrap(LONG width, LONG height, UCHAR bpp, PVOID bits, LONG stride, const BITMAPINFO *info)
{
    SURFACE *s = W32Alloc(sizeof(SURFACE));
    if (!s)
        return nullptr;
    s->Width = width;
    s->Height = height;
    s->Bpp = bpp;
    s->Stride = stride;
    s->Bits = bits;
    default_masks(s);
    if (info) {
        s->Info = info->bmiHeader;
        if (bpp <= 8) {
            ULONG n = info->bmiHeader.biClrUsed ? info->bmiHeader.biClrUsed : 1u << bpp;
            if (n > 256)
                n = 256;
            memcpy(s->Colors, info->bmiColors, n * sizeof(RGBQUAD));
            s->ColorCount = (USHORT)n;
        } else if (info->bmiHeader.biCompression == BI_BITFIELDS) {
            memcpy(s->Masks, info->bmiColors, sizeof(s->Masks));
        }
    }
    return s;
}

void SurfaceDestroy(SURFACE *s)
{
    if (!s)
        return;
    if (s->Header.Handle)
        GdiFreeHandle(&s->Header);
    if (s->Waits.Flink)
        RemoveEntryList(&s->Waits);
    SurfaceForgetWindow(s);
    if (s->Flags & SURF_OWNS_BITS) {
        if (s->Flags & SURF_CONTIGUOUS)
            MmFreeContiguousMemory(s->Bits);
        else
            W32Free(s->Bits);
    } else if ((s->Flags & SURF_USER_BITS) && s->UserBits && !(s->Flags & SURF_FOREIGN)) {
        PKPROCESS state = nullptr;
        BOOLEAN attached = s->UserOwner && s->UserOwner != PsGetCurrentProcess();
        if (attached)
            KeStackAttachProcess((PRKPROCESS)s->UserOwner, &state);
        if (s->UserViewBase) {
            ZwUnmapViewOfSection(NtCurrentProcess(), s->UserViewBase);
        } else {
            PVOID base = s->UserBits;
            SIZE_T size = 0;
            ZwFreeVirtualMemory(NtCurrentProcess(), &base, &size, MEM_RELEASE);
        }
        if (attached)
            KeUnstackDetachProcess(&state);
        if (s->UserOwner)
            ObDereferenceObject(s->UserOwner);
    }
    W32Free(s);
}

/*
 * the rectangles gdi draws are what the dwm shows of a window made without a border: all of each one, clipped, black
 * where the draw left no pixel.
 */
static void drawn_on_window(SURFACE *s, const RECT *r, const REGION *clip)
{
    REGION *unpainted = s->Unpainted;
    RECT overlap;
    if (!unpainted || !RectIntersect(&overlap, r, &unpainted->Extents))
        return;
    REGION drawn, hit;
    RgnInit(&drawn);
    RgnInit(&hit);
    RgnSetRect(&drawn, r);
    if (clip)
        RgnCombine(&drawn, &drawn, clip, RGN_AND);
    RgnCombine(&hit, unpainted, &drawn, RGN_AND);
    /* gdi writes alpha 255 into a device surface, so alpha 0 there is a pixel the draw left. */
    if ((s->Flags & SURF_DEVICE) && s->Bpp == 32)
        for (ULONG i = 0; i < hit.Count; i++)
            for (LONG y = hit.Rects[i].top; y < hit.Rects[i].bottom; y++) {
                PULONG row = (PULONG)(s->Bits + (LONG_PTR)y * s->Stride);
                for (LONG x = hit.Rects[i].left; x < hit.Rects[i].right; x++)
                    if (!(row[x] >> 24))
                        row[x] = 0xFF000000u;
            }
    RgnCombine(unpainted, unpainted, &drawn, RGN_DIFF);
    RgnFree(&hit);
    RgnFree(&drawn);
}

static void mark(SURFACE *s, const RECT *r, const REGION *clip, BOOLEAN drawn)
{
    RECT clipped, bounds = {0, 0, s->Width, s->Height};
    if (!RectIntersect(&clipped, r, &bounds))
        return;
    if (drawn)
        drawn_on_window(s, &clipped, clip);
    RECT dirty;
    RectUnion(&dirty, &s->Dirty, &clipped);
    SurfaceSetDirty(s, &dirty);
    if (ScreenHeldCount && s->Window) {
        RECT part;
        if (!clip)
            ScreenHeldDrawn(s, &clipped);
        for (ULONG i = 0; clip && i < clip->Count; i++)
            if (RectIntersect(&part, &clipped, &clip->Rects[i]))
                ScreenHeldDrawn(s, &part);
    }
    /* what a program draws into the screen is part of the screen. */
    if (s->Flags & SURF_VSCREEN)
        ScreenVirtualFlush(s, &clipped);
    else if (ScreenIsSurface(s))
        ScreenKeep(&clipped);
}

/* the draw touched the part of r inside the clip, all of r without one. */
void SurfaceMarkDrawn(SURFACE *s, const RECT *r, const REGION *clip)
{
    mark(s, r, clip, TRUE);
}

/* the pixels of r changed for the host without a draw, as when the dwm composes them anew. */
void SurfaceMarkDirty(SURFACE *s, const RECT *r)
{
    mark(s, r, nullptr, FALSE);
}

/* drops what a window surface keeps beside its pixels, as when UpdateLayeredWindow gives all of them with their alpha. */
void SurfaceForgetWindow(SURFACE *s)
{
    if (s->Unpainted) {
        RgnFree(s->Unpainted);
        W32Free(s->Unpainted);
        s->Unpainted = nullptr;
    }
    W32Free(s->Alpha);
    s->Alpha = nullptr;
}

PUCHAR SurfaceAlphaPlane(SURFACE *s)
{
    if (!s->Alpha)
        s->Alpha = W32Alloc((SIZE_T)s->Width * (SIZE_T)s->Height);
    return s->Alpha;
}

UCHAR SurfaceAlphaAt(const SURFACE *s, LONG x, LONG y)
{
    return s->Alpha ? s->Alpha[(SIZE_T)y * (SIZE_T)s->Width + (SIZE_T)x] : 0;
}

/*
 * a run of 32-bit pixels copied as they are, already in place at x, y of dst: a window surface keeps their alpha aside
 * and holds them opaque, and a copy out of one takes the alpha windows keeps there.
 */
void SurfaceCopiedAlpha(SURFACE *dst, LONG x, LONG y, const SURFACE *src, LONG sx, LONG sy, LONG count)
{
    PULONG d = (PULONG)(dst->Bits + (LONG_PTR)y * dst->Stride) + x;
    if (!(dst->Flags & SURF_DEVICE)) {
        if (src->Flags & SURF_DEVICE)
            for (LONG j = 0; j < count; j++)
                d[j] = (d[j] & 0xFFFFFF) | (ULONG)SurfaceAlphaAt(src, sx + j, sy) << 24;
        return;
    }
    if (src->Flags & SURF_DEVICE) {
        if (src->Alpha && SurfaceAlphaPlane(dst))
            memmove(dst->Alpha + (SIZE_T)y * (SIZE_T)dst->Width + (SIZE_T)x,
                    src->Alpha + (SIZE_T)sy * (SIZE_T)src->Width + (SIZE_T)sx, (SIZE_T)count);
        else if (dst->Alpha)
            memset(dst->Alpha + (SIZE_T)y * (SIZE_T)dst->Width + (SIZE_T)x, 0, (SIZE_T)count);
    } else {
        BOOLEAN any = dst->Alpha != nullptr;
        for (LONG j = 0; !any && j < count; j++)
            any = (d[j] >> 24) != 0;
        if (any && SurfaceAlphaPlane(dst))
            for (LONG j = 0; j < count; j++)
                dst->Alpha[(SIZE_T)y * (SIZE_T)dst->Width + (SIZE_T)(x + j)] = (UCHAR)(d[j] >> 24);
    }
    for (LONG j = 0; j < count; j++)
        d[j] |= 0xFF000000u;
}

/* what windows keeps as the alpha of count pixels of a window surface from x, y. */
void SurfaceSetAlpha(SURFACE *s, LONG x, LONG y, LONG count, UCHAR alpha)
{
    if (count <= 0 || (!alpha && !s->Alpha) || !SurfaceAlphaPlane(s))
        return;
    memset(s->Alpha + (SIZE_T)y * (SIZE_T)s->Width + (SIZE_T)x, alpha, (SIZE_T)count);
}

SURFACE *SurfaceLookup(HBITMAP bitmap)
{
    return (SURFACE *)GdiLookup(bitmap, GDI_TYPE_BITMAP);
}

/* ------------------------------------------------------------------ pixel access */

static UCHAR mask_shift(DWORD mask)
{
    return mask ? (UCHAR)__builtin_ctz(mask) : 0;
}

static ULONG expand_channel(DWORD value, DWORD mask)
{
    if (!mask)
        return 0;
    ULONG v = (value & mask) >> mask_shift(mask);
    ULONG bits = (ULONG)__builtin_popcount(mask);
    if (bits >= 8)
        return v >> (bits - 8);
    return (v * 255 + ((1u << bits) - 1) / 2) / ((1u << bits) - 1);
}

static DWORD pack_channel(ULONG v8, DWORD mask)
{
    if (!mask)
        return 0;
    ULONG bits = (ULONG)__builtin_popcount(mask);
    ULONG v = bits >= 8 ? v8 << (bits - 8) : (v8 * ((1u << bits) - 1) + 127) / 255;
    return (v << mask_shift(mask)) & mask;
}

static UCHAR nearest_color(const SURFACE *s, ULONG pixel)
{
    LONG r = (pixel >> 16) & 0xFF, g = (pixel >> 8) & 0xFF, b = pixel & 0xFF;
    ULONG best = 0, best_d = 0xFFFFFFFF;
    ULONG count = s->ColorCount ? s->ColorCount : (1u << s->Bpp);
    for (ULONG i = 0; i < count && i < 256; i++) {
        LONG dr = r - s->Colors[i].rgbRed, dg = g - s->Colors[i].rgbGreen, db = b - s->Colors[i].rgbBlue;
        ULONG d = (ULONG)(dr * dr + dg * dg + db * db);
        if (d < best_d) {
            best_d = d;
            best = i;
            if (!d)
                break;
        }
    }
    return (UCHAR)best;
}

ULONG SurfaceGetPixel(SURFACE *s, LONG x, LONG y)
{
    PUCHAR row = s->Bits + (LONG_PTR)y * s->Stride;
    switch (s->Bpp) {
    case 32:
        if (s->Flags & SURF_DEVICE)
            return (((PULONG)row)[x] & 0xFFFFFF) | (ULONG)SurfaceAlphaAt(s, x, y) << 24;
        return ((PULONG)row)[x];
    case 24: {
        PUCHAR p = row + x * 3;
        return (ULONG)p[0] | (ULONG)p[1] << 8 | (ULONG)p[2] << 16;
    }
    case 16: {
        USHORT v = ((PUSHORT)row)[x];
        return expand_channel(v, s->Masks[0]) << 16 | expand_channel(v, s->Masks[1]) << 8 | expand_channel(v, s->Masks[2]);
    }
    case 8:
    case 4:
    case 1: {
        ULONG index;
        if (s->Bpp == 8)
            index = row[x];
        else if (s->Bpp == 4)
            index = (row[x >> 1] >> ((x & 1) ? 0 : 4)) & 0xF;
        else
            index = (row[x >> 3] >> (7 - (x & 7))) & 1;
        RGBQUAD q = s->Colors[index];
        return (ULONG)q.rgbBlue | (ULONG)q.rgbGreen << 8 | (ULONG)q.rgbRed << 16;
    }
    }
    return 0;
}

/*
 * the bits of a pixel as the surface stores them: an index at 8 bits or less, the packed value at 16, all 32 bits
 * with alpha at 32. raster operations work on these, so WHITENESS gives index 0xff and alpha 0xff.
 */
ULONG SurfaceRawOf(SURFACE *s, ULONG pixel)
{
    switch (s->Bpp) {
    case 32:
        return pixel & 0xFFFFFF;
    case 24:
        return pixel & 0xFFFFFF;
    case 16:
        return pack_channel((pixel >> 16) & 0xFF, s->Masks[0]) | pack_channel((pixel >> 8) & 0xFF, s->Masks[1]) |
               pack_channel(pixel & 0xFF, s->Masks[2]);
    default:
        return nearest_color(s, pixel);
    }
}

ULONG SurfaceGetRaw(SURFACE *s, LONG x, LONG y)
{
    PUCHAR row = s->Bits + (LONG_PTR)y * s->Stride;
    switch (s->Bpp) {
    case 32:
        if (s->Flags & SURF_DEVICE)
            return (((PULONG)row)[x] & 0xFFFFFF) | (ULONG)SurfaceAlphaAt(s, x, y) << 24;
        return ((PULONG)row)[x];
    case 24:
        return (ULONG)row[x * 3] | (ULONG)row[x * 3 + 1] << 8 | (ULONG)row[x * 3 + 2] << 16;
    case 16:
        return ((PUSHORT)row)[x];
    case 8:
        return row[x];
    case 4:
        return (row[x >> 1] >> ((x & 1) ? 0 : 4)) & 0xF;
    case 1:
        return (row[x >> 3] >> (7 - (x & 7))) & 1;
    }
    return 0;
}

void SurfacePutRaw(SURFACE *s, LONG x, LONG y, ULONG raw)
{
    PUCHAR row = s->Bits + (LONG_PTR)y * s->Stride;
    switch (s->Bpp) {
    case 32:
        if (s->Flags & SURF_DEVICE) {
            SurfaceSetAlpha(s, x, y, 1, (UCHAR)(raw >> 24));
            raw |= 0xFF000000u;
        }
        ((PULONG)row)[x] = raw;
        break;
    case 24:
        row[x * 3] = (UCHAR)raw;
        row[x * 3 + 1] = (UCHAR)(raw >> 8);
        row[x * 3 + 2] = (UCHAR)(raw >> 16);
        break;
    case 16:
        ((PUSHORT)row)[x] = (USHORT)raw;
        break;
    case 8:
        row[x] = (UCHAR)raw;
        break;
    case 4:
        if (x & 1)
            row[x >> 1] = (UCHAR)((row[x >> 1] & 0xF0) | (raw & 0xF));
        else
            row[x >> 1] = (UCHAR)((row[x >> 1] & 0x0F) | (raw & 0xF) << 4);
        break;
    case 1:
        if (raw & 1)
            row[x >> 3] |= (UCHAR)(0x80 >> (x & 7));
        else
            row[x >> 3] &= (UCHAR)~(0x80 >> (x & 7));
        break;
    }
}

void SurfacePutPixel(SURFACE *s, LONG x, LONG y, ULONG pixel)
{
    PUCHAR row = s->Bits + (LONG_PTR)y * s->Stride;
    switch (s->Bpp) {
    case 32:
        if (s->Flags & SURF_DEVICE) {
            SurfaceSetAlpha(s, x, y, 1, (UCHAR)(pixel >> 24));
            pixel |= 0xFF000000u;
        }
        ((PULONG)row)[x] = pixel;
        break;
    case 24: {
        PUCHAR p = row + x * 3;
        p[0] = (UCHAR)pixel;
        p[1] = (UCHAR)(pixel >> 8);
        p[2] = (UCHAR)(pixel >> 16);
        break;
    }
    case 16:
        ((PUSHORT)row)[x] = (USHORT)(pack_channel((pixel >> 16) & 0xFF, s->Masks[0]) |
                                     pack_channel((pixel >> 8) & 0xFF, s->Masks[1]) | pack_channel(pixel & 0xFF, s->Masks[2]));
        break;
    case 8:
        row[x] = nearest_color(s, pixel);
        break;
    case 4: {
        UCHAR v = nearest_color(s, pixel);
        if (x & 1)
            row[x >> 1] = (UCHAR)((row[x >> 1] & 0xF0) | v);
        else
            row[x >> 1] = (UCHAR)((row[x >> 1] & 0x0F) | (v << 4));
        break;
    }
    case 1: {
        UCHAR bit = (UCHAR)(0x80 >> (x & 7));
        if (nearest_color(s, pixel))
            row[x >> 3] |= bit;
        else
            row[x >> 3] &= (UCHAR)~bit;
        break;
    }
    }
}

/* ------------------------------------------------------------------ dib helpers */

typedef struct DIB_DESC {
    LONG Width;
    LONG Height; /* positive. */
    BOOLEAN TopDown;
    UCHAR Bpp;
    LONG Stride;
    ULONG Compression;
    ULONG Colors;
    ULONG HeaderSize; /* header plus color table or masks, in bytes. */
} DIB_DESC;

/* allow_rle accepts the run length formats, only valid for a source: 8 or 4 bits, bottom up, sized by biSizeImage. */
static BOOLEAN describe_dib_rle(const BITMAPINFO *info, UINT usage, DIB_DESC *d, BOOLEAN allow_rle)
{
    const BITMAPINFOHEADER *h = &info->bmiHeader;
    if (h->biSize < sizeof(BITMAPINFOHEADER) && h->biSize != 12)
        return FALSE;
    if (h->biSize == 12) /* BITMAPCOREHEADER is not supported. */
        return FALSE;
    if (h->biWidth <= 0 || h->biHeight == 0 || h->biWidth > 32768 || h->biHeight > 32768 || h->biHeight < -32768)
        return FALSE;
    d->Width = h->biWidth;
    d->TopDown = h->biHeight < 0;
    d->Height = d->TopDown ? -h->biHeight : h->biHeight;
    d->Bpp = (UCHAR)h->biBitCount;
    d->Compression = h->biCompression;
    if (d->Bpp != 1 && d->Bpp != 4 && d->Bpp != 8 && d->Bpp != 16 && d->Bpp != 24 && d->Bpp != 32)
        return FALSE;
    if (allow_rle && d->Compression == BI_RLE8 && d->Bpp == 8 && !d->TopDown && h->biSizeImage) {
        /* decoded as an 8 bit bitmap. */
    } else if (allow_rle && d->Compression == BI_RLE4 && d->Bpp == 4 && !d->TopDown && h->biSizeImage) {
        /* decoded as a 4 bit bitmap. */
    } else if (d->Compression != BI_RGB && d->Compression != BI_BITFIELDS) {
        return FALSE;
    }
    d->Stride = dib_stride(d->Width, d->Bpp);
    /* a count of colours past the format is cut to it, and DIB_PAL_INDICES comes with no table. */
    d->Colors = d->Bpp <= 8 ? (h->biClrUsed && h->biClrUsed < 1u << d->Bpp ? h->biClrUsed : 1u << d->Bpp) : 0;
    d->HeaderSize = h->biSize + (d->Compression == BI_BITFIELDS && h->biSize == sizeof(BITMAPINFOHEADER) ? 12 : 0) +
                    d->Colors * (usage == DIB_PAL_COLORS ? 2 : usage == 2 ? 0 : 4);
    return TRUE;
}

static BOOLEAN describe_dib(const BITMAPINFO *info, UINT usage, DIB_DESC *d)
{
    return describe_dib_rle(info, usage, d, FALSE);
}

static BITMAPINFO *capture_info(const BITMAPINFO *user, UINT usage, DIB_DESC *d, BOOLEAN allow_rle)
{
    BITMAPINFOHEADER h;
    if (!NT_SUCCESS(MimeCopyFromUser(&h, user, sizeof(h))))
        return nullptr;
    BITMAPINFO *info = W32Alloc(sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD) + 16);
    if (!info)
        return nullptr;
    info->bmiHeader = h;
    if (h.biSize > 4096 || !describe_dib_rle(info, usage, d, allow_rle)) {
        W32Free(info);
        return nullptr;
    }
    SIZE_T table = d->HeaderSize - h.biSize;
    if (table && !NT_SUCCESS(MimeCopyFromUser(info->bmiColors, (const UCHAR *)user + h.biSize, table))) {
        W32Free(info);
        return nullptr;
    }
    info->bmiHeader.biClrUsed = d->Colors;
    /* a BITMAPV4HEADER or BITMAPV5HEADER has its masks inside, at 40. */
    if (d->Compression == BI_BITFIELDS && h.biSize >= 52 &&
        !NT_SUCCESS(MimeCopyFromUser(info->bmiColors, (const UCHAR *)user + sizeof(BITMAPINFOHEADER), 12))) {
        W32Free(info);
        return nullptr;
    }
    if (usage == DIB_PAL_COLORS) {
        /* palette indices: map to the default palette, which starts with the static colors. */
        for (ULONG i = 0; i < d->Colors; i++)
            info->bmiColors[i] = (RGBQUAD){0, 0, 0, 0};
    }
    info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    return info;
}

static SURFACE *wrap_dib_bits(const DIB_DESC *d, const BITMAPINFO *info, PVOID bits, ULONG lines, ULONG start)
{
    /* bits hold `lines` scanlines starting at scan `start` counted from the bottom. */
    LONG height = (LONG)lines;
    PUCHAR first;
    LONG stride;
    if (d->TopDown) {
        first = bits;
        stride = d->Stride;
    } else {
        first = (PUCHAR)bits + (SIZE_T)(height - 1) * (SIZE_T)d->Stride;
        stride = -d->Stride;
    }
    (void)start;
    return SurfaceWrap(d->Width, height, d->Bpp, first, stride, info);
}

/* ------------------------------------------------------------------ pattern brushes */

/* a copy of a surface in its own format, which a pattern brush keeps: the bitmap may go while the brush stays. */
static SURFACE *copy_surface(SURFACE *src)
{
    SURFACE *s = SurfaceCreate(src->Width, src->Height, src->Bpp, 0);
    if (!s)
        return nullptr;
    memcpy(s->Colors, src->Colors, sizeof(s->Colors));
    memcpy(s->Masks, src->Masks, sizeof(s->Masks));
    s->ColorCount = src->ColorCount;
    for (LONG y = 0; y < src->Height; y++)
        for (LONG x = 0; x < src->Width; x++)
            SurfacePutRaw(s, x, y, SurfaceGetRaw(src, x, y));
    return s;
}

/*
 * CreatePatternBrush passes the bitmap, whether a pen asks and whether it is BS_PATTERN8X8. a monochrome pattern
 * takes the text and background colours of the dc it draws in, any other its own colours.
 */
HBRUSH NTAPI NtGdiCreatePatternBrushInternal(HBITMAP bitmap, BOOL pen, BOOL b8x8)
{
    UserEnter();
    SURFACE *src = SurfaceLookup(bitmap);
    SURFACE *pattern = src ? copy_surface(src) : nullptr;
    BRUSH *b = pattern ? GdiCreateBrush(BS_PATTERN, 0, (ULONG_PTR)bitmap) : nullptr;
    if (b)
        b->Pattern = pattern;
    else
        SurfaceDestroy(pattern);
    UserLeave();
    return b ? (HBRUSH)b->Header.Handle : nullptr;
}

/*
 * CreateDIBPatternBrushPt passes the packed dib with its header made a BITMAPINFOHEADER, the usage, its size, whether
 * it is BS_DIBPATTERN8X8, whether a pen asks, and the program's own pointer, which GetObject gives back as lbHatch.
 * the pattern is kept in 32 bits with the colours of the dib, a monochrome one too.
 */
HBRUSH NTAPI NtGdiCreateDIBBrush(PVOID packed, ULONG usage, UINT size, BOOL b8x8, BOOL pen, PVOID client)
{
    DIB_DESC d;
    if (usage > DIB_PAL_COLORS || size < sizeof(BITMAPINFOHEADER))
        return nullptr;
    BITMAPINFO *info = capture_info(packed, usage, &d, FALSE);
    if (!info)
        return nullptr;
    SIZE_T bytes = (SIZE_T)d.Stride * (SIZE_T)d.Height;
    PUCHAR bits = d.HeaderSize <= size && bytes <= size - d.HeaderSize ? W32Alloc(bytes) : nullptr;
    HBRUSH h = nullptr;
    if (bits && NT_SUCCESS(MimeCopyFromUser(bits, (const UCHAR *)packed + d.HeaderSize, bytes))) {
        UserEnter();
        SURFACE *view = wrap_dib_bits(&d, info, bits, (ULONG)d.Height, 0);
        SURFACE *pattern = view ? SurfaceCreate(d.Width, d.Height, 32, 0) : nullptr;
        if (pattern)
            for (LONG y = 0; y < d.Height; y++)
                for (LONG x = 0; x < d.Width; x++)
                    SurfacePutPixel(pattern, x, y, SurfaceGetPixel(view, x, y) & 0xFFFFFF);
        BRUSH *b = pattern ? GdiCreateBrush(BS_DIBPATTERNPT, usage,
                                            (ULONG_PTR)client) : nullptr;
        if (b)
            b->Pattern = pattern;
        else
            SurfaceDestroy(pattern);
        if (view)
            W32Free(view);
        if (b)
            h = (HBRUSH)b->Header.Handle;
        UserLeave();
    }
    W32Free(bits);
    W32Free(info);
    return h;
}

/* ------------------------------------------------------------------ bitmap services */

HBITMAP NTAPI NtGdiCreateBitmap(int width, int height, UINT planes, UINT bpp, const void *bits)
{
    if (width <= 0 || height <= 0)
        return nullptr;
    /* measured on windows 11: the planes times the bits is the depth, 0 is 1, and more than 32 is refused. */
    bpp = planes > 32 || bpp > 32 ? 33 : planes * bpp;
    if (bpp > 32) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    UCHAR depth = bpp <= 1 ? 1 : bpp <= 4 ? 4 : bpp <= 8 ? 8 : bpp <= 16 ? 16 : bpp <= 24 ? 24 : 32;
    UserEnter();
    SURFACE *s = SurfaceCreate(width, height, depth, 0);
    HBITMAP h = nullptr;
    if (s && GdiCreateHandle(&s->Header, GDI_TYPE_BITMAP)) {
        h = (HBITMAP)s->Header.Handle;
        if (bits) {
            SIZE_T size = (SIZE_T)s->Stride * (SIZE_T)height;
            if (!NT_SUCCESS(MimeCopyFromUser(s->Bits, bits, size)))
                memset(s->Bits, 0, size);
        }
    } else if (s) {
        SurfaceDestroy(s);
    }
    UserLeave();
    return h;
}

HBITMAP NTAPI NtGdiCreateCompatibleBitmap(HDC hdc, int width, int height)
{
    if (width < 0 || height < 0)
        return nullptr;
    /* measured on windows 11: a size of 0 is the stock bitmap. */
    if (!width || !height)
        return GdiStockBitmap() ? (HBITMAP)GdiStockBitmap()->Header.Handle : nullptr;
    UserEnter();
    DC *dc = DcLookup(hdc);
    UCHAR bpp = 32;
    if (dc && dc->Surface && (dc->Flags & DC_MEMORY))
        bpp = dc->Surface->Bpp;
    SURFACE *s = dc ? SurfaceCreate(width, height, bpp, 0) : nullptr;
    HBITMAP h = nullptr;
    if (s && GdiCreateHandle(&s->Header, GDI_TYPE_BITMAP)) {
        h = (HBITMAP)s->Header.Handle;
        if (bpp <= 8 && dc->Surface) {
            memcpy(s->Colors, dc->Surface->Colors, sizeof(s->Colors));
            s->ColorCount = dc->Surface->ColorCount;
        }
    } else if (s) {
        SurfaceDestroy(s);
    }
    UserLeave();
    return h;
}

HBITMAP NTAPI NtGdiCreateDIBSection(HDC hdc, HANDLE section, DWORD offset, const BITMAPINFO *user_info, UINT usage,
                                     UINT header_size, ULONG flags, ULONG_PTR color_space, PVOID *bits_out)
{
    PVOID user = nullptr, view_base = nullptr;
    if (bits_out && !NT_SUCCESS(MimeCopyToUser(bits_out, &user, sizeof(user))))
        return nullptr;
    DIB_DESC d;
    BITMAPINFO *info = capture_info(user_info, usage, &d, FALSE);
    if (!info) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    SIZE_T size = (SIZE_T)d.Stride * (SIZE_T)d.Height;
    NTSTATUS status = STATUS_SUCCESS;
    if (section) {
        PVOID object = nullptr;
        ACCESS_MASK access = 0;
        status = offset & 3 ? STATUS_INVALID_PARAMETER :
            ObReferenceHandle(section, MmSectionObjectType, KeGetPreviousMode(), &object, &access);
        if (NT_SUCCESS(status)) {
            if ((access & (SECTION_MAP_READ | SECTION_MAP_WRITE)) != (SECTION_MAP_READ | SECTION_MAP_WRITE)) {
                status = STATUS_ACCESS_DENIED;
            } else {
                SIZE_T view_size = size + (offset & 0xffff);
                status = MmMapWritableSection(object, PsGetCurrentProcess(), &view_base,
                                                   offset & ~0xffffull, &view_size);
                if (NT_SUCCESS(status))
                    user = (PUCHAR)view_base + (offset & 0xffff);
            }
            ObDereferenceObject(object);
        }
    } else {
        SIZE_T alloc = size;
        status = ZwAllocateVirtualMemory(NtCurrentProcess(), &user, 0, &alloc, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    }
    if (!NT_SUCCESS(status)) {
        W32SetLastError(section ? ERROR_INVALID_PARAMETER : ERROR_NOT_ENOUGH_MEMORY);
        W32Free(info);
        return nullptr;
    }
    UserEnter();
    SURFACE *s = W32Alloc(sizeof(SURFACE));
    HBITMAP h = nullptr;
    if (s) {
        s->Width = d.Width;
        s->Height = d.Height;
        s->Bpp = d.Bpp;
        s->Flags = SURF_USER_BITS | (d.TopDown ? SURF_TOPDOWN : 0);
        s->UserBits = user;
        s->UserSize = size;
        s->UserViewBase = view_base;
        s->UserSection = section;
        s->UserSectionOffset = section ? offset : 0;
        s->Stride = d.TopDown ? d.Stride : -d.Stride;
        s->Bits = d.TopDown ? (PUCHAR)user : (PUCHAR)user + (SIZE_T)(d.Height - 1) * (SIZE_T)d.Stride;
        default_masks(s);
        s->Info = info->bmiHeader;
        s->Info.biSizeImage = (DWORD)size;
        if (d.Bpp <= 8) {
            /* measured on windows 11: the table is whole whatever biClrUsed says, black past the colors given. */
            memset(s->Colors, 0, sizeof(s->Colors));
            memcpy(s->Colors, info->bmiColors, d.Colors * sizeof(RGBQUAD));
            for (ULONG i = 0; i < d.Colors; i++)
                s->Colors[i].rgbReserved = 0;
            s->ColorCount = (USHORT)(1u << d.Bpp);
            s->Info.biClrUsed = 1u << d.Bpp;
        } else {
            s->Info.biClrUsed = 0;
            if (d.Compression == BI_BITFIELDS)
                memcpy(s->Masks, info->bmiColors, sizeof(s->Masks));
        }
        if (GdiCreateHandle(&s->Header, GDI_TYPE_BITMAP)) {
            h = (HBITMAP)s->Header.Handle;
            s->UserOwner = PsGetCurrentProcess();
            ObReferenceObject(s->UserOwner);
        } else {
            W32Free(s);
        }
    }
    UserLeave();
    W32Free(info);
    if (!h) {
        if (view_base) {
            ZwUnmapViewOfSection(NtCurrentProcess(), view_base);
        } else {
            SIZE_T zero = 0;
            ZwFreeVirtualMemory(NtCurrentProcess(), &user, &zero, MEM_RELEASE);
        }
        W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return nullptr;
    }
    if (bits_out && !NT_SUCCESS(MimeCopyToUser(bits_out, &user, sizeof(user)))) {
        NtGdiDeleteObjectApp(h);
        return nullptr;
    }
    return h;
}

/*
 * the color table of the bitmap a dc holds, NtGdiDoPalette 4 and 5. measured on windows 11: a dib section of 8 bits
 * a pixel or fewer has one, and a monochrome bitmap reads as black and white and takes no change. anything else is
 * an invalid handle. the reserved byte is not kept.
 */
ULONG GdiDibColorTable(HDC hdc, WORD start, WORD count, PVOID user_entries, BOOLEAN set)
{
    if (!user_entries || !count)
        return 0;
    RGBQUAD entries[256];
    ULONG n = 0;
    BOOLEAN table = FALSE;
    UserEnter();
    DC *dc = DcLookup(hdc);
    SURFACE *s = dc ? dc->Surface : nullptr;
    BOOLEAN section = s && (s->Flags & SURF_USER_BITS) && s->Bpp <= 8;
    if (section || (s && s->Bpp == 1 && !set)) {
        table = TRUE;
        ULONG have = section ? s->ColorCount : 2;
        if (start < have)
            n = have - start < count ? have - start : count;
        if (!n) {
        } else if (!section) {
            static const RGBQUAD mono[2] = {{0, 0, 0, 0}, {0xFF, 0xFF, 0xFF, 0}};
            memcpy(entries, mono + start, n * sizeof(RGBQUAD));
        } else if (!set) {
            memcpy(entries, s->Colors + start, n * sizeof(RGBQUAD));
        } else if (NT_SUCCESS(MimeCopyFromUser(entries, user_entries, n * sizeof(RGBQUAD)))) {
            for (ULONG i = 0; i < n; i++)
                entries[i].rgbReserved = 0;
            memcpy(s->Colors + start, entries, n * sizeof(RGBQUAD));
            RECT all = {0, 0, s->Width, s->Height};
            SurfaceMarkDirty(s, &all);
        } else {
            n = 0;
        }
    }
    if (!table)
        W32SetLastError(ERROR_INVALID_HANDLE);
    UserLeave();
    if (n && !set && !NT_SUCCESS(MimeCopyToUser(user_entries, entries, n * sizeof(RGBQUAD))))
        n = 0;
    return n;
}

/* ------------------------------------------------------------------ dcs over caller memory */

/*
 * D3DKMTCreateDCFromMemory: a memory dc over the caller's memory, rows top down at the caller's pitch. ddraw draws
 * on its surfaces with gdi this way. the memory stays the caller's.
 */
NTSTATUS NTAPI NtGdiDdDDICreateDCFromMemory(D3DKMT_CREATEDCFROMMEMORY *user_desc)
{
    D3DKMT_CREATEDCFROMMEMORY d;
    if (!user_desc || !NT_SUCCESS(MimeCopyFromUser(&d, user_desc, sizeof(d))))
        return STATUS_INVALID_PARAMETER;
    UCHAR bpp;
    DWORD masks[3] = {};
    switch (d.Format) {
    case D3DDDIFMT_A8R8G8B8:
    case D3DDDIFMT_X8R8G8B8:
        bpp = 32;
        masks[0] = 0x00FF0000, masks[1] = 0x0000FF00, masks[2] = 0x000000FF;
        break;
    case D3DDDIFMT_R8G8B8:
        bpp = 24;
        masks[0] = 0x00FF0000, masks[1] = 0x0000FF00, masks[2] = 0x000000FF;
        break;
    case D3DDDIFMT_R5G6B5:
        bpp = 16;
        masks[0] = 0xF800, masks[1] = 0x07E0, masks[2] = 0x001F;
        break;
    case D3DDDIFMT_X1R5G5B5:
    case D3DDDIFMT_A1R5G5B5:
        bpp = 16;
        masks[0] = 0x7C00, masks[1] = 0x03E0, masks[2] = 0x001F;
        break;
    case D3DDDIFMT_P8:
        bpp = 8;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }
    if (!d.pMemory || !d.Width || !d.Height || d.Width > 32768 || d.Height > 32768 ||
        (ULONG64)d.Pitch < ((ULONG64)d.Width * bpp + 7) / 8 || (bpp == 8 && !d.pColorTable))
        return STATUS_INVALID_PARAMETER;
    PALETTEENTRY table[256];
    if (bpp == 8 && !NT_SUCCESS(MimeCopyFromUser(table, d.pColorTable, sizeof(table))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    NTSTATUS status = STATUS_NO_MEMORY;
    SURFACE *s = W32Alloc(sizeof(SURFACE));
    DC *dc = s ? DcCreate(DC_MEMORY) : nullptr;
    if (dc) {
        s->Width = (LONG)d.Width;
        s->Height = (LONG)d.Height;
        s->Bpp = bpp;
        s->Flags = SURF_USER_BITS | SURF_FOREIGN | SURF_TOPDOWN;
        s->UserBits = d.pMemory;
        s->UserSize = (SIZE_T)d.Pitch * d.Height;
        s->Stride = (LONG)d.Pitch;
        s->Bits = d.pMemory;
        memcpy(s->Masks, masks, sizeof(masks));
        s->Info = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), (LONG)d.Width, -(LONG)d.Height, 1, bpp,
                                     bpp == 16 ? BI_BITFIELDS : BI_RGB};
        s->Info.biSizeImage = (DWORD)s->UserSize;
        if (bpp == 8) {
            for (ULONG i = 0; i < 256; i++)
                s->Colors[i] = (RGBQUAD){table[i].peBlue, table[i].peGreen, table[i].peRed, 0};
            s->ColorCount = 256;
        }
        DC *ref = d.hDeviceDc ? DcLookup(d.hDeviceDc) : nullptr;
        if (ref) {
            dc->Dpi = ref->Dpi;
            dc->Awareness = ref->Awareness;
        }
        if (GdiCreateHandle(&s->Header, GDI_TYPE_BITMAP)) {
            DcSetSurface(dc, s);
            d.hDc = (HDC)dc->Header.Handle;
            d.hBitmap = s->Header.Handle;
            status = STATUS_SUCCESS;
        }
    }
    if (!NT_SUCCESS(status)) {
        if (dc)
            DcFree(dc);
        W32Free(s);
    }
    UserLeave();
    if (NT_SUCCESS(status) && !NT_SUCCESS(MimeCopyToUser(&user_desc->hDc, &d.hDc, sizeof(d.hDc) + sizeof(d.hBitmap))))
        status = STATUS_INVALID_PARAMETER;
    return status;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyDCFromMemory(const D3DKMT_DESTROYDCFROMMEMORY *user_desc)
{
    D3DKMT_DESTROYDCFROMMEMORY d;
    if (!user_desc || !NT_SUCCESS(MimeCopyFromUser(&d, user_desc, sizeof(d))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    DC *dc = DcLookup(d.hDc);
    SURFACE *s = SurfaceLookup(d.hBitmap);
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    if (dc && s && dc->Surface == s && (s->Flags & SURF_FOREIGN)) {
        GdiDeleteObject(&dc->Header);
        GdiDeleteObject(&s->Header);
        status = STATUS_SUCCESS;
    }
    UserLeave();
    return status;
}

/*
 * the table GetDIBits gives a bitmap of more than 8 bits read at 8 bits or less: black and white, the 16 colours of
 * vga, or at 8 bits the 20 static colours at both ends and between them 8 levels of red and green and 4 of blue, as the
 * index i makes them.
 */
static void default_dib_table(UCHAR bpp, RGBQUAD *out)
{
    static const ULONG low[10] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xc0c0c0,
                                  0xc0dcc0, 0xa6caf0};
    static const ULONG high[10] = {0xfffbf0, 0xa0a0a4, 0x808080, 0xff0000, 0x00ff00, 0xffff00, 0x0000ff, 0xff00ff,
                                   0x00ffff, 0xffffff};
    static const ULONG vga[16] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0x808080,
                                  0xc0c0c0, 0xff0000, 0x00ff00, 0xffff00, 0x0000ff, 0xff00ff, 0x00ffff, 0xffffff};
    ULONG n = 1u << bpp;
    for (ULONG i = 0; i < n && i < 256; i++) {
        ULONG v;
        if (bpp == 1)
            v = i ? 0xffffff : 0;
        else if (bpp == 4)
            v = vga[i];
        else if (i < 10)
            v = low[i];
        else if (i >= 246)
            v = high[i - 246];
        else
            v = (i % 8) * 0x20 << 16 | ((i / 8) % 8) * 0x20 << 8 | (i / 64) * 0x40;
        out[i] = (RGBQUAD){(BYTE)v, (BYTE)(v >> 8), (BYTE)(v >> 16), 0};
    }
}

/*
 * as win32kfull's GreGetDIBitsInternalWorker. gdi32 passes the header as the program gave it, a BITMAPCOREHEADER
 * too. a query, biBitCount 0, zeroes the header and fills a BITMAPINFOHEADER of the bitmap, with BI_BITFIELDS at 16 and
 * 32 bits and biClrUsed the size of the table. otherwise the header becomes a BITMAPINFOHEADER with biSizeImage,
 * the masks or the table follow it at 40, and without bits the call answers 1 with the width and height left as the
 * caller gave them. bits narrower or wider than the bitmap are clipped to it.
 */
int NTAPI NtGdiGetDIBitsInternal(HDC hdc, HBITMAP bitmap, UINT start, UINT lines, PVOID bits, BITMAPINFO *user_info,
                                 UINT usage, UINT max_bits, UINT max_info)
{
    UCHAR raw[124];
    ULONG size;
    if (!user_info || !NT_SUCCESS(MimeCopyFromUser(&size, user_info, sizeof(size))))
        return 0;
    BOOLEAN core = size == sizeof(BITMAPCOREHEADER);
    if (!core && (size < sizeof(BITMAPINFOHEADER) || size > sizeof(raw)))
        return 0;
    if (!NT_SUCCESS(MimeCopyFromUser(raw, user_info, size)))
        return 0;
    BITMAPINFOHEADER h;
    if (core) {
        const BITMAPCOREHEADER *c = (const BITMAPCOREHEADER *)raw;
        h = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), c->bcWidth, c->bcHeight, c->bcPlanes, c->bcBitCount, BI_RGB};
    } else {
        memcpy(&h, raw, sizeof(h));
    }
    if (!lines)
        bits = nullptr;
    UserEnter();
    SURFACE *s = SurfaceLookup(bitmap);
    if (!s || usage > DIB_PAL_COLORS) {
        UserLeave();
        return 0;
    }
    if (h.biBitCount == 0) {
        UCHAR bpp = s->Bpp;
        if (core) {
            BITMAPCOREHEADER out = {sizeof(BITMAPCOREHEADER), (WORD)s->Width, (WORD)s->Height, 1, bpp >= 16 ? 24 : bpp};
            UserLeave();
            return NT_SUCCESS(MimeCopyToUser(user_info, &out, sizeof(out))) ? 1 : 0;
        }
        /* only the 40 bytes of a BITMAPINFOHEADER change, what a longer header has after them stays. */
        memset(raw, 0, sizeof(BITMAPINFOHEADER));
        BITMAPINFOHEADER *out = (BITMAPINFOHEADER *)raw;
        *out = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), s->Width, s->Height, 1, bpp};
        out->biCompression = bpp == 16 || bpp == 32 ? BI_BITFIELDS : BI_RGB;
        out->biSizeImage = (DWORD)(dib_stride(s->Width, bpp) * s->Height);
        out->biClrUsed = out->biClrImportant = bpp <= 8 ? 1u << bpp : 0;
        UserLeave();
        return NT_SUCCESS(MimeCopyToUser(user_info, raw, sizeof(BITMAPINFOHEADER))) ? 1 : 0;
    }
    DIB_DESC d;
    BITMAPINFO tmp_info;
    tmp_info.bmiHeader = h;
    tmp_info.bmiHeader.biClrUsed = 0;
    if (!describe_dib(&tmp_info, DIB_RGB_COLORS, &d)) {
        UserLeave();
        return 0;
    }
    /* the header as windows leaves it: 40 bytes, the size of the image, no count of colours. */
    if (!core) {
        memset(raw + sizeof(BITMAPINFOHEADER), 0, size - sizeof(BITMAPINFOHEADER));
        h.biSize = sizeof(BITMAPINFOHEADER);
        h.biPlanes = 1;
        if (h.biCompression == BI_RGB || h.biCompression == BI_BITFIELDS)
            h.biSizeImage = (DWORD)((SIZE_T)d.Stride * d.Height);
        h.biClrUsed = h.biClrImportant = 0;
        memcpy(raw, &h, sizeof(h));
    }
    /* the masks of BI_BITFIELDS or the table, after the header. */
    union {
        DWORD Masks[3];
        RGBQUAD Quads[256];
        WORD Indices[256];
        RGBTRIPLE Triples[256];
    } table;
    SIZE_T table_size = 0;
    RGBQUAD out_colors[256];
    if (h.biCompression == BI_BITFIELDS && (d.Bpp == 16 || d.Bpp == 32)) {
        if (d.Bpp == 32)
            table.Masks[0] = 0xFF0000, table.Masks[1] = 0xFF00, table.Masks[2] = 0xFF;
        else if (s->Bpp == 16)
            memcpy(table.Masks, s->Masks, sizeof(table.Masks));
        else
            table.Masks[0] = 0x7C00, table.Masks[1] = 0x3E0, table.Masks[2] = 0x1F;
        table_size = sizeof(table.Masks);
    } else if (d.Bpp <= 8) {
        ULONG n = 1u << d.Bpp;
        RGBQUAD *colors = out_colors;
        if (s->Bpp > 8 || s->Bpp != d.Bpp)
            default_dib_table(d.Bpp, colors);
        else
            memcpy(colors, s->Colors, n * sizeof(RGBQUAD));
        for (ULONG i = 0; i < n; i++) {
            if (usage == DIB_PAL_COLORS)
                table.Indices[i] = (WORD)i;
            else if (core)
                table.Triples[i] = (RGBTRIPLE){colors[i].rgbBlue, colors[i].rgbGreen, colors[i].rgbRed};
            else
                table.Quads[i] = colors[i];
        }
        table_size = n * (usage == DIB_PAL_COLORS ? sizeof(WORD) : core ? sizeof(RGBTRIPLE) : sizeof(RGBQUAD));
    }
    int result = 0;
    if (!bits) {
        result = 1;
    } else if (start < (UINT)s->Height) {
        if (lines > (UINT)s->Height - start)
            lines = (UINT)s->Height - start;
        if (lines > (UINT)d.Height)
            lines = (UINT)d.Height;
        LONG width = d.Width < s->Width ? d.Width : s->Width;
        PUCHAR buffer = W32Alloc((SIZE_T)d.Stride * lines);
        SURFACE *dst = buffer ? SurfaceWrap(d.Width, (LONG)lines, d.Bpp, buffer, d.Stride, nullptr) : nullptr;
        if (dst) {
            if (d.Bpp <= 8) {
                memcpy(dst->Colors, out_colors, (SIZE_T)(1u << d.Bpp) * sizeof(RGBQUAD));
                dst->ColorCount = (USHORT)(1u << d.Bpp);
            } else if (h.biCompression == BI_BITFIELDS) {
                memcpy(dst->Masks, table.Masks, sizeof(table.Masks));
            }
            /* scan `start` counts from the bottom; a bottom up buffer starts with it, a top down one ends with it. */
            for (UINT i = 0; i < lines; i++) {
                LONG src_y = s->Height - 1 - (LONG)(start + i);
                LONG dst_y = d.TopDown ? (LONG)(lines - 1 - i) : (LONG)i;
                for (LONG x = 0; x < width; x++)
                    SurfacePutPixel(dst, x, dst_y, SurfaceGetPixel(s, x, src_y));
            }
            if (NT_SUCCESS(MimeCopyToUser(bits, buffer, (SIZE_T)d.Stride * lines)))
                result = (int)lines;
        }
        W32Free(dst);
        W32Free(buffer);
    }
    UserLeave();
    if (result) {
        if (core) {
            if (table_size)
                MimeCopyToUser((PUCHAR)user_info + sizeof(BITMAPCOREHEADER), &table, table_size);
        } else if (!NT_SUCCESS(MimeCopyToUser(user_info, raw, size)) ||
                   (table_size && !NT_SUCCESS(MimeCopyToUser((PUCHAR)user_info + sizeof(BITMAPINFOHEADER), &table,
                                                             table_size)))) {
            result = 0;
        }
    }
    return result;
}

/*
 * decodes run length coded rows into a 32 bit bottom up buffer. pixels a code covers get alpha 255, the others stay
 * 0, so blending the result leaves whatever a skip or an early end of line did not cover untouched, as drawing a
 * coded bitmap does. rows count from the bottom, like the codes. truncated or out of range codes stop the decoding
 * and keep what was drawn.
 */
static void decode_rle(const UCHAR *code, SIZE_T size, BOOLEAN four, LONG width, LONG height, const RGBQUAD *colors,
                       ULONG color_count, PULONG out)
{
    LONG x = 0, y = 0;
    SIZE_T i = 0;
    ULONG stride = (ULONG)width;
    while (i + 1 < size) {
        UCHAR count = code[i], value = code[i + 1];
        i += 2;
        if (count) {
            /* a run of one color, or in the 4 bit form of two colors in turn. */
            for (UCHAR n = 0; n < count; n++) {
                UCHAR index = four ? ((n & 1) ? (value & 15) : (value >> 4)) : value;
                if (x < width && y < height) {
                    RGBQUAD c = index < color_count ? colors[index] : (RGBQUAD){0, 0, 0, 0};
                    out[(ULONG)y * stride + (ULONG)x] = 0xFF000000u | (ULONG)c.rgbRed << 16 | (ULONG)c.rgbGreen << 8 |
                                                         c.rgbBlue;
                }
                x++;
            }
            continue;
        }
        if (value == 0) {
            x = 0;
            y++;
        } else if (value == 1) {
            return;
        } else if (value == 2) {
            if (i + 1 >= size)
                return;
            x += code[i];
            y += code[i + 1];
            i += 2;
        } else {
            /* absolute mode: value pixels follow, the bytes padded to a word. */
            SIZE_T bytes = four ? ((SIZE_T)value + 1) / 2 : value;
            if (i + bytes > size)
                bytes = size - i;
            for (UCHAR n = 0; n < value; n++) {
                SIZE_T at = four ? (SIZE_T)(n >> 1) : (SIZE_T)n;
                if (at >= bytes)
                    break;
                UCHAR index = four ? ((n & 1) ? (code[i + at] & 15) : (code[i + at] >> 4)) : code[i + at];
                if (x < width && y < height) {
                    RGBQUAD c = index < color_count ? colors[index] : (RGBQUAD){0, 0, 0, 0};
                    out[(ULONG)y * stride + (ULONG)x] = 0xFF000000u | (ULONG)c.rgbRed << 16 | (ULONG)c.rgbGreen << 8 |
                                                         c.rgbBlue;
                }
                x++;
            }
            i += bytes;
            if (bytes & 1)
                i++;
        }
        if (y >= height)
            return;
    }
}

/*
 * captures caller dib bits into a temporary kernel surface. a run length coded source comes back as 32 bits with
 * alpha and sets *rle: it has to be blended, not copied.
 */
static SURFACE *capture_dib(const void *bits, const BITMAPINFO *user_info, UINT usage, ULONG lines, PVOID *buffer,
                            BITMAPINFO **info_out, BOOLEAN *rle)
{
    DIB_DESC d;
    *rle = FALSE;
    BITMAPINFO *info = capture_info(user_info, usage, &d, TRUE);
    if (!info)
        return nullptr;
    if (d.Compression == BI_RLE8 || d.Compression == BI_RLE4) {
        SIZE_T size = info->bmiHeader.biSizeImage;
        SIZE_T pixels = (SIZE_T)d.Width * (SIZE_T)d.Height * sizeof(ULONG);
        PUCHAR code = size <= 0x4000000 ? W32Alloc(size) : nullptr;
        PULONG decoded = pixels <= 0x20000000 ? W32Alloc(pixels) : nullptr;
        if (!code || !decoded || !NT_SUCCESS(MimeCopyFromUser(code, bits, size))) {
            W32Free(code);
            W32Free(decoded);
            W32Free(info);
            return nullptr;
        }
        decode_rle(code, size, d.Compression == BI_RLE4, d.Width, d.Height, info->bmiColors, d.Colors, decoded);
        W32Free(code);
        DIB_DESC wide = d;
        wide.Bpp = 32;
        wide.Stride = d.Width * 4;
        wide.TopDown = FALSE;
        wide.Compression = BI_RGB;
        SURFACE *s = wrap_dib_bits(&wide, nullptr, decoded, (ULONG)d.Height, 0);
        if (!s) {
            W32Free(decoded);
            W32Free(info);
            return nullptr;
        }
        *buffer = decoded;
        *info_out = info;
        *rle = TRUE;
        return s;
    }
    if (lines == 0 || lines > (ULONG)d.Height)
        lines = (ULONG)d.Height;
    SIZE_T size = (SIZE_T)d.Stride * lines;
    PUCHAR copy = W32Alloc(size);
    if (!copy || !NT_SUCCESS(MimeCopyFromUser(copy, bits, size))) {
        W32Free(copy);
        W32Free(info);
        return nullptr;
    }
    SURFACE *s = wrap_dib_bits(&d, info, copy, lines, 0);
    if (!s) {
        W32Free(copy);
        W32Free(info);
        return nullptr;
    }
    *buffer = copy;
    *info_out = info;
    return s;
}

/*
 * CreateDIBitmap. a dib of two colors, black and white, makes a monochrome bitmap, CBM_CREATEDIB one of the format of
 * the dib, and any other one of the depth of the display, as user32 needs for the masks and pictures of icons.
 */
HBITMAP NTAPI NtGdiCreateDIBitmapInternal(HDC hdc, int width, int height, DWORD init, const void *bits,
                                          const BITMAPINFO *user_info, DWORD usage, UINT info_size, UINT bits_size,
                                          ULONG flags, HANDLE xform)
{
    (void)info_size;
    (void)bits_size;
    (void)flags;
    (void)xform;
    DIB_DESC d = {};
    BITMAPINFO *info = user_info ? capture_info(user_info, usage, &d, FALSE) : nullptr;
    /* a top down header gives a negative height, which the kernel takes as its size. */
    if (height < 0)
        height = -height;
    if ((user_info && !info) || ((init & 2) && !info) || width <= 0 || height <= 0 || usage > DIB_PAL_COLORS) {
        if (info)
            W32Free(info);
        return nullptr;
    }
    BOOLEAN mono = info && d.Bpp == 1 && usage == DIB_RGB_COLORS && d.Colors == 2;
    for (ULONG i = 0; mono && i < 2; i++) {
        RGBQUAD q = info->bmiColors[i];
        ULONG v = (ULONG)q.rgbRed | (ULONG)q.rgbGreen << 8 | (ULONG)q.rgbBlue << 16;
        mono = v == 0 || v == 0xFFFFFF;
    }
    if (mono && info->bmiColors[0].rgbRed == info->bmiColors[1].rgbRed)
        mono = FALSE;
    UCHAR bpp = (init & 2) ? d.Bpp : mono ? 1 : 32;
    /* without CBM_CREATEDIB windows makes a bitmap compatible with the dc, monochrome for a fresh memory dc. */
    HBITMAP compatible = !(init & 2) && hdc ? NtGdiCreateCompatibleBitmap(hdc, width, height) : nullptr;
    UserEnter();
    if (hdc && !DcLookup(hdc)) {
        UserLeave();
        W32Free(info);
        return nullptr;
    }
    SURFACE *s = compatible ? SurfaceLookup(compatible) : SurfaceCreate(width, height, bpp, 0);
    HBITMAP h = compatible;
    if (compatible) {
    } else if (s && GdiCreateHandle(&s->Header, GDI_TYPE_BITMAP)) {
        h = (HBITMAP)s->Header.Handle;
        if ((init & 2) && bpp <= 8) {
            memcpy(s->Colors, info->bmiColors, d.Colors * sizeof(RGBQUAD));
            s->ColorCount = (USHORT)d.Colors;
        }
    } else if (s) {
        SurfaceDestroy(s);
        s = nullptr;
    }
    UserLeave();
    if (h && (init & CBM_INIT) && bits && info) {
        PVOID buffer;
        BITMAPINFO *captured;
        BOOLEAN coded;
        SURFACE *src = capture_dib(bits, user_info, usage, 0, &buffer, &captured, &coded);
        if (src) {
            UserEnter();
            if (SurfaceLookup(h) == s)
                for (LONG y = 0; y < s->Height && y < src->Height; y++)
                    for (LONG x = 0; x < s->Width && x < src->Width; x++)
                        SurfacePutPixel(s, x, y, SurfaceGetPixel(src, x, y));
            UserLeave();
            W32Free(src);
            W32Free(buffer);
            W32Free(captured);
        }
    }
    W32Free(info);
    return h;
}

int NTAPI NtGdiSetDIBitsToDeviceInternal(HDC hdc, int x, int y, DWORD width, DWORD height, int src_x, int src_y,
                                         DWORD start, DWORD lines, const void *bits, const BITMAPINFO *info,
                                         UINT usage, UINT max_bits, UINT max_info, BOOL transform, HANDLE xform)
{
    PVOID buffer;
    BITMAPINFO *captured;
    BOOLEAN coded;
    SURFACE *src = capture_dib(bits, info, usage, lines, &buffer, &captured, &coded);
    if (!src)
        return 0;
    UserEnter();
    DC *dc = DcLookup(hdc);
    int result = 0;
    if (dc && dc->Surface) {
        /* src_y counts from the bottom of the full dib; this band starts at scan `start`. */
        LONG band_top = src->Height - 1 - ((LONG)src_y - (LONG)start) - (LONG)height + 1;
        LONG dx = x, dy = y;
        DcLogicalToSurface(dc, &dx, &dy);
        REGION clip;
        RgnInit(&clip);
        if (DcGetClip(dc, &clip)) {
            if (coded) {
                RECT to = {dx, dy, dx + (LONG)width, dy + (LONG)height};
                RECT from = {src_x, band_top, src_x + (LONG)width, band_top + (LONG)height};
                RECT bounds = {0, 0, src->Width, src->Height}, inside;
                if (RectIntersect(&inside, &from, &bounds) && inside.left == from.left && inside.right == from.right &&
                    inside.top == from.top && inside.bottom == from.bottom)
                    AlphaBlendSurface(dc->Surface, &clip, &to, src, &from, (BLENDFUNCTION){AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
            } else {
                BltSurface(dc->Surface, &clip, dx, dy, (LONG)width, (LONG)height, src, src_x, band_top, SRCCOPY, dc);
            }
            RECT r = {dx, dy, dx + (LONG)width, dy + (LONG)height};
            DcMarkDrawn(dc, &r, &clip);
        }
        RgnFree(&clip);
        result = (int)(lines ? lines : (DWORD)src->Height);
    }
    UserLeave();
    W32Free(src);
    W32Free(buffer);
    W32Free(captured);
    return result;
}

int NTAPI NtGdiStretchDIBitsInternal(HDC hdc, int x, int y, int width, int height, int src_x, int src_y,
                                     int src_width, int src_height, const void *bits, const BITMAPINFO *info,
                                     UINT usage, DWORD rop, UINT max_info, UINT max_bits, HANDLE xform)
{
    PVOID buffer;
    BITMAPINFO *captured;
    BOOLEAN coded;
    /* without bits or a header win32kfull only draws a rop that reads no source, as a PatBlt. */
    if (!bits || !info) {
        UCHAR code = (UCHAR)(rop >> 16);
        if ((code ^ (code << 2)) & 0xCC)
            return 0;
        UserEnter();
        DC *dc = DcLookup(hdc);
        BOOL ok = dc && GdiPatBltDc(dc, x, y, width, height, rop, nullptr);
        UserLeave();
        return ok;
    }
    SURFACE *src = capture_dib(bits, info, usage, 0, &buffer, &captured, &coded);
    if (!src)
        return 0;
    UserEnter();
    DC *dc = DcLookup(hdc);
    int result = 0;
    if (dc && dc->Surface) {
        LONG x0 = x, y0 = y, x1 = x + width, y1 = y + height;
        DcLogicalToSurface(dc, &x0, &y0);
        DcLogicalToSurface(dc, &x1, &y1);
        RECT dst_rect = {x0, y0, x1, y1};
        /* src_y counts from the bottom of a bottom up dib and from the top of a top down one. */
        LONG top = captured && captured->bmiHeader.biHeight < 0 ? src_y : src->Height - src_y - src_height;
        RECT src_rect = {src_x, top, src_x + src_width, top + src_height};
        REGION clip;
        RgnInit(&clip);
        if (DcGetClip(dc, &clip)) {
            if (coded) {
                /* what the codes skip stays as it was, whatever the rop. a guess for the other rops. */
                if (src_rect.left >= 0 && src_rect.top >= 0 && src_rect.right <= src->Width &&
                    src_rect.bottom <= src->Height)
                    AlphaBlendSurface(dc->Surface, &clip, &dst_rect, src, &src_rect,
                                      (BLENDFUNCTION){AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
            } else {
                StretchSurface(dc->Surface, &clip, &dst_rect, src, &src_rect, rop, dc->State.StretchMode);
            }
            RECT dirty = {W32Min(x0, x1), W32Min(y0, y1), W32Max(x0, x1), W32Max(y0, y1)};
            DcMarkDrawn(dc, &dirty, &clip);
        }
        RgnFree(&clip);
        /* windows answers the height of the dib, whatever part of it was drawn. */
        result = src->Height;
    }
    UserLeave();
    W32Free(src);
    W32Free(buffer);
    W32Free(captured);
    return result;
}

/* ------------------------------------------------------------------ device dependent bits */

/* rows are top-down and padded to 16 bits, the layout of CreateBitmap. */
LONG NTAPI NtGdiGetBitmapBits(HBITMAP bitmap, ULONG size, PUCHAR user_bits)
{
    UserEnter();
    SURFACE *s = SurfaceLookup(bitmap);
    LONG result = 0;
    PUCHAR copy = nullptr;
    if (s) {
        LONG row = ddb_stride(s->Width, s->Bpp);
        ULONG total = (ULONG)row * (ULONG)s->Height;
        if (!user_bits) {
            result = (LONG)total;
        } else {
            ULONG n = size < total ? size : total;
            copy = n ? W32Alloc(n) : nullptr;
            if (copy) {
                LONG bytes = (s->Width * s->Bpp + 7) / 8;
                for (ULONG off = 0, y = 0; off < n; y++, off += (ULONG)row) {
                    ULONG chunk = n - off < (ULONG)row ? n - off : (ULONG)row;
                    memcpy(copy + off, s->Bits + (LONG_PTR)y * s->Stride, chunk < (ULONG)bytes ? chunk : (ULONG)bytes);
                }
                result = (LONG)n;
            }
        }
    }
    UserLeave();
    if (copy && !NT_SUCCESS(MimeCopyToUser(user_bits, copy, (SIZE_T)result)))
        result = 0;
    W32Free(copy);
    return result;
}

LONG NTAPI NtGdiSetBitmapBits(HBITMAP bitmap, ULONG size, const UCHAR *user_bits)
{
    if (!user_bits || !size || size > 256 * 1024 * 1024)
        return 0;
    PUCHAR copy = W32Alloc(size);
    if (!copy || !NT_SUCCESS(MimeCopyFromUser(copy, user_bits, size))) {
        W32Free(copy);
        return 0;
    }
    UserEnter();
    SURFACE *s = SurfaceLookup(bitmap);
    LONG result = 0;
    if (s) {
        LONG row = ddb_stride(s->Width, s->Bpp);
        ULONG total = (ULONG)row * (ULONG)s->Height;
        ULONG n = size < total ? size : total;
        LONG bytes = (s->Width * s->Bpp + 7) / 8;
        for (ULONG off = 0, y = 0; off < n; y++, off += (ULONG)row) {
            ULONG chunk = n - off < (ULONG)row ? n - off : (ULONG)row;
            memcpy(s->Bits + (LONG_PTR)y * s->Stride, copy + off, chunk < (ULONG)bytes ? chunk : (ULONG)bytes);
        }
        RECT all = {0, 0, s->Width, s->Height};
        SurfaceMarkDirty(s, &all);
        result = (LONG)n;
    }
    UserLeave();
    W32Free(copy);
    return result;
}

/* ------------------------------------------------------------------ packed dibs of the clipboard */

/* the bitmap of xxxDIBtoBMP: monochrome for a 1 bit dib, of the screen's depth for any other. needs the user lock. */
HBITMAP GdiBitmapFromPackedDib(const UCHAR *dib, SIZE_T size)
{
    if (size < sizeof(BITMAPINFOHEADER))
        return nullptr;
    BITMAPINFO *info = W32Alloc(sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD) + 16);
    if (!info)
        return nullptr;
    memcpy(&info->bmiHeader, dib, sizeof(BITMAPINFOHEADER));
    DIB_DESC d;
    HBITMAP h = nullptr;
    ULONG header = info->bmiHeader.biSize;
    if (header > size || !describe_dib_rle(info, DIB_RGB_COLORS, &d, TRUE) || d.HeaderSize > size)
        goto done;
    SIZE_T table = d.HeaderSize - header;
    memcpy(info->bmiColors, dib + header, table);
    if (d.Compression == BI_BITFIELDS && header >= 52)
        memcpy(info->bmiColors, dib + sizeof(BITMAPINFOHEADER), 12);
    info->bmiHeader.biClrUsed = d.Colors;
    info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    const UCHAR *bits = dib + d.HeaderSize;
    SIZE_T room = size - d.HeaderSize;
    PULONG decoded = nullptr;
    SURFACE *src;
    if (d.Compression == BI_RLE8 || d.Compression == BI_RLE4) {
        decoded = W32Alloc((SIZE_T)d.Width * (SIZE_T)d.Height * sizeof(ULONG));
        if (!decoded)
            goto done;
        decode_rle(bits, room < info->bmiHeader.biSizeImage ? room : info->bmiHeader.biSizeImage,
                   d.Compression == BI_RLE4, d.Width, d.Height, info->bmiColors, d.Colors, decoded);
        DIB_DESC wide = d;
        wide.Bpp = 32;
        wide.Stride = d.Width * 4;
        wide.TopDown = FALSE;
        src = wrap_dib_bits(&wide, nullptr, decoded, (ULONG)d.Height, 0);
    } else {
        if (room < (SIZE_T)d.Stride * (SIZE_T)d.Height)
            goto done;
        src = wrap_dib_bits(&d, info, (PVOID)bits, (ULONG)d.Height, 0);
    }
    SURFACE *s = src ? SurfaceCreate(d.Width, d.Height, d.Bpp == 1 ? 1 : 32, 0) : nullptr;
    if (s && GdiCreateHandle(&s->Header, GDI_TYPE_BITMAP)) {
        h = (HBITMAP)s->Header.Handle;
        for (LONG y = 0; y < d.Height; y++)
            for (LONG x = 0; x < d.Width; x++)
                SurfacePutPixel(s, x, y, SurfaceGetPixel(src, x, y));
    } else if (s) {
        SurfaceDestroy(s);
    }
    W32Free(src);
    W32Free(decoded);
done:
    W32Free(info);
    return h;
}

/*
 * the dib of xxxBMPtoDIB: a 40 byte header of the bitmap's depth rounded up to 1, 4, 8, 16, 24 or 32 bits, the masks
 * at 16 and 32 bits or the table at 8 bits and less, then the rows bottom up. needs the user lock.
 */
PUCHAR GdiPackedDibFromBitmap(HBITMAP bitmap, SIZE_T *size_out)
{
    SURFACE *s = SurfaceLookup(bitmap);
    if (!s || s->Width <= 0 || s->Height <= 0)
        return nullptr;
    UCHAR bpp = s->Bpp <= 1 ? 1 : s->Bpp <= 4 ? 4 : s->Bpp <= 8 ? 8 : s->Bpp <= 16 ? 16 : s->Bpp <= 24 ? 24 : 32;
    SIZE_T stride = (SIZE_T)dib_stride(s->Width, bpp), image = stride * (SIZE_T)s->Height;
    ULONG table = bpp <= 8 ? 4u << bpp : bpp == 16 || bpp == 32 ? 12 : 0;
    SIZE_T total = sizeof(BITMAPINFOHEADER) + table + image;
    PUCHAR dib = W32Alloc(total);
    if (!dib)
        return nullptr;
    memset(dib, 0, total);
    BITMAPINFOHEADER *h = (BITMAPINFOHEADER *)dib;
    *h = (BITMAPINFOHEADER){sizeof(*h), s->Width, s->Height, 1, bpp};
    h->biCompression = table == 12 ? BI_BITFIELDS : BI_RGB;
    h->biSizeImage = (DWORD)image;
    PULONG masks = (PULONG)(dib + sizeof(*h));
    RGBQUAD *colors = (RGBQUAD *)masks;
    if (bpp == 32) {
        masks[0] = 0xFF0000, masks[1] = 0xFF00, masks[2] = 0xFF;
    } else if (bpp == 16) {
        if (s->Bpp == 16)
            memcpy(masks, s->Masks, 12);
        else
            masks[0] = 0x7C00, masks[1] = 0x3E0, masks[2] = 0x1F;
    } else if (bpp <= 8) {
        if (s->Bpp == bpp)
            memcpy(colors, s->Colors, (SIZE_T)table);
        else
            default_dib_table(bpp, colors);
    }
    BITMAPINFO *info = (BITMAPINFO *)dib;
    SURFACE *out = SurfaceWrap(s->Width, s->Height, bpp, dib + sizeof(*h) + table + (s->Height - 1) * stride,
                               -(LONG)stride, info);
    if (!out) {
        W32Free(dib);
        return nullptr;
    }
    for (LONG y = 0; y < s->Height; y++)
        for (LONG x = 0; x < s->Width; x++) {
            if (s->Bpp == bpp)
                SurfacePutRaw(out, x, y, SurfaceGetRaw(s, x, y));
            else
                SurfacePutPixel(out, x, y, SurfaceGetPixel(s, x, y));
        }
    W32Free(out);
    *size_out = total;
    return dib;
}

NTKERNELAPI BOOLEAN NTAPI
ExIsResourceAcquiredExclusiveLite(PERESOURCE resource);
NTKERNELAPI ULONG NTAPI ExIsResourceAcquiredSharedLite(PERESOURCE resource);

#define ENG_SURF_HANDLE_TAG 0x55000000u
#define MS_CDDDEVICEBITMAP 0x00000004u

static ENG_SURFACE **g_eng_surf_ht;
static ULONG g_eng_surf_count;
static ULONG g_eng_surf_cap;
static volatile LONG g_eng_surface_uniq = 1;
static ULONG g_eng_surface_next_id = 1;

static ENG_SURFACE **g_eng_pend_ht;
static ULONG g_eng_pend_count;
static ULONG g_eng_pend_cap;

static ULONG bmp_hash_u64(ULONG64 k)
{
  k ^= k >> 33;
  k *= 0xFF51AFD7ED558CCDULL;
  k ^= k >> 33;
  k *= 0xC4CEB9FE1A85EC53ULL;
  k ^= k >> 33;
  return (ULONG)k;
}

static ULONG eng_format_bpp(ULONG fmt)
{
  switch (fmt) {
    case BMF_1BPP:
      return 1;
    case BMF_4BPP:
      return 4;
    case BMF_8BPP:
      return 8;
    case BMF_16BPP:
      return 16;
    case BMF_24BPP:
      return 24;
    case BMF_32BPP:
      return 32;
    default:
      return 0;
  }
}

static ULONG eng_bpp_format(UCHAR bpp)
{
  switch (bpp) {
    case 1:
      return BMF_1BPP;
    case 4:
      return BMF_4BPP;
    case 8:
      return BMF_8BPP;
    case 16:
      return BMF_16BPP;
    case 24:
      return BMF_24BPP;
    case 32:
      return BMF_32BPP;
    default:
      return BMF_32BPP;
  }
}

static BOOLEAN eng_surf_ht_grow(ULONG new_cap)
{
  ENG_SURFACE **next = W32Alloc((SIZE_T)new_cap * sizeof(ENG_SURFACE *));
  if (!next) {
    return FALSE;
  }

  ULONG mask = new_cap - 1u;
  for (ULONG i = 0; i < g_eng_surf_cap; i++) {
    ENG_SURFACE *es = g_eng_surf_ht[i];
    if (!es) {
      continue;
    }

    ULONG idx = bmp_hash_u64((ULONG_PTR)es->Surf.hsurf) & mask;
    while (next[idx]) {
      idx = (idx + 1u) & mask;
    }

    next[idx] = es;
  }

  W32Free(g_eng_surf_ht);
  g_eng_surf_ht = next;
  g_eng_surf_cap = new_cap;
  return TRUE;
}

static BOOLEAN eng_surf_ht_insert(ENG_SURFACE *es)
{
  if (!g_eng_surf_cap || (g_eng_surf_count + 1u) * 4u >= g_eng_surf_cap * 3u) {
    ULONG cap = g_eng_surf_cap ? g_eng_surf_cap * 2u : 64u;
    if (!eng_surf_ht_grow(cap)) {
      return FALSE;
    }
  }

  ULONG mask = g_eng_surf_cap - 1u;
  ULONG idx = bmp_hash_u64((ULONG_PTR)es->Surf.hsurf) & mask;
  while (g_eng_surf_ht[idx]) {
    idx = (idx + 1u) & mask;
  }

  g_eng_surf_ht[idx] = es;
  g_eng_surf_count++;
  return TRUE;
}

static ENG_SURFACE *eng_surf_find_handle(HSURF hsurf)
{
  if (!hsurf || !g_eng_surf_ht || !g_eng_surf_cap) {
    return nullptr;
  }

  ULONG mask = g_eng_surf_cap - 1u;
  ULONG idx = bmp_hash_u64((ULONG_PTR)hsurf) & mask;
  for (ULONG step = 0; step < g_eng_surf_cap; step++) {
    ENG_SURFACE *es = g_eng_surf_ht[idx];
    if (!es) {
      return nullptr;
    }

    if (es->Surf.hsurf == hsurf) {
      return es;
    }

    idx = (idx + 1u) & mask;
  }

  return nullptr;
}

static ENG_SURFACE *eng_surf_ht_remove(HSURF hsurf)
{
  if (!hsurf || !g_eng_surf_ht || !g_eng_surf_cap) {
    return nullptr;
  }

  ULONG mask = g_eng_surf_cap - 1u;
  ULONG idx = bmp_hash_u64((ULONG_PTR)hsurf) & mask;
  for (ULONG step = 0; step < g_eng_surf_cap; step++) {
    ENG_SURFACE *es = g_eng_surf_ht[idx];
    if (!es) {
      return nullptr;
    }

    if (es->Surf.hsurf == hsurf) {
      g_eng_surf_count--;
      ULONG hole = idx;
      ULONG cur = (hole + 1u) & mask;
      while (g_eng_surf_ht[cur]) {
        ULONG home = bmp_hash_u64((ULONG_PTR)g_eng_surf_ht[cur]->Surf.hsurf) &
                     mask;
        ULONG dist_cur = (cur - home) & mask;
        ULONG dist_hole = (cur - hole) & mask;
        if (dist_cur >= dist_hole) {
          g_eng_surf_ht[hole] = g_eng_surf_ht[cur];
          hole = cur;
        }

        cur = (cur + 1u) & mask;
      }

      g_eng_surf_ht[hole] = nullptr;
      return es;
    }

    idx = (idx + 1u) & mask;
  }

  return nullptr;
}

static BOOLEAN eng_pend_ht_grow(ULONG new_cap)
{
  ENG_SURFACE **next = W32Alloc((SIZE_T)new_cap * sizeof(ENG_SURFACE *));
  if (!next) {
    return FALSE;
  }

  ULONG mask = new_cap - 1u;
  for (ULONG i = 0; i < g_eng_pend_cap; i++) {
    ENG_SURFACE *es = g_eng_pend_ht[i];
    if (!es) {
      continue;
    }

    ULONG idx = bmp_hash_u64((ULONG_PTR)&es->Surf) & mask;
    while (next[idx]) {
      idx = (idx + 1u) & mask;
    }

    next[idx] = es;
  }

  W32Free(g_eng_pend_ht);
  g_eng_pend_ht = next;
  g_eng_pend_cap = new_cap;
  return TRUE;
}

static BOOLEAN eng_pend_ht_insert(ENG_SURFACE *es)
{
  if (!g_eng_pend_cap || (g_eng_pend_count + 1u) * 4u >= g_eng_pend_cap * 3u) {
    ULONG cap = g_eng_pend_cap ? g_eng_pend_cap * 2u : 32u;
    if (!eng_pend_ht_grow(cap)) {
      return FALSE;
    }
  }

  ULONG mask = g_eng_pend_cap - 1u;
  ULONG idx = bmp_hash_u64((ULONG_PTR)&es->Surf) & mask;
  while (g_eng_pend_ht[idx]) {
    idx = (idx + 1u) & mask;
  }

  g_eng_pend_ht[idx] = es;
  g_eng_pend_count++;
  return TRUE;
}

static ENG_SURFACE *eng_pend_ht_find(SURFOBJ *pso, ULONG *out_idx)
{
  if (!pso || !g_eng_pend_ht || !g_eng_pend_cap) {
    return nullptr;
  }

  ULONG mask = g_eng_pend_cap - 1u;
  ULONG idx = bmp_hash_u64((ULONG_PTR)pso) & mask;
  for (ULONG step = 0; step < g_eng_pend_cap; step++) {
    ENG_SURFACE *es = g_eng_pend_ht[idx];
    if (!es) {
      return nullptr;
    }

    if (&es->Surf == pso) {
      if (out_idx) {
        *out_idx = idx;
      }

      return es;
    }

    idx = (idx + 1u) & mask;
  }

  return nullptr;
}

static void eng_pend_ht_remove_at(ULONG pos)
{
  if (!g_eng_pend_ht || pos >= g_eng_pend_cap || !g_eng_pend_ht[pos]) {
    return;
  }

  ULONG mask = g_eng_pend_cap - 1u;
  g_eng_pend_count--;
  ULONG hole = pos;
  ULONG cur = (hole + 1u) & mask;
  while (g_eng_pend_ht[cur]) {
    ULONG home = bmp_hash_u64((ULONG_PTR)&g_eng_pend_ht[cur]->Surf) & mask;
    ULONG dist_cur = (cur - home) & mask;
    ULONG dist_hole = (cur - hole) & mask;
    if (dist_cur >= dist_hole) {
      g_eng_pend_ht[hole] = g_eng_pend_ht[cur];
      hole = cur;
    }

    cur = (cur + 1u) & mask;
  }

  g_eng_pend_ht[hole] = nullptr;
}

static ENG_SURFACE *eng_surf_find_ptr(SURFOBJ *pso, BOOLEAN *in_pending,
                                      ULONG *out_idx)
{
  if (!pso) {
    return nullptr;
  }

  if (pso->hsurf) {
    ENG_SURFACE *es = eng_surf_find_handle(pso->hsurf);
    if (es && &es->Surf == pso) {
      if (in_pending) {
        *in_pending = FALSE;
      }

      if (out_idx) {
        *out_idx = 0;
      }

      return es;
    }
  }

  ULONG pidx = 0;
  ENG_SURFACE *pend = eng_pend_ht_find(pso, &pidx);
  if (pend) {
    if (in_pending) {
      *in_pending = TRUE;
    }

    if (out_idx) {
      *out_idx = pidx;
    }

    return pend;
  }

  return nullptr;
}

static void eng_surf_free(ENG_SURFACE *es)
{
  if (!es) {
    return;
  }

  if (es->OwnsBits && es->Surf.pvBits) {
    ExFreePool(es->Surf.pvBits);
  }

  W32Free(es);
}

PVOID NTAPI EngAllocMem(ULONG fl, ULONG cj, ULONG tag)
{
  if (!cj) {
    return nullptr;
  }

  ULONG pool_tag = tag ? tag : W32_TAG('G', 'd', 'i', 'E');
  PVOID pv = ExAllocatePoolWithTag(NonPagedPoolNx, cj, pool_tag);
  if (pv && (fl & FL_ZERO_MEMORY)) {
    memset(pv, 0, cj);
  }

  return pv;
}

VOID NTAPI EngFreeMem(PVOID pv)
{
  if (pv) {
    ExFreePool(pv);
  }
}

HSEMAPHORE NTAPI EngCreateSemaphore(void)
{
  PERESOURCE res = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(ERESOURCE),
                                         W32_TAG('G', 'S', 'e', 'm'));
  if (!res) {
    return nullptr;
  }

  memset(res, 0, sizeof(ERESOURCE));
  if (!NT_SUCCESS(ExInitializeResourceLite(res))) {
    ExFreePool(res);
    return nullptr;
  }

  return (HSEMAPHORE)res;
}

VOID NTAPI EngDeleteSemaphore(HSEMAPHORE hsem)
{
  if (!hsem) {
    return;
  }

  ExDeleteResourceLite((PERESOURCE)hsem);
  ExFreePool(hsem);
}

VOID NTAPI EngAcquireSemaphore(HSEMAPHORE hsem)
{
  if (!hsem) {
    return;
  }

  KeEnterCriticalRegion();
  ExAcquireResourceExclusiveLite((PERESOURCE)hsem, TRUE);
}

BOOL NTAPI EngAcquireSemaphoreNoWait(HSEMAPHORE hsem)
{
  if (!hsem) {
    return FALSE;
  }

  KeEnterCriticalRegion();
  if (!ExAcquireResourceExclusiveLite((PERESOURCE)hsem, FALSE)) {
    KeLeaveCriticalRegion();
    return FALSE;
  }

  return TRUE;
}

BOOL NTAPI EngAcquireSemaphoreSharedNoWait(HSEMAPHORE hsem)
{
  if (!hsem) {
    return FALSE;
  }

  KeEnterCriticalRegion();
  if (!ExAcquireResourceSharedLite((PERESOURCE)hsem, FALSE)) {
    KeLeaveCriticalRegion();
    return FALSE;
  }

  return TRUE;
}

VOID NTAPI EngReleaseSemaphore(HSEMAPHORE hsem)
{
  if (!hsem) {
    return;
  }

  ExReleaseResourceLite((PERESOURCE)hsem);
  KeLeaveCriticalRegion();
}

BOOL NTAPI EngIsSemaphoreOwned(HSEMAPHORE hsem)
{
  if (!hsem) {
    return FALSE;
  }

  PERESOURCE res = (PERESOURCE)hsem;
  return (res->ActiveCount > 0 || res->ActiveEntries > 0) ? TRUE : FALSE;
}

BOOL NTAPI EngIsSemaphoreOwnedByCurrentThread(HSEMAPHORE hsem)
{
  if (!hsem) {
    return FALSE;
  }

  return ExIsResourceAcquiredExclusiveLite((PERESOURCE)hsem) ? TRUE : FALSE;
}

BOOL NTAPI EngIsSemaphoreSharedByCurrentThread(HSEMAPHORE hsem)
{
  if (!hsem) {
    return FALSE;
  }

  return ExIsResourceAcquiredSharedLite((PERESOURCE)hsem) != 0 ? TRUE : FALSE;
}

ENG_SURFACE *EngSurfaceFromHandle(HSURF hsurf)
{
  if (!hsurf) {
    return nullptr;
  }

  ENG_SURFACE *es = eng_surf_find_handle(hsurf);
  if (es) {
    return es;
  }

  SURFACE *s = SurfaceLookup((HBITMAP)hsurf);
  if (!s) {
    return nullptr;
  }

  es = W32Alloc(sizeof(ENG_SURFACE));
  if (!es) {
    return nullptr;
  }

  es->Surf.hsurf = hsurf;
  es->Surf.sizlBitmap = (SIZEL){s->Width, s->Height};
  es->Surf.pvScan0 = s->Bits;
  es->Surf.lDelta = s->Stride;
  if (s->Stride >= 0) {
    es->Surf.pvBits = s->Bits;
    es->Surf.fjBitmap = BMF_TOPDOWN;
  }
  else {
    es->Surf.pvBits = s->Bits + (LONG_PTR)(s->Height - 1) * s->Stride;
    es->Surf.fjBitmap = 0;
  }

  LONG abs_stride = s->Stride >= 0 ? s->Stride : -s->Stride;
  es->Surf.cjBits = (ULONG)((SIZE_T)abs_stride * (SIZE_T)s->Height);
  es->Surf.iUniq = (ULONG)__atomic_add_fetch(&g_eng_surface_uniq, 1,
                                             __ATOMIC_RELAXED);
  es->Surf.iBitmapFormat = eng_bpp_format(s->Bpp);
  es->Surf.iType = (s->Flags & SURF_DEVICE) ? STYPE_DEVICE : STYPE_BITMAP;
  es->GdiSurface = s;

  if (!eng_surf_ht_insert(es)) {
    W32Free(es);
    return nullptr;
  }

  return es;
}

static HSURF eng_alloc_hsurf(void)
{
  ULONG id = g_eng_surface_next_id++;
  if (!id) {
    id = g_eng_surface_next_id++;
  }

  return (HSURF)(ULONG_PTR)(ENG_SURF_HANDLE_TAG | (id & 0x00FFFFFFu));
}

HBITMAP NTAPI EngCreateBitmap(SIZEL sizl, LONG lWidth, ULONG iFormat,
                              FLONG fl, PVOID pvBits)
{
  if (sizl.cx <= 0 || sizl.cy <= 0) {
    return nullptr;
  }

  ULONG bpp = eng_format_bpp(iFormat);
  if (!bpp) {
    return nullptr;
  }

  SIZE_T min_stride = (((SIZE_T)sizl.cx * bpp + 31) / 32) * 4;
  SIZE_T abs_delta = lWidth > 0 ? (SIZE_T)lWidth : min_stride;
  if (abs_delta < min_stride) {
    abs_delta = min_stride;
  }

  SIZE_T total = abs_delta * (SIZE_T)sizl.cy;
  if (total / (SIZE_T)sizl.cy != abs_delta || total > 0x7FFFFFFFu) {
    return nullptr;
  }

  ENG_SURFACE *es = W32Alloc(sizeof(ENG_SURFACE));
  if (!es) {
    return nullptr;
  }

  PVOID bits = pvBits;
  if (!bits) {
    bits = ExAllocatePoolWithTag(NonPagedPoolNx, total,
                                 W32_TAG('G', 'B', 'm', 'p'));
    if (!bits) {
      W32Free(es);
      return nullptr;
    }

    if (!(fl & BMF_NOZEROINIT)) {
      memset(bits, 0, total);
    }

    es->OwnsBits = TRUE;
  }

  es->Surf.sizlBitmap = sizl;
  es->Surf.cjBits = (ULONG)total;
  es->Surf.pvBits = bits;
  if (fl & BMF_TOPDOWN) {
    es->Surf.pvScan0 = bits;
    es->Surf.lDelta = (LONG)abs_delta;
    es->Surf.fjBitmap = BMF_TOPDOWN;
  }
  else {
    es->Surf.pvScan0 = (PUCHAR)bits + (SIZE_T)(sizl.cy - 1) * abs_delta;
    es->Surf.lDelta = -(LONG)abs_delta;
    es->Surf.fjBitmap = 0;
  }

  es->Surf.iUniq = (ULONG)__atomic_add_fetch(&g_eng_surface_uniq, 1,
                                             __ATOMIC_RELAXED);
  es->Surf.iBitmapFormat = iFormat;
  es->Surf.iType = STYPE_BITMAP;

  UserEnter();
  es->Surf.hsurf = eng_alloc_hsurf();
  if (!eng_surf_ht_insert(es)) {
    UserLeave();
    eng_surf_free(es);
    return nullptr;
  }

  HBITMAP hbm = (HBITMAP)es->Surf.hsurf;
  UserLeave();
  return hbm;
}

static HSURF eng_create_dev_surface(DHSURF dhsurf, SIZEL sizl,
                                    ULONG iFormatCompatible, USHORT type,
                                    ULONG cdd_flags)
{
  if (sizl.cx < 0 || sizl.cy < 0) {
    return nullptr;
  }

  ENG_SURFACE *es = W32Alloc(sizeof(ENG_SURFACE));
  if (!es) {
    return nullptr;
  }

  es->Surf.dhsurf = dhsurf;
  es->Surf.sizlBitmap = sizl;
  es->Surf.iBitmapFormat = iFormatCompatible;
  es->Surf.iType = type;
  es->Surf.iUniq = (ULONG)__atomic_add_fetch(&g_eng_surface_uniq, 1,
                                             __ATOMIC_RELAXED);
  es->CddFlags = cdd_flags;

  UserEnter();
  es->Surf.hsurf = eng_alloc_hsurf();
  if (!eng_surf_ht_insert(es)) {
    UserLeave();
    W32Free(es);
    return nullptr;
  }

  HSURF h = es->Surf.hsurf;
  UserLeave();
  return h;
}

HBITMAP NTAPI EngCreateDeviceBitmap(DHSURF dhsurf, SIZEL sizl,
                                    ULONG iFormatCompatible)
{
  return (HBITMAP)eng_create_dev_surface(dhsurf, sizl, iFormatCompatible,
                                         STYPE_DEVBITMAP, 0);
}

HSURF NTAPI EngCreateDeviceSurface(DHSURF dhsurf, SIZEL sizl,
                                   ULONG iFormatCompatible)
{
  return eng_create_dev_surface(dhsurf, sizl, iFormatCompatible,
                                STYPE_DEVICE, 0);
}

HBITMAP NTAPI EngCreateRedirectionDeviceBitmap(DHSURF dhsurf, SIZEL sizl,
                                               ULONG iFormatCompatible)
{
  return (HBITMAP)eng_create_dev_surface(dhsurf, sizl, iFormatCompatible,
                                         STYPE_DEVBITMAP, 0x100u);
}

BOOL NTAPI EngAssociateSurface(HSURF hsurf, HDEV hdev, FLONG flHooks)
{
  UserEnter();
  ENG_SURFACE *es = EngSurfaceFromHandle(hsurf);
  BOOL ok = es != nullptr;
  if (es) {
    es->Surf.hdev = hdev;
    es->Hooks = flHooks;
  }

  UserLeave();
  return ok;
}

BOOL NTAPI EngModifySurface(HSURF hsurf, HDEV hdev, FLONG flHooks,
                            FLONG flSurface, DHSURF dhsurf, PVOID pvScan0,
                            LONG lDelta, PVOID pvReserved)
{
  (void)pvReserved;
  UserEnter();
  ENG_SURFACE *es = EngSurfaceFromHandle(hsurf);
  BOOL ok = es != nullptr;
  if (es) {
    es->Surf.hdev = hdev;
    es->Hooks = flHooks;
    es->Surf.dhsurf = dhsurf;
    if (pvScan0) {
      es->Surf.pvScan0 = pvScan0;
      es->Surf.lDelta = lDelta;
      if (lDelta >= 0) {
        es->Surf.pvBits = pvScan0;
        es->Surf.fjBitmap = BMF_TOPDOWN;
      }
      else {
        es->Surf.pvBits = (PUCHAR)pvScan0 +
                          (LONG_PTR)(es->Surf.sizlBitmap.cy - 1) * lDelta;
        es->Surf.fjBitmap = 0;
      }

      LONG abs_d = lDelta >= 0 ? lDelta : -lDelta;
      es->Surf.cjBits = (ULONG)((SIZE_T)abs_d *
                                (SIZE_T)es->Surf.sizlBitmap.cy);
    }

    if (flSurface & MS_CDDDEVICEBITMAP) {
      es->CddFlags |= 0x100u;
    }

    es->Surf.iUniq = (ULONG)__atomic_add_fetch(&g_eng_surface_uniq, 1,
                                               __ATOMIC_RELAXED);
  }

  UserLeave();
  return ok;
}

BOOL NTAPI EngUpdateDeviceSurface(SURFOBJ *pso, CLIPOBJ **ppco)
{
  if (!pso) {
    return FALSE;
  }

  pso->iUniq = (ULONG)__atomic_add_fetch(&g_eng_surface_uniq, 1,
                                         __ATOMIC_RELAXED);
  if (ppco && *ppco) {
    (*ppco)->iUniq++;
  }

  return TRUE;
}

BOOL NTAPI EngDeleteSurface(HSURF hsurf)
{
  if (!hsurf) {
    return FALSE;
  }

  UserEnter();
  ENG_SURFACE *es = eng_surf_ht_remove(hsurf);
  BOOL ok = es != nullptr;
  if (es) {
    if (es->LockCount > 0) {
      es->DeletePending = TRUE;
      eng_pend_ht_insert(es);
    }
    else {
      eng_surf_free(es);
    }
  }

  UserLeave();
  return ok;
}

SURFOBJ *NTAPI EngLockSurface(HSURF hsurf)
{
  if (!hsurf) {
    return nullptr;
  }

  UserEnter();
  ENG_SURFACE *es = EngSurfaceFromHandle(hsurf);
  if (es) {
    es->LockCount++;
  }

  UserLeave();
  return es ? &es->Surf : nullptr;
}

VOID NTAPI EngUnlockSurface(SURFOBJ *pso)
{
  if (!pso) {
    return;
  }

  UserEnter();
  BOOLEAN pending = FALSE;
  ULONG idx = 0;
  ENG_SURFACE *es = eng_surf_find_ptr(pso, &pending, &idx);
  if (es) {
    if (es->LockCount > 0) {
      es->LockCount--;
    }

    if (es->LockCount == 0 && es->DeletePending) {
      if (pending) {
        eng_pend_ht_remove_at(idx);
      }

      eng_surf_free(es);
    }
  }

  UserLeave();
}

BOOL NTAPI EngIsCddDeviceBitmap(SURFOBJ *pso)
{
  if (!pso) {
    return FALSE;
  }

  return (((const ENG_SURFACE *)pso)->CddFlags & 0x100u) != 0 ? TRUE : FALSE;
}

#define HDEV_GAMMA_HT_SIZE 32u
#define HDEV_GAMMA_HT_MASK (HDEV_GAMMA_HT_SIZE - 1u)

typedef struct HDEV_GAMMA_ENTRY {
  HDEV Dev;
  ULONG Gamma;
} HDEV_GAMMA_ENTRY;

static HDEV_GAMMA_ENTRY g_hdev_gammas[HDEV_GAMMA_HT_SIZE];

ULONG NTAPI EngCTGetCurrentGamma(HDEV hdev)
{
  if (hdev) {
    ULONG idx = bmp_hash_u64((ULONG_PTR)hdev) & HDEV_GAMMA_HT_MASK;
    for (ULONG step = 0; step < HDEV_GAMMA_HT_SIZE; step++) {
      HDEV_GAMMA_ENTRY *e = &g_hdev_gammas[idx];
      if (!e->Dev) {
        break;
      }

      if (e->Dev == hdev) {
        if (e->Gamma >= 1000u && e->Gamma <= 2200u) {
          return e->Gamma;
        }

        break;
      }

      idx = (idx + 1u) & HDEV_GAMMA_HT_MASK;
    }
  }

  UINT type = 0;
  UINT contrast = 0;
  UINT orient = 0;
  MetricsFontSmoothing(&type, &contrast, &orient);
  if (contrast >= 1000u && contrast <= 2200u) {
    return (ULONG)contrast;
  }

  return 1200u;
}

static UCHAR g_ct_gamma[13][256];
static UCHAR g_ct_inv_gamma[13][256];
static BOOLEAN g_ct_gamma_ready;

static UCHAR ct_pow_byte(UCHAR v, double exp_val)
{
  if (v == 0 || v == 255) {
    return v;
  }

  double x = (double)v / 255.0;
  int e = 0;
  while (x < 0.7071067811865475) {
    x *= 2.0;
    e--;
  }

  double t = (x - 1.0) / (x + 1.0);
  double t2 = t * t;
  double lnx = 2.0 * t * (1.0 + t2 / 3.0 + t2 * t2 / 5.0 +
                          t2 * t2 * t2 / 7.0) +
               (double)e * 0.6931471805599453;
  double y = exp_val * lnx;
  int k = (int)(y / 0.6931471805599453 - 0.5);
  double r = y - (double)k * 0.6931471805599453;
  double p = 1.0;
  double term = 1.0;
  for (int i = 1; i <= 10; i++) {
    term *= r / (double)i;
    p += term;
  }

  while (k < 0) {
    p *= 0.5;
    k++;
  }

  while (k > 0) {
    p *= 2.0;
    k--;
  }

  if (p < 0.0) {
    p = 0.0;
  }
  else if (p > 1.0) {
    p = 1.0;
  }

  LONG out = (LONG)(p * 255.0 + 0.5);
  return (UCHAR)(out < 0 ? 0 : (out > 255 ? 255 : out));
}

static void ct_init_gamma_tables(void)
{
  if (g_ct_gamma_ready) {
    return;
  }

  for (ULONG b = 0; b < 13; b++) {
    double g = 1.0 + (double)b * 0.1;
    double inv_g = 1.0 / g;
    for (ULONG i = 0; i < 256; i++) {
      g_ct_gamma[b][i] = ct_pow_byte((UCHAR)i, g);
      g_ct_inv_gamma[b][i] = ct_pow_byte((UCHAR)i, inv_g);
    }
  }

  g_ct_gamma_ready = TRUE;
}

VOID NTAPI EngCTGetGammaTable(ULONG gamma, const UCHAR **inv_gamma,
                              const UCHAR **gamma_tbl)
{
  ct_init_gamma_tables();
  ULONG bucket = 0;
  if (gamma >= 1100) {
    bucket = (gamma - 1000) / 100;
    if (bucket > 12) {
      bucket = 12;
    }
  }

  if (inv_gamma) {
    *inv_gamma = g_ct_inv_gamma[bucket];
  }

  if (gamma_tbl) {
    *gamma_tbl = g_ct_gamma[bucket];
  }
}

static NTSTATUS NTAPI cdd_w32k_noop_status(void)
{
  return STATUS_SUCCESS;
}

static BOOL NTAPI cdd_w32k_noop_true(void)
{
  return TRUE;
}

NTSTATUS NTAPI EngQueryW32kCddInterface(HDEV hdev, PVOID cdd_iface,
                                        PVOID w32k_iface, PVOID *out_adapter,
                                        ULONG *out_source_id,
                                        ULONG *out_session_id)
{
  (void)cdd_iface;
  if (!w32k_iface) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG *hdr = (ULONG *)w32k_iface;
  if (hdr[0] != 0xA0u || hdr[1] != 4u) {
    return STATUS_INVALID_PARAMETER;
  }

  PVOID *fns = (PVOID *)((PUCHAR)w32k_iface + 0x08);
  for (ULONG i = 0; i < 13; i++) {
    fns[i] = (i == 0 || i == 2) ? (PVOID)cdd_w32k_noop_true
                                : (PVOID)cdd_w32k_noop_status;
  }

  if (out_adapter) {
    *out_adapter = hdev;
  }

  if (out_source_id) {
    *out_source_id = 0;
  }

  if (out_session_id) {
    *out_session_id = 0;
  }

  return STATUS_SUCCESS;
}

BOOL NTAPI NtGdiGetBitmapDimension(HBITMAP hbm, SIZE *user_dim)
{
  if (!user_dim) {
    return FALSE;
  }

  UserEnter();
  SURFACE *s = SurfaceLookup(hbm);
  SIZE dim = {0, 0};
  BOOL ok = s != nullptr;
  if (s) {
    dim = s->Dimension;
  }

  UserLeave();
  if (!ok) {
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  return NT_SUCCESS(MimeCopyToUser(user_dim, &dim, sizeof(dim))) ? TRUE
                                                                 : FALSE;
}

BOOL NTAPI NtGdiSetBitmapDimension(HBITMAP hbm, int cx, int cy,
                                   SIZE *user_prev)
{
  UserEnter();
  SURFACE *s = SurfaceLookup(hbm);
  SIZE prev = {0, 0};
  BOOL ok = s != nullptr;
  if (s) {
    prev = s->Dimension;
    s->Dimension = (SIZE){cx, cy};
  }

  UserLeave();
  if (!ok) {
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  if (user_prev &&
      !NT_SUCCESS(MimeCopyToUser(user_prev, &prev, sizeof(prev)))) {
    return FALSE;
  }

  return TRUE;
}

DWORD NTAPI NtGdiGetBitmapDpiScaleValue(HBITMAP hbm)
{
  UserEnter();
  SURFACE *s = SurfaceLookup(hbm);
  DWORD scale = s ? 1u : 1u;
  UserLeave();
  return scale;
}

BOOL NTAPI NtGdiMonoBitmap(HBITMAP hbm)
{
  UserEnter();
  SURFACE *s = SurfaceLookup(hbm);
  BOOL mono = s && s->Bpp == 1 ? TRUE : FALSE;
  UserLeave();
  return mono;
}

HBITMAP NTAPI NtGdiSetBitmapAttributes(HBITMAP hbm, DWORD flags)
{
  UserEnter();
  SURFACE *s = SurfaceLookup(hbm);
  if (s) {
    s->Attributes |= flags;
  }

  UserLeave();
  return s ? hbm : nullptr;
}

HBITMAP NTAPI NtGdiClearBitmapAttributes(HBITMAP hbm, DWORD flags)
{
  UserEnter();
  SURFACE *s = SurfaceLookup(hbm);
  if (s) {
    s->Attributes &= ~flags;
  }

  UserLeave();
  return s ? hbm : nullptr;
}

HBITMAP NTAPI NtGdiGetObjectBitmapHandle(HBRUSH hbr, UINT *user_usage)
{
  UCHAR type = GdiHandleType(hbr);
  if (type != GDI_TYPE_BRUSH && type != GDI_TYPE_EXTPEN) {
    return (HBITMAP)hbr;
  }

  UserEnter();
  BRUSH *b = (BRUSH *)GdiLookup(hbr, GDI_TYPE_BRUSH);
  HBITMAP out = nullptr;
  UINT usage = DIB_RGB_COLORS;
  if (b && b->Pattern) {
    out = (HBITMAP)b->Pattern->Header.Handle;
  }

  UserLeave();
  if (out && user_usage) {
    if (!NT_SUCCESS(MimeCopyToUser(user_usage, &usage, sizeof(usage)))) {
      return nullptr;
    }
  }

  return out;
}

HBITMAP NTAPI NtGdiEngCreateBitmap(SIZEL sizl, LONG lWidth, ULONG iFormat,
                                   FLONG fl, PVOID user_bits, PVOID reserved)
{
  (void)reserved;
  HBITMAP hbm = EngCreateBitmap(sizl, lWidth, iFormat, fl, nullptr);
  if (!hbm) {
    return nullptr;
  }

  if (user_bits) {
    UserEnter();
    ENG_SURFACE *es = EngSurfaceFromHandle((HSURF)hbm);
    PVOID dst = es ? es->Surf.pvBits : nullptr;
    ULONG cj = es ? es->Surf.cjBits : 0;
    UserLeave();
    if (dst && cj && !NT_SUCCESS(MimeCopyFromUser(dst, user_bits, cj))) {
      EngDeleteSurface((HSURF)hbm);
      return nullptr;
    }
  }

  return hbm;
}

HBITMAP NTAPI NtGdiEngCreateDeviceBitmap(DHSURF dhsurf, SIZEL sizl,
                                         ULONG iFormatCompatible)
{
  return EngCreateDeviceBitmap(dhsurf, sizl, iFormatCompatible);
}

HSURF NTAPI NtGdiEngCreateDeviceSurface(DHSURF dhsurf, SIZEL sizl,
                                        ULONG iFormatCompatible)
{
  return EngCreateDeviceSurface(dhsurf, sizl, iFormatCompatible);
}

BOOL NTAPI NtGdiEngAssociateSurface(HSURF hsurf, HDEV hdev, FLONG flHooks)
{
  return EngAssociateSurface(hsurf, hdev, flHooks);
}

BOOL NTAPI NtGdiEngDeleteSurface(HSURF hsurf)
{
  return EngDeleteSurface(hsurf);
}

SURFOBJ *NTAPI NtGdiEngLockSurface(HSURF hsurf)
{
  return EngLockSurface(hsurf);
}

BOOL NTAPI NtGdiEngUnlockSurface(SURFOBJ *pso)
{
  EngUnlockSurface(pso);
  return TRUE;
}

BOOL NTAPI EngMarkBandingSurface(HSURF hsurf)
{
  if (!hsurf) {
    return FALSE;
  }

  UserEnter();
  ENG_SURFACE *es = EngSurfaceFromHandle(hsurf);
  BOOL ok = es != nullptr;
  if (es) {
    es->CddFlags |= 0x200u;
  }

  UserLeave();
  return ok;
}

BOOL NTAPI EngCheckAbort(SURFOBJ *pso)
{
  if (!pso || !pso->hsurf) {
    return FALSE;
  }

  UserEnter();
  ENG_SURFACE *es = EngSurfaceFromHandle(pso->hsurf);
  BOOL aborted = (es && (es->CddFlags & 0x400u) != 0) ? TRUE : FALSE;
  UserLeave();
  return aborted;
}

BOOL NTAPI NtGdiEngMarkBandingSurface(HSURF hsurf)
{
  return EngMarkBandingSurface(hsurf);
}

BOOL NTAPI NtGdiEngCheckAbort(SURFOBJ *pso)
{
  return EngCheckAbort(pso);
}

#define SPS_ERROR 0u
#define SPS_DECLINE 1u
#define SPS_ACCEPT_NOEXCLUDE 2u
#define SPS_ACCEPT_EXCLUDE 3u

#define ECS_TEARDOWN 0x00000001u
#define ECS_REDRAW 0x00000002u

#define PTR_STATE_HT_SIZE 32u
#define PTR_STATE_HT_MASK (PTR_STATE_HT_SIZE - 1u)
#define SPRITE_CTRL_HT_SIZE 32u
#define SPRITE_CTRL_HT_MASK (SPRITE_CTRL_HT_SIZE - 1u)

typedef struct ENG_POINTER_STATE {
  PVOID Key;
  LONG X;
  LONG Y;
  LONG HotX;
  LONG HotY;
  LONG Width;
  LONG Height;
  FLONG Flags;
  BOOLEAN Visible;
} ENG_POINTER_STATE;

typedef struct ENG_SPRITE_CTRL {
  HDEV Dev;
  FLONG Flags;
  BOOLEAN TornDown;
} ENG_SPRITE_CTRL;

static ENG_POINTER_STATE g_ptr_states[PTR_STATE_HT_SIZE];
static ULONG g_ptr_state_count;
static ENG_SPRITE_CTRL g_sprite_ctrls[SPRITE_CTRL_HT_SIZE];
static ULONG g_sprite_ctrl_count;

static ENG_POINTER_STATE *ptr_state_get(PVOID key, BOOLEAN create)
{
  if (!key) {
    return nullptr;
  }

  ULONG idx = bmp_hash_u64((ULONG_PTR)key) & PTR_STATE_HT_MASK;
  for (ULONG step = 0; step < PTR_STATE_HT_SIZE; step++) {
    ENG_POINTER_STATE *st = &g_ptr_states[idx];
    if (!st->Key) {
      if (!create || g_ptr_state_count >= PTR_STATE_HT_SIZE - 4u) {
        return nullptr;
      }

      st->Key = key;
      g_ptr_state_count++;
      return st;
    }

    if (st->Key == key) {
      return st;
    }

    idx = (idx + 1u) & PTR_STATE_HT_MASK;
  }

  return nullptr;
}

static RECTL ptr_compute_rect(const SURFOBJ *pso, const ENG_POINTER_STATE *st)
{
  LONG l = st->X - st->HotX;
  LONG t = st->Y - st->HotY;
  LONG r = l + st->Width;
  LONG b = t + st->Height;
  if (pso && pso->sizlBitmap.cx > 0 && pso->sizlBitmap.cy > 0) {
    if (l < 0) {
      l = 0;
    }

    if (t < 0) {
      t = 0;
    }

    if (r > pso->sizlBitmap.cx) {
      r = pso->sizlBitmap.cx;
    }

    if (b > pso->sizlBitmap.cy) {
      b = pso->sizlBitmap.cy;
    }
  }

  if (l >= r || t >= b) {
    return (RECTL){0, 0, 0, 0};
  }

  return (RECTL){l, t, r, b};
}

VOID NTAPI EngMovePointer(SURFOBJ *pso, LONG x, LONG y, RECTL *prcl)
{
  if (!pso) {
    if (prcl) {
      *prcl = (RECTL){0, 0, 0, 0};
    }

    return;
  }

  PVOID key = pso->hdev ? (PVOID)pso->hdev : (PVOID)pso;
  UserEnter();
  ENG_POINTER_STATE *st = ptr_state_get(key, TRUE);
  RECTL bounds = {0, 0, 0, 0};
  if (st) {
    RECTL old_r = st->Visible ? ptr_compute_rect(pso, st) : (RECTL){0, 0, 0, 0};
    if (x == -1) {
      st->Visible = FALSE;
    }
    else {
      st->X = x;
      st->Y = y;
      st->Visible = st->Width > 0 && st->Height > 0;
      if (st->Visible) {
        bounds = ptr_compute_rect(pso, st);
      }
    }

    ENG_SURFACE *es = pso->hsurf ? eng_surf_find_handle(pso->hsurf) : nullptr;
    if (es && es->GdiSurface) {
      if (old_r.left < old_r.right && old_r.top < old_r.bottom) {
        RECT dirty_old = {old_r.left, old_r.top, old_r.right, old_r.bottom};
        SurfaceMarkDirty(es->GdiSurface, &dirty_old);
      }

      if (bounds.left < bounds.right && bounds.top < bounds.bottom) {
        RECT dirty_new = {bounds.left, bounds.top, bounds.right, bounds.bottom};
        SurfaceMarkDirty(es->GdiSurface, &dirty_new);
      }
    }
  }

  UserLeave();
  if (prcl) {
    *prcl = bounds;
  }
}

ULONG NTAPI EngSetPointerShape(SURFOBJ *pso, SURFOBJ *psoMask,
                               SURFOBJ *psoColor, XLATEOBJ *pxlo, LONG xHot,
                               LONG yHot, LONG x, LONG y, RECTL *prcl, FLONG fl)
{
  (void)pxlo;
  if (!pso) {
    return SPS_ERROR;
  }

  LONG w = 0;
  LONG h = 0;
  if (psoColor) {
    w = psoColor->sizlBitmap.cx;
    h = psoColor->sizlBitmap.cy;
  }
  else if (psoMask) {
    w = psoMask->sizlBitmap.cx;
    h = psoMask->sizlBitmap.cy / 2;
  }

  PVOID key = pso->hdev ? (PVOID)pso->hdev : (PVOID)pso;
  RECTL bounds = {0, 0, 0, 0};
  UserEnter();
  ENG_POINTER_STATE *st = ptr_state_get(key, TRUE);
  if (st) {
    st->HotX = xHot;
    st->HotY = yHot;
    st->Width = w > 0 ? w : 0;
    st->Height = h > 0 ? h : 0;
    st->Flags = fl;
    if (x == -1 || st->Width == 0 || st->Height == 0) {
      st->Visible = FALSE;
    }
    else {
      st->X = x;
      st->Y = y;
      st->Visible = TRUE;
      bounds = ptr_compute_rect(pso, st);
    }

    ENG_SURFACE *es = pso->hsurf ? eng_surf_find_handle(pso->hsurf) : nullptr;
    if (es && es->GdiSurface && bounds.left < bounds.right &&
        bounds.top < bounds.bottom) {
      RECT dirty = {bounds.left, bounds.top, bounds.right, bounds.bottom};
      SurfaceMarkDirty(es->GdiSurface, &dirty);
    }
  }

  pso->iUniq = (ULONG)__atomic_add_fetch(&g_eng_surface_uniq, 1,
                                         __ATOMIC_RELAXED);
  UserLeave();
  if (prcl) {
    *prcl = bounds;
  }

  return SPS_ACCEPT_NOEXCLUDE;
}

BOOL NTAPI EngSetPointerTag(HDEV hdev, SURFOBJ *psoMask, SURFOBJ *psoColor,
                            XLATEOBJ *pxlo, FLONG fl)
{
  (void)pxlo;
  if (!hdev) {
    return FALSE;
  }

  UserEnter();
  ENG_POINTER_STATE *st = ptr_state_get(hdev, TRUE);
  if (st) {
    st->Flags = fl;
    if (psoColor) {
      st->Width = psoColor->sizlBitmap.cx;
      st->Height = psoColor->sizlBitmap.cy;
    }
    else if (psoMask) {
      st->Width = psoMask->sizlBitmap.cx;
      st->Height = psoMask->sizlBitmap.cy / 2;
    }
  }
  UserLeave();
  return FALSE;
}

static volatile ULONG g_visrgn_uniqueness = 1;

BOOL NTAPI EngControlSprites(HDEV hdev, FLONG fl)
{
  if (!hdev) {
    return FALSE;
  }

  UserEnter();
  ULONG idx = bmp_hash_u64((ULONG_PTR)hdev) & SPRITE_CTRL_HT_MASK;
  ENG_SPRITE_CTRL *sc = nullptr;
  for (ULONG step = 0; step < SPRITE_CTRL_HT_SIZE; step++) {
    ENG_SPRITE_CTRL *e = &g_sprite_ctrls[idx];
    if (!e->Dev) {
      if (g_sprite_ctrl_count < SPRITE_CTRL_HT_SIZE - 4u) {
        e->Dev = hdev;
        g_sprite_ctrl_count++;
        sc = e;
      }

      break;
    }

    if (e->Dev == hdev) {
      sc = e;
      break;
    }

    idx = (idx + 1u) & SPRITE_CTRL_HT_MASK;
  }

  if (sc) {
    if (fl & ECS_TEARDOWN) {
      sc->TornDown = TRUE;
      sc->Flags = (sc->Flags | ECS_TEARDOWN) & ~ECS_REDRAW;
    }
    else if (fl & ECS_REDRAW) {
      sc->TornDown = FALSE;
      sc->Flags = (sc->Flags | ECS_REDRAW) & ~ECS_TEARDOWN;
      __atomic_add_fetch(&g_visrgn_uniqueness, 1, __ATOMIC_RELEASE);
    }
    else {
      sc->Flags = fl;
    }
  }

  UserLeave();
  return TRUE;
}

#define DX_SURFACE_HT_SIZE 512u
#define DX_SURFACE_HT_MASK (DX_SURFACE_HT_SIZE - 1u)
#define DX_SURFACE_MAX_LOAD 384u

#define SPRITE_HT_SIZE 64u
#define SPRITE_HT_MASK (SPRITE_HT_SIZE - 1u)
#define MAX_FULLSCREEN_SPRITES 32u

#define HLSURF_HT_SIZE 256u
#define HLSURF_HT_MASK (HLSURF_HT_SIZE - 1u)
#define HLSURF_MAX_LOAD 192u

typedef struct DX_SURFACE_META {
  HBITMAP Bitmap;
  HANDLE DxSurface;
  DWORD Format;
  DWORD Subresource;
  BOOLEAN Shared;
  BOOLEAN GdiRendering;
} DX_SURFACE_META;

typedef struct FULLSCREEN_SPRITE {
  HANDLE Handle;
  HANDLE OwnerPid;
  HDC TargetDc;
  HDC SpriteDc;
  HBITMAP Bitmap;
  COLORREF ColorKey;
} FULLSCREEN_SPRITE;

typedef struct HLSURF_INFO_ENTRY {
  HSURF Surf;
  ULONG InfoClass;
  ULONG Size;
  BYTE *Data;
} HLSURF_INFO_ENTRY;

static DX_SURFACE_META g_dx_surfaces[DX_SURFACE_HT_SIZE];
static ULONG g_dx_surface_count;
static FULLSCREEN_SPRITE g_sprites[SPRITE_HT_SIZE];
static ULONG g_sprite_count;
static HLSURF_INFO_ENTRY g_hlsurf_infos[HLSURF_HT_SIZE];
static ULONG g_hlsurf_info_count;
static ULONG g_sprite_seq;

static UCHAR dx_format_bpp(DWORD fmt)
{
  switch (fmt) {
    case 23:
    case 24:
    case 25:
    case 85:
    case 86:
      return 16;
    case 61:
    case 65:
      return 8;
    default:
      return 32;
  }
}

static DX_SURFACE_META *dx_meta_find(HBITMAP hbm)
{
  if (!hbm || !g_dx_surface_count) {
    return nullptr;
  }

  ULONG idx = bmp_hash_u64((ULONG_PTR)hbm) & DX_SURFACE_HT_MASK;
  for (ULONG step = 0; step < DX_SURFACE_HT_SIZE; step++) {
    DX_SURFACE_META *m = &g_dx_surfaces[idx];
    if (!m->Bitmap) {
      return nullptr;
    }

    if (m->Bitmap == hbm) {
      return m;
    }

    idx = (idx + 1u) & DX_SURFACE_HT_MASK;
  }

  return nullptr;
}

static void dx_meta_remove_slot(ULONG pos)
{
  if (pos >= DX_SURFACE_HT_SIZE || !g_dx_surfaces[pos].Bitmap) {
    return;
  }

  g_dx_surface_count--;
  ULONG hole = pos;
  ULONG cur = (hole + 1u) & DX_SURFACE_HT_MASK;
  while (g_dx_surfaces[cur].Bitmap) {
    ULONG home = bmp_hash_u64((ULONG_PTR)g_dx_surfaces[cur].Bitmap) &
                 DX_SURFACE_HT_MASK;
    ULONG dist_cur = (cur - home) & DX_SURFACE_HT_MASK;
    ULONG dist_hole = (cur - hole) & DX_SURFACE_HT_MASK;
    if (dist_cur >= dist_hole) {
      g_dx_surfaces[hole] = g_dx_surfaces[cur];
      hole = cur;
    }

    cur = (cur + 1u) & DX_SURFACE_HT_MASK;
  }

  memset(&g_dx_surfaces[hole], 0, sizeof(g_dx_surfaces[hole]));
}

static void dx_meta_sweep_stale(void)
{
  ULONG i = 0;
  while (i < DX_SURFACE_HT_SIZE) {
    if (g_dx_surfaces[i].Bitmap && !SurfaceLookup(g_dx_surfaces[i].Bitmap)) {
      dx_meta_remove_slot(i);
      continue;
    }

    i++;
  }
}

static void dx_meta_insert(HBITMAP hbm, HANDLE dx_surf, DWORD format,
                           DWORD subresource, BOOLEAN shared)
{
  if (g_dx_surface_count >= DX_SURFACE_MAX_LOAD) {
    dx_meta_sweep_stale();
  }

  if (g_dx_surface_count >= DX_SURFACE_MAX_LOAD) {
    return;
  }

  ULONG idx = bmp_hash_u64((ULONG_PTR)hbm) & DX_SURFACE_HT_MASK;
  for (ULONG step = 0; step < DX_SURFACE_HT_SIZE; step++) {
    DX_SURFACE_META *m = &g_dx_surfaces[idx];
    if (!m->Bitmap || m->Bitmap == hbm) {
      if (!m->Bitmap) {
        g_dx_surface_count++;
      }

      m->Bitmap = hbm;
      m->DxSurface = dx_surf;
      m->Format = format;
      m->Subresource = subresource;
      m->Shared = shared;
      m->GdiRendering = FALSE;
      return;
    }

    idx = (idx + 1u) & DX_SURFACE_HT_MASK;
  }
}

static HBITMAP create_dx_bitmap_internal(HDC hdc, UINT width, UINT height,
                                         DWORD format, DWORD subresource,
                                         BOOL shared, HANDLE hsurf)
{
  if (!width || !height || width > 32768 || height > 32768) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }

  UCHAR bpp = dx_format_bpp(format);
  UserEnter();
  if (hdc && !DcLookup(hdc)) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_HANDLE);
    return nullptr;
  }

  SURFACE *s = SurfaceCreate((LONG)width, (LONG)height, bpp,
                             SURF_OWNS_BITS | SURF_TOPDOWN);
  HBITMAP h = nullptr;
  if (s) {
    if (GdiCreateHandle(&s->Header, GDI_TYPE_BITMAP)) {
      h = (HBITMAP)s->Header.Handle;
      dx_meta_insert(h, hsurf, format, subresource, shared ? TRUE : FALSE);
    }
    else {
      SurfaceDestroy(s);
    }
  }

  UserLeave();
  if (!h) {
    W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
  }

  return h;
}

HBITMAP NTAPI NtGdiCreateBitmapFromDxSurface(HDC hdc, UINT width, UINT height,
                                             DWORD format, HANDLE hsurf)
{
  return create_dx_bitmap_internal(hdc, width, height, format, 0, FALSE, hsurf);
}

HBITMAP NTAPI NtGdiCreateBitmapFromDxSurface2(HDC hdc, UINT width, UINT height,
                                              DWORD format, DWORD subresource,
                                              BOOL shared, HANDLE hsurf)
{
  return create_dx_bitmap_internal(hdc, width, height, format, subresource,
                                   shared, hsurf);
}

HBITMAP NTAPI NtGdiCreateSessionMappedDIBSection(HDC hdc, HANDLE section,
                                                 DWORD offset,
                                                 const BITMAPINFO *user_info,
                                                 UINT usage, UINT header_size,
                                                 ULONG flags,
                                                 ULONG_PTR color_space)
{
  return NtGdiCreateDIBSection(hdc, section, offset, user_info, usage,
                               header_size, flags, color_space, nullptr);
}

BOOL NTAPI NtGdiBeginGdiRendering(HBITMAP hbm, BOOL discard,
                                  HANDLE *user_sync)
{
  (void)user_sync;
  UserEnter();
  SURFACE *s = SurfaceLookup(hbm);
  if (!s) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  DX_SURFACE_META *m = dx_meta_find(hbm);
  if (m) {
    m->GdiRendering = TRUE;
  }

  if (discard && s->Bits && s->Height > 0) {
    LONG stride = s->Stride < 0 ? -s->Stride : s->Stride;
    PUCHAR base = s->Stride < 0
                      ? s->Bits + (LONG_PTR)(s->Height - 1) * s->Stride
                      : s->Bits;
    memset(base, 0, (SIZE_T)stride * (SIZE_T)s->Height);
  }

  UserLeave();
  return TRUE;
}

BOOL NTAPI NtGdiEndGdiRendering(HBITMAP hbm, BOOL discard,
                                BOOL *user_device_lost, HANDLE sync)
{
  (void)discard;
  (void)sync;
  UserEnter();
  SURFACE *s = SurfaceLookup(hbm);
  if (!s) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  DX_SURFACE_META *m = dx_meta_find(hbm);
  if (m) {
    m->GdiRendering = FALSE;
  }

  RECT all = {0, 0, s->Width, s->Height};
  SurfaceMarkDirty(s, &all);
  UserLeave();

  if (user_device_lost) {
    BOOL lost = FALSE;
    if (!NT_SUCCESS(MimeCopyToUser(user_device_lost, &lost, sizeof(lost)))) {
      return FALSE;
    }
  }

  return TRUE;
}

BOOL NTAPI NtGdiDwmCreatedBitmapRemotingOutput(void)
{
  return TRUE;
}

static ULONG sprite_find_slot(HANDLE hsprite)
{
  if (!hsprite || !g_sprite_count) {
    return SPRITE_HT_SIZE;
  }

  ULONG idx = bmp_hash_u64((ULONG_PTR)hsprite) & SPRITE_HT_MASK;
  for (ULONG step = 0; step < SPRITE_HT_SIZE; step++) {
    if (!g_sprites[idx].Handle) {
      return SPRITE_HT_SIZE;
    }

    if (g_sprites[idx].Handle == hsprite) {
      return idx;
    }

    idx = (idx + 1u) & SPRITE_HT_MASK;
  }

  return SPRITE_HT_SIZE;
}

static void sprite_remove_slot(ULONG pos)
{
  if (pos >= SPRITE_HT_SIZE || !g_sprites[pos].Handle) {
    return;
  }

  g_sprite_count--;
  ULONG hole = pos;
  ULONG cur = (hole + 1u) & SPRITE_HT_MASK;
  while (g_sprites[cur].Handle) {
    ULONG home = bmp_hash_u64((ULONG_PTR)g_sprites[cur].Handle) &
                 SPRITE_HT_MASK;
    ULONG dist_cur = (cur - home) & SPRITE_HT_MASK;
    ULONG dist_hole = (cur - hole) & SPRITE_HT_MASK;
    if (dist_cur >= dist_hole) {
      g_sprites[hole] = g_sprites[cur];
      hole = cur;
    }

    cur = (cur + 1u) & SPRITE_HT_MASK;
  }

  memset(&g_sprites[hole], 0, sizeof(g_sprites[hole]));
}

NTSTATUS NTAPI NtGdiDdDestroyFullscreenSprite(HDC hdc, HANDLE hsprite);

NTSTATUS NTAPI NtGdiDdCreateFullscreenSprite(HDC hdc, COLORREF cr_key,
                                             HANDLE *user_sprite,
                                             HDC *user_sprite_dc)
{
  if (!user_sprite || !user_sprite_dc) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  DC *target = DcLookup(hdc);
  if (!target) {
    UserLeave();
    return STATUS_INVALID_HANDLE;
  }

  if (g_sprite_count >= MAX_FULLSCREEN_SPRITES) {
    UserLeave();
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  LONG w = target->Surface ? target->Surface->Width : W32Display.Width;
  LONG h = target->Surface ? target->Surface->Height : W32Display.Height;
  if (w <= 0) {
    w = 640;
  }

  if (h <= 0) {
    h = 480;
  }

  DC *sdc = DcCreate(DC_MEMORY);
  SURFACE *s = sdc ? SurfaceCreate(w, h, 32, SURF_OWNS_BITS | SURF_TOPDOWN)
                   : nullptr;
  HBITMAP hbm = nullptr;
  if (s && GdiCreateHandle(&s->Header, GDI_TYPE_BITMAP)) {
    hbm = (HBITMAP)s->Header.Handle;
    DcSetSurface(sdc, s);
  }
  else {
    if (s) {
      SurfaceDestroy(s);
    }

    if (sdc) {
      GdiDeleteObject(&sdc->Header);
    }

    UserLeave();
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG id = (++g_sprite_seq & 0x7FFFu) + 1u;
  HANDLE hs = (HANDLE)(ULONG_PTR)(0x53500000u | id);
  HDC hsdc = (HDC)sdc->Header.Handle;
  ULONG slot = bmp_hash_u64((ULONG_PTR)hs) & SPRITE_HT_MASK;
  while (g_sprites[slot].Handle) {
    slot = (slot + 1u) & SPRITE_HT_MASK;
  }

  g_sprites[slot].Handle = hs;
  g_sprites[slot].OwnerPid = PsGetCurrentProcessId();
  g_sprites[slot].TargetDc = hdc;
  g_sprites[slot].SpriteDc = hsdc;
  g_sprites[slot].Bitmap = hbm;
  g_sprites[slot].ColorKey = cr_key;
  g_sprite_count++;
  __atomic_add_fetch(&g_visrgn_uniqueness, 1, __ATOMIC_RELEASE);
  UserLeave();

  if (!NT_SUCCESS(MimeCopyToUser(user_sprite, &hs, sizeof(hs))) ||
      !NT_SUCCESS(MimeCopyToUser(user_sprite_dc, &hsdc, sizeof(hsdc)))) {
    NtGdiDdDestroyFullscreenSprite(hdc, hs);
    return STATUS_ACCESS_VIOLATION;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDestroyFullscreenSprite(HDC hdc, HANDLE hsprite)
{
  (void)hdc;
  UserEnter();
  NTSTATUS st = STATUS_INVALID_HANDLE;
  ULONG slot = sprite_find_slot(hsprite);
  if (slot < SPRITE_HT_SIZE) {
    DC *sdc = DcLookup(g_sprites[slot].SpriteDc);
    if (sdc) {
      GdiDeleteObject(&sdc->Header);
    }

    SURFACE *s = SurfaceLookup(g_sprites[slot].Bitmap);
    if (s) {
      GdiDeleteObject(&s->Header);
    }

    sprite_remove_slot(slot);
    __atomic_add_fetch(&g_visrgn_uniqueness, 1, __ATOMIC_RELEASE);
    st = STATUS_SUCCESS;
  }

  UserLeave();
  return st;
}

NTSTATUS NTAPI NtGdiDdNotifyFullscreenSpriteUpdate(HDC hdc, HANDLE hsprite)
{
  (void)hdc;
  UserEnter();
  NTSTATUS st = STATUS_INVALID_HANDLE;
  ULONG slot = sprite_find_slot(hsprite);
  if (slot < SPRITE_HT_SIZE) {
    SURFACE *s = SurfaceLookup(g_sprites[slot].Bitmap);
    if (s) {
      RECT all = {0, 0, s->Width, s->Height};
      SurfaceMarkDirty(s, &all);
    }

    __atomic_add_fetch(&g_visrgn_uniqueness, 1, __ATOMIC_RELEASE);
    st = STATUS_SUCCESS;
  }

  UserLeave();
  return st;
}

ULONG NTAPI NtGdiDdQueryVisRgnUniqueness(void)
{
  ULONG u = __atomic_load_n(&g_visrgn_uniqueness, __ATOMIC_ACQUIRE);
  return MetricsDisplayUniqueness() + u;
}

NTSTATUS NTAPI NtGdiFullscreenControl(ULONG cmd, PVOID user_in, ULONG in_len,
                                      PVOID user_out, ULONG *user_out_len)
{
  (void)cmd;
  if (in_len > 65536 || (in_len && !user_in)) {
    return STATUS_INVALID_PARAMETER;
  }

  if (in_len) {
    BYTE probe = 0;
    if (!NT_SUCCESS(MimeCopyFromUser(&probe, user_in, 1))) {
      return STATUS_ACCESS_VIOLATION;
    }
  }

  if (user_out_len) {
    ULONG out_cap = 0;
    if (!NT_SUCCESS(MimeCopyFromUser(&out_cap, user_out_len,
                                     sizeof(out_cap)))) {
      return STATUS_ACCESS_VIOLATION;
    }

    if (out_cap && !user_out) {
      return STATUS_INVALID_PARAMETER;
    }

    ULONG written = 0;
    if (!NT_SUCCESS(MimeCopyToUser(user_out_len, &written, sizeof(written)))) {
      return STATUS_ACCESS_VIOLATION;
    }
  }

  return STATUS_SUCCESS;
}

static ULONG hlsurf_hash(HSURF hsurf, ULONG info_class)
{
  ULONG64 k = (ULONG_PTR)hsurf ^ ((ULONG64)info_class * 0x9E3779B97F4A7C15ULL);
  return bmp_hash_u64(k);
}

static HLSURF_INFO_ENTRY *hlsurf_find(HSURF hsurf, ULONG info_class)
{
  if (!hsurf || !g_hlsurf_info_count) {
    return nullptr;
  }

  ULONG idx = hlsurf_hash(hsurf, info_class) & HLSURF_HT_MASK;
  for (ULONG step = 0; step < HLSURF_HT_SIZE; step++) {
    HLSURF_INFO_ENTRY *e = &g_hlsurf_infos[idx];
    if (!e->Surf) {
      return nullptr;
    }

    if (e->Surf == hsurf && e->InfoClass == info_class) {
      return e;
    }

    idx = (idx + 1u) & HLSURF_HT_MASK;
  }

  return nullptr;
}

static void hlsurf_remove_slot(ULONG pos)
{
  if (pos >= HLSURF_HT_SIZE || !g_hlsurf_infos[pos].Surf) {
    return;
  }

  W32Free(g_hlsurf_infos[pos].Data);
  g_hlsurf_info_count--;
  ULONG hole = pos;
  ULONG cur = (hole + 1u) & HLSURF_HT_MASK;
  while (g_hlsurf_infos[cur].Surf) {
    ULONG home = hlsurf_hash(g_hlsurf_infos[cur].Surf,
                             g_hlsurf_infos[cur].InfoClass) &
                 HLSURF_HT_MASK;
    ULONG dist_cur = (cur - home) & HLSURF_HT_MASK;
    ULONG dist_hole = (cur - hole) & HLSURF_HT_MASK;
    if (dist_cur >= dist_hole) {
      g_hlsurf_infos[hole] = g_hlsurf_infos[cur];
      hole = cur;
    }

    cur = (cur + 1u) & HLSURF_HT_MASK;
  }

  memset(&g_hlsurf_infos[hole], 0, sizeof(g_hlsurf_infos[hole]));
}

static void hlsurf_sweep_stale(void)
{
  ULONG i = 0;
  while (i < HLSURF_HT_SIZE) {
    HSURF hs = g_hlsurf_infos[i].Surf;
    if (hs && !SurfaceLookup((HBITMAP)hs) && !EngSurfaceFromHandle(hs)) {
      hlsurf_remove_slot(i);
      continue;
    }

    i++;
  }
}

static HLSURF_INFO_ENTRY *hlsurf_upsert(HSURF hsurf, ULONG info_class)
{
  HLSURF_INFO_ENTRY *e = hlsurf_find(hsurf, info_class);
  if (e) {
    return e;
  }

  if (g_hlsurf_info_count >= HLSURF_MAX_LOAD) {
    hlsurf_sweep_stale();
  }

  if (g_hlsurf_info_count >= HLSURF_MAX_LOAD) {
    return nullptr;
  }

  ULONG idx = hlsurf_hash(hsurf, info_class) & HLSURF_HT_MASK;
  while (g_hlsurf_infos[idx].Surf) {
    idx = (idx + 1u) & HLSURF_HT_MASK;
  }

  g_hlsurf_info_count++;
  return &g_hlsurf_infos[idx];
}

NTSTATUS NTAPI NtGdiHLSurfGetInformation(HSURF hsurf, ULONG info_class,
                                         PVOID user_buf, ULONG *user_size)
{
  if (!user_size) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG avail = 0;
  if (!NT_SUCCESS(MimeCopyFromUser(&avail, user_size, sizeof(avail)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  UserEnter();
  SURFACE *s = SurfaceLookup((HBITMAP)hsurf);
  ENG_SURFACE *es = s ? nullptr : EngSurfaceFromHandle(hsurf);
  if (!s && !es) {
    UserLeave();
    return STATUS_INVALID_HANDLE;
  }

  HLSURF_INFO_ENTRY *e = hlsurf_find(hsurf, info_class);
  ULONG needed = 0;
  BYTE *tmp = nullptr;
  if (e && e->Size && e->Data) {
    needed = e->Size;
    if (user_buf && avail >= needed) {
      tmp = W32Alloc(needed);
      if (tmp) {
        memcpy(tmp, e->Data, needed);
      }
    }
  }
  else if (info_class == 0) {
    needed = sizeof(ULONG);
    if (user_buf && avail >= needed) {
      tmp = W32Alloc(needed);
      if (tmp) {
        *(ULONG *)tmp = 0;
      }
    }
  }
  else if (info_class == 2) {
    needed = sizeof(RECT);
    if (user_buf && avail >= needed) {
      tmp = W32Alloc(needed);
      if (tmp) {
        RECT r = s ? s->Dirty
                   : (RECT){0, 0, es->Surf.sizlBitmap.cx,
                            es->Surf.sizlBitmap.cy};
        memcpy(tmp, &r, sizeof(r));
      }
    }
  }
  else {
    struct {
      LONG Width;
      LONG Height;
      ULONG Format;
      ULONG Flags;
    } basic;
    basic.Width = s ? s->Width : es->Surf.sizlBitmap.cx;
    basic.Height = s ? s->Height : es->Surf.sizlBitmap.cy;
    basic.Format = s ? (ULONG)s->Bpp : es->Surf.iBitmapFormat;
    basic.Flags = s ? (ULONG)s->Flags : es->CddFlags;
    needed = sizeof(basic);
    if (user_buf && avail >= needed) {
      tmp = W32Alloc(needed);
      if (tmp) {
        memcpy(tmp, &basic, sizeof(basic));
      }
    }
  }

  UserLeave();

  if (!NT_SUCCESS(MimeCopyToUser(user_size, &needed, sizeof(needed)))) {
    W32Free(tmp);
    return STATUS_ACCESS_VIOLATION;
  }

  if (!user_buf || avail < needed) {
    W32Free(tmp);
    return STATUS_BUFFER_TOO_SMALL;
  }

  if (!tmp) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  NTSTATUS st = MimeCopyToUser(user_buf, tmp, needed);
  W32Free(tmp);
  return NT_SUCCESS(st) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiHLSurfSetInformation(HSURF hsurf, ULONG info_class,
                                         PVOID user_buf, ULONG size)
{
  if (size > 4096 || (size && !user_buf)) {
    return STATUS_INVALID_PARAMETER;
  }

  BYTE *copy = nullptr;
  if (size) {
    copy = W32Alloc(size);
    if (!copy) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (!NT_SUCCESS(MimeCopyFromUser(copy, user_buf, size))) {
      W32Free(copy);
      return STATUS_ACCESS_VIOLATION;
    }
  }

  UserEnter();
  SURFACE *s = SurfaceLookup((HBITMAP)hsurf);
  ENG_SURFACE *es = s ? nullptr : EngSurfaceFromHandle(hsurf);
  if (!s && !es) {
    UserLeave();
    W32Free(copy);
    return STATUS_INVALID_HANDLE;
  }

  if (info_class == 2 && s && copy && size >= sizeof(RECT)) {
    RECT r;
    memcpy(&r, copy, sizeof(r));
    SurfaceMarkDirty(s, &r);
  }

  HLSURF_INFO_ENTRY *e = hlsurf_upsert(hsurf, info_class);
  if (!e) {
    UserLeave();
    W32Free(copy);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  W32Free(e->Data);
  e->Surf = hsurf;
  e->InfoClass = info_class;
  e->Size = size;
  e->Data = copy;
  UserLeave();
  return STATUS_SUCCESS;
}
