/*
 * thread scheduler: ready queues, dispatching and dpcs.
 */
#include "../ntos.h"

#define KI_DEFAULT_QUANTUM_HNS 300000 /* 30 ms, desktop style quanta. */

LIST_ENTRY KiReadyListHead[MAXIMUM_PRIORITY];
ULONG KiReadySummary;
PKPRCB KiProcessorBlock[MAXIMUM_PROCESSORS];
KI_ALMOSTRO ULONG KeNumberProcessors = 1;
volatile ULONG KiKernelLock[32] __attribute__((aligned(64))) = {[KI_LOCK_OWNER] = ~0u};
ULONG64 KiKernelLockPhys;
UCHAR KiUseMwaitx;

#ifdef __x86_64__
/* a cache line to itself: the waiters read it while they spin. */
volatile ULONG KiDispatcherLock __attribute__((aligned(64)));

void KiDispatcherLockContended(void)
{
    PKPCR pcr = KeGetPcr();
    do {
        while (__atomic_load_n(&KiDispatcherLock, __ATOMIC_RELAXED)) {
            /* a processor that changed translations may be waiting for this one to take the change in. */
            if (pcr->FlushPending)
                KiSettleTlbFlush();
#ifdef __x86_64__
            if (pcr->GenericPending)
                KiGenericJoin();
#endif
            KiPause();
        }
    } while (__atomic_exchange_n(&KiDispatcherLock, 1, __ATOMIC_ACQUIRE));
}

/* the lock is let go and interrupts are still off. */
void KiDispatcherUnlockWork(PKPRCB prcb)
{
    UCHAR work = prcb->UnlockWork;
    prcb->UnlockWork = 0;
    if ((work & KI_UNLOCK_TIMER) && prcb->TimerArmed)
        HalArmTimer(prcb->TimerArmed);
    /* with the kernel lock held, they go once that is let go. */
    if ((work & KI_UNLOCK_IPI) && KiKernelLock[KI_LOCK_OWNER] != prcb->Number) {
        ULONG64 mask = __atomic_exchange_n(&prcb->DeferredIpis, 0, __ATOMIC_RELAXED);
        if (mask)
            HalSendIpiMask(mask);
    }
}
#endif

ULONG64 HalHypercallUnlocked(ULONG64 nr, ULONG64 a1, ULONG64 a2, ULONG64 a3, ULONG64 a4, ULONG64 a5, ULONG64 a6,
                             PULONG64 value)
{
    /* interrupts stay off: an interrupt taken meanwhile would run without the lock. */
    ULONG64 state = KiDisableInterrupts();
    /* the kernel lock is never taken with the dispatcher lock held, so a holder of both keeps both. */
    BOOLEAN held = KiCurrentIrql() < DISPATCH_LEVEL && KiKernelLock[KI_LOCK_OWNER] == KeGetCurrentPrcb()->Number &&
                   !KiDispatcherLockHeld();
    if (!held) {
        KiRestoreInterrupts(state);
        return HalHypercall(nr, a1, a2, a3, a4, a5, a6, value);
    }
    KiReleaseKernelLock();
    ULONG64 status = HalHypercall(nr, a1, a2, a3, a4, a5, a6, value);
    KiAcquireKernelLock();
    KiRestoreInterrupts(state);
    return status;
}

/*
 * a copy between kernel memory that may wait for the host, as one out of a file window does while the host reads the
 * file: made like the hypercall above, in pieces so that interrupts are not off for the whole of it.
 */
void KiCopyUnlocked(void *to, const void *from, SIZE_T length)
{
    while (length) {
        SIZE_T n = length < 0x10000 ? length : 0x10000;
        ULONG64 state = KiDisableInterrupts();
        BOOLEAN held = KiCurrentIrql() < DISPATCH_LEVEL && KiKernelLock[KI_LOCK_OWNER] == KeGetCurrentPrcb()->Number &&
                       !KiDispatcherLockHeld();
        if (held)
            KiReleaseKernelLock();
        memcpy(to, from, n);
        if (held)
            KiAcquireKernelLock();
        KiRestoreInterrupts(state);
        to = (PUCHAR)to + n;
        from = (const UCHAR *)from + n;
        length -= n;
    }
}

/* the same for a clear, of pages that may be the host's to back on first touch. */
void KiZeroUnlocked(void *to, SIZE_T length)
{
    while (length) {
        SIZE_T n = length < 0x10000 ? length : 0x10000;
        ULONG64 state = KiDisableInterrupts();
        BOOLEAN held = KiCurrentIrql() < DISPATCH_LEVEL && KiKernelLock[KI_LOCK_OWNER] == KeGetCurrentPrcb()->Number &&
                       !KiDispatcherLockHeld();
        if (held)
            KiReleaseKernelLock();
        memset(to, 0, n);
        if (held)
            KiAcquireKernelLock();
        KiRestoreInterrupts(state);
        to = (PUCHAR)to + n;
        length -= n;
    }
}

void MiWaitFaultGate(PMMADDRESS_SPACE as)
{
  ULONG64 state = KiDisableInterrupts();
  ULONG self = KeGetCurrentPrcb()->Number;
  BOOLEAN held = KiCurrentIrql() < DISPATCH_LEVEL &&
                 KiKernelLock[KI_LOCK_OWNER] == self &&
                 !KiDispatcherLockHeld();
  if (held)
    KiReleaseKernelLock();
  ULONG count = KeNumberProcessors;
  for (ULONG i = 0; i < count; i++) {
    if (i == self)
      continue;
    while (__atomic_load_n(&MiFaultGateSlots[i].As, __ATOMIC_ACQUIRE) == as) {
#ifdef __x86_64__
      if (__atomic_load_n(&KeGetPcr()->FlushPending, __ATOMIC_ACQUIRE))
        KiSettleTlbFlush();
      /* a reader joins with the gate held when it comes back from the host. */
      if (__atomic_load_n(&KeGetPcr()->GenericPending, __ATOMIC_ACQUIRE))
        KiGenericJoin();
#endif
      KiPause();
    }
  }
  if (held)
    KiAcquireKernelLock();
  KiRestoreInterrupts(state);
}

