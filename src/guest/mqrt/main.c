#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/objbase.h>
#include <mime/win32/propidl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define MQ_OK ((HRESULT)0x00000000L)
#define MQ_ERROR ((HRESULT)0xC00E0001L)
#define MQ_ERROR_PROPERTY ((HRESULT)0xC00E0002L)
#define MQ_ERROR_QUEUE_NOT_FOUND ((HRESULT)0xC00E0003L)
#define MQ_ERROR_QUEUE_EXISTS ((HRESULT)0xC00E0005L)
#define MQ_ERROR_INVALID_PARAMETER ((HRESULT)0xC00E0006L)
#define MQ_ERROR_INVALID_HANDLE ((HRESULT)0xC00E0007L)
#define MQ_ERROR_ILLEGAL_QUEUE_PATHNAME ((HRESULT)0xC00E0014L)
#define MQ_ERROR_BUFFER_OVERFLOW ((HRESULT)0xC00E001AL)
#define MQ_ERROR_IO_TIMEOUT ((HRESULT)0xC00E001BL)
#define MQ_ERROR_ILLEGAL_CURSOR_ACTION ((HRESULT)0xC00E001CL)
#define MQ_ERROR_ILLEGAL_FORMATNAME ((HRESULT)0xC00E001EL)
#define MQ_ERROR_FORMATNAME_BUFFER_TOO_SMALL ((HRESULT)0xC00E001FL)
#define MQ_ERROR_INSUFFICIENT_RESOURCES ((HRESULT)0xC00E0027L)

#define MQ_ACTION_RECEIVE 0x00000000u
#define MQ_ACTION_PEEK_CURRENT 0x80000000u
#define MQ_ACTION_PEEK_NEXT 0x80000001u

#define PROPID_M_CLASS 1u
#define PROPID_M_MSGID 2u
#define PROPID_M_PRIORITY 4u
#define PROPID_M_DELIVERY 5u
#define PROPID_M_APPSPECIFIC 8u
#define PROPID_M_BODY 9u
#define PROPID_M_BODY_SIZE 10u
#define PROPID_M_LABEL 11u
#define PROPID_M_LABEL_LEN 12u
#define PROPID_M_SENTTIME 18u
#define PROPID_M_ARRIVEDTIME 19u
#define PROPID_M_BODY_TYPE 42u

#define PROPID_Q_INSTANCE 101u
#define PROPID_Q_TYPE 102u
#define PROPID_Q_PATHNAME 103u
#define PROPID_Q_JOURNAL 104u
#define PROPID_Q_QUOTA 105u
#define PROPID_Q_BASEPRIORITY 106u
#define PROPID_Q_LABEL 108u
#define PROPID_Q_CREATE_TIME 109u
#define PROPID_Q_MODIFY_TIME 110u
#define PROPID_Q_AUTHENTICATE 111u
#define PROPID_Q_PRIV_LEVEL 112u
#define PROPID_Q_TRANSACTION 113u

#define PROPID_PC_VERSION 5801u
#define PROPID_PC_DS_ENABLED 5802u

#define MQ_MAX_QUEUES 64u
#define MQ_MAX_HANDLES 128u
#define MQ_MAX_CURSORS 128u
#define MQ_MAX_SECCTXS 64u
#define MQ_NAME_MAX 260u
#define MQ_LABEL_MAX 128u

#define MQ_HANDLE_TAG 0x4D510000u
#define MQ_CURSOR_TAG 0x4D430000u
#define MQ_SECCTX_TAG 0x4D530000u

typedef struct MQPROPS_COMMON {
  DWORD cProp;
  ULONG *aPropID;
  PROPVARIANT *aPropVar;
  HRESULT *aStatus;
} MQPROPS_COMMON;

typedef struct MQ_MESSAGE {
  struct MQ_MESSAGE *Next;
  UINT64 SeqId;
  BYTE MsgId[20];
  USHORT MsgClass;
  BYTE Priority;
  BYTE Delivery;
  ULONG AppSpecific;
  ULONG BodyType;
  ULONG SentTime;
  ULONG ArrivedTime;
  WCHAR Label[MQ_LABEL_MAX];
  ULONG LabelLen;
  BYTE *Body;
  ULONG BodySize;
} MQ_MESSAGE;

typedef struct MQ_QUEUE {
  BOOLEAN Active;
  ULONG Generation;
  WCHAR PathName[MQ_NAME_MAX];
  WCHAR FormatName[MQ_NAME_MAX];
  WCHAR Label[MQ_LABEL_MAX];
  GUID InstanceId;
  GUID TypeId;
  BYTE Journal;
  ULONG Quota;
  SHORT BasePriority;
  BYTE Authenticate;
  ULONG PrivLevel;
  BYTE Transactional;
  ULONG CreateTime;
  ULONG ModifyTime;
  BYTE *SecDesc;
  ULONG SecDescLen;
  MQ_MESSAGE *Head;
  MQ_MESSAGE *Tail;
  ULONG MsgCount;
} MQ_QUEUE;

typedef struct MQ_QHANDLE {
  BOOLEAN Active;
  ULONG Generation;
  ULONG QueueIdx;
  ULONG QueueGen;
  DWORD Access;
  DWORD ShareMode;
} MQ_QHANDLE;

typedef struct MQ_CURSOR {
  BOOLEAN Active;
  ULONG Generation;
  ULONG HandleIdx;
  ULONG HandleGen;
  UINT64 CurrentSeq;
  BOOLEAN Positioned;
} MQ_CURSOR;

