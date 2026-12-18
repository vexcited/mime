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

#define PO_HIBER_TAG KI_TAG('P', 'o', 'H', 'b')
#define PO_HIBER_MAX_RANGES 512
#define PO_MEM_DISCARD_ 0x00000002u
#define PO_MEM_FREE_ 0x00010000u

typedef struct _PO_HIBER_RANGE {
  LIST_ENTRY Links;
  PVOID Map;
  PVOID Address;
  ULONG_PTR Length;
  ULONG Flags;
  ULONG Tag;
} PO_HIBER_RANGE;

static KSPIN_LOCK g_hiber_lock;
static LIST_ENTRY g_hiber_ranges = {&g_hiber_ranges, &g_hiber_ranges};
static ULONG g_hiber_count;

void NTAPI PoSetHiberRange(PVOID map, ULONG flags, PVOID address,
                           ULONG_PTR length, ULONG tag)
{
  KIRQL irql;
  LIST_ENTRY to_free;
  InitializeListHead(&to_free);

  if (flags & (PO_MEM_DISCARD_ | PO_MEM_FREE_)) {
    KeAcquireSpinLock(&g_hiber_lock, &irql);
    for (PLIST_ENTRY l = g_hiber_ranges.Flink; l != &g_hiber_ranges;) {
      PLIST_ENTRY next = l->Flink;
      PO_HIBER_RANGE *r = CONTAINING_RECORD(l, PO_HIBER_RANGE, Links);
      BOOLEAN match = (r->Map == map) &&
                      (!address || (r->Address == address &&
                                    (!length || r->Length == length)));
      if (match) {
        RemoveEntryList(&r->Links);
        if (g_hiber_count)
          g_hiber_count--;
        InsertTailList(&to_free, &r->Links);
      }
      l = next;
    }
    KeReleaseSpinLock(&g_hiber_lock, irql);

    while (!IsListEmpty(&to_free)) {
      PLIST_ENTRY link = RemoveHeadList(&to_free);
      PO_HIBER_RANGE *r = CONTAINING_RECORD(link, PO_HIBER_RANGE, Links);
      ExFreePoolWithTag(r, PO_HIBER_TAG);
    }
    return;
  }

  if (!address || !length)
    return;

  PO_HIBER_RANGE *fresh =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh), PO_HIBER_TAG);

  KeAcquireSpinLock(&g_hiber_lock, &irql);
  for (PLIST_ENTRY l = g_hiber_ranges.Flink; l != &g_hiber_ranges;
       l = l->Flink) {
    PO_HIBER_RANGE *r = CONTAINING_RECORD(l, PO_HIBER_RANGE, Links);
    if (r->Map == map && r->Address == address) {
      r->Length = length;
      r->Flags = flags;
      r->Tag = tag;
      KeReleaseSpinLock(&g_hiber_lock, irql);
      if (fresh)
        ExFreePoolWithTag(fresh, PO_HIBER_TAG);
      return;
    }
  }

  if (fresh && g_hiber_count < PO_HIBER_MAX_RANGES) {
    fresh->Map = map;
    fresh->Address = address;
    fresh->Length = length;
    fresh->Flags = flags;
    fresh->Tag = tag;
    InsertTailList(&g_hiber_ranges, &fresh->Links);
    g_hiber_count++;
    fresh = nullptr;
  }
  KeReleaseSpinLock(&g_hiber_lock, irql);

  if (fresh)
    ExFreePoolWithTag(fresh, PO_HIBER_TAG);
}

static volatile LONG g_energy_estimation_state;

BOOLEAN NTAPI PoEnergyEstimationEnabled(void)
{
  LONG state = __atomic_load_n(&g_energy_estimation_state, __ATOMIC_ACQUIRE);
  if (state)
    return state == 2;

  BOOLEAN enabled = FALSE;
  if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
    UNICODE_STRING path = RTL_CONSTANT_STRING(
      L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Power"
    );
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"EnergyEstimationEnabled");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(
      &oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr
    );
    HANDLE key;

    if (NT_SUCCESS(ZwOpenKey(&key, 0x20019, &oa))) {
      UCHAR raw[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
      ULONG got = 0;
      PKEY_VALUE_PARTIAL_INFORMATION info =
        (PKEY_VALUE_PARTIAL_INFORMATION)raw;
      if (NT_SUCCESS(ZwQueryValueKey(key, &value, KeyValuePartialInformation,
                                     raw, sizeof(raw), &got)) &&
          info->DataLength >= sizeof(ULONG) && *(PULONG)info->Data != 0) {
        enabled = TRUE;
      }
      ZwClose(key);
    }

    __atomic_store_n(&g_energy_estimation_state, enabled ? 2 : 1,
                     __ATOMIC_RELEASE);
  }

  return enabled;
}

static volatile ULONG g_system_execution_state;
static volatile ULONG64 g_system_state_time;
static volatile LONG g_system_state_updates;

