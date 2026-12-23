/*
 * plug and play, as much of it as user mode sees: a tree of device nodes
 * named by instance id, their properties in the registry's Enum keys where
 * windows keeps them, and their device interfaces as symbolic links in
 * \GLOBAL?? named the windows way. mime's drivers add and remove devices;
 * cfgmgr32 reads the tree through NtPlugPlayControl with mime's own
 * requests.
 */
#define MIME_KERNEL_PNP
#include "../cm/cm.h"
#include <mime/ntrtlsec.h>
#include <mime/pnp.h>
#include "../se/se.h"

#define INSTANCE_CHARS 200
#define CLASS_CHARS 40
#define DEVICE_PATH_CHARS 128

#define STATUS_NOINTERFACE ((NTSTATUS)0xC00002B9L)
#define PNP_DETECTED_FATAL_ERROR 0xCA

/* what comes of an interface a driver enables. */
typedef enum PNP_GATE {
  GATE_OPEN,
  GATE_WAITS, /* it turns on once the device started. */
  GATE_SHUT,
} PNP_GATE;

typedef struct DEVNODE {
    LIST_ENTRY Links;
    struct DEVNODE *Parent;
    WCHAR Instance[INSTANCE_CHARS];
    WCHAR Class[CLASS_CHARS]; /* the setup class, a guid in braces. */
    WCHAR DevicePath[DEVICE_PATH_CHARS];
    PDEVICE_OBJECT Pdo;
    LIST_ENTRY Interfaces;
    LIST_ENTRY Stack;    /* the drivers added to the device, from the bottom. */
    PDEVICE_OBJECT Base; /* the device their stack stands on. */
    PDEVICE_OBJECT Own;  /* made for the stack when no device of mime is. */
    ULONG OwnNumber;
    ULONG Refs;
    ULONG Pass;
    PNP_GATE Gate;
    BOOLEAN Started, Surprised, Gone;
    BOOLEAN Reported; /* by its bus driver. it holds its parent. */
    BOOLEAN Missing;  /* its bus driver no longer reports it. */
    BOOLEAN Rescan;   /* its drivers are to be asked for its children. */
} DEVNODE;

#define OWN_DEVICE_NAME L"\\Device\\%08x"

typedef struct DEVINTERFACE {
    LIST_ENTRY Links;
    GUID Class;
    WCHAR Link[IOP_LINK_CHARS]; /* the name in \GLOBAL??. */
    WCHAR Reference[IOP_REFERENCE_CHARS]; /* the reference string, which ends the interface path. */
    WCHAR Target[DEVICE_PATH_CHARS]; /* the device the link leads to. */
    BOOLEAN Registered; /* by a driver. */
    BOOLEAN Enabled;
    BOOLEAN Deferred; /* enabled before the device started. */
} DEVINTERFACE;

/*
 * tree changes bump a generation, and a program waits for a generation other than the one it saw. each generation
 * has its own event, signaled when the next one begins, so a change between a look and a wait is never lost.
 */
typedef struct PNP_EPOCH {
    KEVENT Event;
    LONG Refs;
} PNP_EPOCH;

static LIST_ENTRY g_devnodes = {&g_devnodes, &g_devnodes};
static KGUARDED_MUTEX g_lock;
static BOOLEAN g_ready;
static ULONG g_generation = 1;
static PNP_EPOCH *g_epoch;

static LIST_ENTRY g_drivers = {&g_drivers, &g_drivers};
/* the nodes out of the tree whose stack is still there. */
static LIST_ENTRY g_leaving = {&g_leaving, &g_leaving};
static PKTHREAD g_owner; /* the thread that works on the stacks. */
static BOOLEAN g_dirty;  /* there is more for it to do. */
static KEVENT g_idle;    /* signaled while there is no such thread. */

static void stacks_changed(void);

/* from irp.c, driverapi.c, po and ex. */
NTSTATUS NTAPI IoSynchronousCallDriver(PDEVICE_OBJECT device, PIRP irp);
PDEVICE_OBJECT NTAPI IoGetAttachedDeviceReference(PDEVICE_OBJECT device);
POWER_STATE NTAPI PoSetPowerState(PDEVICE_OBJECT device, POWER_STATE_TYPE type,
                                  POWER_STATE state);

typedef struct _WORK_QUEUE_ITEM {
  LIST_ENTRY List;
  void(NTAPI *WorkerRoutine)(PVOID parameter);
  PVOID Parameter;
} WORK_QUEUE_ITEM;
void NTAPI ExQueueWorkItem(WORK_QUEUE_ITEM *item, ULONG type);

static void lock(void)
{
    if (!g_ready) {
        KeInitializeEvent(&g_idle, NotificationEvent, TRUE);
        KeInitializeGuardedMutex(&g_lock);
        g_ready = TRUE;
    }
    KeAcquireGuardedMutex(&g_lock);
}

static void unlock(void)
{
    KeReleaseGuardedMutex(&g_lock);
}

static void epoch_release(PNP_EPOCH *e)
{
    if (__atomic_sub_fetch(&e->Refs, 1, __ATOMIC_ACQ_REL) == 0)
        ExFreePool(e);
}

/* lock held. wakes the programs waiting for a change. */
static void changed(void)
{
    g_generation++;
    PNP_EPOCH *old = g_epoch;
    g_epoch = nullptr;
    if (old) {
        KeSetEvent(&old->Event, IO_NO_INCREMENT, FALSE);
        epoch_release(old);
    }
}

static BOOLEAN same(PCWSTR a, PCWSTR b)
{
    return !_wcsicmp(a, b);
}

static DEVNODE *find(PCWSTR instance)
{
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        if (same(d->Instance, instance))
            return d;
    }
    return nullptr;
}

/* lock held. the node a device object stands for, while it is in the tree. */
static DEVNODE *node_of(PDEVICE_OBJECT device)
{
  PDEVOBJ_EXTENSION ext = device->DeviceObjectExtension;
  for (LIST_ENTRY *e = g_devnodes.Flink; ext && e != &g_devnodes;
       e = e->Flink) {
    DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
    if (ext->DeviceNode == d)
      return d;
  }
  return nullptr;
}

/* ------------------------------------------------------------------ the registry */

/* REG_SZ, or REG_MULTI_SZ when the value ends in two nulls. */
static void set_value(CM_NODE *key, PCWSTR name, PCWSTR value, BOOLEAN multi)
{
    if (!value)
        return;
    SIZE_T chars = 0;
    if (multi) {
        while (value[chars] || value[chars + 1])
            chars++;
        chars += 2;
    } else {
        chars = wcslen(value) + 1;
    }
    CmpSetValue(key, name, (ULONG)wcslen(name), multi ? REG_MULTI_SZ : REG_SZ, value, (ULONG)(chars * sizeof(WCHAR)));
}

/* ------------------------------------------------------------------ devices */

/*
 * the two keys every device of the reference machine has under its own: its parameters, and its properties, which
 * only the system opens. a user is refused there, an administrator too.
 */
static void device_subkeys(PCWSTR instance)
{
    WCHAR path[INSTANCE_CHARS + 96] = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\";
    wcscat(path, instance);
    SIZE_T end = wcslen(path);
    wcscat(path, L"\\Device Parameters");
    CmpOpenPath(path, TRUE);
    path[end] = 0;
    wcscat(path, L"\\Properties");
    CM_NODE *properties = CmpOpenPath(path, TRUE);
    if (!properties || properties->Sd)
        return;
    SD_ACE aces[] = {{CONTAINER_INHERIT_ACE, 0xF003F /* KEY_ALL_ACCESS */, SeSidSystem}};
    SD_BLOB *sd;
    if (NT_SUCCESS(SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_PROTECTED, aces, 1, &sd)))
        properties->Sd = sd;
}

static DEVNODE *make_node(PCWSTR instance, PCWSTR klass)
{
  DEVNODE *d = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d),
                               KI_TAG('P', 'n', 'p', 'D'));
  if (!d)
    return nullptr;
  wcscpy(d->Instance, instance);
  if (klass && wcslen(klass) < CLASS_CHARS)
    wcscpy(d->Class, klass);
  InitializeListHead(&d->Interfaces);
  InitializeListHead(&d->Stack);
  d->Refs = 1;
  return d;
}

static NTSTATUS insert_node(PCWSTR instance, PCWSTR parent, PCWSTR klass)
{
  DEVNODE *d = make_node(instance, klass);
  if (!d)
    return STATUS_INSUFFICIENT_RESOURCES;
  lock();
  d->Parent = parent ? find(parent) : nullptr;
  InsertTailList(&g_devnodes, &d->Links);
  changed();
  unlock();
  return STATUS_SUCCESS;
}

static NTSTATUS write_properties(PCWSTR instance,
                                 const MIME_DEVICE_PROPERTIES *props)
{
    WCHAR path[INSTANCE_CHARS + 64] = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\";
    wcscat(path, instance);
    /*
     * the registry's own lock, as for any writer: a key made here while another thread sets a value would put two
     * records at one place of the journal, and the next boot would find it corrupt and start from empty. the
     * devices the registry describes at boot are added with the lock already held.
     */
    BOOLEAN locked = CmpLock.Owner != (PVOID)KeGetCurrentThread();
    if (locked)
        ExAcquireFastMutex(&CmpLock);
    CM_NODE *key = CmpOpenPath(path, TRUE);
    if (!key) {
        if (locked)
            CmpUnlock();
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    set_value(key, L"DeviceDesc", props->DeviceDesc, FALSE);
    set_value(key, L"HardwareID", props->HardwareIds, TRUE);
    set_value(key, L"CompatibleIDs", props->CompatibleIds, TRUE);
    set_value(key, L"Class", props->Class, FALSE);
    set_value(key, L"ClassGUID", props->ClassGuid, FALSE);
    set_value(key, L"Mfg", props->Manufacturer, FALSE);
    set_value(key, L"Service", props->Service, FALSE);
    set_value(key, L"LocationInformation", props->Location, FALSE);
    set_value(key, L"ContainerID", props->ContainerId, FALSE);
    set_value(key, L"FriendlyName", props->FriendlyName, FALSE);
    device_subkeys(instance);
    if (locked)
        CmpUnlock();
    return STATUS_SUCCESS;
}

/* adds a device under its parent, with the properties windows' installers would leave in its Enum key. */
NTSTATUS NTAPI MimePnpAddDevice(PCWSTR instance, PCWSTR parent, const MIME_DEVICE_PROPERTIES *props)
{
    if (wcslen(instance) >= INSTANCE_CHARS)
        return STATUS_NAME_TOO_LONG;
    NTSTATUS status = write_properties(instance, props);
    if (NT_SUCCESS(status))
        status = insert_node(instance, parent, props->ClassGuid);
    if (NT_SUCCESS(status))
        stacks_changed();
    return status;
}

/* shows the devices there are now to the visitor, which runs without the lock and may add interfaces and devices. */
void IopPnpEachDevice(void (*visit)(PCWSTR instance, PCWSTR klass))
{
    enum { ENTRY_CHARS = INSTANCE_CHARS + CLASS_CHARS };
    lock();
    ULONG count = 0;
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink)
        count++;
    PWCHAR copy = count ? ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)count * ENTRY_CHARS * sizeof(WCHAR),
                                          KI_TAG('P', 'n', 'p', 'V'))
                        : nullptr;
    ULONG n = 0;
    for (LIST_ENTRY *e = g_devnodes.Flink; copy && e != &g_devnodes; e = e->Flink, n++) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        memcpy(copy + (SIZE_T)n * ENTRY_CHARS, d->Instance, sizeof(d->Instance));
        memcpy(copy + (SIZE_T)n * ENTRY_CHARS + INSTANCE_CHARS, d->Class, sizeof(d->Class));
    }
    unlock();
    for (ULONG i = 0; i < n; i++)
        visit(copy + (SIZE_T)i * ENTRY_CHARS, copy + (SIZE_T)i * ENTRY_CHARS + INSTANCE_CHARS);
    if (copy)
        ExFreePool(copy);
}

/* the path drivers know an interface by, without its \\??\\ prefix. */
static void interface_path(const DEVINTERFACE *i, PWSTR out, SIZE_T chars)
{
    if (i->Reference[0])
        _snwprintf(out, chars, L"%s\\%s", i->Link, i->Reference);
    else
        _snwprintf(out, chars, L"%s", i->Link);
}

static void notify(const DEVINTERFACE *i, BOOLEAN arrival)
{
    WCHAR path[IOP_INTERFACE_CHARS];
    interface_path(i, path, RTL_NUMBER_OF(path));
    IopPnpInterfaceChanged(&i->Class, path, arrival);
}

/* path has no \\?\ prefix. */
static BOOLEAN path_matches(const DEVINTERFACE *i, PCWSTR path)
{
    SIZE_T n = wcslen(i->Link);
    if (_wcsnicmp(path, i->Link, n))
        return FALSE;
    if (!i->Reference[0])
        return path[n] == 0;
    return path[n] == L'\\' && same(path + n + 1, i->Reference);
}

/*
 * windows names an interface by its instance id with # for \, then the class
 * in braces. a reference string follows the path after a backslash: it is not
 * part of the link, it is the name the device is opened with.
 */
static void make_link(PWSTR out, PCWSTR instance, const GUID *klass)
{
  SIZE_T n = 0;
  for (; instance[n]; n++)
    out[n] = instance[n] == L'\\' || instance[n] == L'/' ? L'#' : instance[n];
  _snwprintf(out + n, IOP_LINK_CHARS - n,
             L"#{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
             klass->Data1, klass->Data2, klass->Data3, klass->Data4[0],
             klass->Data4[1], klass->Data4[2], klass->Data4[3],
             klass->Data4[4], klass->Data4[5], klass->Data4[6],
             klass->Data4[7]);
}

/* lock held. */
static DEVINTERFACE *find_interface(DEVNODE *d, const GUID *klass,
                                    PCWSTR reference)
{
  for (LIST_ENTRY *e = d->Interfaces.Flink; e != &d->Interfaces; e = e->Flink) {
    DEVINTERFACE *i = CONTAINING_RECORD(e, DEVINTERFACE, Links);
    if (!memcmp(&i->Class, klass, sizeof(*klass)) &&
        same(i->Reference, reference))
      return i;
  }
  return nullptr;
}

/* lock held. */
static DEVINTERFACE *find_path(PCWSTR path, DEVNODE **owner)
{
  for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
    DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
    for (LIST_ENTRY *f = d->Interfaces.Flink; f != &d->Interfaces;
         f = f->Flink) {
      DEVINTERFACE *i = CONTAINING_RECORD(f, DEVINTERFACE, Links);
      if (path_matches(i, path)) {
        *owner = d;
        return i;
      }
    }
  }
  return nullptr;
}

/* interfaces that differ in their reference string alone have one link. */
static BOOLEAN link_in_use(const DEVNODE *d, const DEVINTERFACE *except)
{
  for (LIST_ENTRY *e = d->Interfaces.Flink; e != &d->Interfaces; e = e->Flink) {
    DEVINTERFACE *i = CONTAINING_RECORD(e, DEVINTERFACE, Links);
    if (i != except && i->Enabled && same(i->Link, except->Link))
      return TRUE;
  }
  return FALSE;
}

static void link_name(const DEVINTERFACE *i, PWSTR path, PUNICODE_STRING name)
{
  wcscpy(path, L"\\GLOBAL??\\");
  wcscat(path, i->Link);
  RtlInitUnicodeString(name, path);
}

/* lock held. */
static NTSTATUS enable_interface(DEVNODE *d, DEVINTERFACE *i)
{
  if (!link_in_use(d, i)) {
    WCHAR path[IOP_LINK_CHARS + 16];
    UNICODE_STRING name, target;
    link_name(i, path, &name);
    RtlInitUnicodeString(&target, i->Target);
    NTSTATUS status = IoCreateSymbolicLink(&name, &target);
    if (!NT_SUCCESS(status) && status != STATUS_OBJECT_NAME_COLLISION)
      return status;
  }
  i->Enabled = TRUE;
  notify(i, TRUE);
  changed();
  return STATUS_SUCCESS;
}

/* lock held. */
static void disable_interface(DEVNODE *d, DEVINTERFACE *i)
{
  i->Deferred = FALSE;
  if (!i->Enabled)
    return;
  notify(i, FALSE);
  i->Enabled = FALSE;
  if (!link_in_use(d, i)) {
    WCHAR path[IOP_LINK_CHARS + 16];
    UNICODE_STRING name;
    link_name(i, path, &name);
    IoDeleteSymbolicLink(&name);
  }
  changed();
}

