/* text output and measurement services. */
#include "font_private.h"

/* combines surrogate pairs. */
static ULONG next_char(PCWSTR text, ULONG count, ULONG *i)
{
    WCHAR c = text[(*i)++];
    if (c >= 0xD800 && c < 0xDC00 && *i < count && text[*i] >= 0xDC00 && text[*i] < 0xE000)
        return 0x10000 + (((ULONG)c - 0xD800) << 10) + (text[(*i)++] - 0xDC00);
    return c;
}

/*
 * the world transform and the page scale without its flips, so text stays upright in mapping modes where y goes
 * up, like windows.
 */
static void glyph_matrix(DC *dc, XFORM *g)
{
    XFORM page = {1, 0, 0, 1, 0, 0};
    if (dc->State.HasPage) {
        LONG wx = dc->State.WindowExt.cx, wy = dc->State.WindowExt.cy;
        LONG vx = dc->State.ViewportExt.cx, vy = dc->State.ViewportExt.cy;
        page.eM11 = wx ? (float)vx / (float)wx : 1;
        page.eM22 = wy ? (float)vy / (float)wy : 1;
        if (page.eM11 < 0)
            page.eM11 = -page.eM11;
        if (page.eM22 < 0)
            page.eM22 = -page.eM22;
    }
    const XFORM *w = &dc->State.World;
    *g = (XFORM){w->eM11 * page.eM11, w->eM12 * page.eM22, w->eM21 * page.eM11, w->eM22 * page.eM22, 0, 0};
}

/*
 * the pen position after each code unit of a string: the advance and the extra of characters of each character, and for
 * each break character its share of the extra of SetTextJustification. as windows 11 does it: the share keeps its 28.4
 * fraction, the positions round to pixels but the last one is truncated, and the width returned rounds.
 */
static LONG text_positions(DC *dc, FONT_INSTANCE *fi, PCWSTR text, ULONG count, BOOLEAN indices, LONG *pos)
{
    const DC_STATE *st = &dc->State;
    LONG share = st->BreakCount > 0 ? (LONG)((LONG64)st->BreakExtra * 16 / st->BreakCount) : 0;
    ULONG brk = fi->Metrics.tmBreakChar;
    if (indices && share)
        brk = FontGlyphIndex(fi, brk);
    LONG64 at = 0;
    ULONG i = 0;
    while (i < count) {
        ULONG start = i, c = indices ? text[i++] : next_char(text, count, &i);
        const GLYPH *g = indices ? FontGetGlyphIndex(fi, (USHORT)c, GLYPH_ADVANCE)
                                 : FontGetGlyph(fi, c, GLYPH_ADVANCE);
        at += (LONG64)((g ? g->Advance : 0) + st->TextCharExtra) * 16;
        if (c == brk)
            at += share;
        for (ULONG k = start; pos && k < i; k++)
            pos[k] = (LONG)(i == count ? at >> 4 : (at + 8) >> 4);
    }
    return (LONG)((at + 8) >> 4);
}

static LONG round_f(float v)
{
    return (LONG)(v >= 0 ? v + 0.5f : v - 0.5f);
}

/* offsets a surface origin by a text space vector. */
static void text_point(const XFORM *g, LONG ox, LONG oy, LONG dx, LONG dy, LONG *x, LONG *y)
{
    *x = ox + round_f((float)dx * g->eM11 + (float)dy * g->eM21);
    *y = oy + round_f((float)dx * g->eM12 + (float)dy * g->eM22);
}

/* the surface rectangle covering a text space rectangle. */
static RECT transformed_bounds(const XFORM *g, LONG ox, LONG oy, LONG l, LONG t, LONG r, LONG b)
{
    LONG xs[4] = {l, r, l, r}, ys[4] = {t, t, b, b};
    RECT out = {0, 0, 0, 0};
    for (int i = 0; i < 4; i++) {
        text_point(g, ox, oy, xs[i], ys[i], &xs[i], &ys[i]);
        if (!i || xs[i] < out.left)
            out.left = xs[i];
        if (!i || xs[i] > out.right)
            out.right = xs[i];
        if (!i || ys[i] < out.top)
            out.top = ys[i];
        if (!i || ys[i] > out.bottom)
            out.bottom = ys[i];
    }
    return out;
}

/*
 * the font keeps its logical size, the reference point goes through the transform and the glyphs and their offsets
 * through the glyph matrix, so scaled and rotated text look like windows draws them.
 */
static void TextDrawTransformed(DC *dc, FONT_INSTANCE *fi, const REGION *clip, LONG x, LONG y, UINT options,
                                PCWSTR text, ULONG count, const LONG *pos, LONG width)
{
    DC_STATE *st = &dc->State;
    XFORM gm;
    glyph_matrix(dc, &gm);
    LONG ox = x, oy = y;
    DcLogicalToSurface(dc, &ox, &oy);
    x = 0;
    UINT halign = st->TextAlign & (TA_LEFT | TA_RIGHT | TA_CENTER);
    if (halign == TA_RIGHT)
        x -= width;
    else if (halign == TA_CENTER)
        x -= width / 2;
    LONG ascent = fi->Metrics.tmAscent, descent = fi->Metrics.tmDescent, baseline;
    switch (st->TextAlign & (TA_TOP | TA_BOTTOM | TA_BASELINE)) {
    case TA_BASELINE:
        baseline = 0;
        break;
    case TA_BOTTOM:
        baseline = -descent;
        break;
    default:
        baseline = ascent;
        break;
    }
    RECT dirty = transformed_bounds(&gm, ox, oy, x, baseline - ascent, x + width, baseline + descent);
    if (st->BkMode == OPAQUE && !(options & ETO_OPAQUE))
        DrawFillRect(dc->Surface, clip, &dirty, DcColorPixel(dc, st->BkColor));
    ULONG pixel = DcColorPixel(dc, st->TextColor);
    LONG pen = x;
    ULONG i = 0;
    while (i < count) {
        FONT_INSTANCE *owner = fi;
        USHORT glyph = (options & ETO_GLYPH_INDEX) ? text[i++] : FontLinkedGlyph(fi, next_char(text, count, &i), &owner);
        LONG gx, gy;
        text_point(&gm, ox, oy, pen, baseline, &gx, &gy);
        LONG left, top, w, h;
        UCHAR *cov = FontRenderTransformed(owner, glyph, &gm, &left, &top, &w, &h);
        if (cov) {
            DrawCoverage(dc->Surface, clip, gx + left, gy + top, cov, w, h, w, pixel);
            RECT r = {gx + left, gy + top, gx + left + w, gy + top + h};
            RectUnion(&dirty, &dirty, &r);
            W32Free(cov);
        }
        pen = x + pos[i - 1];
    }
    if (fi->Underline) {
        RECT u = transformed_bounds(&gm, ox, oy, x, baseline + fi->UnderlinePos, pen,
                                    baseline + fi->UnderlinePos + fi->UnderlineSize);
        DrawFillRect(dc->Surface, clip, &u, pixel);
    }
    if (fi->StrikeOut) {
        RECT u = transformed_bounds(&gm, ox, oy, x, baseline - fi->StrikeoutPos, pen,
                                    baseline - fi->StrikeoutPos + fi->UnderlineSize);
        DrawFillRect(dc->Surface, clip, &u, pixel);
    }
    if (st->TextAlign & TA_UPDATECP)
        st->CurrentPos.x += width;
    DcAccumulateBounds(dc, &dirty, clip);
    dirty.left -= 2;
    dirty.top -= 2;
    dirty.right += 2;
    dirty.bottom += 2;
    SurfaceMarkDrawn(dc->Surface, &dirty, clip);
}


void TextDraw(DC *dc, LONG x, LONG y, UINT options, const RECT *rect, PCWSTR text, ULONG count, const INT *dx)
{
    FONT_INSTANCE *fi = DcGetFont(dc);
    REGION clip;
    RgnInit(&clip);
    LONG *pos = count ? W32Alloc(count * sizeof(LONG)) : nullptr;
    if (!DcGetClip(dc, &clip) || !fi || (count && !pos)) {
        RgnFree(&clip);
        W32Free(pos);
        return;
    }
    DC_STATE *st = &dc->State;
    /* without a rectangle there is nothing to fill or clip to: the background mode decides. */
    if (!rect)
        options &= ~(UINT)(ETO_OPAQUE | ETO_CLIPPED);
    RECT opaque = {0, 0, 0, 0};
    if (rect) {
        opaque = DcRectToSurface(dc, rect->left, rect->top, rect->right, rect->bottom);
        if (options & ETO_OPAQUE)
            DrawFillRect(dc->Surface, &clip, &opaque, DcColorPixel(dc, st->BkColor));
        if (options & ETO_CLIPPED)
            RgnCombineRect(&clip, &clip, &opaque, RGN_AND);
    }
    if (st->TextAlign & TA_UPDATECP) {
        x = st->CurrentPos.x;
        y = st->CurrentPos.y;
    }
    /* total advance for alignment and the background box. */
    LONG width = 0;
    if (dx) {
        for (ULONG i = 0; i < count; i++)
            pos[i] = width += dx[i];
    } else {
        width = text_positions(dc, fi, text, count, (options & ETO_GLYPH_INDEX) != 0, pos);
    }
    /* a raster font is not transformed, only where it is drawn. */
    if ((st->HasXform || st->HasPage) && !fi->Face->Raster) {
        TextDrawTransformed(dc, fi, &clip, x, y, options, text, count, pos, width);
        RgnFree(&clip);
        W32Free(pos);
        return;
    }
    LONG sx = x, sy = y;
    DcLogicalToSurface(dc, &sx, &sy);
    UINT halign = st->TextAlign & (TA_LEFT | TA_RIGHT | TA_CENTER);
    /* a mirrored dc draws the glyphs as they are, from the mirrored point with the alignment reversed. */
    if (halign == TA_RIGHT)
        sx -= width;
    else if (halign == TA_CENTER)
        sx -= width / 2;
    LONG baseline;
    switch (st->TextAlign & (TA_TOP | TA_BOTTOM | TA_BASELINE)) {
    case TA_BASELINE:
        baseline = sy;
        break;
    case TA_BOTTOM:
        baseline = sy - fi->Metrics.tmDescent;
        break;
    default:
        baseline = sy + fi->Metrics.tmAscent;
        break;
    }
    RECT box = {sx, baseline - fi->Metrics.tmAscent, sx + width, baseline + fi->Metrics.tmDescent};
    if (st->BkMode == OPAQUE && !(options & ETO_OPAQUE))
        DrawFillRect(dc->Surface, &clip, &box, DcColorPixel(dc, st->BkColor));
    ULONG pixel = DcColorPixel(dc, st->TextColor);
    LONG pen = sx;
    ULONG i = 0;
    while (i < count) {
        const GLYPH *g = (options & ETO_GLYPH_INDEX) ? FontGetGlyphIndex(fi, text[i++], GLYPH_PICTURE)
                                                     : FontGetGlyph(fi, next_char(text, count, &i), GLYPH_PICTURE);
        if (g)
            DrawGlyph(dc->Surface, &clip, pen, baseline, g, pixel);
        pen = sx + pos[i - 1];
    }
    if (fi->Underline) {
        RECT u = {sx, baseline + fi->UnderlinePos, pen, baseline + fi->UnderlinePos + fi->UnderlineSize};
        DrawFillRect(dc->Surface, &clip, &u, pixel);
    }
    if (fi->StrikeOut) {
        RECT s = {sx, baseline - fi->StrikeoutPos, pen, baseline - fi->StrikeoutPos + fi->UnderlineSize};
        DrawFillRect(dc->Surface, &clip, &s, pixel);
    }
    if (st->TextAlign & TA_UPDATECP)
        st->CurrentPos.x += width;
    RECT dirty = box;
    if (rect && (options & ETO_OPAQUE))
        RectUnion(&dirty, &dirty, &opaque);
    DcAccumulateBounds(dc, &dirty, &clip);
    /* glyphs can overhang their advance box. */
    LONG slack = fi->EmPixels / 2 + 2;
    dirty.left -= slack;
    dirty.right += slack;
    dirty.top -= 2;
    dirty.bottom += 2;
    SurfaceMarkDrawn(dc->Surface, &dirty, &clip);
    RgnFree(&clip);
    W32Free(pos);
}

