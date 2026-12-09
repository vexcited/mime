#include "po.h"

/*
 * the power routines drivers import that tell the power manager of their needs. mime never sleeps, hibernates or
 * turns a display off on its own, so a request or a range only has to be kept and handed back; the effective power
 * mode is balanced, on the mains.
 */
#define STATUS_INVALID_PARAMETER_ ((NTSTATUS)0xC000000DL)
#define STATUS_NOT_SUPPORTED_ ((NTSTATUS)0xC00000BBL)
#define STATUS_INTEGER_OVERFLOW_ ((NTSTATUS)0xC0000095L)
#define STATUS_NOT_IMPLEMENTED_ ((NTSTATUS)0xC0000002L)
#define EFFECTIVE_POWER_MODE_BALANCED 2
#define POWER_REQUEST_TAG KI_TAG('P', 'o', 'R', 'q')

typedef struct _WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    void(NTAPI *WorkerRoutine)(PVOID parameter);
    PVOID Parameter;
} WORK_QUEUE_ITEM;
NTKERNELAPI void NTAPI ExQueueWorkItem(WORK_QUEUE_ITEM *item, ULONG type);

/* the hibernation file keeps the ranges a driver names; there is no hibernation here to keep them for. */
void NTAPI PoSetHiberRange(PVOID map, ULONG flags, PVOID address, ULONG_PTR length, ULONG tag)
{
}

BOOLEAN NTAPI PoEnergyEstimationEnabled(void)
{
    return FALSE;
}

/* the system is busy now: the idle timer it resets is one mime does not run. */
void NTAPI PoSetSystemState(ULONG flags)
{
}

/* the flags of a device's node, which no device here has. */
NTSTATUS NTAPI PoDirectedDripsSetDeviceFlags(PDEVICE_OBJECT pdo, ULONG flags)
{
    return STATUS_INVALID_PARAMETER_;
}

typedef struct {
    PDEVICE_OBJECT Device;
    LONG Counts[4];
} KERNEL_POWER_REQUEST;

NTSTATUS NTAPI PoCreatePowerRequest(PVOID *request, PDEVICE_OBJECT device, PVOID context)
{
    *request = nullptr;
    if (!device)
        return STATUS_INVALID_PARAMETER_;
    KERNEL_POWER_REQUEST *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), POWER_REQUEST_TAG);
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    r->Device = device;
    ObReferenceObject(device);
    *request = r;
    return STATUS_SUCCESS;
}