void NTAPI PoSetSystemState(ULONG flags)
{
  ULONG valid = flags & 0x80000007u;
  if (!valid)
    return;

  if (valid & 0x80000000u)
    __atomic_store_n(&g_system_execution_state, valid & 0x7u, __ATOMIC_RELEASE);
  else
    __atomic_or_fetch(&g_system_execution_state, valid & 0x7u,
                      __ATOMIC_ACQ_REL);

  __atomic_store_n(&g_system_state_time, KeQueryInterruptTime(),
                   __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_system_state_updates, 1, __ATOMIC_RELAXED);
}

typedef struct _PO_DEVICE_ENTRY {
  PDEVICE_OBJECT Device;
  ULONG DripsFlags;
  BOOLEAN WakeDevice;
} PO_DEVICE_ENTRY;

#define MAX_PO_DEVICES 64
static PO_DEVICE_ENTRY g_po_devices[MAX_PO_DEVICES];
static EX_PUSH_LOCK g_po_device_lock;

static PO_DEVICE_ENTRY *po_find_or_add_device_locked(PDEVICE_OBJECT pdo)
{
  PO_DEVICE_ENTRY *empty = nullptr;
  for (ULONG i = 0; i < MAX_PO_DEVICES; i++) {
    if (g_po_devices[i].Device == pdo)
      return &g_po_devices[i];
    if (!g_po_devices[i].Device && !empty)
      empty = &g_po_devices[i];
  }
  if (empty) {
    empty->Device = pdo;
    empty->DripsFlags = 0;
    empty->WakeDevice = FALSE;
  }
  return empty;
}

NTSTATUS NTAPI PoDirectedDripsSetDeviceFlags(PDEVICE_OBJECT pdo, ULONG flags)
{
  if (!pdo)
    return STATUS_INVALID_PARAMETER_;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_po_device_lock);
  PO_DEVICE_ENTRY *e = po_find_or_add_device_locked(pdo);
  if (e)
    e->DripsFlags = flags;
  ExfReleasePushLockExclusive(&g_po_device_lock);
  KeLeaveCriticalRegion();
  return STATUS_SUCCESS;
}

void NTAPI PoSetSystemWakeDevice(PDEVICE_OBJECT pdo)
{
  if (!pdo)
    return;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_po_device_lock);
  PO_DEVICE_ENTRY *e = po_find_or_add_device_locked(pdo);
  if (e)
    e->WakeDevice = TRUE;
  ExfReleasePushLockExclusive(&g_po_device_lock);
  KeLeaveCriticalRegion();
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

static PVOID g_crashdump_fx_handles[16];
static EX_PUSH_LOCK g_crashdump_fx_lock;

NTSTATUS NTAPI PoFxRegisterCrashdumpDevice(PVOID handle)
{
  if (!handle)
    return STATUS_INVALID_PARAMETER_;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_crashdump_fx_lock);
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_crashdump_fx_handles); i++) {
    if (g_crashdump_fx_handles[i] == handle) {
      ExfReleasePushLockExclusive(&g_crashdump_fx_lock);
      KeLeaveCriticalRegion();
      return STATUS_SUCCESS;
    }
  }
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_crashdump_fx_handles); i++) {
    if (!g_crashdump_fx_handles[i]) {
      g_crashdump_fx_handles[i] = handle;
      ExfReleasePushLockExclusive(&g_crashdump_fx_lock);
      KeLeaveCriticalRegion();
      return STATUS_SUCCESS;
    }
  }
  ExfReleasePushLockExclusive(&g_crashdump_fx_lock);
  KeLeaveCriticalRegion();
  return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS NTAPI PoFxPowerOnCrashdumpDevice(PVOID handle, PVOID context)
{
  (void)context;
  if (!handle)
    return STATUS_INVALID_PARAMETER_;
  return STATUS_SUCCESS;
}

static volatile ULONG g_fixed_wake_sources;
static volatile BOOLEAN g_power_button_held;
static volatile ULONG64 g_power_button_hold_time;
static volatile LONG g_power_button_events;

void NTAPI PoSetFixedWakeSource(ULONG mask)
{
  __atomic_or_fetch(&g_fixed_wake_sources, mask, __ATOMIC_ACQ_REL);
}

