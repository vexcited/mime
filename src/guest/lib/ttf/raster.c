/* outline flattening and exact area coverage rasterization. */
#include "ttf.h"
#include "ttf_internal.h"

/* largest flattening error, in pixels. */
#define FLATNESS 0.04f
#define MAX_SUBDIVISIONS 1024
/* keeps float to int conversions defined. */
#define COORD_LIMIT 4194304.0f
#define MAX_BITMAP_SIDE 16384

typedef struct Path Path;

struct Path {
    /* font units to pixels: X = xx * x + xy * y + tx, Y = yx * x + yy * y + ty. */
    float xx, xy, yx, yy, tx, ty;
    void (*line)(Path *p, float x0, float y0, float x1, float y1);

    /* contour state. */
    unsigned count;
    bool have_start, have_first_off, have_pending;
    float start_x, start_y, first_x, first_y, pend_x, pend_y, cur_x, cur_y;

    /* box mode. */
    bool any;
    float min_x, min_y, max_x, max_y;
    /* the box of every point, off the curve ones too. */
    bool cany;
    float cmin_x, cmin_y, cmax_x, cmax_y;

    /* raster mode. */
    float *acc;
    int width, height;

    /* scan mode. */
    void *segs;
    float flat;
    /* the contours as they are, for the scan converter of windows. */
    void *capture;
};

static void capture_point(Path *p, float x, float y, bool on);
static void capture_end(Path *p);

static float clampf(float v)
{
    if (!(v > -COORD_LIMIT))
        return -COORD_LIMIT;
    if (v > COORD_LIMIT)
        return COORD_LIMIT;
    return v;
}

static int ifloor(float v)
{
    v = clampf(v);
    int i = (int)v;
    return (float)i > v ? i - 1 : i;
}

static int iceil(float v)
{
    v = clampf(v);
    int i = (int)v;
    return (float)i < v ? i + 1 : i;
}

static float absf(float v)
{
    return v < 0 ? -v : v;
}

static void emit_quad(Path *p, float x0, float y0, float cx, float cy, float x1, float y1)
{
    /* distance from the curve midpoint to the chord midpoint, shrinking with the square of the steps. */
    float dev = (absf(x0 - 2 * cx + x1) + absf(y0 - 2 * cy + y1)) * 0.25f;
    int n = 1;
    float flat = p->flat > 0 ? p->flat : FLATNESS;
    while (n < MAX_SUBDIVISIONS && dev > flat * (float)(n * n))
        n++;
    float px = x0, py = y0;
    float step = 1.0f / (float)n;
    for (int i = 1; i < n; i++) {
        float t = step * (float)i, u = 1 - t;
        float x = u * u * x0 + 2 * u * t * cx + t * t * x1;
        float y = u * u * y0 + 2 * u * t * cy + t * t * y1;
        p->line(p, px, py, x, y);
        px = x;
        py = y;
    }
    p->line(p, px, py, x1, y1);
}

static void path_point(void *ctx, float fx, float fy, bool on)
{
    Path *p = ctx;
    float x = clampf(p->xx * fx + p->xy * fy + p->tx);
    float y = clampf(p->yx * fx + p->yy * fy + p->ty);

    if (!p->cany) {
        p->cmin_x = p->cmax_x = x;
        p->cmin_y = p->cmax_y = y;
        p->cany = true;
    }
    if (x < p->cmin_x) p->cmin_x = x;
    if (x > p->cmax_x) p->cmax_x = x;
    if (y < p->cmin_y) p->cmin_y = y;
    if (y > p->cmax_y) p->cmax_y = y;
    if (p->capture)
        capture_point(p, x, y, on);

    if (p->count++ == 0) {
        if (on) {
            p->start_x = p->cur_x = x;
            p->start_y = p->cur_y = y;
            p->have_start = true;
        } else {
            p->first_x = x;
            p->first_y = y;
            p->have_first_off = true;
        }
        return;
    }
    if (!p->have_start) {
        /* the contour began off-curve, so its start is this point or the implied midpoint. */
        if (on) {
            p->start_x = p->cur_x = x;
            p->start_y = p->cur_y = y;
        } else {
            p->start_x = p->cur_x = (p->first_x + x) * 0.5f;
            p->start_y = p->cur_y = (p->first_y + y) * 0.5f;
            p->pend_x = x;
            p->pend_y = y;
            p->have_pending = true;
        }
        p->have_start = true;
        return;
    }
    if (on) {
        if (p->have_pending)
            emit_quad(p, p->cur_x, p->cur_y, p->pend_x, p->pend_y, x, y);
        else
            p->line(p, p->cur_x, p->cur_y, x, y);
        p->cur_x = x;
        p->cur_y = y;
        p->have_pending = false;
    } else {
        if (p->have_pending) {
            float mx = (p->pend_x + x) * 0.5f, my = (p->pend_y + y) * 0.5f;
            emit_quad(p, p->cur_x, p->cur_y, p->pend_x, p->pend_y, mx, my);
            p->cur_x = mx;
            p->cur_y = my;
        }
        p->pend_x = x;
        p->pend_y = y;
        p->have_pending = true;
    }
}

static void path_end(void *ctx)
{
    Path *p = ctx;
    if (p->capture)
        capture_end(p);
    if (p->have_start) {
        if (p->have_first_off) {
            if (p->have_pending) {
                float mx = (p->pend_x + p->first_x) * 0.5f, my = (p->pend_y + p->first_y) * 0.5f;
                emit_quad(p, p->cur_x, p->cur_y, p->pend_x, p->pend_y, mx, my);
                p->cur_x = mx;
                p->cur_y = my;
            }
            emit_quad(p, p->cur_x, p->cur_y, p->first_x, p->first_y, p->start_x, p->start_y);
        } else if (p->have_pending) {
            emit_quad(p, p->cur_x, p->cur_y, p->pend_x, p->pend_y, p->start_x, p->start_y);
        } else {
            p->line(p, p->cur_x, p->cur_y, p->start_x, p->start_y);
        }
    }
    p->count = 0;
    p->have_start = p->have_first_off = p->have_pending = false;
}

