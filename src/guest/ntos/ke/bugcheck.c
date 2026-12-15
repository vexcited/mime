#include "../ntos.h"

/*
 * the bug check code and its four parameters, which windows fills as it stops and the callbacks of drivers read. a
 * bug check here stops at once, see KeBugCheckEx, and calls none of them.
 */
ULONG_PTR KiBugCheckData[5];

typedef void(NTAPI *PKBUGCHECK_CALLBACK_ROUTINE)(PVOID buffer, ULONG length);

/* KBUGCHECK_CALLBACK_RECORD as the wdk lays it out, the driver's own memory. */
typedef struct _KBUGCHECK_CALLBACK_RECORD {
    LIST_ENTRY Entry;
    PKBUGCHECK_CALLBACK_ROUTINE CallbackRoutine;
    PVOID Buffer;
    ULONG Length;
    PUCHAR Component;
    ULONG_PTR Checksum;
    UCHAR State;
} KBUGCHECK_CALLBACK_RECORD, *PKBUGCHECK_CALLBACK_RECORD;
MIME_FIELD_AT(KBUGCHECK_CALLBACK_RECORD, State, 0x38);

#define BUFFER_EMPTY 0
#define BUFFER_INSERTED 1

/* the callbacks a bug check calls with the buffer of their dump. mime writes no dump, so they are kept for the driver. */
static KSPIN_LOCK g_callback_lock;
static LIST_ENTRY g_callbacks = {&g_callbacks, &g_callbacks};
static PKSPIN_LOCK g_callback_lock_ptr = &g_callback_lock;
static PLIST_ENTRY g_callbacks_head = &g_callbacks;

void KeAdoptBugCheckCallbackList(PKSPIN_LOCK lock, PLIST_ENTRY head)
{
    if (!lock || !head || g_callbacks_head == head)
        return;
    KIRQL irql = KfRaiseIrql(HIGH_LEVEL);
    KeAcquireSpinLockAtDpcLevel(&g_callback_lock);
    KeAcquireSpinLockAtDpcLevel(lock);
    while (!IsListEmpty(&g_callbacks)) {
        PLIST_ENTRY e = RemoveHeadList(&g_callbacks);
        InsertTailList(head, e);
    }
    g_callback_lock_ptr = lock;
    g_callbacks_head = head;
    KeReleaseSpinLockFromDpcLevel(lock);
    KeReleaseSpinLockFromDpcLevel(&g_callback_lock);
    KeLowerIrql(irql);
}

BOOLEAN NTAPI KeRegisterBugCheckCallback(PKBUGCHECK_CALLBACK_RECORD record, PKBUGCHECK_CALLBACK_ROUTINE routine,
                                         PVOID buffer, ULONG length, PUCHAR component)
{
    KIRQL irql = KfRaiseIrql(HIGH_LEVEL);
    PKSPIN_LOCK lock = g_callback_lock_ptr;
    PLIST_ENTRY head = g_callbacks_head;
    KeAcquireSpinLockAtDpcLevel(lock);
    BOOLEAN added = record->State == BUFFER_EMPTY;
    /* a record already on the list, as windows checks, is not added twice. */
    for (PLIST_ENTRY e = head->Flink; added && e != head; e = e->Flink)
        added = e != &record->Entry;
    if (added) {
        record->CallbackRoutine = routine;
        record->Buffer = buffer;
        record->Length = length;
        record->Component = component;
        record->Checksum = (ULONG_PTR)routine + (ULONG_PTR)buffer + length + (ULONG_PTR)component;
        record->State = BUFFER_INSERTED;
        InsertHeadList(head, &record->Entry);
    }
    KeReleaseSpinLockFromDpcLevel(lock);
    KeLowerIrql(irql);
    return added;
}

BOOLEAN NTAPI KeDeregisterBugCheckCallback(PKBUGCHECK_CALLBACK_RECORD record)
{
    KIRQL irql = KfRaiseIrql(HIGH_LEVEL);
    PKSPIN_LOCK lock = g_callback_lock_ptr;
    KeAcquireSpinLockAtDpcLevel(lock);
    BOOLEAN removed = record->State == BUFFER_INSERTED;
    if (removed) {
        record->State = BUFFER_EMPTY;
        RemoveEntryList(&record->Entry);
    }
    KeReleaseSpinLockFromDpcLevel(lock);
    KeLowerIrql(irql);
    return removed;
}

