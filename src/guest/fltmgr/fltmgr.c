#include <mime/ddk.h>
#include "rtl.h"

/*
 * the filter manager drivers import from fltmgr.sys. this first part registers filters and answers routine lookups.
 */

#define FLT_TAG 'tlFM'
#define STATUS_FLT_INVALID_NAME_REQUEST ((NTSTATUS)0xC01C0005L)
#define STATUS_FLT_VOLUME_NOT_FOUND ((NTSTATUS)0xC01C0014L)
#define STATUS_FLT_NO_DEVICE_OBJECT ((NTSTATUS)0xC01C0019L)
#define STATUS_PORT_DISCONNECTED_ ((NTSTATUS)0xC0000037L)

#define FLT_MAGIC_FILTER 0x544C4646u
#define FLT_MAGIC_VOLUME 0x544C4656u
#define FLT_MAGIC_INSTANCE 0x544C4649u
#define FLT_MAGIC_PORT 0x544C4650u
#define FLT_MAGIC_CTX 0x544C4643u

extern IMAGE_DOS_HEADER __ImageBase;
PEPROCESS NTAPI IoThreadToProcess(PETHREAD thread);
NTKERNELAPI NTSTATUS NTAPI IoGetDiskDeviceObject(PDEVICE_OBJECT fs_device,
                                                 PDEVICE_OBJECT *disk);
NTKERNELAPI void NTAPI FsRtlRegisterFltMgrCalls(PVOID calls);
extern NTKERNELAPI POBJECT_TYPE IoDriverObjectType;
NTKERNELAPI NTSTATUS NTAPI ZwOpenSymbolicLinkObject(
    PHANDLE link_handle, ACCESS_MASK desired_access,
    POBJECT_ATTRIBUTES object_attributes);
NTKERNELAPI NTSTATUS NTAPI ZwQuerySymbolicLinkObject(
    HANDLE link_handle, PUNICODE_STRING link_target, PULONG returned_length);
NTKERNELAPI NTSTATUS NTAPI ZwSetInformationFile(HANDLE file,
                                                PIO_STATUS_BLOCK iosb,
                                                PVOID info, ULONG length,
                                                FILE_INFORMATION_CLASS klass);
NTKERNELAPI NTSTATUS NTAPI ZwFlushBuffersFile(HANDLE file,
                                              PIO_STATUS_BLOCK iosb);
NTKERNELAPI NTSTATUS NTAPI ZwQueryVolumeInformationFile(
    HANDLE file, PIO_STATUS_BLOCK iosb, PVOID fs_info, ULONG length,
    FS_INFORMATION_CLASS klass);

static PVOID flt_mdl_va(PMDL mdl)
{
  if (!mdl)
    return nullptr;
  if (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
    return mdl->MappedSystemVa;
  return MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, nullptr, FALSE,
                                      16);
}

#define FLT_MAX_OPS 64
#define FLT_MAX_ACTIVE_CALLS 64
#define IRP_MJ_OPERATION_END 0x80u
#define IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION 0xFEu
#define IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION 0xFFu
#define FLTFL_CALLBACK_DATA_IRP_OPERATION 0x00000001u
#define FLTFL_CALLBACK_DATA_FS_FILTER_OPERATION 0x00000004u

#define FLT_PREOP_SUCCESS_WITH_CALLBACK 0u
#define FLT_PREOP_SUCCESS_NO_CALLBACK 1u
#define FLT_PREOP_COMPLETE 4u
#define FLT_PREOP_SYNCHRONIZE 5u

typedef struct _FLT_FILTER FLT_FILTER, *PFLT_FILTER;
typedef struct _FLT_VOLUME FLT_VOLUME, *PFLT_VOLUME;
typedef struct _FLT_INSTANCE FLT_INSTANCE, *PFLT_INSTANCE;
typedef struct _FLT_CALLBACK_DATA FLT_CALLBACK_DATA, *PFLT_CALLBACK_DATA;

typedef struct _FLT_RELATED_OBJECTS {
  USHORT Size;
  USHORT TransactionContext;
  PFLT_FILTER Filter;
  PFLT_VOLUME Volume;
  PFLT_INSTANCE Instance;
  PFILE_OBJECT FileObject;
  PVOID Transaction;
} FLT_RELATED_OBJECTS, *PFLT_RELATED_OBJECTS;
MIME_STATIC_ASSERT(sizeof(FLT_RELATED_OBJECTS) == 0x30, "FLT_RELATED_OBJECTS");

typedef ULONG(NTAPI *PFLT_PRE_OPERATION_CALLBACK)(
    PFLT_CALLBACK_DATA data, const FLT_RELATED_OBJECTS *related,
    PVOID *completion_context);
typedef ULONG(NTAPI *PFLT_POST_OPERATION_CALLBACK)(
    PFLT_CALLBACK_DATA data, const FLT_RELATED_OBJECTS *related,
    PVOID completion_context, ULONG flags);
typedef NTSTATUS(NTAPI *PFLT_INSTANCE_SETUP_CALLBACK)(
    const FLT_RELATED_OBJECTS *related, ULONG flags, ULONG volume_device_type,
    ULONG volume_fs_type);

typedef struct _FLT_OPERATION_REGISTRATION {
  UCHAR MajorFunction;
  ULONG Flags;
  PFLT_PRE_OPERATION_CALLBACK PreOperation;
  PFLT_POST_OPERATION_CALLBACK PostOperation;
  PVOID Reserved1;
} FLT_OPERATION_REGISTRATION;
MIME_STATIC_ASSERT(sizeof(FLT_OPERATION_REGISTRATION) == 0x20,
                   "FLT_OPERATION_REGISTRATION");

typedef struct FLT_OBJ_HDR {
  ULONG Magic;
  volatile LONG Refs;
} FLT_OBJ_HDR;

typedef struct _FLT_FILTER {
  FLT_OBJ_HDR Hdr;
  LIST_ENTRY Links;
  LIST_ENTRY Instances;
  PDRIVER_OBJECT Driver;
  const void *Registration;
  PFLT_INSTANCE_SETUP_CALLBACK InstanceSetupCallback;
  FLT_OPERATION_REGISTRATION Operations[FLT_MAX_OPS];
  ULONG OperationCount;
  BOOLEAN Filtering;
} FLT_FILTER, *PFLT_FILTER;

typedef struct _FLT_VOLUME {
  FLT_OBJ_HDR Hdr;
  LIST_ENTRY Links;
  LIST_ENTRY Instances;
  PDEVICE_OBJECT DeviceObject;
  PDEVICE_OBJECT DiskDeviceObject;
  UNICODE_STRING Name;
  PWCHAR NameBuf;
} FLT_VOLUME, *PFLT_VOLUME;

typedef struct _FLT_INSTANCE {
  FLT_OBJ_HDR Hdr;
  LIST_ENTRY FilterLinks;
  LIST_ENTRY VolumeLinks;
  PFLT_FILTER Filter;
  PFLT_VOLUME Volume;
  BOOLEAN Detached;
} FLT_INSTANCE, *PFLT_INSTANCE;

typedef struct _FLT_PORT {
  FLT_OBJ_HDR Hdr;
  PFLT_FILTER Filter;
  PVOID Cookie;
  PVOID ConnectNotify;
  PVOID DisconnectNotify;
  PVOID MessageNotify;
  LONG MaxConnections;
  BOOLEAN Closed;
} FLT_PORT, *PFLT_PORT;

typedef struct FLT_CTX_HDR {
  ULONG Magic;
  USHORT Type;
  USHORT Flags;
  volatile LONG Refs;
  PFLT_FILTER Filter;
  SIZE_T Size;
} FLT_CTX_HDR;

static LIST_ENTRY g_filters = {&g_filters, &g_filters};
static LIST_ENTRY g_volumes = {&g_volumes, &g_volumes};
static FAST_MUTEX g_lock;
static BOOLEAN g_lock_ready;
static volatile LONG g_active_filters;
static BOOLEAN g_calls_registered;

static void register_fltmgr_calls(void);
static PFLT_VOLUME flt_find_or_create_volume(PDEVICE_OBJECT dev);
static PFLT_INSTANCE flt_find_or_attach_instance(PFLT_FILTER filter,
                                                 PFLT_VOLUME volume);
static void flt_discover_volumes(void);

static void ensure_flt_lock(void)
{
  if (!g_lock_ready) {
    ExInitializeFastMutex(&g_lock);
    g_lock_ready = TRUE;
  }
}

NTSTATUS NTAPI FltObjectReference(PVOID flt_object)
{
  FLT_OBJ_HDR *hdr = flt_object;
  if (!hdr)
    return STATUS_INVALID_PARAMETER;
  if (hdr->Magic != FLT_MAGIC_FILTER && hdr->Magic != FLT_MAGIC_VOLUME &&
      hdr->Magic != FLT_MAGIC_INSTANCE && hdr->Magic != FLT_MAGIC_PORT)
    return STATUS_INVALID_PARAMETER;
  __atomic_add_fetch(&hdr->Refs, 1, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

void NTAPI FltObjectDereference(PVOID flt_object)
{
  FLT_OBJ_HDR *hdr = flt_object;
  if (!hdr)
    return;
  if (hdr->Magic != FLT_MAGIC_FILTER && hdr->Magic != FLT_MAGIC_VOLUME &&
      hdr->Magic != FLT_MAGIC_INSTANCE && hdr->Magic != FLT_MAGIC_PORT)
    return;
  if (__atomic_sub_fetch(&hdr->Refs, 1, __ATOMIC_ACQ_REL) != 0)
    return;
  if (hdr->Magic == FLT_MAGIC_VOLUME) {
    PFLT_VOLUME vol = flt_object;
    if (vol->NameBuf)
      ExFreePool(vol->NameBuf);
  }
  hdr->Magic = 0;
  ExFreePool(flt_object);
}

/* the routines are this image's exports. */
static PVOID own_export(PCSTR name)
{
    PUCHAR base = (PUCHAR)&__ImageBase;
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)(base + __ImageBase.e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress)
        return nullptr;
    PIMAGE_EXPORT_DIRECTORY exports = (PIMAGE_EXPORT_DIRECTORY)(base + dir.VirtualAddress);
    PULONG names = (PULONG)(base + exports->AddressOfNames), functions = (PULONG)(base + exports->AddressOfFunctions);
    PUSHORT ordinals = (PUSHORT)(base + exports->AddressOfNameOrdinals);
    for (ULONG i = 0; i < exports->NumberOfNames; i++)
        if (!strcmp((const char *)base + names[i], name))
            return base + functions[ordinals[i]];
    return nullptr;
}

PVOID NTAPI FltGetRoutineAddress(PCSTR name)
{
    return name ? own_export(name) : nullptr;
}

NTSTATUS NTAPI FltRegisterFilter(PDRIVER_OBJECT driver, const void *registration, PFLT_FILTER *filter)
{
    if (!filter)
        return STATUS_INVALID_PARAMETER;
    ensure_flt_lock();
    register_fltmgr_calls();
    PFLT_FILTER f = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*f), FLT_TAG);
    if (!f)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(f, 0, sizeof(*f));
    f->Hdr.Magic = FLT_MAGIC_FILTER;
    f->Hdr.Refs = 1;
    InitializeListHead(&f->Instances);
    f->Driver = driver;
    f->Registration = registration;
    if (registration) {
        const UCHAR *reg = registration;
        USHORT reg_size = *(const USHORT *)reg;
        if (reg_size >= 0x28u)
            f->InstanceSetupCallback = *(PFLT_INSTANCE_SETUP_CALLBACK const *)(reg + 0x20);
        if (reg_size >= 0x18u) {
            const FLT_OPERATION_REGISTRATION *ops =
                *(const FLT_OPERATION_REGISTRATION *const *)(reg + 0x10);
            if (ops) {
                for (ULONG i = 0; i < FLT_MAX_OPS; i++) {
                    if (ops[i].MajorFunction == IRP_MJ_OPERATION_END)
                        break;
                    f->Operations[f->OperationCount++] = ops[i];
                }
            }
        }
    }
    ExAcquireFastMutex(&g_lock);
    InsertTailList(&g_filters, &f->Links);
    ExReleaseFastMutex(&g_lock);
    *filter = f;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltStartFiltering(PFLT_FILTER filter)
{
    if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER)
        return STATUS_INVALID_PARAMETER;
    ensure_flt_lock();
    register_fltmgr_calls();
    if (!filter->Filtering) {
        filter->Filtering = TRUE;
        __atomic_add_fetch(&g_active_filters, 1, __ATOMIC_RELEASE);
    }
    flt_discover_volumes();
    PFLT_VOLUME vols[32];
    ULONG count = 0;
    ExAcquireFastMutex(&g_lock);
    for (PLIST_ENTRY e = g_volumes.Flink;
         e != &g_volumes && count < RTL_NUMBER_OF(vols); e = e->Flink) {
      PFLT_VOLUME v = CONTAINING_RECORD(e, FLT_VOLUME, Links);
      FltObjectReference(v);
      vols[count++] = v;
    }
    ExReleaseFastMutex(&g_lock);
    for (ULONG i = 0; i < count; i++) {
      PFLT_INSTANCE inst = flt_find_or_attach_instance(filter, vols[i]);
      if (inst)
        FltObjectDereference(inst);
      FltObjectDereference(vols[i]);
    }
    return STATUS_SUCCESS;
}

