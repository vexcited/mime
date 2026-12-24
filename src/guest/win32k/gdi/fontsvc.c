/*
 * font services: raw font data, outline text metrics, unicode coverage, glyph indices and outlines, enumeration and
 * fonts added at run time.
 */
#include "font_private.h"
#include "ttf/ttf_internal.h"

/* ------------------------------------------------------------------ helpers */

static USHORT be16(const UCHAR *p)
{
    return (USHORT)(p[0] << 8 | p[1]);
}

static LONG round_f(float v)
{
    return (LONG)(v >= 0 ? v + 0.5f : v - 0.5f);
}

static LONG floor_f(float v)
{
    LONG i = (LONG)v;
    return (float)i > v ? i - 1 : i;
}

static LONG ceil_f(float v)
{
    LONG i = (LONG)v;
    return (float)i < v ? i + 1 : i;
}

/* the face selected in a dc, without loading the font file. */
static FONT_FACE *dc_face(HDC hdc)
{
    DC *dc = DcLookup(hdc);
    if (!dc)
        return nullptr;
    if (dc->Realized && dc->RealizedFor == dc->State.Font)
        return dc->Realized->Face;
    return FontMatchFace(&dc->State.Font->Logical);
}

static ULONG swap32(ULONG v)
{
    return (v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24);
}

/* ------------------------------------------------------------------ font data */

/* the pairs of the first format 0 subtable of kern, which the truetype driver reports as cKerningPairs. */
static ULONG kerning_pairs(FONT_FACE *f)
{
    UCHAR head[14];
    if (!FontReadTable(f, 0x6B65726E, 0, head, sizeof(head), nullptr) || be16(head) != 0 || !be16(head + 2))
        return 0;
    return (be16(head + 8) >> 8) == 0 ? be16(head + 10) : 0;
}

/* FLI_GLYPHS for an outline face, nothing for a raster one, which has no kerning either. */
ULONG FontLanguageInfo(FONT_INSTANCE *fi)
{
    if (fi->Face->Raster)
        return 0;
    return 0x40000 | (kerning_pairs(fi->Face) ? 8 : 0);
}

ULONG NTAPI NtGdiGetFontData(HDC hdc, DWORD table, DWORD offset, PVOID buffer, ULONG size)
{
    UserEnter();
    FONT_FACE *face = dc_face(hdc);
    ULONG length = 0;
    BOOLEAN ok = face && FontReadTable(face, swap32(table), 0, nullptr, 0, &length);
    UserLeave();
    if (!ok || offset > length)
        return GDI_ERROR;
    ULONG available = length - offset;
    if (!buffer || !size)
        return available;
    ULONG n = size < available ? size : available;
    if (!n)
        return 0;
    PUCHAR copy = W32Alloc(n);
    if (!copy)
        return GDI_ERROR;
    UserEnter();
    ok = FontReadTable(face, swap32(table), offset, copy, n, nullptr);
    UserLeave();
    if (ok)
        ok = NT_SUCCESS(MimeCopyToUser(buffer, copy, n));
    W32Free(copy);
    return ok ? n : GDI_ERROR;
}

/* ------------------------------------------------------------------ outline text metrics */

static ULONG name_chars(FONT_FACE *f, unsigned id, PWSTR out, ULONG capacity)
{
    /* measured on windows 11: a named instance of a variable font gives the names of its face, not those of the file. */
    PCWSTR own = !f->Instance ? nullptr : id == 1 ? f->Family : id == 2 ? f->Style : id == 3 || id == 4 ? f->FullName : nullptr;
    if (own) {
        ULONG n = (ULONG)wcslen(own);
        if (n >= capacity)
            n = capacity - 1;
        memcpy(out, own, n * sizeof(WCHAR));
        out[n] = 0;
        return n;
    }
    size_t length = 0;
    if (!mime_ttf_name(&f->Ttf, id, (uint16_t *)out, capacity, &length))
        return 0;
    if (length >= capacity)
        length = capacity - 1;
    out[length] = 0;
    return (ULONG)length;
}

static const UCHAR *table_data(const MimeTtfTable *t, ULONG need)
{
    return t->data && t->size >= need ? t->data : nullptr;
}

static ULONG ansi_bytes(PCWSTR text)
{
    CHAR out[2 * LF_FULLFACESIZE];
    ULONG n = 0;
    RtlUnicodeToMultiByteN(out, sizeof(out), &n, text, (ULONG)wcslen(text) * sizeof(WCHAR));
    return n;
}

/* a font unit value at the scale of the instance, as the driver of windows multiplies it. */
static LONG scaled(const FONT_INSTANCE *fi, LONG units)
{
    return fi->ScaleX == fi->ScaleY ? FontFixMul(fi->Scale16, units) : round_f((float)units * fi->ScaleY);
}

/*
 * as win32kfull's GrepGetOutlineTextMetrics: a size of 232 bytes or less takes that much of the structure alone, a
 * size short of the strings gives 0, and a larger one gets everything with the rest zeroed. on success the TMDIFF
 * gdi32full passes gets the size of the OUTLINETEXTMETRICA, 236 and the ansi bytes of the four names, and the ansi
 * characters of the text metrics.
 */
ULONG NTAPI NtGdiGetOutlineTextMetricsInternalW(HDC hdc, ULONG size, OUTLINETEXTMETRICW *user_otm, PVOID tmdiff)
{
    WCHAR family[LF_FACESIZE], face_name[LF_FULLFACESIZE], style[LF_FACESIZE], full[LF_FULLFACESIZE];
    OUTLINETEXTMETRICW otm;
    UCHAR diff[8] = {};
    memset(&otm, 0, sizeof(otm));
    if (!size && user_otm) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (!size)
        user_otm = nullptr;
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    BOOLEAN raster = fi && fi->Face->Raster;
    if (raster) {
        /*
         * a raster font has outline metrics on windows 11, made by vBmfdFill_IFIMETRICS of the bitmap driver from the
         * face before it is stretched: the em is the height less the internal leading, the lines are a twelfth of the
         * height thick, the strikeout sits a third up the em. the family is both names, the other two are empty.
         */
        const FNT_INFO *fnt = &fi->Face->Fnt;
        const TEXTMETRICW *tm = &fi->Metrics;
        LONG kx = (LONG)fi->ScaleX, ky = (LONG)fi->ScaleY;
        LONG tall = fnt->PixHeight, lead = W32Max(0, (LONG)fnt->InternalLeading), em = tall - lead;
        LONG thick = tall <= 12 ? 1 : tall / 12, descent = tall - fnt->Ascent;
        LONG under = (thick + 1) / 2 - descent;
        if (under + thick / 2 + 1 <= 0)
            under = -(thick / 2) - 1;
        wcscpy(family, fi->Face->Family);
        wcscpy(face_name, fi->Face->Family);
        style[0] = full[0] = 0;
        otm.otmTextMetrics = *tm;
        BOOLEAN swiss = (fnt->PitchAndFamily & 0xF0) == FF_SWISS;
        UCHAR panose[10] = {swiss ? 2 : 4, swiss ? 11 : 0, fi->Face->Weight > FW_NORMAL ? 8 : 5,
                            fnt->PitchAndFamily & 1 ? 0 : 9};
        memcpy(&otm.otmPanoseNumber, panose, sizeof(PANOSE));
        otm.otmfsSelection = (tm->tmItalic ? 1 : 0) | (tm->tmWeight > FW_NORMAL ? 0x20 : 0);
        otm.otmsCharSlopeRise = 1;
        otm.otmEMSquare = (UINT)em;
        otm.otmAscent = tm->tmAscent;
        otm.otmDescent = -tm->tmDescent;
        otm.otmsCapEmHeight = (UINT)(em / 2 * ky);
        otm.otmsXHeight = (UINT)(em / 4 * ky);
        otm.otmrcFontBox = (RECT){0, tm->tmAscent, fnt->MaxWidth * kx, -tm->tmDescent};
        otm.otmMacAscent = tm->tmAscent;
        otm.otmMacDescent = -tm->tmDescent;
        otm.otmsStrikeoutSize = (UINT)(thick * ky);
        otm.otmsStrikeoutPosition = (fnt->Ascent - lead + 2) / 3 * ky;
        otm.otmsUnderscoreSize = thick * ky;
        otm.otmsUnderscorePosition = under * ky;
    } else if (fi) {
        FONT_FACE *f = fi->Face;
        const MimeTtfMetrics *m = &f->Metrics;
        ULONG nf = name_chars(f, 1, family, LF_FACESIZE);
        if (!nf)
            nf = (ULONG)wcslen(wcscpy(family, f->Family));
        ULONG nface = name_chars(f, 4, face_name, LF_FULLFACESIZE);
        if (!nface)
            nface = (ULONG)wcslen(wcscpy(face_name, f->FullName));
        ULONG ns = name_chars(f, 2, style, LF_FACESIZE);
        if (!ns)
            ns = (ULONG)wcslen(wcscpy(style, L"Regular"));
        ULONG nfull = name_chars(f, 3, full, LF_FULLFACESIZE);
        if (!nfull)
            nfull = (ULONG)wcslen(wcscpy(full, face_name));
        otm.otmTextMetrics = fi->Metrics;
        const UCHAR *os2 = table_data(&f->Ttf.os2, 78);
        const UCHAR *hhea = table_data(&f->Ttf.hhea, 22);
        const UCHAR *head = table_data(&f->Ttf.head, 48);
        if (os2) {
            memcpy(&otm.otmPanoseNumber, os2 + 32, sizeof(PANOSE));
            otm.otmfsSelection = be16(os2 + 62);
            /* a face made bold or italic says so, and is no longer the regular one. */
            if (fi->SimBold || fi->SimItalic)
                otm.otmfsSelection = (otm.otmfsSelection & ~0x40u) | (fi->SimBold ? 0x20 : 0) | (fi->SimItalic ? 1 : 0);
            otm.otmfsType = be16(os2 + 8);
            otm.otmptSubscriptSize = (POINT){scaled(fi, (SHORT)be16(os2 + 10)), scaled(fi, (SHORT)be16(os2 + 12))};
            otm.otmptSubscriptOffset = (POINT){scaled(fi, (SHORT)be16(os2 + 14)), scaled(fi, (SHORT)be16(os2 + 16))};
            otm.otmptSuperscriptSize = (POINT){scaled(fi, (SHORT)be16(os2 + 18)), scaled(fi, (SHORT)be16(os2 + 20))};
            otm.otmptSuperscriptOffset =
                (POINT){scaled(fi, (SHORT)be16(os2 + 22)), scaled(fi, (SHORT)be16(os2 + 24))};
        }
        otm.otmsCharSlopeRise = 1;
        otm.otmsCharSlopeRun = 0;
        if (hhea && (SHORT)be16(hhea + 18)) {
            otm.otmsCharSlopeRise = (SHORT)be16(hhea + 18);
            otm.otmsCharSlopeRun = (SHORT)be16(hhea + 20);
        }
        /* post italicAngle is 16.16 degrees, otmItalicAngle tenths of a degree. */
        /* rounded down, as windows has -164 for the 16.33 degrees of Times New Roman Italic. */
        otm.otmItalicAngle = (int)(((LONG64)m->italic_angle * 10) >> 16);
        otm.otmEMSquare = (UINT)m->units_per_em;
        otm.otmAscent = scaled(fi, m->typo_ascender);
        otm.otmDescent = scaled(fi, m->typo_descender);
        otm.otmLineGap = (UINT)W32Max(0, scaled(fi, m->typo_line_gap));
        /* measured on windows 11: half and a quarter of the em, whatever the font says of its capitals. */
        otm.otmsCapEmHeight = (UINT)W32Max(0, FontFixMul(fi->Scale16, m->units_per_em / 2));
        otm.otmsXHeight = (UINT)W32Max(0, FontFixMul(fi->Scale16, m->units_per_em / 4));
        otm.otmrcFontBox = (RECT){scaled(fi, m->x_min), scaled(fi, m->y_max), scaled(fi, m->x_max),
                                  scaled(fi, m->y_min)};
        otm.otmMacAscent = scaled(fi, m->ascender);
        otm.otmMacDescent = scaled(fi, m->descender);
        otm.otmMacLineGap = (UINT)W32Max(0, scaled(fi, m->line_gap));
        otm.otmusMinimumPPEM = head ? be16(head + 46) : 0;
        /* a thin line at a small size is 0 here, as on windows, though it is drawn a pixel thick. */
        otm.otmsStrikeoutSize = (UINT)W32Max(0, FontFixMul(fi->Scale16, m->strikeout_size));
        otm.otmsStrikeoutPosition = FontFixMul(fi->Scale16, m->strikeout_position);
        otm.otmsUnderscoreSize = W32Max(0, FontFixMul(fi->Scale16, m->underline_thickness));
        otm.otmsUnderscorePosition = FontFixMul(fi->Scale16, m->underline_position);
    }
    if (fi) {
        /* the strings follow the structure; the name fields hold their byte offsets. */
        ULONG offset = sizeof(OUTLINETEXTMETRICW);
        otm.otmpFamilyName = (PSTR)(ULONG_PTR)offset;
        offset += ((ULONG)wcslen(family) + 1) * sizeof(WCHAR);
        otm.otmpFaceName = (PSTR)(ULONG_PTR)offset;
        offset += ((ULONG)wcslen(face_name) + 1) * sizeof(WCHAR);
        otm.otmpStyleName = (PSTR)(ULONG_PTR)offset;
        offset += ((ULONG)wcslen(style) + 1) * sizeof(WCHAR);
        otm.otmpFullName = (PSTR)(ULONG_PTR)offset;
        offset += ((ULONG)wcslen(full) + 1) * sizeof(WCHAR);
        otm.otmSize = offset;
        *(ULONG *)diff = 236 + ansi_bytes(family) + ansi_bytes(face_name) + ansi_bytes(style) + ansi_bytes(full);
        memcpy(diff + 4, FontAnsiChars(fi), 4);
    }
    UserLeave();
    if (!fi) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    ULONG fixed = sizeof(OUTLINETEXTMETRICW);
    if (user_otm && size > fixed && size < otm.otmSize)
        return 0;
    if (!NT_SUCCESS(MimeCopyToUser(tmdiff, diff, sizeof(diff))))
        return 0;
    if (!user_otm)
        return otm.otmSize;
    if (size <= fixed)
        return NT_SUCCESS(MimeCopyToUser(user_otm, &otm, size)) ? size : 0;
    PUCHAR full_buffer = W32Alloc(size);
    if (!full_buffer)
        return 0;
    memset(full_buffer, 0, size);
    memcpy(full_buffer, &otm, sizeof(otm));
    memcpy(full_buffer + (ULONG_PTR)otm.otmpFamilyName, family, (wcslen(family) + 1) * sizeof(WCHAR));
    memcpy(full_buffer + (ULONG_PTR)otm.otmpFaceName, face_name, (wcslen(face_name) + 1) * sizeof(WCHAR));
    memcpy(full_buffer + (ULONG_PTR)otm.otmpStyleName, style, (wcslen(style) + 1) * sizeof(WCHAR));
    memcpy(full_buffer + (ULONG_PTR)otm.otmpFullName, full, (wcslen(full) + 1) * sizeof(WCHAR));
    BOOLEAN ok = NT_SUCCESS(MimeCopyToUser(user_otm, full_buffer, size));
    W32Free(full_buffer);
    return ok ? otm.otmSize : 0;
}

/* ------------------------------------------------------------------ unicode coverage and glyph indices */

/* a character of a raster face: its byte in code page 1252 is in the range of the font. */
static BOOLEAN raster_has(const FONT_FACE *f, WCHAR c)
{
    int b = FntFromUnicode(1252, c);
    return b >= f->Fnt.FirstChar && b <= f->Fnt.LastChar;
}

