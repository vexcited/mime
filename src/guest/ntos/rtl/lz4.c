#include "compress.h"

/*
 * lz4 blocks without a frame: sequences of a token, literals and a 16 bit offset, the last five bytes literals and no
 * copy starting in the last twelve. the standard engine keeps one position per hash, the maximum engine chains them.
 */
#define LZ4_MIN_MATCH 4
#define LZ4_LAST_LITERALS 5
#define LZ4_MATCH_LIMIT 12
#define LZ4_WINDOW 65535
#define LZ4_HASH_BITS 12
#define LZ4_HC_HASH_BITS 15

static ULONG lz4_read32(const UCHAR *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (ULONG)p[3] << 24;
}

static ULONG lz4_hash(const UCHAR *p, ULONG bits)
{
    return (lz4_read32(p) * 2654435761u) >> (32 - bits);
}

static BOOLEAN lz4_length(UCHAR **p, UCHAR *end, ULONG n)
{
    for (; n >= 255; n -= 255) {
        if (*p >= end)
            return FALSE;
        *(*p)++ = 255;
    }
    if (*p >= end)
        return FALSE;
    *(*p)++ = (UCHAR)n;
    return TRUE;
}

static BOOLEAN lz4_sequence(UCHAR **out, UCHAR *end, const UCHAR *literals, ULONG literal_count, ULONG offset,
                            ULONG length)
{
    UCHAR *p = *out;
    if (p >= end)
        return FALSE;
    UCHAR *token = p++;
    *token = (UCHAR)((literal_count < 15 ? literal_count : 15) << 4);
    if (literal_count >= 15 && !lz4_length(&p, end, literal_count - 15))
        return FALSE;
    if ((ULONG)(end - p) < literal_count)
        return FALSE;
    memcpy(p, literals, literal_count);
    p += literal_count;
    if (length) {
        if (end - p < 2)
            return FALSE;
        p[0] = (UCHAR)offset;
        p[1] = (UCHAR)(offset >> 8);
        p += 2;
        ULONG extra = length - LZ4_MIN_MATCH;
        *token |= (UCHAR)(extra < 15 ? extra : 15);
        if (extra >= 15 && !lz4_length(&p, end, extra - 15))
            return FALSE;
    }
    *out = p;
    return TRUE;
}

NTSTATUS RtlpCompressLz4(USHORT engine, const UCHAR *in, ULONG in_size, UCHAR *out, ULONG out_size, ULONG *final,
                         PVOID workspace)
{
    if (engine & 0xFEFF)
        return STATUS_NOT_SUPPORTED;
    if ((ULONG_PTR)workspace & 7)
        return STATUS_WORKSPACE_MISALIGNED_;
    BOOLEAN chained = engine != 0;
    ULONG bits = chained ? LZ4_HC_HASH_BITS : LZ4_HASH_BITS, depth = chained ? 256 : 1;
    ULONG *head = workspace;
    USHORT *prev = (USHORT *)(head + (1u << bits));
    memset(head, 0, sizeof(ULONG) << bits);
    UCHAR *p = out, *end = out + out_size;
    ULONG anchor = 0, position = 0;
    ULONG match_end = in_size > LZ4_MATCH_LIMIT ? in_size - LZ4_MATCH_LIMIT : 0;
    ULONG copy_end = in_size > LZ4_LAST_LITERALS ? in_size - LZ4_LAST_LITERALS : 0;
    while (in_size > LZ4_MATCH_LIMIT && position < match_end) {
        ULONG h = lz4_hash(in + position, bits), candidate = head[h], best = 0, offset = 0;
        for (ULONG k = 0; candidate && k < depth; k++) {
            ULONG at = candidate - 1;
            if (position - at > LZ4_WINDOW)
                break;
            ULONG n = 0;
            while (position + n < copy_end && in[at + n] == in[position + n])
                n++;
            if (n > best) {
                best = n;
                offset = position - at;
            }
            if (!chained)
                break;
            ULONG back = prev[at & 0xFFFF];
            candidate = back ? candidate - back : 0;
        }
        if (chained)
            prev[position & 0xFFFF] = head[h] && position + 1 - head[h] <= 0xFFFF ? (USHORT)(position + 1 - head[h]) : 0;
        head[h] = position + 1;
        if (best < LZ4_MIN_MATCH) {
            position++;
            continue;
        }
        if (!lz4_sequence(&p, end, in + anchor, position - anchor, offset, best))
            return STATUS_BUFFER_TOO_SMALL;
        for (ULONG i = 1; i < best && position + i < match_end; i++) {
            ULONG hi = lz4_hash(in + position + i, bits);
            if (chained)
                prev[(position + i) & 0xFFFF] =
                    head[hi] && position + i + 1 - head[hi] <= 0xFFFF ? (USHORT)(position + i + 1 - head[hi]) : 0;
            head[hi] = position + i + 1;
        }
        position += best;
        anchor = position;
    }
    if (!lz4_sequence(&p, end, in + anchor, in_size - anchor, 0, 0))
        return STATUS_BUFFER_TOO_SMALL;
    *final = (ULONG)(p - out);
    return STATUS_SUCCESS;
}

