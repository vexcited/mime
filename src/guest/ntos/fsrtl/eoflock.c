#include "fsrtl.h"

/*
 * the end of file lock of a stream: the one thread that extends its valid data at a time, the others waiting their
 * turn under the header's fast mutex, which the lock lets go while they wait. a waiter whose range the extension
 * covered goes on without the lock.
 */
#define STATUS_FILE_LOCK_CONFLICT_ ((NTSTATUS)0xC0000054L)
#define IRP_MN_MDL_ 0x02

typedef struct {
    PKTHREAD Owner;
    LIST_ENTRY Waiters;
    PFSRTL_ADVANCED_FCB_HEADER Header;
    ULONG Priority;
    BOOLEAN Boosted;
    UCHAR Reserved;
    USHORT Recursion;
} EOF_LOCK;
MIME_STATIC_ASSERT(offsetof(EOF_LOCK, Recursion) == 38, "EOF_LOCK");

typedef struct {
    LIST_ENTRY Links;
    KEVENT Wake;
    LONGLONG End;
    PKTHREAD Thread;
    BOOLEAN Owner;
} EOF_WAITER;

BOOLEAN FASTCALL ExTryToAcquireFastMutex(PFAST_MUTEX mutex);

static void count(volatile LONG *counter)
{
    if (counter)
        __atomic_add_fetch(counter, 1, __ATOMIC_RELAXED);
}

void NTAPI FsRtlAcquireHeaderMutex(EOF_LOCK *lock, volatile LONG *counter)
{
    ExAcquireFastMutex(lock->Header->FastMutex);
    count(counter);
}

BOOLEAN NTAPI FsRtlTryToAcquireHeaderMutex(EOF_LOCK *lock, volatile LONG *counter)
{
    if (!ExTryToAcquireFastMutex(lock->Header->FastMutex))
        return FALSE;
    count(counter);
    return TRUE;
}

void NTAPI FsRtlReleaseHeaderMutex(EOF_LOCK *lock, volatile LONG *counter)
{
    count(counter);
    ExReleaseFastMutex(lock->Header->FastMutex);
}

PLIST_ENTRY NTAPI FsRtlInitializeEofLock(EOF_LOCK *lock, PFSRTL_ADVANCED_FCB_HEADER header)
{
    memset(lock, 0, sizeof(*lock));
    lock->Header = header;
    InitializeListHead(&lock->Waiters);
    return &lock->Waiters;
}

/*
 * with the header mutex held: waits for the owner to let go. TRUE when the lock came to this thread, FALSE when the
 * valid data now reaches past the end asked for and the lock is not needed.
 */
static BOOLEAN wait_for_eof(EOF_LOCK *lock, volatile LONG *counter, LONGLONG end)
{
    EOF_WAITER w = {.End = end, .Thread = KeGetCurrentThread()};
    KeInitializeEvent(&w.Wake, NotificationEvent, FALSE);
    InsertTailList(&lock->Waiters, &w.Links);
    FsRtlReleaseHeaderMutex(lock, counter);
    KeWaitForSingleObject(&w.Wake, Executive, KernelMode, FALSE, nullptr);
    FsRtlAcquireHeaderMutex(lock, counter);
    return w.Owner;
}

/*
 * i/o at the end of the file: the lock taken at once when free or held already, waited for when asked to, and a
 * conflict otherwise. a negative start is a write to the end, whatever its length.
 */
NTSTATUS NTAPI FsRtlGetIoAtEof(EOF_LOCK *lock, volatile LONG *counter, LONGLONG start, ULONG length, BOOLEAN wait,
                               PBOOLEAN acquired)
{
    PKTHREAD me = KeGetCurrentThread();
    if (lock->Owner == me) {
        lock->Recursion++;
        *acquired = TRUE;
        return STATUS_SUCCESS;
    }
    if (!lock->Owner) {
        lock->Owner = me;
        lock->Recursion = 1;
        *acquired = TRUE;
        return STATUS_SUCCESS;
    }
    if (!wait)
        return STATUS_FILE_LOCK_CONFLICT_;
    *acquired = wait_for_eof(lock, counter, start < 0 ? start : start + length);
    return STATUS_SUCCESS;
}

