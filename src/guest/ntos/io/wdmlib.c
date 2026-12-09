#include "../ntos.h"

/* remove locks, cancel safe queues and share access, the small libraries of the i/o manager drivers build on. */
#define REMLOCK_SIZE 32
#define REMLOCK_DBG_SIZE 120
#define STATUS_DELETE_PENDING_ ((NTSTATUS)0xC0000056L)
#define STATUS_SHARING_VIOLATION_ ((NTSTATUS)0xC0000043L)
#define FILE_READ_DATA_ 0x0001
#define FILE_WRITE_DATA_ 0x0002
#define FILE_APPEND_DATA_ 0x0004
#define FILE_EXECUTE_ 0x0020
#define DELETE_ 0x00010000
#define FILE_SHARE_READ_ 1
#define FILE_SHARE_WRITE_ 2
#define FILE_SHARE_DELETE_ 4

/* the checked size also carries a holder list, which only a checked build of a driver reads. */
void NTAPI IoInitializeRemoveLockEx(PIO_REMOVE_LOCK lock, ULONG tag, ULONG minutes, ULONG high_watermark, ULONG size)
{
    if (!lock || (size != REMLOCK_SIZE && size != REMLOCK_DBG_SIZE))
        return;
    if (size == REMLOCK_DBG_SIZE) {
        IO_REMOVE_LOCK_DBG_BLOCK *dbg = (IO_REMOVE_LOCK_DBG_BLOCK *)(lock + 1);
        memset(dbg, 0, sizeof(*dbg));
        dbg->Signature = 0x434F4C52; /* 'RLOC' */
        dbg->HighWatermark = high_watermark;
        dbg->MaxLockedTicks = 600000000LL * minutes;
        dbg->AllocateTag = tag ? tag : 0x72704D50;
    }
    lock->Common.Removed = FALSE;
    lock->Common.IoCount = 1;
    KeInitializeEvent(&lock->Common.RemoveEvent, SynchronizationEvent, FALSE);
}

NTSTATUS NTAPI IoAcquireRemoveLockEx(PIO_REMOVE_LOCK lock, PVOID tag, PCSTR file, ULONG line, ULONG size)
{
    __atomic_add_fetch(&lock->Common.IoCount, 1, __ATOMIC_ACQ_REL);
    if (lock->Common.Removed) {
        if (__atomic_sub_fetch(&lock->Common.IoCount, 1, __ATOMIC_ACQ_REL) == 0)
            KeSetEvent(&lock->Common.RemoveEvent, IO_NO_INCREMENT, FALSE);
        return STATUS_DELETE_PENDING_;
    }
    return STATUS_SUCCESS;
}

void NTAPI IoReleaseRemoveLockEx(PIO_REMOVE_LOCK lock, PVOID tag, ULONG size)
{
    if (__atomic_sub_fetch(&lock->Common.IoCount, 1, __ATOMIC_ACQ_REL) == 0)
        KeSetEvent(&lock->Common.RemoveEvent, IO_NO_INCREMENT, FALSE);
}

/* the caller's own hold and the one the lock started with go, then the others are waited for. */
void NTAPI IoReleaseRemoveLockAndWaitEx(PIO_REMOVE_LOCK lock, PVOID tag, ULONG size)
{
    lock->Common.Removed = TRUE;
    __atomic_sub_fetch(&lock->Common.IoCount, 1, __ATOMIC_ACQ_REL);
    if (__atomic_sub_fetch(&lock->Common.IoCount, 1, __ATOMIC_ACQ_REL) > 0)
        KeWaitForSingleObject(&lock->Common.RemoveEvent, Executive, KernelMode, FALSE, nullptr);
}

/* ---------------------------------------------------------------- cancel safe queues */

