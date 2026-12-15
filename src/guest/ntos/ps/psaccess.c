#include "../ntos.h"

/* process and thread accessors drivers call that the process code lacked. */
#define STATUS_QUOTA_EXCEEDED_ ((NTSTATUS)0xC0000044L)

ULONG NTAPI PsGetProcessSessionId(PEPROCESS process);
NTSTATUS PspSetCreateProcessNotifyRoutineEx2(ULONG type, PVOID routine,
                                             BOOLEAN remove);

LARGE_INTEGER NTAPI PsGetProcessExitTime(void)
{
  LARGE_INTEGER t;
  t.QuadPart = (LONGLONG)PsCurrentProcess()->ExitTime;
  return t;
}

NTSTATUS NTAPI PsSetCreateProcessNotifyRoutineEx2(ULONG type, PVOID routine,
                                                  BOOLEAN remove)
{
  return PspSetCreateProcessNotifyRoutineEx2(type, routine, remove);
}

ULONG NTAPI PsGetThreadSessionId(PETHREAD thread)
{
    return PsGetProcessSessionId((PEPROCESS)thread->Tcb.Process);
}

/* Windows answers -1 for a process without a session. every process of mime has one. */
ULONG NTAPI PsGetProcessSessionIdEx(PEPROCESS process)
{
    return PsGetProcessSessionId(process);
}

/* the sequence number in the low bits and the boot id of the shared page in the high sixteen. */
ULONG64 NTAPI PsGetProcessStartKey(PEPROCESS process)
{
    return process->SequenceNumber | (ULONG64)SharedUserData->BootId << 48;
}

typedef struct _MI_SESSION_SPACE {
  ULONG64 ReferenceCount;
  ULONG SessionId;
  ULONG Pad;
  ULONG64 Reserved[6];
} MI_SESSION_SPACE;
MIME_STATIC_ASSERT(offsetof(MI_SESSION_SPACE, SessionId) == 0x8,
                   "MI_SESSION_SPACE.SessionId");

static MI_SESSION_SPACE *volatile g_sessions[16];

PVOID PsSessionSpaceForId(ULONG session_id)
{
  if (session_id >= RTL_NUMBER_OF(g_sessions))
    session_id = 0;
  MI_SESSION_SPACE *s = __atomic_load_n(&g_sessions[session_id], __ATOMIC_ACQUIRE);
  if (s)
    return s;
  MI_SESSION_SPACE *fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh),
                                            KI_TAG('M', 'm', 'S', 's'));
  if (!fresh)
    return nullptr;
  fresh->ReferenceCount = 1;
  fresh->SessionId = session_id;
  MI_SESSION_SPACE *expected = nullptr;
  if (!__atomic_compare_exchange_n(&g_sessions[session_id], &expected, fresh,
                                   FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    ExFreePool(fresh);
    return expected;
  }
  return fresh;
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
