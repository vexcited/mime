#include "../ntos.h"

/*
 * every routine works on 32 bit words: a buffer of RTL_BITMAP_EX is the same bits on a little endian machine. edits
 * of a run touch whole bytes only, like windows, so bits of other bytes others change at the same time stay.
 */
typedef ULONG bmword [[gnu::may_alias]];

#define NOT_FOUND (~0ull)

static inline ULONG low_mask(ULONG64 n)
{
    return n >= 32 ? ~0u : (1u << n) - 1;
}

static inline ULONG word_of(const bmword *b, ULONG64 w, BOOLEAN value)
{
    return value ? b[w] : ~b[w];
}

static void fill_bits(void *buffer, ULONG64 start, ULONG64 count, BOOLEAN set)
{
    UCHAR *p = (UCHAR *)buffer + (start >> 3);
    ULONG shift = start & 7;
    if (!count)
        return;
    if (shift + count <= 8) {
        UCHAR m = (UCHAR)(((1u << count) - 1) << shift);
        *p = set ? *p | m : *p & ~m;
        return;
    }
    if (shift) {
        UCHAR m = (UCHAR)(0xFF << shift);
        *p = set ? *p | m : *p & ~m;
        p++;
        count -= 8 - shift;
    }
    memset(p, set ? 0xFF : 0, count >> 3);
    p += count >> 3;
    if (count & 7) {
        UCHAR m = (UCHAR)((1u << (count & 7)) - 1);
        *p = set ? *p | m : *p & ~m;
    }
}

static inline BOOLEAN test_bit(const void *buffer, ULONG64 index)
{
    return (((const UCHAR *)buffer)[index >> 3] >> (index & 7)) & 1;
}

static inline void edit_bit(void *buffer, ULONG64 index, BOOLEAN set)
{
    UCHAR *p = (UCHAR *)buffer + (index >> 3);
    *p = set ? *p | (UCHAR)(1u << (index & 7)) : *p & (UCHAR)~(1u << (index & 7));
}

/* the first index in [from, end) whose bit is value, or end. */
static ULONG64 scan_to(const bmword *b, ULONG64 from, ULONG64 end, BOOLEAN value)
{
    if (from >= end)
        return end;
    ULONG64 w = from >> 5, last = (end - 1) >> 5;
    ULONG m = word_of(b, w, value) & (~0u << (from & 31));
    while (!m) {
        if (++w > last)
            return end;
        m = word_of(b, w, value);
    }
    ULONG64 at = (w << 5) + __builtin_ctz(m);
    return at < end ? at : end;
}

/* the last index at or below from whose bit is value, or ~0. */
static ULONG64 scan_back(const bmword *b, ULONG64 from, BOOLEAN value)
{
    ULONG64 w = from >> 5;
    ULONG m = word_of(b, w, value) & low_mask((from & 31) + 1);
    while (!m) {
        if (!w)
            return NOT_FOUND;
        m = word_of(b, --w, value);
    }
    return (w << 5) + 31 - __builtin_clz(m);
}

/* the lowest start of count bits equal to value lying in [from, end), or ~0. */
static ULONG64 find_run(const bmword *b, ULONG64 from, ULONG64 end, ULONG64 count, BOOLEAN value)
{
    if (from >= end || end - from < count)
        return NOT_FOUND;
    ULONG64 last = end - count, run = 0, start = 0;
    for (ULONG64 w = from >> 5; w <= (end - 1) >> 5; w++) {
        ULONG m = word_of(b, w, value);
        ULONG p = w == from >> 5 ? from & 31 : 0;
        while (p < 32) {
            if (!run) {
                ULONG x = m >> p;
                if (!x)
                    break;
                p += __builtin_ctz(x);
                start = (w << 5) + p;
                if (start > last)
                    return NOT_FOUND;
            }
            ULONG x = ~(m >> p);
            ULONG ones = x ? __builtin_ctz(x) : 32;
            run += ones;
            p += ones;
            if (run >= count)
                return start;
            if (p < 32)
                run = 0;
        }
    }
    return NOT_FOUND;
}

