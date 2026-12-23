#include "fsrtl.h"

/* file system controls sent from the kernel, stack overflow posting, the filter manager's hooks and providers. */
#define IRP_MN_KERNEL_CALL_ 0x04
#define FO_DIRECT_DEVICE_OPEN_ 0x00000800
#define FSCTL_QUERY_FILE_REGIONS_ 0x00090284
#define FSCTL_GET_FILE_EXTENTS_ 0x0009039B
#define SEC_COMMIT_ 0x08000000
#define STATUS_INVALID_PARAMETER_8_ ((NTSTATUS)0xC00000F6L)
#define STATUS_INVALID_PARAMETER_9_ ((NTSTATUS)0xC00000F7L)
#define STATUS_INVALID_FILE_FOR_SECTION_ ((NTSTATUS)0xC0000020L)
#define STATUS_END_OF_FILE_ ((NTSTATUS)0xC0000011L)
#define STATUS_FS_GUID_MISMATCH_ ((NTSTATUS)0xC00004DEL)
#define STATUS_NO_VOLUME_GUID_ ((NTSTATUS)0xC00004C6L)
#define STATUS_DRIVER_NOT_LOADED_ ((NTSTATUS)0xC0000263L)
#define REG_BINARY_ 3

NTSTATUS NTAPI MmCreateSection(PVOID *out, ACCESS_MASK access,
                               POBJECT_ATTRIBUTES attributes,
                               PLARGE_INTEGER size, ULONG protect,
                               ULONG allocation, HANDLE file_handle,
                               PFILE_OBJECT file);
NTSTATUS NTAPI ZwUpdateWnfStateData(const ULONG64 *name, const VOID *buffer,
                                    ULONG length, const GUID *type,
                                    const VOID *scope, ULONG change_stamp,
                                    ULONG check_stamp);
NTKERNELAPI PVOID NTAPI IoAllocateErrorLogEntry(PVOID object, UCHAR size);
NTKERNELAPI void NTAPI IoWriteErrorLogEntry(PVOID packet);

/*
 * a file system control from the kernel to the stack of a file object, its buffers as the method of the code wants
 * them. the i/o manager's completion copies a buffered answer back.
 */
static NTSTATUS kernel_fsctl(PFILE_OBJECT file, ULONG code, PVOID in, ULONG in_size, PVOID out, ULONG out_size,
                             PULONG_PTR information)
{
    if (file->Flags & FO_DIRECT_DEVICE_OPEN_)
        return STATUS_INVALID_DEVICE_REQUEST;
    PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
    KEVENT done;
    IO_STATUS_BLOCK iosb = {};
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    PIRP irp = IoBuildDeviceIoControlRequest(code, device, in, in_size, out, out_size, FALSE, &done, &iosb);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_FILE_SYSTEM_CONTROL;
    stack->MinorFunction = IRP_MN_KERNEL_CALL_;
    stack->FileObject = file;
    NTSTATUS status = IofCallDriver(device, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
        status = iosb.Status;
    }
    if (information)
        *information = iosb.Information;
    return status;
}

NTSTATUS NTAPI FsRtlKernelFsControlFile(PFILE_OBJECT file, ULONG code, PVOID in, ULONG in_size, PVOID out,
                                        ULONG out_size, PULONG returned)
{
    ULONG_PTR information = 0;
    NTSTATUS status = kernel_fsctl(file, code, in, in_size, out, out_size, &information);
    *returned = (ULONG)information;
    return status;
}

/* the extents of the file in a range, as many as the count in the output says room was made for. */
NTSTATUS NTAPI FsRtlGetFileExtents(PFILE_OBJECT file, ULONG flags, ULONG64 offset, ULONG64 length, PULONG out)
{
    struct {
        ULONG64 Offset, Length;
        ULONG Flags;
    } in = {offset, length, flags};
    return kernel_fsctl(file, FSCTL_GET_FILE_EXTENTS_, &in, sizeof(in), out, 16 * *out + 8, nullptr);
}

/* the valid data length the file system keeps in its cache: the end of the last region it reports valid. */
NTSTATUS NTAPI FsRtlQueryCachedVdl(PFILE_OBJECT file, PLONGLONG vdl)
{
    struct {
        LONGLONG Offset, Length;
        ULONG DesiredUsage, Reserved;
    } in = {0, 0x7FFFFFFFFFFFFFFFLL, 1, 0};
    struct {
        ULONG Flags, TotalRegionEntryCount, RegionEntryCount, Reserved;
        struct {
            LONGLONG Offset, Length;
            ULONG Usage, Reserved;
        } Region[1];
    } out = {};
    NTSTATUS status = kernel_fsctl(file, FSCTL_QUERY_FILE_REGIONS_, &in, sizeof(in), &out, sizeof(out), nullptr);
    if (((ULONG)status & 0xC0000000u) != 0xC0000000u) {
        *vdl = 0;
        for (ULONG i = 0; i < out.RegionEntryCount && i < 1; i++)
            if (out.Region[i].Usage & 1)
                *vdl = out.Region[i].Offset + out.Region[i].Length;
    }
    return status;
}

typedef struct {
    struct {
        LIST_ENTRY List;
        void(NTAPI *WorkerRoutine)(PVOID parameter);
        PVOID Parameter;
    } Item;
    void(NTAPI *Routine)(PVOID context, PKEVENT event);
    PVOID Context;
    PKEVENT Event;
} STACK_OVERFLOW_ITEM;

NTKERNELAPI void NTAPI ExQueueWorkItem(PVOID item, ULONG type);

