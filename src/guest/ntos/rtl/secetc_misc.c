/*
 * small runtime records of the kernel: luids, wnf change stamps, correlation vectors, the pointer mapping and the
 * property store, and the writes of non volatile memory.
 */
#include "../ntos.h"

#define STATUS_OBJECT_NAME_EXISTS_ ((NTSTATUS)0x40000000L)
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define TAG_PROPERTY KI_TAG('R', 'P', 'r', 'p')

typedef struct {
    LUID Luid;
    ULONG Attributes;
} LUID_AND_ATTRIBUTES_;

void NTAPI RtlCopyLuid(PLUID destination, PLUID source)
{
    *destination = *source;
}

BOOLEAN NTAPI RtlEqualLuid(PLUID a, PLUID b)
{
    return a->HighPart == b->HighPart && a->LowPart == b->LowPart;
}

void NTAPI RtlCopyLuidAndAttributesArray(ULONG count, LUID_AND_ATTRIBUTES_ *source, LUID_AND_ATTRIBUTES_ *destination)
{
    for (ULONG i = 0; i < count; i++)
        destination[i] = source[i];
}

BOOLEAN NTAPI RtlEqualWnfChangeStamps(ULONG first, ULONG second)
{
    return first == second;
}

/* ---------------------------------------------------------------- correlation vectors */

/* a base64 guid then dot separated decimal numbers: 16 characters of it in version 1, 22 in version 2. */
typedef struct {
    CHAR Version;
    CHAR Vector[129];
} CORRELATION_VECTOR;

static const char g_base64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int cv_length(const CORRELATION_VECTOR *cv)
{
    return cv->Version == 1 ? 65 : cv->Version == 2 ? 129 : -1;
}

static int cv_end(const CORRELATION_VECTOR *cv)
{
    int length = cv_length(cv), end = 0;
    while (end < length && cv->Vector[end])
        end++;
    return length > end ? end : -1;
}

static int cv_last_dot(const CORRELATION_VECTOR *cv)
{
    int length = cv_length(cv), dot = -1;
    for (int i = 0; i < length && cv->Vector[i]; i++)
        if (cv->Vector[i] == '.')
            dot = i;
    return dot;
}

static BOOLEAN is_base64(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/';
}

static int cv_last_base64(const CORRELATION_VECTOR *cv)
{
    int length = cv_length(cv), last = -1;
    for (int i = 0; i < length && cv->Vector[i] && is_base64(cv->Vector[i]); i++)
        last = i;
    return last;
}

