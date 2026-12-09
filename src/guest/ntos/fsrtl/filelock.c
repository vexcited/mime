#include "fsrtl.h"

/*
 * the byte range locks of a file, the FILE_LOCK package file systems use. the granted locks of a file are kept in two
 * lists sorted by their first byte, exclusive and shared, and the lock irps that wait for a range in a third, in the
 * order they came. conflicts are windows': an exclusive request conflicts with every overlapping lock; a shared one
 * with the overlapping exclusive locks of another owner, an owner being the file object, the process and the key; a
 * zero length lock conflicts with nothing of zero length. a read is refused by an overlapping exclusive lock of
 * another owner, a write also by any overlapping shared lock.
 */
#define STATUS_RANGE_NOT_LOCKED ((NTSTATUS)0xC000007EL)
#define STATUS_LOCK_NOT_GRANTED ((NTSTATUS)0xC0000055L)
#define STATUS_INVALID_LOCK_RANGE ((NTSTATUS)0xC00001A1L)

typedef struct _LOCK_INFO {
    ULONG64 LowestLockOffset; /* below this byte no lock lies. */
    PCOMPLETE_LOCK_IRP_ROUTINE CompleteLockIrpRoutine;
    PUNLOCK_ROUTINE UnlockRoutine;
    KSPIN_LOCK SpinLock;
    LIST_ENTRY Shared;
    LIST_ENTRY Exclusive;
    LIST_ENTRY Waiting;
} LOCK_INFO, *PLOCK_INFO;

typedef struct _GRANTED_LOCK {
    LIST_ENTRY Links;
    FILE_LOCK_INFO Info;
} GRANTED_LOCK;

typedef struct _WAITING_LOCK {
    LIST_ENTRY Links;
    PIRP Irp;
    PVOID Context;
    PFILE_LOCK FileLock;
} WAITING_LOCK;

#define LOCK_TAG KI_TAG('F', 'S', 'l', 'k')

static BOOLEAN overlaps(const FILE_LOCK_INFO *a, ULONG64 start, ULONG64 length)
{
    ULONG64 end = start + length - 1, a_start = a->StartingByte.QuadPart, a_end = a->EndingByte.QuadPart;
    /* a zero length range at 0 ends at -1, which would reach every byte. */
    if ((!length && !start) || (!a->Length.QuadPart && !a_start))
        return FALSE;
    return a_start <= end && a_end >= start;
}

static BOOLEAN same_owner(const FILE_LOCK_INFO *a, PFILE_OBJECT file, PVOID process, ULONG key)
{
    return a->FileObject == file && a->ProcessId == process && a->Key == key;
}

static BOOLEAN exclusive_conflict(PLOCK_INFO info, const FILE_LOCK_INFO *wanted)
{
    ULONG64 start = wanted->StartingByte.QuadPart, length = wanted->Length.QuadPart;
    for (PLIST_ENTRY e = info->Exclusive.Flink; e != &info->Exclusive; e = e->Flink) {
        GRANTED_LOCK *g = CONTAINING_RECORD(e, GRANTED_LOCK, Links);
        if (overlaps(&g->Info, start, length) && (length || g->Info.Length.QuadPart) &&
            (wanted->ExclusiveLock || !same_owner(&g->Info, wanted->FileObject, wanted->ProcessId, wanted->Key)))
            return TRUE;
    }
    if (!wanted->ExclusiveLock)
        return FALSE;
    for (PLIST_ENTRY e = info->Shared.Flink; e != &info->Shared; e = e->Flink) {
        GRANTED_LOCK *g = CONTAINING_RECORD(e, GRANTED_LOCK, Links);
        if (overlaps(&g->Info, start, length) && (length || g->Info.Length.QuadPart))
            return TRUE;
    }
    return FALSE;
}

static void insert_sorted(PLIST_ENTRY head, GRANTED_LOCK *g)
{
    PLIST_ENTRY e = head->Flink;
    while (e != head && (ULONG64)CONTAINING_RECORD(e, GRANTED_LOCK, Links)->Info.StartingByte.QuadPart <=
                            (ULONG64)g->Info.StartingByte.QuadPart)
        e = e->Flink;
    InsertTailList(e, &g->Links);
}