void NTAPI PoSetPowerButtonHoldState(BOOLEAN held)
{
  BOOLEAN state = held != 0;
  BOOLEAN prev = __atomic_exchange_n(&g_power_button_held, state,
                                     __ATOMIC_ACQ_REL);
  __atomic_store_n(&g_power_button_hold_time,
                   state ? KeQueryInterruptTime() : 0, __ATOMIC_RELEASE);
  if (prev != state)
    __atomic_add_fetch(&g_power_button_events, 1, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI PoFxRegisterDevice(PDEVICE_OBJECT pdo, PVOID device,
                                  PVOID *handle);
POWER_STATE NTAPI PoSetPowerState(PDEVICE_OBJECT device, POWER_STATE_TYPE type,
                                  POWER_STATE state);

NTSTATUS NTAPI PoFxRegisterPrimaryDevice(PDEVICE_OBJECT pdo, PULONG device,
                                         PVOID *handle)
{
  if (!pdo || !device || device[0] != 1)
    return STATUS_INVALID_PARAMETER_;
  return PoFxRegisterDevice(pdo, device, handle);
}

#define POP_FX_MAGIC_ KI_TAG('P', 'o', 'F', 'x')

static volatile LONG g_directed_power_down_count;
static PVOID volatile g_last_directed_power_handle;
static volatile LONG g_surprise_power_on_count;
static PDEVICE_OBJECT volatile g_last_surprise_power_pdo;

void NTAPI PoFxCompleteDirectedPowerDown(PVOID handle)
{
  if (!handle)
    return;

  if (*(const ULONG *)handle != POP_FX_MAGIC_)
    return;

  __atomic_store_n(&g_last_directed_power_handle, handle, __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_directed_power_down_count, 1, __ATOMIC_RELAXED);
}

void NTAPI PoFxNotifySurprisePowerOn(PDEVICE_OBJECT pdo)
{
  if (!pdo)
    return;

  POWER_STATE state = {.DeviceState = PowerDeviceD0};
  PoSetPowerState(pdo, DevicePowerState, state);
  __atomic_store_n(&g_last_surprise_power_pdo, pdo, __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_surprise_power_on_count, 1, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI PoFxProcessorNotification(PVOID handle, ULONG notification,
                                         PVOID data)
{
  (void)data;
  if (!handle && notification == 0)
    return STATUS_INVALID_PARAMETER_;
  return STATUS_SUCCESS;
}

PVOID NTAPI PoRegisterSystemState(PVOID handle, ULONG flags)
{
  if (flags & 0x7FFFFFF8u)
    return nullptr;

  if ((LONG)flags > 0) {
    PoSetSystemState(flags);
    return nullptr;
  }

  PULONG slot = handle;
  if (!slot) {
    slot = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ULONG),
                           KI_TAG('P', 'o', 'S', 's'));
    if (!slot)
      return nullptr;
  }

  *slot = flags;
  PoSetSystemState(flags);
  return slot;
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

static volatile ULONG g_user_present_state;
static volatile ULONG64 g_user_present_time;
static volatile LONG g_user_present_count;

void NTAPI PoSetUserPresent(ULONG state)
{
  ULONG64 now = KeQueryInterruptTime();
  __atomic_store_n(&g_user_present_state, state, __ATOMIC_RELEASE);
  __atomic_store_n(&g_user_present_time, now, __ATOMIC_RELEASE);
  __atomic_store_n(&g_system_state_time, now, __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_user_present_count, 1, __ATOMIC_RELAXED);
}

static volatile BOOLEAN g_media_buffering_engaged;
static volatile ULONG64 g_media_buffering_time;
static volatile LONG g_media_buffering_transitions;

void NTAPI PoNotifyMediaBuffering(BOOLEAN engaged)
{
  BOOLEAN state = engaged != 0;
  BOOLEAN prev = __atomic_exchange_n(&g_media_buffering_engaged, state,
                                     __ATOMIC_ACQ_REL);
  __atomic_store_n(&g_media_buffering_time, KeQueryInterruptTime(),
                   __ATOMIC_RELEASE);
  if (prev != state)
    __atomic_add_fetch(&g_media_buffering_transitions, 1, __ATOMIC_RELAXED);
}

static volatile ULONG g_latency_sensitivity;
static volatile ULONG64 g_latency_hint_time;
static volatile LONG g_latency_hint_count;

void NTAPI PoLatencySensitivityHint(ULONG sensitivity)
{
  if (sensitivity > 4u)
    return;

  __atomic_store_n(&g_latency_sensitivity, sensitivity, __ATOMIC_RELEASE);
  __atomic_store_n(&g_latency_hint_time, KeQueryInterruptTime(),
                   __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_latency_hint_count, 1, __ATOMIC_RELAXED);
}

BOOLEAN NTAPI PoCpuIdledSinceLastCallImprecise(ULONG processor, PULONG64 cookie)
{
  (void)processor;
  *cookie += 2;
  return TRUE;
}

#define PO_THERMAL_TAG KI_TAG('P', 'o', 'T', 'h')
#define PO_THERMAL_MAGIC KI_TAG('T', 'h', 'R', 'q')

typedef struct _PO_THERMAL_REQUEST {
  ULONG Magic;
  PDEVICE_OBJECT Target;
  PDEVICE_OBJECT Policy;
  PVOID Context;
  ULONG Flags;
  BOOLEAN ActiveSupported;
  BOOLEAN PassiveSupported;
  BOOLEAN ActiveEngaged;
  UCHAR PassiveThrottle;
} PO_THERMAL_REQUEST;

NTSTATUS NTAPI PoCreateThermalRequest(PVOID *request, PDEVICE_OBJECT target,
                                      PDEVICE_OBJECT policy, PVOID context,
                                      ULONG flags)
{
  if (!request)
    return STATUS_INVALID_PARAMETER_;

  *request = nullptr;
  if (!target || !policy || !context)
    return STATUS_INVALID_PARAMETER_;

  PO_THERMAL_REQUEST *r =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), PO_THERMAL_TAG);
  if (!r)
    return STATUS_INSUFFICIENT_RESOURCES;

  r->Magic = PO_THERMAL_MAGIC;
  r->Target = target;
  r->Policy = policy;
  r->Context = context;
  r->Flags = flags;
  r->ActiveSupported = (flags & 0x1u) != 0;
  r->PassiveSupported = (flags & 0x2u) != 0;
  ObReferenceObject(target);
  ObReferenceObject(policy);
  *request = r;
  return STATUS_SUCCESS;
}

void NTAPI PoDeleteThermalRequest(PVOID request)
{
  if (!request)
    return;

  PO_THERMAL_REQUEST *r = request;
  if (r->Magic != PO_THERMAL_MAGIC)
    return;

  r->Magic = 0;
  if (r->Target)
    ObDereferenceObject(r->Target);
  if (r->Policy)
    ObDereferenceObject(r->Policy);
  ExFreePoolWithTag(r, PO_THERMAL_TAG);
}

BOOLEAN NTAPI PoGetThermalRequestSupport(PVOID request, ULONG type)
{
  if (!request)
    return FALSE;

  PO_THERMAL_REQUEST *r = request;
  if (r->Magic != PO_THERMAL_MAGIC)
    return FALSE;

  if (type == 0)
    return r->ActiveSupported;

  if (type == 1)
    return r->PassiveSupported;

  return FALSE;
}

NTSTATUS NTAPI PoSetThermalPassiveCooling(PVOID request, UCHAR throttle)
{
  if (!request || throttle > 100u)
    return STATUS_INVALID_PARAMETER_;

  PO_THERMAL_REQUEST *r = request;
  if (r->Magic != PO_THERMAL_MAGIC)
    return STATUS_INVALID_PARAMETER_;

  r->PassiveThrottle = throttle;
  return STATUS_SUCCESS;
}

static BOOLEAN g_thermal_active;

NTSTATUS NTAPI PoSetThermalActiveCooling(PVOID request, BOOLEAN engaged)
{
  if (!request)
    return STATUS_INVALID_PARAMETER_;

  PO_THERMAL_REQUEST *r = request;
  if (r->Magic != PO_THERMAL_MAGIC)
    return STATUS_INVALID_PARAMETER_;

  r->ActiveEngaged = engaged != 0;
  __atomic_store_n(&g_thermal_active, engaged != 0, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoRequestShutdownEvent(PVOID *event)
{
  if (!event)
    return STATUS_INVALID_PARAMETER_;
  *event = nullptr;
  PKEVENT ev = nullptr;
  NTSTATUS status = ObCreateObject(ExEventType, nullptr, KernelMode,
                                   sizeof(*ev), (PVOID *)&ev);
  if (!NT_SUCCESS(status))
    return status;
  KeInitializeEvent(ev, NotificationEvent, FALSE);
  *event = ev;
  return STATUS_SUCCESS;
}

static volatile BOOLEAN g_vsync_enabled;
static volatile ULONG64 g_vsync_change_time;
static volatile LONG g_vsync_transitions;

void NTAPI PoNotifyVSyncChange(BOOLEAN enabled)
{
  BOOLEAN state = enabled != 0;
  BOOLEAN prev = __atomic_exchange_n(&g_vsync_enabled, state, __ATOMIC_ACQ_REL);
  __atomic_store_n(&g_vsync_change_time, KeQueryInterruptTime(),
                   __ATOMIC_RELEASE);
  if (prev != state)
    __atomic_add_fetch(&g_vsync_transitions, 1, __ATOMIC_RELAXED);
}

/* a stop that windows takes after trying to shut down in order; mime stops at once. */
DECLSPEC_NORETURN void NTAPI PoShutdownBugCheck(BOOLEAN attempt, ULONG code, ULONG_PTR p1, ULONG_PTR p2, ULONG_PTR p3,
                                                ULONG_PTR p4)
{
    KeBugCheckEx(code, p1, p2, p3, p4);
}

#define STATUS_SYSTEM_SHUTDOWN_ ((NTSTATUS)0xC00002EBL)
#define PO_POWER_LIMIT_TAG KI_TAG('P', 'P', 'l', 'm')
#define PO_POWER_LIMIT_MAGIC KI_TAG('P', 'L', 'R', 'q')
#define PO_DEV_NOTIFY_TAG KI_TAG('P', 'o', 'D', 'n')
#define PO_DEV_NOTIFY_MAGIC KI_TAG('P', 'D', 'N', 't')
#define PO_FX_PERF_TAG KI_TAG('P', 'f', 'P', 'f')
#define PO_FX_CORE_TAG KI_TAG('P', 'f', 'C', 'r')

typedef struct _PO_POWER_LIMIT_ATTRIBUTES {
  ULONG Type;
  ULONG DomainId;
  ULONG MaxValue;
  ULONG MinValue;
  ULONG MinTimeParameter;
  ULONG MaxTimeParameter;
  ULONG DefaultACValue;
  ULONG DefaultDCValue;
  ULONG Reserved;
} PO_POWER_LIMIT_ATTRIBUTES;
MIME_STATIC_ASSERT(sizeof(PO_POWER_LIMIT_ATTRIBUTES) == 36,
                   "PO_POWER_LIMIT_ATTRIBUTES");

typedef struct _PO_POWER_LIMIT_VALUE {
  ULONG DomainId;
  ULONG Type;
  ULONG64 Value;
} PO_POWER_LIMIT_VALUE;
MIME_STATIC_ASSERT(sizeof(PO_POWER_LIMIT_VALUE) == 16, "PO_POWER_LIMIT_VALUE");

typedef struct _PO_POWER_LIMIT_REQUEST {
  ULONG Magic;
  PDEVICE_OBJECT TargetDevice;
  PDEVICE_OBJECT PolicyDevice;
  PVOID Context;
  EX_PUSH_LOCK Lock;
  ULONG AttributeCount;
  PO_POWER_LIMIT_ATTRIBUTES DefaultAttr;
  ULONG ValueCount;
  ULONG ValueCapacity;
  PO_POWER_LIMIT_VALUE *Values;
} PO_POWER_LIMIT_REQUEST;

NTSTATUS NTAPI PoCreatePowerLimitRequest(PVOID *request_out,
                                         PDEVICE_OBJECT target_device,
                                         PDEVICE_OBJECT policy_device,
                                         PVOID context)
{
  if (!request_out)
    return STATUS_INVALID_PARAMETER_;

  *request_out = nullptr;
  if (!target_device || !policy_device || !context)
    return STATUS_INVALID_PARAMETER_;

  PO_POWER_LIMIT_REQUEST *req =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*req), PO_POWER_LIMIT_TAG);
  if (!req)
    return STATUS_INSUFFICIENT_RESOURCES;

  req->Magic = PO_POWER_LIMIT_MAGIC;
  req->TargetDevice = target_device;
  req->PolicyDevice = policy_device;
  req->Context = context;
  req->AttributeCount = 1;
  req->DefaultAttr.Type = 0;
  req->DefaultAttr.DomainId = 0;
  req->DefaultAttr.MaxValue = 0xFFFFFFFFu;
  req->DefaultAttr.MinValue = 0;
  ObReferenceObject(target_device);
  ObReferenceObject(policy_device);

  *request_out = req;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoDeletePowerLimitRequest(PVOID request)
{
  PO_POWER_LIMIT_REQUEST *req = request;
  if (!req || req->Magic != PO_POWER_LIMIT_MAGIC)
    return STATUS_INVALID_PARAMETER_;

  req->Magic = 0;
  if (req->Values)
    ExFreePoolWithTag(req->Values, PO_POWER_LIMIT_TAG);
  if (req->TargetDevice)
    ObDereferenceObject(req->TargetDevice);
  if (req->PolicyDevice)
    ObDereferenceObject(req->PolicyDevice);

  ExFreePoolWithTag(req, PO_POWER_LIMIT_TAG);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoQueryPowerLimitAttributes(PVOID request, ULONG buffer_count,
                                           PO_POWER_LIMIT_ATTRIBUTES *buffer,
                                           PULONG attribute_count)
{
  PO_POWER_LIMIT_REQUEST *req = request;
  if (!req || req->Magic != PO_POWER_LIMIT_MAGIC || !attribute_count)
    return STATUS_INVALID_PARAMETER_;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&req->Lock);
  ULONG count = req->AttributeCount;
  *attribute_count = count;

  NTSTATUS status = STATUS_SUCCESS;
  if (!buffer || buffer_count < count)
    status = STATUS_BUFFER_TOO_SMALL;
  else
    memcpy(buffer, &req->DefaultAttr, sizeof(PO_POWER_LIMIT_ATTRIBUTES));

  ExfReleasePushLockShared(&req->Lock);
  KeLeaveCriticalRegion();
  return status;
}

NTSTATUS NTAPI PoQueryPowerLimitValue(PVOID request, ULONG value_count,
                                      PO_POWER_LIMIT_VALUE *values)
{
  PO_POWER_LIMIT_REQUEST *req = request;
  if (!req || req->Magic != PO_POWER_LIMIT_MAGIC || !value_count || !values)
    return STATUS_INVALID_PARAMETER_;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&req->Lock);
  for (ULONG i = 0; i < value_count; i++) {
    ULONG64 found_val = 0;
    for (ULONG j = 0; j < req->ValueCount; j++) {
      if (req->Values[j].DomainId == values[i].DomainId &&
          req->Values[j].Type == values[i].Type) {
        found_val = req->Values[j].Value;
        break;
      }
    }
    values[i].Value = found_val;
  }
  ExfReleasePushLockShared(&req->Lock);
  KeLeaveCriticalRegion();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoSetPowerLimitValue(PVOID request, PVOID reserved_irp,
                                    ULONG value_count,
                                    const PO_POWER_LIMIT_VALUE *values)
{
  (void)reserved_irp;
  PO_POWER_LIMIT_REQUEST *req = request;
  if (!req || req->Magic != PO_POWER_LIMIT_MAGIC)
    return STATUS_INVALID_PARAMETER_;

  if (value_count && !values)
    return STATUS_INVALID_PARAMETER_;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&req->Lock);
  NTSTATUS status = STATUS_SUCCESS;

  for (ULONG i = 0; i < value_count; i++) {
    BOOLEAN updated = FALSE;
    for (ULONG j = 0; j < req->ValueCount; j++) {
      if (req->Values[j].DomainId == values[i].DomainId &&
          req->Values[j].Type == values[i].Type) {
        req->Values[j].Value = values[i].Value;
        updated = TRUE;
        break;
      }
    }
    if (updated)
      continue;

    if (req->ValueCount >= req->ValueCapacity) {
      ULONG new_cap = req->ValueCapacity ? req->ValueCapacity * 2u : 8u;
      PO_POWER_LIMIT_VALUE *arr =
        ExAllocatePool2(POOL_FLAG_NON_PAGED,
                        (SIZE_T)new_cap * sizeof(*arr), PO_POWER_LIMIT_TAG);
      if (!arr) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        break;
      }
      if (req->Values) {
        memcpy(arr, req->Values, (SIZE_T)req->ValueCount * sizeof(*arr));
        ExFreePoolWithTag(req->Values, PO_POWER_LIMIT_TAG);
      }
      req->Values = arr;
      req->ValueCapacity = new_cap;
    }

    req->Values[req->ValueCount++] = values[i];
  }

  ExfReleasePushLockExclusive(&req->Lock);
  KeLeaveCriticalRegion();
  return status;
}