static void NTAPI stack_overflow_work(PVOID parameter)
{
    STACK_OVERFLOW_ITEM *s = parameter;
    s->Routine(s->Context, s->Event);
    ExFreePool(s);
}

/*
 * a request too deep for the stack it came on is finished by a worker with a stack of its own; the caller waits on
 * the event the routine sets.
 */
static void post_stack_overflow(PVOID context, PKEVENT event, PVOID routine)
{
    STACK_OVERFLOW_ITEM *s = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), KI_TAG('F', 'S', 'r', 's'));
    if (!s)
        ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
    s->Routine = routine;
    s->Context = context;
    s->Event = event;
    s->Item.WorkerRoutine = stack_overflow_work;
    s->Item.Parameter = s;
    ExQueueWorkItem(&s->Item, 0 /* CriticalWorkQueue */);
}

void NTAPI FsRtlPostStackOverflow(PVOID context, PKEVENT event, PVOID routine)
{
    post_stack_overflow(context, event, routine);
}

void NTAPI FsRtlPostPagingFileStackOverflow(PVOID context, PKEVENT event, PVOID routine)
{
    post_stack_overflow(context, event, routine);
}

#define FO_STREAM_FILE_ 0x00000100u
#define FO_TEMPORARY_FILE_ 0x00008000u

BOOLEAN NTAPI FsRtlIsSystemPagingFile(PFILE_OBJECT file)
{
  if (!file)
    return FALSE;

  if (file->Flags & (FO_STREAM_FILE_ | FO_TEMPORARY_FILE_))
    return FALSE;

  PFSRTL_COMMON_FCB_HEADER header = file->FsContext;
  if (!header)
    return FALSE;

  return (header->Flags2 & FSRTL_FLAG2_IS_PAGING_FILE) != 0;
}

BOOLEAN NTAPI FsRtlIsExtentDangling(ULONG64 page, ULONG64 count)
{
  if (!count)
    return FALSE;

  ULONG64 end = page + count;
  if (end < page)
    return TRUE;

  KUSER_SHARED_DATA *k = SharedUserData;
  if (k) {
    ULONG64 max_pages = k->FullNumberOfPhysicalPages;
    if (!max_pages)
      max_pages = k->NumberOfPhysicalPages;

    if (max_pages && (page >= max_pages || end > max_pages))
      return TRUE;
  }

  return FALSE;
}

/* the filter manager's table of routines, given once it loads. */
#define MIME_FLTMGR_MAGIC 0xA7C39E51D284F60BULL

typedef struct _MIME_FLTMGR_CALLS {
    ULONG64 Magic;
    PVOID Reserved1;
    NTSTATUS(NTAPI *GetSupportedFeatures)(PDEVICE_OBJECT device, PULONG features);
    NTSTATUS(NTAPI *PreIrp)(PDEVICE_OBJECT device, PIRP irp, PVOID *post_ctx, BOOLEAN *complete);
    void(NTAPI *PostIrp)(PDEVICE_OBJECT device, PIRP irp, PVOID post_ctx);
    NTSTATUS(NTAPI *PreSectionSync)(PFILE_OBJECT file, ULONG sync_type, ULONG protect,
                                    ULONG alloc_attrs, PVOID *post_ctx, BOOLEAN *complete);
    void(NTAPI *PostSectionSync)(PFILE_OBJECT file, NTSTATUS status, PVOID post_ctx);
    void(NTAPI *ReleaseSectionSync)(PFILE_OBJECT file);
} MIME_FLTMGR_CALLS;

static PVOID volatile g_fltmgr_calls;

/* the filter manager calls the filters of foreign drivers itself. */
static BOOLEAN enter_filters(void)
{
#ifdef __x86_64__
  return KiForeignDriverLoaded() ? KiShowGenuineIdt(TRUE) : TRUE;
#else
  return TRUE;
#endif
}

static void leave_filters(BOOLEAN shown)
{
#ifdef __x86_64__
  if (!shown)
    KiShowGenuineIdt(FALSE);
#endif
}

void NTAPI FsRtlRegisterFltMgrCalls(PVOID calls)
{
    __atomic_exchange_n(&g_fltmgr_calls, calls, __ATOMIC_ACQ_REL);
}

typedef NTSTATUS(NTAPI *SUPPORTED_FEATURES)(PDEVICE_OBJECT device, PULONG features);

/* the features the filters on a volume support, all of them without the filter manager. */
NTSTATUS NTAPI FsRtlGetSupportedFeatures(PDEVICE_OBJECT device, PULONG features)
{
    *features = 0;
    PVOID *calls = __atomic_load_n(&g_fltmgr_calls, __ATOMIC_ACQUIRE);
    return calls ? ((SUPPORTED_FEATURES)calls[2])(device, features) : STATUS_SUCCESS;
}

NTSTATUS FsRtlFltPreIrp(PDEVICE_OBJECT device, PIRP irp, PVOID *post_ctx, BOOLEAN *complete)
{
    *post_ctx = nullptr;
    *complete = FALSE;
    const MIME_FLTMGR_CALLS *calls = __atomic_load_n(&g_fltmgr_calls, __ATOMIC_ACQUIRE);
    if (!calls || calls->Magic != MIME_FLTMGR_MAGIC || !calls->PreIrp)
        return STATUS_SUCCESS;
    BOOLEAN shown = enter_filters();
    NTSTATUS status = calls->PreIrp(device, irp, post_ctx, complete);
    leave_filters(shown);
    return status;
}

