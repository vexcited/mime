/*
 * paths: figures recorded between BeginPath and EndPath, then filled, stroked, turned into regions or selected as
 * the clip region. like gdi, points are transformed when recorded and kept in device coordinates.
 */
#include "../win32k.h"

#define PATH_CURVE_STEPS 16

/* ------------------------------------------------------------------ recording */

void PathFree(GDI_PATH *p)
{
    W32Free(p->Points);
    W32Free(p->Types);
    memset(p, 0, sizeof(*p));
}

BOOLEAN DcIsPathOpen(DC *dc)
{
    return dc->PathState == PATH_OPEN;
}

static BOOLEAN path_add(GDI_PATH *p, LONG x, LONG y, BYTE type)
{
    if (p->Count == p->Capacity) {
        ULONG cap = p->Capacity ? p->Capacity * 2 : 32;
        if (cap > 1024 * 1024)
            return FALSE;
        POINT *pts = W32Alloc(cap * sizeof(POINT));
        BYTE *types = W32Alloc(cap);
        if (!pts || !types) {
            W32Free(pts);
            W32Free(types);
            return FALSE;
        }
        if (p->Count) {
            memcpy(pts, p->Points, p->Count * sizeof(POINT));
            memcpy(types, p->Types, p->Count);
        }
        W32Free(p->Points);
        W32Free(p->Types);
        p->Points = pts;
        p->Types = types;
        p->Capacity = cap;
    }
    p->Points[p->Count] = (POINT){x, y};
    p->Types[p->Count] = type;
    p->Count++;
    return TRUE;
}

static void to_device(DC *dc, LONG *x, LONG *y)
{
    DcLogicalToDevice(dc, x, y);
}

/* starts a figure at the current position when the previous one ended. */
static BOOLEAN begin_figure(DC *dc)
{
    GDI_PATH *p = &dc->Path;
    if (!p->NewFigure && p->Count)
        return TRUE;
    LONG x = dc->State.CurrentPos.x, y = dc->State.CurrentPos.y;
    to_device(dc, &x, &y);
    p->NewFigure = FALSE;
    return path_add(p, x, y, PT_MOVETO);
}

BOOLEAN PathMoveTo(DC *dc, LONG x, LONG y)
{
    (void)x;
    (void)y;
    dc->Path.NewFigure = TRUE;
    return TRUE;
}

BOOLEAN PathLineTo(DC *dc, LONG x, LONG y)
{
    if (!begin_figure(dc))
        return FALSE;
    to_device(dc, &x, &y);
    return path_add(&dc->Path, x, y, PT_LINETO);
}

BOOLEAN PathBezierTo(DC *dc, const POINT *pts, ULONG count)
{
    if (count % 3 || !begin_figure(dc))
        return FALSE;
    for (ULONG i = 0; i < count; i++) {
        LONG x = pts[i].x, y = pts[i].y;
        to_device(dc, &x, &y);
        if (!path_add(&dc->Path, x, y, PT_BEZIERTO))
            return FALSE;
    }
    return TRUE;
}

BOOLEAN PathPolygon(DC *dc, const POINT *pts, ULONG count, BOOLEAN close)
{
    if (!count)
        return TRUE;
    for (ULONG i = 0; i < count; i++) {
        LONG x = pts[i].x, y = pts[i].y;
        to_device(dc, &x, &y);
        if (!path_add(&dc->Path, x, y, i ? PT_LINETO : PT_MOVETO))
            return FALSE;
    }
    if (close && count > 1) {
        dc->Path.Types[dc->Path.Count - 1] |= PT_CLOSEFIGURE;
        dc->Path.NewFigure = TRUE;
    } else {
        dc->Path.NewFigure = FALSE;
    }
    return TRUE;
}

BOOLEAN PathRectangle(DC *dc, LONG left, LONG top, LONG right, LONG bottom)
{
    if (left > right) {
        LONG t = left;
        left = right;
        right = t;
    }
    if (top > bottom) {
        LONG t = top;
        top = bottom;
        bottom = t;
    }
    if (dc->State.GraphicsMode == GM_COMPATIBLE) {
        right--;
        bottom--;
    }
    /* counterclockwise, as windows records rectangles with the default arc direction. */
    POINT pts[4] = {{right, top}, {left, top}, {left, bottom}, {right, bottom}};
    return PathPolygon(dc, pts, 4, TRUE);
}

BOOLEAN PathEllipse(DC *dc, LONG left, LONG top, LONG right, LONG bottom)
{
    /* four cubic arcs with the usual 0.5523 control distance, in 1/1000 units. */
    LONG cx = (left + right) / 2, cy = (top + bottom) / 2;
    LONG rx = (right - left) / 2, ry = (bottom - top) / 2;
    LONG kx = rx * 552 / 1000, ky = ry * 552 / 1000;
    POINT start = {right, cy};
    POINT curves[12] = {
        {right, cy - ky}, {cx + kx, top},    {cx, top},
        {cx - kx, top},   {left, cy - ky},   {left, cy},
        {left, cy + ky},  {cx - kx, bottom}, {cx, bottom},
        {cx + kx, bottom}, {right, cy + ky}, {right, cy},
    };
    LONG x = start.x, y = start.y;
    to_device(dc, &x, &y);
    if (!path_add(&dc->Path, x, y, PT_MOVETO))
        return FALSE;
    dc->Path.NewFigure = FALSE;
    for (ULONG i = 0; i < 12; i++) {
        x = curves[i].x;
        y = curves[i].y;
        to_device(dc, &x, &y);
        if (!path_add(&dc->Path, x, y, PT_BEZIERTO))
            return FALSE;
    }
    dc->Path.Types[dc->Path.Count - 1] |= PT_CLOSEFIGURE;
    dc->Path.NewFigure = TRUE;
    return TRUE;
}

/* ------------------------------------------------------------------ flattening */

typedef struct POLYGONS {
    POINT *Points;
    ULONG *Counts;
    BOOLEAN *Closed;
    ULONG PointCount;
    ULONG PolygonCount;
    ULONG PointCapacity;
    ULONG PolygonCapacity;
} POLYGONS;

static BOOLEAN poly_point(POLYGONS *pg, LONG x, LONG y)
{
    if (pg->PointCount == pg->PointCapacity) {
        ULONG cap = pg->PointCapacity ? pg->PointCapacity * 2 : 64;
        POINT *pts = W32Alloc(cap * sizeof(POINT));
        if (!pts)
            return FALSE;
        if (pg->PointCount)
            memcpy(pts, pg->Points, pg->PointCount * sizeof(POINT));
        W32Free(pg->Points);
        pg->Points = pts;
        pg->PointCapacity = cap;
    }
    pg->Points[pg->PointCount++] = (POINT){x, y};
    pg->Counts[pg->PolygonCount - 1]++;
    return TRUE;
}

static BOOLEAN poly_begin(POLYGONS *pg)
{
    if (pg->PolygonCount == pg->PolygonCapacity) {
        ULONG cap = pg->PolygonCapacity ? pg->PolygonCapacity * 2 : 8;
        ULONG *counts = W32Alloc(cap * sizeof(ULONG));
        BOOLEAN *closed = W32Alloc(cap * sizeof(BOOLEAN));
        if (!counts || !closed) {
            W32Free(counts);
            W32Free(closed);
            return FALSE;
        }
        if (pg->PolygonCount) {
            memcpy(counts, pg->Counts, pg->PolygonCount * sizeof(ULONG));
            memcpy(closed, pg->Closed, pg->PolygonCount * sizeof(BOOLEAN));
        }
        W32Free(pg->Counts);
        W32Free(pg->Closed);
        pg->Counts = counts;
        pg->Closed = closed;
        pg->PolygonCapacity = cap;
    }
    pg->Counts[pg->PolygonCount] = 0;
    pg->Closed[pg->PolygonCount] = FALSE;
    pg->PolygonCount++;
    return TRUE;
}

static void poly_free(POLYGONS *pg)
{
    W32Free(pg->Points);
    W32Free(pg->Counts);
    W32Free(pg->Closed);
    memset(pg, 0, sizeof(*pg));
}