void NTAPI FltUnregisterFilter(PFLT_FILTER filter)
{
    if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER)
        return;
    ensure_flt_lock();
    ExAcquireFastMutex(&g_lock);
    if (filter->Filtering) {
        filter->Filtering = FALSE;
        __atomic_sub_fetch(&g_active_filters, 1, __ATOMIC_ACQ_REL);
    }
    RemoveEntryList(&filter->Links);
    while (!IsListEmpty(&filter->Instances)) {
        PLIST_ENTRY e = RemoveHeadList(&filter->Instances);
        PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
        RemoveEntryList(&inst->VolumeLinks);
        inst->Detached = TRUE;
        FltObjectDereference(inst);
    }
    ExReleaseFastMutex(&g_lock);
    FltObjectDereference(filter);
}

/* windows' layouts of what callbacks get, which drivers read at fixed offsets. */
typedef struct _FLT_IO_PARAMETER_BLOCK {
    ULONG IrpFlags;
    UCHAR MajorFunction;
    UCHAR MinorFunction;
    UCHAR OperationFlags;
    UCHAR Reserved;
    PFILE_OBJECT TargetFileObject;
    PVOID TargetInstance;
    UCHAR Parameters[0x30];
} FLT_IO_PARAMETER_BLOCK;

typedef struct _FLT_CALLBACK_DATA {
    ULONG Flags;
    PETHREAD Thread;
    FLT_IO_PARAMETER_BLOCK *Iopb;
    IO_STATUS_BLOCK IoStatus;
    PVOID TagData;
    PVOID FilterContext[4];
    KPROCESSOR_MODE RequestorMode;
} FLT_CALLBACK_DATA;
MIME_STATIC_ASSERT(offsetof(FLT_CALLBACK_DATA, Iopb) == 0x10, "FLT_CALLBACK_DATA");
MIME_STATIC_ASSERT(offsetof(FLT_CALLBACK_DATA, RequestorMode) == 0x50, "FLT_CALLBACK_DATA");
MIME_STATIC_ASSERT(offsetof(FLT_IO_PARAMETER_BLOCK, TargetFileObject) == 0x8, "FLT_IO_PARAMETER_BLOCK");

typedef struct _FLT_FILE_NAME_INFORMATION {
    USHORT Size;
    USHORT NamesParsed;
    ULONG Format;
    UNICODE_STRING Name;
    UNICODE_STRING Volume;
    UNICODE_STRING Share;
    UNICODE_STRING Extension;
    UNICODE_STRING Stream;
    UNICODE_STRING FinalComponent;
    UNICODE_STRING ParentDir;
} FLT_FILE_NAME_INFORMATION, *PFLT_FILE_NAME_INFORMATION;

#define FLT_FILE_NAME_NORMALIZED 0x01
#define FLT_FILE_NAME_OPENED 0x02

typedef struct FLT_NAME_RECORD {
    volatile LONG Refs;
    ULONG Pad;
    FLT_FILE_NAME_INFORMATION Info;
} FLT_NAME_RECORD;

/* the file's name as the object manager has it, \Device\<volume>\<path>, with the volume and parts parsed. */
NTSTATUS NTAPI FltGetFileNameInformationUnsafe(PFILE_OBJECT file, PVOID instance, ULONG options,
                                               PFLT_FILE_NAME_INFORMATION *out)
{
    if (!file || !out)
        return STATUS_INVALID_PARAMETER;
    ULONG needed = 0;
    ObQueryNameString(file, nullptr, 0, &needed);
    if (needed <= sizeof(OBJECT_NAME_INFORMATION))
        return STATUS_FLT_INVALID_NAME_REQUEST;
    FLT_NAME_RECORD *rec = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*rec) + needed, FLT_TAG);
    if (!rec)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(rec, 0, sizeof(*rec));
    rec->Refs = 1;
    POBJECT_NAME_INFORMATION name = (POBJECT_NAME_INFORMATION)(rec + 1);
    NTSTATUS status = ObQueryNameString(file, name, needed, &needed);
    if (!NT_SUCCESS(status)) {
        ExFreePool(rec);
        return status;
    }
    rec->Info.Size = sizeof(rec->Info);
    rec->Info.Format = options & 0xFF ? options & 0xFF : FLT_FILE_NAME_OPENED;
    rec->Info.Name = name->Name;
    *out = &rec->Info;
    return STATUS_SUCCESS;
}

static FLT_NAME_RECORD *flt_alloc_name_record(const WCHAR *buf, USHORT bytes,
                                              ULONG options)
{
  FLT_NAME_RECORD *rec = ExAllocatePool2(
      POOL_FLAG_PAGED, sizeof(*rec) + bytes + sizeof(WCHAR), FLT_TAG);
  if (!rec)
    return nullptr;
  memset(rec, 0, sizeof(*rec));
  rec->Refs = 1;
  PWCHAR dst = (PWCHAR)(rec + 1);
  if (bytes)
    memcpy(dst, buf, bytes);
  dst[bytes / sizeof(WCHAR)] = 0;
  rec->Info.Size = sizeof(rec->Info);
  rec->Info.Format = options & 0xFF ? options & 0xFF : FLT_FILE_NAME_NORMALIZED;
  rec->Info.Name.Buffer = dst;
  rec->Info.Name.Length = bytes;
  rec->Info.Name.MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
  return rec;
}

