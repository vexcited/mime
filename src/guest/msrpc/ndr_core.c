#include "engine.h"

#define NDR_POOL_TAG 'McpR'

#define RPC_NT_INVALID_TAG ((NTSTATUS)0xC0020022L)
#define RPC_NT_INVALID_BOUND ((NTSTATUS)0xC0020023L)
#define RPC_NT_UNSUPPORTED_TYPE ((NTSTATUS)0xC0020041L)
#define RPC_NT_INTERNAL_ERROR ((NTSTATUS)0xC0020043L)
#define RPC_NT_SS_IN_NULL_CONTEXT ((NTSTATUS)0xC0030004L)
#define RPC_NT_NULL_REF_POINTER ((NTSTATUS)0xC0030009L)
#define RPC_NT_ENUM_VALUE_OUT_OF_RANGE ((NTSTATUS)0xC003000AL)
#define RPC_NT_BYTE_COUNT_TOO_SMALL ((NTSTATUS)0xC003000BL)
#define RPC_NT_BAD_STUB_DATA ((NTSTATUS)0xC003000CL)

void *NdrpPoolAllocate(SIZE_T size)
{
    return ExAllocatePool2(POOL_FLAG_PAGED, size ? size : 1, NDR_POOL_TAG);
}

void NdrpPoolFree(void *memory)
{
    if (memory)
        ExFreePoolWithTag(memory, NDR_POOL_TAG);
}

/*
 * the engine names its failures the way rpcrt4 does. the kernel runtime raises the same failures as statuses, and the
 * codes of the serialization services as they are.
 */
DECLSPEC_NORETURN void RPC_ENTRY RpcRaiseException(RPC_STATUS status)
{
    static const struct {
        RPC_STATUS Error;
        NTSTATUS Status;
    } map[] = {
        {RPC_S_OUT_OF_MEMORY, STATUS_NO_MEMORY},
        {RPC_S_INVALID_ARG, STATUS_INVALID_PARAMETER},
        {RPC_X_INVALID_BUFFER, STATUS_INVALID_USER_BUFFER},
        {RPC_S_UNSUPPORTED_TYPE, RPC_NT_UNSUPPORTED_TYPE},
        {RPC_S_INVALID_TAG, RPC_NT_INVALID_TAG},
        {RPC_S_INVALID_BOUND, RPC_NT_INVALID_BOUND},
        {RPC_S_INTERNAL_ERROR, RPC_NT_INTERNAL_ERROR},
        {RPC_X_SS_IN_NULL_CONTEXT, RPC_NT_SS_IN_NULL_CONTEXT},
        {RPC_X_NULL_REF_POINTER, RPC_NT_NULL_REF_POINTER},
        {RPC_X_ENUM_VALUE_OUT_OF_RANGE, RPC_NT_ENUM_VALUE_OUT_OF_RANGE},
        {RPC_X_BYTE_COUNT_TOO_SMALL, RPC_NT_BYTE_COUNT_TOO_SMALL},
        {RPC_X_BAD_STUB_DATA, RPC_NT_BAD_STUB_DATA},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(map); i++)
        if (map[i].Error == status)
            ExRaiseStatus(map[i].Status);
    ExRaiseStatus((NTSTATUS)status);
}

/* ------------------------------------------------------------------ simple types */

/* indexed by format character, zero for characters that are not simple types. */
#define SIMPLE_ROWS(first, second)                                                                                    \
    [FC_BYTE] = first, [FC_CHAR] = first, [FC_SMALL] = first, [FC_USMALL] = first, [FC_WCHAR] = second,                \
    [FC_SHORT] = second, [FC_USHORT] = second

