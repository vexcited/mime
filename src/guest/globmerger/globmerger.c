#include <mime/ddk.h>
#include "rtl.h"

#define STATUS_NO_SUCH_DEVICE_ ((NTSTATUS)0xC000000EL)
#define STATUS_INTEGER_OVERFLOW_ ((NTSTATUS)0xC0000095L)
#define STATUS_PENDING_ ((NTSTATUS)0x00000103L)
#define GLOB_TAG 0x4C464346 /* "FCFL" */
#define IOCTL_CIMFS_MOUNT_MERGED 0x220014
#define FILE_VOLUME_NAME_INFORMATION_CLASS 58
#define KEY_VALUE_PARTIAL 2
#define REG_DWORD_ 4

/* the fields of the loader block this module reads. */
#define LOADER_LOAD_OPTIONS 184
#define LOADER_EXTENSION 240
#define EXTENSION_CIM_VOLUME_ID 3816
#define EXTENSION_CIM_SOURCES 3832
#define EXTENSION_CIM_SOURCE_COUNT 3840
#define EXTENSION_COMPOSITE_LAYERS 3944
#define EXTENSION_COMPOSITE_LAYER_COUNT 3952

NTKERNELAPI NTSTATUS NTAPI ZwYieldExecution(void);
NTKERNELAPI NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTKERNELAPI NTSTATUS NTAPI ZwCreateKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, ULONG index,
                                       PUNICODE_STRING klass, ULONG options, PULONG disposition);
NTKERNELAPI NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                                           PULONG returned);
NTKERNELAPI NTSTATUS NTAPI ZwSetValueKey(HANDLE key, PUNICODE_STRING name, ULONG index, ULONG type, PVOID data,
                                         ULONG size);
NTKERNELAPI NTSTATUS NTAPI RtlDuplicateUnicodeString(ULONG flags, PCUNICODE_STRING source, PUNICODE_STRING copy);
NTKERNELAPI NTSTATUS NTAPI RtlStringFromGUID(const GUID *guid, PUNICODE_STRING string);

typedef struct PARTITION_INFO {
    UCHAR Bytes[144];
} PARTITION_INFO;

/* a layer of the composite file system: a path, or the place of a volume. 56 bytes as in the genuine vector. */
typedef struct COMPOSITE_LAYER {
    ULONG Kind;
    union {
        PVOID Path;
        struct {
            GUID DiskId;
            ULONG64 Offset;
            ULONG Signature;
            ULONG Number;
            UCHAR Style;
            ULONG64 Length;
        } Volume;
    };
} COMPOSITE_LAYER;

typedef struct COMPOSITE_LAYERS {
    ULONG Count;
    COMPOSITE_LAYER Layers[];
} COMPOSITE_LAYERS;

/* what the loader hands for a layer: type 0 a path, type 11 a volume. */
typedef struct LOADER_LAYER {
    ULONG Type;
    union {
        PVOID Path;
        struct {
            GUID DiskId;
            ULONG64 Offset;
            ULONG Signature;
            ULONG Number;
            UCHAR Style;
            ULONG64 Length;
        } Volume;
    };
} LOADER_LAYER;

static KEVENT g_event;
static PVOID volatile g_loader_block;
static volatile CHAR g_partition_lock, g_disk_id_lock;
/* the disk of the boot images. the mount by a filter compares it with a volume, an entry the kernel does not import. */
PARTITION_INFO GlobBootPartition;
GUID GlobBootGptDiskId;
static ULONG volatile g_mbr_signature;
static BOOLEAN volatile g_boot_volume_created;
static NTSTATUS volatile g_status;
static COMPOSITE_LAYERS *volatile g_layers;
static PUNICODE_STRING g_source_cims;
static ULONG g_source_cim_count;

static UNICODE_STRING g_config_path =
    RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\GlobMerger");
static UNICODE_STRING g_mount_flags_value = RTL_CONSTANT_STRING(L"MountFlags");
static UNICODE_STRING g_is_enabled_value = RTL_CONSTANT_STRING(L"IsEnabled");
static UNICODE_STRING g_share_path =
    RTL_CONSTANT_STRING(L"\\Device\\vmsmb\\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\\os");

static void byte_lock(volatile CHAR *lock)
{
    for (ULONG spins = 0; _InterlockedCompareExchange8((CHAR *)lock, 1, 0); spins++) {
        if (spins >= 0x20)
            ZwYieldExecution();
        else
            __builtin_ia32_pause();
    }
}

