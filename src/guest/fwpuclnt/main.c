#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define FWP_MAX_ENGINES 64u
#define FWP_MAX_SOCKS 64u
#define FWP_ENGINE_TAG 0x46570000u
#define FWP_ENUM_TAG 0x454E0000u
#define FWP_SUB_TAG 0x53550000u

#define FWPM_SERVICE_RUNNING 3u

#define FWP_E_CALLOUT_NOT_FOUND 0x80320001u
#define FWP_E_FILTER_NOT_FOUND 0x80320003u
#define FWP_E_LAYER_NOT_FOUND 0x80320004u
#define FWP_E_PROVIDER_NOT_FOUND 0x80320005u
#define FWP_E_PROVIDER_CONTEXT_NOT_FOUND 0x80320006u
#define FWP_E_SUBLAYER_NOT_FOUND 0x80320007u
#define FWP_E_NOT_FOUND 0x80320008u
#define FWP_E_ALREADY_EXISTS 0x80320009u
#define FWP_E_NULL_POINTER 0x8032001Cu
#define FWP_E_INVALID_ENUMERATOR 0x8032001Du
#define FWP_E_TXN_IN_PROGRESS 0x8032002Du
#define FWP_E_NO_TXN_IN_PROGRESS 0x8032002Eu
#define FWP_E_INVALID_PARAMETER 0x80320035u
#define FWP_E_SESSION_ABORTED 0x80320010u

#define IOCTL_FWP_BFE_STATE_GET 0x00124000u
#define IOCTL_FWP_TXN_BEGIN 0x00124004u
#define IOCTL_FWP_TXN_COMMIT 0x00124008u
#define IOCTL_FWP_TXN_ABORT 0x0012400Cu
#define IOCTL_FWP_ADD 0x00124010u
#define IOCTL_FWP_DELETE_BY_KEY 0x00124014u
#define IOCTL_FWP_DELETE_BY_ID 0x00124018u
#define IOCTL_FWP_GET_BY_KEY 0x0012401Cu
#define IOCTL_FWP_GET_BY_ID 0x00124020u
#define IOCTL_FWP_ENUM_CREATE 0x00124024u
#define IOCTL_FWP_ENUM_NEXT 0x00124028u
#define IOCTL_FWP_ENUM_DESTROY 0x0012402Cu
#define IOCTL_FWP_ENGINE_OPT 0x00124030u

enum {
  FWP_KIND_PROVIDER = 0,
  FWP_KIND_SUBLAYER = 1,
  FWP_KIND_CALLOUT = 2,
  FWP_KIND_FILTER = 3,
  FWP_KIND_PCTX = 4,
  FWP_KIND_LAYER = 5,
  FWP_KIND_EMPTY = 6,
};

typedef struct FWP_GUID {
  DWORD Data1;
  WORD Data2;
  WORD Data3;
  BYTE Data4[8];
} FWP_GUID;

typedef struct FWPM_DISPLAY_DATA0_U {
  PWSTR name;
  PWSTR description;
} FWPM_DISPLAY_DATA0_U;

typedef struct FWP_BYTE_BLOB_U {
  UINT32 size;
  BYTE *data;
} FWP_BYTE_BLOB_U;

typedef struct FWP_VALUE0_U {
  UINT32 type;
  ULONG_PTR value;
} FWP_VALUE0_U;

typedef struct FWPM_PROVIDER0_U {
  FWP_GUID providerKey;
  FWPM_DISPLAY_DATA0_U displayData;
  UINT32 flags;
  FWP_BYTE_BLOB_U providerData;
  PWSTR serviceName;
} FWPM_PROVIDER0_U;

typedef struct FWPM_SUBLAYER0_U {
  FWP_GUID subLayerKey;
  FWPM_DISPLAY_DATA0_U displayData;
  UINT32 flags;
  FWP_GUID *providerKey;
  FWP_BYTE_BLOB_U providerData;
  UINT16 weight;
} FWPM_SUBLAYER0_U;

typedef struct FWPM_CALLOUT0_U {
  FWP_GUID calloutKey;
  FWPM_DISPLAY_DATA0_U displayData;
  UINT32 flags;
  FWP_GUID *providerKey;
  FWP_BYTE_BLOB_U providerData;
  FWP_GUID applicableLayer;
  UINT32 calloutId;
} FWPM_CALLOUT0_U;

typedef struct FWPM_ACTION0_U {
  UINT32 type;
  FWP_GUID filterType;
} FWPM_ACTION0_U;

typedef struct FWPM_FILTER_CONDITION0_U {
  FWP_GUID fieldKey;
  UINT32 matchType;
  FWP_VALUE0_U conditionValue;
} FWPM_FILTER_CONDITION0_U;

typedef struct FWPM_FILTER0_U {
  FWP_GUID filterKey;
  FWPM_DISPLAY_DATA0_U displayData;
  UINT32 flags;
  FWP_GUID *providerKey;
  FWP_BYTE_BLOB_U providerData;
  FWP_GUID layerKey;
  FWP_GUID subLayerKey;
  FWP_VALUE0_U weight;
  UINT32 numFilterConditions;
  FWPM_FILTER_CONDITION0_U *filterCondition;
  FWPM_ACTION0_U action;
  union {
    UINT64 rawContext;
    FWP_GUID providerContextKey;
  };
  FWP_GUID *reserved;
  UINT64 filterId;
  FWP_VALUE0_U effectiveWeight;
} FWPM_FILTER0_U;

typedef struct FWPM_PROVIDER_CONTEXT0_U {
  FWP_GUID providerContextKey;
  FWPM_DISPLAY_DATA0_U displayData;
  UINT32 flags;
  FWP_GUID *providerKey;
  FWP_BYTE_BLOB_U providerData;
  UINT32 type;
  void *data;
  UINT64 providerContextId;
} FWPM_PROVIDER_CONTEXT0_U;

typedef struct FWPM_LAYER0_U {
  FWP_GUID layerKey;
  FWPM_DISPLAY_DATA0_U displayData;
  UINT32 flags;
  UINT32 numFields;
  void *field;
  FWP_GUID defaultSubLayerKey;
  UINT16 layerId;
} FWPM_LAYER0_U;

typedef struct FWPM_FILTER_ENUM_TEMPLATE0_U {
  FWP_GUID *providerKey;
  FWP_GUID layerKey;
} FWPM_FILTER_ENUM_TEMPLATE0_U;

typedef struct FWPM_CALLOUT_ENUM_TEMPLATE0_U {
  FWP_GUID *providerKey;
  FWP_GUID layerKey;
} FWPM_CALLOUT_ENUM_TEMPLATE0_U;

typedef struct FWP_WIRE_COND {
  FWP_GUID FieldKey;
  ULONG MatchType;
  ULONG ValueType;
  UINT64 Value;
} FWP_WIRE_COND;

typedef struct FWP_WIRE_OBJ {
  ULONG TotalSize;
  ULONG Kind;
  FWP_GUID Key;
  UINT64 Id;
  ULONG Flags;
  ULONG WeightType;
  UINT64 WeightVal;
  USHORT SubLayerWeight;
  USHORT HasProviderKey;
  ULONG ActionType;
  FWP_GUID ProviderKey;
  FWP_GUID LayerKey;
  FWP_GUID SubLayerKey;
  FWP_GUID ActionFilterType;
  FWP_GUID ProviderContextKey;
  ULONG PctxType;
  ULONG NumConditions;
  ULONG NameOff;
  ULONG NameBytes;
  ULONG DescOff;
  ULONG DescBytes;
  ULONG SvcOff;
  ULONG SvcBytes;
  ULONG DataOff;
  ULONG DataBytes;
  ULONG CondOff;
  ULONG CondBytes;
} FWP_WIRE_OBJ;

