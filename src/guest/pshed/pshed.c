#include <mime/ddk.h>
#include "rtl.h"

#define PSHED_TAG 0x44485350        /* "PSHD" */
#define PSHED_PLUGIN_TAG 0x69505350 /* "PSPi" */
#define WHEA_INTERNAL_ERROR 0x122
#define WHEA_UNCORRECTABLE_ERROR 0x124
#define NMI_HARDWARE_FAILURE 0x80
#define STATUS_DELETE_PENDING ((NTSTATUS)0xC0000056L)
#define KEY_READ_ 0x20019
#define KEY_WRITE_ 0x20006
#define KEY_VALUE_PARTIAL 2
#define REG_DWORD_ 4
#define REG_OPTION_VOLATILE_ 1

#define HAL_GET_CACHED_ACPI_TABLE 20
#define ACPI_HEST 0x54534548
#define ACPI_BERT 0x54524542

/* functional areas of a plugin: the six of the driver kit, then the three only windows' own plugins use. */
#define FA_DISCOVERY 0x1
#define FA_ERROR_SOURCE_CONTROL 0x2
#define FA_ERROR_RECORD_PERSISTENCE 0x4
#define FA_ERROR_INFO_RETRIEVAL 0x8
#define FA_ERROR_RECOVERY 0x10
#define FA_ERROR_INJECTION 0x20
#define FA_INIT 0x10000000
#define FA_PFA 0x20000000
#define FA_PLUGIN_CTL 0x40000000

#define PLUGIN_VERSION_2 0x20000
#define PLUGIN_VERSION_INTERNAL 0xC0DEC0DE

#define WHEA_ERROR_SOURCE_DESCRIPTOR_VERSION_10 10
#define ALL_PROCESSOR_GROUPS_ 0xFFFF
#define WHEA_ERROR_SOURCE_FLAG_DEFAULTSOURCE 0x80000000

enum {
    WheaErrSrcTypeMCE = 0,
    WheaErrSrcTypeCMC = 1,
    WheaErrSrcTypeCPE = 2,
    WheaErrSrcTypeNMI = 3,
    WheaErrSrcTypePCIe = 4,
    WheaErrSrcTypeGeneric = 5,
    WheaErrSrcTypeINIT = 6,
    WheaErrSrcTypeBOOT = 7,
    WheaErrSrcTypeSCIGeneric = 8,
    WheaErrSrcTypeGenericV2 = 12,
    WheaErrSrcTypeSCIGenericV2 = 13,
    WheaErrSrcTypeMax = 19,
};

enum { WheaErrSrcStateStopped = 1, WheaErrSrcStateStarted = 2 };

NTKERNELAPI NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTKERNELAPI NTSTATUS NTAPI ZwCreateKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, ULONG index,
                                       PUNICODE_STRING klass, ULONG options, PULONG disposition);
NTKERNELAPI NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                                           PULONG returned);
NTKERNELAPI NTSTATUS NTAPI ZwSetValueKey(HANDLE key, PUNICODE_STRING name, ULONG index, ULONG type, PVOID data,
                                         ULONG size);
NTKERNELAPI void NTAPI ExAcquirePushLockExclusiveEx(PEX_PUSH_LOCK lock, ULONG flags);
NTKERNELAPI void NTAPI ExReleasePushLockExclusiveEx(PEX_PUSH_LOCK lock, ULONG flags);
NTKERNELAPI PVOID NTAPI MmMapIoSpaceEx(PHYSICAL_ADDRESS address, SIZE_T size, ULONG protect);

typedef struct PROCESSOR_NUMBER_ {
    USHORT Group;
    UCHAR Number;
    UCHAR Reserved;
} PROCESSOR_NUMBER_;

typedef struct GROUP_AFFINITY_ {
    ULONG_PTR Mask;
    USHORT Group;
    USHORT Reserved[3];
} GROUP_AFFINITY_;

NTKERNELAPI ULONG NTAPI KeQueryActiveProcessorCountEx(USHORT group);
NTKERNELAPI NTSTATUS NTAPI KeGetProcessorNumberFromIndex(ULONG index, PROCESSOR_NUMBER_ *number);
NTKERNELAPI void NTAPI KeSetSystemGroupAffinityThread(GROUP_AFFINITY_ *affinity, GROUP_AFFINITY_ *previous);
NTKERNELAPI void NTAPI KeRevertToUserGroupAffinityThread(GROUP_AFFINITY_ *previous);

typedef struct HAL_DISPATCH {
    ULONG Version;
    PVOID Routines[22];
} HAL_DISPATCH;
NTKERNELAPI extern HAL_DISPATCH HalDispatchTable;

typedef PVOID(NTAPI *GET_CACHED_ACPI_TABLE)(ULONG signature, PCSTR oem_id, PCSTR oem_table_id);

#pragma pack(push, 1)

typedef struct WHEA_NOTIFICATION_DESCRIPTOR {
    UCHAR Type;
    UCHAR Length;
    USHORT Flags;
    ULONG PollInterval;
    ULONG Vector;
    ULONG SwitchToPollingThreshold;
    ULONG SwitchToPollingWindow;
    ULONG ErrorThreshold;
    ULONG ErrorThresholdWindow;
} WHEA_NOTIFICATION_DESCRIPTOR;

typedef struct WHEA_XPF_MC_BANK_DESCRIPTOR {
    UCHAR BankNumber;
    BOOLEAN ClearOnInitialization;
    UCHAR StatusDataFormat;
    UCHAR Flags;
    ULONG ControlMsr;
    ULONG StatusMsr;
    ULONG AddressMsr;
    ULONG MiscMsr;
    ULONG64 ControlData;
} WHEA_XPF_MC_BANK_DESCRIPTOR;

typedef struct WHEA_XPF_MCE_DESCRIPTOR {
    USHORT Type;
    UCHAR Enabled;
    UCHAR NumberOfBanks;
    ULONG Flags;
    ULONG64 MCG_Capability;
    ULONG64 MCG_GlobalControl;
    WHEA_XPF_MC_BANK_DESCRIPTOR Banks[32];
} WHEA_XPF_MCE_DESCRIPTOR;

typedef struct WHEA_XPF_CMC_DESCRIPTOR {
    USHORT Type;
    BOOLEAN Enabled;
    UCHAR NumberOfBanks;
    ULONG Reserved;
    WHEA_NOTIFICATION_DESCRIPTOR Notify;
    WHEA_XPF_MC_BANK_DESCRIPTOR Banks[32];
} WHEA_XPF_CMC_DESCRIPTOR;

typedef struct WHEA_XPF_NMI_DESCRIPTOR {
    USHORT Type;
    BOOLEAN Enabled;
} WHEA_XPF_NMI_DESCRIPTOR;

/* a root port, an endpoint and a bridge share their start: the first ends at the root command, the last has all. */
typedef struct WHEA_AER_DESCRIPTOR {
    USHORT Type;
    BOOLEAN Enabled;
    UCHAR Reserved;
    ULONG BusNumber;
    ULONG Slot;
    USHORT DeviceControl;
    USHORT Flags;
    ULONG UncorrectableErrorMask;
    ULONG UncorrectableErrorSeverity;
    ULONG CorrectableErrorMask;
    ULONG AdvancedCapsAndControl;
    ULONG RootErrorCommand;
    ULONG SecondaryUncorrectableErrorSev;
    ULONG SecondaryCapsAndControl;
} WHEA_AER_DESCRIPTOR;

typedef struct WHEA_GENERIC_ERROR_DESCRIPTOR_V2 {
    USHORT Type;
    UCHAR Reserved;
    UCHAR Enabled;
    ULONG ErrStatusBlockLength;
    ULONG RelatedErrorSourceId;
    UCHAR ErrStatusAddress[12];
    WHEA_NOTIFICATION_DESCRIPTOR Notify;
    UCHAR ReadAckAddress[12];
    ULONG64 ReadAckPreserveMask;
    ULONG64 ReadAckWriteMask;
} WHEA_GENERIC_ERROR_DESCRIPTOR_V2;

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
        WHEA_XPF_MCE_DESCRIPTOR XpfMceDescriptor;
        WHEA_XPF_CMC_DESCRIPTOR XpfCmcDescriptor;
        WHEA_XPF_NMI_DESCRIPTOR XpfNmiDescriptor;
        WHEA_AER_DESCRIPTOR AerDescriptor;
        WHEA_GENERIC_ERROR_DESCRIPTOR_V2 GenErrDescriptor;
    } Info;
} WHEA_ERROR_SOURCE_DESCRIPTOR, *PWHEA_ERROR_SOURCE_DESCRIPTOR;
MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_SOURCE_DESCRIPTOR) == 972, "WHEA_ERROR_SOURCE_DESCRIPTOR");
MIME_STATIC_ASSERT(sizeof(WHEA_XPF_MCE_DESCRIPTOR) == 920, "WHEA_XPF_MCE_DESCRIPTOR");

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
MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_PACKET_V2) == 80, "WHEA_ERROR_PACKET_V2");

#define WHEA_ERROR_PACKET_SIGNATURE 0x41454857 /* "WHEA" */
#define PACKET_PREVIOUS_ERROR 0x1
#define PACKET_ADDRESS_TRANSLATION_REQUIRED 0x40
#define PACKET_ADDRESS_TRANSLATION_COMPLETED 0x80
#define PACKET_RECOVERY_OPTIONAL 0x100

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

typedef struct WHEA_ERROR_RECORD {
    ULONG Signature;
    USHORT Revision;
    ULONG SignatureEnd;
    USHORT SectionCount;
    ULONG Severity;
    ULONG ValidBits;
    ULONG Length;
    UCHAR Rest[104];
    WHEA_ERROR_RECORD_SECTION_DESCRIPTOR SectionDescriptor[];
} WHEA_ERROR_RECORD, *PWHEA_ERROR_RECORD;
MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_RECORD) == 128, "WHEA_ERROR_RECORD");
MIME_STATIC_ASSERT(sizeof(WHEA_ERROR_RECORD_SECTION_DESCRIPTOR) == 72, "WHEA_ERROR_RECORD_SECTION_DESCRIPTOR");