void KiInitializeScheduler(void)
{
    PKPRCB prcb = KeGetCurrentPrcb();
    for (int i = 0; i < MAXIMUM_PRIORITY; i++)
        InitializeListHead(&KiReadyListHead[i]);
    KiReadySummary = 0;
    prcb->DpcHead.Next = nullptr;
    prcb->DpcTail = nullptr;
    KiProcessorBlock[0] = prcb;
}

ULONG64 KiAllProcessors(void)
{
    return KeNumberProcessors >= 64 ? ~0ull : (1ull << (KeNumberProcessors ? KeNumberProcessors : 1)) - 1;
}

/* all processors when the process was never limited. */
ULONG64 KiProcessAffinity(PKPROCESS process)
{
    return process->Affinity ? process->Affinity : KiAllProcessors();
}

void KiInitializeThread(PKTHREAD thread, PKPROCESS process, PVOID stack_top, PVOID stack_limit,
                        PKSTART_ROUTINE routine, PVOID context)
{
    thread->Header.Type = ThreadObject;
    thread->Header.Size = (UCHAR)(sizeof(KTHREAD) / 8);
    thread->Header.SignalState = 0;
    InitializeListHead(&thread->Header.WaitListHead);
    thread->InitialStack = stack_top;
    thread->StackBase = stack_top;
    thread->StackLimit = stack_limit;
    thread->Process = process;
    thread->ApcStateProcess = process;
    InitializeListHead(&thread->MutantListHead);
    InitializeListHead(&thread->ApcListHead[KernelMode]);
    InitializeListHead(&thread->ApcListHead[UserMode]);
    InitializeListHead(&thread->SavedApcListHead[KernelMode]);
    InitializeListHead(&thread->SavedApcListHead[UserMode]);
    KeInitializeTimer(&thread->Timer);
    KeInitializeSemaphore(&thread->SuspendSemaphore, 0, 2);
    KeInitializeEvent(&thread->SuspendEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&thread->AlertByIdEvent, SynchronizationEvent, FALSE);
    thread->Priority = process->BasePriority ? process->BasePriority : 8;
    thread->BasePriority = thread->Priority;
    thread->Affinity = KiProcessAffinity(process);
    thread->IdealProcessor = (UCHAR)((ULONG)process->ActiveThreads % (KeNumberProcessors ? KeNumberProcessors : 1));
    thread->Quantum = KI_DEFAULT_QUANTUM_HNS;
    thread->State = Initialized;
    thread->PreviousMode = KernelMode;

    /* the user trap frame, if any, sits at the top and the switch frame below it. */
    KiInitializeSwitchFrame(thread, routine, context);
}

