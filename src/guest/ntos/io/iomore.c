#include "../ntos.h"
#include <mime/ntse.h>
#include <mime/ntrtlsec.h>

/* the i/o routines drivers call for names, handles, stacks and legacy resources. */
#define STATUS_INVALID_PARAMETER_1_ ((NTSTATUS)0xC00000EFL)
#define STATUS_INVALID_PARAMETER_2_ ((NTSTATUS)0xC00000F0L)
#define STATUS_ACCESS_DENIED_ ((NTSTATUS)0xC0000022L)
#define STATUS_NOT_IMPLEMENTED_ ((NTSTATUS)0xC0000002L)
#define STATUS_TOO_LATE_ ((NTSTATUS)0xC0000189L)
#define STATUS_INVALID_PARAMETER_MIX_ ((NTSTATUS)0xC0000030L)
#define STATUS_OBJECT_TYPE_MISMATCH_ ((NTSTATUS)0xC0000024L)
#define STATUS_NOT_SUPPORTED_ ((NTSTATUS)0xC00000BBL)
#define STATUS_ALREADY_COMMITTED_ ((NTSTATUS)0xC0000021L)
#define STATUS_OBJECT_NAME_NOT_FOUND_ ((NTSTATUS)0xC0000034L)
#define IOCTL_STORAGE_GET_DEVICE_NUMBER 0x2D1080
#define IRP_CREATE_OPERATION_ 0x00000080
#define ECP_LIST_FLAG_IN_IRP 0x00000008
#define FO_REMOTE_ORIGIN_ 0x01000000
#define IMAGE_FILE_MACHINE_I386_ 0x014C
#define IMAGE_FILE_MACHINE_ARMNT_ 0x01C4
#define PNP_DETECTED_FATAL_ERROR 0xCA
#define SHADOW_TAG KI_TAG('I', 'o', 'S', 'f')

#define KEY_READ_ 0x20019

typedef struct {
    ULONG HandleAttributes;
    ACCESS_MASK GrantedAccess;
} OBJECT_HANDLE_INFORMATION_;

PEPROCESS NTAPI IoGetInitiatorProcess(PFILE_OBJECT file);
BOOLEAN NTAPI IoIs32bitProcess(PIRP irp);
NTSTATUS NTAPI ZwCreateSymbolicLinkObject(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                          PUNICODE_STRING target);
USHORT NTAPI PsWow64GetProcessMachine(PEPROCESS process);
NTSTATUS NTAPI IoCreateFileEx(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                              PIO_STATUS_BLOCK iosb, PLARGE_INTEGER allocation, ULONG file_attributes, ULONG share,
                              ULONG disposition, ULONG options, PVOID ea, ULONG ea_length, ULONG create_file_type,
                              PVOID parameters, ULONG flags, PVOID driver_context);
NTSTATUS NTAPI ObDuplicateObject(PEPROCESS source_process, HANDLE source, PEPROCESS target_process, PHANDLE target,
                                 ACCESS_MASK access, ULONG attributes, ULONG options, KPROCESSOR_MODE previous_mode);

/*
 * the arc name of a disk or cd-rom comes from matching it to the table of disks the boot loader read through the
 * firmware. mime boots without that table, so after the device answers its number no name can be made.
 */
NTSTATUS NTAPI IoCreateArcName(PDEVICE_OBJECT device)
{
  ULONG number[3] = {};
  KEVENT done;
  IO_STATUS_BLOCK iosb = {};
  KeInitializeEvent(&done, NotificationEvent, FALSE);
  PIRP irp = IoBuildDeviceIoControlRequest(
    IOCTL_STORAGE_GET_DEVICE_NUMBER, device, nullptr, 0, number,
    sizeof(number), FALSE, &done, &iosb);
  if (!irp)
    return STATUS_INSUFFICIENT_RESOURCES;
  NTSTATUS status = IofCallDriver(device, irp);
  if (status == STATUS_PENDING) {
    KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
    status = iosb.Status;
  }
  if (!NT_SUCCESS(status))
    return status;
  if (number[0] == FILE_DEVICE_DISK && number[1] == 0) {
    ObCreateSymbolicLink(L"\\ArcName\\multi(0)disk(0)rdisk(0)",
                         L"\\Device\\Harddisk0\\DR0");
    return STATUS_SUCCESS;
  }
  return STATUS_NOT_SUPPORTED_;
}

