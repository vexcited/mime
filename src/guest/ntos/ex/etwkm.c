#include "../ntos.h"

#define ETWKM_TAG KI_TAG('E', 't', 'w', 'R')
#define ETWKM_SIGNATURE KI_TAG('E', 't', 'w', 'P')

#define EVENT_ENABLE_PROPERTY_ENABLE_KEYWORD_0 0x40

/* the record of an event in a buffer, as ex/etw.c writes those of user mode. */
#define EVENT_HEADER_SIZE 80
#define HEADER_TYPE_EVENT64 0xC013
#define EVENT_FLAG_EXTENDED_INFO 0x0001
#define EVENT_FLAG_STRING_ONLY 0x0004
#define EVENT_FLAG_PROCESSOR_INDEX 0x0200
#define EXT_RELATED_ACTIVITYID 1
#define ETW_MAX_EVENT_SIZE 0xFFFF

/* the activity ids of a thread in its teb, and in the 32-bit one of a wow64 thread. */
#define TEB_ACTIVITY_ID 0x1710
#define TEB32_ACTIVITY_ID 0xF50

#define EVENT_ACTIVITY_CTRL_GET_ID 1
#define EVENT_ACTIVITY_CTRL_SET_ID 2
#define EVENT_ACTIVITY_CTRL_CREATE_ID 3
#define EVENT_ACTIVITY_CTRL_GET_SET_ID 4
#define EVENT_ACTIVITY_CTRL_CREATE_SET_ID 5

/* ThreadFlags of the thread where windows has it, whose high 9 bits stop the apc of a stack walk. */
#define KTHREAD_THREAD_FLAGS 0x78
#define THREAD_FLAGS_STACK_WALK_SHIFT 23

/* the provider of the security audit, which only the kernel itself registers. */
static const GUID g_audit_provider = {0x54849625, 0x5478, 0x4994, {0xa5, 0xba, 0x3e, 0x3b, 0x03, 0x28, 0xc3, 0x0d}};

typedef void(NTAPI *ETW_CLASSIC_CALLBACK)(const GUID *guid, UCHAR control, PVOID enable_context, PVOID context);

/* TRACE_ENABLE_CONTEXT_EX, what the callback of a classic provider is given. */
typedef struct TRACE_ENABLE_CONTEXT_EX {
    USHORT LoggerId;
    UCHAR Level;
    UCHAR InternalFlag;
    ULONG EnableFlags;
    ULONG EnableFlagsHigh;
    ULONG Reserved;
} TRACE_ENABLE_CONTEXT_EX;

/* what a REGHANDLE of a kernel provider points at. */
typedef struct ETW_KM_REGISTRATION {
    ULONG Signature;
    BOOLEAN Classic;
    GUID Provider;
    PVOID Callback;
    PVOID Context;
    PVOID Registration;
    /* the enable of every session together, read without a lock as windows reads its guid entry. */
    volatile ULONG IsEnabled;
    volatile UCHAR Level;
    volatile ULONG Property;
    volatile ULONG64 Any, All;
    volatile USHORT Flags;
    PVOID Traits;
    BOOLEAN TrackBinary;
} ETW_KM_REGISTRATION;

#define KM_USE_DESCRIPTOR_TYPE 0x100

typedef struct ETW_KM_ENABLE {
    LIST_ENTRY Link;
    ETW_KM_REGISTRATION *Target;
    GUID Source;
    ULONG Control;
    USHORT Logger;
    UCHAR Level;
    ULONG64 Any, All;
} ETW_KM_ENABLE;

typedef struct ETW_KM_EVENT {
  LIST_ENTRY Link;
  USHORT Logger;
  BOOLEAN Direct;
  UCHAR Record[];
} ETW_KM_EVENT;

static KSPIN_LOCK g_enable_lock, g_event_lock;
static LIST_ENTRY g_enables = {&g_enables, &g_enables};
static LIST_ENTRY g_events = {&g_events, &g_events};
/* held while a callback runs, so that EtwUnregister returns once its provider's callback is done. */
static EX_PUSH_LOCK g_callback_lock;
static PKTHREAD volatile g_callback_thread;
static volatile LONG64 g_activity_seed, g_activity_count;