static BOOLEAN build_ranges(FONT_FACE *f)
{
    if (f->Ranges)
        return TRUE;
    ULONG count = 0, total = 0;
    for (int pass = 0; pass < 2; pass++) {
        ULONG n = 0;
        total = 0;
        LONG start = -1;
        for (ULONG c = 0; c <= 0x10000; c++) {
            BOOLEAN has = c < 0x10000 && (f->Raster ? raster_has(f, (WCHAR)c) : mime_ttf_glyph_index(&f->Ttf, c) != 0);
            if (has && start < 0)
                start = (LONG)c;
            if ((!has || c - (ULONG)start >= 0xFFFF) && start >= 0) {
                if (pass == 1) {
                    f->Ranges[n].wcLow = (WCHAR)start;
                    f->Ranges[n].cGlyphs = (USHORT)(c - (ULONG)start);
                }
                total += c - (ULONG)start;
                n++;
                start = has ? (LONG)c : -1;
            }
        }
        count = n;
        if (pass == 0) {
            f->Ranges = W32Alloc((count ? count : 1) * sizeof(WCRANGE));
            if (!f->Ranges)
                return FALSE;
        }
    }
    f->RangeCount = count;
    f->GlyphsSupported = total;
    return TRUE;
}

DWORD NTAPI NtGdiGetFontUnicodeRanges(HDC hdc, LPGLYPHSET user_set)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    FONT_FACE *f = fi ? fi->Face : nullptr;
    DWORD size = 0;
    PUCHAR copy = nullptr;
    if (f && build_ranges(f)) {
        size = (DWORD)(offsetof(GLYPHSET, ranges) + f->RangeCount * sizeof(WCRANGE));
        if (user_set) {
            copy = W32Alloc(size);
            if (copy) {
                GLYPHSET *gs = (GLYPHSET *)copy;
                gs->cbThis = size;
                gs->flAccel = f->Raster ? GS_8BIT_INDICES : 0;
                gs->cGlyphsSupported = f->GlyphsSupported;
                gs->cRanges = f->RangeCount;
                memcpy(gs->ranges, f->Ranges, f->RangeCount * sizeof(WCRANGE));
            } else {
                size = 0;
            }
        }
    }
    UserLeave();
    if (copy && !NT_SUCCESS(MimeCopyToUser(user_set, copy, size)))
        size = 0;
    W32Free(copy);
    return size;
}

DWORD NTAPI NtGdiGetGlyphIndicesW(HDC hdc, LPCWSTR user_text, int count, LPWORD user_indices, DWORD flags)
{
    if (count < 0 || count > 65536 || (count && (!user_text || !user_indices)))
        return GDI_ERROR;
    PWSTR text = W32Alloc((SIZE_T)count * sizeof(WCHAR) + 2);
    WORD *indices = W32Alloc((SIZE_T)count * sizeof(WORD) + 2);
    DWORD result = GDI_ERROR;
    if (text && indices && NT_SUCCESS(MimeCopyFromUser(text, user_text, (SIZE_T)count * sizeof(WCHAR)))) {
        UserEnter();
        DC *dc = DcLookup(hdc);
        FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
        if (fi) {
            for (int i = 0; i < count; i++) {
                USHORT g = FontGlyphIndex(fi, text[i]);
                /* a raster face has no glyph 0: a character out of its code page is the one missing. */
                BOOLEAN missing = fi->Face->Raster ? !raster_has(fi->Face, text[i]) : !g;
                /*
                 * measured on windows 11: a symbol face has every character of code page 1252 but the unmapped ones
                 * from 80 to 9f, and f020 to f0ff, whether it has a glyph for it or not.
                 */
                if (!fi->Face->Raster && fi->Face->Symbol) {
                    WCHAR c = text[i];
                    int byte = FntFromUnicode(1252, c);
                    missing = !(c < 0x80 || (c >= 0xA0 && c <= 0xFF) || (c >= 0xF020 && c <= 0xF0FF) ||
                                (c > 0xFF && byte >= 0x80 && byte <= 0x9F));
                }
                indices[i] = missing && (flags & GGI_MARK_NONEXISTING_GLYPHS) ? 0xFFFF : g;
            }
            result = (DWORD)count;
        }
        UserLeave();
        if (result != GDI_ERROR && count && !NT_SUCCESS(MimeCopyToUser(user_indices, indices, (SIZE_T)count * 2)))
            result = GDI_ERROR;
    }
    W32Free(text);
    W32Free(indices);
    return result;
}

/*
 * measured on windows 11: the pairs of the kern table in its order, as many as fit, and their count with no list.
 * a glyph is named by the highest character it has, never by a0 or ad. the amount is rounded away from zero.
 */
typedef struct {
    WORD wFirst, wSecond;
    int iKernAmount;
} KERNINGPAIR;

ULONG NTAPI NtGdiGetKerningPairs(HDC hdc, ULONG count, KERNINGPAIR *user_pairs)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    ULONG total = fi && !fi->Face->Raster ? fi->Face->Ttf.kern_count : 0;
    ULONG give = user_pairs && count < total ? count : total;
    KERNINGPAIR *pairs = user_pairs && give ? W32Alloc(give * sizeof(KERNINGPAIR)) : nullptr;
    WCHAR *names = pairs ? W32Alloc(65536 * sizeof(WCHAR)) : nullptr;
    if (names) {
        memset(names, 0, 65536 * sizeof(WCHAR));
        for (ULONG c = 0x20; c < 0x10000; c++) {
            USHORT g = c == 0xA0 || c == 0xAD ? 0 : FontGlyphIndex(fi, c);
            if (g)
                names[g] = (WCHAR)c;
        }
        for (ULONG i = 0; i < give; i++) {
            uint16_t left = 0, right = 0;
            int16_t value = 0;
            mime_ttf_kern_pair(&fi->Face->Ttf, i, &left, &right, &value);
            LONGLONG scaled = (LONGLONG)(value < 0 ? -value : value) * (fi->KernScale ? fi->KernScale : fi->Scale16) + 0x8000;
            pairs[i].wFirst = names[left];
            pairs[i].wSecond = names[right];
            pairs[i].iKernAmount = value < 0 ? -(int)(scaled >> 16) : (int)(scaled >> 16);
        }
    }
    UserLeave();
    if (user_pairs && give && (!names || !NT_SUCCESS(MimeCopyToUser(user_pairs, pairs, give * sizeof(KERNINGPAIR)))))
        give = 0;
    W32Free(names);
    W32Free(pairs);
    return give;
}

/*
 * measured on windows 11: the size, TT_AVAILABLE and TT_ENABLED and the language, as many bytes as asked up to 6,
 * and nothing for no bytes.
 */
BOOL NTAPI NtGdiGetRasterizerCaps(PVOID user_status, ULONG size)
{
    USHORT status[3] = {6, 3, 0x0409};
    if (!size)
        return FALSE;
    return NT_SUCCESS(MimeCopyToUser(user_status, status, size < sizeof(status) ? size : sizeof(status)));
}

/* ------------------------------------------------------------------ outlines */

typedef struct OUTLINE {
    float *X;
    float *Y;
    UCHAR *On;
    ULONG Count;
    ULONG Capacity;
    ULONG *Ends; /* index after the last point of each contour. */
    ULONG Contours;
    ULONG ContourCapacity;
    BOOLEAN Failed;
    BOOLEAN Pixels; /* hinted, in pixels instead of font units. */
} OUTLINE;

static void outline_point(void *ctx, float x, float y, bool on)
{
    OUTLINE *o = ctx;
    if (o->Failed)
        return;
    if (o->Count == o->Capacity) {
        ULONG cap = o->Capacity ? o->Capacity * 2 : 64;
        float *nx = W32Alloc(cap * sizeof(float)), *ny = W32Alloc(cap * sizeof(float));
        UCHAR *non = W32Alloc(cap);
        if (!nx || !ny || !non) {
            W32Free(nx);
            W32Free(ny);
            W32Free(non);
            o->Failed = TRUE;
            return;
        }
        if (o->Count) {
            memcpy(nx, o->X, o->Count * sizeof(float));
            memcpy(ny, o->Y, o->Count * sizeof(float));
            memcpy(non, o->On, o->Count);
        }
        W32Free(o->X);
        W32Free(o->Y);
        W32Free(o->On);
        o->X = nx;
        o->Y = ny;
        o->On = non;
        o->Capacity = cap;
    }
    o->X[o->Count] = x;
    o->Y[o->Count] = y;
    o->On[o->Count] = on;
    o->Count++;
}

static void outline_end(void *ctx)
{
    OUTLINE *o = ctx;
    if (o->Failed)
        return;
    ULONG start = o->Contours ? o->Ends[o->Contours - 1] : 0;
    if (o->Count == start)
        return;
    if (o->Contours == o->ContourCapacity) {
        ULONG cap = o->ContourCapacity ? o->ContourCapacity * 2 : 16;
        ULONG *ends = W32Alloc(cap * sizeof(ULONG));
        if (!ends) {
            o->Failed = TRUE;
            return;
        }
        if (o->Contours)
            memcpy(ends, o->Ends, o->Contours * sizeof(ULONG));
        W32Free(o->Ends);
        o->Ends = ends;
        o->ContourCapacity = cap;
    }
    o->Ends[o->Contours++] = o->Count;
}

static void outline_free(OUTLINE *o)
{
    W32Free(o->X);
    W32Free(o->Y);
    W32Free(o->On);
    W32Free(o->Ends);
    memset(o, 0, sizeof(*o));
}

/* the outline in font units, or in pixels when hinted. */
static BOOLEAN outline_load_ex(FONT_INSTANCE *fi, USHORT glyph, BOOLEAN hinted, OUTLINE *o)
{
    memset(o, 0, sizeof(*o));
    if (fi->Face->Raster)
        return FALSE;
    MimeTtfSink sink = {outline_point, outline_end, o};
    MimeTtfHinter *h = hinted ? FontHinter(fi) : nullptr;
    int bx = fi->SimBold ? fi->BoldX : 0, by = fi->SimBold ? fi->BoldY : 0;
    if (h) {
        if (mime_ttf_hint_walk(h, glyph, bx, by, &sink) && !o->Failed) {
            o->Pixels = TRUE;
            return TRUE;
        }
        outline_free(o);
        memset(o, 0, sizeof(*o));
    }
    float shrink = FontGlyphShrink(fi);
    BOOLEAN walked = fi->SimBold ? mime_ttf_walk_bold(&fi->Face->Ttf, &FontAllocator, glyph, fi->ScaleX * shrink,
                                                      fi->ScaleY * shrink, fi->ScaleX, fi->ScaleY, bx, by, &sink)
                                 : mime_ttf_walk_outline(&fi->Face->Ttf, glyph, &sink);
    if (!walked || o->Failed) {
        outline_free(o);
        return FALSE;
    }
    return TRUE;
}

static BOOLEAN outline_load(FONT_INSTANCE *fi, USHORT glyph, OUTLINE *o)
{
    return outline_load_ex(fi, glyph, FALSE, o);
}

/* font units to pixels, y up: x' = x * A + y * C, y' = x * B + y * D. */
typedef struct GLYPH_XFORM {
    float A, B, C, D;
} GLYPH_XFORM;

static void xform_apply(const GLYPH_XFORM *t, float x, float y, float *ox, float *oy)
{
    *ox = x * t->A + y * t->C;
    *oy = x * t->B + y * t->D;
}

/* outline segments with explicit points: lines, or quadratic curves with their control point. */
typedef struct SEGMENT {
    BOOLEAN Curve;
    float Cx, Cy;
    float X, Y;
} SEGMENT;

/* walks one contour as segments, starting at an on curve point; returns the start point through sx, sy. */
static ULONG contour_segments(const OUTLINE *o, ULONG first, ULONG end, float *sx, float *sy, SEGMENT *out)
{
    ULONG n = end - first;
    if (n < 2)
        return 0;
    ULONG start = n;
    for (ULONG i = 0; i < n; i++)
        if (o->On[first + i]) {
            start = i;
            break;
        }
    float x0, y0;
    ULONG k0;
    if (start == n) {
        /* no on curve point: start at the implied midpoint between the last and first points. */
        x0 = (o->X[first + n - 1] + o->X[first]) / 2;
        y0 = (o->Y[first + n - 1] + o->Y[first]) / 2;
        k0 = 0;
    } else {
        x0 = o->X[first + start];
        y0 = o->Y[first + start];
        k0 = start + 1;
    }
    *sx = x0;
    *sy = y0;
    ULONG count = 0;
    BOOLEAN pending = FALSE;
    float px = 0, py = 0;
    ULONG steps = n;
    for (ULONG s = 0; s <= steps; s++) {
        float x, y;
        BOOLEAN on;
        if (s == steps) {
            x = x0;
            y = y0;
            on = TRUE;
        } else {
            ULONG i = first + (k0 + s) % n;
            if (start != n && (k0 + s) % n == start)
                continue;
            x = o->X[i];
            y = o->Y[i];
            on = o->On[i];
        }
        if (on) {
            if (pending)
                out[count++] = (SEGMENT){TRUE, px, py, x, y};
            else if (s != steps || x != x0 || y != y0 || count)
                out[count++] = (SEGMENT){FALSE, 0, 0, x, y};
            pending = FALSE;
        } else {
            if (pending) {
                float mx = (px + x) / 2, my = (py + y) / 2;
                out[count++] = (SEGMENT){TRUE, px, py, mx, my};
            }
            px = x;
            py = y;
            pending = TRUE;
        }
    }
    /* gdi polygons imply the closing line back to the start. */
    if (count && !out[count - 1].Curve && out[count - 1].X == x0 && out[count - 1].Y == y0)
        count--;
    return count;
}

static void put_fixed(FIXED *f, float v)
{
    LONG fx = (LONG)(v * 65536.0f + (v >= 0 ? 0.5f : -0.5f));
    f->value = (short)(fx >> 16);
    f->fract = (WORD)(fx & 0xFFFF);
}

