#include "po.h"

/* PowerFlags of DEVOBJ_EXTENSION: the system state in the low nibble, the device state in the next. */
#define POWER_FLAGS_SYSTEM_MASK 0x0F
#define POWER_FLAGS_DEVICE_SHIFT 4

/* the context a power irp of PoRequestPowerIrp keeps in its first stack location, as PopAllocateIrp does. */
typedef struct PO_IRP_CONTEXT {
  PDEVICE_OBJECT Device;
  PDEVICE_OBJECT Target;
  UCHAR Minor;
  BOOLEAN SystemWake;
  BOOLEAN WatchdogActive;
  POWER_STATE State;
  PREQUEST_POWER_COMPLETE Complete;
  PVOID Context;
  LIST_ENTRY WatchdogLinks;
  ULONG64 WatchdogDeadline;
} PO_IRP_CONTEXT;

/* DEVICE_OBJECT_POWER_EXTENSION, the dope PoRegisterDeviceForIdleDetection hands out the start of. */
typedef struct DEVICE_OBJECT_POWER_EXTENSION {
    volatile ULONG IdleCount;
    volatile ULONG BusyCount;
    volatile ULONG BusyReference;
    ULONG TotalBusyCount;
    ULONG ConservationIdleTime;
    ULONG PerformanceIdleTime;
    PDEVICE_OBJECT DeviceObject;
    LIST_ENTRY IdleList;
    ULONG IdleType;
    DEVICE_POWER_STATE IdleState;
    DEVICE_POWER_STATE CurrentState;
    LIST_ENTRY Volume;
    UCHAR Specific[0x20];
} DEVICE_OBJECT_POWER_EXTENSION;
MIME_FIELD_AT(DEVICE_OBJECT_POWER_EXTENSION, IdleList, 0x20);
MIME_FIELD_AT(DEVICE_OBJECT_POWER_EXTENSION, CurrentState, 0x38);

static KSPIN_LOCK g_flags_lock, g_dope_lock, g_watchdog_lock;
static LIST_ENTRY g_idle_devices = {&g_idle_devices, &g_idle_devices};
static LIST_ENTRY g_power_watchdogs = {&g_power_watchdogs, &g_power_watchdogs};

#define PO_WATCHDOG_TIMEOUT_100NS (600ULL * 10000000ULL)

static PDEVOBJ_EXTENSION extension_of(PDEVICE_OBJECT device)
{
    return device->DeviceObjectExtension;
}

/* ------------------------------------------------------------------ power states */

POWER_STATE NTAPI PoSetPowerState(PDEVICE_OBJECT device, POWER_STATE_TYPE type, POWER_STATE state)
{
    PDEVOBJ_EXTENSION ext = extension_of(device);
    POWER_STATE old = {};
    KIRQL irql;
    KeAcquireSpinLock(&g_flags_lock, &irql);
    if (type == SystemPowerState) {
        old.SystemState = ext->PowerFlags & POWER_FLAGS_SYSTEM_MASK;
        ext->PowerFlags = (ext->PowerFlags & ~POWER_FLAGS_SYSTEM_MASK) | (state.SystemState & POWER_FLAGS_SYSTEM_MASK);
    } else if (type == DevicePowerState) {
        old.DeviceState = (ext->PowerFlags >> POWER_FLAGS_DEVICE_SHIFT) & 0xF;
        ext->PowerFlags = (ext->PowerFlags & ~(0xFu << POWER_FLAGS_DEVICE_SHIFT)) |
                          ((state.DeviceState & 0xF) << POWER_FLAGS_DEVICE_SHIFT);
    }
    KeReleaseSpinLock(&g_flags_lock, irql);
    /* the state idle detection compares against follows the one the driver reports. */
    if (type == DevicePowerState) {
        KeAcquireSpinLock(&g_dope_lock, &irql);
        DEVICE_OBJECT_POWER_EXTENSION *dope = ext->Dope;
        if (dope)
            dope->CurrentState = state.DeviceState;
        KeReleaseSpinLock(&g_dope_lock, irql);
    }
    return old;
}

