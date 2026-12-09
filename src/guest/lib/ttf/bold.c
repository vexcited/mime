#include "ttf_internal.h"

/*
 * the simulated bold of the windows rasterizer, fsg_Embold and EmboldPoint of fontdrvhost: after hinting every point
 * moves out along the normals of its two edges and lands where the moved edges cross, held within the strength of
 * the point, then the whole outline moves by the strength back across and up. hinted outlines keep their left and
 * bottom edges in place, unhinted ones spread half each way. the arithmetic is the rasterizer's, its rounding shows
 * in the pixels.
 */

typedef struct P26 {
    int32_t x, y;
} P26;

static int32_t sat32(int64_t v)
{
    return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : (int32_t)v;
}

static int32_t iabs32(int32_t v)
{
    return v < 0 ? -v : v;
}

/* CompDiv: n / d rounded half away from zero. */
static int32_t comp_div(int32_t d, int64_t n)
{
    int32_t half = d / 2;
    n = (d < 0) == (n < 0) ? n + half : n - half;
    if (d == 0)
        return n < 0 ? INT32_MIN : INT32_MAX;
    return (int32_t)(n / d);
}

static int32_t mul26(int32_t a, int32_t b)
{
    if (a <= 46340 && b <= 46340 && a >= -46340 && b >= -46340)
        return (a * b + 32) >> 6;
    uint64_t p = ((uint64_t)iabs32(a) * (uint64_t)iabs32(b) + 32) >> 6;
    return (a < 0) != (b < 0) ? -(int32_t)p : (int32_t)p;
}

/* DWRITE_FracSqrt: the root of a 2.30 number in 2.30. */
static int32_t frac_sqrt(int32_t x)
{
    if (x < 0)
        return INT32_MIN;
    uint32_t v = (uint32_t)x, root = v >= 0x40000000u ? 0x40000000u : 0;
    uint32_t rem = v >= 0x40000000u ? v - 0x40000000u : v;
    for (uint32_t bit = 0x10000000u; bit; bit >>= 1) {
        uint32_t trial = bit + root;
        if (rem >= trial) {
            rem -= trial;
            root += bit * 2;
        }
        rem += rem;
    }
    if (rem > root) {
        rem -= root;
        root++;
        rem = rem * 2 - 1;
    } else {
        rem += rem;
    }
    return (int32_t)(root + (rem > root ? 1 : 0));
}

/* itrp_Normalize: the unit vector along x, y in 2.14. */
static void normalize(int32_t x, int32_t y, int32_t *nx, int32_t *ny)
{
    if (x == 0 && y == 0) {
        *nx = 0x4000;
        *ny = 0;
        return;
    }
    int32_t sq;
    if ((x != 0 && (x >= 0x7FFF || x <= -0x8000)) || (uint32_t)(y + 0x7FFF) > 0xFFFDu) {
        while (x < 0x20000000 && x > -0x20000000 && (uint32_t)(y + 0x1FFFFFFF) <= 0x3FFFFFFEu) {
            x += x;
            y += y;
        }
        int64_t yy = (int64_t)y * y, xx = (int64_t)x * x;
        sq = sat32((yy + (yy >> 63) + 0x20000000) >> 30);
        sq = (int32_t)((uint32_t)sq + (uint32_t)sat32((xx + (xx >> 63) + 0x20000000) >> 30));
    } else {
        int shift = 15;
        for (sq = x * x + y * y; sq < 0x20000000; sq *= 4)
            shift++;
        x = (int32_t)((uint32_t)x << shift);
        y = (int32_t)((uint32_t)y << shift);
    }
    int32_t root = frac_sqrt(sq), half = root / 2;
    int64_t n = (int64_t)x << 30;
    n = (root < 0) == (n < 0) ? n + half : n - half;
    int32_t q = sat32(root ? n / root : (n < 0 ? 0x80000000ll : 0x7FFFFFFFll));
    *nx = (int16_t)((int32_t)((uint32_t)q + 0x8000u) >> 16);
    n = (int64_t)y << 30;
    n = (root < 0) == (n < 0) ? n + half : n - half;
    q = sat32(root ? n / root : (n < 0 ? 0x80000000ll : 0x7FFFFFFFll));
    *ny = (int16_t)((int32_t)((uint32_t)q + 0x8000u) >> 16);
}

