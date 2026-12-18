#include "../ntos.h"

/*
 * the push lock routines past the plain ones of ke/irql.c: conversion, cache aware locks, and waiting on an address
 * guarded by a push lock. the word of a push lock is 1 when held exclusive and 0x11 when one thread holds it shared.
 */
#define PUSH_LOCK_SHARED_ONE 0x11
#define CACHE_AWARE_SLOTS 32
#define PUSH_LOCK_FLAGS_VALID 7

typedef struct _CACHE_AWARE_PUSH_LOCK {
    PEX_PUSH_LOCK Locks[CACHE_AWARE_SLOTS];
    struct {
        EX_PUSH_LOCK Lock;
        UCHAR Pad[64 - sizeof(EX_PUSH_LOCK)];
    } Storage[CACHE_AWARE_SLOTS];
} CACHE_AWARE_PUSH_LOCK;

static void check_flags(ULONG flags, PVOID lock)
{
    if (flags & ~PUSH_LOCK_FLAGS_VALID)
        KeBugCheckEx(0x152, flags, (ULONG_PTR)lock, 0, 0);
}

/* only the one shared owner may take the lock exclusive in place. */
BOOLEAN NTAPI ExTryConvertPushLockSharedToExclusiveEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    check_flags(flags, lock);
    ULONG_PTR expected = PUSH_LOCK_SHARED_ONE;
    return __atomic_compare_exchange_n(&lock->Value, &expected, 1, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

PVOID NTAPI ExAllocateCacheAwarePushLock(UCHAR flags)
{
    CACHE_AWARE_PUSH_LOCK *lock =
        ExAllocatePool2((flags & 1) ? POOL_FLAG_NON_PAGED : POOL_FLAG_PAGED, sizeof(*lock), KI_TAG('P', 'l', 'c', 'p'));
    if (!lock)
        return nullptr;
    for (ULONG i = 0; i < CACHE_AWARE_SLOTS; i++) {
        ExInitializePushLock(&lock->Storage[i].Lock);
        lock->Locks[i] = &lock->Storage[i].Lock;
    }
    return lock;
}

void NTAPI ExFreeCacheAwarePushLock(PVOID lock)
{
    ExFreePoolWithTag(lock, KI_TAG('P', 'l', 'c', 'p'));
}

void NTAPI ExAcquireCacheAwarePushLockExclusiveEx(PVOID lock, ULONG flags)
{
    CACHE_AWARE_PUSH_LOCK *l = lock;
    for (ULONG i = 0; i < CACHE_AWARE_SLOTS; i++)
        ExfAcquirePushLockExclusive(l->Locks[i]);
}

void NTAPI ExAcquireCacheAwarePushLockExclusive(PVOID lock)
{
    ExAcquireCacheAwarePushLockExclusiveEx(lock, 0);
}

void NTAPI ExReleaseCacheAwarePushLockExclusiveEx(PVOID lock, ULONG flags)
{
    CACHE_AWARE_PUSH_LOCK *l = lock;
    for (ULONG i = CACHE_AWARE_SLOTS; i-- > 0;)
        ExfReleasePushLockExclusive(l->Locks[i]);
}

void NTAPI ExReleaseCacheAwarePushLockExclusive(PVOID lock)
{
    ExReleaseCacheAwarePushLockExclusiveEx(lock, 0);
}

/* the processor's own slot, which the caller hands back to let go. */
PEX_PUSH_LOCK NTAPI ExAcquireCacheAwarePushLockSharedEx(PVOID lock, ULONG flags)
{
    check_flags(flags, lock);
    CACHE_AWARE_PUSH_LOCK *l = lock;
    PEX_PUSH_LOCK slot = l->Locks[KeGetCurrentProcessorNumber() % CACHE_AWARE_SLOTS];
    ExfAcquirePushLockShared(slot);
    return slot;
}

void NTAPI ExReleaseCacheAwarePushLockSharedEx(PEX_PUSH_LOCK slot, ULONG flags)
{
    check_flags(flags, slot);
    ExfReleasePushLockShared(slot);
}

/*
 * waits while the value at the address still equals the one compared with, as WaitOnAddress does for user mode. the
 * waiter looks again each millisecond, the way mime's push locks wait, so an unblock needs no list of waiters.
 */
NTSTATUS NTAPI ExBlockOnAddressPushLock(PEX_PUSH_LOCK lock, PVOID address, PVOID compare, SIZE_T size,
                                        PLARGE_INTEGER timeout)
{
    ULONG64 deadline = 0;
    if (timeout && timeout->QuadPart < 0) {
        deadline = KeQueryInterruptTime() - timeout->QuadPart;
    } else if (timeout) {
        LARGE_INTEGER now;
        KeQuerySystemTime(&now);
        deadline = KeQueryInterruptTime() + (timeout->QuadPart > now.QuadPart ? timeout->QuadPart - now.QuadPart : 0);
    }
    while (!memcmp((const void *)address, compare, size)) {
        if (timeout && KeQueryInterruptTime() >= deadline)
            return STATUS_TIMEOUT;
        LARGE_INTEGER pause = {.QuadPart = -10000};
        KeDelayExecutionThread(KernelMode, FALSE, &pause);
    }
    return STATUS_SUCCESS;
}

void NTAPI ExUnblockOnAddressPushLockEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    check_flags(flags, lock);
}

