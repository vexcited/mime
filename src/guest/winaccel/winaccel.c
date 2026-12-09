#include <mime/ddk.h>
#include "rtl.h"

#define STATUS_NOT_IMPLEMENTED_ ((NTSTATUS)0xC0000002L)
#define STATUS_INVALID_DEVICE_REQUEST_ ((NTSTATUS)0xC0000010L)
#define STATUS_REVISION_MISMATCH_ ((NTSTATUS)0xC0000059L)
#define STATUS_DEVICE_DOES_NOT_EXIST_ ((NTSTATUS)0xC00000C0L)
#define STATUS_PENDING_ ((NTSTATUS)0x00000103L)
#define ACCEL_TAG 0x65636341 /* "Acce" */

#define IOCTL_ACCEL_QUERY_INFORMATION 0x64100C
#define IOCTL_ACCEL_ENABLE_SVM 0x641004
#define IOCTL_ACCEL_ENABLE_KERNEL_SVM 0x641400

/* acquisition flags: 1 the caller names the interfaces, 2 and 0x10000 shared virtual memory of user and kernel. */
#define ACCEL_FLAG_INTERFACE_LIST 0x1
#define ACCEL_FLAG_USER_SVM 0x2
#define ACCEL_FLAG_KERNEL_SVM 0x10000
#define ACCEL_FLAG_PAGED_STATE 0x20000
#define ACCEL_FLAG_SYNC_REFUSED 0x140000
#define ACCEL_FLAGS_KNOWN 0x170003

NTKERNELAPI BOOLEAN NTAPI ExAcquireResourceExclusiveLite(PERESOURCE resource, BOOLEAN wait);
NTKERNELAPI NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTKERNELAPI NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                                           PULONG returned);

/* the header every structure of the interface starts with: its version, not zero, and its size. */
typedef struct ACCEL_HEADER {
    USHORT Version;
    USHORT Size;
} ACCEL_HEADER;

typedef struct ACCEL_WORKSPACE_PARAMETERS {
    ACCEL_HEADER Header;
    const GUID *Client;
    ULONG Flags;
    PDRIVER_OBJECT Driver;
} ACCEL_WORKSPACE_PARAMETERS;

typedef struct ACCEL_ACQUIRE_PARAMETERS {
    ACCEL_HEADER Header;
    PVOID Workspace;
    GUID *InterfaceClass;
    ULONG AcceleratorCount;
    ULONG ResourcesPerAccelerator;
    PULONG Nodes;
    PVOID Context;
    PVOID Callback;
    ULONG Flags;
    PWSTR Interfaces;
    ULONG InterfacesSize;
    PVOID Reserved;
} ACCEL_ACQUIRE_PARAMETERS;

typedef struct ACCEL_ACQUIRE_RESULT {
    ACCEL_HEADER Header;
    NTSTATUS Status;
    ULONG ResourceCount;
    PVOID *Resources;
    ULONG ResourcesSize;
} ACCEL_ACQUIRE_RESULT;

typedef struct ACCEL_QUERY {
    ACCEL_HEADER Header;
    ULONG Class;
    struct ACCEL_RESOURCE *Resource;
} ACCEL_QUERY;

typedef struct ACCEL_WORKSPACE {
    LIST_ENTRY Devices;
    ULONG DeviceCount;
    LIST_ENTRY Notifications;
    ERESOURCE Lock;
    const GUID *Client;
    ULONG Flags;
    LARGE_INTEGER Frequency;
    PDRIVER_OBJECT Driver;
} ACCEL_WORKSPACE;

typedef struct ACCEL_DEVICE {
    LIST_ENTRY Link;
    ACCEL_WORKSPACE *Workspace;
    HANDLE File;
    ULONG Flags;
    PWSTR Interface;
    LONG64 References;
    ULONG Kind;
    ULONG64 Capabilities;
    ULONG MaximumTransfer;
    LIST_ENTRY Shares;
    ERESOURCE ShareLock;
} ACCEL_DEVICE;

