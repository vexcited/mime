#include "../ntos.h"
#include "../se/se.h"

#define ETW_START_LOGGER 1
#define ETW_STOP_LOGGER 2
#define ETW_QUERY_LOGGER 3
#define ETW_UPDATE_LOGGER 4
#define ETW_FLUSH_LOGGER 5
#define ETW_REALTIME_CONNECT 11
#define ETW_REALTIME_DISCONNECT 14
#define ETW_REGISTER_PROVIDER 15
#define ETW_RECEIVE_NOTIFICATION 16
#define ETW_SEND_DATA_BLOCK 17
#define ETW_TRACE_GUID_LIST 21
#define ETW_TRACE_GUID_INFO 22
#define ETW_ENUMERATE_TRACE_GUIDS 23
#define ETW_REFERENCE_TIME 25
#define ETW_SET_NOTIFICATION_EVENT 27
#define ETW_MAX_LOGGERS_CODE 42
#define ETW_USED_PROCESSOR_COUNT 44
#define ETW_WOW64_CALLER 0x80000000u
#define ETW_REGISTRATION_SIZE 160
#define ETW_REGISTRATION_HANDLE 24
#define ETW_REGISTRATION_ALL_ACCESS 0x0804
#define ETW_CONSUMER_ALL_ACCESS 0x0400

/* a provider of an enable that does not ignore keyword 0 is told keyword 0 is enabled, ntdll tests that bit. */
#define EVENT_ENABLE_PROPERTY_IGNORE_KEYWORD_0 0x10
#define EVENT_ENABLE_PROPERTY_ENABLE_KEYWORD_0 0x40

#define STATUS_WMI_INSTANCE_NOT_FOUND_ ((NTSTATUS)0xC0000296L)
#define STATUS_WMI_GUID_NOT_FOUND_ ((NTSTATUS)0xC0000295L)

/* the logger ids windows hands out start at 4, the ones below are the kernel's own. */
#define ETW_MAX_LOGGERS 64
/* the private loggers of processes take ids past those QueryAllTraces walks, so it lists none of them. */
#define ETW_SESSION_SLOTS 128
#define ETW_FIRST_LOGGER 4

/* WMI_LOGGER_INFORMATION, as sechost builds it for the start, stop and query of a session. */
#define LI_SIZE 0xB0
#define LI_HANDLE 0x08
#define LI_GUID 0x18
#define LI_CLIENT_CONTEXT 0x28
#define LI_FLAGS 0x2C
#define LI_BUFFER_SIZE 0x30
#define LI_MIN_BUFFERS 0x34
#define LI_MAX_BUFFERS 0x38
#define LI_MAX_FILE_SIZE 0x3C
#define LI_MODE 0x40
#define LI_FLUSH_TIMER 0x44
#define LI_ENABLE_FLAGS 0x48
#define LI_AGE_LIMIT 0x4C
#define LI_NUMBER_OF_BUFFERS 0x60
#define LI_FREE_BUFFERS 0x64
#define LI_EVENTS_LOST 0x68
#define LI_BUFFERS_WRITTEN 0x6C
#define LI_LOG_BUFFERS_LOST 0x70
#define LI_REALTIME_LOST 0x74
#define LI_THREAD_ID 0x78
#define LI_LOG_FILE_NAME 0x80
#define LI_LOGGER_NAME 0x90
#define LI_CONSUMER_COUNT 0xA0

#define MODE_FILE_SEQUENTIAL 0x1
#define MODE_FILE_CIRCULAR 0x2
#define MODE_FILE_APPEND 0x4
#define MODE_FILE_NEWFILE 0x8
#define MODE_BUFFERING 0x400
#define MODE_PRIVATE_LOGGER 0x800
#define MODE_REAL_TIME 0x100
#define MODE_PERSIST_ON_HYBRID_SHUTDOWN 0x800000

/* the notification packet of an enable, ETWP_NOTIFICATION_HEADER and TRACE_ENABLE_INFO after it. */
#define NP_TYPE 0
#define NP_SIZE 4
#define NP_REPLY_REQUESTED 12
#define NP_NOTIFYEE_COUNT 20
#define NP_REG_INDEX 24
#define NP_TARGET_PID 32
#define NP_SOURCE_PID 36
#define NP_DESTINATION 40
#define NP_SOURCE 56
#define NP_IS_ENABLED 72
#define NP_LEVEL 76
#define NP_LOGGER 78
#define NP_PROPERTY 80
#define NP_ANY 88
#define NP_ALL 96
#define NP_FILTER_COUNT 116
#define NP_FILTERS 120
#define NP_ENABLE_SIZE 0x78
#define NP_HEADER_SIZE 0x48
#define NOTIFICATION_ENABLE 3

#define EVENT_FILTER_TYPE_PID 0x80000004u
#define EVENT_FILTER_TYPE_EXECUTABLE_NAME 0x80000008u
#define EVENT_FILTER_TYPE_PACKAGE_ID 0x80000010u
#define EVENT_FILTER_TYPE_PACKAGE_APP_ID 0x80000020u
#define EVENT_FILTER_TYPE_EVENT_ID 0x80000200u
#define EVENT_FILTER_TYPE_STACKWALK 0x80001000u
#define ETW_MAX_PIDS 8
#define ETW_MAX_EVENT_IDS 64
#define ETW_IMAGE_CHARS 64

/* the block of NtTraceEvent for EventWrite, read from ntdll and ntoskrnl 26300. */
#define TE_PROPERTY 6
#define TE_DESCRIPTOR 40
#define TE_LEVEL 44
#define TE_KEYWORD 48
#define TE_ACTIVITY 64
#define TE_HAS_RELATED 80
#define TE_DATA_COUNT 84
#define TE_DATA 88
#define TE_RELATED 96
#define TE_SIZE 0x78
#define TE_TYPE_EVENT 0x300
#define TE_TYPE_EVENT_NO_REGISTRATION 0x700
#define ETW_MAX_DATA_DESCRIPTORS 128

/* the record of an event in a buffer: an EVENT_HEADER whose second word is the header type with the marker flags. */
#define EVENT_HEADER_SIZE 80
#define HEADER_TYPE_EVENT64 0xC013
#define HEADER_TYPE_EVENT32 0xC012
#define EVENT_FLAG_EXTENDED_INFO 0x0001
#define EVENT_FLAG_PROCESSOR_INDEX 0x0200
#define EXT_RELATED_ACTIVITYID 1

/* WMI_BUFFER_HEADER, 72 bytes, then the records 8 aligned. */
#define BUFFER_HEADER_SIZE 72
#define BH_SIZE 0
#define BH_SAVED_OFFSET 4
#define BH_CURRENT_OFFSET 8
#define BH_TIMESTAMP 16
#define BH_SEQUENCE 24
#define BH_LINK 32
#define BH_LOGGER 42
#define BH_OFFSET 48
#define BH_FLAG 52
#define BH_TYPE 54

/* the block of a real-time connect, 96 bytes in and out. */
#define RC_SIZE 96
#define RC_LOGGER 0
#define RC_SPACE_SIZE 4
#define RC_SPACE 8
#define RC_BITMAP 16
#define RC_DISCONNECT 24
#define RC_DATA 32
#define RC_LIST 40
#define RC_COUNT 48
#define RC_EVENTS_LOST 56
#define RC_BUFFERS_LOST 64
#define RC_HANDLE 72
#define RC_START_TIME 80
#define RC_START_QPC 88

#define ETW_TAG KI_TAG('E', 't', 'w', 'K')

typedef struct ETW_ENABLE {
    LIST_ENTRY Link;
    USHORT Logger;
    UCHAR Level;
    ULONG Property;
    ULONG64 Any, All;
    ULONG PidCount;
    ULONG Pids[ETW_MAX_PIDS];
    /* the executables a session names, separated by semicolons; a package names none of mime's processes. */
    WCHAR Executables[256];
    BOOLEAN Packages;
    /* the events a session takes or leaves, which the kernel sorts and the provider is never told. */
    BOOLEAN IdFilter, IdIn;
    USHORT IdCount;
    USHORT Ids[ETW_MAX_EVENT_IDS];
} ETW_ENABLE;

typedef struct ETW_GUID_ENTRY {
    LIST_ENTRY Link;
    GUID Guid;
    LIST_ENTRY Registrations;
    LIST_ENTRY Enables;
} ETW_GUID_ENTRY;

typedef struct ETW_REGISTRATION {
    GUID Provider;
    ULONG Kind;
    ULONG64 Callback;
    USHORT Index;
    BOOLEAN Wow64;
    HANDLE ProcessId;
    WCHAR Image[ETW_IMAGE_CHARS];
    ETW_GUID_ENTRY *Guid;
    LIST_ENTRY GuidLink;
    PVOID Kernel; /* the registration of EtwRegister this one stands for, see etwkm.c. */
} ETW_REGISTRATION;

typedef struct ETW_NOTIFICATION {
    LIST_ENTRY Link;
    ETW_REGISTRATION *Target;
    BOOLEAN Wow64;
    ULONG Size;
    UCHAR Data[NP_ENABLE_SIZE];
} ETW_NOTIFICATION;

/* what the kernel keeps of a process for its providers: the event of its notification thread and what waits for it. */
typedef struct ETW_PROCESS {
    LIST_ENTRY Link;
    HANDLE ProcessId;
    PKEVENT Event;
    LIST_ENTRY Queue;
} ETW_PROCESS;

typedef struct ETW_BUFFER {
    LIST_ENTRY Link;
    ULONG Offset;
    ULONG64 First; /* when its first event came, which its age counts from. */
    UCHAR Data[];
} ETW_BUFFER;

typedef struct ETW_SESSION {
    USHORT Id;
    BOOLEAN Stopping;
    USHORT NameLength;
    WCHAR Name[256];
    GUID Guid;
    ULONG BufferKb, MinimumBuffers, MaximumBuffers, MaximumFileSize, FlushTimer, LogFileMode, EnableFlags, ClientContext;
    LONG AgeLimit;
    ULONG EventsLost, BuffersWritten, RealTimeBuffersLost;
    ULONG64 Sequence;
    ETW_BUFFER *Current;
    LIST_ENTRY Ready;
    ULONG ReadyCount;
    LIST_ENTRY Consumers;
    ULONG ConsumerCount;
    ULONG64 LastFlush;
    /* a session that logs to a file: its handle, where the next buffer goes, and the buffers it holds. */
    HANDLE File;
    ULONG64 FileOffset, StartTime, StartQpc;
    ULONG FileBuffers;
    HANDLE StarterThread, StarterProcess;
    BOOLEAN Wow64; /* started by a 32-bit program: its file has the layouts of 32 bits. */
    USHORT FileNameLength;
    WCHAR FileName[260];
    /* the file written now: the name, with the number of a renewed file for its %d. */
    USHORT FilePathLength;
    WCHAR FilePath[270];
    ULONG FileNumber;
    BOOLEAN SwitchPending;
    /* a file appended to keeps the mode, clock, size and start of the session that made it. */
    BOOLEAN Appended;
    ULONG HeaderMode, HeaderClock, HeaderMax;
    ULONG64 HeaderStart;
} ETW_SESSION;

typedef struct ETW_CONSUMER {
    LIST_ENTRY Link;
    ETW_SESSION *Session;
    PEPROCESS Process;
    HANDLE ProcessHandle;
    BOOLEAN Wow64;
    PKEVENT Disconnect, Data;
    ULONG64 Space, Bitmap, List, Count, EventsLost, BuffersLost;
    ULONG SpaceSize;
} ETW_CONSUMER;

static POBJECT_TYPE g_registration_type, g_consumer_type;
static KGUARDED_MUTEX g_lock;
static LIST_ENTRY g_guids, g_processes;
static ETW_SESSION *g_sessions[ETW_SESSION_SLOTS];
static KEVENT g_wake;
static HANDLE g_logger_thread;

static void lock(void)
{
    KeAcquireGuardedMutex(&g_lock);
}

/* the enable callbacks of kernel providers queued under the lock run once it is released. */
static void unlock(void)
{
    KeReleaseGuardedMutex(&g_lock);
    EtwpDeliverKernelEnables();
}

static ULONG64 qpc(void)
{
    return (ULONG64)KeQueryPerformanceCounter(nullptr).QuadPart;
}

static ULONG64 frequency(void)
{
    LARGE_INTEGER f;
    KeQueryPerformanceCounter(&f);
    return (ULONG64)f.QuadPart;
}

static ULONG get32(const UCHAR *p, ULONG at)
{
    ULONG v;
    memcpy(&v, p + at, sizeof(v));
    return v;
}

static ULONG64 get64(const UCHAR *p, ULONG at)
{
    ULONG64 v;
    memcpy(&v, p + at, sizeof(v));
    return v;
}

static USHORT get16(const UCHAR *p, ULONG at)
{
    USHORT v;
    memcpy(&v, p + at, sizeof(v));
    return v;
}

static ULONG smaller(ULONG a, ULONG b)
{
    return a < b ? a : b;
}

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

/* ------------------------------------------------------------------ access */

/*
 * the default security of the trace control guids: the system, the services, the administrators and the performance
 * log users control sessions and enable providers. a program of a filtered token gets access denied, as on windows.
 */
static BOOLEAN control_allowed(void)
{
    static const UCHAR local_service[12] = {1, 1, 0, 0, 0, 0, 0, 5, 19, 0, 0, 0};
    static const UCHAR network_service[12] = {1, 1, 0, 0, 0, 0, 0, 5, 20, 0, 0, 0};
    static const UCHAR performance_log_users[16] = {1, 2, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0, 0x2F, 0x02, 0, 0};
    if (KeGetPreviousMode() == KernelMode)
        return TRUE;
    PTOKEN t = SepReferenceEffectiveToken(PsCurrentThread());
    if (!t)
        return FALSE;
    BOOLEAN allowed = FALSE;
    ExAcquireFastMutex(&SeLock);
    for (ULONG i = 0; i < t->GroupCount && !allowed; i++) {
        const SEP_GROUP *g = &t->Groups[i];
        if (i && (!(g->Attributes & SE_GROUP_ENABLED) || (g->Attributes & SE_GROUP_USE_FOR_DENY_ONLY)))
            continue;
        allowed = SepSidEqual(g->Sid, SeSidSystem) || SepSidEqual(g->Sid, local_service) ||
                  SepSidEqual(g->Sid, network_service) || SepSidEqual(g->Sid, SeSidAdministrators) ||
                  SepSidEqual(g->Sid, performance_log_users);
    }
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(t);
    return allowed;
}