/* the bytes of a length past 15, each 255 but the last; they must leave the given room before the end. */
static BOOLEAN lz4_read_length(const UCHAR **in, const UCHAR *end, ULONG room, ULONG *n)
{
    UCHAR b;
    if (end - *in < (LONG_PTR)room)
        return FALSE;
    do {
        b = *(*in)++;
        if (end - *in < (LONG_PTR)room || *n + b < *n)
            return FALSE;
        *n += b;
    } while (b == 255);
    return TRUE;
}

/*
 * an empty output takes only the single zero token. literals that reach into the last 12 bytes of the output or the
 * last 8 of the input end the data and must end the input exactly; a copy must end 5 bytes before the end of the
 * output. every failure is a buffer too small, as windows answers.
 */
NTSTATUS RtlpDecompressLz4(UCHAR *out, ULONG out_size, const UCHAR *in, ULONG in_size, ULONG *final, PVOID workspace)
{
    if (!in || (LONG)out_size < 0)
        return STATUS_BUFFER_TOO_SMALL;
    if (!out_size) {
        if (in_size != 1 || *in)
            return STATUS_BUFFER_TOO_SMALL;
        *final = 0;
        return STATUS_SUCCESS;
    }
    if (!in_size)
        return STATUS_BUFFER_TOO_SMALL;
    const UCHAR *in_end = in + in_size;
    UCHAR *p = out, *end = out + out_size;
    for (;;) {
        if (in >= in_end)
            return STATUS_BUFFER_TOO_SMALL;
        UCHAR token = *in++;
        ULONG literals = token >> 4;
        if (literals == 15 && !lz4_read_length(&in, in_end, 15, &literals))
            return STATUS_BUFFER_TOO_SMALL;
        if ((ULONG64)(end - p) < (ULONG64)literals + 12 || (ULONG64)(in_end - in) < (ULONG64)literals + 8) {
            if (literals != (ULONG)(in_end - in) || literals > (ULONG)(end - p))
                return STATUS_BUFFER_TOO_SMALL;
            memcpy(p, in, literals);
            p += literals;
            break;
        }
        memcpy(p, in, literals);
        p += literals;
        in += literals;
        ULONG offset = in[0] | in[1] << 8, length = token & 15;
        in += 2;
        if (length == 15 && !lz4_read_length(&in, in_end, 4, &length))
            return STATUS_BUFFER_TOO_SMALL;
        length += LZ4_MIN_MATCH;
        if (offset > (ULONG)(p - out) || (ULONG64)(end - p) < (ULONG64)length + LZ4_LAST_LITERALS)
            return STATUS_BUFFER_TOO_SMALL;
        for (ULONG i = 0; i < length; i++, p++)
            *p = p[-(LONG_PTR)offset];
    }
    *final = (ULONG)(p - out);
    return STATUS_SUCCESS;
}