/* turns the path into polylines, curves flattened, with the figures that were closed marked. */
static BOOLEAN flatten(const GDI_PATH *p, POLYGONS *pg)
{
    memset(pg, 0, sizeof(*pg));
    for (ULONG i = 0; i < p->Count;) {
        BYTE type = p->Types[i] & ~PT_CLOSEFIGURE;
        if (type == PT_MOVETO || !pg->PolygonCount) {
            if (!poly_begin(pg) || !poly_point(pg, p->Points[i].x, p->Points[i].y))
                goto fail;
            if (p->Types[i] & PT_CLOSEFIGURE)
                pg->Closed[pg->PolygonCount - 1] = TRUE;
            i++;
            continue;
        }
        if (type == PT_BEZIERTO && i + 2 < p->Count) {
            POINT p0 = pg->Points[pg->PointCount - 1], c1 = p->Points[i], c2 = p->Points[i + 1], p3 = p->Points[i + 2];
            for (int s = 1; s <= PATH_CURVE_STEPS; s++) {
                LONG64 t = s, u = PATH_CURVE_STEPS - s, d = (LONG64)PATH_CURVE_STEPS * PATH_CURVE_STEPS * PATH_CURVE_STEPS;
                LONG64 x = u * u * u * p0.x + 3 * u * u * t * c1.x + 3 * u * t * t * c2.x + t * t * t * p3.x;
                LONG64 y = u * u * u * p0.y + 3 * u * u * t * c1.y + 3 * u * t * t * c2.y + t * t * t * p3.y;
                if (!poly_point(pg, (LONG)((x + d / 2) / d), (LONG)((y + d / 2) / d)))
                    goto fail;
            }
            if (p->Types[i + 2] & PT_CLOSEFIGURE)
                pg->Closed[pg->PolygonCount - 1] = TRUE;
            i += 3;
            continue;
        }
        if (!poly_point(pg, p->Points[i].x, p->Points[i].y))
            goto fail;
        if (p->Types[i] & PT_CLOSEFIGURE)
            pg->Closed[pg->PolygonCount - 1] = TRUE;
        i++;
    }
    return TRUE;
fail:
    poly_free(pg);
    return FALSE;
}

/* ------------------------------------------------------------------ scan conversion */

typedef struct CROSSING {
    LONG X;
    int Dir;
} CROSSING;

static void sort_crossings(CROSSING *c, ULONG n)
{
    for (ULONG i = 1; i < n; i++) {
        CROSSING v = c[i];
        ULONG k = i;
        while (k && c[k - 1].X > v.X) {
            c[k] = c[k - 1];
            k--;
        }
        c[k] = v;
    }
}

/* a pixel is inside when its center is; spans of one scanline become one band. */
BOOLEAN RgnFromPolygons(REGION *out, const POINT *pts, const ULONG *counts, ULONG polygons, int fill_mode)
{
    RgnClear(out);
    ULONG total = 0;
    LONG top = 0x7FFFFFFF, bottom = -0x7FFFFFFF;
    for (ULONG i = 0; i < polygons; i++)
        total += counts[i];
    if (!total)
        return TRUE;
    for (ULONG i = 0; i < total; i++) {
        top = W32Min(top, pts[i].y);
        bottom = W32Max(bottom, pts[i].y);
    }
    CROSSING *cross = W32Alloc((total + 2) * sizeof(CROSSING));
    LONG *spans = W32Alloc((total + 2) * sizeof(LONG));
    RECT *rects = nullptr;
    ULONG count = 0, capacity = 0;
    BOOLEAN ok = cross && spans;
    LONG prev_first = -1, prev_count = 0; /* rects of the previous band, for vertical merging. */
    for (LONG y = top; ok && y < bottom; y++) {
        /* edges are sampled at the pixel center, half open at their lower end. */
        LONG64 sy2 = (LONG64)y * 2 + 1;
        ULONG n = 0, base = 0;
        for (ULONG p = 0; p < polygons; p++) {
            ULONG c = counts[p];
            for (ULONG k = 0; k < c; k++) {
                POINT a = pts[base + k], b = pts[base + (k + 1) % c];
                LONG64 ay = (LONG64)a.y * 2, by = (LONG64)b.y * 2;
                if (ay == by || (sy2 < ay && sy2 < by) || (sy2 >= ay && sy2 >= by))
                    continue;
                /* x at the center line, rounded to the pixel whose center it passes. */
                LONG64 num = (LONG64)(b.x - a.x) * (sy2 - ay);
                LONG64 den = by - ay;
                LONG64 x2 = (LONG64)a.x * 2 + num * 2 / den; /* doubled x. */
                cross[n].X = (LONG)(x2 >> 1);
                cross[n].Dir = by > ay ? 1 : -1;
                n++;
            }
            base += c;
        }
        sort_crossings(cross, n);
        ULONG ns = 0;
        if (fill_mode == WINDING) {
            int wind = 0;
            for (ULONG k = 0; k < n; k++) {
                int before = wind;
                wind += cross[k].Dir;
                if (!before && wind)
                    spans[ns++] = cross[k].X;
                else if (before && !wind)
                    spans[ns++] = cross[k].X;
            }
        } else {
            for (ULONG k = 0; k < n; k++)
                spans[ns++] = cross[k].X;
        }
        ns &= ~1u;
        /* drop empty spans and merge touching ones. */
        ULONG m = 0;
        for (ULONG k = 0; k < ns; k += 2) {
            if (spans[k] >= spans[k + 1])
                continue;
            if (m && spans[m - 1] >= spans[k]) {
                spans[m - 1] = W32Max(spans[m - 1], spans[k + 1]);
                continue;
            }
            spans[m++] = spans[k];
            spans[m++] = spans[k + 1];
        }
        ULONG pairs = m / 2;
        /* extend the previous band when this scanline has the same spans. */
        if (prev_first >= 0 && (LONG)pairs == prev_count && rects[prev_first].bottom == y) {
            BOOLEAN same = TRUE;
            for (ULONG k = 0; k < pairs && same; k++)
                same = rects[prev_first + k].left == spans[2 * k] && rects[prev_first + k].right == spans[2 * k + 1];
            if (same) {
                for (ULONG k = 0; k < pairs; k++)
                    rects[prev_first + k].bottom = y + 1;
                continue;
            }
        }
        if (!pairs) {
            prev_first = -1;
            prev_count = 0;
            continue;
        }
        if (count + pairs > capacity) {
            ULONG cap = capacity ? capacity * 2 : 64;
            while (cap < count + pairs)
                cap *= 2;
            RECT *grown = W32Alloc(cap * sizeof(RECT));
            if (!grown) {
                ok = FALSE;
                break;
            }
            if (count)
                memcpy(grown, rects, count * sizeof(RECT));
            W32Free(rects);
            rects = grown;
            capacity = cap;
        }
        prev_first = (LONG)count;
        prev_count = (LONG)pairs;
        for (ULONG k = 0; k < pairs; k++)
            rects[count++] = (RECT){spans[2 * k], y, spans[2 * k + 1], y + 1};
    }
    W32Free(cross);
    W32Free(spans);
    if (!ok) {
        W32Free(rects);
        return FALSE;
    }
    W32Free(out->Rects);
    out->Rects = rects;
    out->Count = count;
    out->Capacity = capacity;
    if (count) {
        RECT e = rects[0];
        for (ULONG i = 1; i < count; i++) {
            e.left = W32Min(e.left, rects[i].left);
            e.right = W32Max(e.right, rects[i].right);
            e.bottom = W32Max(e.bottom, rects[i].bottom);
        }
        out->Extents = e;
    } else {
        out->Extents = (RECT){0, 0, 0, 0};
    }
    return TRUE;
}

/* ------------------------------------------------------------------ region transforms */

static LONG round_d(double v)
{
    return (LONG)(v >= 0 ? v + 0.5 : v - 0.5);
}

BOOLEAN RgnTransform(REGION *out, const RECT *rects, ULONG count, const XFORM *m)
{
    if (!m->eM12 && !m->eM21) {
        RECT *t = W32Alloc((SIZE_T)count * sizeof(RECT) + 1);
        if (!t)
            return FALSE;
        for (ULONG i = 0; i < count; i++) {
            LONG x0 = round_d((double)rects[i].left * m->eM11 + m->eDx);
            LONG x1 = round_d((double)rects[i].right * m->eM11 + m->eDx);
            LONG y0 = round_d((double)rects[i].top * m->eM22 + m->eDy);
            LONG y1 = round_d((double)rects[i].bottom * m->eM22 + m->eDy);
            t[i] = (RECT){W32Min(x0, x1), W32Min(y0, y1), W32Max(x0, x1), W32Max(y0, y1)};
        }
        BOOLEAN ok = RgnFromRects(out, t, count);
        W32Free(t);
        return ok;
    }
    POINT *pts = W32Alloc((SIZE_T)count * 4 * sizeof(POINT) + 1);
    ULONG *counts = W32Alloc((SIZE_T)count * sizeof(ULONG) + 1);
    BOOLEAN ok = FALSE;
    if (pts && counts) {
        for (ULONG i = 0; i < count; i++) {
            LONG xs[4] = {rects[i].left, rects[i].right, rects[i].right, rects[i].left};
            LONG ys[4] = {rects[i].top, rects[i].top, rects[i].bottom, rects[i].bottom};
            for (int k = 0; k < 4; k++)
                pts[i * 4 + k] = (POINT){round_d((double)xs[k] * m->eM11 + (double)ys[k] * m->eM21 + m->eDx),
                                         round_d((double)xs[k] * m->eM12 + (double)ys[k] * m->eM22 + m->eDy)};
            counts[i] = 4;
        }
        ok = RgnFromPolygons(out, pts, counts, count, WINDING);
    }
    W32Free(pts);
    W32Free(counts);
    return ok;
}

