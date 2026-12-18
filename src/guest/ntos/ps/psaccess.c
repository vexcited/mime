#include "../ntos.h"
#include <mime/ntse.h>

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

#define PS_PROC_PAGED_POOL_OFFSET 0x5d0u
#define PS_PROC_NONPAGED_POOL_OFFSET 0x5d8u
#define PS_PAGED_POOL_QUOTA_LIMIT ((SIZE_T)0x400000000ull)
#define PS_NONPAGED_POOL_QUOTA_LIMIT ((SIZE_T)0x200000000ull)

static volatile SIZE_T *ps_quota_slot(PEPROCESS process, POOL_TYPE type)
{
  ULONG offset = (type & 1) ? PS_PROC_PAGED_POOL_OFFSET
                            : PS_PROC_NONPAGED_POOL_OFFSET;
  return (volatile SIZE_T *)((UCHAR *)process + offset);
}

NTSTATUS NTAPI PsChargeProcessPoolQuota(PEPROCESS process, POOL_TYPE type,
                                        ULONG_PTR amount)
{
  if (!amount || !process || process == PsInitialSystemProcess ||
      process->SystemProcess)
    return STATUS_SUCCESS;

  SIZE_T limit = (type & 1) ? PS_PAGED_POOL_QUOTA_LIMIT
                            : PS_NONPAGED_POOL_QUOTA_LIMIT;
  if (amount > limit)
    return STATUS_QUOTA_EXCEEDED_;

  volatile SIZE_T *slot = ps_quota_slot(process, type);
  SIZE_T cur = __atomic_load_n(slot, __ATOMIC_RELAXED);
  for (;;) {
    if (cur > limit - amount)
      return STATUS_QUOTA_EXCEEDED_;
    SIZE_T next = cur + amount;
    if (__atomic_compare_exchange_n(slot, &cur, next, TRUE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_RELAXED))
      return STATUS_SUCCESS;
  }
}

void NTAPI PsChargePoolQuota(PEPROCESS process, POOL_TYPE type,
                             ULONG_PTR amount)
{
  NTSTATUS status = PsChargeProcessPoolQuota(process, type, amount);
  if (!NT_SUCCESS(status))
    ExRaiseStatus(status);
}

void NTAPI PsReturnPoolQuota(PEPROCESS process, POOL_TYPE type,
                             ULONG_PTR amount)
{
  if (!amount || !process || process == PsInitialSystemProcess ||
      process->SystemProcess)
    return;

  volatile SIZE_T *slot = ps_quota_slot(process, type);
  SIZE_T cur = __atomic_load_n(slot, __ATOMIC_RELAXED);
  for (;;) {
    SIZE_T next = cur > amount ? cur - amount : 0;
    if (__atomic_compare_exchange_n(slot, &cur, next, TRUE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_RELAXED))
      return;
  }
}

/* the disk counters of processes are on unless turned off, which nothing here does. */
BOOLEAN NTAPI PsIsDiskCountersEnabled(void)
{
    return TRUE;
}

extern FAST_MUTEX SeLock;

NTSTATUS NTAPI PsImpersonateClient(PETHREAD thread, PACCESS_TOKEN token,
                                   BOOLEAN copy_on_open,
                                   BOOLEAN effective_only,
                                   SECURITY_IMPERSONATION_LEVEL level);

NTSTATUS NTAPI PsChargeProcessNonPagedPoolQuota(PEPROCESS process,
                                                SIZE_T amount)
{
  return PsChargeProcessPoolQuota(process, NonPagedPool, amount);
}

void NTAPI PsReturnProcessNonPagedPoolQuota(PEPROCESS process, SIZE_T amount)
{
  PsReturnPoolQuota(process, NonPagedPool, amount);
}

typedef struct _PS_IMPERSONATION_STATE {
  PACCESS_TOKEN Token;
  BOOLEAN CopyOnOpen;
  BOOLEAN EffectiveOnly;
  UCHAR Reserved[2];
  SECURITY_IMPERSONATION_LEVEL Level;
} PS_IMPERSONATION_STATE;

BOOLEAN NTAPI PsDisableImpersonation(PETHREAD thread, PVOID state_out)
{
  PS_IMPERSONATION_STATE *state = state_out;
  if (!thread || !state)
    return FALSE;

  ExAcquireFastMutex(&SeLock);
  struct _TOKEN *tok = thread->ImpersonationToken;
  if (!tok) {
    ExReleaseFastMutex(&SeLock);
    memset(state, 0, sizeof(*state));
    return FALSE;
  }

  state->Token = tok;
  state->CopyOnOpen = thread->CopyOnOpen;
  state->EffectiveOnly = thread->EffectiveOnly;
  state->Reserved[0] = 0;
  state->Reserved[1] = 0;
  state->Level = (SECURITY_IMPERSONATION_LEVEL)thread->ImpersonationLevel;

  thread->ImpersonationToken = nullptr;
  thread->CopyOnOpen = FALSE;
  thread->EffectiveOnly = FALSE;
  thread->ImpersonationLevel = 0;
  ExReleaseFastMutex(&SeLock);
  return TRUE;
}