/* writes GGO_NATIVE or GGO_BEZIER polygons; returns the size, and fills out when it is not NULL. */
static ULONG build_polygons(const OUTLINE *o, const GLYPH_XFORM *t, BOOLEAN cubic, PUCHAR out)
{
    ULONG total = 0;
    SEGMENT *segs = W32Alloc((o->Count * 2 + 4) * sizeof(SEGMENT));
    if (!segs)
        return 0;
    ULONG first = 0;
    for (ULONG c = 0; c < o->Contours; c++) {
        ULONG end = o->Ends[c];
        float sx, sy;
        ULONG n = contour_segments(o, first, end, &sx, &sy, segs);
        first = end;
        if (!n)
            continue;
        ULONG poly_start = total;
        TTPOLYGONHEADER *hdr = out ? (TTPOLYGONHEADER *)(out + total) : nullptr;
        total += sizeof(TTPOLYGONHEADER);
        if (hdr) {
            float x, y;
            xform_apply(t, sx, sy, &x, &y);
            hdr->dwType = TT_POLYGON_TYPE;
            put_fixed(&hdr->pfxStart.x, x);
            put_fixed(&hdr->pfxStart.y, y);
        }
        float cx = sx, cy = sy;
        for (ULONG i = 0; i < n;) {
            /* consecutive lines share one record, every curve has its own. */
            WORD type = segs[i].Curve ? (cubic ? TT_PRIM_CSPLINE : TT_PRIM_QSPLINE) : TT_PRIM_LINE;
            ULONG points = 0;
            ULONG j = i;
            if (type == TT_PRIM_LINE) {
                while (j < n && !segs[j].Curve)
                    j++;
                points = j - i;
            } else {
                j = i + 1;
                points = cubic ? 3 : 2;
            }
            ULONG record = offsetof(TTPOLYCURVE, apfx) + points * sizeof(POINTFX);
            if (out) {
                TTPOLYCURVE *pc = (TTPOLYCURVE *)(out + total);
                pc->wType = type;
                pc->cpfx = (WORD)points;
                POINTFX *p = pc->apfx;
                for (ULONG k = i; k < j; k++) {
                    const SEGMENT *s = &segs[k];
                    float x, y;
                    if (type == TT_PRIM_LINE) {
                        xform_apply(t, s->X, s->Y, &x, &y);
                        put_fixed(&p->x, x);
                        put_fixed(&p->y, y);
                        p++;
                    } else if (!cubic) {
                        xform_apply(t, s->Cx, s->Cy, &x, &y);
                        put_fixed(&p->x, x);
                        put_fixed(&p->y, y);
                        p++;
                        xform_apply(t, s->X, s->Y, &x, &y);
                        put_fixed(&p->x, x);
                        put_fixed(&p->y, y);
                        p++;
                    } else {
                        /* the quadratic curve raised to a cubic one. */
                        float c1x = cx + 2.0f / 3.0f * (s->Cx - cx), c1y = cy + 2.0f / 3.0f * (s->Cy - cy);
                        float c2x = s->X + 2.0f / 3.0f * (s->Cx - s->X), c2y = s->Y + 2.0f / 3.0f * (s->Cy - s->Y);
                        float pts[3][2] = {{c1x, c1y}, {c2x, c2y}, {s->X, s->Y}};
                        for (int q = 0; q < 3; q++) {
                            xform_apply(t, pts[q][0], pts[q][1], &x, &y);
                            put_fixed(&p->x, x);
                            put_fixed(&p->y, y);
                            p++;
                        }
                    }
                    cx = s->X;
                    cy = s->Y;
                }
            } else {
                cx = segs[j - 1].X;
                cy = segs[j - 1].Y;
            }
            total += record;
            i = j;
        }
        if (hdr)
            hdr->cb = total - poly_start;
    }
    W32Free(segs);
    return total;
}

/* coverage of a transformed outline with 4x4 supersampling and the nonzero rule, for rotated glyphs. */
static void rasterize_outline(const OUTLINE *o, const GLYPH_XFORM *t, LONG left, LONG top, LONG width, LONG height,
                              UCHAR *cov)
{
    /* flatten into edges in bitmap space, y down, in 1/4 pixel units. */
    ULONG max_edges = o->Count * 8 + 8;
    float *ex0 = W32Alloc(max_edges * sizeof(float) * 4);
    UCHAR *row = W32Alloc((SIZE_T)width * 4 + 4);
    if (!ex0 || !row) {
        W32Free(ex0);
        W32Free(row);
        return;
    }
    float *ey0 = ex0 + max_edges, *ex1 = ey0 + max_edges, *ey1 = ex1 + max_edges;
    ULONG edges = 0;
    SEGMENT *segs = W32Alloc((o->Count * 2 + 4) * sizeof(SEGMENT));
    ULONG first = 0;
    for (ULONG c = 0; segs && c < o->Contours; c++) {
        float sx, sy;
        ULONG n = contour_segments(o, first, o->Ends[c], &sx, &sy, segs);
        first = o->Ends[c];
        float cx = sx, cy = sy;
        for (ULONG i = 0; i <= n; i++) {
            BOOLEAN closing = i == n;
            const SEGMENT *s = closing ? nullptr : &segs[i];
            float nx = closing ? sx : s->X, ny = closing ? sy : s->Y;
            int steps = !closing && s->Curve ? 8 : 1;
            float px = cx, py = cy;
            for (int k = 1; k <= steps; k++) {
                float u = (float)k / steps, x, y;
                if (steps == 1) {
                    x = nx;
                    y = ny;
                } else {
                    float a = (1 - u) * (1 - u), b = 2 * u * (1 - u), d = u * u;
                    x = a * cx + b * s->Cx + d * nx;
                    y = a * cy + b * s->Cy + d * ny;
                }
                if (edges < max_edges) {
                    float ax, ay, bx, by;
                    xform_apply(t, px, py, &ax, &ay);
                    xform_apply(t, x, y, &bx, &by);
                    ex0[edges] = (ax - left) * 4;
                    ey0[edges] = (top - ay) * 4;
                    ex1[edges] = (bx - left) * 4;
                    ey1[edges] = (top - by) * 4;
                    edges++;
                }
                px = x;
                py = y;
            }
            cx = nx;
            cy = ny;
        }
    }
    W32Free(segs);
    float xs[64];
    int dirs[64];
    for (LONG y = 0; y < height; y++) {
        memset(row, 0, (SIZE_T)width * 4);
        for (int sub = 0; sub < 4; sub++) {
            float sy = (float)(y * 4 + sub) + 0.5f;
            ULONG n = 0;
            for (ULONG e = 0; e < edges && n < 64; e++) {
                float y0 = ey0[e], y1 = ey1[e];
                if (y0 == y1 || (sy < y0 && sy < y1) || (sy >= y0 && sy >= y1))
                    continue;
                float x = ex0[e] + (sy - y0) * (ex1[e] - ex0[e]) / (y1 - y0);
                /* insertion sort by x. */
                ULONG k = n++;
                while (k && xs[k - 1] > x) {
                    xs[k] = xs[k - 1];
                    dirs[k] = dirs[k - 1];
                    k--;
                }
                xs[k] = x;
                dirs[k] = y1 > y0 ? 1 : -1;
            }
            int wind = 0;
            for (ULONG k = 0; k + 1 < n; k++) {
                wind += dirs[k];
                if (!wind)
                    continue;
                LONG a = W32Max(0, (LONG)(xs[k] + 0.5f)), b = W32Min(width * 4, (LONG)(xs[k + 1] + 0.5f));
                for (LONG x = a; x < b; x++)
                    row[x]++;
            }
        }
        for (LONG x = 0; x < width; x++) {
            ULONG sum = row[x * 4] + row[x * 4 + 1] + row[x * 4 + 2] + row[x * 4 + 3];
            cov[(SIZE_T)y * width + x] = (UCHAR)(sum >= 16 ? 255 : sum * 255 / 16);
        }
    }
    W32Free(ex0);
    W32Free(row);
}

/* a simulated bold drawn through a vertical scale, emboldened for the size it becomes. */
static void bold_scaled(const FONT_INSTANCE *fi, float scale, MimeTtfRenderParams *p)
{
    LONG em = (LONG)((float)fi->EmPixels * scale + 0.5f);
    if (!fi->SimBold || em <= 0)
        return;
    float shrink = (float)FontBoldSize(em, &p->bold_x, &p->bold_y) / (float)em;
    p->scale_x *= shrink;
    p->scale_y *= shrink;
    p->bold_alloc = &FontAllocator;
}

/*
 * renders a glyph through the 2x2 part of a world transform, which maps y down logical pixels to y down device
 * pixels. returns pool coverage and its offset from the glyph origin, or NULL for an empty glyph.
 */
UCHAR *FontRenderTransformed(FONT_INSTANCE *fi, USHORT index, const XFORM *m, LONG *left, LONG *top, LONG *width,
                             LONG *height)
{
    /* outlines are y up: the off diagonal terms change sign. */
    float a11 = m->eM11, a12 = -m->eM12, a21 = -m->eM21, a22 = m->eM22;
    float sx = fi->ScaleX, sy = fi->ScaleY, shear = fi->SimItalic ? 0.2f : 0.0f;
    UCHAR *cov = nullptr;
    if (fi->Face->Raster)
        return nullptr;
    if (a12 == 0 && a11 > 0 && a22 > 0) {
        MimeTtfRenderParams params = {sx * a11, sy * a22, 0, 0, (shear * a11 + a21) / a22};
        bold_scaled(fi, a22, &params);
        int x0, y0, x1, y1;
        if (!mime_ttf_glyph_box_ex(&fi->Face->Ttf, index, &params, &x0, &y0, &x1, &y1) || x1 <= x0 || y1 <= y0)
            return nullptr;
        cov = W32Alloc((SIZE_T)(x1 - x0) * (y1 - y0));
        if (!cov)
            return nullptr;
        memset(cov, 0, (SIZE_T)(x1 - x0) * (y1 - y0));
        mime_ttf_render_glyph_ex(&fi->Face->Ttf, &FontAllocator, index, &params, cov, x1 - x0, y1 - y0, x1 - x0);
        *left = x0;
        *top = y0;
        *width = x1 - x0;
        *height = y1 - y0;
        return cov;
    }
    OUTLINE o;
    if (!outline_load(fi, index, &o))
        return nullptr;
    GLYPH_XFORM t = {sx * a11, sx * a12, shear * sy * a11 + sy * a21, shear * sy * a12 + sy * a22};
    float lo_x = 0, hi_x = 0, lo_y = 0, hi_y = 0;
    for (ULONG i = 0; i < o.Count; i++) {
        float x, y;
        xform_apply(&t, o.X[i], o.Y[i], &x, &y);
        if (!i || x < lo_x)
            lo_x = x;
        if (!i || x > hi_x)
            hi_x = x;
        if (!i || y < lo_y)
            lo_y = y;
        if (!i || y > hi_y)
            hi_y = y;
    }
    LONG bx0 = floor_f(lo_x), bx1 = ceil_f(hi_x), top_up = ceil_f(hi_y), by1 = -floor_f(lo_y);
    LONG w = bx1 - bx0, h = by1 + top_up;
    if (o.Count && w > 0 && h > 0 && (cov = W32Alloc((SIZE_T)w * h)) != nullptr) {
        memset(cov, 0, (SIZE_T)w * h);
        rasterize_outline(&o, &t, bx0, top_up, w, h, cov);
        *left = bx0;
        *top = -top_up;
        *width = w;
        *height = h;
    }
    outline_free(&o);
    return cov;
}

static float fixed_to_float(FIXED f)
{
    return (float)f.value + (float)f.fract / 65536.0f;
}

