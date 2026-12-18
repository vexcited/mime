#include "fsrtl.h"

/* the volume, size and synchronization helpers of the run time library that file systems call. */
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define STATUS_INVALID_PARAMETER_2_ ((NTSTATUS)0xC00000F0L)
#define STATUS_INVALID_PARAMETER_3_ ((NTSTATUS)0xC00000F1L)
#define STATUS_INVALID_PARAMETER_4_ ((NTSTATUS)0xC00000F2L)
#define STATUS_FILE_IS_A_DIRECTORY_ ((NTSTATUS)0xC00000BAL)
#define STATUS_UNSUCCESSFUL_ ((NTSTATUS)0xC0000001L)
#define STATUS_BAD_SECTOR_SIZE ((NTSTATUS)0xC00000CBL)
#define SL_OVERRIDE_VERIFY_VOLUME_ 0x02
#define IOCTL_DISK_GET_DRIVE_GEOMETRY 0x70000
#define IOCTL_DISK_GET_PARTITION_INFO_EX 0x70048
#define IOCTL_STORAGE_QUERY_PROPERTY 0x2D1400
#define IOCTL_MOUNTDEV_QUERY_STABLE_GUID 0x4D0018

NTSTATUS NTAPI IoVolumeDeviceToGuid(PDEVICE_OBJECT device, GUID *guid);
BOOLEAN NTAPI IoSetThreadHardErrorMode(BOOLEAN enable);
PDEVICE_OBJECT NTAPI IoGetBaseFileSystemDeviceObject(PFILE_OBJECT file);
NTSTATUS CcChangeBackingFileObject(PFILE_OBJECT current, PFILE_OBJECT replacement);

NTSTATUS NTAPI FsRtlIssueDeviceIoControl(PDEVICE_OBJECT device, ULONG code, UCHAR flags, PVOID in, ULONG in_size,
                                         PVOID out, ULONG out_size, PULONG_PTR information)
{
    KEVENT done;
    IO_STATUS_BLOCK iosb = {};
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    PIRP irp = IoBuildDeviceIoControlRequest(code, device, in, in_size, out, out_size, FALSE, &done, &iosb);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    IoGetNextIrpStackLocation(irp)->Flags |= flags;
    NTSTATUS status = IofCallDriver(device, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
        status = iosb.Status;
    }
    if (NT_SUCCESS(status) && information)
        *information = iosb.Information;
    return status;
}

/* the stable guid of the volume, or the guid the mount manager knows it by. */
NTSTATUS NTAPI FsRtlVolumeDeviceToCorrelationId(PDEVICE_OBJECT volume, GUID *id)
{
    GUID guid = {};
    NTSTATUS status = FsRtlIssueDeviceIoControl(volume, IOCTL_MOUNTDEV_QUERY_STABLE_GUID, 0, nullptr, 0, &guid,
                                                sizeof(guid), nullptr);
    if (!NT_SUCCESS(status))
        return IoVolumeDeviceToGuid(volume, id);
    *id = guid;
    return status;
}

typedef struct {
    ULONG PropertyId;
    ULONG QueryType;
    UCHAR AdditionalParameters[4];
} STORAGE_PROPERTY_QUERY_;

/* a storage property of at least the given size, whose header says the whole of it came back. */
static BOOLEAN property(PDEVICE_OBJECT device, ULONG id, PVOID out, ULONG size, BOOLEAN exact)
{
    STORAGE_PROPERTY_QUERY_ query = {id, 0};
    ULONG_PTR got = 0;
    memset(out, 0, size);
    NTSTATUS status = FsRtlIssueDeviceIoControl(device, IOCTL_STORAGE_QUERY_PROPERTY, SL_OVERRIDE_VERIFY_VOLUME_,
                                                &query, sizeof(query), out, size, &got);
    if (!NT_SUCCESS(status))
        return FALSE;
    PULONG header = out;
    return exact ? got == size : got >= size && header[0] >= size && header[1] >= got;
}