/* ------------------------------------------------------------------ power irps */

static NTSTATUS NTAPI request_complete(PDEVICE_OBJECT device, PIRP irp,
                                       PVOID context)
{
  (void)device;
  PO_IRP_CONTEXT *c = context;

  if (c->WatchdogActive) {
    KIRQL irql;
    KeAcquireSpinLock(&g_watchdog_lock, &irql);
    if (c->WatchdogActive) {
      RemoveEntryList(&c->WatchdogLinks);
      InitializeListHead(&c->WatchdogLinks);
      c->WatchdogActive = FALSE;
    }
    KeReleaseSpinLock(&g_watchdog_lock, irql);
  }

  if (c->Complete)
    c->Complete(c->Device, c->Minor, c->State, c->Context, &irp->IoStatus);

  IoFreeIrp(irp);
  ObDereferenceObject(c->Target);
  ExFreePool(c);
  return STATUS_MORE_PROCESSING_REQUIRED;
}

/*
 * PopRequestPowerIrp: a wait wake, set or query power irp to the top of the device's stack, the routine called with
 * its status once it completes. a power irp starts as not supported, the answer of a stack that has no power driver.
 */
NTSTATUS NTAPI PoRequestPowerIrp(PDEVICE_OBJECT device, UCHAR minor, POWER_STATE state,
                                 PREQUEST_POWER_COMPLETE complete, PVOID context, PIRP *out)
{
    if (out)
        __atomic_store_n(out, nullptr, __ATOMIC_RELEASE);
    if (minor != IRP_MN_WAIT_WAKE && minor != IRP_MN_SET_POWER && minor != IRP_MN_QUERY_POWER)
        return STATUS_INVALID_PARAMETER_2;
    PO_IRP_CONTEXT *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), PO_TAG);
    if (!c)
        return STATUS_INSUFFICIENT_RESOURCES;
    PDEVICE_OBJECT top = IoGetAttachedDeviceReference(device);
    PIRP irp = IoAllocateIrp(top->StackSize, FALSE);
    if (!irp) {
        ObDereferenceObject(top);
        ExFreePool(c);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *c = (PO_IRP_CONTEXT){.Device = device, .Target = top, .Minor = minor, .State = state, .Complete = complete,
                          .Context = context};
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    irp->IoStatus.Information = 0;
    PIO_STACK_LOCATION next = IoGetNextIrpStackLocation(irp);
    next->MajorFunction = IRP_MJ_POWER;
    next->MinorFunction = minor;
    next->DeviceObject = top;
    if (minor == IRP_MN_WAIT_WAKE) {
        next->Parameters.WaitWake.PowerState = state.SystemState;
    } else {
        next->Parameters.Power.SystemContext = 0;
        next->Parameters.Power.Type = DevicePowerState;
        next->Parameters.Power.State = state;
        next->Parameters.Power.ShutdownType = PowerActionNone;
    }
    IoSetCompletionRoutine(irp, request_complete, c, TRUE, TRUE, TRUE);
    InitializeListHead(&c->WatchdogLinks);

    if (minor == IRP_MN_SET_POWER || minor == IRP_MN_QUERY_POWER) {
      c->WatchdogDeadline = KeQueryInterruptTime() + PO_WATCHDOG_TIMEOUT_100NS;
      KIRQL irql;
      KeAcquireSpinLock(&g_watchdog_lock, &irql);
      c->WatchdogActive = TRUE;
      InsertTailList(&g_power_watchdogs, &c->WatchdogLinks);
      KeReleaseSpinLock(&g_watchdog_lock, irql);
    }

    if (out)
        __atomic_store_n(out, irp, __ATOMIC_RELEASE);
    IoCallDriver(top, irp);
    return STATUS_PENDING;
}

/* the context of a power irp the power manager made, in the stack location its first driver has. */
static PO_IRP_CONTEXT *context_of(PIRP irp)
{
    PIO_STACK_LOCATION first = (PIO_STACK_LOCATION)(irp + 1) + irp->StackCount - 1;
    return first->CompletionRoutine == request_complete ? first->Context : nullptr;
}