void FsRtlFltPostIrp(PDEVICE_OBJECT device, PIRP irp, PVOID post_ctx)
{
    if (!post_ctx)
        return;
    const MIME_FLTMGR_CALLS *calls = __atomic_load_n(&g_fltmgr_calls, __ATOMIC_ACQUIRE);
    if (calls && calls->Magic == MIME_FLTMGR_MAGIC && calls->PostIrp) {
        BOOLEAN shown = enter_filters();
        calls->PostIrp(device, irp, post_ctx);
        leave_filters(shown);
    }
}

NTSTATUS FsRtlFltPreSectionSync(PFILE_OBJECT file, ULONG sync_type, ULONG protect,
                                ULONG alloc_attrs, PVOID *post_ctx, BOOLEAN *complete)
{
    *post_ctx = nullptr;
    *complete = FALSE;
    const MIME_FLTMGR_CALLS *calls = __atomic_load_n(&g_fltmgr_calls, __ATOMIC_ACQUIRE);
    if (!calls || calls->Magic != MIME_FLTMGR_MAGIC || !calls->PreSectionSync)
        return STATUS_SUCCESS;
    BOOLEAN shown = enter_filters();
    NTSTATUS status = calls->PreSectionSync(file, sync_type, protect, alloc_attrs, post_ctx, complete);
    leave_filters(shown);
    return status;
}

void FsRtlFltPostSectionSync(PFILE_OBJECT file, NTSTATUS status, PVOID post_ctx)
{
    if (!post_ctx)
        return;
    const MIME_FLTMGR_CALLS *calls = __atomic_load_n(&g_fltmgr_calls, __ATOMIC_ACQUIRE);
    if (calls && calls->Magic == MIME_FLTMGR_MAGIC && calls->PostSectionSync) {
        BOOLEAN shown = enter_filters();
        calls->PostSectionSync(file, status, post_ctx);
        leave_filters(shown);
    }
}

void FsRtlFltReleaseSectionSync(PFILE_OBJECT file)
{
    if (!file)
        return;
    const MIME_FLTMGR_CALLS *calls = __atomic_load_n(&g_fltmgr_calls, __ATOMIC_ACQUIRE);
    if (calls && calls->Magic == MIME_FLTMGR_MAGIC && calls->ReleaseSectionSync)
        calls->ReleaseSectionSync(file);
}

/* whether a driver registered the callbacks of a file system filter. */
BOOLEAN NTAPI FsRtlCheckFileSystemFilterCallbacksRegistered(PDRIVER_OBJECT driver)
{
    return driver && driver->DriverExtension && ((PVOID *)driver->DriverExtension)[6];
}

/* the state names the filter manager announces a modern app's end with. */
NTSTATUS NTAPI FsRtlSendModernAppTermination(PVOID data, ULONG length, ULONG kind)
{
    ULONG empty[2] = {~0u, 0};
    if (!data || !length) {
        data = empty;
        length = sizeof(empty);
    } else if (length > 0x1000) {
        return STATUS_BUFFER_OVERFLOW;
    }
    ULONG64 name;
    if (kind == 0)
        name = 0x4192022BA3BC0875ull;
    else if (kind == 1)
        name = 0x0D941D2BA3BC1075ull;
    else
        return STATUS_INVALID_PARAMETER;
    return ZwUpdateWnfStateData(&name, data, length, nullptr, nullptr, 0, 0);
}

/*
 * a driver image backed by the paging file instead of the file it loaded from; mime's driver images stay whole in
 * memory, so there is nothing to move.
 */
NTSTATUS NTAPI FsRtlSetDriverBacking(PDRIVER_OBJECT driver, ULONG flags)
{
    if ((flags & 1) && !driver->DriverSection)
        return STATUS_DRIVER_NOT_LOADED_;
    return STATUS_SUCCESS;
}

/* no legacy filter may attach above the file system device: its extension says so. */
NTSTATUS NTAPI FsRtlDisallowLegacyFilterOnDevice(PDEVICE_OBJECT device)
{
    static const ULONG64 file_systems = 0x20000100100108ull;
    if (device->DeviceType > 0x35 || !(file_systems & (1ull << device->DeviceType)))
        return STATUS_INVALID_PARAMETER;
    __atomic_or_fetch(&((DEVOBJ_EXTENSION *)device->DeviceObjectExtension)->ExtensionFlags, 0x2000, __ATOMIC_ACQ_REL);
    return STATUS_SUCCESS;
}

#define IO_LOST_DELAYED_WRITE_ ((NTSTATUS)0x80040032L)
#define IO_LOST_DELAYED_WRITE_NETWORK_DISCONNECTED_ ((NTSTATUS)0x8004008CL)
#define IO_LOST_DELAYED_WRITE_NETWORK_SERVER_ERROR_ ((NTSTATUS)0x8004008DL)
#define IO_LOST_DELAYED_WRITE_NETWORK_LOCAL_DISK_ERROR_ ((NTSTATUS)0x8004008EL)
#define STATUS_MEDIA_WRITE_PROTECTED_ ((NTSTATUS)0xC00000A2L)
#define STATUS_BAD_NETWORK_NAME_ ((NTSTATUS)0xC00000CCL)
#define STATUS_DEVICE_NOT_CONNECTED_ ((NTSTATUS)0xC000009DL)
#define STATUS_DISK_FULL_ ((NTSTATUS)0xC000007FL)

static volatile LONG g_cc_flush_error_count;
static volatile NTSTATUS g_cc_flush_last_error;

