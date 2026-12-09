#include "system.h"

#define QUERY_TAG KI_TAG('R', 'q', 'r', 'v')
#define NAME_BUFFER_SIZE 0x20C
#define STATUS_TOO_LATE ((NTSTATUS)0xC0000189L)
#define FAST_FAIL_UNSAFE_REGISTRY_ACCESS 9
#define KEY_TRUST_INFORMATION 8
#define KEY_READ_ACCESS 0x20019
#define KERNEL_NAME (OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE)

static const PCWSTR g_registry_paths[RTL_REGISTRY_MAXIMUM] = {
    nullptr,
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services",
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control",
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion",
    L"\\Registry\\Machine\\Hardware\\DeviceMap",
    L"\\Registry\\User\\.Default",
};

static BOOLEAN is_string(ULONG type)
{
    return type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ;
}

/* a handle the caller passed is used as is and never closed; the other roots name a key opened or created here. */
static NTSTATUS get_registry_handle(ULONG relative_to, PCWSTR path, BOOLEAN create, PHANDLE key)
{
    if (relative_to & RTL_REGISTRY_HANDLE) {
        *key = (HANDLE)path;
        return STATUS_SUCCESS;
    }
    ULONG root = relative_to & ~RTL_REGISTRY_OPTIONAL;
    if (root >= RTL_REGISTRY_MAXIMUM)
        return STATUS_INVALID_PARAMETER;
    UNICODE_STRING name = {0, NAME_BUFFER_SIZE, ExAllocatePool2(POOL_FLAG_PAGED, NAME_BUFFER_SIZE, KI_TAG('N', 't', 'F', 'n'))};
    if (!name.Buffer)
        return STATUS_NO_MEMORY;
    NTSTATUS status = STATUS_SUCCESS;
    if (root != RTL_REGISTRY_ABSOLUTE) {
        UNICODE_STRING user = {};
        if (root == RTL_REGISTRY_USER && NT_SUCCESS(RtlFormatCurrentUserKeyPath(&user))) {
            status = RtlAppendUnicodeStringToString(&name, &user);
            RtlFreeUnicodeString(&user);
        } else {
            status = RtlAppendUnicodeToString(&name, g_registry_paths[root]);
        }
        if (NT_SUCCESS(status))
            status = RtlAppendUnicodeToString(&name, L"\\");
    }
    if (NT_SUCCESS(status))
        status = RtlAppendUnicodeToString(&name, path);
    if (NT_SUCCESS(status)) {
        OBJECT_ATTRIBUTES attributes;
        InitializeObjectAttributes(&attributes, &name, KERNEL_NAME, nullptr, nullptr);
        status = create ? ZwCreateKey(key, GENERIC_WRITE, &attributes, 0, nullptr, 0, nullptr)
                        : ZwOpenKey(key, GENERIC_READ | MAXIMUM_ALLOWED, &attributes);
    }
    ExFreePool(name.Buffer);
    return status;
}

/* the Ex form refuses a direct read without a type check from a key that is not trusted. */
static NTSTATUS validate_key_trust(HANDLE key, ULONG flags)
{
    if (flags & RTL_QUERY_REGISTRY_TYPECHECK)
        return STATUS_SUCCESS;
    ULONG trust = 0, returned = 0;
    NTSTATUS status = ZwQueryKey(key, KEY_TRUST_INFORMATION, &trust, sizeof(trust), &returned);
    if (NT_SUCCESS(status) ? (trust & 1) != 0 : status == STATUS_TOO_LATE)
        return NT_SUCCESS(status) ? STATUS_SUCCESS : status;
    __fastfail(FAST_FAIL_UNSAFE_REGISTRY_ACCESS);
}

/*
 * a direct entry stores a string as a UNICODE_STRING, allocating its buffer when it has none. other data up to four
 * bytes goes to the context as is; longer data goes after a ULONG size and type when the first ULONG is positive,
 * or as is into a buffer of minus that many bytes when it is negative.
 */
static NTSTATUS query_direct(ULONG type, PVOID data, ULONG size, PVOID context)
{
    if (!is_string(type)) {
        if (size <= sizeof(ULONG)) {
            if (context != data && size)
                memmove(context, data, size);
            return STATUS_SUCCESS;
        }
        LONG room = *(PLONG)context;
        if (room >= 0) {
            if ((ULONG)room < (ULONG64)size + 2 * sizeof(ULONG))
                return STATUS_BUFFER_TOO_SMALL;
            ((PULONG)context)[0] = size;
            ((PULONG)context)[1] = type;
            memmove((PULONG)context + 2, data, size);
        } else {
            if ((ULONG)-room < size)
                return STATUS_BUFFER_TOO_SMALL;
            memmove(context, data, size);
        }
        return STATUS_SUCCESS;
    }
    PUNICODE_STRING string = context;
    USHORT bytes = size > 0xFFFE ? 0xFFFE : (USHORT)size;
    if (string->Buffer) {
        if (bytes > string->MaximumLength)
            return STATUS_BUFFER_TOO_SMALL;
    } else {
        string->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, bytes, SYSTEM_STRING_TAG);
        if (!string->Buffer)
            return STATUS_NO_MEMORY;
        string->MaximumLength = bytes;
    }
    memmove(string->Buffer, data, bytes);
    string->Length = bytes - sizeof(WCHAR);
    return STATUS_SUCCESS;
}

static NTSTATUS deliver(HANDLE key, PRTL_QUERY_REGISTRY_TABLE table, PWSTR name, ULONG type, PVOID data, ULONG size,
                        PVOID context, BOOLEAN ex)
{
    NTSTATUS status;
    if (table->Flags & RTL_QUERY_REGISTRY_DIRECT) {
        if (ex && !NT_SUCCESS(status = validate_key_trust(key, table->Flags)))
            return status;
        return query_direct(type, data, size, table->EntryContext);
    }
    return table->QueryRoutine(name, type, data, size, context, table->EntryContext);
}

