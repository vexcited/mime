#include "../ntos.h"

/* the smaller i/o manager routines drivers import: thread activity ids, file object names and states, ea buffers. */
#define STATUS_EA_LIST_INCONSISTENT_ ((NTSTATUS)0x80000014L)
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define FO_DIRECT_DEVICE_OPEN_ 0x00000800
#define FO_FILE_OPEN_CANCELLED_ 0x00400000
#define IO_PRIORITY_TYPES 5

/* the activity id a thread works for, a pointer the caller keeps alive while it is set. */
const GUID *NTAPI IoGetActivityIdThread(void)
{
    return PsCurrentThread()->ActivityId;
}

const GUID *NTAPI IoSetActivityIdThread(const GUID *activity)
{
    PETHREAD thread = PsCurrentThread();
    const GUID *previous = thread->ActivityId;
    thread->ActivityId = activity;
    return previous;
}

void NTAPI IoClearActivityIdThread(const GUID *original)
{
    PsCurrentThread()->ActivityId = original;
}

NTSTATUS NTAPI IoGetActivityIdIrp(PIRP irp, GUID *guid);

/* the irp's activity becomes the thread's while it works for the irp, the one before handed back. */
NTSTATUS NTAPI IoPropagateActivityIdToThread(PIRP irp, GUID *activity, const GUID **original)
{
    NTSTATUS status = IoGetActivityIdIrp(irp, activity);
    if (!NT_SUCCESS(status))
        return status;
    *original = IoSetActivityIdThread(activity);
    return STATUS_SUCCESS;
}

/* the transfer is an event of the i/o trace provider, and no session of mime enables it. */
NTSTATUS NTAPI IoTransferActivityId(const GUID *activity, const GUID *related)
{
    return STATUS_SUCCESS;
}