/* first c code of every thread; interrupts are still masked by the switch. */
void KiThreadStartupC(PKSTART_ROUTINE routine, PVOID context)
{
#ifdef __x86_64__
    KiCompleteContextSwitch();
    /* the switch came with the dispatcher lock held, which a thread that ran before lets go of in KiSwapThread's caller. */
    KiReleaseDispatcherLock(0);
    /* a processor that was idle comes without the kernel lock, and one left by a fast service has UserMode set. */
    if (KiKernelLock[KI_LOCK_OWNER] != KeGetCurrentPrcb()->Number) {
        KeGetPcr()->UserMode = 0;
        KiAcquireKernelLock();
    }
#endif
    KiSetIrql(KeGetPcr(), PASSIVE_LEVEL);
    KiEnableInterrupts();
#ifdef __x86_64__
    if (KiIsForeignCode((ULONG_PTR)routine))
        KiForeignRun(routine, context);
    else
#endif
        routine(context);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/*
 * what a wakeup asks of every processor, kept in masks: reading it from each of them costs a cache miss a processor.
 * g_busy runs a thread, g_asked is told to dispatch, g_next has a NextThread. the dispatcher lock guards them.
 */
static ULONG64 g_busy = 1, g_asked, g_next;
static ULONG64 g_core[MAXIMUM_PROCESSORS]; /* the other processors of its core. */
static UCHAR g_class[MAXIMUM_PROCESSORS];  /* its EfficiencyClass, higher for a faster one. */
static UCHAR g_fastest_class;              /* 0 when all are alike. */
static UCHAR g_rank[MAXIMUM_PROCESSORS];   /* its cpu_rank, higher for one that boosts higher. */
static ULONG64 g_slower[MAXIMUM_PROCESSORS]; /* those of its class that boost clearly lower. */
static BOOLEAN g_ranked;                   /* g_slower names any. */
static ULONG64 g_heavy;                    /* runs a heavy thread, see is_heavy. */
static ULONG g_core_count;                 /* the processors g_core was worked out for. */
static PKTHREAD g_ran[MAXIMUM_PROCESSORS]; /* the last thread but the idle one. */
static ULONG64 g_kept[MAXIMUM_PROCESSORS]; /* the counter when it got its NextThread. */

/* dispatcher lock held. */
void KiInsertReadyThread(PKTHREAD thread)
{
    /* a thread queued twice would tie the queue in a loop: the second time is ignored. */
    if (thread->State == Ready && thread->ReadyListEntry.Flink && thread->ReadyListEntry.Flink != &thread->ReadyListEntry)
        return;
    int prio = thread->Priority;
    thread->State = Ready;
    InsertTailList(&KiReadyListHead[prio], &thread->ReadyListEntry);
    KiReadySummary |= 1u << prio;
}

/*
 * the interrupt waits for this processor to let go of the kernel lock: its target could only wait for the lock
 * until then, and sending it is an exit to the host that would count in the time the lock is held. the same
 * goes for the dispatcher lock.
 */
void KiSendIpi(ULONG processor)
{
    ULONG64 state = KiDisableInterrupts();
    PKPRCB prcb = KeGetCurrentPrcb();
    BOOLEAN kernel = KiKernelLock[KI_LOCK_OWNER] == prcb->Number;
    if (kernel || KiDispatcherLockHeld()) {
        __atomic_fetch_or(&prcb->DeferredIpis, 1ull << processor, __ATOMIC_RELAXED);
#ifdef __x86_64__
        if (!kernel)
            prcb->UnlockWork |= KI_UNLOCK_IPI;
#endif
    } else {
        HalSendIpi(processor);
    }
    KiRestoreInterrupts(state);
}

/* asks a processor to pick its next thread, waking or interrupting it when it is another one. */
void KiRequestDispatch(ULONG number)
{
    PKPRCB prcb = KiProcessorBlock[number];
    g_asked |= 1ull << number;
    prcb->DispatchPending = TRUE;
    if (prcb != KeGetCurrentPrcb()) {
        /*
         * an idle processor sees the request by itself until it halts, and looks again once it said it halts. between
         * its waits it is on its way to look, and no interrupt gets it there sooner.
         */
        KiMemoryBarrierFull();
        if (prcb->CurrentThread == prcb->IdleThread && prcb->IdleState != KI_IDLE_HALTED)
            return;
        KiSendIpi(number);
    }
}

/* makes a thread running on another processor enter the kernel, where it sees new apcs or termination. */
void KiInterruptThread(PKTHREAD thread)
{
    if (thread->State == Running && thread->Processor != KeGetCurrentPrcb()->Number)
        KiSendIpi(thread->Processor);
}

/* a twentieth faster makes up for the caches a thread leaves behind. */
static BOOLEAN clearly_faster(ULONG a, ULONG b)
{
  return g_class[a] == g_class[b] && g_rank[a] * 20 > g_rank[b] * 21;
}

static void find_cores(void)
{
  ULONG bits = KiProcessorSmtBits(), count = KeNumberProcessors;
  for (ULONG i = 0; i < count; i++) {
    PKPRCB a = KiProcessorBlock[i];
    ULONG64 mask = 0;
    for (ULONG k = 0; k < count && bits && a; k++) {
      PKPRCB b = KiProcessorBlock[k];
      if (b && k != i &&
          a->InitialApicId >> bits == b->InitialApicId >> bits &&
          HalBootInfo->cpu_package[i] == HalBootInfo->cpu_package[k])
        mask |= 1ull << k;
    }
    g_core[i] = mask;
    g_class[i] = a ? a->EfficiencyClass : 0;
    if (g_class[i] > g_fastest_class)
      g_fastest_class = g_class[i];
  }

  for (ULONG i = 0; i < count && i < RTL_NUMBER_OF(HalBootInfo->cpu_rank); i++)
    g_rank[i] = HalBootInfo->cpu_rank[i];
  g_ranked = FALSE;
  for (ULONG i = 0; i < count; i++) {
    g_slower[i] = 0;
    for (ULONG k = 0; k < count; k++)
      if (clearly_faster(i, k))
        g_slower[i] |= 1ull << k;
    if (g_slower[i])
      g_ranked = TRUE;
  }
  g_core_count = count;
}

/*
 * how busy the thread was over the last tens of milliseconds. a new one
 * counts as busy until it shows otherwise.
 */
#define KI_LOAD_WINDOW_HNS 320000

static void measure_load(PKTHREAD thread)
{
  PETHREAD t = CONTAINING_RECORD(thread, ETHREAD, Tcb);
  ULONG64 now = HalReadCounter(), cycles = thread->CycleTime;
  if (thread->State == Running)
    cycles += now - KiProcessorBlock[thread->Processor]->StartCycles;
  if (!t->LoadCounter) {
    t->Load = 1024;
    t->LoadCounter = now;
    t->LoadCycles = cycles;
    return;
  }

  ULONG64 passed = now - t->LoadCounter;
  ULONG64 window = HalHnsToCounter(KI_LOAD_WINDOW_HNS);
  if (passed < window / 8)
    return;
  LONG64 load = (LONG64)(((cycles - t->LoadCycles) << 10) / passed);
  LONG64 weight = passed < window ? (LONG64)((passed << 10) / window) : 1024;
  t->Load = (ULONG)(t->Load + (load - (LONG64)t->Load) * weight / 1024);
  t->LoadCounter = now;
  t->LoadCycles = cycles;
}

/* a thread that wants most of a processor and is not background work. */
#define KI_HEAVY_LOAD 600
#define KI_PULL_PRIORITY 5

static BOOLEAN is_heavy(PKTHREAD thread)
{
  return thread->Priority >= KI_PULL_PRIORITY &&
         CONTAINING_RECORD(thread, ETHREAD, Tcb)->Load >= KI_HEAVY_LOAD;
}

/* no other processor of its core runs a thread or is about to. */
static BOOLEAN core_free(ULONG i)
{
  return !(g_core[i] & (g_busy | g_asked));
}

/*
 * the processor that should run a thread just made ready: an idle one first, else the one running the lowest
 * priority below the thread's. none leaves it queued.
 *
 * a thread gets a whole core before it shares one, and a fast core before a slow one. a heavy one takes the core that
 * boosts highest. then the processor it left a moment ago comes first, whose caches still hold its data, then this
 * one, which needs no waking, then those still watching their flags, see KiIdleWait, the longest idle of them first,
 * as the others may get their thread back soon. then the halted ones, the last to halt first, as the others sleep
 * deeper. the processor the thread last ran on wins a tie. only the processors of the thread's affinity count.
 */
static PKPRCB pick_processor(PKTHREAD thread)
{
  if (g_core_count != KeNumberProcessors)
    find_cores();

  ULONG self = KeGetCurrentPrcb()->Number;
  ULONG64 allowed = thread->Affinity & KiAllProcessors() & ~g_asked;
  PKPRCB found = nullptr;
  int best = -1;
  measure_load(thread);
  BOOLEAN heavy = is_heavy(thread);
  for (ULONG64 m = allowed & ~g_busy; m; m &= m - 1) {
    ULONG i = (ULONG)__builtin_ctzll(m);
    PKPRCB p = KiProcessorBlock[i];
    int rank = (core_free(i) ? 1 << 24 : 0) + (g_class[i] << 16);
    if (heavy)
      rank += g_rank[i] << 8;
    if (g_ran[i] == thread && p->IdleState != KI_IDLE_HALTED)
      rank += 8;
    else if (i == self)
      rank += 4;
    else
      rank += (p->IdleState == KI_IDLE_POLLING ? 2 : 0) +
              (i == thread->Processor);
    BOOLEAN longer = found && p->StartCycles < found->StartCycles;
    if (rank > best ||
        (rank == best && longer == (p->IdleState == KI_IDLE_POLLING))) {
      found = p;
      best = rank;
    }
  }
  if (found)
    return found;

  int lowest = thread->Priority;
  for (ULONG64 m = allowed & g_busy; m; m &= m - 1) {
    ULONG i = (ULONG)__builtin_ctzll(m);
    PKPRCB p = KiProcessorBlock[i];
    int priority = p->CurrentThread->Priority;
    if (p->DispatchPending || priority > lowest ||
        (priority == lowest && !found))
      continue;
    if (priority < lowest || g_class[i] > g_class[found->Number] ||
        (g_class[i] == g_class[found->Number] && i == self)) {
      found = p;
      lowest = priority;
    }
  }
  return found;
}

/*
 * an idle processor with its whole core free, for a thread that runs on this
 * one: of a faster class, or one that boosts higher when the thread is heavy.
 */
static PKPRCB faster_idle(PKPRCB prcb, PKTHREAD thread)
{
  ULONG self = prcb->Number;
  UCHAR own = g_class[self];
  BOOLEAN heavy = g_ranked && is_heavy(thread);
  if (own >= g_fastest_class && !heavy)
    return nullptr;

  PKPRCB best = nullptr;
  for (ULONG64 m = thread->Affinity & KiAllProcessors() & ~g_asked & ~g_busy;
       m; m &= m - 1) {
    ULONG i = (ULONG)__builtin_ctzll(m);
    if (!core_free(i) ||
        (g_class[i] <= own && !(heavy && g_slower[i] >> self & 1)))
      continue;
    PKPRCB p = KiProcessorBlock[i];
    int gain = best ? (g_class[i] - g_class[best->Number]) * 256 +
                        (heavy ? g_rank[i] - g_rank[best->Number] : 0)
                    : 1;
    if (gain > 0 || (!gain && p->IdleState == KI_IDLE_POLLING))
      best = p;
  }
  return best;
}

/* dispatcher lock held. a thread left on a slow processor at a clock tick moves once a fast one is free. */
BOOLEAN KiFasterProcessorIdle(PKPRCB prcb)
{
  measure_load(prcb->CurrentThread);
  if (is_heavy(prcb->CurrentThread))
    g_heavy |= 1ull << prcb->Number;
  return faster_idle(prcb, prcb->CurrentThread) != nullptr;
}

/*
 * a fast processor with nothing to do asks a slow one for its thread: the one of the highest priority that has run
 * for a while already, since a move costs it its caches. threads of background priority stay where they are, and
 * among processors of one class, where the gain is smaller, so do those that are not heavy. interrupts off, no lock
 * held.
 */
#define KI_PULL_AGE_HNS 1000
#define KI_PULL_HEAVY_AGE_HNS 10000

void KiPullFromSlower(PKPRCB prcb)
{
  UCHAR own = g_class[prcb->Number];
  BOOLEAN fastest = own && own == g_fastest_class;
  ULONG64 slower = g_slower[prcb->Number];
  if ((!fastest && !(g_heavy & slower)) || !core_free(prcb->Number))
    return;

  PKPRCB from = nullptr;
  int best = KI_PULL_PRIORITY - 1;
  ULONG64 s = KiAcquireDispatcherLock();
  ULONG64 now = HalReadCounter(), age = HalHnsToCounter(KI_PULL_AGE_HNS);
  ULONG64 heavy_age = HalHnsToCounter(KI_PULL_HEAVY_AGE_HNS);
  for (ULONG64 m = g_busy & ~g_asked; m; m &= m - 1) {
    ULONG i = (ULONG)__builtin_ctzll(m);
    PKPRCB p = KiProcessorBlock[i];
    PKTHREAD cur = p->CurrentThread;
    BOOLEAN lower = g_class[i] < own;
    if (!((fastest && lower) || (g_heavy & slower) >> i & 1) ||
        cur->Priority <= best ||
        !(cur->Affinity >> prcb->Number & 1) ||
        now - p->StartCycles < (lower ? age : heavy_age))
      continue;
    from = p;
    best = cur->Priority;
  }
  if (from && !prcb->DispatchPending)
    KiRequestDispatch(from->Number);
  KiReleaseDispatcherLock(s);
}

/*
 * a queued thread asks for its processor. one that watches its flags keeps it as its next thread: the thread that
 * woke it often waits right after, and its processor would take the woken one before the other is there. a halted
 * one needs longer than that, so the first to come takes it.
 */
static void find_processor(PKTHREAD thread)
{
  PKPRCB target = pick_processor(thread);
  if (!target)
    return;
  ULONG64 bit = 1ull << target->Number;
  if (!(g_busy & bit) && target->IdleState != KI_IDLE_HALTED) {
    target->NextThread = thread;
    g_kept[target->Number] = HalReadCounter();
    g_next |= bit;
  }
  KiRequestDispatch(target->Number);
}

/*
 * whether a processor other than this one keeps the thread as its next. one that takes longer than a wake is held
 * up by the host, and the thread is anyone's.
 */
#define KI_KEPT_HNS 1000

static BOOLEAN kept_elsewhere(PKTHREAD thread, ULONG number)
{
  for (ULONG64 m = g_next & ~(1ull << number); m; m &= m - 1) {
    ULONG i = (ULONG)__builtin_ctzll(m);
    if (KiProcessorBlock[i]->NextThread == thread)
      return HalReadCounter() - g_kept[i] < HalHnsToCounter(KI_KEPT_HNS);
  }
  return FALSE;
}

/* dispatcher lock held. */
void KiReadyThread(PKTHREAD thread)
{
    if (thread->IdleThread) {
        thread->State = Ready;
        return;
    }
    KiInsertReadyThread(thread);
    find_processor(thread);
}

static void remove_ready(PKTHREAD thread)
{
  for (ULONG64 m = g_next; m; m &= m - 1) {
    ULONG i = (ULONG)__builtin_ctzll(m);
    if (KiProcessorBlock[i]->NextThread != thread)
      continue;
    KiProcessorBlock[i]->NextThread = nullptr;
    g_next &= ~(1ull << i);
  }
  int priority = thread->Priority;
  RemoveEntryList(&thread->ReadyListEntry);
  InitializeListHead(&thread->ReadyListEntry);
  if (IsListEmpty(&KiReadyListHead[priority]))
    KiReadySummary &= ~(1u << priority);
}

/*
 * moves a thread to another priority. a queued thread changes queue and a
 * running one that dropped below a waiting thread gives its processor up.
 * dispatcher lock held.
 */
static void set_priority(PKTHREAD thread, int priority)
{
    int old = thread->Priority;
    if (old == priority)
        return;
    if (thread->State == Ready && !thread->IdleThread) {
        remove_ready(thread);
        thread->Priority = (SCHAR)priority;
        KiReadyThread(thread);
        return;
    }
    thread->Priority = (SCHAR)priority;
    if (thread->State == Running && priority < old && (KiReadySummary >> priority) > 1)
        KiRequestDispatch(thread->Processor);
}

/*
 * the base priority of a thread of a process with a base priority, for an
 * increment that is a step or, at 16 and beyond, a limit. the dynamic
 * range is 1 to 15 and the real time one 16 to 31.
 */
static SCHAR base_for(SCHAR process_base, LONG increment, SCHAR *saturation)
{
    LONG magnitude = increment < 0 ? -increment : increment;
    *saturation = magnitude >= 16 ? (increment > 0 ? 1 : -1) : 0;
    LONG base = process_base + increment;
    if (process_base >= LOW_REALTIME_PRIORITY) {
        if (base < LOW_REALTIME_PRIORITY)
            base = LOW_REALTIME_PRIORITY;
        if (base > HIGH_PRIORITY)
            base = HIGH_PRIORITY;
    } else {
        if (base >= LOW_REALTIME_PRIORITY)
            base = LOW_REALTIME_PRIORITY - 1;
        if (base < 1)
            base = 1;
    }
    return (SCHAR)base;
}

/* the increment of a thread over its process, what GetThreadPriority reports. */
LONG KiQueryBasePriorityThread(PKTHREAD thread)
{
    PKPROCESS process = thread->Process;
    return thread->Saturation ? 16 * thread->Saturation : thread->BasePriority - process->BasePriority;
}

void KiSetBasePriorityThread(PKTHREAD thread, LONG increment)
{
    ULONG64 s = KiAcquireDispatcherLock();
    SCHAR base = base_for(thread->Process->BasePriority, increment, &thread->Saturation);
    thread->BasePriority = base;
    set_priority(thread, base);
    KiReleaseDispatcherLock(s);
}

void KiSetDynamicPriorityThread(PKTHREAD thread, int priority)
{
  ULONG64 s = KiAcquireDispatcherLock();
  if (priority < thread->BasePriority)
    priority = thread->BasePriority;
  set_priority(thread, priority);
  KiReleaseDispatcherLock(s);
}

/* an absolute base priority, which also ends a saturation. */
void KiSetPriorityThread(PKTHREAD thread, int priority)
{
    ULONG64 s = KiAcquireDispatcherLock();
    thread->Saturation = 0;
    thread->BasePriority = (SCHAR)priority;
    set_priority(thread, priority);
    KiReleaseDispatcherLock(s);
}

/* a new base priority of a process, which its threads keep their increment over. */
void KiSetBasePriorityProcess(PKPROCESS process, int base)
{
    ULONG64 s = KiAcquireDispatcherLock();
    SCHAR old = process->BasePriority;
    process->BasePriority = (SCHAR)base;
    for (PLIST_ENTRY e = process->ThreadListHead.Flink; e != &process->ThreadListHead; e = e->Flink) {
        PKTHREAD thread = CONTAINING_RECORD(e, KTHREAD, ThreadListEntry);
        LONG increment = thread->Saturation ? 16 * thread->Saturation : thread->BasePriority - old;
        SCHAR saturation;
        thread->BasePriority = base_for((SCHAR)base, increment, &saturation);
        thread->Saturation = saturation;
        set_priority(thread, thread->BasePriority);
    }
    KiReleaseDispatcherLock(s);
}

/* dispatcher lock held. the current thread may come back on another processor, with the lock let go meanwhile. */
static void set_affinity(PKTHREAD thread, ULONG64 mask)
{
    thread->Affinity = mask;
    if (thread->IdleThread)
        return;
    if (thread->State == Ready) {
        /* it may wait for a processor it can use now. */
        remove_ready(thread);
        KiReadyThread(thread);
    } else if (thread->State == Running && !(mask >> thread->Processor & 1)) {
        if (thread == KeGetCurrentPrcb()->CurrentThread) {
            KiReadyThread(thread);
            KiSwapThread();
        } else {
            KiRequestDispatch(thread->Processor);
        }
    }
}

/*
 * holds a thread to the processors of a mask. like windows, a thread that sets its own is on one of them when the
 * call returns, and another thread leaves a processor it may no longer use as soon as that processor is told.
 */
void KiSetAffinityThread(PKTHREAD thread, ULONG64 mask)
{
    ULONG64 s = KiAcquireDispatcherLock();
    set_affinity(thread, mask);
    KiReleaseDispatcherLock(s);
}

/* Windows replaces individual thread masks even when the new mask is wider. */
void KiSetAffinityProcess(PKPROCESS process, ULONG64 mask)
{
  ULONG64 s = KiAcquireDispatcherLock();
  PKTHREAD self = KeGetCurrentPrcb()->CurrentThread;
  process->Affinity = mask;
  PLIST_ENTRY head = &process->ThreadListHead;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    PKTHREAD thread = CONTAINING_RECORD(e, KTHREAD, ThreadListEntry);
    if (thread != self)
      set_affinity(thread, mask);
  }

  /* Moving the caller can release the lock and invalidate the list. */
  if (self->Process == process)
    set_affinity(self, mask);
  KiReleaseDispatcherLock(s);
}