/* ------------------------------------------------------------------ services */

/* the limits of win32kfull. */
#define MAX_TEXT_OUT 0xFFFF
#define MAX_TEXT_EXTENT_EX 0x682AAA
#define MAX_TEXT_EXTENT 0x1388000

BOOL NTAPI NtGdiExtTextOutW(HDC hdc, int x, int y, UINT options, const RECT *user_rect, LPCWSTR user_text, int count,
                            const INT *user_dx, DWORD code_page)
{
    if (count < 0 || count > MAX_TEXT_OUT)
        return FALSE;
    /* the rectangle is read only when it fills or clips. */
    RECT rect;
    BOOLEAN has_rect = user_rect && (options & (ETO_OPAQUE | ETO_CLIPPED));
    if (has_rect && !NT_SUCCESS(MimeCopyFromUser(&rect, user_rect, sizeof(rect))))
        return FALSE;
    SIZE_T dx_size = (SIZE_T)count * sizeof(INT) * ((options & ETO_PDY) ? 2 : 1);
    PWSTR text = W32Alloc((SIZE_T)count * sizeof(WCHAR) + 2);
    INT *dx = user_dx ? W32Alloc(dx_size + 4) : nullptr;
    BOOL ok = FALSE;
    if (text && (!user_dx || dx) && NT_SUCCESS(MimeCopyFromUser(text, user_text, (SIZE_T)count * sizeof(WCHAR))) &&
        (!user_dx || NT_SUCCESS(MimeCopyFromUser(dx, user_dx, dx_size)))) {
        if (dx && (options & ETO_PDY)) {
            /* keep only the x advances; vertical offsets are not supported yet. */
            for (int i = 0; i < count; i++)
                dx[i] = dx[2 * i];
        }
        UserEnter();
        DC *dc = DcLookup(hdc);
        if (dc) {
            if (dc->Surface)
                TextDraw(dc, x, y, options, has_rect ? &rect : nullptr, text, (ULONG)count, dx);
            ok = TRUE;
        }
        UserLeave();
    }
    W32Free(text);
    W32Free(dx);
    return ok;
}

/* the extent of a string and the positions after each of its code units, in logical units. */
static BOOL text_extent(HDC hdc, LPCWSTR user_text, ULONG count, BOOLEAN indices, BOOLEAN overhang, LONG *pos,
                        SIZE *size)
{
    PWSTR text = count ? W32Alloc((SIZE_T)count * sizeof(WCHAR)) : nullptr;
    if (count && (!text || !NT_SUCCESS(MimeCopyFromUser(text, user_text, (SIZE_T)count * sizeof(WCHAR))))) {
        W32Free(text);
        return FALSE;
    }
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    *size = (SIZE){0, 0};
    if (fi && count) {
        size->cx = text_positions(dc, fi, text, count, indices, pos);
        size->cy = fi->Metrics.tmHeight;
        if (overhang)
            size->cx += fi->Metrics.tmOverhang;
    }
    UserLeave();
    W32Free(text);
    return fi != nullptr;
}

/* without fit the whole string counts and every position is written, with it only those that fit. */
BOOL NTAPI NtGdiGetTextExtentExW(HDC hdc, LPCWSTR user_text, ULONG count, ULONG max_extent, ULONG *fit, ULONG *user_dx,
                                 LPSIZE size, ULONG flags)
{
    if (count > MAX_TEXT_EXTENT_EX || !size)
        return FALSE;
    LONG *pos = count ? W32Alloc((SIZE_T)count * sizeof(LONG)) : nullptr;
    SIZE sz;
    if ((count && !pos) || !text_extent(hdc, user_text, count, (flags & MIME_GTEE_INDICES) != 0, FALSE, pos, &sz)) {
        W32Free(pos);
        return FALSE;
    }
    ULONG fitted = count;
    if (fit)
        for (fitted = 0; fitted < count && pos[fitted] >= 0 && (ULONG)pos[fitted] <= max_extent; fitted++)
            ;
    BOOL ok = NT_SUCCESS(MimeCopyToUser(size, &sz, sizeof(sz)));
    if (ok && fit)
        ok = NT_SUCCESS(MimeCopyToUser(fit, &fitted, sizeof(fitted)));
    if (ok && user_dx && fitted)
        ok = NT_SUCCESS(MimeCopyToUser(user_dx, pos, fitted * sizeof(ULONG)));
    W32Free(pos);
    return ok;
}

BOOL NTAPI NtGdiGetTextExtent(HDC hdc, LPCWSTR user_text, int count, LPSIZE size, UINT flags)
{
    if (count < 0 || count > MAX_TEXT_EXTENT || !size)
        return FALSE;
    SIZE sz;
    if (!text_extent(hdc, user_text, (ULONG)count, (flags & MIME_GTE_INDICES) != 0, (flags & MIME_GTE_OVERHANG) != 0,
                     nullptr, &sz))
        return FALSE;
    return NT_SUCCESS(MimeCopyToUser(size, &sz, sizeof(sz)));
}

/* gdi32full asks 68 bytes: TEXTMETRICW, then a TMDIFF with the ansi characters TEXTMETRICA takes. */
typedef struct TMW_INTERNAL {
    TEXTMETRICW Metrics;
    ULONG Cjotma;
    UCHAR AnsiChars[4];
} TMW_INTERNAL;

BOOL NTAPI NtGdiGetTextMetricsW(HDC hdc, TEXTMETRICW *metrics, ULONG size)
{
    if (size < sizeof(TMW_INTERNAL))
        return FALSE;
    TMW_INTERNAL tmi = {};
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    if (fi) {
        tmi.Metrics = fi->Metrics;
        memcpy(tmi.AnsiChars, FontAnsiChars(fi), 4);
    }
    UserLeave();
    if (!fi)
        return FALSE;
    return NT_SUCCESS(MimeCopyToUser(metrics, &tmi, sizeof(tmi)));
}

/* the count copied, its terminating nul included, or the count a buffer needs. */
int NTAPI NtGdiGetTextFaceW(HDC hdc, int count, LPWSTR name, BOOL alias)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    WCHAR face[LF_FACESIZE] = {};
    if (fi)
        FontGetFaceName(fi, dc->State.Font->Logical.lfFaceName, face, LF_FACESIZE);
    UserLeave();
    if (!fi)
        return 0;
    int n = (int)wcslen(face) + 1;
    if (!name)
        return n;
    if (count <= 0)
        return 0;
    if (n > count) {
        n = count;
        face[n - 1] = 0;
    }
    if (!NT_SUCCESS(MimeCopyToUser(name, face, (SIZE_T)n * sizeof(WCHAR))))
        return 0;
    return n;
}

/* INT widths with MIME_GCW_INT, else FLOAT ones, both logical; chars may give the characters or glyph indices. */
BOOL NTAPI NtGdiGetCharWidthW(HDC hdc, UINT first, UINT count, PWCHAR user_chars, ULONG flags, PVOID buffer)
{
    if (!count || count > 65536 || !buffer)
        return FALSE;
    INT *widths = W32Alloc((SIZE_T)count * sizeof(INT));
    PWCHAR chars = user_chars ? W32Alloc((SIZE_T)count * sizeof(WCHAR)) : nullptr;
    BOOL ok = FALSE;
    if (widths && (!user_chars || (chars && NT_SUCCESS(MimeCopyFromUser(chars, user_chars, count * sizeof(WCHAR)))))) {
        UserEnter();
        DC *dc = DcLookup(hdc);
        FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
        if (fi) {
            LONG overhang = (flags & MIME_GCW_OVERHANG) ? fi->Metrics.tmOverhang : 0;
            for (UINT i = 0; i < count; i++) {
                ULONG c = chars ? chars[i] : first + i;
                const GLYPH *g = (flags & MIME_GCW_INDICES) ? FontGetGlyphIndex(fi, (USHORT)c, GLYPH_ADVANCE)
                                                            : FontGetGlyph(fi, c, GLYPH_ADVANCE);
                LONG w = (g ? g->Advance : 0) + overhang;
                /*
                 * win32kfull's GrepGetCharWidthW scales the 28.4 advance by 1/16 and then by a device to world
                 * factor that holds another 1/16, so GetCharWidthFloat gives a sixteenth of the width.
                 */
                if (flags & MIME_GCW_INT)
                    widths[i] = w;
                else
                    ((FLOAT *)widths)[i] = (FLOAT)w / 16.0f;
            }
            ok = TRUE;
        }
        UserLeave();
        if (ok)
            ok = NT_SUCCESS(MimeCopyToUser(buffer, widths, count * sizeof(INT)));
    }
    W32Free(widths);
    W32Free(chars);
    return ok;
}

/*
 * ABC with MIME_GCABCW_INT, else ABCFLOAT. the widths come from the rendered glyphs; windows gives the float ones the
 * same whole values for a truetype font, which uniscribe adds up to place glyphs.
 */
BOOL NTAPI NtGdiGetCharABCWidthsW(HDC hdc, UINT first, ULONG count, PWCHAR user_chars, ULONG flags, PVOID buffer)
{
    if (!count || count > 65536 || !buffer)
        return FALSE;
    ABC *abc = W32Alloc((SIZE_T)count * sizeof(ABC));
    PWCHAR chars = user_chars ? W32Alloc((SIZE_T)count * sizeof(WCHAR)) : nullptr;
    BOOL ok = FALSE;
    if (abc && (!user_chars || (chars && NT_SUCCESS(MimeCopyFromUser(chars, user_chars, count * sizeof(WCHAR)))))) {
        UserEnter();
        DC *dc = DcLookup(hdc);
        FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
        if (fi) {
            for (ULONG i = 0; i < count; i++) {
                ULONG c = chars ? chars[i] : first + i;
                USHORT index = (flags & MIME_GCABCW_INDICES) ? (USHORT)c : FontGlyphIndex(fi, c);
                const GLYPH *g = FontGetGlyphIndex(fi, index, GLYPH_BOX);
                LONG a = 0, b = 0, cw = g ? g->Advance : 0;
                if (g && g->Width) {
                    a = g->Left;
                    b = g->Width;
                    cw = g->Advance - g->Left - g->Width;
                }
                if (flags & MIME_GCABCW_INT)
                    abc[i] = (ABC){a, (UINT)b, cw};
                else
                    ((ABCFLOAT *)abc)[i] = (ABCFLOAT){(FLOAT)a, (FLOAT)b, (FLOAT)cw};
            }
            ok = TRUE;
        }
        UserLeave();
        if (ok)
            ok = NT_SUCCESS(MimeCopyToUser(buffer, abc, count * sizeof(ABC)));
    }
    W32Free(abc);
    W32Free(chars);
    return ok;
}

/* ------------------------------------------------------------------ what gdi32full asks before it draws */

/*
 * FONT_REALIZATION_INFO of 16, 24 or 812 bytes. FontHasWesternScript of gdi32full keys its cache on the file id at
 * 12, uniscribe hashes the realization id at 8 with it. 4 is the technology, 3 for truetype outlines and 1 for a
 * raster face; 16 is 1 for every face measured, 20 the linked faces and 22 the simulations: 1 bold, 2 italic.
 */
BOOL NTAPI NtGdiGetRealizationInfo(HDC hdc, PVOID user_info)
{
    ULONG size;
    if (!NT_SUCCESS(MimeCopyFromUser(&size, user_info, sizeof(size))) || (size != 16 && size != 24 && size != 812))
        return FALSE;
    UCHAR *info = W32Alloc(812);
    if (!info)
        return FALSE;
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    if (fi) {
        *(ULONG *)info = size;
        info[4] = fi->Face->Raster ? 1 : 3;
        info[5] = 1;
        *(ULONG *)(info + 8) = fi->Id;
        *(ULONG *)(info + 12) = FontFaceId(fi->Face);
        *(ULONG *)(info + 16) = 1;
        *(USHORT *)(info + 22) = (USHORT)((fi->SimBold ? 1 : 0) | (fi->SimItalic ? 2 : 0));
        /* a raster face stretched, Small Fonts at -60 five times, says by how much. */
        if (fi->Face->Raster && fi->ScaleY > 1)
            *(USHORT *)(info + 20) = (USHORT)fi->ScaleY;
    }
    UserLeave();
    BOOL ok = fi && NT_SUCCESS(MimeCopyToUser(user_info, info, size));
    W32Free(info);
    return ok;
}