/*
 * hands one value, or the default of the entry when the value is missing, to the entry. *length is the room of the
 * buffer in and, on STATUS_BUFFER_TOO_SMALL, the room needed out: the name is copied after the data with its nul.
 * a routine answering STATUS_BUFFER_TOO_SMALL is taken as success. the kernel has no environment, so a REG_EXPAND_SZ
 * holding a % is refused unless the entry says NOEXPAND.
 */
static NTSTATUS call_query_routine(HANDLE key, PRTL_QUERY_REGISTRY_TABLE table, PKEY_VALUE_FULL_INFORMATION info,
                                   PULONG length, PVOID context, BOOLEAN ex)
{
    LONG room = (LONG)*length;
    *length = 0;
    ULONG type = (UCHAR)table->DefaultType;
    PWSTR name;
    PVOID data;
    ULONG size;
    if (info->Type != REG_NONE && info->DataOffset != (ULONG)-1 && (info->DataLength || info->Type != type)) {
        if (table->Flags & RTL_QUERY_REGISTRY_DIRECT) {
            name = table->Name;
        } else {
            ULONG end = info->DataLength ? info->DataOffset + info->DataLength
                                         : info->NameLength + (ULONG)offsetof(KEY_VALUE_FULL_INFORMATION, Name);
            name = (PWSTR)(((ULONG_PTR)info + end + 7) & ~(ULONG_PTR)7);
            ULONG name_size = info->NameLength + sizeof(WCHAR);
            if (name_size < sizeof(WCHAR))
                return STATUS_DATA_OVERRUN;
            if ((LONG)((ULONG_PTR)info + room - (ULONG_PTR)name) < (LONG)name_size) {
                *length = name_size + (ULONG)((PUCHAR)name - (PUCHAR)info);
                return STATUS_BUFFER_TOO_SMALL;
            }
            memmove(name, info->Name, info->NameLength);
            name[info->NameLength / sizeof(WCHAR)] = 0;
        }
        type = info->Type;
        data = (PUCHAR)info + info->DataOffset;
        size = info->DataLength;
    } else {
        if (type == REG_NONE)
            return table->Flags & RTL_QUERY_REGISTRY_REQUIRED ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
        name = table->Name;
        data = table->DefaultData;
        size = table->DefaultLength;
        if (!size && is_string(type)) {
            if (!data)
                return STATUS_DATA_OVERRUN;
            PCWSTR p = data;
            if (type == REG_MULTI_SZ) {
                if (*p)
                    do
                        p += wcslen(p) + 1;
                    while (*p);
                size = (ULONG)((PUCHAR)p - (PUCHAR)data) + sizeof(WCHAR);
            } else {
                size = (ULONG)(wcslen(p) + 1) * sizeof(WCHAR);
            }
        }
    }

    ULONG flags = table->Flags;
    if (flags & RTL_QUERY_REGISTRY_DIRECT) {
        if (!(flags & RTL_QUERY_REGISTRY_TYPECHECK)) {
            if ((flags & RTL_QUERY_REGISTRY_NOSTRING) && is_string(type))
                return flags & RTL_QUERY_REGISTRY_REQUIRED ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
        } else if (table->DefaultType >> RTL_QUERY_REGISTRY_TYPECHECK_SHIFT != type) {
            return STATUS_OBJECT_TYPE_MISMATCH;
        }
    }
    if (!(flags & RTL_QUERY_REGISTRY_NOEXPAND)) {
        if (type == REG_MULTI_SZ) {
            /* each string goes on its own as REG_SZ; direct entries fill an array of UNICODE_STRING. */
            NTSTATUS status = STATUS_SUCCESS;
            PWCHAR start = data, p = data, end = (PWCHAR)((PUCHAR)data + ((LONG64)size - 4));
            while (p < end) {
                while (*p++)
                    ;
                status = deliver(key, table, name, REG_SZ, start, (ULONG)((PUCHAR)p - (PUCHAR)start), context, ex);
                if (flags & RTL_QUERY_REGISTRY_DIRECT)
                    table->EntryContext = (PUNICODE_STRING)table->EntryContext + 1;
                if (status == STATUS_BUFFER_TOO_SMALL)
                    status = STATUS_SUCCESS;
                if (!NT_SUCCESS(status))
                    break;
                start = p;
            }
            return status;
        }
        if (type == REG_EXPAND_SZ && size - sizeof(WCHAR) <= 0xFFFA && !(size & 1)) {
            PCWSTR p = data;
            for (ULONG i = 0; i < (size - sizeof(WCHAR)) / sizeof(WCHAR); i++)
                if (p[i] == L'%')
                    return STATUS_INVALID_PARAMETER;
        }
    }
    NTSTATUS status = deliver(key, table, name, type, data, size, context, ex);
    return status == STATUS_BUFFER_TOO_SMALL ? STATUS_SUCCESS : status;
}

static PKEY_VALUE_FULL_INFORMATION grow(PKEY_VALUE_FULL_INFORMATION info, ULONG needed, PULONG room)
{
    if (info)
        ExFreePoolWithTag(info, 0);
    info = ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)needed + 10, QUERY_TAG);
    if (info) {
        info->DataOffset = 0;
        *room = needed + 8;
    }
    return info;
}