static void box_line(Path *p, float x0, float y0, float x1, float y1)
{
    if (!p->any) {
        p->min_x = p->max_x = x0;
        p->min_y = p->max_y = y0;
        p->any = true;
    }
    if (x0 < p->min_x) p->min_x = x0;
    if (x0 > p->max_x) p->max_x = x0;
    if (y0 < p->min_y) p->min_y = y0;
    if (y0 > p->max_y) p->max_y = y0;
    if (x1 < p->min_x) p->min_x = x1;
    if (x1 > p->max_x) p->max_x = x1;
    if (y1 < p->min_y) p->min_y = y1;
    if (y1 > p->max_y) p->max_y = y1;
}

/*
 * adds a line piece within one row, with signed height d. each cell gets the part
 * of d covering the pixel right of the line and the next cell the rest, so a
 * prefix sum along the row yields coverage.
 */
static void acc_span(float *row, int width, float xa, float xb, float d)
{
    float w = (float)width;
    if (xa < 0) xa = 0;
    if (xa > w) xa = w;
    if (xb < 0) xb = 0;
    if (xb > w) xb = w;
    if (xa > xb) {
        float t = xa;
        xa = xb;
        xb = t;
    }
    int i0 = (int)xa;
    if (xb <= (float)(i0 + 1)) {
        float area = d * (1 - ((xa + xb) * 0.5f - (float)i0));
        row[i0] += area;
        row[i0 + 1] += d - area;
        return;
    }
    int i1 = (int)xb;
    if ((float)i1 == xb)
        i1--;
    float per_x = d / (xb - xa);
    float left = d;

    float part = per_x * ((float)(i0 + 1) - xa);
    float area = part * ((float)(i0 + 1) - xa) * 0.5f;
    row[i0] += area;
    row[i0 + 1] += part - area;
    left -= part;
    for (int i = i0 + 1; i < i1; i++) {
        row[i] += per_x * 0.5f;
        row[i + 1] += per_x * 0.5f;
        left -= per_x;
    }
    float frac = xb - (float)i1;
    area = left * (1 - frac * 0.5f);
    row[i1] += area;
    row[i1 + 1] += left - area;
}

static void raster_line(Path *p, float x0, float y0, float x1, float y1)
{
    if (y0 == y1)
        return;
    float dir = 1;
    if (y0 > y1) {
        float t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        dir = -1;
    }
    float h = (float)p->height;
    if (y1 <= 0 || y0 >= h)
        return;
    float dxdy = (x1 - x0) / (y1 - y0);
    float ys = y0 < 0 ? 0 : y0;
    float ye = y1 > h ? h : y1;
    int row = (int)ys;
    int last = iceil(ye) - 1;
    if (last >= p->height)
        last = p->height - 1;
    int stride = p->width + 2;
    for (; row <= last; row++) {
        float ya = (float)row > ys ? (float)row : ys;
        float yb = (float)(row + 1) < ye ? (float)(row + 1) : ye;
        if (yb <= ya)
            continue;
        float xa = x0 + (ya - y0) * dxdy;
        float xb = x0 + (yb - y0) * dxdy;
        acc_span(p->acc + (size_t)row * (size_t)stride, p->width, xa, xb, (yb - ya) * dir);
    }
}

static bool params_ok(const MimeTtfRenderParams *r)
{
    /* the negated comparisons also reject nan. */
    if (!(r->embolden >= 0) || !(r->embolden < 1e4f))
        return false;
    if (r->hinter && !r->use_matrix) {
        if (!(r->oblique > -16 && r->oblique < 16))
            return false;
    } else if (r->use_matrix) {
        if (!(absf(r->xx) < 1e4f) || !(absf(r->xy) < 1e4f) || !(absf(r->yx) < 1e4f) || !(absf(r->yy) < 1e4f))
            return false;
    } else {
        if (!(r->scale_x > 0) || !(r->scale_y > 0) || !(r->scale_x < 1e4f) || !(r->scale_y < 1e4f))
            return false;
        if (!(r->oblique > -16 && r->oblique < 16))
            return false;
    }
    if (!(absf(r->shift_x) < 1e6f) || !(absf(r->shift_y) < 1e6f))
        return false;
    return true;
}

static bool walk(const MimeTtfFont *font, const MimeTtfRenderParams *r, uint16_t glyph, const MimeTtfSink *sink)
{
    int bx = r->bold_x > 0 ? r->bold_x : 0, by = r->bold_y > 0 ? r->bold_y : 0;
    if (r->hinter)
        return mime_ttf_hint_walk(r->hinter, glyph, bx, by, sink);
    if ((bx || by) && !r->use_matrix && r->bold_alloc)
        return mime_ttf_walk_bold(font, r->bold_alloc, glyph, r->scale_x, r->scale_y, r->scale_x, r->scale_y, bx, by,
                                  sink);
    return mime_ttf_walk_outline(font, glyph, sink);
}

static void path_init(Path *p, const MimeTtfRenderParams *r, float tx, float ty)
{
    __builtin_memset(p, 0, sizeof(*p));
    if (r->hinter && !r->use_matrix) {
        /* the hinted outline is already in pixels with y up. */
        p->xx = 1;
        p->xy = r->oblique;
        p->yx = 0;
        p->yy = -1;
    } else if (r->use_matrix) {
        p->xx = r->xx;
        p->xy = r->xy;
        p->yx = r->yx;
        p->yy = r->yy;
    } else {
        p->xx = r->scale_x;
        p->xy = r->scale_x * r->oblique;
        p->yx = 0;
        p->yy = -r->scale_y;
    }
    if (r->over_x > 1) {
        p->xx *= (float)r->over_x;
        p->xy *= (float)r->over_x;
    }
    if (r->over_y > 1) {
        p->yx *= (float)r->over_y;
        p->yy *= (float)r->over_y;
    }
    p->tx = tx;
    p->ty = ty;
}