/*
 * windows looks from the hint to the end, then from the start to where a run at the hint would end. a zero count
 * answers the hint rounded down to a byte.
 */
static ULONG64 find_bits(const bmword *b, ULONG64 size, ULONG64 count, ULONG64 hint, BOOLEAN value)
{
    ULONG64 from = hint < size ? hint : 0;
    if (!count)
        return from & ~7ull;
    ULONG64 at = find_run(b, from, size, count, value);
    if (at == NOT_FOUND && from) {
        ULONG64 end = count + hint < size ? count + hint : size;
        at = find_run(b, 0, end, count, value);
    }
    return at;
}

static ULONG64 count_set(const bmword *b, ULONG64 start, ULONG64 count)
{
    ULONG64 n = 0;
    while (count) {
        ULONG s = start & 31;
        ULONG64 take = count < 32 - s ? count : 32 - s;
        n += __builtin_popcount((b[start >> 5] >> s) & low_mask(take));
        start += take;
        count -= take;
    }
    return n;
}

static ULONG64 next_run(const bmword *b, ULONG64 size, ULONG64 from, ULONG64 *start, BOOLEAN value)
{
    if (from >= size) {
        *start = from;
        return 0;
    }
    ULONG64 at = scan_to(b, from, size, value);
    *start = at;
    return scan_to(b, at, size, !value) - at;
}

static BOOLEAN bits_are(const bmword *b, ULONG64 size, ULONG64 start, ULONG64 count, BOOLEAN value)
{
    if (start >= size || !count || size - start < count)
        return FALSE;
    return scan_to(b, start, start + count, !value) == start + count;
}

static ULONG get_bits(const bmword *b, ULONG64 pos, ULONG n)
{
    ULONG64 w = pos >> 5;
    ULONG s = pos & 31;
    ULONG v = b[w] >> s;
    if (s && s + n > 32)
        v |= b[w + 1] << (32 - s);
    return v & low_mask(n);
}

static void put_bits(bmword *b, ULONG64 pos, ULONG n, ULONG v)
{
    ULONG64 w = pos >> 5;
    ULONG s = pos & 31, m = low_mask(n);
    b[w] = (b[w] & ~(m << s)) | (v << s);
    if (s && s + n > 32)
        b[w + 1] = (b[w + 1] & ~(m >> (32 - s))) | (v >> (32 - s));
}

static void copy_bits(bmword *dst, ULONG64 dpos, const bmword *src, ULONG64 spos, ULONG64 count, BOOLEAN backward)
{
    if (!backward) {
        for (ULONG64 i = 0; i < count; i += 32) {
            ULONG n = count - i < 32 ? (ULONG)(count - i) : 32;
            put_bits(dst, dpos + i, n, get_bits(src, spos + i, n));
        }
        return;
    }
    while (count) {
        ULONG n = count < 32 ? (ULONG)count : 32;
        count -= n;
        put_bits(dst, dpos + count, n, get_bits(src, spos + count, n));
    }
}

/* available is what the target leaves of the destination; from the tail when the target lies in the source. */
static void copy_map(const bmword *src, ULONG64 src_size, bmword *dst, ULONG64 available, ULONG64 target)
{
    ULONG64 n = src_size <= available ? src_size : available;
    if (!n)
        return;
    const bmword *at = dst + (target >> 5);
    copy_bits(dst, target, src, 0, n, at >= src && at <= src + ((n - 1) >> 5));
}

/* available is what the source holds from the target on. */
static void extract_map(const bmword *src, ULONG64 available, bmword *dst, ULONG64 dst_size, ULONG64 target,
                        ULONG64 count)
{
    ULONG64 n = count <= available ? count : available;
    if (n > dst_size)
        n = dst_size;
    if (n)
        copy_bits(dst, 0, src, target, n, FALSE);
}

