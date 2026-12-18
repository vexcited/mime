#include "wevtapi_private.h"

#define OBJ_EVENT ((KIND)100)

typedef struct {
  LPCWSTR channel;
  LPCWSTR provider;
  LPCWSTR provider_guid;
  DWORD event_id;
  BYTE level;
  WORD task;
  DWORD offset_ms;
  DWORD pid;
  DWORD tid;
  LPCWSTR event_data;
} BOOT_EVENT;

static const BOOT_EVENT g_boot_events[] = {
  {
    L"System",
    L"Microsoft-Windows-Kernel-General",
    L"{a68ca8b7-004f-d7b6-a698-07e2de0f1f5d}",
    12, 4, 1, 0, 4, 8,
    L"<Data Name='MajorVersion'>10</Data>"
    L"<Data Name='MinorVersion'>0</Data>"
    L"<Data Name='BuildVersion'>26100</Data>"
    L"<Data Name='QfeVersion'>1</Data>"
    L"<Data Name='BootMode'>0</Data>",
  },
  {
    L"System",
    L"EventLog",
    L"{fc65ddd8-d6ef-4962-83d5-6e5cfe9ce148}",
    6009, 4, 0, 450, 4, 8,
    L"<Data>10.00.</Data><Data>26100</Data>"
    L"<Data>Multiprocessor Free</Data>",
  },
  {
    L"System",
    L"EventLog",
    L"{fc65ddd8-d6ef-4962-83d5-6e5cfe9ce148}",
    6005, 4, 0, 460, 4, 8,
    L"",
  },
  {
    L"System",
    L"Service Control Manager",
    L"{555908d1-a6d7-4695-8e1e-26931d2012f4}",
    7036, 4, 0, 920, 620, 644,
    L"<Data Name='param1'>Windows Event Log</Data>"
    L"<Data Name='param2'>running</Data>",
  },
  {
    L"System",
    L"Service Control Manager",
    L"{555908d1-a6d7-4695-8e1e-26931d2012f4}",
    7036, 4, 0, 1180, 620, 644,
    L"<Data Name='param1'>Security Center</Data>"
    L"<Data Name='param2'>running</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    18, 4, 18, 40, 4, 8,
    L"<Data Name='BootMenuPolicy'>1</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    20, 4, 20, 80, 4, 8,
    L"<Data Name='LastBootGood'>true</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    27, 4, 27, 110, 4, 8,
    L"<Data Name='BootType'>0</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    32, 4, 32, 140, 4, 8,
    L"<Data Name='BootMenuTime'>0</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    153, 4, 153, 180, 4, 8,
    L"<Data Name='VsmPolicy'>0</Data>",
  },
  {
    L"Microsoft-Windows-CodeIntegrity/Operational",
    L"Microsoft-Windows-CodeIntegrity",
    L"{4ee76bd8-3cf4-44a0-a0ac-3937643e37a3}",
    3099, 4, 1, 220, 4, 8,
    L"<Data Name='PolicyNameLength'>7</Data>"
    L"<Data Name='PolicyNameBuffer'>Default</Data>",
  },
  {
    L"Microsoft-Windows-CodeIntegrity/Operational",
    L"Microsoft-Windows-CodeIntegrity",
    L"{4ee76bd8-3cf4-44a0-a0ac-3937643e37a3}",
    3101, 4, 1, 260, 4, 8,
    L"<Data Name='Status'>0</Data>",
  },
  {
    L"Microsoft-Windows-TPM-WMI/Operational",
    L"Microsoft-Windows-TPM-WMI",
    L"{7d5387b0-cbe0-11da-a94d-0800200c9a66}",
    1796, 4, 0, 610, 4, 8,
    L"<Data Name='ErrorCode'>0</Data>",
  },
  {
    L"Microsoft-Windows-TPM-WMI/Operational",
    L"Microsoft-Windows-TPM-WMI",
    L"{7d5387b0-cbe0-11da-a94d-0800200c9a66}",
    1801, 4, 0, 640, 4, 8,
    L"<Data Name='Status'>0</Data>",
  },
  {
    L"Microsoft-Windows-DeviceGuard/Operational",
    L"Microsoft-Windows-DeviceGuard",
    L"{f71e6700-1e4b-4b64-9a4e-64c265378033}",
    7000, 4, 0, 700, 4, 8,
    L"<Data Name='Status'>0</Data>",
  },
};

