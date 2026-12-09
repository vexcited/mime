#include "ttf_internal.h"

/*
 * the rows of the scan converter of windows, fsc_FillGlyph with the dropout control left to the caller: the contours
 * are walked in 26.6 with y up, lines by fsc_CalcLine and curves by EvaluateSpline and fsc_CalcSpline, which cut a
 * curve where it turns and past 50 pixels, lower its precision to fit and walk the samples with its integer form. a
 * row through an end of a piece is left to CheckHorizTopology at the point. a crossing is the first sample past the
 * edge, on for an edge going up and off for one going down.
 */

typedef struct Scan {
    const MimeAllocator *alloc;
    MimeTtfRowCross *v;
    size_t count, cap;
    int rows, dir;
    bool failed;
    /* the points before and at the walk, the one after the first point of the contour, and whether it waits. */
    int32_t prev_x, prev_y, cur_x, cur_y, next_x, next_y;
    bool first;
} Scan;

static void scan_add(Scan *sc, int32_t x, int32_t k, int dir)
{
    /* row k of windows has its centre at 64 k + 32 with y up, ours -k - 1 at r + 0.5 with y down. */
    int row = -k - 1;
    if (sc->failed || row < 0 || row >= sc->rows)
        return;
    if (sc->count == sc->cap) {
        size_t cap = sc->cap ? sc->cap * 2 : 256;
        MimeTtfRowCross *v = mime_alloc(sc->alloc, cap * sizeof(*v));
        if (!v) {
            sc->failed = true;
            return;
        }
        if (sc->count)
            __builtin_memcpy(v, sc->v, sc->count * sizeof(*v));
        if (sc->v)
            mime_free(sc->alloc, sc->v);
        sc->v = v;
        sc->cap = cap;
    }
    sc->v[sc->count++] = (MimeTtfRowCross){row, dir, (double)x};
}

static void spline_emit(Scan *sc, int32_t x, int32_t k)
{
    scan_add(sc, x, k, sc->dir);
}

/* AddHorizOn and AddHorizOff at the current point. */
static void add_on(Scan *sc)
{
    scan_add(sc, (sc->cur_x + 31) >> 6, sc->cur_y >> 6, -1);
}

static void add_off(Scan *sc)
{
    scan_add(sc, (sc->cur_x + 32) >> 6, sc->cur_y >> 6, 1);
}

/* CheckHorizTopology: the crossings at the current point, on a row centre, from where the outline comes and goes. */
static void check_horiz(Scan *sc, int32_t nx, int32_t ny)
{
    int32_t y = sc->cur_y, py = sc->prev_y;
    if (ny > y) {
        if (y > py || (y == py && sc->cur_x < sc->prev_x)) {
            add_on(sc);
        } else if (y < py) {
            add_on(sc);
            add_off(sc);
        }
        return;
    }
    if (ny == y) {
        if (y <= py) {
            if (y < py || sc->cur_x > sc->prev_x) {
                if (nx < sc->cur_x)
                    add_off(sc);
                return;
            }
            if (sc->cur_x >= sc->prev_x)
                return;
        }
        if (nx > sc->cur_x)
            add_on(sc);
        return;
    }
    if (y > py) {
        add_on(sc);
        add_off(sc);
    } else if (y < py || sc->cur_x > sc->prev_x) {
        add_off(sc);
    }
}

/* the walk reaches a piece that goes on to nx, ny: the point it leaves from is settled and becomes the previous. */
static void step_to(Scan *sc, int32_t nx, int32_t ny)
{
    if ((sc->cur_y & 63) == 32) {
        if (sc->cur_x == nx && sc->cur_y == ny)
            return;
        if (sc->first) {
            sc->next_x = nx;
            sc->next_y = ny;
        } else {
            check_horiz(sc, nx, ny);
        }
    }
    sc->prev_x = sc->cur_x, sc->prev_y = sc->cur_y;
    sc->cur_x = nx, sc->cur_y = ny;
    sc->first = false;
}

