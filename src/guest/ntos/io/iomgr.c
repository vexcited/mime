/*
 * i/o manager core: drivers, devices, irps and the device parse routine
 * that turns object namespace lookups into IRP_MJ_CREATE requests.
 */
#include "../ntos.h"
#include <mime/ntse.h>

KI_ALMOSTRO POBJECT_TYPE IoDeviceObjectType;
KI_ALMOSTRO POBJECT_TYPE IoDriverObjectType;
KI_ALMOSTRO POBJECT_TYPE IoFileObjectTypeObject;

/* carried through ObLookupObjectName into IopParseDevice. */
typedef struct _OPEN_PACKET {
    ULONG Magic;
    ACCESS_MASK DesiredAccess;
    ULONG Disposition;
    ULONG Options;
    ULONG FileAttributes;
    ULONG ShareAccess;
    PFILE_OBJECT RelatedFile;
    IO_STATUS_BLOCK Iosb;
    BOOLEAN StatOnly; /* only the attributes of the name are wanted, see SL_OPEN_STAT_ONLY. */
    SD_BLOB *Creator; /* the creator's descriptor, given to a file the open creates. */
    BOOLEAN UserMode; /* a program asked, so the file system enforces the descriptors. */
    KPROCESSOR_MODE RequestorMode;
    BOOLEAN Checked;  /* the file system checked access and GrantedAccess is what the handle gets. */
    ACCESS_MASK GrantedAccess;
} OPEN_PACKET, *POPEN_PACKET;

#define OPEN_PACKET_MAGIC 0x4F50454Eu

NTSTATUS NTAPI IopInvalidDeviceRequest(PDEVICE_OBJECT device, PIRP irp)
{
    /* the drivers of mime leave the requests of their bus to this routine. */
    UCHAR major = IoGetCurrentIrpStackLocation(irp)->MajorFunction;
    if ((major == IRP_MJ_PNP || major == IRP_MJ_POWER ||
         major == IRP_MJ_SYSTEM_CONTROL) && IopPnpIsPhysicalDevice(device))
        return IopPnpBusDispatch(device, irp);
    irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

static void ready_device_objects(PDRIVER_OBJECT driver)
{
  for (PDEVICE_OBJECT d = driver->DeviceObject; d; d = d->NextDevice)
    d->Flags &= ~(ULONG)DO_DEVICE_INITIALIZING;
}

NTSTATUS IoCreateDriver(PCWSTR name, PDRIVER_INITIALIZE init, PDRIVER_OBJECT *out)
{
    PDRIVER_OBJECT driver;
    NTSTATUS status = ObCreateObject(IoDriverObjectType, nullptr, KernelMode,
                                     sizeof(DRIVER_OBJECT) + sizeof(DRIVER_EXTENSION), (PVOID *)&driver);
    if (!NT_SUCCESS(status))
        return status;
  memset(driver, 0, sizeof(DRIVER_OBJECT) + sizeof(DRIVER_EXTENSION));
  driver->Type = IO_TYPE_DRIVER;
  driver->Size = sizeof(DRIVER_OBJECT);
  driver->Flags = DRVO_BUILTIN_DRIVER;
  driver->DriverExtension = (PDRIVER_EXTENSION)(driver + 1);
  driver->DriverExtension->DriverObject = driver;
  driver->DriverInit = init;
  for (int i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
    driver->MajorFunction[i] = MiKernelInvalidDeviceRequest();
  if (!name) {
    MiBindDriverObject(driver);
    status = init(driver, nullptr);
    if (!NT_SUCCESS(status)) {
      ObDereferenceObject(driver);
      return status;
    }
    ready_device_objects(driver);
    if (out)
      *out = driver;
    return STATUS_SUCCESS;
  }
  UNICODE_STRING n;
  RtlInitUnicodeString(&n, name);
  driver->DriverName.Buffer = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, n.Length + sizeof(WCHAR), KI_TAG('I', 'o', 'D', 'n'));
  if (driver->DriverName.Buffer) {
    memcpy(driver->DriverName.Buffer, n.Buffer, n.Length + sizeof(WCHAR));
    driver->DriverName.Length = n.Length;
    driver->DriverName.MaximumLength = (USHORT)(n.Length + sizeof(WCHAR));
  }
  PCWSTR svc = name;
  for (PCWSTR p = name; *p; p++) {
    if (*p == L'\\')
      svc = p + 1;
  }
  UNICODE_STRING svc_name;
  RtlInitUnicodeString(&svc_name, svc);
  driver->DriverExtension->ServiceKeyName.Buffer = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, svc_name.Length + sizeof(WCHAR),
    KI_TAG('I', 'o', 'D', 'n'));
  if (driver->DriverExtension->ServiceKeyName.Buffer) {
    memcpy(driver->DriverExtension->ServiceKeyName.Buffer, svc_name.Buffer,
           svc_name.Length + sizeof(WCHAR));
    driver->DriverExtension->ServiceKeyName.Length = svc_name.Length;
    driver->DriverExtension->ServiceKeyName.MaximumLength =
      (USHORT)(svc_name.Length + sizeof(WCHAR));
  }
  MiBindDriverObject(driver);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &n, OBJ_PERMANENT | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);
  ObReferenceObject(driver);
  status = ObInsertObjectNamed(driver, &oa, 0, KernelMode, nullptr);
  WCHAR reg_buf[160];
  static const WCHAR reg_prefix[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\";
  ULONG plen = (ULONG)(RTL_NUMBER_OF(reg_prefix) - 1);
  ULONG slen = svc_name.Length / sizeof(WCHAR);
  if (plen + slen >= RTL_NUMBER_OF(reg_buf))
    slen = RTL_NUMBER_OF(reg_buf) - 1 - plen;
  memcpy(reg_buf, reg_prefix, plen * sizeof(WCHAR));
  memcpy(reg_buf + plen, svc_name.Buffer, slen * sizeof(WCHAR));
  reg_buf[plen + slen] = 0;
  UNICODE_STRING registry;
  RtlInitUnicodeString(&registry, reg_buf);
  status = init(driver, &registry);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(driver);
    return status;
  }
  ready_device_objects(driver);
  MiBindDriverObject(driver);
  if (out)
    *out = driver;
  else
    ObDereferenceObject(driver);
  return STATUS_SUCCESS;
}

KSPIN_LOCK IopDatabaseLock;

static PDEVOBJ_EXTENSION device_extension_of(PDEVICE_OBJECT device)
{
    return device->DeviceObjectExtension;
}

static BOOLEAN driver_ready_to_unload_locked(PDRIVER_OBJECT driver)
{
    if (!driver || !driver->DriverUnload || !driver->DriverSection)
        return FALSE;
    if (driver->Flags & DRVO_UNLOAD_INVOKED)
        return FALSE;
    if ((driver->Flags & DRVO_BASE_FILESYSTEM_DRIVER_) && driver->DeviceObject)
        return FALSE;
    for (PDEVICE_OBJECT d = driver->DeviceObject; d; d = d->NextDevice) {
        PDEVOBJ_EXTENSION ext = device_extension_of(d);
        if (d->ReferenceCount != 0 || d->AttachedDevice || (ext && (ext->ExtensionFlags & DOE_DELETE_PENDING)))
            return FALSE;
    }
    return TRUE;
}

BOOLEAN IopCheckUnloadDriver(PDRIVER_OBJECT driver)
{
    KIRQL irql;
    KeAcquireSpinLock(&IopDatabaseLock, &irql);
    if (driver->Flags & DRVO_UNLOAD_INVOKED) {
        KeReleaseSpinLock(&IopDatabaseLock, irql);
        return FALSE;
    }
    for (PDEVICE_OBJECT d = driver->DeviceObject; d; d = d->NextDevice) {
        PDEVOBJ_EXTENSION ext = device_extension_of(d);
        if (ext)
            ext->ExtensionFlags |= DOE_UNLOAD_PENDING;
    }
    BOOLEAN unload_now = driver_ready_to_unload_locked(driver);
    if (unload_now)
        driver->Flags |= DRVO_UNLOAD_INVOKED;
    KeReleaseSpinLock(&IopDatabaseLock, irql);
    return unload_now;
}

