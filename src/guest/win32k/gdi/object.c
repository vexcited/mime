/*
 * gdi object handles, stock objects, brushes, pens, logical fonts and region objects.
 *
 * handles look like windows ones: the low 16 bits index the handle table, bits 16..23 hold the object type and
 * bits 24..31 a reuse counter, so gdi32 can tell a handle's type without a system call.
 */
#include "../win32k.h"

#define GDI_MAX_HANDLES 16384

typedef struct GDI_ENTRY {
    GDI_OBJECT *Object;
    UCHAR Unique;
} GDI_ENTRY;

/* the bit of a stock object in its handle, by which gdi32 records it in a metafile as a stock one. */
#define GDI_HANDLE_STOCK 0x800000u

static GDI_ENTRY *g_table;
static ULONG g_next_free = 1;
static GDI_OBJECT *g_stock[STOCK_LAST + 1];
static GDI_OBJECT *g_stock_unaware[STOCK_LAST + 1]; /* the fonts of a program that is not dpi aware. */
static GDI_OBJECT *g_gui_fonts[16]; /* DEFAULT_GUI_FONT at the dpis from 120 to 480, made when asked. */

static HANDLE make_handle(ULONG index, UCHAR type, UCHAR unique)
{
    return (HANDLE)(ULONG_PTR)(((ULONG)unique << 24) | ((ULONG)type << 16) | index);
}

UCHAR GdiHandleType(HANDLE handle)
{
    return (UCHAR)(((ULONG_PTR)handle >> 16) & 0x7F);
}

HANDLE GdiCreateHandle(GDI_OBJECT *object, UCHAR type)
{
    if (!g_table) {
        g_table = W32Alloc(GDI_MAX_HANDLES * sizeof(GDI_ENTRY));
        if (!g_table)
            return nullptr;
    }
    for (ULONG n = 0; n < GDI_MAX_HANDLES; n++) {
        ULONG i = g_next_free;
        g_next_free = g_next_free + 1 >= GDI_MAX_HANDLES ? 1 : g_next_free + 1;
        if (!g_table[i].Object) {
            g_table[i].Object = object;
            g_table[i].Unique++;
            object->Type = type;
            object->Handle = make_handle(i, type, g_table[i].Unique);
            object->OwnerPid = PsGetCurrentProcessId();
            GdiSharedSet(object);
            return object->Handle;
        }
    }
    DbgPrint("win32k: gdi handle table full\n");
    return nullptr;
}

/*
 * GreCreateDisplayDC with its alternate type: the handle of a metafile dc has the type LO_ALTDC_TYPE, 0x21, by which
 * gdi32 records what is drawn on it.
 */
void GdiMakeAltHandle(GDI_OBJECT *object)
{
    object->Handle = (HANDLE)((ULONG_PTR)object->Handle | 0x200000);
    GdiSharedSetUpper(object->Handle);
}

void GdiFreeHandle(GDI_OBJECT *object)
{
    ULONG i = (ULONG)(ULONG_PTR)object->Handle & 0xFFFF;
    if (i && i < GDI_MAX_HANDLES && g_table[i].Object == object) {
        g_table[i].Object = nullptr;
        GdiSharedClear(i);
    }
    object->Handle = nullptr;
}

GDI_OBJECT *GdiLookup(HANDLE handle, UCHAR type)
{
    ULONG_PTR v = (ULONG_PTR)handle;
    ULONG i = (ULONG)(v & 0xFFFF);
    if (!g_table || !i || i >= GDI_MAX_HANDLES)
        return nullptr;
    GDI_OBJECT *o = g_table[i].Object;
    /* a 32-bit program hands its handles back zero extended, windows makes them sign extended. */
    if (!o || ((ULONG)(ULONG_PTR)o->Handle & ~GDI_HANDLE_STOCK) != ((ULONG)v & ~GDI_HANDLE_STOCK))
        return nullptr;
    if (type && o->Type != type)
        return nullptr;
    if (o->User)
        GdiObjectAttrPull(o);
    return o;
}

void GdiForEachRegionOf(HANDLE pid, void (*fn)(GDI_OBJECT *object))
{
    for (ULONG i = 1; g_table && i < GDI_MAX_HANDLES; i++) {
        GDI_OBJECT *o = g_table[i].Object;
        if (o && o->Type == GDI_TYPE_REGION && o->User && o->OwnerPid == pid)
            fn(o);
    }
}

#define GDI_TYPE_SERVER_METAFILE 0x15
#define GDI_FLAG_UNXFERABLE 0x08

typedef struct GDI_SERVER_METAFILE {
  GDI_OBJECT Header;
  DWORD Type;
  DWORD Mm;
  DWORD XExt;
  DWORD YExt;
  ULONG Size;
  BYTE *Data;
} GDI_SERVER_METAFILE;

static void destroy_object(GDI_OBJECT *o)
{
    if (o->User) {
        GdiObjectAttrForget(o);
        /* the block of a font is gdi32's, which frees it itself. */
        if (o->Type == GDI_TYPE_FONT)
            o->User = nullptr;
        else
            GdiAttrFree(o, 0x20);
    }
    switch (o->Type) {
    case GDI_TYPE_BITMAP:
        SurfaceDestroy((SURFACE *)o);
        return;
    case GDI_TYPE_REGION:
        RgnFree(&((GDI_REGION *)o)->Region);
        break;
    case GDI_TYPE_BRUSH:
        if (((BRUSH *)o)->Pattern)
            SurfaceDestroy(((BRUSH *)o)->Pattern);
        break;
    case GDI_TYPE_SERVER_METAFILE:
        W32Free(((GDI_SERVER_METAFILE *)o)->Data);
        break;
    case GDI_TYPE_DC:
        DcFree((DC *)o);
        return;
    case GDI_TYPE_PALETTE:
        PaletteFree((PALETTE *)o);
        return;
    }
    GdiFreeHandle(o);
    W32Free(o);
}

/* objects selected into a dc are destroyed when the dc lets go of them. */
void GdiDeleteObject(GDI_OBJECT *o)
{
    if (o->Flags & (GDI_FLAG_STOCK | GDI_FLAG_SYSTEM))
        return;
    if (o->SelectCount) {
        o->Flags |= GDI_FLAG_DELETE_PENDING;
        return;
    }
    destroy_object(o);
}

/* a window dc outlives its window when the program releases it late. */
void GdiWindowDestroyed(struct WND *w)
{
    for (ULONG i = 1; g_table && i < GDI_MAX_HANDLES; i++) {
        GDI_OBJECT *o = g_table[i].Object;
        if (o && o->Type == GDI_TYPE_DC && ((DC *)o)->Window == w)
            ((DC *)o)->Window = nullptr;
    }
}

/* the memory dc a bitmap is selected into, which windows keeps in the surface. */
DC *GdiSelectingDc(const SURFACE *s)
{
    for (ULONG i = 1; g_table && i < GDI_MAX_HANDLES; i++) {
        GDI_OBJECT *o = g_table[i].Object;
        if (o && o->Type == GDI_TYPE_DC && (((DC *)o)->Flags & DC_MEMORY) && ((DC *)o)->Surface == s)
            return (DC *)o;
    }
    return nullptr;
}