/* ------------------------------------------------------------------ enables */

/*
 * called by ex/etw.c under its lock with what the sessions enable the provider for now. the state EtwEventEnabled reads
 * changes at once, the callback runs once the lock is released, in order.
 */
void EtwpQueueKernelEnable(PVOID kernel, const GUID *source, ULONG control, USHORT logger, UCHAR level, ULONG property,
                           ULONG64 any, ULONG64 all)
{
    ETW_KM_REGISTRATION *km = kernel;
    if (control != 2) {
        km->Level = level;
        km->Property = property;
        km->Any = any;
        km->All = all;
        km->IsEnabled = control;
    }
    if (!km->Callback)
        return;
    ETW_KM_ENABLE *n = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*n), ETWKM_TAG);
    if (!n)
        return;
    n->Target = km;
    n->Source = *source;
    n->Control = control;
    n->Logger = logger;
    n->Level = level;
    n->Any = any;
    n->All = all;
    KIRQL irql;
    KeAcquireSpinLock(&g_enable_lock, &irql);
    InsertTailList(&g_enables, &n->Link);
    KeReleaseSpinLock(&g_enable_lock, irql);
}

static void call(ETW_KM_ENABLE *n)
{
    ETW_KM_REGISTRATION *km = n->Target;
    if (km->Classic) {
        TRACE_ENABLE_CONTEXT_EX context = {.LoggerId = n->Logger, .Level = n->Level, .EnableFlags = (ULONG)n->Any,
                                           .EnableFlagsHigh = (ULONG)(n->Any >> 32)};
        ((ETW_CLASSIC_CALLBACK)km->Callback)(&km->Provider, (UCHAR)n->Control, &context, km->Context);
        return;
    }
    ((PETWENABLECALLBACK)km->Callback)(&n->Source, n->Control, n->Level, n->Any, n->All, nullptr, km->Context);
}

/* runs the queued callbacks. a callback that registers or enables again finds its own enables run by this loop. */
void EtwpDeliverKernelEnables(void)
{
    if (IsListEmpty(&g_enables) || g_callback_thread == KiCurrentThread() || KeGetCurrentIrql() > APC_LEVEL)
        return;
    KeEnterCriticalRegion();
    ExfAcquirePushLockExclusive(&g_callback_lock);
    g_callback_thread = KiCurrentThread();
    for (;;) {
        KIRQL irql;
        KeAcquireSpinLock(&g_enable_lock, &irql);
        ETW_KM_ENABLE *n = IsListEmpty(&g_enables) ? nullptr
                                                   : CONTAINING_RECORD(RemoveHeadList(&g_enables), ETW_KM_ENABLE, Link);
        KeReleaseSpinLock(&g_enable_lock, irql);
        if (!n)
            break;
        call(n);
        ExFreePool(n);
    }
    g_callback_thread = nullptr;
    ExfReleasePushLockExclusive(&g_callback_lock);
    KeLeaveCriticalRegion();
}

/* ------------------------------------------------------------------ registration */

static ETW_KM_REGISTRATION *from_handle(REGHANDLE handle)
{
    ETW_KM_REGISTRATION *km = (ETW_KM_REGISTRATION *)(ULONG_PTR)handle;
    return km && km->Signature == ETWKM_SIGNATURE ? km : nullptr;
}