typedef struct {
  int channel;
  BOOL reverse;
  BOOL has_id_filter;
  DWORD filter_id;
  DWORD count;
  DWORD pos;
  UINT indices[16];
} QUERY_STATE;

typedef struct {
  DWORD flags;
} CONTEXT_STATE;

typedef struct {
  UINT global_index;
  ULONGLONG record_id;
} EVENT_STATE;

typedef struct {
  ULONGLONG record_id;
} BOOKMARK_STATE;

static ULONGLONG boot_filetime(void)
{
  static ULONGLONG cached;
  if (!cached) {
    FILETIME ft = {};
    GetSystemTimeAsFileTime(&ft);
    ULONGLONG now = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    ULONGLONG up = GetTickCount64() * 10000ull;
    cached = now > up ? now - up : now;
  }
  return cached;
}

static void computer_name(WCHAR out[64])
{
  DWORD sz = 64;
  if (!GetComputerNameW(out, &sz) || !out[0]) {
    wcscpy(out, L"WORKSTATION");
  }
}

static BOOL parse_query_event_id(LPCWSTR query, DWORD *id_out)
{
  if (!query || !*query) {
    return FALSE;
  }
  LPCWSTR p = wcsstr(query, L"EventID=");
  if (!p) {
    return FALSE;
  }
  p += 8;
  while (*p == L' ' || *p == L'\t') {
    p++;
  }
  if (*p < L'0' || *p > L'9') {
    return FALSE;
  }
  DWORD v = 0;
  while (*p >= L'0' && *p <= L'9') {
    v = v * 10u + (DWORD)(*p - L'0');
    p++;
  }
  *id_out = v;
  return TRUE;
}

static DWORD channel_event_count(LPCWSTR channel)
{
  if (!channel) {
    return 0;
  }
  DWORD n = 0;
  for (UINT i = 0; i < RTL_NUMBER_OF(g_boot_events); i++) {
    if (!_wcsicmp(g_boot_events[i].channel, channel)) {
      n++;
    }
  }
  return n;
}

static ULONGLONG record_id_for(UINT idx)
{
  LPCWSTR ch = g_boot_events[idx].channel;
  ULONGLONG rec = 1;
  for (UINT i = 0; i < idx; i++) {
    if (!_wcsicmp(g_boot_events[i].channel, ch)) {
      rec++;
    }
  }
  return rec;
}

static ULONGLONG event_time_ft(UINT idx)
{
  return boot_filetime() + (ULONGLONG)g_boot_events[idx].offset_ms * 10000ull;
}

