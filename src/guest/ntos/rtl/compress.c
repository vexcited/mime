#include "compress.h"

/*
 * the compression formats of the rtl, by the low byte of the format and engine: 2 lznt1, 3 xpress, 4 xpress with
 * huffman codes, 5 xp10, 6 lz4, 7 raw deflate, 8 zlib. xp10 is not implemented. the compressors are mime's own, so
 * their output decodes the same but is not byte for byte what windows writes.
 */
#define FORMAT_LZNT1 2
#define FORMAT_XP10 5
#define FORMAT_LAST 8

typedef struct {
    RTLP_COMPRESS Compress;
    RTLP_DECOMPRESS Decompress;
    ULONG Workspace[2][2];
} FORMAT;

static const FORMAT formats[FORMAT_LAST + 1] = {
    [2] = {RtlpCompressLznt1, RtlpDecompressLznt1, {{65568, 4096}, {32, 4096}}},
    [3] = {RtlpCompressXpress, RtlpDecompressXpress, {{61223, 0}, {393223, 0}}},
    [4] = {RtlpCompressXpressHuff, RtlpDecompressXpressHuff, {{166495, 5161}, {1415999, 5161}}},
    [5] = {nullptr, nullptr, {{33629472, 38488}, {33629472, 38488}}},
    [6] = {RtlpCompressLz4, RtlpDecompressLz4, {{16416, 0}, {262200, 0}}},
    [7] = {RtlpCompressDeflateRaw, RtlpDecompressDeflateRaw, {{268268, 9072}, {268268, 9072}}},
    [8] = {RtlpCompressDeflateZlib, RtlpDecompressDeflateZlib, {{268268, 9072}, {268268, 9072}}},
};

static NTSTATUS format_of(USHORT format_and_engine, const FORMAT **format)
{
    UCHAR f = (UCHAR)format_and_engine;
    if (f < FORMAT_LZNT1)
        return STATUS_INVALID_PARAMETER;
    if (f > FORMAT_LAST || f == FORMAT_XP10)
        return STATUS_UNSUPPORTED_COMPRESSION_;
    *format = &formats[f];
    return STATUS_SUCCESS;
}