static void combine_maps(bmword *dst, ULONG64 dst_size, const bmword *src, ULONG64 src_size, BOOLEAN intersect)
{
    ULONG64 n = dst_size < src_size ? dst_size : src_size;
    for (ULONG64 w = 0; n; w++) {
        ULONG m = low_mask(n);
        if (intersect)
            dst[w] &= src[w] | ~m;
        else
            dst[w] |= src[w] & m;
        n -= n < 32 ? n : 32;
    }
}

static void interlocked_run(bmword *b, ULONG64 start, ULONG64 count, BOOLEAN set)
{
    bmword *w = b + (start >> 5);
    ULONG s = start & 31;
    if (s + count <= 32) {
        if (count == 32)
            *w = set ? ~0u : 0;
        else if (set)
            __atomic_fetch_or(w, low_mask(count) << s, __ATOMIC_SEQ_CST);
        else
            __atomic_fetch_and(w, ~(low_mask(count) << s), __ATOMIC_SEQ_CST);
        return;
    }
    if (s) {
        if (set)
            __atomic_fetch_or(w, ~0u << s, __ATOMIC_SEQ_CST);
        else
            __atomic_fetch_and(w, low_mask(s), __ATOMIC_SEQ_CST);
        count -= 32 - s;
        w++;
    }
    for (; count >= 32; count -= 32)
        *w++ = set ? ~0u : 0;
    if (count) {
        if (set)
            __atomic_fetch_or(w, low_mask(count), __ATOMIC_SEQ_CST);
        else
            __atomic_fetch_and(w, ~low_mask(count), __ATOMIC_SEQ_CST);
    }
}

static void clear_words(void *buffer, ULONG64 size)
{
    memset(buffer, 0, ((size >> 5) + ((size & 31) != 0)) * sizeof(ULONG));
}

void NTAPI RtlInitializeBitMap(PRTL_BITMAP map, PULONG buffer, ULONG size)
{
    map->SizeOfBitMap = size;
    map->Buffer = buffer;
}

void NTAPI RtlInitializeBitMapEx(PRTL_BITMAP_EX map, PULONG64 buffer, ULONG64 size)
{
    map->SizeOfBitMap = size;
    map->Buffer = buffer;
}

void NTAPI RtlSetBit(PRTL_BITMAP map, ULONG index)
{
    edit_bit(map->Buffer, index, TRUE);
}

void NTAPI RtlSetBitEx(PRTL_BITMAP_EX map, ULONG64 index)
{
    edit_bit(map->Buffer, index, TRUE);
}

void NTAPI RtlClearBit(PRTL_BITMAP map, ULONG index)
{
    edit_bit(map->Buffer, index, FALSE);
}

void NTAPI RtlClearBitEx(PRTL_BITMAP_EX map, ULONG64 index)
{
    edit_bit(map->Buffer, index, FALSE);
}

BOOLEAN NTAPI RtlTestBit(PRTL_BITMAP map, ULONG index)
{
    return test_bit(map->Buffer, index);
}

BOOLEAN NTAPI RtlTestBitEx(PRTL_BITMAP_EX map, ULONG64 index)
{
    return test_bit(map->Buffer, index);
}

void NTAPI RtlSetBits(PRTL_BITMAP map, ULONG start, ULONG count)
{
    fill_bits(map->Buffer, start, count, TRUE);
}

void NTAPI RtlSetBitsEx(PRTL_BITMAP_EX map, ULONG64 start, ULONG64 count)
{
    fill_bits(map->Buffer, start, count, TRUE);
}

void NTAPI RtlClearBits(PRTL_BITMAP map, ULONG start, ULONG count)
{
    fill_bits(map->Buffer, start, count, FALSE);
}

