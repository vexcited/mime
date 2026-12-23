#include "../ntos.h"

/*
 * the plug and play routines of drivers. device interfaces are the ones of mime's device tree in io/pnp.c, and a driver
 * hears of them as windows tells it: the ones there at registration at once, the later arrivals and removals from a
 * system worker.
 */
#define STATUS_INVALID_DEVICE_REQUEST_ ((NTSTATUS)0xC0000010L)
#define PNP_DETECTED_FATAL_ERROR 0xCA
#define PNP_TAG KI_TAG('P', 'n', 'p', 'N')

typedef struct _WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    void(NTAPI *WorkerRoutine)(PVOID parameter);
    PVOID Parameter;
} WORK_QUEUE_ITEM;
NTKERNELAPI void NTAPI ExQueueWorkItem(WORK_QUEUE_ITEM *item, ULONG type);

static const GUID g_arrival = {0xcb3a4004, 0x46f0, 0x11d0, {0xb0, 0x8f, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3f}};
static const GUID g_removal = {0xcb3a4005, 0x46f0, 0x11d0, {0xb0, 0x8f, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3f}};

#define EVENT_CATEGORY_HARDWARE_PROFILE 1
#define EVENT_CATEGORY_DEVICE_INTERFACE 2
#define EVENT_CATEGORY_TARGET_DEVICE 3
#define EVENT_CATEGORY_SOFT_RESTART 4
#define PNPNOTIFY_INCLUDE_EXISTING 1

typedef NTSTATUS(NTAPI *PNP_CALLBACK)(PVOID notification, PVOID context);

typedef struct _DEVICE_INTERFACE_CHANGE_NOTIFICATION {
    USHORT Version;
    USHORT Size;
    GUID Event;
    GUID InterfaceClassGuid;
    PUNICODE_STRING SymbolicLinkName;
} DEVICE_INTERFACE_CHANGE_NOTIFICATION;

typedef struct _PNP_ENTRY {
    LIST_ENTRY Links;
    ULONG Category;
    GUID Class;
    PFILE_OBJECT Target;
    PDRIVER_OBJECT Driver;
    PNP_CALLBACK Callback;
    PVOID Context;
    volatile LONG Refs; /* the list's, and one per callback running. */
    BOOLEAN Unregistered;
    KEVENT Idle;
} PNP_ENTRY;

typedef struct _PNP_CHANGE {
    WORK_QUEUE_ITEM Item;
    GUID Class;
    BOOLEAN Arrival;
    UNICODE_STRING Link;
    WCHAR Buffer[1];
} PNP_CHANGE;

static LIST_ENTRY g_entries = {&g_entries, &g_entries};
static KSPIN_LOCK g_lock;

static BOOLEAN is_pdo(PDEVICE_OBJECT device)
{
  return device && device->DeviceObjectExtension &&
         ((PDEVOBJ_EXTENSION)device->DeviceObjectExtension)->DeviceNode;
}

static void require_valid_device(PDEVICE_OBJECT device)
{
  if (!device || !device->DeviceObjectExtension)
    KeBugCheckEx(PNP_DETECTED_FATAL_ERROR, 2, (ULONG_PTR)device, 0, 0);
}

static void release(PNP_ENTRY *e)
{
    LONG left = __atomic_sub_fetch(&e->Refs, 1, __ATOMIC_ACQ_REL);
    if (!left)
        ExFreePoolWithTag(e, PNP_TAG);
    else if (left == 1 && e->Unregistered)
        KeSetEvent(&e->Idle, IO_NO_INCREMENT, FALSE);
}

static void notify_interface(PNP_ENTRY *e, const GUID *klass, PUNICODE_STRING link, BOOLEAN arrival)
{
    DEVICE_INTERFACE_CHANGE_NOTIFICATION n = {1, sizeof(n), arrival ? g_arrival : g_removal, *klass, link};
    e->Callback(&n, e->Context);
}