ULONG NTAPI NtGdiGetGlyphOutline(HDC hdc, WCHAR ch, UINT format, LPGLYPHMETRICS user_gm, ULONG size, PVOID user_buffer,
                                 LPMAT2 user_mat, BOOL ignore_rotation)
{
    MAT2 mat;
    if (!user_mat || !NT_SUCCESS(MimeCopyFromUser(&mat, user_mat, sizeof(mat))))
        return GDI_ERROR;
    UINT kind = format & ~(GGO_GLYPH_INDEX | GGO_UNHINTED);
    if (kind > GGO_GRAY8_BITMAP)
        return GDI_ERROR;
    float m11 = fixed_to_float(mat.eM11), m12 = fixed_to_float(mat.eM12), m21 = fixed_to_float(mat.eM21),
          m22 = fixed_to_float(mat.eM22);
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    /* GetGlyphOutline is for outline fonts. */
    if (!fi || fi->Face->Raster) {
        UserLeave();
        return GDI_ERROR;
    }
    if (dc->State.HasXform || dc->State.HasPage) {
        /* the font is realized through the world transform and the page scale, y up here: the matrix applies first. */
        XFORM full;
        DcGetXform(dc, &full);
        if (full.eM11 < 0 && !dc->State.World.eM12 && !dc->State.World.eM21 && dc->State.World.eM11 > 0)
            full.eM11 = -full.eM11;
        if (full.eM22 < 0 && !dc->State.World.eM12 && !dc->State.World.eM21 && dc->State.World.eM22 > 0)
            full.eM22 = -full.eM22;
        const XFORM *w = &full;
        float w11 = w->eM11, w12 = -w->eM12, w21 = -w->eM21, w22 = w->eM22;
        float c11 = m11 * w11 + m12 * w21, c12 = m11 * w12 + m12 * w22;
        float c21 = m21 * w11 + m22 * w21, c22 = m21 * w12 + m22 * w22;
        m11 = c11;
        m12 = c12;
        m21 = c21;
        m22 = c22;
    }
    USHORT index = (format & GGO_GLYPH_INDEX) ? ch : FontGlyphIndex(fi, ch);
    const GLYPH *cached = FontGetGlyphIndex(fi, index, GLYPH_BOX);
    float sx = fi->ScaleX, sy = fi->ScaleY, shear = fi->SimItalic ? 0.2f : 0.0f;
    /* pixels before the matrix: x0 = X sx + shear Y sy, y0 = Y sy; then x' = x0 m11 + y0 m21, y' = x0 m12 + y0 m22. */
    GLYPH_XFORM t = {sx * m11, sx * m12, shear * sy * m11 + sy * m21, shear * sy * m12 + sy * m22};
    BOOLEAN identity = m11 == 1 && m22 == 1 && m12 == 0 && m21 == 0;
    BOOLEAN rotated = m12 != 0 && !ignore_rotation;
    GLYPHMETRICS gm;
    memset(&gm, 0, sizeof(gm));
    LONG advance = cached ? cached->Advance : 0;
    gm.gmCellIncX = (short)round_f(advance * m11);
    gm.gmCellIncY = (short)round_f(advance * m12);
    LONG bx0 = 0, by0 = 0, bx1 = 0, by1 = 0; /* bitmap box, y down. */
    /* without rotation the rasterizer takes the matrix as scales and a shear: oblique = (shear m11 + m21) / m22. */
    MimeTtfRenderParams params = {sx * m11, sy * m22, 0, 0, m22 ? (shear * m11 + m21) / m22 : 0};
    bold_scaled(fi, m22 < 0 ? -m22 : m22, &params);
    OUTLINE o;
    BOOLEAN have_outline = outline_load_ex(fi, index, identity && !rotated && !(format & GGO_UNHINTED), &o);
    if (have_outline && o.Pixels) {
        t = (GLYPH_XFORM){m11, m12, shear * m11 + m21, shear * m12 + m22};
    }
    if (!rotated && identity && cached && cached->Width) {
        bx0 = cached->Left;
        by0 = cached->Top;
        bx1 = cached->Left + cached->Width;
        by1 = cached->Top + cached->Height;
    } else if (!rotated) {
        int x0, y0, x1, y1;
        if (params.scale_x > 0 && params.scale_y > 0 &&
            mime_ttf_glyph_box_ex(&fi->Face->Ttf, index, &params, &x0, &y0, &x1, &y1) && x1 > x0 && y1 > y0) {
            bx0 = x0;
            by0 = y0;
            bx1 = x1;
            by1 = y1;
        }
    } else if (have_outline && o.Count) {
        float lo_x = 0, hi_x = 0, lo_y = 0, hi_y = 0;
        for (ULONG i = 0; i < o.Count; i++) {
            float x, y;
            xform_apply(&t, o.X[i], o.Y[i], &x, &y);
            if (!i || x < lo_x)
                lo_x = x;
            if (!i || x > hi_x)
                hi_x = x;
            if (!i || y < lo_y)
                lo_y = y;
            if (!i || y > hi_y)
                hi_y = y;
        }
        bx0 = floor_f(lo_x);
        bx1 = ceil_f(hi_x);
        by0 = -ceil_f(hi_y);
        by1 = -floor_f(lo_y);
    }
    /* a bilevel bitmap is scan converted from the outline hinted for it, with the dropout control of the font. */
    UCHAR *bilevel = nullptr;
    if (kind == GGO_BITMAP && !rotated && identity && !(format & GGO_UNHINTED) && FontHinterAliased(fi)) {
        MimeTtfRenderParams ap = {sx, sy, 0, 0, shear, 0};
        ap.hinter = FontHinterAliased(fi);
        MimeTtfScan scan = {0, 0, (int)fi->GlyphPixels, false, false};
        mime_ttf_hinter_scan(ap.hinter, &scan.control, &scan.type);
        MimeTtfBitmap bm;
        if (mime_ttf_scan_bitmap(&fi->Face->Ttf, &FontAllocator, index, &ap, &scan, &bm) && bm.data &&
            (!fi->SimBold || mime_ttf_bitmap_embolden(&FontAllocator, &bm, fi->BoldX, fi->BoldY))) {
            /* the black box is the ink, runs too short for a sample do not count. */
            LONG gw = bm.x1 - bm.x0, gh = bm.y1 - bm.y0;
            LONG tx0 = gw, ty0 = gh, tx1 = 0, ty1 = 0;
            for (LONG y = 0; y < gh; y++)
                for (LONG x = 0; x < gw; x++)
                    if (bm.data[y * bm.stride + x]) {
                        tx0 = W32Min(tx0, x);
                        ty0 = W32Min(ty0, y);
                        tx1 = W32Max(tx1, x + 1);
                        ty1 = W32Max(ty1, y + 1);
                    }
            LONG bw = tx1 - tx0, bh = ty1 - ty0;
            if (bw > 0 && bh > 0)
                bilevel = W32Alloc((SIZE_T)bw * bh);
            if (bilevel) {
                for (LONG y = 0; y < bh; y++)
                    for (LONG x = 0; x < bw; x++)
                        bilevel[y * bw + x] = bm.data[(y + ty0) * bm.stride + x + tx0] ? 255 : 0;
                bx0 = bm.x0 + tx0;
                bx1 = bm.x0 + tx1;
                by0 = bm.y0 + ty0;
                by1 = bm.y0 + ty1;
            }
        }
        mime_ttf_bitmap_free(&FontAllocator, &bm);
    }
    /* gray bitmaps count the samples on in each pixel, two, four or eight across and down. */
    UCHAR *counts = nullptr;
    if (kind >= GGO_GRAY2_BITMAP && !rotated && identity && !(format & GGO_UNHINTED)) {
        MimeTtfRenderParams gp = {sx * FontGlyphShrink(fi), sy * FontGlyphShrink(fi), 0, 0, shear};
        gp.hinter = FontHinter(fi);
        FontBoldParams(fi, &gp);
        MimeTtfScan scan = {0, 0, (int)fi->GlyphPixels, false, false};
        if (gp.hinter)
            mime_ttf_hinter_scan(gp.hinter, &scan.control, &scan.type);
        int over = kind == GGO_GRAY2_BITMAP ? 2 : kind == GGO_GRAY4_BITMAP ? 4 : 8;
        MimeTtfBitmap bm;
        if (mime_ttf_gray_bitmap(&fi->Face->Ttf, &FontAllocator, index, &gp, over, &scan, &bm) && bm.data) {
            LONG gw = bm.x1 - bm.x0, gh = bm.y1 - bm.y0;
            if (gw > 0 && gh > 0 && (counts = W32Alloc((SIZE_T)gw * gh)) != nullptr) {
                for (LONG y = 0; y < gh; y++)
                    memcpy(counts + y * gw, bm.data + y * bm.stride, (SIZE_T)gw);
                bx0 = bm.x0;
                bx1 = bm.x1;
                by0 = bm.y0;
                by1 = bm.y1;
            }
        }
        mime_ttf_bitmap_free(&FontAllocator, &bm);
    }
    BOOLEAN empty = bx1 <= bx0 || by1 <= by0;
    gm.gmBlackBoxX = empty ? 1 : (UINT)(bx1 - bx0);
    gm.gmBlackBoxY = empty ? 1 : (UINT)(by1 - by0);
    gm.gmptGlyphOrigin = empty ? (POINT){0, 0} : (POINT){bx0, -by0};
    ULONG result = GDI_ERROR;
    PUCHAR out = nullptr;
    ULONG needed = 0;
    if (kind == GGO_METRICS) {
        result = 1;
    } else if (kind == GGO_NATIVE || kind == GGO_BEZIER) {
        if (have_outline) {
            needed = build_polygons(&o, &t, kind == GGO_BEZIER, nullptr);
            result = needed;
            if (user_buffer && size && needed) {
                out = W32Alloc(needed);
                if (out && size >= needed)
                    build_polygons(&o, &t, kind == GGO_BEZIER, out);
                else
                    result = GDI_ERROR;
            }
        }
    } else {
        /* bitmaps: rows padded to 32 bits, 1 bit per pixel or gray levels 0..4, 0..16 or 0..64. */
        LONG w = empty ? 0 : bx1 - bx0, h = empty ? 0 : by1 - by0;
        ULONG stride = kind == GGO_BITMAP ? (ULONG)((w + 31) / 32 * 4) : (ULONG)((w + 3) & ~3);
        needed = stride * (ULONG)h;
        result = needed;
        if (user_buffer && size && needed) {
            UCHAR *cov = W32Alloc((SIZE_T)w * h);
            out = W32Alloc(needed);
            if (cov && out && size >= needed) {
                if (rotated) {
                    if (have_outline)
                        rasterize_outline(&o, &t, bx0, -by0, w, h, cov);
                } else if (bilevel) {
                    memcpy(cov, bilevel, (SIZE_T)w * h);
                } else if (counts) {
                    memcpy(cov, counts, (SIZE_T)w * h);
                } else if (identity && cached && FontGetGlyphIndex(fi, index, GLYPH_PICTURE)->Coverage &&
                           !cached->Gray && cached->Width == w && cached->Height == h) {
                    memcpy(cov, cached->Coverage, (SIZE_T)w * h);
                } else {
                    params.shift_x = 0;
                    params.shift_y = 0;
                    int x0, y0, x1, y1;
                    if (mime_ttf_glyph_box_ex(&fi->Face->Ttf, index, &params, &x0, &y0, &x1, &y1) && x1 - x0 == w &&
                        y1 - y0 == h)
                        mime_ttf_render_glyph_ex(&fi->Face->Ttf, &FontAllocator, index, &params, cov, (int)w, (int)h,
                                                 (int)w);
                }
                UINT levels = kind == GGO_GRAY2_BITMAP ? 4 : kind == GGO_GRAY4_BITMAP ? 16 : 64;
                for (LONG y = 0; y < h; y++) {
                    PUCHAR dst = out + y * stride;
                    const UCHAR *src = cov + (SIZE_T)y * w;
                    for (LONG x = 0; x < w; x++) {
                        if (kind == GGO_BITMAP) {
                            if (src[x] >= 128)
                                dst[x >> 3] |= (UCHAR)(0x80 >> (x & 7));
                        } else {
                            dst[x] = counts ? src[x] : (UCHAR)((src[x] * levels + 127) / 255);
                        }
                    }
                }
            } else {
                result = GDI_ERROR;
            }
            W32Free(cov);
        }
    }
    W32Free(bilevel);
    W32Free(counts);
    if (have_outline)
        outline_free(&o);
    UserLeave();
    if (result != GDI_ERROR && user_gm && !NT_SUCCESS(MimeCopyToUser(user_gm, &gm, sizeof(gm))))
        result = GDI_ERROR;
    if (result != GDI_ERROR && out && !NT_SUCCESS(MimeCopyToUser(user_buffer, out, needed)))
        result = GDI_ERROR;
    W32Free(out);
    return result;
}

/* ------------------------------------------------------------------ enumeration */

typedef struct CHARSET_INFO {
    UCHAR Charset;
    UCHAR Bit; /* fsCsb[0] bit. */
    PCWSTR Script;
} CHARSET_INFO;

/* the charsets in the order EnumFontFamiliesEx lists those of a face. */
static const CHARSET_INFO g_charsets[] = {
    {ANSI_CHARSET, 0, L"Western"},         {SHIFTJIS_CHARSET, 17, L"Japanese"},
    {HANGUL_CHARSET, 19, L"Hangul"},       {JOHAB_CHARSET, 21, L"Johab"},
    {GB2312_CHARSET, 18, L"CHINESE_GB2312"}, {CHINESEBIG5_CHARSET, 20, L"CHINESE_BIG5"},
    {HEBREW_CHARSET, 5, L"Hebrew"},        {ARABIC_CHARSET, 6, L"Arabic"},
    {GREEK_CHARSET, 3, L"Greek"},          {TURKISH_CHARSET, 4, L"Turkish"},
    {BALTIC_CHARSET, 7, L"Baltic"},        {EASTEUROPE_CHARSET, 1, L"Central European"},
    {RUSSIAN_CHARSET, 2, L"Cyrillic"},     {THAI_CHARSET, 16, L"Thai"},
    {VIETNAMESE_CHARSET, 8, L"Vietnamese"}, {SYMBOL_CHARSET, 31, L"Symbol"},
};

/* a TrueType face has the OEM charset of code page 437, listed only when it is asked for. */
static const CHARSET_INFO g_oem_charset = {OEM_CHARSET, 63, L"OEM/DOS"};

static BOOLEAN face_has_charset(FONT_FACE *f, const CHARSET_INFO *c)
{
    if (f->Raster)
        return f->Fnt.CharSet == c->Charset;
    return c->Bit < 32 ? (f->Signature.fsCsb[0] & (1u << c->Bit)) != 0
                       : (f->Signature.fsCsb[1] & (1u << (c->Bit - 32))) != 0;
}

/* the index-th charset of a face that a request for wanted takes, null past the last. */
static const CHARSET_INFO *face_charset_at(FONT_FACE *f, ULONG wanted, ULONG index)
{
    if (wanted == OEM_CHARSET || (f->Raster && f->Fnt.CharSet == OEM_CHARSET))
        return (wanted == OEM_CHARSET || wanted == DEFAULT_CHARSET) && face_has_charset(f, &g_oem_charset) && !index
                   ? &g_oem_charset
                   : nullptr;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_charsets); i++) {
        const CHARSET_INFO *c = &g_charsets[i];
        if ((wanted != DEFAULT_CHARSET && wanted != c->Charset) || !face_has_charset(f, c))
            continue;
        if (!index--)
            return c;
    }
    return nullptr;
}

static const CHARSET_INFO *face_charset(FONT_FACE *f, ULONG wanted)
{
    return face_charset_at(f, wanted, 0);
}

static const CHARSET_INFO *charset_info(UCHAR charset)
{
    if (charset == OEM_CHARSET)
        return &g_oem_charset;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_charsets); i++)
        if (g_charsets[i].Charset == charset)
            return &g_charsets[i];
    return &g_charsets[0];
}

/* a raster face is listed at its own size, with the metrics of its header. */
static void raster_record(FONT_FACE *f, const CHARSET_INFO *cs, MIME_FONT_ENUM_RECORD *r)
{
    const FNT_INFO *fnt = &f->Fnt;
    NEWTEXTMETRICW *tm = &r->Metrics.ntmTm;
    tm->tmHeight = fnt->PixHeight;
    tm->tmAscent = fnt->Ascent;
    tm->tmDescent = fnt->PixHeight - fnt->Ascent;
    tm->tmInternalLeading = fnt->InternalLeading;
    tm->tmExternalLeading = fnt->ExternalLeading;
    tm->tmAveCharWidth = fnt->AvgWidth;
    tm->tmMaxCharWidth = fnt->MaxWidth;
    tm->tmWeight = f->Weight;
    tm->tmDigitizedAspectX = fnt->HorizRes;
    tm->tmDigitizedAspectY = fnt->VertRes;
    tm->tmFirstChar = f->FirstChar;
    tm->tmLastChar = f->LastChar;
    tm->tmDefaultChar = f->DefaultChar;
    tm->tmBreakChar = f->BreakChar;
    tm->tmItalic = f->Italic ? 255 : 0;
    tm->tmPitchAndFamily = fnt->PitchAndFamily;
    tm->tmCharSet = cs->Charset;
    tm->ntmFlags = (f->Weight >= FW_SEMIBOLD ? NTM_BOLD : 0) | (f->Italic ? NTM_ITALIC : 0);
    if (!tm->ntmFlags)
        tm->ntmFlags = NTM_REGULAR;
    tm->ntmCellHeight = fnt->PixHeight;
    tm->ntmAvgWidth = fnt->AvgWidth;
    LOGFONTW *lf = &r->Font.elfLogFont;
    lf->lfHeight = fnt->PixHeight;
    lf->lfWidth = fnt->AvgWidth;
    lf->lfWeight = f->Weight;
    lf->lfItalic = f->Italic;
    lf->lfCharSet = cs->Charset;
    lf->lfOutPrecision = 1; /* OUT_STRING_PRECIS */
    lf->lfClipPrecision = 2; /* CLIP_STROKE_PRECIS */
    lf->lfQuality = DRAFT_QUALITY;
    lf->lfPitchAndFamily = (f->Fixed ? FIXED_PITCH : VARIABLE_PITCH) | f->PitchFamily;
    wcscpy(lf->lfFaceName, f->Family);
    wcscpy(r->Font.elfFullName, f->FullName);
    wcscpy(r->Font.elfStyle, f->Style);
    wcscpy(r->Font.elfScript, cs->Script);
    r->Type = RASTER_FONTTYPE;
}

static LONG scale_round(LONG v, LONG em)
{
    return W32MulDiv(v, 32, em);
}

/*
 * a TrueType face is listed at 32 pixels to the em, from the registration data without loading the file: the ascent
 * and descent of the VDMX table when it has that size, the width of the bounding box and the characters of the cmap.
 */
static void enum_record(FONT_FACE *f, const CHARSET_INFO *cs, MIME_FONT_ENUM_RECORD *r)
{
    memset(r, 0, sizeof(*r));
    if (f->Raster) {
        raster_record(f, cs, r);
        return;
    }
    LONG em = f->UnitsPerEm ? f->UnitsPerEm : 2048;
    LONG ascent = f->EnumAscent >= 0 ? f->EnumAscent : scale_round(f->WinAscent, em);
    LONG descent = f->EnumDescent >= 0 ? f->EnumDescent : scale_round(f->WinDescent, em);
    NEWTEXTMETRICW *tm = &r->Metrics.ntmTm;
    tm->tmHeight = ascent + descent;
    tm->tmAscent = ascent;
    tm->tmDescent = descent;
    tm->tmInternalLeading = W32Max(0, tm->tmHeight - 32);
    tm->tmExternalLeading = scale_round(f->LineGap, em);
    tm->tmAveCharWidth = scale_round(f->AvgWidth, em);
    tm->tmMaxCharWidth = scale_round(f->XMax - f->XMin, em);
    tm->tmWeight = f->Weight;
    tm->tmDigitizedAspectX = 96;
    tm->tmDigitizedAspectY = 96;
    if (f->Symbol) {
        tm->tmFirstChar = 0;
        tm->tmLastChar = 0xF0FF;
        tm->tmDefaultChar = 0x1F;
        tm->tmBreakChar = 0x20;
    } else if (f->CharsKnown) {
        tm->tmFirstChar = f->FirstChar;
        tm->tmLastChar = f->LastChar;
        tm->tmDefaultChar = f->DefaultChar;
        tm->tmBreakChar = f->BreakChar;
    } else {
        WCHAR first = f->CmapFirst, brk = first < 2 ? 2 : first;
        tm->tmFirstChar = first;
        tm->tmLastChar = f->CmapLast ? f->CmapLast : 0xFFFC;
        tm->tmDefaultChar = (WCHAR)(brk - 1);
        tm->tmBreakChar = brk;
    }
    tm->tmItalic = f->Italic ? 255 : 0;
    tm->tmPitchAndFamily =
        (f->Fixed ? 0 : TMPF_FIXED_PITCH) | TMPF_VECTOR | (f->Postscript ? TMPF_DEVICE : TMPF_TRUETYPE) | f->PitchFamily;
    tm->tmCharSet = cs->Charset;
    tm->ntmFlags = (f->Weight >= FW_SEMIBOLD ? NTM_BOLD : 0) | (f->Italic ? NTM_ITALIC : 0);
    if (!tm->ntmFlags)
        tm->ntmFlags = NTM_REGULAR;
    /* a signed face is taken for an OpenType one with TrueType outlines, a CFF one is OpenType anyway. */
    if (f->Postscript)
        tm->ntmFlags |= 0x20000 /* NTM_PS_OPENTYPE */ | (f->Signed ? 0x200000 /* NTM_DSIG */ : 0);
    else if (f->Signed)
        tm->ntmFlags |= 0x200000 /* NTM_DSIG */ | 0x40000 /* NTM_TT_OPENTYPE */;
    tm->ntmSizeEM = (UINT)em;
    tm->ntmCellHeight = (UINT)(f->WinAscent + f->WinDescent);
    tm->ntmAvgWidth = (UINT)f->AvgWidth;
    r->Metrics.ntmFontSig = f->Signature;
    LOGFONTW *lf = &r->Font.elfLogFont;
    lf->lfHeight = tm->tmHeight;
    lf->lfWidth = tm->tmAveCharWidth;
    lf->lfWeight = f->Weight;
    lf->lfItalic = f->Italic;
    lf->lfCharSet = cs->Charset;
    lf->lfOutPrecision = 3; /* OUT_STROKE_PRECIS */
    lf->lfClipPrecision = 2; /* CLIP_STROKE_PRECIS */
    lf->lfQuality = DRAFT_QUALITY;
    lf->lfPitchAndFamily = (f->Fixed ? FIXED_PITCH : VARIABLE_PITCH) | f->PitchFamily;
    wcscpy(lf->lfFaceName, f->Family);
    wcscpy(r->Font.elfFullName, f->FullName);
    wcscpy(r->Font.elfStyle, f->Style);
    wcscpy(r->Font.elfScript, cs->Script);
    r->Type = f->Postscript ? DEVICE_FONTTYPE : TRUETYPE_FONTTYPE;
}

