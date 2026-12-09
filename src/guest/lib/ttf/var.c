/*
 * font variations: the named instances of fvar, the axis maps of avar, the glyph deltas of gvar and the advance deltas
 * of HVAR. an instance is chosen once for a font, and the outlines and advances then come out varied.
 */
#include "ttf_internal.h"

#define TAG(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

static uint32_t r8(MimeTtfTable t, uint64_t off)
{
    return off < t.size ? t.data[off] : 0;
}

static uint32_t r16(MimeTtfTable t, uint64_t off)
{
    return off + 2 <= t.size ? ((uint32_t)t.data[off] << 8) | t.data[off + 1] : 0;
}

static int32_t rs16(MimeTtfTable t, uint64_t off)
{
    return (int16_t)r16(t, off);
}

static uint32_t r32(MimeTtfTable t, uint64_t off)
{
    return off + 4 <= t.size ? (r16(t, off) << 16) | r16(t, off + 2) : 0;
}

/* a * b / c to the nearest, a half away from zero. */
static int32_t mul_div(int64_t a, int64_t b, int64_t c)
{
    if (c == 0)
        return 0;
    int64_t n = a * b;
    bool neg = (n < 0) != (c < 0);
    if (n < 0)
        n = -n;
    if (c < 0)
        c = -c;
    int64_t q = (n + c / 2) / c;
    return (int32_t)(neg ? -q : q);
}

typedef struct Fvar {
    uint32_t axes, axis_size, axes_off, instances, instance_size, instances_off;
} Fvar;

static bool fvar_of(const MimeTtfFont *font, Fvar *v)
{
    MimeTtfTable t = font->fvar;
    if (t.size < 16)
        return false;
    v->axes_off = r16(t, 4);
    v->axes = r16(t, 8);
    v->axis_size = r16(t, 10);
    v->instances = r16(t, 12);
    v->instance_size = r16(t, 14);
    v->instances_off = v->axes_off + v->axes * v->axis_size;
    if (!v->axes || v->axes > MIME_TTF_MAX_AXES || v->axis_size < 20 || v->instance_size < 4 + 4 * v->axes)
        return false;
    return (uint64_t)v->instances_off + (uint64_t)v->instances * v->instance_size <= t.size;
}

unsigned mime_ttf_instance_count(const MimeTtfFont *font)
{
    Fvar v;
    return font && fvar_of(font, &v) ? v.instances : 0;
}

bool mime_ttf_instance(const MimeTtfFont *font, unsigned index, MimeTtfInstance *out)
{
    Fvar v;
    if (!font || !out || !fvar_of(font, &v) || index >= v.instances)
        return false;
    MimeTtfTable t = font->fvar;
    uint64_t rec = v.instances_off + (uint64_t)index * v.instance_size;
    out->name_id = (uint16_t)r16(t, rec);
    out->weight = out->width = 0;
    out->is_default = true;
    for (uint32_t a = 0; a < v.axes; a++) {
        uint64_t axis = v.axes_off + (uint64_t)a * v.axis_size;
        int32_t value = (int32_t)r32(t, rec + 4 + 4ull * a);
        if (value != (int32_t)r32(t, axis + 8))
            out->is_default = false;
        int rounded = (value + 0x8000) >> 16;
        if (r32(t, axis) == TAG('w', 'g', 'h', 't'))
            out->weight = rounded;
        else if (r32(t, axis) == TAG('w', 'd', 't', 'h'))
            out->width = rounded;
    }
    return true;
}

/* the segment map of an axis, between the two entries around the value. */
static int32_t avar_map(MimeTtfTable t, uint32_t axis, int32_t value)
{
    if (t.size < 8 || axis >= r16(t, 6))
        return value;
    uint64_t off = 8;
    for (uint32_t a = 0; a < axis; a++)
        off += 2 + 4ull * r16(t, off);
    uint32_t count = r16(t, off);
    off += 2;
    for (uint32_t i = 1; i < count; i++) {
        int32_t from1 = rs16(t, off + 4ull * i) * 4, to1 = rs16(t, off + 4ull * i + 2) * 4;
        if (value > from1)
            continue;
        int32_t from0 = rs16(t, off + 4ull * (i - 1)) * 4, to0 = rs16(t, off + 4ull * (i - 1) + 2) * 4;
        if (value == from1 || from1 == from0)
            return to1;
        return to0 + mul_div(value - from0, to1 - to0, from1 - from0);
    }
    return value;
}