/* from a system worker: every registration for the class, each held while its callback runs. */
static void NTAPI deliver(PVOID parameter)
{
    PNP_CHANGE *change = parameter;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (PLIST_ENTRY l = g_entries.Flink; l != &g_entries;) {
        PNP_ENTRY *e = CONTAINING_RECORD(l, PNP_ENTRY, Links);
        if (e->Unregistered || e->Category != EVENT_CATEGORY_DEVICE_INTERFACE ||
            memcmp(&e->Class, &change->Class, sizeof(GUID))) {
            l = l->Flink;
            continue;
        }
        __atomic_add_fetch(&e->Refs, 1, __ATOMIC_ACQ_REL);
        KeReleaseSpinLock(&g_lock, irql);
        notify_interface(e, &change->Class, &change->Link, change->Arrival);
        KeAcquireSpinLock(&g_lock, &irql);
        l = l->Flink;
        release(e);
    }
    KeReleaseSpinLock(&g_lock, irql);
    ExFreePoolWithTag(change, PNP_TAG);
}

/* io/pnp.c, with its lock held: an interface came or went. the path has no prefix. */
void IopPnpInterfaceChanged(const GUID *klass, PCWSTR path, BOOLEAN arrival)
{
    if (IsListEmpty(&g_entries))
        return;
    SIZE_T chars = 4 + wcslen(path);
    PNP_CHANGE *change = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*change) + chars * sizeof(WCHAR), PNP_TAG);
    if (!change)
        return;
    change->Class = *klass;
    change->Arrival = arrival;
    memcpy(change->Buffer, L"\\??\\", 4 * sizeof(WCHAR));
    wcscpy(change->Buffer + 4, path);
    RtlInitUnicodeString(&change->Link, change->Buffer);
    change->Item.WorkerRoutine = deliver;
    change->Item.Parameter = change;
    ExQueueWorkItem(&change->Item, 1 /* DelayedWorkQueue */);
}

typedef struct _TARGET_DEVICE_CUSTOM_NOTIFICATION {
    USHORT Version;
    USHORT Size;
    GUID Event;
    PFILE_OBJECT FileObject;
    LONG NameBufferOffset;
    UCHAR CustomDataBuffer[1];
} TARGET_DEVICE_CUSTOM_NOTIFICATION;

typedef struct _VOLUME_EVENT {
    WORK_QUEUE_ITEM Item;
    PDEVICE_OBJECT Volume;
    TARGET_DEVICE_CUSTOM_NOTIFICATION Notification;
} VOLUME_EVENT;

/*
 * a volume's event to the registrations whose target was opened on the same volume, each told with its own file
 * object; with no device nodes the volume stands for the target device.
 */
static void tell_volume(PDEVICE_OBJECT volume, TARGET_DEVICE_CUSTOM_NOTIFICATION *n)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (PLIST_ENTRY l = g_entries.Flink; l != &g_entries;) {
        PNP_ENTRY *e = CONTAINING_RECORD(l, PNP_ENTRY, Links);
        if (e->Unregistered || e->Category != EVENT_CATEGORY_TARGET_DEVICE || e->Target->DeviceObject != volume) {
            l = l->Flink;
            continue;
        }
        __atomic_add_fetch(&e->Refs, 1, __ATOMIC_ACQ_REL);
        KeReleaseSpinLock(&g_lock, irql);
        n->FileObject = e->Target;
        e->Callback(n, e->Context);
        KeAcquireSpinLock(&g_lock, &irql);
        l = l->Flink;
        release(e);
    }
    KeReleaseSpinLock(&g_lock, irql);
}

static void NTAPI deliver_volume(PVOID parameter)
{
    VOLUME_EVENT *v = parameter;
    tell_volume(v->Volume, &v->Notification);
    ObDereferenceObject(v->Volume);
    ExFreePoolWithTag(v, PNP_TAG);
}

