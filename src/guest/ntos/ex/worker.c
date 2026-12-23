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
    volatile LONG Queued;
} IO_WORKITEM, *PIO_WORKITEM;

/* an unused worker past the first ones ends after ten seconds. */
#define WORKER_THREADS_MIN 4
#define WORKER_THREADS_MAX 64
#define WORKER_IDLE_TIMEOUT (-100000000ll)

typedef struct EX_WORK_QUEUE {
  KSPIN_LOCK Lock;
  LIST_ENTRY Items;
  KSEMAPHORE Ready;
  ULONG Count;
  ULONG Threads;
  ULONG Idle;
  BOOLEAN Started;
} EX_WORK_QUEUE;

enum { CRITICAL_QUEUE, DELAYED_QUEUE, HYPER_CRITICAL_QUEUE, WORK_QUEUE_COUNT };

#define EMPTY_WORK_QUEUE(i)                                       \
  {                                                               \
    .Items = { &g_queues[i].Items, &g_queues[i].Items }           \
  }

static EX_WORK_QUEUE g_queues[WORK_QUEUE_COUNT] = {
  [CRITICAL_QUEUE] = EMPTY_WORK_QUEUE(CRITICAL_QUEUE),
  [DELAYED_QUEUE] = EMPTY_WORK_QUEUE(DELAYED_QUEUE),
  [HYPER_CRITICAL_QUEUE] = EMPTY_WORK_QUEUE(HYPER_CRITICAL_QUEUE),
};

/* the priorities of ExpBuiltinPriorities, by WORK_QUEUE_TYPE. */
static const UCHAR g_priorities[] = {13, 12, 15, 8, 7, 18, 14};

static EX_WORK_QUEUE *queue_of(ULONG type)
{
  ULONG priority = 12;
  if (type < RTL_NUMBER_OF(g_priorities))
    priority = g_priorities[type];
  else if (type >= 32)
    priority = type - 32;

  if (priority > 13)
    return &g_queues[HYPER_CRITICAL_QUEUE];
  return &g_queues[priority == 13 ? CRITICAL_QUEUE : DELAYED_QUEUE];
}

static void NTAPI worker_thread(PVOID context);

/* the caller already counted the thread. */
static void start_worker(EX_WORK_QUEUE *queue)
{
  HANDLE thread;
  if (NT_SUCCESS(PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, nullptr,
                                      nullptr, nullptr, worker_thread,
                                      queue))) {
    ObCloseHandle(thread, KernelMode);
    return;
  }

  KIRQL irql;
  KeAcquireSpinLock(&queue->Lock, &irql);
  queue->Threads--;
  KeReleaseSpinLock(&queue->Lock, irql);
}

/* whether the worker got woken for an item, FALSE when it has to end. */
static BOOLEAN wait_for_item(EX_WORK_QUEUE *queue)
{
  LARGE_INTEGER timeout = {.QuadPart = WORKER_IDLE_TIMEOUT};
  KIRQL irql;
  for (;;) {
    KeAcquireSpinLock(&queue->Lock, &irql);
    queue->Idle++;
    BOOLEAN extra = queue->Threads > WORKER_THREADS_MIN;
    KeReleaseSpinLock(&queue->Lock, irql);

    NTSTATUS status = KeWaitForSingleObject(&queue->Ready, Executive,
                                            KernelMode, FALSE,
                                            extra ? &timeout : nullptr);
    if (status != STATUS_TIMEOUT)
      return TRUE;

    KeAcquireSpinLock(&queue->Lock, &irql);
    queue->Idle--;
    BOOLEAN leave = queue->Threads > WORKER_THREADS_MIN;
    if (leave)
      queue->Threads--;
    KeReleaseSpinLock(&queue->Lock, irql);
    if (leave)
      return FALSE;
  }
}

