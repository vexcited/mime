/*
 * irql, spin locks and fast mutexes.
 *
 * irql up to DISPATCH_LEVEL is a per processor software value that only
 * defers dispatching and dpcs. higher levels also mask interrupts.
 */
#include "../ntos.h"

KIRQL NTAPI KeGetCurrentIrql(void)
{
    return KiCurrentIrql();
}

/*
 * code below dispatch level can be preempted and moved to another processor, so the level is read and written with
 * interrupts off: otherwise a move between the two raises the processor the thread left.
 */
KIRQL NTAPI KfRaiseIrql(KIRQL irql)
{
    ULONG64 state = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    KIRQL old = pcr->Irql;
    if (irql < old)
        KeBugCheckEx(0x00000009, old, irql, 0, 0); /* IRQL_NOT_GREATER_OR_EQUAL. */
#ifdef __x86_64__
    if (irql >= DISPATCH_LEVEL && old < DISPATCH_LEVEL)
        KiForeignRaiseIrql();
#endif
    pcr->Irql = irql;
    if (irql > DISPATCH_LEVEL && old <= DISPATCH_LEVEL)
        pcr->SavedInterruptState = state;
    else
        KiRestoreInterrupts(state);
    return old;
}

KIRQL NTAPI KeRaiseIrqlToDpcLevel(void)
{
    return KfRaiseIrql(DISPATCH_LEVEL);
}

void NTAPI KeLowerIrql(KIRQL irql)
{
    ULONG64 state = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    KIRQL old = pcr->Irql;
    if (irql > old)
        KeBugCheckEx(0x0000000A, old, irql, 0, 0); /* IRQL_NOT_LESS_OR_EQUAL. */
    pcr->Irql = irql;
    if (old > DISPATCH_LEVEL && irql <= DISPATCH_LEVEL)
        KiRestoreInterrupts(pcr->SavedInterruptState);
    else if (old <= DISPATCH_LEVEL)
        KiRestoreInterrupts(state);
    if (irql < DISPATCH_LEVEL && (pcr->CurrentPrcb->DpcPending || pcr->CurrentPrcb->DispatchPending) &&
        KiInterruptsEnabled())
        KiDispatchPendingWork();
    if (irql == PASSIVE_LEVEL && KiInterruptsEnabled() &&
        !KeGetCurrentPrcb()->DispatcherDepth) {
      PKTHREAD thread = KiCurrentThread();
      if (thread && KiHasDeliverableKernelApc(thread)) {
#ifdef __x86_64__
        /* the apcs lower the level too, and must not let go of the lock. */
        BOOLEAN kept = KiForeignTakeKept();
        KiDeliverApcs(KernelMode, nullptr);
        KiForeignGiveKept(kept);
#else
        KiDeliverApcs(KernelMode, nullptr);
#endif
      }
    }
#ifdef __x86_64__
    if (irql < DISPATCH_LEVEL)
        KiForeignLowerIrql();
#endif
}

/* spin locks: the kernel lock already excludes other processors, raising irql covers this one. */
KIRQL NTAPI KeAcquireSpinLockRaiseToDpc(PKSPIN_LOCK lock)
{
    KIRQL old = KfRaiseIrql(DISPATCH_LEVEL);
    *lock = 1;
    return old;
}

void NTAPI KeReleaseSpinLock(PKSPIN_LOCK lock, KIRQL irql)
{
    *lock = 0;
    KeLowerIrql(irql);
}

void NTAPI KeAcquireSpinLockAtDpcLevel(PKSPIN_LOCK lock)
{
    *lock = 1;
}

void NTAPI KeReleaseSpinLockFromDpcLevel(PKSPIN_LOCK lock)
{
    *lock = 0;
}

#define SYNCH_LEVEL 12

KIRQL NTAPI KeAcquireSpinLockRaiseToSynch(PKSPIN_LOCK lock)
{
    KIRQL old = KfRaiseIrql(SYNCH_LEVEL);
    *lock = 1;
    return old;
}

