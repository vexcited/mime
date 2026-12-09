#include "fsrtl.h"

/*
 * the oplock package as mime has it: no oplock is ever granted, as when every request meets a state that refuses it.
 * a request completes with STATUS_OPLOCK_NOT_GRANTED, an acknowledgement of a break that never came is a protocol
 * error, and since nothing is held nothing has to break, so every operation goes on at once.
 */
#define STATUS_OPLOCK_NOT_GRANTED_ ((NTSTATUS)0xC00000E2L)
#define STATUS_INVALID_OPLOCK_PROTOCOL_ ((NTSTATUS)0xC00000E3L)
#define STATUS_INVALID_DEVICE_REQUEST_ ((NTSTATUS)0xC0000010L)
#define FSCTL_REQUEST_OPLOCK_LEVEL_1 0x90000
#define FSCTL_REQUEST_OPLOCK_LEVEL_2 0x90004
#define FSCTL_REQUEST_BATCH_OPLOCK 0x90008
#define FSCTL_OPLOCK_BREAK_ACKNOWLEDGE 0x9000C
#define FSCTL_OPBATCH_ACK_CLOSE_PENDING 0x90010
#define FSCTL_OPLOCK_BREAK_NOTIFY 0x90014
#define FSCTL_OPLOCK_BREAK_ACK_NO_2 0x90050
#define FSCTL_REQUEST_FILTER_OPLOCK 0x9005C
#define FSCTL_REQUEST_OPLOCK 0x90240
#define OPLOCK_LEVEL_CACHE_WRITE 0x4
#define REQUEST_OPLOCK_INPUT_FLAG_ACK 0x2

typedef PVOID OPLOCK, *POPLOCK;

void NTAPI FsRtlInitializeOplock(POPLOCK oplock)
{
    *oplock = nullptr;
}

void NTAPI FsRtlUninitializeOplock(POPLOCK oplock)
{
    *oplock = nullptr;
}

static ULONG fsctl_code(PIRP irp)
{
    return FsRtlpParameters(IoGetCurrentIrpStackLocation(irp))->FileSystemControl.FsControlCode;
}

static NTSTATUS finish(PIRP irp, NTSTATUS status)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

NTSTATUS NTAPI FsRtlOplockFsctrlEx(POPLOCK oplock, PIRP irp, ULONG open_count, ULONG flags)
{
    ULONG code = fsctl_code(irp);
    switch (code) {
    case FSCTL_REQUEST_OPLOCK_LEVEL_1:
    case FSCTL_REQUEST_OPLOCK_LEVEL_2:
    case FSCTL_REQUEST_BATCH_OPLOCK:
    case FSCTL_REQUEST_FILTER_OPLOCK:
        return finish(irp, STATUS_OPLOCK_NOT_GRANTED_);
    case FSCTL_REQUEST_OPLOCK: {
        /* an acknowledgement through the new request, of a break that was never sent. */
        const USHORT *input = irp->AssociatedIrp.SystemBuffer;
        if (input && (input[4] & REQUEST_OPLOCK_INPUT_FLAG_ACK))
            return finish(irp, STATUS_INVALID_OPLOCK_PROTOCOL_);
        return finish(irp, STATUS_OPLOCK_NOT_GRANTED_);
    }
    case FSCTL_OPLOCK_BREAK_ACKNOWLEDGE:
    case FSCTL_OPBATCH_ACK_CLOSE_PENDING:
    case FSCTL_OPLOCK_BREAK_ACK_NO_2:
        return finish(irp, STATUS_INVALID_OPLOCK_PROTOCOL_);
    case FSCTL_OPLOCK_BREAK_NOTIFY:
        return finish(irp, STATUS_SUCCESS);
    default:
        return finish(irp, STATUS_INVALID_DEVICE_REQUEST_);
    }
}

NTSTATUS NTAPI FsRtlOplockFsctrl(POPLOCK oplock, PIRP irp, ULONG open_count)
{
    return FsRtlOplockFsctrlEx(oplock, irp, open_count, 0);
}

NTSTATUS NTAPI FsRtlCheckOplockEx(POPLOCK oplock, PIRP irp, ULONG flags, PVOID context, PVOID wait_routine,
                                  PVOID prepost_routine)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlCheckOplockEx2(POPLOCK oplock, PIRP irp, ULONG flags, ULONG flags2, PVOID context,
                                   PVOID wait_routine, PVOID prepost_routine, ULONG64 timeout, PVOID notify_context,
                                   PVOID notify_routine)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlCheckOplock(POPLOCK oplock, PIRP irp, PVOID context, PVOID wait_routine, PVOID prepost_routine)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlCheckOplockForFsFilterCallback(POPLOCK oplock, PVOID callback_data, ULONG flags,
                                                   PVOID notify_routine)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlOplockBreakH(POPLOCK oplock, PIRP irp, ULONG flags, PVOID context, PVOID wait_routine,
                                 PVOID prepost_routine)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlOplockBreakH2(POPLOCK oplock, PIRP irp, ULONG flags, ULONG flags2, PVOID context,
                                  PVOID wait_routine, PVOID prepost_routine, PVOID grant_routine, PVOID grant_context)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlOplockBreakToNone(POPLOCK oplock, PIO_STACK_LOCATION stack, PIRP irp, PVOID context,
                                      PVOID wait_routine, PVOID prepost_routine)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlOplockBreakToNoneEx(POPLOCK oplock, PIRP irp, ULONG flags, PVOID context, PVOID wait_routine,
                                        PVOID prepost_routine)
{
    return STATUS_SUCCESS;
}

BOOLEAN NTAPI FsRtlOplockIsFastIoPossible(POPLOCK oplock)
{
    return TRUE;
}

BOOLEAN NTAPI FsRtlCurrentBatchOplock(POPLOCK oplock)
{
    return FALSE;
}

BOOLEAN NTAPI FsRtlCurrentOplock(POPLOCK oplock)
{
    return FALSE;
}

BOOLEAN NTAPI FsRtlCurrentOplockH(POPLOCK oplock)
{
    return FALSE;
}

/* a level 2 request, or a request without the write caching level, asks for a shared oplock. */
BOOLEAN NTAPI FsRtlOplockIsSharedRequest(PIRP irp)
{
    ULONG code = fsctl_code(irp);
    if (code == FSCTL_REQUEST_OPLOCK)
        return !(((const ULONG *)irp->AssociatedIrp.SystemBuffer)[1] & OPLOCK_LEVEL_CACHE_WRITE);
    return code == FSCTL_REQUEST_OPLOCK_LEVEL_2;
}

/* file objects opened with no oplock key are their own key. */
BOOLEAN NTAPI FsRtlOplockKeysEqual(PFILE_OBJECT a, PFILE_OBJECT b)
{
    return a == b;
}

PEPROCESS NTAPI FsRtlOplockGetAnyBreakOwnerProcess(POPLOCK oplock)
{
    return nullptr;
}
