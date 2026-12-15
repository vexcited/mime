#include "misc.h"

#ifndef STATUS_INVALID_PARAMETER_2
#define STATUS_INVALID_PARAMETER_2 ((NTSTATUS)0xC00000F0L)
#endif
#ifndef STATUS_INVALID_PARAMETER_3
#define STATUS_INVALID_PARAMETER_3 ((NTSTATUS)0xC00000F1L)
#endif
#ifndef STATUS_INVALID_OWNER
#define STATUS_INVALID_OWNER ((NTSTATUS)0xC000005AL)
#endif

/* ------------------------------------------------------------------ run once */

/*
 * the low two bits of RTL_RUN_ONCE are its state: 0 not started, 1 a synchronous initialization runs, 2 done with the
 * context above, 3 asynchronous initializations run. while 1, the rest is the list of waiters, records on their
 * stacks pushed with a cas, which the completion walks and wakes.
 */
#define RUN_ONCE_IDLE 0
#define RUN_ONCE_BUSY 1
#define RUN_ONCE_DONE 2
#define RUN_ONCE_ASYNC 3
#define RUN_ONCE_STATE 3ull
#define RUN_ONCE_WOKEN 4

typedef struct RUN_ONCE_WAITER {
    alignas(16) struct RUN_ONCE_WAITER *Next;
    ULONG_PTR Reserved[2];
    PKTHREAD Thread;
    ULONG Spare;
    volatile LONG Flags;
} RUN_ONCE_WAITER;

