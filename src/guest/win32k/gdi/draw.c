/*
 * drawing primitives on surfaces and the gdi drawing services.
 */
#include "../win32k.h"
#include "gdimath.h"
#include "ttf/ttf.h"

/* ------------------------------------------------------------------ raster operations */

/* evaluates a ternary raster operation bitwise: bit i of the code is the result for p s d = i. */
static ULONG rop3(UCHAR code, ULONG p, ULONG s, ULONG d)
{
    switch (code) {
    case 0xCC:
        return s;
    case 0xF0:
        return p;
    case 0xAA:
        return d;
    case 0x00:
        return 0;
    case 0xFF:
        return 0xFFFFFFFF;
    case 0x66:
        return s ^ d;
    case 0x88:
        return s & d;
    case 0xEE:
        return s | d;
    case 0x5A:
        return p ^ d;
    case 0x55:
        return ~d;
    case 0x33:
        return ~s;
    }
    ULONG r = 0;
    for (int i = 0; i < 8; i++) {
        if (!((code >> i) & 1))
            continue;
        r |= ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
    }
    return r;
}

static ULONG rop2_apply(int rop2, ULONG pen, ULONG d)
{
    switch (rop2) {
    case R2_BLACK:
        return 0;
    case R2_NOTMERGEPEN:
        return ~(pen | d);
    case R2_MASKNOTPEN:
        return ~pen & d;
    case R2_NOTCOPYPEN:
        return ~pen;
    case R2_MASKPENNOT:
        return pen & ~d;
    case R2_NOT:
        return ~d;
    case R2_XORPEN:
        return pen ^ d;
    case R2_NOTMASKPEN:
        return ~(pen & d);
    case R2_MASKPEN:
        return pen & d;
    case R2_NOTXORPEN:
        return ~(pen ^ d);
    case R2_NOP:
        return d;
    case R2_MERGENOTPEN:
        return ~pen | d;
    case R2_MERGEPENNOT:
        return pen | ~d;
    case R2_MERGEPEN:
        return pen | d;
    case R2_WHITE:
        return 0xFFFFFFFF;
    default:
        return pen;
    }
}

/* ------------------------------------------------------------------ fills */

static void fill_span32(SURFACE *s, LONG y, LONG x0, LONG x1, ULONG pixel)
{
    PULONG row = (PULONG)(s->Bits + (LONG_PTR)y * s->Stride);
    if (s->Flags & SURF_DEVICE) {
        SurfaceSetAlpha(s, x0, y, x1 - x0, (UCHAR)(pixel >> 24));
        pixel |= 0xFF000000u;
    }
    for (LONG x = x0; x < x1; x++)
        row[x] = pixel;
}

void DrawFillRect(SURFACE *s, const REGION *clip, const RECT *rect, ULONG pixel)
{
    for (ULONG i = 0; i < clip->Count; i++) {
        RECT r;
        if (!RectIntersect(&r, &clip->Rects[i], rect))
            continue;
        for (LONG y = r.top; y < r.bottom; y++) {
            if (s->Bpp == 32)
                fill_span32(s, y, r.left, r.right, pixel);
            else
                for (LONG x = r.left; x < r.right; x++)
                    SurfacePutPixel(s, x, y, pixel);
        }
    }
}

void DrawFillRectRop(SURFACE *s, const REGION *clip, const RECT *rect, ULONG pixel, int rop2)
{
    if (rop2 == R2_COPYPEN) {
        DrawFillRect(s, clip, rect, pixel);
        return;
    }
    /* the mix works on the stored bits, alpha and palette indices included, as win32kfull's does. */
    ULONG pen = SurfaceRawOf(s, pixel);
    for (ULONG i = 0; i < clip->Count; i++) {
        RECT r;
        if (!RectIntersect(&r, &clip->Rects[i], rect))
            continue;
        for (LONG y = r.top; y < r.bottom; y++)
            for (LONG x = r.left; x < r.right; x++)
                SurfacePutRaw(s, x, y, rop2_apply(rop2, pen, SurfaceGetRaw(s, x, y)));
    }
}

/* whether a pixel is on a line of a hatch, x and y from the origin of the dc. */
static BOOLEAN hatch_on(DC *dc, BRUSH *b, LONG x, LONG y)
{
    x -= dc->State.BrushOrg.x;
    y -= dc->State.BrushOrg.y;
    LONG hx = ((x % 8) + 8) % 8, hy = ((y % 8) + 8) % 8;
    switch (b->Hatch) {
    case 0: return hy == 4;            /* HS_HORIZONTAL */
    case 1: return hx == 4;            /* HS_VERTICAL */
    case 2: return hx == hy;           /* HS_FDIAGONAL */
    case 3: return hx == 7 - hy;       /* HS_BDIAGONAL */
    case 4: return hx == 4 || hy == 4; /* HS_CROSS */
    case 5: return hx == hy || hx == 7 - hy;
    }
    return FALSE;
}

static ULONG brush_pixel(DC *dc, BRUSH *b, LONG x, LONG y)
{
    if (b->Header.Handle == GdiStockHandle(DC_BRUSH))
        return DcColorPixel(dc, dc->State.BrushColor);
    if (b->SysColor >= 0)
        return ColorToPixel(MetricsSysColor(b->SysColor));
    x -= dc->State.BrushOrg.x;
    y -= dc->State.BrushOrg.y;
    if (b->Pattern) {
        SURFACE *p = b->Pattern;
        LONG px = ((x % p->Width) + p->Width) % p->Width, py = ((y % p->Height) + p->Height) % p->Height;
        ULONG v = SurfaceGetPixel(p, px, py);
        if (p->Bpp == 1)
            return DcColorPixel(dc, (v & 0xFFFFFF) ? dc->State.BkColor : dc->State.TextColor);
        return v & 0xFFFFFF;
    }
    if (b->Style == BS_HATCHED)
        return DcColorPixel(dc, hatch_on(dc, b, x + dc->State.BrushOrg.x, y + dc->State.BrushOrg.y) ? b->Color : dc->State.BkColor);
    return DcColorPixel(dc, b->Color);
}

static void brush_rect(DC *dc, const REGION *clip, const RECT *rect, BRUSH *brush, DWORD rop, BOOLEAN shape)
{
    if (!brush || brush->Style == BS_NULL)
        return;
    UCHAR code = (UCHAR)(rop >> 16);
    SURFACE *s = dc->Surface;
    BOOLEAN solid = brush->Style == BS_SOLID;
    ULONG solid_pixel = solid ? brush_pixel(dc, brush, 0, 0) : 0;
    if (solid && code == 0xF0) {
        DrawFillRect(s, clip, rect, solid_pixel);
        return;
    }
    BOOLEAN needs_dst = ((code >> 1) & 0x55) != (code & 0x55);
    ULONG solid_raw = SurfaceRawOf(s, solid_pixel);
    /*
     * measured on windows 11: the hatch of a shape, a region or a flood fill leaves what is between its lines when
     * the background mode is transparent. PatBlt and FillRect paint the background color there all the same.
     */
    BOOLEAN gaps = shape && brush->Style == BS_HATCHED && !brush->Pattern && brush->SysColor < 0 && dc->State.BkMode == TRANSPARENT;
    for (ULONG i = 0; i < clip->Count; i++) {
        RECT r;
        if (!RectIntersect(&r, &clip->Rects[i], rect))
            continue;
        for (LONG y = r.top; y < r.bottom; y++) {
            for (LONG x = r.left; x < r.right; x++) {
                if (gaps && !hatch_on(dc, brush, x - dc->Origin.x, y - dc->Origin.y))
                    continue;
                ULONG p = solid ? solid_raw : SurfaceRawOf(s, brush_pixel(dc, brush, x - dc->Origin.x, y - dc->Origin.y));
                ULONG d = needs_dst ? SurfaceGetRaw(s, x, y) : 0;
                SurfacePutRaw(s, x, y, rop3(code, p, 0, d));
            }
        }
    }
}

void DrawBrushRect(DC *dc, const REGION *clip, const RECT *rect, BRUSH *brush, DWORD rop)
{
    brush_rect(dc, clip, rect, brush, rop, FALSE);
}

/* ------------------------------------------------------------------ blits */

BOOLEAN BltSurface(SURFACE *dst, const REGION *clip, LONG dx, LONG dy, LONG width, LONG height, SURFACE *src,
                   LONG sx, LONG sy, DWORD rop, DC *dst_dc)
{
    UCHAR code = (UCHAR)(rop >> 16);
    if (width <= 0 || height <= 0)
        return TRUE;
    /* clip the source to its bounds by shrinking the destination rectangle. */
    if (src) {
        if (sx < 0) {
            dx -= sx;
            width += sx;
            sx = 0;
        }
        if (sy < 0) {
            dy -= sy;
            height += sy;
            sy = 0;
        }
        width = W32Min(width, src->Width - sx);
        height = W32Min(height, src->Height - sy);
        if (width <= 0 || height <= 0)
            return TRUE;
    }
    RECT target = {dx, dy, dx + width, dy + height};
    BOOLEAN needs_dst = ((code >> 1) & 0x55) != (code & 0x55);
    BRUSH *brush = dst_dc ? dst_dc->State.Brush : nullptr;
    BOOLEAN needs_pat = ((code >> 4) & 0x0F) != (code & 0x0F);
    BOOLEAN overlap = src == dst && sy < dy;
    for (ULONG i = 0; i < clip->Count; i++) {
        RECT r;
        if (!RectIntersect(&r, &clip->Rects[i], &target))
            continue;
        LONG rows = r.bottom - r.top;
        for (LONG k = 0; k < rows; k++) {
            /* copy bottom up when moving down within one surface. */
            LONG y = overlap ? r.bottom - 1 - k : r.top + k;
            LONG syy = sy + (y - dy);
            if (code == 0xCC && src && src->Bpp == 32 && dst->Bpp == 32) {
                PULONG d = (PULONG)(dst->Bits + (LONG_PTR)y * dst->Stride) + r.left;
                PULONG s = (PULONG)(src->Bits + (LONG_PTR)syy * src->Stride) + sx + (r.left - dx);
                SIZE_T n = (SIZE_T)(r.right - r.left);
                memmove(d, s, n * 4);
                if ((dst->Flags | src->Flags) & SURF_DEVICE)
                    SurfaceCopiedAlpha(dst, r.left, y, src, sx + (r.left - dx), syy, (LONG)n);
                continue;
            }
            for (LONG x = r.left; x < r.right; x++) {
                ULONG s = 0;
                if (src) {
                    s = SurfaceGetPixel(src, sx + (x - dx), syy);
                    if (src->Bpp == 1 && dst->Bpp != 1 && dst_dc) {
                        /* monochrome sources map 0 to the text color and 1 to the background color. */
                        s = DcColorPixel(dst_dc, (s & 0xFFFFFF) ? dst_dc->State.BkColor : dst_dc->State.TextColor);
                    } else if (dst->Bpp == 1 && src->Bpp != 1 && dst_dc) {
                        s = ((s & 0xFFFFFF) == DcColorPixel(dst_dc, dst_dc->State.BkColor)) ? 0xFFFFFF : 0;
                    }
                }
                ULONG p = needs_pat && dst_dc ? brush_pixel(dst_dc, brush, x - dst_dc->Origin.x, y - dst_dc->Origin.y) : 0;
                ULONG d = needs_dst ? SurfaceGetPixel(dst, x, y) : 0;
                ULONG v = rop3(code, p, s, d);
                if (dst->Bpp != 32)
                    v &= 0xFFFFFF;
                SurfacePutPixel(dst, x, y, v);
            }
        }
    }
    return TRUE;
}

BOOLEAN StretchSurface(SURFACE *dst, const REGION *clip, const RECT *dst_rect,
                       SURFACE *src, const RECT *src_rect, DWORD rop, int mode)
{
  (void)mode;
  LONG dw = dst_rect->right - dst_rect->left;
  LONG dh = dst_rect->bottom - dst_rect->top;
  LONG sw = src_rect->right - src_rect->left;
  LONG sh = src_rect->bottom - src_rect->top;
  if (!dw || !dh || !sw || !sh) {
    return TRUE;
  }

  UCHAR code = (UCHAR)(rop >> 16);
  RECT target = {
    W32Min(dst_rect->left, dst_rect->right),
    W32Min(dst_rect->top, dst_rect->bottom),
    W32Max(dst_rect->left, dst_rect->right),
    W32Max(dst_rect->top, dst_rect->bottom),
  };
  BOOLEAN fast32 = code == 0xCC && dst->Bpp == 32 && src->Bpp == 32 &&
                   dst->Bits && src->Bits &&
                   !((dst->Flags | src->Flags) & SURF_DEVICE) &&
                   dw > 0 && dh > 0 && sw > 0 && sh > 0 &&
                   src_rect->left >= 0 && src_rect->top >= 0 &&
                   src_rect->right <= src->Width &&
                   src_rect->bottom <= src->Height;

  for (ULONG i = 0; i < clip->Count; i++) {
    RECT r;
    if (!RectIntersect(&r, &clip->Rects[i], &target)) {
      continue;
    }

    if (fast32) {
      if (dw == sw && dh == sh) {
        LONG dx_off = src_rect->left - dst_rect->left;
        LONG dy_off = src_rect->top - dst_rect->top;
        SIZE_T bytes = (SIZE_T)(r.right - r.left) * 4u;
        for (LONG y = r.top; y < r.bottom; y++) {
          PULONG d_row = (PULONG)(dst->Bits + (LONG_PTR)y * dst->Stride) +
                         r.left;
          const ULONG *s_row =
              (const ULONG *)(src->Bits + (LONG_PTR)(y + dy_off) *
                                              src->Stride) +
              (r.left + dx_off);
          memmove(d_row, s_row, bytes);
        }
        continue;
      }

      ULONG64 sx_step = ((ULONG64)(ULONG)sw << 32) / (ULONG64)(ULONG)dw;
      ULONG64 sx_base = ((ULONG64)(ULONG)src_rect->left << 32) +
                        (((ULONG64)(2 * (r.left - dst_rect->left) + 1) *
                          (ULONG64)(ULONG)sw) << 31) / (ULONG64)(ULONG)dw;
      for (LONG y = r.top; y < r.bottom; y++) {
        LONG64 fy = ((LONG64)(2 * (y - dst_rect->top) + 1) * sh) /
                    (2 * (LONG64)dh);
        LONG syy = src_rect->top + (LONG)fy;
        PULONG d_row = (PULONG)(dst->Bits + (LONG_PTR)y * dst->Stride);
        const ULONG *s_row =
            (const ULONG *)(src->Bits + (LONG_PTR)syy * src->Stride);
        ULONG64 sx_fp = sx_base;
        for (LONG x = r.left; x < r.right; x++) {
          d_row[x] = s_row[sx_fp >> 32];
          sx_fp += sx_step;
        }
      }
      continue;
    }

    for (LONG y = r.top; y < r.bottom; y++) {
      LONG64 fy = ((LONG64)(2 * (y - dst_rect->top) + 1) * sh) /
                  (2 * (LONG64)dh);
      LONG syy = src_rect->top + (LONG)fy;
      if (syy < 0 || syy >= src->Height) {
        continue;
      }

      for (LONG x = r.left; x < r.right; x++) {
        LONG64 fx = ((LONG64)(2 * (x - dst_rect->left) + 1) * sw) /
                    (2 * (LONG64)dw);
        LONG sxx = src_rect->left + (LONG)fx;
        if (sxx < 0 || sxx >= src->Width) {
          continue;
        }

        ULONG s = SurfaceGetPixel(src, sxx, syy);
        ULONG d = code == 0xCC ? 0 : SurfaceGetPixel(dst, x, y);
        SurfacePutPixel(dst, x, y, rop3(code, 0, s, d));
      }
    }
  }

  return TRUE;
}

static inline UCHAR div255(ULONG v)
{
  return (UCHAR)((v + 1 + (v >> 8)) >> 8);
}

static inline UCHAR div255_round(ULONG v)
{
  v += 128;
  return (UCHAR)((v + (v >> 8)) >> 8);
}

static inline ULONG blend_pixel_over(ULONG d, ULONG sb, ULONG sg, ULONG sr,
                                     ULONG sa)
{
  ULONG inv = 255u - sa;
  ULONG ob = sb + div255_round((d & 0xFFu) * inv);
  ULONG og = sg + div255_round(((d >> 8) & 0xFFu) * inv);
  ULONG orr = sr + div255_round(((d >> 16) & 0xFFu) * inv);
  ULONG oa = sa + div255_round((d >> 24) * inv);
  if (ob > 255u) {
    ob = 255u;
  }
  if (og > 255u) {
    og = 255u;
  }
  if (orr > 255u) {
    orr = 255u;
  }
  if (oa > 255u) {
    oa = 255u;
  }

  return (oa << 24) | (orr << 16) | (og << 8) | ob;
}

BOOLEAN AlphaBlendSurface(SURFACE *dst, const REGION *clip,
                          const RECT *dst_rect, SURFACE *src,
                          const RECT *src_rect, BLENDFUNCTION blend)
{
  LONG dw = dst_rect->right - dst_rect->left;
  LONG dh = dst_rect->bottom - dst_rect->top;
  LONG sw = src_rect->right - src_rect->left;
  LONG sh = src_rect->bottom - src_rect->top;
  if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) {
    return FALSE;
  }

  BOOLEAN per_pixel = (blend.AlphaFormat & AC_SRC_ALPHA) && src->Bpp == 32;
  ULONG constant = blend.SourceConstantAlpha;
  if (constant == 0 && per_pixel) {
    return TRUE;
  }

  BOOLEAN fast32 = dst->Bpp == 32 && src->Bpp == 32 && dst->Bits && src->Bits &&
                   !((dst->Flags | src->Flags) & SURF_DEVICE) &&
                   src_rect->left >= 0 && src_rect->top >= 0 &&
                   src_rect->right <= src->Width &&
                   src_rect->bottom <= src->Height;

  for (ULONG i = 0; i < clip->Count; i++) {
    RECT r;
    if (!RectIntersect(&r, &clip->Rects[i], dst_rect)) {
      continue;
    }

    if (fast32 && dw == sw && dh == sh) {
      LONG dx_off = src_rect->left - dst_rect->left;
      LONG dy_off = src_rect->top - dst_rect->top;
      if (per_pixel && constant == 255u) {
        for (LONG y = r.top; y < r.bottom; y++) {
          PULONG d_row = (PULONG)(dst->Bits + (LONG_PTR)y * dst->Stride);
          const ULONG *s_row =
              (const ULONG *)(src->Bits + (LONG_PTR)(y + dy_off) *
                                              src->Stride);
          for (LONG x = r.left; x < r.right; x++) {
            ULONG s = s_row[x + dx_off];
            ULONG sa = s >> 24;
            if (!sa) {
              continue;
            }
            if (sa == 255u) {
              d_row[x] = s;
              continue;
            }

            d_row[x] = blend_pixel_over(d_row[x], s & 0xFFu, (s >> 8) & 0xFFu,
                                        (s >> 16) & 0xFFu, sa);
          }
        }
        continue;
      }

      if (!per_pixel && constant == 255u) {
        for (LONG y = r.top; y < r.bottom; y++) {
          PULONG d_row = (PULONG)(dst->Bits + (LONG_PTR)y * dst->Stride);
          const ULONG *s_row =
              (const ULONG *)(src->Bits + (LONG_PTR)(y + dy_off) *
                                              src->Stride);
          for (LONG x = r.left; x < r.right; x++) {
            d_row[x] = s_row[x + dx_off] | 0xFF000000u;
          }
        }
        continue;
      }

      for (LONG y = r.top; y < r.bottom; y++) {
        PULONG d_row = (PULONG)(dst->Bits + (LONG_PTR)y * dst->Stride);
        const ULONG *s_row =
            (const ULONG *)(src->Bits + (LONG_PTR)(y + dy_off) * src->Stride);
        for (LONG x = r.left; x < r.right; x++) {
          ULONG s = s_row[x + dx_off];
          ULONG sb = div255((s & 0xFFu) * constant);
          ULONG sg = div255(((s >> 8) & 0xFFu) * constant);
          ULONG sr = div255(((s >> 16) & 0xFFu) * constant);
          ULONG sa = per_pixel ? div255((s >> 24) * constant) : constant;
          if (!sa && per_pixel) {
            continue;
          }

          d_row[x] = blend_pixel_over(d_row[x], sb, sg, sr, sa);
        }
      }
      continue;
    }

    for (LONG y = r.top; y < r.bottom; y++) {
      LONG syy = src_rect->top +
                 (LONG)(((LONG64)(2 * (y - dst_rect->top) + 1) * sh) /
                        (2 * (LONG64)dh));
      for (LONG x = r.left; x < r.right; x++) {
        LONG sxx = src_rect->left +
                   (LONG)(((LONG64)(2 * (x - dst_rect->left) + 1) * sw) /
                          (2 * (LONG64)dw));
        ULONG s = SurfaceGetPixel(src, sxx, syy);
        ULONG sb = s & 0xFFu;
        ULONG sg = (s >> 8) & 0xFFu;
        ULONG sr = (s >> 16) & 0xFFu;
        ULONG sa = per_pixel ? (s >> 24) : 255u;
        if (constant != 255u) {
          sb = div255(sb * constant);
          sg = div255(sg * constant);
          sr = div255(sr * constant);
          sa = div255(sa * constant);
        }
        else if (!per_pixel) {
          sa = 255u;
        }

        if (sa == 0 && per_pixel) {
          continue;
        }

        ULONG d = SurfaceGetPixel(dst, x, y);
        SurfacePutPixel(dst, x, y, blend_pixel_over(d, sb, sg, sr, sa));
      }
    }
  }

  return TRUE;
}