typedef struct _PO_DEVICE_NOTIFY_ENTRY {
  ULONG Magic;
  LIST_ENTRY Links;
  PDEVICE_OBJECT Device;
  ULONG Order;
  ULONG Flags;
  PVOID Routine;
  PVOID Context;
} PO_DEVICE_NOTIFY_ENTRY;

static EX_PUSH_LOCK g_dev_notify_lock;
static LIST_ENTRY g_dev_notify_list = {&g_dev_notify_list, &g_dev_notify_list};

NTSTATUS NTAPI PoRegisterDeviceNotify(PDEVICE_OBJECT device, ULONG order,
                                      ULONG flags, PVOID routine, PVOID context,
                                      PVOID *handle_out)
{
  if (!device || !routine)
    return STATUS_INVALID_PARAMETER_;

  PO_DEVICE_NOTIFY_ENTRY *entry =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry), PO_DEV_NOTIFY_TAG);
  if (!entry)
    return STATUS_INSUFFICIENT_RESOURCES;

  entry->Magic = PO_DEV_NOTIFY_MAGIC;
  entry->Device = device;
  entry->Order = order;
  entry->Flags = flags;
  entry->Routine = routine;
  entry->Context = context;
  ObReferenceObject(device);

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_dev_notify_lock);
  InsertTailList(&g_dev_notify_list, &entry->Links);
  ExfReleasePushLockExclusive(&g_dev_notify_lock);
  KeLeaveCriticalRegion();

  if (handle_out)
    *handle_out = entry;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoCancelDeviceNotify(PVOID handle)
{
  PO_DEVICE_NOTIFY_ENTRY *entry = handle;
  if (!entry || entry->Magic != PO_DEV_NOTIFY_MAGIC)
    return STATUS_INVALID_PARAMETER_;

  BOOLEAN found = FALSE;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_dev_notify_lock);
  for (PLIST_ENTRY l = g_dev_notify_list.Flink; l != &g_dev_notify_list;
       l = l->Flink) {
    if (CONTAINING_RECORD(l, PO_DEVICE_NOTIFY_ENTRY, Links) == entry) {
      RemoveEntryList(&entry->Links);
      entry->Magic = 0;
      found = TRUE;
      break;
    }
  }
  ExfReleasePushLockExclusive(&g_dev_notify_lock);
  KeLeaveCriticalRegion();

  if (!found)
    return STATUS_NOT_FOUND;

  if (entry->Device)
    ObDereferenceObject(entry->Device);
  ExFreePoolWithTag(entry, PO_DEV_NOTIFY_TAG);
  return STATUS_SUCCESS;
}

