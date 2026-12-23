#include "../ntos.h"

/* the fields of windows' KINTERRUPT the synchronization routines read, at its offsets. */
typedef struct _KI_INTERRUPT_VIEW {
    UCHAR Reserved000[0x48];
    PKSPIN_LOCK ActualLock;
    UCHAR Reserved050[0xd];
    KIRQL SynchronizeIrql;
    UCHAR Reserved05E[0x22];
    PKEVENT PassiveEvent;
} KI_INTERRUPT_VIEW;
MIME_FIELD_AT(KI_INTERRUPT_VIEW, ActualLock, 0x48);
MIME_FIELD_AT(KI_INTERRUPT_VIEW, SynchronizeIrql, 0x5d);
MIME_FIELD_AT(KI_INTERRUPT_VIEW, PassiveEvent, 0x80);

typedef BOOLEAN(NTAPI *PKSYNCHRONIZE_ROUTINE)(PVOID context);

/* an interrupt serviced at passive level is synchronized with by its event, the others by their lock at their level. */
BOOLEAN NTAPI KeSynchronizeExecution(PVOID interrupt, PKSYNCHRONIZE_ROUTINE routine, PVOID context)
{
    KI_INTERRUPT_VIEW *i = interrupt;
    if (!i->SynchronizeIrql) {
        KeEnterCriticalRegion();
        KeWaitForSingleObject(i->PassiveEvent, Executive, KernelMode, FALSE, nullptr);
        BOOLEAN result = routine(context);
        KeSetEvent(i->PassiveEvent, 0, FALSE);
        KeLeaveCriticalRegion();
        return result;
    }
    KIRQL irql = KfRaiseIrql(i->SynchronizeIrql);
    KeAcquireSpinLockAtDpcLevel(i->ActualLock);
    BOOLEAN result = routine(context);
    KeReleaseSpinLockFromDpcLevel(i->ActualLock);
    KeLowerIrql(irql);
    return result;
}

KIRQL NTAPI KeAcquireInterruptSpinLock(PVOID interrupt)
{
    KI_INTERRUPT_VIEW *i = interrupt;
    if (!i->SynchronizeIrql)
        KeBugCheckEx(0x13B, 1, (ULONG_PTR)interrupt, 0, 0); /* PASSIVE_INTERRUPT_ERROR. */
    KIRQL irql = KfRaiseIrql(i->SynchronizeIrql);
    KeAcquireSpinLockAtDpcLevel(i->ActualLock);
    return irql;
}

void NTAPI KeReleaseInterruptSpinLock(PVOID interrupt, KIRQL irql)
{
    KI_INTERRUPT_VIEW *i = interrupt;
    KeReleaseSpinLockFromDpcLevel(i->ActualLock);
    KeLowerIrql(irql);
}

typedef struct _KDPC_WATCHDOG_INFORMATION {
    ULONG DpcTimeLimit;
    ULONG DpcTimeCount;
    ULONG DpcWatchdogLimit;
    ULONG DpcWatchdogCount;
    ULONG Reserved;
} KDPC_WATCHDOG_INFORMATION, *PKDPC_WATCHDOG_INFORMATION;

/* there is no dpc watchdog: no limit and no count, which is what windows tells with its watchdog off. */
NTSTATUS NTAPI KeQueryDpcWatchdogInformation(PKDPC_WATCHDOG_INFORMATION information)
{
    if (KiCurrentIrql() < DISPATCH_LEVEL)
        return STATUS_UNSUCCESSFUL;
    memset(information, 0, sizeof(*information));
    return STATUS_SUCCESS;
}

/*
 * a dpc runs under the kernel lock, so none runs on another processor while this one holds it: one not removed has
 * ended, or is the caller itself.
 */
BOOLEAN NTAPI KeRemoveQueueDpcEx(PRKDPC dpc, BOOLEAN wait_if_active)
{
    (void)wait_if_active;
    return KeRemoveQueueDpc(dpc);
}

/* other dpcs waiting, or a thread waiting for the processor. */
LOGICAL NTAPI KeShouldYieldProcessor(void)
{
    ULONG64 s = KiDisableInterrupts();
    PKPRCB prcb = KeGetCurrentPrcb();
    LOGICAL yield = prcb->DpcHead.Next != nullptr || prcb->DispatchPending;
    KiRestoreInterrupts(s);
    return yield;
}

KIRQL NTAPI KeGetEffectiveIrql(void)
{
    return KiInterruptsEnabled() ? KiCurrentIrql() : HIGH_LEVEL;
}

void NTAPI KeAttachProcess(PRKPROCESS process)
{
    PKTHREAD thread = KiCurrentThread();
    if (thread->ApcStateProcess == process)
        return;
    /* INVALID_PROCESS_ATTACH_ATTEMPT: attached already, or in a dpc. */
    BOOLEAN attached = thread->ApcStateProcess != thread->Process;
    if (attached || KiCurrentIrql() >= DISPATCH_LEVEL)
        KeBugCheckEx(0x00000005, (ULONG_PTR)process, (ULONG_PTR)thread->ApcStateProcess, attached, KiCurrentIrql());
    /* the thread was not attached, so nothing goes into the state. */
    KAPC_STATE state;
    KeStackAttachProcess(process, &state);
}

void NTAPI KeDetachProcess(void)
{
    if (!KiCurrentThread()->ApcStateIndex)
        return;
    KAPC_STATE state = {};
    KeUnstackDetachProcess(&state);
}

/* the kernel and user time of the thread in clock ticks. */
ULONG NTAPI KeQueryRuntimeThread(PKTHREAD thread, PULONG user_time)
{
    *user_time = (ULONG)(thread->UserTime / KI_CLOCK_TICK_HNS);
    return (ULONG)(thread->KernelTime / KI_CLOCK_TICK_HNS);
}

/* the counter runs at the processor's clock on x64; the thread's cycles are its run time in counts of it. */
ULONG64 NTAPI KeQueryTotalCycleTimeThread(PKTHREAD thread, PULONG64 timestamp)
{
  ULONG64 now = HalReadCounter();
  if (timestamp)
    *timestamp = now;
  ULONG64 cycles = thread->CycleTime;
  if (thread->State == Running && thread->Processor < KeNumberProcessors) {
    PKPRCB prcb = KiProcessorBlock[thread->Processor];
    if (prcb && prcb->CurrentThread == thread && prcb->StartCycles &&
        now > prcb->StartCycles)
      cycles += now - prcb->StartCycles;
  }
  if (!cycles && (thread->KernelTime || thread->UserTime))
    cycles = HalHnsToCounter(thread->KernelTime + thread->UserTime);
  return cycles;
}

BOOLEAN NTAPI KeSetKernelStackSwapEnable(BOOLEAN enable)
{
    PKTHREAD thread = KiCurrentThread();
    BOOLEAN old = !thread->StackSwapDisabled;
    thread->StackSwapDisabled = !enable;
    return old;
}

/* no scheduling groups, so the priority of the thread is its effective one. */
LONG NTAPI KeQueryEffectivePriorityThread(PKTHREAD thread)
{
    return thread->Priority;
}

