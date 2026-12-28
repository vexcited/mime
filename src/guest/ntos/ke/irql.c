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
    KIRQL old = KiCurrentIrql();
    KIRQL old_sw = pcr->Irql;
    if (irql < old)
        KeBugCheckEx(0x00000009, old, irql, 0, 0); /* IRQL_NOT_GREATER_OR_EQUAL. */
#ifdef __x86_64__
    if (irql >= DISPATCH_LEVEL && old_sw < DISPATCH_LEVEL)
        KiForeignRaiseIrql();
#endif
    KiSetIrql(pcr, irql);
    if (irql > DISPATCH_LEVEL && old_sw <= DISPATCH_LEVEL)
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
    KIRQL old = KiCurrentIrql();
    KIRQL old_sw = pcr->Irql;
    if (irql > old)
        KeBugCheckEx(0x0000000A, old, irql, 0, 0); /* IRQL_NOT_LESS_OR_EQUAL. */
    KiSetIrql(pcr, irql);
    if (old_sw > DISPATCH_LEVEL && irql <= DISPATCH_LEVEL)
        KiRestoreInterrupts(pcr->SavedInterruptState);
    else if (old_sw <= DISPATCH_LEVEL)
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
#ifndef __x86_64__
static KSPIN_LOCK_QUEUE g_lock_queue[LockQueueMaximumLock];
#endif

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
#ifdef __x86_64__
  for (ULONG i = 0; i < MAXIMUM_PROCESSORS; i++) {
    PKPRCB prcb = KiProcessorBlock[i];
    if (prcb) {
      KiInitializeLockQueue(prcb->LockQueue);
    }
  }
  KiInitializeLockQueue(KeGetPcr()->Prcb.LockQueue);
#else
  KiInitializeLockQueue(g_lock_queue);
#endif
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
    BOOLEAN now = KiCurrentIrql() == PASSIVE_LEVEL && !KiDispatcherLockHeld();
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
 * a push lock as windows lays one out: bit 0 locked, bit 1 while threads wait
 * for it, the count of shared owners from bit 4, so a lock held shared is 0x11
 * and up. windows links the waiters into the word, here they stand in a table
 * by the address of the lock. a free lock keeps bit 1 until a woken thread has
 * taken it, and like a fast mutex it goes to whoever comes first.
 */
#define PUSH_LOCK_LOCKED 1
#define PUSH_LOCK_WAITING 2
#define PUSH_LOCK_SHARE 0x10
#define PUSH_WAIT_BUCKETS 64

typedef struct {
  LIST_ENTRY Links;
  PEX_PUSH_LOCK Lock;
  BOOLEAN Shared;
  KEVENT Event;
} PUSH_WAITER;

typedef struct __attribute__((aligned(64))) {
  volatile LONG Lock;
  LIST_ENTRY Waiters;
} PUSH_WAIT_BUCKET;

static PUSH_WAIT_BUCKET g_push_waits[PUSH_WAIT_BUCKETS];

static PUSH_WAIT_BUCKET *lock_push_waits(PEX_PUSH_LOCK lock, PULONG64 state)
{
  ULONG64 hash = ((ULONG_PTR)lock >> 3) * 0x9E3779B97F4A7C15ull;
  PUSH_WAIT_BUCKET *bucket = &g_push_waits[hash >> 58];

  *state = KiDisableInterrupts();
  while (__atomic_exchange_n(&bucket->Lock, 1, __ATOMIC_ACQUIRE))
    KiPause();
  if (!bucket->Waiters.Flink)
    InitializeListHead(&bucket->Waiters);

  return bucket;
}

static void unlock_push_waits(PUSH_WAIT_BUCKET *bucket, ULONG64 state)
{
  __atomic_store_n(&bucket->Lock, 0, __ATOMIC_RELEASE);
  KiRestoreInterrupts(state);
}

/* what the word becomes, 0 when the thread has to wait. */
static ULONG_PTR push_lock_taken(ULONG_PTR value, BOOLEAN shared)
{
  ULONG_PTR held = value & ~(ULONG_PTR)PUSH_LOCK_WAITING;

  if (!held)
    return value | PUSH_LOCK_LOCKED | (shared ? PUSH_LOCK_SHARE : 0);
  return shared && held >= PUSH_LOCK_SHARE ? value + PUSH_LOCK_SHARE : 0;
}