void NTAPI FsRtlAcquireEofLock(EOF_LOCK *lock, volatile LONG *counter)
{
    FsRtlAcquireHeaderMutex(lock, counter);
    PKTHREAD me = KeGetCurrentThread();
    if (lock->Owner == me) {
        lock->Recursion++;
    } else if (lock->Owner) {
        wait_for_eof(lock, counter, -1);
    } else {
        lock->Owner = me;
        lock->Recursion = 1;
    }
    count(counter);
    ExReleaseFastMutex(lock->Header->FastMutex);
}

/* the last release hands the lock to the first waiter that still needs it, and frees the ones it covers. */
void NTAPI FsRtlReleaseEofLock(EOF_LOCK *lock, volatile LONG *counter)
{
    FsRtlAcquireHeaderMutex(lock, counter);
    if (lock->Owner == KeGetCurrentThread() && --lock->Recursion == 0) {
        lock->Owner = nullptr;
        LONGLONG valid = lock->Header->ValidDataLength.QuadPart;
        while (!IsListEmpty(&lock->Waiters)) {
            EOF_WAITER *w = CONTAINING_RECORD(RemoveHeadList(&lock->Waiters), EOF_WAITER, Links);
            if (w->End >= 0 && w->End <= valid) {
                KeSetEvent(&w->Wake, IO_NO_INCREMENT, FALSE);
                continue;
            }
            w->Owner = TRUE;
            lock->Owner = w->Thread;
            lock->Recursion = 1;
            KeSetEvent(&w->Wake, IO_NO_INCREMENT, FALSE);
            break;
        }
    }
    FsRtlReleaseHeaderMutex(lock, counter);
}

BOOLEAN NTAPI FsRtlMdlRead(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG key, PMDL *chain,
                           PIO_STATUS_BLOCK iosb);
BOOLEAN NTAPI FsRtlPrepareMdlWrite(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG key, PMDL *chain,
                                   PIO_STATUS_BLOCK iosb);
NTSTATUS NTAPI IoSynchronousCallDriver(PDEVICE_OBJECT device, PIRP irp);

/* an mdl read or write through the file system's own request when the fast path cannot. */
static NTSTATUS mdl_request(UCHAR major, PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG key,
                            PMDL *chain, PIO_STATUS_BLOCK iosb)
{
    PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
    PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
    if (!irp) {
        iosb->Status = STATUS_INSUFFICIENT_RESOURCES;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    irp->Flags = IRP_SYNCHRONOUS_API;
    irp->RequestorMode = KernelMode;
    irp->Tail.Overlay.Thread = PsCurrentThread();
    irp->Tail.Overlay.OriginalFileObject = file;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = major;
    stack->MinorFunction = IRP_MN_MDL_;
    stack->FileObject = file;
    FsRtlpParameters(stack)->Read.Length = length;
    FsRtlpParameters(stack)->Read.Key = key;
    FsRtlpParameters(stack)->Read.ByteOffset = *offset;
    NTSTATUS status = IoSynchronousCallDriver(device, irp);
    iosb->Status = irp->IoStatus.Status;
    iosb->Information = irp->IoStatus.Information;
    if (NT_SUCCESS(status)) {
        *chain = irp->MdlAddress;
        irp->MdlAddress = nullptr;
    }
    IoFreeIrp(irp);
    return status;
}

NTSTATUS NTAPI FsRtlMdlReadEx(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG key, PMDL *chain,
                              PIO_STATUS_BLOCK iosb)
{
    if (FsRtlMdlRead(file, offset, length, key, chain, iosb))
        return STATUS_SUCCESS;
    return mdl_request(IRP_MJ_READ, file, offset, length, key, chain, iosb);
}

NTSTATUS NTAPI FsRtlPrepareMdlWriteEx(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG key, PMDL *chain,
                                      PIO_STATUS_BLOCK iosb)
{
    if (FsRtlPrepareMdlWrite(file, offset, length, key, chain, iosb))
        return STATUS_SUCCESS;
    return mdl_request(IRP_MJ_WRITE, file, offset, length, key, chain, iosb);
}