static void byte_unlock(volatile CHAR *lock)
{
    *lock = 0;
}

static NTSTATUS open_volume_file(PUNICODE_STRING path, PHANDLE handle)
{
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    InitializeObjectAttributes(&attributes, path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    /* FILE_READ_ATTRIBUTES, every share, FILE_SYNCHRONOUS_IO_NONALERT. */
    return ZwOpenFile(handle, 0x80, &attributes, &iosb, 7, 0x20);
}

/* AreSameVolume: two paths are on one volume when the device names of both are equal. a path that is not there is not. */
static NTSTATUS same_volume(PUNICODE_STRING a, PUNICODE_STRING b, BOOLEAN *same)
{
    *same = FALSE;
    HANDLE first = nullptr, second = nullptr;
    NTSTATUS status = open_volume_file(a, &first);
    if (status == STATUS_OBJECT_PATH_NOT_FOUND)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(status))
        return status;
    status = open_volume_file(b, &second);
    if (status == STATUS_OBJECT_PATH_NOT_FOUND) {
        ZwClose(first);
        return STATUS_SUCCESS;
    }
    if (NT_SUCCESS(status)) {
        struct {
            ULONG Length;
            UCHAR Name[0x204];
        } one = {0}, two = {0};
        IO_STATUS_BLOCK iosb;
        status = ZwQueryInformationFile(first, &iosb, &one, sizeof(one),
                                        (FILE_INFORMATION_CLASS)FILE_VOLUME_NAME_INFORMATION_CLASS);
        if (NT_SUCCESS(status))
            status = ZwQueryInformationFile(second, &iosb, &two, sizeof(two),
                                            (FILE_INFORMATION_CLASS)FILE_VOLUME_NAME_INFORMATION_CLASS);
        if (NT_SUCCESS(status)) {
            *same = one.Length == two.Length && one.Length <= sizeof(one.Name) && !memcmp(one.Name, two.Name, one.Length);
            status = STATUS_SUCCESS;
        }
        ZwClose(second);
    }
    ZwClose(first);
    return status;
}

/* OpenFile: the directory is opened for listing and let go, to see that it answers. */
static NTSTATUS probe_directory(PUNICODE_STRING path)
{
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE handle = nullptr;
    InitializeObjectAttributes(&attributes, path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    /* IO_NO_PARAMETER_CHECKING. */
    NTSTATUS status = IoCreateFile(&handle, 0x120089, &attributes, &iosb, nullptr, 0, 7, 1 /* FILE_OPEN */,
                                   8 /* FILE_NO_INTERMEDIATE_BUFFERING */, nullptr, 0, 0, nullptr, 0x100);
    if (handle)
        ZwClose(handle);
    return NT_SUCCESS(status) ? STATUS_SUCCESS : status;
}

/* CheckFilterLoad: a parent volume on the share of the virtual machine needs that share to answer. */
static NTSTATUS check_filter_load(PUNICODE_STRING volume, BOOLEAN *on_share)
{
    NTSTATUS status = same_volume(volume, &g_share_path, on_share);
    if (!NT_SUCCESS(status) || !*on_share)
        return status;
    return probe_directory(&g_share_path);
}

/* DetermineMountFlags: 8 for load options that start with cimfs{, 16 for the others. */
static ULONG determine_mount_flags(PCSTR options)
{
    static const CHAR prefix[] = "cimfs{";
    if (!options)
        return 16;
    for (ULONG i = 0; i < sizeof(prefix) - 1; i++) {
        CHAR c = options[i];
        if (!c)
            return 16;
        if (c >= 'A' && c <= 'Z')
            c += 32;
        if (c != prefix[i])
            return 16;
    }
    return 8;
}

/* a key that is not there or a value that is not a dword leaves zero. */
static NTSTATUS read_reg_dword(PUNICODE_STRING path, PUNICODE_STRING name, ULONG *value)
{
    *value = 0;
    OBJECT_ATTRIBUTES attributes;
    HANDLE key = nullptr;
    InitializeObjectAttributes(&attributes, path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    NTSTATUS status = ZwOpenKey(&key, 0x20019, &attributes);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(status))
        return status;
    struct {
        ULONG TitleIndex, Type, DataLength, Data, Spare;
    } info = {0};
    ULONG length = 0;
    status = ZwQueryValueKey(key, name, KEY_VALUE_PARTIAL, &info, 0x14, &length);
    ZwClose(key);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(status))
        return status;
    if (info.DataLength == 4 && info.Type == REG_DWORD_)
        *value = info.Data;
    return STATUS_SUCCESS;
}