/* ------------------------------------------------------------------ providers */

/* the bucket of the 64 windows hashes a provider into, which its lists walk in order. */
static ULONG guid_bucket(const GUID *guid)
{
    const ULONG *d = (const ULONG *)guid;
    return (d[0] ^ d[1] ^ d[2] ^ d[3]) & 0x3F;
}

static ETW_GUID_ENTRY *find_guid(const GUID *guid, BOOLEAN create)
{
    for (LIST_ENTRY *e = g_guids.Flink; e != &g_guids; e = e->Flink) {
        ETW_GUID_ENTRY *g = CONTAINING_RECORD(e, ETW_GUID_ENTRY, Link);
        if (!memcmp(&g->Guid, guid, sizeof(GUID)))
            return g;
    }
    if (!create)
        return nullptr;
    ETW_GUID_ENTRY *g = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*g), ETW_TAG);
    if (!g)
        return nullptr;
    g->Guid = *guid;
    InitializeListHead(&g->Registrations);
    InitializeListHead(&g->Enables);
    /* the newest of a bucket comes first in it, as EtwpAddGuidEntry puts it at the head. */
    LIST_ENTRY *at = g_guids.Flink;
    while (at != &g_guids && guid_bucket(&CONTAINING_RECORD(at, ETW_GUID_ENTRY, Link)->Guid) < guid_bucket(guid))
        at = at->Flink;
    InsertTailList(at, &g->Link);
    return g;
}

static void drop_guid_if_unused(ETW_GUID_ENTRY *g)
{
    if (g && IsListEmpty(&g->Registrations) && IsListEmpty(&g->Enables)) {
        RemoveEntryList(&g->Link);
        ExFreePool(g);
    }
}

static WCHAR fold(WCHAR c)
{
    return c >= 'a' && c <= 'z' ? c - 32 : c;
}

/* whether the semicolon separated list holds the name, compared without case. */
static BOOLEAN names_hold(const WCHAR *list, const WCHAR *name)
{
    for (const WCHAR *at = list; *at;) {
        const WCHAR *end = at;
        while (*end && *end != ';')
            end++;
        ULONG k = 0;
        while (at + k < end && name[k] && fold(at[k]) == fold(name[k]))
            k++;
        if (at + k == end && !name[k])
            return TRUE;
        at = *end ? end + 1 : end;
    }
    return FALSE;
}

/* the scope of an enable: its processes, its executables and its packages, all of them when it names none. */
static ETW_SESSION *session_by_id(ULONG id);

static BOOLEAN enable_covers(const ETW_ENABLE *e, const ETW_REGISTRATION *r)
{
    /* a private logger hears the providers of the process that started it alone. */
    ETW_SESSION *session = session_by_id(e->Logger);
    if (session && (session->LogFileMode & MODE_PRIVATE_LOGGER) && session->StarterProcess != r->ProcessId)
        return FALSE;
    /* the filters of processes do not apply to a provider of the kernel, which every other session hears. */
    if (r->Kernel)
        return TRUE;
    if (e->Packages)
        return FALSE;
    if (e->Executables[0] && !names_hold(e->Executables, r->Image))
        return FALSE;
    if (!e->PidCount)
        return TRUE;
    for (ULONG i = 0; i < e->PidCount; i++)
        if (e->Pids[i] == (ULONG)(ULONG_PTR)r->ProcessId)
            return TRUE;
    return FALSE;
}

/*
 * the enable packet a registration of a process gets: the sessions that enable the provider there, together. a level
 * of 0 lets every level through and so wins, the keywords any of them asks for add up and the ones all ask for meet.
 */
static BOOLEAN build_enable_packet(ETW_REGISTRATION *r, USHORT logger, ULONG control, const GUID *source, UCHAR *packet)
{
    memset(packet, 0, NP_ENABLE_SIZE);
    put32(packet, NP_TYPE, NOTIFICATION_ENABLE);
    put32(packet, NP_SIZE, NP_ENABLE_SIZE);
    put32(packet, NP_NOTIFYEE_COUNT, 1);
    put32(packet, NP_REG_INDEX, r->Index);
    put32(packet, NP_TARGET_PID, (ULONG)(ULONG_PTR)r->ProcessId);
    put32(packet, NP_SOURCE_PID, (ULONG)(ULONG_PTR)PsGetCurrentProcessId());
    memcpy(packet + NP_DESTINATION, &r->Provider, sizeof(GUID));
    if (source)
        memcpy(packet + NP_SOURCE, source, sizeof(GUID));
    BOOLEAN enabled = FALSE, all_set = FALSE;
    UCHAR level = 0;
    ULONG property = 0;
    ULONG64 any = 0, all = 0;
    for (LIST_ENTRY *e = r->Guid->Enables.Flink; e != &r->Guid->Enables; e = e->Flink) {
        ETW_ENABLE *en = CONTAINING_RECORD(e, ETW_ENABLE, Link);
        if (!enable_covers(en, r))
            continue;
        level = !enabled ? en->Level : (!level || !en->Level ? 0 : (en->Level > level ? en->Level : level));
        enabled = TRUE;
        property |= en->Property;
        if (!(en->Property & EVENT_ENABLE_PROPERTY_IGNORE_KEYWORD_0))
            property |= EVENT_ENABLE_PROPERTY_ENABLE_KEYWORD_0;
        any |= en->Any;
        all = all_set ? all & en->All : en->All;
        all_set = TRUE;
        if (!logger)
            logger = en->Logger;
    }
    put32(packet, NP_IS_ENABLED, control == 2 ? 2 : enabled);
    packet[NP_LEVEL] = level;
    put16(packet, NP_LOGGER, logger);
    put32(packet, NP_PROPERTY, property);
    put64(packet, NP_ANY, any);
    put64(packet, NP_ALL, all);
    return enabled;
}

static ETW_PROCESS *find_process(HANDLE pid, BOOLEAN create)
{
    for (LIST_ENTRY *e = g_processes.Flink; e != &g_processes; e = e->Flink) {
        ETW_PROCESS *p = CONTAINING_RECORD(e, ETW_PROCESS, Link);
        if (p->ProcessId == pid)
            return p;
    }
    if (!create)
        return nullptr;
    ETW_PROCESS *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), ETW_TAG);
    if (!p)
        return nullptr;
    p->ProcessId = pid;
    InitializeListHead(&p->Queue);
    InsertTailList(&g_processes, &p->Link);
    return p;
}

/* queues the packet for the notification thread of the process of the registration, and wakes it. */
static void notify(ETW_REGISTRATION *r, const UCHAR *packet)
{
    if (r->Kernel) {
        EtwpQueueKernelEnable(r->Kernel, (const GUID *)(packet + NP_SOURCE), get32(packet, NP_IS_ENABLED),
                              get16(packet, NP_LOGGER), packet[NP_LEVEL], get32(packet, NP_PROPERTY),
                              get64(packet, NP_ANY), get64(packet, NP_ALL));
        return;
    }
    ETW_PROCESS *p = find_process(r->ProcessId, TRUE);
    ETW_NOTIFICATION *n = p ? ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*n), ETW_TAG) : nullptr;
    if (!n)
        return;
    n->Target = r;
    n->Wow64 = r->Wow64;
    n->Size = NP_ENABLE_SIZE;
    memcpy(n->Data, packet, NP_ENABLE_SIZE);
    InsertTailList(&p->Queue, &n->Link);
    if (p->Event)
        KeSetEvent(p->Event, 0, FALSE);
}

/* tells every registration of the provider in the processes the enable reaches what it is enabled for now. */
static void notify_guid(ETW_GUID_ENTRY *g, USHORT logger, ULONG control, const GUID *source, const ETW_ENABLE *changed)
{
    UCHAR packet[NP_ENABLE_SIZE];
    for (LIST_ENTRY *e = g->Registrations.Flink; e != &g->Registrations; e = e->Flink) {
        ETW_REGISTRATION *r = CONTAINING_RECORD(e, ETW_REGISTRATION, GuidLink);
        if (changed && !enable_covers(changed, r))
            continue;
        if (!r->Kernel && r->Kind != 2 && r->Kind != 3)
            continue;
        build_enable_packet(r, logger, control, source, packet);
        notify(r, packet);
    }
}

static void registration_delete(PVOID object)
{
    ETW_REGISTRATION *r = object;
    if (!r->Guid)
        return;
    lock();
    RemoveEntryList(&r->GuidLink);
    ETW_PROCESS *p = find_process(r->ProcessId, FALSE);
    for (LIST_ENTRY *e = p ? p->Queue.Flink : nullptr; p && e != &p->Queue;) {
        ETW_NOTIFICATION *n = CONTAINING_RECORD(e, ETW_NOTIFICATION, Link);
        e = e->Flink;
        if (n->Target == r) {
            RemoveEntryList(&n->Link);
            ExFreePool(n);
        }
    }
    drop_guid_if_unused(r->Guid);
    unlock();
}

/*
 * EventRegister: a block of 160 bytes in and out, the guid of the provider, the kind of the registration at 16, the
 * index ntdll keeps it under at 20 and the callback at 32. the kernel answers with a handle of an EtwRegistration object
 * at 24, which ntdll closes at EventUnregister, and from 40 on with the enable packet of the sessions that already
 * enable the provider in the process.
 */
static NTSTATUS register_provider(PVOID in, ULONG in_len, PVOID out, ULONG out_len, PULONG returned, BOOLEAN wow64)
{
    UCHAR block[ETW_REGISTRATION_SIZE];
    ULONG size = sizeof(block);
    if (returned && !NT_SUCCESS(KiCopyToUser(returned, &size, sizeof(size))))
        return STATUS_ACCESS_VIOLATION;
    if (in_len < sizeof(block))
        return STATUS_INVALID_PARAMETER;
    if (out_len < sizeof(block))
        return STATUS_BUFFER_TOO_SMALL;
    if (!NT_SUCCESS(KiCopyFromUser(block, in, sizeof(block))))
        return STATUS_ACCESS_VIOLATION;
    PVOID object;
    NTSTATUS status = ObCreateObject(g_registration_type, nullptr, KeGetPreviousMode(), sizeof(ETW_REGISTRATION), &object);
    if (!NT_SUCCESS(status))
        return status;
    ETW_REGISTRATION *registration = object;
    memset(registration, 0, sizeof(*registration));
    memcpy(&registration->Provider, block, sizeof(GUID));
    memcpy(&registration->Kind, block + 16, sizeof(ULONG));
    memcpy(&registration->Index, block + 20, sizeof(USHORT));
    memcpy(&registration->Callback, block + 32, sizeof(ULONG64));
    registration->Wow64 = wow64;
    registration->ProcessId = PsGetCurrentProcessId();
    PEPROCESS process = PsCurrentProcess();
    ULONG chars = process->ImagePath.Length / sizeof(WCHAR), start = chars;
    while (start && process->ImagePath.Buffer[start - 1] != '\\')
        start--;
    for (ULONG i = 0; i + 1 < ETW_IMAGE_CHARS && start + i < chars; i++)
        registration->Image[i] = process->ImagePath.Buffer[start + i];
    memset(block + ETW_REGISTRATION_HANDLE, 0, sizeof(block) - ETW_REGISTRATION_HANDLE);
    lock();
    registration->Guid = find_guid(&registration->Provider, TRUE);
    if (registration->Guid) {
        InsertTailList(&registration->Guid->Registrations, &registration->GuidLink);
        if (registration->Kind == 2 || registration->Kind == 3)
            build_enable_packet(registration, 0, 1, nullptr, block + 40);
    }
    unlock();
    HANDLE handle;
    status = ObInsertObjectNamed(object, nullptr, ETW_REGISTRATION_ALL_ACCESS, KeGetPreviousMode(), &handle);
    if (!NT_SUCCESS(status))
        return status;
    ULONG64 value = (ULONG64)(ULONG_PTR)handle;
    memcpy(block + ETW_REGISTRATION_HANDLE, &value, sizeof(value));
    memcpy(block + 32, &registration->Callback, sizeof(ULONG64));
    if (!NT_SUCCESS(KiCopyToUser(out, block, sizeof(block)))) {
        NtClose(handle);
        return STATUS_ACCESS_VIOLATION;
    }
    return STATUS_SUCCESS;
}

/* the event the notification thread of ntdll waits on, given once per process as a handle in 32 bits. */
static NTSTATUS set_notification_event(PVOID in, ULONG in_len)
{
    ULONG handle;
    if (in_len != sizeof(handle))
        return STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(KiCopyFromUser(&handle, in, sizeof(handle))))
        return STATUS_ACCESS_VIOLATION;
    PVOID event;
    NTSTATUS status = ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)handle, EVENT_MODIFY_STATE, ExEventType,
                                                KeGetPreviousMode(), &event, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    lock();
    ETW_PROCESS *p = find_process(PsGetCurrentProcessId(), TRUE);
    PKEVENT old = p ? p->Event : nullptr;
    if (p)
        p->Event = event;
    BOOLEAN pending = p && !IsListEmpty(&p->Queue);
    unlock();
    if (old)
        ObDereferenceObject(old);
    if (!p)
        ObDereferenceObject(event);
    else if (pending)
        KeSetEvent(event, 0, FALSE);
    return STATUS_SUCCESS;
}

/*
 * EtwpReceiveNotification: the oldest packet for a registration of the calling kind, 32 or 64 bit, with the index of
 * its registration at 24. STATUS_MORE_ENTRIES when others wait, STATUS_BUFFER_TOO_SMALL with the size when it does not
 * fit, STATUS_NO_MORE_ENTRIES when none waits.
 */
