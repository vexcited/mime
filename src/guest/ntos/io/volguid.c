#include "../ntos.h"

/* the \??\Volume{guid} name of a volume, as the mount manager lists it among the points of the volume's device. */
#define IOCTL_MOUNTMGR_QUERY_POINTS 0x6D0008
#define IOCTL_MOUNTDEV_QUERY_DEVICE_NAME 0x4D0008
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define STATUS_INVALID_BUFFER_SIZE_ ((NTSTATUS)0xC0000206L)
#define VOLUME_TAG KI_TAG('D', '2', 'G', ' ')
#define POINT_SIZE 24

static NTSTATUS call(PDEVICE_OBJECT device, ULONG code, PVOID in, ULONG in_size, PVOID out, ULONG out_size)
{
    KEVENT done;
    IO_STATUS_BLOCK iosb = {};
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    PIRP irp = IoBuildDeviceIoControlRequest(code, device, in, in_size, out, out_size, FALSE, &done, &iosb);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = IofCallDriver(device, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
        status = iosb.Status;
    }
    return status;
}

NTSTATUS NTAPI IoVolumeDeviceNameToGuidPath(PUNICODE_STRING device_name, PUNICODE_STRING guid_path)
{
    if (device_name->Length > 0xF000)
        return STATUS_INVALID_PARAMETER;
    ULONG in_size = POINT_SIZE + device_name->Length + 2;
    PUCHAR in = ExAllocatePool2(POOL_FLAG_PAGED, in_size, VOLUME_TAG);
    if (!in)
        return STATUS_INSUFFICIENT_RESOURCES;
    *(PULONG)(in + 16) = POINT_SIZE;
    *(PUSHORT)(in + 20) = device_name->Length;
    memcpy(in + POINT_SIZE, device_name->Buffer, device_name->Length);
    UNICODE_STRING manager_name = RTL_CONSTANT_STRING(L"\\Device\\MountPointManager");
    PFILE_OBJECT file;
    PDEVICE_OBJECT manager;
    NTSTATUS status = IoGetDeviceObjectPointer(&manager_name, FILE_READ_ATTRIBUTES, &file, &manager);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(in, VOLUME_TAG);
        return status;
    }
    ULONG head[8] = {};
    PULONG points = nullptr;
    status = call(manager, IOCTL_MOUNTMGR_QUERY_POINTS, in, in_size, head, sizeof(head));
    if (NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW) {
        ULONG size = head[0] + 32;
        if (size > 0xFFFF) {
            status = STATUS_INVALID_BUFFER_SIZE_;
        } else if (!(points = ExAllocatePool2(POOL_FLAG_PAGED, size, VOLUME_TAG))) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else if (NT_SUCCESS(status = call(manager, IOCTL_MOUNTMGR_QUERY_POINTS, in, in_size, points, size))) {
            status = STATUS_NOT_FOUND_;
            for (ULONG i = 0; i < points[1]; i++) {
                PULONG point = points + 2 + 6 * i;
                PCWSTR link = (PCWSTR)((PUCHAR)points + point[0]);
                if (_wcsnicmp(L"\\??\\Volume", link, 10))
                    continue;
                USHORT length = (USHORT)point[1];
                guid_path->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, length + sizeof(WCHAR), VOLUME_TAG);
                if (!guid_path->Buffer) {
                    status = STATUS_INSUFFICIENT_RESOURCES;
                    guid_path->Length = guid_path->MaximumLength = 0;
                    break;
                }
                memcpy(guid_path->Buffer, link, length);
                guid_path->Buffer[length / sizeof(WCHAR)] = 0;
                guid_path->Length = length;
                guid_path->MaximumLength = length + sizeof(WCHAR);
                status = STATUS_SUCCESS;
                break;
            }
        }
    }
    if (points)
        ExFreePoolWithTag(points, VOLUME_TAG);
    ExFreePoolWithTag(in, VOLUME_TAG);
    ObDereferenceObject(file);
    return status;
}

/* the guid is the 38 characters after \??\Volume. */
static NTSTATUS guid_of_path(PUNICODE_STRING path, GUID *guid)
{
    UNICODE_STRING text = {(USHORT)(path->Length - 20), (USHORT)(path->MaximumLength - 20), path->Buffer + 10};
    NTSTATUS status = RtlGUIDFromString(&text, guid);
    ExFreePool(path->Buffer);
    return status;
}

NTSTATUS NTAPI IoVolumeDeviceNameToGuid(PUNICODE_STRING device_name, GUID *guid)
{
    UNICODE_STRING path = {};
    NTSTATUS status = IoVolumeDeviceNameToGuidPath(device_name, &path);
    return NT_SUCCESS(status) ? guid_of_path(&path, guid) : status;
}

/*
 * disks, cd-roms and virtual disks only, asked for their device name first. a volume of mime is its own file system's
 * device, so that type stands for the disk type a volume device has in windows.
 */
NTSTATUS NTAPI IoVolumeDeviceToGuidPath(PDEVICE_OBJECT device, PUNICODE_STRING guid_path)
{
    if (device->DeviceType != 0x02 && device->DeviceType != FILE_DEVICE_DISK &&
        device->DeviceType != FILE_DEVICE_DISK_FILE_SYSTEM && device->DeviceType != 0x1F &&
        device->DeviceType != 0x24)
        return STATUS_INVALID_PARAMETER;
    struct {
        USHORT Length;
        WCHAR Name[255];
    } name = {};
    NTSTATUS status = call(device, IOCTL_MOUNTDEV_QUERY_DEVICE_NAME, nullptr, 0, &name, sizeof(name));
    if (!NT_SUCCESS(status))
        return status;
    USHORT length = name.Length >= 510 ? 510 : name.Length;
    UNICODE_STRING device_name = {length, length, name.Name};
    UNICODE_STRING path = {};
    status = IoVolumeDeviceNameToGuidPath(&device_name, &path);
    if (NT_SUCCESS(status))
        *guid_path = path;
    return status;
}

NTSTATUS NTAPI IoVolumeDeviceToGuid(PDEVICE_OBJECT device, GUID *guid)
{
    UNICODE_STRING path = {};
    NTSTATUS status = IoVolumeDeviceToGuidPath(device, &path);
    return NT_SUCCESS(status) ? guid_of_path(&path, guid) : status;
}