/* the dismount and lock events are told before the call returns, the others from a system worker. */
NTSTATUS IopPnpReportVolumeEvent(PDEVICE_OBJECT volume, PVOID notification, BOOLEAN wait)
{
    TARGET_DEVICE_CUSTOM_NOTIFICATION *n = notification;
    if (n->Size < FIELD_OFFSET(TARGET_DEVICE_CUSTOM_NOTIFICATION, CustomDataBuffer))
        return STATUS_INVALID_PARAMETER;
    if (wait) {
        tell_volume(volume, n);
        return STATUS_SUCCESS;
    }
    VOLUME_EVENT *v = ExAllocatePool2(POOL_FLAG_NON_PAGED, FIELD_OFFSET(VOLUME_EVENT, Notification) + n->Size, PNP_TAG);
    if (!v)
        return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(&v->Notification, n, n->Size);
    v->Volume = volume;
    ObReferenceObject(volume);
    v->Item.WorkerRoutine = deliver_volume;
    v->Item.Parameter = v;
    ExQueueWorkItem(&v->Item, 1 /* DelayedWorkQueue */);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI existing_interface(PVOID context, PCWSTR path)
{
    void **args = context;
    PNP_ENTRY *e = args[0];
    WCHAR buffer[IOP_INTERFACE_CHARS + 4];
    _snwprintf(buffer, RTL_NUMBER_OF(buffer), L"\\??\\%s", path);
    UNICODE_STRING link;
    RtlInitUnicodeString(&link, buffer);
    notify_interface(e, &e->Class, &link, TRUE);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoRegisterPlugPlayNotification(ULONG category, ULONG flags, PVOID data, PDRIVER_OBJECT driver,
                                              PNP_CALLBACK callback, PVOID context, PVOID *entry)
{
    if (category != EVENT_CATEGORY_HARDWARE_PROFILE && category != EVENT_CATEGORY_DEVICE_INTERFACE &&
        category != EVENT_CATEGORY_TARGET_DEVICE && category != EVENT_CATEGORY_SOFT_RESTART)
        return STATUS_INVALID_PARAMETER;
    PNP_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), PNP_TAG);
    if (!e)
        return STATUS_INSUFFICIENT_RESOURCES;
    e->Category = category;
    e->Callback = callback;
    e->Context = context;
    e->Driver = driver;
    e->Refs = 1;
    KeInitializeEvent(&e->Idle, NotificationEvent, FALSE);
    ObReferenceObject(driver);
    if (category == EVENT_CATEGORY_DEVICE_INTERFACE)
        e->Class = *(const GUID *)data;
    if (category == EVENT_CATEGORY_TARGET_DEVICE) {
        e->Target = data;
        ObReferenceObject(e->Target);
    }
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    InsertTailList(&g_entries, &e->Links);
    KeReleaseSpinLock(&g_lock, irql);
    if (category == EVENT_CATEGORY_DEVICE_INTERFACE && (flags & PNPNOTIFY_INCLUDE_EXISTING)) {
        void *args[1] = {e};
        IopPnpEachInterface(&e->Class, existing_interface, args);
    }
    *entry = e;
    return STATUS_SUCCESS;
}