static void complete_unload_or_delete(PDEVICE_OBJECT device)
{
    KIRQL irql;
    KeAcquireSpinLock(&IopDatabaseLock, &irql);
    PDEVOBJ_EXTENSION ext = device_extension_of(device);
    PDRIVER_OBJECT driver = device->DriverObject;
    BOOLEAN do_delete = ext && (ext->ExtensionFlags & DOE_DELETE_PENDING) && device->ReferenceCount == 0 &&
                        !device->AttachedDevice;
    BOOLEAN had_unload_pending = ext && (ext->ExtensionFlags & DOE_UNLOAD_PENDING) != 0;
    if (do_delete) {
        ext->ExtensionFlags &= ~DOE_DELETE_PENDING;
        PDEVICE_OBJECT *link = &driver->DeviceObject;
        while (*link && *link != device)
            link = &(*link)->NextDevice;
        if (*link)
            *link = device->NextDevice;
        device->NextDevice = nullptr;
    }
    if (driver && (do_delete || had_unload_pending))
        ObReferenceObject(driver);
    KeReleaseSpinLock(&IopDatabaseLock, irql);

    if (do_delete) {
        PoRunDownDeviceObject(device);
        ObMakeTemporaryObject(device);
        ObDereferenceObject(device);
    }
    if (!driver || (!do_delete && !had_unload_pending))
        return;

    BOOLEAN do_unload = FALSE;
    if (had_unload_pending) {
        KeAcquireSpinLock(&IopDatabaseLock, &irql);
        if (driver_ready_to_unload_locked(driver)) {
            driver->Flags |= DRVO_UNLOAD_INVOKED;
            do_unload = TRUE;
        }
        KeReleaseSpinLock(&IopDatabaseLock, irql);
    }
    if (do_unload)
        IopCompleteDriverUnload(driver);
    else
        ObDereferenceObject(driver);
}

static void decrement_device_ref(PDEVICE_OBJECT device)
{
    KIRQL irql;
    KeAcquireSpinLock(&IopDatabaseLock, &irql);
    if (device->ReferenceCount > 0)
        device->ReferenceCount--;
    PDEVOBJ_EXTENSION ext = device_extension_of(device);
    BOOLEAN check = device->ReferenceCount == 0 && ext &&
                    (ext->ExtensionFlags & (DOE_UNLOAD_PENDING | DOE_DELETE_PENDING));
    BOOLEAN leaving = device->ReferenceCount == 0 && ext &&
                      (ext->ExtensionFlags & DOE_REMOVE_PENDING);
    KeReleaseSpinLock(&IopDatabaseLock, irql);
    if (check)
        complete_unload_or_delete(device);
    /* the removal of its stack waited for the last handle. */
    if (leaving)
        IopPnpDeviceClosed();
}

NTSTATUS NTAPI IoCreateDevice(PDRIVER_OBJECT driver, ULONG extension_size, PUNICODE_STRING name, ULONG type,
                              ULONG characteristics, BOOLEAN exclusive, PDEVICE_OBJECT *out)
{
    PDEVICE_OBJECT device;
    ULONG object_extension = sizeof(DEVICE_OBJECT) + ((extension_size + 15) & ~15u);
    ULONG size = object_extension + sizeof(DEVOBJ_EXTENSION);
    NTSTATUS status = ObCreateObject(IoDeviceObjectType, nullptr, KernelMode, size, (PVOID *)&device);
    if (!NT_SUCCESS(status))
        return status;
    memset(device, 0, size);
    device->Type = IO_TYPE_DEVICE;
    device->Size = (USHORT)(sizeof(DEVICE_OBJECT) + extension_size);
    device->ReferenceCount = 0;
    device->DriverObject = driver;
    device->DeviceType = type;
    device->Characteristics = characteristics;
    device->StackSize = 1;
    device->Flags = DO_DEVICE_INITIALIZING | (exclusive ? DO_EXCLUSIVE : 0) |
                    (name && name->Length ? DO_DEVICE_HAS_NAME : 0);
    device->AlignmentRequirement = 0;
    device->SectorSize = 512;
    if (extension_size)
        device->DeviceExtension = device + 1;
    PDEVOBJ_EXTENSION ext = (PDEVOBJ_EXTENSION)((PUCHAR)device + object_extension);
    ext->Type = IO_TYPE_DEVICE_OBJECT_EXTENSION;
    ext->Size = sizeof(*ext);
    ext->DeviceObject = device;
    device->DeviceObjectExtension = ext;
    KeInitializeEvent(&device->DeviceLock, SynchronizationEvent, TRUE);
    KIRQL irql;
    KeAcquireSpinLock(&IopDatabaseLock, &irql);
    device->NextDevice = driver->DeviceObject;
    driver->DeviceObject = device;
    KeReleaseSpinLock(&IopDatabaseLock, irql);
    if (name && name->Length) {
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, name, OBJ_PERMANENT | OBJ_KERNEL_HANDLE, nullptr, nullptr);
        ObReferenceObject(device);
        status = ObInsertObjectNamed(device, &oa, 0, KernelMode, nullptr);
        if (!NT_SUCCESS(status)) {
            KeAcquireSpinLock(&IopDatabaseLock, &irql);
            for (PDEVICE_OBJECT *link = &driver->DeviceObject; *link;
                 link = &(*link)->NextDevice) {
              if (*link == device) {
                *link = device->NextDevice;
                device->NextDevice = nullptr;
                break;
              }
            }
            KeReleaseSpinLock(&IopDatabaseLock, irql);
            ObDereferenceObject(device);
            return status;
        }
        IopPnpAttachDeviceNode(device, name);
    }
    *out = device;
    return STATUS_SUCCESS;
}

void NTAPI IoDeleteDevice(PDEVICE_OBJECT device)
{
    IopPnpDetachDeviceNode(device);
    KIRQL irql;
    KeAcquireSpinLock(&IopDatabaseLock, &irql);
    PDEVOBJ_EXTENSION ext = device_extension_of(device);
    if (ext)
        ext->ExtensionFlags |= DOE_DELETE_PENDING;
    BOOLEAN ready = device->ReferenceCount == 0 && !device->AttachedDevice;
    KeReleaseSpinLock(&IopDatabaseLock, irql);
    if (ready)
        complete_unload_or_delete(device);
}

PDEVICE_OBJECT NTAPI IoGetAttachedDevice(PDEVICE_OBJECT device)
{
    while (device->AttachedDevice)
        device = device->AttachedDevice;
    return device;
}

/* unload, delete and remove pending, and a removal under way. */
#define DOE_ATTACH_REFUSED 0x0Fu
#define DOE_START_PENDING_ 0x10u
#define MAX_ATTACH_STACK_SIZE 0x7D

PDEVICE_OBJECT NTAPI IoAttachDeviceToDeviceStack(PDEVICE_OBJECT source, PDEVICE_OBJECT target)
{
    KIRQL irql;
    KeAcquireSpinLock(&IopDatabaseLock, &irql);
    PDEVICE_OBJECT top = IoGetAttachedDevice(target);
    PDEVOBJ_EXTENSION top_ext = device_extension_of(top);
    if ((top->Flags & DO_DEVICE_INITIALIZING) ||
        (top_ext && (top_ext->ExtensionFlags & DOE_ATTACH_REFUSED)) ||
        top->StackSize >= MAX_ATTACH_STACK_SIZE) {
      KeReleaseSpinLock(&IopDatabaseLock, irql);
      return nullptr;
    }
    /* a device that has not started yet takes filters, which wait with it. */
    if (top_ext && device_extension_of(source))
      device_extension_of(source)->ExtensionFlags |=
        top_ext->ExtensionFlags & DOE_START_PENDING_;
    top->AttachedDevice = source;
    source->StackSize = (CCHAR)(top->StackSize + 1);
    if (top->AlignmentRequirement > source->AlignmentRequirement)
        source->AlignmentRequirement = top->AlignmentRequirement;
    if (device_extension_of(source))
        device_extension_of(source)->AttachedTo = top;
    KeReleaseSpinLock(&IopDatabaseLock, irql);
    return top;
}