void DrawCoverage(SURFACE *s, const REGION *clip, LONG x, LONG y,
                  const UCHAR *coverage, LONG width, LONG height, LONG stride,
                  ULONG pixel)
{
  RECT box = {x, y, x + width, y + height};
  ULONG cr = (pixel >> 16) & 0xFFu;
  ULONG cg = (pixel >> 8) & 0xFFu;
  ULONG cb = pixel & 0xFFu;
  BOOLEAN fast32 = s->Bpp == 32 && s->Bits && !(s->Flags & SURF_DEVICE);

  for (ULONG i = 0; i < clip->Count; i++) {
    RECT r;
    if (!RectIntersect(&r, &clip->Rects[i], &box)) {
      continue;
    }

    if (fast32) {
      for (LONG yy = r.top; yy < r.bottom; yy++) {
        const UCHAR *cov = coverage + (yy - y) * stride;
        PULONG d_row = (PULONG)(s->Bits + (LONG_PTR)yy * s->Stride);
        for (LONG xx = r.left; xx < r.right; xx++) {
          ULONG a = cov[xx - x];
          if (!a) {
            continue;
          }
          if (a == 255u) {
            d_row[xx] = pixel;
            continue;
          }

          ULONG d = d_row[xx];
          ULONG inv = 255u - a;
          ULONG nb = div255(cb * a + (d & 0xFFu) * inv);
          ULONG ng = div255(cg * a + ((d >> 8) & 0xFFu) * inv);
          ULONG nr = div255(cr * a + ((d >> 16) & 0xFFu) * inv);
          d_row[xx] = (d & 0xFF000000u) | (nr << 16) | (ng << 8) | nb;
        }
      }
      continue;
    }

    for (LONG yy = r.top; yy < r.bottom; yy++) {
      const UCHAR *cov = coverage + (yy - y) * stride;
      for (LONG xx = r.left; xx < r.right; xx++) {
        ULONG a = cov[xx - x];
        if (!a) {
          continue;
        }
        if (a == 255u) {
          SurfacePutPixel(s, xx, yy, pixel);
          continue;
        }

        ULONG d = SurfaceGetPixel(s, xx, yy);
        ULONG inv = 255u - a;
        ULONG nb = div255(cb * a + (d & 0xFFu) * inv);
        ULONG ng = div255(cg * a + ((d >> 8) & 0xFFu) * inv);
        ULONG nr = div255(cr * a + ((d >> 16) & 0xFFu) * inv);
        SurfacePutPixel(s, xx, yy,
                        (d & 0xFF000000u) | (nr << 16) | (ng << 8) | nb);
      }
    }
  }
}

static UINT g_ct_gamma;
static UCHAR g_ct_linear[256], g_ct_encoded[256];

static void clear_type_tables(UINT gamma)
{
  if (g_ct_gamma != gamma) {
    mime_ttf_gamma_tables(gamma, g_ct_linear, g_ct_encoded);
    g_ct_gamma = gamma;
  }
}

static BOOLEAN surface_takes_clear_type(const SURFACE *s)
{
  if (s->Bpp < 16) {
    return FALSE;
  }
  if (s->Window && s->Window->LayerFlags) {
    return FALSE;
  }
  return TRUE;
}

static void draw_subpixel(SURFACE *s, const REGION *clip, LONG x, LONG y,
                          const UCHAR *levels, LONG width, LONG height,
                          ULONG pixel)
{
  static const LONG weight[7] = {
    0, 0x2AAAB, 0x55555, 0x80000, 0xAAAAB, 0xD5555, 0x100000,
  };
  UINT type, gamma, orientation;
  MetricsFontSmoothing(&type, &gamma, &orientation);
  clear_type_tables(gamma);
  LONG fg[3] = {
    g_ct_linear[(pixel >> 16) & 0xFFu],
    g_ct_linear[(pixel >> 8) & 0xFFu],
    g_ct_linear[pixel & 0xFFu],
  };
  int stripe_r = orientation ? 0 : 2;
  int stripe_b = orientation ? 2 : 0;
  RECT box = {x, y, x + width, y + height};
  BOOLEAN fast32 = s->Bpp == 32 && s->Bits != nullptr;
  ULONG pix_rgb = pixel & 0x00FFFFFFu;

  for (ULONG i = 0; i < clip->Count; i++) {
    RECT r;
    if (!RectIntersect(&r, &clip->Rects[i], &box)) {
      continue;
    }

    if (fast32) {
      for (LONG yy = r.top; yy < r.bottom; yy++) {
        const UCHAR *row = levels + (SIZE_T)(yy - y) * (SIZE_T)width * 3u;
        PULONG d_row = (PULONG)(s->Bits + (LONG_PTR)yy * s->Stride);
        for (LONG xx = r.left; xx < r.right; xx++) {
          const UCHAR *k = row + (SIZE_T)(xx - x) * 3u;
          if (!(k[0] | k[1] | k[2])) {
            continue;
          }

          ULONG d = d_row[xx];
          if (k[0] == 6 && k[1] == 6 && k[2] == 6) {
            d_row[xx] = (d & 0xFF000000u) | pix_rgb;
            continue;
          }

          LONG dr = g_ct_linear[(d >> 16) & 0xFFu];
          LONG dg = g_ct_linear[(d >> 8) & 0xFFu];
          LONG db = g_ct_linear[d & 0xFFu];
          LONG nr = dr + (LONG)(((LONG64)weight[k[stripe_r]] * (fg[0] - dr) +
                                 0x80000) >> 20);
          LONG ng = dg + (LONG)(((LONG64)weight[k[1]] * (fg[1] - dg) +
                                 0x80000) >> 20);
          LONG nb = db + (LONG)(((LONG64)weight[k[stripe_b]] * (fg[2] - db) +
                                 0x80000) >> 20);
          d_row[xx] = (d & 0xFF000000u) | ((ULONG)g_ct_encoded[nr] << 16) |
                      ((ULONG)g_ct_encoded[ng] << 8) | g_ct_encoded[nb];
        }
      }
      continue;
    }

    for (LONG yy = r.top; yy < r.bottom; yy++) {
      const UCHAR *row = levels + (SIZE_T)(yy - y) * (SIZE_T)width * 3u;
      for (LONG xx = r.left; xx < r.right; xx++) {
        const UCHAR *k = row + (SIZE_T)(xx - x) * 3u;
        if (!(k[0] | k[1] | k[2])) {
          continue;
        }

        ULONG d = SurfaceGetPixel(s, xx, yy);
        if (k[0] == 6 && k[1] == 6 && k[2] == 6) {
          SurfacePutPixel(s, xx, yy, (d & 0xFF000000u) | pix_rgb);
          continue;
        }

        LONG dr = g_ct_linear[(d >> 16) & 0xFFu];
        LONG dg = g_ct_linear[(d >> 8) & 0xFFu];
        LONG db = g_ct_linear[d & 0xFFu];
        LONG nr = dr + (LONG)(((LONG64)weight[k[stripe_r]] * (fg[0] - dr) +
                               0x80000) >> 20);
        LONG ng = dg + (LONG)(((LONG64)weight[k[1]] * (fg[1] - dg) +
                               0x80000) >> 20);
        LONG nb = db + (LONG)(((LONG64)weight[k[stripe_b]] * (fg[2] - db) +
                               0x80000) >> 20);
        SurfacePutPixel(s, xx, yy,
                        (d & 0xFF000000u) | ((ULONG)g_ct_encoded[nr] << 16) |
                        ((ULONG)g_ct_encoded[ng] << 8) | g_ct_encoded[nb]);
      }
    }
  }
}

/*
 * gray text, vSrcTranCopyS4D32: a level from 0 to 15 moves each channel toward the color by a fraction of a table,
 * one for channels that grow lighter and one for those that grow darker.
 */
static void draw_gray(SURFACE *s, const REGION *clip, LONG x, LONG y, const UCHAR *levels, LONG width, LONG height,
                      ULONG pixel)
{
    static const LONG lighter[16] = {0,     26846, 31949, 36148, 39781, 43019, 45961, 48672,
                                     51196, 53564, 55800, 57923, 59948, 61885, 63745, 65536};
    static const LONG darker[16] = {0,     3650,  5587,  7612,  9735,  11971, 14339, 16863,
                                    19574, 22516, 25754, 29387, 33586, 38689, 45597, 65536};
    RECT box = {x, y, x + width, y + height};
    for (ULONG i = 0; i < clip->Count; i++) {
        RECT r;
        if (!RectIntersect(&r, &clip->Rects[i], &box))
            continue;
        for (LONG yy = r.top; yy < r.bottom; yy++) {
            const UCHAR *row = levels + (SIZE_T)(yy - y) * (SIZE_T)width;
            for (LONG xx = r.left; xx < r.right; xx++) {
                UCHAR k = row[xx - x];
                if (!k)
                    continue;
                ULONG d = SurfaceGetPixel(s, xx, yy);
                if (k >= 15) {
                    SurfacePutPixel(s, xx, yy, (d & 0xFF000000u) | (pixel & 0xFFFFFF));
                    continue;
                }
                ULONG out = d & 0xFF000000u;
                for (int shift = 0; shift < 24; shift += 8) {
                    LONG b = (LONG)((d >> shift) & 0xFF), f = (LONG)((pixel >> shift) & 0xFF);
                    LONG v = ((b << 16) + (f >= b ? lighter[k] : darker[k]) * (f - b)) >> 16;
                    out |= (ULONG)v << shift;
                }
                SurfacePutPixel(s, xx, yy, out);
            }
        }
    }
}

void DrawGlyph(SURFACE *s, const REGION *clip, LONG x, LONG y, const GLYPH *g, ULONG pixel)
{
    if (g->Subpixel && g->SubWidth && g->SubHeight && surface_takes_clear_type(s)) {
        draw_subpixel(s, clip, x + g->SubLeft, y + g->SubTop, g->Subpixel, g->SubWidth, g->SubHeight, pixel);
        return;
    }
    if (g->Gray && g->Coverage && g->Width && g->Height) {
        draw_gray(s, clip, x + g->Left, y + g->Top, g->Coverage, g->Width, g->Height, pixel);
        return;
    }
    if (g->Coverage && g->Width && g->Height)
        DrawCoverage(s, clip, x + g->Left, y + g->Top, g->Coverage, g->Width, g->Height, g->Width, pixel);
}

/* ------------------------------------------------------------------ helpers for services */

typedef struct DRAW_CONTEXT {
    DC *Dc;
    REGION Clip;
} DRAW_CONTEXT;

static BOOLEAN begin_draw(HDC hdc, DRAW_CONTEXT *ctx)
{
    ctx->Dc = DcLookup(hdc);
    RgnInit(&ctx->Clip);
    if (!ctx->Dc || !ctx->Dc->Surface)
        return FALSE;
    if (DcHoldsStockBitmap(ctx->Dc))
        return TRUE;
    return DcGetClip(ctx->Dc, &ctx->Clip);
}

static void end_draw(DRAW_CONTEXT *ctx, const RECT *touched)
{
    if (ctx->Dc && ctx->Dc->Surface && touched)
        DcMarkDrawn(ctx->Dc, touched, &ctx->Clip);
    RgnFree(&ctx->Clip);
}

static RECT logical_rect_to_surface(DC *dc, LONG left, LONG top, LONG right, LONG bottom)
{
    return DcRectToSurface(dc, left, top, right, bottom);
}

/* rectangles, ellipses and round rectangles include their right and bottom edges in the advanced mode. */
static RECT shape_rect(DC *dc, LONG left, LONG top, LONG right, LONG bottom)
{
    RECT r = logical_rect_to_surface(dc, left, top, right, bottom);
    if (dc->State.GraphicsMode == GM_ADVANCED) {
        r.right++;
        r.bottom++;
    }
    return r;
}

/* the inside of a shape is the brush through the mix mode, as R2_XORPEN xors it: the rop3 of each rop2. */
static DWORD brush_rop(DC *dc)
{
    static const DWORD rop_of_rop2[16] = {BLACKNESS, 0x050000, 0x0A0000, 0x0F0000, 0x500000, DSTINVERT, PATINVERT,
                                          0x5F0000, 0xA00000, 0xA50000, 0xAA0000, 0xAF0000, PATCOPY, 0xF50000,
                                          0xFA0000, WHITENESS};
    int rop2 = dc->State.Rop2;
    return rop2 >= R2_BLACK && rop2 <= R2_WHITE ? rop_of_rop2[rop2 - 1] : PATCOPY;
}

static ULONG pen_pixel(DC *dc)
{
    PEN *p = dc->State.Pen;
    if (p->Header.Handle == GdiStockHandle(DC_PEN))
        return DcColorPixel(dc, dc->State.PenColor);
    return DcColorPixel(dc, p->Color);
}

/* ------------------------------------------------------------------ services */

/* a raster operation that reads a source, which PatBlt and PolyPatBlt refuse. */
static BOOLEAN rop_uses_source(DWORD rop)
{
    UCHAR code = (UCHAR)(rop >> 16);
    return ((code ^ (code << 2)) & 0xCC) != 0;
}

/* PatBlt on a dc the caller holds, with a brush of its own or the one of the dc for null. */
BOOL GdiPatBltDc(DC *dc, int x, int y, int width, int height, DWORD rop, BRUSH *brush)
{
    if (!dc->Surface) {
        /* a dc that draws on nothing, as the one of a metafile, keeps the bounds of what it was told to draw. */
        RECT r = logical_rect_to_surface(dc, x, y, x + width, y + height);
        DcAccumulateBounds(dc, &r, nullptr);
        return TRUE;
    }
    REGION clip;
    RgnInit(&clip);
    if (DcGetClip(dc, &clip)) {
        RECT r = logical_rect_to_surface(dc, x, y, x + width, y + height);
        DrawBrushRect(dc, &clip, &r, brush ? brush : dc->State.Brush, rop);
        DcMarkDrawn(dc, &r, &clip);
    }
    RgnFree(&clip);
    return TRUE;
}

/*
 * PolyPatBlt and FillRect of user32: rectangles of 24 bytes, each with a brush of its own or null for the one of
 * the dc. like win32kfull's GrepPolyPatBlt, a mode other than 0 or a raster operation with a source fails.
 */
BOOL GdiPolyPatBltDc(DC *dc, DWORD rop, const UCHAR *list, ULONG count)
{
    for (ULONG i = 0; i < count; i++) {
        const UCHAR *item = list + (SIZE_T)i * 24;
        int r[4];
        HBRUSH h;
        memcpy(r, item, sizeof(r));
        memcpy(&h, item + 16, sizeof(h));
        BRUSH *brush = h ? (BRUSH *)GdiLookup(h, GDI_TYPE_BRUSH) : nullptr;
        GdiPatBltDc(dc, r[0], r[1], r[2], r[3], rop, brush);
    }
    return TRUE;
}

BOOL NTAPI NtGdiPolyPatBlt(HDC hdc, DWORD rop, const void *user_list, ULONG count, ULONG mode)
{
    if (!count)
        return TRUE;
    if (!user_list || mode || count > 0x100000 || rop_uses_source(rop))
        return FALSE;
    UCHAR *list = W32Alloc((SIZE_T)count * 24);
    if (!list)
        return FALSE;
    BOOL ok = FALSE;
    if (NT_SUCCESS(MimeCopyFromUser(list, user_list, (SIZE_T)count * 24))) {
        UserEnter();
        DC *dc = DcLookup(hdc);
        if (dc)
            ok = GdiPolyPatBltDc(dc, rop, list, count);
        UserLeave();
    }
    W32Free(list);
    return ok;
}

BOOL NTAPI NtGdiPatBlt(HDC hdc, int x, int y, int width, int height, DWORD rop)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    BOOL ok = dc && GdiPatBltDc(dc, x, y, width, height, rop, nullptr);
    UserLeave();
    return ok;
}

static BOOL stretch_blt(HDC hdst, int x, int y, int width, int height, HDC hsrc, int src_x, int src_y,
                        int src_width, int src_height, DWORD rop);

/* a scaling transform on either dc stretches. */
static BOOLEAN blt_scales(HDC hdst, HDC hsrc)
{
    UserEnter();
    DC *d = DcLookup(hdst), *s = hsrc ? DcLookup(hsrc) : nullptr;
    BOOLEAN scaled = (d && (DcIsScaled(d) || DcMirrorWidth(d))) || (s && DcIsScaled(s));
    UserLeave();
    return scaled;
}

BOOL NTAPI NtGdiBitBlt(HDC hdst, int x, int y, int width, int height, HDC hsrc, int src_x, int src_y, DWORD rop,
                       DWORD bk_color, ULONG flags)
{
    UCHAR code = (UCHAR)(rop >> 16);
    BOOLEAN uses_src = ((code >> 2) & 0x33) != (code & 0x33);
    if (uses_src && blt_scales(hdst, hsrc))
        return stretch_blt(hdst, x, y, width, height, hsrc, src_x, src_y, width, height, rop);
    UserEnter();
    DRAW_CONTEXT ctx;
    BOOL ok = FALSE;
    RECT r = {0, 0, 0, 0};
    DC *src = hsrc ? DcLookup(hsrc) : nullptr;
    if (begin_draw(hdst, &ctx)) {
        if (!uses_src) {
            r = logical_rect_to_surface(ctx.Dc, x, y, x + width, y + height);
            DrawBrushRect(ctx.Dc, &ctx.Clip, &r, ctx.Dc->State.Brush, rop);
            ok = TRUE;
        } else if (src && DcHoldsStockBitmap(src)) {
            ok = TRUE;
        } else if (src && src->Surface) {
            LONG dx = x, dy = y, sx = src_x, sy = src_y;
            DcLogicalToSurface(ctx.Dc, &dx, &dy);
            DcLogicalToSurface(src, &sx, &sy);
            if (ScreenIsSurface(src->Surface))
                ScreenComposeFor(src->Surface, &(RECT){sx, sy, sx + width, sy + height});
            /* restrict the source to what the source dc may read. */
            REGION src_vis;
            RgnInit(&src_vis);
            RgnCopy(&src_vis, &src->VisRgn);
            RgnOffset(&src_vis, dx - sx, dy - sy);
            RgnCombine(&ctx.Clip, &ctx.Clip, &src_vis, RGN_AND);
            RgnFree(&src_vis);
            ok = BltSurface(ctx.Dc->Surface, &ctx.Clip, dx, dy, width, height, src->Surface, sx, sy, rop, ctx.Dc);
            r = (RECT){dx, dy, dx + width, dy + height};
        }
    } else if (ctx.Dc) {
        ok = TRUE;
    }
    end_draw(&ctx, &r);
    UserLeave();
    return ok;
}

/* copies from a surface win32k keeps for itself, the strip of the system bitmaps, at a position of the dc. */
BOOL GdiBltFromSurface(HDC hdst, int x, int y, int width, int height, SURFACE *src, int src_x, int src_y, DWORD rop)
{
    DRAW_CONTEXT ctx;
    BOOL ok = FALSE;
    RECT r = {0, 0, 0, 0};
    if (begin_draw(hdst, &ctx) && !RgnIsEmpty(&ctx.Clip)) {
        /* measured on windows 11: a mirrored dc shows the system bitmaps as they are, as NOMIRRORBITMAP places them. */
        LONG dx = DcMirrorWidth(ctx.Dc) ? x + width : x, dy = y;
        DcLogicalToSurface(ctx.Dc, &dx, &dy);
        ok = BltSurface(ctx.Dc->Surface, &ctx.Clip, dx, dy, width, height, src, src_x, src_y, rop, ctx.Dc);
        r = (RECT){dx, dy, dx + width, dy + height};
    } else if (ctx.Dc) {
        ok = TRUE;
    }
    end_draw(&ctx, &r);
    return ok;
}

BOOL NTAPI NtGdiStretchBlt(HDC hdst, int x, int y, int width, int height, HDC hsrc, int src_x, int src_y,
                           int src_width, int src_height, DWORD rop, DWORD bk_color)
{
    if (width == src_width && height == src_height && !blt_scales(hdst, hsrc))
        return NtGdiBitBlt(hdst, x, y, width, height, hsrc, src_x, src_y, rop, bk_color, 0);
    return stretch_blt(hdst, x, y, width, height, hsrc, src_x, src_y, src_width, src_height, rop);
}

static BOOL stretch_blt(HDC hdst, int x, int y, int width, int height, HDC hsrc, int src_x, int src_y,
                        int src_width, int src_height, DWORD rop)
{
    UserEnter();
    DRAW_CONTEXT ctx;
    BOOL ok = FALSE;
    RECT dirty = {0, 0, 0, 0};
    DC *src = DcLookup(hsrc);
    if (begin_draw(hdst, &ctx) && src && src->Surface) {
        LONG x0 = x, y0 = y, x1 = x + width, y1 = y + height;
        DcLogicalToSurface(ctx.Dc, &x0, &y0);
        DcLogicalToSurface(ctx.Dc, &x1, &y1);
        /*
         * measured on windows 11: a mirrored dc shows the bits mirrored over the mirror of the rectangle, and with
         * LAYOUT_BITMAPORIENTATIONPRESERVED or NOMIRRORBITMAP as they are, one pixel to the left of it.
         */
        if (DcMirrorWidth(ctx.Dc) && ((ctx.Dc->State.Layout & LAYOUT_BITMAPORIENTATIONPRESERVED) || (rop & NOMIRRORBITMAP))) {
            LONG t = x0;
            x0 = x1;
            x1 = t;
        }
        /* measured on windows 11: a destination the other way round covers its start and not its end. */
        if (x0 > x1) {
            x0++;
            x1++;
        }
        if (y0 > y1) {
            y0++;
            y1++;
        }
        LONG sx0 = src_x, sy0 = src_y, sx1 = src_x + src_width, sy1 = src_y + src_height;
        DcLogicalToSurface(src, &sx0, &sy0);
        DcLogicalToSurface(src, &sx1, &sy1);
        RECT dr = {x0, y0, x1, y1}, sr = {sx0, sy0, sx1, sy1};
        if (ScreenIsSurface(src->Surface))
            ScreenComposeFor(src->Surface, &(RECT){W32Min(sx0, sx1), W32Min(sy0, sy1), W32Max(sx0, sx1), W32Max(sy0, sy1)});
        ok = StretchSurface(ctx.Dc->Surface, &ctx.Clip, &dr, src->Surface, &sr, rop, ctx.Dc->State.StretchMode);
        dirty = (RECT){W32Min(x0, x1), W32Min(y0, y1), W32Max(x0, x1), W32Max(y0, y1)};
    } else if (ctx.Dc) {
        ok = TRUE;
    }
    end_draw(&ctx, &dirty);
    UserLeave();
    return ok;
}

BOOL NTAPI NtGdiAlphaBlend(HDC hdst, int x, int y, int width, int height, HDC hsrc, int src_x, int src_y,
                           int src_width, int src_height, BLENDFUNCTION blend, HANDLE transform)
{
    UserEnter();
    DRAW_CONTEXT ctx;
    BOOL ok = FALSE;
    RECT dirty = {0, 0, 0, 0};
    DC *src = DcLookup(hsrc);
    if (begin_draw(hdst, &ctx) && src && src->Surface) {
        RECT dr = logical_rect_to_surface(ctx.Dc, x, y, x + width, y + height);
        RECT sr = logical_rect_to_surface(src, src_x, src_y, src_x + src_width, src_y + src_height);
        if (ScreenIsSurface(src->Surface))
            ScreenComposeFor(src->Surface, &sr);
        RECT sb = {0, 0, src->Surface->Width, src->Surface->Height}, tmp;
        if (RectIntersect(&tmp, &sr, &sb) && tmp.left == sr.left && tmp.right == sr.right && tmp.top == sr.top &&
            tmp.bottom == sr.bottom)
            ok = AlphaBlendSurface(ctx.Dc->Surface, &ctx.Clip, &dr, src->Surface, &sr, blend);
        dirty = dr;
    } else if (ctx.Dc) {
        ok = TRUE;
    }
    end_draw(&ctx, &dirty);
    UserLeave();
    return ok;
}