/* the values of one key, enumerated for an entry with no name or a subkey entry. */
static NTSTATUS enumerate_values(HANDLE key, PRTL_QUERY_REGISTRY_TABLE table, PKEY_VALUE_FULL_INFORMATION *buffer,
                                 PULONG room, PVOID context, BOOLEAN ex)
{
    ULONG retries = 0;
    for (ULONG i = 0;; i++) {
        ULONG returned = 0;
        NTSTATUS status = ZwEnumerateValueKey(key, i, KeyValueFullInformation, *buffer, *room, &returned);
        if (status == STATUS_NO_MORE_ENTRIES)
            return !i && (table->Flags & RTL_QUERY_REGISTRY_REQUIRED) ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
        if (status != STATUS_BUFFER_OVERFLOW) {
            if (NT_SUCCESS(status)) {
                returned = *room;
                status = call_query_routine(key, table, *buffer, &returned, context, ex);
            }
            if (status != STATUS_BUFFER_TOO_SMALL) {
                if (!NT_SUCCESS(status))
                    return status;
                retries = 0;
                if (table->Flags & RTL_QUERY_REGISTRY_DELETE) {
                    PKEY_VALUE_FULL_INFORMATION info = *buffer;
                    UNICODE_STRING name = {(USHORT)info->NameLength, (USHORT)info->NameLength, info->Name};
                    if (NT_SUCCESS(ZwDeleteValueKey(key, &name)))
                        i--;
                }
                continue;
            }
        }
        *buffer = grow(*buffer, returned, room);
        if (!*buffer)
            return STATUS_NO_MEMORY;
        i--;
        if (retries++ > 4)
            return STATUS_SUCCESS;
    }
}

static NTSTATUS query_values(ULONG relative_to, PCWSTR path, PRTL_QUERY_REGISTRY_TABLE table, PVOID context,
                             BOOLEAN ex)
{
    HANDLE root = nullptr;
    NTSTATUS status = get_registry_handle(relative_to, path, FALSE, &root);
    if (!NT_SUCCESS(status))
        return status;
    BOOLEAN borrowed = (relative_to & RTL_REGISTRY_HANDLE) != 0;
    ULONG room = 0x86;
    PKEY_VALUE_FULL_INFORMATION info = ExAllocatePool2(POOL_FLAG_PAGED, 0x88, QUERY_TAG);
    if (!info) {
        if (!borrowed)
            ZwClose(root);
        return STATUS_NO_MEMORY;
    }
    info->DataOffset = 0;
    HANDLE key = root;
    ULONG retries = 0;
    for (;; table++) {
        ULONG flags = table->Flags;
        if (!table->QueryRoutine && !(flags & (RTL_QUERY_REGISTRY_SUBKEY | RTL_QUERY_REGISTRY_DIRECT)))
            break;
        if ((flags & RTL_QUERY_REGISTRY_DIRECT) &&
            (!table->Name || (flags & RTL_QUERY_REGISTRY_SUBKEY) || table->QueryRoutine)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if ((flags & (RTL_QUERY_REGISTRY_SUBKEY | RTL_QUERY_REGISTRY_TOPKEY)) && key != root) {
            ZwClose(key);
            key = root;
        }
        if (flags & RTL_QUERY_REGISTRY_SUBKEY) {
            if (!table->Name) {
                status = STATUS_INVALID_PARAMETER;
                break;
            }
            UNICODE_STRING name;
            RtlInitUnicodeString(&name, table->Name);
            OBJECT_ATTRIBUTES attributes;
            InitializeObjectAttributes(&attributes, &name, KERNEL_NAME, root, nullptr);
            HANDLE subkey = nullptr;
            status = ZwOpenKey(&subkey, MAXIMUM_ALLOWED, &attributes);
            key = subkey;
            if (!NT_SUCCESS(status))
                break;
            if (!table->QueryRoutine)
                continue;
            status = enumerate_values(key, table, &info, &room, context, ex);
        } else if (!table->Name) {
            if (flags & RTL_QUERY_REGISTRY_NOVALUE)
                status = table->QueryRoutine(nullptr, REG_NONE, nullptr, 0, context, table->EntryContext);
            else
                status = enumerate_values(key, table, &info, &room, context, ex);
        } else {
            UNICODE_STRING name;
            RtlInitUnicodeString(&name, table->Name);
            for (;;) {
                if (retries++ > 4)
                    goto done;
                ULONG returned = 0;
                status = ZwQueryValueKey(key, &name, KeyValueFullInformation, info, room, &returned);
                if (status != STATUS_BUFFER_OVERFLOW) {
                    if (NT_SUCCESS(status)) {
                        /* the buffer keeps two bytes past its room for the nul that ends the last string. */
                        if (info->Type == REG_MULTI_SZ) {
                            *(PWCHAR)((PUCHAR)info + returned) = 0;
                            info->DataLength += sizeof(WCHAR);
                        }
                    } else if (status == STATUS_OBJECT_NAME_NOT_FOUND) {
                        info->Type = REG_NONE;
                        info->DataLength = 0;
                    }
                    if (NT_SUCCESS(status) || status == STATUS_OBJECT_NAME_NOT_FOUND) {
                        BOOLEAN found = NT_SUCCESS(status);
                        returned = room;
                        status = call_query_routine(key, table, info, &returned, context, ex);
                        if (found && NT_SUCCESS(status) && (flags & RTL_QUERY_REGISTRY_DELETE))
                            ZwDeleteValueKey(key, &name);
                    }
                    if (status != STATUS_BUFFER_TOO_SMALL) {
                        retries = 0;
                        break;
                    }
                }
                info = grow(info, returned, &room);
                if (!info) {
                    status = STATUS_NO_MEMORY;
                    goto done;
                }
                status = STATUS_SUCCESS;
            }
        }
        if (!NT_SUCCESS(status))
            break;
    }
done:
    if (root && !borrowed)
        ZwClose(root);
    if (key && key != root)
        ZwClose(key);
    if (info)
        ExFreePoolWithTag(info, 0);
    return status;
}

NTSTATUS NTAPI RtlQueryRegistryValues(ULONG relative_to, PCWSTR path, PRTL_QUERY_REGISTRY_TABLE table, PVOID context,
                                      PVOID environment)
{
    return query_values(relative_to, path, table, context, FALSE);
}

NTSTATUS NTAPI RtlQueryRegistryValuesEx(ULONG relative_to, PCWSTR path, PRTL_QUERY_REGISTRY_TABLE table,
                                        PVOID context, PVOID environment)
{
    return query_values(relative_to, path, table, context, TRUE);
}

NTSTATUS NTAPI RtlWriteRegistryValue(ULONG relative_to, PCWSTR path, PCWSTR value_name, ULONG value_type,
                                     PVOID value_data, ULONG value_length)
{
    HANDLE key = nullptr;
    NTSTATUS status = get_registry_handle(relative_to, path, TRUE, &key);
    if (!NT_SUCCESS(status))
        return status;
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, value_name);
    status = ZwSetValueKey(key, &name, 0, value_type & 0xFFFFFF, value_data, value_length);
    if (!(relative_to & RTL_REGISTRY_HANDLE))
        ZwClose(key);
    return status;
}