typedef struct XPF_RECOVERY_INFO {
    ULONG FailureReason;
    ULONG Action;
    BOOLEAN ActionRequired;
    BOOLEAN RecoverySucceeded;
    BOOLEAN RecoveryKernel;
    UCHAR Reserved[9];
} XPF_RECOVERY_INFO;

typedef struct WHEA_XPF_MCA_SECTION {
    ULONG VersionNumber;
    UCHAR Middle[36];
    ULONG64 Status;
    UCHAR Registers[224];
    XPF_RECOVERY_INFO RecoveryInfo;
} WHEA_XPF_MCA_SECTION;
MIME_FIELD_AT(WHEA_XPF_MCA_SECTION, RecoveryInfo, 272);

typedef struct WHEA_ERROR_RECOVERY_INFO_SECTION {
    BOOLEAN RecoveryKernel;
    ULONG64 RecoveryAction;
    ULONG RecoveryType;
    KIRQL Irql;
    BOOLEAN RecoverySucceeded;
    ULONG FailureReason;
    CHAR ProcessName[20];
} WHEA_ERROR_RECOVERY_INFO_SECTION;

#define RECOVERY_ACTION_NONE_ATTEMPTED 0x1
#define RECOVERY_ACTION_FORWARDED_TO_VM 0x4

/* the tables of the firmware: every entry of the hardware error source table starts the same way. */
typedef struct HEST_TABLE {
    UCHAR Header[36];
    ULONG ErrorSourceCount;
} HEST_TABLE;

typedef struct HEST_ENTRY {
    USHORT Type;
    USHORT SourceId;
    USHORT RelatedSourceId;
    UCHAR Flags;
    UCHAR Enabled;
    ULONG NumberOfRecords;
    ULONG MaxSections;
} HEST_ENTRY;

#define HEST_GLOBAL 0x2
#define HEST_GHES_ASSIST 0x4

typedef struct HEST_BANK {
    UCHAR BankNumber;
    UCHAR ClearStatusOnInit;
    UCHAR StatusDataFormat;
    UCHAR Reserved;
    ULONG ControlMsr;
    ULONG64 ControlData;
    ULONG StatusMsr;
    ULONG AddressMsr;
    ULONG MiscMsr;
} HEST_BANK;

typedef struct HEST_MCE {
    HEST_ENTRY Entry;
    ULONG64 GlobalCapability;
    ULONG64 GlobalControl;
    UCHAR NumberOfBanks;
    UCHAR Reserved[7];
    HEST_BANK Banks[];
} HEST_MCE;

typedef struct HEST_CMC {
    HEST_ENTRY Entry;
    WHEA_NOTIFICATION_DESCRIPTOR Notify;
    UCHAR NumberOfBanks;
    UCHAR Reserved[3];
    HEST_BANK Banks[];
} HEST_CMC;

typedef struct HEST_NMI {
    HEST_ENTRY Entry;
    ULONG MaxRawDataLength;
} HEST_NMI;

typedef struct HEST_AER {
    HEST_ENTRY Entry;
    ULONG Bus;
    USHORT Device;
    USHORT Function;
    USHORT DeviceControl;
    USHORT Reserved;
    ULONG UncorrectableErrorMask;
    ULONG UncorrectableErrorSeverity;
    ULONG CorrectableErrorMask;
    ULONG AdvancedCapsAndControl;
    ULONG RootErrorCommand;
    ULONG SecondaryUncorrectableErrorSev;
    ULONG SecondaryCapsAndControl;
} HEST_AER;

typedef struct HEST_GENERIC {
    HEST_ENTRY Entry;
    ULONG MaxRawDataLength;
    UCHAR ErrorStatusAddress[12];
    WHEA_NOTIFICATION_DESCRIPTOR Notify;
    ULONG ErrorStatusBlockLength;
    UCHAR ReadAckAddress[12];
    ULONG64 ReadAckPreserveMask;
    ULONG64 ReadAckWriteMask;
} HEST_GENERIC;
MIME_STATIC_ASSERT(sizeof(HEST_MCE) == 40 && sizeof(HEST_CMC) == 48 && sizeof(HEST_NMI) == 20, "hest machine checks");
MIME_STATIC_ASSERT(sizeof(HEST_AER) == 56 && sizeof(HEST_GENERIC) == 92, "hest aer and generic");

typedef struct BERT_TABLE {
    UCHAR Header[36];
    ULONG BootErrorRegionLength;
    ULONG64 BootErrorRegion;
} BERT_TABLE;

/* the status block the firmware leaves in the boot error region. */
typedef struct GENERIC_ERROR_STATUS {
    ULONG BlockStatus;
    ULONG RawDataOffset;
    ULONG RawDataLength;
    ULONG DataLength;
    ULONG ErrorSeverity;
} GENERIC_ERROR_STATUS;

#pragma pack(pop)

typedef NTSTATUS(NTAPI *PI_GET_ALL_ERROR_SOURCES)(PVOID context, PULONG count, PWHEA_ERROR_SOURCE_DESCRIPTOR *sources,
                                                  PULONG length);
typedef NTSTATUS(NTAPI *PI_ERROR_SOURCE)(PVOID context, PWHEA_ERROR_SOURCE_DESCRIPTOR source);
typedef NTSTATUS(NTAPI *PI_WRITE_ERROR_RECORD)(PVOID context, ULONG flags, ULONG length, PWHEA_ERROR_RECORD record);
typedef NTSTATUS(NTAPI *PI_READ_ERROR_RECORD)(PVOID context, ULONG flags, ULONG64 id, PULONG64 next, PULONG length,
                                              PWHEA_ERROR_RECORD record);
typedef NTSTATUS(NTAPI *PI_CLEAR_ERROR_RECORD)(PVOID context, ULONG flags, ULONG64 id);
typedef NTSTATUS(NTAPI *PI_RETRIEVE_ERROR_INFO)(PVOID context, PWHEA_ERROR_SOURCE_DESCRIPTOR source, ULONG64 length,
                                                PWHEA_ERROR_PACKET_V2 packet);
typedef NTSTATUS(NTAPI *PI_ERROR_RECORD)(PVOID context, PWHEA_ERROR_SOURCE_DESCRIPTOR source, ULONG length,
                                         PWHEA_ERROR_RECORD record);
typedef NTSTATUS(NTAPI *PI_ATTEMPT_ERROR_RECOVERY)(PVOID context, ULONG length, PWHEA_ERROR_RECORD record);
typedef NTSTATUS(NTAPI *PI_GET_INJECTION_CAPABILITIES)(PVOID context, PULONG capabilities);
typedef NTSTATUS(NTAPI *PI_INJECT_ERROR)(PVOID context, ULONG64 type, ULONG64 p1, ULONG64 p2, ULONG64 p3, ULONG64 p4);
typedef NTSTATUS(NTAPI *PI_INIT_GLOBAL)(void);
typedef NTSTATUS(NTAPI *PI_INIT_PROC)(ULONG processor);
typedef NTSTATUS(NTAPI *PI_PLUGIN_CTL)(ULONG input_length, PVOID input, PULONG output_length, PVOID output);

typedef struct WHEA_PSHED_PLUGIN_CALLBACKS {
    PI_GET_ALL_ERROR_SOURCES GetAllErrorSources;
    PVOID Reserved;
    PI_ERROR_SOURCE GetErrorSourceInfo;
    PI_ERROR_SOURCE SetErrorSourceInfo;
    PI_ERROR_SOURCE EnableErrorSource;
    PI_ERROR_SOURCE DisableErrorSource;
    PI_WRITE_ERROR_RECORD WriteErrorRecord;
    PI_READ_ERROR_RECORD ReadErrorRecord;
    PI_CLEAR_ERROR_RECORD ClearErrorRecord;
    PI_RETRIEVE_ERROR_INFO RetrieveErrorInfo;
    PI_ERROR_RECORD FinalizeErrorRecord;
    PI_ERROR_RECORD ClearErrorStatus;
    PI_ATTEMPT_ERROR_RECOVERY AttemptRecovery;
    PI_GET_INJECTION_CAPABILITIES GetInjectionCapabilities;
    PI_INJECT_ERROR InjectError;
} WHEA_PSHED_PLUGIN_CALLBACKS;

/* the packet of the driver kit ends at the callbacks, version 2 adds the handle, windows' own plugins the rest. */
typedef struct WHEA_PSHED_PLUGIN_REGISTRATION_PACKET {
    ULONG Length;
    ULONG Version;
    PVOID Context;
    ULONG FunctionalAreaMask;
    ULONG Reserved;
    WHEA_PSHED_PLUGIN_CALLBACKS Callbacks;
    ULONG64 PluginHandle;
    PI_INIT_GLOBAL InitGlobal;
    PI_INIT_PROC InitProc;
    PI_ATTEMPT_ERROR_RECOVERY DoPfa;
    PI_PLUGIN_CTL PluginCtl;
} WHEA_PSHED_PLUGIN_REGISTRATION_PACKET, *PWHEA_PSHED_PLUGIN_REGISTRATION_PACKET;
MIME_FIELD_AT(WHEA_PSHED_PLUGIN_REGISTRATION_PACKET, PluginHandle, 0x90);
MIME_STATIC_ASSERT(sizeof(WHEA_PSHED_PLUGIN_REGISTRATION_PACKET) == 0xB8, "WHEA_PSHED_PLUGIN_REGISTRATION_PACKET");

