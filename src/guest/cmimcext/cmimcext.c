#include <mime/ddk.h>
#include "rtl.h"

#define STATUS_OBJECT_TYPE_MISMATCH_ ((NTSTATUS)0xC0000024L)
#define STATUS_REGISTRY_CORRUPT_ ((NTSTATUS)0xC000014CL)
#define IMC_TAG 0x50434D49 /* "IMCP" */
#define CONFIG_INITIALIZATION_FAILED 0x67
#define PHASE_LOADER 5
#define PHASE_INIT 6

#define KEY_NODE 1
#define KEY_VALUE_FULL 1
#define KEY_VALUE_PARTIAL 2
#define REG_SZ_ 1
#define REG_DWORD_ 4
#define REG_MULTI_SZ_ 7

/* where the loader block of 26300 tells of an error it had with the hive of the initial configuration. */
#define LOADER_EXTENSION 240
#define EXTENSION_IMC_ERROR 2680
#define EXTENSION_IMC_CODEPOINT 2696
#define EXTENSION_IMC_STATUS 2704
#define EXTENSION_IMC_PARAMETER 2712

#define MACHINE L"\\REGISTRY\\MACHINE\\"
#define IMC_HIVE_KEY MACHINE L"INITIALMACHINECONFIG"
#define CONTROL_SET MACHINE L"System\\ControlSet001\\"

NTKERNELAPI NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTKERNELAPI NTSTATUS NTAPI ZwCreateKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, ULONG index,
                                       PUNICODE_STRING klass, ULONG options, PULONG disposition);
NTKERNELAPI NTSTATUS NTAPI ZwEnumerateKey(HANDLE key, ULONG index, ULONG klass, PVOID info, ULONG length,
                                          PULONG returned);
NTKERNELAPI NTSTATUS NTAPI ZwEnumerateValueKey(HANDLE key, ULONG index, ULONG klass, PVOID info, ULONG length,
                                               PULONG returned);
NTKERNELAPI NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                                           PULONG returned);
NTKERNELAPI NTSTATUS NTAPI ZwSetValueKey(HANDLE key, PUNICODE_STRING name, ULONG index, ULONG type, PVOID data,
                                         ULONG size);
NTKERNELAPI NTSTATUS NTAPI ZwQuerySecurityObject(HANDLE handle, ULONG information, PVOID descriptor, ULONG length,
                                                 PULONG needed);
NTKERNELAPI NTSTATUS NTAPI ZwUnloadKey(POBJECT_ATTRIBUTES target);

typedef struct NODE_INFO {
    LARGE_INTEGER LastWriteTime;
    ULONG TitleIndex, ClassOffset, ClassLength, NameLength;
    WCHAR Name[1];
} NODE_INFO;

typedef struct VALUE_FULL_INFO {
    ULONG TitleIndex, Type, DataOffset, DataLength, NameLength;
    WCHAR Name[1];
} VALUE_FULL_INFO;

typedef struct VALUE_DWORD_INFO {
    ULONG TitleIndex, Type, DataLength, Data, Spare;
} VALUE_DWORD_INFO;

/*
 * the hives the initial configuration may change. the first entry stands for the whole and carries the policy
 * for errors of the loader. the policies are the defaults of 26300, read again from the registry.
 */
typedef struct IMC_HIVE {
    PCWSTR FullName;
    PCWSTR Name;
    BOOLEAN Apply, Applied, Failed;
    ULONG ErrorControlPolicy;
    ULONG ApplicationPolicy;
    BOOLEAN FatalErrors;
} IMC_HIVE;

static IMC_HIVE g_hives[] = {
    {L"", L"_GLOBAL", FALSE, TRUE, FALSE, 3, 0, FALSE},
    {MACHINE L"SYSTEM", L"SYSTEM", FALSE, FALSE, FALSE, 4, 1, TRUE},
    {nullptr, L"NOT HIVE SPECIFIC"},
};

/* a value the configuration set, or one it refused after validation. */
typedef struct ALLOW_EVENT {
    LIST_ENTRY Link;
    BOOLEAN Set;
    UNICODE_STRING Key;
    UNICODE_STRING Value;
} ALLOW_EVENT;

typedef struct COPY_FRAME {
    BOOLEAN OwnsTarget;
    HANDLE Source, Target;
    struct COPY_FRAME *Parent;
    ULONG Index;
} COPY_FRAME;

