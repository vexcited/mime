#include "../ntos.h"

/* the start i/o queue of a device, its controllers, and the dma adapter calls that go through the adapter's table. */
#define DOE_START_IO_DEFERRED 0x100
#define DOE_START_IO_NONCANCELABLE 0x200
#define DOE_START_NEXT_PACKET 0x20
#define DOE_START_NEXT_PACKET_BY_KEY 0x40
#define DOE_START_CANCELABLE 0x80
#define DOE_START_PENDING (DOE_START_NEXT_PACKET | DOE_START_NEXT_PACKET_BY_KEY | DOE_START_CANCELABLE)
#define IO_TYPE_CONTROLLER 2

static PDEVOBJ_EXTENSION extension_of(PDEVICE_OBJECT device)
{
    return device->DeviceObjectExtension;
}

static PIRP irp_of(PKDEVICE_QUEUE_ENTRY entry)
{
    return CONTAINING_RECORD(entry, IRP, Tail.Overlay.DeviceQueueEntry);
}

/* the irp goes to StartIo now when the device is idle, or waits in its queue, sorted by key when there is one. */
void NTAPI IoStartPacket(PDEVICE_OBJECT device, PIRP irp, PULONG key, PDRIVER_CANCEL cancel)
{
    KIRQL old = KfRaiseIrql(DISPATCH_LEVEL);
    KIRQL cancel_irql = 0;
    if (cancel) {
        cancel_irql = KeAcquireQueuedSpinLock(LockQueueIoCancelLock);
        irp->CancelRoutine = cancel;
    }
    BOOLEAN queued = key ? KeInsertByKeyDeviceQueue(&device->DeviceQueue, &irp->Tail.Overlay.DeviceQueueEntry, *key)
                         : KeInsertDeviceQueue(&device->DeviceQueue, &irp->Tail.Overlay.DeviceQueueEntry);
    if (!queued) {
        device->CurrentIrp = irp;
        if (cancel) {
            if (extension_of(device)->StartIoFlags & DOE_START_IO_NONCANCELABLE)
                irp->CancelRoutine = nullptr;
            KeReleaseQueuedSpinLock(LockQueueIoCancelLock, cancel_irql);
        }
        device->DriverObject->DriverStartIo(device, irp);
    } else if (cancel) {
        /* cancelled while it was queued: the cancel routine runs with the cancel lock held, as IoCancelIrp does. */
        if (irp->Cancel) {
            irp->CancelRoutine = nullptr;
            irp->CancelIrql = cancel_irql;
            cancel(device, irp);
        } else {
            KeReleaseQueuedSpinLock(LockQueueIoCancelLock, cancel_irql);
        }
    }
    KeLowerIrql(old);
}

static void start_next(PDEVICE_OBJECT device, BOOLEAN cancelable, BOOLEAN by_key, ULONG key)
{
    KIRQL irql = 0;
    if (cancelable)
        irql = KeAcquireQueuedSpinLock(LockQueueIoCancelLock);
    device->CurrentIrp = nullptr;
    PKDEVICE_QUEUE_ENTRY entry =
        by_key ? KeRemoveByKeyDeviceQueue(&device->DeviceQueue, key) : KeRemoveDeviceQueue(&device->DeviceQueue);
    if (!entry) {
        if (cancelable)
            KeReleaseQueuedSpinLock(LockQueueIoCancelLock, irql);
        return;
    }
    PIRP irp = irp_of(entry);
    device->CurrentIrp = irp;
    if (cancelable) {
        if (extension_of(device)->StartIoFlags & DOE_START_IO_NONCANCELABLE)
            irp->CancelRoutine = nullptr;
        KeReleaseQueuedSpinLock(LockQueueIoCancelLock, irql);
    }
    device->DriverObject->DriverStartIo(device, irp);
}

/*
 * IopStartNextPacketByKeyEx: with deferred start i/o, a call made from inside StartIo only notes what it asked for,
 * and the outermost call starts the next packet once StartIo returns, so StartIo never nests.
 */