void NTAPI IoDetachDevice(PDEVICE_OBJECT target)
{
    KIRQL irql;
    KeAcquireSpinLock(&IopDatabaseLock, &irql);
    PDEVICE_OBJECT above = target->AttachedDevice;
    if (above && device_extension_of(above))
        device_extension_of(above)->AttachedTo = nullptr;
    target->AttachedDevice = nullptr;
    PDEVOBJ_EXTENSION ext = device_extension_of(target);
    BOOLEAN check = target->ReferenceCount == 0 && ext &&
                    (ext->ExtensionFlags & (DOE_UNLOAD_PENDING | DOE_DELETE_PENDING));
    KeReleaseSpinLock(&IopDatabaseLock, irql);
    if (check)
        complete_unload_or_delete(target);
}

PDEVICE_OBJECT NTAPI IoGetLowerDeviceObject(PDEVICE_OBJECT device)
{
  KIRQL irql;
  PDEVICE_OBJECT lower = nullptr;
  KeAcquireSpinLock(&IopDatabaseLock, &irql);
  PDEVOBJ_EXTENSION ext = device_extension_of(device);
  if (ext) {
    ULONG flags = ext->ExtensionFlags;
    if ((flags & 0x0Fu) == 0 || ((flags & 0x0Eu) == 0 && ext->AttachedTo)) {
      lower = ext->AttachedTo;
      if (lower)
        ObReferenceObject(lower);
    }
  }
  KeReleaseSpinLock(&IopDatabaseLock, irql);
  return lower;
}

PDEVICE_OBJECT NTAPI IoGetDeviceAttachmentBaseRef(PDEVICE_OBJECT device)
{
  KIRQL irql;
  KeAcquireSpinLock(&IopDatabaseLock, &irql);
  PDEVOBJ_EXTENSION ext;
  while ((ext = device_extension_of(device)) && ext->AttachedTo)
    device = ext->AttachedTo;
  ObReferenceObject(device);
  KeReleaseSpinLock(&IopDatabaseLock, irql);
  return device;
}

PDEVICE_OBJECT NTAPI IoGetRelatedDeviceObject(PFILE_OBJECT file)
{
  PDEVICE_OBJECT dev = file->DeviceObject;
  if (file->Vpb && file->Vpb->DeviceObject)
    dev = file->Vpb->DeviceObject;
  else if (dev && dev->Vpb && (dev->Vpb->Flags & 1u) &&
           dev->Vpb->DeviceObject)
    dev = dev->Vpb->DeviceObject;
  return dev ? IoGetAttachedDevice(dev) : nullptr;
}

PIRP NTAPI IoAllocateIrp(CCHAR stack_size, BOOLEAN charge_quota)
{
    ULONG size = sizeof(IRP) + (ULONG)stack_size * sizeof(IO_STACK_LOCATION);
    PIRP irp = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('I', 'r', 'p', ' '));
    if (!irp)
        return nullptr;
    irp->Type = IO_TYPE_IRP;
    irp->Size = (USHORT)size;
    irp->StackCount = stack_size;
    irp->CurrentLocation = (CHAR)(stack_size + 1);
    InitializeListHead(&irp->ThreadListEntry);
    irp->Tail.Overlay.CurrentStackLocation = (PIO_STACK_LOCATION)(irp + 1) + stack_size;
    return irp;
}

static volatile LONG g_irp_list_lock;

void IopLinkThreadIrp(PIRP irp)
{
  if (!irp)
    return;
  PETHREAD thread = irp->Tail.Overlay.Thread
                      ? (PETHREAD)irp->Tail.Overlay.Thread
                      : PsCurrentThread();
  if (!thread || !thread->IrpList.Flink)
    return;
  ULONG64 state = KiAcquireRawLock(&g_irp_list_lock);
  if (!irp->ThreadListEntry.Flink || IsListEmpty(&irp->ThreadListEntry))
    InsertTailList(&thread->IrpList, &irp->ThreadListEntry);
  KiReleaseRawLock(&g_irp_list_lock, state);
}

void IopUnlinkThreadIrp(PIRP irp)
{
  if (!irp)
    return;
  ULONG64 state = KiAcquireRawLock(&g_irp_list_lock);
  if (irp->ThreadListEntry.Flink && irp->ThreadListEntry.Blink &&
      !IsListEmpty(&irp->ThreadListEntry)) {
    RemoveEntryList(&irp->ThreadListEntry);
    InitializeListHead(&irp->ThreadListEntry);
  }
  KiReleaseRawLock(&g_irp_list_lock, state);
}

void NTAPI IoFreeIrp(PIRP irp)
{
  IopUnlinkThreadIrp(irp);
  if ((irp->AllocationFlags & IRP_EXTENSION_POOL) &&
      irp->Tail.Overlay.IrpExtension)
    ExFreePool(irp->Tail.Overlay.IrpExtension);
  ExFreePool(irp);
}

/* the kernel's own image is never foreign, so its routines skip that search. */
static inline NTSTATUS call_irp_routine(PVOID routine, PDEVICE_OBJECT device,
                                        PIRP irp, PVOID context)
{
#ifdef __x86_64__
  if (HalBootInfo && (ULONG_PTR)routine - HalBootInfo->kernel_virt <
                       HalBootInfo->kernel_size)
    return ((PIO_COMPLETION_ROUTINE)routine)(device, irp, context);
#endif
  return (NTSTATUS)KiInvokeCallback4(routine, FALSE, (ULONG_PTR)device,
                                     (ULONG_PTR)irp, (ULONG_PTR)context, 0);
}

NTSTATUS FASTCALL IofCallDriver(PDEVICE_OBJECT device, PIRP irp)
{
  irp->CurrentLocation--;
  if (irp->CurrentLocation <= 0)
    KeBugCheckEx(0x00000035, (ULONG_PTR)irp, 0, 0, 0);
  PIO_STACK_LOCATION stack = --irp->Tail.Overlay.CurrentStackLocation;
  stack->DeviceObject = device;
  if (irp->Tail.Overlay.Thread && !(irp->Flags & IRP_ASSOCIATED_IRP))
    IopLinkThreadIrp(irp);
  PDRIVER_DISPATCH fn = device->DriverObject->MajorFunction[stack->MajorFunction];
  return call_irp_routine((PVOID)fn, device, irp, nullptr);
}

#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)

void FASTCALL IofCompleteRequest(PIRP irp, CCHAR boost)
{
    PIO_STACK_LOCATION top = (PIO_STACK_LOCATION)(irp + 1) + irp->StackCount;
    while (irp->Tail.Overlay.CurrentStackLocation < top) {
        PIO_STACK_LOCATION stack = irp->Tail.Overlay.CurrentStackLocation;
        irp->PendingReturned = (stack->Control & SL_PENDING_RETURNED) != 0;
        irp->CurrentLocation++;
        irp->Tail.Overlay.CurrentStackLocation++;
        BOOLEAN ok = NT_SUCCESS(irp->IoStatus.Status);
        if (stack->CompletionRoutine &&
            ((ok && (stack->Control & SL_INVOKE_ON_SUCCESS)) || (!ok && (stack->Control & SL_INVOKE_ON_ERROR)) ||
             (irp->Cancel && (stack->Control & SL_INVOKE_ON_CANCEL)))) {
            PDEVICE_OBJECT dev = irp->Tail.Overlay.CurrentStackLocation < top
                                     ? irp->Tail.Overlay.CurrentStackLocation->DeviceObject
                                     : nullptr;
            NTSTATUS st = call_irp_routine((PVOID)stack->CompletionRoutine,
                                           dev, irp, stack->Context);
            if (st == STATUS_MORE_PROCESSING_REQUIRED)
                return;
        }
    }
    IopUnlinkThreadIrp(irp);
    /* an associated irp goes with its mdls, and the last one to finish completes its master. */
    if (irp->Flags & IRP_ASSOCIATED_IRP) {
        PIRP master = irp->AssociatedIrp.MasterIrp;
        for (PMDL mdl = irp->MdlAddress, next; mdl; mdl = next) {
            next = mdl->Next;
            IoFreeMdl(mdl);
        }
        IoFreeIrp(irp);
        if (__atomic_sub_fetch(&master->AssociatedIrp.IrpCount, 1, __ATOMIC_ACQ_REL) == 0)
            IofCompleteRequest(master, boost);
        return;
    }
    if (irp->AllocationFlags & IRP_MIME_THREADED) {
        IopCompleteThreadedIrp(irp, boost);
        return;
    }
    if (irp->UserIosb)
        *irp->UserIosb = irp->IoStatus;
    if (irp->UserEvent)
        KeSetEvent(irp->UserEvent, boost, FALSE);
}