static NTSTATUS unregister(PVOID entry, BOOLEAN wait)
{
    PNP_ENTRY *e = entry;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    if (e->Unregistered) {
        KeReleaseSpinLock(&g_lock, irql);
        return STATUS_INVALID_PARAMETER;
    }
    e->Unregistered = TRUE;
    RemoveEntryList(&e->Links);
    BOOLEAN running = __atomic_load_n(&e->Refs, __ATOMIC_ACQUIRE) > 1;
    KeReleaseSpinLock(&g_lock, irql);
    /* a callback that unregisters itself cannot wait for itself. */
    if (wait && running && KeGetCurrentIrql() == PASSIVE_LEVEL)
        KeWaitForSingleObject(&e->Idle, Executive, KernelMode, FALSE, nullptr);
    if (e->Target)
        ObDereferenceObject(e->Target);
    ObDereferenceObject(e->Driver);
    release(e);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoUnregisterPlugPlayNotification(PVOID entry)
{
    return unregister(entry, FALSE);
}

NTSTATUS NTAPI IoUnregisterPlugPlayNotificationEx(PVOID entry)
{
    return unregister(entry, TRUE);
}

NTSTATUS NTAPI IoGetDeviceInterfaces(const GUID *klass, PDEVICE_OBJECT pdo,
                                     ULONG flags, PWSTR *list)
{
  *list = nullptr;
  if (pdo && !is_pdo(pdo))
    return STATUS_INVALID_DEVICE_REQUEST_;
  for (;;) {
    ULONG needed = IopPnpInterfaceListForPdo(klass, pdo, flags, nullptr, 0);
    PWSTR buffer = ExAllocatePool2(POOL_FLAG_PAGED,
                                   (needed + 1) * sizeof(WCHAR), PNP_TAG);
    if (!buffer)
      return STATUS_INSUFFICIENT_RESOURCES;
    ULONG got = IopPnpInterfaceListForPdo(klass, pdo, flags, buffer,
                                          needed + 1);
    if (got <= needed) {
      *list = buffer;
      return STATUS_SUCCESS;
    }
    ExFreePoolWithTag(buffer, PNP_TAG);
  }
}

NTSTATUS NTAPI IoRegisterDeviceInterface(PDEVICE_OBJECT pdo, const GUID *klass,
                                         PUNICODE_STRING reference,
                                         PUNICODE_STRING link)
{
  if (!link)
    return STATUS_INVALID_PARAMETER;
  memset(link, 0, sizeof(*link));
  if (!klass)
    return STATUS_INVALID_PARAMETER;
  if (!is_pdo(pdo))
    return STATUS_INVALID_DEVICE_REQUEST_;

  WCHAR text[IOP_REFERENCE_CHARS] = {};
  ULONG chars = reference && reference->Buffer
                  ? reference->Length / sizeof(WCHAR)
                  : 0;
  if (chars >= RTL_NUMBER_OF(text) ||
      (chars && reference->Length > reference->MaximumLength))
    return STATUS_INVALID_PARAMETER;
  for (ULONG i = 0; i < chars; i++) {
    text[i] = reference->Buffer[i];
    if (text[i] == L'\\' || text[i] == L'/')
      return STATUS_INVALID_DEVICE_REQUEST_;
  }
  return IopPnpRegisterInterface(pdo, klass, text, link);
}

/* windows never lets a driver fail to turn an interface off. */
NTSTATUS NTAPI IoSetDeviceInterfaceState(PUNICODE_STRING link, BOOLEAN enable)
{
  NTSTATUS status = IopPnpSetInterfaceState(link, enable);
  return enable || NT_SUCCESS(status) ? status : STATUS_SUCCESS;
}

NTSTATUS NTAPI IoOpenDeviceRegistryKey(PDEVICE_OBJECT device, ULONG type,
                                       ACCESS_MASK access, PHANDLE key)
{
  if (!key)
    return STATUS_INVALID_PARAMETER;
  *key = nullptr;
  if (!is_pdo(device))
    return STATUS_INVALID_DEVICE_REQUEST_;
  ULONG kind = type & 0x0Fu;
  WCHAR path[320] = {};
  if (kind == 1u) {
    /* PLUGPLAY_REGKEY_DEVICE opens Enum\<instance>\Device Parameters. */
    static const struct {
      GUID Fmtid;
      ULONG Pid;
    } pk_instance = {
      {0x78c34fc8, 0x104a, 0x4aca,
       {0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57}},
      256};
    WCHAR instance[200] = {};
    ULONG req = 0, ptype = 0;
    NTSTATUS st = IopPnpGetDevicePropertyData(
      device, &pk_instance, 0, 0, sizeof(instance) - sizeof(WCHAR),
      instance, &req, &ptype);
    if (!NT_SUCCESS(st) || !instance[0])
      return STATUS_OBJECT_NAME_NOT_FOUND;
    _snwprintf(
      path, RTL_NUMBER_OF(path) - 1,
      L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\%ls\\"
      L"Device Parameters",
      instance);
  }
  else if (kind == 2u) {
    /* PLUGPLAY_REGKEY_DRIVER opens Control\Class\<Driver>. */
    enum { DevicePropertyDriverKeyName = 7 };
    WCHAR driver_key[128] = {};
    ULONG req = 0;
    NTSTATUS st = IopPnpGetDeviceProperty(
      device, DevicePropertyDriverKeyName, sizeof(driver_key) - sizeof(WCHAR),
      driver_key, &req);
    if (!NT_SUCCESS(st) || !driver_key[0])
      return STATUS_OBJECT_NAME_NOT_FOUND;
    _snwprintf(
      path, RTL_NUMBER_OF(path) - 1,
      L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\%ls",
      driver_key);
  }
  else {
    return STATUS_INVALID_PARAMETER;
  }
  UNICODE_STRING u;
  RtlInitUnicodeString(&u, path);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(
    &oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
  NTSTATUS st = ZwOpenKey(key, access, &oa);
  if (st == STATUS_OBJECT_NAME_NOT_FOUND && kind == 1u) {
    ULONG disp = 0;
    st = ZwCreateKey(key, access, &oa, 0, nullptr, 0, &disp);
  }
  return st;
}

NTSTATUS NTAPI IoOpenDeviceInterfaceRegistryKey(PUNICODE_STRING link,
                                                ACCESS_MASK access,
                                                PHANDLE key)
{
  if (!key)
    return STATUS_INVALID_PARAMETER;
  *key = nullptr;
  return IopPnpOpenInterfaceKey(link, access, key);
}

NTSTATUS NTAPI IoGetDevicePropertyData(PDEVICE_OBJECT pdo, const void *key,
                                       ULONG lcid, ULONG flags, ULONG size,
                                       PVOID data, PULONG required, PULONG type)
{
  require_valid_device(pdo);
  return IopPnpGetDevicePropertyData(pdo, key, lcid, flags, size, data,
                                     required, type);
}

NTSTATUS NTAPI IoSetDevicePropertyData(PDEVICE_OBJECT pdo, const void *key,
                                       ULONG lcid, ULONG flags, ULONG type,
                                       ULONG size, PVOID data)
{
  (void)key;
  (void)lcid;
  (void)flags;
  (void)type;
  (void)size;
  (void)data;
  require_valid_device(pdo);
  return STATUS_INVALID_DEVICE_REQUEST_;
}

typedef struct BUS_CHANGE {
  WORK_QUEUE_ITEM Item;
  PDEVICE_OBJECT Bus;
} BUS_CHANGE;

static void NTAPI rescan_bus(PVOID parameter)
{
  BUS_CHANGE *change = parameter;
  IopPnpQueryBusRelations(change->Bus);
  ObDereferenceObject(change->Bus);
  ExFreePoolWithTag(change, PNP_TAG);
}

/* callable from a dpc and from inside a request, so a worker always asks. */
void NTAPI IoInvalidateDeviceRelations(PDEVICE_OBJECT pdo, ULONG type)
{
  require_valid_device(pdo);
  if ((type != BusRelations && type != SingleBusRelations) || !is_pdo(pdo))
    return;
  BUS_CHANGE *change = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*change),
                                       PNP_TAG);
  if (!change) {
    KiLogPrintf("no memory to look for the devices on %p", pdo);
    return;
  }
  ObReferenceObject(pdo);
  change->Bus = pdo;
  change->Item.WorkerRoutine = rescan_bus;
  change->Item.Parameter = change;
  ExQueueWorkItem(&change->Item, 1 /* DelayedWorkQueue */);
}