ULONG KiRetpolineFlags;

ULONG NTAPI KeReenterRetpolinedCode(void)
{
  ULONG flags = __atomic_load_n(&KiRetpolineFlags, __ATOMIC_RELAXED);
  if (flags & 1u)
    KiMemoryBarrierFull();
  return flags;
}

/* what stays pending in a list of user apcs one was taken from. */
static UCHAR user_apcs_left(PLIST_ENTRY head, UCHAR pending)
{
    if (IsListEmpty(head))
        return 0;
    for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
        if (CONTAINING_RECORD(e, KAPC, ApcListEntry)->KernelRoutine ==
            KeSpecialUserApcKernelRoutine)
            return pending;
    }
    return pending & (UCHAR)~KI_USER_APC_SPECIAL;
}

BOOLEAN NTAPI KeRemoveQueueApc(PKAPC apc)
{
    PKTHREAD thread = apc->Thread;
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN inserted = apc->Inserted;
    if (inserted) {
        apc->Inserted = FALSE;
        RemoveEntryList(&apc->ApcListEntry);
        /* the same rule as KeInsertQueueApc for the list it was in. */
        BOOLEAN saved = thread->ApcStateIndex != 0 &&
                        apc->ApcStateIndex == OriginalApcEnvironment;
        PLIST_ENTRY head = saved ? &thread->SavedApcListHead[apc->ApcMode]
                                 : &thread->ApcListHead[apc->ApcMode];
        if (apc->ApcMode == UserMode) {
            if (saved)
                thread->SavedUserApcPending =
                    user_apcs_left(head, thread->SavedUserApcPending);
            else
                thread->UserApcPending =
                    user_apcs_left(head, thread->UserApcPending);
        }
        else if (IsListEmpty(head)) {
            if (saved)
                thread->SavedKernelApcPending = FALSE;
            else
                thread->KernelApcPending = FALSE;
        }
    }
    KiReleaseDispatcherLock(s);
    return inserted;
}

BOOLEAN NTAPI KeIsWaitListEmpty(PVOID object)
{
    PDISPATCHER_HEADER header = object;
    KiMemoryBarrierFull();
    return IsListEmpty(&header->WaitListHead);
}

ULONG NTAPI KeQueryTypeEvent(PRKEVENT event)
{
    return event->Header.Type & 0x7F;
}

/* the kernel apcs of the thread now when it can take them, at the next lowering of the level otherwise. */
void NTAPI KiCheckForKernelApcDelivery(void)
{
    PKTHREAD thread = KiCurrentThread();
    if (KiCurrentIrql() != PASSIVE_LEVEL) {
        thread->KernelApcPending = TRUE;
        return;
    }
    KiDeliverApcs(KernelMode, nullptr);
}

/*
 * stacks a driver reserves for KeExpandKernelStackAndCalloutEx, which runs its callout on the stack of the thread here:
 * a kernel stack grows on demand into a reserve larger than windows expands to, so the block holds no stacks of its
 * own. it is laid out and checked as windows does.
 */
#define CALLOUT_STACK_MAGIC 0x6B616453 /* "Sdak". */

typedef struct _KI_CALLOUT_STACKS {
    ULONG Magic;
    BOOLEAN Large;
    UCHAR Depth;
    UCHAR Spare;
    BOOLEAN Single;
    KMUTEX Lock;
    PVOID Stacks[];
} KI_CALLOUT_STACKS;
MIME_FIELD_AT(KI_CALLOUT_STACKS, Stacks, 0x40);

NTSTATUS NTAPI KeAllocateCalloutStackEx(ULONG type, UCHAR depth, PVOID reserved, PVOID *context)
{
    BOOLEAN large = FALSE, single = FALSE;
    if (type == 1) {
        large = TRUE;
    } else if (type == 2) {
        single = TRUE;
        if (depth != 1)
            return STATUS_INVALID_PARAMETER_2;
    } else if (type) {
        return STATUS_INVALID_PARAMETER_1;
    }
    if (!depth)
        return STATUS_INVALID_PARAMETER_2;
    if (reserved)
        return STATUS_INVALID_PARAMETER_3;
    KI_CALLOUT_STACKS *stacks = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*stacks) + depth * sizeof(PVOID),
                                                KI_TAG('K', 'e', 'S', 'c'));
    if (!stacks)
        return STATUS_INSUFFICIENT_RESOURCES;
    stacks->Magic = CALLOUT_STACK_MAGIC;
    stacks->Large = large;
    stacks->Depth = depth;
    stacks->Spare = 0;
    stacks->Single = single;
    KeInitializeMutex(&stacks->Lock, 0);
    *context = stacks;
    return STATUS_SUCCESS;
}

PVOID NTAPI KeAllocateCalloutStack(BOOLEAN large)
{
    PVOID context = nullptr;
    return NT_SUCCESS(KeAllocateCalloutStackEx(large ? 1 : 0, 1, nullptr, &context)) ? context : nullptr;
}

void NTAPI KeFreeCalloutStack(PVOID context)
{
    ExFreePool(context);
}

typedef void(NTAPI *PWORKER_THREAD_ROUTINE)(PVOID parameter);

typedef struct _WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    PWORKER_THREAD_ROUTINE WorkerRoutine;
    PVOID Parameter;
} WORK_QUEUE_ITEM, *PWORK_QUEUE_ITEM;

void NTAPI ExQueueWorkItem(PWORK_QUEUE_ITEM item, ULONG type);

/* the system partition's queues always take work, so the item is queued as by ExQueueWorkItem. */
BOOLEAN NTAPI ExTryQueueWorkItem(PWORK_QUEUE_ITEM item, ULONG type)
{
    /* WORKER_INVALID: an item queued twice, a queue that does not exist, a routine outside the kernel. */
    if (item->List.Flink)
        KeBugCheckEx(0xE4, 1, (ULONG_PTR)item, type, 0);
    if (type - 7 <= 0x18 || type >= 64)
        KeBugCheckEx(0xE4, 6, (ULONG_PTR)item, type, 0);
    if ((LONG_PTR)item->WorkerRoutine >= 0)
        KeBugCheckEx(0xE4, 7, (ULONG_PTR)item, (ULONG_PTR)item->WorkerRoutine, 0);
    ExQueueWorkItem(item, type);
    return TRUE;
}

/*
 * an event whose signal queues a dpc: a wait block, the dpc and the event, windows' 0x40 bytes. the block holds the dpc
 * where a waiting thread would be, see KiSignalWaiters.
 */
typedef struct _KI_DPC_EVENT {
    KWAIT_BLOCK WaitBlock;
    PKDPC Dpc;
    PKEVENT Event;
} KI_DPC_EVENT;
MIME_STATIC_ASSERT(sizeof(KI_DPC_EVENT) == 0x40, "dpc event");