static void NTAPI worker_thread(PVOID context)
{
  EX_WORK_QUEUE *queue = context;
  while (wait_for_item(queue)) {
    KIRQL irql;
    KeAcquireSpinLock(&queue->Lock, &irql);
    queue->Idle--;
    PLIST_ENTRY entry = RemoveHeadList(&queue->Items);
    queue->Count--;
    PWORK_QUEUE_ITEM item = CONTAINING_RECORD(entry, WORK_QUEUE_ITEM, List);
    /* the item may be freed by its routine, as drivers do. */
    item->List.Flink = nullptr;
    /* one worker stays free, so items that block never hold up the others. */
    BOOLEAN grow = !queue->Idle && queue->Threads < WORKER_THREADS_MAX;
    if (grow)
      queue->Threads++;
    KeReleaseSpinLock(&queue->Lock, irql);

    if (grow)
      start_worker(queue);

    KiInvokeCallback4((PVOID)item->WorkerRoutine, FALSE,
                      (ULONG_PTR)item->Parameter, 0, 0, 0);
    if (KiCurrentIrql() != PASSIVE_LEVEL)
      KeLowerIrql(PASSIVE_LEVEL);
  }
}

void ExpInitializeWorkers(void)
{
  for (ULONG i = 0; i < WORK_QUEUE_COUNT; i++) {
    EX_WORK_QUEUE *queue = &g_queues[i];
    KIRQL irql;
    KeAcquireSpinLock(&queue->Lock, &irql);
    KeInitializeSemaphore(&queue->Ready, (LONG)queue->Count, 0x7FFFFFFF);
    queue->Started = TRUE;
    queue->Threads = WORKER_THREADS_MIN;
    KeReleaseSpinLock(&queue->Lock, irql);

    for (ULONG n = 0; n < WORKER_THREADS_MIN; n++)
      start_worker(queue);
  }
}

/* until the workers start the items only wait in their queue. */
BOOLEAN ExpWorkersStarted(void)
{
  return __atomic_load_n(&g_queues[WORK_QUEUE_COUNT - 1].Started,
                         __ATOMIC_ACQUIRE);
}

void NTAPI ExQueueWorkItem(PWORK_QUEUE_ITEM item, ULONG type)
{
  EX_WORK_QUEUE *queue = queue_of(type);
  KIRQL irql;
  KeAcquireSpinLock(&queue->Lock, &irql);
  InsertTailList(&queue->Items, &item->List);
  queue->Count++;
  BOOLEAN started = queue->Started;
  KeReleaseSpinLock(&queue->Lock, irql);
  if (started)
    KeReleaseSemaphore(&queue->Ready, 0, 1, FALSE);
}

/* the object the item holds a reference on while it waits and runs, so its driver cannot unload under it. */
static void NTAPI io_worker(PVOID parameter)
{
    PIO_WORKITEM item = parameter;
    PVOID object = item->IoObject;
    /* the routine may queue the item again or free it. */
    __atomic_store_n(&item->Queued, FALSE, __ATOMIC_RELEASE);
    if (item->Extended) {
      KiInvokeCallback4(item->Routine, FALSE, (ULONG_PTR)object,
                        (ULONG_PTR)item->Context, (ULONG_PTR)item, 0);
    }
    else {
      KiInvokeCallback4(item->Routine, FALSE, (ULONG_PTR)object,
                        (ULONG_PTR)item->Context, 0, 0);
    }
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

/* WORKER_INVALID, an item let go of while it waits for a worker. */
static void check_not_queued(PIO_WORKITEM item)
{
  if (__atomic_load_n(&item->Queued, __ATOMIC_ACQUIRE))
    KeBugCheckEx(0xE4, 2, (ULONG_PTR)item, (ULONG_PTR)&item->Routine, 0);
}

void NTAPI IoUninitializeWorkItem(PIO_WORKITEM item)
{
  if (!item)
    return;
  check_not_queued(item);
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
  if (!item)
    return;
  check_not_queued(item);
  ExFreePool(item);
}

static BOOLEAN try_queue_io(PIO_WORKITEM item, PVOID routine, BOOLEAN extended,
                            ULONG type, PVOID context)
{
  if (__atomic_exchange_n(&item->Queued, TRUE, __ATOMIC_ACQ_REL))
    return FALSE;

  ObReferenceObject(item->IoObject);
  item->Routine = routine;
  item->Extended = extended;
  item->Context = context;
  item->Item.WorkerRoutine = io_worker;
  item->Item.Parameter = item;
  ExQueueWorkItem(&item->Item, type);
  return TRUE;
}

static void queue_io(PIO_WORKITEM item, PVOID routine, BOOLEAN extended,
                     ULONG type, PVOID context)
{
  if (!try_queue_io(item, routine, extended, type, context))
    KeBugCheckEx(0xE4, 1, (ULONG_PTR)item, type, 0);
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
  return try_queue_io(item, (PVOID)routine, TRUE, type, context);
}
