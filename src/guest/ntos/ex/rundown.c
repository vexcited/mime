#include "../ntos.h"

/*
 * EX_RUNDOWN_REF as the wdk lays it out: references count by 2, bit 0 says the rundown began. the waiter polls for
 * the last release instead of the wait block windows keeps in the word, which no driver reads.
 */
typedef struct _EX_RUNDOWN_REF {
    ULONG_PTR Count;
} EX_RUNDOWN_REF, *PEX_RUNDOWN_REF;

#define RUNDOWN_ACTIVE 1
#define RUNDOWN_INC 2

static void pause_briefly(void)
{
    if (KiCurrentIrql() < DISPATCH_LEVEL) {
        LARGE_INTEGER t = {.QuadPart = -10000};
        KeDelayExecutionThread(KernelMode, FALSE, &t);
    } else {
        KiPause();
    }
}

void NTAPI ExInitializeRundownProtection(PEX_RUNDOWN_REF ref)
{
    ref->Count = 0;
}

void NTAPI ExReInitializeRundownProtection(PEX_RUNDOWN_REF ref)
{
    __atomic_store_n(&ref->Count, 0, __ATOMIC_RELEASE);
}

BOOLEAN FASTCALL ExAcquireRundownProtectionEx(PEX_RUNDOWN_REF ref, ULONG count)
{
    ULONG_PTR v = __atomic_load_n(&ref->Count, __ATOMIC_RELAXED);
    for (;;) {
        if (v & RUNDOWN_ACTIVE)
            return FALSE;
        if (__atomic_compare_exchange_n(&ref->Count, &v, v + (ULONG_PTR)count * RUNDOWN_INC, TRUE, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED))
            return TRUE;
    }
}

BOOLEAN FASTCALL ExAcquireRundownProtection(PEX_RUNDOWN_REF ref)
{
    return ExAcquireRundownProtectionEx(ref, 1);
}

void FASTCALL ExReleaseRundownProtectionEx(PEX_RUNDOWN_REF ref, ULONG count)
{
    __atomic_fetch_sub(&ref->Count, (ULONG_PTR)count * RUNDOWN_INC, __ATOMIC_RELEASE);
}

void FASTCALL ExReleaseRundownProtection(PEX_RUNDOWN_REF ref)
{
    ExReleaseRundownProtectionEx(ref, 1);
}

/* no new reference is given from here on, and the call returns once the last one is let go. */
void FASTCALL ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF ref)
{
    __atomic_fetch_or(&ref->Count, RUNDOWN_ACTIVE, __ATOMIC_ACQ_REL);
    while (__atomic_load_n(&ref->Count, __ATOMIC_ACQUIRE) != RUNDOWN_ACTIVE)
        pause_briefly();
}

void FASTCALL ExRundownCompleted(PEX_RUNDOWN_REF ref)
{
    __atomic_store_n(&ref->Count, RUNDOWN_ACTIVE, __ATOMIC_RELEASE);
}

/* the cache aware kind is one reference block here, which the wdk keeps opaque behind its pointer. */
typedef struct _EX_RUNDOWN_REF_CACHE_AWARE {
    EX_RUNDOWN_REF Ref;
    ULONG Owned;
} EX_RUNDOWN_REF_CACHE_AWARE, *PEX_RUNDOWN_REF_CACHE_AWARE;

PEX_RUNDOWN_REF_CACHE_AWARE NTAPI ExAllocateCacheAwareRundownProtection(POOL_TYPE pool, ULONG tag)
{
    PEX_RUNDOWN_REF_CACHE_AWARE ref = ExAllocatePoolWithTag(pool, sizeof(*ref), tag);
    if (ref) {
        ref->Ref.Count = 0;
        ref->Owned = 1;
    }
    return ref;
}

SIZE_T NTAPI ExSizeOfRundownProtectionCacheAware(void)
{
  ULONG cpus = KeNumberProcessors ? (ULONG)KeNumberProcessors : 1u;
  return sizeof(EX_RUNDOWN_REF_CACHE_AWARE) + (SIZE_T)cpus * 64u;
}

void NTAPI ExInitializeRundownProtectionCacheAware(PEX_RUNDOWN_REF_CACHE_AWARE ref, SIZE_T size)
{
    (void)size;
    ref->Ref.Count = 0;
    ref->Owned = 0;
}

void NTAPI ExInitializeRundownProtectionCacheAwareEx(
    PEX_RUNDOWN_REF_CACHE_AWARE ref, SIZE_T size, ULONG flags)
{
  (void)flags;
  if (!ref || size < sizeof(EX_RUNDOWN_REF_CACHE_AWARE))
    return;
  ref->Ref.Count = 0;
  ref->Owned = 0;
}

void NTAPI ExCleanupRundownProtectionCacheAware(PEX_RUNDOWN_REF_CACHE_AWARE ref)
{
  if (!ref)
    return;
  __atomic_store_n(&ref->Ref.Count, RUNDOWN_ACTIVE, __ATOMIC_RELEASE);
}

void NTAPI ExFreeCacheAwareRundownProtection(PEX_RUNDOWN_REF_CACHE_AWARE ref)
{
    if (ref && ref->Owned)
        ExFreePool(ref);
}

BOOLEAN FASTCALL ExAcquireRundownProtectionCacheAware(PEX_RUNDOWN_REF_CACHE_AWARE ref)
{
    return ExAcquireRundownProtectionEx(&ref->Ref, 1);
}

BOOLEAN FASTCALL ExAcquireRundownProtectionCacheAwareEx(PEX_RUNDOWN_REF_CACHE_AWARE ref, ULONG count)
{
    return ExAcquireRundownProtectionEx(&ref->Ref, count);
}

void FASTCALL ExReleaseRundownProtectionCacheAware(PEX_RUNDOWN_REF_CACHE_AWARE ref)
{
    ExReleaseRundownProtectionEx(&ref->Ref, 1);
}

void FASTCALL ExReleaseRundownProtectionCacheAwareEx(PEX_RUNDOWN_REF_CACHE_AWARE ref, ULONG count)
{
    ExReleaseRundownProtectionEx(&ref->Ref, count);
}

void FASTCALL ExWaitForRundownProtectionReleaseCacheAware(PEX_RUNDOWN_REF_CACHE_AWARE ref)
{
    ExWaitForRundownProtectionRelease(&ref->Ref);
}

void FASTCALL ExRundownCompletedCacheAware(PEX_RUNDOWN_REF_CACHE_AWARE ref)
{
    ExRundownCompleted(&ref->Ref);
}

void FASTCALL ExReInitializeRundownProtectionCacheAware(PEX_RUNDOWN_REF_CACHE_AWARE ref)
{
    ExReInitializeRundownProtection(&ref->Ref);
}