NTSTATUS NTAPI ExCreateDpcEvent(PVOID *dpc_event, PKEVENT *event, PKDPC dpc)
{
    KI_DPC_EVENT *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), KI_TAG('D', 'p', 'c', 'W'));
    if (!e)
        return STATUS_INSUFFICIENT_RESOURCES;
    PKEVENT object;
    NTSTATUS status = ObCreateObject(ExEventType, nullptr, KernelMode, sizeof(KEVENT), (PVOID *)&object);
    if (!NT_SUCCESS(status)) {
        ExFreePool(e);
        return status;
    }
    KeInitializeEvent(object, SynchronizationEvent, FALSE);
    e->Dpc = dpc;
    e->Event = object;
    e->WaitBlock.BlockState = KI_WAIT_BLOCK_INACTIVE;
    *dpc_event = e;
    *event = object;
    return STATUS_SUCCESS;
}

void NTAPI ExDeleteDpcEvent(PVOID dpc_event)
{
    KI_DPC_EVENT *e = dpc_event;
    ObDereferenceObject(e->Event);
    ExFreePool(e);
}

/*
 * the dpc is queued at the next signal of the event. a signal already there is taken, and then the dpc is queued now,
 * or the wait is set for the signal after when wait_next asks it. TRUE when the signal was there.
 */
BOOLEAN NTAPI ExQueueDpcEventWait(PVOID dpc_event, BOOLEAN wait_next)
{
    KI_DPC_EVENT *e = dpc_event;
    PKWAIT_BLOCK b = &e->WaitBlock;
    if (b->BlockState != KI_WAIT_BLOCK_INACTIVE)
        __fastfail(5); /* FAST_FAIL_INVALID_ARG. */
    b->WaitType = WaitDpc;
    b->BlockState = KI_WAIT_BLOCK_ACTIVE;
    b->Thread = (PKTHREAD)e->Dpc;
    b->Object = e->Event;
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN signaled = e->Event->Header.SignalState > 0;
    if (signaled)
        e->Event->Header.SignalState = 0;
    if (!signaled || wait_next) {
        InsertTailList(&e->Event->Header.WaitListHead, &b->WaitListEntry);
    } else {
        b->BlockState = KI_WAIT_BLOCK_INACTIVE;
        KeInsertQueueDpc(e->Dpc, e->Event, b);
    }
    KiReleaseDispatcherLock(s);
    return signaled;
}

/* TRUE when the wait was still set, and is not any more: its dpc will not be queued by it. */
BOOLEAN NTAPI ExCancelDpcEventWait(PVOID dpc_event)
{
    KI_DPC_EVENT *e = dpc_event;
    PKWAIT_BLOCK b = &e->WaitBlock;
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN active = b->BlockState == KI_WAIT_BLOCK_ACTIVE;
    if (active) {
        RemoveEntryList(&b->WaitListEntry);
        b->BlockState = KI_WAIT_BLOCK_INACTIVE;
    }
    KiReleaseDispatcherLock(s);
    return active;
}

/* the exception raised in the calling thread as its system service returns, the way strict handle checks are. */
NTSTATUS NTAPI KeRaiseUserException(NTSTATUS status)
{
    if (KeGetPreviousMode() == UserMode)
        PsCurrentThread()->PendingException = status;
    return status;
}

ULONG NTAPI KeUpdateThreadTag(PKTHREAD thread, ULONG tag)
{
  if (!thread)
    return 0;
  return __atomic_exchange_n(&thread->ThreadTag, tag, __ATOMIC_ACQ_REL);
}

BOOLEAN SepSinglePrivilegeCheck(ULONG luid, KPROCESSOR_MODE mode);
KAFFINITY NTAPI KeQueryActiveProcessors(void);

typedef struct _KE_GROUP_AFFINITY {
  KAFFINITY Mask;
  USHORT Group;
  USHORT Reserved[3];
} KE_GROUP_AFFINITY, *PKE_GROUP_AFFINITY;

#define KE_MAX_USER_VA 0x7FFFFFFEFFFFull
#define KE_PROFILE_CONTROL 0x0001u
#define KE_PROFILE_ALL_ACCESS 0xF0001u
#define KE_CPU_PART_QUERY 0x0001u
#define KE_CPU_PART_MODIFY 0x0002u
#define KE_CPU_PART_ALL 0x1F0007u
#define SE_LOAD_DRIVER_PRIV 10u
#define SE_SYSTEM_PROFILE_PRIV 11u
#define STATUS_PROFILING_NOT_STARTED_ ((NTSTATUS)0xC00000B7L)
#define STATUS_PROFILING_NOT_STOPPED_ ((NTSTATUS)0xC00000B8L)
#define STATUS_INVALID_LDT_DESCRIPTOR_ ((NTSTATUS)0xC000011AL)
#define MAX_PROFILE_SOURCES 32u

typedef struct _KE_PROFILE {
  PEPROCESS Process;
  PVOID RangeBase;
  SIZE_T RangeSize;
  ULONG BucketShift;
  PULONG Buffer;
  ULONG BufferSize;
  ULONG Source;
  KAFFINITY Affinity;
  USHORT Group;
  BOOLEAN Active;
} KE_PROFILE;

typedef struct _KE_CPU_PARTITION {
  ULONG Id;
  USHORT Group;
  USHORT Reserved;
  KAFFINITY Affinity;
  ULONG Flags;
  ULONG CpuRateLimit;
  ULONG MinRate;
  ULONG MaxRate;
} KE_CPU_PARTITION;

typedef struct _KE_CPU_PARTITION_INFO {
  ULONG Id;
  ULONG Flags;
  ULONG CpuRateLimit;
  ULONG MinRate;
  ULONG MaxRate;
} KE_CPU_PARTITION_INFO;

static EX_PUSH_LOCK g_ke_obj_lock;
static POBJECT_TYPE g_profile_type;
static POBJECT_TYPE g_cpu_part_type;
static volatile LONG g_next_cpu_part_id;
static ULONG g_profile_intervals[MAX_PROFILE_SOURCES];

static NTSTATUS ke_copy_in(KPROCESSOR_MODE mode, void *dst, const void *src,
                           SIZE_T len)
{
  if (mode == UserMode)
    return KiCopyFromUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS ke_copy_out(KPROCESSOR_MODE mode, void *dst, const void *src,
                            SIZE_T len)
{
  if (mode == UserMode)
    return KiCopyToUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static void profile_delete(PVOID object)
{
  KE_PROFILE *prof = (KE_PROFILE *)object;
  if (prof->Process)
    ObDereferenceObject(prof->Process);
}

static POBJECT_TYPE ensure_profile_type(void)
{
  POBJECT_TYPE t = __atomic_load_n(&g_profile_type, __ATOMIC_ACQUIRE);
  if (t)
    return t;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ke_obj_lock);
  t = g_profile_type;
  if (!t) {
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = KE_PROFILE_ALL_ACCESS;
    init.DeleteProcedure = profile_delete;
    ObSetGenericMapping(&init, 0x20001, 0x20001, 0x20001,
                        KE_PROFILE_ALL_ACCESS);
    t = ObCreateObjectType(L"Profile", &init);
    __atomic_store_n(&g_profile_type, t, __ATOMIC_RELEASE);
  }
  ExfReleasePushLockExclusive(&g_ke_obj_lock);
  KeLeaveCriticalRegion();
  return t;
}

static POBJECT_TYPE ensure_cpu_part_type(void)
{
  POBJECT_TYPE t = __atomic_load_n(&g_cpu_part_type, __ATOMIC_ACQUIRE);
  if (t)
    return t;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ke_obj_lock);
  t = g_cpu_part_type;
  if (!t) {
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = KE_CPU_PART_ALL;
    ObSetGenericMapping(&init, 0x20001, 0x20002, 0x20004, 0xF0007);
    t = ObCreateObjectType(L"CpuPartition", &init);
    __atomic_store_n(&g_cpu_part_type, t, __ATOMIC_RELEASE);
  }
  ExfReleasePushLockExclusive(&g_ke_obj_lock);
  KeLeaveCriticalRegion();
  return t;
}