typedef struct ACCEL_RESOURCE {
    LIST_ENTRY Link;
    ACCEL_DEVICE *Device;
    LONG Closed;
    PVOID Portal;
    ULONG QueueSize, QueueThreshold;
} ACCEL_RESOURCE;

typedef struct ACCEL_SHARE {
    LIST_ENTRY Link;
    ACCEL_RESOURCE *Resource;
    HANDLE File;
    PEPROCESS Process;
    ULONG Pasid;
} ACCEL_SHARE;

static NTSTATUS verify_passive(void)
{
    return KeGetCurrentIrql() != PASSIVE_LEVEL ? STATUS_INVALID_DEVICE_REQUEST_ : STATUS_SUCCESS;
}

static void lock(PERESOURCE resource)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(resource, TRUE);
}

static void unlock(PERESOURCE resource)
{
    ExReleaseResourceLite(resource);
    KeLeaveCriticalRegion();
}

static BOOLEAN is_genuine_intel(void)
{
#if defined(__x86_64__)
    ULONG a = 0, b, c = 0, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    return b == 0x756E6547 && d == 0x49656E69 && c == 0x6C65746E;
#else
    return FALSE;
#endif
}

/* DisableMmOffload under Control\WinAccel, a dword that is not zero. */
static BOOLEAN memory_manager_offload_disabled(void)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\WinAccel");
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"DisableMmOffload");
    OBJECT_ATTRIBUTES attributes;
    HANDLE key = nullptr;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    if (!NT_SUCCESS(ZwOpenKey(&key, 0x20019, &attributes)))
        return FALSE;
    struct {
        ULONG TitleIndex, Type, DataLength, Data;
    } info = {0};
    ULONG length = 0;
    NTSTATUS status = ZwQueryValueKey(key, &name, 2, &info, sizeof(info), &length);
    ZwClose(key);
    return NT_SUCCESS(status) && info.Type == 4 && info.DataLength == sizeof(ULONG) && info.Data;
}

/*
 * AccelInitializeOffloadWorkspace of WinAccel 26300. the accelerators it knows are those of intel processors: on
 * any other processor the answer is STATUS_NOT_SUPPORTED. the memory manager, which names itself by this guid, is
 * also refused when the registry turns its offload off.
 */
NTSTATUS NTAPI AccelInitializeOffloadWorkspace(const ACCEL_WORKSPACE_PARAMETERS *parameters, PVOID *workspace)
{
    static const GUID memory_manager = {0x3a127057, 0x2821, 0x4cb5, {0xbe, 0x81, 0xc9, 0x2e, 0x7c, 0x6b, 0xb7, 0x08}};
    ACCEL_WORKSPACE *w = nullptr;
    NTSTATUS status = verify_passive();
    if (!NT_SUCCESS(status))
        goto done;
    status = STATUS_INVALID_PARAMETER;
    if (!parameters || !workspace || !parameters->Client)
        goto done;
    status = STATUS_REVISION_MISMATCH_;
    if (!parameters->Header.Version || parameters->Header.Size < 0x20)
        goto done;
    status = STATUS_NOT_SUPPORTED;
    if (!is_genuine_intel())
        goto done;
    if (!memcmp(parameters->Client, &memory_manager, sizeof(GUID)) && memory_manager_offload_disabled())
        goto done;
    status = STATUS_NO_MEMORY;
    w = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*w), ACCEL_TAG);
    if (!w)
        goto done;
    w->Client = parameters->Client;
    w->Flags = parameters->Flags;
    w->Driver = parameters->Driver;
    InitializeListHead(&w->Notifications);
    InitializeListHead(&w->Devices);
    ExInitializeResourceLite(&w->Lock);
    KeQueryPerformanceCounter(&w->Frequency);
    status = STATUS_SUCCESS;
done:
    if (workspace)
        *workspace = w;
    return status;
}

static void free_device(ACCEL_DEVICE *device)
{
    if (device->File)
        ZwClose(device->File);
    ExDeleteResourceLite(&device->ShareLock);
    if (device->Interface)
        ExFreePoolWithTag(device->Interface, ACCEL_TAG);
    ExFreePoolWithTag(device, ACCEL_TAG);
}