NTSTATUS IopSynchronousRequestMode(PFILE_OBJECT file, UCHAR major, UCHAR minor,
                                   PVOID buffer, ULONG length,
                                   PIO_STACK_LOCATION params,
                                   KPROCESSOR_MODE mode, PIO_STATUS_BLOCK iosb)
{
    PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
    PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    KEVENT event;
    KeInitializeEvent(&event, NotificationEvent, FALSE);
    IO_STATUS_BLOCK local = {};
    irp->UserEvent = &event;
    irp->UserIosb = &local;
    irp->UserBuffer = buffer;
    irp->AssociatedIrp.SystemBuffer = buffer;
    irp->RequestorMode = mode;
    irp->Tail.Overlay.Thread = PsCurrentThread();
    irp->Tail.Overlay.OriginalFileObject = file;
    irp->Flags = IRP_SYNCHRONOUS_API;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    if (params)
        *stack = *params;
    else
        memset(stack, 0, sizeof(*stack));
    stack->MajorFunction = major;
    stack->MinorFunction = minor;
    stack->FileObject = file;
    NTSTATUS status = IofCallDriver(device, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, nullptr);
        status = local.Status;
    } else {
        local = irp->IoStatus;
    }
    if (iosb)
        *iosb = local;
    IoFreeIrp(irp);
    return status;
}

NTSTATUS IopSynchronousRequest(PFILE_OBJECT file, UCHAR major, UCHAR minor, PVOID buffer, ULONG length,
                               PIO_STACK_LOCATION params, PIO_STATUS_BLOCK iosb)
{
    return IopSynchronousRequestMode(file, major, minor, buffer, length, params,
                                     KernelMode, iosb);
}

/* a device of a driver loaded from a file, which gets its buffers the way windows hands them over. */
BOOLEAN IopIsLoadedDriverDevice(PFILE_OBJECT file)
{
  PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
  if (!device || !device->DriverObject || !device->DriverObject->DriverStart)
    return FALSE;
  if (device->DriverObject->Flags & DRVO_BUILTIN_DRIVER)
    return FALSE;
  PKLDR_DATA_TABLE_ENTRY m =
    MiLookupModule((ULONG_PTR)device->DriverObject->DriverStart);
  return m && m != MiKernelModule() && !MiIsBackingModule(m) &&
         !MiIsSystemImageRecord(m);
}

/*
 * an mdl of the caller's buffer with its pages locked, like the one IoAllocateMdl and MmProbeAndLockPages make for
 * direct i/o. the pages are touched first, so a bad buffer fails here instead of raising.
 */
static PMDL lock_buffer(PVOID buffer, ULONG length, KPROCESSOR_MODE mode, LOCK_OPERATION operation, NTSTATUS *status)
{
    if (mode == UserMode) {
        ULONG_PTR start = (ULONG_PTR)buffer, end = start + length;
        if (end < start || end > MmUserProbeAddress) {
            *status = STATUS_ACCESS_VIOLATION;
            return nullptr;
        }
        for (ULONG_PTR va = start; va < end; va = (va & ~(ULONG_PTR)(PAGE_SIZE - 1)) + PAGE_SIZE) {
            UCHAR value;
            *status = KiCopyFromUser(&value, (PVOID)va, 1);
            if (NT_SUCCESS(*status) && operation != IoReadAccess)
                *status = KiCopyToUser((PVOID)va, &value, 1);
            if (!NT_SUCCESS(*status))
                return nullptr;
        }
    }
    PMDL mdl = IoAllocateMdl(buffer, length, FALSE, FALSE, nullptr);
    if (!mdl) {
        *status = STATUS_INSUFFICIENT_RESOURCES;
        return nullptr;
    }
    MmProbeAndLockPages(mdl, mode, operation);
    *status = STATUS_SUCCESS;
    return mdl;
}

/*
 * a loaded driver's request left pending on an overlapped handle: the irp, its pool copy and the caller's references
 * outlive the call, and a special kernel apc finishes it in the caller's thread when the driver completes, as windows'
 * IopCompleteRequest does. the driver may complete on another thread or at dispatch level, so nothing here touches the
 * caller's memory before the apc runs in its context.
 */
typedef struct DRIVER_ASYNC {
    PFILE_OBJECT File;
    PEPROCESS Process;
    PETHREAD Thread;
    PKEVENT Event;
    PVOID ApcRoutine;
    PVOID ApcContext;
    PIO_STATUS_BLOCK Iosb;
    PVOID UserBuffer;
    ULONG CopyBack;
    PUCHAR System;
    PMDL Mdl;
    UCHAR CountKind;
    KAPC Apc;
    IO_STATUS_BLOCK IoStatus;
} DRIVER_ASYNC;

/* frees the irp, the pool copy and the locked pages, and drops the references the request held. */
static void driver_async_release(DRIVER_ASYNC *a, PIRP irp)
{
    if (a->Mdl) {
        if (a->Mdl->MdlFlags & MDL_PAGES_LOCKED)
            MmUnlockPages(a->Mdl);
        IoFreeMdl(a->Mdl);
    }
    if (a->System)
        ExFreePool(a->System);
    if (irp)
        IoFreeIrp(irp);
    if (a->Event)
        ObDereferenceObject(a->Event);
    ObDereferenceObject(a->File);
    ObDereferenceObject(a->Thread);
    ObDereferenceObject(a->Process);
    ExFreePool(a);
}

/*
 * the completion itself, in the caller's thread at apc level: the buffered answer is copied back, the status block and
 * the file or named event are set, and the apc or the completion port is delivered, as the i/o manager does in context.
 */
static void NTAPI driver_async_apc(PKAPC apc, PKNORMAL_ROUTINE *normal, PVOID *context, PVOID *arg1, PVOID *arg2)
{
    (void)normal;
    (void)context;
    (void)arg2;
    DRIVER_ASYNC *a = CONTAINING_RECORD(apc, DRIVER_ASYNC, Apc);
    PIRP irp = (PIRP)*arg1;
    NTSTATUS status = a->IoStatus.Status;
    ULONG_PTR information = a->IoStatus.Information;
    if (a->System && a->CopyBack && a->UserBuffer && !NT_ERROR(status) && information) {
        ULONG n = information < a->CopyBack ? (ULONG)information : a->CopyBack;
        NTSTATUS copied = IopCopyToProcess(a->Process, a->UserBuffer, a->System, n);
        if (!NT_SUCCESS(copied)) {
            status = copied;
            information = 0;
        }
    }
    IopCountBytes(a->Process, a->CountKind, status, information);
    if (a->Iosb) {
        ULONG64 image[2];
        PVOID address;
        ULONG length = IopIosbImage(a->Iosb, status, information, &address, image);
        IopCopyToProcess(a->Process, address, image, length);
    }
    if (a->Event)
        KeSetEvent(a->Event, IO_NO_INCREMENT, FALSE);
    IopSignalFile(a->File);
    if (a->ApcRoutine)
        IopQueueCompletionApc(a->Thread, a->ApcRoutine, a->ApcContext, a->Iosb);
    else
        IopPostCompletion(a->File, a->ApcContext, status, information, FALSE);
    driver_async_release(a, irp);
}