const uchar NdrSimpleAlign[0x100] = {
    SIMPLE_ROWS(0, 1),
    [FC_LONG] = 3,
    [FC_ULONG] = 3,
    [FC_FLOAT] = 3,
    [FC_HYPER] = 7,
    [FC_DOUBLE] = 7,
    [FC_ENUM16] = 1,
    [FC_ENUM32] = 3,
    [FC_IGNORE] = 3,
    [FC_ERROR_STATUS_T] = 3,
    [FC_POINTER] = 3,
    [FC_INT3264] = 3,
    [FC_UINT3264] = 3,
};

const uchar NdrSimpleWire[0x100] = {
    SIMPLE_ROWS(1, 2),
    [FC_LONG] = 4,
    [FC_ULONG] = 4,
    [FC_FLOAT] = 4,
    [FC_HYPER] = 8,
    [FC_DOUBLE] = 8,
    [FC_ENUM16] = 2,
    [FC_ENUM32] = 4,
    [FC_IGNORE] = 4,
    [FC_ERROR_STATUS_T] = 4,
    [FC_POINTER] = 4,
    [FC_INT3264] = 4,
    [FC_UINT3264] = 4,
};

const uchar NdrSimpleMem[0x100] = {
    SIMPLE_ROWS(1, 2),
    [FC_LONG] = 4,
    [FC_ULONG] = 4,
    [FC_FLOAT] = 4,
    [FC_HYPER] = 8,
    [FC_DOUBLE] = 8,
    [FC_ENUM16] = 4,
    [FC_ENUM32] = 4,
    [FC_IGNORE] = sizeof(void *),
    [FC_ERROR_STATUS_T] = 4,
    [FC_POINTER] = sizeof(void *),
    [FC_INT3264] = sizeof(INT_PTR),
    [FC_UINT3264] = sizeof(INT_PTR),
};

/* ------------------------------------------------------------------ allocation */

void *NdrpAlloc(PMIDL_STUB_MESSAGE m, SIZE_T size)
{
    void *p = m->pfnAllocate ? m->pfnAllocate(size) : nullptr;
    if (!p)
        NDR_RAISE(RPC_S_OUT_OF_MEMORY);
    return p;
}

void NdrpFree(PMIDL_STUB_MESSAGE m, void *memory)
{
    if (memory && m->pfnFree)
        m->pfnFree(memory);
}

/* pointers into the buffer being decoded are not the engine's to free. */
BOOL NdrpInBuffer(PMIDL_STUB_MESSAGE m, const void *memory)
{
    return m->BufferStart && (const uchar *)memory >= m->BufferStart && (const uchar *)memory <= m->BufferEnd;
}

/* ------------------------------------------------------------------ what the kernel does not serialize */

/* no com in the kernel: the walker refuses an interface pointer when there are no hooks. */
const NDR_OLE_HOOKS *NdrpOleHooks(void)
{
    return nullptr;
}

/* a context handle belongs to a call and its binding, a serialized type has neither. */
void NdrpContextHandle(NDRC *c, uchar **memory, PFORMAT_STRING format)
{
    NDR_RAISE(RPC_X_SS_IN_NULL_CONTEXT);
}

/* ------------------------------------------------------------------ full pointers */

/*
 * two hashes: pointer to ref id and to what was done with it, and ref id to the pointer the wire named by it. the
 * public fields hold the hashes.
 */
#define FP_PTR_STATE_FREED 0x20

typedef struct FP_REFID {
    struct FP_REFID *Next;
    void *Pointer;
    ULONG RefId;
    unsigned char State;
} FP_REFID;

static ULONG fp_hash_pointer(PFULL_PTR_XLAT_TABLES t, const void *pointer)
{
    return (ULONG)(((ULONG_PTR)pointer >> 4) & t->PointerToRefId.HashMask);
}

static void *fp_alloc(SIZE_T size)
{
    void *p = NdrpPoolAllocate(size);
    if (!p)
        NDR_RAISE(RPC_S_OUT_OF_MEMORY);
    return p;
}