NTSTATUS NTAPI FltGetDestinationFileNameInformation(
    PFLT_INSTANCE instance, PFILE_OBJECT file, HANDLE root_dir,
    PWSTR file_name, ULONG file_name_len, ULONG options,
    PFLT_FILE_NAME_INFORMATION *out)
{
  if (!file || !file_name || !file_name_len || !out)
    return STATUS_INVALID_PARAMETER;
  *out = nullptr;
  ULONG chars = file_name_len / sizeof(WCHAR);
  if (!chars)
    return STATUS_OBJECT_NAME_INVALID;

  /* \??\X:\... resolves the drive symlink to \Device\HarddiskVolume... */
  if (chars >= 6 && file_name[0] == L'\\' && file_name[1] == L'?' &&
      file_name[2] == L'?' && file_name[3] == L'\\' && file_name[5] == L':') {
    WCHAR link_buf[8] = {L'\\', L'?', L'?', L'\\', file_name[4], L':', 0, 0};
    UNICODE_STRING link_name = {12, 14, link_buf};
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &link_name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               nullptr, nullptr);
    HANDLE h = nullptr;
    if (NT_SUCCESS(ZwOpenSymbolicLinkObject(&h, 0x1u, &oa))) {
      WCHAR target_buf[256];
      UNICODE_STRING target = {0, sizeof(target_buf), target_buf};
      NTSTATUS st = ZwQuerySymbolicLinkObject(h, &target, nullptr);
      ZwClose(h);
      if (NT_SUCCESS(st) && target.Length) {
        ULONG rest_chars = chars - 6;
        ULONG total_bytes = target.Length + rest_chars * sizeof(WCHAR);
        if (total_bytes <= 0xFFFEu) {
          FLT_NAME_RECORD *rec =
              flt_alloc_name_record(nullptr, (USHORT)total_bytes, options);
          if (!rec)
            return STATUS_INSUFFICIENT_RESOURCES;
          memcpy(rec->Info.Name.Buffer, target.Buffer, target.Length);
          if (rest_chars)
            memcpy(rec->Info.Name.Buffer + target.Length / sizeof(WCHAR),
                   file_name + 6, rest_chars * sizeof(WCHAR));
          rec->Info.Name.Buffer[total_bytes / sizeof(WCHAR)] = 0;
          *out = &rec->Info;
          return STATUS_SUCCESS;
        }
      }
    }
  }

  /* already an NT device path. */
  if (chars >= 8 && file_name[0] == L'\\' &&
      (file_name[1] == L'D' || file_name[1] == L'd') &&
      (file_name[2] == L'e' || file_name[2] == L'E')) {
    if (file_name_len > 0xFFFEu)
      return STATUS_NAME_TOO_LONG;
    FLT_NAME_RECORD *rec =
        flt_alloc_name_record(file_name, (USHORT)file_name_len, options);
    if (!rec)
      return STATUS_INSUFFICIENT_RESOURCES;
    *out = &rec->Info;
    return STATUS_SUCCESS;
  }

  POBJECT_NAME_INFORMATION base_info = nullptr;
  UNICODE_STRING prefix = {};
  if (root_dir) {
    PFILE_OBJECT dir_obj = nullptr;
    NTSTATUS st = ObReferenceObjectByHandle(
        root_dir, 0, IoFileObjectType, KernelMode, (PVOID *)&dir_obj, nullptr);
    if (!NT_SUCCESS(st))
      return st;
    ULONG needed = 0;
    ObQueryNameString(dir_obj, nullptr, 0, &needed);
    if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
      base_info = ExAllocatePool2(POOL_FLAG_PAGED, needed, FLT_TAG);
      if (base_info &&
          NT_SUCCESS(ObQueryNameString(dir_obj, base_info, needed, &needed)))
        prefix = base_info->Name;
    }
    ObDereferenceObject(dir_obj);
  }
  else if (file_name[0] == L'\\') {
    if (instance && instance->Hdr.Magic == FLT_MAGIC_INSTANCE &&
        instance->Volume && instance->Volume->Name.Length) {
      prefix = instance->Volume->Name;
    }
    else if (file->DeviceObject) {
      ULONG needed = 0;
      ObQueryNameString(file->DeviceObject, nullptr, 0, &needed);
      if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
        base_info = ExAllocatePool2(POOL_FLAG_PAGED, needed, FLT_TAG);
        if (base_info && NT_SUCCESS(ObQueryNameString(
                             file->DeviceObject, base_info, needed, &needed)))
          prefix = base_info->Name;
      }
    }
  }
  else {
    ULONG needed = 0;
    ObQueryNameString(file, nullptr, 0, &needed);
    if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
      base_info = ExAllocatePool2(POOL_FLAG_PAGED, needed, FLT_TAG);
      if (base_info &&
          NT_SUCCESS(ObQueryNameString(file, base_info, needed, &needed))) {
        prefix = base_info->Name;
        USHORT pchars = prefix.Length / sizeof(WCHAR);
        while (pchars > 0 && prefix.Buffer[pchars - 1] != L'\\')
          pchars--;
        prefix.Length = (USHORT)(pchars * sizeof(WCHAR));
      }
    }
  }

  BOOLEAN need_slash = prefix.Length > 0 &&
                       prefix.Buffer[prefix.Length / sizeof(WCHAR) - 1] != L'\\' &&
                       file_name[0] != L'\\';
  if (prefix.Length > 0 &&
      prefix.Buffer[prefix.Length / sizeof(WCHAR) - 1] == L'\\' &&
      file_name[0] == L'\\') {
    file_name++;
    chars--;
  }
  ULONG total = prefix.Length + (need_slash ? sizeof(WCHAR) : 0) +
                chars * sizeof(WCHAR);
  if (!total || total > 0xFFFEu) {
    if (base_info)
      ExFreePool(base_info);
    return STATUS_FLT_INVALID_NAME_REQUEST;
  }
  FLT_NAME_RECORD *rec = flt_alloc_name_record(nullptr, (USHORT)total, options);
  if (!rec) {
    if (base_info)
      ExFreePool(base_info);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  PUCHAR dst = (PUCHAR)rec->Info.Name.Buffer;
  if (prefix.Length) {
    memcpy(dst, prefix.Buffer, prefix.Length);
    dst += prefix.Length;
  }
  if (need_slash) {
    *(PWCHAR)dst = L'\\';
    dst += sizeof(WCHAR);
  }
  if (chars)
    memcpy(dst, file_name, chars * sizeof(WCHAR));
  rec->Info.Name.Buffer[total / sizeof(WCHAR)] = 0;
  if (base_info)
    ExFreePool(base_info);
  *out = &rec->Info;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetFileNameInformation(FLT_CALLBACK_DATA *data, ULONG options, PFLT_FILE_NAME_INFORMATION *out)
{
    if (!data || !data->Iopb)
        return STATUS_INVALID_PARAMETER;
    return FltGetFileNameInformationUnsafe(data->Iopb->TargetFileObject, data->Iopb->TargetInstance, options, out);
}

void NTAPI FltReferenceFileNameInformation(PFLT_FILE_NAME_INFORMATION info)
{
    if (!info)
        return;
    FLT_NAME_RECORD *rec = CONTAINING_RECORD(info, FLT_NAME_RECORD, Info);
    __atomic_add_fetch(&rec->Refs, 1, __ATOMIC_RELAXED);
}

void NTAPI FltReleaseFileNameInformation(PFLT_FILE_NAME_INFORMATION info)
{
    if (!info)
        return;
    FLT_NAME_RECORD *rec = CONTAINING_RECORD(info, FLT_NAME_RECORD, Info);
    if (__atomic_sub_fetch(&rec->Refs, 1, __ATOMIC_ACQ_REL) == 0)
        ExFreePool(rec);
}

/* the volume share and the parts of the name: the final component, its extension and the parent directory. */
NTSTATUS NTAPI FltParseFileNameInformation(PFLT_FILE_NAME_INFORMATION info)
{
    UNICODE_STRING *name = &info->Name;
    USHORT n = name->Length / sizeof(WCHAR), slashes = 0, volume_end = n, last = 0;
    for (USHORT i = 0; i < n; i++) {
        if (name->Buffer[i] != L'\\')
            continue;
        if (++slashes == 3)
            volume_end = i;
        last = i;
    }
    info->Volume = (UNICODE_STRING){(USHORT)(volume_end * sizeof(WCHAR)), (USHORT)(volume_end * sizeof(WCHAR)), name->Buffer};
    USHORT final = last + 1 < n ? last + 1 : n;
    info->FinalComponent = (UNICODE_STRING){(USHORT)((n - final) * sizeof(WCHAR)), (USHORT)((n - final) * sizeof(WCHAR)),
                                            name->Buffer + final};
    USHORT parent = volume_end < last ? volume_end : last;
    info->ParentDir = (UNICODE_STRING){(USHORT)((final - parent) * sizeof(WCHAR)),
                                       (USHORT)((final - parent) * sizeof(WCHAR)), name->Buffer + parent};
    for (USHORT i = n; i > final; i--) {
        if (name->Buffer[i - 1] == L'.') {
            info->Extension = (UNICODE_STRING){(USHORT)((n - i) * sizeof(WCHAR)), (USHORT)((n - i) * sizeof(WCHAR)),
                                               name->Buffer + i};
            break;
        }
    }
    info->NamesParsed = 0x0F;
    return STATUS_SUCCESS;
}

PEPROCESS NTAPI FltGetRequestorProcess(FLT_CALLBACK_DATA *data)
{
    return data && data->Thread ? IoThreadToProcess(data->Thread) : PsGetCurrentProcess();
}

ULONG NTAPI FltGetRequestorProcessId(FLT_CALLBACK_DATA *data)
{
    return (ULONG)(ULONG_PTR)PsGetProcessId(FltGetRequestorProcess(data));
}

/* filters read and query below themselves; with no filters below, that is the file itself. */
static NTSTATUS file_handle(PFILE_OBJECT file, HANDLE *handle)
{
    return ObOpenObjectByPointer(file, OBJ_KERNEL_HANDLE, nullptr, 0, IoFileObjectType, KernelMode, handle);
}

NTSTATUS NTAPI FltCreateFile(PVOID filter, PVOID instance, PHANDLE file_handle, ACCESS_MASK desired_access,
                             POBJECT_ATTRIBUTES object_attributes, PIO_STATUS_BLOCK io_status_block,
                             PLARGE_INTEGER allocation_size, ULONG file_attributes, ULONG share_access,
                             ULONG create_disposition, ULONG create_options, PVOID ea_buffer, ULONG ea_length,
                             ULONG flags)
{
    if (!file_handle || !object_attributes || !io_status_block)
        return STATUS_INVALID_PARAMETER;
    OBJECT_ATTRIBUTES oa = *object_attributes;
    oa.Attributes |= OBJ_KERNEL_HANDLE;
    return ZwCreateFile(file_handle, desired_access, &oa, io_status_block, allocation_size, file_attributes,
                        share_access, create_disposition, create_options, ea_buffer, ea_length);
}

NTSTATUS NTAPI FltCreateFileEx(PVOID filter, PVOID instance,
                               PHANDLE file_handle, PFILE_OBJECT *file_object,
                               ACCESS_MASK desired_access,
                               POBJECT_ATTRIBUTES object_attributes,
                               PIO_STATUS_BLOCK io_status_block,
                               PLARGE_INTEGER allocation_size,
                               ULONG file_attributes, ULONG share_access,
                               ULONG create_disposition, ULONG create_options,
                               PVOID ea_buffer, ULONG ea_length, ULONG flags)
{
  if (file_object)
    *file_object = nullptr;
  NTSTATUS status = FltCreateFile(
      filter, instance, file_handle, desired_access, object_attributes,
      io_status_block, allocation_size, file_attributes, share_access,
      create_disposition, create_options, ea_buffer, ea_length, flags);
  if (!NT_SUCCESS(status) || !file_object)
    return status;
  status = ObReferenceObjectByHandle(*file_handle, desired_access,
                                     IoFileObjectType, KernelMode,
                                     (PVOID *)file_object, nullptr);
  if (!NT_SUCCESS(status)) {
    ZwClose(*file_handle);
    *file_handle = nullptr;
  }
  return status;
}

NTSTATUS NTAPI FltCreateFileEx2(PVOID filter, PVOID instance,
                                PHANDLE file_handle, PFILE_OBJECT *file_object,
                                ACCESS_MASK desired_access,
                                POBJECT_ATTRIBUTES object_attributes,
                                PIO_STATUS_BLOCK io_status_block,
                                PLARGE_INTEGER allocation_size,
                                ULONG file_attributes, ULONG share_access,
                                ULONG create_disposition, ULONG create_options,
                                PVOID ea_buffer, ULONG ea_length, ULONG flags,
                                PVOID driver_context)
{
  (void)driver_context;
  return FltCreateFileEx(filter, instance, file_handle, file_object,
                         desired_access, object_attributes, io_status_block,
                         allocation_size, file_attributes, share_access,
                         create_disposition, create_options, ea_buffer,
                         ea_length, flags);
}

NTSTATUS NTAPI FltClose(HANDLE file_handle)
{
    return ZwClose(file_handle);
}

typedef struct _FILTER_FULL_INFORMATION {
  ULONG NextEntryOffset;
  ULONG FrameID;
  ULONG NumberOfInstances;
  USHORT FilterNameLength;
  WCHAR FilterNameBuffer[1];
} FILTER_FULL_INFORMATION;

typedef struct _FILTER_AGGREGATE_BASIC_INFORMATION {
  ULONG NextEntryOffset;
  ULONG Flags;
  ULONG FrameID;
  ULONG NumberOfInstances;
  USHORT FilterNameLength;
  USHORT FilterNameBufferOffset;
  USHORT FilterAltitudeLength;
  USHORT FilterAltitudeBufferOffset;
} FILTER_AGGREGATE_BASIC_INFORMATION;

typedef struct _FILTER_AGGREGATE_STANDARD_INFORMATION {
  ULONG NextEntryOffset;
  ULONG Flags;
  ULONG MiniFlags;
  ULONG FrameID;
  ULONG NumberOfInstances;
  USHORT FilterNameLength;
  USHORT FilterNameBufferOffset;
  USHORT FilterAltitudeLength;
  USHORT FilterAltitudeBufferOffset;
} FILTER_AGGREGATE_STANDARD_INFORMATION;

NTSTATUS NTAPI FltEnumerateFilters(PFLT_FILTER *filter_list,
                                   ULONG filter_list_size,
                                   PULONG number_filters_returned)
{
  if (!number_filters_returned)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  ULONG total = 0;
  ULONG copied = 0;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_filters.Flink; e != &g_filters; e = e->Flink) {
    PFLT_FILTER f = CONTAINING_RECORD(e, FLT_FILTER, Links);
    if (filter_list && copied < filter_list_size) {
      FltObjectReference(f);
      filter_list[copied++] = f;
    }
    total++;
  }
  ExReleaseFastMutex(&g_lock);
  *number_filters_returned = total;
  return total > filter_list_size ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

NTSTATUS NTAPI FltEnumerateInstances(PFLT_VOLUME volume, PFLT_FILTER filter,
                                     PFLT_INSTANCE *instance_list,
                                     ULONG instance_list_size,
                                     PULONG number_instances_returned)
{
  if (!number_instances_returned || (!volume && !filter))
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  ULONG total = 0;
  ULONG copied = 0;
  ExAcquireFastMutex(&g_lock);
  if (filter && filter->Hdr.Magic == FLT_MAGIC_FILTER) {
    for (PLIST_ENTRY e = filter->Instances.Flink; e != &filter->Instances;
         e = e->Flink) {
      PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
      if (volume && inst->Volume != volume)
        continue;
      if (instance_list && copied < instance_list_size) {
        FltObjectReference(inst);
        instance_list[copied++] = inst;
      }
      total++;
    }
  }
  else if (volume && volume->Hdr.Magic == FLT_MAGIC_VOLUME) {
    for (PLIST_ENTRY e = volume->Instances.Flink; e != &volume->Instances;
         e = e->Flink) {
      PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, VolumeLinks);
      if (instance_list && copied < instance_list_size) {
        FltObjectReference(inst);
        instance_list[copied++] = inst;
      }
      total++;
    }
  }
  ExReleaseFastMutex(&g_lock);
  *number_instances_returned = total;
  return total > instance_list_size ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

NTSTATUS NTAPI FltEnumerateVolumes(PFLT_FILTER filter, PFLT_VOLUME *volume_list,
                                   ULONG volume_list_size,
                                   PULONG number_volumes_returned)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER ||
      !number_volumes_returned)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  flt_discover_volumes();
  ULONG total = 0;
  ULONG copied = 0;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_volumes.Flink; e != &g_volumes; e = e->Flink) {
    PFLT_VOLUME v = CONTAINING_RECORD(e, FLT_VOLUME, Links);
    if (volume_list && copied < volume_list_size) {
      FltObjectReference(v);
      volume_list[copied++] = v;
    }
    total++;
  }
  ExReleaseFastMutex(&g_lock);
  *number_volumes_returned = total;
  return total > volume_list_size ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