/* a pixel of a source surface as a colour of the destination: a monochrome one takes the colours of the dc. */
static ULONG source_pixel(DC *dst, SURFACE *src, LONG x, LONG y)
{
    ULONG v = SurfaceGetPixel(src, x, y);
    if (src->Bpp == 1)
        return DcColorPixel(dst, (v & 0xFFFFFF) ? dst->State.BkColor : dst->State.TextColor);
    return v & 0xFFFFFF;
}

/* the source rectangle stretched over the destination by nearest pixels, without the colour of the key. */
BOOL NTAPI NtGdiTransparentBlt(HDC hdst, int x, int y, int width, int height, HDC hsrc, int src_x, int src_y,
                               int src_width, int src_height, COLORREF transparent)
{
    if (width <= 0 || height <= 0 || src_width <= 0 || src_height <= 0)
        return FALSE;
    UserEnter();
    DRAW_CONTEXT ctx;
    BOOL ok = FALSE;
    RECT dirty = {0, 0, 0, 0};
    DC *src = DcLookup(hsrc);
    if (begin_draw(hdst, &ctx) && src && src->Surface) {
        RECT dr = logical_rect_to_surface(ctx.Dc, x, y, x + width, y + height);
        RECT sr = logical_rect_to_surface(src, src_x, src_y, src_x + src_width, src_y + src_height);
        SURFACE *ss = src->Surface, *ds = ctx.Dc->Surface;
        if (ScreenIsSurface(ss))
            ScreenComposeFor(ss, &sr);
        ULONG key = SurfaceRawOf(ss, ColorToPixel(transparent));
        ULONG mask = ss->Bpp == 32 ? 0xFFFFFF : 0xFFFFFFFF;
        LONG dw = dr.right - dr.left, dh = dr.bottom - dr.top, sw = sr.right - sr.left, sh = sr.bottom - sr.top;
        for (ULONG i = 0; dw > 0 && dh > 0 && i < ctx.Clip.Count; i++) {
            RECT r;
            if (!RectIntersect(&r, &ctx.Clip.Rects[i], &dr))
                continue;
            for (LONG py = r.top; py < r.bottom; py++) {
                LONG sy = sr.top + (LONG)((LONG64)(py - dr.top) * sh / dh);
                if (sy < 0 || sy >= ss->Height)
                    continue;
                for (LONG px = r.left; px < r.right; px++) {
                    LONG sx = sr.left + (LONG)((LONG64)(px - dr.left) * sw / dw);
                    if (sx < 0 || sx >= ss->Width || (SurfaceGetRaw(ss, sx, sy) & mask) == (key & mask))
                        continue;
                    SurfacePutPixel(ds, px, py, source_pixel(ctx.Dc, ss, sx, sy));
                }
            }
        }
        dirty = dr;
        ok = TRUE;
    } else if (ctx.Dc) {
        ok = TRUE;
    }
    end_draw(&ctx, &dirty);
    UserLeave();
    return ok;
}

/*
 * PlgBlt: the source rectangle lands on the parallelogram of three corners, upper left, upper right and lower left.
 * each pixel of it takes the source pixel its centre falls in, and a monochrome mask keeps only the pixels it has a 1
 * for.
 */
BOOL NTAPI NtGdiPlgBlt(HDC hdst, const POINT *user_points, HDC hsrc, int src_x, int src_y, int width, int height,
                       HBITMAP mask, int mask_x, int mask_y, DWORD bk_color)
{
    POINT pt[3];
    if (!user_points || !NT_SUCCESS(MimeCopyFromUser(pt, (PVOID)user_points, sizeof(pt))))
        return FALSE;
    UserEnter();
    DRAW_CONTEXT ctx;
    BOOL ok = FALSE;
    RECT dirty = {0, 0, 0, 0};
    DC *src = hsrc ? DcLookup(hsrc) : nullptr;
    SURFACE *m = mask ? SurfaceLookup(mask) : nullptr;
    BOOLEAN usable = src && src->Surface && width && height && (!mask || (m && m->Bpp == 1));
    if (usable && begin_draw(hdst, &ctx)) {
        DC *dc = ctx.Dc;
        SURFACE *ds = dc->Surface, *ss = src->Surface;
        LONG sx = src_x, sy = src_y;
        DcLogicalToSurface(src, &sx, &sy);
        for (int i = 0; i < 3; i++)
            DcLogicalToSurface(dc, &pt[i].x, &pt[i].y);
        double ax = pt[0].x, ay = pt[0].y, ux = pt[1].x - ax, uy = pt[1].y - ay, vx = pt[2].x - ax, vy = pt[2].y - ay;
        double det = ux * vy - uy * vx;
        POINT far = {pt[1].x + pt[2].x - pt[0].x, pt[1].y + pt[2].y - pt[0].y};
        RECT box = {W32Min(W32Min(pt[0].x, pt[1].x), W32Min(pt[2].x, far.x)), W32Min(W32Min(pt[0].y, pt[1].y), W32Min(pt[2].y, far.y)),
                    W32Max(W32Max(pt[0].x, pt[1].x), W32Max(pt[2].x, far.x)), W32Max(W32Max(pt[0].y, pt[1].y), W32Max(pt[2].y, far.y))};
        for (ULONG i = 0; det != 0 && i < ctx.Clip.Count; i++) {
            RECT r;
            if (!RectIntersect(&r, &ctx.Clip.Rects[i], &box))
                continue;
            for (LONG py = r.top; py < r.bottom; py++) {
                for (LONG px = r.left; px < r.right; px++) {
                    double dx = px + 0.5 - ax, dy = py + 0.5 - ay;
                    double u = (dx * vy - dy * vx) / det, v = (ux * dy - uy * dx) / det;
                    if (u < 0 || u >= 1 || v < 0 || v >= 1)
                        continue;
                    LONG ox = (LONG)(u * width), oy = (LONG)(v * height);
                    if (m) {
                        LONG mx = mask_x + ox, my = mask_y + oy;
                        if (mx < 0 || my < 0 || mx >= m->Width || my >= m->Height || !SurfaceGetRaw(m, mx, my))
                            continue;
                    }
                    LONG qx = sx + ox, qy = sy + oy;
                    if (qx < 0 || qy < 0 || qx >= ss->Width || qy >= ss->Height)
                        continue;
                    SurfacePutRaw(ds, px, py, SurfaceRawOf(ds, source_pixel(dc, ss, qx, qy)));
                }
            }
        }
        dirty = box;
        ok = det != 0;
    } else if (usable && ctx.Dc) {
        ok = TRUE;
    }
    if (usable)
        end_draw(&ctx, &dirty);
    UserLeave();
    (void)bk_color;
    return ok;
}

/*
 * where the monochrome mask has a 1 the foreground rop of the low three bytes of rop4 runs, elsewhere the background
 * rop of its high byte. without a mask it is a BitBlt of the foreground rop.
 */
BOOL NTAPI NtGdiMaskBlt(HDC hdst, int x, int y, int width, int height, HDC hsrc, int src_x, int src_y, HBITMAP mask,
                        int mask_x, int mask_y, DWORD rop4, DWORD bk_color)
{
    DWORD fore = rop4 & 0xFFFFFF;
    if (!mask)
        return NtGdiBitBlt(hdst, x, y, width, height, hsrc, src_x, src_y, fore, bk_color, 0);
    UserEnter();
    DRAW_CONTEXT ctx;
    BOOL ok = FALSE;
    RECT dirty = {0, 0, 0, 0};
    DC *src = hsrc ? DcLookup(hsrc) : nullptr;
    SURFACE *m = SurfaceLookup(mask);
    if (begin_draw(hdst, &ctx) && m && m->Bpp == 1) {
        DC *dc = ctx.Dc;
        SURFACE *ds = dc->Surface, *ss = src ? src->Surface : nullptr;
        UCHAR fcode = (UCHAR)(fore >> 16), bcode = (UCHAR)(rop4 >> 24);
        LONG dx = x, dy = y, sx = src_x, sy = src_y;
        DcLogicalToSurface(dc, &dx, &dy);
        if (src)
            DcLogicalToSurface(src, &sx, &sy);
        RECT dr = {dx, dy, dx + width, dy + height};
        for (ULONG i = 0; i < ctx.Clip.Count; i++) {
            RECT r;
            if (!RectIntersect(&r, &ctx.Clip.Rects[i], &dr))
                continue;
            for (LONG py = r.top; py < r.bottom; py++) {
                for (LONG px = r.left; px < r.right; px++) {
                    LONG mx = mask_x + px - dx, my = mask_y + py - dy;
                    BOOLEAN on = mx >= 0 && my >= 0 && mx < m->Width && my < m->Height && SurfaceGetRaw(m, mx, my);
                    UCHAR code = on ? fcode : bcode;
                    LONG qx = sx + px - dx, qy = sy + py - dy;
                    ULONG s = ss && qx >= 0 && qy >= 0 && qx < ss->Width && qy < ss->Height
                                  ? SurfaceRawOf(ds, source_pixel(dc, ss, qx, qy))
                                  : 0;
                    ULONG p = SurfaceRawOf(ds, brush_pixel(dc, dc->State.Brush, px - dc->Origin.x, py - dc->Origin.y));
                    SurfacePutRaw(ds, px, py, rop3(code, p, s, SurfaceGetRaw(ds, px, py)));
                }
            }
        }
        dirty = dr;
        ok = TRUE;
    } else if (ctx.Dc) {
        /* measured on windows 11: a mask that has colors fails the call. */
        ok = m && m->Bpp == 1;
    }
    end_draw(&ctx, &dirty);
    UserLeave();
    return ok;
}

typedef struct GRADIENT_VERTEX {
    LONG X, Y;
    USHORT Red, Green, Blue, Alpha;
} GRADIENT_VERTEX;

static void gradient_put(DC *dc, SURFACE *s, LONG x, LONG y, const double c[4])
{
    ULONG v = (ULONG)((USHORT)c[2] >> 8) | (ULONG)((USHORT)c[1] >> 8) << 8 | (ULONG)((USHORT)c[0] >> 8) << 16;
    if (s->Bpp == 32)
        SurfacePutRaw(s, x, y, v | (ULONG)((USHORT)c[3] >> 8) << 24);
    else
        SurfacePutPixel(s, x, y, v);
}

/* modes 0 and 1 shade rectangles across and down, 2 triangles, the colours in 16 bits each. */
BOOL NTAPI NtGdiGradientFill(HDC hdc, PVOID user_vertices, ULONG vertices, PVOID user_mesh, ULONG meshes, ULONG mode)
{
    if (!vertices || !meshes || mode > 2 || vertices > 0x100000 || meshes > 0x100000)
        return FALSE;
    ULONG each = mode == 2 ? 3 : 2;
    GRADIENT_VERTEX *v = W32Alloc((SIZE_T)vertices * sizeof(*v));
    ULONG *mesh = W32Alloc((SIZE_T)meshes * each * sizeof(ULONG));
    BOOL ok = v && mesh && NT_SUCCESS(MimeCopyFromUser(v, user_vertices, (SIZE_T)vertices * sizeof(*v))) &&
              NT_SUCCESS(MimeCopyFromUser(mesh, user_mesh, (SIZE_T)meshes * each * sizeof(ULONG)));
    for (ULONG i = 0; ok && i < meshes * each; i++)
        ok = mesh[i] < vertices;
    UserEnter();
    DRAW_CONTEXT ctx;
    RECT dirty = {0, 0, 0, 0};
    if (ok && begin_draw(hdc, &ctx)) {
        DC *dc = ctx.Dc;
        for (ULONG i = 0; i < vertices; i++)
            DcLogicalToSurface(dc, &v[i].X, &v[i].Y);
        for (ULONG k = 0; k < meshes; k++) {
            const ULONG *idx = mesh + k * each;
            RECT box;
            if (mode != 2) {
                const GRADIENT_VERTEX *a = &v[idx[0]], *b = &v[idx[1]];
                if (a->X > b->X || (mode == 1 && a->Y > b->Y)) {
                    const GRADIENT_VERTEX *t = a;
                    a = b;
                    b = t;
                }
                box = (RECT){W32Min(a->X, b->X), W32Min(a->Y, b->Y), W32Max(a->X, b->X), W32Max(a->Y, b->Y)};
                LONG span = mode == 0 ? box.right - box.left : box.bottom - box.top;
                for (ULONG i = 0; span > 0 && i < ctx.Clip.Count; i++) {
                    RECT r;
                    if (!RectIntersect(&r, &ctx.Clip.Rects[i], &box))
                        continue;
                    for (LONG y = r.top; y < r.bottom; y++)
                        for (LONG x = r.left; x < r.right; x++) {
                            double t = (double)(mode == 0 ? x - box.left : y - box.top) / span;
                            double c[4] = {a->Red + (b->Red - a->Red) * t, a->Green + (b->Green - a->Green) * t,
                                           a->Blue + (b->Blue - a->Blue) * t, a->Alpha + (b->Alpha - a->Alpha) * t};
                            gradient_put(dc, dc->Surface, x, y, c);
                        }
                }
            } else {
                const GRADIENT_VERTEX *a = &v[idx[0]], *b = &v[idx[1]], *c3 = &v[idx[2]];
                box = (RECT){W32Min(a->X, W32Min(b->X, c3->X)), W32Min(a->Y, W32Min(b->Y, c3->Y)),
                             W32Max(a->X, W32Max(b->X, c3->X)) + 1, W32Max(a->Y, W32Max(b->Y, c3->Y)) + 1};
                double area = (double)(b->X - a->X) * (c3->Y - a->Y) - (double)(c3->X - a->X) * (b->Y - a->Y);
                for (ULONG i = 0; area != 0 && i < ctx.Clip.Count; i++) {
                    RECT r;
                    if (!RectIntersect(&r, &ctx.Clip.Rects[i], &box))
                        continue;
                    for (LONG y = r.top; y < r.bottom; y++)
                        for (LONG x = r.left; x < r.right; x++) {
                            double w1 = ((double)(b->X - x) * (c3->Y - y) - (double)(c3->X - x) * (b->Y - y)) / area;
                            double w2 = ((double)(c3->X - x) * (a->Y - y) - (double)(a->X - x) * (c3->Y - y)) / area;
                            double w3 = 1 - w1 - w2;
                            if (w1 < 0 || w2 < 0 || w3 < 0)
                                continue;
                            double c[4] = {a->Red * w1 + b->Red * w2 + c3->Red * w3,
                                           a->Green * w1 + b->Green * w2 + c3->Green * w3,
                                           a->Blue * w1 + b->Blue * w2 + c3->Blue * w3,
                                           a->Alpha * w1 + b->Alpha * w2 + c3->Alpha * w3};
                            gradient_put(dc, dc->Surface, x, y, c);
                        }
                }
            }
            RectUnion(&dirty, &dirty, &box);
        }
    }
    if (ok)
        end_draw(&ctx, &dirty);
    UserLeave();
    W32Free(v);
    W32Free(mesh);
    return ok;
}

