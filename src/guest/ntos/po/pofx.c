#include "po.h"

/*
 * the runtime power framework. a device registers through its physical device object, which no mime device is, so
 * registration fails as for an object without a device node. the routines that take the handle keep the framework's
 * rules for a device without a platform extension: components start active and stay in F0, the driver hears of each
 * component's active and idle conditions, and the device's power stays required.
 */
#define STATUS_INVALID_PARAMETER_ ((NTSTATUS)0xC000000DL)
#define STATUS_NOT_IMPLEMENTED_ ((NTSTATUS)0xC0000002L)
#define POP_FX_MAGIC KI_TAG('P', 'o', 'F', 'x')

typedef struct _POP_FX_COMPONENT {
    volatile LONG References;
    BOOLEAN Idle;
    ULONG State;
} POP_FX_COMPONENT;

typedef struct _POP_FX_DEVICE {
    ULONG Magic;
    PDEVICE_OBJECT Pdo;
    PPO_FX_COMPONENT_ACTIVE_CONDITION_CALLBACK Active;
    PPO_FX_COMPONENT_IDLE_CONDITION_CALLBACK Idle;
    PPO_FX_COMPONENT_IDLE_STATE_CALLBACK IdleState;
    PPO_FX_POWER_CONTROL_CALLBACK PowerControl;
    PVOID Context;
    ULONG ComponentCount;
    LONG64 IdleTimeout;
    POP_FX_COMPONENT Components[];
} POP_FX_DEVICE;

void NTAPI PoFxIdleComponent(PVOID handle, ULONG component, ULONG flags);

static POP_FX_DEVICE *device_of(PVOID handle, ULONG component)
{
    POP_FX_DEVICE *d = handle;
    if (!d || d->Magic != POP_FX_MAGIC || component >= d->ComponentCount)
        KeBugCheckEx(0x9F, 0x600, (ULONG_PTR)handle, component, 0); /* DRIVER_POWER_STATE_FAILURE, a bad handle. */
    return d;
}

NTSTATUS NTAPI PoFxRegisterDevice(PDEVICE_OBJECT pdo, PVOID device, PVOID *handle)
{
    *handle = nullptr;
    if (!pdo || !device)
        return STATUS_INVALID_PARAMETER_;
    ULONG version = *(PULONG)device;
    if (version < PO_FX_VERSION_V1 || version > PO_FX_VERSION_V3)
        return STATUS_INVALID_PARAMETER_;
    if (!pdo->DeviceObjectExtension || !((PDEVOBJ_EXTENSION)pdo->DeviceObjectExtension)->DeviceNode)
        return STATUS_INVALID_PARAMETER_;
    ULONG count = version == PO_FX_VERSION_V1 ? ((PPO_FX_DEVICE_V1)device)->ComponentCount
                  : version == PO_FX_VERSION_V2 ? ((PPO_FX_DEVICE_V2)device)->ComponentCount
                                                : ((PPO_FX_DEVICE_V3)device)->ComponentCount;
    if (!count)
        return STATUS_INVALID_PARAMETER_;
    POP_FX_DEVICE *d =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d) + count * sizeof(POP_FX_COMPONENT), PO_TAG);
    if (!d)
        return STATUS_INSUFFICIENT_RESOURCES;
    d->Magic = POP_FX_MAGIC;
    d->Pdo = pdo;
    d->ComponentCount = count;
    if (version == PO_FX_VERSION_V1) {
        PPO_FX_DEVICE_V1 v = device;
        d->Active = v->ComponentActiveConditionCallback;
        d->Idle = v->ComponentIdleConditionCallback;
        d->IdleState = v->ComponentIdleStateCallback;
        d->PowerControl = v->PowerControlCallback;
        d->Context = v->DeviceContext;
    } else {
        PPO_FX_DEVICE_V2 v = device;
        d->Active = v->ComponentActiveConditionCallback;
        d->Idle = v->ComponentIdleConditionCallback;
        d->IdleState = v->ComponentIdleStateCallback;
        d->PowerControl = v->PowerControlCallback;
        d->Context = version == PO_FX_VERSION_V2 ? v->DeviceContext : ((PPO_FX_DEVICE_V3)device)->DeviceContext;
    }
    for (ULONG i = 0; i < count; i++)
        d->Components[i].References = 1;
    *handle = d;
    return STATUS_SUCCESS;
}

void NTAPI PoFxUnregisterDevice(PVOID handle)
{
    POP_FX_DEVICE *d = device_of(handle, 0);
    d->Magic = 0;
    ExFreePoolWithTag(d, PO_TAG);
}

/* the components start active with the reference the framework holds until the driver starts management. */
void NTAPI PoFxStartDevicePowerManagement(PVOID handle)
{
    POP_FX_DEVICE *d = device_of(handle, 0);
    for (ULONG i = 0; i < d->ComponentCount; i++)
        PoFxIdleComponent(handle, i, 0);
}

void NTAPI PoFxActivateComponent(PVOID handle, ULONG component, ULONG flags)
{
    POP_FX_DEVICE *d = device_of(handle, component);
    POP_FX_COMPONENT *c = &d->Components[component];
    if (__atomic_add_fetch(&c->References, 1, __ATOMIC_ACQ_REL) == 1 && c->Idle) {
        c->Idle = FALSE;
        if (d->Active)
            d->Active(d->Context, component);
    }
}