static void remove_interface(DEVNODE *d, DEVINTERFACE *i)
{
  disable_interface(d, i);
  RemoveEntryList(&i->Links);
  ExFreePool(i);
}

static void unbind_device(PDEVICE_OBJECT device, DEVNODE *d)
{
  PDEVOBJ_EXTENSION ext = device ? device->DeviceObjectExtension : nullptr;
  if (ext && ext->DeviceNode == d)
    ext->DeviceNode = nullptr;
}

/* lock held. */
static DEVNODE *reported_child(DEVNODE *bus, BOOLEAN missing)
{
  for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
    DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
    if (d->Reported && d->Parent == bus && (d->Missing || !missing))
      return d;
  }
  return nullptr;
}

/* lock held. its drivers are told by a worker, the callers hold locks. */
static void leave_node(DEVNODE *d)
{
  for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
    DEVNODE *c = CONTAINING_RECORD(e, DEVNODE, Links);
    if (c->Parent == d)
      c->Parent = nullptr;
  }
  unbind_device(d->Pdo, d);
  unbind_device(d->Base, d);
  unbind_device(d->Own, d);
  d->Pdo = nullptr;
  d->Gone = TRUE;
  while (!IsListEmpty(&d->Interfaces))
    remove_interface(
      d, CONTAINING_RECORD(d->Interfaces.Flink, DEVINTERFACE, Links));
  RemoveEntryList(&d->Links);
  if (d->Base || d->Own || d->Refs > 1)
    InsertTailList(&g_leaving, &d->Links);
  else
    ExFreePool(d);
  changed();
}

/* lock held. the devices a bus driver reported leave before their bus. */
static void leave_tree(DEVNODE *d)
{
  for (BOOLEAN done = FALSE; !done;) {
    DEVNODE *last = d;
    for (DEVNODE *c; (c = reported_child(last, FALSE));)
      last = c;
    done = last == d;
    leave_node(last);
  }
}

/* removes a device and its children; like windows, their Enum keys stay. */
void NTAPI MimePnpRemoveDevice(PCWSTR instance)
{
    lock();
    DEVNODE *d = find(instance);
    if (d)
        leave_tree(d);
    unlock();
    stacks_changed();
}

NTSTATUS NTAPI MimePnpAddInterfaceRef(PCWSTR instance, const GUID *klass, PCWSTR device, PCWSTR reference)
{
    if (!reference)
        reference = L"";
    if (wcslen(reference) >= IOP_REFERENCE_CHARS || wcslen(device) >= DEVICE_PATH_CHARS)
        return STATUS_NAME_TOO_LONG;
    DEVINTERFACE *i = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*i), KI_TAG('P', 'n', 'p', 'I'));
    if (!i)
        return STATUS_INSUFFICIENT_RESOURCES;
    i->Class = *klass;
    wcscpy(i->Reference, reference);
    wcscpy(i->Target, device);
    BOOLEAN bind_now = FALSE;
    lock();
    DEVNODE *d = find(instance);
    NTSTATUS status = !d                                       ? STATUS_NO_SUCH_DEVICE
                      : find_interface(d, klass, reference) ? STATUS_OBJECT_NAME_COLLISION
                                                            : STATUS_SUCCESS;
    if (NT_SUCCESS(status)) {
        make_link(i->Link, instance, klass);
        /* device paths show in lowercase. */
        for (PWSTR p = i->Link; *p; p++)
            *p = (WCHAR)towlower(*p);
        status = enable_interface(d, i);
    }
    if (NT_SUCCESS(status)) {
        InsertTailList(&d->Interfaces, &i->Links);
        if (_wcsicmp(device, L"\\Device\\Null") != 0 && !d->DevicePath[0]) {
            wcscpy(d->DevicePath, device);
            bind_now = TRUE;
        }
    }
    unlock();
    if (!NT_SUCCESS(status)) {
        ExFreePool(i);
        return status;
    }
    if (bind_now) {
        UNICODE_STRING target;
        RtlInitUnicodeString(&target, device);
        PVOID obj = nullptr;
        if (NT_SUCCESS(ObReferenceObjectByName(&target, OBJ_CASE_INSENSITIVE,
                                               nullptr, 0, IoDeviceObjectType,
                                               KernelMode, nullptr, &obj))) {
            PDEVICE_OBJECT dev = (PDEVICE_OBJECT)obj;
            lock();
            DEVNODE *node = find(instance);
            if (node && dev->DeviceObjectExtension &&
                !((PDEVOBJ_EXTENSION)dev->DeviceObjectExtension)->DeviceNode) {
                ((PDEVOBJ_EXTENSION)dev->DeviceObjectExtension)->DeviceNode = node;
                node->Pdo = dev;
            }
            unlock();
            ObDereferenceObject(dev);
            stacks_changed();
        }
    }
    return status;
}

NTSTATUS NTAPI MimePnpAddInterface(PCWSTR instance, const GUID *klass, PCWSTR device)
{
    return MimePnpAddInterfaceRef(instance, klass, device, nullptr);
}

ULONG IopPnpInterfaceList(const GUID *klass, PWSTR out, ULONG capacity)
{
    return IopPnpInterfaceListForPdo(klass, nullptr, 0, out, capacity);
}

ULONG IopPnpInterfaceListForPdo(const GUID *klass, PDEVICE_OBJECT pdo,
                                ULONG flags, PWSTR out, ULONG capacity)
{
    ULONG at = 0;
    WCHAR path[IOP_INTERFACE_CHARS];
    lock();
    DEVNODE *filter = pdo ? node_of(pdo) : nullptr;
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        if (pdo && d != filter)
            continue;
        for (LIST_ENTRY *f = d->Interfaces.Flink; f != &d->Interfaces; f = f->Flink) {
            DEVINTERFACE *i = CONTAINING_RECORD(f, DEVINTERFACE, Links);
            if (memcmp(&i->Class, klass, sizeof(GUID)))
                continue;
            if (!i->Enabled && !(flags & DEVICE_INTERFACE_INCLUDE_NONACTIVE))
                continue;
            interface_path(i, path, RTL_NUMBER_OF(path));
            ULONG n = (ULONG)wcslen(path);
            if (at + 4 + n + 1 < capacity) {
                memcpy(out + at, L"\\??\\", 4 * sizeof(WCHAR));
                memcpy(out + at + 4, path, (n + 1) * sizeof(WCHAR));
            }
            at += 4 + n + 1;
        }
    }
    unlock();
    if (at < capacity)
        out[at] = 0;
    return at + 1;
}

void IopPnpAttachDeviceNode(PDEVICE_OBJECT device, PCUNICODE_STRING name)
{
    if (!device || !device->DeviceObjectExtension || !name || !name->Buffer ||
        !name->Length)
        return;
    WCHAR buf[128];
    ULONG chars = name->Length / sizeof(WCHAR);
    if (chars >= RTL_NUMBER_OF(buf))
        return;
    memcpy(buf, name->Buffer, chars * sizeof(WCHAR));
    buf[chars] = 0;
    if (_wcsicmp(buf, L"\\Device\\Null") == 0)
        return;
    BOOLEAN bound = FALSE;
    lock();
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        if (!d->Reported && d->DevicePath[0] && same(d->DevicePath, buf)) {
            if (!((PDEVOBJ_EXTENSION)device->DeviceObjectExtension)->DeviceNode) {
                ((PDEVOBJ_EXTENSION)device->DeviceObjectExtension)->DeviceNode = d;
                d->Pdo = device;
                bound = TRUE;
            }
            break;
        }
    }
    unlock();
    if (bound)
        stacks_changed();
}

void IopPnpDetachDeviceNode(PDEVICE_OBJECT device)
{
    if (!device || !device->DeviceObjectExtension)
        return;
    PDEVOBJ_EXTENSION ext = (PDEVOBJ_EXTENSION)device->DeviceObjectExtension;
    if (!ext->DeviceNode)
        return;
    lock();
    DEVNODE *d = (DEVNODE *)ext->DeviceNode;
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        if (CONTAINING_RECORD(e, DEVNODE, Links) == d) {
            if (d->Pdo == device)
                d->Pdo = nullptr;
            break;
        }
    }
    ext->DeviceNode = nullptr;
    unlock();
}

void IopPnpBindInstanceToDevice(PCWSTR instance, PDEVICE_OBJECT device)
{
    if (!instance || !device || !device->DeviceObjectExtension)
        return;
    lock();
    DEVNODE *d = find(instance);
    if (d && !((PDEVOBJ_EXTENSION)device->DeviceObjectExtension)->DeviceNode) {
        ((PDEVOBJ_EXTENSION)device->DeviceObjectExtension)->DeviceNode = d;
        d->Pdo = device;
    }
    unlock();
    stacks_changed();
}

static BOOLEAN lookup_devnode_instance(PDEVICE_OBJECT pdo, WCHAR *instance,
                                       ULONG inst_chars, WCHAR *devpath,
                                       ULONG path_chars)
{
    if (!pdo || !pdo->DeviceObjectExtension)
        return FALSE;
    PVOID node = ((PDEVOBJ_EXTENSION)pdo->DeviceObjectExtension)->DeviceNode;
    if (!node)
        return FALSE;
    BOOLEAN ok = FALSE;
    lock();
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        if (d == node) {
            SIZE_T n = wcslen(d->Instance);
            if (n >= inst_chars)
                n = inst_chars - 1;
            memcpy(instance, d->Instance, n * sizeof(WCHAR));
            instance[n] = 0;
            if (devpath && path_chars) {
                SIZE_T pn = wcslen(d->DevicePath);
                if (pn >= path_chars)
                    pn = path_chars - 1;
                memcpy(devpath, d->DevicePath, pn * sizeof(WCHAR));
                devpath[pn] = 0;
                if (!pn && pdo == d->Own)
                    _snwprintf(devpath, path_chars, OWN_DEVICE_NAME,
                               d->OwnNumber);
            }
            ok = TRUE;
            break;
        }
    }
    unlock();
    return ok;
}

static NTSTATUS copy_prop_bytes(const void *src, ULONG need, ULONG length,
                                PVOID buffer, PULONG result)
{
    if (result)
        *result = need;
    if (length < need)
        return STATUS_BUFFER_TOO_SMALL;
    if (need && buffer)
        memcpy(buffer, src, need);
    return STATUS_SUCCESS;
}

static NTSTATUS query_enum_value(PCWSTR instance, PCWSTR value_name,
                                 PULONG reg_type, PVOID buffer, ULONG length,
                                 PULONG result)
{
    WCHAR key[INSTANCE_CHARS + 64] =
        L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\";
    wcscat(key, instance);
    ULONG need = length;
    NTSTATUS status = CmQueryValue(key, value_name, reg_type, buffer, &need);
    if (result)
        *result = NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW ? need : 0;
    if (status == STATUS_BUFFER_OVERFLOW)
        return STATUS_BUFFER_TOO_SMALL;
    return status;
}

static BOOLEAN parse_guid_string(PCWSTR s, GUID *out)
{
    if (!s || s[0] != L'{' || wcslen(s) < 38 || s[37] != L'}')
        return FALSE;
    ULONG d1 = 0, d2 = 0, d3 = 0;
    UCHAR d4[8] = {};
    static const int pos[16] = {1,  3,  5,  7,  10, 12, 15, 17,
                                20, 22, 25, 27, 29, 31, 33, 35};
    UCHAR bytes[16];
    for (int i = 0; i < 16; i++) {
        WCHAR hi = s[pos[i]], lo = s[pos[i] + 1];
        ULONG a = (hi >= L'0' && hi <= L'9') ? (ULONG)(hi - L'0')
                  : (hi >= L'a' && hi <= L'f') ? (ULONG)(hi - L'a' + 10)
                  : (hi >= L'A' && hi <= L'F') ? (ULONG)(hi - L'A' + 10)
                                               : 16;
        ULONG b = (lo >= L'0' && lo <= L'9') ? (ULONG)(lo - L'0')
                  : (lo >= L'a' && lo <= L'f') ? (ULONG)(lo - L'a' + 10)
                  : (lo >= L'A' && lo <= L'F') ? (ULONG)(lo - L'A' + 10)
                                               : 16;
        if (a > 15 || b > 15)
            return FALSE;
        bytes[i] = (UCHAR)((a << 4) | b);
    }
    d1 = ((ULONG)bytes[0] << 24) | ((ULONG)bytes[1] << 16) |
         ((ULONG)bytes[2] << 8) | bytes[3];
    d2 = ((ULONG)bytes[4] << 8) | bytes[5];
    d3 = ((ULONG)bytes[6] << 8) | bytes[7];
    memcpy(d4, bytes + 8, 8);
    out->Data1 = d1;
    out->Data2 = (USHORT)d2;
    out->Data3 = (USHORT)d3;
    memcpy(out->Data4, d4, 8);
    return TRUE;
}

/* moves to the device above, FALSE at the top of the tree. */
static BOOLEAN to_parent(WCHAR *instance)
{
  lock();
  DEVNODE *d = find(instance);
  DEVNODE *parent = d ? d->Parent : nullptr;
  if (parent)
    wcscpy(instance, parent->Instance);
  unlock();
  return parent != nullptr;
}

/* DEVICE_INSTALL_STATE, a device not installed counts for those below. */
static NTSTATUS install_state(WCHAR *instance, PULONG state)
{
  *state = 0;
  do {
    ULONG flags = 0, reg_type = 0, size = 0;
    NTSTATUS status = query_enum_value(instance, L"ConfigFlags", &reg_type,
                                       &flags, sizeof(flags), &size);
    if (!NT_SUCCESS(status))
      return status;
    if (reg_type != REG_DWORD || size != sizeof(flags))
      *state = 2; /* InstallStateFailedInstall */
    else if (flags & 0x20u) /* CONFIGFLAG_REINSTALL */
      *state = 1;
    else if (flags & 0x40u) /* CONFIGFLAG_FAILEDINSTALL */
      *state = 2;
    else if (flags & 0x400u) /* CONFIGFLAG_FINISH_INSTALL */
      *state = 3;
  } while (!*state && to_parent(instance));
  return STATUS_SUCCESS;
}

/* DEVICE_REMOVAL_POLICY, decided by the closest device that can be removed. */
static ULONG removal_policy(WCHAR *instance)
{
  do {
    if (!_wcsnicmp(instance, L"USB\\VID_", 8))
      return 3; /* RemovalPolicyExpectSurpriseRemoval */
    ULONG caps = 0, reg_type = 0, size = 0;
    NTSTATUS status = query_enum_value(instance, L"Capabilities", &reg_type,
                                       &caps, sizeof(caps), &size);
    if (NT_SUCCESS(status) && (caps & 4u)) /* CM_DEVCAP_REMOVABLE */
      return 2; /* RemovalPolicyExpectOrderlyRemoval */
  } while (to_parent(instance));
  return 1; /* RemovalPolicyExpectNoRemoval */
}

/* DEVICE_REGISTRY_PROPERTY of wdm.h. */
enum {
  DevicePropertyDeviceDescription,
  DevicePropertyHardwareID,
  DevicePropertyCompatibleIDs,
  DevicePropertyBootConfiguration,
  DevicePropertyBootConfigurationTranslated,
  DevicePropertyClassName,
  DevicePropertyClassGuid,
  DevicePropertyDriverKeyName,
  DevicePropertyManufacturer,
  DevicePropertyFriendlyName,
  DevicePropertyLocationInformation,
  DevicePropertyPhysicalDeviceObjectName,
  DevicePropertyBusTypeGuid,
  DevicePropertyLegacyBusType,
  DevicePropertyBusNumber,
  DevicePropertyEnumeratorName,
  DevicePropertyAddress,
  DevicePropertyUINumber,
  DevicePropertyInstallState,
  DevicePropertyRemovalPolicy,
  DevicePropertyResourceRequirements,
  DevicePropertyAllocatedResources,
  DevicePropertyContainerID,
};