static NTSTATUS create_profile_object(PHANDLE profile_handle, HANDLE process,
                                      PVOID profile_base, SIZE_T profile_size,
                                      ULONG bucket_size, PULONG buffer,
                                      ULONG buffer_size, ULONG profile_source,
                                      KAFFINITY affinity, USHORT group)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!profile_handle || !buffer || !buffer_size || !profile_size)
    return STATUS_INVALID_PARAMETER;
  if (bucket_size < 2u || bucket_size > 31u)
    return STATUS_INVALID_PARAMETER;
  if (profile_source >= MAX_PROFILE_SOURCES)
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR base = (ULONG_PTR)profile_base;
  if (base + profile_size < base)
    return STATUS_INVALID_PARAMETER;

  SIZE_T buckets = ((profile_size - 1) >> bucket_size) + 1;
  if (buckets > ((SIZE_T)-1) / sizeof(ULONG) ||
      buffer_size < buckets * sizeof(ULONG))
    return STATUS_BUFFER_TOO_SMALL;

  PEPROCESS target = nullptr;
  NTSTATUS status = STATUS_SUCCESS;
  if (process) {
    status = PsReferenceProcessHandle(process, PROCESS_QUERY_INFORMATION,
                                      &target);
    if (!NT_SUCCESS(status))
      return status;
    if (base > KE_MAX_USER_VA &&
        !SepSinglePrivilegeCheck(SE_SYSTEM_PROFILE_PRIV, mode)) {
      ObDereferenceObject(target);
      return STATUS_PRIVILEGE_NOT_HELD;
    }
  }
  else if (!SepSinglePrivilegeCheck(SE_SYSTEM_PROFILE_PRIV, mode)) {
    return STATUS_PRIVILEGE_NOT_HELD;
  }

  POBJECT_TYPE type = ensure_profile_type();
  if (!type) {
    if (target)
      ObDereferenceObject(target);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  KE_PROFILE *prof = nullptr;
  status = ObCreateObject(type, nullptr, mode, sizeof(*prof), (PVOID *)&prof);
  if (!NT_SUCCESS(status)) {
    if (target)
      ObDereferenceObject(target);
    return status;
  }

  memset(prof, 0, sizeof(*prof));
  prof->Process = target;
  prof->RangeBase = profile_base;
  prof->RangeSize = profile_size;
  prof->BucketShift = bucket_size;
  prof->Buffer = buffer;
  prof->BufferSize = buffer_size;
  prof->Source = profile_source;
  prof->Affinity = affinity ? affinity : KeQueryActiveProcessors();
  prof->Group = group;
  prof->Active = FALSE;

  HANDLE h = nullptr;
  status = ObInsertObjectNamed(prof, nullptr, KE_PROFILE_ALL_ACCESS, mode, &h);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(profile_handle, h);
  return status;
}

NTSTATUS NTAPI NtCreateProfile(PHANDLE profile_handle, HANDLE process,
                               PVOID profile_base, SIZE_T profile_size,
                               ULONG bucket_size, PULONG buffer,
                               ULONG buffer_size, ULONG profile_source,
                               KAFFINITY affinity)
{
  return create_profile_object(profile_handle, process, profile_base,
                               profile_size, bucket_size, buffer, buffer_size,
                               profile_source, affinity, 0);
}

NTSTATUS NTAPI NtCreateProfileEx(PHANDLE profile_handle, HANDLE process,
                                 PVOID profile_base, SIZE_T profile_size,
                                 ULONG bucket_size, PULONG buffer,
                                 ULONG buffer_size, ULONG profile_source,
                                 USHORT group_affinity_count,
                                 PKE_GROUP_AFFINITY group_affinity)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  KAFFINITY mask = KeQueryActiveProcessors();
  USHORT group = 0;

  if (group_affinity_count > 0) {
    if (!group_affinity)
      return STATUS_INVALID_PARAMETER;
    KE_GROUP_AFFINITY ga = {};
    NTSTATUS status = ke_copy_in(mode, &ga, group_affinity, sizeof(ga));
    if (!NT_SUCCESS(status))
      return status;
    if (ga.Group != 0)
      return STATUS_INVALID_PARAMETER;
    mask = ga.Mask & KeQueryActiveProcessors();
    if (!mask)
      return STATUS_INVALID_PARAMETER;
    group = ga.Group;
  }

  return create_profile_object(profile_handle, process, profile_base,
                               profile_size, bucket_size, buffer, buffer_size,
                               profile_source, mask, group);
}

NTSTATUS NTAPI NtStartProfile(HANDLE profile_handle)
{
  POBJECT_TYPE type = ensure_profile_type();
  if (!type)
    return STATUS_INVALID_HANDLE;

  KE_PROFILE *prof = nullptr;
  NTSTATUS status = ObReferenceHandleFor(profile_handle, KE_PROFILE_CONTROL,
                                         type, KeGetPreviousMode(),
                                         (PVOID *)&prof);
  if (!NT_SUCCESS(status))
    return status;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ke_obj_lock);
  if (prof->Active) {
    status = STATUS_PROFILING_NOT_STOPPED_;
  }
  else {
    prof->Active = TRUE;
    status = STATUS_SUCCESS;
  }
  ExfReleasePushLockExclusive(&g_ke_obj_lock);
  KeLeaveCriticalRegion();

  ObDereferenceObject(prof);
  return status;
}

NTSTATUS NTAPI NtStopProfile(HANDLE profile_handle)
{
  POBJECT_TYPE type = ensure_profile_type();
  if (!type)
    return STATUS_INVALID_HANDLE;

  KE_PROFILE *prof = nullptr;
  NTSTATUS status = ObReferenceHandleFor(profile_handle, KE_PROFILE_CONTROL,
                                         type, KeGetPreviousMode(),
                                         (PVOID *)&prof);
  if (!NT_SUCCESS(status))
    return status;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ke_obj_lock);
  if (!prof->Active) {
    status = STATUS_PROFILING_NOT_STARTED_;
  }
  else {
    prof->Active = FALSE;
    status = STATUS_SUCCESS;
  }
  ExfReleasePushLockExclusive(&g_ke_obj_lock);
  KeLeaveCriticalRegion();

  ObDereferenceObject(prof);
  return status;
}