/* the driver completed the irp: hand the finish to the caller's thread through a special kernel apc. */
static NTSTATUS NTAPI driver_async_complete(PDEVICE_OBJECT device, PIRP irp, PVOID context)
{
    (void)device;
    DRIVER_ASYNC *a = context;
    a->IoStatus = irp->IoStatus;
    KeInitializeApc(&a->Apc, &a->Thread->Tcb, OriginalApcEnvironment, driver_async_apc, nullptr, nullptr, KernelMode,
                    nullptr);
    if (!KeInsertQueueApc(&a->Apc, irp, nullptr, IO_NO_INCREMENT))
        driver_async_release(a, irp);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/*
 * like IopSynchronousServiceTail: the request goes down in the caller's mode with the buffers set up for it, and is
 * waited for when the driver leaves it pending. a buffered answer is copied back to the caller's buffer here, and the
 * pool and the locked pages are let go, as the completion of windows does in the caller's context. an overlapped handle
 * (async) does not wait: a request the driver pends returns STATUS_PENDING and is finished by driver_async_complete.
 */
static NTSTATUS driver_request(PFILE_OBJECT file, PIO_STACK_LOCATION params, ULONG flags, PUCHAR system, PMDL mdl,
                               PVOID user_buffer, ULONG copy_back, KPROCESSOR_MODE mode, PIO_STATUS_BLOCK iosb,
                               BOOLEAN async, HANDLE event, PVOID apc, PVOID apc_context, PIO_STATUS_BLOCK user_iosb)
{
    PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
    if (async) {
        DRIVER_ASYNC *a = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*a), KI_TAG('I', 'o', 'D', 'a'));
        PIRP airp = a ? IoAllocateIrp(device->StackSize, FALSE) : nullptr;
        PKEVENT ev = nullptr;
        NTSTATUS evst = (a && airp && event)
                            ? ObReferenceHandleFor(event, EVENT_MODIFY_STATE, ExEventType, mode, &ev)
                            : STATUS_SUCCESS;
        if (a && airp && NT_SUCCESS(evst)) {
            memset(a, 0, sizeof(*a));
            a->File = file;
            ObReferenceObject(file);
            a->Process = PsCurrentProcess();
            ObReferenceObject(a->Process);
            a->Thread = PsCurrentThread();
            ObReferenceObject(a->Thread);
            a->Event = ev;
            a->ApcRoutine = apc;
            a->ApcContext = apc_context;
            a->Iosb = user_iosb;
            a->UserBuffer = user_buffer;
            a->CopyBack = copy_back;
            a->System = system;
            a->Mdl = mdl;
            a->CountKind = IopTakeCountKind();
            if (!ev && !(file->Flags & FO_SKIP_SET_EVENT))
                KeClearEvent(&file->Event);
            airp->UserBuffer = user_buffer;
            airp->AssociatedIrp.SystemBuffer = system;
            airp->MdlAddress = mdl;
            airp->RequestorMode = mode;
            airp->Tail.Overlay.Thread = PsCurrentThread();
            airp->Tail.Overlay.OriginalFileObject = file;
            airp->Flags = flags;
            PIO_STACK_LOCATION astack = IoGetNextIrpStackLocation(airp);
            UCHAR amajor = params->MajorFunction;
            *astack = *params;
            astack->MajorFunction = amajor;
            astack->FileObject = file;
            IoSetCompletionRoutine(airp, driver_async_complete, a, TRUE, TRUE, TRUE);
            IofCallDriver(device, airp);
            return STATUS_PENDING;
        }
        if (ev)
            ObDereferenceObject(ev);
        if (airp)
            IoFreeIrp(airp);
        if (a)
            ExFreePool(a);
        /* could not set up the asynchronous completion: wait for the answer below. */
    }
    NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;
    PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
    IO_STATUS_BLOCK local = {};
    if (irp) {
        KEVENT event_obj;
        KeInitializeEvent(&event_obj, NotificationEvent, FALSE);
        irp->UserEvent = &event_obj;
        irp->UserIosb = &local;
        irp->UserBuffer = user_buffer;
        irp->AssociatedIrp.SystemBuffer = system;
        irp->MdlAddress = mdl;
        irp->RequestorMode = mode;
        irp->Tail.Overlay.Thread = PsCurrentThread();
        irp->Tail.Overlay.OriginalFileObject = file;
        irp->Flags = flags | ((file->Flags & FO_SYNCHRONOUS_IO) ? IRP_SYNCHRONOUS_API : 0);
        PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
        UCHAR major = params->MajorFunction;
        *stack = *params;
        stack->MajorFunction = major;
        stack->FileObject = file;
        status = IofCallDriver(device, irp);
        if (status == STATUS_PENDING) {
            KeWaitForSingleObject(&event_obj, Executive, KernelMode, FALSE, nullptr);
            status = local.Status;
        } else {
            local = irp->IoStatus;
        }
        IoFreeIrp(irp);
    } else {
        local.Status = status;
    }
    if (system && copy_back && !NT_ERROR(local.Status) && local.Information) {
        ULONG n = local.Information < copy_back ? (ULONG)local.Information : copy_back;
        NTSTATUS copied = mode == UserMode ? KiCopyToUser(user_buffer, system, n) : (memcpy(user_buffer, system, n), STATUS_SUCCESS);
        if (!NT_SUCCESS(copied))
            status = local.Status = copied;
    }
    if (mdl) {
        if (mdl->MdlFlags & MDL_PAGES_LOCKED)
            MmUnlockPages(mdl);
        IoFreeMdl(mdl);
    }
    if (system)
        ExFreePool(system);
    *iosb = local;
    return status;
}

/*
 * a read or a write of a loaded driver's device, set up like IopReadFile and NtWriteFile: a buffered device gets a copy
 * in pool, a direct one an mdl of the caller's pages, and the others the caller's own buffer.
 */
NTSTATUS IopDriverReadWrite(PFILE_OBJECT file, BOOLEAN write, PVOID buffer, ULONG length, LONGLONG offset, ULONG key,
                            KPROCESSOR_MODE mode, PIO_STATUS_BLOCK iosb)
{
    PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
    PUCHAR system = nullptr;
    PMDL mdl = nullptr;
    ULONG flags = write ? IRP_WRITE_OPERATION : IRP_READ_OPERATION;
    NTSTATUS status = STATUS_SUCCESS;
    if (length && (device->Flags & DO_BUFFERED_IO)) {
        system = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, KI_TAG('I', 'o', 'S', 'b'));
        if (!system)
            status = STATUS_INSUFFICIENT_RESOURCES;
        else if (write)
            status = mode == UserMode ? KiCopyFromUser(system, buffer, length) : (memcpy(system, buffer, length), STATUS_SUCCESS);
        flags |= IRP_BUFFERED_IO | IRP_DEALLOCATE_BUFFER | (write ? 0 : IRP_INPUT_OPERATION);
    } else if (length && (device->Flags & DO_DIRECT_IO)) {
        mdl = lock_buffer(buffer, length, mode, write ? IoReadAccess : IoWriteAccess, &status);
    }
    if (!NT_SUCCESS(status)) {
        if (system)
            ExFreePool(system);
        iosb->Status = status;
        iosb->Information = 0;
        return status;
    }
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.MajorFunction = write ? IRP_MJ_WRITE : IRP_MJ_READ;
    params.Parameters.Read.Length = length;
    params.Parameters.Read.Key = key;
    params.Parameters.Read.ByteOffset.QuadPart = offset;
    return driver_request(file, &params, flags, system, mdl, buffer, write ? 0 : length, mode, iosb, FALSE, nullptr,
                          nullptr, nullptr, nullptr);
}

/*
 * a control request of a loaded driver's device, with the buffers of its transfer method as IopXxxControlFile sets them:
 * buffered requests share one pool copy, direct ones copy the input and lock the output, and the rest pass the
 * caller's pointers.
 */
#define SL_READ_ACCESS_GRANTED 0x01
#define SL_WRITE_ACCESS_GRANTED 0x04

