#include <mime/win32/winbase.h>

#define PUBLISHERS L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WINEVT\\Publishers\\"
#define EVENT_HEADER_FLAG_32_BIT_HEADER 0x0020

/* the members of an event the decoder reads, as the public EVENT_RECORD lays them out. */
typedef struct TDH_EVENT_RECORD {
    USHORT Size;
    USHORT HeaderType;
    USHORT Flags;
    USHORT EventProperty;
    ULONG ThreadId;
    ULONG ProcessId;
    LONGLONG TimeStamp;
    GUID ProviderId;
    USHORT Id;
    UCHAR Version;
    UCHAR Channel;
    UCHAR Level;
    UCHAR Opcode;
    USHORT Task;
    ULONGLONG Keyword;
    ULONG64 ProcessorTime;
    GUID ActivityId;
    ULONG BufferContext;
    USHORT ExtendedDataCount;
    USHORT UserDataLength;
    PVOID ExtendedData;
    PVOID UserData;
    PVOID UserContext;
} TDH_EVENT_RECORD;

typedef struct PROPERTY_DATA_DESCRIPTOR {
    ULONGLONG PropertyName;
    ULONG ArrayIndex;
    ULONG Reserved;
} PROPERTY_DATA_DESCRIPTOR;

/* the manifest of a provider: the WEVT block of it in the WEVT_TEMPLATE resource of its resource file. */
typedef struct MANIFEST {
    struct MANIFEST *Next;
    GUID Provider;
    const UCHAR *Crim;
    ULONG CrimSize;
    ULONG Wevt;
} MANIFEST;

static SRWLOCK g_lock = SRWLOCK_INIT;
static MANIFEST *g_manifests;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, PVOID reserved)
{
    return TRUE;
}

static ULONG u32(const MANIFEST *m, ULONG at)
{
    ULONG v = 0;
    if (at <= m->CrimSize - 4)
        memcpy(&v, m->Crim + at, 4);
    return v;
}

static USHORT u16(const MANIFEST *m, ULONG at)
{
    USHORT v = 0;
    if (at <= m->CrimSize - 2)
        memcpy(&v, m->Crim + at, 2);
    return v;
}

static BOOL tag(const MANIFEST *m, ULONG at, const char *name)
{
    return at <= m->CrimSize - 4 && !memcmp(m->Crim + at, name, 4);
}

static void guid_text(const GUID *g, WCHAR *out)
{
    static const WCHAR hex[] = L"0123456789abcdef";
    UCHAR bytes[16] = {(UCHAR)(g->Data1 >> 24), (UCHAR)(g->Data1 >> 16), (UCHAR)(g->Data1 >> 8), (UCHAR)g->Data1,
                       (UCHAR)(g->Data2 >> 8), (UCHAR)g->Data2, (UCHAR)(g->Data3 >> 8), (UCHAR)g->Data3};
    memcpy(bytes + 8, g->Data4, 8);
    WCHAR *p = out;
    *p++ = L'{';
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            *p++ = L'-';
        *p++ = hex[bytes[i] >> 4];
        *p++ = hex[bytes[i] & 15];
    }
    *p++ = L'}';
    *p = 0;
}

/*
 * the publisher of the provider names its resource file in the registry; the file is opened as tdh opens it, as an
 * image resource, and its WEVT_TEMPLATE resource holds a CRIM block with the WEVT block of each provider it describes.
 */
static MANIFEST *load_manifest(const GUID *provider)
{
    WCHAR key[160];
    lstrcpyW(key, PUBLISHERS);
    guid_text(provider, key + lstrlenW(key));
    WCHAR raw[MAX_PATH], path[MAX_PATH];
    DWORD size = sizeof(raw), type = 0;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"ResourceFileName", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                     &type, raw, &size))
        return nullptr;
    if (!ExpandEnvironmentStringsW(raw, path, MAX_PATH))
        return nullptr;
    HMODULE module = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE);
    HRSRC resource = module ? FindResourceExW(module, L"WEVT_TEMPLATE", MAKEINTRESOURCEW(1), 0) : nullptr;
    HGLOBAL loaded = resource ? LoadResource(module, resource) : nullptr;
    const UCHAR *crim = loaded ? LockResource(loaded) : nullptr;
    DWORD crim_size = resource ? SizeofResource(module, resource) : 0;
    if (!crim || crim_size < 16 || memcmp(crim, "CRIM", 4))
        return nullptr;
    MANIFEST probe = {nullptr, *provider, crim, crim_size, 0};
    ULONG count = u32(&probe, 12);
    for (ULONG i = 0; i < count && 16 + 20 * (i + 1) <= crim_size; i++) {
        if (memcmp(crim + 16 + 20 * i, provider, sizeof(GUID)))
            continue;
        probe.Wevt = u32(&probe, 16 + 20 * i + 16);
        if (!tag(&probe, probe.Wevt, "WEVT"))
            return nullptr;
        MANIFEST *m = HeapAlloc(GetProcessHeap(), 0, sizeof(*m));
        if (m)
            *m = probe;
        return m;
    }
    return nullptr;
}