static void flt_filter_leaf_name(PFLT_FILTER filter, const WCHAR **out_buf,
                                 USHORT *out_bytes)
{
  static const WCHAR fallback[] = L"Filter";
  *out_buf = fallback;
  *out_bytes = (USHORT)(sizeof(fallback) - sizeof(WCHAR));
  if (!filter->Driver || !filter->Driver->DriverName.Buffer ||
      !filter->Driver->DriverName.Length)
    return;
  const WCHAR *buf = filter->Driver->DriverName.Buffer;
  USHORT chars = filter->Driver->DriverName.Length / sizeof(WCHAR);
  USHORT start = 0;
  for (USHORT i = 0; i < chars; i++) {
    if (buf[i] == L'\\')
      start = (USHORT)(i + 1u);
  }
  if (start < chars) {
    *out_buf = buf + start;
    *out_bytes = (USHORT)((chars - start) * sizeof(WCHAR));
  }
}

NTSTATUS NTAPI FltGetFilterInformation(PFLT_FILTER filter, ULONG info_class,
                                       PVOID buffer, ULONG buffer_size,
                                       PULONG bytes_returned)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !bytes_returned)
    return STATUS_INVALID_PARAMETER;
  const WCHAR *name = nullptr;
  USHORT name_bytes = 0;
  flt_filter_leaf_name(filter, &name, &name_bytes);
  ULONG inst_count = 0;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = filter->Instances.Flink; e != &filter->Instances;
       e = e->Flink)
    inst_count++;
  ExReleaseFastMutex(&g_lock);
  if (info_class == 0u) {
    ULONG hdr = (ULONG)offsetof(FILTER_FULL_INFORMATION, FilterNameBuffer);
    ULONG need = hdr + name_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    FILTER_FULL_INFORMATION *out = buffer;
    memset(out, 0, need);
    out->NumberOfInstances = inst_count;
    out->FilterNameLength = name_bytes;
    memcpy(out->FilterNameBuffer, name, name_bytes);
    return STATUS_SUCCESS;
  }
  if (info_class == 1u) {
    ULONG hdr = sizeof(FILTER_AGGREGATE_BASIC_INFORMATION);
    ULONG need = hdr + name_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    FILTER_AGGREGATE_BASIC_INFORMATION *out = buffer;
    memset(out, 0, need);
    out->Flags = 1u;
    out->NumberOfInstances = inst_count;
    out->FilterNameLength = name_bytes;
    out->FilterNameBufferOffset = (USHORT)hdr;
    memcpy((PUCHAR)out + hdr, name, name_bytes);
    return STATUS_SUCCESS;
  }
  if (info_class == 2u) {
    ULONG hdr = sizeof(FILTER_AGGREGATE_STANDARD_INFORMATION);
    ULONG need = hdr + name_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    FILTER_AGGREGATE_STANDARD_INFORMATION *out = buffer;
    memset(out, 0, need);
    out->Flags = 1u;
    out->NumberOfInstances = inst_count;
    out->FilterNameLength = name_bytes;
    out->FilterNameBufferOffset = (USHORT)hdr;
    memcpy((PUCHAR)out + hdr, name, name_bytes);
    return STATUS_SUCCESS;
  }
  return STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI FltCreateCommunicationPort(PFLT_FILTER filter,
                                          PFLT_PORT *server_port,
                                          POBJECT_ATTRIBUTES oa, PVOID cookie,
                                          PVOID connect_cb,
                                          PVOID disconnect_cb,
                                          PVOID message_cb,
                                          LONG max_connections)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !server_port || !oa ||
      max_connections <= 0)
    return STATUS_INVALID_PARAMETER;
  PFLT_PORT port =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*port), FLT_TAG);
  if (!port)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(port, 0, sizeof(*port));
  port->Hdr.Magic = FLT_MAGIC_PORT;
  port->Hdr.Refs = 1;
  port->Filter = filter;
  port->Cookie = cookie;
  port->ConnectNotify = connect_cb;
  port->DisconnectNotify = disconnect_cb;
  port->MessageNotify = message_cb;
  port->MaxConnections = max_connections;
  *server_port = port;
  return STATUS_SUCCESS;
}

void NTAPI FltCloseCommunicationPort(PFLT_PORT server_port)
{
  if (!server_port || server_port->Hdr.Magic != FLT_MAGIC_PORT)
    return;
  server_port->Closed = TRUE;
  FltObjectDereference(server_port);
}

void NTAPI FltCloseClientPort(PFLT_FILTER filter, PFLT_PORT *client_port)
{
  (void)filter;
  if (!client_port || !*client_port)
    return;
  PFLT_PORT port = *client_port;
  *client_port = nullptr;
  FltObjectDereference(port);
}

NTSTATUS NTAPI FltSendMessage(PFLT_FILTER filter, PFLT_PORT *client_port,
                              PVOID sender_buf, ULONG sender_len,
                              PVOID reply_buf, PULONG reply_len,
                              PLARGE_INTEGER timeout)
{
  (void)sender_buf;
  (void)sender_len;
  (void)reply_buf;
  (void)reply_len;
  (void)timeout;
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !client_port)
    return STATUS_INVALID_PARAMETER;
  if (!*client_port || (*client_port)->Hdr.Magic != FLT_MAGIC_PORT ||
      (*client_port)->Closed)
    return STATUS_PORT_DISCONNECTED_;
  return STATUS_PORT_DISCONNECTED_;
}

NTSTATUS NTAPI FltAllocateContext(PFLT_FILTER filter, USHORT context_type,
                                  SIZE_T context_size, POOL_TYPE pool_type,
                                  PVOID *returned_context)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !returned_context ||
      !context_size)
    return STATUS_INVALID_PARAMETER;
  if (context_type != 1u && context_type != 2u && context_type != 4u &&
      context_type != 8u && context_type != 16u && context_type != 32u &&
      context_type != 64u)
    return STATUS_INVALID_PARAMETER;
  ULONG64 flags = (pool_type & 1) ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED;
  FLT_CTX_HDR *hdr =
      ExAllocatePool2(flags, sizeof(*hdr) + context_size, FLT_TAG);
  if (!hdr)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(hdr, 0, sizeof(*hdr) + context_size);
  hdr->Magic = FLT_MAGIC_CTX;
  hdr->Type = context_type;
  hdr->Refs = 1;
  hdr->Filter = filter;
  hdr->Size = context_size;
  *returned_context = hdr + 1;
  return STATUS_SUCCESS;
}

void NTAPI FltReferenceContext(PVOID context)
{
  if (!context)
    return;
  FLT_CTX_HDR *hdr = (FLT_CTX_HDR *)context - 1;
  if (hdr->Magic != FLT_MAGIC_CTX)
    return;
  __atomic_add_fetch(&hdr->Refs, 1, __ATOMIC_RELAXED);
}

void NTAPI FltReleaseContext(PVOID context)
{
  if (!context)
    return;
  FLT_CTX_HDR *hdr = (FLT_CTX_HDR *)context - 1;
  if (hdr->Magic != FLT_MAGIC_CTX)
    return;
  if (__atomic_sub_fetch(&hdr->Refs, 1, __ATOMIC_ACQ_REL) == 0) {
    hdr->Magic = 0;
    ExFreePool(hdr);
  }
}

void NTAPI FltDeleteContext(PVOID context)
{
  if (!context)
    return;
  FLT_CTX_HDR *hdr = (FLT_CTX_HDR *)context - 1;
  if (hdr->Magic == FLT_MAGIC_CTX)
    hdr->Flags |= 1u;
}

static PFLT_VOLUME flt_find_or_create_volume(PDEVICE_OBJECT dev)
{
  if (!dev)
    return nullptr;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_volumes.Flink; e != &g_volumes; e = e->Flink) {
    PFLT_VOLUME v = CONTAINING_RECORD(e, FLT_VOLUME, Links);
    if (v->DeviceObject == dev) {
      FltObjectReference(v);
      ExReleaseFastMutex(&g_lock);
      return v;
    }
  }
  ExReleaseFastMutex(&g_lock);
  PFLT_VOLUME vol =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*vol), FLT_TAG);
  if (!vol)
    return nullptr;
  memset(vol, 0, sizeof(*vol));
  vol->Hdr.Magic = FLT_MAGIC_VOLUME;
  vol->Hdr.Refs = 2;
  InitializeListHead(&vol->Instances);
  vol->DeviceObject = dev;
  PDEVICE_OBJECT disk = nullptr;
  if (NT_SUCCESS(IoGetDiskDeviceObject(dev, &disk)))
    vol->DiskDeviceObject = disk;
  ULONG needed = 0;
  ObQueryNameString(dev, nullptr, 0, &needed);
  if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
    POBJECT_NAME_INFORMATION info =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, needed, FLT_TAG);
    if (info) {
      if (NT_SUCCESS(ObQueryNameString(dev, info, needed, &needed)) &&
          info->Name.Length && info->Name.Buffer) {
        vol->NameBuf = ExAllocatePool2(
            POOL_FLAG_NON_PAGED, info->Name.Length + sizeof(WCHAR), FLT_TAG);
        if (vol->NameBuf) {
          memcpy(vol->NameBuf, info->Name.Buffer, info->Name.Length);
          vol->NameBuf[info->Name.Length / sizeof(WCHAR)] = 0;
          vol->Name.Buffer = vol->NameBuf;
          vol->Name.Length = info->Name.Length;
          vol->Name.MaximumLength =
              (USHORT)(info->Name.Length + sizeof(WCHAR));
        }
      }
      ExFreePool(info);
    }
  }
  if (!vol->NameBuf) {
    static const WCHAR def_name[] = L"\\Device\\HarddiskVolume1";
    vol->NameBuf =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(def_name), FLT_TAG);
    if (vol->NameBuf) {
      memcpy(vol->NameBuf, def_name, sizeof(def_name));
      vol->Name.Buffer = vol->NameBuf;
      vol->Name.Length = (USHORT)(sizeof(def_name) - sizeof(WCHAR));
      vol->Name.MaximumLength = (USHORT)sizeof(def_name);
    }
  }
  ExAcquireFastMutex(&g_lock);
  InsertTailList(&g_volumes, &vol->Links);
  ExReleaseFastMutex(&g_lock);
  return vol;
}

