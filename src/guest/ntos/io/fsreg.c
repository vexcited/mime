#include "../ntos.h"

/*
 * file systems drivers register, the routines that hear of them, the device a thread asks the file system to verify,
 * informational hard errors, and the dos name of a volume. mimefs registers its \Ntfs control device at boot so filter
 * drivers using IoRegisterFsRegistrationChange see it alongside any dynamically loaded file systems.
 */
#define FILE_DEVICE_CD_ROM_FILE_SYSTEM_ 0x03
#define FILE_DEVICE_DISK_FILE_SYSTEM_ 0x08
#define FILE_DEVICE_NETWORK_FILE_SYSTEM_ 0x14
#define FILE_DEVICE_TAPE_FILE_SYSTEM_ 0x20
#define DRVO_BASE_FILESYSTEM_DRIVER 0x80
#define DO_LOW_PRIORITY_FILESYSTEM 0x00010000
#define FS_TAG KI_TAG('I', 'o', 'F', 's')
#define IOCTL_MOUNTMGR_QUERY_DOS_VOLUME_PATH 0x6D0030

typedef void(NTAPI *PDRIVER_FS_NOTIFICATION)(PDEVICE_OBJECT device, BOOLEAN active);

typedef struct _FS_ENTRY {
    LIST_ENTRY Links;
    PDEVICE_OBJECT Device;
} FS_ENTRY;

typedef struct _FS_CHANGE {
    LIST_ENTRY Links;
    PDRIVER_OBJECT Driver;
    PDRIVER_FS_NOTIFICATION Routine;
} FS_CHANGE;

static LIST_ENTRY g_file_systems = {&g_file_systems, &g_file_systems};
static LIST_ENTRY g_changes = {&g_changes, &g_changes};
static FAST_MUTEX g_lock;
static LONG g_ready;

static void lock(void)
{
    LONG state = 0;
    if (__atomic_compare_exchange_n(&g_ready, &state, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        ExInitializeFastMutex(&g_lock);
        __atomic_store_n(&g_ready, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE) != 2)
            KiPause();
    }
    ExAcquireFastMutex(&g_lock);
}

typedef struct _FS_SNAP {
    PDRIVER_OBJECT Driver;
    PDRIVER_FS_NOTIFICATION Routine;
} FS_SNAP;

/* snapshot listeners under lock, then call outside lock so callbacks can safely call Io* FS APIs. */
static ULONG snapshot_changes(FS_SNAP *out, ULONG cap)
{
    ULONG n = 0;
    for (PLIST_ENTRY l = g_changes.Flink; l != &g_changes && n < cap; l = l->Flink) {
        FS_CHANGE *c = CONTAINING_RECORD(l, FS_CHANGE, Links);
        ObReferenceObject(c->Driver);
        out[n].Driver = c->Driver;
        out[n].Routine = c->Routine;
        n++;
    }
    return n;
}

static void invoke_changes(FS_SNAP *snap, ULONG count, PDEVICE_OBJECT device, BOOLEAN active)
{
    for (ULONG i = 0; i < count; i++) {
        snap[i].Routine(device, active);
        ObDereferenceObject(snap[i].Driver);
    }
}

/* each type has its queue; a low priority file system goes last in it, the others first. */
void NTAPI IoRegisterFileSystem(PDEVICE_OBJECT device)
{
    FS_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), FS_TAG);
    if (!e)
        return;
    e->Device = device;
    ULONG type = device->DeviceType;
    if (type == FILE_DEVICE_DISK_FILE_SYSTEM_ || type == FILE_DEVICE_CD_ROM_FILE_SYSTEM_ ||
        type == FILE_DEVICE_TAPE_FILE_SYSTEM_)
        device->DriverObject->Flags |= DRVO_BASE_FILESYSTEM_DRIVER;
    FS_SNAP snap[32];
    lock();
    if (device->Flags & DO_LOW_PRIORITY_FILESYSTEM)
        InsertTailList(&g_file_systems, &e->Links);
    else
        InsertHeadList(&g_file_systems, &e->Links);
    ObReferenceObject(device);
    ULONG count = snapshot_changes(snap, RTL_NUMBER_OF(snap));
    ExReleaseFastMutex(&g_lock);
    invoke_changes(snap, count, device, TRUE);
}