bool mime_ttf_glyph_box_ex(const MimeTtfFont *font, uint16_t glyph, const MimeTtfRenderParams *params, int *x0,
                           int *y0, int *x1, int *y1)
{
    int b[4] = {0, 0, 0, 0};
    bool ok = false;
    if (font && params && params_ok(params)) {
        Path p;
        path_init(&p, params, params->shift_x, params->shift_y);
        p.line = box_line;
        MimeTtfSink sink = {path_point, path_end, &p};
        ok = walk(font, params, glyph, &sink);
        if (ok && p.any) {
            b[0] = ifloor(p.min_x);
            b[1] = ifloor(p.min_y);
            b[2] = iceil(p.max_x + params->embolden);
            b[3] = iceil(p.max_y);
            if (b[2] - b[0] > MAX_BITMAP_SIDE || b[3] - b[1] > MAX_BITMAP_SIDE) {
                ok = false;
                b[0] = b[1] = b[2] = b[3] = 0;
            }
        }
    }
    if (x0) *x0 = b[0];
    if (y0) *y0 = b[1];
    if (x1) *x1 = b[2];
    if (y1) *y1 = b[3];
    return ok;
}

bool mime_ttf_glyph_control_extent(const MimeTtfFont *font, uint16_t glyph, const MimeTtfRenderParams *params,
                                   float *x0, float *x1)
{
    float lo = 0, hi = 0;
    bool ok = false;
    if (font && params && params_ok(params)) {
        Path p;
        path_init(&p, params, params->shift_x, params->shift_y);
        p.line = box_line;
        MimeTtfSink sink = {path_point, path_end, &p};
        ok = walk(font, params, glyph, &sink);
        if (ok && p.cany) {
            lo = p.cmin_x;
            hi = p.cmax_x;
        }
    }
    if (x0) *x0 = lo;
    if (x1) *x1 = hi;
    return ok;
}

bool mime_ttf_render_glyph_ex(const MimeTtfFont *font, const MimeAllocator *alloc, uint16_t glyph,
                              const MimeTtfRenderParams *params, uint8_t *out, int width, int height, int stride)
{
    if (!alloc || !out || width < 0 || height < 0 || width > MAX_BITMAP_SIDE || height > MAX_BITMAP_SIDE)
        return false;
    if (height > 0 && stride < width)
        return false;
    int bx0, by0, bx1, by1;
    if (!mime_ttf_glyph_box_ex(font, glyph, params, &bx0, &by0, &bx1, &by1))
        return false;
    for (int y = 0; y < height; y++)
        __builtin_memset(out + (size_t)y * (size_t)stride, 0, (size_t)width);
    if (bx0 == bx1 || width == 0 || height == 0)
        return true;

    size_t row_len = (size_t)width + 2;
    size_t cells = row_len * (size_t)height;
    float *acc = mime_alloc(alloc, cells * sizeof(float));
    if (!acc)
        return false;
    for (size_t i = 0; i < cells; i++)
        acc[i] = 0;

    /* emboldening overlays copies shifted right at most half a pixel apart. */
    int copies = 1;
    if (params->embolden > 0)
        copies = 1 + iceil(params->embolden * 2);
    bool ok = true;
    for (int k = 0; k < copies && ok; k++) {
        float dx = copies > 1 ? params->embolden * (float)k / (float)(copies - 1) : 0;
        Path p;
        path_init(&p, params, params->shift_x - (float)bx0 + dx, params->shift_y - (float)by0);
        p.line = raster_line;
        p.acc = acc;
        p.width = width;
        p.height = height;
        MimeTtfSink sink = {path_point, path_end, &p};
        ok = walk(font, params, glyph, &sink);
    }

    if (ok) {
        for (int y = 0; y < height; y++) {
            const float *row = acc + (size_t)y * row_len;
            uint8_t *dst = out + (size_t)y * (size_t)stride;
            float sum = 0;
            for (int x = 0; x < width; x++) {
                sum += row[x];
                float v = absf(sum);
                dst[x] = v >= 1 ? 255 : (uint8_t)(v * 255.0f + 0.5f);
            }
        }
    }
    mime_free(alloc, acc);
    return ok;
}

bool mime_ttf_glyph_bitmap_box(const MimeTtfFont *font, uint16_t glyph, float scale_x, float scale_y,
                               float shift_x, float shift_y, int *x0, int *y0, int *x1, int *y1)
{
    MimeTtfRenderParams r = {scale_x, scale_y, shift_x, shift_y, 0, 0};
    return mime_ttf_glyph_box_ex(font, glyph, &r, x0, y0, x1, y1);
}

bool mime_ttf_render_glyph(const MimeTtfFont *font, const MimeAllocator *alloc, uint16_t glyph, float scale_x,
                           float scale_y, float shift_x, float shift_y, uint8_t *out, int width, int height,
                           int stride)
{
    MimeTtfRenderParams r = {scale_x, scale_y, shift_x, shift_y, 0, 0};
    return mime_ttf_render_glyph_ex(font, alloc, glyph, &r, out, width, height, stride);
}

/* ------------------------------------------------------------------ bilevel scan conversion */

static int dfloor(double v)
{
    if (!(v > -4194304.0))
        return -4194304;
    if (v > 4194304.0)
        return 4194304;
    int i = (int)v;
    return (double)i > v ? i - 1 : i;
}

static int dceil(double v)
{
    return -dfloor(-v);
}

typedef struct Seg {
    double x0, y0, x1, y1;
} Seg;

typedef struct SegList {
    const MimeAllocator *alloc;
    Seg *v;
    size_t count, cap;
    bool failed;
} SegList;

typedef struct Cross {
    double x;
    int dir;
} Cross;

