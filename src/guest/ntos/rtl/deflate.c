#include "compress.h"

/*
 * deflate of rfc 1951, raw or in the zlib wrapper of rfc 1950. the compressor writes blocks of the fixed codes, or
 * stored blocks where those would come out larger, its copies kept within each block.
 */
#define DEFLATE_BLOCK 65535
#define DEFLATE_WINDOW 32768
#define DEFLATE_HASH_BITS 14
#define DEFLATE_MAX_MATCH 258

static const USHORT length_base[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                       31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const UCHAR length_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                       2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const USHORT distance_base[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                         193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const UCHAR distance_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                         6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

typedef struct {
    const UCHAR *In, *End;
    ULONG Bits;
    ULONG Count;
    BOOLEAN Short;
} INFLATE_READER;

static ULONG need(INFLATE_READER *r, ULONG n)
{
    while (r->Count < n) {
        if (r->In >= r->End) {
            r->Short = TRUE;
            return 0;
        }
        r->Bits |= (ULONG)*r->In++ << r->Count;
        r->Count += 8;
    }
    ULONG v = r->Bits & ((1u << n) - 1);
    r->Bits >>= n;
    r->Count -= n;
    return v;
}

typedef struct {
    USHORT Count[16];
    USHORT Symbols[288];
} INFLATE_CODE;

/* canonical codes from lengths; an over-subscribed set is an error, an incomplete one only when it has two codes. */
static BOOLEAN build(INFLATE_CODE *c, const UCHAR *lengths, ULONG n)
{
    USHORT offsets[16];
    memset(c->Count, 0, sizeof(c->Count));
    for (ULONG i = 0; i < n; i++)
        c->Count[lengths[i]]++;
    if (c->Count[0] == n)
        return TRUE;
    LONG left = 1;
    for (int bits = 1; bits < 16; bits++) {
        left = left * 2 - c->Count[bits];
        if (left < 0)
            return FALSE;
    }
    if (left > 0 && n - c->Count[0] != 1)
        return FALSE;
    offsets[1] = 0;
    for (int bits = 1; bits < 15; bits++)
        offsets[bits + 1] = offsets[bits] + c->Count[bits];
    for (ULONG i = 0; i < n; i++)
        if (lengths[i])
            c->Symbols[offsets[lengths[i]]++] = (USHORT)i;
    return TRUE;
}

static LONG decode(INFLATE_READER *r, const INFLATE_CODE *c)
{
    LONG code = 0, first = 0, index = 0;
    for (int bits = 1; bits < 16; bits++) {
        code |= (LONG)need(r, 1);
        if (r->Short)
            return -1;
        LONG count = c->Count[bits];
        if (code - count < first)
            return c->Symbols[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -2;
}

typedef enum { INFLATE_DONE, INFLATE_SHORT, INFLATE_FULL, INFLATE_BAD } INFLATE_RESULT;

static INFLATE_RESULT codes(INFLATE_READER *r, UCHAR *start, UCHAR **p, UCHAR *end, const INFLATE_CODE *lit,
                            const INFLATE_CODE *dist)
{
    for (;;) {
        LONG symbol = decode(r, lit);
        if (symbol == -1)
            return INFLATE_SHORT;
        if (symbol < 0)
            return INFLATE_BAD;
        if (symbol < 256) {
            if (*p >= end)
                return INFLATE_FULL;
            *(*p)++ = (UCHAR)symbol;
            continue;
        }
        if (symbol == 256)
            return INFLATE_DONE;
        symbol -= 257;
        if (symbol >= 29)
            return INFLATE_BAD;
        ULONG length = length_base[symbol] + need(r, length_extra[symbol]);
        LONG d = decode(r, dist);
        if (r->Short || d == -1)
            return INFLATE_SHORT;
        if (d < 0 || d >= 30)
            return INFLATE_BAD;
        ULONG distance = distance_base[d] + need(r, distance_extra[d]);
        if (r->Short)
            return INFLATE_SHORT;
        if (distance > (ULONG)(*p - start))
            return INFLATE_BAD;
        for (ULONG i = 0; i < length; i++) {
            if (*p >= end)
                return INFLATE_FULL;
            **p = (*p)[-(LONG_PTR)distance];
            (*p)++;
        }
    }
}

static const UCHAR code_length_order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

static INFLATE_RESULT dynamic(INFLATE_READER *r, UCHAR *start, UCHAR **p, UCHAR *end)
{
    UCHAR lengths[320];
    INFLATE_CODE lit, dist;
    ULONG nlen = need(r, 5) + 257, ndist = need(r, 5) + 1, ncode = need(r, 4) + 4;
    if (r->Short)
        return INFLATE_SHORT;
    if (nlen > 286 || ndist > 30)
        return INFLATE_BAD;
    memset(lengths, 0, 19);
    for (ULONG i = 0; i < ncode; i++)
        lengths[code_length_order[i]] = (UCHAR)need(r, 3);
    if (r->Short)
        return INFLATE_SHORT;
    if (!build(&lit, lengths, 19))
        return INFLATE_BAD;
    for (ULONG i = 0; i < nlen + ndist;) {
        LONG symbol = decode(r, &lit);
        if (symbol == -1)
            return INFLATE_SHORT;
        if (symbol < 0)
            return INFLATE_BAD;
        if (symbol < 16) {
            lengths[i++] = (UCHAR)symbol;
            continue;
        }
        UCHAR repeat = 0;
        ULONG times;
        if (symbol == 16) {
            if (!i)
                return INFLATE_BAD;
            repeat = lengths[i - 1];
            times = 3 + need(r, 2);
        } else if (symbol == 17) {
            times = 3 + need(r, 3);
        } else {
            times = 11 + need(r, 7);
        }
        if (r->Short)
            return INFLATE_SHORT;
        if (i + times > nlen + ndist)
            return INFLATE_BAD;
        while (times--)
            lengths[i++] = repeat;
    }
    if (!lengths[256])
        return INFLATE_BAD;
    if (!build(&lit, lengths, nlen) || !build(&dist, lengths + nlen, ndist))
        return INFLATE_BAD;
    return codes(r, start, p, end, &lit, &dist);
}

static void fixed_lengths(UCHAR *lengths)
{
    for (int i = 0; i < 288; i++)
        lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    for (int i = 0; i < 32; i++)
        lengths[288 + i] = 5;
}

static INFLATE_RESULT inflate_raw(INFLATE_READER *r, UCHAR *start, UCHAR **p, UCHAR *end)
{
    for (;;) {
        ULONG last = need(r, 1), type = need(r, 2);
        if (r->Short)
            return INFLATE_SHORT;
        INFLATE_RESULT result;
        if (type == 0) {
            r->Bits = 0;
            r->Count = 0;
            if (r->End - r->In < 4)
                return INFLATE_SHORT;
            ULONG n = r->In[0] | r->In[1] << 8, check = r->In[2] | r->In[3] << 8;
            r->In += 4;
            if (n != (~check & 0xFFFF))
                return INFLATE_BAD;
            ULONG room = (ULONG)(end - *p), have = (ULONG)(r->End - r->In);
            ULONG take = n < room ? n : room;
            take = take < have ? take : have;
            memcpy(*p, r->In, take);
            *p += take;
            r->In += take;
            if (take < n)
                return take == room ? INFLATE_FULL : INFLATE_SHORT;
            result = INFLATE_DONE;
        } else if (type == 1) {
            UCHAR lengths[320];
            INFLATE_CODE lit, dist;
            fixed_lengths(lengths);
            build(&lit, lengths, 288);
            build(&dist, lengths + 288, 32);
            result = codes(r, start, p, end, &lit, &dist);
        } else if (type == 2) {
            result = dynamic(r, start, p, end);
        } else {
            return INFLATE_BAD;
        }
        if (result != INFLATE_DONE)
            return result;
        if (last)
            return INFLATE_DONE;
    }
}

/* as windows maps zlib's answers: a data error is an invalid parameter, a stream that cannot finish a buffer too small. */
static NTSTATUS inflate_status(INFLATE_RESULT result)
{
    return result == INFLATE_DONE ? STATUS_SUCCESS : result == INFLATE_BAD ? STATUS_INVALID_PARAMETER : STATUS_BUFFER_TOO_SMALL;
}

NTSTATUS RtlpDecompressDeflateRaw(UCHAR *out, ULONG out_size, const UCHAR *in, ULONG in_size, ULONG *final,
                                  PVOID workspace)
{
    INFLATE_READER r = {.In = in, .End = in + in_size};
    UCHAR *p = out;
    INFLATE_RESULT result = inflate_raw(&r, out, &p, out + out_size);
    NTSTATUS status = inflate_status(result);
    if (NT_SUCCESS(status))
        *final = (ULONG)(p - out);
    return status;
}

static ULONG adler32(const UCHAR *data, ULONG n)
{
    ULONG a = 1, b = 0;
    while (n) {
        ULONG run = n < 5552 ? n : 5552;
        n -= run;
        while (run--) {
            a += *data++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return b << 16 | a;
}

NTSTATUS RtlpDecompressDeflateZlib(UCHAR *out, ULONG out_size, const UCHAR *in, ULONG in_size, ULONG *final,
                                   PVOID workspace)
{
    if (in_size < 2)
        return STATUS_BUFFER_TOO_SMALL;
    if ((in[0] & 15) != 8 || (in[0] >> 4) > 7 || (in[0] << 8 | in[1]) % 31 || (in[1] & 0x20))
        return STATUS_INVALID_PARAMETER;
    INFLATE_READER r = {.In = in + 2, .End = in + in_size};
    UCHAR *p = out;
    INFLATE_RESULT result = inflate_raw(&r, out, &p, out + out_size);
    if (result == INFLATE_DONE) {
        r.Bits = 0;
        r.Count = 0;
        if (r.End - r.In < 4)
            return STATUS_BUFFER_TOO_SMALL;
        ULONG check = (ULONG)r.In[0] << 24 | r.In[1] << 16 | r.In[2] << 8 | r.In[3];
        if (check != adler32(out, (ULONG)(p - out)))
            return STATUS_INVALID_PARAMETER;
    }
    NTSTATUS status = inflate_status(result);
    if (NT_SUCCESS(status))
        *final = (ULONG)(p - out);
    return status;
}

typedef struct {
    UCHAR *Out, *End;
    ULONG64 Bits;
    ULONG Count;
    BOOLEAN Full;
} DEFLATE_WRITER;

static void put(DEFLATE_WRITER *w, ULONG value, ULONG n)
{
    w->Bits |= (ULONG64)value << w->Count;
    w->Count += n;
    while (w->Count >= 8) {
        if (w->Out >= w->End) {
            w->Full = TRUE;
            w->Count = 0;
            return;
        }
        *w->Out++ = (UCHAR)w->Bits;
        w->Bits >>= 8;
        w->Count -= 8;
    }
}

static void align(DEFLATE_WRITER *w)
{
    if (w->Count)
        put(w, 0, 8 - w->Count);
}

/* the codes are sent high bit first. */
static void put_code(DEFLATE_WRITER *w, ULONG code, ULONG n)
{
    ULONG reversed = 0;
    for (ULONG i = 0; i < n; i++)
        reversed |= ((code >> i) & 1) << (n - 1 - i);
    put(w, reversed, n);
}

static void put_literal(DEFLATE_WRITER *w, ULONG symbol)
{
    if (symbol < 144)
        put_code(w, 0x30 + symbol, 8);
    else if (symbol < 256)
        put_code(w, 0x190 + symbol - 144, 9);
    else if (symbol < 280)
        put_code(w, symbol - 256, 7);
    else
        put_code(w, 0xC0 + symbol - 280, 8);
}

static ULONG literal_cost(ULONG symbol)
{
    return symbol < 144 ? 8 : symbol < 256 ? 9 : symbol < 280 ? 7 : 8;
}

typedef struct {
    ULONG Head[1 << DEFLATE_HASH_BITS];
    USHORT Prev[DEFLATE_WINDOW];
} DEFLATE_MATCHER;

static ULONG deflate_hash(const UCHAR *p)
{
    return ((p[0] | p[1] << 8 | p[2] << 16) * 2654435761u) >> (32 - DEFLATE_HASH_BITS);
}

static void deflate_insert(DEFLATE_MATCHER *m, const UCHAR *in, ULONG position, ULONG end)
{
    if (position + 3 > end)
        return;
    ULONG h = deflate_hash(in + position), last = m->Head[h];
    m->Prev[position & (DEFLATE_WINDOW - 1)] =
        last && position + 1 - last < DEFLATE_WINDOW ? (USHORT)(position + 1 - last) : 0;
    m->Head[h] = position + 1;
}

static ULONG deflate_find(DEFLATE_MATCHER *m, const UCHAR *in, ULONG position, ULONG start, ULONG end, ULONG depth,
                          ULONG *distance)
{
    ULONG limit = end - position < DEFLATE_MAX_MATCH ? end - position : DEFLATE_MAX_MATCH, best = 0;
    if (limit < 3)
        return 0;
    ULONG candidate = m->Head[deflate_hash(in + position)];
    for (ULONG k = 0; candidate && k < depth; k++) {
        ULONG at = candidate - 1;
        if (at < start || position - at >= DEFLATE_WINDOW)
            break;
        ULONG n = 0;
        while (n < limit && in[at + n] == in[position + n])
            n++;
        if (n > best) {
            best = n;
            *distance = position - at;
            if (n == limit)
                break;
        }
        ULONG back = m->Prev[at & (DEFLATE_WINDOW - 1)];
        candidate = back ? candidate - back : 0;
    }
    return best >= 3 ? best : 0;
}

static ULONG find_index(const USHORT *base, ULONG count, ULONG value)
{
    ULONG i = 0;
    while (i + 1 < count && base[i + 1] <= value)
        i++;
    return i;
}

/* one pass over a block: its cost in bits under the fixed codes without a writer, the block itself with one. */
static ULONG64 deflate_pass(DEFLATE_MATCHER *m, const UCHAR *in, ULONG start, ULONG end, ULONG depth,
                            DEFLATE_WRITER *w)
{
    memset(m->Head, 0, sizeof(m->Head));
    ULONG64 cost = 0;
    for (ULONG position = start; position < end;) {
        ULONG distance = 0, length = deflate_find(m, in, position, start, end, depth, &distance);
        if (!length) {
            if (w)
                put_literal(w, in[position]);
            cost += literal_cost(in[position]);
            deflate_insert(m, in, position++, end);
            continue;
        }
        ULONG li = length == DEFLATE_MAX_MATCH ? 28 : find_index(length_base, 28, length);
        ULONG di = find_index(distance_base, 30, distance);
        if (w) {
            put_literal(w, 257 + li);
            put(w, length - length_base[li], length_extra[li]);
            put_code(w, di, 5);
            put(w, distance - distance_base[di], distance_extra[di]);
        }
        cost += literal_cost(257 + li) + length_extra[li] + 5 + distance_extra[di];
        for (ULONG i = 0; i < length; i++)
            deflate_insert(m, in, position + i, end);
        position += length;
    }
    if (w)
        put_literal(w, 256);
    return cost + 7;
}

static NTSTATUS deflate_raw(USHORT engine, const UCHAR *in, ULONG in_size, DEFLATE_WRITER *w, PVOID workspace)
{
    if (engine & 0xFEFF)
        return STATUS_NOT_SUPPORTED;
    DEFLATE_MATCHER *m = workspace;
    ULONG depth = engine ? 1024 : 8, start = 0;
    do {
        ULONG end = in_size - start > DEFLATE_BLOCK ? start + DEFLATE_BLOCK : in_size;
        ULONG last = end == in_size;
        ULONG64 cost = deflate_pass(m, in, start, end, depth, nullptr);
        ULONG64 stored = 3 + 7 + 32 + 8ull * (end - start);
        put(w, last, 1);
        if (cost + 3 <= stored) {
            put(w, 1, 2);
            deflate_pass(m, in, start, end, depth, w);
        } else {
            put(w, 0, 2);
            align(w);
            ULONG n = end - start;
            put(w, n, 16);
            put(w, ~n & 0xFFFF, 16);
            for (ULONG i = start; i < end && !w->Full; i++)
                put(w, in[i], 8);
        }
        if (w->Full)
            return STATUS_BUFFER_TOO_SMALL;
        start = end;
    } while (start < in_size);
    align(w);
    return w->Full ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

NTSTATUS RtlpCompressDeflateRaw(USHORT engine, const UCHAR *in, ULONG in_size, UCHAR *out, ULONG out_size,
                                ULONG *final, PVOID workspace)
{
    DEFLATE_WRITER w = {.Out = out, .End = out + out_size};
    NTSTATUS status = deflate_raw(engine, in, in_size, &w, workspace);
    if (NT_SUCCESS(status))
        *final = (ULONG)(w.Out - out);
    return status;
}

/* the zlib header says the fastest or the best compression, as the engine chose. */
NTSTATUS RtlpCompressDeflateZlib(USHORT engine, const UCHAR *in, ULONG in_size, UCHAR *out, ULONG out_size,
                                 ULONG *final, PVOID workspace)
{
    if (engine & 0xFEFF)
        return STATUS_NOT_SUPPORTED;
    DEFLATE_WRITER w = {.Out = out, .End = out + out_size};
    put(&w, 0x78, 8);
    put(&w, engine ? 0xDA : 0x01, 8);
    NTSTATUS status = deflate_raw(engine, in, in_size, &w, workspace);
    if (!NT_SUCCESS(status))
        return status;
    ULONG check = adler32(in, in_size);
    for (int i = 3; i >= 0; i--)
        put(&w, (check >> (8 * i)) & 0xFF, 8);
    if (w.Full)
        return STATUS_BUFFER_TOO_SMALL;
    *final = (ULONG)(w.Out - out);
    return STATUS_SUCCESS;
}
