#include "../ntos.h"

/* what the i/o manager keeps for a driver object besides the object: client extensions and reinitialization. */
#define DRVO_REINIT_REGISTERED 0x08
#define DRVO_BOOTREINIT_REGISTERED 0x20
#define STATUS_OBJECT_NAME_COLLISION_ ((NTSTATUS)0xC0000035L)

/*
 * windows chains client extensions from its private part of the driver extension. a driver object of mime has only
 * the public part, so the chain is kept here by driver object and goes with the object, as IopDeleteDriver frees it.
 */
typedef struct _CLIENT_EXTENSION {
    struct _CLIENT_EXTENSION *Next;
    PVOID ClientId;
    PDRIVER_OBJECT Driver;
    PVOID Reserved;
} CLIENT_EXTENSION;
MIME_STATIC_ASSERT(sizeof(CLIENT_EXTENSION) % 16 == 0, "CLIENT_EXTENSION");

static KSPIN_LOCK g_extension_lock;
static CLIENT_EXTENSION *g_extensions;

NTSTATUS NTAPI IoAllocateDriverObjectExtension(PDRIVER_OBJECT driver, PVOID id, ULONG size, PVOID *extension)
{
    *extension = nullptr;
    if (size > 0xFFFFFFFFu - sizeof(CLIENT_EXTENSION))
        return STATUS_INSUFFICIENT_RESOURCES;
    CLIENT_EXTENSION *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e) + size, KI_TAG('D', 'r', 'i', 'v'));
    if (!e)
        return STATUS_INSUFFICIENT_RESOURCES;
    e->ClientId = id;
    e->Driver = driver;
    BOOLEAN inserted = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_extension_lock);
    CLIENT_EXTENSION *at = g_extensions;
    while (at && !(at->Driver == driver && at->ClientId == id))
        at = at->Next;
    if (!at) {
        e->Next = g_extensions;
        g_extensions = e;
        inserted = TRUE;
    }
    KeReleaseSpinLock(&g_extension_lock, irql);
    if (!inserted) {
        ExFreePool(e);
        return STATUS_OBJECT_NAME_COLLISION_;
    }
    *extension = e + 1;
    return STATUS_SUCCESS;
}

PVOID NTAPI IoGetDriverObjectExtension(PDRIVER_OBJECT driver, PVOID id)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_extension_lock);
    CLIENT_EXTENSION *at = g_extensions;
    while (at && !(at->Driver == driver && at->ClientId == id))
        at = at->Next;
    KeReleaseSpinLock(&g_extension_lock, irql);
    return at ? at + 1 : nullptr;
}

/* the deletion of a driver object frees its client extensions. */
void IopDeleteDriverExtensions(PDRIVER_OBJECT driver)
{
    CLIENT_EXTENSION *mine = nullptr;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_extension_lock);
    for (CLIENT_EXTENSION **link = &g_extensions; *link;) {
        CLIENT_EXTENSION *e = *link;
        if (e->Driver == driver) {
            *link = e->Next;
            e->Next = mine;
            mine = e;
        } else {
            link = &e->Next;
        }
    }
    KeReleaseSpinLock(&g_extension_lock, irql);
    while (mine) {
        CLIENT_EXTENSION *next = mine->Next;
        ExFreePool(mine);
        mine = next;
    }
}

NTSTATUS NTAPI IoQueryFullDriverPath(PDRIVER_OBJECT driver, PUNICODE_STRING path)
{
    PKLDR_DATA_TABLE_ENTRY module = driver->DriverSection;
    if (!module)
        return STATUS_NOT_FOUND;
    path->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, module->FullDllName.MaximumLength, KI_TAG('I', 'o', 'N', '2'));
    if (!path->Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    path->Length = 0;
    path->MaximumLength = module->FullDllName.MaximumLength;
    RtlCopyUnicodeString(path, &module->FullDllName);
    return STATUS_SUCCESS;
}

void NTAPI IoDeleteDriver(PDRIVER_OBJECT driver)
{
    ObMakeTemporaryObject(driver);
    ObDereferenceObject(driver);
}

/* ------------------------------------------------------------------ reinitialization */

typedef void(NTAPI *PDRIVER_REINITIALIZE)(PDRIVER_OBJECT driver, PVOID context, ULONG count);

