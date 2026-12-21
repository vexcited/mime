#include "wevtapi_private.h"
#undef RPC_S_SERVER_UNAVAILABLE
#include <mime/win32/rpc.h>
#include <mime/win32/rpcndr.h>

#define OBJ_EVENT ((KIND)100)

typedef struct WEVT_EVENT_REC {
  ULONGLONG record_id;
  ULONGLONG time_ft;
  ULONGLONG keywords;
  DWORD event_id;
  DWORD pid;
  DWORD tid;
  WORD task;
  BYTE level;
  BYTE opcode;
  BYTE version;
  BYTE pad[3];
  WCHAR channel[96];
  WCHAR provider[96];
  WCHAR provider_guid[48];
  WCHAR computer[64];
  WCHAR event_data[512];
} WEVT_EVENT_REC;

typedef enum {
  EV_DATA_STATIC = 0,
  EV_DATA_KERNEL_START,
  EV_DATA_EVENTLOG_VER,
  EV_DATA_VSM_POLICY,
} EV_DATA_KIND;

typedef enum {
  EV_PID_SYSTEM = 0,
  EV_PID_SCM,
  EV_PID_LSASS,
  EV_PID_SVCHOST,
} EV_PID_KIND;

typedef struct {
  LPCWSTR channel;
  LPCWSTR provider;
  LPCWSTR provider_guid;
  DWORD event_id;
  BYTE level;
  WORD task;
  DWORD offset_ms;
  EV_PID_KIND pid_kind;
  EV_DATA_KIND data_kind;
  LPCWSTR event_data;
} BOOT_EVENT;

static const BOOT_EVENT g_boot_events[] = {
  {
    L"System",
    L"Microsoft-Windows-Kernel-General",
    L"{a68ca8b7-004f-d7b6-a698-07e2de0f1f5d}",
    12, 4, 1, 0, EV_PID_SYSTEM, EV_DATA_KERNEL_START, L"",
  },
  {
    L"System",
    L"EventLog",
    L"{fc65ddd8-d6ef-4962-83d5-6e5cfe9ce148}",
    6009, 4, 0, 450, EV_PID_SCM, EV_DATA_EVENTLOG_VER, L"",
  },
  {
    L"System",
    L"EventLog",
    L"{fc65ddd8-d6ef-4962-83d5-6e5cfe9ce148}",
    6005, 4, 0, 460, EV_PID_SCM, EV_DATA_STATIC, L"",
  },
  {
    L"System",
    L"Service Control Manager",
    L"{555908d1-a6d7-4695-8e1e-26931d2012f4}",
    7036, 4, 0, 920, EV_PID_SCM, EV_DATA_STATIC,
    L"<Data Name='param1'>Windows Event Log</Data>"
    L"<Data Name='param2'>running</Data>",
  },
  {
    L"System",
    L"Service Control Manager",
    L"{555908d1-a6d7-4695-8e1e-26931d2012f4}",
    7036, 4, 0, 1180, EV_PID_SCM, EV_DATA_STATIC,
    L"<Data Name='param1'>Security Center</Data>"
    L"<Data Name='param2'>running</Data>",
  },
  {
    L"Security",
    L"Microsoft-Windows-Security-Auditing",
    L"{54849625-5478-4994-a5ba-3e3b0328c30d}",
    4608, 0, 12288, 350, EV_PID_LSASS, EV_DATA_STATIC, L"",
  },
  {
    L"Security",
    L"Microsoft-Windows-Security-Auditing",
    L"{54849625-5478-4994-a5ba-3e3b0328c30d}",
    4624, 0, 12544, 850, EV_PID_LSASS, EV_DATA_STATIC,
    L"<Data Name='SubjectUserSid'>S-1-5-18</Data>"
    L"<Data Name='SubjectUserName'>SYSTEM</Data>"
    L"<Data Name='SubjectDomainName'>NT AUTHORITY</Data>"
    L"<Data Name='LogonType'>5</Data>",
  },
  {
    L"Application",
    L"Microsoft-Windows-User Profiles Service",
    L"{89b1e9f0-5aff-44a6-9b44-0a07a7ce5845}",
    1531, 4, 0, 1250, EV_PID_SVCHOST, EV_DATA_STATIC, L"",
  },
  {
    L"Application",
    L"Microsoft-Windows-Security-SPP",
    L"{e23b33b0-c8c9-472c-a5f9-f2bdfea0f156}",
    900, 4, 0, 1340, EV_PID_SVCHOST, EV_DATA_STATIC,
    L"<Data>10.0.26300</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    18, 4, 18, 40, EV_PID_SYSTEM, EV_DATA_STATIC,
    L"<Data Name='BootMenuPolicy'>1</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    20, 4, 20, 80, EV_PID_SYSTEM, EV_DATA_STATIC,
    L"<Data Name='LastBootGood'>true</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    27, 4, 27, 110, EV_PID_SYSTEM, EV_DATA_STATIC,
    L"<Data Name='BootType'>0</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    32, 4, 32, 140, EV_PID_SYSTEM, EV_DATA_STATIC,
    L"<Data Name='BootMenuTime'>0</Data>",
  },
  {
    L"Microsoft-Windows-Kernel-Boot/Operational",
    L"Microsoft-Windows-Kernel-Boot",
    L"{15ca44ff-4d7a-4baa-bba5-0998955e531e}",
    153, 4, 153, 180, EV_PID_SYSTEM, EV_DATA_VSM_POLICY, L"",
  },
  {
    L"Microsoft-Windows-CodeIntegrity/Operational",
    L"Microsoft-Windows-CodeIntegrity",
    L"{4ee76bd8-3cf4-44a0-a0ac-3937643e37a3}",
    3099, 4, 1, 220, EV_PID_SYSTEM, EV_DATA_STATIC,
    L"<Data Name='PolicyNameLength'>7</Data>"
    L"<Data Name='PolicyNameBuffer'>Default</Data>",
  },
  {
    L"Microsoft-Windows-CodeIntegrity/Operational",
    L"Microsoft-Windows-CodeIntegrity",
    L"{4ee76bd8-3cf4-44a0-a0ac-3937643e37a3}",
    3101, 4, 1, 260, EV_PID_SYSTEM, EV_DATA_STATIC,
    L"<Data Name='Status'>0</Data>",
  },
  {
    L"Microsoft-Windows-TPM-WMI/Operational",
    L"Microsoft-Windows-TPM-WMI",
    L"{7d5387b0-cbe0-11da-a94d-0800200c9a66}",
    1796, 4, 0, 610, EV_PID_SYSTEM, EV_DATA_STATIC,
    L"<Data Name='ErrorCode'>0</Data>",
  },
  {
    L"Microsoft-Windows-TPM-WMI/Operational",
    L"Microsoft-Windows-TPM-WMI",
    L"{7d5387b0-cbe0-11da-a94d-0800200c9a66}",
    1801, 4, 0, 640, EV_PID_SYSTEM, EV_DATA_STATIC,
    L"<Data Name='Status'>0</Data>",
  },
  {
    L"Microsoft-Windows-DeviceGuard/Operational",
    L"Microsoft-Windows-DeviceGuard",
    L"{f71e6700-1e4b-4b64-9a4e-64c265378033}",
    7000, 4, 0, 700, EV_PID_SYSTEM, EV_DATA_STATIC,
    L"<Data Name='Status'>0</Data>",
  },
};

typedef struct {
  int channel;
  BOOL reverse;
  DWORD count;
  DWORD cap;
  DWORD pos;
  WEVT_EVENT_REC *items;
} QUERY_STATE;

typedef struct {
  DWORD flags;
  DWORD path_count;
  DWORD path_offsets[1];
} CONTEXT_STATE;

typedef struct {
  WEVT_EVENT_REC rec;
} EVENT_STATE;

typedef struct {
  BOOL has_entry;
  ULONGLONG record_id;
  WCHAR channel[128];
} BOOKMARK_STATE;

typedef struct {
  SRWLOCK lock;
  HANDLE signal;
  HANDLE item_event;
  EVT_SUBSCRIBE_CALLBACK callback;
  PVOID context;
  WCHAR channel[128];
  WCHAR xpath[512];
  WCHAR bookmark_xml[256];
  ULONGLONG last_record_id;
  DWORD origin;
  volatile LONG cancelled;
  HANDLE thread;
  BOOL rpc_ready;
  RPC_BINDING_HANDLE rpc_bind;
  BYTE rpc_sub[20];
  BYTE rpc_ctrl[20];
  WEVT_EVENT_REC *queue;
  DWORD q_head;
  DWORD q_count;
  DWORD q_cap;
} SUB_STATE;

typedef struct {
  WCHAR build_ver[16];
  DWORD qfe_ver;
  DWORD vsm_policy;
  DWORD scm_pid;
  DWORD lsass_pid;
  DWORD svchost_pid;
} BOOT_META;

static BOOT_META g_boot_meta;
static INIT_ONCE g_boot_meta_once = INIT_ONCE_STATIC_INIT;

static DWORD find_process_pid(LPCWSTR image_name)
{
  ULONG sz = 65536;
  BYTE *buf = nullptr;
  for (int tries = 0; tries < 4; tries++) {
    buf = HeapAlloc(GetProcessHeap(), 0, sz);
    if (!buf) {
      return 0;
    }
    ULONG got = 0;
    NTSTATUS st = NtQuerySystemInformation(
      SystemProcessInformation, buf, sz, &got
    );
    if (NT_SUCCESS(st)) {
      break;
    }
    HeapFree(GetProcessHeap(), 0, buf);
    buf = nullptr;
    if ((ULONG)st != 0xC0000004u) {
      return 0;
    }
    sz = got > sz ? got + 8192 : sz * 2;
  }
  if (!buf) {
    return 0;
  }

  DWORD pid = 0;
  ULONG off = 0;
  for (;;) {
    const SYSTEM_PROCESS_INFORMATION *p =
      (const SYSTEM_PROCESS_INFORMATION *)(buf + off);
    if (p->ImageName.Buffer && p->ImageName.Length) {
      SIZE_T n = p->ImageName.Length / sizeof(WCHAR);
      SIZE_T want = wcslen(image_name);
      if (n == want && !_wcsnicmp(p->ImageName.Buffer, image_name, n)) {
        pid = (DWORD)(ULONG_PTR)p->UniqueProcessId;
        break;
      }
    }
    if (!p->NextEntryOffset) {
      break;
    }
    off += p->NextEntryOffset;
  }
  HeapFree(GetProcessHeap(), 0, buf);
  return pid;
}

static BOOL read_reg_dword(LPCWSTR path, LPCWSTR name, DWORD *out)
{
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &key) !=
      ERROR_SUCCESS) {
    return FALSE;
  }
  DWORD type = 0, val = 0, sz = sizeof(val);
  LONG err = RegQueryValueExW(key, name, nullptr, &type, (LPBYTE)&val, &sz);
  RegCloseKey(key);
  if (err == ERROR_SUCCESS && type == REG_DWORD) {
    *out = val;
    return TRUE;
  }
  return FALSE;
}

static void copy_wstr(WCHAR *dst, DWORD cap, LPCWSTR src)
{
  if (!dst || !cap) {
    return;
  }
  if (!src) {
    dst[0] = 0;
    return;
  }
  SIZE_T len = wcslen(src);
  if (len >= cap) {
    len = cap - 1;
  }
  memcpy(dst, src, len * sizeof(WCHAR));
  dst[len] = 0;
}

static BOOL WINAPI init_boot_meta_cb(INIT_ONCE *once, void *param,
                                     void **context)
{
  (void)once;
  (void)param;
  (void)context;

  wcscpy(g_boot_meta.build_ver, L"26300");
  g_boot_meta.qfe_ver = 0;
  g_boot_meta.vsm_policy = 0;

  HKEY key = nullptr;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_QUERY_VALUE,
        &key
      ) == ERROR_SUCCESS) {
    WCHAR tmp[32] = {};
    DWORD type = 0, sz = sizeof(tmp) - sizeof(WCHAR);
    if (RegQueryValueExW(
          key, L"CurrentBuild", nullptr, &type, (LPBYTE)tmp, &sz
        ) == ERROR_SUCCESS &&
        type == REG_SZ && tmp[0]) {
      copy_wstr(g_boot_meta.build_ver, RTL_NUMBER_OF(g_boot_meta.build_ver),
                tmp);
    }
    DWORD ubr = 0;
    sz = sizeof(ubr);
    if (RegQueryValueExW(key, L"UBR", nullptr, &type, (LPBYTE)&ubr, &sz) ==
        ERROR_SUCCESS && type == REG_DWORD) {
      g_boot_meta.qfe_ver = ubr;
    }
    RegCloseKey(key);
  }

  DWORD vbs = 0, hvci = 0, ci_hvci = 0;
  read_reg_dword(
    L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard",
    L"EnableVirtualizationBasedSecurity", &vbs
  );
  read_reg_dword(
    L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\"
    L"HypervisorEnforcedCodeIntegrity",
    L"Enabled", &hvci
  );
  read_reg_dword(
    L"SYSTEM\\CurrentControlSet\\Control\\CI\\State", L"HVCIEnabled", &ci_hvci
  );
  if (vbs) {
    g_boot_meta.vsm_policy = (hvci || ci_hvci) ? 3u : 1u;
  }

  DWORD scm = find_process_pid(L"services.exe");
  DWORD lsass = find_process_pid(L"lsass.exe");
  DWORD svchost = find_process_pid(L"svchost.exe");
  g_boot_meta.scm_pid = scm ? scm : 620u;
  g_boot_meta.lsass_pid = lsass ? lsass : (scm ? scm : 636u);
  g_boot_meta.svchost_pid = svchost ? svchost : g_boot_meta.scm_pid;
  return TRUE;
}

static const BOOT_META *get_boot_meta(void)
{
  InitOnceExecuteOnce(&g_boot_meta_once, init_boot_meta_cb, nullptr, nullptr);
  return &g_boot_meta;
}

static void event_pid_tid(const BOOT_EVENT *e, DWORD *pid, DWORD *tid)
{
  const BOOT_META *m = get_boot_meta();
  switch (e->pid_kind) {
    case EV_PID_SCM:
      *pid = m->scm_pid;
      *tid = m->scm_pid + 4u;
      break;
    case EV_PID_LSASS:
      *pid = m->lsass_pid;
      *tid = m->lsass_pid + 4u;
      break;
    case EV_PID_SVCHOST:
      *pid = m->svchost_pid;
      *tid = m->svchost_pid + 4u;
      break;
    default:
      *pid = 4u;
      *tid = 8u;
      break;
  }
}

static void format_event_data(const BOOT_EVENT *e, WCHAR *out, DWORD cap)
{
  const BOOT_META *m = get_boot_meta();
  if (!cap) {
    return;
  }
  out[0] = 0;
  switch (e->data_kind) {
    case EV_DATA_KERNEL_START:
      _snwprintf(
        out, cap - 1,
        L"<Data Name='MajorVersion'>10</Data>"
        L"<Data Name='MinorVersion'>0</Data>"
        L"<Data Name='BuildVersion'>%ls</Data>"
        L"<Data Name='QfeVersion'>%lu</Data>"
        L"<Data Name='BootMode'>0</Data>",
        m->build_ver, (unsigned long)m->qfe_ver
      );
      break;
    case EV_DATA_EVENTLOG_VER:
      _snwprintf(
        out, cap - 1,
        L"<Data>10.00.</Data><Data>%ls</Data>"
        L"<Data>Multiprocessor Free</Data>",
        m->build_ver
      );
      break;
    case EV_DATA_VSM_POLICY:
      _snwprintf(
        out, cap - 1, L"<Data Name='VsmPolicy'>%lu</Data>",
        (unsigned long)m->vsm_policy
      );
      break;
    default:
      copy_wstr(out, cap, e->event_data);
      break;
  }
  out[cap - 1] = 0;
}

