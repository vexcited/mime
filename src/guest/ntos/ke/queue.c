#include "../ntos.h"

void NTAPI KeAcquireInStackQueuedSpinLockForDpc(PKSPIN_LOCK lock, PKLOCK_QUEUE_HANDLE handle);
void NTAPI KeReleaseInStackQueuedSpinLockForDpc(PKLOCK_QUEUE_HANDLE handle);
void FASTCALL KeAcquireInStackQueuedSpinLock(PKSPIN_LOCK lock, PKLOCK_QUEUE_HANDLE handle);
void FASTCALL KeReleaseInStackQueuedSpinLock(PKLOCK_QUEUE_HANDLE handle);

/*
 * queues: a dispatcher object whose signal state counts its entries. a thread in KeRemoveQueueEx waits on it with the
 * reason WrQueue, and the wait that is satisfied takes one entry's count for it, see acquire_object in wait.c, so an
 * insert wakes one remover per entry and the woken one finds its entry still there. the concurrency of the queue is
 * recorded and not enforced: threads that took an entry are not counted against MaximumCount, as the scheduler has no
 * hook that tells a queue when one of them blocks.
 */

void NTAPI KeInitializeQueue(PRKQUEUE queue, ULONG count)
{
    queue->Header.Type = QueueObject;
    queue->Header.Signalling = 0;
    queue->Header.Size = sizeof(KQUEUE) / sizeof(LONG);
    queue->Header.Reserved1 = 0;
    queue->Header.SignalState = 0;
    InitializeListHead(&queue->Header.WaitListHead);
    InitializeListHead(&queue->EntryListHead);
    InitializeListHead(&queue->ThreadListHead);
    queue->CurrentCount = 0;
    queue->MaximumCount = count ? count : KeNumberProcessors;
}

LONG NTAPI KeReadStateQueue(PRKQUEUE queue)
{
    return queue->Header.SignalState;
}

static LONG insert_queue(PRKQUEUE queue, PLIST_ENTRY entry, BOOLEAN head)
{
    ULONG64 s = KiAcquireDispatcherLock();
    LONG old = queue->Header.SignalState;
    if (head)
        InsertHeadList(&queue->EntryListHead, entry);
    else
        InsertTailList(&queue->EntryListHead, entry);
    queue->Header.SignalState = old + 1;
    KiSignalWaiters(&queue->Header, 0);
    KiReleaseDispatcherLock(s);
    return old;
}

LONG NTAPI KeInsertQueue(PRKQUEUE queue, PLIST_ENTRY entry)
{
    return insert_queue(queue, entry, FALSE);
}

LONG NTAPI KeInsertHeadQueue(PRKQUEUE queue, PLIST_ENTRY entry)
{
    return insert_queue(queue, entry, TRUE);
}

/*
 * up to count entries, the first one waited for. a wait that ends without one puts its status in the first slot, cast
 * to an entry, as windows does: STATUS_TIMEOUT, STATUS_USER_APC, STATUS_ALERTED or STATUS_ABANDONED.
 */
ULONG NTAPI KeRemoveQueueEx(PRKQUEUE queue, KPROCESSOR_MODE mode, BOOLEAN alertable, PLARGE_INTEGER timeout,
                            PLIST_ENTRY *entries, ULONG count)
{
    if (!count)
        return 0;
    PVOID objects[1] = {queue};
    NTSTATUS status = KiWaitObjects(1, objects, WaitAny, WrQueue, mode, alertable, timeout, nullptr);
    if (status != STATUS_WAIT_0) {
        entries[0] = (PLIST_ENTRY)(ULONG_PTR)(ULONG)status;
        return 1;
    }
    ULONG64 s = KiAcquireDispatcherLock();
    ULONG n = 0;
    /* the entry the wait took the count of, which only a rundown since can have taken away. */
    if (!IsListEmpty(&queue->EntryListHead))
        entries[n++] = RemoveHeadList(&queue->EntryListHead);
    while (n && n < count && queue->Header.SignalState > 0 && !IsListEmpty(&queue->EntryListHead)) {
        entries[n++] = RemoveHeadList(&queue->EntryListHead);
        queue->Header.SignalState--;
    }
    KiReleaseDispatcherLock(s);
    if (!n) {
        entries[0] = (PLIST_ENTRY)(ULONG_PTR)(ULONG)STATUS_ABANDONED;
        return 1;
    }
    return n;
}