static NTSTATUS receive_notification(PVOID out, ULONG out_len, PULONG returned, BOOLEAN wow64)
{
    UCHAR packet[NP_ENABLE_SIZE];
    ULONG size = 0;
    BOOLEAN more = FALSE;
    lock();
    ETW_PROCESS *p = find_process(PsGetCurrentProcessId(), FALSE);
    ETW_NOTIFICATION *found = nullptr;
    for (LIST_ENTRY *e = p ? p->Queue.Flink : nullptr; p && e != &p->Queue; e = e->Flink) {
        ETW_NOTIFICATION *n = CONTAINING_RECORD(e, ETW_NOTIFICATION, Link);
        if (n->Wow64 != wow64)
            continue;
        if (!found)
            found = n;
        else
            more = TRUE;
    }
    if (found) {
        size = found->Size;
        if (size <= out_len) {
            memcpy(packet, found->Data, size);
            RemoveEntryList(&found->Link);
            ExFreePool(found);
        }
    }
    unlock();
    if (!found)
        return STATUS_NO_MORE_ENTRIES;
    if (returned && !NT_SUCCESS(KiCopyToUser(returned, &size, sizeof(size))))
        return STATUS_ACCESS_VIOLATION;
    if (size > out_len)
        return STATUS_BUFFER_TOO_SMALL;
    if (!NT_SUCCESS(KiCopyToUser(out, packet, size)))
        return STATUS_ACCESS_VIOLATION;
    return more ? STATUS_MORE_ENTRIES : STATUS_SUCCESS;
}

static void process_notify(HANDLE parent, HANDLE pid, BOOLEAN create)
{
    if (create)
        return;
    lock();
    ETW_PROCESS *p = find_process(pid, FALSE);
    if (p) {
        RemoveEntryList(&p->Link);
        while (!IsListEmpty(&p->Queue))
            ExFreePool(CONTAINING_RECORD(RemoveHeadList(&p->Queue), ETW_NOTIFICATION, Link));
    }
    unlock();
    if (p) {
        if (p->Event)
            ObDereferenceObject(p->Event);
        ExFreePool(p);
    }
}

/* ------------------------------------------------------------------ sessions */

static WCHAR upcase(WCHAR c)
{
    return c >= 'a' && c <= 'z' ? c - 32 : c;
}

static ETW_SESSION *session_by_id(ULONG id)
{
    return id < ETW_SESSION_SLOTS ? g_sessions[id] : nullptr;
}

static ETW_SESSION *session_by_name(const WCHAR *name, USHORT length)
{
    for (ULONG i = 0; i < ETW_SESSION_SLOTS; i++) {
        ETW_SESSION *s = g_sessions[i];
        if (!s || s->NameLength != length)
            continue;
        BOOLEAN same = TRUE;
        for (USHORT k = 0; k < length && same; k++)
            same = upcase(s->Name[k]) == upcase(name[k]);
        if (same)
            return s;
    }
    return nullptr;
}

static ETW_BUFFER *new_buffer(ETW_SESSION *s)
{
    ULONG size = s->BufferKb * 1024;
    ETW_BUFFER *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ETW_BUFFER) + size, ETW_TAG);
    if (!b)
        return nullptr;
    b->Offset = BUFFER_HEADER_SIZE;
    b->First = qpc();
    memset(b->Data, 0, BUFFER_HEADER_SIZE);
    return b;
}

/* ------------------------------------------------------------------ log files */

#define BH_PROCESSOR 40
#define BH_STATE 44
#define BUFFER_TYPE_HEADER 4
#define SYSTEM_HEADER_SIZE 32
#define LOGFILE_HEADER_SIZE 280
#define EVENT_TRACE_HOOK_HEADER 0
#define EVENT_TRACE_HOOK_EXTENSION 0x50

/* writes a buffer of the session at an offset of its file: the header as a log file has it, the room after the data
   filled with 0xFF as windows leaves it. */
static void write_at(ETW_SESSION *s, ULONG64 offset, const UCHAR *data, ULONG used, USHORT type)
{
    ULONG size = s->BufferKb * 1024;
    UCHAR *copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, ETW_TAG);
    if (!copy)
        return;
    memcpy(copy, data, used);
    memset(copy + used, 0xFF, size - used);
    put32(copy, BH_SIZE, size);
    put32(copy, BH_SAVED_OFFSET, used);
    put32(copy, BH_CURRENT_OFFSET, used);
    put32(copy, BH_LINK, 0);
    put64(copy, BH_LINK, 0);
    put16(copy, BH_LOGGER, s->Id);
    put32(copy, BH_STATE, 3);
    put32(copy, BH_OFFSET, used);
    put16(copy, BH_FLAG, 0x21);
    put16(copy, BH_TYPE, type);
    IO_STATUS_BLOCK io;
    LARGE_INTEGER at = {.QuadPart = (LONGLONG)offset};
    PKTHREAD t = KiCurrentThread();
    KPROCESSOR_MODE old = t->PreviousMode;
    t->PreviousMode = KernelMode;
    if (!NT_SUCCESS(ZwWriteFile(s->File, nullptr, nullptr, nullptr, &io, copy, size, &at, nullptr)))
        s->EventsLost++;
    t->PreviousMode = old;
    ExFreePool(copy);
}

static NTSTATUS open_log_file(ETW_SESSION *s);
static void close_log_file(ETW_SESSION *s);

/* a renewed file goes on in the file of the next number, which starts with its header. */
static NTSTATUS switch_log_file(ETW_SESSION *s)
{
    close_log_file(s);
    s->FileNumber++;
    s->SwitchPending = FALSE;
    return open_log_file(s);
}

/*
 * the next buffer of the file, as EtwpFlushBufferToLogfile writes it: a circular file goes back to the buffer after the
 * header once it holds its size. a renewed one that holds it still takes the buffer, and the logger goes on in the next
 * file the next time it writes; windows writes a whole pass of buffers before, here each buffer is one.
 */
static void write_buffer(ETW_SESSION *s, const UCHAR *data, ULONG used, USHORT type)
{
    ULONG size = s->BufferKb * 1024;
    ULONG64 limit = (ULONG64)s->MaximumFileSize << 20;
    if (s->SwitchPending && !s->Stopping && !NT_SUCCESS(switch_log_file(s))) {
        s->EventsLost++;
        return;
    }
    if (limit && s->FileOffset >= limit) {
        if (s->LogFileMode & MODE_FILE_CIRCULAR) {
            s->FileOffset = size;
        } else if (s->LogFileMode & MODE_FILE_NEWFILE) {
            s->SwitchPending = TRUE;
        } else {
            s->EventsLost++;
            return;
        }
    }
    write_at(s, s->FileOffset, data, used, type);
    s->FileOffset += size;
    s->FileBuffers++;
    s->BuffersWritten = s->FileBuffers;
}

/* SYSTEM_TRACE_HEADER: the marker of a 64-bit system event, its size and hook, the starter's thread and the time. */
static ULONG put_system_header(ETW_SESSION *s, UCHAR *at, USHORT size, USHORT hook)
{
    memset(at, 0, SYSTEM_HEADER_SIZE);
    put16(at, 0, 2);
    /* only the log file header has the layout of 32 bits in the file of a 32-bit program, its extension keeps 64. */
    at[2] = s->Wow64 && hook == EVENT_TRACE_HOOK_HEADER ? 1 : 2;
    at[3] = 0xC0;
    put16(at, 4, size);
    put16(at, 6, hook);
    put32(at, 8, (ULONG)(ULONG_PTR)s->StarterThread);
    put32(at, 12, (ULONG)(ULONG_PTR)s->StarterProcess);
    put64(at, 16, s->StartQpc);
    put32(at, 28, 1);
    return SYSTEM_HEADER_SIZE;
}

static void query_time_zone(UCHAR *tz)
{
    struct {
        LONG Bias;
        WCHAR StandardName[32];
        SHORT StandardStart[8];
        LONG StandardBias;
        WCHAR DaylightName[32];
        SHORT DaylightStart[8];
        LONG DaylightBias;
    } rtl;
    memset(&rtl, 0, sizeof(rtl));
    PKTHREAD t = KiCurrentThread();
    KPROCESSOR_MODE old = t->PreviousMode;
    t->PreviousMode = KernelMode;
    ExQueryTimeZoneInformation(FALSE, &rtl, sizeof(rtl), nullptr);
    t->PreviousMode = old;
    /* TIME_FIELDS keep the weekday last, a SYSTEMTIME third. */
    SHORT *fields[2] = {rtl.StandardStart, rtl.DaylightStart};
    USHORT dates[2][8];
    for (int i = 0; i < 2; i++) {
        SHORT *f = fields[i];
        USHORT d[8] = {(USHORT)f[0], (USHORT)f[1], (USHORT)f[7], (USHORT)f[2],
                       (USHORT)f[3], (USHORT)f[4], (USHORT)f[5], (USHORT)f[6]};
        memcpy(dates[i], d, sizeof(d));
    }
    memset(tz, 0, 172);
    put32(tz, 0, (ULONG)rtl.Bias);
    memcpy(tz + 4, rtl.StandardName, 64);
    memcpy(tz + 68, dates[0], 16);
    put32(tz, 84, (ULONG)rtl.StandardBias);
    memcpy(tz + 88, rtl.DaylightName, 64);
    memcpy(tz + 152, dates[1], 16);
    put32(tz, 168, (ULONG)rtl.DaylightBias);
}

/*
 * the first buffer of a log file, measured on windows 11 26300: the TRACE_LOGFILE_HEADER as a system event of
 * EventTraceGuid with the names of the session and the file after it, then an extension event of 48 bytes of zeros.
 */
static void write_header(ETW_SESSION *s, ULONG64 end_time)
{
    ULONG size = s->BufferKb * 1024;
    UCHAR *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, ETW_TAG);
    if (!b)
        return;
    memset(b, 0, size);
    PCWSTR file = s->FilePath;
    USHORT file_chars = s->FilePathLength;
    if (file_chars >= 4 && file[0] == '\\' && file[1] == '?' && file[2] == '?' && file[3] == '\\') {
        file += 4;
        file_chars -= 4;
    }
    ULONG names = (s->NameLength + 1 + file_chars + 1) * sizeof(WCHAR);
    /* the two pointers of the header are of the starter's size, which moves what follows them. */
    ULONG shift = s->Wow64 ? 8 : 0, header_size = LOGFILE_HEADER_SIZE - shift;
    USHORT record = (USHORT)(SYSTEM_HEADER_SIZE + header_size + names);
    ULONG at = BUFFER_HEADER_SIZE;
    at += put_system_header(s, b + at, record, EVENT_TRACE_HOOK_HEADER);
    UCHAR *h = b + at;
    put32(h, 0, size);
    put32(h, 4, 0x0501000A);
    put32(h, 8, MIME_NT_BUILD_NUMBER);
    put32(h, 12, KeNumberProcessors ? KeNumberProcessors : 1);
    put64(h, 16, end_time);
    put32(h, 24, KI_CLOCK_TICK_HNS);
    ULONG clock = s->Appended ? s->HeaderClock : s->ClientContext;
    put32(h, 28, s->Appended ? s->HeaderMax : s->MaximumFileSize);
    put32(h, 32, s->Appended ? s->HeaderMode : s->LogFileMode & ~MODE_PERSIST_ON_HYBRID_SHUTDOWN);
    put32(h, 36, s->FileBuffers ? s->FileBuffers : 1);
    put32(h, 40, 1);
    put32(h, 44, s->Wow64 ? 4 : 8);
    put32(h, 48, s->EventsLost);
    put32(h, 52, KiProcessorMhz());
    query_time_zone(h + 72 - shift);
    put64(h, 248 - shift, KeBootFiletime);
    put64(h, 256 - shift, clock == 1 ? frequency() : 10000000);
    put64(h, 264 - shift, s->Appended ? s->HeaderStart : s->StartTime);
    put32(h, 272 - shift, clock);
    put32(h, 276 - shift, 0);
    WCHAR *text = (WCHAR *)(h + header_size);
    memcpy(text, s->Name, s->NameLength * sizeof(WCHAR));
    text[s->NameLength] = 0;
    memcpy(text + s->NameLength + 1, file, file_chars * sizeof(WCHAR));
    text[s->NameLength + 1 + file_chars] = 0;
    at = (at + header_size + names + 7) & ~7u;
    at += put_system_header(s, b + at, SYSTEM_HEADER_SIZE + 48, EVENT_TRACE_HOOK_EXTENSION);
    at += 48;
    write_at(s, 0, b, at, BUFFER_TYPE_HEADER);
    ExFreePool(b);
}

/* opens the file a session logs to, a new one or one made empty, and writes its first buffer. */
/* the name of the file, the number of a renewed one put for its %d. */
static void expand_file_name(ETW_SESSION *s)
{
    USHORT n = 0;
    for (USHORT i = 0; i < s->FileNameLength && n + 12 < RTL_NUMBER_OF(s->FilePath); i++) {
        if ((s->LogFileMode & MODE_FILE_NEWFILE) && s->FileName[i] == '%' && i + 1 < s->FileNameLength &&
            s->FileName[i + 1] == 'd') {
            WCHAR digits[12];
            int k = 0;
            for (ULONG v = s->FileNumber; v || !k; v /= 10)
                digits[k++] = (WCHAR)('0' + v % 10);
            while (k)
                s->FilePath[n++] = digits[--k];
            i++;
            continue;
        }
        s->FilePath[n++] = s->FileName[i];
    }
    s->FilePathLength = n;
}

/*
 * the header of a file appended to, measured on windows 11: its buffers stay and the next go after them, its header
 * keeps what it said of the session that made it, and a circular file takes no more.
 */
static NTSTATUS read_appended_header(ETW_SESSION *s)
{
    UCHAR b[BUFFER_HEADER_SIZE + SYSTEM_HEADER_SIZE + LOGFILE_HEADER_SIZE];
    IO_STATUS_BLOCK io;
    LARGE_INTEGER at = {.QuadPart = 0};
    NTSTATUS status = ZwReadFile(s->File, nullptr, nullptr, nullptr, &io, b, sizeof(b), &at, nullptr);
    if (!NT_SUCCESS(status) || io.Information < sizeof(b))
        return STATUS_INVALID_PARAMETER;
    const UCHAR *h = b + BUFFER_HEADER_SIZE + SYSTEM_HEADER_SIZE;
    ULONG shift = get32(h, 44) == 4 ? 8 : 0, size = get32(h, 0), mode = get32(h, 32);
    if ((mode & MODE_FILE_CIRCULAR) || size < 4096 || size > 1024 * 1024 || (size & 1023))
        return STATUS_INVALID_PARAMETER;
    s->BufferKb = size / 1024;
    s->FileBuffers = get32(h, 36) ? get32(h, 36) : 1;
    s->FileOffset = (ULONG64)s->FileBuffers * size;
    s->BuffersWritten = s->FileBuffers;
    s->Appended = TRUE;
    s->HeaderMode = mode;
    s->HeaderMax = get32(h, 28);
    s->HeaderStart = get64(h, 264 - shift);
    s->HeaderClock = get32(h, 272 - shift);
    return STATUS_SUCCESS;
}