/* the device leaves its workspace and its file is closed. the workspace lock is taken unless the caller holds it. */
static NTSTATUS close_device(ACCEL_DEVICE *device, BOOLEAN workspace_locked)
{
    ACCEL_WORKSPACE *w = device->Workspace;
    if (!workspace_locked)
        lock(&w->Lock);
    if (device->Link.Flink) {
        RemoveEntryList(&device->Link);
        w->DeviceCount--;
    }
    if (!workspace_locked)
        unlock(&w->Lock);
    free_device(device);
    return STATUS_SUCCESS;
}

void NTAPI AccelDestroyOffloadWorkspace(PVOID workspace)
{
    ACCEL_WORKSPACE *w = workspace;
    if (!NT_SUCCESS(verify_passive()) || !w)
        return;
    lock(&w->Lock);
    while (!IsListEmpty(&w->Notifications)) {
        PLIST_ENTRY entry = RemoveHeadList(&w->Notifications);
        ExFreePoolWithTag(entry, ACCEL_TAG);
    }
    while (!IsListEmpty(&w->Devices))
        close_device(CONTAINING_RECORD(w->Devices.Flink, ACCEL_DEVICE, Link), TRUE);
    unlock(&w->Lock);
    ExDeleteResourceLite(&w->Lock);
    ExFreePoolWithTag(w, ACCEL_TAG);
}

/*
 * the interfaces of a class as one list of names, each terminated, the list ended by an empty one. a class with no
 * device gives STATUS_DEVICE_DOES_NOT_EXIST, as does a kernel that keeps no device interfaces at all.
 */
NTSTATUS NTAPI AccelEnumAccelerators(GUID *interface_class, PVOID buffer, PULONG size, PULONG count)
{
    NTSTATUS status = verify_passive();
    if (!NT_SUCCESS(status))
        return status;
    if (!size)
        return STATUS_INVALID_PARAMETER;
    UNICODE_STRING routine = RTL_CONSTANT_STRING(L"IoGetDeviceInterfaces");
    NTSTATUS(NTAPI *get_interfaces)(const GUID *, PDEVICE_OBJECT, ULONG, PWSTR *) = MmGetSystemRoutineAddress(&routine);
    if (!get_interfaces)
        return STATUS_DEVICE_DOES_NOT_EXIST_;
    PWSTR list = nullptr;
    status = get_interfaces(interface_class, nullptr, 0, &list);
    if (NT_SUCCESS(status) && !*list)
        status = STATUS_DEVICE_DOES_NOT_EXIST_;
    if (NT_SUCCESS(status)) {
        ULONG names = 0, bytes = 0;
        for (PWSTR name = list; *name; name += wcslen(name) + 1) {
            names++;
            bytes += (ULONG)(wcslen(name) + 1) * sizeof(WCHAR);
        }
        bytes += sizeof(WCHAR);
        if (*size < bytes) {
            *size = bytes;
            status = STATUS_BUFFER_TOO_SMALL;
        } else if (!buffer) {
            status = STATUS_INVALID_PARAMETER;
        } else {
            memcpy(buffer, list, bytes);
            *size = bytes;
            if (count)
                *count = names;
        }
    }
    if (list)
        ExFreePoolWithTag(list, ACCEL_TAG);
    return status;
}

static NTSTATUS enumerate_accelerators(GUID *interface_class, PWSTR *list, PULONG size)
{
    PVOID buffer = nullptr;
    ULONG bytes = 0, count = 0;
    for (;;) {
        if (buffer)
            ExFreePoolWithTag(buffer, ACCEL_TAG);
        buffer = nullptr;
        if (bytes) {
            buffer = ExAllocatePool2(POOL_FLAG_PAGED, bytes, ACCEL_TAG);
            if (!buffer)
                return STATUS_NO_MEMORY;
        }
        NTSTATUS status = AccelEnumAccelerators(interface_class, buffer, &bytes, &count);
        if (status == STATUS_BUFFER_TOO_SMALL)
            continue;
        if (!NT_SUCCESS(status)) {
            if (buffer)
                ExFreePoolWithTag(buffer, ACCEL_TAG);
            return status;
        }
        *list = buffer;
        *size = bytes;
        return status;
    }
}

