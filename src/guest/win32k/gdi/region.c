/*
 * regions as y-x banded rectangle lists.
 *
 * rectangles are sorted by top, then by left. rectangles of one band share top and bottom and never touch
 * horizontally, and adjacent bands never have identical spans, so every region has one canonical form and equality
 * is a plain comparison.
 */
#include "../win32k.h"

void RectUnion(RECT *out, const RECT *a, const RECT *b)
{
    if (RectEmpty(a)) {
        *out = *b;
        return;
    }
    if (RectEmpty(b)) {
        *out = *a;
        return;
    }
    RECT r = {W32Min(a->left, b->left), W32Min(a->top, b->top), W32Max(a->right, b->right), W32Max(a->bottom, b->bottom)};
    *out = r;
}

void RgnInit(REGION *r)
{
    r->Count = 0;
    r->Capacity = 0;
    r->Rects = nullptr;
    r->Extents = (RECT){0, 0, 0, 0};
}

void RgnFree(REGION *r)
{
    W32Free(r->Rects);
    RgnInit(r);
}

void RgnClear(REGION *r)
{
    r->Count = 0;
    r->Extents = (RECT){0, 0, 0, 0};
}

static BOOLEAN reserve(REGION *r, ULONG count)
{
    if (count <= r->Capacity)
        return TRUE;
    ULONG capacity = r->Capacity ? r->Capacity : 8;
    while (capacity < count)
        capacity *= 2;
    RECT *rects = W32Alloc(capacity * sizeof(RECT));
    if (!rects)
        return FALSE;
    if (r->Count)
        memcpy(rects, r->Rects, r->Count * sizeof(RECT));
    W32Free(r->Rects);
    r->Rects = rects;
    r->Capacity = capacity;
    return TRUE;
}

static void update_extents(REGION *r)
{
    if (!r->Count) {
        r->Extents = (RECT){0, 0, 0, 0};
        return;
    }
    RECT e = r->Rects[0];
    e.bottom = r->Rects[r->Count - 1].bottom;
    for (ULONG i = 0; i < r->Count; i++) {
        e.left = W32Min(e.left, r->Rects[i].left);
        e.right = W32Max(e.right, r->Rects[i].right);
    }
    r->Extents = e;
}

BOOLEAN RgnSetRect(REGION *r, const RECT *rect)
{
    if (RectEmpty(rect)) {
        RgnClear(r);
        return TRUE;
    }
    if (!reserve(r, 1))
        return FALSE;
    r->Rects[0] = *rect;
    r->Count = 1;
    r->Extents = *rect;
    return TRUE;
}

BOOLEAN RgnCopy(REGION *dst, const REGION *src)
{
    if (dst == src)
        return TRUE;
    if (!reserve(dst, src->Count))
        return FALSE;
    if (src->Count)
        memcpy(dst->Rects, src->Rects, src->Count * sizeof(RECT));
    dst->Count = src->Count;
    dst->Extents = src->Extents;
    return TRUE;
}

BOOLEAN RgnIsEmpty(const REGION *r)
{
    return r->Count == 0;
}

int RgnComplexity(const REGION *r)
{
    return r->Count == 0 ? NULLREGION : r->Count == 1 ? SIMPLEREGION : COMPLEXREGION;
}

void RgnOffset(REGION *r, LONG dx, LONG dy)
{
    for (ULONG i = 0; i < r->Count; i++)
        RectOffset(&r->Rects[i], dx, dy);
    if (r->Count)
        RectOffset(&r->Extents, dx, dy);
}

BOOLEAN RgnPtIn(const REGION *r, LONG x, LONG y)
{
    if (!RectContains(&r->Extents, x, y))
        return FALSE;
    for (ULONG i = 0; i < r->Count; i++) {
        if (r->Rects[i].top > y)
            break;
        if (RectContains(&r->Rects[i], x, y))
            return TRUE;
    }
    return FALSE;
}

BOOLEAN RgnRectIn(const REGION *r, const RECT *rect)
{
    RECT tmp;
    if (!RectIntersect(&tmp, &r->Extents, rect))
        return FALSE;
    for (ULONG i = 0; i < r->Count; i++) {
        if (r->Rects[i].top >= rect->bottom)
            break;
        if (RectIntersect(&tmp, &r->Rects[i], rect))
            return TRUE;
    }
    return FALSE;
}

BOOLEAN RgnEqual(const REGION *a, const REGION *b)
{
    if (a->Count != b->Count)
        return FALSE;
    return a->Count == 0 || !memcmp(a->Rects, b->Rects, a->Count * sizeof(RECT));
}

/* ------------------------------------------------------------------ combination */

/*
 * x spans of a region within the band [y0, y1), returns the span count. bands come in ascending order, so
 * rectangles ending above this band can never be in a later one: *first skips them for good, which keeps a
 * combination linear in the rectangles instead of quadratic.
 */
static ULONG band_spans(const REGION *r, ULONG *first, LONG y0, LONG y1, LONG *spans, ULONG max_pairs)
{
    ULONG n = 0;
    while (*first < r->Count && r->Rects[*first].bottom <= y0)
        (*first)++;
    for (ULONG i = *first; i < r->Count; i++) {
        const RECT *rc = &r->Rects[i];
        if (rc->top >= y1)
            break;
        if (rc->top <= y0 && rc->bottom >= y1 && n < max_pairs) {
            spans[2 * n] = rc->left;
            spans[2 * n + 1] = rc->right;
            n++;
        }
    }
    return n;
}

static BOOLEAN op_result(int mode, BOOLEAN in_a, BOOLEAN in_b)
{
    switch (mode) {
    case RGN_AND:
        return in_a && in_b;
    case RGN_OR:
        return in_a || in_b;
    case RGN_XOR:
        return in_a != in_b;
    case RGN_DIFF:
        return in_a && !in_b;
    default:
        return in_a;
    }
}