static KSPIN_LOCK g_shutdown_work_lock;
static LIST_ENTRY g_shutdown_work_list = {
  &g_shutdown_work_list, &g_shutdown_work_list
};
static volatile BOOLEAN g_shutdown_queue_open = TRUE;
static volatile LONG g_shutdown_work_count;

NTSTATUS NTAPI PoQueueShutdownWorkItem(WORK_QUEUE_ITEM *work_item)
{
  if (!work_item || !work_item->WorkerRoutine)
    return STATUS_INVALID_PARAMETER_;

  KIRQL irql;
  KeAcquireSpinLock(&g_shutdown_work_lock, &irql);
  if (!__atomic_load_n(&g_shutdown_queue_open, __ATOMIC_ACQUIRE)) {
    KeReleaseSpinLock(&g_shutdown_work_lock, irql);
    return STATUS_SYSTEM_SHUTDOWN_;
  }

  InsertTailList(&g_shutdown_work_list, &work_item->List);
  __atomic_add_fetch(&g_shutdown_work_count, 1, __ATOMIC_RELAXED);
  KeReleaseSpinLock(&g_shutdown_work_lock, irql);
  return STATUS_SUCCESS;
}

static volatile BOOLEAN g_user_shutdown_active;
static volatile ULONG64 g_user_shutdown_time;
static volatile LONG g_user_shutdown_initiated_count;
static volatile LONG g_user_shutdown_cancelled_count;

