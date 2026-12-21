#include "../ntos.h"
#include <mime/ntrtlsec.h>

/*
 * the checks a server makes before it sends a request for a client, with the i/o manager's tables of the least length
 * and the rights each information class takes, and the smaller irp routines that go with them.
 */
#define STATUS_INVALID_DEVICE_REQUEST_ ((NTSTATUS)0xC0000010L)
#define STATUS_INVALID_INFO_CLASS_ ((NTSTATUS)0xC0000003L)
#define STATUS_QUOTA_LIST_INCONSISTENT_ ((NTSTATUS)0xC0000266L)
#define STATUS_DATATYPE_MISALIGNMENT_ ((NTSTATUS)0x80000002L)
#define STATUS_INVALID_DEVICE_STATE_ ((NTSTATUS)0xC0000718L)

/* IopQueryOperationLength, IopSetOperationLength and the file system ones, as windows 11 has them. */
static const UCHAR g_query_length[0x54] = {
    0, 0, 0, 0, 40, 24, 8, 4, 4, 8, 0, 0, 0, 0, 8, 0, 4, 4, 104, 0, 0, 8, 32, 8, 40, 16, 24, 0,
    16, 72, 0, 0, 56, 16, 56, 8, 0, 0, 0, 0, 0, 4, 0, 4, 20, 12, 32, 16, 8, 8, 0, 1, 0, 2, 12, 116,
    0, 0, 8, 24, 0, 0, 36, 0, 0, 0, 0, 8, 72, 0, 96, 4, 0, 0, 4, 4, 4, 104, 0, 0, 0, 0, 16, 0,
};
static const UCHAR g_set_length[0x54] = {
    0, 0, 0, 0, 40, 0, 0, 0, 0, 0, 24, 24, 0, 1, 8, 0, 4, 0, 0, 8, 8, 0, 0, 8, 0, 16, 0, 8,
    0, 72, 16, 24, 56, 0, 0, 0, 16, 0, 0, 8, 8, 4, 16, 4, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 16, 0, 0, 4, 24, 0, 8, 0, 16, 0, 4, 24, 0, 4, 4, 4, 0, 0, 0, 0, 0, 0, 0,
};
static const UCHAR g_query_fs_length[0x10] = {0, 24, 0, 24, 8, 16, 48, 32, 64, 12, 4, 28, 4, 16, 96, 16};
static const UCHAR g_set_fs_length[0x10] = {0, 0, 8, 0, 0, 0, 48, 0, 64, 0, 4, 0, 0, 0, 0, 0};

/* the rights each class takes; all of them for the one class no handle may ask for. */
static const ULONG g_query_access[0x54] = {
    0, 0, 0, 0, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x8, 0, 0, 0x80, 0, 0, 0, 0, 0x80, 0x80, 0x80, 0, 0,
    0, 0, 0, 0, 0, 0, 0x80, 0x80, 0, 0, 0, 0, 0, 0x80, 0x80, 0x1, 0x1, 0x80, 0, 0x80, 0, 0, 0, 0x80, ~0u, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0x80, 0, 0x88, 0, 0, 0, 0x80, 0, 0x80, 0x80, 0, 0, 0, 0, 0x80, 0,
};
static const ULONG g_set_access[0x54] = {
    0, 0, 0, 0, 0x100, 0, 0, 0, 0, 0, 0x10000, 0, 0, 0x10000, 0, 0, 0, 0, 0, 0x2, 0x2, 0, 0, 0x100, 0, 0x100, 0, 0,
    0, 0, 0, 0x2, 0, 0, 0, 0, 0x2, 0, 0, 0x2, 0x10000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ~0u, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0x10000, 0x10000, 0, 0x100, 0, 0, 0, 0, 0, 0, 0, 0, 0x100, 0, 0, 0, 0, 0, 0, 0,
};
static const ULONG g_query_fs_access[0x10] = {0, 0, 0, 0, 0, 0, 0x1, 0, 0, 0, 0x80, 0, 0, 0, 0, 0};
static const ULONG g_set_fs_access[0x10] = {0, 0, 0x2, 0, 0, 0, 0x2, 0, 0x2, 0, 0x100, 0, 0, 0, 0, 0};

ULONG NTAPI SeQuerySecurityAccessMask(SECURITY_INFORMATION info, PACCESS_MASK mask)
{
    ULONG m = 0;
    if (info & 0x10000) /* BACKUP_SECURITY_INFORMATION */
        m = READ_CONTROL | ACCESS_SYSTEM_SECURITY;
    if (info & 0x1F7)
        m |= READ_CONTROL;
    if (info & SACL_SECURITY_INFORMATION)
        m |= ACCESS_SYSTEM_SECURITY;
    *mask = m;
    return m;
}