typedef struct _REINIT_PACKET {
    LIST_ENTRY ListEntry;
    PDRIVER_OBJECT DriverObject;
    PDRIVER_REINITIALIZE DriverReinitializationRoutine;
    PVOID Context;
} REINIT_PACKET;

static KSPIN_LOCK g_reinit_lock;
static LIST_ENTRY g_reinit = {&g_reinit, &g_reinit};
static LIST_ENTRY g_boot_reinit = {&g_boot_reinit, &g_boot_reinit};
static BOOLEAN g_boot_reinit_done;
static BOOLEAN g_reinit_open;

static void queue_reinit(LIST_ENTRY *list, ULONG flag, PDRIVER_OBJECT driver, PDRIVER_REINITIALIZE routine,
                         PVOID context)
{
    ObReferenceObject(driver);
    REINIT_PACKET *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), KI_TAG('I', 'o', 'R', 'i'));
    if (!p) {
        ObDereferenceObject(driver);
        return;
    }
    driver->Flags |= flag;
    p->DriverObject = driver;
    p->DriverReinitializationRoutine = routine;
    p->Context = context;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_reinit_lock);
    InsertTailList(list, &p->ListEntry);
    KeReleaseSpinLock(&g_reinit_lock, irql);
}

void NTAPI IoRegisterDriverReinitialization(PDRIVER_OBJECT driver, PDRIVER_REINITIALIZE routine, PVOID context)
{
    queue_reinit(&g_reinit, DRVO_REINIT_REGISTERED, driver, routine, context);
}

/* once the boot drivers were called back, a boot driver's registration is dropped. */
void NTAPI IoRegisterBootDriverReinitialization(PDRIVER_OBJECT driver, PDRIVER_REINITIALIZE routine, PVOID context)
{
    if (!g_boot_reinit_done)
        queue_reinit(&g_boot_reinit, DRVO_BOOTREINIT_REGISTERED, driver, routine, context);
}

static REINIT_PACKET *take_reinit(LIST_ENTRY *list)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_reinit_lock);
    PLIST_ENTRY e = IsListEmpty(list) ? nullptr : RemoveHeadList(list);
    KeReleaseSpinLock(&g_reinit_lock, irql);
    return e ? CONTAINING_RECORD(e, REINIT_PACKET, ListEntry) : nullptr;
}

/* each routine gets how many times its driver was called back, which it may register again for. */
static BOOLEAN run_reinit(LIST_ENTRY *list, ULONG flag)
{
    BOOLEAN ran = FALSE;
    REINIT_PACKET *p;
    while ((p = take_reinit(list))) {
        ran = TRUE;
        PDRIVER_OBJECT driver = p->DriverObject;
        driver->DriverExtension->Count++;
        driver->Flags &= ~flag;
        p->DriverReinitializationRoutine(driver, p->Context, driver->DriverExtension->Count);
        ObDereferenceObject(driver);
        ExFreePool(p);
    }
    return ran;
}

/* IopCallBootDriverReinitializationRoutines, after the drivers of boot start loaded. */
BOOLEAN IopCallBootDriverReinitializationRoutines(void)
{
    BOOLEAN ran = run_reinit(&g_boot_reinit, DRVO_BOOTREINIT_REGISTERED);
    g_boot_reinit_done = TRUE;
    return ran;
}

/*
 * IopCallDriverReinitializationRoutines: system start calls it once the system drivers loaded, which opens it to
 * the drivers loaded after, each of which calls it when its DriverEntry registered a routine.
 */
BOOLEAN IopCallDriverReinitializationRoutines(BOOLEAN system_start)
{
    if (!system_start && !g_reinit_open)
        return FALSE;
    BOOLEAN ran = run_reinit(&g_reinit, DRVO_REINIT_REGISTERED);
    if (system_start) {
        g_reinit_open = TRUE;
        ran |= run_reinit(&g_reinit, DRVO_REINIT_REGISTERED);
    }
    return ran;
}

/* ------------------------------------------------------------------ boot driver callbacks */

typedef struct _CALLBACK_OBJECT *PCALLBACK_OBJECT;
typedef void(NTAPI *PCALLBACK_FUNCTION)(PVOID context, PVOID argument1, PVOID argument2);
NTSTATUS NTAPI ExCreateCallback(PCALLBACK_OBJECT *out, POBJECT_ATTRIBUTES attributes, BOOLEAN create,
                                BOOLEAN multiple);