/* returns the number of output spans. */
static ULONG combine_spans(const LONG *a, ULONG na, const LONG *b, ULONG nb, int mode, LONG *out)
{
    ULONG ia = 0, ib = 0, n = 0;
    BOOLEAN in_a = FALSE, in_b = FALSE, inside = FALSE;
    LONG start = 0;
    /* walk every span edge in increasing x. */
    while (ia < 2 * na || ib < 2 * nb) {
        LONG xa = ia < 2 * na ? a[ia] : 0x7FFFFFFF;
        LONG xb = ib < 2 * nb ? b[ib] : 0x7FFFFFFF;
        LONG x = xa < xb ? xa : xb;
        if (xa == x) {
            in_a = !(ia & 1);
            ia++;
        }
        if (xb == x) {
            in_b = !(ib & 1);
            ib++;
        }
        BOOLEAN now = op_result(mode, in_a, in_b);
        if (now && !inside) {
            start = x;
        } else if (!now && inside && x > start) {
            if (n && out[2 * n - 1] == start)
                out[2 * n - 1] = x; /* touching spans merge. */
            else {
                out[2 * n] = start;
                out[2 * n + 1] = x;
                n++;
            }
        }
        inside = now;
    }
    return n;
}

static void sift_down(LONG *v, ULONG root, ULONG n)
{
    for (;;) {
        ULONG child = 2 * root + 1;
        if (child >= n)
            return;
        if (child + 1 < n && v[child + 1] > v[child])
            child++;
        if (v[root] >= v[child])
            return;
        LONG t = v[root];
        v[root] = v[child];
        v[child] = t;
        root = child;
    }
}

/* heap sort: in place, n log n for any input, and the edges of a region can be many thousands. */
static void sort_longs(LONG *v, ULONG n)
{
    for (ULONG i = n / 2; i-- > 0;)
        sift_down(v, i, n);
    for (ULONG end = n; end-- > 1;) {
        LONG t = v[0];
        v[0] = v[end];
        v[end] = t;
        sift_down(v, 0, end);
    }
}

BOOLEAN RgnCombine(REGION *dst, const REGION *a, const REGION *b, int mode)
{
    if (mode == RGN_COPY)
        return RgnCopy(dst, a);
    if (mode == RGN_AND && (!a->Count || !b->Count)) {
        RgnClear(dst);
        return TRUE;
    }
    if ((mode == RGN_DIFF || mode == RGN_OR || mode == RGN_XOR) && !b->Count)
        return RgnCopy(dst, a);
    if ((mode == RGN_OR || mode == RGN_XOR) && !a->Count)
        return RgnCopy(dst, b);
    if (mode == RGN_DIFF && !a->Count) {
        RgnClear(dst);
        return TRUE;
    }
    RECT tmp;
    if ((mode == RGN_AND || mode == RGN_DIFF) && !RectIntersect(&tmp, &a->Extents, &b->Extents)) {
        if (mode == RGN_AND) {
            RgnClear(dst);
            return TRUE;
        }
        return RgnCopy(dst, a);
    }
    if (mode == RGN_AND && a->Count == 1 && b->Count == 1)
        return RgnSetRect(dst, &tmp);

    ULONG edges = 2 * (a->Count + b->Count);
    ULONG max_spans = a->Count + b->Count + 1;
    LONG *ys = W32Alloc(edges * sizeof(LONG) + 6 * max_spans * sizeof(LONG));
    if (!ys)
        return FALSE;
    LONG *sa = ys + edges;
    LONG *sb = sa + 2 * max_spans;
    LONG *so = sb + 2 * max_spans;
    ULONG ny = 0;
    for (ULONG i = 0; i < a->Count; i++) {
        ys[ny++] = a->Rects[i].top;
        ys[ny++] = a->Rects[i].bottom;
    }
    for (ULONG i = 0; i < b->Count; i++) {
        ys[ny++] = b->Rects[i].top;
        ys[ny++] = b->Rects[i].bottom;
    }
    sort_longs(ys, ny);
    ULONG unique = 0;
    for (ULONG i = 0; i < ny; i++)
        if (!unique || ys[unique - 1] != ys[i])
            ys[unique++] = ys[i];

    REGION out;
    RgnInit(&out);
    BOOLEAN ok = TRUE;
    ULONG prev_band_start = 0, prev_band_count = 0;
    ULONG first_a = 0, first_b = 0;
    for (ULONG i = 0; i + 1 < unique && ok; i++) {
        LONG y0 = ys[i], y1 = ys[i + 1];
        ULONG na = band_spans(a, &first_a, y0, y1, sa, max_spans);
        ULONG nb = band_spans(b, &first_b, y0, y1, sb, max_spans);
        ULONG no = combine_spans(sa, na, sb, nb, mode, so);
        if (!no)
            continue;
        /* coalesce with the previous band when it ends here with the same spans. */
        if (prev_band_count == no && out.Rects[prev_band_start].bottom == y0) {
            BOOLEAN same = TRUE;
            for (ULONG k = 0; k < no && same; k++)
                same = out.Rects[prev_band_start + k].left == so[2 * k] &&
                       out.Rects[prev_band_start + k].right == so[2 * k + 1];
            if (same) {
                for (ULONG k = 0; k < no; k++)
                    out.Rects[prev_band_start + k].bottom = y1;
                continue;
            }
        }
        if (!reserve(&out, out.Count + no)) {
            ok = FALSE;
            break;
        }
        prev_band_start = out.Count;
        prev_band_count = no;
        for (ULONG k = 0; k < no; k++)
            out.Rects[out.Count++] = (RECT){so[2 * k], y0, so[2 * k + 1], y1};
    }
    W32Free(ys);
    if (!ok) {
        RgnFree(&out);
        return FALSE;
    }
    update_extents(&out);
    RgnFree(dst);
    *dst = out;
    return TRUE;
}