static BOOLEAN try_push_lock(PEX_PUSH_LOCK lock, BOOLEAN shared)
{
  ULONG_PTR value = __atomic_load_n(&lock->Value, __ATOMIC_RELAXED), next;

  while ((next = push_lock_taken(value, shared)) != 0)
    if (__atomic_compare_exchange_n(&lock->Value, &value, next, TRUE,
                                    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
      return TRUE;
  return FALSE;
}

/* FALSE when the lock can be had by now. */
static BOOLEAN join_push_waiters(PUSH_WAITER *waiter, BOOLEAN first)
{
  ULONG64 state;
  PUSH_WAIT_BUCKET *bucket = lock_push_waits(waiter->Lock, &state);
  volatile ULONG_PTR *word = &waiter->Lock->Value;
  ULONG_PTR value = __atomic_load_n(word, __ATOMIC_RELAXED);
  BOOLEAN joined = FALSE;

  while (!joined && !push_lock_taken(value, waiter->Shared))
    joined = value & PUSH_LOCK_WAITING ||
      __atomic_compare_exchange_n(word, &value, value | PUSH_LOCK_WAITING,
                                  TRUE, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
  if (joined && first)
    InsertHeadList(&bucket->Waiters, &waiter->Links);
  else if (joined)
    InsertTailList(&bucket->Waiters, &waiter->Links);
  unlock_push_waits(bucket, state);

  return joined;
}

/*
 * the first waiter, and with a shared one the shared ones right behind it. the
 * lock may be gone by now unless there is a waiter left.
 */
void KiWakePushLock(PEX_PUSH_LOCK lock)
{
  ULONG64 state;
  PUSH_WAIT_BUCKET *bucket = lock_push_waits(lock, &state);
  LIST_ENTRY woken;
  BOOLEAN shared = TRUE;

  InitializeListHead(&woken);
  for (PLIST_ENTRY e = bucket->Waiters.Flink, next; e != &bucket->Waiters;
       e = next) {
    PUSH_WAITER *waiter = CONTAINING_RECORD(e, PUSH_WAITER, Links);
    next = e->Flink;
    if (waiter->Lock != lock)
      continue;
    if (!IsListEmpty(&woken) && !(shared && waiter->Shared)) {
      __atomic_fetch_or(&lock->Value, PUSH_LOCK_WAITING, __ATOMIC_RELAXED);
      break;
    }
    shared = waiter->Shared;
    RemoveEntryList(e);
    InsertTailList(&woken, e);
  }
  unlock_push_waits(bucket, state);

  while (!IsListEmpty(&woken))
    KeSetEvent(&CONTAINING_RECORD(RemoveHeadList(&woken), PUSH_WAITER,
                                  Links)->Event, 0, FALSE);
}

static void acquire_push_lock(PEX_PUSH_LOCK lock, BOOLEAN shared)
{
  if (try_push_lock(lock, shared))
    return;

  if (KiCurrentIrql() >= DISPATCH_LEVEL) {
    while (!try_push_lock(lock, shared))
      KiPause();
    return;
  }

  PUSH_WAITER waiter = {.Lock = lock, .Shared = shared};
  BOOLEAN waited = FALSE;
  KeInitializeEvent(&waiter.Event, SynchronizationEvent, FALSE);
  do {
    if (join_push_waiters(&waiter, waited)) {
      KeWaitForSingleObject(&waiter.Event, WrPushLock, KernelMode, FALSE,
                            nullptr);
      waited = TRUE;
    }
  } while (!try_push_lock(lock, shared));
}

void FASTCALL ExfAcquirePushLockExclusive(PEX_PUSH_LOCK lock)
{
  acquire_push_lock(lock, FALSE);
}

void FASTCALL ExfReleasePushLockExclusive(PEX_PUSH_LOCK lock)
{
  if (__atomic_exchange_n(&lock->Value, 0, __ATOMIC_RELEASE) &
      PUSH_LOCK_WAITING)
    KiWakePushLock(lock);
}

void FASTCALL ExfAcquirePushLockShared(PEX_PUSH_LOCK lock)
{
  acquire_push_lock(lock, TRUE);
}

BOOLEAN NTAPI ExTryAcquirePushLockExclusiveEx(PEX_PUSH_LOCK lock, ULONG flags)
{
  (void)flags;
  return try_push_lock(lock, FALSE);
}

BOOLEAN NTAPI ExTryAcquirePushLockSharedEx(PEX_PUSH_LOCK lock, ULONG flags)
{
  (void)flags;
  return try_push_lock(lock, TRUE);
}

void FASTCALL ExfReleasePushLockShared(PEX_PUSH_LOCK lock)
{
  ULONG_PTR value = __atomic_load_n(&lock->Value, __ATOMIC_RELAXED), next;

  do {
    next = value - PUSH_LOCK_SHARE;
    if (value < 2 * PUSH_LOCK_SHARE)
      next = 0;
  } while (!__atomic_compare_exchange_n(&lock->Value, &value, next, TRUE,
                                        __ATOMIC_RELEASE, __ATOMIC_RELAXED));
  if (!next && value & PUSH_LOCK_WAITING)
    KiWakePushLock(lock);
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