/* how far a face is from the regular style, to pick one face per family. */
static LONG regular_distance(FONT_FACE *f)
{
    return (f->Weight > FW_NORMAL ? f->Weight - FW_NORMAL : FW_NORMAL - f->Weight) + (f->Italic ? 1000 : 0);
}

/*
 * the ENUMFONTDATAW records gdi32full walks in EnumFontsInternalW, as cjCopyFontDataW of win32kfull writes
 * them: the size of the record, where its NTMW_INTERNAL is, the font type, the ENUMLOGFONTEXDVW with a design vector
 * of no axes, then the TMDIFF of the ansi characters, the ENUMTEXTMETRICW and an axes list of none. the callback
 * gets the logical font at 12 and the metrics 8 bytes into the NTMW_INTERNAL.
 */
#define EFD_LOGFONT 12
#define EFD_DESIGN_VECTOR 360
#define EFD_NTMI 368
#define EFD_METRICS (EFD_NTMI + 8)
#define EFD_AXES (EFD_METRICS + 100)
#define EFD_SIZE (EFD_AXES + 8)
#define STAMP_DESIGNVECTOR 0x08007664u
#define STAMP_AXESLIST 0x08006561u

static void enum_data(const MIME_FONT_ENUM_RECORD *r, const FONT_FACE *f, PUCHAR out)
{
    memset(out, 0, EFD_SIZE);
    *(PULONG)out = EFD_SIZE;
    *(PULONG)(out + 4) = EFD_NTMI;
    *(PULONG)(out + 8) = r->Type;
    memcpy(out + EFD_LOGFONT, &r->Font, sizeof(ENUMLOGFONTEXW));
    *(PULONG)(out + EFD_DESIGN_VECTOR) = STAMP_DESIGNVECTOR;
    const NEWTEXTMETRICW *tm = &r->Metrics.ntmTm;
    PUCHAR diff = out + EFD_NTMI + 4;
    if (f->CharsKnown) {
        memcpy(diff, f->AnsiChars, 4);
    } else {
        diff[0] = (UCHAR)W32Min(0xFF, tm->tmFirstChar);
        diff[1] = (UCHAR)W32Min(0xFF, tm->tmLastChar);
        diff[2] = (UCHAR)W32Min(0xFF, tm->tmDefaultChar);
        diff[3] = (UCHAR)W32Min(0xFF, tm->tmBreakChar);
    }
    memcpy(out + EFD_METRICS, &r->Metrics, sizeof(NEWTEXTMETRICEXW));
    *(PULONG)(out + EFD_AXES) = STAMP_AXESLIST;
}

typedef struct ENUM_LIST {
    MIME_FONT_ENUM_RECORD *Records;
    FONT_FACE **Owners;
    ULONG Count, Capacity;
} ENUM_LIST;

static MIME_FONT_ENUM_RECORD *enum_add(ENUM_LIST *l, FONT_FACE *f)
{
    if (l->Count == l->Capacity) {
        ULONG capacity = l->Capacity ? l->Capacity * 2 : 64;
        MIME_FONT_ENUM_RECORD *records = W32Alloc(capacity * sizeof(MIME_FONT_ENUM_RECORD));
        FONT_FACE **owners = W32Alloc(capacity * sizeof(FONT_FACE *));
        if (!records || !owners) {
            W32Free(records);
            W32Free(owners);
            return nullptr;
        }
        if (l->Count) {
            memcpy(records, l->Records, l->Count * sizeof(MIME_FONT_ENUM_RECORD));
            memcpy(owners, l->Owners, l->Count * sizeof(FONT_FACE *));
        }
        W32Free(l->Records);
        W32Free(l->Owners);
        l->Records = records;
        l->Owners = owners;
        l->Capacity = capacity;
    }
    l->Owners[l->Count] = f;
    return &l->Records[l->Count++];
}

/* the face a family is listed by when no face is named: the one nearest regular, the first of those. */
static BOOLEAN family_representative(ULONG index)
{
    FONT_FACE *f = FontFaceAt(index);
    for (ULONG j = 0; j < FontFaceCount(); j++) {
        FONT_FACE *g = FontFaceAt(j);
        if (j == index || !FontFaceVisible(g) || g->File->Hidden || _wcsicmp(g->Family, f->Family) ||
            g->Raster != f->Raster)
            continue;
        LONG a = regular_distance(g), b = regular_distance(f);
        if (a < b || (a == b && j < index))
            return FALSE;
    }
    return TRUE;
}

/*
 * the records of a face. EnumFontFamiliesEx, type 3, lists a face in each of its charsets with the name of its script.
 * EnumFontFamilies and EnumFonts list it once, then again under each FontSubstitutes name that names a charset of it,
 * "Arial CE" for Arial in Central European, and give no script: cjCopyFontDataW writes it for type 3 only.
 */
static void enum_face(ENUM_LIST *l, FONT_FACE *f, ULONG type, ULONG charset)
{
    if (type == 3) {
        const CHARSET_INFO *cs;
        for (ULONG k = 0; (cs = face_charset_at(f, charset, k)) != nullptr; k++) {
            MIME_FONT_ENUM_RECORD *r = enum_add(l, f);
            if (r)
                enum_record(f, cs, r);
        }
        return;
    }
    const CHARSET_INFO *cs = face_charset(f, charset);
    if (!cs)
        return;
    MIME_FONT_ENUM_RECORD *r = enum_add(l, f);
    if (!r)
        return;
    enum_record(f, cs, r);
    r->Font.elfScript[0] = 0;
    MIME_FONT_ENUM_RECORD base = *r;
    PCWSTR alias;
    UCHAR alias_charset;
    for (ULONG k = 0; FontCharsetAlias(f->Family, k, &alias, &alias_charset); k++) {
        BOOLEAN seen = FALSE;
        for (ULONG j = 0; j < k && !seen; j++) {
            PCWSTR other;
            UCHAR other_charset;
            seen = FontCharsetAlias(f->Family, j, &other, &other_charset) && !_wcsicmp(other, alias);
        }
        if (seen || (alias_charset != ANSI_CHARSET && !face_has_charset(f, charset_info(alias_charset))))
            continue;
        if (!(r = enum_add(l, f)))
            return;
        *r = base;
        if (wcslen(alias) < LF_FACESIZE)
            wcscpy(r->Font.elfLogFont.lfFaceName, alias);
        r->Font.elfLogFont.lfCharSet = alias_charset;
        r->Metrics.ntmTm.tmCharSet = alias_charset;
    }
}

ULONG NTAPI NtGdiEnumFonts(HDC hdc, ULONG type, ULONG flags, ULONG face_chars, LPCWSTR user_face, ULONG charset,
                           ULONG *user_size, PVOID user_buffer)
{
    WCHAR face[LF_FACESIZE] = {};
    ULONG capacity = 0;
    /* gdi32 counts the end of the name, so a name of 31 characters comes as 32. */
    if (face_chars > LF_FACESIZE || !user_size || !NT_SUCCESS(MimeCopyFromUser(&capacity, user_size, sizeof(ULONG))))
        return 0;
    if (face_chars == LF_FACESIZE)
        face_chars--;
    if (face_chars && (!user_face || !NT_SUCCESS(MimeCopyFromUser(face, user_face, face_chars * sizeof(WCHAR)))))
        return 0;
    face[face_chars] = 0;
    UserEnter();
    ENUM_LIST list = {};
    ULONG total = FontFaceCount();
    for (ULONG i = 0; i < total; i++) {
        FONT_FACE *f = FontFaceAt(i);
        if (!FontFaceVisible(f) || f->File->Hidden)
            continue;
        if (face[0] ? _wcsicmp(f->Family, face) != 0 : !family_representative(i))
            continue;
        enum_face(&list, f, type, charset);
    }
    ULONG count = list.Count, size = count * EFD_SIZE;
    PUCHAR data = size ? W32Alloc(size) : nullptr;
    for (ULONG i = 0; data && i < count; i++)
        enum_data(&list.Records[i], list.Owners[i], data + (SIZE_T)i * EFD_SIZE);
    UserLeave();
    BOOLEAN ok = data || !size;
    if (ok && user_buffer && capacity >= size && size)
        ok = NT_SUCCESS(MimeCopyToUser(user_buffer, data, size));
    if (ok)
        ok = NT_SUCCESS(MimeCopyToUser(user_size, &size, sizeof(size)));
    W32Free(list.Records);
    W32Free(list.Owners);
    W32Free(data);
    (void)hdc;
    (void)flags;
    return ok ? count : 0;
}

/* ------------------------------------------------------------------ fonts added at run time */

#define FR_PRIVATE_FLAG 0x10
#define FR_NOT_ENUM_FLAG 0x20

/*
 * the cookie of the public table of fonts, as win32kfull keeps it: it starts at 0 and goes up each time a file is
 * added to the table or taken out of it after the fonts of the start, and gdi32full compares it around AddFontResource
 * and RemoveFontResource to tell DirectWrite. private and memory fonts are in another table and do not move it.
 */
static ULONG g_public_cookie;

ULONG NTAPI NtGdiGetPublicFontTableChangeCookie(void)
{
    return __atomic_load_n(&g_public_cookie, __ATOMIC_ACQUIRE);
}

/* AddFontResource takes a single nt path here, gdi32 converts the dos name. */
static PWSTR capture_path(LPCWSTR user, ULONG chars)
{
    if (!user || !chars || chars >= MAX_PATH)
        return nullptr;
    PWSTR path = W32Alloc((chars + 1) * sizeof(WCHAR));
    if (path && !NT_SUCCESS(MimeCopyFromUser(path, user, chars * sizeof(WCHAR)))) {
        W32Free(path);
        return nullptr;
    }
    if (path)
        path[chars] = 0;
    return path;
}

int NTAPI NtGdiAddFontResourceW(LPCWSTR files, ULONG chars, ULONG files_count, ULONG flags, DWORD tid, PVOID dv)
{
    PWSTR path = capture_path(files, chars);
    if (!path)
        return 0;
    UserEnter();
    HANDLE owner = (flags & FR_PRIVATE_FLAG) ? PsGetCurrentProcessId() : nullptr;
    int added = 0;
    /* a file added twice by the same owner is counted again without a second registration; it takes as many removes. */
    for (ULONG i = 0; i < FontFaceCount(); i++) {
        FONT_FACE *f = FontFaceAt(i);
        if (!f->File->Removed && f->File->OwnerPid == owner && !_wcsicmp(f->File->Path, path)) {
            added = (int)f->File->FaceCount;
            f->File->Loads = (f->File->Loads ? f->File->Loads : 1) + 1;
            break;
        }
    }
    if (!added) {
        ULONG first = FontFaceCount();
        added = (int)FontRegisterFile(path, owner, (flags & FR_NOT_ENUM_FLAG) != 0);
        if (added && first < FontFaceCount())
            FontFaceAt(first)->File->Loads = 1;
        if (added && !owner)
            __atomic_add_fetch(&g_public_cookie, 1, __ATOMIC_ACQ_REL);
    }
    UserLeave();
    W32Free(path);
    (void)files_count;
    (void)tid;
    (void)dv;
    return added;
}

BOOL NTAPI NtGdiRemoveFontResourceW(LPCWSTR files, ULONG chars, ULONG files_count, ULONG flags, DWORD tid, PVOID dv)
{
    PWSTR path = capture_path(files, chars);
    if (!path)
        return FALSE;
    UserEnter();
    HANDLE owner = (flags & FR_PRIVATE_FLAG) ? PsGetCurrentProcessId() : nullptr;
    BOOL found = FALSE, unlinked = FALSE;
    for (ULONG i = 0; i < FontFaceCount() && !found; i++) {
        FONT_FILE *file = FontFaceAt(i)->File;
        if (!file->Removed && !file->Memory && file->OwnerPid == owner && !_wcsicmp(file->Path, path)) {
            found = TRUE;
            if (file->Loads > 1) {
                file->Loads--;
            } else {
                file->Removed = TRUE;
                unlinked = TRUE;
            }
        }
    }
    if (unlinked && !owner)
        __atomic_add_fetch(&g_public_cookie, 1, __ATOMIC_ACQ_REL);
    UserLeave();
    W32Free(path);
    if (!found)
        W32SetLastError(ERROR_FILE_NOT_FOUND);
    (void)files_count;
    (void)tid;
    (void)dv;
    return found;
}

#define MAX_MEM_FONTS 256
static FONT_FILE *g_mem_fonts[MAX_MEM_FONTS];

HANDLE NTAPI NtGdiAddFontMemResourceEx(PVOID data, DWORD size, PVOID dv, ULONG dv_size, DWORD *user_count)
{
    if (!data || !size || size > 64 * 1024 * 1024 || !user_count) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    PUCHAR copy = W32Alloc(size);
    if (!copy) {
        W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return nullptr;
    }
    if (!NT_SUCCESS(MimeCopyFromUser(copy, data, size))) {
        W32Free(copy);
        W32SetLastError(ERROR_NOACCESS);
        return nullptr;
    }
    UserEnter();
    HANDLE handle = nullptr;
    FONT_FILE *file = nullptr;
    DWORD count = 0;
    ULONG slot = MAX_MEM_FONTS;
    for (ULONG i = 0; i < MAX_MEM_FONTS && slot == MAX_MEM_FONTS; i++)
        if (!g_mem_fonts[i])
            slot = i;
    if (slot < MAX_MEM_FONTS)
        count = FontRegisterMemory(copy, size, PsGetCurrentProcessId(), &file);
    if (file) {
        g_mem_fonts[slot] = file;
        /* the handle encodes the slot, and any nonzero value works for the caller. */
        handle = (HANDLE)(ULONG_PTR)(0x4D000000u | (slot + 1));
    }
    UserLeave();
    W32Free(copy);
    if (!handle) {
        W32SetLastError(ERROR_INVALID_DATA);
        return nullptr;
    }
    MimeCopyToUser(user_count, &count, sizeof(count));
    (void)dv;
    (void)dv_size;
    return handle;
}