static LIST_ENTRY g_allow_events = {&g_allow_events, &g_allow_events};
static BOOLEAN g_loader_errors_fatal = TRUE, g_init_errors_fatal = TRUE;
static BOOLEAN g_perform, g_hive_unloaded;
static ULONG g_bugcheck_code;
static ULONG_PTR g_bugcheck_phase, g_bugcheck_codepoint, g_bugcheck_parameter, g_bugcheck_status;
static PVOID g_enum_buffer, g_security_buffer;
static ULONG g_enum_size, g_security_size;

/* the first error is the one a bugcheck tells, the place of the last one. */
static NTSTATUS record_error(NTSTATUS status, ULONG_PTR codepoint, ULONG_PTR parameter)
{
    if (!g_bugcheck_code)
        g_bugcheck_status = (ULONG_PTR)(LONG_PTR)status;
    g_bugcheck_codepoint = codepoint;
    g_bugcheck_parameter = parameter;
    g_bugcheck_phase = PHASE_INIT;
    g_bugcheck_code = CONFIG_INITIALIZATION_FAILED;
    return status;
}

static void cpuid(ULONG leaf, ULONG regs[4])
{
#if defined(__x86_64__)
    __asm__ volatile("cpuid" : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]), "=d"(regs[3]) : "a"(leaf), "c"(0));
#else
    (void)leaf;
    memset(regs, 0, 4 * sizeof(ULONG));
#endif
}

/* the isolation type of a guest of a microsoft compatible hypervisor, zero for none. */
static ULONG isolation_type(void)
{
    ULONG regs[4];
    cpuid(1, regs);
    if (!(regs[2] >> 31))
        return 0;
    cpuid(0x40000001, regs);
    if (regs[0] != 0x31237648)
        return 0;
    cpuid(0x40000003, regs);
    if (!(regs[1] & 0x400000))
        return 0;
    cpuid(0x4000000C, regs);
    return regs[1] & 0xF;
}

static NTSTATUS open_key(HANDLE root, PCWSTR name, ACCESS_MASK access, ULONG attributes, PHANDLE key)
{
    UNICODE_STRING string;
    OBJECT_ATTRIBUTES oa;
    RtlInitUnicodeString(&string, name);
    InitializeObjectAttributes(&oa, &string, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE | attributes, root, nullptr);
    return ZwOpenKey(key, access, &oa);
}

static NTSTATUS read_dword(HANDLE key, PCWSTR name, PULONG value)
{
    UNICODE_STRING string;
    VALUE_DWORD_INFO info = {0};
    ULONG length = 0;
    RtlInitUnicodeString(&string, name);
    NTSTATUS status = ZwQueryValueKey(key, &string, KEY_VALUE_PARTIAL, &info, 0x14, &length);
    if (!NT_SUCCESS(status))
        return status;
    if (info.Type != REG_DWORD_ || info.DataLength != sizeof(ULONG))
        return STATUS_OBJECT_TYPE_MISMATCH_;
    *value = info.Data;
    return status;
}

static NTSTATUS write_dword(HANDLE key, PCWSTR name, ULONG value)
{
    if (!key)
        return STATUS_INVALID_PARAMETER;
    UNICODE_STRING string;
    RtlInitUnicodeString(&string, name);
    return ZwSetValueKey(key, &string, 0, REG_DWORD_, &value, sizeof(value));
}

/* a buffer shared by the enumerations, grown to the next page past what a call asked for. */
static BOOLEAN grow_buffer(PVOID *buffer, PULONG size, ULONG needed)
{
    if (*buffer) {
        ExFreePoolWithTag(*buffer, IMC_TAG);
        *buffer = nullptr;
    }
    needed = (needed + 0x1000) & ~0xFFFu;
    *buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, needed, IMC_TAG);
    *size = *buffer ? needed : 0;
    return *buffer != nullptr;
}

static void free_buffers(void)
{
    if (g_enum_buffer)
        ExFreePoolWithTag(g_enum_buffer, IMC_TAG);
    if (g_security_buffer)
        ExFreePoolWithTag(g_security_buffer, IMC_TAG);
    g_enum_buffer = g_security_buffer = nullptr;
    g_enum_size = g_security_size = 0;
}

/* ------------------------------------------------------------------ the copy of a hive */