/* bresenham in surface coordinates, last point excluded like gdi. */
void DrawLine(DC *dc, const REGION *clip, LONG x0, LONG y0, LONG x1, LONG y1, RECT *dirty)
{
    PEN *pen = dc->State.Pen;
    if (PenStyle(pen) == PS_NULL)
        return;
    ULONG px = pen_pixel(dc);
    LONG width = DcPenWidth(dc);
    LONG dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    LONG sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    LONG step = 0;
    while (x0 != x1 || y0 != y1) {
        BOOLEAN on = TRUE;
        if (PenStyle(pen) == PS_DOT)
            on = (step & 1) == 0;
        else if (PenStyle(pen) == PS_DASH)
            on = (step % 24) < 18;
        if (on) {
            RECT r = {x0 - (width - 1) / 2, y0 - (width - 1) / 2, x0 - (width - 1) / 2 + width, y0 - (width - 1) / 2 + width};
            DrawFillRectRop(dc->Surface, clip, &r, px, dc->State.Rop2);
            RectUnion(dirty, dirty, &r);
        }
        step++;
        LONG e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/* while a path is open, drawing calls only record figures. */
static DC *path_dc(HDC hdc)
{
    DC *dc = DcLookup(hdc);
    return dc && DcIsPathOpen(dc) ? dc : nullptr;
}

BOOL NTAPI NtGdiLineTo(HDC hdc, int x, int y)
{
    UserEnter();
    DC *pdc = path_dc(hdc);
    if (pdc) {
        BOOL recorded = PathLineTo(pdc, x, y);
        pdc->State.CurrentPos = (POINT){x, y};
        UserLeave();
        return recorded;
    }
    DRAW_CONTEXT ctx;
    RECT dirty = {0, 0, 0, 0};
    BOOL ok = begin_draw(hdc, &ctx) || ctx.Dc;
    if (ctx.Dc && !RgnIsEmpty(&ctx.Clip)) {
        LONG x0 = ctx.Dc->State.CurrentPos.x, y0 = ctx.Dc->State.CurrentPos.y, x1 = x, y1 = y;
        DcLogicalToSurface(ctx.Dc, &x0, &y0);
        DcLogicalToSurface(ctx.Dc, &x1, &y1);
        DrawLine(ctx.Dc, &ctx.Clip, x0, y0, x1, y1, &dirty);
    }
    if (ctx.Dc)
        ctx.Dc->State.CurrentPos = (POINT){x, y};
    end_draw(&ctx, &dirty);
    UserLeave();
    return ok;
}

/*
 * the frame of a rectangle: a pen centred on the edges l, t, r - 1 and b - 1, or inside them for PS_INSIDEFRAME, with
 * square corners. each pixel is drawn once, which a mix mode like R2_XORPEN shows. measured on windows.
 */
static void frame_rect_pen(DC *dc, const REGION *clip, const RECT *r, RECT *dirty)
{
    PEN *pen = dc->State.Pen;
    if (PenStyle(pen) == PS_NULL)
        return;
    LONG w = DcPenWidth(dc);
    ULONG px = pen_pixel(dc);
    RECT o = *r;
    if (PenStyle(pen) != PS_INSIDEFRAME && w > 1) {
        o = (RECT){r->left - (w - 1) / 2, r->top - (w - 1) / 2, r->right + w / 2, r->bottom + w / 2};
    }
    LONG t = w;
    if (2 * t > o.right - o.left || 2 * t > o.bottom - o.top) {
        DrawFillRectRop(dc->Surface, clip, &o, px, dc->State.Rop2);
    } else {
        RECT edges[4] = {
            {o.left, o.top, o.right, o.top + t},
            {o.left, o.bottom - t, o.right, o.bottom},
            {o.left, o.top + t, o.left + t, o.bottom - t},
            {o.right - t, o.top + t, o.right, o.bottom - t},
        };
        for (int i = 0; i < 4; i++)
            DrawFillRectRop(dc->Surface, clip, &edges[i], px, dc->State.Rop2);
    }
    RectUnion(dirty, dirty, &o);
}

BOOL NTAPI NtGdiRectangle(HDC hdc, int left, int top, int right, int bottom)
{
    UserEnter();
    DC *pdc = path_dc(hdc);
    if (pdc) {
        BOOL recorded = PathRectangle(pdc, left, top, right, bottom);
        UserLeave();
        return recorded;
    }
    DRAW_CONTEXT ctx;
    RECT dirty = {0, 0, 0, 0};
    BOOL ok = FALSE;
    if (begin_draw(hdc, &ctx)) {
        RECT r = shape_rect(ctx.Dc, left, top, right, bottom);
        /* the inside stops at the pen, and with a null pen the rectangle loses its right and bottom pixel. */
        RECT inner = r;
        if (PenStyle(ctx.Dc->State.Pen) == PS_NULL) {
            inner.right--;
            inner.bottom--;
        } else {
            inner = (RECT){r.left + 1, r.top + 1, r.right - 1, r.bottom - 1};
        }
        brush_rect(ctx.Dc, &ctx.Clip, &inner, ctx.Dc->State.Brush, brush_rop(ctx.Dc), TRUE);
        frame_rect_pen(ctx.Dc, &ctx.Clip, &r, &dirty);
        RectUnion(&dirty, &dirty, &inner);
        ok = TRUE;
    } else if (ctx.Dc) {
        ok = TRUE;
    }
    end_draw(&ctx, &dirty);
    UserLeave();
    return ok;
}

/*
 * an ellipse or a rectangle with elliptic corners, without smoothing like windows: the shape is the region of the
 * same corners grown by the last column and row, which Ellipse draws, the pen takes the ring of its width inside it
 * and the brush the rest. windows makes both from a flattened path, so the corners may differ by a pixel.
 */
static BOOL draw_round_rect(HDC hdc, int left, int top, int right, int bottom, int width, int height, BOOLEAN ellipse)
{
    DRAW_CONTEXT ctx;
    RECT dirty = {0, 0, 0, 0};
    BOOL ok = FALSE;
    UserEnter();
    if (begin_draw(hdc, &ctx)) {
        DC *dc = ctx.Dc;
        RECT r = shape_rect(dc, left, top, right, bottom);
        PEN *p = dc->State.Pen;
        LONG w = PenStyle(p) == PS_NULL ? 0 : DcPenWidth(dc);
        LONG ew = ellipse ? r.right - r.left : DcScaleToDevice(dc, width < 0 ? -width : width);
        LONG eh = ellipse ? r.bottom - r.top : DcScaleToDevice(dc, height < 0 ? -height : height);
        LONG grow = w > 1 && PenStyle(p) != PS_INSIDEFRAME ? (w - 1) / 2 : 0;
        RECT o = {r.left - grow, r.top - grow, r.right + 1 + grow, r.bottom + 1 + grow};
        REGION outer, inner, part;
        RgnInit(&outer);
        RgnInit(&inner);
        RgnInit(&part);
        RgnRoundRect(&outer, o.left, o.top, o.right, o.bottom, ew + 2 * grow, eh + 2 * grow);
        if (w)
            RgnRoundRect(&inner, o.left + w, o.top + w, o.right - w, o.bottom - w, ew + 2 * grow - 2 * w,
                         eh + 2 * grow - 2 * w);
        else
            RgnRoundRect(&inner, r.left, r.top, r.right, r.bottom, ew, eh);
        if (dc->State.Brush->Style != BS_NULL) {
            RgnCombine(&part, &inner, &ctx.Clip, RGN_AND);
            brush_rect(dc, &part, &part.Extents, dc->State.Brush, brush_rop(dc), TRUE);
        }
        if (w) {
            RgnCombine(&part, &outer, &inner, RGN_DIFF);
            RgnCombine(&part, &part, &ctx.Clip, RGN_AND);
            ULONG px = pen_pixel(dc);
            for (ULONG i = 0; i < part.Count; i++)
                DrawFillRectRop(dc->Surface, &part, &part.Rects[i], px, dc->State.Rop2);
        }
        dirty = outer.Extents;
        RgnFree(&outer);
        RgnFree(&inner);
        RgnFree(&part);
        ok = TRUE;
    } else if (ctx.Dc) {
        ok = TRUE;
    }
    end_draw(&ctx, &dirty);
    UserLeave();
    return ok;
}

BOOL NTAPI NtGdiRoundRect(HDC hdc, int left, int top, int right, int bottom, int width, int height)
{
    UserEnter();
    DC *pdc = path_dc(hdc);
    if (pdc) {
        /* a path keeps the rounded rectangle as a plain rectangle. */
        BOOL recorded = PathRectangle(pdc, left, top, right, bottom);
        UserLeave();
        return recorded;
    }
    UserLeave();
    return draw_round_rect(hdc, left, top, right, bottom, width, height, FALSE);
}

BOOL NTAPI NtGdiEllipse(HDC hdc, int left, int top, int right, int bottom)
{
    UserEnter();
    DC *pdc = path_dc(hdc);
    if (pdc) {
        BOOL recorded = PathEllipse(pdc, left, top, right, bottom);
        UserLeave();
        return recorded;
    }
    UserLeave();
    return draw_round_rect(hdc, left, top, right, bottom, 0, 0, TRUE);
}

/* flattens one cubic bezier from p0 into 16 segments, in surface coordinates. */
static void draw_bezier(DC *dc, const REGION *clip, POINT p0, const POINT *c, RECT *dirty)
{
    LONG px = p0.x, py = p0.y;
    for (int s = 1; s <= 16; s++) {
        LONG64 t = s, u = 16 - s, d = 16 * 16 * 16;
        LONG64 x = u * u * u * p0.x + 3 * u * u * t * c[0].x + 3 * u * t * t * c[1].x + t * t * t * c[2].x;
        LONG64 y = u * u * u * p0.y + 3 * u * u * t * c[0].y + 3 * u * t * t * c[1].y + t * t * t * c[2].y;
        LONG nx = (LONG)((x + d / 2) / d), ny = (LONG)((y + d / 2) / d);
        DrawLine(dc, clip, px, py, nx, ny, dirty);
        px = nx;
        py = ny;
    }
}

static void to_surface(DC *dc, POINT *pts, ULONG n)
{
    for (ULONG i = 0; i < n; i++)
        DcLogicalToSurface(dc, &pts[i].x, &pts[i].y);
}

static void record_path(DC *dc, POINT *pts, const ULONG *counts, ULONG count, int function)
{
    ULONG base = 0;
    for (ULONG i = 0; i < count; i++) {
        ULONG n = counts[i];
        POINT *p = pts + base;
        switch (function) {
        case MIME_POLY_POLYGON:
            PathPolygon(dc, p, n, TRUE);
            break;
        case MIME_POLY_POLYLINE:
            PathPolygon(dc, p, n, FALSE);
            break;
        case MIME_POLY_BEZIER:
            if (n) {
                PathPolygon(dc, p, 1, FALSE);
                PathBezierTo(dc, p + 1, (n - 1) / 3 * 3);
            }
            break;
        case MIME_POLY_LINETO:
            for (ULONG k = 0; k < n; k++)
                PathLineTo(dc, p[k].x, p[k].y);
            if (n)
                dc->State.CurrentPos = p[n - 1];
            break;
        case MIME_POLY_BEZIERTO:
            PathBezierTo(dc, p, n / 3 * 3);
            if (n >= 3)
                dc->State.CurrentPos = p[n / 3 * 3 - 1];
            break;
        }
        base += n;
    }
}

/* polygons are filled with the brush and outlined with the pen; the other functions draw lines and curves. */
/* draws figures given in kernel memory, as NtGdiPolyPolyDraw does: pts is changed. */
static ULONG poly_draw(HDC hdc, POINT *pts, const ULONG *counts, ULONG count, int function)
{
    ULONG total = 0;
    for (ULONG i = 0; i < count; i++)
        total += counts[i];
    UserEnter();
    DC *pdc = path_dc(hdc);
    if (pdc) {
        record_path(pdc, pts, counts, count, function);
        UserLeave();
        return 1;
    }
    DRAW_CONTEXT ctx;
    RECT dirty = {0, 0, 0, 0};
    BOOL ok = FALSE;
    POINT cur = {0, 0};
    BOOLEAN have_dc = begin_draw(hdc, &ctx);
    if (ctx.Dc) {
        cur = ctx.Dc->State.CurrentPos;
        if (function == MIME_POLY_LINETO && total)
            ctx.Dc->State.CurrentPos = pts[total - 1];
        else if (function == MIME_POLY_BEZIERTO && total >= 3)
            ctx.Dc->State.CurrentPos = pts[total / 3 * 3 - 1];
        ok = TRUE;
    }
    if (!have_dc && ctx.Dc && !ctx.Dc->Surface && total) {
        /* a dc that draws on nothing keeps the bounds of the figures. */
        to_surface(ctx.Dc, pts, total);
        RECT box = {pts[0].x, pts[0].y, pts[0].x + 1, pts[0].y + 1};
        for (ULONG i = 1; i < total; i++) {
            RECT one = {pts[i].x, pts[i].y, pts[i].x + 1, pts[i].y + 1};
            RectUnion(&box, &box, &one);
        }
        DcAccumulateBounds(ctx.Dc, &box, nullptr);
    }
    if (have_dc) {
        DC *dc = ctx.Dc;
        if (function == MIME_POLY_POLYGON && dc->State.Brush->Style != BS_NULL) {
            POINT *spts = W32Alloc(total * sizeof(POINT) + 1);
            if (spts) {
                memcpy(spts, pts, total * sizeof(POINT));
                to_surface(dc, spts, total);
                REGION area, c;
                RgnInit(&area);
                RgnInit(&c);
                if (RgnFromPolygons(&area, spts, counts, count,
                                    dc->State.PolyFillMode == WINDING ? WINDING : ALTERNATE)) {
                    RgnCombine(&c, &ctx.Clip, &area, RGN_AND);
                    if (!RgnIsEmpty(&c)) {
                        brush_rect(dc, &c, &c.Extents, dc->State.Brush, PATCOPY, TRUE);
                        RectUnion(&dirty, &dirty, &c.Extents);
                    }
                }
                RgnFree(&area);
                RgnFree(&c);
                W32Free(spts);
            }
        }
        DcLogicalToSurface(dc, &cur.x, &cur.y);
        to_surface(dc, pts, total);
        ULONG base = 0;
        for (ULONG i = 0; i < count; i++) {
            ULONG n = counts[i];
            POINT *p = pts + base;
            switch (function) {
            case MIME_POLY_POLYGON:
            case MIME_POLY_POLYLINE:
                for (ULONG k = 0; k + 1 < n; k++)
                    DrawLine(dc, &ctx.Clip, p[k].x, p[k].y, p[k + 1].x, p[k + 1].y, &dirty);
                if (function == MIME_POLY_POLYGON && n > 2)
                    DrawLine(dc, &ctx.Clip, p[n - 1].x, p[n - 1].y, p[0].x, p[0].y, &dirty);
                break;
            case MIME_POLY_LINETO:
                for (ULONG k = 0; k < n; k++) {
                    DrawLine(dc, &ctx.Clip, cur.x, cur.y, p[k].x, p[k].y, &dirty);
                    cur = p[k];
                }
                break;
            case MIME_POLY_BEZIER:
                for (ULONG k = 1; k + 2 < n; k += 3)
                    draw_bezier(dc, &ctx.Clip, p[k - 1], p + k, &dirty);
                break;
            case MIME_POLY_BEZIERTO:
                for (ULONG k = 0; k + 2 < n; k += 3) {
                    draw_bezier(dc, &ctx.Clip, cur, p + k, &dirty);
                    cur = p[k + 2];
                }
                break;
            }
            base += n;
        }
    }
    end_draw(&ctx, &dirty);
    UserLeave();
    return ok;
}

/*
 * as win32kfull: up to 0x9C4000 figures and 0x4E2000 points, beziers in one figure only. function 6 is
 * CreatePolyPolygonRgn, where the first argument is the fill mode and the result a new region.
 */
ULONG_PTR NTAPI NtGdiPolyPolyDraw(HDC hdc, POINT *user_points, ULONG *user_counts, ULONG count, int function)
{
    if (function == MIME_POLY_REGION && count > 0x9C4000)
        W32SetLastError(ERROR_INVALID_PARAMETER);
    if (count == 0 || count > 0x9C4000 || function < MIME_POLY_POLYGON || function > MIME_POLY_REGION)
        return 0;
    if (function >= MIME_POLY_BEZIER && function <= MIME_POLY_BEZIERTO && count != 1)
        return 0;
    ULONG *counts = W32Alloc((SIZE_T)count * sizeof(ULONG));
    if (!counts || !NT_SUCCESS(MimeCopyFromUser(counts, user_counts, (SIZE_T)count * sizeof(ULONG)))) {
        W32Free(counts);
        return 0;
    }
    ULONG total = 0;
    BOOLEAN ok = TRUE;
    for (ULONG i = 0; i < count && ok; i++) {
        total += counts[i];
        ok = counts[i] <= 0x4E2000 && total <= 0x4E2000;
    }
    if ((function == MIME_POLY_BEZIER && (counts[0] < 1 || (counts[0] - 1) % 3)) ||
        (function == MIME_POLY_BEZIERTO && counts[0] % 3) || !total)
        ok = FALSE;
    /* measured on windows 11: a polygon of a region needs two points. */
    for (ULONG i = 0; i < count && function == MIME_POLY_REGION; i++) {
        if (counts[i] < 2) {
            W32SetLastError(ERROR_INVALID_PARAMETER);
            ok = FALSE;
        }
    }
    POINT *pts = ok ? W32Alloc((SIZE_T)total * sizeof(POINT)) : nullptr;
    ULONG_PTR result = 0;
    if (pts && NT_SUCCESS(MimeCopyFromUser(pts, user_points, (SIZE_T)total * sizeof(POINT)))) {
        /* measured on windows 11: no region for a fill mode that is neither. */
        if (function == MIME_POLY_REGION && (int)(ULONG_PTR)hdc != WINDING && (int)(ULONG_PTR)hdc != ALTERNATE) {
        } else if (function == MIME_POLY_REGION) {
            UserEnter();
            GDI_REGION *r = GdiCreateRegion();
            if (r && !RgnFromPolygons(&r->Region, pts, counts, count, (int)(ULONG_PTR)hdc == WINDING ? WINDING : ALTERNATE)) {
                GdiDeleteObject(&r->Header);
                r = nullptr;
            }
            result = r ? (ULONG_PTR)r->Header.Handle : 0;
            UserLeave();
        } else {
            result = poly_draw(hdc, pts, counts, count, function);
        }
    }
    W32Free(pts);
    W32Free(counts);
    return result;
}

/* ------------------------------------------------------------------ arcs */

/*
 * elliptic arcs as cubic beziers of at most a quarter turn each. the box gives the ellipse, the radials through the
 * two points give the angles and the arc direction of the dc picks the way around. angles grow counterclockwise on
 * screen, with y down.
 */
typedef struct ARC {
    double Cx, Cy, Rx, Ry;
    double Start, Sweep;
} ARC;

static LONG round_d(double v)
{
    return (LONG)(v >= 0 ? v + 0.5 : v - 0.5);
}

static POINT ellipse_point(const ARC *a, double t)
{
    double s, c;
    GdiSinCos(t, &s, &c);
    return (POINT){round_d(a->Cx + a->Rx * c), round_d(a->Cy - a->Ry * s)};
}

static void arc_setup(ARC *a, int direction, int left, int top, int right, int bottom, int x1, int y1, int x2, int y2)
{
    a->Cx = (left + right) / 2.0;
    a->Cy = (top + bottom) / 2.0;
    a->Rx = (right > left ? right - left : left - right) / 2.0;
    a->Ry = (bottom > top ? bottom - top : top - bottom) / 2.0;
    double rx = a->Rx ? a->Rx : 1, ry = a->Ry ? a->Ry : 1;
    double t1 = GdiAtan2(-(y1 - a->Cy) / ry, (x1 - a->Cx) / rx);
    double t2 = GdiAtan2(-(y2 - a->Cy) / ry, (x2 - a->Cx) / rx);
    double sweep = t2 - t1;
    if (direction == AD_CLOCKWISE) {
        while (sweep >= 0)
            sweep -= 2 * GDI_PI;
    } else {
        while (sweep <= 0)
            sweep += 2 * GDI_PI;
    }
    a->Start = t1;
    a->Sweep = sweep;
}

/* the points after the start, three for each segment. */
static ULONG arc_curves(const ARC *a, POINT *out)
{
    double sweep = a->Sweep < 0 ? -a->Sweep : a->Sweep;
    int segs = (int)(sweep / (GDI_PI / 2) + 0.999);
    segs = segs < 1 ? 1 : segs > 16 ? 16 : segs;
    double step = a->Sweep / segs, s, c;
    GdiSinCos(step / 4, &s, &c);
    double k = 4.0 / 3.0 * s / c;
    ULONG n = 0;
    for (int i = 0; i < segs; i++) {
        double t0 = a->Start + step * i, t1 = t0 + step, s0, c0, s1, c1;
        GdiSinCos(t0, &s0, &c0);
        GdiSinCos(t1, &s1, &c1);
        double x0 = a->Cx + a->Rx * c0, y0 = a->Cy - a->Ry * s0;
        double x3 = a->Cx + a->Rx * c1, y3 = a->Cy - a->Ry * s1;
        out[n++] = (POINT){round_d(x0 - k * a->Rx * s0), round_d(y0 - k * a->Ry * c0)};
        out[n++] = (POINT){round_d(x3 + k * a->Rx * s1), round_d(y3 + k * a->Ry * c1)};
        out[n++] = (POINT){round_d(x3), round_d(y3)};
    }
    return n;
}

static int arc_direction(HDC hdc)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    int direction = dc ? dc->State.ArcDirection : 0;
    UserLeave();
    return direction;
}

/* gdi32full passes 0 for Arc, 1 for ArcTo, 2 for Chord and 3 for Pie, before the dc. */
BOOL NTAPI NtGdiArcInternal(ULONG type, HDC hdc, int left, int top, int right, int bottom, int x1, int y1, int x2,
                            int y2)
{
    int direction = arc_direction(hdc);
    if (!direction || type > 3)
        return FALSE;
    /* the box leaves out its right column and bottom row, as Ellipse does: measured on windows. */
    if (left > right) {
        int t = left;
        left = right;
        right = t;
    }
    if (top > bottom) {
        int t = top;
        top = bottom;
        bottom = t;
    }
    ARC a;
    arc_setup(&a, direction, left, top, right - 1, bottom - 1, x1, y1, x2, y2);
    POINT pts[2 + 48];
    pts[0] = ellipse_point(&a, a.Start);
    if (type <= 1) {
        ULONG n = arc_curves(&a, pts + 1);
        if (type == 1) {
            ULONG one = 1;
            if (!poly_draw(hdc, pts, &one, 1, MIME_POLY_LINETO))
                return FALSE;
            return (BOOL)poly_draw(hdc, pts + 1, &n, 1, MIME_POLY_BEZIERTO);
        }
        n++;
        return (BOOL)poly_draw(hdc, pts, &n, 1, MIME_POLY_BEZIER);
    }
    /* chords and pies are one closed polygon, filled and outlined. */
    ULONG n = 49;
    for (ULONG i = 0; i < n; i++)
        pts[i] = ellipse_point(&a, a.Start + a.Sweep * i / (n - 1));
    if (type == 3)
        pts[n++] = (POINT){round_d(a.Cx), round_d(a.Cy)};
    return (BOOL)poly_draw(hdc, pts, &n, 1, MIME_POLY_POLYGON);
}

/* a line to the start of a circular arc, then the arc. the angles come as the bits of floats. */
BOOL NTAPI NtGdiAngleArc(HDC hdc, int x, int y, DWORD radius, DWORD start_bits, DWORD sweep_bits)
{
    if ((LONG)radius < 0) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    float start, sweep;
    memcpy(&start, &start_bits, sizeof(start));
    memcpy(&sweep, &sweep_bits, sizeof(sweep));
    ARC a = {x, y, radius, radius, start * GDI_PI / 180, sweep * GDI_PI / 180};
    if (a.Sweep > 2 * GDI_PI)
        a.Sweep = 2 * GDI_PI;
    if (a.Sweep < -2 * GDI_PI)
        a.Sweep = -2 * GDI_PI;
    POINT pts[1 + 48];
    pts[0] = ellipse_point(&a, a.Start);
    ULONG one = 1;
    if (!poly_draw(hdc, pts, &one, 1, MIME_POLY_LINETO))
        return FALSE;
    if (!a.Sweep)
        return TRUE;
    ULONG n = arc_curves(&a, pts + 1);
    return (BOOL)poly_draw(hdc, pts + 1, &n, 1, MIME_POLY_BEZIERTO);
}

/*
 * PT_MOVETO, PT_LINETO and PT_BEZIERTO points with PT_CLOSEFIGURE on the last two. the types are checked before
 * anything is drawn, as on windows.
 */
BOOL NTAPI NtGdiPolyDraw(HDC hdc, POINT *user_points, BYTE *user_types, ULONG count)
{
    if (!count || count > 0x4E2000)
        return FALSE;
    POINT *pts = W32Alloc((SIZE_T)count * sizeof(POINT));
    BYTE *types = W32Alloc(count);
    BOOL ok = pts && types && NT_SUCCESS(MimeCopyFromUser(pts, user_points, (SIZE_T)count * sizeof(POINT))) &&
              NT_SUCCESS(MimeCopyFromUser(types, user_types, count));
    for (ULONG i = 0; ok && i < count; i++) {
        BYTE t = types[i] & ~PT_CLOSEFIGURE;
        if (t == PT_BEZIERTO) {
            ok = i + 2 < count && (types[i + 1] & ~PT_CLOSEFIGURE) == PT_BEZIERTO &&
                 (types[i + 2] & ~PT_CLOSEFIGURE) == PT_BEZIERTO;
            i += 2;
        } else {
            ok = t == PT_MOVETO || t == PT_LINETO;
        }
    }
    UserEnter();
    DC *dc = ok ? DcLookup(hdc) : nullptr;
    POINT start = dc ? dc->State.CurrentPos : (POINT){0, 0};
    BOOLEAN path = dc && DcIsPathOpen(dc);
    UserLeave();
    ok = ok && dc;
    for (ULONG i = 0; ok && i < count; i++) {
        BYTE t = types[i] & ~PT_CLOSEFIGURE;
        ULONG n = t == PT_BEZIERTO ? 3 : 1;
        if (t == PT_MOVETO) {
            NtGdiMoveTo(hdc, pts[i].x, pts[i].y, nullptr);
            start = pts[i];
            continue;
        }
        POINT seg[3];
        memcpy(seg, pts + i, n * sizeof(POINT));
        ok = (BOOL)poly_draw(hdc, seg, &n, 1, t == PT_BEZIERTO ? MIME_POLY_BEZIERTO : MIME_POLY_LINETO);
        i += n - 1;
        if (ok && (types[i] & PT_CLOSEFIGURE)) {
            if (path) {
                NtGdiCloseFigure(hdc);
            } else {
                POINT back = start;
                ULONG one = 1;
                ok = (BOOL)poly_draw(hdc, &back, &one, 1, MIME_POLY_LINETO);
            }
        }
    }
    W32Free(pts);
    W32Free(types);
    return ok;
}

COLORREF NTAPI NtGdiSetPixel(HDC hdc, int x, int y, COLORREF color)
{
    UserEnter();
    DRAW_CONTEXT ctx;
    COLORREF result = CLR_INVALID;
    RECT dirty = {0, 0, 0, 0};
    if (begin_draw(hdc, &ctx)) {
        LONG sx = x, sy = y;
        DcLogicalToSurface(ctx.Dc, &sx, &sy);
        if (RgnPtIn(&ctx.Clip, sx, sy)) {
            SurfacePutPixel(ctx.Dc->Surface, sx, sy, DcColorPixel(ctx.Dc, color));
            result = PixelToColor(SurfaceGetPixel(ctx.Dc->Surface, sx, sy));
            dirty = (RECT){sx, sy, sx + 1, sy + 1};
        }
    }
    end_draw(&ctx, &dirty);
    UserLeave();
    return result;
}

/*
 * measured on windows 11: the fill spreads to the four neighbours of a pixel and never across a corner, stays in
 * the clip, and is drawn with the brush through the drawing mode. FLOODFILLBORDER takes the pixels that are not of
 * the color, any other kind those of it. a start that is out of the clip or does not qualify is FALSE.
 */
BOOL NTAPI NtGdiExtFloodFill(HDC hdc, int x, int y, COLORREF color, UINT kind)
{
    UserEnter();
    DRAW_CONTEXT ctx;
    BOOL ok = FALSE;
    RECT dirty = {0, 0, 0, 0};
    if (begin_draw(hdc, &ctx) && DcHoldsStockBitmap(ctx.Dc)) {
        ok = TRUE;
    } else if (ctx.Dc && !RgnIsEmpty(&ctx.Clip)) {
        DC *dc = ctx.Dc;
        SURFACE *s = dc->Surface;
        LONG sx = x, sy = y;
        DcLogicalToSurface(dc, &sx, &sy);
        RECT box = ctx.Clip.Extents, whole = {0, 0, s->Width, s->Height};
        BOOLEAN some = !RgnIsEmpty(&ctx.Clip) && RectIntersect(&box, &box, &whole);
        LONG w = some ? box.right - box.left : 0, h = some ? box.bottom - box.top : 0;
        ULONG mask = s->Bpp >= 24 ? 0xFFFFFF : 0xFFFFFFFF, want = DcColorPixel(dc, color) & mask;
        BOOLEAN surface = kind != FLOODFILLBORDER, simple = ctx.Clip.Count == 1;
        /* 1 for a pixel that qualifies, 2 once it is taken. */
        PUCHAR state = some ? W32Alloc((SIZE_T)w * (SIZE_T)h) : nullptr;
        ULONG capacity = 256, depth = 0;
        POINT *stack = state ? W32Alloc(capacity * sizeof(POINT)) : nullptr;
        if (stack) {
            for (LONG py = 0; py < h; py++) {
                for (LONG px = 0; px < w; px++) {
                    BOOLEAN same = (SurfaceGetPixel(s, box.left + px, box.top + py) & mask) == want;
                    state[py * w + px] = same == surface && (simple || RgnPtIn(&ctx.Clip, box.left + px, box.top + py));
                }
            }
            LONG fx = sx - box.left, fy = sy - box.top;
            /* a kind past FLOODFILLSURFACE fills like it, and takes the start whatever its color. */
            if (kind > FLOODFILLSURFACE && fx >= 0 && fy >= 0 && fx < w && fy < h &&
                (simple || RgnPtIn(&ctx.Clip, sx, sy)))
                state[fy * w + fx] = 1;
            if (fx >= 0 && fy >= 0 && fx < w && fy < h && state[fy * w + fx] == 1) {
                ok = TRUE;
                stack[depth++] = (POINT){fx, fy};
            }
            REGION run;
            RgnInit(&run);
            BRUSH *brush = dc->State.Brush;
            while (depth) {
                POINT at = stack[--depth];
                PUCHAR row = state + at.y * w;
                if (row[at.x] != 1)
                    continue;
                LONG left = at.x, right = at.x + 1;
                while (left > 0 && row[left - 1] == 1)
                    left--;
                while (right < w && row[right] == 1)
                    right++;
                memset(row + left, 2, (SIZE_T)(right - left));
                RECT r = {box.left + left, box.top + at.y, box.left + right, box.top + at.y + 1};
                if (brush && brush->Style != BS_NULL && RgnSetRect(&run, &r))
                    brush_rect(dc, &run, &r, brush, brush_rop(dc), TRUE);
                dirty = dirty.right > dirty.left ? (RECT){W32Min(dirty.left, r.left), W32Min(dirty.top, r.top),
                                                          W32Max(dirty.right, r.right), W32Max(dirty.bottom, r.bottom)}
                                                 : r;
                for (LONG ny = at.y - 1; ny <= at.y + 1; ny += 2) {
                    if (ny < 0 || ny >= h)
                        continue;
                    PUCHAR next = state + ny * w;
                    for (LONG px = left; px < right; px++) {
                        if (next[px] != 1 || (px > left && next[px - 1] == 1))
                            continue;
                        if (depth == capacity) {
                            POINT *grown = W32Alloc((SIZE_T)capacity * 2 * sizeof(POINT));
                            if (!grown)
                                break;
                            memcpy(grown, stack, capacity * sizeof(POINT));
                            W32Free(stack);
                            stack = grown;
                            capacity *= 2;
                        }
                        stack[depth++] = (POINT){px, ny};
                    }
                }
            }
            RgnFree(&run);
        }
        W32Free(stack);
        W32Free(state);
    }
    end_draw(&ctx, dirty.right > dirty.left ? &dirty : nullptr);
    UserLeave();
    return ok;
}

COLORREF NTAPI NtGdiGetPixel(HDC hdc, int x, int y)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    COLORREF result = CLR_INVALID;
    if (dc && dc->Surface && !DcHoldsStockBitmap(dc)) {
        LONG sx = x, sy = y;
        DcLogicalToSurface(dc, &sx, &sy);
        if (RgnPtIn(&dc->VisRgn, sx, sy) && sx < dc->Surface->Width && sy < dc->Surface->Height) {
            if (ScreenIsSurface(dc->Surface))
                ScreenComposeFor(dc->Surface, &(RECT){sx, sy, sx + 1, sy + 1});
            ULONG pixel;
            if (!ScreenUnpaintedPixel(dc->Surface, sx, sy, &pixel))
                pixel = SurfaceGetPixel(dc->Surface, sx, sy);
            result = PixelToColor(pixel);
        }
    }
    UserLeave();
    return result;
}