void NTAPI PoFxIdleComponent(PVOID handle, ULONG component, ULONG flags)
{
    POP_FX_DEVICE *d = device_of(handle, component);
    POP_FX_COMPONENT *c = &d->Components[component];
    LONG left = __atomic_sub_fetch(&c->References, 1, __ATOMIC_ACQ_REL);
    if (left < 0)
        KeBugCheckEx(0x9F, 0x605, (ULONG_PTR)handle, component, 0); /* idled more than activated. */
    if (!left && d->Idle)
        d->Idle(d->Context, component);
}

/* the idle condition is acknowledged; with no platform extension the component stays in F0. */
void NTAPI PoFxCompleteIdleCondition(PVOID handle, ULONG component)
{
    POP_FX_DEVICE *d = device_of(handle, component);
    if (!__atomic_load_n(&d->Components[component].References, __ATOMIC_ACQUIRE))
        d->Components[component].Idle = TRUE;
}

void NTAPI PoFxCompleteIdleState(PVOID handle, ULONG component)
{
    device_of(handle, component);
}

void NTAPI PoFxReportDevicePoweredOn(PVOID handle)
{
    device_of(handle, 0);
}

void NTAPI PoFxCompleteDevicePowerNotRequired(PVOID handle)
{
    device_of(handle, 0);
}

void NTAPI PoFxSetDeviceIdleTimeout(PVOID handle, ULONGLONG timeout)
{
    device_of(handle, 0)->IdleTimeout = (LONG64)timeout;
}

void NTAPI PoFxSetComponentLatency(PVOID handle, ULONG component, ULONGLONG latency)
{
    device_of(handle, component);
}

void NTAPI PoFxSetComponentResidency(PVOID handle, ULONG component, ULONGLONG residency)
{
    device_of(handle, component);
}

void NTAPI PoFxSetComponentWake(PVOID handle, ULONG component, BOOLEAN wake)
{
    device_of(handle, component);
}

/* a power control goes to the platform extension, and there is none. */
NTSTATUS NTAPI PoFxPowerControl(PVOID handle, const GUID *code, PVOID in, SIZE_T in_size, PVOID out, SIZE_T out_size,
                                PSIZE_T returned)
{
    device_of(handle, 0);
    if (returned)
        *returned = 0;
    return STATUS_NOT_IMPLEMENTED_;
}

/* a component's performance states, kept by the platform extension that mime has none of. */
NTSTATUS NTAPI PoFxRegisterComponentPerfStates(PVOID handle, ULONG component, ULONG64 flags, PVOID callback,
                                               PVOID info, PVOID *output)
{
    device_of(handle, component);
    return STATUS_NOT_SUPPORTED;
}

void NTAPI PoFxIssueComponentPerfStateChange(PVOID handle, ULONG flags, ULONG component, PVOID request, PVOID context)
{
    device_of(handle, component);
}

/* a driver's own reporting of its device's d states, through a registration that needs a device node. */
NTSTATUS NTAPI PoFxEnableDStateReporting(PDEVICE_OBJECT pdo, PVOID *handle)
{
    if (!pdo || !handle)
        return STATUS_INVALID_PARAMETER_;
    *handle = nullptr;
    return STATUS_INVALID_PARAMETER_;
}

static ULONG g_target_drips_state;

NTSTATUS NTAPI PoFxSetTargetDripsDevicePowerState(PDEVICE_OBJECT pdo,
                                                  ULONG state)
{
  if (!pdo || state > 5)
    return STATUS_INVALID_PARAMETER_;
  g_target_drips_state = state;
  return g_target_drips_state <= 5 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER_;
}

NTSTATUS NTAPI PoFxRegisterPluginEx(PVOID registration, ULONG64 flags,
                                    PVOID kernel_information)
{
  (void)flags;
  if (!registration || !kernel_information)
    return STATUS_INVALID_PARAMETER_;
  memset(kernel_information, 0, sizeof(ULONG));
  return STATUS_SUCCESS;
}

void NTAPI PoFxRegisterDripsWatchdogCallback(PVOID handle, PVOID callback, BOOLEAN include_children, PVOID context)
{
    device_of(handle, 0);
}

/* relations between components and devices: the related device needs a handle of the framework, none has one. */
NTSTATUS NTAPI PoFxAddComponentRelation(PVOID handle, ULONG component, PDEVICE_OBJECT device, PVOID *relation)
{
    POP_FX_DEVICE *d = handle;
    if (!d)
        return STATUS_INVALID_PARAMETER_1;
    if (component >= d->ComponentCount)
        return STATUS_INVALID_PARAMETER_2;
    return STATUS_INVALID_PARAMETER_3;
}

NTSTATUS NTAPI PoFxRemoveComponentRelation(PVOID handle, ULONG component, PDEVICE_OBJECT device, PVOID *relation)
{
    return PoFxAddComponentRelation(handle, component, device, relation);
}

NTSTATUS NTAPI PoFxAddDeviceRelation(PVOID handle, PDEVICE_OBJECT device, PVOID *relation, ULONG flags)
{
    if (!handle)
        return STATUS_INVALID_PARAMETER_1;
    return STATUS_INVALID_PARAMETER_2;
}

NTSTATUS NTAPI PoFxRemoveDeviceRelation(PVOID handle, PDEVICE_OBJECT device, PVOID *relation)
{
    return PoFxAddDeviceRelation(handle, device, relation, 0);
}