static void start_next_deferred(PDEVICE_OBJECT device, ULONG key, ULONG flags)
{
    PDEVOBJ_EXTENSION ext = extension_of(device);
    for (;;) {
        if (__atomic_add_fetch(&ext->StartIoCount, 1, __ATOMIC_ACQ_REL) > 1) {
            ext->StartIoFlags |= flags;
            ext->StartIoKey = (LONG)key;
        } else {
            ext->StartIoFlags &= ~DOE_START_PENDING;
            ext->StartIoKey = 0;
            if (flags & DOE_START_NEXT_PACKET_BY_KEY)
                start_next(device, (flags & DOE_START_CANCELABLE) != 0, TRUE, key);
            else if (flags & DOE_START_NEXT_PACKET)
                start_next(device, (flags & DOE_START_CANCELABLE) != 0, FALSE, 0);
        }
        if (__atomic_sub_fetch(&ext->StartIoCount, 1, __ATOMIC_ACQ_REL) != 0)
            break;
        key = (ULONG)ext->StartIoKey;
        flags = ext->StartIoFlags & DOE_START_PENDING;
        if (!(flags & (DOE_START_NEXT_PACKET | DOE_START_NEXT_PACKET_BY_KEY)))
            break;
    }
}

void NTAPI IoStartNextPacket(PDEVICE_OBJECT device, BOOLEAN cancelable)
{
    if (extension_of(device)->StartIoFlags & DOE_START_IO_DEFERRED)
        start_next_deferred(device, 0, DOE_START_NEXT_PACKET | (cancelable ? DOE_START_CANCELABLE : 0));
    else
        start_next(device, cancelable, FALSE, 0);
}

void NTAPI IoStartNextPacketByKey(PDEVICE_OBJECT device, BOOLEAN cancelable, ULONG key)
{
    if (extension_of(device)->StartIoFlags & DOE_START_IO_DEFERRED)
        start_next_deferred(device, key, DOE_START_NEXT_PACKET_BY_KEY | (cancelable ? DOE_START_CANCELABLE : 0));
    else
        start_next(device, cancelable, TRUE, key);
}

void NTAPI IoSetStartIoAttributes(PDEVICE_OBJECT device, BOOLEAN deferred, BOOLEAN noncancelable)
{
    if (deferred)
        extension_of(device)->StartIoFlags |= DOE_START_IO_DEFERRED;
    if (noncancelable)
        extension_of(device)->StartIoFlags |= DOE_START_IO_NONCANCELABLE;
}

/* ------------------------------------------------------------------ controllers */

typedef struct _CONTROLLER_OBJECT {
    CSHORT Type;
    CSHORT Size;
    PVOID ControllerExtension;
    KDEVICE_QUEUE DeviceWaitQueue;
    ULONG Spare1;
    LARGE_INTEGER Spare2;
} CONTROLLER_OBJECT, *PCONTROLLER_OBJECT;
MIME_STATIC_ASSERT(sizeof(CONTROLLER_OBJECT) == 0x48, "CONTROLLER_OBJECT");

static POBJECT_TYPE g_controller_type;
static volatile LONG g_controller_state;