/* Intersect26Dot6: where the line through a and b crosses the one through c and d. */
static P26 intersect(P26 a, P26 b, P26 c, P26 d)
{
    int32_t dxab = b.x - a.x, dyab = b.y - a.y, dxcd = d.x - c.x, dycd = d.y - c.y, num, den;
    if (dyab == 0) {
        if (dxcd == 0)
            return (P26){c.x, a.y};
        num = c.y - a.y;
        den = -dycd;
    } else if (dxab == 0) {
        if (dycd == 0)
            return (P26){a.x, c.y};
        num = c.x - a.x;
        den = -dxcd;
    } else if (iabs32(dxab) < iabs32(dyab)) {
        num = comp_div(dyab, (int64_t)(c.y - a.y) * dxab) - c.x + a.x;
        den = dxcd - comp_div(dyab, (int64_t)dycd * dxab);
    } else {
        num = c.y - a.y - comp_div(dxab, (int64_t)(c.x - a.x) * dyab);
        den = comp_div(dxab, (int64_t)dxcd * dyab) - dycd;
    }
    if (iabs32(den) <= 16)
        return (P26){(c.x + b.x) >> 1, (b.y + c.y) >> 1};
    return (P26){c.x + comp_div(den, (int64_t)dxcd * num), c.y + comp_div(den, (int64_t)dycd * num)};
}

typedef struct Strength {
    int32_t right, left, up, down; /* a8, a9, a10 and a11 of EmboldPoint. */
    bool simple;
} Strength;

/* the points first to last are one point repeated. */
static void embold_point(int32_t *xy, uint32_t first, uint32_t last, const Strength *s, bool flip, P26 prev, P26 cur,
                         P26 next)
{
    int32_t in_x = cur.x - prev.x, in_y = cur.y - prev.y, out_x = next.x - cur.x, out_y = next.y - cur.y;
    int32_t n1a = flip ? in_y : -in_y, n1b = flip ? -in_x : in_x;
    int32_t n2a = flip ? out_y : -out_y, n2b = flip ? -out_x : out_x;
    P26 c1 = cur, c2 = cur;
    if (!s->simple) {
        int32_t nx, ny;
        normalize(n1a, n1b, &nx, &ny);
        nx >>= 8;
        ny >>= 8;
        int32_t ox = mul26(nx, nx <= 0 ? s->left : s->right), oy = mul26(ny, ny >= 0 ? s->up : s->down);
        prev.x += ox;
        prev.y += oy;
        c1.x += ox;
        c1.y += oy;
        normalize(n2a, n2b, &nx, &ny);
        nx >>= 8;
        ny >>= 8;
        ox = mul26(nx, nx <= 0 ? s->left : s->right);
        oy = mul26(ny, ny >= 0 ? s->up : s->down);
        next.x += ox;
        next.y += oy;
        c2.x += ox;
        c2.y += oy;
    } else {
        if (n1a > 0)
            c1.x += s->right;
        if (n2a > 0)
            c2.x += s->right;
    }
    P26 r = c2;
    if (c1.x != c2.x || c1.y != c2.y) {
        r = intersect(prev, c1, c2, next);
        int32_t dx = r.x - cur.x, dy = r.y - cur.y;
        if (dx > s->right)
            r.x = cur.x + s->right;
        if (dx < -s->left)
            r.x = cur.x - s->left;
        if (dy < -s->down)
            r.y = cur.y - s->down;
        if (dy > s->up)
            r.y = cur.y + s->down;
    }
    r.x += s->left;
    r.y += s->down;
    for (uint32_t i = first; i <= last; i++) {
        xy[2 * i] = r.x;
        xy[2 * i + 1] = r.y;
    }
}

static int64_t contour_area(const int32_t *xy, uint32_t s, uint32_t e)
{
    int64_t a = 0;
    for (uint32_t i = s; i <= e; i++) {
        uint32_t j = i == e ? s : i + 1;
        a += (int64_t)xy[2 * i] * xy[2 * j + 1] - (int64_t)xy[2 * j] * xy[2 * i + 1];
    }
    return a;
}