NTSTATUS NTAPI RtlDeleteRegistryValue(ULONG relative_to, PCWSTR path, PCWSTR value_name)
{
    HANDLE key = nullptr;
    NTSTATUS status = get_registry_handle(relative_to, path, TRUE, &key);
    if (!NT_SUCCESS(status))
        return status;
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, value_name);
    status = ZwDeleteValueKey(key, &name);
    if (!(relative_to & RTL_REGISTRY_HANDLE))
        ZwClose(key);
    return status;
}

static NTSTATUS touch_key(ULONG relative_to, PCWSTR path, BOOLEAN create)
{
    HANDLE key = nullptr;
    NTSTATUS status = get_registry_handle(relative_to, path, create, &key);
    if (!NT_SUCCESS(status))
        return status;
    if (!(relative_to & RTL_REGISTRY_HANDLE))
        ZwClose(key);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlCheckRegistryKey(ULONG relative_to, PWSTR path)
{
    return touch_key(relative_to, path, FALSE);
}

NTSTATUS NTAPI RtlCreateRegistryKey(ULONG relative_to, PWSTR path)
{
    return touch_key(relative_to, path, TRUE);
}

/* \REGISTRY\USER\ and the string of the user of the token the thread acts with. */
NTSTATUS NTAPI RtlFormatCurrentUserKeyPath(PUNICODE_STRING path)
{
    union {
        SID_AND_ATTRIBUTES User;
        UCHAR Raw[0x58];
    } token = {};
    ULONG returned = 0;
    NTSTATUS status = SYSTEM_KERNEL_CALL(
        NtQueryInformationToken((HANDLE)(LONG_PTR)-6, RTLP_TOKEN_USER, &token, sizeof(token.Raw), &returned));
    if (!NT_SUCCESS(status))
        return status;
    PSID sid = token.User.Sid;
    if (RtlValidSid(sid) != TRUE)
        return STATUS_INVALID_SID;
    PUCHAR bytes = sid;
    USHORT text = (USHORT)((bytes[2] || bytes[3] ? 36 : 28) + 22 * bytes[1]);
    path->Length = 0;
    path->MaximumLength = text + 34;
    path->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, path->MaximumLength, SYSTEM_STRING_TAG);
    if (!path->Buffer)
        return STATUS_NO_MEMORY;
    RtlAppendUnicodeToString(path, L"\\REGISTRY\\USER\\");
    UNICODE_STRING tail = {0, text, path->Buffer + path->Length / sizeof(WCHAR)};
    status = RtlConvertSidToUnicodeString(&tail, sid, FALSE);
    if (NT_SUCCESS(status))
        path->Length += tail.Length;
    else
        RtlFreeUnicodeString(path);
    return status;
}

NTSTATUS NTAPI RtlOpenCurrentUser(ACCESS_MASK access, PHANDLE key)
{
    UNICODE_STRING name = {};
    OBJECT_ATTRIBUTES attributes;
    NTSTATUS status = RtlFormatCurrentUserKeyPath(&name);
    if (NT_SUCCESS(status)) {
        InitializeObjectAttributes(&attributes, &name, KERNEL_NAME | OBJ_FORCE_ACCESS_CHECK, nullptr, nullptr);
        status = ZwOpenKey(key, access, &attributes);
        RtlFreeUnicodeString(&name);
    }
    if (status != STATUS_OBJECT_NAME_NOT_FOUND)
        return status;
    RtlInitUnicodeString(&name, L"\\Registry\\User\\.Default");
    InitializeObjectAttributes(&attributes, &name, KERNEL_NAME | OBJ_FORCE_ACCESS_CHECK, nullptr, nullptr);
    return ZwOpenKey(key, access, &attributes);
}

/* ------------------------------------------------------------------ state separation */

static BOOLEAN g_no_redirection_map;

/*
 * where a component keeps its state when state separation redirects it: the TargetNtPath, or another value, of the
 * component's key under the redirection map of its kind, a nul ended string. without a map the default path given
 * is the answer.
 */
