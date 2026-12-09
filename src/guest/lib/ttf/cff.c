/* postscript outlines of opentype faces: the CFF table and its type 2 charstrings. */
#include "ttf.h"
#include "ttf_internal.h"

/* the type 2 limit is 48 operands, fonts made for CFF2 tools go past it. */
#define STACK_SIZE 96
#define MAX_SUBR_DEPTH 10
#define MAX_OPERATORS (1u << 18)
#define MAX_POINTS (1u << 18)
/* quadratic pieces a cubic becomes for a sink that takes none. */
#define CUBIC_PIECES 4

static bool has(MimeTtfTable t, uint64_t off, uint64_t len)
{
    return off <= t.size && len <= t.size - off;
}

static uint8_t u8(MimeTtfTable t, uint64_t off)
{
    return has(t, off, 1) ? t.data[off] : 0;
}

static uint32_t be(MimeTtfTable t, uint64_t off, unsigned bytes)
{
    if (!has(t, off, bytes))
        return 0;
    uint32_t v = 0;
    for (unsigned i = 0; i < bytes; i++)
        v = (v << 8) | t.data[off + i];
    return v;
}

static MimeTtfTable sub(MimeTtfTable t, uint64_t off, uint64_t len)
{
    MimeTtfTable r = {0, 0};
    if (!has(t, off, len))
        return r;
    r.data = t.data + off;
    r.size = (uint32_t)len;
    return r;
}

/* an INDEX is a count, the size of an offset, count + 1 offsets from the byte before the data, then the data. */
static bool index_at(MimeTtfTable t, uint64_t off, MimeTtfTable *index, uint64_t *next)
{
    if (!has(t, off, 2))
        return false;
    uint32_t count = be(t, off, 2);
    uint64_t size = 2;
    if (count) {
        unsigned off_size = u8(t, off + 2);
        if (off_size < 1 || off_size > 4 || !has(t, off + 3, (count + 1ull) * off_size))
            return false;
        uint32_t last = be(t, off + 3 + (uint64_t)count * off_size, off_size);
        if (last < 1)
            return false;
        size = 3 + (count + 1ull) * off_size + last - 1;
    }
    if (!has(t, off, size))
        return false;
    *index = sub(t, off, size);
    if (next)
        *next = off + size;
    return true;
}

static uint32_t index_count(MimeTtfTable index)
{
    return be(index, 0, 2);
}

static bool index_get(MimeTtfTable index, uint32_t i, MimeTtfTable *out)
{
    uint32_t count = index_count(index);
    if (i >= count)
        return false;
    unsigned off_size = u8(index, 2);
    uint32_t start = be(index, 3 + (uint64_t)i * off_size, off_size);
    uint32_t end = be(index, 3 + (i + 1ull) * off_size, off_size);
    uint64_t base = 3 + (count + 1ull) * off_size - 1;
    if (start < 1 || end < start || !has(index, base + start, end - start))
        return false;
    *out = sub(index, base + start, end - start);
    return true;
}

/* the integer operands of one operator of a DICT, escaped operators as 0x0c00 plus their second byte. reals read as 0. */
static int dict_get(MimeTtfTable dict, unsigned want, int32_t *out, int max)
{
    int32_t stack[48];
    int n = 0;
    uint64_t i = 0;
    while (i < dict.size) {
        unsigned b = dict.data[i];
        int32_t value = 0;
        if (b <= 21) {
            unsigned op = b;
            i++;
            if (b == 12) {
                if (i >= dict.size)
                    return 0;
                op = 0x0c00 | dict.data[i++];
            }
            if (op == want) {
                if (n > max)
                    n = max;
                for (int k = 0; k < n; k++)
                    out[k] = stack[k];
                return n;
            }
            n = 0;
            continue;
        }
        if (b == 28) {
            value = (int16_t)be(dict, i + 1, 2);
            i += 3;
        } else if (b == 29) {
            value = (int32_t)be(dict, i + 1, 4);
            i += 5;
        } else if (b == 30) {
            /* packed decimal, ended by a nibble of 15. */
            i++;
            while (i < dict.size) {
                unsigned v = dict.data[i++];
                if ((v >> 4) == 15 || (v & 15) == 15)
                    break;
            }
        } else if (b >= 32 && b <= 246) {
            value = (int32_t)b - 139;
            i++;
        } else if (b >= 247 && b <= 250) {
            value = (int32_t)(b - 247) * 256 + u8(dict, i + 1) + 108;
            i += 2;
        } else if (b >= 251 && b <= 254) {
            value = -(int32_t)(b - 251) * 256 - u8(dict, i + 1) - 108;
            i += 2;
        } else {
            return 0;
        }
        if (n < 48)
            stack[n++] = value;
    }
    return 0;
}