static NTSTATUS copy_key_values(HANDLE source, HANDLE target)
{
    if (!source || !target)
        return record_error(STATUS_INVALID_PARAMETER, 10, 0);
    for (ULONG index = 0;;) {
        ULONG length = 0;
        NTSTATUS status = ZwEnumerateValueKey(source, index, KEY_VALUE_FULL, g_enum_buffer, g_enum_size, &length);
        if (status == STATUS_BUFFER_TOO_SMALL || status == STATUS_BUFFER_OVERFLOW) {
            if (!grow_buffer(&g_enum_buffer, &g_enum_size, length))
                return record_error(STATUS_NO_MEMORY, 11, (length + 0x1000) & ~0xFFFu);
            continue;
        }
        if (status == STATUS_NO_MORE_ENTRIES)
            return STATUS_SUCCESS;
        if (!NT_SUCCESS(status))
            return record_error(status, 12, index);
        VALUE_FULL_INFO *info = g_enum_buffer;
        UNICODE_STRING name = {(USHORT)info->NameLength, (USHORT)info->NameLength, info->Name};
        status = ZwSetValueKey(target, &name, 0, info->Type, (PUCHAR)info + info->DataOffset, info->DataLength);
        if (!NT_SUCCESS(status))
            return record_error(status, 13, 0);
        index++;
    }
}

/* the subkey of this index is left in the enumeration buffer. */
static NTSTATUS get_subkey_by_index(HANDLE key, ULONG index)
{
    if (!key)
        return record_error(STATUS_INVALID_PARAMETER, 22, 0);
    for (;;) {
        ULONG length = 0;
        NTSTATUS status = ZwEnumerateKey(key, index, KEY_NODE, g_enum_buffer, g_enum_size, &length);
        if (status != STATUS_BUFFER_OVERFLOW && status != STATUS_BUFFER_TOO_SMALL)
            return status;
        if (!grow_buffer(&g_enum_buffer, &g_enum_size, length))
            return record_error(STATUS_NO_MEMORY, 23, (length + 0x1000) & ~0xFFFu);
    }
}

static NTSTATUS get_security_descriptor(HANDLE key)
{
    if (!key)
        return record_error(STATUS_INVALID_PARAMETER, 20, 0);
    for (;;) {
        ULONG needed = 0;
        /* owner, group, dacl and sacl. */
        NTSTATUS status = ZwQuerySecurityObject(key, 0xF, g_security_buffer, g_security_size, &needed);
        if (status != STATUS_BUFFER_TOO_SMALL)
            return status;
        if (!grow_buffer(&g_security_buffer, &g_security_size, needed))
            return record_error(STATUS_NO_MEMORY, 21, (needed + 0x1000) & ~0xFFFu);
    }
}

/*
 * the subkey the enumeration buffer names is opened in the source, and opened in the target or made there with
 * the class and the security of the source.
 */
static NTSTATUS establish_named_subkey(HANDLE source, HANDLE target, PHANDLE source_child, PHANDLE target_child)
{
    if (!source || !target || !g_enum_buffer || !source_child || !target_child)
        return record_error(STATUS_INVALID_PARAMETER, 14, 0);
    NODE_INFO *info = g_enum_buffer;
    if (!info->NameLength)
        return record_error(STATUS_REGISTRY_CORRUPT_, 15, 0);
    UNICODE_STRING name = {(USHORT)info->NameLength, (USHORT)info->NameLength, info->Name};
    UNICODE_STRING klass = {0}, *class_name = nullptr;
    if (info->ClassOffset && info->ClassOffset != 0xFFFFFFFF) {
        if (info->ClassOffset + info->ClassLength >= g_enum_size)
            return record_error(STATUS_INVALID_PARAMETER, 16, 0);
        klass.Buffer = (PWSTR)((PUCHAR)info + info->ClassOffset);
        klass.Length = klass.MaximumLength = (USHORT)info->ClassLength;
        class_name = &klass;
    }
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, source, nullptr);
    /* read, with the right to read the audit list. */
    NTSTATUS status = ZwOpenKey(source_child, 0x1020019, &oa);
    if (!NT_SUCCESS(status))
        return record_error(status, 17, 0);
    oa.RootDirectory = target;
    status = ZwOpenKey(target_child, 0xF003F, &oa);
    if (NT_SUCCESS(status))
        return status;
    status = get_security_descriptor(*source_child);
    if (!NT_SUCCESS(status))
        return record_error(status, 18, 0);
    oa.SecurityDescriptor = g_security_buffer;
    status = ZwCreateKey(target_child, 0xF003F, &oa, 0, class_name, 0, nullptr);
    if (!NT_SUCCESS(status))
        return record_error(status, 19, 0);
    return status;
}