typedef struct FWP_WIRE_ADD_OUT {
  UINT64 Id;
  FWP_GUID Key;
} FWP_WIRE_ADD_OUT;

typedef struct FWP_WIRE_KEY_REQ {
  ULONG Kind;
  ULONG Pad;
  FWP_GUID Key;
} FWP_WIRE_KEY_REQ;

typedef struct FWP_WIRE_ID_REQ {
  ULONG Kind;
  ULONG Pad;
  UINT64 Id;
} FWP_WIRE_ID_REQ;

typedef struct FWP_WIRE_ENUM_CREATE_REQ {
  ULONG Kind;
  ULONG Flags;
  FWP_GUID LayerKey;
} FWP_WIRE_ENUM_CREATE_REQ;

typedef struct FWP_WIRE_ENUM_NEXT_REQ {
  ULONG EnumId;
  ULONG Requested;
} FWP_WIRE_ENUM_NEXT_REQ;

typedef struct FWP_WIRE_ENUM_NEXT_HDR {
  ULONG Count;
  ULONG Pad;
} FWP_WIRE_ENUM_NEXT_HDR;

typedef struct FWP_WIRE_OPT_REQ {
  ULONG IsSet;
  ULONG Option;
  ULONG Type;
  ULONG Pad;
  UINT64 Value;
} FWP_WIRE_OPT_REQ;

typedef struct FWP_ENGINE_SLOT {
  BOOL InUse;
  HANDLE Device;
  UINT32 AuthnService;
  DWORD Generation;
} FWP_ENGINE_SLOT;

typedef struct FWP_SOCK_SEC_SLOT {
  BOOL InUse;
  ULONG_PTR Socket;
  DWORD Protocol;
  DWORD Flags;
} FWP_SOCK_SEC_SLOT;

static SRWLOCK g_fwp_lock = SRWLOCK_INIT;
static FWP_ENGINE_SLOT g_engines[FWP_MAX_ENGINES];
static FWP_SOCK_SEC_SLOT g_sock_sec[FWP_MAX_SOCKS];
static volatile LONG g_ns_callouts;
static volatile LONG g_sub_seq;

static SIZE_T fwp_align8(SIZE_T v)
{
  return (v + 7u) & ~(SIZE_T)7u;
}

static DWORD fwp_map_status(NTSTATUS st)
{
  if (NT_SUCCESS(st)) {
    return 0;
  }
  ULONG u = (ULONG)st;
  if ((u & 0xFFFF0000u) == 0xC0220000u) {
    ULONG code = u & 0xFFFFu;
    if (code == 0x0022u) {
      return FWP_E_INVALID_PARAMETER;
    }
    return 0x80320000u | code;
  }
  if (u == 0xC000009Au || u == 0xC0000017u) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  if (u == 0xC0000008u) {
    return FWP_E_SESSION_ABORTED;
  }
  return FWP_E_INVALID_PARAMETER;
}

static HANDLE fwp_open_device(void)
{
  static const WCHAR dev_path[] = L"\\Device\\WfpAle";
  UNICODE_STRING name = {
    sizeof(dev_path) - sizeof(WCHAR),
    sizeof(dev_path),
    (PWSTR)dev_path,
  };
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE, nullptr,
                             nullptr);
  IO_STATUS_BLOCK io = {};
  HANDLE h = nullptr;
  NTSTATUS st = NtCreateFile(
    &h, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &oa, &io, nullptr, 0,
    FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
    FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0
  );
  return NT_SUCCESS(st) ? h : nullptr;
}

static BOOL fwp_get_device(HANDLE engine_handle, HANDLE *out_dev)
{
  ULONG_PTR v = (ULONG_PTR)engine_handle;
  if ((v & 0xFFFF0000u) != FWP_ENGINE_TAG) {
    return FALSE;
  }
  DWORD idx = (DWORD)(v & 0xFFu);
  DWORD gen = (DWORD)((v >> 8) & 0xFFu);
  AcquireSRWLockShared(&g_fwp_lock);
  BOOL ok = idx < FWP_MAX_ENGINES && g_engines[idx].InUse &&
            (g_engines[idx].Generation & 0xFFu) == gen &&
            g_engines[idx].Device != nullptr;
  if (ok) {
    *out_dev = g_engines[idx].Device;
  }
  ReleaseSRWLockShared(&g_fwp_lock);
  return ok;
}

static NTSTATUS fwp_ioctl(
  HANDLE dev,
  ULONG code,
  const void *in_buf,
  ULONG in_len,
  void *out_buf,
  ULONG out_len,
  ULONG_PTR *info_out
)
{
  IO_STATUS_BLOCK io = {};
  NTSTATUS st = NtDeviceIoControlFile(
    dev, nullptr, nullptr, nullptr, &io, code, (PVOID)in_buf, in_len,
    out_buf, out_len
  );
  if (info_out) {
    *info_out = io.Information;
  }
  return st;
}

static SIZE_T fwp_wstr_bytes(PCWSTR s)
{
  if (!s) {
    return 0;
  }
  SIZE_T n = wcslen(s);
  if (n > 1024u) {
    n = 1024u;
  }
  return (n + 1u) * sizeof(WCHAR);
}