/* ------------------------------------------------------------------ widening */

static double sqrt_d(double v)
{
    if (v <= 0)
        return 0;
    double r = v > 1 ? v : 1;
    for (int i = 0; i < 64; i++) {
        double n = (r + v / r) / 2;
        if (n == r)
            break;
        r = n;
    }
    return r;
}

typedef struct OUTLINE_BUILDER {
    GDI_PATH *Path;
    BOOLEAN Open; /* a figure was started. */
    BOOLEAN Ok;
} OUTLINE_BUILDER;

typedef struct WIDEN_PEN {
    double Half;
    UINT Cap;
    UINT Join;
    double Miter;
} WIDEN_PEN;

static void out_point(OUTLINE_BUILDER *b, double x, double y)
{
    if (b->Ok)
        b->Ok = path_add(b->Path, round_d(x), round_d(y), b->Open ? PT_LINETO : PT_MOVETO);
    b->Open = TRUE;
}

static void out_close(OUTLINE_BUILDER *b)
{
    if (b->Ok && b->Open && b->Path->Count)
        b->Path->Types[b->Path->Count - 1] |= PT_CLOSEFIGURE;
    b->Open = FALSE;
}

/*
 * an arc of at most half a turn around a center, from radius vector v to e, after the point at v, halved until the
 * chords are short. turn is the rotation sign, which picks the middle of a half turn.
 */
static void out_arc(OUTLINE_BUILDER *b, double cx, double cy, double vx, double vy, double ex, double ey, double h,
                    int turn, int depth)
{
    double cx2 = ex - vx, cy2 = ey - vy;
    if (depth >= 8 || cx2 * cx2 + cy2 * cy2 <= 2.25) {
        out_point(b, cx + ex, cy + ey);
        return;
    }
    double mx = vx + ex, my = vy + ey, ml = sqrt_d(mx * mx + my * my);
    if (ml < h * 1e-6) {
        mx = turn > 0 ? -vy : vy;
        my = turn > 0 ? vx : -vx;
    } else {
        mx = mx / ml * h;
        my = my / ml * h;
    }
    out_arc(b, cx, cy, vx, vy, mx, my, h, turn, depth + 1);
    out_arc(b, cx, cy, mx, my, ex, ey, h, turn, depth + 1);
}

/*
 * the points of one side at a vertex where direction d1 turns into d2, n1 and n2 being their normals on this side.
 * the outer side gets the join, the inner side goes through the vertex so the winding stays whole.
 */
static void out_join(OUTLINE_BUILDER *b, const WIDEN_PEN *pen, double px, double py, double n1x, double n1y,
                     double n2x, double n2y, double d1x, double d1y, double d2x, double d2y)
{
    double h = pen->Half;
    double cross = d1x * d2y - d1y * d2x, dot = d1x * d2x + d1y * d2y;
    double ax = px + n1x * h, ay = py + n1y * h, bx = px + n2x * h, by = py + n2y * h;
    if (cross > -1e-9 && cross < 1e-9 && dot > 0) {
        out_point(b, ax, ay);
        return;
    }
    if (n1x * d2x + n1y * d2y >= 0) {
        out_point(b, ax, ay);
        out_point(b, px, py);
        out_point(b, bx, by);
        return;
    }
    out_point(b, ax, ay);
    switch (pen->Join) {
    case PS_JOIN_MITER: {
        double cosine = n1x * n2x + n1y * n2y;
        /* the miter length over the half width is one over the cosine of half the angle between the normals. */
        if (1 + cosine > 1e-9 && 2 / (1 + cosine) <= pen->Miter * pen->Miter) {
            double mx = n1x + n2x, my = n1y + n2y, ml = sqrt_d(mx * mx + my * my);
            double len = h * sqrt_d(2 / (1 + cosine));
            out_point(b, px + mx / ml * len, py + my / ml * len);
        }
        out_point(b, bx, by);
        break;
    }
    case PS_JOIN_BEVEL:
        out_point(b, bx, by);
        break;
    default:
        out_arc(b, px, py, n1x * h, n1y * h, n2x * h, n2y * h, h, cross > 0 ? 1 : -1, 0);
        break;
    }
}

/* the cap at an end, d pointing out of the figure: from the side of normal n to the other. */
static void out_cap(OUTLINE_BUILDER *b, const WIDEN_PEN *pen, double px, double py, double dx, double dy)
{
    double h = pen->Half, nx = dy, ny = -dx;
    switch (pen->Cap) {
    case PS_ENDCAP_FLAT:
        out_point(b, px + nx * h, py + ny * h);
        out_point(b, px - nx * h, py - ny * h);
        break;
    case PS_ENDCAP_SQUARE:
        out_point(b, px + (nx + dx) * h, py + (ny + dy) * h);
        out_point(b, px + (dx - nx) * h, py + (dy - ny) * h);
        break;
    default:
        out_point(b, px + nx * h, py + ny * h);
        out_arc(b, px, py, nx * h, ny * h, -nx * h, -ny * h, h, 1, 0);
        break;
    }
}

/* the outline of one flattened figure; the normal of a direction dx, dy is dy, -dx. */
static void widen_figure(OUTLINE_BUILDER *b, const WIDEN_PEN *pen, const POINT *src, ULONG count, BOOLEAN closed)
{
    POINT *pts = W32Alloc((SIZE_T)count * sizeof(POINT) + sizeof(POINT));
    if (!pts) {
        b->Ok = FALSE;
        return;
    }
    ULONG n = 0;
    for (ULONG i = 0; i < count; i++)
        if (!n || pts[n - 1].x != src[i].x || pts[n - 1].y != src[i].y)
            pts[n++] = src[i];
    if (closed && n > 2 && pts[0].x == pts[n - 1].x && pts[0].y == pts[n - 1].y)
        n--;
    if (closed && n == 2)
        closed = FALSE;
    double h = pen->Half;
    if (n == 1) {
        /* a dot: round and square caps still mark it. */
        double x = pts[0].x, y = pts[0].y;
        if (pen->Cap == PS_ENDCAP_SQUARE) {
            out_point(b, x - h, y - h);
            out_point(b, x + h, y - h);
            out_point(b, x + h, y + h);
            out_point(b, x - h, y + h);
            out_close(b);
        } else if (pen->Cap != PS_ENDCAP_FLAT) {
            out_point(b, x + h, y);
            out_arc(b, x, y, h, 0, -h, 0, h, 1, 0);
            out_arc(b, x, y, -h, 0, h, 0, h, 1, 0);
            out_close(b);
        }
    }
    ULONG segs = closed ? n : n - 1;
    double *d = n >= 2 ? W32Alloc((SIZE_T)segs * 2 * sizeof(double)) : nullptr;
    if (n >= 2 && !d)
        b->Ok = FALSE;
    if (d) {
        for (ULONG i = 0; i < segs; i++) {
            double ex = pts[(i + 1) % n].x - pts[i].x, ey = pts[(i + 1) % n].y - pts[i].y;
            double l = sqrt_d(ex * ex + ey * ey);
            d[2 * i] = ex / l;
            d[2 * i + 1] = ey / l;
        }
#define DX(i) d[2 * (i)]
#define DY(i) d[2 * (i) + 1]
        if (closed) {
            for (ULONG i = 0; i < n; i++) {
                ULONG in = (i + n - 1) % n;
                out_join(b, pen, pts[i].x, pts[i].y, DY(in), -DX(in), DY(i), -DX(i), DX(in), DY(in), DX(i), DY(i));
            }
            out_close(b);
            for (ULONG k = 0; k < n; k++) {
                ULONG i = (n - k) % n, prev = (i + n - 1) % n;
                out_join(b, pen, pts[i].x, pts[i].y, -DY(i), DX(i), -DY(prev), DX(prev), -DX(i), -DY(i), -DX(prev),
                         -DY(prev));
            }
            out_close(b);
        } else {
            /* along one side, around the end, back along the other side and around the start. */
            out_point(b, pts[0].x + DY(0) * h, pts[0].y - DX(0) * h);
            for (ULONG i = 1; i + 1 < n; i++)
                out_join(b, pen, pts[i].x, pts[i].y, DY(i - 1), -DX(i - 1), DY(i), -DX(i), DX(i - 1), DY(i - 1), DX(i),
                         DY(i));
            out_cap(b, pen, pts[n - 1].x, pts[n - 1].y, DX(segs - 1), DY(segs - 1));
            for (ULONG i = n - 2; i >= 1; i--)
                out_join(b, pen, pts[i].x, pts[i].y, -DY(i), DX(i), -DY(i - 1), DX(i - 1), -DX(i), -DY(i), -DX(i - 1),
                         -DY(i - 1));
            out_cap(b, pen, pts[0].x, pts[0].y, -DX(0), -DY(0));
            out_close(b);
        }
#undef DX
#undef DY
        W32Free(d);
    }
    W32Free(pts);
}