static void close_frames(COPY_FRAME *frame)
{
    while (frame) {
        COPY_FRAME *parent = frame->Parent;
        if (frame->Source)
            ZwClose(frame->Source);
        if (frame->Target && frame->OwnsTarget)
            ZwClose(frame->Target);
        ExFreePoolWithTag(frame, IMC_TAG);
        frame = parent;
    }
}

/*
 * ImpApplyMachineConfiguration of cmimcext 26300: the tree under a key of the configuration hive is laid over
 * the target, values first, then each subkey in turn, depth first and without recursion. a hive that has no
 * such key changes nothing.
 */
static NTSTATUS apply_machine_configuration(HANDLE target, HANDLE configuration, PCWSTR name)
{
    if (!target || !configuration || !name || !name[0])
        return record_error(STATUS_INVALID_PARAMETER, 5, 0);
    HANDLE source = nullptr;
    if (!NT_SUCCESS(open_key(configuration, name, 0x20019, 0, &source)) || !source)
        return STATUS_SUCCESS;
    COPY_FRAME *frame = nullptr;
    BOOLEAN owns_target = FALSE;
    NTSTATUS status;
    for (;;) {
        COPY_FRAME *child = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*child), IMC_TAG);
        if (!child) {
            status = record_error(STATUS_NO_MEMORY, 6, sizeof(*child));
            break;
        }
        child->Parent = frame;
        frame = child;
        status = copy_key_values(source, target);
        if (!NT_SUCCESS(status)) {
            record_error(status, 7, 0);
            break;
        }
        frame->Source = source;
        frame->Target = target;
        frame->OwnsTarget = owns_target;
        source = target = nullptr;
        owns_target = TRUE;
        for (;;) {
            status = get_subkey_by_index(frame->Source, frame->Index);
            if (status != STATUS_NO_MORE_ENTRIES)
                break;
            COPY_FRAME *done = frame;
            frame = frame->Parent;
            done->Parent = nullptr;
            close_frames(done);
            if (!frame)
                return STATUS_SUCCESS;
            frame->Index++;
        }
        if (!NT_SUCCESS(status)) {
            record_error(status, 9, 0);
            break;
        }
        status = establish_named_subkey(frame->Source, frame->Target, &source, &target);
        if (!NT_SUCCESS(status)) {
            record_error(status, 8, 0);
            break;
        }
    }
    if (source)
        ZwClose(source);
    if (target && owns_target)
        ZwClose(target);
    close_frames(frame);
    return status;
}

/* ------------------------------------------------------------------ the values an isolated guest may take */

static NTSTATUS add_allow_event(BOOLEAN set, PCWSTR key, PCWSTR value)
{
    ALLOW_EVENT *event = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*event), IMC_TAG);
    if (!event)
        return STATUS_NO_MEMORY;
    UNICODE_STRING key_name, value_name;
    RtlInitUnicodeString(&key_name, key);
    RtlInitUnicodeString(&value_name, value);
    event->Set = set;
    event->Key.MaximumLength = key_name.MaximumLength;
    event->Key.Buffer = ExAllocatePool2(POOL_FLAG_PAGED, key_name.MaximumLength, IMC_TAG);
    event->Value.MaximumLength = value_name.MaximumLength;
    event->Value.Buffer = ExAllocatePool2(POOL_FLAG_PAGED, value_name.MaximumLength, IMC_TAG);
    if (!event->Key.Buffer || !event->Value.Buffer) {
        if (event->Key.Buffer)
            ExFreePoolWithTag(event->Key.Buffer, IMC_TAG);
        if (event->Value.Buffer)
            ExFreePoolWithTag(event->Value.Buffer, IMC_TAG);
        ExFreePoolWithTag(event, IMC_TAG);
        return STATUS_NO_MEMORY;
    }
    RtlCopyUnicodeString(&event->Key, &key_name);
    RtlCopyUnicodeString(&event->Value, &value_name);
    InsertTailList(&g_allow_events, &event->Link);
    return STATUS_SUCCESS;
}