/* the type is made on first use, which windows does when the i/o manager starts. */
static POBJECT_TYPE controller_type(void)
{
    LONG state = 0;
    if (__atomic_compare_exchange_n(&g_controller_state, &state, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        OBJECT_TYPE_INITIALIZER init = {};
        init.ValidAccessMask = FILE_ALL_ACCESS;
        ObSetGenericMapping(&init, 0x120089, 0x120116, 0x1200A0, 0x1F01FF);
        g_controller_type = ObCreateObjectType(L"Controller", &init);
        __atomic_store_n(&g_controller_state, 2, __ATOMIC_RELEASE);
    }
    while (__atomic_load_n(&g_controller_state, __ATOMIC_ACQUIRE) != 2)
        KiPause();
    return g_controller_type;
}

PCONTROLLER_OBJECT NTAPI IoCreateController(ULONG size)
{
    POBJECT_TYPE type = controller_type();
    PCONTROLLER_OBJECT controller;
    if (!type || size > 0xFFFF - sizeof(CONTROLLER_OBJECT) ||
        !NT_SUCCESS(ObCreateObject(type, nullptr, KernelMode, sizeof(CONTROLLER_OBJECT) + size, (PVOID *)&controller)))
        return nullptr;
    memset(controller, 0, sizeof(CONTROLLER_OBJECT) + size);
    controller->Type = IO_TYPE_CONTROLLER;
    controller->Size = (CSHORT)(sizeof(CONTROLLER_OBJECT) + size);
    controller->ControllerExtension = controller + 1;
    KeInitializeDeviceQueue(&controller->DeviceWaitQueue);
    return controller;
}

void NTAPI IoFreeController(PCONTROLLER_OBJECT controller);

void NTAPI IoDeleteController(PCONTROLLER_OBJECT controller)
{
    ObDereferenceObject(controller);
}

/* the device waits in the controller's queue for its turn; the routine may keep the controller or give it back. */
void NTAPI IoAllocateController(PCONTROLLER_OBJECT controller, PDEVICE_OBJECT device, PDRIVER_CONTROL routine,
                                PVOID context)
{
    device->Queue.Wcb.DeviceRoutine = routine;
    device->Queue.Wcb.DeviceContext = context;
    if (!KeInsertDeviceQueue(&controller->DeviceWaitQueue, &device->Queue.Wcb.WaitQueueEntry) &&
        routine(device, device->CurrentIrp, nullptr, context) == DeallocateObject)
        IoFreeController(controller);
}

void NTAPI IoFreeController(PCONTROLLER_OBJECT controller)
{
    PKDEVICE_QUEUE_ENTRY entry;
    while ((entry = KeRemoveDeviceQueue(&controller->DeviceWaitQueue))) {
        PWAIT_CONTEXT_BLOCK wcb = CONTAINING_RECORD(entry, WAIT_CONTEXT_BLOCK, WaitQueueEntry);
        PDEVICE_OBJECT device = CONTAINING_RECORD(wcb, DEVICE_OBJECT, Queue.Wcb);
        if (wcb->DeviceRoutine(device, device->CurrentIrp, nullptr, wcb->DeviceContext) != DeallocateObject)
            break;
    }
}

/* ------------------------------------------------------------------ dma adapters */

/* DMA_OPERATIONS as the wdk lays it out, up to the calls the i/o manager forwards. */
typedef struct _DMA_OPERATIONS_HEAD {
    ULONG Size;
    PVOID PutDmaAdapter;
    PVOID AllocateCommonBuffer;
    PVOID FreeCommonBuffer;
    NTSTATUS(NTAPI *AllocateAdapterChannel)(PVOID adapter, PDEVICE_OBJECT device, ULONG map_registers,
                                            PDRIVER_CONTROL routine, PVOID context);
    BOOLEAN(NTAPI *FlushAdapterBuffers)(PVOID adapter, PMDL mdl, PVOID map_register_base, PVOID va, ULONG length,
                                        BOOLEAN write);
    void(NTAPI *FreeAdapterChannel)(PVOID adapter);
    void(NTAPI *FreeMapRegisters)(PVOID adapter, PVOID map_register_base, ULONG map_registers);
    PHYSICAL_ADDRESS(NTAPI *MapTransfer)(PVOID adapter, PMDL mdl, PVOID map_register_base, PVOID va,
                                         PULONG length, BOOLEAN write);
} DMA_OPERATIONS_HEAD;
MIME_FIELD_AT(DMA_OPERATIONS_HEAD, AllocateAdapterChannel, 0x20);
MIME_FIELD_AT(DMA_OPERATIONS_HEAD, MapTransfer, 0x40);

typedef struct _DMA_ADAPTER_HEAD {
    USHORT Version;
    USHORT Size;
    DMA_OPERATIONS_HEAD *DmaOperations;
} DMA_ADAPTER_HEAD;

static DMA_OPERATIONS_HEAD *operations(PVOID adapter)
{
    return ((DMA_ADAPTER_HEAD *)adapter)->DmaOperations;
}

NTSTATUS NTAPI IoAllocateAdapterChannel(PVOID adapter, PDEVICE_OBJECT device, ULONG map_registers,
                                        PDRIVER_CONTROL routine, PVOID context)
{
    return operations(adapter)->AllocateAdapterChannel(adapter, device, map_registers, routine, context);
}

BOOLEAN NTAPI IoFlushAdapterBuffers(PVOID adapter, PMDL mdl, PVOID map_register_base, PVOID va, ULONG length,
                                    BOOLEAN write)
{
    return operations(adapter)->FlushAdapterBuffers(adapter, mdl, map_register_base, va, length, write);
}

void NTAPI IoFreeAdapterChannel(PVOID adapter)
{
    operations(adapter)->FreeAdapterChannel(adapter);
}

void NTAPI IoFreeMapRegisters(PVOID adapter, PVOID map_register_base, ULONG map_registers)
{
    operations(adapter)->FreeMapRegisters(adapter, map_register_base, map_registers);
}

PHYSICAL_ADDRESS NTAPI IoMapTransfer(PVOID adapter, PMDL mdl, PVOID map_register_base, PVOID va, PULONG length,
                                     BOOLEAN write)
{
    return operations(adapter)->MapTransfer(adapter, mdl, map_register_base, va, length, write);
}