/* EtwpRegisterKMProvider: the handle is the caller's before the callback hears the sessions that enable it already. */
static NTSTATUS register_provider(const GUID *provider, BOOLEAN classic, PVOID callback, PVOID context,
                                  PREGHANDLE handle)
{
    *handle = 0;
    if (!memcmp(provider, &g_audit_provider, sizeof(GUID)))
        return STATUS_ACCESS_DENIED;
    if (!callback && context)
        return STATUS_INVALID_PARAMETER;
    ETW_KM_REGISTRATION *km = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*km), ETWKM_TAG);
    if (!km)
        return STATUS_INSUFFICIENT_RESOURCES;
    km->Signature = ETWKM_SIGNATURE;
    km->Classic = classic;
    km->Provider = *provider;
    km->Callback = callback;
    km->Context = context;
    *handle = (REGHANDLE)(ULONG_PTR)km;
    km->Registration = EtwpRegisterKernelProvider(provider, km);
    if (!km->Registration) {
        *handle = 0;
        ExFreePool(km);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI EtwRegister(const GUID *provider, PETWENABLECALLBACK callback, PVOID context, PREGHANDLE handle)
{
    return register_provider(provider, FALSE, (PVOID)callback, context, handle);
}

NTSTATUS NTAPI EtwRegisterClassicProvider(const GUID *provider, ULONG type, ETW_CLASSIC_CALLBACK callback,
                                          PVOID context, PREGHANDLE handle)
{
    (void)type;
    if (!callback)
        return STATUS_INVALID_PARAMETER;
    return register_provider(provider, TRUE, (PVOID)callback, context, handle);
}

NTSTATUS NTAPI EtwUnregister(REGHANDLE handle)
{
    if (!handle)
        return STATUS_INVALID_HANDLE;
    ETW_KM_REGISTRATION *km = from_handle(handle);
    if (!km)
        KeBugCheckEx(0x11D, 4, (ULONG_PTR)handle, 1, 0);
    EtwpUnregisterKernelProvider(km->Registration);
    KIRQL irql;
    KeAcquireSpinLock(&g_enable_lock, &irql);
    for (LIST_ENTRY *e = g_enables.Flink; e != &g_enables;) {
        ETW_KM_ENABLE *n = CONTAINING_RECORD(e, ETW_KM_ENABLE, Link);
        e = e->Flink;
        if (n->Target == km) {
            RemoveEntryList(&n->Link);
            ExFreePool(n);
        }
    }
    KeReleaseSpinLock(&g_enable_lock, irql);
    /* a callback of the provider another thread runs now ends before the registration goes. */
    if (g_callback_thread != KiCurrentThread()) {
        KeEnterCriticalRegion();
        ExfAcquirePushLockExclusive(&g_callback_lock);
        ExfReleasePushLockExclusive(&g_callback_lock);
        KeLeaveCriticalRegion();
    }
    km->Signature = 0;
    if (km->Traits)
        ExFreePool(km->Traits);
    ExFreePool(km);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ enabled */

/* EtwpLevelKeywordEnabled over the enable of every session. */
static BOOLEAN level_keyword_enabled(const ETW_KM_REGISTRATION *km, UCHAR level, ULONG64 keyword)
{
    if (!km->IsEnabled)
        return FALSE;
    UCHAR enabled_level = km->Level;
    if (level > enabled_level && enabled_level)
        return FALSE;
    if ((km->Property & EVENT_ENABLE_PROPERTY_ENABLE_KEYWORD_0) && !keyword)
        return TRUE;
    return (keyword & km->Any) && (keyword & km->All) == km->All;
}

BOOLEAN NTAPI EtwEventEnabled(REGHANDLE handle, PCEVENT_DESCRIPTOR descriptor)
{
    ETW_KM_REGISTRATION *km = (ETW_KM_REGISTRATION *)(ULONG_PTR)handle;
    return km && level_keyword_enabled(km, descriptor->Level, descriptor->Keyword);
}

BOOLEAN NTAPI EtwProviderEnabled(REGHANDLE handle, UCHAR level, ULONGLONG keyword)
{
    ETW_KM_REGISTRATION *km = (ETW_KM_REGISTRATION *)(ULONG_PTR)handle;
    return km && level_keyword_enabled(km, level, keyword);
}

/* ------------------------------------------------------------------ writing */

static void put16(UCHAR *p, ULONG at, USHORT v)
{
    memcpy(p + at, &v, sizeof(v));
}

static void put32(UCHAR *p, ULONG at, ULONG v)
{
    memcpy(p + at, &v, sizeof(v));
}

static void put64(UCHAR *p, ULONG at, ULONG64 v)
{
    memcpy(p + at, &v, sizeof(v));
}

/*
 * the sessions take the event under the lock of ex/etw.c, a guarded mutex. above APC_LEVEL the record waits for the
 * logger thread; above DISPATCH_LEVEL there is no pool to keep it in and it is lost.
 */
static NTSTATUS route(UCHAR *record)
{
    KIRQL irql = KeGetCurrentIrql();
    if (irql <= APC_LEVEL) {
        EtwpLogKernelEvent(record);
        ExFreePool(CONTAINING_RECORD(record, ETW_KM_EVENT, Record));
        return STATUS_SUCCESS;
    }
    if (irql > DISPATCH_LEVEL) {
        ExFreePool(CONTAINING_RECORD(record, ETW_KM_EVENT, Record));
        return STATUS_NO_MEMORY;
    }
    ETW_KM_EVENT *event = CONTAINING_RECORD(record, ETW_KM_EVENT, Record);
    KeAcquireSpinLockAtDpcLevel(&g_event_lock);
    InsertTailList(&g_events, &event->Link);
    KeReleaseSpinLockFromDpcLevel(&g_event_lock);
    EtwpWakeLogger();
    return STATUS_SUCCESS;
}

/* the logger thread logs the events written above APC_LEVEL. */
void EtwpDrainKernelEvents(void)
{
    for (;;) {
        KIRQL irql;
        KeAcquireSpinLock(&g_event_lock, &irql);
        ETW_KM_EVENT *event = IsListEmpty(&g_events) ? nullptr
                                                     : CONTAINING_RECORD(RemoveHeadList(&g_events), ETW_KM_EVENT, Link);
        KeReleaseSpinLock(&g_event_lock, irql);
        if (!event)
            return;
        if (event->Direct)
          EtwpLogSessionEvent(event->Logger, event->Record);
        else
          EtwpLogKernelEvent(event->Record);
        ExFreePool(event);
    }
}

/* formats a WPP trace message as an EVENT_HEADER record and routes it to the target logger session. */
NTSTATUS EtwpWriteTraceMessage(USHORT logger, const GUID *guid, USHORT number, const UCHAR *payload, ULONG payload_len)
{
    ULONG total = EVENT_HEADER_SIZE + payload_len;
    if (total > ETW_MAX_EVENT_SIZE)
        return STATUS_INTEGER_OVERFLOW;
    ETW_KM_EVENT *event = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ETW_KM_EVENT) + total, ETWKM_TAG);
    if (!event)
        return STATUS_NO_MEMORY;
    event->Logger = logger;
    event->Direct = TRUE;
    UCHAR *record = event->Record;
    memset(record, 0, EVENT_HEADER_SIZE);
    put16(record, 0, (USHORT)total);
    put16(record, 2, HEADER_TYPE_EVENT64);
    put16(record, 4, EVENT_FLAG_PROCESSOR_INDEX);
    put32(record, 8, (ULONG)(ULONG_PTR)PsGetCurrentThreadId());
    put32(record, 12, (ULONG)(ULONG_PTR)PsGetCurrentProcessId());
    put64(record, 16, (ULONG64)KeQueryPerformanceCounter(nullptr).QuadPart);
    if (guid)
        memcpy(record + 24, guid, sizeof(GUID));
    put16(record, 40, number);
    if (payload_len && payload)
        memcpy(record + EVENT_HEADER_SIZE, payload, payload_len);
    KIRQL irql = KeGetCurrentIrql();
    if (irql <= APC_LEVEL) {
        NTSTATUS status = EtwpLogSessionEvent(logger, record);
        ExFreePool(event);
        return status;
    }
    if (irql > DISPATCH_LEVEL) {
        ExFreePool(event);
        return STATUS_NO_MEMORY;
    }
    if (!EtwpHasSession(logger)) {
        ExFreePool(event);
        return STATUS_INVALID_HANDLE;
    }
    KeAcquireSpinLockAtDpcLevel(&g_event_lock);
    InsertTailList(&g_events, &event->Link);
    KeReleaseSpinLockFromDpcLevel(&g_event_lock);
    EtwpWakeLogger();
    return STATUS_SUCCESS;
}