typedef struct {
    USHORT Size;
    PVOID ExtraCreateParameter;
    PVOID DeviceObjectHint;
    PVOID TxnParameters;
    PVOID SiloContext;
} IO_DRIVER_CREATE_CONTEXT_;

NTSTATUS NTAPI IoCreateFileSpecifyDeviceObjectHint(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                                   PIO_STATUS_BLOCK iosb, PLARGE_INTEGER allocation,
                                                   ULONG file_attributes, ULONG share, ULONG disposition,
                                                   ULONG options, PVOID ea, ULONG ea_length, ULONG create_file_type,
                                                   PVOID parameters, ULONG flags, PVOID device)
{
    IO_DRIVER_CREATE_CONTEXT_ context = {sizeof(context), nullptr, device, nullptr, nullptr};
    return IoCreateFileEx(handle, access, attributes, iosb, allocation, file_attributes, share, disposition, options,
                          ea, ea_length, create_file_type, parameters, flags, &context);
}

/* the extra create parameters of a create irp travel in its user buffer, which a create has no other use for. */
NTSTATUS NTAPI IoSetIrpExtraCreateParameter(PIRP irp, PVOID list)
{
    if (!(irp->Flags & IRP_CREATE_OPERATION_))
        return STATUS_INVALID_PARAMETER_1_;
    if (irp->UserBuffer)
        return STATUS_INVALID_PARAMETER_2_;
    irp->UserBuffer = list;
    ((PULONG)list)[1] |= ECP_LIST_FLAG_IN_IRP;
    return STATUS_SUCCESS;
}

/* whether the file came over the network, said once each way. */
NTSTATUS NTAPI IoSetFileOrigin(PFILE_OBJECT file, BOOLEAN remote)
{
    BOOLEAN now = (file->Flags & FO_REMOTE_ORIGIN_) != 0;
    if (now == (remote != 0))
        return STATUS_INVALID_PARAMETER_MIX_;
    if (remote)
        file->Flags |= FO_REMOTE_ORIGIN_;
    else
        file->Flags &= ~FO_REMOTE_ORIGIN_;
    return STATUS_SUCCESS;
}

/* the process the file was opened for when it is known, else the irp's own. */
BOOLEAN NTAPI IoIsInitiator32bitProcess(PIRP irp)
{
    PEPROCESS initiator = IoGetInitiatorProcess(IoGetCurrentIrpStackLocation(irp)->FileObject);
    if (!initiator)
        return IoIs32bitProcess(irp);
    USHORT machine = PsWow64GetProcessMachine(initiator);
    return machine == IMAGE_FILE_MACHINE_I386_ || machine == IMAGE_FILE_MACHINE_ARMNT_;
}

/* a stack that sends its requests on to another grows by what the other's stack is deeper. */
NTSTATUS NTAPI IoAdjustStackSizeForRedirection(PDEVICE_OBJECT device, PDEVICE_OBJECT target, PCHAR added)
{
    NTSTATUS status = STATUS_SUCCESS;
    KIRQL irql = KeAcquireQueuedSpinLock(LockQueueIoDatabaseLock);
    CCHAR grow = 0;
    if (device->StackSize < target->StackSize) {
        grow = (CCHAR)(target->StackSize - device->StackSize);
        PDEVICE_OBJECT top = IoGetAttachedDevice(device);
        if ((ULONG)(UCHAR)grow + (UCHAR)top->StackSize >= 0x7D) {
            status = STATUS_INVALID_PARAMETER;
        } else {
            for (PDEVICE_OBJECT d = top; d != device;
                 d = ((PDEVOBJ_EXTENSION)d->DeviceObjectExtension)->AttachedTo)
                d->StackSize += grow;
            device->StackSize += grow;
        }
    }
    KeReleaseQueuedSpinLock(LockQueueIoDatabaseLock, irql);
    if (NT_SUCCESS(status) && added)
        *added = grow;
    return status;
}

/* a link anyone may change, with a descriptor that has no discretionary list. */
NTSTATUS NTAPI IoCreateUnprotectedSymbolicLink(PUNICODE_STRING link, PUNICODE_STRING target)
{
    SECURITY_DESCRIPTOR sd;
    RtlCreateSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(&sd, TRUE, nullptr, FALSE);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, link, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT | OBJ_KERNEL_HANDLE, nullptr, &sd);
    HANDLE h;
    NTSTATUS status = ZwCreateSymbolicLinkObject(&h, SYMBOLIC_LINK_ALL_ACCESS, &oa, target);
    if (NT_SUCCESS(status))
        ZwClose(h);
    return status;
}

