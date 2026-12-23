#include "../ntos.h"
#include "../ex/firmware.h"

/*
 * the wmi of kernel mode: drivers register their devices as data providers, the i/o manager asks each for the guids
 * it serves with IRP_MN_REGINFO_EX, and kernel consumers open a guid as a data block to query and set its instances
 * or to be called with its events. requests go to a provider as IRP_MJ_SYSTEM_CONTROL irps, as windows sends them.
 * programs reach wmi through the wmi service of windows, which mime does not run, so only the kernel consumes here.
 */
#define WMIREG_ACTION_REGISTER 1
#define WMIREG_ACTION_DEREGISTER 2
#define WMIREG_ACTION_REREGISTER 3
#define WMIREG_ACTION_UPDATE_GUIDS 4
#define WMIREG_ACTION_BLOCK_IRPS 5
#define WMIREG_FLAG_CALLBACK 0x80000000
#define WMIREG_FLAG_TRACE_PROVIDER 0x00010000
#define WMIREG_FLAG_EXPENSIVE 0x00000001
#define WMIREG_FLAG_EVENT_ONLY_GUID 0x00000040
#define WMIREG_FLAG_REMOVE_GUID 0x00010000

#define IRP_MN_QUERY_ALL_DATA 0x00
#define IRP_MN_QUERY_SINGLE_INSTANCE 0x01
#define IRP_MN_CHANGE_SINGLE_INSTANCE 0x02
#define IRP_MN_CHANGE_SINGLE_ITEM 0x03
#define IRP_MN_ENABLE_EVENTS 0x04
#define IRP_MN_DISABLE_EVENTS 0x05
#define IRP_MN_ENABLE_COLLECTION 0x06
#define IRP_MN_DISABLE_COLLECTION 0x07
#define IRP_MN_REGINFO 0x08
#define IRP_MN_EXECUTE_METHOD 0x09
#define IRP_MN_REGINFO_EX 0x0b
#define WMIREGISTER 0
#define WMIUPDATE 1

#define WNODE_FLAG_ALL_DATA 0x00000001
#define WNODE_FLAG_SINGLE_INSTANCE 0x00000002
#define WNODE_FLAG_SINGLE_ITEM 0x00000004
#define WNODE_FLAG_FIXED_INSTANCE_SIZE 0x00000010
#define WNODE_FLAG_TOO_SMALL 0x00000020
#define WNODE_FLAG_INTERNAL 0x00000100
#define WNODE_FLAG_METHOD_ITEM 0x00008000
#define WNODE_FLAG_TRACED_GUID 0x00020000
#define WNODE_FLAG_LOG_WNODE 0x00040000

#define WMIGUID_NOTIFICATION 0x0004
#define STATUS_WMI_GUID_NOT_FOUND_ ((NTSTATUS)0xC0000295L)
#define STATUS_WMI_INSTANCE_NOT_FOUND_ ((NTSTATUS)0xC0000296L)
#define WMI_TAG KI_TAG('W', 'm', 'i', 'p')

typedef struct _WNODE_HEADER {
    ULONG BufferSize;
    ULONG ProviderId;
    union {
        ULONG64 HistoricalContext;
        struct {
            ULONG Version;
            ULONG Linkage;
        };
    };
    union {
        HANDLE KernelHandle;
        LARGE_INTEGER TimeStamp;
    };
    GUID Guid;
    ULONG ClientContext;
    ULONG Flags;
} WNODE_HEADER, *PWNODE_HEADER;
MIME_STATIC_ASSERT(sizeof(WNODE_HEADER) == 0x30, "WNODE_HEADER");

typedef struct _WNODE_TOO_SMALL {
    WNODE_HEADER WnodeHeader;
    ULONG SizeNeeded;
} WNODE_TOO_SMALL;

typedef struct _WMIREGGUIDW {
    GUID Guid;
    ULONG Flags;
    ULONG InstanceCount;
    ULONG_PTR InstanceInfo;
} WMIREGGUIDW;

typedef struct _WMIREGINFOW {
    ULONG BufferSize;
    ULONG NextWmiRegInfo;
    ULONG RegistryPath;
    ULONG MofResourceName;
    ULONG GuidCount;
    WMIREGGUIDW WmiRegGuid[];
} WMIREGINFOW;
MIME_FIELD_AT(WMIREGINFOW, WmiRegGuid, 0x18);

typedef NTSTATUS(NTAPI *WMIENTRY)(UCHAR action, PVOID data_path, ULONG size, PVOID buffer, PVOID context,
                                   PULONG returned);
typedef void(NTAPI *WMI_NOTIFICATION_CALLBACK)(PVOID wnode, PVOID context);

PDEVICE_OBJECT NTAPI IoGetAttachedDeviceReference(PDEVICE_OBJECT device);

typedef struct WMI_GUID {
    GUID Guid;
    ULONG Flags;
} WMI_GUID;

typedef struct WMI_PROVIDER {
    LIST_ENTRY Links;
    PVOID Device;
    ULONG ProviderId;
    BOOLEAN Callback;
    BOOLEAN Blocked;
    LONG Refs;
    ULONG GuidCount;
    WMI_GUID *Guids;
} WMI_PROVIDER;

/* a data block a kernel consumer opened, an object of the WmiGuid type that ObDereferenceObject closes. */
typedef struct WMI_BLOCK {
    LIST_ENTRY Links;
    GUID Guid;
    ULONG Access;
    WMI_NOTIFICATION_CALLBACK Callback;
    PVOID Context;
} WMI_BLOCK;

typedef struct _WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    void(NTAPI *WorkerRoutine)(PVOID Parameter);
    PVOID Parameter;
} WORK_QUEUE_ITEM, *PWORK_QUEUE_ITEM;
void NTAPI ExQueueWorkItem(PWORK_QUEUE_ITEM item, ULONG type);

static KSPIN_LOCK g_lock;
static LIST_ENTRY g_providers = {&g_providers, &g_providers};
static LIST_ENTRY g_blocks = {&g_blocks, &g_blocks};
static ULONG g_next_provider_id = 1;
static POBJECT_TYPE g_guid_type;
static volatile LONG g_type_state;

/* ------------------------------------------------------------------ providers */

static void provider_release(WMI_PROVIDER *p)
{
    if (__atomic_sub_fetch(&p->Refs, 1, __ATOMIC_ACQ_REL))
        return;
    if (!p->Callback)
        ObDereferenceObject(p->Device);
    if (p->Guids)
        ExFreePool(p->Guids);
    ExFreePool(p);
}

/* lock held. */
static WMI_PROVIDER *find_device(PVOID device)
{
    for (LIST_ENTRY *e = g_providers.Flink; e != &g_providers; e = e->Flink) {
        WMI_PROVIDER *p = CONTAINING_RECORD(e, WMI_PROVIDER, Links);
        if (p->Device == device)
            return p;
    }
    return nullptr;
}

static WMI_PROVIDER *reference_device(PVOID device)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    WMI_PROVIDER *p = find_device(device);
    if (p)
        __atomic_add_fetch(&p->Refs, 1, __ATOMIC_ACQ_REL);
    KeReleaseSpinLock(&g_lock, irql);
    return p;
}

static BOOLEAN provider_has(const WMI_PROVIDER *p, const GUID *guid, ULONG *flags)
{
    for (ULONG i = 0; i < p->GuidCount; i++)
        if (!memcmp(&p->Guids[i].Guid, guid, sizeof(GUID))) {
            if (flags)
                *flags = p->Guids[i].Flags;
            return TRUE;
        }
    return FALSE;
}

/* the providers that serve a guid, each referenced, in the order they registered. */
static ULONG providers_of(const GUID *guid, WMI_PROVIDER **out, ULONG capacity)
{
    ULONG n = 0;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    for (LIST_ENTRY *e = g_providers.Flink; e != &g_providers && n < capacity; e = e->Flink) {
        WMI_PROVIDER *p = CONTAINING_RECORD(e, WMI_PROVIDER, Links);
        if (!p->Blocked && provider_has(p, guid, nullptr)) {
            __atomic_add_fetch(&p->Refs, 1, __ATOMIC_ACQ_REL);
            out[n++] = p;
        }
    }
    KeReleaseSpinLock(&g_lock, irql);
    return n;
}

/*
 * WmipSendWmiIrp: an IRP_MJ_SYSTEM_CONTROL of the given minor to the top of the provider's stack, waited for. a
 * provider registered as a callback is called instead.
 */