static NTSTATUS set_is_enabled(void)
{
    OBJECT_ATTRIBUTES attributes;
    HANDLE key = nullptr;
    InitializeObjectAttributes(&attributes, &g_config_path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    NTSTATUS status = ZwCreateKey(&key, 0x20006, &attributes, 0, nullptr, 0, nullptr);
    if (NT_SUCCESS(status)) {
        ULONG one = 1;
        status = ZwSetValueKey(key, &g_is_enabled_value, 0, REG_DWORD_, &one, sizeof(one));
    }
    if (key)
        ZwClose(key);
    return NT_SUCCESS(status) ? STATUS_SUCCESS : status;
}

/* OpenVolume: \??\Volume{id}\ must answer once the image is mounted. */
static NTSTATUS open_mounted_volume(const GUID *id)
{
    UNICODE_STRING guid;
    NTSTATUS status = RtlStringFromGUID(id, &guid);
    if (!NT_SUCCESS(status))
        return status;
    WCHAR buffer[64];
    UNICODE_STRING path = {0, sizeof(buffer), buffer};
    status = RtlAppendUnicodeToString(&path, L"\\??\\Volume");
    if (NT_SUCCESS(status))
        status = RtlAppendUnicodeStringToString(&path, &guid);
    if (NT_SUCCESS(status))
        status = RtlAppendUnicodeToString(&path, L"\\");
    RtlFreeUnicodeString(&guid);
    return NT_SUCCESS(status) ? probe_directory(&path) : status;
}

/*
 * MountMergedCim of globmerger, the path without a filter: the request is the volume id, the mount flags, the
 * count of images, then each image as its length in bytes and its full path, the parent volume followed by the name
 * the loader gave. it goes to the control device of cimfs.
 */
static NTSTATUS mount_merged_cim(ULONG flags, const GUID *volume_id, PCUNICODE_STRING parent,
                                 PCUNICODE_STRING sources, ULONG count)
{
    if (parent->Length <= sizeof(WCHAR) || parent->Buffer[parent->Length / sizeof(WCHAR) - 1] == L'\\')
        return STATUS_INVALID_PARAMETER;
    ULONG registry_flags;
    NTSTATUS status = read_reg_dword(&g_config_path, &g_mount_flags_value, &registry_flags);
    if (!NT_SUCCESS(status))
        return status;
    SIZE_T size = 28;
    for (ULONG i = 0; i < count; i++)
        size += (SIZE_T)parent->Length + sources[i].Length + 4;
    if (size > 0xFFFFFFFF)
        return STATUS_INTEGER_OVERFLOW_;
    PUCHAR request = ExAllocatePool2(POOL_FLAG_PAGED, size, GLOB_TAG);
    if (!request)
        return STATUS_NO_MEMORY;
    memcpy(request, volume_id, sizeof(GUID));
    ULONG word = flags | registry_flags;
    memcpy(request + 16, &word, 4);
    memcpy(request + 20, &count, 4);
    PUCHAR at = request + 24;
    for (ULONG i = 0; i < count; i++) {
        USHORT length = (USHORT)(parent->Length + sources[i].Length);
        memcpy(at, &length, sizeof(length));
        memcpy(at + 4, parent->Buffer, parent->Length);
        memcpy(at + 4 + parent->Length, sources[i].Buffer, sources[i].Length);
        at += 4 + parent->Length + sources[i].Length;
    }

    UNICODE_STRING control = RTL_CONSTANT_STRING(L"\\Device\\cimfs\\control");
    PFILE_OBJECT file = nullptr;
    PDEVICE_OBJECT device = nullptr;
    status = IoGetDeviceObjectPointer(&control, 0x2000000 /* MAXIMUM_ALLOWED */, &file, &device);
    if (NT_SUCCESS(status)) {
        KEVENT done;
        IO_STATUS_BLOCK iosb = {0};
        KeInitializeEvent(&done, SynchronizationEvent, FALSE);
        PIRP irp = IoBuildDeviceIoControlRequest(IOCTL_CIMFS_MOUNT_MERGED, device, request, (ULONG)size, nullptr, 0,
                                                 FALSE, &done, &iosb);
        if (!irp) {
            status = STATUS_NO_MEMORY;
        } else {
            status = IofCallDriver(device, irp);
            if (status == STATUS_PENDING_) {
                status = KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
                if (NT_SUCCESS(status))
                    status = iosb.Status;
            }
        }
        if (NT_SUCCESS(status))
            status = open_mounted_volume(volume_id);
        if (NT_SUCCESS(status))
            status = set_is_enabled();
        ObfDereferenceObject(file);
    }
    ExFreePoolWithTag(request, GLOB_TAG);
    return NT_SUCCESS(status) ? STATUS_SUCCESS : status;
}

/* the names of the mounted images are kept for the merge of the hives. */
static NTSTATUS store_source_cims(PCUNICODE_STRING sources, ULONG count)
{
    PUNICODE_STRING copies = nullptr;
    if (count) {
        copies = ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)count * sizeof(UNICODE_STRING), GLOB_TAG);
        if (!copies)
            return STATUS_NO_MEMORY;
    }
    for (ULONG i = 0; i < count; i++) {
        NTSTATUS status = RtlDuplicateUnicodeString(0, &sources[i], &copies[i]);
        if (!NT_SUCCESS(status)) {
            while (i--)
                RtlFreeUnicodeString(&copies[i]);
            ExFreePoolWithTag(copies, GLOB_TAG);
            return status;
        }
    }
    PUNICODE_STRING old = g_source_cims;
    ULONG old_count = g_source_cim_count;
    g_source_cims = copies;
    g_source_cim_count = count;
    for (ULONG i = 0; i < old_count; i++)
        RtlFreeUnicodeString(&old[i]);
    if (old)
        ExFreePoolWithTag(old, GLOB_TAG);
    return STATUS_SUCCESS;
}