ULONG GdiCountProcessObjects(HANDLE pid)
{
    ULONG n = 0;
    for (ULONG i = 1; g_table && i < GDI_MAX_HANDLES; i++) {
        GDI_OBJECT *o = g_table[i].Object;
        if (o && o->OwnerPid == pid && !(o->Flags & (GDI_FLAG_STOCK | GDI_FLAG_SYSTEM)))
            n++;
    }
    return n;
}

void GdiReleaseProcessObjects(HANDLE pid)
{
    if (!g_table)
        return;
    /* dcs first, so the objects they select become free. */
    for (int pass = 0; pass < 2; pass++) {
        for (ULONG i = 1; i < GDI_MAX_HANDLES; i++) {
            GDI_OBJECT *o = g_table[i].Object;
            if (!o || o->OwnerPid != pid || (o->Flags & (GDI_FLAG_STOCK | GDI_FLAG_SYSTEM)))
                continue;
            if ((pass == 0) != (o->Type == GDI_TYPE_DC))
                continue;
            o->SelectCount = 0;
            destroy_object(o);
        }
    }
}

/* ------------------------------------------------------------------ objects */

static BRUSH *new_brush(UINT style, COLORREF color, ULONG_PTR hatch)
{
    BRUSH *b = W32Alloc(sizeof(BRUSH));
    if (!b)
        return nullptr;
    b->Style = style;
    /* PALETTEINDEX and PALETTERGB stay, the dc they draw in decides their color. */
    b->Color = color & 0x03FFFFFF;
    b->Hatch = hatch;
    b->SysColor = -1;
    if (!GdiCreateHandle(&b->Header, GDI_TYPE_BRUSH)) {
        W32Free(b);
        return nullptr;
    }
    return b;
}

BRUSH *GdiCreateBrush(UINT style, COLORREF color, ULONG_PTR hatch)
{
    return new_brush(style, color, hatch);
}

BRUSH *GdiCreateSystemBrush(COLORREF color, int sys_color)
{
    BRUSH *b = new_brush(BS_SOLID, color, 0);
    if (b) {
        b->Header.Flags |= GDI_FLAG_SYSTEM;
        b->SysColor = sys_color;
        GdiSharedSet(&b->Header);
    }
    return b;
}

/* hbrGray of LW_BrushInit in win32kfull: a monochrome 8 by 8 pattern of rows 0x55 and 0xaa, public. */
BRUSH *GdiCreateGrayBrush(void)
{
    SURFACE *pattern = SurfaceCreate(8, 8, 1, 0);
    BRUSH *b = pattern ? new_brush(BS_PATTERN, 0, 0) : nullptr;
    if (!b) {
        SurfaceDestroy(pattern);
        return nullptr;
    }
    for (LONG y = 0; y < 8; y++)
        for (LONG x = 0; x < 8; x++)
            SurfacePutRaw(pattern, x, y, (x + y) & 1);
    b->Pattern = pattern;
    b->Header.Flags |= GDI_FLAG_SYSTEM;
    GdiSharedSet(&b->Header);
    return b;
}

static PEN *new_pen(UINT style, LONG width, COLORREF color, UCHAR type)
{
    PEN *p = W32Alloc(sizeof(PEN));
    if (!p)
        return nullptr;
    p->Style = style;
    p->Width = width;
    p->Color = color & 0x03FFFFFF;
    p->BrushStyle = style == PS_NULL ? BS_NULL : BS_SOLID;
    if (!GdiCreateHandle(&p->Header, type)) {
        W32Free(p);
        return nullptr;
    }
    return p;
}

static FONT *new_font(const LOGFONTW *lf)
{
    FONT *f = W32Alloc(sizeof(FONT));
    if (!f)
        return nullptr;
    f->Logical = *lf;
    f->Logical.lfFaceName[LF_FACESIZE - 1] = 0;
    if (!GdiCreateHandle(&f->Header, GDI_TYPE_FONT)) {
        W32Free(f);
        return nullptr;
    }
    return f;
}

FONT *GdiCreateFont(const LOGFONTW *lf)
{
    return new_font(lf);
}

GDI_REGION *GdiCreateRegion(void)
{
    GDI_REGION *r = W32Alloc(sizeof(GDI_REGION));
    if (!r)
        return nullptr;
    RgnInit(&r->Region);
    if (!GdiCreateHandle(&r->Header, GDI_TYPE_REGION)) {
        W32Free(r);
        return nullptr;
    }
    return r;
}

static GDI_OBJECT *publish(GDI_OBJECT *o, int slot)
{
    if (!o)
        return nullptr;
    o->Flags |= GDI_FLAG_STOCK;
    o->Handle = (HANDLE)((ULONG_PTR)o->Handle | GDI_HANDLE_STOCK);
    GdiSharedSet(o);
    GdiSharedStock(slot, o->Handle);
    return o;
}

/* a stock object no slot of the shared table names, as the color space of a fresh dc. */
void GdiMakeStockHandle(GDI_OBJECT *o)
{
    o->Flags |= GDI_FLAG_STOCK;
    o->Handle = (HANDLE)((ULONG_PTR)o->Handle | GDI_HANDLE_STOCK);
    GdiSharedSet(o);
}

static void make_stock(int index, GDI_OBJECT *o)
{
    g_stock[index] = publish(o, index);
}

static GDI_OBJECT *make_font(LONG height, LONG width, LONG weight, UCHAR charset, UCHAR out, UCHAR clip,
                             UCHAR quality, UCHAR pitch, PCWSTR face)
{
    LOGFONTW lf;
    memset(&lf, 0, sizeof(lf));
    lf.lfHeight = height;
    lf.lfWidth = width;
    lf.lfWeight = weight;
    lf.lfCharSet = charset;
    lf.lfOutPrecision = out;
    lf.lfClipPrecision = clip;
    lf.lfQuality = quality;
    lf.lfPitchAndFamily = pitch;
    wcscpy(lf.lfFaceName, face);
    FONT *f = new_font(&lf);
    return f ? &f->Header : nullptr;
}

/*
 * the stock fonts of win32kfull. OEM_FIXED_FONT, SYSTEM_FONT and SYSTEM_FIXED_FONT are the faces of the files named
 * by Gre_Initialize\SmallFont, vgaoem, vgasys and vgafix, or by LargeFont, the 8514 ones, when the dpi of the session
 * is above 108, and then the small ones are those of a program that is not dpi aware. their logical fonts are the
 * metrics of the face, so these are the logical fonts of the six files. DEVICE_DEFAULT_FONT is SYSTEM_FONT again,
 * ANSI_FIXED_FONT and ANSI_VAR_FONT the fonts of the display driver, cdd, which are those at any dpi.
 */
static const struct {
    SHORT Height, Width, Weight;
    UCHAR CharSet, Pitch;
    PCWSTR Face;
} g_system_fonts[2][3] = {
    {{12, 8, FW_NORMAL, OEM_CHARSET, FIXED_PITCH | FF_MODERN, L"Terminal"},
     {16, 7, FW_BOLD, ANSI_CHARSET, VARIABLE_PITCH | FF_SWISS, L"System"},
     {15, 8, FW_NORMAL, ANSI_CHARSET, FIXED_PITCH | FF_MODERN, L"Fixedsys"}},
    {{20, 10, FW_NORMAL, OEM_CHARSET, FIXED_PITCH | FF_MODERN, L"8514oem"},
     {20, 9, FW_BOLD, ANSI_CHARSET, VARIABLE_PITCH | FF_SWISS, L"System"},
     {20, 10, FW_NORMAL, ANSI_CHARSET, FIXED_PITCH | FF_MODERN, L"Fixedsys"}},
};