BOOLEAN RgnCombineRect(REGION *dst, const REGION *a, const RECT *rect, int mode)
{
    REGION r;
    RgnInit(&r);
    RECT one = *rect;
    if (RectEmpty(&one)) {
        RgnClear(&r);
    } else {
        r.Rects = &one;
        r.Count = 1;
        r.Capacity = 1;
        r.Extents = one;
    }
    /* the temporary region borrows the stack rectangle, never free it. */
    REGION tmp;
    RgnInit(&tmp);
    BOOLEAN ok = RgnCombine(&tmp, a, &r, mode);
    if (ok) {
        RgnFree(dst);
        *dst = tmp;
    } else {
        RgnFree(&tmp);
    }
    return ok;
}

BOOLEAN RgnFromRects(REGION *r, const RECT *rects, ULONG count)
{
    RgnClear(r);
    for (ULONG i = 0; i < count; i++)
        if (!RgnCombineRect(r, r, &rects[i], RGN_OR))
            return FALSE;
    return TRUE;
}

/* adds the rows from top to bottom between left and right to the end of the bands, which grow downward. */
static void append_rows(REGION *r, LONG left, LONG top, LONG right, LONG bottom)
{
    if (right <= left || bottom <= top)
        return;
    if (r->Count) {
        RECT *last = &r->Rects[r->Count - 1];
        if (last->bottom == top && last->left == left && last->right == right) {
            last->bottom = bottom;
            return;
        }
    }
    r->Rects[r->Count++] = (RECT){left, top, right, bottom};
}

/* the corners of a round rectangle take one band for each scanline, and a million of them is as far as one goes. */
#define ROUND_RECT_MAX_CORNER 0x100000

/*
 * a rectangle with elliptic corners of diameters ew and eh, which CreateEllipticRgn makes with the whole rectangle.
 * like windows, the region leaves out the last column and row of the rectangle, the diameters shrink to fit it, and the
 * corners follow the midpoint ellipse of Alois Zingl.
 */
BOOLEAN RgnRoundRect(REGION *r, LONG left, LONG top, LONG right, LONG bottom, LONG ew, LONG eh)
{
    if (right < left) {
        LONG t = left;
        left = right;
        right = t;
    }
    if (bottom < top) {
        LONG t = top;
        top = bottom;
        bottom = t;
    }
    right--;
    bottom--;
    RgnClear(r);
    if (right <= left || bottom <= top)
        return TRUE;
    ew = ew < 0 ? -ew : ew;
    eh = eh < 0 ? -eh : eh;
    if (ew > right - left)
        ew = right - left;
    if (eh > bottom - top)
        eh = bottom - top;
    if (ew < 2 || eh < 2) {
        RECT rc = {left, top, right, bottom};
        return RgnSetRect(r, &rc);
    }
    if (eh > 2 * ROUND_RECT_MAX_CORNER)
        return FALSE;
    LONG *sides = W32Alloc((SIZE_T)eh * 2 * sizeof(LONG));
    if (!sides)
        return FALSE;
    LONG64 a = ew - 1, b = eh - 1;
    LONG64 asq = 8 * a * a, bsq = 8 * b * b;
    LONG64 dx = 4 * b * b * (1 - a), dy = 4 * a * a * (1 + (b % 2));
    LONG64 err = dx + dy + a * a * (b % 2);
    LONG x = 0, y = eh / 2;
    sides[2 * y] = left;
    sides[2 * y + 1] = right;
    while (x <= ew / 2) {
        LONG64 e2 = 2 * err;
        if (e2 >= dx) {
            x++;
            err += dx += bsq;
        }
        if (e2 <= dy) {
            y++;
            err += dy += asq;
            if (y < eh) {
                sides[2 * y] = left + x;
                sides[2 * y + 1] = right - x;
            }
        }
    }
    for (LONG i = 0; i < eh / 2; i++) {
        sides[2 * i] = sides[2 * (b - i)];
        sides[2 * i + 1] = sides[2 * (b - i) + 1];
    }
    BOOLEAN ok = reserve(r, (ULONG)eh);
    if (ok) {
        for (LONG i = 0; i < eh / 2; i++)
            append_rows(r, sides[2 * i], top + i, sides[2 * i + 1], top + i + 1);
        /* the middle row reaches up to the top corners, over the straight sides. */
        append_rows(r, sides[2 * (eh / 2)], top + eh / 2, sides[2 * (eh / 2) + 1], bottom - eh + eh / 2 + 1);
        for (LONG i = eh / 2 + 1; i < eh; i++)
            append_rows(r, sides[2 * i], bottom - eh + i, sides[2 * i + 1], bottom - eh + i + 1);
        update_extents(r);
    }
    W32Free(sides);
    return ok;
}

#define CD_RIGHTDOWN 0u
#define CD_LEFTDOWN 1u
#define CD_RIGHTUP 2u
#define CD_LEFTUP 3u
#define CD_ANY 4u

extern PATHOBJ *EngPathFromRegion(const REGION *r);

typedef struct _WNDOBJ {
  CLIPOBJ coClient;
  PVOID pvConsumer;
  RECTL rclClient;
  SURFOBJ *psoOwner;
} WNDOBJ, *PWNDOBJ;

MIME_STATIC_ASSERT(offsetof(WNDOBJ, pvConsumer) == 0x18, "WNDOBJ pvConsumer");
MIME_STATIC_ASSERT(sizeof(WNDOBJ) == 0x38, "WNDOBJ size");

typedef VOID(NTAPI *WNDOBJCHANGEPROC)(WNDOBJ *pwo, FLONG fl);

typedef struct ENG_WND {
  WNDOBJ Wnd;
  HWND Hwnd;
  WNDOBJCHANGEPROC Callback;
  FLONG Flags;
  int PixelFormat;
  REGION Region;
  ULONG EnumIndex;
  ULONG EnumDirection;
  ULONG EnumMax;
} ENG_WND;

static ENG_CLIP **g_eng_clip_ht;
static ULONG g_eng_clip_count;
static ULONG g_eng_clip_cap;
static ENG_WND **g_eng_wnd_ht;
static ULONG g_eng_wnd_count;
static ULONG g_eng_wnd_cap;
static volatile LONG g_eng_clip_uniq = 1;

