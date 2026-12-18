#include "fsrtl.h"

/* the small routines of the file system runtime: status classes, reparse buffers, cancellable waits, volume events. */
#define STATUS_IO_REPARSE_TAG_INVALID_ ((NTSTATUS)0xC0000276L)
#define STATUS_IO_REPARSE_DATA_INVALID_ ((NTSTATUS)0xC0000278L)
#define STATUS_INVALID_DEVICE_REQUEST_ ((NTSTATUS)0xC0000010L)
#define STATUS_CANCELLED_ ((NTSTATUS)0xC0000120L)
#define STATUS_THREAD_IS_TERMINATING_ ((NTSTATUS)0xC000004BL)
#define STATUS_INTEGER_OVERFLOW_ ((NTSTATUS)0xC0000095L)
#define IO_REPARSE_TAG_MOUNT_POINT_ 0xA0000003u
#define IO_REPARSE_TAG_SYMLINK_ 0xA000000Cu
#define IO_REPARSE_TAG_RESERVED_INVALID 0xA0000019u
#define FSRTL_FLAG2_IS_PAGING_FILE 0x08
#define IOCTL_STORAGE_QUERY_DEPENDENT_VOLUME 0x2D1190
#define IOCTL_VOLUME_IS_OFFLINE_BALANCE 0x66001B

/* the exceptions a file system does not expect from its callers' buffers, which it turns into a generic status. */
BOOLEAN NTAPI FsRtlIsNtstatusExpected(NTSTATUS status)
{
    switch ((ULONG)status) {
    case 0x80000001:
    case 0x80000002:
    case 0x80000003:
    case 0xC0000005:
    case 0xC000001D:
    case 0xC0000046:
    case 0xC0000047:
    case 0xC000008C:
    case 0xC0000094:
    case 0xC0000096:
    case 0xC00000AA:
    case 0xC0000409:
    case 0xC0000420:
        return FALSE;
    default:
        return TRUE;
    }
}

NTSTATUS NTAPI FsRtlNormalizeNtstatus(NTSTATUS exception, NTSTATUS generic)
{
    return FsRtlIsNtstatusExpected(exception) ? exception : generic;
}

/* every error but the device busy kinds a retry may pass. */
BOOLEAN NTAPI FsRtlIsTotalDeviceFailure(NTSTATUS status)
{
    return status < 0 && status != (NTSTATUS)0xC000003F && status != (NTSTATUS)0xC000009C &&
           status != (NTSTATUS)0xC0000470;
}

/* FsRtlValidateReparsePointBuffer, the checks and their statuses in its order. */
NTSTATUS NTAPI FsRtlValidateReparsePointBuffer(ULONG length, PVOID buffer)
{
    const UCHAR *b = buffer;
    ULONG tag = *(const ULONG *)b;
    USHORT data_length = *(const USHORT *)(b + 4);
    if (length - 8 > 0x3FF8)
        return STATUS_IO_REPARSE_DATA_INVALID_;
    if ((tag & 0x0FFF0000) || tag <= 2 || (tag & 0xC0000000) == 0x40000000 || tag == IO_REPARSE_TAG_RESERVED_INVALID ||
        (tag & 0x30000000) == 0x30000000)
        return STATUS_IO_REPARSE_TAG_INVALID_;
    ULONG plain = data_length + 8u, with_guid = data_length + 24u;
    if (plain != length) {
        if (with_guid != length)
            return STATUS_IO_REPARSE_DATA_INVALID_;
        /* a third party tag carries its guid, which may not be zero, and the microsoft link tags have none. */
        static const UCHAR zero[16];
        if ((!(tag & 0x80000000) && !memcmp(b + 8, zero, 16)) || tag == IO_REPARSE_TAG_MOUNT_POINT_ ||
            tag == IO_REPARSE_TAG_SYMLINK_)
            return STATUS_IO_REPARSE_DATA_INVALID_;
        return STATUS_SUCCESS;
    }
    if (!(tag & 0x80000000))
        return STATUS_IO_REPARSE_DATA_INVALID_;
    USHORT substitute_offset = *(const USHORT *)(b + 8), substitute_length = *(const USHORT *)(b + 10);
    USHORT print_offset = *(const USHORT *)(b + 12), print_length = *(const USHORT *)(b + 14);
    if (tag == IO_REPARSE_TAG_SYMLINK_) {
        if (data_length < 12)
            return STATUS_IO_REPARSE_DATA_INVALID_;
        if ((USHORT)(substitute_offset + substitute_length) < substitute_offset ||
            (USHORT)(print_offset + print_length) < print_offset)
            return STATUS_INTEGER_OVERFLOW_;
        if (plain < (ULONG)(USHORT)(print_offset + print_length) + 20 ||
            plain < (ULONG)(USHORT)(substitute_offset + substitute_length) + 20 || !substitute_length ||
            !print_length || (substitute_length & 1) || (print_length & 1) || (substitute_offset & 1))
            return STATUS_IO_REPARSE_DATA_INVALID_;
        return (print_offset & 1) ? STATUS_IO_REPARSE_DATA_INVALID_ : STATUS_SUCCESS;
    }
    if (tag != IO_REPARSE_TAG_MOUNT_POINT_)
        return STATUS_SUCCESS;
    if (data_length < 8)
        return STATUS_IO_REPARSE_DATA_INVALID_;
    USHORT total = (USHORT)(print_length + substitute_length);
    if (total < substitute_length || (USHORT)(substitute_length + 2) < substitute_length)
        return STATUS_INTEGER_OVERFLOW_;
    if (substitute_offset || print_offset != substitute_length + 2)
        return STATUS_IO_REPARSE_DATA_INVALID_;
    return data_length == total + 12 ? STATUS_SUCCESS : STATUS_IO_REPARSE_DATA_INVALID_;
}

