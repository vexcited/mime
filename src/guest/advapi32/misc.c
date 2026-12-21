#include "advapi32_private.h"
#include <mime/win32/rpc.h>
#include <mime/win32/rpcndr.h>

#define EVENT_SOURCE_MAGIC 0x4E564545
#define EVENT_LOG_MAGIC 0x474C5645
#define EVENTLOG_SEQUENTIAL_READ_ 0x0001
#define EVENTLOG_SEEK_READ_ 0x0002
#define EVENTLOG_FORWARDS_READ_ 0x0004
#define EVENTLOG_BACKWARDS_READ_ 0x0008
#define EVENTLOG_RECORD_SIGNATURE 0x654C664Cu

#define EVEN_OP_CLEAR_W 0
#define EVEN_OP_CLOSE 2
#define EVEN_OP_DEREGISTER 3
#define EVEN_OP_NUM_RECORDS 4
#define EVEN_OP_OLDEST_RECORD 5
#define EVEN_OP_CHANGE_NOTIFY 6
#define EVEN_OP_OPEN_W 7
#define EVEN_OP_REGISTER_W 8
#define EVEN_OP_READ_W 10
#define EVEN_OP_REPORT_W 11
#define EVEN_OP_READ_A 17
#define EVEN_OP_GET_LOG_INFO 22

typedef struct EVENT_SOURCE {
  DWORD Magic;
  int Channel;
  BOOL HasRpc;
  RPC_BINDING_HANDLE RpcBinding;
  BYTE RpcCtx[20];
  WCHAR Name[];
} EVENT_SOURCE;

typedef struct EVENT_LOG {
  DWORD Magic;
  int Channel;
  DWORD LastRecord;
  BOOL CursorSet;
  BOOL HasRpc;
  RPC_BINDING_HANDLE RpcBinding;
  BYTE RpcCtx[20];
  HANDLE LocalNotify;
  WCHAR Name[];
} EVENT_LOG;

#define EVLOG_CHANNEL_APP 0
#define EVLOG_CHANNEL_SYS 1
#define EVLOG_CHANNEL_SETUP 2
#define EVLOG_CHANNEL_SEC 3
#define EVLOG_CHANNEL_COUNT 4
#define EVLOG_MAX_RECORDS 256

typedef struct EVENTLOGRECORD_ {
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
} EVENTLOGRECORD_;

typedef struct EVLOG_ENTRY {
  DWORD RecordNumber;
  DWORD TimeGenerated;
  DWORD EventID;
  WORD EventType;
  WORD EventCategory;
  WORD NumStrings;
  WCHAR Source[64];
  WCHAR Strings[256];
  DWORD StringsChars;
  DWORD DataLength;
  BYTE Data[128];
} EVLOG_ENTRY;

typedef struct EVLOG_CHANNEL {
  EVLOG_ENTRY *Items;
  DWORD Count;
  DWORD Cap;
  DWORD NextRecord;
  HANDLE NotifyEvent;
} EVLOG_CHANNEL;

static SRWLOCK g_evlog_lock = SRWLOCK_INIT;
static INIT_ONCE g_evlog_once = INIT_ONCE_STATIC_INIT;
static EVLOG_CHANNEL g_evlog_channels[EVLOG_CHANNEL_COUNT];
static WCHAR g_evlog_computer[64] = L"DESKTOP";

typedef RPC_STATUS(RPC_ENTRY *EVEN_COMPOSE_W)(
  RPC_WSTR obj,
  RPC_WSTR protseq,
  RPC_WSTR addr,
  RPC_WSTR ep,
  RPC_WSTR opts,
  RPC_WSTR *out
);
typedef RPC_STATUS(RPC_ENTRY *EVEN_FROM_STR_W)(
  RPC_WSTR str,
  RPC_BINDING_HANDLE *binding
);
typedef RPC_STATUS(RPC_ENTRY *EVEN_STR_FREE_W)(RPC_WSTR *str);
typedef RPC_STATUS(RPC_ENTRY *EVEN_BIND_FREE)(RPC_BINDING_HANDLE *binding);
typedef RPC_STATUS(RPC_ENTRY *EVEN_GET_BUF)(RPC_MESSAGE *msg);
typedef RPC_STATUS(RPC_ENTRY *EVEN_SEND_RECV)(RPC_MESSAGE *msg);
typedef RPC_STATUS(RPC_ENTRY *EVEN_FREE_BUF)(RPC_MESSAGE *msg);

typedef struct EVEN_RPC_FUNCS {
  EVEN_COMPOSE_W Compose;
  EVEN_FROM_STR_W FromStr;
  EVEN_STR_FREE_W StrFree;
  EVEN_BIND_FREE BindFree;
  EVEN_GET_BUF GetBuf;
  EVEN_SEND_RECV SendRecv;
  EVEN_FREE_BUF FreeBuf;
} EVEN_RPC_FUNCS;

static const RPC_CLIENT_INTERFACE g_even_client_if = {
  sizeof(RPC_CLIENT_INTERFACE),
  {
    {0x82273fdc, 0xe32a, 0x18c3, {0x3f, 0x78, 0x82, 0x79, 0x29, 0xdc, 0x23, 0xea}},
    {0, 0},
  },
  {
    {0x8A885D04, 0x1CEB, 0x11C9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}},
    {2, 0},
  },
  nullptr,
  0,
  0,
  0,
  nullptr,
  0,
};