/* the disk i/o of the irp is charged to a thread or a process; mime keeps no such account. */
NTSTATUS NTAPI IoSetIoAttributionIrp(PIRP irp, PVOID object, ULONG flags)
{
    if (!flags || (flags & ~3u) || flags == 3)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

typedef struct {
    PFILE_OBJECT ShadowFile;
    PVOID Context;
} SHADOW_INFO;

#define EXTENSION_SHADOW 10

/*
 * the shadow file of a file object is set once and hangs on the file object's extension, the block fsrtl/context.c
 * allocates, in the slot windows keeps it in.
 */
PVOID *FsRtlpFileObjectExtension(PFILE_OBJECT file, BOOLEAN create);

NTSTATUS NTAPI IoSetShadowFileInformation(PFILE_OBJECT file, PFILE_OBJECT shadow, PVOID context)
{
    PVOID *extension = FsRtlpFileObjectExtension(file, TRUE);
    if (!extension)
        return STATUS_INSUFFICIENT_RESOURCES;
    SHADOW_INFO *info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info), SHADOW_TAG);
    if (!info)
        return STATUS_INSUFFICIENT_RESOURCES;
    info->ShadowFile = shadow;
    info->Context = context;
    PVOID expected = nullptr;
    if (!__atomic_compare_exchange_n(&extension[EXTENSION_SHADOW], &expected, info, FALSE, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE)) {
        ExFreePoolWithTag(info, SHADOW_TAG);
        return STATUS_ALREADY_COMMITTED_;
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoGetShadowFileInformation(PFILE_OBJECT file, PFILE_OBJECT *shadow, PVOID *context)
{
    PVOID *extension = FsRtlpFileObjectExtension(file, FALSE);
    SHADOW_INFO *info = extension ? __atomic_load_n((SHADOW_INFO **)&extension[EXTENSION_SHADOW], __ATOMIC_ACQUIRE)
                                  : nullptr;
    if (!info)
        return STATUS_NOT_FOUND;
    *shadow = info->ShadowFile;
    *context = info->Context;
    return STATUS_SUCCESS;
}

/* a handle of the system process to the same file object, given the access asked if the handle had it. */
NTSTATUS NTAPI IoConvertFileHandleToKernelHandle(HANDLE handle, KPROCESSOR_MODE mode, ACCESS_MASK access,
                                                 BOOLEAN override, PHANDLE kernel)
{
    *kernel = nullptr;
    if (!handle)
        return STATUS_SUCCESS;
    PFILE_OBJECT file = nullptr;
    OBJECT_HANDLE_INFORMATION_ info = {};
    NTSTATUS status = ObReferenceObjectByHandle(handle, 0, IoFileObjectTypeObject, mode, (PVOID *)&file, (PVOID)&info);
    if (!NT_SUCCESS(status))
        return status;
    if (!override && (access & info.GrantedAccess) != access) {
        ObDereferenceObject(file);
        return STATUS_ACCESS_DENIED_;
    }
    HANDLE duplicate = nullptr;
    status = ObDuplicateObject(PsGetCurrentProcess(), handle, PsInitialSystemProcess, &duplicate, access,
                               OBJ_KERNEL_HANDLE, 0, KernelMode);
    if (NT_SUCCESS(status)) {
        PFILE_OBJECT again = nullptr;
        status = ObReferenceObjectByHandle(duplicate, 0, IoFileObjectTypeObject, KernelMode, (PVOID *)&again, nullptr);
        if (!NT_SUCCESS(status)) {
            ZwClose(duplicate);
        } else {
            if (again == file) {
                *kernel = duplicate;
            } else {
                status = STATUS_OBJECT_TYPE_MISMATCH_;
                ZwClose(duplicate);
            }
            ObDereferenceObject(again);
        }
    }
    ObDereferenceObject(file);
    return status;
}

/*
 * legacy resources a driver claims for detection or use. mime gives no driver hardware resources, so a claim meets
 * no other and conflicts with nothing; a device with a device node would be a pnp device, which none of mime's is.
 */
NTSTATUS NTAPI IoReportResourceForDetection(PDRIVER_OBJECT driver, PVOID driver_list, ULONG driver_size,
                                            PDEVICE_OBJECT device, PVOID device_list, ULONG device_size,
                                            PBOOLEAN conflict)
{
    if (device && device->DeviceObjectExtension && ((PDEVOBJ_EXTENSION)device->DeviceObjectExtension)->DeviceNode)
        KeBugCheckEx(PNP_DETECTED_FATAL_ERROR, 2, (ULONG_PTR)device, (ULONG_PTR)driver, 0);
    if (conflict)
        *conflict = FALSE;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoReportResourceUsage(PUNICODE_STRING class_name, PDRIVER_OBJECT driver, PVOID driver_list,
                                     ULONG driver_size, PDEVICE_OBJECT device, PVOID device_list, ULONG device_size,
                                     BOOLEAN override, PBOOLEAN conflict)
{
    if (conflict)
        *conflict = FALSE;
    return STATUS_SUCCESS;
}

/*
 * a driver reports a device the plug and play manager should make a node for, or asks for the root device of its
 * service. mime has no device nodes to make, so neither can be done.
 */
NTSTATUS NTAPI IoReportDetectedDevice(PDRIVER_OBJECT driver, ULONG bus_type, ULONG bus, ULONG slot, PVOID resources,
                                      PVOID requirements, BOOLEAN assigned, PDEVICE_OBJECT *device)
{
    return STATUS_NOT_SUPPORTED_;
}

NTSTATUS NTAPI IoReportRootDevice(PDRIVER_OBJECT driver)
{
    return STATUS_NOT_SUPPORTED_;
}

typedef NTSTATUS(NTAPI *IO_QUERY_DEVICE_ROUTINE)(PVOID context, PUNICODE_STRING path, ULONG bus_type, ULONG bus,
                                                 PKEY_VALUE_FULL_INFORMATION *bus_info, ULONG controller_type,
                                                 ULONG controller, PKEY_VALUE_FULL_INFORMATION *controller_info,
                                                 ULONG peripheral_type, ULONG peripheral,
                                                 PKEY_VALUE_FULL_INFORMATION *peripheral_info);

static const PCWSTR configuration_names[] = {
    L"System",                 L"CentralProcessor",     L"FloatingPointProcessor", L"PrimaryIcache",
    L"PrimaryDcache",          L"SecondaryIcache",      L"SecondaryDcache",        L"SecondaryCache",
    L"EisaAdapter",            L"TcAdapter",            L"ScsiAdapter",            L"DtiAdapter",
    L"MultifunctionAdapter",   L"DiskController",       L"TapeController",         L"CdRomController",
    L"WormController",         L"SerialController",     L"NetworkController",      L"DisplayController",
    L"ParallelController",     L"PointerController",    L"KeyboardController",     L"AudioController",
    L"OtherController",        L"DiskPeripheral",       L"FloppyDiskPeripheral",   L"TapePeripheral",
    L"ModemPeripheral",        L"MonitorPeripheral",    L"PrinterPeripheral",      L"PointerPeripheral",
    L"KeyboardPeripheral",     L"TerminalPeripheral",   L"OtherPeripheral",        L"LinePeripheral",
    L"NetworkPeripheral",      L"SystemMemory",         L"DockingInformation",     L"RealModeIrqRoutingTable",
    L"RealModePCIEnumeration",
};

static const PCWSTR value_names[3] = {L"Identifier", L"Configuration Data", L"Component Information"};

typedef struct {
    ULONG BusType;
    PULONG BusNumber;
    PULONG ControllerType, ControllerNumber, PeripheralType, PeripheralNumber;
    IO_QUERY_DEVICE_ROUTINE Callout;
    PVOID Context;
} QUERY;

static HANDLE open_key(HANDLE root, PCWSTR name)
{
    UNICODE_STRING n;
    RtlInitUnicodeString(&n, name);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, root, nullptr);
    HANDLE h = nullptr;
    return NT_SUCCESS(ZwOpenKey(&h, KEY_READ_, &oa)) ? h : nullptr;
}

/* the three values of a component, each in pool or null. */
static void read_values(HANDLE key, PKEY_VALUE_FULL_INFORMATION out[3])
{
    for (int i = 0; i < 3; i++) {
        out[i] = nullptr;
        UNICODE_STRING n;
        RtlInitUnicodeString(&n, value_names[i]);
        ULONG size = 0;
        if (ZwQueryValueKey(key, &n, KeyValueFullInformation, nullptr, 0, &size) != STATUS_BUFFER_TOO_SMALL || !size)
            continue;
        out[i] = ExAllocatePool2(POOL_FLAG_PAGED, size, KI_TAG('I', 'o', 'Q', 'd'));
        if (out[i] && !NT_SUCCESS(ZwQueryValueKey(key, &n, KeyValueFullInformation, out[i], size, &size))) {
            ExFreePool(out[i]);
            out[i] = nullptr;
        }
    }
}

static void free_values(PKEY_VALUE_FULL_INFORMATION values[3])
{
    for (int i = 0; i < 3; i++)
        if (values[i])
            ExFreePool(values[i]);
}

/* the interface type a bus instance says in the first descriptor of its configuration data. */
static BOOLEAN bus_type_of(PKEY_VALUE_FULL_INFORMATION data, PULONG type)
{
    if (!data || data->DataLength < 8)
        return FALSE;
    *type = *(PULONG)((PUCHAR)data + data->DataOffset);
    return TRUE;
}

/* the components of one kind under a key, numbered 0, 1, ..., each given to visit with its values. */
static NTSTATUS each_numbered(HANDLE parent, ULONG kind, PULONG only,
                              NTSTATUS (*visit)(QUERY *q, HANDLE key, ULONG number, PVOID state), QUERY *q, PVOID state)
{
    HANDLE kind_key = open_key(parent, configuration_names[kind]);
    if (!kind_key)
        return STATUS_NO_MORE_ENTRIES;
    NTSTATUS status = STATUS_NO_MORE_ENTRIES;
    for (ULONG n = only ? *only : 0; status == STATUS_NO_MORE_ENTRIES || status == STATUS_SUCCESS; n++) {
        WCHAR number[12];
        _snwprintf(number, RTL_NUMBER_OF(number), L"%u", n);
        HANDLE key = open_key(kind_key, number);
        if (!key)
            break;
        status = visit(q, key, n, state);
        ZwClose(key);
        if (only)
            break;
    }
    ZwClose(kind_key);
    return status == STATUS_SUCCESS ? STATUS_NO_MORE_ENTRIES : status;
}

typedef struct {
    ULONG Bus;
    PKEY_VALUE_FULL_INFORMATION *BusInfo;
    ULONG Controller;
    PKEY_VALUE_FULL_INFORMATION *ControllerInfo;
    UNICODE_STRING Path;
} FOUND;

static NTSTATUS visit_peripheral(QUERY *q, HANDLE key, ULONG number, PVOID state)
{
    FOUND *f = state;
    PKEY_VALUE_FULL_INFORMATION values[3];
    read_values(key, values);
    NTSTATUS status = q->Callout(q->Context, &f->Path, q->BusType, f->Bus, f->BusInfo, *q->ControllerType,
                                 f->Controller, f->ControllerInfo, *q->PeripheralType, number, values);
    free_values(values);
    return status == STATUS_SUCCESS ? STATUS_NO_MORE_ENTRIES : status;
}

static NTSTATUS visit_controller(QUERY *q, HANDLE key, ULONG number, PVOID state)
{
    FOUND *f = state;
    PKEY_VALUE_FULL_INFORMATION values[3];
    read_values(key, values);
    f->Controller = number;
    f->ControllerInfo = values;
    NTSTATUS status;
    if (!q->PeripheralType)
        status = q->Callout(q->Context, &f->Path, q->BusType, f->Bus, f->BusInfo, *q->ControllerType, number, values, 0,
                            0, nullptr);
    else
        status = each_numbered(key, *q->PeripheralType, q->PeripheralNumber, visit_peripheral, q, f);
    free_values(values);
    return status == STATUS_SUCCESS ? STATUS_NO_MORE_ENTRIES : status;
}

/*
 * the components of HARDWARE\DESCRIPTION\System the detection of the boot left: buses of the interface type, and the
 * controllers and peripherals below them, each told to the callout. nothing found is an object name not found.
 */
NTSTATUS NTAPI IoQueryDeviceDescription(PULONG bus_type, PULONG bus_number, PULONG controller_type,
                                        PULONG controller_number, PULONG peripheral_type, PULONG peripheral_number,
                                        IO_QUERY_DEVICE_ROUTINE callout, PVOID context)
{
    if (!bus_type)
        return STATUS_NOT_IMPLEMENTED_;
    QUERY q = {*bus_type, bus_number, controller_type, controller_number, peripheral_type, peripheral_number, callout,
               context};
    HANDLE system = open_key(nullptr, L"\\REGISTRY\\MACHINE\\HARDWARE\\DESCRIPTION\\System");
    if (!system)
        return STATUS_OBJECT_NAME_NOT_FOUND_;
    NTSTATUS status = STATUS_NO_MORE_ENTRIES;
    ULONG counted = 0;
    for (ULONG kind = 8; kind <= 12 && status == STATUS_NO_MORE_ENTRIES; kind++) {
        HANDLE kind_key = open_key(system, configuration_names[kind]);
        if (!kind_key)
            continue;
        for (ULONG n = 0; status == STATUS_NO_MORE_ENTRIES; n++) {
            WCHAR number[12];
            _snwprintf(number, RTL_NUMBER_OF(number), L"%u", n);
            HANDLE bus = open_key(kind_key, number);
            if (!bus)
                break;
            PKEY_VALUE_FULL_INFORMATION values[3];
            read_values(bus, values);
            ULONG type;
            if (bus_type_of(values[1], &type) && type == q.BusType) {
                ULONG this_bus = counted++;
                if (!bus_number || *bus_number == this_bus) {
                    WCHAR path[160];
                    _snwprintf(path, RTL_NUMBER_OF(path), L"\\Registry\\Machine\\Hardware\\Description\\System\\%s\\%u",
                               configuration_names[kind], n);
                    FOUND f = {this_bus, values};
                    RtlInitUnicodeString(&f.Path, path);
                    if (!controller_type)
                        status = callout(context, &f.Path, q.BusType, this_bus, values, 0, 0, nullptr, 0, 0, nullptr);
                    else
                        status = each_numbered(bus, *controller_type, controller_number, visit_controller, &q, &f);
                    if (status == STATUS_SUCCESS)
                        status = STATUS_NO_MORE_ENTRIES;
                }
            }
            free_values(values);
            ZwClose(bus);
        }
        ZwClose(kind_key);
    }
    ZwClose(system);
    return status == STATUS_NO_MORE_ENTRIES ? STATUS_OBJECT_NAME_NOT_FOUND_ : status;
}

/* the boot disk is only told while the system starts, before drivers like mime's load. */
NTSTATUS NTAPI IoGetBootDiskInformationLite(PVOID *information)
{
    return STATUS_TOO_LATE_;
}

/* dependencies between devices are kept on device nodes, which mime's devices have none of. */
NTSTATUS NTAPI IoReserveDependency(PVOID device, PCUNICODE_STRING name, ULONG flags)
{
    if (!device || !name || !name->Length || !(flags & 3) || (flags & ~3u))
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED_;
}

NTSTATUS NTAPI IoResolveDependency(PVOID dependency, PDEVICE_OBJECT pdo)
{
    return STATUS_NOT_SUPPORTED_;
}

BOOLEAN NTAPI IoIsActivityTracingEnabled(void)
{
    return FALSE;
}

/* the handle the control came through must have been opened for the access asked. */
NTSTATUS NTAPI IoValidateDeviceIoControlAccess(PIRP irp, ULONG required)
{
    if (!(required & 3))
        return STATUS_INVALID_PARAMETER;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    if (stack->MajorFunction != IRP_MJ_DEVICE_CONTROL && stack->MajorFunction != IRP_MJ_INTERNAL_DEVICE_CONTROL)
        return STATUS_INVALID_PARAMETER;
    if (irp->RequestorMode == KernelMode)
        return STATUS_SUCCESS;
    ULONG granted = (stack->Flags & 1) | ((stack->Flags >> 1) & 2);
    return (required & granted) == required ? STATUS_SUCCESS : STATUS_ACCESS_DENIED_;
}

/*
 * the keep alive count a process holds on a file keeps a suspended app running while the file is used. mime suspends
 * no app on its own, so the counts are only kept, per process, in the slot of the file object's extension.
 */
#define EXTENSION_KEEP_ALIVE 2

typedef struct KEEP_ALIVE {
    struct KEEP_ALIVE *Next;
    PEPROCESS Process;
    LONG Count;
} KEEP_ALIVE;

static KSPIN_LOCK g_keep_alive_lock;

NTSTATUS NTAPI IoIncrementKeepAliveCount(PFILE_OBJECT file, PEPROCESS process)
{
    PVOID *extension = FsRtlpFileObjectExtension(file, TRUE);
    if (!extension)
        return STATUS_INSUFFICIENT_RESOURCES;
    KEEP_ALIVE *fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh), KI_TAG('I', 'o', 'K', 'a'));
    if (!fresh)
        return STATUS_INSUFFICIENT_RESOURCES;
    KIRQL irql;
    KeAcquireSpinLock(&g_keep_alive_lock, &irql);
    KEEP_ALIVE *k = extension[EXTENSION_KEEP_ALIVE];
    while (k && k->Process != process)
        k = k->Next;
    if (k) {
        k->Count++;
    } else {
        fresh->Process = process;
        fresh->Count = 1;
        fresh->Next = extension[EXTENSION_KEEP_ALIVE];
        extension[EXTENSION_KEEP_ALIVE] = fresh;
        fresh = nullptr;
    }
    KeReleaseSpinLock(&g_keep_alive_lock, irql);
    if (fresh)
        ExFreePool(fresh);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoDecrementKeepAliveCount(PFILE_OBJECT file, PEPROCESS process)
{
    PVOID *extension = FsRtlpFileObjectExtension(file, FALSE);
    if (!extension)
        return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&g_keep_alive_lock, &irql);
    KEEP_ALIVE *k = extension[EXTENSION_KEEP_ALIVE];
    while (k && k->Process != process)
        k = k->Next;
    if (k && k->Count)
        k->Count--;
    KeReleaseSpinLock(&g_keep_alive_lock, irql);
    return k ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