static NTSTATUS open_log_file(ETW_SESSION *s)
{
    WCHAR path[290];
    USHORT chars = 0;
    expand_file_name(s);
    if (s->FilePath[0] != '\\') {
        memcpy(path, L"\\??\\", 8);
        chars = 4;
    }
    memcpy(path + chars, s->FilePath, s->FilePathLength * sizeof(WCHAR));
    chars += s->FilePathLength;
    BOOLEAN append = (s->LogFileMode & MODE_FILE_APPEND) != 0;
    UNICODE_STRING name = {(USHORT)(chars * sizeof(WCHAR)), (USHORT)(chars * sizeof(WCHAR)), path};
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    IO_STATUS_BLOCK io;
    PKTHREAD t = KiCurrentThread();
    KPROCESSOR_MODE old = t->PreviousMode;
    t->PreviousMode = KernelMode;
    NTSTATUS status = ZwCreateFile(&s->File, GENERIC_WRITE | (append ? GENERIC_READ : 0) | SYNCHRONIZE, &oa, &io,
                                   nullptr, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, append ? FILE_OPEN_IF : FILE_OVERWRITE_IF,
                                   FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, nullptr, 0);
    if (NT_SUCCESS(status) && append && io.Information == FILE_OPENED) {
        status = read_appended_header(s);
        if (!NT_SUCCESS(status))
            ZwClose(s->File);
        t->PreviousMode = old;
        if (!NT_SUCCESS(status))
            s->File = nullptr;
        return status;
    }
    t->PreviousMode = old;
    if (!NT_SUCCESS(status)) {
        s->File = nullptr;
        return status;
    }
    s->FileOffset = s->BufferKb * 1024;
    s->FileBuffers = 1;
    s->BuffersWritten = 1;
    write_header(s, 0);
    return STATUS_SUCCESS;
}

/* the header is written again with the end, and the file closed. */
static void close_log_file(ETW_SESSION *s)
{
    if (!s->File)
        return;
    LARGE_INTEGER now;
    KeQuerySystemTime(&now);
    write_header(s, (ULONG64)now.QuadPart);
    ZwClose(s->File);
    s->File = nullptr;
}

/* a buffer is sealed with its header when it is full or flushed, and waits for the consumers. */
static void seal(ETW_SESSION *s, ETW_BUFFER *b)
{
    put32(b->Data, BH_SIZE, s->BufferKb * 1024);
    put32(b->Data, BH_SAVED_OFFSET, b->Offset);
    put32(b->Data, BH_CURRENT_OFFSET, b->Offset);
    put64(b->Data, BH_TIMESTAMP, qpc());
    put64(b->Data, BH_SEQUENCE, ++s->Sequence);
    put16(b->Data, BH_LOGGER, s->Id);
    put32(b->Data, BH_OFFSET, b->Offset);
    put16(b->Data, BH_FLAG, 1);
    put16(b->Data, BH_TYPE, 0);
    if (s->File)
        write_buffer(s, b->Data, b->Offset, 0);
    if (!(s->LogFileMode & MODE_REAL_TIME)) {
        ExFreePool(b);
        return;
    }
    InsertTailList(&s->Ready, &b->Link);
    s->ReadyCount++;
    if (!s->File)
        s->BuffersWritten++;
    /* with no one to read them, a real-time session keeps the newest buffers it can hold. */
    while (!s->ConsumerCount && s->ReadyCount > s->MaximumBuffers) {
        ExFreePool(CONTAINING_RECORD(RemoveHeadList(&s->Ready), ETW_BUFFER, Link));
        s->ReadyCount--;
        s->RealTimeBuffersLost++;
    }
}