static ULONG rgn_hash_ptr(const void *p)
{
  ULONG_PTR h = (ULONG_PTR)p;
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDULL;
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53ULL;
  h ^= h >> 33;
  return (ULONG)h;
}

static void cdd_sync_bounds(CDD_REGION *rgn)
{
  if (rgn->Region.Count) {
    rgn->Bounds = rgn->Region.Extents;
  }
  else {
    rgn->Bounds = (RECT){0, 0, 0, 0};
  }
}

static RECT normalize_rect(LONG l, LONG t, LONG r, LONG b)
{
  if (l > r) {
    LONG tmp = l;
    l = r;
    r = tmp;
  }

  if (t > b) {
    LONG tmp = t;
    t = b;
    b = tmp;
  }

  return (RECT){l, t, r, b};
}

CDD_REGION *NTAPI CddEngCreateRectRgn(LONG l, LONG t, LONG r, LONG b)
{
  CDD_REGION *rgn = W32Alloc(sizeof(CDD_REGION));
  if (!rgn) {
    return nullptr;
  }

  RgnInit(&rgn->Region);
  RECT rc = normalize_rect(l, t, r, b);
  if (!RectEmpty(&rc) && !RgnSetRect(&rgn->Region, &rc)) {
    RgnFree(&rgn->Region);
    W32Free(rgn);
    return nullptr;
  }

  cdd_sync_bounds(rgn);
  return rgn;
}

VOID NTAPI CddEngDeleteRgn(CDD_REGION *rgn)
{
  if (!rgn) {
    return;
  }

  RgnFree(&rgn->Region);
  W32Free(rgn);
}

INT NTAPI CddEngCombineRgn(CDD_REGION **dst, CDD_REGION *src1,
                           CDD_REGION *src2, int mode)
{
  if (!dst || !*dst || !src1 || mode < RGN_AND || mode > RGN_COPY) {
    return ERROR;
  }

  if (mode != RGN_COPY && !src2) {
    return ERROR;
  }

  CDD_REGION *out = *dst;
  BOOLEAN ok;
  if (mode == RGN_COPY) {
    ok = RgnCopy(&out->Region, &src1->Region);
  }
  else {
    ok = RgnCombine(&out->Region, &src1->Region, &src2->Region, mode);
  }

  if (!ok) {
    return ERROR;
  }

  cdd_sync_bounds(out);
  return RgnComplexity(&out->Region);
}

INT NTAPI CddEngCopyRgn(CDD_REGION **dst, CDD_REGION *src)
{
  return CddEngCombineRgn(dst, src, nullptr, RGN_COPY);
}

BOOL NTAPI CddEngEqualRgn(CDD_REGION *r1, CDD_REGION *r2)
{
  if (!r1 || !r2) {
    return FALSE;
  }

  return RgnEqual(&r1->Region, &r2->Region) ? TRUE : FALSE;
}

INT NTAPI CddEngGetRgnBox(CDD_REGION *rgn, RECT *out)
{
  if (!rgn || !out) {
    return ERROR;
  }

  int complexity = RgnComplexity(&rgn->Region);
  if (complexity == NULLREGION) {
    *out = (RECT){0, 0, 0, 0};
  }
  else {
    *out = rgn->Region.Extents;
  }

  return complexity;
}

ULONG NTAPI CddEngGetRgnData(CDD_REGION *rgn, ULONG count, RGNDATA *data)
{
  if (!rgn) {
    return 0;
  }

  ULONG bytes = rgn->Region.Count * (ULONG)sizeof(RECT);
  ULONG needed = (ULONG)sizeof(RGNDATAHEADER) + bytes;
  if (!data) {
    return needed;
  }

  if (count < needed) {
    return 0;
  }

  data->rdh.dwSize = sizeof(RGNDATAHEADER);
  data->rdh.iType = RDH_RECTANGLES;
  data->rdh.nCount = rgn->Region.Count;
  data->rdh.nRgnSize = bytes;
  data->rdh.rcBound = rgn->Region.Extents;
  if (bytes) {
    memcpy(data->Buffer, rgn->Region.Rects, bytes);
  }

  return needed;
}

INT NTAPI CddEngOffsetRgn(CDD_REGION *rgn, LONG dx, LONG dy)
{
  if (!rgn) {
    return ERROR;
  }

  RgnOffset(&rgn->Region, dx, dy);
  cdd_sync_bounds(rgn);
  return RgnComplexity(&rgn->Region);
}

BOOL NTAPI CddEngRectInRgn(CDD_REGION *rgn, const RECT *rect)
{
  if (!rgn || !rect) {
    return FALSE;
  }

  return RgnRectIn(&rgn->Region, rect) ? TRUE : FALSE;
}

BOOL NTAPI CddEngSetRectRgn(CDD_REGION *rgn, LONG l, LONG t, LONG r, LONG b)
{
  if (!rgn) {
    return FALSE;
  }

  RECT rc = normalize_rect(l, t, r, b);
  if (!RgnSetRect(&rgn->Region, &rc)) {
    return FALSE;
  }

  cdd_sync_bounds(rgn);
  return TRUE;
}

static ENG_CLIP *eng_clip_find(CLIPOBJ *pco)
{
  if (!pco || !g_eng_clip_ht || !g_eng_clip_cap) {
    return nullptr;
  }

  ULONG mask = g_eng_clip_cap - 1u;
  ULONG idx = rgn_hash_ptr(pco) & mask;
  for (ULONG step = 0; step < g_eng_clip_cap; step++) {
    ENG_CLIP *ec = g_eng_clip_ht[idx];
    if (!ec) {
      return nullptr;
    }

    if (&ec->Clip == pco) {
      return ec;
    }

    idx = (idx + 1u) & mask;
  }

  return nullptr;
}