typedef struct {
    ULONG Flags;
    UNICODE_STRING Target;
} SYMLINK_INFO_;

/* a permanent link anyone may follow; the one flag windows takes changes nothing mime's links do. */
NTSTATUS NTAPI IoCreateSymbolicLink2(PUNICODE_STRING link, SYMLINK_INFO_ *info)
{
    if (info->Flags & ~1u)
        return STATUS_INVALID_PARAMETER;
    return IoCreateSymbolicLink(link, &info->Target);
}

#define EXTENSION_STREAMS 5
#define STREAM_TAG KI_TAG('I', 'o', 'S', 't')

/*
 * the stream identifiers of a file object: a list in its extension of blocks keyed by the caller's signature, the
 * caller's bytes following each.
 */
typedef struct {
    LIST_ENTRY Links;
    PVOID Data;
    PVOID Signature;
} STREAM_ID;

static PLIST_ENTRY stream_list(PFILE_OBJECT file, BOOLEAN create)
{
    PVOID *extension = FsRtlpFileObjectExtension(file, create);
    if (!extension)
        return nullptr;
    PLIST_ENTRY list = __atomic_load_n((PLIST_ENTRY *)&extension[EXTENSION_STREAMS], __ATOMIC_ACQUIRE);
    if (list || !create)
        return list;
    PLIST_ENTRY fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh), STREAM_TAG);
    if (!fresh)
        return nullptr;
    InitializeListHead(fresh);
    PVOID expected = nullptr;
    if (__atomic_compare_exchange_n(&extension[EXTENSION_STREAMS], &expected, fresh, FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
        return fresh;
    ExFreePoolWithTag(fresh, STREAM_TAG);
    return expected;
}

static STREAM_ID *find_stream(PLIST_ENTRY list, PVOID signature)
{
    for (PLIST_ENTRY e = list->Flink; e != list; e = e->Flink)
        if (CONTAINING_RECORD(e, STREAM_ID, Links)->Signature == signature)
            return CONTAINING_RECORD(e, STREAM_ID, Links);
    return nullptr;
}

NTSTATUS NTAPI IoAllocateSfioStreamIdentifier(PFILE_OBJECT file, ULONG length, PVOID signature, PVOID *identifier)
{
    if (!file)
        return STATUS_INVALID_PARAMETER_1;
    if (length - 1 > 0xFFFFFFDE)
        return STATUS_INVALID_PARAMETER_2;
    if (!signature)
        return STATUS_INVALID_PARAMETER_3;
    *identifier = nullptr;
    PLIST_ENTRY list = stream_list(file, TRUE);
    if (!list)
        return STATUS_INSUFFICIENT_RESOURCES;
    KIRQL irql;
    KeAcquireSpinLock(&file->IrpListLock, &irql);
    BOOLEAN taken = find_stream(list, signature) != nullptr;
    KeReleaseSpinLock(&file->IrpListLock, irql);
    if (taken)
        return STATUS_OBJECT_NAME_COLLISION;
    STREAM_ID *s = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s) + length, STREAM_TAG);
    if (!s)
        return STATUS_INSUFFICIENT_RESOURCES;
    s->Data = s + 1;
    s->Signature = signature;
    KeAcquireSpinLock(&file->IrpListLock, &irql);
    InsertTailList(list, &s->Links);
    KeReleaseSpinLock(&file->IrpListLock, irql);
    *identifier = s->Data;
    return STATUS_SUCCESS;
}