NTSTATUS IopPnpGetDeviceProperty(PDEVICE_OBJECT pdo, ULONG property,
                                 ULONG length, PVOID buffer, PULONG result)
{
    if (result)
        *result = 0;
    WCHAR instance[INSTANCE_CHARS];
    WCHAR devpath[128];
    if (!lookup_devnode_instance(pdo, instance, RTL_NUMBER_OF(instance),
                                 devpath, RTL_NUMBER_OF(devpath)))
        return STATUS_INVALID_DEVICE_REQUEST;
    ULONG reg_type = 0;
    switch (property & 0xFFFu) {
    case DevicePropertyDeviceDescription:
        return query_enum_value(instance, L"DeviceDesc", &reg_type, buffer,
                                length, result);
    case DevicePropertyHardwareID:
        return query_enum_value(instance, L"HardwareID", &reg_type, buffer,
                                length, result);
    case DevicePropertyCompatibleIDs:
        return query_enum_value(instance, L"CompatibleIDs", &reg_type, buffer,
                                length, result);
    case DevicePropertyBootConfiguration:
        return STATUS_OBJECT_NAME_NOT_FOUND;
    /* a device without resources has an empty list, which is no error. */
    case DevicePropertyBootConfigurationTranslated:
    case DevicePropertyResourceRequirements:
    case DevicePropertyAllocatedResources:
        return STATUS_SUCCESS;
    case DevicePropertyClassName:
        return query_enum_value(instance, L"Class", &reg_type, buffer, length,
                                result);
    case DevicePropertyClassGuid:
        return query_enum_value(instance, L"ClassGUID", &reg_type, buffer,
                                length, result);
    case DevicePropertyDriverKeyName:
        return query_enum_value(instance, L"Driver", &reg_type, buffer, length,
                                result);
    case DevicePropertyManufacturer:
        return query_enum_value(instance, L"Mfg", &reg_type, buffer, length,
                                result);
    case DevicePropertyFriendlyName:
        return query_enum_value(instance, L"FriendlyName", &reg_type, buffer,
                                length, result);
    case DevicePropertyLocationInformation:
        return query_enum_value(instance, L"LocationInformation", &reg_type,
                                buffer, length, result);
    case DevicePropertyPhysicalDeviceObjectName: {
        if (!devpath[0])
            return STATUS_SUCCESS;
        ULONG need = (ULONG)((wcslen(devpath) + 1) * sizeof(WCHAR));
        return copy_prop_bytes(devpath, need, length, buffer, result);
    }
    case DevicePropertyBusTypeGuid: {
      static const GUID guid_pci = {
        0xc8ebdfb0, 0xb510, 0x11d0,
        {0x80, 0xe5, 0x00, 0xa0, 0xc9, 0x25, 0x42, 0xe3}};
      static const GUID guid_acpi = {
        0xdab019f0, 0xe307, 0x11d0,
        {0x94, 0x95, 0x00, 0xa0, 0xc9, 0x0a, 0x46, 0x26}};
      static const GUID guid_usb = {
        0x9d7debbc, 0xc85d, 0x11d1,
        {0x9e, 0xb4, 0x00, 0x60, 0x08, 0xc3, 0xa1, 0x9a}};
      static const GUID guid_hid = {
        0xeeaf37d0, 0x1963, 0x47c4,
        {0xaa, 0x48, 0x72, 0x47, 0x6d, 0xb7, 0xcf, 0x49}};
      const GUID *g = !_wcsnicmp(instance, L"PCI\\", 4) ? &guid_pci
                      : !_wcsnicmp(instance, L"USB\\", 4) ? &guid_usb
                      : !_wcsnicmp(instance, L"HID\\", 4) ? &guid_hid
                                                          : &guid_acpi;
      return copy_prop_bytes(g, sizeof(GUID), length, buffer, result);
    }
    case DevicePropertyLegacyBusType: {
      ULONG bus = !_wcsnicmp(instance, L"PCI\\", 4) ? 5u : 15u;
      return copy_prop_bytes(&bus, sizeof(bus), length, buffer, result);
    }
    case DevicePropertyBusNumber: {
      ULONG bus_num = 0;
      if (!_wcsnicmp(instance, L"PCI\\", 4)) {
        const IOP_PCI_DEVICE *list = nullptr;
        ULONG count = IopPciDevices(&list);
        for (ULONG i = 0; i < count; i++) {
          if (!_wcsicmp(list[i].Instance, instance)) {
            bus_num = list[i].Bus;
            break;
          }
        }
      }
      return copy_prop_bytes(&bus_num, sizeof(bus_num), length, buffer, result);
    }
    case DevicePropertyEnumeratorName: {
        WCHAR en[32] = {};
        ULONG n = 0;
        while (instance[n] && instance[n] != L'\\' &&
               n < RTL_NUMBER_OF(en) - 1) {
            en[n] = instance[n];
            n++;
        }
        en[n] = 0;
        return copy_prop_bytes(en, (n + 1) * sizeof(WCHAR), length, buffer,
                               result);
    }
    case DevicePropertyAddress:
        return query_enum_value(instance, L"Address", &reg_type, buffer, length,
                                result);
    case DevicePropertyUINumber:
        return query_enum_value(instance, L"UINumber", &reg_type, buffer,
                                length, result);
    case DevicePropertyInstallState: {
      ULONG state;
      NTSTATUS status = install_state(instance, &state);
      if (!NT_SUCCESS(status))
        return status;
      return copy_prop_bytes(&state, sizeof(state), length, buffer, result);
    }
    case DevicePropertyRemovalPolicy: {
      ULONG policy = removal_policy(instance);
      return copy_prop_bytes(&policy, sizeof(policy), length, buffer, result);
    }
    case DevicePropertyContainerID:
      return query_enum_value(instance, L"ContainerID", &reg_type, buffer,
                              length, result);
    default:
        return STATUS_INVALID_PARAMETER_2;
    }
}

NTSTATUS IopPnpGetDevicePropertyData(PDEVICE_OBJECT pdo, const void *key,
                                     ULONG lcid, ULONG flags, ULONG size,
                                     PVOID data, PULONG required, PULONG type)
{
    (void)lcid;
    (void)flags;
    if (required)
        *required = 0;
    if (type)
        *type = 0;
    if (!key)
        return STATUS_INVALID_PARAMETER;
    WCHAR instance[INSTANCE_CHARS];
    WCHAR devpath[128];
    if (!lookup_devnode_instance(pdo, instance, RTL_NUMBER_OF(instance),
                                 devpath, RTL_NUMBER_OF(devpath)))
        return STATUS_INVALID_DEVICE_REQUEST;
    typedef struct DEVPROPKEY_ {
        GUID Fmtid;
        ULONG Pid;
    } DEVPROPKEY_;
    const DEVPROPKEY_ *pk = (const DEVPROPKEY_ *)key;
    static const GUID devpkey_device = {
        0xa45c254e, 0xdf1c, 0x4efd,
        {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}};
    static const GUID devpkey_instance = {
        0x78c34fc8, 0x104a, 0x4aca,
        {0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57}};
    if (!memcmp(&pk->Fmtid, &devpkey_instance, sizeof(GUID)) &&
        pk->Pid == 256) {
        if (type)
            *type = 18; /* DEVPROP_TYPE_STRING */
        ULONG need = (ULONG)((wcslen(instance) + 1) * sizeof(WCHAR));
        return copy_prop_bytes(instance, need, size, data, required);
    }
    if (memcmp(&pk->Fmtid, &devpkey_device, sizeof(GUID)))
        return STATUS_OBJECT_NAME_NOT_FOUND;
    PCWSTR value = nullptr;
    ULONG out_type = 18; /* DEVPROP_TYPE_STRING */
    switch (pk->Pid) {
    case 2:
        value = L"DeviceDesc";
        break;
    case 3:
        value = L"HardwareID";
        out_type = 0x2012;
        break;
    case 4:
        value = L"CompatibleIDs";
        out_type = 0x2012;
        break;
    case 6:
        value = L"Service";
        break;
    case 9:
        value = L"Class";
        break;
    case 10: {
        WCHAR gstr[64] = {};
        ULONG need = sizeof(gstr), reg_type = 0;
        NTSTATUS st = query_enum_value(instance, L"ClassGUID", &reg_type, gstr,
                                       sizeof(gstr), &need);
        if (!NT_SUCCESS(st))
            return st;
        GUID g = {};
        if (!parse_guid_string(gstr, &g))
            return STATUS_OBJECT_NAME_NOT_FOUND;
        if (type)
            *type = 13; /* DEVPROP_TYPE_GUID */
        return copy_prop_bytes(&g, sizeof(g), size, data, required);
    }
    case 11:
        value = L"Driver";
        break;
    case 13:
        value = L"Mfg";
        break;
    case 14:
        value = L"FriendlyName";
        break;
    case 15:
        value = L"LocationInformation";
        break;
    case 16:
        if (!devpath[0])
            return STATUS_OBJECT_NAME_NOT_FOUND;
        break;
    case 24:
        break;
    case 30:
        value = L"Address";
        out_type = 7; /* DEVPROP_TYPE_UINT32 */
        break;
    default:
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    NTSTATUS status;
    if (value) {
        ULONG reg_type = 0;
        status = query_enum_value(instance, value, &reg_type, data, size,
                                  required);
    }
    else {
        ULONG property = pk->Pid == 16 ? DevicePropertyPhysicalDeviceObjectName
                                       : DevicePropertyEnumeratorName;
        status = IopPnpGetDeviceProperty(pdo, property, size, data, required);
    }
    if (type && (NT_SUCCESS(status) || status == STATUS_BUFFER_TOO_SMALL))
        *type = out_type;
    return status;
}

/* calls back for each interface of the class, from a copy taken under the lock. */
void IopPnpEachInterface(const GUID *klass, NTSTATUS(NTAPI *visit)(PVOID context, PCWSTR path), PVOID context)
{
    ULONG chars = IopPnpInterfaceList(klass, nullptr, 0) + 64;
    PWSTR list = ExAllocatePool2(POOL_FLAG_PAGED, chars * sizeof(WCHAR), KI_TAG('P', 'n', 'p', 'L'));
    if (!list)
        return;
    if (IopPnpInterfaceList(klass, list, chars) <= chars)
        for (PWSTR p = list; *p; p += wcslen(p) + 1)
            visit(context, p + 4);
    ExFreePool(list);
}

/* ------------------------------------------------------------------ interfaces of drivers */

#define DEVICE_CLASSES_KEY                                                     \
  L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\"
#define PARAMETERS_KEY L"\\Device Parameters"
#define GUID_CHARS 38
#define INTERFACE_KEY_CHARS (IOP_INTERFACE_CHARS + 160)

/* takes the prefix off the name a driver has for an interface. */
static NTSTATUS plain_path(PCUNICODE_STRING link, PWSTR path)
{
  static const PCWSTR prefixes[] = {
    L"\\??\\", L"\\\\?\\", L"\\GLOBAL??\\",
  };
  if (!link || !link->Buffer || !link->Length)
    return STATUS_INVALID_PARAMETER;
  SIZE_T chars = link->Length / sizeof(WCHAR);
  for (ULONG i = 0; i < RTL_NUMBER_OF(prefixes); i++) {
    SIZE_T n = wcslen(prefixes[i]);
    if (chars <= n || _wcsnicmp(link->Buffer, prefixes[i], n))
      continue;
    if (chars - n >= IOP_INTERFACE_CHARS)
      break;
    memcpy(path, link->Buffer + n, (chars - n) * sizeof(WCHAR));
    path[chars - n] = 0;
    return STATUS_SUCCESS;
  }
  return STATUS_OBJECT_NAME_INVALID;
}

/*
 * an interface has a key for its device in the class, and one below it for
 * its reference string, which is # alone without one. gives the length of the
 * first, 0 for a path that names no class.
 */
static SIZE_T interface_key(PCWSTR path, PWSTR key)
{
  PCWSTR reference = wcschr(path, L'\\');
  SIZE_T chars = reference ? (SIZE_T)(reference - path) : wcslen(path);
  PCWSTR klass = path + chars - GUID_CHARS;
  if (chars <= GUID_CHARS || klass[-1] != L'#' || klass[0] != L'{' ||
      klass[GUID_CHARS - 1] != L'}')
    return 0;

  wcscpy(key, DEVICE_CLASSES_KEY);
  SIZE_T at = wcslen(key);
  memcpy(key + at, klass, GUID_CHARS * sizeof(WCHAR));
  at += GUID_CHARS;
  wcscpy(key + at, L"\\##?#");
  at += 5;
  memcpy(key + at, path, chars * sizeof(WCHAR));
  at += chars;
  wcscpy(key + at, L"\\#");
  if (reference)
    wcscat(key, reference + 1);
  return at;
}

/* name is the path with its \\?\ prefix. */
static NTSTATUS write_interface_keys(PCWSTR name, PCWSTR instance)
{
  WCHAR path[INTERFACE_KEY_CHARS];
  SIZE_T device = interface_key(name + 4, path);
  if (!device)
    return STATUS_OBJECT_NAME_INVALID;

  ExAcquireFastMutex(&CmpLock);
  CM_NODE *key = CmpOpenPath(path, TRUE);
  if (key)
    set_value(key, L"SymbolicLink", name, FALSE);
  wcscat(path, PARAMETERS_KEY);
  BOOLEAN made = CmpOpenPath(path, TRUE) != nullptr;
  path[device] = 0;
  key = CmpOpenPath(path, TRUE);
  if (key)
    set_value(key, L"DeviceInstance", instance, FALSE);
  CmpUnlock();
  return key && made ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/* an interface registered before is found again, and stays as it is. */
NTSTATUS IopPnpRegisterInterface(PDEVICE_OBJECT pdo, const GUID *klass,
                                 PCWSTR reference, PUNICODE_STRING link)
{
  WCHAR instance[INSTANCE_CHARS];
  if (!lookup_devnode_instance(pdo, instance, RTL_NUMBER_OF(instance), nullptr,
                               0))
    return STATUS_INVALID_DEVICE_REQUEST;
  DEVINTERFACE *fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh),
                                        KI_TAG('P', 'n', 'p', 'I'));
  if (!fresh)
    return STATUS_INSUFFICIENT_RESOURCES;
  fresh->Class = *klass;
  fresh->Registered = TRUE;
  wcscpy(fresh->Reference, reference);
  make_link(fresh->Link, instance, klass);

  WCHAR name[IOP_INTERFACE_CHARS + 4] = L"\\\\?\\";
  interface_path(fresh, name + 4, IOP_INTERFACE_CHARS);

  UNICODE_STRING target;
  NTSTATUS status = ObpQueryNameString(pdo, &target, fresh->Target,
                                       DEVICE_PATH_CHARS);
  if (NT_SUCCESS(status) && !target.Length)
    status = STATUS_INVALID_DEVICE_REQUEST;
  if (NT_SUCCESS(status))
    status = write_interface_keys(name, instance);
  if (NT_SUCCESS(status)) {
    lock();
    DEVNODE *d = node_of(pdo);
    DEVINTERFACE *known = d ? find_interface(d, klass, reference) : nullptr;
    if (!d) {
      status = STATUS_INVALID_DEVICE_REQUEST;
    }
    else if (!known) {
      InsertTailList(&d->Interfaces, &fresh->Links);
      fresh = nullptr;
    }
    else if (known->Registered && !known->Enabled) {
      wcscpy(known->Target, fresh->Target);
    }
    unlock();
  }
  if (fresh)
    ExFreePool(fresh);
  if (!NT_SUCCESS(status))
    return status;

  name[1] = L'?';
  return RtlCreateUnicodeString(link, name) ? STATUS_SUCCESS
                                            : STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS IopPnpSetInterfaceState(PCUNICODE_STRING link, BOOLEAN enable)
{
  WCHAR path[IOP_INTERFACE_CHARS];
  NTSTATUS status = plain_path(link, path);
  if (!NT_SUCCESS(status))
    return status;

  lock();
  DEVNODE *d;
  DEVINTERFACE *i = find_path(path, &d);
  if (!i)
    status = STATUS_OBJECT_NAME_NOT_FOUND;
  else if (!enable)
    disable_interface(d, i);
  else if (i->Enabled)
    status = STATUS_OBJECT_NAME_EXISTS;
  else if (d->Gate == GATE_SHUT)
    status = STATUS_INVALID_DEVICE_REQUEST;
  else if (d->Gate == GATE_WAITS)
    i->Deferred = TRUE;
  else
    status = enable_interface(d, i);
  unlock();
  return status;
}

NTSTATUS IopPnpOpenInterfaceKey(PCUNICODE_STRING link, ACCESS_MASK access,
                                PHANDLE key)
{
  WCHAR name[IOP_INTERFACE_CHARS + 4] = L"\\\\?\\";
  WCHAR path[INTERFACE_KEY_CHARS], instance[INSTANCE_CHARS] = {};
  NTSTATUS status = plain_path(link, name + 4);
  if (!NT_SUCCESS(status))
    return status;
  if (!interface_key(name + 4, path))
    return STATUS_OBJECT_NAME_INVALID;

  /* the interfaces of mime's own devices get their keys here. */
  lock();
  DEVNODE *d;
  DEVINTERFACE *i = find_path(name + 4, &d);
  if (i && !i->Registered)
    wcscpy(instance, d->Instance);
  unlock();
  if (instance[0])
    write_interface_keys(name, instance);

  ExAcquireFastMutex(&CmpLock);
  BOOLEAN known = CmpOpenPath(path, FALSE) != nullptr;
  wcscat(path, PARAMETERS_KEY);
  if (known)
    CmpOpenPath(path, TRUE);
  CmpUnlock();
  if (!known)
    return STATUS_NOINTERFACE;

  UNICODE_STRING text;
  OBJECT_ATTRIBUTES attributes;
  RtlInitUnicodeString(&text, path);
  InitializeObjectAttributes(&attributes, &text,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  return ZwOpenKey(key, access, &attributes);
}

/*
 * the interface of another class the same device registered with the same reference string, named in the form the
 * given name has.
 */
NTSTATUS NTAPI IoGetDeviceInterfaceAlias(PUNICODE_STRING link, const GUID *klass, PUNICODE_STRING alias)
{
    if (!link || !link->Buffer || !link->Length || link->Length > link->MaximumLength)
        return STATUS_INVALID_PARAMETER;
    WCHAR path[IOP_INTERFACE_CHARS + 4];
    ULONG n = link->Length / sizeof(WCHAR);
    if (n < 5 || n >= RTL_NUMBER_OF(path) || link->Buffer[0] != L'\\' || link->Buffer[3] != L'\\' ||
        !((link->Buffer[1] == L'?' && link->Buffer[2] == L'?') || (link->Buffer[1] == L'\\' && link->Buffer[2] == L'?')))
        return STATUS_INVALID_PARAMETER;
    memcpy(path, link->Buffer + 4, (n - 4) * sizeof(WCHAR));
    path[n - 4] = 0;
    NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
    lock();
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        DEVINTERFACE *from = nullptr;
        for (LIST_ENTRY *f = d->Interfaces.Flink; f != &d->Interfaces && !from; f = f->Flink)
            if (path_matches(CONTAINING_RECORD(f, DEVINTERFACE, Links), path))
                from = CONTAINING_RECORD(f, DEVINTERFACE, Links);
        if (!from)
            continue;
        for (LIST_ENTRY *f = d->Interfaces.Flink; f != &d->Interfaces; f = f->Flink) {
            DEVINTERFACE *i = CONTAINING_RECORD(f, DEVINTERFACE, Links);
            if (memcmp(&i->Class, klass, sizeof(GUID)) || !same(i->Reference, from->Reference))
                continue;
            WCHAR out[IOP_INTERFACE_CHARS + 4];
            memcpy(out, link->Buffer, 4 * sizeof(WCHAR));
            interface_path(i, out + 4, RTL_NUMBER_OF(out) - 4);
            status = RtlCreateUnicodeString(alias, out) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        break;
    }
    unlock();
    return status;
}

/* ------------------------------------------------------------------ device stacks */

#define ENUM_KEY L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\"
#define CLASS_KEY                                                              \
  L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
#define STACK_TAG KI_TAG('P', 'n', 'p', 'S')

/* a driver with an AddDevice routine. */
typedef struct PNP_DRIVER {
  LIST_ENTRY Links;
  PDRIVER_OBJECT Driver;
} PNP_DRIVER;

/* a driver of a stack, whose AddDevice is called once for it. */
typedef struct PNP_LAYER {
  LIST_ENTRY Links;
  PDRIVER_OBJECT Driver;
  BOOLEAN Absent; /* it has no device in the stack. */
} PNP_LAYER;

/* the registered drivers, each with its place in the stack of one device. */
typedef struct PNP_PLAN {
  ULONG Count;
  ULONG Placed;
  PDRIVER_OBJECT Function;
  struct {
    PDRIVER_OBJECT Driver;
    ULONG Place; /* from 1 at the bottom, 0 without a place. */
  } At[];
} PNP_PLAN;

typedef struct PNP_NAMES {
  PWSTR Text;
  ULONG Used, Room;
} PNP_NAMES;

static PDRIVER_OBJECT g_pnp_driver;
static PDEVICE_OBJECT g_api_device;
static ULONG g_pass;
static LONG g_worker_queued;

/* the strings of a value with an empty one after them, freed by the caller. */
static PWSTR read_strings(PCWSTR key, PCWSTR name)
{
  ULONG type = 0, length = 0;
  if (CmQueryValue(key, name, &type, nullptr, &length) !=
      STATUS_BUFFER_OVERFLOW)
    return nullptr;
  if (type != REG_SZ && type != REG_EXPAND_SZ && type != REG_MULTI_SZ)
    return nullptr;

  PWSTR text = ExAllocatePool2(POOL_FLAG_PAGED,
                               length + 3 * sizeof(WCHAR), STACK_TAG);
  if (text && !NT_SUCCESS(CmQueryValue(key, name, &type, text, &length))) {
    ExFreePool(text);
    return nullptr;
  }
  return text;
}

static PWSTR enum_strings(PCWSTR instance, PCWSTR name)
{
  WCHAR key[INSTANCE_CHARS + 64] = ENUM_KEY;
  wcscat(key, instance);
  return read_strings(key, name);
}

static ULONG enum_dword(PCWSTR instance, PCWSTR name, ULONG missing)
{
  ULONG type = 0, value = 0, size = 0;
  NTSTATUS status = query_enum_value(instance, name, &type, &value,
                                     sizeof(value), &size);
  return NT_SUCCESS(status) && type == REG_DWORD && size == sizeof(value)
           ? value
           : missing;
}

static void collect_name(PVOID context, PCWSTR name, ULONG chars)
{
  PNP_NAMES *names = context;
  if (names->Used + chars + 2 > names->Room) {
    ULONG room = (names->Used + chars + 2) * 2;
    PWSTR text = ExAllocatePool2(POOL_FLAG_PAGED, room * sizeof(WCHAR),
                                 STACK_TAG);
    if (!text)
      return;
    if (names->Text) {
      memcpy(text, names->Text, names->Used * sizeof(WCHAR));
      ExFreePool(names->Text);
    }
    names->Text = text;
    names->Room = room;
  }
  memcpy(names->Text + names->Used, name, chars * sizeof(WCHAR));
  names->Used += chars + 1;
}

/* the names of the keys below a key, as read_strings gives strings. */
static PWSTR list_subkeys(PCWSTR key)
{
  PNP_NAMES names = {};
  CmEnumerateSubkeys(key, collect_name, &names);
  return names.Text;
}

static PNP_PLAN *take_plan(void)
{
  lock();
  ULONG count = 0;
  for (LIST_ENTRY *e = g_drivers.Flink; e != &g_drivers; e = e->Flink)
    count++;

  PNP_PLAN *plan = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*plan) + count * sizeof(plan->At[0]),
    STACK_TAG);
  if (plan)
    for (LIST_ENTRY *e = g_drivers.Flink; e != &g_drivers; e = e->Flink) {
      PDRIVER_OBJECT driver = CONTAINING_RECORD(e, PNP_DRIVER, Links)->Driver;
      ObReferenceObject(driver);
      plan->At[plan->Count++].Driver = driver;
    }
  unlock();
  return plan;
}