NTSTATUS NTAPI FsRtlLogCcFlushError(PUNICODE_STRING name,
                                    PDEVICE_OBJECT device,
                                    PSECTION_OBJECT_POINTERS pointers,
                                    NTSTATUS error, ULONG flags)
{
  (void)pointers;
  if (!device)
    return STATUS_INVALID_PARAMETER;

  __atomic_add_fetch(&g_cc_flush_error_count, 1, __ATOMIC_RELAXED);
  __atomic_store_n(&g_cc_flush_last_error, error, __ATOMIC_RELEASE);

  NTSTATUS log_code = IO_LOST_DELAYED_WRITE_;
  if (error == STATUS_BAD_NETWORK_NAME_ ||
      error == STATUS_DEVICE_NOT_CONNECTED_) {
    log_code = IO_LOST_DELAYED_WRITE_NETWORK_DISCONNECTED_;
  }
  else if (error == STATUS_MEDIA_WRITE_PROTECTED_ ||
           error == STATUS_DISK_FULL_) {
    log_code = IO_LOST_DELAYED_WRITE_NETWORK_LOCAL_DISK_ERROR_;
  }
  else if (flags & 1u) {
    log_code = IO_LOST_DELAYED_WRITE_NETWORK_SERVER_ERROR_;
  }

  ULONG str_bytes = 0;
  if (name && name->Buffer && name->Length) {
    str_bytes = name->Length;
    ULONG max_str = 0xF0u - sizeof(IO_ERROR_LOG_PACKET) - sizeof(WCHAR);
    if (str_bytes > max_str)
      str_bytes = max_str & ~1u;
  }

  ULONG packet_size = sizeof(IO_ERROR_LOG_PACKET) +
                      (str_bytes ? str_bytes + sizeof(WCHAR) : 0);
  if (packet_size > 0xF0u)
    packet_size = 0xF0u;

  PIO_ERROR_LOG_PACKET packet =
    IoAllocateErrorLogEntry(device, (UCHAR)packet_size);
  if (!packet)
    return STATUS_INSUFFICIENT_RESOURCES;

  memset(packet, 0, packet_size);
  packet->ErrorCode = log_code;
  packet->FinalStatus = error;
  packet->UniqueErrorValue = flags;

  if (str_bytes) {
    packet->NumberOfStrings = 1;
    packet->StringOffset = sizeof(IO_ERROR_LOG_PACKET);
    PUCHAR dst = (PUCHAR)packet + packet->StringOffset;
    memcpy(dst, name->Buffer, str_bytes);
    *(PWCHAR)(dst + str_bytes) = 0;
  }

  IoWriteErrorLogEntry(packet);
  return STATUS_SUCCESS;
}

/*
 * a network redirector offers its names to the multiple unc provider. mime runs no provider device, so the
 * registration finds none, as windows answers when mup is not there.
 */
NTSTATUS NTAPI FsRtlRegisterUncProviderEx2(PCUNICODE_STRING name, PDEVICE_OBJECT device, const USHORT *registration,
                                           PHANDLE handle)
{
    *handle = (HANDLE)-1;
    if (registration[1] < 0x200)
        return STATUS_INVALID_PARAMETER;
    if (!name || !name->Buffer || !name->Length || !name->MaximumLength || (registration[1] >= 0x101 && !device))
        return STATUS_INVALID_PARAMETER;
    UNICODE_STRING mup = RTL_CONSTANT_STRING(L"\\Device\\Mup");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &mup, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    IO_STATUS_BLOCK iosb;
    HANDLE h;
    NTSTATUS status = ZwCreateFile(&h, GENERIC_WRITE, &oa, &iosb, nullptr, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_WRITE,
                                   FILE_OPEN, 0, nullptr, 0);
    if (!NT_SUCCESS(status))
        return status;
    ZwClose(h);
    return STATUS_NOT_SUPPORTED;
}

void NTAPI FsRtlDeregisterUncProvider(HANDLE handle)
{
    if ((ULONG_PTR)handle - 1 <= (ULONG_PTR)-3)
        ZwClose(handle);
}

/* the key a file system keeps for a volume by the guid of the volume, the file system's guid checked in it. */
NTSTATUS NTAPI FsRtlOpenFileSystemRegistryKeyFromFsGuid(const GUID *volume, const GUID *fs_guid, ACCESS_MASK access,
                                                        PVOID reserved, PHANDLE key)
{
    *key = nullptr;
    const ULONG64 *v = (const ULONG64 *)volume;
    if (!v[0] && !v[1])
        return STATUS_NO_VOLUME_GUID_;
    WCHAR path[160];
    _snwprintf(path, RTL_NUMBER_OF(path),
               L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\FileSystemVolumes\\"
               L"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
               volume->Data1, volume->Data2, volume->Data3, volume->Data4[0], volume->Data4[1], volume->Data4[2],
               volume->Data4[3], volume->Data4[4], volume->Data4[5], volume->Data4[6], volume->Data4[7]);
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, path);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE h;
    NTSTATUS status = ZwOpenKey(&h, access, &oa);
    if (!NT_SUCCESS(status))
        return status;
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"FsGuid");
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(GUID)];
    ULONG got;
    status = ZwQueryValueKey(h, &value, KeyValuePartialInformation, buffer, sizeof(buffer), &got);
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    if (NT_SUCCESS(status) && (info->Type != REG_BINARY_ || info->DataLength != sizeof(GUID)))
        status = STATUS_OBJECT_TYPE_MISMATCH;
    if (NT_SUCCESS(status) && memcmp(info->Data, fs_guid, sizeof(GUID)))
        status = STATUS_FS_GUID_MISMATCH_;
    if (!NT_SUCCESS(status)) {
        ZwClose(h);
        return status;
    }
    *key = h;
    return STATUS_SUCCESS;
}

/*
 * a section of a file for a scanner, made while the file system's resources are held as for a mapped section. the
 * file must have data, and only read or read and write pages of a committed section are asked for.
 */