/*
 * the kernel calls this with the loader block and the volume the images are on, once that volume is there. a parent
 * volume on the share whose mount by the filter did not happen gives the status of that attempt, or
 * STATUS_NO_SUCH_DEVICE when none was made. windows always has a loader block here, a call without one is refused.
 */
NTSTATUS NTAPI CimfsMountBootVolume(PVOID loader_block, PUNICODE_STRING volume)
{
    if (g_boot_volume_created)
        return STATUS_SUCCESS;
    BOOLEAN on_share = FALSE;
    UNICODE_STRING parent = *volume;
    NTSTATUS status = check_filter_load(&parent, &on_share);
    if (!NT_SUCCESS(status))
        return status;
    if (on_share && !g_boot_volume_created)
        return g_status < 0 ? g_status : STATUS_NO_SUCH_DEVICE_;
    PUCHAR block = loader_block;
    if (!block || !*(PUCHAR *)(block + LOADER_EXTENSION))
        return STATUS_INVALID_PARAMETER;
    PUCHAR extension = *(PUCHAR *)(block + LOADER_EXTENSION);
    PCUNICODE_STRING sources = *(PCUNICODE_STRING *)(extension + EXTENSION_CIM_SOURCES);
    ULONG count = *(ULONG *)(extension + EXTENSION_CIM_SOURCE_COUNT);
    ULONG flags = determine_mount_flags(*(PCSTR *)(block + LOADER_LOAD_OPTIONS));
    status = mount_merged_cim(flags, (const GUID *)(extension + EXTENSION_CIM_VOLUME_ID), volume, sources, count);
    if (!NT_SUCCESS(status))
        return status;
    g_loader_block = nullptr;
    status = store_source_cims(sources, count);
    if (!NT_SUCCESS(status))
        return status;
    g_boot_volume_created = TRUE;
    return STATUS_SUCCESS;
}

/*
 * the disk the boot images are on: its partition, the id of a gpt disk, the signature of an mbr one. the kernel
 * passes nulls once the volume is mounted. waiters for the loader block are let go.
 */