static void flt_discover_volumes(void)
{
  UNICODE_STRING ntfs_name;
  RtlInitUnicodeString(&ntfs_name, L"\\FileSystem\\Ntfs");
  PDRIVER_OBJECT drv = nullptr;
  if (!NT_SUCCESS(ObReferenceObjectByName(&ntfs_name, OBJ_CASE_INSENSITIVE,
                                          nullptr, 0, IoDriverObjectType,
                                          KernelMode, nullptr, (PVOID *)&drv)) ||
      !drv)
    return;
  for (PDEVICE_OBJECT dev = drv->DeviceObject; dev; dev = dev->NextDevice) {
    if (dev->DeviceType != FILE_DEVICE_DISK_FILE_SYSTEM &&
        dev->DeviceType != 0x00000002u)
      continue;
    ULONG needed = 0;
    ObQueryNameString(dev, nullptr, 0, &needed);
    BOOLEAN is_control = FALSE;
    if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
      POBJECT_NAME_INFORMATION info =
          ExAllocatePool2(POOL_FLAG_NON_PAGED, needed, FLT_TAG);
      if (info) {
        if (NT_SUCCESS(ObQueryNameString(dev, info, needed, &needed)) &&
            info->Name.Length == 10 &&
            !memcmp(info->Name.Buffer, L"\\Ntfs", 10))
          is_control = TRUE;
        ExFreePool(info);
      }
    }
    if (is_control)
      continue;
    PFLT_VOLUME vol = flt_find_or_create_volume(dev);
    if (vol)
      FltObjectDereference(vol);
  }
  ObDereferenceObject(drv);
}

NTSTATUS NTAPI FltGetVolumeFromFileObject(PFLT_FILTER filter,
                                          PFILE_OBJECT file_object,
                                          PFLT_VOLUME *ret_volume)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !file_object ||
      !ret_volume)
    return STATUS_INVALID_PARAMETER;
  *ret_volume = nullptr;
  PDEVICE_OBJECT dev = file_object->Vpb && file_object->Vpb->DeviceObject
                           ? file_object->Vpb->DeviceObject
                           : file_object->DeviceObject;
  if (!dev)
    return STATUS_FLT_VOLUME_NOT_FOUND;
  PFLT_VOLUME vol = flt_find_or_create_volume(dev);
  if (!vol)
    return STATUS_INSUFFICIENT_RESOURCES;
  *ret_volume = vol;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetVolumeName(PFLT_VOLUME volume, PUNICODE_STRING volume_name,
                                PULONG buffer_size_needed)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME)
    return STATUS_INVALID_PARAMETER;
  ULONG need = volume->Name.Length;
  if (buffer_size_needed)
    *buffer_size_needed = need;
  if (!volume_name)
    return buffer_size_needed ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
  if (!volume_name->Buffer || volume_name->MaximumLength < need)
    return STATUS_BUFFER_TOO_SMALL;
  memcpy(volume_name->Buffer, volume->Name.Buffer, need);
  volume_name->Length = (USHORT)need;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetDiskDeviceObject(PFLT_VOLUME volume,
                                      PDEVICE_OBJECT *disk_device_object)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME || !disk_device_object)
    return STATUS_INVALID_PARAMETER;
  *disk_device_object = nullptr;
  if (volume->DiskDeviceObject) {
    ObReferenceObject(volume->DiskDeviceObject);
    *disk_device_object = volume->DiskDeviceObject;
    return STATUS_SUCCESS;
  }
  if (!volume->DeviceObject)
    return STATUS_FLT_NO_DEVICE_OBJECT;
  NTSTATUS status = IoGetDiskDeviceObject(volume->DeviceObject,
                                          disk_device_object);
  return NT_SUCCESS(status) ? STATUS_SUCCESS : STATUS_FLT_NO_DEVICE_OBJECT;
}

NTSTATUS NTAPI FltQueryInformationFile(PVOID instance, PFILE_OBJECT file, PVOID info, ULONG length,
                                       FILE_INFORMATION_CLASS klass, PULONG returned)
{
    HANDLE handle;
    NTSTATUS status = file_handle(file, &handle);
    if (!NT_SUCCESS(status))
        return status;
    IO_STATUS_BLOCK iosb = {};
    status = ZwQueryInformationFile(handle, &iosb, info, length, klass);
    ZwClose(handle);
    if (returned)
        *returned = (ULONG)iosb.Information;
    return status;
}

NTSTATUS NTAPI FltReadFile(PVOID instance, PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, PVOID buffer,
                           ULONG flags, PULONG read, PVOID callback, PVOID context)
{
    (void)instance;
    (void)flags;
    (void)context;
    if (callback)
        return STATUS_NOT_SUPPORTED;
    HANDLE handle;
    NTSTATUS status = file_handle(file, &handle);
    if (!NT_SUCCESS(status))
        return status;
    IO_STATUS_BLOCK iosb = {};
    status = ZwReadFile(handle, nullptr, nullptr, nullptr, &iosb, buffer, length, offset, nullptr);
    ZwClose(handle);
    if (read)
        *read = (ULONG)iosb.Information;
    return status;
}

NTSTATUS NTAPI FltReadFileEx(PVOID instance, PFILE_OBJECT file,
                             PLARGE_INTEGER offset, ULONG length, PVOID buffer,
                             ULONG flags, PULONG read, PVOID callback,
                             PVOID context, PULONG key, PMDL mdl)
{
  (void)key;
  if (!buffer && mdl)
    buffer = flt_mdl_va(mdl);
  return FltReadFile(instance, file, offset, length, buffer, flags, read,
                     callback, context);
}

NTSTATUS NTAPI FltWriteFile(PVOID instance, PFILE_OBJECT file,
                            PLARGE_INTEGER offset, ULONG length, PVOID buffer,
                            ULONG flags, PULONG written, PVOID callback,
                            PVOID context)
{
  (void)instance;
  (void)flags;
  (void)context;
  if (callback)
    return STATUS_NOT_SUPPORTED;
  HANDLE handle;
  NTSTATUS status = file_handle(file, &handle);
  if (!NT_SUCCESS(status))
    return status;
  IO_STATUS_BLOCK iosb = {};
  status = ZwWriteFile(handle, nullptr, nullptr, nullptr, &iosb, buffer, length,
                       offset, nullptr);
  ZwClose(handle);
  if (written)
    *written = (ULONG)iosb.Information;
  return status;
}

NTSTATUS NTAPI FltWriteFileEx(PVOID instance, PFILE_OBJECT file,
                              PLARGE_INTEGER offset, ULONG length, PVOID buffer,
                              ULONG flags, PULONG written, PVOID callback,
                              PVOID context, PULONG key, PMDL mdl)
{
  (void)key;
  if (!buffer && mdl)
    buffer = flt_mdl_va(mdl);
  return FltWriteFile(instance, file, offset, length, buffer, flags, written,
                      callback, context);
}

NTSTATUS NTAPI FltSetInformationFile(PVOID instance, PFILE_OBJECT file,
                                     PVOID info, ULONG length,
                                     FILE_INFORMATION_CLASS klass)
{
  (void)instance;
  HANDLE handle;
  NTSTATUS status = file_handle(file, &handle);
  if (!NT_SUCCESS(status))
    return status;
  IO_STATUS_BLOCK iosb = {};
  status = ZwSetInformationFile(handle, &iosb, info, length, klass);
  ZwClose(handle);
  return status;
}

NTSTATUS NTAPI FltFlushBuffers(PVOID instance, PFILE_OBJECT file)
{
  (void)instance;
  HANDLE handle;
  NTSTATUS status = file_handle(file, &handle);
  if (!NT_SUCCESS(status))
    return status;
  IO_STATUS_BLOCK iosb = {};
  status = ZwFlushBuffersFile(handle, &iosb);
  ZwClose(handle);
  return status;
}

NTSTATUS NTAPI FltQueryVolumeInformationFile(PVOID instance, PFILE_OBJECT file,
                                             PVOID fs_info, ULONG length,
                                             FS_INFORMATION_CLASS klass,
                                             PULONG returned)
{
  (void)instance;
  HANDLE handle;
  NTSTATUS status = file_handle(file, &handle);
  if (!NT_SUCCESS(status))
    return status;
  IO_STATUS_BLOCK iosb = {};
  status = ZwQueryVolumeInformationFile(handle, &iosb, fs_info, length, klass);
  ZwClose(handle);
  if (returned)
    *returned = (ULONG)iosb.Information;
  return status;
}

PVOID NTAPI FltAllocatePoolAlignedWithTag(PFLT_INSTANCE instance,
                                          POOL_TYPE pool_type,
                                          SIZE_T number_of_bytes, ULONG tag)
{
  (void)instance;
  if (!number_of_bytes)
    return nullptr;
  SIZE_T alloc = number_of_bytes < PAGE_SIZE ? PAGE_SIZE : number_of_bytes;
  ULONG64 flags = (pool_type & 1) ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED;
  return ExAllocatePool2(flags, alloc, tag);
}

void NTAPI FltFreePoolAlignedWithTag(PFLT_INSTANCE instance, PVOID buffer,
                                     ULONG tag)
{
  (void)instance;
  (void)tag;
  if (buffer)
    ExFreePool(buffer);
}

NTSTATUS NTAPI FltGetVolumeFromInstance(PFLT_INSTANCE instance,
                                        PFLT_VOLUME *ret_volume)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !ret_volume)
    return STATUS_INVALID_PARAMETER;
  FltObjectReference(instance->Volume);
  *ret_volume = instance->Volume;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetVolumeFromDeviceObject(PFLT_FILTER filter,
                                            PDEVICE_OBJECT device,
                                            PFLT_VOLUME *ret_volume)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !device ||
      !ret_volume)
    return STATUS_INVALID_PARAMETER;
  PFLT_VOLUME vol = flt_find_or_create_volume(device);
  if (!vol)
    return STATUS_INSUFFICIENT_RESOURCES;
  *ret_volume = vol;
  return STATUS_SUCCESS;
}

typedef struct _FLT_VOLUME_PROPERTIES {
  ULONG DeviceType;
  ULONG DeviceCharacteristics;
  ULONG DeviceObjectFlags;
  ULONG AlignmentRequirement;
  USHORT SectorSize;
  USHORT Flags;
  UNICODE_STRING FileSystemDriverName;
  UNICODE_STRING FileSystemDeviceName;
  UNICODE_STRING RealDeviceName;
} FLT_VOLUME_PROPERTIES, *PFLT_VOLUME_PROPERTIES;
MIME_STATIC_ASSERT(sizeof(FLT_VOLUME_PROPERTIES) == 0x48,
                   "FLT_VOLUME_PROPERTIES");

