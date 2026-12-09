#include "fsrtl.h"

/*
 * one thread runs what the run time library posts, in order. windows has a stack overflow thread with a fresh stack
 * and the delayed worker queue for this; a thread of its own gives the same fresh stack and keeps the posted work
 * off the system workers that the posting file system may itself be holding.
 */
static KSPIN_LOCK g_lock;
static LIST_ENTRY g_queue = {&g_queue, &g_queue};
static KEVENT g_wake;
static volatile LONG g_started;

static void NTAPI work_thread(PVOID context)
{
    for (;;) {
        KeWaitForSingleObject(&g_wake, Executive, KernelMode, FALSE, nullptr);
        for (;;) {
            KIRQL irql;
            KeAcquireSpinLock(&g_lock, &irql);
            PLIST_ENTRY e = IsListEmpty(&g_queue) ? nullptr : RemoveHeadList(&g_queue);
            KeReleaseSpinLock(&g_lock, irql);
            if (!e)
                break;
            PFSRTL_WORK_ITEM item = CONTAINING_RECORD(e, FSRTL_WORK_ITEM, Links);
            item->Routine(item->Context);
        }
    }
}

void FsRtlpQueueWork(PFSRTL_WORK_ITEM item, void(NTAPI *routine)(PVOID context), PVOID context)
{
    if (!__atomic_exchange_n(&g_started, 1, __ATOMIC_ACQ_REL)) {
        KeInitializeEvent(&g_wake, SynchronizationEvent, FALSE);
        HANDLE thread;
        if (NT_SUCCESS(PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, nullptr, nullptr, nullptr, work_thread,
                                            nullptr)))
            ZwClose(thread);
        __atomic_store_n(&g_started, 2, __ATOMIC_RELEASE);
    }
    while (__atomic_load_n(&g_started, __ATOMIC_ACQUIRE) != 2)
        KiPause();
    item->Routine = routine;
    item->Context = context;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    InsertTailList(&g_queue, &item->Links);
    KeReleaseSpinLock(&g_lock, irql);
    KeSetEvent(&g_wake, 0, FALSE);
}