/* no font association is set up, as on a western windows; any other answer turns off the width cache of gdi32. */
DWORD NTAPI NtGdiQueryFontAssocInfo(HDC hdc)
{
    return 0;
}

/* faces always link others for the characters they lack, see font.c. */
BOOL NTAPI NtGdiAnyLinkedFonts(void)
{
    return TRUE;
}

BOOL NTAPI NtGdiFontIsLinked(HDC hdc)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    BOOL linked = fi && FontHasSystemLink(fi->Face);
    UserLeave();
    return linked;
}

/*
 * the charset of the font in the high word and its code page in the low one. like windows it also leaves them in the
 * attributes of the dc, where gdi32 looks first.
 */
DWORD NTAPI NtGdiGetCharSet(HDC hdc)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    DWORD value = DEFAULT_CHARSET << 16;
    if (fi) {
        value = (DWORD)fi->CharSet << 16 | FontCharSetCodePage(fi->CharSet);
        dc->AttrCharSet = value;
    }
    UserLeave();
    return value;
}

int NTAPI NtGdiGetTextCharsetInfo(HDC hdc, FONTSIGNATURE *user_signature, DWORD flags)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    int charset = DEFAULT_CHARSET;
    FONTSIGNATURE sig = {};
    if (fi) {
        charset = fi->CharSet;
        sig = fi->Face->Signature;
    }
    UserLeave();
    if (fi && user_signature && !NT_SUCCESS(MimeCopyToUser(user_signature, &sig, sizeof(sig))))
        return DEFAULT_CHARSET;
    return charset;
}

/* the dpi scale of the dc, which gdi32 also reads at 0x88 of its attributes: always 1. */
DWORD NTAPI NtGdiGetDCDpiScaleValue(HDC hdc)
{
    return 1;
}

/* PolyTextOutW: each run is an ExtTextOut, and the first that fails ends it. */
typedef struct POLY_TEXT {
    int X, Y;
    UINT Count;
    LPCWSTR Text;
    UINT Flags;
    RECT Rect;
    INT *Dx;
} POLY_TEXT;

BOOL NTAPI NtGdiPolyTextOutW(HDC hdc, POLY_TEXT *user_runs, UINT count, DWORD code_page)
{
    for (UINT i = 0; i < count; i++) {
        POLY_TEXT run;
        if (!NT_SUCCESS(MimeCopyFromUser(&run, user_runs + i, sizeof(run))))
            return FALSE;
        if (!NtGdiExtTextOutW(hdc, run.X, run.Y, run.Flags, &user_runs[i].Rect, run.Text, (int)run.Count, run.Dx, code_page))
            return FALSE;
    }
    return TRUE;
}

extern BOOL NTAPI EngBitBlt(SURFOBJ *psoTrg, SURFOBJ *psoSrc, SURFOBJ *psoMask,
                            CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclTrg,
                            POINTL *pptlSrc, POINTL *pptlMask, BRUSHOBJ *pbo,
                            POINTL *pptlBrush, ROP4 rop4);
extern PVOID NTAPI EngAllocMem(ULONG fl, ULONG cj, ULONG tag);

#define FO_GRAY16 0x00001000u

typedef struct ENG_GLYPHBITS {
  POINTL ptlOrigin;
  SIZEL sizlBitmap;
  BYTE aj[1];
} ENG_GLYPHBITS;

typedef union ENG_GLYPHDEF {
  ENG_GLYPHBITS *pgb;
  PATHOBJ *ppo;
} ENG_GLYPHDEF;

typedef struct ENG_GLYPHPOS {
  ULONG hg;
  ENG_GLYPHDEF *pgdf;
  POINTL ptl;
} ENG_GLYPHPOS;

typedef struct ENG_WCRUN {
  WCHAR wcLow;
  USHORT cGlyphs;
  ULONG *phg;
} ENG_WCRUN;

typedef struct ENG_FD_GLYPHSET {
  ULONG cjThis;
  FLONG flAccel;
  ULONG cGlyphsSupported;
  ULONG cRuns;
  ENG_WCRUN awcrun[1];
} ENG_FD_GLYPHSET;

static BOOLEAN text_is_kernel_ptr(const void *p)
{
  return (ULONG_PTR)p >= 0xFFFF800000000000ULL;
}

static BOOLEAN text_copy_in(void *dst, const void *src, SIZE_T sz)
{
  if (!src) {
    return FALSE;
  }

  if (text_is_kernel_ptr(src)) {
    memcpy(dst, src, sz);
    return TRUE;
  }

  return NT_SUCCESS(MimeCopyFromUser(dst, src, sz));
}