typedef struct MQ_SECCTX {
  BOOLEAN Active;
  ULONG Generation;
  BYTE *CertData;
  DWORD CertLen;
} MQ_SECCTX;

typedef struct MQ_XACT_VTBL {
  HRESULT (WINAPI *QueryInterface)(PVOID self, const GUID *riid, PVOID *ppv);
  ULONG (WINAPI *AddRef)(PVOID self);
  ULONG (WINAPI *Release)(PVOID self);
  HRESULT (WINAPI *Commit)(PVOID self, BOOL retaining, DWORD tc, DWORD rm);
  HRESULT (WINAPI *Abort)(PVOID self, PVOID reason, BOOL retaining, BOOL async);
  HRESULT (WINAPI *GetTransactionInfo)(PVOID self, PVOID info);
} MQ_XACT_VTBL;

typedef struct MQ_XACT {
  const MQ_XACT_VTBL *Vtbl;
  volatile LONG RefCount;
  GUID Uow;
  BOOLEAN Completed;
} MQ_XACT;

static const GUID IID_IUnknown_mq = {
  0x00000000u, 0x0000u, 0x0000u,
  {0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u}
};

static const GUID IID_ITransaction_mq = {
  0x0FB15084u, 0xAF41u, 0x11CEu,
  {0xBDu, 0x2Bu, 0x20u, 0x4Cu, 0x4Fu, 0x4Fu, 0x50u, 0x20u}
};

static SRWLOCK g_mq_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_mq_cv = {0};
static MQ_QUEUE g_queues[MQ_MAX_QUEUES];
static MQ_QHANDLE g_handles[MQ_MAX_HANDLES];
static MQ_CURSOR g_cursors[MQ_MAX_CURSORS];
static MQ_SECCTX g_secctxs[MQ_MAX_SECCTXS];
static UINT64 g_next_msg_seq = 1u;
static ULONG g_guid_counter = 1u;

static void free_message(MQ_MESSAGE *msg)
{
  if (!msg) {
    return;
  }

  if (msg->Body) {
    HeapFree(GetProcessHeap(), 0, msg->Body);
  }

  HeapFree(GetProcessHeap(), 0, msg);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reserved;
  if (reason == DLL_PROCESS_DETACH) {
    AcquireSRWLockExclusive(&g_mq_lock);
    for (ULONG i = 0; i < MQ_MAX_QUEUES; i++) {
      MQ_MESSAGE *m = g_queues[i].Head;
      while (m) {
        MQ_MESSAGE *next = m->Next;
        free_message(m);
        m = next;
      }

      g_queues[i].Head = nullptr;
      g_queues[i].Tail = nullptr;
      if (g_queues[i].SecDesc) {
        HeapFree(GetProcessHeap(), 0, g_queues[i].SecDesc);
        g_queues[i].SecDesc = nullptr;
      }
    }

    for (ULONG i = 0; i < MQ_MAX_SECCTXS; i++) {
      if (g_secctxs[i].CertData) {
        HeapFree(GetProcessHeap(), 0, g_secctxs[i].CertData);
        g_secctxs[i].CertData = nullptr;
      }
    }
    ReleaseSRWLockExclusive(&g_mq_lock);
  }

  return TRUE;
}

static ULONG current_unix_time(void)
{
  FILETIME ft = {0};
  GetSystemTimeAsFileTime(&ft);
  ULARGE_INTEGER u = {0};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  UINT64 secs = u.QuadPart / 10000000ULL;
  if (secs > 11644473600ULL) {
    return (ULONG)(secs - 11644473600ULL);
  }

  return 0u;
}

static void make_guid(GUID *out)
{
  ULONG seq = (ULONG)InterlockedIncrement((volatile LONG *)&g_guid_counter);
  ULONG seed = GetTickCount() ^ (seq * 2654435761u);
  out->Data1 = RtlRandomEx(&seed);
  out->Data2 = (USHORT)RtlRandomEx(&seed);
  out->Data3 = (USHORT)((RtlRandomEx(&seed) & 0x0FFFu) | 0x4000u);
  for (ULONG i = 0; i < 8; i++) {
    out->Data4[i] = (BYTE)(RtlRandomEx(&seed) & 0xFFu);
  }

  out->Data4[0] = (BYTE)((out->Data4[0] & 0x3Fu) | 0x80u);
}

static BOOLEAN wcs_ieq(PCWSTR a, PCWSTR b)
{
  if (!a || !b) {
    return FALSE;
  }

  while (*a && *b) {
    WCHAR ca = *a++;
    WCHAR cb = *b++;
    if (ca >= L'A' && ca <= L'Z') {
      ca = (WCHAR)(ca + 32);
    }

    if (cb >= L'A' && cb <= L'Z') {
      cb = (WCHAR)(cb + 32);
    }

    if (ca != cb) {
      return FALSE;
    }
  }

  return *a == 0 && *b == 0;
}

static void copy_wstr(PWSTR dst, ULONG cap, PCWSTR src)
{
  if (!cap) {
    return;
  }

  if (!src) {
    dst[0] = 0;
    return;
  }

  ULONG i = 0;
  while (i + 1 < cap && src[i]) {
    dst[i] = src[i];
    i++;
  }

  dst[i] = 0;
}