static BOOLEAN eng_clip_grow(ULONG new_cap)
{
  ENG_CLIP **next = W32Alloc((SIZE_T)new_cap * sizeof(ENG_CLIP *));
  if (!next) {
    return FALSE;
  }

  ULONG mask = new_cap - 1u;
  for (ULONG i = 0; i < g_eng_clip_cap; i++) {
    ENG_CLIP *ec = g_eng_clip_ht[i];
    if (!ec) {
      continue;
    }

    ULONG idx = rgn_hash_ptr(&ec->Clip) & mask;
    while (next[idx]) {
      idx = (idx + 1u) & mask;
    }

    next[idx] = ec;
  }

  W32Free(g_eng_clip_ht);
  g_eng_clip_ht = next;
  g_eng_clip_cap = new_cap;
  return TRUE;
}

static BOOLEAN eng_clip_register(ENG_CLIP *ec)
{
  if (!g_eng_clip_cap || (g_eng_clip_count + 1u) * 4u >= g_eng_clip_cap * 3u) {
    ULONG cap = g_eng_clip_cap ? g_eng_clip_cap * 2u : 64u;
    if (!eng_clip_grow(cap)) {
      return FALSE;
    }
  }

  ULONG mask = g_eng_clip_cap - 1u;
  ULONG idx = rgn_hash_ptr(&ec->Clip) & mask;
  while (g_eng_clip_ht[idx]) {
    idx = (idx + 1u) & mask;
  }

  g_eng_clip_ht[idx] = ec;
  g_eng_clip_count++;
  return TRUE;
}

static BOOLEAN eng_clip_unregister(CLIPOBJ *pco, ENG_CLIP **out)
{
  if (!pco || !g_eng_clip_ht || !g_eng_clip_cap) {
    return FALSE;
  }

  ULONG mask = g_eng_clip_cap - 1u;
  ULONG idx = rgn_hash_ptr(pco) & mask;
  for (ULONG step = 0; step < g_eng_clip_cap; step++) {
    ENG_CLIP *ec = g_eng_clip_ht[idx];
    if (!ec) {
      return FALSE;
    }

    if (&ec->Clip == pco) {
      *out = ec;
      g_eng_clip_count--;

      ULONG hole = idx;
      ULONG cur = (hole + 1u) & mask;
      while (g_eng_clip_ht[cur]) {
        ULONG home = rgn_hash_ptr(&g_eng_clip_ht[cur]->Clip) & mask;
        ULONG dist_cur = (cur - home) & mask;
        ULONG dist_hole = (cur - hole) & mask;
        if (dist_cur >= dist_hole) {
          g_eng_clip_ht[hole] = g_eng_clip_ht[cur];
          hole = cur;
        }

        cur = (cur + 1u) & mask;
      }

      g_eng_clip_ht[hole] = nullptr;
      return TRUE;
    }

    idx = (idx + 1u) & mask;
  }

  return FALSE;
}

static ENG_WND *eng_wnd_find(WNDOBJ *pwo)
{
  if (!pwo || !g_eng_wnd_ht || !g_eng_wnd_cap) {
    return nullptr;
  }

  ULONG mask = g_eng_wnd_cap - 1u;
  ULONG idx = rgn_hash_ptr(pwo) & mask;
  for (ULONG step = 0; step < g_eng_wnd_cap; step++) {
    ENG_WND *ew = g_eng_wnd_ht[idx];
    if (!ew) {
      return nullptr;
    }

    if (&ew->Wnd == pwo) {
      return ew;
    }

    idx = (idx + 1u) & mask;
  }

  return nullptr;
}

static BOOLEAN eng_wnd_grow(ULONG new_cap)
{
  ENG_WND **next = W32Alloc((SIZE_T)new_cap * sizeof(ENG_WND *));
  if (!next) {
    return FALSE;
  }

  ULONG mask = new_cap - 1u;
  for (ULONG i = 0; i < g_eng_wnd_cap; i++) {
    ENG_WND *ew = g_eng_wnd_ht[i];
    if (!ew) {
      continue;
    }

    ULONG idx = rgn_hash_ptr(&ew->Wnd) & mask;
    while (next[idx]) {
      idx = (idx + 1u) & mask;
    }

    next[idx] = ew;
  }

  W32Free(g_eng_wnd_ht);
  g_eng_wnd_ht = next;
  g_eng_wnd_cap = new_cap;
  return TRUE;
}

static BOOLEAN eng_wnd_register(ENG_WND *ew)
{
  if (!g_eng_wnd_cap || (g_eng_wnd_count + 1u) * 4u >= g_eng_wnd_cap * 3u) {
    ULONG cap = g_eng_wnd_cap ? g_eng_wnd_cap * 2u : 64u;
    if (!eng_wnd_grow(cap)) {
      return FALSE;
    }
  }

  ULONG mask = g_eng_wnd_cap - 1u;
  ULONG idx = rgn_hash_ptr(&ew->Wnd) & mask;
  while (g_eng_wnd_ht[idx]) {
    idx = (idx + 1u) & mask;
  }

  g_eng_wnd_ht[idx] = ew;
  g_eng_wnd_count++;
  return TRUE;
}

static BOOLEAN eng_wnd_unregister(WNDOBJ *pwo, ENG_WND **out)
{
  if (!pwo || !g_eng_wnd_ht || !g_eng_wnd_cap) {
    return FALSE;
  }

  ULONG mask = g_eng_wnd_cap - 1u;
  ULONG idx = rgn_hash_ptr(pwo) & mask;
  for (ULONG step = 0; step < g_eng_wnd_cap; step++) {
    ENG_WND *ew = g_eng_wnd_ht[idx];
    if (!ew) {
      return FALSE;
    }

    if (&ew->Wnd == pwo) {
      *out = ew;
      g_eng_wnd_count--;

      ULONG hole = idx;
      ULONG cur = (hole + 1u) & mask;
      while (g_eng_wnd_ht[cur]) {
        ULONG home = rgn_hash_ptr(&g_eng_wnd_ht[cur]->Wnd) & mask;
        ULONG dist_cur = (cur - home) & mask;
        ULONG dist_hole = (cur - hole) & mask;
        if (dist_cur >= dist_hole) {
          g_eng_wnd_ht[hole] = g_eng_wnd_ht[cur];
          hole = cur;
        }

        cur = (cur + 1u) & mask;
      }

      g_eng_wnd_ht[hole] = nullptr;
      return TRUE;
    }

    idx = (idx + 1u) & mask;
  }

  return FALSE;
}