void RPC_ENTRY NdrFullPointerXlatFree(PFULL_PTR_XLAT_TABLES tables)
{
    if (!tables)
        return;
    if (tables->PointerToRefId.XlatTable) {
        for (ULONG i = 0; i < tables->PointerToRefId.NumberOfBuckets; i++) {
            PFULL_PTR_TO_REFID_ELEMENT e = tables->PointerToRefId.XlatTable[i];
            while (e) {
                PFULL_PTR_TO_REFID_ELEMENT next = e->Next;
                NdrpPoolFree(e);
                e = next;
            }
        }
        NdrpPoolFree(tables->PointerToRefId.XlatTable);
    }
    FP_REFID **buckets = (FP_REFID **)tables->RefIdToPointer.XlatTable;
    if (buckets) {
        for (ULONG i = 0; i < tables->RefIdToPointer.NumberOfEntries; i++) {
            FP_REFID *e = buckets[i];
            while (e) {
                FP_REFID *next = e->Next;
                NdrpPoolFree(e);
                e = next;
            }
        }
        NdrpPoolFree(buckets);
    }
    NdrpPoolFree(tables);
}

/* nullptr when there is no memory, for either side: the caller decides what that is worth. */
PFULL_PTR_XLAT_TABLES RPC_ENTRY NdrFullPointerXlatInit(ULONG pointers, XLAT_SIDE side)
{
    /* the pointer count sizes the tables, rounded up to a power of two, 128 when zero. */
    ULONG buckets = 128;
    if (pointers) {
        buckets = 1;
        while (buckets < pointers && buckets < 0x80000000u)
            buckets <<= 1;
    }
    PFULL_PTR_XLAT_TABLES t = NdrpPoolAllocate(sizeof(*t));
    if (t) {
        t->PointerToRefId.XlatTable = NdrpPoolAllocate(buckets * sizeof(void *));
        t->RefIdToPointer.XlatTable = NdrpPoolAllocate(buckets * sizeof(void *));
    }
    if (!t || !t->PointerToRefId.XlatTable || !t->RefIdToPointer.XlatTable) {
        NdrFullPointerXlatFree(t);
        return nullptr;
    }
    t->PointerToRefId.NumberOfBuckets = buckets;
    t->PointerToRefId.HashMask = buckets - 1;
    t->RefIdToPointer.NumberOfEntries = buckets;
    t->NextRefId = 1;
    t->XlatSide = side;
    return t;
}

static PFULL_PTR_TO_REFID_ELEMENT fp_find_pointer(PFULL_PTR_XLAT_TABLES t, void *pointer)
{
    for (PFULL_PTR_TO_REFID_ELEMENT e = t->PointerToRefId.XlatTable[fp_hash_pointer(t, pointer)]; e; e = e->Next)
        if (e->Pointer == pointer)
            return e;
    return nullptr;
}

static PFULL_PTR_TO_REFID_ELEMENT fp_add_pointer(PFULL_PTR_XLAT_TABLES t, void *pointer)
{
    PFULL_PTR_TO_REFID_ELEMENT e = fp_alloc(sizeof(*e));
    ULONG slot = fp_hash_pointer(t, pointer);
    e->Pointer = pointer;
    e->Next = t->PointerToRefId.XlatTable[slot];
    t->PointerToRefId.XlatTable[slot] = e;
    return e;
}

static FP_REFID *fp_find_refid(PFULL_PTR_XLAT_TABLES t, ULONG refid, BOOL create)
{
    FP_REFID **buckets = (FP_REFID **)t->RefIdToPointer.XlatTable;
    ULONG slot = refid & (t->RefIdToPointer.NumberOfEntries - 1);
    for (FP_REFID *e = buckets[slot]; e; e = e->Next)
        if (e->RefId == refid)
            return e;
    if (!create)
        return nullptr;
    FP_REFID *e = fp_alloc(sizeof(*e));
    e->RefId = refid;
    e->Next = buckets[slot];
    buckets[slot] = e;
    return e;
}