NTSTATUS NTAPI CimfsSetBootInformation(PVOID loader_block, const PARTITION_INFO *partition, const GUID *gpt_disk_id,
                                       ULONG mbr_signature)
{
    g_loader_block = loader_block;
    PARTITION_INFO copy = {0};
    if (partition)
        copy = *partition;
    byte_lock(&g_partition_lock);
    GlobBootPartition = copy;
    byte_unlock(&g_partition_lock);
    GUID id = {0};
    if (gpt_disk_id)
        id = *gpt_disk_id;
    byte_lock(&g_disk_id_lock);
    GlobBootGptDiskId = id;
    byte_unlock(&g_disk_id_lock);
    g_mbr_signature = mbr_signature;
    KeSetEvent(&g_event, 0, FALSE);
    return STATUS_SUCCESS;
}

/*
 * the layers the loader found for the composite file system are copied, and their waiters let go. windows always
 * has a loader block here, a call without one is refused.
 */
NTSTATUS NTAPI CompositefsSetBootInformation(PVOID loader_block)
{
    PUCHAR extension = loader_block ? *(PUCHAR *)((PUCHAR)loader_block + LOADER_EXTENSION) : nullptr;
    if (!extension) {
        g_status = STATUS_INVALID_PARAMETER;
        return STATUS_INVALID_PARAMETER;
    }
    ULONG count = *(ULONG *)(extension + EXTENSION_COMPOSITE_LAYER_COUNT);
    const LOADER_LAYER *const *from = *(const LOADER_LAYER *const **)(extension + EXTENSION_COMPOSITE_LAYERS);
    COMPOSITE_LAYERS *layers =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*layers) + (SIZE_T)count * sizeof(COMPOSITE_LAYER), GLOB_TAG);
    if (!layers) {
        g_status = STATUS_NO_MEMORY;
        return STATUS_NO_MEMORY;
    }
    layers->Count = count;
    for (ULONG i = 0; i < count; i++) {
        const LOADER_LAYER *in = from[i];
        COMPOSITE_LAYER *out = &layers->Layers[i];
        if (in->Type == 0) {
            out->Kind = 2;
            out->Path = in->Path;
        } else if (in->Type == 11) {
            out->Kind = 1;
            out->Volume.DiskId = in->Volume.DiskId;
            out->Volume.Offset = in->Volume.Offset;
            out->Volume.Signature = in->Volume.Signature;
            out->Volume.Number = in->Volume.Number;
            out->Volume.Style = in->Volume.Style;
            out->Volume.Length = in->Volume.Length;
        } else {
            ExFreePoolWithTag(layers, GLOB_TAG);
            g_status = STATUS_INVALID_PARAMETER;
            return STATUS_INVALID_PARAMETER;
        }
    }
    COMPOSITE_LAYERS *old = _InterlockedExchangePointer((PVOID volatile *)&g_layers, layers);
    if (old)
        ExFreePoolWithTag(old, GLOB_TAG);
    KeSetEvent(&g_event, 0, FALSE);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI CimfsMountBootVolume2(
  PVOID loader_block,
  PUNICODE_STRING volume,
  PVOID reserved
)
{
  (void)reserved;
  return CimfsMountBootVolume(loader_block, volume);
}

NTSTATUS NTAPI CompositefsGetBootLayers(
  PVOID *layers_out,
  PULONG count_out
)
{
  if (!layers_out || !count_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *layers_out = nullptr;
  *count_out = 0;

  COMPOSITE_LAYERS *cur = g_layers;
  if (!cur) {
    return g_status < 0 ? g_status : STATUS_NOT_FOUND;
  }

  SIZE_T bytes = (SIZE_T)cur->Count * sizeof(COMPOSITE_LAYER);
  COMPOSITE_LAYER *copy = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, bytes ? bytes : 1, GLOB_TAG
  );
  if (!copy) {
    return STATUS_NO_MEMORY;
  }
  if (bytes) {
    memcpy(copy, cur->Layers, bytes);
  }
  *layers_out = copy;
  *count_out = cur->Count;
  return STATUS_SUCCESS;
}

void NTAPI CompositefsFreeBootLayers(PVOID layers)
{
  if (layers) {
    ExFreePoolWithTag(layers, GLOB_TAG);
  }
}

NTSTATUS NTAPI CompositefsMountBootLayers(
  PVOID volume_context,
  PVOID mount_params
)
{
  (void)volume_context;
  (void)mount_params;
  if (!g_layers) {
    return g_status < 0 ? g_status : STATUS_NOT_FOUND;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    KeInitializeEvent(&g_event, NotificationEvent, FALSE);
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