static void widen_pen(DC *dc, WIDEN_PEN *pen)
{
    const PEN *p = dc->State.Pen;
    pen->Half = DcPenWidth(dc) / 2.0;
    BOOLEAN ext = p->Header.Type == GDI_TYPE_EXTPEN;
    /* pens of CreatePen are round at the ends and joins. */
    pen->Cap = ext ? p->Style & PS_ENDCAP_MASK : PS_ENDCAP_ROUND;
    pen->Join = ext ? p->Style & PS_JOIN_MASK : PS_JOIN_ROUND;
    pen->Miter = dc->State.MiterLimit;
}

/* the outline the dc's pen would stroke along the path. */
static BOOLEAN widen(DC *dc, GDI_PATH *out)
{
    POLYGONS pg;
    if (!flatten(&dc->Path, &pg))
        return FALSE;
    WIDEN_PEN pen;
    widen_pen(dc, &pen);
    memset(out, 0, sizeof(*out));
    OUTLINE_BUILDER b = {out, FALSE, TRUE};
    ULONG base = 0;
    for (ULONG i = 0; i < pg.PolygonCount && b.Ok; i++) {
        widen_figure(&b, &pen, pg.Points + base, pg.Counts[i], pg.Closed[i]);
        base += pg.Counts[i];
    }
    poly_free(&pg);
    if (!b.Ok)
        PathFree(out);
    return b.Ok;
}

/* ------------------------------------------------------------------ path operations */

static BOOLEAN path_region(DC *dc, REGION *out)
{
    POLYGONS pg;
    if (!flatten(&dc->Path, &pg))
        return FALSE;
    BOOLEAN ok = RgnFromPolygons(out, pg.Points, pg.Counts, pg.PolygonCount,
                                 dc->State.PolyFillMode == WINDING ? WINDING : ALTERNATE);
    poly_free(&pg);
    return ok;
}

static void discard_path(DC *dc)
{
    PathFree(&dc->Path);
    dc->PathState = PATH_NONE;
}

static void fill_path(DC *dc, REGION *clip, RECT *dirty)
{
    REGION area;
    RgnInit(&area);
    if (path_region(dc, &area)) {
        RgnOffset(&area, dc->Origin.x, dc->Origin.y);
        REGION c;
        RgnInit(&c);
        RgnCombine(&c, clip, &area, RGN_AND);
        if (!RgnIsEmpty(&c) && dc->State.Brush->Style != BS_NULL) {
            DrawBrushRect(dc, &c, &c.Extents, dc->State.Brush, PATCOPY);
            RectUnion(dirty, dirty, &c.Extents);
        }
        RgnFree(&c);
    }
    RgnFree(&area);
}

static void stroke_path(DC *dc, REGION *clip, RECT *dirty)
{
    /* geometric pens fill their outline. */
    if (DcPenWidth(dc) > 1 && PenStyle(dc->State.Pen) != PS_NULL) {
        GDI_PATH outline;
        if (!widen(dc, &outline))
            return;
        POLYGONS pg;
        if (flatten(&outline, &pg)) {
            REGION area;
            RgnInit(&area);
            if (RgnFromPolygons(&area, pg.Points, pg.Counts, pg.PolygonCount, WINDING)) {
                RgnOffset(&area, dc->Origin.x, dc->Origin.y);
                RgnCombine(&area, &area, clip, RGN_AND);
                if (!RgnIsEmpty(&area)) {
                    const PEN *p = dc->State.Pen;
                    ULONG pixel = DcColorPixel(dc, p->Header.Handle == GdiStockHandle(DC_PEN) ? dc->State.PenColor : p->Color);
                    DrawFillRectRop(dc->Surface, &area, &area.Extents, pixel, dc->State.Rop2);
                    RectUnion(dirty, dirty, &area.Extents);
                }
            }
            RgnFree(&area);
            poly_free(&pg);
        }
        PathFree(&outline);
        return;
    }
    POLYGONS pg;
    if (!flatten(&dc->Path, &pg))
        return;
    ULONG base = 0;
    for (ULONG i = 0; i < pg.PolygonCount; i++) {
        ULONG n = pg.Counts[i];
        for (ULONG k = 0; k + 1 < n + (pg.Closed[i] ? 1 : 0); k++) {
            POINT a = pg.Points[base + k], b = pg.Points[base + (k + 1) % n];
            DrawLine(dc, clip, a.x + dc->Origin.x, a.y + dc->Origin.y, b.x + dc->Origin.x, b.y + dc->Origin.y, dirty);
        }
        base += n;
    }
    poly_free(&pg);
}

static DC *closed_path_dc(HDC hdc)
{
    DC *dc = DcLookup(hdc);
    if (!dc) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return nullptr;
    }
    if (dc->PathState != PATH_CLOSED) {
        W32SetLastError(ERROR_CAN_NOT_COMPLETE);
        return nullptr;
    }
    return dc;
}

BOOL NTAPI NtGdiBeginPath(HDC hdc)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    if (dc) {
        PathFree(&dc->Path);
        dc->PathState = PATH_OPEN;
        dc->Path.NewFigure = TRUE;
    }
    UserLeave();
    if (!dc)
        W32SetLastError(ERROR_INVALID_HANDLE);
    return dc != nullptr;
}

BOOL NTAPI NtGdiEndPath(HDC hdc)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    BOOL ok = dc && dc->PathState == PATH_OPEN;
    if (ok)
        dc->PathState = PATH_CLOSED;
    UserLeave();
    if (!ok)
        W32SetLastError(dc ? ERROR_CAN_NOT_COMPLETE : ERROR_INVALID_HANDLE);
    return ok;
}

BOOL NTAPI NtGdiAbortPath(HDC hdc)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    if (dc)
        discard_path(dc);
    UserLeave();
    if (!dc)
        W32SetLastError(ERROR_INVALID_HANDLE);
    return dc != nullptr;
}

BOOL NTAPI NtGdiCloseFigure(HDC hdc)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    BOOL ok = dc && dc->PathState == PATH_OPEN && dc->Path.Count;
    if (ok) {
        BYTE *last = &dc->Path.Types[dc->Path.Count - 1];
        if ((*last & ~PT_CLOSEFIGURE) == PT_MOVETO)
            ok = FALSE;
        else
            *last |= PT_CLOSEFIGURE;
        dc->Path.NewFigure = TRUE;
    }
    UserLeave();
    if (!ok)
        W32SetLastError(dc ? ERROR_CAN_NOT_COMPLETE : ERROR_INVALID_HANDLE);
    return ok;
}

BOOL NTAPI NtGdiFlattenPath(HDC hdc)
{
    UserEnter();
    DC *dc = closed_path_dc(hdc);
    BOOL ok = FALSE;
    POLYGONS pg;
    if (dc && flatten(&dc->Path, &pg)) {
        GDI_PATH flat;
        memset(&flat, 0, sizeof(flat));
        ULONG base = 0;
        ok = TRUE;
        for (ULONG i = 0; i < pg.PolygonCount && ok; i++) {
            for (ULONG k = 0; k < pg.Counts[i] && ok; k++)
                ok = path_add(&flat, pg.Points[base + k].x, pg.Points[base + k].y, k ? PT_LINETO : PT_MOVETO);
            if (ok && pg.Closed[i] && pg.Counts[i] > 1)
                flat.Types[flat.Count - 1] |= PT_CLOSEFIGURE;
            base += pg.Counts[i];
        }
        poly_free(&pg);
        if (ok) {
            PathFree(&dc->Path);
            dc->Path = flat;
        } else {
            PathFree(&flat);
        }
    }
    UserLeave();
    return ok;
}