static MANIFEST *manifest_of(const GUID *provider)
{
    AcquireSRWLockShared(&g_lock);
    MANIFEST *m = g_manifests;
    while (m && memcmp(&m->Provider, provider, sizeof(GUID)))
        m = m->Next;
    ReleaseSRWLockShared(&g_lock);
    if (m)
        return m;
    m = load_manifest(provider);
    if (!m)
        return nullptr;
    AcquireSRWLockExclusive(&g_lock);
    m->Next = g_manifests;
    g_manifests = m;
    ReleaseSRWLockExclusive(&g_lock);
    return m;
}

/* the TEMP block of the event of the id and version, 0 when the event has none or is not described. */
static ULONG template_of(const MANIFEST *m, USHORT id, UCHAR version)
{
    ULONG elements = u32(m, m->Wevt + 12);
    for (ULONG i = 0; i < elements; i++) {
        ULONG at = u32(m, m->Wevt + 20 + 8 * i);
        if (!tag(m, at, "EVNT"))
            continue;
        ULONG events = u32(m, at + 8);
        for (ULONG k = 0; k < events; k++) {
            ULONG e = at + 16 + 48 * k;
            if (u16(m, e) == id && m->Crim[e + 2] == version) {
                ULONG t = u32(m, e + 20);
                return t && tag(m, t, "TEMP") ? t : 0;
            }
        }
    }
    return 0;
}

/* a template item: the flags, the input type, a count and a length, each a value or the index of a property. */
typedef struct ITEM {
    ULONG Flags;
    UCHAR InType;
    USHORT Count;
    USHORT Length;
    ULONG Name;
} ITEM;

#define ITEM_COUNT_FROM_PROPERTY 0x1
#define ITEM_FIXED_COUNT 0x2
#define ITEM_LENGTH_FROM_PROPERTY 0x4

static ITEM item_of(const MANIFEST *m, ULONG temp, ULONG index)
{
    ULONG at = u32(m, temp + 16) + 20 * index;
    ITEM item = {u32(m, at), m->Crim[at + 4], u16(m, at + 12), u16(m, at + 14), u32(m, at + 16)};
    return item;
}

static BOOL name_is(const MANIFEST *m, ULONG name, PCWSTR wanted)
{
    ULONG size = u32(m, name);
    if (size < 4 || name + size > m->CrimSize)
        return FALSE;
    ULONG chars = (size - 4) / 2, k = 0;
    const UCHAR *text = m->Crim + name + 4;
    for (; k < chars; k++) {
        WCHAR c = text[2 * k] | text[2 * k + 1] << 8;
        if (!c)
            break;
        if (c != wanted[k])
            return FALSE;
    }
    return !wanted[k];
}

static ULONG64 integer_at(const UCHAR *data, ULONG size)
{
    ULONG64 v = 0;
    memcpy(&v, data, size > 8 ? 8 : size);
    return v;
}

/*
 * walks the properties of the template over the data of the event, each one where the one before it ends, and gives the
 * place and size of the one named. the size of an item comes from its input type, a length that may be another
 * property's value, and its count.
 */