static bool contour_contains(const int32_t *xy, uint32_t s, uint32_t e, int32_t px, int32_t py)
{
    bool in = false;
    for (uint32_t i = s; i <= e; i++) {
        uint32_t j = i == e ? s : i + 1;
        int32_t xi = xy[2 * i], yi = xy[2 * i + 1], xj = xy[2 * j], yj = xy[2 * j + 1];
        if ((yi > py) != (yj > py)) {
            double x = (double)xi + (double)(py - yi) * (double)(xj - xi) / (double)(yj - yi);
            if ((double)px < x)
                in = !in;
        }
    }
    return in;
}

/*
 * a contour drawn the other way than its nesting asks, which fsg_CheckOutlineOrientation marks. this takes the
 * direction from the area and the nesting from the contours around the first point.
 */
static bool misoriented(const int32_t *xy, const uint16_t *ends, uint32_t contours, uint32_t c)
{
    uint32_t s = c ? (uint32_t)ends[c - 1] + 1 : 0, e = ends[c];
    int64_t area = contour_area(xy, s, e);
    if (area == 0)
        return false;
    unsigned depth = 0;
    for (uint32_t k = 0, ks = 0; k < contours; ks = (uint32_t)ends[k] + 1, k++)
        if (k != c && ends[k] >= ks + 2 && contour_contains(xy, ks, ends[k], xy[2 * s], xy[2 * s + 1]))
            depth++;
    return (area > 0) != ((depth & 1) != 0);
}

void mime_ttf_embolden(int32_t *xy, const uint16_t *ends, uint32_t contours, int bold_x, int bold_y, bool hinted,
                       uint8_t *flags)
{
    if (bold_x <= 0 && bold_y <= 0)
        return;
    Strength s;
    if (hinted) {
        int lo_x = bold_x >> 1, lo_y = bold_y >> 1;
        s.right = (bold_x - lo_x) * 64;
        s.left = lo_x * 64;
        s.up = lo_y * 64;
        s.down = (bold_y - lo_y) * 64;
    } else {
        s.right = s.left = bold_x * 32;
        s.up = s.down = bold_y * 32;
    }
    s.simple = bold_x == 1;
    for (uint32_t c = 0, start = 0; c < contours; start = (uint32_t)ends[c] + 1, c++)
        flags[c] = ends[c] >= start + 2 && misoriented(xy, ends, contours, c);
    for (uint32_t c = 0, start = 0; c < contours; start = (uint32_t)ends[c] + 1, c++) {
        uint32_t e = ends[c];
        if (e < start + 2)
            continue;
        bool flip = flags[c] != 0;
        P26 first = {xy[2 * start], xy[2 * start + 1]};
        P26 prev = {xy[2 * e], xy[2 * e + 1]}, cur = first, next = {xy[2 * start + 2], xy[2 * start + 3]};
        uint32_t i = start;
        while (i <= e) {
            uint32_t j = i;
            while (next.x == cur.x && j < e && next.y == cur.y) {
                j++;
                if (j >= e)
                    next = first;
                else
                    next = (P26){xy[2 * (j + 1)], xy[2 * (j + 1) + 1]};
            }
            P26 after = next;
            embold_point(xy, i, j, &s, flip, prev, cur, next);
            prev = cur;
            cur = after;
            i = j + 1;
            if (i >= e)
                next = first;
            else
                next = (P26){xy[2 * (i + 1)], xy[2 * (i + 1) + 1]};
        }
    }
}

typedef struct Collect {
    const MimeAllocator *alloc;
    float *x, *y;
    uint8_t *on;
    uint16_t *ends;
    uint32_t count, cap, contours, contour_cap;
    bool failed;
} Collect;

static void collect_point(void *ctx, float x, float y, bool on)
{
    Collect *c = ctx;
    if (c->failed)
        return;
    if (c->count == c->cap) {
        uint32_t cap = c->cap ? c->cap * 2 : 256;
        if (cap > 0xFFFF) {
            c->failed = true;
            return;
        }
        float *nx = mime_alloc(c->alloc, (size_t)cap * (2 * sizeof(float) + 1));
        if (!nx) {
            c->failed = true;
            return;
        }
        float *ny = nx + cap;
        uint8_t *non = (uint8_t *)(ny + cap);
        if (c->count) {
            __builtin_memcpy(nx, c->x, c->count * sizeof(float));
            __builtin_memcpy(ny, c->y, c->count * sizeof(float));
            __builtin_memcpy(non, c->on, c->count);
            mime_free(c->alloc, c->x);
        }
        c->x = nx;
        c->y = ny;
        c->on = non;
        c->cap = cap;
    }
    c->x[c->count] = x;
    c->y[c->count] = y;
    c->on[c->count] = on;
    c->count++;
}