static BOOLEAN user_cas64(ULONG64 address, ULONG64 *expected, ULONG64 value)
{
    KJUMP_BUFFER jb;
    if (!KiIsUserRange((PVOID)(ULONG_PTR)address, 8) || (address & 7) || !KI_TRY_USER(jb))
        return FALSE;
    BOOLEAN done = __atomic_compare_exchange_n((volatile ULONG64 *)(ULONG_PTR)address, expected, value, FALSE,
                                               __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    KI_END_TRY_USER(jb);
    return done;
}

static BOOLEAN user_cas32(ULONG64 address, ULONG *expected, ULONG value)
{
    KJUMP_BUFFER jb;
    if (!KiIsUserRange((PVOID)(ULONG_PTR)address, 4) || (address & 3) || !KI_TRY_USER(jb))
        return FALSE;
    BOOLEAN done = __atomic_compare_exchange_n((volatile ULONG *)(ULONG_PTR)address, expected, value, FALSE,
                                               __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    KI_END_TRY_USER(jb);
    return done;
}

static BOOLEAN user_add32(ULONG64 address, LONG delta, ULONG *old)
{
    KJUMP_BUFFER jb;
    if (!KiIsUserRange((PVOID)(ULONG_PTR)address, 4) || (address & 3) || !KI_TRY_USER(jb))
        return FALSE;
    *old = __atomic_fetch_add((volatile ULONG *)(ULONG_PTR)address, (ULONG)delta, __ATOMIC_SEQ_CST);
    KI_END_TRY_USER(jb);
    return TRUE;
}

/* clears or sets the bits of a run, one word at a time, false when a set finds a bit taken. */
static BOOLEAN change_run(ETW_CONSUMER *c, ULONG start, ULONG count, BOOLEAN set, ULONG *done)
{
    for (ULONG bit = start; bit < start + count;) {
        ULONG first = bit % 32, n = smaller(32 - first, start + count - bit);
        ULONG mask = (n == 32 ? 0xFFFFFFFFu : ((1u << n) - 1)) << first;
        ULONG64 address = c->Bitmap + (bit / 32) * 4ull;
        ULONG old;
        if (!NT_SUCCESS(KiCopyFromUser(&old, (PVOID)(ULONG_PTR)address, 4)))
            return FALSE;
        for (;;) {
            if (set && (old & mask))
                return FALSE;
            if (user_cas32(address, &old, set ? old | mask : old & ~mask))
                break;
        }
        bit += n;
        if (done)
            *done = bit - start;
    }
    return TRUE;
}

/* sets a run of clear bits of the bitmap of the consumer, all or none, as RtlInterlockedSetClearRun does. */
static BOOLEAN claim_run(ETW_CONSUMER *c, ULONG start, ULONG count)
{
    ULONG done = 0;
    if (change_run(c, start, count, TRUE, &done))
        return TRUE;
    if (done)
        change_run(c, start, done, FALSE, nullptr);
    return FALSE;
}

/*
 * EtwpFindUserBufferSpace: the pages for a buffer in the space the consumer reserved, found in its bitmap, else memory
 * of its own that it frees once read.
 */
static ULONG64 find_space(ETW_CONSUMER *c, ULONG length)
{
    ULONG pages = (length + 4095) / 4096, bits = c->SpaceSize / 4096;
    ULONG words = (bits + 31) / 32;
    ULONG *map = words ? ExAllocatePool2(POOL_FLAG_PAGED, words * 4, ETW_TAG) : nullptr;
    if (map && NT_SUCCESS(KiCopyFromUser(map, (PVOID)(ULONG_PTR)c->Bitmap, words * 4))) {
        for (ULONG start = 0; start + pages <= bits; start++) {
            BOOLEAN clear = TRUE;
            for (ULONG k = 0; k < pages && clear; k++)
                clear = !(map[(start + k) / 32] & (1u << ((start + k) % 32)));
            if (clear && claim_run(c, start, pages)) {
                ExFreePool(map);
                return c->Space + (ULONG64)start * 4096;
            }
        }
    }
    if (map)
        ExFreePool(map);
    PVOID base = nullptr;
    SIZE_T size = (SIZE_T)pages * 4096;
    if (!NT_SUCCESS(ZwAllocateVirtualMemory(c->ProcessHandle, &base, 0, &size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)))
        return 0;
    return (ULONG64)(ULONG_PTR)base;
}

/*
 * EtwpRealtimeInjectEtwBuffer: the used part of the buffer is copied into the consumer, pushed on its list of buffers,
 * and the consumer is woken when the list was empty.
 */
static BOOLEAN deliver(ETW_SESSION *s, ETW_CONSUMER *c, ETW_BUFFER *b)
{
    PVOID saved[8];
    BOOLEAN done = FALSE;
    KeStackAttachProcess(&c->Process->Pcb, saved);
    ULONG count = 0;
    KiCopyFromUser(&count, (PVOID)(ULONG_PTR)c->Count, 4);
    if (count < 4 * s->MaximumBuffers) {
        KiCopyToUser((PVOID)(ULONG_PTR)c->EventsLost, &s->EventsLost, 4);
        KiCopyToUser((PVOID)(ULONG_PTR)c->BuffersLost, &s->RealTimeBuffersLost, 4);
        ULONG64 at = find_space(c, b->Offset);
        if (at && NT_SUCCESS(KiCopyToUser((PVOID)(ULONG_PTR)at, b->Data, b->Offset))) {
            BOOLEAN was_empty = FALSE;
            if (c->Wow64) {
                ULONG head = 0;
                KiCopyFromUser(&head, (PVOID)(ULONG_PTR)c->List, 4);
                for (;;) {
                    KiCopyToUser((PVOID)(ULONG_PTR)(at + BH_LINK), &head, 4);
                    if (user_cas32(c->List, &head, (ULONG)(at + BH_LINK)))
                        break;
                }
                was_empty = !head;
            } else {
                ULONG64 head = 0;
                KiCopyFromUser(&head, (PVOID)(ULONG_PTR)c->List, 8);
                for (;;) {
                    KiCopyToUser((PVOID)(ULONG_PTR)(at + BH_LINK), &head, 8);
                    if (user_cas64(c->List, &head, at + BH_LINK))
                        break;
                }
                was_empty = !head;
            }
            ULONG old;
            user_add32(c->Count, 1, &old);
            if (was_empty)
                KeSetEvent(c->Data, 0, FALSE);
            done = TRUE;
        }
    }
    KeUnstackDetachProcess(saved);
    return done;
}

/*
 * hands the sealed buffers of the session to its consumers, those older than the age given when there is one; with no
 * consumer they wait for one.
 */
static void deliver_ready(ETW_SESSION *s, ULONG64 now, ULONG64 age)
{
    if (!s->ConsumerCount)
        return;
    while (!IsListEmpty(&s->Ready)) {
        ETW_BUFFER *b = CONTAINING_RECORD(s->Ready.Flink, ETW_BUFFER, Link);
        if (age && now - b->First < age)
            break;
        RemoveHeadList(&s->Ready);
        s->ReadyCount--;
        BOOLEAN anyone = FALSE;
        for (LIST_ENTRY *e = s->Consumers.Flink; e != &s->Consumers; e = e->Flink)
            anyone |= deliver(s, CONTAINING_RECORD(e, ETW_CONSUMER, Link), b);
        if (!anyone)
            s->RealTimeBuffersLost++;
        ExFreePool(b);
    }
}

static void flush(ETW_SESSION *s)
{
    if (s->Current && s->Current->Offset > BUFFER_HEADER_SIZE) {
        seal(s, s->Current);
        s->Current = nullptr;
    }
    s->LastFlush = qpc();
    deliver_ready(s, 0, 0);
}

/*
 * the logger thread. measured on windows 11, a buffer goes out twice the flush timer after its first event, whether it
 * filled before or not; a session without a flush timer sends its buffers as they fill.
 */
static void NTAPI logger_thread(PVOID context)
{
    LONG64 wait = 10000000LL / 4;
    for (;;) {
        LARGE_INTEGER timeout = {.QuadPart = -wait};
        KeWaitForSingleObject(&g_wake, Executive, KernelMode, FALSE, &timeout);
        EtwpDrainKernelEvents();
        lock();
        ULONG64 now = qpc(), f = frequency(), next = f / 4;
        for (ULONG i = 0; i < ETW_SESSION_SLOTS; i++) {
            ETW_SESSION *s = g_sessions[i];
            if (!s)
                continue;
            ULONG64 age = (ULONG64)s->FlushTimer * 2 * f;
            if (age && s->Current && s->Current->Offset > BUFFER_HEADER_SIZE && now - s->Current->First >= age) {
                seal(s, s->Current);
                s->Current = nullptr;
                s->LastFlush = now;
            }
            deliver_ready(s, now, age);
            if (!age)
                continue;
            ETW_BUFFER *oldest = !IsListEmpty(&s->Ready) && s->ConsumerCount
                                     ? CONTAINING_RECORD(s->Ready.Flink, ETW_BUFFER, Link)
                                 : s->Current && s->Current->Offset > BUFFER_HEADER_SIZE ? s->Current
                                                                                          : nullptr;
            if (oldest && oldest->First + age > now && oldest->First + age - now < next)
                next = oldest->First + age - now;
        }
        unlock();
        wait = (LONG64)(next * 10000000ULL / f) + 1;
    }
}

static void fill_info(ETW_SESSION *s, UCHAR *info)
{
    put64(info, LI_HANDLE, s->Id);
    memcpy(info + LI_GUID, &s->Guid, sizeof(GUID));
    put32(info, LI_CLIENT_CONTEXT, s->ClientContext);
    put32(info, LI_BUFFER_SIZE, s->BufferKb);
    put32(info, LI_MIN_BUFFERS, s->MinimumBuffers);
    put32(info, LI_MAX_BUFFERS, s->MaximumBuffers);
    put32(info, LI_MAX_FILE_SIZE, s->MaximumFileSize);
    put32(info, LI_MODE, s->LogFileMode);
    put32(info, LI_FLUSH_TIMER, s->FlushTimer);
    put32(info, LI_ENABLE_FLAGS, s->EnableFlags);
    put32(info, LI_AGE_LIMIT, (ULONG)s->AgeLimit);
    put32(info, LI_NUMBER_OF_BUFFERS, s->MinimumBuffers);
    put32(info, LI_FREE_BUFFERS, s->MinimumBuffers - (s->Current ? 1 : 0));
    put32(info, LI_EVENTS_LOST, s->EventsLost);
    put32(info, LI_BUFFERS_WRITTEN, s->BuffersWritten);
    put32(info, LI_LOG_BUFFERS_LOST, 0);
    put32(info, LI_REALTIME_LOST, s->RealTimeBuffersLost);
    put64(info, LI_THREAD_ID, g_logger_thread ? (ULONG64)(ULONG_PTR)PsGetThreadId((PETHREAD)g_logger_thread) : 0);
    put32(info, LI_CONSUMER_COUNT, s->ConsumerCount);
}

/* the name of a UNICODE_STRING of the block of the caller, whose buffer points in its memory. */
static NTSTATUS read_name(const UCHAR *info, ULONG at, WCHAR *name, USHORT *length)
{
    USHORT bytes = get16(info, at);
    ULONG64 buffer = get64(info, at + 8);
    *length = 0;
    if (!bytes || !buffer)
        return STATUS_SUCCESS;
    if (bytes / 2 > 255)
        return STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(KiCopyFromUser(name, (PVOID)(ULONG_PTR)buffer, bytes)))
        return STATUS_ACCESS_VIOLATION;
    *length = bytes / 2;
    while (*length && !name[*length - 1])
        (*length)--;
    return STATUS_SUCCESS;
}

/* writes the name of the session into the LoggerName of the block, BUFFER_OVERFLOW with the room needed when short. */
static NTSTATUS write_name(ETW_SESSION *s, UCHAR *info)
{
    USHORT room = get16(info, LI_LOGGER_NAME + 2);
    ULONG64 buffer = get64(info, LI_LOGGER_NAME + 8);
    USHORT bytes = s->NameLength * 2;
    put16(info, LI_LOG_FILE_NAME, 0);
    if (!buffer || room < bytes + 2) {
        put16(info, LI_LOGGER_NAME, 0);
        put16(info, LI_LOGGER_NAME + 2, bytes + 2);
        return STATUS_BUFFER_OVERFLOW;
    }
    WCHAR text[257];
    memcpy(text, s->Name, bytes);
    text[s->NameLength] = 0;
    if (!NT_SUCCESS(KiCopyToUser((PVOID)(ULONG_PTR)buffer, text, bytes + 2)))
        return STATUS_ACCESS_VIOLATION;
    put16(info, LI_LOGGER_NAME, bytes);
    return STATUS_SUCCESS;
}

static void disable_all(ETW_SESSION *s)
{
    for (LIST_ENTRY *e = g_guids.Flink; e != &g_guids;) {
        ETW_GUID_ENTRY *g = CONTAINING_RECORD(e, ETW_GUID_ENTRY, Link);
        e = e->Flink;
        for (LIST_ENTRY *x = g->Enables.Flink; x != &g->Enables;) {
            ETW_ENABLE *en = CONTAINING_RECORD(x, ETW_ENABLE, Link);
            x = x->Flink;
            if (en->Logger != s->Id)
                continue;
            ETW_ENABLE gone = *en;
            RemoveEntryList(&en->Link);
            ExFreePool(en);
            notify_guid(g, s->Id, 0, nullptr, &gone);
        }
        drop_guid_if_unused(g);
    }
}

static void detach_consumers(ETW_SESSION *s)
{
    while (!IsListEmpty(&s->Consumers)) {
        ETW_CONSUMER *c = CONTAINING_RECORD(RemoveHeadList(&s->Consumers), ETW_CONSUMER, Link);
        InitializeListHead(&c->Link);
        c->Session = nullptr;
        KeSetEvent(c->Disconnect, 0, FALSE);
    }
    s->ConsumerCount = 0;
}

static NTSTATUS logger_control(ULONG code, PVOID in, ULONG in_len, PVOID out, ULONG out_len, PULONG returned,
                               BOOLEAN wow64)
{
    if (in_len < LI_SIZE || out_len < LI_SIZE || !in || !out)
        return STATUS_INVALID_PARAMETER;
    UCHAR info[LI_SIZE];
    if (!NT_SUCCESS(KiCopyFromUser(info, in, LI_SIZE)))
        return STATUS_ACCESS_VIOLATION;
    WCHAR name[256], file[256];
    USHORT name_length, file_length = 0;
    NTSTATUS status = read_name(info, LI_LOGGER_NAME, name, &name_length);
    if (NT_SUCCESS(status) && (code == ETW_START_LOGGER || code == ETW_UPDATE_LOGGER))
        status = read_name(info, LI_LOG_FILE_NAME, file, &file_length);
    if (!NT_SUCCESS(status))
        return status;
    USHORT id = (USHORT)get64(info, LI_HANDLE);
    if (code != ETW_QUERY_LOGGER && !control_allowed())
        return STATUS_ACCESS_DENIED;
    lock();
    ETW_SESSION *s = nullptr;
    if (code == ETW_START_LOGGER) {
        ULONG mode = get32(info, LI_MODE);
        if (!name_length) {
            status = STATUS_INVALID_PARAMETER;
        } else if (session_by_name(name, name_length)) {
            status = STATUS_OBJECT_NAME_COLLISION;
        } else if (!(mode & (MODE_REAL_TIME | MODE_BUFFERING)) && !file_length) {
            /* measured on windows 11: a session that keeps nothing in memory needs a file to log to. */
            status = STATUS_OBJECT_PATH_SYNTAX_BAD;
        } else if (((mode & MODE_FILE_SEQUENTIAL) && (mode & MODE_FILE_CIRCULAR)) ||
                   ((mode & (MODE_FILE_CIRCULAR | MODE_FILE_NEWFILE)) && !get32(info, LI_MAX_FILE_SIZE)) ||
                   ((mode & MODE_BUFFERING) && file_length) ||
                   ((mode & MODE_FILE_APPEND) && (mode & (MODE_REAL_TIME | MODE_FILE_CIRCULAR | MODE_FILE_NEWFILE))) ||
                   ((mode & MODE_FILE_NEWFILE) && (mode & MODE_FILE_CIRCULAR))) {
            status = STATUS_INVALID_PARAMETER;
        } else {
            /* measured on windows 11: a renewed file is a sequential one. */
            if (mode & MODE_FILE_NEWFILE)
                mode |= MODE_FILE_SEQUENTIAL;
            /* a buffered session keeps its buffers in memory and is no real-time one. */
            if (mode & MODE_BUFFERING)
                mode &= ~MODE_REAL_TIME;
            BOOLEAN private_logger = (mode & MODE_PRIVATE_LOGGER) != 0;
            ULONG first = private_logger ? ETW_MAX_LOGGERS : ETW_FIRST_LOGGER;
            ULONG last = private_logger ? ETW_SESSION_SLOTS : ETW_MAX_LOGGERS;
            ULONG free_id = first;
            while (free_id < last && g_sessions[free_id])
                free_id++;
            s = free_id < last ? ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), ETW_TAG) : nullptr;
            if (!s) {
                status = free_id < last ? STATUS_NO_MEMORY : STATUS_NO_MORE_ENTRIES;
            } else {
                ULONG cpus = KeNumberProcessors ? KeNumberProcessors : 1;
                s->Id = (USHORT)free_id;
                s->NameLength = name_length;
                memcpy(s->Name, name, name_length * 2);
                memcpy(&s->Guid, info + LI_GUID, sizeof(GUID));
                /* measured on windows 11: the buffers of a private logger are of 4 KB, it keeps its mode as given. */
                s->BufferKb = get32(info, LI_BUFFER_SIZE) ? get32(info, LI_BUFFER_SIZE) : private_logger ? 4 : 64;
                if (s->BufferKb < 4)
                    s->BufferKb = 4;
                if (s->BufferKb > 1024)
                    s->BufferKb = 1024;
                s->MinimumBuffers = get32(info, LI_MIN_BUFFERS) > 2 * cpus ? get32(info, LI_MIN_BUFFERS) : 2 * cpus;
                s->MaximumBuffers = get32(info, LI_MAX_BUFFERS) > s->MinimumBuffers ? get32(info, LI_MAX_BUFFERS)
                                                                                     : s->MinimumBuffers + 22;
                s->MaximumFileSize = get32(info, LI_MAX_FILE_SIZE);
                s->LogFileMode = private_logger ? mode : mode | MODE_PERSIST_ON_HYBRID_SHUTDOWN;
                /* measured on windows 11: a real-time session flushes every second, one to a file only when full. */
                s->FlushTimer = get32(info, LI_FLUSH_TIMER) ? get32(info, LI_FLUSH_TIMER) : (mode & MODE_REAL_TIME) ? 1 : 0;
                s->Wow64 = wow64 || PspIsWow64Process(PsCurrentProcess());
                s->StarterThread = PsGetCurrentThreadId();
                s->StarterProcess = PsGetCurrentProcessId();
                s->StartQpc = qpc();
                LARGE_INTEGER now;
                KeQuerySystemTime(&now);
                s->StartTime = (ULONG64)now.QuadPart;
                memcpy(s->FileName, file, file_length * sizeof(WCHAR));
                s->FileNameLength = file_length;
                s->FileNumber = 1;
                s->EnableFlags = get32(info, LI_ENABLE_FLAGS);
                s->ClientContext = get32(info, LI_CLIENT_CONTEXT) ? get32(info, LI_CLIENT_CONTEXT) : 1;
                s->AgeLimit = (LONG)get32(info, LI_AGE_LIMIT);
                s->LastFlush = qpc();
                InitializeListHead(&s->Ready);
                InitializeListHead(&s->Consumers);
                if (file_length && !(mode & MODE_BUFFERING))
                    status = open_log_file(s);
                if (NT_SUCCESS(status)) {
                    g_sessions[free_id] = s;
                } else {
                    ExFreePool(s);
                    s = nullptr;
                }
            }
        }
    } else {
        s = id && id != 0xFFFF ? session_by_id(id) : name_length ? session_by_name(name, name_length) : nullptr;
        if (!s)
            status = STATUS_WMI_INSTANCE_NOT_FOUND_;
    }
    /* measured on windows 11: a buffered session keeps its buffers, it neither flushes them nor takes a file. */
    if (s && (s->LogFileMode & MODE_BUFFERING) && code == ETW_FLUSH_LOGGER) {
        status = STATUS_OBJECT_NAME_NOT_FOUND;
        s = nullptr;
    } else if (s && (s->LogFileMode & MODE_BUFFERING) && code == ETW_UPDATE_LOGGER && file_length) {
        status = STATUS_INVALID_PARAMETER;
        s = nullptr;
    }
    if (s) {
        /* UpdateTrace changes the flush timer, the most buffers and the kernel flags of a session when it gives them. */
        if (code == ETW_UPDATE_LOGGER) {
            if (get32(info, LI_FLUSH_TIMER))
                s->FlushTimer = get32(info, LI_FLUSH_TIMER);
            if (get32(info, LI_MAX_BUFFERS) >= s->MinimumBuffers)
                s->MaximumBuffers = get32(info, LI_MAX_BUFFERS);
            if (get32(info, LI_ENABLE_FLAGS))
                s->EnableFlags = get32(info, LI_ENABLE_FLAGS);
        }
        /*
         * measured on windows 11: a stopping session writes what it holds to its file, then makes the next file of a
         * renewed one that was full, and tells the buffers of that one.
         */
        s->Stopping = code == ETW_STOP_LOGGER;
        if (code == ETW_FLUSH_LOGGER || code == ETW_STOP_LOGGER)
            flush(s);
        if (s->Stopping && s->SwitchPending && s->File)
            switch_log_file(s);
        fill_info(s, info);
        status = write_name(s, info);
        if (code == ETW_STOP_LOGGER) {
            disable_all(s);
            detach_consumers(s);
            close_log_file(s);
            g_sessions[s->Id] = nullptr;
            while (!IsListEmpty(&s->Ready))
                ExFreePool(CONTAINING_RECORD(RemoveHeadList(&s->Ready), ETW_BUFFER, Link));
            if (s->Current)
                ExFreePool(s->Current);
            ExFreePool(s);
            status = STATUS_SUCCESS;
        }
    }
    unlock();
    if (NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW) {
        if (!NT_SUCCESS(KiCopyToUser(out, info, LI_SIZE)))
            return STATUS_ACCESS_VIOLATION;
        ULONG size = LI_SIZE;
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
    }
    return status;
}

/*
 * EnableTraceEx2 sends the packet of an enable: the provider at 40, the code at 72, the level at 76, the session at 78,
 * the properties at 80, the keywords at 88 and 96, then the filters, their data an offset from the packet. the kernel
 * keeps the filter of process ids itself and tells the registrations in those processes.
 */