static void seg_line(Path *p, float x0, float y0, float x1, float y1)
{
    SegList *l = p->segs;
    if (l->failed || (y0 == y1 && x0 == x1))
        return;
    if (l->count == l->cap) {
        size_t cap = l->cap ? l->cap * 2 : 128;
        Seg *v = mime_alloc(l->alloc, cap * sizeof(Seg));
        if (!v) {
            l->failed = true;
            return;
        }
        if (l->count)
            __builtin_memcpy(v, l->v, l->count * sizeof(Seg));
        if (l->v)
            mime_free(l->alloc, l->v);
        l->v = v;
        l->cap = cap;
    }
    l->v[l->count++] = (Seg){x0, y0, x1, y1};
}

typedef struct Capture {
    const MimeAllocator *alloc;
    int32_t (*v)[2];
    uint8_t *on;
    uint32_t *ends;
    uint32_t count, cap, contours, contour_cap;
    bool failed;
} Capture;

/* the points in 26.6 samples with y up, as the scan converter of windows has them. */
static void capture_point(Path *p, float x, float y, bool on)
{
    Capture *c = p->capture;
    double dx = (double)x * 64.0, dy = -(double)y * 64.0;
    if (c->failed || !(dx > -1e8 && dx < 1e8) || !(dy > -1e8 && dy < 1e8)) {
        c->failed = true;
        return;
    }
    if (c->count == c->cap) {
        uint32_t cap = c->cap ? c->cap * 2 : 256;
        int32_t (*v)[2] = mime_alloc(c->alloc, (size_t)cap * (sizeof(*v) + 1));
        if (!v) {
            c->failed = true;
            return;
        }
        uint8_t *o = (uint8_t *)(v + cap);
        if (c->count) {
            __builtin_memcpy(v, c->v, c->count * sizeof(*v));
            __builtin_memcpy(o, c->on, c->count);
            mime_free(c->alloc, c->v);
        }
        c->v = v;
        c->on = o;
        c->cap = cap;
    }
    dx += 0.5, dy += 0.5;
    int32_t ix = (int32_t)dx, iy = (int32_t)dy;
    c->v[c->count][0] = (double)ix > dx ? ix - 1 : ix;
    c->v[c->count][1] = (double)iy > dy ? iy - 1 : iy;
    c->on[c->count++] = on;
}

static void capture_end(Path *p)
{
    Capture *c = p->capture;
    uint32_t start = c->contours ? c->ends[c->contours - 1] + 1 : 0;
    if (c->failed || c->count == start)
        return;
    if (c->contours == c->contour_cap) {
        uint32_t cap = c->contour_cap ? c->contour_cap * 2 : 16;
        uint32_t *e = mime_alloc(c->alloc, cap * sizeof(uint32_t));
        if (!e) {
            c->failed = true;
            return;
        }
        if (c->contours) {
            __builtin_memcpy(e, c->ends, c->contours * sizeof(uint32_t));
            mime_free(c->alloc, c->ends);
        }
        c->ends = e;
        c->contour_cap = cap;
    }
    c->ends[c->contours++] = c->count - 1;
}

static void cross_sort(Cross *c, int n)
{
    for (int i = 1; i < n; i++) {
        Cross t = c[i];
        int j = i;
        while (j > 0 && c[j - 1].x > t.x) {
            c[j] = c[j - 1];
            j--;
        }
        c[j] = t;
    }
}

/* the crossings of the line at coordinate c, along axis 0 for x or 1 for y, sorted along the other axis. */
static int line_crossings(const Seg *segs, size_t n, int axis, double c, Cross *out)
{
    int k = 0;
    for (size_t i = 0; i < n; i++) {
        double a0 = axis ? segs[i].x0 : segs[i].y0, a1 = axis ? segs[i].x1 : segs[i].y1;
        double b0 = axis ? segs[i].y0 : segs[i].x0, b1 = axis ? segs[i].y1 : segs[i].x1;
        if (a0 == a1)
            continue;
        double lo = a0 < a1 ? a0 : a1, hi = a0 < a1 ? a1 : a0;
        if (c < lo || c >= hi)
            continue;
        out[k].x = b0 + (c - a0) * (b1 - b0) / (a1 - a0);
        out[k].dir = a1 > a0 ? 1 : -1;
        k++;
    }
    cross_sort(out, k);
    return k;
}

/*
 * the segments each line of an axis may cross, in their order, so the crossings come in the same order as from all the
 * segments. a segment goes to the lines whose centre is near its extent, which line_crossings then tests exactly.
 */
typedef struct Buckets {
    uint32_t *start; /* lines + 1 offsets into list. */
    uint32_t *list;
    int lines;
} Buckets;

static void seg_lines(const Seg *s, int axis, int lines, int *first, int *last)
{
    double a0 = axis ? s->x0 : s->y0, a1 = axis ? s->x1 : s->y1;
    double lo = a0 < a1 ? a0 : a1, hi = a0 < a1 ? a1 : a0;
    if (a0 == a1) {
        *first = 0, *last = -1;
        return;
    }
    /* a nan crosses every line, as the exact test lets it. */
    if (lo != lo || hi != hi) {
        *first = 0, *last = lines - 1;
        return;
    }
    int f = dfloor(lo - 0.5), l = dceil(hi - 0.5);
    *first = f < 0 ? 0 : f >= lines ? lines : f;
    *last = l < 0 ? -1 : l >= lines ? lines - 1 : l;
}