NTSTATUS NTAPI FltGetVolumeProperties(PFLT_VOLUME volume,
                                      PFLT_VOLUME_PROPERTIES props,
                                      ULONG length, PULONG returned)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME || !returned)
    return STATUS_INVALID_PARAMETER;
  static const WCHAR fs_drv[] = L"\\FileSystem\\NTFS";
  static const WCHAR fs_dev[] = L"\\Ntfs";
  USHORT drv_bytes = (USHORT)(sizeof(fs_drv) - sizeof(WCHAR));
  USHORT dev_bytes = (USHORT)(sizeof(fs_dev) - sizeof(WCHAR));
  USHORT real_bytes = volume->Name.Length;
  ULONG needed = (ULONG)sizeof(*props) + drv_bytes + dev_bytes + real_bytes;
  *returned = needed;
  if (!props || length < sizeof(*props))
    return STATUS_BUFFER_TOO_SMALL;
  memset(props, 0, sizeof(*props));
  props->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
  props->SectorSize = 512;
  if (length < needed)
    return STATUS_BUFFER_OVERFLOW;
  PUCHAR cur = (PUCHAR)(props + 1);
  memcpy(cur, fs_drv, drv_bytes);
  props->FileSystemDriverName = (UNICODE_STRING){drv_bytes, drv_bytes, (PWSTR)cur};
  cur += drv_bytes;
  memcpy(cur, fs_dev, dev_bytes);
  props->FileSystemDeviceName = (UNICODE_STRING){dev_bytes, dev_bytes, (PWSTR)cur};
  cur += dev_bytes;
  if (real_bytes && volume->Name.Buffer) {
    memcpy(cur, volume->Name.Buffer, real_bytes);
    props->RealDeviceName = (UNICODE_STRING){real_bytes, real_bytes, (PWSTR)cur};
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltIsDirectory(PFILE_OBJECT file, PFLT_INSTANCE instance,
                              PBOOLEAN is_dir)
{
  if (!file || !is_dir)
    return STATUS_INVALID_PARAMETER;
  FILE_STANDARD_INFORMATION info = {};
  ULONG ret = 0;
  NTSTATUS st = FltQueryInformationFile(instance, file, &info, sizeof(info),
                                        FileStandardInformation, &ret);
  if (!NT_SUCCESS(st))
    return st;
  *is_dir = info.Directory;
  return STATUS_SUCCESS;
}

#define FLTFL_CALLBACK_DATA_DIRTY 0x80000000u

void NTAPI FltSetCallbackDataDirty(PFLT_CALLBACK_DATA data)
{
  if (data)
    data->Flags |= FLTFL_CALLBACK_DATA_DIRTY;
}

void NTAPI FltClearCallbackDataDirty(PFLT_CALLBACK_DATA data)
{
  if (data)
    data->Flags &= ~FLTFL_CALLBACK_DATA_DIRTY;
}

BOOLEAN NTAPI FltIsCallbackDataDirty(PFLT_CALLBACK_DATA data)
{
  return data && (data->Flags & FLTFL_CALLBACK_DATA_DIRTY) != 0;
}

BOOLEAN NTAPI FltIsOperationSynchronous(PFLT_CALLBACK_DATA data)
{
  (void)data;
  return TRUE;
}

#define FO_FILE_OPEN_CANCELLED_ 0x00004000u

static void flt_send_sync_major(PDEVICE_OBJECT dev, PFILE_OBJECT file,
                                UCHAR major)
{
  if (!dev || !file)
    return;
  PIRP irp = IoAllocateIrp(dev->StackSize, FALSE);
  if (!irp)
    return;
  KEVENT ev;
  KeInitializeEvent(&ev, NotificationEvent, FALSE);
  IO_STATUS_BLOCK iosb = {};
  irp->UserEvent = &ev;
  irp->UserIosb = &iosb;
  irp->RequestorMode = KernelMode;
  irp->Tail.Overlay.Thread = PsGetCurrentThread();
  irp->Tail.Overlay.OriginalFileObject = file;
  irp->Flags = IRP_SYNCHRONOUS_API;
  PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
  memset(stack, 0, sizeof(*stack));
  stack->MajorFunction = major;
  stack->FileObject = file;
  NTSTATUS st = IofCallDriver(dev, irp);
  if (st == STATUS_PENDING)
    KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, nullptr);
  IoFreeIrp(irp);
}

void NTAPI FltCancelFileOpen(PFLT_INSTANCE instance, PFILE_OBJECT file)
{
  if (!file)
    return;
  file->Flags |= FO_FILE_OPEN_CANCELLED_;
  PDEVICE_OBJECT dev =
      instance && instance->Hdr.Magic == FLT_MAGIC_INSTANCE &&
              instance->Volume && instance->Volume->DeviceObject
          ? instance->Volume->DeviceObject
          : file->DeviceObject;
  flt_send_sync_major(dev, file, IRP_MJ_CLEANUP);
  flt_send_sync_major(dev, file, IRP_MJ_CLOSE);
}

BOOLEAN NTAPI FltSupportsFileContexts(PFILE_OBJECT file)
{
  return file != nullptr;
}

BOOLEAN NTAPI FltSupportsStreamContexts(PFILE_OBJECT file)
{
  return file != nullptr;
}

BOOLEAN NTAPI FltSupportsStreamHandleContexts(PFILE_OBJECT file)
{
  return file != nullptr;
}

typedef struct FLT_CTX_BIND {
  LIST_ENTRY Links;
  USHORT Type;
  PVOID Key;
  PFLT_FILTER Filter;
  PVOID Context;
} FLT_CTX_BIND;

static LIST_ENTRY g_ctx_binds = {&g_ctx_binds, &g_ctx_binds};

static NTSTATUS flt_get_ctx_common(USHORT type, PVOID key, PFLT_FILTER filter,
                                   PVOID *out)
{
  if (!key || !filter || !out)
    return STATUS_INVALID_PARAMETER;
  *out = nullptr;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_ctx_binds.Flink; e != &g_ctx_binds; e = e->Flink) {
    FLT_CTX_BIND *b = CONTAINING_RECORD(e, FLT_CTX_BIND, Links);
    if (b->Type == type && b->Key == key && b->Filter == filter) {
      FltReferenceContext(b->Context);
      *out = b->Context;
      ExReleaseFastMutex(&g_lock);
      return STATUS_SUCCESS;
    }
  }
  ExReleaseFastMutex(&g_lock);
  return STATUS_NOT_FOUND;
}

static NTSTATUS flt_set_ctx_common(USHORT type, PVOID key, PFLT_FILTER filter,
                                   ULONG op, PVOID new_ctx, PVOID *old_ctx)
{
  if (old_ctx)
    *old_ctx = nullptr;
  if (!key || !filter || !new_ctx)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_ctx_binds.Flink; e != &g_ctx_binds; e = e->Flink) {
    FLT_CTX_BIND *b = CONTAINING_RECORD(e, FLT_CTX_BIND, Links);
    if (b->Type == type && b->Key == key && b->Filter == filter) {
      if (op == 0u /* FLT_SET_CONTEXT_KEEP_IF_EXISTS */) {
        if (old_ctx) {
          FltReferenceContext(b->Context);
          *old_ctx = b->Context;
        }
        ExReleaseFastMutex(&g_lock);
        return (NTSTATUS)0xC01C0016L; /* STATUS_FLT_CONTEXT_ALREADY_DEFINED */
      }
      PVOID prev = b->Context;
      FltReferenceContext(new_ctx);
      b->Context = new_ctx;
      ExReleaseFastMutex(&g_lock);
      if (old_ctx)
        *old_ctx = prev;
      else
        FltReleaseContext(prev);
      return STATUS_SUCCESS;
    }
  }
  FLT_CTX_BIND *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*b), FLT_TAG);
  if (!b) {
    ExReleaseFastMutex(&g_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  b->Type = type;
  b->Key = key;
  b->Filter = filter;
  b->Context = new_ctx;
  FltReferenceContext(new_ctx);
  InsertTailList(&g_ctx_binds, &b->Links);
  ExReleaseFastMutex(&g_lock);
  return STATUS_SUCCESS;
}

static NTSTATUS flt_del_ctx_common(USHORT type, PVOID key, PFLT_FILTER filter,
                                   PVOID *old_ctx)
{
  if (old_ctx)
    *old_ctx = nullptr;
  if (!key || !filter)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_ctx_binds.Flink; e != &g_ctx_binds; e = e->Flink) {
    FLT_CTX_BIND *b = CONTAINING_RECORD(e, FLT_CTX_BIND, Links);
    if (b->Type == type && b->Key == key && b->Filter == filter) {
      RemoveEntryList(&b->Links);
      PVOID prev = b->Context;
      ExFreePool(b);
      ExReleaseFastMutex(&g_lock);
      if (old_ctx)
        *old_ctx = prev;
      else
        FltReleaseContext(prev);
      return STATUS_SUCCESS;
    }
  }
  ExReleaseFastMutex(&g_lock);
  return STATUS_NOT_FOUND;
}

NTSTATUS NTAPI FltGetVolumeContext(PFLT_FILTER filter, PFLT_VOLUME volume,
                                   PVOID *context)
{
  return flt_get_ctx_common(1u, volume, filter, context);
}

NTSTATUS NTAPI FltSetVolumeContext(PFLT_VOLUME volume, ULONG op, PVOID new_ctx,
                                   PVOID *old_ctx)
{
  if (!new_ctx)
    return STATUS_INVALID_PARAMETER;
  FLT_CTX_HDR *hdr = (FLT_CTX_HDR *)new_ctx - 1;
  return flt_set_ctx_common(1u, volume, hdr->Filter, op, new_ctx, old_ctx);
}

NTSTATUS NTAPI FltDeleteVolumeContext(PFLT_FILTER filter, PFLT_VOLUME volume,
                                      PVOID *old_ctx)
{
  return flt_del_ctx_common(1u, volume, filter, old_ctx);
}

NTSTATUS NTAPI FltGetInstanceContext(PFLT_INSTANCE instance, PVOID *context)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE)
    return STATUS_INVALID_PARAMETER;
  return flt_get_ctx_common(2u, instance, instance->Filter, context);
}

NTSTATUS NTAPI FltSetInstanceContext(PFLT_INSTANCE instance, ULONG op,
                                     PVOID new_ctx, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE)
    return STATUS_INVALID_PARAMETER;
  return flt_set_ctx_common(2u, instance, instance->Filter, op, new_ctx,
                            old_ctx);
}

NTSTATUS NTAPI FltDeleteInstanceContext(PFLT_INSTANCE instance, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE)
    return STATUS_INVALID_PARAMETER;
  return flt_del_ctx_common(2u, instance, instance->Filter, old_ctx);
}

NTSTATUS NTAPI FltGetFileContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                 PVOID *context)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_get_ctx_common(4u, key, instance->Filter, context);
}

NTSTATUS NTAPI FltSetFileContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                 ULONG op, PVOID new_ctx, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_set_ctx_common(4u, key, instance->Filter, op, new_ctx, old_ctx);
}

NTSTATUS NTAPI FltDeleteFileContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                    PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_del_ctx_common(4u, key, instance->Filter, old_ctx);
}

NTSTATUS NTAPI FltGetStreamContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                   PVOID *context)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_get_ctx_common(8u, key, instance->Filter, context);
}

NTSTATUS NTAPI FltSetStreamContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                   ULONG op, PVOID new_ctx, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_set_ctx_common(8u, key, instance->Filter, op, new_ctx, old_ctx);
}

NTSTATUS NTAPI FltDeleteStreamContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                      PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_del_ctx_common(8u, key, instance->Filter, old_ctx);
}

NTSTATUS NTAPI FltGetStreamHandleContext(PFLT_INSTANCE instance,
                                         PFILE_OBJECT file, PVOID *context)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  return flt_get_ctx_common(16u, file, instance->Filter, context);
}

NTSTATUS NTAPI FltSetStreamHandleContext(PFLT_INSTANCE instance,
                                         PFILE_OBJECT file, ULONG op,
                                         PVOID new_ctx, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  return flt_set_ctx_common(16u, file, instance->Filter, op, new_ctx, old_ctx);
}

NTSTATUS NTAPI FltDeleteStreamHandleContext(PFLT_INSTANCE instance,
                                            PFILE_OBJECT file, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  return flt_del_ctx_common(16u, file, instance->Filter, old_ctx);
}

/* --------------------------------------------------- operation dispatch */

#define MIME_FLTMGR_MAGIC 0x544C464D454D494DULL

typedef struct _FS_FILTER_SECTION_SYNC_OUTPUT {
  ULONG StructureSize;
  ULONG SizeReturned;
  ULONG Flags;
  ULONG DesiredReadAlignment;
} FS_FILTER_SECTION_SYNC_OUTPUT;

typedef struct FLT_ACTIVE_CALL {
  PETHREAD Thread;
  PFLT_FILTER Filter;
} FLT_ACTIVE_CALL;

