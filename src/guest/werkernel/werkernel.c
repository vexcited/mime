#include <mime/ddk.h>
#include "rtl.h"

#define STATUS_TIMEOUT_ ((NTSTATUS)0x00000102L)
#define STATUS_NOT_IMPLEMENTED_ ((NTSTATUS)0xC0000002L)
#define STATUS_OBJECT_NAME_COLLISION_ ((NTSTATUS)0xC0000035L)
#define STATUS_SERVER_DISABLED_ ((NTSTATUS)0xC0000080L)
#define STATUS_ALLOTTED_SPACE_EXCEEDED_ ((NTSTATUS)0xC0000099L)
#define STATUS_FILES_OPEN_ ((NTSTATUS)0xC0000107L)
#define STATUS_NO_SUCH_FILE_ ((NTSTATUS)0xC000000FL)
#define STATUS_NO_MORE_FILES_ ((NTSTATUS)0x80000006L)

#define WER_TAG 0x7765726B /* "krew" */
#define WER_SIGNATURE 0x636B6557
#define WER_POLICY_MINI 1
#define WER_POLICY_FULL 2
#define COMPONENT_CHARS 16
#define REPORT_ID_CHARS 40
#define DUMP_PATH_CHARS 260
#define WERSVC_MESSAGE_SIZE 1400
#define HOUR_TICKS 36000000000ll

#define KEY_VALUE_PARTIAL 2
#define KEY_BASIC 0
#define KEY_FULL 2
#define REG_SZ_ 1
#define REG_DWORD_ 4
#define REG_QWORD_ 11
#define REG_OPTION_VOLATILE_ 1
#define REG_CREATED_NEW_KEY_ 1
#define FILE_NAMES_INFORMATION_CLASS 12
#define FILE_FS_SIZE_INFORMATION_CLASS 3
#define SYSTEM_ERROR_PORT_TIMEOUTS 115
#define FILE_EXISTS_ 4

#define CRASH_CONTROL L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\CrashControl\\"
#define DEFAULT_ROOT_PATH L"\\SystemRoot\\LiveKernelReports"

typedef struct WNF_NAME {
    ULONG Data[2];
} WNF_NAME;

typedef struct TIME_PARTS {
    SHORT Year, Month, Day, Hour, Minute, Second, Milliseconds, Weekday;
} TIME_PARTS;

typedef struct MEMORY_RANGE {
    LARGE_INTEGER BaseAddress;
    LARGE_INTEGER NumberOfBytes;
} MEMORY_RANGE;

typedef struct VALUE_INFO {
    ULONG TitleIndex, Type, DataLength;
    UCHAR Data[0x206 - 12];
} VALUE_INFO;

typedef struct KEY_FULL_INFO {
    LARGE_INTEGER LastWriteTime;
    ULONG TitleIndex, ClassOffset, ClassLength, SubKeys, MaxNameLen, MaxClassLen, Values, MaxValueNameLen,
        MaxValueDataLen;
    WCHAR Class[1];
} KEY_FULL_INFO;

typedef struct KEY_BASIC_INFO {
    LARGE_INTEGER LastWriteTime;
    ULONG TitleIndex, NameLength;
    WCHAR Name[COMPONENT_CHARS + 4];
} KEY_BASIC_INFO;

/* the handle the kernel holds on a report. the dump path is empty until the dump file is made. */
typedef struct WER_CONTEXT {
    ULONG Signature;
    ULONG Policy;
    ULONG64 Reserved;
    HANDLE ReportKey;
    WCHAR Component[COMPONENT_CHARS];
    WCHAR ReportId[REPORT_ID_CHARS];
    WCHAR DumpPath[DUMP_PATH_CHARS];
} WER_CONTEXT;

/* the last full report of a component. */
typedef struct COMPONENT_TIME {
    WCHAR Name[COMPONENT_CHARS];
    LONG64 LastReport;
    struct COMPONENT_TIME *Next;
} COMPONENT_TIME;

/* the message WerSvc takes for a live kernel report, 1400 bytes behind a port message header of 40. */
typedef struct WERSVC_MESSAGE {
    USHORT DataLength, TotalLength;
    UCHAR Header[36];
    ULONG Type;
    NTSTATUS Status;
    ULONG FullReport;
    ULONG Spare;
    WCHAR Component[COMPONENT_CHARS];
    WCHAR ReportId[REPORT_ID_CHARS];
    UCHAR Rest[WERSVC_MESSAGE_SIZE - 0x58 - REPORT_ID_CHARS * sizeof(WCHAR)];
} WERSVC_MESSAGE;

NTKERNELAPI NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTKERNELAPI NTSTATUS NTAPI ZwCreateKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, ULONG index,
                                       PUNICODE_STRING klass, ULONG options, PULONG disposition);
NTKERNELAPI NTSTATUS NTAPI ZwDeleteKey(HANDLE key);
NTKERNELAPI NTSTATUS NTAPI ZwFlushKey(HANDLE key);
NTKERNELAPI NTSTATUS NTAPI ZwQueryKey(HANDLE key, ULONG klass, PVOID info, ULONG length, PULONG returned);
NTKERNELAPI NTSTATUS NTAPI ZwEnumerateKey(HANDLE key, ULONG index, ULONG klass, PVOID info, ULONG length,
                                          PULONG returned);
NTKERNELAPI NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                                           PULONG returned);
NTKERNELAPI NTSTATUS NTAPI ZwSetValueKey(HANDLE key, PUNICODE_STRING name, ULONG index, ULONG type, PVOID data,
                                         ULONG size);
NTKERNELAPI NTSTATUS NTAPI ZwQueryVolumeInformationFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID info,
                                                        ULONG length, ULONG klass);