static bool buckets_build(const MimeAllocator *alloc, const Seg *segs, size_t n, int axis, int lines, Buckets *b)
{
    b->lines = lines;
    b->list = nullptr;
    b->start = mime_alloc(alloc, ((size_t)lines + 1) * sizeof(uint32_t));
    if (!b->start)
        return false;
    __builtin_memset(b->start, 0, ((size_t)lines + 1) * sizeof(uint32_t));
    int (*range)[2] = mime_alloc(alloc, (n ? n : 1) * sizeof(*range));
    if (!range) {
        mime_free(alloc, b->start);
        b->start = nullptr;
        return false;
    }
    size_t total = 0;
    for (size_t i = 0; i < n; i++) {
        seg_lines(&segs[i], axis, lines, &range[i][0], &range[i][1]);
        for (int k = range[i][0]; k <= range[i][1]; k++)
            b->start[k + 1]++;
        total += range[i][1] >= range[i][0] ? (size_t)(range[i][1] - range[i][0] + 1) : 0;
    }
    if (total > 0xFFFFFFFFu || !(b->list = mime_alloc(alloc, (total ? total : 1) * sizeof(uint32_t)))) {
        mime_free(alloc, range);
        mime_free(alloc, b->start);
        b->start = nullptr;
        return false;
    }
    for (int k = 0; k < lines; k++)
        b->start[k + 1] += b->start[k];
    /* start[k] runs ahead while filling, then is shifted back. */
    for (size_t i = 0; i < n; i++)
        for (int k = range[i][0]; k <= range[i][1]; k++)
            b->list[b->start[k]++] = (uint32_t)i;
    mime_free(alloc, range);
    for (int k = lines; k > 0; k--)
        b->start[k] = b->start[k - 1];
    b->start[0] = 0;
    return true;
}

static void buckets_free(const MimeAllocator *alloc, Buckets *b)
{
    if (b->start)
        mime_free(alloc, b->start);
    if (b->list)
        mime_free(alloc, b->list);
    b->start = b->list = nullptr;
}

/* line_crossings at the centre of a line, through its bucket when there is one. */
static int crossings_at(const Seg *segs, size_t n, const Buckets *b, int axis, int line, Cross *out)
{
    double c = line + 0.5;
    if (!b || !b->start || line < 0 || line >= b->lines)
        return line_crossings(segs, n, axis, c, out);
    int k = 0;
    for (uint32_t j = b->start[line]; j < b->start[line + 1]; j++) {
        const Seg *s = &segs[b->list[j]];
        double a0 = axis ? s->x0 : s->y0, a1 = axis ? s->x1 : s->y1;
        double b0 = axis ? s->y0 : s->x0, b1 = axis ? s->y1 : s->x1;
        if (a0 == a1)
            continue;
        double lo = a0 < a1 ? a0 : a1, hi = a0 < a1 ? a1 : a0;
        if (c < lo || c >= hi)
            continue;
        out[k].x = b0 + (c - a0) * (b1 - b0) / (a1 - a0);
        out[k].dir = a1 > a0 ? 1 : -1;
        k++;
    }
    cross_sort(out, k);
    return k;
}

/* the crossings of the rows as the scan converter of windows finds them, filed by row. */
typedef struct RowCrossings {
    MimeTtfRowCross *v;
    uint32_t *start, *list;
} RowCrossings;

static int fill_crossings_at(const Seg *segs, size_t n, const Buckets *b, const RowCrossings *rc, int row, Cross *out)
{
    if (!rc->start)
        return crossings_at(segs, n, b, 0, row, out);
    int k = 0;
    for (uint32_t j = rc->start[row]; j < rc->start[row + 1]; j++) {
        out[k].x = rc->v[rc->list[j]].x;
        out[k].dir = rc->v[rc->list[j]].dir;
        k++;
    }
    cross_sort(out, k);
    return k;
}

static void row_crossings_free(const MimeAllocator *alloc, RowCrossings *rc)
{
    if (rc->v)
        mime_free(alloc, rc->v);
    if (rc->start)
        mime_free(alloc, rc->start);
    if (rc->list)
        mime_free(alloc, rc->list);
    __builtin_memset(rc, 0, sizeof(*rc));
}

/* nothing when windows would give up on the outline, the rows come from the segments then. */
static size_t row_crossings(const MimeAllocator *alloc, const Capture *c, int rows, RowCrossings *rc)
{
    __builtin_memset(rc, 0, sizeof(*rc));
    size_t count = 0;
    if (c->failed || !c->contours ||
        !mime_ttf_win_rows(alloc, &c->v[0][0], c->on, c->ends, c->contours, rows, &rc->v, &count))
        return 0;
    rc->start = mime_alloc(alloc, ((size_t)rows + 1) * sizeof(uint32_t));
    rc->list = mime_alloc(alloc, (count + 1) * sizeof(uint32_t));
    if (!rc->start || !rc->list) {
        row_crossings_free(alloc, rc);
        return 0;
    }
    __builtin_memset(rc->start, 0, ((size_t)rows + 1) * sizeof(uint32_t));
    for (size_t i = 0; i < count; i++)
        rc->start[rc->v[i].row + 1]++;
    for (int r = 0; r < rows; r++)
        rc->start[r + 1] += rc->start[r];
    for (size_t i = 0; i < count; i++)
        rc->list[rc->start[rc->v[i].row]++] = (uint32_t)i;
    for (int r = rows; r > 0; r--)
        rc->start[r] = rc->start[r - 1];
    rc->start[0] = 0;
    return count;
}

/* tolerance for a centre exactly on an edge. */
#define SCAN_EPS 1e-7
/* the curves are flattened finer than the display ones, a sample can be decided by a hundredth of a pixel. */
#define SCAN_FLATNESS 0.002f

static bool scan_enabled(const MimeTtfScan *s)
{
    uint32_t c = s->control & 0xFFFF;
    uint32_t threshold = c & 0xFF;
    uint32_t ppem = (uint32_t)s->ppem & 0xFF;
    return ((c & 0x100) && ppem <= threshold) || (threshold == 0xFF && (c & 0x100)) || ((c & 0x200) && s->rotated) ||
           ((c & 0x400) && s->stretched);
}

/* the dropout rules of a scan type, bit 1 turns the control off, bit 2 is smart and bit 0 leaves stubs out. */
static unsigned scan_rules(const MimeTtfScan *s)
{
    if (!scan_enabled(s))
        return 2;
    return s->type & 0xFFFF;
}

/* the box of the runs the scan found, relative to the box of the glyph: columns x0 to x1 and rows y0 to y1. */
typedef struct RunBox {
    int x0, y0, x1, y1;
} RunBox;