void FASTCALL ExConvertPushLockExclusiveToShared(PEX_PUSH_LOCK lock)
{
  if (!lock)
    return;
  ULONG_PTR expected = 1;
  __atomic_compare_exchange_n(&lock->Value, &expected, PUSH_LOCK_SHARED_ONE,
                              FALSE, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
}

BOOLEAN FASTCALL ExfTryAcquirePushLockShared(PEX_PUSH_LOCK lock)
{
  if (!lock)
    return FALSE;
  ULONG_PTR cur = __atomic_load_n(&lock->Value, __ATOMIC_RELAXED);
  for (;;) {
    if (cur == 1)
      return FALSE;
    ULONG_PTR next = (cur == 0) ? PUSH_LOCK_SHARED_ONE : (cur + 0x10);
    if (__atomic_compare_exchange_n(&lock->Value, &cur, next, FALSE,
                                    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
      return TRUE;
    }
  }
}

void FASTCALL ExfTryToWakePushLock(PEX_PUSH_LOCK lock)
{
  if (!lock)
    return;
  ULONG_PTR expected = 1;
  __atomic_compare_exchange_n(&lock->Value, &expected, 0, FALSE,
                              __ATOMIC_RELEASE, __ATOMIC_RELAXED);
}

BOOLEAN NTAPI ExTryAcquireCacheAwarePushLockExclusiveEx(PVOID lock,
                                                        ULONG flags)
{
  check_flags(flags, lock);
  if (!lock)
    return FALSE;
  CACHE_AWARE_PUSH_LOCK *l = lock;
  for (ULONG i = 0; i < CACHE_AWARE_SLOTS; i++) {
    ULONG_PTR expected = 0;
    if (!__atomic_compare_exchange_n(&l->Locks[i]->Value, &expected, 1, FALSE,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
      while (i-- > 0)
        ExfReleasePushLockExclusive(l->Locks[i]);
      return FALSE;
    }
  }
  return TRUE;
}

PEX_PUSH_LOCK NTAPI ExTryAcquireCacheAwarePushLockSharedEx(PVOID lock,
                                                           ULONG flags)
{
  check_flags(flags, lock);
  if (!lock)
    return nullptr;
  CACHE_AWARE_PUSH_LOCK *l = lock;
  PEX_PUSH_LOCK slot =
      l->Locks[KeGetCurrentProcessorNumber() % CACHE_AWARE_SLOTS];
  if (!ExfTryAcquirePushLockShared(slot))
    return nullptr;
  return slot;
}

void FASTCALL ExBlockPushLock(PEX_PUSH_LOCK lock, PVOID wait_block)
{
  if (!lock || !wait_block)
    return;
  *(PVOID *)wait_block = (PVOID)__atomic_exchange_n(
      &lock->Value, (ULONG_PTR)wait_block, __ATOMIC_ACQ_REL);
}

NTSTATUS FASTCALL ExTimedWaitForUnblockPushLock(PEX_PUSH_LOCK lock,
                                                PVOID wait_block,
                                                PLARGE_INTEGER timeout)
{
  if (!lock || !wait_block)
    return STATUS_INVALID_PARAMETER;
  ULONG64 deadline = 0;
  if (timeout && timeout->QuadPart < 0) {
    deadline = KeQueryInterruptTime() - (ULONG64)timeout->QuadPart;
  }
  else if (timeout) {
    LARGE_INTEGER now;
    KeQuerySystemTime(&now);
    ULONG64 rem = timeout->QuadPart > now.QuadPart
                      ? (ULONG64)(timeout->QuadPart - now.QuadPart)
                      : 0;
    deadline = KeQueryInterruptTime() + rem;
  }
  while (__atomic_load_n(&lock->Value, __ATOMIC_ACQUIRE) != 0) {
    if (timeout && KeQueryInterruptTime() >= deadline)
      return STATUS_TIMEOUT;
    LARGE_INTEGER pause = {.QuadPart = -10000};
    KeDelayExecutionThread(KernelMode, FALSE, &pause);
  }
  return STATUS_SUCCESS;
}

NTSTATUS FASTCALL ExWaitForUnblockPushLock(PEX_PUSH_LOCK lock, PVOID wait_block)
{
  return ExTimedWaitForUnblockPushLock(lock, wait_block, nullptr);
}
