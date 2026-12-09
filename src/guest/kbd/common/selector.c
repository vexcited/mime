/*
 * what kbdjpn.dll and kbdkor.dll have beside their tables: the name of the file of the keyboard that is plugged,
 * which user32 loads in their place. both files hold the same code and tell the language from the layout.
 */
#include "kbd.h"
#include <mime/ntapi.h>
#include <mime/ntrtl.h>

#define NAME_CHARS 256

#define LANG_JAPANESE 0x11
#define LANG_KOREAN 0x12
#define KEY_READ 0x20019
#define KeyValueFullInformation 1

typedef struct KEY_VALUE_FULL_INFORMATION {
    ULONG TitleIndex;
    ULONG Type;
    ULONG DataOffset;
    ULONG DataLength;
    ULONG NameLength;
    WCHAR Name[1];
} KEY_VALUE_FULL_INFORMATION;

#define PARAMETERS L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\i8042prt\\Parameters"
#define MAPPING L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Terminal Server\\KeyboardType Mapping\\"
#define DYNAMIC L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Keyboard Layout\\Dynamic Tables\\"

typedef struct VALUE {
    KEY_VALUE_FULL_INFORMATION Information;
    WCHAR Space[256];
} VALUE;

static void copy_name(WCHAR *to, const WCHAR *from, ULONG chars)
{
    ULONG i = 0;
    while (i + 1 < chars && from[i]) {
        to[i] = from[i];
        i++;
    }
    to[i] = 0;
}

static NTSTATUS open_key(PCWSTR path, HANDLE *key)
{
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, path);
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    return NtOpenKey(key, KEY_READ, &attributes);
}

/* the text of a value, null terminated in place. */
static const WCHAR *value_text(HANDLE key, PCWSTR value_name, VALUE *value)
{
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, value_name);
    ULONG length = 0;
    if (!NT_SUCCESS(NtQueryValueKey(key, &name, KeyValueFullInformation, value, 0x1FE, &length)))
        return nullptr;
    WCHAR *text = (WCHAR *)((UCHAR *)value + value->Information.DataOffset);
    text[value->Information.DataLength / sizeof(WCHAR)] = 0;
    return text;
}

static BOOL driver_name(PCWSTR value_name, WCHAR *name)
{
    HANDLE key;
    if (!NT_SUCCESS(open_key(PARAMETERS, &key)))
        return FALSE;
    VALUE value;
    const WCHAR *text = value_text(key, value_name, &value);
    if (text)
        copy_name(name, text, NAME_CHARS);
    NtClose(key);
    return text != nullptr;
}

BOOL WINAPI KbdLayerRealDllFileNT4(WCHAR *name)
{
    return driver_name(L"LayerDriver", name);
}

static void digits(WCHAR *text, ULONG value, ULONG base, ULONG count)
{
    for (ULONG i = count; i-- > 0; value /= base)
        text[i] = L"0123456789ABCDEF"[value % base];
    text[count] = 0;
}

/*
 * in a remote session the keyboard is the client's: its file is the value named by the subtype, eight hexadecimal
 * digits, with the count of function keys behind it, four decimal ones, or by the subtype alone.
 */
static BOOL client_name(USHORT language, WCHAR *name, const CLIENTKEYBOARDTYPE *client)
{
    HANDLE key;
    if (language == LANG_JAPANESE) {
        copy_name(name, L"kbd101.dll", NAME_CHARS);
        if (!NT_SUCCESS(open_key(MAPPING L"JPN", &key)))
            return TRUE;
    } else if (language == LANG_KOREAN) {
        copy_name(name, L"kbd101a.dll", NAME_CHARS);
        if (!NT_SUCCESS(open_key(MAPPING L"KOR", &key)))
            return TRUE;
    } else {
        return FALSE;
    }
    WCHAR both[13];
    digits(both, client->SubType, 16, 8);
    digits(both + 8, client->FunctionKey, 10, 4);
    VALUE value;
    const WCHAR *text = value_text(key, both, &value);
    if (!text) {
        both[8] = 0;
        text = value_text(key, both, &value);
    }
    if (text)
        copy_name(name, text, NAME_CHARS);
    NtClose(key);
    return TRUE;
}

BOOL WINAPI KbdLayerRealDllFile(HANDLE layout, WCHAR *name, const CLIENTKEYBOARDTYPE *client, void *reserved)
{
    USHORT language = (USHORT)(ULONG_PTR)layout & 0x3FF;
    if (client)
        return client_name(language, name, client);
    if (language == LANG_JAPANESE)
        return driver_name(L"LayerDriver JPN", name);
    if (language == LANG_KOREAN)
        return driver_name(L"LayerDriver KOR", name);
    return driver_name(L"LayerDriver", name);
}

/*
 * the files of the keyboards that may be plugged at once, from the values of the dynamic tables key: the name of a
 * value is a file, with what follows a comma dropped, and its twelve bytes are a zero, the type and the subtype. both
 * kbdjpn.dll and kbdkor.dll read the key of kbdjpn.
 */
static BOOL dynamic_tables(KBDTABLE_MULTI *multi)
{
    HANDLE key;
    if (!NT_SUCCESS(open_key(DYNAMIC L"kbdjpn", &key)))
        return FALSE;
    multi->nTables = 0;
    while (multi->nTables < KBDTABLE_MULTI_MAX) {
        struct {
            KEY_VALUE_FULL_INFORMATION Information;
            UCHAR Space[0x400];
        } value;
        ULONG length = 0;
        if (!NT_SUCCESS(NtEnumerateValueKey(key, multi->nTables, KeyValueFullInformation, &value, 0x400, &length)))
            break;
        KBDTABLE_DESC *table = &multi->aKbdTables[multi->nTables];
        const ULONG *data = (const ULONG *)((UCHAR *)&value + value.Information.DataOffset);
        if (value.Information.NameLength >= 0x40 || value.Information.DataLength != 12 || data[0]) {
            multi->nTables = 0;
            break;
        }
        ULONG chars = value.Information.NameLength / sizeof(WCHAR);
        for (ULONG i = 0; i < chars; i++)
            table->wszDllName[i] = value.Information.Name[i];
        table->wszDllName[chars] = 0;
        for (ULONG i = 0; i < chars; i++)
            if (table->wszDllName[i] == L',') {
                table->wszDllName[i] = 0;
                break;
            }
        table->dwType = data[1];
        table->dwSubType = data[2];
        multi->nTables++;
    }
    NtClose(key);
    return multi->nTables != 0;
}

static void table(KBDTABLE_MULTI *multi, ULONG index, PCWSTR file, ULONG type, ULONG subtype)
{
    copy_name(multi->aKbdTables[index].wszDllName, file, 32);
    multi->aKbdTables[index].dwType = type;
    multi->aKbdTables[index].dwSubType = subtype;
}

BOOL WINAPI KbdLayerMultiDescriptor(KBDTABLE_MULTI *multi)
{
    if (dynamic_tables(multi))
        return TRUE;
#if defined(KBD_SELECTOR_KOREAN)
    multi->nTables = 2;
    table(multi, 0, L"kbd101a.dll", 4, 0);
    table(multi, 1, L"kbd103.dll", 8, 6);
#else
    multi->nTables = 3;
    table(multi, 0, L"kbd101.dll", 4, 0);
    table(multi, 1, L"kbd106.dll", 7, 2);
    table(multi, 2, L"kbdnec.dll", 7, 3330);
#endif
    return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    return TRUE;
}