void KiStartThread(PKTHREAD thread)
{
  ULONG64 s = KiAcquireDispatcherLock();
  if (thread->State == Initialized)
    KiReadyThread(thread);
  KiReleaseDispatcherLock(s);
}

/*
 * the best ready thread a processor may run: the first of the highest queue, unless its affinity holds it to other
 * processors or another one keeps it, which leaves it queued for them.
 */
static PKTHREAD first_ready(PKPRCB prcb)
{
    for (ULONG summary = KiReadySummary; summary;) {
        int prio = 31 - __builtin_clz(summary);
        PLIST_ENTRY head = &KiReadyListHead[prio];
        if (IsListEmpty(head))
            KiReadySummary &= ~(1u << prio);
        for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
            PKTHREAD thread = CONTAINING_RECORD(e, KTHREAD, ReadyListEntry);
            if ((thread->Affinity >> prcb->Number & 1) && !kept_elsewhere(thread, prcb->Number))
                return thread;
        }
        summary &= ~(1u << prio);
    }
    return nullptr;
}

#ifdef __x86_64__
/*
 * a thread that held the kernel lock when it was switched away from resumes on a processor without it. the
 * dispatcher lock is let go meanwhile: the wait for the kernel lock can be long, and its holder may need this one.
 * the thread is running by now, so nothing the caller left under the lock is the scheduler's to change.
 */