static NTSTATUS set_reg_value(PCWSTR key_name, PCWSTR value_name, ULONG type, PVOID data, ULONG size)
{
    HANDLE key = nullptr;
    NTSTATUS status = open_key(nullptr, key_name, 0x20006, 0, &key);
    if (NT_SUCCESS(status)) {
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, value_name);
        status = ZwSetValueKey(key, &name, 0, type, data, size);
        if (NT_SUCCESS(status))
            status = add_allow_event(TRUE, key_name, value_name);
    }
    if (key)
        ZwClose(key);
    return status;
}

/* a value of one type, read whole. the key is opened without following links. */
static NTSTATUS get_reg_value(PCWSTR key_name, PCWSTR value_name, ULONG type, PUNICODE_STRING out)
{
    HANDLE key = nullptr;
    ULONG *info = nullptr;
    NTSTATUS status = open_key(nullptr, key_name, 0x20019, OBJ_DONT_REPARSE_, &key);
    if (NT_SUCCESS(status)) {
        UNICODE_STRING name;
        ULONG length = 0;
        RtlInitUnicodeString(&name, value_name);
        status = ZwQueryValueKey(key, &name, KEY_VALUE_PARTIAL, nullptr, 0, &length);
        if (status == STATUS_BUFFER_TOO_SMALL) {
            if (!length) {
                status = STATUS_OBJECT_NAME_NOT_FOUND;
            } else if (!(info = ExAllocatePool2(POOL_FLAG_PAGED, length, IMC_TAG))) {
                status = STATUS_INSUFFICIENT_RESOURCES;
            } else {
                status = ZwQueryValueKey(key, &name, KEY_VALUE_PARTIAL, info, length, &length);
                if (NT_SUCCESS(status) && info[1] != type)
                    status = STATUS_OBJECT_TYPE_MISMATCH_;
                if (NT_SUCCESS(status)) {
                    out->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, info[2], IMC_TAG);
                    if (!out->Buffer) {
                        status = STATUS_INSUFFICIENT_RESOURCES;
                    } else {
                        out->Length = (USHORT)info[2];
                        memcpy(out->Buffer, &info[3], info[2]);
                    }
                }
            }
        }
    }
    if (info)
        ExFreePoolWithTag(info, IMC_TAG);
    if (key)
        ZwClose(key);
    return status;
}

static BOOLEAN has_any(PCWSTR text, ULONG count, PCWSTR set)
{
    for (ULONG i = 0; i < count && text[i]; i++)
        if (wcschr(set, text[i]))
            return TRUE;
    return FALSE;
}

/* a terminated name of one to fifteen printable characters, none of those a computer name may not have. */
static NTSTATUS validate_computer_name(PCUNICODE_STRING name)
{
    ULONG bytes = name->Length;
    if (bytes < 4 || (bytes & 1))
        return STATUS_INVALID_PARAMETER;
    ULONG count = bytes / 2 - 1;
    PCWSTR text = name->Buffer;
    if (text[count] || count > 15)
        return STATUS_INVALID_PARAMETER;
    for (ULONG i = 0; i < count; i++)
        if (text[i] < 33 || text[i] > 126)
            return STATUS_INVALID_PARAMETER;
    return has_any(text, count, L"\"/\\[]:|<>+=;,?") ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
}