static int hex_nibble(WCHAR c)
{
  if (c >= L'0' && c <= L'9') {
    return c - L'0';
  }
  if (c >= L'a' && c <= L'f') {
    return c - L'a' + 10;
  }
  if (c >= L'A' && c <= L'F') {
    return c - L'A' + 10;
  }
  return -1;
}

static BOOL parse_hex_u32(LPCWSTR p, int digits, ULONG *out)
{
  ULONG v = 0;
  for (int i = 0; i < digits; i++) {
    int d = hex_nibble(p[i]);
    if (d < 0) {
      return FALSE;
    }
    v = (v << 4) | (ULONG)d;
  }
  *out = v;
  return TRUE;
}

BOOL EvtParseGuid(LPCWSTR text, GUID *out)
{
  if (!text || !out) {
    return FALSE;
  }
  LPCWSTR p = text;
  if (*p == L'{') {
    p++;
  }
  if (wcslen(p) < 36 || p[8] != L'-' || p[13] != L'-' ||
      p[18] != L'-' || p[23] != L'-') {
    return FALSE;
  }

  ULONG d1 = 0, d2 = 0, d3 = 0, b = 0;
  if (!parse_hex_u32(p, 8, &d1) || !parse_hex_u32(p + 9, 4, &d2) ||
      !parse_hex_u32(p + 14, 4, &d3)) {
    return FALSE;
  }
  out->Data1 = d1;
  out->Data2 = (USHORT)d2;
  out->Data3 = (USHORT)d3;

  static const int offs[8] = {19, 21, 24, 26, 28, 30, 32, 34};
  for (int i = 0; i < 8; i++) {
    if (!parse_hex_u32(p + offs[i], 2, &b)) {
      return FALSE;
    }
    out->Data4[i] = (BYTE)b;
  }
  return TRUE;
}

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

static ULONGLONG record_id_for_boot(UINT idx)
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

static void boot_event_to_rec(UINT idx, WEVT_EVENT_REC *out)
{
  const BOOT_EVENT *e = &g_boot_events[idx];
  memset(out, 0, sizeof(*out));
  out->record_id = record_id_for_boot(idx);
  out->time_ft = boot_filetime() + (ULONGLONG)e->offset_ms * 10000ull;
  out->keywords = _wcsicmp(e->channel, L"Security") == 0
                    ? 0x8020000000000000ull
                    : 0x8000000000000000ull;
  out->event_id = e->event_id;
  event_pid_tid(e, &out->pid, &out->tid);
  out->task = e->task;
  out->level = e->level;
  out->opcode = 0;
  out->version = 0;
  copy_wstr(out->channel, RTL_NUMBER_OF(out->channel), e->channel);
  copy_wstr(out->provider, RTL_NUMBER_OF(out->provider), e->provider);
  copy_wstr(
    out->provider_guid, RTL_NUMBER_OF(out->provider_guid), e->provider_guid
  );
  computer_name(out->computer);
  format_event_data(e, out->event_data, RTL_NUMBER_OF(out->event_data));
}

static DWORD channel_event_count_fallback(LPCWSTR channel)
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

typedef RPC_STATUS(RPC_ENTRY *WEVT_COMPOSE_W)(
  RPC_WSTR obj,
  RPC_WSTR protseq,
  RPC_WSTR addr,
  RPC_WSTR ep,
  RPC_WSTR opts,
  RPC_WSTR *out
);
typedef RPC_STATUS(RPC_ENTRY *WEVT_FROM_STR_W)(
  RPC_WSTR str,
  RPC_BINDING_HANDLE *binding
);
typedef RPC_STATUS(RPC_ENTRY *WEVT_STR_FREE_W)(RPC_WSTR *str);
typedef RPC_STATUS(RPC_ENTRY *WEVT_BIND_FREE)(RPC_BINDING_HANDLE *binding);
typedef RPC_STATUS(RPC_ENTRY *WEVT_GET_BUF)(RPC_MESSAGE *msg);
typedef RPC_STATUS(RPC_ENTRY *WEVT_SEND_RECV)(RPC_MESSAGE *msg);
typedef RPC_STATUS(RPC_ENTRY *WEVT_FREE_BUF)(RPC_MESSAGE *msg);

typedef struct WEVT_RPC_FUNCS {
  WEVT_COMPOSE_W Compose;
  WEVT_FROM_STR_W FromStr;
  WEVT_STR_FREE_W StrFree;
  WEVT_BIND_FREE BindFree;
  WEVT_GET_BUF GetBuf;
  WEVT_SEND_RECV SendRecv;
  WEVT_FREE_BUF FreeBuf;
} WEVT_RPC_FUNCS;

static const RPC_CLIENT_INTERFACE g_wevt_client_if = {
  sizeof(RPC_CLIENT_INTERFACE),
  {
    {
      0xf6beaff7, 0x1e19, 0x4fbb,
      {0x9f, 0x8f, 0xb8, 0x9e, 0x20, 0x18, 0x33, 0x7c}
    },
    {1, 0},
  },
  {
    {
      0x8A885D04, 0x1CEB, 0x11C9,
      {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}
    },
    {2, 0},
  },
  nullptr,
  0,
  0,
  0,
  nullptr,
  0,
};

enum {
  WEVT_OP_REG_SUB = 0,
  WEVT_OP_SUB_NEXT = 2,
  WEVT_OP_REG_QUERY = 5,
  WEVT_OP_QUERY_NEXT = 11,
  WEVT_OP_CLOSE = 13,
  WEVT_OP_OPEN_LOG = 17,
  WEVT_OP_GET_LOG_INFO = 18,
};

static BOOL wevt_load_rpc(WEVT_RPC_FUNCS *fn)
{
  static WEVT_RPC_FUNCS cached;
  static LONG state;
  if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != 2) {
    HMODULE mod = LoadLibraryW(L"rpcrt4.dll");
    if (!mod) {
      return FALSE;
    }
    WEVT_RPC_FUNCS tmp = {
      (WEVT_COMPOSE_W)(void *)GetProcAddress(mod, "RpcStringBindingComposeW"),
      (WEVT_FROM_STR_W)(void *)GetProcAddress(
        mod, "RpcBindingFromStringBindingW"
      ),
      (WEVT_STR_FREE_W)(void *)GetProcAddress(mod, "RpcStringFreeW"),
      (WEVT_BIND_FREE)(void *)GetProcAddress(mod, "RpcBindingFree"),
      (WEVT_GET_BUF)(void *)GetProcAddress(mod, "I_RpcGetBuffer"),
      (WEVT_SEND_RECV)(void *)GetProcAddress(mod, "I_RpcSendReceive"),
      (WEVT_FREE_BUF)(void *)GetProcAddress(mod, "I_RpcFreeBuffer"),
    };
    if (!tmp.Compose || !tmp.FromStr || !tmp.StrFree || !tmp.BindFree ||
        !tmp.GetBuf || !tmp.SendRecv || !tmp.FreeBuf) {
      return FALSE;
    }
    cached = tmp;
    __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
  }
  *fn = cached;
  return TRUE;
}

typedef struct WEVT_NDR_BUF {
  BYTE *data;
  DWORD len;
  DWORD cap;
  BOOL failed;
} WEVT_NDR_BUF;

static void ndr_reserve(WEVT_NDR_BUF *b, DWORD extra)
{
  if (b->failed) {
    return;
  }
  if (extra > 0x1000000u || b->len > 0x1000000u - extra) {
    b->failed = TRUE;
    return;
  }
  DWORD need = b->len + extra;
  if (need <= b->cap) {
    return;
  }
  DWORD cap = b->cap ? b->cap * 2u : 256u;
  while (cap < need) {
    cap *= 2u;
  }
  BYTE *grown = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cap);
  if (!grown) {
    b->failed = TRUE;
    return;
  }
  if (b->data && b->len) {
    memcpy(grown, b->data, b->len);
  }
  HeapFree(GetProcessHeap(), 0, b->data);
  b->data = grown;
  b->cap = cap;
}

static void ndr_align(WEVT_NDR_BUF *b, DWORD align)
{
  DWORD rem = b->len & (align - 1u);
  if (rem) {
    DWORD pad = align - rem;
    ndr_reserve(b, pad);
    if (!b->failed) {
      memset(b->data + b->len, 0, pad);
      b->len += pad;
    }
  }
}

static void ndr_bytes(WEVT_NDR_BUF *b, const void *src, DWORD len)
{
  if (!len) {
    return;
  }
  ndr_reserve(b, len);
  if (!b->failed) {
    memcpy(b->data + b->len, src, len);
    b->len += len;
  }
}

static void ndr_u32(WEVT_NDR_BUF *b, DWORD v)
{
  ndr_align(b, 4u);
  ndr_bytes(b, &v, sizeof(v));
}

static void ndr_wstr_body(WEVT_NDR_BUF *b, LPCWSTR s)
{
  SIZE_T chars = wcslen(s);
  if (chars > 32766u) {
    chars = 32766u;
  }
  DWORD cnt = (DWORD)(chars + 1u);
  ndr_u32(b, cnt);
  ndr_u32(b, 0u);
  ndr_u32(b, cnt);
  if (chars) {
    ndr_bytes(b, s, (DWORD)(chars * sizeof(WCHAR)));
  }
  WCHAR nul = 0;
  ndr_bytes(b, &nul, sizeof(nul));
  ndr_align(b, 4u);
}

static void ndr_wstr_ref(WEVT_NDR_BUF *b, LPCWSTR s)
{
  ndr_wstr_body(b, s ? s : L"");
}

static void ndr_wstr_unique(WEVT_NDR_BUF *b, LPCWSTR s)
{
  if (!s) {
    ndr_u32(b, 0u);
    return;
  }
  ndr_u32(b, 0x00020000u);
  ndr_wstr_body(b, s);
}

static BOOL wevt_rpc_bind(RPC_BINDING_HANDLE *out_bind)
{
  *out_bind = nullptr;
  WEVT_RPC_FUNCS fn = {};
  if (!wevt_load_rpc(&fn)) {
    return FALSE;
  }
  RPC_WSTR str = nullptr;
  if (fn.Compose(
        nullptr, (RPC_WSTR)L"ncalrpc", nullptr, (RPC_WSTR)L"eventlog", nullptr,
        &str
      ) != RPC_S_OK) {
    return FALSE;
  }
  RPC_BINDING_HANDLE binding = nullptr;
  RPC_STATUS st = fn.FromStr(str, &binding);
  fn.StrFree(&str);
  if (st != RPC_S_OK || !binding) {
    return FALSE;
  }
  *out_bind = binding;
  return TRUE;
}

static void wevt_rpc_unbind(RPC_BINDING_HANDLE *binding)
{
  if (!binding || !*binding) {
    return;
  }
  WEVT_RPC_FUNCS fn = {};
  if (wevt_load_rpc(&fn)) {
    fn.BindFree(binding);
  }
  *binding = nullptr;
}

static BOOL wevt_rpc_call(
  RPC_BINDING_HANDLE binding,
  unsigned int opnum,
  const WEVT_NDR_BUF *req,
  BYTE **reply_out,
  DWORD *reply_len_out
)
{
  *reply_out = nullptr;
  *reply_len_out = 0;
  WEVT_RPC_FUNCS fn = {};
  if (!binding || req->failed || !wevt_load_rpc(&fn)) {
    return FALSE;
  }
  RPC_MESSAGE msg = {};
  msg.Handle = binding;
  msg.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
  msg.ProcNum = opnum;
  msg.RpcInterfaceInformation = (void *)&g_wevt_client_if;
  msg.BufferLength = req->len;
  if (fn.GetBuf(&msg) != RPC_S_OK) {
    return FALSE;
  }
  if (req->len && msg.Buffer) {
    memcpy(msg.Buffer, req->data, req->len);
  }
  RPC_STATUS st = fn.SendRecv(&msg);
  if (st != RPC_S_OK) {
    fn.FreeBuf(&msg);
    return FALSE;
  }
  BYTE *copy = nullptr;
  if (msg.BufferLength && msg.Buffer) {
    copy = HeapAlloc(GetProcessHeap(), 0, msg.BufferLength);
    if (!copy) {
      fn.FreeBuf(&msg);
      return FALSE;
    }
    memcpy(copy, msg.Buffer, msg.BufferLength);
  }
  *reply_out = copy;
  *reply_len_out = msg.BufferLength;
  fn.FreeBuf(&msg);
  return TRUE;
}

static void wevt_rpc_close_ctx(RPC_BINDING_HANDLE binding, BYTE ctx[20])
{
  if (!binding) {
    memset(ctx, 0, 20);
    return;
  }
  BOOL non_zero = FALSE;
  for (int i = 0; i < 20; i++) {
    if (ctx[i]) {
      non_zero = TRUE;
      break;
    }
  }
  if (!non_zero) {
    return;
  }
  WEVT_NDR_BUF req = {};
  ndr_bytes(&req, ctx, 20u);
  BYTE *rep = nullptr;
  DWORD rep_len = 0;
  wevt_rpc_call(binding, WEVT_OP_CLOSE, &req, &rep, &rep_len);
  HeapFree(GetProcessHeap(), 0, req.data);
  HeapFree(GetProcessHeap(), 0, rep);
  memset(ctx, 0, 20);
}

static BOOL wevt_rpc_get_log_info(
  LPCWSTR channel,
  int property,
  EVT_VARIANT *out
);
static BOOL wevt_rpc_query(
  LPCWSTR channel,
  WEVT_EVENT_REC **out_items,
  DWORD *out_count
);
static BOOL wevt_rpc_register_sub(
  LPCWSTR channel,
  LPCWSTR bookmark_xml,
  DWORD origin,
  RPC_BINDING_HANDLE *out_bind,
  BYTE out_sub[20],
  BYTE out_ctrl[20]
);
static BOOL wevt_rpc_sub_next(
  RPC_BINDING_HANDLE binding,
  const BYTE sub_ctx[20],
  DWORD timeout_ms,
  WEVT_EVENT_REC **out_items,
  DWORD *out_count,
  DWORD *out_status
);

/* ------------------------------------------------------------------ evtx */

typedef struct EVTX_SUB_VAL {
  const BYTE *ptr;
  WORD len;
  BYTE type;
} EVTX_SUB_VAL;

typedef struct EVTX_BIN_CTX {
  const BYTE *chunk;
  DWORD chunk_len;
  const EVTX_SUB_VAL *subs;
  DWORD sub_count;
  WEVT_EVENT_REC *rec;
  DWORD data_pos;
  BOOL in_event_data;
  WCHAR cur_elem[64];
  WCHAR cur_data_name[64];
} EVTX_BIN_CTX;

static UINT16 evtx_le16(const BYTE *p)
{
  return (UINT16)(p[0] | ((UINT16)p[1] << 8));
}

static UINT32 evtx_le32(const BYTE *p)
{
  return (UINT32)p[0] | ((UINT32)p[1] << 8) |
         ((UINT32)p[2] << 16) | ((UINT32)p[3] << 24);
}

static ULONGLONG evtx_le64(const BYTE *p)
{
  return (ULONGLONG)evtx_le32(p) | ((ULONGLONG)evtx_le32(p + 4) << 32);
}

static void evtx_append_escaped(WCHAR *dst, DWORD cap, DWORD *pos, LPCWSTR s)
{
  if (!s) {
    return;
  }
  while (*s && *pos + 6 < cap) {
    WCHAR c = *s++;
    LPCWSTR esc = nullptr;
    if (c == L'&') {
      esc = L"&amp;";
    }
    else if (c == L'<') {
      esc = L"&lt;";
    }
    else if (c == L'>') {
      esc = L"&gt;";
    }
    else if (c == L'\'') {
      esc = L"&apos;";
    }
    else if (c == L'"') {
      esc = L"&quot;";
    }
    if (esc) {
      SIZE_T n = wcslen(esc);
      if (*pos + n < cap) {
        memcpy(dst + *pos, esc, n * sizeof(WCHAR));
        *pos += (DWORD)n;
      }
    }
    else {
      dst[(*pos)++] = c;
    }
  }
  if (*pos < cap) {
    dst[*pos] = 0;
  }
}