NTSTATUS NTAPI RtlGetPersistedStateLocation(PCWSTR source_id, PCWSTR custom_value, PCWSTR default_path, ULONG type,
                                            PWCHAR target, ULONG length_in, PULONG length_out)
{
    static const PCWSTR maps[2] = {
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\StateSeparation\\RedirectionMap\\Keys",
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\StateSeparation\\RedirectionMap\\Files",
    };
    if (type > 1)
        return STATUS_INVALID_PARAMETER_3;
    HANDLE map = nullptr, component = nullptr;
    PKEY_VALUE_PARTIAL_INFORMATION info = nullptr;
    NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
    ULONG size = 0;
    if (!g_no_redirection_map) {
        UNICODE_STRING name;
        OBJECT_ATTRIBUTES attributes;
        RtlInitUnicodeString(&name, maps[type]);
        InitializeObjectAttributes(&attributes, &name, KERNEL_NAME, nullptr, nullptr);
        status = ZwOpenKey(&map, KEY_READ_ACCESS, &attributes);
        if (status == STATUS_OBJECT_NAME_NOT_FOUND) {
            g_no_redirection_map = TRUE;
        } else if (!NT_SUCCESS(status)) {
            goto out;
        } else {
            RtlInitUnicodeString(&name, source_id);
            InitializeObjectAttributes(&attributes, &name, KERNEL_NAME, map, nullptr);
            status = ZwOpenKey(&component, KEY_READ_ACCESS, &attributes);
            if (status != STATUS_OBJECT_NAME_NOT_FOUND) {
                if (!NT_SUCCESS(status))
                    goto out;
                RtlInitUnicodeString(&name, custom_value ? custom_value : L"TargetNtPath");
                ULONG length = length_in + 16, returned = 0;
                if (length < length_in) {
                    status = STATUS_INTEGER_OVERFLOW;
                    goto out;
                }
                info = ExAllocatePool2(POOL_FLAG_PAGED, length, KI_TAG('s', 's', 'e', 'p'));
                if (!info) {
                    status = STATUS_NO_MEMORY;
                    goto out;
                }
                status = ZwQueryValueKey(component, &name, KeyValuePartialInformation, info, length, &returned);
                if (!NT_SUCCESS(status) && status != STATUS_BUFFER_OVERFLOW)
                    goto out;
                if (NT_SUCCESS(status) && info->Type != REG_SZ) {
                    status = STATUS_OBJECT_TYPE_MISMATCH;
                    goto out;
                }
                size = info->DataLength;
                PWCHAR text = (PWCHAR)info->Data;
                if (NT_SUCCESS(status) && text[size / sizeof(WCHAR) - 1]) {
                    size += sizeof(WCHAR);
                    if (length_in < size)
                        status = STATUS_BUFFER_OVERFLOW;
                    else
                        text[size / sizeof(WCHAR) - 1] = 0;
                }
                if (length_out)
                    *length_out = size;
                if (NT_SUCCESS(status))
                    memmove(target, text, size);
                goto out;
            }
        }
    }
    if (default_path) {
        ULONG chars = (ULONG)wcslen(default_path) + 1;
        size = chars * sizeof(WCHAR);
        if (size < chars) {
            status = STATUS_INTEGER_OVERFLOW;
            goto out;
        }
        status = length_in < size ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
        if (length_out)
            *length_out = size;
        if (size <= length_in)
            memmove(target, default_path, size);
    }
out:
    if (map)
        ZwClose(map);
    if (component)
        ZwClose(component);
    if (info)
        ExFreePoolWithTag(info, 0);
    return status;
}

/* read once, as the kernel's control vector reads Control\StateSeparation\Policy at boot. */
BOOLEAN NTAPI RtlIsStateSeparationEnabled(void)
{
    static LONG state;
    LONG now = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (!now) {
        ULONG type = 0, value = 0, length = sizeof(value);
        BOOLEAN on = NT_SUCCESS(CmQueryValue(L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\StateSeparation\\Policy",
                                             L"Enabled", &type, &value, &length)) &&
                     length == sizeof(value) && value;
        now = on ? 2 : 1;
        __atomic_store_n(&state, now, __ATOMIC_RELEASE);
    }
    return now == 2;
}

/* ------------------------------------------------------------------ time zone */

typedef struct _RTL_DYNAMIC_TIME_ZONE_INFORMATION {
    LONG Bias;
    WCHAR StandardName[32];
    TIME_FIELDS StandardStart;
    LONG StandardBias;
    WCHAR DaylightName[32];
    TIME_FIELDS DaylightStart;
    LONG DaylightBias;
    WCHAR TimeZoneKeyName[128];
    BOOLEAN DynamicDaylightTimeDisabled;
} RTL_DYNAMIC_TIME_ZONE_INFORMATION, *PRTL_DYNAMIC_TIME_ZONE_INFORMATION;
MIME_STATIC_ASSERT(offsetof(RTL_DYNAMIC_TIME_ZONE_INFORMATION, TimeZoneKeyName) == 0xAC, "RTL_TIME_ZONE_INFORMATION");
MIME_STATIC_ASSERT(sizeof(RTL_DYNAMIC_TIME_ZONE_INFORMATION) == 0x1B0, "RTL_DYNAMIC_TIME_ZONE_INFORMATION");

#define TIME_ZONE_SIZE 0xAC
#define DYNAMIC_TIME_ZONE_SIZE 0x1B0

static LONG g_time_zone_redirected;

/* the zone key, where state separation moves it or Control\TimeZoneInformation. */
static NTSTATUS time_zone_key(BOOLEAN create, PHANDLE key)
{
    if (__atomic_load_n(&g_time_zone_redirected, __ATOMIC_RELAXED) != 2) {
        WCHAR path[0x104];
        ULONG length = 0;
        NTSTATUS status = RtlGetPersistedStateLocation(L"TimeZoneInformationSettings", L"TargetNtPath", nullptr, 0,
                                                       path, sizeof(path), &length);
        if (NT_SUCCESS(status)) {
            __atomic_store_n(&g_time_zone_redirected, 1, __ATOMIC_RELAXED);
            status = get_registry_handle(RTL_REGISTRY_ABSOLUTE, path, create, key);
            if (status != STATUS_OBJECT_NAME_NOT_FOUND)
                return status;
        } else if (status == STATUS_OBJECT_NAME_NOT_FOUND) {
            __atomic_store_n(&g_time_zone_redirected, 2, __ATOMIC_RELAXED);
        } else {
            return status;
        }
    }
    return get_registry_handle(RTL_REGISTRY_CONTROL, L"TimeZoneInformation", create, key);
}