/* a dpc runs at dispatch level already, but the routines stay callable from below it. */
KIRQL NTAPI KeAcquireSpinLockForDpc(PKSPIN_LOCK lock)
{
    KIRQL old = KiCurrentIrql() < DISPATCH_LEVEL ? KfRaiseIrql(DISPATCH_LEVEL) : DISPATCH_LEVEL;
    *lock = 1;
    return old;
}

void NTAPI KeReleaseSpinLockForDpc(PKSPIN_LOCK lock, KIRQL irql)
{
    KeReleaseSpinLock(lock, irql);
}

BOOLEAN FASTCALL KeTryToAcquireSpinLockAtDpcLevel(PKSPIN_LOCK lock)
{
    KSPIN_LOCK expected = 0;
    return __atomic_compare_exchange_n(lock, &expected, 1, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

BOOLEAN FASTCALL KeTestSpinLock(PKSPIN_LOCK lock)
{
    return *lock == 0;
}

/*
 * the locks windows points every processor's lock queue at, KSPIN_LOCK_QUEUE_NUMBER for KeAcquireQueuedSpinLock.
 * the other numbers have no lock on windows either.
 */
typedef struct __attribute__((aligned(64))) _KI_QUEUED_LOCK {
  KSPIN_LOCK Lock;
} KI_QUEUED_LOCK;

static KI_QUEUED_LOCK g_queued_locks[LockQueueMaximumLock];
static KI_QUEUED_LOCK *g_queued_locks_ptr = g_queued_locks;

void KiAdoptQueuedLocks(void)
{
  if (g_queued_locks_ptr != g_queued_locks)
    return;
  KI_QUEUED_LOCK *pool = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(g_queued_locks), KI_TAG('K', 'q', 'L', 'k'));
  if (!pool)
    return;
  memcpy(pool, g_queued_locks, sizeof(g_queued_locks));
  g_queued_locks_ptr = pool;
}

void KiAdoptQueuedLocksTo(PVOID backing, SIZE_T size)
{
  if (!backing || size < sizeof(g_queued_locks)) {
    return;
  }
  KI_QUEUED_LOCK *dst = (KI_QUEUED_LOCK *)backing;
  memcpy(dst, g_queued_locks_ptr, sizeof(g_queued_locks));
  g_queued_locks_ptr = dst;
  for (ULONG i = 0; i < MAXIMUM_PROCESSORS; i++) {
    PKPRCB prcb = KiProcessorBlock[i];
    if (prcb) {
      KiInitializeLockQueue(prcb->LockQueue);
    }
  }
  KiInitializeLockQueue(KeGetPcr()->Prcb.LockQueue);
}

void KiInitializeLockQueue(PKSPIN_LOCK_QUEUE queue)
{
    static const UCHAR numbers[] = {
        LockQueueVacbLock,       LockQueueMasterLock,       LockQueueNonPagedPoolLock, LockQueueIoCancelLock,
        LockQueueIoVpbLock,      LockQueueIoDatabaseLock,   LockQueueIoCompletionLock, LockQueueNtfsStructLock,
        LockQueueAfdWorkQueueLock, LockQueueBcbLock,
    };
    memset(queue, 0, sizeof(KSPIN_LOCK_QUEUE) * LockQueueMaximumLock);
    for (ULONG i = 0; i < RTL_NUMBER_OF(numbers); i++)
        queue[numbers[i]].Lock = &g_queued_locks_ptr[numbers[i]].Lock;
}

/* the lock word holds the last queue entry as on windows, which the kernel lock keeps from ever being contended. */
static void queue_acquire(PKSPIN_LOCK_QUEUE entry)
{
    entry->Next = nullptr;
    *entry->Lock = (KSPIN_LOCK)entry;
}

static void queue_release(PKSPIN_LOCK_QUEUE entry)
{
    *entry->Lock = 0;
    entry->Next = nullptr;
}

#ifdef __x86_64__
static PKSPIN_LOCK_QUEUE numbered(ULONG number)
{
    return &KeGetPcr()->LockArray[number];
}
#else
static KSPIN_LOCK_QUEUE g_lock_queue[LockQueueMaximumLock];

static PKSPIN_LOCK_QUEUE numbered(ULONG number)
{
    if (!g_lock_queue[LockQueueMasterLock].Lock)
        KiInitializeLockQueue(g_lock_queue);
    return &g_lock_queue[number];
}
#endif

KIRQL FASTCALL KeAcquireQueuedSpinLock(ULONG number)
{
    KIRQL old = KfRaiseIrql(DISPATCH_LEVEL);
    queue_acquire(numbered(number));
    return old;
}

KIRQL FASTCALL KeAcquireQueuedSpinLockRaiseToSynch(ULONG number)
{
    KIRQL old = KfRaiseIrql(SYNCH_LEVEL);
    queue_acquire(numbered(number));
    return old;
}

void FASTCALL KeReleaseQueuedSpinLock(ULONG number, KIRQL irql)
{
    queue_release(numbered(number));
    KeLowerIrql(irql);
}

static LOGICAL try_numbered(ULONG number, KIRQL level, PKIRQL old)
{
    KIRQL irql = KfRaiseIrql(level);
    PKSPIN_LOCK_QUEUE entry = numbered(number);
    if (*entry->Lock) {
        KeLowerIrql(irql);
        return FALSE;
    }
    queue_acquire(entry);
    *old = irql;
    return TRUE;
}

LOGICAL FASTCALL KeTryToAcquireQueuedSpinLock(ULONG number, PKIRQL old)
{
    return try_numbered(number, DISPATCH_LEVEL, old);
}

LOGICAL FASTCALL KeTryToAcquireQueuedSpinLockRaiseToSynch(ULONG number, PKIRQL old)
{
    return try_numbered(number, SYNCH_LEVEL, old);
}

void FASTCALL KeAcquireInStackQueuedSpinLock(PKSPIN_LOCK lock, PKLOCK_QUEUE_HANDLE handle)
{
    handle->OldIrql = KfRaiseIrql(DISPATCH_LEVEL);
    handle->LockQueue.Lock = lock;
    queue_acquire(&handle->LockQueue);
}

void FASTCALL KeAcquireInStackQueuedSpinLockRaiseToSynch(PKSPIN_LOCK lock, PKLOCK_QUEUE_HANDLE handle)
{
    handle->OldIrql = KfRaiseIrql(SYNCH_LEVEL);
    handle->LockQueue.Lock = lock;
    queue_acquire(&handle->LockQueue);
}

void FASTCALL KeAcquireInStackQueuedSpinLockAtDpcLevel(PKSPIN_LOCK lock, PKLOCK_QUEUE_HANDLE handle)
{
    handle->LockQueue.Lock = lock;
    queue_acquire(&handle->LockQueue);
}

void NTAPI KeAcquireInStackQueuedSpinLockForDpc(PKSPIN_LOCK lock, PKLOCK_QUEUE_HANDLE handle)
{
    handle->OldIrql = KiCurrentIrql() < DISPATCH_LEVEL ? KfRaiseIrql(DISPATCH_LEVEL) : DISPATCH_LEVEL;
    handle->LockQueue.Lock = lock;
    queue_acquire(&handle->LockQueue);
}

void FASTCALL KeReleaseInStackQueuedSpinLock(PKLOCK_QUEUE_HANDLE handle)
{
    queue_release(&handle->LockQueue);
    KeLowerIrql(handle->OldIrql);
}

void FASTCALL KeReleaseInStackQueuedSpinLockFromDpcLevel(PKLOCK_QUEUE_HANDLE handle)
{
    queue_release(&handle->LockQueue);
}

void NTAPI KeReleaseInStackQueuedSpinLockForDpc(PKLOCK_QUEUE_HANDLE handle)
{
    KeReleaseInStackQueuedSpinLock(handle);
}

/* EX_SPIN_LOCK: the top bit for the exclusive owner, the shared owners counted below it. */
#define EX_SPIN_EXCLUSIVE 0x80000000u

static BOOLEAN ex_try_shared(volatile LONG *lock)
{
    LONG v = __atomic_load_n(lock, __ATOMIC_RELAXED);
    for (;;) {
        if (v & EX_SPIN_EXCLUSIVE)
            return FALSE;
        if (__atomic_compare_exchange_n(lock, &v, v + 1, TRUE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return TRUE;
    }
}

static BOOLEAN ex_try_exclusive(volatile LONG *lock)
{
    LONG expected = 0;
    return __atomic_compare_exchange_n(lock, &expected, (LONG)EX_SPIN_EXCLUSIVE, FALSE, __ATOMIC_ACQUIRE,
                                       __ATOMIC_RELAXED);
}

static void ex_wait(volatile LONG *lock, BOOLEAN (*take)(volatile LONG *))
{
    while (!take(lock))
        KiPause();
}

KIRQL NTAPI ExAcquireSpinLockShared(volatile LONG *lock)
{
    KIRQL old = KfRaiseIrql(DISPATCH_LEVEL);
    ex_wait(lock, ex_try_shared);
    return old;
}

void NTAPI ExAcquireSpinLockSharedAtDpcLevel(volatile LONG *lock)
{
    ex_wait(lock, ex_try_shared);
}

KIRQL NTAPI ExAcquireSpinLockExclusive(volatile LONG *lock)
{
    KIRQL old = KfRaiseIrql(DISPATCH_LEVEL);
    ex_wait(lock, ex_try_exclusive);
    return old;
}

void NTAPI ExAcquireSpinLockExclusiveAtDpcLevel(volatile LONG *lock)
{
    ex_wait(lock, ex_try_exclusive);
}

LOGICAL NTAPI ExTryAcquireSpinLockSharedAtDpcLevel(volatile LONG *lock)
{
    return ex_try_shared(lock);
}

LOGICAL NTAPI ExTryAcquireSpinLockExclusiveAtDpcLevel(volatile LONG *lock)
{
    return ex_try_exclusive(lock);
}

void NTAPI ExReleaseSpinLockSharedFromDpcLevel(volatile LONG *lock)
{
    __atomic_fetch_sub(lock, 1, __ATOMIC_RELEASE);
}

void NTAPI ExReleaseSpinLockShared(volatile LONG *lock, KIRQL irql)
{
    __atomic_fetch_sub(lock, 1, __ATOMIC_RELEASE);
    KeLowerIrql(irql);
}

void NTAPI ExReleaseSpinLockExclusiveFromDpcLevel(volatile LONG *lock)
{
    __atomic_store_n(lock, 0, __ATOMIC_RELEASE);
}

void NTAPI ExReleaseSpinLockExclusive(volatile LONG *lock, KIRQL irql)
{
    __atomic_store_n(lock, 0, __ATOMIC_RELEASE);
    KeLowerIrql(irql);
}

/* only the one shared owner can become the exclusive one. */
LOGICAL NTAPI ExTryConvertSharedSpinLockExclusive(volatile LONG *lock)
{
    LONG expected = 1;
    return __atomic_compare_exchange_n(lock, &expected, (LONG)EX_SPIN_EXCLUSIVE, FALSE, __ATOMIC_ACQ_REL,
                                       __ATOMIC_RELAXED);
}

void NTAPI KeEnterCriticalRegion(void)
{
    KiCurrentThread()->KernelApcDisable--;
}

/*
 * the apcs a region held back come as it is left. above passive level they
 * stay pending, as on windows, and KeLowerIrql delivers them.
 */
static void deliver_held_apcs(PKTHREAD thread)
{
    if (!KiHasDeliverableKernelApc(thread) || !KiInterruptsEnabled())
        return;
    ULONG64 s = KiDisableInterrupts();
    BOOLEAN now = KeGetPcr()->Irql == PASSIVE_LEVEL && !KiDispatcherLockHeld();
    KiRestoreInterrupts(s);
    if (now)
        KiDeliverApcs(KernelMode, nullptr);
}

void NTAPI KeLeaveCriticalRegion(void)
{
    PKTHREAD t = KiCurrentThread();
    if (++t->KernelApcDisable == 0 && t->KernelApcPending)
        deliver_held_apcs(t);
}

void NTAPI KeEnterGuardedRegion(void)
{
    KiCurrentThread()->SpecialApcDisable--;
}

void NTAPI KeLeaveGuardedRegion(void)
{
    PKTHREAD t = KiCurrentThread();
    if (++t->SpecialApcDisable == 0 && t->KernelApcPending)
        deliver_held_apcs(t);
}

/*
 * fast mutexes are a count backed by a synchronization event. the owner is at
 * apc level, which keeps every kernel apc away, and OldIrql is the level it
 * came from. guarded mutexes are the same thing, as in windows 11.
 *
 * the count is the one of windows: a bit while the mutex is free, a bit while
 * a waiter that was woken has not run yet, and the waiters. a woken waiter
 * gets the mutex only when nobody was faster. handed to a thread that still
 * sleeps, it would make everybody wait for that one, and so on for good.
 */
#define MUTEX_FREE 1
#define MUTEX_WOKEN 2
#define MUTEX_WAITER 4

void NTAPI ExInitializeFastMutex(PFAST_MUTEX mutex)
{
    mutex->Count = MUTEX_FREE;
    mutex->Owner = nullptr;
    mutex->Contention = 0;
    KeInitializeEvent(&mutex->Event, SynchronizationEvent, FALSE);
}

/* the mutex when it is free, nothing when it is not. */
static BOOLEAN try_fast_mutex(PFAST_MUTEX mutex)
{
  if (!(__atomic_fetch_and(&mutex->Count, ~MUTEX_FREE, __ATOMIC_ACQUIRE) &
        MUTEX_FREE))
    return FALSE;

  mutex->Owner = KiCurrentThread();
  return TRUE;
}

static void wait_for_fast_mutex(PFAST_MUTEX mutex)
{
  LONG taken = MUTEX_FREE, waits = MUTEX_WAITER;
  LONG count = __atomic_load_n(&mutex->Count, __ATOMIC_RELAXED);

  mutex->Contention++;
  for (;;) {
    BOOLEAN free = (count & MUTEX_FREE) != 0;
    LONG next = free ? count - taken : count + waits;
    if (!__atomic_compare_exchange_n(&mutex->Count, &count, next, FALSE,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
      continue;
    if (free)
      return;

    KeWaitForSingleObject(&mutex->Event, WrFastMutex, KernelMode, FALSE,
                          nullptr);
    /* the release took this one off the waiters and marked it as woken. */
    taken = MUTEX_FREE + MUTEX_WOKEN;
    waits = MUTEX_WAITER - MUTEX_WOKEN;
    count = __atomic_load_n(&mutex->Count, __ATOMIC_RELAXED);
  }
}

void FASTCALL ExAcquireFastMutexUnsafe(PFAST_MUTEX mutex)
{
  PKTHREAD self = KiCurrentThread();
  if (mutex->Owner == self)
    KeBugCheckEx(0x000000E5, (ULONG_PTR)mutex, 0, 0, 0); /* recursive. */

  if (!try_fast_mutex(mutex)) {
    wait_for_fast_mutex(mutex);
    mutex->Owner = self;
  }
}

void FASTCALL ExReleaseFastMutexUnsafe(PFAST_MUTEX mutex)
{
  LONG count = 0, next = MUTEX_FREE;

  mutex->Owner = nullptr;
  while (!__atomic_compare_exchange_n(&mutex->Count, &count, next, FALSE,
                                      __ATOMIC_RELEASE, __ATOMIC_RELAXED))
    next = count & MUTEX_WOKEN || count < MUTEX_WAITER ? count + MUTEX_FREE :
      count + MUTEX_FREE + MUTEX_WOKEN - MUTEX_WAITER;

  if (count >= MUTEX_WAITER && !(count & MUTEX_WOKEN))
    KeSetEvent(&mutex->Event, 0, FALSE);
}

/* mime's own code also takes free mutexes at dispatch level, which stays. */
static KIRQL raise_to_apc_level(void)
{
    KIRQL old = KiCurrentIrql();
    return old < APC_LEVEL ? KfRaiseIrql(APC_LEVEL) : old;
}

BOOLEAN FASTCALL ExTryToAcquireFastMutex(PFAST_MUTEX mutex)
{
    KIRQL old = raise_to_apc_level();
    if (try_fast_mutex(mutex)) {
        mutex->OldIrql = old;
        return TRUE;
    }
    if (old < APC_LEVEL)
        KeLowerIrql(old);
    return FALSE;
}

BOOLEAN NTAPI KeTryToAcquireGuardedMutex(PKGUARDED_MUTEX mutex)
{
    return ExTryToAcquireFastMutex(mutex);
}

void FASTCALL ExAcquireFastMutex(PFAST_MUTEX mutex)
{
    KIRQL old = raise_to_apc_level();
    ExAcquireFastMutexUnsafe(mutex);
    mutex->OldIrql = old;
}

void FASTCALL ExReleaseFastMutex(PFAST_MUTEX mutex)
{
    /* the next owner writes its own level once the mutex is let go. */
    KIRQL old = (KIRQL)mutex->OldIrql;
    ExReleaseFastMutexUnsafe(mutex);
    if (old < APC_LEVEL)
        KeLowerIrql(old);
}

void NTAPI KeInitializeGuardedMutex(PKGUARDED_MUTEX mutex)
{
    ExInitializeFastMutex(mutex);
}

void NTAPI KeAcquireGuardedMutex(PKGUARDED_MUTEX mutex)
{
    ExAcquireFastMutex(mutex);
}

void NTAPI KeReleaseGuardedMutex(PKGUARDED_MUTEX mutex)
{
    ExReleaseFastMutex(mutex);
}

/* push locks, and eresources, which are only taken exclusive for now. */
void NTAPI ExInitializePushLock(PEX_PUSH_LOCK lock)
{
    lock->Value = 0;
}

/*
 * a push lock as windows lays one out: bit 0 locked, the count of shared owners from bit 4, so a lock held shared is
 * 0x11 and up. waiters poll, which windows does not; nothing outside these calls reads the word.
 */
#define PUSH_LOCK_LOCKED 1
#define PUSH_LOCK_SHARE 0x10

static void push_lock_pause(void)
{
    if (KiCurrentIrql() < DISPATCH_LEVEL) {
        LARGE_INTEGER t = {.QuadPart = -10000};
        KeDelayExecutionThread(KernelMode, FALSE, &t);
    } else {
        KiPause();
    }
}

void FASTCALL ExfAcquirePushLockExclusive(PEX_PUSH_LOCK lock)
{
    ULONG_PTR expected = 0;
    while (!__atomic_compare_exchange_n(&lock->Value, &expected, PUSH_LOCK_LOCKED, FALSE, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED)) {
        expected = 0;
        push_lock_pause();
    }
}

void FASTCALL ExfReleasePushLockExclusive(PEX_PUSH_LOCK lock)
{
    __atomic_store_n(&lock->Value, 0, __ATOMIC_RELEASE);
}

void FASTCALL ExfAcquirePushLockShared(PEX_PUSH_LOCK lock)
{
    ULONG_PTR v = __atomic_load_n(&lock->Value, __ATOMIC_RELAXED);
    for (;;) {
        /* free, or held by readers only. */
        if (v == 0 || (v & PUSH_LOCK_LOCKED && v >= PUSH_LOCK_SHARE)) {
            ULONG_PTR next = v ? v + PUSH_LOCK_SHARE : PUSH_LOCK_SHARE | PUSH_LOCK_LOCKED;
            if (__atomic_compare_exchange_n(&lock->Value, &v, next, TRUE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                return;
            continue;
        }
        push_lock_pause();
        v = __atomic_load_n(&lock->Value, __ATOMIC_RELAXED);
    }
}

BOOLEAN NTAPI ExTryAcquirePushLockExclusiveEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    (void)flags;
    ULONG_PTR expected = 0;
    return __atomic_compare_exchange_n(&lock->Value, &expected, PUSH_LOCK_LOCKED, FALSE, __ATOMIC_ACQUIRE,
                                       __ATOMIC_RELAXED);
}

BOOLEAN NTAPI ExTryAcquirePushLockSharedEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    (void)flags;
    ULONG_PTR v = __atomic_load_n(&lock->Value, __ATOMIC_RELAXED);
    while (v == 0 || (v & PUSH_LOCK_LOCKED && v >= PUSH_LOCK_SHARE)) {
        ULONG_PTR next = v ? v + PUSH_LOCK_SHARE : PUSH_LOCK_SHARE | PUSH_LOCK_LOCKED;
        if (__atomic_compare_exchange_n(&lock->Value, &v, next, TRUE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return TRUE;
    }
    return FALSE;
}

void FASTCALL ExfReleasePushLockShared(PEX_PUSH_LOCK lock)
{
    ULONG_PTR v = __atomic_load_n(&lock->Value, __ATOMIC_RELAXED);
    for (;;) {
        ULONG_PTR next = v - PUSH_LOCK_SHARE;
        if (next < PUSH_LOCK_SHARE)
            next = 0;
        if (__atomic_compare_exchange_n(&lock->Value, &v, next, TRUE, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
            return;
    }
}

void FASTCALL ExfReleasePushLock(PEX_PUSH_LOCK lock)
{
    if (__atomic_load_n(&lock->Value, __ATOMIC_RELAXED) >= PUSH_LOCK_SHARE)
        ExfReleasePushLockShared(lock);
    else
        ExfReleasePushLockExclusive(lock);
}

/* the Ex forms of the wdk, whose flags say only whether the caller left the critical region to them. */
void NTAPI ExAcquirePushLockExclusiveEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    (void)flags;
    ExfAcquirePushLockExclusive(lock);
}

void NTAPI ExReleasePushLockExclusiveEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    (void)flags;
    ExfReleasePushLockExclusive(lock);
}

void NTAPI ExAcquirePushLockSharedEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    (void)flags;
    ExfAcquirePushLockShared(lock);
}

void NTAPI ExReleasePushLockSharedEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    (void)flags;
    ExfReleasePushLockShared(lock);
}

void NTAPI ExReleasePushLockEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    (void)flags;
    ExfReleasePushLock(lock);
}

LOGICAL FASTCALL KeTryToAcquireInStackQueuedSpinLockAtDpcLevel(PKSPIN_LOCK lock, PKLOCK_QUEUE_HANDLE handle)
{
    handle->LockQueue.Next = nullptr;
    handle->LockQueue.Lock = lock;
    if (*lock)
        return FALSE;
    queue_acquire(&handle->LockQueue);
    return TRUE;
}

void FASTCALL KeAcquireGuardedMutexUnsafe(PFAST_MUTEX mutex)
{
    ExAcquireFastMutexUnsafe(mutex);
}

void FASTCALL KeReleaseGuardedMutexUnsafe(PFAST_MUTEX mutex)
{
    ExReleaseFastMutexUnsafe(mutex);
}