static void eng_text_put_pixel(SURFOBJ *pso, LONG x, LONG y, ULONG color,
                               UCHAR cov)
{
  if (!pso->pvScan0 || x < 0 || y < 0 ||
      x >= pso->sizlBitmap.cx || y >= pso->sizlBitmap.cy || !cov) {
    return;
  }

  UCHAR *row = (UCHAR *)pso->pvScan0 + (LONG_PTR)y * pso->lDelta;
  if (pso->iBitmapFormat == BMF_32BPP) {
    ULONG *dst = (ULONG *)row + x;
    if (cov >= 255) {
      *dst = 0xFF000000u | (color & 0x00FFFFFFu);
    }
    else {
      ULONG d = *dst;
      ULONG inv = 255 - cov;
      ULONG r = ((((color >> 16) & 0xFFu) * cov) +
                 (((d >> 16) & 0xFFu) * inv) + 127) / 255;
      ULONG g = ((((color >> 8) & 0xFFu) * cov) +
                 (((d >> 8) & 0xFFu) * inv) + 127) / 255;
      ULONG b = (((color & 0xFFu) * cov) + ((d & 0xFFu) * inv) + 127) / 255;
      *dst = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
  }
  else if (pso->iBitmapFormat == BMF_24BPP) {
    UCHAR *p = row + (LONG_PTR)x * 3;
    if (cov >= 255) {
      p[0] = (UCHAR)(color & 0xFFu);
      p[1] = (UCHAR)((color >> 8) & 0xFFu);
      p[2] = (UCHAR)((color >> 16) & 0xFFu);
    }
    else {
      ULONG inv = 255 - cov;
      p[0] = (UCHAR)((((color & 0xFFu) * cov) + (p[0] * inv) + 127) / 255);
      p[1] = (UCHAR)(((((color >> 8) & 0xFFu) * cov) + (p[1] * inv) + 127) /
                     255);
      p[2] = (UCHAR)(((((color >> 16) & 0xFFu) * cov) + (p[2] * inv) + 127) /
                     255);
    }
  }
  else if (pso->iBitmapFormat == BMF_16BPP && cov >= 128) {
    ((USHORT *)row)[x] = (USHORT)color;
  }
  else if (pso->iBitmapFormat == BMF_8BPP && cov >= 128) {
    row[x] = (UCHAR)color;
  }
  else if (pso->iBitmapFormat == BMF_1BPP && cov >= 128) {
    UCHAR mask = (UCHAR)(1u << (7 - (x & 7)));
    if (color & 1u) {
      row[x >> 3] |= mask;
    }
    else {
      row[x >> 3] &= (UCHAR)~mask;
    }
  }
}

static BOOLEAN eng_text_build_clip(CLIPOBJ *pco, const SURFOBJ *pso,
                                   REGION *out)
{
  RgnInit(out);
  RECT full = {0, 0, pso->sizlBitmap.cx, pso->sizlBitmap.cy};
  if (!pco || pco->iDComplexity == DC_TRIVIAL) {
    return RgnSetRect(out, &full);
  }

  if (pco->iDComplexity == DC_RECT) {
    RECT cb = {pco->rclBounds.left, pco->rclBounds.top,
               pco->rclBounds.right, pco->rclBounds.bottom};
    RECT inter;
    if (!RectIntersect(&inter, &full, &cb)) {
      return FALSE;
    }

    return RgnSetRect(out, &inter);
  }

  CLIPOBJ_cEnumStart(pco, FALSE, CT_RECTANGLES, 0, 0);
  struct {
    ULONG c;
    RECTL arcl[64];
  } buf;
  BOOL more;
  do {
    more = CLIPOBJ_bEnum(pco, sizeof(buf), (ULONG *)&buf);
    for (ULONG i = 0; i < buf.c; i++) {
      RECT r = {buf.arcl[i].left, buf.arcl[i].top,
                buf.arcl[i].right, buf.arcl[i].bottom};
      RECT inter;
      if (RectIntersect(&inter, &full, &r)) {
        RgnCombineRect(out, out, &inter, RGN_OR);
      }
    }
  } while (more);

  return !RgnIsEmpty(out);
}

BOOL NTAPI EngTextOut(SURFOBJ *pso, STROBJ *pstro, FONTOBJ *pfo, CLIPOBJ *pco,
                      RECTL *prclExtra, RECTL *prclOpaque, BRUSHOBJ *pboFore,
                      BRUSHOBJ *pboOpaque, POINTL *pptlOrg, MIX mix)
{
  (void)mix;
  if (!pso || !pstro) {
    return FALSE;
  }

  if (prclOpaque && pboOpaque) {
    EngBitBlt(pso, nullptr, nullptr, pco, nullptr, prclOpaque, nullptr,
              nullptr, pboOpaque, pptlOrg, 0x0000F0F0u);
  }

  REGION clip;
  if (!eng_text_build_clip(pco, pso, &clip)) {
    RgnFree(&clip);
    return TRUE;
  }

  ULONG fg = pboFore ? pboFore->iSolidColor : 0;
  BOOLEAN gray = pfo && (pfo->flFontType & FO_GRAY16) != 0;

  if (pstro->pgp && pstro->cGlyphs) {
    const ENG_GLYPHPOS *gps = (const ENG_GLYPHPOS *)pstro->pgp;
    LONG cur_x = gps[0].ptl.x;
    LONG cur_y = gps[0].ptl.y;
    for (ULONG i = 0; i < pstro->cGlyphs; i++) {
      LONG gx = pstro->ulCharInc ? cur_x : gps[i].ptl.x;
      LONG gy = pstro->ulCharInc ? cur_y : gps[i].ptl.y;
      if (pstro->ulCharInc) {
        cur_x += (LONG)pstro->ulCharInc;
      }

      if (!gps[i].pgdf || !gps[i].pgdf->pgb) {
        continue;
      }

      const ENG_GLYPHBITS *gb = gps[i].pgdf->pgb;
      LONG bw = gb->sizlBitmap.cx;
      LONG bh = gb->sizlBitmap.cy;
      if (bw <= 0 || bh <= 0) {
        continue;
      }

      LONG ox = gx + gb->ptlOrigin.x;
      LONG oy = gy + gb->ptlOrigin.y;
      LONG stride = gray ? ((bw + 1) >> 1) : ((bw + 7) >> 3);
      for (LONG y = 0; y < bh; y++) {
        const BYTE *row = gb->aj + (LONG_PTR)y * stride;
        for (LONG x = 0; x < bw; x++) {
          UCHAR cov;
          if (gray) {
            UCHAR nib = (x & 1) ? (row[x >> 1] & 0x0Fu)
                                : ((row[x >> 1] >> 4) & 0x0Fu);
            cov = (UCHAR)(nib * 17u);
          }
          else {
            cov = ((row[x >> 3] >> (7 - (x & 7))) & 1u) ? 255u : 0u;
          }

          if (cov && RgnPtIn(&clip, ox + x, oy + y)) {
            eng_text_put_pixel(pso, ox + x, oy + y, fg, cov);
          }
        }
      }
    }
  }
  else if (pstro->pwszOrg && pstro->cGlyphs) {
    FONT_INSTANCE *fi = FontRealize(&W32SystemFont, 96);
    if (fi) {
      LONG px = pstro->rclBkGround.left;
      LONG base_y = pstro->rclBkGround.top + fi->Metrics.tmAscent;
      for (ULONG i = 0; i < pstro->cGlyphs; i++) {
        const GLYPH *g = FontGetGlyph(fi, pstro->pwszOrg[i], GLYPH_PICTURE);
        if (!g) {
          continue;
        }

        if (g->Coverage && g->Width && g->Height) {
          LONG ox = px + g->Left;
          LONG oy = base_y + g->Top;
          for (USHORT y = 0; y < g->Height; y++) {
            for (USHORT x = 0; x < g->Width; x++) {
              UCHAR c = g->Coverage[(SIZE_T)y * g->Width + x];
              UCHAR cov = g->Gray ? (UCHAR)(c * 17u) : c;
              if (cov && RgnPtIn(&clip, ox + x, oy + y)) {
                eng_text_put_pixel(pso, ox + x, oy + y, fg, cov);
              }
            }
          }
        }

        px += pstro->ulCharInc ? (LONG)pstro->ulCharInc : g->Advance;
      }
    }
  }

  if (prclExtra && pboFore) {
    for (ULONG i = 0; i < 64; i++) {
      RECTL r = prclExtra[i];
      if (!r.left && !r.top && !r.right && !r.bottom) {
        break;
      }

      EngBitBlt(pso, nullptr, nullptr, pco, nullptr, &r, nullptr, nullptr,
                pboFore, pptlOrg, 0x0000F0F0u);
    }
  }

  pso->iUniq++;
  RgnFree(&clip);
  return TRUE;
}

BOOL NTAPI NtGdiEngTextOut(SURFOBJ *pso, STROBJ *pstro, FONTOBJ *pfo,
                           CLIPOBJ *pco, RECTL *prclExtra, RECTL *prclOpaque,
                           BRUSHOBJ *pboFore, BRUSHOBJ *pboOpaque,
                           POINTL *pptlOrg, MIX mix)
{
  if (!text_is_kernel_ptr(pso)) {
    return FALSE;
  }

  STROBJ stro;
  if (!text_copy_in(&stro, pstro, sizeof(stro))) {
    return FALSE;
  }

  FONTOBJ fo;
  FONTOBJ *pfo_k = (pfo && text_copy_in(&fo, pfo, sizeof(fo))) ? &fo : nullptr;
  RECTL opaque;
  RECTL *pop = (prclOpaque && text_copy_in(&opaque, prclOpaque, sizeof(opaque)))
                   ? &opaque
                   : nullptr;
  BRUSHOBJ bf, bo;
  BRUSHOBJ *pbf = (pboFore && text_copy_in(&bf, pboFore, sizeof(bf))) ? &bf
                                                                      : nullptr;
  BRUSHOBJ *pbo = (pboOpaque && text_copy_in(&bo, pboOpaque, sizeof(bo)))
                      ? &bo
                      : nullptr;
  POINTL org;
  POINTL *porg = (pptlOrg && text_copy_in(&org, pptlOrg, sizeof(org)))
                     ? &org
                     : nullptr;
  CLIPOBJ *pc = (pco && text_is_kernel_ptr(pco)) ? pco : nullptr;
  RECTL *pext = (prclExtra && text_is_kernel_ptr(prclExtra)) ? prclExtra
                                                             : nullptr;
  if (!text_is_kernel_ptr(stro.pgp)) {
    stro.pgp = nullptr;
  }

  if (!text_is_kernel_ptr(stro.pwszOrg)) {
    stro.pwszOrg = nullptr;
  }

  UserEnter();
  BOOL ok = EngTextOut(pso, &stro, pfo_k, pc, pext, pop, pbf, pbo, porg, mix);
  UserLeave();
  return ok;
}

PVOID NTAPI NtGdiEngComputeGlyphSet(INT nCodePage, INT nFirstChar, INT cChars)
{
  (void)nCodePage;
  if (nFirstChar < 0 || cChars <= 0 || cChars > 65536) {
    return nullptr;
  }

  ULONG count = (ULONG)cChars;
  ULONG size = (ULONG)sizeof(ENG_FD_GLYPHSET);
  ENG_FD_GLYPHSET *gs = EngAllocMem(FL_ZERO_MEMORY, size,
                                    W32_TAG('G', 'G', 'l', 'y'));
  if (!gs) {
    return nullptr;
  }

  gs->cjThis = size;
  gs->flAccel = 0;
  gs->cGlyphsSupported = count;
  gs->cRuns = 1;
  gs->awcrun[0].wcLow = (WCHAR)nFirstChar;
  gs->awcrun[0].cGlyphs = (USHORT)(count > 0xFFFFu ? 0xFFFFu : count);
  gs->awcrun[0].phg = nullptr;
  return gs;
}

BOOL NTAPI NtGdiSetTextJustification(HDC hdc, int break_extra, int break_count)
{
  UserEnter();
  DC *dc = DcLookup(hdc);
  if (dc) {
    dc->State.BreakCount = break_count;
    dc->State.BreakExtra = break_count ? break_extra : 0;
  }

  UserLeave();
  if (!dc) {
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  return TRUE;
}

DWORD NTAPI NtGdiGetCharacterPlacementW(HDC hdc, LPCWSTR user_str, int count,
                                        int max_extent,
                                        GCP_RESULTSW *user_results, DWORD flags)
{
  if (!user_str || !user_results || count < 0 || count > 65536) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return 0;
  }

  GCP_RESULTSW res;
  if (!NT_SUCCESS(MimeCopyFromUser(&res, user_results, sizeof(res))) ||
      res.lStructSize < sizeof(GCP_RESULTSW)) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return 0;
  }

  ULONG n = (ULONG)count;
  if (res.nGlyphs && res.nGlyphs < n) {
    n = res.nGlyphs;
  }

  PWSTR str = n ? W32Alloc((SIZE_T)n * sizeof(WCHAR)) : nullptr;
  if (n && (!str || !NT_SUCCESS(MimeCopyFromUser(str, user_str,
                                                 (SIZE_T)n * sizeof(WCHAR))))) {
    W32Free(str);
    return 0;
  }

  UINT *order = (n && res.lpOrder) ? W32Alloc((SIZE_T)n * sizeof(UINT))
                                   : nullptr;
  int *dx = (n && res.lpDx) ? W32Alloc((SIZE_T)n * sizeof(int)) : nullptr;
  int *caret = (n && res.lpCaretPos) ? W32Alloc((SIZE_T)n * sizeof(int))
                                     : nullptr;
  CHAR *cls = (n && res.lpClass) ? W32Alloc((SIZE_T)n) : nullptr;
  WCHAR *glyphs = (n && res.lpGlyphs) ? W32Alloc((SIZE_T)n * sizeof(WCHAR))
                                      : nullptr;

  UserEnter();
  DC *dc = DcLookup(hdc);
  FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
  DWORD ret = 0;
  ULONG fit = 0;
  if (fi) {
    LONG total_w = 0;
    LONG extra = dc->State.TextCharExtra;
    for (ULONG i = 0; i < n; i++) {
      USHORT gi = FontGlyphIndex(fi, str[i]);
      LONG adv = FontGlyphAdvance(fi, gi) + extra;
      if ((flags & GCP_MAXEXTENT) && max_extent >= 0 &&
          total_w + adv > max_extent) {
        break;
      }

      if (order) {
        order[i] = i;
      }

      if (dx) {
        dx[i] = (int)adv;
      }

      if (caret) {
        caret[i] = (int)total_w;
      }

      if (cls) {
        cls[i] = 1;
      }

      if (glyphs) {
        glyphs[i] = gi;
      }

      total_w += adv;
      fit++;
    }

    LONG height = fi->Metrics.tmHeight;
    ret = (((DWORD)height & 0xFFFFu) << 16) | ((DWORD)total_w & 0xFFFFu);
  }

  UserLeave();

  if (fi) {
    BOOLEAN ok = TRUE;
    if (fit && res.lpOutString) {
      ok = ok && NT_SUCCESS(MimeCopyToUser(res.lpOutString, str,
                                           (SIZE_T)fit * sizeof(WCHAR)));
    }

    if (fit && order) {
      ok = ok && NT_SUCCESS(MimeCopyToUser(res.lpOrder, order,
                                           (SIZE_T)fit * sizeof(UINT)));
    }

    if (fit && dx) {
      ok = ok && NT_SUCCESS(MimeCopyToUser(res.lpDx, dx,
                                           (SIZE_T)fit * sizeof(int)));
    }

    if (fit && caret) {
      ok = ok && NT_SUCCESS(MimeCopyToUser(res.lpCaretPos, caret,
                                           (SIZE_T)fit * sizeof(int)));
    }

    if (fit && cls) {
      ok = ok && NT_SUCCESS(MimeCopyToUser(res.lpClass, cls, (SIZE_T)fit));
    }

    if (fit && glyphs) {
      ok = ok && NT_SUCCESS(MimeCopyToUser(res.lpGlyphs, glyphs,
                                           (SIZE_T)fit * sizeof(WCHAR)));
    }

    res.nGlyphs = fit;
    res.nMaxFit = (int)fit;
    ok = ok && NT_SUCCESS(MimeCopyToUser(user_results, &res, sizeof(res)));
    if (!ok) {
      ret = 0;
    }
  }
  else {
    W32SetLastError(ERROR_INVALID_HANDLE);
  }

  W32Free(str);
  W32Free(order);
  W32Free(dx);
  W32Free(caret);
  W32Free(cls);
  W32Free(glyphs);
  return ret;
}

typedef struct ENG_POINTQF {
  LARGE_INTEGER x;
  LARGE_INTEGER y;
} ENG_POINTQF;

typedef struct ENG_GLYPHDATA {
  ENG_GLYPHDEF gdf;
  ULONG hg;
  FIX fxD;
  FIX fxA;
  FIX fxAB;
  FIX fxInkTop;
  FIX fxInkBottom;
  RECTL rclInk;
  ENG_POINTQF ptqD;
} ENG_GLYPHDATA;

MIME_STATIC_ASSERT(sizeof(ENG_GLYPHDATA) == 0x40, "ENG_GLYPHDATA size");

typedef struct ENG_FD_GLYPHATTR {
  ULONG cjThis;
  ULONG cGlyphs;
  ULONG iMode;
  BYTE aGlyphAttr[1];
} ENG_FD_GLYPHATTR;

typedef struct ENG_FONTINFO {
  ULONG cjThis;
  FLONG flCaps;
  ULONG cGlyphsSupported;
  ULONG cjMaxGlyph1;
  ULONG cjMaxGlyph4;
  ULONG cjMaxGlyph8;
  ULONG cjMaxGlyph32;
} ENG_FONTINFO;

MIME_STATIC_ASSERT(sizeof(ENG_FONTINFO) == 28, "ENG_FONTINFO size");

typedef struct ENG_IFIMETRICS {
  ULONG cjThis;
  ULONG cjIfiExtra;
  LONG dpwszFamilyName;
  LONG dpwszStyleName;
  LONG dpwszFaceName;
  LONG dpwszUniqueName;
  LONG dpFontSim;
  LONG lEmbedId;
  LONG lItalicAngle;
  LONG lCharBias;
  LONG dpCharSets;
  BYTE jWinCharSet;
  BYTE jWinPitchAndFamily;
  USHORT usWinWeight;
  ULONG flInfo;
  USHORT fsSelection;
  USHORT fsType;
  SHORT fwdUnitsPerEm;
  SHORT fwdLowestPPEm;
  SHORT fwdWinAscender;
  SHORT fwdWinDescender;
  SHORT fwdMacAscender;
  SHORT fwdMacDescender;
  SHORT fwdMacLineGap;
  SHORT fwdTypoAscender;
  SHORT fwdTypoDescender;
  SHORT fwdTypoLineGap;
  SHORT fwdAveCharWidth;
  SHORT fwdMaxCharInc;
  SHORT fwdCapHeight;
  SHORT fwdXHeight;
  SHORT fwdSubscriptXSize;
  SHORT fwdSubscriptYSize;
  SHORT fwdSubscriptXOffset;
  SHORT fwdSubscriptYOffset;
  SHORT fwdSuperscriptXSize;
  SHORT fwdSuperscriptYSize;
  SHORT fwdSuperscriptXOffset;
  SHORT fwdSuperscriptYOffset;
  SHORT fwdUnderscoreSize;
  SHORT fwdUnderscorePosition;
  SHORT fwdStrikeoutSize;
  SHORT fwdStrikeoutPosition;
  BYTE chFirstChar;
  BYTE chLastChar;
  BYTE chDefaultChar;
  BYTE chBreakChar;
  WCHAR wcFirstChar;
  WCHAR wcLastChar;
  WCHAR wcDefaultChar;
  WCHAR wcBreakChar;
  POINTL ptlBaseline;
  POINTL ptlAspect;
  POINTL ptlCaret;
  RECTL rclFontBox;
  BYTE achVendId[4];
  ULONG cKerningPairs;
  ULONG ulPanoseCulture;
  PANOSE panose;
  USHORT Pad;
} ENG_IFIMETRICS;