void NTAPI RtlClearBitsEx(PRTL_BITMAP_EX map, ULONG64 start, ULONG64 count)
{
    fill_bits(map->Buffer, start, count, FALSE);
}

void NTAPI RtlSetAllBits(PRTL_BITMAP map)
{
    memset(map->Buffer, 0xFF, ((map->SizeOfBitMap >> 5) + ((map->SizeOfBitMap & 31) != 0)) * sizeof(ULONG));
}

/* whole 32 bit words, as windows does for the 64 bit map too. */
void NTAPI RtlSetAllBitsEx(PRTL_BITMAP_EX map)
{
    memset(map->Buffer, 0xFF, ((map->SizeOfBitMap >> 5) + ((map->SizeOfBitMap & 31) != 0)) * sizeof(ULONG));
}

void NTAPI RtlClearAllBits(PRTL_BITMAP map)
{
    clear_words(map->Buffer, map->SizeOfBitMap);
}

void NTAPI RtlClearAllBitsEx(PRTL_BITMAP_EX map)
{
    clear_words(map->Buffer, map->SizeOfBitMap);
}

BOOLEAN NTAPI RtlAreBitsSet(PRTL_BITMAP map, ULONG start, ULONG count)
{
    return bits_are((bmword *)map->Buffer, map->SizeOfBitMap, start, count, TRUE);
}

BOOLEAN NTAPI RtlAreBitsSetEx(PRTL_BITMAP_EX map, ULONG64 start, ULONG64 count)
{
    return bits_are((bmword *)map->Buffer, map->SizeOfBitMap, start, count, TRUE);
}

BOOLEAN NTAPI RtlAreBitsClear(PRTL_BITMAP map, ULONG start, ULONG count)
{
    return bits_are((bmword *)map->Buffer, map->SizeOfBitMap, start, count, FALSE);
}

BOOLEAN NTAPI RtlAreBitsClearEx(PRTL_BITMAP_EX map, ULONG64 start, ULONG64 count)
{
    return bits_are((bmword *)map->Buffer, map->SizeOfBitMap, start, count, FALSE);
}

ULONG NTAPI RtlNumberOfSetBits(PRTL_BITMAP map)
{
    return (ULONG)count_set((bmword *)map->Buffer, 0, map->SizeOfBitMap);
}

ULONG64 NTAPI RtlNumberOfSetBitsEx(PRTL_BITMAP_EX map)
{
    return count_set((bmword *)map->Buffer, 0, map->SizeOfBitMap);
}

ULONG NTAPI RtlNumberOfClearBits(PRTL_BITMAP map)
{
    return map->SizeOfBitMap - RtlNumberOfSetBits(map);
}

ULONG64 NTAPI RtlNumberOfClearBitsEx(PRTL_BITMAP_EX map)
{
    return map->SizeOfBitMap - RtlNumberOfSetBitsEx(map);
}

/* ~0 for an empty range or one past the end of the map. */
ULONG NTAPI RtlNumberOfSetBitsInRange(PRTL_BITMAP map, ULONG start, ULONG count)
{
    if (start >= map->SizeOfBitMap || map->SizeOfBitMap - start < count || !count)
        return ~0u;
    return (ULONG)count_set((bmword *)map->Buffer, start, count);
}

ULONG64 NTAPI RtlNumberOfSetBitsInRangeEx(PRTL_BITMAP_EX map, ULONG64 start, ULONG64 count)
{
    if (start >= map->SizeOfBitMap || map->SizeOfBitMap - start < count || !count)
        return NOT_FOUND;
    return count_set((bmword *)map->Buffer, start, count);
}

ULONG NTAPI RtlNumberOfClearBitsInRange(PRTL_BITMAP map, ULONG start, ULONG count)
{
    ULONG set = RtlNumberOfSetBitsInRange(map, start, count);
    return set == ~0u ? ~0u : count - set;
}