static BOOL fill_region(HDC hdc, HRGN region, HBRUSH hbrush, int frame_w, int frame_h, BOOLEAN invert)
{
    UserEnter();
    DRAW_CONTEXT ctx;
    BOOL ok = FALSE;
    RECT dirty = {0, 0, 0, 0};
    GDI_REGION *r = (GDI_REGION *)GdiLookup(region, GDI_TYPE_REGION);
    BRUSH *b = hbrush ? (BRUSH *)GdiLookup(hbrush, GDI_TYPE_BRUSH) : nullptr;
    if (begin_draw(hdc, &ctx) && r && (b || invert)) {
        REGION area;
        RgnInit(&area);
        RgnCopy(&area, &r->Region);
        if (frame_w || frame_h) {
            /* the frame is the region minus the region eroded by the frame size. */
            REGION inner, shifted;
            RgnInit(&inner);
            RgnInit(&shifted);
            RgnCopy(&inner, &r->Region);
            LONG offs[4][2] = {{frame_w, 0}, {-frame_w, 0}, {0, frame_h}, {0, -frame_h}};
            for (int k = 0; k < 4; k++) {
                RgnCopy(&shifted, &r->Region);
                RgnOffset(&shifted, offs[k][0], offs[k][1]);
                RgnCombine(&inner, &inner, &shifted, RGN_AND);
            }
            RgnCombine(&area, &area, &inner, RGN_DIFF);
            RgnFree(&inner);
            RgnFree(&shifted);
        }
        if (DcIsScaled(ctx.Dc)) {
            /* the region is logical: its rectangles go through the transform. */
            XFORM m;
            DcGetXform(ctx.Dc, &m);
            m.eDx += (float)ctx.Dc->Origin.x;
            m.eDy += (float)ctx.Dc->Origin.y;
            REGION copy;
            RgnInit(&copy);
            RgnCopy(&copy, &area);
            RgnTransform(&area, copy.Rects, copy.Count, &m);
            RgnFree(&copy);
        } else {
            LONG ox = 0, oy = 0;
            DcLogicalToDevice(ctx.Dc, &ox, &oy);
            RgnOffset(&area, ox, oy);
            /* measured on windows 11: a mirrored dc fills a region one pixel left of its mirror image. */
            if (DcMirrorWidth(ctx.Dc)) {
                DcMirrorRegion(ctx.Dc, &area);
                RgnOffset(&area, -1, 0);
            }
            RgnOffset(&area, ctx.Dc->Origin.x, ctx.Dc->Origin.y);
        }
        RgnCombine(&ctx.Clip, &ctx.Clip, &area, RGN_AND);
        if (invert)
            DrawFillRectRop(ctx.Dc->Surface, &ctx.Clip, &area.Extents, 0, R2_NOT);
        else
            brush_rect(ctx.Dc, &ctx.Clip, &area.Extents, b, PATCOPY, TRUE);
        dirty = area.Extents;
        RgnFree(&area);
        ok = TRUE;
    }
    end_draw(&ctx, &dirty);
    UserLeave();
    return ok;
}

BOOL NTAPI NtGdiFillRgn(HDC hdc, HRGN region, HBRUSH brush)
{
    return fill_region(hdc, region, brush, 0, 0, FALSE);
}

BOOL NTAPI NtGdiFrameRgn(HDC hdc, HRGN region, HBRUSH brush, int width, int height)
{
    return fill_region(hdc, region, brush, width, height, FALSE);
}

BOOL NTAPI NtGdiInvertRgn(HDC hdc, HRGN region)
{
    return fill_region(hdc, region, nullptr, 0, 0, TRUE);
}

static BOOLEAN eng_is_kernel_ptr(const void *p)
{
  return (ULONG_PTR)p >= 0xFFFF800000000000ULL;
}

static BOOLEAN eng_copy_in(void *dst, const void *src, SIZE_T size)
{
  if (!src) {
    return FALSE;
  }

  if (eng_is_kernel_ptr(src)) {
    memcpy(dst, src, size);
    return TRUE;
  }

  return NT_SUCCESS(MimeCopyFromUser(dst, src, size));
}

static BOOLEAN eng_rectl_empty(const RECTL *r)
{
  return r->left >= r->right || r->top >= r->bottom;
}

static ULONG eng_surf_get_raw(const SURFOBJ *pso, LONG x, LONG y)
{
  if (!pso || !pso->pvScan0 || x < 0 || y < 0 ||
      x >= pso->sizlBitmap.cx || y >= pso->sizlBitmap.cy) {
    return 0;
  }

  const UCHAR *row = (const UCHAR *)pso->pvScan0 + (LONG_PTR)y * pso->lDelta;
  switch (pso->iBitmapFormat) {
    case BMF_1BPP:
      return (row[x >> 3] >> (7 - (x & 7))) & 1u;
    case BMF_4BPP:
      return (x & 1) ? (row[x >> 1] & 0x0Fu) : ((row[x >> 1] >> 4) & 0x0Fu);
    case BMF_8BPP:
      return row[x];
    case BMF_16BPP:
      return ((const USHORT *)row)[x];
    case BMF_24BPP: {
      const UCHAR *p = row + (LONG_PTR)x * 3;
      return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16);
    }
    case BMF_32BPP:
      return ((const ULONG *)row)[x];
    default:
      return 0;
  }
}

static void eng_surf_put_raw(SURFOBJ *pso, LONG x, LONG y, ULONG raw)
{
  if (!pso || !pso->pvScan0 || x < 0 || y < 0 ||
      x >= pso->sizlBitmap.cx || y >= pso->sizlBitmap.cy) {
    return;
  }

  UCHAR *row = (UCHAR *)pso->pvScan0 + (LONG_PTR)y * pso->lDelta;
  switch (pso->iBitmapFormat) {
    case BMF_1BPP: {
      UCHAR mask = (UCHAR)(1u << (7 - (x & 7)));
      if (raw & 1u) {
        row[x >> 3] |= mask;
      }
      else {
        row[x >> 3] &= (UCHAR)~mask;
      }
      break;
    }
    case BMF_4BPP:
      if (x & 1) {
        row[x >> 1] = (UCHAR)((row[x >> 1] & 0xF0u) | (raw & 0x0Fu));
      }
      else {
        row[x >> 1] = (UCHAR)((row[x >> 1] & 0x0Fu) | ((raw & 0x0Fu) << 4));
      }
      break;
    case BMF_8BPP:
      row[x] = (UCHAR)raw;
      break;
    case BMF_16BPP:
      ((USHORT *)row)[x] = (USHORT)raw;
      break;
    case BMF_24BPP: {
      UCHAR *p = row + (LONG_PTR)x * 3;
      p[0] = (UCHAR)(raw & 0xFFu);
      p[1] = (UCHAR)((raw >> 8) & 0xFFu);
      p[2] = (UCHAR)((raw >> 16) & 0xFFu);
      break;
    }
    case BMF_32BPP:
      ((ULONG *)row)[x] = raw;
      break;
    default:
      break;
  }
}

static ULONG eng_raw_to_bgra(ULONG fmt, ULONG raw)
{
  switch (fmt) {
    case BMF_1BPP:
      return (raw & 1u) ? 0xFFFFFFFFu : 0xFF000000u;
    case BMF_16BPP: {
      ULONG r = ((raw >> 10) & 0x1Fu);
      ULONG g = ((raw >> 5) & 0x1Fu);
      ULONG b = (raw & 0x1Fu);
      r = (r << 3) | (r >> 2);
      g = (g << 3) | (g >> 2);
      b = (b << 3) | (b >> 2);
      return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    case BMF_24BPP:
      return 0xFF000000u | (raw & 0x00FFFFFFu);
    case BMF_32BPP:
      return raw;
    default:
      return 0xFF000000u | (raw & 0x00FFFFFFu);
  }
}

static ULONG eng_bgra_to_raw(ULONG fmt, ULONG bgra)
{
  switch (fmt) {
    case BMF_1BPP: {
      ULONG r = (bgra >> 16) & 0xFFu;
      ULONG g = (bgra >> 8) & 0xFFu;
      ULONG b = bgra & 0xFFu;
      return ((r * 77 + g * 150 + b * 29) >> 8) >= 128 ? 1u : 0u;
    }
    case BMF_16BPP: {
      ULONG r = (bgra >> 19) & 0x1Fu;
      ULONG g = (bgra >> 11) & 0x1Fu;
      ULONG b = (bgra >> 3) & 0x1Fu;
      return (r << 10) | (g << 5) | b;
    }
    case BMF_24BPP:
      return bgra & 0x00FFFFFFu;
    case BMF_32BPP:
      return bgra;
    default:
      return bgra & 0xFFu;
  }
}

static ULONG eng_rop3(BYTE rop3, ULONG d, ULONG s, ULONG p)
{
  if (rop3 == 0xCC) {
    return s;
  }

  if (rop3 == 0xF0) {
    return p;
  }

  if (rop3 == 0x00) {
    return 0;
  }

  if (rop3 == 0xFF) {
    return 0xFFFFFFFFu;
  }

  if (rop3 == 0xAA) {
    return d;
  }

  ULONG out = 0;
  if (rop3 & 0x01) {
    out |= (~p & ~s & ~d);
  }

  if (rop3 & 0x02) {
    out |= (~p & ~s & d);
  }

  if (rop3 & 0x04) {
    out |= (~p & s & ~d);
  }

  if (rop3 & 0x08) {
    out |= (~p & s & d);
  }

  if (rop3 & 0x10) {
    out |= (p & ~s & ~d);
  }

  if (rop3 & 0x20) {
    out |= (p & ~s & d);
  }

  if (rop3 & 0x40) {
    out |= (p & s & ~d);
  }

  if (rop3 & 0x80) {
    out |= (p & s & d);
  }

  return out;
}

static ULONG eng_rop2(BYTE rop2, ULONG d, ULONG p)
{
  switch (rop2) {
    case R2_BLACK:
      return 0;
    case R2_NOTMERGEPEN:
      return ~(d | p);
    case R2_MASKNOTPEN:
      return d & ~p;
    case R2_NOTCOPYPEN:
      return ~p;
    case R2_MASKPENNOT:
      return p & ~d;
    case R2_NOT:
      return ~d;
    case R2_XORPEN:
      return d ^ p;
    case R2_NOTMASKPEN:
      return ~(d & p);
    case R2_MASKPEN:
      return d & p;
    case R2_NOTXORPEN:
      return ~(d ^ p);
    case R2_NOP:
      return d;
    case R2_MERGENOTPEN:
      return d | ~p;
    case R2_COPYPEN:
      return p;
    case R2_MERGEPENNOT:
      return p | ~d;
    case R2_MERGEPEN:
      return d | p;
    case R2_WHITE:
      return 0xFFFFFFFFu;
    default:
      return p;
  }
}

static BOOLEAN eng_rop3_uses_src(BYTE rop3)
{
  return ((rop3 & 0x0Fu) != ((rop3 >> 4) & 0x0Fu)) ||
         (((rop3 & 0x33u) << 2) != (rop3 & 0xCCu));
}

typedef struct ENG_CLIP_LIST {
  RECT Inline;
  const RECT *Rects;
  ULONG Count;
  RECT Extents;
  REGION Owned;
  BOOLEAN HasOwned;
} ENG_CLIP_LIST;

static void eng_clip_free(ENG_CLIP_LIST *cl)
{
  if (cl->HasOwned) {
    RgnFree(&cl->Owned);
    cl->HasOwned = FALSE;
  }
}

static BOOLEAN eng_build_clip(CLIPOBJ *pco, const SURFOBJ *pso,
                              const RECTL *dst_rcl, ENG_CLIP_LIST *out)
{
  out->Count = 0;
  out->Rects = nullptr;
  out->Extents = (RECT){0, 0, 0, 0};
  out->HasOwned = FALSE;

  RECT surf_rc = {0, 0, pso->sizlBitmap.cx, pso->sizlBitmap.cy};
  RECT area = surf_rc;
  if (dst_rcl) {
    RECT req = {
      W32Min(dst_rcl->left, dst_rcl->right),
      W32Min(dst_rcl->top, dst_rcl->bottom),
      W32Max(dst_rcl->left, dst_rcl->right),
      W32Max(dst_rcl->top, dst_rcl->bottom),
    };
    if (!RectIntersect(&area, &surf_rc, &req)) {
      return FALSE;
    }
  }

  if (!pco || pco->iDComplexity == DC_TRIVIAL) {
    if (RectEmpty(&area)) {
      return FALSE;
    }
    out->Inline = area;
    out->Rects = &out->Inline;
    out->Count = 1;
    out->Extents = area;
    return TRUE;
  }

  if (pco->iDComplexity == DC_RECT) {
    RECT cb = {pco->rclBounds.left, pco->rclBounds.top,
               pco->rclBounds.right, pco->rclBounds.bottom};
    RECT inter;
    if (!RectIntersect(&inter, &area, &cb)) {
      return FALSE;
    }

    out->Inline = inter;
    out->Rects = &out->Inline;
    out->Count = 1;
    out->Extents = inter;
    return TRUE;
  }

  RgnInit(&out->Owned);
  out->HasOwned = TRUE;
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
      if (RectIntersect(&inter, &area, &r)) {
        RgnCombineRect(&out->Owned, &out->Owned, &inter, RGN_OR);
      }
    }
  } while (more);

  if (RgnIsEmpty(&out->Owned)) {
    RgnFree(&out->Owned);
    out->HasOwned = FALSE;
    return FALSE;
  }

  out->Rects = out->Owned.Rects;
  out->Count = out->Owned.Count;
  out->Extents = out->Owned.Extents;
  return TRUE;
}

static BOOLEAN eng_clip_pt_in(const ENG_CLIP_LIST *cl, LONG x, LONG y)
{
  if (cl->Count == 1) {
    const RECT *r = &cl->Inline;
    return x >= r->left && x < r->right && y >= r->top && y < r->bottom;
  }

  return cl->HasOwned ? RgnPtIn(&cl->Owned, x, y) : FALSE;
}

static inline ULONG eng_bpp_bytes(ULONG fmt)
{
  switch (fmt) {
    case BMF_8BPP:
      return 1u;
    case BMF_16BPP:
      return 2u;
    case BMF_24BPP:
      return 3u;
    case BMF_32BPP:
      return 4u;
    default:
      return 0u;
  }
}

static inline void eng_fill_u32(ULONG *dst, LONG count, ULONG val)
{
  LONG x = 0;
  ULONG64 pair = ((ULONG64)val << 32) | (ULONG64)val;
  if (((ULONG_PTR)dst & 7u) && count > 0) {
    dst[x++] = val;
  }
  for (; x + 1 < count; x += 2) {
    *(ULONG64 *)(dst + x) = pair;
  }
  if (x < count) {
    dst[x] = val;
  }
}

static inline ULONG eng_div255_127(ULONG v)
{
  v += 127u;
  return (v + 1u + (v >> 8)) >> 8;
}

static void eng_surf_dirty(SURFOBJ *pso, const RECT *dirty)
{
  pso->iUniq++;
  ENG_SURFACE *es = EngSurfaceFromHandle(pso->hsurf);
  if (es && &es->Surf == pso && es->GdiSurface && dirty && !RectEmpty(dirty)) {
    SurfaceMarkDirty(es->GdiSurface, dirty);
  }
}

BOOL NTAPI EngCopyBits(SURFOBJ *psoDest, SURFOBJ *psoSrc, CLIPOBJ *pco,
                       XLATEOBJ *pxlo, RECTL *prclDest, POINTL *pptlSrc)
{
  if (!psoDest || !psoSrc || !prclDest || !pptlSrc) {
    return FALSE;
  }

  if (eng_rectl_empty(prclDest)) {
    return TRUE;
  }

  ENG_CLIP_LIST clip;
  if (!eng_build_clip(pco, psoDest, prclDest, &clip)) {
    return TRUE;
  }

  LONG dx_off = pptlSrc->x - prclDest->left;
  LONG dy_off = pptlSrc->y - prclDest->top;
  BOOLEAN same_surf = psoDest == psoSrc ||
                      (psoDest->pvScan0 && psoDest->pvScan0 == psoSrc->pvScan0);
  BOOLEAN rev_y = same_surf && dy_off < 0;
  BOOLEAN rev_x = same_surf && dy_off == 0 && dx_off < 0;
  BOOLEAN trivial_xlo = !pxlo || (pxlo->flXlate & XO_TRIVIAL) != 0;
  ULONG bpp_bytes = psoDest->iBitmapFormat == psoSrc->iBitmapFormat
                        ? eng_bpp_bytes(psoDest->iBitmapFormat)
                        : 0u;
  BOOLEAN direct_copy = trivial_xlo && bpp_bytes != 0 &&
                        psoDest->pvScan0 != nullptr &&
                        psoSrc->pvScan0 != nullptr;

  for (ULONG i = 0; i < clip.Count; i++) {
    ULONG idx = rev_y ? (clip.Count - 1u - i) : i;
    RECT r = clip.Rects[idx];
    LONG y_start = rev_y ? (r.bottom - 1) : r.top;
    LONG y_end = rev_y ? (r.top - 1) : r.bottom;
    LONG y_step = rev_y ? -1 : 1;

    if (direct_copy &&
        r.left + dx_off >= 0 && r.right + dx_off <= psoSrc->sizlBitmap.cx &&
        r.top + dy_off >= 0 && r.bottom + dy_off <= psoSrc->sizlBitmap.cy) {
      SIZE_T row_bytes = (SIZE_T)(r.right - r.left) * (SIZE_T)bpp_bytes;
      SIZE_T dst_xoff = (SIZE_T)r.left * (SIZE_T)bpp_bytes;
      SIZE_T src_xoff = (SIZE_T)(r.left + dx_off) * (SIZE_T)bpp_bytes;
      for (LONG y = y_start; y != y_end; y += y_step) {
        UCHAR *d_row = (UCHAR *)psoDest->pvScan0 +
                       (LONG_PTR)y * psoDest->lDelta + dst_xoff;
        const UCHAR *s_row = (const UCHAR *)psoSrc->pvScan0 +
                             (LONG_PTR)(y + dy_off) * psoSrc->lDelta + src_xoff;
        if (same_surf) {
          memmove(d_row, s_row, row_bytes);
        }
        else {
          memcpy(d_row, s_row, row_bytes);
        }
      }
      continue;
    }

    for (LONG y = y_start; y != y_end; y += y_step) {
      LONG x_start = rev_x ? (r.right - 1) : r.left;
      LONG x_end = rev_x ? (r.left - 1) : r.right;
      LONG x_step = rev_x ? -1 : 1;

      for (LONG x = x_start; x != x_end; x += x_step) {
        ULONG raw = eng_surf_get_raw(psoSrc, x + dx_off, y + dy_off);
        if (!trivial_xlo) {
          raw = XLATEOBJ_iXlate(pxlo, raw);
        }
        else if (psoSrc->iBitmapFormat != psoDest->iBitmapFormat) {
          ULONG bgra = eng_raw_to_bgra(psoSrc->iBitmapFormat, raw);
          raw = eng_bgra_to_raw(psoDest->iBitmapFormat, bgra);
        }

        eng_surf_put_raw(psoDest, x, y, raw);
      }
    }
  }

  eng_surf_dirty(psoDest, &clip.Extents);
  eng_clip_free(&clip);
  return TRUE;
}