static BYTE *fwp_pack_wire(
  ULONG kind,
  const void *obj,
  ULONG *out_len
)
{
  const FWPM_DISPLAY_DATA0_U *dd = nullptr;
  const FWP_GUID *pkey = nullptr;
  const FWP_BYTE_BLOB_U *pdata = nullptr;
  PCWSTR svc = nullptr;
  ULONG cond_cnt = 0;
  const FWPM_FILTER_CONDITION0_U *conds = nullptr;

  FWP_WIRE_OBJ hdr;
  memset(&hdr, 0, sizeof(hdr));
  hdr.Kind = kind;

  if (kind == FWP_KIND_PROVIDER) {
    const FWPM_PROVIDER0_U *o = (const FWPM_PROVIDER0_U *)obj;
    hdr.Key = o->providerKey;
    dd = &o->displayData;
    hdr.Flags = o->flags;
    pdata = &o->providerData;
    svc = o->serviceName;
  }
  else if (kind == FWP_KIND_SUBLAYER) {
    const FWPM_SUBLAYER0_U *o = (const FWPM_SUBLAYER0_U *)obj;
    hdr.Key = o->subLayerKey;
    dd = &o->displayData;
    hdr.Flags = o->flags;
    pkey = o->providerKey;
    pdata = &o->providerData;
    hdr.SubLayerWeight = o->weight;
  }
  else if (kind == FWP_KIND_CALLOUT) {
    const FWPM_CALLOUT0_U *o = (const FWPM_CALLOUT0_U *)obj;
    hdr.Key = o->calloutKey;
    dd = &o->displayData;
    hdr.Flags = o->flags;
    pkey = o->providerKey;
    pdata = &o->providerData;
    hdr.LayerKey = o->applicableLayer;
  }
  else if (kind == FWP_KIND_FILTER) {
    const FWPM_FILTER0_U *o = (const FWPM_FILTER0_U *)obj;
    hdr.Key = o->filterKey;
    dd = &o->displayData;
    hdr.Flags = o->flags;
    pkey = o->providerKey;
    pdata = &o->providerData;
    hdr.LayerKey = o->layerKey;
    hdr.SubLayerKey = o->subLayerKey;
    hdr.WeightType = o->weight.type;
    hdr.WeightVal = (UINT64)o->weight.value;
    hdr.ActionType = o->action.type;
    hdr.ActionFilterType = o->action.filterType;
    hdr.ProviderContextKey = o->providerContextKey;
    cond_cnt = o->numFilterConditions;
    if (cond_cnt > 64u) {
      cond_cnt = 64u;
    }
    conds = o->filterCondition;
  }
  else {
    const FWPM_PROVIDER_CONTEXT0_U *o = (const FWPM_PROVIDER_CONTEXT0_U *)obj;
    hdr.Key = o->providerContextKey;
    dd = &o->displayData;
    hdr.Flags = o->flags;
    pkey = o->providerKey;
    pdata = &o->providerData;
    hdr.PctxType = o->type;
  }

  if (pkey) {
    hdr.HasProviderKey = 1u;
    hdr.ProviderKey = *pkey;
  }

  SIZE_T name_sz = dd ? fwp_wstr_bytes(dd->name) : 0;
  SIZE_T desc_sz = dd ? fwp_wstr_bytes(dd->description) : 0;
  SIZE_T svc_sz = fwp_wstr_bytes(svc);
  SIZE_T data_sz = (pdata && pdata->data && pdata->size <= 0x10000u)
                     ? pdata->size
                     : 0;
  SIZE_T cond_sz = (cond_cnt && conds) ? cond_cnt * sizeof(FWP_WIRE_COND) : 0;

  SIZE_T total = fwp_align8(sizeof(FWP_WIRE_OBJ)) + fwp_align8(name_sz) +
                 fwp_align8(desc_sz) + fwp_align8(svc_sz) +
                 fwp_align8(data_sz) + fwp_align8(cond_sz);
  BYTE *buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
  if (!buf) {
    return nullptr;
  }

  hdr.TotalSize = (ULONG)total;
  SIZE_T pos = fwp_align8(sizeof(FWP_WIRE_OBJ));
  if (name_sz) {
    hdr.NameOff = (ULONG)pos;
    hdr.NameBytes = (ULONG)name_sz;
    memcpy(buf + pos, dd->name, name_sz - sizeof(WCHAR));
    pos += fwp_align8(name_sz);
  }
  if (desc_sz) {
    hdr.DescOff = (ULONG)pos;
    hdr.DescBytes = (ULONG)desc_sz;
    memcpy(buf + pos, dd->description, desc_sz - sizeof(WCHAR));
    pos += fwp_align8(desc_sz);
  }
  if (svc_sz) {
    hdr.SvcOff = (ULONG)pos;
    hdr.SvcBytes = (ULONG)svc_sz;
    memcpy(buf + pos, svc, svc_sz - sizeof(WCHAR));
    pos += fwp_align8(svc_sz);
  }
  if (data_sz) {
    hdr.DataOff = (ULONG)pos;
    hdr.DataBytes = (ULONG)data_sz;
    memcpy(buf + pos, pdata->data, data_sz);
    pos += fwp_align8(data_sz);
  }
  if (cond_sz) {
    hdr.NumConditions = cond_cnt;
    hdr.CondOff = (ULONG)pos;
    hdr.CondBytes = (ULONG)cond_sz;
    FWP_WIRE_COND *wc = (FWP_WIRE_COND *)(buf + pos);
    for (ULONG i = 0; i < cond_cnt; i++) {
      wc[i].FieldKey = conds[i].fieldKey;
      wc[i].MatchType = conds[i].matchType;
      wc[i].ValueType = conds[i].conditionValue.type;
      wc[i].Value = (UINT64)conds[i].conditionValue.value;
    }
  }
  memcpy(buf, &hdr, sizeof(hdr));
  *out_len = (ULONG)total;
  return buf;
}

static SIZE_T fwp_user_struct_size(ULONG kind)
{
  switch (kind) {
    case FWP_KIND_PROVIDER:
      return sizeof(FWPM_PROVIDER0_U);
    case FWP_KIND_SUBLAYER:
      return sizeof(FWPM_SUBLAYER0_U);
    case FWP_KIND_CALLOUT:
      return sizeof(FWPM_CALLOUT0_U);
    case FWP_KIND_FILTER:
      return sizeof(FWPM_FILTER0_U);
    case FWP_KIND_PCTX:
      return sizeof(FWPM_PROVIDER_CONTEXT0_U);
    case FWP_KIND_LAYER:
      return sizeof(FWPM_LAYER0_U);
    default:
      return 0;
  }
}

static SIZE_T fwp_unpack_size(const FWP_WIRE_OBJ *w)
{
  SIZE_T base = fwp_user_struct_size(w->Kind);
  SIZE_T pkey_sz = w->HasProviderKey ? sizeof(FWP_GUID) : 0;
  SIZE_T cond_sz = (w->Kind == FWP_KIND_FILTER && w->NumConditions)
                     ? w->NumConditions * sizeof(FWPM_FILTER_CONDITION0_U)
                     : 0;
  return fwp_align8(base) + fwp_align8(w->NameBytes) +
         fwp_align8(w->DescBytes) + fwp_align8(w->SvcBytes) +
         fwp_align8(pkey_sz) + fwp_align8(w->DataBytes) + fwp_align8(cond_sz);
}