PVOID NTAPI IoGetSfioStreamIdentifier(PFILE_OBJECT file, PVOID signature)
{
    if (!file || !signature)
        return nullptr;
    PLIST_ENTRY list = stream_list(file, FALSE);
    if (!list)
        return nullptr;
    KIRQL irql;
    KeAcquireSpinLock(&file->IrpListLock, &irql);
    STREAM_ID *s = find_stream(list, signature);
    KeReleaseSpinLock(&file->IrpListLock, irql);
    return s ? s->Data : nullptr;
}

NTSTATUS NTAPI IoFreeSfioStreamIdentifier(PFILE_OBJECT file, PVOID signature)
{
    PLIST_ENTRY list = stream_list(file, FALSE);
    if (!list)
        return STATUS_NOT_FOUND;
    KIRQL irql;
    KeAcquireSpinLock(&file->IrpListLock, &irql);
    STREAM_ID *s = find_stream(list, signature);
    if (s)
        RemoveEntryList(&s->Links);
    KeReleaseSpinLock(&file->IrpListLock, irql);
    if (!s)
        return STATUS_NOT_FOUND;
    ExFreePoolWithTag(s, STREAM_TAG);
    return STATUS_SUCCESS;
}

/* the copy file api marks the file objects it opens; mime's copies open theirs plainly. */
BOOLEAN NTAPI IoCheckFileObjectOpenedAsCopySource(PFILE_OBJECT file)
{
    PULONG extension = file->FileObjectExtension;
    return extension && (extension[0] & 0x20);
}