/*
 * the transitions of a line as the font driver of Windows keeps them, LookForDropouts and its helpers in DWrite 26300:
 * where each crossing falls between samples, the index of the sample after it, in a list of the on crossings and one
 * of the off ones, and where the crossings are for the smart rule.
 */
typedef struct Transitions {
    int count;
    int *on, *off;
    double *on_at, *off_at;
} Transitions;

static int transitions_at(const Transitions *t, int lines, int line, int index)
{
    if (line < 0 || line >= lines)
        return 0;
    int c = 0;
    for (int i = 0; i < t[line].count; i++)
        c += (t[line].on[i] == index) + (t[line].off[i] == index);
    return c;
}

static void grow_runs(RunBox *runs, int x, int y)
{
    if (runs->x1 <= runs->x0) {
        *runs = (RunBox){x, y, x + 1, y + 1};
        return;
    }
    if (x < runs->x0)
        runs->x0 = x;
    if (x + 1 > runs->x1)
        runs->x1 = x + 1;
    if (y < runs->y0)
        runs->y0 = y;
    if (y + 1 > runs->y1)
        runs->y1 = y + 1;
}

/* the transitions of every line of an axis, from one allocation. */
static Transitions *transitions_build(const MimeAllocator *alloc, const Seg *segs, size_t n, const Buckets *b, int axis,
                                      int lines, Cross *cross)
{
    size_t total = 0;
    for (int l = 0; l < lines; l++)
        total += (size_t)crossings_at(segs, n, b, axis, l, cross);
    size_t bytes = (size_t)lines * sizeof(Transitions) + total * 2 * (sizeof(int) + sizeof(double));
    Transitions *t = mime_alloc(alloc, bytes ? bytes : 1);
    if (!t)
        return nullptr;
    double *at = (double *)(t + lines);
    int *index = (int *)(at + total * 2);
    for (int l = 0; l < lines; l++) {
        int k = crossings_at(segs, n, b, axis, l, cross);
        t[l].on_at = at, t[l].off_at = at + k;
        t[l].on = index, t[l].off = index + k;
        at += 2 * (size_t)k;
        index += 2 * (size_t)k;
        /* the crossings of the direction the first one has turn the samples on, the others off. */
        int on = 0, off = 0;
        for (int i = 0; i < k; i++) {
            if (cross[i].dir == cross[0].dir) {
                t[l].on[on] = dceil(cross[i].x - 0.5 - SCAN_EPS);
                t[l].on_at[on++] = cross[i].x;
            } else {
                t[l].off[off] = dfloor(cross[i].x - 0.5 + SCAN_EPS) + 1;
                t[l].off_at[off++] = cross[i].x;
            }
        }
        t[l].count = on < off ? on : off;
    }
    return t;
}

/*
 * the dropout control of the font driver of Windows, DoHorizDropout and DoVertDropout of DWrite 26300. a dropout is an
 * on and an off transition at the same place: the contour passes between two samples without a centre. the rows are
 * looked at from the top, then the columns from the left, each from its first transition. without stubs, the cell
 * on either side of the dropout must hold two crossings of the lines around it, or the contour ends there. a sample
 * on beside it already fills it; otherwise the left one of a row or the lower one of a column is turned on, or with
 * the smart rule the one under the middle of the crossings. the sample stays inside the samples whose centres the
 * outline reaches, and the bitmap grows to hold it.
 */
static void dropouts(const MimeAllocator *alloc, const Seg *segs, size_t n, const Buckets *buckets, Cross *cross,
                     unsigned rules, uint8_t *out, int width, int height, int stride, RunBox *runs)
{
    bool smart = (rules & 4) != 0, stubs = (rules & 1) != 0;
    Transitions *rows = transitions_build(alloc, segs, n, &buckets[0], 0, height, cross);
    Transitions *cols = transitions_build(alloc, segs, n, &buckets[1], 1, width, cross);
    if (!rows || !cols) {
        mime_free(alloc, rows);
        mime_free(alloc, cols);
        return;
    }
    double min_x = 1e30, max_x = -1e30, min_y = 1e30, max_y = -1e30;
    for (size_t i = 0; i < n; i++) {
        min_x = segs[i].x0 < min_x ? segs[i].x0 : min_x;
        min_x = segs[i].x1 < min_x ? segs[i].x1 : min_x;
        max_x = segs[i].x0 > max_x ? segs[i].x0 : max_x;
        max_x = segs[i].x1 > max_x ? segs[i].x1 : max_x;
        min_y = segs[i].y0 < min_y ? segs[i].y0 : min_y;
        min_y = segs[i].y1 < min_y ? segs[i].y1 : min_y;
        max_y = segs[i].y0 > max_y ? segs[i].y0 : max_y;
        max_y = segs[i].y1 > max_y ? segs[i].y1 : max_y;
    }
    int x0 = dceil(min_x - 0.5 - SCAN_EPS), x1 = dfloor(max_x - 0.5 + SCAN_EPS) + 1;
    int y0 = dceil(min_y - 0.5 - SCAN_EPS), y1 = dfloor(max_y - 0.5 + SCAN_EPS) + 1;
    x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > width ? width : x1, y1 = y1 > height ? height : y1;

    for (int r = 0; r < height; r++) {
        for (int i = 0; i < rows[r].count; i++) {
            int u = rows[r].on[i];
            if (u != rows[r].off[i])
                continue;
            if (stubs && (transitions_at(rows, height, r - 1, u) + transitions_at(cols, width, u - 1, r) +
                                  transitions_at(cols, width, u, r) < 2 ||
                          transitions_at(rows, height, r + 1, u) + transitions_at(cols, width, u - 1, r + 1) +
                                  transitions_at(cols, width, u, r + 1) < 2))
                continue;
            uint8_t *row = out + (size_t)r * (size_t)stride;
            if ((u > x0 && u - 1 < width && row[u - 1]) || (u >= 0 && u < x1 && row[u]))
                continue;
            int at = smart ? dfloor((rows[r].on_at[i] + rows[r].off_at[i]) * 0.5 - SCAN_EPS) : u - 1;
            at = at < x0 ? x0 : at >= x1 ? x1 - 1 : at;
            if (at >= 0 && at < width) {
                row[at] = 1;
                grow_runs(runs, at, r);
            }
        }
    }
    for (int c = 0; c < width; c++) {
        for (int i = 0; i < cols[c].count; i++) {
            int t = cols[c].on[i];
            if (t != cols[c].off[i])
                continue;
            if (stubs && (transitions_at(cols, width, c - 1, t) + transitions_at(rows, height, t - 1, c) +
                                  transitions_at(rows, height, t, c) < 2 ||
                          transitions_at(cols, width, c + 1, t) + transitions_at(rows, height, t - 1, c + 1) +
                                  transitions_at(rows, height, t, c + 1) < 2))
                continue;
            if ((t - 1 >= y0 && t - 1 < height && out[(size_t)(t - 1) * (size_t)stride + (size_t)c]) ||
                (t >= 0 && t < y1 && out[(size_t)t * (size_t)stride + (size_t)c]))
                continue;
            int at = smart ? dfloor((cols[c].on_at[i] + cols[c].off_at[i]) * 0.5) : t;
            at = at < y0 ? y0 : at >= y1 ? y1 - 1 : at;
            if (at >= 0 && at < height) {
                out[(size_t)at * (size_t)stride + (size_t)c] = 1;
                grow_runs(runs, c, at);
            }
        }
    }
    mime_free(alloc, rows);
    mime_free(alloc, cols);
}