static void reset_lowest(PLOCK_INFO info)
{
    ULONG64 lowest = ~0ull;
    PLIST_ENTRY heads[2] = {&info->Exclusive, &info->Shared};
    for (ULONG i = 0; i < 2; i++)
        if (!IsListEmpty(heads[i])) {
            ULONG64 first = CONTAINING_RECORD(heads[i]->Flink, GRANTED_LOCK, Links)->Info.StartingByte.QuadPart;
            if (first < lowest)
                lowest = first;
        }
    info->LowestLockOffset = lowest;
}

static PLOCK_INFO lock_info(PFILE_LOCK lock)
{
    PLOCK_INFO info = lock->LockInformation;
    if (info)
        return info;
    info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info), LOCK_TAG);
    if (!info)
        return nullptr;
    info->LowestLockOffset = ~0ull;
    info->CompleteLockIrpRoutine = lock->CompleteLockIrpRoutine;
    info->UnlockRoutine = lock->UnlockRoutine;
    KeInitializeSpinLock(&info->SpinLock);
    InitializeListHead(&info->Shared);
    InitializeListHead(&info->Exclusive);
    InitializeListHead(&info->Waiting);
    PVOID expected = nullptr;
    if (!__atomic_compare_exchange_n(&lock->LockInformation, &expected, info, FALSE, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE)) {
        ExFreePoolWithTag(info, LOCK_TAG);
        return expected;
    }
    return info;
}

/* hands an answered lock irp back through the file system's routine, or completes it. */
static NTSTATUS complete_lock_irp(PLOCK_INFO info, PVOID context, PIRP irp, NTSTATUS status, PFILE_OBJECT file)
{
    if (info->CompleteLockIrpRoutine) {
        if (file)
            file->LastLock = nullptr;
        irp->IoStatus.Status = status;
        return info->CompleteLockIrpRoutine(context, irp);
    }
    irp->IoStatus.Status = status;
    IofCompleteRequest(irp, IO_DISK_INCREMENT);
    return status;
}

static GRANTED_LOCK *new_granted(const FILE_LOCK_INFO *wanted)
{
    GRANTED_LOCK *g = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*g), LOCK_TAG);
    if (g)
        g->Info = *wanted;
    return g;
}

/* the lock described by the stack location of a waiting irp. */
static void wanted_of_irp(PIRP irp, FILE_LOCK_INFO *wanted)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    FSRTL_STACK_PARAMETERS *p = FsRtlpParameters(stack);
    memset(wanted, 0, sizeof(*wanted));
    wanted->StartingByte = p->LockControl.ByteOffset;
    wanted->Length = *p->LockControl.Length;
    wanted->EndingByte.QuadPart = wanted->StartingByte.QuadPart + wanted->Length.QuadPart - 1;
    wanted->ExclusiveLock = (stack->Flags & SL_EXCLUSIVE_LOCK) != 0;
    wanted->Key = p->LockControl.Key;
    wanted->FileObject = stack->FileObject;
    wanted->ProcessId = IoGetRequestorProcess(irp);
}

static void NTAPI cancel_waiting(PDEVICE_OBJECT device, PIRP irp);

/*
 * after an unlock: the waiting requests that fit now are granted, in the order they came, and completed outside the
 * lock. called and returns with the spin lock held at irql.
 */