NTSTATUS NTAPI NtQueryIntervalProfile(ULONG profile_source, PULONG interval)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!interval)
    return STATUS_INVALID_PARAMETER;
  if (profile_source >= MAX_PROFILE_SOURCES)
    return STATUS_INVALID_PARAMETER;

  ULONG val = __atomic_load_n(&g_profile_intervals[profile_source],
                              __ATOMIC_ACQUIRE);
  if (!val)
    val = 10000u;
  return ke_copy_out(mode, interval, &val, sizeof(val));
}

NTSTATUS NTAPI NtSetIntervalProfile(ULONG interval, ULONG source)
{
  if (source >= MAX_PROFILE_SOURCES)
    return STATUS_INVALID_PARAMETER;

  ULONG clamped = interval < 1221u ? 1221u : interval;
  __atomic_store_n(&g_profile_intervals[source], clamped, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtCreateCpuPartition(PHANDLE partition_handle,
                                    ACCESS_MASK desired_access,
                                    POBJECT_ATTRIBUTES object_attributes,
                                    PVOID reserved1, ULONG reserved2)
{
  (void)reserved1;
  (void)reserved2;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!partition_handle)
    return STATUS_INVALID_PARAMETER;

  POBJECT_TYPE type = ensure_cpu_part_type();
  if (!type)
    return STATUS_INSUFFICIENT_RESOURCES;

  OBJECT_ATTRIBUTES oa = {};
  UNICODE_STRING name = {};
  NTSTATUS status = STATUS_SUCCESS;
  if (object_attributes) {
    status = ObCaptureObjectAttributes(object_attributes, &oa, &name);
    if (!NT_SUCCESS(status))
      return status;
  }

  KE_CPU_PARTITION *part = nullptr;
  status = ObCreateObject(type, object_attributes ? &oa : nullptr, mode,
                          sizeof(*part), (PVOID *)&part);
  if (!NT_SUCCESS(status)) {
    KiFreeCapturedString(&name);
    return status;
  }

  memset(part, 0, sizeof(*part));
  part->Id = (ULONG)__atomic_add_fetch(&g_next_cpu_part_id, 1,
                                       __ATOMIC_RELAXED);
  part->Group = 0;
  part->Affinity = KeQueryActiveProcessors();
  part->MaxRate = 10000u;

  HANDLE h = nullptr;
  ACCESS_MASK granted = desired_access ? desired_access : KE_CPU_PART_ALL;
  status = ObInsertObjectNamed(part, object_attributes ? &oa : nullptr,
                               granted, mode, &h);
  KiFreeCapturedString(&name);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(partition_handle, h);
  return status;
}

NTSTATUS NTAPI NtOpenCpuPartition(PHANDLE partition_handle,
                                  ACCESS_MASK desired_access,
                                  POBJECT_ATTRIBUTES object_attributes)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!partition_handle || !object_attributes)
    return STATUS_INVALID_PARAMETER;

  POBJECT_TYPE type = ensure_cpu_part_type();
  if (!type)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  OBJECT_ATTRIBUTES oa = {};
  UNICODE_STRING name = {};
  NTSTATUS status = ObCaptureObjectAttributes(object_attributes, &oa, &name);
  if (!NT_SUCCESS(status))
    return status;

  HANDLE h = nullptr;
  status = ObOpenObjectByName(&oa, type, mode, nullptr, desired_access,
                              nullptr, &h);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(partition_handle, h);
  KiFreeCapturedString(&name);
  return status;
}

NTSTATUS NTAPI NtQueryInformationCpuPartition(HANDLE partition_handle,
                                              ULONG information_class,
                                              PVOID partition_information,
                                              ULONG length,
                                              PULONG return_length)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (information_class >= 8u)
    return STATUS_INVALID_INFO_CLASS;

  POBJECT_TYPE type = ensure_cpu_part_type();
  if (!type)
    return STATUS_INVALID_HANDLE;

  KE_CPU_PARTITION *part = nullptr;
  NTSTATUS status = ObReferenceHandleFor(partition_handle, KE_CPU_PART_QUERY,
                                         type, mode, (PVOID *)&part);
  if (!NT_SUCCESS(status))
    return status;

  union {
    KE_GROUP_AFFINITY affinity;
    KE_CPU_PARTITION_INFO basic;
    KAFFINITY mask;
    ULONG value;
  } out = {};
  ULONG required = 0;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_ke_obj_lock);
  switch (information_class) {
    case 0:
      out.affinity.Mask = part->Affinity;
      out.affinity.Group = part->Group;
      required = sizeof(out.affinity);
      break;
    case 1:
      out.basic.Id = part->Id;
      out.basic.Flags = part->Flags;
      out.basic.CpuRateLimit = part->CpuRateLimit;
      out.basic.MinRate = part->MinRate;
      out.basic.MaxRate = part->MaxRate;
      required = sizeof(out.basic);
      break;
    case 2:
      out.mask = part->Affinity;
      required = sizeof(out.mask);
      break;
    default:
      out.value = 0;
      required = sizeof(out.value);
      break;
  }
  ExfReleasePushLockShared(&g_ke_obj_lock);
  KeLeaveCriticalRegion();
  ObDereferenceObject(part);

  if (!partition_information || length < required) {
    if (return_length)
      ke_copy_out(mode, return_length, &required, sizeof(required));
    return STATUS_INFO_LENGTH_MISMATCH;
  }

  status = ke_copy_out(mode, partition_information, &out, required);
  if (NT_SUCCESS(status) && return_length)
    status = ke_copy_out(mode, return_length, &required, sizeof(required));
  return status;
}