static BOOL render_event_xml(
  const EVENT_STATE *ev, DWORD size, PVOID buffer, PDWORD used, PDWORD count)
{
  const BOOT_EVENT *e = &g_boot_events[ev->global_index];
  ULONGLONG t = event_time_ft(ev->global_index);
  FILETIME ft = {(DWORD)(t & 0xFFFFFFFFu), (DWORD)(t >> 32)};
  SYSTEMTIME st = {};
  FileTimeToSystemTime(&ft, &st);
  WCHAR comp[64] = {};
  computer_name(comp);
  WCHAR xml[2048] = {};
  int n = _snwprintf(
    xml, RTL_NUMBER_OF(xml) - 1,
    L"<Event xmlns='http://schemas.microsoft.com/win/2004/08/events/event'>"
    L"<System>"
    L"<Provider Name='%ls' Guid='%ls'/>"
    L"<EventID>%lu</EventID>"
    L"<Version>0</Version>"
    L"<Level>%u</Level>"
    L"<Task>%u</Task>"
    L"<Opcode>0</Opcode>"
    L"<Keywords>0x8000000000000000</Keywords>"
    L"<TimeCreated SystemTime='%04u-%02u-%02uT%02u:%02u:%02u.%03u0000Z'/>"
    L"<EventRecordID>%llu</EventRecordID>"
    L"<Correlation/>"
    L"<Execution ProcessID='%lu' ThreadID='%lu'/>"
    L"<Channel>%ls</Channel>"
    L"<Computer>%ls</Computer>"
    L"<Security/>"
    L"</System>"
    L"<EventData>%ls</EventData>"
    L"</Event>",
    e->provider, e->provider_guid, (unsigned long)e->event_id,
    (unsigned)e->level, (unsigned)e->task, st.wYear, st.wMonth, st.wDay,
    st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
    (unsigned long long)ev->record_id, (unsigned long)e->pid,
    (unsigned long)e->tid, e->channel, comp, e->event_data);
  if (n < 0) {
    return EvtFail(ERROR_INSUFFICIENT_BUFFER);
  }
  DWORD need = (DWORD)((n + 1) * sizeof(WCHAR));
  if (used) {
    *used = need;
  }
  if (count) {
    *count = 1;
  }
  if (size < need || !buffer) {
    return EvtFail(ERROR_INSUFFICIENT_BUFFER);
  }
  memcpy(buffer, xml, need);
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

static BOOL render_event_values(
  const EVENT_STATE *ev, DWORD size, PVOID buffer, PDWORD used, PDWORD count)
{
  const BOOT_EVENT *e = &g_boot_events[ev->global_index];
  WCHAR comp[64] = {};
  computer_name(comp);
  SIZE_T prov_bytes = (wcslen(e->provider) + 1) * sizeof(WCHAR);
  SIZE_T chan_bytes = (wcslen(e->channel) + 1) * sizeof(WCHAR);
  SIZE_T comp_bytes = (wcslen(comp) + 1) * sizeof(WCHAR);
  DWORD need =
    (DWORD)(18 * sizeof(EVT_VARIANT) + prov_bytes + chan_bytes + comp_bytes);
  if (used) {
    *used = need;
  }
  if (count) {
    *count = 18;
  }
  if (size < need || !buffer) {
    return EvtFail(ERROR_INSUFFICIENT_BUFFER);
  }
  EVT_VARIANT *v = (EVT_VARIANT *)buffer;
  memset(v, 0, 18 * sizeof(EVT_VARIANT));
  BYTE *tail = (BYTE *)(v + 18);
  memcpy(tail, e->provider, prov_bytes);
  v[0].Type = 1;
  v[0].Pointer = tail;
  tail += prov_bytes;
  v[2].Type = 6;
  v[2].UInt32Val = e->event_id;
  v[4].Type = 4;
  v[4].UInt32Val = e->level;
  v[5].Type = 6;
  v[5].UInt32Val = e->task;
  v[6].Type = 4;
  v[6].UInt32Val = 0;
  v[7].Type = 21;
  v[7].UInt64Val = 0x8000000000000000ull;
  v[8].Type = 17;
  v[8].UInt64Val = event_time_ft(ev->global_index);
  v[9].Type = 10;
  v[9].UInt64Val = ev->record_id;
  v[12].Type = 8;
  v[12].UInt32Val = e->pid;
  v[13].Type = 8;
  v[13].UInt32Val = e->tid;
  memcpy(tail, e->channel, chan_bytes);
  v[14].Type = 1;
  v[14].Pointer = tail;
  tail += chan_bytes;
  memcpy(tail, comp, comp_bytes);
  v[15].Type = 1;
  v[15].Pointer = tail;
  v[17].Type = 4;
  v[17].UInt32Val = 0;
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

static SRWLOCK g_lock = SRWLOCK_INIT;
static OBJECT g_objects[MAX_OBJECTS];

/* handles are small numbers like on windows: the slot plus one. */
EVT_HANDLE EvtCreateObject(KIND kind, BOOL remote)
{
    EVT_HANDLE handle = nullptr;
    AcquireSRWLockExclusive(&g_lock);
    for (UINT i = 0; i < MAX_OBJECTS; i++)
        if (g_objects[i].kind == OBJ_FREE) {
            g_objects[i].kind = kind;
            g_objects[i].remote = remote;
            handle = (EVT_HANDLE)(ULONG_PTR)(i + 1);
            break;
        }
    ReleaseSRWLockExclusive(&g_lock);
    if (!handle)
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return handle;
}

OBJECT *EvtLookupObject(EVT_HANDLE handle, KIND kind)
{
    ULONG_PTR slot = (ULONG_PTR)handle;
    if (!slot || slot > MAX_OBJECTS)
        return nullptr;
    OBJECT *object = &g_objects[slot - 1];
    if (object->kind == OBJ_FREE || (kind != OBJ_FREE && object->kind != kind))
        return nullptr;
    return object;
}

BOOL EvtFail(DWORD error)
{
    SetLastError(error);
    return FALSE;
}

EVT_HANDLE EvtFailHandle(DWORD error)
{
    SetLastError(error);
    return nullptr;
}

const LPCWSTR g_evt_channels[] = {
  L"Application",
  L"System",
  L"Setup",
  L"Security",
  L"ForwardedEvents",
  L"HardwareEvents",
  L"Windows PowerShell",
  L"Microsoft-Windows-CodeIntegrity/Operational",
  L"Microsoft-Windows-Kernel-Boot/Operational",
  L"Microsoft-Windows-DeviceGuard/Operational",
  L"Microsoft-Windows-Kernel-PnP/Configuration",
  L"Microsoft-Windows-Ntfs/Operational",
  L"Microsoft-Windows-TPM-WMI/Operational",
  L"Microsoft-Windows-Kernel-EventTracing/Admin",
  L"Microsoft-Windows-Kernel-General/Operational",
  L"Microsoft-Windows-Kernel-Power/Thermal-Operational",
  L"Microsoft-Windows-Kernel-WHEA/Operational",
  L"Microsoft-Windows-Kernel-WHEA/Errors",
  L"Microsoft-Windows-Security-Mitigations/KernelMode",
  L"Microsoft-Windows-Security-Mitigations/UserMode",
  L"Microsoft-Windows-PowerShell/Operational",
  L"Microsoft-Windows-TaskScheduler/Operational",
  L"Microsoft-Windows-GroupPolicy/Operational",
  L"Microsoft-Windows-WindowsUpdateClient/Operational",
  L"Microsoft-Windows-Windows Defender/Operational",
  L"Microsoft-Windows-Windows Firewall With Advanced Security/Firewall",
  L"Microsoft-Windows-NetworkProfile/Operational",
  L"Microsoft-Windows-DHCP-Client/Admin",
  L"Microsoft-Windows-DNS-Client/Operational",
  L"Microsoft-Windows-DriverFrameworks-UserMode/Operational",
  L"Microsoft-Windows-Storage-Storport/Operational",
  L"Microsoft-Windows-VolumeSnapshot-Driver/Operational",
  L"Microsoft-Windows-Winlogon/Operational",
  L"Microsoft-Windows-Diagnostics-Performance/Operational",
  L"Microsoft-Windows-AppLocker/EXE and DLL",
  L"Microsoft-Windows-BitLocker/BitLocker Management",
  L"Microsoft-Windows-CAPI2/Operational",
  L"Microsoft-Windows-WMI-Activity/Operational",
};

const UINT g_evt_channel_count = RTL_NUMBER_OF(g_evt_channels);

const LPCWSTR g_evt_publishers[] = {
  L"Microsoft-Windows-Kernel-General",
  L"Microsoft-Windows-Kernel-Boot",
  L"Microsoft-Windows-Kernel-PnP",
  L"Microsoft-Windows-Kernel-Power",
  L"Microsoft-Windows-Kernel-Process",
  L"Microsoft-Windows-Kernel-File",
  L"Microsoft-Windows-Kernel-Registry",
  L"Microsoft-Windows-Kernel-EventTracing",
  L"Microsoft-Windows-Kernel-WHEA",
  L"Microsoft-Windows-CodeIntegrity",
  L"Microsoft-Windows-DeviceGuard",
  L"Microsoft-Windows-Ntfs",
  L"Microsoft-Windows-TPM-WMI",
  L"Microsoft-Windows-Security-Auditing",
  L"Microsoft-Windows-Security-Mitigations",
  L"Microsoft-Windows-Eventlog",
  L"Microsoft-Windows-Wininit",
  L"Microsoft-Windows-Winlogon",
  L"Microsoft-Windows-PowerShell",
  L"Microsoft-Windows-TaskScheduler",
  L"Microsoft-Windows-GroupPolicy",
  L"Microsoft-Windows-WindowsUpdateClient",
  L"Microsoft-Windows-Windows Defender",
  L"Microsoft-Windows-Windows Firewall With Advanced Security",
  L"Microsoft-Windows-NetworkProfile",
  L"Microsoft-Windows-DHCP-Client",
  L"Microsoft-Windows-DNS-Client",
  L"Microsoft-Windows-DriverFrameworks-UserMode",
  L"Microsoft-Windows-Storage-Storport",
  L"Microsoft-Windows-VolumeSnapshot-Driver",
  L"Microsoft-Windows-Diagnostics-Performance",
  L"Microsoft-Windows-AppLocker",
  L"Microsoft-Windows-BitLocker-API",
  L"Microsoft-Windows-CAPI2",
  L"Microsoft-Windows-WMI-Activity",
  L"Service Control Manager",
};

const UINT g_evt_publisher_count = RTL_NUMBER_OF(g_evt_publishers);

static LONG g_logs_dir_ready;

void EvtEnsureLogsDir(void)
{
  if (InterlockedCompareExchange(&g_logs_dir_ready, 1, 0) != 0) {
    return;
  }
  WCHAR dir[MAX_PATH] = {};
  UINT n = GetSystemDirectoryW(dir, MAX_PATH - 16);
  if (!n || n >= MAX_PATH - 16) {
    return;
  }
  wcscat(dir, L"\\winevt");
  CreateDirectoryW(dir, nullptr);
  wcscat(dir, L"\\Logs");
  CreateDirectoryW(dir, nullptr);
}

int EvtFindChannel(LPCWSTR path)
{
  for (UINT i = 0; i < g_evt_channel_count; i++) {
    if (!_wcsicmp(path, g_evt_channels[i])) {
      return (int)i;
    }
  }
  return -1;
}

static BOOL known_channel(LPCWSTR path)
{
    return EvtFindChannel(path) >= 0;
}

/* the path of a query is kept for the questions about it. */
static void keep_path(EVT_HANDLE handle, LPCWSTR path, BOOL file)
{
    OBJECT *object = EvtLookupObject(handle, OBJ_FREE);
    if (!object || !path)
        return;
    SIZE_T size = (wcslen(path) + 1) * sizeof(WCHAR);
    object->path = HeapAlloc(GetProcessHeap(), 0, size);
    if (object->path)
        memcpy(object->path, path, size);
    object->file = file;
}

/* null is the local session; a remote one has nothing to talk to. */
DWORD EvtCheckSession(EVT_HANDLE session)
{
    if (!session)
        return ERROR_SUCCESS;
    OBJECT *object = EvtLookupObject(session, OBJ_SESSION);
    if (!object)
        return ERROR_INVALID_HANDLE;
    return object->remote ? RPC_S_SERVER_UNAVAILABLE : ERROR_SUCCESS;
}

DWORD EvtCheckSource(LPCWSTR path, BOOL file)
{
    if (file) {
        if (!path)
            return ERROR_INVALID_PARAMETER;
        return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
    }
    if (path && !known_channel(path))
        return ERROR_EVT_CHANNEL_NOT_FOUND;
    return ERROR_SUCCESS;
}

EVT_HANDLE WINAPI EvtOpenSession(int login_class, PVOID login, DWORD timeout, DWORD flags)
{
    if (!login || flags || login_class != 1)
        return EvtFailHandle(ERROR_INVALID_PARAMETER);
    return EvtCreateObject(OBJ_SESSION, TRUE);
}

EVT_HANDLE WINAPI EvtQuery(
  EVT_HANDLE session, LPCWSTR path, LPCWSTR query, DWORD flags)
{
  if (!flags || (flags & ~0x1303u)) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  if ((flags & 3) == 3 || (flags & 0x300) == 0x300) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  EvtEnsureLogsDir();
  DWORD error = EvtCheckSession(session);
  if (!error) {
    error = EvtCheckSource(path, (flags & EvtQueryFilePath) != 0);
  }
  if (error) {
    return EvtFailHandle(error);
  }
  EVT_HANDLE handle = EvtCreateObject(OBJ_RESULTS, FALSE);
  if (!handle) {
    return nullptr;
  }
  keep_path(handle, path, (flags & EvtQueryFilePath) != 0);
  OBJECT *obj = EvtLookupObject(handle, OBJ_RESULTS);
  if (obj && path && !(flags & EvtQueryFilePath)) {
    QUERY_STATE *qs =
      HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*qs));
    if (qs) {
      qs->channel = EvtFindChannel(path);
      qs->reverse = (flags & EvtQueryReverseDirection) != 0;
      qs->has_id_filter = parse_query_event_id(query, &qs->filter_id);
      for (UINT i = 0; i < RTL_NUMBER_OF(g_boot_events); i++) {
        if (_wcsicmp(g_boot_events[i].channel, path) != 0) {
          continue;
        }
        if (qs->has_id_filter && g_boot_events[i].event_id != qs->filter_id) {
          continue;
        }
        if (qs->count < RTL_NUMBER_OF(qs->indices)) {
          qs->indices[qs->count++] = i;
        }
      }
      if (qs->reverse && qs->count > 1) {
        for (DWORD i = 0; i < qs->count / 2; i++) {
          UINT tmp = qs->indices[i];
          qs->indices[i] = qs->indices[qs->count - 1 - i];
          qs->indices[qs->count - 1 - i] = tmp;
        }
      }
      obj->data = qs;
    }
  }
  SetLastError(ERROR_SUCCESS);
  return handle;
}

