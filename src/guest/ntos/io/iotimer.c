#include "../ntos.h"

/*
 * the one second timers of devices. every timer of a device is in one list; a periodic kernel timer runs the enabled
 * ones from its dpc while any is enabled, as IopTimerDispatch does.
 */
#define IO_TYPE_TIMER 9

typedef void(NTAPI *PIO_TIMER_ROUTINE)(PDEVICE_OBJECT device, PVOID context);

typedef struct _IO_TIMER {
    CSHORT Type;
    CSHORT TimerFlag;
    LIST_ENTRY TimerList;
    PIO_TIMER_ROUTINE TimerRoutine;
    PVOID Context;
    PDEVICE_OBJECT DeviceObject;
} IO_TIMER, *PIO_TIMER;
MIME_STATIC_ASSERT(sizeof(IO_TIMER) == 0x30, "IO_TIMER");

static KSPIN_LOCK g_lock;
static LIST_ENTRY g_timers = {&g_timers, &g_timers};
static ULONG g_enabled;
static BOOLEAN g_ready;
static PKTIMER g_timer;
static PKDPC g_dpc;

static void NTAPI timer_dispatch(PKDPC dpc, PVOID context, PVOID argument1, PVOID argument2)
{
    if (!__atomic_load_n(&g_enabled, __ATOMIC_ACQUIRE))
        return;
    KeAcquireSpinLockAtDpcLevel(&g_lock);
    ULONG left = g_enabled;
    for (PLIST_ENTRY e = g_timers.Flink; e != &g_timers && left; e = e->Flink) {
        PIO_TIMER timer = CONTAINING_RECORD(e, IO_TIMER, TimerList);
        if (timer->TimerFlag) {
            KiInvokeCallback4((PVOID)timer->TimerRoutine, FALSE,
                              (ULONG_PTR)timer->DeviceObject,
                              (ULONG_PTR)timer->Context, 0, 0);
            left--;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_lock);
}

NTSTATUS NTAPI IoInitializeTimer(PDEVICE_OBJECT device, PIO_TIMER_ROUTINE routine, PVOID context)
{
    PIO_TIMER timer = device->Timer;
    if (!timer) {
        timer = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*timer), KI_TAG('I', 'o', 'T', 'i'));
        if (!timer)
            return STATUS_INSUFFICIENT_RESOURCES;
        timer->Type = IO_TYPE_TIMER;
        timer->DeviceObject = device;
        device->Timer = timer;
    }
    timer->TimerRoutine = routine;
    timer->Context = context;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    InsertTailList(&g_timers, &timer->TimerList);
    KeReleaseSpinLock(&g_lock, irql);
    return STATUS_SUCCESS;
}

/* a device being unloaded or removed keeps its timer stopped. */
#define DOE_STOP_TIMER_FLAGS 0xF

void NTAPI IoStartTimer(PDEVICE_OBJECT device)
{
    PDEVOBJ_EXTENSION ext = device->DeviceObjectExtension;
    PIO_TIMER timer = device->Timer;
    if (ext->ExtensionFlags & DOE_STOP_TIMER_FLAGS)
        return;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    if (!timer->TimerFlag) {
        if (!g_ready) {
          g_timer = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*g_timer),
                                    KI_TAG('I', 'o', 'T', 'm'));
          g_dpc = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*g_dpc),
                                  KI_TAG('I', 'o', 'T', 'd'));
          if (g_timer && g_dpc) {
            PKDEFERRED_ROUTINE dpc_fn =
              (PKDEFERRED_ROUTINE)MiBindKernelDpcRoutine(
                1u, (PVOID)timer_dispatch);
            KeInitializeTimer(g_timer);
            KeInitializeDpc(g_dpc, dpc_fn, nullptr);
            g_ready = TRUE;
          }
        }
        if (g_ready && !g_enabled) {
          LARGE_INTEGER due = {.QuadPart = -10000000LL};
          KeSetTimerEx(g_timer, due, 1000, g_dpc);
        }
        g_enabled++;
        timer->TimerFlag = 1;
    }
    KeReleaseSpinLock(&g_lock, irql);
}

void NTAPI IoStopTimer(PDEVICE_OBJECT device)
{
    PIO_TIMER timer = device->Timer;
    BOOLEAN last = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    if (timer->TimerFlag) {
        timer->TimerFlag = 0;
        last = --g_enabled == 0;
    }
    KeReleaseSpinLock(&g_lock, irql);
    if (last && g_timer)
      KeCancelTimer(g_timer);
}

/* IopRemoveTimerFromTimerList, for the deletion of a device that has a timer. */
void IopRemoveDeviceTimer(PDEVICE_OBJECT device)
{
    PIO_TIMER timer = device->Timer;
    if (!timer)
        return;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    RemoveEntryList(&timer->TimerList);
    if (timer->TimerFlag)
        g_enabled--;
    KeReleaseSpinLock(&g_lock, irql);
    device->Timer = nullptr;
    ExFreePool(timer);
}