/* alertable kernel waits, given up when the thread is ending or the request is cancelled. */
NTSTATUS NTAPI FsRtlCancellableWaitForMultipleObjects(ULONG count, PVOID objects[], WAIT_TYPE type,
                                                      PLARGE_INTEGER timeout, PKWAIT_BLOCK blocks, PIRP irp)
{
    ULONG64 deadline = 0;
    BOOLEAN relative = timeout && timeout->QuadPart < 0;
    if (relative)
        deadline = KeQueryInterruptTime() - timeout->QuadPart;
    for (;;) {
        NTSTATUS status = count == 1
                              ? KeWaitForSingleObject(objects[0], Executive, KernelMode, TRUE, timeout)
                              : KeWaitForMultipleObjects(count, objects, type, Executive, KernelMode, TRUE, timeout,
                                                         blocks);
        if (status != STATUS_ALERTED)
            return status;
        if (PsIsThreadTerminating(PsCurrentThread()))
            return STATUS_THREAD_IS_TERMINATING_;
        if (irp && irp->Cancel)
            return STATUS_CANCELLED_;
        if (relative) {
            ULONG64 now = KeQueryInterruptTime();
            if (now >= deadline)
                return STATUS_TIMEOUT;
            timeout->QuadPart = -(LONGLONG)(deadline - now);
        }
    }
}

NTSTATUS NTAPI FsRtlCancellableWaitForSingleObject(PVOID object, PLARGE_INTEGER timeout, PIRP irp)
{
    PVOID objects[1] = {object};
    return FsRtlCancellableWaitForMultipleObjects(1, objects, WaitAny, timeout, nullptr, irp);
}

/* the applications of volume startup, autochk and friends, finished before any driver here runs. */
BOOLEAN NTAPI FsRtlAreVolumeStartupApplicationsComplete(void)
{
    return TRUE;
}

/* a successful dismount is counted where user mode sees it. */
void NTAPI FsRtlDismountComplete(PDEVICE_OBJECT device, NTSTATUS status)
{
    if (NT_SUCCESS(status))
        __atomic_add_fetch(&SharedUserData->DismountCount, 1, __ATOMIC_ACQ_REL);
}

/* the routines a file system filter has called around the operations of the memory and cache managers. */
NTSTATUS NTAPI FsRtlRegisterFileSystemFilterCallbacks(PDRIVER_OBJECT driver, PVOID callbacks)
{
    if (!driver || !callbacks)
        return STATUS_INVALID_PARAMETER;
    ULONG size = *(const ULONG *)callbacks;
    PVOID copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('F', 'S', 'm', 'g'));
    if (!copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(copy, callbacks, size);
    driver->DriverExtension->FsFilterCallbacks = copy;
    return STATUS_SUCCESS;
}

LOGICAL NTAPI FsRtlIsPagingFile(PFILE_OBJECT file)
{
    const UCHAR *header = file->FsContext;
    return header && (header[6] & FSRTL_FLAG2_IS_PAGING_FILE);
}