static ULONG wlen(PCWSTR s)
{
  ULONG n = 0;
  while (s && s[n]) {
    n++;
  }

  return n;
}

static void format_from_path(PCWSTR path, PWSTR out, ULONG cap)
{
  WCHAR host[64];
  DWORD host_len = RTL_NUMBER_OF(host);
  if (!GetComputerNameW(host, &host_len) || host_len == 0) {
    copy_wstr(host, RTL_NUMBER_OF(host), L"LOCALHOST");
  }

  if (path[0] == L'.' && path[1] == L'\\') {
    _snwprintf(out, cap, L"DIRECT=OS:%ls\\%ls", host, path + 2);
  }
  else {
    _snwprintf(out, cap, L"DIRECT=OS:%ls", path);
  }

  out[cap - 1] = 0;
}

static HANDLE make_tagged(ULONG tag, ULONG idx, ULONG gen)
{
  return (HANDLE)(ULONG_PTR)(tag | ((gen & 0xFFu) << 8) | (idx & 0xFFu));
}

static BOOLEAN parse_tagged(
  HANDLE h, ULONG tag, ULONG limit, ULONG *idx_out, ULONG *gen_out
) {
  ULONG_PTR raw = (ULONG_PTR)h;
  if (!raw || (raw & ~((ULONG_PTR)0xFFFFFFFFu)) != 0) {
    return FALSE;
  }

  ULONG v = (ULONG)raw;
  if ((v & 0xFFFF0000u) != tag) {
    return FALSE;
  }

  ULONG idx = v & 0xFFu;
  if (idx >= limit) {
    return FALSE;
  }

  *idx_out = idx;
  *gen_out = (v >> 8) & 0xFFu;
  return TRUE;
}

static MQ_QUEUE *find_queue_by_format_locked(PCWSTR fmt, ULONG *idx_out)
{
  for (ULONG i = 0; i < MQ_MAX_QUEUES; i++) {
    if (!g_queues[i].Active) {
      continue;
    }

    if (wcs_ieq(g_queues[i].FormatName, fmt) ||
        wcs_ieq(g_queues[i].PathName, fmt)) {
      if (idx_out) {
        *idx_out = i;
      }

      return &g_queues[i];
    }
  }

  return nullptr;
}

static MQ_QHANDLE *find_qhandle_locked(HANDLE h, ULONG *idx_out)
{
  ULONG idx = 0;
  ULONG gen = 0;
  if (!parse_tagged(h, MQ_HANDLE_TAG, MQ_MAX_HANDLES, &idx, &gen)) {
    return nullptr;
  }

  MQ_QHANDLE *slot = &g_handles[idx];
  if (!slot->Active || (slot->Generation & 0xFFu) != gen) {
    return nullptr;
  }

  MQ_QUEUE *q = &g_queues[slot->QueueIdx];
  if (!q->Active || q->Generation != slot->QueueGen) {
    return nullptr;
  }

  if (idx_out) {
    *idx_out = idx;
  }

  return slot;
}

static HRESULT WINAPI xact_qi(PVOID self, const GUID *riid, PVOID *ppv)
{
  if (!ppv) {
    return E_POINTER;
  }

  *ppv = nullptr;
  if (!riid) {
    return E_INVALIDARG;
  }

  if (memcmp(riid, &IID_IUnknown_mq, sizeof(GUID)) == 0 ||
      memcmp(riid, &IID_ITransaction_mq, sizeof(GUID)) == 0) {
    MQ_XACT *tx = (MQ_XACT *)self;
    InterlockedIncrement(&tx->RefCount);
    *ppv = tx;
    return S_OK;
  }

  return E_NOINTERFACE;
}

static ULONG WINAPI xact_addref(PVOID self)
{
  MQ_XACT *tx = (MQ_XACT *)self;
  return (ULONG)InterlockedIncrement(&tx->RefCount);
}

static ULONG WINAPI xact_release(PVOID self)
{
  MQ_XACT *tx = (MQ_XACT *)self;
  ULONG rc = (ULONG)InterlockedDecrement(&tx->RefCount);
  if (rc == 0) {
    HeapFree(GetProcessHeap(), 0, tx);
  }

  return rc;
}

static HRESULT WINAPI xact_commit(
  PVOID self, BOOL retaining, DWORD tc, DWORD rm
) {
  (void)tc;
  (void)rm;
  MQ_XACT *tx = (MQ_XACT *)self;
  if (!retaining) {
    tx->Completed = TRUE;
  }

  return S_OK;
}

static HRESULT WINAPI xact_abort(
  PVOID self, PVOID reason, BOOL retaining, BOOL async
) {
  (void)reason;
  (void)async;
  MQ_XACT *tx = (MQ_XACT *)self;
  if (!retaining) {
    tx->Completed = TRUE;
  }

  return S_OK;
}

static HRESULT WINAPI xact_get_info(PVOID self, PVOID info)
{
  if (!info) {
    return E_INVALIDARG;
  }

  MQ_XACT *tx = (MQ_XACT *)self;
  memset(info, 0, 40);
  memcpy(info, &tx->Uow, sizeof(GUID));
  return S_OK;
}

static const MQ_XACT_VTBL g_xact_vtbl = {
  xact_qi,
  xact_addref,
  xact_release,
  xact_commit,
  xact_abort,
  xact_get_info
};