/* what a registered plugin left: a context for each area it took, and its routines. */
typedef struct PLUGIN {
    PVOID DiscoveryContext;
    PI_GET_ALL_ERROR_SOURCES GetAllErrorSources;
    PI_ERROR_SOURCE GetErrorSourceInfo;
    PVOID ControlContext;
    PI_ERROR_SOURCE SetErrorSourceInfo;
    PI_ERROR_SOURCE EnableErrorSource;
    PI_ERROR_SOURCE DisableErrorSource;
    PVOID PersistenceContext;
    PI_WRITE_ERROR_RECORD WriteErrorRecord;
    PI_READ_ERROR_RECORD ReadErrorRecord;
    PI_CLEAR_ERROR_RECORD ClearErrorRecord;
    PVOID RetrievalContext;
    PI_RETRIEVE_ERROR_INFO RetrieveErrorInfo;
    PI_ERROR_RECORD FinalizeErrorRecord;
    PI_ERROR_RECORD ClearErrorStatus;
    PVOID RecoveryContext;
    PI_ATTEMPT_ERROR_RECOVERY AttemptRecovery;
    PVOID InjectionContext;
    PI_GET_INJECTION_CAPABILITIES GetInjectionCapabilities;
    PI_INJECT_ERROR InjectError;
    PI_INIT_GLOBAL InitGlobal;
    PI_INIT_PROC InitProc;
    PI_ATTEMPT_ERROR_RECOVERY DoPfa;
    PI_PLUGIN_CTL PluginCtl;
} PLUGIN;

typedef struct PSHED_HAL_ENLIGHTENMENTS {
    ULONG64 Value[2];
} PSHED_HAL_ENLIGHTENMENTS;

static const GUID g_boot_notify_type = {0x3D61A466, 0xAB40, 0x409A, {0xA6, 0x98, 0xF3, 0x62, 0xD4, 0x64, 0xB3, 0x8F}};
static const GUID g_recovery_section = {0xC34832A1, 0x02C3, 0x4C52, {0xA9, 0xF1, 0x9F, 0x1D, 0x5D, 0x77, 0x23, 0xFC}};
static const GUID g_xpf_mca_section = {0x8A1E1D01, 0x42F9, 0x4557, {0x9C, 0x33, 0x56, 0x5E, 0x5C, 0xC3, 0xF7, 0xE8}};
static const GUID g_packet_section = {0xE71254E9, 0xC1B9, 0x4940, {0xAB, 0x76, 0x90, 0x97, 0x03, 0xA4, 0x32, 0x0F}};
static const GUID g_nmi_section = {0xE71254E7, 0xC1B9, 0x4940, {0xAB, 0x76, 0x90, 0x97, 0x03, 0xA4, 0x32, 0x0F}};

#define BANK(n) {n, TRUE, 0, 0, 0x400 + 4 * n, 0x401 + 4 * n, 0x402 + 4 * n, 0x403 + 4 * n, ~0ull}
#define BANKS                                                                                                        \
    {BANK(0), BANK(1), BANK(2),  BANK(3),  BANK(4),  BANK(5),  BANK(6),  BANK(7),                                     \
     BANK(8), BANK(9), BANK(10), BANK(11), BANK(12), BANK(13), BANK(14), BANK(15)}
#define DEFAULT_SOURCE(type, raw, records, sections)                                                                 \
    .Length = sizeof(WHEA_ERROR_SOURCE_DESCRIPTOR), .Version = WHEA_ERROR_SOURCE_DESCRIPTOR_VERSION_10, .Type = type, \
    .State = WheaErrSrcStateStopped, .MaxRawDataLength = raw, .NumRecordsToPreallocate = records,                    \
    .MaxSectionsPerRecord = sections, .Flags = WHEA_ERROR_SOURCE_FLAG_DEFAULTSOURCE

/*
 * the sources every x64 machine has before its firmware names any: machine checks and corrected machine checks over
 * six banks, the second polled each minute, the nmi, and the errors of the last boot.
 */
static const WHEA_ERROR_SOURCE_DESCRIPTOR g_default_sources[4] = {
    {DEFAULT_SOURCE(WheaErrSrcTypeMCE, 321, 1, 10),
     .Info.XpfMceDescriptor =
         {.Type = 0, .Enabled = 1, .NumberOfBanks = 6, .MCG_GlobalControl = ~0ull, .Banks = BANKS}},
    {DEFAULT_SOURCE(WheaErrSrcTypeCMC, 321, 3, 10),
     .Info.XpfCmcDescriptor = {.Type = 1,
                               .Enabled = 1,
                               .NumberOfBanks = 6,
                               .Notify = {.Length = sizeof(WHEA_NOTIFICATION_DESCRIPTOR), .PollInterval = 60000},
                               .Banks = BANKS}},
    {DEFAULT_SOURCE(WheaErrSrcTypeNMI, 256, 1, 1), .Info.XpfNmiDescriptor = {.Type = 2, .Enabled = 1}},
    {DEFAULT_SOURCE(WheaErrSrcTypeBOOT, 4096, 1, 8)},
};

static LONG g_initialized;
static BOOLEAN g_osc_implemented, g_amd;
static KEVENT g_source_lock;
static LONG g_hest_processed;
static WHEA_ERROR_SOURCE_DESCRIPTOR *g_hest_sources;
static ULONG g_hest_count;
static const WHEA_ERROR_SOURCE_DESCRIPTOR *g_sources = g_default_sources;
static ULONG g_source_count = RTL_NUMBER_OF(g_default_sources);
static USHORT g_mce_assist = 0xFFFF, g_cmc_assist = 0xFFFF;
static WHEA_ERROR_SOURCE_DESCRIPTOR g_global_rootport, g_global_device, g_global_bridge;
static BOOLEAN g_rootport_valid, g_device_valid, g_bridge_valid;

static const GENERIC_ERROR_STATUS *g_boot_error_region;
static ULONG g_boot_error_region_length;
static ULONG g_boot_error_source_id;

static EX_PUSH_LOCK g_plugin_lock;
static PLUGIN *g_plugin;
static ULONG g_fa_mask;
static ULONG64 g_plugin_handle;
static ULONG g_plugin_handles;
static LONG g_ctl_calls;
static volatile BOOLEAN g_ctl_closed;
static BOOLEAN g_ctl_ready;
static KEVENT g_ctl_idle;
static PSHED_HAL_ENLIGHTENMENTS g_enlightenments;

/* KeGetEffectiveIrql of the kernel: a processor with interrupts off counts as the highest level. */
static KIRQL effective_irql(void)
{
    return __builtin_ia32_readeflags_u64() & 0x200 ? KeGetCurrentIrql() : HIGH_LEVEL;
}

/* plugins are called at dispatch level, from whatever level below it the caller came. */
static BOOLEAN plugin_enter(PKIRQL irql)
{
    if (effective_irql() >= DISPATCH_LEVEL)
        return FALSE;
    *irql = KfRaiseIrql(DISPATCH_LEVEL);
    return TRUE;
}

#define PLUGIN_CALL(status, area, call)                                                                              \
    do {                                                                                                             \
        KIRQL irql_ = PASSIVE_LEVEL;                                                                                 \
        BOOLEAN raised_ = plugin_enter(&irql_);                                                                      \
        if (g_fa_mask & (area))                                                                                      \
            (status) = g_plugin->call;                                                                               \
        if (raised_)                                                                                                 \
            KeLowerIrql(irql_);                                                                                      \
    } while (0)

/* a hal that caches no firmware tables leaves the routine empty: such a machine has none of them. */
static const void *acpi_table(ULONG signature)
{
    GET_CACHED_ACPI_TABLE get = (GET_CACHED_ACPI_TABLE)HalDispatchTable.Routines[HAL_GET_CACHED_ACPI_TABLE];
    return get ? get(signature, nullptr, nullptr) : nullptr;
}

PVOID NTAPI PshedAllocateMemory(ULONG size)
{
    return ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED, size, PSHED_PLUGIN_TAG);
}

void NTAPI PshedFreeMemory(PVOID address)
{
    ExFreePoolWithTag(address, PSHED_PLUGIN_TAG);
}

BOOLEAN NTAPI PshedIsSystemWheaEnabled(void)
{
    return g_osc_implemented;
}

void NTAPI PshedSetHalEnlightenments(const PSHED_HAL_ENLIGHTENMENTS *enlightenments)
{
    g_enlightenments = *enlightenments;
}

void NTAPI PshedGetHalEnlightenments(PSHED_HAL_ENLIGHTENMENTS *enlightenments)
{
    *enlightenments = g_enlightenments;
}

BOOLEAN NTAPI PshedArePluginsPresent(void)
{
    return g_fa_mask != 0;
}

BOOLEAN NTAPI PshedInitAvailable(void)
{
    return (g_fa_mask & FA_INIT) != 0;
}

void NTAPI PshedInitGlobal(void)
{
    if (g_fa_mask & FA_INIT)
        g_plugin->InitGlobal();
}

void NTAPI PshedInitProc(ULONG processor)
{
    if (g_fa_mask & FA_INIT)
        g_plugin->InitProc(processor);
}

NTSTATUS NTAPI PshedDoPfa(PWHEA_ERROR_RECORD record)
{
    if (!(g_fa_mask & FA_PFA))
        return STATUS_SUCCESS;
    return g_plugin->DoPfa(g_plugin->RecoveryContext, record->Length, record);
}

/*
 * the remove lock windows keeps for the control routine, counted here: a registered plugin holds one entry, each
 * call in progress another, and a plugin that leaves closes the gate and waits for the count to run out.
 */
static void ctl_leave(void)
{
    if (!__sync_sub_and_fetch(&g_ctl_calls, 1))
        KeSetEvent(&g_ctl_idle, 0, FALSE);
}

static BOOLEAN ctl_enter(void)
{
    __sync_add_and_fetch(&g_ctl_calls, 1);
    if (!g_ctl_closed)
        return TRUE;
    ctl_leave();
    return FALSE;
}

/* a call that got in while one plugin left and another came finds the routine of the new one, which may have none. */
NTSTATUS NTAPI PshedDoPluginCtl(ULONG input_length, PVOID input, PULONG output_length, PVOID output)
{
    if (!(g_fa_mask & FA_PLUGIN_CTL)) {
        *output_length = 0;
        return STATUS_NOT_SUPPORTED;
    }
    if (!ctl_enter())
        return STATUS_DELETE_PENDING;
    PI_PLUGIN_CTL ctl = g_plugin->PluginCtl;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    if (ctl)
        status = ctl(input_length, input, output_length, output);
    else
        *output_length = 0;
    ctl_leave();
    return status;
}