static const int g_system_index[3] = {OEM_FIXED_FONT, SYSTEM_FONT, SYSTEM_FIXED_FONT};

BOOLEAN GdiLargeStockFonts(void)
{
    return W32SystemDpi() > 108;
}

static void system_fonts(GDI_OBJECT **table, ULONG set, int slots)
{
    for (ULONG i = 0; i < 3; i++) {
        int index = g_system_index[i];
        table[index] = publish(make_font(g_system_fonts[set][i].Height, g_system_fonts[set][i].Width,
                                         g_system_fonts[set][i].Weight, g_system_fonts[set][i].CharSet,
                                         OUT_STRING_PRECIS, CLIP_STROKE_PRECIS, PROOF_QUALITY,
                                         g_system_fonts[set][i].Pitch, g_system_fonts[set][i].Face),
                               slots + index);
    }
}

/* the height of DEFAULT_GUI_FONT, 8 points of MS Shell Dlg at a dpi. */
static LONG gui_height(UINT dpi)
{
    return -(LONG)((8 * dpi + 36) / 72);
}

static GDI_OBJECT *gui_font(LONG height)
{
    return make_font(height, 0, FW_NORMAL, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, 0,
                     L"MS Shell Dlg");
}

static void stock_fonts(void)
{
    UINT dpi = W32SystemDpi();
    BOOLEAN large = GdiLargeStockFonts();
    system_fonts(g_stock, large, 0);
    if (large)
        system_fonts(g_stock_unaware, 0, 22);
    if (!g_stock[SYSTEM_FONT])
        return;
    const LOGFONTW *system = &((FONT *)g_stock[SYSTEM_FONT])->Logical;
    make_stock(DEVICE_DEFAULT_FONT,
               make_font(system->lfHeight, system->lfWidth, system->lfWeight, system->lfCharSet, system->lfOutPrecision,
                         system->lfClipPrecision, system->lfQuality, system->lfPitchAndFamily, system->lfFaceName));
    make_stock(ANSI_FIXED_FONT, make_font(12, 9, FW_NORMAL, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_STROKE_PRECIS,
                                          PROOF_QUALITY, FIXED_PITCH, L"Courier"));
    make_stock(ANSI_VAR_FONT, make_font(12, 9, FW_NORMAL, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_STROKE_PRECIS,
                                        PROOF_QUALITY, VARIABLE_PITCH, L"MS Sans Serif"));
    /* FinishStockFontInit: the gui font at the dpi of the session, and that one scaled to 96 for an unaware program. */
    LONG height = gui_height(dpi);
    make_stock(DEFAULT_GUI_FONT, gui_font(height));
    g_stock_unaware[DEFAULT_GUI_FONT] = publish(gui_font(W32MulDiv(height, 96, (LONG)dpi)), 22 + DEFAULT_GUI_FONT);
}

/* GreEnsureDpiDepDefaultGuiFontForPlateau: gdi32full asks for the gui font of a dpi the first time it needs it. */
NTSTATUS NTAPI NtGdiEnsureDpiDepDefaultGuiFontForPlateau(UINT dpi)
{
    if (dpi == 96 || dpi % 24 || dpi < 120 || dpi > 480)
        return STATUS_SUCCESS;
    ULONG slot = (dpi - 120) / 24;
    UserEnter();
    if (!g_gui_fonts[slot])
        g_gui_fonts[slot] = publish(gui_font(gui_height(dpi)), 44 + (int)slot);
    UserLeave();
    return STATUS_SUCCESS;
}

static SURFACE *g_display_bitmap;

SURFACE *GdiDisplayBitmap(void)
{
    return g_display_bitmap;
}

static SURFACE *g_stock_bitmap;

SURFACE *GdiStockBitmap(void)
{
    return g_stock_bitmap;
}

void GdiInitializeStockObjects(void)
{
    make_stock(WHITE_BRUSH, &new_brush(BS_SOLID, RGB(255, 255, 255), 0)->Header);
    make_stock(LTGRAY_BRUSH, &new_brush(BS_SOLID, RGB(192, 192, 192), 0)->Header);
    make_stock(GRAY_BRUSH, &new_brush(BS_SOLID, RGB(128, 128, 128), 0)->Header);
    make_stock(DKGRAY_BRUSH, &new_brush(BS_SOLID, RGB(64, 64, 64), 0)->Header);
    make_stock(BLACK_BRUSH, &new_brush(BS_SOLID, RGB(0, 0, 0), 0)->Header);
    make_stock(NULL_BRUSH, &new_brush(BS_NULL, 0, 0)->Header);
    make_stock(WHITE_PEN, &new_pen(PS_SOLID, 0, RGB(255, 255, 255), GDI_TYPE_PEN)->Header);
    make_stock(BLACK_PEN, &new_pen(PS_SOLID, 0, RGB(0, 0, 0), GDI_TYPE_PEN)->Header);
    make_stock(NULL_PEN, &new_pen(PS_NULL, 0, 0, GDI_TYPE_PEN)->Header);
    make_stock(DC_BRUSH, &new_brush(BS_SOLID, RGB(255, 255, 255), 0)->Header);
    make_stock(DC_PEN, &new_pen(PS_SOLID, 0, RGB(0, 0, 0), GDI_TYPE_PEN)->Header);
    PALETTE *palette = PaletteCreateStock();
    make_stock(DEFAULT_PALETTE, palette ? &palette->Header : nullptr);
    /* the bitmap of one monochrome pixel at index 21, which gdi32 gives for CreateBitmap of size 0. */
    SURFACE *bitmap = SurfaceCreate(1, 1, 1, 0);
    if (bitmap && GdiCreateHandle(&bitmap->Header, GDI_TYPE_BITMAP)) {
        bitmap->Header.Flags |= GDI_FLAG_STOCK;
        bitmap->Header.Handle = (HANDLE)((ULONG_PTR)bitmap->Header.Handle | GDI_HANDLE_STOCK);
        GdiSharedSet(&bitmap->Header);
        GdiSharedStock(21, bitmap->Header.Handle);
        g_stock_bitmap = bitmap;
    }
    SURFACE *display = SurfaceCreate(1, 1, 32, 0);
    if (display && GdiCreateHandle(&display->Header, GDI_TYPE_BITMAP)) {
        display->Header.Flags |= GDI_FLAG_STOCK;
        GdiSharedSet(&display->Header);
        g_display_bitmap = display;
    }
    stock_fonts();
}

GDI_OBJECT *GdiStockObject(int index)
{
    if (index < 0 || index > STOCK_LAST)
        return nullptr;
    if (index != DEFAULT_GUI_FONT && g_stock_unaware[index] && DpiCurrentAwareness() == DPI_AWARE_UNAWARE)
        return g_stock_unaware[index];
    return g_stock[index];
}