static NTSTATUS NTAPI time_zone_key_name(PWSTR name, ULONG type, PVOID data, ULONG length, PVOID context,
                                         PVOID entry_context)
{
    PUNICODE_STRING out = entry_context;
    SIZE_T chars = wcsnlen(data, length / sizeof(WCHAR));
    if (chars * sizeof(WCHAR) + sizeof(WCHAR) > out->MaximumLength)
        chars = out->MaximumLength / sizeof(WCHAR) - 1;
    memmove(out->Buffer, data, chars * sizeof(WCHAR));
    out->Buffer[chars] = 0;
    out->Length = (USHORT)(chars * sizeof(WCHAR));
    return STATUS_SUCCESS;
}

static NTSTATUS query_time_zone(PRTL_DYNAMIC_TIME_ZONE_INFORMATION zone, ULONG size)
{
    HANDLE key = nullptr;
    NTSTATUS status = time_zone_key(FALSE, &key);
    if (!NT_SUCCESS(status))
        return status;
    memset(zone, 0, size);
    UNICODE_STRING standard = {0, sizeof(zone->StandardName), zone->StandardName};
    UNICODE_STRING daylight = {0, sizeof(zone->DaylightName), zone->DaylightName};
    UNICODE_STRING key_name = {0, sizeof(zone->TimeZoneKeyName), zone->TimeZoneKeyName};
    ULONG disabled = 0;
    /* a negative first ULONG makes a direct entry copy that many bytes as they are. */
    *(PLONG)&zone->StandardStart = -(LONG)sizeof(TIME_FIELDS);
    *(PLONG)&zone->DaylightStart = -(LONG)sizeof(TIME_FIELDS);
    const ULONG direct = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    RTL_QUERY_REGISTRY_TABLE table[10] = {
        {nullptr, direct, L"Bias", &zone->Bias, REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
        {nullptr, direct, L"StandardName", &standard, REG_SZ << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
        {nullptr, direct, L"StandardBias", &zone->StandardBias, REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
        {nullptr, direct, L"StandardStart", &zone->StandardStart, REG_BINARY << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
        {nullptr, direct, L"DaylightName", &daylight, REG_SZ << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
        {nullptr, direct, L"DaylightBias", &zone->DaylightBias, REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
        {nullptr, direct, L"DaylightStart", &zone->DaylightStart, REG_BINARY << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
    };
    if (size >= DYNAMIC_TIME_ZONE_SIZE) {
        table[7] = (RTL_QUERY_REGISTRY_TABLE){time_zone_key_name, 0, L"TimeZoneKeyName", &key_name};
        table[8] = (RTL_QUERY_REGISTRY_TABLE){nullptr, direct, L"DynamicDaylightTimeDisabled", &disabled,
                                              REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT};
    }
    status = query_values(RTL_REGISTRY_HANDLE, (PCWSTR)key, table, nullptr, TRUE);
    if (NT_SUCCESS(status) && size >= DYNAMIC_TIME_ZONE_SIZE)
        zone->DynamicDaylightTimeDisabled = disabled != 0;
    ZwClose(key);
    return status;
}

NTSTATUS NTAPI RtlQueryTimeZoneInformation(PVOID zone)
{
    return query_time_zone(zone, TIME_ZONE_SIZE);
}

NTSTATUS NTAPI RtlQueryDynamicTimeZoneInformation(PVOID zone)
{
    return query_time_zone(zone, DYNAMIC_TIME_ZONE_SIZE);
}

/*
 * writes the zone's values; the kernel reads them when the clock changes period or the zone is set through
 * NtSetSystemInformation. the short form, or a failed write, leaves an empty key name.
 */
static NTSTATUS set_time_zone(PRTL_DYNAMIC_TIME_ZONE_INFORMATION zone, ULONG size)
{
    SIZE_T standard = wcsnlen(zone->StandardName, 32), daylight = wcsnlen(zone->DaylightName, 32), name = 0;
    if (standard >= 32 || daylight >= 32)
        return STATUS_INVALID_PARAMETER;
    if (size >= DYNAMIC_TIME_ZONE_SIZE && (name = wcsnlen(zone->TimeZoneKeyName, 128)) >= 128)
        return STATUS_INVALID_PARAMETER;
    HANDLE key = nullptr;
    NTSTATUS status = time_zone_key(TRUE, &key);
    if (!NT_SUCCESS(status))
        return status;
    PCWSTR path = (PCWSTR)key;
    const ULONG to = RTL_REGISTRY_HANDLE;
    BOOLEAN written =
        NT_SUCCESS(RtlWriteRegistryValue(to, path, L"Bias", REG_DWORD, &zone->Bias, 4)) &&
        NT_SUCCESS(RtlWriteRegistryValue(to, path, L"StandardName", REG_SZ, zone->StandardName,
                                         (ULONG)standard * 2 + 2)) &&
        NT_SUCCESS(RtlWriteRegistryValue(to, path, L"StandardBias", REG_DWORD, &zone->StandardBias, 4)) &&
        NT_SUCCESS(RtlWriteRegistryValue(to, path, L"StandardStart", REG_BINARY, &zone->StandardStart, 16)) &&
        NT_SUCCESS(RtlWriteRegistryValue(to, path, L"DaylightName", REG_SZ, zone->DaylightName,
                                         (ULONG)daylight * 2 + 2)) &&
        NT_SUCCESS(RtlWriteRegistryValue(to, path, L"DaylightBias", REG_DWORD, &zone->DaylightBias, 4)) &&
        NT_SUCCESS(RtlWriteRegistryValue(to, path, L"DaylightStart", REG_BINARY, &zone->DaylightStart, 16)) &&
        size >= DYNAMIC_TIME_ZONE_SIZE;
    WCHAR empty = 0;
    status = written ? RtlWriteRegistryValue(to, path, L"TimeZoneKeyName", REG_SZ, zone->TimeZoneKeyName,
                                             (ULONG)name * 2 + 2)
                     : RtlWriteRegistryValue(to, path, L"TimeZoneKeyName", REG_SZ, &empty, sizeof(empty));
    if (NT_SUCCESS(status)) {
        /* windows reads the flag past the end of the short form too; mime takes it as clear there. */
        ULONG disabled = size >= DYNAMIC_TIME_ZONE_SIZE ? zone->DynamicDaylightTimeDisabled : 0;
        status = RtlWriteRegistryValue(to, path, L"DynamicDaylightTimeDisabled", REG_DWORD, &disabled, 4);
    }
    ZwClose(key);
    return status;
}

NTSTATUS NTAPI RtlSetTimeZoneInformation(PVOID zone)
{
    return set_time_zone(zone, TIME_ZONE_SIZE);
}

NTSTATUS NTAPI RtlSetDynamicTimeZoneInformation(PVOID zone)
{
    return set_time_zone(zone, DYNAMIC_TIME_ZONE_SIZE);
}

/* ------------------------------------------------------------------ single values */

NTSTATUS NTAPI RtlCheckPortableOperatingSystem(PBOOLEAN portable)
{
    ULONG value = 0;
    if (NT_SUCCESS(RtlCheckRegistryKey(RTL_REGISTRY_CONTROL, (PWSTR)L"MiniNT"))) {
        *portable = FALSE;
        return STATUS_SUCCESS;
    }
    RTL_QUERY_REGISTRY_TABLE table[2] = {
        {nullptr, RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK | RTL_QUERY_REGISTRY_REQUIRED,
         (PWSTR)L"PortableOperatingSystem", &value, REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
    };
    NTSTATUS status = RtlQueryRegistryValuesEx(RTL_REGISTRY_CONTROL, nullptr, table, nullptr, nullptr);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND)
        return STATUS_NOT_FOUND;
    if (NT_SUCCESS(status))
        *portable = value != 0;
    return status;
}

NTSTATUS NTAPI RtlSetPortableOperatingSystem(BOOLEAN portable)
{
    ULONG value = portable != 0;
    return RtlWriteRegistryValue(RTL_REGISTRY_CONTROL, nullptr, L"PortableOperatingSystem", REG_DWORD, &value,
                                 sizeof(value));
}

/* the value from the first key that has it, the fallback only when the primary lacks it. */
NTSTATUS NTAPI RtlQueryRegistryValueWithFallback(HANDLE primary, HANDLE fallback, PUNICODE_STRING value_name,
                                                 ULONG value_length, PULONG value_type, PVOID value_data,
                                                 PULONG result_length)
{
    if (!primary && !fallback)
        return STATUS_INVALID_PARAMETER;
    if (value_length >= 0xFFFFFFF0)
        return STATUS_INTEGER_OVERFLOW;
    ULONG length = value_length + 16, returned = 0;
    PKEY_VALUE_PARTIAL_INFORMATION info = ExAllocatePool2(POOL_FLAG_PAGED, length, KI_TAG('r', 't', 'l', 'm'));
    if (!info)
        return STATUS_NO_MEMORY;
    NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
    if (primary)
        status = ZwQueryValueKey(primary, value_name, KeyValuePartialInformation, info, length, &returned);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND && fallback)
        status = ZwQueryValueKey(fallback, value_name, KeyValuePartialInformation, info, length, &returned);
    if ((primary || fallback) && (NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW)) {
        if (value_type)
            *value_type = info->Type;
        if (NT_SUCCESS(status)) {
            if (value_length < info->DataLength)
                status = STATUS_BUFFER_OVERFLOW;
            else
                memmove(value_data, info->Data, info->DataLength);
        }
        *result_length = info->DataLength;
    }
    ExFreePoolWithTag(info, 0);
    return status;
}

/*
 * one option of an image file execution options key. REG_NONE asks for the value as it is; a REG_SZ is turned into
 * a number when a REG_DWORD is asked for.
 */
NTSTATUS NTAPI RtlQueryImageFileKeyOption(HANDLE key, PCWSTR option, ULONG type, PVOID buffer, ULONG length,
                                          PULONG result_length)
{
    UNICODE_STRING name;
    NTSTATUS status = RtlInitUnicodeStringEx(&name, option);
    if (!NT_SUCCESS(status))
        return status;
    struct {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        UCHAR Rest[4];
    } small = {};
    PKEY_VALUE_PARTIAL_INFORMATION info = &small.Info;
    PVOID pool = nullptr;
    ULONG returned = 0, size;
    if (length >= 8) {
        size = length + 12;
    } else {
        status = ZwQueryValueKey(key, &name, KeyValuePartialInformation, info, 0x14, &returned);
        if (status != STATUS_BUFFER_OVERFLOW && !NT_SUCCESS(status))
            return status;
        size = returned;
    }
    if (!NT_SUCCESS(status) || length >= 8) {
        for (;;) {
            pool = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('R', 't', 'I', 'k'));
            if (!pool)
                return STATUS_NO_MEMORY;
            info = pool;
            status = ZwQueryValueKey(key, &name, KeyValuePartialInformation, info, size, &returned);
            if (NT_SUCCESS(status))
                break;
            if (status != STATUS_BUFFER_OVERFLOW)
                goto out;
            ExFreePoolWithTag(pool, 0);
            size = returned;
        }
    }

    if (type == REG_NONE) {
        if (info->DataLength > length) {
            returned = info->DataLength;
            status = STATUS_BUFFER_OVERFLOW;
            goto report;
        }
        type = info->Type;
        length = info->DataLength;
    }
    switch (info->Type) {
    case REG_BINARY:
    case REG_MULTI_SZ:
        if (type != info->Type) {
            status = STATUS_OBJECT_TYPE_MISMATCH;
            goto out;
        }
        returned = info->DataLength;
        if (!buffer) {
            status = STATUS_BUFFER_OVERFLOW;
            goto report;
        }
        goto copy;
    case REG_DWORD:
    case REG_QWORD: {
        ULONG width = info->Type == REG_DWORD ? 4 : 8;
        if (type != info->Type) {
            status = STATUS_OBJECT_TYPE_MISMATCH;
            goto out;
        }
        if (length != width || info->DataLength != width) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            goto out;
        }
        returned = width;
        if (!buffer) {
            status = STATUS_BUFFER_OVERFLOW;
            goto report;
        }
        memcpy(buffer, info->Data, width);
        goto report;
    }
    case REG_SZ:
        if (type != REG_DWORD) {
            returned = info->DataLength;
            goto copy;
        }
        if (length != 4) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            goto out;
        }
        if ((ULONG_PTR)buffer & 3) {
            status = STATUS_DATATYPE_MISALIGNMENT;
            goto out;
        }
        returned = 4;
        if (!buffer) {
            status = STATUS_BUFFER_OVERFLOW;
            goto report;
        }
        UNICODE_STRING text = {(USHORT)info->DataLength, (USHORT)info->DataLength, (PWSTR)info->Data};
        status = RtlUnicodeStringToInteger(&text, 0, buffer);
        goto report;
    default:
        status = STATUS_OBJECT_TYPE_MISMATCH;
        goto report;
    }
copy:
    if (returned <= length)
        memmove(buffer, info->Data, returned);
    else
        status = STATUS_BUFFER_OVERFLOW;
report:
    if (result_length && (NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW))
        *result_length = returned;
out:
    if (pool)
        ExFreePoolWithTag(pool, 0);
    return status;
}

/* 2 on a compact os, whose Setup key says so, 1 otherwise. */
ULONG NTAPI RtlOsDeploymentState(ULONG flags)
{
    ULONG state = 1;
    HANDLE key = nullptr;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    RtlInitUnicodeString(&name, L"\\Registry\\Machine\\System\\Setup");
    InitializeObjectAttributes(&attributes, &name, KERNEL_NAME, nullptr, nullptr);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_READ_ACCESS, &attributes))) {
        struct {
            KEY_VALUE_PARTIAL_INFORMATION Info;
            UCHAR Rest[4];
        } value = {};
        ULONG returned = 0;
        RtlInitUnicodeString(&name, L"Compact");
        if (NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, &value, 0x14, &returned)) &&
            value.Info.Type == REG_DWORD && value.Info.DataLength == 4 && *(PULONG)value.Info.Data)
            state = 2;
    }
    if (key)
        ZwClose(key);
    return state;
}