static void evtx_format_sub_str(
  const EVTX_SUB_VAL *v,
  WCHAR *out,
  DWORD cap,
  ULONGLONG *num_out,
  BOOL *has_num
)
{
  if (out && cap) {
    out[0] = 0;
  }
  if (num_out) {
    *num_out = 0;
  }
  if (has_num) {
    *has_num = FALSE;
  }
  if (!v || !v->ptr || !v->len) {
    return;
  }
  BYTE t = v->type & 0x7Fu;
  if (t == 0x01u) {
    DWORD chars = v->len / 2u;
    if (chars && ((const WCHAR *)v->ptr)[chars - 1] == 0) {
      chars--;
    }
    if (out && cap) {
      if (chars >= cap) {
        chars = cap - 1;
      }
      memcpy(out, v->ptr, chars * sizeof(WCHAR));
      out[chars] = 0;
    }
  }
  else if (t == 0x02u) {
    if (out && cap) {
      int n = MultiByteToWideChar(
        CP_ACP, 0, (const char *)v->ptr, (int)v->len, out, (int)(cap - 1)
      );
      if (n > 0) {
        while (n > 0 && out[n - 1] == 0) {
          n--;
        }
        out[n] = 0;
      }
    }
  }
  else if ((t == 0x03u || t == 0x04u) && v->len >= 1) {
    ULONGLONG val = v->ptr[0];
    if (num_out) {
      *num_out = val;
    }
    if (has_num) {
      *has_num = TRUE;
    }
    if (out && cap) {
      _snwprintf(out, cap - 1, L"%llu", (unsigned long long)val);
    }
  }
  else if ((t == 0x05u || t == 0x06u) && v->len >= 2) {
    ULONGLONG val = evtx_le16(v->ptr);
    if (num_out) {
      *num_out = val;
    }
    if (has_num) {
      *has_num = TRUE;
    }
    if (out && cap) {
      _snwprintf(out, cap - 1, L"%llu", (unsigned long long)val);
    }
  }
  else if ((t == 0x07u || t == 0x08u || t == 0x0Du || t == 0x14u) &&
           v->len >= 4) {
    ULONGLONG val = evtx_le32(v->ptr);
    if (num_out) {
      *num_out = val;
    }
    if (has_num) {
      *has_num = TRUE;
    }
    if (out && cap) {
      _snwprintf(
        out, cap - 1, t == 0x14u ? L"0x%llx" : L"%llu",
        (unsigned long long)val
      );
    }
  }
  else if ((t == 0x09u || t == 0x0Au || t == 0x11u || t == 0x15u) &&
           v->len >= 8) {
    ULONGLONG val = evtx_le64(v->ptr);
    if (num_out) {
      *num_out = val;
    }
    if (has_num) {
      *has_num = TRUE;
    }
    if (out && cap) {
      _snwprintf(
        out, cap - 1, t == 0x15u ? L"0x%llx" : L"%llu",
        (unsigned long long)val
      );
    }
  }
  else if (t == 0x0Fu && v->len >= 16) {
    GUID g;
    memcpy(&g, v->ptr, 16);
    if (out && cap) {
      _snwprintf(
        out, cap - 1,
        L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
        (unsigned long)g.Data1, (unsigned)g.Data2, (unsigned)g.Data3,
        (unsigned)g.Data4[0], (unsigned)g.Data4[1], (unsigned)g.Data4[2],
        (unsigned)g.Data4[3], (unsigned)g.Data4[4], (unsigned)g.Data4[5],
        (unsigned)g.Data4[6], (unsigned)g.Data4[7]
      );
    }
  }
}

static BOOL evtx_read_name(
  const EVTX_BIN_CTX *cx,
  DWORD *pos,
  DWORD end,
  WCHAR *out,
  DWORD cap
)
{
  if (*pos + 4 > end) {
    return FALSE;
  }
  DWORD off = evtx_le32(cx->chunk + *pos);
  *pos += 4;
  if (off + 8 > cx->chunk_len) {
    return FALSE;
  }
  UINT16 chars = evtx_le16(cx->chunk + off + 6);
  DWORD name_bytes = (DWORD)chars * 2u;
  if (off + 8 + name_bytes > cx->chunk_len) {
    return FALSE;
  }
  if (out && cap) {
    DWORD cpy = chars < cap - 1 ? chars : cap - 1;
    memcpy(out, cx->chunk + off + 8, cpy * sizeof(WCHAR));
    out[cpy] = 0;
  }
  if (off == *pos) {
    DWORD advance = 8u + name_bytes + 2u;
    if (*pos + advance <= end) {
      *pos += advance;
    }
  }
  return TRUE;
}

static void evtx_apply_field(
  EVTX_BIN_CTX *cx,
  LPCWSTR elem,
  LPCWSTR attr,
  LPCWSTR text,
  ULONGLONG num,
  BOOL has_num
)
{
  WEVT_EVENT_REC *r = cx->rec;
  if (!attr) {
    if (!_wcsicmp(elem, L"EventID") && has_num) {
      r->event_id = (DWORD)num;
    }
    else if (!_wcsicmp(elem, L"Version") && has_num) {
      r->version = (BYTE)num;
    }
    else if (!_wcsicmp(elem, L"Level") && has_num) {
      r->level = (BYTE)num;
    }
    else if (!_wcsicmp(elem, L"Task") && has_num) {
      r->task = (WORD)num;
    }
    else if (!_wcsicmp(elem, L"Opcode") && has_num) {
      r->opcode = (BYTE)num;
    }
    else if (!_wcsicmp(elem, L"Keywords") && has_num) {
      r->keywords = num;
    }
    else if (!_wcsicmp(elem, L"EventRecordID") && has_num) {
      r->record_id = num;
    }
    else if (!_wcsicmp(elem, L"Channel") && text && text[0]) {
      copy_wstr(r->channel, RTL_NUMBER_OF(r->channel), text);
    }
    else if (!_wcsicmp(elem, L"Computer") && text && text[0]) {
      copy_wstr(r->computer, RTL_NUMBER_OF(r->computer), text);
    }
    else if (cx->in_event_data && !_wcsicmp(elem, L"Data") && text) {
      DWORD cap = RTL_NUMBER_OF(r->event_data);
      if (cx->data_pos + 24 < cap) {
        if (cx->cur_data_name[0]) {
          int w = _snwprintf(
            r->event_data + cx->data_pos, cap - cx->data_pos - 1,
            L"<Data Name='%ls'>", cx->cur_data_name
          );
          if (w > 0) {
            cx->data_pos += (DWORD)w;
          }
        }
        else {
          memcpy(r->event_data + cx->data_pos, L"<Data>", 6 * sizeof(WCHAR));
          cx->data_pos += 6;
        }
        evtx_append_escaped(r->event_data, cap - 8, &cx->data_pos, text);
        if (cx->data_pos + 7 < cap) {
          memcpy(r->event_data + cx->data_pos, L"</Data>", 7 * sizeof(WCHAR));
          cx->data_pos += 7;
          r->event_data[cx->data_pos] = 0;
        }
      }
    }
    return;
  }

  if (!_wcsicmp(elem, L"Provider")) {
    if (!_wcsicmp(attr, L"Name") && text && text[0]) {
      copy_wstr(r->provider, RTL_NUMBER_OF(r->provider), text);
    }
    else if (!_wcsicmp(attr, L"Guid") && text && text[0]) {
      copy_wstr(r->provider_guid, RTL_NUMBER_OF(r->provider_guid), text);
    }
  }
  else if (!_wcsicmp(elem, L"TimeCreated")) {
    if (!_wcsicmp(attr, L"SystemTime") && has_num) {
      r->time_ft = num;
    }
  }
  else if (!_wcsicmp(elem, L"Execution")) {
    if (!_wcsicmp(attr, L"ProcessID") && has_num) {
      r->pid = (DWORD)num;
    }
    else if (!_wcsicmp(attr, L"ThreadID") && has_num) {
      r->tid = (DWORD)num;
    }
  }
  else if (cx->in_event_data && !_wcsicmp(elem, L"Data") &&
           !_wcsicmp(attr, L"Name") && text) {
    copy_wstr(cx->cur_data_name, RTL_NUMBER_OF(cx->cur_data_name), text);
  }
}

static BOOL evtx_read_value_token(
  EVTX_BIN_CTX *cx,
  DWORD *pos,
  DWORD end,
  WCHAR *text_out,
  DWORD text_cap,
  ULONGLONG *num_out,
  BOOL *has_num
)
{
  text_out[0] = 0;
  *num_out = 0;
  *has_num = FALSE;
  if (*pos >= end) {
    return FALSE;
  }
  BYTE tok = cx->chunk[(*pos)++];
  BYTE base = tok & 0xBFu;
  if (base == 0x05u) {
    if (*pos >= end) {
      return FALSE;
    }
    BYTE vtype = cx->chunk[(*pos)++];
    if (vtype == 0x01u) {
      if (*pos + 2 > end) {
        return FALSE;
      }
      UINT16 chars = evtx_le16(cx->chunk + *pos);
      *pos += 2;
      DWORD bytes = (DWORD)chars * 2u;
      if (*pos + bytes > end) {
        return FALSE;
      }
      DWORD cpy = chars < text_cap - 1 ? chars : text_cap - 1;
      memcpy(text_out, cx->chunk + *pos, cpy * sizeof(WCHAR));
      text_out[cpy] = 0;
      *pos += bytes;
      return TRUE;
    }
    return FALSE;
  }
  if (base == 0x0Du || base == 0x0Eu) {
    if (*pos + 3 > end) {
      return FALSE;
    }
    UINT16 sid = evtx_le16(cx->chunk + *pos);
    *pos += 3;
    if (sid < cx->sub_count) {
      evtx_format_sub_str(
        &cx->subs[sid], text_out, text_cap, num_out, has_num
      );
    }
    return TRUE;
  }
  return FALSE;
}

static void evtx_walk_binxml(EVTX_BIN_CTX *cx, DWORD pos, DWORD end, int depth)
{
  if (depth > 8) {
    return;
  }
  while (pos < end) {
    BYTE tok = cx->chunk[pos++];
    if (tok == 0x00u) {
      break;
    }
    if (tok == 0x0Fu) {
      if (pos + 3 > end) {
        break;
      }
      pos += 3;
      continue;
    }
    if (tok == 0x0Cu) {
      if (pos + 9 > end) {
        break;
      }
      pos += 5;
      DWORD tpl_off = evtx_le32(cx->chunk + pos);
      pos += 4;
      if (tpl_off + 24 > cx->chunk_len) {
        break;
      }
      DWORD tpl_size = evtx_le32(cx->chunk + tpl_off + 20);
      DWORD tpl_start = tpl_off + 24;
      if (tpl_start + tpl_size > cx->chunk_len) {
        break;
      }
      if (tpl_off == pos) {
        pos = tpl_start + tpl_size;
      }
      if (pos + 4 > end) {
        break;
      }
      DWORD nvals = evtx_le32(cx->chunk + pos);
      pos += 4;
      if (nvals > 128u || pos + nvals * 4u > end) {
        break;
      }
      EVTX_SUB_VAL vals[128];
      DWORD desc_pos = pos;
      pos += nvals * 4u;
      for (DWORD i = 0; i < nvals; i++) {
        WORD vlen = evtx_le16(cx->chunk + desc_pos + i * 4u);
        BYTE vtype = cx->chunk[desc_pos + i * 4u + 2u];
        vals[i].len = vlen;
        vals[i].type = vtype;
        if (pos + vlen <= end) {
          vals[i].ptr = cx->chunk + pos;
          pos += vlen;
        }
        else {
          vals[i].ptr = nullptr;
          vals[i].len = 0;
        }
      }
      const EVTX_SUB_VAL *prev_subs = cx->subs;
      DWORD prev_cnt = cx->sub_count;
      cx->subs = vals;
      cx->sub_count = nvals;
      evtx_walk_binxml(cx, tpl_start, tpl_start + tpl_size, depth + 1);
      cx->subs = prev_subs;
      cx->sub_count = prev_cnt;
      continue;
    }
    if (tok == 0x01u || tok == 0x41u) {
      if (pos + 6 > end) {
        break;
      }
      pos += 6;
      WCHAR elem[64] = {};
      if (!evtx_read_name(cx, &pos, end, elem, RTL_NUMBER_OF(elem))) {
        break;
      }
      copy_wstr(cx->cur_elem, RTL_NUMBER_OF(cx->cur_elem), elem);
      cx->cur_data_name[0] = 0;
      if (!_wcsicmp(elem, L"EventData") || !_wcsicmp(elem, L"UserData")) {
        cx->in_event_data = TRUE;
      }
      if (tok == 0x41u) {
        if (pos + 4 > end) {
          break;
        }
        DWORD al_sz = evtx_le32(cx->chunk + pos);
        pos += 4;
        DWORD al_end = pos + al_sz <= end ? pos + al_sz : end;
        while (pos < al_end) {
          BYTE atok = cx->chunk[pos++];
          if ((atok & 0xBFu) != 0x06u) {
            break;
          }
          WCHAR aname[64] = {};
          if (!evtx_read_name(cx, &pos, al_end, aname, RTL_NUMBER_OF(aname))) {
            break;
          }
          WCHAR aval[256] = {};
          ULONGLONG anum = 0;
          BOOL has_anum = FALSE;
          if (evtx_read_value_token(
                cx, &pos, al_end, aval, RTL_NUMBER_OF(aval), &anum, &has_anum
              )) {
            evtx_apply_field(cx, elem, aname, aval, anum, has_anum);
          }
          if (!(atok & 0x40u)) {
            break;
          }
        }
        pos = al_end;
      }
      continue;
    }
    if (tok == 0x02u || tok == 0x03u) {
      continue;
    }
    if (tok == 0x04u) {
      if (!_wcsicmp(cx->cur_elem, L"EventData") ||
          !_wcsicmp(cx->cur_elem, L"UserData")) {
        cx->in_event_data = FALSE;
      }
      cx->cur_elem[0] = 0;
      continue;
    }
    if ((tok & 0xBFu) == 0x05u || (tok & 0xBFu) == 0x0Du ||
        (tok & 0xBFu) == 0x0Eu) {
      pos--;
      WCHAR val[256] = {};
      ULONGLONG num = 0;
      BOOL has_num = FALSE;
      if (evtx_read_value_token(
            cx, &pos, end, val, RTL_NUMBER_OF(val), &num, &has_num
          )) {
        evtx_apply_field(cx, cx->cur_elem, nullptr, val, num, has_num);
      }
      else {
        break;
      }
      continue;
    }
    break;
  }
}