HANDLE GdiStockHandle(int index)
{
    GDI_OBJECT *o = GdiStockObject(index);
    return o ? o->Handle : nullptr;
}

/* ------------------------------------------------------------------ services */

HANDLE NTAPI NtGdiGetStockObject(int index)
{
    /* GreGetStockObject has none for DEFAULT_GUI_FONT, which gdi32full takes from the shared memory by dpi. */
    if (index == DEFAULT_GUI_FONT)
        return nullptr;
    UserEnter();
    GDI_OBJECT *o = GdiStockObject(index);
    UserLeave();
    return o ? o->Handle : nullptr;
}

/*
 * NtGdiCreateClientObj of win32kfull: a handle of type 6 for an object gdi32 keeps itself, a metafile among them, with
 * the kind it asks for in the upper bits. win32k holds nothing for it.
 */
HANDLE NTAPI NtGdiCreateClientObj(ULONG type)
{
    if ((type & 0xFF00FFFF) || !(type & 0x600000) || (type & 0x1F0000) != 0x60000)
        return nullptr;
    UserEnter();
    GDI_OBJECT *o = W32Alloc(sizeof(*o));
    HANDLE h = nullptr;
    if (o) {
        memset(o, 0, sizeof(*o));
        h = GdiCreateHandle(o, (UCHAR)(type >> 16));
        if (!h)
            W32Free(o);
    }
    UserLeave();
    return h;
}

BOOL NTAPI NtGdiDeleteClientObj(HANDLE handle)
{
    UserEnter();
    GDI_OBJECT *o = GdiLookup(handle, 0);
    BOOL ok = o && (o->Type & 0x1F) == 6;
    if (ok) {
        GdiFreeHandle(o);
        W32Free(o);
    }
    UserLeave();
    return ok;
}

BOOL NTAPI NtGdiDeleteObjectApp(HANDLE handle)
{
    UserEnter();
    GDI_OBJECT *o = GdiLookup(handle, 0);
    BOOL ok = FALSE;
    if (o && o->Type == GDI_TYPE_PALETTE && o->SelectCount && !(o->Flags & GDI_FLAG_STOCK)) {
        /* a palette a dc holds stays, and the call fails: measured on windows. */
        ok = FALSE;
    } else if (o && !(o->Flags & GDI_FLAG_STOCK)) {
        GdiDeleteObject(o);
        ok = TRUE;
    } else if (o) {
        ok = TRUE; /* deleting a stock object is a harmless no-op on windows. */
    }
    UserLeave();
    return ok;
}

HBRUSH NTAPI NtGdiCreateSolidBrush(COLORREF color, HBRUSH reuse)
{
    UserEnter();
    BRUSH *b = new_brush(BS_SOLID, color, 0);
    if (b)
        GdiBrushAttrAttach(&b->Header);
    UserLeave();
    return b ? (HBRUSH)b->Header.Handle : nullptr;
}

/* gdi32full passes the style, the colour and whether a pen asks for it. windows knows six hatches. */
HBRUSH NTAPI NtGdiCreateHatchBrushInternal(ULONG style, COLORREF color, BOOL pen)
{
    if (style > 5)
        return nullptr;
    UserEnter();
    BRUSH *b = new_brush(BS_HATCHED, color, style);
    UserLeave();
    return b ? (HBRUSH)b->Header.Handle : nullptr;
}

HPEN NTAPI NtGdiCreatePen(int style, int width, COLORREF color, HBRUSH reuse)
{
    UserEnter();
    PEN *p = new_pen((UINT)style & PS_STYLE_MASK, width < 0 ? 0 : width, color, GDI_TYPE_PEN);
    UserLeave();
    return p ? (HPEN)p->Header.Handle : nullptr;
}

/* pens of ExtCreatePen keep their type, end cap and join; custom dashes are not kept. */
/*
 * gdi32full passes the style, the width, the style, colour and hatch of the brush as the program gave them and as
 * the kernel takes them, a dib made a BITMAPINFOHEADER for the pattern pens, the count and the array of user styles,
 * the size of the dib, whether CreatePen asks and a brush.
 */
HPEN NTAPI NtGdiExtCreatePen(ULONG style, ULONG width, ULONG brush_style, ULONG color, ULONG_PTR client_hatch,
                             ULONG_PTR hatch, ULONG count, const DWORD *styles, ULONG dib_size, BOOL old_style,
                             HBRUSH brush)
{
    if ((style & PS_TYPE_MASK) == PS_COSMETIC && width != 1) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    UserEnter();
    PEN *p = new_pen(style, (LONG)width, brush_style == BS_NULL ? 0 : color, GDI_TYPE_EXTPEN);
    if (p) {
        p->BrushStyle = brush_style;
        p->Hatch = client_hatch;
        if (brush_style == BS_NULL)
            p->Style = (p->Style & ~(UINT)PS_STYLE_MASK) | PS_NULL;
    }
    UserLeave();
    return p ? (HPEN)p->Header.Handle : nullptr;
}

HFONT NTAPI NtGdiHfontCreate(const LOGFONTW *font, ULONG size, ULONG type, ULONG flags, PVOID reserved)
{
    LOGFONTW lf;
    if (size < sizeof(LOGFONTW) || !NT_SUCCESS(MimeCopyFromUser(&lf, font, sizeof(lf))))
        return nullptr;
    lf.lfFaceName[LF_FACESIZE - 1] = 0;
    FontAskFor(lf.lfFaceName);
    UserEnter();
    FONT *f = new_font(&lf);
    UserLeave();
    return f ? (HFONT)f->Header.Handle : nullptr;
}