BOOL NTAPI EngBitBlt(SURFOBJ *psoTrg, SURFOBJ *psoSrc, SURFOBJ *psoMask,
                     CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclTrg,
                     POINTL *pptlSrc, POINTL *pptlMask, BRUSHOBJ *pbo,
                     POINTL *pptlBrush, ROP4 rop4)
{
  (void)pptlBrush;
  if (!psoTrg || !prclTrg) {
    return FALSE;
  }

  if (eng_rectl_empty(prclTrg)) {
    return TRUE;
  }

  BYTE fore_rop = (BYTE)(rop4 & 0xFFu);
  BYTE back_rop = (BYTE)((rop4 >> 8) & 0xFFu);
  if (!psoMask && fore_rop == 0xAA) {
    return TRUE;
  }

  if (fore_rop == 0xCC && back_rop == 0xCC && !psoMask && psoSrc && pptlSrc) {
    return EngCopyBits(psoTrg, psoSrc, pco, pxlo, prclTrg, pptlSrc);
  }

  ENG_CLIP_LIST clip;
  if (!eng_build_clip(pco, psoTrg, prclTrg, &clip)) {
    return TRUE;
  }

  ULONG pat = pbo ? pbo->iSolidColor : 0;
  if (!psoMask && psoTrg->pvScan0 && psoTrg->iBitmapFormat == BMF_32BPP &&
      (fore_rop == 0x00 || fore_rop == 0xFF || fore_rop == 0xF0 ||
       fore_rop == 0x55 || fore_rop == 0x5A)) {
    ULONG fill = fore_rop == 0x00 ? 0u
                                  : (fore_rop == 0xFF ? 0xFFFFFFFFu : pat);
    for (ULONG i = 0; i < clip.Count; i++) {
      RECT r = clip.Rects[i];
      LONG w = r.right - r.left;
      for (LONG y = r.top; y < r.bottom; y++) {
        ULONG *dst = (ULONG *)((UCHAR *)psoTrg->pvScan0 +
                               (LONG_PTR)y * psoTrg->lDelta) +
                     r.left;
        if (fore_rop == 0x00 || fore_rop == 0xFF || fore_rop == 0xF0) {
          eng_fill_u32(dst, w, fill);
        }
        else if (fore_rop == 0x55) {
          for (LONG x = 0; x < w; x++) {
            dst[x] = ~dst[x];
          }
        }
        else {
          for (LONG x = 0; x < w; x++) {
            dst[x] ^= pat;
          }
        }
      }
    }

    eng_surf_dirty(psoTrg, &clip.Extents);
    eng_clip_free(&clip);
    return TRUE;
  }

  BOOLEAN need_src = psoSrc && pptlSrc &&
                     (eng_rop3_uses_src(fore_rop) ||
                      (psoMask && eng_rop3_uses_src(back_rop)));
  LONG sx_off = (psoSrc && pptlSrc) ? (pptlSrc->x - prclTrg->left) : 0;
  LONG sy_off = (psoSrc && pptlSrc) ? (pptlSrc->y - prclTrg->top) : 0;
  LONG mx_off = (psoMask && pptlMask) ? (pptlMask->x - prclTrg->left) : 0;
  LONG my_off = (psoMask && pptlMask) ? (pptlMask->y - prclTrg->top) : 0;
  BOOLEAN trivial_xlo = !pxlo || (pxlo->flXlate & XO_TRIVIAL) != 0;

  BOOLEAN same_surf = need_src &&
                      (psoTrg == psoSrc ||
                       (psoTrg->pvScan0 && psoTrg->pvScan0 == psoSrc->pvScan0));
  BOOLEAN rev_y = same_surf && sy_off < 0;
  BOOLEAN rev_x = same_surf && sy_off == 0 && sx_off < 0;
  BOOLEAN fast_bin32 = !psoMask && need_src && trivial_xlo && !rev_x &&
                       psoTrg->pvScan0 && psoSrc->pvScan0 &&
                       psoTrg->iBitmapFormat == BMF_32BPP &&
                       psoSrc->iBitmapFormat == BMF_32BPP &&
                       (fore_rop == 0xEE || fore_rop == 0x88 ||
                        fore_rop == 0x66);

  for (ULONG i = 0; i < clip.Count; i++) {
    ULONG idx = rev_y ? (clip.Count - 1u - i) : i;
    RECT r = clip.Rects[idx];
    LONG y_start = rev_y ? (r.bottom - 1) : r.top;
    LONG y_end = rev_y ? (r.top - 1) : r.bottom;
    LONG y_step = rev_y ? -1 : 1;

    if (fast_bin32 &&
        r.left + sx_off >= 0 && r.right + sx_off <= psoSrc->sizlBitmap.cx &&
        r.top + sy_off >= 0 && r.bottom + sy_off <= psoSrc->sizlBitmap.cy) {
      LONG w = r.right - r.left;
      for (LONG y = y_start; y != y_end; y += y_step) {
        ULONG *dst = (ULONG *)((UCHAR *)psoTrg->pvScan0 +
                               (LONG_PTR)y * psoTrg->lDelta) +
                     r.left;
        const ULONG *src =
            (const ULONG *)((const UCHAR *)psoSrc->pvScan0 +
                            (LONG_PTR)(y + sy_off) * psoSrc->lDelta) +
            (r.left + sx_off);
        if (fore_rop == 0xEE) {
          for (LONG x = 0; x < w; x++) {
            dst[x] |= src[x];
          }
        }
        else if (fore_rop == 0x88) {
          for (LONG x = 0; x < w; x++) {
            dst[x] &= src[x];
          }
        }
        else {
          for (LONG x = 0; x < w; x++) {
            dst[x] ^= src[x];
          }
        }
      }
      continue;
    }

    for (LONG y = y_start; y != y_end; y += y_step) {
      LONG x_start = rev_x ? (r.right - 1) : r.left;
      LONG x_end = rev_x ? (r.left - 1) : r.right;
      LONG x_step = rev_x ? -1 : 1;

      for (LONG x = x_start; x != x_end; x += x_step) {
        BYTE rop3 = fore_rop;
        if (psoMask) {
          ULONG m = eng_surf_get_raw(psoMask, x + mx_off, y + my_off);
          rop3 = m ? fore_rop : back_rop;
        }

        if (rop3 == 0xAA) {
          continue;
        }

        ULONG d = eng_surf_get_raw(psoTrg, x, y);
        ULONG s = 0;
        if (need_src) {
          s = eng_surf_get_raw(psoSrc, x + sx_off, y + sy_off);
          if (!trivial_xlo) {
            s = XLATEOBJ_iXlate(pxlo, s);
          }
          else if (psoSrc->iBitmapFormat != psoTrg->iBitmapFormat) {
            s = eng_bgra_to_raw(psoTrg->iBitmapFormat,
                                eng_raw_to_bgra(psoSrc->iBitmapFormat, s));
          }
        }

        ULONG res = eng_rop3(rop3, d, s, pat);
        eng_surf_put_raw(psoTrg, x, y, res);
      }
    }
  }

  eng_surf_dirty(psoTrg, &clip.Extents);
  eng_clip_free(&clip);
  return TRUE;
}

static inline ULONG eng_alpha_over_32(ULONG dbgra, ULONG sbgra, ULONG sca,
                                      BOOLEAN use_src_alpha)
{
  ULONG sa = use_src_alpha ? ((sbgra >> 24) & 0xFFu) : 255u;
  ULONG sr = (sbgra >> 16) & 0xFFu;
  ULONG sg = (sbgra >> 8) & 0xFFu;
  ULONG sb = sbgra & 0xFFu;

  if (sca != 255u) {
    sr = eng_div255_127(sr * sca);
    sg = eng_div255_127(sg * sca);
    sb = eng_div255_127(sb * sca);
    sa = use_src_alpha ? eng_div255_127(sa * sca) : sca;
  }

  if (!sa) {
    return dbgra;
  }
  if (sa == 255u && sca == 255u) {
    return use_src_alpha ? sbgra : (sbgra | 0xFF000000u);
  }

  ULONG inv = 255u - sa;
  ULONG da = (dbgra >> 24) & 0xFFu;
  ULONG dr = (dbgra >> 16) & 0xFFu;
  ULONG dg = (dbgra >> 8) & 0xFFu;
  ULONG db = dbgra & 0xFFu;

  ULONG oa = sa + eng_div255_127(da * inv);
  ULONG or_ = sr + eng_div255_127(dr * inv);
  ULONG og = sg + eng_div255_127(dg * inv);
  ULONG ob = sb + eng_div255_127(db * inv);
  if (oa > 255u) {
    oa = 255u;
  }
  if (or_ > 255u) {
    or_ = 255u;
  }
  if (og > 255u) {
    og = 255u;
  }
  if (ob > 255u) {
    ob = 255u;
  }

  return (oa << 24) | (or_ << 16) | (og << 8) | ob;
}

BOOL NTAPI EngAlphaBlend(SURFOBJ *psoDest, SURFOBJ *psoSrc, CLIPOBJ *pco,
                         XLATEOBJ *pxlo, RECTL *prclDest, RECTL *prclSrc,
                         BLENDOBJ *pBlendObj)
{
  if (!psoDest || !psoSrc || !prclDest || !prclSrc || !pBlendObj) {
    return FALSE;
  }

  LONG dw = prclDest->right - prclDest->left;
  LONG dh = prclDest->bottom - prclDest->top;
  LONG sw = prclSrc->right - prclSrc->left;
  LONG sh = prclSrc->bottom - prclSrc->top;
  if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) {
    return TRUE;
  }

  BLENDFUNCTION bf = pBlendObj->BlendFunction;
  if (bf.BlendOp != AC_SRC_OVER) {
    return FALSE;
  }

  ULONG sca = bf.SourceConstantAlpha;
  if (!sca) {
    return TRUE;
  }

  ENG_CLIP_LIST clip;
  if (!eng_build_clip(pco, psoDest, prclDest, &clip)) {
    return TRUE;
  }

  BOOLEAN use_src_alpha = (bf.AlphaFormat & AC_SRC_ALPHA) != 0;
  BOOLEAN trivial_xlo = !pxlo || (pxlo->flXlate & XO_TRIVIAL) != 0;
  BOOLEAN fast32 = trivial_xlo &&
                   psoDest->iBitmapFormat == BMF_32BPP &&
                   psoSrc->iBitmapFormat == BMF_32BPP &&
                   psoDest->pvScan0 != nullptr &&
                   psoSrc->pvScan0 != nullptr &&
                   prclSrc->left >= 0 && prclSrc->top >= 0 &&
                   prclSrc->right <= psoSrc->sizlBitmap.cx &&
                   prclSrc->bottom <= psoSrc->sizlBitmap.cy;

  for (ULONG i = 0; i < clip.Count; i++) {
    RECT r = clip.Rects[i];
    if (fast32 && dw == sw && dh == sh) {
      LONG dx_off = prclSrc->left - prclDest->left;
      LONG dy_off = prclSrc->top - prclDest->top;
      for (LONG y = r.top; y < r.bottom; y++) {
        ULONG *d_row = (ULONG *)((UCHAR *)psoDest->pvScan0 +
                                 (LONG_PTR)y * psoDest->lDelta);
        const ULONG *s_row =
            (const ULONG *)((const UCHAR *)psoSrc->pvScan0 +
                            (LONG_PTR)(y + dy_off) * psoSrc->lDelta);
        for (LONG x = r.left; x < r.right; x++) {
          ULONG sbgra = s_row[x + dx_off];
          if (use_src_alpha && !(sbgra >> 24)) {
            continue;
          }
          d_row[x] = eng_alpha_over_32(d_row[x], sbgra, sca, use_src_alpha);
        }
      }
      continue;
    }

    ULONG64 sx_step = ((ULONG64)(ULONG)sw << 32) / (ULONG64)(ULONG)dw;
    ULONG64 sx_base = ((ULONG64)(ULONG)(r.left - prclDest->left) *
                       (ULONG64)(ULONG)sw << 32) /
                      (ULONG64)(ULONG)dw;
    if (fast32) {
      for (LONG y = r.top; y < r.bottom; y++) {
        LONG sy = prclSrc->top +
                  (LONG)(((LONG64)(y - prclDest->top) * sh) / dh);
        ULONG *d_row = (ULONG *)((UCHAR *)psoDest->pvScan0 +
                                 (LONG_PTR)y * psoDest->lDelta);
        const ULONG *s_row =
            (const ULONG *)((const UCHAR *)psoSrc->pvScan0 +
                            (LONG_PTR)sy * psoSrc->lDelta) +
            prclSrc->left;
        ULONG64 sx_fp = sx_base;
        for (LONG x = r.left; x < r.right; x++) {
          ULONG sbgra = s_row[sx_fp >> 32];
          sx_fp += sx_step;
          if (use_src_alpha && !(sbgra >> 24)) {
            continue;
          }
          d_row[x] = eng_alpha_over_32(d_row[x], sbgra, sca, use_src_alpha);
        }
      }
      continue;
    }

    for (LONG y = r.top; y < r.bottom; y++) {
      LONG sy = prclSrc->top + (LONG)(((LONG64)(y - prclDest->top) * sh) / dh);
      ULONG64 sx_fp = sx_base;
      for (LONG x = r.left; x < r.right; x++) {
        LONG sx = prclSrc->left + (LONG)(sx_fp >> 32);
        sx_fp += sx_step;
        ULONG sraw = eng_surf_get_raw(psoSrc, sx, sy);
        if (!trivial_xlo) {
          sraw = XLATEOBJ_iXlate(pxlo, sraw);
        }

        ULONG sbgra = eng_raw_to_bgra(psoSrc->iBitmapFormat, sraw);
        ULONG dbgra = eng_raw_to_bgra(psoDest->iBitmapFormat,
                                      eng_surf_get_raw(psoDest, x, y));
        ULONG out = eng_alpha_over_32(dbgra, sbgra, sca, use_src_alpha);
        eng_surf_put_raw(psoDest, x, y,
                         eng_bgra_to_raw(psoDest->iBitmapFormat, out));
      }
    }
  }

  eng_surf_dirty(psoDest, &clip.Extents);
  eng_clip_free(&clip);
  return TRUE;
}

BOOL NTAPI EngStretchBltROP(SURFOBJ *psoDest, SURFOBJ *psoSrc,
                            SURFOBJ *psoMask, CLIPOBJ *pco, XLATEOBJ *pxlo,
                            COLORADJUSTMENT *pca, POINTL *pptlHTOrg,
                            RECTL *prclDest, RECTL *prclSrc, POINTL *pptlMask,
                            ULONG iMode, BRUSHOBJ *pbo, DWORD rop4)
{
  (void)pca;
  (void)pptlHTOrg;
  (void)iMode;
  if (!psoDest || !psoSrc || !prclDest || !prclSrc) {
    return FALSE;
  }

  LONG dw = prclDest->right - prclDest->left;
  LONG dh = prclDest->bottom - prclDest->top;
  LONG sw = prclSrc->right - prclSrc->left;
  LONG sh = prclSrc->bottom - prclSrc->top;
  if (!dw || !dh || !sw || !sh) {
    return TRUE;
  }

  if (dw == sw && dh == sh && dw > 0 && dh > 0) {
    POINTL src_pt = {prclSrc->left, prclSrc->top};
    return EngBitBlt(psoDest, psoSrc, psoMask, pco, pxlo, prclDest, &src_pt,
                     pptlMask, pbo, nullptr, rop4);
  }

  ENG_CLIP_LIST clip;
  if (!eng_build_clip(pco, psoDest, prclDest, &clip)) {
    return TRUE;
  }

  BYTE fore_rop = (BYTE)(rop4 & 0xFFu);
  BYTE back_rop = (BYTE)((rop4 >> 8) & 0xFFu);
  ULONG pat = pbo ? pbo->iSolidColor : 0;
  LONG dleft = W32Min(prclDest->left, prclDest->right);
  LONG dtop = W32Min(prclDest->top, prclDest->bottom);
  LONG adw = dw < 0 ? -dw : dw;
  LONG adh = dh < 0 ? -dh : dh;
  BOOLEAN flip_x = (dw < 0) != (sw < 0);
  BOOLEAN flip_y = (dh < 0) != (sh < 0);
  LONG sleft = W32Min(prclSrc->left, prclSrc->right);
  LONG stop = W32Min(prclSrc->top, prclSrc->bottom);
  LONG asw = sw < 0 ? -sw : sw;
  LONG ash = sh < 0 ? -sh : sh;
  BOOLEAN trivial_xlo = !pxlo || (pxlo->flXlate & XO_TRIVIAL) != 0;
  BOOLEAN fast32_copy = !psoMask && fore_rop == 0xCC && trivial_xlo &&
                        !flip_x && psoDest->pvScan0 && psoSrc->pvScan0 &&
                        psoDest->iBitmapFormat == BMF_32BPP &&
                        psoSrc->iBitmapFormat == BMF_32BPP &&
                        sleft >= 0 && stop >= 0 &&
                        sleft + asw <= psoSrc->sizlBitmap.cx &&
                        stop + ash <= psoSrc->sizlBitmap.cy;
  ULONG64 sx_step = ((ULONG64)(ULONG)asw << 32) / (ULONG64)(ULONG)adw;

  for (ULONG i = 0; i < clip.Count; i++) {
    RECT r = clip.Rects[i];
    if (fast32_copy) {
      ULONG64 sx_base = ((ULONG64)(ULONG)(r.left - dleft) *
                         (ULONG64)(ULONG)asw << 32) /
                        (ULONG64)(ULONG)adw;
      for (LONG y = r.top; y < r.bottom; y++) {
        LONG dy = flip_y ? (adh - 1 - (y - dtop)) : (y - dtop);
        LONG sy = stop + (LONG)(((LONG64)dy * ash) / adh);
        ULONG *d_row = (ULONG *)((UCHAR *)psoDest->pvScan0 +
                                 (LONG_PTR)y * psoDest->lDelta);
        const ULONG *s_row =
            (const ULONG *)((const UCHAR *)psoSrc->pvScan0 +
                            (LONG_PTR)sy * psoSrc->lDelta) +
            sleft;
        ULONG64 sx_fp = sx_base;
        for (LONG x = r.left; x < r.right; x++) {
          d_row[x] = s_row[sx_fp >> 32];
          sx_fp += sx_step;
        }
      }
      continue;
    }

    for (LONG y = r.top; y < r.bottom; y++) {
      LONG dy = flip_y ? (adh - 1 - (y - dtop)) : (y - dtop);
      LONG sy = stop + (LONG)(((LONG64)dy * ash) / adh);
      for (LONG x = r.left; x < r.right; x++) {
        LONG dx = flip_x ? (adw - 1 - (x - dleft)) : (x - dleft);
        LONG sx = sleft + (LONG)(((LONG64)dx * asw) / adw);

        BYTE rop3 = fore_rop;
        if (psoMask && pptlMask) {
          ULONG m = eng_surf_get_raw(psoMask,
                                     pptlMask->x + (sx - sleft),
                                     pptlMask->y + (sy - stop));
          rop3 = m ? fore_rop : back_rop;
        }

        if (rop3 == 0xAA) {
          continue;
        }

        ULONG s = eng_surf_get_raw(psoSrc, sx, sy);
        if (!trivial_xlo) {
          s = XLATEOBJ_iXlate(pxlo, s);
        }
        else if (psoSrc->iBitmapFormat != psoDest->iBitmapFormat) {
          s = eng_bgra_to_raw(psoDest->iBitmapFormat,
                              eng_raw_to_bgra(psoSrc->iBitmapFormat, s));
        }

        ULONG d = eng_surf_get_raw(psoDest, x, y);
        eng_surf_put_raw(psoDest, x, y, eng_rop3(rop3, d, s, pat));
      }
    }
  }

  eng_surf_dirty(psoDest, &clip.Extents);
  eng_clip_free(&clip);
  return TRUE;
}

BOOL NTAPI EngStretchBlt(SURFOBJ *psoDest, SURFOBJ *psoSrc, SURFOBJ *psoMask,
                         CLIPOBJ *pco, XLATEOBJ *pxlo, COLORADJUSTMENT *pca,
                         POINTL *pptlHTOrg, RECTL *prclDest, RECTL *prclSrc,
                         POINTL *pptlMask, ULONG iMode)
{
  return EngStretchBltROP(psoDest, psoSrc, psoMask, pco, pxlo, pca, pptlHTOrg,
                          prclDest, prclSrc, pptlMask, iMode, nullptr,
                          0x0000CCCCu);
}

BOOL NTAPI EngTransparentBlt(SURFOBJ *psoDst, SURFOBJ *psoSrc, CLIPOBJ *pco,
                             XLATEOBJ *pxlo, RECTL *prclDst, RECTL *prclSrc,
                             ULONG iTransColor, ULONG ulReserved)
{
  (void)ulReserved;
  if (!psoDst || !psoSrc || !prclDst || !prclSrc) {
    return FALSE;
  }

  LONG dw = prclDst->right - prclDst->left;
  LONG dh = prclDst->bottom - prclDst->top;
  LONG sw = prclSrc->right - prclSrc->left;
  LONG sh = prclSrc->bottom - prclSrc->top;
  if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) {
    return TRUE;
  }

  ENG_CLIP_LIST clip;
  if (!eng_build_clip(pco, psoDst, prclDst, &clip)) {
    return TRUE;
  }

  ULONG mask = psoSrc->iBitmapFormat == BMF_32BPP ? 0x00FFFFFFu : 0xFFFFFFFFu;
  ULONG trans = iTransColor & mask;
  BOOLEAN trivial_xlo = !pxlo || (pxlo->flXlate & XO_TRIVIAL) != 0;
  BOOLEAN fast32 = trivial_xlo &&
                   psoDst->iBitmapFormat == BMF_32BPP &&
                   psoSrc->iBitmapFormat == BMF_32BPP &&
                   psoDst->pvScan0 != nullptr &&
                   psoSrc->pvScan0 != nullptr &&
                   prclSrc->left >= 0 && prclSrc->top >= 0 &&
                   prclSrc->right <= psoSrc->sizlBitmap.cx &&
                   prclSrc->bottom <= psoSrc->sizlBitmap.cy;
  ULONG64 sx_step = ((ULONG64)(ULONG)sw << 32) / (ULONG64)(ULONG)dw;

  for (ULONG i = 0; i < clip.Count; i++) {
    RECT r = clip.Rects[i];
    if (fast32 && dw == sw && dh == sh) {
      LONG dx_off = prclSrc->left - prclDst->left;
      LONG dy_off = prclSrc->top - prclDst->top;
      for (LONG y = r.top; y < r.bottom; y++) {
        ULONG *d_row = (ULONG *)((UCHAR *)psoDst->pvScan0 +
                                 (LONG_PTR)y * psoDst->lDelta);
        const ULONG *s_row =
            (const ULONG *)((const UCHAR *)psoSrc->pvScan0 +
                            (LONG_PTR)(y + dy_off) * psoSrc->lDelta);
        for (LONG x = r.left; x < r.right; x++) {
          ULONG s = s_row[x + dx_off];
          if ((s & 0x00FFFFFFu) != trans) {
            d_row[x] = s;
          }
        }
      }
      continue;
    }

    ULONG64 sx_base = ((ULONG64)(ULONG)(r.left - prclDst->left) *
                       (ULONG64)(ULONG)sw << 32) /
                      (ULONG64)(ULONG)dw;
    if (fast32) {
      for (LONG y = r.top; y < r.bottom; y++) {
        LONG sy = prclSrc->top + (LONG)(((LONG64)(y - prclDst->top) * sh) / dh);
        ULONG *d_row = (ULONG *)((UCHAR *)psoDst->pvScan0 +
                                 (LONG_PTR)y * psoDst->lDelta);
        const ULONG *s_row =
            (const ULONG *)((const UCHAR *)psoSrc->pvScan0 +
                            (LONG_PTR)sy * psoSrc->lDelta) +
            prclSrc->left;
        ULONG64 sx_fp = sx_base;
        for (LONG x = r.left; x < r.right; x++) {
          ULONG s = s_row[sx_fp >> 32];
          sx_fp += sx_step;
          if ((s & 0x00FFFFFFu) != trans) {
            d_row[x] = s;
          }
        }
      }
      continue;
    }

    for (LONG y = r.top; y < r.bottom; y++) {
      LONG sy = prclSrc->top + (LONG)(((LONG64)(y - prclDst->top) * sh) / dh);
      ULONG64 sx_fp = sx_base;
      for (LONG x = r.left; x < r.right; x++) {
        LONG sx = prclSrc->left + (LONG)(sx_fp >> 32);
        sx_fp += sx_step;
        ULONG s = eng_surf_get_raw(psoSrc, sx, sy);
        if ((s & mask) == trans) {
          continue;
        }

        if (!trivial_xlo) {
          s = XLATEOBJ_iXlate(pxlo, s);
        }
        else if (psoSrc->iBitmapFormat != psoDst->iBitmapFormat) {
          s = eng_bgra_to_raw(psoDst->iBitmapFormat,
                              eng_raw_to_bgra(psoSrc->iBitmapFormat, s));
        }

        eng_surf_put_raw(psoDst, x, y, s);
      }
    }
  }

  eng_surf_dirty(psoDst, &clip.Extents);
  eng_clip_free(&clip);
  return TRUE;
}