static NTSTATUS open_accelerator(PCWSTR interface, PHANDLE file)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE handle = nullptr;
    RtlInitUnicodeString(&name, interface);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    NTSTATUS status = ZwCreateFile(&handle, 0xC0100000, &attributes, &iosb, nullptr, 0, 3, 1 /* FILE_OPEN */,
                                   0x20 /* FILE_SYNCHRONOUS_IO_NONALERT */, nullptr, 0);
    if (!NT_SUCCESS(status)) {
        if (handle)
            ZwClose(handle);
        return status;
    }
    *file = handle;
    return status;
}

/*
 * the checks and the walk of the interfaces are those of the genuine routine. what follows the open of a device,
 * the requests that reserve its work queues, is not written: a device that opens is let go and counts as one that
 * could not be acquired, so the answer is the STATUS_UNSUCCESSFUL of a walk that acquired nothing.
 */
NTSTATUS NTAPI AccelAcquireResourcesSync(const ACCEL_ACQUIRE_PARAMETERS *parameters, ACCEL_ACQUIRE_RESULT *result)
{
    if (!parameters || !result)
        return STATUS_INVALID_PARAMETER;
    if (!parameters->Header.Version || parameters->Header.Size < 0x58 || !result->Header.Version ||
        result->Header.Size < 0x20)
        return STATUS_REVISION_MISMATCH_;
    ULONG flags = parameters->Flags;
    if (((flags & ACCEL_FLAG_KERNEL_SVM) && (flags & ACCEL_FLAG_USER_SVM)) || (flags & ACCEL_FLAG_SYNC_REFUSED) ||
        (flags & ~ACCEL_FLAGS_KNOWN) || parameters->Reserved || !parameters->AcceleratorCount ||
        !parameters->Context || !parameters->ResourcesPerAccelerator ||
        (result->ResourcesSize && (result->ResourcesSize & 7)))
        return STATUS_INVALID_PARAMETER;
    PWSTR list = nullptr;
    ULONG list_size = 0;
    if (flags & ACCEL_FLAG_INTERFACE_LIST) {
        if (!parameters->Interfaces)
            return STATUS_INVALID_PARAMETER;
        list = parameters->Interfaces;
        list_size = parameters->InterfacesSize;
    } else {
        NTSTATUS status = enumerate_accelerators(parameters->InterfaceClass, &list, &list_size);
        if (!NT_SUCCESS(status))
            return status;
    }
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    ULONG needed = 8 * parameters->AcceleratorCount * parameters->ResourcesPerAccelerator;
    if (result->ResourcesSize < needed) {
        result->ResourcesSize = needed;
        status = STATUS_BUFFER_TOO_SMALL;
    } else {
        PWSTR end = (PWSTR)((PUCHAR)list + list_size);
        for (PWSTR name = list; name < end && *name; name += wcslen(name) + 1) {
            HANDLE file = nullptr;
            if (NT_SUCCESS(open_accelerator(name, &file)))
                ZwClose(file);
        }
    }
    if (list && !(flags & ACCEL_FLAG_INTERFACE_LIST))
        ExFreePoolWithTag(list, ACCEL_TAG);
    return status;
}

/*
 * the asynchronous acquisition waits for interfaces of the class to arrive, through the device interface
 * notifications of plug and play. the kernel has none to register with, so after the checks of the genuine routine
 * the answer is STATUS_NOT_IMPLEMENTED.
 */