DECLSPEC_EXPORT HRESULT WINAPI MQBeginTransaction(PVOID *tx_out)
{
  if (!tx_out) {
    return MQ_ERROR_INVALID_PARAMETER;
  }

  *tx_out = nullptr;
  MQ_XACT *tx = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*tx));
  if (!tx) {
    return MQ_ERROR_INSUFFICIENT_RESOURCES;
  }

  tx->Vtbl = &g_xact_vtbl;
  tx->RefCount = 1;
  make_guid(&tx->Uow);
  *tx_out = tx;
  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQPathNameToFormatName(
  PCWSTR path_name,
  PWSTR format_name,
  DWORD *format_name_len
) {
  if (!path_name || !*path_name || !format_name_len) {
    return MQ_ERROR_INVALID_PARAMETER;
  }

  WCHAR fmt[MQ_NAME_MAX];
  format_from_path(path_name, fmt, RTL_NUMBER_OF(fmt));
  DWORD need = wlen(fmt) + 1u;

  if (!format_name || *format_name_len < need) {
    *format_name_len = need;
    return MQ_ERROR_FORMATNAME_BUFFER_TOO_SMALL;
  }

  memcpy(format_name, fmt, need * sizeof(WCHAR));
  *format_name_len = need;
  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQCreateQueue(
  PVOID sec_desc,
  MQPROPS_COMMON *props,
  PWSTR format_name,
  DWORD *format_name_len
) {
  (void)sec_desc;
  if (!props || !props->cProp || !props->aPropID || !props->aPropVar) {
    return MQ_ERROR_PROPERTY;
  }

  PCWSTR path = nullptr;
  PCWSTR label = L"";
  GUID type_id = {0};
  BYTE journal = 0;
  ULONG quota = 0xFFFFFFFFu;
  SHORT base_prio = 0;
  BYTE auth = 0;
  ULONG priv = 1u;
  BYTE xact = 0;

  for (DWORD i = 0; i < props->cProp; i++) {
    ULONG id = props->aPropID[i];
    PROPVARIANT *v = &props->aPropVar[i];
    HRESULT st = MQ_OK;

    switch (id) {
      case PROPID_Q_PATHNAME:
        if (v->vt == VT_LPWSTR && v->pwszVal) {
          path = v->pwszVal;
        }
        else {
          st = MQ_ERROR_PROPERTY;
        }
        break;
      case PROPID_Q_LABEL:
        if (v->vt == VT_LPWSTR && v->pwszVal) {
          label = v->pwszVal;
        }
        break;
      case PROPID_Q_TYPE:
        if (v->vt == VT_CLSID && v->puuid) {
          type_id = *v->puuid;
        }
        break;
      case PROPID_Q_JOURNAL:
        journal = v->bVal;
        break;
      case PROPID_Q_QUOTA:
        quota = v->ulVal;
        break;
      case PROPID_Q_BASEPRIORITY:
        base_prio = v->iVal;
        break;
      case PROPID_Q_AUTHENTICATE:
        auth = v->bVal;
        break;
      case PROPID_Q_PRIV_LEVEL:
        priv = v->ulVal;
        break;
      case PROPID_Q_TRANSACTION:
        xact = v->bVal;
        break;
      default:
        break;
    }

    if (props->aStatus) {
      props->aStatus[i] = st;
    }
  }

  if (!path || !*path) {
    return MQ_ERROR_ILLEGAL_QUEUE_PATHNAME;
  }

  WCHAR fmt[MQ_NAME_MAX];
  format_from_path(path, fmt, RTL_NUMBER_OF(fmt));
  DWORD need = wlen(fmt) + 1u;

  AcquireSRWLockExclusive(&g_mq_lock);
  if (find_queue_by_format_locked(fmt, nullptr) ||
      find_queue_by_format_locked(path, nullptr)) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_QUEUE_EXISTS;
  }

  ULONG free_idx = MQ_MAX_QUEUES;
  for (ULONG i = 0; i < MQ_MAX_QUEUES; i++) {
    if (!g_queues[i].Active) {
      free_idx = i;
      break;
    }
  }

  if (free_idx == MQ_MAX_QUEUES) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_INSUFFICIENT_RESOURCES;
  }

  MQ_QUEUE *q = &g_queues[free_idx];
  ULONG gen = q->Generation + 1u;
  memset(q, 0, sizeof(*q));
  q->Active = TRUE;
  q->Generation = gen;
  copy_wstr(q->PathName, RTL_NUMBER_OF(q->PathName), path);
  copy_wstr(q->FormatName, RTL_NUMBER_OF(q->FormatName), fmt);
  copy_wstr(q->Label, RTL_NUMBER_OF(q->Label), label);
  make_guid(&q->InstanceId);
  q->TypeId = type_id;
  q->Journal = journal;
  q->Quota = quota;
  q->BasePriority = base_prio;
  q->Authenticate = auth;
  q->PrivLevel = priv;
  q->Transactional = xact;
  q->CreateTime = current_unix_time();
  q->ModifyTime = q->CreateTime;
  ReleaseSRWLockExclusive(&g_mq_lock);

  if (format_name_len) {
    if (!format_name || *format_name_len < need) {
      *format_name_len = need;
      return MQ_ERROR_FORMATNAME_BUFFER_TOO_SMALL;
    }

    memcpy(format_name, fmt, need * sizeof(WCHAR));
    *format_name_len = need;
  }

  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQDeleteQueue(PCWSTR format_name)
{
  if (!format_name || !*format_name) {
    return MQ_ERROR_ILLEGAL_FORMATNAME;
  }

  AcquireSRWLockExclusive(&g_mq_lock);
  MQ_QUEUE *q = find_queue_by_format_locked(format_name, nullptr);
  if (!q) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_QUEUE_NOT_FOUND;
  }

  MQ_MESSAGE *m = q->Head;
  while (m) {
    MQ_MESSAGE *next = m->Next;
    free_message(m);
    m = next;
  }

  if (q->SecDesc) {
    HeapFree(GetProcessHeap(), 0, q->SecDesc);
    q->SecDesc = nullptr;
  }

  q->Head = nullptr;
  q->Tail = nullptr;
  q->MsgCount = 0;
  q->Active = FALSE;
  ReleaseSRWLockExclusive(&g_mq_lock);
  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQOpenQueue(
  PCWSTR format_name,
  DWORD access,
  DWORD share_mode,
  HANDLE *queue_out
) {
  if (!format_name || !*format_name) {
    return MQ_ERROR_ILLEGAL_FORMATNAME;
  }

  if (!queue_out) {
    return MQ_ERROR_INVALID_PARAMETER;
  }

  *queue_out = nullptr;
  AcquireSRWLockExclusive(&g_mq_lock);

  ULONG qidx = 0;
  MQ_QUEUE *q = find_queue_by_format_locked(format_name, &qidx);
  if (!q) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_QUEUE_NOT_FOUND;
  }

  ULONG hidx = MQ_MAX_HANDLES;
  for (ULONG i = 0; i < MQ_MAX_HANDLES; i++) {
    if (!g_handles[i].Active) {
      hidx = i;
      break;
    }
  }

  if (hidx == MQ_MAX_HANDLES) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_INSUFFICIENT_RESOURCES;
  }

  MQ_QHANDLE *slot = &g_handles[hidx];
  slot->Generation++;
  if ((slot->Generation & 0xFFu) == 0) {
    slot->Generation++;
  }

  slot->Active = TRUE;
  slot->QueueIdx = qidx;
  slot->QueueGen = q->Generation;
  slot->Access = access;
  slot->ShareMode = share_mode;

  HANDLE h = make_tagged(MQ_HANDLE_TAG, hidx, slot->Generation);
  ReleaseSRWLockExclusive(&g_mq_lock);

  *queue_out = h;
  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQCloseQueue(HANDLE queue)
{
  AcquireSRWLockExclusive(&g_mq_lock);
  ULONG hidx = 0;
  MQ_QHANDLE *slot = find_qhandle_locked(queue, &hidx);
  if (!slot) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_INVALID_HANDLE;
  }

  ULONG hgen = slot->Generation;
  slot->Active = FALSE;

  for (ULONG i = 0; i < MQ_MAX_CURSORS; i++) {
    if (g_cursors[i].Active &&
        g_cursors[i].HandleIdx == hidx &&
        g_cursors[i].HandleGen == hgen) {
      g_cursors[i].Active = FALSE;
    }
  }

  ReleaseSRWLockExclusive(&g_mq_lock);
  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQCreateCursor(
  HANDLE queue,
  HANDLE *cursor_out
) {
  if (!cursor_out) {
    return MQ_ERROR_INVALID_PARAMETER;
  }

  *cursor_out = nullptr;
  AcquireSRWLockExclusive(&g_mq_lock);

  ULONG hidx = 0;
  MQ_QHANDLE *qslot = find_qhandle_locked(queue, &hidx);
  if (!qslot) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_INVALID_HANDLE;
  }

  ULONG cidx = MQ_MAX_CURSORS;
  for (ULONG i = 0; i < MQ_MAX_CURSORS; i++) {
    if (!g_cursors[i].Active) {
      cidx = i;
      break;
    }
  }

  if (cidx == MQ_MAX_CURSORS) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_INSUFFICIENT_RESOURCES;
  }

  MQ_CURSOR *c = &g_cursors[cidx];
  c->Generation++;
  if ((c->Generation & 0xFFu) == 0) {
    c->Generation++;
  }

  c->Active = TRUE;
  c->HandleIdx = hidx;
  c->HandleGen = qslot->Generation;
  c->CurrentSeq = 0;
  c->Positioned = FALSE;

  HANDLE h = make_tagged(MQ_CURSOR_TAG, cidx, c->Generation);
  ReleaseSRWLockExclusive(&g_mq_lock);

  *cursor_out = h;
  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQCloseCursor(HANDLE cursor)
{
  ULONG cidx = 0;
  ULONG cgen = 0;
  if (!parse_tagged(cursor, MQ_CURSOR_TAG, MQ_MAX_CURSORS, &cidx, &cgen)) {
    return MQ_ERROR_INVALID_HANDLE;
  }

  AcquireSRWLockExclusive(&g_mq_lock);
  MQ_CURSOR *c = &g_cursors[cidx];
  if (!c->Active || (c->Generation & 0xFFu) != cgen) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_INVALID_HANDLE;
  }

  c->Active = FALSE;
  ReleaseSRWLockExclusive(&g_mq_lock);
  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQSendMessage(
  HANDLE dest_queue,
  MQPROPS_COMMON *props,
  PVOID transaction
) {
  (void)transaction;
  MQ_MESSAGE *msg = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*msg));
  if (!msg) {
    return MQ_ERROR_INSUFFICIENT_RESOURCES;
  }

  msg->Priority = 3;
  msg->SentTime = current_unix_time();
  msg->ArrivedTime = msg->SentTime;
  make_guid((GUID *)msg->MsgId);

  if (props && props->aPropID && props->aPropVar) {
    for (DWORD i = 0; i < props->cProp; i++) {
      ULONG id = props->aPropID[i];
      PROPVARIANT *v = &props->aPropVar[i];
      if (props->aStatus) {
        props->aStatus[i] = MQ_OK;
      }

      switch (id) {
        case PROPID_M_PRIORITY:
          msg->Priority = v->bVal;
          break;
        case PROPID_M_DELIVERY:
          msg->Delivery = v->bVal;
          break;
        case PROPID_M_APPSPECIFIC:
          msg->AppSpecific = v->ulVal;
          break;
        case PROPID_M_BODY_TYPE:
          msg->BodyType = v->ulVal;
          break;
        case PROPID_M_LABEL:
          if (v->vt == VT_LPWSTR && v->pwszVal) {
            copy_wstr(msg->Label, RTL_NUMBER_OF(msg->Label), v->pwszVal);
            msg->LabelLen = wlen(msg->Label);
          }
          break;
        case PROPID_M_BODY:
          if (v->vt == (VT_VECTOR | VT_UI1) &&
              v->caub.cElems && v->caub.pElems) {
            msg->Body = HeapAlloc(GetProcessHeap(), 0, v->caub.cElems);
            if (!msg->Body) {
              free_message(msg);
              return MQ_ERROR_INSUFFICIENT_RESOURCES;
            }

            memcpy(msg->Body, v->caub.pElems, v->caub.cElems);
            msg->BodySize = v->caub.cElems;
          }
          break;
        default:
          break;
      }
    }
  }

  AcquireSRWLockExclusive(&g_mq_lock);
  MQ_QHANDLE *qslot = find_qhandle_locked(dest_queue, nullptr);
  if (!qslot) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    free_message(msg);
    return MQ_ERROR_INVALID_HANDLE;
  }

  MQ_QUEUE *q = &g_queues[qslot->QueueIdx];
  msg->SeqId = g_next_msg_seq++;
  *(ULONG *)(msg->MsgId + 16) = (ULONG)msg->SeqId;

  if (q->Tail) {
    q->Tail->Next = msg;
    q->Tail = msg;
  }
  else {
    q->Head = msg;
    q->Tail = msg;
  }

  q->MsgCount++;
  WakeAllConditionVariable(&g_mq_cv);
  ReleaseSRWLockExclusive(&g_mq_lock);
  return MQ_OK;
}