static NTSTATUS send_request(WMI_PROVIDER *p, UCHAR minor, PVOID data_path, ULONG size, PVOID buffer, PULONG_PTR back)
{
    *back = 0;
    if (p->Callback) {
        ULONG returned = 0;
        NTSTATUS status = ((WMIENTRY)p->Device)(minor, data_path, size, buffer, nullptr, &returned);
        *back = returned;
        return status;
    }
    PDEVICE_OBJECT top = IoGetAttachedDeviceReference(p->Device);
    PIRP irp = IoAllocateIrp(top->StackSize, FALSE);
    if (!irp) {
        ObDereferenceObject(top);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KEVENT done;
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    IO_STATUS_BLOCK iosb = {};
    irp->UserEvent = &done;
    irp->UserIosb = &iosb;
    irp->RequestorMode = KernelMode;
    irp->Tail.Overlay.Thread = PsGetCurrentThread();
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    memset(stack, 0, sizeof(*stack));
    stack->MajorFunction = IRP_MJ_SYSTEM_CONTROL;
    stack->MinorFunction = minor;
    stack->Parameters.Others.Argument1 = p->Device;
    stack->Parameters.Others.Argument2 = data_path;
    stack->Parameters.Others.Argument3 = (PVOID)(ULONG_PTR)size;
    stack->Parameters.Others.Argument4 = buffer;
    NTSTATUS status = IofCallDriver(top, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
        status = iosb.Status;
        *back = iosb.Information;
    } else {
        *back = irp->IoStatus.Information;
    }
    IoFreeIrp(irp);
    ObDereferenceObject(top);
    return status;
}

/* WmipGetRegistrationInfo: the guids the provider serves, asked again with a buffer as big as it says it needs. */
static NTSTATUS query_registration(WMI_PROVIDER *p, ULONG what)
{
    ULONG size = 0x1000;
    for (int attempt = 0; attempt < 3; attempt++) {
        UCHAR *buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, WMI_TAG);
        if (!buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        ULONG_PTR back;
        NTSTATUS status = send_request(p, IRP_MN_REGINFO_EX, (PVOID)(ULONG_PTR)what, size, buffer, &back);
        if (status == STATUS_NOT_SUPPORTED || status == STATUS_INVALID_DEVICE_REQUEST)
            status = send_request(p, IRP_MN_REGINFO, (PVOID)(ULONG_PTR)what, size, buffer, &back);
        if (status == STATUS_BUFFER_TOO_SMALL && back == sizeof(ULONG) && *(PULONG)buffer > size) {
            size = *(PULONG)buffer;
            ExFreePool(buffer);
            continue;
        }
        if (!NT_SUCCESS(status) || back < sizeof(WMIREGINFOW)) {
            ExFreePool(buffer);
            return NT_SUCCESS(status) ? STATUS_INVALID_PARAMETER : status;
        }
        /* every reginfo of the chain names its guids; the ones being removed drop out. */
        ULONG count = 0, total = 0;
        for (ULONG at = 0; at + sizeof(WMIREGINFOW) <= back;) {
            WMIREGINFOW *info = (WMIREGINFOW *)(buffer + at);
            ULONG guids = info->GuidCount;
            if (guids > (back - at - sizeof(WMIREGINFOW)) / sizeof(WMIREGGUIDW))
                guids = (back - at - sizeof(WMIREGINFOW)) / sizeof(WMIREGGUIDW);
            total += guids;
            if (!info->NextWmiRegInfo)
                break;
            at += info->NextWmiRegInfo;
        }
        WMI_GUID *list = total ? ExAllocatePool2(POOL_FLAG_NON_PAGED, total * sizeof(WMI_GUID), WMI_TAG) : nullptr;
        if (total && !list) {
            ExFreePool(buffer);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        for (ULONG at = 0; at + sizeof(WMIREGINFOW) <= back;) {
            WMIREGINFOW *info = (WMIREGINFOW *)(buffer + at);
            ULONG guids = info->GuidCount;
            if (guids > (back - at - sizeof(WMIREGINFOW)) / sizeof(WMIREGGUIDW))
                guids = (back - at - sizeof(WMIREGINFOW)) / sizeof(WMIREGGUIDW);
            for (ULONG i = 0; i < guids && count < total; i++)
                if (!(info->WmiRegGuid[i].Flags & WMIREG_FLAG_REMOVE_GUID))
                    list[count++] = (WMI_GUID){info->WmiRegGuid[i].Guid, info->WmiRegGuid[i].Flags};
            if (!info->NextWmiRegInfo)
                break;
            at += info->NextWmiRegInfo;
        }
        ExFreePool(buffer);
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
        WMI_GUID *old = p->Guids;
        p->Guids = list;
        p->GuidCount = count;
        KeReleaseSpinLock(&g_lock, irql);
        if (old)
            ExFreePool(old);
        return STATUS_SUCCESS;
    }
    return STATUS_BUFFER_TOO_SMALL;
}

/* the events and the collection of the guids consumers have open are turned on at a provider that comes later. */
static void enable_open_guids(WMI_PROVIDER *p);

typedef struct REG_WORK {
    WORK_QUEUE_ITEM Item;
    WMI_PROVIDER *Provider;
    ULONG What;
} REG_WORK;

static void NTAPI registration_worker(PVOID parameter)
{
    REG_WORK *w = parameter;
    if (NT_SUCCESS(query_registration(w->Provider, w->What)))
        enable_open_guids(w->Provider);
    provider_release(w->Provider);
    ExFreePool(w);
}

/* WmipQueueRegWork: a device is asked for its registration from a worker, after the call that registered it. */
static NTSTATUS queue_registration(WMI_PROVIDER *p, ULONG what)
{
    REG_WORK *w = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*w), WMI_TAG);
    if (!w)
        return STATUS_INSUFFICIENT_RESOURCES;
    __atomic_add_fetch(&p->Refs, 1, __ATOMIC_ACQ_REL);
    w->Provider = p;
    w->What = what;
    w->Item.WorkerRoutine = registration_worker;
    w->Item.Parameter = w;
    ExQueueWorkItem(&w->Item, 1);
    return STATUS_SUCCESS;
}

static NTSTATUS register_device(PVOID device, BOOLEAN callback)
{
    WMI_PROVIDER *p = reference_device(device);
    if (p) {
        provider_release(p);
        return STATUS_OBJECT_NAME_EXISTS;
    }
    p = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), WMI_TAG);
    if (!p)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(p, 0, sizeof(*p));
    p->Device = device;
    p->Callback = callback;
    p->Refs = 1;
    if (!callback)
        ObReferenceObject(device);
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    if (find_device(device)) {
        KeReleaseSpinLock(&g_lock, irql);
        provider_release(p);
        return STATUS_OBJECT_NAME_EXISTS;
    }
    p->ProviderId = g_next_provider_id++;
    InsertTailList(&g_providers, &p->Links);
    KeReleaseSpinLock(&g_lock, irql);
    /* a callback answers at once; a device is asked from a worker, so its driver may register from DriverEntry. */
    if (callback)
        return query_registration(p, WMIREGISTER);
    NTSTATUS status = queue_registration(p, WMIREGISTER);
    if (!NT_SUCCESS(status)) {
        irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
        RemoveEntryList(&p->Links);
        KeReleaseSpinLock(&g_lock, irql);
        provider_release(p);
    }
    return status;
}

static NTSTATUS deregister_device(PVOID device)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    WMI_PROVIDER *p = find_device(device);
    if (p)
        RemoveEntryList(&p->Links);
    KeReleaseSpinLock(&g_lock, irql);
    if (!p)
        return STATUS_INVALID_PARAMETER;
    provider_release(p);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoWMIRegistrationControl(PDEVICE_OBJECT device, ULONG action)
{
    BOOLEAN callback = (action & WMIREG_FLAG_CALLBACK) != 0;
    ULONG code = action & ~(WMIREG_FLAG_CALLBACK | WMIREG_FLAG_TRACE_PROVIDER | 0x00F00000);
    switch (code) {
    case WMIREG_ACTION_REGISTER:
        return register_device(device, callback);
    case WMIREG_ACTION_DEREGISTER:
        return deregister_device(device);
    case WMIREG_ACTION_REREGISTER: {
        NTSTATUS status = deregister_device(device);
        return NT_SUCCESS(status) ? register_device(device, callback) : status;
    }
    case WMIREG_ACTION_UPDATE_GUIDS: {
        WMI_PROVIDER *p = reference_device(device);
        if (!p)
            return STATUS_INVALID_PARAMETER;
        NTSTATUS status = p->Callback ? query_registration(p, WMIUPDATE) : queue_registration(p, WMIUPDATE);
        provider_release(p);
        return status;
    }
    case WMIREG_ACTION_BLOCK_IRPS: {
        WMI_PROVIDER *p = reference_device(device);
        if (!p)
            return STATUS_INVALID_PARAMETER;
        p->Blocked = TRUE;
        provider_release(p);
        return STATUS_SUCCESS;
    }
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

ULONG NTAPI IoWMIDeviceObjectToProviderId(PDEVICE_OBJECT device)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    WMI_PROVIDER *p = find_device(device);
    ULONG id = p ? p->ProviderId : 0;
    KeReleaseSpinLock(&g_lock, irql);
    return id;
}

/* ------------------------------------------------------------------ data blocks */

#define MAX_PROVIDERS 32

/* a header of a request on a guid: its size, the guid and its kind. */
static void wnode_header(PWNODE_HEADER w, ULONG size, const GUID *guid, ULONG flags)
{
    memset(w, 0, sizeof(*w));
    w->BufferSize = size;
    w->Guid = *guid;
    w->Flags = flags;
}

static void control_guid(WMI_PROVIDER *p, const GUID *guid, UCHAR minor)
{
    WNODE_HEADER w;
    wnode_header(&w, sizeof(w), guid, 0);
    w.ProviderId = p->ProviderId;
    GUID path = *guid;
    ULONG_PTR back;
    send_request(p, minor, &path, sizeof(w), &w, &back);
}

/* WmipEnableCollectOrEvent and its disable: the first consumer of a guid turns it on at its providers. */
static void control_guid_at_providers(const GUID *guid, ULONG access, BOOLEAN enable)
{
    WMI_PROVIDER *list[MAX_PROVIDERS];
    ULONG n = providers_of(guid, list, MAX_PROVIDERS);
    for (ULONG i = 0; i < n; i++) {
        ULONG flags = 0;
        provider_has(list[i], guid, &flags);
        if (access & WMIGUID_NOTIFICATION)
            control_guid(list[i], guid, enable ? IRP_MN_ENABLE_EVENTS : IRP_MN_DISABLE_EVENTS);
        else if ((flags & WMIREG_FLAG_EXPENSIVE) && !(flags & WMIREG_FLAG_EVENT_ONLY_GUID))
            control_guid(list[i], guid, enable ? IRP_MN_ENABLE_COLLECTION : IRP_MN_DISABLE_COLLECTION);
        provider_release(list[i]);
    }
}

/* lock held: another block of the guid open for the same kind of use. */
static BOOLEAN guid_in_use(const GUID *guid, ULONG access, const WMI_BLOCK *except)
{
    for (LIST_ENTRY *e = g_blocks.Flink; e != &g_blocks; e = e->Flink) {
        WMI_BLOCK *b = CONTAINING_RECORD(e, WMI_BLOCK, Links);
        if (b != except && !memcmp(&b->Guid, guid, sizeof(GUID)) &&
            ((b->Access ^ access) & WMIGUID_NOTIFICATION) == 0)
            return TRUE;
    }
    return FALSE;
}

static void enable_open_guids(WMI_PROVIDER *p)
{
    for (ULONG i = 0;; i++) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
        if (i >= p->GuidCount) {
            KeReleaseSpinLock(&g_lock, irql);
            return;
        }
        WMI_GUID g = p->Guids[i];
        BOOLEAN events = guid_in_use(&g.Guid, WMIGUID_NOTIFICATION, nullptr);
        BOOLEAN collect = (g.Flags & WMIREG_FLAG_EXPENSIVE) && guid_in_use(&g.Guid, 0, nullptr);
        KeReleaseSpinLock(&g_lock, irql);
        if (events)
            control_guid(p, &g.Guid, IRP_MN_ENABLE_EVENTS);
        if (collect)
            control_guid(p, &g.Guid, IRP_MN_ENABLE_COLLECTION);
    }
}