static RECT eng_clip_rect_at(const REGION *r, ULONG idx, ULONG dir)
{
  ULONG n = r->Count;
  if (dir == CD_LEFTUP) {
    return r->Rects[n - 1 - idx];
  }

  if (dir == CD_LEFTDOWN) {
    ULONG pos = 0;
    while (pos < n) {
      LONG top = r->Rects[pos].top;
      ULONG end = pos + 1;
      while (end < n && r->Rects[end].top == top) {
        end++;
      }

      if (idx < end) {
        return r->Rects[end - 1 - (idx - pos)];
      }

      pos = end;
    }
  }

  if (dir == CD_RIGHTUP) {
    ULONG rem = idx;
    ULONG end = n;
    while (end > 0) {
      LONG top = r->Rects[end - 1].top;
      ULONG start = end - 1;
      while (start > 0 && r->Rects[start - 1].top == top) {
        start--;
      }

      ULONG len = end - start;
      if (rem < len) {
        return r->Rects[start + rem];
      }

      rem -= len;
      end = start;
    }
  }

  return r->Rects[idx];
}

static BOOLEAN rectl_empty(const RECTL *r)
{
  return r->left >= r->right || r->top >= r->bottom;
}

static RECTL rect_to_rectl(RECT r)
{
  return (RECTL){r.left, r.top, r.right, r.bottom};
}

static RECT rectl_to_rect(RECTL r)
{
  return (RECT){r.left, r.top, r.right, r.bottom};
}

static void eng_wnd_sync_clip(ENG_WND *ew, WND *w)
{
  WndComputeVisRgn(w, TRUE, 0, &ew->Region);
  ew->Wnd.rclClient = rect_to_rectl(w->ClientRect);
  ew->Wnd.coClient.iUniq =
      (ULONG)__atomic_add_fetch(&g_eng_clip_uniq, 1, __ATOMIC_RELAXED);
  ew->Wnd.coClient.rclBounds = rect_to_rectl(ew->Region.Extents);
  ew->Wnd.coClient.iMode = TC_RECTANGLES;
  if (ew->Region.Count == 0) {
    ew->Wnd.coClient.iDComplexity = DC_RECT;
    ew->Wnd.coClient.iFComplexity = FC_RECT;
  }
  else if (ew->Region.Count == 1) {
    RECT r = ew->Region.Rects[0];
    BOOLEAN full = r.left == w->ClientRect.left &&
                   r.top == w->ClientRect.top &&
                   r.right == w->ClientRect.right &&
                   r.bottom == w->ClientRect.bottom;
    ew->Wnd.coClient.iDComplexity = full ? DC_TRIVIAL : DC_RECT;
    ew->Wnd.coClient.iFComplexity = FC_RECT;
  }
  else {
    ew->Wnd.coClient.iDComplexity = DC_COMPLEX;
    ew->Wnd.coClient.iFComplexity =
        ew->Region.Count <= 4 ? FC_RECT4 : FC_COMPLEX;
  }
}

static ULONG enum_region_start(const REGION *r, const RECTL *bounds,
                               ULONG iDirection, ULONG cLimit,
                               ULONG *enum_index, ULONG *enum_dir,
                               ULONG *enum_max)
{
  *enum_index = 0;
  *enum_dir = iDirection;
  ULONG total = r->Count;
  if (!total && !rectl_empty(bounds)) {
    total = 1;
  }

  *enum_max = total;
  if (cLimit && total > cLimit) {
    return 0xFFFFFFFFu;
  }

  return total;
}

static BOOL enum_region_next(const REGION *r, const RECTL *bounds,
                             ULONG *enum_index, ULONG enum_dir,
                             ULONG max_rects, ENUMRECTS *er)
{
  ULONG total = r->Count;
  if (total) {
    ULONG written = 0;
    while (written < max_rects && *enum_index < total) {
      RECT rc = eng_clip_rect_at(r, (*enum_index)++, enum_dir);
      er->arcl[written++] = rect_to_rectl(rc);
    }

    er->c = written;
    return *enum_index < total ? TRUE : FALSE;
  }

  if (!rectl_empty(bounds) && *enum_index == 0) {
    er->c = 1;
    er->arcl[0] = *bounds;
    *enum_index = 1;
    return FALSE;
  }

  er->c = 0;
  return FALSE;
}

ULONG NTAPI CLIPOBJ_cEnumStart(CLIPOBJ *pco, BOOL bAll, ULONG iType,
                               ULONG iDirection, ULONG cLimit)
{
  (void)bAll;
  (void)iType;
  if (!pco) {
    return 0;
  }

  ENG_CLIP *ec = eng_clip_find(pco);
  if (ec) {
    return enum_region_start(&ec->Region, &pco->rclBounds, iDirection, cLimit,
                             &ec->EnumIndex, &ec->EnumDirection, &ec->EnumMax);
  }

  ENG_WND *ew = eng_wnd_find((WNDOBJ *)pco);
  if (ew) {
    return enum_region_start(&ew->Region, &pco->rclBounds, iDirection, cLimit,
                             &ew->EnumIndex, &ew->EnumDirection, &ew->EnumMax);
  }

  if (rectl_empty(&pco->rclBounds)) {
    return 0;
  }

  return 1;
}