typedef struct FLT_POST_ENTRY {
  PFLT_FILTER Filter;
  PFLT_VOLUME Volume;
  PFLT_INSTANCE Instance;
  PFLT_POST_OPERATION_CALLBACK PostOp;
  PVOID CompletionContext;
  FLT_IO_PARAMETER_BLOCK Iopb;
  FLT_CALLBACK_DATA Data;
} FLT_POST_ENTRY;

typedef struct FLT_POST_LIST {
  ULONG Count;
  FLT_POST_ENTRY Entries[8];
} FLT_POST_LIST;

static FLT_ACTIVE_CALL g_active_calls[FLT_MAX_ACTIVE_CALLS];

static LONG flt_enter_filter(PETHREAD thread, PFLT_FILTER filter)
{
  ExAcquireFastMutex(&g_lock);
  for (ULONG i = 0; i < FLT_MAX_ACTIVE_CALLS; i++) {
    if (g_active_calls[i].Thread == thread &&
        g_active_calls[i].Filter == filter) {
      ExReleaseFastMutex(&g_lock);
      return -1;
    }
  }
  LONG slot = -1;
  for (ULONG i = 0; i < FLT_MAX_ACTIVE_CALLS; i++) {
    if (!g_active_calls[i].Thread) {
      g_active_calls[i].Thread = thread;
      g_active_calls[i].Filter = filter;
      slot = (LONG)i;
      break;
    }
  }
  ExReleaseFastMutex(&g_lock);
  return slot;
}

static void flt_leave_filter(LONG slot)
{
  if (slot < 0 || slot >= FLT_MAX_ACTIVE_CALLS)
    return;
  ExAcquireFastMutex(&g_lock);
  g_active_calls[slot].Thread = nullptr;
  g_active_calls[slot].Filter = nullptr;
  ExReleaseFastMutex(&g_lock);
}

static PFLT_INSTANCE flt_find_or_attach_instance(PFLT_FILTER filter,
                                                 PFLT_VOLUME volume)
{
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = filter->Instances.Flink; e != &filter->Instances;
       e = e->Flink) {
    PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
    if (inst->Volume == volume) {
      if (inst->Detached) {
        ExReleaseFastMutex(&g_lock);
        return nullptr;
      }
      FltObjectReference(inst);
      ExReleaseFastMutex(&g_lock);
      return inst;
    }
  }
  ExReleaseFastMutex(&g_lock);

  PFLT_INSTANCE inst =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*inst), FLT_TAG);
  if (!inst)
    return nullptr;
  memset(inst, 0, sizeof(*inst));
  inst->Hdr.Magic = FLT_MAGIC_INSTANCE;
  inst->Hdr.Refs = 2;
  inst->Filter = filter;
  inst->Volume = volume;

  if (filter->InstanceSetupCallback) {
    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = filter,
      .Volume = volume,
      .Instance = inst,
    };
    ULONG dev_type = volume->DeviceObject ? volume->DeviceObject->DeviceType
                                          : FILE_DEVICE_DISK_FILE_SYSTEM;
    NTSTATUS st = filter->InstanceSetupCallback(&related, 1u, dev_type, 2u);
    if (!NT_SUCCESS(st))
      inst->Detached = TRUE;
  }

  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = filter->Instances.Flink; e != &filter->Instances;
       e = e->Flink) {
    PFLT_INSTANCE existing = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
    if (existing->Volume == volume) {
      PFLT_INSTANCE out = existing->Detached ? nullptr : existing;
      if (out)
        FltObjectReference(out);
      ExReleaseFastMutex(&g_lock);
      inst->Hdr.Magic = 0;
      ExFreePool(inst);
      return out;
    }
  }
  InsertTailList(&filter->Instances, &inst->FilterLinks);
  InsertTailList(&volume->Instances, &inst->VolumeLinks);
  BOOLEAN detached = inst->Detached;
  ExReleaseFastMutex(&g_lock);
  if (detached) {
    FltObjectDereference(inst);
    return nullptr;
  }
  return inst;
}

static const FLT_OPERATION_REGISTRATION *flt_find_op(PFLT_FILTER filter,
                                                     UCHAR major)
{
  for (ULONG i = 0; i < filter->OperationCount; i++) {
    if (filter->Operations[i].MajorFunction == major)
      return &filter->Operations[i];
  }
  return nullptr;
}

static ULONG flt_snapshot_filters(UCHAR major, PFLT_FILTER *out, ULONG cap)
{
  ULONG n = 0;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_filters.Flink; e != &g_filters && n < cap;
       e = e->Flink) {
    PFLT_FILTER f = CONTAINING_RECORD(e, FLT_FILTER, Links);
    if (!f->Filtering)
      continue;
    if (!flt_find_op(f, major))
      continue;
    FltObjectReference(f);
    out[n++] = f;
  }
  ExReleaseFastMutex(&g_lock);
  return n;
}

static void flt_fill_irp_params(UCHAR major, PIO_STACK_LOCATION stack, PIRP irp,
                                FLT_IO_PARAMETER_BLOCK *iopb)
{
  UCHAR *p = iopb->Parameters;
  if (major == IRP_MJ_CREATE) {
    *(PIO_SECURITY_CONTEXT *)(p + 0x00) = stack->Parameters.Create.SecurityContext;
    *(ULONG *)(p + 0x08) = stack->Parameters.Create.Options;
    *(USHORT *)(p + 0x10) = stack->Parameters.Create.FileAttributes;
    *(USHORT *)(p + 0x12) = stack->Parameters.Create.ShareAccess;
    *(ULONG *)(p + 0x18) = stack->Parameters.Create.EaLength;
    *(PVOID *)(p + 0x20) = irp->AssociatedIrp.SystemBuffer;
    *(LARGE_INTEGER *)(p + 0x28) = irp->Overlay.AllocationSize;
  }
  else if (major == IRP_MJ_SET_INFORMATION) {
    *(ULONG *)(p + 0x00) = stack->Parameters.SetFile.Length;
    *(FILE_INFORMATION_CLASS *)(p + 0x08) =
        stack->Parameters.SetFile.FileInformationClass;
    *(PFILE_OBJECT *)(p + 0x10) = stack->Parameters.SetFile.FileObject;
    *(UCHAR *)(p + 0x18) = stack->Parameters.SetFile.ReplaceIfExists;
    *(PVOID *)(p + 0x20) = irp->UserBuffer;
  }
  else if (major == IRP_MJ_READ || major == IRP_MJ_WRITE) {
    *(ULONG *)(p + 0x00) = stack->Parameters.Read.Length;
    *(ULONG *)(p + 0x08) = stack->Parameters.Read.Key;
    *(LARGE_INTEGER *)(p + 0x10) = stack->Parameters.Read.ByteOffset;
    *(PVOID *)(p + 0x18) = irp->UserBuffer;
    *(PMDL *)(p + 0x20) = irp->MdlAddress;
  }
}

static NTSTATUS NTAPI flt_pre_irp(PDEVICE_OBJECT device, PIRP irp,
                                  PVOID *post_ctx, BOOLEAN *complete)
{
  *post_ctx = nullptr;
  *complete = FALSE;
  if (!__atomic_load_n(&g_active_filters, __ATOMIC_ACQUIRE) || !device || !irp)
    return STATUS_SUCCESS;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  if (!stack || !stack->FileObject)
    return STATUS_SUCCESS;
  UCHAR major = stack->MajorFunction;
  PFLT_FILTER list[8];
  ULONG count = flt_snapshot_filters(major, list, RTL_NUMBER_OF(list));
  if (!count)
    return STATUS_SUCCESS;

  PFLT_VOLUME vol = flt_find_or_create_volume(device);
  if (!vol) {
    for (ULONG i = 0; i < count; i++)
      FltObjectDereference(list[i]);
    return STATUS_SUCCESS;
  }

  PETHREAD cur_thread = PsGetCurrentThread();
  FLT_POST_LIST *post_list = nullptr;
  NTSTATUS result = STATUS_SUCCESS;

  for (ULONG i = 0; i < count; i++) {
    PFLT_FILTER f = list[i];
    const FLT_OPERATION_REGISTRATION *op = flt_find_op(f, major);
    if (!op || (!op->PreOperation && !op->PostOperation))
      continue;
    LONG slot = flt_enter_filter(cur_thread, f);
    if (slot < 0)
      continue;
    PFLT_INSTANCE inst = flt_find_or_attach_instance(f, vol);
    if (!inst) {
      flt_leave_filter(slot);
      continue;
    }

    FLT_IO_PARAMETER_BLOCK iopb = {};
    iopb.IrpFlags = irp->Flags;
    iopb.MajorFunction = major;
    iopb.MinorFunction = stack->MinorFunction;
    iopb.OperationFlags = stack->Flags;
    iopb.TargetFileObject = stack->FileObject;
    iopb.TargetInstance = inst;
    flt_fill_irp_params(major, stack, irp, &iopb);

    FLT_CALLBACK_DATA data = {};
    data.Flags = FLTFL_CALLBACK_DATA_IRP_OPERATION;
    data.Thread = cur_thread;
    data.Iopb = &iopb;
    data.IoStatus = irp->IoStatus;
    data.RequestorMode = irp->RequestorMode;

    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = f,
      .Volume = vol,
      .Instance = inst,
      .FileObject = stack->FileObject,
    };

    PVOID comp_ctx = nullptr;
    ULONG action = FLT_PREOP_SUCCESS_NO_CALLBACK;
    if (op->PreOperation)
      action = op->PreOperation(&data, &related, &comp_ctx);
    else if (op->PostOperation)
      action = FLT_PREOP_SUCCESS_WITH_CALLBACK;

    flt_leave_filter(slot);

    if (action == FLT_PREOP_COMPLETE) {
      irp->IoStatus = data.IoStatus;
      result = data.IoStatus.Status;
      *complete = TRUE;
      FltObjectDereference(inst);
      break;
    }
    if ((action == FLT_PREOP_SUCCESS_WITH_CALLBACK ||
         action == FLT_PREOP_SYNCHRONIZE) &&
        op->PostOperation) {
      if (!post_list) {
        post_list =
            ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*post_list), FLT_TAG);
        if (post_list)
          post_list->Count = 0;
      }
      if (post_list && post_list->Count < RTL_NUMBER_OF(post_list->Entries)) {
        FLT_POST_ENTRY *pe = &post_list->Entries[post_list->Count++];
        FltObjectReference(f);
        FltObjectReference(vol);
        pe->Filter = f;
        pe->Volume = vol;
        pe->Instance = inst;
        pe->PostOp = op->PostOperation;
        pe->CompletionContext = comp_ctx;
        pe->Iopb = iopb;
        pe->Data = data;
        pe->Data.Iopb = &pe->Iopb;
        continue;
      }
    }
    FltObjectDereference(inst);
  }

  for (ULONG i = 0; i < count; i++)
    FltObjectDereference(list[i]);
  FltObjectDereference(vol);

  if (*complete && post_list) {
    for (ULONG i = post_list->Count; i > 0; i--) {
      FLT_POST_ENTRY *pe = &post_list->Entries[i - 1];
      FltObjectDereference(pe->Instance);
      FltObjectDereference(pe->Volume);
      FltObjectDereference(pe->Filter);
    }
    ExFreePool(post_list);
    post_list = nullptr;
  }
  *post_ctx = post_list;
  return result;
}