void NTAPI IoInvalidateDeviceState(PDEVICE_OBJECT pdo)
{
  require_valid_device(pdo);
}

void NTAPI IoRequestDeviceEject(PDEVICE_OBJECT pdo)
{
  require_valid_device(pdo);
}

NTSTATUS NTAPI IoReportTargetDeviceChangeAsynchronous(PDEVICE_OBJECT pdo,
                                                      PVOID notification,
                                                      PVOID callback,
                                                      PVOID context)
{
  (void)notification;
  (void)callback;
  (void)context;
  require_valid_device(pdo);
  return STATUS_INVALID_DEVICE_REQUEST_;
}

typedef struct _IO_DEVPROPKEY {
  GUID Fmtid;
  ULONG Pid;
} IO_DEVPROPKEY;

typedef struct _IO_IFACE_PROP {
  LIST_ENTRY Links;
  UNICODE_STRING Link;
  IO_DEVPROPKEY Key;
  ULONG Lcid;
  ULONG Type;
  ULONG Size;
  PUCHAR Data;
} IO_IFACE_PROP;

static LIST_ENTRY g_iface_props = {&g_iface_props, &g_iface_props};
static EX_PUSH_LOCK g_iface_prop_lock;

static IO_IFACE_PROP *find_iface_prop_locked(PCUNICODE_STRING link,
                                             const IO_DEVPROPKEY *key,
                                             ULONG lcid)
{
  for (PLIST_ENTRY e = g_iface_props.Flink; e != &g_iface_props; e = e->Flink) {
    IO_IFACE_PROP *p = CONTAINING_RECORD(e, IO_IFACE_PROP, Links);
    if (p->Lcid == lcid && p->Key.Pid == key->Pid &&
        !memcmp(&p->Key.Fmtid, &key->Fmtid, sizeof(GUID)) &&
        RtlEqualUnicodeString(&p->Link, link, TRUE))
      return p;
  }
  return nullptr;
}