NTSTATUS NTAPI IoCsqInitialize(PIO_CSQ csq, PIO_CSQ_INSERT_IRP insert, PIO_CSQ_REMOVE_IRP remove,
                               PIO_CSQ_PEEK_NEXT_IRP peek, PIO_CSQ_ACQUIRE_LOCK acquire, PIO_CSQ_RELEASE_LOCK release,
                               PIO_CSQ_COMPLETE_CANCELED_IRP complete)
{
    *csq = (IO_CSQ){IO_TYPE_CSQ, insert, remove, peek, acquire, release, complete, nullptr};
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoCsqInitializeEx(PIO_CSQ csq, PIO_CSQ_INSERT_IRP_EX insert, PIO_CSQ_REMOVE_IRP remove,
                                 PIO_CSQ_PEEK_NEXT_IRP peek, PIO_CSQ_ACQUIRE_LOCK acquire,
                                 PIO_CSQ_RELEASE_LOCK release, PIO_CSQ_COMPLETE_CANCELED_IRP complete)
{
    *csq = (IO_CSQ){IO_TYPE_CSQ_EX, (PIO_CSQ_INSERT_IRP)(PVOID)insert, remove, peek, acquire, release, complete, nullptr};
    return STATUS_SUCCESS;
}

/* IopCsqCancelRoutine: entered with the cancel lock, which goes first; the queue's own lock guards the removal. */
static void NTAPI csq_cancel(PDEVICE_OBJECT device, PIRP irp)
{
    IoReleaseCancelSpinLock(irp->CancelIrql);
    PVOID owner = irp->Tail.Overlay.DriverContext[3];
    if (!owner)
        return;
    PIO_CSQ_IRP_CONTEXT context = nullptr;
    PIO_CSQ csq;
    if (*(PULONG)owner == IO_TYPE_CSQ_IRP_CONTEXT) {
        context = owner;
        csq = context->Csq;
    } else if (*(PULONG)owner == IO_TYPE_CSQ || *(PULONG)owner == IO_TYPE_CSQ_EX) {
        csq = owner;
    } else {
        return;
    }
    KIRQL irql = 0;
    csq->ReservePointer = nullptr;
    csq->CsqAcquireLock(csq, &irql);
    csq->CsqRemoveIrp(csq, irp);
    if (context) {
        context->Irp = nullptr;
        irp->Tail.Overlay.DriverContext[3] = nullptr;
    }
    csq->CsqReleaseLock(csq, irql);
    csq->CsqCompleteCanceledIrp(csq, irp);
}

NTSTATUS NTAPI IoCsqInsertIrpEx(PIO_CSQ csq, PIRP irp, PIO_CSQ_IRP_CONTEXT context, PVOID insert_context)
{
    NTSTATUS status = STATUS_SUCCESS;
    if (context) {
        irp->Tail.Overlay.DriverContext[3] = context;
        context->Irp = irp;
        context->Csq = csq;
        context->Type = IO_TYPE_CSQ_IRP_CONTEXT;
    } else {
        irp->Tail.Overlay.DriverContext[3] = csq;
    }
    csq->ReservePointer = nullptr;
    KIRQL irql = 0;
    csq->CsqAcquireLock(csq, &irql);
    if (csq->Type == IO_TYPE_CSQ_EX) {
        status = ((PIO_CSQ_INSERT_IRP_EX)(PVOID)csq->CsqInsertIrp)(csq, irp, insert_context);
        if (!NT_SUCCESS(status)) {
            csq->CsqReleaseLock(csq, irql);
            return status;
        }
    } else {
        csq->CsqInsertIrp(csq, irp);
    }
    IoMarkIrpPending(irp);
    __atomic_store_n(&irp->CancelRoutine, csq_cancel, __ATOMIC_RELEASE);
    if (!irp->Cancel || !__atomic_exchange_n(&irp->CancelRoutine, nullptr, __ATOMIC_ACQ_REL)) {
        csq->CsqReleaseLock(csq, irql);
        return status;
    }
    /* cancelled while it went in, and the cancel routine will not run: taken out and completed here. */
    csq->CsqRemoveIrp(csq, irp);
    if (context)
        context->Irp = nullptr;
    irp->Tail.Overlay.DriverContext[3] = nullptr;
    csq->CsqReleaseLock(csq, irql);
    csq->CsqCompleteCanceledIrp(csq, irp);
    return status;
}

void NTAPI IoCsqInsertIrp(PIO_CSQ csq, PIRP irp, PIO_CSQ_IRP_CONTEXT context)
{
    IoCsqInsertIrpEx(csq, irp, context, nullptr);
}

/* the next irp the driver's peek gives whose cancel routine is still set, which this takes. */
PIRP NTAPI IoCsqRemoveNextIrp(PIO_CSQ csq, PVOID peek_context)
{
    KIRQL irql = 0;
    csq->ReservePointer = nullptr;
    csq->CsqAcquireLock(csq, &irql);
    PIRP irp = nullptr;
    for (;;) {
        irp = csq->CsqPeekNextIrp(csq, irp, peek_context);
        if (!irp)
            break;
        if (__atomic_exchange_n(&irp->CancelRoutine, nullptr, __ATOMIC_ACQ_REL))
            break;
    }
    if (irp) {
        csq->CsqRemoveIrp(csq, irp);
        PIO_CSQ_IRP_CONTEXT context = irp->Tail.Overlay.DriverContext[3];
        if (context && context->Type == IO_TYPE_CSQ_IRP_CONTEXT)
            context->Irp = nullptr;
        irp->Tail.Overlay.DriverContext[3] = nullptr;
    }
    csq->CsqReleaseLock(csq, irql);
    return irp;
}

PIRP NTAPI IoCsqRemoveIrp(PIO_CSQ csq, PIO_CSQ_IRP_CONTEXT context)
{
    KIRQL irql = 0;
    csq->ReservePointer = nullptr;
    csq->CsqAcquireLock(csq, &irql);
    PIRP irp = context->Irp;
    if (!irp || !__atomic_exchange_n(&irp->CancelRoutine, nullptr, __ATOMIC_ACQ_REL)) {
        csq->CsqReleaseLock(csq, irql);
        return nullptr;
    }
    csq->CsqRemoveIrp(csq, irp);
    context->Irp = nullptr;
    irp->Tail.Overlay.DriverContext[3] = nullptr;
    csq->CsqReleaseLock(csq, irql);
    return irp;
}

/* ---------------------------------------------------------------- share access */

static void file_access(ACCESS_MASK desired, ULONG shared, PFILE_OBJECT file)
{
    file->ReadAccess = (desired & (FILE_EXECUTE_ | FILE_READ_DATA_)) != 0;
    file->WriteAccess = (desired & (FILE_WRITE_DATA_ | FILE_APPEND_DATA_)) != 0;
    file->DeleteAccess = (desired & DELETE_) != 0;
    if (file->ReadAccess || file->WriteAccess || file->DeleteAccess) {
        file->SharedRead = (shared & FILE_SHARE_READ_) != 0;
        file->SharedWrite = (shared & FILE_SHARE_WRITE_) != 0;
        file->SharedDelete = (shared & FILE_SHARE_DELETE_) != 0;
    }
}

static BOOLEAN has_access(PFILE_OBJECT file)
{
    return file->ReadAccess || file->WriteAccess || file->DeleteAccess;
}

static void add_share(PFILE_OBJECT file, PSHARE_ACCESS share)
{
    share->OpenCount++;
    share->Readers += file->ReadAccess;
    share->Writers += file->WriteAccess;
    share->Deleters += file->DeleteAccess;
    share->SharedRead += file->SharedRead;
    share->SharedWrite += file->SharedWrite;
    share->SharedDelete += file->SharedDelete;
}

/* a file opened only for attributes takes no part. */
NTSTATUS NTAPI IoCheckShareAccessEx(ACCESS_MASK desired, ULONG shared, PFILE_OBJECT file, PSHARE_ACCESS share,
                                    BOOLEAN update, PBOOLEAN writable)
{
    file_access(desired, shared, file);
    if (!has_access(file))
        return STATUS_SUCCESS;
    if ((file->ReadAccess && share->SharedRead < share->OpenCount) ||
        (file->WriteAccess && share->SharedWrite < share->OpenCount) ||
        (file->DeleteAccess && share->SharedDelete < share->OpenCount) || (share->Readers && !file->SharedRead) ||
        (share->Writers && !file->SharedWrite) || (share->Deleters && !file->SharedDelete))
        return STATUS_SHARING_VIOLATION_;
    if (update)
        add_share(file, share);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoCheckShareAccess(ACCESS_MASK desired, ULONG shared, PFILE_OBJECT file, PSHARE_ACCESS share,
                                  BOOLEAN update)
{
    return IoCheckShareAccessEx(desired, shared, file, share, update, nullptr);
}

void NTAPI IoSetShareAccessEx(ACCESS_MASK desired, ULONG shared, PFILE_OBJECT file, PSHARE_ACCESS share,
                              PBOOLEAN writable)
{
    file_access(desired, shared, file);
    memset(share, 0, sizeof(*share));
    if (has_access(file))
        add_share(file, share);
}

void NTAPI IoSetShareAccess(ACCESS_MASK desired, ULONG shared, PFILE_OBJECT file, PSHARE_ACCESS share)
{
    IoSetShareAccessEx(desired, shared, file, share, nullptr);
}

void NTAPI IoUpdateShareAccess(PFILE_OBJECT file, PSHARE_ACCESS share)
{
    if (has_access(file))
        add_share(file, share);
}

void NTAPI IoRemoveShareAccess(PFILE_OBJECT file, PSHARE_ACCESS share)
{
    if (!has_access(file))
        return;
    share->OpenCount--;
    share->Readers -= file->ReadAccess;
    share->Writers -= file->WriteAccess;
    share->Deleters -= file->DeleteAccess;
    share->SharedRead -= file->SharedRead;
    share->SharedWrite -= file->SharedWrite;
    share->SharedDelete -= file->SharedDelete;
}

/*
 * share access of a file and of the link it was opened through, for file systems with hard links: the link counts its
 * opens, its deleters and those sharing delete. the flags say what to check and update, as the wdk's IO_CHECK_SHARE_*
 * bits do; a file object opened to ignore share access is never counted.
 */
#define LINK_UPDATE 0x01
#define LINK_KEEP_FILE 0x02
#define LINK_SKIP_READ 0x04
#define LINK_SKIP_WRITE 0x08
#define LINK_SKIP_DELETE 0x10
#define LINK_FORCE 0x20
#define LINK_FILE_ONLY 0x40
#define LINK_NO_LINK_DELETE 0x80
#define LINK_SHARE_READ 0x80000000

typedef struct {
    ULONG OpenCount, Deleters, SharedDelete;
} LINK_SHARE_ACCESS_;

static BOOLEAN ignores_share(PFILE_OBJECT file)
{
    PULONG extension = file ? file->FileObjectExtension : nullptr;
    return extension && (extension[0] & 1);
}

NTSTATUS NTAPI IoCheckLinkShareAccess(ACCESS_MASK desired, ULONG shared, PFILE_OBJECT file, PSHARE_ACCESS share,
                                      LINK_SHARE_ACCESS_ *link, ULONG flags)
{
    BOOLEAN read = (desired & (FILE_READ_DATA | FILE_EXECUTE)) != 0;
    BOOLEAN write = (desired & (FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;
    BOOLEAN del = (desired & DELETE) != 0;
    if (!share && ((flags & (LINK_SKIP_READ | LINK_SKIP_WRITE)) != (LINK_SKIP_READ | LINK_SKIP_WRITE) ||
                   (!(flags & LINK_SKIP_DELETE) && (!link || (flags & LINK_FILE_ONLY)))))
        return STATUS_INVALID_PARAMETER;
    if (!(flags & LINK_KEEP_FILE)) {
        file->ReadAccess = read;
        file->WriteAccess = write;
        file->DeleteAccess = del;
    }
    if (!read && !write && !del && !(flags & LINK_FORCE))
        return STATUS_SUCCESS;
    BOOLEAN shared_read = (shared & FILE_SHARE_READ) != 0, shared_write = (shared & FILE_SHARE_WRITE) != 0;
    BOOLEAN shared_delete = (shared & FILE_SHARE_DELETE) != 0;
    if (flags & LINK_SHARE_READ)
        shared_read = TRUE;
    if (!(flags & LINK_KEEP_FILE)) {
        file->SharedRead = shared_read;
        file->SharedWrite = shared_write;
        file->SharedDelete = shared_delete;
    }
    if (ignores_share(file))
        return STATUS_SUCCESS;
    BOOLEAN conflict = FALSE;
    if (!(flags & LINK_SKIP_READ))
        conflict = (read && share->SharedRead < share->OpenCount) || (share->Readers && !shared_read);
    if (!(flags & LINK_SKIP_WRITE) && !conflict)
        conflict = (write && share->SharedWrite < share->OpenCount) || (share->Writers && !shared_write);
    if (conflict)
        return STATUS_SHARING_VIOLATION_;
    if (!(flags & LINK_SKIP_DELETE)) {
        BOOLEAN deleters;
        if (!link || (flags & LINK_FILE_ONLY)) {
            if (del && share->SharedDelete < share->OpenCount)
                return STATUS_SHARING_VIOLATION_;
            deleters = share->Deleters != 0;
        } else {
            if (del && link->SharedDelete < link->OpenCount)
                return STATUS_SHARING_VIOLATION_;
            deleters = link->Deleters != 0;
        }
        if (deleters && !shared_delete)
            return STATUS_SHARING_VIOLATION_;
    }
    if (flags & LINK_UPDATE) {
        share->OpenCount++;
        share->Readers += read;
        share->Writers += write;
        share->Deleters += del;
        share->SharedRead += shared_read;
        share->SharedWrite += shared_write;
        share->SharedDelete += shared_delete;
        if (link) {
            link->OpenCount++;
            if (!(flags & LINK_NO_LINK_DELETE))
                link->Deleters += del;
            link->SharedDelete += shared_delete;
        }
    }
    return STATUS_SUCCESS;
}

void NTAPI IoSetLinkShareAccess(ACCESS_MASK desired, ULONG shared, PFILE_OBJECT file, PSHARE_ACCESS share,
                                LINK_SHARE_ACCESS_ *link, ULONG flags)
{
    file->ReadAccess = (desired & (FILE_READ_DATA | FILE_EXECUTE)) != 0;
    file->WriteAccess = (desired & (FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;
    file->DeleteAccess = (desired & DELETE) != 0;
    BOOLEAN ignored = ignores_share(file);
    memset(share, 0, sizeof(*share));
    if (!file->ReadAccess && !file->WriteAccess && !file->DeleteAccess)
        return;
    file->SharedRead = (shared & FILE_SHARE_READ) != 0 || ((flags & LINK_SHARE_READ) != 0);
    file->SharedWrite = (shared & FILE_SHARE_WRITE) != 0;
    file->SharedDelete = (shared & FILE_SHARE_DELETE) != 0;
    if (ignored)
        return;
    share->OpenCount = 1;
    share->Readers = file->ReadAccess;
    share->Writers = file->WriteAccess;
    share->Deleters = file->DeleteAccess;
    share->SharedRead = file->SharedRead;
    share->SharedWrite = file->SharedWrite;
    share->SharedDelete = file->SharedDelete;
    if (link) {
        link->OpenCount++;
        if (!(flags & LINK_NO_LINK_DELETE))
            link->Deleters += file->DeleteAccess;
        link->SharedDelete += file->SharedDelete;
    }
}

BOOLEAN NTAPI IoUpdateLinkShareAccessEx(PFILE_OBJECT file, PSHARE_ACCESS share, LINK_SHARE_ACCESS_ *link, ULONG flags)
{
    BOOLEAN ignored = ignores_share(file);
    if ((file->ReadAccess || file->WriteAccess || file->DeleteAccess) && !ignored) {
        share->OpenCount++;
        share->Readers += file->ReadAccess;
        share->Writers += file->WriteAccess;
        share->Deleters += file->DeleteAccess;
        share->SharedRead += file->SharedRead;
        share->SharedWrite += file->SharedWrite;
        share->SharedDelete += file->SharedDelete;
        if (link) {
            link->OpenCount++;
            if (!(flags & LINK_NO_LINK_DELETE))
                link->Deleters += file->DeleteAccess;
            link->SharedDelete += file->SharedDelete;
        }
    }
    return ignored;
}

void NTAPI IoRemoveLinkShareAccessEx(PFILE_OBJECT file, PSHARE_ACCESS share, LINK_SHARE_ACCESS_ *link, ULONG flags)
{
    if (ignores_share(file) || !(file->ReadAccess || file->WriteAccess || file->DeleteAccess))
        return;
    share->OpenCount--;
    share->Readers -= file->ReadAccess;
    share->Writers -= file->WriteAccess;
    share->Deleters -= file->DeleteAccess;
    share->SharedRead -= file->SharedRead;
    share->SharedWrite -= file->SharedWrite;
    share->SharedDelete -= file->SharedDelete;
    if (link) {
        link->OpenCount--;
        if (!(flags & LINK_NO_LINK_DELETE))
            link->Deleters -= file->DeleteAccess;
        link->SharedDelete -= file->SharedDelete;
    }
}
