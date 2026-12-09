#include "../ntos.h"

/*
 * the interrupts of devices. windows connects one through the vector input its hal gives for a vector, or through the
 * interrupt resources plug and play recorded for the device node of a physical device object. mime's hal has no
 * vector inputs and no device node has interrupt resources, so a connection gets the answer windows gives there and
 * no interrupt object is ever made.
 */
#define CONNECT_FULLY_SPECIFIED 1
#define CONNECT_LINE_BASED 2
#define CONNECT_MESSAGE_BASED 3
#define CONNECT_FULLY_SPECIFIED_GROUP 4
#define CONNECT_MESSAGE_BASED_PASSIVE 5
#define PNP_DETECTED_FATAL_ERROR 0xCA

typedef struct _KINTERRUPT *PKINTERRUPT;
typedef BOOLEAN(NTAPI *PKSERVICE_ROUTINE)(PKINTERRUPT interrupt, PVOID context);

typedef struct _GROUP_AFFINITY {
    KAFFINITY Mask;
    USHORT Group;
    USHORT Reserved[3];
} GROUP_AFFINITY, *PGROUP_AFFINITY;

typedef struct _IO_CONNECT_INTERRUPT_PARAMETERS {
    ULONG Version;
    union {
        struct {
            PDEVICE_OBJECT PhysicalDeviceObject;
            PKINTERRUPT *InterruptObject;
            PKSERVICE_ROUTINE ServiceRoutine;
            PVOID ServiceContext;
            PKSPIN_LOCK SpinLock;
            KIRQL SynchronizeIrql;
            BOOLEAN FloatingSave;
            BOOLEAN ShareVector;
            ULONG Vector;
            KIRQL Irql;
            ULONG InterruptMode;
            KAFFINITY ProcessorEnableMask;
            USHORT Group;
        } FullySpecified;
        struct {
            PDEVICE_OBJECT PhysicalDeviceObject;
            PKINTERRUPT *InterruptObject;
            PKSERVICE_ROUTINE ServiceRoutine;
            PVOID ServiceContext;
            PKSPIN_LOCK SpinLock;
            KIRQL SynchronizeIrql;
            BOOLEAN FloatingSave;
        } LineBased;
        struct {
            PDEVICE_OBJECT PhysicalDeviceObject;
            PVOID *ConnectionContext;
            PVOID MessageServiceRoutine;
            PVOID ServiceContext;
            PKSPIN_LOCK SpinLock;
            KIRQL SynchronizeIrql;
            BOOLEAN FloatingSave;
            PKSERVICE_ROUTINE FallBackServiceRoutine;
        } MessageBased;
    };
} IO_CONNECT_INTERRUPT_PARAMETERS, *PIO_CONNECT_INTERRUPT_PARAMETERS;
MIME_FIELD_AT(IO_CONNECT_INTERRUPT_PARAMETERS, FullySpecified.Vector, 0x34);
MIME_FIELD_AT(IO_CONNECT_INTERRUPT_PARAMETERS, FullySpecified.Group, 0x48);
MIME_FIELD_AT(IO_CONNECT_INTERRUPT_PARAMETERS, MessageBased.FallBackServiceRoutine, 0x38);

typedef struct _IO_DISCONNECT_INTERRUPT_PARAMETERS {
    ULONG Version;
    union {
        PVOID Generic;
        PKINTERRUPT InterruptObject;
    } ConnectionContext;
} IO_DISCONNECT_INTERRUPT_PARAMETERS, *PIO_DISCONNECT_INTERRUPT_PARAMETERS;

typedef IO_DISCONNECT_INTERRUPT_PARAMETERS IO_REPORT_INTERRUPT_ACTIVE_STATE_PARAMETERS;

extern struct {
    ULONG Version;
    PVOID Routines[162];
} HalPrivateDispatchTable;
#define HAL_GET_VECTOR_INPUT 22

KAFFINITY NTAPI KeQueryActiveProcessors(void);
USHORT NTAPI KeQueryActiveGroupCount(void);

static void require_passive(void)
{
    KIRQL irql = KeGetCurrentIrql();
    if (irql != PASSIVE_LEVEL)
        KeBugCheckEx(0x121, 1, irql, 0, 0);
}