static volatile LONG g_mobile_os_state;

BOOLEAN NTAPI FsRtlIsMobileOS(void)
{
  LONG state = __atomic_load_n(&g_mobile_os_state, __ATOMIC_ACQUIRE);
  if (state)
    return state == 2;

  BOOLEAN mobile = FALSE;
  KUSER_SHARED_DATA *k = SharedUserData;
  if (k && k->ProductTypeIsValid && k->NtProductType == 1 &&
      (k->SuiteMask & 0x00020000u)) {
    mobile = TRUE;
  }

  if (!mobile && KeGetCurrentIrql() == PASSIVE_LEVEL) {
    UNICODE_STRING path = RTL_CONSTANT_STRING(
      L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\"
      L"ProductOptions"
    );
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"MobileOS");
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
        mobile = TRUE;
      }

      ZwClose(key);
    }

    __atomic_store_n(&g_mobile_os_state, mobile ? 2 : 1, __ATOMIC_RELEASE);
  }

  return mobile;
}

static NTSTATUS device_control(PDEVICE_OBJECT device, ULONG code, PVOID in, ULONG in_len, PVOID out, ULONG out_len,
                               PIO_STATUS_BLOCK iosb)
{
    KEVENT done;
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    PIRP irp = IoBuildDeviceIoControlRequest(code, device, in, in_len, out, out_len, FALSE, &done, iosb);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = IofCallDriver(device, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
        status = iosb->Status;
    }
    return status;
}

NTSTATUS NTAPI FsRtlBalanceReads(PDEVICE_OBJECT device)
{
    IO_STATUS_BLOCK iosb = {};
    return device_control(device, IOCTL_VOLUME_IS_OFFLINE_BALANCE, nullptr, 0, nullptr, 0, &iosb);
}

/* VirtualDiskMaxTreeDepth of the file system policy keys, 2 and no more. */
ULONG NTAPI FsRtlQueryMaximumVirtualDiskNestingLevel(void)
{
    static const PCWSTR keys[] = {L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\FsDepends\\Parameters",
                                  L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\FileSystem\\GroupPolicyKeys"};
    ULONG level = 2;
    for (ULONG i = 0; i < RTL_NUMBER_OF(keys); i++) {
        UNICODE_STRING path, value = RTL_CONSTANT_STRING(L"VirtualDiskMaxTreeDepth");
        RtlInitUnicodeString(&path, keys[i]);
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
        HANDLE key;
        if (!NT_SUCCESS(ZwOpenKey(&key, 0x20019, &oa)))
            continue;
        UCHAR raw[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 4];
        ULONG got;
        if (NT_SUCCESS(ZwQueryValueKey(key, &value, KeyValuePartialInformation, raw, sizeof(raw), &got)) &&
            *(PULONG)((PKEY_VALUE_PARTIAL_INFORMATION)raw)->Data <= 2)
            level = *(PULONG)((PKEY_VALUE_PARTIAL_INFORMATION)raw)->Data;
        ZwClose(key);
    }
    return level;
}

/* the volume a disk, a cd or a virtual disk device stands on, asked of the storage stack below it. */
NTSTATUS NTAPI FsRtlGetVirtualDiskNestingLevel(PDEVICE_OBJECT device, PULONG level, PULONG flags)
{
    ULONG type = device->DeviceType;
    if (type > 0x24 || !((0x100000018Cull >> type) & 1))
        return STATUS_INVALID_DEVICE_REQUEST_;
    ULONG64 in = 1;
    UCHAR out[0x14] = {};
    IO_STATUS_BLOCK iosb = {};
    ULONG nesting = 0, result_flags = 1;
    NTSTATUS status = device_control(device, IOCTL_STORAGE_QUERY_DEPENDENT_VOLUME, &in, sizeof(in), out, sizeof(out),
                                     &iosb);
    if (NT_SUCCESS(status) && iosb.Information >= sizeof(out) && *(PULONG)out == 1) {
        ULONG reported = *(PULONG)(out + 8), maximum = FsRtlQueryMaximumVirtualDiskNestingLevel();
        nesting = reported > maximum ? maximum : reported;
        if (out[4])
            result_flags = 0;
        if (out[12] & 2)
            result_flags |= 2;
    } else if (status != STATUS_INSUFFICIENT_RESOURCES) {
        status = STATUS_SUCCESS;
    }
    *level = nesting;
    if (flags)
        *flags = result_flags;
    return status;
}