bool mime_ttf_set_instance(MimeTtfFont *font, const MimeAllocator *alloc, unsigned index)
{
    Fvar v;
    if (!font || !alloc || !fvar_of(font, &v) || index >= v.instances)
        return false;
    MimeTtfTable t = font->fvar;
    uint64_t rec = v.instances_off + (uint64_t)index * v.instance_size;
    font->var_axes = (uint16_t)v.axes;
    font->var_alloc = *alloc;
    font->varied = false;
    for (uint32_t a = 0; a < v.axes; a++) {
        uint64_t axis = v.axes_off + (uint64_t)a * v.axis_size;
        int32_t low = (int32_t)r32(t, axis + 4), mid = (int32_t)r32(t, axis + 8), high = (int32_t)r32(t, axis + 12);
        int32_t value = (int32_t)r32(t, rec + 4 + 4ull * a);
        if (value < low)
            value = low;
        if (value > high)
            value = high;
        int32_t n = 0;
        if (value < mid)
            n = -mul_div((int64_t)mid - value, 0x10000, (int64_t)mid - low);
        else if (value > mid)
            n = mul_div((int64_t)value - mid, 0x10000, (int64_t)high - mid);
        n = avar_map(font->avar, a, n);
        font->var_coords[a] = n;
        if (n)
            font->varied = true;
    }
    return true;
}

/*
 * how much of a tuple the instance takes, 16.16. the peak, and the two ends of the region of an intermediate tuple,
 * are 2.14 values at the offsets given.
 */
static int32_t tuple_scalar(const MimeTtfFont *font, MimeTtfTable peaks, uint64_t peak, bool between, MimeTtfTable ranges,
                            uint64_t start, uint64_t end)
{
    int64_t scalar = 0x10000;
    for (uint32_t a = 0; a < font->var_axes; a++) {
        int32_t p = rs16(peaks, peak + 2ull * a) * 4, v = font->var_coords[a];
        if (p == 0)
            continue;
        if (v == 0)
            return 0;
        if (p == v)
            continue;
        if (!between) {
            if (v < (p < 0 ? p : 0) || v > (p > 0 ? p : 0))
                return 0;
            scalar = mul_div(scalar, v, p);
        } else {
            int32_t s = rs16(ranges, start + 2ull * a) * 4, e = rs16(ranges, end + 2ull * a) * 4;
            if (v <= s || v >= e)
                return 0;
            scalar = v < p ? mul_div(scalar, v - s, p - s) : mul_div(scalar, e - v, e - p);
        }
    }
    return (int32_t)scalar;
}

/* packed point numbers: the count, 0xffff for every point, and the numbers into out when it is given. */
static bool packed_points(MimeTtfTable t, uint64_t *at, uint16_t *out, uint32_t room, uint32_t *count)
{
    uint32_t n = r8(t, (*at)++);
    if (n == 0) {
        *count = 0xffff;
        return true;
    }
    if (n & 0x80)
        n = ((n & 0x7f) << 8) | r8(t, (*at)++);
    if (n > room)
        return false;
    uint32_t point = 0, done = 0;
    while (done < n) {
        if (*at >= t.size)
            return false;
        uint32_t control = r8(t, (*at)++), run = (control & 0x7f) + 1;
        for (; run && done < n; run--, done++) {
            if (control & 0x80) {
                point += r16(t, *at);
                *at += 2;
            } else {
                point += r8(t, (*at)++);
            }
            out[done] = (uint16_t)point;
        }
    }
    *count = n;
    return true;
}