NTSTATUS NTAPI FsRtlCreateSectionForDataScan(PHANDLE handle, PVOID *object, PLARGE_INTEGER file_size,
                                             PFILE_OBJECT file, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                             PLARGE_INTEGER maximum, ULONG protect, ULONG allocation, ULONG flags)
{
    if (!protect || (protect & ~(ULONG)(PAGE_READONLY | PAGE_READWRITE)))
        return STATUS_INVALID_PARAMETER_8_;
    if ((allocation & ~0x00800000u) != SEC_COMMIT_)
        return STATUS_INVALID_PARAMETER_9_;
    if (!file->SectionObjectPointer)
        return STATUS_INVALID_FILE_FOR_SECTION_;
    LARGE_INTEGER size = {};
    NTSTATUS status = FsRtlGetFileSize(file, &size);
    if (NT_SUCCESS(status) && !size.QuadPart)
        status = STATUS_END_OF_FILE_;
    PVOID section = nullptr;
    if (NT_SUCCESS(status))
        status = MmCreateSection(&section, access, attributes, &size, protect, allocation, nullptr, file);
    if (!NT_SUCCESS(status))
        return status;
    HANDLE h;
    status = ObOpenObjectByPointer(section, attributes ? attributes->Attributes & OBJ_KERNEL_HANDLE : 0, nullptr, access,
                                   MmSectionType, KernelMode, &h);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(section);
        return status;
    }
    *handle = h;
    *object = section;
    if (file_size)
        *file_size = size;
    return STATUS_SUCCESS;
}

static volatile ULONG64 g_system_disk_read_bytes;
static volatile ULONG64 g_system_disk_write_bytes;

void NTAPI FsRtlUpdateDiskCounters(ULONG64 read, ULONG64 written)
{
#ifdef __x86_64__
  PKPRCB prcb = KeGetCurrentPrcb();
  if (read)
    __atomic_add_fetch((volatile ULONG64 *)((PUCHAR)prcb + 0x8F80), read,
                       __ATOMIC_RELAXED);
  if (written)
    __atomic_add_fetch((volatile ULONG64 *)((PUCHAR)prcb + 0x8F88), written,
                       __ATOMIC_RELAXED);
#endif
  if (read)
    __atomic_add_fetch(&g_system_disk_read_bytes, read, __ATOMIC_RELAXED);
  if (written)
    __atomic_add_fetch(&g_system_disk_write_bytes, written, __ATOMIC_RELAXED);
}

void NTAPI PsUpdateDiskCounters(PEPROCESS process, ULONG64 read,
                                ULONG64 written, ULONG reads, ULONG writes,
                                ULONG flushes)
{
  if (!process)
    return;

  if (reads)
    __atomic_add_fetch(&process->IoCounts[0], (LONG64)reads, __ATOMIC_RELAXED);
  if (writes)
    __atomic_add_fetch(&process->IoCounts[1], (LONG64)writes, __ATOMIC_RELAXED);
  if (flushes)
    __atomic_add_fetch(&process->IoCounts[2], (LONG64)flushes,
                       __ATOMIC_RELAXED);
  if (read)
    __atomic_add_fetch(&process->IoCounts[3], (LONG64)read, __ATOMIC_RELAXED);
  if (written)
    __atomic_add_fetch(&process->IoCounts[4], (LONG64)written,
                       __ATOMIC_RELAXED);
}

#define DEDUP_TAG KI_TAG('F', 's', 'D', 'd')
#define DEDUP_MAGIC KI_TAG('D', 'd', 'C', 'l')
#define DEDUP_RING_CAPACITY 32

typedef struct _DEDUP_CHANGE_RECORD {
  ULONG64 Offset;
  ULONG64 Length;
  ULONG64 Timestamp;
  PVOID FileId;
  GUID Volume;
  BOOLEAN OverwriteOrFree;
} DEDUP_CHANGE_RECORD;

typedef struct _DEDUP_CHANGE_CONTEXT {
  ULONG Magic;
  ULONG Flags;
  LIST_ENTRY Links;
  KSPIN_LOCK Lock;
  GUID Volume;
  ULONG WriteCount;
  ULONG OverwriteCount;
  ULONG64 TotalBytes;
  ULONG Head;
  ULONG Count;
  DEDUP_CHANGE_RECORD *Ring;
} DEDUP_CHANGE_CONTEXT;

static KSPIN_LOCK g_dedup_lock;
static LIST_ENTRY g_dedup_list = {&g_dedup_list, &g_dedup_list};

NTSTATUS NTAPI FsRtlDedupChangeInit(PVOID *handle, ULONG a, ULONG b,
                                    BOOLEAN c, PVOID d)
{
  (void)a;
  (void)b;
  (void)c;
  if (!handle)
    return STATUS_INVALID_PARAMETER;

  *handle = nullptr;
  UNICODE_STRING path = RTL_CONSTANT_STRING(
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\DedupChange"
  );
  UNICODE_STRING value = RTL_CONSTANT_STRING(L"Enabled");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &path,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  HANDLE key;
  if (NT_SUCCESS(ZwOpenKey(&key, 0x20019, &oa))) {
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    ULONG got;
    PKEY_VALUE_PARTIAL_INFORMATION info =
      (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    NTSTATUS status = ZwQueryValueKey(key, &value, KeyValuePartialInformation,
                                      buffer, sizeof(buffer), &got);
    ZwClose(key);
    if (NT_SUCCESS(status) && info->DataLength >= sizeof(ULONG) &&
        !*(PULONG)info->Data) {
      return STATUS_UNSUCCESSFUL;
    }
  }

  DEDUP_CHANGE_CONTEXT *ctx =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), DEDUP_TAG);
  if (!ctx)
    return STATUS_INSUFFICIENT_RESOURCES;

  ctx->Ring = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, DEDUP_RING_CAPACITY * sizeof(DEDUP_CHANGE_RECORD),
    DEDUP_TAG
  );
  if (!ctx->Ring) {
    ExFreePoolWithTag(ctx, DEDUP_TAG);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ctx->Magic = DEDUP_MAGIC;
  ctx->Flags = a;
  KeInitializeSpinLock(&ctx->Lock);
  if (d)
    ctx->Volume = *(const GUID *)d;

  KIRQL irql;
  KeAcquireSpinLock(&g_dedup_lock, &irql);
  InsertTailList(&g_dedup_list, &ctx->Links);
  KeReleaseSpinLock(&g_dedup_lock, irql);

  *handle = ctx;
  return STATUS_SUCCESS;
}