/* the local subroutines a Private DICT names, relative to itself. */
static MimeTtfTable private_subrs(MimeTtfTable cff, int32_t size, int32_t offset)
{
    MimeTtfTable none = {0, 0}, subrs;
    if (size <= 0 || offset <= 0 || !has(cff, (uint32_t)offset, (uint32_t)size))
        return none;
    int32_t v;
    if (dict_get(sub(cff, (uint32_t)offset, (uint32_t)size), 19, &v, 1) != 1 || v <= 0)
        return none;
    return index_at(cff, (uint64_t)offset + (uint32_t)v, &subrs, nullptr) ? subrs : none;
}

bool mime_cff_open(MimeTtfFont *font)
{
    MimeTtfTable cff = font->cff, names, tops, strings, top;
    MimeTtfTable none = {0, 0};
    font->cff_charstrings = font->cff_gsubrs = font->cff_subrs = font->cff_fdarray = font->cff_fdselect = none;
    if (cff.size < 4 || u8(cff, 0) != 1)
        return false;
    uint64_t at = u8(cff, 2);
    if (!index_at(cff, at, &names, &at) || !index_at(cff, at, &tops, &at) || !index_at(cff, at, &strings, &at) ||
        !index_at(cff, at, &font->cff_gsubrs, &at) || !index_get(tops, 0, &top))
        return false;
    int32_t v[2];
    if (dict_get(top, 0x0c06, v, 1) == 1 && v[0] != 2)
        return false;
    if (dict_get(top, 17, v, 1) != 1 || v[0] <= 0 || !index_at(cff, (uint32_t)v[0], &font->cff_charstrings, nullptr) ||
        !index_count(font->cff_charstrings))
        return false;
    if (dict_get(top, 0x0c24, v, 1) == 1) {
        /* a CID keyed font: each glyph names the font DICT whose subroutines it calls. */
        if (v[0] <= 0 || !index_at(cff, (uint32_t)v[0], &font->cff_fdarray, nullptr))
            return false;
        if (dict_get(top, 0x0c25, v, 1) != 1 || v[0] <= 0 || (uint32_t)v[0] >= cff.size)
            return false;
        font->cff_fdselect = sub(cff, (uint32_t)v[0], cff.size - (uint32_t)v[0]);
    } else if (dict_get(top, 18, v, 2) == 2) {
        font->cff_subrs = private_subrs(cff, v[0], v[1]);
    }
    return true;
}

static bool glyph_font_dict(const MimeTtfFont *font, uint16_t glyph, uint32_t *fd)
{
    MimeTtfTable s = font->cff_fdselect;
    switch (u8(s, 0)) {
    case 0:
        if (!has(s, 1ull + glyph, 1))
            return false;
        *fd = u8(s, 1ull + glyph);
        return true;
    case 3: {
        uint32_t ranges = be(s, 1, 2);
        for (uint32_t i = 0; i < ranges; i++)
            if (glyph >= be(s, 3 + 3ull * i, 2) && glyph < be(s, 6 + 3ull * i, 2)) {
                *fd = u8(s, 5 + 3ull * i);
                return true;
            }
        return false;
    }
    case 4: {
        uint32_t ranges = be(s, 1, 4);
        for (uint32_t i = 0; i < ranges && has(s, 5 + 6ull * i, 10); i++)
            if (glyph >= be(s, 5 + 6ull * i, 4) && glyph < be(s, 11 + 6ull * i, 4)) {
                *fd = be(s, 9 + 6ull * i, 2);
                return true;
            }
        return false;
    }
    default:
        return false;
    }
}

typedef struct Charstring {
    const MimeTtfFont *font;
    const MimeTtfSink *sink;
    MimeTtfTable subrs;
    float stack[STACK_SIZE];
    int n;
    float x, y;
    /* a contour starts at the first segment after a move, so a move alone draws nothing. */
    bool open;
    bool width_taken, done;
    uint32_t stems, operators, points;
    float transient[32];
} Charstring;