static SIZE_T fwp_unpack_into(const FWP_WIRE_OBJ *w, BYTE *dst)
{
  const BYTE *src = (const BYTE *)w;
  SIZE_T base = fwp_user_struct_size(w->Kind);
  SIZE_T total = fwp_unpack_size(w);
  memset(dst, 0, total);
  SIZE_T pos = fwp_align8(base);

  PWSTR name_ptr = nullptr;
  PWSTR desc_ptr = nullptr;
  PWSTR svc_ptr = nullptr;
  FWP_GUID *pkey_ptr = nullptr;
  BYTE *data_ptr = nullptr;
  FWPM_FILTER_CONDITION0_U *cond_ptr = nullptr;

  if (w->NameBytes && w->NameOff + w->NameBytes <= w->TotalSize) {
    name_ptr = (PWSTR)(dst + pos);
    memcpy(name_ptr, src + w->NameOff, w->NameBytes);
    pos += fwp_align8(w->NameBytes);
  }
  if (w->DescBytes && w->DescOff + w->DescBytes <= w->TotalSize) {
    desc_ptr = (PWSTR)(dst + pos);
    memcpy(desc_ptr, src + w->DescOff, w->DescBytes);
    pos += fwp_align8(w->DescBytes);
  }
  if (w->SvcBytes && w->SvcOff + w->SvcBytes <= w->TotalSize) {
    svc_ptr = (PWSTR)(dst + pos);
    memcpy(svc_ptr, src + w->SvcOff, w->SvcBytes);
    pos += fwp_align8(w->SvcBytes);
  }
  if (w->HasProviderKey) {
    pkey_ptr = (FWP_GUID *)(dst + pos);
    *pkey_ptr = w->ProviderKey;
    pos += fwp_align8(sizeof(FWP_GUID));
  }
  if (w->DataBytes && w->DataOff + w->DataBytes <= w->TotalSize) {
    data_ptr = dst + pos;
    memcpy(data_ptr, src + w->DataOff, w->DataBytes);
    pos += fwp_align8(w->DataBytes);
  }
  if (w->Kind == FWP_KIND_FILTER && w->NumConditions &&
      w->CondOff + w->NumConditions * sizeof(FWP_WIRE_COND) <= w->TotalSize) {
    cond_ptr = (FWPM_FILTER_CONDITION0_U *)(dst + pos);
    const FWP_WIRE_COND *wc = (const FWP_WIRE_COND *)(src + w->CondOff);
    for (ULONG i = 0; i < w->NumConditions; i++) {
      cond_ptr[i].fieldKey = wc[i].FieldKey;
      cond_ptr[i].matchType = wc[i].MatchType;
      cond_ptr[i].conditionValue.type = wc[i].ValueType;
      cond_ptr[i].conditionValue.value = (ULONG_PTR)wc[i].Value;
    }
  }

  if (w->Kind == FWP_KIND_PROVIDER) {
    FWPM_PROVIDER0_U *o = (FWPM_PROVIDER0_U *)dst;
    o->providerKey = w->Key;
    o->displayData.name = name_ptr;
    o->displayData.description = desc_ptr;
    o->flags = w->Flags;
    o->providerData.size = data_ptr ? w->DataBytes : 0;
    o->providerData.data = data_ptr;
    o->serviceName = svc_ptr;
  }
  else if (w->Kind == FWP_KIND_SUBLAYER) {
    FWPM_SUBLAYER0_U *o = (FWPM_SUBLAYER0_U *)dst;
    o->subLayerKey = w->Key;
    o->displayData.name = name_ptr;
    o->displayData.description = desc_ptr;
    o->flags = w->Flags;
    o->providerKey = pkey_ptr;
    o->providerData.size = data_ptr ? w->DataBytes : 0;
    o->providerData.data = data_ptr;
    o->weight = w->SubLayerWeight;
  }
  else if (w->Kind == FWP_KIND_CALLOUT) {
    FWPM_CALLOUT0_U *o = (FWPM_CALLOUT0_U *)dst;
    o->calloutKey = w->Key;
    o->displayData.name = name_ptr;
    o->displayData.description = desc_ptr;
    o->flags = w->Flags;
    o->providerKey = pkey_ptr;
    o->providerData.size = data_ptr ? w->DataBytes : 0;
    o->providerData.data = data_ptr;
    o->applicableLayer = w->LayerKey;
    o->calloutId = (UINT32)w->Id;
  }
  else if (w->Kind == FWP_KIND_FILTER) {
    FWPM_FILTER0_U *o = (FWPM_FILTER0_U *)dst;
    o->filterKey = w->Key;
    o->displayData.name = name_ptr;
    o->displayData.description = desc_ptr;
    o->flags = w->Flags;
    o->providerKey = pkey_ptr;
    o->providerData.size = data_ptr ? w->DataBytes : 0;
    o->providerData.data = data_ptr;
    o->layerKey = w->LayerKey;
    o->subLayerKey = w->SubLayerKey;
    o->weight.type = w->WeightType;
    o->weight.value = (ULONG_PTR)w->WeightVal;
    o->numFilterConditions = cond_ptr ? w->NumConditions : 0;
    o->filterCondition = cond_ptr;
    o->action.type = w->ActionType;
    o->action.filterType = w->ActionFilterType;
    o->providerContextKey = w->ProviderContextKey;
    o->filterId = w->Id;
    o->effectiveWeight = o->weight;
  }
  else if (w->Kind == FWP_KIND_PCTX) {
    FWPM_PROVIDER_CONTEXT0_U *o = (FWPM_PROVIDER_CONTEXT0_U *)dst;
    o->providerContextKey = w->Key;
    o->displayData.name = name_ptr;
    o->displayData.description = desc_ptr;
    o->flags = w->Flags;
    o->providerKey = pkey_ptr;
    o->providerData.size = data_ptr ? w->DataBytes : 0;
    o->providerData.data = data_ptr;
    o->type = w->PctxType;
    o->providerContextId = w->Id;
  }
  else if (w->Kind == FWP_KIND_LAYER) {
    FWPM_LAYER0_U *o = (FWPM_LAYER0_U *)dst;
    o->layerKey = w->Key;
    o->displayData.name = name_ptr;
    o->displayData.description = desc_ptr;
    o->flags = w->Flags;
    o->defaultSubLayerKey = w->SubLayerKey;
    o->layerId = (UINT16)w->Id;
  }
  return total;
}

static DWORD fwp_add_common(
  HANDLE engine_handle,
  ULONG kind,
  const void *obj,
  UINT64 *id_out
)
{
  if (!engine_handle || !obj) {
    return FWP_E_NULL_POINTER;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  ULONG wire_len = 0;
  BYTE *wire = fwp_pack_wire(kind, obj, &wire_len);
  if (!wire) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  FWP_WIRE_ADD_OUT out = {};
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_ADD, wire, wire_len, &out, sizeof(out), nullptr
  );
  HeapFree(GetProcessHeap(), 0, wire);
  if (NT_SUCCESS(st) && id_out) {
    *id_out = out.Id;
  }
  return fwp_map_status(st);
}

static DWORD fwp_del_key_common(
  HANDLE engine_handle,
  ULONG kind,
  const FWP_GUID *key
)
{
  if (!engine_handle || !key) {
    return FWP_E_NULL_POINTER;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  FWP_WIRE_KEY_REQ req = {kind, 0, *key};
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_DELETE_BY_KEY, &req, sizeof(req), nullptr, 0, nullptr
  );
  return fwp_map_status(st);
}

static DWORD fwp_del_id_common(HANDLE engine_handle, ULONG kind, UINT64 id)
{
  if (!engine_handle) {
    return FWP_E_NULL_POINTER;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  FWP_WIRE_ID_REQ req = {kind, 0, id};
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_DELETE_BY_ID, &req, sizeof(req), nullptr, 0, nullptr
  );
  return fwp_map_status(st);
}