PVOID NTAPI ExRegisterCallback(PCALLBACK_OBJECT callback, PCALLBACK_FUNCTION function, PVOID context);
void NTAPI ExUnregisterCallback(PVOID registration);
void NTAPI ExNotifyCallback(PVOID object, PVOID argument1, PVOID argument2);

/* BDCB_CALLBACK_TYPE, the first argument of a boot driver callback. */
#define BdCbStatusUpdate ((PVOID)0)
#define BdCbInitializeImage ((PVOID)1)

typedef enum _BDCB_STATUS_UPDATE_TYPE {
  BdCbStatusPrepareForDependencyLoad,
  BdCbStatusPrepareForDriverLoad,
  BdCbStatusPrepareForUnload,
} BDCB_STATUS_UPDATE_TYPE;

typedef enum _BDCB_CLASSIFICATION {
  BdCbClassificationUnknownImage,
  BdCbClassificationKnownGoodImage,
  BdCbClassificationKnownBadImage,
  BdCbClassificationKnownBadImageBootCritical,
} BDCB_CLASSIFICATION;

typedef struct _BDCB_IMAGE_INFORMATION {
  BDCB_CLASSIFICATION Classification;
  ULONG ImageFlags;
  UNICODE_STRING ImageName;
  UNICODE_STRING RegistryPath;
  UNICODE_STRING CertificatePublisher;
  UNICODE_STRING CertificateIssuer;
  PVOID ImageHash;
  PVOID CertificateThumbprint;
  ULONG ImageHashAlgorithm;
  ULONG ThumbprintHashAlgorithm;
  ULONG ImageHashLength;
  ULONG CertificateThumbprintLength;
} BDCB_IMAGE_INFORMATION;
MIME_STATIC_ASSERT(sizeof(BDCB_IMAGE_INFORMATION) == 0x68,
                   "BDCB_IMAGE_INFORMATION");

#define BDCB_IMAGEFLAGS_FAILED_CODE_INTEGRITY 0x1

static PCALLBACK_OBJECT g_boot_driver_callback;
static BOOLEAN g_boot_driver_callbacks_closed;

/*
 * the routines plug and play calls for each boot driver it starts, through \Callback\BootDriver. registration closes
 * when the boot drivers are done.
 */
PVOID NTAPI IoRegisterBootDriverCallback(PCALLBACK_FUNCTION function, PVOID context)
{
    if (g_boot_driver_callbacks_closed)
        return nullptr;
    if (!g_boot_driver_callback) {
        UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Callback\\BootDriver");
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, nullptr, nullptr);
        if (!NT_SUCCESS(ExCreateCallback(&g_boot_driver_callback, &oa, TRUE, TRUE)))
            return nullptr;
    }
    return ExRegisterCallback(g_boot_driver_callback, function, context);
}

void NTAPI IoUnregisterBootDriverCallback(PVOID registration)
{
    ExUnregisterCallback(registration);
}

/* PnpNotifyEarlyLaunchStatusUpdate. */
static void notify_boot_status(BDCB_STATUS_UPDATE_TYPE status)
{
  if (g_boot_driver_callback)
    ExNotifyCallback(g_boot_driver_callback, BdCbStatusUpdate, &status);
}

/*
 * only the early launch drivers register. a dependency of a driver loads with
 * it here, so both states of preparation come together.
 */
void IopCloseBootDriverCallbacks(void)
{
  g_boot_driver_callbacks_closed = TRUE;
  notify_boot_status(BdCbStatusPrepareForDependencyLoad);
  notify_boot_status(BdCbStatusPrepareForDriverLoad);
}

void IopFinishBootDriverCallbacks(void)
{
  notify_boot_status(BdCbStatusPrepareForUnload);
}

static void copy_certificate_name(const CI_STRING_ *name, PUNICODE_STRING out)
{
  if (!name->Pointer || !name->Length || name->Length > 0x7FFF)
    return;
  ULONG size = name->Length * sizeof(WCHAR), used = 0;
  out->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, size,
                                KI_TAG('B', 'd', 'C', 'n'));
  if (!out->Buffer)
    return;
  if (name->Tag == 0x1E) { /* BMPString, big endian. */
    for (ULONG i = 0; i + 1 < name->Length; i += 2, used += sizeof(WCHAR))
      out->Buffer[i / 2] =
        (WCHAR)(name->Pointer[i] << 8 | name->Pointer[i + 1]);
  }
  else {
    RtlUTF8ToUnicodeN(out->Buffer, size, &used, (PCCH)name->Pointer,
                      name->Length);
  }
  out->Length = (USHORT)used;
  out->MaximumLength = (USHORT)size;
}

