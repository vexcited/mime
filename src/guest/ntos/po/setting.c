#include "po.h"

/*
 * power setting callbacks. a new registration is told the setting's current value from a worker, as the power
 * manager's notification work does: the value of the active scheme for a setting of the power schemes, else the
 * state the power manager keeps for the few it reports itself. a setting with neither is not told.
 */
#define KEY_READ_ 0x20019
#define REG_DWORD_ 4

/* KEY_BASIC_INFORMATION, class 0 of ZwEnumerateKey. */
typedef struct {
    LARGE_INTEGER LastWriteTime;
    ULONG TitleIndex;
    ULONG NameLength;
    WCHAR Name[1];
} KEY_BASIC;
#define STATUS_INVALID_PARAMETER_ ((NTSTATUS)0xC000000DL)

typedef struct _WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    void(NTAPI *WorkerRoutine)(PVOID parameter);
    PVOID Parameter;
} WORK_QUEUE_ITEM;
NTKERNELAPI void NTAPI ExQueueWorkItem(WORK_QUEUE_ITEM *item, ULONG type);

typedef struct _PO_SETTING {
    LIST_ENTRY Links;
    GUID Setting;
    PPOWER_SETTING_CALLBACK Callback;
    PVOID Context;
    PDEVICE_OBJECT Device;
    WORK_QUEUE_ITEM Item;
    volatile LONG Pending;
} PO_SETTING;

static LIST_ENTRY g_settings = {&g_settings, &g_settings};
static KSPIN_LOCK g_settings_lock;

static const GUID g_acdc_source = {0x5d3e9a59, 0xe9d5, 0x4b00, {0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48}};
static const GUID g_monitor_on = {0x02731015, 0x4510, 0x4526, {0x99, 0xe6, 0xe5, 0xa1, 0x7e, 0xbd, 0x1a, 0xea}};
static const GUID g_console_display = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};
static const GUID g_away_mode = {0x98a7f580, 0x01f7, 0x48aa, {0x9c, 0x0f, 0x44, 0x35, 0x2c, 0x29, 0xe5, 0xc0}};
static const GUID g_personality = {0x245d8541, 0x3943, 0x4422, {0xb0, 0x25, 0x13, 0xa7, 0x84, 0xf6, 0x79, 0xb7}};
static const GUID g_active_scheme = {0x31f9f286, 0x5084, 0x42fe, {0xb7, 0x20, 0x2b, 0x02, 0x64, 0x99, 0x37, 0x63}};
/* the per session states a driver may not register for. */
static const GUID g_session_display = {0x2b84c20e, 0xad23, 0x4ddf, {0x93, 0xdb, 0x05, 0xff, 0xbd, 0x7e, 0xfc, 0xa5}};
static const GUID g_session_user = {0x3c0f4548, 0xc03f, 0x4c4d, {0xb9, 0xf2, 0x23, 0x7e, 0xde, 0x68, 0x63, 0x76}};

/* the personalities by index: power saver, high performance, balanced. */
static const GUID g_personalities[3] = {
    {0xa1841308, 0x3541, 0x4fab, {0xbc, 0x81, 0xf7, 0x15, 0x56, 0xf2, 0x0b, 0x4a}},
    {0x8c5e7fda, 0xe8bf, 0x4a96, {0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c}},
    {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}},
};

static BOOLEAN same(const GUID *a, const GUID *b)
{
    return !memcmp(a, b, sizeof(GUID));
}

static void guid_text(const GUID *g, PWSTR out, SIZE_T chars)
{
    _snwprintf(out, chars, L"%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", g->Data1, g->Data2, g->Data3,
               g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6],
               g->Data4[7]);
}

static NTSTATUS open_key(PCWSTR path, PHANDLE key)
{
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, path);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    return ZwOpenKey(key, KEY_READ_, &oa);
}

static BOOLEAN read_value(PCWSTR path, PCWSTR name, PVOID out, ULONG size, ULONG type)
{
    HANDLE key;
    if (!NT_SUCCESS(open_key(path, &key)))
        return FALSE;
    UCHAR raw[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 128];
    UNICODE_STRING value;
    RtlInitUnicodeString(&value, name);
    ULONG got = 0;
    NTSTATUS status = ZwQueryValueKey(key, &value, KeyValuePartialInformation, raw, sizeof(raw), &got);
    ZwClose(key);
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)raw;
    if (!NT_SUCCESS(status) || info->Type != type || info->DataLength > size)
        return FALSE;
    memcpy(out, info->Data, info->DataLength);
    return TRUE;
}

#define POWER_KEY L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Power"