static bool emit(Charstring *c, float x, float y, bool on_curve)
{
    if (c->points >= MAX_POINTS)
        return false;
    c->points++;
    c->sink->point(c->sink->ctx, x, y, on_curve);
    return true;
}

static void close_contour(Charstring *c)
{
    if (c->open)
        c->sink->end(c->sink->ctx);
    c->open = false;
}

static void move(Charstring *c, float dx, float dy)
{
    close_contour(c);
    c->x += dx;
    c->y += dy;
}

static bool begin(Charstring *c)
{
    if (c->open)
        return true;
    c->open = true;
    return emit(c, c->x, c->y, true);
}

static bool line(Charstring *c, float dx, float dy)
{
    if (!begin(c))
        return false;
    c->x += dx;
    c->y += dy;
    return emit(c, c->x, c->y, true);
}

static bool curve(Charstring *c, float dx1, float dy1, float dx2, float dy2, float dx3, float dy3)
{
    if (!begin(c))
        return false;
    float x0 = c->x, y0 = c->y;
    float x1 = x0 + dx1, y1 = y0 + dy1, x2 = x1 + dx2, y2 = y1 + dy2, x3 = x2 + dx3, y3 = y2 + dy3;
    c->x = x3;
    c->y = y3;
    if (c->sink->cubic) {
        if (c->points >= MAX_POINTS)
            return false;
        c->points += 3;
        c->sink->cubic(c->sink->ctx, x1, y1, x2, y2, x3, y3);
        return true;
    }
    /*
     * the quadratic with the ends and the end tangents of each piece: its control is the middle of the ends moved by
     * a quarter of the piece's length in t times the difference of the derivatives at the ends.
     */
    float h = 1.0f / CUBIC_PIECES;
    float px = x0, py = y0, pdx = 3 * (x1 - x0), pdy = 3 * (y1 - y0);
    for (int i = 1; i <= CUBIC_PIECES; i++) {
        float t = i == CUBIC_PIECES ? 1.0f : (float)i * h, u = 1 - t;
        float qx = u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
        float qy = u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;
        float qdx = 3 * (u * u * (x1 - x0) + 2 * u * t * (x2 - x1) + t * t * (x3 - x2));
        float qdy = 3 * (u * u * (y1 - y0) + 2 * u * t * (y2 - y1) + t * t * (y3 - y2));
        if (!emit(c, (px + qx) * 0.5f + h * 0.25f * (pdx - qdx), (py + qy) * 0.5f + h * 0.25f * (pdy - qdy), false) ||
            !emit(c, qx, qy, true))
            return false;
        px = qx, py = qy, pdx = qdx, pdy = qdy;
    }
    return true;
}

/* the advance width a charstring may start with: the first operand when there is one more than the operator takes. */
static void take_width(Charstring *c, bool present)
{
    if (!c->width_taken && present && c->n > 0) {
        for (int i = 1; i < c->n; i++)
            c->stack[i - 1] = c->stack[i];
        c->n--;
    }
    c->width_taken = true;
}

static float absf(float v)
{
    return v < 0 ? -v : v;
}

static float sqrtf_newton(float v)
{
    if (!(v > 0))
        return 0;
    float r = v > 1 ? v : 1;
    for (int i = 0; i < 24; i++)
        r = 0.5f * (r + v / r);
    return r;
}