void NTAPI FsRtlDedupChangeUninit(PVOID handle, const GUID *volume,
                                  PVOID context)
{
  (void)context;
  DEDUP_CHANGE_CONTEXT *target = nullptr;
  KIRQL irql;

  KeAcquireSpinLock(&g_dedup_lock, &irql);

  if (handle) {
    DEDUP_CHANGE_CONTEXT *ctx = handle;
    if (ctx->Magic == DEDUP_MAGIC) {
      RemoveEntryList(&ctx->Links);
      ctx->Magic = 0;
      target = ctx;
    }
  }
  else if (volume) {
    for (PLIST_ENTRY l = g_dedup_list.Flink; l != &g_dedup_list;
         l = l->Flink) {
      DEDUP_CHANGE_CONTEXT *ctx =
        CONTAINING_RECORD(l, DEDUP_CHANGE_CONTEXT, Links);
      if (memcmp(&ctx->Volume, volume, sizeof(GUID)) == 0) {
        RemoveEntryList(&ctx->Links);
        ctx->Magic = 0;
        target = ctx;
        break;
      }
    }
  }

  KeReleaseSpinLock(&g_dedup_lock, irql);

  if (target) {
    if (target->Ring)
      ExFreePoolWithTag(target->Ring, DEDUP_TAG);
    ExFreePoolWithTag(target, DEDUP_TAG);
  }
}