/* fsc_CalcLine, the rows strictly between the ends. */
static void calc_line(Scan *sc, int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    if (y1 == y0)
        return;
    int32_t row, rows, dy0, dy, ystep, bias;
    if (y1 < y0) {
        int32_t c = ((y0 - 33) & ~63) + 32;
        row = c >> 6, dy0 = y0 - c, dy = y0 - y1, rows = row - ((y1 + 32) >> 6) + 1, ystep = -1, bias = 1;
    } else {
        int32_t c = ((y0 + 32) & ~63) + 32;
        row = c >> 6, dy0 = c - y0, dy = y1 - y0, rows = ((y1 - 33) >> 6) - row + 1, ystep = 1, bias = 0;
    }
    sc->dir = y1 > y0 ? -1 : 1;
    if (x1 == x0) {
        int32_t col = ((y1 <= y0 ? x0 : x0 - 1) + 32) >> 6;
        for (int32_t i = 0; i < rows; i++, row += ystep)
            spline_emit(sc, col, row);
        return;
    }
    int32_t col, cols, dx0, dx, xstep, xoff;
    if (x1 < x0) {
        int32_t c = ((x0 - 33) & ~63) + 32;
        col = c >> 6, dx0 = x0 - c, dx = x0 - x1, cols = col - ((x1 + 32) >> 6) + 1, xstep = -1, xoff = 1;
        bias = 1 - bias;
    } else {
        int32_t c = ((x0 + 32) & ~63) + 32;
        col = c >> 6, dx0 = c - x0, dx = x1 - x0, cols = ((x1 - 33) >> 6) - col + 1, xstep = 1, xoff = 0;
    }
    int64_t f = (int64_t)dy0 * dx - (int64_t)dx0 * dy + bias;
    col += xoff;
    for (int32_t i = 0; i < rows + cols; i++) {
        if (f > 0) {
            col += xstep;
            f -= (int64_t)dy * 64;
        } else {
            spline_emit(sc, col, row);
            row += ystep;
            f += (int64_t)dx * 64;
        }
    }
}

static int32_t wrap32(int64_t v)
{
    return (int32_t)(uint32_t)(uint64_t)v;
}

static int bit_length(int32_t v)
{
    uint32_t u = v < 0 ? (uint32_t)0 - (uint32_t)v : (uint32_t)v;
    return u ? 32 - __builtin_clz(u) : 0;
}