static void release_plan(PNP_PLAN *plan)
{
  for (ULONG i = 0; i < plan->Count; i++)
    ObDereferenceObject(plan->At[i].Driver);
  ExFreePool(plan);
}

static void place_driver(PNP_PLAN *plan, PCWSTR service, BOOLEAN function)
{
  UNICODE_STRING name;
  RtlInitUnicodeString(&name, service);
  for (ULONG i = 0; i < plan->Count; i++) {
    PDRIVER_OBJECT driver = plan->At[i].Driver;
    if (!RtlEqualUnicodeString(&driver->DriverExtension->ServiceKeyName, &name,
                               TRUE))
      continue;
    if (!plan->At[i].Place)
      plan->At[i].Place = ++plan->Placed;
    if (function)
      plan->Function = driver;
    return;
  }
}

/* finds the drivers the registry names for a device, in windows' order. */
static void place_drivers(PNP_PLAN *plan, PCWSTR instance, PCWSTR klass)
{
  static const struct {
    PCWSTR Value;
    BOOLEAN Class;
  } order[] = {
    {L"LowerFilters", FALSE}, {L"LowerFilters", TRUE}, {L"Service", FALSE},
    {L"UpperFilters", FALSE}, {L"UpperFilters", TRUE},
  };
  plan->Placed = 0;
  plan->Function = nullptr;
  for (ULONG i = 0; i < plan->Count; i++)
    plan->At[i].Place = 0;

  /* CONFIGFLAG_DISABLED and CONFIGFLAG_REMOVED. */
  if (enum_dword(instance, L"ConfigFlags", 0) & 3)
    return;

  WCHAR class_key[128] = CLASS_KEY;
  PWSTR guid = enum_strings(instance, L"ClassGUID");
  PCWSTR name = guid ? guid : klass;
  if (name && wcslen(name) < CLASS_CHARS)
    wcscat(class_key, name);
  else
    class_key[0] = 0;
  if (guid)
    ExFreePool(guid);

  for (ULONG i = 0; i < RTL_NUMBER_OF(order); i++) {
    if (order[i].Class && !class_key[0])
      continue;
    PWSTR names = order[i].Class ? read_strings(class_key, order[i].Value)
                                 : enum_strings(instance, order[i].Value);
    if (!names)
      continue;
    BOOLEAN function = i == 2;
    for (PWSTR s = names; *s; s += wcslen(s) + 1) {
      place_driver(plan, s, function);
      if (function)
        break;
    }
    ExFreePool(names);
  }
}

/* an installer registers a root device in the registry alone. */
static void find_root_device(PNP_PLAN *plan, PCWSTR instance)
{
  lock();
  BOOLEAN known = find(instance) != nullptr;
  unlock();
  if (known || enum_dword(instance, L"Phantom", 0))
    return;
  place_drivers(plan, instance, nullptr);
  if (!plan->Placed)
    return;
  PWSTR klass = enum_strings(instance, L"ClassGUID");
  insert_node(instance, nullptr, klass);
  if (klass)
    ExFreePool(klass);
}

static void find_root_devices(PNP_PLAN *plan)
{
  PWSTR ids = list_subkeys(ENUM_KEY L"ROOT");
  for (PWSTR id = ids; id && *id; id += wcslen(id) + 1) {
    WCHAR key[INSTANCE_CHARS + 64] = ENUM_KEY L"ROOT\\";
    if (wcslen(id) + 6 >= INSTANCE_CHARS)
      continue;
    wcscat(key, id);
    PWSTR list = list_subkeys(key);
    for (PWSTR s = list; s && *s; s += wcslen(s) + 1) {
      WCHAR instance[INSTANCE_CHARS] = L"ROOT\\";
      if (wcslen(id) + wcslen(s) + 7 > INSTANCE_CHARS)
        continue;
      wcscat(instance, id);
      wcscat(instance, L"\\");
      wcscat(instance, s);
      find_root_device(plan, instance);
    }
    if (list)
      ExFreePool(list);
  }
  if (ids)
    ExFreePool(ids);
}

static void rest(void)
{
  LARGE_INTEGER wait = {.QuadPart = -10 * 10000};
  KeDelayExecutionThread(KernelMode, FALSE, &wait);
}

/* sends a request to the top of a stack and waits for it. */
static NTSTATUS send_pnp(PDEVICE_OBJECT base, const IO_STACK_LOCATION *request,
                         ULONG_PTR *information, BOOLEAN *pended)
{
  NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;
  PDEVICE_OBJECT top = IoGetAttachedDeviceReference(base);
  PIRP irp = IoAllocateIrp(top->StackSize, FALSE);
  /* a removal that is not told leaves devices of a driver that may unload. */
  while (!irp && request->MinorFunction == IRP_MN_REMOVE_DEVICE) {
    rest();
    irp = IoAllocateIrp(top->StackSize, FALSE);
  }
  if (irp) {
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    irp->Tail.Overlay.Thread = PsCurrentThread();
    PIO_STACK_LOCATION next = IoGetNextIrpStackLocation(irp);
    next->MajorFunction = IRP_MJ_PNP;
    next->MinorFunction = request->MinorFunction;
    next->Parameters = request->Parameters;
    status = IoSynchronousCallDriver(top, irp);
    if (information)
      *information = irp->IoStatus.Information;
    if (pended)
      *pended = irp->PendingReturned;
    IoFreeIrp(irp);
  }
  ObDereferenceObject(top);
  return status;
}

static NTSTATUS pnp_request(PDEVICE_OBJECT base, UCHAR minor, BOOLEAN *pended)
{
  IO_STACK_LOCATION request = {.MinorFunction = minor};
  return send_pnp(base, &request, nullptr, pended);
}

/* what a stack answers to a question, 0 for nothing. */
static ULONG_PTR pnp_query(PDEVICE_OBJECT base,
                           const IO_STACK_LOCATION *request)
{
  ULONG_PTR answer = 0;
  return NT_SUCCESS(send_pnp(base, request, &answer, nullptr)) ? answer : 0;
}

/* a stack about to go takes no handle and no filter. */
static void hold_stack(PDEVICE_OBJECT base, BOOLEAN hold)
{
  KIRQL irql;
  KeAcquireSpinLock(&IopDatabaseLock, &irql);
  for (PDEVICE_OBJECT d = base; d; d = d->AttachedDevice) {
    PDEVOBJ_EXTENSION ext = d->DeviceObjectExtension;
    if (hold)
      ext->ExtensionFlags |= DOE_REMOVE_PENDING;
    else
      ext->ExtensionFlags &= ~DOE_REMOVE_PENDING;
  }
  KeReleaseSpinLock(&IopDatabaseLock, irql);
}

static BOOLEAN stack_in_use(PDEVICE_OBJECT base)
{
  BOOLEAN used = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&IopDatabaseLock, &irql);
  for (PDEVICE_OBJECT d = base; d && !used; d = d->AttachedDevice)
    used = d->ReferenceCount != 0;
  KeReleaseSpinLock(&IopDatabaseLock, irql);
  return used;
}

static PNP_LAYER *layer_of(DEVNODE *d, PDRIVER_OBJECT driver)
{
  for (LIST_ENTRY *e = d->Stack.Flink; e != &d->Stack; e = e->Flink) {
    PNP_LAYER *layer = CONTAINING_RECORD(e, PNP_LAYER, Links);
    if (layer->Driver == driver)
      return layer;
  }
  return nullptr;
}

static void drop_layer(PNP_LAYER *layer)
{
  RemoveEntryList(&layer->Links);
  ObDereferenceObject(layer->Driver);
  ExFreePool(layer);
}

static void drop_base(DEVNODE *d)
{
  lock();
  PDEVICE_OBJECT base = d->Base;
  d->Base = nullptr;
  unlock();
  if (base)
    ObDereferenceObject(base);
}

/* the device a bus driver reported is there without a stack as well. */
static void clear_layers(DEVNODE *d)
{
  while (!IsListEmpty(&d->Stack))
    drop_layer(CONTAINING_RECORD(d->Stack.Flink, PNP_LAYER, Links));
  if (!d->Reported)
    drop_base(d);
}

/*
 * a driver that keeps its device past its removal would leave a stack that
 * calls it after it unloads, so what is left goes here.
 */
static void sweep_stack(DEVNODE *d)
{
  for (;;) {
    PDEVICE_OBJECT top = IoGetAttachedDeviceReference(d->Base);
    PDEVOBJ_EXTENSION ext = top->DeviceObjectExtension;
    PDEVICE_OBJECT below = top == d->Base ? nullptr : ext->AttachedTo;
    BOOLEAN ours = below && layer_of(d, top->DriverObject);
    if (ours) {
      IoDetachDevice(below);
      IoDeleteDevice(top);
    }
    ObDereferenceObject(top);
    if (!ours)
      return;
  }
}