/* one paging file: ?:\pagefile.sys or a drive letter, alone or followed by two numbers. */
static NTSTATUS validate_paging_files(PCUNICODE_STRING value)
{
    ULONG bytes = value->Length;
    if (bytes < 4 || (bytes & 1) || bytes / 2 < 17 || bytes / 2 > 39)
        return STATUS_INVALID_PARAMETER;
    ULONG count = bytes / 2 - 2;
    PCWSTR text = value->Buffer;
    if (text[count] || text[count + 1])
        return STATUS_INVALID_PARAMETER;
    WCHAR drive = text[0];
    if (drive != L'?' && !(drive >= L'A' && drive <= L'Z') && !(drive >= L'a' && drive <= L'z'))
        return STATUS_INVALID_PARAMETER;
    if (_wcsnicmp(text + 1, L":\\pagefile.sys", 14))
        return STATUS_INVALID_PARAMETER;
    if (text[15] != L' ')
        return !text[15] && count == 15 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
    BOOLEAN second = FALSE;
    for (ULONG i = 16; i < count; i++) {
        if (text[i] == L' ') {
            if (second || i + 1 == count)
                return STATUS_INVALID_PARAMETER;
            second = TRUE;
        } else if (text[i] < L'0' || text[i] > L'9') {
            return STATUS_INVALID_PARAMETER;
        }
    }
    return second && count > 16 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS set_computer_name_values(PCUNICODE_STRING name)
{
    ULONG one = 1;
    NTSTATUS status = set_reg_value(CONTROL_SET L"Control\\ComputerName\\ComputerName", L"ComputerName", REG_SZ_,
                                    name->Buffer, name->Length);
    if (NT_SUCCESS(status))
        status = set_reg_value(CONTROL_SET L"Services\\TcpIp\\Parameters", L"HostName", REG_SZ_, name->Buffer,
                               name->Length);
    if (NT_SUCCESS(status))
        status = set_reg_value(CONTROL_SET L"Services\\TcpIp\\Parameters", L"NV HostName", REG_SZ_, name->Buffer,
                               name->Length);
    if (NT_SUCCESS(status))
        status = set_reg_value(MACHINE L"System\\Setup\\DJOIN", L"IMCComputerNameSet", REG_DWORD_, &one, sizeof(one));
    if (NT_SUCCESS(status))
        status = set_reg_value(MACHINE L"System\\Setup\\DJOIN", L"MarkUnattendSetComputerName", REG_DWORD_, &one,
                               sizeof(one));
    return status;
}

/*
 * ImpProcessImc: an isolated guest does not trust the host with its whole configuration. only the computer name
 * and the paging files are taken from the hive, each after validation, and the policy of new disks is set.
 */
static NTSTATUS process_isolated_configuration(void)
{
    static const WCHAR name_key[] = IMC_HIVE_KEY L"\\System\\ControlSet001\\Control\\ComputerName\\ComputerName";
    static const WCHAR paging_key[] = IMC_HIVE_KEY L"\\System\\ControlSet001\\Control\\Session Manager\\Memory Management";
    UNICODE_STRING name = {0}, paging = {0};
    BOOLEAN have_name = FALSE, have_paging = FALSE;
    NTSTATUS status = get_reg_value(name_key, L"ComputerName", REG_SZ_, &name);
    if (NT_SUCCESS(status) ? !NT_SUCCESS(validate_computer_name(&name)) : status != STATUS_OBJECT_NAME_NOT_FOUND) {
        status = add_allow_event(FALSE, name_key, L"ComputerName");
        goto done;
    }
    have_name = NT_SUCCESS(status);
    status = get_reg_value(paging_key, L"PagingFiles", REG_MULTI_SZ_, &paging);
    if (NT_SUCCESS(status) ? !NT_SUCCESS(validate_paging_files(&paging)) : status != STATUS_OBJECT_NAME_NOT_FOUND) {
        status = add_allow_event(FALSE, paging_key, L"PagingFiles");
        goto done;
    }
    have_paging = NT_SUCCESS(status);
    status = STATUS_SUCCESS;
    if (have_name)
        status = set_computer_name_values(&name);
    if (NT_SUCCESS(status) && have_paging)
        status = set_reg_value(CONTROL_SET L"Control\\Session Manager\\Memory Management", L"PagingFiles",
                               REG_MULTI_SZ_, paging.Buffer, paging.Length);
    if (NT_SUCCESS(status)) {
        ULONG one = 1;
        status = set_reg_value(CONTROL_SET L"Services\\Partmgr\\Parameters", L"SanPolicy", REG_DWORD_, &one,
                               sizeof(one));
    }
done:
    if (name.Buffer)
        ExFreePoolWithTag(name.Buffer, IMC_TAG);
    if (paging.Buffer)
        ExFreePoolWithTag(paging.Buffer, IMC_TAG);
    return status;
}

/* ------------------------------------------------------------------ policies and the hive */

/*
 * each hive has a key of its name under the key of the initial configuration, with two dwords: bit 0 of
 * ErrorControlPolicy of the first entry makes loader errors fatal, bit 2 of the others their own errors, and
 * ApplicationPolicy 1 has the hive applied.
 */
static void establish_policies(HANDLE configuration_key)
{
    for (IMC_HIVE *hive = g_hives; hive->FullName; hive++) {
        HANDLE key = nullptr;
        if (!NT_SUCCESS(open_key(configuration_key, hive->Name, 0x20019, 0, &key)) || !key)
            continue;
        ULONG value;
        if (NT_SUCCESS(read_dword(key, L"ErrorControlPolicy", &value)))
            hive->ErrorControlPolicy = value;
        if (NT_SUCCESS(read_dword(key, L"ApplicationPolicy", &value)))
            hive->ApplicationPolicy = value;
        ZwClose(key);
    }
    for (IMC_HIVE *hive = g_hives; hive->FullName; hive++) {
        if (hive == g_hives) {
            g_loader_errors_fatal = hive->ErrorControlPolicy & 1;
            continue;
        }
        hive->FatalErrors = (hive->ErrorControlPolicy & 4) != 0;
        if ((hive->ApplicationPolicy & 3) == 1)
            hive->Apply = TRUE;
    }
}

/* the value keeps the hive when it is not zero and is a dword or four bytes of any type, as windows reads it. */
static BOOLEAN keep_hive_loaded(HANDLE key)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"KeepImcHiveLoaded");
    ULONG length = 0, returned = 0;
    NTSTATUS status = ZwQueryValueKey(key, &name, KEY_VALUE_PARTIAL, nullptr, 0, &length);
    if ((status != STATUS_BUFFER_OVERFLOW && status != STATUS_BUFFER_TOO_SMALL) || length < 4 * sizeof(ULONG))
        return FALSE;
    ULONG *info = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, IMC_TAG);
    if (!info)
        return FALSE;
    status = ZwQueryValueKey(key, &name, KEY_VALUE_PARTIAL, info, length, &returned);
    BOOLEAN keep = ((NT_SUCCESS(status) && info[1] == REG_DWORD_) || info[2] == sizeof(ULONG)) && info[3];
    ExFreePoolWithTag(info, IMC_TAG);
    return keep;
}

