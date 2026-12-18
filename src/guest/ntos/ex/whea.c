#include "../ntos.h"

/*
 * the windows hardware error architecture of the kernel: the table of error sources, the configuration of each type of
 * source, the reports drivers raise and the error records they become. pshed finalizes and bugchecks as on windows.
 * nothing listens to whea events here, so a corrected or informational record is built and let go.
 */

#define WHEA_TAG KI_TAG('W', 'h', 'e', 'a')
#define WHEA_DD_TAG KI_TAG('W', 'H', 'E', 'A')
#define WHEA_SIGNATURE 0x41454857u /* "WHEA" */
#define WHEA_LOG_SIGNATURE 0x674C6857u /* "WhLg" */
#define WHEA_LOG_OWNER 0x4C4E474Bu
#define WHEA_CPER_SIGNATURE 0x52455043u /* "CPER" */

#define WHEA_UNCORRECTABLE_ERROR 0x124
#define WHEA_INTERNAL_ERROR 0x122

#ifndef STATUS_DEVICE_DOES_NOT_EXIST
#define STATUS_DEVICE_DOES_NOT_EXIST ((NTSTATUS)0xC00000C0L)
#endif
#ifndef STATUS_INVALID_PARAMETER_2
#define STATUS_INVALID_PARAMETER_2 ((NTSTATUS)0xC00000F0L)
#endif
#define STATUS_WHEA_HANDLES_OPEN ((NTSTATUS)0xC0000708L)

enum {
    WheaErrSevRecoverable = 0,
    WheaErrSevFatal = 1,
    WheaErrSevCorrected = 2,
    WheaErrSevInformational = 3,
};

enum {
    WheaErrSrcStateStopped = 1,
    WheaErrSrcStateStarted = 2,
    WheaErrSrcStateRemoved = 3,
    WheaErrSrcStateRemovePending = 4,
};

#define WHEA_TYPE_DEVICE_DRIVER 16
#define WHEA_TYPE_MAX 18
#define WHEA_DATA_FORMAT_GENERIC 7
#define WHEA_SOURCE_FLAG_OVERRIDE 0x40000000u

/* the severity bits of a packet a device driver report raises: a fatal one of its own, or one that never stops. */
#define WHEA_SEVERITY_DRIVER_FATAL 0x40000000u
#define WHEA_SEVERITY_NO_BUGCHECK 0x80000000u

#define WHEA_PACKET_PREVIOUS_ERROR 0x1

#pragma pack(push, 1)

typedef struct WHEA_DEVICE_DRIVER_DESCRIPTOR {
    USHORT Type;
    BOOLEAN Enabled;
    UCHAR Reserved;
    GUID SourceGuid;
    USHORT LogTag;
    USHORT Reserved2;
    ULONG PacketLength;
    ULONG PacketCount;
    PUCHAR PacketBuffer;
    PVOID Initialize;
    PVOID Uninitialize;
    PVOID Correct;
    GUID CreatorId;
    GUID PartitionId;
    ULONG MaxSectionDataLength;
    ULONG MaxSectionsPerReport;
    PUCHAR PacketStateBuffer;
    LONG OpenHandles;
} WHEA_DEVICE_DRIVER_DESCRIPTOR;

typedef struct WHEA_ERROR_SOURCE_DESCRIPTOR {
    ULONG Length;
    ULONG Version;
    ULONG Type;
    ULONG State;
    ULONG MaxRawDataLength;
    ULONG NumRecordsToPreallocate;
    ULONG MaxSectionsPerRecord;
    ULONG ErrorSourceId;
    ULONG PlatformErrorSourceId;
    ULONG Flags;
    union {
        WHEA_DEVICE_DRIVER_DESCRIPTOR DeviceDriver;
        UCHAR Bytes[932];
    } Info;
} WHEA_ERROR_SOURCE_DESCRIPTOR, *PWHEA_ERROR_SOURCE_DESCRIPTOR;

typedef struct WHEA_ERROR_SOURCE_CONFIGURATION_DEVICE_DRIVER {
    ULONG Version;
    GUID SourceGuid;
    USHORT LogTag;
    UCHAR Reserved[6];
    PVOID Initialize;
    PVOID Uninitialize;
    ULONG MaxSectionDataLength;
    ULONG MaxSectionsPerReport;
    GUID CreatorId;
    GUID PartitionId;
} WHEA_ERROR_SOURCE_CONFIGURATION_DEVICE_DRIVER;

typedef struct WHEA_ERROR_SOURCE_CONFIGURATION_DEVICE_DRIVER_V1 {
    ULONG Version;
    GUID SourceGuid;
    USHORT LogTag;
    UCHAR Reserved[6];
    PVOID Initialize;
    PVOID Uninitialize;
} WHEA_ERROR_SOURCE_CONFIGURATION_DEVICE_DRIVER_V1;

typedef struct WHEA_ERROR_PACKET_V2 {
    ULONG Signature;
    ULONG Version;
    ULONG Length;
    ULONG Flags;
    ULONG ErrorType;
    ULONG ErrorSeverity;
    ULONG ErrorSourceId;
    ULONG ErrorSourceType;
    GUID NotifyType;
    ULONG64 Context;
    ULONG DataFormat;
    ULONG Reserved1;
    ULONG DataOffset;
    ULONG DataLength;
    ULONG PshedDataOffset;
    ULONG PshedDataLength;
} WHEA_ERROR_PACKET_V2, *PWHEA_ERROR_PACKET_V2;

/* the generic error status block a generic packet carries, then its entries. */
typedef struct WHEA_GENERIC_ERROR {
    ULONG BlockStatus; /* the count of entries in bits 4 to 13. */
    ULONG RawDataOffset;
    ULONG RawDataLength;
    ULONG DataLength;
    ULONG ErrorSeverity;
} WHEA_GENERIC_ERROR, *PWHEA_GENERIC_ERROR;

typedef struct WHEA_GENERIC_ERROR_DATA_ENTRY {
    GUID SectionType;
    ULONG ErrorSeverity;
    USHORT Revision;
    UCHAR ValidBits;
    UCHAR Flags;
    ULONG ErrorDataLength;
    GUID FRUId;
    CHAR FRUText[20];
    ULONG64 Timestamp; /* revision 3 and up only. */
} WHEA_GENERIC_ERROR_DATA_ENTRY;

typedef struct WHEA_ERROR_RECORD_SECTION_DESCRIPTOR {
    ULONG SectionOffset;
    ULONG SectionLength;
    USHORT Revision;
    UCHAR ValidBits;
    UCHAR Reserved;
    ULONG Flags;
    GUID SectionType;
    GUID FRUId;
    ULONG SectionSeverity;
    CHAR FRUText[20];
} WHEA_ERROR_RECORD_SECTION_DESCRIPTOR;

typedef struct WHEA_ERROR_RECORD_HEADER {
    ULONG Signature;
    USHORT Revision;
    ULONG SignatureEnd;
    USHORT SectionCount;
    ULONG Severity;
    ULONG ValidBits;
    ULONG Length;
    ULONG64 Timestamp;
    GUID PlatformId;
    GUID PartitionId;
    GUID CreatorId;
    GUID NotifyType;
    ULONG64 RecordId;
    ULONG Flags;
    ULONG64 PersistenceInfo;
    UCHAR Reserved[12];
} WHEA_ERROR_RECORD_HEADER, *PWHEA_ERROR_RECORD_HEADER;

typedef struct WHEA_ERROR_RECORD {
    WHEA_ERROR_RECORD_HEADER Header;
    WHEA_ERROR_RECORD_SECTION_DESCRIPTOR SectionDescriptor[];
} WHEA_ERROR_RECORD, *PWHEA_ERROR_RECORD;

typedef struct WHEA_DRIVER_BUFFER_SET {
    ULONG Version;
    PUCHAR Data;
    ULONG DataSize;
    GUID *SectionTypeGuid;
    PUCHAR SectionFriendlyName;
    PUCHAR Flags;
} WHEA_DRIVER_BUFFER_SET, *PWHEA_DRIVER_BUFFER_SET;

/* what follows the data of a device driver packet: its log data, read back when the report becomes a bugcheck. */
typedef struct WHEA_DD_PACKET_TAIL {
    UCHAR LogData[72];
    const GUID *SourceGuid;
    ULONG64 BugCheckParameter;
    ULONG LogDataLength;
    USHORT LogTag;
} WHEA_DD_PACKET_TAIL;

/* the internal events of whea: a header, then PayloadLength bytes. */
typedef struct WHEA_EVENT_LOG_ENTRY {
    ULONG Signature;
    ULONG Version;
    ULONG Length;
    ULONG Type;
    ULONG OwnerTag;
    ULONG Id;
    ULONG Flags;
    ULONG PayloadLength;
} WHEA_EVENT_LOG_ENTRY, *PWHEA_EVENT_LOG_ENTRY;

typedef struct WHEA_ERROR_SOURCE_CONFIGURATION {
    ULONG Flags;
    PVOID Correct;
    PVOID Initialize;
    PVOID CreateRecord;
    PVOID Recover;
    PVOID Uninitialize;
} WHEA_ERROR_SOURCE_CONFIGURATION, *PWHEA_ERROR_SOURCE_CONFIGURATION;

#pragma pack(pop)

MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_SOURCE_DESCRIPTOR) == 972, "WHEA_ERROR_SOURCE_DESCRIPTOR");
MIME_STATIC_ASSERT(offsetof(WHEA_ERROR_SOURCE_DESCRIPTOR, Info.DeviceDriver.OpenHandles) == 152, "OpenHandles");
MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_SOURCE_CONFIGURATION_DEVICE_DRIVER) == 84, "configuration dd");
MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_SOURCE_CONFIGURATION_DEVICE_DRIVER_V1) == 44, "configuration dd v1");
MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_PACKET_V2) == 80, "WHEA_ERROR_PACKET_V2");
MIME_STATIC_ASSERT(sizeof(WHEA_GENERIC_ERROR_DATA_ENTRY) == 72, "generic entry");
MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_RECORD_HEADER) == 128, "WHEA_ERROR_RECORD_HEADER");
MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_RECORD_SECTION_DESCRIPTOR) == 72, "section descriptor");
MIME_STATIC_ASSERT(sizeof(WHEA_DRIVER_BUFFER_SET) == 40, "WHEA_DRIVER_BUFFER_SET");
MIME_STATIC_ASSERT(sizeof(WHEA_EVENT_LOG_ENTRY) == 32, "WHEA_EVENT_LOG_ENTRY");