/* a synchronization the library never had work for. */
static KSPIN_LOCK g_pshed_sync_lock = 0;

BOOLEAN NTAPI PshedSynchronizeExecution(
  PWHEA_ERROR_SOURCE_DESCRIPTOR source,
  PVOID routine,
  PVOID context
)
{
  (void)source;
  if (!routine) {
    return FALSE;
  }
  KIRQL irql;
  KeAcquireSpinLock(&g_pshed_sync_lock, &irql);
  BOOLEAN ok = ((BOOLEAN(NTAPI *)(PVOID))routine)(context);
  KeReleaseSpinLock(&g_pshed_sync_lock, irql);
  return ok;
}

/*
 * HalBugCheckSystem of the hal, which this kernel does not export: the stop of an uncorrectable hardware error, with
 * the status of the machine check bank when the record has one. an nmi the hypervisor did not raise stops as a
 * hardware failure with the first byte the nmi left.
 */
DECLSPEC_NORETURN void NTAPI PshedBugCheckSystem(PWHEA_ERROR_SOURCE_DESCRIPTOR source, PWHEA_ERROR_RECORD record)
{
    ULONG64 status = 0;
    for (ULONG i = 0; record && i < record->SectionCount; i++) {
        const WHEA_ERROR_RECORD_SECTION_DESCRIPTOR *section = &record->SectionDescriptor[i];
        const UCHAR *data = (const UCHAR *)record + section->SectionOffset;
        if (!memcmp(&section->SectionType, &g_nmi_section, sizeof(GUID))) {
            if (!(data[8] & 1))
                KeBugCheckEx(NMI_HARDWARE_FAILURE, 0x4F4454, data[0], 0, 0);
            continue;
        }
        if (memcmp(&section->SectionType, &g_xpf_mca_section, sizeof(GUID)))
            continue;
        status = ((const WHEA_XPF_MCA_SECTION *)data)->Status;
        break;
    }
    KeBugCheckEx(WHEA_UNCORRECTABLE_ERROR, source ? source->Type : 255, (ULONG_PTR)record, (ULONG)(status >> 32),
                 (ULONG)status);
}

static void *find_section(PWHEA_ERROR_RECORD record, const GUID *type)
{
    for (ULONG i = 0; i < record->SectionCount; i++)
        if (!memcmp(&record->SectionDescriptor[i].SectionType, type, sizeof(GUID)))
            return (PUCHAR)record + record->SectionDescriptor[i].SectionOffset;
    return nullptr;
}

/*
 * PshedpPopulateRecoverySection of PSHED: what the machine check handler recorded of its recovery, kept in the
 * section the packet points at, goes to the section of the record and to the recovery section a reader looks at.
 */
static void populate_recovery_section(PWHEA_ERROR_RECORD record)
{
    static const UCHAR reasons[] = {7, 6, 5, 4, 3, 8, 9, 10, 12, 13, 14};
    WHEA_ERROR_RECOVERY_INFO_SECTION *recovery = find_section(record, &g_recovery_section);
    WHEA_XPF_MCA_SECTION *mca = recovery ? find_section(record, &g_xpf_mca_section) : nullptr;
    if (!mca || mca->VersionNumber < 3)
        return;
    const WHEA_ERROR_PACKET_V2 *packet = find_section(record, &g_packet_section);
    if (!packet)
        return;
    const WHEA_XPF_MCA_SECTION *source = (const WHEA_XPF_MCA_SECTION *)(ULONG_PTR)packet->Context;
    if (source->VersionNumber < 3)
        return;
    mca->RecoveryInfo = source->RecoveryInfo;
    const XPF_RECOVERY_INFO *info = &mca->RecoveryInfo;
    if (!(info->Action & 1))
        return;
    recovery->RecoveryAction &= ~(ULONG64)RECOVERY_ACTION_NONE_ATTEMPTED;
    if (info->Action & 2)
        recovery->RecoveryAction |= RECOVERY_ACTION_FORWARDED_TO_VM;
    for (ULONG i = 0; i < RTL_NUMBER_OF(reasons); i++) {
        if (info->FailureReason & (1u << i)) {
            recovery->FailureReason = reasons[i];
            break;
        }
    }
    recovery->RecoveryType = info->ActionRequired ? 1 : 2;
    recovery->RecoverySucceeded = info->RecoverySucceeded;
    recovery->RecoveryKernel = info->RecoveryKernel;
}

NTSTATUS NTAPI PshedAttemptErrorRecovery(PWHEA_ERROR_RECORD record)
{
    if (!record)
        return STATUS_INVALID_PARAMETER;
    populate_recovery_section(record);
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    PLUGIN_CALL(status, FA_ERROR_RECOVERY, AttemptRecovery(g_plugin->RecoveryContext, record->Length, record));
    return status;
}

NTSTATUS NTAPI PshedFinalizeErrorRecord(PWHEA_ERROR_RECORD record, PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    PLUGIN_CALL(status, FA_ERROR_INFO_RETRIEVAL,
                FinalizeErrorRecord(g_plugin->RetrievalContext, source, record->Length, record));
    return status;
}

/* on amd an error that still waits for its address is fatal, unless the platform called its recovery optional. */
NTSTATUS NTAPI PshedRetrieveErrorInfo(PWHEA_ERROR_PACKET_V2 packet, PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
    if (!packet)
        return STATUS_NOT_FOUND;
    NTSTATUS status = STATUS_NOT_FOUND;
    if (source) {
        status = STATUS_NOT_SUPPORTED;
        PLUGIN_CALL(status, FA_ERROR_INFO_RETRIEVAL,
                    RetrieveErrorInfo(g_plugin->RetrievalContext, source, packet->Length, packet));
    }
    if (g_amd && (packet->Flags & PACKET_ADDRESS_TRANSLATION_REQUIRED) &&
        !(packet->Flags & PACKET_ADDRESS_TRANSLATION_COMPLETED) && !packet->ErrorSeverity)
        packet->ErrorSeverity = packet->Flags & PACKET_RECOVERY_OPTIONAL ? 2 : 1;
    return status;
}

/* machine checks, the nmi, init and the boot errors cannot be turned off. */
NTSTATUS NTAPI PshedDisableErrorSource(PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
    if (source->Type == WheaErrSrcTypeMCE || source->Type == WheaErrSrcTypeNMI ||
        source->Type == WheaErrSrcTypeINIT || source->Type == WheaErrSrcTypeBOOT)
        return STATUS_NOT_SUPPORTED;
    source->State = WheaErrSrcStateStopped;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    if (g_fa_mask & FA_ERROR_SOURCE_CONTROL)
        PLUGIN_CALL(status, FA_ERROR_SOURCE_CONTROL, DisableErrorSource(g_plugin->ControlContext, source));
    return status;
}

NTSTATUS NTAPI PshedEnableErrorSource(PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
    source->State = WheaErrSrcStateStarted;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    if (g_fa_mask & FA_ERROR_SOURCE_CONTROL)
        PLUGIN_CALL(status, FA_ERROR_SOURCE_CONTROL, EnableErrorSource(g_plugin->ControlContext, source));
    return status;
}

/*
 * windows first asks the kernel for the source by its id, WheaGetErrorSource, and hands a source the kernel knows to
 * the plugin. this kernel keeps no table of error sources and exports no way to ask, so no id is found.
 */
NTSTATUS NTAPI PshedSetErrorSourceInfo(PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
  if (!source) {
    return STATUS_INVALID_PARAMETER;
  }
  NTSTATUS status = STATUS_NOT_FOUND;
  if (g_fa_mask & FA_ERROR_SOURCE_CONTROL) {
    PLUGIN_CALL(
      status,
      FA_ERROR_SOURCE_CONTROL,
      SetErrorSourceInfo(g_plugin->ControlContext, source)
    );
  }
  return status;
}

static void copy_bank(WHEA_XPF_MC_BANK_DESCRIPTOR *to, const HEST_BANK *from)
{
    to->BankNumber = from->BankNumber;
    to->ClearOnInitialization = from->ClearStatusOnInit;
    to->StatusDataFormat = from->StatusDataFormat;
    to->Flags = from->Reserved;
    to->ControlMsr = from->ControlMsr;
    to->StatusMsr = from->StatusMsr;
    to->AddressMsr = from->AddressMsr;
    to->MiscMsr = from->MiscMsr;
    to->ControlData = from->ControlData;
}

/* one to thirty two banks, numbered in order, each with a status format windows knows. */
static BOOLEAN banks_valid(const HEST_BANK *banks, UCHAR count)
{
    if (count < 1 || count > 32)
        return FALSE;
    for (UCHAR i = 0; i < count; i++)
        if (banks[i].BankNumber != i || banks[i].StatusDataFormat > 2)
            return FALSE;
    return TRUE;
}

static void source_from_entry(WHEA_ERROR_SOURCE_DESCRIPTOR *source, const HEST_ENTRY *entry, ULONG type, ULONG raw)
{
    source->Length = sizeof(*source);
    source->Version = WHEA_ERROR_SOURCE_DESCRIPTOR_VERSION_10;
    source->Type = type;
    source->State = WheaErrSrcStateStopped;
    source->MaxRawDataLength = raw;
    source->NumRecordsToPreallocate = entry->NumberOfRecords;
    source->MaxSectionsPerRecord = entry->MaxSections;
    source->PlatformErrorSourceId = entry->SourceId;
    source->Flags = entry->Flags;
}