NTSTATUS NTAPI NtSetInformationCpuPartition(HANDLE partition_handle,
                                            ULONG information_class,
                                            PVOID partition_information,
                                            ULONG length, PVOID reserved1,
                                            ULONG reserved2,
                                            PULONG return_length)
{
  (void)reserved1;
  (void)reserved2;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (information_class >= 8u)
    return STATUS_INVALID_INFO_CLASS;
  if (!partition_information || !length)
    return STATUS_INVALID_PARAMETER;

  POBJECT_TYPE type = ensure_cpu_part_type();
  if (!type)
    return STATUS_INVALID_HANDLE;

  KE_CPU_PARTITION *part = nullptr;
  NTSTATUS status = ObReferenceHandleFor(partition_handle, KE_CPU_PART_MODIFY,
                                         type, mode, (PVOID *)&part);
  if (!NT_SUCCESS(status))
    return status;

  ULONG consumed = 0;
  KAFFINITY active = KeQueryActiveProcessors();

  switch (information_class) {
    case 0: {
      KE_GROUP_AFFINITY ga = {};
      if (length < sizeof(ga)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = ke_copy_in(mode, &ga, partition_information, sizeof(ga));
      if (!NT_SUCCESS(status))
        break;
      if (ga.Group != 0 || !(ga.Mask & active)) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }
      KeEnterCriticalRegion();
      ExfAcquirePushLockExclusive(&g_ke_obj_lock);
      part->Group = ga.Group;
      part->Affinity = ga.Mask & active;
      ExfReleasePushLockExclusive(&g_ke_obj_lock);
      KeLeaveCriticalRegion();
      consumed = sizeof(ga);
      break;
    }
    case 1: {
      KE_CPU_PARTITION_INFO info = {};
      if (length < sizeof(info)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = ke_copy_in(mode, &info, partition_information, sizeof(info));
      if (!NT_SUCCESS(status))
        break;
      KeEnterCriticalRegion();
      ExfAcquirePushLockExclusive(&g_ke_obj_lock);
      part->Flags = info.Flags;
      part->CpuRateLimit = info.CpuRateLimit;
      part->MinRate = info.MinRate;
      part->MaxRate = info.MaxRate;
      ExfReleasePushLockExclusive(&g_ke_obj_lock);
      KeLeaveCriticalRegion();
      consumed = sizeof(info);
      break;
    }
    case 2: {
      KAFFINITY mask = 0;
      if (length < sizeof(mask)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = ke_copy_in(mode, &mask, partition_information, sizeof(mask));
      if (!NT_SUCCESS(status))
        break;
      if (!(mask & active)) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }
      KeEnterCriticalRegion();
      ExfAcquirePushLockExclusive(&g_ke_obj_lock);
      part->Affinity = mask & active;
      ExfReleasePushLockExclusive(&g_ke_obj_lock);
      KeLeaveCriticalRegion();
      consumed = sizeof(mask);
      break;
    }
    default:
      consumed = length;
      status = STATUS_SUCCESS;
      break;
  }

  ObDereferenceObject(part);
  if (NT_SUCCESS(status) && return_length)
    status = ke_copy_out(mode, return_length, &consumed, sizeof(consumed));
  return status;
}

NTSTATUS NTAPI NtReplacePartitionUnit(PUNICODE_STRING target_instance_path,
                                      PUNICODE_STRING spare_instance_path,
                                      ULONG flags)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!SepSinglePrivilegeCheck(SE_LOAD_DRIVER_PRIV, mode))
    return STATUS_PRIVILEGE_NOT_HELD;
  if (flags != 0)
    return STATUS_INVALID_PARAMETER_3;
  if (!target_instance_path || !spare_instance_path)
    return STATUS_INVALID_PARAMETER;

  UNICODE_STRING target = {};
  UNICODE_STRING spare = {};
  NTSTATUS status = mode == UserMode
                      ? KiCaptureUnicodeString(&target, target_instance_path)
                      : KiCaptureUnicodeStringValue(&target,
                                                    *target_instance_path);
  if (!NT_SUCCESS(status))
    return status;

  status = mode == UserMode
             ? KiCaptureUnicodeString(&spare, spare_instance_path)
             : KiCaptureUnicodeStringValue(&spare, *spare_instance_path);
  if (!NT_SUCCESS(status)) {
    KiFreeCapturedString(&target);
    return status;
  }

  BOOLEAN valid = target.Length > 0 && spare.Length > 0;
  KiFreeCapturedString(&spare);
  KiFreeCapturedString(&target);
  return valid ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_INVALID_PARAMETER;
}

typedef struct _KE_LDT_SLOT {
  LIST_ENTRY Links;
  PEPROCESS Process;
  ULONG Selector;
  ULONG Low;
  ULONG High;
} KE_LDT_SLOT;

static EX_PUSH_LOCK g_ldt_lock;
static LIST_ENTRY g_ldt_slots = {&g_ldt_slots, &g_ldt_slots};

static NTSTATUS validate_ldt_entry(ULONG selector, ULONG low, ULONG high)
{
  if (selector == 0)
    return STATUS_SUCCESS;
  if ((selector & 7u) != 7u || selector >= 0x10000u)
    return STATUS_INVALID_LDT_DESCRIPTOR_;
  if ((low != 0 || high != 0) && (high & 0x8000u)) {
    if (!(high & 0x1000u) || ((high >> 13) & 3u) != 3u)
      return STATUS_INVALID_LDT_DESCRIPTOR_;
  }
  return STATUS_SUCCESS;
}

static NTSTATUS store_ldt_entry(PEPROCESS process, ULONG selector, ULONG low,
                                ULONG high)
{
  if (selector == 0)
    return STATUS_SUCCESS;

  for (PLIST_ENTRY e = g_ldt_slots.Flink; e != &g_ldt_slots; e = e->Flink) {
    KE_LDT_SLOT *s = CONTAINING_RECORD(e, KE_LDT_SLOT, Links);
    if (s->Process == process && s->Selector == selector) {
      s->Low = low;
      s->High = high;
      return STATUS_SUCCESS;
    }
  }

  KE_LDT_SLOT *slot = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*slot),
                                      KI_TAG('K', 'e', 'L', 'd'));
  if (!slot)
    return STATUS_INSUFFICIENT_RESOURCES;
  slot->Process = process;
  slot->Selector = selector;
  slot->Low = low;
  slot->High = high;
  InsertTailList(&g_ldt_slots, &slot->Links);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetLdtEntries(ULONG selector0, ULONG entry0_low,
                               ULONG entry0_high, ULONG selector1,
                               ULONG entry1_low, ULONG entry1_high)
{
  NTSTATUS status = validate_ldt_entry(selector0, entry0_low, entry0_high);
  if (!NT_SUCCESS(status))
    return status;
  status = validate_ldt_entry(selector1, entry1_low, entry1_high);
  if (!NT_SUCCESS(status))
    return status;

  PEPROCESS process = PsCurrentProcess();
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ldt_lock);
  status = store_ldt_entry(process, selector0, entry0_low, entry0_high);
  if (NT_SUCCESS(status))
    status = store_ldt_entry(process, selector1, entry1_low, entry1_high);
  ExfReleasePushLockExclusive(&g_ldt_lock);
  KeLeaveCriticalRegion();
  return status;
}

typedef struct _VDM_QUERY_PROCESS_DATA {
  HANDLE ProcessHandle;
  BOOLEAN IsVdmProcess;
} VDM_QUERY_PROCESS_DATA;

NTSTATUS NTAPI NtVdmControl(ULONG service, PVOID service_data)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (service > 15u)
    return STATUS_INVALID_PARAMETER;

  if (service == 4u) {
    if (!service_data)
      return STATUS_INVALID_PARAMETER;
    ULONG features = 0;
    return ke_copy_out(mode, service_data, &features, sizeof(features));
  }

  if (service == 14u) {
    if (!service_data)
      return STATUS_INVALID_PARAMETER;
    VDM_QUERY_PROCESS_DATA data = {};
    NTSTATUS status = ke_copy_in(mode, &data, service_data, sizeof(data));
    if (!NT_SUCCESS(status))
      return status;
    PEPROCESS proc = nullptr;
    status = PsReferenceProcessHandle(data.ProcessHandle,
                                      PROCESS_QUERY_INFORMATION, &proc);
    if (!NT_SUCCESS(status))
      return status;
    ObDereferenceObject(proc);
    data.IsVdmProcess = FALSE;
    return ke_copy_out(mode, service_data, &data, sizeof(data));
  }

  return STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NtUmsThreadYield(PVOID scheduler_param)
{
  (void)scheduler_param;
  LARGE_INTEGER zero = {};
  NTSTATUS status = KeDelayExecutionThread(KeGetPreviousMode(), FALSE, &zero);
  return status == STATUS_NO_YIELD_PERFORMED ? STATUS_SUCCESS : status;
}