ULONG NTAPI RtlNumberOfSetBitsUlongPtr(ULONG_PTR target)
{
    return __builtin_popcountll(target);
}

CCHAR NTAPI RtlFindLeastSignificantBit(ULONGLONG set)
{
    return set ? (CCHAR)__builtin_ctzll(set) : -1;
}

CCHAR NTAPI RtlFindMostSignificantBit(ULONGLONG set)
{
    return set ? (CCHAR)(63 - __builtin_clzll(set)) : -1;
}

ULONG NTAPI RtlFindClearBits(PRTL_BITMAP map, ULONG count, ULONG hint)
{
    return (ULONG)find_bits((bmword *)map->Buffer, map->SizeOfBitMap, count, hint, FALSE);
}

ULONG64 NTAPI RtlFindClearBitsEx(PRTL_BITMAP_EX map, ULONG64 count, ULONG64 hint)
{
    return find_bits((bmword *)map->Buffer, map->SizeOfBitMap, count, hint, FALSE);
}

ULONG NTAPI RtlFindSetBits(PRTL_BITMAP map, ULONG count, ULONG hint)
{
    return (ULONG)find_bits((bmword *)map->Buffer, map->SizeOfBitMap, count, hint, TRUE);
}

ULONG64 NTAPI RtlFindSetBitsEx(PRTL_BITMAP_EX map, ULONG64 count, ULONG64 hint)
{
    return find_bits((bmword *)map->Buffer, map->SizeOfBitMap, count, hint, TRUE);
}

ULONG NTAPI RtlFindClearBitsAndSet(PRTL_BITMAP map, ULONG count, ULONG hint)
{
    ULONG at = RtlFindClearBits(map, count, hint);
    if (at != ~0u)
        fill_bits(map->Buffer, at, count, TRUE);
    return at;
}

ULONG64 NTAPI RtlFindClearBitsAndSetEx(PRTL_BITMAP_EX map, ULONG64 count, ULONG64 hint)
{
    ULONG64 at = RtlFindClearBitsEx(map, count, hint);
    if (at != NOT_FOUND)
        fill_bits(map->Buffer, at, count, TRUE);
    return at;
}

ULONG NTAPI RtlFindSetBitsAndClear(PRTL_BITMAP map, ULONG count, ULONG hint)
{
    ULONG at = RtlFindSetBits(map, count, hint);
    if (at != ~0u)
        fill_bits(map->Buffer, at, count, FALSE);
    return at;
}

ULONG64 NTAPI RtlFindSetBitsAndClearEx(PRTL_BITMAP_EX map, ULONG64 count, ULONG64 hint)
{
    ULONG64 at = RtlFindSetBitsEx(map, count, hint);
    if (at != NOT_FOUND)
        fill_bits(map->Buffer, at, count, FALSE);
    return at;
}

/* a run that starts past the map answers the size and no bits; a from past the map answers itself. */
ULONG NTAPI RtlFindNextForwardRunClear(PRTL_BITMAP map, ULONG from, PULONG start)
{
    ULONG64 at;
    ULONG n = (ULONG)next_run((bmword *)map->Buffer, map->SizeOfBitMap, from, &at, FALSE);
    *start = (ULONG)at;
    return n;
}

ULONG64 NTAPI RtlFindNextForwardRunClearEx(PRTL_BITMAP_EX map, ULONG64 from, PULONG64 start)
{
    return next_run((bmword *)map->Buffer, map->SizeOfBitMap, from, start, FALSE);
}

ULONG NTAPI RtlFindNextForwardRunSet(PRTL_BITMAP map, ULONG from, PULONG start)
{
    ULONG64 at;
    ULONG n = (ULONG)next_run((bmword *)map->Buffer, map->SizeOfBitMap, from, &at, TRUE);
    *start = (ULONG)at;
    return n;
}