/* KeVerifyGroupAffinity: some processors, all of them active ones of an active group. */
static BOOLEAN valid_affinity(const GROUP_AFFINITY *affinity)
{
    return affinity->Group < KeQueryActiveGroupCount() && affinity->Mask &&
           !(affinity->Mask & ~KeQueryActiveProcessors());
}

/* IopConnectInterruptFullySpecified: the hal finds the input behind the vector, then the interrupt is connected. */
static NTSTATUS connect_fully_specified(PKINTERRUPT *out, PKSERVICE_ROUTINE routine, ULONG vector, KIRQL irql,
                                        KIRQL synchronize, const GROUP_AFFINITY *affinity)
{
    if (!routine || !valid_affinity(affinity))
        return STATUS_INVALID_PARAMETER;
    if (synchronize && synchronize < irql)
        return STATUS_INVALID_PARAMETER;
    UCHAR input[0x20] = {};
    GROUP_AFFINITY target = *affinity;
    NTSTATUS status = ((NTSTATUS(NTAPI *)(ULONG, PGROUP_AFFINITY, PVOID))
                           HalPrivateDispatchTable.Routines[HAL_GET_VECTOR_INPUT])(vector, &target, input);
    if (!NT_SUCCESS(status))
        return status;
    /* a hal that knows the vector would come with interrupt objects of its own, which mime's kernel has none of. */
    *out = nullptr;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI IoConnectInterrupt(PKINTERRUPT *out, PKSERVICE_ROUTINE routine, PVOID context, PKSPIN_LOCK lock,
                                  ULONG vector, KIRQL irql, KIRQL synchronize, ULONG mode, BOOLEAN share,
                                  KAFFINITY processors, BOOLEAN floating_save)
{
    require_passive();
    GROUP_AFFINITY affinity = {.Mask = processors};
    return connect_fully_specified(out, routine, vector, irql, synchronize, &affinity);
}

/* IopConnectLineBasedInterrupt and IopConnectMessageBasedInterrupt: the device node keeps the resources. */
static NTSTATUS connect_from_device_node(PDEVICE_OBJECT pdo, PVOID routine)
{
    PDEVOBJ_EXTENSION ext = pdo ? pdo->DeviceObjectExtension : nullptr;
    if (!ext || !ext->DeviceNode || !routine)
        return STATUS_INVALID_PARAMETER;
    /* a device node mime made has no interrupt connection data among its properties. */
    return STATUS_NOT_FOUND;
}

NTSTATUS NTAPI IoConnectInterruptEx(PIO_CONNECT_INTERRUPT_PARAMETERS parameters)
{
    require_passive();
    ULONG version = parameters->Version;
    if (version == CONNECT_FULLY_SPECIFIED || version == CONNECT_FULLY_SPECIFIED_GROUP) {
        if (!parameters->FullySpecified.PhysicalDeviceObject || !parameters->FullySpecified.ServiceRoutine)
            return STATUS_INVALID_PARAMETER;
        KIRQL irql = parameters->FullySpecified.Irql, synchronize = parameters->FullySpecified.SynchronizeIrql;
        if (synchronize < irql)
            return STATUS_INVALID_PARAMETER;
        /* a passive level interrupt is only connected from the device's own resources. */
        if (!synchronize && !irql)
            return parameters->FullySpecified.SpinLock ? STATUS_INVALID_PARAMETER : STATUS_NOT_SUPPORTED;
        GROUP_AFFINITY affinity = {.Mask = parameters->FullySpecified.ProcessorEnableMask,
                                   .Group = version == CONNECT_FULLY_SPECIFIED_GROUP
                                                ? parameters->FullySpecified.Group
                                                : 0};
        return connect_fully_specified(parameters->FullySpecified.InterruptObject,
                                       parameters->FullySpecified.ServiceRoutine, parameters->FullySpecified.Vector,
                                       irql, synchronize, &affinity);
    }
    if (version == CONNECT_LINE_BASED) {
        *parameters->LineBased.InterruptObject = nullptr;
        return connect_from_device_node(parameters->LineBased.PhysicalDeviceObject,
                                        parameters->LineBased.ServiceRoutine);
    }
    if (version == CONNECT_MESSAGE_BASED || version == CONNECT_MESSAGE_BASED_PASSIVE) {
        NTSTATUS status = connect_from_device_node(parameters->MessageBased.PhysicalDeviceObject,
                                                   parameters->MessageBased.MessageServiceRoutine);
        if (NT_SUCCESS(status))
            return status;
        if (!parameters->MessageBased.FallBackServiceRoutine)
            return STATUS_NOT_SUPPORTED;
        *(PKINTERRUPT *)parameters->MessageBased.ConnectionContext = nullptr;
        status = connect_from_device_node(parameters->MessageBased.PhysicalDeviceObject,
                                          parameters->MessageBased.FallBackServiceRoutine);
        parameters->Version = CONNECT_LINE_BASED;
        return status;
    }
    parameters->Version = CONNECT_MESSAGE_BASED;
    return STATUS_NOT_SUPPORTED;
}

/*
 * the routines below take what a connection gave back. no connection succeeds here, so there is no interrupt object
 * to disconnect, mask or unmask; the versions are still checked as windows checks them.
 */
void NTAPI IoDisconnectInterrupt(PKINTERRUPT interrupt)
{
    require_passive();
    (void)interrupt;
}

void NTAPI IoDisconnectInterruptEx(PIO_DISCONNECT_INTERRUPT_PARAMETERS parameters)
{
    ULONG version = parameters->Version;
    if (version < CONNECT_FULLY_SPECIFIED || version > CONNECT_MESSAGE_BASED_PASSIVE)
        KeBugCheckEx(PNP_DETECTED_FATAL_ERROR, 9, version, 0, 0);
    if (version == CONNECT_FULLY_SPECIFIED || version == CONNECT_FULLY_SPECIFIED_GROUP)
        IoDisconnectInterrupt(parameters->ConnectionContext.InterruptObject);
}

static void report_state(IO_REPORT_INTERRUPT_ACTIVE_STATE_PARAMETERS *parameters)
{
    if (parameters->Version < CONNECT_FULLY_SPECIFIED || parameters->Version > CONNECT_FULLY_SPECIFIED_GROUP)
        KeBugCheckEx(PNP_DETECTED_FATAL_ERROR, 0xC, parameters->Version, 0, 0);
}

void NTAPI IoReportInterruptActive(IO_REPORT_INTERRUPT_ACTIVE_STATE_PARAMETERS *parameters)
{
    report_state(parameters);
}

void NTAPI IoReportInterruptInactive(IO_REPORT_INTERRUPT_ACTIVE_STATE_PARAMETERS *parameters)
{
    report_state(parameters);
}

NTSTATUS NTAPI IoGetAffinityInterrupt(PKINTERRUPT interrupt, PGROUP_AFFINITY affinity)
{
    (void)interrupt;
    memset(affinity, 0, sizeof(*affinity));
    return STATUS_INVALID_PARAMETER;
}

typedef struct _INTERRUPT_CONNECTION_REFERENCE {
    ULONG Version;
    ULONG ConnectionVersion;
    PDEVICE_OBJECT PhysicalDeviceObject;
    PVOID ConnectionContext;
} INTERRUPT_CONNECTION_REFERENCE;

/* the device node of the physical device moves the interrupt; a device without one is a fatal plug and play error. */
NTSTATUS NTAPI IoSteerInterrupt(INTERRUPT_CONNECTION_REFERENCE *connection, PULONG steering)
{
    require_passive();
    if (!connection || !steering || connection->Version != 0)
        return STATUS_UNSUCCESSFUL;
    PDEVICE_OBJECT pdo = connection->PhysicalDeviceObject;
    if (!pdo)
        return STATUS_UNSUCCESSFUL;
    PDEVOBJ_EXTENSION ext = pdo->DeviceObjectExtension;
    if (!ext->DeviceNode)
        KeBugCheckEx(PNP_DETECTED_FATAL_ERROR, 2, (ULONG_PTR)pdo, 0, 0);
    return STATUS_UNSUCCESSFUL;
}