void NTAPI IoUnregisterFileSystem(PDEVICE_OBJECT device)
{
    FS_SNAP snap[32];
    ULONG count = 0;
    BOOLEAN found = FALSE;
    lock();
    for (PLIST_ENTRY l = g_file_systems.Flink; l != &g_file_systems; l = l->Flink) {
        FS_ENTRY *e = CONTAINING_RECORD(l, FS_ENTRY, Links);
        if (e->Device != device)
            continue;
        RemoveEntryList(&e->Links);
        count = snapshot_changes(snap, RTL_NUMBER_OF(snap));
        ExFreePoolWithTag(e, FS_TAG);
        found = TRUE;
        break;
    }
    ExReleaseFastMutex(&g_lock);
    if (found) {
        invoke_changes(snap, count, device, FALSE);
        ObDereferenceObject(device);
    }
}

/* the routine hears at once of every file system registered so far, then of each that comes or goes. */
static NTSTATUS register_change(PDRIVER_OBJECT driver, PDRIVER_FS_NOTIFICATION routine)
{
    FS_CHANGE *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), FS_TAG);
    if (!c)
        return STATUS_INSUFFICIENT_RESOURCES;
    c->Driver = driver;
    c->Routine = routine;
    ObReferenceObject(driver);
    PDEVICE_OBJECT devs[32];
    ULONG count = 0;
    lock();
    InsertTailList(&g_changes, &c->Links);
    for (PLIST_ENTRY l = g_file_systems.Flink; l != &g_file_systems && count < RTL_NUMBER_OF(devs); l = l->Flink) {
        PDEVICE_OBJECT d = CONTAINING_RECORD(l, FS_ENTRY, Links)->Device;
        ObReferenceObject(d);
        devs[count++] = d;
    }
    ExReleaseFastMutex(&g_lock);
    for (ULONG i = 0; i < count; i++) {
        routine(devs[i], TRUE);
        ObDereferenceObject(devs[i]);
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoRegisterFsRegistrationChange(PDRIVER_OBJECT driver, PDRIVER_FS_NOTIFICATION routine)
{
    return register_change(driver, routine);
}

NTSTATUS NTAPI IoRegisterFsRegistrationChangeMountAware(PDRIVER_OBJECT driver, PDRIVER_FS_NOTIFICATION routine,
                                                        BOOLEAN synchronize)
{
    return register_change(driver, routine);
}

/* the drivers that asked to hear of file systems, each referenced for the caller; the count is told even when short. */
NTSTATUS NTAPI IoEnumerateRegisteredFiltersList(PDRIVER_OBJECT *list, ULONG size, PULONG count)
{
    ULONG room = size / sizeof(PDRIVER_OBJECT), n = 0;
    lock();
    for (PLIST_ENTRY l = g_changes.Flink; l != &g_changes; l = l->Flink)
        n++;
    *count = n;
    ULONG i = 0;
    for (PLIST_ENTRY l = g_changes.Flink; l != &g_changes && i < room; l = l->Flink, i++) {
        list[i] = CONTAINING_RECORD(l, FS_CHANGE, Links)->Driver;
        ObReferenceObject(list[i]);
    }
    ExReleaseFastMutex(&g_lock);
    return room < n ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

void NTAPI IoUnregisterFsRegistrationChange(PDRIVER_OBJECT driver, PDRIVER_FS_NOTIFICATION routine)
{
    lock();
    for (PLIST_ENTRY l = g_changes.Flink; l != &g_changes; l = l->Flink) {
        FS_CHANGE *c = CONTAINING_RECORD(l, FS_CHANGE, Links);
        if (c->Driver != driver || c->Routine != routine)
            continue;
        RemoveEntryList(&c->Links);
        ObDereferenceObject(driver);
        ExFreePoolWithTag(c, FS_TAG);
        break;
    }
    ExReleaseFastMutex(&g_lock);
}

/* ---------------------------------------------------------------- verify and hard errors */

void NTAPI IoSetHardErrorOrVerifyDevice(PIRP irp, PDEVICE_OBJECT device)
{
    PETHREAD thread = irp->Tail.Overlay.Thread;
    if (thread)
        thread->DeviceToVerify = device;
}

PDEVICE_OBJECT NTAPI IoGetDeviceToVerify(PETHREAD thread)
{
    return thread->DeviceToVerify;
}

void NTAPI IoSetDeviceToVerify(PETHREAD thread, PDEVICE_OBJECT device)
{
    thread->DeviceToVerify = device;
}

/* the mode before, TRUE when hard errors were on. */
BOOLEAN NTAPI IoSetThreadHardErrorMode(BOOLEAN enable)
{
    PETHREAD thread = PsCurrentThread();
    BOOLEAN was_disabled = __atomic_exchange_n(&thread->HardErrorsAreDisabled, !enable, __ATOMIC_ACQ_REL);
    return !was_disabled;
}

typedef struct _HARD_ERROR_ITEM {
    struct {
        LIST_ENTRY List;
        void(NTAPI *WorkerRoutine)(PVOID parameter);
        PVOID Parameter;
    } Item;
    NTSTATUS Status;
    UNICODE_STRING String;
} HARD_ERROR_ITEM;

NTKERNELAPI void NTAPI ExQueueWorkItem(PVOID item, ULONG type);

static volatile LONG g_pending_errors;

static void NTAPI raise_informational(PVOID parameter)
{
    HARD_ERROR_ITEM *h = parameter;
    ExpRaiseInformationalHardError(h->Status, &h->String);
    if (h->String.Buffer)
        ExFreePoolWithTag(h->String.Buffer, FS_TAG);
    ExFreePoolWithTag(h, FS_TAG);
    __atomic_sub_fetch(&g_pending_errors, 1, __ATOMIC_ACQ_REL);
}

/*
 * a popup the session shows without waiting, from a system worker. not for a thread that turned hard errors off,
 * the statuses windows never shows this way, or past 25 waiting.
 */
BOOLEAN NTAPI IoRaiseInformationalHardError(NTSTATUS status, PUNICODE_STRING string, PETHREAD thread)
{
    PETHREAD target = thread ? thread : PsCurrentThread();
    if (target->HardErrorsAreDisabled || status == (NTSTATUS)0xC000011D || status == (NTSTATUS)0xC0000244 ||
        status == (NTSTATUS)0x40000018)
        return FALSE;
    if (__atomic_add_fetch(&g_pending_errors, 1, __ATOMIC_ACQ_REL) > 25) {
        __atomic_sub_fetch(&g_pending_errors, 1, __ATOMIC_ACQ_REL);
        return FALSE;
    }
    HARD_ERROR_ITEM *h = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*h), FS_TAG);
    if (h && string && string->Length) {
        h->String.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, string->Length, FS_TAG);
        if (h->String.Buffer) {
            memcpy(h->String.Buffer, string->Buffer, string->Length);
            h->String.Length = h->String.MaximumLength = string->Length;
        } else {
            ExFreePoolWithTag(h, FS_TAG);
            h = nullptr;
        }
    }
    if (!h) {
        __atomic_sub_fetch(&g_pending_errors, 1, __ATOMIC_ACQ_REL);
        return FALSE;
    }
    h->Status = status;
    h->Item.WorkerRoutine = raise_informational;
    h->Item.Parameter = h;
    ExQueueWorkItem(&h->Item, 1 /* DelayedWorkQueue */);
    return TRUE;
}