BOOL NTAPI CLIPOBJ_bEnum(CLIPOBJ *pco, ULONG cj, ULONG *pul)
{
  if (!pco || !pul || cj < sizeof(ENUMRECTS)) {
    return FALSE;
  }

  ENUMRECTS *er = (ENUMRECTS *)pul;
  ULONG max_rects = (cj - (ULONG)FIELD_OFFSET(ENUMRECTS, arcl)) /
                    (ULONG)sizeof(RECTL);
  if (!max_rects) {
    er->c = 0;
    return FALSE;
  }

  ENG_CLIP *ec = eng_clip_find(pco);
  if (ec) {
    return enum_region_next(&ec->Region, &pco->rclBounds, &ec->EnumIndex,
                            ec->EnumDirection, max_rects, er);
  }

  ENG_WND *ew = eng_wnd_find((WNDOBJ *)pco);
  if (ew) {
    return enum_region_next(&ew->Region, &pco->rclBounds, &ew->EnumIndex,
                            ew->EnumDirection, max_rects, er);
  }

  if (!rectl_empty(&pco->rclBounds)) {
    er->c = 1;
    er->arcl[0] = pco->rclBounds;
  }
  else {
    er->c = 0;
  }

  return FALSE;
}

static PATHOBJ *clip_path_from_bounds(const RECTL *bounds)
{
  if (rectl_empty(bounds)) {
    return nullptr;
  }

  REGION tmp;
  RgnInit(&tmp);
  RECT rc = rectl_to_rect(*bounds);
  PATHOBJ *ppo = RgnSetRect(&tmp, &rc) ? EngPathFromRegion(&tmp) : nullptr;
  RgnFree(&tmp);
  return ppo;
}

CLIPOBJ *NTAPI EngCreateClip(void)
{
  UserEnter();
  ENG_CLIP *ec = W32Alloc(sizeof(ENG_CLIP));
  if (ec) {
    RgnInit(&ec->Region);
    ec->Clip.iUniq = (ULONG)__atomic_add_fetch(&g_eng_clip_uniq, 1,
                                               __ATOMIC_RELAXED);
    ec->Clip.iDComplexity = DC_TRIVIAL;
    ec->Clip.iFComplexity = FC_RECT;
    ec->Clip.iMode = TC_RECTANGLES;
    if (!eng_clip_register(ec)) {
      RgnFree(&ec->Region);
      W32Free(ec);
      ec = nullptr;
    }
  }

  UserLeave();
  return ec ? &ec->Clip : nullptr;
}

static BOOLEAN eng_delete_clip_impl(CLIPOBJ *pco)
{
  if (!pco) {
    return FALSE;
  }

  UserEnter();
  ENG_CLIP *ec = nullptr;
  BOOLEAN found = eng_clip_unregister(pco, &ec);
  if (found && ec) {
    RgnFree(&ec->Region);
    W32Free(ec);
  }

  UserLeave();
  return found;
}

VOID NTAPI EngDeleteClip(CLIPOBJ *pco)
{
  eng_delete_clip_impl(pco);
}

PATHOBJ *NTAPI CLIPOBJ_ppoGetPath(CLIPOBJ *pco)
{
  if (!pco) {
    return nullptr;
  }

  UserEnter();
  PATHOBJ *ppo = nullptr;
  ENG_CLIP *ec = eng_clip_find(pco);
  if (ec) {
    ppo = ec->Region.Count ? EngPathFromRegion(&ec->Region)
                           : clip_path_from_bounds(&ec->Clip.rclBounds);
  }
  else {
    ENG_WND *ew = eng_wnd_find((WNDOBJ *)pco);
    if (ew) {
      const RECTL *b = &ew->Wnd.coClient.rclBounds;
      ppo = ew->Region.Count ? EngPathFromRegion(&ew->Region)
                             : clip_path_from_bounds(b);
    }
    else {
      ppo = clip_path_from_bounds(&pco->rclBounds);
    }
  }

  UserLeave();
  return ppo;
}

WNDOBJ *NTAPI EngCreateWnd(SURFOBJ *pso, HWND hwnd, WNDOBJCHANGEPROC pfn,
                           FLONG fl, int iPixelFormat)
{
  if (!hwnd) {
    return nullptr;
  }

  UserEnter();
  WND *w = WndLookup(hwnd);
  if (!w) {
    UserLeave();
    return nullptr;
  }

  ENG_WND *ew = W32Alloc(sizeof(ENG_WND));
  if (!ew) {
    UserLeave();
    return nullptr;
  }

  RgnInit(&ew->Region);
  ew->Wnd.psoOwner = pso;
  ew->Wnd.pvConsumer = nullptr;
  ew->Hwnd = hwnd;
  ew->Callback = pfn;
  ew->Flags = fl;
  ew->PixelFormat = iPixelFormat;
  if (iPixelFormat > 0) {
    w->PixelFormat = iPixelFormat;
  }

  eng_wnd_sync_clip(ew, w);
  if (!eng_wnd_register(ew)) {
    RgnFree(&ew->Region);
    W32Free(ew);
    UserLeave();
    return nullptr;
  }

  UserLeave();
  return &ew->Wnd;
}

VOID NTAPI EngDeleteWnd(WNDOBJ *pwo)
{
  if (!pwo) {
    return;
  }

  UserEnter();
  ENG_WND *ew = nullptr;
  if (eng_wnd_unregister(pwo, &ew) && ew) {
    RgnFree(&ew->Region);
    W32Free(ew);
  }

  UserLeave();
}

ULONG NTAPI WNDOBJ_cEnumStart(WNDOBJ *pwo, ULONG iType, ULONG iDirection,
                              ULONG cLimit)
{
  (void)iType;
  if (!pwo) {
    return 0;
  }

  UserEnter();
  ENG_WND *ew = eng_wnd_find(pwo);
  ULONG total;
  if (ew) {
    WND *w = WndLookup(ew->Hwnd);
    if (w) {
      eng_wnd_sync_clip(ew, w);
    }

    total = enum_region_start(&ew->Region, &ew->Wnd.coClient.rclBounds,
                              iDirection, cLimit, &ew->EnumIndex,
                              &ew->EnumDirection, &ew->EnumMax);
  }
  else {
    total = CLIPOBJ_cEnumStart(&pwo->coClient, FALSE, iType, iDirection,
                               cLimit);
  }

  UserLeave();
  return total;
}