static void set_gate(DEVNODE *d, PNP_GATE gate)
{
  lock();
  d->Gate = gate;
  for (LIST_ENTRY *e = d->Interfaces.Flink; e != &d->Interfaces; e = e->Flink) {
    DEVINTERFACE *i = CONTAINING_RECORD(e, DEVINTERFACE, Links);
    if (gate == GATE_SHUT && i->Registered)
      disable_interface(d, i);
    if (gate != GATE_OPEN || !i->Deferred)
      continue;
    i->Deferred = FALSE;
    NTSTATUS status = enable_interface(d, i);
    if (!NT_SUCCESS(status))
      KiLogPrintf("no link for %ls: %08x", i->Link, status);
  }
  unlock();
}

static void remove_stack(DEVNODE *d)
{
  BOOLEAN pended;
  set_gate(d, GATE_SHUT);
  hold_stack(d->Base, TRUE);
  NTSTATUS status = pnp_request(d->Base, IRP_MN_REMOVE_DEVICE, &pended);
  if (!NT_SUCCESS(status))
    KiLogPrintf("the drivers of %ls failed to remove it: %08x", d->Instance,
                status);

  /* a driver that finishes on another thread detaches a little later. */
  for (ULONG i = 0; pended && d->Base->AttachedDevice && i < 100; i++)
    rest();
  if (!pended)
    sweep_stack(d);
  hold_stack(d->Base, FALSE);
  d->Started = d->Surprised = FALSE;
}

static void drop_own_device(DEVNODE *d)
{
  lock();
  PDEVICE_OBJECT own = d->Own;
  d->Own = nullptr;
  unlock();
  if (own)
    IoDeleteDevice(own);
}

static void release_node(DEVNODE *d)
{
  while (d) {
    lock();
    BOOLEAN last = --d->Refs == 0;
    unlock();
    if (!last)
      return;
    DEVNODE *bus = d->Reported ? d->Parent : nullptr;
    ExFreePool(d);
    d = bus;
  }
}

/* forgets a node out of the tree whose drivers left it. */
static void bury(DEVNODE *d)
{
  clear_layers(d);
  drop_base(d);
  drop_own_device(d);
  lock();
  RemoveEntryList(&d->Links);
  unlock();
  release_node(d);
}

static BOOLEAN has_leaving_child(DEVNODE *bus)
{
  BOOLEAN found = FALSE;
  lock();
  for (LIST_ENTRY *e = g_leaving.Flink; e != &g_leaving && !found; e = e->Flink)
    found = CONTAINING_RECORD(e, DEVNODE, Links)->Parent == bus;
  unlock();
  return found;
}

/* a bus with the devices its drivers reported, each after its parent. */
typedef struct PNP_BRANCH {
  ULONG Count;
  DEVNODE *At[];
} PNP_BRANCH;

static PNP_BRANCH *take_branch(DEVNODE *bus)
{
  lock();
  ULONG room = 1;
  for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink)
    room++;
  PNP_BRANCH *branch = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*branch) + room * sizeof(branch->At[0]),
    STACK_TAG);
  if (branch) {
    bus->Refs++;
    branch->At[branch->Count++] = bus;
    for (ULONG i = 0; i < branch->Count; i++)
      for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        if (!d->Reported || d->Parent != branch->At[i])
          continue;
        d->Refs++;
        branch->At[branch->Count++] = d;
      }
  }
  unlock();
  return branch;
}

static BOOLEAN may_go(DEVNODE *d)
{
  hold_stack(d->Base, TRUE);
  if (has_leaving_child(d))
    return FALSE;
  if (d->Started &&
      !NT_SUCCESS(pnp_request(d->Base, IRP_MN_QUERY_REMOVE_DEVICE, nullptr)))
    return FALSE;
  return !stack_in_use(d->Base);
}

/*
 * removes a started stack its drivers agree to part with. the devices on a bus
 * go first, its drivers report them again when they start again.
 */
static BOOLEAN take_down(DEVNODE *d)
{
  PNP_BRANCH *branch = take_branch(d);
  if (!branch)
    return FALSE;

  BOOLEAN agreed = TRUE;
  ULONG asked = branch->Count;
  while (agreed && asked)
    agreed = may_go(branch->At[--asked]);
  for (; !agreed && asked < branch->Count; asked++) {
    DEVNODE *stays = branch->At[asked];
    hold_stack(stays->Base, FALSE);
    if (stays->Started)
      pnp_request(stays->Base, IRP_MN_CANCEL_REMOVE_DEVICE, nullptr);
  }

  for (ULONG i = branch->Count; i-- > 0;) {
    DEVNODE *goes = branch->At[i];
    if (agreed && i) {
      lock();
      if (!goes->Gone)
        leave_node(goes);
      unlock();
    }
    if (agreed)
      remove_stack(goes);
    if (agreed && i)
      bury(goes);
    release_node(goes);
  }
  ExFreePool(branch);
  return agreed;
}

/* the names below are those of mime's own devices. */
#define FIRST_OWN_DEVICE 0x80u

static ULONG g_device_number = FIRST_OWN_DEVICE;

static PDEVICE_OBJECT make_device(DEVNODE *d)
{
  PDEVICE_OBJECT device = nullptr;
  NTSTATUS status = STATUS_OBJECT_NAME_COLLISION;
  ULONG mine = 0;
  if (!g_pnp_driver)
    return nullptr;
  while (status == STATUS_OBJECT_NAME_COLLISION) {
    WCHAR text[32];
    UNICODE_STRING name;
    mine = g_device_number++;
    _snwprintf(text, RTL_NUMBER_OF(text), OWN_DEVICE_NAME, mine);
    RtlInitUnicodeString(&name, text);
    status = IoCreateDevice(g_pnp_driver, 0, &name, FILE_DEVICE_CONTROLLER,
                            FILE_AUTOGENERATED_DEVICE_NAME, FALSE, &device);
  }
  if (!NT_SUCCESS(status)) {
    KiLogPrintf("no device object for %ls: %08x", d->Instance, status);
    return nullptr;
  }
  device->Flags |= DO_BUS_ENUMERATED_DEVICE;
  device->Flags &= ~DO_DEVICE_INITIALIZING;

  lock();
  BOOLEAN wanted = !d->Gone && !d->Pdo && !d->Own;
  if (wanted) {
    d->Own = d->Pdo = device;
    d->OwnNumber = mine;
    ((PDEVOBJ_EXTENSION)device->DeviceObjectExtension)->DeviceNode = d;
    ObReferenceObject(device);
  }
  unlock();
  if (wanted)
    return device;
  IoDeleteDevice(device);
  return nullptr;
}

/* the physical device of a node, referenced. */
static PDEVICE_OBJECT reference_device(DEVNODE *d)
{
  lock();
  PDEVICE_OBJECT device = d->Pdo;
  if (device)
    ObReferenceObject(device);
  unlock();
  return device || d->Reported ? device : make_device(d);
}

static NTSTATUS add_device(DEVNODE *d, PDRIVER_OBJECT driver)
{
  PDRIVER_ADD_DEVICE add = driver->DriverExtension->AddDevice;
  NTSTATUS status = (NTSTATUS)KiInvokeCallback4(
    (PVOID)add, FALSE, (ULONG_PTR)driver, (ULONG_PTR)d->Base, 0, 0);
  if (!NT_SUCCESS(status))
    KiLogPrintf("%wZ did not take %ls: %08x", &driver->DriverName, d->Instance,
                status);
  return status;
}

static void build_stack(DEVNODE *d, PDEVICE_OBJECT device, PNP_PLAN *plan)
{
  if (d->Base != device) {
    ObReferenceObject(device);
    lock();
    d->Base = device;
    unlock();
  }
  set_gate(d, GATE_WAITS);
  device->Flags |= DO_BUS_ENUMERATED_DEVICE;
  device->Flags &= ~DO_DEVICE_INITIALIZING;

  BOOLEAN added = FALSE, failed = FALSE;
  for (ULONG place = 1; place <= plan->Placed; place++) {
    ULONG i = 0;
    while (plan->At[i].Place != place)
      i++;
    PDRIVER_OBJECT driver = plan->At[i].Driver;
    PNP_LAYER *layer = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*layer),
                                       STACK_TAG);
    if (!layer) {
      failed = TRUE;
      break;
    }
    ObReferenceObject(driver);
    layer->Driver = driver;
    layer->Absent = failed || !NT_SUCCESS(add_device(d, driver));
    InsertTailList(&d->Stack, &layer->Links);
    if (!layer->Absent)
      added = TRUE;
    else if (driver == plan->Function)
      failed = TRUE; /* a device works without a filter, not without this. */
  }
  if (!added) {
    set_gate(d, GATE_SHUT);
    return;
  }

  d->Started = TRUE;
  if (!failed) {
    NTSTATUS status = pnp_request(device, IRP_MN_START_DEVICE, nullptr);
    if (NT_SUCCESS(status)) {
      set_gate(d, GATE_OPEN);
      d->Rescan = TRUE;
      return;
    }
    KiLogPrintf("%ls did not start: %08x", d->Instance, status);
  }
  remove_stack(d);
}

/* builds the stack of a device, again when another driver belongs to it. */
static void settle_node(DEVNODE *d, PNP_PLAN *plan)
{
  place_drivers(plan, d->Instance, d->Class);
  if (!plan->Placed)
    return;
  PDEVICE_OBJECT device = reference_device(d);
  if (!device)
    return;
  BOOLEAN current = d->Base == device;
  for (ULONG i = 0; i < plan->Count && current; i++)
    current = !plan->At[i].Place || layer_of(d, plan->At[i].Driver);
  if (!current && (!d->Started || take_down(d))) {
    clear_layers(d);
    build_stack(d, device, plan);
    if (d->Own != device)
      drop_own_device(d);
  }
  ObDereferenceObject(device);
}

/* the next node of a list the pass has not seen, referenced. */
static DEVNODE *next_node(LIST_ENTRY *list, ULONG pass)
{
  DEVNODE *next = nullptr;
  lock();
  for (LIST_ENTRY *e = list->Flink; e != list && !next; e = e->Flink) {
    DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
    if (d->Pass == pass)
      continue;
    d->Pass = pass;
    d->Refs++;
    next = d;
  }
  unlock();
  return next;
}

/* a device object plugged in again stands for a node of its own by now. */
static BOOLEAN device_taken(PDEVICE_OBJECT device)
{
  lock();
  PDEVOBJ_EXTENSION ext = device->DeviceObjectExtension;
  BOOLEAN taken = ext->DeviceNode != nullptr;
  unlock();
  return taken;
}

static void surprise(DEVNODE *d)
{
  if (!d->Started || d->Surprised)
    return;
  hold_stack(d->Base, TRUE);
  pnp_request(d->Base, IRP_MN_SURPRISE_REMOVAL, nullptr);
  d->Surprised = TRUE;
}

/* parts with the stack of a device that went, once no handle is open. */
static void part_with(DEVNODE *d)
{
  if (d->Started && !d->Surprised && !d->Reported)
    take_down(d);
  surprise(d);
  if (d->Started || d->Reported) {
    hold_stack(d->Base, TRUE);
    if (has_leaving_child(d) ||
        (stack_in_use(d->Base) && !device_taken(d->Base)))
      return;
    remove_stack(d);
  }
  bury(d);
}

/* the devices that went from a bus all hear of it before the first removal. */
static void part_with_leaving(void)
{
  ULONG pass = ++g_pass;
  for (DEVNODE *d; (d = next_node(&g_leaving, pass)); release_node(d))
    if (d->Reported)
      surprise(d);
  pass = ++g_pass;
  for (DEVNODE *d; (d = next_node(&g_leaving, pass)); release_node(d))
    part_with(d);
}

/* ------------------------------------------------------------------ devices on a bus */

#define ENUM_ROOT L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum"
#define PREFIX_CHARS 32
#define ID_LIST_CHARS 1024
#define ANY_SLASHES (-1)

/*
 * windows keeps an id with _ for its spaces, and takes none with a comma, a
 * character outside ascii or another number of backslashes. a list of ids ends
 * in an empty one.
 */
static BOOLEAN fix_id(PWSTR id, LONG slashes)
{
  BOOLEAN list = slashes == ANY_SLASHES;
  ULONG room = list ? ID_LIST_CHARS : INSTANCE_CHARS;
  LONG found = 0;
  for (ULONG i = 0; i < room; i++) {
    WCHAR c = id[i];
    if (!c && list && id[i + 1])
      continue;
    if (!c)
      return i && (list || found == slashes);
    if (c < L' ' || c > 0x7F || c == L',')
      return FALSE;
    if (c == L' ')
      id[i] = L'_';
    if (c == L'\\')
      found++;
  }
  return FALSE;
}

static PWSTR ask_id(PDEVICE_OBJECT device, BUS_QUERY_ID_TYPE type,
                    LONG slashes)
{
  IO_STACK_LOCATION request = {.MinorFunction = IRP_MN_QUERY_ID};
  request.Parameters.QueryId.IdType = type;
  PWSTR id = (PWSTR)pnp_query(device, &request);
  if (id && !fix_id(id, slashes)) {
    ExFreePool(id);
    return nullptr;
  }
  return id;
}

static PWSTR ask_text(PDEVICE_OBJECT device, DEVICE_TEXT_TYPE type)
{
  IO_STACK_LOCATION request = {.MinorFunction = IRP_MN_QUERY_DEVICE_TEXT};
  request.Parameters.QueryDeviceText.DeviceTextType = type;
  request.Parameters.QueryDeviceText.LocaleId =
    HalBootInfo->locale_lcid ? HalBootInfo->locale_lcid : 0x0409;
  return (PWSTR)pnp_query(device, &request);
}

static BOOLEAN ask_capabilities(PDEVICE_OBJECT device,
                                DEVICE_CAPABILITIES *caps)
{
  *caps = (DEVICE_CAPABILITIES){
    .Size = sizeof(*caps),
    .Version = 1,
    .Address = 0xFFFFFFFF,
    .UINumber = 0xFFFFFFFF,
  };
  IO_STACK_LOCATION request = {.MinorFunction = IRP_MN_QUERY_CAPABILITIES};
  request.Parameters.DeviceCapabilities.Capabilities = caps;
  return NT_SUCCESS(send_pnp(device, &request, nullptr, nullptr));
}

static void set_enum_value(PCWSTR instance, PCWSTR name, ULONG type,
                           const void *data, SIZE_T size)
{
  WCHAR key[INSTANCE_CHARS + 64] = ENUM_KEY;
  wcscat(key, instance);
  CmSetValue(key, name, type, data, (ULONG)size);
}

static void save_capabilities(PCWSTR instance, const DEVICE_CAPABILITIES *caps)
{
  /* the CM_DEVCAP bits of cfgmgr32.h. */
  ULONG bits = caps->LockSupported | caps->EjectSupported << 1 |
               caps->Removable << 2 | caps->DockDevice << 3 |
               caps->UniqueID << 4 | caps->SilentInstall << 5 |
               caps->RawDeviceOK << 6 | caps->SurpriseRemovalOK << 7 |
               caps->HardwareDisabled << 8 | caps->NonDynamic << 9 |
               caps->SecureDevice << 10;
  set_enum_value(instance, L"Capabilities", REG_DWORD, &bits, sizeof(bits));
  if (caps->Address != 0xFFFFFFFF)
    set_enum_value(instance, L"Address", REG_DWORD, &caps->Address,
                   sizeof(caps->Address));
  if (caps->UINumber != 0xFFFFFFFF)
    set_enum_value(instance, L"UINumber", REG_DWORD, &caps->UINumber,
                   sizeof(caps->UINumber));
}