/* the machine's validation run level with the one of a component under Control\ValidationRunlevels. */
ULONG NTAPI RtlQueryValidationRunlevel(PUNICODE_STRING component)
{
    ULONG level = SharedUserData->GlobalValidationRunlevel, extra = 0;
    if (!component || level == 0xFFFFFFFF)
        return level;
    HANDLE key = nullptr;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    RtlInitUnicodeString(&name, L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\ValidationRunlevels");
    InitializeObjectAttributes(&attributes, &name, KERNEL_NAME, nullptr, nullptr);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &attributes))) {
        struct {
            KEY_VALUE_PARTIAL_INFORMATION Info;
            UCHAR Rest[4];
        } value = {};
        ULONG returned = 0;
        if (NT_SUCCESS(ZwQueryValueKey(key, component, KeyValuePartialInformation, &value, 0x14, &returned)) &&
            value.Info.Type == REG_DWORD && value.Info.DataLength == 4)
            extra = *(PULONG)value.Info.Data;
        ZwClose(key);
    }
    return extra | level;
}

/*
 * the functionality bits the machine turns on, the REG_DWORD values of Control\RtlFunctionality whose data is the
 * bit. windows reads them once at boot; here on the first question.
 */
static ULONG g_functionality[4];
static LONG g_functionality_read;