MIME_STATIC_ASSERT(sizeof(ENG_IFIMETRICS) == 0xB8, "ENG_IFIMETRICS size");

typedef ULONG HGLYPH;
typedef ENG_FONTINFO FONTINFO;
typedef ENG_IFIMETRICS IFIMETRICS;
typedef ENG_FD_GLYPHSET FD_GLYPHSET;
typedef ENG_FD_GLYPHATTR FD_GLYPHATTR;
typedef ENG_GLYPHPOS GLYPHPOS, *PGLYPHPOS;
typedef ENG_POINTQF POINTQF;
typedef XFORM XFORML;
typedef XFORM FLOATOBJ_XFORM;

typedef struct ENG_XFORM {
  XFORMOBJ Xform;
  XFORM Matrix;
  BOOLEAN Active;
} ENG_XFORM;

typedef struct STROBJ_ENUM_STATE {
  STROBJ *Key;
  HANDLE ScopePid;
  ULONG Seq;
  ULONG Index;
  DWORD CodePage;
  FIX BreakExtra;
  FIX CharExtra;
  ENG_GLYPHPOS Batch[64];
} STROBJ_ENUM_STATE;

#define ENG_XFORM_POOL_SIZE 64u
#define ENG_XFORM_HT_SIZE 128u
#define ENG_XFORM_HT_MASK (ENG_XFORM_HT_SIZE - 1u)

#define STROBJ_ENUM_MAX 64u
#define STROBJ_ENUM_HT_SIZE 128u
#define STROBJ_ENUM_HT_MASK (STROBJ_ENUM_HT_SIZE - 1u)

static ENG_XFORM g_eng_xforms[ENG_XFORM_POOL_SIZE];
static ENG_XFORM *g_eng_xform_ht[ENG_XFORM_HT_SIZE];
static ULONG g_eng_xform_next;

static STROBJ_ENUM_STATE *g_strobj_enum_ht[STROBJ_ENUM_HT_SIZE];
static ULONG g_strobj_enum_count;
static ULONG g_strobj_enum_seq;

static ULONG text_hash_ptr(const void *p, HANDLE scope)
{
  ULONG_PTR h = (ULONG_PTR)p ^ ((ULONG_PTR)scope * 0x9E3779B97F4A7C15ULL);
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDULL;
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53ULL;
  h ^= h >> 33;
  return (ULONG)h;
}

static void eng_xform_ht_remove(ENG_XFORM *xf)
{
  ULONG idx = text_hash_ptr(&xf->Xform, nullptr) & ENG_XFORM_HT_MASK;
  for (ULONG step = 0; step < ENG_XFORM_HT_SIZE; step++) {
    ENG_XFORM *cur = g_eng_xform_ht[idx];
    if (!cur) {
      return;
    }

    if (cur == xf) {
      ULONG hole = idx;
      ULONG pos = (hole + 1u) & ENG_XFORM_HT_MASK;
      while (g_eng_xform_ht[pos]) {
        ULONG home = text_hash_ptr(&g_eng_xform_ht[pos]->Xform, nullptr) &
                     ENG_XFORM_HT_MASK;
        ULONG dist_pos = (pos - home) & ENG_XFORM_HT_MASK;
        ULONG dist_hole = (pos - hole) & ENG_XFORM_HT_MASK;
        if (dist_pos >= dist_hole) {
          g_eng_xform_ht[hole] = g_eng_xform_ht[pos];
          hole = pos;
        }

        pos = (pos + 1u) & ENG_XFORM_HT_MASK;
      }

      g_eng_xform_ht[hole] = nullptr;
      return;
    }

    idx = (idx + 1u) & ENG_XFORM_HT_MASK;
  }
}

static void eng_xform_ht_insert(ENG_XFORM *xf)
{
  ULONG idx = text_hash_ptr(&xf->Xform, nullptr) & ENG_XFORM_HT_MASK;
  while (g_eng_xform_ht[idx]) {
    if (g_eng_xform_ht[idx] == xf) {
      return;
    }

    idx = (idx + 1u) & ENG_XFORM_HT_MASK;
  }

  g_eng_xform_ht[idx] = xf;
}

static ENG_XFORM *eng_xform_find(XFORMOBJ *pxo)
{
  if (!pxo) {
    return nullptr;
  }

  ULONG idx = text_hash_ptr(pxo, nullptr) & ENG_XFORM_HT_MASK;
  for (ULONG step = 0; step < ENG_XFORM_HT_SIZE; step++) {
    ENG_XFORM *xf = g_eng_xform_ht[idx];
    if (!xf) {
      return nullptr;
    }

    if (&xf->Xform == pxo && xf->Active) {
      return xf;
    }

    idx = (idx + 1u) & ENG_XFORM_HT_MASK;
  }

  return nullptr;
}

static BOOLEAN text_copy_out(void *dst, const void *src, SIZE_T sz)
{
  if (!dst) {
    return FALSE;
  }

  if (text_is_kernel_ptr(dst)) {
    memcpy(dst, src, sz);
    return TRUE;
  }

  return NT_SUCCESS(MimeCopyToUser(dst, src, sz));
}

static PVOID text_alloc_for_caller(BOOLEAN kernel_caller, const void *data,
                                   SIZE_T size)
{
  if (!size) {
    return nullptr;
  }

  if (kernel_caller) {
    PVOID mem = EngAllocMem(FL_ZERO_MEMORY, (ULONG)size,
                            W32_TAG('G', 'F', 'n', 't'));
    if (mem && data) {
      memcpy(mem, data, size);
    }

    return mem;
  }

  PVOID mem = nullptr;
  SIZE_T alloc = size;
  NTSTATUS st = ZwAllocateVirtualMemory(NtCurrentProcess(), &mem, 0, &alloc,
                                        MEM_RESERVE | MEM_COMMIT,
                                        PAGE_READWRITE);
  if (!NT_SUCCESS(st)) {
    return nullptr;
  }

  if (data && !NT_SUCCESS(MimeCopyToUser(mem, data, size))) {
    SIZE_T zero = 0;
    ZwFreeVirtualMemory(NtCurrentProcess(), &mem, &zero, MEM_RELEASE);
    return nullptr;
  }

  return mem;
}

static FONT_FACE *fontobj_resolve_face(const FONTOBJ *fo)
{
  ULONG total = FontFaceCount();
  if (!total) {
    return nullptr;
  }

  if (fo->iFile) {
    ULONG id = (ULONG)fo->iFile;
    for (ULONG i = 0; i < total; i++) {
      FONT_FACE *f = FontFaceAt(i);
      if (FontFaceId(f) == id && (!fo->iFace || f->FaceIndex == fo->iFace)) {
        return f;
      }
    }
  }

  if (fo->iFace > 0 && fo->iFace <= total) {
    return FontFaceAt(fo->iFace - 1);
  }

  FONT_FACE *def = FontMatchFace(&W32SystemFont);
  return def ? def : FontFaceAt(0);
}

static FONT_INSTANCE *fontobj_resolve_instance(const FONTOBJ *fo)
{
  FONT_FACE *f = fontobj_resolve_face(fo);
  LOGFONTW lf = W32SystemFont;
  if (f) {
    wcscpy(lf.lfFaceName, f->Family);
    lf.lfWeight = f->Weight;
    lf.lfItalic = f->Italic ? 1 : 0;
  }

  if (fo->cxMax > 0 && fo->cxMax <= 512) {
    lf.lfHeight = -(LONG)fo->cxMax;
  }

  UINT dpi = (fo->sizLogResPpi.cy > 0 && fo->sizLogResPpi.cy <= 1200)
                 ? (UINT)fo->sizLogResPpi.cy
                 : 96;
  return FontRealize(&lf, dpi);
}

static ULONG fontobj_glyph_count(FONT_FACE *f)
{
  if (!f) {
    return 0;
  }

  FontLoadFace(f);
  if (f->Ttf.num_glyphs) {
    return f->Ttf.num_glyphs;
  }

  if (f->GlyphsSupported) {
    return f->GlyphsSupported;
  }

  return 256;
}

static ULONG fontobj_get_all_glyph_handles_impl(FONTOBJ *pfo, HGLYPH *out_hg)
{
  FONTOBJ fo;
  if (!text_copy_in(&fo, pfo, sizeof(fo))) {
    return 0;
  }

  UserEnter();
  FONT_FACE *f = fontobj_resolve_face(&fo);
  ULONG count = fontobj_glyph_count(f);
  UserLeave();

  if (!count || !out_hg) {
    return count;
  }

  if (count > 65536) {
    count = 65536;
  }

  ULONG *buf = W32Alloc((SIZE_T)count * sizeof(ULONG));
  if (!buf) {
    return 0;
  }

  for (ULONG i = 0; i < count; i++) {
    buf[i] = i;
  }

  BOOLEAN ok = text_copy_out(out_hg, buf, (SIZE_T)count * sizeof(ULONG));
  W32Free(buf);
  return ok ? count : 0;
}

ULONG NTAPI FONTOBJ_cGetAllGlyphHandles(FONTOBJ *pfo, HGLYPH *phg)
{
  return fontobj_get_all_glyph_handles_impl(pfo, phg);
}

ULONG NTAPI NtGdiFONTOBJ_cGetAllGlyphHandles(FONTOBJ *pfo, ULONG *user_hg)
{
  return fontobj_get_all_glyph_handles_impl(pfo, user_hg);
}

static ULONG fontobj_get_glyphs_impl(FONTOBJ *pfo, ULONG mode, ULONG count,
                                     HGLYPH *in_hg, PVOID *out_gdata)
{
  FONTOBJ fo;
  if (!count || !in_hg || !out_gdata || !text_copy_in(&fo, pfo, sizeof(fo))) {
    return 0;
  }

  ULONG n = count <= 256u ? count : 256u;
  BOOLEAN kcaller = text_is_kernel_ptr(out_gdata);
  BOOLEAN gray = (fo.flFontType & FO_GRAY16) != 0;
  ULONG done = 0;

  for (ULONG i = 0; i < n; i++) {
    ULONG hg = 0;
    if (!text_copy_in(&hg, in_hg + i, sizeof(hg))) {
      break;
    }

    UserEnter();
    FONT_INSTANCE *fi = fontobj_resolve_instance(&fo);
    const GLYPH *g = fi ? FontGetGlyphIndex(fi, (USHORT)hg, GLYPH_PICTURE) : nullptr;
    ENG_GLYPHDATA gd;
    memset(&gd, 0, sizeof(gd));
    gd.hg = hg;
    LONG adv = g ? g->Advance : (fi ? fi->Metrics.tmAveCharWidth : 8);
    gd.fxD = adv << 4;
    gd.ptqD.x.QuadPart = (LONGLONG)adv << 36;
    gd.ptqD.y.QuadPart = 0;

    BYTE *tmp = nullptr;
    SIZE_T gb_sz = 0;
    if (g && g->Width && g->Height && g->Coverage) {
      gd.rclInk.left = g->Left;
      gd.rclInk.top = g->Top;
      gd.rclInk.right = g->Left + g->Width;
      gd.rclInk.bottom = g->Top + g->Height;
      gd.fxA = (FIX)g->Left << 4;
      gd.fxAB = (FIX)(g->Left + g->Width) << 4;
      gd.fxInkTop = (FIX)(-g->Top) << 4;
      gd.fxInkBottom = (FIX)(-(g->Top + g->Height)) << 4;

      if (mode != 0) {
        ULONG stride = gray ? (ULONG)((g->Width + 1u) >> 1)
                            : (ULONG)((g->Width + 7u) >> 3);
        gb_sz = offsetof(ENG_GLYPHBITS, aj) + (SIZE_T)stride * g->Height;
        tmp = W32Alloc(gb_sz);
        if (tmp) {
          ENG_GLYPHBITS *gb = (ENG_GLYPHBITS *)tmp;
          gb->ptlOrigin.x = g->Left;
          gb->ptlOrigin.y = g->Top;
          gb->sizlBitmap.cx = g->Width;
          gb->sizlBitmap.cy = g->Height;
          for (USHORT y = 0; y < g->Height; y++) {
            BYTE *row = gb->aj + (SIZE_T)y * stride;
            for (USHORT x = 0; x < g->Width; x++) {
              UCHAR c = g->Coverage[(SIZE_T)y * g->Width + x];
              UCHAR cov = g->Gray ? (UCHAR)(c * 17u) : c;
              if (gray) {
                UCHAR nib = (UCHAR)(cov >> 4);
                if (x & 1u) {
                  row[x >> 1] |= nib;
                }
                else {
                  row[x >> 1] |= (BYTE)(nib << 4);
                }
              }
              else if (cov >= 128) {
                row[x >> 3] |= (BYTE)(1u << (7 - (x & 7)));
              }
            }
          }
        }
      }
    }

    UserLeave();
    if (tmp) {
      PVOID bits_ptr = text_alloc_for_caller(kcaller, tmp, gb_sz);
      W32Free(tmp);
      gd.gdf.pgb = (ENG_GLYPHBITS *)bits_ptr;
    }

    PVOID gd_ptr = text_alloc_for_caller(kcaller, &gd, sizeof(gd));
    if (!gd_ptr || !text_copy_out(out_gdata + i, &gd_ptr, sizeof(gd_ptr))) {
      break;
    }

    done++;
  }

  return done;
}