int NTAPI NtGdiExtGetObjectW(HANDLE handle, int size, PVOID buffer)
{
    UserEnter();
    GDI_OBJECT *o = GdiLookup(handle, 0);
    union {
        LOGBRUSH brush;
        LOGPEN pen;
        EXTLOGPEN extpen;
        LOGFONTW font;
        DIBSECTION dib;
        LOGCOLORSPACEW space;
    } out;
    int needed = 0;
    memset(&out, 0, sizeof(out));
    if (o && o != &g_display_bitmap->Header) {
        switch (o->Type) {
        case GDI_TYPE_BRUSH: {
            BRUSH *b = (BRUSH *)o;
            out.brush.lbStyle = b->Style;
            out.brush.lbColor = b->SysColor >= 0 ? MetricsSysColor(b->SysColor) : b->Color;
            out.brush.lbHatch = b->Hatch;
            needed = sizeof(LOGBRUSH);
            break;
        }
        case GDI_TYPE_PEN: {
            PEN *p = (PEN *)o;
            out.pen.lopnStyle = p->Style;
            out.pen.lopnWidth.x = p->Width;
            out.pen.lopnColor = p->Color;
            needed = sizeof(LOGPEN);
            break;
        }
        case GDI_TYPE_EXTPEN: {
            PEN *p = (PEN *)o;
            out.extpen.elpPenStyle = p->Style;
            out.extpen.elpWidth = (DWORD)p->Width;
            out.extpen.elpBrushStyle = p->BrushStyle;
            out.extpen.elpColor = p->Color;
            out.extpen.elpHatch = p->Hatch;
            needed = (int)offsetof(EXTLOGPEN, elpStyleEntry);
            break;
        }
        case GDI_TYPE_FONT:
            out.font = ((FONT *)o)->Logical;
            needed = sizeof(LOGFONTW);
            break;
        case GDI_TYPE_BITMAP: {
            SURFACE *s = (SURFACE *)o;
            out.dib.dsBm.bmWidth = s->Width;
            out.dib.dsBm.bmHeight = s->Height;
            out.dib.dsBm.bmWidthBytes = ((s->Width * s->Bpp + 15) / 16) * 2;
            out.dib.dsBm.bmPlanes = 1;
            out.dib.dsBm.bmBitsPixel = s->Bpp;
            needed = sizeof(BITMAP);
            if (s->UserBits) {
                out.dib.dsBm.bmBits = s->UserBits;
                out.dib.dsBm.bmWidthBytes = s->Stride < 0 ? -s->Stride : s->Stride;
                out.dib.dshSection = s->UserSection;
                out.dib.dsOffset = s->UserSectionOffset;
                out.dib.dsBmih = s->Info;
                /* the header of a top-down section says its height as a bottom-up one would. */
                if (out.dib.dsBmih.biHeight < 0)
                    out.dib.dsBmih.biHeight = -out.dib.dsBmih.biHeight;
                memcpy(out.dib.dsBitfields, s->Masks, sizeof(s->Masks));
                if (size >= (int)sizeof(DIBSECTION))
                    needed = sizeof(DIBSECTION);
            }
            break;
        }
        case GDI_TYPE_REGION:
            needed = 0;
            break;
        case GDI_TYPE_COLORSPACE:
            /* the LOGCOLORSPACEW, and nothing to a caller without room for all of it. */
            memcpy(&out, ColorSpaceLog(o), sizeof(LOGCOLORSPACEW));
            needed = buffer && size >= (int)sizeof(LOGCOLORSPACEW) ? sizeof(LOGCOLORSPACEW) : 0;
            break;
        case GDI_TYPE_PALETTE:
            /* the number of entries as a WORD, nothing into less room than that. */
            memcpy(&out, &((PALETTE *)o)->Count, sizeof(WORD));
            needed = size && size < (int)sizeof(WORD) ? 0 : sizeof(WORD);
            break;
        }
    }
    UserLeave();
    if (!buffer)
        return needed;
    int n = size < needed ? size : needed;
    if (n > 0 && !NT_SUCCESS(MimeCopyToUser(buffer, &out, (SIZE_T)n)))
        return 0;
    return n;
}

/* ------------------------------------------------------------------ region services */

static GDI_REGION *region_of(HRGN h)
{
    return (GDI_REGION *)GdiLookup(h, GDI_TYPE_REGION);
}

HRGN NTAPI NtGdiCreateRectRgn(int left, int top, int right, int bottom)
{
    UserEnter();
    GDI_REGION *r = GdiCreateRegion();
    if (r) {
        RECT rc = {W32Min(left, right), W32Min(top, bottom), W32Max(left, right), W32Max(top, bottom)};
        RgnSetRect(&r->Region, &rc);
        GdiRegionAttrAttach(&r->Header);
    }
    UserLeave();
    return r ? (HRGN)r->Header.Handle : nullptr;
}

/* an ellipse in the rectangle, which windows gives no attributes. */
HRGN NTAPI NtGdiCreateEllipticRgn(int left, int top, int right, int bottom)
{
    UserEnter();
    GDI_REGION *r = GdiCreateRegion();
    if (r)
        RgnRoundRect(&r->Region, left, top, right, bottom, right > left ? right - left : left - right,
                     bottom > top ? bottom - top : top - bottom);
    UserLeave();
    return r ? (HRGN)r->Header.Handle : nullptr;
}

HRGN NTAPI NtGdiCreateRoundRectRgn(int left, int top, int right, int bottom, int width, int height)
{
    UserEnter();
    GDI_REGION *r = GdiCreateRegion();
    if (r)
        RgnRoundRect(&r->Region, left, top, right, bottom, width, height);
    UserLeave();
    return r ? (HRGN)r->Header.Handle : nullptr;
}

HRGN NTAPI NtGdiExtCreateRegion(const XFORM *xform, DWORD size, const RGNDATA *data)
{
    RGNDATAHEADER header;
    if (size < sizeof(header) || !NT_SUCCESS(MimeCopyFromUser(&header, data, sizeof(header))))
        return nullptr;
    if (header.nCount > 100000 || size < sizeof(header) + header.nCount * sizeof(RECT))
        return nullptr;
    XFORM xf;
    BOOLEAN have_xform = xform && NT_SUCCESS(MimeCopyFromUser(&xf, xform, sizeof(xf)));
    if (have_xform && xf.eM11 == 1 && xf.eM22 == 1 && !xf.eM12 && !xf.eM21 && !xf.eDx && !xf.eDy)
        have_xform = FALSE;
    RECT *rects = W32Alloc(header.nCount * sizeof(RECT) + 1);
    if (!rects)
        return nullptr;
    HRGN result = nullptr;
    if (NT_SUCCESS(MimeCopyFromUser(rects, (const UCHAR *)data + header.dwSize, header.nCount * sizeof(RECT)))) {
        UserEnter();
        GDI_REGION *r = GdiCreateRegion();
        if (r) {
            if (have_xform)
                RgnTransform(&r->Region, rects, header.nCount, &xf);
            else
                RgnFromRects(&r->Region, rects, header.nCount);
            result = (HRGN)r->Header.Handle;
        }
        UserLeave();
    }
    W32Free(rects);
    return result;
}

int NTAPI NtGdiCombineRgn(HRGN dst, HRGN a, HRGN b, int mode)
{
    UserEnter();
    GDI_REGION *d = region_of(dst), *ra = region_of(a), *rb = mode == RGN_COPY ? nullptr : region_of(b);
    int result = ERROR;
    if (d && ra && (mode == RGN_COPY || rb) && mode >= RGN_AND && mode <= RGN_COPY) {
        REGION empty;
        RgnInit(&empty);
        if (RgnCombine(&d->Region, &ra->Region, rb ? &rb->Region : &empty, mode))
            result = RgnComplexity(&d->Region);
    }
    UserLeave();
    return result;
}

BOOL NTAPI NtGdiSetRectRgn(HRGN region, int left, int top, int right, int bottom)
{
    UserEnter();
    GDI_REGION *r = region_of(region);
    RECT rc = {W32Min(left, right), W32Min(top, bottom), W32Max(left, right), W32Max(top, bottom)};
    BOOL ok = r && RgnSetRect(&r->Region, &rc);
    UserLeave();
    return ok;
}

int NTAPI NtGdiOffsetRgn(HRGN region, int x, int y)
{
    UserEnter();
    GDI_REGION *r = region_of(region);
    int result = ERROR;
    if (r) {
        RgnOffset(&r->Region, x, y);
        result = RgnComplexity(&r->Region);
    }
    UserLeave();
    return result;
}