static void check_waiting(PLOCK_INFO info, KIRQL *irql)
{
    for (PLIST_ENTRY e = info->Waiting.Flink; e != &info->Waiting;) {
        WAITING_LOCK *w = CONTAINING_RECORD(e, WAITING_LOCK, Links);
        e = e->Flink;
        FILE_LOCK_INFO wanted;
        wanted_of_irp(w->Irp, &wanted);
        if (exclusive_conflict(info, &wanted))
            continue;
        if (!IoSetCancelRoutine(w->Irp, nullptr))
            continue; /* being cancelled: its cancel routine takes it off. */
        GRANTED_LOCK *g = new_granted(&wanted);
        RemoveEntryList(&w->Links);
        NTSTATUS status = g ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
        if (g) {
            insert_sorted(wanted.ExclusiveLock ? &info->Exclusive : &info->Shared, g);
            if ((ULONG64)wanted.StartingByte.QuadPart < info->LowestLockOffset)
                info->LowestLockOffset = wanted.StartingByte.QuadPart;
            wanted.FileObject->LastLock = &g->Info;
        }
        KeReleaseSpinLock(&info->SpinLock, *irql);
        NTSTATUS done = complete_lock_irp(info, w->Context, w->Irp, status, nullptr);
        KeAcquireSpinLock(&info->SpinLock, irql);
        if (g && !NT_SUCCESS(done)) {
            /* the file system failed the completion: the lock it would have had goes. */
            RemoveEntryList(&g->Links);
            ExFreePoolWithTag(g, LOCK_TAG);
            reset_lowest(info);
        }
        ExFreePoolWithTag(w, LOCK_TAG);
        e = info->Waiting.Flink;
    }
}

static void NTAPI cancel_waiting(PDEVICE_OBJECT device, PIRP irp)
{
    IoReleaseCancelSpinLock(irp->CancelIrql);
    PLOCK_INFO info = (PLOCK_INFO)irp->IoStatus.Information;
    KIRQL irql;
    KeAcquireSpinLock(&info->SpinLock, &irql);
    WAITING_LOCK *found = nullptr;
    for (PLIST_ENTRY e = info->Waiting.Flink; e != &info->Waiting; e = e->Flink) {
        WAITING_LOCK *w = CONTAINING_RECORD(e, WAITING_LOCK, Links);
        if (w->Irp == irp) {
            found = w;
            RemoveEntryList(e);
            break;
        }
    }
    KeReleaseSpinLock(&info->SpinLock, irql);
    if (!found)
        return;
    irp->IoStatus.Information = 0;
    complete_lock_irp(info, found->Context, irp, STATUS_CANCELLED, nullptr);
    ExFreePoolWithTag(found, LOCK_TAG);
}