ULONG NTAPI FONTOBJ_cGetGlyphs(FONTOBJ *pfo, ULONG iMode, ULONG cGlyph,
                               HGLYPH *phg, PVOID *ppvGlyph)
{
  return fontobj_get_glyphs_impl(pfo, iMode, cGlyph, phg, ppvGlyph);
}

ULONG NTAPI NtGdiFONTOBJ_cGetGlyphs(FONTOBJ *pfo, ULONG mode, ULONG count,
                                    ULONG *user_hg, PVOID *user_gdata)
{
  return fontobj_get_glyphs_impl(pfo, mode, count, user_hg, user_gdata);
}

static FD_GLYPHATTR *fontobj_query_glyph_attrs_impl(FONTOBJ *pfo, ULONG mode)
{
  FONTOBJ fo;
  if (!text_copy_in(&fo, pfo, sizeof(fo))) {
    return nullptr;
  }

  UserEnter();
  FONT_FACE *f = fontobj_resolve_face(&fo);
  ULONG count = fontobj_glyph_count(f);
  UserLeave();
  if (!count) {
    count = 1;
  }

  SIZE_T sz = offsetof(ENG_FD_GLYPHATTR, aGlyphAttr) +
              (SIZE_T)((count + 7u) >> 3);
  BYTE *tmp = W32Alloc(sz);
  if (!tmp) {
    return nullptr;
  }

  ENG_FD_GLYPHATTR *attr = (ENG_FD_GLYPHATTR *)tmp;
  attr->cjThis = (ULONG)sz;
  attr->cGlyphs = count;
  attr->iMode = mode;
  PVOID out = text_alloc_for_caller(text_is_kernel_ptr(pfo), tmp, sz);
  W32Free(tmp);
  return (FD_GLYPHATTR *)out;
}

FD_GLYPHATTR *NTAPI FONTOBJ_pQueryGlyphAttrs(FONTOBJ *pfo, ULONG iMode)
{
  return fontobj_query_glyph_attrs_impl(pfo, iMode);
}

PVOID NTAPI NtGdiFONTOBJ_pQueryGlyphAttrs(FONTOBJ *pfo, ULONG mode)
{
  return fontobj_query_glyph_attrs_impl(pfo, mode);
}

static FD_GLYPHSET *fontobj_pfdg_impl(FONTOBJ *pfo)
{
  FONTOBJ fo;
  if (!text_copy_in(&fo, pfo, sizeof(fo))) {
    return nullptr;
  }

  UserEnter();
  FONT_FACE *f = fontobj_resolve_face(&fo);
  ULONG runs = (f && f->RangeCount && f->Ranges) ? f->RangeCount : 1;
  if (runs > 4096) {
    runs = 4096;
  }

  SIZE_T sz = offsetof(ENG_FD_GLYPHSET, awcrun) +
              (SIZE_T)runs * sizeof(ENG_WCRUN);
  BYTE *tmp = W32Alloc(sz);
  if (tmp) {
    ENG_FD_GLYPHSET *gs = (ENG_FD_GLYPHSET *)tmp;
    gs->cjThis = (ULONG)sz;
    gs->flAccel = 0;
    gs->cRuns = runs;
    if (f && f->RangeCount && f->Ranges) {
      ULONG total_g = 0;
      for (ULONG i = 0; i < runs; i++) {
        gs->awcrun[i].wcLow = f->Ranges[i].wcLow;
        gs->awcrun[i].cGlyphs = f->Ranges[i].cGlyphs;
        gs->awcrun[i].phg = nullptr;
        total_g += f->Ranges[i].cGlyphs;
      }

      gs->cGlyphsSupported = total_g;
    }
    else {
      gs->cGlyphsSupported = 95;
      gs->awcrun[0].wcLow = 32;
      gs->awcrun[0].cGlyphs = 95;
      gs->awcrun[0].phg = nullptr;
    }
  }

  UserLeave();
  if (!tmp) {
    return nullptr;
  }

  PVOID out = text_alloc_for_caller(text_is_kernel_ptr(pfo), tmp, sz);
  W32Free(tmp);
  return (FD_GLYPHSET *)out;
}

FD_GLYPHSET *NTAPI FONTOBJ_pfdg(FONTOBJ *pfo)
{
  return fontobj_pfdg_impl(pfo);
}

PVOID NTAPI NtGdiFONTOBJ_pfdg(FONTOBJ *pfo)
{
  return fontobj_pfdg_impl(pfo);
}

static IFIMETRICS *fontobj_pifi_impl(FONTOBJ *pfo)
{
  FONTOBJ fo;
  if (!text_copy_in(&fo, pfo, sizeof(fo))) {
    return nullptr;
  }

  UserEnter();
  FONT_FACE *f = fontobj_resolve_face(&fo);
  if (!f) {
    UserLeave();
    return nullptr;
  }

  FontLoadFace(f);
  PCWSTR fam = f->Family[0] ? f->Family : L"System";
  PCWSTR sty = f->Style[0] ? f->Style : L"Regular";
  PCWSTR face = f->FullName[0] ? f->FullName : fam;
  SIZE_T fam_sz = (wcslen(fam) + 1) * sizeof(WCHAR);
  SIZE_T sty_sz = (wcslen(sty) + 1) * sizeof(WCHAR);
  SIZE_T face_sz = (wcslen(face) + 1) * sizeof(WCHAR);
  SIZE_T total = sizeof(ENG_IFIMETRICS) + fam_sz + sty_sz + face_sz;
  BYTE *tmp = W32Alloc(total);
  if (tmp) {
    ENG_IFIMETRICS *ifi = (ENG_IFIMETRICS *)tmp;
    ifi->cjThis = (ULONG)total;
    ifi->dpwszFamilyName = (LONG)sizeof(ENG_IFIMETRICS);
    ifi->dpwszStyleName = (LONG)(sizeof(ENG_IFIMETRICS) + fam_sz);
    ifi->dpwszFaceName = (LONG)(sizeof(ENG_IFIMETRICS) + fam_sz + sty_sz);
    ifi->dpwszUniqueName = ifi->dpwszFaceName;
    ifi->jWinCharSet = DEFAULT_CHARSET;
    ifi->jWinPitchAndFamily = f->PitchFamily;
    ifi->usWinWeight = (USHORT)f->Weight;
    ifi->flInfo = 0x00000010u;
    if (f->Fixed) {
      ifi->flInfo |= 0x00000800u;
    }

    ifi->fsSelection = (USHORT)((f->Italic ? 0x01u : 0u) |
                                (f->Weight >= 700 ? 0x20u : 0u));
    ifi->fwdUnitsPerEm = (SHORT)(f->UnitsPerEm ? f->UnitsPerEm : 2048);
    ifi->fwdLowestPPEm = 8;
    ifi->fwdWinAscender = (SHORT)f->WinAscent;
    ifi->fwdWinDescender = (SHORT)f->WinDescent;
    ifi->fwdMacAscender = (SHORT)f->WinAscent;
    ifi->fwdMacDescender = (SHORT)(-f->WinDescent);
    ifi->fwdMacLineGap = (SHORT)f->LineGap;
    ifi->fwdTypoAscender = (SHORT)f->WinAscent;
    ifi->fwdTypoDescender = (SHORT)(-f->WinDescent);
    ifi->fwdTypoLineGap = (SHORT)f->LineGap;
    ifi->fwdAveCharWidth = (SHORT)f->AvgWidth;
    ifi->fwdMaxCharInc = (SHORT)f->MaxAdvance;
    ifi->fwdCapHeight = (SHORT)(f->WinAscent * 7 / 10);
    ifi->fwdXHeight = (SHORT)(f->WinAscent / 2);
    ifi->chFirstChar = f->AnsiChars[0];
    ifi->chLastChar = f->AnsiChars[1];
    ifi->chDefaultChar = f->AnsiChars[2];
    ifi->chBreakChar = f->AnsiChars[3];
    ifi->wcFirstChar = f->FirstChar;
    ifi->wcLastChar = f->LastChar;
    ifi->wcDefaultChar = f->DefaultChar;
    ifi->wcBreakChar = f->BreakChar;
    ifi->ptlBaseline.x = 1;
    ifi->ptlBaseline.y = 0;
    ifi->ptlAspect.x = 1;
    ifi->ptlAspect.y = 1;
    ifi->ptlCaret.x = 0;
    ifi->ptlCaret.y = 1;
    ifi->rclFontBox.left = f->XMin;
    ifi->rclFontBox.top = f->WinAscent;
    ifi->rclFontBox.right = f->XMax;
    ifi->rclFontBox.bottom = -f->WinDescent;
    memcpy(tmp + ifi->dpwszFamilyName, fam, fam_sz);
    memcpy(tmp + ifi->dpwszStyleName, sty, sty_sz);
    memcpy(tmp + ifi->dpwszFaceName, face, face_sz);
  }

  UserLeave();
  if (!tmp) {
    return nullptr;
  }

  PVOID out = text_alloc_for_caller(text_is_kernel_ptr(pfo), tmp, total);
  W32Free(tmp);
  return (IFIMETRICS *)out;
}

IFIMETRICS *NTAPI FONTOBJ_pifi(FONTOBJ *pfo)
{
  return fontobj_pifi_impl(pfo);
}

PVOID NTAPI NtGdiFONTOBJ_pifi(FONTOBJ *pfo)
{
  return fontobj_pifi_impl(pfo);
}

static PVOID fontobj_truetype_file_impl(FONTOBJ *pfo, ULONG *out_size)
{
  FONTOBJ fo;
  if (!text_copy_in(&fo, pfo, sizeof(fo))) {
    return nullptr;
  }

  BOOLEAN kcaller = text_is_kernel_ptr(pfo);
  UserEnter();
  FONT_FACE *f = fontobj_resolve_face(&fo);
  if (!f || !FontLoadFace(f) || !f->File || !f->File->Data || !f->File->Size) {
    UserLeave();
    return nullptr;
  }

  ULONG sz = (ULONG)f->File->Size;
  if (kcaller) {
    PVOID ptr = f->File->Data;
    UserLeave();
    if (out_size) {
      text_copy_out(out_size, &sz, sizeof(sz));
    }

    return ptr;
  }

  BYTE *copy = W32Alloc(sz);
  if (copy) {
    memcpy(copy, f->File->Data, sz);
  }

  UserLeave();
  if (!copy) {
    return nullptr;
  }

  PVOID out = text_alloc_for_caller(FALSE, copy, sz);
  W32Free(copy);
  if (!out) {
    return nullptr;
  }

  if (out_size && !text_copy_out(out_size, &sz, sizeof(sz))) {
    return nullptr;
  }

  return out;
}