ULONG64 NTAPI RtlFindNextForwardRunSetEx(PRTL_BITMAP_EX map, ULONG64 from, PULONG64 start)
{
    return next_run((bmword *)map->Buffer, map->SizeOfBitMap, from, start, TRUE);
}

ULONG NTAPI RtlFindNextForwardRunClearCapped(PRTL_BITMAP map, ULONG from, ULONG cap, PULONG start)
{
    const bmword *b = (bmword *)map->Buffer;
    ULONG size = map->SizeOfBitMap;
    if (from >= size) {
        *start = from;
        return 0;
    }
    ULONG at = (ULONG)scan_to(b, from, size, FALSE);
    ULONG64 end = (ULONG64)at + cap + 1 < size ? (ULONG64)at + cap + 1 : size;
    ULONG n = (ULONG)(scan_to(b, at, end, TRUE) - at);
    *start = at;
    return n < cap ? n : cap;
}

ULONG NTAPI RtlFindFirstRunClear(PRTL_BITMAP map, PULONG start)
{
    return RtlFindNextForwardRunClear(map, 0, start);
}

/* the clear run ending at or before from, as far back as it goes; no clear bit answers 0 at 0. */
ULONG NTAPI RtlFindLastBackwardRunClear(PRTL_BITMAP map, ULONG from, PULONG start)
{
    const bmword *b = (bmword *)map->Buffer;
    if (from >= map->SizeOfBitMap) {
        *start = from;
        return 0;
    }
    ULONG64 last = scan_back(b, from, FALSE);
    if (last == NOT_FOUND) {
        *start = 0;
        return 0;
    }
    ULONG64 set = last ? scan_back(b, last - 1, TRUE) : NOT_FOUND;
    *start = (ULONG)(set + 1);
    return (ULONG)(last - set);
}

static ULONG add_run(PRTL_BITMAP_RUN runs, ULONG used, ULONG size, BOOLEAN longest, ULONG start, ULONG length)
{
    ULONG at = used < size ? used++ : used - 1;
    if (longest) {
        for (; at && runs[at - 1].NumberOfBits < length; at--)
            runs[at] = runs[at - 1];
    }
    runs[at].StartingIndex = start;
    runs[at].NumberOfBits = length;
    return used;
}

static ULONG longest_clear(UCHAR byte)
{
    ULONG best = 0, run = 0;
    for (ULONG i = 0; i < 8; i++) {
        run = byte >> i & 1 ? 0 : run + 1;
        if (run > best)
            best = run;
    }
    return best;
}

/*
 * byte by byte like windows: a run crossing into a byte is reported when the byte ends it, the runs inside one byte
 * longest first, so the order of the runs found matches when the array fills before the end.
 */
ULONG NTAPI RtlFindClearRuns(PRTL_BITMAP map, PRTL_BITMAP_RUN runs, ULONG size, BOOLEAN longest)
{
    const UCHAR *p = (const UCHAR *)map->Buffer;
    ULONG bits = map->SizeOfBitMap, bytes = (bits >> 3) + ((bits & 7) != 0);
    ULONG used = 0, pending = 0, pending_start = 0;
    if (!size)
        return 0;
    for (ULONG i = 0; i < bytes; i++) {
        if (!(i & 3) && i + 4 <= (bits >> 3)) {
            ULONG word = map->Buffer[i >> 2];
            if (!word) {
                pending += 32;
                i += 3;
                continue;
            }
            if (word == ~0u) {
                if (pending && (used < size || runs[used - 1].NumberOfBits < pending)) {
                    used = add_run(runs, used, size, longest, pending_start, pending);
                    if (!longest && used >= size)
                        return used;
                }
                pending = 0;
                pending_start = (i + 4) * 8;
                i += 3;
                continue;
            }
        }
        UCHAR c = p[i];
        if (i == bytes - 1 && (bits & 7))
            c |= (UCHAR)(0xFF << (bits & 7));
        if (!c) {
            pending += 8;
            continue;
        }
        ULONG low = __builtin_ctz(c), high = __builtin_clz(c) - 24;
        ULONG length = pending + low;
        if (length && (used < size || runs[used - 1].NumberOfBits < length)) {
            used = add_run(runs, used, size, longest, pending_start, length);
            if (!longest && used >= size)
                return used;
        }
        pending = high;
        pending_start = i * 8 + 8 - high;
        UCHAR taken = c | (UCHAR)((1u << low) - 1) | (UCHAR)(0xFF00 >> high);
        while (taken != 0xFF) {
            ULONG inner = longest_clear(taken);
            if (used >= size && runs[used - 1].NumberOfBits >= inner)
                break;
            UCHAR m = (UCHAR)((1u << inner) - 1);
            ULONG at = 0;
            while (m & taken) {
                m <<= 1;
                at++;
            }
            used = add_run(runs, used, size, longest, i * 8 + at, inner);
            if (!longest && used >= size)
                return used;
            taken |= m;
        }
    }
    if (pending && (used < size || runs[used - 1].NumberOfBits < pending))
        used = add_run(runs, used, size, longest, pending_start, pending);
    return used;
}