static BOOL paint_path(HDC hdc, BOOLEAN fill, BOOLEAN stroke)
{
    UserEnter();
    DC *dc = closed_path_dc(hdc);
    BOOL ok = dc != nullptr;
    if (dc) {
        REGION clip;
        RgnInit(&clip);
        RECT dirty = {0, 0, 0, 0};
        if (DcGetClip(dc, &clip)) {
            if (fill)
                fill_path(dc, &clip, &dirty);
            if (stroke)
                stroke_path(dc, &clip, &dirty);
            DcMarkDrawn(dc, &dirty, &clip);
        }
        RgnFree(&clip);
        discard_path(dc);
    }
    UserLeave();
    return ok;
}

BOOL NTAPI NtGdiFillPath(HDC hdc)
{
    return paint_path(hdc, TRUE, FALSE);
}

BOOL NTAPI NtGdiStrokePath(HDC hdc)
{
    return paint_path(hdc, FALSE, TRUE);
}

BOOL NTAPI NtGdiStrokeAndFillPath(HDC hdc)
{
    return paint_path(hdc, TRUE, TRUE);
}

BOOL NTAPI NtGdiSelectClipPath(HDC hdc, int mode)
{
    if (mode < RGN_AND || mode > RGN_COPY) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    UserEnter();
    DC *dc = closed_path_dc(hdc);
    BOOL ok = FALSE;
    if (dc) {
        REGION area;
        RgnInit(&area);
        if (path_region(dc, &area)) {
            /* the clip region is in device coordinates, like the path. */
            if (mode == RGN_COPY || !dc->State.HasClip) {
                if (mode == RGN_COPY || mode == RGN_AND || mode == RGN_OR) {
                    RgnCopy(&dc->State.ClipRgn, &area);
                } else {
                    RECT all = {-0x4000000, -0x4000000, 0x4000000, 0x4000000};
                    REGION full;
                    RgnInit(&full);
                    RgnSetRect(&full, &all);
                    RgnCombine(&dc->State.ClipRgn, &full, &area, mode);
                    RgnFree(&full);
                }
            } else {
                RgnCombine(&dc->State.ClipRgn, &dc->State.ClipRgn, &area, mode);
            }
            dc->State.HasClip = TRUE;
            ok = TRUE;
        }
        RgnFree(&area);
        discard_path(dc);
    }
    UserLeave();
    return ok;
}

GDI_REGION *GdiCreateRegion(void);

BOOL NTAPI NtGdiWidenPath(HDC hdc)
{
    UserEnter();
    DC *dc = closed_path_dc(hdc);
    BOOL ok = FALSE;
    if (dc) {
        GDI_PATH outline;
        ok = widen(dc, &outline);
        if (ok) {
            PathFree(&dc->Path);
            dc->Path = outline;
        }
    }
    UserLeave();
    return ok;
}

HRGN NTAPI NtGdiPathToRegion(HDC hdc)
{
    UserEnter();
    DC *dc = closed_path_dc(hdc);
    HRGN h = nullptr;
    if (dc) {
        GDI_REGION *r = GdiCreateRegion();
        if (r && path_region(dc, &r->Region))
            h = (HRGN)r->Header.Handle;
        else if (r)
            GdiDeleteObject(&r->Header);
        discard_path(dc);
    }
    UserLeave();
    return h;
}

int NTAPI NtGdiGetPath(HDC hdc, POINT *user_points, BYTE *user_types, int count)
{
    UserEnter();
    DC *dc = closed_path_dc(hdc);
    int result = -1;
    POINT *pts = nullptr;
    BYTE *types = nullptr;
    if (dc) {
        int n = (int)dc->Path.Count;
        if (count == 0) {
            result = n;
        } else if (count < n) {
            W32SetLastError(ERROR_INVALID_PARAMETER);
        } else if (n) {
            pts = W32Alloc((SIZE_T)n * sizeof(POINT));
            types = W32Alloc((SIZE_T)n);
            if (pts && types) {
                for (int i = 0; i < n; i++) {
                    pts[i] = dc->Path.Points[i];
                    DcDeviceToLogical(dc, &pts[i].x, &pts[i].y);
                }
                memcpy(types, dc->Path.Types, (SIZE_T)n);
                result = n;
            }
        } else {
            result = 0;
        }
    }
    UserLeave();
    if (result > 0 && pts) {
        if (!NT_SUCCESS(MimeCopyToUser(user_points, pts, (SIZE_T)result * sizeof(POINT))) ||
            !NT_SUCCESS(MimeCopyToUser(user_types, types, (SIZE_T)result)))
            result = -1;
    }
    W32Free(pts);
    W32Free(types);
    return result;
}

#define PD_BEGINSUBPATH 0x00000001u
#define PD_ENDSUBPATH 0x00000002u
#define PD_RESETSTYLE 0x00000004u
#define PD_CLOSEFIGURE 0x00000008u
#define PD_BEZIERS 0x00000010u

#define PO_BEZIERS 0x00000001u

#define FP_ALTERNATEMODE 0x00000001u
#define FP_WINDINGMODE 0x00000002u

#define LA_GEOMETRIC 0x00000001u

MIME_STATIC_ASSERT(sizeof(POINT) == sizeof(POINTFIX), "POINTFIX size");

extern BOOL NTAPI EngLineTo(SURFOBJ *pso, CLIPOBJ *pco, BRUSHOBJ *pbo, LONG x1,
                            LONG y1, LONG x2, LONG y2, RECTL *prclBounds,
                            MIX mix);
extern BOOL NTAPI EngBitBlt(SURFOBJ *psoTrg, SURFOBJ *psoSrc, SURFOBJ *psoMask,
                            CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclTrg,
                            POINTL *pptlSrc, POINTL *pptlMask, BRUSHOBJ *pbo,
                            POINTL *pptlBrush, ROP4 rop4);

typedef struct ENG_RUN {
  LONG iStart;
  LONG iStop;
} ENG_RUN;

typedef struct ENG_CLIPLINE {
  POINTFIX ptfxA;
  POINTFIX ptfxB;
  LONG lStyleState;
  ULONG c;
  ENG_RUN arun[1];
} ENG_CLIPLINE, CLIPLINE;

static ENG_PATH **g_eng_path_ht;
static ULONG g_eng_path_count;
static ULONG g_eng_path_cap;

static ULONG eng_path_hash(const PATHOBJ *ppo)
{
  ULONG_PTR h = (ULONG_PTR)ppo;
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDULL;
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53ULL;
  h ^= h >> 33;
  return (ULONG)h;
}

static BOOLEAN path_is_kernel_ptr(const void *p)
{
  return (ULONG_PTR)p >= 0xFFFF800000000000ULL;
}

static BOOLEAN path_copy_in(void *dst, const void *src, SIZE_T sz)
{
  if (!src) {
    return FALSE;
  }

  if (path_is_kernel_ptr(src)) {
    memcpy(dst, src, sz);
    return TRUE;
  }

  return NT_SUCCESS(MimeCopyFromUser(dst, src, sz));
}

static ENG_PATH *eng_path_find(PATHOBJ *ppo)
{
  if (!ppo || !g_eng_path_ht || !g_eng_path_cap) {
    return nullptr;
  }

  ULONG mask = g_eng_path_cap - 1u;
  ULONG idx = eng_path_hash(ppo) & mask;
  for (ULONG step = 0; step < g_eng_path_cap; step++) {
    ENG_PATH *ep = g_eng_path_ht[idx];
    if (!ep) {
      return nullptr;
    }

    if (&ep->Path == ppo) {
      return ep;
    }

    idx = (idx + 1u) & mask;
  }

  return nullptr;
}

static BOOLEAN eng_path_grow(ULONG new_cap)
{
  ENG_PATH **next = W32Alloc((SIZE_T)new_cap * sizeof(ENG_PATH *));
  if (!next) {
    return FALSE;
  }

  ULONG mask = new_cap - 1u;
  for (ULONG i = 0; i < g_eng_path_cap; i++) {
    ENG_PATH *ep = g_eng_path_ht[i];
    if (!ep) {
      continue;
    }

    ULONG idx = eng_path_hash(&ep->Path) & mask;
    while (next[idx]) {
      idx = (idx + 1u) & mask;
    }

    next[idx] = ep;
  }

  W32Free(g_eng_path_ht);
  g_eng_path_ht = next;
  g_eng_path_cap = new_cap;
  return TRUE;
}