PVOID NTAPI FONTOBJ_pvTrueTypeFontFile(FONTOBJ *pfo, ULONG *pcjFile)
{
  return fontobj_truetype_file_impl(pfo, pcjFile);
}

PVOID NTAPI NtGdiFONTOBJ_pvTrueTypeFontFile(FONTOBJ *pfo, ULONG *user_size)
{
  return fontobj_truetype_file_impl(pfo, user_size);
}

PBYTE NTAPI FONTOBJ_pjOpenTypeTablePointer(FONTOBJ *pfo, ULONG ulTag,
                                           ULONG *pcjTable)
{
  if (pcjTable) {
    *pcjTable = 0;
  }

  FONTOBJ fo;
  if (!text_copy_in(&fo, pfo, sizeof(fo))) {
    return nullptr;
  }

  UserEnter();
  FONT_FACE *f = fontobj_resolve_face(&fo);
  PBYTE out_ptr = nullptr;
  ULONG out_len = 0;
  if (f && !f->Raster && FontLoadFace(f) && f->File && f->File->Data &&
      f->File->Size >= 12u) {
    SIZE_T fsize = f->File->Size;
    ULONG dir_off = f->DirOffset;
    if (dir_off < fsize && fsize - dir_off >= 12u) {
      if (ulTag == 0) {
        out_ptr = f->File->Data + dir_off;
        out_len = (ULONG)(fsize - dir_off);
      }
      else {
        const BYTE *base = f->File->Data + dir_off;
        ULONG num_tables = ((ULONG)base[4] << 8) | (ULONG)base[5];
        if ((SIZE_T)num_tables * 16u <= fsize - dir_off - 12u) {
          const BYTE *be_rec = nullptr;
          const BYTE *match = nullptr;
          for (ULONG i = 0; i < num_tables; i++) {
            const BYTE *rec = base + 12u + (SIZE_T)i * 16u;
            ULONG tag_le = (ULONG)rec[0] | ((ULONG)rec[1] << 8) |
                           ((ULONG)rec[2] << 16) | ((ULONG)rec[3] << 24);
            if (tag_le == ulTag) {
              match = rec;
              break;
            }

            ULONG tag_be = ((ULONG)rec[0] << 24) | ((ULONG)rec[1] << 16) |
                           ((ULONG)rec[2] << 8) | (ULONG)rec[3];
            if (!be_rec && tag_be == ulTag) {
              be_rec = rec;
            }
          }

          if (!match) {
            match = be_rec;
          }

          if (match) {
            ULONG off = ((ULONG)match[8] << 24) | ((ULONG)match[9] << 16) |
                        ((ULONG)match[10] << 8) | (ULONG)match[11];
            ULONG len = ((ULONG)match[12] << 24) | ((ULONG)match[13] << 16) |
                        ((ULONG)match[14] << 8) | (ULONG)match[15];
            if (off <= fsize && len <= fsize - off) {
              out_ptr = f->File->Data + off;
              out_len = len;
            }
          }
        }
      }
    }
  }

  UserLeave();
  if (pcjTable && out_ptr) {
    *pcjTable = out_len;
  }

  return out_ptr;
}

LPWSTR NTAPI FONTOBJ_pwszFontFilePaths(FONTOBJ *pfo, ULONG *pcwc)
{
  if (pcwc) {
    *pcwc = 0;
  }

  FONTOBJ fo;
  if (!text_copy_in(&fo, pfo, sizeof(fo))) {
    return nullptr;
  }

  UserEnter();
  FONT_FACE *f = fontobj_resolve_face(&fo);
  LPWSTR out = nullptr;
  ULONG chars = 0;
  if (f && f->File && !f->File->Memory && f->File->Path[0]) {
    out = f->File->Path;
    chars = (ULONG)wcslen(out) + 1u;
  }

  UserLeave();
  if (pcwc && out) {
    *pcwc = chars;
  }

  return out;
}

static XFORMOBJ *fontobj_get_xform_impl(FONTOBJ *pfo)
{
  FONTOBJ fo;
  if (!text_copy_in(&fo, pfo, sizeof(fo))) {
    return nullptr;
  }

  UserEnter();
  FONT_INSTANCE *fi = fontobj_resolve_instance(&fo);
  ULONG idx = g_eng_xform_next++ & (ENG_XFORM_POOL_SIZE - 1u);
  ENG_XFORM *xf = &g_eng_xforms[idx];
  if (xf->Active) {
    eng_xform_ht_remove(xf);
  }

  memset(xf, 0, sizeof(*xf));
  xf->Active = TRUE;
  xf->Matrix.eM11 = (fi && fi->ScaleX > 0.0f) ? fi->ScaleX : 1.0f;
  xf->Matrix.eM12 = 0.0f;
  xf->Matrix.eM21 = 0.0f;
  xf->Matrix.eM22 = (fi && fi->ScaleY > 0.0f) ? fi->ScaleY : 1.0f;
  xf->Matrix.eDx = 0.0f;
  xf->Matrix.eDy = 0.0f;
  eng_xform_ht_insert(xf);
  UserLeave();
  return &xf->Xform;
}

XFORMOBJ *NTAPI FONTOBJ_pxoGetXform(FONTOBJ *pfo)
{
  return fontobj_get_xform_impl(pfo);
}

XFORMOBJ *NTAPI NtGdiFONTOBJ_pxoGetXform(FONTOBJ *pfo)
{
  return fontobj_get_xform_impl(pfo);
}

static BOOL fontobj_get_info_impl(FONTOBJ *pfo, ULONG cj_size, PVOID out_fi)
{
  FONTOBJ fo;
  if (!cj_size || !out_fi || !text_copy_in(&fo, pfo, sizeof(fo))) {
    return FALSE;
  }

  UserEnter();
  FONT_FACE *f = fontobj_resolve_face(&fo);
  FONT_INSTANCE *fi = fontobj_resolve_instance(&fo);
  ULONG glyphs = fontobj_glyph_count(f);
  LONG h = fi ? fi->Metrics.tmHeight : 16;
  LONG w = fi ? fi->Metrics.tmMaxCharWidth : 16;
  if (h <= 0) {
    h = 16;
  }

  if (w <= 0) {
    w = 16;
  }

  ENG_FONTINFO info;
  info.cjThis = sizeof(info);
  info.flCaps = (f && f->Postscript) ? 0x00000001u : 0u;
  info.cGlyphsSupported = glyphs;
  info.cjMaxGlyph1 = (ULONG)(((w + 7) >> 3) * h + 32);
  info.cjMaxGlyph4 = (ULONG)(((w + 1) >> 1) * h + 32);
  info.cjMaxGlyph8 = (ULONG)(w * h + 32);
  info.cjMaxGlyph32 = (ULONG)(w * 4 * h + 32);
  UserLeave();

  ULONG copy_sz = cj_size < sizeof(info) ? cj_size : (ULONG)sizeof(info);
  return text_copy_out(out_fi, &info, copy_sz) ? TRUE : FALSE;
}

VOID NTAPI FONTOBJ_vGetInfo(FONTOBJ *pfo, ULONG cjSize, FONTINFO *pfi)
{
  fontobj_get_info_impl(pfo, cjSize, pfi);
}

BOOL NTAPI NtGdiFONTOBJ_vGetInfo(FONTOBJ *pfo, ULONG cj_size, PVOID user_fi)
{
  return fontobj_get_info_impl(pfo, cj_size, user_fi);
}

static void strobj_ht_remove_at(ULONG pos)
{
  if (pos >= STROBJ_ENUM_HT_SIZE || !g_strobj_enum_ht[pos]) {
    return;
  }

  g_strobj_enum_count--;
  ULONG hole = pos;
  ULONG cur = (hole + 1u) & STROBJ_ENUM_HT_MASK;
  while (g_strobj_enum_ht[cur]) {
    STROBJ_ENUM_STATE *e = g_strobj_enum_ht[cur];
    ULONG home = text_hash_ptr(e->Key, e->ScopePid) & STROBJ_ENUM_HT_MASK;
    ULONG dist_cur = (cur - home) & STROBJ_ENUM_HT_MASK;
    ULONG dist_hole = (cur - hole) & STROBJ_ENUM_HT_MASK;
    if (dist_cur >= dist_hole) {
      g_strobj_enum_ht[hole] = e;
      hole = cur;
    }

    cur = (cur + 1u) & STROBJ_ENUM_HT_MASK;
  }

  g_strobj_enum_ht[hole] = nullptr;
}

static STROBJ_ENUM_STATE *strobj_state_get(STROBJ *pstro, BOOLEAN create)
{
  if (!pstro) {
    return nullptr;
  }

  HANDLE scope = text_is_kernel_ptr(pstro) ? nullptr : PsGetCurrentProcessId();
  ULONG idx = text_hash_ptr(pstro, scope) & STROBJ_ENUM_HT_MASK;
  for (ULONG step = 0; step < STROBJ_ENUM_HT_SIZE; step++) {
    STROBJ_ENUM_STATE *e = g_strobj_enum_ht[idx];
    if (!e) {
      break;
    }

    if (e->Key == pstro && e->ScopePid == scope) {
      e->Seq = ++g_strobj_enum_seq;
      return e;
    }

    idx = (idx + 1u) & STROBJ_ENUM_HT_MASK;
  }

  if (!create) {
    return nullptr;
  }

  STROBJ_ENUM_STATE *st = nullptr;
  if (g_strobj_enum_count >= STROBJ_ENUM_MAX) {
    ULONG oldest_slot = STROBJ_ENUM_HT_SIZE;
    ULONG oldest_seq = 0xFFFFFFFFu;
    for (ULONG i = 0; i < STROBJ_ENUM_HT_SIZE; i++) {
      if (g_strobj_enum_ht[i] && g_strobj_enum_ht[i]->Seq <= oldest_seq) {
        oldest_seq = g_strobj_enum_ht[i]->Seq;
        oldest_slot = i;
      }
    }

    if (oldest_slot < STROBJ_ENUM_HT_SIZE) {
      st = g_strobj_enum_ht[oldest_slot];
      strobj_ht_remove_at(oldest_slot);
      memset(st, 0, sizeof(*st));
    }
  }
  else {
    st = W32Alloc(sizeof(STROBJ_ENUM_STATE));
  }

  if (!st) {
    return nullptr;
  }

  st->Key = pstro;
  st->ScopePid = scope;
  st->Seq = ++g_strobj_enum_seq;
  st->CodePage = 1252;

  ULONG ins = text_hash_ptr(pstro, scope) & STROBJ_ENUM_HT_MASK;
  while (g_strobj_enum_ht[ins]) {
    ins = (ins + 1u) & STROBJ_ENUM_HT_MASK;
  }

  g_strobj_enum_ht[ins] = st;
  g_strobj_enum_count++;
  return st;
}

static BOOL strobj_enum_start_impl(STROBJ *pstro)
{
  if (!pstro) {
    return FALSE;
  }

  UserEnter();
  STROBJ_ENUM_STATE *st = strobj_state_get(pstro, TRUE);
  if (st) {
    st->Index = 0;
  }

  UserLeave();
  return TRUE;
}

VOID NTAPI STROBJ_vEnumStart(STROBJ *pstro)
{
  strobj_enum_start_impl(pstro);
}

BOOL NTAPI NtGdiSTROBJ_vEnumStart(STROBJ *pstro)
{
  return strobj_enum_start_impl(pstro);
}