BOOL NTAPI NtGdiRemoveFontMemResourceEx(HANDLE handle)
{
    ULONG_PTR v = (ULONG_PTR)handle;
    ULONG slot = (ULONG)(v & 0xFFFF) - 1;
    if ((v & 0xFF000000u) != 0x4D000000u || slot >= MAX_MEM_FONTS)
        return FALSE;
    UserEnter();
    FONT_FILE *file = g_mem_fonts[slot];
    BOOL ok = file && file->OwnerPid == PsGetCurrentProcessId() && !file->Removed;
    if (ok) {
        file->Removed = TRUE;
        g_mem_fonts[slot] = nullptr;
    }
    UserLeave();
    return ok;
}

typedef struct GDI_WIDTHDATA {
  USHORT sOverhang;
  USHORT sHeight;
  USHORT sCharInc;
  USHORT sBreak;
  BYTE iFirst;
  BYTE iLast;
  BYTE iBreak;
  BYTE iDefault;
  USHORT sDBCSInc;
  USHORT sDefaultInc;
} GDI_WIDTHDATA;

MIME_STATIC_ASSERT(sizeof(GDI_WIDTHDATA) == 16, "GDI_WIDTHDATA size");

typedef struct GDI_EXTTEXTMETRIC {
  SHORT etmSize;
  SHORT etmPointSize;
  SHORT etmOrientation;
  SHORT etmMasterHeight;
  SHORT etmMinScale;
  SHORT etmMaxScale;
  SHORT etmMasterUnits;
  SHORT etmCapHeight;
  SHORT etmXHeight;
  SHORT etmLowerCaseAscent;
  SHORT etmLowerCaseDescent;
  SHORT etmSlant;
  SHORT etmSuperScript;
  SHORT etmSubScript;
  SHORT etmSuperScriptSize;
  SHORT etmSubScriptSize;
  SHORT etmUnderlineOffset;
  SHORT etmUnderlineWidth;
  SHORT etmDoubleUpperUnderlineOffset;
  SHORT etmDoubleLowerUnderlineOffset;
  SHORT etmDoubleUpperUnderlineWidth;
  SHORT etmDoubleLowerUnderlineWidth;
  SHORT etmStrikeOutOffset;
  SHORT etmStrikeOutWidth;
  WORD etmNKernPairs;
  WORD etmNKernTracks;
} GDI_EXTTEXTMETRIC;

MIME_STATIC_ASSERT(sizeof(GDI_EXTTEXTMETRIC) == 52, "GDI_EXTTEXTMETRIC size");

typedef struct GDI_UNIVERSAL_FONT_ID {
  ULONG CheckSum;
  ULONG Index;
} GDI_UNIVERSAL_FONT_ID;

typedef struct GDI_FONT_FILE_INFO {
  LARGE_INTEGER FileSize;
  LARGE_INTEGER LastWriteTime;
} GDI_FONT_FILE_INFO;

static ULONG g_font_enum_type;