NTSTATUS NTAPI IoGetDeviceInterfacePropertyData(PUNICODE_STRING link,
                                                const void *key, ULONG lcid,
                                                ULONG flags, ULONG size,
                                                PVOID data, PULONG required,
                                                PULONG type)
{
  (void)flags;
  if (!link || !link->Buffer || !link->Length || !key || !required || !type)
    return STATUS_INVALID_PARAMETER;

  const IO_DEVPROPKEY *pk = (const IO_DEVPROPKEY *)key;
  NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_iface_prop_lock);
  IO_IFACE_PROP *p = find_iface_prop_locked(link, pk, lcid);
  if (p) {
    *required = p->Size;
    *type = p->Type;
    if (p->Size && (!data || size < p->Size)) {
      status = STATUS_BUFFER_TOO_SMALL;
    }
    else {
      if (p->Size && data)
        memcpy(data, p->Data, p->Size);
      status = STATUS_SUCCESS;
    }
  }
  ExfReleasePushLockShared(&g_iface_prop_lock);
  KeLeaveCriticalRegion();

  return status;
}

NTSTATUS NTAPI IoSetDeviceInterfacePropertyData(PUNICODE_STRING link,
                                                const void *key, ULONG lcid,
                                                ULONG flags, ULONG type,
                                                ULONG size, PVOID data)
{
  (void)flags;
  if (!link || !link->Buffer || !link->Length || !key)
    return STATUS_INVALID_PARAMETER;
  if (size && !data)
    return STATUS_INVALID_PARAMETER;

  const IO_DEVPROPKEY *pk = (const IO_DEVPROPKEY *)key;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_iface_prop_lock);
  IO_IFACE_PROP *p = find_iface_prop_locked(link, pk, lcid);

  if (type == 0) {
    if (p) {
      RemoveEntryList(&p->Links);
      if (p->Link.Buffer)
        ExFreePool(p->Link.Buffer);
      if (p->Data)
        ExFreePool(p->Data);
      ExFreePool(p);
    }
    ExfReleasePushLockExclusive(&g_iface_prop_lock);
    KeLeaveCriticalRegion();
    return STATUS_SUCCESS;
  }

  PUCHAR copy = nullptr;
  if (size) {
    copy = ExAllocatePool2(POOL_FLAG_PAGED, size, KI_TAG('I', 'o', 'P', 'd'));
    if (!copy) {
      ExfReleasePushLockExclusive(&g_iface_prop_lock);
      KeLeaveCriticalRegion();
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(copy, data, size);
  }

  if (p) {
    if (p->Data)
      ExFreePool(p->Data);
    p->Data = copy;
    p->Size = size;
    p->Type = type;
  }
  else {
    p = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*p),
                        KI_TAG('I', 'o', 'P', 'r'));
    PWSTR name =
        ExAllocatePool2(POOL_FLAG_PAGED, link->Length + sizeof(WCHAR),
                        KI_TAG('I', 'o', 'P', 'n'));
    if (!p || !name) {
      if (p)
        ExFreePool(p);
      if (name)
        ExFreePool(name);
      if (copy)
        ExFreePool(copy);
      ExfReleasePushLockExclusive(&g_iface_prop_lock);
      KeLeaveCriticalRegion();
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memset(p, 0, sizeof(*p));
    memcpy(name, link->Buffer, link->Length);
    name[link->Length / sizeof(WCHAR)] = 0;
    p->Link.Buffer = name;
    p->Link.Length = link->Length;
    p->Link.MaximumLength = (USHORT)(link->Length + sizeof(WCHAR));
    p->Key = *pk;
    p->Lcid = lcid;
    p->Type = type;
    p->Size = size;
    p->Data = copy;
    InsertTailList(&g_iface_props, &p->Links);
  }

  ExfReleasePushLockExclusive(&g_iface_prop_lock);
  KeLeaveCriticalRegion();
  return STATUS_SUCCESS;
}

typedef PVOID(NTAPI *PHAL_GET_DMA_ADAPTER)(PDEVICE_OBJECT pdo,
                                           PVOID description,
                                           PULONG registers);

extern struct {
  ULONG Version;
  PVOID Routines[25];
} HalDispatchTable;

PVOID NTAPI IoGetDmaAdapter(PDEVICE_OBJECT pdo, PVOID description,
                            PULONG registers)
{
  if (!description || !registers)
    return nullptr;
  *registers = 0;
  PHAL_GET_DMA_ADAPTER fn = (PHAL_GET_DMA_ADAPTER)HalDispatchTable.Routines[16];
  if (!fn)
    return nullptr;
  return fn(pdo, description, registers);
}