BOOLEAN NTAPI IoCheckFileObjectOpenedAsCopyDestination(PFILE_OBJECT file)
{
    PULONG extension = file->FileObjectExtension;
    return extension && (extension[0] & 0x40);
}

BOOLEAN NTAPI SeTokenIsAdmin(PACCESS_TOKEN token);

/*
 * a symbolic link a less trusted caller planted may not redirect a more trusted one; only a token that asks for that
 * check is refused, and mime's tokens never ask.
 */
NTSTATUS NTAPI IoCheckRedirectionTrustLevel(ULONG reason, BOOLEAN check, PSECURITY_SUBJECT_CONTEXT subject, ULONG level,
                                            PUNICODE_STRING name)
{
    return STATUS_SUCCESS;
}

/* the trust of whoever creates a link: an administrator's, or a standard user's. */
NTSTATUS NTAPI IoComputeRedirectionTrustLevel(PVOID reserved, BOOLEAN check, PSECURITY_SUBJECT_CONTEXT subject,
                                              PULONG level)
{
    if (!check) {
        *level = 2;
        return STATUS_SUCCESS;
    }
    SECURITY_SUBJECT_CONTEXT own;
    PSECURITY_SUBJECT_CONTEXT s = subject;
    if (!s) {
        SeCaptureSubjectContext(&own);
        s = &own;
    }
    PACCESS_TOKEN token = s->ClientToken ? s->ClientToken : s->PrimaryToken;
    *level = SeTokenIsAdmin(token) ? 2 : 1;
    if (!subject)
        SeReleaseSubjectContext(&own);
    return STATUS_SUCCESS;
}

/* the hint of the device a file was opened on, for another file object: mime's opens keep no hint to copy. */
NTSTATUS NTAPI IoCopyDeviceObjectHint(PFILE_OBJECT from, PFILE_OBJECT to)
{
    return STATUS_SUCCESS;
}