BOOL WINAPI EvtNext(
  EVT_HANDLE results, DWORD size, PEVT_HANDLE events, DWORD timeout,
  DWORD flags, PDWORD returned)
{
  (void)timeout;
  (void)flags;
  if (!returned || (size && !events)) {
    return EvtFail(ERROR_INVALID_PARAMETER);
  }
  *returned = 0;
  OBJECT *obj = EvtLookupObject(results, OBJ_RESULTS);
  if (!obj) {
    if (!EvtLookupObject(results, OBJ_SUBSCRIPTION)) {
      return EvtFail(ERROR_INVALID_HANDLE);
    }
    return EvtFail(ERROR_NO_MORE_ITEMS);
  }
  QUERY_STATE *qs = (QUERY_STATE *)obj->data;
  if (!qs || qs->pos >= qs->count) {
    return EvtFail(ERROR_NO_MORE_ITEMS);
  }
  DWORD out = 0;
  while (out < size && qs->pos < qs->count) {
    EVT_HANDLE eh = EvtCreateObject(OBJ_EVENT, FALSE);
    if (!eh) {
      break;
    }
    OBJECT *eo = EvtLookupObject(eh, OBJ_EVENT);
    EVENT_STATE *es =
      HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*es));
    if (!eo || !es) {
      HeapFree(GetProcessHeap(), 0, es);
      EvtClose(eh);
      break;
    }
    UINT gidx = qs->indices[qs->pos++];
    es->global_index = gidx;
    es->record_id = record_id_for(gidx);
    eo->data = es;
    events[out++] = eh;
  }
  *returned = out;
  if (!out) {
    return EvtFail(ERROR_NO_MORE_ITEMS);
  }
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