/* the operators of two bytes: the flexes, which are two curves, and arithmetic on the stack. */
static bool escape(Charstring *c, unsigned op)
{
    float *s = c->stack;
    int n = c->n;
    switch (op) {
    case 34:
        if (n < 7)
            return false;
        c->n = 0;
        return curve(c, s[0], 0, s[1], s[2], s[3], 0) && curve(c, s[4], 0, s[5], -s[2], s[6], 0);
    case 35:
        if (n < 12)
            return false;
        c->n = 0;
        return curve(c, s[0], s[1], s[2], s[3], s[4], s[5]) && curve(c, s[6], s[7], s[8], s[9], s[10], s[11]);
    case 36:
        if (n < 9)
            return false;
        c->n = 0;
        return curve(c, s[0], s[1], s[2], s[3], s[4], 0) &&
               curve(c, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7]));
    case 37: {
        if (n < 11)
            return false;
        c->n = 0;
        float dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
        bool across = absf(dx) > absf(dy);
        return curve(c, s[0], s[1], s[2], s[3], s[4], s[5]) &&
               curve(c, s[6], s[7], s[8], s[9], across ? s[10] : -dx, across ? -dy : s[10]);
    }
    case 3:
    case 4:
    case 10:
    case 11:
    case 12:
    case 15:
    case 24:
        if (n < 2)
            return false;
        s[n - 2] = op == 3    ? (float)(s[n - 2] != 0 && s[n - 1] != 0)
                   : op == 4  ? (float)(s[n - 2] != 0 || s[n - 1] != 0)
                   : op == 10 ? s[n - 2] + s[n - 1]
                   : op == 11 ? s[n - 2] - s[n - 1]
                   : op == 12 ? (s[n - 1] != 0 ? s[n - 2] / s[n - 1] : 0)
                   : op == 15 ? (float)(s[n - 2] == s[n - 1])
                              : s[n - 2] * s[n - 1];
        c->n--;
        return true;
    case 5:
    case 9:
    case 14:
    case 26:
        if (n < 1)
            return false;
        s[n - 1] = op == 5 ? (float)(s[n - 1] == 0) : op == 9 ? absf(s[n - 1]) : op == 14 ? -s[n - 1] : sqrtf_newton(s[n - 1]);
        return true;
    case 18:
        if (n < 1)
            return false;
        c->n--;
        return true;
    case 20:
    case 21: {
        int i = n >= 1 ? (int)s[n - 1] : -1;
        if (i < 0 || i >= 32 || (op == 20 && n < 2))
            return false;
        if (op == 20) {
            c->transient[i] = s[n - 2];
            c->n -= 2;
        } else {
            s[n - 1] = c->transient[i];
        }
        return true;
    }
    case 22:
        if (n < 4)
            return false;
        s[n - 4] = s[n - 2] <= s[n - 1] ? s[n - 4] : s[n - 3];
        c->n -= 3;
        return true;
    case 23:
        if (n >= STACK_SIZE)
            return false;
        s[c->n++] = 0.5f;
        return true;
    case 27:
        if (n < 1 || n >= STACK_SIZE)
            return false;
        s[n] = s[n - 1];
        c->n++;
        return true;
    case 28: {
        if (n < 2)
            return false;
        float t = s[n - 1];
        s[n - 1] = s[n - 2];
        s[n - 2] = t;
        return true;
    }
    case 29: {
        if (n < 2)
            return false;
        int i = (int)s[n - 1];
        if (i < 0)
            i = 0;
        if (i > n - 2)
            return false;
        s[n - 1] = s[n - 2 - i];
        return true;
    }
    case 30: {
        if (n < 2)
            return false;
        int count = (int)s[n - 2], shift = (int)s[n - 1];
        c->n -= 2;
        n = c->n;
        if (count < 0 || count > n)
            return false;
        if (count < 2)
            return true;
        float *base = s + n - count, turned[STACK_SIZE];
        shift %= count;
        if (shift < 0)
            shift += count;
        for (int i = 0; i < count; i++)
            turned[(i + shift) % count] = base[i];
        for (int i = 0; i < count; i++)
            base[i] = turned[i];
        return true;
    }
    default:
        c->n = 0;
        return true;
    }
}

static unsigned subr_bias(uint32_t count)
{
    return count < 1240 ? 107 : count < 33900 ? 1131 : 32768;
}