PLIST_ENTRY NTAPI KeRemoveQueue(PRKQUEUE queue, KPROCESSOR_MODE mode, PLARGE_INTEGER timeout)
{
    PLIST_ENTRY entry = nullptr;
    KeRemoveQueueEx(queue, mode, FALSE, timeout, &entry, 1);
    return entry;
}

/* the entries left, linked to one another without the head, and the queue empty. */
PLIST_ENTRY NTAPI KeRundownQueue(PRKQUEUE queue)
{
    ULONG64 s = KiAcquireDispatcherLock();
    PLIST_ENTRY first = nullptr;
    if (!IsListEmpty(&queue->EntryListHead)) {
        first = queue->EntryListHead.Flink;
        PLIST_ENTRY last = queue->EntryListHead.Blink;
        last->Flink = first;
        first->Blink = last;
        InitializeListHead(&queue->EntryListHead);
        queue->Header.SignalState = 0;
    }
    while (!IsListEmpty(&queue->ThreadListHead))
        InitializeListHead(RemoveHeadList(&queue->ThreadListHead));
    KiReleaseDispatcherLock(s);
    return first;
}

/*
 * device queues. Busy is the low byte of a word whose upper 56 bits are a hint, the entry before the last one taken by
 * key, which the next search by key starts from.
 */
static PKDEVICE_QUEUE_ENTRY queue_hint(PKDEVICE_QUEUE queue)
{
    return (PKDEVICE_QUEUE_ENTRY)(ULONG_PTR)queue->Hint;
}

static void set_hint(PKDEVICE_QUEUE queue, PKDEVICE_QUEUE_ENTRY hint)
{
    queue->Hint = (LONG64)(ULONG_PTR)hint;
}

/* an entry taken out by any other way must not stay the hint. */
static void unlink_entry(PKDEVICE_QUEUE queue, PKDEVICE_QUEUE_ENTRY entry)
{
    RemoveEntryList(&entry->DeviceListEntry);
    entry->Inserted = FALSE;
    if (queue_hint(queue) == entry)
        set_hint(queue, nullptr);
}

void NTAPI KeInitializeDeviceQueue(PKDEVICE_QUEUE queue)
{
    queue->Type = DeviceQueueObject;
    queue->Size = sizeof(KDEVICE_QUEUE);
    InitializeListHead(&queue->DeviceListHead);
    KeInitializeSpinLock(&queue->Lock);
    queue->Hint = 0;
}

/* FALSE when the queue was idle: it is busy now and the caller starts the entry itself. */
BOOLEAN NTAPI KeInsertDeviceQueue(PKDEVICE_QUEUE queue, PKDEVICE_QUEUE_ENTRY entry)
{
    KLOCK_QUEUE_HANDLE handle;
    KeAcquireInStackQueuedSpinLockForDpc(&queue->Lock, &handle);
    BOOLEAN inserted = queue->Busy;
    queue->Busy = TRUE;
    if (inserted)
        InsertTailList(&queue->DeviceListHead, &entry->DeviceListEntry);
    entry->Inserted = inserted;
    KeReleaseInStackQueuedSpinLockForDpc(&handle);
    return inserted;
}

BOOLEAN NTAPI KeInsertByKeyDeviceQueue(PKDEVICE_QUEUE queue, PKDEVICE_QUEUE_ENTRY entry, ULONG key)
{
    entry->SortKey = key;
    KLOCK_QUEUE_HANDLE handle;
    KeAcquireInStackQueuedSpinLockForDpc(&queue->Lock, &handle);
    BOOLEAN inserted = queue->Busy;
    queue->Busy = TRUE;
    if (inserted) {
        /* after every entry of the same or a lower key. */
        PLIST_ENTRY next = &queue->DeviceListHead;
        if (!IsListEmpty(next) &&
            key < CONTAINING_RECORD(next->Blink, KDEVICE_QUEUE_ENTRY, DeviceListEntry)->SortKey) {
            do
                next = next->Flink;
            while (key >= CONTAINING_RECORD(next, KDEVICE_QUEUE_ENTRY, DeviceListEntry)->SortKey);
        }
        InsertTailList(next, &entry->DeviceListEntry);
    }
    entry->Inserted = inserted;
    KeReleaseInStackQueuedSpinLockForDpc(&handle);
    return inserted;
}