static ULONG locate(const TDH_EVENT_RECORD *event, PCWSTR name, ULONG *offset, ULONG *size)
{
    MANIFEST *m = manifest_of(&event->ProviderId);
    ULONG temp = m ? template_of(m, event->Id, event->Version) : 0;
    if (!temp)
        return ERROR_NOT_FOUND;
    ULONG count = u32(m, temp + 8);
    if (count > 128)
        return ERROR_NOT_FOUND;
    const UCHAR *data = event->UserData;
    ULONG length = event->UserDataLength, at = 0;
    ULONG starts[128], sizes[128];
    ULONG pointer = (event->Flags & EVENT_HEADER_FLAG_32_BIT_HEADER) ? 4 : 8;
    for (ULONG i = 0; i < count; i++) {
        ITEM item = item_of(m, temp, i);
        ULONG item_length = item.Length;
        if ((item.Flags & ITEM_LENGTH_FROM_PROPERTY) && item.Length < i)
            item_length = (ULONG)integer_at(data + starts[item.Length], sizes[item.Length]);
        ULONG values = 1;
        if ((item.Flags & ITEM_COUNT_FROM_PROPERTY) && item.Count < i)
            values = (ULONG)integer_at(data + starts[item.Count], sizes[item.Count]);
        else if ((item.Flags & ITEM_FIXED_COUNT) && item.Count)
            values = item.Count;
        ULONG one = 0;
        switch (item.InType) {
        case 1: /* UnicodeString */
            if (item_length) {
                one = item_length * 2;
            } else {
                ULONG k = at;
                while (k + 1 < length && (data[k] || data[k + 1]))
                    k += 2;
                one = k + 2 - at;
            }
            break;
        case 2: /* AnsiString */
            if (item_length) {
                one = item_length;
            } else {
                ULONG k = at;
                while (k < length && data[k])
                    k++;
                one = k + 1 - at;
            }
            break;
        case 3:
        case 4:
            one = 1;
            break;
        case 5:
        case 6:
            one = 2;
            break;
        case 7:
        case 8:
        case 11:
        case 13:
        case 20:
            one = 4;
            break;
        case 9:
        case 10:
        case 12:
        case 17:
        case 21:
            one = 8;
            break;
        case 14: /* Binary */
            one = item_length;
            break;
        case 15:
        case 18:
            one = 16;
            break;
        case 16: /* Pointer */
            one = pointer;
            break;
        case 19: /* SID */
            one = at + 2 <= length ? 8 + 4 * data[at + 1] : 0;
            break;
        default:
            return ERROR_NOT_FOUND;
        }
        ULONG total = one * values;
        if (at + total > length)
            return ERROR_NOT_FOUND;
        starts[i] = at;
        sizes[i] = total;
        if (name_is(m, item.Name, name)) {
            *offset = at;
            *size = total;
            return ERROR_SUCCESS;
        }
        at += total;
    }
    return ERROR_NOT_FOUND;
}

static ULONG find_property(PVOID event, ULONG context_count, PVOID contexts, ULONG count, PROPERTY_DATA_DESCRIPTOR *data,
                           ULONG *offset, ULONG *size)
{
    if (!event || !data || !count)
        return ERROR_INVALID_PARAMETER;
    if (context_count || contexts || count != 1)
        return ERROR_NOT_SUPPORTED;
    PCWSTR name = (PCWSTR)(ULONG_PTR)data->PropertyName;
    if (!name)
        return ERROR_INVALID_PARAMETER;
    return locate(event, name, offset, size);
}

ULONG WINAPI TdhGetProperty(PVOID event, ULONG context_count, PVOID contexts, ULONG count,
                            PROPERTY_DATA_DESCRIPTOR *data, ULONG buffer_size, PBYTE buffer)
{
    ULONG offset = 0, size = 0;
    if (!buffer || !buffer_size)
        return ERROR_INVALID_PARAMETER;
    ULONG status = find_property(event, context_count, contexts, count, data, &offset, &size);
    if (status)
        return status;
    if (buffer_size < size)
        return ERROR_INSUFFICIENT_BUFFER;
    memcpy(buffer, (const UCHAR *)((TDH_EVENT_RECORD *)event)->UserData + offset, size);
    return ERROR_SUCCESS;
}

ULONG WINAPI TdhGetPropertySize(PVOID event, ULONG context_count, PVOID contexts, ULONG count,
                                PROPERTY_DATA_DESCRIPTOR *data, ULONG *size)
{
    ULONG offset = 0;
    if (!size)
        return ERROR_INVALID_PARAMETER;
    return find_property(event, context_count, contexts, count, data, &offset, size);
}

ULONG WINAPI TdhGetEventInformation(PVOID event, ULONG context_count, PVOID contexts, PVOID info, PULONG size)
{
    if (!event || !size)
        return ERROR_INVALID_PARAMETER;
    return ERROR_NOT_FOUND;
}

ULONG WINAPI TdhGetEventMapInformation(PVOID event, PWSTR map_name, PVOID info, PULONG size)
{
    if (!event || !map_name || !size)
        return ERROR_INVALID_PARAMETER;
    return ERROR_NOT_FOUND;
}

ULONG WINAPI TdhLoadManifest(PWSTR manifest)
{
    return manifest ? ERROR_NOT_SUPPORTED : ERROR_INVALID_PARAMETER;
}

ULONG WINAPI TdhUnloadManifest(PWSTR manifest)
{
    return manifest ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}