void NTAPI PoUserShutdownInitiated(void)
{
  __atomic_store_n(&g_user_shutdown_active, TRUE, __ATOMIC_RELEASE);
  __atomic_store_n(&g_user_shutdown_time, KeQueryInterruptTime(),
                   __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_user_shutdown_initiated_count, 1, __ATOMIC_RELAXED);
}

void NTAPI PoUserShutdownCancelled(void)
{
  __atomic_store_n(&g_user_shutdown_active, FALSE, __ATOMIC_RELEASE);
  __atomic_store_n(&g_user_shutdown_time, KeQueryInterruptTime(),
                   __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_user_shutdown_cancelled_count, 1, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI PoDirectedDripsClearDeviceFlags(PDEVICE_OBJECT pdo, ULONG flags)
{
  if (!pdo || (flags & ~0x3Fu))
    return STATUS_INVALID_PARAMETER_;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_po_device_lock);
  for (ULONG i = 0; i < MAX_PO_DEVICES; i++) {
    if (g_po_devices[i].Device == pdo) {
      g_po_devices[i].DripsFlags &= ~flags;
      break;
    }
  }
  ExfReleasePushLockExclusive(&g_po_device_lock);
  KeLeaveCriticalRegion();
  return STATUS_SUCCESS;
}

static volatile LONG g_proc_wake_count;
static volatile ULONG64 g_proc_wake_time;

NTSTATUS NTAPI PoInitiateProcessorWake(ULONG processor_number)
{
  if (processor_number >= KeNumberProcessors)
    return STATUS_INVALID_PARAMETER_;

  PKPRCB prcb = KiProcessorBlock[processor_number];
  if (!prcb)
    return STATUS_INVALID_PARAMETER_;

  __atomic_add_fetch(&g_proc_wake_count, 1, __ATOMIC_RELAXED);
  __atomic_store_n(&g_proc_wake_time, KeQueryInterruptTime(), __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

void NTAPI PoGetProcessorIdleAccounting(PULONG64 idle_accounting)
{
  if (!idle_accounting)
    return;

  PKPRCB prcb = KeGetCurrentPrcb();
  if (!prcb) {
    *idle_accounting = 0;
    return;
  }

  ULONG64 now = KeQueryInterruptTime();
  ULONG64 busy = prcb->KernelTime + prcb->UserTime;
  *idle_accounting = now > busy ? (now - busy) : 0;
}

typedef struct _PO_FX_PERF_CHANGE {
  ULONG Set;
  ULONG Reserved;
  ULONG64 Value;
} PO_FX_PERF_CHANGE;

typedef struct _PO_FX_PERF_ENTRY {
  LIST_ENTRY Links;
  PVOID Handle;
  ULONG Component;
  ULONG SetIndex;
  ULONG64 Value;
} PO_FX_PERF_ENTRY;

static EX_PUSH_LOCK g_pofx_perf_lock;
static LIST_ENTRY g_pofx_perf_list = {&g_pofx_perf_list, &g_pofx_perf_list};

NTSTATUS NTAPI PoFxQueryCurrentComponentPerfState(PVOID handle, ULONG flags,
                                                  ULONG component,
                                                  ULONG set_index,
                                                  PULONG64 current_perf)
{
  if (!handle || flags || !current_perf)
    return STATUS_INVALID_PARAMETER_;

  if (*(const ULONG *)handle != POP_FX_MAGIC_)
    return STATUS_INVALID_PARAMETER_;

  ULONG64 value = 0;
  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_pofx_perf_lock);
  for (PLIST_ENTRY l = g_pofx_perf_list.Flink; l != &g_pofx_perf_list;
       l = l->Flink) {
    PO_FX_PERF_ENTRY *e = CONTAINING_RECORD(l, PO_FX_PERF_ENTRY, Links);
    if (e->Handle == handle && e->Component == component &&
        e->SetIndex == set_index) {
      value = e->Value;
      break;
    }
  }
  ExfReleasePushLockShared(&g_pofx_perf_lock);
  KeLeaveCriticalRegion();

  *current_perf = value;
  return STATUS_SUCCESS;
}

void NTAPI PoFxIssueComponentPerfStateChangeMultiple(
  PVOID handle, ULONG flags, ULONG component, ULONG count, PVOID changes,
  PVOID context)
{
  (void)context;
  if ((flags & 1u) && KeGetCurrentIrql() >= DISPATCH_LEVEL)
    KeBugCheckEx(0x9Fu, 0x614u, (ULONG_PTR)handle, component, 1u);

  if (!handle || *(const ULONG *)handle != POP_FX_MAGIC_ || !count || !changes)
    return;

  const PO_FX_PERF_CHANGE *list = changes;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_pofx_perf_lock);

  for (ULONG i = 0; i < count; i++) {
    BOOLEAN updated = FALSE;
    for (PLIST_ENTRY l = g_pofx_perf_list.Flink; l != &g_pofx_perf_list;
         l = l->Flink) {
      PO_FX_PERF_ENTRY *e = CONTAINING_RECORD(l, PO_FX_PERF_ENTRY, Links);
      if (e->Handle == handle && e->Component == component &&
          e->SetIndex == list[i].Set) {
        e->Value = list[i].Value;
        updated = TRUE;
        break;
      }
    }

    if (!updated) {
      PO_FX_PERF_ENTRY *fresh =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh), PO_FX_PERF_TAG);
      if (fresh) {
        fresh->Handle = handle;
        fresh->Component = component;
        fresh->SetIndex = list[i].Set;
        fresh->Value = list[i].Value;
        InsertTailList(&g_pofx_perf_list, &fresh->Links);
      }
    }
  }

  ExfReleasePushLockExclusive(&g_pofx_perf_lock);
  KeLeaveCriticalRegion();
}