/* tells the devices of a bus from those of another one, for good. */
static void parent_prefix(DEVNODE *bus, PWSTR prefix)
{
  ULONG unique = enum_dword(bus->Instance, L"UniqueParentID", 0xFFFFFFFF);
  if (unique != 0xFFFFFFFF) {
    _snwprintf(prefix, PREFIX_CHARS, L"%x", unique);
    return;
  }
  PWSTR kept = enum_strings(bus->Instance, L"ParentIdPrefix");
  BOOLEAN found = kept && *kept && wcslen(kept) < PREFIX_CHARS;
  if (found)
    wcscpy(prefix, kept);
  if (kept)
    ExFreePool(kept);
  if (found)
    return;

  ULONG level = 0, hash = 0;
  lock();
  for (DEVNODE *d = bus; d; d = d->Parent)
    level++;
  unlock();
  for (PCWSTR p = bus->Instance; *p; p++)
    hash = 37 * hash + towupper(*p);
  hash *= 0u - 314159269u;
  if ((LONG)hash < 0)
    hash = 0u - hash;
  hash %= 1000000007u;

  WCHAR counter[48];
  _snwprintf(counter, RTL_NUMBER_OF(counter), L"NextParentID.%x.%x", hash,
             level);
  ULONG type = 0, number = 0, size = sizeof(number);
  if (!NT_SUCCESS(CmQueryValue(ENUM_ROOT, counter, &type, &number, &size)) ||
      type != REG_DWORD)
    number = 0;
  ULONG next = number + 1;
  CmSetValue(ENUM_ROOT, counter, REG_DWORD, &next, sizeof(next));
  _snwprintf(prefix, PREFIX_CHARS, L"%x&%x&%x", level, hash, number);
  set_enum_value(bus->Instance, L"ParentIdPrefix", REG_SZ, prefix,
                 (wcslen(prefix) + 1) * sizeof(WCHAR));
}

/* an id that is not unique in the machine follows the prefix of its bus. */
static BOOLEAN name_child(DEVNODE *bus, PCWSTR device, PCWSTR id,
                          BOOLEAN unique, PWSTR instance)
{
  WCHAR prefix[PREFIX_CHARS] = {};
  if (unique && !id)
    return FALSE;
  if (!unique)
    parent_prefix(bus, prefix);
  int chars = _snwprintf(instance, INSTANCE_CHARS, L"%s\\%s%s%s", device,
                         prefix, prefix[0] && id ? L"&" : L"", id ? id : L"");
  return chars > 0 && chars < INSTANCE_CHARS;
}

/* the name of a device for its links, which a bus driver may leave to us. */
static void name_device(PDEVICE_OBJECT device, PWSTR path)
{
  UNICODE_STRING name;
  NTSTATUS status = ObpQueryNameString(device, &name, path, DEVICE_PATH_CHARS);
  if (NT_SUCCESS(status) && name.Length)
    return;
  path[0] = 0;
  if (!NT_SUCCESS(status) ||
      !(device->Characteristics & FILE_AUTOGENERATED_DEVICE_NAME))
    return;

  do {
    _snwprintf(path, DEVICE_PATH_CHARS, OWN_DEVICE_NAME, g_device_number++);
    RtlInitUnicodeString(&name, path);
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name,
                               OBJ_PERMANENT | OBJ_KERNEL_HANDLE, nullptr,
                               nullptr);
    ObReferenceObject(device);
    status = ObInsertObjectNamed(device, &attributes, 0, KernelMode, nullptr);
  } while (status == STATUS_OBJECT_NAME_COLLISION);
  if (NT_SUCCESS(status))
    device->Flags |= DO_DEVICE_HAS_NAME;
  else
    path[0] = 0;
}

static NTSTATUS insert_child(DEVNODE *bus, PDEVICE_OBJECT device,
                             PCWSTR instance, PCWSTR klass)
{
  PDEVOBJ_EXTENSION ext = device->DeviceObjectExtension;
  DEVNODE *d = make_node(instance, klass);
  if (!d)
    return STATUS_INSUFFICIENT_RESOURCES;
  name_device(device, d->DevicePath);

  lock();
  BOOLEAN wanted = !bus->Gone && !ext->DeviceNode && !find(instance);
  if (wanted) {
    ObReferenceObject(device);
    d->Pdo = d->Base = device;
    ext->DeviceNode = d;
    device->Flags |= DO_BUS_ENUMERATED_DEVICE;
    bus->Refs++;
    d->Parent = bus;
    d->Reported = TRUE;
    InsertTailList(&g_devnodes, &d->Links);
    changed();
  }
  unlock();
  if (wanted)
    return STATUS_SUCCESS;
  ExFreePool(d);
  return STATUS_OBJECT_NAME_COLLISION;
}

static NTSTATUS describe_child(DEVNODE *bus, PDEVICE_OBJECT device,
                               PCWSTR instance, const DEVICE_CAPABILITIES *caps)
{
  PWSTR known = enum_strings(instance, L"DeviceDesc");
  PWSTR klass = enum_strings(instance, L"ClassGUID");
  PWSTR text = ask_text(device, DeviceTextDescription);
  PWSTR location = ask_text(device, DeviceTextLocationInformation);
  PWSTR hardware = ask_id(device, BusQueryHardwareIDs, ANY_SLASHES);
  PWSTR compatible = ask_id(device, BusQueryCompatibleIDs, ANY_SLASHES);

  MIME_DEVICE_PROPERTIES props = {
    .DeviceDesc = known ? nullptr : text,
    .HardwareIds = hardware,
    .CompatibleIds = compatible,
    .Location = location,
  };
  NTSTATUS status = write_properties(instance, &props);
  if (NT_SUCCESS(status)) {
    save_capabilities(instance, caps);
    status = insert_child(bus, device, instance, klass);
  }

  PWSTR strings[] = {known, klass, text, location, hardware, compatible};
  for (ULONG i = 0; i < RTL_NUMBER_OF(strings); i++)
    if (strings[i])
      ExFreePool(strings[i]);
  return status;
}

/* gives a node to a device its bus driver reported for the first time. */
static void add_child(DEVNODE *bus, PDEVICE_OBJECT device)
{
  PWSTR device_id = ask_id(device, BusQueryDeviceID, 1);
  DEVICE_CAPABILITIES caps;
  BOOLEAN unique = ask_capabilities(device, &caps) && caps.UniqueID;
  PWSTR id = ask_id(device, BusQueryInstanceID, 0);

  WCHAR instance[INSTANCE_CHARS];
  BOOLEAN named = device_id && name_child(bus, device_id, id, unique, instance);
  if (named && unique) {
    lock();
    BOOLEAN taken = find(instance) != nullptr;
    unlock();
    if (taken)
      named = name_child(bus, device_id, id, FALSE, instance);
  }
  NTSTATUS status = named ? describe_child(bus, device, instance, &caps)
                          : STATUS_OBJECT_NAME_INVALID;
  if (!NT_SUCCESS(status))
    KiLogPrintf("no node for the device %ls on %ls: %08x",
                named       ? instance
                : device_id ? device_id
                            : L"without an id",
                bus->Instance, status);
  if (device_id)
    ExFreePool(device_id);
  if (id)
    ExFreePool(id);
}

/* asks the drivers of a device for the devices on it, and follows them. */
static void enumerate_bus(DEVNODE *bus)
{
  IO_STACK_LOCATION request = {.MinorFunction = IRP_MN_QUERY_DEVICE_RELATIONS};
  request.Parameters.QueryDeviceRelations.Type = BusRelations;
  PDEVICE_RELATIONS found = (PDEVICE_RELATIONS)pnp_query(bus->Base, &request);
  if (!found)
    return;

  lock();
  for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
    DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
    d->Missing = d->Reported && d->Parent == bus;
  }
  for (ULONG i = 0; i < found->Count; i++) {
    PDEVICE_OBJECT device = found->Objects[i];
    if (!device)
      KeBugCheckEx(PNP_DETECTED_FATAL_ERROR, 8, (ULONG_PTR)bus->Base,
                   found->Count, i);
    PDEVOBJ_EXTENSION ext = device->DeviceObjectExtension;
    if (ext->ExtensionFlags & DOE_DELETE_PENDING)
      KeBugCheckEx(PNP_DETECTED_FATAL_ERROR, 4, (ULONG_PTR)device, 0, 0);
    DEVNODE *known = node_of(device);
    if (known)
      known->Missing = FALSE;
  }
  BOOLEAN lost = FALSE;
  for (DEVNODE *d; (d = reported_child(bus, TRUE)); lost = TRUE)
    leave_tree(d);
  unlock();
  if (lost)
    part_with_leaving();

  for (ULONG i = 0; i < found->Count; i++) {
    PDEVICE_OBJECT device = found->Objects[i];
    lock();
    BOOLEAN known = node_of(device) != nullptr;
    unlock();
    if (!known)
      add_child(bus, device);
    ObDereferenceObject(device);
  }
  ExFreePool(found);
}

static void rescan(DEVNODE *d)
{
  lock();
  BOOLEAN wanted = d->Rescan && !d->Gone;
  d->Rescan = FALSE;
  unlock();
  if (wanted && d->Started)
    enumerate_bus(d);
}

static void settle_all(void)
{
  part_with_leaving();
  PNP_PLAN *plan = take_plan();
  if (!plan)
    return;
  if (plan->Count) {
    find_root_devices(plan);
    ULONG pass = ++g_pass;
    /* the devices found on a bus come after it, in the same pass. */
    for (DEVNODE *d; (d = next_node(&g_devnodes, pass)); release_node(d)) {
      settle_node(d, plan);
      rescan(d);
    }
  }
  release_plan(plan);
}

/* one thread at a time works on the stacks. lock held. */
static BOOLEAN claim_stacks(void)
{
  if (g_owner)
    return FALSE;
  g_owner = KiCurrentThread();
  KeClearEvent(&g_idle);
  return TRUE;
}

/* does what came up in the meantime, then lets go of the stacks. */
static void leave_stacks(void)
{
  for (;;) {
    lock();
    BOOLEAN done = !g_dirty;
    g_dirty = FALSE;
    if (done) {
      g_owner = nullptr;
      KeSetEvent(&g_idle, IO_NO_INCREMENT, FALSE);
    }
    unlock();
    if (done)
      return;
    settle_all();
  }
}

/* never waits: the thread that has the stacks does this work as well. */
static void settle(void)
{
  lock();
  g_dirty = TRUE;
  BOOLEAN mine = claim_stacks();
  unlock();
  if (mine)
    leave_stacks();
}

static void NTAPI settle_worker(PVOID context)
{
  __atomic_store_n(&g_worker_queued, 0, __ATOMIC_RELEASE);
  settle();
}

static void settle_later(void)
{
  static WORK_QUEUE_ITEM item = {.WorkerRoutine = settle_worker};
  if (!__atomic_exchange_n(&g_worker_queued, 1, __ATOMIC_ACQ_REL))
    ExQueueWorkItem(&item, 1 /* DelayedWorkQueue */);
}

/* the callers may hold the registry, and drivers read it. */
static void stacks_changed(void)
{
  lock();
  BOOLEAN wanted = !IsListEmpty(&g_drivers) || !IsListEmpty(&g_leaving);
  unlock();
  if (wanted)
    settle_later();
}

void IopPnpDeviceClosed(void)
{
  settle_later();
}

/*
 * looks for the devices on a bus, and starts the drivers of the new ones. a
 * thread that works on the stacks already does it for the caller.
 */
void IopPnpQueryBusRelations(PDEVICE_OBJECT device)
{
  lock();
  DEVNODE *d = node_of(device);
  if (d)
    d->Rescan = TRUE;
  unlock();
  if (d)
    settle();
}

void IopPnpStartDriver(PDRIVER_OBJECT driver)
{
  if (!driver->DriverExtension->AddDevice)
    return;
  PNP_DRIVER *record = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*record),
                                       STACK_TAG);
  if (!record) {
    KiLogPrintf("no memory for the devices of %wZ", &driver->DriverName);
    return;
  }
  ObReferenceObject(driver);
  record->Driver = driver;
  lock();
  InsertTailList(&g_drivers, &record->Links);
  unlock();
  settle();
}

/* lock held. */
static PNP_DRIVER *find_driver(PDRIVER_OBJECT driver)
{
  for (LIST_ENTRY *e = g_drivers.Flink; e != &g_drivers; e = e->Flink) {
    PNP_DRIVER *record = CONTAINING_RECORD(e, PNP_DRIVER, Links);
    if (record->Driver == driver)
      return record;
  }
  return nullptr;
}

/*
 * an AddDevice routine may ask for the unload itself, and its thread has the
 * stacks. a chain of such requests ends with the time limit.
 */
static BOOLEAN wait_for_stacks(PKTHREAD requester)
{
  LARGE_INTEGER limit = {.QuadPart = -30ll * 10000000};
  for (;;) {
    lock();
    PKTHREAD owner = g_owner;
    BOOLEAN mine = claim_stacks();
    unlock();
    if (mine)
      return TRUE;
    if (owner == requester ||
        KeWaitForSingleObject(&g_idle, Executive, KernelMode, FALSE, &limit) !=
          STATUS_WAIT_0)
      return FALSE;
  }
}

/* takes a driver out of every stack. FALSE while one of its devices is used. */
BOOLEAN IopPnpStopDriver(PDRIVER_OBJECT driver, PKTHREAD requester)
{
  lock();
  BOOLEAN known = find_driver(driver) != nullptr;
  unlock();
  if (!known)
    return TRUE;
  if (!wait_for_stacks(requester))
    return FALSE;

  BOOLEAN free = TRUE;
  part_with_leaving();
  ULONG pass = ++g_pass;
  for (DEVNODE *d; (d = next_node(&g_leaving, pass)); release_node(d))
    if (layer_of(d, driver))
      free = FALSE;
  for (DEVNODE *d; free && (d = next_node(&g_devnodes, pass));
       release_node(d)) {
    PNP_LAYER *layer = layer_of(d, driver);
    if (!layer)
      continue;
    if (layer->Absent || !d->Started)
      drop_layer(layer);
    else if (take_down(d))
      clear_layers(d);
    else
      free = FALSE;
  }

  lock();
  PNP_DRIVER *record = free ? find_driver(driver) : nullptr;
  if (record)
    RemoveEntryList(&record->Links);
  /* the other drivers of these devices get their stacks back. */
  g_dirty = TRUE;
  unlock();
  if (record) {
    ObDereferenceObject(driver);
    ExFreePool(record);
  }
  leave_stacks();
  return free;
}

/* ------------------------------------------------------------------ physical devices */

/* a device mime made for a node of the tree, whose driver is its bus driver. */
BOOLEAN IopPnpIsPhysicalDevice(PDEVICE_OBJECT device)
{
  PDRIVER_OBJECT driver = device->DriverObject;
  PDEVOBJ_EXTENSION ext = device->DeviceObjectExtension;
  if (device == g_api_device || !driver ||
      !(driver->Flags & DRVO_BUILTIN_DRIVER))
    return FALSE;
  return (device->Flags & DO_BUS_ENUMERATED_DEVICE) ||
         (ext && ext->DeviceNode);
}

static PWSTR copy_string(PCWSTR text)
{
  SIZE_T size = (wcslen(text) + 1) * sizeof(WCHAR);
  PWSTR copy = ExAllocatePool2(POOL_FLAG_PAGED, size, STACK_TAG);
  if (copy)
    memcpy(copy, text, size);
  return copy;
}

static PWSTR query_id(PDEVICE_OBJECT device, BUS_QUERY_ID_TYPE type)
{
  WCHAR instance[INSTANCE_CHARS];
  if (!lookup_devnode_instance(device, instance, RTL_NUMBER_OF(instance),
                               nullptr, 0))
    return nullptr;
  PWSTR last = wcsrchr(instance, L'\\');
  switch (type) {
    case BusQueryDeviceID:
      if (last)
        *last = 0;
      return copy_string(instance);
    case BusQueryInstanceID:
      return last ? copy_string(last + 1) : nullptr;
    case BusQueryHardwareIDs:
      return enum_strings(instance, L"HardwareID");
    case BusQueryCompatibleIDs:
      return enum_strings(instance, L"CompatibleIDs");
    case BusQueryContainerID:
      return enum_strings(instance, L"ContainerID");
    default:
      return nullptr;
  }
}