/* a monotone piece from x0, y0 to x1, y1 in 26.6, y up. false when windows would give up on it. */
static bool calc_spline(Scan *sc, int32_t x0, int32_t y0, int32_t cx, int32_t cy, int32_t x1, int32_t y1)
{
    static const int lower[38] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3};
    int32_t row, row_end, dy0, ay, by, ystep, bias;
    if (y1 > y0) {
        int32_t c = ((y0 + 32) & ~63) + 32;
        row = c >> 6, row_end = ((y1 - 33) >> 6) + 1, dy0 = c - y0, ay = cy - y0, by = y1 - y0, ystep = 1, bias = 0;
    } else {
        int32_t c = ((y0 - 33) & ~63) + 32;
        row = c >> 6, row_end = ((y1 + 32) >> 6) - 1, dy0 = y0 - c, ay = y0 - cy, by = y0 - y1, ystep = -1, bias = 1;
    }
    int32_t col, col_end, dx0, ax, bx, xstep, xoff;
    if (x1 > x0) {
        int32_t c = ((x0 + 32) & ~63) + 32;
        col = c >> 6, col_end = ((x1 - 33) >> 6) + 1, dx0 = c - x0, ax = cx - x0, bx = x1 - x0, xstep = 1, xoff = 0;
    } else {
        int32_t c = ((x0 - 33) & ~63) + 32;
        col = c >> 6, col_end = ((x1 + 32) >> 6) - 1, dx0 = x0 - c, ax = x0 - cx, bx = x0 - x1, xstep = -1, xoff = 1;
        bias = 1 - bias;
    }
    sc->dir = y1 > y0 ? -1 : 1;
    if (row == row_end)
        return true;
    if (col == col_end) {
        for (; row != row_end; row += ystep)
            spline_emit(sc, col + xoff, row);
        return true;
    }
    int32_t c2 = wrap32(2 * ((int64_t)by * ax - (int64_t)bx * ay));
    int p1 = bit_length(c2), p2 = bit_length(bx > by ? bx : by);
    if (p2 > 12 || p1 > 25)
        return false;
    int e = lower[p1 + p2], s = 6 - e;
    if (e > 0) {
        int32_t r = 1 << (e - 1);
        bx = (bx + r) >> e, by = (by + r) >> e, ax = (ax + r) >> e, ay = (ay + r) >> e;
        dx0 = (dx0 + r) >> e, dy0 = (dy0 + r) >> e;
        c2 = wrap32(2 * ((int64_t)by * ax - (int64_t)bx * ay));
    }
    int64_t t = (int64_t)c2 * bx, u = (int64_t)c2 * by;
    if ((t < 0 ? -t : t) >= 0x23000000 || (u < 0 ? -u : u) >= 0x23000000)
        return false;
    int32_t qx = bx - 2 * ax, qy = by - 2 * ay, full = 1 << s;
    int32_t qy2 = qy * qy, nqxy = -(qy * qx), qx2 = qx * qx, cay = c2 * ay, cax = c2 * ax;
    int32_t f, dx, dy, near_x, step_xy, near_y;
    if (p2 > 7) {
        int32_t half = full >> 1;
        dx = wrap32((int64_t)(dx0 + half) * qy2 + (int64_t)nqxy * dy0 + cay);
        dy = wrap32((int64_t)(half + dy0) * qx2 + (int64_t)nqxy * dx0 - cax);
        near_x = qy2 << (s - 1), step_xy = nqxy << s, near_y = qx2 << (s - 1);
        f = wrap32((int64_t)(wrap32((int64_t)(qy2 >> 1) * dx0 + (int64_t)nqxy * dy0 + cay) >> s) * dx0 +
                   (int64_t)(wrap32((int64_t)(qx2 >> 1) * dy0 - cax) >> s) * dy0);
    } else {
        dx = wrap32(((int64_t)(full + 2 * dx0) * qy2 + 2 * (int64_t)nqxy * dy0 + 2 * (int64_t)cay) << s);
        dy = wrap32((2 * (int64_t)nqxy * dx0 + (int64_t)(full + 2 * dy0) * qx2 - 2 * (int64_t)cax) << s);
        step_xy = (2 * nqxy) << (2 * s), near_x = qy2 << (2 * s), near_y = qx2 << (2 * s);
        f = wrap32(((int64_t)qy2 * dx0 + 2 * (int64_t)nqxy * dy0 + 2 * (int64_t)cay) * dx0 +
                   (-2 * (int64_t)cax + (int64_t)qx2 * dy0) * dy0);
    }
    f += bias;
    int32_t step_x = 2 * near_x, step_y = 2 * near_y;
    col += xoff, col_end += xoff;
    while (col != col_end) {
        if (row == row_end)
            return true;
        bool across = c2 > 0 ? f < 0 || dy > near_y : !(f < 0 || dx > near_x);
        if (across) {
            col += xstep;
            f = wrap32((int64_t)f + dx), dx = wrap32((int64_t)dx + step_x), dy = wrap32((int64_t)dy + step_xy);
        } else {
            spline_emit(sc, col, row);
            f = wrap32((int64_t)f + dy), row += ystep;
            dx = wrap32((int64_t)dx + step_xy), dy = wrap32((int64_t)dy + step_y);
        }
    }
    for (; row != row_end; row += ystep)
        spline_emit(sc, col, row);
    return true;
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