BOOL NTAPI EngPlgBlt(SURFOBJ *psoTrg, SURFOBJ *psoSrc, SURFOBJ *psoMsk,
                     CLIPOBJ *pco, XLATEOBJ *pxlo, COLORADJUSTMENT *pca,
                     POINTL *pptlBrushOrg, POINTFIX *pptfx, RECTL *prcl,
                     POINTL *pptl, ULONG iMode)
{
  (void)pca;
  (void)pptlBrushOrg;
  (void)iMode;
  if (!psoTrg || !psoSrc || !pptfx || !prcl) {
    return FALSE;
  }

  LONG sw = prcl->right - prcl->left;
  LONG sh = prcl->bottom - prcl->top;
  if (sw <= 0 || sh <= 0) {
    return TRUE;
  }

  double ax = (double)pptfx[0].x / 16.0;
  double ay = (double)pptfx[0].y / 16.0;
  double bx = (double)pptfx[1].x / 16.0;
  double by = (double)pptfx[1].y / 16.0;
  double cx = (double)pptfx[2].x / 16.0;
  double cy = (double)pptfx[2].y / 16.0;
  double dx = bx + cx - ax;
  double dy = by + cy - ay;

  double ux = bx - ax;
  double uy = by - ay;
  double vx = cx - ax;
  double vy = cy - ay;
  double det = ux * vy - uy * vx;
  if (det == 0.0) {
    return TRUE;
  }

  double minx = ax;
  double maxx = ax;
  double miny = ay;
  double maxy = ay;
  double xs[3] = {bx, cx, dx};
  double ys[3] = {by, cy, dy};
  for (int k = 0; k < 3; k++) {
    if (xs[k] < minx) {
      minx = xs[k];
    }
    if (xs[k] > maxx) {
      maxx = xs[k];
    }
    if (ys[k] < miny) {
      miny = ys[k];
    }
    if (ys[k] > maxy) {
      maxy = ys[k];
    }
  }

  RECTL bounds = {(LONG)minx - 1, (LONG)miny - 1,
                  (LONG)maxx + 2, (LONG)maxy + 2};
  ENG_CLIP_LIST clip;
  if (!eng_build_clip(pco, psoTrg, &bounds, &clip)) {
    return TRUE;
  }

  double inv_det = 1.0 / det;
  BOOLEAN trivial_xlo = !pxlo || (pxlo->flXlate & XO_TRIVIAL) != 0;
  for (ULONG i = 0; i < clip.Count; i++) {
    RECT r = clip.Rects[i];
    for (LONG y = r.top; y < r.bottom; y++) {
      double py = (double)y + 0.5 - ay;
      for (LONG x = r.left; x < r.right; x++) {
        double px = (double)x + 0.5 - ax;
        double u = (px * vy - py * vx) * inv_det;
        double v = (ux * py - uy * px) * inv_det;
        if (u < 0.0 || u >= 1.0 || v < 0.0 || v >= 1.0) {
          continue;
        }

        LONG sx = prcl->left + (LONG)(u * (double)sw);
        LONG sy = prcl->top + (LONG)(v * (double)sh);
        if (psoMsk && pptl) {
          if (!eng_surf_get_raw(psoMsk, pptl->x + (sx - prcl->left),
                                pptl->y + (sy - prcl->top))) {
            continue;
          }
        }

        ULONG s = eng_surf_get_raw(psoSrc, sx, sy);
        if (!trivial_xlo) {
          s = XLATEOBJ_iXlate(pxlo, s);
        }
        else if (psoSrc->iBitmapFormat != psoTrg->iBitmapFormat) {
          s = eng_bgra_to_raw(psoTrg->iBitmapFormat,
                              eng_raw_to_bgra(psoSrc->iBitmapFormat, s));
        }

        eng_surf_put_raw(psoTrg, x, y, s);
      }
    }
  }

  eng_surf_dirty(psoTrg, &clip.Extents);
  eng_clip_free(&clip);
  return TRUE;
}

static LONG64 eng_edge(LONG ax, LONG ay, LONG bx, LONG by, LONG px, LONG py)
{
  return (LONG64)(px - ax) * (by - ay) - (LONG64)(py - ay) * (bx - ax);
}

BOOL NTAPI EngGradientFill(SURFOBJ *psoDest, CLIPOBJ *pco, XLATEOBJ *pxlo,
                           TRIVERTEX *pVertex, ULONG nVertex, PVOID pMesh,
                           ULONG nMesh, RECTL *prclExtents,
                           POINTL *pptlDitherOrg, ULONG ulMode)
{
  (void)pxlo;
  (void)pptlDitherOrg;
  if (!psoDest || !pVertex || !pMesh || !nVertex || !nMesh) {
    return FALSE;
  }

  ENG_CLIP_LIST clip;
  if (!eng_build_clip(pco, psoDest, prclExtents, &clip)) {
    return TRUE;
  }

  BOOLEAN fast32 = psoDest->iBitmapFormat == BMF_32BPP &&
                   psoDest->pvScan0 != nullptr;

  if (ulMode == GRADIENT_FILL_RECT_H || ulMode == GRADIENT_FILL_RECT_V) {
    const GRADIENT_RECT *rects = (const GRADIENT_RECT *)pMesh;
    for (ULONG m = 0; m < nMesh; m++) {
      if (rects[m].UpperLeft >= nVertex || rects[m].LowerRight >= nVertex) {
        continue;
      }

      TRIVERTEX v0 = pVertex[rects[m].UpperLeft];
      TRIVERTEX v1 = pVertex[rects[m].LowerRight];
      RECT g = {
        W32Min(v0.x, v1.x), W32Min(v0.y, v1.y),
        W32Max(v0.x, v1.x), W32Max(v0.y, v1.y),
      };
      if (RectEmpty(&g)) {
        continue;
      }

      LONG span = ulMode == GRADIENT_FILL_RECT_H ? (v1.x - v0.x)
                                                 : (v1.y - v0.y);
      if (!span) {
        continue;
      }

      for (ULONG c = 0; c < clip.Count; c++) {
        RECT r;
        if (!RectIntersect(&r, &clip.Rects[c], &g)) {
          continue;
        }

        if (fast32 && ulMode == GRADIENT_FILL_RECT_V) {
          LONG w = r.right - r.left;
          for (LONG y = r.top; y < r.bottom; y++) {
            LONG64 pos = y - v0.y;
            LONG64 r16 = v0.Red + ((LONG64)(v1.Red - v0.Red) * pos) / span;
            LONG64 g16 = v0.Green +
                         ((LONG64)(v1.Green - v0.Green) * pos) / span;
            LONG64 b16 = v0.Blue + ((LONG64)(v1.Blue - v0.Blue) * pos) / span;
            ULONG bgra = 0xFF000000u | (((ULONG)(r16 >> 8) & 0xFFu) << 16) |
                         (((ULONG)(g16 >> 8) & 0xFFu) << 8) |
                         ((ULONG)(b16 >> 8) & 0xFFu);
            ULONG *dst = (ULONG *)((UCHAR *)psoDest->pvScan0 +
                                   (LONG_PTR)y * psoDest->lDelta) +
                         r.left;
            eng_fill_u32(dst, w, bgra);
          }
          continue;
        }

        if (fast32 && ulMode == GRADIENT_FILL_RECT_H) {
          LONG w = r.right - r.left;
          ULONG *first = (ULONG *)((UCHAR *)psoDest->pvScan0 +
                                   (LONG_PTR)r.top * psoDest->lDelta) +
                         r.left;
          for (LONG x = r.left; x < r.right; x++) {
            LONG64 pos = x - v0.x;
            LONG64 r16 = v0.Red + ((LONG64)(v1.Red - v0.Red) * pos) / span;
            LONG64 g16 = v0.Green +
                         ((LONG64)(v1.Green - v0.Green) * pos) / span;
            LONG64 b16 = v0.Blue + ((LONG64)(v1.Blue - v0.Blue) * pos) / span;
            first[x - r.left] = 0xFF000000u |
                                (((ULONG)(r16 >> 8) & 0xFFu) << 16) |
                                (((ULONG)(g16 >> 8) & 0xFFu) << 8) |
                                ((ULONG)(b16 >> 8) & 0xFFu);
          }
          SIZE_T bytes = (SIZE_T)w * 4u;
          for (LONG y = r.top + 1; y < r.bottom; y++) {
            ULONG *dst = (ULONG *)((UCHAR *)psoDest->pvScan0 +
                                   (LONG_PTR)y * psoDest->lDelta) +
                         r.left;
            memcpy(dst, first, bytes);
          }
          continue;
        }

        for (LONG y = r.top; y < r.bottom; y++) {
          for (LONG x = r.left; x < r.right; x++) {
            LONG64 pos = ulMode == GRADIENT_FILL_RECT_H ? (x - v0.x)
                                                        : (y - v0.y);
            LONG64 r16 = v0.Red + ((LONG64)(v1.Red - v0.Red) * pos) / span;
            LONG64 g16 = v0.Green +
                         ((LONG64)(v1.Green - v0.Green) * pos) / span;
            LONG64 b16 = v0.Blue + ((LONG64)(v1.Blue - v0.Blue) * pos) / span;
            ULONG bgra = 0xFF000000u | (((ULONG)(r16 >> 8) & 0xFFu) << 16) |
                         (((ULONG)(g16 >> 8) & 0xFFu) << 8) |
                         ((ULONG)(b16 >> 8) & 0xFFu);
            eng_surf_put_raw(psoDest, x, y,
                             eng_bgra_to_raw(psoDest->iBitmapFormat, bgra));
          }
        }
      }
    }
  }
  else if (ulMode == GRADIENT_FILL_TRIANGLE) {
    const GRADIENT_TRIANGLE *tris = (const GRADIENT_TRIANGLE *)pMesh;
    for (ULONG m = 0; m < nMesh; m++) {
      if (tris[m].Vertex1 >= nVertex || tris[m].Vertex2 >= nVertex ||
          tris[m].Vertex3 >= nVertex) {
        continue;
      }

      TRIVERTEX v0 = pVertex[tris[m].Vertex1];
      TRIVERTEX v1 = pVertex[tris[m].Vertex2];
      TRIVERTEX v2 = pVertex[tris[m].Vertex3];
      LONG64 area = eng_edge(v0.x, v0.y, v1.x, v1.y, v2.x, v2.y);
      if (!area) {
        continue;
      }

      if (area < 0) {
        TRIVERTEX tmp = v1;
        v1 = v2;
        v2 = tmp;
        area = -area;
      }

      RECT g = {
        W32Min(v0.x, W32Min(v1.x, v2.x)),
        W32Min(v0.y, W32Min(v1.y, v2.y)),
        W32Max(v0.x, W32Max(v1.x, v2.x)),
        W32Max(v0.y, W32Max(v1.y, v2.y)),
      };
      for (ULONG c = 0; c < clip.Count; c++) {
        RECT r;
        if (!RectIntersect(&r, &clip.Rects[c], &g)) {
          continue;
        }

        for (LONG y = r.top; y < r.bottom; y++) {
          for (LONG x = r.left; x < r.right; x++) {
            LONG64 w0 = eng_edge(v1.x, v1.y, v2.x, v2.y, x, y);
            LONG64 w1 = eng_edge(v2.x, v2.y, v0.x, v0.y, x, y);
            LONG64 w2 = eng_edge(v0.x, v0.y, v1.x, v1.y, x, y);
            if (w0 < 0 || w1 < 0 || w2 < 0) {
              continue;
            }

            LONG64 r16 = (w0 * v0.Red + w1 * v1.Red + w2 * v2.Red) / area;
            LONG64 g16 = (w0 * v0.Green + w1 * v1.Green + w2 * v2.Green) / area;
            LONG64 b16 = (w0 * v0.Blue + w1 * v1.Blue + w2 * v2.Blue) / area;
            ULONG bgra = 0xFF000000u | (((ULONG)(r16 >> 8) & 0xFFu) << 16) |
                         (((ULONG)(g16 >> 8) & 0xFFu) << 8) |
                         ((ULONG)(b16 >> 8) & 0xFFu);
            eng_surf_put_raw(psoDest, x, y,
                             eng_bgra_to_raw(psoDest->iBitmapFormat, bgra));
          }
        }
      }
    }
  }
  else {
    eng_clip_free(&clip);
    return FALSE;
  }

  eng_surf_dirty(psoDest, &clip.Extents);
  eng_clip_free(&clip);
  return TRUE;
}

BOOL NTAPI EngLineTo(SURFOBJ *pso, CLIPOBJ *pco, BRUSHOBJ *pbo, LONG x1,
                     LONG y1, LONG x2, LONG y2, RECTL *prclBounds, MIX mix)
{
  if (!pso) {
    return FALSE;
  }

  ENG_CLIP_LIST clip;
  if (!eng_build_clip(pco, pso, prclBounds, &clip)) {
    return TRUE;
  }

  BYTE rop2 = (BYTE)(mix & 0xFFu);
  ULONG color = pbo ? pbo->iSolidColor : 0;
  LONG dx = x2 > x1 ? (x2 - x1) : (x1 - x2);
  LONG dy = y2 > y1 ? (y2 - y1) : (y1 - y2);
  LONG sx = x1 < x2 ? 1 : -1;
  LONG sy = y1 < y2 ? 1 : -1;
  LONG err = dx - dy;
  LONG x = x1;
  LONG y = y1;

  for (;;) {
    if (x == x2 && y == y2) {
      break;
    }

    if (eng_clip_pt_in(&clip, x, y)) {
      ULONG d = eng_surf_get_raw(pso, x, y);
      eng_surf_put_raw(pso, x, y, eng_rop2(rop2, d, color));
    }

    LONG e2 = 2 * err;
    if (e2 > -dy) {
      err -= dy;
      x += sx;
    }

    if (e2 < dx) {
      err += dx;
      y += sy;
    }
  }

  eng_surf_dirty(pso, &clip.Extents);
  eng_clip_free(&clip);
  return TRUE;
}

BOOL NTAPI EngEraseSurface(SURFOBJ *pso, RECTL *prcl, ULONG iColor)
{
  if (!pso || !prcl) {
    return FALSE;
  }

  BRUSHOBJ bo = {iColor, nullptr, 0};
  return EngBitBlt(pso, nullptr, nullptr, nullptr, nullptr, prcl, nullptr,
                   nullptr, &bo, nullptr, 0x0000F0F0u);
}

BOOL NTAPI EngPaint(SURFOBJ *pso, CLIPOBJ *pco, BRUSHOBJ *pbo,
                    POINTL *pptlBrushOrg, MIX mix)
{
  (void)pptlBrushOrg;
  if (!pso) {
    return FALSE;
  }

  BYTE rop2 = (BYTE)(mix & 0xFFu);
  if (rop2 == R2_NOP) {
    return TRUE;
  }

  if (rop2 == R2_COPYPEN || rop2 == R2_BLACK || rop2 == R2_WHITE ||
      rop2 == R2_NOT || rop2 == R2_XORPEN) {
    RECTL full = {0, 0, pso->sizlBitmap.cx, pso->sizlBitmap.cy};
    ULONG rop4 = rop2 == R2_COPYPEN ? 0x0000F0F0u
                 : rop2 == R2_BLACK ? 0x00000000u
                 : rop2 == R2_WHITE ? 0x0000FFFFu
                 : rop2 == R2_NOT   ? 0x00005555u
                                    : 0x00005A5Au;
    return EngBitBlt(pso, nullptr, nullptr, pco, nullptr, &full, nullptr,
                     nullptr, pbo, nullptr, rop4);
  }

  ENG_CLIP_LIST clip;
  if (!eng_build_clip(pco, pso, nullptr, &clip)) {
    return TRUE;
  }

  ULONG color = pbo ? pbo->iSolidColor : 0u;
  for (ULONG i = 0; i < clip.Count; i++) {
    RECT r = clip.Rects[i];
    for (LONG y = r.top; y < r.bottom; y++) {
      for (LONG x = r.left; x < r.right; x++) {
        ULONG d = eng_surf_get_raw(pso, x, y);
        eng_surf_put_raw(pso, x, y, eng_rop2(rop2, d, color));
      }
    }
  }

  eng_surf_dirty(pso, &clip.Extents);
  eng_clip_free(&clip);
  return TRUE;
}

typedef struct _ENG_NINEGRID {
  FLONG flFlags;
  LONG ulLeftWidth;
  LONG ulRightWidth;
  LONG ulTopHeight;
  LONG ulBottomHeight;
  COLORREF crTransparent;
} ENG_NINEGRID;

static BOOL eng_ninegrid_cell(SURFOBJ *psoDst, SURFOBJ *psoSrc, CLIPOBJ *pco,
                              XLATEOBJ *pxlo, const RECTL *dst_rc,
                              const RECTL *src_rc, FLONG flags,
                              COLORREF trans_color, BLENDOBJ *pBlendObj)
{
  if (dst_rc->right <= dst_rc->left || dst_rc->bottom <= dst_rc->top ||
      src_rc->right <= src_rc->left || src_rc->bottom <= src_rc->top) {
    return TRUE;
  }

  RECTL dr = *dst_rc;
  RECTL sr = *src_rc;
  if (flags & 0x0004u) {
    BLENDOBJ bo;
    if (pBlendObj) {
      bo = *pBlendObj;
    }
    else {
      bo.BlendFunction = (BLENDFUNCTION){AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    }
    return EngAlphaBlend(psoDst, psoSrc, pco, pxlo, &dr, &sr, &bo);
  }

  if (flags & 0x0008u) {
    return EngTransparentBlt(psoDst, psoSrc, pco, pxlo, &dr, &sr,
                             ColorToPixel(trans_color), 0);
  }

  if (pBlendObj && pBlendObj->BlendFunction.SourceConstantAlpha != 255u) {
    return EngAlphaBlend(psoDst, psoSrc, pco, pxlo, &dr, &sr, pBlendObj);
  }

  return EngStretchBlt(psoDst, psoSrc, nullptr, pco, pxlo, nullptr, nullptr,
                       &dr, &sr, nullptr, COLORONCOLOR);
}

BOOL NTAPI EngNineGrid(SURFOBJ *psoDst, SURFOBJ *psoSrc, CLIPOBJ *pco,
                       XLATEOBJ *pxlo, RECTL *prclDst, RECTL *prclSrc,
                       PVOID png_ptr, BLENDOBJ *pBlendObj, PVOID pvReserved)
{
  (void)pvReserved;
  if (!psoDst || !psoSrc || !prclDst || !prclSrc || !png_ptr) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  if (psoSrc->iType != STYPE_BITMAP || psoSrc->iBitmapFormat != BMF_32BPP) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  const ENG_NINEGRID *ng = (const ENG_NINEGRID *)png_ptr;
  LONG sw = prclSrc->right - prclSrc->left;
  LONG sh = prclSrc->bottom - prclSrc->top;
  LONG dw = prclDst->right - prclDst->left;
  LONG dh = prclDst->bottom - prclDst->top;
  if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) {
    return TRUE;
  }

  if (ng->flFlags & 0x0001u) {
    RECTL dr = *prclDst;
    if (dw > sw) {
      dr.left += (dw - sw) / 2;
      dr.right = dr.left + sw;
    }
    if (dh > sh) {
      dr.top += (dh - sh) / 2;
      dr.bottom = dr.top + sh;
    }
    return eng_ninegrid_cell(psoDst, psoSrc, pco, pxlo, &dr, prclSrc,
                             ng->flFlags, ng->crTransparent, pBlendObj);
  }

  LONG lw = ng->ulLeftWidth > 0 ? ng->ulLeftWidth : 0;
  LONG rw = ng->ulRightWidth > 0 ? ng->ulRightWidth : 0;
  LONG th = ng->ulTopHeight > 0 ? ng->ulTopHeight : 0;
  LONG bh = ng->ulBottomHeight > 0 ? ng->ulBottomHeight : 0;
  if (lw + rw > sw) {
    lw = (LONG)(((LONG64)lw * sw) / (lw + rw));
    rw = sw - lw;
  }
  if (th + bh > sh) {
    th = (LONG)(((LONG64)th * sh) / (th + bh));
    bh = sh - th;
  }

  LONG dlw = lw;
  LONG drw = rw;
  LONG dth = th;
  LONG dbh = bh;
  if (dlw + drw > dw) {
    dlw = (LONG)(((LONG64)dlw * dw) / (dlw + drw));
    drw = dw - dlw;
  }
  if (dth + dbh > dh) {
    dth = (LONG)(((LONG64)dth * dh) / (dth + dbh));
    dbh = dh - dth;
  }

  LONG sx[4] = {
    prclSrc->left, prclSrc->left + lw, prclSrc->right - rw, prclSrc->right,
  };
  LONG sy[4] = {
    prclSrc->top, prclSrc->top + th, prclSrc->bottom - bh, prclSrc->bottom,
  };
  LONG dx[4] = {
    prclDst->left, prclDst->left + dlw, prclDst->right - drw, prclDst->right,
  };
  LONG dy[4] = {
    prclDst->top, prclDst->top + dth, prclDst->bottom - dbh, prclDst->bottom,
  };

  for (int row = 0; row < 3; row++) {
    for (int col = 0; col < 3; col++) {
      RECTL sr = {sx[col], sy[row], sx[col + 1], sy[row + 1]};
      RECTL dr = {dx[col], dy[row], dx[col + 1], dy[row + 1]};
      if ((ng->flFlags & 0x0002u) && (row == 1 || col == 1) &&
          sr.right > sr.left && sr.bottom > sr.top &&
          dr.right > dr.left && dr.bottom > dr.top) {
        LONG tw = sr.right - sr.left;
        LONG th_cell = sr.bottom - sr.top;
        for (LONG ty = dr.top; ty < dr.bottom; ty += th_cell) {
          LONG ch = W32Min(th_cell, dr.bottom - ty);
          for (LONG tx = dr.left; tx < dr.right; tx += tw) {
            LONG cw = W32Min(tw, dr.right - tx);
            RECTL tdr = {tx, ty, tx + cw, ty + ch};
            RECTL tsr = {sr.left, sr.top, sr.left + cw, sr.top + ch};
            if (!eng_ninegrid_cell(psoDst, psoSrc, pco, pxlo, &tdr, &tsr,
                                   ng->flFlags, ng->crTransparent, pBlendObj)) {
              return FALSE;
            }
          }
        }
      }
      else if (!eng_ninegrid_cell(psoDst, psoSrc, pco, pxlo, &dr, &sr,
                                  ng->flFlags, ng->crTransparent, pBlendObj)) {
        return FALSE;
      }
    }
  }

  return TRUE;
}

