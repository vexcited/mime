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
#define LINK_CHARS 260
#define REFERENCE_CHARS 32
#define CLASS_CHARS 40

typedef struct DEVNODE {
    LIST_ENTRY Links;
    struct DEVNODE *Parent;
    WCHAR Instance[INSTANCE_CHARS];
    WCHAR Class[CLASS_CHARS]; /* the setup class, a guid in braces. */
    WCHAR DevicePath[128];
    PDEVICE_OBJECT Pdo;
    LIST_ENTRY Interfaces;
} DEVNODE;

typedef struct DEVINTERFACE {
    LIST_ENTRY Links;
    GUID Class;
    WCHAR Link[LINK_CHARS]; /* the name in \GLOBAL??. */
    WCHAR Reference[REFERENCE_CHARS]; /* the reference string, which ends the interface path. */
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

static void lock(void)
{
    if (!g_ready) {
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

/* adds a device under its parent, with the properties windows' installers would leave in its Enum key. */
NTSTATUS NTAPI MimePnpAddDevice(PCWSTR instance, PCWSTR parent, const MIME_DEVICE_PROPERTIES *props)
{
    if (wcslen(instance) >= INSTANCE_CHARS)
        return STATUS_NAME_TOO_LONG;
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
    DEVNODE *d = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d), KI_TAG('P', 'n', 'p', 'D'));
    if (!d)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(d, 0, sizeof(*d));
    memcpy(d->Instance, instance, (wcslen(instance) + 1) * sizeof(WCHAR));
    if (props->ClassGuid && wcslen(props->ClassGuid) < CLASS_CHARS)
        wcscpy(d->Class, props->ClassGuid);
    InitializeListHead(&d->Interfaces);
    lock();
    d->Parent = parent ? find(parent) : nullptr;
    InsertTailList(&g_devnodes, &d->Links);
    changed();
    unlock();
    return STATUS_SUCCESS;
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
    WCHAR path[LINK_CHARS + REFERENCE_CHARS + 2];
    interface_path(i, path, RTL_NUMBER_OF(path));
    IopPnpInterfaceChanged(&i->Class, path, arrival);
}

static void remove_interface(DEVINTERFACE *i)
{
    notify(i, FALSE);
    WCHAR path[LINK_CHARS + 16] = L"\\GLOBAL??\\";
    wcscat(path, i->Link);
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, path);
    IoDeleteSymbolicLink(&name);
    RemoveEntryList(&i->Links);
    ExFreePool(i);
}

/* removes a device and its children; like windows, their Enum keys stay. */
void NTAPI MimePnpRemoveDevice(PCWSTR instance)
{
    lock();
    DEVNODE *d = find(instance);
    if (d) {
        for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes;) {
            DEVNODE *c = CONTAINING_RECORD(e, DEVNODE, Links);
            e = e->Flink;
            if (c->Parent == d)
                c->Parent = nullptr;
        }
        if (d->Pdo && d->Pdo->DeviceObjectExtension &&
            ((PDEVOBJ_EXTENSION)d->Pdo->DeviceObjectExtension)->DeviceNode == d)
            ((PDEVOBJ_EXTENSION)d->Pdo->DeviceObjectExtension)->DeviceNode = nullptr;
        while (!IsListEmpty(&d->Interfaces))
            remove_interface(CONTAINING_RECORD(d->Interfaces.Flink, DEVINTERFACE, Links));
        RemoveEntryList(&d->Links);
        ExFreePool(d);
        changed();
    }
    unlock();
}

/*
 * windows names an interface by its instance id with # for \, then the class in braces, lowercase as device paths
 * show it. a reference string follows the path after a backslash: it is not part of the link, it is the name the
 * device is opened with.
 */