/* the ranges a driver asks a triage dump to keep, KTRIAGE_DUMP_DATA_ARRAY of the wdk. */
typedef struct _KADDRESS_RANGE {
    PVOID Address;
    SIZE_T Size;
} KADDRESS_RANGE;

typedef struct _KTRIAGE_DUMP_DATA_ARRAY {
    LIST_ENTRY List;
    ULONG NumBlocksUsed;
    ULONG NumBlocksTotal;
    ULONG DataSize;
    ULONG MaxDataSize;
    ULONG ComponentNameBufferLength;
    PUCHAR ComponentName;
    KADDRESS_RANGE Blocks[1];
} KTRIAGE_DUMP_DATA_ARRAY, *PKTRIAGE_DUMP_DATA_ARRAY;
MIME_FIELD_AT(KTRIAGE_DUMP_DATA_ARRAY, Blocks, 0x30);

#define TRIAGE_MAXIMUM_DATA 0x2000000

NTSTATUS NTAPI KeInitializeTriageDumpDataArray(PKTRIAGE_DUMP_DATA_ARRAY array, ULONG size)
{
    if (!array)
        return STATUS_INVALID_PARAMETER;
    if (size < 0x40)
        return STATUS_BUFFER_TOO_SMALL;
    InitializeListHead(&array->List);
    array->NumBlocksTotal = (size - offsetof(KTRIAGE_DUMP_DATA_ARRAY, Blocks)) / sizeof(KADDRESS_RANGE);
    array->NumBlocksUsed = 0;
    array->DataSize = 0;
    array->MaxDataSize = TRIAGE_MAXIMUM_DATA;
    array->ComponentNameBufferLength = 0;
    array->ComponentName = nullptr;
    return STATUS_SUCCESS;
}

static BOOLEAN range_valid(ULONG_PTR address, SIZE_T size)
{
    return address + size >= address;
}

/* KiValidateTriageDumpDataArray: an array whose counts and links are its own. */
static BOOLEAN array_valid(PKTRIAGE_DUMP_DATA_ARRAY array)
{
    if (array->NumBlocksUsed > array->NumBlocksTotal || (ULONG64)array->NumBlocksTotal * sizeof(KADDRESS_RANGE) > 0xFFFFFFFF)
        return FALSE;
    if (!array->List.Flink || !array->List.Blink || array->List.Flink->Blink != &array->List ||
        array->List.Blink->Flink != &array->List)
        return FALSE;
    ULONG total = 0;
    for (ULONG i = 0; i < array->NumBlocksUsed; i++) {
        if (array->Blocks[i].Size > 0xFFFFFFFF || total + (ULONG)array->Blocks[i].Size < total)
            return FALSE;
        total += (ULONG)array->Blocks[i].Size;
    }
    return array->DataSize == total && total <= array->MaxDataSize;
}

/* the part of the range no block holds yet is added as a block of its own. */
NTSTATUS NTAPI KeAddTriageDumpDataBlock(PKTRIAGE_DUMP_DATA_ARRAY array, PVOID address, SIZE_T size)
{
    if (!array || !array_valid(array) || !range_valid((ULONG_PTR)address, size))
        return STATUS_INVALID_PARAMETER;
    if (!address)
        return STATUS_SUCCESS;
    ULONG_PTR start = (ULONG_PTR)address, end = start + size;
    for (ULONG i = 0; i < array->NumBlocksUsed; i++) {
        ULONG_PTR block = (ULONG_PTR)array->Blocks[i].Address, block_end = block + array->Blocks[i].Size;
        if (start >= block_end || end <= block)
            continue;
        if (start < block) {
            if (end <= block_end)
                end = block;
        } else {
            if (end <= block_end)
                return STATUS_SUCCESS;
            start = block_end;
        }
    }
    if (array->NumBlocksUsed == array->NumBlocksTotal)
        return STATUS_BUFFER_TOO_SMALL;
    if (end - start > array->MaxDataSize - array->DataSize)
        return STATUS_INSUFFICIENT_RESOURCES;
    array->Blocks[array->NumBlocksUsed].Address = (PVOID)start;
    array->Blocks[array->NumBlocksUsed].Size = end - start;
    array->NumBlocksUsed++;
    array->DataSize += (ULONG)(end - start);
    return STATUS_SUCCESS;
}