/* the routines below fill a source from an entry of the table and return the size of the entry, zero for a bad one. */
static ULONG source_from_mce(const HEST_MCE *entry, WHEA_ERROR_SOURCE_DESCRIPTOR *source)
{
    if (!banks_valid(entry->Banks, entry->NumberOfBanks))
        return 0;
    source_from_entry(source, &entry->Entry, WheaErrSrcTypeMCE, 256);
    WHEA_XPF_MCE_DESCRIPTOR *mce = &source->Info.XpfMceDescriptor;
    mce->Type = entry->Entry.Type;
    mce->Enabled = entry->Entry.Enabled;
    mce->NumberOfBanks = entry->NumberOfBanks;
    mce->MCG_Capability = entry->GlobalCapability;
    mce->MCG_GlobalControl = entry->GlobalControl;
    for (UCHAR i = 0; i < entry->NumberOfBanks; i++)
        copy_bank(&mce->Banks[i], &entry->Banks[i]);
    return sizeof(*entry) + entry->NumberOfBanks * sizeof(HEST_BANK);
}

/* a corrected check is polled at an interval or raises a local interrupt. any other notification is left out. */
static ULONG source_from_cmc(const HEST_CMC *entry, WHEA_ERROR_SOURCE_DESCRIPTOR *source)
{
    if (!banks_valid(entry->Banks, entry->NumberOfBanks))
        return 0;
    source_from_entry(source, &entry->Entry, WheaErrSrcTypeCMC, 256);
    WHEA_XPF_CMC_DESCRIPTOR *cmc = &source->Info.XpfCmcDescriptor;
    cmc->Type = entry->Entry.Type;
    cmc->Enabled = entry->Entry.Enabled;
    cmc->NumberOfBanks = entry->NumberOfBanks;
    if (entry->Notify.Type == 2 || (entry->Notify.Type == 0 && entry->Notify.PollInterval))
        cmc->Notify = entry->Notify;
    for (UCHAR i = 0; i < entry->NumberOfBanks; i++)
        copy_bank(&cmc->Banks[i], &entry->Banks[i]);
    return sizeof(*entry) + entry->NumberOfBanks * sizeof(HEST_BANK);
}

static ULONG source_from_nmi(const HEST_NMI *entry, WHEA_ERROR_SOURCE_DESCRIPTOR *source)
{
    if (!entry->MaxRawDataLength)
        return 0;
    source_from_entry(source, &entry->Entry, WheaErrSrcTypeNMI, entry->MaxRawDataLength);
    return sizeof(*entry);
}

/* types 6, 7 and 8: a root port, an endpoint, a bridge. one marked global stands for every device of its kind. */
static ULONG source_from_aer(const HEST_AER *entry, WHEA_ERROR_SOURCE_DESCRIPTOR *source)
{
    source_from_entry(source, &entry->Entry, WheaErrSrcTypePCIe, 56);
    WHEA_AER_DESCRIPTOR *aer = &source->Info.AerDescriptor;
    aer->Type = entry->Entry.Type;
    aer->Enabled = entry->Entry.Enabled;
    aer->BusNumber = entry->Bus;
    aer->Slot = (aer->Slot & ~0xFFu) | (entry->Device & 0x1F) | ((entry->Function << 5) & 0xE0);
    aer->DeviceControl = entry->DeviceControl;
    aer->UncorrectableErrorMask = entry->UncorrectableErrorMask;
    aer->UncorrectableErrorSeverity = entry->UncorrectableErrorSeverity;
    aer->CorrectableErrorMask = entry->CorrectableErrorMask;
    aer->AdvancedCapsAndControl = entry->AdvancedCapsAndControl;
    BOOLEAN global = (entry->Entry.Flags & HEST_GLOBAL) != 0;
    switch (entry->Entry.Type) {
    case 6:
        aer->RootErrorCommand = entry->RootErrorCommand;
        if (global) {
            g_rootport_valid = TRUE;
            g_global_rootport = *source;
        }
        return 48;
    case 7:
        if (global) {
            g_device_valid = TRUE;
            g_global_device = *source;
        }
        return 44;
    default:
        aer->RootErrorCommand = entry->RootErrorCommand;
        aer->SecondaryUncorrectableErrorSev = entry->SecondaryUncorrectableErrorSev;
        aer->SecondaryCapsAndControl = entry->SecondaryCapsAndControl;
        if (global) {
            g_bridge_valid = TRUE;
            g_global_bridge = *source;
        }
        return 56;
    }
}

/* types 9 and 10: a generic source and its second version with the acknowledge register. an sci has types its own. */
static ULONG source_from_generic(const HEST_GENERIC *entry, WHEA_ERROR_SOURCE_DESCRIPTOR *source)
{
    BOOLEAN v2 = entry->Entry.Type == 10, sci = entry->Notify.Type == 3;
    if (!entry->MaxRawDataLength || !entry->ErrorStatusBlockLength ||
        entry->MaxRawDataLength > entry->ErrorStatusBlockLength)
        return 0;
    ULONG type = v2 ? (sci ? WheaErrSrcTypeSCIGenericV2 : WheaErrSrcTypeGenericV2)
                    : (sci ? WheaErrSrcTypeSCIGeneric : WheaErrSrcTypeGeneric);
    source_from_entry(source, &entry->Entry, type, entry->MaxRawDataLength);
    WHEA_GENERIC_ERROR_DESCRIPTOR_V2 *generic = &source->Info.GenErrDescriptor;
    generic->Type = entry->Entry.Type;
    generic->Enabled = entry->Entry.Enabled;
    generic->ErrStatusBlockLength = entry->ErrorStatusBlockLength;
    generic->RelatedErrorSourceId = entry->Entry.RelatedSourceId;
    memcpy(generic->ErrStatusAddress, entry->ErrorStatusAddress, sizeof(generic->ErrStatusAddress));
    generic->Notify = entry->Notify;
    if (!v2)
        return 64;
    memcpy(generic->ReadAckAddress, entry->ReadAckAddress, sizeof(generic->ReadAckAddress));
    generic->ReadAckPreserveMask = entry->ReadAckPreserveMask;
    generic->ReadAckWriteMask = entry->ReadAckWriteMask;
    return 92;
}

static BOOLEAN entry_valid(const HEST_ENTRY *entry)
{
    return entry->NumberOfRecords && entry->MaxSections && !(entry->Flags & 0xF8) && entry->Type <= 10;
}

/*
 * PshedpProcessHEST of PSHED. a first walk finds the machine check sources a generic source assists, a second
 * builds the sources. a generic source that assists one is skipped, and the walk then steps by the size of the entry
 * before it, as windows does. one bad entry drops the whole table.
 */
static void process_hest(void)
{
    g_rootport_valid = FALSE;
    g_device_valid = FALSE;
    const HEST_TABLE *table = acpi_table(ACPI_HEST);
    if (!table || !table->ErrorSourceCount)
        return;
    ULONG count = table->ErrorSourceCount, size = count * sizeof(WHEA_ERROR_SOURCE_DESCRIPTOR);
    g_hest_count = count;
    g_hest_sources = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, PSHED_TAG);
    if (!g_hest_sources)
        KeBugCheckEx(WHEA_INTERNAL_ERROR, 1, size, count, 0);
    const HEST_ENTRY *first = (const HEST_ENTRY *)(table + 1), *entry = first;
    BOOLEAN valid = TRUE;
    for (ULONG i = 0; valid && i < count; i++) {
        if (!entry_valid(entry) || (entry->Type >= 3 && entry->Type <= 5)) {
            valid = FALSE;
            break;
        }
        switch (entry->Type) {
        case 0:
            if (entry->Flags & HEST_GHES_ASSIST)
                g_mce_assist = entry->SourceId;
            size = sizeof(HEST_MCE) + ((const HEST_MCE *)entry)->NumberOfBanks * sizeof(HEST_BANK);
            break;
        case 1:
            if (entry->Flags & HEST_GHES_ASSIST)
                g_cmc_assist = entry->SourceId;
            size = sizeof(HEST_CMC) + ((const HEST_CMC *)entry)->NumberOfBanks * sizeof(HEST_BANK);
            break;
        case 2:
            size = sizeof(HEST_NMI);
            break;
        case 6:
            size = 48;
            break;
        case 7:
            size = 44;
            break;
        case 8:
            size = 56;
            break;
        case 9:
            size = 64;
            break;
        default:
            size = 92;
            break;
        }
        if (g_mce_assist != 0xFFFF && g_cmc_assist != 0xFFFF)
            break;
        entry = (const HEST_ENTRY *)((const UCHAR *)entry + size);
    }
    ULONG made = 0;
    entry = first;
    for (ULONG i = 0; valid && i < count; i++) {
        WHEA_ERROR_SOURCE_DESCRIPTOR *source = &g_hest_sources[made];
        if (!entry_valid(entry) || (entry->Type >= 3 && entry->Type <= 5)) {
            valid = FALSE;
            break;
        }
        switch (entry->Type) {
        case 0:
            size = source_from_mce((const HEST_MCE *)entry, source);
            made++;
            break;
        case 1:
            size = source_from_cmc((const HEST_CMC *)entry, source);
            made++;
            break;
        case 2:
            size = source_from_nmi((const HEST_NMI *)entry, source);
            made++;
            break;
        case 6:
        case 7:
        case 8:
            size = source_from_aer((const HEST_AER *)entry, source);
            made++;
            break;
        default:
            if (entry->RelatedSourceId != 0xFFFF &&
                (entry->RelatedSourceId == g_mce_assist || entry->RelatedSourceId == g_cmc_assist))
                break;
            size = source_from_generic((const HEST_GENERIC *)entry, source);
            made++;
            break;
        }
        if (!size)
            valid = FALSE;
        entry = (const HEST_ENTRY *)((const UCHAR *)entry + size);
    }
    if (!valid) {
        ExFreePoolWithTag(g_hest_sources, PSHED_TAG);
        g_hest_sources = nullptr;
        return;
    }
    if (!made || made >= g_hest_count)
        return;
    g_hest_count = made;
    size = made * sizeof(WHEA_ERROR_SOURCE_DESCRIPTOR);
    WHEA_ERROR_SOURCE_DESCRIPTOR *fit = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED, size, PSHED_TAG);
    if (!fit)
        return;
    memcpy(fit, g_hest_sources, size);
    ExFreePoolWithTag(g_hest_sources, PSHED_TAG);
    g_hest_sources = fit;
}