static ULONG_PTR run_once_wait(ULONG_PTR value, PRTL_RUN_ONCE once)
{
    RUN_ONCE_WAITER waiter = {};
    waiter.Thread = KiCurrentThread();
    for (;;) {
        waiter.Next = (RUN_ONCE_WAITER *)(value & ~RUN_ONCE_STATE);
        ULONG_PTR seen = value;
        if (__atomic_compare_exchange_n(&once->Value, &seen, (ULONG_PTR)&waiter | RUN_ONCE_BUSY, FALSE,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            break;
        value = seen;
        if ((value & RUN_ONCE_STATE) != RUN_ONCE_BUSY)
            return value;
    }
    do {
        KeWaitForSingleObject(&waiter.Thread->AlertByIdEvent, Executive, KernelMode, FALSE, nullptr);
        value = __atomic_load_n(&once->Value, __ATOMIC_ACQUIRE);
    } while (!(__atomic_load_n(&waiter.Flags, __ATOMIC_ACQUIRE) & RUN_ONCE_WOKEN));
    return value;
}

void NTAPI RtlRunOnceInitialize(PRTL_RUN_ONCE once)
{
    once->Value = 0;
}

NTSTATUS NTAPI RtlRunOnceBeginInitialize(PRTL_RUN_ONCE once, ULONG flags, PVOID *context)
{
    if ((flags & (flags - 1)) || (flags & ~(RTL_RUN_ONCE_CHECK_ONLY | RTL_RUN_ONCE_ASYNC)))
        return STATUS_INVALID_PARAMETER_2;
    ULONG_PTR value = __atomic_load_n(&once->Value, __ATOMIC_ACQUIRE);
    if ((value & RUN_ONCE_STATE) != RUN_ONCE_DONE) {
        if (flags & RTL_RUN_ONCE_CHECK_ONLY)
            return STATUS_UNSUCCESSFUL;
        BOOLEAN async = (flags & RTL_RUN_ONCE_ASYNC) != 0;
        for (;;) {
            ULONG_PTR state = value & RUN_ONCE_STATE;
            if (state == RUN_ONCE_IDLE) {
                if (__atomic_compare_exchange_n(&once->Value, &value, async ? RUN_ONCE_ASYNC : RUN_ONCE_BUSY, FALSE,
                                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                    return STATUS_PENDING;
                continue;
            }
            if (state == RUN_ONCE_BUSY) {
                if (async)
                    return STATUS_INVALID_PARAMETER_2;
                value = run_once_wait(value, once);
                continue;
            }
            if (state == RUN_ONCE_ASYNC)
                return async ? STATUS_PENDING : STATUS_INVALID_PARAMETER_2;
            break;
        }
    }
    if (context)
        *context = (PVOID)(value & ~RUN_ONCE_STATE);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlRunOnceComplete(PRTL_RUN_ONCE once, ULONG flags, PVOID context)
{
    if ((flags & (flags - 1)) || (flags & ~(RTL_RUN_ONCE_ASYNC | RTL_RUN_ONCE_INIT_FAILED)))
        return STATUS_INVALID_PARAMETER_2;
    BOOLEAN sync = !(flags & RTL_RUN_ONCE_ASYNC), succeeded = !(flags & RTL_RUN_ONCE_INIT_FAILED);
    if (context && (((ULONG_PTR)context & RUN_ONCE_STATE) || !succeeded))
        return STATUS_INVALID_PARAMETER_3;
    ULONG_PTR value = __atomic_load_n(&once->Value, __ATOMIC_ACQUIRE);
    ULONG_PTR next = ((ULONG_PTR)context & ~RUN_ONCE_STATE) | (succeeded ? RUN_ONCE_DONE : RUN_ONCE_IDLE);
    switch (value & RUN_ONCE_STATE) {
    case RUN_ONCE_BUSY: {
        if (!sync)
            return STATUS_INVALID_PARAMETER_2;
        ULONG_PTR old = __atomic_exchange_n(&once->Value, next, __ATOMIC_ACQ_REL);
        if ((old & RUN_ONCE_STATE) != RUN_ONCE_BUSY)
            return STATUS_INVALID_OWNER;
        for (RUN_ONCE_WAITER *waiter = (RUN_ONCE_WAITER *)(old & ~RUN_ONCE_STATE); waiter;) {
            /* the record lives on the stack of its thread, which may leave as soon as the flag is up. */
            RUN_ONCE_WAITER *following = waiter->Next;
            PKTHREAD thread = waiter->Thread;
            __atomic_or_fetch(&waiter->Flags, RUN_ONCE_WOKEN, __ATOMIC_RELEASE);
            KeSetEvent(&thread->AlertByIdEvent, 0, FALSE);
            waiter = following;
        }
        return STATUS_SUCCESS;
    }
    case RUN_ONCE_ASYNC:
        if (sync)
            return STATUS_INVALID_PARAMETER_2;
        return __atomic_compare_exchange_n(&once->Value, &value, next, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)
                       ? STATUS_SUCCESS
                       : STATUS_OBJECT_NAME_COLLISION;
    default:
        return STATUS_UNSUCCESSFUL;
    }
}

NTSTATUS NTAPI RtlRunOnceExecuteOnce(PRTL_RUN_ONCE once, PRTL_RUN_ONCE_INIT_FN function, PVOID parameter,
                                     PVOID *context)
{
    KeEnterCriticalRegion();
    ULONG_PTR value = __atomic_load_n(&once->Value, __ATOMIC_ACQUIRE);
    NTSTATUS status = STATUS_SUCCESS;
    for (;;) {
        ULONG_PTR state = value & RUN_ONCE_STATE;
        if (state == RUN_ONCE_DONE) {
            if (context)
                *context = (PVOID)(value & ~RUN_ONCE_STATE);
            KeLeaveCriticalRegion();
            return STATUS_SUCCESS;
        }
        if (state == RUN_ONCE_ASYNC) {
            KeLeaveCriticalRegion();
            ExRaiseStatus(STATUS_INVALID_PARAMETER_2);
        }
        if (state == RUN_ONCE_BUSY) {
            value = run_once_wait(value, once);
            continue;
        }
        if (__atomic_compare_exchange_n(&once->Value, &value, RUN_ONCE_BUSY, FALSE, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE))
            break;
    }
    NTSTATUS complete;
    if (!function(once, parameter, context)) {
        status = STATUS_UNSUCCESSFUL;
        complete = RtlRunOnceComplete(once, RTL_RUN_ONCE_INIT_FAILED, nullptr);
    } else {
        complete = RtlRunOnceComplete(once, 0, context ? *context : nullptr);
    }
    KeLeaveCriticalRegion();
    if (!NT_SUCCESS(complete))
        ExRaiseStatus(complete);
    return status;
}

/* ------------------------------------------------------------------ stacks */

extern PVOID MiSysImageTranslateAddress(PVOID addr);

/* frames past the skipped ones, starting at the caller's caller; their low halves add up to the hash. */
[[gnu::noinline]] USHORT NTAPI RtlCaptureStackBackTrace(ULONG skip, ULONG count,
                                                        PVOID *frames,
                                                        PULONG hash)
{
  PVOID walked[128];
  if (count > 0xFFFF)
    count = 0xFFFF;
  if (skip > 0xFE)
    return 0;
  ULONG want = skip + count;
  if (want > RTL_NUMBER_OF(walked))
    want = RTL_NUMBER_OF(walked);
  ULONG n = RtlWalkFrameChain(walked, want, 0);
  __asm__ volatile("" ::: "memory");
  if (n <= skip)
    return 0;
  n -= skip;
  ULONG sum = 0;
  for (ULONG i = 0; i < n; i++) {
    PVOID frame = MiSysImageTranslateAddress(walked[skip + i]);
    frames[i] = frame;
    sum += (ULONG)(ULONG_PTR)frame;
  }
  if (hash)
    *hash = sum;
  return (USHORT)n;
}

[[gnu::noinline]] void NTAPI RtlGetCallersAddress(PVOID *caller, PVOID *callers_caller)
{
    PVOID frames[2] = {};
    USHORT n = RtlCaptureStackBackTrace(2, 2, frames, nullptr);
    __asm__ volatile("" ::: "memory");
    *caller = n ? frames[0] : nullptr;
    *callers_caller = n >= 2 ? frames[1] : nullptr;
}

/* ------------------------------------------------------------------ assertions */

#define DPFLTR_DEFAULT_ID 101

/*
 * the message goes to the debug output; windows then prompts in its kernel debugger, which a machine booted
 * without one, as mime's kernel always is, never has, so the caller goes on.
 */
void NTAPI RtlAssert(PVOID failed, PVOID file, ULONG line, PSTR message)
{
    DbgPrintEx(DPFLTR_DEFAULT_ID, 0, "\n*** Assertion failed: %s%s\n***   Source File: %s, line %ld\n\n",
               message ? message : "", (PCSTR)failed, (PCSTR)file, line);
}

typedef struct _RTL_UNEXPECTED_CODEPATH_INFO {
    ULONG Id;
    ULONG Data[2];
} RTL_UNEXPECTED_CODEPATH_INFO;

typedef struct UNEXPECTED_RECORD {
    struct UNEXPECTED_RECORD *Next;
    PVOID Caller;
    RTL_UNEXPECTED_CODEPATH_INFO Info;
} UNEXPECTED_RECORD;

#define UNEXPECTED_RECORDS_MAXIMUM 100

static KSPIN_LOCK g_unexpected_lock;
static PKTHREAD g_unexpected_owner;
static UNEXPECTED_RECORD *g_unexpected_list;
static ULONG g_unexpected_count;

/*
 * windows counts each place a driver reports, at most 100 of them, and once a minute per place sends a telemetry
 * event with a live dump. mime has no telemetry and makes no live dumps, so only the records of the places are kept.
 */
[[gnu::noinline]] NTSTATUS NTAPI RtlLogUnexpectedCodepath(RTL_UNEXPECTED_CODEPATH_INFO *info)
{
    PVOID caller = __builtin_return_address(0);
    PKTHREAD self = KiCurrentThread();
    if (__atomic_load_n(&g_unexpected_owner, __ATOMIC_RELAXED) == self)
        return STATUS_INVALID_PARAMETER;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_unexpected_lock);
    g_unexpected_owner = self;
    UNEXPECTED_RECORD *record = g_unexpected_list;
    while (record && (record->Caller != caller || memcmp(&record->Info, info, sizeof(*info))))
        record = record->Next;
    if (!record) {
        if (g_unexpected_count < UNEXPECTED_RECORDS_MAXIMUM) {
            record = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*record), KI_TAG('U', 'c', 'a', 'p'));
            if (record) {
                record->Caller = caller;
                record->Info = *info;
                record->Next = g_unexpected_list;
                g_unexpected_list = record;
            }
        }
        g_unexpected_count++;
    }
    NTSTATUS status = record ? STATUS_SUCCESS : STATUS_NO_MEMORY;
    g_unexpected_owner = nullptr;
    KeReleaseSpinLock(&g_unexpected_lock, irql);
    return status;
}

/* ------------------------------------------------------------------ random */

/* a fresh number of the kernel's generator, the seed only receives it. */
ULONG NTAPI RtlRandom(PULONG seed)
{
    ULONG value;
    MimeRandomBytes(&value, sizeof(value));
    value &= 0x7FFFFFFF;
    *seed = value;
    return value;
}