/* the active scheme's ac index of a setting, found under its subgroup or at the top of the schemes. */
static BOOLEAN scheme_value(const GUID *setting, PULONG value)
{
    WCHAR scheme[40], name[40], path[300];
    if (!read_value(POWER_KEY L"\\User\\PowerSchemes", L"ActivePowerScheme", scheme, sizeof(scheme) - 2, 1))
        return FALSE;
    scheme[39] = 0;
    guid_text(setting, name, RTL_NUMBER_OF(name));
    _snwprintf(path, RTL_NUMBER_OF(path), POWER_KEY L"\\PowerSettings\\%s", name);
    HANDLE key;
    WCHAR subgroup[40] = L"";
    if (NT_SUCCESS(open_key(path, &key))) {
        ZwClose(key);
    } else {
        HANDLE settings;
        if (!NT_SUCCESS(open_key(POWER_KEY L"\\PowerSettings", &settings)))
            return FALSE;
        UCHAR raw[sizeof(KEY_BASIC) + 96];
        BOOLEAN found = FALSE;
        for (ULONG i = 0; !found; i++) {
            ULONG got;
            if (!NT_SUCCESS(ZwEnumerateKey(settings, i, 0, raw, sizeof(raw), &got)))
                break;
            KEY_BASIC *info = (KEY_BASIC *)raw;
            if (info->NameLength / sizeof(WCHAR) >= RTL_NUMBER_OF(subgroup))
                continue;
            memcpy(subgroup, info->Name, info->NameLength);
            subgroup[info->NameLength / sizeof(WCHAR)] = 0;
            _snwprintf(path, RTL_NUMBER_OF(path), POWER_KEY L"\\PowerSettings\\%s\\%s", subgroup, name);
            if (NT_SUCCESS(open_key(path, &key))) {
                ZwClose(key);
                found = TRUE;
            }
        }
        ZwClose(settings);
        if (!found)
            return FALSE;
    }
    PCWSTR slash = subgroup[0] ? L"\\" : L"";
    _snwprintf(path, RTL_NUMBER_OF(path), POWER_KEY L"\\User\\PowerSchemes\\%s\\%s%s%s", scheme, subgroup, slash, name);
    if (read_value(path, L"ACSettingIndex", value, sizeof(*value), REG_DWORD_))
        return TRUE;
    _snwprintf(path, RTL_NUMBER_OF(path), POWER_KEY L"\\PowerSettings\\%s%s%s\\DefaultPowerSchemeValues\\%s", subgroup,
               slash, name, scheme);
    return read_value(path, L"ACSettingIndex", value, sizeof(*value), REG_DWORD_);
}

/* the value told to a new registration; FALSE when there is none to tell. */
static BOOLEAN current_value(const GUID *setting, PVOID out, PULONG length)
{
    ULONG value;
    if (same(setting, &g_acdc_source) || same(setting, &g_away_mode)) {
        *(PULONG)out = 0; /* on the mains, not in away mode. */
        *length = sizeof(ULONG);
        return TRUE;
    }
    if (same(setting, &g_monitor_on) || same(setting, &g_console_display)) {
        *(PULONG)out = 1; /* the display is on. */
        *length = sizeof(ULONG);
        return TRUE;
    }
    if (same(setting, &g_personality)) {
        if (!scheme_value(setting, &value) || value >= RTL_NUMBER_OF(g_personalities))
            return FALSE;
        *(GUID *)out = g_personalities[value];
        *length = sizeof(GUID);
        return TRUE;
    }
    if (same(setting, &g_active_scheme)) {
        WCHAR scheme[40];
        UNICODE_STRING text;
        if (!read_value(POWER_KEY L"\\User\\PowerSchemes", L"ActivePowerScheme", scheme + 1, sizeof(scheme) - 6, 1))
            return FALSE;
        scheme[0] = L'{';
        SIZE_T n = wcslen(scheme);
        scheme[n] = L'}';
        scheme[n + 1] = 0;
        RtlInitUnicodeString(&text, scheme);
        if (!NT_SUCCESS(RtlGUIDFromString(&text, out)))
            return FALSE;
        *length = sizeof(GUID);
        return TRUE;
    }
    if (!scheme_value(setting, &value))
        return FALSE;
    *(PULONG)out = value;
    *length = sizeof(ULONG);
    return TRUE;
}

static void NTAPI tell_new(PVOID parameter)
{
    PO_SETTING *s = parameter;
    UCHAR value[sizeof(GUID)];
    ULONG length;
    if (current_value(&s->Setting, value, &length))
        s->Callback(&s->Setting, value, length, s->Context);
    __atomic_store_n(&s->Pending, 0, __ATOMIC_RELEASE);
}

NTSTATUS NTAPI PoRegisterPowerSettingCallback(PDEVICE_OBJECT device, const GUID *setting,
                                              PPOWER_SETTING_CALLBACK callback, PVOID context, PVOID *handle)
{
    if (same(setting, &g_session_display) || same(setting, &g_session_user))
        return STATUS_INVALID_PARAMETER_;
    PO_SETTING *s = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), PO_TAG);
    if (!s)
        return STATUS_INSUFFICIENT_RESOURCES;
    s->Setting = *setting;
    s->Callback = callback;
    s->Context = context;
    s->Device = device;
    KIRQL irql;
    KeAcquireSpinLock(&g_settings_lock, &irql);
    InsertTailList(&g_settings, &s->Links);
    KeReleaseSpinLock(&g_settings_lock, irql);
    if (handle)
        *handle = s;
    if (callback) {
        s->Pending = 1;
        s->Item.WorkerRoutine = tell_new;
        s->Item.Parameter = s;
        ExQueueWorkItem(&s->Item, 1 /* DelayedWorkQueue */);
    }
    return STATUS_SUCCESS;
}

/* a value being told is told before the registration goes. */
NTSTATUS NTAPI PoUnregisterPowerSettingCallback(PVOID handle)
{
    PO_SETTING *s = handle;
    if (!s)
        return STATUS_INVALID_PARAMETER_;
    KIRQL irql;
    KeAcquireSpinLock(&g_settings_lock, &irql);
    RemoveEntryList(&s->Links);
    KeReleaseSpinLock(&g_settings_lock, irql);
    while (__atomic_load_n(&s->Pending, __ATOMIC_ACQUIRE))
        KeDelayExecutionThread(KernelMode, FALSE, &(LARGE_INTEGER){.QuadPart = -10000});
    ExFreePoolWithTag(s, PO_TAG);
    return STATUS_SUCCESS;
}