NTSTATUS IopDriverControl(PFILE_OBJECT file, UCHAR major, ULONG code, PVOID input, ULONG in_len, PVOID output,
                          ULONG out_len, KPROCESSOR_MODE mode, ACCESS_MASK rights, PIO_STATUS_BLOCK iosb,
                          BOOLEAN async, HANDLE event, PVOID apc, PVOID apc_context, PIO_STATUS_BLOCK user_iosb)
{
    ULONG method = code & 3, flags = 0, copy_back = 0;
    PUCHAR system = nullptr;
    PMDL mdl = nullptr;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG size = method == METHOD_BUFFERED ? (in_len > out_len ? in_len : out_len) : method == METHOD_NEITHER ? 0 : in_len;
    if (size) {
        system = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('I', 'o', 'S', 'b'));
        if (!system)
            status = STATUS_INSUFFICIENT_RESOURCES;
        else if (in_len)
            status = mode == UserMode ? KiCopyFromUser(system, input, in_len) : (memcpy(system, input, in_len), STATUS_SUCCESS);
        flags |= IRP_BUFFERED_IO | IRP_DEALLOCATE_BUFFER;
        if (method == METHOD_BUFFERED && out_len) {
            flags |= IRP_INPUT_OPERATION;
            copy_back = out_len;
        }
    }
    if (NT_SUCCESS(status) && out_len && (method == METHOD_IN_DIRECT || method == METHOD_OUT_DIRECT))
        mdl = lock_buffer(output, out_len, mode, method == METHOD_IN_DIRECT ? IoReadAccess : IoWriteAccess, &status);
    if (!NT_SUCCESS(status)) {
        if (system)
            ExFreePool(system);
        iosb->Status = status;
        iosb->Information = 0;
        return status;
    }
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.MajorFunction = major;
    /* what the handle may do, for IoValidateDeviceIoControlAccess. */
    params.Flags = (rights & FILE_READ_DATA ? SL_READ_ACCESS_GRANTED : 0) |
                   (rights & FILE_WRITE_DATA ? SL_WRITE_ACCESS_GRANTED : 0);
    params.Parameters.DeviceIoControl.IoControlCode = code;
    params.Parameters.DeviceIoControl.InputBufferLength = in_len;
    params.Parameters.DeviceIoControl.OutputBufferLength = out_len;
    if (method == METHOD_NEITHER)
        params.Parameters.DeviceIoControl.Type3InputBuffer = input;
    return driver_request(file, &params, flags, system, mdl, output, copy_back, mode, iosb, async, event, apc,
                          apc_context, user_iosb);
}

NTSTATUS IoReadFileObject(PFILE_OBJECT file, PVOID buffer, ULONG length, ULONG64 offset, PULONG read)
{
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.Read.Length = length;
    params.Parameters.Read.ByteOffset.QuadPart = (LONGLONG)offset;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status = IopSynchronousRequest(file, IRP_MJ_READ, 0, buffer, length, &params, &iosb);
    if (read)
        *read = NT_SUCCESS(status) ? (ULONG)iosb.Information : 0;
    return status;
}

NTSTATUS IoWriteFileObject(PFILE_OBJECT file, const void *buffer, ULONG length, ULONG64 offset, PULONG written)
{
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.Write.Length = length;
    params.Parameters.Write.ByteOffset.QuadPart = (LONGLONG)offset;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status = IopSynchronousRequest(file, IRP_MJ_WRITE, 0, (PVOID)buffer, length, &params, &iosb);
    if (written)
        *written = NT_SUCCESS(status) ? (ULONG)iosb.Information : 0;
    return status;
}

NTSTATUS IoQueryFileSize(PFILE_OBJECT file, ULONG64 *size)
{
    FILE_STANDARD_INFORMATION info;
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.QueryFile.Length = sizeof(info);
    params.Parameters.QueryFile.FileInformationClass = FileStandardInformation;
    NTSTATUS status = IopSynchronousRequest(file, IRP_MJ_QUERY_INFORMATION, 0, &info, sizeof(info), &params, nullptr);
    if (NT_SUCCESS(status))
        *size = (ULONG64)info.EndOfFile.QuadPart;
    return status;
}

static NTSTATUS parse_device(PVOID object, PVOID type, ULONG attributes, PUNICODE_STRING complete,
                             PUNICODE_STRING remaining, PVOID context, PVOID *found)
{
    PDEVICE_OBJECT device = object;
    POPEN_PACKET op = context;
    if (!op || op->Magic != OPEN_PACKET_MAGIC) {
        if (remaining->Length)
            return STATUS_OBJECT_PATH_NOT_FOUND;
        ObReferenceObject(device);
        *found = device;
        return STATUS_SUCCESS;
    }
    KIRQL irql;
    KeAcquireSpinLock(&IopDatabaseLock, &irql);
    PDEVOBJ_EXTENSION ext = device_extension_of(device);
    if (ext && (ext->ExtensionFlags & (DOE_UNLOAD_PENDING | DOE_DELETE_PENDING |
                                       DOE_REMOVE_PENDING))) {
        KeReleaseSpinLock(&IopDatabaseLock, irql);
        return STATUS_NO_SUCH_DEVICE;
    }
    if ((device->Flags & DO_EXCLUSIVE) && device->ReferenceCount > 0 &&
        op->RequestorMode == UserMode) {
        KeReleaseSpinLock(&IopDatabaseLock, irql);
        return STATUS_ACCESS_DENIED;
    }
    device->ReferenceCount++;
    KeReleaseSpinLock(&IopDatabaseLock, irql);

    if (op->UserMode &&
        ((device->Characteristics & FILE_DEVICE_SECURE_OPEN) ||
         !remaining->Length)) {
        SD_BLOB *dev_sd = nullptr;
        ObReferenceSecurity(device, &dev_sd);
        if (dev_sd) {
            ACCESS_MASK dev_granted = 0;
            NTSTATUS sec_status = SeCheckAccess(
                dev_sd, IoFileObjectTypeObject->Init.GenericMapping,
                op->DesiredAccess, 0, 0, &dev_granted);
            SeSdDereference(dev_sd);
            if (!NT_SUCCESS(sec_status)) {
                decrement_device_ref(device);
                return sec_status;
            }
        }
    }

    PFILE_OBJECT file;
    NTSTATUS status = ObCreateObject(IoFileObjectTypeObject, nullptr, KernelMode, sizeof(FILE_OBJECT), (PVOID *)&file);
    if (!NT_SUCCESS(status)) {
        decrement_device_ref(device);
        return status;
    }
    memset(file, 0, sizeof(*file));
    file->Type = IO_TYPE_FILE;
    file->Size = sizeof(FILE_OBJECT);
    file->DeviceObject = device;
    if (device->Vpb && (device->Vpb->Flags & 1u) && device->Vpb->DeviceObject)
      file->Vpb = device->Vpb;
    file->RelatedFileObject = op->RelatedFile;
    if (op->RelatedFile)
        ObReferenceObject(op->RelatedFile);
    KeInitializeEvent(&file->Lock, SynchronizationEvent, FALSE);
    KeInitializeEvent(&file->Event, NotificationEvent, FALSE);
    if (op->Options & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT))
        file->Flags |= FO_SYNCHRONOUS_IO;
    if (op->Options & FILE_NO_INTERMEDIATE_BUFFERING)
        file->Flags |= FO_NO_INTERMEDIATE_BUFFERING;
    if (op->Options & FILE_DELETE_ON_CLOSE)
        file->Flags |= FO_DELETE_ON_CLOSE;
    file->ReadAccess = (op->DesiredAccess & (FILE_READ_DATA | GENERIC_READ | GENERIC_ALL | MAXIMUM_ALLOWED)) != 0;
    file->WriteAccess = (op->DesiredAccess & (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL)) != 0;
    file->DeleteAccess = (op->DesiredAccess & DELETE) != 0;
    if (file->ReadAccess || file->WriteAccess || file->DeleteAccess) {
        file->SharedRead = (op->ShareAccess & FILE_SHARE_READ) != 0;
        file->SharedWrite = (op->ShareAccess & FILE_SHARE_WRITE) != 0;
        file->SharedDelete = (op->ShareAccess & FILE_SHARE_DELETE) != 0;
    }
    /* an append-only handle writes at the end of the file, whatever offset the write names. */
    if ((op->DesiredAccess & FILE_APPEND_DATA) &&
        !(op->DesiredAccess & (FILE_WRITE_DATA | GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED)))
        file->Flags |= FO_APPEND_ONLY;
    if (remaining->Length) {
        file->FileName.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, remaining->Length + sizeof(WCHAR), KI_TAG('I', 'o', 'F', 'n'));
        if (!file->FileName.Buffer) {
            file->DeviceObject = nullptr;
            ObDereferenceObject(file);
            decrement_device_ref(device);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        memcpy(file->FileName.Buffer, remaining->Buffer, remaining->Length);
        file->FileName.Buffer[remaining->Length / sizeof(WCHAR)] = 0;
        file->FileName.Length = remaining->Length;
        file->FileName.MaximumLength = (USHORT)(remaining->Length + sizeof(WCHAR));
    }

    ACCESS_STATE access_state;
    AUX_ACCESS_DATA aux_access;
    SeCreateAccessState(&access_state, &aux_access, op->DesiredAccess,
                        (PGENERIC_MAPPING)IoFileObjectTypeObject->Init.GenericMapping);
    IO_SECURITY_CONTEXT security = {};
    security.AccessState = &access_state;
    security.DesiredAccess = op->DesiredAccess;
    security.SecurityDescriptor = op->Creator;
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.Create.SecurityContext = &security;
    params.Parameters.Create.Options = (op->Disposition << 24) | (op->Options & 0x00FFFFFF);
    params.Parameters.Create.FileAttributes = (USHORT)op->FileAttributes;
    params.Parameters.Create.ShareAccess = (USHORT)op->ShareAccess;
    if (op->StatOnly)
        params.Flags |= SL_OPEN_STAT_ONLY;
    if (op->UserMode)
        params.Flags |= SL_FORCE_ACCESS_CHECK;
    /* extended attributes travel as the system buffer of the request, the way they do in windows. */
    PETHREAD creator_thread = PsCurrentThread();
    params.Parameters.Create.EaLength = creator_thread->CreateEaLength;
    status = IopSynchronousRequestMode(file, IRP_MJ_CREATE, 0,
                                       creator_thread->CreateEa,
                                       creator_thread->CreateEaLength,
                                       &params, op->RequestorMode, &op->Iosb);
    SeDeleteAccessState(&access_state);
    op->Checked = security.Checked;
    op->GrantedAccess = security.GrantedAccess;
    if (status == STATUS_REPARSE) {
        /* a link on the way: the file system put the whole name that the open goes on with in the file object. */
        PWSTR text = file->FileName.Buffer;
        USHORT length = file->FileName.Length;
        file->FileName.Buffer = nullptr;
        file->FileName.Length = file->FileName.MaximumLength = 0;
        file->DeviceObject = nullptr; /* never opened, no close irp. */
        ObDereferenceObject(file);
        decrement_device_ref(device);
        complete->Buffer = text;
        complete->Length = length;
        complete->MaximumLength = (USHORT)(length + sizeof(WCHAR));
        return STATUS_REPARSE;
    }
    if (!NT_SUCCESS(status)) {
        file->DeviceObject = nullptr; /* never opened, no close irp. */
        ObDereferenceObject(file);
        decrement_device_ref(device);
        return status;
    }
    file->Flags |= FO_HANDLE_CREATED;
    *found = file;
    return STATUS_SUCCESS;
}

