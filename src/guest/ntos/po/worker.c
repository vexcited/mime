#include "po.h"

static KEVENT g_wake;
static volatile LONG g_work, g_started;

/* the work others queued, and the scan of the idle devices once a second while there are any. */
static void NTAPI worker(PVOID context)
{
    (void)context;
    ULONG64 last_scan = KeQueryInterruptTime();
    for (;;) {
        LARGE_INTEGER second = {.QuadPart = -10000000LL};
        KeWaitForSingleObject(&g_wake, Executive, KernelMode, FALSE, PopIdleDevicesRegistered() ? &second : nullptr);
        __atomic_store_n(&g_work, 0, __ATOMIC_RELEASE);
        ULONG64 now = KeQueryInterruptTime();
        if (now - last_scan >= 10000000ULL) {
            last_scan = now;
            PopScanIdleDevices();
        }
    }
}

/* at PASSIVE_LEVEL, by the registrations that need the thread. */
NTSTATUS PopStartWorker(void)
{
    LONG expected = 0;
    if (__atomic_load_n(&g_started, __ATOMIC_ACQUIRE) == 2)
        return STATUS_SUCCESS;
    if (!__atomic_compare_exchange_n(&g_started, &expected, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&g_started, __ATOMIC_ACQUIRE) == 1)
            KiPause();
        return __atomic_load_n(&g_started, __ATOMIC_ACQUIRE) == 2 ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    }
    KeInitializeEvent(&g_wake, SynchronizationEvent, FALSE);
    HANDLE thread;
    NTSTATUS status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, nullptr, nullptr, nullptr, worker, nullptr);
    if (!NT_SUCCESS(status)) {
        __atomic_store_n(&g_started, 0, __ATOMIC_RELEASE);
        return status;
    }
    ObCloseHandle(thread, KernelMode);
    __atomic_store_n(&g_started, 2, __ATOMIC_RELEASE);
    KeSetEvent(&g_wake, 0, FALSE);
    return STATUS_SUCCESS;
}

/* callable up to DISPATCH_LEVEL. */
void PopQueueWork(ULONG work)
{
    __atomic_fetch_or(&g_work, (LONG)work, __ATOMIC_ACQ_REL);
    if (__atomic_load_n(&g_started, __ATOMIC_ACQUIRE) == 2)
        KeSetEvent(&g_wake, 0, FALSE);
}