BOOL WINAPI EvtSeek(
  EVT_HANDLE results, LONGLONG position, EVT_HANDLE bookmark, DWORD timeout,
  DWORD flags)
{
  (void)timeout;
  OBJECT *obj = EvtLookupObject(results, OBJ_RESULTS);
  if (!obj) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  if (bookmark && !EvtLookupObject(bookmark, OBJ_BOOKMARK)) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  QUERY_STATE *qs = (QUERY_STATE *)obj->data;
  if (qs) {
    LONGLONG base = 0;
    DWORD origin = flags & 7u;
    if (origin == 1) {
      base = 0;
    }
    else if (origin == 2) {
      base = (LONGLONG)qs->count;
    }
    else if (origin == 3) {
      base = (LONGLONG)qs->pos;
    }
    LONGLONG target = base + position;
    if (target < 0) {
      target = 0;
    }
    if (target > (LONGLONG)qs->count) {
      target = (LONGLONG)qs->count;
    }
    qs->pos = (DWORD)target;
  }
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

BOOL WINAPI EvtClose(EVT_HANDLE handle)
{
  OBJECT *object = EvtLookupObject(handle, OBJ_FREE);
  if (!object) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  HeapFree(GetProcessHeap(), 0, object->path);
  HeapFree(GetProcessHeap(), 0, object->data);
  AcquireSRWLockExclusive(&g_lock);
  memset(object, 0, sizeof(*object));
  ReleaseSRWLockExclusive(&g_lock);
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

BOOL WINAPI EvtCancel(EVT_HANDLE handle)
{
  if (handle && !EvtLookupObject(handle, OBJ_FREE)) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

EVT_HANDLE WINAPI EvtCreateRenderContext(
  DWORD count, LPCWSTR *paths, DWORD flags)
{
  if (flags > EvtRenderContextUser) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  if (flags != EvtRenderContextValues ? paths || count : count && !paths) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  EVT_HANDLE h = EvtCreateObject(OBJ_CONTEXT, FALSE);
  if (h) {
    OBJECT *obj = EvtLookupObject(h, OBJ_CONTEXT);
    CONTEXT_STATE *cs =
      HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*cs));
    if (obj && cs) {
      cs->flags = flags;
      obj->data = cs;
    }
  }
  return h;
}

BOOL WINAPI EvtRender(
  EVT_HANDLE context, EVT_HANDLE fragment, DWORD flags, DWORD size,
  PVOID buffer, PDWORD used, PDWORD count)
{
  if (flags == EvtRenderEventValues) {
    OBJECT *co = context ? EvtLookupObject(context, OBJ_CONTEXT) : nullptr;
    if (!context || !co) {
      return EvtFail(context ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER);
    }
    OBJECT *eo = EvtLookupObject(fragment, OBJ_EVENT);
    if (!eo || !eo->data) {
      return EvtFail(ERROR_INVALID_HANDLE);
    }
    const CONTEXT_STATE *cs = (const CONTEXT_STATE *)co->data;
    if (cs && cs->flags == EvtRenderContextUser) {
      if (used) {
        *used = 0;
      }
      if (count) {
        *count = 0;
      }
      SetLastError(ERROR_SUCCESS);
      return TRUE;
    }
    return render_event_values(
      (const EVENT_STATE *)eo->data, size, buffer, used, count);
  }
  if (flags > EvtRenderBookmark || context) {
    return EvtFail(ERROR_INVALID_PARAMETER);
  }
  if (flags == EvtRenderEventXml) {
    OBJECT *eo = EvtLookupObject(fragment, OBJ_EVENT);
    if (!eo || !eo->data) {
      return EvtFail(ERROR_INVALID_HANDLE);
    }
    return render_event_xml(
      (const EVENT_STATE *)eo->data, size, buffer, used, count);
  }
  OBJECT *bo = EvtLookupObject(fragment, OBJ_BOOKMARK);
  if (!bo) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  static const WCHAR xml[] = L"<BookmarkList>\r\n</BookmarkList>";
  if (used) {
    *used = sizeof(xml);
  }
  if (count) {
    *count = 0;
  }
  if (size < sizeof(xml) || !buffer) {
    return EvtFail(ERROR_INSUFFICIENT_BUFFER);
  }
  memcpy(buffer, xml, sizeof(xml));
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

EVT_HANDLE WINAPI EvtCreateBookmark(LPCWSTR xml)
{
  (void)xml;
  EVT_HANDLE h = EvtCreateObject(OBJ_BOOKMARK, FALSE);
  if (h) {
    OBJECT *obj = EvtLookupObject(h, OBJ_BOOKMARK);
    BOOKMARK_STATE *bs =
      HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*bs));
    if (obj && bs) {
      obj->data = bs;
    }
  }
  return h;
}