BOOLEAN NTAPI FsRtlPrivateLock(PFILE_LOCK lock, PFILE_OBJECT file, PLARGE_INTEGER offset, PLARGE_INTEGER length,
                               PEPROCESS process, ULONG key, BOOLEAN fail_immediately, BOOLEAN exclusive,
                               PIO_STATUS_BLOCK iosb, PIRP irp, PVOID context, BOOLEAN already_synchronized)
{
    PLOCK_INFO info = lock_info(lock);
    if (!info) {
        if (irp)
            ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
        return FALSE;
    }
    lock->FastIoIsQuestionable = TRUE;
    FILE_LOCK_INFO wanted = {
        .StartingByte = *offset,
        .Length = *length,
        .ExclusiveLock = exclusive,
        .Key = key,
        .FileObject = file,
        .ProcessId = process,
        .EndingByte.QuadPart = offset->QuadPart + length->QuadPart - 1,
    };
    BOOLEAN handled = TRUE;
    if ((ULONG64)wanted.EndingByte.QuadPart < (ULONG64)wanted.StartingByte.QuadPart && length->QuadPart) {
        iosb->Status = STATUS_INVALID_LOCK_RANGE;
    } else {
        KIRQL irql;
        KeAcquireSpinLock(&info->SpinLock, &irql);
        if (!exclusive_conflict(info, &wanted)) {
            GRANTED_LOCK *g = new_granted(&wanted);
            if (!g) {
                KeReleaseSpinLock(&info->SpinLock, irql);
                if (irp)
                    ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
                return FALSE;
            }
            insert_sorted(exclusive ? &info->Exclusive : &info->Shared, g);
            file->LastLock = &g->Info;
            if ((ULONG64)offset->QuadPart < info->LowestLockOffset)
                info->LowestLockOffset = offset->QuadPart;
            iosb->Status = STATUS_SUCCESS;
        } else if (fail_immediately) {
            iosb->Status = STATUS_LOCK_NOT_GRANTED;
        } else if (!irp) {
            handled = FALSE;
        } else {
            WAITING_LOCK *w = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*w), LOCK_TAG);
            if (!w) {
                KeReleaseSpinLock(&info->SpinLock, irql);
                ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
            }
            w->Irp = irp;
            w->Context = context;
            w->FileLock = lock;
            IoMarkIrpPending(irp);
            InsertTailList(&info->Waiting, &w->Links);
            irp->IoStatus.Information = (ULONG_PTR)info;
            IoSetCancelRoutine(irp, cancel_waiting);
            iosb->Status = STATUS_PENDING;
            if (irp->Cancel && IoSetCancelRoutine(irp, nullptr)) {
                RemoveEntryList(&w->Links);
                KeReleaseSpinLock(&info->SpinLock, irql);
                irp->IoStatus.Information = 0;
                complete_lock_irp(info, context, irp, STATUS_CANCELLED, nullptr);
                ExFreePoolWithTag(w, LOCK_TAG);
                return TRUE;
            }
        }
        KeReleaseSpinLock(&info->SpinLock, irql);
    }
    if (!handled)
        return FALSE;
    if (irp && iosb->Status != STATUS_PENDING) {
        ObReferenceObject(file);
        NTSTATUS granted = iosb->Status;
        NTSTATUS status = complete_lock_irp(info, context, irp, granted, file);
        if (!NT_SUCCESS(status) && NT_SUCCESS(granted)) {
            /* the file system refused what it was granted: the lock goes again, without its unlock routine. */
            KIRQL irql;
            KeAcquireSpinLock(&info->SpinLock, &irql);
            PLIST_ENTRY head = exclusive ? &info->Exclusive : &info->Shared;
            for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
                GRANTED_LOCK *g = CONTAINING_RECORD(e, GRANTED_LOCK, Links);
                if (same_owner(&g->Info, file, process, key) && g->Info.StartingByte.QuadPart == offset->QuadPart &&
                    g->Info.Length.QuadPart == length->QuadPart) {
                    RemoveEntryList(e);
                    ExFreePoolWithTag(g, LOCK_TAG);
                    break;
                }
            }
            reset_lowest(info);
            check_waiting(info, &irql);
            KeReleaseSpinLock(&info->SpinLock, irql);
        }
        ObDereferenceObject(file);
        iosb->Status = status;
    }
    return TRUE;
}

NTSTATUS NTAPI FsRtlFastUnlockSingle(PFILE_LOCK lock, PFILE_OBJECT file, PLARGE_INTEGER offset, PLARGE_INTEGER length,
                                     PEPROCESS process, ULONG key, PVOID context, BOOLEAN already_synchronized)
{
    PLOCK_INFO info = lock->LockInformation;
    if (!info)
        return STATUS_RANGE_NOT_LOCKED;
    file->LastLock = nullptr;
    KIRQL irql;
    KeAcquireSpinLock(&info->SpinLock, &irql);
    GRANTED_LOCK *found = nullptr;
    PLIST_ENTRY heads[2] = {&info->Exclusive, &info->Shared};
    for (ULONG i = 0; i < 2 && !found; i++)
        for (PLIST_ENTRY e = heads[i]->Flink; e != heads[i]; e = e->Flink) {
            GRANTED_LOCK *g = CONTAINING_RECORD(e, GRANTED_LOCK, Links);
            if (same_owner(&g->Info, file, process, key) && g->Info.StartingByte.QuadPart == offset->QuadPart &&
                g->Info.Length.QuadPart == length->QuadPart) {
                found = g;
                break;
            }
        }
    if (!found) {
        KeReleaseSpinLock(&info->SpinLock, irql);
        return STATUS_RANGE_NOT_LOCKED;
    }
    RemoveEntryList(&found->Links);
    reset_lowest(info);
    if (info->UnlockRoutine) {
        KeReleaseSpinLock(&info->SpinLock, irql);
        info->UnlockRoutine(context, &found->Info);
        KeAcquireSpinLock(&info->SpinLock, &irql);
    }
    ExFreePoolWithTag(found, LOCK_TAG);
    check_waiting(info, &irql);
    KeReleaseSpinLock(&info->SpinLock, irql);
    return STATUS_SUCCESS;
}