void NTAPI PoSetSystemWake(PIRP irp)
{
    PO_IRP_CONTEXT *c = context_of(irp);
    if (c)
        c->SystemWake = TRUE;
}

BOOLEAN NTAPI PoGetSystemWake(PIRP irp)
{
    PO_IRP_CONTEXT *c = context_of(irp);
    return c && c->SystemWake;
}

BOOLEAN NTAPI PoQueryWatchdogTime(PDEVICE_OBJECT pdo, PULONG seconds)
{
  if (!pdo || !seconds)
    return FALSE;

  BOOLEAN found = FALSE;
  ULONG remaining = 0;
  ULONG64 now = KeQueryInterruptTime();
  KIRQL irql;

  KeAcquireSpinLock(&g_watchdog_lock, &irql);

  for (LIST_ENTRY *e = g_power_watchdogs.Flink; e != &g_power_watchdogs;
       e = e->Flink) {
    PO_IRP_CONTEXT *c = CONTAINING_RECORD(e, PO_IRP_CONTEXT, WatchdogLinks);
    if (c->Device == pdo || c->Target == pdo) {
      if (c->WatchdogDeadline > now)
        remaining = (ULONG)((c->WatchdogDeadline - now) / 10000000ULL);
      else
        remaining = 0;
      found = TRUE;
      break;
    }
  }

  KeReleaseSpinLock(&g_watchdog_lock, irql);

  if (found)
    *seconds = remaining;

  return found;
}

/* ------------------------------------------------------------------ idle detection */

static void unlink_dope(DEVICE_OBJECT_POWER_EXTENSION *dope)
{
    RemoveEntryList(&dope->IdleList);
    InitializeListHead(&dope->IdleList);
    PDEVICE_OBJECT device = dope->DeviceObject;
    memset(dope, 0, offsetof(DEVICE_OBJECT_POWER_EXTENSION, IdleList));
    dope->DeviceObject = device;
    dope->IdleType = 0;
    dope->IdleState = 0;
    dope->CurrentState = PowerDeviceUnspecified;
}

/*
 * the counter the driver clears with PoSetDeviceBusy, which the power manager counts up each second the device stays
 * idle. past the idle time of the policy, that of performance on the mains mime always runs on, it asks the device to
 * go to the idle state. both times 0 take the device out of the scan.
 */
PULONG NTAPI PoRegisterDeviceForIdleDetection(PDEVICE_OBJECT device, ULONG conservation, ULONG performance,
                                              DEVICE_POWER_STATE state)
{
    PDEVOBJ_EXTENSION ext = extension_of(device);
    KIRQL irql;
    if (!conservation && !performance) {
        KeAcquireSpinLock(&g_dope_lock, &irql);
        DEVICE_OBJECT_POWER_EXTENSION *dope = ext->Dope;
        BOOLEAN listed = dope && !IsListEmpty(&dope->IdleList);
        if (listed)
            unlink_dope(dope);
        KeReleaseSpinLock(&g_dope_lock, irql);
        if (listed)
            ObDereferenceObject(device);
        return nullptr;
    }
    if (state < PowerDeviceD1 || state > PowerDeviceD3)
        return nullptr;
    if (!NT_SUCCESS(PopStartWorker()))
        return nullptr;
    DEVICE_OBJECT_POWER_EXTENSION *fresh = nullptr;
    if (!ext->Dope) {
        fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh), PO_TAG);
        if (!fresh)
            return nullptr;
        fresh->DeviceObject = device;
        InitializeListHead(&fresh->IdleList);
        InitializeListHead(&fresh->Volume);
    }
    KeAcquireSpinLock(&g_dope_lock, &irql);
    if (!ext->Dope) {
        ext->Dope = fresh;
        fresh = nullptr;
    }
    DEVICE_OBJECT_POWER_EXTENSION *dope = ext->Dope;
    dope->ConservationIdleTime = conservation;
    dope->PerformanceIdleTime = performance;
    dope->IdleState = state;
    dope->IdleType = 0;
    BOOLEAN inserted = IsListEmpty(&dope->IdleList);
    if (inserted) {
        dope->CurrentState = PowerDeviceD0;
        InsertTailList(&g_idle_devices, &dope->IdleList);
    }
    KeReleaseSpinLock(&g_dope_lock, irql);
    if (fresh)
        ExFreePool(fresh);
    /* a listed device stays until its driver takes it out or the device is deleted, see PoRunDownDeviceObject. */
    if (inserted)
        ObReferenceObject(device);
    PopQueueWork(PO_WORK_IDLE_SCAN);
    return (PULONG)&dope->IdleCount;
}

