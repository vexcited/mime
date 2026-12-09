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

/* the start of the system closes the boot driver callbacks. */
void IopCloseBootDriverCallbacks(void)
{
    g_boot_driver_callbacks_closed = TRUE;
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

/* only the setup of the crash dump stack may load its drivers, and mime has none. */
NTSTATUS NTAPI IoLoadCrashDumpDriver(PVOID a, PVOID b, PVOID c)
{
    (void)a, (void)b, (void)c;
    return STATUS_NOT_IMPLEMENTED;
}

/* ------------------------------------------------------------------ driver proxies, which windows 26300 lacks too */

NTSTATUS NTAPI IoCreateDriverProxyExtension(PVOID driver, PVOID parameters, PVOID *extension)
{
    (void)driver, (void)parameters;
    *extension = nullptr;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI IoDriverProxyCreateHotSwappableWorkerThread(void)
{
    return STATUS_NOT_SUPPORTED;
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