ULONG NTAPI NtGdiGetWidthTable(HDC hdc, ULONG cSpecial, const WCHAR *user_wc,
                               ULONG cwc, USHORT *user_widths,
                               PVOID user_wdata, ULONG *user_fl)
{
  (void)cSpecial;
  if (!cwc || cwc > 65536 || !user_wc || !user_widths) {
    return (ULONG)-1;
  }

  WCHAR *wcs = W32Alloc((SIZE_T)cwc * sizeof(WCHAR));
  USHORT *widths = W32Alloc((SIZE_T)cwc * sizeof(USHORT));
  if (!wcs || !widths) {
    W32Free(wcs);
    W32Free(widths);
    return (ULONG)-1;
  }

  if (!NT_SUCCESS(MimeCopyFromUser(wcs, user_wc,
                                   (SIZE_T)cwc * sizeof(WCHAR)))) {
    W32Free(wcs);
    W32Free(widths);
    return (ULONG)-1;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
  GDI_WIDTHDATA wd;
  memset(&wd, 0, sizeof(wd));
  ULONG result = (ULONG)-1;
  if (fi) {
    for (ULONG i = 0; i < cwc; i++) {
      USHORT gi = FontGlyphIndex(fi, wcs[i]);
      LONG adv = FontGlyphAdvance(fi, gi);
      if (adv < 0) {
        adv = 0;
      }
      else if (adv > 0xFFFF) {
        adv = 0xFFFF;
      }

      widths[i] = (USHORT)adv;
    }

    const UCHAR *ansi = FontAnsiChars(fi);
    wd.sOverhang = (USHORT)fi->Metrics.tmOverhang;
    wd.sHeight = (USHORT)fi->Metrics.tmHeight;
    wd.sCharInc = fi->Face->Fixed ? (USHORT)fi->Metrics.tmAveCharWidth : 0;
    USHORT brk_gi = FontGlyphIndex(fi, fi->Face->BreakChar);
    USHORT def_gi = FontGlyphIndex(fi, fi->Face->DefaultChar);
    wd.sBreak = (USHORT)FontGlyphAdvance(fi, brk_gi);
    wd.iFirst = ansi[0];
    wd.iLast = ansi[1];
    wd.iDefault = ansi[2];
    wd.iBreak = ansi[3];
    wd.sDefaultInc = (USHORT)FontGlyphAdvance(fi, def_gi);
    wd.sDBCSInc = (USHORT)fi->Metrics.tmMaxCharWidth;
    result = cwc;
  }

  UserLeave();

  if (result != (ULONG)-1) {
    if (!NT_SUCCESS(MimeCopyToUser(user_widths, widths,
                                   (SIZE_T)cwc * sizeof(USHORT)))) {
      result = (ULONG)-1;
    }
    else if (user_wdata &&
             !NT_SUCCESS(MimeCopyToUser(user_wdata, &wd, sizeof(wd)))) {
      result = (ULONG)-1;
    }
    else if (user_fl) {
      ULONG fl = 0;
      if (!NT_SUCCESS(MimeCopyToUser(user_fl, &fl, sizeof(fl)))) {
        result = (ULONG)-1;
      }
    }
  }

  W32Free(wcs);
  W32Free(widths);
  return result;
}

ULONG NTAPI NtGdiSetFontEnumeration(ULONG type)
{
  return __atomic_exchange_n(&g_font_enum_type, type, __ATOMIC_ACQ_REL);
}

BOOL NTAPI NtGdiSetFontXform(HDC hdc, DWORD x_scale, DWORD y_scale)
{
  (void)x_scale;
  (void)y_scale;
  UserEnter();
  DC *dc = DcLookup(hdc);
  UserLeave();
  if (!dc) {
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  return TRUE;
}

DWORD NTAPI NtGdiGetGlyphIndicesWInternal(HDC hdc, LPCWSTR user_text,
                                          int count, LPWORD user_indices,
                                          DWORD flags, BOOL subset)
{
  (void)subset;
  return NtGdiGetGlyphIndicesW(hdc, user_text, count, user_indices, flags);
}

static FONT_FACE *find_face_by_file_id(ULONG id, ULONG face_idx)
{
  ULONG total = FontFaceCount();
  for (ULONG i = 0; i < total; i++) {
    FONT_FACE *f = FontFaceAt(i);
    if (FontFaceId(f) == id && (!face_idx || f->FaceIndex == face_idx)) {
      return f;
    }
  }

  if (id > 0 && id - 1 < total) {
    return FontFaceAt(id - 1);
  }

  return nullptr;
}

BOOL NTAPI NtGdiGetFontResourceInfoInternalW(LPCWSTR user_files, ULONG chars,
                                             ULONG files_count, UINT cj_buf,
                                             DWORD *user_bytes, PVOID user_buf,
                                             DWORD type)
{
  (void)files_count;
  if (!user_bytes) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  PWSTR path = capture_path(user_files, chars);
  if (!path) {
    return FALSE;
  }

  UserEnter();
  FONT_FILE *file = nullptr;
  ULONG total = FontFaceCount();
  for (ULONG i = 0; i < total; i++) {
    FONT_FACE *f = FontFaceAt(i);
    if (!f->File->Memory && !_wcsicmp(f->File->Path, path)) {
      file = f->File;
      break;
    }
  }

  DWORD needed = 0;
  PUCHAR out = nullptr;
  BOOL ok = FALSE;
  if (file) {
    if (type == 0) {
      needed = sizeof(DWORD);
      out = W32Alloc(needed);
      if (out) {
        *(DWORD *)out = file->FaceCount;
        ok = TRUE;
      }
    }
    else if (type == 1) {
      FONT_FACE *first = FontFaceAt(file->FirstFace);
      SIZE_T len = wcslen(first->FullName[0] ? first->FullName : first->Family);
      needed = (DWORD)((len + 1) * sizeof(WCHAR));
      out = W32Alloc(needed);
      if (out) {
        memcpy(out, first->FullName[0] ? first->FullName : first->Family,
               needed);
        ok = TRUE;
      }
    }
    else if (type == 2) {
      needed = file->FaceCount * (ULONG)sizeof(LOGFONTW);
      out = needed ? W32Alloc(needed) : nullptr;
      if (out) {
        LOGFONTW *lfs = (LOGFONTW *)out;
        for (ULONG k = 0; k < file->FaceCount; k++) {
          FONT_FACE *f = FontFaceAt(file->FirstFace + k);
          memset(&lfs[k], 0, sizeof(LOGFONTW));
          lfs[k].lfWeight = f->Weight;
          lfs[k].lfItalic = f->Italic ? 1 : 0;
          lfs[k].lfCharSet = DEFAULT_CHARSET;
          lfs[k].lfPitchAndFamily = f->PitchFamily;
          wcscpy(lfs[k].lfFaceName, f->Family);
        }

        ok = TRUE;
      }
    }
    else if (type == 3) {
      FONT_FACE *first = FontFaceAt(file->FirstFace);
      needed = sizeof(BOOL);
      out = W32Alloc(needed);
      if (out) {
        *(BOOL *)out = first->Raster ? FALSE : TRUE;
        ok = TRUE;
      }
    }
    else if (type == 4) {
      SIZE_T len = wcslen(file->Path);
      needed = (DWORD)((len + 1) * sizeof(WCHAR));
      out = W32Alloc(needed);
      if (out) {
        memcpy(out, file->Path, needed);
        ok = TRUE;
      }
    }
    else if (type == 5) {
      needed = sizeof(BOOL);
      out = W32Alloc(needed);
      if (out) {
        *(BOOL *)out = file->Removed ? TRUE : FALSE;
        ok = TRUE;
      }
    }
  }

  UserLeave();
  W32Free(path);

  if (ok) {
    if (!NT_SUCCESS(MimeCopyToUser(user_bytes, &needed, sizeof(needed)))) {
      ok = FALSE;
    }
    else if (user_buf) {
      if (cj_buf < needed) {
        W32SetLastError(ERROR_INSUFFICIENT_BUFFER);
        ok = FALSE;
      }
      else if (needed && !NT_SUCCESS(MimeCopyToUser(user_buf, out, needed))) {
        ok = FALSE;
      }
    }
  }

  W32Free(out);
  return ok;
}

BOOL NTAPI NtGdiGetFontFileInfo(ULONG iFile, ULONG ulFontIndex, PVOID user_buf,
                                SIZE_T cj_buf, SIZE_T *user_needed)
{
  UserEnter();
  FONT_FACE *f = find_face_by_file_id(iFile, ulFontIndex);
  SIZE_T needed = 0;
  PUCHAR out = nullptr;
  if (f && f->File) {
    FontLoadFace(f);
    SIZE_T path_bytes = (wcslen(f->File->Path) + 1) * sizeof(WCHAR);
    needed = sizeof(GDI_FONT_FILE_INFO) + path_bytes;
    out = W32Alloc(needed);
    if (out) {
      GDI_FONT_FILE_INFO *info = (GDI_FONT_FILE_INFO *)out;
      info->FileSize.QuadPart = (LONGLONG)f->File->Size;
      info->LastWriteTime.QuadPart = 0;
      memcpy(out + sizeof(GDI_FONT_FILE_INFO), f->File->Path, path_bytes);
    }
  }

  UserLeave();

  if (!out) {
    return FALSE;
  }

  if (user_needed &&
      !NT_SUCCESS(MimeCopyToUser(user_needed, &needed, sizeof(needed)))) {
    W32Free(out);
    return FALSE;
  }

  if (!user_buf || cj_buf < needed) {
    W32SetLastError(ERROR_INSUFFICIENT_BUFFER);
    W32Free(out);
    return FALSE;
  }

  BOOL ok = NT_SUCCESS(MimeCopyToUser(user_buf, out, needed)) ? TRUE : FALSE;
  W32Free(out);
  return ok;
}

BOOL NTAPI NtGdiGetFontFileData(ULONG iFile, ULONG ulFontIndex,
                                ULONGLONG *user_offset, PVOID user_buf,
                                SIZE_T cj_buf)
{
  if (!user_offset || !user_buf || !cj_buf || cj_buf > 64 * 1024 * 1024) {
    return FALSE;
  }

  ULONGLONG offset = 0;
  if (!NT_SUCCESS(MimeCopyFromUser(&offset, user_offset, sizeof(offset)))) {
    return FALSE;
  }

  PUCHAR copy = W32Alloc(cj_buf);
  if (!copy) {
    return FALSE;
  }

  UserEnter();
  FONT_FACE *f = find_face_by_file_id(iFile, ulFontIndex);
  BOOL ok = FALSE;
  if (f && FontLoadFace(f) && f->File->Data && offset <= f->File->Size &&
      cj_buf <= f->File->Size - (SIZE_T)offset) {
    memcpy(copy, f->File->Data + (SIZE_T)offset, cj_buf);
    ok = TRUE;
  }

  UserLeave();
  if (ok && !NT_SUCCESS(MimeCopyToUser(user_buf, copy, cj_buf))) {
    ok = FALSE;
  }

  W32Free(copy);
  return ok;
}

BOOL NTAPI NtGdiGetETM(HDC hdc, PVOID user_etm)
{
  if (!user_etm) {
    return FALSE;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
  GDI_EXTTEXTMETRIC etm;
  memset(&etm, 0, sizeof(etm));
  BOOL ok = fi != nullptr;
  if (fi) {
    LONG em = fi->EmPixels ? fi->EmPixels : 16;
    USHORT upem = fi->Face->UnitsPerEm ? fi->Face->UnitsPerEm : 2048;
    etm.etmSize = sizeof(GDI_EXTTEXTMETRIC);
    etm.etmPointSize = (SHORT)(em * 20);
    etm.etmOrientation = 0;
    etm.etmMasterHeight = (SHORT)upem;
    etm.etmMinScale = 1;
    etm.etmMaxScale = 16384;
    etm.etmMasterUnits = (SHORT)upem;
    etm.etmCapHeight = (SHORT)(fi->Metrics.tmAscent * 7 / 10);
    etm.etmXHeight = (SHORT)(fi->Metrics.tmAscent / 2);
    etm.etmLowerCaseAscent = (SHORT)fi->Metrics.tmAscent;
    etm.etmLowerCaseDescent = (SHORT)(-fi->Metrics.tmDescent);
    etm.etmSlant = fi->Italic ? -200 : 0;
    etm.etmSuperScript = (SHORT)(-(em / 2));
    etm.etmSubScript = (SHORT)(em / 4);
    etm.etmSuperScriptSize = (SHORT)(em * 2 / 3);
    etm.etmSubScriptSize = (SHORT)(em * 2 / 3);
    etm.etmUnderlineOffset = (SHORT)(-fi->UnderlinePos);
    etm.etmUnderlineWidth = (SHORT)(fi->UnderlineSize ? fi->UnderlineSize : 1);
    etm.etmDoubleUpperUnderlineOffset = etm.etmUnderlineOffset;
    etm.etmDoubleLowerUnderlineOffset = (SHORT)(etm.etmUnderlineOffset - 2);
    etm.etmDoubleUpperUnderlineWidth = etm.etmUnderlineWidth;
    etm.etmDoubleLowerUnderlineWidth = etm.etmUnderlineWidth;
    etm.etmStrikeOutOffset = (SHORT)(-fi->StrikeoutPos);
    etm.etmStrikeOutWidth = etm.etmUnderlineWidth;
    etm.etmNKernPairs = 0;
    etm.etmNKernTracks = 0;
  }

  UserLeave();
  if (!ok) {
    return FALSE;
  }

  return NT_SUCCESS(MimeCopyToUser(user_etm, &etm, sizeof(etm))) ? TRUE : FALSE;
}

LONG NTAPI NtGdiQueryFonts(PVOID user_ufi, ULONG count,
                           LARGE_INTEGER *user_timestamp)
{
  UserEnter();
  ULONG total = FontFaceCount();
  ULONG visible = 0;
  for (ULONG i = 0; i < total; i++) {
    FONT_FACE *f = FontFaceAt(i);
    if (FontFaceVisible(f) && !f->File->Hidden) {
      visible++;
    }
  }

  ULONG write_n = (user_ufi && count) ? (count < visible ? count : visible) : 0;
  GDI_UNIVERSAL_FONT_ID *ufis =
      write_n ? W32Alloc((SIZE_T)write_n * sizeof(GDI_UNIVERSAL_FONT_ID))
              : nullptr;
  if (ufis) {
    ULONG idx = 0;
    for (ULONG i = 0; i < total && idx < write_n; i++) {
      FONT_FACE *f = FontFaceAt(i);
      if (FontFaceVisible(f) && !f->File->Hidden) {
        ufis[idx].CheckSum = FontFaceId(f);
        ufis[idx].Index = f->FaceIndex;
        idx++;
      }
    }
  }

  UserLeave();

  if (write_n) {
    if (!ufis ||
        !NT_SUCCESS(MimeCopyToUser(
            user_ufi, ufis, (SIZE_T)write_n * sizeof(GDI_UNIVERSAL_FONT_ID)))) {
      W32Free(ufis);
      return -1;
    }

    W32Free(ufis);
  }

  if (user_timestamp) {
    LARGE_INTEGER ts;
    ULONG cookie = __atomic_load_n(&g_public_cookie, __ATOMIC_ACQUIRE);
    ts.QuadPart = (LONGLONG)cookie + 1;
    if (!NT_SUCCESS(MimeCopyToUser(user_timestamp, &ts, sizeof(ts)))) {
      return -1;
    }
  }

  return (LONG)visible;
}

NTSTATUS NTAPI NtGdiGetProcessSessionFonts(ULONG *user_cfonts,
                                           PVOID user_fonts,
                                           ULONG *user_cfiles,
                                           PVOID user_files, PVOID reserved)
{
  (void)user_fonts;
  (void)user_files;
  (void)reserved;
  HANDLE pid = PsGetCurrentProcessId();
  UserEnter();
  ULONG priv_faces = 0;
  ULONG priv_files = 0;
  ULONG total = FontFaceCount();
  for (ULONG i = 0; i < total; i++) {
    FONT_FACE *f = FontFaceAt(i);
    if (!f->File->Removed && f->File->OwnerPid == pid) {
      priv_faces++;
      if (f->File->FirstFace == i) {
        priv_files++;
      }
    }
  }

  UserLeave();
  if (user_cfonts &&
      !NT_SUCCESS(MimeCopyToUser(user_cfonts, &priv_faces,
                                 sizeof(priv_faces)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  if (user_cfiles &&
      !NT_SUCCESS(MimeCopyToUser(user_cfiles, &priv_files,
                                 sizeof(priv_files)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  return STATUS_SUCCESS;
}

BOOL NTAPI NtGdiAddInitialFonts(void)
{
  return TRUE;
}

BOOL NTAPI NtGdiWaitForTextReady(void)
{
  return TRUE;
}

#define MAX_DC_UFI_STATES 64
#define MAX_EUDC_LINKS 64

typedef struct DC_UFI_STATE {
  HDC Hdc;
  BOOLEAN HasForcedUfi;
  GDI_UNIVERSAL_FONT_ID ForcedUfi;
  ULONG LinkedCount;
  GDI_UNIVERSAL_FONT_ID LinkedUfis[FONT_LINKS];
  ULONG RemoteCount;
  GDI_UNIVERSAL_FONT_ID RemoteUfis[FONT_LINKS];
  PVOID EmbFontId;
} DC_UFI_STATE;

typedef struct EUDC_LINK_ENTRY {
  BOOLEAN Active;
  WCHAR BaseFace[LF_FACESIZE];
  WCHAR EudcPath[MAX_PATH];
  INT Priority;
  INT LinkType;
  ULONG Timestamp;
} EUDC_LINK_ENTRY;

typedef struct GDI_STRINGBITMAP {
  UINT uiWidth;
  UINT uiHeight;
  BYTE ajBits[1];
} GDI_STRINGBITMAP;

static DC_UFI_STATE g_dc_ufis[MAX_DC_UFI_STATES];
static EUDC_LINK_ENTRY g_eudc_links[MAX_EUDC_LINKS];
static volatile ULONG g_eudc_enabled;
static volatile ULONG g_eudc_timestamp = 1;

static DC_UFI_STATE *dc_ufi_get(HDC hdc, BOOLEAN create)
{
  for (ULONG i = 0; i < MAX_DC_UFI_STATES; i++) {
    if (g_dc_ufis[i].Hdc == hdc) {
      return &g_dc_ufis[i];
    }
  }

  if (!create) {
    return nullptr;
  }

  for (ULONG i = 0; i < MAX_DC_UFI_STATES; i++) {
    if (!g_dc_ufis[i].Hdc || !DcLookup(g_dc_ufis[i].Hdc)) {
      memset(&g_dc_ufis[i], 0, sizeof(g_dc_ufis[i]));
      g_dc_ufis[i].Hdc = hdc;
      return &g_dc_ufis[i];
    }
  }

  return nullptr;
}

BOOL NTAPI NtGdiAddEmbFontToDC(HDC hdc, PVOID *user_font_id)
{
  if (!user_font_id) {
    return FALSE;
  }

  PVOID font_id = nullptr;
  if (!NT_SUCCESS(MimeCopyFromUser(&font_id, user_font_id, sizeof(font_id)))) {
    return FALSE;
  }

  if (!font_id) {
    return FALSE;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  BOOL ok = dc != nullptr;
  if (ok) {
    DC_UFI_STATE *st = dc_ufi_get(hdc, TRUE);
    if (st) {
      st->EmbFontId = font_id;
    }
  }

  UserLeave();
  return ok;
}

HANDLE NTAPI NtGdiAddRemoteFontToDC(HDC hdc, PVOID user_buf, ULONG buf_size,
                                    GDI_UNIVERSAL_FONT_ID *user_ufi)
{
  if (!user_buf || !buf_size || buf_size > 64 * 1024 * 1024) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }

  GDI_UNIVERSAL_FONT_ID ufi = {0, 0};
  BOOLEAN has_ufi = FALSE;
  if (user_ufi) {
    if (!NT_SUCCESS(MimeCopyFromUser(&ufi, user_ufi, sizeof(ufi)))) {
      W32SetLastError(ERROR_NOACCESS);
      return nullptr;
    }

    has_ufi = TRUE;
  }

  PUCHAR copy = W32Alloc(buf_size);
  if (!copy) {
    W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return nullptr;
  }

  if (!NT_SUCCESS(MimeCopyFromUser(copy, user_buf, buf_size))) {
    W32Free(copy);
    W32SetLastError(ERROR_NOACCESS);
    return nullptr;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  HANDLE handle = nullptr;
  if (dc) {
    ULONG slot = MAX_MEM_FONTS;
    for (ULONG i = 0; i < MAX_MEM_FONTS; i++) {
      if (!g_mem_fonts[i]) {
        slot = i;
        break;
      }
    }

    FONT_FILE *file = nullptr;
    if (slot < MAX_MEM_FONTS) {
      FontRegisterMemory(copy, buf_size, PsGetCurrentProcessId(), &file);
    }

    if (file) {
      g_mem_fonts[slot] = file;
      handle = (HANDLE)(ULONG_PTR)(0x4D000000u | (slot + 1));
      DC_UFI_STATE *st = dc_ufi_get(hdc, TRUE);
      if (st && st->RemoteCount < FONT_LINKS) {
        if (!has_ufi && file->FaceCount) {
          FONT_FACE *f = FontFaceAt(file->FirstFace);
          ufi.CheckSum = FontFaceId(f);
          ufi.Index = f->FaceIndex;
        }

        st->RemoteUfis[st->RemoteCount++] = ufi;
      }
    }
  }

  UserLeave();
  W32Free(copy);
  return handle;
}

BOOL NTAPI NtGdiAddRemoteMMInstanceToDC(HDC hdc, PVOID user_dv, ULONG dv_size)
{
  if (!user_dv || dv_size < sizeof(GDI_UNIVERSAL_FONT_ID) || dv_size > 4096) {
    return FALSE;
  }

  GDI_UNIVERSAL_FONT_ID ufi;
  if (!NT_SUCCESS(MimeCopyFromUser(&ufi, user_dv, sizeof(ufi)))) {
    return FALSE;
  }

  BYTE tail = 0;
  if (!NT_SUCCESS(MimeCopyFromUser(&tail, (BYTE *)user_dv + dv_size - 1, 1))) {
    return FALSE;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  BOOL ok = dc != nullptr;
  if (ok) {
    DC_UFI_STATE *st = dc_ufi_get(hdc, TRUE);
    if (st && st->RemoteCount < FONT_LINKS) {
      st->RemoteUfis[st->RemoteCount++] = ufi;
    }
  }

  UserLeave();
  return ok;
}

BOOL NTAPI NtGdiChangeGhostFont(PVOID *user_font_id, BOOL load)
{
  if (!user_font_id) {
    return FALSE;
  }

  PVOID font_id = nullptr;
  if (!NT_SUCCESS(MimeCopyFromUser(&font_id, user_font_id, sizeof(font_id)))) {
    return FALSE;
  }

  if (!font_id) {
    return FALSE;
  }

  ULONG_PTR v = (ULONG_PTR)font_id;
  UserEnter();
  if ((v & 0xFF000000u) == 0x4D000000u) {
    ULONG slot = (ULONG)(v & 0xFFFFu) - 1u;
    if (slot < MAX_MEM_FONTS && g_mem_fonts[slot]) {
      g_mem_fonts[slot]->Hidden = load ? FALSE : TRUE;
    }
  }

  UserLeave();
  return TRUE;
}

BOOL NTAPI NtGdiEnableEudc(BOOL enable)
{
  __atomic_store_n(&g_eudc_enabled, enable ? 1u : 0u, __ATOMIC_RELEASE);
  return TRUE;
}

BOOL NTAPI NtGdiEudcLoadUnloadLink(LPCWSTR user_base_face, UINT base_chars,
                                   LPCWSTR user_eudc_path, UINT eudc_chars,
                                   INT priority, INT font_link_type, BOOL load)
{
  WCHAR base_face[LF_FACESIZE];
  memset(base_face, 0, sizeof(base_face));
  if (user_base_face && base_chars) {
    UINT n = base_chars < LF_FACESIZE - 1 ? base_chars : LF_FACESIZE - 1;
    if (!NT_SUCCESS(MimeCopyFromUser(base_face, user_base_face,
                                     (SIZE_T)n * sizeof(WCHAR)))) {
      return FALSE;
    }

    base_face[n] = 0;
  }

  PWSTR eudc_path = nullptr;
  if (user_eudc_path && eudc_chars) {
    eudc_path = capture_path(user_eudc_path, eudc_chars);
    if (!eudc_path) {
      return FALSE;
    }
  }
  else if (load) {
    return FALSE;
  }

  UserEnter();
  ULONG ts = __atomic_add_fetch(&g_eudc_timestamp, 1, __ATOMIC_RELEASE);
  BOOL ok = TRUE;
  if (load) {
    FontRegisterFile(eudc_path, nullptr, TRUE);
    EUDC_LINK_ENTRY *slot = nullptr;
    for (ULONG i = 0; i < MAX_EUDC_LINKS; i++) {
      if (g_eudc_links[i].Active &&
          !_wcsicmp(g_eudc_links[i].BaseFace, base_face) &&
          !_wcsicmp(g_eudc_links[i].EudcPath, eudc_path)) {
        slot = &g_eudc_links[i];
        break;
      }
    }

    if (!slot) {
      for (ULONG i = 0; i < MAX_EUDC_LINKS; i++) {
        if (!g_eudc_links[i].Active) {
          slot = &g_eudc_links[i];
          break;
        }
      }
    }

    if (slot) {
      slot->Active = TRUE;
      wcscpy(slot->BaseFace, base_face);
      SIZE_T plen = wcslen(eudc_path);
      if (plen >= MAX_PATH) {
        plen = MAX_PATH - 1;
      }

      memcpy(slot->EudcPath, eudc_path, plen * sizeof(WCHAR));
      slot->EudcPath[plen] = 0;
      slot->Priority = priority;
      slot->LinkType = font_link_type;
      slot->Timestamp = ts;
    }
    else {
      ok = FALSE;
    }
  }
  else {
    for (ULONG i = 0; i < MAX_EUDC_LINKS; i++) {
      if (!g_eudc_links[i].Active) {
        continue;
      }

      BOOLEAN match_base = !base_face[0] ||
                           !_wcsicmp(g_eudc_links[i].BaseFace, base_face);
      BOOLEAN match_path = !eudc_path ||
                           !_wcsicmp(g_eudc_links[i].EudcPath, eudc_path);
      if (match_base && match_path) {
        memset(&g_eudc_links[i], 0, sizeof(g_eudc_links[i]));
      }
    }
  }

  UserLeave();
  W32Free(eudc_path);
  return ok;
}

BOOL NTAPI NtGdiForceUFIMapping(HDC hdc, GDI_UNIVERSAL_FONT_ID *user_ufi)
{
  GDI_UNIVERSAL_FONT_ID ufi = {0, 0};
  BOOLEAN has_ufi = FALSE;
  if (user_ufi) {
    if (!NT_SUCCESS(MimeCopyFromUser(&ufi, user_ufi, sizeof(ufi)))) {
      return FALSE;
    }

    has_ufi = TRUE;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  BOOL ok = dc != nullptr;
  if (ok) {
    DC_UFI_STATE *st = dc_ufi_get(hdc, has_ufi);
    if (st) {
      st->HasForcedUfi = has_ufi;
      st->ForcedUfi = ufi;
    }
  }

  UserLeave();
  return ok;
}

BOOL NTAPI NtGdiGetUFI(HDC hdc, GDI_UNIVERSAL_FONT_ID *user_ufi, PVOID user_dv,
                       ULONG *user_dv_size, ULONG *user_checksum,
                       FLONG *user_fl)
{
  (void)user_dv;
  UserEnter();
  DC *dc = DcLookup(hdc);
  FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
  if (!fi) {
    UserLeave();
    return FALSE;
  }

  GDI_UNIVERSAL_FONT_ID ufi;
  DC_UFI_STATE *st = dc_ufi_get(hdc, FALSE);
  if (st && st->HasForcedUfi) {
    ufi = st->ForcedUfi;
  }
  else {
    ufi.CheckSum = FontFaceId(fi->Face);
    ufi.Index = fi->Face->FaceIndex;
  }

  UserLeave();
  if (user_ufi && !NT_SUCCESS(MimeCopyToUser(user_ufi, &ufi, sizeof(ufi)))) {
    return FALSE;
  }

  ULONG zero = 0;
  if (user_dv_size &&
      !NT_SUCCESS(MimeCopyToUser(user_dv_size, &zero, sizeof(zero)))) {
    return FALSE;
  }

  if (user_checksum &&
      !NT_SUCCESS(MimeCopyToUser(user_checksum, &ufi.CheckSum,
                                 sizeof(ufi.CheckSum)))) {
    return FALSE;
  }

  FLONG fl = 0;
  if (user_fl && !NT_SUCCESS(MimeCopyToUser(user_fl, &fl, sizeof(fl)))) {
    return FALSE;
  }

  return TRUE;
}

BOOL NTAPI NtGdiGetEmbUFI(HDC hdc, GDI_UNIVERSAL_FONT_ID *user_ufi,
                          PVOID user_dv, ULONG *user_dv_size,
                          ULONG *user_checksum, FLONG *user_fl,
                          PVOID *user_kernel_id)
{
  if (!NtGdiGetUFI(hdc, user_ufi, user_dv, user_dv_size, user_checksum,
                   user_fl)) {
    return FALSE;
  }

  if (user_kernel_id) {
    UserEnter();
    DC *dc = DcLookup(hdc);
    FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
    DC_UFI_STATE *st = dc ? dc_ufi_get(hdc, FALSE) : nullptr;
    PVOID kid = (st && st->EmbFontId) ? st->EmbFontId
                                      : (fi ? (PVOID)fi->Face : nullptr);
    UserLeave();
    if (!NT_SUCCESS(MimeCopyToUser(user_kernel_id, &kid, sizeof(kid)))) {
      return FALSE;
    }
  }

  return TRUE;
}

ULONG NTAPI NtGdiGetEmbedFonts(void)
{
  HANDLE pid = PsGetCurrentProcessId();
  UserEnter();
  ULONG count = 0;
  for (ULONG i = 0; i < MAX_MEM_FONTS; i++) {
    FONT_FILE *f = g_mem_fonts[i];
    if (f && !f->Removed && f->OwnerPid == pid) {
      count++;
    }
  }

  UserLeave();
  return count;
}

ULONG NTAPI NtGdiGetEudcTimeStampEx(LPWSTR user_base_face, ULONG base_chars,
                                    BOOL system_ts)
{
  if (system_ts || !user_base_face || !base_chars) {
    return __atomic_load_n(&g_eudc_timestamp, __ATOMIC_ACQUIRE);
  }

  WCHAR face[LF_FACESIZE];
  ULONG n = base_chars < LF_FACESIZE - 1 ? base_chars : LF_FACESIZE - 1;
  if (!NT_SUCCESS(MimeCopyFromUser(face, user_base_face,
                                   (SIZE_T)n * sizeof(WCHAR)))) {
    return 0;
  }

  face[n] = 0;
  UserEnter();
  ULONG ts = __atomic_load_n(&g_eudc_timestamp, __ATOMIC_ACQUIRE);
  for (ULONG i = 0; i < MAX_EUDC_LINKS; i++) {
    if (g_eudc_links[i].Active && !_wcsicmp(g_eudc_links[i].BaseFace, face)) {
      ts = g_eudc_links[i].Timestamp;
      break;
    }
  }

  UserLeave();
  return ts;
}

INT NTAPI NtGdiGetLinkedUFIs(HDC hdc, GDI_UNIVERSAL_FONT_ID *user_ufis,
                             INT buffer_size)
{
  UserEnter();
  DC *dc = DcLookup(hdc);
  if (!dc) {
    UserLeave();
    return -1;
  }

  GDI_UNIVERSAL_FONT_ID list[FONT_LINKS];
  ULONG count = 0;
  DC_UFI_STATE *st = dc_ufi_get(hdc, FALSE);
  if (st && st->LinkedCount) {
    count = st->LinkedCount;
    memcpy(list, st->LinkedUfis, (SIZE_T)count * sizeof(list[0]));
  }
  else {
    FONT_INSTANCE *fi = DcGetFont(dc);
    if (fi) {
      for (ULONG i = 0; i < FONT_LINKS && count < FONT_LINKS; i++) {
        if (fi->Linked[i] && fi->Linked[i]->Face) {
          list[count].CheckSum = FontFaceId(fi->Linked[i]->Face);
          list[count].Index = fi->Linked[i]->Face->FaceIndex;
          count++;
        }
      }
    }
  }

  UserLeave();

  if (!user_ufis || buffer_size <= 0) {
    return (INT)count;
  }

  ULONG n = (ULONG)buffer_size < count ? (ULONG)buffer_size : count;
  if (n && !NT_SUCCESS(MimeCopyToUser(user_ufis, list,
                                      (SIZE_T)n * sizeof(list[0])))) {
    return -1;
  }

  return (INT)n;
}

UINT NTAPI NtGdiGetStringBitmapW(HDC hdc, LPWSTR user_str, UINT count,
                                 UINT buf_size, BYTE *user_buf)
{
  if (!user_str || !count || count > 4096) {
    return 0;
  }

  WCHAR *str = W32Alloc((SIZE_T)count * sizeof(WCHAR));
  if (!str) {
    return 0;
  }

  if (!NT_SUCCESS(MimeCopyFromUser(str, user_str,
                                   (SIZE_T)count * sizeof(WCHAR)))) {
    W32Free(str);
    return 0;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  FONT_INSTANCE *fi = dc ? DcGetFont(dc) : nullptr;
  if (!fi) {
    UserLeave();
    W32Free(str);
    return 0;
  }

  LONG total_w = 0;
  for (UINT i = 0; i < count; i++) {
    const GLYPH *g = FontGetGlyph(fi, str[i], GLYPH_BOX);
    if (g) {
      total_w += g->Advance > 0 ? g->Advance : (LONG)g->Width;
    }
  }

  if (total_w <= 0) {
    total_w = 1;
  }

  LONG height = fi->Metrics.tmHeight > 0 ? fi->Metrics.tmHeight : 16;
  ULONG stride = (ULONG)((total_w + 7) >> 3);
  SIZE_T hdr_sz = offsetof(GDI_STRINGBITMAP, ajBits);
  SIZE_T needed = hdr_sz + (SIZE_T)stride * (SIZE_T)height;
  if (!user_buf || !buf_size) {
    UserLeave();
    W32Free(str);
    return (UINT)needed;
  }

  if (buf_size < needed) {
    UserLeave();
    W32Free(str);
    return 0;
  }

  BYTE *out = W32Alloc(needed);
  if (!out) {
    UserLeave();
    W32Free(str);
    return 0;
  }

  GDI_STRINGBITMAP *sb = (GDI_STRINGBITMAP *)out;
  sb->uiWidth = (UINT)total_w;
  sb->uiHeight = (UINT)height;
  LONG pen_x = 0;
  LONG base_y = fi->Metrics.tmAscent;
  for (UINT i = 0; i < count; i++) {
    const GLYPH *g = FontGetGlyph(fi, str[i], GLYPH_PICTURE);
    if (!g) {
      continue;
    }

    if (g->Coverage && g->Width && g->Height) {
      LONG ox = pen_x + g->Left;
      LONG oy = base_y + g->Top;
      for (USHORT y = 0; y < g->Height; y++) {
        LONG dy = oy + y;
        if (dy < 0 || dy >= height) {
          continue;
        }

        BYTE *dst_row = sb->ajBits + (SIZE_T)dy * stride;
        for (USHORT x = 0; x < g->Width; x++) {
          LONG dx = ox + x;
          if (dx < 0 || dx >= total_w) {
            continue;
          }

          UCHAR c = g->Coverage[(SIZE_T)y * g->Width + x];
          UCHAR cov = g->Gray ? (UCHAR)(c * 17u) : c;
          if (cov >= 128) {
            dst_row[dx >> 3] |= (BYTE)(1u << (7 - (dx & 7)));
          }
        }
      }
    }

    pen_x += g->Advance > 0 ? g->Advance : (LONG)g->Width;
  }

  UserLeave();
  W32Free(str);
  BOOL ok = NT_SUCCESS(MimeCopyToUser(user_buf, out, needed));
  W32Free(out);
  return ok ? (UINT)needed : 0;
}

BOOL NTAPI NtGdiGetUFIPathname(GDI_UNIVERSAL_FONT_ID *user_ufi,
                               ULONG *user_chars, LPWSTR user_path,
                               ULONG *user_num_files, FLONG flags,
                               BOOL *user_mem_font, ULONG *user_view_size,
                               PVOID user_view, BOOL *user_ttc,
                               ULONG *user_ttc_index)
{
  (void)flags;
  (void)user_view;
  if (!user_ufi) {
    return FALSE;
  }

  GDI_UNIVERSAL_FONT_ID ufi;
  if (!NT_SUCCESS(MimeCopyFromUser(&ufi, user_ufi, sizeof(ufi)))) {
    return FALSE;
  }

  UserEnter();
  FONT_FACE *f = find_face_by_file_id(ufi.CheckSum, ufi.Index);
  if (!f || !f->File) {
    UserLeave();
    return FALSE;
  }

  FontLoadFace(f);
  WCHAR path[MAX_PATH];
  SIZE_T len = wcslen(f->File->Path);
  if (len >= MAX_PATH) {
    len = MAX_PATH - 1;
  }

  memcpy(path, f->File->Path, len * sizeof(WCHAR));
  path[len] = 0;
  ULONG chars = (ULONG)(len + 1);
  ULONG num_files = 1;
  BOOL is_mem = f->File->Memory ? TRUE : FALSE;
  ULONG view_sz = (ULONG)f->File->Size;
  BOOL is_ttc = f->File->FaceCount > 1 ? TRUE : FALSE;
  ULONG ttc_idx = f->FaceIndex;
  UserLeave();

  if (user_chars &&
      !NT_SUCCESS(MimeCopyToUser(user_chars, &chars, sizeof(chars)))) {
    return FALSE;
  }

  if (user_path &&
      !NT_SUCCESS(MimeCopyToUser(user_path, path, chars * sizeof(WCHAR)))) {
    return FALSE;
  }

  if (user_num_files &&
      !NT_SUCCESS(MimeCopyToUser(user_num_files, &num_files,
                                 sizeof(num_files)))) {
    return FALSE;
  }

  if (user_mem_font &&
      !NT_SUCCESS(MimeCopyToUser(user_mem_font, &is_mem, sizeof(is_mem)))) {
    return FALSE;
  }

  if (user_view_size &&
      !NT_SUCCESS(MimeCopyToUser(user_view_size, &view_sz, sizeof(view_sz)))) {
    return FALSE;
  }

  if (user_ttc && !NT_SUCCESS(MimeCopyToUser(user_ttc, &is_ttc,
                                             sizeof(is_ttc)))) {
    return FALSE;
  }

  if (user_ttc_index &&
      !NT_SUCCESS(MimeCopyToUser(user_ttc_index, &ttc_idx, sizeof(ttc_idx)))) {
    return FALSE;
  }

  return TRUE;
}

ULONG NTAPI NtGdiMakeFontDir(FLONG embed, PBYTE user_dir, UINT dir_size,
                             LPCWSTR user_path, UINT path_size)
{
  (void)embed;
  if (!user_path || path_size < sizeof(WCHAR) ||
      path_size > MAX_PATH * sizeof(WCHAR)) {
    return 0;
  }

  PWSTR path = capture_path(user_path, path_size / sizeof(WCHAR));
  if (!path) {
    return 0;
  }

  UserEnter();
  FONT_FACE *found = nullptr;
  ULONG total = FontFaceCount();
  for (ULONG i = 0; i < total; i++) {
    FONT_FACE *f = FontFaceAt(i);
    if (!f->File->Memory && !_wcsicmp(f->File->Path, path)) {
      found = f;
      break;
    }
  }

  if (!found && total) {
    found = FontFaceAt(0);
  }

  if (!found) {
    UserLeave();
    W32Free(path);
    return 0;
  }

  char face_ascii[LF_FACESIZE];
  ULONG flen = 0;
  while (flen < LF_FACESIZE - 1 && found->Family[flen]) {
    WCHAR wc = found->Family[flen];
    face_ascii[flen++] = (wc < 128) ? (char)wc : '?';
  }

  face_ascii[flen] = 0;
  ULONG needed = 115u + flen + 2u;
  if (!user_dir || !dir_size) {
    UserLeave();
    W32Free(path);
    return needed;
  }

  if (dir_size < needed) {
    UserLeave();
    W32Free(path);
    return 0;
  }

  BYTE *buf = W32Alloc(needed);
  if (!buf) {
    UserLeave();
    W32Free(path);
    return 0;
  }

  *(USHORT *)(buf + 0) = 0x0200u;
  *(ULONG *)(buf + 2) = needed;
  *(USHORT *)(buf + 68) = (USHORT)(found->UnitsPerEm ? found->UnitsPerEm : 12);
  *(USHORT *)(buf + 70) = 96;
  *(USHORT *)(buf + 72) = 96;
  *(USHORT *)(buf + 74) = (USHORT)found->WinAscent;
  *(USHORT *)(buf + 83) = (USHORT)found->Weight;
  buf[80] = found->Italic ? 1 : 0;
  buf[85] = DEFAULT_CHARSET;
  buf[90] = found->PitchFamily;
  buf[115] = 0;
  memcpy(buf + 116, face_ascii, flen + 1);
  UserLeave();
  W32Free(path);

  BOOL ok = NT_SUCCESS(MimeCopyToUser(user_dir, buf, needed));
  W32Free(buf);
  return ok ? needed : 0;
}

BOOL NTAPI NtGdiRemoveMergeFont(HDC hdc, GDI_UNIVERSAL_FONT_ID *user_ufi)
{
  if (!user_ufi) {
    return FALSE;
  }

  GDI_UNIVERSAL_FONT_ID ufi;
  if (!NT_SUCCESS(MimeCopyFromUser(&ufi, user_ufi, sizeof(ufi)))) {
    return FALSE;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  BOOL ok = dc != nullptr;
  if (ok) {
    DC_UFI_STATE *st = dc_ufi_get(hdc, FALSE);
    if (st) {
      for (ULONG i = 0; i < st->RemoteCount; i++) {
        if (st->RemoteUfis[i].CheckSum == ufi.CheckSum &&
            st->RemoteUfis[i].Index == ufi.Index) {
          for (ULONG j = i + 1; j < st->RemoteCount; j++) {
            st->RemoteUfis[j - 1] = st->RemoteUfis[j];
          }

          st->RemoteCount--;
          break;
        }
      }
    }
  }

  UserLeave();
  return ok;
}

BOOL NTAPI NtGdiSetLinkedUFIs(HDC hdc, GDI_UNIVERSAL_FONT_ID *user_ufis,
                              ULONG count)
{
  if (count > FONT_LINKS || (count && !user_ufis)) {
    return FALSE;
  }

  GDI_UNIVERSAL_FONT_ID list[FONT_LINKS];
  if (count && !NT_SUCCESS(MimeCopyFromUser(list, user_ufis,
                                            (SIZE_T)count * sizeof(list[0])))) {
    return FALSE;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  BOOL ok = dc != nullptr;
  if (ok) {
    DC_UFI_STATE *st = dc_ufi_get(hdc, TRUE);
    if (st) {
      st->LinkedCount = count;
      if (count) {
        memcpy(st->LinkedUfis, list, (SIZE_T)count * sizeof(list[0]));
      }
    }
  }

  UserLeave();
  return ok;
}

BOOL NTAPI NtGdiUnmapMemFont(PVOID view)
{
  if (!view) {
    return FALSE;
  }

  if ((ULONG_PTR)view < 0xFFFF800000000000ULL) {
    PVOID base = view;
    SIZE_T zero = 0;
    if (!NT_SUCCESS(ZwUnmapViewOfSection(NtCurrentProcess(), base))) {
      ZwFreeVirtualMemory(NtCurrentProcess(), &base, &zero, MEM_RELEASE);
    }
  }

  return TRUE;
}