static bool packed_deltas(MimeTtfTable t, uint64_t *at, int32_t *out, uint32_t n)
{
    uint32_t done = 0;
    while (done < n) {
        if (*at >= t.size)
            return false;
        uint32_t control = r8(t, (*at)++), run = (control & 0x3f) + 1;
        for (; run && done < n; run--, done++) {
            if (control & 0x80) {
                out[done] = 0;
            } else if (control & 0x40) {
                out[done] = rs16(t, *at);
                *at += 2;
            } else {
                out[done] = (int8_t)r8(t, (*at)++);
            }
        }
    }
    return true;
}

/* a point between two that have deltas takes its share of them by where it lies, one coordinate at a time. */
static void infer_between(const int32_t *xy, int32_t *d, uint32_t from, uint32_t to, uint32_t ref1, uint32_t ref2)
{
    if (from > to)
        return;
    for (int k = 0; k < 2; k++) {
        uint32_t a = ref1, b = ref2;
        if (xy[2 * a + k] > xy[2 * b + k]) {
            a = ref2;
            b = ref1;
        }
        int64_t in1 = (int64_t)xy[2 * a + k] << 16, in2 = (int64_t)xy[2 * b + k] << 16;
        int64_t d1 = d[2 * a + k], d2 = d[2 * b + k];
        if (in1 == in2 && d1 != d2)
            continue;
        int64_t scale = in1 != in2 ? (((in2 + d2 - in1 - d1) << 16) + (in2 - in1) / 2) / (in2 - in1) : 0;
        for (uint32_t p = from; p <= to; p++) {
            int64_t at = (int64_t)xy[2 * p + k] << 16;
            if (at <= in1) {
                d[2 * p + k] = (int32_t)d1;
            } else if (at >= in2) {
                d[2 * p + k] = (int32_t)d2;
            } else {
                int64_t m = (at - in1) * scale;
                d[2 * p + k] = (int32_t)(d1 + (m >= 0 ? (m + 0x8000) >> 16 : -((-m + 0x8000) >> 16)) - (at - in1));
            }
        }
    }
}

static void infer_contour(const int32_t *xy, int32_t *d, const uint8_t *touched, uint32_t first, uint32_t last)
{
    uint32_t start = first;
    while (start <= last && !touched[start])
        start++;
    if (start > last)
        return;
    uint32_t prev = start;
    for (uint32_t p = start + 1; p <= last; p++) {
        if (!touched[p])
            continue;
        infer_between(xy, d, prev + 1, p - 1, prev, p);
        prev = p;
    }
    if (prev == start) {
        for (uint32_t p = first; p <= last; p++)
            if (p != start) {
                d[2 * p] = d[2 * start];
                d[2 * p + 1] = d[2 * start + 1];
            }
        return;
    }
    infer_between(xy, d, prev + 1, last, prev, start);
    if (start > first)
        infer_between(xy, d, first, start - 1, prev, start);
}