/* display, system and away mode requests; execution required is only for processes. */
NTSTATUS NTAPI PoSetPowerRequest(PVOID request, ULONG type)
{
    if (type > 2)
        return STATUS_NOT_SUPPORTED_;
    LONG *count = &((KERNEL_POWER_REQUEST *)request)->Counts[type];
    for (LONG c = __atomic_load_n(count, __ATOMIC_ACQUIRE);;) {
        if (c == -1)
            return STATUS_INTEGER_OVERFLOW_;
        if (__atomic_compare_exchange_n(count, &c, c + 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return STATUS_SUCCESS;
    }
}

NTSTATUS NTAPI PoClearPowerRequest(PVOID request, ULONG type)
{
    if (type > 2)
        return STATUS_NOT_SUPPORTED_;
    LONG *count = &((KERNEL_POWER_REQUEST *)request)->Counts[type];
    for (LONG c = __atomic_load_n(count, __ATOMIC_ACQUIRE);;) {
        if (!c)
            return STATUS_NOT_SUPPORTED_;
        if (__atomic_compare_exchange_n(count, &c, c - 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return STATUS_SUCCESS;
    }
}

void NTAPI PoDeletePowerRequest(PVOID request)
{
    KERNEL_POWER_REQUEST *r = request;
    ObDereferenceObject(r->Device);
    ExFreePoolWithTag(r, POWER_REQUEST_TAG);
}

/* the callbacks hear when timers coalesce around idle periods, which mime has none of; the registration stays. */
NTSTATUS NTAPI PoRegisterCoalescingCallback(PVOID callback, BOOLEAN client_updates, PVOID *handle, PVOID context)
{
    PVOID r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(PVOID), KI_TAG('P', 'o', 'C', 'b'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    *handle = r;
    return STATUS_SUCCESS;
}

void NTAPI PoUnregisterCoalescingCallback(PVOID handle)
{
    if (handle)
        ExFreePool(handle);
}

typedef void(NTAPI *EFFECTIVE_POWER_MODE_CALLBACK)(ULONG mode, PVOID context);

typedef struct {
    WORK_QUEUE_ITEM Item;
    EFFECTIVE_POWER_MODE_CALLBACK Callback;
    PVOID Context;
    volatile LONG Pending;
} MODE_REGISTRATION;

static void NTAPI tell_mode(PVOID parameter)
{
    MODE_REGISTRATION *r = parameter;
    r->Callback(EFFECTIVE_POWER_MODE_BALANCED, r->Context);
    __atomic_store_n(&r->Pending, 0, __ATOMIC_RELEASE);
}

/* the callback hears the current mode once from a worker, and of no change after, since none comes. */
NTSTATUS NTAPI PoRegisterForEffectivePowerModeNotifications(ULONG version, EFFECTIVE_POWER_MODE_CALLBACK callback,
                                                            PVOID context, PVOID *handle, PVOID reserved)
{
    if (version - 1 > 1 || !callback || !handle)
        return STATUS_INVALID_PARAMETER_;
    MODE_REGISTRATION *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), KI_TAG('P', 'o', 'E', 'm'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    r->Callback = callback;
    r->Context = context;
    r->Pending = 1;
    r->Item.WorkerRoutine = tell_mode;
    r->Item.Parameter = r;
    ExQueueWorkItem(&r->Item, 1 /* DelayedWorkQueue */);
    *handle = r;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoUnregisterFromEffectivePowerModeNotifications(PVOID handle)
{
    MODE_REGISTRATION *r = handle;
    while (__atomic_load_n(&r->Pending, __ATOMIC_ACQUIRE))
        KeDelayExecutionThread(KernelMode, FALSE, &(LARGE_INTEGER){.QuadPart = -10000});
    ExFreePool(r);
    return STATUS_SUCCESS;
}

/* the sleep states the caller turns off, kept until it turns them back on. */
NTSTATUS NTAPI PoDisableSleepStates(ULONG reason, ULONG states, PVOID *handle)
{
    PULONG r = ExAllocatePool2(POOL_FLAG_PAGED, 2 * sizeof(ULONG), KI_TAG('P', 'o', 'S', 'd'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    r[0] = reason;
    r[1] = states;
    *handle = r;
    return STATUS_SUCCESS;
}

void NTAPI PoReenableSleepStates(PVOID handle)
{
    ExFreePool(handle);
}

/* a crash dump device registers through a power plugin, and mime writes no crash dump. */
NTSTATUS NTAPI PoFxRegisterCrashdumpDevice(PVOID handle)
{
    return handle ? STATUS_NOT_SUPPORTED_ : STATUS_INVALID_PARAMETER_;
}

NTSTATUS NTAPI PoFxPowerOnCrashdumpDevice(PVOID handle, PVOID context)
{
    return STATUS_NOT_SUPPORTED_;
}

/* the wake sources of fixed hardware, the power button held, and primary devices: mime has none of the hardware. */
void NTAPI PoSetFixedWakeSource(ULONG mask)
{
}

void NTAPI PoSetPowerButtonHoldState(BOOLEAN held)
{
}

NTSTATUS NTAPI PoFxRegisterDevice(PDEVICE_OBJECT pdo, PVOID device, PVOID *handle);

/* a primary device registers as a device of the framework with the components of version 1. */
NTSTATUS NTAPI PoFxRegisterPrimaryDevice(PDEVICE_OBJECT pdo, PULONG device, PVOID *handle)
{
    if (!pdo || !device || device[0] != 1)
        return STATUS_INVALID_PARAMETER_;
    return PoFxRegisterDevice(pdo, device, handle);
}

/* the framework never asks a device of mime to power down by direction, so there is nothing to complete. */
void NTAPI PoFxCompleteDirectedPowerDown(PVOID handle)
{
}

/* a device that powered on by surprise tells its plugin; no power engine plugin runs in mime. */
void NTAPI PoFxNotifySurprisePowerOn(PDEVICE_OBJECT pdo)
{
}

/* the notifications of processors go to the processor plugin, which is not loaded. */
NTSTATUS NTAPI PoFxProcessorNotification(PVOID handle, ULONG notification, PVOID data)
{
    return STATUS_NOT_IMPLEMENTED_;
}

/* a lasting system state, kept as a power request of the flags it asks; a passing one is the system busy once. */
PVOID NTAPI PoRegisterSystemState(PVOID handle, ULONG flags)
{
    if (flags & 0x7FFFFFF8)
        return nullptr;
    if ((LONG)flags > 0) {
        PoSetSystemState(flags);
        return nullptr;
    }
    if (handle)
        return handle;
    return ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ULONG), KI_TAG('P', 'o', 'S', 's'));
}

void NTAPI PoUnregisterSystemState(PVOID handle)
{
    if (handle)
        ExFreePool(handle);
}

typedef struct {
    ULONG Version;
    PVOID Handler;
    PVOID Context;
} SST_HANDLER;

typedef struct SST_ENTRY {
    LIST_ENTRY Links;
    SST_HANDLER Handler;
} SST_ENTRY;

static LIST_ENTRY g_sst_handlers = {&g_sst_handlers, &g_sst_handlers};
static KSPIN_LOCK g_sst_lock;

/* the handlers of the system's secure time, which mime's firmware never calls into. */
NTSTATUS NTAPI PoRegisterSstNotificationHandler(const SST_HANDLER *handler, PVOID *handle)
{
    if (!handler || !handle || !handler->Version || !handler->Handler)
        return STATUS_INVALID_PARAMETER_;
    if (handler->Version > 1)
        return STATUS_NOT_SUPPORTED_;
    SST_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), KI_TAG('h', 'i', 'b', 'r'));
    if (!e)
        return STATUS_INSUFFICIENT_RESOURCES;
    e->Handler = *handler;
    KIRQL irql;
    KeAcquireSpinLock(&g_sst_lock, &irql);
    InsertTailList(&g_sst_handlers, &e->Links);
    KeReleaseSpinLock(&g_sst_lock, irql);
    *handle = e;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoUnregisterSstNotificationHandler(PVOID handle)
{
    if (!handle)
        return STATUS_INVALID_PARAMETER_;
    SST_ENTRY *e = handle;
    KIRQL irql;
    KeAcquireSpinLock(&g_sst_lock, &irql);
    RemoveEntryList(&e->Links);
    KeReleaseSpinLock(&g_sst_lock, irql);
    ExFreePool(e);
    return STATUS_SUCCESS;
}

/* the user's presence feeds the idle timers of the display and sleep, neither of which mime runs. */
void NTAPI PoSetUserPresent(ULONG state)
{
}

/* a media driver buffering ahead lets the processors idle deeper; mime does not manage processor idle states. */
void NTAPI PoNotifyMediaBuffering(BOOLEAN engaged)
{
}

/* a hint that the work at hand wants low latency, which raises the performance state for a while; the host's here. */
void NTAPI PoLatencySensitivityHint(ULONG sensitivity)
{
}

/*
 * whether the processor idled since the cookie was taken. mime counts no idle transitions, so it may always have, the
 * answer windows gives for a processor it does not know.
 */
BOOLEAN NTAPI PoCpuIdledSinceLastCallImprecise(ULONG processor, PULONG64 cookie)
{
    *cookie += 2;
    return TRUE;
}

/* a thermal request ties a device to its thermal zone, and mime's machine reports no zones to tie it to. */
NTSTATUS NTAPI PoCreateThermalRequest(PVOID *request, PDEVICE_OBJECT target, PDEVICE_OBJECT policy, PVOID context,
                                      ULONG flags)
{
    *request = nullptr;
    if (!target || !policy || !context)
        return STATUS_INVALID_PARAMETER_;
    return STATUS_NOT_SUPPORTED_;
}

void NTAPI PoDeleteThermalRequest(PVOID request)
{
}

BOOLEAN NTAPI PoGetThermalRequestSupport(PVOID request, ULONG type)
{
    return FALSE;
}

NTSTATUS NTAPI PoSetThermalPassiveCooling(PVOID request, UCHAR throttle)
{
    return throttle > 100 ? STATUS_INVALID_PARAMETER_ : STATUS_NOT_SUPPORTED_;
}

NTSTATUS NTAPI PoSetThermalActiveCooling(PVOID request, BOOLEAN engaged)
{
    return STATUS_NOT_SUPPORTED_;
}

/* vertical sync changes the latency the processors may idle at; mime leaves idle to the host. */
void NTAPI PoNotifyVSyncChange(BOOLEAN enabled)
{
}

/* a stop that windows takes after trying to shut down in order; mime stops at once. */
DECLSPEC_NORETURN void NTAPI PoShutdownBugCheck(BOOLEAN attempt, ULONG code, ULONG_PTR p1, ULONG_PTR p2, ULONG_PTR p3,
                                                ULONG_PTR p4)
{
    KeBugCheckEx(code, p1, p2, p3, p4);
}