static BOOLEAN eng_path_register(ENG_PATH *ep)
{
  if (!g_eng_path_cap || (g_eng_path_count + 1u) * 4u >= g_eng_path_cap * 3u) {
    ULONG cap = g_eng_path_cap ? g_eng_path_cap * 2u : 64u;
    if (!eng_path_grow(cap)) {
      return FALSE;
    }
  }

  ULONG mask = g_eng_path_cap - 1u;
  ULONG idx = eng_path_hash(&ep->Path) & mask;
  while (g_eng_path_ht[idx]) {
    idx = (idx + 1u) & mask;
  }

  g_eng_path_ht[idx] = ep;
  g_eng_path_count++;
  return TRUE;
}

static BOOLEAN eng_path_unregister(PATHOBJ *ppo, ENG_PATH **out)
{
  if (!ppo || !g_eng_path_ht || !g_eng_path_cap) {
    return FALSE;
  }

  ULONG mask = g_eng_path_cap - 1u;
  ULONG idx = eng_path_hash(ppo) & mask;
  for (ULONG step = 0; step < g_eng_path_cap; step++) {
    ENG_PATH *ep = g_eng_path_ht[idx];
    if (!ep) {
      return FALSE;
    }

    if (&ep->Path == ppo) {
      *out = ep;
      g_eng_path_count--;

      ULONG hole = idx;
      ULONG cur = (hole + 1u) & mask;
      while (g_eng_path_ht[cur]) {
        ULONG home = eng_path_hash(&g_eng_path_ht[cur]->Path) & mask;
        ULONG dist_cur = (cur - home) & mask;
        ULONG dist_hole = (cur - hole) & mask;
        if (dist_cur >= dist_hole) {
          g_eng_path_ht[hole] = g_eng_path_ht[cur];
          hole = cur;
        }

        cur = (cur + 1u) & mask;
      }

      g_eng_path_ht[hole] = nullptr;
      return TRUE;
    }

    idx = (idx + 1u) & mask;
  }

  return FALSE;
}

PATHOBJ *NTAPI EngCreatePath(void)
{
  ENG_PATH *ep = W32Alloc(sizeof(ENG_PATH));
  if (!ep) {
    return nullptr;
  }

  ep->Data.NewFigure = TRUE;
  UserEnter();
  BOOLEAN ok = eng_path_register(ep);
  UserLeave();
  if (!ok) {
    W32Free(ep);
    return nullptr;
  }

  return &ep->Path;
}

static BOOLEAN eng_delete_path_impl(PATHOBJ *ppo)
{
  if (!ppo) {
    return FALSE;
  }

  UserEnter();
  ENG_PATH *ep = nullptr;
  BOOLEAN found = eng_path_unregister(ppo, &ep);
  if (found && ep) {
    PathFree(&ep->Data);
    W32Free(ep);
  }

  UserLeave();
  return found;
}

VOID NTAPI EngDeletePath(PATHOBJ *ppo)
{
  eng_delete_path_impl(ppo);
}

BOOL NTAPI PATHOBJ_bMoveTo(PATHOBJ *ppo, POINTFIX ptfx)
{
  if (!ppo) {
    return FALSE;
  }

  UserEnter();
  ENG_PATH *ep = eng_path_find(ppo);
  BOOL ok = FALSE;
  if (ep) {
    if (ep->Data.Count &&
        ep->Data.Types[ep->Data.Count - 1] == PT_MOVETO) {
      ep->Data.Points[ep->Data.Count - 1] = (POINT){ptfx.x, ptfx.y};
      ok = TRUE;
    }
    else {
      ok = path_add(&ep->Data, ptfx.x, ptfx.y, PT_MOVETO) ? TRUE : FALSE;
    }

    if (ok) {
      ep->Data.NewFigure = FALSE;
    }
  }

  UserLeave();
  return ok;
}

BOOL NTAPI PATHOBJ_bPolyLineTo(PATHOBJ *ppo, POINTFIX *pptfx, ULONG cptfx)
{
  if (!ppo || (cptfx && !pptfx)) {
    return FALSE;
  }

  if (!cptfx) {
    return TRUE;
  }

  UserEnter();
  ENG_PATH *ep = eng_path_find(ppo);
  BOOL ok = FALSE;
  if (ep) {
    ok = TRUE;
    if (!ep->Data.Count || ep->Data.NewFigure) {
      ok = path_add(&ep->Data, 0, 0, PT_MOVETO) ? TRUE : FALSE;
      ep->Data.NewFigure = FALSE;
    }

    for (ULONG i = 0; i < cptfx && ok; i++) {
      ok = path_add(&ep->Data, pptfx[i].x, pptfx[i].y, PT_LINETO) ? TRUE
                                                                  : FALSE;
    }

    if (ok) {
      ep->Path.cCurves += cptfx;
    }
  }

  UserLeave();
  return ok;
}

BOOL NTAPI PATHOBJ_bPolyBezierTo(PATHOBJ *ppo, POINTFIX *pptfx, ULONG cptfx)
{
  if (!ppo || (cptfx % 3u) != 0 || (cptfx && !pptfx)) {
    return FALSE;
  }

  if (!cptfx) {
    return TRUE;
  }

  UserEnter();
  ENG_PATH *ep = eng_path_find(ppo);
  BOOL ok = FALSE;
  if (ep) {
    ok = TRUE;
    if (!ep->Data.Count || ep->Data.NewFigure) {
      ok = path_add(&ep->Data, 0, 0, PT_MOVETO) ? TRUE : FALSE;
      ep->Data.NewFigure = FALSE;
    }

    for (ULONG i = 0; i < cptfx && ok; i++) {
      ok = path_add(&ep->Data, pptfx[i].x, pptfx[i].y, PT_BEZIERTO) ? TRUE
                                                                    : FALSE;
    }

    if (ok) {
      ep->Path.cCurves += cptfx / 3u;
      ep->Path.fl |= PO_BEZIERS;
    }
  }

  UserLeave();
  return ok;
}

BOOL NTAPI PATHOBJ_bCloseFigure(PATHOBJ *ppo)
{
  if (!ppo) {
    return FALSE;
  }

  UserEnter();
  ENG_PATH *ep = eng_path_find(ppo);
  BOOL ok = ep != nullptr;
  if (ep) {
    if (ep->Data.Count) {
      BYTE *last = &ep->Data.Types[ep->Data.Count - 1];
      if ((*last & ~PT_CLOSEFIGURE) != PT_MOVETO) {
        *last |= PT_CLOSEFIGURE;
        ep->Path.cCurves++;
      }
    }

    ep->Data.NewFigure = TRUE;
  }

  UserLeave();
  return ok;
}

PATHOBJ *EngPathFromRegion(const REGION *r)
{
  if (!r) {
    return nullptr;
  }

  ENG_PATH *ep = W32Alloc(sizeof(ENG_PATH));
  if (!ep) {
    return nullptr;
  }

  BOOLEAN ok = TRUE;
  for (ULONG i = 0; i < r->Count && ok; i++) {
    RECT rc = r->Rects[i];
    ok = path_add(&ep->Data, rc.left << 4, rc.top << 4, PT_MOVETO) &&
         path_add(&ep->Data, rc.right << 4, rc.top << 4, PT_LINETO) &&
         path_add(&ep->Data, rc.right << 4, rc.bottom << 4, PT_LINETO) &&
         path_add(&ep->Data, rc.left << 4, rc.bottom << 4,
                  PT_LINETO | PT_CLOSEFIGURE);
  }

  if (!ok || !eng_path_register(ep)) {
    PathFree(&ep->Data);
    W32Free(ep);
    return nullptr;
  }

  ep->Path.cCurves = r->Count * 4;
  ep->Path.fl = 0;
  ep->EnumPos = 0;
  return &ep->Path;
}

VOID NTAPI PATHOBJ_vGetBounds(PATHOBJ *ppo, PRECTFX prectfx)
{
  if (!prectfx) {
    return;
  }

  *prectfx = (RECTFX){0, 0, 0, 0};
  ENG_PATH *ep = eng_path_find(ppo);
  if (!ep || !ep->Data.Count) {
    return;
  }

  FIX minx = ep->Data.Points[0].x;
  FIX maxx = minx;
  FIX miny = ep->Data.Points[0].y;
  FIX maxy = miny;
  for (ULONG i = 1; i < ep->Data.Count; i++) {
    FIX x = ep->Data.Points[i].x;
    FIX y = ep->Data.Points[i].y;
    if (x < minx) {
      minx = x;
    }
    if (x > maxx) {
      maxx = x;
    }
    if (y < miny) {
      miny = y;
    }
    if (y > maxy) {
      maxy = y;
    }
  }

  prectfx->xLeft = minx;
  prectfx->yTop = miny;
  prectfx->xRight = maxx;
  prectfx->yBottom = maxy;
}