NTSTATUS NTAPI MimePnpAddInterfaceRef(PCWSTR instance, const GUID *klass, PCWSTR device, PCWSTR reference)
{
    if (reference && wcslen(reference) >= REFERENCE_CHARS)
        return STATUS_NAME_TOO_LONG;
    lock();
    DEVNODE *d = find(instance);
    if (!d) {
        unlock();
        return STATUS_NO_SUCH_DEVICE;
    }
    DEVINTERFACE *i = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*i), KI_TAG('P', 'n', 'p', 'I'));
    if (!i) {
        unlock();
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    memset(i, 0, sizeof(*i));
    i->Class = *klass;
    if (reference)
        wcscpy(i->Reference, reference);
    SIZE_T n = 0;
    for (PCWSTR p = instance; *p && n < LINK_CHARS - 40; p++)
        i->Link[n++] = *p == L'\\' ? L'#' : (WCHAR)towlower(*p);
    _snwprintf(i->Link + n, LINK_CHARS - n, L"#{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                        klass->Data1, klass->Data2, klass->Data3, klass->Data4[0], klass->Data4[1], klass->Data4[2],
                        klass->Data4[3], klass->Data4[4], klass->Data4[5], klass->Data4[6], klass->Data4[7]);
    WCHAR path[LINK_CHARS + 16] = L"\\GLOBAL??\\";
    wcscat(path, i->Link);
    UNICODE_STRING link, target;
    RtlInitUnicodeString(&link, path);
    RtlInitUnicodeString(&target, device);
    NTSTATUS status = IoCreateSymbolicLink(&link, &target);
    BOOLEAN bind_now = FALSE;
    if (NT_SUCCESS(status)) {
        if (device && _wcsicmp(device, L"\\Device\\Null") != 0 &&
            !d->DevicePath[0] && wcslen(device) < RTL_NUMBER_OF(d->DevicePath)) {
            wcscpy(d->DevicePath, device);
            bind_now = TRUE;
        }
        InsertTailList(&d->Interfaces, &i->Links);
        notify(i, TRUE);
        changed();
    }
    else {
        ExFreePool(i);
    }
    unlock();
    if (bind_now) {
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
        }
    }
    return status;
}

NTSTATUS NTAPI MimePnpAddInterface(PCWSTR instance, const GUID *klass, PCWSTR device)
{
    return MimePnpAddInterfaceRef(instance, klass, device, nullptr);
}

static BOOLEAN path_matches(const DEVINTERFACE *i, PCWSTR path);

ULONG IopPnpInterfaceList(const GUID *klass, PWSTR out, ULONG capacity)
{
    return IopPnpInterfaceListForPdo(klass, nullptr, out, capacity);
}