int NTAPI NtGdiGetRgnBox(HRGN region, LPRECT rect)
{
    UserEnter();
    GDI_REGION *r = region_of(region);
    RECT box = {0, 0, 0, 0};
    int result = ERROR;
    if (r) {
        box = r->Region.Extents;
        result = RgnComplexity(&r->Region);
    }
    UserLeave();
    if (result != ERROR && !NT_SUCCESS(MimeCopyToUser(rect, &box, sizeof(box))))
        return ERROR;
    return result;
}

BOOL NTAPI NtGdiPtInRegion(HRGN region, int x, int y)
{
    UserEnter();
    GDI_REGION *r = region_of(region);
    BOOL in = r && RgnPtIn(&r->Region, x, y);
    UserLeave();
    return in;
}

BOOL NTAPI NtGdiRectInRegion(HRGN region, LPRECT rect)
{
    RECT rc;
    if (!NT_SUCCESS(MimeCopyFromUser(&rc, rect, sizeof(rc))))
        return FALSE;
    UserEnter();
    GDI_REGION *r = region_of(region);
    BOOL in = r && RgnRectIn(&r->Region, &rc);
    UserLeave();
    return in;
}

BOOL NTAPI NtGdiEqualRgn(HRGN a, HRGN b)
{
    UserEnter();
    GDI_REGION *ra = region_of(a), *rb = region_of(b);
    BOOL eq = ra && rb && RgnEqual(&ra->Region, &rb->Region);
    UserLeave();
    return eq;
}

DWORD NTAPI NtGdiGetRegionData(HRGN region, DWORD size, LPRGNDATA data)
{
    UserEnter();
    GDI_REGION *r = region_of(region);
    DWORD needed = 0;
    if (r) {
        needed = (DWORD)(sizeof(RGNDATAHEADER) + r->Region.Count * sizeof(RECT));
        if (data && size >= needed) {
            RGNDATAHEADER h = {sizeof(RGNDATAHEADER), RDH_RECTANGLES, r->Region.Count,
                               (DWORD)(r->Region.Count * sizeof(RECT)), r->Region.Extents};
            if (!NT_SUCCESS(MimeCopyToUser(data, &h, sizeof(h))) ||
                !NT_SUCCESS(MimeCopyToUser((UCHAR *)data + sizeof(h), r->Region.Rects, r->Region.Count * sizeof(RECT))))
                needed = 0;
        } else if (data) {
            needed = 0;
        }
    }
    UserLeave();
    return needed;
}

#define RBRUSH_HT_SIZE 512u
#define RBRUSH_HT_MASK (RBRUSH_HT_SIZE - 1u)
#define RBRUSH_MAX_COUNT 256u

typedef struct RBRUSH_ENTRY {
  BRUSHOBJ *Key;
  HANDLE ScopePid;
  PVOID Ptr;
  ULONG Size;
  BOOLEAN UserAlloc;
  HANDLE OwnerPid;
  HANDLE ColorTransform;
} RBRUSH_ENTRY;

static RBRUSH_ENTRY g_rbrushes[RBRUSH_HT_SIZE];
static ULONG g_rbrush_count;

static BOOLEAN obj_is_kernel_ptr(const void *p)
{
  return (ULONG_PTR)p >= 0xFFFF800000000000ULL;
}

static ULONG rbrush_hash(const BRUSHOBJ *pbo, HANDLE scope_pid)
{
  ULONG_PTR h = (ULONG_PTR)pbo ^ ((ULONG_PTR)scope_pid * 0x9E3779B97F4A7C15ULL);
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDULL;
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53ULL;
  h ^= h >> 33;
  return (ULONG)h;
}

static BOOLEAN obj_copy_in(void *dst, const void *src, SIZE_T sz)
{
  if (!src) {
    return FALSE;
  }

  if (obj_is_kernel_ptr(src)) {
    memcpy(dst, src, sz);
    return TRUE;
  }

  return NT_SUCCESS(MimeCopyFromUser(dst, src, sz));
}

static BOOLEAN obj_copy_out(void *dst, const void *src, SIZE_T sz)
{
  if (!dst) {
    return FALSE;
  }

  if (obj_is_kernel_ptr(dst)) {
    memcpy(dst, src, sz);
    return TRUE;
  }

  return NT_SUCCESS(MimeCopyToUser(dst, src, sz));
}

static void rbrush_release_mem(RBRUSH_ENTRY *e)
{
  if (!e->Ptr) {
    return;
  }

  if (e->UserAlloc) {
    if (e->OwnerPid == PsGetCurrentProcessId()) {
      PVOID base = e->Ptr;
      SIZE_T zero = 0;
      ZwFreeVirtualMemory(NtCurrentProcess(), &base, &zero, MEM_RELEASE);
    }
  }
  else {
    W32Free(e->Ptr);
  }

  e->Ptr = nullptr;
}

static ULONG rbrush_find_slot(BRUSHOBJ *pbo)
{
  if (!pbo || !g_rbrush_count) {
    return RBRUSH_HT_SIZE;
  }

  HANDLE scope = obj_is_kernel_ptr(pbo) ? nullptr : PsGetCurrentProcessId();
  ULONG idx = rbrush_hash(pbo, scope) & RBRUSH_HT_MASK;
  for (ULONG step = 0; step < RBRUSH_HT_SIZE; step++) {
    RBRUSH_ENTRY *e = &g_rbrushes[idx];
    if (!e->Key) {
      return RBRUSH_HT_SIZE;
    }

    if (e->Key == pbo && e->ScopePid == scope) {
      return idx;
    }

    idx = (idx + 1u) & RBRUSH_HT_MASK;
  }

  return RBRUSH_HT_SIZE;
}

static RBRUSH_ENTRY *rbrush_find(BRUSHOBJ *pbo)
{
  ULONG idx = rbrush_find_slot(pbo);
  return idx < RBRUSH_HT_SIZE ? &g_rbrushes[idx] : nullptr;
}

static RBRUSH_ENTRY *rbrush_upsert_slot(BRUSHOBJ *pbo, BOOLEAN *existed)
{
  HANDLE scope = obj_is_kernel_ptr(pbo) ? nullptr : PsGetCurrentProcessId();
  ULONG idx = rbrush_hash(pbo, scope) & RBRUSH_HT_MASK;
  for (ULONG step = 0; step < RBRUSH_HT_SIZE; step++) {
    RBRUSH_ENTRY *e = &g_rbrushes[idx];
    if (!e->Key) {
      if (g_rbrush_count >= RBRUSH_MAX_COUNT) {
        return nullptr;
      }

      *existed = FALSE;
      return e;
    }

    if (e->Key == pbo && e->ScopePid == scope) {
      *existed = TRUE;
      return e;
    }

    idx = (idx + 1u) & RBRUSH_HT_MASK;
  }

  return nullptr;
}

static void rbrush_remove_slot(ULONG pos)
{
  if (pos >= RBRUSH_HT_SIZE || !g_rbrushes[pos].Key) {
    return;
  }

  rbrush_release_mem(&g_rbrushes[pos]);
  g_rbrush_count--;

  ULONG hole = pos;
  ULONG cur = (hole + 1u) & RBRUSH_HT_MASK;
  while (g_rbrushes[cur].Key) {
    ULONG home = rbrush_hash(g_rbrushes[cur].Key, g_rbrushes[cur].ScopePid) &
                 RBRUSH_HT_MASK;
    ULONG dist_cur = (cur - home) & RBRUSH_HT_MASK;
    ULONG dist_hole = (cur - hole) & RBRUSH_HT_MASK;
    if (dist_cur >= dist_hole) {
      g_rbrushes[hole] = g_rbrushes[cur];
      hole = cur;
    }

    cur = (cur + 1u) & RBRUSH_HT_MASK;
  }

  memset(&g_rbrushes[hole], 0, sizeof(g_rbrushes[hole]));
}