static HRESULT fill_msg_props(const MQ_MESSAGE *msg, MQPROPS_COMMON *props)
{
  if (!props || !props->cProp || !props->aPropID || !props->aPropVar) {
    return MQ_OK;
  }

  HRESULT overall = MQ_OK;
  for (DWORD i = 0; i < props->cProp; i++) {
    ULONG id = props->aPropID[i];
    PROPVARIANT *v = &props->aPropVar[i];
    HRESULT st = MQ_OK;

    switch (id) {
      case PROPID_M_CLASS:
        v->vt = VT_UI2;
        v->uiVal = msg->MsgClass;
        break;
      case PROPID_M_PRIORITY:
        v->vt = VT_UI1;
        v->bVal = msg->Priority;
        break;
      case PROPID_M_DELIVERY:
        v->vt = VT_UI1;
        v->bVal = msg->Delivery;
        break;
      case PROPID_M_APPSPECIFIC:
        v->vt = VT_UI4;
        v->ulVal = msg->AppSpecific;
        break;
      case PROPID_M_BODY_TYPE:
        v->vt = VT_UI4;
        v->ulVal = msg->BodyType;
        break;
      case PROPID_M_BODY_SIZE:
        v->vt = VT_UI4;
        v->ulVal = msg->BodySize;
        break;
      case PROPID_M_SENTTIME:
        v->vt = VT_UI4;
        v->ulVal = msg->SentTime;
        break;
      case PROPID_M_ARRIVEDTIME:
        v->vt = VT_UI4;
        v->ulVal = msg->ArrivedTime;
        break;
      case PROPID_M_MSGID:
        if (v->vt == (VT_VECTOR | VT_UI1) && v->caub.pElems &&
            v->caub.cElems >= 20) {
          memcpy(v->caub.pElems, msg->MsgId, 20);
        }
        break;
      case PROPID_M_LABEL_LEN:
        v->vt = VT_UI4;
        v->ulVal = msg->LabelLen + 1u;
        break;
      case PROPID_M_LABEL:
        if (v->vt == VT_LPWSTR && v->pwszVal) {
          copy_wstr(v->pwszVal, msg->LabelLen + 1u, msg->Label);
        }
        break;
      case PROPID_M_BODY:
        if (v->vt == (VT_VECTOR | VT_UI1) && v->caub.pElems) {
          if (v->caub.cElems < msg->BodySize) {
            st = MQ_ERROR_BUFFER_OVERFLOW;
            overall = MQ_ERROR_BUFFER_OVERFLOW;
          }
          else if (msg->BodySize && msg->Body) {
            memcpy(v->caub.pElems, msg->Body, msg->BodySize);
          }
        }
        break;
      default:
        break;
    }

    if (props->aStatus) {
      props->aStatus[i] = st;
    }
  }

  return overall;
}