static void take_kernel_lock_back(void)
{
    KiReleaseDispatcherLock(0);
    /*
     * the thread before may be in a service without the kernel lock, see KiFastSystemService, which leaves UserMode
     * set. a processor that changes an address space waits for those, and the wait for the lock answers none.
     */
    KeGetPcr()->UserMode = 0;
    KiAcquireKernelLock();
    (void)KiAcquireDispatcherLock();
}
#endif

/*
 * switches to the best ready thread. the caller holds the dispatcher lock
 * and has already moved the current thread out of the running state.
 *
 * on x64 the kernel lock stays with the processor, as the dispatcher lock does. an idle processor has neither, so
 * the thread it switches to takes the kernel lock itself, when it held it.
 */
static void switch_to_thread(PKPRCB prcb, PKTHREAD next)
{
    PKTHREAD old = prcb->CurrentThread;
    ULONG64 bit = 1ull << prcb->Number;
    if (old != prcb->IdleThread)
        g_ran[prcb->Number] = old;
    g_asked &= ~bit;
    prcb->DispatchPending = FALSE;
    if (next == old) {
        old->State = Running;
        return;
    }
    next->State = Running;
    next->Processor = (UCHAR)prcb->Number;
    g_heavy = (g_heavy & ~bit) |
              (next != prcb->IdleThread && is_heavy(next) ? bit : 0);
    next->Quantum = KI_DEFAULT_QUANTUM_HNS;
    prcb->CurrentThread = next;
#ifdef __x86_64__
    prcb->RspBase = (ULONG64)next->InitialStack;
#endif
    prcb->ContextSwitches++;
    next->ContextSwitches++;
    ULONG64 now_cycles = HalReadCounter();
    if (prcb->StartCycles && now_cycles > prcb->StartCycles)
      old->CycleTime += now_cycles - prcb->StartCycles;
    prcb->StartCycles = now_cycles;
    /* a busy processor ticks for its quanta, an idle one sleeps until its next timer. */
    if ((old == prcb->IdleThread) != (next == prcb->IdleThread)) {
        g_busy ^= bit;
        if (old == prcb->IdleThread) {
            prcb->TickTime = KiQueryInterruptTime();
            /* an idle wait left in an interrupt: the processor no longer watches its flags, see KiRequestDispatch. */
            prcb->IdleState = KI_IDLE_RUNNING;
        }
        KiProgramNextTimer();
    }
#ifdef __x86_64__
    /* keep the previous user cr3 across idle waits so waking the same process avoids a full tlb flush. */
    if (next != prcb->IdleThread && next->ApcStateProcess->DirectoryTableBase)
        KiSwitchAddressSpace(next->ApcStateProcess);
#else
    if (next->ApcStateProcess != old->ApcStateProcess && next->ApcStateProcess->DirectoryTableBase)
        KiSwitchAddressSpace(next->ApcStateProcess);
#endif
    /* the level is the thread's while it runs: the next thread finds its own when it resumes, as windows keeps a wait irql. */
    KIRQL irql = KiCurrentIrql();
    old->WaitIrql = irql;
#ifdef __x86_64__
    /*
     * the next thread lets go of the lock once, so a thread that took it more than once keeps the count for when it
     * resumes. there should be none.
     */
    ULONG depth = prcb->DispatcherDepth;
    if (depth != 1)
        prcb->DispatcherDepth = 1;
    BOOLEAN owned = KiKernelLock[KI_LOCK_OWNER] == prcb->Number;
    old->KernelLocked = owned && old != prcb->IdleThread;
    if (next != prcb->IdleThread && KeGetPcr()->FlushPending)
        KiSettleTlbFlush();
    if (next->GenuineIdt != KeGetPcr()->GenuineIdt)
        KiLoadIdt(next->GenuineIdt);
#endif
    KiSwapContext(old, next);
    /* the thread may resume on another processor. */
    PKPCR pcr = KeGetPcr();
#ifdef __x86_64__
    if (old->KernelLocked && KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number)
        take_kernel_lock_back();
    pcr->Prcb.DispatcherDepth = depth;
#endif
    KiSetIrql(pcr, irql);
}