static ROP4 eng_mix_to_pat_rop4(MIX mix)
{
  BYTE r2 = (BYTE)(mix & 0xFFu);
  BYTE rop3;
  switch (r2) {
    case R2_BLACK:
      rop3 = 0x00;
      break;
    case R2_NOTMERGEPEN:
      rop3 = 0x05;
      break;
    case R2_MASKNOTPEN:
      rop3 = 0x0A;
      break;
    case R2_NOTCOPYPEN:
      rop3 = 0x0F;
      break;
    case R2_MASKPENNOT:
      rop3 = 0x50;
      break;
    case R2_NOT:
      rop3 = 0x55;
      break;
    case R2_XORPEN:
      rop3 = 0x5A;
      break;
    case R2_NOTMASKPEN:
      rop3 = 0x5F;
      break;
    case R2_MASKPEN:
      rop3 = 0xA0;
      break;
    case R2_NOTXORPEN:
      rop3 = 0xA5;
      break;
    case R2_NOP:
      rop3 = 0xAA;
      break;
    case R2_MERGENOTPEN:
      rop3 = 0xAF;
      break;
    case R2_COPYPEN:
      rop3 = 0xF0;
      break;
    case R2_MERGEPENNOT:
      rop3 = 0xF5;
      break;
    case R2_MERGEPEN:
      rop3 = 0xFA;
      break;
    case R2_WHITE:
      rop3 = 0xFF;
      break;
    default:
      rop3 = 0xF0;
      break;
  }

  return (ROP4)rop3 | ((ROP4)rop3 << 8);
}

BOOL NTAPI EngFillPath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco, BRUSHOBJ *pbo,
                       POINTL *pptlBrushOrg, MIX mix, FLONG flOptions)
{
  if (!pso || !ppo) {
    return FALSE;
  }

  ENG_PATH *ep = eng_path_find(ppo);
  if (!ep || !ep->Data.Count) {
    return TRUE;
  }

  POLYGONS pg;
  if (!flatten(&ep->Data, &pg)) {
    return FALSE;
  }

  for (ULONG i = 0; i < pg.PointCount; i++) {
    pg.Points[i].x = (pg.Points[i].x + 8) >> 4;
    pg.Points[i].y = (pg.Points[i].y + 8) >> 4;
  }

  REGION rgn;
  RgnInit(&rgn);
  int fill_mode = (flOptions & FP_WINDINGMODE) ? WINDING : ALTERNATE;
  BOOLEAN ok = RgnFromPolygons(&rgn, pg.Points, pg.Counts, pg.PolygonCount,
                               fill_mode);
  poly_free(&pg);
  if (!ok) {
    RgnFree(&rgn);
    return FALSE;
  }

  ROP4 rop4 = eng_mix_to_pat_rop4(mix);
  for (ULONG i = 0; i < rgn.Count; i++) {
    RECTL rcl = {rgn.Rects[i].left, rgn.Rects[i].top,
                 rgn.Rects[i].right, rgn.Rects[i].bottom};
    EngBitBlt(pso, nullptr, nullptr, pco, nullptr, &rcl, nullptr, nullptr,
              pbo, pptlBrushOrg, rop4);
  }

  RgnFree(&rgn);
  return TRUE;
}

BOOL NTAPI EngStrokePath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco,
                         XFORMOBJ *pxo, BRUSHOBJ *pbo, POINTL *pptlBrushOrg,
                         LINEATTRS *plineattrs, MIX mix)
{
  (void)pxo;
  (void)pptlBrushOrg;
  if (!pso || !ppo) {
    return FALSE;
  }

  ENG_PATH *ep = eng_path_find(ppo);
  if (!ep || !ep->Data.Count) {
    return TRUE;
  }

  POLYGONS pg;
  if (!flatten(&ep->Data, &pg)) {
    return FALSE;
  }

  LONG width = 1;
  if (plineattrs && (plineattrs->fl & LA_GEOMETRIC) &&
      plineattrs->elWidth.e > 1.0f) {
    width = (LONG)(plineattrs->elWidth.e + 0.5f);
    if (width > 64) {
      width = 64;
    }
  }

  ULONG base = 0;
  for (ULONG p = 0; p < pg.PolygonCount; p++) {
    ULONG n = pg.Counts[p];
    if (n >= 2) {
      ULONG segs = pg.Closed[p] ? n : (n - 1);
      for (ULONG k = 0; k < segs; k++) {
        POINT a = pg.Points[base + k];
        POINT b = pg.Points[base + ((k + 1) % n)];
        LONG x0 = (a.x + 8) >> 4;
        LONG y0 = (a.y + 8) >> 4;
        LONG x1 = (b.x + 8) >> 4;
        LONG y1 = (b.y + 8) >> 4;
        if (width <= 1) {
          EngLineTo(pso, pco, pbo, x0, y0, x1, y1, nullptr, mix);
        }
        else {
          LONG half = width / 2;
          for (LONG oy = -half; oy <= half; oy++) {
            for (LONG ox = -half; ox <= half; ox++) {
              if (ox * ox + oy * oy <= half * half + half) {
                EngLineTo(pso, pco, pbo, x0 + ox, y0 + oy, x1 + ox, y1 + oy,
                          nullptr, mix);
              }
            }
          }
        }
      }
    }

    base += n;
  }

  poly_free(&pg);
  return TRUE;
}

BOOL NTAPI EngStrokeAndFillPath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco,
                                XFORMOBJ *pxo, BRUSHOBJ *pboStroke,
                                LINEATTRS *plineattrs, BRUSHOBJ *pboFill,
                                POINTL *pptlBrushOrg, MIX mixFill,
                                FLONG flOptions)
{
  if (!EngFillPath(pso, ppo, pco, pboFill, pptlBrushOrg, mixFill, flOptions)) {
    return FALSE;
  }

  return EngStrokePath(pso, ppo, pco, pxo, pboStroke, pptlBrushOrg, plineattrs,
                       mixFill);
}

BOOL NTAPI NtGdiPATHOBJ_vGetBounds(PATHOBJ *ppo, PRECTFX user_rectfx)
{
  if (!user_rectfx) {
    return FALSE;
  }

  RECTFX rfx = {0, 0, 0, 0};
  UserEnter();
  ENG_PATH *ep = eng_path_find(ppo);
  if (ep) {
    PATHOBJ_vGetBounds(&ep->Path, &rfx);
  }

  UserLeave();
  if (!ep) {
    return FALSE;
  }

  return NT_SUCCESS(MimeCopyToUser(user_rectfx, &rfx, sizeof(rfx))) ? TRUE
                                                                    : FALSE;
}

static BOOLEAN pathobj_enum_start_impl(PATHOBJ *ppo)
{
  if (!ppo) {
    return FALSE;
  }

  UserEnter();
  ENG_PATH *ep = eng_path_find(ppo);
  if (ep) {
    ep->EnumPos = 0;
  }

  UserLeave();
  return ep != nullptr;
}

static BOOL pathobj_enum_next(PATHOBJ *ppo, PATHDATA *out_pd)
{
  *out_pd = (PATHDATA){0, 0, nullptr};
  if (!ppo) {
    return FALSE;
  }

  UserEnter();
  ENG_PATH *ep = eng_path_find(ppo);
  BOOL more = FALSE;
  if (ep && ep->EnumPos < ep->Data.Count) {
    ULONG start = ep->EnumPos;
    ULONG end = start + 1;
    while (end < ep->Data.Count &&
           (ep->Data.Types[end] & ~PT_CLOSEFIGURE) != PT_MOVETO) {
      end++;
    }

    out_pd->flags = PD_BEGINSUBPATH | PD_ENDSUBPATH;
    if (ep->Data.Types[end - 1] & PT_CLOSEFIGURE) {
      out_pd->flags |= PD_CLOSEFIGURE;
    }

    for (ULONG i = start; i < end; i++) {
      if ((ep->Data.Types[i] & ~PT_CLOSEFIGURE) == PT_BEZIERTO) {
        out_pd->flags |= PD_BEZIERS;
        break;
      }
    }

    out_pd->count = end - start;
    out_pd->pptfx = (POINTFIX *)(ep->Data.Points + start);
    ep->EnumPos = end;
    more = ep->EnumPos < ep->Data.Count ? TRUE : FALSE;
  }

  UserLeave();
  return more;
}