static NTSTATUS query_capabilities(PDEVICE_OBJECT device,
                                   PDEVICE_CAPABILITIES caps)
{
  if (!caps || caps->Version > 1 || (caps->Size && caps->Size < sizeof(*caps)))
    return STATUS_UNSUCCESSFUL;
  caps->Size = sizeof(*caps);
  caps->Version = 1;
  caps->Address = caps->UINumber = 0xFFFFFFFF;
  caps->DeviceState[PowerSystemUnspecified] = PowerDeviceUnspecified;
  caps->DeviceState[PowerSystemWorking] = PowerDeviceD0;
  for (ULONG i = PowerSystemSleeping1; i < PowerSystemMaximum; i++)
    caps->DeviceState[i] = PowerDeviceD3;
  caps->SystemWake = PowerSystemUnspecified;
  caps->DeviceWake = PowerDeviceUnspecified;
  caps->D1Latency = caps->D2Latency = caps->D3Latency = 0;

  WCHAR instance[INSTANCE_CHARS];
  if (!lookup_devnode_instance(device, instance, RTL_NUMBER_OF(instance),
                               nullptr, 0))
    return STATUS_SUCCESS;
  caps->Address = enum_dword(instance, L"Address", 0xFFFFFFFF);
  caps->UINumber = enum_dword(instance, L"UINumber", 0xFFFFFFFF);

  /* the CM_DEVCAP bits of cfgmgr32.h. */
  ULONG bits = enum_dword(instance, L"Capabilities", 0);
  caps->LockSupported = (bits & 0x1) != 0;
  caps->EjectSupported = (bits & 0x2) != 0;
  caps->Removable = (bits & 0x4) != 0;
  caps->DockDevice = (bits & 0x8) != 0;
  caps->UniqueID = (bits & 0x10) != 0;
  caps->SilentInstall = (bits & 0x20) != 0;
  caps->RawDeviceOK = (bits & 0x40) != 0;
  caps->SurpriseRemovalOK = (bits & 0x80) != 0;
  caps->HardwareDisabled = (bits & 0x100) != 0;
  caps->NonDynamic = (bits & 0x200) != 0;
  caps->SecureDevice = (bits & 0x400) != 0;
  return STATUS_SUCCESS;
}

/* what the bus does not know keeps the status it came with. */
static NTSTATUS bus_pnp(PDEVICE_OBJECT device, PIRP irp)
{
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  NTSTATUS unchanged = irp->IoStatus.Status;
  switch (stack->MinorFunction) {
    case IRP_MN_START_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_REMOVE_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
    case IRP_MN_STOP_DEVICE:
    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_FILTER_RESOURCE_REQUIREMENTS:
    case IRP_MN_DEVICE_USAGE_NOTIFICATION:
    case IRP_MN_SURPRISE_REMOVAL:
      return STATUS_SUCCESS;
    case IRP_MN_QUERY_PNP_DEVICE_STATE:
      irp->IoStatus.Information = 0;
      return STATUS_SUCCESS;
    case IRP_MN_QUERY_CAPABILITIES:
      return query_capabilities(
        device, stack->Parameters.DeviceCapabilities.Capabilities);
    case IRP_MN_QUERY_DEVICE_RELATIONS: {
      if (stack->Parameters.QueryDeviceRelations.Type != TargetDeviceRelation)
        return unchanged;
      PDEVICE_RELATIONS relations = ExAllocatePool2(
        POOL_FLAG_PAGED, sizeof(*relations), STACK_TAG);
      if (!relations)
        return STATUS_INSUFFICIENT_RESOURCES;
      ObReferenceObject(device);
      relations->Count = 1;
      relations->Objects[0] = device;
      irp->IoStatus.Information = (ULONG_PTR)relations;
      return STATUS_SUCCESS;
    }
    case IRP_MN_QUERY_ID: {
      PWSTR id = query_id(device, stack->Parameters.QueryId.IdType);
      if (!id)
        return unchanged;
      irp->IoStatus.Information = (ULONG_PTR)id;
      return STATUS_SUCCESS;
    }
    default:
      return unchanged;
  }
}

static NTSTATUS bus_power(PDEVICE_OBJECT device, PIRP irp)
{
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  switch (stack->MinorFunction) {
    case IRP_MN_SET_POWER:
      if (stack->Parameters.Power.Type == DevicePowerState)
        PoSetPowerState(device, DevicePowerState,
                        stack->Parameters.Power.State);
      return STATUS_SUCCESS;
    case IRP_MN_QUERY_POWER:
      return STATUS_SUCCESS;
    /* success here would tell the driver that its device woke the machine. */
    default:
      return irp->IoStatus.Status;
  }
}

NTSTATUS NTAPI IopPnpBusDispatch(PDEVICE_OBJECT device, PIRP irp)
{
  UCHAR major = IoGetCurrentIrpStackLocation(irp)->MajorFunction;
  NTSTATUS status = irp->IoStatus.Status;
  if (major == IRP_MJ_PNP)
    status = bus_pnp(device, irp);
  else if (major == IRP_MJ_POWER)
    status = bus_power(device, irp);
  irp->IoStatus.Status = status;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static NTSTATUS NTAPI pnp_pdo_dispatch(PDEVICE_OBJECT device, PIRP irp)
{
  return IopPnpIsPhysicalDevice(device) ? IopPnpBusDispatch(device, irp)
                                        : IopInvalidDeviceRequest(device, irp);
}

/* ------------------------------------------------------------------ NtPlugPlayControl */

/* appends a string to a multi-sz, counting what it needs past the end. */
static void append(MIME_PNP_REQUEST *r, ULONG capacity, ULONG *at, PCWSTR prefix, PCWSTR s)
{
    SIZE_T p = prefix ? wcslen(prefix) : 0, n = wcslen(s);
    if (*at + p + n + 1 < capacity) {
        if (p)
            memcpy(r->Out + *at, prefix, p * sizeof(WCHAR));
        memcpy(r->Out + *at + p, s, (n + 1) * sizeof(WCHAR));
    }
    *at += (ULONG)(p + n + 1);
}

/* \\?\, the link, then a backslash and the reference string. */
static void append_path(MIME_PNP_REQUEST *r, ULONG capacity, ULONG *at, const DEVINTERFACE *i)
{
    SIZE_T prefix = 4, n = wcslen(i->Link), ref = i->Reference[0] ? wcslen(i->Reference) + 1 : 0;
    if (*at + prefix + n + ref + 1 < capacity) {
        memcpy(r->Out + *at, L"\\\\?\\", prefix * sizeof(WCHAR));
        memcpy(r->Out + *at + prefix, i->Link, n * sizeof(WCHAR));
        if (ref) {
            r->Out[*at + prefix + n] = L'\\';
            memcpy(r->Out + *at + prefix + n + 1, i->Reference, (ref - 1) * sizeof(WCHAR));
        }
        r->Out[*at + prefix + n + ref] = 0;
    }
    *at += (ULONG)(prefix + n + ref + 1);
}

/*
 * the key of a phantom device, for an administrator. the key is the administrators' to change, since the calls that
 * set it up and remove it come from the caller's cfgmgr32 where windows' go through the manager.
 */
static NTSTATUS create_phantom(PCWSTR instance)
{
    if (!instance[0] || wcslen(instance) >= INSTANCE_CHARS)
        return STATUS_INVALID_PARAMETER;
    PTOKEN token = SepReferenceEffectiveToken(PsCurrentThread());
    BOOLEAN elevated = token && SepElevated(token);
    if (token)
        ObDereferenceObject(token);
    if (!elevated)
        return STATUS_ACCESS_DENIED;
    /* the registry's lock is taken outside the tree's, as where a driver adds a device. */
    lock();
    BOOLEAN live = find(instance) != nullptr;
    unlock();
    if (live)
        return STATUS_OBJECT_NAME_COLLISION;
    WCHAR path[INSTANCE_CHARS + 64] = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\";
    wcscat(path, instance);
    NTSTATUS status = STATUS_SUCCESS;
    ExAcquireFastMutex(&CmpLock);
    if (CmpOpenPath(path, FALSE)) {
        status = STATUS_OBJECT_NAME_COLLISION;
    } else {
        CM_NODE *key = CmpOpenPath(path, TRUE);
        ULONG phantom = 1;
        if (!key) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            CmpSetValue(key, L"Phantom", 7, REG_DWORD, &phantom, sizeof(phantom));
            SD_ACE aces[] = {{CONTAINER_INHERIT_ACE, 0xF003F /* KEY_ALL_ACCESS */, SeSidSystem},
                             {CONTAINER_INHERIT_ACE, 0xF003F, SeSidAdministrators},
                             {CONTAINER_INHERIT_ACE, 0x20019 /* KEY_READ */, SeSidUsers}};
            SD_BLOB *sd;
            if (!key->Sd && NT_SUCCESS(SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_PROTECTED, aces, 3, &sd)))
                key->Sd = sd;
        }
    }
    CmpUnlock();
    return status;
}

static NTSTATUS answer(MIME_PNP_REQUEST *r, ULONG capacity, MIME_PNP_CLASS klass)
{
    ULONG at = 0;
    switch (klass) {
    case MIME_PNP_LIST_INTERFACES:
        /* the interface paths of a class, for one device or all. */
        for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
            DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
            if (r->Instance[0] && !same(d->Instance, r->Instance))
                continue;
            for (LIST_ENTRY *f = d->Interfaces.Flink; f != &d->Interfaces; f = f->Flink) {
                DEVINTERFACE *i = CONTAINING_RECORD(f, DEVINTERFACE, Links);
                if (i->Enabled && (r->Flags || !memcmp(&i->Class, &r->Class, sizeof(GUID))))
                    append_path(r, capacity, &at, i);
            }
        }
        break;
    case MIME_PNP_LIST_DEVICES:
        for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink)
            append(r, capacity, &at, nullptr, CONTAINING_RECORD(e, DEVNODE, Links)->Instance);
        break;
    case MIME_PNP_INTERFACE_DEVICE: {
        /* the device and class of an interface path, with or without \\?\. */
        PCWSTR path = r->Instance;
        if (!wcsncmp(path, L"\\\\?\\", 4) || !wcsncmp(path, L"\\??\\", 4))
            path += 4;
        DEVNODE *d;
        DEVINTERFACE *i = find_path(path, &d);
        if (!i || !i->Enabled)
            return STATUS_NO_SUCH_DEVICE;
        r->Class = i->Class;
        append(r, capacity, &at, nullptr, d->Instance);
        break;
    }
    case MIME_PNP_RELATED: {
        DEVNODE *d = find(r->Instance), *related = nullptr;
        if (!d)
            return STATUS_NO_SUCH_DEVICE;
        BOOLEAN past = FALSE;
        for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes && !related; e = e->Flink) {
            DEVNODE *c = CONTAINING_RECORD(e, DEVNODE, Links);
            if (r->Flags == MIME_PNP_PARENT)
                related = d->Parent;
            else if (r->Flags == MIME_PNP_CHILD && c->Parent == d)
                related = c;
            else if (r->Flags == MIME_PNP_SIBLING) {
                if (c == d)
                    past = TRUE;
                else if (past && c->Parent == d->Parent)
                    related = c;
            }
        }
        if (!related)
            return STATUS_NO_SUCH_DEVICE;
        append(r, capacity, &at, nullptr, related->Instance);
        break;
    }
    case MIME_PNP_STATUS:
        if (!find(r->Instance))
            return STATUS_NO_SUCH_DEVICE;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }
    r->OutChars = at + (klass == MIME_PNP_LIST_INTERFACES || klass == MIME_PNP_LIST_DEVICES ? 1 : 0);
    if (r->OutChars > capacity)
        return STATUS_BUFFER_TOO_SMALL;
    if (klass == MIME_PNP_LIST_INTERFACES || klass == MIME_PNP_LIST_DEVICES)
        r->Out[at] = 0;
    return STATUS_SUCCESS;
}

/* waits for a generation other than the given one, sleeping without the lock. */
static NTSTATUS wait_change(MIME_PNP_REQUEST *r)
{
    for (;;) {
        lock();
        if (g_generation != r->Flags) {
            r->Flags = g_generation;
            unlock();
            return STATUS_SUCCESS;
        }
        if (!g_epoch) {
            g_epoch = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*g_epoch), KI_TAG('P', 'n', 'p', 'E'));
            if (!g_epoch) {
                unlock();
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            KeInitializeEvent(&g_epoch->Event, NotificationEvent, FALSE);
            g_epoch->Refs = 1;
        }
        PNP_EPOCH *e = g_epoch;
        __atomic_add_fetch(&e->Refs, 1, __ATOMIC_ACQ_REL);
        unlock();
        NTSTATUS status = KeWaitForSingleObject(&e->Event, UserRequest, UserMode, TRUE, nullptr);
        epoch_release(e);
        if (status != STATUS_WAIT_0)
            return status;
    }
}

/*
 * the host's audio devices are in the tree as endpoints. a change of their default one or of a format leaves the
 * tree as it is, yet programs learn of it the same way: mmdevapi waits for a generation and lists them again.
 */
static KEVENT g_host_changed;

static void host_changes(PVOID context)
{
    (void)context;
    for (;;) {
        IopSyncAudioEndpoints();
        lock();
        changed();
        unlock();
        KeWaitForSingleObject(&g_host_changed, Executive, KernelMode, FALSE, nullptr);
    }
}

void IopStartPnpHostChanges(void)
{
    KeInitializeEvent(&g_host_changed, SynchronizationEvent, FALSE);
    PsCreateSystemThread(nullptr, 0, nullptr, nullptr, nullptr, host_changes, nullptr);
}

/* called from the session interrupt on MIME_IRQ_AUDIO. */
void IopPnpHostChanged(void)
{
    KeSetEvent(&g_host_changed, IO_NO_INCREMENT, FALSE);
}

/* answers a request that lies in kernel memory. back is how much of it goes to the caller. */
static NTSTATUS run_request(ULONG klass, MIME_PNP_REQUEST *r, ULONG length, ULONG *back)
{
    NTSTATUS status;
    r->Instance[RTL_NUMBER_OF(r->Instance) - 1] = 0;
    ULONG capacity = (length - (ULONG)sizeof(MIME_PNP_REQUEST)) / sizeof(WCHAR);
    if (klass == MIME_PNP_WAIT_CHANGE) {
        status = wait_change(r);
        r->OutChars = 0;
    } else if (klass == MIME_PNP_CREATE_PHANTOM) {
        status = create_phantom(r->Instance);
        r->OutChars = 0;
    } else {
        lock();
        status = answer(r, capacity, (MIME_PNP_CLASS)klass);
        unlock();
    }
    *back = status == STATUS_BUFFER_TOO_SMALL ? (ULONG)sizeof(MIME_PNP_REQUEST)
                                              : (ULONG)sizeof(MIME_PNP_REQUEST) + r->OutChars * sizeof(WCHAR);
    if (*back > length)
        *back = length;
    return status;
}