ULONG IopPnpInterfaceListForPdo(const GUID *klass, PDEVICE_OBJECT pdo,
                                PWSTR out, ULONG capacity)
{
    DEVNODE *filter = pdo && pdo->DeviceObjectExtension
                          ? ((PDEVOBJ_EXTENSION)pdo->DeviceObjectExtension)->DeviceNode
                          : nullptr;
    ULONG at = 0;
    WCHAR path[LINK_CHARS + REFERENCE_CHARS + 2];
    lock();
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        if (filter && d != filter)
            continue;
        for (LIST_ENTRY *f = d->Interfaces.Flink; f != &d->Interfaces; f = f->Flink) {
            DEVINTERFACE *i = CONTAINING_RECORD(f, DEVINTERFACE, Links);
            if (memcmp(&i->Class, klass, sizeof(GUID)))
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
    lock();
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        if (d->DevicePath[0] && same(d->DevicePath, buf)) {
            if (!((PDEVOBJ_EXTENSION)device->DeviceObjectExtension)->DeviceNode) {
                ((PDEVOBJ_EXTENSION)device->DeviceObjectExtension)->DeviceNode = d;
                d->Pdo = device;
            }
            break;
        }
    }
    unlock();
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
    case 0: /* DevicePropertyDeviceDescription */
        return query_enum_value(instance, L"DeviceDesc", &reg_type, buffer,
                                length, result);
    case 1: /* DevicePropertyHardwareID */
        return query_enum_value(instance, L"HardwareID", &reg_type, buffer,
                                length, result);
    case 2: /* DevicePropertyCompatibleIDs */
        return query_enum_value(instance, L"CompatibleIDs", &reg_type, buffer,
                                length, result);
    case 4: /* DevicePropertyService */
        return query_enum_value(instance, L"Service", &reg_type, buffer, length,
                                result);
    case 7: /* DevicePropertyClassName */
        return query_enum_value(instance, L"Class", &reg_type, buffer, length,
                                result);
    case 8: /* DevicePropertyClassGuid */
        return query_enum_value(instance, L"ClassGUID", &reg_type, buffer,
                                length, result);
    case 9: /* DevicePropertyDriverKeyName */
        return query_enum_value(instance, L"Driver", &reg_type, buffer, length,
                                result);
    case 10: /* DevicePropertyManufacturer */
        return query_enum_value(instance, L"Mfg", &reg_type, buffer, length,
                                result);
    case 11: /* DevicePropertyFriendlyName */
        return query_enum_value(instance, L"FriendlyName", &reg_type, buffer,
                                length, result);
    case 12: /* DevicePropertyLocationInformation */
        return query_enum_value(instance, L"LocationInformation", &reg_type,
                                buffer, length, result);
    case 13: { /* DevicePropertyPhysicalDeviceObjectName */
        if (!devpath[0])
            return STATUS_OBJECT_NAME_NOT_FOUND;
        ULONG need = (ULONG)((wcslen(devpath) + 1) * sizeof(WCHAR));
        return copy_prop_bytes(devpath, need, length, buffer, result);
    }
    case 14: { /* DevicePropertyBusTypeGuid */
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
    case 15: { /* DevicePropertyLegacyBusType */
      ULONG bus = !_wcsnicmp(instance, L"PCI\\", 4) ? 5u : 15u;
      return copy_prop_bytes(&bus, sizeof(bus), length, buffer, result);
    }
    case 16: { /* DevicePropertyBusNumber */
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
    case 17: { /* DevicePropertyEnumeratorName */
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
    case 18: /* DevicePropertyAddress */
        return query_enum_value(instance, L"Address", &reg_type, buffer, length,
                                result);
    case 19: /* DevicePropertyUINumber */
        return query_enum_value(instance, L"UINumber", &reg_type, buffer,
                                length, result);
    case 22: { /* DevicePropertyDeviceCharacteristics */
        ULONG ch = pdo->Characteristics;
        return copy_prop_bytes(&ch, sizeof(ch), length, buffer, result);
    }
    case 23: { /* DevicePropertyDeviceType */
        ULONG dt = pdo->DeviceType;
        return copy_prop_bytes(&dt, sizeof(dt), length, buffer, result);
    }
    default:
        return STATUS_OBJECT_NAME_NOT_FOUND;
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
    ULONG prop = 0xFFFFu;
    ULONG out_type = 18; /* DEVPROP_TYPE_STRING */
    switch (pk->Pid) {
    case 2:
        prop = 0;
        break;
    case 3:
        prop = 1;
        out_type = 0x2012;
        break;
    case 4:
        prop = 2;
        out_type = 0x2012;
        break;
    case 6:
        prop = 4;
        break;
    case 9:
        prop = 7;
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
        prop = 9;
        break;
    case 13:
        prop = 10;
        break;
    case 14:
        prop = 11;
        break;
    case 15:
        prop = 12;
        break;
    case 16:
        prop = 13;
        break;
    case 24:
        prop = 17;
        break;
    case 30:
        prop = 18;
        out_type = 7; /* DEVPROP_TYPE_UINT32 */
        break;
    default:
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    NTSTATUS status = IopPnpGetDeviceProperty(pdo, prop, size, data, required);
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

/* a \\??\\ or \\\\?\\ path of one of the interfaces. */
BOOLEAN IopPnpInterfaceExists(PCUNICODE_STRING link)
{
    WCHAR path[LINK_CHARS + REFERENCE_CHARS + 8];
    ULONG n = link->Length / sizeof(WCHAR);
    if (n < 4 || n >= RTL_NUMBER_OF(path))
        return FALSE;
    memcpy(path, link->Buffer + 4, (n - 4) * sizeof(WCHAR));
    path[n - 4] = 0;
    BOOLEAN found = FALSE;
    lock();
    for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes && !found; e = e->Flink) {
        DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
        for (LIST_ENTRY *f = d->Interfaces.Flink; f != &d->Interfaces && !found; f = f->Flink)
            found = path_matches(CONTAINING_RECORD(f, DEVINTERFACE, Links), path);
    }
    unlock();
    return found;
}

/*
 * the interface of another class the same device registered with the same reference string, named in the form the
 * given name has.
 */
NTSTATUS NTAPI IoGetDeviceInterfaceAlias(PUNICODE_STRING link, const GUID *klass, PUNICODE_STRING alias)
{
    if (!link || !link->Buffer || !link->Length || link->Length > link->MaximumLength)
        return STATUS_INVALID_PARAMETER;
    WCHAR path[LINK_CHARS + REFERENCE_CHARS + 8];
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
            WCHAR out[LINK_CHARS + REFERENCE_CHARS + 8];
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
                if (r->Flags || !memcmp(&i->Class, &r->Class, sizeof(GUID)))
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
        for (LIST_ENTRY *e = g_devnodes.Flink; e != &g_devnodes; e = e->Flink) {
            DEVNODE *d = CONTAINING_RECORD(e, DEVNODE, Links);
            for (LIST_ENTRY *f = d->Interfaces.Flink; f != &d->Interfaces; f = f->Flink) {
                DEVINTERFACE *i = CONTAINING_RECORD(f, DEVINTERFACE, Links);
                if (path_matches(i, path)) {
                    r->Class = i->Class;
                    append(r, capacity, &at, nullptr, d->Instance);
                    goto done;
                }
            }
        }
        return STATUS_NO_SUCH_DEVICE;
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
done:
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
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\DeviceApi");
    PDEVICE_OBJECT device;
    return IoCreateDevice(driver, 0, &name, FILE_DEVICE_UNKNOWN, 0, FALSE, &device);
}

void IopInitializeDeviceApi(void)
{
    if (!NT_SUCCESS(IoCreateDriver(L"\\Driver\\PnpManager", deviceapi_entry, nullptr)))
        KiLogPrintf("the device api failed to start");
}