static void read_functionality(void)
{
    HANDLE key = nullptr;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    RtlInitUnicodeString(&name, L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\RtlFunctionality");
    InitializeObjectAttributes(&attributes, &name, KERNEL_NAME, nullptr, nullptr);
    if (!NT_SUCCESS(ZwOpenKeyEx(&key, KEY_READ_ACCESS, &attributes, 0)))
        return;
    NTSTATUS status;
    ULONG index = 0;
    do {
        struct {
            KEY_VALUE_PARTIAL_INFORMATION Info;
            UCHAR Rest[4];
        } value;
        ULONG returned;
        while (NT_SUCCESS(status = ZwEnumerateValueKey(key, index, KeyValuePartialInformation, &value, 0x14,
                                                       &returned))) {
            ULONG bit = *(PULONG)value.Info.Data;
            if (value.Info.Type == REG_DWORD && bit < 0x80)
                __atomic_fetch_or(&g_functionality[bit / 32], 1u << (bit % 32), __ATOMIC_RELAXED);
            index++;
        }
        index++;
    } while (status == STATUS_BUFFER_OVERFLOW);
    ZwClose(key);
}

BOOLEAN NTAPI RtlIsFunctionalityAvailable(ULONG functionality)
{
    if (functionality >= 0x80)
        return FALSE;
    if (!__atomic_load_n(&g_functionality_read, __ATOMIC_ACQUIRE)) {
        read_functionality();
        __atomic_store_n(&g_functionality_read, 1, __ATOMIC_RELEASE);
    }
    return (g_functionality[functionality / 32] >> (functionality % 32)) & 1;
}