static void collect_end(void *ctx)
{
    Collect *c = ctx;
    uint32_t start = c->contours ? (uint32_t)c->ends[c->contours - 1] + 1 : 0;
    if (c->failed || c->count == start)
        return;
    if (c->contours == c->contour_cap) {
        uint32_t cap = c->contour_cap ? c->contour_cap * 2 : 16;
        uint16_t *ends = mime_alloc(c->alloc, cap * sizeof(uint16_t));
        if (!ends) {
            c->failed = true;
            return;
        }
        if (c->contours) {
            __builtin_memcpy(ends, c->ends, c->contours * sizeof(uint16_t));
            mime_free(c->alloc, c->ends);
        }
        c->ends = ends;
        c->contour_cap = cap;
    }
    c->ends[c->contours++] = (uint16_t)(c->count - 1);
}

static int32_t to26(float v)
{
    v *= 64.0f;
    if (!(v > -1e9f))
        return -1000000000;
    if (v > 1e9f)
        return 1000000000;
    return (int32_t)(v < 0 ? v - 0.5f : v + 0.5f);
}

bool mime_ttf_walk_bold(const MimeTtfFont *font, const MimeAllocator *alloc, uint16_t glyph, float scale_x,
                        float scale_y, float unit_x, float unit_y, int bold_x, int bold_y, const MimeTtfSink *sink)
{
    if (!alloc || !(scale_x > 0) || !(scale_y > 0) || !(unit_x > 0) || !(unit_y > 0))
        return false;
    Collect c = {.alloc = alloc};
    MimeTtfSink in = {collect_point, collect_end, &c};
    bool ok = mime_ttf_walk_outline(font, glyph, &in) && !c.failed;
    int32_t *xy = nullptr;
    uint8_t *flags = nullptr;
    if (ok && c.count) {
        xy = mime_alloc(alloc, (size_t)c.count * 2 * sizeof(int32_t));
        flags = mime_alloc(alloc, c.contours);
        ok = xy && flags;
    }
    if (ok && c.count) {
        for (uint32_t i = 0; i < c.count; i++) {
            xy[2 * i] = to26(c.x[i] * scale_x);
            xy[2 * i + 1] = to26(c.y[i] * scale_y);
        }
        mime_ttf_embolden(xy, c.ends, c.contours, bold_x, bold_y, false, flags);
        uint32_t first = 0;
        for (uint32_t k = 0; k < c.contours; k++) {
            for (uint32_t i = first; i <= c.ends[k]; i++)
                sink->point(sink->ctx, (float)xy[2 * i] / 64.0f / unit_x, (float)xy[2 * i + 1] / 64.0f / unit_y,
                            c.on[i] != 0);
            sink->end(sink->ctx);
            first = (uint32_t)c.ends[k] + 1;
        }
    }
    if (xy)
        mime_free(alloc, xy);
    if (flags)
        mime_free(alloc, flags);
    if (c.x)
        mime_free(alloc, c.x);
    if (c.ends)
        mime_free(alloc, c.ends);
    return ok;
}

bool mime_ttf_bitmap_embolden(const MimeAllocator *alloc, MimeTtfBitmap *bm, int dx, int dy)
{
    dx = dx > 0 ? dx : 0;
    dy = dy > 0 ? dy : 0;
    if (!bm->data || (!dx && !dy))
        return true;
    int w = bm->x1 - bm->x0, h = bm->y1 - bm->y0, nw = w + dx, nh = h + dy;
    uint8_t *out = mime_alloc(alloc, (size_t)nw * (size_t)nh);
    if (!out)
        return false;
    __builtin_memset(out, 0, (size_t)nw * (size_t)nh);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (bm->data[(size_t)y * (size_t)bm->stride + (size_t)x])
                for (int j = 0; j <= dy; j++)
                    __builtin_memset(out + (size_t)(y + dy - j) * (size_t)nw + (size_t)x, 1, (size_t)dx + 1);
    mime_free(alloc, bm->data);
    bm->data = out;
    bm->stride = nw;
    bm->x1 += dx;
    bm->y0 -= dy;
    return true;
}