void NTAPI PsRestoreImpersonation(PETHREAD thread, PVOID state_in)
{
  const PS_IMPERSONATION_STATE *state = state_in;
  if (!thread || !state || !state->Token)
    return;

  ExAcquireFastMutex(&SeLock);
  struct _TOKEN *old = thread->ImpersonationToken;
  thread->ImpersonationToken = (struct _TOKEN *)state->Token;
  thread->CopyOnOpen = state->CopyOnOpen != 0;
  thread->EffectiveOnly = state->EffectiveOnly != 0;
  thread->ImpersonationLevel = (UCHAR)state->Level;
  ExReleaseFastMutex(&SeLock);

  if (old)
    ObDereferenceObject(old);
}

void NTAPI PsRevertThreadToSelf(PETHREAD thread)
{
  if (!thread)
    return;

  PsImpersonateClient(thread, nullptr, FALSE, FALSE, 2);
}

#define PS_JOB_LOCK_STRIPES 16u
#define PS_JOB_LOCK_TAG KI_TAG('P', 's', 'J', 'L')

static PERESOURCE g_job_locks;

PERESOURCE NTAPI PsGetJobLock(PVOID job)
{
  if (!job)
    return nullptr;

  PERESOURCE locks = __atomic_load_n(&g_job_locks, __ATOMIC_ACQUIRE);
  if (!locks) {
    PERESOURCE fresh = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, PS_JOB_LOCK_STRIPES * sizeof(ERESOURCE),
      PS_JOB_LOCK_TAG);
    if (!fresh)
      return nullptr;

    for (ULONG i = 0; i < PS_JOB_LOCK_STRIPES; i++)
      ExInitializeResourceLite(&fresh[i]);

    PERESOURCE expected = nullptr;
    if (__atomic_compare_exchange_n(&g_job_locks, &expected, fresh, FALSE,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      locks = fresh;
    }
    else {
      ExFreePoolWithTag(fresh, PS_JOB_LOCK_TAG);
      locks = expected;
    }
  }

  ULONG idx = (ULONG)(((ULONG_PTR)job >> 6) ^ ((ULONG_PTR)job >> 12)) &
              (PS_JOB_LOCK_STRIPES - 1u);
  return &locks[idx];
}

NTSTATUS NTAPI PsQueryProcessExceptionFlags(PEPROCESS process, ULONG flags,
                                            PULONG exception_flags)
{
  if (flags & ~1u)
    return STATUS_INVALID_PARAMETER_2;

  if (!process || !exception_flags)
    return STATUS_INVALID_PARAMETER;

  if (!process->Peb || ((flags & 1u) && !process->Wow64Peb))
    return STATUS_NOT_SUPPORTED;

  if (process->Terminating || process->Exited)
    return STATUS_PROCESS_IS_TERMINATING;

  PVOID addr = (flags & 1u)
                 ? (PVOID)((PUCHAR)process->Wow64Peb + 0x28)
                 : (PVOID)((PUCHAR)process->Peb + 0x50);

  ULONG value = 0;
  BOOLEAN attach = process != PsCurrentProcess();
  KAPC_STATE saved;
  if (attach)
    KeStackAttachProcess(&process->Pcb, &saved);

  NTSTATUS status = KiCopyFromUser(&value, addr, sizeof(value));

  if (attach)
    KeUnstackDetachProcess(&saved);

  if (NT_SUCCESS(status))
    *exception_flags = value;

  return status;
}

ULONG64 NTAPI PsQueryTotalCycleTimeProcess(PEPROCESS process,
                                           PULONG64 cycle_time_stamp)
{
  if (!process) {
    if (cycle_time_stamp)
      *cycle_time_stamp = HalReadCounter();
    return 0;
  }

  ULONG64 lock = KiAcquireDispatcherLock();
  ULONG64 now = HalReadCounter();
  ULONG64 cycles = process->GoneCycleTime;

  for (PLIST_ENTRY e = process->ThreadListHead.Flink;
       e != &process->ThreadListHead; e = e->Flink) {
    PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
    cycles += t->Tcb.CycleTime;
    if (t->Tcb.State == Running && t->Tcb.Processor < KeNumberProcessors) {
      PKPRCB prcb = KiProcessorBlock[t->Tcb.Processor];
      if (prcb && prcb->CurrentThread == &t->Tcb && prcb->StartCycles &&
          now > prcb->StartCycles)
        cycles += now - prcb->StartCycles;
    }
  }

  KiReleaseDispatcherLock(lock);

  if (cycle_time_stamp)
    *cycle_time_stamp = now;

  return cycles;
}

NTSTATUS NTAPI PsSetProcessSecurityPort(PEPROCESS process, PVOID port)
{
  if (!process)
    return STATUS_INVALID_PARAMETER;

  __atomic_store_n(&process->SecurityPort, port, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

static PVOID volatile g_lego_notify_routine;

ULONG NTAPI PsSetLegoNotifyRoutine(PVOID routine)
{
  __atomic_store_n(&g_lego_notify_routine, routine, __ATOMIC_RELEASE);
  return 0x2d0u;
}

KI_PAGEDATA BOOLEAN PsUILanguageComitted = TRUE;

DECLSPEC_NORETURN void NTAPI PsUnEstablishWin32Callouts(void)
{
  KeBugCheckEx(0x1FCu, 0, 0, 0, 0);
}

BOOLEAN NTAPI PsWow64IsMachineSupported(USHORT machine)
{
  if (!machine || machine == 0x3A64u)
    return FALSE;

  if (machine == IMAGE_FILE_MACHINE_I386)
    return PspWow64NtdllSection != nullptr;

  return FALSE;
}
