#include "../ntos.h"

/* the pool routines and interlocked lists of drivers that the pool and list code of the kernel lacked. */
#define POOL_FLAG_USE_QUOTA_ 0x0001ull
#define POOL_FLAG_RAISE_ON_FAILURE_ 0x0020ull
#define POOL_FLAG_TYPES 0x01C0ull
#define POOL_FLAG_INVALID 0xFFFFFFFFFFFFF810ull
#define POOL_QUOTA_FAIL_INSTEAD_OF_RAISE_ 8
#define POOL_RAISE_IF_ALLOCATION_FAILURE_ 16
#define POOL_EXTENDED_PARAMETER_PRIORITY 1
#define POOL_EXTENDED_PARAMETER_SECURE_POOL 2
#define POOL_EXTENDED_PARAMETER_NUMA_NODE 3

typedef struct {
    ULONG64 Type : 8;
    ULONG64 Optional : 1;
    ULONG64 Reserved : 55;
    union {
        ULONG64 Reserved2;
        PVOID Reserved3;
        ULONG Priority;
        PVOID SecurePoolParams;
        ULONG PreferredNode;
    };
} POOL_EXTENDED_PARAMETER;

/* ExAllocatePool3: one pool type, a tag, and parameters each of a kind it knows; secure pool mime has none of. */
PVOID NTAPI ExAllocatePool3(ULONG64 flags, SIZE_T size, ULONG tag, const POOL_EXTENDED_PARAMETER *params,
                            ULONG count)
{
    ULONG64 type = flags & POOL_FLAG_TYPES;
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    if (type && !(type & (type - 1)) && !(flags & POOL_FLAG_INVALID) && tag) {
        status = STATUS_SUCCESS;
        for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
            switch (params[i].Type) {
            case POOL_EXTENDED_PARAMETER_PRIORITY:
                if (params[i].Priority & ~0x30u || params[i].Priority == 0x30)
                    status = STATUS_INVALID_PARAMETER;
                break;
            case POOL_EXTENDED_PARAMETER_SECURE_POOL:
                status = flags == 0x40 && count == 1 && params[i].SecurePoolParams ? STATUS_INSUFFICIENT_RESOURCES
                                                                                    : STATUS_INVALID_PARAMETER;
                break;
            case POOL_EXTENDED_PARAMETER_NUMA_NODE:
                if ((params[i].PreferredNode & 0x7FFFFFFF) > 1)
                    status = STATUS_INVALID_PARAMETER;
                break;
            default:
                if (!params[i].Optional)
                    status = STATUS_INVALID_PARAMETER;
                break;
            }
        }
    }
    if (!NT_SUCCESS(status)) {
        if (flags & POOL_FLAG_RAISE_ON_FAILURE_)
            ExRaiseStatus(status);
        return nullptr;
    }
    return ExAllocatePool2(flags, size, tag);
}

/* the caller frees with the same secure pool parameters it allocated with, and mime gave none. */
void NTAPI ExFreePool2(PVOID p, ULONG tag, const POOL_EXTENDED_PARAMETER *params, ULONG count)
{
    for (ULONG i = 0; i < count; i++)
        if (params[i].Type != POOL_EXTENDED_PARAMETER_SECURE_POOL || count != 1)
            KeBugCheckEx(0xC2, 0xA0, (ULONG_PTR)p, (ULONG_PTR)params, params[i].Type); /* BAD_POOL_CALLER. */
    ExFreePoolWithTag(p, tag);
}

/* the quota of the process is charged, and a failure raises unless the type says to fail instead. */
PVOID NTAPI ExAllocatePoolWithQuotaTag(POOL_TYPE type, SIZE_T size, ULONG tag)
{
    BOOLEAN quiet = ((ULONG)type & POOL_QUOTA_FAIL_INSTEAD_OF_RAISE_) != 0;
    ULONG64 flags = POOL_FLAG_USE_QUOTA_ | POOL_FLAG_UNINITIALIZED | (((ULONG)type & 1) ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED);
    PVOID p = ExAllocatePool2(flags, size, tag ? tag : KI_TAG('N', 'o', 'n', 'e'));
    if (!p && !quiet)
        ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
    return p;
}

PVOID NTAPI ExAllocatePoolWithQuota(POOL_TYPE type, SIZE_T size)
{
    return ExAllocatePoolWithQuotaTag(type, size, 0);
}

/* the priority only says how hard to try under low memory, which a successful allocation never needed. */
PVOID NTAPI ExAllocatePoolWithTagPriority(POOL_TYPE type, SIZE_T size, ULONG tag, ULONG priority)
{
    return ExAllocatePoolWithTag(type, size, tag);
}

/* ---------------------------------------------------------------- interlocked lists */

PLIST_ENTRY NTAPI ExInterlockedInsertHeadList(PLIST_ENTRY head, PLIST_ENTRY entry, PKSPIN_LOCK lock)
{
    KIRQL irql;
    KeAcquireSpinLock(lock, &irql);
    PLIST_ENTRY first = IsListEmpty(head) ? nullptr : head->Flink;
    InsertHeadList(head, entry);
    KeReleaseSpinLock(lock, irql);
    return first;
}

PLIST_ENTRY NTAPI ExInterlockedInsertTailList(PLIST_ENTRY head, PLIST_ENTRY entry, PKSPIN_LOCK lock)
{
    KIRQL irql;
    KeAcquireSpinLock(lock, &irql);
    PLIST_ENTRY last = IsListEmpty(head) ? nullptr : head->Blink;
    InsertTailList(head, entry);
    KeReleaseSpinLock(lock, irql);
    return last;
}

PLIST_ENTRY NTAPI ExInterlockedRemoveHeadList(PLIST_ENTRY head, PKSPIN_LOCK lock)
{
    KIRQL irql;
    KeAcquireSpinLock(lock, &irql);
    PLIST_ENTRY first = IsListEmpty(head) ? nullptr : RemoveHeadList(head);
    KeReleaseSpinLock(lock, irql);
    return first;
}

PSINGLE_LIST_ENTRY NTAPI ExInterlockedPushEntryList(PSINGLE_LIST_ENTRY head, PSINGLE_LIST_ENTRY entry,
                                                    PKSPIN_LOCK lock)
{
    KIRQL irql;
    KeAcquireSpinLock(lock, &irql);
    PSINGLE_LIST_ENTRY first = head->Next;
    entry->Next = first;
    head->Next = entry;
    KeReleaseSpinLock(lock, irql);
    return first;
}

PSINGLE_LIST_ENTRY NTAPI ExInterlockedPopEntryList(PSINGLE_LIST_ENTRY head, PKSPIN_LOCK lock)
{
    KIRQL irql;
    KeAcquireSpinLock(lock, &irql);
    PSINGLE_LIST_ENTRY first = head->Next;
    if (first)
        head->Next = first->Next;
    KeReleaseSpinLock(lock, irql);
    return first;
}

ULONG NTAPI ExInterlockedAddUlong(PULONG addend, ULONG increment, PKSPIN_LOCK lock)
{
    KIRQL irql;
    KeAcquireSpinLock(lock, &irql);
    ULONG old = *addend;
    *addend = old + increment;
    KeReleaseSpinLock(lock, irql);
    return old;
}

LARGE_INTEGER NTAPI ExInterlockedAddLargeInteger(PLARGE_INTEGER addend, LARGE_INTEGER increment, PKSPIN_LOCK lock)
{
    KIRQL irql;
    KeAcquireSpinLock(lock, &irql);
    LARGE_INTEGER old = *addend;
    addend->QuadPart += increment.QuadPart;
    KeReleaseSpinLock(lock, irql);
    return old;
}