NTSTATUS NTAPI AccelAcquireResourcesAsync(const ACCEL_ACQUIRE_PARAMETERS *parameters)
{
    NTSTATUS status = verify_passive();
    if (!NT_SUCCESS(status))
        return status;
    if (!parameters)
        return STATUS_INVALID_PARAMETER;
    if (!parameters->Header.Version || parameters->Header.Size < 0x58)
        return STATUS_REVISION_MISMATCH_;
    ULONG flags = parameters->Flags;
    if (parameters->Reserved || ((flags & ACCEL_FLAG_KERNEL_SVM) && (flags & ACCEL_FLAG_USER_SVM)) ||
        (flags & ~ACCEL_FLAGS_KNOWN) || !parameters->Context || !parameters->ResourcesPerAccelerator)
        return STATUS_INVALID_PARAMETER;
    if ((flags & ACCEL_FLAG_INTERFACE_LIST) && !parameters->Interfaces)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_IMPLEMENTED_;
}

/* the resource is marked closed and gives back its reference on the device, which closes with its last one. */
NTSTATUS NTAPI AccelCloseResource(PVOID resource)
{
    ACCEL_RESOURCE *r = resource;
    NTSTATUS status = verify_passive();
    if (!NT_SUCCESS(status))
        return status;
    if (!r)
        return STATUS_INVALID_PARAMETER;
    _InterlockedExchange(&r->Closed, 1);
    ACCEL_DEVICE *device = r->Device;
    if (__atomic_sub_fetch(&device->References, 1, __ATOMIC_SEQ_CST) == 0)
        return close_device(device, FALSE);
    return STATUS_SUCCESS;
}

/*
 * what a resource tells of itself. classes 0, 1 and 2 are asked of the driver of the device, 3, 4 and 5 answered
 * from what the acquisition kept: the work queue, the capabilities, the compression formats.
 */
NTSTATUS NTAPI AccelQueryResourceInformation(const ACCEL_QUERY *query, PVOID information)
{
    NTSTATUS status = verify_passive();
    if (!NT_SUCCESS(status))
        return status;
    ACCEL_HEADER *out = information;
    if (!query || !out)
        return STATUS_INVALID_PARAMETER;
    if (!query->Header.Version || query->Header.Size < 0x10 || !out->Version || out->Size < 0x68)
        return STATUS_REVISION_MISMATCH_;
    if (query->Class > 5)
        return STATUS_INVALID_PARAMETER;
    ACCEL_RESOURCE *resource = query->Resource;
    ACCEL_DEVICE *device = resource->Device;
    PUCHAR answer = information;
    ULONG64 driver[10] = {0};
    if (query->Class <= 2) {
        static const ULONG lengths[] = {40, 24, 80};
        struct {
            USHORT Version, Spare;
            ULONG Class, Reserved;
        } request = {1, 0, query->Class, 0};
        IO_STATUS_BLOCK iosb = {0};
        status = ZwDeviceIoControlFile(device->File, nullptr, nullptr, nullptr, &iosb, IOCTL_ACCEL_QUERY_INFORMATION,
                                       &request, sizeof(request), driver, lengths[query->Class]);
        if (!NT_SUCCESS(status))
            return status;
    }
    USHORT size = 16;
    switch (query->Class) {
    case 0:
        memcpy(answer + 16, &driver[2], 8);
        break;
    case 1:
        memcpy(answer + 16, &driver[2], 4);
        break;
    case 2:
        memcpy(answer + 8, &driver[1], 16);
        memcpy(answer + 24, &driver[3], 4);
        memcpy(answer + 32, &driver[4], 48);
        size = 72;
        break;
    case 3:
        memcpy(answer + 16, &resource->QueueSize, 4);
        memcpy(answer + 20, &resource->QueueThreshold, 4);
        break;
    case 4: {
        ULONG64 first, capabilities = device->Capabilities, transfer = device->MaximumTransfer;
        memcpy(&first, answer + 8, 8);
        first = (first & ~1ull) | (capabilities & 1);
        memcpy(answer + 8, &first, 8);
        memcpy(answer + 16, &transfer, 8);
        break;
    }
    default: {
        /* two formats of four words each: a device of kind 2 compresses and expands deflate. */
        ULONG64 formats[12] = {0};
        if (device->Kind == 2) {
            formats[4] |= 1;
            formats[7] = 4096;
            formats[8] |= 6;
            formats[9] |= 1;
            formats[10] |= 7;
        }
        memcpy(answer + 8, formats, sizeof(formats));
        size = 96;
        break;
    }
    }
    out->Version = 1;
    out->Size = size;
    return status;
}