typedef struct {
    ULONG LogicalBytesPerSector;
    ULONG PhysicalBytesPerSectorForAtomicity;
    ULONG PhysicalBytesPerSectorForPerformance;
    ULONG FileSystemEffectivePhysicalBytesPerSectorForAtomicity;
    ULONG Flags;
    ULONG ByteOffsetForSectorAlignment;
    ULONG ByteOffsetForPartitionAlignment;
} FILE_FS_SECTOR_SIZE_INFORMATION_;

#define SSINFO_FLAGS_ALIGNED_DEVICE 0x01
#define SSINFO_FLAGS_PARTITION_ALIGNED_ON_DEVICE 0x02
#define SSINFO_FLAGS_NO_SEEK_PENALTY 0x04
#define SSINFO_FLAGS_TRIM_ENABLED 0x08
#define SSINFO_FLAGS_BYTE_ADDRESSABLE 0x10
#define SSINFO_OFFSET_UNKNOWN 0xFFFFFFFF

/*
 * the sector sizes of a volume from its disk: the geometry's sector, the access alignment when it agrees with it,
 * the alignment of the partition, whether seeking costs, trim and byte addressing.
 */
NTSTATUS NTAPI FsRtlGetSectorSizeInformation(PDEVICE_OBJECT device, FILE_FS_SECTOR_SIZE_INFORMATION_ *info)
{
    memset(info, 0, sizeof(*info));
    ULONG geometry[6] = {};
    NTSTATUS status = FsRtlIssueDeviceIoControl(device, IOCTL_DISK_GET_DRIVE_GEOMETRY, 0, nullptr, 0, geometry,
                                                sizeof(geometry), nullptr);
    if (!NT_SUCCESS(status))
        return status;
    ULONG logical = geometry[5];
    if (!logical || (logical & (logical - 1)))
        return STATUS_BAD_SECTOR_SIZE;
    ULONG alignment[7];
    ULONG physical = logical, offset = SSINFO_OFFSET_UNKNOWN;
    if (property(device, 6 /* StorageAccessAlignmentProperty */, alignment, sizeof(alignment), FALSE) &&
        alignment[4] == logical && alignment[5] >= logical && !(alignment[5] & (alignment[5] - 1)) &&
        !(alignment[5] % logical) && !(alignment[6] % logical)) {
        physical = alignment[5];
        offset = alignment[6];
    }
    info->LogicalBytesPerSector = logical;
    info->PhysicalBytesPerSectorForAtomicity = physical;
    info->PhysicalBytesPerSectorForPerformance = physical;
    info->FileSystemEffectivePhysicalBytesPerSectorForAtomicity = logical;
    info->Flags = SSINFO_FLAGS_ALIGNED_DEVICE | SSINFO_FLAGS_PARTITION_ALIGNED_ON_DEVICE;
    info->ByteOffsetForSectorAlignment = offset;
    info->ByteOffsetForPartitionAlignment = SSINFO_OFFSET_UNKNOWN;
    if (offset != SSINFO_OFFSET_UNKNOWN) {
        ULONG misaligned = offset % physical;
        if (misaligned)
            info->Flags = SSINFO_FLAGS_PARTITION_ALIGNED_ON_DEVICE;
        UCHAR partition[0x90];
        if (NT_SUCCESS(FsRtlIssueDeviceIoControl(device, IOCTL_DISK_GET_PARTITION_INFO_EX, SL_OVERRIDE_VERIFY_VOLUME_,
                                                 nullptr, 0, partition, sizeof(partition), nullptr))) {
            ULONG start = (ULONG)(*(PULONGLONG)(partition + 8) % physical);
            info->ByteOffsetForPartitionAlignment = start;
            if ((physical - start) % physical != misaligned)
                info->Flags &= ~SSINFO_FLAGS_PARTITION_ALIGNED_ON_DEVICE;
        }
    }
    UCHAR answer[16];
    if (property(device, 7 /* StorageDeviceSeekPenaltyProperty */, answer, 12, FALSE) && !answer[8])
        info->Flags |= SSINFO_FLAGS_NO_SEEK_PENALTY;
    if (property(device, 8 /* StorageDeviceTrimProperty */, answer, 12, FALSE) && answer[8])
        info->Flags |= SSINFO_FLAGS_TRIM_ENABLED;
    if (property(device, 55 /* StorageDeviceAttributesProperty */, answer, 16, TRUE) && (answer[8] & 1))
        info->Flags |= SSINFO_FLAGS_BYTE_ADDRESSABLE;
    return STATUS_SUCCESS;
}