BOOL NTAPI WNDOBJ_bEnum(WNDOBJ *pwo, ULONG cj, ULONG *pul)
{
  if (!pwo || !pul || cj < sizeof(ENUMRECTS)) {
    return FALSE;
  }

  ENUMRECTS *er = (ENUMRECTS *)pul;
  ULONG max_rects = (cj - (ULONG)FIELD_OFFSET(ENUMRECTS, arcl)) /
                    (ULONG)sizeof(RECTL);
  if (!max_rects) {
    er->c = 0;
    return FALSE;
  }

  UserEnter();
  ENG_WND *ew = eng_wnd_find(pwo);
  BOOL more;
  if (ew) {
    more = enum_region_next(&ew->Region, &ew->Wnd.coClient.rclBounds,
                            &ew->EnumIndex, ew->EnumDirection, max_rects, er);
  }
  else {
    more = CLIPOBJ_bEnum(&pwo->coClient, cj, pul);
  }

  UserLeave();
  return more;
}

VOID NTAPI WNDOBJ_vSetConsumer(WNDOBJ *pwo, PVOID pvConsumer)
{
  if (!pwo) {
    return;
  }

  pwo->pvConsumer = pvConsumer;
}

CLIPOBJ *NTAPI NtGdiEngCreateClip(void)
{
  return EngCreateClip();
}

BOOL NTAPI NtGdiEngDeleteClip(CLIPOBJ *pco)
{
  return eng_delete_clip_impl(pco) ? TRUE : FALSE;
}

ULONG NTAPI NtGdiCLIPOBJ_cEnumStart(CLIPOBJ *pco, BOOL bAll, ULONG iType,
                                    ULONG iDirection, ULONG cLimit)
{
  UserEnter();
  ENG_CLIP *ec = eng_clip_find(pco);
  ULONG count = ec ? CLIPOBJ_cEnumStart(&ec->Clip, bAll, iType, iDirection,
                                        cLimit)
                   : 0;
  UserLeave();
  return count;
}

BOOL NTAPI NtGdiCLIPOBJ_bEnum(CLIPOBJ *pco, ULONG cj, ULONG *user_pul)
{
  if (!user_pul || cj < sizeof(ENUMRECTS) || cj > 16 * 1024 * 1024) {
    return FALSE;
  }

  ULONG *buf = W32Alloc(cj);
  if (!buf) {
    return FALSE;
  }

  UserEnter();
  ENG_CLIP *ec = eng_clip_find(pco);
  BOOL more = FALSE;
  BOOLEAN ok = FALSE;
  if (ec) {
    more = CLIPOBJ_bEnum(&ec->Clip, cj, buf);
    ok = TRUE;
  }

  UserLeave();
  if (ok) {
    ENUMRECTS *er = (ENUMRECTS *)buf;
    SIZE_T copy_sz = FIELD_OFFSET(ENUMRECTS, arcl) +
                     (SIZE_T)er->c * sizeof(RECTL);
    if (copy_sz > cj) {
      copy_sz = cj;
    }

    if (!NT_SUCCESS(MimeCopyToUser(user_pul, buf, copy_sz))) {
      more = FALSE;
    }
  }

  W32Free(buf);
  return more;
}

PATHOBJ *NTAPI NtGdiCLIPOBJ_ppoGetPath(CLIPOBJ *pco)
{
  UserEnter();
  ENG_CLIP *ec = eng_clip_find(pco);
  PATHOBJ *ppo = ec ? CLIPOBJ_ppoGetPath(&ec->Clip) : nullptr;
  UserLeave();
  return ppo;
}

BOOL NTAPI NtGdiScaleRgn(HDC hdc, HRGN hrgn)
{
  UserEnter();
  DC *dc = DcLookup(hdc);
  GDI_REGION *r = (GDI_REGION *)GdiLookup(hrgn, GDI_TYPE_REGION);
  BOOL ok = dc && r;
  if (ok && dc->Dpi && dc->Dpi != 96 && DpiVirtual(dc->Awareness)) {
    REGION scaled;
    RgnInit(&scaled);
    BOOLEAN built = TRUE;
    for (ULONG i = 0; i < r->Region.Count && built; i++) {
      RECT rc = r->Region.Rects[i];
      rc.left = DpiScale(rc.left, 96, dc->Dpi);
      rc.top = DpiScale(rc.top, 96, dc->Dpi);
      rc.right = DpiScale(rc.right, 96, dc->Dpi);
      rc.bottom = DpiScale(rc.bottom, 96, dc->Dpi);
      built = RgnCombineRect(&scaled, &scaled, &rc, RGN_OR);
    }

    if (built) {
      RgnFree(&r->Region);
      r->Region = scaled;
    }
    else {
      RgnFree(&scaled);
      ok = FALSE;
    }
  }

  UserLeave();
  return ok;
}

BOOL NTAPI NtGdiScaleValues(HDC hdc, LONG *user_values, UINT count)
{
  if (!count) {
    return TRUE;
  }

  if (!user_values || count > 65536) {
    return FALSE;
  }

  LONG *vals = W32Alloc((SIZE_T)count * sizeof(LONG));
  if (!vals) {
    return FALSE;
  }

  if (!NT_SUCCESS(MimeCopyFromUser(vals, user_values,
                                   (SIZE_T)count * sizeof(LONG)))) {
    W32Free(vals);
    return FALSE;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  BOOL ok = dc != nullptr;
  if (ok && dc->Dpi && dc->Dpi != 96 && DpiVirtual(dc->Awareness)) {
    for (UINT i = 0; i < count; i++) {
      vals[i] = DpiScale(vals[i], 96, dc->Dpi);
    }
  }

  UserLeave();
  if (ok && !NT_SUCCESS(MimeCopyToUser(user_values, vals,
                                       (SIZE_T)count * sizeof(LONG)))) {
    ok = FALSE;
  }

  W32Free(vals);
  return ok;
}