void NTAPI PoSetDeviceBusyEx(PULONG idle)
{
    __atomic_add_fetch((volatile LONG *)idle + 1, 1, __ATOMIC_ACQ_REL);
}

void NTAPI PoStartDeviceBusy(PULONG idle)
{
    __atomic_add_fetch((volatile LONG *)idle + 1, 1, __ATOMIC_ACQ_REL);
    __atomic_add_fetch((volatile LONG *)idle + 2, 1, __ATOMIC_ACQ_REL);
}

void NTAPI PoEndDeviceBusy(PULONG idle)
{
    __atomic_sub_fetch((volatile LONG *)idle + 2, 1, __ATOMIC_ACQ_REL);
}

BOOLEAN PopIdleDevicesRegistered(void)
{
    return !IsListEmpty(&g_idle_devices);
}

/* the worker's scan, once a second: a device busy since the last one starts over, an idle one counts a second. */
void PopScanIdleDevices(void)
{
    PDEVICE_OBJECT idle[16];
    DEVICE_POWER_STATE states[16];
    ULONG count = 0;
    KIRQL irql;
    KeAcquireSpinLock(&g_dope_lock, &irql);
    for (LIST_ENTRY *e = g_idle_devices.Flink; e != &g_idle_devices; e = e->Flink) {
        DEVICE_OBJECT_POWER_EXTENSION *dope = CONTAINING_RECORD(e, DEVICE_OBJECT_POWER_EXTENSION, IdleList);
        ULONG busy = __atomic_exchange_n(&dope->BusyCount, 0, __ATOMIC_ACQ_REL);
        dope->TotalBusyCount += busy;
        if (busy || dope->BusyReference) {
            dope->IdleCount = 0;
            continue;
        }
        ULONG limit = dope->PerformanceIdleTime;
        ULONG seconds = __atomic_add_fetch(&dope->IdleCount, 1, __ATOMIC_ACQ_REL);
        if (!limit || seconds < limit || dope->CurrentState >= dope->IdleState || count == RTL_NUMBER_OF(idle))
            continue;
        dope->CurrentState = dope->IdleState;
        ObReferenceObject(dope->DeviceObject);
        idle[count] = dope->DeviceObject;
        states[count++] = dope->IdleState;
    }
    KeReleaseSpinLock(&g_dope_lock, irql);
    for (ULONG i = 0; i < count; i++) {
        POWER_STATE state = {.DeviceState = states[i]};
        PoRequestPowerIrp(idle[i], IRP_MN_SET_POWER, state, nullptr, nullptr, nullptr);
        ObDereferenceObject(idle[i]);
    }
}

/* what the power manager keeps of a device goes when it is deleted. */
void PoRunDownDeviceObject(PDEVICE_OBJECT device)
{
    PDEVOBJ_EXTENSION ext = extension_of(device);
    if (!ext)
        return;
    KIRQL irql;
    KeAcquireSpinLock(&g_dope_lock, &irql);
    DEVICE_OBJECT_POWER_EXTENSION *dope = ext->Dope;
    BOOLEAN listed = dope && !IsListEmpty(&dope->IdleList);
    if (listed)
        unlink_dope(dope);
    ext->Dope = nullptr;
    KeReleaseSpinLock(&g_dope_lock, irql);
    if (listed)
        ObDereferenceObject(device);
    if (dope)
        ExFreePool(dope);
}