static DWORD fwp_get_common(
  HANDLE engine_handle,
  ULONG code,
  const void *req,
  ULONG req_len,
  void **out
)
{
  if (!engine_handle || !out) {
    return FWP_E_NULL_POINTER;
  }
  *out = nullptr;
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }

  ULONG cap = 4096u;
  BYTE *wire = nullptr;
  NTSTATUS st = 0;
  ULONG_PTR info = 0;
  for (int tries = 0; tries < 4; tries++) {
    wire = HeapAlloc(GetProcessHeap(), 0, cap);
    if (!wire) {
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    st = fwp_ioctl(dev, code, req, req_len, wire, cap, &info);
    if ((ULONG)st != 0xC0000023u) {
      break;
    }
    ULONG need = cap * 2u;
    if (info >= sizeof(ULONG)) {
      ULONG reported = 0;
      memcpy(&reported, wire, sizeof(reported));
      if (reported > cap && reported <= 0x100000u) {
        need = reported;
      }
    }
    HeapFree(GetProcessHeap(), 0, wire);
    wire = nullptr;
    cap = need;
  }

  if (!wire) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  if (!NT_SUCCESS(st) || info < sizeof(FWP_WIRE_OBJ)) {
    HeapFree(GetProcessHeap(), 0, wire);
    return fwp_map_status(st);
  }

  const FWP_WIRE_OBJ *w = (const FWP_WIRE_OBJ *)wire;
  SIZE_T obj_sz = fwp_unpack_size(w);
  BYTE *res = HeapAlloc(GetProcessHeap(), 0, obj_sz);
  if (!res) {
    HeapFree(GetProcessHeap(), 0, wire);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  fwp_unpack_into(w, res);
  HeapFree(GetProcessHeap(), 0, wire);
  *out = res;
  return 0;
}

static DWORD fwp_get_key_common(
  HANDLE engine_handle,
  ULONG kind,
  const FWP_GUID *key,
  void **out
)
{
  if (!key) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_KEY_REQ req = {kind, 0, *key};
  return fwp_get_common(
    engine_handle, IOCTL_FWP_GET_BY_KEY, &req, sizeof(req), out
  );
}

static DWORD fwp_get_id_common(
  HANDLE engine_handle,
  ULONG kind,
  UINT64 id,
  void **out
)
{
  FWP_WIRE_ID_REQ req = {kind, 0, id};
  return fwp_get_common(
    engine_handle, IOCTL_FWP_GET_BY_ID, &req, sizeof(req), out
  );
}

static DWORD fwp_enum_create_common(
  HANDLE engine_handle,
  ULONG kind,
  const FWP_GUID *layer_key,
  PHANDLE enum_handle
)
{
  if (!engine_handle || !enum_handle) {
    return FWP_E_NULL_POINTER;
  }
  *enum_handle = nullptr;
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  FWP_WIRE_ENUM_CREATE_REQ req = {};
  req.Kind = kind;
  if (layer_key) {
    req.LayerKey = *layer_key;
  }
  ULONG eid = 0;
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_ENUM_CREATE, &req, sizeof(req), &eid, sizeof(eid), nullptr
  );
  if (!NT_SUCCESS(st)) {
    return fwp_map_status(st);
  }
  *enum_handle = (HANDLE)(ULONG_PTR)(FWP_ENUM_TAG | (eid & 0xFFFFu));
  return 0;
}

static DWORD fwp_enum_destroy_common(HANDLE engine_handle, HANDLE enum_handle)
{
  if (!engine_handle) {
    return FWP_E_NULL_POINTER;
  }
  if (!enum_handle) {
    return 0;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  ULONG_PTR v = (ULONG_PTR)enum_handle;
  if ((v & 0xFFFF0000u) != FWP_ENUM_TAG) {
    return FWP_E_INVALID_ENUMERATOR;
  }
  ULONG eid = (ULONG)(v & 0xFFFFu);
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_ENUM_DESTROY, &eid, sizeof(eid), nullptr, 0, nullptr
  );
  return fwp_map_status(st);
}