static BOOLEAN source_appended(ULONG type)
{
    return type == WheaErrSrcTypePCIe || type == WheaErrSrcTypeGeneric || type == WheaErrSrcTypeSCIGeneric ||
           type == WheaErrSrcTypeGenericV2 || type == WheaErrSrcTypeSCIGenericV2;
}

/*
 * PshedpInitializeErrorSourceInfo of PSHED: the four default sources, then what the firmware named. its
 * machine check, corrected machine check and nmi take the place of the defaults, bus and generic sources follow.
 */
static void initialize_error_sources(void)
{
    if (!g_hest_sources) {
        g_sources = g_default_sources;
        g_source_count = RTL_NUMBER_OF(g_default_sources);
        return;
    }
    ULONG count = RTL_NUMBER_OF(g_default_sources);
    for (ULONG i = 0; i < g_hest_count; i++)
        if (source_appended(g_hest_sources[i].Type))
            count++;
    WHEA_ERROR_SOURCE_DESCRIPTOR *sources = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED,
                                                            (SIZE_T)count * sizeof(*sources), PSHED_TAG);
    if (!sources)
        KeBugCheckEx(WHEA_INTERNAL_ERROR, 8, count, 0, 0);
    memcpy(sources, g_default_sources, sizeof(g_default_sources));
    ULONG next = RTL_NUMBER_OF(g_default_sources);
    for (ULONG i = 0; i < g_hest_count; i++) {
        const WHEA_ERROR_SOURCE_DESCRIPTOR *source = &g_hest_sources[i];
        if (source->Type == WheaErrSrcTypeMCE)
            sources[0] = *source;
        else if (source->Type == WheaErrSrcTypeCMC)
            sources[1] = *source;
        else if (source->Type == WheaErrSrcTypeNMI)
            sources[2] = *source;
        else if (source_appended(source->Type))
            sources[next++] = *source;
    }
    g_sources = sources;
    g_source_count = count;
}

static void lock_sources(void)
{
    KeWaitForSingleObject(&g_source_lock, Executive, KernelMode, FALSE, nullptr);
}

static void unlock_sources(void)
{
    KeSetEvent(&g_source_lock, 0, FALSE);
}

/* the table of the firmware is read once, the first time someone asks below dispatch level. */
static void process_error_sources(void)
{
    if (g_hest_processed)
        return;
    lock_sources();
    if (!g_hest_processed) {
        process_hest();
        initialize_error_sources();
        __sync_synchronize();
        g_hest_processed = 1;
    }
    unlock_sources();
}

/* a bus source is one device: a global source of its kind describes it, except for where it sits. */
static void fill_from_global(PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
    const WHEA_ERROR_SOURCE_DESCRIPTOR *global = nullptr;
    switch (source->Info.AerDescriptor.Type) {
    case 6:
        global = g_rootport_valid ? &g_global_rootport : nullptr;
        break;
    case 7:
        global = g_device_valid ? &g_global_device : nullptr;
        break;
    case 8:
        global = g_bridge_valid ? &g_global_bridge : nullptr;
        break;
    }
    if (!global)
        return;
    ULONG bus = source->Info.AerDescriptor.BusNumber, slot = source->Info.AerDescriptor.Slot;
    *source = *global;
    source->Info.AerDescriptor.BusNumber = bus;
    source->Info.AerDescriptor.Slot = slot;
}

/*
 * PshedpGetErrorSourceInfo of PSHED: the first source of the type, where a bus source also has to sit on the
 * bus and slot asked for, and a generic one to carry the platform id asked for.
 */