static BOOL evtx_load_file(
  LPCWSTR path,
  WEVT_EVENT_REC **out_recs,
  DWORD *out_count
)
{
  *out_recs = nullptr;
  *out_count = 0;
  HANDLE f = CreateFileW(
    path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
  );
  if (f == INVALID_HANDLE_VALUE) {
    return FALSE;
  }
  LARGE_INTEGER fsz = {};
  if (!GetFileSizeEx(f, &fsz) || fsz.QuadPart < 4096 ||
      fsz.QuadPart > 64 * 1024 * 1024) {
    CloseHandle(f);
    return FALSE;
  }
  DWORD len = (DWORD)fsz.QuadPart;
  BYTE *data = HeapAlloc(GetProcessHeap(), 0, len);
  if (!data) {
    CloseHandle(f);
    return FALSE;
  }
  DWORD total_read = 0;
  while (total_read < len) {
    DWORD got = 0;
    if (!ReadFile(f, data + total_read, len - total_read, &got, nullptr) ||
        !got) {
      break;
    }
    total_read += got;
  }
  CloseHandle(f);
  if (total_read < 4096 || memcmp(data, "ElfFile\0", 8) != 0) {
    HeapFree(GetProcessHeap(), 0, data);
    return FALSE;
  }

  WEVT_EVENT_REC *recs = nullptr;
  DWORD cnt = 0, cap = 0;
  for (DWORD chunk_off = 4096; chunk_off + 512 <= total_read;
       chunk_off += 65536) {
    DWORD chunk_len = total_read - chunk_off;
    if (chunk_len > 65536) {
      chunk_len = 65536;
    }
    const BYTE *chunk = data + chunk_off;
    if (memcmp(chunk, "ElfChnk\0", 8) != 0) {
      continue;
    }
    DWORD free_off = evtx_le32(chunk + 48);
    if (free_off > chunk_len) {
      free_off = chunk_len;
    }
    DWORD pos = 512;
    while (pos + 28 <= free_off) {
      if (evtx_le32(chunk + pos) != 0x00002A2Au) {
        break;
      }
      DWORD rsz = evtx_le32(chunk + pos + 4);
      if (rsz < 28 || pos + rsz > free_off) {
        break;
      }
      if (evtx_le32(chunk + pos + rsz - 4) != rsz) {
        break;
      }
      if (cnt == cap) {
        DWORD ncap = cap ? cap * 2u : 32u;
        WEVT_EVENT_REC *grown = recs
          ? HeapReAlloc(GetProcessHeap(), 0, recs, ncap * sizeof(*recs))
          : HeapAlloc(GetProcessHeap(), 0, ncap * sizeof(*recs));
        if (!grown) {
          break;
        }
        recs = grown;
        cap = ncap;
      }
      WEVT_EVENT_REC *r = &recs[cnt];
      memset(r, 0, sizeof(*r));
      r->record_id = evtx_le64(chunk + pos + 8);
      r->time_ft = evtx_le64(chunk + pos + 16);
      r->keywords = 0x8000000000000000ull;

      EVTX_BIN_CTX cx = {};
      cx.chunk = chunk;
      cx.chunk_len = chunk_len;
      cx.rec = r;
      evtx_walk_binxml(&cx, pos + 24, pos + rsz - 4, 0);
      if (!r->computer[0]) {
        computer_name(r->computer);
      }
      if (!r->provider_guid[0]) {
        wcscpy(r->provider_guid, L"{00000000-0000-0000-0000-000000000000}");
      }
      cnt++;
      pos += rsz;
    }
  }
  HeapFree(GetProcessHeap(), 0, data);
  *out_recs = recs;
  *out_count = cnt;
  return TRUE;
}

static BOOL wevt_decode_result_set(
  const BYTE *rs,
  DWORD rs_len,
  WEVT_EVENT_REC *out
)
{
  memset(out, 0, sizeof(*out));
  if (!rs || rs_len < 20u) {
    return FALSE;
  }
  DWORD bx_len = evtx_le32(rs + 16u);
  if (bx_len < 30u || 20u + bx_len > rs_len) {
    return FALSE;
  }
  const BYTE *bx = rs + 20u;
  if (bx[0] != 0x0Fu || bx[4] != 0x0Cu) {
    return FALSE;
  }
  DWORD tpl_len = evtx_le32(bx + 22u);
  DWORD off = 26u + tpl_len;
  if (off + 4u > bx_len) {
    return FALSE;
  }
  DWORD nvals = evtx_le32(bx + off);
  off += 4u;
  if (nvals < 15u || nvals > 64u || off + nvals * 4u > bx_len) {
    return FALSE;
  }
  const BYTE *desc = bx + off;
  off += nvals * 4u;

  EVTX_SUB_VAL vals[64];
  for (DWORD i = 0; i < nvals; i++) {
    WORD vlen = evtx_le16(desc + i * 4u);
    BYTE vtype = desc[i * 4u + 2u];
    vals[i].len = vlen;
    vals[i].type = vtype;
    if (off + vlen <= bx_len) {
      vals[i].ptr = bx + off;
      off += vlen;
    }
    else {
      vals[i].ptr = nullptr;
      vals[i].len = 0;
    }
  }

  ULONGLONG num = 0;
  BOOL has_num = FALSE;
  evtx_format_sub_str(
    &vals[0], out->provider, RTL_NUMBER_OF(out->provider), nullptr, nullptr
  );
  evtx_format_sub_str(
    &vals[1], out->provider_guid, RTL_NUMBER_OF(out->provider_guid), nullptr,
    nullptr
  );
  evtx_format_sub_str(&vals[2], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->event_id = (DWORD)num;
  }
  evtx_format_sub_str(&vals[3], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->version = (BYTE)num;
  }
  evtx_format_sub_str(&vals[4], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->level = (BYTE)num;
  }
  evtx_format_sub_str(&vals[5], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->task = (WORD)num;
  }
  evtx_format_sub_str(&vals[6], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->opcode = (BYTE)num;
  }
  evtx_format_sub_str(&vals[7], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->keywords = num;
  }
  evtx_format_sub_str(&vals[8], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->time_ft = num;
  }
  evtx_format_sub_str(&vals[9], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->record_id = num;
  }
  evtx_format_sub_str(&vals[10], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->pid = (DWORD)num;
  }
  evtx_format_sub_str(&vals[11], nullptr, 0, &num, &has_num);
  if (has_num) {
    out->tid = (DWORD)num;
  }
  evtx_format_sub_str(
    &vals[12], out->channel, RTL_NUMBER_OF(out->channel), nullptr, nullptr
  );
  evtx_format_sub_str(
    &vals[13], out->computer, RTL_NUMBER_OF(out->computer), nullptr, nullptr
  );
  if (!out->computer[0]) {
    computer_name(out->computer);
  }
  if (!out->provider_guid[0]) {
    wcscpy(out->provider_guid, L"{00000000-0000-0000-0000-000000000000}");
  }

  BOOL matched_boot = FALSE;
  for (UINT i = 0; i < RTL_NUMBER_OF(g_boot_events); i++) {
    if (out->event_id == g_boot_events[i].event_id &&
        out->record_id == record_id_for_boot(i) &&
        !_wcsicmp(out->channel, g_boot_events[i].channel) &&
        !_wcsicmp(out->provider, g_boot_events[i].provider)) {
      format_event_data(
        &g_boot_events[i], out->event_data, RTL_NUMBER_OF(out->event_data)
      );
      matched_boot = TRUE;
      break;
    }
  }
  if (!matched_boot) {
    WCHAR raw_data[384] = {};
    evtx_format_sub_str(
      &vals[14], raw_data, RTL_NUMBER_OF(raw_data), nullptr, nullptr
    );
    if (raw_data[0]) {
      DWORD cap = RTL_NUMBER_OF(out->event_data);
      DWORD pos = 0;
      memcpy(out->event_data, L"<Data>", 6 * sizeof(WCHAR));
      pos = 6;
      evtx_append_escaped(out->event_data, cap - 8, &pos, raw_data);
      if (pos + 7 < cap) {
        memcpy(out->event_data + pos, L"</Data>", 7 * sizeof(WCHAR));
        pos += 7;
        out->event_data[pos] = 0;
      }
    }
  }
  return TRUE;
}

static BOOL wevt_rpc_parse_next_reply(
  const BYTE *rep,
  DWORD rep_len,
  WEVT_EVENT_REC **out_items,
  DWORD *out_count,
  DWORD *out_status
)
{
  *out_items = nullptr;
  *out_count = 0;
  *out_status = ERROR_INVALID_DATA;
  if (!rep || rep_len < 24u) {
    return FALSE;
  }
  DWORD pos = 0;
  DWORD num_actual = evtx_le32(rep + pos);
  pos += 4u;

  DWORD idx_ref = evtx_le32(rep + pos);
  pos += 4u;
  const BYTE *idx_ptr = nullptr;
  DWORD idx_cnt = 0;
  if (idx_ref) {
    if (pos + 4u > rep_len) {
      return FALSE;
    }
    idx_cnt = evtx_le32(rep + pos);
    pos += 4u;
    if (idx_cnt > 256u || pos + idx_cnt * 4u > rep_len) {
      return FALSE;
    }
    idx_ptr = rep + pos;
    pos += idx_cnt * 4u;
  }

  if (pos + 4u > rep_len) {
    return FALSE;
  }
  DWORD sz_ref = evtx_le32(rep + pos);
  pos += 4u;
  const BYTE *sz_ptr = nullptr;
  DWORD sz_cnt = 0;
  if (sz_ref) {
    if (pos + 4u > rep_len) {
      return FALSE;
    }
    sz_cnt = evtx_le32(rep + pos);
    pos += 4u;
    if (sz_cnt > 256u || pos + sz_cnt * 4u > rep_len) {
      return FALSE;
    }
    sz_ptr = rep + pos;
    pos += sz_cnt * 4u;
  }

  if (pos + 8u > rep_len) {
    return FALSE;
  }
  pos += 4u;
  DWORD buf_ref = evtx_le32(rep + pos);
  pos += 4u;
  const BYTE *buf_ptr = nullptr;
  DWORD buf_cnt = 0;
  if (buf_ref) {
    if (pos + 4u > rep_len) {
      return FALSE;
    }
    buf_cnt = evtx_le32(rep + pos);
    pos += 4u;
    DWORD padded = (buf_cnt + 3u) & ~3u;
    if (padded < buf_cnt || pos + padded > rep_len) {
      return FALSE;
    }
    buf_ptr = rep + pos;
    pos += padded;
  }

  if (pos + 4u > rep_len) {
    return FALSE;
  }
  DWORD st = evtx_le32(rep + pos);
  *out_status = st;
  if (st != ERROR_SUCCESS || !num_actual) {
    return TRUE;
  }

  DWORD take = num_actual;
  if (take > idx_cnt) {
    take = idx_cnt;
  }
  if (take > sz_cnt) {
    take = sz_cnt;
  }
  if (!take || !buf_ptr) {
    return TRUE;
  }
  WEVT_EVENT_REC *arr =
    HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, take * sizeof(*arr));
  if (!arr) {
    return FALSE;
  }
  DWORD decoded = 0;
  for (DWORD i = 0; i < take; i++) {
    DWORD off = evtx_le32(idx_ptr + i * 4u);
    DWORD sz = evtx_le32(sz_ptr + i * 4u);
    if (off <= buf_cnt && sz <= buf_cnt - off &&
        wevt_decode_result_set(buf_ptr + off, sz, &arr[decoded])) {
      decoded++;
    }
  }
  if (!decoded) {
    HeapFree(GetProcessHeap(), 0, arr);
    return TRUE;
  }
  *out_items = arr;
  *out_count = decoded;
  return TRUE;
}

static BOOL wevt_rpc_query(
  LPCWSTR channel,
  WEVT_EVENT_REC **out_items,
  DWORD *out_count
)
{
  *out_items = nullptr;
  *out_count = 0;
  RPC_BINDING_HANDLE binding = nullptr;
  if (!wevt_rpc_bind(&binding)) {
    return FALSE;
  }

  WEVT_NDR_BUF req = {};
  ndr_wstr_unique(&req, (channel && *channel) ? channel : nullptr);
  ndr_wstr_ref(&req, L"*");
  ndr_u32(&req, 0x101u);

  BYTE *rep = nullptr;
  DWORD rep_len = 0;
  BOOL ok = wevt_rpc_call(binding, WEVT_OP_REG_QUERY, &req, &rep, &rep_len);
  HeapFree(GetProcessHeap(), 0, req.data);
  if (!ok || !rep || rep_len < 56u) {
    HeapFree(GetProcessHeap(), 0, rep);
    wevt_rpc_unbind(&binding);
    return FALSE;
  }
  DWORD st = evtx_le32(rep + rep_len - 4u);
  if (st != ERROR_SUCCESS) {
    HeapFree(GetProcessHeap(), 0, rep);
    wevt_rpc_unbind(&binding);
    return FALSE;
  }
  BYTE q_ctx[20];
  BYTE ctrl_ctx[20];
  memcpy(q_ctx, rep, 20u);
  memcpy(ctrl_ctx, rep + 20u, 20u);
  HeapFree(GetProcessHeap(), 0, rep);

  WEVT_EVENT_REC *all = nullptr;
  DWORD total = 0;
  DWORD cap = 0;
  for (;;) {
    WEVT_NDR_BUF nreq = {};
    ndr_bytes(&nreq, q_ctx, 20u);
    ndr_u32(&nreq, 64u);
    ndr_u32(&nreq, 0u);
    ndr_u32(&nreq, 0u);
    BYTE *nrep = nullptr;
    DWORD nrep_len = 0;
    BOOL nok =
      wevt_rpc_call(binding, WEVT_OP_QUERY_NEXT, &nreq, &nrep, &nrep_len);
    HeapFree(GetProcessHeap(), 0, nreq.data);
    if (!nok || !nrep) {
      HeapFree(GetProcessHeap(), 0, nrep);
      break;
    }
    WEVT_EVENT_REC *batch = nullptr;
    DWORD bcnt = 0;
    DWORD nst = 0;
    BOOL parsed = wevt_rpc_parse_next_reply(nrep, nrep_len, &batch, &bcnt, &nst);
    HeapFree(GetProcessHeap(), 0, nrep);
    if (!parsed || !bcnt || !batch) {
      HeapFree(GetProcessHeap(), 0, batch);
      break;
    }
    if (total + bcnt > cap) {
      DWORD ncap = cap ? cap * 2u : 64u;
      while (ncap < total + bcnt) {
        ncap *= 2u;
      }
      WEVT_EVENT_REC *grown = all
        ? HeapReAlloc(GetProcessHeap(), 0, all, ncap * sizeof(*all))
        : HeapAlloc(GetProcessHeap(), 0, ncap * sizeof(*all));
      if (!grown) {
        HeapFree(GetProcessHeap(), 0, batch);
        break;
      }
      all = grown;
      cap = ncap;
    }
    memcpy(all + total, batch, bcnt * sizeof(*all));
    total += bcnt;
    HeapFree(GetProcessHeap(), 0, batch);
    if (nst != ERROR_SUCCESS || total >= 4096u) {
      break;
    }
  }

  wevt_rpc_close_ctx(binding, q_ctx);
  wevt_rpc_close_ctx(binding, ctrl_ctx);
  wevt_rpc_unbind(&binding);
  *out_items = all;
  *out_count = total;
  return TRUE;
}