static bool scan_core(const MimeTtfFont *font, const MimeAllocator *alloc, uint16_t glyph,
                      const MimeTtfRenderParams *params, const MimeTtfScan *scan, uint8_t *out, int width, int height,
                      int stride, RunBox *runs)
{
    if (!alloc || !out || !scan || width < 0 || height < 0 || width > MAX_BITMAP_SIDE || height > MAX_BITMAP_SIDE)
        return false;
    if (height > 0 && stride < width)
        return false;
    int bx0, by0, bx1, by1;
    if (!mime_ttf_glyph_box_ex(font, glyph, params, &bx0, &by0, &bx1, &by1))
        return false;
    for (int y = 0; y < height; y++)
        __builtin_memset(out + (size_t)y * (size_t)stride, 0, (size_t)width);
    runs->x0 = runs->y0 = runs->x1 = runs->y1 = 0;
    if (bx0 == bx1 || width == 0 || height == 0)
        return true;

    SegList list = {alloc, nullptr, 0, 0, false};
    Capture capture = {alloc};
    Path p;
    path_init(&p, params, params->shift_x - (float)bx0, params->shift_y - (float)by0);
    p.line = seg_line;
    p.segs = &list;
    p.capture = &capture;
    p.flat = SCAN_FLATNESS;
    MimeTtfSink sink = {path_point, path_end, &p};
    bool ok = walk(font, params, glyph, &sink) && !list.failed;
    RowCrossings rs = {};
    size_t row_count = ok ? row_crossings(alloc, &capture, height, &rs) : 0;
    if (capture.v)
        mime_free(alloc, capture.v);
    if (capture.ends)
        mime_free(alloc, capture.ends);
    Cross *cross = ok ? mime_alloc(alloc, (list.count + row_count + 1) * sizeof(Cross) * 2) : nullptr;
    if (!cross) {
        if (list.v)
            mime_free(alloc, list.v);
        row_crossings_free(alloc, &rs);
        return false;
    }
    const Seg *segs = list.v;
    size_t n = list.count;

    unsigned rules = scan_rules(scan);
    Buckets buckets[2] = {};
    buckets_build(alloc, segs, n, 0, height, &buckets[0]);
    if (!(rules & 2))
        buckets_build(alloc, segs, n, 1, width, &buckets[1]);

    /* rule 1 and 2: samples whose centre is inside or on the outline are on. */
    bool any_run = false;
    for (int y = 0; y < height; y++) {
        int k = fill_crossings_at(segs, n, &buckets[0], &rs, y, cross);
        int wind = 0;
        double start = 0;
        for (int i = 0; i < k; i++) {
            int before = wind;
            wind += cross[i].dir;
            if (before == 0 && wind != 0) {
                start = cross[i].x;
            } else if (before != 0 && wind == 0) {
                double a = start - 0.5 - SCAN_EPS, b = cross[i].x - 0.5 + SCAN_EPS;
                int first = dceil(a), last = dfloor(b);
                if (!any_run) {
                    runs->x0 = first;
                    runs->x1 = last + 1;
                    runs->y0 = y;
                    runs->y1 = y + 1;
                    any_run = true;
                } else {
                    if (first < runs->x0)
                        runs->x0 = first;
                    if (last + 1 > runs->x1)
                        runs->x1 = last + 1;
                    if (y < runs->y0)
                        runs->y0 = y;
                    if (y + 1 > runs->y1)
                        runs->y1 = y + 1;
                }
                if (first < 0)
                    first = 0;
                if (last >= width)
                    last = width - 1;
                for (int x = first; x <= last; x++)
                    out[(size_t)y * (size_t)stride + (size_t)x] = 1;
            }
        }
    }

    if (!(rules & 2))
        dropouts(alloc, segs, n, buckets, cross, rules, out, width, height, stride, runs);
    buckets_free(alloc, &buckets[0]);
    buckets_free(alloc, &buckets[1]);
    mime_free(alloc, cross);
    mime_free(alloc, list.v);
    row_crossings_free(alloc, &rs);
    return true;
}

bool mime_ttf_scan_glyph_ex(const MimeTtfFont *font, const MimeAllocator *alloc, uint16_t glyph,
                            const MimeTtfRenderParams *params, const MimeTtfScan *scan, uint8_t *out, int width,
                            int height, int stride)
{
    RunBox runs;
    return scan_core(font, alloc, glyph, params, scan, out, width, height, stride, &runs);
}