static void block_delete(PVOID object)
{
    WMI_BLOCK *b = object;
    if (!b->Links.Flink)
        return;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    RemoveEntryList(&b->Links);
    BOOLEAN last = !guid_in_use(&b->Guid, b->Access, b);
    KeReleaseSpinLock(&g_lock, irql);
    if (last)
        control_guid_at_providers(&b->Guid, b->Access, FALSE);
}

/* the type is made on first use, which windows does when wmi starts. */
static POBJECT_TYPE guid_type(void)
{
    LONG state = 0;
    if (__atomic_compare_exchange_n(&g_type_state, &state, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        OBJECT_TYPE_INITIALIZER init = {};
        init.ValidAccessMask = 0x1F1FFF;
        init.DeleteProcedure = block_delete;
        ObSetGenericMapping(&init, 0x1, 0x2, 0x10, 0x121FFF);
        g_guid_type = ObCreateObjectType(L"WmiGuid", &init);
        __atomic_store_n(&g_type_state, 2, __ATOMIC_RELEASE);
    }
    while (__atomic_load_n(&g_type_state, __ATOMIC_ACQUIRE) != 2)
        KiPause();
    return g_guid_type;
}

/*
 * WmipOpenBlock: a block for events may be opened before any provider serves its guid; one for queries needs a
 * provider that serves the guid with data.
 */
static const GUID g_smbios_raw_guid = {
  0x8f680850u, 0xa584u, 0x11d1u,
  {0xbf, 0x38, 0x00, 0xa0, 0xc9, 0x06, 0x29, 0x10},
};
static const GUID g_smbios_sysinfo_guid = {
  0x98a2b9d7u, 0x94ddu, 0x496au,
  {0x84, 0x7e, 0x67, 0xa5, 0x55, 0x7a, 0x59, 0xf2},
};
static const GUID g_wmi_monitor_id_guid = {
  0x671a8285u, 0x4edbu, 0x4caeu,
  {0x99, 0xfe, 0x69, 0xa1, 0x5c, 0x48, 0xc0, 0xbc},
};
static volatile LONG g_builtin_wmi_state;

typedef struct _WNODE_ALL_DATA_FIXED {
  WNODE_HEADER WnodeHeader;
  ULONG DataBlockOffset;
  ULONG InstanceCount;
  ULONG OffsetInstanceNameOffsets;
  ULONG FixedInstanceSize;
} WNODE_ALL_DATA_FIXED;
MIME_STATIC_ASSERT(sizeof(WNODE_ALL_DATA_FIXED) == 0x40, "WNODE_ALL_DATA");

typedef struct _OFFSETINSTANCEDATAANDLENGTH {
  ULONG OffsetInstanceData;
  ULONG LengthInstanceData;
} OFFSETINSTANCEDATAANDLENGTH;

typedef struct _WNODE_ALL_DATA_VAR {
  WNODE_HEADER WnodeHeader;
  ULONG DataBlockOffset;
  ULONG InstanceCount;
  ULONG OffsetInstanceNameOffsets;
  OFFSETINSTANCEDATAANDLENGTH OffsetInstanceDataAndLength[];
} WNODE_ALL_DATA_VAR;
MIME_FIELD_AT(WNODE_ALL_DATA_VAR, OffsetInstanceDataAndLength, 0x3c);

typedef struct _WMI_MONITOR_ID {
  USHORT ProductCodeID[16];
  USHORT SerialNumberID[16];
  USHORT ManufacturerName[16];
  UCHAR WeekOfManufacture;
  UCHAR Reserved;
  USHORT YearOfManufacture;
  USHORT UserFriendlyNameLength;
  USHORT UserFriendlyName[14];
} __attribute__((packed)) WMI_MONITOR_ID;
MIME_STATIC_ASSERT(sizeof(WMI_MONITOR_ID) == 0x82, "WMI_MONITOR_ID");

static const UCHAR *smbios_raw_data(PULONG length_out)
{
  ULONG len = 0;
  const UCHAR *raw = KiFirmwareSmbios(&len);
  if (!raw || len <= sizeof(MimeFirmwareSmbios))
    return nullptr;
  *length_out = len;
  return raw;
}

static const char *smbios_get_str(const UCHAR *entry, const UCHAR *end,
                                  UCHAR idx, PULONG out_len)
{
  *out_len = 0;
  if (!idx || entry + 2 > end)
    return nullptr;
  const UCHAR *p = entry + entry[1];
  for (UCHAR cur = 1; p < end && *p; cur++) {
    const char *start = (const char *)p;
    while (p < end && *p)
      p++;
    if (cur == idx) {
      ULONG len = (ULONG)((const char *)p - start);
      while (len && start[len - 1] == ' ')
        len--;
      *out_len = len;
      return start;
    }
    if (p < end)
      p++;
  }
  return nullptr;
}

/*
 * MS_SystemInformation stores 11 counted UTF-16LE strings followed by four
 * BIOS and EC release bytes. Each length includes the null terminator.
 */
static ULONG smbios_build_sysinfo(const UCHAR *raw, ULONG raw_len,
                                  PUCHAR out, ULONG cap)
{
  if (raw_len <= sizeof(MimeFirmwareSmbios))
    return 0;
  const UCHAR *p = raw + sizeof(MimeFirmwareSmbios);
  const UCHAR *end = raw + raw_len;

  const char *strs[11] = {};
  ULONG lens[11] = {};
  UCHAR versions[4] = {};

  while (p + 4 <= end) {
    UCHAR type = p[0];
    UCHAR flen = p[1];
    if (flen < 4 || p + flen > end)
      break;
    const UCHAR *next = p + flen;
    while (next + 1 < end && (next[0] || next[1]))
      next++;
    const UCHAR *entry_end = (next + 2 <= end) ? next + 2 : end;

    if (type == 0) {
      if (flen > 0x08)
        strs[3] = smbios_get_str(p, entry_end, p[0x08], &lens[3]);
      if (flen > 0x04)
        strs[4] = smbios_get_str(p, entry_end, p[0x04], &lens[4]);
      if (flen > 0x05)
        strs[5] = smbios_get_str(p, entry_end, p[0x05], &lens[5]);
      if (flen > 0x17) {
        versions[0] = p[0x14];
        versions[1] = p[0x15];
        versions[2] = p[0x16];
        versions[3] = p[0x17];
      }
    }
    else if (type == 1) {
      if (flen > 0x1a)
        strs[6] = smbios_get_str(p, entry_end, p[0x1a], &lens[6]);
      if (flen > 0x04)
        strs[7] = smbios_get_str(p, entry_end, p[0x04], &lens[7]);
      if (flen > 0x05)
        strs[8] = smbios_get_str(p, entry_end, p[0x05], &lens[8]);
      if (flen > 0x19)
        strs[9] = smbios_get_str(p, entry_end, p[0x19], &lens[9]);
      if (flen > 0x06)
        strs[10] = smbios_get_str(p, entry_end, p[0x06], &lens[10]);
    }
    else if (type == 2) {
      if (flen > 0x04)
        strs[0] = smbios_get_str(p, entry_end, p[0x04], &lens[0]);
      if (flen > 0x05)
        strs[1] = smbios_get_str(p, entry_end, p[0x05], &lens[1]);
      if (flen > 0x06)
        strs[2] = smbios_get_str(p, entry_end, p[0x06], &lens[2]);
    }
    else if (type == 127) {
      break;
    }

    p = entry_end;
  }

  ULONG total = 4;
  for (ULONG i = 0; i < 11; i++)
    total += sizeof(USHORT) + (lens[i] + 1u) * sizeof(WCHAR);

  if (!out || cap < total)
    return total;

  ULONG at = 0;
  for (ULONG i = 0; i < 11; i++) {
    USHORT blen = (USHORT)((lens[i] + 1u) * sizeof(WCHAR));
    *(PUSHORT)(out + at) = blen;
    at += sizeof(USHORT);
    for (ULONG j = 0; j < lens[i]; j++) {
      *(PUSHORT)(out + at) = (USHORT)(UCHAR)strs[i][j];
      at += sizeof(WCHAR);
    }
    *(PUSHORT)(out + at) = 0;
    at += sizeof(WCHAR);
  }
  memcpy(out + at, versions, sizeof(versions));
  return total;
}

static NTSTATUS NTAPI smbios_wmi_entry(UCHAR action, PVOID data_path,
                                       ULONG size, PVOID buffer, PVOID context,
                                       PULONG returned)
{
  (void)context;
  *returned = 0;

  if (action == IRP_MN_REGINFO_EX || action == IRP_MN_REGINFO) {
    ULONG need = sizeof(WMIREGINFOW) + 2 * sizeof(WMIREGGUIDW);
    if (size < need) {
      if (size >= sizeof(ULONG))
        *(PULONG)buffer = need;
      *returned = sizeof(ULONG);
      return STATUS_BUFFER_TOO_SMALL;
    }
    WMIREGINFOW *reg = buffer;
    memset(reg, 0, need);
    reg->BufferSize = need;
    reg->GuidCount = 2;
    reg->WmiRegGuid[0].Guid = g_smbios_raw_guid;
    reg->WmiRegGuid[0].InstanceCount = 1;
    reg->WmiRegGuid[1].Guid = g_smbios_sysinfo_guid;
    reg->WmiRegGuid[1].InstanceCount = 1;
    *returned = need;
    return STATUS_SUCCESS;
  }

  if (!data_path)
    return STATUS_WMI_GUID_NOT_FOUND_;
  BOOLEAN is_raw = !memcmp(data_path, &g_smbios_raw_guid, sizeof(GUID));
  BOOLEAN is_sysinfo = !memcmp(data_path, &g_smbios_sysinfo_guid, sizeof(GUID));
  if (!is_raw && !is_sysinfo)
    return STATUS_WMI_GUID_NOT_FOUND_;

  ULONG raw_len = 0;
  const UCHAR *raw = smbios_raw_data(&raw_len);
  if (!raw)
    return STATUS_WMI_GUID_NOT_FOUND_;

  ULONG data_len = is_raw ? raw_len : smbios_build_sysinfo(raw, raw_len, nullptr, 0);
  if (!data_len)
    return STATUS_WMI_GUID_NOT_FOUND_;

  if (action == IRP_MN_QUERY_ALL_DATA) {
    static const WCHAR inst_name[] = L"SMBiosData";
    ULONG name_bytes = (ULONG)(sizeof(inst_name) - sizeof(WCHAR));
    ULONG data_off = 0x48u;
    ULONG offs_at = (data_off + data_len + 3u) & ~3u;
    ULONG name_at = offs_at + sizeof(ULONG);
    ULONG need = name_at + sizeof(USHORT) + name_bytes;
    PWNODE_HEADER w = buffer;

    if (size < need) {
      w->BufferSize = sizeof(WNODE_TOO_SMALL);
      w->Flags |= WNODE_FLAG_TOO_SMALL;
      ((WNODE_TOO_SMALL *)w)->SizeNeeded = need;
      *returned = sizeof(WNODE_TOO_SMALL);
      return STATUS_SUCCESS;
    }

    WNODE_ALL_DATA_FIXED *ad = buffer;
    memset((PUCHAR)ad + sizeof(WNODE_HEADER), 0, need - sizeof(WNODE_HEADER));
    ad->WnodeHeader.BufferSize = need;
    ad->WnodeHeader.Flags = WNODE_FLAG_ALL_DATA |
      WNODE_FLAG_FIXED_INSTANCE_SIZE;
    ad->DataBlockOffset = data_off;
    ad->InstanceCount = 1;
    ad->OffsetInstanceNameOffsets = offs_at;
    ad->FixedInstanceSize = data_len;
    if (is_raw)
      memcpy((PUCHAR)ad + data_off, raw, data_len);
    else
      smbios_build_sysinfo(raw, raw_len, (PUCHAR)ad + data_off, data_len);
    *(PULONG)((PUCHAR)ad + offs_at) = name_at;
    *(PUSHORT)((PUCHAR)ad + name_at) = (USHORT)name_bytes;
    memcpy((PUCHAR)ad + name_at + sizeof(USHORT), inst_name, name_bytes);
    *returned = need;
    return STATUS_SUCCESS;
  }

  if (action == IRP_MN_QUERY_SINGLE_INSTANCE) {
    PWNODE_HEADER w = buffer;
    PULONG fields = (PULONG)(w + 1);
    ULONG data_off = fields[2];
    ULONG need = data_off + data_len;
    if (size < need) {
      w->BufferSize = sizeof(WNODE_TOO_SMALL);
      w->Flags |= WNODE_FLAG_TOO_SMALL;
      ((WNODE_TOO_SMALL *)w)->SizeNeeded = need;
      *returned = sizeof(WNODE_TOO_SMALL);
      return STATUS_SUCCESS;
    }
    fields[3] = data_len;
    if (is_raw)
      memcpy((PUCHAR)w + data_off, raw, data_len);
    else
      smbios_build_sysinfo(raw, raw_len, (PUCHAR)w + data_off, data_len);
    w->BufferSize = need;
    *returned = need;
    return STATUS_SUCCESS;
  }

  return STATUS_NOT_SUPPORTED;
}

static ULONG monitor_edid_count(void)
{
  if (HalBootInfo->monitor_edid_count > 0) {
    ULONG n = HalBootInfo->monitor_edid_count;
    return n > MIME_BOOT_EDIDS ? MIME_BOOT_EDIDS : n;
  }
  if (HalBootInfo->monitor_edid_size >= 128)
    return 1;
  return 0;
}

static const UCHAR *monitor_edid_at(ULONG index)
{
  if (HalBootInfo->monitor_edid_count > 0) {
    if (index >= HalBootInfo->monitor_edid_count || index >= MIME_BOOT_EDIDS)
      return nullptr;
    if (HalBootInfo->monitor_edids[index].size < 128)
      return nullptr;
    return HalBootInfo->monitor_edids[index].data;
  }
  if (index == 0 && HalBootInfo->monitor_edid_size >= 128)
    return HalBootInfo->monitor_edid;
  return nullptr;
}

static void monitor_fill_id(const UCHAR *edid, WMI_MONITOR_ID *out,
                            WCHAR pnp_id[8])
{
  static const WCHAR hex[] = L"0123456789ABCDEF";
  memset(out, 0, sizeof(*out));

  ULONG maker = ((ULONG)edid[8] << 8) | edid[9];
  WCHAR m0 = (WCHAR)('@' + ((maker >> 10) & 0x1Fu));
  WCHAR m1 = (WCHAR)('@' + ((maker >> 5) & 0x1Fu));
  WCHAR m2 = (WCHAR)('@' + (maker & 0x1Fu));
  out->ManufacturerName[0] = m0;
  out->ManufacturerName[1] = m1;
  out->ManufacturerName[2] = m2;

  ULONG prod = (ULONG)edid[10] | ((ULONG)edid[11] << 8);
  out->ProductCodeID[0] = hex[(prod >> 12) & 0xFu];
  out->ProductCodeID[1] = hex[(prod >> 8) & 0xFu];
  out->ProductCodeID[2] = hex[(prod >> 4) & 0xFu];
  out->ProductCodeID[3] = hex[prod & 0xFu];

  if (pnp_id) {
    pnp_id[0] = m0;
    pnp_id[1] = m1;
    pnp_id[2] = m2;
    pnp_id[3] = out->ProductCodeID[0];
    pnp_id[4] = out->ProductCodeID[1];
    pnp_id[5] = out->ProductCodeID[2];
    pnp_id[6] = out->ProductCodeID[3];
    pnp_id[7] = 0;
  }

  BOOLEAN have_serial = FALSE;
  for (ULONG at = 0x36; at + 18 <= 0x7E; at += 18) {
    if (edid[at] || edid[at + 1] || edid[at + 2] || edid[at + 4])
      continue;
    if (edid[at + 3] == 0xFF && !have_serial) {
      ULONG n = 0;
      for (; n < 13 && edid[at + 5 + n] && edid[at + 5 + n] != '\n'; n++)
        out->SerialNumberID[n] = edid[at + 5 + n];
      while (n && out->SerialNumberID[n - 1] == ' ')
        out->SerialNumberID[--n] = 0;
      have_serial = n > 0;
    }
    else if (edid[at + 3] == 0xFC && !out->UserFriendlyNameLength) {
      ULONG n = 0;
      for (; n < 13 && edid[at + 5 + n] && edid[at + 5 + n] != '\n'; n++)
        out->UserFriendlyName[n] = edid[at + 5 + n];
      while (n && out->UserFriendlyName[n - 1] == ' ')
        out->UserFriendlyName[--n] = 0;
      if (n)
        out->UserFriendlyNameLength = 13;
    }
  }

  if (!have_serial) {
    ULONG num = (ULONG)edid[12] | ((ULONG)edid[13] << 8) |
      ((ULONG)edid[14] << 16) | ((ULONG)edid[15] << 24);
    if (num) {
      WCHAR rev[16];
      ULONG n = 0;
      while (num && n < 15) {
        rev[n++] = (WCHAR)('0' + (num % 10u));
        num /= 10u;
      }
      for (ULONG i = 0; i < n; i++)
        out->SerialNumberID[i] = rev[n - 1 - i];
    }
  }

  out->WeekOfManufacture = edid[16];
  out->YearOfManufacture = (USHORT)(1990u + edid[17]);
}

#define MONITOR_NAME_CHARS 64

/* The data and instance name of a monitor, counting only the valid ones. */
static BOOLEAN monitor_instance(ULONG index, WMI_MONITOR_ID *id,
                                WCHAR name[MONITOR_NAME_CHARS],
                                PULONG name_bytes)
{
  ULONG count = monitor_edid_count(), valid = 0;
  for (ULONG i = 0; i < count; i++) {
    const UCHAR *edid = monitor_edid_at(i);
    if (!edid || valid++ != index)
      continue;
    WCHAR pnp[8] = {};
    monitor_fill_id(edid, id, pnp);
    int n = _snwprintf(name, MONITOR_NAME_CHARS - 1,
                       L"DISPLAY\\%ls\\4&10000000&0&UID%u_0", pnp, index);
    *name_bytes = n > 0 ? (ULONG)n * sizeof(WCHAR) : 0;
    return TRUE;
  }
  return FALSE;
}

static BOOLEAN find_monitor_instance(PUNICODE_STRING wanted,
                                     WMI_MONITOR_ID *id)
{
  WCHAR text[MONITOR_NAME_CHARS];
  ULONG bytes = 0;
  for (ULONG i = 0; monitor_instance(i, id, text, &bytes); i++) {
    UNICODE_STRING name = {(USHORT)bytes, (USHORT)bytes, text};
    if (RtlEqualUnicodeString(&name, wanted, TRUE))
      return TRUE;
  }
  return FALSE;
}

static NTSTATUS NTAPI monitor_wmi_entry(UCHAR action, PVOID data_path,
                                        ULONG size, PVOID buffer, PVOID context,
                                        PULONG returned)
{
  (void)context;
  *returned = 0;

  ULONG count = monitor_edid_count();
  if (!count)
    return STATUS_WMI_GUID_NOT_FOUND_;

  if (action == IRP_MN_REGINFO_EX || action == IRP_MN_REGINFO) {
    ULONG need = sizeof(WMIREGINFOW) + sizeof(WMIREGGUIDW);
    if (size < need) {
      if (size >= sizeof(ULONG))
        *(PULONG)buffer = need;
      *returned = sizeof(ULONG);
      return STATUS_BUFFER_TOO_SMALL;
    }
    WMIREGINFOW *reg = buffer;
    memset(reg, 0, need);
    reg->BufferSize = need;
    reg->GuidCount = 1;
    reg->WmiRegGuid[0].Guid = g_wmi_monitor_id_guid;
    reg->WmiRegGuid[0].InstanceCount = count;
    *returned = need;
    return STATUS_SUCCESS;
  }

  if (!data_path || memcmp(data_path, &g_wmi_monitor_id_guid, sizeof(GUID)) != 0)
    return STATUS_WMI_GUID_NOT_FOUND_;

  if (action == IRP_MN_QUERY_ALL_DATA) {
    WMI_MONITOR_ID ids[MIME_BOOT_EDIDS];
    WCHAR names[MIME_BOOT_EDIDS][MONITOR_NAME_CHARS];
    ULONG name_lens[MIME_BOOT_EDIDS];
    ULONG valid = 0;

    while (valid < MIME_BOOT_EDIDS &&
           monitor_instance(valid, &ids[valid], names[valid],
                            &name_lens[valid]))
      valid++;
    if (!valid)
      return STATUS_WMI_GUID_NOT_FOUND_;

    ULONG hdr_end = sizeof(WNODE_ALL_DATA_VAR) +
      valid * sizeof(OFFSETINSTANCEDATAANDLENGTH);
    ULONG data_off = (hdr_end + 7u) & ~7u;
    ULONG stride = (sizeof(WMI_MONITOR_ID) + 7u) & ~7u;
    ULONG offs_at = data_off + valid * stride;
    ULONG names_at = offs_at + valid * sizeof(ULONG);
    ULONG cursor = names_at;
    for (ULONG i = 0; i < valid; i++)
      cursor += sizeof(USHORT) + name_lens[i];
    ULONG need = cursor;
    PWNODE_HEADER w = buffer;

    if (size < need) {
      w->BufferSize = sizeof(WNODE_TOO_SMALL);
      w->Flags |= WNODE_FLAG_TOO_SMALL;
      ((WNODE_TOO_SMALL *)w)->SizeNeeded = need;
      *returned = sizeof(WNODE_TOO_SMALL);
      return STATUS_SUCCESS;
    }

    WNODE_ALL_DATA_VAR *ad = buffer;
    memset((PUCHAR)ad + sizeof(WNODE_HEADER), 0, need - sizeof(WNODE_HEADER));
    ad->WnodeHeader.BufferSize = need;
    ad->WnodeHeader.Flags = WNODE_FLAG_ALL_DATA;
    ad->DataBlockOffset = data_off;
    ad->InstanceCount = valid;
    ad->OffsetInstanceNameOffsets = offs_at;

    PULONG name_offs = (PULONG)((PUCHAR)ad + offs_at);
    cursor = names_at;
    for (ULONG i = 0; i < valid; i++) {
      ULONG inst_off = data_off + i * stride;
      ad->OffsetInstanceDataAndLength[i].OffsetInstanceData = inst_off;
      ad->OffsetInstanceDataAndLength[i].LengthInstanceData =
        sizeof(WMI_MONITOR_ID);
      memcpy((PUCHAR)ad + inst_off, &ids[i], sizeof(WMI_MONITOR_ID));
      name_offs[i] = cursor;
      *(PUSHORT)((PUCHAR)ad + cursor) = (USHORT)name_lens[i];
      memcpy((PUCHAR)ad + cursor + sizeof(USHORT), names[i], name_lens[i]);
      cursor += sizeof(USHORT) + name_lens[i];
    }
    *returned = need;
    return STATUS_SUCCESS;
  }

  if (action == IRP_MN_QUERY_SINGLE_INSTANCE) {
    PWNODE_HEADER w = buffer;
    PULONG fields = (PULONG)(w + 1);
    ULONG name_at = fields[0];
    if (name_at > size || size - name_at < sizeof(USHORT))
      return STATUS_WMI_INSTANCE_NOT_FOUND_;
    USHORT name_bytes = *(PUSHORT)((PUCHAR)w + name_at);
    if (size - name_at - sizeof(USHORT) < name_bytes)
      return STATUS_WMI_INSTANCE_NOT_FOUND_;
    UNICODE_STRING name = {
      name_bytes,
      name_bytes,
      (PWSTR)((PUCHAR)w + name_at + sizeof(USHORT)),
    };
    WMI_MONITOR_ID id;
    if (!find_monitor_instance(&name, &id))
      return STATUS_WMI_INSTANCE_NOT_FOUND_;
    ULONG data_off = fields[2];
    ULONG need = data_off + sizeof(WMI_MONITOR_ID);
    if (size < need) {
      w->BufferSize = sizeof(WNODE_TOO_SMALL);
      w->Flags |= WNODE_FLAG_TOO_SMALL;
      ((WNODE_TOO_SMALL *)w)->SizeNeeded = need;
      *returned = sizeof(WNODE_TOO_SMALL);
      return STATUS_SUCCESS;
    }
    fields[3] = sizeof(WMI_MONITOR_ID);
    memcpy((PUCHAR)w + data_off, &id, sizeof(WMI_MONITOR_ID));
    w->BufferSize = need;
    *returned = need;
    return STATUS_SUCCESS;
  }

  return STATUS_NOT_SUPPORTED;
}

static void ensure_builtin_wmi(void)
{
  if (__atomic_load_n(&g_builtin_wmi_state, __ATOMIC_ACQUIRE) == 2)
    return;
  LONG expected = 0;
  if (__atomic_compare_exchange_n(&g_builtin_wmi_state, &expected, 1, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    ULONG len = 0;
    if (smbios_raw_data(&len))
      IoWMIRegistrationControl((PDEVICE_OBJECT)(PVOID)smbios_wmi_entry,
                               WMIREG_ACTION_REGISTER | WMIREG_FLAG_CALLBACK);
    if (monitor_edid_count())
      IoWMIRegistrationControl((PDEVICE_OBJECT)(PVOID)monitor_wmi_entry,
                               WMIREG_ACTION_REGISTER | WMIREG_FLAG_CALLBACK);
    __atomic_store_n(&g_builtin_wmi_state, 2, __ATOMIC_RELEASE);
  }
  while (__atomic_load_n(&g_builtin_wmi_state, __ATOMIC_ACQUIRE) != 2)
    KiPause();
}

NTSTATUS NTAPI IoWMIOpenBlock(const GUID *guid, ULONG access, PVOID *object)
{
    ensure_builtin_wmi();
    POBJECT_TYPE type = guid_type();
    if (!type)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!(access & WMIGUID_NOTIFICATION)) {
        WMI_PROVIDER *list[MAX_PROVIDERS];
        ULONG n = providers_of(guid, list, MAX_PROVIDERS);
        BOOLEAN data = FALSE;
        for (ULONG i = 0; i < n; i++) {
            ULONG flags = 0;
            provider_has(list[i], guid, &flags);
            data |= !(flags & WMIREG_FLAG_EVENT_ONLY_GUID);
            provider_release(list[i]);
        }
        if (!data)
            return STATUS_WMI_GUID_NOT_FOUND_;
    }
    WMI_BLOCK *b;
    NTSTATUS status = ObCreateObject(type, nullptr, KernelMode, sizeof(*b), (PVOID *)&b);
    if (!NT_SUCCESS(status))
        return status;
    memset(b, 0, sizeof(*b));
    b->Guid = *guid;
    b->Access = access;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    BOOLEAN first = !guid_in_use(guid, access, nullptr);
    InsertTailList(&g_blocks, &b->Links);
    KeReleaseSpinLock(&g_lock, irql);
    if (first)
        control_guid_at_providers(guid, access, TRUE);
    *object = b;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoWMISetNotificationCallback(PVOID object, WMI_NOTIFICATION_CALLBACK callback, PVOID context)
{
    WMI_BLOCK *b = object;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    b->Callback = callback;
    b->Context = context;
    KeReleaseSpinLock(&g_lock, irql);
    return STATUS_SUCCESS;
}

#define WNODE_ROOM_MIN 0x48u
MIME_STATIC_ASSERT(sizeof(WNODE_TOO_SMALL) <= WNODE_ROOM_MIN,
                   "WNODE_TOO_SMALL");

/* The total with one more wnode, at an 8 byte boundary and never wrapped. */
static ULONG add_wnode(ULONG total, ULONG bytes)
{
  ULONG64 sum = ((ULONG64)total + bytes + 7) & ~7ull;
  return sum > 0xFFFFFFF8u ? 0xFFFFFFF8u : (ULONG)sum;
}

/*
 * WmipQueryAllData. Each provider fills its own WNODE_ALL_DATA, chained by
 * Linkage. Once one needs more room, the rest only tell their size.
 */
static NTSTATUS query_all(WMI_BLOCK *b, PWNODE_HEADER out, ULONG size,
                          PULONG returned)
{
  WMI_PROVIDER *list[MAX_PROVIDERS];
  ULONG n = providers_of(&b->Guid, list, MAX_PROVIDERS);
  ULONG total = 0;
  PWNODE_HEADER previous = nullptr;
  BOOLEAN small = FALSE;
  for (ULONG i = 0; i < n; i++) {
    ULONG64 local[WNODE_ROOM_MIN / sizeof(ULONG64)] = {};
    BOOLEAN measure = small || size - total < WNODE_ROOM_MIN;
    PWNODE_HEADER w = measure ? (PWNODE_HEADER)local
                              : (PWNODE_HEADER)((PUCHAR)out + total);
    ULONG room = measure ? sizeof(local) : size - total;
    wnode_header(w, sizeof(*w), &b->Guid, WNODE_FLAG_ALL_DATA);
    w->ProviderId = list[i]->ProviderId;
    GUID path = b->Guid;
    ULONG_PTR back;
    NTSTATUS status = send_request(list[i], IRP_MN_QUERY_ALL_DATA, &path, room,
                                   w, &back);
    provider_release(list[i]);
    if (!NT_SUCCESS(status))
      continue;

    BOOLEAN refused = (w->Flags & WNODE_FLAG_TOO_SMALL) != 0;
    ULONG bytes = refused ? ((WNODE_TOO_SMALL *)w)->SizeNeeded : w->BufferSize;
    if (refused ? bytes <= room : !((WNODE_ALL_DATA_FIXED *)w)->InstanceCount)
      continue;
    if (refused || measure) {
      small = TRUE;
      total = add_wnode(total, bytes < WNODE_ROOM_MIN ? WNODE_ROOM_MIN : bytes);
      continue;
    }
    if (previous)
      previous->Linkage = (ULONG)((PUCHAR)w - (PUCHAR)previous);
    previous = w;
    total = add_wnode(total, bytes);
    if (total > size)
      small = TRUE;
  }
  if (!total)
    return STATUS_WMI_GUID_NOT_FOUND_;
  if (!small) {
    *returned = total;
    return STATUS_SUCCESS;
  }
  if (total <= size)
    total = add_wnode(size, 64);
  out->BufferSize = sizeof(WNODE_TOO_SMALL);
  out->Flags = WNODE_FLAG_TOO_SMALL;
  ((WNODE_TOO_SMALL *)out)->SizeNeeded = total;
  *returned = sizeof(WNODE_TOO_SMALL);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoWMIQueryAllData(PVOID object, PULONG size, PVOID buffer)
{
    UCHAR local[0x48] = {};
    ULONG room = *size;
    PWNODE_HEADER out = buffer;
    if (!buffer || room < sizeof(local)) {
        out = (PWNODE_HEADER)local;
        room = sizeof(local);
    }
    wnode_header(out, sizeof(WNODE_HEADER), &((WMI_BLOCK *)object)->Guid, WNODE_FLAG_ALL_DATA);
    ULONG returned = 0;
    NTSTATUS status = query_all(object, out, room, &returned);
    if (!NT_SUCCESS(status))
        return status;
    if (out->Flags & WNODE_FLAG_INTERNAL)
        return STATUS_NOT_SUPPORTED;
    if (out->Flags & WNODE_FLAG_TOO_SMALL) {
        *size = ((WNODE_TOO_SMALL *)out)->SizeNeeded;
        return STATUS_BUFFER_TOO_SMALL;
    }
    *size = returned;
    return out == (PWNODE_HEADER)local ? STATUS_BUFFER_TOO_SMALL : status;
}

/* each block's data in turn, the next one's chained after the last one's by Linkage. */
NTSTATUS NTAPI IoWMIQueryAllDataMultiple(PVOID *objects, ULONG count, PULONG size, PVOID buffer)
{
    ULONG used = 0, needed = 0;
    PWNODE_HEADER last = nullptr;
    BOOLEAN small = FALSE;
    for (ULONG i = 0; i < count; i++) {
        ULONG room = !small && *size > used ? *size - used : 0;
        PVOID at = buffer && room ? (PUCHAR)buffer + used : nullptr;
        ULONG got = room;
        NTSTATUS status = IoWMIQueryAllData(objects[i], &got, at);
        if (status == STATUS_BUFFER_TOO_SMALL) {
            small = TRUE;
            needed += (got + 7) & ~7u;
            continue;
        }
        if (!NT_SUCCESS(status))
            continue;
        PWNODE_HEADER w = at;
        for (; w->Linkage; w = (PWNODE_HEADER)((PUCHAR)w + w->Linkage))
            ;
        if (last)
            last->Linkage = (ULONG)((PUCHAR)at - (PUCHAR)last);
        last = w;
        used += (got + 7) & ~7u;
        needed += (got + 7) & ~7u;
    }
    if (small) {
        *size = needed;
        return STATUS_BUFFER_TOO_SMALL;
    }
    *size = used;
    return last ? STATUS_SUCCESS : STATUS_WMI_GUID_NOT_FOUND_;
}

/*
 * WmipQuerySetExecuteSI: an instance belongs to one of the providers of the guid, the first one that does not answer
 * that it has no such instance.
 */
static NTSTATUS single_instance(WMI_BLOCK *b, UCHAR minor, PWNODE_HEADER w, ULONG size, PULONG returned)
{
    WMI_PROVIDER *list[MAX_PROVIDERS];
    ULONG n = providers_of(&b->Guid, list, MAX_PROVIDERS);
    NTSTATUS status = n ? STATUS_WMI_INSTANCE_NOT_FOUND_ : STATUS_WMI_GUID_NOT_FOUND_;
    BOOLEAN found = FALSE;
    for (ULONG i = 0; i < n; i++) {
        if (!found) {
            w->ProviderId = list[i]->ProviderId;
            GUID path = b->Guid;
            ULONG_PTR back;
            status = send_request(list[i], minor, &path, size, w, &back);
            if (status != STATUS_WMI_INSTANCE_NOT_FOUND_) {
                found = TRUE;
                *returned = (ULONG)back;
            }
        }
        provider_release(list[i]);
    }
    return status;
}

/* the header of a single instance request, its counted instance name, and the data at an 8 byte boundary after. */
static PWNODE_HEADER single_wnode(ULONG header, PUNICODE_STRING name, ULONG data, PULONG name_at, PULONG data_at,
                                  PULONG total)
{
    *name_at = header;
    *data_at = (header + sizeof(USHORT) + name->Length + 7) & ~7u;
    if (data > 0xFFFFFFFFu - *data_at)
        return nullptr;
    *total = *data_at + data;
    PWNODE_HEADER w = ExAllocatePool2(POOL_FLAG_NON_PAGED, *total, WMI_TAG);
    if (!w)
        return nullptr;
    memset(w, 0, *data_at);
    *(PUSHORT)((PUCHAR)w + *name_at) = name->Length;
    memcpy((PUCHAR)w + *name_at + sizeof(USHORT), name->Buffer, name->Length);
    return w;
}

NTSTATUS NTAPI IoWMIQuerySingleInstance(PVOID object, PUNICODE_STRING name, PULONG size, PVOID buffer)
{
    ULONG need = (name->Length + 0x40 + sizeof(USHORT) + 7) & ~7u, room = *size;
    PWNODE_HEADER w = buffer;
    if (!buffer || room < need) {
        w = ExAllocatePool2(POOL_FLAG_NON_PAGED, need, WMI_TAG);
        room = need;
        if (!w)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    memset(w, 0, 0x40);
    w->BufferSize = need;
    w->Guid = ((WMI_BLOCK *)object)->Guid;
    w->Flags = WNODE_FLAG_SINGLE_INSTANCE;
    PULONG fields = (PULONG)(w + 1);
    fields[0] = 0x40; /* OffsetInstanceName */
    fields[2] = need; /* DataBlockOffset */
    *(PUSHORT)((PUCHAR)w + 0x40) = name->Length;
    memcpy((PUCHAR)w + 0x42, name->Buffer, name->Length);
    ULONG returned = w->BufferSize;
    w->BufferSize = room;
    NTSTATUS status = single_instance(object, IRP_MN_QUERY_SINGLE_INSTANCE, w, room, &returned);
    if (NT_SUCCESS(status)) {
        if (w->Flags & WNODE_FLAG_INTERNAL)
            status = STATUS_NOT_SUPPORTED;
        else if (w->Flags & WNODE_FLAG_TOO_SMALL) {
            status = STATUS_BUFFER_TOO_SMALL;
            *size = ((WNODE_TOO_SMALL *)w)->SizeNeeded;
        } else {
            *size = returned;
            if (w != buffer)
                status = STATUS_BUFFER_TOO_SMALL;
        }
    }
    if (w != buffer)
        ExFreePool(w);
    return status;
}

NTSTATUS NTAPI IoWMIQuerySingleInstanceMultiple(PVOID *objects, PUNICODE_STRING names, ULONG count, PULONG size,
                                                PVOID buffer)
{
    ULONG used = 0, needed = 0;
    PWNODE_HEADER last = nullptr;
    BOOLEAN small = FALSE;
    NTSTATUS failure = STATUS_SUCCESS;
    for (ULONG i = 0; i < count; i++) {
        ULONG room = !small && *size > used ? *size - used : 0;
        PVOID at = buffer && room ? (PUCHAR)buffer + used : nullptr;
        ULONG got = room;
        NTSTATUS status = IoWMIQuerySingleInstance(objects[i], &names[i], &got, at);
        if (status == STATUS_BUFFER_TOO_SMALL) {
            small = TRUE;
            needed += (got + 7) & ~7u;
            continue;
        }
        if (!NT_SUCCESS(status)) {
            failure = status;
            continue;
        }
        if (last)
            last->Linkage = (ULONG)((PUCHAR)at - (PUCHAR)last);
        last = at;
        used += (got + 7) & ~7u;
        needed += (got + 7) & ~7u;
    }
    if (small) {
        *size = needed;
        return STATUS_BUFFER_TOO_SMALL;
    }
    *size = used;
    return last ? STATUS_SUCCESS : failure;
}

NTSTATUS NTAPI IoWMISetSingleInstance(PVOID object, PUNICODE_STRING name, ULONG version, ULONG value_size,
                                      PVOID value)
{
    ULONG name_at, data_at, total;
    PWNODE_HEADER w = single_wnode(0x40, name, value_size, &name_at, &data_at, &total);
    if (!w)
        return STATUS_INSUFFICIENT_RESOURCES;
    w->BufferSize = total;
    w->Version = version;
    w->Guid = ((WMI_BLOCK *)object)->Guid;
    w->Flags = WNODE_FLAG_SINGLE_INSTANCE;
    PULONG fields = (PULONG)(w + 1);
    fields[0] = name_at;
    fields[2] = data_at;
    fields[3] = value_size;
    memcpy((PUCHAR)w + data_at, value, value_size);
    ULONG returned;
    NTSTATUS status = single_instance(object, IRP_MN_CHANGE_SINGLE_INSTANCE, w, total, &returned);
    ExFreePool(w);
    return status;
}

NTSTATUS NTAPI IoWMISetSingleItem(PVOID object, PUNICODE_STRING name, ULONG item, ULONG version, ULONG value_size,
                                  PVOID value)
{
    ULONG name_at, data_at, total;
    PWNODE_HEADER w = single_wnode(0x44, name, value_size, &name_at, &data_at, &total);
    if (!w)
        return STATUS_INSUFFICIENT_RESOURCES;
    w->BufferSize = total;
    w->Version = version;
    w->Guid = ((WMI_BLOCK *)object)->Guid;
    w->Flags = WNODE_FLAG_SINGLE_ITEM;
    PULONG fields = (PULONG)(w + 1);
    fields[0] = name_at;
    fields[2] = item;
    fields[3] = data_at;
    fields[4] = value_size;
    memcpy((PUCHAR)w + data_at, value, value_size);
    ULONG returned;
    NTSTATUS status = single_instance(object, IRP_MN_CHANGE_SINGLE_ITEM, w, total, &returned);
    ExFreePool(w);
    return status;
}

/* the method's input goes in, and its output comes back in the same buffer. */
NTSTATUS NTAPI IoWMIExecuteMethod(PVOID object, PUNICODE_STRING name, ULONG method, ULONG in_size, PULONG out_size,
                                  PUCHAR buffer)
{
    ULONG room = in_size > *out_size ? in_size : *out_size;
    ULONG name_at, data_at, total;
    PWNODE_HEADER w = single_wnode(0x44, name, room, &name_at, &data_at, &total);
    if (!w)
        return STATUS_INSUFFICIENT_RESOURCES;
    w->BufferSize = total;
    w->Guid = ((WMI_BLOCK *)object)->Guid;
    w->Flags = WNODE_FLAG_METHOD_ITEM;
    PULONG fields = (PULONG)(w + 1);
    fields[0] = name_at;
    fields[2] = method;
    fields[3] = data_at;
    fields[4] = in_size;
    memcpy((PUCHAR)w + data_at, buffer, in_size);
    ULONG returned;
    NTSTATUS status = single_instance(object, IRP_MN_EXECUTE_METHOD, w, total, &returned);
    if (NT_SUCCESS(status)) {
        ULONG produced;
        if (w->Flags & WNODE_FLAG_TOO_SMALL) {
            produced = ((WNODE_TOO_SMALL *)w)->SizeNeeded - data_at;
        } else {
            produced = fields[4];
            if (*out_size >= produced) {
                *out_size = produced;
                memcpy(buffer, (PUCHAR)w + fields[3], produced);
                ExFreePool(w);
                return status;
            }
        }
        status = STATUS_BUFFER_TOO_SMALL;
        *out_size = (produced + 7) & ~7u;
    }
    ExFreePool(w);
    return status;
}

/* ------------------------------------------------------------------ events */

typedef struct EVENT_WORK {
    LIST_ENTRY Links;
    PWNODE_HEADER Wnode;
} EVENT_WORK;

static LIST_ENTRY g_events = {&g_events, &g_events};
static LONG g_event_items;
static WORK_QUEUE_ITEM g_event_work;

/* WmipEventNotification: the consumers with a callback on the event's guid get it, then the event is freed. */
static void deliver(PWNODE_HEADER wnode)
{
    for (;;) {
        WMI_NOTIFICATION_CALLBACK callback = nullptr;
        PVOID context = nullptr;
        WMI_BLOCK *target = nullptr;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
        for (LIST_ENTRY *e = g_blocks.Flink; e != &g_blocks; e = e->Flink) {
            WMI_BLOCK *b = CONTAINING_RECORD(e, WMI_BLOCK, Links);
            if (b->Callback && (b->Access & WMIGUID_NOTIFICATION) && !memcmp(&b->Guid, &wnode->Guid, sizeof(GUID)) &&
                !(b->Access & 0x80000000)) {
                /* the high bit marks a block this event already reached. */
                b->Access |= 0x80000000;
                ObReferenceObject(b);
                target = b;
                callback = b->Callback;
                context = b->Context;
                break;
            }
        }
        KeReleaseSpinLock(&g_lock, irql);
        if (!target)
            break;
        callback(wnode, context);
        ObDereferenceObject(target);
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    for (LIST_ENTRY *e = g_blocks.Flink; e != &g_blocks; e = e->Flink)
        CONTAINING_RECORD(e, WMI_BLOCK, Links)->Access &= ~0x80000000;
    KeReleaseSpinLock(&g_lock, irql);
    ExFreePool(wnode);
}

static void NTAPI event_worker(PVOID parameter)
{
    (void)parameter;
    do {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
        PLIST_ENTRY e = IsListEmpty(&g_events) ? nullptr : RemoveHeadList(&g_events);
        KeReleaseSpinLock(&g_lock, irql);
        if (!e)
            continue;
        EVENT_WORK *w = CONTAINING_RECORD(e, EVENT_WORK, Links);
        deliver(w->Wnode);
        ExFreePool(w);
    } while (__atomic_sub_fetch(&g_event_items, 1, __ATOMIC_ACQ_REL));
}

/*
 * the event is the driver's pool block, which wmi frees once delivered. an event for a trace session is written to
 * the logger its handle names; no kernel logger is reachable by such a handle here.
 */
NTSTATUS NTAPI IoWMIWriteEvent(PVOID event)
{
    PWNODE_HEADER wnode = event;
    if (wnode->Flags & (WNODE_FLAG_TRACED_GUID | WNODE_FLAG_LOG_WNODE)) {
        if (wnode->BufferSize < sizeof(WNODE_HEADER))
            return STATUS_BUFFER_TOO_SMALL;
        if ((wnode->Flags & WNODE_FLAG_TRACED_GUID) ? wnode->BufferSize > 0xFFFF : (LONG)wnode->BufferSize < 0)
            return STATUS_BUFFER_OVERFLOW;
        if (wnode->Flags & WNODE_FLAG_TRACED_GUID)
            return STATUS_INVALID_HANDLE;
    }
    EVENT_WORK *w = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*w), KI_TAG('W', 'm', 'i', 'W'));
    if (!w)
        return STATUS_INSUFFICIENT_RESOURCES;
    wnode->ClientContext = wnode->Version;
    w->Wnode = wnode;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    InsertTailList(&g_events, &w->Links);
    KeReleaseSpinLock(&g_lock, irql);
    if (__atomic_add_fetch(&g_event_items, 1, __ATOMIC_ACQ_REL) == 1) {
        g_event_work.WorkerRoutine = event_worker;
        g_event_work.Parameter = nullptr;
        ExQueueWorkItem(&g_event_work, 1);
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ instance ids */

typedef struct INSTANCE_IDS {
    struct INSTANCE_IDS *Next;
    GUID Guid;
    ULONG Next_Id;
} INSTANCE_IDS;

static INSTANCE_IDS *g_instance_ids;
static KGUARDED_MUTEX g_instance_lock;
static volatile LONG g_instance_lock_state;

/* WmipAllocateInstanceIds: consecutive instance numbers of a guid, unique for the boot. */
NTSTATUS NTAPI IoWMIAllocateInstanceIds(const GUID *guid, ULONG count, PULONG first)
{
    LONG state = 0;
    if (__atomic_compare_exchange_n(&g_instance_lock_state, &state, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        KeInitializeGuardedMutex(&g_instance_lock);
        __atomic_store_n(&g_instance_lock_state, 2, __ATOMIC_RELEASE);
    }
    while (__atomic_load_n(&g_instance_lock_state, __ATOMIC_ACQUIRE) != 2)
        KiPause();
    KeAcquireGuardedMutex(&g_instance_lock);
    INSTANCE_IDS *ids = g_instance_ids;
    while (ids && memcmp(&ids->Guid, guid, sizeof(GUID)))
        ids = ids->Next;
    if (!ids) {
        ids = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*ids), WMI_TAG);
        if (!ids) {
            KeReleaseGuardedMutex(&g_instance_lock);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        ids->Guid = *guid;
        ids->Next_Id = 0;
        ids->Next = g_instance_ids;
        g_instance_ids = ids;
    }
    *first = ids->Next_Id;
    ids->Next_Id += count;
    KeReleaseGuardedMutex(&g_instance_lock);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ trace sessions */

#define MAXLOGGERS 64
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define STATUS_INVALID_DEVICE_STATE_ ((NTSTATUS)0xC00000A3L)

typedef enum _TRACE_INFORMATION_CLASS {
    TraceIdClass,
    TraceHandleClass,
    TraceEnableFlagsClass,
    TraceEnableLevelClass,
    GlobalLoggerHandleClass,
    EventLoggerHandleClass,
    AllLoggerHandlesClass,
    TraceHandleByNameClass,
    LoggerEventsLostClass,
    TraceSessionSettingsClass,
    LoggerEventsLoggedClass,
    DiskIoNotifyRoutinesClass,
    TraceInformationClassReserved1,
    AllPossibleNotifyRoutinesClass,
    FltIoNotifyRoutinesClass,
    TraceInformationClassReserved2,
    WdfNotifyRoutinesClass,
    MaxTraceInformationClass
} TRACE_INFORMATION_CLASS;

/*
 * what drivers learn of the trace sessions that enabled them. the handle of a session comes in the header of an
 * enable request, so the first classes only read it from the given header. the kernel's own loggers are not ones
 * mime keeps, so none is found by its id or its name, and the notify routine tables of the kernel are not there.
 */
NTSTATUS NTAPI WmiQueryTraceInformation(TRACE_INFORMATION_CLASS klass, PVOID info, ULONG length, PULONG required,
                                        PVOID buffer)
{
    if (required)
        *required = 0;
    PWNODE_HEADER header = buffer;
    switch (klass) {
    case TraceIdClass: {
        if (length != sizeof(ULONG))
            return STATUS_INFO_LENGTH_MISMATCH;
        if (!buffer)
            return STATUS_INVALID_PARAMETER_MIX;
        ULONG64 handle = header->HistoricalContext;
        if (!handle || handle == 0xFFFFFFFF || (USHORT)handle >= MAXLOGGERS)
            return STATUS_INVALID_HANDLE;
        if (info)
            *(PULONG)info = (USHORT)handle;
        if (required)
            *required = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    case TraceHandleClass: {
        if (length != sizeof(ULONG64))
            return STATUS_INFO_LENGTH_MISMATCH;
        if (!buffer)
            return STATUS_INVALID_PARAMETER_MIX;
        ULONG id = *(PULONG)buffer;
        if (id >= MAXLOGGERS)
            return STATUS_INVALID_HANDLE;
        if (info)
            *(PULONG64)info = (USHORT)(id ? id : 0xFFFF);
        if (required)
            *required = sizeof(ULONG64);
        return STATUS_SUCCESS;
    }
    case TraceEnableFlagsClass:
    case TraceEnableLevelClass: {
        if (length < sizeof(ULONG))
            return STATUS_INFO_LENGTH_MISMATCH;
        if (!buffer)
            return STATUS_INVALID_PARAMETER_MIX;
        ULONG64 handle = header->HistoricalContext;
        if (!handle || handle == 0xFFFFFFFF)
            return STATUS_INVALID_HANDLE;
        if (info)
            *(PULONG)info = klass == TraceEnableFlagsClass ? (ULONG)(handle >> 32) : (UCHAR)(handle >> 16);
        if (required)
            *required = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    case GlobalLoggerHandleClass:
        if (length != sizeof(ULONG64))
            return STATUS_INFO_LENGTH_MISMATCH;
        return STATUS_NOT_FOUND_;
    case AllLoggerHandlesClass:
        if (length < sizeof(ULONG64) || !info)
            return STATUS_INFO_LENGTH_MISMATCH;
        return STATUS_SUCCESS;
    case TraceHandleByNameClass:
        if (length != sizeof(ULONG64))
            return STATUS_INFO_LENGTH_MISMATCH;
        return STATUS_NOT_FOUND_;
    case LoggerEventsLostClass:
    case LoggerEventsLoggedClass:
        if (length != (klass == LoggerEventsLostClass ? sizeof(ULONG) : sizeof(ULONG64)))
            return STATUS_INFO_LENGTH_MISMATCH;
        if (!buffer)
            return STATUS_INVALID_PARAMETER_MIX;
        return STATUS_NOT_FOUND_;
    case TraceSessionSettingsClass:
        if (!buffer)
            return STATUS_INVALID_PARAMETER_1;
        if (!required)
            return STATUS_INVALID_PARAMETER_2;
        *required = 32;
        if (length < 32)
            return STATUS_INFO_LENGTH_MISMATCH;
        if (!info)
            return STATUS_INVALID_PARAMETER_4;
        return STATUS_WMI_INSTANCE_NOT_FOUND_;
    case DiskIoNotifyRoutinesClass:
    case AllPossibleNotifyRoutinesClass:
    case FltIoNotifyRoutinesClass:
    case WdfNotifyRoutinesClass:
        return STATUS_INVALID_DEVICE_STATE_;
    default:
        return STATUS_NOT_SUPPORTED;
    }
}

#define TRACE_MESSAGE_GUID_ 0x0002
#define TRACE_MESSAGE_MAX_SIZE_ 8192

NTSTATUS NTAPI WmiTraceMessageVa(ULONG64 logger, ULONG flags, const GUID *guid, USHORT number, va_list args)
{
    USHORT logger_id = (USHORT)(logger & 0xFFFF);
    if (!logger || !logger_id || (logger_id & 0x8000))
        return STATUS_INVALID_HANDLE;
    if ((flags & TRACE_MESSAGE_GUID_) && !guid)
        return STATUS_INVALID_PARAMETER;
    UCHAR small_buf[512];
    UCHAR *buf = small_buf;
    ULONG cap = sizeof(small_buf);
    ULONG used = 0;
    va_list ap;
    va_copy(ap, args);
    NTSTATUS status = STATUS_SUCCESS;
    for (;;) {
        const void *ptr = va_arg(ap, const void *);
        if (!ptr)
            break;
        SIZE_T len = va_arg(ap, SIZE_T);
        if (len > TRACE_MESSAGE_MAX_SIZE_ || used + (ULONG)len > TRACE_MESSAGE_MAX_SIZE_) {
            status = STATUS_BUFFER_OVERFLOW;
            break;
        }
        if (used + (ULONG)len > cap) {
            UCHAR *grown = ExAllocatePool2(POOL_FLAG_NON_PAGED, TRACE_MESSAGE_MAX_SIZE_, KI_TAG('W', 'm', 'i', 'T'));
            if (!grown) {
                status = STATUS_NO_MEMORY;
                break;
            }
            if (used)
                memcpy(grown, buf, used);
            if (buf != small_buf)
                ExFreePool(buf);
            buf = grown;
            cap = TRACE_MESSAGE_MAX_SIZE_;
        }
        if (len) {
            memcpy(buf + used, ptr, len);
            used += (ULONG)len;
        }
    }
    va_end(ap);
    if (NT_SUCCESS(status))
        status = EtwpWriteTraceMessage(logger_id, guid, number, buf, used);
    if (buf != small_buf)
        ExFreePool(buf);
    return status;
}

NTSTATUS WmiTraceMessage(ULONG64 logger, ULONG flags, const GUID *guid, USHORT number, ...)
{
    va_list args;
    va_start(args, number);
    NTSTATUS status = WmiTraceMessageVa(logger, flags, guid, number, args);
    va_end(args);
    return status;
}

/* the clock of a session; with none, the system time windows uses by default. */
LARGE_INTEGER NTAPI WmiGetClock(ULONG type, PVOID context)
{
    (void)context;
    LARGE_INTEGER now;
    if (type == 2) {
        now = KeQueryPerformanceCounter(nullptr);
    } else if (type == 3) {
#ifdef __x86_64__
        now.QuadPart = (LONGLONG)__rdtsc();
#else
        now = KeQueryPerformanceCounter(nullptr);
#endif
    } else {
        KeQuerySystemTimePrecise(&now);
    }
    return now;
}

NTSTATUS NTAPI IoWMIHandleToInstanceName(PVOID data_block_object,
                                         HANDLE file_handle,
                                         PUNICODE_STRING instance_name)
{
  (void)data_block_object;
  if (!file_handle || !instance_name)
    return STATUS_INVALID_PARAMETER;

  PFILE_OBJECT file = nullptr;
  NTSTATUS status = ObReferenceHandleFor(file_handle, 0, IoFileObjectTypeObject,
                                         KernelMode, (PVOID *)&file);
  if (!NT_SUCCESS(status))
    return status;

  WCHAR tmp[128];
  int n = 0;
  if (file->FileName.Buffer && file->FileName.Length) {
    ULONG chars = file->FileName.Length / sizeof(WCHAR);
    if (chars >= RTL_NUMBER_OF(tmp) - 2)
      chars = RTL_NUMBER_OF(tmp) - 3;
    memcpy(tmp, file->FileName.Buffer, chars * sizeof(WCHAR));
    tmp[chars] = L'_';
    tmp[chars + 1] = L'0';
    tmp[chars + 2] = 0;
    n = (int)(chars + 2);
  }
  else {
    n = _snwprintf(tmp, RTL_NUMBER_OF(tmp), L"\\Device\\Wmi_%p_0",
                   file->DeviceObject);
  }
  ObDereferenceObject(file);

  USHORT bytes = (USHORT)(n * sizeof(WCHAR));
  PWSTR buf = ExAllocatePool2(POOL_FLAG_PAGED, bytes + sizeof(WCHAR),
                              KI_TAG('W', 'm', 'i', 'N'));
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  memcpy(buf, tmp, bytes + sizeof(WCHAR));
  instance_name->Buffer = buf;
  instance_name->Length = bytes;
  instance_name->MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoWMIDeviceObjectToInstanceName(PVOID data_block_object,
                                               PDEVICE_OBJECT device_object,
                                               PUNICODE_STRING instance_name)
{
  (void)data_block_object;
  if (!device_object || !instance_name)
    return STATUS_INVALID_PARAMETER;

  instance_name->Length = 0;
  instance_name->MaximumLength = 0;
  instance_name->Buffer = nullptr;

  UCHAR raw[512];
  ULONG got = 0;
  WCHAR tmp[256];
  int n = 0;

  if (NT_SUCCESS(ObQueryNameString(device_object,
                                   (POBJECT_NAME_INFORMATION)raw,
                                   sizeof(raw), &got))) {
    PUNICODE_STRING dev_name = &((POBJECT_NAME_INFORMATION)raw)->Name;
    if (dev_name->Buffer && dev_name->Length) {
      ULONG chars = dev_name->Length / sizeof(WCHAR);
      if (chars >= RTL_NUMBER_OF(tmp) - 2u)
        chars = RTL_NUMBER_OF(tmp) - 3u;
      memcpy(tmp, dev_name->Buffer, chars * sizeof(WCHAR));
      tmp[chars] = L'_';
      tmp[chars + 1] = L'0';
      tmp[chars + 2] = 0;
      n = (int)(chars + 2);
    }
  }

  if (!n) {
    n = _snwprintf(tmp, RTL_NUMBER_OF(tmp), L"\\Device\\Wmi_%p_0",
                   device_object);
  }

  USHORT bytes = (USHORT)(n * sizeof(WCHAR));
  PWSTR buf = ExAllocatePool2(POOL_FLAG_PAGED, bytes + sizeof(WCHAR),
                              KI_TAG('W', 'm', 'i', 'N'));
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;

  memcpy(buf, tmp, bytes + sizeof(WCHAR));
  instance_name->Buffer = buf;
  instance_name->Length = bytes;
  instance_name->MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoWMISuggestInstanceName(PDEVICE_OBJECT physical_device_object,
                                        PUNICODE_STRING symbolic_link_name,
                                        BOOLEAN combine_names,
                                        PUNICODE_STRING suggested_instance_name)
{
  if (!suggested_instance_name)
    return STATUS_INVALID_PARAMETER;

  suggested_instance_name->Length = 0;
  suggested_instance_name->MaximumLength = 0;
  suggested_instance_name->Buffer = nullptr;

  if (!physical_device_object &&
      (!symbolic_link_name || !symbolic_link_name->Buffer ||
       !symbolic_link_name->Length)) {
    return STATUS_INVALID_PARAMETER_MIX;
  }

  UCHAR raw[512];
  ULONG got = 0;
  UNICODE_STRING pdo_name = {};
  if (physical_device_object &&
      NT_SUCCESS(ObQueryNameString(physical_device_object,
                                   (POBJECT_NAME_INFORMATION)raw,
                                   sizeof(raw), &got))) {
    pdo_name = ((POBJECT_NAME_INFORMATION)raw)->Name;
  }

  WCHAR fallback[64];
  if (physical_device_object && (!pdo_name.Buffer || !pdo_name.Length)) {
    int fn = _snwprintf(fallback, RTL_NUMBER_OF(fallback), L"\\Device\\Wmi_%p",
                        physical_device_object);
    pdo_name.Buffer = fallback;
    pdo_name.Length = (USHORT)(fn * sizeof(WCHAR));
    pdo_name.MaximumLength = (USHORT)((fn + 1) * sizeof(WCHAR));
  }

  BOOLEAN has_pdo = pdo_name.Buffer && pdo_name.Length;
  BOOLEAN has_sym = symbolic_link_name && symbolic_link_name->Buffer &&
                    symbolic_link_name->Length;

  ULONG total = 0;
  if (has_pdo && has_sym && combine_names)
    total = pdo_name.Length + sizeof(WCHAR) + symbolic_link_name->Length;
  else if (has_sym)
    total = symbolic_link_name->Length;
  else if (has_pdo)
    total = pdo_name.Length;

  if (!total || total > 0xFFF0u)
    return STATUS_INVALID_PARAMETER;

  PWSTR buf = ExAllocatePool2(POOL_FLAG_PAGED, total + sizeof(WCHAR),
                              KI_TAG('W', 'm', 'i', 'N'));
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;

  PUCHAR dst = (PUCHAR)buf;
  if (has_pdo && has_sym && combine_names) {
    memcpy(dst, pdo_name.Buffer, pdo_name.Length);
    dst += pdo_name.Length;
    *(PWCHAR)dst = L'_';
    dst += sizeof(WCHAR);
    memcpy(dst, symbolic_link_name->Buffer, symbolic_link_name->Length);
    dst += symbolic_link_name->Length;
  }
  else if (has_sym) {
    memcpy(dst, symbolic_link_name->Buffer, symbolic_link_name->Length);
    dst += symbolic_link_name->Length;
  }
  else {
    memcpy(dst, pdo_name.Buffer, pdo_name.Length);
    dst += pdo_name.Length;
  }
  *(PWCHAR)dst = 0;

  suggested_instance_name->Buffer = buf;
  suggested_instance_name->Length = (USHORT)total;
  suggested_instance_name->MaximumLength = (USHORT)(total + sizeof(WCHAR));
  return STATUS_SUCCESS;
}
