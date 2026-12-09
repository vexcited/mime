#include "../ntos.h"

/*
 * the devices that asked for IRP_MJ_SHUTDOWN: the ordinary ones hear of it before the file systems are flushed,
 * the last chance ones after, as windows sends them.
 */
#define DO_SHUTDOWN_REGISTERED 0x00000800

typedef struct SHUTDOWN_ENTRY {
    LIST_ENTRY Link;
    PDEVICE_OBJECT Device;
} SHUTDOWN_ENTRY;

static LIST_ENTRY g_first = {&g_first, &g_first};
static LIST_ENTRY g_last = {&g_last, &g_last};
static KSPIN_LOCK g_lock;

static NTSTATUS add(PLIST_ENTRY list, PDEVICE_OBJECT device)
{
    SHUTDOWN_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), KI_TAG('I', 'o', 'S', 'h'));
    if (!e)
        return STATUS_INSUFFICIENT_RESOURCES;
    ObReferenceObject(device);
    e->Device = device;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    InsertHeadList(list, &e->Link);
    KeReleaseSpinLock(&g_lock, irql);
    device->Flags |= DO_SHUTDOWN_REGISTERED;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoRegisterShutdownNotification(PDEVICE_OBJECT device)
{
    return add(&g_first, device);
}

NTSTATUS NTAPI IoRegisterLastChanceShutdownNotification(PDEVICE_OBJECT device)
{
    return add(&g_last, device);
}

static void remove_device(PLIST_ENTRY list, PDEVICE_OBJECT device)
{
    for (PLIST_ENTRY l = list->Flink; l != list;) {
        SHUTDOWN_ENTRY *e = CONTAINING_RECORD(l, SHUTDOWN_ENTRY, Link);
        l = l->Flink;
        if (e->Device != device)
            continue;
        RemoveEntryList(&e->Link);
        ObDereferenceObject(device);
        ExFreePool(e);
    }
}

void NTAPI IoUnregisterShutdownNotification(PDEVICE_OBJECT device)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    remove_device(&g_first, device);
    remove_device(&g_last, device);
    KeReleaseSpinLock(&g_lock, irql);
    device->Flags &= ~DO_SHUTDOWN_REGISTERED;
}

/* each device in turn, newest first, each irp waited for. */
void IoNotifyShutdown(BOOLEAN last_chance)
{
    PLIST_ENTRY list = last_chance ? &g_last : &g_first;
    for (;;) {
        KIRQL irql;
        KeAcquireSpinLock(&g_lock, &irql);
        SHUTDOWN_ENTRY *e = IsListEmpty(list) ? nullptr : CONTAINING_RECORD(RemoveHeadList(list), SHUTDOWN_ENTRY, Link);
        KeReleaseSpinLock(&g_lock, irql);
        if (!e)
            return;
        KEVENT done;
        KeInitializeEvent(&done, NotificationEvent, FALSE);
        IO_STATUS_BLOCK iosb;
        PIRP irp = IoBuildSynchronousFsdRequest(IRP_MJ_SHUTDOWN, e->Device, nullptr, 0, nullptr, &done, &iosb);
        if (irp && IofCallDriver(e->Device, irp) == STATUS_PENDING)
            KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
        ObDereferenceObject(e->Device);
        ExFreePool(e);
    }
}