static const GUID volume_events[] = {
    {0xd16a55e8, 0x1059, 0x11d2, {0x8f, 0xfd, 0x00, 0xa0, 0xc9, 0xa0, 0x6d, 0x32}}, /* 1 dismount. */
    {0xe3c5b178, 0x105d, 0x11d2, {0x8f, 0xfd, 0x00, 0xa0, 0xc9, 0xa0, 0x6d, 0x32}}, /* 2 dismount failed. */
    {0x50708874, 0xc9af, 0x11d1, {0x8f, 0xef, 0x00, 0xa0, 0xc9, 0xa0, 0x6d, 0x32}}, /* 3 lock. */
    {0xae2eed10, 0x0ba8, 0x11d2, {0x8f, 0xfb, 0x00, 0xa0, 0xc9, 0xa0, 0x6d, 0x32}}, /* 4 lock failed. */
    {0x9a8c3d68, 0xd0cb, 0x11d1, {0x8f, 0xef, 0x00, 0xa0, 0xc9, 0xa0, 0x6d, 0x32}}, /* 5 unlock. */
    {0xb5804878, 0x1a96, 0x11d2, {0x8f, 0xfd, 0x00, 0xa0, 0xc9, 0xa0, 0x6d, 0x32}}, /* 6 mount. */
    {0x799a0960, 0x0a0b, 0x4e03, {0xad, 0x88, 0x2f, 0xa7, 0xc6, 0xce, 0x74, 0x8a}}, /* 7 need chkdsk. */
    {0xf3bfff82, 0xf3de, 0x48d2, {0xaf, 0x95, 0x45, 0x7f, 0x80, 0xb7, 0x63, 0xf2}}, /* 8 worm near full. */
    {0x873113ca, 0x1486, 0x4508, {0x82, 0xac, 0xc3, 0xb2, 0xe5, 0x29, 0x7a, 0xaa}}, /* 9 wearing out. */
    {0x411ad84f, 0x433e, 0x4dc2, {0xa5, 0xae, 0x4a, 0x2d, 0x1a, 0x2d, 0xe6, 0x54}}, /* 10 force closed. */
    {0x3ab9a0d2, 0xef80, 0x45cf, {0x8c, 0xdc, 0xcb, 0xe0, 0x2a, 0x21, 0x29, 0x06}}, /* 11 make compatible. */
    {0xc79eb16e, 0x0dac, 0x4e7a, {0xa8, 0x6c, 0xb2, 0x5c, 0xee, 0xaa, 0x88, 0xf6}}, /* 12 preparing eject. */
    {0x3a1625be, 0xad03, 0x49f1, {0x8e, 0xf8, 0x6b, 0xba, 0xc1, 0x82, 0xd1, 0xfd}}, /* 13 change size. */
    {0xa2e5fc86, 0xd5cd, 0x4038, {0xb2, 0xe3, 0x44, 0x45, 0x06, 0x5c, 0x23, 0x77}}, /* 14 background format. */
};

