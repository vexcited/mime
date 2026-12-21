#include "services.h"
#include <mime/win32/rpc.h>
#include <mime/win32/rpcndr.h>

#define RPC_C_AUTHN_WINNT_ 10
#define RPC_C_AUTHN_DEFAULT_LOCAL_ 20

#define WEVT_ERROR_EVT_CHANNEL_NOT_FOUND 15007u
#define WEVT_ERROR_EVT_PUBLISHER_NOT_FOUND 15002u
#define WEVT_ERROR_EVT_MESSAGE_NOT_FOUND 15027u
#define WEVT_ERROR_NO_MORE_ITEMS 259u
#define WEVT_ERROR_CANCELLED 1223u
#define WEVT_ERROR_NOT_FOUND 1168u

#define WEVT_MAGIC 0x54564557u

enum {
  WEVT_VAR_NULL = 0,
  WEVT_VAR_BOOLEAN = 1,
  WEVT_VAR_UINT32 = 2,
  WEVT_VAR_UINT64 = 3,
  WEVT_VAR_STRING = 4,
  WEVT_VAR_GUID = 5,
  WEVT_VAR_STRING_ARRAY = 9,
};

enum {
  WEVT_LOG_CREATION_TIME = 0,
  WEVT_LOG_LAST_ACCESS_TIME = 1,
  WEVT_LOG_LAST_WRITE_TIME = 2,
  WEVT_LOG_FILE_SIZE = 3,
  WEVT_LOG_ATTRIBUTES = 4,
  WEVT_LOG_NUMBER_OF_RECORDS = 5,
  WEVT_LOG_OLDEST_RECORD = 6,
  WEVT_LOG_FULL = 7,
};

enum {
  WEVT_EVT_TYPE_NULL = 0,
  WEVT_EVT_TYPE_UINT32 = 8,
  WEVT_EVT_TYPE_UINT64 = 10,
  WEVT_EVT_TYPE_BOOLEAN = 13,
  WEVT_EVT_TYPE_FILETIME = 17,
};

typedef struct WEVT_RPC_INFO {
  unsigned long Error;
  unsigned long SubErr;
  unsigned long SubErrParam;
} WEVT_RPC_INFO;

typedef struct WEVT_QUERY_CHANNEL_INFO {
  unsigned short *Name;
  unsigned long Status;
  unsigned long Pad;
} WEVT_QUERY_CHANNEL_INFO;

typedef struct WEVT_STRING_ARRAY {
  unsigned long Count;
  unsigned long Pad;
  unsigned short **Ptr;
} WEVT_STRING_ARRAY;

typedef struct WEVT_RPC_VARIANT {
  unsigned long Type;
  unsigned long Count;
  union {
    int BoolVal;
    unsigned long Uint32Val;
    unsigned long long Uint64Val;
    unsigned short *StringVal;
    GUID *GuidVal;
    WEVT_STRING_ARRAY StringArray;
  };
} WEVT_RPC_VARIANT;

typedef struct WEVT_RPC_VARIANT_LIST {
  unsigned long Count;
  unsigned long Pad;
  WEVT_RPC_VARIANT *Props;
} WEVT_RPC_VARIANT_LIST;

typedef struct WEVT_LOCAL_VARIANT {
  unsigned long long Value;
  unsigned long Count;
  unsigned long Type;
} WEVT_LOCAL_VARIANT;

_Static_assert(sizeof(WEVT_RPC_INFO) == 12, "WEVT_RPC_INFO size");
_Static_assert(sizeof(WEVT_RPC_VARIANT) == 24, "WEVT_RPC_VARIANT size");
_Static_assert(
  sizeof(WEVT_RPC_VARIANT_LIST) == 16,
  "WEVT_RPC_VARIANT_LIST size"
);

#define WEVT_MAX_CHANNELS 48u
#define WEVT_OBJ_MAX_RECS 256u

typedef struct WEVT_OBJECT {
  DWORD Magic;
  struct WEVT_OBJECT *Peer;
  struct WEVT_OBJECT *SubNext;
  PRPC_ASYNC_STATE PendingWait;
  BOOL Cancelled;
  BOOL Reverse;
  BOOL IsSub;
  int Channel;
  int Publisher;
  DWORD Pos;
  DWORD Count;
  ULONGLONG LastRecordId;
  ULONGLONG LastByCh[WEVT_MAX_CHANNELS];
  WCHAR Query[256];
  UINT Indices[64];
  int RecChannels[WEVT_OBJ_MAX_RECS];
  ULONGLONG RecordIds[WEVT_OBJ_MAX_RECS];
} WEVT_OBJECT;

extern void *WINAPI MIDL_user_allocate(size_t size);
extern void WINAPI MIDL_user_free(void *p);

static CRITICAL_SECTION g_wevt_lock;
static CONDITION_VARIABLE g_wevt_cv;
static WEVT_OBJECT *g_wevt_subs;

static const BYTE g_wevt_sd[] = {
  0x01, 0x00, 0x04, 0x80, 0x14, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00,
  0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x12, 0x00, 0x00, 0x00,
  0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x12, 0x00, 0x00, 0x00,
  0x02, 0x00, 0x60, 0x00, 0x04, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x14, 0x00, 0x01, 0x00, 0x1f, 0x00, 0x01, 0x01, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x05, 0x12, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x18, 0x00, 0x01, 0x00, 0x1f, 0x00, 0x01, 0x02, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x05, 0x20, 0x00, 0x00, 0x00, 0x20, 0x02, 0x00, 0x00,
  0x00, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x18, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x02, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x0f, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
};