/* the count of open reports, four aligned inside the packed descriptor, at 152 bytes of the source's. */
static volatile LONG *open_handles(WHEA_DEVICE_DRIVER_DESCRIPTOR *dd)
{
    return (volatile LONG *)((PUCHAR)dd + offsetof(WHEA_DEVICE_DRIVER_DESCRIPTOR, OpenHandles));
}

typedef NTSTATUS(NTAPI *WHEA_CORRECT)(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PULONG maximum_section_length);
typedef NTSTATUS(NTAPI *WHEA_INITIALIZE)(ULONG phase, PWHEA_ERROR_SOURCE_DESCRIPTOR source, PVOID context);
typedef NTSTATUS(NTAPI *WHEA_CREATE_RECORD)(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PWHEA_ERROR_PACKET_V2 packet,
                                            PWHEA_ERROR_RECORD record, ULONG length, PVOID context);
typedef void(NTAPI *WHEA_UNINITIALIZE)(PVOID context);
typedef NTSTATUS(NTAPI *WHEA_DD_INITIALIZE)(PVOID context, ULONG source_id);
typedef void(NTAPI *WHEA_DD_UNINITIALIZE)(PVOID context);
typedef BOOLEAN(NTAPI *WHEA_SEL_HANDLER)(PWHEA_EVENT_LOG_ENTRY entry, PVOID context);

static const GUID g_record_creator = {0xcf07c4bd, 0xb789, 0x4e18, {0xb3, 0xc4, 0x1f, 0x73, 0x2c, 0xb5, 0x71, 0x31}};
static const GUID g_device_driver_creator = {0x57217c8d, 0x5e66, 0x44fb, {0x80, 0x33, 0x9b, 0x74, 0xca, 0xce, 0xdf, 0x5b}};
static const GUID g_device_driver_notify = {0x0033f803, 0x2e70, 0x4e88, {0x99, 0x2c, 0x6f, 0x26, 0xda, 0xf3, 0xdb, 0x7a}};

/* an entry of the table: windows keeps removed ones, so a lookup never races a free. */
typedef struct WHEA_SOURCE {
    struct WHEA_SOURCE *Next;
    volatile LONG References; /* calls into the source under way, -1 once it is being removed. */
    ULONG MaximumSectionLength;
    ULONG RecordLength;
    ULONG Errors;
    PVOID Context;
    WHEA_ERROR_SOURCE_DESCRIPTOR Descriptor;
} WHEA_SOURCE, *PWHEA_SOURCE;

typedef struct WHEA_TYPE_CONFIGURATION {
    BOOLEAN Configured;
    ULONG Flags;
    PVOID Correct, Initialize, CreateRecord, Recover, Uninitialize;
} WHEA_TYPE_CONFIGURATION;

/* a report a device driver builds section by section, its packet in the buffer. */
typedef struct WHEA_DD_REPORT {
    ULONG Signature;
    ULONG Sections;
    ULONG Used; /* bytes of the packet so far. */
    ULONG ErrorSourceId;
    PWHEA_GENERIC_ERROR Block;
    PUCHAR Cursor;
    PVOID Buffer;
    PWHEA_ERROR_PACKET_V2 Packet;
    ULONG Severity;
    ULONG64 BugCheckParameter;
    UCHAR LogData[36];
    ULONG LogDataLength;
} WHEA_DD_REPORT, *PWHEA_DD_REPORT;

static PWHEA_SOURCE g_sources;
static PWHEA_SOURCE *g_sources_tail = &g_sources;
static volatile LONG g_source_count;
static ULONG g_next_source_id = 1;
static FAST_MUTEX g_table_lock, g_config_lock;
static volatile LONG g_initialized;
static WHEA_TYPE_CONFIGURATION g_config[WHEA_TYPE_MAX + 1];
static volatile LONG64 g_record_id;
static volatile LONG g_critical_state;
static WHEA_SEL_HANDLER g_sel_handler;
static PVOID g_sel_context;
static volatile LONG g_sel_lock;
static PUCHAR g_deferred_events; /* the internal events logged before anyone could take them, 4 kb at most. */
static ULONG g_deferred_bytes;

#define WHEA_DEFERRED_EVENTS 0x1000

#ifdef MIME_KERNEL_LAYOUT
/* the platform specific hardware error driver, bound through the kernel's imports as on windows. */
extern PVOID __imp_PshedFinalizeErrorRecord, __imp_PshedWriteErrorRecord, __imp_PshedBugCheckSystem,
    __imp_PshedRetrieveErrorInfo, __imp_PshedAttemptErrorRecovery;
#define PSHED(name) ((ULONG_PTR)__imp_##name >= MIME_KVA_PHYSMAP ? __imp_##name : nullptr)
#else
#define PSHED(name) ((PVOID)nullptr)
#endif

static NTSTATUS NTAPI default_success(void)
{
    return STATUS_SUCCESS;
}

static void NTAPI default_nothing(PVOID context)
{
}

static NTSTATUS NTAPI default_create_record(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PWHEA_ERROR_PACKET_V2 packet,
                                            PWHEA_ERROR_RECORD record, ULONG length, PVOID context);
static NTSTATUS NTAPI device_driver_create_record(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PWHEA_ERROR_PACKET_V2 packet,
                                                  PWHEA_ERROR_RECORD record, ULONG length, PVOID context);
static NTSTATUS NTAPI device_driver_correct(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PULONG maximum);

static void set_defaults(WHEA_TYPE_CONFIGURATION *c)
{
    c->Correct = (PVOID)default_success;
    c->Initialize = (PVOID)default_success;
    c->CreateRecord = (PVOID)default_create_record;
    c->Recover = (PVOID)default_success;
    c->Uninitialize = (PVOID)default_nothing;
}

static void whea_initialize(void)
{
    if (__atomic_load_n(&g_initialized, __ATOMIC_ACQUIRE) == 2)
        return;
    LONG expected = 0;
    if (__atomic_compare_exchange_n(&g_initialized, &expected, 1, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        ExInitializeFastMutex(&g_table_lock);
        ExInitializeFastMutex(&g_config_lock);
        for (ULONG i = 0; i <= WHEA_TYPE_MAX; i++)
            set_defaults(&g_config[i]);
        g_record_id = (LONG64)SharedUserData->SystemTime.LowPart | (LONG64)SharedUserData->SystemTime.High1Time << 32;
        __atomic_store_n(&g_initialized, 2, __ATOMIC_RELEASE);
        return;
    }
    while (__atomic_load_n(&g_initialized, __ATOMIC_ACQUIRE) != 2)
        KiPause();
}

static PWHEA_SOURCE find_source(ULONG id)
{
    if (!id || id >= g_next_source_id)
        return nullptr;
    for (PWHEA_SOURCE s = __atomic_load_n(&g_sources, __ATOMIC_ACQUIRE); s; s = s->Next)
        if (s->Descriptor.ErrorSourceId == id &&
            (s->Descriptor.State == WheaErrSrcStateStopped || s->Descriptor.State == WheaErrSrcStateStarted))
            return s;
    return nullptr;
}

static BOOLEAN is_device_driver(PWHEA_ERROR_SOURCE_DESCRIPTOR d)
{
    return d && d->Type == WHEA_TYPE_DEVICE_DRIVER;
}

/* the sources that can come and go while the system runs: pci express, generic ones and anything past the bmc. */
static BOOLEAN type_addable(PWHEA_ERROR_SOURCE_DESCRIPTOR d)
{
    return (d->Flags & WHEA_SOURCE_FLAG_OVERRIDE) || (d->Type <= 13 && (0x3130 >> d->Type & 1)) || d->Type >= 14;
}

enum { FN_CORRECT, FN_INITIALIZE, FN_CREATE_RECORD, FN_RECOVER, FN_UNINITIALIZE };

/* a routine of the source with a reference on it, or nothing once it is going away. */
static PVOID source_function(PWHEA_SOURCE s, int which, BOOLEAN removing)
{
    if (s->Descriptor.Type > WHEA_TYPE_MAX)
        return nullptr;
    if (!removing) {
        if (s->Descriptor.State == WheaErrSrcStateRemoved)
            return nullptr;
        LONG r = __atomic_load_n(&s->References, __ATOMIC_RELAXED);
        do {
            if (r < 0)
                return nullptr;
        } while (!__atomic_compare_exchange_n(&s->References, &r, r + 1, TRUE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED));
    }
    WHEA_DEVICE_DRIVER_DESCRIPTOR *dd = &s->Descriptor.Info.DeviceDriver;
    BOOLEAN driver = s->Descriptor.Type == WHEA_TYPE_DEVICE_DRIVER;
    WHEA_TYPE_CONFIGURATION *c = &g_config[s->Descriptor.Type];
    switch (which) {
    case FN_CORRECT:
        return driver ? dd->Correct : c->Correct;
    case FN_INITIALIZE:
        return driver ? dd->Initialize : c->Initialize;
    case FN_CREATE_RECORD:
        return c->CreateRecord;
    case FN_RECOVER:
        return c->Recover;
    default:
        return driver ? dd->Uninitialize : c->Uninitialize;
    }
}

static void source_release(PWHEA_SOURCE s)
{
    __atomic_sub_fetch(&s->References, 1, __ATOMIC_RELEASE);
}

static NTSTATUS call_initialize(PWHEA_SOURCE s, ULONG phase)
{
    PVOID f = source_function(s, FN_INITIALIZE, FALSE);
    NTSTATUS status;
    if (s->Descriptor.Type == WHEA_TYPE_DEVICE_DRIVER)
        status = f ? ((WHEA_DD_INITIALIZE)f)(s->Context, s->Descriptor.ErrorSourceId) : STATUS_SUCCESS;
    else
        status = f ? ((WHEA_INITIALIZE)f)(phase, &s->Descriptor, s->Context) : STATUS_NOT_IMPLEMENTED;
    if (f)
        source_release(s);
    return status;
}

static NTSTATUS call_uninitialize(PWHEA_SOURCE s)
{
    PVOID f = source_function(s, FN_UNINITIALIZE, TRUE);
    if (!f)
        return s->Descriptor.Type == WHEA_TYPE_DEVICE_DRIVER ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER_2;
    ((WHEA_UNINITIALIZE)f)(s->Context);
    return STATUS_SUCCESS;
}

/* the size of the records of a source, from the longest section it says it writes. */
static NTSTATUS initialize_source(PWHEA_SOURCE s)
{
    if (s->Descriptor.Type > WHEA_TYPE_MAX)
        return STATUS_INVALID_PARAMETER;
    PVOID f = source_function(s, FN_CORRECT, FALSE);
    NTSTATUS status = f ? ((WHEA_CORRECT)f)(&s->Descriptor, &s->MaximumSectionLength) : STATUS_NOT_IMPLEMENTED;
    if (f)
        source_release(s);
    if (NT_SUCCESS(status))
        s->RecordLength = (s->Descriptor.MaxSectionsPerRecord * (s->MaximumSectionLength + 72) + 175) & ~7u;
    return STATUS_SUCCESS;
}

static void log_source_event(const WHEA_ERROR_SOURCE_DESCRIPTOR *d, NTSTATUS status, BOOLEAN removed);

NTSTATUS NTAPI WheaAddErrorSource(PWHEA_ERROR_SOURCE_DESCRIPTOR descriptor, PVOID context)
{
    whea_initialize();
    NTSTATUS status;
    if (!type_addable(descriptor)) {
        status = STATUS_NOT_SUPPORTED;
    } else {
        PWHEA_SOURCE s = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), WHEA_TAG);
        if (!s) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            memcpy(&s->Descriptor, descriptor, sizeof(s->Descriptor));
            status = initialize_source(s);
            if (status != STATUS_SUCCESS) {
                ExFreePoolWithTag(s, WHEA_TAG);
            } else {
                s->Context = context;
                ExAcquireFastMutex(&g_table_lock);
                s->Descriptor.ErrorSourceId = g_next_source_id++;
                s->Descriptor.State = WheaErrSrcStateStarted;
                __atomic_store_n(g_sources_tail, s, __ATOMIC_RELEASE);
                g_sources_tail = &s->Next;
                __atomic_add_fetch(&g_source_count, 1, __ATOMIC_RELAXED);
                ExReleaseFastMutex(&g_table_lock);
                status = call_initialize(s, 1);
                if (!NT_SUCCESS(status))
                    s->Descriptor.State = WheaErrSrcStateStopped;
            }
        }
    }
    log_source_event(descriptor, status, FALSE);
    return status;
}