static BOOL pathobj_enum_clipline_next(PATHOBJ *ppo, ENG_CLIPLINE *cl,
                                       BOOLEAN *emitted)
{
  memset(cl, 0, sizeof(*cl));
  *emitted = FALSE;
  if (!ppo) {
    return FALSE;
  }

  UserEnter();
  ENG_PATH *ep = eng_path_find(ppo);
  BOOL more = FALSE;
  if (ep) {
    while (ep->EnumPos + 1 < ep->Data.Count) {
      ULONG idx = ep->EnumPos++;
      if ((ep->Data.Types[idx + 1] & ~PT_CLOSEFIGURE) == PT_MOVETO) {
        continue;
      }

      POINT a = ep->Data.Points[idx];
      POINT b = ep->Data.Points[idx + 1];
      cl->ptfxA = (POINTFIX){a.x, a.y};
      cl->ptfxB = (POINTFIX){b.x, b.y};
      cl->lStyleState = 0;
      LONG dx = (b.x > a.x ? b.x - a.x : a.x - b.x) >> 4;
      LONG dy = (b.y > a.y ? b.y - a.y : a.y - b.y) >> 4;
      LONG len = dx > dy ? dx : dy;
      if (len > 0) {
        cl->c = 1;
        cl->arun[0].iStart = 0;
        cl->arun[0].iStop = len;
      }

      *emitted = TRUE;
      more = (ep->EnumPos + 1 < ep->Data.Count) ? TRUE : FALSE;
      break;
    }
  }

  UserLeave();
  return more;
}

VOID NTAPI PATHOBJ_vEnumStart(PATHOBJ *ppo)
{
  pathobj_enum_start_impl(ppo);
}

BOOL NTAPI PATHOBJ_bEnum(PATHOBJ *ppo, PATHDATA *ppd)
{
  if (!ppd) {
    return FALSE;
  }

  return pathobj_enum_next(ppo, ppd);
}

VOID NTAPI PATHOBJ_vEnumStartClipLines(PATHOBJ *ppo, CLIPOBJ *pco,
                                       SURFOBJ *pso, LINEATTRS *pla)
{
  (void)pco;
  (void)pso;
  (void)pla;
  pathobj_enum_start_impl(ppo);
}

BOOL NTAPI PATHOBJ_bEnumClipLines(PATHOBJ *ppo, ULONG cb, CLIPLINE *pcl)
{
  if (!pcl || cb < sizeof(CLIPLINE)) {
    return FALSE;
  }

  ENG_CLIPLINE cl;
  BOOLEAN emitted = FALSE;
  BOOL more = pathobj_enum_clipline_next(ppo, &cl, &emitted);
  if (emitted) {
    *pcl = cl;
  }

  return more;
}

BOOL NTAPI NtGdiPATHOBJ_vEnumStart(PATHOBJ *ppo)
{
  return pathobj_enum_start_impl(ppo) ? TRUE : FALSE;
}

BOOL NTAPI NtGdiPATHOBJ_bEnum(PATHOBJ *ppo, PATHDATA *user_pd)
{
  if (!user_pd) {
    return FALSE;
  }

  PATHDATA pd;
  BOOL more = pathobj_enum_next(ppo, &pd);
  if (!NT_SUCCESS(MimeCopyToUser(user_pd, &pd, sizeof(pd)))) {
    return FALSE;
  }

  return more;
}

BOOL NTAPI NtGdiPATHOBJ_vEnumStartClipLines(PATHOBJ *ppo, CLIPOBJ *pco,
                                            SURFOBJ *pso, LINEATTRS *pla)
{
  (void)pco;
  (void)pso;
  (void)pla;
  return pathobj_enum_start_impl(ppo) ? TRUE : FALSE;
}

BOOL NTAPI NtGdiPATHOBJ_bEnumClipLines(PATHOBJ *ppo, ULONG cb, PVOID user_pcl)
{
  if (!user_pcl || cb < sizeof(ENG_CLIPLINE)) {
    return FALSE;
  }

  ENG_CLIPLINE cl;
  BOOLEAN emitted = FALSE;
  BOOL more = pathobj_enum_clipline_next(ppo, &cl, &emitted);
  if (emitted && !NT_SUCCESS(MimeCopyToUser(user_pcl, &cl, sizeof(cl)))) {
    return FALSE;
  }

  return more;
}

BOOL NTAPI NtGdiEngFillPath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco,
                            BRUSHOBJ *pbo, POINTL *pptlBrushOrg, MIX mix,
                            FLONG flOptions)
{
  if (!path_is_kernel_ptr(pso)) {
    return FALSE;
  }

  BRUSHOBJ bo;
  BRUSHOBJ *pb = (pbo && path_copy_in(&bo, pbo, sizeof(bo))) ? &bo : nullptr;
  POINTL org;
  POINTL *porg = (pptlBrushOrg && path_copy_in(&org, pptlBrushOrg, sizeof(org)))
                     ? &org
                     : nullptr;
  CLIPOBJ *pc = (pco && path_is_kernel_ptr(pco)) ? pco : nullptr;
  UserEnter();
  BOOL ok = EngFillPath(pso, ppo, pc, pb, porg, mix, flOptions);
  UserLeave();
  return ok;
}

BOOL NTAPI NtGdiEngStrokePath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco,
                              XFORMOBJ *pxo, BRUSHOBJ *pbo,
                              POINTL *pptlBrushOrg, LINEATTRS *plineattrs,
                              MIX mix)
{
  if (!path_is_kernel_ptr(pso)) {
    return FALSE;
  }

  BRUSHOBJ bo;
  BRUSHOBJ *pb = (pbo && path_copy_in(&bo, pbo, sizeof(bo))) ? &bo : nullptr;
  POINTL org;
  POINTL *porg = (pptlBrushOrg && path_copy_in(&org, pptlBrushOrg, sizeof(org)))
                     ? &org
                     : nullptr;
  LINEATTRS la;
  LINEATTRS *pla = (plineattrs && path_copy_in(&la, plineattrs, sizeof(la)))
                       ? &la
                       : nullptr;
  CLIPOBJ *pc = (pco && path_is_kernel_ptr(pco)) ? pco : nullptr;
  XFORMOBJ *px = (pxo && path_is_kernel_ptr(pxo)) ? pxo : nullptr;
  UserEnter();
  BOOL ok = EngStrokePath(pso, ppo, pc, px, pb, porg, pla, mix);
  UserLeave();
  return ok;
}

BOOL NTAPI NtGdiEngStrokeAndFillPath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco,
                                     XFORMOBJ *pxo, BRUSHOBJ *pboStroke,
                                     LINEATTRS *plineattrs, BRUSHOBJ *pboFill,
                                     POINTL *pptlBrushOrg, MIX mixFill,
                                     FLONG flOptions)
{
  if (!path_is_kernel_ptr(pso)) {
    return FALSE;
  }

  BRUSHOBJ bo_s, bo_f;
  BRUSHOBJ *pbs = (pboStroke && path_copy_in(&bo_s, pboStroke, sizeof(bo_s)))
                      ? &bo_s
                      : nullptr;
  BRUSHOBJ *pbf = (pboFill && path_copy_in(&bo_f, pboFill, sizeof(bo_f)))
                      ? &bo_f
                      : nullptr;
  POINTL org;
  POINTL *porg = (pptlBrushOrg && path_copy_in(&org, pptlBrushOrg, sizeof(org)))
                     ? &org
                     : nullptr;
  LINEATTRS la;
  LINEATTRS *pla = (plineattrs && path_copy_in(&la, plineattrs, sizeof(la)))
                       ? &la
                       : nullptr;
  CLIPOBJ *pc = (pco && path_is_kernel_ptr(pco)) ? pco : nullptr;
  XFORMOBJ *px = (pxo && path_is_kernel_ptr(pxo)) ? pxo : nullptr;
  UserEnter();
  BOOL ok = EngStrokeAndFillPath(pso, ppo, pc, px, pbs, pla, pbf, porg,
                                 mixFill, flOptions);
  UserLeave();
  return ok;
}

BOOL NTAPI NtGdiEngDeletePath(PATHOBJ *ppo)
{
  return eng_delete_path_impl(ppo) ? TRUE : FALSE;
}