static PVOID rbrush_alloc_impl(BRUSHOBJ *pbo, ULONG cj)
{
  if (!pbo || !cj || cj > 64 * 1024 * 1024) {
    return nullptr;
  }

  BRUSHOBJ bo;
  if (!obj_copy_in(&bo, pbo, sizeof(bo))) {
    return nullptr;
  }

  BOOLEAN user_alloc = !obj_is_kernel_ptr(pbo);
  PVOID mem = nullptr;
  if (user_alloc) {
    SIZE_T alloc = cj;
    NTSTATUS st = ZwAllocateVirtualMemory(NtCurrentProcess(), &mem, 0, &alloc,
                                          MEM_RESERVE | MEM_COMMIT,
                                          PAGE_READWRITE);
    if (!NT_SUCCESS(st)) {
      return nullptr;
    }
  }
  else {
    mem = W32Alloc(cj);
    if (!mem) {
      return nullptr;
    }
  }

  UserEnter();
  BOOLEAN existed = FALSE;
  RBRUSH_ENTRY *slot = rbrush_upsert_slot(pbo, &existed);
  if (!slot) {
    UserLeave();
    if (user_alloc) {
      PVOID base = mem;
      SIZE_T zero = 0;
      ZwFreeVirtualMemory(NtCurrentProcess(), &base, &zero, MEM_RELEASE);
    }
    else {
      W32Free(mem);
    }

    return nullptr;
  }

  if (existed) {
    rbrush_release_mem(slot);
  }
  else {
    g_rbrush_count++;
  }

  HANDLE pid = PsGetCurrentProcessId();
  slot->Key = pbo;
  slot->ScopePid = user_alloc ? pid : nullptr;
  slot->Ptr = mem;
  slot->Size = cj;
  slot->UserAlloc = user_alloc;
  slot->OwnerPid = pid;
  slot->ColorTransform = nullptr;
  UserLeave();

  obj_copy_out(&pbo->pvRbrush, &mem, sizeof(mem));
  return mem;
}

static PVOID rbrush_get_impl(BRUSHOBJ *pbo)
{
  if (!pbo) {
    return nullptr;
  }

  if (obj_is_kernel_ptr(pbo) && pbo->pvRbrush) {
    return pbo->pvRbrush;
  }

  UserEnter();
  RBRUSH_ENTRY *e = rbrush_find(pbo);
  PVOID ptr = e ? e->Ptr : nullptr;
  UserLeave();
  if (ptr) {
    return ptr;
  }

  BRUSHOBJ bo;
  if (!obj_copy_in(&bo, pbo, sizeof(bo))) {
    return nullptr;
  }

  return bo.pvRbrush;
}

static ULONG rbrush_color_impl(BRUSHOBJ *pbo)
{
  if (!pbo) {
    return 0xFFFFFFFFu;
  }

  BRUSHOBJ bo;
  if (!obj_copy_in(&bo, pbo, sizeof(bo))) {
    return 0xFFFFFFFFu;
  }

  return bo.iSolidColor;
}

static HANDLE rbrush_color_xform_impl(BRUSHOBJ *pbo)
{
  if (!pbo) {
    return nullptr;
  }

  UserEnter();
  RBRUSH_ENTRY *e = rbrush_find(pbo);
  HANDLE h = e ? e->ColorTransform : nullptr;
  UserLeave();
  return h;
}

PVOID NTAPI BRUSHOBJ_pvAllocRbrush(BRUSHOBJ *pbo, ULONG cj)
{
  return rbrush_alloc_impl(pbo, cj);
}

PVOID NTAPI BRUSHOBJ_pvGetRbrush(BRUSHOBJ *pbo)
{
  return rbrush_get_impl(pbo);
}

ULONG NTAPI BRUSHOBJ_ulGetBrushColor(BRUSHOBJ *pbo)
{
  return rbrush_color_impl(pbo);
}

HANDLE NTAPI BRUSHOBJ_hGetColorTransform(BRUSHOBJ *pbo)
{
  return rbrush_color_xform_impl(pbo);
}

PVOID NTAPI NtGdiBRUSHOBJ_pvAllocRbrush(BRUSHOBJ *pbo, ULONG cj)
{
  return rbrush_alloc_impl(pbo, cj);
}

PVOID NTAPI NtGdiBRUSHOBJ_pvGetRbrush(BRUSHOBJ *pbo)
{
  return rbrush_get_impl(pbo);
}

static void delete_one_rbrush(BRUSHOBJ *pbo)
{
  if (!pbo) {
    return;
  }

  UserEnter();
  ULONG idx = rbrush_find_slot(pbo);
  if (idx < RBRUSH_HT_SIZE) {
    rbrush_remove_slot(idx);
  }

  UserLeave();
  PVOID zero = nullptr;
  obj_copy_out(&pbo->pvRbrush, &zero, sizeof(zero));
}

BOOL NTAPI NtGdiBRUSHOBJ_DeleteRbrush(BRUSHOBJ *pbo, BRUSHOBJ *pboB)
{
  if (!pbo && !pboB) {
    return FALSE;
  }

  delete_one_rbrush(pbo);
  if (pboB && pboB != pbo) {
    delete_one_rbrush(pboB);
  }

  return TRUE;
}

ULONG NTAPI NtGdiBRUSHOBJ_ulGetBrushColor(BRUSHOBJ *pbo)
{
  return rbrush_color_impl(pbo);
}

HANDLE NTAPI NtGdiBRUSHOBJ_hGetColorTransform(BRUSHOBJ *pbo)
{
  return rbrush_color_xform_impl(pbo);
}