static BOOL wevt_rpc_get_log_info(
  LPCWSTR channel,
  int property,
  EVT_VARIANT *out
)
{
  if (!channel || !*channel || !out) {
    return FALSE;
  }
  RPC_BINDING_HANDLE binding = nullptr;
  if (!wevt_rpc_bind(&binding)) {
    return FALSE;
  }

  WEVT_NDR_BUF req = {};
  ndr_wstr_ref(&req, channel);
  ndr_u32(&req, 1u);

  BYTE *rep = nullptr;
  DWORD rep_len = 0;
  BOOL ok = wevt_rpc_call(binding, WEVT_OP_OPEN_LOG, &req, &rep, &rep_len);
  HeapFree(GetProcessHeap(), 0, req.data);
  if (!ok || !rep || rep_len < 36u ||
      evtx_le32(rep + rep_len - 4u) != ERROR_SUCCESS) {
    HeapFree(GetProcessHeap(), 0, rep);
    wevt_rpc_unbind(&binding);
    return FALSE;
  }
  BYTE log_ctx[20];
  memcpy(log_ctx, rep, 20u);
  HeapFree(GetProcessHeap(), 0, rep);

  WEVT_NDR_BUF ireq = {};
  ndr_bytes(&ireq, log_ctx, 20u);
  ndr_u32(&ireq, (DWORD)property);
  ndr_u32(&ireq, 16u);
  BYTE *irep = nullptr;
  DWORD irep_len = 0;
  ok = wevt_rpc_call(binding, WEVT_OP_GET_LOG_INFO, &ireq, &irep, &irep_len);
  HeapFree(GetProcessHeap(), 0, ireq.data);

  BOOL result = FALSE;
  if (ok && irep && irep_len >= 28u) {
    DWORD max_cnt = evtx_le32(irep);
    DWORD padded = (max_cnt + 3u) & ~3u;
    if (max_cnt >= 16u && padded >= max_cnt && 4u + padded + 8u <= irep_len) {
      DWORD used = evtx_le32(irep + 4u + padded);
      DWORD st = evtx_le32(irep + 4u + padded + 4u);
      if (st == ERROR_SUCCESS && used >= 16u) {
        out->UInt64Val = evtx_le64(irep + 4u);
        out->Count = evtx_le32(irep + 12u);
        out->Type = evtx_le32(irep + 16u);
        result = TRUE;
      }
    }
  }
  HeapFree(GetProcessHeap(), 0, irep);
  wevt_rpc_close_ctx(binding, log_ctx);
  wevt_rpc_unbind(&binding);
  return result;
}

static BOOL wevt_rpc_register_sub(
  LPCWSTR channel,
  LPCWSTR bookmark_xml,
  DWORD origin,
  RPC_BINDING_HANDLE *out_bind,
  BYTE out_sub[20],
  BYTE out_ctrl[20]
)
{
  *out_bind = nullptr;
  memset(out_sub, 0, 20);
  memset(out_ctrl, 0, 20);
  RPC_BINDING_HANDLE binding = nullptr;
  if (!wevt_rpc_bind(&binding)) {
    return FALSE;
  }

  WEVT_NDR_BUF req = {};
  ndr_wstr_unique(&req, (channel && *channel) ? channel : nullptr);
  ndr_wstr_ref(&req, L"*");
  ndr_wstr_unique(&req, (bookmark_xml && *bookmark_xml) ? bookmark_xml : nullptr);
  ndr_u32(&req, origin);

  BYTE *rep = nullptr;
  DWORD rep_len = 0;
  BOOL ok = wevt_rpc_call(binding, WEVT_OP_REG_SUB, &req, &rep, &rep_len);
  HeapFree(GetProcessHeap(), 0, req.data);
  if (!ok || !rep || rep_len < 56u ||
      evtx_le32(rep + rep_len - 4u) != ERROR_SUCCESS) {
    HeapFree(GetProcessHeap(), 0, rep);
    wevt_rpc_unbind(&binding);
    return FALSE;
  }
  memcpy(out_sub, rep, 20u);
  memcpy(out_ctrl, rep + 20u, 20u);
  HeapFree(GetProcessHeap(), 0, rep);
  *out_bind = binding;
  return TRUE;
}

static BOOL wevt_rpc_sub_next(
  RPC_BINDING_HANDLE binding,
  const BYTE sub_ctx[20],
  DWORD timeout_ms,
  WEVT_EVENT_REC **out_items,
  DWORD *out_count,
  DWORD *out_status
)
{
  *out_items = nullptr;
  *out_count = 0;
  *out_status = ERROR_NO_MORE_ITEMS;
  WEVT_NDR_BUF req = {};
  ndr_bytes(&req, sub_ctx, 20u);
  ndr_u32(&req, 32u);
  ndr_u32(&req, timeout_ms);
  ndr_u32(&req, 0u);

  BYTE *rep = nullptr;
  DWORD rep_len = 0;
  BOOL ok = wevt_rpc_call(binding, WEVT_OP_SUB_NEXT, &req, &rep, &rep_len);
  HeapFree(GetProcessHeap(), 0, req.data);
  if (!ok || !rep) {
    HeapFree(GetProcessHeap(), 0, rep);
    return FALSE;
  }
  BOOL parsed =
    wevt_rpc_parse_next_reply(rep, rep_len, out_items, out_count, out_status);
  HeapFree(GetProcessHeap(), 0, rep);
  return parsed;
}

/* ------------------------------------------------------------------ xpath */