DECLSPEC_EXPORT HRESULT WINAPI MQReceiveMessage(
  HANDLE source_queue,
  DWORD timeout,
  DWORD action,
  MQPROPS_COMMON *props,
  LPOVERLAPPED overlapped,
  PVOID callback,
  HANDLE cursor,
  PVOID transaction
) {
  (void)overlapped;
  (void)callback;
  (void)transaction;

  if (action != MQ_ACTION_RECEIVE &&
      action != MQ_ACTION_PEEK_CURRENT &&
      action != MQ_ACTION_PEEK_NEXT) {
    return MQ_ERROR_INVALID_PARAMETER;
  }

  if (action == MQ_ACTION_PEEK_NEXT && !cursor) {
    return MQ_ERROR_ILLEGAL_CURSOR_ACTION;
  }

  DWORD start_tick = GetTickCount();
  AcquireSRWLockExclusive(&g_mq_lock);

  for (;;) {
    ULONG hidx = 0;
    MQ_QHANDLE *qslot = find_qhandle_locked(source_queue, &hidx);
    if (!qslot) {
      ReleaseSRWLockExclusive(&g_mq_lock);
      return MQ_ERROR_INVALID_HANDLE;
    }

    MQ_CURSOR *cslot = nullptr;
    if (cursor) {
      ULONG cidx = 0;
      ULONG cgen = 0;
      if (!parse_tagged(cursor, MQ_CURSOR_TAG, MQ_MAX_CURSORS, &cidx, &cgen)) {
        ReleaseSRWLockExclusive(&g_mq_lock);
        return MQ_ERROR_INVALID_HANDLE;
      }

      cslot = &g_cursors[cidx];
      if (!cslot->Active || (cslot->Generation & 0xFFu) != cgen ||
          cslot->HandleIdx != hidx || cslot->HandleGen != qslot->Generation) {
        ReleaseSRWLockExclusive(&g_mq_lock);
        return MQ_ERROR_INVALID_HANDLE;
      }
    }

    MQ_QUEUE *q = &g_queues[qslot->QueueIdx];
    MQ_MESSAGE *prev = nullptr;
    MQ_MESSAGE *target = nullptr;

    if (!cslot) {
      target = q->Head;
    }
    else if (!cslot->Positioned) {
      if (action == MQ_ACTION_PEEK_NEXT) {
        ReleaseSRWLockExclusive(&g_mq_lock);
        return MQ_ERROR_ILLEGAL_CURSOR_ACTION;
      }

      target = q->Head;
    }
    else if (action == MQ_ACTION_PEEK_NEXT) {
      MQ_MESSAGE *it = q->Head;
      while (it) {
        if (it->SeqId > cslot->CurrentSeq) {
          target = it;
          break;
        }

        prev = it;
        it = it->Next;
      }
    }
    else {
      MQ_MESSAGE *it = q->Head;
      while (it) {
        if (it->SeqId >= cslot->CurrentSeq) {
          target = it;
          break;
        }

        prev = it;
        it = it->Next;
      }
    }

    if (target) {
      HRESULT hr = fill_msg_props(target, props);
      if (hr == MQ_OK) {
        if (cslot) {
          cslot->CurrentSeq = target->SeqId;
          cslot->Positioned = TRUE;
        }

        if (action == MQ_ACTION_RECEIVE) {
          if (prev) {
            prev->Next = target->Next;
          }
          else {
            q->Head = target->Next;
          }

          if (q->Tail == target) {
            q->Tail = prev;
          }

          q->MsgCount--;
          free_message(target);
        }
      }

      ReleaseSRWLockExclusive(&g_mq_lock);
      return hr;
    }

    if (timeout == 0) {
      ReleaseSRWLockExclusive(&g_mq_lock);
      return MQ_ERROR_IO_TIMEOUT;
    }

    DWORD wait_ms = INFINITE;
    if (timeout != INFINITE) {
      DWORD elapsed = GetTickCount() - start_tick;
      if (elapsed >= timeout) {
        ReleaseSRWLockExclusive(&g_mq_lock);
        return MQ_ERROR_IO_TIMEOUT;
      }

      wait_ms = timeout - elapsed;
    }

    if (!SleepConditionVariableSRW(&g_mq_cv, &g_mq_lock, wait_ms, 0)) {
      ReleaseSRWLockExclusive(&g_mq_lock);
      return MQ_ERROR_IO_TIMEOUT;
    }
  }
}