ULONG NTAPI SeSetSecurityAccessMask(SECURITY_INFORMATION info, PACCESS_MASK mask)
{
    ULONG m = 0;
    if (info & 0x10000)
        m = WRITE_DAC | WRITE_OWNER | ACCESS_SYSTEM_SECURITY;
    if (info & 0x13)
        m |= WRITE_OWNER;
    if (info & 0x1A4)
        m |= WRITE_DAC;
    if (info & 0x48)
        m |= ACCESS_SYSTEM_SECURITY;
    if ((info & 0x1F8) && (info & 0x50000000))
        m |= ACCESS_SYSTEM_SECURITY;
    *mask = m;
    return m;
}

static NTSTATUS needs(ACCESS_MASK granted, ACCESS_MASK wanted)
{
    return wanted && (~granted & wanted) ? STATUS_ACCESS_DENIED : STATUS_SUCCESS;
}

/* whether a handle with the access granted may make the request, by its major function and parameters. */
NTSTATUS NTAPI IoCheckFunctionAccess(ACCESS_MASK granted, UCHAR major, UCHAR minor, ULONG code, PVOID arg1, PVOID arg2)
{
    ACCESS_MASK mask;
    switch (major) {
    case IRP_MJ_CREATE:
    case IRP_MJ_CLOSE:
        return STATUS_SUCCESS;
    case IRP_MJ_READ:
    case IRP_MJ_DIRECTORY_CONTROL:
        return granted & FILE_READ_DATA ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    case IRP_MJ_WRITE:
        return granted & (FILE_WRITE_DATA | FILE_APPEND_DATA) ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    case IRP_MJ_QUERY_INFORMATION:
        return needs(granted, g_query_access[*(PULONG)arg1]);
    case IRP_MJ_SET_INFORMATION:
        return needs(granted, g_set_access[*(PULONG)arg1]);
    case IRP_MJ_QUERY_EA:
        return granted & FILE_READ_EA ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    case IRP_MJ_SET_EA:
        return granted & FILE_WRITE_EA ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    case IRP_MJ_FLUSH_BUFFERS:
        return granted & FILE_WRITE_DATA ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    case IRP_MJ_QUERY_VOLUME_INFORMATION:
        return needs(granted, g_query_fs_access[*(PULONG)arg2]);
    case IRP_MJ_SET_VOLUME_INFORMATION:
        return needs(granted, g_set_fs_access[*(PULONG)arg2]);
    case IRP_MJ_FILE_SYSTEM_CONTROL:
    case IRP_MJ_DEVICE_CONTROL:
    case IRP_MJ_INTERNAL_DEVICE_CONTROL: {
        ULONG wanted = (code >> 14) & 3;
        return wanted && !(wanted & granted) ? STATUS_ACCESS_DENIED : STATUS_SUCCESS;
    }
    case IRP_MJ_LOCK_CONTROL:
        return granted & (FILE_READ_DATA | FILE_WRITE_DATA) ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    case IRP_MJ_QUERY_SECURITY:
        SeQuerySecurityAccessMask(*(PULONG)arg1, &mask);
        return mask & ~granted ? STATUS_ACCESS_DENIED : STATUS_SUCCESS;
    case IRP_MJ_SET_SECURITY:
        SeSetSecurityAccessMask(*(PULONG)arg1, &mask);
        return mask & ~granted ? STATUS_ACCESS_DENIED : STATUS_SUCCESS;
    default:
        return STATUS_INVALID_DEVICE_REQUEST_;
    }
}

static NTSTATUS check_length(const UCHAR *table, ULONG count, ULONG klass, ULONG length)
{
    if (klass >= count || !table[klass])
        return STATUS_INVALID_INFO_CLASS_;
    return length < table[klass] ? STATUS_INFO_LENGTH_MISMATCH : STATUS_SUCCESS;
}

NTSTATUS NTAPI IoCheckQuerySetFileInformation(ULONG klass, ULONG length, BOOLEAN set)
{
    return check_length(set ? g_set_length : g_query_length, 0x54, klass, length);
}

NTSTATUS NTAPI IoCheckQuerySetVolumeInformation(ULONG klass, ULONG length, BOOLEAN set)
{
    return check_length(set ? g_set_fs_length : g_query_fs_length, 0x10, klass, length);
}

typedef struct {
    ULONG NextEntryOffset;
    ULONG SidLength;
    LARGE_INTEGER ChangeTime, QuotaUsed, QuotaThreshold, QuotaLimit;
    UCHAR Sid[1];
} FILE_QUOTA_INFORMATION_;