BOOL WINAPI EvtUpdateBookmark(EVT_HANDLE bookmark, EVT_HANDLE event)
{
  OBJECT *bo = EvtLookupObject(bookmark, OBJ_BOOKMARK);
  OBJECT *eo = EvtLookupObject(event, OBJ_EVENT);
  if (!bo || !eo || !eo->data) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  if (bo->data) {
    ((BOOKMARK_STATE *)bo->data)->record_id =
      ((const EVENT_STATE *)eo->data)->record_id;
  }
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

EVT_HANDLE WINAPI EvtSubscribe(
  EVT_HANDLE session, HANDLE signal, LPCWSTR path, LPCWSTR query,
  EVT_HANDLE bookmark, PVOID context, EVT_SUBSCRIBE_CALLBACK callback,
  DWORD flags)
{
  (void)query;
  (void)context;
  DWORD origin = flags & EvtSubscribeOriginMask;
  if (!origin ||
      (flags & ~(EvtSubscribeOriginMask | EvtSubscribeTolerateQueryErrors |
                 EvtSubscribeStrict))) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  EvtEnsureLogsDir();
  if (!signal == !callback) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  if ((origin == EvtSubscribeStartAfterBookmark) != (bookmark != nullptr)) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  if (bookmark && !EvtLookupObject(bookmark, OBJ_BOOKMARK)) {
    return EvtFailHandle(ERROR_INVALID_HANDLE);
  }
  DWORD error = EvtCheckSession(session);
  if (!error) {
    error = EvtCheckSource(path, FALSE);
  }
  if (error) {
    return EvtFailHandle(error);
  }
  EVT_HANDLE handle = EvtCreateObject(OBJ_SUBSCRIPTION, FALSE);
  if (handle) {
    keep_path(handle, path, FALSE);
  }
  return handle;
}

EVT_HANDLE WINAPI EvtOpenLog(EVT_HANDLE session, LPCWSTR path, DWORD flags)
{
  if (!path || (flags != EvtQueryChannelPath && flags != EvtQueryFilePath)) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  EvtEnsureLogsDir();
  DWORD error = EvtCheckSession(session);
  if (!error) {
    error = EvtCheckSource(path, flags == EvtQueryFilePath);
  }
  if (error) {
    return EvtFailHandle(error);
  }
  EVT_HANDLE handle = EvtCreateObject(OBJ_LOG, FALSE);
  if (handle) {
    keep_path(handle, path, flags == EvtQueryFilePath);
    OBJECT *obj = EvtLookupObject(handle, OBJ_LOG);
    if (obj && flags == EvtQueryChannelPath) {
      obj->channel = EvtFindChannel(path);
    }
  }
  return handle;
}

BOOL WINAPI EvtGetLogInfo(
  EVT_HANDLE log, int property, DWORD size, EVT_VARIANT *value, PDWORD used)
{
  OBJECT *obj = EvtLookupObject(log, OBJ_LOG);
  if (!obj) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  if (!used || property < 0 || property > 7) {
    return EvtFail(ERROR_INVALID_PARAMETER);
  }
  *used = sizeof(EVT_VARIANT);
  if (size < sizeof(EVT_VARIANT) || !value) {
    return EvtFail(ERROR_INSUFFICIENT_BUFFER);
  }
  memset(value, 0, sizeof(*value));
  DWORD cnt = obj->path ? channel_event_count(obj->path) : 0;
  ULONGLONG bt = boot_filetime();
  switch (property) {
  case 0:
  case 1:
  case 2:
    value->Type = 17;
    value->UInt64Val = cnt ? bt : 0;
    break;
  case 3:
    value->Type = 10;
    value->UInt64Val = cnt ? 69632ull : 0;
    break;
  case 4:
    value->Type = 8;
    value->UInt32Val = cnt ? 0x20u : 0;
    break;
  case 5:
    value->Type = 10;
    value->UInt64Val = cnt;
    break;
  case 6:
    value->Type = 10;
    value->UInt64Val = cnt ? 1ull : 0;
    break;
  case 7:
    value->Type = 13;
    value->BooleanVal = FALSE;
    break;
  default:
    value->Type = 10;
    break;
  }
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

DWORD WINAPI EvtGetExtendedStatus(DWORD size, LPWSTR buffer, PDWORD used)
{
    if (!used)
        return ERROR_INVALID_PARAMETER;
    *used = 1;
    if (!buffer || !size)
        return ERROR_INSUFFICIENT_BUFFER;
    buffer[0] = 0;
    return ERROR_SUCCESS;
}