NTKERNELAPI NTSTATUS NTAPI ZwOpenEvent(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTKERNELAPI NTSTATUS NTAPI ZwQueryWnfStateNameInformation(const WNF_NAME *name, ULONG klass, const void *scope,
                                                          PVOID info, ULONG size);
NTKERNELAPI NTSTATUS NTAPI ZwUpdateWnfStateData(const WNF_NAME *name, const void *buffer, ULONG length,
                                                const GUID *type, const void *scope, ULONG stamp, ULONG check);
NTKERNELAPI NTSTATUS NTAPI ZwAlpcConnectPort(PHANDLE handle, PUNICODE_STRING port_name,
                                             POBJECT_ATTRIBUTES attributes, PVOID port_attributes, ULONG flags,
                                             PVOID required_sid, PVOID message, PSIZE_T length, PVOID out_attributes,
                                             PVOID in_attributes, PLARGE_INTEGER timeout);
NTKERNELAPI NTSTATUS NTAPI ZwAlpcSendWaitReceivePort(HANDLE handle, ULONG flags, PVOID send, PVOID send_attributes,
                                                     PVOID receive, PSIZE_T length, PVOID receive_attributes,
                                                     PLARGE_INTEGER timeout);
NTKERNELAPI void NTAPI ExSystemTimeToLocalTime(PLARGE_INTEGER system, PLARGE_INTEGER local);
NTKERNELAPI MEMORY_RANGE *NTAPI MmGetPhysicalMemoryRanges(void);
NTKERNELAPI NTSTATUS NTAPI RtlCreateSecurityDescriptor(PVOID descriptor, ULONG revision);
NTKERNELAPI NTSTATUS NTAPI RtlSetOwnerSecurityDescriptor(PVOID descriptor, PVOID owner, BOOLEAN defaulted);
NTKERNELAPI NTSTATUS NTAPI RtlSetDaclSecurityDescriptor(PVOID descriptor, BOOLEAN present, PVOID dacl,
                                                        BOOLEAN defaulted);
NTKERNELAPI NTSTATUS NTAPI RtlCreateAcl(PVOID acl, ULONG length, ULONG revision);
NTKERNELAPI NTSTATUS NTAPI RtlAddAccessAllowedAceEx(PVOID acl, ULONG revision, ULONG flags, ACCESS_MASK mask,
                                                    PVOID sid);

static const UCHAR g_system_sid[] = {1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0};
static const UCHAR g_admins_sid[] = {1, 2, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0, 32, 2, 0, 0};

static BOOLEAN g_initialized;
static LONG g_highest_policy;
static WCHAR g_default_root[] = DEFAULT_ROOT_PATH;
static UNICODE_STRING g_root_path;
static WCHAR g_queue_root[260];

/* the throttle policy: times in 100 ns, the thresholds read in hours. */
static LONG64 g_last_full_report;
static COMPONENT_TIME *g_components;
static LONG64 g_system_threshold, g_component_threshold;
static LONG64 g_verifier_system_threshold, g_verifier_component_threshold;
static ULONG g_full_reports_max;
static ULONG64 g_memory_threshold;

/* paged and zeroed, as WerpAllocateMem asks of the pool. */
static PVOID wer_alloc(SIZE_T size)
{
    return ExAllocatePool2(POOL_FLAG_PAGED, size, WER_TAG);
}

static void wer_free(PVOID p)
{
    if (p)
        ExFreePoolWithTag(p, 0);
}

static PVOID system_routine(PCWSTR name)
{
    UNICODE_STRING string;
    RtlInitUnicodeString(&string, name);
    return MmGetSystemRoutineAddress(&string);
}

static SIZE_T wide_length(PCWSTR text, SIZE_T limit)
{
    SIZE_T n = 0;
    while (n < limit && text[n])
        n++;
    return n;
}

/* appends to a terminated string of a fixed capacity in characters, the terminator kept. */
static NTSTATUS wide_append(PWSTR to, SIZE_T capacity, PCWSTR from, SIZE_T length)
{
    SIZE_T at = wide_length(to, capacity);
    if (at + length >= capacity)
        return STATUS_BUFFER_OVERFLOW;
    memcpy(to + at, from, length * sizeof(WCHAR));
    to[at + length] = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS wide_append_z(PWSTR to, SIZE_T capacity, PCWSTR from)
{
    return wide_append(to, capacity, from, wcslen(from));
}

static NTSTATUS wide_append_number(PWSTR to, SIZE_T capacity, ULONG value, ULONG digits)
{
    WCHAR text[12];
    ULONG n = 0;
    do {
        text[n++] = (WCHAR)(L'0' + value % 10);
        value /= 10;
    } while (value && n < RTL_NUMBER_OF(text));
    while (n < digits)
        text[n++] = L'0';
    for (ULONG i = 0; i < n / 2; i++) {
        WCHAR c = text[i];
        text[i] = text[n - 1 - i];
        text[n - 1 - i] = c;
    }
    return wide_append(to, capacity, text, n);
}

static BOOLEAN valid_context(const WER_CONTEXT *context)
{
    return context && context->Signature == WER_SIGNATURE;
}

static LONG64 system_time(void)
{
    LARGE_INTEGER now;
    KeQuerySystemTime(&now);
    return now.QuadPart;
}

/* ------------------------------------------------------------------ registry */

static NTSTATUS open_key(HANDLE root, PCWSTR name, ACCESS_MASK access, PHANDLE key)
{
    if (!name || !key)
        return STATUS_INVALID_PARAMETER;
    UNICODE_STRING string;
    OBJECT_ATTRIBUTES attributes;
    RtlInitUnicodeString(&string, name);
    InitializeObjectAttributes(&attributes, &string, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, root, nullptr);
    NTSTATUS status = ZwOpenKey(key, access, &attributes);
    return NT_SUCCESS(status) ? STATUS_SUCCESS : status;
}

/* the keys and files of reports are owned by the system account. */
static NTSTATUS create_key(HANDLE root, PCWSTR name, ACCESS_MASK access, BOOLEAN is_volatile, PHANDLE key,
                           BOOLEAN *created)
{
    if (!name || !key)
        return STATUS_INVALID_PARAMETER;
    UCHAR descriptor[40] = {0};
    NTSTATUS status = RtlCreateSecurityDescriptor(descriptor, 1);
    if (NT_SUCCESS(status))
        status = RtlSetOwnerSecurityDescriptor(descriptor, (PVOID)g_system_sid, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    UNICODE_STRING string;
    OBJECT_ATTRIBUTES attributes;
    ULONG disposition = 0;
    RtlInitUnicodeString(&string, name);
    InitializeObjectAttributes(&attributes, &string, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, root, descriptor);
    status = ZwCreateKey(key, access, &attributes, 0, nullptr, is_volatile ? REG_OPTION_VOLATILE_ : 0, &disposition);
    if (!NT_SUCCESS(status))
        return status;
    if (created)
        *created = disposition == REG_CREATED_NEW_KEY_;
    return STATUS_SUCCESS;
}

static NTSTATUS query_value(HANDLE key, PCWSTR name, VALUE_INFO **info)
{
    *info = nullptr;
    VALUE_INFO *buffer = wer_alloc(sizeof(VALUE_INFO));
    if (!buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    UNICODE_STRING string;
    ULONG length = 0;
    RtlInitUnicodeString(&string, name);
    NTSTATUS status = ZwQueryValueKey(key, &string, KEY_VALUE_PARTIAL, buffer, 0x206, &length);
    if (!NT_SUCCESS(status)) {
        wer_free(buffer);
        return status;
    }
    *info = buffer;
    return status;
}

static NTSTATUS query_ulong(HANDLE key, PCWSTR name, ULONG fallback, ULONG *value)
{
    VALUE_INFO *info;
    NTSTATUS status = query_value(key, name, &info);
    if (info && info->Type == REG_DWORD_ && info->DataLength == sizeof(ULONG))
        memcpy(value, info->Data, sizeof(ULONG));
    else
        *value = fallback;
    wer_free(info);
    return status;
}

static NTSTATUS query_long64(HANDLE key, PCWSTR name, LONG64 *value)
{
    VALUE_INFO *info;
    NTSTATUS status = query_value(key, name, &info);
    if (info && info->Type == REG_QWORD_ && info->DataLength == sizeof(LONG64))
        memcpy(value, info->Data, sizeof(LONG64));
    else
        *value = 0;
    wer_free(info);
    return status;
}

/* a count of hours in the registry as a time, the default when it is missing or does not fit. */
static NTSTATUS query_hours(HANDLE key, PCWSTR name, ULONG fallback, LONG64 *value)
{
    ULONG hours = 0;
    NTSTATUS status = query_ulong(key, name, fallback, &hours);
    LONG64 time = HOUR_TICKS * hours;
    if (!NT_SUCCESS(status) || time < 0)
        time = HOUR_TICKS * fallback;
    *value = time;
    return status;
}

/* ------------------------------------------------------------------ the store on disk */

/* the directory of the reports, made for the system account and the administrators when it is not there. */
static NTSTATUS create_store_directory(void)
{
    UCHAR descriptor[40];
    UCHAR acl[sizeof(g_system_sid) + sizeof(g_admins_sid) + 32];
    NTSTATUS status = RtlCreateSecurityDescriptor(descriptor, 1);
    if (NT_SUCCESS(status))
        status = RtlCreateAcl(acl, sizeof(acl), 2);
    /* generic all, inherited by the files and the directories below. */
    if (NT_SUCCESS(status))
        status = RtlAddAccessAllowedAceEx(acl, 2, 3, 0x10000000, (PVOID)g_system_sid);
    if (NT_SUCCESS(status))
        status = RtlAddAccessAllowedAceEx(acl, 2, 3, 0x10000000, (PVOID)g_admins_sid);
    if (NT_SUCCESS(status))
        status = RtlSetDaclSecurityDescriptor(descriptor, TRUE, acl, FALSE);
    if (NT_SUCCESS(status))
        status = RtlSetOwnerSecurityDescriptor(descriptor, (PVOID)g_system_sid, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb = {0};
    HANDLE handle = nullptr;
    InitializeObjectAttributes(&attributes, &g_root_path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                               descriptor);
    status = IoCreateFile(&handle, 0x10000000, &attributes, &iosb, nullptr, 0x80, 3, 2 /* FILE_CREATE */,
                          1 /* FILE_DIRECTORY_FILE */, nullptr, 0, 0, nullptr, 0x100);
    if (NT_SUCCESS(status)) {
        ZwClose(handle);
        return status;
    }
    return status == STATUS_OBJECT_NAME_COLLISION_ || iosb.Information == FILE_EXISTS_ ? STATUS_SUCCESS : status;
}

static void set_default_root(void)
{
    g_root_path.Buffer = g_default_root;
    g_root_path.Length = sizeof(g_default_root) - sizeof(WCHAR);
    g_root_path.MaximumLength = sizeof(g_default_root);
}

/* a string value of the registry that fits the buffer it was read into. */
static BOOLEAN is_path_value(const VALUE_INFO *info)
{
    return info && info->Type == REG_SZ_ && info->DataLength <= 0x206;
}

/*
 * WerpInitRootPath of werkernel. LiveKernelReportsQueueRoot names the registry key the reports are queued
 * under, LiveKernelReportsPath the directory they are written to. \SystemRoot\LiveKernelReports stands for a path
 * that is not set.
 */
static NTSTATUS init_root_path(void)
{
    if (g_initialized)
        return STATUS_SUCCESS;
    memset(&g_root_path, 0, sizeof(g_root_path));
    HANDLE control = nullptr, queue = nullptr, mini = nullptr, full = nullptr;
    VALUE_INFO *path = nullptr, *root = nullptr;
    NTSTATUS status = STATUS_SUCCESS;
    BOOLEAN use_path = FALSE;
    if (NT_SUCCESS(open_key(nullptr, CRASH_CONTROL L"LiveKernelReports", 0x20000, &control))) {
        NTSTATUS path_status = query_value(control, L"LiveKernelReportsPath", &path);
        NTSTATUS root_status = query_value(control, L"LiveKernelReportsQueueRoot", &root);
        if (!NT_SUCCESS(root_status) || !is_path_value(root)) {
            use_path = NT_SUCCESS(path_status);
        } else {
            memset(g_queue_root, 0, sizeof(g_queue_root));
            memcpy(g_queue_root, root->Data, root->DataLength);
            status = create_key(nullptr, g_queue_root, 0x20004, FALSE, &queue, nullptr);
            if (NT_SUCCESS(status))
                status = create_key(queue, L"LiveKernelReports", 0x20004, FALSE, &mini, nullptr);
            if (NT_SUCCESS(status))
                status = create_key(queue, L"FullLiveKernelReports", 0x20004, FALSE, &full, nullptr);
            use_path = NT_SUCCESS(status);
        }
    }
    if (NT_SUCCESS(status)) {
        /* windows takes an empty value too and copies past it. here it stands for a path that is not set. */
        PWSTR buffer = use_path && is_path_value(path) && path->DataLength >= sizeof(WCHAR)
                           ? wer_alloc(path->DataLength)
                           : nullptr;
        if (buffer) {
            g_root_path.Buffer = buffer;
            g_root_path.Length = (USHORT)(path->DataLength - sizeof(WCHAR));
            g_root_path.MaximumLength = (USHORT)path->DataLength;
            memcpy(buffer, path->Data, g_root_path.Length);
            status = create_store_directory();
        } else {
            set_default_root();
        }
    }
    wer_free(path);
    wer_free(root);
    if (control)
        ZwClose(control);
    if (queue)
        ZwClose(queue);
    if (mini)
        ZwClose(mini);
    if (full)
        ZwClose(full);
    return status;
}

/* the path is read again before each report, a change of the value moves the store. */
static NTSTATUS refresh_root_path(void)
{
    if (!g_initialized)
        return STATUS_UNSUCCESSFUL;
    HANDLE control = nullptr;
    NTSTATUS status = open_key(nullptr, CRASH_CONTROL L"LiveKernelReports", 0x20000, &control);
    if (!NT_SUCCESS(status))
        return status;
    BOOLEAN was_default = g_root_path.Buffer == g_default_root;
    VALUE_INFO *path = nullptr;
    status = query_value(control, L"LiveKernelReportsPath", &path);
    BOOLEAN have_value = FALSE, change = FALSE;
    if (!NT_SUCCESS(status)) {
        change = !was_default;
    } else if (path->Type == REG_SZ_ && !(path->DataLength & 1) && path->DataLength - 1 <= 0x205 &&
               !*(WCHAR *)(path->Data + path->DataLength - sizeof(WCHAR))) {
        have_value = TRUE;
        change = !g_root_path.Buffer || g_root_path.Length + sizeof(WCHAR) != path->DataLength ||
                 memcmp(g_root_path.Buffer, path->Data, g_root_path.Length);
    }
    if (change) {
        UNICODE_STRING old = g_root_path;
        NTSTATUS made = STATUS_SUCCESS;
        if (have_value) {
            PWSTR buffer = wer_alloc(path->DataLength);
            if (!buffer) {
                made = STATUS_NO_MEMORY;
            } else {
                g_root_path.Buffer = buffer;
                g_root_path.MaximumLength = (USHORT)path->DataLength;
                g_root_path.Length = (USHORT)(path->DataLength - sizeof(WCHAR));
                memcpy(buffer, path->Data, g_root_path.Length);
            }
        } else {
            set_default_root();
        }
        if (NT_SUCCESS(made))
            made = create_store_directory();
        if (NT_SUCCESS(made)) {
            if (!was_default)
                wer_free(old.Buffer);
        } else {
            if (g_root_path.Buffer != old.Buffer && g_root_path.Buffer != g_default_root)
                wer_free(g_root_path.Buffer);
            g_root_path = old;
        }
        status = made;
    }
    wer_free(path);
    ZwClose(control);
    return status;
}

/* ------------------------------------------------------------------ throttling */

static void read_thresholds(HANDLE key)
{
    query_ulong(key, L"FullLiveReportsMax", 1, &g_full_reports_max);
    ULONG gigabytes = 256;
    query_ulong(key, L"SystemMemoryThrottleThresholdInGB", 256, &gigabytes);
    g_memory_threshold = gigabytes == 0xFFFFFFFF ? ~0ull : (ULONG64)gigabytes << 30;
    query_hours(key, L"SystemThrottleThreshold", 48, &g_system_threshold);
    query_hours(key, L"ComponentThrottleThreshold", 168, &g_component_threshold);
    if (g_component_threshold < g_system_threshold)
        g_component_threshold = g_system_threshold;
    query_hours(key, L"VrfSystemThrottleThreshold", 1, &g_verifier_system_threshold);
    query_hours(key, L"VrfComponentThrottleThreshold", 24, &g_verifier_component_threshold);
    if (g_verifier_component_threshold < g_verifier_system_threshold)
        g_verifier_component_threshold = g_verifier_system_threshold;
}

static COMPONENT_TIME *find_component(PCWSTR name)
{
    for (COMPONENT_TIME *c = g_components; c; c = c->Next)
        if (!wcscmp(c->Name, name))
            return c;
    return nullptr;
}

/* a name read back from the registry may be longer than a component name: it is cut, as windows cuts it. */
static COMPONENT_TIME *add_component(PCWSTR name, LONG64 time)
{
    COMPONENT_TIME *c = wer_alloc(sizeof(*c));
    if (!c)
        return nullptr;
    memcpy(c->Name, name, wide_length(name, COMPONENT_CHARS - 1) * sizeof(WCHAR));
    c->LastReport = time;
    COMPONENT_TIME **link = &g_components;
    while (*link)
        link = &(*link)->Next;
    *link = c;
    return c;
}

/*
 * WerpInitThrottlePolicy: the thresholds of the policy key, then the time of the last full report of the system
 * and of each component, kept under the queue root. without the policy key the defaults stand: 256 GB of memory,
 * two days for the system and seven for a component, an hour and a day under the verifier.
 */
static NTSTATUS init_throttle_policy(void)
{
    g_last_full_report = 0;
    g_components = nullptr;
    g_full_reports_max = 1;
    HANDLE policy = nullptr;
    if (!NT_SUCCESS(open_key(nullptr, CRASH_CONTROL L"FullLiveKernelReports", 0x20019, &policy))) {
        g_memory_threshold = 0x4000000000ull;
        g_system_threshold = 48 * HOUR_TICKS;
        g_component_threshold = 168 * HOUR_TICKS;
        g_verifier_system_threshold = HOUR_TICKS;
        g_verifier_component_threshold = 24 * HOUR_TICKS;
        return STATUS_SUCCESS;
    }
    read_thresholds(policy);
    ZwClose(policy);
    HANDLE queue = nullptr, full = nullptr;
    KEY_BASIC_INFO *info = nullptr;
    NTSTATUS status = open_key(nullptr, g_queue_root, 0x20019, &queue);
    if (NT_SUCCESS(status))
        status = open_key(queue, L"FullLiveKernelReports", 0x20019, &full);
    if (NT_SUCCESS(status)) {
        query_long64(full, L"LastFullLiveReport", &g_last_full_report);
        info = wer_alloc(sizeof(*info));
        if (!info)
            status = STATUS_INSUFFICIENT_RESOURCES;
    }
    for (ULONG index = 0; NT_SUCCESS(status); index++) {
        ULONG length = 0;
        status = ZwEnumerateKey(full, index, KEY_BASIC, info, 0x36, &length);
        if (status == STATUS_NO_MORE_ENTRIES) {
            status = STATUS_SUCCESS;
            break;
        }
        if (!NT_SUCCESS(status))
            break;
        info->Name[info->NameLength / sizeof(WCHAR)] = 0;
        HANDLE component = nullptr;
        if (!NT_SUCCESS(open_key(full, info->Name, 0x20019, &component)))
            continue;
        LONG64 last = 0;
        query_long64(component, L"LastFullLiveReport", &last);
        ZwClose(component);
        if (last && !add_component(info->Name, last))
            status = STATUS_NO_MEMORY;
    }
    if (full)
        ZwClose(full);
    if (queue)
        ZwClose(queue);
    wer_free(info);
    return status;
}

static void refresh_throttle_policy(void)
{
    HANDLE policy = nullptr;
    if (NT_SUCCESS(open_key(nullptr, CRASH_CONTROL L"FullLiveKernelReports", 0x20019, &policy))) {
        read_thresholds(policy);
        ZwClose(policy);
    }
}

/* OverrideThrottleThreshold under the policy key of one component replaces its threshold and the system one. */
static NTSTATUS query_component_override(PCWSTR component, BOOLEAN *present, LONG64 *threshold)
{
    *present = FALSE;
    *threshold = 0;
    PWSTR path = wer_alloc(104 * sizeof(WCHAR));
    if (!path)
        return STATUS_NO_MEMORY;
    path[0] = 0;
    NTSTATUS status = wide_append_z(path, 104, CRASH_CONTROL L"FullLiveKernelReports\\");
    if (NT_SUCCESS(status))
        status = wide_append_z(path, 104, component);
    HANDLE key = nullptr;
    if (NT_SUCCESS(status))
        status = open_key(nullptr, path, 0x20019, &key);
    if (NT_SUCCESS(status)) {
        status = query_hours(key, L"OverrideThrottleThreshold", 168, threshold);
        if (NT_SUCCESS(status))
            *present = TRUE;
        else if (status == STATUS_OBJECT_NAME_NOT_FOUND)
            status = STATUS_SUCCESS;
        ZwClose(key);
    }
    wer_free(path);
    return status;
}

/* whether a last report and a threshold reach past now, an overflow of their sum counted as reaching. */
static BOOLEAN within_threshold(LONG64 last, LONG64 threshold, LONG64 now)
{
    LONG64 until;
    if (__builtin_add_overflow(last, threshold, &until))
        return TRUE;
    return until > now;
}

static BOOLEAN exceeds_component_threshold(PCWSTR component, LONG64 now, LONG64 threshold, BOOLEAN *overridden)
{
    *overridden = FALSE;
    COMPONENT_TIME *known = find_component(component);
    LONG64 last = known ? known->LastReport : 0;
    BOOLEAN present = FALSE;
    LONG64 override = 0;
    query_component_override(component, &present, &override);
    if (present) {
        *overridden = TRUE;
        threshold = override;
    }
    return last && within_threshold(last, threshold, now);
}

/* the free space of the store, in megabytes, must reach 2800. */
static BOOLEAN check_disk_space(void)
{
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE directory = nullptr;
    BOOLEAN enough = FALSE;
    InitializeObjectAttributes(&attributes, &g_root_path, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    if (NT_SUCCESS(ZwOpenFile(&directory, 0x20000, &attributes, &iosb, 3, 1))) {
        struct {
            LARGE_INTEGER Total, Available;
            ULONG SectorsPerUnit, BytesPerSector;
        } size = {0};
        ULONG64 bytes;
        if (NT_SUCCESS(ZwQueryVolumeInformationFile(directory, &iosb, &size, sizeof(size),
                                                    FILE_FS_SIZE_INFORMATION_CLASS)) &&
            !__builtin_mul_overflow((ULONG64)size.Available.QuadPart,
                                    (ULONG64)size.SectorsPerUnit * size.BytesPerSector, &bytes))
            enough = (bytes & ~0xFFFFFull) >= 0xAF000000ull;
    }
    if (directory)
        ZwClose(directory);
    return enough;
}

static BOOLEAN verifier_checks_extensions(void)
{
    NTSTATUS(NTAPI *is_enabled)(PULONG) = system_routine(L"MmIsVerifierEnabled");
    ULONG flags = 0;
    return is_enabled && NT_SUCCESS(is_enabled(&flags)) && (flags & 0x400000);
}

/*
 * WerpFullDumpIsThrottled: a full dump is refused on a machine with more memory than the threshold, when the
 * component or the system reported one too recently, and when the store has no room for it.
 */
static BOOLEAN full_dump_is_throttled(PCWSTR component)
{
    refresh_throttle_policy();
    LONG64 now = system_time();
    if (g_memory_threshold != ~0ull) {
        ULONG64 memory = ~0ull;
        MEMORY_RANGE *ranges = MmGetPhysicalMemoryRanges();
        if (ranges) {
            ULONG64 pages = 0;
            for (ULONG i = 0; ranges[i].NumberOfBytes.QuadPart; i++)
                pages += (ULONG64)ranges[i].NumberOfBytes.QuadPart >> PAGE_SHIFT;
            memory = pages << PAGE_SHIFT;
            ExFreePoolWithTag(ranges, 0);
        }
        if (memory > g_memory_threshold)
            return TRUE;
    }
    BOOLEAN overridden = FALSE;
    LONG64 system_threshold = g_system_threshold, component_threshold = g_component_threshold;
    if (!_wcsicmp(L"VerifierExt", component) && verifier_checks_extensions()) {
        system_threshold = g_verifier_system_threshold;
        component_threshold = g_verifier_component_threshold;
    }
    if (exceeds_component_threshold(component, now, component_threshold, &overridden))
        return TRUE;
    if (!overridden && within_threshold(g_last_full_report, system_threshold, now))
        return TRUE;
    return !check_disk_space();
}

/* the policy granted: the one asked, capped by the highest allowed, none for a full dump that is throttled. */
static NTSTATUS check_policy(PCWSTR component, LONG requested, LONG *granted)
{
    if (!granted || !component) {
        if (granted)
            *granted = 0;
        return STATUS_INVALID_PARAMETER;
    }
    LONG policy = requested <= g_highest_policy ? requested : g_highest_policy;
    if (policy == WER_POLICY_FULL && full_dump_is_throttled(component))
        policy = 0;
    *granted = policy;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ reports */

/* component-yyyymmdd-hhmm.dmp, in local time. */
static NTSTATUS create_report_id(WER_CONTEXT *context)
{
    LARGE_INTEGER now, local = {0};
    TIME_PARTS parts = {0};
    KeQuerySystemTime(&now);
    ExSystemTimeToLocalTime(&now, &local);
    RtlTimeToTimeFields(&local, &parts);
    PWSTR id = context->ReportId;
    id[0] = 0;
    NTSTATUS status = wide_append_z(id, REPORT_ID_CHARS, context->Component);
    if (NT_SUCCESS(status))
        status = wide_append_z(id, REPORT_ID_CHARS, L"-");
    if (NT_SUCCESS(status))
        status = wide_append_number(id, REPORT_ID_CHARS, (ULONG)parts.Year, 4);
    if (NT_SUCCESS(status))
        status = wide_append_number(id, REPORT_ID_CHARS, (ULONG)parts.Month, 2);
    if (NT_SUCCESS(status))
        status = wide_append_number(id, REPORT_ID_CHARS, (ULONG)parts.Day, 2);
    if (NT_SUCCESS(status))
        status = wide_append_z(id, REPORT_ID_CHARS, L"-");
    if (NT_SUCCESS(status))
        status = wide_append_number(id, REPORT_ID_CHARS, (ULONG)parts.Hour, 2);
    if (NT_SUCCESS(status))
        status = wide_append_number(id, REPORT_ID_CHARS, (ULONG)parts.Minute, 2);
    if (NT_SUCCESS(status))
        status = wide_append_z(id, REPORT_ID_CHARS, L".dmp");
    if (!NT_SUCCESS(status))
        id[0] = 0;
    return status;
}

/* a component may queue ten small reports. */
static BOOLEAN mini_space_available(HANDLE component)
{
    ULONG length = 0;
    NTSTATUS status = ZwQueryKey(component, KEY_FULL, nullptr, 0, &length);
    if (status != STATUS_BUFFER_OVERFLOW && status != STATUS_BUFFER_TOO_SMALL)
        return FALSE;
    KEY_FULL_INFO *info = wer_alloc(length);
    if (!info)
        return FALSE;
    BOOLEAN room = NT_SUCCESS(ZwQueryKey(component, KEY_FULL, info, length, &length)) && info->SubKeys < 10;
    wer_free(info);
    return room;
}

/* the dump files in the store, counted up to one past the allowed number. */
static NTSTATUS count_full_dumps(ULONG *count)
{
    *count = 0;
    UNICODE_STRING pattern = RTL_CONSTANT_STRING(L"*.dmp");
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE directory = nullptr;
    InitializeObjectAttributes(&attributes, &g_root_path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    NTSTATUS status = ZwOpenFile(&directory, 0x100001, &attributes, &iosb, 3, 0x11);
    if (!NT_SUCCESS(status))
        return status;
    ULONG slots = (g_full_reports_max < 10 ? g_full_reports_max : 10) + 1;
    ULONG length = 532 * slots;
    PUCHAR buffer = wer_alloc(length);
    if (!buffer) {
        ZwClose(directory);
        return STATUS_NO_MEMORY;
    }
    for (BOOLEAN restart = TRUE;; restart = FALSE) {
        status = ZwQueryDirectoryFile(directory, nullptr, nullptr, nullptr, &iosb, buffer, length,
                                      (FILE_INFORMATION_CLASS)FILE_NAMES_INFORMATION_CLASS, FALSE, &pattern, restart);
        if (status == STATUS_NO_SUCH_FILE_ || status == STATUS_NO_MORE_FILES_) {
            status = STATUS_SUCCESS;
            break;
        }
        if (!NT_SUCCESS(status))
            break;
        for (PUCHAR at = buffer; at < buffer + length;) {
            ULONG next;
            (*count)++;
            memcpy(&next, at, sizeof(next));
            if (!next)
                break;
            at += next;
        }
    }
    ZwClose(directory);
    wer_free(buffer);
    return status;
}

/* the reports queued by every component and the dumps on disk must both stay under FullLiveReportsMax. */
static BOOLEAN full_space_available(HANDLE full)
{
    KEY_BASIC_INFO *info = wer_alloc(sizeof(*info));
    if (!info)
        return FALSE;
    ULONG limit = g_full_reports_max, queued = 0;
    for (ULONG index = 0;; index++) {
        ULONG length = 0;
        NTSTATUS status = ZwEnumerateKey(full, index, KEY_BASIC, info, 0x36, &length);
        if (status == STATUS_NO_MORE_ENTRIES)
            break;
        /* a name too long for the buffer is skipped. windows asks again for any error, here another one ends it. */
        if (status == STATUS_BUFFER_OVERFLOW || status == STATUS_BUFFER_TOO_SMALL)
            continue;
        if (!NT_SUCCESS(status))
            break;
        info->Name[info->NameLength / sizeof(WCHAR)] = 0;
        HANDLE component = nullptr;
        if (!NT_SUCCESS(open_key(full, info->Name, 0x20019, &component)))
            continue;
        length = 0;
        status = ZwQueryKey(component, KEY_FULL, nullptr, 0, &length);
        KEY_FULL_INFO *key = nullptr;
        if (status == STATUS_BUFFER_OVERFLOW || status == STATUS_BUFFER_TOO_SMALL)
            key = wer_alloc(length);
        if (!key) {
            ZwClose(component);
            break;
        }
        status = ZwQueryKey(component, KEY_FULL, key, length, &length);
        if (NT_SUCCESS(status))
            queued += key->SubKeys;
        ZwClose(component);
        wer_free(key);
        if (!NT_SUCCESS(status) || queued > limit)
            break;
    }
    ULONG dumps = 0;
    count_full_dumps(&dumps);
    wer_free(info);
    return limit && queued <= limit && dumps < limit;
}

/*
 * the key of a report: queue root, LiveKernelReports or FullLiveKernelReports, the component, the report id. a
 * volatile Busy key below it marks a report still being written, and a volatile LiveReportPending key under the
 * root tells the service of it, the default of the staged feature that replaced a flush of the key.
 */
static NTSTATUS create_report_key(PCWSTR kind, BOOLEAN is_full, PCWSTR component, PCWSTR id, PHANDLE report)
{
    HANDLE queue = nullptr, root = nullptr, owner = nullptr, key = nullptr, busy = nullptr, pending = nullptr;
    NTSTATUS status = create_key(nullptr, g_queue_root, 0x20004, FALSE, &queue, nullptr);
    if (NT_SUCCESS(status))
        status = create_key(queue, kind, 0x20004, FALSE, &root, nullptr);
    if (NT_SUCCESS(status) && is_full && !full_space_available(root))
        status = STATUS_ALLOTTED_SPACE_EXCEEDED_;
    if (NT_SUCCESS(status))
        status = create_key(root, component, 0x2001D, FALSE, &owner, nullptr);
    if (NT_SUCCESS(status) && !is_full && !mini_space_available(owner))
        status = STATUS_ALLOTTED_SPACE_EXCEEDED_;
    if (NT_SUCCESS(status)) {
        BOOLEAN created = FALSE;
        status = create_key(owner, id, 0x30004, FALSE, &key, &created);
        if (NT_SUCCESS(status) && !created)
            status = STATUS_OBJECT_NAME_COLLISION_;
    }
    if (NT_SUCCESS(status))
        status = create_key(key, L"Busy", 0x30004, TRUE, &busy, nullptr);
    if (NT_SUCCESS(status))
        create_key(queue, L"LiveReportPending", 0, TRUE, &pending, nullptr);
    if (queue)
        ZwClose(queue);
    if (root)
        ZwClose(root);
    if (owner)
        ZwClose(owner);
    if (busy)
        ZwClose(busy);
    if (pending)
        ZwClose(pending);
    if (key) {
        if (NT_SUCCESS(status))
            *report = key;
        else
            ZwClose(key);
    }
    return status;
}

static NTSTATUS create_report(LONG policy, PCWSTR component, PCWSTR id, PHANDLE report)
{
    if (!component || !id || !report || !policy)
        return STATUS_INVALID_PARAMETER;
    if (wide_length(component, COMPONENT_CHARS) >= COMPONENT_CHARS || wide_length(id, REPORT_ID_CHARS) >= REPORT_ID_CHARS)
        return STATUS_INVALID_PARAMETER;
    if (!g_initialized)
        return STATUS_NOT_IMPLEMENTED_;
    NTSTATUS status = refresh_root_path();
    if (policy == WER_POLICY_MINI)
        return create_report_key(L"LiveKernelReports", FALSE, component, id, report);
    if (policy == WER_POLICY_FULL)
        return create_report_key(L"FullLiveKernelReports", TRUE, component, id, report);
    return status;
}

static NTSTATUS cancel_report(HANDLE report)
{
    if (!report)
        return STATUS_INVALID_PARAMETER;
    HANDLE busy = nullptr;
    NTSTATUS status = create_key(report, L"Busy", 0x10000, TRUE, &busy, nullptr);
    if (NT_SUCCESS(status) && busy) {
        ZwDeleteKey(busy);
        ZwClose(busy);
    }
    ZwDeleteKey(report);
    return status;
}

/* small reports get a directory of their component under the store. */
static NTSTATUS create_report_directory(const WER_CONTEXT *context)
{
    WCHAR buffer[260];
    UNICODE_STRING path = {0, sizeof(buffer), buffer};
    RtlCopyUnicodeString(&path, &g_root_path);
    NTSTATUS status = RtlAppendUnicodeToString(&path, L"\\");
    if (NT_SUCCESS(status))
        status = RtlAppendUnicodeToString(&path, context->Component);
    /* the string routine of windows tells a path that does not fit this way. */
    if (status == STATUS_BUFFER_TOO_SMALL)
        status = STATUS_BUFFER_OVERFLOW;
    UCHAR descriptor[40] = {0};
    if (NT_SUCCESS(status))
        status = RtlCreateSecurityDescriptor(descriptor, 1);
    if (NT_SUCCESS(status))
        status = RtlSetOwnerSecurityDescriptor(descriptor, (PVOID)g_system_sid, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb = {0};
    HANDLE handle = nullptr;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, descriptor);
    status = IoCreateFile(&handle, 0x10000000, &attributes, &iosb, nullptr, 0x80, 3, 2, 1, nullptr, 0, 0, nullptr,
                          0x100);
    if (NT_SUCCESS(status)) {
        ZwClose(handle);
        return status;
    }
    return status == STATUS_OBJECT_NAME_COLLISION_ || iosb.Information == FILE_EXISTS_ ? STATUS_SUCCESS : status;
}

/*
 * WerpCreateDumpFile: root\component\id for a small report, root\id for a full one, a new file opened for
 * synchronous writes and owned by the system account. a context that already has a dump file gets none.
 */
static NTSTATUS create_dump_file(WER_CONTEXT *context, PHANDLE file)
{
    *file = nullptr;
    PWSTR path = context->DumpPath;
    if (path[0])
        return STATUS_FILES_OPEN_;
    NTSTATUS status = wide_append(path, DUMP_PATH_CHARS, g_root_path.Buffer, g_root_path.Length / sizeof(WCHAR));
    if (NT_SUCCESS(status) && context->Policy == WER_POLICY_MINI) {
        status = wide_append_z(path, DUMP_PATH_CHARS, L"\\");
        if (NT_SUCCESS(status))
            status = wide_append_z(path, DUMP_PATH_CHARS, context->Component);
    }
    if (NT_SUCCESS(status))
        status = wide_append_z(path, DUMP_PATH_CHARS, L"\\");
    if (NT_SUCCESS(status))
        status = wide_append_z(path, DUMP_PATH_CHARS, context->ReportId);
    if (!NT_SUCCESS(status)) {
        path[0] = 0;
        return status;
    }
    if (context->Policy == WER_POLICY_MINI) {
        status = create_report_directory(context);
        if (!NT_SUCCESS(status))
            return status;
    }
    UCHAR descriptor[40] = {0};
    status = RtlCreateSecurityDescriptor(descriptor, 1);
    if (NT_SUCCESS(status))
        status = RtlSetOwnerSecurityDescriptor(descriptor, (PVOID)g_system_sid, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb = {0};
    HANDLE handle = nullptr;
    RtlInitUnicodeString(&name, path);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, descriptor);
    /* written through, no sharing: FILE_SYNCHRONOUS_IO_NONALERT and FILE_WRITE_THROUGH. */
    status = IoCreateFile(&handle, 0x120116, &attributes, &iosb, nullptr, 0x80, 0, 2, 0x22, nullptr, 0, 0, nullptr,
                          0x100);
    if (!NT_SUCCESS(status)) {
        path[0] = 0;
        return status;
    }
    *file = handle;
    return status;
}

/* the dump file of a cancelled report is opened with delete on close and let go. */
static void delete_dump_file(WER_CONTEXT *context)
{
    if (!context->DumpPath[0])
        return;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE handle = nullptr;
    RtlInitUnicodeString(&name, context->DumpPath);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    if (NT_SUCCESS(IoCreateFile(&handle, 0x110000, &attributes, &iosb, nullptr, 0x80, 7, 1, 0x1000, nullptr, 0, 0,
                                nullptr, 0x100))) {
        ZwClose(handle);
        context->DumpPath[0] = 0;
    }
}

/* the time of a full report is kept for the system and for its component, in memory and under the queue root. */
static NTSTATUS set_last_full_report_time(const WER_CONTEXT *context)
{
    LONG64 previous = g_last_full_report, now = system_time();
    g_last_full_report = now;
    COMPONENT_TIME *known = find_component(context->Component);
    if (known)
        known->LastReport = now;
    else
        add_component(context->Component, now);
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"LastFullLiveReport");
    HANDLE queue = nullptr, full = nullptr, component = nullptr;
    NTSTATUS status = open_key(nullptr, g_queue_root, 0x20006, &queue);
    if (NT_SUCCESS(status))
        status = open_key(queue, L"FullLiveKernelReports", 0x20006, &full);
    if (NT_SUCCESS(status)) {
        BOOLEAN overridden = FALSE;
        status = open_key(full, context->Component, 0x20006, &component);
        if (NT_SUCCESS(status)) {
            LONG64 threshold;
            status = query_component_override(context->Component, &overridden, &threshold);
            /* a component with its own threshold does not move the clock of the system. */
            if (overridden)
                g_last_full_report = previous;
        }
        if (!overridden)
            status = ZwSetValueKey(full, &value, 0, REG_QWORD_, &now, sizeof(now));
        if (NT_SUCCESS(status) && component)
            status = ZwSetValueKey(component, &value, 0, REG_QWORD_, &now, sizeof(now));
    }
    if (component)
        ZwClose(component);
    if (queue)
        ZwClose(queue);
    if (full)
        ZwClose(full);
    return status;
}

/*
 * WerStartSystemErrorHandler: WerSvc starts on the update of WNF_WER_SERVICE_START when it has subscribers, and on
 * the event of its trigger provider. one of the two must have gone out.
 */
static NTSTATUS start_system_error_handler(void)
{
    static const WNF_NAME service_start = {{0xA3BC0875, 0x41940B3A}};
    static const GUID trigger = {0xe46eead8, 0x0c54, 0x4489, {0x98, 0x98, 0x8f, 0xa7, 0x9d, 0x05, 0x9e, 0x0e}};
    ULONG sent = 0, subscribers = 0;
    if (NT_SUCCESS(ZwQueryWnfStateNameInformation(&service_start, 1, nullptr, &subscribers, sizeof(subscribers))) &&
        subscribers)
        sent = NT_SUCCESS(ZwUpdateWnfStateData(&service_start, nullptr, 0, nullptr, nullptr, 0, 0));
    NTSTATUS(NTAPI *etw_register)(const GUID *, PVOID, PVOID, PULONG64) = system_routine(L"EtwRegister");
    BOOLEAN(NTAPI *etw_enabled)(ULONG64, const void *) = system_routine(L"EtwEventEnabled");
    NTSTATUS(NTAPI *etw_write)(ULONG64, const void *, const GUID *, ULONG, PVOID) = system_routine(L"EtwWrite");
    NTSTATUS(NTAPI *etw_unregister)(ULONG64) = system_routine(L"EtwUnregister");
    ULONG64 provider = 0;
    if (etw_register && etw_enabled && etw_write && etw_unregister &&
        NT_SUCCESS(etw_register(&trigger, nullptr, nullptr, &provider))) {
        UCHAR descriptor[16] = {0};
        if (etw_enabled(provider, descriptor) && NT_SUCCESS(etw_write(provider, descriptor, nullptr, 0, nullptr)))
            sent++;
        etw_unregister(provider);
    }
    return sent ? STATUS_SUCCESS : STATUS_SERVER_DISABLED_;
}

/* a timeout in milliseconds as a relative wait, minus one for none. */
static PLARGE_INTEGER relative_timeout(LONG milliseconds, PLARGE_INTEGER storage)
{
    if (milliseconds == -1)
        return nullptr;
    storage->QuadPart = -10000ll * milliseconds;
    return storage;
}

static NTSTATUS wait_for_system_error_handler(LONG milliseconds)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\KernelObjects\\SystemErrorPortReady");
    OBJECT_ATTRIBUTES attributes;
    HANDLE event = nullptr;
    InitializeObjectAttributes(&attributes, &name, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    NTSTATUS status = ZwOpenEvent(&event, 0x100001, &attributes);
    if (!NT_SUCCESS(status))
        return status;
    LARGE_INTEGER timeout;
    status = ZwWaitForSingleObject(event, FALSE, relative_timeout(milliseconds, &timeout));
    ZwClose(event);
    return status;
}

/*
 * WerpSubmitReport of werkernel: the Busy key goes, the service is started and waited for with the timeouts
 * of SystemErrorPortTimeouts, and the component and the report id are sent to its port, which only the system
 * account may serve. STATUS_TIMEOUT stands for a service that did not start or did not take the report.
 */
static NTSTATUS submit_report(WER_CONTEXT *context)
{
    HANDLE report = context->ReportKey;
    if (!report)
        return STATUS_INVALID_PARAMETER;
    WERSVC_MESSAGE *send = wer_alloc(sizeof(*send)), *receive = wer_alloc(sizeof(*receive));
    HANDLE port = nullptr;
    NTSTATUS status = STATUS_NO_MEMORY;
    if (!send || !receive)
        goto done;
    if (context->Policy == WER_POLICY_FULL) {
        status = set_last_full_report_time(context);
        if (!NT_SUCCESS(status))
            goto done;
    }
    HANDLE busy = nullptr;
    if (NT_SUCCESS(open_key(report, L"Busy", 0x20000, &busy))) {
        ZwDeleteKey(busy);
        ZwClose(busy);
    }
    status = STATUS_INVALID_PARAMETER;
    if (wide_length(context->Component, COMPONENT_CHARS) >= COMPONENT_CHARS ||
        wide_length(context->ReportId, REPORT_ID_CHARS) >= REPORT_ID_CHARS)
        goto done;
    status = STATUS_TIMEOUT_;
    if (!NT_SUCCESS(start_system_error_handler()))
        goto done;
    struct {
        LONG Start, Communication;
    } timeouts = {0};
    status = ZwQuerySystemInformation((SYSTEM_INFORMATION_CLASS)SYSTEM_ERROR_PORT_TIMEOUTS, &timeouts,
                                      sizeof(timeouts), nullptr);
    if (!NT_SUCCESS(status))
        goto done;
    status = wait_for_system_error_handler(timeouts.Start);
    if (!NT_SUCCESS(status) || status == STATUS_TIMEOUT_)
        goto done;

    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\WindowsErrorReportingServicePort");
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    /* ALPC_PORT_ATTRIBUTES, of which only the longest message is set. */
    ULONG64 port_attributes[9] = {0};
    port_attributes[2] = WERSVC_MESSAGE_SIZE;
    LARGE_INTEGER storage;
    PLARGE_INTEGER timeout = relative_timeout(timeouts.Communication, &storage);
    status = ZwAlpcConnectPort(&port, &name, &attributes, port_attributes, 0x20000, (PVOID)g_system_sid, nullptr,
                               nullptr, nullptr, nullptr, timeout);
    if (!NT_SUCCESS(status) || status == STATUS_TIMEOUT_)
        goto done;
    memset(send, 0, sizeof(*send));
    send->DataLength = WERSVC_MESSAGE_SIZE - 40;
    send->TotalLength = WERSVC_MESSAGE_SIZE;
    send->Type = 0x60000000;
    send->FullReport = context->Policy == WER_POLICY_FULL;
    wide_append_z(send->Component, COMPONENT_CHARS, context->Component);
    wide_append_z(send->ReportId, REPORT_ID_CHARS, context->ReportId);
    memset(receive, 0, sizeof(*receive));
    receive->DataLength = WERSVC_MESSAGE_SIZE - 40;
    receive->TotalLength = WERSVC_MESSAGE_SIZE;
    SIZE_T length = WERSVC_MESSAGE_SIZE;
    status = ZwAlpcSendWaitReceivePort(port, 0, send, nullptr, receive, &length, nullptr, timeout);
    status = NT_SUCCESS(status) && status != STATUS_TIMEOUT_ && NT_SUCCESS(receive->Status) ? STATUS_SUCCESS
                                                                                            : STATUS_TIMEOUT_;
done:
    wer_free(send);
    wer_free(receive);
    if (port)
        ZwClose(port);
    return status;
}

/* ------------------------------------------------------------------ exports */

/*
 * the kernel asks for a report of a component with the policy it wants, 1 a small dump, 2 a full one, and gets
 * the policy granted and a context. a full dump that is throttled is refused with STATUS_ACCESS_DENIED.
 */
NTSTATUS NTAPI WerLiveKernelCreateReport(PCWSTR component, LONG *policy, PVOID *report)
{
    if (!component || !policy || !report) {
        if (report)
            *report = nullptr;
        if (policy)
            *policy = 0;
        return STATUS_INVALID_PARAMETER;
    }
    LONG requested = *policy;
    *report = nullptr;
    *policy = 0;
    if (!g_initialized)
        return STATUS_NOT_IMPLEMENTED_;
    if (wide_length(component, COMPONENT_CHARS) >= COMPONENT_CHARS)
        return STATUS_INVALID_PARAMETER;
    WER_CONTEXT *context = wer_alloc(sizeof(*context));
    if (!context)
        return STATUS_NO_MEMORY;
    memset(context, 0, sizeof(*context));
    context->Signature = WER_SIGNATURE;
    LONG granted = 0;
    NTSTATUS status = check_policy(component, requested, &granted);
    if (NT_SUCCESS(status) && !granted)
        status = STATUS_ACCESS_DENIED;
    if (NT_SUCCESS(status)) {
        context->Policy = (ULONG)granted;
        wide_append_z(context->Component, COMPONENT_CHARS, component);
        status = create_report_id(context);
    }
    if (NT_SUCCESS(status))
        status = create_report(granted, component, context->ReportId, &context->ReportKey);
    if (!NT_SUCCESS(status)) {
        if (context->ReportKey) {
            cancel_report(context->ReportKey);
            ZwClose(context->ReportKey);
        }
        wer_free(context);
        return status;
    }
    *report = context;
    *policy = granted;
    return status;
}

NTSTATUS NTAPI WerLiveKernelOpenDumpFile(PVOID report, PHANDLE file)
{
    WER_CONTEXT *context = report;
    if (!context || !file)
        return STATUS_INVALID_PARAMETER;
    *file = nullptr;
    if (!valid_context(context))
        return STATUS_INVALID_PARAMETER;
    return create_dump_file(context, file);
}

NTSTATUS NTAPI WerLiveKernelSubmitReport(PVOID report)
{
    WER_CONTEXT *context = report;
    if (!valid_context(context))
        return STATUS_INVALID_PARAMETER;
    return submit_report(context);
}

NTSTATUS NTAPI WerLiveKernelCancelReport(PVOID report)
{
    WER_CONTEXT *context = report;
    if (!valid_context(context))
        return STATUS_INVALID_PARAMETER;
    delete_dump_file(context);
    return cancel_report(context->ReportKey);
}

NTSTATUS NTAPI WerLiveKernelCloseHandle(PVOID report)
{
    WER_CONTEXT *context = report;
    if (!valid_context(context))
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = STATUS_SUCCESS;
    if (context->ReportKey) {
        status = ZwClose(context->ReportKey);
        context->ReportKey = nullptr;
    }
    wer_free(context);
    return status;
}

/*
 * live reports need the service that takes them: without wersvc.dll in System32 nothing is set up and every
 * report is refused with STATUS_NOT_IMPLEMENTED.
 */
NTSTATUS NTAPI WerLiveKernelInitSystem(void)
{
    UNICODE_STRING directory = RTL_CONSTANT_STRING(L"\\SystemRoot\\System32");
    UNICODE_STRING service = RTL_CONSTANT_STRING(L"wersvc.dll");
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE handle = nullptr;
    InitializeObjectAttributes(&attributes, &directory, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    if (!NT_SUCCESS(ZwOpenFile(&handle, 0x100001, &attributes, &iosb, 3, 0x11)))
        return STATUS_NOT_IMPLEMENTED_;
    ULONG length = service.Length + 12;
    PVOID names = wer_alloc(length);
    NTSTATUS status = STATUS_NOT_IMPLEMENTED_;
    if (names)
        status = ZwQueryDirectoryFile(handle, nullptr, nullptr, nullptr, &iosb, names, length,
                                      (FILE_INFORMATION_CLASS)FILE_NAMES_INFORMATION_CLASS, TRUE, &service, TRUE);
    wer_free(names);
    ZwClose(handle);
    if (!NT_SUCCESS(status))
        return STATUS_NOT_IMPLEMENTED_;
    status = init_root_path();
    if (NT_SUCCESS(status))
        status = init_throttle_policy();
    if (NT_SUCCESS(status)) {
        g_highest_policy = WER_POLICY_FULL;
        g_initialized = TRUE;
    }
    return status;
}

NTSTATUS NTAPI WerSubmitUserCrashReport(
  PVOID process,
  PVOID exception_record,
  PVOID context_record,
  ULONG flags
)
{
  (void)context_record;
  (void)flags;
  if (!process || !exception_record) {
    return STATUS_INVALID_PARAMETER;
  }
  PVOID report = nullptr;
  LONG policy = 0;
  NTSTATUS status = WerLiveKernelCreateReport(L"UserCrash", &policy, &report);
  if (!NT_SUCCESS(status)) {
    return status;
  }
  NTSTATUS submit = WerLiveKernelSubmitReport(report);
  WerLiveKernelCloseHandle(report);
  return submit;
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

/* the genuine one fails too: the module is only ever loaded for its exports. */
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_UNSUCCESSFUL;
}