/* PnpDriverImageLoadPolicy: bit 0 unknown, 1 bad but boot critical, 2 bad. */
static ULONG driver_load_policy(void)
{
  static const PCWSTR keys[] = {
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Policies\\EarlyLaunch",
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\EarlyLaunch",
  };
  ULONG policy = 3;
  for (ULONG i = 0; i < RTL_NUMBER_OF(keys); i++) {
    ULONG type, value, length = sizeof(value);
    if (NT_SUCCESS(CmQueryValue(keys[i], L"DriverLoadPolicy", &type, &value,
                                &length)) &&
        type == 4 /* REG_DWORD */ && length == sizeof(value)) {
      policy = value;
      break;
    }
  }
  if (policy == 8)
    return 0;
  return policy > 7 ? 3 : policy;
}

/* PnpNotifyEarlyLaunchImageLoad and PnpDoPolicyCheck. */
BOOLEAN IopAskBootDriverCallbacks(PCUNICODE_STRING image,
                                  PCUNICODE_STRING registry)
{
  if (!g_boot_driver_callback)
    return TRUE;
  BDCB_IMAGE_INFORMATION info = {};
  info.ImageName = *image;
  info.RegistryPath = *registry;
  UCHAR hash[64];
  ULONG hash_length = sizeof(hash), algorithm = 0;
  CI_POLICY_INFO_ policy = {};
  PFILE_OBJECT file;
  /* a missing image fails its own load right after. */
  if (!NT_SUCCESS(IopOpenFileObject(image, FILE_READ_DATA | SYNCHRONIZE,
                                    FILE_NON_DIRECTORY_FILE, &file)))
    return TRUE;
  if (NT_SUCCESS(SeCiValidateFileObject(file, 0, 0, &policy, nullptr, nullptr,
                                        hash, &hash_length, &algorithm))) {
    if (hash_length && hash_length <= sizeof(hash)) {
      info.ImageHash = hash;
      info.ImageHashLength = hash_length;
      info.ImageHashAlgorithm = algorithm;
    }
    const CI_CHAIN_INFO_HEADER_ *chain = policy.CertChainInfo;
    if (chain && chain->PtrToCertChainMembers &&
        chain->NumberOfCertChainMembers) {
      const CI_CHAIN_MEMBER_ *leaf = &chain->PtrToCertChainMembers[0];
      if (leaf->DigestSize && leaf->DigestSize <= sizeof(leaf->DigestBuffer)) {
        info.CertificateThumbprint = (PVOID)leaf->DigestBuffer;
        info.CertificateThumbprintLength = leaf->DigestSize;
        info.ThumbprintHashAlgorithm = leaf->DigestId;
      }
      copy_certificate_name(&leaf->SubjectName, &info.CertificatePublisher);
      copy_certificate_name(&leaf->IssuerName, &info.CertificateIssuer);
    }
  }
  else {
    info.ImageFlags = BDCB_IMAGEFLAGS_FAILED_CODE_INTEGRITY;
  }
  ObDereferenceObject(file);
  PWSTR publisher = info.CertificatePublisher.Buffer;
  PWSTR issuer = info.CertificateIssuer.Buffer;
  ExNotifyCallback(g_boot_driver_callback, BdCbInitializeImage, &info);
  if (publisher)
    ExFreePool(publisher);
  if (issuer)
    ExFreePool(issuer);
  if (policy.CertChainInfo)
    ExFreePool(policy.CertChainInfo);
  switch (info.Classification) {
    case BdCbClassificationKnownGoodImage:
      return TRUE;
    case BdCbClassificationUnknownImage:
      return (driver_load_policy() & 1) != 0;
    case BdCbClassificationKnownBadImageBootCritical:
      return (driver_load_policy() & 2) != 0;
    case BdCbClassificationKnownBadImage:
      return (driver_load_policy() & 4) != 0;
    default:
      return FALSE;
  }
}

/* ------------------------------------------------------------------ threads and work */

typedef struct _IOP_THREAD_START {
    PVOID IoObject;
    PKSTART_ROUTINE Routine;
    PVOID Context;
} IOP_THREAD_START;