/* ---------------------------------------------------------------- driver keys */

#define KEY_READ_RIGHTS 0x20019
#define KEY_CREATE_SUB_KEY_ 0x0004
#define REG_DWORD_ 4
#define SERVICE_DRIVER_TYPES 0xB

static NTSTATUS open_key(PHANDLE key, ACCESS_MASK access, HANDLE root, PCWSTR name, BOOLEAN create)
{
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, name);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, root, nullptr);
    return create ? ZwCreateKey(key, access, &oa, 0, nullptr, 0, nullptr) : ZwOpenKey(key, access, &oa);
}

/*
 * the Parameters key of the driver's service, which a driver may only read, or its state key under ServiceState,
 * made on first use. only a driver whose service is a kernel driver or a file system has them.
 */
NTSTATUS NTAPI IoOpenDriverRegistryKey(PDRIVER_OBJECT driver, ULONG type, ACCESS_MASK access, ULONG flags, PHANDLE key)
{
    if (!driver || !driver->DriverExtension || !driver->DriverExtension->ServiceKeyName.Length || flags || !key)
        return STATUS_INVALID_PARAMETER;
    UNICODE_STRING *service = &driver->DriverExtension->ServiceKeyName;
    WCHAR path[200];
    _snwprintf(path, RTL_NUMBER_OF(path), L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\%.*s",
               service->Length / (int)sizeof(WCHAR), service->Buffer);
    HANDLE service_key;
    NTSTATUS status = open_key(&service_key, KEY_READ_RIGHTS, nullptr, path, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    UCHAR raw[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 4];
    ULONG got;
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"Type");
    status = ZwQueryValueKey(service_key, &value, KeyValuePartialInformation, raw, sizeof(raw), &got);
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)raw;
    if (status == STATUS_OBJECT_NAME_NOT_FOUND)
        status = STATUS_INVALID_PARAMETER;
    else if (NT_SUCCESS(status) && (info->Type != REG_DWORD_ || info->DataLength != 4))
        status = STATUS_INVALID_PARAMETER_MIX;
    else if (NT_SUCCESS(status) && !(*(PULONG)info->Data & SERVICE_DRIVER_TYPES))
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status)) {
        if (type == 0) {
            if (access & MAXIMUM_ALLOWED)
                access = (access & ~(ACCESS_MASK)MAXIMUM_ALLOWED) | KEY_READ_RIGHTS;
            status = (access & 0x7FFDFFE6) ? STATUS_ACCESS_DENIED
                                           : open_key(key, access, service_key, L"Parameters", FALSE);
        } else if (type == 1 || type == 2) {
            _snwprintf(path, RTL_NUMBER_OF(path), L"\\Registry\\Machine\\System\\CurrentControlSet\\ServiceState\\%.*s",
                       service->Length / (int)sizeof(WCHAR), service->Buffer);
            HANDLE root;
            status = open_key(&root, KEY_CREATE_SUB_KEY_, nullptr,
                              L"\\Registry\\Machine\\System\\CurrentControlSet\\ServiceState", TRUE);
            if (NT_SUCCESS(status)) {
                ZwClose(root);
                status = open_key(key, access, nullptr, path, TRUE);
            }
        } else {
            status = STATUS_INVALID_PARAMETER;
        }
    }
    ZwClose(service_key);
    return status;
}

/* ---------------------------------------------------------------- configuration */

typedef struct _CONFIGURATION_INFORMATION {
    ULONG DiskCount;
    ULONG FloppyCount;
    ULONG CdRomCount;
    ULONG TapeCount;
    ULONG ScsiPortCount;
    ULONG SerialCount;
    ULONG ParallelCount;
    BOOLEAN AtDiskPrimaryAddressClaimed;
    BOOLEAN AtDiskSecondaryAddressClaimed;
    ULONG Version;
    ULONG MediumChangerCount;
} CONFIGURATION_INFORMATION;

/* the counts of the legacy device classes, none of which a mime machine has a driver for. */
static CONFIGURATION_INFORMATION g_configuration = {.Version = sizeof(CONFIGURATION_INFORMATION)};

CONFIGURATION_INFORMATION *NTAPI IoGetConfigurationInformation(void)
{
    return &g_configuration;
}