static NTSTATUS send_data_block(PVOID in, ULONG in_len, PVOID out, ULONG out_len, PULONG returned)
{
    if (in_len < NP_FILTERS || in_len > 0x10000)
        return STATUS_INVALID_PARAMETER;
    UCHAR *packet = ExAllocatePool2(POOL_FLAG_PAGED, in_len, ETW_TAG);
    if (!packet)
        return STATUS_NO_MEMORY;
    NTSTATUS status = KiCopyFromUser(packet, in, in_len);
    if (!NT_SUCCESS(status) || get32(packet, NP_TYPE) != NOTIFICATION_ENABLE) {
        ExFreePool(packet);
        return NT_SUCCESS(status) ? STATUS_NOT_SUPPORTED : STATUS_ACCESS_VIOLATION;
    }
    ULONG control = get32(packet, NP_IS_ENABLED);
    USHORT logger = get16(packet, NP_LOGGER);
    GUID provider, source;
    memcpy(&provider, packet + NP_DESTINATION, sizeof(GUID));
    memcpy(&source, packet + NP_SOURCE, sizeof(GUID));
    ETW_ENABLE wanted = {.Logger = logger, .Level = packet[NP_LEVEL], .Property = get32(packet, NP_PROPERTY),
                         .Any = get64(packet, NP_ANY), .All = get64(packet, NP_ALL)};
    ULONG filters = get32(packet, NP_FILTER_COUNT), seen = 0;
    for (ULONG i = 0; NT_SUCCESS(status) && i < filters; i++) {
        if (NP_FILTERS + (i + 1) * 16 > in_len) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        ULONG64 offset = get64(packet, NP_FILTERS + i * 16);
        ULONG size = get32(packet, NP_FILTERS + i * 16 + 8), type = get32(packet, NP_FILTERS + i * 16 + 12);
        /* measured on windows 11: a type given twice, one the kernel does not know and a size that does not fit it fail. */
        ULONG bit = type == EVENT_FILTER_TYPE_PID ? 1 : type == EVENT_FILTER_TYPE_EXECUTABLE_NAME ? 2
                    : type == EVENT_FILTER_TYPE_PACKAGE_ID ? 4 : type == EVENT_FILTER_TYPE_PACKAGE_APP_ID ? 8
                    : type == EVENT_FILTER_TYPE_EVENT_ID ? 16 : type == EVENT_FILTER_TYPE_STACKWALK ? 32 : 0;
        if (!bit || (seen & bit) || !size || offset + size > in_len) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        seen |= bit;
        const UCHAR *data = packet + offset;
        if (type == EVENT_FILTER_TYPE_PID) {
            if (size % 4 || size / 4 > ETW_MAX_PIDS)
                status = STATUS_INVALID_PARAMETER;
            for (ULONG k = 0; NT_SUCCESS(status) && k < size / 4; k++)
                wanted.Pids[wanted.PidCount++] = get32(packet, (ULONG)offset + k * 4);
        } else if (type == EVENT_FILTER_TYPE_EXECUTABLE_NAME) {
            ULONG chars = size / sizeof(WCHAR);
            if (chars >= RTL_NUMBER_OF(wanted.Executables))
                chars = RTL_NUMBER_OF(wanted.Executables) - 1;
            memcpy(wanted.Executables, data, chars * sizeof(WCHAR));
            wanted.Executables[chars] = 0;
        } else if (type == EVENT_FILTER_TYPE_PACKAGE_ID || type == EVENT_FILTER_TYPE_PACKAGE_APP_ID) {
            wanted.Packages = TRUE;
        } else if (type == EVENT_FILTER_TYPE_EVENT_ID) {
            USHORT count = size >= 4 ? get16(packet, (ULONG)offset + 2) : 0;
            if (!count || count > ETW_MAX_EVENT_IDS || size != 4u + 2u * count) {
                status = STATUS_INVALID_PARAMETER;
            } else {
                wanted.IdFilter = TRUE;
                wanted.IdIn = data[0] != 0;
                wanted.IdCount = count;
                for (USHORT k = 0; k < count; k++)
                    wanted.Ids[k] = get16(packet, (ULONG)offset + 4 + 2 * k);
            }
        }
    }
    if (!NT_SUCCESS(status)) {
        ExFreePool(packet);
        return status;
    }
    if (control > 2 || (logger & 0x8000)) {
        ExFreePool(packet);
        return STATUS_NOT_SUPPORTED;
    }
    if (!control_allowed()) {
        ExFreePool(packet);
        return STATUS_ACCESS_DENIED;
    }
    lock();
    if (!session_by_id(logger)) {
        status = STATUS_WMI_INSTANCE_NOT_FOUND_;
    } else {
        ETW_GUID_ENTRY *g = find_guid(&provider, control == 1);
        ETW_ENABLE *current = nullptr;
        for (LIST_ENTRY *e = g ? g->Enables.Flink : nullptr; g && e != &g->Enables && !current; e = e->Flink)
            if (CONTAINING_RECORD(e, ETW_ENABLE, Link)->Logger == logger)
                current = CONTAINING_RECORD(e, ETW_ENABLE, Link);
        if (control == 1 && g) {
            if (!current && (current = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*current), ETW_TAG)))
                InsertTailList(&g->Enables, &current->Link);
            if (current) {
                LIST_ENTRY link = current->Link;
                *current = wanted;
                current->Link = link;
                notify_guid(g, logger, 1, &source, current);
            } else {
                status = STATUS_NO_MEMORY;
            }
        } else if (control == 0 && current) {
            ETW_ENABLE gone = *current;
            RemoveEntryList(&current->Link);
            ExFreePool(current);
            notify_guid(g, logger, 0, &source, &gone);
            drop_guid_if_unused(g);
        } else if (control == 2 && current) {
            notify_guid(g, logger, 2, &source, current);
        }
    }
    unlock();
    if (NT_SUCCESS(status) && out && out_len >= NP_HEADER_SIZE) {
        put32(packet, NP_NOTIFYEE_COUNT, 0);
        put64(packet, NP_REG_INDEX, 0);
        status = KiCopyToUser(out, packet, NP_HEADER_SIZE);
        ULONG size = NP_HEADER_SIZE;
        if (NT_SUCCESS(status) && returned)
            KiCopyToUser(returned, &size, sizeof(size));
    }
    ExFreePool(packet);
    return status;
}

/* ------------------------------------------------------------------ consumers */

static void consumer_delete(PVOID object)
{
    ETW_CONSUMER *c = object;
    if (!c->Process)
        return;
    lock();
    if (c->Session) {
        RemoveEntryList(&c->Link);
        c->Session->ConsumerCount--;
        c->Session = nullptr;
    }
    unlock();
    ObDereferenceObject(c->Disconnect);
    ObDereferenceObject(c->Data);
    ZwClose(c->ProcessHandle);
    ObDereferenceObject(c->Process);
}

static NTSTATUS realtime_connect(PVOID in, ULONG in_len, PVOID out, ULONG out_len, PULONG returned)
{
    UCHAR block[RC_SIZE];
    if (in_len < RC_SIZE || out_len < RC_SIZE)
        return STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(KiCopyFromUser(block, in, RC_SIZE)))
        return STATUS_ACCESS_VIOLATION;
    if (!control_allowed())
        return STATUS_ACCESS_DENIED;
    PVOID disconnect = nullptr, data = nullptr;
    NTSTATUS status = ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)get64(block, RC_DISCONNECT), EVENT_MODIFY_STATE,
                                                ExEventType, KeGetPreviousMode(), &disconnect, nullptr);
    if (NT_SUCCESS(status))
        status = ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)get64(block, RC_DATA), EVENT_MODIFY_STATE, ExEventType,
                                           KeGetPreviousMode(), &data, nullptr);
    PVOID object = nullptr;
    if (NT_SUCCESS(status))
        status = ObCreateObject(g_consumer_type, nullptr, KeGetPreviousMode(), sizeof(ETW_CONSUMER), &object);
    if (NT_SUCCESS(status))
        memset(object, 0, sizeof(ETW_CONSUMER));
    HANDLE process_handle = nullptr;
    if (NT_SUCCESS(status))
        status = ObOpenObjectByPointer(PsGetCurrentProcess(), OBJ_KERNEL_HANDLE, nullptr, PROCESS_VM_OPERATION,
                                       PsProcessTypeObject, KernelMode, &process_handle);
    if (!NT_SUCCESS(status)) {
        if (object)
            ObDereferenceObject(object);
        if (disconnect)
            ObDereferenceObject(disconnect);
        if (data)
            ObDereferenceObject(data);
        return status;
    }
    ETW_CONSUMER *c = object;
    InitializeListHead(&c->Link);
    c->Process = PsGetCurrentProcess();
    ObReferenceObject(c->Process);
    c->ProcessHandle = process_handle;
    c->Wow64 = PspIsWow64Process(c->Process);
    c->Disconnect = disconnect;
    c->Data = data;
    c->SpaceSize = get32(block, RC_SPACE_SIZE);
    c->Space = get64(block, RC_SPACE);
    c->Bitmap = get64(block, RC_BITMAP);
    c->List = get64(block, RC_LIST);
    c->Count = get64(block, RC_COUNT);
    c->EventsLost = get64(block, RC_EVENTS_LOST);
    c->BuffersLost = get64(block, RC_BUFFERS_LOST);
    lock();
    ETW_SESSION *s = session_by_id(get32(block, RC_LOGGER));
    if (!s || !(s->LogFileMode & MODE_REAL_TIME)) {
        status = STATUS_INVALID_PARAMETER;
    } else {
        c->Session = s;
        InsertTailList(&s->Consumers, &c->Link);
        s->ConsumerCount++;
    }
    unlock();
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(object);
        return status;
    }
    HANDLE handle;
    status = ObInsertObjectNamed(object, nullptr, ETW_CONSUMER_ALL_ACCESS, KeGetPreviousMode(), &handle);
    if (!NT_SUCCESS(status))
        return status;
    LARGE_INTEGER now;
    KeQuerySystemTime(&now);
    put64(block, RC_HANDLE, (ULONG64)(ULONG_PTR)handle);
    put64(block, RC_START_TIME, (ULONG64)now.QuadPart);
    put64(block, RC_START_QPC, qpc());
    ULONG size = RC_SIZE;
    if (!NT_SUCCESS(KiCopyToUser(out, block, RC_SIZE))) {
        NtClose(handle);
        return STATUS_ACCESS_VIOLATION;
    }
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    KeSetEvent(&g_wake, 0, FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS realtime_disconnect(PVOID in, ULONG in_len)
{
    ULONG64 value;
    if (in_len < sizeof(value))
        return STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(KiCopyFromUser(&value, in, sizeof(value))))
        return STATUS_ACCESS_VIOLATION;
    PVOID object;
    NTSTATUS status = ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)value, 0, g_consumer_type, KeGetPreviousMode(),
                                                &object, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    ETW_CONSUMER *c = object;
    lock();
    if (c->Session) {
        RemoveEntryList(&c->Link);
        InitializeListHead(&c->Link);
        c->Session->ConsumerCount--;
        c->Session = nullptr;
    }
    unlock();
    KeSetEvent(c->Disconnect, 0, FALSE);
    ObDereferenceObject(object);
    return STATUS_SUCCESS;
}

/* the clock of the machine at once, the system time and the performance counter, as a pair. */
static NTSTATUS reference_time(PVOID out, ULONG out_len, PULONG returned)
{
    if (out_len < 16)
        return STATUS_INVALID_PARAMETER;
    LARGE_INTEGER now;
    KeQuerySystemTime(&now);
    ULONG64 pair[2] = {(ULONG64)now.QuadPart, qpc()};
    ULONG size = sizeof(pair);
    if (!NT_SUCCESS(KiCopyToUser(out, pair, sizeof(pair))))
        return STATUS_ACCESS_VIOLATION;
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    return STATUS_SUCCESS;
}

/*
 * a session of mime fills one buffer at a time whatever processor writes, so it uses one processor's worth of buffers,
 * as a session without per processor buffering does on windows. a consumer then waits for no other stream.
 */
