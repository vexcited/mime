#include "../ntos.h"

/*
 * the file objects a file system makes for its own streams, the volume's metadata or a directory it caches: on the
 * volume of the given file or device, with no create sent, and a close sent when the last reference goes.
 */
#define FO_STREAM_FILE_ 0x00000100

typedef struct _CREATE_STREAM_OPTIONS {
    USHORT Size;
    USHORT Flags;
    PDEVICE_OBJECT TargetDeviceObject;
} CREATE_STREAM_OPTIONS;

static NTSTATUS create_stream(PFILE_OBJECT related, PDEVICE_OBJECT device, PFILE_OBJECT *out)
{
    PDEVICE_OBJECT target = related ? related->DeviceObject : device;
    PFILE_OBJECT file;
    NTSTATUS status = ObCreateObject(IoFileObjectTypeObject, nullptr, KernelMode, sizeof(FILE_OBJECT), (PVOID *)&file);
    if (!NT_SUCCESS(status))
        return status;
    memset(file, 0, sizeof(*file));
    file->Type = IO_TYPE_FILE;
    file->Size = sizeof(FILE_OBJECT);
    file->DeviceObject = target;
    file->Vpb = related ? related->Vpb : target->Vpb;
    file->Flags = FO_STREAM_FILE_ | FO_HANDLE_CREATED;
    KeInitializeEvent(&file->Lock, SynchronizationEvent, FALSE);
    KeInitializeEvent(&file->Event, NotificationEvent, FALSE);
    *out = file;
    return STATUS_SUCCESS;
}

PFILE_OBJECT NTAPI IoCreateStreamFileObjectLite(PFILE_OBJECT related, PDEVICE_OBJECT device)
{
    PFILE_OBJECT file;
    NTSTATUS status = create_stream(related, device, &file);
    if (!NT_SUCCESS(status))
        ExRaiseStatus(status);
    return file;
}

/* the same with a kernel handle, which the caller may keep; without one the handle is closed and only the reference stays. */
PFILE_OBJECT NTAPI IoCreateStreamFileObjectEx(PFILE_OBJECT related, PDEVICE_OBJECT device, PHANDLE handle)
{
    PFILE_OBJECT file;
    NTSTATUS status = create_stream(related, device, &file);
    if (!NT_SUCCESS(status))
        ExRaiseStatus(status);
    HANDLE h;
    ObReferenceObject(file);
    status = ObInsertObject(file, 0x1F01FF, OBJ_KERNEL_HANDLE, &h);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(file);
        ExRaiseStatus(status);
    }
    if (handle)
        *handle = h;
    else
        ZwClose(h);
    return file;
}

PFILE_OBJECT NTAPI IoCreateStreamFileObject(PFILE_OBJECT related, PDEVICE_OBJECT device)
{
    return IoCreateStreamFileObjectEx(related, device, nullptr);
}

NTSTATUS NTAPI IoCreateStreamFileObjectEx2(CREATE_STREAM_OPTIONS *options, PFILE_OBJECT related, PDEVICE_OBJECT device,
                                           PFILE_OBJECT *stream, PHANDLE handle)
{
    if (!options || options->Size < sizeof(*options))
        return STATUS_INVALID_PARAMETER;
    PDEVICE_OBJECT target = options->TargetDeviceObject ? options->TargetDeviceObject : device;
    NTSTATUS status = create_stream(related, target, stream);
    if (!NT_SUCCESS(status))
        return status;
    if (!handle)
        return STATUS_SUCCESS;
    ObReferenceObject(*stream);
    status = ObInsertObject(*stream, 0x1F01FF, OBJ_KERNEL_HANDLE, handle);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(*stream);
        *stream = nullptr;
    }
    return status;
}