void NTAPI WheaRemoveErrorSource(ULONG id)
{
    whea_initialize();
    PWHEA_SOURCE s = find_source(id);
    if (!s || !type_addable(&s->Descriptor))
        return;
    s->Descriptor.State = WheaErrSrcStateRemovePending;
    LARGE_INTEGER interval = {.QuadPart = -1000};
    for (;;) {
        LONG expected = 0;
        if (__atomic_compare_exchange_n(&s->References, &expected, -1, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            break;
        KeDelayExecutionThread(KernelMode, FALSE, &interval);
    }
    NTSTATUS status = call_uninitialize(s);
    s->Descriptor.State = WheaErrSrcStateRemoved;
    log_source_event(&s->Descriptor, status, TRUE);
}

PWHEA_ERROR_SOURCE_DESCRIPTOR NTAPI WheaGetErrorSource(ULONG id)
{
    whea_initialize();
    PWHEA_SOURCE s = find_source(id);
    return s ? &s->Descriptor : nullptr;
}

ULONG NTAPI WheaErrorSourceGetState(ULONG id)
{
    PWHEA_ERROR_SOURCE_DESCRIPTOR d = WheaGetErrorSource(id);
    return d && d->State != WheaErrSrcStateRemovePending ? d->State : WheaErrSrcStateRemoved;
}

/* the first configuration of a type takes, a second one is refused until it is unconfigured. */
NTSTATUS NTAPI WheaConfigureErrorSource(ULONG type, PWHEA_ERROR_SOURCE_CONFIGURATION configuration)
{
    if (type > WHEA_TYPE_MAX)
        return STATUS_INVALID_PARAMETER;
    whea_initialize();
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    ExAcquireFastMutex(&g_config_lock);
    WHEA_TYPE_CONFIGURATION *c = &g_config[type];
    if (!c->Configured) {
        c->Flags = configuration->Flags;
        if (configuration->Correct)
            c->Correct = configuration->Correct;
        if (configuration->Initialize)
            c->Initialize = configuration->Initialize;
        if (configuration->CreateRecord)
            c->CreateRecord = configuration->CreateRecord;
        if (configuration->Recover)
            c->Recover = configuration->Recover;
        if (configuration->Uninitialize)
            c->Uninitialize = configuration->Uninitialize;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        c->Configured = TRUE;
        status = STATUS_SUCCESS;
    }
    ExReleaseFastMutex(&g_config_lock);
    return status;
}

/* windows answers STATUS_UNSUCCESSFUL whether or not there was a configuration to drop. */
NTSTATUS NTAPI WheaUnconfigureErrorSource(ULONG type)
{
    if (type > WHEA_TYPE_MAX)
        return STATUS_INVALID_PARAMETER;
    whea_initialize();
    ExAcquireFastMutex(&g_config_lock);
    if (g_config[type].Configured) {
        g_config[type].Configured = FALSE;
        set_defaults(&g_config[type]);
    }
    ExReleaseFastMutex(&g_config_lock);
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ records */

static ULONG64 timestamp(void)
{
    LARGE_INTEGER now;
    TIME_FIELDS t;
    KeQuerySystemTime(&now);
    RtlTimeToTimeFields(&now, &t);
    return (ULONG64)(UCHAR)t.Second | (ULONG64)(UCHAR)t.Minute << 8 | (ULONG64)(UCHAR)t.Hour << 16 |
           (ULONG64)(UCHAR)t.Day << 32 | (ULONG64)(UCHAR)t.Month << 40 | (ULONG64)(UCHAR)(t.Year % 100) << 48 |
           (ULONG64)(UCHAR)(t.Year / 100) << 56;
}

NTSTATUS NTAPI WheaInitializeRecordHeader(PWHEA_ERROR_RECORD_HEADER header)
{
    whea_initialize();
    memset(header, 0, sizeof(*header));
    header->SignatureEnd = 0xFFFFFFFF;
    header->ValidBits |= 2; /* the timestamp. */
    header->CreatorId = g_record_creator;
    header->Signature = WHEA_CPER_SIGNATURE;
    header->Revision = 0x210;
    header->Severity = WheaErrSevInformational;
    header->Timestamp = timestamp();
    header->RecordId = (ULONG64)__atomic_add_fetch(&g_record_id, 1, __ATOMIC_RELAXED);
    return STATUS_SUCCESS;
}

/* the sections of a generic error status block as those of a record. */
static NTSTATUS record_from_generic_data(PWHEA_ERROR_PACKET_V2 packet, PWHEA_ERROR_RECORD record, ULONG length)
{
    if (packet->DataLength < sizeof(WHEA_GENERIC_ERROR))
        return STATUS_INVALID_PARAMETER;
    PUCHAR data = (PUCHAR)packet + packet->DataOffset;
    PWHEA_GENERIC_ERROR block = (PWHEA_GENERIC_ERROR)data;
    ULONG structured = block->DataLength + sizeof(WHEA_GENERIC_ERROR);
    if (structured < sizeof(WHEA_GENERIC_ERROR))
        return STATUS_INVALID_PARAMETER;
    if (block->RawDataOffset && block->RawDataLength) {
        ULONG end = block->RawDataOffset + block->RawDataLength;
        if (structured > block->RawDataOffset || end < block->RawDataOffset || end > packet->DataLength)
            return STATUS_INVALID_PARAMETER;
    } else if (structured > packet->DataLength) {
        return STATUS_INVALID_PARAMETER;
    }
    if (length < sizeof(WHEA_ERROR_RECORD_HEADER))
        return STATUS_INVALID_PARAMETER;
    memset(record, 0, length);
    WheaInitializeRecordHeader(&record->Header);
    record->Header.Severity = packet->ErrorSeverity;
    record->Header.NotifyType = packet->NotifyType;
    record->Header.Flags = (record->Header.Flags & ~2u) | (packet->Flags << 1 & 2);
    record->Header.Flags = (record->Header.Flags & ~4u) | (packet->Flags >> 1 & 4);
    record->Header.Length = length;
    ULONG count = block->BlockStatus >> 4 & 0x3FF;
    ULONG at = sizeof(WHEA_GENERIC_ERROR);
    ULONG out = sizeof(WHEA_ERROR_RECORD_HEADER) + count * sizeof(WHEA_ERROR_RECORD_SECTION_DESCRIPTOR);
    if (out > length)
        return STATUS_BUFFER_TOO_SMALL;
    for (ULONG i = 0; i < count; i++) {
        if (at + 64 < at || at + 64 > structured)
            return STATUS_INVALID_PARAMETER;
        WHEA_GENERIC_ERROR_DATA_ENTRY *e = (WHEA_GENERIC_ERROR_DATA_ENTRY *)(data + at);
        ULONG header = e->Revision >= 0x300 ? 72 : 64;
        ULONG next = at + header + e->ErrorDataLength;
        if (next < at || next > structured)
            return STATUS_INVALID_PARAMETER;
        if (out + e->ErrorDataLength < out || out + e->ErrorDataLength > length)
            return STATUS_BUFFER_TOO_SMALL;
        WHEA_ERROR_RECORD_SECTION_DESCRIPTOR *d = &record->SectionDescriptor[i];
        d->SectionOffset = out;
        d->SectionLength = e->ErrorDataLength;
        d->Revision = 0x300;
        d->ValidBits = e->ValidBits & 3;
        d->Flags = e->Flags;
        d->SectionType = e->SectionType;
        d->FRUId = e->FRUId;
        d->SectionSeverity = e->ErrorSeverity;
        memcpy(d->FRUText, e->FRUText, sizeof(d->FRUText));
        memcpy((PUCHAR)record + out, (PUCHAR)e + header, e->ErrorDataLength);
        out += e->ErrorDataLength;
        record->Header.SectionCount++;
        at = next;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI default_create_record(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PWHEA_ERROR_PACKET_V2 packet,
                                            PWHEA_ERROR_RECORD record, ULONG length, PVOID context)
{
    if (packet->DataFormat != WHEA_DATA_FORMAT_GENERIC)
        return STATUS_NOT_IMPLEMENTED;
    return record_from_generic_data(packet, record, length);
}

static NTSTATUS NTAPI device_driver_create_record(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PWHEA_ERROR_PACKET_V2 packet,
                                                  PWHEA_ERROR_RECORD record, ULONG length, PVOID context)
{
    if (length < 200)
        return STATUS_BUFFER_TOO_SMALL;
    if (packet->DataFormat != WHEA_DATA_FORMAT_GENERIC)
        return STATUS_NOT_IMPLEMENTED;
    NTSTATUS status = record_from_generic_data(packet, record, length);
    WHEA_DEVICE_DRIVER_DESCRIPTOR *dd = &source->Info.DeviceDriver;
    record->Header.CreatorId = dd->CreatorId;
    record->Header.PartitionId = dd->PartitionId;
    record->Header.PlatformId = dd->SourceGuid;
    record->Header.ValidBits |= 5;
    record->Header.Flags = (record->Header.Flags & ~0x10u) | (packet->Flags << 3 & 0x10);
    return status;
}

static NTSTATUS NTAPI device_driver_correct(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PULONG maximum)
{
    if (*maximum < source->Info.DeviceDriver.MaxSectionDataLength)
        *maximum = source->Info.DeviceDriver.MaxSectionDataLength;
    if (*maximum < source->Info.DeviceDriver.PacketLength)
        *maximum = source->Info.DeviceDriver.PacketLength;
    return STATUS_SUCCESS;
}

static DECLSPEC_NORETURN void bugcheck_system(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PWHEA_ERROR_RECORD record)
{
    PVOID f = PSHED(PshedBugCheckSystem);
    if (f)
        ((void(NTAPI *)(PWHEA_ERROR_SOURCE_DESCRIPTOR, PWHEA_ERROR_RECORD))f)(source, record);
    KeBugCheckEx(WHEA_UNCORRECTABLE_ERROR, source->Type, (ULONG_PTR)record, 0, 0);
}

static void finalize_record(PWHEA_ERROR_RECORD record, PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
    PVOID f = PSHED(PshedFinalizeErrorRecord);
    if (f)
        ((NTSTATUS(NTAPI *)(PWHEA_ERROR_RECORD, PWHEA_ERROR_SOURCE_DESCRIPTOR))f)(record, source);
}

static void write_record(ULONG flags, PWHEA_ERROR_RECORD record)
{
    PVOID f = PSHED(PshedWriteErrorRecord);
    if (f)
        ((NTSTATUS(NTAPI *)(ULONG, ULONG, PWHEA_ERROR_RECORD))f)(flags, record->Header.Length, record);
}

static void log_event(ULONG id, ULONG type, const void *payload, ULONG length);

NTSTATUS NTAPI WheaReportHwError(PWHEA_ERROR_PACKET_V2 packet)
{
    whea_initialize();
    ULONG severity = packet->ErrorSeverity;
    BOOLEAN driver_fatal = FALSE, no_bugcheck = FALSE;
    WHEA_DD_PACKET_TAIL *tail = nullptr;
    if ((severity & 0xC0000000u) == 0xC0000000u)
        return STATUS_INVALID_PARAMETER;
    if (severity & WHEA_SEVERITY_DRIVER_FATAL) {
        severity &= ~WHEA_SEVERITY_DRIVER_FATAL;
        driver_fatal = TRUE;
        tail = (WHEA_DD_PACKET_TAIL *)(((ULONG_PTR)packet + packet->Length + 7) & ~(ULONG_PTR)7);
        packet->ErrorSeverity = severity;
    } else if (severity & WHEA_SEVERITY_NO_BUGCHECK) {
        severity &= ~WHEA_SEVERITY_NO_BUGCHECK;
        no_bugcheck = TRUE;
        packet->ErrorSeverity = severity;
    }
    if (severity == WheaErrSevInformational && !no_bugcheck)
        return STATUS_SUCCESS;
    BOOLEAN stops = severity <= WheaErrSevFatal && !(packet->Flags & WHEA_PACKET_PREVIOUS_ERROR) && !no_bugcheck;
    PWHEA_SOURCE s = find_source(packet->ErrorSourceId);
    if (!s) {
        if (stops)
            KeBugCheckEx(WHEA_INTERNAL_ERROR, 9, packet->ErrorType, packet->ErrorSourceId, 0);
        return STATUS_DEVICE_DOES_NOT_EXIST;
    }
    ULONG length = s->RecordLength;
    if (length < sizeof(WHEA_ERROR_RECORD_HEADER) + sizeof(WHEA_ERROR_RECORD_SECTION_DESCRIPTOR))
        length = (sizeof(WHEA_ERROR_RECORD_HEADER) + sizeof(WHEA_ERROR_RECORD_SECTION_DESCRIPTOR) + packet->Length + 7) &
                 ~7u;
    PWHEA_ERROR_RECORD record = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, WHEA_TAG);
    if (!record) {
        s->Errors++;
        if (stops)
            KeBugCheckEx(WHEA_INTERNAL_ERROR, 10, packet->ErrorType, packet->ErrorSourceId, 0);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    PVOID create = source_function(s, FN_CREATE_RECORD, FALSE);
    NTSTATUS status = create ? ((WHEA_CREATE_RECORD)create)(&s->Descriptor, packet, record, length, s->Context)
                             : STATUS_NOT_IMPLEMENTED;
    if (create)
        source_release(s);
    if (!NT_SUCCESS(status)) {
        if (stops)
            KeBugCheckEx(WHEA_INTERNAL_ERROR, 11, packet->ErrorType, packet->ErrorSourceId, 0);
        ExFreePoolWithTag(record, WHEA_TAG);
        return status;
    }
    if (no_bugcheck || driver_fatal)
        record->Header.Flags |= 8;
    switch (packet->ErrorSeverity) {
    case WheaErrSevFatal:
        if (no_bugcheck)
            break;
        finalize_record(record, &s->Descriptor);
        write_record(0, record);
        if (driver_fatal)
            KeBugCheckEx(WHEA_UNCORRECTABLE_ERROR, s->Descriptor.Type, (ULONG_PTR)record, (ULONG_PTR)tail->SourceGuid,
                         tail->BugCheckParameter);
        bugcheck_system(&s->Descriptor, record);
    case WheaErrSevRecoverable: {
        finalize_record(record, &s->Descriptor);
        PVOID recover = PSHED(PshedAttemptErrorRecovery);
        NTSTATUS recovered = recover ? ((NTSTATUS(NTAPI *)(ULONG, PWHEA_ERROR_RECORD))recover)(length, record)
                                     : STATUS_NOT_SUPPORTED;
        if (!NT_SUCCESS(recovered) && !no_bugcheck) {
            write_record(0, record);
            bugcheck_system(&s->Descriptor, record);
        }
        break;
    }
    case WheaErrSevCorrected:
    case WheaErrSevInformational:
        finalize_record(record, &s->Descriptor);
        break;
    default:
        ExFreePoolWithTag(record, WHEA_TAG);
        return STATUS_INVALID_PARAMETER;
    }
    ExFreePoolWithTag(record, WHEA_TAG);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ device driver sources */

static ULONG device_driver_packet_length(ULONG data, ULONG sections)
{
    ULONG n = data + 72 * sections + 108;
    return n - ((n - 1) & 7) + 111;
}

NTSTATUS NTAPI WheaAddErrorSourceDeviceDriver(PVOID context, WHEA_ERROR_SOURCE_CONFIGURATION_DEVICE_DRIVER *config,
                                              ULONG reports)
{
    if (!config->Initialize || !config->Uninitialize)
        return STATUS_INVALID_PARAMETER;
    if (config->Version != 2)
        return STATUS_INVALID_PARAMETER_2;
    whea_initialize();
    ULONG sections = config->MaxSectionsPerReport + 2;
    ULONG raw = config->MaxSectionDataLength * sections;
    if (!g_config[WHEA_TYPE_DEVICE_DRIVER].Configured) {
        WHEA_ERROR_SOURCE_CONFIGURATION c = {.CreateRecord = (PVOID)device_driver_create_record};
        WheaConfigureErrorSource(WHEA_TYPE_DEVICE_DRIVER, &c);
    }
    WHEA_ERROR_SOURCE_DESCRIPTOR *d = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d), WHEA_TAG);
    if (!d)
        return STATUS_INSUFFICIENT_RESOURCES;
    d->Length = sizeof(*d);
    d->Version = 11;
    d->Type = WHEA_TYPE_DEVICE_DRIVER;
    d->State = WheaErrSrcStateStopped;
    d->MaxRawDataLength = raw;
    d->NumRecordsToPreallocate = reports;
    d->MaxSectionsPerRecord = sections;
    WHEA_DEVICE_DRIVER_DESCRIPTOR *dd = &d->Info.DeviceDriver;
    dd->SourceGuid = config->SourceGuid;
    dd->LogTag = config->LogTag;
    dd->Initialize = config->Initialize;
    dd->Uninitialize = config->Uninitialize;
    dd->Correct = (PVOID)device_driver_correct;
    dd->CreatorId = config->CreatorId;
    dd->PartitionId = config->PartitionId;
    dd->PacketLength = device_driver_packet_length(raw, sections);
    dd->PacketCount = reports;
    dd->MaxSectionDataLength = config->MaxSectionDataLength;
    dd->MaxSectionsPerReport = config->MaxSectionsPerReport;
    if (reports) {
        dd->PacketBuffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)reports * dd->PacketLength, WHEA_DD_TAG);
        dd->PacketStateBuffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)reports * sizeof(WHEA_DD_REPORT),
                                                WHEA_DD_TAG);
        if (!dd->PacketBuffer || !dd->PacketStateBuffer) {
            if (dd->PacketBuffer)
                ExFreePoolWithTag(dd->PacketBuffer, WHEA_DD_TAG);
            if (dd->PacketStateBuffer)
                ExFreePoolWithTag(dd->PacketStateBuffer, WHEA_DD_TAG);
            ExFreePoolWithTag(d, WHEA_TAG);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    NTSTATUS status = WheaAddErrorSource(d, context);
    if (!NT_SUCCESS(status)) {
        if (dd->PacketBuffer)
            ExFreePoolWithTag(dd->PacketBuffer, WHEA_DD_TAG);
        if (dd->PacketStateBuffer)
            ExFreePoolWithTag(dd->PacketStateBuffer, WHEA_DD_TAG);
    }
    ExFreePoolWithTag(d, WHEA_TAG);
    return status;
}

/* the first version of the configuration: no limits of its own, and the default creator. */
NTSTATUS NTAPI WheaAddErrorSourceDeviceDriverV1(PVOID context, WHEA_ERROR_SOURCE_CONFIGURATION_DEVICE_DRIVER_V1 *v1,
                                                ULONG reports, ULONG max_section_data_length)
{
    if (v1->Version != 1)
        return STATUS_INVALID_PARAMETER_2;
    WHEA_ERROR_SOURCE_CONFIGURATION_DEVICE_DRIVER config = {};
    memcpy(&config, v1, sizeof(*v1));
    config.Version = 2;
    config.MaxSectionDataLength = max_section_data_length;
    config.MaxSectionsPerReport = 1;
    config.CreatorId = g_device_driver_creator;
    return WheaAddErrorSourceDeviceDriver(context, &config, reports);
}

NTSTATUS NTAPI WheaRemoveErrorSourceDeviceDriver(ULONG id)
{
    PWHEA_ERROR_SOURCE_DESCRIPTOR d = WheaGetErrorSource(id);
    if (!is_device_driver(d))
        return STATUS_SUCCESS;
    WHEA_DEVICE_DRIVER_DESCRIPTOR *dd = &d->Info.DeviceDriver;
    LONG expected = 0;
    if (!__atomic_compare_exchange_n(open_handles(dd), &expected, -1, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        if (expected == -1)
            return STATUS_SUCCESS;
        static const char what[32] = "RemoveErrorSourceDeviceDriver";
        log_event(0x8000002C, 1, what, sizeof(what));
        return STATUS_WHEA_HANDLES_OPEN;
    }
    if (dd->PacketBuffer) {
        ExFreePoolWithTag(dd->PacketBuffer, WHEA_DD_TAG);
        ExFreePoolWithTag(dd->PacketStateBuffer, WHEA_DD_TAG);
        dd->PacketBuffer = nullptr;
        dd->PacketStateBuffer = nullptr;
    }
    WheaRemoveErrorSource(id);
    dd->Initialize = (PVOID)default_success;
    dd->Uninitialize = (PVOID)default_nothing;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ device driver reports */

static BOOLEAN handle_valid(PWHEA_DD_REPORT r)
{
    return r && r->Signature == WHEA_SIGNATURE;
}

static PWHEA_DD_REPORT preallocated_report(WHEA_DEVICE_DRIVER_DESCRIPTOR *dd, PUCHAR *buffer)
{
    for (ULONG i = 0; i < dd->PacketCount; i++) {
        PUCHAR packet = dd->PacketBuffer + (SIZE_T)i * dd->PacketLength;
        LONG expected = 0;
        if (__atomic_compare_exchange_n((volatile LONG *)packet, &expected, 1, FALSE, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED)) {
            *buffer = packet;
            return (PWHEA_DD_REPORT)(dd->PacketStateBuffer + (SIZE_T)i * sizeof(WHEA_DD_REPORT));
        }
    }
    return nullptr;
}

static void free_report(PWHEA_DD_REPORT r)
{
    PWHEA_ERROR_SOURCE_DESCRIPTOR d = WheaGetErrorSource(r->ErrorSourceId);
    if (!is_device_driver(d))
        return;
    WHEA_DEVICE_DRIVER_DESCRIPTOR *dd = &d->Info.DeviceDriver;
    r->Signature = 0;
    PUCHAR buffer = r->Buffer;
    if (dd->PacketBuffer && buffer >= dd->PacketBuffer &&
        buffer < dd->PacketBuffer + (SIZE_T)dd->PacketCount * dd->PacketLength) {
        __atomic_store_n((volatile LONG *)buffer, 0, __ATOMIC_RELEASE);
    } else {
        ExFreePoolWithTag(buffer, WHEA_DD_TAG);
        ExFreePoolWithTag(r, WHEA_DD_TAG);
    }
    __atomic_sub_fetch(open_handles(dd), 1, __ATOMIC_RELEASE);
}

PVOID NTAPI WheaCreateHwErrorReportDeviceDriver(ULONG id, PVOID device)
{
    PWHEA_ERROR_SOURCE_DESCRIPTOR d = WheaGetErrorSource(id);
    if (!is_device_driver(d) || d->Info.DeviceDriver.OpenHandles == -1) {
        static const char what[32] = "InitErrorReportDeviceDriver";
        log_event(0x8000002B, 1, what, sizeof(what));
        return nullptr;
    }
    WHEA_DEVICE_DRIVER_DESCRIPTOR *dd = &d->Info.DeviceDriver;
    LONG handles = __atomic_load_n(open_handles(dd), __ATOMIC_RELAXED);
    for (ULONG i = 0;; i++) {
        if (handles == -1)
            return nullptr;
        if (i >= 10) {
            static const char what[32] = "InitErrorReportDeviceDriver";
            log_event(0x8000002C, 1, what, sizeof(what));
            return nullptr;
        }
        if (__atomic_compare_exchange_n(open_handles(dd), &handles, handles + 1, FALSE, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED))
            break;
    }
    ULONG length = dd->PacketLength;
    PUCHAR buffer = nullptr;
    PWHEA_DD_REPORT r = nullptr;
    if (KeGetCurrentIrql() < DISPATCH_LEVEL) {
        buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, WHEA_DD_TAG);
        r = buffer ? ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), WHEA_DD_TAG) : nullptr;
    } else {
        r = preallocated_report(dd, &buffer);
    }
    if (!r) {
        if (buffer)
            ExFreePoolWithTag(buffer, WHEA_DD_TAG);
        __atomic_sub_fetch(open_handles(dd), 1, __ATOMIC_RELEASE);
        return nullptr;
    }
    memset(r, 0, sizeof(*r));
    r->Signature = WHEA_SIGNATURE;
    r->ErrorSourceId = id;
    r->Severity = WheaErrSevCorrected;
    r->Buffer = buffer;
    PWHEA_ERROR_PACKET_V2 p = (PWHEA_ERROR_PACKET_V2)(buffer + 8);
    r->Packet = p;
    memset(p, 0, length - 8);
    p->Signature = WHEA_SIGNATURE;
    p->Version = 3;
    p->Length = length - 112;
    p->ErrorType = 6; /* generic. */
    p->ErrorSeverity = WHEA_SEVERITY_NO_BUGCHECK | WheaErrSevCorrected;
    p->ErrorSourceId = id;
    p->ErrorSourceType = 12;
    p->NotifyType = g_device_driver_notify;
    p->DataFormat = WHEA_DATA_FORMAT_GENERIC;
    p->DataOffset = sizeof(*p);
    p->DataLength = length - 192;
    r->Block = (PWHEA_GENERIC_ERROR)(p + 1);
    r->Block->BlockStatus &= 0xFFFFC00F;
    r->Block->ErrorSeverity = WheaErrSevCorrected;
    r->Block->DataLength = p->Length - 100;
    r->Cursor = (PUCHAR)(r->Block + 1);
    r->Used += 100;
    return r;
}

NTSTATUS NTAPI WheaAddHwErrorReportSectionDeviceDriver(PWHEA_DD_REPORT r, ULONG length, PWHEA_DRIVER_BUFFER_SET set)
{
    if (!handle_valid(r))
        return STATUS_INVALID_HANDLE;
    PWHEA_ERROR_SOURCE_DESCRIPTOR d = WheaGetErrorSource(r->ErrorSourceId);
    if (!is_device_driver(d))
        return STATUS_DEVICE_DOES_NOT_EXIST;
    WHEA_DEVICE_DRIVER_DESCRIPTOR *dd = &d->Info.DeviceDriver;
    if (r->Sections >= dd->MaxSectionsPerReport || length > dd->MaxSectionDataLength ||
        length + r->Used > dd->PacketLength)
        return STATUS_INSUFFICIENT_RESOURCES;
    r->Block->BlockStatus = (r->Block->BlockStatus & ~0x3FF0u) | ((r->Block->BlockStatus + 0x10) & 0x3FF0u);
    WHEA_GENERIC_ERROR_DATA_ENTRY *e = (WHEA_GENERIC_ERROR_DATA_ENTRY *)r->Cursor;
    e->ErrorSeverity = r->Severity;
    e->Revision = 0x300;
    e->ErrorDataLength = length;
    e->ValidBits |= 2; /* the friendly name. */
    set->SectionFriendlyName = (PUCHAR)e->FRUText;
    set->SectionTypeGuid = &e->SectionType;
    set->Flags = &e->Flags;
    set->Data = (PUCHAR)(e + 1);
    set->DataSize = length;
    set->Version = 1;
    r->Sections++;
    r->Cursor = (PUCHAR)(e + 1) + length;
    r->Used += length + sizeof(*e);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaHwErrorReportSetSeverityDeviceDriver(PWHEA_DD_REPORT r, ULONG severity)
{
    if (!handle_valid(r))
        return STATUS_INVALID_HANDLE;
    r->Severity = severity;
    r->Packet->ErrorSeverity = (severity & ~WHEA_SEVERITY_DRIVER_FATAL) | WHEA_SEVERITY_NO_BUGCHECK;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaHwErrorReportSetFatalSeverityDeviceDriver(PWHEA_DD_REPORT r, ULONG64 bugcheck_parameter)
{
    if (!handle_valid(r))
        return STATUS_INVALID_HANDLE;
    WheaHwErrorReportSetSeverityDeviceDriver(r, WheaErrSevFatal);
    r->Packet->ErrorSeverity = (r->Packet->ErrorSeverity | WHEA_SEVERITY_DRIVER_FATAL) & ~WHEA_SEVERITY_NO_BUGCHECK;
    r->BugCheckParameter = bugcheck_parameter;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaHwErrorReportGetLogDataBufferDeviceDriver(PWHEA_DD_REPORT r, ULONG length, PVOID *buffer)
{
    if (!handle_valid(r))
        return STATUS_INVALID_HANDLE;
    if (length > sizeof(r->LogData))
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!buffer)
        return STATUS_INVALID_PARAMETER_3;
    r->LogDataLength = length;
    *buffer = r->LogData;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaHwErrorReportSetSectionNameDeviceDriver(PWHEA_DRIVER_BUFFER_SET set, ULONG length, PUCHAR name)
{
    if (!set)
        return STATUS_INVALID_PARAMETER_1;
    if (length > 20)
        return STATUS_INVALID_PARAMETER_2;
    if (!name)
        return STATUS_INVALID_PARAMETER_3;
    if (length) {
        ULONG i = 0;
        for (; i + 1 < length && name[i]; i++)
            set->SectionFriendlyName[i] = name[i];
        set->SectionFriendlyName[i] = 0;
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaHwErrorReportMarkAsCriticalDeviceDriver(PWHEA_DD_REPORT r)
{
    if (!handle_valid(r))
        return STATUS_INVALID_HANDLE;
    r->Packet->Flags |= 2;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaHwErrorReportAbandonDeviceDriver(PWHEA_DD_REPORT r)
{
    if (!handle_valid(r))
        return STATUS_INVALID_HANDLE;
    free_report(r);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaHwErrorReportSubmitDeviceDriver(PWHEA_DD_REPORT r)
{
    if (!handle_valid(r))
        return STATUS_INVALID_HANDLE;
    r->Packet->Length = r->Used;
    PWHEA_ERROR_SOURCE_DESCRIPTOR d = WheaGetErrorSource(r->ErrorSourceId);
    if (!is_device_driver(d))
        return STATUS_DEVICE_DOES_NOT_EXIST;
    if ((r->Block->BlockStatus & 0x3FF0) < 0x10)
        return STATUS_BUFFER_TOO_SMALL;
    if (r->LogDataLength + r->Used > d->Info.DeviceDriver.PacketLength)
        return STATUS_INSUFFICIENT_RESOURCES;
    WHEA_DD_PACKET_TAIL *tail = (WHEA_DD_PACKET_TAIL *)(((ULONG_PTR)r->Cursor + 7) & ~(ULONG_PTR)7);
    if (r->LogDataLength - 1 > 0x22) {
        tail->LogDataLength = 0;
    } else {
        memcpy(tail->LogData, r->LogData, r->LogDataLength);
        tail->LogDataLength = r->LogDataLength;
        tail->LogTag = d->Info.DeviceDriver.LogTag;
    }
    tail->SourceGuid = &d->Info.DeviceDriver.SourceGuid;
    tail->BugCheckParameter = r->BugCheckParameter;
    PVOID retrieve = PSHED(PshedRetrieveErrorInfo);
    if (retrieve)
        ((NTSTATUS(NTAPI *)(PWHEA_ERROR_PACKET_V2, PWHEA_ERROR_SOURCE_DESCRIPTOR))retrieve)(r->Packet, d);
    NTSTATUS status = WheaReportHwError(r->Packet);
    free_report(r);
    return status;
}

static NTSTATUS report_device_driver(ULONG id, PVOID device, PUCHAR data, ULONG length, PVOID log, ULONG log_length,
                                     const GUID *section, BOOLEAN fatal, ULONG severity, ULONG64 parameter,
                                     PUCHAR name)
{
    PWHEA_DD_REPORT r = WheaCreateHwErrorReportDeviceDriver(id, device);
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (fatal)
        WheaHwErrorReportSetFatalSeverityDeviceDriver(r, parameter);
    else
        WheaHwErrorReportSetSeverityDeviceDriver(r, severity);
    PVOID log_buffer = nullptr;
    if (NT_SUCCESS(WheaHwErrorReportGetLogDataBufferDeviceDriver(r, log_length, &log_buffer)) && log_length)
        memcpy(log_buffer, log, log_length);
    WHEA_DRIVER_BUFFER_SET set = {};
    NTSTATUS status = WheaAddHwErrorReportSectionDeviceDriver(r, length, &set);
    if (!NT_SUCCESS(status)) {
        WheaHwErrorReportAbandonDeviceDriver(r);
        return status;
    }
    memcpy(set.Data, data, length);
    *set.SectionTypeGuid = *section;
    *set.Flags = 1; /* the primary section. */
    if (name)
        WheaHwErrorReportSetSectionNameDeviceDriver(&set, 20, name);
    return WheaHwErrorReportSubmitDeviceDriver(r);
}

NTSTATUS NTAPI WheaReportHwErrorDeviceDriverEx(ULONG id, PVOID device, PUCHAR data, ULONG length, PVOID log,
                                               ULONG log_length, const GUID *section, ULONG64 reserved,
                                               ULONG severity, PUCHAR name)
{
    return report_device_driver(id, device, data, length, log, log_length, section, FALSE, severity, 0, name);
}

NTSTATUS NTAPI WheaReportHwErrorDeviceDriver(ULONG id, PVOID device, PUCHAR data, ULONG length, const GUID *section,
                                             ULONG severity, PUCHAR name)
{
    return report_device_driver(id, device, data, length, nullptr, 0, section, FALSE, severity, 0, name);
}

NTSTATUS NTAPI WheaReportFatalHwErrorDeviceDriverEx(ULONG id, PVOID device, PUCHAR data, ULONG length, PVOID log,
                                                    ULONG log_length, const GUID *section, ULONG64 reserved,
                                                    PUCHAR name, ULONG64 reserved2, ULONG64 parameter)
{
    return report_device_driver(id, device, data, length, log, log_length, section, TRUE, 0, parameter, name);
}

/* ------------------------------------------------------------------ events and state */

/*
 * the internal events: the black box recorder and an event log handler of their own take theirs, and without the
 * whea event provider the rest wait in 4 kb, as before windows has its provider registered.
 */
BOOLEAN NTAPI WheaLogInternalEvent(PWHEA_EVENT_LOG_ENTRY entry)
{
    entry->Flags &= ~4u;
    if (entry->Flags & 8) {
        while (__atomic_exchange_n(&g_sel_lock, 1, __ATOMIC_ACQUIRE))
            KiPause();
        if (g_sel_handler)
            g_sel_handler(entry, g_sel_context);
        __atomic_store_n(&g_sel_lock, 0, __ATOMIC_RELEASE);
        entry->Flags &= ~8u;
    }
    if (KeGetCurrentIrql() >= DISPATCH_LEVEL)
        return FALSE;
    whea_initialize();
    ExAcquireFastMutex(&g_table_lock);
    ULONG size = entry->PayloadLength + sizeof(*entry);
    if (!g_deferred_events)
        g_deferred_events = ExAllocatePool2(POOL_FLAG_NON_PAGED, WHEA_DEFERRED_EVENTS, WHEA_TAG);
    if (g_deferred_events && size + g_deferred_bytes + 16 < WHEA_DEFERRED_EVENTS) {
        memcpy(g_deferred_events + g_deferred_bytes + 16, entry, size);
        *(ULONG *)(g_deferred_events + g_deferred_bytes) = size;
        g_deferred_bytes += size + 16;
    }
    ExReleaseFastMutex(&g_table_lock);
    return TRUE;
}

static void log_event(ULONG id, ULONG type, const void *payload, ULONG length)
{
    struct {
        WHEA_EVENT_LOG_ENTRY Header;
        UCHAR Payload[1000];
    } e = {};
    if (length > sizeof(e.Payload))
        length = sizeof(e.Payload);
    e.Header.Signature = WHEA_LOG_SIGNATURE;
    e.Header.Version = 1;
    e.Header.Length = sizeof(e.Header) + length;
    e.Header.Type = type;
    e.Header.OwnerTag = WHEA_LOG_OWNER;
    e.Header.Id = id;
    e.Header.Flags = 2;
    e.Header.PayloadLength = length;
    memcpy(e.Payload, payload, length);
    WheaLogInternalEvent(&e.Header);
}

static void log_source_event(const WHEA_ERROR_SOURCE_DESCRIPTOR *d, NTSTATUS status, BOOLEAN removed)
{
#pragma pack(push, 1)
    struct {
        WHEA_ERROR_SOURCE_DESCRIPTOR Descriptor;
        NTSTATUS Status;
        BOOLEAN Removed;
    } payload;
#pragma pack(pop)
    memcpy(&payload.Descriptor, d, sizeof(*d));
    payload.Status = status;
    payload.Removed = removed;
    log_event(0x8000000C, 0, &payload, sizeof(payload));
}

void NTAPI WheaEnterCriticalState(void)
{
    __atomic_add_fetch(&g_critical_state, 1, __ATOMIC_RELAXED);
}

void NTAPI WheaExitCriticalState(void)
{
    __atomic_sub_fetch(&g_critical_state, 1, __ATOMIC_RELAXED);
}

BOOLEAN NTAPI WheaIsCriticalState(void)
{
    return KeGetCurrentIrql() >= DISPATCH_LEVEL && __atomic_load_n(&g_critical_state, __ATOMIC_RELAXED) > 0;
}

BOOLEAN NTAPI WheaHighIrqlLogSelEventHandlerRegister(WHEA_SEL_HANDLER handler, PVOID context)
{
    if (g_sel_handler)
        return FALSE;
    while (__atomic_exchange_n(&g_sel_lock, 1, __ATOMIC_ACQUIRE))
        KiPause();
    BOOLEAN registered = !g_sel_handler;
    if (registered) {
        g_sel_handler = handler;
        g_sel_context = context;
    }
    __atomic_store_n(&g_sel_lock, 0, __ATOMIC_RELEASE);
    return registered;
}

void NTAPI WheaHighIrqlLogSelEventHandlerUnregister(void)
{
    if (!g_sel_handler)
        return;
    while (__atomic_exchange_n(&g_sel_lock, 1, __ATOMIC_ACQUIRE))
        KiPause();
    g_sel_handler = nullptr;
    g_sel_context = nullptr;
    __atomic_store_n(&g_sel_lock, 0, __ATOMIC_RELEASE);
}

BOOLEAN NTAPI WheaIsLogSelHandlerInitialized(void)
{
    return g_sel_handler != nullptr;
}

/* the deferred recovery service starts only on machines whose firmware asks for it. */
typedef struct WHEA_DEFERRED_RECOVERY_OBJECT {
    PVOID Next;
    volatile LONG Queued;
    PVOID Routine;
    BOOLEAN Flag;
    PVOID Context;
} WHEA_DEFERRED_RECOVERY_OBJECT;

NTSTATUS NTAPI WheaInitializeDeferredRecoveryObject(WHEA_DEFERRED_RECOVERY_OBJECT *object, PVOID routine,
                                                    BOOLEAN flag)
{
    memset(object, 0, sizeof(*object));
    object->Routine = routine;
    object->Flag = flag;
    return STATUS_SUCCESS;
}

typedef void(NTAPI *PWHEA_DEFERRED_RECOVERY_ROUTINE)(PVOID context);
typedef BOOLEAN(NTAPI *PWHEA_SIGNAL_OVERRIDE_HANDLER)(ULONG type,
                                                      ULONG_PTR context);

static KSPIN_LOCK g_whea_dro_lock;
static WHEA_DEFERRED_RECOVERY_OBJECT *g_whea_dro_head;
PWHEA_SIGNAL_OVERRIDE_HANDLER WheaSignalOverrideHandlers[8];

BOOLEAN NTAPI WheaRequestDeferredRecovery(
    WHEA_DEFERRED_RECOVERY_OBJECT *object, PVOID context)
{
  if (!object || !object->Routine)
    return FALSE;
  if (__atomic_exchange_n(&object->Queued, 1, __ATOMIC_ACQ_REL))
    return FALSE;
  object->Context = context;
  KIRQL irql;
  KeAcquireSpinLock(&g_whea_dro_lock, &irql);
  object->Next = g_whea_dro_head;
  g_whea_dro_head = object;
  KeReleaseSpinLock(&g_whea_dro_lock, irql);
  return TRUE;
}

BOOLEAN NTAPI WheaDeferredRecoveryService(void)
{
  KIRQL irql;
  KeAcquireSpinLock(&g_whea_dro_lock, &irql);
  WHEA_DEFERRED_RECOVERY_OBJECT *list = g_whea_dro_head;
  g_whea_dro_head = nullptr;
  KeReleaseSpinLock(&g_whea_dro_lock, irql);

  if (!list)
    return FALSE;

  while (list) {
    WHEA_DEFERRED_RECOVERY_OBJECT *cur = list;
    list = (WHEA_DEFERRED_RECOVERY_OBJECT *)cur->Next;
    cur->Next = nullptr;
    PWHEA_DEFERRED_RECOVERY_ROUTINE fn =
        (PWHEA_DEFERRED_RECOVERY_ROUTINE)cur->Routine;
    PVOID ctx = cur->Context;
    __atomic_store_n(&cur->Queued, 0, __ATOMIC_RELEASE);
    if (fn)
      fn(ctx);
  }
  return TRUE;
}

BOOLEAN NTAPI WheaSignalHandlerOverride(ULONG type, ULONG_PTR context)
{
  if (type >= 8u)
    return FALSE;
  PWHEA_SIGNAL_OVERRIDE_HANDLER fn =
      __atomic_load_n(&WheaSignalOverrideHandlers[type], __ATOMIC_ACQUIRE);
  if (!fn)
    return FALSE;
  return fn(type, context);
}

PUCHAR NTAPI PsGetProcessImageFileName(PEPROCESS process);

/* with no room the caller gets the name itself, else a copy cut to its room. */
void NTAPI WheaGetCurrentProcessName(PUCHAR *name, PULONG length)
{
    ULONG room = *length;
    PCSTR image = (PCSTR)PsGetProcessImageFileName(PsCurrentProcess());
    ULONG n = image ? (ULONG)strlen(image) : 10;
    if (!image)
        image = "(Unknown)";
    *length = n;
    if (!room) {
        *name = (PUCHAR)image;
        return;
    }
    if (n > room)
        *length = n = room;
    memcpy(*name, image, n);
}

#define STATUS_HARDWARE_MEMORY_ERROR_ ((NTSTATUS)0xC0000713L)
#define WHEA_OFFLINE_TAG KI_TAG('W', 'h', 'O', 'f')
#define WHEA_OVERRIDE_TAG KI_TAG('W', 'h', 'O', 'v')

typedef BOOLEAN(NTAPI *PWHEA_OFFLINE_NOTIFY_CALLBACK)(ULONG64 pfn,
                                                      BOOLEAN is_memory_error,
                                                      BOOLEAN force,
                                                      PVOID context);

typedef struct _WHEA_OFFLINE_NOTIFY_ENTRY {
  LIST_ENTRY Links;
  PWHEA_OFFLINE_NOTIFY_CALLBACK Callback;
  PVOID Context;
} WHEA_OFFLINE_NOTIFY_ENTRY;

typedef struct _WHEA_PAGE_STATE {
  struct _WHEA_PAGE_STATE *Next;
  ULONG64 Pfn;
  BOOLEAN Poisoned;
  BOOLEAN Offlined;
} WHEA_PAGE_STATE;

static EX_PUSH_LOCK g_offline_lock;
static LIST_ENTRY g_offline_notify_list = {
  &g_offline_notify_list, &g_offline_notify_list
};
static WHEA_PAGE_STATE *g_page_states;
static volatile LONG g_notify_all_offlines_cache;
static volatile LONG g_etw_flushed_count;

typedef struct _WHEA_OVERRIDE_ENTRY {
  BOOLEAN Active;
  ULONG SourceId;
  WHEA_ERROR_SOURCE_CONFIGURATION Config;
} WHEA_OVERRIDE_ENTRY;

static WHEA_OVERRIDE_ENTRY *g_override_table;

typedef NTSTATUS(NTAPI *PWHEA_PRM_TRANSLATE_DIMM)(PVOID dimm_addr,
                                                  PULONG64 phys_addr);
typedef NTSTATUS(NTAPI *PWHEA_PRM_TRANSLATE_PHYS)(ULONG64 phys_addr,
                                                  PVOID dimm_addr);

static PWHEA_PRM_TRANSLATE_DIMM volatile g_prm_translate_dimm;
static PWHEA_PRM_TRANSLATE_PHYS volatile g_prm_translate_phys;

static WHEA_PAGE_STATE *find_page_state_locked(ULONG64 pfn)
{
  for (WHEA_PAGE_STATE *e = g_page_states; e; e = e->Next) {
    if (e->Pfn == pfn)
      return e;
  }
  return nullptr;
}

NTSTATUS NTAPI WheaAttemptClearPoison(ULONG64 physical_address,
                                      BOOLEAN is_memory_error, PVOID context)
{
  (void)context;
  if (!physical_address)
    return STATUS_INVALID_PARAMETER;

  ULONG64 pfn = physical_address >> 12;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_offline_lock);
  WHEA_PAGE_STATE *st = find_page_state_locked(pfn);
  if (st)
    st->Poisoned = FALSE;
  ExfReleasePushLockExclusive(&g_offline_lock);
  KeLeaveCriticalRegion();

  struct {
    ULONG64 PhysicalAddress;
    ULONG64 Pfn;
    BOOLEAN IsMemoryError;
  } payload = {physical_address, pfn, is_memory_error != 0};
  log_event(0x80000031u, 0, &payload, sizeof(payload));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaAttemptPhysicalPageOffline(ULONG64 pfn,
                                              BOOLEAN is_memory_error,
                                              BOOLEAN force, BOOLEAN persist,
                                              PVOID context)
{
  (void)persist;
  (void)context;
  if (!pfn)
    return STATUS_INVALID_PARAMETER;

  PWHEA_OFFLINE_NOTIFY_CALLBACK cbs[16];
  PVOID cb_ctxs[16];
  ULONG cb_count = 0;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_offline_lock);
  for (PLIST_ENTRY l = g_offline_notify_list.Flink;
       l != &g_offline_notify_list && cb_count < RTL_NUMBER_OF(cbs);
       l = l->Flink) {
    WHEA_OFFLINE_NOTIFY_ENTRY *e =
      CONTAINING_RECORD(l, WHEA_OFFLINE_NOTIFY_ENTRY, Links);
    cbs[cb_count] = e->Callback;
    cb_ctxs[cb_count] = e->Context;
    cb_count++;
  }
  ExfReleasePushLockShared(&g_offline_lock);
  KeLeaveCriticalRegion();

  for (ULONG i = 0; i < cb_count; i++)
    cbs[i](pfn, is_memory_error, force, cb_ctxs[i]);

  WHEA_PAGE_STATE *fresh =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh), WHEA_OFFLINE_TAG);

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_offline_lock);
  WHEA_PAGE_STATE *st = find_page_state_locked(pfn);
  if (!st && fresh) {
    st = fresh;
    fresh = nullptr;
    st->Pfn = pfn;
    st->Next = g_page_states;
    g_page_states = st;
  }
  if (st) {
    st->Offlined = TRUE;
    st->Poisoned = is_memory_error != 0;
  }
  ExfReleasePushLockExclusive(&g_offline_lock);
  KeLeaveCriticalRegion();

  if (fresh)
    ExFreePoolWithTag(fresh, WHEA_OFFLINE_TAG);

  struct {
    ULONG64 Pfn;
    BOOLEAN IsMemoryError;
    BOOLEAN Force;
  } payload = {pfn, is_memory_error != 0, force != 0};
  log_event(0x80000032u, 0, &payload, sizeof(payload));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaAttemptRowOffline(ULONG64 pfn, PVOID row_info, ULONG count,
                                     PVOID status_array)
{
  (void)row_info;
  if (!count)
    return STATUS_SUCCESS;

  if (!status_array)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS *results = status_array;
  for (ULONG i = 0; i < count; i++) {
    results[i] = WheaAttemptPhysicalPageOffline(pfn + i, TRUE, FALSE, FALSE,
                                                nullptr);
  }
  return STATUS_SUCCESS;
}

typedef struct _WHEA_ERROR_SOURCE_SUMMARY {
  ULONG ErrorSourceId;
  ULONG MaxRawDataLength;
} WHEA_ERROR_SOURCE_SUMMARY;

NTSTATUS NTAPI WheaGetErrorSourceInfo(ULONG source_type, PULONG count_out,
                                      PVOID *info_out, ULONG pool_tag)
{
  if (!count_out || !info_out)
    return STATUS_INVALID_PARAMETER;

  *count_out = 0;
  *info_out = nullptr;
  whea_initialize();

  ULONG count = 0;
  for (PWHEA_SOURCE s = __atomic_load_n(&g_sources, __ATOMIC_ACQUIRE); s;
       s = s->Next) {
    if (s->Descriptor.Type == source_type &&
        s->Descriptor.State != WheaErrSrcStateRemoved)
      count++;
  }

  if (!count)
    return STATUS_SUCCESS;

  ULONG tag = pool_tag ? pool_tag : WHEA_TAG;
  WHEA_ERROR_SOURCE_SUMMARY *arr =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)count * sizeof(*arr), tag);
  if (!arr)
    return STATUS_NO_MEMORY;

  ULONG idx = 0;
  for (PWHEA_SOURCE s = __atomic_load_n(&g_sources, __ATOMIC_ACQUIRE);
       s && idx < count; s = s->Next) {
    if (s->Descriptor.Type == source_type &&
        s->Descriptor.State != WheaErrSrcStateRemoved) {
      arr[idx].ErrorSourceId = s->Descriptor.ErrorSourceId;
      arr[idx].MaxRawDataLength = s->Descriptor.MaxRawDataLength;
      idx++;
    }
  }

  *count_out = idx;
  *info_out = arr;
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI WheaGetNotifyAllOfflinesPolicy(void)
{
  LONG cached = __atomic_load_n(&g_notify_all_offlines_cache, __ATOMIC_ACQUIRE);
  if (cached)
    return cached == 2;

  BOOLEAN enabled = TRUE;
  if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
    UNICODE_STRING path = RTL_CONSTANT_STRING(
      L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\WHEA\\Policy");
    UNICODE_STRING val = RTL_CONSTANT_STRING(L"NotifyAllOfflines");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(
      &oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE key = nullptr;

    if (NT_SUCCESS(ZwOpenKey(&key, 0x20019u, &oa))) {
      UCHAR raw[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
      ULONG got = 0;
      PKEY_VALUE_PARTIAL_INFORMATION info =
        (PKEY_VALUE_PARTIAL_INFORMATION)raw;
      if (NT_SUCCESS(ZwQueryValueKey(key, &val, KeyValuePartialInformation, raw,
                                     sizeof(raw), &got)) &&
          info->DataLength >= sizeof(ULONG)) {
        enabled = (*(const ULONG *)info->Data) <= 1u;
      }
      ZwClose(key);
    }

    __atomic_store_n(&g_notify_all_offlines_cache, enabled ? 2 : 1,
                     __ATOMIC_RELEASE);
  }

  return enabled;
}

BOOLEAN NTAPI WheaIsAltContextAllocPossible(PEPROCESS process,
                                            BOOLEAN check_vad,
                                            PULONG reason_out)
{
  if (reason_out)
    *reason_out = 0;

  if (!process) {
    if (reason_out)
      *reason_out = 1;
    return FALSE;
  }

  if (process->Terminating || process->Exited || process->SystemProcess) {
    if (reason_out)
      *reason_out = 2;
    return FALSE;
  }

  if (check_vad && !process->Peb) {
    if (reason_out)
      *reason_out = 3;
    return FALSE;
  }

  return TRUE;
}

NTSTATUS NTAPI WheaPrmTranslateDimmAddress(PVOID dimm_addr,
                                           PULONG64 physical_addr_out)
{
  if (!dimm_addr || !physical_addr_out)
    return STATUS_INVALID_PARAMETER;

  *physical_addr_out = 0;
  PWHEA_PRM_TRANSLATE_DIMM fn =
    __atomic_load_n(&g_prm_translate_dimm, __ATOMIC_ACQUIRE);
  if (fn)
    return fn(dimm_addr, physical_addr_out);

  return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI WheaPrmTranslatePhysicalAddress(ULONG64 physical_addr,
                                               PVOID dimm_addr_out)
{
  if (!physical_addr || !dimm_addr_out)
    return STATUS_INVALID_PARAMETER;

  PWHEA_PRM_TRANSLATE_PHYS fn =
    __atomic_load_n(&g_prm_translate_phys, __ATOMIC_ACQUIRE);
  if (fn)
    return fn(physical_addr, dimm_addr_out);

  return STATUS_NOT_SUPPORTED;
}

void NTAPI WheaProcessWaitingETWEvents(void)
{
  if (KeGetCurrentIrql() != PASSIVE_LEVEL)
    return;

  whea_initialize();
  ExAcquireFastMutex(&g_table_lock);
  if (g_deferred_events && g_deferred_bytes) {
    g_deferred_bytes = 0;
    __atomic_add_fetch(&g_etw_flushed_count, 1, __ATOMIC_RELAXED);
  }
  ExReleaseFastMutex(&g_table_lock);
}

void NTAPI WheaRecoveryBugCheck(PWHEA_ERROR_RECORD record,
                                PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
  if (record && source) {
    finalize_record(record, source);
    write_record(0, record);
    bugcheck_system(source, record);
  }

  KeBugCheckEx(WHEA_UNCORRECTABLE_ERROR, source ? source->Type : 0,
               (ULONG_PTR)record, 0, 0);
}

NTSTATUS NTAPI WheaRegisterErrorSourceOverride(
  PWHEA_ERROR_SOURCE_DESCRIPTOR descriptor,
  PWHEA_ERROR_SOURCE_CONFIGURATION config, PVOID context)
{
  if (!descriptor || !config)
    return STATUS_INVALID_PARAMETER;

  if (descriptor->Type > WHEA_TYPE_MAX ||
      descriptor->Type == WHEA_TYPE_DEVICE_DRIVER)
    return STATUS_INVALID_PARAMETER;

  if (!config->Correct || !config->Initialize || !config->CreateRecord ||
      !config->Recover || !config->Uninitialize)
    return STATUS_INVALID_PARAMETER;

  whea_initialize();
  ExAcquireFastMutex(&g_config_lock);

  WHEA_OVERRIDE_ENTRY *table = g_override_table;
  if (!table) {
    table = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                            (WHEA_TYPE_MAX + 1) * sizeof(*table),
                            WHEA_OVERRIDE_TAG);
    if (!table) {
      ExReleaseFastMutex(&g_config_lock);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    g_override_table = table;
  }

  if (table[descriptor->Type].Active) {
    ExReleaseFastMutex(&g_config_lock);
    return STATUS_WHEA_HANDLES_OPEN;
  }

  table[descriptor->Type].Active = TRUE;
  table[descriptor->Type].Config = *config;
  g_config[descriptor->Type].Flags = config->Flags;
  g_config[descriptor->Type].Correct = config->Correct;
  g_config[descriptor->Type].Initialize = config->Initialize;
  g_config[descriptor->Type].CreateRecord = config->CreateRecord;
  g_config[descriptor->Type].Recover = config->Recover;
  g_config[descriptor->Type].Uninitialize = config->Uninitialize;
  g_config[descriptor->Type].Configured = TRUE;
  ExReleaseFastMutex(&g_config_lock);

  descriptor->Flags |= WHEA_SOURCE_FLAG_OVERRIDE;
  NTSTATUS status = WheaAddErrorSource(descriptor, context);
  if (!NT_SUCCESS(status)) {
    ExAcquireFastMutex(&g_config_lock);
    table[descriptor->Type].Active = FALSE;
    g_config[descriptor->Type].Configured = FALSE;
    set_defaults(&g_config[descriptor->Type]);
    ExReleaseFastMutex(&g_config_lock);
    return status;
  }

  ExAcquireFastMutex(&g_config_lock);
  table[descriptor->Type].SourceId = descriptor->ErrorSourceId;
  ExReleaseFastMutex(&g_config_lock);
  return STATUS_SUCCESS;
}

void NTAPI WheaUnregisterErrorSourceOverride(ULONG source_type, ULONG source_id)
{
  if (source_type > WHEA_TYPE_MAX)
    return;

  whea_initialize();
  if (source_id)
    WheaRemoveErrorSource(source_id);

  ExAcquireFastMutex(&g_config_lock);
  if (g_override_table && g_override_table[source_type].Active) {
    g_override_table[source_type].Active = FALSE;
    g_override_table[source_type].SourceId = 0;
    g_config[source_type].Configured = FALSE;
    set_defaults(&g_config[source_type]);
  }
  ExReleaseFastMutex(&g_config_lock);
}

NTSTATUS NTAPI WheaRegisterInUsePageOfflineNotification(PVOID callback,
                                                        PVOID context)
{
  if (!callback)
    return STATUS_INVALID_PARAMETER;

  WHEA_OFFLINE_NOTIFY_ENTRY *entry =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry), WHEA_TAG);
  if (!entry)
    return STATUS_NO_MEMORY;

  entry->Callback = (PWHEA_OFFLINE_NOTIFY_CALLBACK)callback;
  entry->Context = context;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_offline_lock);
  for (PLIST_ENTRY l = g_offline_notify_list.Flink;
       l != &g_offline_notify_list; l = l->Flink) {
    WHEA_OFFLINE_NOTIFY_ENTRY *cur =
      CONTAINING_RECORD(l, WHEA_OFFLINE_NOTIFY_ENTRY, Links);
    if (cur->Callback == entry->Callback) {
      ExfReleasePushLockExclusive(&g_offline_lock);
      KeLeaveCriticalRegion();
      ExFreePoolWithTag(entry, WHEA_TAG);
      return STATUS_OBJECT_NAME_COLLISION;
    }
  }
  InsertTailList(&g_offline_notify_list, &entry->Links);
  ExfReleasePushLockExclusive(&g_offline_lock);
  KeLeaveCriticalRegion();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaUnregisterInUsePageOfflineNotification(PVOID callback)
{
  if (!callback)
    return STATUS_INVALID_PARAMETER;

  WHEA_OFFLINE_NOTIFY_ENTRY *found = nullptr;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_offline_lock);
  for (PLIST_ENTRY l = g_offline_notify_list.Flink;
       l != &g_offline_notify_list; l = l->Flink) {
    WHEA_OFFLINE_NOTIFY_ENTRY *cur =
      CONTAINING_RECORD(l, WHEA_OFFLINE_NOTIFY_ENTRY, Links);
    if (cur->Callback == (PWHEA_OFFLINE_NOTIFY_CALLBACK)callback) {
      RemoveEntryList(&cur->Links);
      found = cur;
      break;
    }
  }
  ExfReleasePushLockExclusive(&g_offline_lock);
  KeLeaveCriticalRegion();

  if (!found)
    return STATUS_NOT_FOUND;

  ExFreePoolWithTag(found, WHEA_TAG);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WheaTerminateProcess(void)
{
  PEPROCESS process = PsCurrentProcess();
  if (!process || process == PsInitialSystemProcess || process->SystemProcess)
    return STATUS_ACCESS_DENIED;

  UCHAR name_buf[32] = {};
  PUCHAR name_ptr = name_buf;
  ULONG name_len = sizeof(name_buf);
  WheaGetCurrentProcessName(&name_ptr, &name_len);
  log_event(0x80000033u, 1, name_buf, name_len);
  return PspTerminateProcess(process, STATUS_HARDWARE_MEMORY_ERROR_);
}