NTSTATUS NTAPI NtPlugPlayControl(ULONG klass, PVOID user_buffer, ULONG length)
{
    if (length < sizeof(MIME_PNP_REQUEST) || length > 0x40000)
        return STATUS_INVALID_PARAMETER;
    MIME_PNP_REQUEST *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, KI_TAG('P', 'n', 'p', 'R'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = KiCopyFromUser(r, user_buffer, length);
    if (NT_SUCCESS(status)) {
        ULONG back;
        status = run_request(klass, r, length, &back);
        if (NT_SUCCESS(status) || status == STATUS_BUFFER_TOO_SMALL) {
            NTSTATUS copied = KiCopyToUser(user_buffer, r, back);
            if (!NT_SUCCESS(copied))
                status = copied;
        }
    }
    ExFreePool(r);
    return status;
}

/* ------------------------------------------------------------------ \Device\DeviceApi */

/*
 * the device of the plug and play manager for user mode, which windows' cfgmgr32 opens as \Device\DeviceApi\CMApi.
 * the wow64 layer of windows answers NtPlugPlayControl with STATUS_NOT_IMPLEMENTED, so mime's cfgmgr32 sends its
 * requests here in a 32-bit process: a buffered control whose function is the class and whose buffer is the request.
 * a small buffer is told in the request itself, since a failed control gives no data back.
 */
/* Windows cfgmgr32 PiCMGetDeviceIdList (0x00470803), PiCMGetDeviceInterfaceList (0x00470807), PiCMGetObjectProperty (0x00470813). */
#define IOCTL_CM_GET_DEVICE_ID_LIST 0x00470803u
#define IOCTL_CM_GET_DEVICE_INTERFACE_LIST 0x00470807u
#define IOCTL_CM_GET_OBJECT_PROPERTY 0x00470813u

typedef struct __attribute__((packed)) CM_DEVICE_LIST_IN {
    ULONG Size;
    ULONG Flags;
    ULONG64 FilterPtr;
    ULONG FilterBytes;
    ULONG OutHeaderSize;
} CM_DEVICE_LIST_IN;
MIME_STATIC_ASSERT(sizeof(CM_DEVICE_LIST_IN) == 24, "CM_DEVICE_LIST_IN");

typedef struct __attribute__((packed)) CM_INTERFACE_LIST_IN {
    ULONG Size;
    ULONG Flags;
    GUID ClassGuid;
    ULONG64 InstancePtr;
    ULONG InstanceBytes;
    ULONG OutHeaderSize;
} CM_INTERFACE_LIST_IN;
MIME_STATIC_ASSERT(sizeof(CM_INTERFACE_LIST_IN) == 40, "CM_INTERFACE_LIST_IN");

typedef struct __attribute__((packed)) CM_OBJECT_PROP_IN {
    ULONG Size;
    ULONG Flags;
    ULONG ObjectType;
    ULONG Reserved0;
    ULONG64 ObjectIdPtr;
    ULONG ObjectIdBytes;
    GUID PropFmtId;
    ULONG PropPid;
    ULONG Reserved1[5];
    ULONG OutHeaderSize;
} CM_OBJECT_PROP_IN;
MIME_STATIC_ASSERT(sizeof(CM_OBJECT_PROP_IN) == 72, "CM_OBJECT_PROP_IN");

static BOOLEAN prefix_matches(PCWSTR text, PCWSTR prefix)
{
    while (*prefix) {
        WCHAR a = *text, b = *prefix;
        if (a >= L'A' && a <= L'Z')
            a += 32;
        if (b >= L'A' && b <= L'Z')
            b += 32;
        if (a != b)
            return FALSE;
        text++;
        prefix++;
    }
    return *text == 0 || *text == L'\\';
}

static NTSTATUS cm_get_device_id_list(PIRP irp, PIO_STACK_LOCATION stack, ULONG_PTR *information)
{
    ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID sys_buf = irp->AssociatedIrp.SystemBuffer;
    if (!sys_buf || in_len != sizeof(CM_DEVICE_LIST_IN) || out_len < 20 || out_len > 0x100000)
        return STATUS_INVALID_PARAMETER;
    CM_DEVICE_LIST_IN in;
    memcpy(&in, sys_buf, sizeof(in));
    if (in.Size != sizeof(CM_DEVICE_LIST_IN) || in.OutHeaderSize != 20)
        return STATUS_INVALID_PARAMETER;
    WCHAR filter[INSTANCE_CHARS] = {};
    if (in.FilterPtr && in.FilterBytes >= sizeof(WCHAR)) {
        ULONG copy_bytes = in.FilterBytes;
        if (copy_bytes > (INSTANCE_CHARS - 1) * sizeof(WCHAR))
            copy_bytes = (INSTANCE_CHARS - 1) * sizeof(WCHAR);
        NTSTATUS status = KiCopyFromUser(filter, (PVOID)(ULONG_PTR)in.FilterPtr, copy_bytes);
        if (!NT_SUCCESS(status))
            return status;
        filter[INSTANCE_CHARS - 1] = 0;
    }
    ULONG capacity = (out_len - 20) / sizeof(WCHAR);
    SIZE_T req_size = sizeof(MIME_PNP_REQUEST) + (SIZE_T)capacity * sizeof(WCHAR);
    MIME_PNP_REQUEST *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, req_size, KI_TAG('P', 'n', 'p', 'D'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(r, 0, sizeof(MIME_PNP_REQUEST));
    ULONG at = 0;
    ULONG kind = in.Flags & 0xFFu;
    lock();
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        if (kind == 1 && filter[0] && !prefix_matches(d->Instance, filter))
            continue;
        append(r, capacity, &at, nullptr, d->Instance);
    }
    unlock();
    r->OutChars = at + 1;
    NTSTATUS result_status = STATUS_SUCCESS;
    ULONG data_bytes = r->OutChars * sizeof(WCHAR);
    if (out_len - 20 < data_bytes || r->OutChars > capacity)
        result_status = STATUS_BUFFER_TOO_SMALL;
    else
        r->Out[at] = 0;
    ULONG hdr[5] = {20, (ULONG)result_status, data_bytes, 0, 0};
    memcpy(sys_buf, hdr, sizeof(hdr));
    if (NT_SUCCESS(result_status) && data_bytes)
        memcpy((PUCHAR)sys_buf + 16, r->Out, data_bytes);
    *information = (NT_SUCCESS(result_status) ? data_bytes : 0) + 20;
    ExFreePool(r);
    return STATUS_SUCCESS;
}

static NTSTATUS cm_get_device_interface_list(PIRP irp, PIO_STACK_LOCATION stack, ULONG_PTR *information)
{
    ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID sys_buf = irp->AssociatedIrp.SystemBuffer;
    if (!sys_buf || in_len != sizeof(CM_INTERFACE_LIST_IN) || out_len < 20 || out_len > 0x100000)
        return STATUS_INVALID_PARAMETER;
    CM_INTERFACE_LIST_IN in;
    memcpy(&in, sys_buf, sizeof(in));
    if (in.Size != sizeof(CM_INTERFACE_LIST_IN) || in.OutHeaderSize != 20 || (in.Flags & ~0x10000u))
        return STATUS_INVALID_PARAMETER;
    ULONG capacity = (out_len - 20) / sizeof(WCHAR);
    SIZE_T req_size = sizeof(MIME_PNP_REQUEST) + (SIZE_T)capacity * sizeof(WCHAR);
    MIME_PNP_REQUEST *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, req_size, KI_TAG('P', 'n', 'p', 'I'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(r, 0, sizeof(MIME_PNP_REQUEST));
    r->Class = in.ClassGuid;
    if (in.InstancePtr && in.InstanceBytes >= sizeof(WCHAR)) {
        ULONG copy_bytes = in.InstanceBytes;
        if (copy_bytes > (INSTANCE_CHARS - 1) * sizeof(WCHAR))
            copy_bytes = (INSTANCE_CHARS - 1) * sizeof(WCHAR);
        NTSTATUS status = KiCopyFromUser(r->Instance, (PVOID)(ULONG_PTR)in.InstancePtr, copy_bytes);
        if (!NT_SUCCESS(status)) {
            ExFreePool(r);
            return status;
        }
        r->Instance[INSTANCE_CHARS - 1] = 0;
    }
    lock();
    NTSTATUS result_status = answer(r, capacity, MIME_PNP_LIST_INTERFACES);
    unlock();
    ULONG data_bytes = r->OutChars * sizeof(WCHAR);
    if (out_len - 20 < data_bytes)
        result_status = STATUS_BUFFER_TOO_SMALL;
    ULONG hdr[5] = {20, (ULONG)result_status, data_bytes, 0, 0};
    memcpy(sys_buf, hdr, sizeof(hdr));
    if (NT_SUCCESS(result_status) && data_bytes)
        memcpy((PUCHAR)sys_buf + 16, r->Out, data_bytes);
    *information = (NT_SUCCESS(result_status) ? data_bytes : 0) + 20;
    ExFreePool(r);
    return STATUS_SUCCESS;
}

static NTSTATUS cm_get_object_property(PIRP irp, PIO_STACK_LOCATION stack, ULONG_PTR *information)
{
    ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID sys_buf = irp->AssociatedIrp.SystemBuffer;
    if (!sys_buf || in_len != sizeof(CM_OBJECT_PROP_IN) || out_len < 20 || out_len > 0x100000)
        return STATUS_INVALID_PARAMETER;
    CM_OBJECT_PROP_IN in;
    memcpy(&in, sys_buf, sizeof(in));
    if (in.Size != sizeof(CM_OBJECT_PROP_IN) || in.OutHeaderSize != 20)
        return STATUS_INVALID_PARAMETER;
    WCHAR obj_id[INSTANCE_CHARS] = {};
    if (in.ObjectIdPtr && in.ObjectIdBytes >= sizeof(WCHAR)) {
        ULONG copy_bytes = in.ObjectIdBytes;
        if (copy_bytes > (INSTANCE_CHARS - 1) * sizeof(WCHAR))
            copy_bytes = (INSTANCE_CHARS - 1) * sizeof(WCHAR);
        NTSTATUS status = KiCopyFromUser(obj_id, (PVOID)(ULONG_PTR)in.ObjectIdPtr, copy_bytes);
        if (!NT_SUCCESS(status))
            return status;
        obj_id[INSTANCE_CHARS - 1] = 0;
    }
    static const GUID devkey_device = {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}};
    static const GUID devkey_inst = {0x78c34fc8, 0x104a, 0x4aca, {0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57}};
    static const GUID devkey_driver = {0xa8b865dd, 0x2e3d, 0x4094, {0xad, 0x97, 0xe5, 0x93, 0xa7, 0x0c, 0x75, 0xd6}};
    NTSTATUS result_status = STATUS_OBJECT_NAME_NOT_FOUND;
    ULONG data_bytes = 0, prop_type = 0;
    UCHAR local[1024];
    if (!memcmp(&in.PropFmtId, &devkey_inst, sizeof(GUID)) && in.PropPid == 256 && obj_id[0]) {
        data_bytes = (ULONG)(wcslen(obj_id) + 1) * sizeof(WCHAR);
        if (data_bytes <= sizeof(local)) {
            memcpy(local, obj_id, data_bytes);
            prop_type = 18; /* DEVPROP_TYPE_STRING */
            result_status = STATUS_SUCCESS;
        }
    } else if (!memcmp(&in.PropFmtId, &devkey_device, sizeof(GUID)) && obj_id[0]) {
        PCWSTR val_name = nullptr;
        switch (in.PropPid) {
        case 2: val_name = L"DeviceDesc"; prop_type = 18; break;
        case 3: val_name = L"HardwareID"; prop_type = 0x2012; break;
        case 4: val_name = L"CompatibleIDs"; prop_type = 0x2012; break;
        case 6: val_name = L"Service"; prop_type = 18; break;
        case 9: val_name = L"Class"; prop_type = 18; break;
        case 11: val_name = L"Driver"; prop_type = 18; break;
        case 13: val_name = L"Mfg"; prop_type = 18; break;
        case 14: val_name = L"FriendlyName"; prop_type = 18; break;
        case 15: val_name = L"LocationInformation"; prop_type = 18; break;
        default: break;
        }
        if (val_name) {
            WCHAR path[INSTANCE_CHARS + 64] = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\";
            wcscat(path, obj_id);
            ExAcquireFastMutex(&CmpLock);
            CM_NODE *node = CmpOpenPath(path, FALSE);
            if (node) {
                CM_VALUE *v = CmpFindValue(node, val_name, (ULONG)wcslen(val_name));
                if (v && v->Data && v->DataLength && v->DataLength <= sizeof(local)) {
                    memcpy(local, v->Data, v->DataLength);
                    data_bytes = v->DataLength;
                    result_status = STATUS_SUCCESS;
                }
            }
            CmpUnlock();
        }
    } else if (!memcmp(&in.PropFmtId, &devkey_driver, sizeof(GUID)) && obj_id[0]) {
        PCWSTR cls_val = nullptr, enum_fallback = nullptr;
        switch (in.PropPid) {
        case 3: cls_val = L"DriverVersion"; prop_type = 18; break;
        case 4: cls_val = L"DriverDesc"; enum_fallback = L"DeviceDesc"; prop_type = 18; break;
        case 9: cls_val = L"ProviderName"; enum_fallback = L"Mfg"; prop_type = 18; break;
        default: break;
        }
        if (cls_val) {
            WCHAR path[INSTANCE_CHARS + 64] = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\";
            wcscat(path, obj_id);
            ExAcquireFastMutex(&CmpLock);
            CM_NODE *node = CmpOpenPath(path, FALSE);
            if (node) {
                CM_VALUE *drv = CmpFindValue(node, L"Driver", 6);
                if (drv && drv->Data && drv->DataLength >= sizeof(WCHAR) && drv->DataLength < 128 * sizeof(WCHAR)) {
                    WCHAR cpath[256] = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\";
                    ULONG chars = drv->DataLength / sizeof(WCHAR);
                    const WCHAR *src = (const WCHAR *)drv->Data;
                    while (chars && src[chars - 1] == 0)
                        chars--;
                    ULONG base = (ULONG)wcslen(cpath);
                    if (base + chars < RTL_NUMBER_OF(cpath)) {
                        memcpy(cpath + base, src, chars * sizeof(WCHAR));
                        cpath[base + chars] = 0;
                        CM_NODE *cnode = CmpOpenPath(cpath, FALSE);
                        if (cnode) {
                            CM_VALUE *v = CmpFindValue(cnode, cls_val, (ULONG)wcslen(cls_val));
                            if (v && v->Data && v->DataLength && v->DataLength <= sizeof(local)) {
                                memcpy(local, v->Data, v->DataLength);
                                data_bytes = v->DataLength;
                                result_status = STATUS_SUCCESS;
                            }
                        }
                    }
                }
                if (!NT_SUCCESS(result_status) && enum_fallback) {
                    CM_VALUE *v = CmpFindValue(node, enum_fallback, (ULONG)wcslen(enum_fallback));
                    if (v && v->Data && v->DataLength > sizeof(WCHAR) && v->DataLength <= sizeof(local)) {
                        memcpy(local, v->Data, v->DataLength);
                        data_bytes = v->DataLength;
                        result_status = STATUS_SUCCESS;
                    }
                }
            }
            CmpUnlock();
            if (!NT_SUCCESS(result_status) && in.PropPid == 9) {
                static const WCHAR def_provider[] = L"Microsoft";
                memcpy(local, def_provider, sizeof(def_provider));
                data_bytes = sizeof(def_provider);
                result_status = STATUS_SUCCESS;
            }
        }
    }
    if (NT_SUCCESS(result_status) && out_len - 20 < data_bytes)
        result_status = STATUS_BUFFER_TOO_SMALL;
    ULONG hdr[5] = {20, (ULONG)result_status, data_bytes, prop_type, 0};
    memcpy(sys_buf, hdr, sizeof(hdr));
    if (NT_SUCCESS(result_status) && data_bytes)
        memcpy((PUCHAR)sys_buf + 16, local, data_bytes);
    *information = (NT_SUCCESS(result_status) ? data_bytes : 0) + 20;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI deviceapi_request(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS status = STATUS_SUCCESS;
    ULONG_PTR information = 0;
    if (device != g_api_device)
        return IopInvalidDeviceRequest(device, irp);
    if (stack->MajorFunction == IRP_MJ_CREATE) {
        UNICODE_STRING api = RTL_CONSTANT_STRING(L"\\CMApi");
        if (!RtlEqualUnicodeString(&stack->FileObject->FileName, &api, TRUE))
            status = STATUS_OBJECT_NAME_NOT_FOUND;
    } else if (stack->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
        ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
        ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
        ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
        MIME_PNP_REQUEST *r = irp->AssociatedIrp.SystemBuffer;
        if (code == IOCTL_CM_GET_DEVICE_ID_LIST) {
            status = cm_get_device_id_list(irp, stack, &information);
        } else if (code == IOCTL_CM_GET_DEVICE_INTERFACE_LIST) {
            status = cm_get_device_interface_list(irp, stack, &information);
        } else if (code == IOCTL_CM_GET_OBJECT_PROPERTY) {
            status = cm_get_object_property(irp, stack, &information);
        } else if ((code & 0xFFFFE003) != MIME_PNP_CONTROL(0) || in_len < sizeof(MIME_PNP_REQUEST) || in_len != out_len ||
            in_len > 0x40000) {
            status = STATUS_INVALID_PARAMETER;
        } else {
            ULONG back;
            status = run_request(MIME_PNP_CONTROL_CLASS(code), r, in_len, &back);
            if (status == STATUS_BUFFER_TOO_SMALL) {
                r->Flags = MIME_PNP_TOO_SMALL;
                status = STATUS_SUCCESS;
            }
            if (NT_SUCCESS(status))
                information = back;
        }
    }
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI deviceapi_entry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    driver->MajorFunction[IRP_MJ_CREATE] = deviceapi_request;
    driver->MajorFunction[IRP_MJ_CLEANUP] = deviceapi_request;
    driver->MajorFunction[IRP_MJ_CLOSE] = deviceapi_request;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = deviceapi_request;
    driver->MajorFunction[IRP_MJ_PNP] = pnp_pdo_dispatch;
    driver->MajorFunction[IRP_MJ_POWER] = pnp_pdo_dispatch;
    driver->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = pnp_pdo_dispatch;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\DeviceApi");
    return IoCreateDevice(driver, 0, &name, FILE_DEVICE_UNKNOWN, 0, FALSE,
                          &g_api_device);
}

void IopInitializeDeviceApi(void)
{
    if (!NT_SUCCESS(IoCreateDriver(L"\\Driver\\PnpManager", deviceapi_entry,
                                   &g_pnp_driver)))
        KiLogPrintf("the device api failed to start");
}