BOOL NTAPI NtGdiEngCopyBits(SURFOBJ *psoDest, SURFOBJ *psoSrc, CLIPOBJ *pco,
                            XLATEOBJ *pxlo, RECTL *prclDest, POINTL *pptlSrc)
{
  if (!eng_is_kernel_ptr(psoDest) || !eng_is_kernel_ptr(psoSrc)) {
    return FALSE;
  }

  RECTL dst_rcl;
  POINTL src_pt;
  if (!eng_copy_in(&dst_rcl, prclDest, sizeof(dst_rcl)) ||
      !eng_copy_in(&src_pt, pptlSrc, sizeof(src_pt))) {
    return FALSE;
  }

  XLATEOBJ xlo;
  XLATEOBJ *px = nullptr;
  if (pxlo) {
    if (!eng_copy_in(&xlo, pxlo, sizeof(xlo))) {
      return FALSE;
    }

    px = &xlo;
  }

  CLIPOBJ *pc = (pco && eng_is_kernel_ptr(pco)) ? pco : nullptr;
  return EngCopyBits(psoDest, psoSrc, pc, px, &dst_rcl, &src_pt);
}

BOOL NTAPI NtGdiEngBitBlt(SURFOBJ *psoTrg, SURFOBJ *psoSrc, SURFOBJ *psoMask,
                          CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclTrg,
                          POINTL *pptlSrc, POINTL *pptlMask, BRUSHOBJ *pbo,
                          POINTL *pptlBrush, ROP4 rop4)
{
  if (!eng_is_kernel_ptr(psoTrg)) {
    return FALSE;
  }

  RECTL trg_rcl;
  if (!eng_copy_in(&trg_rcl, prclTrg, sizeof(trg_rcl))) {
    return FALSE;
  }

  POINTL src_pt, mask_pt, brush_pt;
  POINTL *psrc = nullptr;
  POINTL *pmask = nullptr;
  POINTL *pbrush = nullptr;
  if (pptlSrc && eng_copy_in(&src_pt, pptlSrc, sizeof(src_pt))) {
    psrc = &src_pt;
  }

  if (pptlMask && eng_copy_in(&mask_pt, pptlMask, sizeof(mask_pt))) {
    pmask = &mask_pt;
  }

  if (pptlBrush && eng_copy_in(&brush_pt, pptlBrush, sizeof(brush_pt))) {
    pbrush = &brush_pt;
  }

  BRUSHOBJ bo;
  BRUSHOBJ *pb = nullptr;
  if (pbo && eng_copy_in(&bo, pbo, sizeof(bo))) {
    pb = &bo;
  }

  XLATEOBJ xlo;
  XLATEOBJ *px = nullptr;
  if (pxlo && eng_copy_in(&xlo, pxlo, sizeof(xlo))) {
    px = &xlo;
  }

  SURFOBJ *src = (psoSrc && eng_is_kernel_ptr(psoSrc)) ? psoSrc : nullptr;
  SURFOBJ *msk = (psoMask && eng_is_kernel_ptr(psoMask)) ? psoMask : nullptr;
  CLIPOBJ *pc = (pco && eng_is_kernel_ptr(pco)) ? pco : nullptr;
  return EngBitBlt(psoTrg, src, msk, pc, px, &trg_rcl, psrc, pmask, pb, pbrush,
                   rop4);
}

BOOL NTAPI NtGdiEngAlphaBlend(SURFOBJ *psoDest, SURFOBJ *psoSrc, CLIPOBJ *pco,
                              XLATEOBJ *pxlo, RECTL *prclDest, RECTL *prclSrc,
                              BLENDOBJ *pBlendObj)
{
  if (!eng_is_kernel_ptr(psoDest) || !eng_is_kernel_ptr(psoSrc)) {
    return FALSE;
  }

  RECTL dst_rcl, src_rcl;
  BLENDOBJ bo;
  if (!eng_copy_in(&dst_rcl, prclDest, sizeof(dst_rcl)) ||
      !eng_copy_in(&src_rcl, prclSrc, sizeof(src_rcl)) ||
      !eng_copy_in(&bo, pBlendObj, sizeof(bo))) {
    return FALSE;
  }

  XLATEOBJ xlo;
  XLATEOBJ *px = (pxlo && eng_copy_in(&xlo, pxlo, sizeof(xlo))) ? &xlo
                                                                : nullptr;
  CLIPOBJ *pc = (pco && eng_is_kernel_ptr(pco)) ? pco : nullptr;
  return EngAlphaBlend(psoDest, psoSrc, pc, px, &dst_rcl, &src_rcl, &bo);
}

BOOL NTAPI NtGdiEngStretchBltROP(SURFOBJ *psoDest, SURFOBJ *psoSrc,
                                 SURFOBJ *psoMask, CLIPOBJ *pco,
                                 XLATEOBJ *pxlo, COLORADJUSTMENT *pca,
                                 POINTL *pptlHTOrg, RECTL *prclDest,
                                 RECTL *prclSrc, POINTL *pptlMask, ULONG iMode,
                                 BRUSHOBJ *pbo, DWORD rop4)
{
  if (!eng_is_kernel_ptr(psoDest) || !eng_is_kernel_ptr(psoSrc)) {
    return FALSE;
  }

  RECTL dst_rcl, src_rcl;
  if (!eng_copy_in(&dst_rcl, prclDest, sizeof(dst_rcl)) ||
      !eng_copy_in(&src_rcl, prclSrc, sizeof(src_rcl))) {
    return FALSE;
  }

  COLORADJUSTMENT ca;
  COLORADJUSTMENT *pca_k = (pca && eng_copy_in(&ca, pca, sizeof(ca))) ? &ca
                                                                      : nullptr;
  POINTL ht_pt, mask_pt;
  POINTL *pht = (pptlHTOrg && eng_copy_in(&ht_pt, pptlHTOrg, sizeof(ht_pt)))
                    ? &ht_pt
                    : nullptr;
  POINTL *pmask = (pptlMask && eng_copy_in(&mask_pt, pptlMask, sizeof(mask_pt)))
                      ? &mask_pt
                      : nullptr;
  BRUSHOBJ bo;
  BRUSHOBJ *pb = (pbo && eng_copy_in(&bo, pbo, sizeof(bo))) ? &bo : nullptr;
  XLATEOBJ xlo;
  XLATEOBJ *px = (pxlo && eng_copy_in(&xlo, pxlo, sizeof(xlo))) ? &xlo
                                                                : nullptr;
  SURFOBJ *msk = (psoMask && eng_is_kernel_ptr(psoMask)) ? psoMask : nullptr;
  CLIPOBJ *pc = (pco && eng_is_kernel_ptr(pco)) ? pco : nullptr;
  return EngStretchBltROP(psoDest, psoSrc, msk, pc, px, pca_k, pht, &dst_rcl,
                          &src_rcl, pmask, iMode, pb, rop4);
}

BOOL NTAPI NtGdiEngStretchBlt(SURFOBJ *psoDest, SURFOBJ *psoSrc,
                              SURFOBJ *psoMask, CLIPOBJ *pco, XLATEOBJ *pxlo,
                              COLORADJUSTMENT *pca, POINTL *pptlHTOrg,
                              RECTL *prclDest, RECTL *prclSrc, POINTL *pptlMask,
                              ULONG iMode)
{
  return NtGdiEngStretchBltROP(psoDest, psoSrc, psoMask, pco, pxlo, pca,
                               pptlHTOrg, prclDest, prclSrc, pptlMask, iMode,
                               nullptr, 0x0000CCCCu);
}

BOOL NTAPI NtGdiEngTransparentBlt(SURFOBJ *psoDst, SURFOBJ *psoSrc,
                                  CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclDst,
                                  RECTL *prclSrc, ULONG iTransColor,
                                  ULONG ulReserved)
{
  if (!eng_is_kernel_ptr(psoDst) || !eng_is_kernel_ptr(psoSrc)) {
    return FALSE;
  }

  RECTL dst_rcl, src_rcl;
  if (!eng_copy_in(&dst_rcl, prclDst, sizeof(dst_rcl)) ||
      !eng_copy_in(&src_rcl, prclSrc, sizeof(src_rcl))) {
    return FALSE;
  }

  XLATEOBJ xlo;
  XLATEOBJ *px = (pxlo && eng_copy_in(&xlo, pxlo, sizeof(xlo))) ? &xlo
                                                                : nullptr;
  CLIPOBJ *pc = (pco && eng_is_kernel_ptr(pco)) ? pco : nullptr;
  return EngTransparentBlt(psoDst, psoSrc, pc, px, &dst_rcl, &src_rcl,
                           iTransColor, ulReserved);
}

BOOL NTAPI NtGdiEngPlgBlt(SURFOBJ *psoTrg, SURFOBJ *psoSrc, SURFOBJ *psoMsk,
                          CLIPOBJ *pco, XLATEOBJ *pxlo, COLORADJUSTMENT *pca,
                          POINTL *pptlBrushOrg, POINTFIX *pptfx, RECTL *prcl,
                          POINTL *pptl, ULONG iMode)
{
  if (!eng_is_kernel_ptr(psoTrg) || !eng_is_kernel_ptr(psoSrc)) {
    return FALSE;
  }

  POINTFIX pts[3];
  RECTL src_rcl;
  if (!eng_copy_in(pts, pptfx, sizeof(pts)) ||
      !eng_copy_in(&src_rcl, prcl, sizeof(src_rcl))) {
    return FALSE;
  }

  COLORADJUSTMENT ca;
  COLORADJUSTMENT *pca_k = (pca && eng_copy_in(&ca, pca, sizeof(ca))) ? &ca
                                                                      : nullptr;
  POINTL brush_pt, mask_pt;
  POINTL *pb = (pptlBrushOrg &&
                eng_copy_in(&brush_pt, pptlBrushOrg, sizeof(brush_pt)))
                   ? &brush_pt
                   : nullptr;
  POINTL *pm = (pptl && eng_copy_in(&mask_pt, pptl, sizeof(mask_pt)))
                   ? &mask_pt
                   : nullptr;
  XLATEOBJ xlo;
  XLATEOBJ *px = (pxlo && eng_copy_in(&xlo, pxlo, sizeof(xlo))) ? &xlo
                                                                : nullptr;
  SURFOBJ *msk = (psoMsk && eng_is_kernel_ptr(psoMsk)) ? psoMsk : nullptr;
  CLIPOBJ *pc = (pco && eng_is_kernel_ptr(pco)) ? pco : nullptr;
  return EngPlgBlt(psoTrg, psoSrc, msk, pc, px, pca_k, pb, pts, &src_rcl, pm,
                   iMode);
}

BOOL NTAPI NtGdiEngGradientFill(SURFOBJ *psoDest, CLIPOBJ *pco, XLATEOBJ *pxlo,
                                TRIVERTEX *pVertex, ULONG nVertex, PVOID pMesh,
                                ULONG nMesh, RECTL *prclExtents,
                                POINTL *pptlDitherOrg, ULONG ulMode)
{
  if (!eng_is_kernel_ptr(psoDest) || !pVertex || !pMesh || !nVertex || !nMesh ||
      nVertex > 65536 || nMesh > 65536) {
    return FALSE;
  }

  SIZE_T mesh_elem = ulMode == GRADIENT_FILL_TRIANGLE
                         ? sizeof(GRADIENT_TRIANGLE)
                         : sizeof(GRADIENT_RECT);
  TRIVERTEX *verts = W32Alloc((SIZE_T)nVertex * sizeof(TRIVERTEX));
  PVOID mesh = W32Alloc((SIZE_T)nMesh * mesh_elem);
  if (!verts || !mesh) {
    W32Free(verts);
    W32Free(mesh);
    return FALSE;
  }

  RECTL ext;
  RECTL *pext = nullptr;
  POINTL dither;
  POINTL *pd = nullptr;
  BOOL ok = eng_copy_in(verts, pVertex, (SIZE_T)nVertex * sizeof(TRIVERTEX)) &&
            eng_copy_in(mesh, pMesh, (SIZE_T)nMesh * mesh_elem);
  if (ok) {
    if (prclExtents && eng_copy_in(&ext, prclExtents, sizeof(ext))) {
      pext = &ext;
    }

    if (pptlDitherOrg && eng_copy_in(&dither, pptlDitherOrg, sizeof(dither))) {
      pd = &dither;
    }

    XLATEOBJ xlo;
    XLATEOBJ *px = (pxlo && eng_copy_in(&xlo, pxlo, sizeof(xlo))) ? &xlo
                                                                  : nullptr;
    CLIPOBJ *pc = (pco && eng_is_kernel_ptr(pco)) ? pco : nullptr;
    ok = EngGradientFill(psoDest, pc, px, verts, nVertex, mesh, nMesh, pext,
                         pd, ulMode);
  }

  W32Free(verts);
  W32Free(mesh);
  return ok;
}

BOOL NTAPI NtGdiEngLineTo(SURFOBJ *pso, CLIPOBJ *pco, BRUSHOBJ *pbo, LONG x1,
                          LONG y1, LONG x2, LONG y2, RECTL *prclBounds,
                          MIX mix)
{
  if (!eng_is_kernel_ptr(pso)) {
    return FALSE;
  }

  RECTL bounds;
  RECTL *pbnd = (prclBounds && eng_copy_in(&bounds, prclBounds, sizeof(bounds)))
                    ? &bounds
                    : nullptr;
  BRUSHOBJ bo;
  BRUSHOBJ *pb = (pbo && eng_copy_in(&bo, pbo, sizeof(bo))) ? &bo : nullptr;
  CLIPOBJ *pc = (pco && eng_is_kernel_ptr(pco)) ? pco : nullptr;
  return EngLineTo(pso, pc, pb, x1, y1, x2, y2, pbnd, mix);
}

BOOL NTAPI NtGdiEngEraseSurface(SURFOBJ *pso, RECTL *prcl, ULONG iColor)
{
  if (!eng_is_kernel_ptr(pso)) {
    return FALSE;
  }

  RECTL rcl;
  if (!eng_copy_in(&rcl, prcl, sizeof(rcl))) {
    return FALSE;
  }

  return EngEraseSurface(pso, &rcl, iColor);
}

BOOL NTAPI NtGdiEngPaint(SURFOBJ *pso, CLIPOBJ *pco, BRUSHOBJ *pbo,
                         POINTL *pptlBrushOrg, MIX mix)
{
  if (!eng_is_kernel_ptr(pso)) {
    return FALSE;
  }

  BRUSHOBJ bo = {0, nullptr, 0};
  BRUSHOBJ *pb = nullptr;
  if (pbo) {
    if (!eng_copy_in(&bo, pbo, sizeof(bo))) {
      return FALSE;
    }
    pb = &bo;
  }

  POINTL pt = {0, 0};
  POINTL *ppt = (pptlBrushOrg && eng_copy_in(&pt, pptlBrushOrg, sizeof(pt)))
                    ? &pt
                    : nullptr;
  CLIPOBJ *pc = (pco && eng_is_kernel_ptr(pco)) ? pco : nullptr;
  return EngPaint(pso, pc, pb, ppt, mix);
}

static void draw_stream_cell(DC *dc, const REGION *clip, SURFACE *src,
                             const RECT *dst_rc, const RECT *src_rc,
                             ULONG flags, ULONG trans_color)
{
  if (RectEmpty(dst_rc) || RectEmpty(src_rc)) {
    return;
  }

  LONG x0 = dst_rc->left;
  LONG y0 = dst_rc->top;
  LONG x1 = dst_rc->right;
  LONG y1 = dst_rc->bottom;
  DcLogicalToSurface(dc, &x0, &y0);
  DcLogicalToSurface(dc, &x1, &y1);
  RECT surf_dst = {x0, y0, x1, y1};

  if (flags & 0x04u) {
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    AlphaBlendSurface(dc->Surface, clip, &surf_dst, src, src_rc, bf);
  }
  else if (flags & 0x02u) {
    LONG dw = surf_dst.right - surf_dst.left;
    LONG dh = surf_dst.bottom - surf_dst.top;
    LONG sw = src_rc->right - src_rc->left;
    LONG sh = src_rc->bottom - src_rc->top;
    ULONG key = ColorToPixel(trans_color) & 0x00FFFFFFu;
    if (dw > 0 && dh > 0 && sw > 0 && sh > 0) {
      for (ULONG i = 0; i < clip->Count; i++) {
        RECT r;
        if (!RectIntersect(&r, &clip->Rects[i], &surf_dst)) {
          continue;
        }

        for (LONG y = r.top; y < r.bottom; y++) {
          LONG sy = src_rc->top +
                    (LONG)(((LONG64)(y - surf_dst.top) * sh) / dh);
          for (LONG x = r.left; x < r.right; x++) {
            LONG sx = src_rc->left +
                      (LONG)(((LONG64)(x - surf_dst.left) * sw) / dw);
            ULONG px = SurfaceGetPixel(src, sx, sy);
            if ((px & 0x00FFFFFFu) != key) {
              SurfacePutPixel(dc->Surface, x, y, px);
            }
          }
        }
      }
    }
  }
  else {
    StretchSurface(dc->Surface, clip, &surf_dst, src, src_rc, SRCCOPY,
                   dc->State.StretchMode);
  }
}

BOOL NTAPI NtGdiDrawStream(HDC hdc, ULONG cjIn, PVOID pvIn)
{
  if (!pvIn || cjIn < 4 || cjIn > 0x2710000u) {
    return FALSE;
  }

  PUCHAR buf = W32Alloc(cjIn);
  if (!buf) {
    return FALSE;
  }

  if (!NT_SUCCESS(MimeCopyFromUser(buf, pvIn, cjIn))) {
    W32Free(buf);
    return FALSE;
  }

  ULONG magic;
  memcpy(&magic, buf, 4);
  if (magic != 0x44727753u) {
    W32Free(buf);
    return FALSE;
  }

  UserEnter();
  DRAW_CONTEXT ctx;
  BOOL ok = FALSE;
  RECT dirty = {0, 0, 0, 0};
  if (begin_draw(hdc, &ctx)) {
    SURFACE *src = nullptr;
    ULONG pos = 4;
    ok = TRUE;
    while (pos + 4 <= cjIn && ok) {
      ULONG cmd;
      memcpy(&cmd, buf + pos, 4);
      if (cmd == 0) {
        if (pos + 0x18 > cjIn) {
          ok = FALSE;
          break;
        }

        pos += 0x18;
      }
      else if (cmd == 1) {
        if (pos + 8 > cjIn) {
          ok = FALSE;
          break;
        }

        LONG hbm_lo;
        memcpy(&hbm_lo, buf + pos + 4, 4);
        HBITMAP hbm = (HBITMAP)(LONG_PTR)hbm_lo;
        src = SurfaceLookup(hbm);
        if (!src) {
          ok = FALSE;
          break;
        }

        pos += 8;
      }
      else if (cmd == 9) {
        if (pos + 0x3C > cjIn || !src) {
          ok = FALSE;
          break;
        }

        RECT dst_rc, src_rc;
        ULONG flags, trans_color;
        LONG ml, mr, mt, mb;
        memcpy(&dst_rc, buf + pos + 0x04, sizeof(RECT));
        memcpy(&src_rc, buf + pos + 0x14, sizeof(RECT));
        memcpy(&flags, buf + pos + 0x24, 4);
        memcpy(&ml, buf + pos + 0x28, 4);
        memcpy(&mr, buf + pos + 0x2C, 4);
        memcpy(&mt, buf + pos + 0x30, 4);
        memcpy(&mb, buf + pos + 0x34, 4);
        memcpy(&trans_color, buf + pos + 0x38, 4);

        if ((flags & 0x20u) || (!ml && !mr && !mt && !mb)) {
          draw_stream_cell(ctx.Dc, &ctx.Clip, src, &dst_rc, &src_rc, flags,
                           trans_color);
        }
        else {
          LONG dx[4] = {dst_rc.left, dst_rc.left + ml, dst_rc.right - mr,
                        dst_rc.right};
          LONG dy[4] = {dst_rc.top, dst_rc.top + mt, dst_rc.bottom - mb,
                        dst_rc.bottom};
          LONG sx[4] = {src_rc.left, src_rc.left + ml, src_rc.right - mr,
                        src_rc.right};
          LONG sy[4] = {src_rc.top, src_rc.top + mt, src_rc.bottom - mb,
                        src_rc.bottom};
          for (int gy = 0; gy < 3; gy++) {
            for (int gx = 0; gx < 3; gx++) {
              if ((flags & 0x08u) && gx == 1 && gy == 1) {
                continue;
              }

              RECT cd = {dx[gx], dy[gy], dx[gx + 1], dy[gy + 1]};
              RECT cs = {sx[gx], sy[gy], sx[gx + 1], sy[gy + 1]};
              draw_stream_cell(ctx.Dc, &ctx.Clip, src, &cd, &cs, flags,
                               trans_color);
            }
          }
        }

        RECT sdst = DcRectToSurface(ctx.Dc, dst_rc.left, dst_rc.top,
                                    dst_rc.right, dst_rc.bottom);
        RectUnion(&dirty, &dirty, &sdst);
        pos += 0x3C;
      }
      else {
        ok = FALSE;
        break;
      }
    }
  }

  end_draw(&ctx, !RectEmpty(&dirty) ? &dirty : nullptr);
  UserLeave();
  W32Free(buf);
  return ok;
}