static NTSTATUS used_processor_count(PVOID in, ULONG in_len, PVOID out, ULONG out_len, PULONG returned)
{
    ULONG64 handle;
    if (in_len < sizeof(handle) || out_len < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(KiCopyFromUser(&handle, in, sizeof(handle))))
        return STATUS_ACCESS_VIOLATION;
    lock();
    BOOLEAN found = session_by_id((USHORT)handle) != nullptr;
    unlock();
    if (!found)
        return STATUS_WMI_INSTANCE_NOT_FOUND_;
    ULONG count = 1, size = sizeof(count);
    if (!NT_SUCCESS(KiCopyToUser(out, &count, sizeof(count))))
        return STATUS_ACCESS_VIOLATION;
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ the providers listed */

/* the answer of a list: the bytes it needs, those that fit copied out, too small when they do not all fit. */
static NTSTATUS answer_list(PVOID out, ULONG out_len, PULONG returned, const UCHAR *data, ULONG size)
{
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    if (size > out_len)
        return STATUS_BUFFER_TOO_SMALL;
    return size && !NT_SUCCESS(KiCopyToUser(out, data, size)) ? STATUS_ACCESS_VIOLATION : STATUS_SUCCESS;
}

/* EtwpUmglProviders, the providers of the user mode global logger, and the meta providers of the kernel's events. */
static const GUID g_fixed_providers[] = {
    {0xd781ca11, 0x61c0, 0x4387, {0xb8, 0x3d, 0xaf, 0x52, 0xd3, 0xd2, 0xdd, 0x6a}},
    {0xd3de60b2, 0xa663, 0x45d5, {0x98, 0x26, 0xa0, 0xa5, 0x94, 0x9d, 0x2c, 0xb0}},
    {0xc861d0e2, 0xa2c1, 0x4d36, {0x9f, 0x9c, 0x97, 0x0b, 0xab, 0x94, 0x3a, 0x12}},
    {0xbddad2c1, 0x52d1, 0x4aea, {0x94, 0xd6, 0xb3, 0xca, 0x92, 0x36, 0xf6, 0x2e}},
    {0x05867806, 0xc246, 0x43ef, {0xa1, 0x47, 0xe1, 0x7d, 0x2b, 0xdb, 0x14, 0x96}},
    {0x2cb15d1d, 0x5fc1, 0x11d2, {0xab, 0xe1, 0x00, 0xa0, 0xc9, 0x11, 0xf5, 0x18}},
    {0x222962ab, 0x6180, 0x4b88, {0xa8, 0x25, 0x34, 0x6b, 0x75, 0xf2, 0xa2, 0x4a}},
    {0x3ac66736, 0xcc59, 0x4cff, {0x81, 0x15, 0x8d, 0xf5, 0x0e, 0x39, 0x81, 0x6b}},
    {0x42695762, 0xea50, 0x497a, {0x90, 0x68, 0x5c, 0xbb, 0xb3, 0x5e, 0x0b, 0x95}},
    {0x3beef58a, 0x6e0f, 0x445d, {0xb2, 0xa4, 0x37, 0xab, 0x73, 0x7b, 0xd4, 0x7e}},
    {0xfcb9baaf, 0xe529, 0x4980, {0x92, 0xe9, 0xce, 0xd1, 0xa6, 0xaa, 0xdf, 0xdf}},
    {0xfef3a8b6, 0x318d, 0x4b67, {0xa9, 0x6a, 0x3b, 0x0f, 0x6b, 0x8f, 0x18, 0xfe}},
    {0xc6c5265f, 0xeae8, 0x4650, {0xaa, 0xe4, 0x9d, 0x48, 0x60, 0x3d, 0x85, 0x10}},
    {0xbafa072a, 0x918a, 0x4bed, {0xb6, 0x22, 0xbc, 0x15, 0x20, 0x97, 0x09, 0x8f}},
    {0xd4bbee17, 0xb545, 0x4888, {0x85, 0x8b, 0x74, 0x41, 0x69, 0x01, 0x5b, 0x25}},
    {0x3d5c43e3, 0x0f1c, 0x4202, {0xb8, 0x17, 0x17, 0x4c, 0x00, 0x70, 0xdc, 0x79}},
    {0xfbd09363, 0x9e22, 0x4661, {0xb8, 0xbf, 0xe7, 0xa3, 0x4b, 0x53, 0x5b, 0x8c}},
    {0x721ddfd3, 0xdacc, 0x4e1e, {0xb2, 0x6a, 0xa2, 0xcb, 0x31, 0xd4, 0x70, 0x5a}},
    {0x82958ca9, 0xb6cd, 0x47f8, {0xa3, 0xa8, 0x03, 0xae, 0x85, 0xa4, 0xbc, 0x24}},
    {0xfebd7460, 0x3d1d, 0x47eb, {0xaf, 0x49, 0xc9, 0xee, 0xb1, 0xe1, 0x46, 0xf2}},
    {0xc134884a, 0x32d5, 0x4488, {0x80, 0xe5, 0x14, 0xed, 0x7a, 0xbb, 0x82, 0x69}},
    {0x151f55dc, 0x467d, 0x471f, {0x83, 0xb5, 0x5f, 0x88, 0x9d, 0x46, 0xff, 0x66}},
    {0xbfeb0324, 0x1cee, 0x496f, {0xa4, 0x09, 0x2a, 0xc2, 0xb4, 0x8a, 0x63, 0x22}},
    {0x16156bd9, 0xfab4, 0x4cfa, {0xa2, 0x32, 0x89, 0xd1, 0x09, 0x90, 0x58, 0xe3}},
    {0x599a2a76, 0x4d91, 0x4910, {0x9a, 0xc7, 0x7d, 0x33, 0xf2, 0xe9, 0x7a, 0x6c}},
    {0x434286f7, 0x6f1b, 0x45bb, {0xb3, 0x7e, 0x95, 0xf6, 0x23, 0x04, 0x6c, 0x7c}},
    {0x4f061568, 0xe215, 0x499f, {0xab, 0x2e, 0xed, 0xa0, 0xae, 0x89, 0x0a, 0x5b}},
};

/* the one provider the guid list leaves out. */
static const GUID g_unlisted_provider = {0x3595ab5c, 0x042a, 0x4c8e, {0xb9, 0x42, 0x2d, 0x05, 0x9b, 0xfe, 0xb1, 0xb1}};

/* EtwpGetTraceGuidList: the guid of every provider registered or enabled, then the fixed ones. */
static NTSTATUS trace_guid_list(PVOID out, ULONG out_len, PULONG returned)
{
    lock();
    ULONG count = RTL_NUMBER_OF(g_fixed_providers);
    for (LIST_ENTRY *e = g_guids.Flink; e != &g_guids; e = e->Flink)
        count++;
    UCHAR *data = ExAllocatePool2(POOL_FLAG_NON_PAGED, count * sizeof(GUID), ETW_TAG);
    ULONG n = 0;
    for (LIST_ENTRY *e = g_guids.Flink; data && e != &g_guids; e = e->Flink) {
        const GUID *guid = &CONTAINING_RECORD(e, ETW_GUID_ENTRY, Link)->Guid;
        if (memcmp(guid, &g_unlisted_provider, sizeof(GUID)))
            memcpy(data + sizeof(GUID) * n++, guid, sizeof(GUID));
    }
    if (data)
        memcpy(data + sizeof(GUID) * n, g_fixed_providers, sizeof(g_fixed_providers));
    n += RTL_NUMBER_OF(g_fixed_providers);
    unlock();
    if (!data)
        return STATUS_NO_MEMORY;
    NTSTATUS status = answer_list(out, out_len, returned, data, n * sizeof(GUID));
    if (data)
        ExFreePool(data);
    return status;
}

/* TRACE_ENABLE_INFO: the state, level, session, properties and keywords of one enable. */
static ULONG put_enable(UCHAR *at, const ETW_ENABLE *en, BOOLEAN legacy)
{
    memset(at, 0, 32);
    put32(at, 0, 1);
    at[4] = en->Level;
    put16(at, 6, en->Logger);
    ULONG property = en->Property;
    if (!(property & EVENT_ENABLE_PROPERTY_IGNORE_KEYWORD_0))
        property |= EVENT_ENABLE_PROPERTY_ENABLE_KEYWORD_0;
    put32(at, 8, legacy ? en->Property & ~(EVENT_ENABLE_PROPERTY_IGNORE_KEYWORD_0 | EVENT_ENABLE_PROPERTY_ENABLE_KEYWORD_0)
                        : property);
    put64(at, 16, en->Any);
    put64(at, 24, legacy ? 0 : en->All);
    return 32;
}

#define INSTANCE_PRE_ENABLE 2
#define INSTANCE_LEGACY 1

/*
 * EtwpGetTraceGuidInfo, measured on windows 11: TRACE_GUID_INFO, then a TRACE_PROVIDER_INSTANCE_INFO with its
 * TRACE_ENABLE_INFO records for each registration and the enables that reach its process, then, while sessions enable
 * the provider, one of process 0 with all of them for the providers yet to register and one for the classic ones.
 */
static NTSTATUS trace_guid_info(PVOID in, ULONG in_len, PVOID out, ULONG out_len, PULONG returned)
{
    GUID guid;
    if (in_len != sizeof(guid))
        return STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(KiCopyFromUser(&guid, in, sizeof(guid))))
        return STATUS_ACCESS_VIOLATION;
    lock();
    ETW_GUID_ENTRY *g = find_guid(&guid, FALSE);
    if (!g) {
        unlock();
        return STATUS_WMI_GUID_NOT_FOUND_;
    }
    ULONG enables = 0, registrations = 0;
    for (LIST_ENTRY *e = g->Enables.Flink; e != &g->Enables; e = e->Flink)
        enables++;
    for (LIST_ENTRY *e = g->Registrations.Flink; e != &g->Registrations; e = e->Flink)
        registrations++;
    ULONG size = 8 + registrations * (16 + 32 * enables) + (enables ? 2 * (16 + 32 * enables) : 0);
    UCHAR *data = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, ETW_TAG);
    if (!data) {
        unlock();
        return STATUS_NO_MEMORY;
    }
    memset(data, 0, size);
    ULONG at = 8, instances = 0, last = 0;
    for (LIST_ENTRY *e = g->Registrations.Flink; e != &g->Registrations; e = e->Flink) {
        ETW_REGISTRATION *r = CONTAINING_RECORD(e, ETW_REGISTRATION, GuidLink);
        ULONG start = at, count = 0;
        at += 16;
        for (LIST_ENTRY *x = g->Enables.Flink; x != &g->Enables; x = x->Flink) {
            ETW_ENABLE *en = CONTAINING_RECORD(x, ETW_ENABLE, Link);
            if (enable_covers(en, r)) {
                at += put_enable(data + at, en, FALSE);
                count++;
            }
        }
        put32(data, start + 4, count);
        put32(data, start + 8, (ULONG)(ULONG_PTR)r->ProcessId);
        if (instances++)
            put32(data, last, start - last);
        last = start;
    }
    for (ULONG kind = 0; enables && kind < 2; kind++) {
        ULONG start = at;
        at += 16;
        for (LIST_ENTRY *x = g->Enables.Flink; x != &g->Enables; x = x->Flink)
            at += put_enable(data + at, CONTAINING_RECORD(x, ETW_ENABLE, Link), kind == 1);
        put32(data, start + 4, enables);
        put32(data, start + 12, INSTANCE_PRE_ENABLE | (kind ? INSTANCE_LEGACY : 0));
        if (instances++)
            put32(data, last, start - last);
        last = start;
    }
    put32(data, 0, instances);
    unlock();
    NTSTATUS status = answer_list(out, out_len, returned, data, at);
    ExFreePool(data);
    return status;
}

/*
 * TRACE_GUID_PROPERTIES of 36 bytes for each provider, as EnumerateTraceGuids lists them: the first enable of each.
 * windows adds the providers of the user mode global logger that a session enables, which mime has not.
 */
static NTSTATUS enumerate_trace_guids(PVOID out, ULONG out_len, PULONG returned)
{
    lock();
    ULONG count = 0;
    for (LIST_ENTRY *e = g_guids.Flink; e != &g_guids; e = e->Flink)
        count++;
    UCHAR *data = count ? ExAllocatePool2(POOL_FLAG_NON_PAGED, count * 36, ETW_TAG) : nullptr;
    ULONG n = 0;
    for (LIST_ENTRY *e = g_guids.Flink; data && e != &g_guids; e = e->Flink, n++) {
        ETW_GUID_ENTRY *g = CONTAINING_RECORD(e, ETW_GUID_ENTRY, Link);
        UCHAR *at = data + 36 * n;
        memset(at, 0, 36);
        memcpy(at, &g->Guid, sizeof(GUID));
        if (!IsListEmpty(&g->Enables)) {
            ETW_ENABLE *en = CONTAINING_RECORD(g->Enables.Flink, ETW_ENABLE, Link);
            put32(at, 20, en->Logger);
            put32(at, 24, en->Level);
            put32(at, 28, (ULONG)en->Any);
            at[32] = 1;
        }
    }
    unlock();
    if (count && !data)
        return STATUS_NO_MEMORY;
    NTSTATUS status = answer_list(out, out_len, returned, data, n * 36);
    if (data)
        ExFreePool(data);
    return status;
}

/* ------------------------------------------------------------------ events */

static BOOLEAN wants(const ETW_ENABLE *e, USHORT id, UCHAR level, ULONG64 keyword)
{
    if (e->IdFilter) {
        BOOLEAN listed = FALSE;
        for (USHORT k = 0; k < e->IdCount && !listed; k++)
            listed = e->Ids[k] == id;
        if (listed != e->IdIn)
            return FALSE;
    }
    if (e->Level && level > e->Level)
        return FALSE;
    if (!keyword)
        return !(e->Property & EVENT_ENABLE_PROPERTY_IGNORE_KEYWORD_0);
    return (!e->Any || (keyword & e->Any)) && (keyword & e->All) == e->All;
}

/* appends the record to the current buffer of the session, sealing it for a new one when it does not fit. */
static void append(ETW_SESSION *s, const UCHAR *record, ULONG size)
{
    ULONG room = s->BufferKb * 1024;
    ULONG aligned = (size + 7) & ~7u;
    if (aligned > room - BUFFER_HEADER_SIZE) {
        s->EventsLost++;
        return;
    }
    if (s->Current && s->Current->Offset + aligned > room) {
        seal(s, s->Current);
        s->Current = nullptr;
        KeSetEvent(&g_wake, 0, FALSE);
    }
    if (!s->Current && !(s->Current = new_buffer(s))) {
        s->EventsLost++;
        return;
    }
    memcpy(s->Current->Data + s->Current->Offset, record, size);
    /* EVENT_HEADER_FLAG_PRIVATE_SESSION, as the events of a private logger have it. */
    if (s->LogFileMode & MODE_PRIVATE_LOGGER)
        put16(s->Current->Data, s->Current->Offset + 4, get16(s->Current->Data, s->Current->Offset + 4) | 0x2);
    memset(s->Current->Data + s->Current->Offset + size, 0, aligned - size);
    s->Current->Offset += aligned;
}

/*
 * EventWrite: the block of 120 bytes holds the descriptor, the activity, a related activity and the descriptors of the
 * data. the record is an EVENT_HEADER, a related activity as an extended item, then the data, written to each session
 * that enables the provider for the level and keyword in this process.
 */
static NTSTATUS write_event(ETW_REGISTRATION *r, PVOID object, const UCHAR *block);

/* the guid entry an event is written under. a write with no registration finds it again under each lock. */
static ETW_GUID_ENTRY *guid_of(ETW_REGISTRATION *r, PVOID object)
{
    return object ? r->Guid : find_guid(&r->Provider, FALSE);
}