BOOL NTAPI NtGdiIcmBrushInfo(HDC hdc, HBRUSH hbrush, BITMAPINFO *user_bmi,
                             PVOID user_bits, ULONG *user_bits_size,
                             ULONG *user_usage, BOOL *user_icm, ULONG cmd)
{
  UserEnter();
  DC *dc = DcLookup(hdc);
  BRUSH *b = (BRUSH *)GdiLookup(hbrush, GDI_TYPE_BRUSH);
  if (!dc || !b) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  SURFACE *pat = b->Pattern;
  if (!pat) {
    UserLeave();
    if (cmd == 1) {
      ULONG zero = 0;
      ULONG usage = DIB_RGB_COLORS;
      BOOL icm = FALSE;
      if (user_bits_size) {
        MimeCopyToUser(user_bits_size, &zero, sizeof(zero));
      }

      if (user_usage) {
        MimeCopyToUser(user_usage, &usage, sizeof(usage));
      }

      if (user_icm) {
        MimeCopyToUser(user_icm, &icm, sizeof(icm));
      }
    }

    return TRUE;
  }

  LONG w = pat->Width;
  LONG h = pat->Height;
  UCHAR bpp = pat->Bpp ? pat->Bpp : 32;
  LONG stride = (LONG)(((ULONG)w * bpp + 31u) >> 5) * 4;
  ULONG needed = (ULONG)((SIZE_T)stride * (SIZE_T)h);

  BITMAPINFOHEADER bih;
  memset(&bih, 0, sizeof(bih));
  bih.biSize = sizeof(bih);
  bih.biWidth = w;
  bih.biHeight = h;
  bih.biPlanes = 1;
  bih.biBitCount = bpp;
  bih.biCompression = BI_RGB;
  bih.biSizeImage = needed;

  if (cmd == 1) {
    ULONG avail = 0;
    if (user_bits_size) {
      MimeCopyFromUser(&avail, user_bits_size, sizeof(avail));
    }

    PUCHAR copy = nullptr;
    if (user_bits && avail >= needed && needed && pat->Bits) {
      copy = W32Alloc(needed);
      if (copy) {
        for (LONG y = 0; y < h; y++) {
          LONG_PTR off = (LONG_PTR)(h - 1 - y) * pat->Stride;
          const UCHAR *src_row = pat->Bits + off;
          memcpy(copy + (SIZE_T)y * (SIZE_T)stride, src_row, (SIZE_T)stride);
        }
      }
    }

    UserLeave();
    if (user_bmi &&
        !NT_SUCCESS(MimeCopyToUser(&user_bmi->bmiHeader, &bih, sizeof(bih)))) {
      W32Free(copy);
      return FALSE;
    }

    if (user_bits_size &&
        !NT_SUCCESS(MimeCopyToUser(user_bits_size, &needed, sizeof(needed)))) {
      W32Free(copy);
      return FALSE;
    }

    ULONG usage = DIB_RGB_COLORS;
    if (user_usage &&
        !NT_SUCCESS(MimeCopyToUser(user_usage, &usage, sizeof(usage)))) {
      W32Free(copy);
      return FALSE;
    }

    BOOL icm = FALSE;
    if (user_icm && !NT_SUCCESS(MimeCopyToUser(user_icm, &icm, sizeof(icm)))) {
      W32Free(copy);
      return FALSE;
    }

    if (copy) {
      BOOL ok = NT_SUCCESS(MimeCopyToUser(user_bits, copy, needed));
      W32Free(copy);
      return ok;
    }

    return TRUE;
  }

  if (cmd == 2) {
    ULONG in_sz = 0;
    if (user_bits_size) {
      MimeCopyFromUser(&in_sz, user_bits_size, sizeof(in_sz));
    }

    if (user_bits && in_sz >= needed && needed && pat->Bits) {
      PUCHAR copy = W32Alloc(needed);
      if (copy) {
        if (NT_SUCCESS(MimeCopyFromUser(copy, user_bits, needed))) {
          for (LONG y = 0; y < h; y++) {
            UCHAR *dst_row = pat->Bits + (LONG_PTR)(h - 1 - y) * pat->Stride;
            memcpy(dst_row, copy + (SIZE_T)y * (SIZE_T)stride, (SIZE_T)stride);
          }
        }

        W32Free(copy);
      }
    }

    UserLeave();
    return TRUE;
  }

  UserLeave();
  return FALSE;
}

BOOL NTAPI NtGdiMakeObjectUnXferable(HANDLE handle)
{
  UserEnter();
  GDI_OBJECT *o = GdiLookup(handle, 0);
  BOOL ok = o != nullptr;
  if (ok) {
    o->Flags |= GDI_FLAG_UNXFERABLE;
  }

  UserLeave();
  return ok;
}

BOOL NTAPI NtGdiMakeObjectXferable(HANDLE handle, DWORD pid)
{
  UserEnter();
  GDI_OBJECT *o = GdiLookup(handle, 0);
  BOOL ok = o && !(o->Flags & (GDI_FLAG_STOCK | GDI_FLAG_SYSTEM));
  if (ok) {
    o->Flags &= (UCHAR)~GDI_FLAG_UNXFERABLE;
    o->OwnerPid = (HANDLE)(ULONG_PTR)pid;
    GdiSharedSet(o);
  }

  UserLeave();
  return ok;
}

HANDLE NTAPI NtGdiCreateServerMetaFile(DWORD type, ULONG data_size,
                                       const BYTE *user_data, DWORD mm,
                                       DWORD x_ext, DWORD y_ext)
{
  if (!data_size || data_size > 64 * 1024 * 1024 || !user_data) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }

  BYTE *copy = W32Alloc(data_size);
  if (!copy) {
    W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return nullptr;
  }

  if (!NT_SUCCESS(MimeCopyFromUser(copy, user_data, data_size))) {
    W32Free(copy);
    W32SetLastError(ERROR_NOACCESS);
    return nullptr;
  }

  GDI_SERVER_METAFILE *mf = W32Alloc(sizeof(*mf));
  if (!mf) {
    W32Free(copy);
    W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return nullptr;
  }

  mf->Type = type;
  mf->Mm = mm;
  mf->XExt = x_ext;
  mf->YExt = y_ext;
  mf->Size = data_size;
  mf->Data = copy;

  UserEnter();
  HANDLE h = GdiCreateHandle(&mf->Header, GDI_TYPE_SERVER_METAFILE);
  UserLeave();
  if (!h) {
    W32Free(copy);
    W32Free(mf);
    return nullptr;
  }

  return h;
}

ULONG NTAPI NtGdiGetServerMetaFileBits(HANDLE hmo, ULONG data_size,
                                       BYTE *user_data, DWORD *user_type,
                                       DWORD *user_mm, DWORD *user_x_ext,
                                       DWORD *user_y_ext)
{
  UserEnter();
  GDI_SERVER_METAFILE *mf =
      (GDI_SERVER_METAFILE *)GdiLookup(hmo, GDI_TYPE_SERVER_METAFILE);
  if (!mf) {
    UserLeave();
    return 0;
  }

  ULONG total = mf->Size;
  DWORD type = mf->Type;
  DWORD mm = mf->Mm;
  DWORD x_ext = mf->XExt;
  DWORD y_ext = mf->YExt;
  ULONG copy_sz = 0;
  BYTE *tmp = nullptr;
  if (user_data && data_size) {
    copy_sz = data_size < total ? data_size : total;
    tmp = W32Alloc(copy_sz);
    if (tmp) {
      memcpy(tmp, mf->Data, copy_sz);
    }
  }

  UserLeave();

  if (!user_data) {
    return total;
  }

  if (!tmp) {
    return 0;
  }

  BOOL ok = NT_SUCCESS(MimeCopyToUser(user_data, tmp, copy_sz));
  W32Free(tmp);
  if (!ok) {
    return 0;
  }

  if (user_type) {
    MimeCopyToUser(user_type, &type, sizeof(type));
  }

  if (user_mm) {
    MimeCopyToUser(user_mm, &mm, sizeof(mm));
  }

  if (user_x_ext) {
    MimeCopyToUser(user_x_ext, &x_ext, sizeof(x_ext));
  }

  if (user_y_ext) {
    MimeCopyToUser(user_y_ext, &y_ext, sizeof(y_ext));
  }

  return copy_sz;
}