void mime_ttf_bitmap_free(const MimeAllocator *alloc, MimeTtfBitmap *bitmap)
{
    if (bitmap->data)
        mime_free(alloc, bitmap->data);
    __builtin_memset(bitmap, 0, sizeof(*bitmap));
}

bool mime_ttf_scan_bitmap(const MimeTtfFont *font, const MimeAllocator *alloc, uint16_t glyph,
                          const MimeTtfRenderParams *params, const MimeTtfScan *scan, MimeTtfBitmap *out)
{
    __builtin_memset(out, 0, sizeof(*out));
    int x0, y0, x1, y1;
    if (!mime_ttf_glyph_box_ex(font, glyph, params, &x0, &y0, &x1, &y1))
        return false;
    if (x0 == x1 || y0 == y1)
        return true;
    int w = x1 - x0, h = y1 - y0;
    uint8_t *bits = mime_alloc(alloc, (size_t)w * (size_t)h);
    if (!bits)
        return false;
    RunBox runs;
    if (!scan_core(font, alloc, glyph, params, scan, bits, w, h, w, &runs)) {
        mime_free(alloc, bits);
        return false;
    }
    /* the bitmap spans the runs, even the ones too short to have a sample. */
    int tx0 = runs.x0, ty0 = runs.y0, tx1 = runs.x1, ty1 = runs.y1;
    bool any = runs.y1 > runs.y0;
    if (!any || tx0 >= tx1 || ty0 >= ty1) {
        mime_free(alloc, bits);
        return true;
    }
    if (tx0 < 0) tx0 = 0;
    if (tx1 > w) tx1 = w;
    int tw = tx1 - tx0, th = ty1 - ty0;
    uint8_t *tight = mime_alloc(alloc, (size_t)tw * (size_t)th);
    if (!tight) {
        mime_free(alloc, bits);
        return false;
    }
    for (int y = 0; y < th; y++)
        __builtin_memcpy(tight + (size_t)y * (size_t)tw, bits + (size_t)(y + ty0) * (size_t)w + (size_t)tx0, (size_t)tw);
    mime_free(alloc, bits);
    out->x0 = x0 + tx0;
    out->y0 = y0 + ty0;
    out->x1 = x0 + tx1;
    out->y1 = y0 + ty1;
    out->stride = tw;
    out->data = tight;
    return true;
}

static int floor_div(int a, int b)
{
    int q = a / b;
    return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}

/*
 * sbit_EmboldenGray: a simulated bold adds to each pixel the levels of the dx pixels left of it, then of the dy below
 * it, up to the full level, and the box grows right and up.
 */
static bool gray_embolden(const MimeAllocator *alloc, MimeTtfBitmap *bm, int dx, int dy, int full)
{
    dx = dx > 0 ? dx : 0;
    dy = dy > 0 ? dy : 0;
    if (!dx && !dy)
        return true;
    int w = bm->x1 - bm->x0, h = bm->y1 - bm->y0, nw = w + dx, nh = h + dy;
    uint8_t *out = mime_alloc(alloc, (size_t)nw * (size_t)nh);
    if (!out)
        return false;
    __builtin_memset(out, 0, (size_t)nw * (size_t)nh);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < nw; x++) {
            int v = 0;
            for (int i = 0; i <= dx; i++)
                if (x - i >= 0 && x - i < w)
                    v += bm->data[(size_t)y * (size_t)bm->stride + (size_t)(x - i)];
            out[(size_t)(y + dy) * (size_t)nw + (size_t)x] = (uint8_t)(v < full ? v : full);
        }
    for (int y = 0; y < nh; y++)
        for (int x = 0; x < nw; x++) {
            int v = 0;
            for (int j = 0; j <= dy && y + j < nh; j++)
                v += out[(size_t)(y + j) * (size_t)nw + (size_t)x];
            out[(size_t)y * (size_t)nw + (size_t)x] = (uint8_t)(v < full ? v : full);
        }
    mime_free(alloc, bm->data);
    bm->data = out;
    bm->stride = nw;
    bm->x1 += dx;
    bm->y0 -= dy;
    return true;
}

bool mime_ttf_gray_bitmap(const MimeTtfFont *font, const MimeAllocator *alloc, uint16_t glyph,
                          const MimeTtfRenderParams *params, int over, const MimeTtfScan *scan, MimeTtfBitmap *out)
{
    __builtin_memset(out, 0, sizeof(*out));
    if (over < 1 || over > 8)
        return false;
    MimeTtfRenderParams p = *params;
    p.over_x = p.over_y = over;
    p.shift_x = params->shift_x * (float)over;
    p.shift_y = params->shift_y * (float)over;
    p.bold_x = p.bold_y = 0;
    MimeTtfBitmap s;
    if (!mime_ttf_scan_bitmap(font, alloc, glyph, &p, scan, &s))
        return false;
    if (!s.data)
        return true;
    int px0 = floor_div(s.x0, over), py0 = floor_div(s.y0, over);
    int px1 = floor_div(s.x1 - 1, over) + 1, py1 = floor_div(s.y1 - 1, over) + 1;
    int w = px1 - px0, h = py1 - py0;
    uint8_t *counts = mime_alloc(alloc, (size_t)w * (size_t)h);
    if (!counts) {
        mime_ttf_bitmap_free(alloc, &s);
        return false;
    }
    __builtin_memset(counts, 0, (size_t)w * (size_t)h);
    for (int y = s.y0; y < s.y1; y++)
        for (int x = s.x0; x < s.x1; x++)
            if (s.data[(size_t)(y - s.y0) * (size_t)s.stride + (size_t)(x - s.x0)])
                counts[(size_t)(floor_div(y, over) - py0) * (size_t)w + (size_t)(floor_div(x, over) - px0)]++;
    mime_ttf_bitmap_free(alloc, &s);
    out->x0 = px0;
    out->y0 = py0;
    out->x1 = px1;
    out->y1 = py1;
    out->stride = w;
    out->data = counts;
    return gray_embolden(alloc, out, params->bold_x, params->bold_y, over * over);
}