static bool run(Charstring *c, MimeTtfTable code, unsigned depth)
{
    float *s = c->stack;
    uint64_t i = 0;
    while (i < code.size) {
        unsigned b = code.data[i++];
        if (b >= 32 || b == 28) {
            float value;
            if (b == 28) {
                value = (float)(int16_t)be(code, i, 2);
                i += 2;
            } else if (b <= 246) {
                value = (float)((int)b - 139);
            } else if (b <= 250) {
                value = (float)((int)(b - 247) * 256 + u8(code, i++) + 108);
            } else if (b <= 254) {
                value = (float)(-(int)(b - 251) * 256 - u8(code, i++) - 108);
            } else {
                value = (float)(int32_t)be(code, i, 4) / 65536.0f;
                i += 4;
            }
            if (i > code.size || c->n >= STACK_SIZE)
                return false;
            s[c->n++] = value;
            continue;
        }
        if (++c->operators > MAX_OPERATORS)
            return false;
        int n = c->n, k = 0;
        switch (b) {
        case 1:
        case 3:
        case 18:
        case 23:
            take_width(c, n & 1);
            c->stems += (uint32_t)c->n / 2;
            c->n = 0;
            break;
        case 19:
        case 20:
            /* the operands left before a mask are vertical stems. the mask has a bit a stem. */
            take_width(c, n & 1);
            c->stems += (uint32_t)c->n / 2;
            c->n = 0;
            i += (c->stems + 7) / 8;
            if (i > code.size)
                return false;
            break;
        case 21:
            take_width(c, n > 2);
            if (c->n < 2)
                return false;
            move(c, s[c->n - 2], s[c->n - 1]);
            c->n = 0;
            break;
        case 22:
        case 4:
            take_width(c, n > 1);
            if (c->n < 1)
                return false;
            move(c, b == 22 ? s[c->n - 1] : 0, b == 22 ? 0 : s[c->n - 1]);
            c->n = 0;
            break;
        case 5:
            for (; k + 1 < n; k += 2)
                if (!line(c, s[k], s[k + 1]))
                    return false;
            c->n = 0;
            break;
        case 6:
        case 7:
            for (bool across = b == 6; k < n; k++, across = !across)
                if (!line(c, across ? s[k] : 0, across ? 0 : s[k]))
                    return false;
            c->n = 0;
            break;
        case 8:
            for (; k + 5 < n; k += 6)
                if (!curve(c, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]))
                    return false;
            c->n = 0;
            break;
        case 24:
            for (; k + 7 < n; k += 6)
                if (!curve(c, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]))
                    return false;
            if (k + 1 < n && !line(c, s[k], s[k + 1]))
                return false;
            c->n = 0;
            break;
        case 25:
            for (; k + 7 < n; k += 2)
                if (!line(c, s[k], s[k + 1]))
                    return false;
            if (k + 5 < n && !curve(c, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]))
                return false;
            c->n = 0;
            break;
        case 26:
        case 27: {
            /* curves that start and end along one axis, the first may leave it by one operand. */
            float off = 0;
            if (n & 1)
                off = s[k++];
            for (; k + 3 < n; k += 4, off = 0)
                if (b == 27 ? !curve(c, s[k], off, s[k + 1], s[k + 2], s[k + 3], 0)
                            : !curve(c, off, s[k], s[k + 1], s[k + 2], 0, s[k + 3]))
                    return false;
            c->n = 0;
            break;
        }
        case 30:
        case 31:
            /* curves that start along one axis and end along the other, in turn. the last may end off its axis. */
            for (bool across = b == 31; k + 3 < n; k += 4, across = !across) {
                float last = n - k == 5 ? s[k + 4] : 0;
                if (across ? !curve(c, s[k], 0, s[k + 1], s[k + 2], last, s[k + 3])
                           : !curve(c, 0, s[k], s[k + 1], s[k + 2], s[k + 3], last))
                    return false;
            }
            c->n = 0;
            break;
        case 10:
        case 29: {
            MimeTtfTable index = b == 10 ? c->subrs : c->font->cff_gsubrs, body;
            if (n < 1 || depth >= MAX_SUBR_DEPTH)
                return false;
            int number = (int)s[--c->n] + (int)subr_bias(index_count(index));
            if (number < 0 || !index_get(index, (uint32_t)number, &body) || !run(c, body, depth + 1))
                return false;
            if (c->done)
                return true;
            break;
        }
        case 11:
            return true;
        case 14:
            take_width(c, n == 1 || n == 5);
            c->done = true;
            return true;
        case 12:
            if (i >= code.size || !escape(c, code.data[i++]))
                return false;
            break;
        case 15:
        case 16:
            /* the variation operators of CFF2. */
            return false;
        default:
            c->n = 0;
            break;
        }
    }
    return true;
}

bool mime_cff_walk(const MimeTtfFont *font, uint16_t glyph, const MimeTtfSink *sink)
{
    MimeTtfTable code, dict;
    if (!index_get(font->cff_charstrings, glyph, &code))
        return false;
    Charstring c = {};
    c.font = font;
    c.sink = sink;
    c.subrs = font->cff_subrs;
    if (font->cff_fdarray.size) {
        uint32_t fd;
        int32_t v[2];
        if (!glyph_font_dict(font, glyph, &fd) || !index_get(font->cff_fdarray, fd, &dict))
            return false;
        if (dict_get(dict, 18, v, 2) == 2)
            c.subrs = private_subrs(font->cff, v[0], v[1]);
    }
    bool ok = run(&c, code, 0);
    close_contour(&c);
    return ok;
}