typedef struct _PO_FX_CORE_DEVICE_INFO {
  ULONG Version;
  ULONG ComponentCount;
  PVOID ActiveCallback;
  PVOID IdleCallback;
  PVOID IdleStateCallback;
  PVOID PowerControlCallback;
  PVOID DeviceContext;
} PO_FX_CORE_DEVICE_INFO;

typedef struct _POP_FX_CORE_DEVICE {
  ULONG Magic;
  PDEVICE_OBJECT Pdo;
  PVOID Active;
  PVOID Idle;
  PVOID IdleState;
  PVOID PowerControl;
  PVOID Context;
  ULONG ComponentCount;
  LONG64 IdleTimeout;
} POP_FX_CORE_DEVICE;

NTSTATUS NTAPI PoFxRegisterCoreDevice(PCUNICODE_STRING id, PVOID device_info,
                                      PVOID *handle_out)
{
  if (!id || !device_info || !handle_out)
    return STATUS_INVALID_PARAMETER_;

  *handle_out = nullptr;
  const PO_FX_CORE_DEVICE_INFO *info = device_info;
  if (info->Version != 1u || !info->ComponentCount || !info->IdleStateCallback)
    return STATUS_INVALID_PARAMETER_;

  SIZE_T comp_bytes = (SIZE_T)info->ComponentCount * 16u;
  POP_FX_CORE_DEVICE *dev =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*dev) + comp_bytes,
                    PO_FX_CORE_TAG);
  if (!dev)
    return STATUS_INSUFFICIENT_RESOURCES;

  dev->Magic = POP_FX_MAGIC_;
  dev->Active = info->ActiveCallback;
  dev->Idle = info->IdleCallback;
  dev->IdleState = info->IdleStateCallback;
  dev->PowerControl = info->PowerControlCallback;
  dev->Context = info->DeviceContext;
  dev->ComponentCount = info->ComponentCount;

  *handle_out = dev;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoFxRegisterPluginEx(PVOID registration, ULONG64 flags,
                                    PVOID kernel_information);

NTSTATUS NTAPI PoFxRegisterPlugin(PVOID registration, PVOID kernel_information)
{
  return PoFxRegisterPluginEx(registration, 0, kernel_information);
}