static NTSTATUS get_error_source(ULONG type, PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
    if (type == WheaErrSrcTypePCIe)
        fill_from_global(source);
    for (ULONG i = 0; i < g_source_count; i++) {
        const WHEA_ERROR_SOURCE_DESCRIPTOR *known = &g_sources[i];
        if (known->Type != type)
            continue;
        if (type == WheaErrSrcTypePCIe) {
            if (known->Info.AerDescriptor.BusNumber != source->Info.AerDescriptor.BusNumber ||
                known->Info.AerDescriptor.Slot != source->Info.AerDescriptor.Slot)
                continue;
        } else if (type == WheaErrSrcTypeGeneric || type == WheaErrSrcTypeSCIGeneric ||
                   type == WheaErrSrcTypeGenericV2 || type == WheaErrSrcTypeSCIGenericV2) {
            if (known->PlatformErrorSourceId != source->PlatformErrorSourceId)
                continue;
        }
        *source = *known;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_FOUND;
}

/* a discovery plugin has the last word on the source, and windows then reports the call unsupported. */
NTSTATUS NTAPI PshedGetErrorSourceInfo(ULONG type, PWHEA_ERROR_SOURCE_DESCRIPTOR source)
{
    if (g_initialized < 2 && KeGetCurrentIrql() < DISPATCH_LEVEL)
        process_error_sources();
    NTSTATUS status = get_error_source(type, source);
    if (!(g_fa_mask & FA_DISCOVERY))
        return status;
    PLUGIN_CALL(status, FA_DISCOVERY, GetErrorSourceInfo(g_plugin->DiscoveryContext, source));
    return STATUS_NOT_SUPPORTED;
}

/* PshedpValidateErrorSource of PSHED. */
static NTSTATUS validate_sources(ULONG count, const WHEA_ERROR_SOURCE_DESCRIPTOR *sources, ULONG length)
{
    if (length != count * sizeof(*sources))
        return STATUS_UNSUCCESSFUL;
    for (ULONG i = 0; i < count; i++) {
        const WHEA_ERROR_SOURCE_DESCRIPTOR *source = &sources[i];
        if (source->Length != sizeof(*source) || source->Version != WHEA_ERROR_SOURCE_DESCRIPTOR_VERSION_10 ||
            (LONG)source->Type >= WheaErrSrcTypeMax || !source->MaxRawDataLength ||
            !source->NumRecordsToPreallocate || !source->MaxSectionsPerRecord)
            return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

/*
 * the sources as an array in the caller's buffer of PshedAllocateMemory. a discovery plugin may hand another array.
 * one that fails or does not validate is dropped for the array the library made.
 */
NTSTATUS NTAPI PshedGetAllErrorSources(PULONG count, PWHEA_ERROR_SOURCE_DESCRIPTOR *sources, PULONG length)
{
    lock_sources();
    ULONG needed = g_source_count * sizeof(WHEA_ERROR_SOURCE_DESCRIPTOR);
    BOOLEAN fits = *length >= needed;
    if (fits)
        memcpy(*sources, g_sources, needed);
    *length = needed;
    *count = fits ? g_source_count : 0;
    unlock_sources();
    if (!fits)
        return STATUS_BUFFER_TOO_SMALL;
    if (!(g_fa_mask & FA_DISCOVERY))
        return STATUS_SUCCESS;
    PWHEA_ERROR_SOURCE_DESCRIPTOR own = PshedAllocateMemory(*length);
    if (!own)
        return STATUS_SUCCESS;
    memcpy(own, *sources, *length);
    ULONG own_count = *count, own_length = *length;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    PLUGIN_CALL(status, FA_DISCOVERY, GetAllErrorSources(g_plugin->DiscoveryContext, count, sources, length));
    if (status == STATUS_SUCCESS)
        status = validate_sources(*count, *sources, *length);
    if (NT_SUCCESS(status)) {
        ExFreePoolWithTag(own, PSHED_PLUGIN_TAG);
        return status;
    }
    if (*sources)
        ExFreePoolWithTag(*sources, PSHED_PLUGIN_TAG);
    *sources = own;
    *length = own_length;
    *count = own_count;
    return STATUS_SUCCESS;
}

/*
 * the record store. windows keeps records in the erst of the firmware or in efi variables. this library drives
 * neither, so without a persistence plugin it answers as windows does on firmware that supports no record store.
 */
NTSTATUS NTAPI PshedReadErrorRecord(ULONG flags, ULONG64 id, PULONG64 next, PULONG length, PWHEA_ERROR_RECORD *record)
{
    if (!(g_fa_mask & FA_ERROR_RECORD_PERSISTENCE))
        return STATUS_NOT_IMPLEMENTED;
    ULONG size = 0;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    PLUGIN_CALL(status, FA_ERROR_RECORD_PERSISTENCE,
                ReadErrorRecord(g_plugin->PersistenceContext, flags, id, next, &size, nullptr));
    if (status != STATUS_BUFFER_TOO_SMALL)
        return status;
    PWHEA_ERROR_RECORD found = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED, size, PSHED_TAG);
    if (!found)
        return STATUS_INSUFFICIENT_RESOURCES;
    status = STATUS_NOT_SUPPORTED;
    PLUGIN_CALL(status, FA_ERROR_RECORD_PERSISTENCE,
                ReadErrorRecord(g_plugin->PersistenceContext, flags, id, next, &size, found));
    *length = size;
    *record = found;
    return status;
}

/*
 * a record that is not a dummy write is packed first: its sections moved up against the descriptors, in order. a
 * store too small for it would get a shortened record, which only the stores of the firmware ask for. windows trusts
 * the offsets of the record. here one that names bytes past the length given is refused before anything moves.
 */
NTSTATUS NTAPI PshedWriteErrorRecord(ULONG flags, ULONG length, PWHEA_ERROR_RECORD record)
{
    if (!record || length <= 200)
        return STATUS_INVALID_PARAMETER;
    if (!(flags & 1)) {
        ULONG at = sizeof(*record) + record->SectionCount * sizeof(record->SectionDescriptor[0]);
        BOOLEAN moved = FALSE;
        ULONG64 packed = at;
        if (at > length)
            return STATUS_INVALID_PARAMETER;
        for (ULONG i = 0; i < record->SectionCount; i++) {
            const WHEA_ERROR_RECORD_SECTION_DESCRIPTOR *section = &record->SectionDescriptor[i];
            packed += section->SectionLength;
            if (section->SectionOffset > length || section->SectionLength > length - section->SectionOffset ||
                packed > length)
                return STATUS_INVALID_PARAMETER;
        }
        for (ULONG i = 0; i < record->SectionCount; i++) {
            WHEA_ERROR_RECORD_SECTION_DESCRIPTOR *section = &record->SectionDescriptor[i];
            if (section->SectionOffset != at) {
                memmove((PUCHAR)record + at, (PUCHAR)record + section->SectionOffset, section->SectionLength);
                section->SectionOffset = at;
                moved = TRUE;
            }
            at += section->SectionLength;
        }
        record->Length = at;
        if (moved)
            length = at;
    }
    if (!(g_fa_mask & FA_ERROR_RECORD_PERSISTENCE))
        return STATUS_NOT_IMPLEMENTED;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    PLUGIN_CALL(status, FA_ERROR_RECORD_PERSISTENCE,
                WriteErrorRecord(g_plugin->PersistenceContext, flags, length, record));
    return status;
}

NTSTATUS NTAPI PshedClearErrorRecord(ULONG flags, ULONG64 id)
{
    if (!(g_fa_mask & FA_ERROR_RECORD_PERSISTENCE))
        return STATUS_NOT_IMPLEMENTED;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    PLUGIN_CALL(status, FA_ERROR_RECORD_PERSISTENCE, ClearErrorRecord(g_plugin->PersistenceContext, flags, id));
    return status;
}

/* the kinds of error the platform can inject: those of a plugin. the einj table of the firmware is not driven. */
NTSTATUS NTAPI PshedGetInjectionCapabilities(PULONG capabilities)
{
    *capabilities = 0;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    if (g_fa_mask & FA_ERROR_INJECTION)
        PLUGIN_CALL(status, FA_ERROR_INJECTION, GetInjectionCapabilities(g_plugin->InjectionContext, capabilities));
    return status;
}

/* one kind at a time, one the platform has, and none of the reserved ones. */
NTSTATUS NTAPI PshedInjectError(ULONG type, ULONG64 p1, ULONG64 p2, ULONG64 p3, ULONG64 p4)
{
    ULONG capabilities = 0;
    NTSTATUS status = PshedGetInjectionCapabilities(&capabilities);
    if (status != STATUS_SUCCESS)
        return status;
    status = STATUS_NOT_SUPPORTED;
    if (!(type & capabilities) || (type & 0x7FFE0000) || (type & (type - 1)))
        return status;
    if (g_fa_mask & FA_ERROR_INJECTION)
        PLUGIN_CALL(status, FA_ERROR_INJECTION, InjectError(g_plugin->InjectionContext, type, p1, p2, p3, p4));
    return status;
}

/* the hibernation file would keep the library and its sources in the boot phase. this kernel has no such file. */
void NTAPI PshedMarkHiberPhase(void)
{
}

/* the requests below go to a plugin as a control: a function number, the size of the request, then its fields. */
#pragma pack(push, 1)
typedef struct CTL_HEADER {
    ULONG Function;
    ULONG Length;
} CTL_HEADER;

typedef struct DIMM_ADDRESS {
    UCHAR Bytes[28];
} DIMM_ADDRESS;

typedef struct MEMORY_DETAILS {
    UCHAR Bytes[17];
} MEMORY_DETAILS;

typedef struct DEFECT {
    UCHAR Bytes[36];
} DEFECT;
#pragma pack(pop)

NTSTATUS NTAPI PshedTranslatePhysicalAddress(const ULONG64 *physical, DIMM_ADDRESS *dimm)
{
    struct {
        CTL_HEADER Header;
        ULONG64 Address;
        ULONG64 Reserved;
    } request = {{1, sizeof(request)}, *physical, 0};
    struct {
        UCHAR Reserved[24];
        DIMM_ADDRESS Dimm;
        ULONG Pad;
    } answer = {0};
    ULONG length = sizeof(answer);
    NTSTATUS status = PshedDoPluginCtl(sizeof(request), &request, &length, &answer);
    if (NT_SUCCESS(status))
        *dimm = answer.Dimm;
    return status;
}

NTSTATUS NTAPI PshedTranslateDimmAddress(const DIMM_ADDRESS *dimm, PULONG64 physical)
{
    struct {
        CTL_HEADER Header;
        UCHAR Reserved[24];
        DIMM_ADDRESS Dimm;
        ULONG Pad;
    } request = {{3, sizeof(request)}, {0}, *dimm, 0};
    ULONG64 answer = 0;
    ULONG length = sizeof(answer);
    NTSTATUS status = PshedDoPluginCtl(sizeof(request), &request, &length, &answer);
    if (NT_SUCCESS(status))
        *physical = answer;
    return status;
}

NTSTATUS NTAPI PshedGetMemoryDetails(MEMORY_DETAILS *details)
{
    CTL_HEADER request = {6, sizeof(request)};
    MEMORY_DETAILS answer = {0};
    ULONG length = sizeof(answer);
    NTSTATUS status = PshedDoPluginCtl(sizeof(request), &request, &length, &answer);
    if (NT_SUCCESS(status))
        *details = answer;
    return status;
}

NTSTATUS NTAPI PshedAddToDefectList(const DEFECT *defect)
{
    struct {
        CTL_HEADER Header;
        DEFECT Defect;
    } request = {{4, sizeof(request)}, *defect};
    ULONG length = 0;
    return PshedDoPluginCtl(sizeof(request), &request, &length, nullptr);
}

/*
 * the errors the firmware found before windows started, as a packet in pool the caller frees. the region is that of
 * the bert table, mapped once the platform is known to hand error handling to the system.
 */
NTSTATUS NTAPI PshedGetBootErrorPacket(PULONG length, PWHEA_ERROR_PACKET_V2 *packet)
{
    *length = 0;
    *packet = nullptr;
    const GENERIC_ERROR_STATUS *region = g_boot_error_region;
    if (!region || !(region->BlockStatus & 3))
        return STATUS_NOT_FOUND;
    ULONG data = sizeof(*region) + region->RawDataLength + region->DataLength;
    if (data > g_boot_error_region_length)
        return STATUS_NOT_FOUND;
    ULONG size = g_boot_error_region_length + sizeof(WHEA_ERROR_PACKET_V2);
    PWHEA_ERROR_PACKET_V2 made = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, PSHED_TAG);
    if (!made)
        return STATUS_INSUFFICIENT_RESOURCES;
    made->Signature = WHEA_ERROR_PACKET_SIGNATURE;
    made->Version = 3;
    made->Length = size;
    made->Flags |= PACKET_PREVIOUS_ERROR;
    made->ErrorType = 6;
    made->ErrorSeverity = 1;
    made->ErrorSourceId = g_boot_error_source_id;
    made->ErrorSourceType = WheaErrSrcTypeBOOT;
    made->NotifyType = g_boot_notify_type;
    made->DataFormat = 7;
    made->DataOffset = sizeof(*made);
    made->DataLength = data;
    memcpy(made + 1, region, data);
    *length = size;
    *packet = made;
    return STATUS_SUCCESS;
}

/* an area asked for needs all of its routines, an area not asked for none of them. */
static BOOLEAN take_area(PULONG mask, ULONG area, BOOLEAN all, BOOLEAN any)
{
    if (!(*mask & area))
        return !any;
    if (!all)
        return FALSE;
    *mask &= ~area;
    return TRUE;
}

/* PshedpPublishPluginPresence of PSHED: the areas of the plugin, for tools, in a volatile key. */
static void publish_plugin(void)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\WHEA");
    UNICODE_STRING information = RTL_CONSTANT_STRING(L"Information");
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"PshedPluginFAMask");
    OBJECT_ATTRIBUTES attributes;
    HANDLE whea = nullptr, key = nullptr;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_OPENIF | OBJ_KERNEL_HANDLE, nullptr,
                               nullptr);
    if (!NT_SUCCESS(ZwCreateKey(&whea, KEY_WRITE_, &attributes, 0, nullptr, 0, nullptr)))
        return;
    InitializeObjectAttributes(&attributes, &information, OBJ_CASE_INSENSITIVE | OBJ_OPENIF | OBJ_KERNEL_HANDLE, whea,
                               nullptr);
    if (NT_SUCCESS(ZwCreateKey(&key, KEY_WRITE_, &attributes, 0, nullptr, REG_OPTION_VOLATILE_, nullptr))) {
        ZwSetValueKey(key, &value, 0, REG_DWORD_, &g_fa_mask, sizeof(g_fa_mask));
        ZwClose(key);
    }
    ZwClose(whea);
}

/*
 * PshedRegisterPlugin of PSHED. one plugin at a time. discovery is open to packets of the first version only,
 * the last three areas to the packet windows' own plugins use. a packet from version 2 on gets a handle back.
 */