/* the volume tells whoever registered for its target device; dismount, lock and unlock before it goes on. */
NTSTATUS NTAPI FsRtlNotifyVolumeEventEx(PFILE_OBJECT file, ULONG code, PVOID notification)
{
    if (!code || code > RTL_NUMBER_OF(volume_events))
        return STATUS_INVALID_PARAMETER;
    PDEVICE_OBJECT volume = file->DeviceObject;
    if (!volume)
        return STATUS_INVALID_PARAMETER;
    *(GUID *)((PUCHAR)notification + 4) = volume_events[code - 1];
    return IopPnpReportVolumeEvent(volume, notification, code <= 5);
}

NTSTATUS NTAPI FsRtlNotifyVolumeEvent(PFILE_OBJECT file, ULONG code)
{
    struct {
        USHORT Version;
        USHORT Size;
        GUID Event;
        PFILE_OBJECT FileObject;
        LONG NameBufferOffset;
        UCHAR CustomDataBuffer[4];
    } n = {1, 0x24, {}, nullptr, -1, {}};
    return FsRtlNotifyVolumeEventEx(file, code, &n);
}

#define HEAT_TAG KI_TAG('F', 's', 'H', 't')

typedef struct _FSRTL_HEAT_VOLUME {
  LIST_ENTRY Links;
  ULONG VolumeId;
  PDEVICE_OBJECT Volume;
  volatile LONG64 ReadCount;
  volatile LONG64 WriteCount;
  volatile LONG64 CleanupCount;
  volatile LONG64 TierMoveCount;
  volatile LONG64 TierMoveBytes;
  ULONG LastFromTier;
  ULONG LastToTier;
  ULONG LastFlags;
} FSRTL_HEAT_VOLUME;

static KSPIN_LOCK g_heat_lock;
static LIST_ENTRY g_heat_volumes = {&g_heat_volumes, &g_heat_volumes};
static volatile LONG g_heat_next_id;

static FSRTL_HEAT_VOLUME *find_heat_volume_locked(ULONG id,
                                                  PDEVICE_OBJECT volume)
{
  for (PLIST_ENTRY l = g_heat_volumes.Flink; l != &g_heat_volumes;
       l = l->Flink) {
    FSRTL_HEAT_VOLUME *v = CONTAINING_RECORD(l, FSRTL_HEAT_VOLUME, Links);
    if ((id && v->VolumeId == id) || (volume && v->Volume == volume))
      return v;
  }

  return nullptr;
}