/* every lock of the owner goes, through the unlock routine, and its waiting requests fail as range not locked. */
static NTSTATUS unlock_all(PFILE_LOCK lock, PFILE_OBJECT file, PEPROCESS process, ULONG key, BOOLEAN by_key,
                           PVOID context)
{
    PLOCK_INFO info = lock->LockInformation;
    if (!info)
        return STATUS_RANGE_NOT_LOCKED;
    file->LastLock = nullptr;
    KIRQL irql;
    KeAcquireSpinLock(&info->SpinLock, &irql);
    if (IsListEmpty(&info->Exclusive) && IsListEmpty(&info->Shared)) {
        KeReleaseSpinLock(&info->SpinLock, irql);
        return STATUS_RANGE_NOT_LOCKED;
    }
    PLIST_ENTRY heads[2] = {&info->Shared, &info->Exclusive};
    for (ULONG i = 0; i < 2; i++) {
        for (PLIST_ENTRY e = heads[i]->Flink; e != heads[i];) {
            GRANTED_LOCK *g = CONTAINING_RECORD(e, GRANTED_LOCK, Links);
            e = e->Flink;
            if (g->Info.FileObject != file || g->Info.ProcessId != process || (by_key && g->Info.Key != key))
                continue;
            RemoveEntryList(&g->Links);
            if (info->UnlockRoutine) {
                KeReleaseSpinLock(&info->SpinLock, irql);
                info->UnlockRoutine(context, &g->Info);
                KeAcquireSpinLock(&info->SpinLock, &irql);
                e = heads[i]->Flink;
            }
            ExFreePoolWithTag(g, LOCK_TAG);
        }
    }
    for (PLIST_ENTRY e = info->Waiting.Flink; e != &info->Waiting;) {
        WAITING_LOCK *w = CONTAINING_RECORD(e, WAITING_LOCK, Links);
        e = e->Flink;
        PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(w->Irp);
        if (stack->FileObject != file || IoGetRequestorProcess(w->Irp) != process ||
            (by_key && FsRtlpParameters(stack)->LockControl.Key != key))
            continue;
        if (!IoSetCancelRoutine(w->Irp, nullptr))
            continue;
        RemoveEntryList(&w->Links);
        KeReleaseSpinLock(&info->SpinLock, irql);
        w->Irp->IoStatus.Information = 0;
        complete_lock_irp(info, w->Context, w->Irp, STATUS_RANGE_NOT_LOCKED, nullptr);
        ExFreePoolWithTag(w, LOCK_TAG);
        KeAcquireSpinLock(&info->SpinLock, &irql);
        e = info->Waiting.Flink;
    }
    check_waiting(info, &irql);
    reset_lowest(info);
    KeReleaseSpinLock(&info->SpinLock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlFastUnlockAll(PFILE_LOCK lock, PFILE_OBJECT file, PEPROCESS process, PVOID context)
{
    return unlock_all(lock, file, process, 0, FALSE, context);
}

NTSTATUS NTAPI FsRtlFastUnlockAllByKey(PFILE_LOCK lock, PFILE_OBJECT file, PEPROCESS process, ULONG key,
                                       PVOID context)
{
    return unlock_all(lock, file, process, key, TRUE, context);
}

NTSTATUS NTAPI FsRtlProcessFileLock(PFILE_LOCK lock, PIRP irp, PVOID context)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    FSRTL_STACK_PARAMETERS *p = FsRtlpParameters(stack);
    IO_STATUS_BLOCK iosb = {};
    LARGE_INTEGER offset = p->LockControl.ByteOffset;
    NTSTATUS status;
    switch (stack->MinorFunction) {
    case IRP_MN_LOCK:
        FsRtlPrivateLock(lock, stack->FileObject, &offset, p->LockControl.Length, IoGetRequestorProcess(irp),
                         p->LockControl.Key, (stack->Flags & SL_FAIL_IMMEDIATELY) != 0,
                         (stack->Flags & SL_EXCLUSIVE_LOCK) != 0, &iosb, irp, context, FALSE);
        return iosb.Status;
    case IRP_MN_UNLOCK_SINGLE:
        status = FsRtlFastUnlockSingle(lock, stack->FileObject, &offset, p->LockControl.Length,
                                       IoGetRequestorProcess(irp), p->LockControl.Key, context, FALSE);
        break;
    case IRP_MN_UNLOCK_ALL:
        status = unlock_all(lock, stack->FileObject, IoGetRequestorProcess(irp), 0, FALSE, context);
        break;
    case IRP_MN_UNLOCK_ALL_BY_KEY:
        status = unlock_all(lock, stack->FileObject, IoGetRequestorProcess(irp), p->LockControl.Key, TRUE, context);
        break;
    default:
        irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        IofCompleteRequest(irp, IO_DISK_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    irp->IoStatus.Status = status;
    if (lock->CompleteLockIrpRoutine)
        return lock->CompleteLockIrpRoutine(context, irp);
    IofCompleteRequest(irp, IO_DISK_INCREMENT);
    return status;
}

static BOOLEAN has_locks(PFILE_LOCK lock)
{
    PLOCK_INFO info = lock->LockInformation;
    return info && (!IsListEmpty(&info->Shared) || !IsListEmpty(&info->Exclusive));
}

BOOLEAN NTAPI FsRtlFastCheckLockForRead(PFILE_LOCK lock, PLARGE_INTEGER start, PLARGE_INTEGER length, ULONG key,
                                        PFILE_OBJECT file, PVOID process)
{
    PLOCK_INFO info = lock->LockInformation;
    if (!info || IsListEmpty(&info->Exclusive) || !length->QuadPart)
        return TRUE;
    ULONG64 first = start->QuadPart, last = first + length->QuadPart - 1;
    KIRQL irql;
    KeAcquireSpinLock(&info->SpinLock, &irql);
    BOOLEAN allowed = TRUE;
    if (last >= info->LowestLockOffset) {
        PFILE_LOCK_INFO mine = file->LastLock;
        if (!(mine && first >= (ULONG64)mine->StartingByte.QuadPart && last <= (ULONG64)mine->EndingByte.QuadPart &&
              mine->Key == key && mine->ProcessId == process)) {
            for (PLIST_ENTRY e = info->Exclusive.Flink; e != &info->Exclusive && allowed; e = e->Flink) {
                GRANTED_LOCK *g = CONTAINING_RECORD(e, GRANTED_LOCK, Links);
                if (overlaps(&g->Info, first, length->QuadPart) && !same_owner(&g->Info, file, process, key))
                    allowed = FALSE;
            }
        }
    }
    KeReleaseSpinLock(&info->SpinLock, irql);
    return allowed;
}

BOOLEAN NTAPI FsRtlFastCheckLockForWrite(PFILE_LOCK lock, PLARGE_INTEGER start, PLARGE_INTEGER length, ULONG key,
                                         PVOID file, PVOID process)
{
    if (!has_locks(lock) || !length->QuadPart)
        return TRUE;
    PLOCK_INFO info = lock->LockInformation;
    ULONG64 first = start->QuadPart, last = first + length->QuadPart - 1;
    KIRQL irql;
    KeAcquireSpinLock(&info->SpinLock, &irql);
    BOOLEAN allowed = TRUE;
    if (last >= info->LowestLockOffset) {
        PFILE_LOCK_INFO mine = ((PFILE_OBJECT)file)->LastLock;
        if (!(mine && first >= (ULONG64)mine->StartingByte.QuadPart && last <= (ULONG64)mine->EndingByte.QuadPart &&
              mine->Key == key && mine->ProcessId == process && mine->ExclusiveLock)) {
            for (PLIST_ENTRY e = info->Shared.Flink; e != &info->Shared && allowed; e = e->Flink)
                if (overlaps(&CONTAINING_RECORD(e, GRANTED_LOCK, Links)->Info, first, length->QuadPart))
                    allowed = FALSE;
            for (PLIST_ENTRY e = info->Exclusive.Flink; e != &info->Exclusive && allowed; e = e->Flink) {
                GRANTED_LOCK *g = CONTAINING_RECORD(e, GRANTED_LOCK, Links);
                if (overlaps(&g->Info, first, length->QuadPart) && !same_owner(&g->Info, file, process, key))
                    allowed = FALSE;
            }
        }
    }
    KeReleaseSpinLock(&info->SpinLock, irql);
    return allowed;
}

BOOLEAN NTAPI FsRtlCheckLockForReadAccess(PFILE_LOCK lock, PIRP irp)
{
    PLOCK_INFO info = lock->LockInformation;
    if (!info || IsListEmpty(&info->Exclusive))
        return TRUE;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    FSRTL_STACK_PARAMETERS *p = FsRtlpParameters(stack);
    LARGE_INTEGER start = p->Read.ByteOffset, length = {.QuadPart = p->Read.Length};
    if ((ULONG64)(start.QuadPart + length.QuadPart) <= info->LowestLockOffset)
        return TRUE;
    return FsRtlFastCheckLockForRead(lock, &start, &length, p->Read.Key, stack->FileObject,
                                     IoGetRequestorProcess(irp));
}

BOOLEAN NTAPI FsRtlCheckLockForWriteAccess(PFILE_LOCK lock, PIRP irp)
{
    if (!has_locks(lock))
        return TRUE;
    PLOCK_INFO info = lock->LockInformation;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    FSRTL_STACK_PARAMETERS *p = FsRtlpParameters(stack);
    LARGE_INTEGER start = p->Write.ByteOffset, length = {.QuadPart = p->Write.Length};
    if ((ULONG64)(start.QuadPart + length.QuadPart) <= info->LowestLockOffset)
        return TRUE;
    return FsRtlFastCheckLockForWrite(lock, &start, &length, p->Write.Key, stack->FileObject,
                                      IoGetRequestorProcess(irp));
}

BOOLEAN NTAPI FsRtlCheckLockForOplockRequest(PFILE_LOCK lock, PLARGE_INTEGER allocation_size)
{
    if (!has_locks(lock) || !allocation_size->QuadPart)
        return TRUE;
    if (lock->LockRequestsInProgress)
        return FALSE;
    PLOCK_INFO info = lock->LockInformation;
    KIRQL irql;
    KeAcquireSpinLock(&info->SpinLock, &irql);
    BOOLEAN below = (ULONG64)allocation_size->QuadPart - 1 < info->LowestLockOffset;
    KeReleaseSpinLock(&info->SpinLock, irql);
    return below;
}

BOOLEAN NTAPI FsRtlAreThereCurrentOrInProgressFileLocks(PFILE_LOCK lock)
{
    return has_locks(lock) || lock->LockRequestsInProgress;
}

BOOLEAN NTAPI FsRtlAreThereWaitingFileLocks(PFILE_LOCK lock)
{
    PLOCK_INFO info = lock ? lock->LockInformation : nullptr;
    return info && !IsListEmpty(&info->Waiting);
}

/*
 * the locks one after the other: the exclusive ones by their first byte, then the shared ones. the last one handed
 * out is remembered by address and by value, so an enumeration goes on after an unlock as windows' does.
 */
PFILE_LOCK_INFO NTAPI FsRtlGetNextFileLock(PFILE_LOCK lock, BOOLEAN restart)
{
    PLOCK_INFO info = lock->LockInformation;
    if (!info)
        return nullptr;
    KIRQL irql;
    KeAcquireSpinLock(&info->SpinLock, &irql);
    GRANTED_LOCK *next = nullptr;
    if (restart) {
        if (!IsListEmpty(&info->Exclusive))
            next = CONTAINING_RECORD(info->Exclusive.Flink, GRANTED_LOCK, Links);
        else if (!IsListEmpty(&info->Shared))
            next = CONTAINING_RECORD(info->Shared.Flink, GRANTED_LOCK, Links);
    } else {
        const FILE_LOCK_INFO *last = &lock->LastReturnedLockInfo;
        PLIST_ENTRY head = last->ExclusiveLock ? &info->Exclusive : &info->Shared;
        PLIST_ENTRY e = head->Flink;
        for (; e != head; e = e->Flink) {
            GRANTED_LOCK *g = CONTAINING_RECORD(e, GRANTED_LOCK, Links);
            if (&g->Info == lock->LastReturnedLock) {
                e = e->Flink;
                break;
            }
            if ((ULONG64)g->Info.StartingByte.QuadPart > (ULONG64)last->StartingByte.QuadPart)
                break;
        }
        if (e != head)
            next = CONTAINING_RECORD(e, GRANTED_LOCK, Links);
        else if (last->ExclusiveLock && !IsListEmpty(&info->Shared))
            next = CONTAINING_RECORD(info->Shared.Flink, GRANTED_LOCK, Links);
    }
    PFILE_LOCK_INFO result = nullptr;
    if (next) {
        lock->LastReturnedLockInfo = next->Info;
        lock->LastReturnedLock = &next->Info;
        result = &lock->LastReturnedLockInfo;
    }
    KeReleaseSpinLock(&info->SpinLock, irql);
    return result;
}

void NTAPI FsRtlInitializeFileLock(PFILE_LOCK lock, PCOMPLETE_LOCK_IRP_ROUTINE complete, PUNLOCK_ROUTINE unlock)
{
    lock->CompleteLockIrpRoutine = complete;
    lock->LockInformation = nullptr;
    lock->FastIoIsQuestionable = FALSE;
    lock->UnlockRoutine = unlock;
    lock->LockRequestsInProgress = 0;
}

/* the locks go without their unlock routine and the waiting requests fail as range not locked. */
void NTAPI FsRtlUninitializeFileLock(PFILE_LOCK lock)
{
    PLOCK_INFO info = lock->LockInformation;
    if (!info)
        return;
    KIRQL irql;
    KeAcquireSpinLock(&info->SpinLock, &irql);
    PLIST_ENTRY heads[2] = {&info->Shared, &info->Exclusive};
    for (ULONG i = 0; i < 2; i++)
        while (!IsListEmpty(heads[i]))
            ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(heads[i]), GRANTED_LOCK, Links), LOCK_TAG);
    while (!IsListEmpty(&info->Waiting)) {
        WAITING_LOCK *w = CONTAINING_RECORD(RemoveHeadList(&info->Waiting), WAITING_LOCK, Links);
        /* a cancel routine already started finds the request gone and leaves it to this completion. */
        IoSetCancelRoutine(w->Irp, nullptr);
        KeReleaseSpinLock(&info->SpinLock, irql);
        w->Irp->IoStatus.Information = 0;
        complete_lock_irp(info, w->Context, w->Irp, STATUS_RANGE_NOT_LOCKED, nullptr);
        ExFreePoolWithTag(w, LOCK_TAG);
        KeAcquireSpinLock(&info->SpinLock, &irql);
    }
    KeReleaseSpinLock(&info->SpinLock, irql);
    lock->LockInformation = nullptr;
    ExFreePoolWithTag(info, LOCK_TAG);
}

PFILE_LOCK NTAPI FsRtlAllocateFileLock(PCOMPLETE_LOCK_IRP_ROUTINE complete, PUNLOCK_ROUTINE unlock)
{
    PFILE_LOCK lock = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*lock), KI_TAG('F', 'S', 'f', 'l'));
    if (lock)
        FsRtlInitializeFileLock(lock, complete, unlock);
    return lock;
}

void NTAPI FsRtlFreeFileLock(PFILE_LOCK lock)
{
    FsRtlUninitializeFileLock(lock);
    ExFreePool(lock);
}