/* a list of quota entries, each with a valid sid of its stated length and aligned on eight bytes. */
NTSTATUS NTAPI IoCheckQuotaBufferValidity(FILE_QUOTA_INFORMATION_ *quota, ULONG length, PULONG error_offset)
{
    if (length > 0x7FFFFFFF) {
        *error_offset = 0;
        return STATUS_INVALID_PARAMETER;
    }
    if ((ULONG_PTR)quota & 7) {
        *error_offset = 0;
        return STATUS_DATATYPE_MISALIGNMENT_;
    }
    FILE_QUOTA_INFORMATION_ *at = quota;
    while (length >= 0x34 && RtlValidSid(at->Sid)) {
        ULONG sid = RtlLengthSid(at->Sid), entry = sid + 40;
        if (length < entry || at->SidLength != sid)
            break;
        ULONG next = at->NextEntryOffset;
        if (!next)
            return STATUS_SUCCESS;
        if (entry > next || (next & 7) || (LONG)next < 0 || length < next)
            break;
        length -= next;
        at = (FILE_QUOTA_INFORMATION_ *)((PUCHAR)at + next);
    }
    *error_offset = (ULONG)((PUCHAR)at - (PUCHAR)quota);
    return STATUS_QUOTA_LIST_INCONSISTENT_;
}

void NTAPI IoQueueThreadIrp(PIRP irp)
{
  IopLinkThreadIrp(irp);
}

/* a device that wants an extension with each irp gets two stack locations' room for it. */
USHORT NTAPI IoSizeOfIrpEx(PDEVICE_OBJECT device, CCHAR stack_size)
{
    if (device && (device == (PDEVICE_OBJECT)-1 || (device->Flags & DO_DEVICE_IRP_REQUIRES_EXTENSION)))
        stack_size += 2;
    return (USHORT)(sizeof(IRP) + stack_size * sizeof(IO_STACK_LOCATION));
}

void NTAPI IoInitializeIrp(PIRP irp, USHORT size, CCHAR stack_size);

/* the extension is made from pool when first asked for, freed by IoCleanupIrp. */
void NTAPI IoInitializeIrpEx(PIRP irp, PDEVICE_OBJECT device, USHORT size, CCHAR stack_size)
{
    IoInitializeIrp(irp, size, stack_size);
}

/* the priority of paging i/o: high for the hint of paging, none for other irps. */
ULONG NTAPI IoGetPagingIoPriority(PIRP irp)
{
    if (!(irp->Flags & IRP_PAGING_IO))
        return 0; /* IoPagingPriorityInvalid. */
    ULONG hint = (irp->Flags >> 17) & 7;
    if (!hint)
        return 1; /* IoPagingPriorityNormal. */
    return hint == 5 ? 2 : 1;
}

/*
 * a storage driver hears when a thread waiting on one of its requests gains priority. mime never boosts a thread's
 * i/o, so the callback is kept, at most once per driver, and not called.
 */
#define DRVO_BOOST_CALLBACK 0x200

typedef struct {
    PDRIVER_OBJECT Driver;
    PVOID Callback;
} PRIORITY_CALLBACK;

static PRIORITY_CALLBACK g_priority_callbacks[8];
static KSPIN_LOCK g_priority_lock;

NTSTATUS NTAPI IoRegisterPriorityCallback(PDRIVER_OBJECT driver, PVOID callback)
{
    if (driver->Flags & DRVO_BOOST_CALLBACK)
        return STATUS_INVALID_DEVICE_STATE_;
    KIRQL irql;
    KeAcquireSpinLock(&g_priority_lock, &irql);
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_priority_callbacks); i++) {
        if (!g_priority_callbacks[i].Driver) {
            g_priority_callbacks[i] = (PRIORITY_CALLBACK){driver, callback};
            driver->Flags |= DRVO_BOOST_CALLBACK;
            KeReleaseSpinLock(&g_priority_lock, irql);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&g_priority_lock, irql);
    return STATUS_INVALID_PARAMETER;
}

void NTAPI IoUnregisterPriorityCallback(PDRIVER_OBJECT driver)
{
    if (!(driver->Flags & DRVO_BOOST_CALLBACK))
        return;
    KIRQL irql;
    KeAcquireSpinLock(&g_priority_lock, &irql);
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_priority_callbacks); i++)
        if (g_priority_callbacks[i].Driver == driver)
            g_priority_callbacks[i] = (PRIORITY_CALLBACK){};
    driver->Flags &= ~DRVO_BOOST_CALLBACK;
    KeReleaseSpinLock(&g_priority_lock, irql);
}

/* a boost of the thread's i/o priority while it holds what others wait on; i/o runs unprioritized here. */
NTSTATUS NTAPI IoBoostThreadIo(PETHREAD thread, ULONG priority, UCHAR mode, ULONG reserved)
{
    return reserved ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
}

/* the disk under a mounted file system's volume device. */
NTSTATUS NTAPI IoGetDiskDeviceObject(PDEVICE_OBJECT fs_device, PDEVICE_OBJECT *disk)
{
    if (fs_device->Vpb)
        return STATUS_INVALID_PARAMETER;
    PVPB vpb = ((DEVOBJ_EXTENSION *)fs_device->DeviceObjectExtension)->Vpb;
    if (!vpb)
        return STATUS_INVALID_PARAMETER;
    if (!vpb->ReferenceCount || !(vpb->Flags & 1 /* VPB_MOUNTED */))
        return (NTSTATUS)0xC000026EL; /* STATUS_VOLUME_DISMOUNTED. */
    *disk = vpb->RealDevice;
    ObReferenceObject(*disk);
    return STATUS_SUCCESS;
}

