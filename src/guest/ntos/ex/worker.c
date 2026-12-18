#include "../ntos.h"

typedef void(NTAPI *PWORKER_THREAD_ROUTINE)(PVOID parameter);

/* WORK_QUEUE_ITEM as the wdk lays it out, the driver's own memory. */
typedef struct _WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    PWORKER_THREAD_ROUTINE WorkerRoutine;
    PVOID Parameter;
} WORK_QUEUE_ITEM, *PWORK_QUEUE_ITEM;

typedef void(NTAPI *PIO_WORKITEM_ROUTINE)(PDEVICE_OBJECT device, PVOID context);
struct _IO_WORKITEM;
typedef void(NTAPI *PIO_WORKITEM_ROUTINE_EX)(PVOID io_object, PVOID context, struct _IO_WORKITEM *item);

/* opaque to drivers, who allocate IoSizeofWorkItem bytes for IoInitializeWorkItem. */
typedef struct _IO_WORKITEM {
    WORK_QUEUE_ITEM Item;
    PVOID IoObject;
    PVOID Routine;
    PVOID Context;
    BOOLEAN Extended;
    BOOLEAN Allocated;
} IO_WORKITEM, *PIO_WORKITEM;

/*
 * the system worker threads of ExQueueWorkItem and the io work items over them. windows keeps a queue per priority
 * and grows the threads with the load; here one queue serves every type with a few threads started on first use.
 */
#define WORKER_THREADS 4

static KSPIN_LOCK g_lock;
static LIST_ENTRY g_queue = {&g_queue, &g_queue};
static KSEMAPHORE g_ready;
static LONG g_started;

static void NTAPI worker_thread(PVOID context)
{
    (void)context;
    for (;;) {
        KeWaitForSingleObject(&g_ready, Executive, KernelMode, FALSE, nullptr);
        KIRQL irql;
        KeAcquireSpinLock(&g_lock, &irql);
        PLIST_ENTRY entry = IsListEmpty(&g_queue) ? nullptr : RemoveHeadList(&g_queue);
        KeReleaseSpinLock(&g_lock, irql);
        if (!entry)
            continue;
        PWORK_QUEUE_ITEM item = CONTAINING_RECORD(entry, WORK_QUEUE_ITEM, List);
        /* the item may be freed by its routine, as drivers do. */
        item->List.Flink = nullptr;
        item->WorkerRoutine(item->Parameter);
        if (KiCurrentIrql() != PASSIVE_LEVEL)
            KeLowerIrql(PASSIVE_LEVEL);
    }
}

static void start_workers(void)
{
    LONG expected = 0;
    if (!__atomic_compare_exchange_n(&g_started, &expected, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&g_started, __ATOMIC_ACQUIRE) != 2)
            KiPause();
        return;
    }
    KeInitializeSemaphore(&g_ready, 0, 0x7FFFFFFF);
    for (int i = 0; i < WORKER_THREADS; i++) {
        HANDLE thread;
        if (NT_SUCCESS(PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, nullptr, nullptr, nullptr, worker_thread,
                                            nullptr)))
            ObCloseHandle(thread, KernelMode);
    }
    __atomic_store_n(&g_started, 2, __ATOMIC_RELEASE);
}

void NTAPI ExQueueWorkItem(PWORK_QUEUE_ITEM item, ULONG type)
{
    if (__atomic_load_n(&g_started, __ATOMIC_ACQUIRE) != 2)
        start_workers();
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    InsertTailList(&g_queue, &item->List);
    KeReleaseSpinLock(&g_lock, irql);
    KeReleaseSemaphore(&g_ready, 0, 1, FALSE);
}

/* the object the item holds a reference on while it waits and runs, so its driver cannot unload under it. */
static void NTAPI io_worker(PVOID parameter)
{
    PIO_WORKITEM item = parameter;
    PVOID object = item->IoObject;
    if (item->Extended)
        ((PIO_WORKITEM_ROUTINE_EX)item->Routine)(object, item->Context, item);
    else
        ((PIO_WORKITEM_ROUTINE)item->Routine)(object, item->Context);
    ObDereferenceObject(object);
}

ULONG NTAPI IoSizeofWorkItem(void)
{
    return sizeof(IO_WORKITEM);
}

void NTAPI IoInitializeWorkItem(PVOID io_object, PIO_WORKITEM item)
{
    memset(item, 0, sizeof(*item));
    item->IoObject = io_object;
}

void NTAPI IoUninitializeWorkItem(PIO_WORKITEM item)
{
  if (!item)
    return;
  item->IoObject = nullptr;
  item->Routine = nullptr;
  item->Context = nullptr;
  item->Extended = FALSE;
}

PIO_WORKITEM NTAPI IoAllocateWorkItem(PDEVICE_OBJECT device)
{
    PIO_WORKITEM item = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*item), KI_TAG('I', 'o', 'W', 'k'));
    if (item) {
        IoInitializeWorkItem(device, item);
        item->Allocated = TRUE;
    }
    return item;
}

void NTAPI IoFreeWorkItem(PIO_WORKITEM item)
{
    if (item)
        ExFreePool(item);
}

static void queue_io(PIO_WORKITEM item, PVOID routine, BOOLEAN extended, ULONG type, PVOID context)
{
    ObReferenceObject(item->IoObject);
    item->Routine = routine;
    item->Extended = extended;
    item->Context = context;
    item->Item.WorkerRoutine = io_worker;
    item->Item.Parameter = item;
    ExQueueWorkItem(&item->Item, type);
}

void NTAPI IoQueueWorkItem(PIO_WORKITEM item, PIO_WORKITEM_ROUTINE routine, ULONG type, PVOID context)
{
    queue_io(item, (PVOID)routine, FALSE, type, context);
}

void NTAPI IoQueueWorkItemEx(PIO_WORKITEM item, PIO_WORKITEM_ROUTINE_EX routine, ULONG type, PVOID context)
{
    queue_io(item, (PVOID)routine, TRUE, type, context);
}

BOOLEAN NTAPI IoTryQueueWorkItem(PIO_WORKITEM item, PIO_WORKITEM_ROUTINE_EX routine, ULONG type, PVOID context)
{
    queue_io(item, (PVOID)routine, TRUE, type, context);
    return TRUE;
}