static ULONG fp_next_id(PFULL_PTR_XLAT_TABLES t)
{
    /* ids are 31 bits, running out means the wire is lying. */
    ULONG id = t->NextRefId & 0x7FFFFFFF;
    t->NextRefId++;
    if (!id)
        NDR_RAISE(RPC_X_BAD_STUB_DATA);
    return id;
}

/* 1 when the pointer is null or the queried action was already done, with its id. */
int RPC_ENTRY NdrFullPointerQueryPointer(PFULL_PTR_XLAT_TABLES tables, void *pointer, unsigned char query,
                                         ULONG *ref_id)
{
    if (!pointer) {
        if (ref_id)
            *ref_id = 0;
        return 1;
    }
    if (!tables)
        NDR_RAISE(RPC_S_OUT_OF_MEMORY);
    PFULL_PTR_TO_REFID_ELEMENT e = fp_find_pointer(tables, pointer);
    if (e) {
        if (query & e->State) {
            if (ref_id)
                *ref_id = e->RefId;
            return 1;
        }
        if (ref_id && !e->RefId)
            e->RefId = fp_next_id(tables);
        e->State |= query;
    } else {
        e = fp_add_pointer(tables, pointer);
        e->State |= query;
        if (ref_id)
            e->RefId = fp_next_id(tables);
    }
    if (!ref_id)
        return 0;
    *ref_id = e->RefId;
    if (tables->XlatSide == XLAT_CLIENT) {
        /* whoever answers with this id gets the pointer back. */
        FP_REFID *r = fp_find_refid(tables, e->RefId, TRUE);
        r->Pointer = pointer;
    }
    return 0;
}

/* 1 when the id is null or the queried action was already done, with the pointer it was given. */
int RPC_ENTRY NdrFullPointerQueryRefId(PFULL_PTR_XLAT_TABLES tables, ULONG ref_id, unsigned char query, void **pointer)
{
    if (!ref_id)
        return 1;
    if (!tables)
        NDR_RAISE(RPC_S_OUT_OF_MEMORY);
    if (ref_id >= tables->NextRefId) {
        ULONG next = (ref_id + 1) & 0x7FFFFFFF;
        tables->NextRefId = next;
        if (next < ref_id)
            NDR_RAISE(RPC_X_BAD_STUB_DATA);
    }
    FP_REFID *r = fp_find_refid(tables, ref_id, TRUE);
    if (pointer)
        *pointer = r->Pointer;
    if (!(r->State & query)) {
        r->State |= query;
        return 0;
    }
    return 1;
}

void RPC_ENTRY NdrFullPointerInsertRefId(PFULL_PTR_XLAT_TABLES tables, ULONG ref_id, void *pointer)
{
    if (!tables)
        NDR_RAISE(RPC_S_OUT_OF_MEMORY);
    FP_REFID *r = fp_find_refid(tables, ref_id, FALSE);
    if (!r)
        NDR_RAISE(RPC_S_INTERNAL_ERROR);
    r->Pointer = pointer;
    if (tables->XlatSide == XLAT_SERVER && pointer)
        fp_add_pointer(tables, pointer)->RefId = ref_id;
}

/* 1 when the memory is to be freed now, 0 when another pointer to it was already freed. */
int RPC_ENTRY NdrFullPointerFree(PFULL_PTR_XLAT_TABLES tables, void *pointer)
{
    if (!pointer)
        return 0;
    if (!tables)
        NDR_RAISE(RPC_S_OUT_OF_MEMORY);
    PFULL_PTR_TO_REFID_ELEMENT e = fp_find_pointer(tables, pointer);
    if (!e) {
        fp_add_pointer(tables, pointer)->State = FP_PTR_STATE_FREED;
        return 1;
    }
    if (!(e->State & FP_PTR_STATE_FREED)) {
        e->State |= FP_PTR_STATE_FREED;
        return 1;
    }
    return 0;
}