ULONG NTAPI RtlFindLongestRunClear(PRTL_BITMAP map, PULONG start)
{
    RTL_BITMAP_RUN run;
    if (RtlFindClearRuns(map, &run, 1, TRUE) == 1) {
        *start = run.StartingIndex;
        return run.NumberOfBits;
    }
    *start = 0;
    return 0;
}

void NTAPI RtlCopyBitMap(PRTL_BITMAP source, PRTL_BITMAP destination, ULONG target)
{
    copy_map((bmword *)source->Buffer, source->SizeOfBitMap, (bmword *)destination->Buffer,
             destination->SizeOfBitMap - target, target);
}

void NTAPI RtlCopyBitMapEx(PRTL_BITMAP_EX source, PRTL_BITMAP_EX destination, ULONG64 target)
{
    copy_map((bmword *)source->Buffer, source->SizeOfBitMap, (bmword *)destination->Buffer,
             destination->SizeOfBitMap - target, target);
}

void NTAPI RtlExtractBitMap(PRTL_BITMAP source, PRTL_BITMAP destination, ULONG target, ULONG count)
{
    extract_map((bmword *)source->Buffer, source->SizeOfBitMap - target, (bmword *)destination->Buffer,
                destination->SizeOfBitMap, target, count);
}

void NTAPI RtlExtractBitMapEx(PRTL_BITMAP_EX source, PRTL_BITMAP_EX destination, ULONG64 target, ULONG64 count)
{
    extract_map((bmword *)source->Buffer, source->SizeOfBitMap - target, (bmword *)destination->Buffer,
                destination->SizeOfBitMap, target, count);
}

void NTAPI RtlIntersectBitMaps(PRTL_BITMAP target, PRTL_BITMAP source)
{
    combine_maps((bmword *)target->Buffer, target->SizeOfBitMap, (bmword *)source->Buffer, source->SizeOfBitMap,
                 TRUE);
}

void NTAPI RtlIntersectBitMapsEx(PRTL_BITMAP_EX target, PRTL_BITMAP_EX source)
{
    combine_maps((bmword *)target->Buffer, target->SizeOfBitMap, (bmword *)source->Buffer, source->SizeOfBitMap,
                 TRUE);
}

void NTAPI RtlMergeBitMaps(PRTL_BITMAP target, PRTL_BITMAP source)
{
    combine_maps((bmword *)target->Buffer, target->SizeOfBitMap, (bmword *)source->Buffer, source->SizeOfBitMap,
                 FALSE);
}

void NTAPI RtlMergeBitMapsEx(PRTL_BITMAP_EX target, PRTL_BITMAP_EX source)
{
    combine_maps((bmword *)target->Buffer, target->SizeOfBitMap, (bmword *)source->Buffer, source->SizeOfBitMap,
                 FALSE);
}