bool mime_ttf_var_deltas(const MimeTtfFont *font, uint16_t glyph, uint32_t total, const int32_t *xy, const uint16_t *ends,
                         uint32_t contours, int32_t *dxy)
{
    __builtin_memset(dxy, 0, (size_t)total * 2 * sizeof(int32_t));
    MimeTtfTable t = font->gvar;
    if (!font->varied || t.size < 20 || !total || total > 0xfffe || r16(t, 4) != font->var_axes || glyph >= r16(t, 12))
        return false;
    uint32_t axes = font->var_axes, shared_count = r16(t, 6), shared_off = r32(t, 8), flags = r16(t, 14);
    uint64_t base = r32(t, 16), from, to;
    if (flags & 1) {
        from = r32(t, 20 + 4ull * glyph);
        to = r32(t, 24 + 4ull * glyph);
    } else {
        from = 2ull * r16(t, 20 + 2ull * glyph);
        to = 2ull * r16(t, 22 + 2ull * glyph);
    }
    if (to <= from || base + to > t.size || to - from < 4)
        return false;
    MimeTtfTable g = {t.data + base + from, (uint32_t)(to - from)};
    uint32_t tuples = r16(g, 0), data_off = r16(g, 2);
    bool shared_points = (tuples & 0x8000) != 0;
    tuples &= 0x0fff;
    /* per tuple: the numbers of its points, their deltas, the deltas of every point and which of them it gave. */
    size_t bytes = (size_t)total * (2 * sizeof(uint16_t) + 2 * sizeof(int32_t) + 2 * sizeof(int32_t) + 1);
    uint8_t *block = mime_alloc(&font->var_alloc, bytes);
    if (!block)
        return false;
    int32_t *tuple = (int32_t *)block, *raw = tuple + 2 * (size_t)total;
    uint16_t *shared = (uint16_t *)(raw + 2 * (size_t)total), *own = shared + total;
    uint8_t *touched = (uint8_t *)(own + total);
    int64_t *sum = mime_alloc(&font->var_alloc, (size_t)total * 2 * sizeof(int64_t));
    bool ok = sum != nullptr;
    if (ok)
        __builtin_memset(sum, 0, (size_t)total * 2 * sizeof(int64_t));
    uint64_t data = data_off, head = 4;
    uint32_t shared_n = 0;
    if (ok && shared_points)
        ok = packed_points(g, &data, shared, total, &shared_n);
    for (uint32_t i = 0; ok && i < tuples; i++) {
        uint32_t size = r16(g, head), index = r16(g, head + 2);
        head += 4;
        uint64_t next = data + size, at = data;
        MimeTtfTable peak_table = g;
        uint64_t peak = head, start = 0, end = 0;
        if (index & 0x8000) {
            head += 2ull * axes;
        } else {
            if ((index & 0x0fff) >= shared_count)
                break;
            peak_table = t;
            peak = shared_off + 2ull * axes * (index & 0x0fff);
        }
        if (index & 0x4000) {
            start = head;
            end = head + 2ull * axes;
            head += 4ull * axes;
        }
        if (head > data_off || next > g.size)
            break;
        data = next;
        int32_t scalar = tuple_scalar(font, peak_table, peak, (index & 0x4000) != 0, g, start, end);
        if (!scalar)
            continue;
        const uint16_t *numbers = shared;
        uint32_t n = shared_n;
        if (index & 0x2000) {
            if (!packed_points(g, &at, own, total, &n))
                break;
            numbers = own;
        }
        bool every = n == 0xffff;
        uint32_t count = every ? total : n;
        if (!packed_deltas(g, &at, raw, count) || !packed_deltas(g, &at, raw + count, count))
            break;
        if (every) {
            for (uint32_t p = 0; p < total; p++) {
                sum[2 * p] += (int64_t)raw[p] * scalar;
                sum[2 * p + 1] += (int64_t)raw[total + p] * scalar;
            }
            continue;
        }
        __builtin_memset(tuple, 0, (size_t)total * 2 * sizeof(int32_t));
        __builtin_memset(touched, 0, total);
        for (uint32_t k = 0; k < count; k++) {
            uint32_t p = numbers[k];
            if (p >= total)
                continue;
            touched[p] = 1;
            tuple[2 * p] = (int32_t)((int64_t)raw[k] * scalar);
            tuple[2 * p + 1] = (int32_t)((int64_t)raw[count + k] * scalar);
        }
        /* the points a tuple leaves out follow their neighbours on the contour. a composite has no contours. */
        uint32_t first = 0;
        for (uint32_t c = 0; c < contours; c++) {
            uint32_t last = ends[c];
            if (last >= total - 4 || last < first)
                break;
            infer_contour(xy, tuple, touched, first, last);
            first = last + 1;
        }
        for (uint32_t p = 0; p < 2 * total; p++)
            sum[p] += tuple[p];
    }
    for (uint32_t p = 0; ok && p < 2 * total; p++) {
        /* a half goes up. */
        dxy[p] = (int32_t)((sum[p] + 0x8000) >> 16);
    }
    mime_free(&font->var_alloc, sum);
    mime_free(&font->var_alloc, block);
    return ok;
}