/* the configuration hive is unloaded once done, unless KeepImcHiveLoaded says to keep it. */
static void unload_configuration_hive(void)
{
    if (g_hive_unloaded)
        return;
    HANDLE key = nullptr;
    BOOLEAN keep = NT_SUCCESS(open_key(nullptr, MACHINE L"SYSTEM\\CURRENTCONTROLSET\\CONTROL\\INITIALMACHINECONFIG",
                                       0x20019, 0, &key)) &&
                   keep_hive_loaded(key);
    if (key)
        ZwClose(key);
    if (keep)
        return;
    UNICODE_STRING name = RTL_CONSTANT_STRING(IMC_HIVE_KEY);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    if (NT_SUCCESS(ZwUnloadKey(&oa)))
        g_hive_unloaded = TRUE;
}

/*
 * CmSetInitMachineConfig of cmimcext 26300, called once the system hive is there. the loader may have loaded a
 * hive at \REGISTRY\MACHINE\INITIALMACHINECONFIG. its Sequence value is compared with the one the system hive
 * keeps under CurrentControlSet\Control\InitialMachineConfig: a new sequence, or ForceImcUpdate in the hive, has
 * its SYSTEM key laid over the system hive, and the sequence is written back. errors are kept for the bugcheck
 * the completion raises when the policy says they are fatal.
 */