void KiSwapThread(void)
{
  PKPRCB prcb = KeGetCurrentPrcb();
  PKTHREAD next = first_ready(prcb);
  if (next)
    remove_ready(next);

  /* a better thread came meanwhile, so the one kept looks for another. */
  PKTHREAD kept = prcb->NextThread;
  if (kept) {
    prcb->NextThread = nullptr;
    g_next &= ~(1ull << prcb->Number);
    find_processor(kept);
  }
  switch_to_thread(prcb, next ? next : prcb->IdleThread);
}

/* Reserve this CPU before requeuing the higher priority thread. */
static BOOLEAN move_to_idle(PKPRCB prcb, PKTHREAD cur, PKTHREAD waiting)
{
  ULONG64 candidates = cur->Affinity & ~waiting->Affinity;
  for (; candidates; candidates &= candidates - 1) {
    ULONG i = (ULONG)__builtin_ctzll(candidates);
    PKPRCB target = KiProcessorBlock[i];
    if (!target || target->DispatchPending ||
        target->CurrentThread != target->IdleThread) {
      continue;
    }

    remove_ready(waiting);
    KiInsertReadyThread(cur);
    KiRequestDispatch(i);
    switch_to_thread(prcb, waiting);
    return TRUE;
  }
  return FALSE;
}