static NTSTATUS dedup_record_change(PVOID handle, ULONG64 offset,
                                    ULONG64 length, PVOID file_id,
                                    const GUID *volume, BOOLEAN overwrite)
{
  if (!handle)
    return STATUS_INVALID_PARAMETER;

  DEDUP_CHANGE_CONTEXT *ctx = handle;
  if (ctx->Magic != DEDUP_MAGIC)
    return STATUS_INVALID_PARAMETER;

  if (!length)
    return STATUS_SUCCESS;

  KIRQL irql;
  KeAcquireSpinLock(&ctx->Lock, &irql);

  DEDUP_CHANGE_RECORD *rec = &ctx->Ring[ctx->Head];
  rec->Offset = offset;
  rec->Length = length;
  rec->Timestamp = KeQueryInterruptTime();
  rec->FileId = file_id;
  if (volume)
    rec->Volume = *volume;
  else
    rec->Volume = ctx->Volume;
  rec->OverwriteOrFree = overwrite;

  ctx->Head = (ctx->Head + 1u) % DEDUP_RING_CAPACITY;
  if (ctx->Count < DEDUP_RING_CAPACITY)
    ctx->Count++;

  if (overwrite)
    ctx->OverwriteCount++;
  else
    ctx->WriteCount++;

  ctx->TotalBytes += length;
  KeReleaseSpinLock(&ctx->Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlDedupChangeLogWrite(PVOID handle, ULONG64 offset,
                                        ULONG length, PVOID file_id,
                                        const GUID *volume)
{
  return dedup_record_change(handle, offset, length, file_id, volume, FALSE);
}

NTSTATUS NTAPI FsRtlDedupChangeLogOverwriteOrFree(PVOID handle, ULONG64 offset,
                                                  ULONG64 length,
                                                  const GUID *volume)
{
  return dedup_record_change(handle, offset, length, nullptr, volume, TRUE);
}

NTSTATUS NTAPI FsRtlOplockFsctrlEx(PVOID oplock, PIRP irp, ULONG open_count,
                                   ULONG flags);
NTSTATUS NTAPI FsRtlOplockBreakToNoneEx(PVOID oplock, PIRP irp, ULONG flags,
                                        PVOID context, PVOID wait_routine,
                                        PVOID prepost_routine);
NTSTATUS NTAPI FsRtlOplockBreakH(PVOID oplock, PIRP irp, ULONG flags,
                                 PVOID context, PVOID wait_routine,
                                 PVOID prepost_routine);
NTSTATUS NTAPI FsRtlCheckOplockEx2(PVOID oplock, PIRP irp, ULONG flags,
                                   ULONG flags2, PVOID context,
                                   PVOID wait_routine, PVOID prepost_routine,
                                   ULONG64 timeout, PVOID notify_context,
                                   PVOID notify_routine);

NTSTATUS NTAPI FsRtlUpperOplockFsctrl(PVOID oplock, PIRP irp, ULONG open_count,
                                      ULONG flags)
{
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  ULONG upper = ((flags & 6) << 12) | ((flags & 1) << 12);
  if (stack->MajorFunction == IRP_MJ_CREATE) {
    ULONG options = stack->Parameters.Create.Options;
    if (((options & 0x100000) && !(upper & 0x4000)) ||
        ((options & 0x10000) && !(upper & 0x2000))) {
      return (NTSTATUS)0xC00000E2L;
    }
  }
  return FsRtlOplockFsctrlEx(oplock, irp, open_count, upper);
}

NTSTATUS NTAPI FsRtlCheckUpperOplock(PVOID oplock, ULONG new_state,
                                     PVOID context, PVOID wait_routine,
                                     PVOID prepost_routine, ULONG flags)
{
  if (!oplock || !*(PVOID *)oplock)
    return STATUS_SUCCESS;

  if (new_state == 0 || !(new_state & 1u)) {
    return FsRtlOplockBreakToNoneEx(oplock, nullptr, flags, context,
                                    wait_routine, prepost_routine);
  }

  if (!(new_state & 2u)) {
    return FsRtlOplockBreakH(oplock, nullptr, flags, context, wait_routine,
                             prepost_routine);
  }

  if (!(new_state & 4u)) {
    return FsRtlCheckOplockEx2(oplock, nullptr, flags, 0, context,
                               wait_routine, prepost_routine, 0, nullptr,
                               nullptr);
  }

  return STATUS_SUCCESS;
}

#define FSRTL_POOL_TAG_ KI_TAG('F', 'S', 'r', 't')
#define FSRTL_RES_TAG_ KI_TAG('F', 'S', 'r', 'e')
#define FSRTL_FNAME_TAG_ KI_TAG('F', 's', 'F', 'n')
#define FSRTL_FNAME_MAGIC_ KI_TAG('F', 'N', 'a', 'm')
#define FSRTL_RESOURCE_POOL_SIZE_ 16u
#define FSCTL_GET_DIRECT_IMAGE_ORIGINAL_BASE_ 0x000903A4u
#define IMAGE_FILE_MACHINE_I386_FS_ 0x014Cu
#define IMAGE_FILE_MACHINE_ARMNT_FS_ 0x01C4u

PVOID NTAPI ExAllocatePoolWithQuotaTag(POOL_TYPE type, SIZE_T size, ULONG tag);
USHORT NTAPI PsWow64GetProcessMachine(PEPROCESS process);

PVOID NTAPI FsRtlAllocatePoolWithTag(POOL_TYPE type, ULONG bytes, ULONG tag)
{
  PVOID ptr = ExAllocatePoolWithTag(type, bytes, tag);
  if (!ptr)
    ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
  return ptr;
}

PVOID NTAPI FsRtlAllocatePool(POOL_TYPE type, ULONG bytes)
{
  return FsRtlAllocatePoolWithTag(type, bytes, FSRTL_POOL_TAG_);
}

PVOID NTAPI FsRtlAllocatePoolWithQuotaTag(POOL_TYPE type, ULONG bytes,
                                          ULONG tag)
{
  PVOID ptr = ExAllocatePoolWithQuotaTag(type, bytes, tag);
  if (!ptr)
    ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
  return ptr;
}

PVOID NTAPI FsRtlAllocatePoolWithQuota(POOL_TYPE type, ULONG bytes)
{
  return FsRtlAllocatePoolWithQuotaTag(type, bytes, FSRTL_POOL_TAG_);
}

static PERESOURCE volatile g_fsrtl_resources;
static volatile ULONG g_fsrtl_resource_next;

PERESOURCE NTAPI FsRtlAllocateResource(void)
{
  PERESOURCE pool = __atomic_load_n(&g_fsrtl_resources, __ATOMIC_ACQUIRE);
  if (!pool) {
    PERESOURCE fresh = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, FSRTL_RESOURCE_POOL_SIZE_ * sizeof(ERESOURCE),
      FSRTL_RES_TAG_);
    if (!fresh)
      ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);

    for (ULONG i = 0; i < FSRTL_RESOURCE_POOL_SIZE_; i++)
      ExInitializeResourceLite(&fresh[i]);

    PERESOURCE expected = nullptr;
    if (__atomic_compare_exchange_n(&g_fsrtl_resources, &expected, fresh,
                                    FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
      pool = fresh;
    }
    else {
      for (ULONG i = 0; i < FSRTL_RESOURCE_POOL_SIZE_; i++)
        ExDeleteResourceLite(&fresh[i]);
      ExFreePoolWithTag(fresh, FSRTL_RES_TAG_);
      pool = expected;
    }
  }

  ULONG idx = __atomic_fetch_add(&g_fsrtl_resource_next, 1, __ATOMIC_RELAXED);
  return &pool[idx & (FSRTL_RESOURCE_POOL_SIZE_ - 1u)];
}

PLIST_ENTRY NTAPI FsRtlGetCurrentProcessLoaderList(void)
{
  PEPROCESS process = PsCurrentProcess();
  if (!process)
    return nullptr;

  PPEB peb = process->Peb;
  if (!peb)
    return nullptr;

  PPEB_LDR_DATA ldr = nullptr;
  if (!NT_SUCCESS(KiCopyFromUser(&ldr, &peb->Ldr, sizeof(ldr))) || !ldr)
    return nullptr;

  return &ldr->InLoadOrderModuleList;
}

NTSTATUS NTAPI FsRtlGetDirectImageOriginalBase(PFILE_OBJECT file,
                                               PULONGLONG original_base)
{
  if (!file || !original_base)
    return STATUS_INVALID_PARAMETER;

  *original_base = 0;
  PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
  if (!device)
    return STATUS_INVALID_DEVICE_REQUEST;

  PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
  if (!irp)
    return STATUS_INSUFFICIENT_RESOURCES;

  KEVENT done;
  IO_STATUS_BLOCK iosb = {};
  KeInitializeEvent(&done, NotificationEvent, FALSE);

  irp->RequestorMode = KernelMode;
  irp->AssociatedIrp.SystemBuffer = original_base;
  irp->UserIosb = &iosb;
  irp->UserEvent = &done;
  irp->Tail.Overlay.Thread = PsGetCurrentThread();
  irp->Tail.Overlay.OriginalFileObject = file;

  PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
  stack->MajorFunction = IRP_MJ_FILE_SYSTEM_CONTROL;
  stack->MinorFunction = 0;
  stack->FileObject = file;
  stack->Parameters.DeviceIoControl.OutputBufferLength = sizeof(ULONG64);
  stack->Parameters.DeviceIoControl.InputBufferLength = 0;
  stack->Parameters.DeviceIoControl.IoControlCode =
    FSCTL_GET_DIRECT_IMAGE_ORIGINAL_BASE_;

  NTSTATUS status = IofCallDriver(device, irp);
  if (status == STATUS_PENDING) {
    KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
    status = iosb.Status;
  }

  IoFreeIrp(irp);
  return status;
}

typedef struct _FSRTL_NAME_INFO_BLOCK {
  ULONG Magic;
  ULONG Flags;
  WCHAR Buffer[];
} FSRTL_NAME_INFO_BLOCK;

NTSTATUS NTAPI FsRtlGetFileNameInformation(PFILE_OBJECT file, ULONG options,
                                           PUNICODE_STRING name_out,
                                           PVOID *name_info)
{
  if (!file || !name_out || !name_info)
    return STATUS_INVALID_PARAMETER;

  *name_info = nullptr;
  name_out->Length = 0;
  name_out->MaximumLength = 0;
  name_out->Buffer = nullptr;

  UCHAR dev_raw[512];
  UNICODE_STRING dev_name = {};
  ULONG got = 0;
  if (file->DeviceObject &&
      NT_SUCCESS(ObQueryNameString(file->DeviceObject,
                                   (POBJECT_NAME_INFORMATION)dev_raw,
                                   sizeof(dev_raw), &got))) {
    dev_name = ((POBJECT_NAME_INFORMATION)dev_raw)->Name;
  }

  ULONG dev_len = dev_name.Buffer ? dev_name.Length : 0;
  ULONG file_len = file->FileName.Buffer ? file->FileName.Length : 0;
  ULONG total = dev_len + file_len;
  if (total > 0xFFF0u)
    return STATUS_NAME_TOO_LONG;

  FSRTL_NAME_INFO_BLOCK *block = ExAllocatePool2(
    POOL_FLAG_PAGED, sizeof(*block) + total + sizeof(WCHAR), FSRTL_FNAME_TAG_);
  if (!block)
    return STATUS_INSUFFICIENT_RESOURCES;

  block->Magic = FSRTL_FNAME_MAGIC_;
  block->Flags = options;
  PUCHAR dst = (PUCHAR)block->Buffer;
  if (dev_len) {
    memcpy(dst, dev_name.Buffer, dev_len);
    dst += dev_len;
  }
  if (file_len) {
    memcpy(dst, file->FileName.Buffer, file_len);
    dst += file_len;
  }
  *(PWCHAR)dst = 0;

  name_out->Buffer = block->Buffer;
  name_out->Length = (USHORT)total;
  name_out->MaximumLength = (USHORT)(total + sizeof(WCHAR));
  *name_info = block;
  return STATUS_SUCCESS;
}

void NTAPI FsRtlReleaseFileNameInformation(PVOID name_info)
{
  if (!name_info)
    return;

  FSRTL_NAME_INFO_BLOCK *block = name_info;
  if (block->Magic != FSRTL_FNAME_MAGIC_)
    return;

  block->Magic = 0;
  ExFreePoolWithTag(block, FSRTL_FNAME_TAG_);
}

BOOLEAN NTAPI FsRtlIs32BitProcess(PEPROCESS process)
{
  if (!process)
    return FALSE;

  USHORT machine = PsWow64GetProcessMachine(process);
  return machine == IMAGE_FILE_MACHINE_I386_FS_ ||
         machine == IMAGE_FILE_MACHINE_ARMNT_FS_;
}

static NTSTATUS register_unc_common(PHANDLE handle, PCUNICODE_STRING name,
                                    PDEVICE_OBJECT device, BOOLEAN need_device)
{
  if (!handle)
    return STATUS_INVALID_PARAMETER;

  *handle = (HANDLE)(LONG_PTR)-1;
  if (!name || !name->Buffer || !name->Length || !name->MaximumLength)
    return STATUS_INVALID_PARAMETER;
  if (need_device && !device)
    return STATUS_INVALID_PARAMETER;

  UNICODE_STRING mup = RTL_CONSTANT_STRING(L"\\Device\\Mup");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &mup,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);
  IO_STATUS_BLOCK iosb = {};
  HANDLE h = nullptr;
  NTSTATUS status = ZwCreateFile(&h, GENERIC_WRITE, &oa, &iosb, nullptr,
                                 FILE_ATTRIBUTE_NORMAL, FILE_SHARE_WRITE,
                                 FILE_OPEN, 0, nullptr, 0);
  if (!NT_SUCCESS(status))
    return status;

  ZwClose(h);
  return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI FsRtlRegisterUncProvider(PHANDLE handle,
                                        PCUNICODE_STRING device_name,
                                        BOOLEAN mailslots_supported)
{
  (void)mailslots_supported;
  return register_unc_common(handle, device_name, nullptr, FALSE);
}

NTSTATUS NTAPI FsRtlRegisterUncProviderEx(PHANDLE handle,
                                          PCUNICODE_STRING device_name,
                                          PDEVICE_OBJECT device, ULONG flags)
{
  (void)flags;
  return register_unc_common(handle, device_name, device, TRUE);
}