/*
 * EtwpEventWriteFull for a provider of the kernel: an EVENT_HEADER of the current thread, a related activity as an
 * extended item, then the data the descriptors point at in kernel memory.
 */
static NTSTATUS write_event(ETW_KM_REGISTRATION *km, PCEVENT_DESCRIPTOR descriptor, USHORT flags,
                            const GUID *activity, const GUID *related, ULONG count, const EVENT_DATA_DESCRIPTOR *data)
{
    ULONG header = EVENT_HEADER_SIZE + (related ? 8 + sizeof(GUID) : 0);
    ULONG total = header;
    for (ULONG i = 0; i < count; i++) {
        total += data[i].Size;
        if (total > ETW_MAX_EVENT_SIZE)
            return STATUS_INTEGER_OVERFLOW;
    }
    ETW_KM_EVENT *event = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ETW_KM_EVENT) + total, ETWKM_TAG);
    if (!event)
        return STATUS_NO_MEMORY;
    event->Logger = 0;
    event->Direct = FALSE;
    UCHAR *record = event->Record;
    memset(record, 0, header);
    put16(record, 0, (USHORT)total);
    put16(record, 2, HEADER_TYPE_EVENT64);
    put16(record, 4, EVENT_FLAG_PROCESSOR_INDEX | flags | (related ? EVENT_FLAG_EXTENDED_INFO : 0));
    put32(record, 8, (ULONG)(ULONG_PTR)PsGetCurrentThreadId());
    put32(record, 12, (ULONG)(ULONG_PTR)PsGetCurrentProcessId());
    put64(record, 16, (ULONG64)KeQueryPerformanceCounter(nullptr).QuadPart);
    memcpy(record + 24, &km->Provider, sizeof(GUID));
    memcpy(record + 40, descriptor, sizeof(EVENT_DESCRIPTOR));
    if (activity)
        memcpy(record + 64, activity, sizeof(GUID));
    if (related) {
        put16(record, EVENT_HEADER_SIZE, 8 + sizeof(GUID));
        put16(record, EVENT_HEADER_SIZE + 2, EXT_RELATED_ACTIVITYID);
        put16(record, EVENT_HEADER_SIZE + 6, sizeof(GUID));
        memcpy(record + EVENT_HEADER_SIZE + 8, related, sizeof(GUID));
    }
    ULONG at = header;
    for (ULONG i = 0; i < count; i++) {
        if (data[i].Size)
            memcpy(record + at, (const void *)(ULONG_PTR)data[i].Ptr, data[i].Size);
        at += data[i].Size;
    }
    return route(record);
}

