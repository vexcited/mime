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
    KiAttachProcess(process);
}

void NTAPI KeDetachProcess(void)
{
    PKTHREAD thread = KiCurrentThread();
    if (thread->ApcStateProcess != thread->Process)
        KiAttachProcess(thread->Process);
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

/* the retpoline state of the processor: no flag, nothing is retpolined here. */
ULONG NTAPI KeReenterRetpolinedCode(void)
{
    return 0;
}

BOOLEAN NTAPI KeRemoveQueueApc(PKAPC apc)
{
    PKTHREAD thread = apc->Thread;
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN inserted = apc->Inserted;
    if (inserted) {
        apc->Inserted = FALSE;
        RemoveEntryList(&apc->ApcListEntry);
        if (apc->ApcMode == KernelMode) {
            if (IsListEmpty(&thread->ApcListHead[KernelMode]))
                thread->KernelApcPending = FALSE;
        }
        else if (IsListEmpty(&thread->ApcListHead[UserMode])) {
            thread->UserApcPending = 0;
        }
        else if (apc->KernelRoutine == KeSpecialUserApcKernelRoutine) {
            BOOLEAN more_special = FALSE;
            PLIST_ENTRY head = &thread->ApcListHead[UserMode];
            for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
                if (CONTAINING_RECORD(e, KAPC, ApcListEntry)->KernelRoutine ==
                    KeSpecialUserApcKernelRoutine) {
                    more_special = TRUE;
                    break;
                }
            }
            if (!more_special)
                thread->UserApcPending &= (UCHAR)~KI_USER_APC_SPECIAL;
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

/* the tag of a thread tells the scheduler which cores suit it; mime's processors are all alike. */
ULONG NTAPI KeUpdateThreadTag(PKTHREAD thread, ULONG tag)
{
    return 0;
}