/* the 16 bytes of the guid as 22 characters and "==", over which the first number goes. */
NTSTATUS NTAPI RtlInitializeCorrelationVector(CORRELATION_VECTOR *cv, int version, const GUID *guid)
{
    if ((unsigned)(version - 1) > 1 || !guid)
        return STATUS_INVALID_PARAMETER;
    memset(cv->Vector, 0, sizeof(cv->Vector));
    cv->Version = (CHAR)version;
    const UCHAR *in = (const UCHAR *)guid;
    char *out = cv->Vector;
    for (int i = 0; i < 5; i++, in += 3, out += 4) {
        out[0] = g_base64[in[0] >> 2];
        out[1] = g_base64[(in[0] & 3) << 4 | in[1] >> 4];
        out[2] = g_base64[(in[1] & 0xF) << 2 | in[2] >> 6];
        out[3] = g_base64[in[2] & 0x3F];
    }
    out[0] = g_base64[in[0] >> 2];
    out[1] = g_base64[(in[0] & 3) << 4];
    out[2] = '=';
    out[3] = '=';
    out[4] = 0;
    memcpy(cv->Vector + (version == 1 ? 16 : 22), ".0", 3);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlValidateCorrelationVector(CORRELATION_VECTOR *cv)
{
    if (!cv || cv_length(cv) < 0)
        return STATUS_INVALID_PARAMETER;
    int last = cv_last_base64(cv), end = cv_end(cv);
    if (end < 0)
        return STATUS_INVALID_PARAMETER;
    if ((cv->Version == 1 && last != 15) || (cv->Version == 2 && last != 21))
        return STATUS_INVALID_PARAMETER;
    int at = last + 1;
    if (cv->Vector[at] != '.')
        return STATUS_INVALID_PARAMETER;
    while (at < end) {
        if (cv->Vector[at] != '.' || ++at >= end)
            return STATUS_INVALID_PARAMETER;
        int start = at;
        while (at < end && cv->Vector[at] >= '0' && cv->Vector[at] <= '9')
            at++;
        int digits = at - start;
        if (!digits || digits > 10 || (digits == 10 && strncmp(cv->Vector + start, "2147483647", 10) > 0))
            return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlIncrementCorrelationVector(CORRELATION_VECTOR *cv)
{
    int length = cv_length(cv);
    NTSTATUS status = RtlValidateCorrelationVector(cv);
    if (!NT_SUCCESS(status))
        return status;
    int dot = cv_last_dot(cv);
    if (dot < 0)
        return STATUS_BUFFER_OVERFLOW;
    char *number = cv->Vector + dot + 1;
    ULONG value = 0;
    for (const char *p = number; *p >= '0' && *p <= '9'; p++)
        value = value * 10 + (ULONG)(*p - '0');
    LONG next = (LONG)(value + 1);
    char text[12];
    int n = 0;
    ULONG magnitude = next < 0 ? 0u - (ULONG)next : (ULONG)next;
    char digits[11];
    int count = 0;
    do
        digits[count++] = (char)('0' + magnitude % 10);
    while (magnitude /= 10);
    if (next < 0)
        text[n++] = '-';
    while (count)
        text[n++] = digits[--count];
    text[n] = 0;
    if (n >= length - dot - 2)
        return STATUS_BUFFER_OVERFLOW;
    memcpy(number, text, (SIZE_T)n + 1);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlExtendCorrelationVector(CORRELATION_VECTOR *cv)
{
    int end = cv_end(cv);
    if (end < 0 || end >= cv_length(cv) - 3)
        return STATUS_BUFFER_OVERFLOW;
    memcpy(cv->Vector + end, ".0", 3);
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- pointer mapping and property store */

/*
 * two global maps the kernel keeps for its components: pointer to pointer and 16 byte key to pointer. both are
 * locked at high level so any irql may read them; a new entry takes pool and so needs dispatch level or below.
 */
typedef struct {
    ULONG_PTR Key[2];
    ULONG_PTR Value;
} MAP_ENTRY;

typedef struct {
    KSPIN_LOCK Lock;
    MAP_ENTRY *Entries;
    ULONG Active, Total;
    ULONG KeySize;
} MAP;

static MAP g_pointers = {.KeySize = sizeof(ULONG_PTR)};
static MAP g_properties = {.KeySize = 2 * sizeof(ULONG_PTR)};

static KIRQL map_lock(MAP *map)
{
    KIRQL old = KfRaiseIrql(HIGH_LEVEL);
    KeAcquireSpinLockAtDpcLevel(&map->Lock);
    return old;
}

static void map_unlock(MAP *map, KIRQL old)
{
    KeReleaseSpinLockFromDpcLevel(&map->Lock);
    KeLowerIrql(old);
}

static int key_compare(const MAP *map, const ULONG_PTR *a, const ULONG_PTR *b)
{
    if (map->KeySize == sizeof(ULONG_PTR))
        return (LONG_PTR)(a[0] - b[0]) < 0 ? -1 : a[0] != b[0];
    return memcmp(a, b, map->KeySize);
}

/* the index of the key, or of where it goes, negated minus one. */
static LONG map_find(const MAP *map, const ULONG_PTR *key)
{
    LONG low = 0, high = (LONG)map->Active - 1;
    while (low <= high) {
        LONG middle = low + (high - low) / 2;
        int c = key_compare(map, key, map->Entries[middle].Key);
        if (!c)
            return middle;
        if (c < 0)
            high = middle - 1;
        else
            low = middle + 1;
    }
    return -low - 1;
}

static NTSTATUS map_exchange(MAP *map, const ULONG_PTR *key, ULONG_PTR value, const ULONG_PTR *comparand,
                             ULONG_PTR *previous, NTSTATUS no_memory)
{
    MAP_ENTRY *spare = nullptr;
    ULONG spare_total = 0;
    for (;;) {
        KIRQL old = map_lock(map);
        LONG at = map->Entries ? map_find(map, key) : -1;
        NTSTATUS status = STATUS_SUCCESS;
        ULONG_PTR current = comparand ? *comparand : 0;
        if (at >= 0) {
            current = map->Entries[at].Value;
            if (!comparand || current == *comparand)
                map->Entries[at].Value = value;
            status = STATUS_OBJECT_NAME_EXISTS_;
        } else if (old > DISPATCH_LEVEL) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else if (map->Entries && map->Active + 1 < map->Total) {
            ULONG index = (ULONG)(-at - 1);
            memmove(&map->Entries[index + 1], &map->Entries[index], (map->Active - index) * sizeof(MAP_ENTRY));
            MAP_ENTRY *e = &map->Entries[index];
            memset(e, 0, sizeof(*e));
            memcpy(e->Key, key, map->KeySize);
            e->Value = value;
            map->Active++;
        } else {
            /* a bigger array is made with the lock dropped, and put in if nobody grew it meanwhile. */
            ULONG total = map->Total ? 2 * map->Total : 16;
            MAP_ENTRY *gone = nullptr;
            BOOLEAN grown = spare && spare_total == total;
            if (grown) {
                if (map->Entries)
                    memcpy(spare, map->Entries, map->Active * sizeof(MAP_ENTRY));
                gone = map->Entries;
                map->Entries = spare;
                map->Total = total;
                spare = nullptr;
            }
            map_unlock(map, old);
            if (gone)
                ExFreePool(gone);
            if (grown)
                continue;
            if (spare)
                ExFreePool(spare);
            spare = total < map->Total ? nullptr
                                       : ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)total * sizeof(MAP_ENTRY),
                                                         TAG_PROPERTY);
            if (!spare)
                return no_memory;
            spare_total = total;
            continue;
        }
        map_unlock(map, old);
        if (spare)
            ExFreePool(spare);
        if (NT_SUCCESS(status) && previous)
            *previous = current;
        return status;
    }
}

static NTSTATUS map_query(MAP *map, const ULONG_PTR *key, ULONG_PTR *value)
{
    KIRQL old = map_lock(map);
    LONG at = map->Entries ? map_find(map, key) : -1;
    if (at >= 0)
        *value = map->Entries[at].Value;
    map_unlock(map, old);
    return at >= 0 ? STATUS_SUCCESS : STATUS_NOT_FOUND_;
}

static NTSTATUS map_remove(MAP *map, const ULONG_PTR *key, ULONG_PTR *value)
{
    KIRQL old = map_lock(map);
    LONG at = map->Entries ? map_find(map, key) : -1;
    if (at >= 0) {
        *value = map->Entries[at].Value;
        memmove(&map->Entries[at], &map->Entries[at + 1], (map->Active - (ULONG)at - 1) * sizeof(MAP_ENTRY));
        map->Active--;
    }
    map_unlock(map, old);
    return at >= 0 ? STATUS_SUCCESS : STATUS_NOT_FOUND_;
}

/* a new key answers STATUS_SUCCESS, a known one STATUS_OBJECT_NAME_EXISTS; the value is swapped when it matches. */
NTSTATUS NTAPI RtlCompareExchangePointerMapping(PVOID key, PVOID value, PVOID *comparand, PVOID *previous)
{
    ULONG_PTR k = (ULONG_PTR)key;
    return map_exchange(&g_pointers, &k, (ULONG_PTR)value, (ULONG_PTR *)comparand, (ULONG_PTR *)previous,
                        STATUS_INSUFFICIENT_RESOURCES);
}

NTSTATUS NTAPI RtlQueryPointerMapping(PVOID key, PVOID *value)
{
    ULONG_PTR k = (ULONG_PTR)key;
    return map_query(&g_pointers, &k, (ULONG_PTR *)value);
}

NTSTATUS NTAPI RtlRemovePointerMapping(PVOID key, PVOID *value)
{
    ULONG_PTR k = (ULONG_PTR)key;
    return map_remove(&g_pointers, &k, (ULONG_PTR *)value);
}

NTSTATUS NTAPI RtlCompareExchangePropertyStore(const GUID *key, ULONG_PTR value, ULONG_PTR *comparand,
                                               ULONG_PTR *previous)
{
    ULONG_PTR k[2];
    memcpy(k, key, sizeof(k));
    return map_exchange(&g_properties, k, value, comparand, previous, STATUS_NO_MEMORY);
}

NTSTATUS NTAPI RtlQueryPropertyStore(const GUID *key, ULONG_PTR *value)
{
    ULONG_PTR k[2];
    memcpy(k, key, sizeof(k));
    return map_query(&g_properties, k, value);
}

NTSTATUS NTAPI RtlRemovePropertyStore(const GUID *key, ULONG_PTR *value)
{
    ULONG_PTR k[2];
    memcpy(k, key, sizeof(k));
    return map_remove(&g_properties, k, value);
}

/* ---------------------------------------------------------------- non volatile memory */

/*
 * the token of a buffer says which writes must be flushed: bit 0 is a valid token, bit 1 a flush needed, which
 * windows leaves out only on a machine that persists its caches. the flush is clwb, clflushopt or clflush, whichever
 * the processor has first, and a drain is a store fence after the two ordered ones.
 */
#define NV_TOKEN 1
#define NV_FLUSH 2
#define FLUSH_NV_MEMORY_IN_FLAG_NO_DRAIN 1
#define WRITE_NV_MEMORY_FLAG_FLUSH 1
#define WRITE_NV_MEMORY_FLAG_NON_TEMPORAL 2
#define WRITE_NV_MEMORY_FLAG_NO_DRAIN 0x100

enum { FLUSH_CLFLUSH = 1, FLUSH_CLWB = 2, FLUSH_CLFLUSHOPT = 3 };

static LONG g_flush_method;
static BOOLEAN g_drain_required;
static const ULONG g_flush_size = 64;

void NTAPI RtlCopyMemoryNonTemporal(void *destination, const void *source, SIZE_T length);
void NTAPI RtlFillMemoryNonTemporal(void *destination, SIZE_T length, UCHAR value);

static LONG flush_method(void)
{
    LONG method = __atomic_load_n(&g_flush_method, __ATOMIC_RELAXED);
    if (method)
        return method;
    method = FLUSH_CLFLUSH;
#ifdef __x86_64__
    ULONG regs[4];
    __asm__ volatile("cpuid" : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]), "=d"(regs[3]) : "a"(7), "c"(0));
    if (regs[1] & (1 << 24))
        method = FLUSH_CLWB;
    else if (regs[1] & (1 << 23))
        method = FLUSH_CLFLUSHOPT;
    g_drain_required = method != FLUSH_CLFLUSH;
#else
    g_drain_required = TRUE;
#endif
    __atomic_store_n(&g_flush_method, method, __ATOMIC_RELEASE);
    return method;
}

NTSTATUS NTAPI RtlGetNonVolatileToken(PVOID buffer, SIZE_T size, PVOID *token)
{
    *token = (PVOID)(ULONG_PTR)(NV_TOKEN | NV_FLUSH);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlFreeNonVolatileToken(PVOID token)
{
    return ((ULONG_PTR)token & NV_TOKEN) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI RtlDrainNonVolatileFlush(PVOID token)
{
    if (!((ULONG_PTR)token & NV_TOKEN))
        return STATUS_INVALID_PARAMETER;
    flush_method();
    if (g_drain_required && ((ULONG_PTR)token & NV_FLUSH)) {
#ifdef __x86_64__
        __asm__ volatile("sfence" ::: "memory");
#else
        __asm__ volatile("dsb sy" ::: "memory");
#endif
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlFlushNonVolatileMemory(PVOID token, PVOID buffer, SIZE_T size, ULONG flags)
{
    if (!((ULONG_PTR)token & NV_TOKEN))
        return STATUS_INVALID_PARAMETER;
    if (!((ULONG_PTR)token & NV_FLUSH))
        return STATUS_SUCCESS;
    LONG method = flush_method();
    ULONG_PTR end = (ULONG_PTR)buffer + size;
    for (ULONG_PTR line = (ULONG_PTR)buffer & ~(ULONG_PTR)(g_flush_size - 1); line < end; line += g_flush_size) {
#ifdef __x86_64__
        if (method == FLUSH_CLWB)
            __asm__ volatile("clwb (%0)" ::"r"(line) : "memory");
        else if (method == FLUSH_CLFLUSHOPT)
            __asm__ volatile("clflushopt (%0)" ::"r"(line) : "memory");
        else
            __asm__ volatile("clflush (%0)" ::"r"(line) : "memory");
#else
        (void)method;
        __asm__ volatile("dc cvac, %0" ::"r"(line) : "memory");
#endif
    }
    if (!(flags & FLUSH_NV_MEMORY_IN_FLAG_NO_DRAIN))
        RtlDrainNonVolatileFlush(token);
    return STATUS_SUCCESS;
}

typedef struct {
    PVOID BaseAddress;
    SIZE_T Length;
} NV_MEMORY_RANGE;

NTSTATUS NTAPI RtlFlushNonVolatileMemoryRanges(PVOID token, NV_MEMORY_RANGE *ranges, SIZE_T count, ULONG flags)
{
    if (!((ULONG_PTR)token & NV_TOKEN))
        return STATUS_INVALID_PARAMETER;
    if (!((ULONG_PTR)token & NV_FLUSH))
        return STATUS_SUCCESS;
    for (SIZE_T i = 0; i < count; i++)
        RtlFlushNonVolatileMemory(token, ranges[i].BaseAddress, ranges[i].Length, flags | FLUSH_NV_MEMORY_IN_FLAG_NO_DRAIN);
    if (!(flags & FLUSH_NV_MEMORY_IN_FLAG_NO_DRAIN))
        RtlDrainNonVolatileFlush(token);
    return STATUS_SUCCESS;
}

/*
 * a flushed write is copied then flushed. a non temporal one of 8 bytes or more goes around the caches and is not
 * drained; a shorter one is copied, flushed and drained.
 */
NTSTATUS NTAPI RtlWriteNonVolatileMemory(PVOID token, void *destination, const void *source, SIZE_T size, ULONG flags)
{
    if (!((ULONG_PTR)token & NV_TOKEN))
        return STATUS_INVALID_PARAMETER;
    ULONG mode = flags & 3;
    if (mode != WRITE_NV_MEMORY_FLAG_FLUSH && !(flags & WRITE_NV_MEMORY_FLAG_NON_TEMPORAL)) {
        memmove(destination, source, size);
        return STATUS_SUCCESS;
    }
    if (mode != WRITE_NV_MEMORY_FLAG_FLUSH && size >= 8) {
        RtlCopyMemoryNonTemporal(destination, source, size);
        return STATUS_SUCCESS;
    }
    ULONG no_drain = mode == WRITE_NV_MEMORY_FLAG_FLUSH && (flags & WRITE_NV_MEMORY_FLAG_NO_DRAIN);
    memmove(destination, source, size);
    return RtlFlushNonVolatileMemory(token, destination, size, no_drain ? FLUSH_NV_MEMORY_IN_FLAG_NO_DRAIN : 0);
}

NTSTATUS NTAPI RtlFillNonVolatileMemory(PVOID token, void *destination, SIZE_T size, UCHAR value, ULONG flags)
{
    if (!((ULONG_PTR)token & NV_TOKEN))
        return STATUS_INVALID_PARAMETER;
    ULONG mode = flags & 3;
    if (mode != WRITE_NV_MEMORY_FLAG_FLUSH && !(flags & WRITE_NV_MEMORY_FLAG_NON_TEMPORAL)) {
        memset(destination, value, size);
        return STATUS_SUCCESS;
    }
    if (mode != WRITE_NV_MEMORY_FLAG_FLUSH && size >= 8) {
        RtlFillMemoryNonTemporal(destination, size, value);
        return STATUS_SUCCESS;
    }
    ULONG no_drain = mode == WRITE_NV_MEMORY_FLAG_FLUSH && (flags & WRITE_NV_MEMORY_FLAG_NO_DRAIN);
    memset(destination, value, size);
    return RtlFlushNonVolatileMemory(token, destination, size, no_drain ? FLUSH_NV_MEMORY_IN_FLAG_NO_DRAIN : 0);
}
