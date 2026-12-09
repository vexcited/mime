#include "../ntos.h"

/*
 * the error log of drivers. an entry is a header of the i/o manager, then the packet the driver fills. written
 * entries wait in a list for the system event log's trace session, which takes them and frees them. windows holds at
 * most 400 KB of entries, so a driver that logs before the session exists or with none at all is refused new ones.
 */
#define IO_TYPE_ERROR_LOG 11
#define ERROR_LOG_ALLOCATION_LIMIT 0x64000
#define ERROR_LOG_TAG KI_TAG('I', 'o', 'E', 'r')

typedef struct _ERROR_LOG_ENTRY {
    USHORT Type;
    USHORT Size;
    LIST_ENTRY ListEntry;
    PDEVICE_OBJECT DeviceObject;
    PDRIVER_OBJECT DriverObject;
    LARGE_INTEGER TimeStamp;
} ERROR_LOG_ENTRY, *PERROR_LOG_ENTRY;
MIME_STATIC_ASSERT(sizeof(ERROR_LOG_ENTRY) == 48, "ERROR_LOG_ENTRY");

typedef struct _WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    void(NTAPI *WorkerRoutine)(PVOID Parameter);
    PVOID Parameter;
} WORK_QUEUE_ITEM, *PWORK_QUEUE_ITEM;
void NTAPI ExQueueWorkItem(PWORK_QUEUE_ITEM item, ULONG type);

static volatile LONG g_allocation;
static KSPIN_LOCK g_lock;
static LIST_ENTRY g_entries = {&g_entries, &g_entries};
static BOOLEAN g_pending;
static WORK_QUEUE_ITEM g_work;

static PVOID allocate_entry(PDEVICE_OBJECT device, PDRIVER_OBJECT driver, UCHAR size)
{
    if ((UCHAR)(size - sizeof(IO_ERROR_LOG_PACKET)) > 0xC0)
        return nullptr;
    ULONG total = ((size + 7u) & ~7u) + sizeof(ERROR_LOG_ENTRY);
    PERROR_LOG_ENTRY entry = nullptr;
    if ((ULONG)__atomic_fetch_add(&g_allocation, (LONG)total, __ATOMIC_ACQ_REL) > ERROR_LOG_ALLOCATION_LIMIT ||
        !(entry = ExAllocatePool2(POOL_FLAG_NON_PAGED, total, ERROR_LOG_TAG))) {
        __atomic_sub_fetch(&g_allocation, (LONG)total, __ATOMIC_ACQ_REL);
        return nullptr;
    }
    if (device)
        ObReferenceObject(device);
    if (driver)
        ObReferenceObject(driver);
    entry->Type = IO_TYPE_ERROR_LOG;
    entry->Size = (USHORT)total;
    entry->DeviceObject = device;
    entry->DriverObject = driver;
    return entry + 1;
}

/* the object is a device or a driver; a device's entry names its driver too. */
PVOID NTAPI IoAllocateErrorLogEntry(PVOID object, UCHAR size)
{
    if (!object)
        return nullptr;
    CSHORT type = *(CSHORT *)object;
    if (type == IO_TYPE_DEVICE)
        return allocate_entry(object, ((PDEVICE_OBJECT)object)->DriverObject, size);
    if (type == IO_TYPE_DRIVER)
        return allocate_entry(nullptr, object, size);
    return nullptr;
}

static void free_entry(PERROR_LOG_ENTRY entry)
{
    if (entry->DeviceObject)
        ObDereferenceObject(entry->DeviceObject);
    if (entry->DriverObject)
        ObDereferenceObject(entry->DriverObject);
    __atomic_sub_fetch(&g_allocation, (LONG)entry->Size, __ATOMIC_ACQ_REL);
    ExFreePool(entry);
}

void NTAPI IoFreeErrorLogEntry(PVOID packet)
{
    free_entry((PERROR_LOG_ENTRY)packet - 1);
}

/* IopErrorLogConnectSession: the system log's session, Eventlog-System, is not one the kernel can write to here. */
static BOOLEAN connect_session(void)
{
    return FALSE;
}

/*
 * IopErrorLogThread: without the session the entries stay where they are, and the next written one tries again,
 * as windows' retry does. with one each entry would be handed over and freed.
 */
static void NTAPI error_log_worker(PVOID parameter)
{
    (void)parameter;
    BOOLEAN connected = connect_session();
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    g_pending = FALSE;
    KeReleaseSpinLock(&g_lock, irql);
    if (!connected)
        return;
    for (;;) {
        irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
        PLIST_ENTRY e = IsListEmpty(&g_entries) ? nullptr : RemoveHeadList(&g_entries);
        KeReleaseSpinLock(&g_lock, irql);
        if (!e)
            break;
        free_entry(CONTAINING_RECORD(e, ERROR_LOG_ENTRY, ListEntry));
    }
}

void NTAPI IoWriteErrorLogEntry(PVOID packet)
{
    PERROR_LOG_ENTRY entry = (PERROR_LOG_ENTRY)packet - 1;
    KeQuerySystemTime(&entry->TimeStamp);
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    InsertTailList(&g_entries, &entry->ListEntry);
    if (!g_pending) {
        g_pending = TRUE;
        g_work.List.Flink = nullptr;
        g_work.WorkerRoutine = error_log_worker;
        g_work.Parameter = nullptr;
        ExQueueWorkItem(&g_work, 1);
    }
    KeReleaseSpinLock(&g_lock, irql);
}