NTSTATUS NTAPI FsRtlHeatInit(PULONG context, PDEVICE_OBJECT volume,
                             PVOID parameter)
{
  (void)parameter;
  if (!context || !volume)
    return STATUS_INVALID_PARAMETER;

  FSRTL_HEAT_VOLUME *entry =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry), HEAT_TAG);
  if (!entry)
    return STATUS_INSUFFICIENT_RESOURCES;

  ULONG id = (ULONG)__atomic_add_fetch(&g_heat_next_id, 1, __ATOMIC_RELAXED);
  if (!id)
    id = (ULONG)__atomic_add_fetch(&g_heat_next_id, 1, __ATOMIC_RELAXED);

  entry->VolumeId = id;
  entry->Volume = volume;

  KIRQL irql;
  KeAcquireSpinLock(&g_heat_lock, &irql);
  InsertTailList(&g_heat_volumes, &entry->Links);
  KeReleaseSpinLock(&g_heat_lock, irql);

  context[0] = id;
  context[1] |= 7u;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlHeatUninit(PULONG context, PDEVICE_OBJECT volume)
{
  if (!context && !volume)
    return STATUS_INVALID_PARAMETER;

  ULONG id = context ? context[0] : 0;
  FSRTL_HEAT_VOLUME *found = nullptr;
  KIRQL irql;

  KeAcquireSpinLock(&g_heat_lock, &irql);
  found = find_heat_volume_locked(id, volume);
  if (found)
    RemoveEntryList(&found->Links);
  KeReleaseSpinLock(&g_heat_lock, irql);

  if (context) {
    context[0] = 0;
    context[1] &= ~7u;
  }

  if (found)
    ExFreePoolWithTag(found, HEAT_TAG);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlHeatLogIo(PULONG context, PIRP irp, PVOID range,
                              PVOID reserved, const GUID *activity)
{
  (void)range;
  (void)reserved;
  (void)activity;
  if (!irp)
    return STATUS_INVALID_PARAMETER_2_;

  UCHAR major = IoGetCurrentIrpStackLocation(irp)->MajorFunction;
  if (major != IRP_MJ_READ && major != IRP_MJ_WRITE && major != IRP_MJ_CLEANUP)
    return STATUS_INVALID_PARAMETER_2_;

  if (context && context[0] && (context[1] & 7u)) {
    KIRQL irql;
    KeAcquireSpinLock(&g_heat_lock, &irql);
    FSRTL_HEAT_VOLUME *v = find_heat_volume_locked(context[0], nullptr);
    if (v) {
      if (major == IRP_MJ_READ)
        __atomic_add_fetch(&v->ReadCount, 1, __ATOMIC_RELAXED);
      else if (major == IRP_MJ_WRITE)
        __atomic_add_fetch(&v->WriteCount, 1, __ATOMIC_RELAXED);
      else
        __atomic_add_fetch(&v->CleanupCount, 1, __ATOMIC_RELAXED);
    }
    KeReleaseSpinLock(&g_heat_lock, irql);
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlHeatLogTierMove(PULONG context, PVOID range, ULONGLONG size,
                                    ULONG from, ULONG to, ULONG flags,
                                    const GUID *activity)
{
  (void)activity;
  if (!context || !range)
    return STATUS_INVALID_PARAMETER;

  if (context[0] && (context[1] & 7u)) {
    KIRQL irql;
    KeAcquireSpinLock(&g_heat_lock, &irql);
    FSRTL_HEAT_VOLUME *v = find_heat_volume_locked(context[0], nullptr);
    if (v) {
      __atomic_add_fetch(&v->TierMoveCount, 1, __ATOMIC_RELAXED);
      __atomic_add_fetch(&v->TierMoveBytes, (LONG64)size, __ATOMIC_RELAXED);
      v->LastFromTier = from;
      v->LastToTier = to;
      v->LastFlags = flags;
    }
    KeReleaseSpinLock(&g_heat_lock, irql);
  }

  return STATUS_SUCCESS;
}

#ifndef __x86_64__
static volatile ULONG g_cc_fast_read_not_possible;
static volatile ULONG g_cc_fast_read_wait;
static volatile ULONG g_cc_fast_read_no_wait;
static volatile ULONG g_cc_fast_read_resource_miss;
static volatile ULONG g_cc_fast_mdl_read_wait;
#endif

void NTAPI FsRtlIncrementCcFastReadNotPossible(void)
{
#ifdef __x86_64__
  PKPRCB prcb = KeGetCurrentPrcb();
  __atomic_add_fetch((volatile ULONG *)((PUCHAR)prcb + 0x2D4C), 1,
                     __ATOMIC_RELAXED);
#else
  __atomic_add_fetch(&g_cc_fast_read_not_possible, 1, __ATOMIC_RELAXED);
#endif
}

void NTAPI FsRtlIncrementCcFastReadWait(void)
{
#ifdef __x86_64__
  PKPRCB prcb = KeGetCurrentPrcb();
  __atomic_add_fetch((volatile ULONG *)((PUCHAR)prcb + 0x2D48), 1,
                     __ATOMIC_RELAXED);
#else
  __atomic_add_fetch(&g_cc_fast_read_wait, 1, __ATOMIC_RELAXED);
#endif
}

void NTAPI FsRtlIncrementCcFastReadNoWait(void)
{
#ifdef __x86_64__
  PKPRCB prcb = KeGetCurrentPrcb();
  __atomic_add_fetch((volatile ULONG *)((PUCHAR)prcb + 0x2D44), 1,
                     __ATOMIC_RELAXED);
#else
  __atomic_add_fetch(&g_cc_fast_read_no_wait, 1, __ATOMIC_RELAXED);
#endif
}

void NTAPI FsRtlIncrementCcFastReadResourceMiss(void)
{
#ifdef __x86_64__
  PKPRCB prcb = KeGetCurrentPrcb();
  __atomic_add_fetch((volatile ULONG *)((PUCHAR)prcb + 0x8800), 1,
                     __ATOMIC_RELAXED);
#else
  __atomic_add_fetch(&g_cc_fast_read_resource_miss, 1, __ATOMIC_RELAXED);
#endif
}

void NTAPI FsRtlIncrementCcFastMdlReadWait(void)
{
#ifdef __x86_64__
  PKPRCB prcb = KeGetCurrentPrcb();
  __atomic_add_fetch((volatile ULONG *)((PUCHAR)prcb + 0x87C4), 1,
                     __ATOMIC_RELAXED);
#else
  __atomic_add_fetch(&g_cc_fast_mdl_read_wait, 1, __ATOMIC_RELAXED);
#endif
}

/* name surrogates and the cloud files tag may sit on a directory that has files in it. */
BOOLEAN NTAPI FsRtlIsNonEmptyDirectoryReparsePointAllowed(ULONG tag)
{
    return (tag & 0x10000000) || tag == 0x80000018;
}

typedef struct {
    LARGE_INTEGER AllocationSize;
    LARGE_INTEGER EndOfFile;
    ULONG NumberOfLinks;
    BOOLEAN DeletePending;
    BOOLEAN Directory;
} FILE_STANDARD_INFORMATION_;

typedef BOOLEAN(NTAPI *FAST_IO_QUERY_STANDARD_INFO)(PFILE_OBJECT file, BOOLEAN wait, FILE_STANDARD_INFORMATION_ *info,
                                                    PIO_STATUS_BLOCK iosb, PDEVICE_OBJECT device);

/* the end of file by fast i/o, else by a query of the standard information sent to the file system. */
NTSTATUS NTAPI FsRtlGetFileSize(PFILE_OBJECT file, PLARGE_INTEGER size)
{
    FILE_STANDARD_INFORMATION_ info = {};
    IO_STATUS_BLOCK iosb = {};
    PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
    PFAST_IO_DISPATCH fast = device->DriverObject->FastIoDispatch;
    FAST_IO_QUERY_STANDARD_INFO query = fast ? (FAST_IO_QUERY_STANDARD_INFO)fast->FastIoQueryStandardInfo : nullptr;
    if (!query || !query(file, TRUE, &info, &iosb, device)) {
        KEVENT done;
        KeInitializeEvent(&done, NotificationEvent, FALSE);
        PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
        if (!irp)
            return STATUS_INSUFFICIENT_RESOURCES;
        BOOLEAN hard_errors = IoSetThreadHardErrorMode(FALSE);
        irp->Flags = IRP_SYNCHRONOUS_API | IRP_PAGING_IO;
        irp->UserIosb = &iosb;
        irp->UserEvent = &done;
        irp->RequestorMode = KernelMode;
        irp->Tail.Overlay.OriginalFileObject = file;
        irp->Tail.Overlay.Thread = PsGetCurrentThread();
        irp->AssociatedIrp.SystemBuffer = &info;
        PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
        stack->MajorFunction = IRP_MJ_QUERY_INFORMATION;
        stack->FileObject = file;
        stack->DeviceObject = device;
        stack->Parameters.QueryFile.Length = sizeof(info);
        stack->Parameters.QueryFile.FileInformationClass = FileStandardInformation;
        NTSTATUS status = IofCallDriver(device, irp);
        if (status == STATUS_PENDING) {
            KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
            status = iosb.Status;
        }
        IoSetThreadHardErrorMode(hard_errors);
        iosb.Status = status;
    }
    if (!NT_SUCCESS(iosb.Status))
        return iosb.Status;
    if (info.Directory)
        return STATUS_FILE_IS_A_DIRECTORY_;
    *size = info.EndOfFile;
    return STATUS_SUCCESS;
}

typedef NTSTATUS(NTAPI *FAST_IO_ACQUIRE_FILE)(PFILE_OBJECT file);

/* the file system's own routine for section creation, or the main resource of the stream's header. */
void NTAPI FsRtlAcquireFileExclusive(PFILE_OBJECT file)
{
    KeEnterCriticalRegion();
    PFAST_IO_DISPATCH fast = IoGetBaseFileSystemDeviceObject(file)->DriverObject->FastIoDispatch;
    if (fast && fast->SizeOfFastIoDispatch > FIELD_OFFSET(FAST_IO_DISPATCH, ReleaseFileForNtCreateSection) &&
        fast->AcquireFileForNtCreateSection) {
        ((FAST_IO_ACQUIRE_FILE)fast->AcquireFileForNtCreateSection)(file);
        return;
    }
    PFSRTL_COMMON_FCB_HEADER header = file->FsContext;
    if (header && header->Resource)
        ExAcquireResourceExclusiveLite(header->Resource, TRUE);
}

void NTAPI FsRtlReleaseFile(PFILE_OBJECT file)
{
    PFAST_IO_DISPATCH fast = IoGetBaseFileSystemDeviceObject(file)->DriverObject->FastIoDispatch;
    if (fast && fast->SizeOfFastIoDispatch > FIELD_OFFSET(FAST_IO_DISPATCH, ReleaseFileForNtCreateSection) &&
        fast->ReleaseFileForNtCreateSection) {
        ((FAST_IO_ACQUIRE_FILE)fast->ReleaseFileForNtCreateSection)(file);
    } else {
        PFSRTL_COMMON_FCB_HEADER header = file->FsContext;
        if (header && header->Resource)
            ExReleaseResourceLite(header->Resource);
    }
    KeLeaveCriticalRegion();
}

typedef enum {
    ChangeDataControlArea,
    ChangeImageControlArea,
    ChangeSharedCacheMap,
} FSRTL_CHANGE_BACKING_TYPE;

/* mime's sections do not hang off the stream's section pointers, so only the cache has a file object to change. */
NTSTATUS NTAPI FsRtlChangeBackingFileObject(PFILE_OBJECT current, PFILE_OBJECT replacement,
                                            FSRTL_CHANGE_BACKING_TYPE type, ULONG flags)
{
    if (flags)
        return STATUS_INVALID_PARAMETER_4_;
    switch (type) {
    case ChangeDataControlArea:
    case ChangeImageControlArea:
        if (current && current->SectionObjectPointer != replacement->SectionObjectPointer)
            return STATUS_INVALID_PARAMETER_2_;
        return STATUS_SUCCESS;
    case ChangeSharedCacheMap:
        return CcChangeBackingFileObject(current, replacement);
    default:
        return STATUS_INVALID_PARAMETER_3_;
    }
}

/* the multiple unc provider hands the run time library its routines once it loads. */
static PVOID volatile g_mup_calls;

void NTAPI FsRtlRegisterMupCalls(PVOID calls)
{
    __atomic_exchange_n(&g_mup_calls, calls, __ATOMIC_ACQ_REL);
}

typedef NTSTATUS(NTAPI *MUP_PROVIDER_INFO)(PFILE_OBJECT file, ULONG level, PVOID buffer, PULONG size);
typedef NTSTATUS(NTAPI *MUP_PROVIDER_ID)(PCUNICODE_STRING name, PULONG id);

/* the provider of a file the redirector opened, asked of the provider's routines; not supported before it loads. */
NTSTATUS NTAPI FsRtlMupGetProviderInfoFromFileObject(PFILE_OBJECT file, ULONG level, PVOID buffer, PULONG size)
{
    PVOID *calls = __atomic_load_n(&g_mup_calls, __ATOMIC_ACQUIRE);
    return calls ? ((MUP_PROVIDER_INFO)calls[0])(file, level, buffer, size) : STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI FsRtlMupGetProviderIdFromName(PCUNICODE_STRING name, PULONG id)
{
    PVOID *calls = __atomic_load_n(&g_mup_calls, __ATOMIC_ACQUIRE);
    return calls ? ((MUP_PROVIDER_ID)calls[1])(name, id) : STATUS_NOT_SUPPORTED;
}

#define DO_DAX_VOLUME_ 0x10000000u
#define FO_DIRECT_DEVICE_OPEN_VOL_ 0x00000800u

NTSTATUS NTAPI CcWaitForCurrentLazyWriterActivity(void);
BOOLEAN NTAPI CcIsThereDirtyData(PVPB vpb);

BOOLEAN NTAPI FsRtlIsDaxVolume(PFILE_OBJECT file)
{
  if (!file || !file->Vpb)
    return FALSE;

  PDEVICE_OBJECT device = file->Vpb->DeviceObject;
  if (!device)
    return FALSE;

  return (device->Flags & DO_DAX_VOLUME_) != 0;
}

NTSTATUS NTAPI FsRtlSyncVolumes(PDEVICE_OBJECT target_device,
                                PLARGE_INTEGER timeout,
                                PDEVICE_OBJECT *failed_device)
{
  (void)timeout;
  if (failed_device)
    *failed_device = nullptr;

  NTSTATUS status = CcWaitForCurrentLazyWriterActivity();
  if (!NT_SUCCESS(status)) {
    if (failed_device)
      *failed_device = target_device;
    return status;
  }

  if (target_device && target_device->Vpb &&
      CcIsThereDirtyData(target_device->Vpb)) {
    if (failed_device)
      *failed_device = target_device;
    return STATUS_UNSUCCESSFUL_;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FsRtlQueryInformationFile(PFILE_OBJECT file, PVOID info,
                                         ULONG length,
                                         FILE_INFORMATION_CLASS klass,
                                         PULONG returned)
{
  if (returned)
    *returned = 0;
  if (!file || (!info && length))
    return STATUS_INVALID_PARAMETER;
  if (file->Flags & FO_DIRECT_DEVICE_OPEN_VOL_)
    return STATUS_INVALID_DEVICE_REQUEST;

  PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
  if (!device)
    return STATUS_INVALID_DEVICE_REQUEST;

  PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
  if (!irp)
    return STATUS_INSUFFICIENT_RESOURCES;

  KEVENT done;
  IO_STATUS_BLOCK iosb = {};
  KeInitializeEvent(&done, NotificationEvent, FALSE);

  irp->Flags = IRP_SYNCHRONOUS_API;
  irp->UserEvent = &done;
  irp->UserIosb = &iosb;
  irp->RequestorMode = KernelMode;
  irp->Tail.Overlay.OriginalFileObject = file;
  irp->Tail.Overlay.Thread = PsGetCurrentThread();
  irp->AssociatedIrp.SystemBuffer = info;

  PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
  stack->MajorFunction = IRP_MJ_QUERY_INFORMATION;
  stack->FileObject = file;
  stack->DeviceObject = device;
  stack->Parameters.QueryFile.Length = length;
  stack->Parameters.QueryFile.FileInformationClass = klass;

  NTSTATUS status = IofCallDriver(device, irp);
  if (status == STATUS_PENDING) {
    KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
    status = iosb.Status;
  }
  else {
    iosb = irp->IoStatus;
  }

  IoFreeIrp(irp);

  if (NT_SUCCESS(status) && returned)
    *returned = (ULONG)iosb.Information;
  return status;
}