/* the device or driver stays while its thread runs, so the driver cannot unload under it. */
static void NTAPI thread_start(PVOID parameter)
{
    IOP_THREAD_START start = *(IOP_THREAD_START *)parameter;
    ExFreePool(parameter);
    start.Routine(start.Context);
    ObDereferenceObject(start.IoObject);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS NTAPI IoCreateSystemThread(PVOID io_object, PHANDLE handle, ULONG access, POBJECT_ATTRIBUTES attributes,
                                    HANDLE process, PCLIENT_ID client, PKSTART_ROUTINE routine, PVOID context)
{
    CSHORT type = *(CSHORT *)io_object;
    if (type != IO_TYPE_DEVICE && type != IO_TYPE_DRIVER)
        KeBugCheckEx(0x148, 0, (ULONG_PTR)routine, (ULONG_PTR)io_object, 0);
    IOP_THREAD_START *start = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*start), KI_TAG('I', 'o', ' ', ' '));
    if (!start)
        return STATUS_INSUFFICIENT_RESOURCES;
    start->IoObject = io_object;
    start->Routine = routine;
    start->Context = context;
    ObReferenceObject(io_object);
    NTSTATUS status = PsCreateSystemThread(handle, access, attributes, process, client, thread_start, start);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(io_object);
        ExFreePool(start);
    }
    return status;
}

struct _IO_WORKITEM;
typedef void(NTAPI *PIO_WORKITEM_ROUTINE_EX)(PVOID io_object, PVOID context, struct _IO_WORKITEM *item);
void NTAPI IoQueueWorkItemEx(struct _IO_WORKITEM *item, PIO_WORKITEM_ROUTINE_EX routine, ULONG type, PVOID context);
USHORT NTAPI KeQueryHighestNodeNumber(void);

/* the system's worker threads serve every node of the machine from one queue. */
BOOLEAN NTAPI IoQueueWorkItemToNode(struct _IO_WORKITEM *item, PIO_WORKITEM_ROUTINE_EX routine, ULONG type,
                                    PVOID context, ULONG node)
{
    if (node > KeQueryHighestNodeNumber())
        return FALSE;
    IoQueueWorkItemEx(item, routine, type, context);
    return TRUE;
}