/* the filter of sessions to leave out applies to the bits of windows' enable masks, which mime does not keep. */
NTSTATUS NTAPI EtwWriteEx(REGHANDLE handle, PCEVENT_DESCRIPTOR descriptor, ULONG64 filter, ULONG flags,
                          const GUID *activity, const GUID *related, ULONG count, PEVENT_DATA_DESCRIPTOR data)
{
    (void)filter, (void)flags;
    ETW_KM_REGISTRATION *km = (ETW_KM_REGISTRATION *)(ULONG_PTR)handle;
    if (!km)
        return STATUS_INVALID_HANDLE;
    if (!level_keyword_enabled(km, descriptor->Level, descriptor->Keyword))
        return STATUS_SUCCESS;
    return write_event(km, descriptor, 0, activity, related, count, data);
}

NTSTATUS NTAPI EtwWrite(REGHANDLE handle, PCEVENT_DESCRIPTOR descriptor, const GUID *activity, ULONG count,
                        PEVENT_DATA_DESCRIPTOR data)
{
    return EtwWriteEx(handle, descriptor, 0, 0, activity, nullptr, count, data);
}

NTSTATUS NTAPI EtwWriteTransfer(REGHANDLE handle, PCEVENT_DESCRIPTOR descriptor, const GUID *activity,
                                const GUID *related, ULONG count, PEVENT_DATA_DESCRIPTOR data)
{
    return EtwWriteEx(handle, descriptor, 0, 0, activity, related, count, data);
}

