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

NTSTATUS NTAPI MmCreateSection(PVOID *out, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PLARGE_INTEGER size,
                               ULONG protect, ULONG allocation, HANDLE file_handle, PFILE_OBJECT file);
NTSTATUS NTAPI ZwUpdateWnfStateData(const ULONG64 *name, const VOID *buffer, ULONG length, const GUID *type,
                                    const VOID *scope, ULONG change_stamp, ULONG check_stamp);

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

/* mime's paging file belongs to the host, so no file object of the guest's file systems is one. */
BOOLEAN NTAPI FsRtlIsSystemPagingFile(PFILE_OBJECT file)
{
    return FALSE;
}

/* a range of physical pages a mapping still holds after its file let go of them; mime's file systems keep none. */
BOOLEAN NTAPI FsRtlIsExtentDangling(ULONG64 page, ULONG64 count)
{
    return FALSE;
}

/* the filter manager's table of routines, given once it loads. */
#define MIME_FLTMGR_MAGIC 0x544C464D454D494DULL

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
    return calls->PreIrp(device, irp, post_ctx, complete);
}

void FsRtlFltPostIrp(PDEVICE_OBJECT device, PIRP irp, PVOID post_ctx)
{
    if (!post_ctx)
        return;
    const MIME_FLTMGR_CALLS *calls = __atomic_load_n(&g_fltmgr_calls, __ATOMIC_ACQUIRE);
    if (calls && calls->Magic == MIME_FLTMGR_MAGIC && calls->PostIrp)
        calls->PostIrp(device, irp, post_ctx);
}

NTSTATUS FsRtlFltPreSectionSync(PFILE_OBJECT file, ULONG sync_type, ULONG protect,
                                ULONG alloc_attrs, PVOID *post_ctx, BOOLEAN *complete)
{
    *post_ctx = nullptr;
    *complete = FALSE;
    const MIME_FLTMGR_CALLS *calls = __atomic_load_n(&g_fltmgr_calls, __ATOMIC_ACQUIRE);
    if (!calls || calls->Magic != MIME_FLTMGR_MAGIC || !calls->PreSectionSync)
        return STATUS_SUCCESS;
    return calls->PreSectionSync(file, sync_type, protect, alloc_attrs, post_ctx, complete);
}

void FsRtlFltPostSectionSync(PFILE_OBJECT file, NTSTATUS status, PVOID post_ctx)
{
    if (!post_ctx)
        return;
    const MIME_FLTMGR_CALLS *calls = __atomic_load_n(&g_fltmgr_calls, __ATOMIC_ACQUIRE);
    if (calls && calls->Magic == MIME_FLTMGR_MAGIC && calls->PostSectionSync)
        calls->PostSectionSync(file, status, post_ctx);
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

/* a lost delayed write is worth an event in the system log; the cache's own writes report theirs. */
NTSTATUS NTAPI FsRtlLogCcFlushError(PUNICODE_STRING name, PDEVICE_OBJECT device, PSECTION_OBJECT_POINTERS pointers,
                                    NTSTATUS error, ULONG flags)
{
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

/* the bytes a file system moved for the processor's and the process's disk counters, which mime does not keep. */
void NTAPI FsRtlUpdateDiskCounters(ULONG64 read, ULONG64 written)
{
}

void NTAPI PsUpdateDiskCounters(PEPROCESS process, ULONG64 read, ULONG64 written, ULONG reads, ULONG writes,
                                ULONG flushes)
{
}

/*
 * the change log of data deduplication. it is on unless the DedupChange key turns it off, and what it logs are
 * events of its provider, which no session of mime enables.
 */
NTSTATUS NTAPI FsRtlDedupChangeInit(PVOID *handle, ULONG a, ULONG b, BOOLEAN c, PVOID d)
{
    *handle = nullptr;
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\DedupChange");
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"Enabled");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE key;
    if (NT_SUCCESS(ZwOpenKey(&key, 0x20019 /* KEY_READ */, &oa))) {
        UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
        ULONG got;
        PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
        NTSTATUS status = ZwQueryValueKey(key, &value, KeyValuePartialInformation, buffer, sizeof(buffer), &got);
        ZwClose(key);
        if (NT_SUCCESS(status) && info->DataLength >= sizeof(ULONG) && !*(PULONG)info->Data)
            return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

void NTAPI FsRtlDedupChangeUninit(PVOID handle, const GUID *volume, PVOID context)
{
}

NTSTATUS NTAPI FsRtlDedupChangeLogWrite(PVOID handle, ULONG64 offset, ULONG length, PVOID file_id, const GUID *volume)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlDedupChangeLogOverwriteOrFree(PVOID handle, ULONG64 offset, ULONG64 length, const GUID *volume)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlOplockFsctrlEx(PVOID oplock, PIRP irp, ULONG open_count, ULONG flags);

/*
 * the oplocks a filter above the file system keeps for its own streams: the same requests and checks with the
 * filter's flags, and mime grants no oplock to break.
 */
NTSTATUS NTAPI FsRtlUpperOplockFsctrl(PVOID oplock, PIRP irp, ULONG open_count, ULONG flags)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    ULONG upper = ((flags & 6) << 12) | ((flags & 1) << 12);
    if (stack->MajorFunction == IRP_MJ_CREATE) {
        ULONG options = stack->Parameters.Create.Options;
        if (((options & 0x100000) && !(upper & 0x4000)) || ((options & 0x10000) && !(upper & 0x2000)))
            return (NTSTATUS)0xC00000E2L; /* STATUS_OPLOCK_NOT_GRANTED. */
    }
    return FsRtlOplockFsctrlEx(oplock, irp, open_count, upper);
}

NTSTATUS NTAPI FsRtlCheckUpperOplock(PVOID oplock, ULONG new_state, PVOID context, PVOID wait_routine,
                                     PVOID prepost_routine, ULONG flags)
{
    return STATUS_SUCCESS;
}