NTSTATUS NTAPI NtTraceEvent(HANDLE handle, ULONG flags, ULONG length, PVOID data)
{
    if ((flags & 0xFF00) != TE_TYPE_EVENT && (flags & 0xFF00) != TE_TYPE_EVENT_NO_REGISTRATION)
        return STATUS_SUCCESS;
    UCHAR block[TE_SIZE];
    if (length < TE_SIZE || !NT_SUCCESS(KiCopyFromUser(block, data, TE_SIZE)))
        return STATUS_INVALID_PARAMETER;
    if ((flags & 0xFF00) == TE_TYPE_EVENT_NO_REGISTRATION) {
        /* EtwEventWriteNoRegistration: the handle is the address of the provider's guid. */
        ETW_REGISTRATION r = {};
        if (!NT_SUCCESS(KiCopyFromUser(&r.Provider, handle, sizeof(GUID))))
            return STATUS_INVALID_PARAMETER;
        PEPROCESS process = PsCurrentProcess();
        r.Wow64 = PspIsWow64Process(process);
        r.ProcessId = PsGetCurrentProcessId();
        ULONG chars = process->ImagePath.Length / sizeof(WCHAR), start = chars;
        while (start && process->ImagePath.Buffer[start - 1] != '\\')
            start--;
        for (ULONG i = 0; i + 1 < ETW_IMAGE_CHARS && start + i < chars; i++)
            r.Image[i] = process->ImagePath.Buffer[start + i];
        return write_event(&r, nullptr, block);
    }
    PVOID object;
    NTSTATUS status = ObReferenceObjectByHandle(handle, 0x800, g_registration_type, KeGetPreviousMode(), &object, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    status = write_event(object, object, block);
    ObDereferenceObject(object);
    return status;
}

static NTSTATUS write_event(ETW_REGISTRATION *r, PVOID object, const UCHAR *block)
{
    NTSTATUS status = STATUS_SUCCESS;
    UCHAR level = block[TE_LEVEL];
    USHORT id = get16(block, TE_DESCRIPTOR);
    ULONG64 keyword = get64(block, TE_KEYWORD);
    lock();
    BOOLEAN any = FALSE;
    ETW_GUID_ENTRY *g = guid_of(r, object);
    for (LIST_ENTRY *e = g ? g->Enables.Flink : nullptr; g && e != &g->Enables && !any; e = e->Flink) {
        ETW_ENABLE *en = CONTAINING_RECORD(e, ETW_ENABLE, Link);
        any = session_by_id(en->Logger) && enable_covers(en, r) && wants(en, id, level, keyword);
    }
    unlock();
    if (!any)
        return STATUS_SUCCESS;
    ULONG count = get32(block, TE_DATA_COUNT);
    ULONG64 descriptors = get64(block, TE_DATA);
    BOOLEAN related = block[TE_HAS_RELATED] != 0;
    ULONG header = EVENT_HEADER_SIZE + (related ? 8 + 16 : 0);
    if (count > ETW_MAX_DATA_DESCRIPTORS) {
        return STATUS_INVALID_PARAMETER;
    }
    struct {
        ULONG64 Ptr;
        ULONG Size, Reserved;
    } desc[ETW_MAX_DATA_DESCRIPTORS];
    ULONG total = header;
    if (count && !NT_SUCCESS(KiCopyFromUser(desc, (PVOID)(ULONG_PTR)descriptors, count * sizeof(desc[0])))) {
        return STATUS_INVALID_PARAMETER;
    }
    for (ULONG i = 0; i < count; i++) {
        total += desc[i].Size;
        if (total > 0xFFFF) {
            return STATUS_INTEGER_OVERFLOW;
        }
    }
    UCHAR *record = ExAllocatePool2(POOL_FLAG_PAGED, total, ETW_TAG);
    if (!record)
        return STATUS_NO_MEMORY;
    memset(record, 0, header);
    put16(record, 0, (USHORT)total);
    put16(record, 2, r->Wow64 ? HEADER_TYPE_EVENT32 : HEADER_TYPE_EVENT64);
    put16(record, 4, EVENT_FLAG_PROCESSOR_INDEX | (related ? EVENT_FLAG_EXTENDED_INFO : 0));
    memcpy(record + 6, block + TE_PROPERTY, 2);
    put32(record, 8, (ULONG)(ULONG_PTR)PsGetCurrentThreadId());
    put32(record, 12, (ULONG)(ULONG_PTR)PsGetCurrentProcessId());
    put64(record, 16, qpc());
    memcpy(record + 24, &r->Provider, sizeof(GUID));
    memcpy(record + 40, block + TE_DESCRIPTOR, 16);
    memcpy(record + 64, block + TE_ACTIVITY, 16);
    if (related) {
        put16(record, EVENT_HEADER_SIZE, 8 + 16);
        put16(record, EVENT_HEADER_SIZE + 2, EXT_RELATED_ACTIVITYID);
        put16(record, EVENT_HEADER_SIZE + 4, 0);
        put16(record, EVENT_HEADER_SIZE + 6, 16);
        memcpy(record + EVENT_HEADER_SIZE + 8, block + TE_RELATED, 16);
    }
    ULONG at = header;
    for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
        if (desc[i].Size && !NT_SUCCESS(KiCopyFromUser(record + at, (PVOID)(ULONG_PTR)desc[i].Ptr, desc[i].Size)))
            status = STATUS_INVALID_PARAMETER;
        at += desc[i].Size;
    }
    if (NT_SUCCESS(status)) {
        lock();
        g = guid_of(r, object);
        for (LIST_ENTRY *e = g ? g->Enables.Flink : nullptr; g && e != &g->Enables; e = e->Flink) {
            ETW_ENABLE *en = CONTAINING_RECORD(e, ETW_ENABLE, Link);
            ETW_SESSION *s = session_by_id(en->Logger);
            if (s && enable_covers(en, r) && wants(en, id, level, keyword))
                append(s, record, total);
        }
        unlock();
    }
    ExFreePool(record);
    return status;
}

/* an event of a provider the kernel writes with no registration and no data, as EtwWrite of a provider it registers. */
void EtwWriteProviderEvent(const GUID *provider)
{
    ETW_REGISTRATION r = {};
    r.Provider = *provider;
    PEPROCESS process = PsCurrentProcess();
    r.Wow64 = PspIsWow64Process(process);
    r.ProcessId = PsGetCurrentProcessId();
    UCHAR block[TE_SIZE] = {};
    write_event(&r, nullptr, block);
}

/* ------------------------------------------------------------------ kernel providers */

/*
 * the registration EtwRegister of etwkm.c makes: one of no process, which every session that enables the guid reaches.
 * the enable it starts with is queued as later ones are, and its callback runs once the lock is released.
 */
PVOID EtwpRegisterKernelProvider(const GUID *provider, PVOID kernel)
{
    ETW_REGISTRATION *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), ETW_TAG);
    if (!r)
        return nullptr;
    r->Provider = *provider;
    r->Kernel = kernel;
    lock();
    r->Guid = find_guid(provider, TRUE);
    BOOLEAN linked = r->Guid != nullptr;
    if (linked) {
        InsertTailList(&r->Guid->Registrations, &r->GuidLink);
        UCHAR packet[NP_ENABLE_SIZE];
        if (build_enable_packet(r, 0, 1, nullptr, packet))
            notify(r, packet);
    }
    unlock();
    if (!linked) {
        ExFreePool(r);
        return nullptr;
    }
    return r;
}

/* no enable is queued for the provider once this returns. */
void EtwpUnregisterKernelProvider(PVOID registration)
{
    ETW_REGISTRATION *r = registration;
    lock();
    RemoveEntryList(&r->GuidLink);
    drop_guid_if_unused(r->Guid);
    unlock();
    ExFreePool(r);
}

/*
 * a record a kernel provider wrote, an EVENT_HEADER and what follows it: each session that enables its provider takes
 * it when it wants the event, as it takes those of user mode.
 */
void EtwpLogKernelEvent(const UCHAR *record)
{
    ETW_REGISTRATION r = {.Kernel = (PVOID)record};
    memcpy(&r.Provider, record + 24, sizeof(GUID));
    USHORT id = get16(record, 40);
    UCHAR level = record[44];
    ULONG64 keyword = get64(record, 48);
    lock();
    ETW_GUID_ENTRY *g = find_guid(&r.Provider, FALSE);
    for (LIST_ENTRY *e = g ? g->Enables.Flink : nullptr; g && e != &g->Enables; e = e->Flink) {
        ETW_ENABLE *en = CONTAINING_RECORD(e, ETW_ENABLE, Link);
        ETW_SESSION *s = session_by_id(en->Logger);
        if (s && enable_covers(en, &r) && wants(en, id, level, keyword))
            append(s, record, get16(record, 0));
    }
    unlock();
}

/* wakes the logger thread, which takes the events written above APC_LEVEL. callable up to DISPATCH_LEVEL. */
void EtwpWakeLogger(void)
{
    KeSetEvent(&g_wake, 0, FALSE);
}

/* enables, disables, or captures state for a provider on a logger session from kernel mode (EtwEnableTrace). */
NTSTATUS EtwpEnableProvider(USHORT logger, const GUID *provider, ULONG control, UCHAR level, ULONG64 match_any,
                            ULONG64 match_all, ULONG property)
{
    if (!provider || control > 2)
        return STATUS_INVALID_PARAMETER;
    if (logger & 0x8000)
        return STATUS_NOT_SUPPORTED;
    NTSTATUS status = STATUS_SUCCESS;
    ETW_ENABLE wanted = {
        .Logger = logger,
        .Level = level,
        .Property = property,
        .Any = match_any,
        .All = match_all,
    };
    lock();
    if (!session_by_id(logger)) {
        status = STATUS_WMI_INSTANCE_NOT_FOUND_;
    } else {
        ETW_GUID_ENTRY *g = find_guid(provider, control == 1);
        ETW_ENABLE *current = nullptr;
        for (LIST_ENTRY *e = g ? g->Enables.Flink : nullptr; g && e != &g->Enables && !current; e = e->Flink)
            if (CONTAINING_RECORD(e, ETW_ENABLE, Link)->Logger == logger)
                current = CONTAINING_RECORD(e, ETW_ENABLE, Link);
        if (control == 1 && g) {
            if (!current && (current = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*current), ETW_TAG)))
                InsertTailList(&g->Enables, &current->Link);
            if (current) {
                LIST_ENTRY link = current->Link;
                *current = wanted;
                current->Link = link;
                notify_guid(g, logger, 1, provider, current);
            } else {
                status = STATUS_NO_MEMORY;
            }
        } else if (control == 0 && current) {
            ETW_ENABLE gone = *current;
            RemoveEntryList(&current->Link);
            ExFreePool(current);
            notify_guid(g, logger, 0, provider, &gone);
            drop_guid_if_unused(g);
        } else if (control == 2 && current) {
            notify_guid(g, logger, 2, provider, current);
        }
    }
    unlock();
    return status;
}

BOOLEAN EtwpHasSession(USHORT logger)
{
    return logger && logger < ETW_SESSION_SLOTS &&
           __atomic_load_n(&g_sessions[logger], __ATOMIC_ACQUIRE) != nullptr;
}

/* routes a trace message record directly to a specific logger session (WmiTraceMessageVa). */
NTSTATUS EtwpLogSessionEvent(USHORT logger, const UCHAR *record)
{
    NTSTATUS status = STATUS_SUCCESS;
    lock();
    ETW_SESSION *s = session_by_id(logger);
    if (!s)
        status = STATUS_INVALID_HANDLE;
    else
        append(s, record, get16(record, 0));
    unlock();
    return status;
}

/* ------------------------------------------------------------------ */

void ExpInitializeEtw(void)
{
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = ETW_REGISTRATION_ALL_ACCESS;
    init.DeleteProcedure = registration_delete;
    ObSetGenericMapping(&init, 0, ETW_REGISTRATION_ALL_ACCESS, 0, ETW_REGISTRATION_ALL_ACCESS);
    g_registration_type = ObCreateObjectType(L"EtwRegistration", &init);
    OBJECT_TYPE_INITIALIZER consumer = {};
    consumer.ValidAccessMask = ETW_CONSUMER_ALL_ACCESS;
    consumer.DeleteProcedure = consumer_delete;
    ObSetGenericMapping(&consumer, 0, ETW_CONSUMER_ALL_ACCESS, 0, ETW_CONSUMER_ALL_ACCESS);
    g_consumer_type = ObCreateObjectType(L"EtwConsumer", &consumer);
    KeInitializeGuardedMutex(&g_lock);
    InitializeListHead(&g_guids);
    InitializeListHead(&g_processes);
    KeInitializeEvent(&g_wake, SynchronizationEvent, FALSE);
}

/* the logger thread and the cleanup of exiting processes start once threads can be made. */
void ExpStartEtw(void)
{
    PsSetCreateProcessNotifyRoutine(process_notify, FALSE);
    HANDLE thread;
    if (NT_SUCCESS(PsCreateSystemThread(&thread, 0, nullptr, nullptr, nullptr, logger_thread, nullptr))) {
        PVOID object;
        if (NT_SUCCESS(ObReferenceObjectByHandle(thread, 0, PsThreadTypeObject, KernelMode, &object, nullptr)))
            g_logger_thread = object;
        ZwClose(thread);
    }
}

NTSTATUS NTAPI NtTraceControl(ULONG code, PVOID in, ULONG in_len, PVOID out, ULONG out_len, PULONG returned)
{
    /* wow64 marks the calls of 32-bit programs with the high bit. */
    BOOLEAN wow64 = (code & ETW_WOW64_CALLER) != 0;
    switch (code & ~ETW_WOW64_CALLER) {
    case ETW_START_LOGGER:
    case ETW_STOP_LOGGER:
    case ETW_QUERY_LOGGER:
    case ETW_UPDATE_LOGGER:
    case ETW_FLUSH_LOGGER:
        return logger_control(code & ~ETW_WOW64_CALLER, in, in_len, out, out_len, returned, wow64);
    case ETW_REALTIME_CONNECT:
        return realtime_connect(in, in_len, out, out_len, returned);
    case ETW_REALTIME_DISCONNECT:
        return realtime_disconnect(in, in_len);
    case ETW_REGISTER_PROVIDER:
        return register_provider(in, in_len, out, out_len, returned, wow64);
    case ETW_RECEIVE_NOTIFICATION:
        return receive_notification(out, out_len, returned, wow64);
    case ETW_SEND_DATA_BLOCK:
        return send_data_block(in, in_len, out, out_len, returned);
    case ETW_REFERENCE_TIME:
        return reference_time(out, out_len, returned);
    case ETW_TRACE_GUID_LIST:
        return trace_guid_list(out, out_len, returned);
    case ETW_TRACE_GUID_INFO:
        return trace_guid_info(in, in_len, out, out_len, returned);
    case ETW_ENUMERATE_TRACE_GUIDS:
        return enumerate_trace_guids(out, out_len, returned);
    case ETW_SET_NOTIFICATION_EVENT:
        return set_notification_event(in, in_len);
    case ETW_USED_PROCESSOR_COUNT:
        return used_processor_count(in, in_len, out, out_len, returned);
    case ETW_MAX_LOGGERS_CODE: {
        ULONG max = ETW_MAX_LOGGERS, size = sizeof(max);
        if (out_len < sizeof(max))
            return STATUS_BUFFER_TOO_SMALL;
        if (!NT_SUCCESS(KiCopyToUser(out, &max, sizeof(max))))
            return STATUS_ACCESS_VIOLATION;
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        return STATUS_SUCCESS;
    }
    default:
        return STATUS_NOT_SUPPORTED;
    }
}

/*
 * a buffer a driver filled itself, handed to a session that takes such buffers. mime's sessions fill their own and
 * take none from outside.
 */
NTSTATUS NTAPI EtwSendTraceBuffer(USHORT logger, PVOID buffer, ULONG lost, ULONG64 context1, ULONG64 context2)
{
    if (logger >= ETW_MAX_LOGGERS)
        return STATUS_INVALID_HANDLE;
    if (!session_by_id(logger))
        return (NTSTATUS)0xC0000296L; /* STATUS_WMI_INSTANCE_NOT_FOUND. */
    return STATUS_INVALID_HANDLE;
}