DECLSPEC_EXPORT HRESULT WINAPI MQGetQueueProperties(
  PCWSTR format_name,
  MQPROPS_COMMON *props
) {
  if (!format_name || !*format_name) {
    return MQ_ERROR_ILLEGAL_FORMATNAME;
  }

  if (!props || !props->cProp || !props->aPropID || !props->aPropVar) {
    return MQ_ERROR_PROPERTY;
  }

  AcquireSRWLockShared(&g_mq_lock);
  MQ_QUEUE *q = find_queue_by_format_locked(format_name, nullptr);
  if (!q) {
    ReleaseSRWLockShared(&g_mq_lock);
    return MQ_ERROR_QUEUE_NOT_FOUND;
  }

  for (DWORD i = 0; i < props->cProp; i++) {
    ULONG id = props->aPropID[i];
    PROPVARIANT *v = &props->aPropVar[i];
    if (props->aStatus) {
      props->aStatus[i] = MQ_OK;
    }

    switch (id) {
      case PROPID_Q_INSTANCE:
        if (v->vt == VT_CLSID && v->puuid) {
          *v->puuid = q->InstanceId;
        }
        break;
      case PROPID_Q_TYPE:
        if (v->vt == VT_CLSID && v->puuid) {
          *v->puuid = q->TypeId;
        }
        break;
      case PROPID_Q_JOURNAL:
        v->vt = VT_UI1;
        v->bVal = q->Journal;
        break;
      case PROPID_Q_QUOTA:
        v->vt = VT_UI4;
        v->ulVal = q->Quota;
        break;
      case PROPID_Q_BASEPRIORITY:
        v->vt = VT_I2;
        v->iVal = q->BasePriority;
        break;
      case PROPID_Q_CREATE_TIME:
        v->vt = VT_I4;
        v->lVal = (LONG)q->CreateTime;
        break;
      case PROPID_Q_MODIFY_TIME:
        v->vt = VT_I4;
        v->lVal = (LONG)q->ModifyTime;
        break;
      case PROPID_Q_AUTHENTICATE:
        v->vt = VT_UI1;
        v->bVal = q->Authenticate;
        break;
      case PROPID_Q_PRIV_LEVEL:
        v->vt = VT_UI4;
        v->ulVal = q->PrivLevel;
        break;
      case PROPID_Q_TRANSACTION:
        v->vt = VT_UI1;
        v->bVal = q->Transactional;
        break;
      default:
        break;
    }
  }

  ReleaseSRWLockShared(&g_mq_lock);
  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQSetQueueSecurity(
  PCWSTR format_name,
  DWORD sec_info,
  PVOID sec_desc
) {
  (void)sec_info;
  if (!format_name || !*format_name) {
    return MQ_ERROR_ILLEGAL_FORMATNAME;
  }

  AcquireSRWLockExclusive(&g_mq_lock);
  MQ_QUEUE *q = find_queue_by_format_locked(format_name, nullptr);
  if (!q) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    return MQ_ERROR_QUEUE_NOT_FOUND;
  }

  q->ModifyTime = current_unix_time();
  (void)sec_desc;
  ReleaseSRWLockExclusive(&g_mq_lock);
  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQGetPrivateComputerInformation(
  PCWSTR computer_name,
  MQPROPS_COMMON *props
) {
  (void)computer_name;
  if (!props || !props->cProp || !props->aPropID || !props->aPropVar) {
    return MQ_ERROR_PROPERTY;
  }

  for (DWORD i = 0; i < props->cProp; i++) {
    ULONG id = props->aPropID[i];
    PROPVARIANT *v = &props->aPropVar[i];
    if (props->aStatus) {
      props->aStatus[i] = MQ_OK;
    }

    if (id == PROPID_PC_VERSION) {
      v->vt = VT_UI4;
      v->ulVal = 0x05000000u;
    }
    else if (id == PROPID_PC_DS_ENABLED) {
      v->vt = VT_BOOL;
      v->boolVal = 0;
    }
  }

  return MQ_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI MQGetSecurityContextEx(
  PVOID cert_buf,
  DWORD cert_len,
  HANDLE *ctx_out
) {
  if (!ctx_out) {
    return MQ_ERROR_INVALID_PARAMETER;
  }

  *ctx_out = nullptr;
  BYTE *copy = nullptr;
  if (cert_buf && cert_len) {
    copy = HeapAlloc(GetProcessHeap(), 0, cert_len);
    if (!copy) {
      return MQ_ERROR_INSUFFICIENT_RESOURCES;
    }

    memcpy(copy, cert_buf, cert_len);
  }

  AcquireSRWLockExclusive(&g_mq_lock);
  ULONG idx = MQ_MAX_SECCTXS;
  for (ULONG i = 0; i < MQ_MAX_SECCTXS; i++) {
    if (!g_secctxs[i].Active) {
      idx = i;
      break;
    }
  }

  if (idx == MQ_MAX_SECCTXS) {
    ReleaseSRWLockExclusive(&g_mq_lock);
    if (copy) {
      HeapFree(GetProcessHeap(), 0, copy);
    }

    return MQ_ERROR_INSUFFICIENT_RESOURCES;
  }

  MQ_SECCTX *s = &g_secctxs[idx];
  s->Generation++;
  if ((s->Generation & 0xFFu) == 0) {
    s->Generation++;
  }

  s->Active = TRUE;
  s->CertData = copy;
  s->CertLen = cert_len;

  HANDLE h = make_tagged(MQ_SECCTX_TAG, idx, s->Generation);
  ReleaseSRWLockExclusive(&g_mq_lock);

  *ctx_out = h;
  return MQ_OK;
}

DECLSPEC_EXPORT void WINAPI MQFreeSecurityContext(HANDLE ctx)
{
  ULONG idx = 0;
  ULONG gen = 0;
  if (!parse_tagged(ctx, MQ_SECCTX_TAG, MQ_MAX_SECCTXS, &idx, &gen)) {
    return;
  }

  AcquireSRWLockExclusive(&g_mq_lock);
  MQ_SECCTX *s = &g_secctxs[idx];
  if (s->Active && (s->Generation & 0xFFu) == gen) {
    if (s->CertData) {
      HeapFree(GetProcessHeap(), 0, s->CertData);
      s->CertData = nullptr;
    }

    s->CertLen = 0;
    s->Active = FALSE;
  }

  ReleaseSRWLockExclusive(&g_mq_lock);
}