/* a thread's state is only gathered into a triage dump while the system stops, which mime writes none of. */
NTSTATUS NTAPI IoAddBugcheckTriageThread(PETHREAD thread)
{
    for (ULONG_PTR va = (ULONG_PTR)thread & ~(ULONG_PTR)(PAGE_SIZE - 1); va < (ULONG_PTR)thread + 0x798; va += PAGE_SIZE)
        if (!MmIsAddressValid((PVOID)va))
            return STATUS_UNSUCCESSFUL;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoLoadCrashDumpDriver(PVOID image_name, PVOID export_out,
                                     PVOID context)
{
  (void)context;
  if (!image_name)
    return STATUS_INVALID_PARAMETER;
  if (export_out)
    *(PVOID *)export_out = nullptr;
  return STATUS_OBJECT_NAME_NOT_FOUND;
}

/* ------------------------------------------------------------------ driver proxies, which windows lacks too */

NTSTATUS NTAPI IoCreateDriverProxyExtension(PVOID driver, PVOID parameters, PVOID *extension)
{
    (void)driver, (void)parameters;
    *extension = nullptr;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI IoDriverProxyCreateHotSwappableWorkerThread(
    PVOID ext, PVOID params, PHANDLE thread_handle)
{
  (void)ext;
  if (!params || !thread_handle)
    return STATUS_INVALID_PARAMETER;
  *thread_handle = nullptr;
  return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS NTAPI IoRegisterDriverProxyEndpoints(void)
{
    return STATUS_NOT_SUPPORTED;
}

PVOID NTAPI IoGetDriverProxyEndpointWrapper(void)
{
    return nullptr;
}

void NTAPI IoGetDriverProxyFeatures(PVOID driver, PULONG features)
{
    (void)driver;
    *features = 0;
}

NTSTATUS NTAPI IofGetDriverProxyWrapperFromEndpoint(void)
{
    return STATUS_NOT_IMPLEMENTED;
}

/* ------------------------------------------------------------------ kernel soft reboot memory */

/*
 * memory a driver keeps across a soft reboot of the kernel. mime never soft reboots: nothing was kept from before, and
 * nothing can be reserved for after.
 */
#define STATUS_INVALID_PARAMETER_1_ ((NTSTATUS)0xC00000EFL)

static void ksr_passive(void)
{
    KIRQL irql = KeGetCurrentIrql();
    if (irql != PASSIVE_LEVEL)
        KeBugCheckEx(0x121, 1, irql, 0, 0);
}

NTSTATUS NTAPI IoAcquireKsrPersistentMemoryEx(PDRIVER_OBJECT driver, PDEVICE_OBJECT device, PUNICODE_STRING location,
                                              USHORT type, USHORT instance, PVOID buffer, PSIZE_T size)
{
    ksr_passive();
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS NTAPI IoAcquireKsrPersistentMemory(PDRIVER_OBJECT driver, PDEVICE_OBJECT device, PVOID buffer, PSIZE_T size)
{
    return IoAcquireKsrPersistentMemoryEx(driver, device, nullptr, 0, 0, buffer, size);
}

NTSTATUS NTAPI IoQueryKsrPersistentMemorySizeEx(PDRIVER_OBJECT driver, PDEVICE_OBJECT device,
                                                PUNICODE_STRING location, USHORT type, USHORT instance, PSIZE_T size)
{
    ksr_passive();
    *size = 0;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS NTAPI IoQueryKsrPersistentMemorySize(PDRIVER_OBJECT driver, PDEVICE_OBJECT device, PSIZE_T size)
{
    return IoQueryKsrPersistentMemorySizeEx(driver, device, nullptr, 0, 0, size);
}

NTSTATUS NTAPI IoEnumerateKsrPersistentMemoryEx(PDRIVER_OBJECT driver, PDEVICE_OBJECT device, PVOID callback,
                                                PVOID context, PVOID reserved)
{
    ksr_passive();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoReserveKsrPersistentMemoryEx(PDRIVER_OBJECT driver, PDEVICE_OBJECT device, PUNICODE_STRING location,
                                              USHORT type, USHORT instance, SIZE_T size, ULONG flags, PVOID *handle)
{
    ksr_passive();
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI IoReserveKsrPersistentMemory(PDRIVER_OBJECT driver, PDEVICE_OBJECT device, SIZE_T size, ULONG flags,
                                            PVOID *handle)
{
    return IoReserveKsrPersistentMemoryEx(driver, device, nullptr, 0, 0, size, flags, handle);
}

NTSTATUS NTAPI IoMapKsrPersistentMemoryEx(PDRIVER_OBJECT driver, PDEVICE_OBJECT device, PUNICODE_STRING location,
                                          USHORT type, USHORT instance, PVOID *handle)
{
    ksr_passive();
    return STATUS_NOT_SUPPORTED;
}

/* a handle is only made by a reservation or a mapping, which never succeed, so every one given is not of a block. */
static NTSTATUS ksr_handle(PVOID handle)
{
    ksr_passive();
    (void)handle;
    return STATUS_INVALID_PARAMETER_1_;
}

NTSTATUS NTAPI IoGetKsrPersistentMemoryBuffer(PVOID handle, PVOID *buffer, PSIZE_T size)
{
    return ksr_handle(handle);
}

NTSTATUS NTAPI IoWriteKsrPersistentMemory(PVOID handle, PVOID buffer, SIZE_T size)
{
    return ksr_handle(handle);
}

NTSTATUS NTAPI IoFreeKsrPersistentMemory(PVOID handle)
{
    return ksr_handle(handle);
}

#define IO_TRACK_TAG_ KI_TAG('I', 'o', 'T', 'r')
#define IO_TRACK_MAGIC_ KI_TAG('T', 'r', 'k', 'R')
#define IO_CONT_TAG_ KI_TAG('I', 'o', 'C', 'n')
#define IO_CONT_MAGIC_ KI_TAG('C', 'n', 't', 'N')
#define IRP_MN_QUERY_INTERFACE_ 0x08u

PDEVICE_OBJECT NTAPI IoGetAttachedDeviceReference(PDEVICE_OBJECT device);
BOOLEAN NTAPI HalTranslateBusAddress(ULONG interface_type, ULONG bus_number,
                                     PHYSICAL_ADDRESS bus_address,
                                     PULONG address_space,
                                     PPHYSICAL_ADDRESS translated_address);

typedef struct _IO_TRACKING_REG {
  LIST_ENTRY Links;
  ULONG Magic;
  ULONG Flags;
  PDRIVER_OBJECT DriverObject;
} IO_TRACKING_REG;

static EX_PUSH_LOCK g_io_track_lock;
static LIST_ENTRY g_io_track_list = {&g_io_track_list, &g_io_track_list};

NTSTATUS NTAPI IoRegisterIoTracking(PVOID parameters, PVOID *handle)
{
  if (!parameters || !handle)
    return STATUS_INVALID_PARAMETER;

  *handle = nullptr;
  PDRIVER_OBJECT driver = *(PDRIVER_OBJECT *)((PUCHAR)parameters + 8);

  IO_TRACKING_REG *reg =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*reg), IO_TRACK_TAG_);
  if (!reg)
    return STATUS_INSUFFICIENT_RESOURCES;

  reg->Magic = IO_TRACK_MAGIC_;
  reg->Flags = *(PULONG)parameters;
  reg->DriverObject = driver;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_io_track_lock);
  InsertTailList(&g_io_track_list, &reg->Links);
  ExfReleasePushLockExclusive(&g_io_track_lock);
  KeLeaveCriticalRegion();

  *handle = reg;
  return STATUS_SUCCESS;
}

void NTAPI IoUnregisterIoTracking(PVOID handle)
{
  if (!handle)
    return;

  IO_TRACKING_REG *reg = handle;
  BOOLEAN removed = FALSE;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_io_track_lock);
  if (reg->Magic == IO_TRACK_MAGIC_) {
    RemoveEntryList(&reg->Links);
    reg->Magic = 0;
    removed = TRUE;
  }
  ExfReleasePushLockExclusive(&g_io_track_lock);
  KeLeaveCriticalRegion();

  if (removed)
    ExFreePoolWithTag(reg, IO_TRACK_TAG_);
}

typedef struct _IO_CONTAINER_NOTIF {
  LIST_ENTRY Links;
  ULONG Magic;
  ULONG NotificationClass;
  PVOID Callback;
  PVOID Context;
  ULONG Events;
} IO_CONTAINER_NOTIF;

static EX_PUSH_LOCK g_io_cont_lock;
static LIST_ENTRY g_io_cont_list = {&g_io_cont_list, &g_io_cont_list};

NTSTATUS NTAPI IoRegisterContainerNotification(
    ULONG notification_class, PVOID callback_function,
    PVOID notification_information, ULONG notification_information_length,
    PVOID *callback_registration)
{
  if (!callback_registration)
    return STATUS_INVALID_PARAMETER_5;
  *callback_registration = nullptr;

  if (notification_class != 0u)
    return STATUS_INVALID_PARAMETER_1_;
  if (!callback_function)
    return STATUS_INVALID_PARAMETER_2;
  if (notification_information_length && !notification_information)
    return STATUS_INVALID_PARAMETER_3;

  IO_CONTAINER_NOTIF *node =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*node), IO_CONT_TAG_);
  if (!node)
    return STATUS_INSUFFICIENT_RESOURCES;

  node->Magic = IO_CONT_MAGIC_;
  node->NotificationClass = notification_class;
  node->Callback = callback_function;
  if (notification_information &&
      notification_information_length >= sizeof(PVOID) * 2u) {
    node->Events = *(PULONG)((PUCHAR)notification_information + 4);
    node->Context = *(PVOID *)((PUCHAR)notification_information + 8);
  }

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_io_cont_lock);
  InsertTailList(&g_io_cont_list, &node->Links);
  ExfReleasePushLockExclusive(&g_io_cont_lock);
  KeLeaveCriticalRegion();

  *callback_registration = node;
  return STATUS_SUCCESS;
}