/* the name buffer grows in steps of 56, 120 and 248 bytes, as windows sizes it. */
NTSTATUS NTAPI IoReplaceFileObjectName(PFILE_OBJECT file, PWSTR name, USHORT length)
{
    USHORT maximum = file->FileName.MaximumLength;
    if (length > maximum) {
        maximum = length < 56 ? 56 : length < 120 ? 120 : length < 248 ? 248 : length;
        PWSTR buffer = ExAllocatePool2(POOL_FLAG_PAGED, maximum, KI_TAG('I', 'o', 'N', 'm'));
        if (!buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        if (file->FileName.Buffer)
            ExFreePool(file->FileName.Buffer);
        file->FileName.Buffer = buffer;
        file->FileName.MaximumLength = maximum;
    }
    file->FileName.Length = length;
    if (length) {
        memset(file->FileName.Buffer, 0, maximum);
        memmove(file->FileName.Buffer, name, length);
    }
    return STATUS_SUCCESS;
}

/* IoCheckEaBufferValidity: each entry padded to four bytes up to the next, its name ended with a null. */
NTSTATUS NTAPI IoCheckEaBufferValidity(PVOID buffer, ULONG length, PULONG error_offset)
{
    const UCHAR *e = buffer;
    if (length > 0x7FFFFFFF) {
        *error_offset = 0;
        return STATUS_EA_LIST_INCONSISTENT_;
    }
    while (length >= 8) {
        UCHAR name_length = e[5];
        USHORT value_length = *(const USHORT *)(e + 6);
        ULONG size = name_length + value_length + 9u;
        if (length < size || e[8 + name_length])
            break;
        ULONG next = *(const ULONG *)e;
        if (!next)
            return STATUS_SUCCESS;
        if (((size + 3) & ~3u) != next || (LONG)next < 0 || length < next)
            break;
        length -= next;
        e += next;
    }
    *error_offset = (ULONG)(e - (const UCHAR *)buffer);
    return STATUS_EA_LIST_INCONSISTENT_;
}

/* a file object of a server silo carries its silo in its extension, which mime never makes. */
PVOID NTAPI IoGetSilo(PFILE_OBJECT file)
{
    return nullptr;
}

PVOID NTAPI IoGetSiloParameters(PFILE_OBJECT file)
{
    return nullptr;
}

/* only a file object opened with the flag that ignores sharing does, which takes an extension mime never makes. */
BOOLEAN NTAPI IoIsFileObjectIgnoringSharing(PFILE_OBJECT file)
{
    return FALSE;
}

/* the file system device the volume is mounted with, else the device the file object was opened on. */
PDEVICE_OBJECT NTAPI IoGetBaseFileSystemDeviceObject(PFILE_OBJECT file)
{
    if (file->Vpb && file->Vpb->DeviceObject)
        return file->Vpb->DeviceObject;
    if ((file->Flags & FO_DIRECT_DEVICE_OPEN_) || !file->DeviceObject->Vpb || !file->DeviceObject->Vpb->DeviceObject)
        return file->DeviceObject;
    return file->DeviceObject->Vpb->DeviceObject;
}

/* no device is a physical device object with a node, see io/pnpapi.c. */
NTSTATUS NTAPI IoGetDeviceNumaNode(PDEVICE_OBJECT pdo, PUSHORT node)
{
    return STATUS_INVALID_PARAMETER;
}

/* the attribution of an irp to a disk i/o owner sits in its extension, set by nobody here. */
NTSTATUS NTAPI IoGetIoAttributionHandle(PIRP irp, PVOID *handle)
{
    return STATUS_NOT_FOUND_;
}

NTSTATUS NTAPI IoRecordIoAttribution(PVOID context, PVOID information)
{
    return STATUS_SUCCESS;
}

static NTSTATUS send_simple(PDEVICE_OBJECT device, PFILE_OBJECT file, UCHAR major)
{
    PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    KEVENT done;
    IO_STATUS_BLOCK iosb = {};
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    irp->UserEvent = &done;
    irp->UserIosb = &iosb;
    irp->RequestorMode = KernelMode;
    irp->Flags = IRP_SYNCHRONOUS_API;
    irp->Tail.Overlay.Thread = PsCurrentThread();
    irp->Tail.Overlay.OriginalFileObject = file;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = major;
    stack->FileObject = file;
    NTSTATUS status = IofCallDriver(device, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
        status = iosb.Status;
    }
    IoFreeIrp(irp);
    return status;
}

/*
 * a filter undoes an open the file system below it let through: the file system hears the cleanup and the close, and
 * the file object stays as cancelled. once a handle exists that is a bug of the caller.
 */
void NTAPI IoCancelFileOpen(PDEVICE_OBJECT device, PFILE_OBJECT file)
{
    if (file->Flags & FO_HANDLE_CREATED)
        KeBugCheckEx(0xE8, (ULONG_PTR)file, (ULONG_PTR)device, 0, 0); /* INVALID_CANCEL_OF_FILE_OPEN. */
    send_simple(device, file, IRP_MJ_CLEANUP);
    send_simple(device, file, IRP_MJ_CLOSE);
    file->Flags |= FO_FILE_OPEN_CANCELLED_;
}

NTSTATUS NTAPI IoSetIoPriorityHintIntoThread(PETHREAD thread, ULONG hint)
{
    if (hint >= IO_PRIORITY_TYPES)
        return STATUS_INVALID_PARAMETER;
    thread->IoPriority = (UCHAR)hint;
    return STATUS_SUCCESS;
}

PVOID *FsRtlpFileObjectExtension(PFILE_OBJECT file, BOOLEAN create);

/* the hint plus one in the file object's extension, where IoRetrievePriorityInfo reads it. */
NTSTATUS NTAPI IoSetIoPriorityHintIntoFileObject(PFILE_OBJECT file, ULONG hint)
{
    if (hint >= IO_PRIORITY_TYPES)
        return STATUS_INVALID_PARAMETER;
    PULONG extension = (PULONG)FsRtlpFileObjectExtension(file, TRUE);
    if (!extension)
        return STATUS_INSUFFICIENT_RESOURCES;
    extension[22] = hint + 1;
    return STATUS_SUCCESS;
}