static void file_close(PEPROCESS process, PVOID object, ULONG handle_count)
{
    PFILE_OBJECT file = object;
    FsLocksCleanup(file, process);
    /* the last handle's cleanup is an operation of the thread that closes it. */
    if (handle_count == 1)
        IopCountProcessOperation(PsCurrentProcess(), IO_COUNT_OTHER);
    if (handle_count == 1 && file->DeviceObject)
        IopSynchronousRequest(file, IRP_MJ_CLEANUP, 0, nullptr, 0, nullptr, nullptr);
}

void FsRtlpFreeFileObjectExtension(PFILE_OBJECT file);

#define FO_STREAM_FILE_ 0x00000100

static void file_delete(PVOID object)
{
    PFILE_OBJECT file = object;
    PDEVICE_OBJECT device = file->DeviceObject;
    BOOLEAN created = (file->Flags & FO_HANDLE_CREATED) != 0;
    BOOLEAN stream = (file->Flags & FO_STREAM_FILE_) != 0;
    if (device && created)
        IopSynchronousRequest(file, IRP_MJ_CLOSE, 0, nullptr, 0, nullptr, nullptr);
    if (file->RelatedFileObject)
        ObDereferenceObject(file->RelatedFileObject);
    if (file->FileName.Buffer)
        ExFreePool(file->FileName.Buffer);
    IopReleaseCompletion(file);
    FsRtlpFreeFileObjectExtension(file);
    if (device && created && !stream)
        decrement_device_ref(device);
}

static PVOID file_wait_object(PVOID object)
{
    return &((PFILE_OBJECT)object)->Event;
}

/*
 * a file's descriptor belongs to its file system: a query returns the whole descriptor as a reference in the status
 * block's information, a set passes the whole new one as the first argument. for a device that does not answer, the
 * object manager keeps the descriptor on the file object.
 */
static NTSTATUS file_get_security(PVOID object, PVOID *blob)
{
    PFILE_OBJECT file = object;
    *blob = nullptr;
    if (!file->DeviceObject)
        return STATUS_INVALID_DEVICE_REQUEST;
    IO_STATUS_BLOCK io = {};
    NTSTATUS status = IopSynchronousRequest(file, IRP_MJ_QUERY_SECURITY, 0, nullptr, 0, nullptr, &io);
    if (NT_SUCCESS(status))
        *blob = (PVOID)io.Information;
    return status;
}

static NTSTATUS file_put_security(PVOID object, PVOID blob)
{
    PFILE_OBJECT file = object;
    if (!file->DeviceObject)
        return STATUS_INVALID_DEVICE_REQUEST;
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.Others.Argument1 = blob;
    return IopSynchronousRequest(file, IRP_MJ_SET_SECURITY, 0, nullptr, 0, &params, nullptr);
}

/* the open goes on with the name that a link gave, which is a whole one. */
static NTSTATUS follow_reparse(PUNICODE_STRING name, ULONG attributes, KPROCESSOR_MODE mode, POPEN_PACKET op, PVOID *found)
{
    NTSTATUS status = ObLookupObjectName(name, nullptr, attributes, nullptr, mode, op, found);
    ExFreePool(name->Buffer);
    return status;
}