static void NTAPI flt_post_irp(PDEVICE_OBJECT device, PIRP irp, PVOID post_ctx)
{
  (void)device;
  FLT_POST_LIST *post_list = post_ctx;
  if (!post_list)
    return;
  PETHREAD cur_thread = PsGetCurrentThread();
  for (ULONG i = post_list->Count; i > 0; i--) {
    FLT_POST_ENTRY *pe = &post_list->Entries[i - 1];
    pe->Data.IoStatus = irp->IoStatus;
    pe->Data.Iopb = &pe->Iopb;
    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = pe->Filter,
      .Volume = pe->Volume,
      .Instance = pe->Instance,
      .FileObject = pe->Iopb.TargetFileObject,
    };
    LONG slot = flt_enter_filter(cur_thread, pe->Filter);
    if (slot >= 0) {
      pe->PostOp(&pe->Data, &related, pe->CompletionContext, 0);
      irp->IoStatus = pe->Data.IoStatus;
      flt_leave_filter(slot);
    }
    FltObjectDereference(pe->Instance);
    FltObjectDereference(pe->Volume);
    FltObjectDereference(pe->Filter);
  }
  ExFreePool(post_list);
}

static NTSTATUS NTAPI flt_pre_section_sync(PFILE_OBJECT file, ULONG sync_type,
                                           ULONG protect, ULONG alloc_attrs,
                                           PVOID *post_ctx, BOOLEAN *complete)
{
  *post_ctx = nullptr;
  *complete = FALSE;
  if (!__atomic_load_n(&g_active_filters, __ATOMIC_ACQUIRE) || !file)
    return STATUS_SUCCESS;
  PDEVICE_OBJECT dev = file->Vpb && file->Vpb->DeviceObject
                           ? file->Vpb->DeviceObject
                           : file->DeviceObject;
  if (!dev)
    return STATUS_SUCCESS;

  PFLT_FILTER list[8];
  ULONG count = flt_snapshot_filters(IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION,
                                     list, RTL_NUMBER_OF(list));
  if (!count)
    return STATUS_SUCCESS;

  PFLT_VOLUME vol = flt_find_or_create_volume(dev);
  if (!vol) {
    for (ULONG i = 0; i < count; i++)
      FltObjectDereference(list[i]);
    return STATUS_SUCCESS;
  }

  PETHREAD cur_thread = PsGetCurrentThread();
  FLT_POST_LIST *post_list = nullptr;
  NTSTATUS result = STATUS_SUCCESS;

  for (ULONG i = 0; i < count; i++) {
    PFLT_FILTER f = list[i];
    const FLT_OPERATION_REGISTRATION *op =
        flt_find_op(f, IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION);
    if (!op || (!op->PreOperation && !op->PostOperation))
      continue;
    LONG slot = flt_enter_filter(cur_thread, f);
    if (slot < 0)
      continue;
    PFLT_INSTANCE inst = flt_find_or_attach_instance(f, vol);
    if (!inst) {
      flt_leave_filter(slot);
      continue;
    }

    FS_FILTER_SECTION_SYNC_OUTPUT sync_out = {
      .StructureSize = sizeof(sync_out),
    };
    FLT_IO_PARAMETER_BLOCK iopb = {};
    iopb.MajorFunction = IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION;
    iopb.TargetFileObject = file;
    iopb.TargetInstance = inst;
    *(ULONG *)(iopb.Parameters + 0x00) = sync_type;
    *(ULONG *)(iopb.Parameters + 0x04) = protect;
    *(FS_FILTER_SECTION_SYNC_OUTPUT **)(iopb.Parameters + 0x08) = &sync_out;
    *(ULONG *)(iopb.Parameters + 0x10) = 0;
    *(ULONG *)(iopb.Parameters + 0x14) = alloc_attrs;

    FLT_CALLBACK_DATA data = {};
    data.Flags = FLTFL_CALLBACK_DATA_FS_FILTER_OPERATION;
    data.Thread = cur_thread;
    data.Iopb = &iopb;
    data.IoStatus.Status = STATUS_SUCCESS;
    data.RequestorMode = KeGetPreviousMode();

    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = f,
      .Volume = vol,
      .Instance = inst,
      .FileObject = file,
    };

    PVOID comp_ctx = nullptr;
    ULONG action = FLT_PREOP_SUCCESS_NO_CALLBACK;
    if (op->PreOperation)
      action = op->PreOperation(&data, &related, &comp_ctx);
    else if (op->PostOperation)
      action = FLT_PREOP_SUCCESS_WITH_CALLBACK;

    flt_leave_filter(slot);

    if (action == FLT_PREOP_COMPLETE) {
      result = data.IoStatus.Status;
      *complete = TRUE;
      FltObjectDereference(inst);
      break;
    }
    if ((action == FLT_PREOP_SUCCESS_WITH_CALLBACK ||
         action == FLT_PREOP_SYNCHRONIZE) &&
        op->PostOperation) {
      if (!post_list) {
        post_list =
            ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*post_list), FLT_TAG);
        if (post_list)
          post_list->Count = 0;
      }
      if (post_list && post_list->Count < RTL_NUMBER_OF(post_list->Entries)) {
        FLT_POST_ENTRY *pe = &post_list->Entries[post_list->Count++];
        FltObjectReference(f);
        FltObjectReference(vol);
        pe->Filter = f;
        pe->Volume = vol;
        pe->Instance = inst;
        pe->PostOp = op->PostOperation;
        pe->CompletionContext = comp_ctx;
        pe->Iopb = iopb;
        pe->Data = data;
        pe->Data.Iopb = &pe->Iopb;
        continue;
      }
    }
    FltObjectDereference(inst);
  }

  for (ULONG i = 0; i < count; i++)
    FltObjectDereference(list[i]);
  FltObjectDereference(vol);

  if (*complete && post_list) {
    for (ULONG i = post_list->Count; i > 0; i--) {
      FLT_POST_ENTRY *pe = &post_list->Entries[i - 1];
      FltObjectDereference(pe->Instance);
      FltObjectDereference(pe->Volume);
      FltObjectDereference(pe->Filter);
    }
    ExFreePool(post_list);
    post_list = nullptr;
  }
  *post_ctx = post_list;
  return result;
}

static void NTAPI flt_post_section_sync(PFILE_OBJECT file, NTSTATUS status,
                                        PVOID post_ctx)
{
  (void)file;
  FLT_POST_LIST *post_list = post_ctx;
  if (!post_list)
    return;
  PETHREAD cur_thread = PsGetCurrentThread();
  for (ULONG i = post_list->Count; i > 0; i--) {
    FLT_POST_ENTRY *pe = &post_list->Entries[i - 1];
    pe->Data.IoStatus.Status = status;
    pe->Data.Iopb = &pe->Iopb;
    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = pe->Filter,
      .Volume = pe->Volume,
      .Instance = pe->Instance,
      .FileObject = pe->Iopb.TargetFileObject,
    };
    LONG slot = flt_enter_filter(cur_thread, pe->Filter);
    if (slot >= 0) {
      pe->PostOp(&pe->Data, &related, pe->CompletionContext, 0);
      flt_leave_filter(slot);
    }
    FltObjectDereference(pe->Instance);
    FltObjectDereference(pe->Volume);
    FltObjectDereference(pe->Filter);
  }
  ExFreePool(post_list);
}

static void NTAPI flt_release_section_sync(PFILE_OBJECT file)
{
  if (!__atomic_load_n(&g_active_filters, __ATOMIC_ACQUIRE) || !file)
    return;
  PDEVICE_OBJECT dev = file->Vpb && file->Vpb->DeviceObject
                           ? file->Vpb->DeviceObject
                           : file->DeviceObject;
  if (!dev)
    return;
  PFLT_FILTER list[8];
  ULONG count = flt_snapshot_filters(
      IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION, list, RTL_NUMBER_OF(list));
  if (!count)
    return;
  PFLT_VOLUME vol = flt_find_or_create_volume(dev);
  if (!vol) {
    for (ULONG i = 0; i < count; i++)
      FltObjectDereference(list[i]);
    return;
  }
  PETHREAD cur_thread = PsGetCurrentThread();
  for (ULONG i = 0; i < count; i++) {
    PFLT_FILTER f = list[i];
    const FLT_OPERATION_REGISTRATION *op =
        flt_find_op(f, IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION);
    if (!op || (!op->PreOperation && !op->PostOperation))
      continue;
    LONG slot = flt_enter_filter(cur_thread, f);
    if (slot < 0)
      continue;
    PFLT_INSTANCE inst = flt_find_or_attach_instance(f, vol);
    if (!inst) {
      flt_leave_filter(slot);
      continue;
    }
    FLT_IO_PARAMETER_BLOCK iopb = {};
    iopb.MajorFunction = IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION;
    iopb.TargetFileObject = file;
    iopb.TargetInstance = inst;
    FLT_CALLBACK_DATA data = {};
    data.Flags = FLTFL_CALLBACK_DATA_FS_FILTER_OPERATION;
    data.Thread = cur_thread;
    data.Iopb = &iopb;
    data.IoStatus.Status = STATUS_SUCCESS;
    data.RequestorMode = KeGetPreviousMode();
    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = f,
      .Volume = vol,
      .Instance = inst,
      .FileObject = file,
    };
    PVOID comp_ctx = nullptr;
    ULONG action = FLT_PREOP_SUCCESS_NO_CALLBACK;
    if (op->PreOperation)
      action = op->PreOperation(&data, &related, &comp_ctx);
    else if (op->PostOperation)
      action = FLT_PREOP_SUCCESS_WITH_CALLBACK;
    if ((action == FLT_PREOP_SUCCESS_WITH_CALLBACK ||
         action == FLT_PREOP_SYNCHRONIZE) &&
        op->PostOperation) {
      data.IoStatus.Status = STATUS_SUCCESS;
      op->PostOperation(&data, &related, comp_ctx, 0);
    }
    flt_leave_filter(slot);
    FltObjectDereference(inst);
  }
  for (ULONG i = 0; i < count; i++)
    FltObjectDereference(list[i]);
  FltObjectDereference(vol);
}

static NTSTATUS NTAPI flt_supported_features(PDEVICE_OBJECT device,
                                             PULONG features)
{
  (void)device;
  if (features)
    *features = 0;
  return STATUS_SUCCESS;
}

typedef struct _MIME_FLTMGR_CALLS {
  ULONG64 Magic;
  PVOID Reserved1;
  NTSTATUS(NTAPI *GetSupportedFeatures)(PDEVICE_OBJECT device, PULONG features);
  NTSTATUS(NTAPI *PreIrp)(PDEVICE_OBJECT device, PIRP irp, PVOID *post_ctx,
                          BOOLEAN *complete);
  void(NTAPI *PostIrp)(PDEVICE_OBJECT device, PIRP irp, PVOID post_ctx);
  NTSTATUS(NTAPI *PreSectionSync)(PFILE_OBJECT file, ULONG sync_type,
                                  ULONG protect, ULONG alloc_attrs,
                                  PVOID *post_ctx, BOOLEAN *complete);
  void(NTAPI *PostSectionSync)(PFILE_OBJECT file, NTSTATUS status,
                               PVOID post_ctx);
  void(NTAPI *ReleaseSectionSync)(PFILE_OBJECT file);
} MIME_FLTMGR_CALLS;

static const MIME_FLTMGR_CALLS g_flt_calls = {
  .Magic = MIME_FLTMGR_MAGIC,
  .GetSupportedFeatures = flt_supported_features,
  .PreIrp = flt_pre_irp,
  .PostIrp = flt_post_irp,
  .PreSectionSync = flt_pre_section_sync,
  .PostSectionSync = flt_post_section_sync,
  .ReleaseSectionSync = flt_release_section_sync,
};

static void register_fltmgr_calls(void)
{
  if (!g_calls_registered) {
    g_calls_registered = TRUE;
    FsRtlRegisterFltMgrCalls((PVOID)&g_flt_calls);
  }
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    ensure_flt_lock();
    register_fltmgr_calls();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    return STATUS_SUCCESS;
}