/* EvaluateSpline: cuts a curve where it turns along y, then along x, then in halves past 50 pixels. */
static bool evaluate_spline(Scan *sc, int32_t x0, int32_t y0, int32_t cx, int32_t cy, int32_t x1, int32_t y1, int depth)
{
    if (depth > 64)
        return false;
    for (;;) {
        int32_t dx1 = cx - x0, dx2 = x1 - cx, dy1 = cy - y0, dy2 = y1 - cy;
        if ((dy1 > 0 && dy2 < 0) || (dy1 < 0 && dy2 > 0)) {
            int32_t d = dy1 - dy2;
            int32_t ax = x0 + comp_div(d, (int64_t)dx1 * dy1);
            int32_t bx = cx + comp_div(d, (int64_t)dx2 * dy1);
            int32_t mx = ax + comp_div(d, (int64_t)(bx - ax) * dy1);
            int32_t my = y0 + comp_div(d, (int64_t)dy1 * dy1);
            if (!evaluate_spline(sc, x0, y0, ax, my, mx, my, depth + 1))
                return false;
            x0 = mx, y0 = my, cx = bx, cy = my;
            continue;
        }
        if ((dx1 > 0 && dx2 < 0) || (dx1 < 0 && dx2 > 0)) {
            int32_t d = dx1 - dx2;
            int32_t ay = y0 + comp_div(d, (int64_t)dy1 * dx1);
            int32_t by = cy + comp_div(d, (int64_t)dy2 * dx1);
            int32_t my = ay + comp_div(d, (int64_t)(by - ay) * dx1);
            int32_t mx = x0 + comp_div(d, (int64_t)dx1 * dx1);
            if (!evaluate_spline(sc, x0, y0, mx, ay, mx, my, depth + 1))
                return false;
            x0 = mx, y0 = my, cx = mx, cy = by;
            continue;
        }
        if ((x1 - x0 < 0 ? x0 - x1 : x1 - x0) > 3200 || (y1 - y0 < 0 ? y0 - y1 : y1 - y0) > 3200) {
            int32_t ay = (y0 + cy) >> 1, by = (cy + y1) >> 1, ax = (x0 + cx) >> 1, bx = (cx + x1) >> 1;
            int32_t my = (ay + by) >> 1, mx = (bx + ax) >> 1;
            if (!evaluate_spline(sc, x0, y0, ax, ay, mx, my, depth + 1))
                return false;
            x0 = mx, y0 = my, cx = bx, cy = by;
            continue;
        }
        step_to(sc, x1, y1);
        if ((int64_t)dy2 * dx1 == (int64_t)dy1 * dx2) {
            calc_line(sc, x0, y0, x1, y1);
            return true;
        }
        return calc_spline(sc, x0, y0, cx, cy, x1, y1);
    }
}

bool mime_ttf_win_rows(const MimeAllocator *alloc, const int32_t *xy, const uint8_t *on, const uint32_t *ends,
                       uint32_t contours, int rows, MimeTtfRowCross **out, size_t *count)
{
    Scan sc = {.alloc = alloc, .rows = rows};
    bool ok = true;
    for (uint32_t c = 0, s = 0; c < contours && ok && !sc.failed; s = ends[c] + 1, c++) {
        uint32_t e = ends[c];
        if (e <= s)
            continue;
#define PX(i) xy[2 * (i)]
#define PY(i) xy[2 * (i) + 1]
        /*
         * the walk starts at the last point when it is on the curve and goes round from the first. else it starts at
         * the one before, or between the two, and the last point leads.
         */
        uint32_t len = e - s + 1;
        int32_t sx = PX(e), sy = PY(e);
        bool last_on = on[e] != 0;
        if (!last_on) {
            sx = PX(e - 1), sy = PY(e - 1);
            if (!on[e - 1])
                sx = (PX(e - 1) + PX(e) + 1) >> 1, sy = (PY(e - 1) + PY(e) + 1) >> 1;
        }
#define ELEM(k) (last_on ? s + (k) : (k) == 0 ? e : s + (k) - 1)
        sc.cur_x = sx, sc.cur_y = sy, sc.first = true;
        int32_t x0 = sx, y0 = sy;
        uint32_t k = 0;
        while (k < len && ok && !sc.failed) {
            uint32_t a = ELEM(k);
            if (on[a]) {
                step_to(&sc, PX(a), PY(a));
                calc_line(&sc, x0, y0, PX(a), PY(a));
                x0 = PX(a), y0 = PY(a);
                k++;
                continue;
            }
            uint32_t b = k + 1 < len ? ELEM(k + 1) : e;
            int32_t ex, ey;
            if (on[b]) {
                ex = PX(b), ey = PY(b);
                k += 2;
            } else {
                ex = (PX(a) + PX(b) + 1) >> 1, ey = (PY(a) + PY(b) + 1) >> 1;
                k++;
            }
            ok = evaluate_spline(&sc, x0, y0, PX(a), PY(a), ex, ey, 0);
            x0 = ex, y0 = ey;
        }
#undef ELEM
        /* fsc_EndContourEndpoint: the start point is settled last, with the point after it the walk kept. */
        if ((sc.cur_y & 63) == 32 && !sc.first)
            check_horiz(&sc, sc.next_x, sc.next_y);
#undef PX
#undef PY
    }
    if (!ok || sc.failed) {
        if (sc.v)
            mime_free(alloc, sc.v);
        return false;
    }
    *out = sc.v;
    *count = sc.count;
    return true;
}