NTSTATUS NTAPI PshedRegisterPlugin(PWHEA_PSHED_PLUGIN_REGISTRATION_PACKET packet)
{
    if (!packet || packet->Length < 0x90 || (packet->Version == PLUGIN_VERSION_2 && packet->Length < 0x98) ||
        (packet->Version == PLUGIN_VERSION_INTERNAL && packet->Length < sizeof(*packet)) ||
        !packet->FunctionalAreaMask)
        return STATUS_INVALID_PARAMETER;
    BOOLEAN internal = packet->Version == PLUGIN_VERSION_INTERNAL;
    if (packet->Version >= PLUGIN_VERSION_2)
        packet->PluginHandle = ++g_plugin_handles;
    PLUGIN *plugin = PshedAllocateMemory(sizeof(*plugin));
    if (!plugin)
        return STATUS_NO_MEMORY;
    memset(plugin, 0, sizeof(*plugin));
    const WHEA_PSHED_PLUGIN_CALLBACKS *c = &packet->Callbacks;
    PI_INIT_GLOBAL init_global = internal ? packet->InitGlobal : nullptr;
    PI_INIT_PROC init_proc = internal ? packet->InitProc : nullptr;
    PI_ATTEMPT_ERROR_RECOVERY pfa = internal ? packet->DoPfa : nullptr;
    PI_PLUGIN_CTL ctl = internal ? packet->PluginCtl : nullptr;
    ULONG mask = packet->FunctionalAreaMask;
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&g_plugin_lock, 0);
    if (g_plugin_handle) {
        status = STATUS_UNSUCCESSFUL;
    } else if (take_area(&mask, FA_DISCOVERY,
                         packet->Version < PLUGIN_VERSION_2 && c->GetAllErrorSources && c->GetErrorSourceInfo,
                         c->GetAllErrorSources || c->GetErrorSourceInfo) &&
               take_area(&mask, FA_ERROR_SOURCE_CONTROL,
                         c->SetErrorSourceInfo && c->EnableErrorSource && c->DisableErrorSource,
                         c->SetErrorSourceInfo || c->EnableErrorSource || c->DisableErrorSource) &&
               take_area(&mask, FA_ERROR_RECORD_PERSISTENCE,
                         c->WriteErrorRecord && c->ReadErrorRecord && c->ClearErrorRecord,
                         c->WriteErrorRecord || c->ReadErrorRecord || c->ClearErrorRecord) &&
               take_area(&mask, FA_ERROR_INFO_RETRIEVAL,
                         c->RetrieveErrorInfo && c->FinalizeErrorRecord && c->ClearErrorStatus,
                         c->RetrieveErrorInfo || c->FinalizeErrorRecord || c->ClearErrorStatus) &&
               take_area(&mask, FA_ERROR_RECOVERY, c->AttemptRecovery != nullptr, c->AttemptRecovery != nullptr) &&
               take_area(&mask, FA_ERROR_INJECTION, c->GetInjectionCapabilities && c->InjectError,
                         c->GetInjectionCapabilities || c->InjectError) &&
               take_area(&mask, FA_INIT, init_global && init_proc, init_global || init_proc) &&
               take_area(&mask, FA_PFA, pfa != nullptr, pfa != nullptr) &&
               take_area(&mask, FA_PLUGIN_CTL, ctl != nullptr, ctl != nullptr) && !mask) {
        ULONG taken = packet->FunctionalAreaMask;
        if (taken & FA_DISCOVERY) {
            plugin->DiscoveryContext = packet->Context;
            plugin->GetAllErrorSources = c->GetAllErrorSources;
            plugin->GetErrorSourceInfo = c->GetErrorSourceInfo;
        }
        if (taken & FA_ERROR_SOURCE_CONTROL) {
            plugin->ControlContext = packet->Context;
            plugin->SetErrorSourceInfo = c->SetErrorSourceInfo;
            plugin->EnableErrorSource = c->EnableErrorSource;
            plugin->DisableErrorSource = c->DisableErrorSource;
        }
        if (taken & FA_ERROR_RECORD_PERSISTENCE) {
            plugin->PersistenceContext = packet->Context;
            plugin->WriteErrorRecord = c->WriteErrorRecord;
            plugin->ReadErrorRecord = c->ReadErrorRecord;
            plugin->ClearErrorRecord = c->ClearErrorRecord;
        }
        if (taken & FA_ERROR_INFO_RETRIEVAL) {
            plugin->RetrievalContext = packet->Context;
            plugin->RetrieveErrorInfo = c->RetrieveErrorInfo;
            plugin->FinalizeErrorRecord = c->FinalizeErrorRecord;
            plugin->ClearErrorStatus = c->ClearErrorStatus;
        }
        if (taken & FA_ERROR_RECOVERY) {
            plugin->RecoveryContext = packet->Context;
            plugin->AttemptRecovery = c->AttemptRecovery;
        }
        if (taken & FA_ERROR_INJECTION) {
            plugin->InjectionContext = packet->Context;
            plugin->GetInjectionCapabilities = c->GetInjectionCapabilities;
            plugin->InjectError = c->InjectError;
        }
        plugin->InitGlobal = init_global;
        plugin->InitProc = init_proc;
        plugin->DoPfa = pfa;
        plugin->PluginCtl = ctl;
        g_plugin_handle = packet->Version < PLUGIN_VERSION_2 ? ~0ull : packet->PluginHandle;
        if (!g_ctl_ready) {
            KeInitializeEvent(&g_ctl_idle, SynchronizationEvent, FALSE);
            g_ctl_ready = TRUE;
        }
        g_plugin = plugin;
        g_ctl_closed = FALSE;
        __sync_add_and_fetch(&g_ctl_calls, 1);
        g_fa_mask = taken;
        publish_plugin();
        status = STATUS_SUCCESS;
    }
    ExReleasePushLockExclusiveEx(&g_plugin_lock, 0);
    KeLeaveCriticalRegion();
    if (!NT_SUCCESS(status))
        ExFreePoolWithTag(plugin, PSHED_PLUGIN_TAG);
    return status;
}

/*
 * PshedpSetAllProcessorAffinity of PSHED: the thread runs on each processor in turn. a plugin routine runs at
 * dispatch level or above, so once the thread has run on a processor, no call that began there is still inside.
 */
static void visit_processors(void)
{
    GROUP_AFFINITY_ affinity = {0}, previous = {0};
    ULONG count = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS_);
    for (ULONG i = 0; i < count; i++) {
        PROCESSOR_NUMBER_ number = {0};
        if (!NT_SUCCESS(KeGetProcessorNumberFromIndex(i, &number)))
            continue;
        affinity.Mask = (ULONG_PTR)1 << number.Number;
        affinity.Group = number.Group;
        KeSetSystemGroupAffinityThread(&affinity, i ? nullptr : &previous);
    }
    KeRevertToUserGroupAffinityThread(&previous);
}

/*
 * PshedUnregisterPlugin of PSHED, for the plugin whose handle the registration gave. the areas go first, then
 * every processor is visited so the calls already inside have left, then the control routine is waited out. windows
 * checks the handle before it takes the lock. here the check is under the lock, so two calls cannot both free.
 */
void NTAPI PshedUnregisterPlugin(ULONG64 handle)
{
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&g_plugin_lock, 0);
    PLUGIN *plugin = g_plugin_handle == handle ? g_plugin : nullptr;
    if (plugin) {
        g_fa_mask = 0;
        g_plugin_handle = 0;
        visit_processors();
        g_ctl_closed = TRUE;
        if (__sync_sub_and_fetch(&g_ctl_calls, 1)) {
            do
                KeWaitForSingleObject(&g_ctl_idle, Executive, KernelMode, FALSE, nullptr);
            while (g_ctl_calls);
        }
        g_plugin = nullptr;
    }
    ExReleasePushLockExclusiveEx(&g_plugin_lock, 0);
    KeLeaveCriticalRegion();
    if (plugin)
        ExFreePoolWithTag(plugin, PSHED_PLUGIN_TAG);
}

static NTSTATUS query_dword(HANDLE key, PCWSTR name, PULONG value)
{
    struct {
        ULONG TitleIndex, Type, DataLength, Data;
        UCHAR Rest[3];
    } info;
    UNICODE_STRING string;
    ULONG returned = 0;
    RtlInitUnicodeString(&string, name);
    NTSTATUS status = ZwQueryValueKey(key, &string, KEY_VALUE_PARTIAL, &info, 19, &returned);
    if (NT_SUCCESS(status))
        *value = info.Data;
    return status;
}

/*
 * PshedpIsWheaOscImplemented of PSHED: whether the firmware handed error handling to the system, which the
 * acpi driver writes down once it has run the _OSC method. a test value stands in when that one is absent or zero.
 */
static ULONG osc_implemented(void)
{
    UNICODE_STRING path =
        RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\ACPI\\Parameters");
    OBJECT_ATTRIBUTES attributes;
    HANDLE key = nullptr;
    ULONG value = 0;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ_, &attributes)))
        return 0;
    if (!NT_SUCCESS(query_dword(key, L"WHEAOSCImplemented", &value)) || !value) {
        if (!NT_SUCCESS(query_dword(key, L"WHEAOSCTestOverride", &value)))
            value = 0;
    }
    ZwClose(key);
    return value;
}

static BOOLEAN cpu_is_amd(void)
{
    ULONG a = 0, b = 0, c = 0, d = 0;
    char vendor[12];
    __asm__("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    memcpy(vendor, &b, 4);
    memcpy(vendor + 4, &d, 4);
    memcpy(vendor + 8, &c, 4);
    return !memcmp(vendor, "AuthenticAMD", 12) || !memcmp(vendor, "HygonGenuine", 12);
}

/* the region the bert table names, where the firmware left what went wrong before this boot. */
static void map_boot_error_region(void)
{
    const BERT_TABLE *table = acpi_table(ACPI_BERT);
    if (!table || !table->BootErrorRegionLength)
        return;
    PHYSICAL_ADDRESS address = {.QuadPart = (LONGLONG)table->BootErrorRegion};
    g_boot_error_region_length = table->BootErrorRegionLength;
    g_boot_error_region = MmMapIoSpaceEx(address, table->BootErrorRegionLength, PAGE_READWRITE | PAGE_NOCACHE);
}

/*
 * PshedInitialize of PSHED. the kernel calls it in both phases of its start. the first sets the default sources
 * up. the second, when the firmware handed error handling over, reads the tables of the firmware. windows also takes
 * the firmware type and the error log range from the loader block, for the two record stores this library lacks.
 */
NTSTATUS NTAPI PshedInitialize(PVOID loader_block)
{
    if (__sync_val_compare_and_swap(&g_initialized, 0, 1) == 0) {
        KeInitializeEvent(&g_source_lock, SynchronizationEvent, TRUE);
        g_amd = cpu_is_amd();
        initialize_error_sources();
        return STATUS_SUCCESS;
    }
    if (__sync_val_compare_and_swap(&g_initialized, 1, 2) != 1 || osc_implemented() != 1)
        return STATUS_SUCCESS;
    g_osc_implemented = TRUE;
    process_error_sources();
    map_boot_error_region();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_SUCCESS;
}