/* an event of descriptor 0 at the level and keyword, whose one datum is the string with its terminator. */
NTSTATUS NTAPI EtwWriteString(REGHANDLE handle, UCHAR level, ULONGLONG keyword, const GUID *activity, PCWSTR string)
{
    ETW_KM_REGISTRATION *km = (ETW_KM_REGISTRATION *)(ULONG_PTR)handle;
    if (!km)
        return STATUS_INVALID_HANDLE;
    if (!level_keyword_enabled(km, level, keyword))
        return STATUS_SUCCESS;
    EVENT_DESCRIPTOR descriptor = {.Level = level, .Keyword = keyword};
    EVENT_DATA_DESCRIPTOR datum = {.Ptr = (ULONG64)(ULONG_PTR)string, .Size = (ULONG)(wcslen(string) + 1) * sizeof(WCHAR)};
    return write_event(km, &descriptor, EVENT_FLAG_STRING_ONLY, activity, nullptr, 1, &datum);
}

/* ------------------------------------------------------------------ information */

/*
 * the traits of a provider, a size then its name and groups, are kept for the events it writes; whether the type of
 * a data descriptor says what it holds is a flag of the registration.
 */
NTSTATUS NTAPI EtwSetInformation(REGHANDLE handle, EVENT_INFO_CLASS klass, PVOID information, ULONG length)
{
    ETW_KM_REGISTRATION *km = (ETW_KM_REGISTRATION *)(ULONG_PTR)handle;
    if (!km)
        return STATUS_INVALID_HANDLE;
    switch ((ULONG)klass) {
    case EventProviderSetTraits: {
        if (!information || length - 3 > 0x7FFC)
            return STATUS_INVALID_PARAMETER;
        PVOID traits = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, ETWKM_TAG);
        if (!traits)
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(traits, information, length);
        PVOID old = __atomic_exchange_n(&km->Traits, traits, __ATOMIC_ACQ_REL);
        if (old)
            ExFreePool(old);
        return STATUS_SUCCESS;
    }
    case EventProviderUseDescriptorType:
        if (!information || length != 1 || *(UCHAR *)information > 1)
            return STATUS_INVALID_PARAMETER;
        if (*(UCHAR *)information)
            __atomic_fetch_or(&km->Flags, KM_USE_DESCRIPTOR_TYPE, __ATOMIC_RELAXED);
        else
            __atomic_fetch_and(&km->Flags, (USHORT)~KM_USE_DESCRIPTOR_TYPE, __ATOMIC_RELAXED);
        return STATUS_SUCCESS;
    case EventProviderBinaryTrackInfo:
    case 4:
        if (information || length)
            return STATUS_INVALID_PARAMETER;
        km->TrackBinary = TRUE;
        return STATUS_SUCCESS;
    default:
        return STATUS_INVALID_DEVICE_REQUEST;
    }
}

/* ------------------------------------------------------------------ activities */