/* ---------------------------------------------------------------- volume names */

/* what the mount manager answers for the volume's device name: its drive letter or the path it is mounted at. */
NTSTATUS NTAPI IoVolumeDeviceToDosName(PVOID volume, PUNICODE_STRING dos_name)
{
    PDEVICE_OBJECT device = volume;
    UCHAR raw[512];
    ULONG got = 0;
    NTSTATUS status = ObQueryNameString(device, (POBJECT_NAME_INFORMATION)raw, sizeof(raw), &got);
    if (!NT_SUCCESS(status))
        return status;
    PUNICODE_STRING name = &((POBJECT_NAME_INFORMATION)raw)->Name;
    UNICODE_STRING manager_name = RTL_CONSTANT_STRING(L"\\Device\\MountPointManager");
    PFILE_OBJECT file;
    PDEVICE_OBJECT manager;
    status = IoGetDeviceObjectPointer(&manager_name, FILE_READ_ATTRIBUTES, &file, &manager);
    if (!NT_SUCCESS(status))
        return status;
    ULONG in_size = sizeof(USHORT) + name->Length;
    UCHAR in[sizeof(USHORT) + 512];
    *(PUSHORT)in = name->Length;
    memcpy(in + sizeof(USHORT), name->Buffer, name->Length);
    ULONG out_size = 1024;
    PUCHAR out = nullptr;
    for (int attempt = 0; attempt < 2; attempt++) {
        out = ExAllocatePool2(POOL_FLAG_NON_PAGED, out_size, FS_TAG);
        if (!out) {
            status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        KEVENT done;
        IO_STATUS_BLOCK iosb = {};
        KeInitializeEvent(&done, NotificationEvent, FALSE);
        PIRP irp = IoBuildDeviceIoControlRequest(IOCTL_MOUNTMGR_QUERY_DOS_VOLUME_PATH, manager, in, in_size, out,
                                                 out_size, FALSE, &done, &iosb);
        status = irp ? IofCallDriver(manager, irp) : STATUS_INSUFFICIENT_RESOURCES;
        if (status == STATUS_PENDING) {
            KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
            status = iosb.Status;
        }
        if (status != STATUS_BUFFER_OVERFLOW || attempt)
            break;
        out_size = sizeof(ULONG) + *(PULONG)out + sizeof(WCHAR);
        ExFreePoolWithTag(out, FS_TAG);
        out = nullptr;
    }
    ObDereferenceObject(file);
    if (NT_SUCCESS(status)) {
        ULONG length = *(PULONG)out;
        PWSTR path = (PWSTR)(out + sizeof(ULONG));
        while (length >= sizeof(WCHAR) && !path[length / sizeof(WCHAR) - 1])
            length -= sizeof(WCHAR);
        dos_name->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, length + sizeof(WCHAR), FS_TAG);
        if (dos_name->Buffer) {
            memcpy(dos_name->Buffer, path, length);
            dos_name->Buffer[length / sizeof(WCHAR)] = 0;
            dos_name->Length = (USHORT)length;
            dos_name->MaximumLength = (USHORT)(length + sizeof(WCHAR));
        } else {
            status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    if (out)
        ExFreePoolWithTag(out, FS_TAG);
    return status;
}

/*
 * a request that failed on removable media: windows asks the user to put the volume back and retries. here the user
 * is told, as an informational error with the volume's label, and the request ends with the status it failed with.
 */
void NTAPI IoRaiseHardError(PIRP irp, PVPB vpb, PDEVICE_OBJECT device)
{
    PETHREAD thread = irp->Tail.Overlay.Thread;
    if (thread && !thread->HardErrorsAreDisabled) {
        UNICODE_STRING label = {};
        if (vpb && vpb->VolumeLabelLength) {
            label.Buffer = vpb->VolumeLabel;
            label.Length = label.MaximumLength = vpb->VolumeLabelLength;
        }
        IoRaiseInformationalHardError(irp->IoStatus.Status, label.Length ? &label : nullptr, thread);
    }
    if (irp->Flags & 0x40) /* IRP_SYNCHRONOUS_PAGING_IO. */
        irp->IoStatus.Information = 0;
    IoCompleteRequest(irp, IO_DISK_INCREMENT);
}

#define VPB_MOUNTED_ 0x0001
#define IRP_MN_VERIFY_VOLUME_ 0x02
#define STATUS_WRONG_VOLUME_ ((NTSTATUS)0xC0000012L)

static NTSTATUS NTAPI verify_done(PDEVICE_OBJECT device, PIRP irp, PVOID context)
{
    KeSetEvent(context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/*
 * the file system that mounted the volume checks it is still the same medium. a volume nothing mounted, as every
 * volume of mime is, has nothing to verify: it would be mounted afresh, which no file system here does.
 */
NTSTATUS NTAPI IoVerifyVolume(PDEVICE_OBJECT device, BOOLEAN allow_raw)
{
    PVPB vpb = device->Vpb;
    if (!vpb || !(vpb->Flags & VPB_MOUNTED_) || !vpb->DeviceObject) {
        device->Flags &= ~DO_VERIFY_VOLUME;
        return STATUS_SUCCESS;
    }
    PDEVICE_OBJECT fs = IoGetAttachedDevice(vpb->DeviceObject);
    PIRP irp = IoAllocateIrp(fs->StackSize, FALSE);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    KEVENT done;
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    irp->Tail.Overlay.Thread = PsCurrentThread();
    irp->RequestorMode = KernelMode;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_FILE_SYSTEM_CONTROL;
    stack->MinorFunction = IRP_MN_VERIFY_VOLUME_;
    stack->Flags = allow_raw != 0;
    stack->Parameters.Others.Argument1 = vpb;
    stack->Parameters.Others.Argument2 = vpb->DeviceObject;
    IoSetCompletionRoutine(irp, verify_done, &done, TRUE, TRUE, TRUE);
    NTSTATUS status = IoCallDriver(fs, irp);
    if (status == STATUS_PENDING)
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
    status = irp->IoStatus.Status;
    IoFreeIrp(irp);
    if (status == STATUS_WRONG_VOLUME_) {
        device->Flags &= ~DO_VERIFY_VOLUME;
        return STATUS_SUCCESS;
    }
    return status;
}