static LPCWSTR skip_ws(LPCWSTR p, LPCWSTR end)
{
  while (p < end &&
         (*p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n')) {
    p++;
  }
  return p;
}

static LPCWSTR trim_end(LPCWSTR start, LPCWSTR end)
{
  while (end > start &&
         (end[-1] == L' ' || end[-1] == L'\t' ||
          end[-1] == L'\r' || end[-1] == L'\n')) {
    end--;
  }
  return end;
}

static BOOL find_top_keyword(LPCWSTR s, LPCWSTR end, LPCWSTR kw,
                             LPCWSTR *found)
{
  SIZE_T klen = wcslen(kw);
  int paren = 0, brack = 0;
  WCHAR quote = 0;
  for (LPCWSTR p = s; p + klen <= end; p++) {
    WCHAR c = *p;
    if (quote) {
      if (c == quote) {
        quote = 0;
      }
      continue;
    }
    if (c == L'\'' || c == L'"') {
      quote = c;
      continue;
    }
    if (c == L'(') {
      paren++;
      continue;
    }
    if (c == L')') {
      if (paren > 0) {
        paren--;
      }
      continue;
    }
    if (c == L'[') {
      brack++;
      continue;
    }
    if (c == L']') {
      if (brack > 0) {
        brack--;
      }
      continue;
    }
    if (paren == 0 && brack == 0 && !_wcsnicmp(p, kw, klen)) {
      BOOL left_ok = (p == s || p[-1] == L' ' || p[-1] == L'\t' ||
                      p[-1] == L')' || p[-1] == L']');
      BOOL right_ok = (p + klen == end || p[klen] == L' ' ||
                       p[klen] == L'\t' || p[klen] == L'(' ||
                       p[klen] == L'[');
      if (left_ok && right_ok) {
        *found = p;
        return TRUE;
      }
    }
  }
  return FALSE;
}

static BOOL eval_xpath_expr(
  const WEVT_EVENT_REC *e, LPCWSTR s, LPCWSTR end
);

static BOOL eval_xpath_atom(
  const WEVT_EVENT_REC *e, LPCWSTR s, LPCWSTR end
)
{
  s = skip_ws(s, end);
  end = trim_end(s, end);
  if (s >= end || (end - s == 1 && *s == L'*')) {
    return TRUE;
  }

  if (*s == L'(' && end[-1] == L')') {
    int depth = 0;
    BOOL wraps = TRUE;
    for (LPCWSTR p = s; p < end - 1; p++) {
      if (*p == L'(') {
        depth++;
      }
      else if (*p == L')') {
        depth--;
        if (depth == 0) {
          wraps = FALSE;
          break;
        }
      }
    }
    if (wraps) {
      return eval_xpath_expr(e, s + 1, end - 1);
    }
  }

  if (end - s >= 3 && s[0] == L'*' && s[1] == L'[' && end[-1] == L']') {
    return eval_xpath_expr(e, s + 2, end - 1);
  }
  if (end - s >= 8 && !_wcsnicmp(s, L"System[", 7) && end[-1] == L']') {
    return eval_xpath_expr(e, s + 7, end - 1);
  }
  if (end - s >= 11 && !_wcsnicmp(s, L"EventData[", 10) && end[-1] == L']') {
    return eval_xpath_expr(e, s + 10, end - 1);
  }

  if (end - s >= 15 && !_wcsnicmp(s, L"Provider[", 9)) {
    LPCWSTR q = wcsstr(s, L"@Name");
    if (q && q < end) {
      q = wcschr(q, L'=');
      if (q && q < end) {
        q = skip_ws(q + 1, end);
        if (q < end && (*q == L'\'' || *q == L'"')) {
          WCHAR delim = *q++;
          LPCWSTR qend = q;
          while (qend < end && *qend != delim) {
            qend++;
          }
          SIZE_T len = (SIZE_T)(qend - q);
          return wcslen(e->provider) == len && !_wcsnicmp(e->provider, q, len);
        }
      }
    }
    return TRUE;
  }

  if (end - s >= 20 && !_wcsnicmp(s, L"TimeCreated[", 12)) {
    LPCWSTR td = wcsstr(s, L"timediff");
    if (td && td < end) {
      LPCWSTR op = td;
      while (op < end && *op != L')') {
        op++;
      }
      if (op < end) {
        op = skip_ws(op + 1, end);
        int cmp_op = 0;
        if (op + 1 < end && op[0] == L'<' && op[1] == L'=') {
          cmp_op = 1;
          op += 2;
        }
        else if (op + 1 < end && op[0] == L'>' && op[1] == L'=') {
          cmp_op = 2;
          op += 2;
        }
        else if (op < end && *op == L'<') {
          cmp_op = 3;
          op++;
        }
        else if (op < end && *op == L'>') {
          cmp_op = 4;
          op++;
        }
        else if (op < end && *op == L'=') {
          cmp_op = 5;
          op++;
        }
        op = skip_ws(op, end);
        ULONGLONG ms_lim = 0;
        while (op < end && *op >= L'0' && *op <= L'9') {
          ms_lim = ms_lim * 10ull + (ULONGLONG)(*op - L'0');
          op++;
        }
        FILETIME ft = {};
        GetSystemTimeAsFileTime(&ft);
        ULONGLONG now = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        ULONGLONG diff_ms = now > e->time_ft ? (now - e->time_ft) / 10000ull : 0;
        if (cmp_op == 1) {
          return diff_ms <= ms_lim;
        }
        if (cmp_op == 2) {
          return diff_ms >= ms_lim;
        }
        if (cmp_op == 3) {
          return diff_ms < ms_lim;
        }
        if (cmp_op == 4) {
          return diff_ms > ms_lim;
        }
        if (cmp_op == 5) {
          return diff_ms == ms_lim;
        }
      }
    }
    return TRUE;
  }

  LPCWSTR op = s;
  while (op < end && *op != L'=' && *op != L'!' && *op != L'<' && *op != L'>') {
    op++;
  }
  if (op >= end) {
    return TRUE;
  }

  LPCWSTR field_end = trim_end(s, op);
  int cmp = 0;
  if (op + 1 < end && op[0] == L'!' && op[1] == L'=') {
    cmp = 1;
    op += 2;
  }
  else if (op + 1 < end && op[0] == L'<' && op[1] == L'=') {
    cmp = 2;
    op += 2;
  }
  else if (op + 1 < end && op[0] == L'>' && op[1] == L'=') {
    cmp = 3;
    op += 2;
  }
  else if (*op == L'=') {
    cmp = 0;
    op++;
  }
  else if (*op == L'<') {
    cmp = 4;
    op++;
  }
  else if (*op == L'>') {
    cmp = 5;
    op++;
  }
  else {
    return TRUE;
  }

  op = skip_ws(op, end);
  ULONGLONG rhs = 0;
  BOOL has_num = FALSE;
  while (op < end && *op >= L'0' && *op <= L'9') {
    rhs = rhs * 10ull + (ULONGLONG)(*op - L'0');
    op++;
    has_num = TRUE;
  }
  if (!has_num) {
    return TRUE;
  }

  SIZE_T flen = (SIZE_T)(field_end - s);
  ULONGLONG lhs = 0;
  if (flen == 7 && !_wcsnicmp(s, L"EventID", 7)) {
    lhs = e->event_id;
  }
  else if (flen == 5 && !_wcsnicmp(s, L"Level", 5)) {
    lhs = e->level;
  }
  else if (flen == 4 && !_wcsnicmp(s, L"Task", 4)) {
    lhs = e->task;
  }
  else if (flen == 6 && !_wcsnicmp(s, L"Opcode", 6)) {
    lhs = e->opcode;
  }
  else if (flen == 13 && !_wcsnicmp(s, L"EventRecordID", 13)) {
    lhs = e->record_id;
  }
  else {
    return TRUE;
  }

  if (cmp == 0) {
    return lhs == rhs;
  }
  if (cmp == 1) {
    return lhs != rhs;
  }
  if (cmp == 2) {
    return lhs <= rhs;
  }
  if (cmp == 3) {
    return lhs >= rhs;
  }
  if (cmp == 4) {
    return lhs < rhs;
  }
  return lhs > rhs;
}

static BOOL eval_xpath_and(const WEVT_EVENT_REC *e, LPCWSTR s, LPCWSTR end)
{
  LPCWSTR kw = nullptr;
  if (find_top_keyword(s, end, L"and", &kw)) {
    return eval_xpath_atom(e, s, kw) && eval_xpath_and(e, kw + 3, end);
  }
  return eval_xpath_atom(e, s, end);
}

static BOOL eval_xpath_expr(const WEVT_EVENT_REC *e, LPCWSTR s, LPCWSTR end)
{
  LPCWSTR kw = nullptr;
  if (find_top_keyword(s, end, L"or", &kw)) {
    return eval_xpath_and(e, s, kw) || eval_xpath_expr(e, kw + 2, end);
  }
  return eval_xpath_and(e, s, end);
}

static BOOL match_xpath_rec(const WEVT_EVENT_REC *e, LPCWSTR query)
{
  if (!query || !*query) {
    return TRUE;
  }
  return eval_xpath_expr(e, query, query + wcslen(query));
}

/* ------------------------------------------------------------------ render */

static BOOL render_event_xml(
  const EVENT_STATE *ev, DWORD size, PVOID buffer, PDWORD used, PDWORD count
)
{
  const WEVT_EVENT_REC *e = &ev->rec;
  FILETIME ft = {
    (DWORD)(e->time_ft & 0xFFFFFFFFu),
    (DWORD)(e->time_ft >> 32),
  };
  SYSTEMTIME st = {};
  FileTimeToSystemTime(&ft, &st);
  WCHAR comp[64] = {};
  if (e->computer[0]) {
    copy_wstr(comp, RTL_NUMBER_OF(comp), e->computer);
  }
  else {
    computer_name(comp);
  }
  ULONGLONG kw = e->keywords ? e->keywords : 0x8000000000000000ull;
  WCHAR xml[2048] = {};
  int n = _snwprintf(
    xml, RTL_NUMBER_OF(xml) - 1,
    L"<Event xmlns='http://schemas.microsoft.com/win/2004/08/events/event'>"
    L"<System>"
    L"<Provider Name='%ls' Guid='%ls'/>"
    L"<EventID>%lu</EventID>"
    L"<Version>%u</Version>"
    L"<Level>%u</Level>"
    L"<Task>%u</Task>"
    L"<Opcode>%u</Opcode>"
    L"<Keywords>0x%llx</Keywords>"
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
    (unsigned)e->version, (unsigned)e->level, (unsigned)e->task,
    (unsigned)e->opcode, (unsigned long long)kw, st.wYear, st.wMonth, st.wDay,
    st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
    (unsigned long long)e->record_id, (unsigned long)e->pid,
    (unsigned long)e->tid, e->channel, comp, e->event_data
  );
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
  const EVENT_STATE *ev, DWORD size, PVOID buffer, PDWORD used, PDWORD count
)
{
  const WEVT_EVENT_REC *e = &ev->rec;
  WCHAR comp[64] = {};
  if (e->computer[0]) {
    copy_wstr(comp, RTL_NUMBER_OF(comp), e->computer);
  }
  else {
    computer_name(comp);
  }
  GUID prov_guid = {};
  BOOL has_guid = EvtParseGuid(e->provider_guid, &prov_guid);

  SIZE_T prov_bytes = (wcslen(e->provider) + 1) * sizeof(WCHAR);
  SIZE_T chan_bytes = (wcslen(e->channel) + 1) * sizeof(WCHAR);
  SIZE_T comp_bytes = (wcslen(comp) + 1) * sizeof(WCHAR);
  SIZE_T guid_bytes = has_guid ? sizeof(GUID) : 0;
  DWORD need = (DWORD)(18 * sizeof(EVT_VARIANT) + guid_bytes +
                       prov_bytes + chan_bytes + comp_bytes);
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
  if (has_guid) {
    memcpy(tail, &prov_guid, sizeof(GUID));
    v[1].Type = 15;
    v[1].Pointer = tail;
    tail += sizeof(GUID);
  }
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
  v[6].UInt32Val = e->opcode;
  v[7].Type = 21;
  v[7].UInt64Val = e->keywords ? e->keywords : 0x8000000000000000ull;
  v[8].Type = 17;
  v[8].UInt64Val = e->time_ft;
  v[9].Type = 10;
  v[9].UInt64Val = e->record_id;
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
  v[17].UInt32Val = e->version;
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

static BOOL extract_data_item(
  LPCWSTR xml, LPCWSTR want_name, DWORD want_idx, WCHAR *out, DWORD cap
)
{
  LPCWSTR p = xml;
  DWORD idx = 0;
  while (p && *p) {
    LPCWSTR tag = wcsstr(p, L"<Data");
    if (!tag) {
      return FALSE;
    }
    LPCWSTR gt = wcschr(tag, L'>');
    if (!gt) {
      return FALSE;
    }
    LPCWSTR close = wcsstr(gt + 1, L"</Data>");
    if (!close) {
      return FALSE;
    }

    BOOL match = FALSE;
    if (want_name) {
      LPCWSTR np = wcsstr(tag, L"Name=");
      if (np && np < gt) {
        np += 5;
        if (*np == L'\'' || *np == L'"') {
          WCHAR q = *np++;
          LPCWSTR ne = wcschr(np, q);
          if (ne && ne < gt) {
            SIZE_T nlen = (SIZE_T)(ne - np);
            if (wcslen(want_name) == nlen && !_wcsnicmp(want_name, np, nlen)) {
              match = TRUE;
            }
          }
        }
      }
    }
    else if (idx == want_idx) {
      match = TRUE;
    }

    if (match) {
      SIZE_T vlen = (SIZE_T)(close - (gt + 1));
      if (vlen >= cap) {
        vlen = cap - 1;
      }
      memcpy(out, gt + 1, vlen * sizeof(WCHAR));
      out[vlen] = 0;
      return TRUE;
    }
    idx++;
    p = close + 7;
  }
  return FALSE;
}

static BOOL render_event_user_values(
  const EVENT_STATE *ev, DWORD size, PVOID buffer, PDWORD used, PDWORD count
)
{
  const WEVT_EVENT_REC *e = &ev->rec;
  WCHAR vals[16][128];
  DWORD n = 0;
  while (n < 16 && extract_data_item(e->event_data, nullptr, n, vals[n], 128)) {
    n++;
  }

  SIZE_T extra = 0;
  for (DWORD i = 0; i < n; i++) {
    extra += (wcslen(vals[i]) + 1) * sizeof(WCHAR);
  }

  DWORD need = (DWORD)(n * sizeof(EVT_VARIANT) + extra);
  if (used) {
    *used = need;
  }
  if (count) {
    *count = n;
  }
  if (size < need || (!buffer && need > 0)) {
    return EvtFail(ERROR_INSUFFICIENT_BUFFER);
  }

  if (n > 0) {
    EVT_VARIANT *v = (EVT_VARIANT *)buffer;
    memset(v, 0, n * sizeof(EVT_VARIANT));
    BYTE *tail = (BYTE *)(v + n);
    for (DWORD i = 0; i < n; i++) {
      SIZE_T bytes = (wcslen(vals[i]) + 1) * sizeof(WCHAR);
      memcpy(tail, vals[i], bytes);
      v[i].Type = 1;
      v[i].Pointer = tail;
      tail += bytes;
    }
  }
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

static BOOL render_event_custom_values(
  const CONTEXT_STATE *cs, const EVENT_STATE *ev, DWORD size, PVOID buffer,
  PDWORD used, PDWORD count
)
{
  const WEVT_EVENT_REC *e = &ev->rec;
  WCHAR comp[64] = {};
  if (e->computer[0]) {
    copy_wstr(comp, RTL_NUMBER_OF(comp), e->computer);
  }
  else {
    computer_name(comp);
  }
  GUID prov_guid = {};
  BOOL has_guid = EvtParseGuid(e->provider_guid, &prov_guid);

  DWORD n = cs->path_count;
  const BYTE *base = (const BYTE *)cs;
  SIZE_T extra = 0;
  for (DWORD i = 0; i < n; i++) {
    LPCWSTR path = (LPCWSTR)(base + cs->path_offsets[i]);
    if (wcsstr(path, L"Provider/@Name")) {
      extra += (wcslen(e->provider) + 1) * sizeof(WCHAR);
    }
    else if (wcsstr(path, L"Provider/@Guid")) {
      extra += has_guid ? sizeof(GUID) : 0;
    }
    else if (wcsstr(path, L"Channel")) {
      extra += (wcslen(e->channel) + 1) * sizeof(WCHAR);
    }
    else if (wcsstr(path, L"Computer")) {
      extra += (wcslen(comp) + 1) * sizeof(WCHAR);
    }
    else if (wcsstr(path, L"EventData/Data")) {
      WCHAR tmp[128] = {};
      LPCWSTR nm = wcsstr(path, L"@Name=");
      BOOL ok = FALSE;
      if (nm) {
        nm += 6;
        if (*nm == L'\'' || *nm == L'"') {
          WCHAR q = *nm++;
          LPCWSTR ne = wcschr(nm, q);
          if (ne) {
            WCHAR key[64] = {};
            SIZE_T kl = (SIZE_T)(ne - nm);
            if (kl >= 64) {
              kl = 63;
            }
            memcpy(key, nm, kl * sizeof(WCHAR));
            ok = extract_data_item(e->event_data, key, 0, tmp, 128);
          }
        }
      }
      else {
        DWORD idx = 0;
        LPCWSTR lb = wcschr(path, L'[');
        if (lb && lb[1] >= L'1' && lb[1] <= L'9') {
          idx = (DWORD)(lb[1] - L'1');
        }
        ok = extract_data_item(e->event_data, nullptr, idx, tmp, 128);
      }
      if (ok) {
        extra += (wcslen(tmp) + 1) * sizeof(WCHAR);
      }
    }
  }

  DWORD need = (DWORD)(n * sizeof(EVT_VARIANT) + extra);
  if (used) {
    *used = need;
  }
  if (count) {
    *count = n;
  }
  if (size < need || (!buffer && need > 0)) {
    return EvtFail(ERROR_INSUFFICIENT_BUFFER);
  }

  EVT_VARIANT *v = (EVT_VARIANT *)buffer;
  if (n > 0) {
    memset(v, 0, n * sizeof(EVT_VARIANT));
  }
  BYTE *tail = (BYTE *)(v + n);

  for (DWORD i = 0; i < n; i++) {
    LPCWSTR path = (LPCWSTR)(base + cs->path_offsets[i]);
    if (wcsstr(path, L"Provider/@Name")) {
      SIZE_T bytes = (wcslen(e->provider) + 1) * sizeof(WCHAR);
      memcpy(tail, e->provider, bytes);
      v[i].Type = 1;
      v[i].Pointer = tail;
      tail += bytes;
    }
    else if (wcsstr(path, L"Provider/@Guid")) {
      if (has_guid) {
        memcpy(tail, &prov_guid, sizeof(GUID));
        v[i].Type = 15;
        v[i].Pointer = tail;
        tail += sizeof(GUID);
      }
    }
    else if (wcsstr(path, L"EventID")) {
      v[i].Type = 6;
      v[i].UInt32Val = e->event_id;
    }
    else if (wcsstr(path, L"Level")) {
      v[i].Type = 4;
      v[i].UInt32Val = e->level;
    }
    else if (wcsstr(path, L"Task")) {
      v[i].Type = 6;
      v[i].UInt32Val = e->task;
    }
    else if (wcsstr(path, L"Opcode")) {
      v[i].Type = 4;
      v[i].UInt32Val = e->opcode;
    }
    else if (wcsstr(path, L"Keywords")) {
      v[i].Type = 21;
      v[i].UInt64Val = e->keywords ? e->keywords : 0x8000000000000000ull;
    }
    else if (wcsstr(path, L"TimeCreated")) {
      v[i].Type = 17;
      v[i].UInt64Val = e->time_ft;
    }
    else if (wcsstr(path, L"EventRecordID")) {
      v[i].Type = 10;
      v[i].UInt64Val = e->record_id;
    }
    else if (wcsstr(path, L"ProcessID")) {
      v[i].Type = 8;
      v[i].UInt32Val = e->pid;
    }
    else if (wcsstr(path, L"ThreadID")) {
      v[i].Type = 8;
      v[i].UInt32Val = e->tid;
    }
    else if (wcsstr(path, L"Channel")) {
      SIZE_T bytes = (wcslen(e->channel) + 1) * sizeof(WCHAR);
      memcpy(tail, e->channel, bytes);
      v[i].Type = 1;
      v[i].Pointer = tail;
      tail += bytes;
    }
    else if (wcsstr(path, L"Computer")) {
      SIZE_T bytes = (wcslen(comp) + 1) * sizeof(WCHAR);
      memcpy(tail, comp, bytes);
      v[i].Type = 1;
      v[i].Pointer = tail;
      tail += bytes;
    }
    else if (wcsstr(path, L"EventData/Data")) {
      WCHAR tmp[128] = {};
      LPCWSTR nm = wcsstr(path, L"@Name=");
      BOOL ok = FALSE;
      if (nm) {
        nm += 6;
        if (*nm == L'\'' || *nm == L'"') {
          WCHAR q = *nm++;
          LPCWSTR ne = wcschr(nm, q);
          if (ne) {
            WCHAR key[64] = {};
            SIZE_T kl = (SIZE_T)(ne - nm);
            if (kl >= 64) {
              kl = 63;
            }
            memcpy(key, nm, kl * sizeof(WCHAR));
            ok = extract_data_item(e->event_data, key, 0, tmp, 128);
          }
        }
      }
      else {
        DWORD idx = 0;
        LPCWSTR lb = wcschr(path, L'[');
        if (lb && lb[1] >= L'1' && lb[1] <= L'9') {
          idx = (DWORD)(lb[1] - L'1');
        }
        ok = extract_data_item(e->event_data, nullptr, idx, tmp, 128);
      }
      if (ok) {
        SIZE_T bytes = (wcslen(tmp) + 1) * sizeof(WCHAR);
        memcpy(tail, tmp, bytes);
        v[i].Type = 1;
        v[i].Pointer = tail;
        tail += bytes;
      }
    }
  }
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

BOOL EvtGetBootEventInfo(
  EVT_HANDLE event, LPCWSTR *channel, LPCWSTR *provider,
  LPCWSTR *provider_guid, DWORD *event_id, BYTE *level, WORD *task,
  ULONGLONG *record_id, WCHAR *data_buf, DWORD data_cap
)
{
  OBJECT *eo = EvtLookupObject(event, OBJ_EVENT);
  if (!eo || !eo->data) {
    return FALSE;
  }
  const EVENT_STATE *es = (const EVENT_STATE *)eo->data;
  const WEVT_EVENT_REC *e = &es->rec;
  if (channel) {
    *channel = e->channel;
  }
  if (provider) {
    *provider = e->provider;
  }
  if (provider_guid) {
    *provider_guid = e->provider_guid;
  }
  if (event_id) {
    *event_id = e->event_id;
  }
  if (level) {
    *level = e->level;
  }
  if (task) {
    *task = e->task;
  }
  if (record_id) {
    *record_id = e->record_id;
  }
  if (data_buf && data_cap) {
    copy_wstr(data_buf, data_cap, e->event_data);
  }
  return TRUE;
}

BOOL EvtRenderEventXmlHandle(
  EVT_HANDLE event, DWORD size, PVOID buffer, PDWORD used, PDWORD count
)
{
  OBJECT *eo = EvtLookupObject(event, OBJ_EVENT);
  if (!eo || !eo->data) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  return render_event_xml(
    (const EVENT_STATE *)eo->data, size, buffer, used, count
  );
}

UINT EvtBootEventCount(void)
{
  return (UINT)RTL_NUMBER_OF(g_boot_events);
}

BOOL EvtGetBootEventByIndex(
  UINT idx, LPCWSTR *channel, LPCWSTR *provider, DWORD *event_id, BYTE *level,
  WORD *task
)
{
  if (idx >= RTL_NUMBER_OF(g_boot_events)) {
    return FALSE;
  }
  const BOOT_EVENT *e = &g_boot_events[idx];
  if (channel) {
    *channel = e->channel;
  }
  if (provider) {
    *provider = e->provider;
  }
  if (event_id) {
    *event_id = e->event_id;
  }
  if (level) {
    *level = e->level;
  }
  if (task) {
    *task = e->task;
  }
  return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
  (void)module;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static SRWLOCK g_lock = SRWLOCK_INIT;
static OBJECT g_objects[MAX_OBJECTS];

EVT_HANDLE EvtCreateObject(KIND kind, BOOL remote)
{
  EVT_HANDLE handle = nullptr;
  AcquireSRWLockExclusive(&g_lock);
  for (UINT i = 0; i < MAX_OBJECTS; i++) {
    if (g_objects[i].kind == OBJ_FREE) {
      g_objects[i].kind = kind;
      g_objects[i].remote = remote;
      handle = (EVT_HANDLE)(ULONG_PTR)(i + 1);
      break;
    }
  }
  ReleaseSRWLockExclusive(&g_lock);
  if (!handle) {
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
  }
  return handle;
}

OBJECT *EvtLookupObject(EVT_HANDLE handle, KIND kind)
{
  ULONG_PTR slot = (ULONG_PTR)handle;
  if (!slot || slot > MAX_OBJECTS) {
    return nullptr;
  }
  OBJECT *object = &g_objects[slot - 1];
  if (object->kind == OBJ_FREE || (kind != OBJ_FREE && object->kind != kind)) {
    return nullptr;
  }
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
  L"EventLog",
  L"Microsoft-Windows-User Profiles Service",
  L"Microsoft-Windows-Security-SPP",
};

const UINT g_evt_publisher_count = RTL_NUMBER_OF(g_evt_publishers);

int EvtFindPublisher(LPCWSTR name)
{
  if (!name || !*name) {
    return -1;
  }
  for (UINT i = 0; i < g_evt_publisher_count; i++) {
    if (!_wcsicmp(name, g_evt_publishers[i])) {
      return (int)i;
    }
  }
  return -1;
}

LPCWSTR EvtPublisherGuid(int index)
{
  if (index < 0 || (UINT)index >= g_evt_publisher_count) {
    return L"{00000000-0000-0000-0000-000000000000}";
  }
  LPCWSTR name = g_evt_publishers[index];
  for (UINT i = 0; i < RTL_NUMBER_OF(g_boot_events); i++) {
    if (!_wcsicmp(g_boot_events[i].provider, name)) {
      return g_boot_events[i].provider_guid;
    }
  }
  return L"{fc65ddd8-d6ef-4962-83d5-6e5cfe9ce148}";
}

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

static void keep_path(EVT_HANDLE handle, LPCWSTR path, BOOL file)
{
  OBJECT *object = EvtLookupObject(handle, OBJ_FREE);
  if (!object || !path) {
    return;
  }
  SIZE_T size = (wcslen(path) + 1) * sizeof(WCHAR);
  object->path = HeapAlloc(GetProcessHeap(), 0, size);
  if (object->path) {
    memcpy(object->path, path, size);
  }
  object->file = file;
}

DWORD EvtCheckSession(EVT_HANDLE session)
{
  if (!session) {
    return ERROR_SUCCESS;
  }
  OBJECT *object = EvtLookupObject(session, OBJ_SESSION);
  if (!object) {
    return ERROR_INVALID_HANDLE;
  }
  return object->remote ? RPC_S_SERVER_UNAVAILABLE : ERROR_SUCCESS;
}

DWORD EvtCheckSource(LPCWSTR path, BOOL file)
{
  if (file) {
    if (!path) {
      return ERROR_INVALID_PARAMETER;
    }
    return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES
             ? GetLastError()
             : ERROR_SUCCESS;
  }
  if (path && !known_channel(path)) {
    return ERROR_EVT_CHANNEL_NOT_FOUND;
  }
  return ERROR_SUCCESS;
}

EVT_HANDLE WINAPI EvtOpenSession(
  int login_class, PVOID login, DWORD timeout, DWORD flags
)
{
  (void)timeout;
  if (!login || flags || login_class != 1) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  return EvtCreateObject(OBJ_SESSION, TRUE);
}

static void query_append_rec(QUERY_STATE *qs, const WEVT_EVENT_REC *rec)
{
  for (DWORD j = 0; j < qs->count; j++) {
    if (qs->items[j].record_id == rec->record_id &&
        !_wcsicmp(qs->items[j].channel, rec->channel)) {
      return;
    }
  }
  if (qs->count == qs->cap) {
    DWORD ncap = qs->cap ? qs->cap * 2u : 32u;
    WEVT_EVENT_REC *grown = qs->items
      ? HeapReAlloc(GetProcessHeap(), 0, qs->items, ncap * sizeof(*grown))
      : HeapAlloc(GetProcessHeap(), 0, ncap * sizeof(*grown));
    if (!grown) {
      return;
    }
    qs->items = grown;
    qs->cap = ncap;
  }
  qs->items[qs->count++] = *rec;
}

static void append_matching_events(
  QUERY_STATE *qs, LPCWSTR chan, LPCWSTR xpath
)
{
  WEVT_EVENT_REC *items = nullptr;
  DWORD cnt = 0;
  if (wevt_rpc_query(chan, &items, &cnt)) {
    for (DWORD i = 0; i < cnt; i++) {
      if (match_xpath_rec(&items[i], xpath)) {
        query_append_rec(qs, &items[i]);
      }
    }
    HeapFree(GetProcessHeap(), 0, items);
    return;
  }
  for (UINT i = 0; i < RTL_NUMBER_OF(g_boot_events); i++) {
    if (chan && *chan && _wcsicmp(g_boot_events[i].channel, chan) != 0) {
      continue;
    }
    WEVT_EVENT_REC rec;
    boot_event_to_rec(i, &rec);
    if (match_xpath_rec(&rec, xpath)) {
      query_append_rec(qs, &rec);
    }
  }
}

static DWORD parse_query_list(
  QUERY_STATE *qs, LPCWSTR xml, BOOL tolerate, WCHAR *first_chan,
  DWORD first_cap
)
{
  if (!xml) {
    return ERROR_EVT_INVALID_QUERY;
  }
  LPCWSTR p = xml;
  BOOL found_select = FALSE;
  while (p && *p) {
    LPCWSTR sel = wcsstr(p, L"<Select");
    if (!sel) {
      break;
    }
    LPCWSTR gt = wcschr(sel, L'>');
    if (!gt) {
      return ERROR_EVT_INVALID_QUERY;
    }
    LPCWSTR close = wcsstr(gt + 1, L"</Select>");
    if (!close) {
      return ERROR_EVT_INVALID_QUERY;
    }

    WCHAR chan[128] = {};
    LPCWSTR pa = wcsstr(sel, L"Path=");
    if (pa && pa < gt) {
      pa += 5;
      if (*pa == L'\'' || *pa == L'"') {
        WCHAR q = *pa++;
        LPCWSTR pe = wcschr(pa, q);
        if (pe && pe < gt) {
          SIZE_T cl = (SIZE_T)(pe - pa);
          if (cl >= RTL_NUMBER_OF(chan)) {
            cl = RTL_NUMBER_OF(chan) - 1;
          }
          memcpy(chan, pa, cl * sizeof(WCHAR));
        }
      }
    }

    if (chan[0] && EvtFindChannel(chan) < 0) {
      if (!tolerate) {
        return ERROR_EVT_CHANNEL_NOT_FOUND;
      }
    }
    else {
      if (chan[0] && first_chan && !first_chan[0]) {
        copy_wstr(first_chan, first_cap, chan);
      }
      WCHAR expr[512] = {};
      SIZE_T el = (SIZE_T)(close - (gt + 1));
      if (el >= RTL_NUMBER_OF(expr)) {
        el = RTL_NUMBER_OF(expr) - 1;
      }
      memcpy(expr, gt + 1, el * sizeof(WCHAR));
      append_matching_events(qs, chan[0] ? chan : nullptr, expr);
    }

    found_select = TRUE;
    p = close + 9;
  }
  return found_select ? ERROR_SUCCESS : ERROR_EVT_INVALID_QUERY;
}

static void extract_first_select(
  LPCWSTR xml, WCHAR *chan_out, DWORD chan_cap, WCHAR *xpath_out,
  DWORD xpath_cap
)
{
  if (chan_out && chan_cap) {
    chan_out[0] = 0;
  }
  if (xpath_out && xpath_cap) {
    xpath_out[0] = 0;
  }
  if (!xml) {
    return;
  }
  LPCWSTR sel = wcsstr(xml, L"<Select");
  if (!sel) {
    return;
  }
  LPCWSTR gt = wcschr(sel, L'>');
  if (!gt) {
    return;
  }
  LPCWSTR close = wcsstr(gt + 1, L"</Select>");
  if (!close) {
    return;
  }
  if (chan_out && chan_cap) {
    LPCWSTR pa = wcsstr(sel, L"Path=");
    if (pa && pa < gt) {
      pa += 5;
      if (*pa == L'\'' || *pa == L'"') {
        WCHAR q = *pa++;
        LPCWSTR pe = wcschr(pa, q);
        if (pe && pe < gt) {
          SIZE_T cl = (SIZE_T)(pe - pa);
          if (cl >= chan_cap) {
            cl = chan_cap - 1;
          }
          memcpy(chan_out, pa, cl * sizeof(WCHAR));
          chan_out[cl] = 0;
        }
      }
    }
  }
  if (xpath_out && xpath_cap) {
    SIZE_T el = (SIZE_T)(close - (gt + 1));
    if (el >= xpath_cap) {
      el = xpath_cap - 1;
    }
    memcpy(xpath_out, gt + 1, el * sizeof(WCHAR));
    xpath_out[el] = 0;
  }
}

EVT_HANDLE WINAPI EvtQuery(
  EVT_HANDLE session, LPCWSTR path, LPCWSTR query, DWORD flags
)
{
  if (!flags || (flags & ~0x1303u)) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  if ((flags & 3) == 3 || (flags & 0x300) == 0x300) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  EvtEnsureLogsDir();
  DWORD error = EvtCheckSession(session);
  BOOL is_file = (flags & EvtQueryFilePath) != 0;
  if (!error) {
    error = EvtCheckSource(path, is_file);
  }
  if (error) {
    return EvtFailHandle(error);
  }

  BOOL is_qlist = query && wcsstr(query, L"<QueryList") != nullptr;
  if (!path && !is_file && !is_qlist) {
    return EvtFailHandle(ERROR_EVT_INVALID_QUERY);
  }

  QUERY_STATE *qs = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*qs));
  if (!qs) {
    return EvtFailHandle(ERROR_OUTOFMEMORY);
  }
  qs->channel = (!is_file && path) ? EvtFindChannel(path) : -1;
  qs->reverse = (flags & EvtQueryReverseDirection) != 0;

  WCHAR qlist_chan[128] = {};
  if (is_file) {
    WEVT_EVENT_REC *file_recs = nullptr;
    DWORD file_cnt = 0;
    WCHAR file_xpath[512] = {};
    LPCWSTR eff_xpath = query;
    if (is_qlist) {
      extract_first_select(
        query, nullptr, 0, file_xpath, RTL_NUMBER_OF(file_xpath)
      );
      eff_xpath = file_xpath;
    }
    if (evtx_load_file(path, &file_recs, &file_cnt)) {
      for (DWORD i = 0; i < file_cnt; i++) {
        if (match_xpath_rec(&file_recs[i], eff_xpath)) {
          query_append_rec(qs, &file_recs[i]);
        }
      }
      HeapFree(GetProcessHeap(), 0, file_recs);
    }
  }
  else if (is_qlist) {
    DWORD qerr = parse_query_list(
      qs, query, (flags & EvtQueryTolerateQueryErrors) != 0,
      qlist_chan, RTL_NUMBER_OF(qlist_chan)
    );
    if (qerr) {
      HeapFree(GetProcessHeap(), 0, qs->items);
      HeapFree(GetProcessHeap(), 0, qs);
      return EvtFailHandle(qerr);
    }
    if (qlist_chan[0]) {
      qs->channel = EvtFindChannel(qlist_chan);
    }
  }
  else if (path) {
    append_matching_events(qs, path, query);
  }

  if (qs->reverse && qs->count > 1) {
    for (DWORD i = 0; i < qs->count / 2; i++) {
      WEVT_EVENT_REC tmp = qs->items[i];
      qs->items[i] = qs->items[qs->count - 1 - i];
      qs->items[qs->count - 1 - i] = tmp;
    }
  }

  EVT_HANDLE handle = EvtCreateObject(OBJ_RESULTS, FALSE);
  if (!handle) {
    HeapFree(GetProcessHeap(), 0, qs->items);
    HeapFree(GetProcessHeap(), 0, qs);
    return nullptr;
  }
  keep_path(
    handle, path ? path : (qlist_chan[0] ? qlist_chan : nullptr), is_file
  );
  OBJECT *obj = EvtLookupObject(handle, OBJ_RESULTS);
  if (obj) {
    obj->data = qs;
  }
  SetLastError(ERROR_SUCCESS);
  return handle;
}

static EVT_HANDLE make_event_handle(const WEVT_EVENT_REC *rec)
{
  EVT_HANDLE eh = EvtCreateObject(OBJ_EVENT, FALSE);
  if (!eh) {
    return nullptr;
  }
  OBJECT *eo = EvtLookupObject(eh, OBJ_EVENT);
  EVENT_STATE *es = HeapAlloc(GetProcessHeap(), 0, sizeof(*es));
  if (!eo || !es) {
    HeapFree(GetProcessHeap(), 0, es);
    EvtClose(eh);
    return nullptr;
  }
  es->rec = *rec;
  eo->data = es;
  return eh;
}

static void sub_enqueue_rec(SUB_STATE *sub, const WEVT_EVENT_REC *rec)
{
  AcquireSRWLockExclusive(&sub->lock);
  if (sub->q_head > 0 && sub->q_head == sub->q_count) {
    sub->q_head = 0;
    sub->q_count = 0;
  }
  if (sub->q_count == sub->q_cap) {
    DWORD live = sub->q_count - sub->q_head;
    if (sub->q_head > 0 && live < sub->q_cap) {
      memmove(sub->queue, sub->queue + sub->q_head, live * sizeof(*sub->queue));
      sub->q_head = 0;
      sub->q_count = live;
    }
    else {
      DWORD ncap = sub->q_cap ? sub->q_cap * 2u : 16u;
      WEVT_EVENT_REC *grown = sub->queue
        ? HeapReAlloc(GetProcessHeap(), 0, sub->queue, ncap * sizeof(*grown))
        : HeapAlloc(GetProcessHeap(), 0, ncap * sizeof(*grown));
      if (!grown) {
        ReleaseSRWLockExclusive(&sub->lock);
        return;
      }
      sub->queue = grown;
      sub->q_cap = ncap;
    }
  }
  sub->queue[sub->q_count++] = *rec;
  if (sub->signal) {
    SetEvent(sub->signal);
  }
  if (sub->item_event) {
    SetEvent(sub->item_event);
  }
  ReleaseSRWLockExclusive(&sub->lock);
}

static void sub_deliver_batch(
  SUB_STATE *sub, const WEVT_EVENT_REC *items, DWORD cnt
)
{
  for (DWORD i = 0; i < cnt && !sub->cancelled; i++) {
    if (items[i].record_id > sub->last_record_id) {
      sub->last_record_id = items[i].record_id;
    }
    if (!match_xpath_rec(&items[i], sub->xpath)) {
      continue;
    }
    if (sub->callback) {
      EVT_HANDLE eh = make_event_handle(&items[i]);
      if (eh) {
        sub->callback(1, sub->context, eh);
        EvtClose(eh);
      }
    }
    else {
      sub_enqueue_rec(sub, &items[i]);
    }
  }
}

static DWORD WINAPI sub_watcher_thread(LPVOID param)
{
  SUB_STATE *sub = (SUB_STATE *)param;
  while (!sub->cancelled) {
    if (!sub->rpc_ready) {
      if (!wevt_rpc_register_sub(
            sub->channel[0] ? sub->channel : nullptr,
            sub->bookmark_xml[0] ? sub->bookmark_xml : nullptr,
            sub->origin, &sub->rpc_bind, sub->rpc_sub, sub->rpc_ctrl
          )) {
        Sleep(200);
        continue;
      }
      sub->rpc_ready = TRUE;
    }
    WEVT_EVENT_REC *items = nullptr;
    DWORD cnt = 0;
    DWORD st = 0;
    BOOL ok = wevt_rpc_sub_next(
      sub->rpc_bind, sub->rpc_sub, 300u, &items, &cnt, &st
    );
    if (sub->cancelled) {
      HeapFree(GetProcessHeap(), 0, items);
      break;
    }
    if (ok && cnt && items) {
      sub_deliver_batch(sub, items, cnt);
    }
    else if (!ok) {
      wevt_rpc_close_ctx(sub->rpc_bind, sub->rpc_sub);
      wevt_rpc_close_ctx(sub->rpc_bind, sub->rpc_ctrl);
      wevt_rpc_unbind(&sub->rpc_bind);
      sub->rpc_ready = FALSE;
      Sleep(200);
    }
    HeapFree(GetProcessHeap(), 0, items);
  }
  if (sub->rpc_ready) {
    wevt_rpc_close_ctx(sub->rpc_bind, sub->rpc_sub);
    wevt_rpc_close_ctx(sub->rpc_bind, sub->rpc_ctrl);
    wevt_rpc_unbind(&sub->rpc_bind);
    sub->rpc_ready = FALSE;
  }
  return 0;
}

BOOL WINAPI EvtNext(
  EVT_HANDLE results, DWORD size, PEVT_HANDLE events, DWORD timeout,
  DWORD flags, PDWORD returned
)
{
  (void)flags;
  if (!returned || (size && !events)) {
    return EvtFail(ERROR_INVALID_PARAMETER);
  }
  *returned = 0;

  OBJECT *obj = EvtLookupObject(results, OBJ_RESULTS);
  if (!obj) {
    OBJECT *so = EvtLookupObject(results, OBJ_SUBSCRIPTION);
    if (!so || !so->data) {
      return EvtFail(ERROR_INVALID_HANDLE);
    }
    SUB_STATE *sub = (SUB_STATE *)so->data;
    DWORD out = 0;
    for (;;) {
      AcquireSRWLockExclusive(&sub->lock);
      while (out < size && sub->q_head < sub->q_count) {
        EVT_HANDLE eh = make_event_handle(&sub->queue[sub->q_head]);
        if (!eh) {
          break;
        }
        sub->q_head++;
        events[out++] = eh;
      }
      if (sub->q_head == sub->q_count) {
        sub->q_head = 0;
        sub->q_count = 0;
        if (sub->item_event) {
          ResetEvent(sub->item_event);
        }
      }
      ReleaseSRWLockExclusive(&sub->lock);
      if (out || !timeout || sub->cancelled || !sub->item_event) {
        break;
      }
      DWORD wait_ms = timeout == INFINITE ? 500u : timeout;
      DWORD wr = WaitForSingleObject(sub->item_event, wait_ms);
      if (wr != WAIT_OBJECT_0) {
        if (timeout != INFINITE) {
          break;
        }
      }
    }
    *returned = out;
    if (!out) {
      return EvtFail(ERROR_NO_MORE_ITEMS);
    }
    SetLastError(ERROR_SUCCESS);
    return TRUE;
  }

  QUERY_STATE *qs = (QUERY_STATE *)obj->data;
  if (!qs || qs->pos >= qs->count) {
    return EvtFail(ERROR_NO_MORE_ITEMS);
  }
  DWORD out = 0;
  while (out < size && qs->pos < qs->count) {
    EVT_HANDLE eh = make_event_handle(&qs->items[qs->pos]);
    if (!eh) {
      break;
    }
    qs->pos++;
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
  DWORD flags
)
{
  (void)timeout;
  OBJECT *obj = EvtLookupObject(results, OBJ_RESULTS);
  if (!obj) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  OBJECT *bo = bookmark ? EvtLookupObject(bookmark, OBJ_BOOKMARK) : nullptr;
  if (bookmark && !bo) {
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
    else if (origin == 4 && bo && bo->data) {
      const BOOKMARK_STATE *bs = (const BOOKMARK_STATE *)bo->data;
      if (bs->has_entry) {
        for (DWORD i = 0; i < qs->count; i++) {
          if (qs->items[i].record_id == bs->record_id &&
              (!bs->channel[0] ||
               !_wcsicmp(qs->items[i].channel, bs->channel))) {
            base = (LONGLONG)i;
            break;
          }
        }
      }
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
  if (object->kind == OBJ_RESULTS && object->data) {
    QUERY_STATE *qs = (QUERY_STATE *)object->data;
    HeapFree(GetProcessHeap(), 0, qs->items);
    HeapFree(GetProcessHeap(), 0, qs);
  }
  else if (object->kind == OBJ_SUBSCRIPTION && object->data) {
    SUB_STATE *sub = (SUB_STATE *)object->data;
    InterlockedExchange(&sub->cancelled, 1);
    if (sub->item_event) {
      SetEvent(sub->item_event);
    }
    if (sub->thread) {
      WaitForSingleObject(sub->thread, 1500);
      CloseHandle(sub->thread);
    }
    else if (sub->rpc_ready) {
      wevt_rpc_close_ctx(sub->rpc_bind, sub->rpc_sub);
      wevt_rpc_close_ctx(sub->rpc_bind, sub->rpc_ctrl);
      wevt_rpc_unbind(&sub->rpc_bind);
      sub->rpc_ready = FALSE;
    }
    if (sub->item_event) {
      CloseHandle(sub->item_event);
    }
    HeapFree(GetProcessHeap(), 0, sub->queue);
    HeapFree(GetProcessHeap(), 0, sub);
  }
  else {
    HeapFree(GetProcessHeap(), 0, object->data);
  }
  HeapFree(GetProcessHeap(), 0, object->path);
  AcquireSRWLockExclusive(&g_lock);
  memset(object, 0, sizeof(*object));
  ReleaseSRWLockExclusive(&g_lock);
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

BOOL WINAPI EvtCancel(EVT_HANDLE handle)
{
  if (handle) {
    OBJECT *obj = EvtLookupObject(handle, OBJ_FREE);
    if (!obj) {
      return EvtFail(ERROR_INVALID_HANDLE);
    }
    if (obj->kind == OBJ_SUBSCRIPTION && obj->data) {
      SUB_STATE *sub = (SUB_STATE *)obj->data;
      InterlockedExchange(&sub->cancelled, 1);
      if (sub->item_event) {
        SetEvent(sub->item_event);
      }
    }
  }
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

EVT_HANDLE WINAPI EvtCreateRenderContext(
  DWORD count, LPCWSTR *paths, DWORD flags
)
{
  if (flags > EvtRenderContextUser) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }
  if (flags != EvtRenderContextValues ? (paths || count) : (count && !paths)) {
    return EvtFailHandle(ERROR_INVALID_PARAMETER);
  }

  SIZE_T hdr_size = sizeof(CONTEXT_STATE) +
                    (count > 1 ? (count - 1) * sizeof(DWORD) : 0);
  SIZE_T str_bytes = 0;
  if (flags == EvtRenderContextValues && count) {
    for (DWORD i = 0; i < count; i++) {
      if (!paths[i]) {
        return EvtFailHandle(ERROR_INVALID_PARAMETER);
      }
      str_bytes += (wcslen(paths[i]) + 1) * sizeof(WCHAR);
    }
  }

  CONTEXT_STATE *cs =
    HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, hdr_size + str_bytes);
  if (!cs) {
    return EvtFailHandle(ERROR_OUTOFMEMORY);
  }
  cs->flags = flags;
  if (flags == EvtRenderContextValues && count) {
    cs->path_count = count;
    SIZE_T off = hdr_size;
    BYTE *base = (BYTE *)cs;
    for (DWORD i = 0; i < count; i++) {
      SIZE_T bytes = (wcslen(paths[i]) + 1) * sizeof(WCHAR);
      cs->path_offsets[i] = (DWORD)off;
      memcpy(base + off, paths[i], bytes);
      off += bytes;
    }
  }

  EVT_HANDLE h = EvtCreateObject(OBJ_CONTEXT, FALSE);
  if (!h) {
    HeapFree(GetProcessHeap(), 0, cs);
    return nullptr;
  }
  OBJECT *obj = EvtLookupObject(h, OBJ_CONTEXT);
  if (obj) {
    obj->data = cs;
  }
  return h;
}

BOOL WINAPI EvtRender(
  EVT_HANDLE context, EVT_HANDLE fragment, DWORD flags, DWORD size,
  PVOID buffer, PDWORD used, PDWORD count
)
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
      return render_event_user_values(
        (const EVENT_STATE *)eo->data, size, buffer, used, count
      );
    }
    if (cs && cs->flags == EvtRenderContextValues && cs->path_count > 0) {
      return render_event_custom_values(
        cs, (const EVENT_STATE *)eo->data, size, buffer, used, count
      );
    }
    return render_event_values(
      (const EVENT_STATE *)eo->data, size, buffer, used, count
    );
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
      (const EVENT_STATE *)eo->data, size, buffer, used, count
    );
  }
  OBJECT *bo = EvtLookupObject(fragment, OBJ_BOOKMARK);
  if (!bo) {
    return EvtFail(ERROR_INVALID_HANDLE);
  }
  const BOOKMARK_STATE *bs = (const BOOKMARK_STATE *)bo->data;
  WCHAR xml[512] = {};
  int n;
  if (bs && bs->has_entry && bs->channel[0]) {
    n = _snwprintf(
      xml, RTL_NUMBER_OF(xml) - 1,
      L"<BookmarkList>\r\n"
      L"  <Bookmark Channel='%ls' RecordId='%llu' IsCurrent='true'/>\r\n"
      L"</BookmarkList>",
      bs->channel, (unsigned long long)bs->record_id
    );
  }
  else {
    n = _snwprintf(
      xml, RTL_NUMBER_OF(xml) - 1, L"<BookmarkList>\r\n</BookmarkList>"
    );
  }
  if (n < 0) {
    return EvtFail(ERROR_INSUFFICIENT_BUFFER);
  }
  DWORD need = (DWORD)((n + 1) * sizeof(WCHAR));
  if (used) {
    *used = need;
  }
  if (count) {
    *count = (bs && bs->has_entry) ? 1 : 0;
  }
  if (size < need || !buffer) {
    return EvtFail(ERROR_INSUFFICIENT_BUFFER);
  }
  memcpy(buffer, xml, need);
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

EVT_HANDLE WINAPI EvtCreateBookmark(LPCWSTR xml)
{
  EVT_HANDLE h = EvtCreateObject(OBJ_BOOKMARK, FALSE);
  if (!h) {
    return nullptr;
  }
  OBJECT *obj = EvtLookupObject(h, OBJ_BOOKMARK);
  BOOKMARK_STATE *bs =
    HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*bs));
  if (obj && bs) {
    if (xml && *xml) {
      LPCWSTR ch = wcsstr(xml, L"Channel=");
      if (ch) {
        ch += 8;
        if (*ch == L'\'' || *ch == L'"') {
          WCHAR q = *ch++;
          LPCWSTR ce = wcschr(ch, q);
          if (ce) {
            SIZE_T len = (SIZE_T)(ce - ch);
            if (len >= RTL_NUMBER_OF(bs->channel)) {
              len = RTL_NUMBER_OF(bs->channel) - 1;
            }
            memcpy(bs->channel, ch, len * sizeof(WCHAR));
            bs->has_entry = TRUE;
          }
        }
      }
      LPCWSTR rid = wcsstr(xml, L"RecordId=");
      if (rid) {
        rid += 9;
        if (*rid == L'\'' || *rid == L'"') {
          rid++;
        }
        ULONGLONG v = 0;
        while (*rid >= L'0' && *rid <= L'9') {
          v = v * 10ull + (ULONGLONG)(*rid - L'0');
          rid++;
        }
        bs->record_id = v;
      }
    }
    obj->data = bs;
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
    const EVENT_STATE *es = (const EVENT_STATE *)eo->data;
    BOOKMARK_STATE *bs = (BOOKMARK_STATE *)bo->data;
    bs->has_entry = TRUE;
    bs->record_id = es->rec.record_id;
    copy_wstr(bs->channel, RTL_NUMBER_OF(bs->channel), es->rec.channel);
  }
  SetLastError(ERROR_SUCCESS);
  return TRUE;
}

EVT_HANDLE WINAPI EvtSubscribe(
  EVT_HANDLE session, HANDLE signal, LPCWSTR path, LPCWSTR query,
  EVT_HANDLE bookmark, PVOID context, EVT_SUBSCRIBE_CALLBACK callback,
  DWORD flags
)
{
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
  OBJECT *bo = bookmark ? EvtLookupObject(bookmark, OBJ_BOOKMARK) : nullptr;
  if (bookmark && !bo) {
    return EvtFailHandle(ERROR_INVALID_HANDLE);
  }
  DWORD error = EvtCheckSession(session);
  if (!error) {
    error = EvtCheckSource(path, FALSE);
  }
  if (error) {
    return EvtFailHandle(error);
  }

  SUB_STATE *sub = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*sub));
  if (!sub) {
    return EvtFailHandle(ERROR_OUTOFMEMORY);
  }
  InitializeSRWLock(&sub->lock);
  sub->signal = signal;
  sub->callback = callback;
  sub->context = context;
  sub->origin = origin;
  sub->item_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);

  if (query && wcsstr(query, L"<QueryList")) {
    extract_first_select(
      query, sub->channel, RTL_NUMBER_OF(sub->channel),
      sub->xpath, RTL_NUMBER_OF(sub->xpath)
    );
  }
  else {
    if (query) {
      copy_wstr(sub->xpath, RTL_NUMBER_OF(sub->xpath), query);
    }
  }
  if (path && *path) {
    copy_wstr(sub->channel, RTL_NUMBER_OF(sub->channel), path);
  }

  if (origin == EvtSubscribeStartAfterBookmark && bo && bo->data) {
    const BOOKMARK_STATE *bs = (const BOOKMARK_STATE *)bo->data;
    sub->last_record_id = bs->record_id;
    _snwprintf(
      sub->bookmark_xml, RTL_NUMBER_OF(sub->bookmark_xml) - 1,
      L"<BookmarkList><Bookmark Channel='%ls' RecordId='%llu' "
      L"IsCurrent='true'/></BookmarkList>",
      bs->channel, (unsigned long long)bs->record_id
    );
  }
  sub->rpc_ready = wevt_rpc_register_sub(
    sub->channel[0] ? sub->channel : nullptr,
    sub->bookmark_xml[0] ? sub->bookmark_xml : nullptr,
    origin, &sub->rpc_bind, sub->rpc_sub, sub->rpc_ctrl
  );

  EVT_HANDLE handle = EvtCreateObject(OBJ_SUBSCRIPTION, FALSE);
  if (!handle) {
    if (sub->rpc_ready) {
      wevt_rpc_close_ctx(sub->rpc_bind, sub->rpc_sub);
      wevt_rpc_close_ctx(sub->rpc_bind, sub->rpc_ctrl);
      wevt_rpc_unbind(&sub->rpc_bind);
    }
    if (sub->item_event) {
      CloseHandle(sub->item_event);
    }
    HeapFree(GetProcessHeap(), 0, sub);
    return nullptr;
  }
  keep_path(handle, sub->channel[0] ? sub->channel : path, FALSE);
  OBJECT *obj = EvtLookupObject(handle, OBJ_SUBSCRIPTION);
  if (obj) {
    obj->data = sub;
  }
  sub->thread = CreateThread(nullptr, 0, sub_watcher_thread, sub, 0, nullptr);
  SetLastError(ERROR_SUCCESS);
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
  EVT_HANDLE log, int property, DWORD size, EVT_VARIANT *value, PDWORD used
)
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

  if (obj->file && obj->path) {
    ULONGLONG create_ft = 0, access_ft = 0, write_ft = 0, fsize = 0;
    DWORD attrs = 0;
    HANDLE f = CreateFileW(
      obj->path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (f != INVALID_HANDLE_VALUE) {
      BY_HANDLE_FILE_INFORMATION fi = {};
      if (GetFileInformationByHandle(f, &fi)) {
        create_ft = ((ULONGLONG)fi.ftCreationTime.dwHighDateTime << 32) |
                    fi.ftCreationTime.dwLowDateTime;
        access_ft = ((ULONGLONG)fi.ftLastAccessTime.dwHighDateTime << 32) |
                    fi.ftLastAccessTime.dwLowDateTime;
        write_ft = ((ULONGLONG)fi.ftLastWriteTime.dwHighDateTime << 32) |
                   fi.ftLastWriteTime.dwLowDateTime;
        fsize = ((ULONGLONG)fi.nFileSizeHigh << 32) | fi.nFileSizeLow;
        attrs = fi.dwFileAttributes;
      }
      CloseHandle(f);
    }
    WEVT_EVENT_REC *recs = nullptr;
    DWORD cnt = 0;
    ULONGLONG oldest = 0;
    if (property == 5 || property == 6) {
      if (evtx_load_file(obj->path, &recs, &cnt)) {
        if (cnt) {
          oldest = recs[0].record_id;
        }
        HeapFree(GetProcessHeap(), 0, recs);
      }
    }
    switch (property) {
      case 0:
        value->Type = 17;
        value->UInt64Val = create_ft;
        break;
      case 1:
        value->Type = 17;
        value->UInt64Val = access_ft;
        break;
      case 2:
        value->Type = 17;
        value->UInt64Val = write_ft;
        break;
      case 3:
        value->Type = 10;
        value->UInt64Val = fsize;
        break;
      case 4:
        value->Type = 8;
        value->UInt32Val = attrs;
        break;
      case 5:
        value->Type = 10;
        value->UInt64Val = cnt;
        break;
      case 6:
        value->Type = 10;
        value->UInt64Val = oldest;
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

  if (obj->path && wevt_rpc_get_log_info(obj->path, property, value)) {
    SetLastError(ERROR_SUCCESS);
    return TRUE;
  }

  DWORD cnt = obj->path ? channel_event_count_fallback(obj->path) : 0;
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
  if (!used) {
    return ERROR_INVALID_PARAMETER;
  }
  *used = 1;
  if (!buffer || !size) {
    return ERROR_INSUFFICIENT_BUFFER;
  }
  buffer[0] = 0;
  return ERROR_SUCCESS;
}