static NTSTATUS create_file(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                            ULONG file_attributes, ULONG share, ULONG disposition, ULONG options, KPROCESSOR_MODE mode,
                            SD_BLOB *creator, BOOLEAN stat_only, BOOLEAN force_check)
{
    OPEN_PACKET op;
    memset(&op, 0, sizeof(op));
    op.Magic = OPEN_PACKET_MAGIC;
    op.StatOnly = stat_only;
    op.Creator = creator;
    op.DesiredAccess = access;
    op.Disposition = disposition;
    op.Options = options;
    op.FileAttributes = file_attributes;
    op.ShareAccess = share;
    op.UserMode = mode == UserMode || force_check;
    op.RequestorMode = mode;
    PFILE_OBJECT related = nullptr;
    if (attributes->RootDirectory) {
        NTSTATUS st = ObReferenceHandle(attributes->RootDirectory, nullptr, mode, (PVOID *)&related, nullptr);
        if (!NT_SUCCESS(st))
            return st;
        if (OBJECT_TO_HEADER(related)->Type == IoFileObjectTypeObject && (options & FILE_OPEN_BY_FILE_ID) &&
            attributes->ObjectName) {
            /* a file id is not a path: the file system gets it as it is, and the related file only names the volume. */
            UNICODE_STRING remaining = *attributes->ObjectName;
            PVOID found;
            NTSTATUS st = parse_device(related->DeviceObject, nullptr, attributes->Attributes, &remaining, &remaining, &op, &found);
            ObDereferenceObject(related);
            if (iosb)
                *iosb = op.Iosb;
            if (!NT_SUCCESS(st))
                return st;
            return ObInsertObject(found, op.Checked ? op.GrantedAccess : access,
                                  mode == UserMode ? (attributes->Attributes & ~OBJ_KERNEL_HANDLE) : attributes->Attributes, handle);
        }
        if (OBJECT_TO_HEADER(related)->Type == IoFileObjectTypeObject) {
            /* relative opens: prepend the related file name and open on its device. */
            PFILE_OBJECT rel = related;
            UNICODE_STRING *name = attributes->ObjectName;
            ULONG total = rel->FileName.Length + sizeof(WCHAR) + (name ? name->Length : 0);
            PWSTR buf = ExAllocatePool2(POOL_FLAG_PAGED, total + sizeof(WCHAR), KI_TAG('I', 'o', 'R', 'l'));
            if (!buf) {
                ObDereferenceObject(related);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            ULONG n = rel->FileName.Length / sizeof(WCHAR);
            memcpy(buf, rel->FileName.Buffer, rel->FileName.Length);
            if (name && name->Length) {
                if (n == 0 || buf[n - 1] != '\\')
                    buf[n++] = '\\';
                memcpy(buf + n, name->Buffer, name->Length);
                n += name->Length / sizeof(WCHAR);
            }
            buf[n] = 0;
            UNICODE_STRING remaining = {(USHORT)(n * 2), (USHORT)(n * 2 + 2), buf};
            PVOID found;
            /* the driver also gets the related file, as on windows, which the console driver opens relative to. */
            op.RelatedFile = rel;
            NTSTATUS st = parse_device(rel->DeviceObject, nullptr, attributes->Attributes, &remaining, &remaining, &op, &found);
            op.RelatedFile = nullptr;
            ExFreePool(buf);
            if (st == STATUS_REPARSE)
                st = follow_reparse(&remaining, attributes->Attributes, mode, &op, &found);
            ObDereferenceObject(related);
            if (iosb)
                *iosb = op.Iosb;
            if (!NT_SUCCESS(st))
                return st;
            return ObInsertObject(found, op.Checked ? op.GrantedAccess : access,
                                  mode == UserMode ? (attributes->Attributes & ~OBJ_KERNEL_HANDLE) : attributes->Attributes, handle);
        }
        ObDereferenceObject(related);
    }
    PVOID found;
    NTSTATUS status = ObLookupObjectName(attributes->ObjectName, attributes->RootDirectory, attributes->Attributes,
                                         nullptr, mode, &op, &found);
    if (iosb)
        *iosb = op.Iosb;
    if (!NT_SUCCESS(status))
        return status;
    if (OBJECT_TO_HEADER(found)->Type != IoFileObjectTypeObject) {
        /* Object directories have no file attributes. */
        NTSTATUS mismatch = stat_only && OBJECT_TO_HEADER(found)->Type == ObDirectoryType ? STATUS_OBJECT_NAME_INVALID
                                                                                          : STATUS_OBJECT_TYPE_MISMATCH;
        ObDereferenceObject(found);
        return mismatch;
    }
    ULONG attrs = attributes->Attributes;
    if (mode == UserMode)
        attrs &= ~OBJ_KERNEL_HANDLE;
    return ObInsertObject(found, op.Checked ? op.GrantedAccess : access, attrs, handle);
}

static NTSTATUS create_file_captured(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                     PIO_STATUS_BLOCK iosb, ULONG file_attributes, ULONG share, ULONG disposition,
                                     ULONG options, KPROCESSOR_MODE mode, BOOLEAN stat_only, BOOLEAN force_check)
{
    IopCountOperation(IO_COUNT_OTHER, FALSE);
    SD_BLOB *creator = nullptr;
    if (attributes->SecurityDescriptor) {
        NTSTATUS status = SeSdCapture(attributes->SecurityDescriptor, mode, &creator);
        if (!NT_SUCCESS(status))
            return status;
    }
    NTSTATUS status = create_file(handle, access, attributes, iosb, file_attributes, share, disposition, options, mode,
                                  creator, stat_only, force_check);
    if (creator)
        SeSdDereference(creator);
    return status;
}

NTSTATUS IopCreateFileEx(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                         ULONG file_attributes, ULONG share, ULONG disposition, ULONG options, KPROCESSOR_MODE mode,
                         BOOLEAN stat_only)
{
    return create_file_captured(handle, access, attributes, iosb, file_attributes, share, disposition, options, mode,
                                stat_only, FALSE);
}

/* a kernel mode open that the file system holds to the descriptors, for the opens made on a program's behalf. */
NTSTATUS IopCreateFileChecked(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                              ULONG share, ULONG disposition, ULONG options)
{
    return create_file_captured(handle, access, attributes, iosb, 0, share, disposition, options, KernelMode, FALSE, TRUE);
}

NTSTATUS IopCreateFile(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                       ULONG file_attributes, ULONG share, ULONG disposition, ULONG options, KPROCESSOR_MODE mode)
{
    return IopCreateFileEx(handle, access, attributes, iosb, file_attributes, share, disposition, options, mode, FALSE);
}

NTSTATUS IopOpenFileObject(PCUNICODE_STRING path, ACCESS_MASK access, ULONG options, PFILE_OBJECT *out)
{
    OPEN_PACKET op;
    memset(&op, 0, sizeof(op));
    op.Magic = OPEN_PACKET_MAGIC;
    op.DesiredAccess = access;
    op.Disposition = FILE_OPEN;
    op.Options = options | FILE_SYNCHRONOUS_IO_NONALERT;
    op.ShareAccess = FILE_SHARE_READ | FILE_SHARE_DELETE;
    UNICODE_STRING p = *path;
    PVOID found;
    NTSTATUS status = ObLookupObjectName(&p, nullptr, OBJ_CASE_INSENSITIVE, nullptr, KernelMode, &op, &found);
    if (!NT_SUCCESS(status))
        return status;
    if (OBJECT_TO_HEADER(found)->Type != IoFileObjectTypeObject) {
        ObDereferenceObject(found);
        return STATUS_OBJECT_TYPE_MISMATCH;
    }
    *out = found;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoGetDeviceObjectPointer(PUNICODE_STRING name, ACCESS_MASK access, PFILE_OBJECT *file,
                                        PDEVICE_OBJECT *device)
{
    PFILE_OBJECT f;
    NTSTATUS status = IopOpenFileObject(name, access, 0, &f);
    if (!NT_SUCCESS(status))
        return status;
    *file = f;
    *device = IoGetRelatedDeviceObject(f);
    return STATUS_SUCCESS;
}

void IoInitialize(void)
{
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = FILE_ALL_ACCESS;
    init.ParseProcedure = parse_device;
    IoDeviceObjectType = ObCreateObjectType(L"Device", &init);
    memset(&init, 0, sizeof(init));
    init.DeleteProcedure = IopDeleteDriverObject;
    IoDriverObjectType = ObCreateObjectType(L"Driver", &init);
    init.ValidAccessMask = FILE_ALL_ACCESS;
    init.CloseProcedure = file_close;
    init.DeleteProcedure = file_delete;
    init.WaitObject = file_wait_object;
    ObSetGenericMapping(&init, 0x120089, 0x120116, 0x1200A0, 0x1F01FF);
    init.GetSecurity = file_get_security;
    init.PutSecurity = file_put_security;
    IoFileObjectTypeObject = ObCreateObjectType(L"File", &init);
    IopInitializeCompletion();
    IopInitializeWaitPackets();
    ExInitializeWorkerFactory();
    IopInitializeNull();
    IopInitializeTpm();
    IopInitializeFwp();
    IopInitializeNamedPipes();
    IopInitializeConsole();
    IopInitializeKsec();
    IopInitializeAfd();
    IopInitializeNetbt();
    IopInitializeNsi();
    IopInitializeDeviceApi();
    IopInitializeHttp();
    IopInitializeRedirector();
    IopInitializePads();
    IopInitializeCameras();
    extern void IoCreateMmcssDevice(void);
    IoCreateMmcssDevice();
    extern void ExInitializePcwDevice(void);
    ExInitializePcwDevice();

    NTSTATUS status = IoCreateDriver(L"\\FileSystem\\Ntfs", MimeFsDriverEntry, nullptr);
    if (!NT_SUCCESS(status))
        KiLogPrintf("file system failed to start: %08x", status);
    ObCreateSymbolicLink(L"\\GLOBAL??\\C:", L"\\Device\\HarddiskVolume1");
    ObCreateSymbolicLink(L"\\GLOBAL??\\PhysicalDrive0",
                         L"\\Device\\Harddisk0\\DR0");
    ObCreateSymbolicLink(L"\\GLOBAL??\\SystemRoot",
                         L"\\Device\\HarddiskVolume1\\Windows");
    IopInitializeDrives();
    IopInitializeMountManager();
}