/* which kinds of symbolic links the machine follows: local to local and to remote, remote to both; all of them. */
NTSTATUS NTAPI IoGetSymlinkSupportInformation(PUCHAR info, ULONG length)
{
    if (length < 4)
        return STATUS_INVALID_PARAMETER;
    info[0] = info[1] = info[2] = info[3] = 1;
    return STATUS_SUCCESS;
}

/* the status of a paging request goes to the caller's block and event, and its irp goes; the mdl stays the caller's. */
static NTSTATUS NTAPI paging_done(PDEVICE_OBJECT device, PIRP irp, PVOID context)
{
    *irp->UserIosb = irp->IoStatus;
    KeSetEvent(irp->UserEvent, IO_NO_INCREMENT, FALSE);
    IoFreeIrp(irp);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS page_request(PFILE_OBJECT file, PMDL mdl, PLARGE_INTEGER offset, PKEVENT event, PIO_STATUS_BLOCK iosb,
                             BOOLEAN write)
{
    file = (PFILE_OBJECT)((ULONG_PTR)file & ~(ULONG_PTR)3);
    mdl = (PMDL)((ULONG_PTR)mdl & ~(ULONG_PTR)3);
    PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
    PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    irp->Flags = IRP_PAGING_IO | IRP_NOCACHE | (write ? 0x40 /* IRP_SYNCHRONOUS_PAGING_IO */ : IRP_INPUT_OPERATION);
    irp->MdlAddress = mdl;
    irp->UserBuffer = (PUCHAR)mdl->StartVa + mdl->ByteOffset;
    irp->UserEvent = event;
    irp->UserIosb = iosb;
    irp->RequestorMode = KernelMode;
    irp->Tail.Overlay.Thread = PsCurrentThread();
    irp->Tail.Overlay.OriginalFileObject = file;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = write ? IRP_MJ_WRITE : IRP_MJ_READ;
    stack->FileObject = file;
    stack->Parameters.Read.Length = mdl->ByteCount;
    stack->Parameters.Read.ByteOffset = *offset;
    IoSetCompletionRoutine(irp, paging_done, nullptr, TRUE, TRUE, TRUE);
    return IofCallDriver(device, irp);
}

/* a page of a file read for the memory manager; the event says when the status block holds the answer. */
NTSTATUS NTAPI IoPageRead(PFILE_OBJECT file, PMDL mdl, PLARGE_INTEGER offset, PKEVENT event, PIO_STATUS_BLOCK iosb)
{
    return page_request(file, mdl, offset, event, iosb, FALSE);
}

NTSTATUS NTAPI IoSynchronousPageWriteEx(PFILE_OBJECT file, PMDL mdl, PLARGE_INTEGER offset, PKEVENT event,
                                        UCHAR priority, PVOID reserved, PIO_STATUS_BLOCK iosb)
{
    return page_request(file, mdl, offset, event, iosb, TRUE);
}

NTSTATUS NTAPI IoSynchronousPageWrite(PFILE_OBJECT file, PMDL mdl, PLARGE_INTEGER offset, PKEVENT event,
                                      PIO_STATUS_BLOCK iosb)
{
    return page_request(file, mdl, offset, event, iosb, TRUE);
}

/*
 * what needs a device node: the plug and play manager's resets, ejects, resources, dependencies and target device
 * notifications. mime's devices have none, so the calls fail as windows fails them for such an object.
 */
NTSTATUS NTAPI IoRequestDeviceRemovalForReset(PDEVICE_OBJECT pdo, ULONG flags)
{
  if (!pdo || (flags & ~3u))
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoRequestDeviceEjectEx(PDEVICE_OBJECT pdo, PVOID callback, PVOID context, PDRIVER_OBJECT driver)
{
    return pdo ? STATUS_INVALID_DEVICE_REQUEST : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI IoAssignResources(PUNICODE_STRING registry,
                                 PUNICODE_STRING class_name,
                                 PDRIVER_OBJECT driver, PDEVICE_OBJECT device,
                                 PVOID requested, PVOID *allocated)
{
  (void)registry;
  (void)class_name;
  if (!driver)
    return STATUS_INVALID_PARAMETER;
  (void)device;
  (void)requested;
  if (allocated)
    *allocated = nullptr;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoReportTargetDeviceChange(PDEVICE_OBJECT pdo,
                                          PVOID notification)
{
  if (!pdo || !notification)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoDuplicateDependency(PDEVICE_OBJECT source, PDEVICE_OBJECT target)
{
    return source && target ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI IoSetDependency(PDEVICE_OBJECT dependent, PDEVICE_OBJECT provider, ULONG flags)
{
    if (!dependent || !provider || !(flags & 3) || (flags & ~3u))
        return STATUS_INVALID_PARAMETER;
    if (dependent == provider)
        return STATUS_UNSUCCESSFUL;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI IoTestDependency(PDEVICE_OBJECT dependent, PDEVICE_OBJECT provider, PBOOLEAN direct,
                                PBOOLEAN indirect)
{
    if (!dependent || !provider || dependent == provider)
        return STATUS_INVALID_PARAMETER;
    *(PULONG)direct = 0;
    *(PULONG)indirect = 0;
    return STATUS_SUCCESS;
}

typedef struct _MIME_IOMMU_OBJ {
  ULONG Magic;
  ULONG Type;
} MIME_IOMMU_OBJ;

#define MIME_IOMMU_DOMAIN_MAGIC 0x4D4F4D49u
#define MIME_IOMMU_DEV_MAGIC    0x56444D49u

static NTSTATUS NTAPI iommu_create_domain(BOOLEAN contiguous, PVOID *domain_out)
{
  (void)contiguous;
  if (!domain_out)
    return STATUS_INVALID_PARAMETER;
  MIME_IOMMU_OBJ *d = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d),
                                      KI_TAG('I', 'o', 'm', 'D'));
  if (!d)
    return STATUS_INSUFFICIENT_RESOURCES;
  d->Magic = MIME_IOMMU_DOMAIN_MAGIC;
  *domain_out = d;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_create_domain_ex(ULONG domain_type, ULONG flags,
                                             PVOID logical_alloc_cfg,
                                             PVOID reserved, PVOID *domain_out)
{
  (void)flags;
  (void)logical_alloc_cfg;
  (void)reserved;
  if (!domain_out)
    return STATUS_INVALID_PARAMETER;
  MIME_IOMMU_OBJ *d = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d),
                                      KI_TAG('I', 'o', 'm', 'D'));
  if (!d)
    return STATUS_INSUFFICIENT_RESOURCES;
  d->Magic = MIME_IOMMU_DOMAIN_MAGIC;
  d->Type = domain_type;
  *domain_out = d;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_delete_domain(PVOID domain)
{
  if (!domain)
    return STATUS_INVALID_PARAMETER;
  MIME_IOMMU_OBJ *d = (MIME_IOMMU_OBJ *)domain;
  if (d->Magic == MIME_IOMMU_DOMAIN_MAGIC) {
    d->Magic = 0;
    ExFreePool(d);
  }
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_attach_device(PVOID domain, PDEVICE_OBJECT pdo,
                                          ULONG input_id, ULONG mapping_count)
{
  (void)input_id;
  (void)mapping_count;
  return (domain && pdo) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_attach_device_ex(PVOID domain, PVOID iommu_device)
{
  return (domain && iommu_device) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_detach_device(PVOID domain, PDEVICE_OBJECT pdo,
                                          ULONG input_id)
{
  (void)input_id;
  return (domain && pdo) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_detach_device_ex(PVOID domain, PVOID iommu_device)
{
  return (domain && iommu_device) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_flush_domain(PVOID domain)
{
  return domain ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_flush_domain_va(PVOID domain, BOOLEAN last_level,
                                            ULONG va_count, PVOID va_list)
{
  (void)last_level;
  (void)va_count;
  (void)va_list;
  return domain ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_query_input_mappings(PDEVICE_OBJECT pdo,
                                                 PVOID mappings, ULONG length,
                                                 PULONG return_length)
{
  (void)mappings;
  (void)length;
  if (!pdo)
    return STATUS_INVALID_PARAMETER;
  if (return_length)
    *return_length = 0;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_map_logical_range(PVOID domain, ULONG permissions,
                                              PMDL mdl, PULONG64 logical_addr)
{
  (void)permissions;
  if (!domain || !mdl || !logical_addr)
    return STATUS_INVALID_PARAMETER;
  *logical_addr = (ULONG64)MmGetPhysicalAddress(mdl->StartVa).QuadPart;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_map_logical_range_ex(PVOID domain,
                                                 ULONG permissions,
                                                 PVOID phys_addr,
                                                 PVOID min_addr, PVOID max_addr,
                                                 PVOID boundary,
                                                 PULONG64 logical_out)
{
  (void)permissions;
  (void)phys_addr;
  (void)min_addr;
  (void)max_addr;
  (void)boundary;
  if (!domain)
    return STATUS_INVALID_PARAMETER;
  if (logical_out)
    *logical_out = 0;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_unmap_logical_range(PVOID domain,
                                                ULONG64 logical_addr,
                                                SIZE_T page_count)
{
  (void)logical_addr;
  (void)page_count;
  return domain ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_map_identity_range(PVOID domain, ULONG permissions,
                                               PMDL mdl)
{
  (void)permissions;
  return (domain && mdl) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_map_identity_range_ex(PVOID domain,
                                                  ULONG permissions,
                                                  PVOID phys_addr)
{
  (void)permissions;
  (void)phys_addr;
  return domain ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_unmap_identity_range(PVOID domain, PMDL mdl)
{
  return (domain && mdl) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_unmap_identity_range_ex(PVOID domain,
                                                    PVOID phys_addr)
{
  (void)phys_addr;
  return domain ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_set_fault_reporting(PDEVICE_OBJECT pdo,
                                                ULONG mapping_id,
                                                BOOLEAN enable, PVOID cfg)
{
  (void)mapping_id;
  (void)enable;
  (void)cfg;
  return pdo ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_set_fault_reporting_ex(PVOID iommu_device,
                                                   BOOLEAN enable, PVOID cfg)
{
  (void)enable;
  (void)cfg;
  return iommu_device ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_configure_domain(PVOID domain, PVOID cfg)
{
  (void)cfg;
  return domain ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static void NTAPI iommu_query_domain_types(PVOID iommu_device,
                                           PULONG available_domains)
{
  (void)iommu_device;
  if (available_domains)
    *available_domains = 0x7u;
}

static NTSTATUS NTAPI iommu_register_state_cb(PVOID callback, PVOID context,
                                              PVOID iommu_device,
                                              PULONG initial_state)
{
  (void)callback;
  (void)context;
  if (!iommu_device)
    return STATUS_INVALID_PARAMETER;
  if (initial_state)
    *initial_state = 0x7u;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_unregister_state_cb(PVOID callback,
                                                PVOID iommu_device)
{
  (void)callback;
  return iommu_device ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_reserve_range(PVOID domain, SIZE_T size,
                                          PULONG64 min_addr, PULONG64 max_addr,
                                          ULONG alignment, PVOID *token_out)
{
  (void)size;
  (void)min_addr;
  (void)max_addr;
  (void)alignment;
  if (!domain || !token_out)
    return STATUS_INVALID_PARAMETER;
  *token_out = domain;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_free_reserved_range(PVOID token)
{
  return token ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_map_reserved_range(PVOID token, ULONG permissions,
                                               PVOID phys_addr,
                                               PULONG64 logical_out)
{
  (void)permissions;
  (void)phys_addr;
  if (!token)
    return STATUS_INVALID_PARAMETER;
  if (logical_out)
    *logical_out = 0;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_unmap_reserved_range(PVOID token)
{
  return token ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI iommu_create_device(PDEVICE_OBJECT pdo, PVOID cfg,
                                          PVOID *device_out)
{
  (void)cfg;
  if (!pdo || !device_out)
    return STATUS_INVALID_PARAMETER;
  MIME_IOMMU_OBJ *dev = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*dev),
                                        KI_TAG('I', 'o', 'm', 'V'));
  if (!dev)
    return STATUS_INSUFFICIENT_RESOURCES;
  dev->Magic = MIME_IOMMU_DEV_MAGIC;
  *device_out = dev;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI iommu_delete_device(PVOID iommu_device)
{
  if (!iommu_device)
    return STATUS_INVALID_PARAMETER;
  MIME_IOMMU_OBJ *dev = (MIME_IOMMU_OBJ *)iommu_device;
  if (dev->Magic == MIME_IOMMU_DEV_MAGIC) {
    dev->Magic = 0;
    ExFreePool(dev);
  }
  return STATUS_SUCCESS;
}

typedef struct _MIME_DMA_IOMMU_V1 {
  PVOID CreateDomain;
  PVOID DeleteDomain;
  PVOID AttachDevice;
  PVOID DetachDevice;
  PVOID FlushDomain;
  PVOID FlushDomainByVaList;
  PVOID QueryInputMappings;
  PVOID MapLogicalRange;
  PVOID UnmapLogicalRange;
  PVOID MapIdentityRange;
  PVOID UnmapIdentityRange;
  PVOID SetDeviceFaultReporting;
  PVOID ConfigureDomain;
} MIME_DMA_IOMMU_V1;

typedef struct _MIME_DMA_IOMMU_V2 {
  PVOID CreateDomainEx;
  PVOID DeleteDomain;
  PVOID AttachDeviceEx;
  PVOID DetachDeviceEx;
  PVOID FlushDomain;
  PVOID FlushDomainByVaList;
  PVOID QueryInputMappings;
  PVOID MapLogicalRangeEx;
  PVOID UnmapLogicalRange;
  PVOID MapIdentityRangeEx;
  PVOID UnmapIdentityRangeEx;
  PVOID SetDeviceFaultReportingEx;
  PVOID ConfigureDomain;
  PVOID QueryAvailableDomainTypes;
  PVOID RegisterInterfaceStateChangeCallback;
  PVOID UnregisterInterfaceStateChangeCallback;
  PVOID ReserveLogicalAddressRange;
  PVOID FreeReservedLogicalAddressRange;
  PVOID MapReservedLogicalRange;
  PVOID UnmapReservedLogicalRange;
  PVOID CreateDevice;
  PVOID DeleteDevice;
} MIME_DMA_IOMMU_V2;

typedef struct _MIME_DMA_IOMMU_INTERFACE {
  ULONG Version;
  ULONG Pad;
  MIME_DMA_IOMMU_V1 V1;
} MIME_DMA_IOMMU_INTERFACE;

typedef struct _MIME_DMA_IOMMU_INTERFACE_EX {
  SIZE_T Size;
  ULONG Version;
  ULONG Pad;
  union {
    MIME_DMA_IOMMU_V1 V1;
    MIME_DMA_IOMMU_V2 V2;
  };
} MIME_DMA_IOMMU_INTERFACE_EX;

static void fill_iommu_v1(MIME_DMA_IOMMU_V1 *v1)
{
  v1->CreateDomain = (PVOID)iommu_create_domain;
  v1->DeleteDomain = (PVOID)iommu_delete_domain;
  v1->AttachDevice = (PVOID)iommu_attach_device;
  v1->DetachDevice = (PVOID)iommu_detach_device;
  v1->FlushDomain = (PVOID)iommu_flush_domain;
  v1->FlushDomainByVaList = (PVOID)iommu_flush_domain_va;
  v1->QueryInputMappings = (PVOID)iommu_query_input_mappings;
  v1->MapLogicalRange = (PVOID)iommu_map_logical_range;
  v1->UnmapLogicalRange = (PVOID)iommu_unmap_logical_range;
  v1->MapIdentityRange = (PVOID)iommu_map_identity_range;
  v1->UnmapIdentityRange = (PVOID)iommu_unmap_identity_range;
  v1->SetDeviceFaultReporting = (PVOID)iommu_set_fault_reporting;
  v1->ConfigureDomain = (PVOID)iommu_configure_domain;
}

static void fill_iommu_v2(MIME_DMA_IOMMU_V2 *v2)
{
  v2->CreateDomainEx = (PVOID)iommu_create_domain_ex;
  v2->DeleteDomain = (PVOID)iommu_delete_domain;
  v2->AttachDeviceEx = (PVOID)iommu_attach_device_ex;
  v2->DetachDeviceEx = (PVOID)iommu_detach_device_ex;
  v2->FlushDomain = (PVOID)iommu_flush_domain;
  v2->FlushDomainByVaList = (PVOID)iommu_flush_domain_va;
  v2->QueryInputMappings = (PVOID)iommu_query_input_mappings;
  v2->MapLogicalRangeEx = (PVOID)iommu_map_logical_range_ex;
  v2->UnmapLogicalRange = (PVOID)iommu_unmap_logical_range;
  v2->MapIdentityRangeEx = (PVOID)iommu_map_identity_range_ex;
  v2->UnmapIdentityRangeEx = (PVOID)iommu_unmap_identity_range_ex;
  v2->SetDeviceFaultReportingEx = (PVOID)iommu_set_fault_reporting_ex;
  v2->ConfigureDomain = (PVOID)iommu_configure_domain;
  v2->QueryAvailableDomainTypes = (PVOID)iommu_query_domain_types;
  v2->RegisterInterfaceStateChangeCallback = (PVOID)iommu_register_state_cb;
  v2->UnregisterInterfaceStateChangeCallback = (PVOID)iommu_unregister_state_cb;
  v2->ReserveLogicalAddressRange = (PVOID)iommu_reserve_range;
  v2->FreeReservedLogicalAddressRange = (PVOID)iommu_free_reserved_range;
  v2->MapReservedLogicalRange = (PVOID)iommu_map_reserved_range;
  v2->UnmapReservedLogicalRange = (PVOID)iommu_unmap_reserved_range;
  v2->CreateDevice = (PVOID)iommu_create_device;
  v2->DeleteDevice = (PVOID)iommu_delete_device;
}

NTSTATUS NTAPI IoGetIommuInterface(ULONG version, PVOID interface)
{
  if (!interface || version != 1u)
    return STATUS_INVALID_PARAMETER;
  if (!HalBootInfo || !HalBootInfo->host_iommu)
    return STATUS_NOT_SUPPORTED;
  MIME_DMA_IOMMU_INTERFACE *out = (MIME_DMA_IOMMU_INTERFACE *)interface;
  memset(out, 0, sizeof(*out));
  out->Version = 1u;
  fill_iommu_v1(&out->V1);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoGetIommuInterfaceEx(ULONG version, ULONG64 flags,
                                     PVOID interface)
{
  (void)flags;
  if (KeGetCurrentIrql() != PASSIVE_LEVEL)
    KeBugCheckEx(0x121, 1, KeGetCurrentIrql(), 0, 0);
  if (!interface)
    return STATUS_INVALID_PARAMETER;
  if (version != 1u && version != 2u)
    return STATUS_INVALID_PARAMETER;
  if (!HalBootInfo || !HalBootInfo->host_iommu)
    return STATUS_NOT_SUPPORTED;
  MIME_DMA_IOMMU_INTERFACE_EX *out = (MIME_DMA_IOMMU_INTERFACE_EX *)interface;
  if (version == 1u) {
    SIZE_T sz = offsetof(MIME_DMA_IOMMU_INTERFACE_EX, V1) +
                sizeof(MIME_DMA_IOMMU_V1);
    memset(out, 0, sz);
    out->Size = sz;
    out->Version = 1u;
    fill_iommu_v1(&out->V1);
  }
  else {
    SIZE_T sz = offsetof(MIME_DMA_IOMMU_INTERFACE_EX, V2) +
                sizeof(MIME_DMA_IOMMU_V2);
    memset(out, 0, sz);
    out->Size = sz;
    out->Version = 2u;
    fill_iommu_v2(&out->V2);
  }
  return STATUS_SUCCESS;
}

typedef struct _IRP_CRYPTO_EXT {
  PIRP Irp;
  PVOID Extension;
} IRP_CRYPTO_EXT;

static IRP_CRYPTO_EXT g_irp_crypto_ext[32];
static EX_PUSH_LOCK g_irp_crypto_lock;

NTSTATUS NTAPI IoSetAdapterCryptoEngineExtension(PIRP irp, PVOID extension)
{
  if (!irp || !extension)
    return STATUS_INVALID_PARAMETER;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_irp_crypto_lock);
  NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_irp_crypto_ext); i++) {
    if (g_irp_crypto_ext[i].Irp == irp || !g_irp_crypto_ext[i].Irp) {
      g_irp_crypto_ext[i].Irp = irp;
      g_irp_crypto_ext[i].Extension = extension;
      status = STATUS_SUCCESS;
      break;
    }
  }
  ExfReleasePushLockExclusive(&g_irp_crypto_lock);
  KeLeaveCriticalRegion();
  return status;
}

NTSTATUS NTAPI IoGetAdapterCryptoEngineExtension(PIRP irp, PVOID *extension)
{
  if (!irp || !extension)
    return STATUS_INVALID_PARAMETER;
  *extension = nullptr;
  NTSTATUS status = STATUS_NOT_FOUND;
  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_irp_crypto_lock);
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_irp_crypto_ext); i++) {
    if (g_irp_crypto_ext[i].Irp == irp) {
      *extension = g_irp_crypto_ext[i].Extension;
      status = STATUS_SUCCESS;
      break;
    }
  }
  ExfReleasePushLockShared(&g_irp_crypto_lock);
  KeLeaveCriticalRegion();
  return status;
}

NTSTATUS NTAPI IoClearAdapterCryptoEngineExtension(PIRP irp)
{
  if (!irp)
    return STATUS_INVALID_PARAMETER;
  NTSTATUS status = STATUS_NOT_FOUND;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_irp_crypto_lock);
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_irp_crypto_ext); i++) {
    if (g_irp_crypto_ext[i].Irp == irp) {
      g_irp_crypto_ext[i].Irp = nullptr;
      g_irp_crypto_ext[i].Extension = nullptr;
      status = STATUS_SUCCESS;
      break;
    }
  }
  ExfReleasePushLockExclusive(&g_irp_crypto_lock);
  KeLeaveCriticalRegion();
  return status;
}

NTSTATUS NTAPI IoGetDeviceDirectory(PDEVICE_OBJECT pdo, ULONG type, ULONG flags,
                                    PVOID reserved, PHANDLE handle)
{
  (void)type;
  if (!pdo || !handle || flags || reserved)
    return STATUS_INVALID_PARAMETER;
  *handle = nullptr;
  UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\SystemRoot\\System32\\config");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &path,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  IO_STATUS_BLOCK iosb = {};
  return ZwOpenFile(handle, FILE_READ_DATA | SYNCHRONIZE, &oa, &iosb,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
}

NTSTATUS NTAPI FsRtlIssueDeviceIoControl(PDEVICE_OBJECT device, ULONG code, UCHAR flags, PVOID in, ULONG in_size,
                                         PVOID out, ULONG out_size, PULONG_PTR information);

/*
 * the partitions of a disk in pool the caller frees. windows reads the table from the disk's first sectors; the
 * disks here are the host's, which tell their layout instead, and a disk that cannot is not a partitioned one.
 */
NTSTATUS NTAPI IoReadPartitionTableEx(PDEVICE_OBJECT device, PVOID *layout)
{
    *layout = nullptr;
    for (ULONG size = 0x1000; size <= 0x100000; size *= 2) {
        PVOID buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('I', 'o', 'P', 't'));
        if (!buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        ULONG_PTR got = 0;
        NTSTATUS status = FsRtlIssueDeviceIoControl(device, 0x00070050 /* IOCTL_DISK_GET_DRIVE_LAYOUT_EX */, 0,
                                                    nullptr, 0, buffer, size, &got);
        if (NT_SUCCESS(status)) {
            *layout = buffer;
            return STATUS_SUCCESS;
        }
        ExFreePool(buffer);
        if (status != STATUS_BUFFER_TOO_SMALL && status != STATUS_BUFFER_OVERFLOW)
            return status;
    }
    return STATUS_INSUFFICIENT_RESOURCES;
}