/* the address space identifier the driver binds to the caller, for the kernel through an internal request. */
static NTSTATUS enable_shared_memory(HANDLE file, BOOLEAN kernel, PULONG pasid)
{
    struct {
        ULONG Version, Reserved, Pasid;
    } answer = {0};
    IO_STATUS_BLOCK iosb = {0};
    *pasid &= 0xFFF00000;
    if (!kernel) {
        NTSTATUS status = ZwDeviceIoControlFile(file, nullptr, nullptr, nullptr, &iosb, IOCTL_ACCEL_ENABLE_SVM,
                                                nullptr, 0, &answer, sizeof(answer));
        if (NT_SUCCESS(status))
            *pasid = (answer.Pasid & 0xFFFFF) | (*pasid & 0xFFF00000);
        return status;
    }
    PFILE_OBJECT object = nullptr;
    NTSTATUS status = ObReferenceObjectByHandle(file, 0, IoFileObjectType, KernelMode, (PVOID *)&object, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    PDEVICE_OBJECT device = IoGetRelatedDeviceObject(object);
    KEVENT done;
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    PIRP irp = IoBuildDeviceIoControlRequest(IOCTL_ACCEL_ENABLE_KERNEL_SVM, device, nullptr, 0, &answer,
                                             sizeof(answer), TRUE, &done, &iosb);
    if (!irp) {
        status = STATUS_INSUFFICIENT_RESOURCES;
    } else {
        IoGetNextIrpStackLocation(irp)->FileObject = object;
        status = IofCallDriver(device, irp);
        if (status == STATUS_PENDING_) {
            KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
            status = iosb.Status;
        }
        if (NT_SUCCESS(status))
            *pasid = (answer.Pasid & 0xFFFFF) | (*pasid & 0xFFF00000) | 0x80000000;
    }
    ObfDereferenceObject(object);
    return status;
}

/*
 * a resource acquired for shared virtual memory lets another address space in: the device is opened once more
 * from the calling process and the driver binds that process to it.
 */
NTSTATUS NTAPI AccelShareAddressSpaceWithResource(PVOID resource, BOOLEAN kernel, PVOID *share)
{
    ACCEL_RESOURCE *r = resource;
    ACCEL_DEVICE *device = r->Device;
    if (!(device->Flags & (ACCEL_FLAG_KERNEL_SVM | ACCEL_FLAG_USER_SVM)) || !r->Portal)
        return STATUS_NOT_SUPPORTED;
    HANDLE file = nullptr;
    ULONG pasid = 0;
    NTSTATUS status = open_accelerator(device->Interface, &file);
    if (NT_SUCCESS(status))
        status = enable_shared_memory(file, kernel, &pasid);
    ACCEL_SHARE *s = nullptr;
    if (NT_SUCCESS(status)) {
        s = ExAllocatePool2(device->Flags & ACCEL_FLAG_PAGED_STATE ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED, sizeof(*s),
                            ACCEL_TAG);
        if (!s)
            status = STATUS_NO_MEMORY;
    }
    if (!NT_SUCCESS(status)) {
        if (file)
            ZwClose(file);
        return status;
    }
    s->Resource = r;
    s->File = file;
    s->Process = PsGetCurrentProcess();
    s->Pasid = pasid;
    lock(&device->ShareLock);
    InsertTailList(&device->Shares, &s->Link);
    unlock(&device->ShareLock);
    *share = s;
    return status;
}

NTSTATUS NTAPI AccelStopSharingAddressSpaceWithResource(PVOID share)
{
    ACCEL_SHARE *s = share;
    ACCEL_DEVICE *device = s->Resource->Device;
    lock(&device->ShareLock);
    RemoveEntryList(&s->Link);
    unlock(&device->ShareLock);
    ZwClose(s->File);
    ExFreePoolWithTag(s, ACCEL_TAG);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_SUCCESS;
}