static BOOL strobj_enum_impl(STROBJ *pstro, ULONG *user_count, PVOID *user_pgp,
                             BOOLEAN positions_only)
{
  (void)positions_only;
  STROBJ stro;
  if (!user_count || !user_pgp || !text_copy_in(&stro, pstro, sizeof(stro))) {
    return (BOOL)0xFFFFFFFFu;
  }

  UserEnter();
  STROBJ_ENUM_STATE *st = strobj_state_get(pstro, TRUE);
  ULONG cur = st ? st->Index : 0;
  if (cur >= stro.cGlyphs) {
    UserLeave();
    ULONG zero = 0;
    PVOID nullp = nullptr;
    text_copy_out(user_count, &zero, sizeof(zero));
    text_copy_out(user_pgp, &nullp, sizeof(nullp));
    return FALSE;
  }

  if (stro.pgp) {
    ULONG rem = stro.cGlyphs - cur;
    PVOID ptr = (ENG_GLYPHPOS *)stro.pgp + cur;
    if (st) {
      st->Index = stro.cGlyphs;
    }

    UserLeave();
    if (!text_copy_out(user_count, &rem, sizeof(rem)) ||
        !text_copy_out(user_pgp, &ptr, sizeof(ptr))) {
      return (BOOL)0xFFFFFFFFu;
    }

    return FALSE;
  }

  ULONG batch_n = stro.cGlyphs - cur;
  if (batch_n > 64) {
    batch_n = 64;
  }

  WCHAR chars[64];
  memset(chars, 0, sizeof(chars));
  if (stro.pwszOrg) {
    text_copy_in(chars, stro.pwszOrg + cur, (SIZE_T)batch_n * sizeof(WCHAR));
  }

  FONT_INSTANCE *fi = FontRealize(&W32SystemFont, 96);
  LONG px = stro.rclBkGround.left;
  LONG py = stro.rclBkGround.top + (fi ? fi->Metrics.tmAscent : 12);
  ENG_GLYPHPOS local[64];
  for (ULONG i = 0; i < batch_n; i++) {
    USHORT gi = fi ? FontGlyphIndex(fi, chars[i]) : (USHORT)chars[i];
    LONG adv = stro.ulCharInc ? (LONG)stro.ulCharInc
                              : (fi ? FontGlyphAdvance(fi, gi) : 8);
    local[i].hg = gi;
    local[i].pgdf = nullptr;
    local[i].ptl.x = px;
    local[i].ptl.y = py;
    px += adv;
  }

  if (st) {
    memcpy(st->Batch, local, (SIZE_T)batch_n * sizeof(ENG_GLYPHPOS));
    st->Index = cur + batch_n;
  }

  BOOLEAN more = (cur + batch_n) < stro.cGlyphs;
  PVOID out_ptr = nullptr;
  BOOLEAN kcaller = text_is_kernel_ptr(user_pgp);
  if (kcaller && st) {
    out_ptr = st->Batch;
  }

  UserLeave();
  if (!kcaller) {
    out_ptr = text_alloc_for_caller(FALSE, local,
                                    (SIZE_T)batch_n * sizeof(ENG_GLYPHPOS));
    if (!out_ptr) {
      return (BOOL)0xFFFFFFFFu;
    }
  }

  if (!text_copy_out(user_count, &batch_n, sizeof(batch_n)) ||
      !text_copy_out(user_pgp, &out_ptr, sizeof(out_ptr))) {
    return (BOOL)0xFFFFFFFFu;
  }

  return more ? TRUE : FALSE;
}

BOOL NTAPI STROBJ_bEnum(STROBJ *pstro, ULONG *pc, PGLYPHPOS *ppgpos)
{
  return strobj_enum_impl(pstro, pc, (PVOID *)ppgpos, FALSE);
}

BOOL NTAPI STROBJ_bEnumPositionsOnly(STROBJ *pstro, ULONG *pc,
                                     PGLYPHPOS *ppgpos)
{
  return strobj_enum_impl(pstro, pc, (PVOID *)ppgpos, TRUE);
}

BOOL NTAPI NtGdiSTROBJ_bEnum(STROBJ *pstro, ULONG *user_count, PVOID *user_pgp)
{
  return strobj_enum_impl(pstro, user_count, user_pgp, FALSE);
}

BOOL NTAPI NtGdiSTROBJ_bEnumPositionsOnly(STROBJ *pstro, ULONG *user_count,
                                          PVOID *user_pgp)
{
  return strobj_enum_impl(pstro, user_count, user_pgp, TRUE);
}

static BOOL strobj_get_advance_widths_impl(STROBJ *pstro, ULONG first,
                                           ULONG count, PVOID out_widths)
{
  STROBJ stro;
  if (!count || count > 65536 || !out_widths ||
      !text_copy_in(&stro, pstro, sizeof(stro))) {
    return FALSE;
  }

  if (first >= stro.cGlyphs || count > stro.cGlyphs - first) {
    return FALSE;
  }

  ENG_POINTQF *out = W32Alloc((SIZE_T)count * sizeof(ENG_POINTQF));
  if (!out) {
    return FALSE;
  }

  WCHAR *chars = nullptr;
  if (stro.pwszOrg) {
    chars = W32Alloc((SIZE_T)count * sizeof(WCHAR));
    if (chars &&
        !text_copy_in(chars, stro.pwszOrg + first,
                      (SIZE_T)count * sizeof(WCHAR))) {
      W32Free(chars);
      chars = nullptr;
    }
  }

  UserEnter();
  FONT_INSTANCE *fi = FontRealize(&W32SystemFont, 96);
  for (ULONG i = 0; i < count; i++) {
    LONG adv;
    if (stro.ulCharInc) {
      adv = (LONG)stro.ulCharInc;
    }
    else if (chars && fi) {
      USHORT gi = FontGlyphIndex(fi, chars[i]);
      adv = FontGlyphAdvance(fi, gi);
    }
    else {
      adv = fi ? fi->Metrics.tmAveCharWidth : 8;
    }

    out[i].x.QuadPart = (LONGLONG)adv << 36;
    out[i].y.QuadPart = 0;
  }

  UserLeave();
  W32Free(chars);
  BOOLEAN ok = text_copy_out(out_widths, out,
                             (SIZE_T)count * sizeof(ENG_POINTQF));
  W32Free(out);
  return ok ? TRUE : FALSE;
}

BOOL NTAPI STROBJ_bGetAdvanceWidths(STROBJ *pstro, ULONG iFirst, ULONG c,
                                    POINTQF *pptqD)
{
  return strobj_get_advance_widths_impl(pstro, iFirst, c, pptqD);
}

BOOL NTAPI NtGdiSTROBJ_bGetAdvanceWidths(STROBJ *pstro, ULONG first,
                                         ULONG count, PVOID user_widths)
{
  return strobj_get_advance_widths_impl(pstro, first, count, user_widths);
}

DWORD NTAPI STROBJ_dwGetCodePage(STROBJ *pstro)
{
  if (!pstro) {
    return 1252;
  }

  UserEnter();
  STROBJ_ENUM_STATE *st = strobj_state_get(pstro, FALSE);
  DWORD cp = st ? st->CodePage : 1252;
  UserLeave();
  return cp;
}

DWORD NTAPI NtGdiSTROBJ_dwGetCodePage(STROBJ *pstro)
{
  return STROBJ_dwGetCodePage(pstro);
}

FIX NTAPI STROBJ_fxBreakExtra(STROBJ *pstro)
{
  if (!pstro) {
    return 0;
  }

  UserEnter();
  STROBJ_ENUM_STATE *st = strobj_state_get(pstro, FALSE);
  FIX extra = st ? st->BreakExtra : 0;
  UserLeave();
  return extra;
}

FIX NTAPI STROBJ_fxCharacterExtra(STROBJ *pstro)
{
  if (!pstro) {
    return 0;
  }

  UserEnter();
  STROBJ_ENUM_STATE *st = strobj_state_get(pstro, FALSE);
  FIX extra = st ? st->CharExtra : 0;
  UserLeave();
  return extra;
}

static void xform_get_matrix(XFORMOBJ *pxo, XFORM *out)
{
  UserEnter();
  ENG_XFORM *xf = eng_xform_find(pxo);
  if (xf) {
    *out = xf->Matrix;
  }
  else {
    out->eM11 = 1.0f;
    out->eM12 = 0.0f;
    out->eM21 = 0.0f;
    out->eM22 = 1.0f;
    out->eDx = 0.0f;
    out->eDy = 0.0f;
  }

  UserLeave();
}

static LONG xform_round(double v)
{
  return v >= 0.0 ? (LONG)(v + 0.5) : (LONG)(v - 0.5);
}

static ULONG xformobj_get_xform_impl(XFORMOBJ *pxo, XFORM *out_xform)
{
  if (!pxo) {
    return 0xFFFFFFFFu;
  }

  XFORM m;
  xform_get_matrix(pxo, &m);
  if (out_xform && !text_copy_out(out_xform, &m, sizeof(m))) {
    return 0xFFFFFFFFu;
  }

  if (m.eM12 != 0.0f || m.eM21 != 0.0f) {
    return 3;
  }

  if (m.eM11 != 1.0f || m.eM22 != 1.0f) {
    return 2;
  }

  if (m.eDx != 0.0f || m.eDy != 0.0f) {
    return 1;
  }

  return 0;
}

ULONG NTAPI XFORMOBJ_iGetXform(XFORMOBJ *pxo, XFORML *pxform)
{
  return xformobj_get_xform_impl(pxo, pxform);
}

ULONG NTAPI XFORMOBJ_iGetFloatObjXform(XFORMOBJ *pxo, FLOATOBJ_XFORM *pxfo)
{
  return xformobj_get_xform_impl(pxo, pxfo);
}

ULONG NTAPI NtGdiXFORMOBJ_iGetXform(XFORMOBJ *pxo, XFORM *user_xform)
{
  return xformobj_get_xform_impl(pxo, user_xform);
}

static BOOL xformobj_apply_xform_impl(XFORMOBJ *pxo, ULONG mode, ULONG count,
                                      PVOID in_buf, PVOID out_buf)
{
  if (!pxo || !count || count > 65536 || !in_buf || !out_buf || mode > 3) {
    return FALSE;
  }

  XFORM m;
  xform_get_matrix(pxo, &m);
  double m11 = m.eM11;
  double m12 = m.eM12;
  double m21 = m.eM21;
  double m22 = m.eM22;
  double dx = m.eDx;
  double dy = m.eDy;
  if (mode == 1 || mode == 3) {
    double det = m11 * m22 - m12 * m21;
    if (det > -1e-12 && det < 1e-12) {
      return FALSE;
    }

    double inv_det = 1.0 / det;
    double im11 = m22 * inv_det;
    double im12 = -m12 * inv_det;
    double im21 = -m21 * inv_det;
    double im22 = m11 * inv_det;
    double idx = -(dx * im11 + dy * im21);
    double idy = -(dx * im12 + dy * im22);
    m11 = im11;
    m12 = im12;
    m21 = im21;
    m22 = im22;
    dx = idx;
    dy = idy;
  }

  SIZE_T bytes = (SIZE_T)count * sizeof(POINTL);
  POINTL *in_pts = W32Alloc(bytes);
  POINTL *out_pts = W32Alloc(bytes);
  if (!in_pts || !out_pts) {
    W32Free(in_pts);
    W32Free(out_pts);
    return FALSE;
  }

  if (!text_copy_in(in_pts, in_buf, bytes)) {
    W32Free(in_pts);
    W32Free(out_pts);
    return FALSE;
  }

  for (ULONG i = 0; i < count; i++) {
    double sx = mode == 3 ? ((double)in_pts[i].x / 16.0) : (double)in_pts[i].x;
    double sy = mode == 3 ? ((double)in_pts[i].y / 16.0) : (double)in_pts[i].y;
    double rx = sx * m11 + sy * m21 + dx;
    double ry = sx * m12 + sy * m22 + dy;
    if (mode == 2) {
      rx *= 16.0;
      ry *= 16.0;
    }

    out_pts[i].x = xform_round(rx);
    out_pts[i].y = xform_round(ry);
  }

  BOOLEAN ok = text_copy_out(out_buf, out_pts, bytes);
  W32Free(in_pts);
  W32Free(out_pts);
  return ok ? TRUE : FALSE;
}

BOOL NTAPI XFORMOBJ_bApplyXform(XFORMOBJ *pxo, ULONG iMode, ULONG cPoints,
                                PVOID pvIn, PVOID pvOut)
{
  return xformobj_apply_xform_impl(pxo, iMode, cPoints, pvIn, pvOut);
}

BOOL NTAPI NtGdiXFORMOBJ_bApplyXform(XFORMOBJ *pxo, ULONG mode, ULONG count,
                                     PVOID user_in, PVOID user_out)
{
  return xformobj_apply_xform_impl(pxo, mode, count, user_in, user_out);
}