KI_ALMOSTRO PVOID KeLoaderBlock;
ULONG KeClockOwnerProcessor;
ULONG KeDmaIoCoherency;
KIRQL KeProfileIrql = 15;
BOOLEAN KeNxForced;
BOOLEAN KeLastBranchInUse;
KI_ALMOSTRO BOOLEAN KeDynamicPartitioningSupported;
KI_ALMOSTRO ULONG KeLastBranchMSR;
BOOLEAN KeSecondaryInterruptsReady;
static volatile LONG g_rcu_readers;
static volatile LONG64 g_ke_sync_qpc_count;
static ULONG g_ke_hw_counter_count;

typedef struct _KE_SRCU_DOMAIN {
  EX_PUSH_LOCK Lock;
  volatile LONG Readers;
} KE_SRCU_DOMAIN;

typedef struct _KE_BOUND_CALLBACK {
  struct _KE_BOUND_CALLBACK *Next;
  PVOID Routine;
} KE_BOUND_CALLBACK;

static KSPIN_LOCK g_bound_cb_lock;
static KE_BOUND_CALLBACK *g_bound_cbs;

void NTAPI KeRcuReadLock(void)
{
  KeEnterCriticalRegion();
  __atomic_add_fetch(&g_rcu_readers, 1, __ATOMIC_ACQUIRE);
}

void NTAPI KeRcuReadUnlock(void)
{
  __atomic_sub_fetch(&g_rcu_readers, 1, __ATOMIC_RELEASE);
  KeLeaveCriticalRegion();
}

void NTAPI KeRcuSynchronize(void)
{
  while (__atomic_load_n(&g_rcu_readers, __ATOMIC_ACQUIRE) > 0) {
    LARGE_INTEGER pause = {.QuadPart = -1000};
    KeDelayExecutionThread(KernelMode, FALSE, &pause);
  }
}

PVOID NTAPI KeSrcuAllocate(ULONG tag)
{
  KE_SRCU_DOMAIN *d = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d),
                                      tag ? tag : KI_TAG('K', 'e', 'S', 'r'));
  if (!d)
    return nullptr;
  ExInitializePushLock(&d->Lock);
  d->Readers = 0;
  return d;
}

void NTAPI KeSrcuSynchronize(PVOID domain);

void NTAPI KeSrcuFree(PVOID domain)
{
  if (!domain)
    return;
  KeSrcuSynchronize(domain);
  ExFreePool(domain);
}

ULONG_PTR NTAPI KeSrcuReadLock(PVOID domain)
{
  if (!domain)
    return 0;
  KE_SRCU_DOMAIN *d = (KE_SRCU_DOMAIN *)domain;
  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&d->Lock);
  __atomic_add_fetch(&d->Readers, 1, __ATOMIC_RELAXED);
  return 1;
}

void NTAPI KeSrcuReadUnlock(PVOID domain, ULONG_PTR token)
{
  (void)token;
  if (!domain)
    return;
  KE_SRCU_DOMAIN *d = (KE_SRCU_DOMAIN *)domain;
  __atomic_sub_fetch(&d->Readers, 1, __ATOMIC_RELAXED);
  ExfReleasePushLockShared(&d->Lock);
  KeLeaveCriticalRegion();
}

void NTAPI KeSrcuSynchronize(PVOID domain)
{
  if (!domain)
    return;
  KE_SRCU_DOMAIN *d = (KE_SRCU_DOMAIN *)domain;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&d->Lock);
  ExfReleasePushLockExclusive(&d->Lock);
  KeLeaveCriticalRegion();
}

void NTAPI KeFlushCurrentTbImmediately(void)
{
#ifdef __x86_64__
  ULONG64 cr3;
  __asm__ volatile("mov %%cr3, %0\n\tmov %0, %%cr3" : "=&r"(cr3) :: "memory");
#else
  KiMemoryBarrierFull();
#endif
}

void NTAPI KeFlushEntireTb(BOOLEAN invalid, BOOLEAN all_processors)
{
  (void)invalid;
  (void)all_processors;
  KeFlushCurrentTbImmediately();
}

ULONG64 NTAPI KeGetXSaveFeatureFlags(void)
{
  if (!SharedUserData)
    return 3ull;
  return SharedUserData->XState.EnabledFeatures;
}

void NTAPI KeForceEnableNx(void)
{
  __atomic_store_n(&KeNxForced, TRUE, __ATOMIC_RELEASE);
}

void NTAPI KeSetDmaIoCoherency(ULONG attributes)
{
  __atomic_store_n(&KeDmaIoCoherency, attributes, __ATOMIC_RELEASE);
}

void NTAPI KeSetProfileIrql(KIRQL irql)
{
  __atomic_store_n(&KeProfileIrql, irql, __ATOMIC_RELEASE);
}

BOOLEAN KeProcessorFreezeSupported = TRUE;

void NTAPI KeNotifyProcessorFreezeSupported(BOOLEAN supported)
{
  __atomic_store_n(&KeProcessorFreezeSupported, supported != FALSE,
                   __ATOMIC_RELEASE);
}

void NTAPI KeStallWhileFrozen(void)
{
  KiMemoryBarrierFull();
  KiPause();
}

void NTAPI KeWriteProtectPAT(void)
{
  KiMemoryBarrierFull();
}

void NTAPI KeSetEventBoostPriority(PRKEVENT event, PKTHREAD *thread_out)
{
  if (!event)
    return;
  if (thread_out)
    *thread_out = nullptr;
  KeSetEvent(event, 1, FALSE);
}

ULONG NTAPI KeQueryHeteroCpuPolicyThread(PKTHREAD thread, BOOLEAN dynamic)
{
  (void)dynamic;
  if (!thread)
    return 0;
  return __atomic_load_n(&thread->ThreadTag, __ATOMIC_RELAXED) & 0xFFu;
}

ULONG NTAPI KeSetHeteroCpuPolicyThread(PKTHREAD thread, ULONG policy,
                                       BOOLEAN dynamic)
{
  (void)dynamic;
  if (!thread)
    return 0;
  ULONG old = __atomic_load_n(&thread->ThreadTag, __ATOMIC_RELAXED);
  ULONG next = (old & ~0xFFu) | (policy & 0xFFu);
  __atomic_store_n(&thread->ThreadTag, next, __ATOMIC_RELEASE);
  return old & 0xFFu;
}