/* moves every bit count places down, toward index 0, and clears the top. */
void NTAPI RtlShiftLeftBitMap(PRTL_BITMAP map, ULONG count)
{
    if (!count)
        return;
    if (count >= map->SizeOfBitMap) {
        clear_words(map->Buffer, map->SizeOfBitMap);
        return;
    }
    RtlExtractBitMap(map, map, count, map->SizeOfBitMap - count);
    fill_bits(map->Buffer, map->SizeOfBitMap - count, count, FALSE);
}

void NTAPI RtlShiftLeftBitMapEx(PRTL_BITMAP_EX map, ULONG64 count)
{
    if (!count)
        return;
    if (count >= map->SizeOfBitMap) {
        clear_words(map->Buffer, map->SizeOfBitMap);
        return;
    }
    RtlExtractBitMapEx(map, map, count, map->SizeOfBitMap - count);
    fill_bits(map->Buffer, map->SizeOfBitMap - count, count, FALSE);
}

/* the partial words change atomically, whole words are plain stores. */
void NTAPI RtlInterlockedSetBitRun(PRTL_BITMAP map, ULONG start, ULONG count)
{
    interlocked_run((bmword *)map->Buffer, start, count, TRUE);
}

void NTAPI RtlInterlockedSetBitRunEx(PRTL_BITMAP_EX map, ULONG64 start, ULONG64 count)
{
    interlocked_run((bmword *)map->Buffer, start, count, TRUE);
}

void NTAPI RtlInterlockedClearBitRun(PRTL_BITMAP map, ULONG start, ULONG count)
{
    interlocked_run((bmword *)map->Buffer, start, count, FALSE);
}

void NTAPI RtlInterlockedClearBitRunEx(PRTL_BITMAP_EX map, ULONG64 start, ULONG64 count)
{
    interlocked_run((bmword *)map->Buffer, start, count, FALSE);
}

/* sets a run only if all of it is clear, word by word; on a set bit it clears what it set and fails. */
BOOLEAN NTAPI RtlInterlockedSetClearRun(PRTL_BITMAP map, ULONG start, ULONG count)
{
    bmword *b = (bmword *)map->Buffer;
    ULONG done = 0;
    while (done < count) {
        ULONG pos = start + done, s = pos & 31;
        ULONG n = count - done < 32 - s ? count - done : 32 - s;
        ULONG m = low_mask(n) << s;
        bmword *w = b + (pos >> 5);
        ULONG old = __atomic_load_n(w, __ATOMIC_RELAXED);
        do {
            if (old & m) {
                if (done)
                    interlocked_run(b, start, done, FALSE);
                return FALSE;
            }
        } while (!__atomic_compare_exchange_n(w, &old, old | m, FALSE, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED));
        done += n;
    }
    return TRUE;
}

/*
 * the length an encoding of sizes can hold at or above the one asked: exact below 4 GB, then rounded up to 256 bytes,
 * 64 KB and 4 GB, each step good for 2^32 units.
 */
NTSTATUS NTAPI RtlFindClosestEncodableLength(ULONGLONG length, PULONGLONG target)
{
    if (length <= 0xFFFFFFFFull) {
        *target = length;
        return STATUS_SUCCESS;
    }
    static const UCHAR shifts[] = {8, 16, 32};
    for (ULONG i = 0; i < ARRAYSIZE(shifts); i++) {
        ULONGLONG limit = 0xFFFFFFFFull << shifts[i], unit = 1ull << shifts[i];
        if (length > limit)
            continue;
        if (!(length & (unit - 1))) {
            *target = length;
            return STATUS_SUCCESS;
        }
        length = (length & ~(unit - 1)) + unit;
        *target = length;
        if (length <= limit)
            return STATUS_SUCCESS;
    }
    *target = 0;
    return STATUS_UNSUCCESSFUL;
}
