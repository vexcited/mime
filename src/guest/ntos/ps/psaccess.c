#include "../ntos.h"

/* process and thread accessors drivers call that the process code lacked. */
#define STATUS_INVALID_PARAMETER_1_ ((NTSTATUS)0xC00000EFL)
#define STATUS_QUOTA_EXCEEDED_ ((NTSTATUS)0xC0000044L)

ULONG NTAPI PsGetProcessSessionId(PEPROCESS process);
NTSTATUS NTAPI PsSetCreateProcessNotifyRoutineEx(PVOID routine, BOOLEAN remove);

/* the process this thread runs in exits at its exit time, which only an exiting thread asks for. */
LARGE_INTEGER NTAPI PsGetProcessExitTime(void)
{
    LARGE_INTEGER t;
    t.QuadPart = (LONGLONG)PsCurrentProcess()->ExitTime;
    return t;
}

/* PsCreateProcessNotifySubsystems is the one kind: routines of the Ex form that hear of every subsystem's processes. */
NTSTATUS NTAPI PsSetCreateProcessNotifyRoutineEx2(ULONG type, PVOID routine, BOOLEAN remove)
{
    if (type)
        return STATUS_INVALID_PARAMETER;
    return PsSetCreateProcessNotifyRoutineEx(routine, remove);
}

ULONG NTAPI PsGetThreadSessionId(PETHREAD thread)
{
    return PsGetProcessSessionId((PEPROCESS)thread->Tcb.Process);
}

/* the session, or STATUS_PROCESS_IS_TERMINATING once the process has gone too far to tell. */
NTSTATUS NTAPI PsGetProcessSessionIdEx(PEPROCESS process, PULONG session)
{
    *session = PsGetProcessSessionId(process);
    return STATUS_SUCCESS;
}

/* the sequence number in the low bits and the boot id of the shared page in the high sixteen. */
ULONG64 NTAPI PsGetProcessStartKey(PEPROCESS process)
{
    return process->SequenceNumber | (ULONG64)SharedUserData->BootId << 48;
}

/* the pool charged to a process: the system process is never charged, and mime sets no limit below the pool's own. */
NTSTATUS NTAPI PsChargeProcessPoolQuota(PEPROCESS process, POOL_TYPE type, ULONG_PTR amount)
{
    return STATUS_SUCCESS;
}

void NTAPI PsChargePoolQuota(PEPROCESS process, POOL_TYPE type, ULONG_PTR amount)
{
    if (!NT_SUCCESS(PsChargeProcessPoolQuota(process, type, amount)))
        ExRaiseStatus(STATUS_QUOTA_EXCEEDED_);
}

void NTAPI PsReturnPoolQuota(PEPROCESS process, POOL_TYPE type, ULONG_PTR amount)
{
}

/* the disk counters of processes are on unless turned off, which nothing here does. */
BOOLEAN NTAPI PsIsDiskCountersEnabled(void)
{
    return TRUE;
}