void NTAPI IoUnregisterContainerNotification(PVOID callback_registration)
{
  if (!callback_registration)
    return;

  IO_CONTAINER_NOTIF *node = callback_registration;
  BOOLEAN removed = FALSE;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_io_cont_lock);
  if (node->Magic == IO_CONT_MAGIC_) {
    RemoveEntryList(&node->Links);
    node->Magic = 0;
    removed = TRUE;
  }
  ExfReleasePushLockExclusive(&g_io_cont_lock);
  KeLeaveCriticalRegion();

  if (removed)
    ExFreePoolWithTag(node, IO_CONT_TAG_);
}

typedef struct _IO_SESSION_STATE_INFO {
  ULONG SessionId;
  ULONG SessionState;
  BOOLEAN LocalSession;
} IO_SESSION_STATE_INFO;

NTSTATUS NTAPI IoGetContainerInformation(ULONG information_class,
                                         PVOID container_object, PVOID buffer,
                                         ULONG buffer_length)
{
  if (information_class != 0u)
    return STATUS_INVALID_PARAMETER_1_;
  if (!buffer)
    return STATUS_INVALID_PARAMETER_3;
  if (buffer_length < sizeof(IO_SESSION_STATE_INFO))
    return STATUS_INVALID_PARAMETER_4;

  ULONG session_id = 0;
  if (container_object) {
    session_id = *(PULONG)container_object;
  }
  else {
    PEPROCESS proc = PsCurrentProcess();
    session_id = proc ? proc->SessionId : 0;
  }

  IO_SESSION_STATE_INFO *info = buffer;
  info->SessionId = session_id;
  info->SessionState = 2u;
  info->LocalSession =
    (SharedUserData && session_id == SharedUserData->ActiveConsoleId)
      ? TRUE
      : FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoGetDriverDirectory(PDRIVER_OBJECT driver, ULONG type,
                                    ULONG flags, PHANDLE handle)
{
  if (!driver || !handle || flags || type > 2u)
    return STATUS_INVALID_PARAMETER;

  *handle = nullptr;
  UNICODE_STRING path;
  RtlInitUnicodeString(&path, type == 1u
                                ? L"\\SystemRoot\\System32\\drivers"
                                : L"\\SystemRoot\\System32\\config");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &path,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);
  IO_STATUS_BLOCK iosb = {};
  return ZwOpenFile(handle, FILE_READ_DATA | SYNCHRONIZE, &oa, &iosb,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
}

typedef struct _IO_QUERY_INTERFACE_PARAMS {
  const GUID *InterfaceType;
  USHORT Size;
  USHORT Version;
  PVOID Interface;
  PVOID InterfaceSpecificData;
} IO_QUERY_INTERFACE_PARAMS;

NTSTATUS NTAPI IoQueryInterface(PDEVICE_OBJECT target_device,
                                ULONG query_flags, const GUID *interface_type,
                                USHORT size, USHORT version,
                                PVOID interface_out,
                                PVOID interface_specific_data)
{
  (void)query_flags;
  if (!target_device || !interface_type || !interface_out ||
      size < sizeof(PVOID)) {
    return STATUS_INVALID_PARAMETER;
  }

  PDEVICE_OBJECT top = IoGetAttachedDeviceReference(target_device);
  if (!top)
    return STATUS_NO_SUCH_DEVICE;

  PIRP irp = IoAllocateIrp(top->StackSize, FALSE);
  if (!irp) {
    ObDereferenceObject(top);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  KEVENT done;
  IO_STATUS_BLOCK iosb = {};
  KeInitializeEvent(&done, NotificationEvent, FALSE);

  irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
  irp->UserEvent = &done;
  irp->UserIosb = &iosb;
  irp->RequestorMode = KernelMode;
  irp->Tail.Overlay.Thread = PsCurrentThread();

  PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
  stack->MajorFunction = IRP_MJ_PNP;
  stack->MinorFunction = IRP_MN_QUERY_INTERFACE_;
  IO_QUERY_INTERFACE_PARAMS *q =
    (IO_QUERY_INTERFACE_PARAMS *)&stack->Parameters;
  q->InterfaceType = interface_type;
  q->Size = size;
  q->Version = version;
  q->Interface = interface_out;
  q->InterfaceSpecificData = interface_specific_data;

  NTSTATUS status = IofCallDriver(top, irp);
  if (status == STATUS_PENDING) {
    KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
    status = iosb.Status;
  }

  IoFreeIrp(irp);
  ObDereferenceObject(top);
  return status;
}

BOOLEAN NTAPI IoTranslateBusAddress(ULONG interface_type, ULONG bus_number,
                                    PHYSICAL_ADDRESS bus_address,
                                    PULONG address_space,
                                    PPHYSICAL_ADDRESS translated_address)
{
  if (!address_space || !translated_address)
    return FALSE;

  return HalTranslateBusAddress(interface_type, bus_number, bus_address,
                                address_space, translated_address);
}