static BOOL even_load_rpc(EVEN_RPC_FUNCS *fn)
{
  static EVEN_RPC_FUNCS cached;
  static LONG state;
  if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != 2) {
    HMODULE mod = LoadLibraryW(L"rpcrt4.dll");
    if (!mod) {
      return FALSE;
    }
    EVEN_RPC_FUNCS tmp = {
      (EVEN_COMPOSE_W)(void *)GetProcAddress(mod, "RpcStringBindingComposeW"),
      (EVEN_FROM_STR_W)(void *)GetProcAddress(
        mod, "RpcBindingFromStringBindingW"
      ),
      (EVEN_STR_FREE_W)(void *)GetProcAddress(mod, "RpcStringFreeW"),
      (EVEN_BIND_FREE)(void *)GetProcAddress(mod, "RpcBindingFree"),
      (EVEN_GET_BUF)(void *)GetProcAddress(mod, "I_RpcGetBuffer"),
      (EVEN_SEND_RECV)(void *)GetProcAddress(mod, "I_RpcSendReceive"),
      (EVEN_FREE_BUF)(void *)GetProcAddress(mod, "I_RpcFreeBuffer"),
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

typedef struct EVEN_BUF {
  BYTE *Data;
  DWORD Len;
  DWORD Cap;
  BOOL Failed;
} EVEN_BUF;

static void even_buf_reserve(EVEN_BUF *b, DWORD extra)
{
  if (b->Failed) {
    return;
  }
  if (extra > 0x1000000u || b->Len > 0x1000000u - extra) {
    b->Failed = TRUE;
    return;
  }
  DWORD need = b->Len + extra;
  if (need <= b->Cap) {
    return;
  }
  DWORD cap = b->Cap ? b->Cap * 2 : 256;
  while (cap < need) {
    cap *= 2;
  }
  BYTE *grown = AdvAllocZero(cap);
  if (!grown) {
    b->Failed = TRUE;
    return;
  }
  if (b->Data && b->Len) {
    memcpy(grown, b->Data, b->Len);
  }
  AdvFree(b->Data);
  b->Data = grown;
  b->Cap = cap;
}

static void even_buf_align(EVEN_BUF *b, DWORD align)
{
  DWORD rem = b->Len & (align - 1);
  if (rem) {
    DWORD pad = align - rem;
    even_buf_reserve(b, pad);
    if (!b->Failed) {
      memset(b->Data + b->Len, 0, pad);
      b->Len += pad;
    }
  }
}

static void even_buf_bytes(EVEN_BUF *b, const void *src, DWORD len)
{
  if (!len) {
    return;
  }
  even_buf_reserve(b, len);
  if (!b->Failed) {
    memcpy(b->Data + b->Len, src, len);
    b->Len += len;
  }
}

static void even_buf_u16(EVEN_BUF *b, WORD v)
{
  even_buf_align(b, 2);
  even_buf_bytes(b, &v, sizeof(v));
}

static void even_buf_u32(EVEN_BUF *b, DWORD v)
{
  even_buf_align(b, 4);
  even_buf_bytes(b, &v, sizeof(v));
}

static void even_buf_ustr(EVEN_BUF *b, LPCWSTR s)
{
  even_buf_align(b, 4);
  SIZE_T chars = s ? wcslen(s) : 0;
  if (chars > 32766u) {
    chars = 32766u;
  }
  WORD byte_len = (WORD)(chars * sizeof(WCHAR));
  WORD max_len = chars ? (WORD)((chars + 1) * sizeof(WCHAR)) : 0;
  even_buf_u16(b, byte_len);
  even_buf_u16(b, max_len);
  even_buf_u32(b, chars ? 0x00020000u : 0u);
  if (chars) {
    even_buf_u32(b, (DWORD)(chars + 1));
    even_buf_u32(b, 0);
    even_buf_u32(b, (DWORD)chars);
    even_buf_bytes(b, s, byte_len);
  }
}

static BOOL even_rpc_call(
  RPC_BINDING_HANDLE binding,
  unsigned int opnum,
  const EVEN_BUF *req,
  BYTE **reply_out,
  DWORD *reply_len_out
)
{
  EVEN_RPC_FUNCS fn = {};
  if (!binding || req->Failed || !even_load_rpc(&fn)) {
    return FALSE;
  }
  RPC_MESSAGE msg = {};
  msg.Handle = binding;
  msg.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
  msg.ProcNum = opnum;
  msg.RpcInterfaceInformation = (void *)&g_even_client_if;
  msg.BufferLength = req->Len;
  if (fn.GetBuf(&msg) != RPC_S_OK) {
    return FALSE;
  }
  if (req->Len && msg.Buffer) {
    memcpy(msg.Buffer, req->Data, req->Len);
  }
  RPC_STATUS st = fn.SendRecv(&msg);
  if (st != RPC_S_OK) {
    fn.FreeBuf(&msg);
    return FALSE;
  }
  BYTE *copy = nullptr;
  if (msg.BufferLength && msg.Buffer) {
    copy = AdvAlloc(msg.BufferLength);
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

static BOOL even_rpc_open(
  LPCWSTR name,
  BOOL is_source,
  RPC_BINDING_HANDLE *out_bind,
  BYTE out_ctx[20]
)
{
  EVEN_RPC_FUNCS fn = {};
  if (!even_load_rpc(&fn)) {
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

  EVEN_BUF req = {};
  even_buf_u32(&req, 0);
  even_buf_ustr(&req, name ? name : L"");
  even_buf_ustr(&req, L"");
  even_buf_u32(&req, 1);
  even_buf_u32(&req, 1);

  BYTE *rep = nullptr;
  DWORD rep_len = 0;
  BOOL ok = even_rpc_call(
    binding, is_source ? EVEN_OP_REGISTER_W : EVEN_OP_OPEN_W, &req, &rep,
    &rep_len
  );
  AdvFree(req.Data);
  if (ok && rep && rep_len >= 24) {
    LONG status = 0;
    memcpy(&status, rep + 20, sizeof(status));
    if (status == 0) {
      memcpy(out_ctx, rep, 20);
      *out_bind = binding;
      AdvFree(rep);
      return TRUE;
    }
  }
  AdvFree(rep);
  fn.BindFree(&binding);
  return FALSE;
}

static void even_rpc_close(
  RPC_BINDING_HANDLE binding,
  BYTE ctx[20],
  BOOL is_source
)
{
  if (!binding) {
    return;
  }
  EVEN_BUF req = {};
  even_buf_bytes(&req, ctx, 20);
  BYTE *rep = nullptr;
  DWORD rep_len = 0;
  even_rpc_call(
    binding, is_source ? EVEN_OP_DEREGISTER : EVEN_OP_CLOSE, &req, &rep,
    &rep_len
  );
  AdvFree(req.Data);
  AdvFree(rep);
  EVEN_RPC_FUNCS fn = {};
  if (even_load_rpc(&fn)) {
    fn.BindFree(&binding);
  }
}

static int evlog_local_channel_index(LPCWSTR log_name)
{
  if (log_name && !_wcsicmp(log_name, L"System")) {
    return EVLOG_CHANNEL_SYS;
  }
  if (log_name && !_wcsicmp(log_name, L"Setup")) {
    return EVLOG_CHANNEL_SETUP;
  }
  if (log_name && !_wcsicmp(log_name, L"Security")) {
    return EVLOG_CHANNEL_SEC;
  }
  return EVLOG_CHANNEL_APP;
}

static int evlog_resolve_channel_local(LPCWSTR name, BOOL is_source)
{
  if (!name || !name[0]) {
    return EVLOG_CHANNEL_APP;
  }
  if (!is_source) {
    if (!_wcsicmp(name, L"System")) {
      return EVLOG_CHANNEL_SYS;
    }
    if (!_wcsicmp(name, L"Setup")) {
      return EVLOG_CHANNEL_SETUP;
    }
    if (!_wcsicmp(name, L"Security")) {
      return EVLOG_CHANNEL_SEC;
    }
    if (!_wcsicmp(name, L"Application")) {
      return EVLOG_CHANNEL_APP;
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
      HKEY sub = nullptr;
      BOOL found = RegOpenKeyExW(log_key, name, 0, KEY_READ, &sub) ==
                   ERROR_SUCCESS;
      if (sub) {
        RegCloseKey(sub);
      }
      RegCloseKey(log_key);
      if (found) {
        RegCloseKey(root);
        return evlog_local_channel_index(log_name);
      }
    }
    RegCloseKey(root);
  }
  return EVLOG_CHANNEL_APP;
}

static int evlog_resolve_channel(LPCWSTR name, BOOL is_source)
{
  return evlog_resolve_channel_local(name, is_source);
}

static DWORD evlog_now_unix(void)
{
  FILETIME ft = {};
  GetSystemTimeAsFileTime(&ft);
  ULONGLONG now = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
  const ULONGLONG epoch = 116444736000000000ULL;
  if (now <= epoch) {
    return 1700000000u;
  }
  return (DWORD)((now - epoch) / 10000000ULL);
}

static DWORD evlog_boot_unix(void)
{
  DWORD now = evlog_now_unix();
  DWORD up = (DWORD)(GetTickCount64() / 1000ULL);
  return now > up ? now - up : now;
}

static void evlog_append_locked(
  int ch_idx,
  DWORD ts,
  LPCWSTR source,
  DWORD id,
  WORD type,
  WORD category,
  WORD nstrings,
  LPCWSTR *strings,
  const void *data,
  DWORD data_len,
  BOOL signal_notify
)
{
  if (ch_idx < 0 || ch_idx >= EVLOG_CHANNEL_COUNT) {
    ch_idx = EVLOG_CHANNEL_APP;
  }
  EVLOG_CHANNEL *ch = &g_evlog_channels[ch_idx];
  if (ch->Count >= EVLOG_MAX_RECORDS) {
    memmove(ch->Items, ch->Items + 1, (ch->Count - 1) * sizeof(EVLOG_ENTRY));
    ch->Count--;
  }
  else if (ch->Count == ch->Cap) {
    DWORD cap = ch->Cap ? ch->Cap * 2 : 16;
    if (cap > EVLOG_MAX_RECORDS) {
      cap = EVLOG_MAX_RECORDS;
    }
    EVLOG_ENTRY *grown = AdvAllocZero(cap * sizeof(EVLOG_ENTRY));
    if (!grown) {
      return;
    }
    if (ch->Items) {
      memcpy(grown, ch->Items, ch->Count * sizeof(EVLOG_ENTRY));
      AdvFree(ch->Items);
    }
    ch->Items = grown;
    ch->Cap = cap;
  }

  EVLOG_ENTRY *e = &ch->Items[ch->Count++];
  memset(e, 0, sizeof(*e));
  e->RecordNumber = ++ch->NextRecord;
  e->TimeGenerated = ts;
  e->EventID = id;
  e->EventType = type;
  e->EventCategory = category;
  if (source && source[0]) {
    SIZE_T slen = wcslen(source);
    if (slen >= RTL_NUMBER_OF(e->Source)) {
      slen = RTL_NUMBER_OF(e->Source) - 1;
    }
    memcpy(e->Source, source, slen * sizeof(WCHAR));
    e->Source[slen] = 0;
  }
  DWORD pos = 0;
  WORD stored = 0;
  for (WORD i = 0; i < nstrings && strings; i++) {
    LPCWSTR s = strings[i] ? strings[i] : L"";
    SIZE_T slen = wcslen(s);
    if (pos + slen + 1 > RTL_NUMBER_OF(e->Strings)) {
      break;
    }
    memcpy(e->Strings + pos, s, (slen + 1) * sizeof(WCHAR));
    pos += (DWORD)slen + 1;
    stored++;
  }
  e->NumStrings = stored;
  e->StringsChars = pos;
  if (data && data_len) {
    DWORD copy = data_len > sizeof(e->Data) ? (DWORD)sizeof(e->Data) : data_len;
    memcpy(e->Data, data, copy);
    e->DataLength = copy;
  }
  if (signal_notify && ch->NotifyEvent) {
    SetEvent(ch->NotifyEvent);
  }
}

static BOOL CALLBACK evlog_init_once(INIT_ONCE *once, PVOID param, PVOID *ctx)
{
  (void)once;
  (void)param;
  (void)ctx;
  DWORD cch = RTL_NUMBER_OF(g_evlog_computer);
  if (!GetComputerNameW(g_evlog_computer, &cch) || !g_evlog_computer[0]) {
    wcscpy(g_evlog_computer, L"DESKTOP");
  }

  WCHAR build[32] = L"26300";
  DWORD bsize = sizeof(build);
  RegGetValueW(
    HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
    L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, build, &bsize
  );

  DWORD boot = evlog_boot_unix();
  AcquireSRWLockExclusive(&g_evlog_lock);

  LPCWSTR kg_strs[] = {L"10", L"0", build, L"1"};
  evlog_append_locked(
    EVLOG_CHANNEL_SYS, boot, L"Microsoft-Windows-Kernel-General", 12, 4, 1, 4,
    kg_strs, nullptr, 0, FALSE
  );
  LPCWSTR ev6009_strs[] = {L"10.00.", build, L"Multiprocessor Free"};
  evlog_append_locked(
    EVLOG_CHANNEL_SYS, boot, L"EventLog", 6009, 4, 0, 3, ev6009_strs, nullptr,
    0, FALSE
  );
  evlog_append_locked(
    EVLOG_CHANNEL_SYS, boot, L"EventLog", 6005, 4, 0, 0, nullptr, nullptr, 0,
    FALSE
  );
  evlog_append_locked(
    EVLOG_CHANNEL_APP, boot + 1, L"Microsoft-Windows-Security-SPP", 900, 4, 0,
    0, nullptr, nullptr, 0, FALSE
  );
  evlog_append_locked(
    EVLOG_CHANNEL_SEC, boot, L"Microsoft-Windows-Security-Auditing", 4608, 8,
    12288, 0, nullptr, nullptr, 0, FALSE
  );

  ReleaseSRWLockExclusive(&g_evlog_lock);
  return TRUE;
}

static void evlog_ensure_init(void)
{
  InitOnceExecuteOnce(&g_evlog_once, evlog_init_once, nullptr, nullptr);
}

ADVAPI HANDLE WINAPI RegisterEventSourceW(LPCWSTR server, LPCWSTR source)
{
  if (!AdvIsLocalSystem(server)) {
    AdvSetError(RPC_S_SERVER_UNAVAILABLE);
    return nullptr;
  }
  if (!source) {
    source = L"";
  }
  SIZE_T n = wcslen(source);
  EVENT_SOURCE *s = AdvAllocZero(sizeof(*s) + (n + 1) * sizeof(WCHAR));
  if (!s) {
    AdvSetError(ERROR_NOT_ENOUGH_MEMORY);
    return nullptr;
  }
  s->Magic = EVENT_SOURCE_MAGIC;
  s->Channel = evlog_resolve_channel(source, TRUE);
  s->HasRpc = even_rpc_open(source, TRUE, &s->RpcBinding, s->RpcCtx);
  memcpy(s->Name, source, (n + 1) * sizeof(WCHAR));
  return s;
}

ADVAPI HANDLE WINAPI RegisterEventSourceA(LPCSTR server, LPCSTR source)
{
  PWSTR s = AdvAnsiToWide(server);
  PWSTR n = AdvAnsiToWide(source);
  HANDLE h =
    (!server || s) && (!source || n) ? RegisterEventSourceW(s, n) : nullptr;
  AdvFree(s);
  AdvFree(n);
  return h;
}

static EVENT_SOURCE *event_source(HANDLE h)
{
  EVENT_SOURCE *s = h;
  if (!s || s->Magic != EVENT_SOURCE_MAGIC) {
    AdvSetError(ERROR_INVALID_HANDLE);
    return nullptr;
  }
  return s;
}

ADVAPI BOOL WINAPI DeregisterEventSource(HANDLE h)
{
  EVENT_SOURCE *s = event_source(h);
  if (!s) {
    return FALSE;
  }
  if (s->HasRpc) {
    even_rpc_close(s->RpcBinding, s->RpcCtx, TRUE);
  }
  s->Magic = 0;
  AdvFree(s);
  return TRUE;
}

ADVAPI HANDLE WINAPI OpenEventLogW(LPCWSTR server, LPCWSTR source)
{
  if (!source) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }
  if (!AdvIsLocalSystem(server)) {
    AdvSetError(RPC_S_SERVER_UNAVAILABLE);
    return nullptr;
  }
  SIZE_T n = wcslen(source);
  EVENT_LOG *log = AdvAllocZero(sizeof(*log) + (n + 1) * sizeof(WCHAR));
  if (!log) {
    AdvSetError(ERROR_NOT_ENOUGH_MEMORY);
    return nullptr;
  }
  log->Magic = EVENT_LOG_MAGIC;
  log->Channel = evlog_resolve_channel(source, FALSE);
  log->HasRpc = even_rpc_open(source, FALSE, &log->RpcBinding, log->RpcCtx);
  memcpy(log->Name, source, (n + 1) * sizeof(WCHAR));
  return log;
}

ADVAPI HANDLE WINAPI OpenEventLogA(LPCSTR server, LPCSTR source)
{
  if (!source) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }
  PWSTR s = AdvAnsiToWide(server);
  PWSTR n = AdvAnsiToWide(source);
  HANDLE h = (!server || s) && n ? OpenEventLogW(s, n) : nullptr;
  AdvFree(s);
  AdvFree(n);
  return h;
}

static EVENT_LOG *event_log(HANDLE h)
{
  EVENT_LOG *log = h;
  if (!log || log->Magic != EVENT_LOG_MAGIC) {
    AdvSetError(ERROR_INVALID_HANDLE);
    return nullptr;
  }
  return log;
}

ADVAPI BOOL WINAPI GetEventLogInformation(
  HANDLE h,
  DWORD level,
  LPVOID buffer,
  DWORD size,
  LPDWORD needed
)
{
  EVENT_LOG *log = event_log(h);
  if (!log) {
    return FALSE;
  }
  if (level != 0) {
    AdvSetError(ERROR_INVALID_LEVEL);
    return FALSE;
  }
  if (!needed) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  if (log->HasRpc) {
    EVEN_BUF req = {};
    even_buf_bytes(&req, log->RpcCtx, 20);
    even_buf_u32(&req, level);
    even_buf_u32(&req, size > 0x1000u ? 0x1000u : size);
    BYTE *rep = nullptr;
    DWORD rep_len = 0;
    BOOL ok = even_rpc_call(
      log->RpcBinding, EVEN_OP_GET_LOG_INFO, &req, &rep, &rep_len
    );
    AdvFree(req.Data);
    if (ok && rep && rep_len >= 12) {
      DWORD max_cnt = 0;
      memcpy(&max_cnt, rep, 4);
      DWORD tail_off = (4u + max_cnt + 3u) & ~3u;
      if (tail_off + 8u <= rep_len) {
        DWORD need = 0;
        LONG st = 0;
        memcpy(&need, rep + tail_off, 4);
        memcpy(&st, rep + tail_off + 4, 4);
        *needed = need;
        if (st == 0) {
          if (buffer && size && max_cnt) {
            DWORD copy = max_cnt < size ? max_cnt : size;
            memcpy(buffer, rep + 4, copy);
          }
          AdvFree(rep);
          return TRUE;
        }
        AdvFree(rep);
        if (st == (LONG)0xC0000023L) {
          AdvSetError(ERROR_INSUFFICIENT_BUFFER);
        }
        else {
          AdvSetStatus((NTSTATUS)st);
        }
        return FALSE;
      }
    }
    AdvFree(rep);
  }
  *needed = sizeof(DWORD);
  if (!buffer || size < sizeof(DWORD)) {
    AdvSetError(ERROR_INSUFFICIENT_BUFFER);
    return FALSE;
  }
  *(DWORD *)buffer = 0;
  return TRUE;
}

ADVAPI BOOL WINAPI CloseEventLog(HANDLE h)
{
  EVENT_LOG *log = event_log(h);
  if (!log) {
    return FALSE;
  }
  if (log->HasRpc) {
    even_rpc_close(log->RpcBinding, log->RpcCtx, FALSE);
  }
  if (log->LocalNotify) {
    AcquireSRWLockExclusive(&g_evlog_lock);
    int ch = log->Channel >= 0 && log->Channel < EVLOG_CHANNEL_COUNT
               ? log->Channel
               : EVLOG_CHANNEL_APP;
    if (g_evlog_channels[ch].NotifyEvent == log->LocalNotify) {
      g_evlog_channels[ch].NotifyEvent = nullptr;
    }
    ReleaseSRWLockExclusive(&g_evlog_lock);
  }
  log->Magic = 0;
  AdvFree(log);
  return TRUE;
}

static DWORD evlog_pack_record(
  const EVLOG_ENTRY *e,
  BOOL wide,
  BYTE *dst,
  DWORD cap
)
{
  DWORD src_bytes = 0;
  DWORD comp_bytes = 0;
  DWORD strs_bytes = 0;
  char src_a[128] = {};
  char comp_a[128] = {};
  char strs_a[512] = {};

  WORD num_strings = e->NumStrings;
  if (wide) {
    src_bytes = (DWORD)(wcslen(e->Source) + 1) * sizeof(WCHAR);
    comp_bytes = (DWORD)(wcslen(g_evlog_computer) + 1) * sizeof(WCHAR);
    strs_bytes = e->StringsChars * sizeof(WCHAR);
  }
  else {
    int n = WideCharToMultiByte(
      CP_ACP, 0, e->Source, -1, src_a, sizeof(src_a), nullptr, nullptr
    );
    src_bytes = n > 0 ? (DWORD)n : 1;
    n = WideCharToMultiByte(
      CP_ACP, 0, g_evlog_computer, -1, comp_a, sizeof(comp_a), nullptr, nullptr
    );
    comp_bytes = n > 0 ? (DWORD)n : 1;
    DWORD at = 0;
    WORD converted = 0;
    const WCHAR *p = e->Strings;
    for (WORD i = 0; i < e->NumStrings; i++) {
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

  DWORD off = (DWORD)sizeof(EVENTLOGRECORD_) + src_bytes + comp_bytes;
  DWORD sid_off = off;
  DWORD str_off = off;
  off += strs_bytes;
  DWORD data_off = off;
  off += e->DataLength;
  DWORD padded = (off + 3u) & ~3u;
  DWORD total = padded + sizeof(DWORD);

  if (!dst || cap < total) {
    return total;
  }

  memset(dst, 0, total);
  EVENTLOGRECORD_ *r = (EVENTLOGRECORD_ *)dst;
  r->Length = total;
  r->Reserved = EVENTLOG_RECORD_SIGNATURE;
  r->RecordNumber = e->RecordNumber;
  r->TimeGenerated = e->TimeGenerated;
  r->TimeWritten = e->TimeGenerated;
  r->EventID = e->EventID;
  r->EventType = e->EventType;
  r->NumStrings = num_strings;
  r->EventCategory = e->EventCategory;
  r->StringOffset = str_off;
  r->UserSidLength = 0;
  r->UserSidOffset = sid_off;
  r->DataLength = e->DataLength;
  r->DataOffset = data_off;

  BYTE *cur = dst + sizeof(EVENTLOGRECORD_);
  if (wide) {
    memcpy(cur, e->Source, src_bytes);
    cur += src_bytes;
    memcpy(cur, g_evlog_computer, comp_bytes);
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
  if (e->DataLength) {
    memcpy(dst + data_off, e->Data, e->DataLength);
  }
  *(DWORD *)(dst + padded) = total;
  return total;
}

static BOOL read_event_log_impl(
  HANDLE h,
  DWORD flags,
  DWORD offset,
  LPVOID buffer,
  DWORD bytes,
  DWORD *read,
  DWORD *needed,
  BOOL wide
)
{
  if (read) {
    *read = 0;
  }
  if (needed) {
    *needed = 0;
  }
  EVENT_LOG *log = event_log(h);
  if (!log) {
    return FALSE;
  }
  DWORD how = flags & (EVENTLOG_SEQUENTIAL_READ_ | EVENTLOG_SEEK_READ_);
  DWORD way = flags & (EVENTLOG_FORWARDS_READ_ | EVENTLOG_BACKWARDS_READ_);
  if ((how != EVENTLOG_SEQUENTIAL_READ_ && how != EVENTLOG_SEEK_READ_) ||
      (way != EVENTLOG_FORWARDS_READ_ && way != EVENTLOG_BACKWARDS_READ_) ||
      !buffer || !read || !needed) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  if (log->HasRpc) {
    DWORD to_read = bytes > 0x7ffffu ? 0x7ffffu : bytes;
    EVEN_BUF req = {};
    even_buf_bytes(&req, log->RpcCtx, 20);
    even_buf_u32(&req, flags);
    even_buf_u32(&req, offset);
    even_buf_u32(&req, to_read);
    BYTE *rep = nullptr;
    DWORD rep_len = 0;
    BOOL ok = even_rpc_call(
      log->RpcBinding, wide ? EVEN_OP_READ_W : EVEN_OP_READ_A, &req, &rep,
      &rep_len
    );
    AdvFree(req.Data);
    if (ok && rep && rep_len >= 16) {
      DWORD max_cnt = 0;
      memcpy(&max_cnt, rep, 4);
      DWORD tail_off = (4u + max_cnt + 3u) & ~3u;
      if (tail_off + 12u <= rep_len) {
        DWORD got = 0;
        DWORD min_need = 0;
        LONG st = 0;
        memcpy(&got, rep + tail_off, 4);
        memcpy(&min_need, rep + tail_off + 4, 4);
        memcpy(&st, rep + tail_off + 8, 4);
        if (st == 0) {
          if (got > max_cnt) {
            got = max_cnt;
          }
          if (got > bytes) {
            got = bytes;
          }
          if (got) {
            memcpy(buffer, rep + 4, got);
          }
          *read = got;
          *needed = 0;
          AdvFree(rep);
          return TRUE;
        }
        AdvFree(rep);
        if (st == (LONG)0xC0000011L) {
          AdvSetError(ERROR_HANDLE_EOF);
        }
        else if (st == (LONG)0xC0000023L) {
          *needed = min_need;
          AdvSetError(ERROR_INSUFFICIENT_BUFFER);
        }
        else {
          AdvSetStatus((NTSTATUS)st);
        }
        return FALSE;
      }
    }
    AdvFree(rep);
  }

  evlog_ensure_init();
  AcquireSRWLockShared(&g_evlog_lock);
  int ch_idx = log->Channel >= 0 && log->Channel < EVLOG_CHANNEL_COUNT
                 ? log->Channel
                 : EVLOG_CHANNEL_APP;
  EVLOG_CHANNEL *ch = &g_evlog_channels[ch_idx];
  if (!ch->Count) {
    ReleaseSRWLockShared(&g_evlog_lock);
    AdvSetError(ERROR_HANDLE_EOF);
    return FALSE;
  }

  BOOL forward = way == EVENTLOG_FORWARDS_READ_;
  LONG idx = -1;
  if (how == EVENTLOG_SEEK_READ_) {
    for (DWORD i = 0; i < ch->Count; i++) {
      if (ch->Items[i].RecordNumber == offset) {
        idx = (LONG)i;
        break;
      }
    }
  }
  else if (!log->CursorSet) {
    idx = forward ? 0 : (LONG)(ch->Count - 1);
  }
  else if (forward) {
    for (DWORD i = 0; i < ch->Count; i++) {
      if (ch->Items[i].RecordNumber > log->LastRecord) {
        idx = (LONG)i;
        break;
      }
    }
  }
  else {
    for (LONG i = (LONG)ch->Count - 1; i >= 0; i--) {
      if (ch->Items[i].RecordNumber < log->LastRecord) {
        idx = i;
        break;
      }
    }
  }
  if (idx < 0) {
    ReleaseSRWLockShared(&g_evlog_lock);
    AdvSetError(ERROR_HANDLE_EOF);
    return FALSE;
  }

  DWORD written = 0;
  DWORD last_rec = log->LastRecord;
  BYTE *out = (BYTE *)buffer;
  while (idx >= 0 && (DWORD)idx < ch->Count) {
    DWORD rec_len = evlog_pack_record(
      &ch->Items[idx], wide, out + written, bytes - written
    );
    if (written + rec_len > bytes) {
      if (written == 0) {
        *needed = rec_len;
        ReleaseSRWLockShared(&g_evlog_lock);
        AdvSetError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
      }
      break;
    }
    last_rec = ch->Items[idx].RecordNumber;
    written += rec_len;
    idx += forward ? 1 : -1;
  }

  log->CursorSet = TRUE;
  log->LastRecord = last_rec;
  *read = written;
  *needed = 0;
  ReleaseSRWLockShared(&g_evlog_lock);
  return TRUE;
}

ADVAPI BOOL WINAPI ReadEventLogW(
  HANDLE h,
  DWORD flags,
  DWORD offset,
  LPVOID buffer,
  DWORD bytes,
  DWORD *read,
  DWORD *needed
)
{
  return read_event_log_impl(
    h, flags, offset, buffer, bytes, read, needed, TRUE
  );
}

ADVAPI BOOL WINAPI ReadEventLogA(
  HANDLE h,
  DWORD flags,
  DWORD offset,
  LPVOID buffer,
  DWORD bytes,
  DWORD *read,
  DWORD *needed
)
{
  return read_event_log_impl(
    h, flags, offset, buffer, bytes, read, needed, FALSE
  );
}

ADVAPI BOOL WINAPI GetNumberOfEventLogRecords(HANDLE h, PDWORD count)
{
  EVENT_LOG *log = event_log(h);
  if (!log) {
    return FALSE;
  }
  if (!count) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  if (log->HasRpc) {
    EVEN_BUF req = {};
    even_buf_bytes(&req, log->RpcCtx, 20);
    BYTE *rep = nullptr;
    DWORD rep_len = 0;
    BOOL ok = even_rpc_call(
      log->RpcBinding, EVEN_OP_NUM_RECORDS, &req, &rep, &rep_len
    );
    AdvFree(req.Data);
    if (ok && rep && rep_len >= 8) {
      DWORD val = 0;
      LONG st = 0;
      memcpy(&val, rep, 4);
      memcpy(&st, rep + 4, 4);
      AdvFree(rep);
      if (st == 0) {
        *count = val;
        return TRUE;
      }
      AdvSetStatus((NTSTATUS)st);
      return FALSE;
    }
    AdvFree(rep);
  }

  evlog_ensure_init();
  AcquireSRWLockShared(&g_evlog_lock);
  int ch_idx = log->Channel >= 0 && log->Channel < EVLOG_CHANNEL_COUNT
                 ? log->Channel
                 : EVLOG_CHANNEL_APP;
  *count = g_evlog_channels[ch_idx].Count;
  ReleaseSRWLockShared(&g_evlog_lock);
  return TRUE;
}

ADVAPI BOOL WINAPI GetOldestEventLogRecord(HANDLE h, PDWORD record)
{
  EVENT_LOG *log = event_log(h);
  if (!log) {
    return FALSE;
  }
  if (!record) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  if (log->HasRpc) {
    EVEN_BUF req = {};
    even_buf_bytes(&req, log->RpcCtx, 20);
    BYTE *rep = nullptr;
    DWORD rep_len = 0;
    BOOL ok = even_rpc_call(
      log->RpcBinding, EVEN_OP_OLDEST_RECORD, &req, &rep, &rep_len
    );
    AdvFree(req.Data);
    if (ok && rep && rep_len >= 8) {
      DWORD val = 0;
      LONG st = 0;
      memcpy(&val, rep, 4);
      memcpy(&st, rep + 4, 4);
      AdvFree(rep);
      if (st == 0) {
        *record = val;
        return TRUE;
      }
      AdvSetStatus((NTSTATUS)st);
      return FALSE;
    }
    AdvFree(rep);
  }

  evlog_ensure_init();
  AcquireSRWLockShared(&g_evlog_lock);
  int ch_idx = log->Channel >= 0 && log->Channel < EVLOG_CHANNEL_COUNT
                 ? log->Channel
                 : EVLOG_CHANNEL_APP;
  EVLOG_CHANNEL *ch = &g_evlog_channels[ch_idx];
  *record = ch->Count ? ch->Items[0].RecordNumber : (ch->NextRecord + 1);
  ReleaseSRWLockShared(&g_evlog_lock);
  return TRUE;
}

ADVAPI BOOL WINAPI ClearEventLogW(HANDLE h, LPCWSTR backup)
{
  EVENT_LOG *log = event_log(h);
  if (!log) {
    return FALSE;
  }
  if (backup) {
    AdvSetError(ERROR_NOT_SUPPORTED);
    return FALSE;
  }
  if (log->HasRpc) {
    EVEN_BUF req = {};
    even_buf_bytes(&req, log->RpcCtx, 20);
    even_buf_u32(&req, 0);
    BYTE *rep = nullptr;
    DWORD rep_len = 0;
    BOOL ok = even_rpc_call(
      log->RpcBinding, EVEN_OP_CLEAR_W, &req, &rep, &rep_len
    );
    AdvFree(req.Data);
    if (ok && rep && rep_len >= 4) {
      LONG st = 0;
      memcpy(&st, rep, 4);
      AdvFree(rep);
      if (st == 0) {
        log->LastRecord = 0;
        log->CursorSet = FALSE;
        return TRUE;
      }
      AdvSetStatus((NTSTATUS)st);
      return FALSE;
    }
    AdvFree(rep);
  }

  evlog_ensure_init();
  AcquireSRWLockExclusive(&g_evlog_lock);
  int ch_idx = log->Channel >= 0 && log->Channel < EVLOG_CHANNEL_COUNT
                 ? log->Channel
                 : EVLOG_CHANNEL_APP;
  g_evlog_channels[ch_idx].Count = 0;
  ReleaseSRWLockExclusive(&g_evlog_lock);
  log->LastRecord = 0;
  log->CursorSet = FALSE;
  return TRUE;
}

ADVAPI BOOL WINAPI ClearEventLogA(HANDLE h, LPCSTR backup)
{
  PWSTR wide = AdvAnsiToWide(backup);
  if (backup && !wide) {
    AdvSetError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
  }
  BOOL ok = ClearEventLogW(h, wide);
  AdvFree(wide);
  return ok;
}

ADVAPI BOOL WINAPI BackupEventLogW(HANDLE h, LPCWSTR file)
{
  if (!event_log(h)) {
    return FALSE;
  }
  if (!file) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  AdvSetError(ERROR_NOT_SUPPORTED);
  return FALSE;
}

ADVAPI DWORD WINAPI ProcessIdleTasks(void)
{
  SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
  return ERROR_SUCCESS;
}

ADVAPI BOOL WINAPI BackupEventLogA(HANDLE h, LPCSTR file)
{
  PWSTR wide = AdvAnsiToWide(file);
  if (file && !wide) {
    AdvSetError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
  }
  BOOL ok = BackupEventLogW(h, wide);
  AdvFree(wide);
  return ok;
}

ADVAPI HANDLE WINAPI OpenBackupEventLogW(LPCWSTR server, LPCWSTR file)
{
  if (!file) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }
  if (!AdvIsLocalSystem(server)) {
    AdvSetError(RPC_S_SERVER_UNAVAILABLE);
    return nullptr;
  }
  DWORD attributes = GetFileAttributesW(file);
  AdvSetError(
    attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_NOT_SUPPORTED
  );
  return nullptr;
}

ADVAPI HANDLE WINAPI OpenBackupEventLogA(LPCSTR server, LPCSTR file)
{
  if (!file) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }
  PWSTR s = AdvAnsiToWide(server);
  PWSTR f = AdvAnsiToWide(file);
  HANDLE h = (!server || s) && f ? OpenBackupEventLogW(s, f) : nullptr;
  AdvFree(s);
  AdvFree(f);
  return h;
}

ADVAPI BOOL WINAPI NotifyChangeEventLog(HANDLE h, HANDLE event)
{
  EVENT_LOG *log = event_log(h);
  if (!log) {
    return FALSE;
  }
  if (!event) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  if (log->HasRpc) {
    EVEN_BUF req = {};
    even_buf_bytes(&req, log->RpcCtx, 20);
    even_buf_u32(&req, GetCurrentProcessId());
    even_buf_u32(&req, GetCurrentThreadId());
    even_buf_u32(&req, (DWORD)(ULONG_PTR)event);
    BYTE *rep = nullptr;
    DWORD rep_len = 0;
    BOOL ok = even_rpc_call(
      log->RpcBinding, EVEN_OP_CHANGE_NOTIFY, &req, &rep, &rep_len
    );
    AdvFree(req.Data);
    if (ok && rep && rep_len >= 4) {
      LONG st = 0;
      memcpy(&st, rep, 4);
      AdvFree(rep);
      if (st == 0) {
        return TRUE;
      }
      AdvSetStatus((NTSTATUS)st);
      return FALSE;
    }
    AdvFree(rep);
  }

  AcquireSRWLockExclusive(&g_evlog_lock);
  int ch_idx = log->Channel >= 0 && log->Channel < EVLOG_CHANNEL_COUNT
                 ? log->Channel
                 : EVLOG_CHANNEL_APP;
  g_evlog_channels[ch_idx].NotifyEvent = event;
  log->LocalNotify = event;
  ReleaseSRWLockExclusive(&g_evlog_lock);
  return TRUE;
}

ADVAPI BOOL WINAPI ReportEventW(
  HANDLE h,
  WORD type,
  WORD category,
  DWORD id,
  PSID user,
  WORD count,
  DWORD data_size,
  LPCWSTR *strings,
  LPVOID data
)
{
  (void)user;
  EVENT_SOURCE *s = event_source(h);
  if (!s) {
    return FALSE;
  }
  if (count && !strings) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  if (s->HasRpc) {
    evlog_ensure_init();
    WORD send_cnt = count > 256u ? 256u : count;
    DWORD send_data = data && data_size ? (data_size > 0xf000u ? 0xf000u : data_size) : 0;
    EVEN_BUF req = {};
    even_buf_bytes(&req, s->RpcCtx, 20);
    even_buf_u32(&req, evlog_now_unix());
    even_buf_u16(&req, type);
    even_buf_u16(&req, category);
    even_buf_u32(&req, id);
    even_buf_u16(&req, send_cnt);
    even_buf_u32(&req, send_data);
    even_buf_ustr(&req, g_evlog_computer);
    even_buf_u32(&req, 0);
    if (send_cnt) {
      even_buf_u32(&req, 0x00020001u);
      even_buf_u32(&req, send_cnt);
      for (WORD i = 0; i < send_cnt; i++) {
        even_buf_u32(&req, 0x00020010u + i);
      }
      for (WORD i = 0; i < send_cnt; i++) {
        even_buf_ustr(&req, strings[i] ? strings[i] : L"");
      }
    }
    else {
      even_buf_u32(&req, 0);
    }
    if (send_data) {
      even_buf_u32(&req, 0x00020002u);
      even_buf_u32(&req, send_data);
      even_buf_bytes(&req, data, send_data);
    }
    else {
      even_buf_u32(&req, 0);
    }
    even_buf_u16(&req, 0);
    even_buf_u32(&req, 0);
    even_buf_u32(&req, 0);

    BYTE *rep = nullptr;
    DWORD rep_len = 0;
    BOOL ok = even_rpc_call(
      s->RpcBinding, EVEN_OP_REPORT_W, &req, &rep, &rep_len
    );
    AdvFree(req.Data);
    if (ok && rep && rep_len >= 12) {
      LONG st = 0;
      memcpy(&st, rep + 8, 4);
      AdvFree(rep);
      if (st == 0) {
        return TRUE;
      }
      AdvSetStatus((NTSTATUS)st);
      return FALSE;
    }
    AdvFree(rep);
  }

  evlog_ensure_init();
  AcquireSRWLockExclusive(&g_evlog_lock);
  evlog_append_locked(
    s->Channel, evlog_now_unix(), s->Name, id, type, category, count,
    strings, data, data_size, TRUE
  );
  ReleaseSRWLockExclusive(&g_evlog_lock);
  return TRUE;
}

ADVAPI BOOL WINAPI ReportEventA(
  HANDLE h,
  WORD type,
  WORD category,
  DWORD id,
  PSID user,
  WORD count,
  DWORD data_size,
  LPCSTR *strings,
  LPVOID data
)
{
  if (count && !strings) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  PWSTR *wide = count ? AdvAllocZero(count * sizeof(PWSTR)) : nullptr;
  if (count && !wide) {
    AdvSetError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
  }
  for (WORD i = 0; i < count; i++) {
    wide[i] = AdvAnsiToWide(strings[i]);
  }
  BOOL ok = ReportEventW(
    h, type, category, id, user, count, data_size, (LPCWSTR *)wide, data
  );
  for (WORD i = 0; i < count; i++) {
    AdvFree(wide[i]);
  }
  AdvFree(wide);
  return ok;
}

static volatile LONG g_predef_cache_disabled;

ADVAPI LSTATUS WINAPI RegDisablePredefinedCache(void)
{
  InterlockedExchange(&g_predef_cache_disabled, 1);
  return ERROR_SUCCESS;
}

/*
 * a predefined key stands for another key from now on, or for itself again with none: an installer registers its
 * classes under a key of its own this way. as advapi32 of windows 11 does it: the first handle must be a
 * predefined one and the second must not, and kernelbase, which keeps the table of the predefined keys, remaps it.
 */
static BOOL predefined_key(HKEY key)
{
    ULONG_PTR value = (ULONG_PTR)key;
    return value == (ULONG_PTR)(LONG_PTR)(LONG)0x80000050 || value == (ULONG_PTR)(LONG_PTR)(LONG)0x80000060 ||
           value - (ULONG_PTR)(LONG_PTR)(LONG)0x80000000 <= 7;
}

ADVAPI LSTATUS WINAPI RegOverridePredefKey(HKEY key, HKEY new_key)
{
    if (!predefined_key(key) || predefined_key(new_key))
        return ERROR_INVALID_HANDLE;
    typedef NTSTATUS(WINAPI *REMAP)(HANDLE, HANDLE);
    REMAP remap = (REMAP)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "RemapPredefinedHandleInternal");
    if (!remap)
        return ERROR_CALL_NOT_IMPLEMENTED;
    return RtlNtStatusToDosError(remap(key, new_key));
}

/* ---------------------------------------------------------------- hardware profiles */

typedef struct HW_PROFILE_INFOW {
    DWORD dwDockInfo;
    WCHAR szHwProfileGuid[39];
    WCHAR szHwProfileName[80];
} HW_PROFILE_INFOW;

typedef struct HW_PROFILE_INFOA {
    DWORD dwDockInfo;
    CHAR szHwProfileGuid[39];
    CHAR szHwProfileName[80];
} HW_PROFILE_INFOA;

#define DOCKINFO_UNDOCKED 0x1
#define DOCKINFO_DOCKED 0x2
#define DOCKINFO_USER_SUPPLIED 0x4

/* reads the current profile from IDConfigDB, else the dock state windows reports without one. */
ADVAPI BOOL WINAPI GetCurrentHwProfileW(HW_PROFILE_INFOW *info)
{
    if (!info) {
        AdvSetError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    HKEY db = nullptr, profile = nullptr, dock = nullptr;
    DWORD current = 1, size = sizeof(current);
    WCHAR path[64];
    BOOL ok = !RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Control\\IDConfigDB", 0,
                             KEY_QUERY_VALUE, &db) &&
              !RegQueryValueExW(db, L"CurrentConfig", nullptr, nullptr, (LPBYTE)&current, &size) &&
              _snwprintf(path, RTL_NUMBER_OF(path), L"Hardware Profiles\\%04u", current) > 0 &&
              !RegOpenKeyExW(db, path, 0, KEY_QUERY_VALUE, &profile) &&
              !RegOpenKeyExW(db, L"CurrentDockInfo", 0, KEY_QUERY_VALUE, &dock);
    if (ok) {
        size = sizeof(DWORD);
        if (RegQueryValueExW(dock, L"DockingState", nullptr, nullptr, (LPBYTE)&info->dwDockInfo, &size) ||
            !info->dwDockInfo || (info->dwDockInfo & 3) == 3) {
            size = sizeof(DWORD);
            if (RegQueryValueExW(profile, L"DockState", nullptr, nullptr, (LPBYTE)&info->dwDockInfo, &size) ||
                !info->dwDockInfo)
                info->dwDockInfo = DOCKINFO_UNDOCKED | DOCKINFO_DOCKED | DOCKINFO_USER_SUPPLIED;
        }
        size = sizeof(info->szHwProfileGuid);
        if (RegQueryValueExW(profile, L"HwProfileGuid", nullptr, nullptr, (LPBYTE)info->szHwProfileGuid, &size))
            info->szHwProfileGuid[0] = 0;
        info->szHwProfileGuid[RTL_NUMBER_OF(info->szHwProfileGuid) - 1] = 0;
        size = sizeof(info->szHwProfileName);
        if (RegQueryValueExW(profile, L"FriendlyName", nullptr, nullptr, (LPBYTE)info->szHwProfileName, &size))
            info->szHwProfileName[0] = 0;
        info->szHwProfileName[RTL_NUMBER_OF(info->szHwProfileName) - 1] = 0;
    } else {
        AdvSetError(ERROR_REGISTRY_CORRUPT);
    }
    if (db)
        RegCloseKey(db);
    if (profile)
        RegCloseKey(profile);
    if (dock)
        RegCloseKey(dock);
    return ok;
}

ADVAPI BOOL WINAPI GetCurrentHwProfileA(HW_PROFILE_INFOA *info)
{
    if (!info) {
        AdvSetError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    HW_PROFILE_INFOW w;
    memset(&w, 0, sizeof(w));
    if (!GetCurrentHwProfileW(&w))
        return FALSE;
    info->dwDockInfo = w.dwDockInfo;
    if (!WideCharToMultiByte(CP_ACP, 0, w.szHwProfileGuid, -1, info->szHwProfileGuid, sizeof(info->szHwProfileGuid),
                             nullptr, nullptr) ||
        !WideCharToMultiByte(CP_ACP, 0, w.szHwProfileName, -1, info->szHwProfileName, sizeof(info->szHwProfileName),
                             nullptr, nullptr)) {
        AdvSetError(ERROR_INTERNAL_ERROR);
        return FALSE;
    }
    return TRUE;
}

/* ---------------------------------------------------------------- windows 3.1 registry values */

/* the default value of a subkey, always a string, as the 16-bit registry stored it. */
ADVAPI LSTATUS WINAPI RegSetValueW(HKEY key, LPCWSTR subkey, DWORD type, LPCWSTR data, DWORD size)
{
    if (type != REG_SZ || !data)
        return ERROR_INVALID_PARAMETER;
    HKEY target = key;
    if (subkey && *subkey) {
        LSTATUS error = RegCreateKeyExW(key, subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &target, nullptr);
        if (error)
            return error;
    }
    LSTATUS error = RegSetValueExW(target, nullptr, 0, REG_SZ, (const BYTE *)data,
                                   (DWORD)(wcslen(data) + 1) * sizeof(WCHAR));
    if (target != key)
        RegCloseKey(target);
    return error;
}

ADVAPI LSTATUS WINAPI RegSetValueA(HKEY key, LPCSTR subkey, DWORD type, LPCSTR data, DWORD size)
{
    if (type != REG_SZ || !data)
        return ERROR_INVALID_PARAMETER;
    PWSTR s = AdvAnsiToWide(subkey), d = AdvAnsiToWide(data);
    LSTATUS error = (!subkey || s) && d ? RegSetValueW(key, s, type, d, 0) : ERROR_NOT_ENOUGH_MEMORY;
    AdvFree(s);
    AdvFree(d);
    return error;
}

ADVAPI LSTATUS WINAPI RegQueryValueW(HKEY key, LPCWSTR subkey, LPWSTR data, PLONG size)
{
    if (data && !size)
        return ERROR_INVALID_PARAMETER;
    HKEY target = key;
    if (subkey && *subkey) {
        LSTATUS error = RegOpenKeyExW(key, subkey, 0, KEY_QUERY_VALUE, &target);
        if (error)
            return error;
    }
    DWORD type, bytes = size ? (DWORD)*size : 0;
    LSTATUS error = RegQueryValueExW(target, nullptr, nullptr, &type, (BYTE *)data, size ? &bytes : nullptr);
    if (error == ERROR_FILE_NOT_FOUND) {
        /* a key without a default value reads as an empty string. */
        bytes = sizeof(WCHAR);
        error = data && size && *size < (LONG)bytes ? ERROR_MORE_DATA : ERROR_SUCCESS;
        if (!error && data)
            data[0] = 0;
    } else if (!error && type != REG_SZ && type != REG_EXPAND_SZ) {
        error = ERROR_INVALID_DATA;
    }
    if (size && (!error || error == ERROR_MORE_DATA))
        *size = (LONG)bytes;
    if (target != key)
        RegCloseKey(target);
    return error;
}

ADVAPI LSTATUS WINAPI RegQueryValueA(HKEY key, LPCSTR subkey, LPSTR data, PLONG size)
{
    if (data && !size)
        return ERROR_INVALID_PARAMETER;
    PWSTR s = AdvAnsiToWide(subkey);
    if (subkey && !s)
        return ERROR_NOT_ENOUGH_MEMORY;
    LONG wide_size = 0;
    LSTATUS error = RegQueryValueW(key, s, nullptr, &wide_size);
    PWSTR w = !error ? AdvAlloc(wide_size + sizeof(WCHAR)) : nullptr;
    if (!error && !w)
        error = ERROR_NOT_ENOUGH_MEMORY;
    if (!error)
        error = RegQueryValueW(key, s, w, &wide_size);
    if (!error) {
        w[wide_size / sizeof(WCHAR)] = 0;
        int need = WideCharToMultiByte(CP_ACP, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (data && *size < need)
            error = ERROR_MORE_DATA;
        else if (data)
            WideCharToMultiByte(CP_ACP, 0, w, -1, data, *size, nullptr, nullptr);
        if (size)
            *size = need;
    }
    AdvFree(w);
    AdvFree(s);
    return error;
}

/* ---------------------------------------------------------------- text detection */

#define IS_TEXT_UNICODE_ASCII16 0x0001
#define IS_TEXT_UNICODE_STATISTICS 0x0002
#define IS_TEXT_UNICODE_CONTROLS 0x0004
#define IS_TEXT_UNICODE_SIGNATURE 0x0008
#define IS_TEXT_UNICODE_REVERSE_ASCII16 0x0010
#define IS_TEXT_UNICODE_REVERSE_STATISTICS 0x0020
#define IS_TEXT_UNICODE_REVERSE_CONTROLS 0x0040
#define IS_TEXT_UNICODE_REVERSE_SIGNATURE 0x0080
#define IS_TEXT_UNICODE_ILLEGAL_CHARS 0x0100
#define IS_TEXT_UNICODE_ODD_LENGTH 0x0200
#define IS_TEXT_UNICODE_NULL_BYTES 0x1000
#define IS_TEXT_UNICODE_UNICODE_MASK 0x000F
#define IS_TEXT_UNICODE_REVERSE_MASK 0x00F0
#define IS_TEXT_UNICODE_NOT_UNICODE_MASK 0x0F00

static BOOL is_control(WCHAR c)
{
    return c == L'\r' || c == L'\n' || c == L'\t' || c == L' ' || c == 0x3000;
}

/*
 * runs the tests the caller asks for, all of them when result is NULL, and reports each that held. the text is
 * utf-16 when a utf-16 test holds and no test against it does.
 */
ADVAPI BOOL WINAPI IsTextUnicode(const void *buffer, int size, LPINT result)
{
    const BYTE *bytes = buffer;
    const WCHAR *text = buffer;
    int wanted = result ? *result : 0xFFFF, found = 0, n = size / 2;
    if (!buffer || size < 2) {
        if (result)
            *result = 0;
        return FALSE;
    }
    if (size & 1)
        found |= IS_TEXT_UNICODE_ODD_LENGTH;
    if (text[0] == 0xFEFF)
        found |= IS_TEXT_UNICODE_SIGNATURE;
    if (text[0] == 0xFFFE)
        found |= IS_TEXT_UNICODE_REVERSE_SIGNATURE;
    BOOL ascii = TRUE, reverse_ascii = TRUE, controls = FALSE, reverse_controls = FALSE, illegal = FALSE;
    int high_low = 0, low_high = 0;
    for (int i = 0; i < n; i++) {
        WCHAR c = text[i], r = (WCHAR)(c >> 8 | c << 8);
        if (c >= 0x100)
            ascii = FALSE;
        if (r >= 0x100)
            reverse_ascii = FALSE;
        if (is_control(c))
            controls = TRUE;
        if (is_control(r))
            reverse_controls = TRUE;
        if (c == 0xFFFF || c == 0xFFFE)
            illegal = TRUE;
        if (!(c & 0xFF00) && (c & 0xFF))
            low_high++;
        if (!(c & 0xFF) && (c & 0xFF00))
            high_low++;
    }
    if (ascii)
        found |= IS_TEXT_UNICODE_ASCII16;
    if (reverse_ascii && !ascii)
        found |= IS_TEXT_UNICODE_REVERSE_ASCII16;
    if (controls)
        found |= IS_TEXT_UNICODE_CONTROLS;
    if (reverse_controls && !controls)
        found |= IS_TEXT_UNICODE_REVERSE_CONTROLS;
    if (illegal)
        found |= IS_TEXT_UNICODE_ILLEGAL_CHARS;
    /* statistics: utf-16 western text mostly has zero high bytes. */
    if (low_high * 2 > n)
        found |= IS_TEXT_UNICODE_STATISTICS;
    else if (high_low * 2 > n)
        found |= IS_TEXT_UNICODE_REVERSE_STATISTICS;
    for (int i = 0; i < size; i++) {
        if (!bytes[i]) {
            found |= IS_TEXT_UNICODE_NULL_BYTES;
            break;
        }
    }
    found &= wanted;
    if (result)
        *result = found;
    if (found & (IS_TEXT_UNICODE_NOT_UNICODE_MASK | IS_TEXT_UNICODE_REVERSE_MASK))
        return FALSE;
    return (found & IS_TEXT_UNICODE_UNICODE_MASK) != 0;
}

/* ---------------------------------------------------------------- local security authority */

ADVAPI ULONG WINAPI LsaNtStatusToWinError(NTSTATUS status)
{
    return RtlNtStatusToDosError(status);
}

/* ---------------------------------------------------------------- remote registry */

LSTATUS AdvOpenPredefinedKey(HKEY key, HKEY *result)
{
    *result = nullptr;
    return RegOpenKeyExW(key, nullptr, 0, MAXIMUM_ALLOWED, result);
}

/*
 * a key of this machine's registry, as its own handle for keys that have one. flags are only checked for a named
 * machine: bits above 7, or bits 1 and 4 together, give ERROR_INVALID_PARAMETER. no other machine is reachable since
 * the remote registry service has no peer: ERROR_BAD_NETPATH, what windows gives when no transport finds the machine.
 * "." and "localhost" are assumed to name this machine, like the computer name.
 */
ADVAPI LSTATUS WINAPI RegConnectRegistryExW(LPCWSTR machine, HKEY key, ULONG flags, HKEY *result)
{
    if (machine && *machine) {
        if ((flags & 0xFFFFFFF8) || (flags & 5) == 5)
            return ERROR_INVALID_PARAMETER;
        if (!AdvIsLocalSystem(machine))
            return ERROR_BAD_NETPATH;
    }
    if (!result)
        return ERROR_INVALID_PARAMETER;
    switch ((ULONG)(ULONG_PTR)key) {
    case 0x80000000: /* HKEY_CLASSES_ROOT */
    case 0x80000001: /* HKEY_CURRENT_USER */
    case 0x80000002: /* HKEY_LOCAL_MACHINE */
    case 0x80000003: /* HKEY_USERS */
        return AdvOpenPredefinedKey(key, result);
    case 0x80000004: /* HKEY_PERFORMANCE_DATA */
    case 0x80000005: /* HKEY_CURRENT_CONFIG */
    case 0x80000006: /* HKEY_DYN_DATA */
    case 0x80000050: /* HKEY_PERFORMANCE_TEXT */
    case 0x80000060: /* HKEY_PERFORMANCE_NLSTEXT */
        *result = key;
        return ERROR_SUCCESS;
    }
    return ERROR_INVALID_HANDLE;
}

ADVAPI LSTATUS WINAPI RegConnectRegistryW(LPCWSTR machine, HKEY key, HKEY *result)
{
    return RegConnectRegistryExW(machine, key, 0, result);
}

ADVAPI LSTATUS WINAPI RegConnectRegistryExA(LPCSTR machine, HKEY key, ULONG flags, HKEY *result)
{
    PWSTR wide = AdvAnsiToWide(machine);
    if (machine && !wide)
        return ERROR_NOT_ENOUGH_MEMORY;
    LSTATUS status = RegConnectRegistryExW(wide, key, flags, result);
    AdvFree(wide);
    return status;
}

ADVAPI LSTATUS WINAPI RegConnectRegistryA(LPCSTR machine, HKEY key, HKEY *result)
{
    return RegConnectRegistryExA(machine, key, 0, result);
}

/*
 * registry reflection between the 32-bit and 64-bit views, which early 64-bit windows had and later dropped. the calls
 * remain for 32-bit programs written for it. no key is reflected, so disabling and enabling succeed and none is ever
 * found disabled; native 64-bit callers get what windows answers them.
 */
static volatile LONG g_reflection_ops;

ADVAPI LSTATUS WINAPI RegDisableReflectionKey(HKEY key)
{
  if (!key) {
    return ERROR_INVALID_HANDLE;
  }

  InterlockedIncrement(&g_reflection_ops);
#ifdef _WIN64
  return ERROR_CALL_NOT_IMPLEMENTED;
#else
  return ERROR_SUCCESS;
#endif
}

ADVAPI LSTATUS WINAPI RegEnableReflectionKey(HKEY key)
{
  if (!key) {
    return ERROR_INVALID_HANDLE;
  }

  InterlockedIncrement(&g_reflection_ops);
#ifdef _WIN64
  return ERROR_CALL_NOT_IMPLEMENTED;
#else
  return ERROR_SUCCESS;
#endif
}

/*
 * renames a key, the key itself or a subkey of it. Windows asks the kernel to change the name in place. the kernel
 * of Mime has no such call, so the key is made again under the new name with a copy of its tree and the old one is
 * deleted: a handle to the old key stays open on a deleted key, which Windows would have renamed.
 */
ADVAPI LSTATUS WINAPI RegRenameKey(HKEY key, LPCWSTR subkey, LPCWSTR new_name)
{
    HKEY target = key;
    LSTATUS error = ERROR_SUCCESS;
    if (subkey) {
        error = RegOpenKeyExW(key, subkey, 0, KEY_READ | KEY_WRITE | DELETE, &target);
        if (error)
            return error;
    }
    HKEY parent = nullptr, created = nullptr;
    union {
        ULONG Length;
        BYTE Bytes[sizeof(ULONG) + 2 * 1024];
    } info;
    ULONG returned = 0;
    if (!new_name || !*new_name || wcschr(new_name, L'\\')) {
        error = ERROR_INVALID_PARAMETER;
        goto done;
    }
    if (!NT_SUCCESS(NtQueryKey(target, 3, &info, sizeof(info), &returned)) ||
        info.Length > sizeof(info) - sizeof(ULONG)) {
        error = ERROR_INVALID_HANDLE;
        goto done;
    }
    {
        WCHAR *path = (WCHAR *)(info.Bytes + sizeof(ULONG));
        ULONG chars = info.Length / sizeof(WCHAR);
        ULONG leaf = chars;
        while (leaf && path[leaf - 1] != L'\\')
            leaf--;
        /* the roots of the registry and of its hives have no parent to rename in. */
        if (leaf < 2 || leaf <= wcslen(L"\\REGISTRY\\X")) {
            error = ERROR_ACCESS_DENIED;
            goto done;
        }
        WCHAR old_name[256];
        if (chars - leaf >= RTL_NUMBER_OF(old_name)) {
            error = ERROR_INVALID_PARAMETER;
            goto done;
        }
        memcpy(old_name, path + leaf, (chars - leaf) * sizeof(WCHAR));
        old_name[chars - leaf] = 0;
        UNICODE_STRING name = {(USHORT)((leaf - 1) * sizeof(WCHAR)), (USHORT)((leaf - 1) * sizeof(WCHAR)), path};
        OBJECT_ATTRIBUTES attributes;
        InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
        NTSTATUS status = NtOpenKey((PHANDLE)&parent, KEY_READ | KEY_WRITE | DELETE, &attributes);
        if (!NT_SUCCESS(status)) {
            error = RtlNtStatusToDosError(status);
            goto done;
        }
        HKEY existing;
        if (!RegOpenKeyExW(parent, new_name, 0, KEY_READ, &existing)) {
            RegCloseKey(existing);
            error = ERROR_ALREADY_EXISTS;
            goto done;
        }
        error = RegCreateKeyExW(parent, new_name, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &created, nullptr);
        if (error)
            goto done;
        error = RegCopyTreeW(target, nullptr, created);
        RegCloseKey(created);
        created = nullptr;
        if (error) {
            RegDeleteTreeW(parent, new_name);
            goto done;
        }
        if (target != key)
            RegCloseKey(target);
        target = key;
        error = RegDeleteTreeW(parent, old_name);
        if (error)
            RegDeleteTreeW(parent, new_name);
    }
done:
    if (created)
        RegCloseKey(created);
    if (parent)
        RegCloseKey(parent);
    if (target != key)
        RegCloseKey(target);
    return error;
}

ADVAPI LSTATUS WINAPI RegQueryReflectionKey(HKEY key, BOOL *disabled)
{
    (void)key;
#ifdef _WIN64
    (void)disabled;
    return ERROR_CALL_NOT_IMPLEMENTED;
#else
    if (!disabled)
        return ERROR_INVALID_PARAMETER;
    *disabled = FALSE;
    return ERROR_SUCCESS;
#endif
}

/* ---------------------------------------------------------------- transacted registry keys */

#define ERROR_INVALID_TRANSACTION_ 6700L

/*
 * keys cannot be opened or made inside a transaction, because no transaction can be made: the transaction manager
 * is not there. a handle that is not one fails the way a handle of another kind of object does.
 */
static LSTATUS transacted(HANDLE transaction)
{
    if (!transaction || transaction == INVALID_HANDLE_VALUE)
        return ERROR_INVALID_TRANSACTION_;
    return ERROR_INVALID_HANDLE;
}

ADVAPI LSTATUS WINAPI RegOpenKeyTransactedW(HKEY key, LPCWSTR subkey, DWORD options, REGSAM access, HKEY *result,
                                            HANDLE transaction, PVOID extended)
{
    if (extended)
        return ERROR_INVALID_PARAMETER;
    return transacted(transaction);
}

ADVAPI LSTATUS WINAPI RegOpenKeyTransactedA(HKEY key, LPCSTR subkey, DWORD options, REGSAM access, HKEY *result,
                                            HANDLE transaction, PVOID extended)
{
    if (extended)
        return ERROR_INVALID_PARAMETER;
    return transacted(transaction);
}

ADVAPI LSTATUS WINAPI RegCreateKeyTransactedW(HKEY key, LPCWSTR subkey, DWORD reserved, LPWSTR key_class, DWORD options,
                                              REGSAM access, PVOID security, HKEY *result, LPDWORD disposition,
                                              HANDLE transaction, PVOID extended)
{
    if (reserved || extended)
        return ERROR_INVALID_PARAMETER;
    return transacted(transaction);
}

ADVAPI LSTATUS WINAPI RegCreateKeyTransactedA(HKEY key, LPCSTR subkey, DWORD reserved, LPSTR key_class, DWORD options,
                                              REGSAM access, PVOID security, HKEY *result, LPDWORD disposition,
                                              HANDLE transaction, PVOID extended)
{
    if (reserved || extended)
        return ERROR_INVALID_PARAMETER;
    return transacted(transaction);
}

ADVAPI LSTATUS WINAPI RegDeleteKeyTransactedW(
  HKEY key, LPCWSTR subkey, REGSAM sam_desired, DWORD reserved,
  HANDLE transaction, PVOID extended)
{
  (void)key;
  (void)sam_desired;
  if (!subkey || reserved || extended) {
    return ERROR_INVALID_PARAMETER;
  }
  return transacted(transaction);
}

ADVAPI LSTATUS WINAPI RegDeleteKeyTransactedA(
  HKEY key, LPCSTR subkey, REGSAM sam_desired, DWORD reserved,
  HANDLE transaction, PVOID extended)
{
  (void)key;
  (void)sam_desired;
  if (!subkey || reserved || extended) {
    return ERROR_INVALID_PARAMETER;
  }
  return transacted(transaction);
}

static SRWLOCK g_misc_lock = SRWLOCK_INIT;
static BOOLEAN g_hiberboot_flag = FALSE;

ADVAPI DWORD WINAPI CheckForHiberboot(
  PBOOLEAN hiberboot, BOOLEAN clear_flag)
{
  if (!hiberboot) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockExclusive(&g_misc_lock);
  *hiberboot = g_hiberboot_flag;
  if (clear_flag) {
    g_hiberboot_flag = FALSE;
  }
  ReleaseSRWLockExclusive(&g_misc_lock);
  return ERROR_SUCCESS;
}

typedef struct OPERATION_START_PARAMS_RAW {
  ULONG Version;
  ULONG OperationId;
  ULONG Flags;
} OPERATION_START_PARAMS_RAW;

typedef struct OPERATION_END_PARAMS_RAW {
  ULONG Version;
  ULONG OperationId;
  ULONG Flags;
} OPERATION_END_PARAMS_RAW;

#define MAX_ACTIVE_OPS 32
static ULONG g_active_ops[MAX_ACTIVE_OPS];
static BOOL g_active_op_used[MAX_ACTIVE_OPS];

ADVAPI BOOL WINAPI OperationStart(const OPERATION_START_PARAMS_RAW *params)
{
  if (!params || params->Version != 1 || params->OperationId == 0) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  AcquireSRWLockExclusive(&g_misc_lock);
  for (DWORD i = 0; i < MAX_ACTIVE_OPS; i++) {
    if (!g_active_op_used[i] || g_active_ops[i] == params->OperationId) {
      g_active_ops[i] = params->OperationId;
      g_active_op_used[i] = TRUE;
      break;
    }
  }
  ReleaseSRWLockExclusive(&g_misc_lock);
  return TRUE;
}

ADVAPI BOOL WINAPI OperationEnd(const OPERATION_END_PARAMS_RAW *params)
{
  if (!params || params->Version != 1 || params->OperationId == 0) {
    AdvSetError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  AcquireSRWLockExclusive(&g_misc_lock);
  for (DWORD i = 0; i < MAX_ACTIVE_OPS; i++) {
    if (g_active_op_used[i] && g_active_ops[i] == params->OperationId) {
      g_active_op_used[i] = FALSE;
      break;
    }
  }
  ReleaseSRWLockExclusive(&g_misc_lock);
  return TRUE;
}

typedef struct IDLE_TASK_ENTRY {
  struct IDLE_TASK_ENTRY *Next;
  DWORD TaskId;
  HANDLE StartEvent;
  HANDLE StopEvent;
} IDLE_TASK_ENTRY;

static IDLE_TASK_ENTRY *g_idle_tasks = nullptr;

ADVAPI DWORD WINAPI RegisterIdleTask(
  DWORD task_id, HANDLE *task_handle, HANDLE *start_event, HANDLE *stop_event)
{
  if (!task_handle || !start_event || !stop_event) {
    return ERROR_INVALID_PARAMETER;
  }
  *task_handle = nullptr;
  *start_event = nullptr;
  *stop_event = nullptr;

  HANDLE ev_start = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  HANDLE ev_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!ev_start || !ev_stop) {
    if (ev_start) {
      CloseHandle(ev_start);
    }
    if (ev_stop) {
      CloseHandle(ev_stop);
    }
    return GetLastError();
  }

  IDLE_TASK_ENTRY *entry = AdvAllocZero(sizeof(*entry));
  if (!entry) {
    CloseHandle(ev_start);
    CloseHandle(ev_stop);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  entry->TaskId = task_id;
  entry->StartEvent = ev_start;
  entry->StopEvent = ev_stop;

  AcquireSRWLockExclusive(&g_misc_lock);
  entry->Next = g_idle_tasks;
  g_idle_tasks = entry;
  ReleaseSRWLockExclusive(&g_misc_lock);

  *task_handle = entry;
  *start_event = ev_start;
  *stop_event = ev_stop;
  return ERROR_SUCCESS;
}

ADVAPI void WINAPI UnregisterIdleTask(
  HANDLE task_handle, HANDLE start_event, HANDLE stop_event)
{
  if (!task_handle) {
    return;
  }
  AcquireSRWLockExclusive(&g_misc_lock);
  IDLE_TASK_ENTRY **link = &g_idle_tasks;
  while (*link && *link != task_handle) {
    link = &(*link)->Next;
  }
  IDLE_TASK_ENTRY *found = *link;
  if (found) {
    *link = found->Next;
  }
  ReleaseSRWLockExclusive(&g_misc_lock);

  if (found) {
    if (found->StartEvent) {
      CloseHandle(found->StartEvent);
    }
    if (found->StopEvent) {
      CloseHandle(found->StopEvent);
    }
    AdvFree(found);
  }
  else {
    if (start_event) {
      CloseHandle(start_event);
    }
    if (stop_event) {
      CloseHandle(stop_event);
    }
  }
}

ADVAPI DWORD WINAPI ProcessIdleTasksW(
  DWORD count, PVOID reserved1, PVOID reserved2, PVOID reserved3)
{
  (void)count;
  (void)reserved1;
  (void)reserved2;
  (void)reserved3;
  AcquireSRWLockShared(&g_misc_lock);
  for (IDLE_TASK_ENTRY *e = g_idle_tasks; e; e = e->Next) {
    if (e->StartEvent) {
      SetEvent(e->StartEvent);
    }
  }
  ReleaseSRWLockShared(&g_misc_lock);
  return ERROR_SUCCESS;
}

#ifndef ERROR_WMI_INSTANCE_NOT_FOUND
#define ERROR_WMI_INSTANCE_NOT_FOUND 4201L
#endif
#define WNODE_FLAG_ALL_DATA_ 0x00000001u
#define WNODE_FLAG_SINGLE_INSTANCE_ 0x00000002u

typedef struct WMI_INSTANCE_NODE {
  struct WMI_INSTANCE_NODE *Next;
  WCHAR Name[128];
  ULONG Version;
  ULONG DataSize;
  BYTE *Data;
} WMI_INSTANCE_NODE;

typedef struct WMI_BLOCK {
  struct WMI_BLOCK *Next;
  GUID Guid;
  ULONG Access;
  WMI_INSTANCE_NODE *Instances;
} WMI_BLOCK;

typedef struct WMI_NOTIF_NODE {
  struct WMI_NOTIF_NODE *Next;
  GUID Guid;
  PVOID DeliveryInfo;
  ULONG_PTR DeliveryCtx;
  ULONG Flags;
} WMI_NOTIF_NODE;

typedef struct WNODE_HEADER_RAW {
  ULONG BufferSize;
  ULONG ProviderId;
  ULONGLONG HistoricalContext;
  LARGE_INTEGER TimeStamp;
  GUID Guid;
  ULONG ClientContext;
  ULONG Flags;
} WNODE_HEADER_RAW;

typedef struct WNODE_ALL_DATA_RAW {
  WNODE_HEADER_RAW Header;
  ULONG DataBlockOffset;
  ULONG InstanceCount;
  ULONG OffsetInstanceNameOffsets;
  ULONG FixedInstanceSize;
} WNODE_ALL_DATA_RAW;

typedef struct WNODE_SINGLE_INST_RAW {
  WNODE_HEADER_RAW Header;
  ULONG OffsetInstanceName;
  ULONG InstanceIndex;
  ULONG DataBlockOffset;
  ULONG SizeDataBlock;
} WNODE_SINGLE_INST_RAW;

typedef struct WMIGUIDINFO_RAW {
  ULONG Size;
  BOOLEAN IsExpensive;
} WMIGUIDINFO_RAW;

static SRWLOCK g_wmi_lock = SRWLOCK_INIT;
static WMI_BLOCK *g_wmi_blocks = nullptr;
static WMI_NOTIF_NODE *g_wmi_notifs = nullptr;

static WMI_BLOCK *wmi_find_block(HANDLE h)
{
  for (WMI_BLOCK *b = g_wmi_blocks; b; b = b->Next) {
    if (b == h) {
      return b;
    }
  }
  return nullptr;
}

static WMI_INSTANCE_NODE *wmi_find_inst(WMI_BLOCK *b, LPCWSTR name)
{
  for (WMI_INSTANCE_NODE *n = b->Instances; n; n = n->Next) {
    if (!_wcsicmp(n->Name, name)) {
      return n;
    }
  }
  return nullptr;
}

static BOOL wmi_ansi_to_stack(LPCSTR src, WCHAR *dst, DWORD cap)
{
  if (!src) {
    return FALSE;
  }
  int n = MultiByteToWideChar(CP_ACP, 0, src, -1, dst, (int)cap);
  return n > 0;
}

ADVAPI ULONG WINAPI WmiOpenBlock(
  const GUID *guid, ULONG access, HANDLE *block)
{
  if (!guid || !block) {
    return ERROR_INVALID_PARAMETER;
  }
  *block = nullptr;
  WMI_BLOCK *b = AdvAllocZero(sizeof(*b));
  if (!b) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  b->Guid = *guid;
  b->Access = access;
  AcquireSRWLockExclusive(&g_wmi_lock);
  b->Next = g_wmi_blocks;
  g_wmi_blocks = b;
  ReleaseSRWLockExclusive(&g_wmi_lock);
  *block = b;
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiCloseBlock(HANDLE block)
{
  AcquireSRWLockExclusive(&g_wmi_lock);
  WMI_BLOCK **link = &g_wmi_blocks;
  while (*link && *link != block) {
    link = &(*link)->Next;
  }
  WMI_BLOCK *b = *link;
  if (b) {
    *link = b->Next;
  }
  ReleaseSRWLockExclusive(&g_wmi_lock);
  if (!b) {
    return ERROR_INVALID_HANDLE;
  }
  while (b->Instances) {
    WMI_INSTANCE_NODE *n = b->Instances;
    b->Instances = n->Next;
    AdvFree(n->Data);
    AdvFree(n);
  }
  AdvFree(b);
  return ERROR_SUCCESS;
}

ADVAPI void WINAPI WmiFreeBuffer(PVOID buffer)
{
  if (buffer) {
    LocalFree(buffer);
  }
}

ADVAPI ULONG WINAPI WmiEnumerateGuids(PGUID guid_list, PULONG count)
{
  if (!count) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockShared(&g_wmi_lock);
  ULONG total = 0;
  ULONG cap = *count;
  for (WMI_BLOCK *b = g_wmi_blocks; b; b = b->Next) {
    if (guid_list && total < cap) {
      guid_list[total] = b->Guid;
    }
    total++;
  }
  ReleaseSRWLockShared(&g_wmi_lock);
  *count = total;
  if (total > cap || (total > 0 && !guid_list)) {
    return ERROR_MORE_DATA;
  }
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiQueryGuidInformation(
  HANDLE block, WMIGUIDINFO_RAW *info)
{
  if (!info) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockShared(&g_wmi_lock);
  BOOL valid = wmi_find_block(block) != nullptr;
  ReleaseSRWLockShared(&g_wmi_lock);
  if (!valid) {
    return ERROR_INVALID_HANDLE;
  }
  info->Size = sizeof(*info);
  info->IsExpensive = FALSE;
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiDevInstToInstanceNameW(
  PWSTR out, ULONG size, PWSTR dev_inst, ULONG inst_idx)
{
  if (!dev_inst) {
    return 0;
  }
  WCHAR num[16];
  ULONG idx = inst_idx;
  int d = 0;
  do {
    num[d++] = (WCHAR)(L'0' + (idx % 10));
    idx /= 10;
  } while (idx > 0 && d < 15);

  SIZE_T dev_len = wcslen(dev_inst);
  ULONG needed = (ULONG)(dev_len + 1 + (SIZE_T)d + 1);
  if (!out || size < needed) {
    return needed;
  }
  memcpy(out, dev_inst, dev_len * sizeof(WCHAR));
  out[dev_len] = L'_';
  for (int i = 0; i < d; i++) {
    out[dev_len + 1 + (SIZE_T)i] = num[d - 1 - i];
  }
  out[dev_len + 1 + (SIZE_T)d] = 0;
  return needed;
}

ADVAPI ULONG WINAPI WmiDevInstToInstanceNameA(
  PSTR out, ULONG size, PSTR dev_inst, ULONG inst_idx)
{
  if (!dev_inst) {
    return 0;
  }
  WCHAR wdev[260], wout[280];
  if (!wmi_ansi_to_stack(dev_inst, wdev, RTL_NUMBER_OF(wdev))) {
    return 0;
  }
  ULONG needed = WmiDevInstToInstanceNameW(
    wout, RTL_NUMBER_OF(wout), wdev, inst_idx);
  if (!needed || needed > RTL_NUMBER_OF(wout)) {
    return needed;
  }
  int bytes = WideCharToMultiByte(
    CP_ACP, 0, wout, -1, out, (int)size, nullptr, nullptr);
  if (bytes > 0) {
    return (ULONG)bytes;
  }
  return (ULONG)WideCharToMultiByte(
    CP_ACP, 0, wout, -1, nullptr, 0, nullptr, nullptr);
}

ADVAPI ULONG WINAPI WmiFileHandleToInstanceNameW(
  HANDLE block, HANDLE file, PULONG chars, PWSTR out)
{
  if (!chars || !file || file == INVALID_HANDLE_VALUE) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockShared(&g_wmi_lock);
  BOOL valid = wmi_find_block(block) != nullptr;
  ReleaseSRWLockShared(&g_wmi_lock);
  if (!valid) {
    return ERROR_INVALID_HANDLE;
  }
  static const WCHAR base[] = L"WMI_Instance_0";
  ULONG needed = (ULONG)RTL_NUMBER_OF(base);
  if (!out || *chars < needed) {
    *chars = needed;
    return ERROR_INSUFFICIENT_BUFFER;
  }
  memcpy(out, base, needed * sizeof(WCHAR));
  *chars = needed;
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiFileHandleToInstanceNameA(
  HANDLE block, HANDLE file, PULONG chars, PSTR out)
{
  if (!chars) {
    return ERROR_INVALID_PARAMETER;
  }
  WCHAR wbuf[260];
  ULONG wlen = RTL_NUMBER_OF(wbuf);
  ULONG err = WmiFileHandleToInstanceNameW(block, file, &wlen, wbuf);
  if (err != ERROR_SUCCESS) {
    *chars = wlen;
    return err;
  }
  int req = WideCharToMultiByte(
    CP_ACP, 0, wbuf, -1, nullptr, 0, nullptr, nullptr);
  if (req <= 0) {
    return ERROR_INVALID_DATA;
  }
  if (!out || *chars < (ULONG)req) {
    *chars = (ULONG)req;
    return ERROR_INSUFFICIENT_BUFFER;
  }
  WideCharToMultiByte(CP_ACP, 0, wbuf, -1, out, (int)*chars, nullptr, nullptr);
  *chars = (ULONG)req;
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiMofEnumerateResourcesW(
  HANDLE reg_handle, PULONG count, PVOID *resources)
{
  (void)reg_handle;
  if (!count || !resources) {
    return ERROR_INVALID_PARAMETER;
  }
  *count = 0;
  *resources = nullptr;
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiMofEnumerateResourcesA(
  HANDLE reg_handle, PULONG count, PVOID *resources)
{
  return WmiMofEnumerateResourcesW(reg_handle, count, resources);
}

ADVAPI ULONG WINAPI WmiNotificationRegistrationW(
  const GUID *guid, BOOLEAN enable, PVOID delivery_info,
  ULONG_PTR delivery_ctx, ULONG flags)
{
  if (!guid) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockExclusive(&g_wmi_lock);
  if (enable) {
    WMI_NOTIF_NODE *n = AdvAllocZero(sizeof(*n));
    if (!n) {
      ReleaseSRWLockExclusive(&g_wmi_lock);
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    n->Guid = *guid;
    n->DeliveryInfo = delivery_info;
    n->DeliveryCtx = delivery_ctx;
    n->Flags = flags;
    n->Next = g_wmi_notifs;
    g_wmi_notifs = n;
  }
  else {
    WMI_NOTIF_NODE **link = &g_wmi_notifs;
    while (*link) {
      if (memcmp(&(*link)->Guid, guid, sizeof(GUID)) == 0) {
        WMI_NOTIF_NODE *rm = *link;
        *link = rm->Next;
        AdvFree(rm);
        break;
      }
      link = &(*link)->Next;
    }
  }
  ReleaseSRWLockExclusive(&g_wmi_lock);
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiNotificationRegistrationA(
  const GUID *guid, BOOLEAN enable, PVOID delivery_info,
  ULONG_PTR delivery_ctx, ULONG flags)
{
  return WmiNotificationRegistrationW(
    guid, enable, delivery_info, delivery_ctx, flags);
}

ADVAPI ULONG WINAPI WmiReceiveNotificationsW(
  ULONG count, HANDLE *handles, PVOID callback, ULONG_PTR context)
{
  (void)context;
  if (!count || !handles || !callback) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockShared(&g_wmi_lock);
  for (ULONG i = 0; i < count; i++) {
    if (!wmi_find_block(handles[i])) {
      ReleaseSRWLockShared(&g_wmi_lock);
      return ERROR_INVALID_HANDLE;
    }
  }
  ReleaseSRWLockShared(&g_wmi_lock);
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiReceiveNotificationsA(
  ULONG count, HANDLE *handles, PVOID callback, ULONG_PTR context)
{
  return WmiReceiveNotificationsW(count, handles, callback, context);
}

ADVAPI ULONG WINAPI WmiQueryAllDataW(
  HANDLE block, PULONG buf_size, PVOID buffer)
{
  if (!buf_size) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockShared(&g_wmi_lock);
  WMI_BLOCK *b = wmi_find_block(block);
  if (!b) {
    ReleaseSRWLockShared(&g_wmi_lock);
    return ERROR_INVALID_HANDLE;
  }
  ULONG req = (ULONG)sizeof(WNODE_ALL_DATA_RAW);
  if (!buffer || *buf_size < req) {
    *buf_size = req;
    ReleaseSRWLockShared(&g_wmi_lock);
    return ERROR_INSUFFICIENT_BUFFER;
  }
  WNODE_ALL_DATA_RAW *out = (WNODE_ALL_DATA_RAW *)buffer;
  memset(out, 0, sizeof(*out));
  out->Header.BufferSize = req;
  out->Header.Guid = b->Guid;
  out->Header.Flags = WNODE_FLAG_ALL_DATA_;
  out->DataBlockOffset = req;
  *buf_size = req;
  ReleaseSRWLockShared(&g_wmi_lock);
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiQueryAllDataA(
  HANDLE block, PULONG buf_size, PVOID buffer)
{
  return WmiQueryAllDataW(block, buf_size, buffer);
}

ADVAPI ULONG WINAPI WmiQueryAllDataMultipleW(
  HANDLE *handles, ULONG count, PULONG buf_size, PVOID buffer)
{
  if (!handles || !count || !buf_size) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockShared(&g_wmi_lock);
  for (ULONG i = 0; i < count; i++) {
    if (!wmi_find_block(handles[i])) {
      ReleaseSRWLockShared(&g_wmi_lock);
      return ERROR_INVALID_HANDLE;
    }
  }
  ULONG req = count * (ULONG)sizeof(WNODE_ALL_DATA_RAW);
  if (!buffer || *buf_size < req) {
    *buf_size = req;
    ReleaseSRWLockShared(&g_wmi_lock);
    return ERROR_INSUFFICIENT_BUFFER;
  }
  WNODE_ALL_DATA_RAW *out = (WNODE_ALL_DATA_RAW *)buffer;
  for (ULONG i = 0; i < count; i++) {
    WMI_BLOCK *b = (WMI_BLOCK *)handles[i];
    memset(&out[i], 0, sizeof(out[i]));
    out[i].Header.BufferSize = sizeof(WNODE_ALL_DATA_RAW);
    out[i].Header.Guid = b->Guid;
    out[i].Header.Flags = WNODE_FLAG_ALL_DATA_;
    out[i].DataBlockOffset = sizeof(WNODE_ALL_DATA_RAW);
  }
  *buf_size = req;
  ReleaseSRWLockShared(&g_wmi_lock);
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiQueryAllDataMultipleA(
  HANDLE *handles, ULONG count, PULONG buf_size, PVOID buffer)
{
  return WmiQueryAllDataMultipleW(handles, count, buf_size, buffer);
}

ADVAPI ULONG WINAPI WmiQuerySingleInstanceW(
  HANDLE block, LPCWSTR inst_name, PULONG buf_size, PVOID buffer)
{
  if (!inst_name || !buf_size) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockShared(&g_wmi_lock);
  WMI_BLOCK *b = wmi_find_block(block);
  if (!b) {
    ReleaseSRWLockShared(&g_wmi_lock);
    return ERROR_INVALID_HANDLE;
  }
  WMI_INSTANCE_NODE *inst = wmi_find_inst(b, inst_name);
  if (!inst) {
    ReleaseSRWLockShared(&g_wmi_lock);
    return ERROR_WMI_INSTANCE_NOT_FOUND;
  }
  ULONG name_bytes = (ULONG)(wcslen(inst->Name) * sizeof(WCHAR));
  ULONG name_off = (ULONG)sizeof(WNODE_SINGLE_INST_RAW);
  ULONG data_off = (name_off + sizeof(USHORT) + name_bytes + 7u) & ~7u;
  ULONG total = data_off + inst->DataSize;
  if (!buffer || *buf_size < total) {
    *buf_size = total;
    ReleaseSRWLockShared(&g_wmi_lock);
    return ERROR_INSUFFICIENT_BUFFER;
  }
  WNODE_SINGLE_INST_RAW *out = (WNODE_SINGLE_INST_RAW *)buffer;
  memset(out, 0, total);
  out->Header.BufferSize = total;
  out->Header.Guid = b->Guid;
  out->Header.Flags = WNODE_FLAG_SINGLE_INSTANCE_;
  out->OffsetInstanceName = name_off;
  out->DataBlockOffset = data_off;
  out->SizeDataBlock = inst->DataSize;
  *(USHORT *)((BYTE *)buffer + name_off) = (USHORT)name_bytes;
  memcpy((BYTE *)buffer + name_off + sizeof(USHORT), inst->Name, name_bytes);
  if (inst->DataSize && inst->Data) {
    memcpy((BYTE *)buffer + data_off, inst->Data, inst->DataSize);
  }
  *buf_size = total;
  ReleaseSRWLockShared(&g_wmi_lock);
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiQuerySingleInstanceA(
  HANDLE block, LPCSTR inst_name, PULONG buf_size, PVOID buffer)
{
  WCHAR wname[260];
  if (!wmi_ansi_to_stack(inst_name, wname, RTL_NUMBER_OF(wname))) {
    return ERROR_INVALID_PARAMETER;
  }
  return WmiQuerySingleInstanceW(block, wname, buf_size, buffer);
}

ADVAPI ULONG WINAPI WmiQuerySingleInstanceMultipleW(
  HANDLE *handles, LPCWSTR *names, ULONG count, PULONG buf_size, PVOID buffer)
{
  if (!handles || !names || !count || !buf_size) {
    return ERROR_INVALID_PARAMETER;
  }
  ULONG avail = buffer ? *buf_size : 0;
  ULONG total = 0;
  for (ULONG i = 0; i < count; i++) {
    ULONG rem = avail > total ? avail - total : 0;
    PVOID dst = (buffer && rem > 0) ? (BYTE *)buffer + total : nullptr;
    ULONG err = WmiQuerySingleInstanceW(handles[i], names[i], &rem, dst);
    if (err != ERROR_SUCCESS && err != ERROR_INSUFFICIENT_BUFFER) {
      return err;
    }
    total += (rem + 7u) & ~7u;
  }
  if (!buffer || *buf_size < total) {
    *buf_size = total;
    return ERROR_INSUFFICIENT_BUFFER;
  }
  *buf_size = total;
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiQuerySingleInstanceMultipleA(
  HANDLE *handles, LPCSTR *names, ULONG count, PULONG buf_size, PVOID buffer)
{
  if (!handles || !names || !count || !buf_size) {
    return ERROR_INVALID_PARAMETER;
  }
  ULONG avail = buffer ? *buf_size : 0;
  ULONG total = 0;
  for (ULONG i = 0; i < count; i++) {
    ULONG rem = avail > total ? avail - total : 0;
    PVOID dst = (buffer && rem > 0) ? (BYTE *)buffer + total : nullptr;
    ULONG err = WmiQuerySingleInstanceA(handles[i], names[i], &rem, dst);
    if (err != ERROR_SUCCESS && err != ERROR_INSUFFICIENT_BUFFER) {
      return err;
    }
    total += (rem + 7u) & ~7u;
  }
  if (!buffer || *buf_size < total) {
    *buf_size = total;
    return ERROR_INSUFFICIENT_BUFFER;
  }
  *buf_size = total;
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiSetSingleInstanceW(
  HANDLE block, LPCWSTR inst_name, ULONG version, ULONG val_size, PVOID val_buf)
{
  if (!inst_name || (val_size && !val_buf)) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockExclusive(&g_wmi_lock);
  WMI_BLOCK *b = wmi_find_block(block);
  if (!b) {
    ReleaseSRWLockExclusive(&g_wmi_lock);
    return ERROR_INVALID_HANDLE;
  }
  WMI_INSTANCE_NODE *inst = wmi_find_inst(b, inst_name);
  if (!inst) {
    inst = AdvAllocZero(sizeof(*inst));
    if (!inst) {
      ReleaseSRWLockExclusive(&g_wmi_lock);
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    SIZE_T nlen = wcslen(inst_name);
    if (nlen >= RTL_NUMBER_OF(inst->Name)) {
      nlen = RTL_NUMBER_OF(inst->Name) - 1;
    }
    memcpy(inst->Name, inst_name, nlen * sizeof(WCHAR));
    inst->Name[nlen] = 0;
    inst->Next = b->Instances;
    b->Instances = inst;
  }
  BYTE *copy = val_size ? AdvAlloc(val_size) : nullptr;
  if (val_size && !copy) {
    ReleaseSRWLockExclusive(&g_wmi_lock);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  if (val_size) {
    memcpy(copy, val_buf, val_size);
  }
  AdvFree(inst->Data);
  inst->Data = copy;
  inst->DataSize = val_size;
  inst->Version = version;
  ReleaseSRWLockExclusive(&g_wmi_lock);
  return ERROR_SUCCESS;
}

ADVAPI ULONG WINAPI WmiSetSingleInstanceA(
  HANDLE block, LPCSTR inst_name, ULONG version, ULONG val_size, PVOID val_buf)
{
  WCHAR wname[260];
  if (!wmi_ansi_to_stack(inst_name, wname, RTL_NUMBER_OF(wname))) {
    return ERROR_INVALID_PARAMETER;
  }
  return WmiSetSingleInstanceW(block, wname, version, val_size, val_buf);
}

ADVAPI ULONG WINAPI WmiSetSingleItemW(
  HANDLE block, LPCWSTR inst_name, ULONG item_id, ULONG version,
  ULONG val_size, PVOID val_buf)
{
  (void)item_id;
  return WmiSetSingleInstanceW(block, inst_name, version, val_size, val_buf);
}

ADVAPI ULONG WINAPI WmiSetSingleItemA(
  HANDLE block, LPCSTR inst_name, ULONG item_id, ULONG version,
  ULONG val_size, PVOID val_buf)
{
  (void)item_id;
  return WmiSetSingleInstanceA(block, inst_name, version, val_size, val_buf);
}

ADVAPI ULONG WINAPI WmiExecuteMethodW(
  HANDLE block, LPCWSTR inst_name, ULONG method_id, ULONG in_size,
  PVOID in_buf, PULONG out_size, PVOID out_buf)
{
  (void)method_id;
  (void)out_buf;
  if (!inst_name || (in_size && !in_buf)) {
    return ERROR_INVALID_PARAMETER;
  }
  AcquireSRWLockShared(&g_wmi_lock);
  WMI_BLOCK *b = wmi_find_block(block);
  if (!b) {
    ReleaseSRWLockShared(&g_wmi_lock);
    return ERROR_INVALID_HANDLE;
  }
  BOOL found = wmi_find_inst(b, inst_name) != nullptr;
  ReleaseSRWLockShared(&g_wmi_lock);
  if (out_size) {
    *out_size = 0;
  }
  return found ? ERROR_SUCCESS : ERROR_WMI_INSTANCE_NOT_FOUND;
}

ADVAPI ULONG WINAPI WmiExecuteMethodA(
  HANDLE block, LPCSTR inst_name, ULONG method_id, ULONG in_size,
  PVOID in_buf, PULONG out_size, PVOID out_buf)
{
  WCHAR wname[260];
  if (!wmi_ansi_to_stack(inst_name, wname, RTL_NUMBER_OF(wname))) {
    return ERROR_INVALID_PARAMETER;
  }
  return WmiExecuteMethodW(
    block, wname, method_id, in_size, in_buf, out_size, out_buf);
}