static const LPCWSTR g_wevt_channels[] = {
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

static const LPCWSTR g_wevt_publishers[] = {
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
  L"EventLog",
  L"Microsoft-Windows-User Profiles Service",
  L"Microsoft-Windows-Security-SPP",
};

typedef struct {
  LPCWSTR channel;
  LPCWSTR provider;
  GUID guid;
  DWORD event_id;
  BYTE level;
  WORD task;
  DWORD offset_ms;
  LPCWSTR data;
} WEVT_BOOT_EVENT;

static const WEVT_BOOT_EVENT g_wevt_boot_events[] = {
  {
    L"System", L"Microsoft-Windows-Kernel-General",
    {0xa68ca8b7, 0x004f, 0xd7b6, {0xa6, 0x98, 0x07, 0xe2, 0xde, 0x0f, 0x1f, 0x5d}},
    12, 4, 1, 0, L"The operating system started.",
  },
  {
    L"System", L"EventLog",
    {0xfc65ddd8, 0xd6ef, 0x4962, {0x83, 0xd5, 0x6e, 0x5c, 0xfe, 0x9c, 0xe1, 0x48}},
    6009, 4, 0, 450, L"Microsoft (R) Windows (R) 10.00.26300 Multiprocessor Free.",
  },
  {
    L"System", L"EventLog",
    {0xfc65ddd8, 0xd6ef, 0x4962, {0x83, 0xd5, 0x6e, 0x5c, 0xfe, 0x9c, 0xe1, 0x48}},
    6005, 4, 0, 460, L"The Event log service was started.",
  },
  {
    L"System", L"Service Control Manager",
    {0x555908d1, 0xa6d7, 0x4695, {0x8e, 0x1e, 0x26, 0x93, 0x1d, 0x20, 0x12, 0xf4}},
    7036, 4, 0, 920, L"Windows Event Log entered the running state.",
  },
  {
    L"System", L"Service Control Manager",
    {0x555908d1, 0xa6d7, 0x4695, {0x8e, 0x1e, 0x26, 0x93, 0x1d, 0x20, 0x12, 0xf4}},
    7036, 4, 0, 1180, L"Security Center entered the running state.",
  },
  {
    L"Security", L"Microsoft-Windows-Security-Auditing",
    {0x54849625, 0x5478, 0x4994, {0xa5, 0xba, 0x3e, 0x3b, 0x03, 0x28, 0xc3, 0x0d}},
    4608, 0, 12288, 350, L"Windows is starting up.",
  },
  {
    L"Security", L"Microsoft-Windows-Security-Auditing",
    {0x54849625, 0x5478, 0x4994, {0xa5, 0xba, 0x3e, 0x3b, 0x03, 0x28, 0xc3, 0x0d}},
    4624, 0, 12544, 850, L"An account was successfully logged on.",
  },
  {
    L"Application", L"Microsoft-Windows-User Profiles Service",
    {0x89b1e9f0, 0x5aff, 0x44a6, {0x9b, 0x44, 0x0a, 0x07, 0xa7, 0xce, 0x58, 0x45}},
    1531, 4, 0, 1250, L"The User Profile Service has started successfully.",
  },
  {
    L"Application", L"Microsoft-Windows-Security-SPP",
    {0xe23b33b0, 0xc8c9, 0x472c, {0xa5, 0xf9, 0xf2, 0xbd, 0xfe, 0xa0, 0xf1, 0x56}},
    900, 4, 0, 1340, L"The Software Protection service is starting.",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational", L"Microsoft-Windows-Kernel-Boot",
    {0x15ca44ff, 0x4d7a, 0x4baa, {0xbb, 0xa5, 0x09, 0x98, 0x95, 0x5e, 0x53, 0x1e}},
    18, 4, 18, 40, L"Boot options initialized.",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational", L"Microsoft-Windows-Kernel-Boot",
    {0x15ca44ff, 0x4d7a, 0x4baa, {0xbb, 0xa5, 0x09, 0x98, 0x95, 0x5e, 0x53, 0x1e}},
    20, 4, 20, 80, L"Last shutdown status succeeded.",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational", L"Microsoft-Windows-Kernel-Boot",
    {0x15ca44ff, 0x4d7a, 0x4baa, {0xbb, 0xa5, 0x09, 0x98, 0x95, 0x5e, 0x53, 0x1e}},
    27, 4, 27, 110, L"Boot type 0x0.",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational", L"Microsoft-Windows-Kernel-Boot",
    {0x15ca44ff, 0x4d7a, 0x4baa, {0xbb, 0xa5, 0x09, 0x98, 0x95, 0x5e, 0x53, 0x1e}},
    32, 4, 32, 140, L"Bootmenu policy Standard.",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational", L"Microsoft-Windows-Kernel-Boot",
    {0x15ca44ff, 0x4d7a, 0x4baa, {0xbb, 0xa5, 0x09, 0x98, 0x95, 0x5e, 0x53, 0x1e}},
    153, 4, 153, 180, L"Virtualization-based security policy evaluated.",
  },
  {
    L"Microsoft-Windows-CodeIntegrity/Operational", L"Microsoft-Windows-CodeIntegrity",
    {0x4ee76bd8, 0x3cf4, 0x44a0, {0xa0, 0xac, 0x39, 0x37, 0x64, 0x3e, 0x37, 0xa3}},
    3099, 4, 1, 220, L"Code Integrity initialized.",
  },
  {
    L"Microsoft-Windows-CodeIntegrity/Operational", L"Microsoft-Windows-CodeIntegrity",
    {0x4ee76bd8, 0x3cf4, 0x44a0, {0xa0, 0xac, 0x39, 0x37, 0x64, 0x3e, 0x37, 0xa3}},
    3101, 4, 1, 260, L"Code Integrity policy refreshed.",
  },
  {
    L"Microsoft-Windows-TPM-WMI/Operational", L"Microsoft-Windows-TPM-WMI",
    {0x7d5387b0, 0xcbe0, 0x11da, {0xa9, 0x4d, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66}},
    1796, 4, 0, 610, L"TPM 2.0 device ready.",
  },
  {
    L"Microsoft-Windows-TPM-WMI/Operational", L"Microsoft-Windows-TPM-WMI",
    {0x7d5387b0, 0xcbe0, 0x11da, {0xa9, 0x4d, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66}},
    1801, 4, 0, 640, L"TPM endorsement key verified.",
  },
  {
    L"Microsoft-Windows-DeviceGuard/Operational", L"Microsoft-Windows-DeviceGuard",
    {0xf71e6700, 0x1e4b, 0x4b64, {0x9a, 0x4e, 0x64, 0xc2, 0x65, 0x37, 0x80, 0x33}},
    7000, 4, 0, 700, L"Device Guard status recorded.",
  },
};

#define WEVT_STORE_MAX_PER_CH 256u
#define WEVT_MAX_NOTIFIES 64u
#define EVLOG_RECORD_SIGNATURE 0x654C664Cu
#define EVLOG_SEQUENTIAL_READ 0x0001u
#define EVLOG_SEEK_READ 0x0002u
#define EVLOG_FORWARDS_READ 0x0004u
#define EVLOG_BACKWARDS_READ 0x0008u
#define EVLOG_PROCESS_DUP_HANDLE 0x0040u
#define EVLOG_EVENT_MODIFY_STATE 0x0002u

extern DWORD RunServiceHostPid(const WCHAR *name);

typedef struct WEVT_RECORD {
  ULONGLONG RecordId;
  ULONGLONG TimeFileTime;
  DWORD EventId;
  WORD EventType;
  WORD EventCategory;
  BYTE Level;
  DWORD Pid;
  DWORD Tid;
  GUID ProviderGuid;
  WCHAR Provider[64];
  WORD NumStrings;
  DWORD StringsChars;
  WCHAR Strings[256];
  WCHAR DataText[256];
  DWORD RawDataLen;
  BYTE RawData[128];
} WEVT_RECORD;

_Static_assert(
  RTL_NUMBER_OF(g_wevt_channels) <= WEVT_MAX_CHANNELS,
  "WEVT_MAX_CHANNELS too small"
);

typedef struct WEVT_CH_STORE {
  WEVT_RECORD *Items;
  DWORD Count;
  DWORD Cap;
  ULONGLONG NextRecord;
} WEVT_CH_STORE;

typedef struct WEVT_NOTIFY_ENTRY {
  BOOL Used;
  DWORD Id;
  int Channel;
  HANDLE Event;
} WEVT_NOTIFY_ENTRY;

static WEVT_CH_STORE g_wevt_store[RTL_NUMBER_OF(g_wevt_channels)];
static WEVT_NOTIFY_ENTRY g_wevt_notifies[WEVT_MAX_NOTIFIES];
static DWORD g_wevt_notify_seq;
static BOOL g_wevt_store_ready;

static ULONGLONG wevt_boot_filetime(void)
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

static ULONGLONG wevt_now_filetime(void)
{
  FILETIME ft = {};
  GetSystemTimeAsFileTime(&ft);
  return ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

static DWORD wevt_ft_to_unix(ULONGLONG ft)
{
  const ULONGLONG epoch = 116444736000000000ULL;
  if (ft <= epoch) {
    return 1700000000u;
  }
  return (DWORD)((ft - epoch) / 10000000ULL);
}

static BYTE wevt_type_to_level(WORD type)
{
  switch (type) {
    case 1:
      return 2;
    case 2:
      return 3;
    case 8:
    case 16:
      return 0;
    default:
      return 4;
  }
}

static WORD wevt_level_to_type(BYTE level, int ch_idx)
{
  if (ch_idx == 3) {
    return 8;
  }
  switch (level) {
    case 1:
    case 2:
      return 1;
    case 3:
      return 2;
    default:
      return 4;
  }
}

static int find_channel(const unsigned short *name);

static void wevt_signal_notifies_locked(int ch_idx)
{
  for (DWORD i = 0; i < WEVT_MAX_NOTIFIES; i++) {
    if (g_wevt_notifies[i].Used && g_wevt_notifies[i].Channel == ch_idx &&
        g_wevt_notifies[i].Event) {
      SetEvent(g_wevt_notifies[i].Event);
    }
  }
  WakeAllConditionVariable(&g_wevt_cv);
}

static void wevt_wake_rpc_subs_locked(int ch_idx, PRPC_ASYNC_STATE *wakes,
                                      DWORD *wake_cnt, DWORD max_wakes)
{
  for (WEVT_OBJECT *s = g_wevt_subs; s && *wake_cnt < max_wakes; s = s->SubNext) {
    if (s->Magic != WEVT_MAGIC || s->Cancelled || !s->PendingWait) {
      continue;
    }
    if (s->Channel < 0 || s->Channel == ch_idx) {
      wakes[(*wake_cnt)++] = s->PendingWait;
      s->PendingWait = nullptr;
    }
  }
}

static WEVT_RECORD *wevt_append_locked(
  int ch_idx,
  ULONGLONG ft,
  LPCWSTR provider,
  const GUID *guid,
  DWORD event_id,
  WORD event_type,
  BYTE level,
  WORD category,
  DWORD pid,
  DWORD tid,
  WORD num_strings,
  const WCHAR *strings_flat,
  DWORD strings_chars,
  LPCWSTR data_text,
  const BYTE *raw_data,
  DWORD raw_len,
  BOOL signal_watchers
)
{
  if (ch_idx < 0 || (SIZE_T)ch_idx >= RTL_NUMBER_OF(g_wevt_store)) {
    return nullptr;
  }
  WEVT_CH_STORE *st = &g_wevt_store[ch_idx];
  if (st->Count >= WEVT_STORE_MAX_PER_CH) {
    memmove(st->Items, st->Items + 1, (st->Count - 1) * sizeof(WEVT_RECORD));
    st->Count--;
  }
  else if (st->Count == st->Cap) {
    DWORD cap = st->Cap ? st->Cap * 2 : 16;
    if (cap > WEVT_STORE_MAX_PER_CH) {
      cap = WEVT_STORE_MAX_PER_CH;
    }
    WEVT_RECORD *grown = SvcAllocZero(cap * sizeof(WEVT_RECORD));
    if (!grown) {
      return nullptr;
    }
    if (st->Items) {
      memcpy(grown, st->Items, st->Count * sizeof(WEVT_RECORD));
      SvcFree(st->Items);
    }
    st->Items = grown;
    st->Cap = cap;
  }

  WEVT_RECORD *r = &st->Items[st->Count++];
  memset(r, 0, sizeof(*r));
  r->RecordId = ++st->NextRecord;
  r->TimeFileTime = ft;
  r->EventId = event_id;
  r->EventType = event_type;
  r->Level = level;
  r->EventCategory = category;
  r->Pid = pid;
  r->Tid = tid;
  if (guid) {
    r->ProviderGuid = *guid;
  }
  if (provider && provider[0]) {
    SIZE_T n = wcslen(provider);
    if (n >= RTL_NUMBER_OF(r->Provider)) {
      n = RTL_NUMBER_OF(r->Provider) - 1;
    }
    memcpy(r->Provider, provider, n * sizeof(WCHAR));
    r->Provider[n] = 0;
  }
  if (num_strings && strings_flat && strings_chars) {
    DWORD copy = strings_chars;
    if (copy > RTL_NUMBER_OF(r->Strings)) {
      copy = RTL_NUMBER_OF(r->Strings);
    }
    memcpy(r->Strings, strings_flat, copy * sizeof(WCHAR));
    r->Strings[RTL_NUMBER_OF(r->Strings) - 1] = 0;
    r->NumStrings = num_strings;
    r->StringsChars = copy;
  }
  if (data_text && data_text[0]) {
    SIZE_T n = wcslen(data_text);
    if (n >= RTL_NUMBER_OF(r->DataText)) {
      n = RTL_NUMBER_OF(r->DataText) - 1;
    }
    memcpy(r->DataText, data_text, n * sizeof(WCHAR));
    r->DataText[n] = 0;
  }
  else if (r->NumStrings && r->StringsChars) {
    DWORD out = 0;
    const WCHAR *p = r->Strings;
    const WCHAR *end = r->Strings + r->StringsChars;
    for (WORD i = 0; i < r->NumStrings && p < end &&
                     out + 1 < RTL_NUMBER_OF(r->DataText);
         i++) {
      if (i && out + 2 < RTL_NUMBER_OF(r->DataText)) {
        r->DataText[out++] = L' ';
      }
      while (p < end && *p && out + 1 < RTL_NUMBER_OF(r->DataText)) {
        r->DataText[out++] = *p++;
      }
      while (p < end && *p) {
        p++;
      }
      if (p < end) {
        p++;
      }
    }
    r->DataText[out] = 0;
  }
  if (raw_data && raw_len) {
    DWORD copy = raw_len > sizeof(r->RawData) ? (DWORD)sizeof(r->RawData) : raw_len;
    memcpy(r->RawData, raw_data, copy);
    r->RawDataLen = copy;
  }
  if (signal_watchers) {
    wevt_signal_notifies_locked(ch_idx);
    PRPC_ASYNC_STATE wakes[16];
    DWORD wake_cnt = 0;
    wevt_wake_rpc_subs_locked(ch_idx, wakes, &wake_cnt, RTL_NUMBER_OF(wakes));
    for (DWORD wi = 0; wi < wake_cnt; wi++) {
      unsigned long reply = ERROR_SUCCESS;
      RpcAsyncCompleteCall(wakes[wi], &reply);
    }
  }
  return r;
}

static void wevt_init_store_locked(void)
{
  if (g_wevt_store_ready) {
    return;
  }
  g_wevt_store_ready = TRUE;
  ULONGLONG boot = wevt_boot_filetime();
  for (SIZE_T i = 0; i < RTL_NUMBER_OF(g_wevt_boot_events); i++) {
    const WEVT_BOOT_EVENT *e = &g_wevt_boot_events[i];
    int ch = find_channel((const unsigned short *)e->channel);
    if (ch < 0) {
      continue;
    }
    DWORD evlog_pid = RunServiceHostPid(L"EventLog");
    DWORD pid = wcsstr(e->provider, L"Kernel")
      ? 4u
      : (_wcsicmp(e->provider, L"Service Control Manager") == 0
          ? GetCurrentProcessId()
          : (evlog_pid ? evlog_pid : GetCurrentProcessId()));
    DWORD tid = wcsstr(e->provider, L"Kernel") ? 8u : GetCurrentThreadId();
    WCHAR flat[256] = {};
    DWORD flat_chars = 0;
    WORD nstr = 0;
    if (e->data && e->data[0]) {
      SIZE_T n = wcslen(e->data);
      if (n >= RTL_NUMBER_OF(flat)) {
        n = RTL_NUMBER_OF(flat) - 1;
      }
      memcpy(flat, e->data, n * sizeof(WCHAR));
      flat[n] = 0;
      flat_chars = (DWORD)(n + 1);
      nstr = 1;
    }
    wevt_append_locked(
      ch, boot + (ULONGLONG)e->offset_ms * 10000ull, e->provider, &e->guid,
      e->event_id, wevt_level_to_type(e->level, ch), e->level, e->task,
      pid, tid, nstr, flat, flat_chars, e->data, nullptr, 0, FALSE
    );
  }
}

static int find_publisher(const unsigned short *name)
{
  if (!name || !*name) {
    return -1;
  }
  for (SIZE_T i = 0; i < RTL_NUMBER_OF(g_wevt_publishers); i++) {
    if (_wcsicmp((const WCHAR *)name, g_wevt_publishers[i]) == 0) {
      return (int)i;
    }
  }
  return -1;
}

static int find_channel(const unsigned short *name)
{
  if (!name || !*name) {
    return -1;
  }
  for (SIZE_T i = 0; i < RTL_NUMBER_OF(g_wevt_channels); i++) {
    if (_wcsicmp((const WCHAR *)name, g_wevt_channels[i]) == 0) {
      return (int)i;
    }
  }
  return -1;
}

static unsigned short *wevt_copy_str(const WCHAR *text)
{
  SIZE_T bytes = (wcslen(text) + 1) * sizeof(WCHAR);
  unsigned short *out = MIDL_user_allocate(bytes);
  if (out) {
    memcpy(out, text, bytes);
  }
  return out;
}

static WEVT_OBJECT *wevt_new_object(void)
{
  WEVT_OBJECT *o = SvcAllocZero(sizeof(*o));
  if (o) {
    o->Magic = WEVT_MAGIC;
    o->Channel = -1;
    o->Publisher = -1;
  }
  return o;
}

static void wevt_cancel_wait(WEVT_OBJECT *o)
{
  if (!o || o->Magic != WEVT_MAGIC) {
    return;
  }
  PRPC_ASYNC_STATE pending = nullptr;
  EnterCriticalSection(&g_wevt_lock);
  o->Cancelled = TRUE;
  pending = o->PendingWait;
  o->PendingWait = nullptr;
  if (!pending && o->Peer && o->Peer->Magic == WEVT_MAGIC) {
    o->Peer->Cancelled = TRUE;
    pending = o->Peer->PendingWait;
    o->Peer->PendingWait = nullptr;
  }
  WakeAllConditionVariable(&g_wevt_cv);
  LeaveCriticalSection(&g_wevt_lock);
  if (pending) {
    unsigned long reply = WEVT_ERROR_CANCELLED;
    RpcAsyncCompleteCall(pending, &reply);
  }
}

static void wevt_destroy_object(WEVT_OBJECT *o)
{
  if (!o || o->Magic != WEVT_MAGIC) {
    return;
  }
  wevt_cancel_wait(o);
  EnterCriticalSection(&g_wevt_lock);
  if (o->IsSub) {
    for (WEVT_OBJECT **link = &g_wevt_subs; *link; link = &(*link)->SubNext) {
      if (*link == o) {
        *link = o->SubNext;
        break;
      }
    }
  }
  if (o->Peer && o->Peer->Magic == WEVT_MAGIC && o->Peer->Peer == o) {
    o->Peer->Peer = nullptr;
  }
  o->Peer = nullptr;
  o->Magic = 0;
  LeaveCriticalSection(&g_wevt_lock);
  SvcFree(o);
}

static void WINAPI wevt_rundown(void *context)
{
  wevt_destroy_object((WEVT_OBJECT *)context);
}

static const NDR_RUNDOWN g_wevt_rundown[7] = {
  wevt_rundown,
  wevt_rundown,
  wevt_rundown,
  wevt_rundown,
  wevt_rundown,
  wevt_rundown,
  wevt_rundown,
};

static BOOL wevt_extract_querylist(
  const WCHAR *xml,
  WCHAR *path_out,
  SIZE_T path_cap,
  WCHAR *xpath_out,
  SIZE_T xpath_cap
);

static ULONGLONG wevt_parse_bookmark_rid(const WCHAR *xml)
{
  if (!xml || !*xml) {
    return 0;
  }
  const WCHAR *rid = wcsstr(xml, L"RecordId=");
  if (!rid) {
    return 0;
  }
  rid += 9;
  if (*rid == L'\'' || *rid == L'"') {
    rid++;
  }
  ULONGLONG v = 0;
  while (*rid >= L'0' && *rid <= L'9') {
    v = v * 10ull + (ULONGLONG)(*rid - L'0');
    rid++;
  }
  return v;
}

static unsigned long WINAPI wevt_register_subscription(
  handle_t h,
  unsigned short *channel_path,
  unsigned short *query,
  unsigned short *bookmark_xml,
  unsigned long flags,
  void **handle_out,
  void **control_out,
  unsigned long *info_size,
  WEVT_QUERY_CHANNEL_INFO **info,
  WEVT_RPC_INFO *error
)
{
  (void)h;
  memset(error, 0, sizeof(*error));
  *handle_out = nullptr;
  *control_out = nullptr;
  *info_size = 0;
  *info = nullptr;

  WCHAR ql_path[260] = {};
  WCHAR ql_xpath[512] = {};
  const WCHAR *eff_path = (const WCHAR *)channel_path;
  const WCHAR *eff_query = (const WCHAR *)query;
  if (eff_query && wevt_extract_querylist(
        eff_query, ql_path, RTL_NUMBER_OF(ql_path), ql_xpath,
        RTL_NUMBER_OF(ql_xpath)
      )) {
    if ((!eff_path || !*eff_path) && ql_path[0]) {
      eff_path = ql_path;
    }
    eff_query = ql_xpath;
  }

  int ch_idx = -1;
  if (eff_path && *eff_path) {
    ch_idx = find_channel((const unsigned short *)eff_path);
    if (ch_idx < 0) {
      error->Error = WEVT_ERROR_EVT_CHANNEL_NOT_FOUND;
      return WEVT_ERROR_EVT_CHANNEL_NOT_FOUND;
    }
  }

  WEVT_OBJECT *sub = wevt_new_object();
  WEVT_OBJECT *ctrl = wevt_new_object();
  if (!sub || !ctrl) {
    wevt_destroy_object(sub);
    wevt_destroy_object(ctrl);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  sub->IsSub = TRUE;
  sub->Channel = ch_idx;
  if (eff_query && *eff_query) {
    SIZE_T n = wcslen(eff_query);
    if (n >= RTL_NUMBER_OF(sub->Query)) {
      n = RTL_NUMBER_OF(sub->Query) - 1;
    }
    memcpy(sub->Query, eff_query, n * sizeof(WCHAR));
    sub->Query[n] = 0;
  }
  EnterCriticalSection(&g_wevt_lock);
  wevt_init_store_locked();
  unsigned long origin = flags & 3u;
  if (origin == 1u) {
    if (ch_idx >= 0) {
      WEVT_CH_STORE *st = &g_wevt_store[ch_idx];
      ULONGLONG last = st->Count ? st->Items[st->Count - 1].RecordId : 0;
      sub->LastRecordId = last;
      sub->LastByCh[ch_idx] = last;
    }
    else {
      for (SIZE_T c = 0; c < RTL_NUMBER_OF(g_wevt_store); c++) {
        WEVT_CH_STORE *st = &g_wevt_store[c];
        sub->LastByCh[c] = st->Count ? st->Items[st->Count - 1].RecordId : 0;
      }
    }
  }
  else if (origin == 3u && bookmark_xml && *bookmark_xml) {
    ULONGLONG rid = wevt_parse_bookmark_rid((const WCHAR *)bookmark_xml);
    sub->LastRecordId = rid;
    if (ch_idx >= 0) {
      sub->LastByCh[ch_idx] = rid;
    }
    else {
      for (SIZE_T c = 0; c < RTL_NUMBER_OF(g_wevt_store); c++) {
        sub->LastByCh[c] = rid;
      }
    }
  }
  sub->SubNext = g_wevt_subs;
  g_wevt_subs = sub;
  LeaveCriticalSection(&g_wevt_lock);
  sub->Peer = ctrl;
  ctrl->Peer = sub;
  *handle_out = sub;
  *control_out = ctrl;
  return ERROR_SUCCESS;
}

static BOOL wevt_xpath_match(const WCHAR *query, const WEVT_RECORD *ev);
static unsigned long WINAPI wevt_query_next(
  void *log_query,
  unsigned long num_requested,
  unsigned long timeout_end,
  unsigned long flags,
  unsigned long *num_actual,
  unsigned long **indices,
  unsigned long **sizes,
  unsigned long *buf_size,
  unsigned char **buf
);

static void wevt_sub_refresh_locked(WEVT_OBJECT *o)
{
  if (!o || o->Magic != WEVT_MAGIC || !o->IsSub || o->Pos < o->Count) {
    return;
  }
  SIZE_T first = 0;
  SIZE_T last = RTL_NUMBER_OF(g_wevt_store);
  if (o->Channel >= 0) {
    if ((SIZE_T)o->Channel >= RTL_NUMBER_OF(g_wevt_store)) {
      return;
    }
    first = (SIZE_T)o->Channel;
    last = first + 1;
  }
  o->Pos = 0;
  o->Count = 0;
  for (SIZE_T c = first; c < last && o->Count < WEVT_OBJ_MAX_RECS; c++) {
    WEVT_CH_STORE *st = &g_wevt_store[c];
    for (DWORD i = 0; i < st->Count && o->Count < WEVT_OBJ_MAX_RECS; i++) {
      if (st->Items[i].RecordId <= o->LastByCh[c]) {
        continue;
      }
      o->LastByCh[c] = st->Items[i].RecordId;
      if (st->Items[i].RecordId > o->LastRecordId) {
        o->LastRecordId = st->Items[i].RecordId;
      }
      if (wevt_xpath_match(o->Query, &st->Items[i])) {
        o->RecChannels[o->Count] = (int)c;
        o->RecordIds[o->Count] = st->Items[i].RecordId;
        o->Count++;
      }
    }
  }
}

static void WINAPI wevt_subscription_next_async(
  PRPC_ASYNC_STATE async_state,
  void *handle,
  unsigned long num_requested,
  unsigned long flags,
  unsigned long *num_actual,
  unsigned long **indices,
  unsigned long **sizes,
  unsigned long *buf_size,
  unsigned char **buf
)
{
  WEVT_OBJECT *o = (WEVT_OBJECT *)handle;
  if (o && o->Magic == WEVT_MAGIC) {
    EnterCriticalSection(&g_wevt_lock);
    wevt_init_store_locked();
    wevt_sub_refresh_locked(o);
    LeaveCriticalSection(&g_wevt_lock);
  }
  unsigned long reply = wevt_query_next(
    handle, num_requested, 0, flags, num_actual, indices, sizes, buf_size, buf
  );
  RpcAsyncCompleteCall(async_state, &reply);
}

static unsigned long WINAPI wevt_subscription_next(
  void *handle,
  unsigned long num_requested,
  unsigned long timeout,
  unsigned long flags,
  unsigned long *num_actual,
  unsigned long **indices,
  unsigned long **sizes,
  unsigned long *buf_size,
  unsigned char **buf
)
{
  WEVT_OBJECT *o = (WEVT_OBJECT *)handle;
  if (!o || o->Magic != WEVT_MAGIC) {
    *num_actual = 0;
    *indices = nullptr;
    *sizes = nullptr;
    *buf_size = 0;
    *buf = nullptr;
    return ERROR_INVALID_HANDLE;
  }
  EnterCriticalSection(&g_wevt_lock);
  wevt_init_store_locked();
  wevt_sub_refresh_locked(o);
  if (o->Pos >= o->Count && !o->Cancelled && timeout > 0) {
    DWORD wait_ms = timeout > 1000u ? 1000u : timeout;
    ULONGLONG deadline = GetTickCount64() + wait_ms;
    while (o->Pos >= o->Count && !o->Cancelled) {
      ULONGLONG now = GetTickCount64();
      if (now >= deadline) {
        break;
      }
      SleepConditionVariableCS(&g_wevt_cv, &g_wevt_lock, (DWORD)(deadline - now));
      wevt_sub_refresh_locked(o);
    }
  }
  BOOL cancelled = o->Cancelled && o->Pos >= o->Count;
  LeaveCriticalSection(&g_wevt_lock);
  if (cancelled) {
    *num_actual = 0;
    *indices = nullptr;
    *sizes = nullptr;
    *buf_size = 0;
    *buf = nullptr;
    return WEVT_ERROR_CANCELLED;
  }
  return wevt_query_next(
    handle, num_requested, timeout, flags, num_actual, indices, sizes, buf_size,
    buf
  );
}

/* Hold the async wait open until cancel or close so wevtapi does not spin. */
static void WINAPI wevt_subscription_wait_async(
  PRPC_ASYNC_STATE async_state,
  void *handle
)
{
  WEVT_OBJECT *o = (WEVT_OBJECT *)handle;
  if (!o || o->Magic != WEVT_MAGIC) {
    unsigned long reply = ERROR_INVALID_HANDLE;
    RpcAsyncCompleteCall(async_state, &reply);
    return;
  }
  EnterCriticalSection(&g_wevt_lock);
  if (o->Cancelled || o->PendingWait) {
    LeaveCriticalSection(&g_wevt_lock);
    unsigned long reply = WEVT_ERROR_CANCELLED;
    RpcAsyncCompleteCall(async_state, &reply);
    return;
  }
  wevt_init_store_locked();
  if (o->IsSub) {
    BOOL has_new = o->Pos < o->Count;
    SIZE_T first = o->Channel >= 0 ? (SIZE_T)o->Channel : 0;
    SIZE_T last = o->Channel >= 0
                    ? (SIZE_T)o->Channel + 1
                    : RTL_NUMBER_OF(g_wevt_store);
    for (SIZE_T c = first; !has_new && c < last && c < RTL_NUMBER_OF(g_wevt_store);
         c++) {
      WEVT_CH_STORE *st = &g_wevt_store[c];
      if (st->Count && st->Items[st->Count - 1].RecordId > o->LastByCh[c]) {
        has_new = TRUE;
      }
    }
    if (has_new) {
      LeaveCriticalSection(&g_wevt_lock);
      unsigned long reply = ERROR_SUCCESS;
      RpcAsyncCompleteCall(async_state, &reply);
      return;
    }
  }
  o->PendingWait = async_state;
  LeaveCriticalSection(&g_wevt_lock);
}

static unsigned long WINAPI wevt_register_control(
  handle_t h,
  void **handle_out
)
{
  (void)h;
  WEVT_OBJECT *o = wevt_new_object();
  if (!o) {
    *handle_out = nullptr;
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  *handle_out = o;
  return ERROR_SUCCESS;
}

typedef struct XPATH_CTX {
  const WCHAR *p;
  const WEVT_RECORD *ev;
} XPATH_CTX;

static void xp_skip_ws(XPATH_CTX *c)
{
  while (*c->p == L' ' || *c->p == L'\t' || *c->p == L'\r' || *c->p == L'\n') {
    c->p++;
  }
}

static BOOL xp_is_word(WCHAR ch)
{
  return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') ||
         (ch >= L'0' && ch <= L'9') || ch == L'_' || ch == L'-';
}

static BOOL xp_match_kw(XPATH_CTX *c, const WCHAR *kw)
{
  xp_skip_ws(c);
  SIZE_T n = wcslen(kw);
  if (_wcsnicmp(c->p, kw, n) == 0 && !xp_is_word(c->p[n])) {
    c->p += n;
    return TRUE;
  }
  return FALSE;
}

static BOOL xp_parse_u64(XPATH_CTX *c, ULONGLONG *out)
{
  xp_skip_ws(c);
  const WCHAR *start = c->p;
  ULONGLONG v = 0;
  if (c->p[0] == L'0' && (c->p[1] == L'x' || c->p[1] == L'X')) {
    c->p += 2;
    while ((*c->p >= L'0' && *c->p <= L'9') ||
           (*c->p >= L'a' && *c->p <= L'f') ||
           (*c->p >= L'A' && *c->p <= L'F')) {
      WCHAR ch = *c->p++;
      ULONG d = ch <= L'9' ? (ULONG)(ch - L'0')
                           : (ch >= L'a' ? (ULONG)(ch - L'a' + 10)
                                         : (ULONG)(ch - L'A' + 10));
      v = (v << 4) | d;
    }
    if (c->p == start + 2) {
      return FALSE;
    }
  }
  else {
    while (*c->p >= L'0' && *c->p <= L'9') {
      v = v * 10 + (ULONGLONG)(*c->p++ - L'0');
    }
    if (c->p == start) {
      return FALSE;
    }
  }
  *out = v;
  return TRUE;
}

static int xp_parse_op(XPATH_CTX *c)
{
  xp_skip_ws(c);
  if (c->p[0] == L'!' && c->p[1] == L'=') {
    c->p += 2;
    return 1;
  }
  if (c->p[0] == L'<' && c->p[1] == L'=') {
    c->p += 2;
    return 2;
  }
  if (c->p[0] == L'>' && c->p[1] == L'=') {
    c->p += 2;
    return 3;
  }
  if (c->p[0] == L'=') {
    c->p += 1;
    return 0;
  }
  if (c->p[0] == L'<') {
    c->p += 1;
    return 4;
  }
  if (c->p[0] == L'>') {
    c->p += 1;
    return 5;
  }
  return -1;
}

static BOOL xp_cmp_u64(ULONGLONG a, int op, ULONGLONG b)
{
  switch (op) {
    case 0:
      return a == b;
    case 1:
      return a != b;
    case 2:
      return a <= b;
    case 3:
      return a >= b;
    case 4:
      return a < b;
    case 5:
      return a > b;
    default:
      return TRUE;
  }
}

static void xp_skip_unknown(XPATH_CTX *c)
{
  int brk = 0;
  int par = 0;
  WCHAR quote = 0;
  while (*c->p) {
    WCHAR ch = *c->p;
    if (quote) {
      c->p++;
      if (ch == quote) {
        quote = 0;
      }
      continue;
    }
    if (ch == L'\'' || ch == L'"') {
      quote = ch;
      c->p++;
      continue;
    }
    if (ch == L'[') {
      brk++;
      c->p++;
      continue;
    }
    if (ch == L'(') {
      par++;
      c->p++;
      continue;
    }
    if (ch == L']') {
      if (!brk) {
        break;
      }
      brk--;
      c->p++;
      continue;
    }
    if (ch == L')') {
      if (!par) {
        break;
      }
      par--;
      c->p++;
      continue;
    }
    if (!brk && !par &&
        ((_wcsnicmp(c->p, L"and", 3) == 0 && !xp_is_word(c->p[3])) ||
         (_wcsnicmp(c->p, L"or", 2) == 0 && !xp_is_word(c->p[2])))) {
      break;
    }
    c->p++;
  }
}

static BOOL xp_eval_or(XPATH_CTX *c);

static BOOL xp_eval_atom(XPATH_CTX *c)
{
  xp_skip_ws(c);
  if (*c->p == L'(') {
    c->p++;
    BOOL r = xp_eval_or(c);
    xp_skip_ws(c);
    if (*c->p == L')') {
      c->p++;
    }
    return r;
  }
  if (*c->p == L'*') {
    c->p++;
    xp_skip_ws(c);
    if (*c->p == L'[') {
      c->p++;
      BOOL r = xp_eval_or(c);
      xp_skip_ws(c);
      if (*c->p == L']') {
        c->p++;
      }
      return r;
    }
    return TRUE;
  }
  if (xp_match_kw(c, L"System")) {
    xp_skip_ws(c);
    if (*c->p == L'[') {
      c->p++;
      BOOL r = xp_eval_or(c);
      xp_skip_ws(c);
      if (*c->p == L']') {
        c->p++;
      }
      return r;
    }
    return TRUE;
  }
  if (xp_match_kw(c, L"Provider")) {
    xp_skip_ws(c);
    if (*c->p != L'[') {
      return TRUE;
    }
    c->p++;
    xp_skip_ws(c);
    if (*c->p == L'@' && _wcsnicmp(c->p + 1, L"Name", 4) == 0 &&
        !xp_is_word(c->p[5])) {
      c->p += 5;
      int op = xp_parse_op(c);
      xp_skip_ws(c);
      if ((op == 0 || op == 1) && (*c->p == L'\'' || *c->p == L'"')) {
        WCHAR q = *c->p++;
        const WCHAR *s = c->p;
        while (*c->p && *c->p != q) {
          c->p++;
        }
        SIZE_T len = (SIZE_T)(c->p - s);
        if (*c->p == q) {
          c->p++;
        }
        while (*c->p && *c->p != L']') {
          c->p++;
        }
        if (*c->p == L']') {
          c->p++;
        }
        BOOL eq = wcslen(c->ev->Provider) == len &&
                  _wcsnicmp(c->ev->Provider, s, len) == 0;
        return op == 0 ? eq : !eq;
      }
    }
    xp_skip_unknown(c);
    if (*c->p == L']') {
      c->p++;
    }
    return TRUE;
  }
  ULONGLONG field_val = 0;
  BOOL has_field = FALSE;
  if (xp_match_kw(c, L"EventID")) {
    field_val = c->ev->EventId;
    has_field = TRUE;
  }
  else if (xp_match_kw(c, L"Level")) {
    field_val = c->ev->Level;
    has_field = TRUE;
  }
  else if (xp_match_kw(c, L"Task")) {
    field_val = c->ev->EventCategory;
    has_field = TRUE;
  }
  else if (xp_match_kw(c, L"EventRecordID")) {
    field_val = c->ev->RecordId;
    has_field = TRUE;
  }
  if (has_field) {
    int op = xp_parse_op(c);
    ULONGLONG rhs = 0;
    if (op >= 0 && xp_parse_u64(c, &rhs)) {
      return xp_cmp_u64(field_val, op, rhs);
    }
    xp_skip_unknown(c);
    return TRUE;
  }
  xp_skip_unknown(c);
  return TRUE;
}

static BOOL xp_eval_and(XPATH_CTX *c)
{
  BOOL res = xp_eval_atom(c);
  while (xp_match_kw(c, L"and")) {
    BOOL rhs = xp_eval_atom(c);
    res = res && rhs;
  }
  return res;
}

static BOOL xp_eval_or(XPATH_CTX *c)
{
  BOOL res = xp_eval_and(c);
  while (xp_match_kw(c, L"or")) {
    BOOL rhs = xp_eval_and(c);
    res = res || rhs;
  }
  return res;
}

static BOOL wevt_xpath_match(const WCHAR *query, const WEVT_RECORD *ev)
{
  if (!query || !*query) {
    return TRUE;
  }
  XPATH_CTX ctx = {query, ev};
  xp_skip_ws(&ctx);
  if (!*ctx.p || (ctx.p[0] == L'*' && !ctx.p[1])) {
    return TRUE;
  }
  return xp_eval_or(&ctx);
}

static const WCHAR *wevt_computer_name(void)
{
  static WCHAR cached[64];
  if (!cached[0]) {
    DWORD cap = RTL_NUMBER_OF(cached);
    if (!GetComputerNameW(cached, &cap) || !cached[0]) {
      wcscpy(cached, L"DESKTOP");
    }
  }
  return cached;
}

static BOOL wevt_extract_querylist(
  const WCHAR *xml,
  WCHAR *path_out,
  SIZE_T path_cap,
  WCHAR *xpath_out,
  SIZE_T xpath_cap
)
{
  if (!xml || *xml != L'<') {
    return FALSE;
  }
  const WCHAR *sel = wcsstr(xml, L"<Select");
  if (!sel) {
    sel = wcsstr(xml, L"<select");
  }
  if (!sel) {
    return FALSE;
  }
  const WCHAR *gt = wcschr(sel, L'>');
  if (!gt) {
    return FALSE;
  }
  if (path_out && path_cap) {
    path_out[0] = 0;
    const WCHAR *pa = wcsstr(sel, L"Path=");
    if (!pa || pa > gt) {
      pa = wcsstr(sel, L"path=");
    }
    if (pa && pa < gt && (pa[5] == L'"' || pa[5] == L'\'')) {
      WCHAR q = pa[5];
      const WCHAR *s = pa + 6;
      const WCHAR *e = wcschr(s, q);
      if (e && e < gt) {
        SIZE_T n = (SIZE_T)(e - s);
        if (n >= path_cap) {
          n = path_cap - 1;
        }
        memcpy(path_out, s, n * sizeof(WCHAR));
        path_out[n] = 0;
      }
    }
  }
  if (xpath_out && xpath_cap) {
    xpath_out[0] = 0;
    const WCHAR *s = gt + 1;
    const WCHAR *end = wcsstr(s, L"</Select>");
    if (!end) {
      end = wcsstr(s, L"</select>");
    }
    if (end && end > s) {
      SIZE_T n = (SIZE_T)(end - s);
      if (n >= xpath_cap) {
        n = xpath_cap - 1;
      }
      memcpy(xpath_out, s, n * sizeof(WCHAR));
      xpath_out[n] = 0;
    }
  }
  return TRUE;
}

typedef struct BX_BUF {
  BYTE *data;
  DWORD len;
  DWORD cap;
  BOOL fail;
} BX_BUF;

static void bx_reserve(BX_BUF *b, DWORD extra)
{
  if (b->fail) {
    return;
  }
  if (b->len + extra <= b->cap) {
    return;
  }
  DWORD nc = b->cap ? b->cap * 2 : 512;
  while (nc < b->len + extra) {
    nc *= 2;
  }
  BYTE *p = SvcAlloc(nc);
  if (!p) {
    b->fail = TRUE;
    return;
  }
  if (b->data && b->len) {
    memcpy(p, b->data, b->len);
  }
  SvcFree(b->data);
  b->data = p;
  b->cap = nc;
}

static void bx_bytes(BX_BUF *b, const void *src, DWORD n)
{
  if (!n) {
    return;
  }
  bx_reserve(b, n);
  if (b->fail) {
    return;
  }
  memcpy(b->data + b->len, src, n);
  b->len += n;
}

static void bx_u8(BX_BUF *b, BYTE v)
{
  bx_bytes(b, &v, 1);
}

static void bx_u16(BX_BUF *b, WORD v)
{
  bx_bytes(b, &v, 2);
}

static void bx_u32(BX_BUF *b, DWORD v)
{
  bx_bytes(b, &v, 4);
}

static void bx_u64(BX_BUF *b, ULONGLONG v)
{
  bx_bytes(b, &v, 8);
}

static void bx_patch_u32(BX_BUF *b, DWORD off, DWORD v)
{
  if (!b->fail && off + 4 <= b->len) {
    memcpy(b->data + off, &v, 4);
  }
}

static void bx_name(BX_BUF *b, const WCHAR *s)
{
  SIZE_T n = wcslen(s);
  DWORD h = 0;
  for (SIZE_T i = 0; i < n; i++) {
    h = h * 65599u + (WORD)s[i];
  }
  bx_u16(b, (WORD)(h & 0xFFFFu));
  bx_u16(b, (WORD)n);
  bx_bytes(b, s, (DWORD)(n * sizeof(WCHAR)));
  bx_u16(b, 0);
}

static DWORD bx_open_elem(BX_BUF *b, const WCHAR *name, BOOL has_attrs)
{
  bx_u8(b, has_attrs ? 0x41 : 0x01);
  bx_u16(b, 0xFFFFu);
  DWORD len_off = b->len;
  bx_u32(b, 0);
  bx_name(b, name);
  return len_off;
}

static void bx_close_empty(BX_BUF *b, DWORD len_off)
{
  bx_u8(b, 0x03);
  bx_patch_u32(b, len_off, b->len - (len_off + 4));
}

static void bx_close_elem(BX_BUF *b, DWORD len_off)
{
  bx_u8(b, 0x04);
  bx_patch_u32(b, len_off, b->len - (len_off + 4));
}

static void bx_attr_text(BX_BUF *b, const WCHAR *name, const WCHAR *val, BOOL more)
{
  bx_u8(b, more ? 0x46 : 0x06);
  bx_name(b, name);
  bx_u8(b, 0x05);
  bx_u8(b, 0x01);
  WORD n = (WORD)wcslen(val);
  bx_u16(b, n);
  bx_bytes(b, val, (DWORD)n * sizeof(WCHAR));
}

static void bx_attr_sub(
  BX_BUF *b,
  const WCHAR *name,
  WORD sub_id,
  BYTE val_type,
  BOOL more
)
{
  bx_u8(b, more ? 0x46 : 0x06);
  bx_name(b, name);
  bx_u8(b, 0x0D);
  bx_u16(b, sub_id);
  bx_u8(b, val_type);
}

static void bx_sub_elem(BX_BUF *b, const WCHAR *name, WORD sub_id, BYTE val_type)
{
  DWORD off = bx_open_elem(b, name, FALSE);
  bx_u8(b, 0x02);
  bx_u8(b, 0x0D);
  bx_u16(b, sub_id);
  bx_u8(b, val_type);
  bx_close_elem(b, off);
}

static BOOL wevt_serialize_event(
  int ch_idx,
  const WEVT_RECORD *e,
  BX_BUF *out
)
{
  memset(out, 0, sizeof(*out));
  if (ch_idx < 0 || (SIZE_T)ch_idx >= RTL_NUMBER_OF(g_wevt_channels) || !e) {
    return FALSE;
  }
  const WCHAR *channel = g_wevt_channels[ch_idx];
  const WCHAR *computer = wevt_computer_name();
  const WCHAR *ev_data = e->DataText;
  WORD event_id = (WORD)e->EventId;
  BYTE version = 0;
  BYTE level = e->Level;
  WORD task = e->EventCategory;
  BYTE opcode = 0;
  ULONGLONG keywords =
    _wcsicmp(channel, L"Security") == 0
      ? 0x8020000000000000ull
      : 0x8000000000000000ull;
  ULONGLONG sys_time = e->TimeFileTime;
  ULONGLONG rec_id = e->RecordId;
  DWORD pid = e->Pid;
  DWORD tid = e->Tid;

  static const BYTE k_frag[4] = {0x0F, 0x01, 0x01, 0x00};
  static const GUID k_tpl_id = {
    0x7c8e9102, 0x4b31, 0x4d1a,
    {0x91, 0x20, 0x5f, 0x33, 0xaa, 0x40, 0x11, 0x01}
  };

  bx_bytes(out, k_frag, 4);
  bx_u8(out, 0x0C);
  bx_u8(out, 0x00);
  bx_bytes(out, &k_tpl_id, sizeof(k_tpl_id));
  DWORD tpl_len_off = out->len;
  bx_u32(out, 0);

  bx_bytes(out, k_frag, 4);
  DWORD ev_off = bx_open_elem(out, L"Event", TRUE);
  DWORD al_off = out->len;
  bx_u32(out, 0);
  bx_attr_text(
    out, L"xmlns", L"http://schemas.microsoft.com/win/2004/08/events/event",
    FALSE
  );
  bx_patch_u32(out, al_off, out->len - (al_off + 4));
  bx_u8(out, 0x02);

  DWORD sys_off = bx_open_elem(out, L"System", FALSE);
  bx_u8(out, 0x02);

  DWORD prov_off = bx_open_elem(out, L"Provider", TRUE);
  al_off = out->len;
  bx_u32(out, 0);
  bx_attr_sub(out, L"Name", 0, 0x01, TRUE);
  bx_attr_sub(out, L"Guid", 1, 0x0F, FALSE);
  bx_patch_u32(out, al_off, out->len - (al_off + 4));
  bx_close_empty(out, prov_off);

  bx_sub_elem(out, L"EventID", 2, 0x06);
  bx_sub_elem(out, L"Version", 3, 0x04);
  bx_sub_elem(out, L"Level", 4, 0x04);
  bx_sub_elem(out, L"Task", 5, 0x06);
  bx_sub_elem(out, L"Opcode", 6, 0x04);
  bx_sub_elem(out, L"Keywords", 7, 0x15);

  DWORD tc_off = bx_open_elem(out, L"TimeCreated", TRUE);
  al_off = out->len;
  bx_u32(out, 0);
  bx_attr_sub(out, L"SystemTime", 8, 0x11, FALSE);
  bx_patch_u32(out, al_off, out->len - (al_off + 4));
  bx_close_empty(out, tc_off);

  bx_sub_elem(out, L"EventRecordID", 9, 0x0A);

  DWORD corr_off = bx_open_elem(out, L"Correlation", FALSE);
  bx_close_empty(out, corr_off);

  DWORD exec_off = bx_open_elem(out, L"Execution", TRUE);
  al_off = out->len;
  bx_u32(out, 0);
  bx_attr_sub(out, L"ProcessID", 10, 0x08, TRUE);
  bx_attr_sub(out, L"ThreadID", 11, 0x08, FALSE);
  bx_patch_u32(out, al_off, out->len - (al_off + 4));
  bx_close_empty(out, exec_off);

  bx_sub_elem(out, L"Channel", 12, 0x01);
  bx_sub_elem(out, L"Computer", 13, 0x01);

  DWORD sec_off = bx_open_elem(out, L"Security", FALSE);
  bx_close_empty(out, sec_off);

  bx_close_elem(out, sys_off);

  DWORD ed_off = bx_open_elem(out, L"EventData", FALSE);
  bx_u8(out, 0x02);
  DWORD data_off = bx_open_elem(out, L"Data", TRUE);
  al_off = out->len;
  bx_u32(out, 0);
  bx_attr_text(out, L"Name", L"Info", FALSE);
  bx_patch_u32(out, al_off, out->len - (al_off + 4));
  bx_u8(out, 0x02);
  bx_u8(out, 0x0D);
  bx_u16(out, 14);
  bx_u8(out, 0x01);
  bx_close_elem(out, data_off);
  bx_close_elem(out, ed_off);

  bx_close_elem(out, ev_off);
  bx_u8(out, 0x00);
  bx_patch_u32(out, tpl_len_off, out->len - (tpl_len_off + 4));

  struct {
    const void *ptr;
    WORD len;
    BYTE type;
  } vals[15] = {
    {e->Provider, (WORD)(wcslen(e->Provider) * sizeof(WCHAR)), 0x01},
    {&e->ProviderGuid, sizeof(e->ProviderGuid), 0x0F},
    {&event_id, sizeof(event_id), 0x06},
    {&version, sizeof(version), 0x04},
    {&level, sizeof(level), 0x04},
    {&task, sizeof(task), 0x06},
    {&opcode, sizeof(opcode), 0x04},
    {&keywords, sizeof(keywords), 0x15},
    {&sys_time, sizeof(sys_time), 0x11},
    {&rec_id, sizeof(rec_id), 0x0A},
    {&pid, sizeof(pid), 0x08},
    {&tid, sizeof(tid), 0x08},
    {channel, (WORD)(wcslen(channel) * sizeof(WCHAR)), 0x01},
    {computer, (WORD)(wcslen(computer) * sizeof(WCHAR)), 0x01},
    {ev_data, (WORD)(wcslen(ev_data) * sizeof(WCHAR)), 0x01},
  };

  bx_u32(out, 15);
  for (int i = 0; i < 15; i++) {
    bx_u16(out, vals[i].len);
    bx_u8(out, vals[i].type);
    bx_u8(out, 0);
  }
  for (int i = 0; i < 15; i++) {
    bx_bytes(out, vals[i].ptr, vals[i].len);
  }
  bx_u8(out, 0x00);
  if (out->fail) {
    SvcFree(out->data);
    out->data = nullptr;
    out->len = 0;
    return FALSE;
  }
  return TRUE;
}

static BOOL wevt_serialize_result_set(
  int ch_idx,
  BOOL reverse,
  ULONGLONG record_id,
  BX_BUF *out
)
{
  memset(out, 0, sizeof(*out));
  if (ch_idx < 0 || (SIZE_T)ch_idx >= RTL_NUMBER_OF(g_wevt_store)) {
    return FALSE;
  }
  WEVT_RECORD snap = {};
  BOOL found = FALSE;
  EnterCriticalSection(&g_wevt_lock);
  wevt_init_store_locked();
  WEVT_CH_STORE *st = &g_wevt_store[ch_idx];
  for (DWORD i = 0; i < st->Count; i++) {
    if (st->Items[i].RecordId == record_id) {
      snap = st->Items[i];
      found = TRUE;
      break;
    }
  }
  LeaveCriticalSection(&g_wevt_lock);
  if (!found) {
    return FALSE;
  }

  BX_BUF binxml = {};
  if (!wevt_serialize_event(ch_idx, &snap, &binxml)) {
    return FALSE;
  }

  bx_u32(out, 0u);
  bx_u32(out, 16u);
  bx_u32(out, 16u);
  bx_u32(out, 0u);

  bx_u32(out, binxml.len);
  bx_bytes(out, binxml.data, binxml.len);
  SvcFree(binxml.data);

  bx_u32(out, 0u);
  while (out->len & 3u) {
    bx_u8(out, 0u);
  }

  DWORD bm_off = out->len;
  bx_patch_u32(out, 12u, bm_off);

  DWORD ch_count = ch_idx >= 0 ? 1u : 0u;
  DWORD bm_size = 24u + ch_count * 8u;
  bx_u32(out, bm_size);
  bx_u32(out, 24u);
  bx_u32(out, ch_count);
  bx_u32(out, ch_count ? 0u : 0xFFFFFFFFu);
  bx_u32(out, reverse ? 1u : 0u);
  bx_u32(out, 24u);
  if (ch_count) {
    bx_u64(out, record_id);
  }

  bx_patch_u32(out, 0u, out->len);
  if (out->fail) {
    SvcFree(out->data);
    out->data = nullptr;
    out->len = 0;
    return FALSE;
  }
  return TRUE;
}

static unsigned long WINAPI wevt_register_log_query(
  handle_t h,
  unsigned short *path,
  unsigned short *query,
  unsigned long flags,
  void **handle_out,
  void **control_out,
  unsigned long *info_size,
  WEVT_QUERY_CHANNEL_INFO **info,
  WEVT_RPC_INFO *error
)
{
  (void)h;
  memset(error, 0, sizeof(*error));
  *handle_out = nullptr;
  *control_out = nullptr;
  *info_size = 0;
  *info = nullptr;

  WCHAR ql_path[260] = {};
  WCHAR ql_xpath[512] = {};
  const WCHAR *eff_path = (const WCHAR *)path;
  const WCHAR *eff_query = (const WCHAR *)query;
  if (eff_query && wevt_extract_querylist(
        eff_query, ql_path, RTL_NUMBER_OF(ql_path), ql_xpath,
        RTL_NUMBER_OF(ql_xpath)
      )) {
    if ((!eff_path || !*eff_path) && ql_path[0]) {
      eff_path = ql_path;
    }
    eff_query = ql_xpath;
  }

  int ch_idx = -1;
  if ((flags & 2u) && eff_path && *eff_path) {
    DWORD attrs = GetFileAttributesW(eff_path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
      error->Error = ERROR_FILE_NOT_FOUND;
      return ERROR_FILE_NOT_FOUND;
    }
  }
  else if (eff_path && *eff_path) {
    ch_idx = find_channel((const unsigned short *)eff_path);
    if (ch_idx < 0) {
      error->Error = WEVT_ERROR_EVT_CHANNEL_NOT_FOUND;
      return WEVT_ERROR_EVT_CHANNEL_NOT_FOUND;
    }
  }

  WEVT_OBJECT *q = wevt_new_object();
  WEVT_OBJECT *ctrl = wevt_new_object();
  if (!q || !ctrl) {
    wevt_destroy_object(q);
    wevt_destroy_object(ctrl);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  q->Channel = ch_idx;
  q->Reverse = (flags & 0x200u) != 0;
  if (ch_idx >= 0) {
    WEVT_QUERY_CHANNEL_INFO *ci = MIDL_user_allocate(sizeof(*ci));
    if (!ci) {
      wevt_destroy_object(q);
      wevt_destroy_object(ctrl);
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    ci->Name = wevt_copy_str(g_wevt_channels[ch_idx]);
    ci->Status = ERROR_SUCCESS;
    ci->Pad = 0;
    if (!ci->Name) {
      MIDL_user_free(ci);
      wevt_destroy_object(q);
      wevt_destroy_object(ctrl);
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    *info_size = 1;
    *info = ci;
  }
  if (!(flags & 2u)) {
    SIZE_T first = ch_idx >= 0 ? (SIZE_T)ch_idx : 0;
    SIZE_T last = ch_idx >= 0 ? (SIZE_T)ch_idx + 1 : RTL_NUMBER_OF(g_wevt_store);
    EnterCriticalSection(&g_wevt_lock);
    wevt_init_store_locked();
    for (SIZE_T c = first; c < last; c++) {
      WEVT_CH_STORE *st = &g_wevt_store[c];
      for (DWORD i = 0; i < st->Count; i++) {
        if (wevt_xpath_match(eff_query, &st->Items[i]) &&
            q->Count < WEVT_OBJ_MAX_RECS) {
          q->RecChannels[q->Count] = (int)c;
          q->RecordIds[q->Count] = st->Items[i].RecordId;
          q->Count++;
        }
      }
    }
    LeaveCriticalSection(&g_wevt_lock);
    if ((flags & 0x200u) && q->Count > 1) {
      for (DWORD i = 0; i < q->Count / 2; i++) {
        DWORD j = q->Count - 1 - i;
        ULONGLONG tmp_r = q->RecordIds[i];
        int tmp_c = q->RecChannels[i];
        q->RecordIds[i] = q->RecordIds[j];
        q->RecChannels[i] = q->RecChannels[j];
        q->RecordIds[j] = tmp_r;
        q->RecChannels[j] = tmp_c;
      }
    }
  }
  q->Peer = ctrl;
  ctrl->Peer = q;
  *handle_out = q;
  *control_out = ctrl;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_clear_log(
  void *control,
  unsigned short *channel_path,
  unsigned short *backup_path,
  unsigned long flags,
  WEVT_RPC_INFO *error
)
{
  (void)control;
  (void)backup_path;
  (void)flags;
  memset(error, 0, sizeof(*error));
  if (channel_path) {
    int ch_idx = find_channel(channel_path);
    if (ch_idx < 0) {
      error->Error = WEVT_ERROR_EVT_CHANNEL_NOT_FOUND;
      return WEVT_ERROR_EVT_CHANNEL_NOT_FOUND;
    }
    EnterCriticalSection(&g_wevt_lock);
    wevt_init_store_locked();
    g_wevt_store[ch_idx].Count = 0;
    LeaveCriticalSection(&g_wevt_lock);
  }
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_export_log(
  void *control,
  unsigned short *channel_path,
  unsigned short *query,
  unsigned short *backup_path,
  unsigned long flags,
  WEVT_RPC_INFO *error
)
{
  (void)control;
  (void)channel_path;
  (void)query;
  (void)backup_path;
  (void)flags;
  memset(error, 0, sizeof(*error));
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_localize_export_log(
  void *control,
  unsigned short *log_file_path,
  unsigned long locale,
  unsigned long flags,
  WEVT_RPC_INFO *error
)
{
  (void)control;
  (void)log_file_path;
  (void)locale;
  (void)flags;
  memset(error, 0, sizeof(*error));
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_message_render(
  void *pub_cfg,
  unsigned long size_event_id,
  unsigned char *event_id,
  unsigned long message_id,
  WEVT_RPC_VARIANT_LIST *values,
  unsigned long flags,
  unsigned long max_size,
  unsigned long *actual_size,
  unsigned long *needed_size,
  unsigned char **str_out,
  WEVT_RPC_INFO *error
)
{
  (void)pub_cfg;
  (void)size_event_id;
  (void)event_id;
  (void)message_id;
  (void)values;
  (void)flags;
  (void)max_size;
  *actual_size = 0;
  *needed_size = 0;
  *str_out = nullptr;
  memset(error, 0, sizeof(*error));
  return WEVT_ERROR_EVT_MESSAGE_NOT_FOUND;
}

static unsigned long WINAPI wevt_message_render_default(
  handle_t h,
  unsigned long size_event_id,
  unsigned char *event_id,
  unsigned long message_id,
  WEVT_RPC_VARIANT_LIST *values,
  unsigned long flags,
  unsigned long max_size,
  unsigned long *actual_size,
  unsigned long *needed_size,
  unsigned char **str_out,
  WEVT_RPC_INFO *error
)
{
  return wevt_message_render(
    h,
    size_event_id,
    event_id,
    message_id,
    values,
    flags,
    max_size,
    actual_size,
    needed_size,
    str_out,
    error
  );
}

static unsigned long WINAPI wevt_query_next(
  void *log_query,
  unsigned long num_requested,
  unsigned long timeout_end,
  unsigned long flags,
  unsigned long *num_actual,
  unsigned long **indices,
  unsigned long **sizes,
  unsigned long *buf_size,
  unsigned char **buf
)
{
  (void)timeout_end;
  (void)flags;
  *num_actual = 0;
  *indices = nullptr;
  *sizes = nullptr;
  *buf_size = 0;
  *buf = nullptr;

  WEVT_OBJECT *q = (WEVT_OBJECT *)log_query;
  if (!q || q->Magic != WEVT_MAGIC)
    return ERROR_INVALID_HANDLE;
  if (q->Pos >= q->Count || !num_requested)
    return WEVT_ERROR_NO_MORE_ITEMS;

  unsigned long avail = q->Count - q->Pos;
  unsigned long take = num_requested < avail ? num_requested : avail;
  if (take > 64) {
    take = 64;
  }

  BX_BUF recs[64];
  memset(recs, 0, sizeof(recs));
  unsigned long total = 0;
  for (unsigned long i = 0; i < take; i++) {
    int ch = q->RecChannels[q->Pos + i];
    if (!wevt_serialize_result_set(
          ch, q->Reverse, q->RecordIds[q->Pos + i], &recs[i]
        )) {
      for (unsigned long k = 0; k < i; k++) {
        SvcFree(recs[k].data);
      }
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    total += (recs[i].len + 3u) & ~3u;
  }

  unsigned long *idx_arr = MIDL_user_allocate(take * sizeof(unsigned long));
  unsigned long *sz_arr = MIDL_user_allocate(take * sizeof(unsigned long));
  unsigned char *data = MIDL_user_allocate(total ? total : 1);
  if (!idx_arr || !sz_arr || !data) {
    for (unsigned long i = 0; i < take; i++) {
      SvcFree(recs[i].data);
    }
    if (idx_arr) {
      MIDL_user_free(idx_arr);
    }
    if (sz_arr) {
      MIDL_user_free(sz_arr);
    }
    if (data) {
      MIDL_user_free(data);
    }
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  memset(data, 0, total);
  unsigned long off = 0;
  for (unsigned long i = 0; i < take; i++) {
    idx_arr[i] = off;
    sz_arr[i] = recs[i].len;
    memcpy(data + off, recs[i].data, recs[i].len);
    off += (recs[i].len + 3u) & ~3u;
    SvcFree(recs[i].data);
  }
  q->Pos += take;
  *num_actual = take;
  *indices = idx_arr;
  *sizes = sz_arr;
  *buf_size = total;
  *buf = data;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_query_seek(
  void *log_query,
  long long pos,
  unsigned short *bookmark_xml,
  unsigned long timeout,
  unsigned long flags,
  WEVT_RPC_INFO *error
)
{
  (void)bookmark_xml;
  (void)timeout;
  memset(error, 0, sizeof(*error));
  WEVT_OBJECT *q = (WEVT_OBJECT *)log_query;
  if (q && q->Magic == WEVT_MAGIC) {
    long long base = 0;
    unsigned long origin = flags & 7u;
    if (origin == 1)
      base = 0;
    else if (origin == 2)
      base = (long long)q->Count;
    else if (origin == 3)
      base = (long long)q->Pos;
    long long target = base + pos;
    if (target < 0)
      target = 0;
    if (target > (long long)q->Count)
      target = (long long)q->Count;
    q->Pos = (DWORD)target;
  }
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_close(void **handle)
{
  if (!handle || !*handle) {
    return ERROR_INVALID_HANDLE;
  }
  wevt_destroy_object((WEVT_OBJECT *)*handle);
  *handle = nullptr;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_cancel(void *handle)
{
  wevt_cancel_wait((WEVT_OBJECT *)handle);
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_assert_config(
  handle_t h,
  unsigned short *path,
  unsigned long flags
)
{
  (void)h;
  (void)path;
  (void)flags;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_retract_config(
  handle_t h,
  unsigned short *path,
  unsigned long flags
)
{
  (void)h;
  (void)path;
  (void)flags;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_open_log_handle(
  handle_t h,
  unsigned short *channel,
  unsigned long flags,
  void **handle_out,
  WEVT_RPC_INFO *error
)
{
  (void)h;
  memset(error, 0, sizeof(*error));
  *handle_out = nullptr;
  int ch_idx = -1;
  if (!(flags & 2u)) {
    ch_idx = find_channel(channel);
    if (ch_idx < 0) {
      error->Error = WEVT_ERROR_EVT_CHANNEL_NOT_FOUND;
      return WEVT_ERROR_EVT_CHANNEL_NOT_FOUND;
    }
  }
  WEVT_OBJECT *o = wevt_new_object();
  if (!o) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  o->Channel = ch_idx;
  *handle_out = o;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_get_log_file_info(
  void *log_handle,
  unsigned long property_id,
  unsigned long buf_size,
  unsigned char *buf,
  unsigned long *buf_used
)
{
  WEVT_OBJECT *o = (WEVT_OBJECT *)log_handle;
  DWORD cnt = 0;
  ULONGLONG oldest = 0;
  ULONGLONG create_ft = 0;
  ULONGLONG last_ft = 0;
  if (o && o->Magic == WEVT_MAGIC && o->Channel >= 0 &&
      (SIZE_T)o->Channel < RTL_NUMBER_OF(g_wevt_store)) {
    EnterCriticalSection(&g_wevt_lock);
    wevt_init_store_locked();
    WEVT_CH_STORE *st = &g_wevt_store[o->Channel];
    cnt = st->Count;
    if (cnt) {
      oldest = st->Items[0].RecordId;
      create_ft = st->Items[0].TimeFileTime;
      last_ft = st->Items[cnt - 1].TimeFileTime;
    }
    LeaveCriticalSection(&g_wevt_lock);
  }
  WEVT_LOCAL_VARIANT var;
  memset(&var, 0, sizeof(var));

  switch (property_id) {
    case WEVT_LOG_CREATION_TIME:
      var.Type = WEVT_EVT_TYPE_FILETIME;
      var.Value = create_ft;
      break;
    case WEVT_LOG_LAST_ACCESS_TIME:
    case WEVT_LOG_LAST_WRITE_TIME:
      var.Type = WEVT_EVT_TYPE_FILETIME;
      var.Value = last_ft;
      break;
    case WEVT_LOG_FILE_SIZE:
      var.Type = WEVT_EVT_TYPE_UINT64;
      var.Value = cnt ? 69632ull : 0ull;
      break;
    case WEVT_LOG_ATTRIBUTES:
      var.Type = WEVT_EVT_TYPE_UINT32;
      var.Value = cnt ? FILE_ATTRIBUTE_ARCHIVE : 0u;
      break;
    case WEVT_LOG_NUMBER_OF_RECORDS:
      var.Type = WEVT_EVT_TYPE_UINT64;
      var.Value = cnt;
      break;
    case WEVT_LOG_OLDEST_RECORD:
      var.Type = WEVT_EVT_TYPE_UINT64;
      var.Value = oldest;
      break;
    case WEVT_LOG_FULL:
      var.Type = WEVT_EVT_TYPE_BOOLEAN;
      var.Value = 0;
      break;
    default:
      *buf_used = 0;
      return ERROR_INVALID_PARAMETER;
  }

  *buf_used = sizeof(var);
  if (buf_size < sizeof(var)) {
    return ERROR_INSUFFICIENT_BUFFER;
  }
  memcpy(buf, &var, sizeof(var));
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_get_channel_list(
  handle_t h,
  unsigned long flags,
  unsigned long *num_out,
  unsigned short ***paths_out
)
{
  (void)h;
  (void)flags;
  unsigned long count = (unsigned long)RTL_NUMBER_OF(g_wevt_channels);
  unsigned short **list = MIDL_user_allocate(count * sizeof(*list));
  if (!list) {
    *num_out = 0;
    *paths_out = nullptr;
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  for (unsigned long i = 0; i < count; i++) {
    list[i] = wevt_copy_str(g_wevt_channels[i]);
  }
  *num_out = count;
  *paths_out = list;
  return ERROR_SUCCESS;
}

static void format_evtx_path(const WCHAR *channel, WCHAR *out, DWORD cap)
{
  static const WCHAR prefix[] = L"%SystemRoot%\\System32\\Winevt\\Logs\\";
  static const WCHAR suffix[] = L".evtx";
  DWORD pos = 0;

  for (const WCHAR *p = prefix; *p && pos + 1 < cap; p++) {
    out[pos++] = *p;
  }
  for (const WCHAR *p = channel; *p && pos + 3 < cap; p++) {
    if (*p == L'/') {
      out[pos++] = L'%';
      out[pos++] = L'4';
    }
    else {
      out[pos++] = *p;
    }
  }
  for (const WCHAR *p = suffix; *p && pos + 1 < cap; p++) {
    out[pos++] = *p;
  }
  out[pos] = 0;
}

static unsigned long WINAPI wevt_get_channel_config(
  handle_t h,
  unsigned short *channel_path,
  unsigned long flags,
  WEVT_RPC_VARIANT_LIST *props
)
{
  (void)h;
  (void)flags;
  memset(props, 0, sizeof(*props));
  int idx = find_channel(channel_path);
  if (idx < 0) {
    return WEVT_ERROR_EVT_CHANNEL_NOT_FOUND;
  }

  WEVT_RPC_VARIANT *v = MIDL_user_allocate(21 * sizeof(*v));
  if (!v) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  memset(v, 0, 21 * sizeof(*v));

  WCHAR log_path[260];
  format_evtx_path(g_wevt_channels[idx], log_path, RTL_NUMBER_OF(log_path));
  BOOL classic = idx <= 6;
  unsigned long isolation = idx == 3 ? 2u : (idx == 1 ? 1u : 0u);

  v[0].Type = WEVT_VAR_BOOLEAN;
  v[0].BoolVal = 1;
  v[1].Type = WEVT_VAR_UINT32;
  v[1].Uint32Val = isolation;
  v[2].Type = WEVT_VAR_UINT32;
  v[2].Uint32Val = classic ? 0u : 1u;
  v[3].Type = WEVT_VAR_NULL;
  v[4].Type = WEVT_VAR_BOOLEAN;
  v[4].BoolVal = classic ? 1 : 0;
  v[5].Type = WEVT_VAR_STRING;
  v[5].StringVal = wevt_copy_str(
    idx == 3
      ? L"O:BAG:SYD:(A;;0xf0007;;;SY)(A;;0x7;;;BA)"
      : L"O:BAG:SYD:(A;;0xf0007;;;SY)(A;;0x7;;;BA)(A;;0x1;;;AU)"
  );
  v[6].Type = WEVT_VAR_BOOLEAN;
  v[6].BoolVal = 0;
  v[7].Type = WEVT_VAR_BOOLEAN;
  v[7].BoolVal = 0;
  v[8].Type = WEVT_VAR_UINT64;
  v[8].Uint64Val = 20u * 1024u * 1024u;
  v[9].Type = WEVT_VAR_STRING;
  v[9].StringVal = wevt_copy_str(log_path);
  for (int i = 10; i < 21; i++) {
    v[i].Type = WEVT_VAR_NULL;
  }

  props->Count = 21;
  props->Props = v;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_put_channel_config(
  handle_t h,
  unsigned short *channel_path,
  unsigned long flags,
  WEVT_RPC_VARIANT_LIST *props,
  WEVT_RPC_INFO *error
)
{
  (void)h;
  (void)channel_path;
  (void)flags;
  (void)props;
  memset(error, 0, sizeof(*error));
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_get_publisher_list(
  handle_t h,
  unsigned long flags,
  unsigned long *num_out,
  unsigned short ***ids_out
)
{
  (void)h;
  (void)flags;
  unsigned long count = (unsigned long)RTL_NUMBER_OF(g_wevt_publishers);
  unsigned short **list = MIDL_user_allocate(count * sizeof(*list));
  if (!list) {
    *num_out = 0;
    *ids_out = nullptr;
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  for (unsigned long i = 0; i < count; i++) {
    list[i] = wevt_copy_str(g_wevt_publishers[i]);
  }
  *num_out = count;
  *ids_out = list;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_get_publisher_list_for_channel(
  handle_t h,
  unsigned short *channel_name,
  unsigned long flags,
  unsigned long *num_out,
  unsigned short ***ids_out
)
{
  (void)h;
  (void)flags;
  *num_out = 0;
  *ids_out = nullptr;
  if (!channel_name || !*channel_name)
    return ERROR_SUCCESS;

  LPCWSTR found[16];
  unsigned long cnt = 0;
  for (SIZE_T i = 0; i < RTL_NUMBER_OF(g_wevt_boot_events) && cnt < 16; i++) {
    if (_wcsicmp(g_wevt_boot_events[i].channel, (const WCHAR *)channel_name))
      continue;
    BOOL dup = FALSE;
    for (unsigned long j = 0; j < cnt; j++) {
      if (!_wcsicmp(found[j], g_wevt_boot_events[i].provider)) {
        dup = TRUE;
        break;
      }
    }
    if (!dup)
      found[cnt++] = g_wevt_boot_events[i].provider;
  }
  if (!cnt)
    return ERROR_SUCCESS;

  unsigned short **list = MIDL_user_allocate(cnt * sizeof(*list));
  if (!list)
    return ERROR_NOT_ENOUGH_MEMORY;
  for (unsigned long i = 0; i < cnt; i++)
    list[i] = wevt_copy_str(found[i]);
  *num_out = cnt;
  *ids_out = list;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_get_publisher_metadata(
  handle_t h,
  unsigned short *publisher_id,
  unsigned short *log_file_path,
  unsigned long locale,
  unsigned long flags,
  WEVT_RPC_VARIANT_LIST *props,
  void **pub_handle
)
{
  (void)h;
  (void)log_file_path;
  (void)locale;
  (void)flags;
  memset(props, 0, sizeof(*props));
  *pub_handle = nullptr;

  int idx = find_publisher(publisher_id);
  if (idx < 0)
    return WEVT_ERROR_EVT_PUBLISHER_NOT_FOUND;

  WEVT_OBJECT *po = wevt_new_object();
  WEVT_RPC_VARIANT *v = MIDL_user_allocate(6 * sizeof(*v));
  GUID *g = MIDL_user_allocate(sizeof(*g));
  if (!po || !v || !g) {
    wevt_destroy_object(po);
    if (v)
      MIDL_user_free(v);
    if (g)
      MIDL_user_free(g);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  memset(v, 0, 6 * sizeof(*v));
  GUID fallback_guid = {
    0xfc65ddd8, 0xd6ef, 0x4962,
    {0x83, 0xd5, 0x6e, 0x5c, 0xfe, 0x9c, 0xe1, 0x48}
  };
  *g = fallback_guid;
  for (SIZE_T i = 0; i < RTL_NUMBER_OF(g_wevt_boot_events); i++) {
    if (_wcsicmp(g_wevt_boot_events[i].provider, g_wevt_publishers[idx]) == 0) {
      *g = g_wevt_boot_events[i].guid;
      break;
    }
  }

  v[0].Type = WEVT_VAR_GUID;
  v[0].GuidVal = g;
  v[1].Type = WEVT_VAR_STRING;
  v[1].StringVal = wevt_copy_str(L"%SystemRoot%\\System32\\wevtsvc.dll");
  v[2].Type = WEVT_VAR_NULL;
  v[3].Type = WEVT_VAR_STRING;
  v[3].StringVal = wevt_copy_str(L"%SystemRoot%\\System32\\wevtsvc.dll");
  v[4].Type = WEVT_VAR_STRING;
  v[4].StringVal = wevt_copy_str(L"https://go.microsoft.com/fwlink/events.asp");
  v[5].Type = WEVT_VAR_UINT32;
  v[5].Uint32Val = 0xFFFFFFFFu;

  po->Publisher = idx;
  props->Count = 6;
  props->Props = v;
  *pub_handle = po;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_get_publisher_resource_metadata(
  void *handle,
  unsigned long property_id,
  unsigned long flags,
  WEVT_RPC_VARIANT_LIST *props
)
{
  (void)property_id;
  (void)flags;
  memset(props, 0, sizeof(*props));
  WEVT_OBJECT *po = (WEVT_OBJECT *)handle;
  if (!po || po->Magic != WEVT_MAGIC)
    return ERROR_INVALID_HANDLE;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_get_event_metadata_enum(
  void *pub_handle,
  unsigned long flags,
  unsigned short *filter,
  void **enum_out
)
{
  (void)flags;
  (void)filter;
  *enum_out = nullptr;
  WEVT_OBJECT *po = (WEVT_OBJECT *)pub_handle;
  if (!po || po->Magic != WEVT_MAGIC || po->Publisher < 0)
    return ERROR_INVALID_HANDLE;
  WEVT_OBJECT *en = wevt_new_object();
  if (!en)
    return ERROR_NOT_ENOUGH_MEMORY;
  en->Publisher = po->Publisher;
  LPCWSTR pub_name = g_wevt_publishers[po->Publisher];
  for (UINT i = 0; i < RTL_NUMBER_OF(g_wevt_boot_events); i++) {
    if (_wcsicmp(g_wevt_boot_events[i].provider, pub_name) == 0 &&
        en->Count < RTL_NUMBER_OF(en->Indices))
      en->Indices[en->Count++] = i;
  }
  *enum_out = en;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_get_next_event_metadata(
  void *enum_handle,
  unsigned long flags,
  unsigned long num_requested,
  unsigned long *num_returned,
  WEVT_RPC_VARIANT_LIST **instances
)
{
  (void)flags;
  *num_returned = 0;
  *instances = nullptr;
  WEVT_OBJECT *en = (WEVT_OBJECT *)enum_handle;
  if (!en || en->Magic != WEVT_MAGIC)
    return ERROR_INVALID_HANDLE;
  if (en->Pos >= en->Count || !num_requested)
    return WEVT_ERROR_NO_MORE_ITEMS;

  unsigned long avail = en->Count - en->Pos;
  unsigned long take = num_requested < avail ? num_requested : avail;
  WEVT_RPC_VARIANT_LIST *arr = MIDL_user_allocate(take * sizeof(*arr));
  if (!arr)
    return ERROR_NOT_ENOUGH_MEMORY;
  memset(arr, 0, take * sizeof(*arr));

  for (unsigned long i = 0; i < take; i++) {
    const WEVT_BOOT_EVENT *e = &g_wevt_boot_events[en->Indices[en->Pos++]];
    WEVT_RPC_VARIANT *v = MIDL_user_allocate(9 * sizeof(*v));
    if (!v)
      break;
    memset(v, 0, 9 * sizeof(*v));
    v[0].Type = WEVT_VAR_UINT32;
    v[0].Uint32Val = e->event_id;
    v[1].Type = WEVT_VAR_UINT32;
    v[1].Uint32Val = 0;
    v[2].Type = WEVT_VAR_UINT32;
    v[2].Uint32Val = 0;
    v[3].Type = WEVT_VAR_UINT32;
    v[3].Uint32Val = e->level;
    v[4].Type = WEVT_VAR_UINT32;
    v[4].Uint32Val = 0;
    v[5].Type = WEVT_VAR_UINT32;
    v[5].Uint32Val = e->task;
    v[6].Type = WEVT_VAR_UINT64;
    v[6].Uint64Val = 0x8000000000000000ull;
    v[7].Type = WEVT_VAR_UINT32;
    v[7].Uint32Val = e->event_id;
    v[8].Type = WEVT_VAR_STRING;
    v[8].StringVal = wevt_copy_str(L"<template/>");
    arr[i].Count = 9;
    arr[i].Props = v;
    (*num_returned)++;
  }
  *instances = arr;
  return ERROR_SUCCESS;
}

static unsigned long WINAPI wevt_get_classic_display_name(
  handle_t h,
  unsigned short *log_name,
  unsigned long locale,
  unsigned long flags,
  unsigned short **display_name
)
{
  (void)h;
  (void)locale;
  (void)flags;
  *display_name = wevt_copy_str(
    log_name ? (const WCHAR *)log_name : L""
  );
  return *display_name ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
}

/* NDR 2.0 format strings from Windows 11 wevtapi.dll. */
static const unsigned char g_wevt_type_format[] = {
  0x00, 0x00, 0x12, 0x00, 0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x25, 0x5c,
  0x11, 0x00, 0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x25, 0x5c, 0x12, 0x00,
  0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x10, 0x00, 0x25, 0x5c, 0x11, 0x04, 0x02, 0x00,
  0x30, 0xa8, 0x00, 0x00, 0x11, 0x04, 0x02, 0x00, 0x30, 0xa8,
  0x01, 0x01, 0x11, 0x0c, 0x08, 0x5c, 0x11, 0x14, 0x02, 0x00,
  0x12, 0x20, 0x12, 0x00, 0x1a, 0x03, 0x10, 0x00, 0x00, 0x00,
  0x06, 0x00, 0x36, 0x08, 0x40, 0x5b, 0x12, 0x08, 0x25, 0x5c,
  0x21, 0x03, 0x00, 0x00, 0x29, 0x54, 0x38, 0x00, 0x11, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00,
  0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0xca, 0xff,
  0x5c, 0x5b, 0x11, 0x04, 0x02, 0x00, 0x15, 0x03, 0x0c, 0x00,
  0x08, 0x08, 0x08, 0x5b, 0x30, 0x4b, 0x00, 0x00, 0x11, 0x14,
  0x02, 0x00, 0x12, 0x20, 0x02, 0x00, 0x1b, 0x03, 0x04, 0x00,
  0x29, 0x54, 0x20, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x08, 0x5b, 0x11, 0x14,
  0x02, 0x00, 0x12, 0x20, 0x02, 0x00, 0x1b, 0x00, 0x01, 0x00,
  0x29, 0x54, 0x38, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x01, 0x5b, 0x11, 0x04,
  0x02, 0x00, 0x30, 0xa8, 0x01, 0x00, 0x12, 0x00, 0x02, 0x00,
  0xb6, 0x25, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
  0x00, 0x00, 0x25, 0x5c, 0x11, 0x00, 0x02, 0x00, 0xb6, 0x25,
  0x0a, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
  0x25, 0x5c, 0x11, 0x04, 0x02, 0x00, 0x30, 0xa8, 0x02, 0x00,
  0x11, 0x14, 0x02, 0x00, 0x12, 0x20, 0x02, 0x00, 0x21, 0x03,
  0x00, 0x00, 0x29, 0x54, 0x30, 0x00, 0x11, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0xff, 0xff,
  0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x18, 0xff, 0x5c, 0x5b,
  0x30, 0x4d, 0x01, 0x00, 0x11, 0x00, 0x02, 0x00, 0xb6, 0x25,
  0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00,
  0x25, 0x5c, 0x12, 0x00, 0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x25, 0x5c,
  0x12, 0x00, 0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x25, 0x5c, 0x11, 0x00,
  0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x10, 0x00, 0x25, 0x5c, 0x11, 0x00, 0x02, 0x00,
  0xb6, 0x25, 0x0a, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80,
  0x00, 0x00, 0x25, 0x5c, 0x11, 0x00, 0x02, 0x00, 0xb6, 0x25,
  0x0a, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
  0x25, 0x5c, 0x30, 0x4d, 0x03, 0x00, 0xb7, 0x08, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x11, 0x00, 0x02, 0x00,
  0x1b, 0x00, 0x01, 0x00, 0x29, 0x00, 0x08, 0x00, 0x11, 0x00,
  0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
  0x01, 0x5b, 0x11, 0x00, 0x98, 0x01, 0x2b, 0x08, 0x08, 0x00,
  0xf8, 0xff, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x10, 0x00, 0x0b, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x01, 0x00, 0x00, 0x00,
  0x03, 0x80, 0x02, 0x00, 0x00, 0x00, 0x08, 0x80, 0x03, 0x00,
  0x00, 0x00, 0x0b, 0x80, 0x04, 0x00, 0x00, 0x00, 0x28, 0x00,
  0x05, 0x00, 0x00, 0x00, 0x26, 0x00, 0x06, 0x00, 0x00, 0x00,
  0x4c, 0x00, 0x07, 0x00, 0x00, 0x00, 0x6c, 0x00, 0x08, 0x00,
  0x00, 0x00, 0x8c, 0x00, 0x09, 0x00, 0x00, 0x00, 0xc0, 0x00,
  0x0a, 0x00, 0x00, 0x00, 0xf4, 0x00, 0xff, 0xff, 0x12, 0x08,
  0x25, 0x5c, 0x12, 0x00, 0x08, 0x00, 0x1d, 0x00, 0x08, 0x00,
  0x01, 0x5b, 0x15, 0x03, 0x10, 0x00, 0x08, 0x06, 0x06, 0x4c,
  0x00, 0xf1, 0xff, 0x5b, 0x1b, 0x00, 0x01, 0x00, 0x19, 0x00,
  0x00, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x03, 0x5b, 0x1a, 0x03, 0x10, 0x00,
  0x00, 0x00, 0x06, 0x00, 0x08, 0x40, 0x36, 0x5b, 0x12, 0x20,
  0xdc, 0xff, 0x1b, 0x03, 0x04, 0x00, 0x19, 0x00, 0x00, 0x00,
  0x11, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x08, 0x5b, 0x1a, 0x03, 0x10, 0x00, 0x00, 0x00,
  0x06, 0x00, 0x08, 0x40, 0x36, 0x5b, 0x12, 0x20, 0xdc, 0xff,
  0x1b, 0x07, 0x08, 0x00, 0x19, 0x00, 0x00, 0x00, 0x11, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00,
  0x0b, 0x5b, 0x1a, 0x03, 0x10, 0x00, 0x00, 0x00, 0x06, 0x00,
  0x08, 0x40, 0x36, 0x5b, 0x12, 0x20, 0xdc, 0xff, 0x21, 0x03,
  0x00, 0x00, 0x19, 0x00, 0x00, 0x00, 0x11, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0xff, 0xff,
  0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x12, 0x08, 0x25, 0x5c, 0x5c, 0x5b,
  0x1a, 0x03, 0x10, 0x00, 0x00, 0x00, 0x06, 0x00, 0x08, 0x40,
  0x36, 0x5b, 0x12, 0x20, 0xc8, 0xff, 0x21, 0x03, 0x00, 0x00,
  0x19, 0x00, 0x00, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0xff, 0xff, 0xff, 0xff,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x4c, 0x00, 0x22, 0xff, 0x5c, 0x5b, 0x1a, 0x03,
  0x10, 0x00, 0x00, 0x00, 0x06, 0x00, 0x08, 0x40, 0x36, 0x5b,
  0x12, 0x20, 0xc8, 0xff, 0x1a, 0x07, 0x18, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x0e, 0x08, 0x4c, 0x00, 0x98, 0xfe, 0x5c, 0x5b,
  0x21, 0x07, 0x00, 0x00, 0x19, 0x00, 0x00, 0x00, 0x11, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
  0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0xca, 0xff,
  0x5c, 0x5b, 0x1a, 0x03, 0x10, 0x00, 0x00, 0x00, 0x06, 0x00,
  0x08, 0x40, 0x36, 0x5b, 0x12, 0x20, 0xc8, 0xff, 0xb7, 0x08,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x30, 0x4b,
  0x02, 0x00, 0x12, 0x00, 0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x25, 0x5c,
  0x11, 0x04, 0x02, 0x00, 0x30, 0xeb, 0x04, 0x00, 0x30, 0x4b,
  0x01, 0x00, 0x11, 0x00, 0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x25, 0x5c,
  0x11, 0x00, 0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x25, 0x5c, 0x11, 0x00,
  0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x80, 0x00, 0x00, 0x25, 0x5c, 0x11, 0x04, 0x02, 0x00,
  0x30, 0xa8, 0x05, 0x00, 0x30, 0x49, 0x05, 0x00, 0xb7, 0x08,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x11, 0x00,
  0x02, 0x00, 0x1b, 0x00, 0x01, 0x00, 0x29, 0x00, 0x10, 0x00,
  0x11, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x20, 0x00, 0x01, 0x5b, 0x11, 0x14, 0x02, 0x00, 0x12, 0x20,
  0x02, 0x00, 0x21, 0x03, 0x00, 0x00, 0x29, 0x54, 0x10, 0x00,
  0x11, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20,
  0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x12, 0x08,
  0x25, 0x5c, 0x5c, 0x5b, 0x11, 0x00, 0x02, 0x00, 0xb6, 0x25,
  0x0a, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00,
  0x25, 0x5c, 0x11, 0x04, 0x18, 0xff, 0x11, 0x00, 0x02, 0x00,
  0xb6, 0x25, 0x0a, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x25, 0x5c, 0x11, 0x08, 0x25, 0x5c, 0x11, 0x14,
  0x02, 0x00, 0x12, 0x20, 0x02, 0x00, 0x21, 0x03, 0x00, 0x00,
  0x29, 0x54, 0x18, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x12, 0x08, 0x25, 0x5c, 0x5c, 0x5b, 0x12, 0x00,
  0x02, 0x00, 0xb6, 0x25, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x08, 0x00, 0x00, 0x25, 0x5c, 0x12, 0x00, 0x02, 0x00,
  0xb6, 0x25, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
  0x00, 0x00, 0x25, 0x5c, 0x11, 0x04, 0x02, 0x00, 0x30, 0xac,
  0x03, 0x00, 0x30, 0x49, 0x03, 0x00, 0x12, 0x00, 0x02, 0x00,
  0xb6, 0x25, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x10, 0x00, 0x25, 0x5c, 0x11, 0x04, 0x02, 0x00, 0x30, 0xa8,
  0x06, 0x01, 0x30, 0x4d, 0x06, 0x00, 0x11, 0x14, 0x02, 0x00,
  0x12, 0x20, 0x02, 0x00, 0x21, 0x03, 0x00, 0x00, 0x29, 0x54,
  0x18, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x01, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x4c, 0x00, 0x52, 0xfe, 0x5c, 0x5b, 0x11, 0x00, 0x02, 0x00,
  0xb6, 0x25, 0x0a, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x25, 0x5c, 0x11, 0x14, 0x00, 0xfd, 0x00, 0x00,
};

static const unsigned char g_wevt_proc_format[] = {
  0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x58, 0x00,
  0x32, 0x00, 0x00, 0x00, 0x08, 0x00, 0xc4, 0x00, 0x47, 0x0a,
  0x0a, 0x43, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x0b, 0x00, 0x08, 0x00, 0x02, 0x00, 0x0b, 0x00, 0x10, 0x00,
  0x14, 0x00, 0x0b, 0x00, 0x18, 0x00, 0x26, 0x00, 0x48, 0x00,
  0x20, 0x00, 0x08, 0x00, 0x10, 0x01, 0x28, 0x00, 0x3c, 0x00,
  0x10, 0x01, 0x30, 0x00, 0x44, 0x00, 0x50, 0x21, 0x38, 0x00,
  0x08, 0x00, 0x13, 0x20, 0x40, 0x00, 0x4c, 0x00, 0x12, 0x41,
  0x48, 0x00, 0x92, 0x00, 0x70, 0x00, 0x50, 0x00, 0x10, 0x00,
  0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x50, 0x00,
  0x30, 0x4a, 0x08, 0x00, 0x00, 0x00, 0x34, 0x00, 0x40, 0x00,
  0xc5, 0x09, 0x0a, 0x43, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0x9a, 0x00, 0x48, 0x00,
  0x10, 0x00, 0x08, 0x00, 0x48, 0x00, 0x18, 0x00, 0x08, 0x00,
  0x50, 0x21, 0x20, 0x00, 0x08, 0x00, 0x13, 0x20, 0x28, 0x00,
  0x9e, 0x00, 0x13, 0x20, 0x30, 0x00, 0x9e, 0x00, 0x50, 0x21,
  0x38, 0x00, 0x08, 0x00, 0x13, 0x20, 0x40, 0x00, 0xbc, 0x00,
  0x70, 0x00, 0x48, 0x00, 0x10, 0x00, 0x00, 0x68, 0x00, 0x00,
  0x00, 0x00, 0x02, 0x00, 0x50, 0x00, 0x30, 0x4a, 0x00, 0x00,
  0x00, 0x00, 0x3c, 0x00, 0x40, 0x00, 0x45, 0x0a, 0x0a, 0x43,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x00, 0x00, 0x9a, 0x00, 0x48, 0x00, 0x08, 0x00, 0x08, 0x00,
  0x48, 0x00, 0x10, 0x00, 0x08, 0x00, 0x48, 0x00, 0x18, 0x00,
  0x08, 0x00, 0x50, 0x21, 0x20, 0x00, 0x08, 0x00, 0x13, 0x20,
  0x28, 0x00, 0x9e, 0x00, 0x13, 0x20, 0x30, 0x00, 0x9e, 0x00,
  0x50, 0x21, 0x38, 0x00, 0x08, 0x00, 0x13, 0x20, 0x40, 0x00,
  0xbc, 0x00, 0x70, 0x00, 0x48, 0x00, 0x10, 0x00, 0x00, 0x68,
  0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x18, 0x00, 0x30, 0x4a,
  0x08, 0x00, 0x00, 0x00, 0x24, 0x00, 0x08, 0x00, 0xc4, 0x02,
  0x0a, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x08, 0x00, 0x9a, 0x00, 0x70, 0x00, 0x10, 0x00,
  0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00,
  0x18, 0x00, 0x32, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00,
  0x44, 0x02, 0x0a, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x10, 0x01, 0x08, 0x00, 0xde, 0x00, 0x70, 0x00,
  0x10, 0x00, 0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00,
  0x05, 0x00, 0x50, 0x00, 0x32, 0x00, 0x00, 0x00, 0x08, 0x00,
  0xc4, 0x00, 0x47, 0x09, 0x0a, 0x43, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x08, 0x00, 0xe2, 0x00,
  0x0b, 0x00, 0x10, 0x00, 0xf4, 0x00, 0x48, 0x00, 0x18, 0x00,
  0x08, 0x00, 0x10, 0x01, 0x20, 0x00, 0x0a, 0x01, 0x10, 0x01,
  0x28, 0x00, 0x44, 0x00, 0x50, 0x21, 0x30, 0x00, 0x08, 0x00,
  0x13, 0x20, 0x38, 0x00, 0x0e, 0x01, 0x12, 0x41, 0x40, 0x00,
  0x92, 0x00, 0x70, 0x00, 0x48, 0x00, 0x10, 0x00, 0x00, 0x68,
  0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x30, 0x00, 0x30, 0x4c,
  0x00, 0x00, 0x01, 0x00, 0x2c, 0x00, 0x38, 0x00, 0x46, 0x06,
  0x0a, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0x40, 0x01, 0x0b, 0x00, 0x08, 0x00,
  0x44, 0x01, 0x0b, 0x00, 0x10, 0x00, 0x56, 0x01, 0x48, 0x00,
  0x18, 0x00, 0x08, 0x00, 0x12, 0x41, 0x20, 0x00, 0x92, 0x00,
  0x70, 0x00, 0x28, 0x00, 0x10, 0x00, 0x00, 0x68, 0x00, 0x00,
  0x00, 0x00, 0x07, 0x00, 0x38, 0x00, 0x30, 0x4c, 0x00, 0x00,
  0x01, 0x00, 0x2c, 0x00, 0x38, 0x00, 0x46, 0x07, 0x0a, 0x41,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x00, 0x00, 0x40, 0x01, 0x0b, 0x00, 0x08, 0x00, 0x68, 0x01,
  0x0b, 0x00, 0x10, 0x00, 0x7a, 0x01, 0x0b, 0x00, 0x18, 0x00,
  0x8c, 0x01, 0x48, 0x00, 0x20, 0x00, 0x08, 0x00, 0x12, 0x41,
  0x28, 0x00, 0x92, 0x00, 0x70, 0x00, 0x30, 0x00, 0x10, 0x00,
  0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x30, 0x00,
  0x30, 0x4c, 0x00, 0x00, 0x01, 0x00, 0x34, 0x00, 0x38, 0x00,
  0x46, 0x06, 0x0a, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x40, 0x01, 0x0b, 0x00,
  0x08, 0x00, 0x9e, 0x01, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x48, 0x00, 0x18, 0x00, 0x08, 0x00, 0x12, 0x41, 0x20, 0x00,
  0x92, 0x00, 0x70, 0x00, 0x28, 0x00, 0x10, 0x00, 0x00, 0x68,
  0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x60, 0x00, 0x30, 0x4c,
  0x00, 0x00, 0x03, 0x00, 0x44, 0x00, 0x70, 0x00, 0x47, 0x0c,
  0x0a, 0x47, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0xb0, 0x01, 0x88, 0x00, 0x08, 0x00,
  0xb4, 0x01, 0x0b, 0x01, 0x10, 0x00, 0xc2, 0x01, 0x48, 0x00,
  0x18, 0x00, 0x08, 0x00, 0x0b, 0x01, 0x20, 0x00, 0x72, 0x03,
  0x48, 0x00, 0x28, 0x00, 0x08, 0x00, 0x48, 0x00, 0x30, 0x00,
  0x08, 0x00, 0x50, 0x21, 0x38, 0x00, 0x08, 0x00, 0x50, 0x21,
  0x40, 0x00, 0x08, 0x00, 0x13, 0x20, 0x48, 0x00, 0xbc, 0x00,
  0x12, 0x41, 0x50, 0x00, 0x92, 0x00, 0x70, 0x00, 0x58, 0x00,
  0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x00,
  0x60, 0x00, 0x32, 0x00, 0x00, 0x00, 0x20, 0x00, 0x70, 0x00,
  0x47, 0x0b, 0x0a, 0x47, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x88, 0x00, 0x08, 0x00, 0x82, 0x03, 0x0b, 0x01,
  0x10, 0x00, 0xc2, 0x01, 0x48, 0x00, 0x18, 0x00, 0x08, 0x00,
  0x0b, 0x01, 0x20, 0x00, 0x72, 0x03, 0x48, 0x00, 0x28, 0x00,
  0x08, 0x00, 0x48, 0x00, 0x30, 0x00, 0x08, 0x00, 0x50, 0x21,
  0x38, 0x00, 0x08, 0x00, 0x50, 0x21, 0x40, 0x00, 0x08, 0x00,
  0x13, 0x20, 0x48, 0x00, 0xbc, 0x00, 0x12, 0x41, 0x50, 0x00,
  0x92, 0x00, 0x70, 0x00, 0x58, 0x00, 0x10, 0x00, 0x00, 0x68,
  0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x50, 0x00, 0x30, 0x4a,
  0x00, 0x00, 0x02, 0x00, 0x3c, 0x00, 0x40, 0x00, 0x45, 0x0a,
  0x0a, 0x43, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0x8c, 0x03, 0x48, 0x00, 0x08, 0x00,
  0x08, 0x00, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00, 0x48, 0x00,
  0x18, 0x00, 0x08, 0x00, 0x50, 0x21, 0x20, 0x00, 0x08, 0x00,
  0x13, 0x20, 0x28, 0x00, 0x9e, 0x00, 0x13, 0x20, 0x30, 0x00,
  0x9e, 0x00, 0x50, 0x21, 0x38, 0x00, 0x08, 0x00, 0x13, 0x20,
  0x40, 0x00, 0xbc, 0x00, 0x70, 0x00, 0x48, 0x00, 0x10, 0x00,
  0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x38, 0x00,
  0x30, 0x4a, 0x00, 0x00, 0x02, 0x00, 0x44, 0x00, 0x38, 0x00,
  0x46, 0x07, 0x0a, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x8c, 0x03, 0x48, 0x00,
  0x08, 0x00, 0x0b, 0x00, 0x0b, 0x00, 0x10, 0x00, 0x90, 0x03,
  0x48, 0x00, 0x18, 0x00, 0x08, 0x00, 0x48, 0x00, 0x20, 0x00,
  0x08, 0x00, 0x12, 0x41, 0x28, 0x00, 0x92, 0x00, 0x70, 0x00,
  0x30, 0x00, 0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00,
  0x0d, 0x00, 0x10, 0x00, 0x30, 0xea, 0x00, 0x00, 0x04, 0x00,
  0x38, 0x00, 0x40, 0x00, 0x44, 0x02, 0x0a, 0x41, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x01, 0x00, 0x00,
  0xa6, 0x03, 0x70, 0x00, 0x08, 0x00, 0x10, 0x00, 0x00, 0x68,
  0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x10, 0x00, 0x30, 0x4a,
  0x00, 0x00, 0x01, 0x00, 0x24, 0x00, 0x08, 0x00, 0x44, 0x02,
  0x0a, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0xaa, 0x03, 0x70, 0x00, 0x08, 0x00,
  0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00,
  0x20, 0x00, 0x32, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00,
  0x46, 0x03, 0x0a, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x0b, 0x00, 0x08, 0x00, 0xae, 0x03, 0x48, 0x00,
  0x10, 0x00, 0x08, 0x00, 0x70, 0x00, 0x18, 0x00, 0x10, 0x00,
  0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x20, 0x00,
  0x32, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0x46, 0x03,
  0x0a, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x0b, 0x00, 0x08, 0x00, 0xc0, 0x03, 0x48, 0x00, 0x10, 0x00,
  0x08, 0x00, 0x70, 0x00, 0x18, 0x00, 0x10, 0x00, 0x00, 0x68,
  0x00, 0x00, 0x00, 0x00, 0x11, 0x00, 0x30, 0x00, 0x32, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x70, 0x00, 0x46, 0x05, 0x0a, 0x41,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x00,
  0x08, 0x00, 0xd2, 0x03, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x10, 0x01, 0x18, 0x00, 0xe8, 0x03, 0x12, 0x41, 0x20, 0x00,
  0x92, 0x00, 0x70, 0x00, 0x28, 0x00, 0x10, 0x00, 0x00, 0x68,
  0x00, 0x00, 0x00, 0x00, 0x12, 0x00, 0x30, 0x00, 0x30, 0x48,
  0x00, 0x00, 0x05, 0x00, 0x34, 0x00, 0x24, 0x00, 0x45, 0x06,
  0x0a, 0x43, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0xec, 0x03, 0x48, 0x00, 0x08, 0x00,
  0x08, 0x00, 0x88, 0x00, 0x10, 0x00, 0xf0, 0x03, 0x13, 0x01,
  0x18, 0x00, 0xfe, 0x03, 0x50, 0x21, 0x20, 0x00, 0x08, 0x00,
  0x70, 0x00, 0x28, 0x00, 0x10, 0x00, 0x00, 0x68, 0x00, 0x00,
  0x00, 0x00, 0x13, 0x00, 0x28, 0x00, 0x32, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x24, 0x00, 0x45, 0x04, 0x0a, 0x43, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48, 0x00, 0x08, 0x00,
  0x08, 0x00, 0x50, 0x21, 0x10, 0x00, 0x08, 0x00, 0x13, 0x20,
  0x18, 0x00, 0x14, 0x04, 0x70, 0x00, 0x20, 0x00, 0x10, 0x00,
  0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x14, 0x00, 0x28, 0x00,
  0x32, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0x47, 0x04,
  0x0a, 0x43, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x0b, 0x00, 0x08, 0x00, 0x46, 0x04, 0x48, 0x00, 0x10, 0x00,
  0x08, 0x00, 0x13, 0x41, 0x18, 0x00, 0x72, 0x03, 0x70, 0x00,
  0x20, 0x00, 0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00,
  0x15, 0x00, 0x30, 0x00, 0x32, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x38, 0x00, 0x46, 0x05, 0x0a, 0x45, 0x00, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x08, 0x00, 0x5c, 0x04,
  0x48, 0x00, 0x10, 0x00, 0x08, 0x00, 0x0b, 0x01, 0x18, 0x00,
  0x72, 0x03, 0x12, 0x41, 0x20, 0x00, 0x92, 0x00, 0x70, 0x00,
  0x28, 0x00, 0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00,
  0x16, 0x00, 0x28, 0x00, 0x32, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x24, 0x00, 0x45, 0x04, 0x0a, 0x43, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x48, 0x00, 0x08, 0x00, 0x08, 0x00,
  0x50, 0x21, 0x10, 0x00, 0x08, 0x00, 0x13, 0x20, 0x18, 0x00,
  0x14, 0x04, 0x70, 0x00, 0x20, 0x00, 0x10, 0x00, 0x00, 0x68,
  0x00, 0x00, 0x00, 0x00, 0x17, 0x00, 0x30, 0x00, 0x32, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x24, 0x00, 0x47, 0x05, 0x0a, 0x43,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x01,
  0x08, 0x00, 0x70, 0x04, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x50, 0x21, 0x18, 0x00, 0x08, 0x00, 0x13, 0x20, 0x20, 0x00,
  0x72, 0x04, 0x70, 0x00, 0x28, 0x00, 0x10, 0x00, 0x00, 0x68,
  0x00, 0x00, 0x00, 0x00, 0x18, 0x00, 0x40, 0x00, 0x32, 0x00,
  0x00, 0x00, 0x10, 0x00, 0x40, 0x00, 0x47, 0x07, 0x0a, 0x43,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x00,
  0x08, 0x00, 0xa4, 0x04, 0x0b, 0x00, 0x10, 0x00, 0xb6, 0x04,
  0x48, 0x00, 0x18, 0x00, 0x08, 0x00, 0x48, 0x00, 0x20, 0x00,
  0x08, 0x00, 0x13, 0x41, 0x28, 0x00, 0x72, 0x03, 0x10, 0x01,
  0x30, 0x00, 0xcc, 0x04, 0x70, 0x00, 0x38, 0x00, 0x10, 0x00,
  0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x19, 0x00, 0x28, 0x00,
  0x30, 0x48, 0x00, 0x00, 0x03, 0x00, 0x34, 0x00, 0x08, 0x00,
  0x45, 0x05, 0x0a, 0x43, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xd0, 0x04, 0x48, 0x00,
  0x08, 0x00, 0x08, 0x00, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x13, 0x41, 0x18, 0x00, 0x72, 0x03, 0x70, 0x00, 0x20, 0x00,
  0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x1a, 0x00,
  0x28, 0x00, 0x30, 0x4c, 0x00, 0x00, 0x03, 0x00, 0x2c, 0x00,
  0x40, 0x00, 0x46, 0x05, 0x0a, 0x41, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xb0, 0x01,
  0x48, 0x00, 0x08, 0x00, 0x08, 0x00, 0x0b, 0x00, 0x10, 0x00,
  0xd4, 0x04, 0x10, 0x01, 0x18, 0x00, 0xea, 0x04, 0x70, 0x00,
  0x20, 0x00, 0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00,
  0x1b, 0x00, 0x30, 0x00, 0x30, 0x4c, 0x00, 0x00, 0x06, 0x00,
  0x34, 0x00, 0x24, 0x00, 0x45, 0x06, 0x0a, 0x43, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00,
  0xee, 0x04, 0x48, 0x00, 0x08, 0x00, 0x08, 0x00, 0x48, 0x00,
  0x10, 0x00, 0x08, 0x00, 0x50, 0x21, 0x18, 0x00, 0x08, 0x00,
  0x13, 0x20, 0x20, 0x00, 0xf2, 0x04, 0x70, 0x00, 0x28, 0x00,
  0x10, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x1c, 0x00,
  0x30, 0x00, 0x32, 0x00, 0x00, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x47, 0x05, 0x0a, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x0b, 0x00, 0x08, 0x00, 0x24, 0x05, 0x48, 0x00,
  0x10, 0x00, 0x08, 0x00, 0x48, 0x00, 0x18, 0x00, 0x08, 0x00,
  0x13, 0x20, 0x20, 0x00, 0x36, 0x05, 0x70, 0x00, 0x28, 0x00,
  0x10, 0x00,
};

static const unsigned short g_wevt_fmt_offsets[] = {
  0x0000, 0x005a, 0x00b0, 0x010c, 0x0138, 0x0162, 0x01b6, 0x01fa,
  0x0244, 0x0288, 0x02f0, 0x0350, 0x03ac, 0x03f6, 0x0422, 0x044e,
  0x047e, 0x04ae, 0x04ea, 0x052e, 0x0564, 0x059a, 0x05d6, 0x060c,
  0x0648, 0x0690, 0x06ce, 0x070c, 0x0750,
};

static const SERVER_ROUTINE g_wevt_routines[29] = {
  (SERVER_ROUTINE)(void *)wevt_register_subscription,
  (SERVER_ROUTINE)(void *)wevt_subscription_next_async,
  (SERVER_ROUTINE)(void *)wevt_subscription_next,
  (SERVER_ROUTINE)(void *)wevt_subscription_wait_async,
  (SERVER_ROUTINE)(void *)wevt_register_control,
  (SERVER_ROUTINE)(void *)wevt_register_log_query,
  (SERVER_ROUTINE)(void *)wevt_clear_log,
  (SERVER_ROUTINE)(void *)wevt_export_log,
  (SERVER_ROUTINE)(void *)wevt_localize_export_log,
  (SERVER_ROUTINE)(void *)wevt_message_render,
  (SERVER_ROUTINE)(void *)wevt_message_render_default,
  (SERVER_ROUTINE)(void *)wevt_query_next,
  (SERVER_ROUTINE)(void *)wevt_query_seek,
  (SERVER_ROUTINE)(void *)wevt_close,
  (SERVER_ROUTINE)(void *)wevt_cancel,
  (SERVER_ROUTINE)(void *)wevt_assert_config,
  (SERVER_ROUTINE)(void *)wevt_retract_config,
  (SERVER_ROUTINE)(void *)wevt_open_log_handle,
  (SERVER_ROUTINE)(void *)wevt_get_log_file_info,
  (SERVER_ROUTINE)(void *)wevt_get_channel_list,
  (SERVER_ROUTINE)(void *)wevt_get_channel_config,
  (SERVER_ROUTINE)(void *)wevt_put_channel_config,
  (SERVER_ROUTINE)(void *)wevt_get_publisher_list,
  (SERVER_ROUTINE)(void *)wevt_get_publisher_list_for_channel,
  (SERVER_ROUTINE)(void *)wevt_get_publisher_metadata,
  (SERVER_ROUTINE)(void *)wevt_get_publisher_resource_metadata,
  (SERVER_ROUTINE)(void *)wevt_get_event_metadata_enum,
  (SERVER_ROUTINE)(void *)wevt_get_next_event_metadata,
  (SERVER_ROUTINE)(void *)wevt_get_classic_display_name,
};

static void __RPC_STUB wevt_dispatch_sync(PRPC_MESSAGE msg)
{
  NdrServerCall2(msg);
}

static void __RPC_STUB wevt_dispatch_async(PRPC_MESSAGE msg)
{
  NdrAsyncServerCall(msg);
}

static RPC_DISPATCH_FUNCTION g_wevt_dispatch_fns[29] = {
  wevt_dispatch_sync,
  wevt_dispatch_async,
  wevt_dispatch_sync,
  wevt_dispatch_async,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
  wevt_dispatch_sync,
};

static RPC_DISPATCH_TABLE g_wevt_dispatch = {
  29, g_wevt_dispatch_fns, 0,
};

static RPC_SERVER_INTERFACE g_wevt_ifspec;

static MIDL_STUB_DESC g_wevt_stub_desc = {
  .RpcInterfaceInformation = &g_wevt_ifspec,
  .pfnAllocate = MIDL_user_allocate,
  .pfnFree = MIDL_user_free,
  .apfnNdrRundownRoutines = g_wevt_rundown,
  .pFormatTypes = g_wevt_type_format,
  .fCheckBounds = 1,
  .Version = 0x60002,
  .MIDLVersion = 0x8010274,
  .mFlags = 0x2000001,
};

static MIDL_SERVER_INFO g_wevt_server_info = {
  .pStubDesc = &g_wevt_stub_desc,
  .DispatchTable = g_wevt_routines,
  .ProcString = g_wevt_proc_format,
  .FmtStringOffset = g_wevt_fmt_offsets,
};

static RPC_SERVER_INTERFACE g_wevt_ifspec = {
  sizeof(RPC_SERVER_INTERFACE),
  {
    { 0xf6beaff7, 0x1e19, 0x4fbb, { 0x9f, 0x8f, 0xb8, 0x9e, 0x20, 0x18, 0x33, 0x7c } },
    { 1, 0 },
  },
  {
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 } },
    { 2, 0 },
  },
  &g_wevt_dispatch,
  0,
  0,
  0,
  &g_wevt_server_info,
  0,
};

static RPC_STATUS RPC_ENTRY wevt_allow_local(
  RPC_IF_HANDLE iface,
  void *context
)
{
  (void)iface;
  (void)context;
  return RPC_S_OK;
}

typedef struct EVLOG_RECORD_WIRE {
  DWORD Length;
  DWORD Reserved;
  DWORD RecordNumber;
  DWORD TimeGenerated;
  DWORD TimeWritten;
  DWORD EventID;
  WORD EventType;
  WORD NumStrings;
  WORD EventCategory;
  WORD ReservedFlags;
  DWORD ClosingRecordNumber;
  DWORD StringOffset;
  DWORD UserSidLength;
  DWORD UserSidOffset;
  DWORD DataLength;
  DWORD DataOffset;
} EVLOG_RECORD_WIRE;

static BOOL evlog_log_has_source(HKEY log_key, LPCWSTR source)
{
  HKEY sub = nullptr;
  if (RegOpenKeyExW(log_key, source, 0, KEY_READ, &sub) == ERROR_SUCCESS) {
    RegCloseKey(sub);
    return TRUE;
  }
  DWORD type = 0;
  DWORD bytes = 0;
  if (RegQueryValueExW(log_key, L"Sources", nullptr, &type, nullptr, &bytes) !=
        ERROR_SUCCESS ||
      type != REG_MULTI_SZ || !bytes || bytes > 32768u) {
    return FALSE;
  }
  WCHAR *buf = SvcAllocZero(bytes + sizeof(WCHAR) * 2);
  if (!buf) {
    return FALSE;
  }
  BOOL found = FALSE;
  if (RegQueryValueExW(
        log_key, L"Sources", nullptr, &type, (BYTE *)buf, &bytes
      ) == ERROR_SUCCESS) {
    const WCHAR *p = buf;
    const WCHAR *end = buf + bytes / sizeof(WCHAR);
    while (p < end && *p) {
      if (!_wcsicmp(p, source)) {
        found = TRUE;
        break;
      }
      p += wcslen(p) + 1;
    }
  }
  SvcFree(buf);
  return found;
}

static int evlog_resolve_channel(LPCWSTR name, BOOL is_source)
{
  if (!name || !name[0]) {
    return 0;
  }
  if (!is_source) {
    int direct = find_channel((const unsigned short *)name);
    if (direct >= 0) {
      return direct;
    }
  }
  HKEY root = nullptr;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\EventLog",
        0, KEY_READ, &root
      ) == ERROR_SUCCESS) {
    for (DWORD i = 0;; i++) {
      WCHAR log_name[64];
      DWORD cch = RTL_NUMBER_OF(log_name);
      LSTATUS st = RegEnumKeyExW(
        root, i, log_name, &cch, nullptr, nullptr, nullptr, nullptr
      );
      if (st == ERROR_NO_MORE_ITEMS) {
        break;
      }
      if (st != ERROR_SUCCESS || !_wcsicmp(log_name, L"Parameters")) {
        continue;
      }
      HKEY log_key = nullptr;
      if (RegOpenKeyExW(root, log_name, 0, KEY_READ, &log_key) !=
          ERROR_SUCCESS) {
        continue;
      }
      BOOL match = evlog_log_has_source(log_key, name);
      RegCloseKey(log_key);
      if (match) {
        RegCloseKey(root);
        int ch = find_channel((const unsigned short *)log_name);
        return ch >= 0 ? ch : 0;
      }
    }
    RegCloseKey(root);
  }
  if (is_source) {
    if (!_wcsicmp(name, L"Service Control Manager") ||
        !_wcsicmp(name, L"EventLog") ||
        !_wcsicmp(name, L"Microsoft-Windows-Kernel-General")) {
      return 1;
    }
    if (!_wcsicmp(name, L"Security") ||
        !_wcsicmp(name, L"Microsoft-Windows-Security-Auditing")) {
      return 3;
    }
  }
  return 0;
}

static DWORD evlog_pack_classic(
  const WEVT_RECORD *e,
  BOOL wide,
  BYTE *dst,
  DWORD cap
)
{
  const WCHAR *computer = wevt_computer_name();
  DWORD src_bytes = 0;
  DWORD comp_bytes = 0;
  DWORD strs_bytes = 0;
  char src_a[128] = {};
  char comp_a[128] = {};
  char strs_a[512] = {};

  WORD num_strings = e->NumStrings;
  if (wide) {
    src_bytes = (DWORD)(wcslen(e->Provider) + 1) * sizeof(WCHAR);
    comp_bytes = (DWORD)(wcslen(computer) + 1) * sizeof(WCHAR);
    strs_bytes = e->StringsChars * sizeof(WCHAR);
  }
  else {
    int n = WideCharToMultiByte(
      CP_ACP, 0, e->Provider, -1, src_a, sizeof(src_a), nullptr, nullptr
    );
    src_bytes = n > 0 ? (DWORD)n : 1;
    n = WideCharToMultiByte(
      CP_ACP, 0, computer, -1, comp_a, sizeof(comp_a), nullptr, nullptr
    );
    comp_bytes = n > 0 ? (DWORD)n : 1;
    DWORD at = 0;
    WORD converted = 0;
    const WCHAR *p = e->Strings;
    const WCHAR *end = e->Strings + e->StringsChars;
    for (WORD i = 0; i < e->NumStrings && p < end; i++) {
      int k = WideCharToMultiByte(
        CP_ACP, 0, p, -1, strs_a + at, (int)(sizeof(strs_a) - at), nullptr,
        nullptr
      );
      if (k <= 0) {
        break;
      }
      at += (DWORD)k;
      p += wcslen(p) + 1;
      converted++;
    }
    strs_bytes = at;
    num_strings = converted;
  }

  DWORD off = (DWORD)sizeof(EVLOG_RECORD_WIRE) + src_bytes + comp_bytes;
  DWORD sid_off = off;
  DWORD str_off = off;
  off += strs_bytes;
  DWORD data_off = off;
  off += e->RawDataLen;
  DWORD padded = (off + 3u) & ~3u;
  DWORD total = padded + sizeof(DWORD);

  if (!dst || cap < total) {
    return total;
  }

  memset(dst, 0, total);
  EVLOG_RECORD_WIRE *r = (EVLOG_RECORD_WIRE *)dst;
  DWORD unix_ts = wevt_ft_to_unix(e->TimeFileTime);
  r->Length = total;
  r->Reserved = EVLOG_RECORD_SIGNATURE;
  r->RecordNumber = (DWORD)e->RecordId;
  r->TimeGenerated = unix_ts;
  r->TimeWritten = unix_ts;
  r->EventID = e->EventId;
  r->EventType = e->EventType;
  r->NumStrings = num_strings;
  r->EventCategory = e->EventCategory;
  r->StringOffset = str_off;
  r->UserSidLength = 0;
  r->UserSidOffset = sid_off;
  r->DataLength = e->RawDataLen;
  r->DataOffset = data_off;

  BYTE *cur = dst + sizeof(EVLOG_RECORD_WIRE);
  if (wide) {
    memcpy(cur, e->Provider, src_bytes);
    cur += src_bytes;
    memcpy(cur, computer, comp_bytes);
    cur += comp_bytes;
    if (strs_bytes) {
      memcpy(cur, e->Strings, strs_bytes);
    }
  }
  else {
    memcpy(cur, src_a, src_bytes);
    cur += src_bytes;
    memcpy(cur, comp_a, comp_bytes);
    cur += comp_bytes;
    if (strs_bytes) {
      memcpy(cur, strs_a, strs_bytes);
    }
  }
  if (e->RawDataLen) {
    memcpy(dst + data_off, e->RawData, e->RawDataLen);
  }
  *(DWORD *)(dst + padded) = total;
  return total;
}

#define EVEN_HANDLE_MAGIC 0x4E455645u
#define EVEN_STATUS_SUCCESS 0L
#define EVEN_STATUS_NOT_IMPLEMENTED ((long)0xC0000002L)
#define EVEN_STATUS_INVALID_HANDLE ((long)0xC0000008L)
#define EVEN_STATUS_INVALID_PARAMETER ((long)0xC000000DL)
#define EVEN_STATUS_END_OF_FILE ((long)0xC0000011L)
#define EVEN_STATUS_NO_MEMORY ((long)0xC0000017L)
#define EVEN_STATUS_BUFFER_TOO_SMALL ((long)0xC0000023L)
#define EVEN_STATUS_NOT_SUPPORTED ((long)0xC00000BBL)
#define EVEN_STATUS_INVALID_LEVEL ((long)0xC0000148L)

typedef struct EVEN_UNICODE_STRING {
  unsigned short Length;
  unsigned short MaximumLength;
  unsigned short *Buffer;
} EVEN_UNICODE_STRING;

typedef struct EVEN_ANSI_STRING {
  unsigned short Length;
  unsigned short MaximumLength;
  char *Buffer;
} EVEN_ANSI_STRING;

typedef struct EVEN_CLIENT_ID {
  unsigned long UniqueProcess;
  unsigned long UniqueThread;
} EVEN_CLIENT_ID;

_Static_assert(sizeof(EVEN_UNICODE_STRING) == 16, "EVEN_UNICODE_STRING size");
_Static_assert(sizeof(EVEN_ANSI_STRING) == 16, "EVEN_ANSI_STRING size");
_Static_assert(sizeof(EVEN_CLIENT_ID) == 8, "EVEN_CLIENT_ID size");

typedef struct EVEN_HANDLE {
  DWORD Magic;
  int Channel;
  BOOL IsSource;
  DWORD LastRecord;
  BOOL CursorSet;
  DWORD NotifyId;
  WCHAR Source[64];
} EVEN_HANDLE;

static EVEN_HANDLE *even_obj(void *h)
{
  EVEN_HANDLE *o = (EVEN_HANDLE *)h;
  return o && o->Magic == EVEN_HANDLE_MAGIC ? o : nullptr;
}

static void even_unnotify(DWORD notify_id)
{
  if (!notify_id) {
    return;
  }
  EnterCriticalSection(&g_wevt_lock);
  for (DWORD i = 0; i < WEVT_MAX_NOTIFIES; i++) {
    if (g_wevt_notifies[i].Used && g_wevt_notifies[i].Id == notify_id) {
      if (g_wevt_notifies[i].Event) {
        CloseHandle(g_wevt_notifies[i].Event);
      }
      memset(&g_wevt_notifies[i], 0, sizeof(g_wevt_notifies[i]));
      break;
    }
  }
  LeaveCriticalSection(&g_wevt_lock);
}

static void even_free_handle(EVEN_HANDLE *o)
{
  if (!o || o->Magic != EVEN_HANDLE_MAGIC) {
    return;
  }
  even_unnotify(o->NotifyId);
  o->Magic = 0;
  SvcFree(o);
}

static void WINAPI even_rundown(void *context)
{
  even_free_handle((EVEN_HANDLE *)context);
}

static const NDR_RUNDOWN g_even_rundown[1] = {
  even_rundown,
};

static void even_copy_ustr(
  const EVEN_UNICODE_STRING *src,
  WCHAR *dst,
  SIZE_T cap
)
{
  dst[0] = 0;
  if (!src || !src->Buffer || !src->Length) {
    return;
  }
  SIZE_T n = src->Length / sizeof(WCHAR);
  if (n >= cap) {
    n = cap - 1;
  }
  memcpy(dst, src->Buffer, n * sizeof(WCHAR));
  dst[n] = 0;
}

static void even_copy_astr(
  const EVEN_ANSI_STRING *src,
  WCHAR *dst,
  SIZE_T cap
)
{
  dst[0] = 0;
  if (!src || !src->Buffer || !src->Length) {
    return;
  }
  int n = MultiByteToWideChar(
    CP_ACP, 0, src->Buffer, src->Length, dst, (int)(cap - 1)
  );
  if (n > 0) {
    dst[n] = 0;
  }
  else {
    dst[0] = 0;
  }
}

static long even_open_common(
  const WCHAR *name,
  BOOL is_source,
  void **log_handle
)
{
  *log_handle = nullptr;
  EVEN_HANDLE *o = SvcAllocZero(sizeof(*o));
  if (!o) {
    return EVEN_STATUS_NO_MEMORY;
  }
  o->Magic = EVEN_HANDLE_MAGIC;
  o->Channel = evlog_resolve_channel(name, is_source);
  o->IsSource = is_source;
  if (name && name[0]) {
    SIZE_T n = wcslen(name);
    if (n >= RTL_NUMBER_OF(o->Source)) {
      n = RTL_NUMBER_OF(o->Source) - 1;
    }
    memcpy(o->Source, name, n * sizeof(WCHAR));
    o->Source[n] = 0;
  }
  *log_handle = o;
  return EVEN_STATUS_SUCCESS;
}

static long even_read_common(
  void *log_handle,
  unsigned long read_flags,
  unsigned long record_offset,
  unsigned long to_read,
  unsigned char *buffer,
  unsigned long *bytes_read,
  unsigned long *min_needed,
  BOOL wide
)
{
  *bytes_read = 0;
  *min_needed = 0;
  EVEN_HANDLE *o = even_obj(log_handle);
  if (!o) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  DWORD how = read_flags & (EVLOG_SEQUENTIAL_READ | EVLOG_SEEK_READ);
  DWORD way = read_flags & (EVLOG_FORWARDS_READ | EVLOG_BACKWARDS_READ);
  if ((how != EVLOG_SEQUENTIAL_READ && how != EVLOG_SEEK_READ) ||
      (way != EVLOG_FORWARDS_READ && way != EVLOG_BACKWARDS_READ) ||
      !buffer) {
    return EVEN_STATUS_INVALID_PARAMETER;
  }
  BOOL forward = way == EVLOG_FORWARDS_READ;

  EnterCriticalSection(&g_wevt_lock);
  wevt_init_store_locked();
  WEVT_CH_STORE *st = &g_wevt_store[o->Channel];
  if (!st->Count) {
    LeaveCriticalSection(&g_wevt_lock);
    return EVEN_STATUS_END_OF_FILE;
  }
  LONG idx = -1;
  if (how == EVLOG_SEEK_READ) {
    for (DWORD i = 0; i < st->Count; i++) {
      if ((DWORD)st->Items[i].RecordId == record_offset) {
        idx = (LONG)i;
        break;
      }
    }
  }
  else if (!o->CursorSet) {
    idx = forward ? 0 : (LONG)(st->Count - 1);
  }
  else if (forward) {
    for (DWORD i = 0; i < st->Count; i++) {
      if ((DWORD)st->Items[i].RecordId > o->LastRecord) {
        idx = (LONG)i;
        break;
      }
    }
  }
  else {
    for (LONG i = (LONG)st->Count - 1; i >= 0; i--) {
      if ((DWORD)st->Items[i].RecordId < o->LastRecord) {
        idx = i;
        break;
      }
    }
  }
  if (idx < 0) {
    LeaveCriticalSection(&g_wevt_lock);
    return EVEN_STATUS_END_OF_FILE;
  }
  DWORD written = 0;
  DWORD last_rec = o->LastRecord;
  while (idx >= 0 && (DWORD)idx < st->Count) {
    DWORD rec_len = evlog_pack_classic(
      &st->Items[idx], wide, buffer + written, to_read - written
    );
    if (written + rec_len > to_read) {
      if (written == 0) {
        *min_needed = rec_len;
        LeaveCriticalSection(&g_wevt_lock);
        return EVEN_STATUS_BUFFER_TOO_SMALL;
      }
      break;
    }
    last_rec = (DWORD)st->Items[idx].RecordId;
    written += rec_len;
    idx += forward ? 1 : -1;
  }
  o->CursorSet = TRUE;
  o->LastRecord = last_rec;
  *bytes_read = written;
  LeaveCriticalSection(&g_wevt_lock);
  return EVEN_STATUS_SUCCESS;
}

static long even_report_common(
  void *log_handle,
  ULONGLONG ft,
  const WCHAR *override_source,
  unsigned short event_type,
  unsigned short event_category,
  unsigned long event_id,
  unsigned short num_strings,
  const WCHAR *strings_flat,
  DWORD strings_chars,
  unsigned long data_size,
  const unsigned char *data,
  unsigned long *record_number,
  unsigned long *time_written
)
{
  EVEN_HANDLE *o = even_obj(log_handle);
  if (!o) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  const WCHAR *source =
    (override_source && override_source[0]) ? override_source : o->Source;
  if (!ft) {
    ft = wevt_now_filetime();
  }
  ULONG caller_pid = 0;
  if (I_RpcBindingInqLocalClientPID(nullptr, &caller_pid) != RPC_S_OK ||
      !caller_pid) {
    DWORD evlog_pid = RunServiceHostPid(L"EventLog");
    caller_pid = evlog_pid ? evlog_pid : GetCurrentProcessId();
  }
  EnterCriticalSection(&g_wevt_lock);
  wevt_init_store_locked();
  WEVT_RECORD *r = wevt_append_locked(
    o->Channel, ft, source, nullptr, event_id, event_type,
    wevt_type_to_level(event_type), event_category, caller_pid,
    GetCurrentThreadId(), num_strings, strings_flat, strings_chars, nullptr,
    data, data_size, TRUE
  );
  DWORD rec_id = r ? (DWORD)r->RecordId : 0;
  LeaveCriticalSection(&g_wevt_lock);
  if (record_number) {
    *record_number = rec_id;
  }
  if (time_written) {
    *time_written = wevt_ft_to_unix(ft);
  }
  return EVEN_STATUS_SUCCESS;
}

static WORD even_flatten_wstrings(
  unsigned short num_strings,
  EVEN_UNICODE_STRING **strings,
  WCHAR flat[256],
  DWORD *out_chars
)
{
  DWORD pos = 0;
  WORD stored = 0;
  for (WORD i = 0; i < num_strings && strings; i++) {
    EVEN_UNICODE_STRING *s = strings[i];
    SIZE_T slen = (s && s->Buffer) ? (s->Length / sizeof(WCHAR)) : 0;
    while (slen && !s->Buffer[slen - 1]) {
      slen--;
    }
    if (pos + slen + 1 > 256u) {
      break;
    }
    if (slen) {
      memcpy(flat + pos, s->Buffer, slen * sizeof(WCHAR));
    }
    flat[pos + slen] = 0;
    pos += (DWORD)slen + 1;
    stored++;
  }
  *out_chars = pos;
  return stored;
}

static WORD even_flatten_astrings(
  unsigned short num_strings,
  EVEN_ANSI_STRING **strings,
  WCHAR flat[256],
  DWORD *out_chars
)
{
  DWORD pos = 0;
  WORD stored = 0;
  for (WORD i = 0; i < num_strings && strings; i++) {
    EVEN_ANSI_STRING *s = strings[i];
    WCHAR tmp[256] = {};
    SIZE_T slen = 0;
    if (s && s->Buffer && s->Length) {
      int n = MultiByteToWideChar(
        CP_ACP, 0, s->Buffer, s->Length, tmp, RTL_NUMBER_OF(tmp) - 1
      );
      if (n > 0) {
        slen = (SIZE_T)n;
        while (slen && !tmp[slen - 1]) {
          slen--;
        }
      }
    }
    if (pos + slen + 1 > 256u) {
      break;
    }
    if (slen) {
      memcpy(flat + pos, tmp, slen * sizeof(WCHAR));
    }
    flat[pos + slen] = 0;
    pos += (DWORD)slen + 1;
    stored++;
  }
  *out_chars = pos;
  return stored;
}

static long WINAPI even_clear_w(void *h, EVEN_UNICODE_STRING *backup)
{
  EVEN_HANDLE *o = even_obj(h);
  if (!o) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  if (backup && backup->Length) {
    return EVEN_STATUS_NOT_SUPPORTED;
  }
  EnterCriticalSection(&g_wevt_lock);
  wevt_init_store_locked();
  g_wevt_store[o->Channel].Count = 0;
  LeaveCriticalSection(&g_wevt_lock);
  o->CursorSet = FALSE;
  o->LastRecord = 0;
  return EVEN_STATUS_SUCCESS;
}

static long WINAPI even_backup_w(void *h, EVEN_UNICODE_STRING *backup)
{
  (void)backup;
  return even_obj(h) ? EVEN_STATUS_NOT_SUPPORTED : EVEN_STATUS_INVALID_HANDLE;
}

static long WINAPI even_close(void **h)
{
  if (!h || !even_obj(*h)) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  even_free_handle((EVEN_HANDLE *)*h);
  *h = nullptr;
  return EVEN_STATUS_SUCCESS;
}

static long WINAPI even_deregister(void **h)
{
  return even_close(h);
}

static long WINAPI even_num_records(void *h, unsigned long *count)
{
  EVEN_HANDLE *o = even_obj(h);
  if (!o) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  EnterCriticalSection(&g_wevt_lock);
  wevt_init_store_locked();
  *count = g_wevt_store[o->Channel].Count;
  LeaveCriticalSection(&g_wevt_lock);
  return EVEN_STATUS_SUCCESS;
}

static long WINAPI even_oldest_record(void *h, unsigned long *oldest)
{
  EVEN_HANDLE *o = even_obj(h);
  if (!o) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  EnterCriticalSection(&g_wevt_lock);
  wevt_init_store_locked();
  WEVT_CH_STORE *st = &g_wevt_store[o->Channel];
  *oldest = st->Count ? (DWORD)st->Items[0].RecordId
                      : (DWORD)(st->NextRecord + 1);
  LeaveCriticalSection(&g_wevt_lock);
  return EVEN_STATUS_SUCCESS;
}

static long WINAPI even_change_notify(
  void *h,
  EVEN_CLIENT_ID client_id,
  unsigned long event_handle
)
{
  EVEN_HANDLE *o = even_obj(h);
  if (!o) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  if (!event_handle) {
    return EVEN_STATUS_INVALID_PARAMETER;
  }
  HANDLE proc = OpenProcess(
    EVLOG_PROCESS_DUP_HANDLE, FALSE, client_id.UniqueProcess
  );
  if (!proc) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  HANDLE dup = nullptr;
  BOOL ok = DuplicateHandle(
    proc, (HANDLE)(ULONG_PTR)event_handle, GetCurrentProcess(), &dup,
    EVLOG_EVENT_MODIFY_STATE, FALSE, 0
  );
  CloseHandle(proc);
  if (!ok || !dup) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  EnterCriticalSection(&g_wevt_lock);
  if (o->NotifyId) {
    for (DWORD i = 0; i < WEVT_MAX_NOTIFIES; i++) {
      if (g_wevt_notifies[i].Used && g_wevt_notifies[i].Id == o->NotifyId) {
        if (g_wevt_notifies[i].Event) {
          CloseHandle(g_wevt_notifies[i].Event);
        }
        g_wevt_notifies[i].Event = dup;
        g_wevt_notifies[i].Channel = o->Channel;
        dup = nullptr;
        break;
      }
    }
  }
  if (dup) {
    BOOL placed = FALSE;
    for (DWORD i = 0; i < WEVT_MAX_NOTIFIES; i++) {
      if (!g_wevt_notifies[i].Used) {
        g_wevt_notifies[i].Used = TRUE;
        g_wevt_notifies[i].Id = ++g_wevt_notify_seq;
        g_wevt_notifies[i].Channel = o->Channel;
        g_wevt_notifies[i].Event = dup;
        o->NotifyId = g_wevt_notifies[i].Id;
        placed = TRUE;
        break;
      }
    }
    if (!placed) {
      CloseHandle(dup);
      LeaveCriticalSection(&g_wevt_lock);
      return EVEN_STATUS_NO_MEMORY;
    }
  }
  LeaveCriticalSection(&g_wevt_lock);
  return EVEN_STATUS_SUCCESS;
}

static long WINAPI even_open_w(
  unsigned short *server,
  EVEN_UNICODE_STRING *module,
  EVEN_UNICODE_STRING *reg_module,
  unsigned long major,
  unsigned long minor,
  void **log_handle
)
{
  (void)server;
  (void)reg_module;
  (void)major;
  (void)minor;
  WCHAR name[64];
  even_copy_ustr(module, name, RTL_NUMBER_OF(name));
  return even_open_common(name, FALSE, log_handle);
}

static long WINAPI even_register_w(
  unsigned short *server,
  EVEN_UNICODE_STRING *module,
  EVEN_UNICODE_STRING *reg_module,
  unsigned long major,
  unsigned long minor,
  void **log_handle
)
{
  (void)server;
  (void)reg_module;
  (void)major;
  (void)minor;
  WCHAR name[64];
  even_copy_ustr(module, name, RTL_NUMBER_OF(name));
  return even_open_common(name, TRUE, log_handle);
}

static long WINAPI even_open_backup_w(
  unsigned short *server,
  EVEN_UNICODE_STRING *backup,
  unsigned long major,
  unsigned long minor,
  void **log_handle
)
{
  (void)server;
  (void)backup;
  (void)major;
  (void)minor;
  *log_handle = nullptr;
  return EVEN_STATUS_NOT_SUPPORTED;
}

static long WINAPI even_read_w(
  void *h,
  unsigned long flags,
  unsigned long offset,
  unsigned long to_read,
  unsigned char *buffer,
  unsigned long *bytes_read,
  unsigned long *min_needed
)
{
  return even_read_common(
    h, flags, offset, to_read, buffer, bytes_read, min_needed, TRUE
  );
}

static long WINAPI even_report_w(
  void *h,
  unsigned long time_sec,
  unsigned short event_type,
  unsigned short event_category,
  unsigned long event_id,
  unsigned short num_strings,
  unsigned long data_size,
  EVEN_UNICODE_STRING *computer,
  void *user_sid,
  EVEN_UNICODE_STRING **strings,
  unsigned char *data,
  unsigned short flags,
  unsigned long *record_number,
  unsigned long *time_written
)
{
  (void)time_sec;
  (void)computer;
  (void)user_sid;
  (void)flags;
  WCHAR flat[256] = {};
  DWORD chars = 0;
  WORD stored = even_flatten_wstrings(num_strings, strings, flat, &chars);
  return even_report_common(
    h, 0, nullptr, event_type, event_category, event_id, stored, flat, chars,
    data_size, data, record_number, time_written
  );
}

static long WINAPI even_clear_a(void *h, EVEN_ANSI_STRING *backup)
{
  EVEN_HANDLE *o = even_obj(h);
  if (!o) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  if (backup && backup->Length) {
    return EVEN_STATUS_NOT_SUPPORTED;
  }
  EnterCriticalSection(&g_wevt_lock);
  wevt_init_store_locked();
  g_wevt_store[o->Channel].Count = 0;
  LeaveCriticalSection(&g_wevt_lock);
  o->CursorSet = FALSE;
  o->LastRecord = 0;
  return EVEN_STATUS_SUCCESS;
}

static long WINAPI even_backup_a(void *h, EVEN_ANSI_STRING *backup)
{
  (void)backup;
  return even_obj(h) ? EVEN_STATUS_NOT_SUPPORTED : EVEN_STATUS_INVALID_HANDLE;
}

static long WINAPI even_open_a(
  char *server,
  EVEN_ANSI_STRING *module,
  EVEN_ANSI_STRING *reg_module,
  unsigned long major,
  unsigned long minor,
  void **log_handle
)
{
  (void)server;
  (void)reg_module;
  (void)major;
  (void)minor;
  WCHAR name[64];
  even_copy_astr(module, name, RTL_NUMBER_OF(name));
  return even_open_common(name, FALSE, log_handle);
}

static long WINAPI even_register_a(
  char *server,
  EVEN_ANSI_STRING *module,
  EVEN_ANSI_STRING *reg_module,
  unsigned long major,
  unsigned long minor,
  void **log_handle
)
{
  (void)server;
  (void)reg_module;
  (void)major;
  (void)minor;
  WCHAR name[64];
  even_copy_astr(module, name, RTL_NUMBER_OF(name));
  return even_open_common(name, TRUE, log_handle);
}

static long WINAPI even_open_backup_a(
  char *server,
  EVEN_ANSI_STRING *backup,
  unsigned long major,
  unsigned long minor,
  void **log_handle
)
{
  (void)server;
  (void)backup;
  (void)major;
  (void)minor;
  *log_handle = nullptr;
  return EVEN_STATUS_NOT_SUPPORTED;
}

static long WINAPI even_read_a(
  void *h,
  unsigned long flags,
  unsigned long offset,
  unsigned long to_read,
  unsigned char *buffer,
  unsigned long *bytes_read,
  unsigned long *min_needed
)
{
  return even_read_common(
    h, flags, offset, to_read, buffer, bytes_read, min_needed, FALSE
  );
}

static long WINAPI even_report_a(
  void *h,
  unsigned long time_sec,
  unsigned short event_type,
  unsigned short event_category,
  unsigned long event_id,
  unsigned short num_strings,
  unsigned long data_size,
  EVEN_ANSI_STRING *computer,
  void *user_sid,
  EVEN_ANSI_STRING **strings,
  unsigned char *data,
  unsigned short flags,
  unsigned long *record_number,
  unsigned long *time_written
)
{
  (void)time_sec;
  (void)computer;
  (void)user_sid;
  (void)flags;
  WCHAR flat[256] = {};
  DWORD chars = 0;
  WORD stored = even_flatten_astrings(num_strings, strings, flat, &chars);
  return even_report_common(
    h, 0, nullptr, event_type, event_category, event_id, stored, flat, chars,
    data_size, data, record_number, time_written
  );
}

static long WINAPI even_cluster_reg(
  unsigned short *server,
  unsigned long *size,
  unsigned char **buf
)
{
  (void)server;
  if (size) {
    *size = 0;
  }
  if (buf) {
    *buf = nullptr;
  }
  return EVEN_STATUS_NOT_IMPLEMENTED;
}

static long WINAPI even_cluster_dereg(unsigned short *server)
{
  (void)server;
  return EVEN_STATUS_NOT_IMPLEMENTED;
}

static long WINAPI even_cluster_write(
  unsigned short *server,
  unsigned long size,
  unsigned char *buf
)
{
  (void)server;
  (void)size;
  (void)buf;
  return EVEN_STATUS_NOT_IMPLEMENTED;
}

static long WINAPI even_get_log_info(
  void *h,
  unsigned long info_level,
  unsigned char *buffer,
  unsigned long buf_size,
  unsigned long *bytes_needed
)
{
  if (!even_obj(h)) {
    return EVEN_STATUS_INVALID_HANDLE;
  }
  if (info_level != 0) {
    return EVEN_STATUS_INVALID_LEVEL;
  }
  *bytes_needed = sizeof(DWORD);
  if (buf_size < sizeof(DWORD)) {
    return EVEN_STATUS_BUFFER_TOO_SMALL;
  }
  memset(buffer, 0, sizeof(DWORD));
  return EVEN_STATUS_SUCCESS;
}

static long WINAPI even_flush(void *h)
{
  return even_obj(h) ? EVEN_STATUS_SUCCESS : EVEN_STATUS_INVALID_HANDLE;
}

static long WINAPI even_report_source_w(
  void *h,
  unsigned long time_sec,
  unsigned short event_type,
  unsigned short event_category,
  unsigned long event_id,
  EVEN_UNICODE_STRING *source_name,
  unsigned short num_strings,
  unsigned long data_size,
  EVEN_UNICODE_STRING *computer,
  void *user_sid,
  EVEN_UNICODE_STRING **strings,
  unsigned char *data,
  unsigned short flags,
  unsigned long *record_number,
  unsigned long *time_written
)
{
  (void)time_sec;
  (void)computer;
  (void)user_sid;
  (void)flags;
  WCHAR src[64];
  even_copy_ustr(source_name, src, RTL_NUMBER_OF(src));
  WCHAR flat[256] = {};
  DWORD chars = 0;
  WORD stored = even_flatten_wstrings(num_strings, strings, flat, &chars);
  return even_report_common(
    h, 0, src, event_type, event_category, event_id, stored, flat, chars,
    data_size, data, record_number, time_written
  );
}

static long WINAPI even_report_ex_w(
  void *h,
  const FILETIME *time_gen,
  unsigned short event_type,
  unsigned short event_category,
  unsigned long event_id,
  unsigned short num_strings,
  unsigned long data_size,
  EVEN_UNICODE_STRING *computer,
  void *user_sid,
  EVEN_UNICODE_STRING **strings,
  unsigned char *data,
  unsigned short flags,
  unsigned long *record_number
)
{
  (void)computer;
  (void)user_sid;
  (void)flags;
  ULONGLONG ft = time_gen
                   ? (((ULONGLONG)time_gen->dwHighDateTime << 32) |
                      time_gen->dwLowDateTime)
                   : 0;
  WCHAR flat[256] = {};
  DWORD chars = 0;
  WORD stored = even_flatten_wstrings(num_strings, strings, flat, &chars);
  return even_report_common(
    h, ft, nullptr, event_type, event_category, event_id, stored, flat, chars,
    data_size, data, record_number, nullptr
  );
}

static long WINAPI even_report_ex_a(
  void *h,
  const FILETIME *time_gen,
  unsigned short event_type,
  unsigned short event_category,
  unsigned long event_id,
  unsigned short num_strings,
  unsigned long data_size,
  EVEN_ANSI_STRING *computer,
  void *user_sid,
  EVEN_ANSI_STRING **strings,
  unsigned char *data,
  unsigned short flags,
  unsigned long *record_number
)
{
  (void)computer;
  (void)user_sid;
  (void)flags;
  ULONGLONG ft = time_gen
                   ? (((ULONGLONG)time_gen->dwHighDateTime << 32) |
                      time_gen->dwLowDateTime)
                   : 0;
  WCHAR flat[256] = {};
  DWORD chars = 0;
  WORD stored = even_flatten_astrings(num_strings, strings, flat, &chars);
  return even_report_common(
    h, ft, nullptr, event_type, event_category, event_id, stored, flat, chars,
    data_size, data, record_number, nullptr
  );
}

static const unsigned char g_even_type_format[] = {
  0x00, 0x00, 0x30, 0x49, 0x00, 0x00, 0x12, 0x00, 0x28, 0x00,
  0x1c, 0x01, 0x02, 0x00, 0x17, 0x55, 0x02, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x17, 0x55, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x5b, 0x1a, 0x03,
  0x10, 0x00, 0x00, 0x00, 0x08, 0x00, 0x06, 0x06, 0x40, 0x36,
  0x5c, 0x5b, 0x12, 0x20, 0xca, 0xff, 0x11, 0x00, 0xec, 0xff,
  0x11, 0x04, 0x02, 0x00, 0x30, 0xe9, 0x00, 0x00, 0x11, 0x0c,
  0x08, 0x5c, 0x15, 0x03, 0x08, 0x00, 0x08, 0x08, 0x5c, 0x5b,
  0x12, 0x08, 0x25, 0x5c, 0x11, 0x04, 0x02, 0x00, 0x30, 0xa8,
  0x00, 0x00, 0xb7, 0x08, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff,
  0x07, 0x00, 0x11, 0x00, 0x02, 0x00, 0x1b, 0x00, 0x01, 0x00,
  0x29, 0x00, 0x18, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0xff, 0xff, 0x07, 0x00, 0x01, 0x5b, 0xb7, 0x06,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xb7, 0x08,
  0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x00, 0x00, 0x12, 0x00,
  0x28, 0x00, 0x1d, 0x00, 0x06, 0x00, 0x02, 0x5b, 0x15, 0x00,
  0x06, 0x00, 0x4c, 0x00, 0xf4, 0xff, 0x5c, 0x5b, 0x1b, 0x03,
  0x04, 0x00, 0x04, 0x00, 0xf9, 0xff, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x5b,
  0x17, 0x03, 0x08, 0x00, 0xe6, 0xff, 0x02, 0x02, 0x4c, 0x00,
  0xd6, 0xff, 0x5c, 0x5b, 0x12, 0x00, 0x02, 0x00, 0x21, 0x03,
  0x00, 0x00, 0x27, 0x00, 0x28, 0x00, 0x11, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xff, 0xff,
  0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x12, 0x00, 0x30, 0xff, 0x5c, 0x5b,
  0x12, 0x20, 0x02, 0x00, 0x1b, 0x00, 0x01, 0x00, 0x29, 0x00,
  0x30, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0xf0, 0x00, 0x00, 0x01, 0x5b, 0x12, 0x08, 0x08, 0x5c,
  0x12, 0x00, 0x18, 0x00, 0x1b, 0x00, 0x01, 0x00, 0x17, 0x00,
  0x02, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x02, 0x5b, 0x1a, 0x03, 0x10, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x06, 0x06, 0x40, 0x36, 0x5c, 0x5b,
  0x12, 0x20, 0xda, 0xff, 0x11, 0x00, 0xec, 0xff, 0x12, 0x08,
  0x22, 0x5c, 0xb7, 0x08, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff,
  0x07, 0x00, 0xb7, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
  0x00, 0x00, 0xb7, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0,
  0x00, 0x00, 0x12, 0x00, 0x02, 0x00, 0x21, 0x03, 0x00, 0x00,
  0x27, 0x00, 0x28, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x12, 0x00, 0x9e, 0xff, 0x5c, 0x5b, 0x11, 0x04,
  0x02, 0x00, 0xb7, 0x08, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff,
  0x07, 0x00, 0x11, 0x14, 0x02, 0x00, 0x12, 0x20, 0x02, 0x00,
  0x1b, 0x00, 0x01, 0x00, 0x29, 0x54, 0x08, 0x00, 0x11, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0x07, 0x00,
  0x01, 0x5b, 0xb7, 0x08, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff,
  0x07, 0x00, 0x11, 0x00, 0x02, 0x00, 0x1b, 0x00, 0x01, 0x00,
  0x29, 0x00, 0x08, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0xff, 0xff, 0x07, 0x00, 0x01, 0x5b, 0x11, 0x00,
  0x02, 0x00, 0x1b, 0x00, 0x01, 0x00, 0x29, 0x00, 0x18, 0x00,
  0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04,
  0x00, 0x00, 0x01, 0x5b, 0xb7, 0x08, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x04, 0x00, 0x00, 0xb7, 0x06, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x01, 0x00, 0x00, 0xb7, 0x08, 0x00, 0x00, 0x00, 0x00,
  0x00, 0xf0, 0x00, 0x00, 0x12, 0x00, 0x02, 0x00, 0x21, 0x03,
  0x00, 0x00, 0x27, 0x00, 0x30, 0x00, 0x11, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xff, 0xff,
  0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x12, 0x00, 0xdc, 0xfd, 0x5c, 0x5b,
  0x12, 0x20, 0x02, 0x00, 0x1b, 0x00, 0x01, 0x00, 0x29, 0x00,
  0x38, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0xf0, 0x00, 0x00, 0x01, 0x5b, 0x11, 0x00, 0xde, 0xfd,
  0xb7, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
  0xb7, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x00, 0x00,
  0x12, 0x00, 0x02, 0x00, 0x21, 0x03, 0x00, 0x00, 0x27, 0x00,
  0x28, 0x00, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x01, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x12, 0x00, 0x7c, 0xfd, 0x5c, 0x5b, 0xb7, 0x06, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xb7, 0x08, 0x00, 0x00,
  0x00, 0x00, 0x00, 0xf0, 0x00, 0x00, 0x12, 0x00, 0x02, 0x00,
  0x21, 0x03, 0x00, 0x00, 0x27, 0x00, 0x28, 0x00, 0x11, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
  0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x12, 0x00, 0x46, 0xfe,
  0x5c, 0x5b, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0xa4, 0x05, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0xff, 0xff, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x06,
  0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const unsigned char g_even_proc_format[] = {
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x00,
  0x30, 0x48, 0x00, 0x00, 0x00, 0x00, 0x24, 0x00, 0x08, 0x00,
  0x46, 0x03, 0x0a, 0x45, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x0b, 0x00,
  0x08, 0x00, 0x06, 0x00, 0x70, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x18, 0x00,
  0x30, 0x48, 0x00, 0x00, 0x00, 0x00, 0x24, 0x00, 0x08, 0x00,
  0x46, 0x03, 0x0a, 0x45, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x0b, 0x01,
  0x08, 0x00, 0x30, 0x00, 0x70, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x10, 0x00,
  0x30, 0xe8, 0x00, 0x00, 0x00, 0x00, 0x38, 0x00, 0x40, 0x00,
  0x44, 0x02, 0x0a, 0x47, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x18, 0x01, 0x00, 0x00, 0x4a, 0x00, 0x70, 0x00,
  0x08, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00,
  0x03, 0x00, 0x10, 0x00, 0x30, 0xe8, 0x00, 0x00, 0x00, 0x00,
  0x38, 0x00, 0x40, 0x00, 0x44, 0x02, 0x0a, 0x47, 0x01, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x01, 0x00, 0x00,
  0x4a, 0x00, 0x70, 0x00, 0x08, 0x00, 0x08, 0x00, 0x00, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x18, 0x00, 0x30, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x24, 0x00, 0x24, 0x00, 0x44, 0x03,
  0x0a, 0x45, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x50, 0x21, 0x08, 0x00,
  0x08, 0x00, 0x70, 0x00, 0x10, 0x00, 0x08, 0x00, 0x00, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x18, 0x00, 0x30, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x24, 0x00, 0x24, 0x00, 0x44, 0x03,
  0x0a, 0x45, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x50, 0x21, 0x08, 0x00,
  0x08, 0x00, 0x70, 0x00, 0x10, 0x00, 0x08, 0x00, 0x00, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x20, 0x00, 0x30, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x44, 0x00, 0x08, 0x00, 0x44, 0x04,
  0x0a, 0x45, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8a, 0x00, 0x08, 0x00,
  0x52, 0x00, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00, 0x70, 0x00,
  0x18, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00,
  0x07, 0x00, 0x38, 0x00, 0x31, 0x08, 0x00, 0x00, 0x00, 0x5c,
  0x10, 0x00, 0x40, 0x00, 0x46, 0x07, 0x0a, 0x47, 0x01, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x00, 0x00,
  0x5a, 0x00, 0x0b, 0x01, 0x08, 0x00, 0x30, 0x00, 0x0b, 0x01,
  0x10, 0x00, 0x30, 0x00, 0x48, 0x00, 0x18, 0x00, 0x08, 0x00,
  0x48, 0x00, 0x20, 0x00, 0x08, 0x00, 0x10, 0x01, 0x28, 0x00,
  0x62, 0x00, 0x70, 0x00, 0x30, 0x00, 0x08, 0x00, 0x00, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x38, 0x00, 0x31, 0x08,
  0x00, 0x00, 0x00, 0x5c, 0x10, 0x00, 0x40, 0x00, 0x46, 0x07,
  0x0a, 0x47, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x0b, 0x00, 0x00, 0x00, 0x5a, 0x00, 0x0b, 0x01, 0x08, 0x00,
  0x30, 0x00, 0x0b, 0x01, 0x10, 0x00, 0x30, 0x00, 0x48, 0x00,
  0x18, 0x00, 0x08, 0x00, 0x48, 0x00, 0x20, 0x00, 0x08, 0x00,
  0x10, 0x01, 0x28, 0x00, 0x62, 0x00, 0x70, 0x00, 0x30, 0x00,
  0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00,
  0x30, 0x00, 0x31, 0x08, 0x00, 0x00, 0x00, 0x5c, 0x10, 0x00,
  0x40, 0x00, 0x46, 0x06, 0x0a, 0x47, 0x01, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x5a, 0x00,
  0x0b, 0x01, 0x08, 0x00, 0x30, 0x00, 0x48, 0x00, 0x10, 0x00,
  0x08, 0x00, 0x48, 0x00, 0x18, 0x00, 0x08, 0x00, 0x10, 0x01,
  0x20, 0x00, 0x62, 0x00, 0x70, 0x00, 0x28, 0x00, 0x08, 0x00,
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x40, 0x00,
  0x30, 0x48, 0x00, 0x00, 0x00, 0x00, 0x3c, 0x00, 0x40, 0x00,
  0x45, 0x08, 0x0a, 0x47, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x48, 0x00,
  0x08, 0x00, 0x08, 0x00, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x88, 0x00, 0x18, 0x00, 0x66, 0x00, 0x13, 0x01, 0x20, 0x00,
  0x74, 0x00, 0x50, 0x21, 0x28, 0x00, 0x08, 0x00, 0x50, 0x21,
  0x30, 0x00, 0x08, 0x00, 0x70, 0x00, 0x38, 0x00, 0x08, 0x00,
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x78, 0x00,
  0x30, 0x48, 0x00, 0x00, 0x00, 0x00, 0x8c, 0x00, 0x40, 0x00,
  0x46, 0x0f, 0x0a, 0x45, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x48, 0x00,
  0x08, 0x00, 0x08, 0x00, 0x48, 0x00, 0x10, 0x00, 0x06, 0x00,
  0x48, 0x00, 0x18, 0x00, 0x06, 0x00, 0x48, 0x00, 0x20, 0x00,
  0x08, 0x00, 0x88, 0x00, 0x28, 0x00, 0x8a, 0x00, 0x88, 0x00,
  0x30, 0x00, 0x94, 0x00, 0x0b, 0x01, 0x38, 0x00, 0x30, 0x00,
  0x0b, 0x00, 0x40, 0x00, 0x9e, 0x00, 0x0b, 0x00, 0x48, 0x00,
  0xd6, 0x00, 0x0b, 0x00, 0x50, 0x00, 0x04, 0x01, 0x48, 0x00,
  0x58, 0x00, 0x06, 0x00, 0x1a, 0x00, 0x60, 0x00, 0x1e, 0x01,
  0x1a, 0x00, 0x68, 0x00, 0x1e, 0x01, 0x70, 0x00, 0x70, 0x00,
  0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x0c, 0x00,
  0x18, 0x00, 0x30, 0x48, 0x00, 0x00, 0x00, 0x00, 0x24, 0x00,
  0x08, 0x00, 0x46, 0x03, 0x0a, 0x45, 0x00, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00,
  0x0b, 0x00, 0x08, 0x00, 0x22, 0x01, 0x70, 0x00, 0x10, 0x00,
  0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x0d, 0x00,
  0x18, 0x00, 0x30, 0x48, 0x00, 0x00, 0x00, 0x00, 0x24, 0x00,
  0x08, 0x00, 0x46, 0x03, 0x0a, 0x45, 0x00, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00,
  0x0b, 0x01, 0x08, 0x00, 0x3c, 0x01, 0x70, 0x00, 0x10, 0x00,
  0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x00,
  0x38, 0x00, 0x31, 0x08, 0x00, 0x00, 0x01, 0x5c, 0x10, 0x00,
  0x40, 0x00, 0x46, 0x07, 0x0a, 0x47, 0x01, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x52, 0x01,
  0x0b, 0x01, 0x08, 0x00, 0x3c, 0x01, 0x0b, 0x01, 0x10, 0x00,
  0x3c, 0x01, 0x48, 0x00, 0x18, 0x00, 0x08, 0x00, 0x48, 0x00,
  0x20, 0x00, 0x08, 0x00, 0x10, 0x01, 0x28, 0x00, 0x62, 0x00,
  0x70, 0x00, 0x30, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00,
  0x00, 0x00, 0x0f, 0x00, 0x38, 0x00, 0x31, 0x08, 0x00, 0x00,
  0x01, 0x5c, 0x10, 0x00, 0x40, 0x00, 0x46, 0x07, 0x0a, 0x47,
  0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x00,
  0x00, 0x00, 0x52, 0x01, 0x0b, 0x01, 0x08, 0x00, 0x3c, 0x01,
  0x0b, 0x01, 0x10, 0x00, 0x3c, 0x01, 0x48, 0x00, 0x18, 0x00,
  0x08, 0x00, 0x48, 0x00, 0x20, 0x00, 0x08, 0x00, 0x10, 0x01,
  0x28, 0x00, 0x62, 0x00, 0x70, 0x00, 0x30, 0x00, 0x08, 0x00,
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x30, 0x00,
  0x31, 0x08, 0x00, 0x00, 0x01, 0x5c, 0x10, 0x00, 0x40, 0x00,
  0x46, 0x06, 0x0a, 0x47, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x52, 0x01, 0x0b, 0x01,
  0x08, 0x00, 0x3c, 0x01, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x48, 0x00, 0x18, 0x00, 0x08, 0x00, 0x10, 0x01, 0x20, 0x00,
  0x62, 0x00, 0x70, 0x00, 0x28, 0x00, 0x08, 0x00, 0x00, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x11, 0x00, 0x40, 0x00, 0x30, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x3c, 0x00, 0x40, 0x00, 0x45, 0x08,
  0x0a, 0x47, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x48, 0x00, 0x08, 0x00,
  0x08, 0x00, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00, 0x88, 0x00,
  0x18, 0x00, 0x56, 0x01, 0x13, 0x01, 0x20, 0x00, 0x74, 0x00,
  0x50, 0x21, 0x28, 0x00, 0x08, 0x00, 0x50, 0x21, 0x30, 0x00,
  0x08, 0x00, 0x70, 0x00, 0x38, 0x00, 0x08, 0x00, 0x00, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x12, 0x00, 0x78, 0x00, 0x30, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x8c, 0x00, 0x40, 0x00, 0x46, 0x0f,
  0x0a, 0x45, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x48, 0x00, 0x08, 0x00,
  0x08, 0x00, 0x48, 0x00, 0x10, 0x00, 0x06, 0x00, 0x48, 0x00,
  0x18, 0x00, 0x06, 0x00, 0x48, 0x00, 0x20, 0x00, 0x08, 0x00,
  0x88, 0x00, 0x28, 0x00, 0x60, 0x01, 0x88, 0x00, 0x30, 0x00,
  0x6a, 0x01, 0x0b, 0x01, 0x38, 0x00, 0x3c, 0x01, 0x0b, 0x00,
  0x40, 0x00, 0x9e, 0x00, 0x0b, 0x00, 0x48, 0x00, 0x74, 0x01,
  0x0b, 0x00, 0x50, 0x00, 0x04, 0x01, 0x48, 0x00, 0x58, 0x00,
  0x06, 0x00, 0x1a, 0x00, 0x60, 0x00, 0x1e, 0x01, 0x1a, 0x00,
  0x68, 0x00, 0x1e, 0x01, 0x70, 0x00, 0x70, 0x00, 0x08, 0x00,
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x13, 0x00, 0x20, 0x00,
  0x31, 0x08, 0x00, 0x00, 0x00, 0x5c, 0x00, 0x00, 0x24, 0x00,
  0x47, 0x04, 0x0a, 0x43, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x5a, 0x00, 0x12, 0x21,
  0x08, 0x00, 0xa6, 0x01, 0x13, 0x20, 0x10, 0x00, 0xb0, 0x01,
  0x70, 0x00, 0x18, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00,
  0x00, 0x00, 0x14, 0x00, 0x10, 0x00, 0x31, 0x08, 0x00, 0x00,
  0x00, 0x5c, 0x00, 0x00, 0x08, 0x00, 0x46, 0x02, 0x0a, 0x41,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x00,
  0x00, 0x00, 0x5a, 0x00, 0x70, 0x00, 0x08, 0x00, 0x08, 0x00,
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x15, 0x00, 0x20, 0x00,
  0x31, 0x08, 0x00, 0x00, 0x00, 0x5c, 0x08, 0x00, 0x08, 0x00,
  0x46, 0x04, 0x0a, 0x45, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x5a, 0x00, 0x88, 0x00,
  0x08, 0x00, 0xce, 0x01, 0x0b, 0x01, 0x10, 0x00, 0xdc, 0x01,
  0x70, 0x00, 0x18, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00,
  0x00, 0x00, 0x16, 0x00, 0x30, 0x00, 0x30, 0x48, 0x00, 0x00,
  0x00, 0x00, 0x34, 0x00, 0x24, 0x00, 0x45, 0x06, 0x0a, 0x47,
  0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x00, 0x00, 0x02, 0x00, 0x48, 0x00, 0x08, 0x00, 0x08, 0x00,
  0x13, 0x01, 0x10, 0x00, 0xf6, 0x01, 0x88, 0x00, 0x18, 0x00,
  0x0c, 0x02, 0x50, 0x21, 0x20, 0x00, 0x08, 0x00, 0x70, 0x00,
  0x28, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00,
  0x17, 0x00, 0x10, 0x00, 0x30, 0x48, 0x00, 0x00, 0x00, 0x00,
  0x24, 0x00, 0x08, 0x00, 0x44, 0x02, 0x0a, 0x45, 0x00, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00,
  0x02, 0x00, 0x70, 0x00, 0x08, 0x00, 0x08, 0x00, 0x00, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x18, 0x00, 0x80, 0x00, 0x30, 0x48,
  0x00, 0x00, 0x00, 0x00, 0x8c, 0x00, 0x40, 0x00, 0x46, 0x10,
  0x0a, 0x45, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x48, 0x00, 0x08, 0x00,
  0x08, 0x00, 0x48, 0x00, 0x10, 0x00, 0x06, 0x00, 0x48, 0x00,
  0x18, 0x00, 0x06, 0x00, 0x48, 0x00, 0x20, 0x00, 0x08, 0x00,
  0x0b, 0x01, 0x28, 0x00, 0x30, 0x00, 0x88, 0x00, 0x30, 0x00,
  0x16, 0x02, 0x88, 0x00, 0x38, 0x00, 0x20, 0x02, 0x0b, 0x01,
  0x40, 0x00, 0x30, 0x00, 0x0b, 0x00, 0x48, 0x00, 0x9e, 0x00,
  0x0b, 0x00, 0x50, 0x00, 0x2a, 0x02, 0x0b, 0x00, 0x58, 0x00,
  0x58, 0x02, 0x48, 0x00, 0x60, 0x00, 0x06, 0x00, 0x1a, 0x00,
  0x68, 0x00, 0x1e, 0x01, 0x1a, 0x00, 0x70, 0x00, 0x1e, 0x01,
  0x70, 0x00, 0x78, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00,
  0x00, 0x00, 0x19, 0x00, 0x70, 0x00, 0x30, 0x48, 0x00, 0x00,
  0x00, 0x00, 0x94, 0x00, 0x24, 0x00, 0x46, 0x0e, 0x0a, 0x45,
  0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x00, 0x00, 0x02, 0x00, 0x0a, 0x01, 0x08, 0x00, 0x52, 0x00,
  0x48, 0x00, 0x10, 0x00, 0x06, 0x00, 0x48, 0x00, 0x18, 0x00,
  0x06, 0x00, 0x48, 0x00, 0x20, 0x00, 0x08, 0x00, 0x88, 0x00,
  0x28, 0x00, 0x76, 0x02, 0x88, 0x00, 0x30, 0x00, 0x80, 0x02,
  0x0b, 0x01, 0x38, 0x00, 0x30, 0x00, 0x0b, 0x00, 0x40, 0x00,
  0x9e, 0x00, 0x0b, 0x00, 0x48, 0x00, 0x8a, 0x02, 0x0b, 0x00,
  0x50, 0x00, 0x04, 0x01, 0x48, 0x00, 0x58, 0x00, 0x06, 0x00,
  0x1a, 0x00, 0x60, 0x00, 0x1e, 0x01, 0x70, 0x00, 0x68, 0x00,
  0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x1a, 0x00,
  0x70, 0x00, 0x30, 0x48, 0x00, 0x00, 0x00, 0x00, 0x94, 0x00,
  0x24, 0x00, 0x46, 0x0e, 0x0a, 0x45, 0x00, 0x00, 0x01, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00,
  0x0a, 0x01, 0x08, 0x00, 0x52, 0x00, 0x48, 0x00, 0x10, 0x00,
  0x06, 0x00, 0x48, 0x00, 0x18, 0x00, 0x06, 0x00, 0x48, 0x00,
  0x20, 0x00, 0x08, 0x00, 0x88, 0x00, 0x28, 0x00, 0xb8, 0x02,
  0x88, 0x00, 0x30, 0x00, 0xc2, 0x02, 0x0b, 0x01, 0x38, 0x00,
  0x3c, 0x01, 0x0b, 0x00, 0x40, 0x00, 0x9e, 0x00, 0x0b, 0x00,
  0x48, 0x00, 0xcc, 0x02, 0x0b, 0x00, 0x50, 0x00, 0x04, 0x01,
  0x48, 0x00, 0x58, 0x00, 0x06, 0x00, 0x1a, 0x00, 0x60, 0x00,
  0x1e, 0x01, 0x70, 0x00, 0x68, 0x00, 0x08, 0x00, 0x00, 0x00,
};

static const unsigned short g_even_fmt_offsets[27] = {
  0x0000, 0x0032, 0x0064, 0x0090, 0x00bc, 0x00ee, 0x0120, 0x0158,
  0x01a2, 0x01ec, 0x0230, 0x0280, 0x02fa, 0x032c, 0x035e, 0x03a8,
  0x03f2, 0x0436, 0x0486, 0x0500, 0x0538, 0x0564, 0x059c, 0x05e0,
  0x060c, 0x068c, 0x0700,
};

static const SERVER_ROUTINE g_even_routines[27] = {
  (SERVER_ROUTINE)(void *)even_clear_w,
  (SERVER_ROUTINE)(void *)even_backup_w,
  (SERVER_ROUTINE)(void *)even_close,
  (SERVER_ROUTINE)(void *)even_deregister,
  (SERVER_ROUTINE)(void *)even_num_records,
  (SERVER_ROUTINE)(void *)even_oldest_record,
  (SERVER_ROUTINE)(void *)even_change_notify,
  (SERVER_ROUTINE)(void *)even_open_w,
  (SERVER_ROUTINE)(void *)even_register_w,
  (SERVER_ROUTINE)(void *)even_open_backup_w,
  (SERVER_ROUTINE)(void *)even_read_w,
  (SERVER_ROUTINE)(void *)even_report_w,
  (SERVER_ROUTINE)(void *)even_clear_a,
  (SERVER_ROUTINE)(void *)even_backup_a,
  (SERVER_ROUTINE)(void *)even_open_a,
  (SERVER_ROUTINE)(void *)even_register_a,
  (SERVER_ROUTINE)(void *)even_open_backup_a,
  (SERVER_ROUTINE)(void *)even_read_a,
  (SERVER_ROUTINE)(void *)even_report_a,
  (SERVER_ROUTINE)(void *)even_cluster_reg,
  (SERVER_ROUTINE)(void *)even_cluster_dereg,
  (SERVER_ROUTINE)(void *)even_cluster_write,
  (SERVER_ROUTINE)(void *)even_get_log_info,
  (SERVER_ROUTINE)(void *)even_flush,
  (SERVER_ROUTINE)(void *)even_report_source_w,
  (SERVER_ROUTINE)(void *)even_report_ex_w,
  (SERVER_ROUTINE)(void *)even_report_ex_a,
};

static RPC_DISPATCH_FUNCTION g_even_dispatch_fns[27] = {
  wevt_dispatch_sync, wevt_dispatch_sync, wevt_dispatch_sync,
  wevt_dispatch_sync, wevt_dispatch_sync, wevt_dispatch_sync,
  wevt_dispatch_sync, wevt_dispatch_sync, wevt_dispatch_sync,
  wevt_dispatch_sync, wevt_dispatch_sync, wevt_dispatch_sync,
  wevt_dispatch_sync, wevt_dispatch_sync, wevt_dispatch_sync,
  wevt_dispatch_sync, wevt_dispatch_sync, wevt_dispatch_sync,
  wevt_dispatch_sync, wevt_dispatch_sync, wevt_dispatch_sync,
  wevt_dispatch_sync, wevt_dispatch_sync, wevt_dispatch_sync,
  wevt_dispatch_sync, wevt_dispatch_sync, wevt_dispatch_sync,
};

static RPC_DISPATCH_TABLE g_even_dispatch = {
  27, g_even_dispatch_fns, 0,
};

static RPC_SERVER_INTERFACE g_even_ifspec;

static MIDL_STUB_DESC g_even_stub_desc = {
  .RpcInterfaceInformation = &g_even_ifspec,
  .pfnAllocate = MIDL_user_allocate,
  .pfnFree = MIDL_user_free,
  .apfnNdrRundownRoutines = g_even_rundown,
  .pFormatTypes = g_even_type_format,
  .fCheckBounds = 1,
  .Version = 0xa000c,
  .MIDLVersion = 0x8010274,
  .mFlags = 0x2000001,
};

static MIDL_SERVER_INFO g_even_server_info = {
  .pStubDesc = &g_even_stub_desc,
  .DispatchTable = g_even_routines,
  .ProcString = g_even_proc_format,
  .FmtStringOffset = g_even_fmt_offsets,
};

static RPC_SERVER_INTERFACE g_even_ifspec = {
  sizeof(RPC_SERVER_INTERFACE),
  {
    { 0x82273fdc, 0xe32a, 0x18c3, { 0x3f, 0x78, 0x82, 0x79, 0x29, 0xdc, 0x23, 0xea } },
    { 0, 0 },
  },
  {
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 } },
    { 2, 0 },
  },
  &g_even_dispatch,
  0,
  0,
  0,
  &g_even_server_info,
  0,
};

void WevtSvcStart(void)
{
  InitializeCriticalSection(&g_wevt_lock);
  InitializeConditionVariable(&g_wevt_cv);
  RPC_STATUS status = RpcServerUseProtseqEpW(
    (RPC_WSTR)L"ncalrpc",
    RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
    (RPC_WSTR)L"eventlog",
    (void *)g_wevt_sd
  );
  if (status == RPC_S_DUPLICATE_ENDPOINT) {
    status = RPC_S_OK;
  }
  PSECURITY_DESCRIPTOR np_sd = nullptr;
  ConvertStringSecurityDescriptorToSecurityDescriptorW(
    L"O:NSG:NSD:(A;;0x12019F;;;AN)(A;;0x12019F;;;WD)"
    L"(A;;0x1F01FF;;;SY)(A;;0x1F01FF;;;NS)S:(ML;;NW;;;LW)",
    SDDL_REVISION_1,
    &np_sd,
    nullptr
  );
  RPC_STATUS np_st = RpcServerUseProtseqEpW(
    (RPC_WSTR)L"ncacn_np",
    10,
    (RPC_WSTR)L"\\pipe\\eventlog",
    np_sd
  );
  if (np_sd) {
    LocalFree(np_sd);
  }
  if (np_st && np_st != RPC_S_DUPLICATE_ENDPOINT) {
    SvcLog("wevtsvc: ncacn_np eventlog endpoint failed: %u", np_st);
  }
  if (!status) {
    status = RpcServerRegisterIf3(
      (RPC_IF_HANDLE)&g_wevt_ifspec,
      nullptr,
      nullptr,
      RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY |
        RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,
      RPC_C_LISTEN_MAX_CALLS_DEFAULT,
      (unsigned int)-1,
      wevt_allow_local,
      (void *)g_wevt_sd
    );
  }
  if (!status) {
    RPC_STATUS even_st = RpcServerRegisterIf3(
      (RPC_IF_HANDLE)&g_even_ifspec,
      nullptr,
      nullptr,
      RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY |
        RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,
      RPC_C_LISTEN_MAX_CALLS_DEFAULT,
      (unsigned int)-1,
      wevt_allow_local,
      (void *)g_wevt_sd
    );
    if (even_st) {
      SvcLog("wevtsvc: ms-even rpc did not register: %u", even_st);
    }
  }
  RPC_WSTR principal = nullptr;
  if (!status && !RpcServerInqDefaultPrincNameW(RPC_C_AUTHN_WINNT_, &principal)) {
    RpcServerRegisterAuthInfoW(principal, RPC_C_AUTHN_WINNT_, nullptr, nullptr);
    RpcServerRegisterAuthInfoW(
      principal, RPC_C_AUTHN_DEFAULT_LOCAL_, nullptr, nullptr
    );
    RpcStringFreeW(&principal);
  }
  if (status) {
    SvcLog("wevtsvc: rpc server did not start: %u", status);
  }
}