void EtwpCreateActivityId(GUID *id) {
  if (!g_activity_seed) {
    LARGE_INTEGER now;
    KeQuerySystemTime(&now);
    LONG64 seed = (LONG64)((ULONG64)now.QuadPart ^
                           ((ULONG64)KeQueryPerformanceCounter(nullptr)
                                .QuadPart << 17));
    __atomic_compare_exchange_n(&g_activity_seed, &(LONG64){0}, seed | 1,
                                FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
  }
  LONG64 seed = g_activity_seed;
  LONG64 count = __atomic_add_fetch(&g_activity_count, 1, __ATOMIC_ACQ_REL);
  memcpy(id, &seed, 8);
  memcpy(id->Data4, &count, 8);
}

static void create_activity(GUID *id) {
  EtwpCreateActivityId(id);
}

/*
 * the activity id of the calling thread, in its teb, or the 32-bit one of a wow64 thread. a system thread and one
 * attached to another process have none to give.
 */
NTSTATUS NTAPI EtwActivityIdControl(ULONG code, GUID *id)
{
    if (code == EVENT_ACTIVITY_CTRL_CREATE_ID) {
        create_activity(id);
        return STATUS_SUCCESS;
    }
    PKTHREAD t = KiCurrentThread();
    if (!t->Teb || t->ApcStateProcess != t->Process)
        return STATUS_NOT_SUPPORTED;
    GUID *slot = PspIsWow64Process((PEPROCESS)t->Process) && t->Teb32
                     ? (GUID *)((PUCHAR)t->Teb32 + TEB32_ACTIVITY_ID)
                     : (GUID *)((PUCHAR)t->Teb + TEB_ACTIVITY_ID);
    GUID current, next;
    NTSTATUS status = KiCopyFromUser(&current, slot, sizeof(current));
    if (!NT_SUCCESS(status))
        return status;
    switch (code) {
    case EVENT_ACTIVITY_CTRL_GET_ID:
        *id = current;
        return STATUS_SUCCESS;
    case EVENT_ACTIVITY_CTRL_SET_ID:
        return KiCopyToUser(slot, id, sizeof(GUID));
    case EVENT_ACTIVITY_CTRL_GET_SET_ID:
        status = KiCopyToUser(slot, id, sizeof(GUID));
        if (NT_SUCCESS(status))
            *id = current;
        return status;
    case EVENT_ACTIVITY_CTRL_CREATE_SET_ID:
        *id = current;
        create_activity(&next);
        return KiCopyToUser(slot, &next, sizeof(GUID));
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

/* ------------------------------------------------------------------ stack walks */

/* sets the bits that stop the apc of a stack walk on the thread and returns those it had. */
ULONG NTAPI EtwpDisableStackWalkApc(void)
{
    volatile LONG *flags = (volatile LONG *)((PUCHAR)KiCurrentThread() + KTHREAD_THREAD_FLAGS);
    ULONG old = (ULONG)__atomic_fetch_or(flags, (LONG)0xFF800000, __ATOMIC_ACQ_REL);
    return old >> THREAD_FLAGS_STACK_WALK_SHIFT;
}

void NTAPI EtwpReenableStackWalkApc(ULONG previous)
{
    volatile LONG *flags = (volatile LONG *)((PUCHAR)KiCurrentThread() + KTHREAD_THREAD_FLAGS);
    __atomic_fetch_and(flags, (LONG)((previous << THREAD_FLAGS_STACK_WALK_SHIFT) | 0x7FFFFF), __ATOMIC_ACQ_REL);
}

NTSTATUS NTAPI EtwWriteStartScenario(REGHANDLE handle,
                                     PCEVENT_DESCRIPTOR descriptor,
                                     PGUID activity_id, ULONG count,
                                     PEVENT_DATA_DESCRIPTOR data)
{
  if (!descriptor)
    return STATUS_INVALID_PARAMETER;
  if (activity_id) {
    BOOLEAN zero = TRUE;
    const ULONG *w = (const ULONG *)activity_id;
    for (ULONG i = 0; i < 4u; i++) {
      if (w[i])
        zero = FALSE;
    }
    if (zero)
      create_activity(activity_id);
  }
  return EtwWriteEx(handle, descriptor, 0, 0, activity_id, nullptr, count,
                    data);
}

NTSTATUS NTAPI EtwWriteEndScenario(REGHANDLE handle,
                                   PCEVENT_DESCRIPTOR descriptor,
                                   PGUID activity_id, ULONG count,
                                   PEVENT_DATA_DESCRIPTOR data)
{
  if (!descriptor)
    return STATUS_INVALID_PARAMETER;
  return EtwWriteEx(handle, descriptor, 0, 0, activity_id, nullptr, count,
                    data);
}