static DWORD fwp_enum_next_common(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  if (!engine_handle || !entries || !num_returned) {
    return FWP_E_NULL_POINTER;
  }
  *entries = nullptr;
  *num_returned = 0;
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  ULONG_PTR v = (ULONG_PTR)enum_handle;
  if (!enum_handle || (v & 0xFFFF0000u) != FWP_ENUM_TAG) {
    return FWP_E_INVALID_ENUMERATOR;
  }
  if (!num_requested) {
    return 0;
  }

  FWP_WIRE_ENUM_NEXT_REQ req = {(ULONG)(v & 0xFFFFu), num_requested};
  ULONG cap = 16384u;
  BYTE *wire = nullptr;
  NTSTATUS st = 0;
  ULONG_PTR info = 0;
  for (int tries = 0; tries < 4; tries++) {
    wire = HeapAlloc(GetProcessHeap(), 0, cap);
    if (!wire) {
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    st = fwp_ioctl(
      dev, IOCTL_FWP_ENUM_NEXT, &req, sizeof(req), wire, cap, &info
    );
    if ((ULONG)st != 0xC0000023u) {
      break;
    }
    ULONG need = cap * 2u;
    if (info >= sizeof(ULONG)) {
      ULONG reported = 0;
      memcpy(&reported, wire, sizeof(reported));
      if (reported > cap && reported <= 0x200000u) {
        need = reported;
      }
    }
    HeapFree(GetProcessHeap(), 0, wire);
    wire = nullptr;
    cap = need;
  }

  if (!wire) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  if (!NT_SUCCESS(st) || info < sizeof(FWP_WIRE_ENUM_NEXT_HDR)) {
    HeapFree(GetProcessHeap(), 0, wire);
    return fwp_map_status(st);
  }

  FWP_WIRE_ENUM_NEXT_HDR hdr = {};
  memcpy(&hdr, wire, sizeof(hdr));
  if (!hdr.Count) {
    HeapFree(GetProcessHeap(), 0, wire);
    return 0;
  }

  SIZE_T data_bytes = 0;
  SIZE_T pos = sizeof(FWP_WIRE_ENUM_NEXT_HDR);
  ULONG valid = 0;
  for (ULONG i = 0; i < hdr.Count && pos + sizeof(FWP_WIRE_OBJ) <= info; i++) {
    const FWP_WIRE_OBJ *w = (const FWP_WIRE_OBJ *)(wire + pos);
    if (w->TotalSize < sizeof(FWP_WIRE_OBJ) || pos + w->TotalSize > info) {
      break;
    }
    data_bytes += fwp_align8(fwp_unpack_size(w));
    pos += w->TotalSize;
    valid++;
  }
  if (!valid) {
    HeapFree(GetProcessHeap(), 0, wire);
    return 0;
  }

  SIZE_T ptrs_bytes = fwp_align8((SIZE_T)valid * sizeof(void *));
  BYTE *out = HeapAlloc(GetProcessHeap(), 0, ptrs_bytes + data_bytes);
  if (!out) {
    HeapFree(GetProcessHeap(), 0, wire);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  void **ptrs = (void **)out;
  SIZE_T out_pos = ptrs_bytes;
  pos = sizeof(FWP_WIRE_ENUM_NEXT_HDR);
  for (ULONG i = 0; i < valid; i++) {
    const FWP_WIRE_OBJ *w = (const FWP_WIRE_OBJ *)(wire + pos);
    SIZE_T sz = fwp_unpack_into(w, out + out_pos);
    ptrs[i] = out + out_pos;
    out_pos += fwp_align8(sz);
    pos += w->TotalSize;
  }
  HeapFree(GetProcessHeap(), 0, wire);
  *entries = ptrs;
  *num_returned = valid;
  return 0;
}

__declspec(dllexport) UINT32 WINAPI FwpmBfeStateGet0(void)
{
  HANDLE dev = fwp_open_device();
  if (!dev) {
    return FWPM_SERVICE_RUNNING;
  }
  ULONG state = FWPM_SERVICE_RUNNING;
  fwp_ioctl(
    dev, IOCTL_FWP_BFE_STATE_GET, nullptr, 0, &state, sizeof(state), nullptr
  );
  NtClose(dev);
  return state;
}

__declspec(dllexport) DWORD WINAPI FwpmBfeStateSubscribeChanges0(
  void *device_object,
  void *callback,
  void *context,
  HANDLE *change_handle
)
{
  (void)device_object;
  (void)context;
  if (!callback || !change_handle) {
    return FWP_E_NULL_POINTER;
  }
  LONG id = InterlockedIncrement(&g_sub_seq);
  *change_handle = (HANDLE)(ULONG_PTR)(FWP_SUB_TAG | ((ULONG)id & 0xFFFFu));
  return 0;
}

__declspec(dllexport) DWORD WINAPI FwpmBfeStateUnsubscribeChanges0(
  HANDLE change_handle
)
{
  (void)change_handle;
  return 0;
}

__declspec(dllexport) DWORD WINAPI NamespaceCallout(
  PCWSTR name,
  DWORD count,
  PVOID addresses
)
{
  if (!name || (count > 0 && !addresses)) {
    return ERROR_INVALID_PARAMETER;
  }
  InterlockedIncrement(&g_ns_callouts);
  return 0;
}

__declspec(dllexport) DWORD WINAPI FwpmEngineOpen0(
  PCWSTR server_name,
  UINT32 authn_service,
  PVOID auth_identity,
  PVOID session,
  PHANDLE engine_handle
)
{
  (void)server_name;
  (void)auth_identity;
  (void)session;

  if (!engine_handle) {
    return FWP_E_NULL_POINTER;
  }
  *engine_handle = nullptr;

  HANDLE dev = fwp_open_device();
  if (!dev) {
    return ERROR_NOT_READY;
  }

  AcquireSRWLockExclusive(&g_fwp_lock);
  DWORD slot = FWP_MAX_ENGINES;
  for (DWORD i = 0; i < FWP_MAX_ENGINES; i++) {
    if (!g_engines[i].InUse) {
      slot = i;
      break;
    }
  }
  if (slot == FWP_MAX_ENGINES) {
    ReleaseSRWLockExclusive(&g_fwp_lock);
    NtClose(dev);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  g_engines[slot].InUse = TRUE;
  g_engines[slot].Device = dev;
  g_engines[slot].AuthnService = authn_service;
  g_engines[slot].Generation++;
  HANDLE h = (HANDLE)(ULONG_PTR)(FWP_ENGINE_TAG |
                                 ((g_engines[slot].Generation & 0xFFu) << 8) |
                                 (slot & 0xFFu));
  ReleaseSRWLockExclusive(&g_fwp_lock);

  *engine_handle = h;
  return 0;
}

__declspec(dllexport) DWORD WINAPI FwpmEngineClose0(HANDLE engine_handle)
{
  if (!engine_handle) {
    return FWP_E_INVALID_PARAMETER;
  }
  ULONG_PTR v = (ULONG_PTR)engine_handle;
  if ((v & 0xFFFF0000u) != FWP_ENGINE_TAG) {
    return FWP_E_SESSION_ABORTED;
  }
  DWORD idx = (DWORD)(v & 0xFFu);
  DWORD gen = (DWORD)((v >> 8) & 0xFFu);

  HANDLE dev = nullptr;
  AcquireSRWLockExclusive(&g_fwp_lock);
  if (idx >= FWP_MAX_ENGINES || !g_engines[idx].InUse ||
      (g_engines[idx].Generation & 0xFFu) != gen) {
    ReleaseSRWLockExclusive(&g_fwp_lock);
    return FWP_E_SESSION_ABORTED;
  }
  dev = g_engines[idx].Device;
  g_engines[idx].Device = nullptr;
  g_engines[idx].InUse = FALSE;
  ReleaseSRWLockExclusive(&g_fwp_lock);

  if (dev) {
    NtClose(dev);
  }
  return 0;
}

__declspec(dllexport) DWORD WINAPI FwpmEngineGetOption0(
  HANDLE engine_handle,
  UINT32 option,
  FWP_VALUE0_U **value
)
{
  if (!engine_handle || !value) {
    return FWP_E_NULL_POINTER;
  }
  *value = nullptr;
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  FWP_WIRE_OPT_REQ req = {0, option, 0, 0, 0};
  FWP_WIRE_OPT_REQ rep = {};
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_ENGINE_OPT, &req, sizeof(req), &rep, sizeof(rep), nullptr
  );
  if (!NT_SUCCESS(st)) {
    return fwp_map_status(st);
  }
  FWP_VALUE0_U *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
  if (!v) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  v->type = rep.Type;
  v->value = (ULONG_PTR)rep.Value;
  *value = v;
  return 0;
}

__declspec(dllexport) DWORD WINAPI FwpmEngineSetOption0(
  HANDLE engine_handle,
  UINT32 option,
  const FWP_VALUE0_U *new_value
)
{
  if (!engine_handle || !new_value) {
    return FWP_E_NULL_POINTER;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  FWP_WIRE_OPT_REQ req = {
    1u, option, new_value->type, 0, (UINT64)new_value->value
  };
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_ENGINE_OPT, &req, sizeof(req), nullptr, 0, nullptr
  );
  return fwp_map_status(st);
}

__declspec(dllexport) void WINAPI FwpmFreeMemory0(void **p)
{
  if (!p || !*p) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, *p);
  *p = nullptr;
}

__declspec(dllexport) DWORD WINAPI FwpmTransactionBegin0(
  HANDLE engine_handle,
  UINT32 flags
)
{
  if (!engine_handle) {
    return FWP_E_NULL_POINTER;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_TXN_BEGIN, &flags, sizeof(flags), nullptr, 0, nullptr
  );
  return fwp_map_status(st);
}

__declspec(dllexport) DWORD WINAPI FwpmTransactionCommit0(HANDLE engine_handle)
{
  if (!engine_handle) {
    return FWP_E_NULL_POINTER;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_TXN_COMMIT, nullptr, 0, nullptr, 0, nullptr
  );
  return fwp_map_status(st);
}

__declspec(dllexport) DWORD WINAPI FwpmTransactionAbort0(HANDLE engine_handle)
{
  if (!engine_handle) {
    return FWP_E_NULL_POINTER;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  NTSTATUS st = fwp_ioctl(
    dev, IOCTL_FWP_TXN_ABORT, nullptr, 0, nullptr, 0, nullptr
  );
  return fwp_map_status(st);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderAdd0(
  HANDLE engine_handle,
  const void *provider,
  PVOID sd
)
{
  (void)sd;
  return fwp_add_common(engine_handle, FWP_KIND_PROVIDER, provider, nullptr);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderDeleteByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key
)
{
  return fwp_del_key_common(engine_handle, FWP_KIND_PROVIDER, key);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderGetByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key,
  void **provider
)
{
  return fwp_get_key_common(engine_handle, FWP_KIND_PROVIDER, key, provider);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderCreateEnumHandle0(
  HANDLE engine_handle,
  const void *enum_template,
  PHANDLE enum_handle
)
{
  (void)enum_template;
  return fwp_enum_create_common(
    engine_handle, FWP_KIND_PROVIDER, nullptr, enum_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmProviderEnum0(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmProviderDestroyEnumHandle0(
  HANDLE engine_handle,
  HANDLE enum_handle
)
{
  return fwp_enum_destroy_common(engine_handle, enum_handle);
}

__declspec(dllexport) DWORD WINAPI FwpmSubLayerAdd0(
  HANDLE engine_handle,
  const void *sublayer,
  PVOID sd
)
{
  (void)sd;
  return fwp_add_common(engine_handle, FWP_KIND_SUBLAYER, sublayer, nullptr);
}

__declspec(dllexport) DWORD WINAPI FwpmSubLayerDeleteByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key
)
{
  return fwp_del_key_common(engine_handle, FWP_KIND_SUBLAYER, key);
}

__declspec(dllexport) DWORD WINAPI FwpmSubLayerGetByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key,
  void **sublayer
)
{
  return fwp_get_key_common(engine_handle, FWP_KIND_SUBLAYER, key, sublayer);
}

__declspec(dllexport) DWORD WINAPI FwpmSubLayerCreateEnumHandle0(
  HANDLE engine_handle,
  const void *enum_template,
  PHANDLE enum_handle
)
{
  (void)enum_template;
  return fwp_enum_create_common(
    engine_handle, FWP_KIND_SUBLAYER, nullptr, enum_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmSubLayerEnum0(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmSubLayerDestroyEnumHandle0(
  HANDLE engine_handle,
  HANDLE enum_handle
)
{
  return fwp_enum_destroy_common(engine_handle, enum_handle);
}

__declspec(dllexport) DWORD WINAPI FwpmCalloutAdd0(
  HANDLE engine_handle,
  const void *callout,
  PVOID sd,
  UINT32 *id
)
{
  (void)sd;
  UINT64 id64 = 0;
  DWORD err = fwp_add_common(engine_handle, FWP_KIND_CALLOUT, callout, &id64);
  if (!err && id) {
    *id = (UINT32)id64;
  }
  return err;
}

__declspec(dllexport) DWORD WINAPI FwpmCalloutDeleteById0(
  HANDLE engine_handle,
  UINT32 id
)
{
  return fwp_del_id_common(engine_handle, FWP_KIND_CALLOUT, (UINT64)id);
}

__declspec(dllexport) DWORD WINAPI FwpmCalloutDeleteByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key
)
{
  return fwp_del_key_common(engine_handle, FWP_KIND_CALLOUT, key);
}

__declspec(dllexport) DWORD WINAPI FwpmCalloutGetById0(
  HANDLE engine_handle,
  UINT32 id,
  void **callout
)
{
  return fwp_get_id_common(
    engine_handle, FWP_KIND_CALLOUT, (UINT64)id, callout
  );
}

__declspec(dllexport) DWORD WINAPI FwpmCalloutGetByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key,
  void **callout
)
{
  return fwp_get_key_common(engine_handle, FWP_KIND_CALLOUT, key, callout);
}

__declspec(dllexport) DWORD WINAPI FwpmCalloutCreateEnumHandle0(
  HANDLE engine_handle,
  const FWPM_CALLOUT_ENUM_TEMPLATE0_U *enum_template,
  PHANDLE enum_handle
)
{
  return fwp_enum_create_common(
    engine_handle, FWP_KIND_CALLOUT,
    enum_template ? &enum_template->layerKey : nullptr, enum_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmCalloutEnum0(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmCalloutDestroyEnumHandle0(
  HANDLE engine_handle,
  HANDLE enum_handle
)
{
  return fwp_enum_destroy_common(engine_handle, enum_handle);
}

__declspec(dllexport) DWORD WINAPI FwpmFilterAdd0(
  HANDLE engine_handle,
  const void *filter,
  PVOID sd,
  UINT64 *id
)
{
  (void)sd;
  return fwp_add_common(engine_handle, FWP_KIND_FILTER, filter, id);
}

__declspec(dllexport) DWORD WINAPI FwpmFilterDeleteById0(
  HANDLE engine_handle,
  UINT64 id
)
{
  return fwp_del_id_common(engine_handle, FWP_KIND_FILTER, id);
}

__declspec(dllexport) DWORD WINAPI FwpmFilterDeleteByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key
)
{
  return fwp_del_key_common(engine_handle, FWP_KIND_FILTER, key);
}

__declspec(dllexport) DWORD WINAPI FwpmFilterGetById0(
  HANDLE engine_handle,
  UINT64 id,
  void **filter
)
{
  return fwp_get_id_common(engine_handle, FWP_KIND_FILTER, id, filter);
}

__declspec(dllexport) DWORD WINAPI FwpmFilterGetByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key,
  void **filter
)
{
  return fwp_get_key_common(engine_handle, FWP_KIND_FILTER, key, filter);
}

__declspec(dllexport) DWORD WINAPI FwpmFilterCreateEnumHandle0(
  HANDLE engine_handle,
  const FWPM_FILTER_ENUM_TEMPLATE0_U *enum_template,
  PHANDLE enum_handle
)
{
  return fwp_enum_create_common(
    engine_handle, FWP_KIND_FILTER,
    enum_template ? &enum_template->layerKey : nullptr, enum_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmFilterEnum0(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmFilterDestroyEnumHandle0(
  HANDLE engine_handle,
  HANDLE enum_handle
)
{
  return fwp_enum_destroy_common(engine_handle, enum_handle);
}

__declspec(dllexport) DWORD WINAPI FwpmLayerGetById0(
  HANDLE engine_handle,
  UINT16 id,
  void **layer
)
{
  return fwp_get_id_common(engine_handle, FWP_KIND_LAYER, (UINT64)id, layer);
}

__declspec(dllexport) DWORD WINAPI FwpmLayerGetByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key,
  void **layer
)
{
  return fwp_get_key_common(engine_handle, FWP_KIND_LAYER, key, layer);
}

__declspec(dllexport) DWORD WINAPI FwpmLayerCreateEnumHandle0(
  HANDLE engine_handle,
  const void *enum_template,
  PHANDLE enum_handle
)
{
  (void)enum_template;
  return fwp_enum_create_common(
    engine_handle, FWP_KIND_LAYER, nullptr, enum_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmLayerEnum0(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmLayerDestroyEnumHandle0(
  HANDLE engine_handle,
  HANDLE enum_handle
)
{
  return fwp_enum_destroy_common(engine_handle, enum_handle);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextAdd0(
  HANDLE engine_handle,
  const void *provider_context,
  PVOID sd,
  UINT64 *id
)
{
  (void)sd;
  return fwp_add_common(engine_handle, FWP_KIND_PCTX, provider_context, id);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextAdd1(
  HANDLE engine_handle,
  const void *provider_context,
  PVOID sd,
  UINT64 *id
)
{
  (void)sd;
  return fwp_add_common(engine_handle, FWP_KIND_PCTX, provider_context, id);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextAdd2(
  HANDLE engine_handle,
  const void *provider_context,
  PVOID sd,
  UINT64 *id
)
{
  (void)sd;
  return fwp_add_common(engine_handle, FWP_KIND_PCTX, provider_context, id);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextAdd3(
  HANDLE engine_handle,
  const void *provider_context,
  PVOID sd,
  UINT64 *id
)
{
  (void)sd;
  return fwp_add_common(engine_handle, FWP_KIND_PCTX, provider_context, id);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextDeleteByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key
)
{
  return fwp_del_key_common(engine_handle, FWP_KIND_PCTX, key);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextDeleteById0(
  HANDLE engine_handle,
  UINT64 id
)
{
  return fwp_del_id_common(engine_handle, FWP_KIND_PCTX, id);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextGetByKey0(
  HANDLE engine_handle,
  const FWP_GUID *key,
  void **pctx
)
{
  return fwp_get_key_common(engine_handle, FWP_KIND_PCTX, key, pctx);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextGetByKey1(
  HANDLE engine_handle,
  const FWP_GUID *key,
  void **pctx
)
{
  return fwp_get_key_common(engine_handle, FWP_KIND_PCTX, key, pctx);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextGetByKey2(
  HANDLE engine_handle,
  const FWP_GUID *key,
  void **pctx
)
{
  return fwp_get_key_common(engine_handle, FWP_KIND_PCTX, key, pctx);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextGetByKey3(
  HANDLE engine_handle,
  const FWP_GUID *key,
  void **pctx
)
{
  return fwp_get_key_common(engine_handle, FWP_KIND_PCTX, key, pctx);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextGetById0(
  HANDLE engine_handle,
  UINT64 id,
  void **pctx
)
{
  return fwp_get_id_common(engine_handle, FWP_KIND_PCTX, id, pctx);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextGetById1(
  HANDLE engine_handle,
  UINT64 id,
  void **pctx
)
{
  return fwp_get_id_common(engine_handle, FWP_KIND_PCTX, id, pctx);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextGetById2(
  HANDLE engine_handle,
  UINT64 id,
  void **pctx
)
{
  return fwp_get_id_common(engine_handle, FWP_KIND_PCTX, id, pctx);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextGetById3(
  HANDLE engine_handle,
  UINT64 id,
  void **pctx
)
{
  return fwp_get_id_common(engine_handle, FWP_KIND_PCTX, id, pctx);
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextCreateEnumHandle0(
  HANDLE engine_handle,
  const void *enum_template,
  PHANDLE enum_handle
)
{
  (void)enum_template;
  return fwp_enum_create_common(
    engine_handle, FWP_KIND_PCTX, nullptr, enum_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextEnum0(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextEnum1(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextEnum2(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextEnum3(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextDestroyEnumHandle0(
  HANDLE engine_handle,
  HANDLE enum_handle
)
{
  return fwp_enum_destroy_common(engine_handle, enum_handle);
}

__declspec(dllexport) DWORD WINAPI FwpmSessionCreateEnumHandle0(
  HANDLE engine_handle,
  const void *enum_template,
  PHANDLE enum_handle
)
{
  (void)enum_template;
  return fwp_enum_create_common(
    engine_handle, FWP_KIND_EMPTY, nullptr, enum_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmSessionEnum0(
  HANDLE engine_handle,
  HANDLE enum_handle,
  UINT32 num_requested,
  void ***entries,
  UINT32 *num_returned
)
{
  return fwp_enum_next_common(
    engine_handle, enum_handle, num_requested, entries, num_returned
  );
}

__declspec(dllexport) DWORD WINAPI FwpmSessionDestroyEnumHandle0(
  HANDLE engine_handle,
  HANDLE enum_handle
)
{
  return fwp_enum_destroy_common(engine_handle, enum_handle);
}

static DWORD fwp_net_event_subscribe_common(
  HANDLE engine_handle,
  const void *sub,
  void *callback,
  void *context,
  HANDLE *events_handle
)
{
  (void)sub;
  (void)context;
  if (!engine_handle || !callback || !events_handle) {
    return FWP_E_NULL_POINTER;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  LONG id = InterlockedIncrement(&g_sub_seq);
  *events_handle = (HANDLE)(ULONG_PTR)(FWP_SUB_TAG | ((ULONG)id & 0xFFFFu));
  return 0;
}

__declspec(dllexport) DWORD WINAPI FwpmNetEventSubscribe0(
  HANDLE engine_handle,
  const void *sub,
  void *callback,
  void *context,
  HANDLE *events_handle
)
{
  return fwp_net_event_subscribe_common(
    engine_handle, sub, callback, context, events_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmNetEventSubscribe1(
  HANDLE engine_handle,
  const void *sub,
  void *callback,
  void *context,
  HANDLE *events_handle
)
{
  return fwp_net_event_subscribe_common(
    engine_handle, sub, callback, context, events_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmNetEventSubscribe2(
  HANDLE engine_handle,
  const void *sub,
  void *callback,
  void *context,
  HANDLE *events_handle
)
{
  return fwp_net_event_subscribe_common(
    engine_handle, sub, callback, context, events_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmNetEventSubscribe3(
  HANDLE engine_handle,
  const void *sub,
  void *callback,
  void *context,
  HANDLE *events_handle
)
{
  return fwp_net_event_subscribe_common(
    engine_handle, sub, callback, context, events_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmNetEventSubscribe4(
  HANDLE engine_handle,
  const void *sub,
  void *callback,
  void *context,
  HANDLE *events_handle
)
{
  return fwp_net_event_subscribe_common(
    engine_handle, sub, callback, context, events_handle
  );
}

__declspec(dllexport) DWORD WINAPI FwpmNetEventUnsubscribe0(
  HANDLE engine_handle,
  HANDLE events_handle
)
{
  (void)events_handle;
  if (!engine_handle) {
    return FWP_E_NULL_POINTER;
  }
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  return 0;
}

__declspec(dllexport) DWORD WINAPI IkeextSaGetById1(
  HANDLE engine_handle,
  UINT64 id,
  const FWP_GUID *sa_lookup_context,
  void **sa
)
{
  (void)id;
  (void)sa_lookup_context;

  if (!engine_handle || !sa) {
    return FWP_E_NULL_POINTER;
  }
  *sa = nullptr;
  HANDLE dev = nullptr;
  if (!fwp_get_device(engine_handle, &dev)) {
    return FWP_E_SESSION_ABORTED;
  }
  return FWP_E_NOT_FOUND;
}

__declspec(dllexport) INT WINAPI WSASetSocketSecurity(
  ULONG_PTR sock,
  const void *security_settings,
  ULONG security_settings_len,
  PVOID overlapped,
  PVOID completion
)
{
  (void)overlapped;
  (void)completion;

  if (sock == (ULONG_PTR)-1) {
    SetLastError(10038u);
    return -1;
  }
  if (security_settings && security_settings_len < 8u) {
    SetLastError(10022u);
    return -1;
  }

  DWORD proto = 0;
  DWORD flags = 0;
  if (security_settings) {
    proto = ((const DWORD *)security_settings)[0];
    flags = ((const DWORD *)security_settings)[1];
  }

  AcquireSRWLockExclusive(&g_fwp_lock);
  DWORD slot = FWP_MAX_SOCKS;
  for (DWORD i = 0; i < FWP_MAX_SOCKS; i++) {
    if (g_sock_sec[i].InUse && g_sock_sec[i].Socket == sock) {
      slot = i;
      break;
    }
    if (!g_sock_sec[i].InUse && slot == FWP_MAX_SOCKS) {
      slot = i;
    }
  }
  if (slot < FWP_MAX_SOCKS) {
    g_sock_sec[slot].InUse = TRUE;
    g_sock_sec[slot].Socket = sock;
    g_sock_sec[slot].Protocol = proto;
    g_sock_sec[slot].Flags = flags;
  }
  ReleaseSRWLockExclusive(&g_fwp_lock);
  return 0;
}

__declspec(dllexport) INT WINAPI WSAQuerySocketSecurity(
  ULONG_PTR sock,
  const void *query_template,
  ULONG query_template_len,
  void *security_info,
  ULONG *security_info_len,
  PVOID overlapped,
  PVOID completion
)
{
  (void)query_template;
  (void)query_template_len;
  (void)overlapped;
  (void)completion;

  if (sock == (ULONG_PTR)-1) {
    SetLastError(10038u);
    return -1;
  }
  if (!security_info_len) {
    SetLastError(10022u);
    return -1;
  }
  if (!security_info || *security_info_len < 16u) {
    *security_info_len = 16u;
    SetLastError(10014u);
    return -1;
  }

  DWORD proto = 0;
  DWORD flags = 0;
  AcquireSRWLockShared(&g_fwp_lock);
  for (DWORD i = 0; i < FWP_MAX_SOCKS; i++) {
    if (g_sock_sec[i].InUse && g_sock_sec[i].Socket == sock) {
      proto = g_sock_sec[i].Protocol;
      flags = g_sock_sec[i].Flags;
      break;
    }
  }
  ReleaseSRWLockShared(&g_fwp_lock);

  memset(security_info, 0, *security_info_len);
  ((DWORD *)security_info)[0] = proto;
  ((DWORD *)security_info)[1] = flags;
  *security_info_len = 16u;
  return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, PVOID reserved)
{
  (void)reserved;
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