/* what this processor runs next is taken first, or it could take the thread back. */
static BOOLEAN move_to_faster(PKPRCB prcb, PKTHREAD cur)
{
  PKPRCB target = faster_idle(prcb, cur);
  if (!target)
    return FALSE;

  PKTHREAD next = first_ready(prcb);
  if (next)
    remove_ready(next);
  KiInsertReadyThread(cur);
  KiRequestDispatch(target->Number);
  switch_to_thread(prcb, next ? next : prcb->IdleThread);
  return TRUE;
}

/* moves a still running thread back to the ready queue and dispatches, unless it keeps the processor. */
static void preempt_current(PKPRCB prcb)
{
    PKTHREAD cur = prcb->CurrentThread;
    if (cur->State == Running && cur != prcb->IdleThread) {
        /* a thread whose affinity no longer holds this processor leaves it whatever waits. */
        if (cur->Affinity >> prcb->Number & 1) {
            if (move_to_faster(prcb, cur))
                return;
            PKTHREAD first = first_ready(prcb);
            int top = first ? first->Priority : -1;
            if (first && top < cur->Priority && !cur->Quantum &&
                move_to_idle(prcb, cur, first)) {
              return;
            }
            if (top < cur->Priority || (top == cur->Priority && cur->Quantum > 0)) {
                g_asked &= ~(1ull << prcb->Number);
                prcb->DispatchPending = FALSE;
                return;
            }
        }
        /* another processor may take it at once, as when a thread held to this one took its place. */
        KiReadyThread(cur);
    }
    KiSwapThread();
}

/*
 * runs dpcs and pending reschedules; callable with interrupts masked or not. a caller that holds the dispatcher
 * lock is in the middle of the scheduler's work: it is left alone, and the request stays for the next interrupt
 * or return to user mode.
 */
void KiDispatchPendingWork(void)
{
    /* the processor is read with interrupts off, which keeps the thread on it. */
    ULONG64 s = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    PKPRCB prcb = pcr->CurrentPrcb;
    KIRQL old = KiCurrentIrql();
    if (old < DISPATCH_LEVEL && !KiDispatcherLockHeld()) {
        if (prcb->DpcPending) {
            KiSetIrql(pcr, DISPATCH_LEVEL);
            KiDeliverDpcs();
            KiSetIrql(pcr, old);
        }
        if (prcb->DispatchPending) {
            ULONG64 d = KiAcquireDispatcherLock();
            preempt_current(prcb);
            KiReleaseDispatcherLock(d);
        }
    }
    KiRestoreInterrupts(s);
}

/* callers like KeSetEvent come here with interrupts on: the ready queues change with them off. */
void KiCheckPreemption(void)
{
    /* the processor is read with interrupts off, so a move of the thread cannot make it another's. */
    ULONG64 s = KiDisableInterrupts();
    PKPRCB prcb = KeGetCurrentPrcb();
    if (prcb->DispatchPending && KiCurrentIrql() < DISPATCH_LEVEL && !KiDispatcherLockHeld()) {
        ULONG64 d = KiAcquireDispatcherLock();
        preempt_current(prcb);
        KiReleaseDispatcherLock(d);
    }
    KiRestoreInterrupts(s);
}

/* ------------------------------------------------------------------ dpcs */

void NTAPI KeInitializeDpc(PRKDPC dpc, PKDEFERRED_ROUTINE routine, PVOID context)
{
    memset(dpc, 0, sizeof(*dpc));
    dpc->Type = DpcObject;
    dpc->Importance = 1; /* MediumImportance */
    dpc->DeferredRoutine = routine;
    dpc->DeferredContext = context;
}

/* a threaded dpc runs as an ordinary one: the kernel lock already keeps dpcs from each other. */
void NTAPI KeInitializeThreadedDpc(PRKDPC dpc, PKDEFERRED_ROUTINE routine, PVOID context)
{
    KeInitializeDpc(dpc, routine, context);
    dpc->Type = 0x1A; /* ThreadedDpcObject */
}