NTSTATUS NTAPI CmSetInitMachineConfig(PVOID loader_block)
{
    ULONG isolation = isolation_type();
    HANDLE system = nullptr, configuration_key = nullptr, hive = nullptr;
    IMC_HIVE *system_hive = &g_hives[1];
    PUCHAR extension = loader_block ? *(PUCHAR *)((PUCHAR)loader_block + LOADER_EXTENSION) : nullptr;
    BOOLEAN loader_error = extension && *(ULONG *)(extension + EXTENSION_IMC_ERROR);
    NTSTATUS status;
    g_perform = TRUE;
    if (!NT_SUCCESS(open_key(nullptr, system_hive->FullName, 0x2001F, 0, &system))) {
        status = STATUS_REGISTRY_CORRUPT_;
        if (!loader_error)
            record_error(status, 1, 0);
        g_perform = FALSE;
        goto failed;
    }
    status = open_key(system, L"CURRENTCONTROLSET\\CONTROL\\INITIALMACHINECONFIG", 0x2001F, 0, &configuration_key);
    if (NT_SUCCESS(status) && configuration_key) {
        establish_policies(configuration_key);
        g_init_errors_fatal = system_hive->FatalErrors;
    } else {
        status = STATUS_SUCCESS;
        g_perform = FALSE;
    }
    if (loader_error) {
        status = *(NTSTATUS *)(extension + EXTENSION_IMC_STATUS);
        record_error(status, *(ULONG_PTR *)(extension + EXTENSION_IMC_CODEPOINT),
                     *(ULONG_PTR *)(extension + EXTENSION_IMC_PARAMETER));
        g_bugcheck_phase = PHASE_LOADER;
        g_perform = FALSE;
    }
    if (!g_perform) {
        if (NT_SUCCESS(status))
            goto done;
        goto failed;
    }
    g_perform = FALSE;
    if (isolation) {
        /* an isolated guest processes the hive once: ProcessImc is cleared before anything is taken. */
        ULONG process = 0;
        status = read_dword(configuration_key, L"ProcessImc", &process);
        if (status == STATUS_OBJECT_NAME_NOT_FOUND || (NT_SUCCESS(status) && !process)) {
            status = STATUS_SUCCESS;
            g_hive_unloaded = TRUE;
            goto done;
        }
        if (NT_SUCCESS(status))
            status = write_dword(configuration_key, L"ProcessImc", 0);
        if (!NT_SUCCESS(status))
            goto failed;
    }
    if (!NT_SUCCESS(open_key(nullptr, IMC_HIVE_KEY, 0x20019, 0, &hive)) || !hive) {
        g_hive_unloaded = TRUE;
        status = STATUS_SUCCESS;
        goto done;
    }
    ULONG applied = 0, sequence = 0, force = 0;
    if (!NT_SUCCESS(read_dword(configuration_key, L"Sequence", &applied))) {
        status = STATUS_SUCCESS;
        g_bugcheck_code = 0;
        goto done;
    }
    status = read_dword(hive, L"Sequence", &sequence);
    if (!NT_SUCCESS(status)) {
        record_error(status, 2, 0);
        goto failed;
    }
    if (sequence == applied) {
        status = read_dword(hive, L"ForceImcUpdate", &force);
        if (status == STATUS_OBJECT_NAME_NOT_FOUND) {
            status = STATUS_SUCCESS;
            force = 0;
        } else if (!NT_SUCCESS(status)) {
            goto failed;
        }
        if (!force)
            goto done;
    }
    g_perform = TRUE;
    if (system_hive->Apply) {
        status = isolation ? process_isolated_configuration()
                           : apply_machine_configuration(system, hive, system_hive->Name);
        system_hive->Applied = TRUE;
        if (!NT_SUCCESS(status)) {
            record_error(status, 3, 0);
            goto failed;
        }
    }
    status = write_dword(configuration_key, L"Sequence", sequence);
    if (NT_SUCCESS(status))
        goto done;
    record_error(status, 4, 0);
failed:
    system_hive->Failed = TRUE;
done:
    free_buffers();
    if (system)
        ZwClose(system);
    if (configuration_key)
        ZwClose(configuration_key);
    if (hive)
        ZwClose(hive);
    return status;
}

/*
 * called when the registry is whole. an error the policy makes fatal stops the system here with
 * CONFIG_INITIALIZATION_FAILED, after the automatic restart is turned off so the stop stays on screen. the
 * events windows logs for the values set and refused have no provider here, the list is only let go.
 */
void NTAPI CmCompleteInitMachineConfig(PULONG auto_reboot)
{
    if (g_bugcheck_code) {
        g_hives[g_bugcheck_phase == PHASE_LOADER ? 0 : 1].Failed = TRUE;
        if ((g_bugcheck_phase == PHASE_LOADER && g_loader_errors_fatal) ||
            (g_bugcheck_phase == PHASE_INIT && g_init_errors_fatal)) {
            if (auto_reboot)
                *auto_reboot = 0;
            KeBugCheckEx(g_bugcheck_code, g_bugcheck_phase, g_bugcheck_codepoint, g_bugcheck_status,
                         g_bugcheck_parameter);
        }
    }
    /* a hive past the first two that was to be applied and was not keeps the configuration loaded. */
    BOOLEAN pending = FALSE;
    for (ULONG i = 2; g_hives[i].FullName; i++)
        if (g_hives[i].Apply && !g_hives[i].Applied)
            pending = TRUE;
    if (!pending)
        unload_configuration_hive();
    while (!IsListEmpty(&g_allow_events)) {
        ALLOW_EVENT *event = CONTAINING_RECORD(RemoveHeadList(&g_allow_events), ALLOW_EVENT, Link);
        ExFreePoolWithTag(event->Key.Buffer, IMC_TAG);
        ExFreePoolWithTag(event->Value.Buffer, IMC_TAG);
        ExFreePoolWithTag(event, IMC_TAG);
    }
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