/* the first entry, or none, and then the queue is no longer busy. */
PKDEVICE_QUEUE_ENTRY NTAPI KeRemoveDeviceQueue(PKDEVICE_QUEUE queue)
{
    KLOCK_QUEUE_HANDLE handle;
    KeAcquireInStackQueuedSpinLockForDpc(&queue->Lock, &handle);
    PKDEVICE_QUEUE_ENTRY entry = nullptr;
    if (IsListEmpty(&queue->DeviceListHead)) {
        queue->Busy = FALSE;
    } else {
        entry = CONTAINING_RECORD(queue->DeviceListHead.Flink, KDEVICE_QUEUE_ENTRY, DeviceListEntry);
        unlink_entry(queue, entry);
    }
    KeReleaseInStackQueuedSpinLockForDpc(&handle);
    return entry;
}

/* the first entry of a key at or above the given one, or the first of all when every key is below it. */
static PKDEVICE_QUEUE_ENTRY find_by_key(PKDEVICE_QUEUE queue, ULONG key)
{
    PLIST_ENTRY head = &queue->DeviceListHead;
    if (CONTAINING_RECORD(head->Blink, KDEVICE_QUEUE_ENTRY, DeviceListEntry)->SortKey < key)
        return CONTAINING_RECORD(head->Flink, KDEVICE_QUEUE_ENTRY, DeviceListEntry);
    PKDEVICE_QUEUE_ENTRY hint = queue_hint(queue);
    PLIST_ENTRY e = hint && key > hint->SortKey ? &hint->DeviceListEntry : head->Flink;
    while (key > CONTAINING_RECORD(e, KDEVICE_QUEUE_ENTRY, DeviceListEntry)->SortKey)
        e = e->Flink;
    return CONTAINING_RECORD(e, KDEVICE_QUEUE_ENTRY, DeviceListEntry);
}

PKDEVICE_QUEUE_ENTRY NTAPI KeRemoveByKeyDeviceQueue(PKDEVICE_QUEUE queue, ULONG key)
{
    KLOCK_QUEUE_HANDLE handle;
    KeAcquireInStackQueuedSpinLockForDpc(&queue->Lock, &handle);
    PKDEVICE_QUEUE_ENTRY entry = nullptr;
    if (IsListEmpty(&queue->DeviceListHead)) {
        queue->Busy = FALSE;
    } else {
        entry = find_by_key(queue, key);
        PLIST_ENTRY before = entry->DeviceListEntry.Blink;
        RemoveEntryList(&entry->DeviceListEntry);
        entry->Inserted = FALSE;
        set_hint(queue, before != &queue->DeviceListHead
                            ? CONTAINING_RECORD(before, KDEVICE_QUEUE_ENTRY, DeviceListEntry)
                            : nullptr);
    }
    KeReleaseInStackQueuedSpinLockForDpc(&handle);
    return entry;
}

/* as by key, but nothing at all from a queue that is not busy. */
PKDEVICE_QUEUE_ENTRY NTAPI KeRemoveByKeyDeviceQueueIfBusy(PKDEVICE_QUEUE queue, ULONG key)
{
    KLOCK_QUEUE_HANDLE handle;
    KeAcquireInStackQueuedSpinLockForDpc(&queue->Lock, &handle);
    PKDEVICE_QUEUE_ENTRY entry = nullptr;
    if (queue->Busy) {
        if (IsListEmpty(&queue->DeviceListHead)) {
            queue->Busy = FALSE;
        } else {
            PLIST_ENTRY e = queue->DeviceListHead.Flink;
            while (e != &queue->DeviceListHead &&
                   key > CONTAINING_RECORD(e, KDEVICE_QUEUE_ENTRY, DeviceListEntry)->SortKey)
                e = e->Flink;
            if (e == &queue->DeviceListHead)
                e = queue->DeviceListHead.Flink;
            entry = CONTAINING_RECORD(e, KDEVICE_QUEUE_ENTRY, DeviceListEntry);
            unlink_entry(queue, entry);
        }
    }
    KeReleaseInStackQueuedSpinLockForDpc(&handle);
    return entry;
}

BOOLEAN NTAPI KeRemoveEntryDeviceQueue(PKDEVICE_QUEUE queue, PKDEVICE_QUEUE_ENTRY entry)
{
    KLOCK_QUEUE_HANDLE handle;
    KeAcquireInStackQueuedSpinLock(&queue->Lock, &handle);
    BOOLEAN inserted = entry->Inserted;
    if (inserted)
        unlink_entry(queue, entry);
    KeReleaseInStackQueuedSpinLock(&handle);
    return inserted;
}