/* the processor a dpc runs on, its index past this mark in Number as windows keeps it. */
#define DPC_TARGETED 0x800

void NTAPI KeSetTargetProcessorDpc(PRKDPC dpc, CCHAR number)
{
    if ((UCHAR)number < KeNumberProcessors && !dpc->DpcData)
        dpc->Number = (USHORT)(DPC_TARGETED + (UCHAR)number);
}

NTSTATUS NTAPI KeSetTargetProcessorDpcEx(PRKDPC dpc, PPROCESSOR_NUMBER number)
{
    if (number->Group != 0 || number->Number >= KeNumberProcessors)
        return STATUS_INVALID_PARAMETER;
    if (!dpc->DpcData)
        dpc->Number = (USHORT)(DPC_TARGETED + number->Number);
    return STATUS_SUCCESS;
}

void NTAPI KeSetImportanceDpc(PRKDPC dpc, ULONG importance)
{
    dpc->Importance = (UCHAR)importance;
}

BOOLEAN NTAPI KeInsertQueueDpc(PRKDPC dpc, PVOID arg1, PVOID arg2)
{
    PKPRCB prcb = KeGetCurrentPrcb();
    if (dpc->Number >= DPC_TARGETED && dpc->Number - DPC_TARGETED < KeNumberProcessors)
        prcb = KiProcessorBlock[dpc->Number - DPC_TARGETED];
    ULONG64 s = KiAcquireDispatcherLock();
    if (dpc->Inserted) {
        KiReleaseDispatcherLock(s);
        return FALSE;
    }
    dpc->Inserted = 1;
    dpc->SystemArgument1 = arg1;
    dpc->SystemArgument2 = arg2;
    dpc->DpcListEntry.Next = nullptr;
    /* append at the tail so dpcs run in queue order. */
    PSINGLE_LIST_ENTRY *link = &prcb->DpcHead.Next;
    while (*link)
        link = &(*link)->Next;
    *link = &dpc->DpcListEntry;
    prcb->DpcPending = TRUE;
#ifdef __x86_64__
    __atomic_or_fetch(&prcb->DpcRequestSummary, 1u, __ATOMIC_RELEASE);
#endif
    /* another processor runs it as soon as it looks: an idle one that has not halted looks by itself. */
    if (prcb != KeGetCurrentPrcb()) {
        KiMemoryBarrierFull();
        if (prcb->CurrentThread != prcb->IdleThread || prcb->IdleState == KI_IDLE_HALTED)
            KiSendIpi(prcb->Number);
    }
    KiReleaseDispatcherLock(s);
    return TRUE;
}

BOOLEAN NTAPI KeRemoveQueueDpc(PRKDPC dpc)
{
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN removed = FALSE;
    for (ULONG i = 0; i < KeNumberProcessors && dpc->Inserted && !removed; i++) {
        PKPRCB prcb = KiProcessorBlock[i];
        for (PSINGLE_LIST_ENTRY *link = &prcb->DpcHead.Next; *link; link = &(*link)->Next) {
            if (*link == &dpc->DpcListEntry) {
                *link = dpc->DpcListEntry.Next;
                dpc->Inserted = 0;
                if (!prcb->DpcHead.Next) {
                  prcb->DpcPending = FALSE;
#ifdef __x86_64__
                  __atomic_and_fetch(&prcb->DpcRequestSummary, (USHORT)~1u,
                                     __ATOMIC_RELEASE);
#endif
                }
                removed = TRUE;
                break;
            }
        }
    }
    KiReleaseDispatcherLock(s);
    return removed;
}

void KiDeliverDpcs(void)
{
  PKPRCB prcb = KeGetCurrentPrcb();
  ULONG64 start = HalReadCounter();
  prcb->InDpc = TRUE;
#ifdef __x86_64__
  __atomic_store_n(&prcb->DpcRoutineActive, TRUE, __ATOMIC_RELEASE);
#endif
  for (;;) {
    ULONG64 s = KiAcquireDispatcherLock();
    PSINGLE_LIST_ENTRY e = prcb->DpcHead.Next;
    if (!e) {
      prcb->DpcPending = FALSE;
#ifdef __x86_64__
      __atomic_and_fetch(&prcb->DpcRequestSummary, (USHORT)~1u,
                         __ATOMIC_RELEASE);
#endif
      KiReleaseDispatcherLock(s);
      break;
    }
    prcb->DpcHead.Next = e->Next;
    PKDPC dpc = CONTAINING_RECORD(e, KDPC, DpcListEntry);
    dpc->Inserted = 0;
    prcb->DpcCount++;
    PKDEFERRED_ROUTINE routine = dpc->DeferredRoutine;
    PVOID ctx = dpc->DeferredContext;
    PVOID a1 = dpc->SystemArgument1;
    PVOID a2 = dpc->SystemArgument2;
    KiReleaseDispatcherLock(s);
    KiInvokeCallback4((PVOID)routine, FALSE, (ULONG_PTR)dpc, (ULONG_PTR)ctx,
                      (ULONG_PTR)a1, (ULONG_PTR)a2);
  }
  prcb->InDpc = FALSE;
#ifdef __x86_64__
  __atomic_store_n(&prcb->DpcRoutineActive, FALSE, __ATOMIC_RELEASE);
#endif
  KiChargeServiceTime(prcb, start, TRUE);
}

ULONG NTAPI KeGetCurrentProcessorNumber(void)
{
    return KeGetCurrentPrcb()->Number;
}

PKTHREAD NTAPI KeGetCurrentThread(void)
{
    return KiCurrentThread();
}

KPROCESSOR_MODE NTAPI KeGetPreviousMode(void)
{
    return KiCurrentThread()->PreviousMode;
}

KPROCESSOR_MODE NTAPI ExGetPreviousMode(void)
{
    return KiCurrentThread()->PreviousMode;
}