int32_t *mime_ttf_var_composite(const MimeTtfFont *font, uint16_t glyph, MimeTtfTable g, uint32_t *count)
{
    *count = 0;
    if (!font->varied || font->gvar.size < 20)
        return nullptr;
    uint32_t n = 0, flags;
    uint64_t off = 10;
    do {
        if (off + 4 > g.size || n >= 256)
            return nullptr;
        flags = r16(g, off);
        off += 4 + ((flags & 1) ? 4 : 2) + ((flags & 8) ? 2 : (flags & 0x40) ? 4 : (flags & 0x80) ? 8 : 0);
        n++;
    } while (flags & 0x20);
    size_t pairs = (size_t)n + 4;
    int32_t *block = mime_alloc(&font->var_alloc, pairs * 4 * sizeof(int32_t));
    if (!block)
        return nullptr;
    __builtin_memset(block, 0, pairs * 4 * sizeof(int32_t));
    if (!mime_ttf_var_deltas(font, glyph, (uint32_t)pairs, block + 2 * pairs, nullptr, 0, block)) {
        mime_free(&font->var_alloc, block);
        return nullptr;
    }
    *count = n;
    return block;
}

/* the advance delta of HVAR: an item of the variation store, found through the map of the advances when there is one. */
int mime_ttf_var_advance(const MimeTtfFont *font, uint16_t glyph)
{
    MimeTtfTable t = font->hvar;
    if (!font->varied || t.size < 20)
        return 0;
    uint32_t store = r32(t, 4), map = r32(t, 8), outer = 0, inner = glyph;
    if (map) {
        uint32_t format = r8(t, map), entry_format = r8(t, map + 1);
        uint32_t count = format ? r32(t, map + 2) : r16(t, map + 2);
        uint64_t entries = map + (format ? 6 : 4);
        uint32_t entry_size = ((entry_format >> 4) & 3) + 1, inner_bits = (entry_format & 15) + 1;
        if (!count)
            return 0;
        uint32_t i = glyph < count ? glyph : count - 1, value = 0;
        for (uint32_t b = 0; b < entry_size; b++)
            value = (value << 8) | r8(t, entries + (uint64_t)i * entry_size + b);
        outer = value >> inner_bits;
        inner = value & ((1u << inner_bits) - 1);
    }
    MimeTtfTable s = {t.data + store, store < t.size ? t.size - store : 0};
    if (s.size < 8 || r16(s, 0) != 1 || outer >= r16(s, 6))
        return 0;
    uint32_t regions = r32(s, 2), item = r32(s, 8 + 4ull * outer);
    uint32_t region_axes = r16(s, regions), region_count = r16(s, regions + 2);
    if (region_axes != font->var_axes)
        return 0;
    uint32_t items = r16(s, item), words = r16(s, item + 2), columns = r16(s, item + 4);
    bool wide = (words & 0x8000) != 0;
    words &= 0x7fff;
    if (inner >= items || words > columns)
        return 0;
    uint32_t short_size = wide ? 2 : 1, word_size = wide ? 4 : 2;
    uint64_t row = item + 6 + 2ull * columns + (uint64_t)inner * (words * word_size + (columns - words) * short_size);
    int64_t sum = 0;
    for (uint32_t c = 0; c < columns; c++) {
        uint32_t region = r16(s, item + 6 + 2ull * c);
        int32_t delta;
        if (c < words) {
            delta = wide ? (int32_t)r32(s, row) : rs16(s, row);
            row += word_size;
        } else {
            delta = wide ? rs16(s, row) : (int8_t)r8(s, row);
            row += short_size;
        }
        if (region >= region_count)
            continue;
        uint64_t axes_at = regions + 4 + 6ull * region_axes * region;
        int64_t scalar = 0x10000;
        for (uint32_t a = 0; a < region_axes && scalar; a++) {
            int32_t lo = rs16(s, axes_at + 6ull * a) * 4, p = rs16(s, axes_at + 6ull * a + 2) * 4;
            int32_t hi = rs16(s, axes_at + 6ull * a + 4) * 4, v = font->var_coords[a];
            if (p == 0 || lo > p || p > hi || (lo < 0 && hi > 0))
                continue;
            if (v == p)
                continue;
            if (v <= lo || v >= hi)
                scalar = 0;
            else
                scalar = v < p ? mul_div(scalar, v - lo, p - lo) : mul_div(scalar, hi - v, hi - p);
        }
        sum += delta * scalar;
    }
    return (int)((sum + 0x8000) >> 16);
}