PVOID NTAPI KeRegisterBoundCallback(PVOID callback)
{
  if (!callback)
    return nullptr;
  KE_BOUND_CALLBACK *cb = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*cb),
                                          KI_TAG('K', 'e', 'B', 'c'));
  if (!cb)
    return nullptr;
  cb->Routine = callback;
  KIRQL irql;
  KeAcquireSpinLock(&g_bound_cb_lock, &irql);
  cb->Next = g_bound_cbs;
  g_bound_cbs = cb;
  KeReleaseSpinLock(&g_bound_cb_lock, irql);
  return cb;
}

NTSTATUS NTAPI KeDeregisterBoundCallback(PVOID handle)
{
  if (!handle)
    return STATUS_INVALID_PARAMETER;
  KE_BOUND_CALLBACK *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_bound_cb_lock, &irql);
  for (KE_BOUND_CALLBACK **pp = &g_bound_cbs; *pp; pp = &(*pp)->Next) {
    if (*pp == handle) {
      found = *pp;
      *pp = found->Next;
      break;
    }
  }
  KeReleaseSpinLock(&g_bound_cb_lock, irql);
  if (!found)
    return STATUS_UNSUCCESSFUL;
  ExFreePool(found);
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI KeRemoveSystemServiceTable(ULONG index)
{
  return index == 1u;
}

NTSTATUS NTAPI KeQueryHardwareCounterConfiguration(PVOID config, ULONG max_cnt,
                                                   PULONG valid_cnt)
{
  (void)config;
  (void)max_cnt;
  if (!valid_cnt)
    return STATUS_INVALID_PARAMETER;
  *valid_cnt = __atomic_load_n(&g_ke_hw_counter_count, __ATOMIC_ACQUIRE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KeSetHardwareCounterConfiguration(PVOID config, ULONG count)
{
  if (count && !config)
    return STATUS_INVALID_PARAMETER;
  __atomic_store_n(&g_ke_hw_counter_count, count, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KeAllocateProcessorProfileStructures(ULONG processor)
{
  if (processor >= (ULONG)KeNumberProcessors)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

void NTAPI KeInitializeInterrupt(PVOID interrupt, PVOID service_routine,
                                 PVOID service_context, PKSPIN_LOCK spin_lock,
                                 ULONG vector, KIRQL irql, KIRQL sync_irql,
                                 ULONG mode, BOOLEAN share_vector,
                                 CCHAR processor_number,
                                 BOOLEAN floating_save)
{
  (void)service_routine;
  (void)service_context;
  (void)spin_lock;
  (void)vector;
  (void)irql;
  (void)sync_irql;
  (void)mode;
  (void)share_vector;
  (void)processor_number;
  (void)floating_save;
  if (!interrupt)
    return;
  memset(interrupt, 0, 112);
}

ULONG NTAPI KeGetClockOwner(void)
{
  return __atomic_load_n(&KeClockOwnerProcessor, __ATOMIC_RELAXED);
}

ULONG NTAPI KeGetClockTimerResolution(PULONG min_res, PULONG max_res,
                                      PULONG cur_res)
{
  ULONG cur = KeQueryTimeIncrement();
  if (min_res)
    *min_res = 5000u;
  if (max_res)
    *max_res = 156250u;
  if (cur_res)
    *cur_res = cur;
  return cur;
}

ULONG NTAPI KeGetNextClockTickDuration(ULONG processor, PBOOLEAN always_on)
{
  (void)processor;
  if (always_on)
    *always_on = FALSE;
  return KeQueryTimeIncrement();
}

void NTAPI KeSynchronizeTimeToQpc(ULONG64 qpc_time)
{
  (void)qpc_time;
  __atomic_add_fetch(&g_ke_sync_qpc_count, 1, __ATOMIC_RELAXED);
}

void NTAPI KeEnterKernelDebugger(void)
{
  KeBugCheckEx(0xE2, 0, 0, 0, 0);
}

void NTAPI KeSaveStateForHibernate(PVOID processor_state)
{
  if (!processor_state)
    return;
  memset(processor_state, 0, 64);
}

typedef struct _CONFIG_COMPONENT_DATA {
  struct _CONFIG_COMPONENT_DATA *Parent;
  struct _CONFIG_COMPONENT_DATA *Child;
  struct _CONFIG_COMPONENT_DATA *Sibling;
  ULONG Class;
  ULONG Type;
  ULONG Flags;
  ULONG Version;
  ULONG Key;
} CONFIG_COMPONENT_DATA;

PVOID NTAPI KeFindConfigurationNextEntry(PVOID child, ULONG class_type,
                                         ULONG type, PULONG key, PVOID *resume)
{
  CONFIG_COMPONENT_DATA *cur =
      (resume && *resume) ? ((CONFIG_COMPONENT_DATA *)*resume)->Sibling
                          : (CONFIG_COMPONENT_DATA *)child;
  while (cur) {
    if (cur->Class == class_type && cur->Type == type &&
        (!key || cur->Key == *key)) {
      if (resume)
        *resume = cur;
      return cur;
    }
    cur = cur->Sibling;
  }
  if (resume)
    *resume = nullptr;
  return nullptr;
}

PVOID NTAPI KeFindConfigurationEntry(PVOID child, ULONG class_type, ULONG type,
                                     PULONG key)
{
  PVOID resume = nullptr;
  return KeFindConfigurationNextEntry(child, class_type, type, key, &resume);
}

NTSTATUS NTAPI KeHwPolicyLocateResource(PVOID policy, ULONG id, PVOID *data,
                                        PULONG size)
{
  (void)id;
  if (!policy || !data || !size)
    return STATUS_INVALID_PARAMETER;
  *data = nullptr;
  *size = 0;
  return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS NTAPI KeSetLastBranchRecordInUse(BOOLEAN in_use)
{
  __atomic_store_n(&KeLastBranchInUse, in_use != FALSE, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

void NTAPI KeLoadMTRR(PVOID mtrr_table)
{
  if (!mtrr_table)
    return;
  KiMemoryBarrierFull();
}

void NTAPI KeProfileInterruptWithSource(PVOID trap_frame, ULONG source)
{
  (void)trap_frame;
  if (source >= MAX_PROFILE_SOURCES)
    return;
  __atomic_add_fetch(&g_ke_sync_qpc_count, 1, __ATOMIC_RELAXED);
}

void NTAPI KeClockInterruptNotify(PVOID trap_frame, KIRQL old_irql,
                                  ULONG64 time_inc)
{
  (void)trap_frame;
  (void)old_irql;
  if (time_inc)
    __atomic_add_fetch(&g_ke_sync_qpc_count, 1, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI KeConnectInterruptForHal(PVOID interrupt)
{
  if (!interrupt)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI KeDispatchSecondaryInterrupt(ULONG gsiv, ULONG context)
{
  (void)context;
  if (!__atomic_load_n(&KeSecondaryInterruptsReady, __ATOMIC_ACQUIRE))
    return FALSE;
  return gsiv != 0;
}

NTSTATUS NTAPI KeInitializeSecondaryInterruptServices(void)
{
  __atomic_store_n(&KeSecondaryInterruptsReady, TRUE, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}