/* deflate takes any engine for the sizes; the others know the standard and maximum engines only. */
NTSTATUS NTAPI RtlGetCompressionWorkSpaceSize(USHORT format_and_engine, PULONG buffer_size, PULONG fragment_size)
{
    const FORMAT *format = &formats[FORMAT_XP10];
    NTSTATUS status = (UCHAR)format_and_engine == FORMAT_XP10 ? STATUS_SUCCESS : format_of(format_and_engine, &format);
    if (!NT_SUCCESS(status))
        return status;
    USHORT engine = format_and_engine & 0xFF00;
    if (engine && engine != COMPRESSION_ENGINE_MAXIMUM_ && (UCHAR)format_and_engine < 7)
        return STATUS_NOT_SUPPORTED;
    *buffer_size = format->Workspace[engine != 0][0];
    *fragment_size = format->Workspace[engine != 0][1];
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlCompressBuffer(USHORT format_and_engine, PUCHAR in, ULONG in_size, PUCHAR out, ULONG out_size,
                                 ULONG chunk_size, PULONG final, PVOID workspace)
{
    const FORMAT *format;
    NTSTATUS status = format_of(format_and_engine, &format);
    if (!NT_SUCCESS(status))
        return status;
    return format->Compress(format_and_engine & 0xFF00, in, in_size, out, out_size, final, workspace);
}

NTSTATUS NTAPI RtlDecompressBufferEx2(USHORT format_and_engine, PUCHAR out, ULONG out_size, PUCHAR in, ULONG in_size,
                                      ULONG chunk_size, PULONG final, PVOID workspace)
{
    const FORMAT *format;
    NTSTATUS status = format_of(format_and_engine, &format);
    if (!NT_SUCCESS(status))
        return status;
    return format->Decompress(out, out_size, in, in_size, final, workspace);
}

NTSTATUS NTAPI RtlDecompressBufferEx(USHORT format_and_engine, PUCHAR out, ULONG out_size, PUCHAR in, ULONG in_size,
                                     PULONG final, PVOID workspace)
{
    return RtlDecompressBufferEx2(format_and_engine, out, out_size, in, in_size, 0, final, workspace);
}

NTSTATUS NTAPI RtlDecompressBuffer(USHORT format_and_engine, PUCHAR out, ULONG out_size, PUCHAR in, ULONG in_size,
                                   PULONG final)
{
    return RtlDecompressBufferEx2(format_and_engine, out, out_size, in, in_size, 0, final, nullptr);
}

/* lznt1: chunks of 4096 bytes, each behind a header of its size, its signature 3 and whether it is compressed. */
#define LZNT1_CHUNK 4096
#define LZNT1_STORED_HEADER 0x3FFF
#define LZNT1_HASH_SIZE 4096

static USHORT read16(const UCHAR *p)
{
    return (USHORT)(p[0] | p[1] << 8);
}

static void write16(UCHAR *p, USHORT v)
{
    p[0] = (UCHAR)v;
    p[1] = (UCHAR)(v >> 8);
}

/* the bits of a copy token given to the displacement at a position in the chunk: 4 at first, up to 12. */
static ULONG lznt1_displacement_bits(ULONG position)
{
    ULONG bits = 4;
    while ((1u << bits) < position)
        bits++;
    return bits;
}

static ULONG lznt1_hash(const UCHAR *p)
{
    return ((p[0] << 8) ^ (p[1] << 4) ^ p[2]) & (LZNT1_HASH_SIZE - 1);
}

/* the longest earlier match within the reach of the position; the standard engine follows hash chains. */
static ULONG lznt1_match(const UCHAR *chunk, ULONG position, ULONG size, USHORT *head, USHORT *prev, ULONG *offset)
{
    ULONG bits = lznt1_displacement_bits(position);
    ULONG reach = 1u << bits, longest_allowed = (1u << (16 - bits)) + 2;
    ULONG left = size - position, limit = left < longest_allowed ? left : longest_allowed;
    ULONG best = 0;
    if (limit < 3)
        return 0;
    const UCHAR *here = chunk + position;
    if (head) {
        ULONG candidate = head[lznt1_hash(here)];
        for (int depth = 0; candidate && depth < 16; depth++) {
            ULONG at = candidate - 1;
            if (position - at > reach)
                break;
            ULONG n = 0;
            while (n < limit && chunk[at + n] == here[n])
                n++;
            if (n > best) {
                best = n;
                *offset = position - at;
                if (n == limit)
                    break;
            }
            candidate = prev[at];
        }
    } else {
        ULONG first = position > reach ? position - reach : 0;
        for (ULONG at = position; at-- > first;) {
            ULONG n = 0;
            while (n < limit && chunk[at + n] == here[n])
                n++;
            if (n > best) {
                best = n;
                *offset = position - at;
                if (n == limit)
                    break;
            }
        }
    }
    return best >= 3 ? best : 0;
}

static void lznt1_insert(const UCHAR *chunk, ULONG position, ULONG size, USHORT *head, USHORT *prev)
{
    if (!head || position + 3 > size)
        return;
    ULONG h = lznt1_hash(chunk + position);
    prev[position] = head[h];
    head[h] = (USHORT)(position + 1);
}

/* one chunk: compressed if that fits in fewer bytes than storing it, stored otherwise. */
static NTSTATUS lznt1_compress_chunk(const UCHAR *chunk, ULONG size, UCHAR *out, UCHAR *out_end, ULONG *written,
                                     USHORT *head, USHORT *prev)
{
    BOOLEAN zeros = TRUE;
    for (ULONG i = 0; i < size && zeros; i++)
        zeros = !chunk[i];
    if (head)
        memset(head, 0, LZNT1_HASH_SIZE * sizeof(USHORT));
    UCHAR *limit = out + LZNT1_CHUNK + 2 - 1 < out_end ? out + LZNT1_CHUNK + 2 - 1 : out_end;
    UCHAR *p = out + 2;
    ULONG position = 0;
    BOOLEAN fits = TRUE;
    while (position < size && fits) {
        if (p >= limit) {
            fits = FALSE;
            break;
        }
        UCHAR *flags = p++;
        *flags = 0;
        for (int bit = 0; bit < 8 && position < size; bit++) {
            ULONG offset = 0, length = lznt1_match(chunk, position, size, head, prev, &offset);
            if (length) {
                if (p + 2 > limit) {
                    fits = FALSE;
                    break;
                }
                ULONG bits = lznt1_displacement_bits(position);
                write16(p, (USHORT)((offset - 1) << (16 - bits) | (length - 3)));
                p += 2;
                *flags |= (UCHAR)(1 << bit);
                for (ULONG i = 0; i < length; i++)
                    lznt1_insert(chunk, position + i, size, head, prev);
                position += length;
            } else {
                if (p + 1 > limit) {
                    fits = FALSE;
                    break;
                }
                *p++ = chunk[position];
                lznt1_insert(chunk, position, size, head, prev);
                position++;
            }
        }
    }
    if (fits) {
        ULONG total = (ULONG)(p - out);
        write16(out, (USHORT)(0xB000 | (total - 3)));
        *written = total;
    } else {
        if (out + size + 2 > out_end)
            return STATUS_BUFFER_TOO_SMALL;
        write16(out, (USHORT)(0x3000 | (size + 2 - 3)));
        memmove(out + 2, chunk, size);
        *written = size + 2;
    }
    return zeros ? STATUS_BUFFER_ALL_ZEROS_ : STATUS_SUCCESS;
}

/* the terminating zero header is written when there is room for it and not counted. */
NTSTATUS RtlpCompressLznt1(USHORT engine, const UCHAR *in, ULONG in_size, UCHAR *out, ULONG out_size, ULONG *final,
                           PVOID workspace)
{
    USHORT *head = nullptr, *prev = nullptr;
    if (!engine) {
        head = workspace;
        prev = head + LZNT1_HASH_SIZE;
    } else if (engine != COMPRESSION_ENGINE_MAXIMUM_) {
        return STATUS_NOT_SUPPORTED;
    }
    UCHAR *p = out, *end = out + out_size;
    BOOLEAN zeros = TRUE;
    for (ULONG at = 0; at < in_size; at += LZNT1_CHUNK) {
        ULONG size = in_size - at < LZNT1_CHUNK ? in_size - at : LZNT1_CHUNK, written = 0;
        NTSTATUS status = lznt1_compress_chunk(in + at, size, p, end, &written, head, prev);
        if (!NT_SUCCESS(status))
            return status;
        zeros = zeros && status == STATUS_BUFFER_ALL_ZEROS_;
        p += written;
    }
    if (p + 2 <= end)
        write16(p, 0);
    *final = (ULONG)(p - out);
    return zeros ? STATUS_BUFFER_ALL_ZEROS_ : STATUS_SUCCESS;
}

/* one compressed chunk into the output from its start; it stops at the end of the output, a copy across it fails. */
static NTSTATUS lznt1_decompress_chunk(UCHAR *out, UCHAR *out_end, const UCHAR *in, const UCHAR *in_end,
                                       ULONG *produced)
{
    UCHAR *p = out;
    while (in < in_end) {
        UCHAR flags = *in++;
        for (int bit = 0; bit < 8 && in < in_end; bit++, flags >>= 1) {
            if (p == out_end)
                goto done;
            if (!(flags & 1)) {
                *p++ = *in++;
                continue;
            }
            if (in + 2 > in_end)
                return STATUS_BAD_COMPRESSION_BUFFER_;
            ULONG token = read16(in), position = (ULONG)(p - out);
            in += 2;
            ULONG bits = lznt1_displacement_bits(position);
            ULONG displacement = (token >> (16 - bits)) + 1, length = (token & ((1u << (16 - bits)) - 1)) + 3;
            if (displacement > position || length > (ULONG)(out_end - p))
                return STATUS_BAD_COMPRESSION_BUFFER_;
            for (ULONG i = 0; i < length; i++, p++)
                *p = p[-(LONG_PTR)displacement];
        }
    }
done:
    *produced = (ULONG)(p - out);
    return STATUS_SUCCESS;
}

/*
 * a chunk that comes out short of 4096 bytes is followed by zeros when another chunk comes after it. a chunk that
 * fails leaves the size of the one before it as the final size.
 */
NTSTATUS RtlpDecompressLznt1(UCHAR *out, ULONG out_size, const UCHAR *in, ULONG in_size, ULONG *final,
                             PVOID workspace)
{
    UCHAR *p = out, *end = out + out_size;
    const UCHAR *in_end = in + in_size;
    if (in_size < 2)
        return STATUS_BAD_COMPRESSION_BUFFER_;
    USHORT header = read16(in);
    ULONG produced = 0;
    for (;;) {
        ULONG total = (header & 0xFFF) + 3;
        if (total > (ULONG)(in_end - in))
            return STATUS_BAD_COMPRESSION_BUFFER_;
        if (!(header & 0x8000)) {
            produced = total - 2;
            if (produced > (ULONG)(end - p))
                produced = (ULONG)(end - p);
            memmove(p, in + 2, produced);
        } else {
            NTSTATUS status = lznt1_decompress_chunk(p, end, in + 2, in + total, &produced);
            if (!NT_SUCCESS(status)) {
                *final = produced;
                return status;
            }
        }
        in += total;
        p += produced;
        if (p == end || in_end - in < 2 || !(header = read16(in)))
            break;
        if (produced < LZNT1_CHUNK) {
            ULONG pad = LZNT1_CHUNK - produced;
            if (pad >= (ULONG)(end - p))
                break;
            memset(p, 0, pad);
            p += pad;
        }
    }
    *final = (ULONG)(p - out);
    return STATUS_SUCCESS;
}

/* the part of the uncompressed data at an offset, decompressing only the chunks it lies in. */
NTSTATUS NTAPI RtlDecompressFragmentEx(USHORT format_and_engine, PUCHAR out, ULONG out_size, PUCHAR in, ULONG in_size,
                                       ULONG offset, ULONG chunk_size, PULONG final, PVOID workspace)
{
    const FORMAT *format;
    NTSTATUS status = format_of(format_and_engine, &format);
    if (!NT_SUCCESS(status))
        return status;
    if ((UCHAR)format_and_engine != FORMAT_LZNT1)
        return STATUS_UNSUPPORTED_COMPRESSION_;
    const UCHAR *in_end = in + in_size;
    UCHAR *p = out, *scratch = workspace;
    if (in_size < 2)
        return STATUS_BAD_COMPRESSION_BUFFER_;
    USHORT header = read16(in);
    while (offset >= LZNT1_CHUNK) {
        ULONG total = (header & 0xFFF) + 3;
        if (total > (ULONG)(in_end - in))
            return STATUS_BAD_COMPRESSION_BUFFER_;
        in += total;
        offset -= LZNT1_CHUNK;
        if (in_end - in < 2 || !(header = read16(in))) {
            *final = 0;
            return STATUS_SUCCESS;
        }
    }
    while (out_size) {
        ULONG total = (header & 0xFFF) + 3;
        if (total > (ULONG)(in_end - in))
            return STATUS_BAD_COMPRESSION_BUFFER_;
        ULONG want = LZNT1_CHUNK - offset < out_size ? LZNT1_CHUNK - offset : out_size, got = 0;
        if (!(header & 0x8000)) {
            if (want + 2 + offset > (ULONG)(in_end - in))
                return STATUS_BAD_COMPRESSION_BUFFER_;
            memmove(p, in + 2 + offset, want);
            got = want;
        } else if (!offset && want == LZNT1_CHUNK) {
            status = lznt1_decompress_chunk(p, p + LZNT1_CHUNK, in + 2, in + total, &got);
            if (!NT_SUCCESS(status)) {
                *final = got;
                return status;
            }
        } else {
            ULONG produced = 0;
            status = lznt1_decompress_chunk(scratch, scratch + LZNT1_CHUNK, in + 2, in + total, &produced);
            if (!NT_SUCCESS(status)) {
                *final = produced;
                return status;
            }
            if (produced - offset < want) {
                memmove(p, scratch + offset, produced - offset);
                p += produced - offset;
                break;
            }
            memmove(p, scratch + offset, want);
            got = want;
        }
        offset = 0;
        p += got;
        out_size -= got;
        in += total;
        if (!out_size || in_end - in < 2 || !(header = read16(in)))
            break;
    }
    *final = (ULONG)(p - out);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlDecompressFragment(USHORT format_and_engine, PUCHAR out, ULONG out_size, PUCHAR in, ULONG in_size,
                                     ULONG offset, PULONG final, PVOID workspace)
{
    return RtlDecompressFragmentEx(format_and_engine, out, out_size, in, in_size, offset, 0, final, workspace);
}

/*
 * the chunk at the cursor, moved past it. a stored chunk is described by its data, a chunk of zeros, compressed to
 * the six bytes of a zero and one copy, by a size of zero.
 */
static NTSTATUS lznt1_describe(PUCHAR *cursor, PUCHAR end, PUCHAR *chunk, PULONG size)
{
    *chunk = *cursor;
    *size = 0;
    if (*cursor > end - 4)
        return STATUS_NO_MORE_ENTRIES;
    USHORT header = read16(*cursor);
    if (!header)
        return STATUS_NO_MORE_ENTRIES;
    ULONG total = (header & 0xFFF) + 3;
    *size = total;
    if (*cursor + total > end || (header & 0x7000) != 0x3000)
        return STATUS_BAD_COMPRESSION_BUFFER_;
    *cursor += total;
    if (header & 0x8000) {
        if (total == 6 && (*chunk)[2] == 2 && (*chunk)[3] == 0)
            *size = 0;
    } else {
        if (total != LZNT1_CHUNK + 2) {
            *cursor -= total;
            return STATUS_BAD_COMPRESSION_BUFFER_;
        }
        *chunk += 2;
        *size -= 2;
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlDescribeChunk(USHORT format_and_engine, PUCHAR *cursor, PUCHAR end, PUCHAR *chunk, PULONG size)
{
    const FORMAT *format;
    NTSTATUS status = format_of(format_and_engine, &format);
    if (!NT_SUCCESS(status))
        return status;
    if ((UCHAR)format_and_engine != FORMAT_LZNT1)
        return STATUS_UNSUPPORTED_COMPRESSION_;
    return lznt1_describe(cursor, end, chunk, size);
}

/*
 * room for a chunk of the given size at the cursor, the chunks after it moved up: a stored chunk gets its header, a
 * chunk of zeros is written whole, and any other size is left for the caller to fill.
 */
NTSTATUS NTAPI RtlReserveChunk(USHORT format_and_engine, PUCHAR *cursor, PUCHAR end, PUCHAR *chunk, ULONG size)
{
    const FORMAT *format;
    NTSTATUS status = format_of(format_and_engine, &format);
    if (!NT_SUCCESS(status))
        return status;
    if ((UCHAR)format_and_engine != FORMAT_LZNT1)
        return STATUS_UNSUPPORTED_COMPRESSION_;
    PUCHAR start = *cursor, walk = start, rest = start, described;
    ULONG described_size;
    while (NT_SUCCESS(status = lznt1_describe(&walk, end, &described, &described_size)))
        if (rest == start)
            rest = walk;
    if (status != STATUS_NO_MORE_ENTRIES)
        return status;
    ULONG tail = (ULONG)(walk - rest) + 2;
    *chunk = start;
    if (start > end - size)
        return STATUS_BUFFER_TOO_SMALL;
    status = STATUS_BUFFER_TOO_SMALL;
    if (size == LZNT1_CHUNK) {
        size = LZNT1_CHUNK + 2;
        if (start + tail + size <= end) {
            memmove(start + size, rest, tail);
            write16(start, LZNT1_STORED_HEADER);
            *chunk += 2;
            status = STATUS_SUCCESS;
        }
    } else if (size) {
        if (start + size + tail <= end) {
            memmove(start + size, rest, tail);
            status = STATUS_SUCCESS;
        }
    } else {
        size = 6;
        if (start + tail + size <= end) {
            memmove(start + size, rest, tail);
            write16(start, 0xB003);
            write16(start + 2, 2);
            write16(start + 4, 0xFFC);
            status = STATUS_SUCCESS;
        }
    }
    *cursor = start + size;
    return status;
}

typedef struct {
    USHORT CompressionFormatAndEngine;
    UCHAR CompressionUnitShift;
    UCHAR ChunkShift;
    UCHAR ClusterShift;
    UCHAR Reserved;
    USHORT NumberOfChunks;
    ULONG CompressedChunkSizes[];
} COMPRESSED_DATA_INFO;

/*
 * each chunk compressed on its own, its size listed: zero for a chunk of zeros, the chunk size for one stored. the
 * whole must come out at most fifteen sixteenths of the input.
 */
NTSTATUS NTAPI RtlCompressChunks(PUCHAR in, ULONG in_size, PUCHAR out, ULONG out_size, COMPRESSED_DATA_INFO *info,
                                 ULONG info_length, PVOID workspace)
{
    ULONG chunk = 1u << info->ChunkShift, budget = in_size - (in_size >> 4);
    ULONG *sizes = info->CompressedChunkSizes;
    info->NumberOfChunks = 0;
    for (;;) {
        ULONG take = in_size < chunk ? in_size : chunk, written = 0;
        NTSTATUS status =
            RtlCompressBuffer(info->CompressionFormatAndEngine, in, take, out, budget, chunk, &written, workspace);
        if (status == STATUS_BUFFER_ALL_ZEROS_) {
            written = 0;
        } else if (!NT_SUCCESS(status)) {
            if (budget < chunk)
                return STATUS_BUFFER_TOO_SMALL;
            memmove(out, in, take);
            if (chunk > take)
                memset(out + take, 0, chunk - take);
            written = chunk;
        }
        *sizes++ = written;
        info->NumberOfChunks++;
        in += take;
        budget -= written;
        out += written;
        in_size -= take;
        if (!in_size)
            return STATUS_SUCCESS;
    }
}

/*
 * the chunks back into the output; the compressed data may end in a separate tail, so a chunk that straddles the two
 * is joined in the free end of the output first.
 */
NTSTATUS NTAPI RtlDecompressChunks(PUCHAR out, ULONG out_size, PUCHAR in, ULONG in_size, PUCHAR tail, ULONG tail_size,
                                   COMPRESSED_DATA_INFO *info)
{
    ULONG chunk = 1u << info->ChunkShift, left = out_size, chunks = info->NumberOfChunks;
    PUCHAR end = out + out_size;
    const ULONG *sizes = info->CompressedChunkSizes;
    ULONG zero_size = 0;
    if (end < out)
        return STATUS_INVALID_PARAMETER;
    for (;;) {
        ULONG take = left < chunk ? left : chunk;
        ULONG size = chunks ? *sizes : 0;
        if (chunks && size) {
            if (size == chunk) {
                if (take < in_size) {
                    memmove(out, in, take);
                } else {
                    if (!tail_size && take > in_size)
                        return STATUS_BAD_COMPRESSION_BUFFER_;
                    ULONG before = in_size;
                    memmove(out, in, in_size);
                    memmove(out + in_size, tail, take - in_size);
                    in_size += tail_size;
                    in = tail - before;
                    tail_size = 0;
                }
            } else {
                if (size > in_size) {
                    if (!tail_size)
                        return STATUS_BAD_COMPRESSION_BUFFER_;
                    PUCHAR joined = out + left - chunk;
                    if (joined < out || joined + in_size > end)
                        return STATUS_BAD_COMPRESSION_BUFFER_;
                    memmove(joined, in, in_size);
                    memmove(joined + in_size, tail, size - in_size);
                    in = joined;
                }
                ULONG got = 0;
                NTSTATUS status = RtlDecompressBuffer(info->CompressionFormatAndEngine, out, take, in, size, &got);
                if (!NT_SUCCESS(status))
                    return status;
                if (take > got)
                    memset(out + got, 0, take - got);
                if (size >= in_size) {
                    ULONG before = in_size;
                    in_size += tail_size;
                    in = tail - before;
                    tail_size = 0;
                }
            }
        } else {
            if (out + take > end)
                return STATUS_BAD_COMPRESSION_BUFFER_;
            memset(out, 0, take);
            if (!chunks) {
                chunks = 1;
                sizes = &zero_size;
                zero_size = 0;
            }
        }
        out += take;
        if (out > end || take > left)
            return STATUS_BAD_COMPRESSION_BUFFER_;
        ULONG used = *sizes;
        chunks--;
        in += used;
        in_size -= used;
        if (sizes != &zero_size)
            sizes++;
        left -= take;
        if (!left)
            return STATUS_SUCCESS;
    }
}
