#include "bfe_private.h"

WINBASEAPI BOOL WINAPI ConvertStringSecurityDescriptorToSecurityDescriptorW(
  LPCWSTR text,
  DWORD revision,
  PSECURITY_DESCRIPTOR *sd,
  PULONG size
);

typedef struct BFE_ENGINE_CTX {
  HANDLE Device;
  HANDLE Event;
  LONG Refs;
} BFE_ENGINE_CTX;

typedef struct BFE_ENUM_CTX {
  BFE_ENGINE_CTX *Engine;
  ULONG EnumId;
  ULONG Kind;
} BFE_ENUM_CTX;

static LONG g_bfe_event_seq;

static void *WINAPI bfe_alloc(size_t size)
{
  return HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
}

static void WINAPI bfe_free(void *p)
{
  if (p) {
    HeapFree(GetProcessHeap(), 0, p);
  }
}

static SIZE_T bfe_align8(SIZE_T n)
{
  return (n + 7u) & ~(SIZE_T)7u;
}

static DWORD ntstatus_to_fwp(NTSTATUS st, ULONG kind)
{
  if (NT_SUCCESS(st)) {
    return 0;
  }
  if ((ULONG)st == 0xC0220022u) {
    return FWP_E_INVALID_PARAMETER;
  }
  if (((ULONG)st & 0xFFFF0000u) == 0xC0220000u) {
    return 0x80320000u | ((ULONG)st & 0xFFFFu);
  }
  if (st == STATUS_OBJECT_NAME_COLLISION) {
    return FWP_E_ALREADY_EXISTS;
  }
  if (st == STATUS_NOT_FOUND || st == STATUS_OBJECT_NAME_NOT_FOUND) {
    switch (kind) {
      case FWP_KIND_PROVIDER:
        return FWP_E_PROVIDER_NOT_FOUND;
      case FWP_KIND_SUBLAYER:
        return FWP_E_SUBLAYER_NOT_FOUND;
      case FWP_KIND_CALLOUT:
        return FWP_E_CALLOUT_NOT_FOUND;
      case FWP_KIND_FILTER:
        return FWP_E_FILTER_NOT_FOUND;
      case FWP_KIND_PCTX:
        return FWP_E_PROVIDER_CONTEXT_NOT_FOUND;
      case FWP_KIND_LAYER:
        return FWP_E_LAYER_NOT_FOUND;
      default:
        return FWP_E_NOT_FOUND;
    }
  }
  if (st == STATUS_INVALID_HANDLE) {
    return FWP_E_INVALID_ENUMERATOR;
  }
  if (st == STATUS_INSUFFICIENT_RESOURCES || st == STATUS_NO_MEMORY) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  return FWP_E_INVALID_PARAMETER;
}

static NTSTATUS open_wfp_device(HANDLE *out)
{
  static const WCHAR k_dev[] = L"\\Device\\WfpAle";
  UNICODE_STRING name = {
    sizeof(k_dev) - sizeof(WCHAR),
    sizeof(k_dev),
    (PWSTR)k_dev,
  };
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
  IO_STATUS_BLOCK io = {};
  return NtCreateFile(
    out,
    GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
    &oa,
    &io,
    nullptr,
    0,
    FILE_SHARE_READ | FILE_SHARE_WRITE,
    FILE_OPEN,
    FILE_SYNCHRONOUS_IO_NONALERT,
    nullptr,
    0
  );
}

static NTSTATUS wfp_ioctl(
  HANDLE dev,
  ULONG code,
  const void *in_buf,
  ULONG in_len,
  void *out_buf,
  ULONG out_len,
  ULONG *info_out
)
{
  IO_STATUS_BLOCK io = {};
  NTSTATUS st = NtDeviceIoControlFile(
    dev,
    nullptr,
    nullptr,
    nullptr,
    &io,
    code,
    (PVOID)in_buf,
    in_len,
    out_buf,
    out_len
  );
  if (info_out) {
    *info_out = (ULONG)io.Information;
  }
  return st;
}

static void engine_release(BFE_ENGINE_CTX *ctx)
{
  if (!ctx) {
    return;
  }
  if (InterlockedDecrement(&ctx->Refs) == 0) {
    if (ctx->Event) {
      CloseHandle(ctx->Event);
    }
    if (ctx->Device) {
      NtClose(ctx->Device);
    }
    bfe_free(ctx);
  }
}

static void enum_destroy_ctx(BFE_ENUM_CTX *ectx)
{
  if (!ectx) {
    return;
  }
  if (ectx->Engine && ectx->Engine->Device) {
    wfp_ioctl(
      ectx->Engine->Device, IOCTL_FWP_ENUM_DESTROY, &ectx->EnumId,
      sizeof(ectx->EnumId), nullptr, 0, nullptr
    );
  }
  engine_release(ectx->Engine);
  bfe_free(ectx);
}

static void __RPC_API bfe_engine_rundown(void *context)
{
  engine_release((BFE_ENGINE_CTX *)context);
}

static void __RPC_API bfe_enum_rundown(void *context)
{
  enum_destroy_ctx((BFE_ENUM_CTX *)context);
}

static UINT64 extract_value64(const FWP_VALUE0_U *v)
{
  if (!v) {
    return 0;
  }
  if ((v->type == 4u || v->type == 8u) && v->value) {
    return *(const UINT64 *)v->value;
  }
  return (UINT64)v->value;
}

static void fill_value_rpc(FWP_VALUE0_U *dst, ULONG type, UINT64 val)
{
  dst->type = type;
  dst->value = 0;
  if (type == 4u || type == 8u) {
    UINT64 *p = bfe_alloc(sizeof(UINT64));
    if (p) {
      *p = val;
      dst->value = (ULONG_PTR)p;
    }
    else {
      dst->type = 0;
    }
  }
  else if (type <= 7u) {
    dst->value = (ULONG_PTR)val;
  }
  else {
    dst->type = 0;
  }
}

static SIZE_T wstr_bytes_clamped(PCWSTR s)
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

static BYTE *pack_wire_obj(ULONG kind, const void *obj, ULONG *out_len)
{
  const FWPM_DISPLAY_DATA0_U *dd = nullptr;
  const FWP_GUID *pkey = nullptr;
  const FWP_BYTE_BLOB_U *pdata = nullptr;
  PCWSTR svc = nullptr;
  ULONG cond_cnt = 0;
  const FWPM_FILTER_CONDITION0_U *conds = nullptr;

  FWP_WIRE_OBJ hdr = {};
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
    hdr.WeightVal = extract_value64(&o->weight);
    hdr.ActionType = o->action.type;
    hdr.ActionFilterType = o->action.filterType;
    hdr.ProviderContextKey = o->providerContextKey;
    cond_cnt = o->numFilterConditions > 64u ? 64u : o->numFilterConditions;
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

  SIZE_T name_sz = dd ? wstr_bytes_clamped(dd->name) : 0;
  SIZE_T desc_sz = dd ? wstr_bytes_clamped(dd->description) : 0;
  SIZE_T svc_sz = wstr_bytes_clamped(svc);
  SIZE_T data_sz =
    (pdata && pdata->data && pdata->size <= 0x10000u) ? pdata->size : 0;
  SIZE_T cond_sz = (cond_cnt && conds) ? cond_cnt * sizeof(FWP_WIRE_COND) : 0;

  SIZE_T total = bfe_align8(sizeof(FWP_WIRE_OBJ)) + bfe_align8(name_sz) +
                 bfe_align8(desc_sz) + bfe_align8(svc_sz) +
                 bfe_align8(data_sz) + bfe_align8(cond_sz);
  BYTE *buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
  if (!buf) {
    return nullptr;
  }

  hdr.TotalSize = (ULONG)total;
  SIZE_T pos = bfe_align8(sizeof(FWP_WIRE_OBJ));
  if (name_sz) {
    hdr.NameOff = (ULONG)pos;
    hdr.NameBytes = (ULONG)name_sz;
    memcpy(buf + pos, dd->name, name_sz - sizeof(WCHAR));
    pos += bfe_align8(name_sz);
  }
  if (desc_sz) {
    hdr.DescOff = (ULONG)pos;
    hdr.DescBytes = (ULONG)desc_sz;
    memcpy(buf + pos, dd->description, desc_sz - sizeof(WCHAR));
    pos += bfe_align8(desc_sz);
  }
  if (svc_sz) {
    hdr.SvcOff = (ULONG)pos;
    hdr.SvcBytes = (ULONG)svc_sz;
    memcpy(buf + pos, svc, svc_sz - sizeof(WCHAR));
    pos += bfe_align8(svc_sz);
  }
  if (data_sz) {
    hdr.DataOff = (ULONG)pos;
    hdr.DataBytes = (ULONG)data_sz;
    memcpy(buf + pos, pdata->data, data_sz);
    pos += bfe_align8(data_sz);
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
      wc[i].Value = extract_value64(&conds[i].conditionValue);
    }
  }
  memcpy(buf, &hdr, sizeof(hdr));
  *out_len = (ULONG)total;
  return buf;
}

static void *dup_bytes_rpc(const void *src, SIZE_T bytes)
{
  if (!src || !bytes) {
    return nullptr;
  }
  void *p = bfe_alloc(bytes);
  if (p) {
    memcpy(p, src, bytes);
  }
  return p;
}

static PWSTR dup_wire_wstr_rpc(
  const BYTE *base,
  ULONG total,
  ULONG off,
  ULONG bytes
)
{
  if (!bytes || off + bytes > total) {
    return nullptr;
  }
  SIZE_T chars = bytes / sizeof(WCHAR);
  PWSTR out = bfe_alloc((chars + 1u) * sizeof(WCHAR));
  if (!out) {
    return nullptr;
  }
  memcpy(out, base + off, chars * sizeof(WCHAR));
  out[chars] = 0;
  return out;
}

static SIZE_T struct_size_for_kind(ULONG kind)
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

static void *unpack_wire_obj_rpc(const FWP_WIRE_OBJ *w)
{
  SIZE_T sz = struct_size_for_kind(w->Kind);
  if (!sz) {
    return nullptr;
  }
  BYTE *dst = bfe_alloc(sz);
  if (!dst) {
    return nullptr;
  }
  memset(dst, 0, sz);

  const BYTE *src = (const BYTE *)w;
  PWSTR name = dup_wire_wstr_rpc(src, w->TotalSize, w->NameOff, w->NameBytes);
  PWSTR desc = dup_wire_wstr_rpc(src, w->TotalSize, w->DescOff, w->DescBytes);
  PWSTR svc = dup_wire_wstr_rpc(src, w->TotalSize, w->SvcOff, w->SvcBytes);
  FWP_GUID *pkey = w->HasProviderKey
    ? (FWP_GUID *)dup_bytes_rpc(&w->ProviderKey, sizeof(FWP_GUID))
    : nullptr;
  BYTE *data =
    (w->DataBytes && w->DataOff + w->DataBytes <= w->TotalSize)
      ? (BYTE *)dup_bytes_rpc(src + w->DataOff, w->DataBytes)
      : nullptr;

  if (w->Kind == FWP_KIND_PROVIDER) {
    FWPM_PROVIDER0_U *o = (FWPM_PROVIDER0_U *)dst;
    o->providerKey = w->Key;
    o->displayData.name = name;
    o->displayData.description = desc;
    o->flags = w->Flags;
    o->providerData.size = data ? w->DataBytes : 0;
    o->providerData.data = data;
    o->serviceName = svc;
    bfe_free(pkey);
  }
  else if (w->Kind == FWP_KIND_SUBLAYER) {
    FWPM_SUBLAYER0_U *o = (FWPM_SUBLAYER0_U *)dst;
    o->subLayerKey = w->Key;
    o->displayData.name = name;
    o->displayData.description = desc;
    o->flags = w->Flags;
    o->providerKey = pkey;
    o->providerData.size = data ? w->DataBytes : 0;
    o->providerData.data = data;
    o->weight = w->SubLayerWeight;
    bfe_free(svc);
  }
  else if (w->Kind == FWP_KIND_CALLOUT) {
    FWPM_CALLOUT0_U *o = (FWPM_CALLOUT0_U *)dst;
    o->calloutKey = w->Key;
    o->displayData.name = name;
    o->displayData.description = desc;
    o->flags = w->Flags;
    o->providerKey = pkey;
    o->providerData.size = data ? w->DataBytes : 0;
    o->providerData.data = data;
    o->applicableLayer = w->LayerKey;
    o->calloutId = (UINT32)w->Id;
    bfe_free(svc);
  }
  else if (w->Kind == FWP_KIND_FILTER) {
    FWPM_FILTER0_U *o = (FWPM_FILTER0_U *)dst;
    o->filterKey = w->Key;
    o->displayData.name = name;
    o->displayData.description = desc;
    o->flags = w->Flags;
    o->providerKey = pkey;
    o->providerData.size = data ? w->DataBytes : 0;
    o->providerData.data = data;
    o->layerKey = w->LayerKey;
    o->subLayerKey = w->SubLayerKey;
    fill_value_rpc(&o->weight, w->WeightType, w->WeightVal);
    fill_value_rpc(&o->effectiveWeight, w->WeightType, w->WeightVal);
    o->action.type = w->ActionType;
    o->action.filterType = w->ActionFilterType;
    o->providerContextKey = w->ProviderContextKey;
    o->filterId = w->Id;
    if (w->NumConditions &&
        w->CondOff + w->NumConditions * sizeof(FWP_WIRE_COND) <= w->TotalSize) {
      FWPM_FILTER_CONDITION0_U *conds =
        bfe_alloc(w->NumConditions * sizeof(*conds));
      if (conds) {
        const FWP_WIRE_COND *wc = (const FWP_WIRE_COND *)(src + w->CondOff);
        for (ULONG i = 0; i < w->NumConditions; i++) {
          conds[i].fieldKey = wc[i].FieldKey;
          conds[i].matchType = wc[i].MatchType;
          fill_value_rpc(
            &conds[i].conditionValue, wc[i].ValueType, wc[i].Value
          );
        }
        o->numFilterConditions = w->NumConditions;
        o->filterCondition = conds;
      }
    }
    bfe_free(svc);
  }
  else if (w->Kind == FWP_KIND_PCTX) {
    FWPM_PROVIDER_CONTEXT0_U *o = (FWPM_PROVIDER_CONTEXT0_U *)dst;
    o->providerContextKey = w->Key;
    o->displayData.name = name;
    o->displayData.description = desc;
    o->flags = w->Flags;
    o->providerKey = pkey;
    o->providerData.size = data ? w->DataBytes : 0;
    o->providerData.data = data;
    o->type = w->PctxType <= 9u ? w->PctxType : 9u;
    o->providerContextId = w->Id;
    bfe_free(svc);
  }
  else if (w->Kind == FWP_KIND_LAYER) {
    FWPM_LAYER0_U *o = (FWPM_LAYER0_U *)dst;
    o->layerKey = w->Key;
    o->displayData.name = name;
    o->displayData.description = desc;
    o->flags = w->Flags;
    o->numFields = 0;
    o->field = bfe_alloc(1);
    o->defaultSubLayerKey = w->SubLayerKey;
    o->layerId = (UINT16)w->Id;
    bfe_free(pkey);
    bfe_free(data);
    bfe_free(svc);
  }
  return dst;
}

static DWORD fwp_add_common(
  void *engine_ctx,
  ULONG kind,
  const void *obj,
  UINT64 *id_out
)
{
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  if (!obj) {
    return FWP_E_NULL_POINTER;
  }
  ULONG len = 0;
  BYTE *wire = pack_wire_obj(kind, obj, &len);
  if (!wire) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  FWP_WIRE_ADD_OUT out = {};
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_ADD, wire, len, &out, sizeof(out), nullptr
  );
  bfe_free(wire);
  if (!NT_SUCCESS(st)) {
    return ntstatus_to_fwp(st, kind);
  }
  if (id_out) {
    *id_out = out.Id;
  }
  return 0;
}

static DWORD fwp_delete_by_key_common(
  void *engine_ctx,
  ULONG kind,
  const FWP_GUID *key
)
{
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  if (!key) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_KEY_REQ req = { kind, 0, *key };
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_DELETE_BY_KEY, &req, sizeof(req), nullptr, 0, nullptr
  );
  return ntstatus_to_fwp(st, kind);
}

static DWORD fwp_delete_by_id_common(
  void *engine_ctx,
  ULONG kind,
  UINT64 id
)
{
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  FWP_WIRE_ID_REQ req = { kind, 0, id };
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_DELETE_BY_ID, &req, sizeof(req), nullptr, 0, nullptr
  );
  return ntstatus_to_fwp(st, kind);
}

static DWORD fwp_get_common(
  void *engine_ctx,
  ULONG kind,
  ULONG ioctl,
  const void *req,
  ULONG req_len,
  void **out_obj
)
{
  if (out_obj) {
    *out_obj = nullptr;
  }
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  if (!out_obj) {
    return FWP_E_NULL_POINTER;
  }

  ULONG buf_sz = 16384u;
  BYTE *buf = bfe_alloc(buf_sz);
  if (!buf) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  ULONG got = 0;
  NTSTATUS st = wfp_ioctl(
    ctx->Device, ioctl, req, req_len, buf, buf_sz, &got
  );
  if (st == STATUS_BUFFER_TOO_SMALL && got >= sizeof(FWP_WIRE_OBJ)) {
    bfe_free(buf);
    buf_sz = got + 256u;
    buf = bfe_alloc(buf_sz);
    if (!buf) {
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    st = wfp_ioctl(ctx->Device, ioctl, req, req_len, buf, buf_sz, &got);
  }
  if (!NT_SUCCESS(st)) {
    bfe_free(buf);
    return ntstatus_to_fwp(st, kind);
  }
  if (got < sizeof(FWP_WIRE_OBJ)) {
    bfe_free(buf);
    return FWP_E_NOT_FOUND;
  }

  void *obj = unpack_wire_obj_rpc((const FWP_WIRE_OBJ *)buf);
  bfe_free(buf);
  if (!obj) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  *out_obj = obj;
  return 0;
}

static DWORD fwp_enum_create_common(
  void *engine_ctx,
  ULONG kind,
  const FWP_GUID *layer_key,
  void **enum_out
)
{
  if (enum_out) {
    *enum_out = nullptr;
  }
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  if (!enum_out) {
    return FWP_E_NULL_POINTER;
  }

  FWP_WIRE_ENUM_CREATE_REQ req = {};
  req.Kind = kind;
  if (layer_key) {
    static const FWP_GUID k_zero = {};
    if (memcmp(layer_key, &k_zero, sizeof(k_zero)) != 0) {
      req.Flags = 1u;
      req.LayerKey = *layer_key;
    }
  }
  ULONG enum_id = 0;
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_ENUM_CREATE, &req, sizeof(req), &enum_id,
    sizeof(enum_id), nullptr
  );
  if (!NT_SUCCESS(st)) {
    return ntstatus_to_fwp(st, kind);
  }

  BFE_ENUM_CTX *ectx = bfe_alloc(sizeof(*ectx));
  if (!ectx) {
    wfp_ioctl(
      ctx->Device, IOCTL_FWP_ENUM_DESTROY, &enum_id, sizeof(enum_id), nullptr,
      0, nullptr
    );
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  InterlockedIncrement(&ctx->Refs);
  ectx->Engine = ctx;
  ectx->EnumId = enum_id;
  ectx->Kind = kind;
  *enum_out = ectx;
  return 0;
}

static DWORD fwp_enum_next_common(
  void *engine_ctx,
  void *enum_ctx,
  ULONG requested,
  void ***entries_out,
  ULONG *count_out
)
{
  if (entries_out) {
    *entries_out = nullptr;
  }
  if (count_out) {
    *count_out = 0;
  }
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  BFE_ENUM_CTX *ectx = (BFE_ENUM_CTX *)enum_ctx;
  if (!ctx || !ectx || !ctx->Device) {
    return FWP_E_INVALID_ENUMERATOR;
  }
  if (!entries_out || !count_out) {
    return FWP_E_NULL_POINTER;
  }

  FWP_WIRE_ENUM_NEXT_REQ req = { ectx->EnumId, requested };
  ULONG buf_sz = 65536u;
  BYTE *buf = bfe_alloc(buf_sz);
  if (!buf) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  ULONG got = 0;
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_ENUM_NEXT, &req, sizeof(req), buf, buf_sz, &got
  );
  if (st == STATUS_BUFFER_TOO_SMALL && got >= sizeof(FWP_WIRE_ENUM_NEXT_HDR)) {
    bfe_free(buf);
    buf_sz = got + 1024u;
    buf = bfe_alloc(buf_sz);
    if (!buf) {
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    st = wfp_ioctl(
      ctx->Device, IOCTL_FWP_ENUM_NEXT, &req, sizeof(req), buf, buf_sz, &got
    );
  }
  if (!NT_SUCCESS(st)) {
    bfe_free(buf);
    return ntstatus_to_fwp(st, ectx->Kind);
  }
  if (got < sizeof(FWP_WIRE_ENUM_NEXT_HDR)) {
    bfe_free(buf);
    return 0;
  }

  const FWP_WIRE_ENUM_NEXT_HDR *hdr = (const FWP_WIRE_ENUM_NEXT_HDR *)buf;
  if (!hdr->Count) {
    bfe_free(buf);
    return 0;
  }

  void **arr = bfe_alloc(hdr->Count * sizeof(void *));
  if (!arr) {
    bfe_free(buf);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  memset(arr, 0, hdr->Count * sizeof(void *));

  SIZE_T pos = sizeof(FWP_WIRE_ENUM_NEXT_HDR);
  ULONG out_n = 0;
  for (ULONG i = 0; i < hdr->Count && pos + sizeof(FWP_WIRE_OBJ) <= got; i++) {
    const FWP_WIRE_OBJ *w = (const FWP_WIRE_OBJ *)(buf + pos);
    if (w->TotalSize < sizeof(FWP_WIRE_OBJ) || pos + w->TotalSize > got) {
      break;
    }
    void *item = unpack_wire_obj_rpc(w);
    if (!item) {
      break;
    }
    arr[out_n++] = item;
    pos += bfe_align8(w->TotalSize);
  }
  bfe_free(buf);

  *entries_out = arr;
  *count_out = out_n;
  return 0;
}

static DWORD fwp_enum_destroy_common(void *engine_ctx, void **enum_inout)
{
  (void)engine_ctx;
  if (!enum_inout || !*enum_inout) {
    return 0;
  }
  enum_destroy_ctx((BFE_ENUM_CTX *)*enum_inout);
  *enum_inout = nullptr;
  return 0;
}

/* Opnum 2: RpcFwpmEngineOpen0 */
static ULONG WINAPI bfe_op2_engine_open(
  handle_t h,
  const void *session,
  const void *authz,
  void **engine_out,
  WCHAR **event_name_out,
  ULONG_PTR *flags_out
)
{
  (void)h;
  (void)session;
  (void)authz;
  if (engine_out) {
    *engine_out = nullptr;
  }
  if (event_name_out) {
    *event_name_out = nullptr;
  }
  if (flags_out) {
    *flags_out = 0;
  }

  HANDLE dev = nullptr;
  NTSTATUS st = open_wfp_device(&dev);
  if (!NT_SUCCESS(st)) {
    return ERROR_SERVICE_NOT_ACTIVE;
  }

  LONG seq = InterlockedIncrement(&g_bfe_event_seq);
  WCHAR ev_name[96];
  _snwprintf(
    ev_name, RTL_NUMBER_OF(ev_name) - 1, L"Global\\BFE_Session_%lu_%ld",
    (unsigned long)GetCurrentProcessId(), seq
  );
  ev_name[RTL_NUMBER_OF(ev_name) - 1] = 0;

  PSECURITY_DESCRIPTOR sd = nullptr;
  SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, FALSE };
  if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:(A;;0x100000;;;WD)(A;;0x100000;;;AC)(A;;GA;;;SY)(A;;GA;;;LS)",
        1, &sd, nullptr
      )) {
    sa.lpSecurityDescriptor = sd;
  }
  HANDLE ev = CreateEventW(&sa, TRUE, FALSE, ev_name);
  if (sd) {
    LocalFree(sd);
  }
  if (!ev) {
    NtClose(dev);
    return GetLastError();
  }

  BFE_ENGINE_CTX *ctx = bfe_alloc(sizeof(*ctx));
  if (!ctx) {
    CloseHandle(ev);
    NtClose(dev);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  ctx->Device = dev;
  ctx->Event = ev;
  ctx->Refs = 1;

  SIZE_T nbytes = (wcslen(ev_name) + 1u) * sizeof(WCHAR);
  WCHAR *rpc_name = bfe_alloc(nbytes);
  if (!rpc_name) {
    engine_release(ctx);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  memcpy(rpc_name, ev_name, nbytes);

  *engine_out = ctx;
  *event_name_out = rpc_name;
  *flags_out = 0;
  return 0;
}

/* Opnum 3: RpcFwpmEngineClose0 */
static ULONG WINAPI bfe_op3_engine_close(handle_t h, void **engine_inout)
{
  (void)h;
  if (engine_inout && *engine_inout) {
    engine_release((BFE_ENGINE_CTX *)*engine_inout);
    *engine_inout = nullptr;
  }
  return 0;
}

/* Opnum 4: RpcFwpmEngineGetOption0 */
static ULONG WINAPI bfe_op4_engine_get_opt(
  handle_t h,
  void *engine_ctx,
  USHORT option,
  FWP_VALUE0_U **val_out
)
{
  (void)h;
  if (val_out) {
    *val_out = nullptr;
  }
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  if (!val_out) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_OPT_REQ req = {};
  req.IsSet = 0;
  req.Option = option;
  FWP_WIRE_OPT_REQ rep = {};
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_ENGINE_OPT, &req, sizeof(req), &rep, sizeof(rep),
    nullptr
  );
  if (!NT_SUCCESS(st)) {
    return ntstatus_to_fwp(st, FWP_KIND_EMPTY);
  }
  FWP_VALUE0_U *v = bfe_alloc(sizeof(*v));
  if (!v) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  fill_value_rpc(v, rep.Type, rep.Value);
  *val_out = v;
  return 0;
}

/* Opnums 5, 6: RpcFwpmEngineSetOption0 / 1 */
static ULONG WINAPI bfe_op5_engine_set_opt(
  handle_t h,
  void *engine_ctx,
  USHORT option,
  const FWP_VALUE0_U *val
)
{
  (void)h;
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  if (!val) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_OPT_REQ req = {};
  req.IsSet = 1;
  req.Option = option;
  req.Type = val->type;
  req.Value = extract_value64(val);
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_ENGINE_OPT, &req, sizeof(req), nullptr, 0, nullptr
  );
  return ntstatus_to_fwp(st, FWP_KIND_EMPTY);
}

/* Opnums 9..11: Session enum */
static ULONG WINAPI bfe_op9_sess_enum_create(
  handle_t h,
  void *engine_ctx,
  const void *tmpl,
  void **enum_out
)
{
  (void)h;
  (void)tmpl;
  return fwp_enum_create_common(engine_ctx, FWP_KIND_EMPTY, nullptr, enum_out);
}

static ULONG WINAPI bfe_op10_enum_next(
  handle_t h,
  void *engine_ctx,
  void *enum_ctx,
  ULONG requested,
  void ***entries_out,
  ULONG *count_out
)
{
  (void)h;
  return fwp_enum_next_common(
    engine_ctx, enum_ctx, requested, entries_out, count_out
  );
}

static ULONG WINAPI bfe_op11_enum_destroy(
  handle_t h,
  void *engine_ctx,
  void **enum_inout
)
{
  (void)h;
  return fwp_enum_destroy_common(engine_ctx, enum_inout);
}

/* Opnums 12..14: Transactions */
static ULONG WINAPI bfe_op12_txn_begin(
  handle_t h,
  void *engine_ctx,
  ULONG flags
)
{
  (void)h;
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_TXN_BEGIN, &flags, sizeof(flags), nullptr, 0, nullptr
  );
  return ntstatus_to_fwp(st, FWP_KIND_EMPTY);
}

static ULONG WINAPI bfe_op13_txn_commit(handle_t h, void *engine_ctx)
{
  (void)h;
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_TXN_COMMIT, nullptr, 0, nullptr, 0, nullptr
  );
  return ntstatus_to_fwp(st, FWP_KIND_EMPTY);
}

static ULONG WINAPI bfe_op14_txn_abort(handle_t h, void *engine_ctx)
{
  (void)h;
  BFE_ENGINE_CTX *ctx = (BFE_ENGINE_CTX *)engine_ctx;
  if (!ctx || !ctx->Device) {
    return FWP_E_INVALID_PARAMETER;
  }
  NTSTATUS st = wfp_ioctl(
    ctx->Device, IOCTL_FWP_TXN_ABORT, nullptr, 0, nullptr, 0, nullptr
  );
  return ntstatus_to_fwp(st, FWP_KIND_EMPTY);
}

/* Opnums 15..20: Providers */
static ULONG WINAPI bfe_op15_prov_add(
  handle_t h,
  void *engine_ctx,
  const FWPM_PROVIDER0_U *prov,
  const void *sd
)
{
  (void)h;
  (void)sd;
  return fwp_add_common(engine_ctx, FWP_KIND_PROVIDER, prov, nullptr);
}

static ULONG WINAPI bfe_op16_prov_del(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key
)
{
  (void)h;
  return fwp_delete_by_key_common(engine_ctx, FWP_KIND_PROVIDER, key);
}

static ULONG WINAPI bfe_op17_prov_get(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key,
  void **out_obj
)
{
  (void)h;
  if (!key) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_KEY_REQ req = { FWP_KIND_PROVIDER, 0, *key };
  return fwp_get_common(
    engine_ctx, FWP_KIND_PROVIDER, IOCTL_FWP_GET_BY_KEY, &req, sizeof(req),
    out_obj
  );
}

static ULONG WINAPI bfe_op18_prov_enum_create(
  handle_t h,
  void *engine_ctx,
  const void *tmpl,
  void **enum_out
)
{
  (void)h;
  (void)tmpl;
  return fwp_enum_create_common(
    engine_ctx, FWP_KIND_PROVIDER, nullptr, enum_out
  );
}

/* Opnums 26..33: Provider Contexts */
static ULONG WINAPI bfe_op26_pctx_add(
  handle_t h,
  void *engine_ctx,
  const FWPM_PROVIDER_CONTEXT0_U *pctx,
  const void *sd,
  UINT64 *id_out
)
{
  (void)h;
  (void)sd;
  return fwp_add_common(engine_ctx, FWP_KIND_PCTX, pctx, id_out);
}

static ULONG WINAPI bfe_op27_pctx_del_id(
  handle_t h,
  void *engine_ctx,
  UINT64 id
)
{
  (void)h;
  return fwp_delete_by_id_common(engine_ctx, FWP_KIND_PCTX, id);
}

static ULONG WINAPI bfe_op28_pctx_del_key(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key
)
{
  (void)h;
  return fwp_delete_by_key_common(engine_ctx, FWP_KIND_PCTX, key);
}

static ULONG WINAPI bfe_op29_pctx_get_id(
  handle_t h,
  void *engine_ctx,
  UINT64 id,
  void **out_obj
)
{
  (void)h;
  FWP_WIRE_ID_REQ req = { FWP_KIND_PCTX, 0, id };
  return fwp_get_common(
    engine_ctx, FWP_KIND_PCTX, IOCTL_FWP_GET_BY_ID, &req, sizeof(req), out_obj
  );
}

static ULONG WINAPI bfe_op30_pctx_get_key(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key,
  void **out_obj
)
{
  (void)h;
  if (!key) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_KEY_REQ req = { FWP_KIND_PCTX, 0, *key };
  return fwp_get_common(
    engine_ctx, FWP_KIND_PCTX, IOCTL_FWP_GET_BY_KEY, &req, sizeof(req), out_obj
  );
}

static ULONG WINAPI bfe_op31_pctx_enum_create(
  handle_t h,
  void *engine_ctx,
  const void *tmpl,
  void **enum_out
)
{
  (void)h;
  (void)tmpl;
  return fwp_enum_create_common(engine_ctx, FWP_KIND_PCTX, nullptr, enum_out);
}

/* Opnums 39..44: SubLayers */
static ULONG WINAPI bfe_op39_sublayer_add(
  handle_t h,
  void *engine_ctx,
  const FWPM_SUBLAYER0_U *sl,
  const void *sd
)
{
  (void)h;
  (void)sd;
  return fwp_add_common(engine_ctx, FWP_KIND_SUBLAYER, sl, nullptr);
}

static ULONG WINAPI bfe_op40_sublayer_del(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key
)
{
  (void)h;
  return fwp_delete_by_key_common(engine_ctx, FWP_KIND_SUBLAYER, key);
}

static ULONG WINAPI bfe_op41_sublayer_get(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key,
  void **out_obj
)
{
  (void)h;
  if (!key) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_KEY_REQ req = { FWP_KIND_SUBLAYER, 0, *key };
  return fwp_get_common(
    engine_ctx, FWP_KIND_SUBLAYER, IOCTL_FWP_GET_BY_KEY, &req, sizeof(req),
    out_obj
  );
}

static ULONG WINAPI bfe_op42_sublayer_enum_create(
  handle_t h,
  void *engine_ctx,
  const void *tmpl,
  void **enum_out
)
{
  (void)h;
  (void)tmpl;
  return fwp_enum_create_common(
    engine_ctx, FWP_KIND_SUBLAYER, nullptr, enum_out
  );
}

/* Opnums 50..54: Layers */
static ULONG WINAPI bfe_op50_layer_get_id(
  handle_t h,
  void *engine_ctx,
  UINT64 id,
  void **out_obj
)
{
  (void)h;
  FWP_WIRE_ID_REQ req = { FWP_KIND_LAYER, 0, id };
  return fwp_get_common(
    engine_ctx, FWP_KIND_LAYER, IOCTL_FWP_GET_BY_ID, &req, sizeof(req), out_obj
  );
}

static ULONG WINAPI bfe_op51_layer_get_key(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key,
  void **out_obj
)
{
  (void)h;
  if (!key) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_KEY_REQ req = { FWP_KIND_LAYER, 0, *key };
  return fwp_get_common(
    engine_ctx, FWP_KIND_LAYER, IOCTL_FWP_GET_BY_KEY, &req, sizeof(req), out_obj
  );
}

static ULONG WINAPI bfe_op52_layer_enum_create(
  handle_t h,
  void *engine_ctx,
  const void *tmpl,
  void **enum_out
)
{
  (void)h;
  (void)tmpl;
  return fwp_enum_create_common(engine_ctx, FWP_KIND_LAYER, nullptr, enum_out);
}

/* Opnums 57..64: Callouts */
static ULONG WINAPI bfe_op57_callout_add(
  handle_t h,
  void *engine_ctx,
  const FWPM_CALLOUT0_U *co,
  const void *sd,
  UINT32 *id_out
)
{
  (void)h;
  (void)sd;
  UINT64 id64 = 0;
  DWORD rc = fwp_add_common(engine_ctx, FWP_KIND_CALLOUT, co, &id64);
  if (!rc && id_out) {
    *id_out = (UINT32)id64;
  }
  return rc;
}

static ULONG WINAPI bfe_op58_callout_del_id(
  handle_t h,
  void *engine_ctx,
  UINT64 id
)
{
  (void)h;
  return fwp_delete_by_id_common(engine_ctx, FWP_KIND_CALLOUT, id);
}

static ULONG WINAPI bfe_op59_callout_del_key(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key
)
{
  (void)h;
  return fwp_delete_by_key_common(engine_ctx, FWP_KIND_CALLOUT, key);
}

static ULONG WINAPI bfe_op60_callout_get_id(
  handle_t h,
  void *engine_ctx,
  UINT64 id,
  void **out_obj
)
{
  (void)h;
  FWP_WIRE_ID_REQ req = { FWP_KIND_CALLOUT, 0, id };
  return fwp_get_common(
    engine_ctx, FWP_KIND_CALLOUT, IOCTL_FWP_GET_BY_ID, &req, sizeof(req),
    out_obj
  );
}

static ULONG WINAPI bfe_op61_callout_get_key(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key,
  void **out_obj
)
{
  (void)h;
  if (!key) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_KEY_REQ req = { FWP_KIND_CALLOUT, 0, *key };
  return fwp_get_common(
    engine_ctx, FWP_KIND_CALLOUT, IOCTL_FWP_GET_BY_KEY, &req, sizeof(req),
    out_obj
  );
}

static ULONG WINAPI bfe_op62_callout_enum_create(
  handle_t h,
  void *engine_ctx,
  const FWPM_CALLOUT_ENUM_TEMPLATE0_U *tmpl,
  void **enum_out
)
{
  (void)h;
  return fwp_enum_create_common(
    engine_ctx, FWP_KIND_CALLOUT, tmpl ? &tmpl->layerKey : nullptr, enum_out
  );
}

/* Opnums 70..78: Filters */
static ULONG WINAPI bfe_op70_filter_add(
  handle_t h,
  void *engine_ctx,
  const FWPM_FILTER0_U *flt,
  const void *sd,
  UINT64 *id_out
)
{
  (void)h;
  (void)sd;
  return fwp_add_common(engine_ctx, FWP_KIND_FILTER, flt, id_out);
}

static ULONG WINAPI bfe_op71_filter_del_id(
  handle_t h,
  void *engine_ctx,
  UINT64 id
)
{
  (void)h;
  return fwp_delete_by_id_common(engine_ctx, FWP_KIND_FILTER, id);
}

static ULONG WINAPI bfe_op72_filter_del_key(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key
)
{
  (void)h;
  return fwp_delete_by_key_common(engine_ctx, FWP_KIND_FILTER, key);
}

static ULONG WINAPI bfe_op73_filter_get_id(
  handle_t h,
  void *engine_ctx,
  UINT64 id,
  void **out_obj
)
{
  (void)h;
  FWP_WIRE_ID_REQ req = { FWP_KIND_FILTER, 0, id };
  return fwp_get_common(
    engine_ctx, FWP_KIND_FILTER, IOCTL_FWP_GET_BY_ID, &req, sizeof(req), out_obj
  );
}

static ULONG WINAPI bfe_op74_filter_get_key(
  handle_t h,
  void *engine_ctx,
  const FWP_GUID *key,
  void **out_obj
)
{
  (void)h;
  if (!key) {
    return FWP_E_NULL_POINTER;
  }
  FWP_WIRE_KEY_REQ req = { FWP_KIND_FILTER, 0, *key };
  return fwp_get_common(
    engine_ctx, FWP_KIND_FILTER, IOCTL_FWP_GET_BY_KEY, &req, sizeof(req),
    out_obj
  );
}

static ULONG WINAPI bfe_op75_filter_enum_create(
  handle_t h,
  void *engine_ctx,
  const FWPM_FILTER_ENUM_TEMPLATE0_U *tmpl,
  void **enum_out
)
{
  (void)h;
  return fwp_enum_create_common(
    engine_ctx, FWP_KIND_FILTER, tmpl ? &tmpl->layerKey : nullptr, enum_out
  );
}

static ULONG WINAPI bfe_stub_unimpl(void)
{
  return FWP_E_NOT_FOUND;
}

static const NDR_RUNDOWN g_bfe_rundowns[16] = {
  bfe_engine_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
  bfe_enum_rundown,
};

#define BFE_U ((SERVER_ROUTINE)(void *)bfe_stub_unimpl)

static const SERVER_ROUTINE g_bfe_routines[198] = {
  /* 0..9 */
  BFE_U,
  BFE_U,
  (SERVER_ROUTINE)(void *)bfe_op2_engine_open,
  (SERVER_ROUTINE)(void *)bfe_op3_engine_close,
  (SERVER_ROUTINE)(void *)bfe_op4_engine_get_opt,
  (SERVER_ROUTINE)(void *)bfe_op5_engine_set_opt,
  (SERVER_ROUTINE)(void *)bfe_op5_engine_set_opt,
  BFE_U,
  BFE_U,
  (SERVER_ROUTINE)(void *)bfe_op9_sess_enum_create,
  /* 10..19 */
  (SERVER_ROUTINE)(void *)bfe_op10_enum_next,
  (SERVER_ROUTINE)(void *)bfe_op11_enum_destroy,
  (SERVER_ROUTINE)(void *)bfe_op12_txn_begin,
  (SERVER_ROUTINE)(void *)bfe_op13_txn_commit,
  (SERVER_ROUTINE)(void *)bfe_op14_txn_abort,
  (SERVER_ROUTINE)(void *)bfe_op15_prov_add,
  (SERVER_ROUTINE)(void *)bfe_op16_prov_del,
  (SERVER_ROUTINE)(void *)bfe_op17_prov_get,
  (SERVER_ROUTINE)(void *)bfe_op18_prov_enum_create,
  (SERVER_ROUTINE)(void *)bfe_op10_enum_next,
  /* 20..29 */
  (SERVER_ROUTINE)(void *)bfe_op11_enum_destroy,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  (SERVER_ROUTINE)(void *)bfe_op26_pctx_add,
  (SERVER_ROUTINE)(void *)bfe_op27_pctx_del_id,
  (SERVER_ROUTINE)(void *)bfe_op28_pctx_del_key,
  (SERVER_ROUTINE)(void *)bfe_op29_pctx_get_id,
  /* 30..39 */
  (SERVER_ROUTINE)(void *)bfe_op30_pctx_get_key,
  (SERVER_ROUTINE)(void *)bfe_op31_pctx_enum_create,
  (SERVER_ROUTINE)(void *)bfe_op10_enum_next,
  (SERVER_ROUTINE)(void *)bfe_op11_enum_destroy,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  (SERVER_ROUTINE)(void *)bfe_op39_sublayer_add,
  /* 40..49 */
  (SERVER_ROUTINE)(void *)bfe_op40_sublayer_del,
  (SERVER_ROUTINE)(void *)bfe_op41_sublayer_get,
  (SERVER_ROUTINE)(void *)bfe_op42_sublayer_enum_create,
  (SERVER_ROUTINE)(void *)bfe_op10_enum_next,
  (SERVER_ROUTINE)(void *)bfe_op11_enum_destroy,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  /* 50..59 */
  (SERVER_ROUTINE)(void *)bfe_op50_layer_get_id,
  (SERVER_ROUTINE)(void *)bfe_op51_layer_get_key,
  (SERVER_ROUTINE)(void *)bfe_op52_layer_enum_create,
  (SERVER_ROUTINE)(void *)bfe_op10_enum_next,
  (SERVER_ROUTINE)(void *)bfe_op11_enum_destroy,
  BFE_U, BFE_U,
  (SERVER_ROUTINE)(void *)bfe_op57_callout_add,
  (SERVER_ROUTINE)(void *)bfe_op58_callout_del_id,
  (SERVER_ROUTINE)(void *)bfe_op59_callout_del_key,
  /* 60..69 */
  (SERVER_ROUTINE)(void *)bfe_op60_callout_get_id,
  (SERVER_ROUTINE)(void *)bfe_op61_callout_get_key,
  (SERVER_ROUTINE)(void *)bfe_op62_callout_enum_create,
  (SERVER_ROUTINE)(void *)bfe_op10_enum_next,
  (SERVER_ROUTINE)(void *)bfe_op11_enum_destroy,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  /* 70..79 */
  (SERVER_ROUTINE)(void *)bfe_op70_filter_add,
  (SERVER_ROUTINE)(void *)bfe_op71_filter_del_id,
  (SERVER_ROUTINE)(void *)bfe_op72_filter_del_key,
  (SERVER_ROUTINE)(void *)bfe_op73_filter_get_id,
  (SERVER_ROUTINE)(void *)bfe_op74_filter_get_key,
  (SERVER_ROUTINE)(void *)bfe_op75_filter_enum_create,
  (SERVER_ROUTINE)(void *)bfe_op10_enum_next,
  (SERVER_ROUTINE)(void *)bfe_op75_filter_enum_create,
  (SERVER_ROUTINE)(void *)bfe_op11_enum_destroy,
  BFE_U,
  /* 80..197 */
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
  BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U, BFE_U,
};

static void __RPC_STUB bfe_dispatch(PRPC_MESSAGE msg)
{
  NdrServerCall2(msg);
}

#define BFE_D bfe_dispatch

static RPC_DISPATCH_FUNCTION g_bfe_dispatch_fns[198] = {
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
  BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D, BFE_D,
};

static RPC_DISPATCH_TABLE g_bfe_dispatch = { 198, g_bfe_dispatch_fns, 0 };

static MIDL_STUB_DESC g_bfe_stub_desc = {
  .RpcInterfaceInformation = &g_bfe_ifspec,
  .pfnAllocate = bfe_alloc,
  .pfnFree = bfe_free,
  .apfnNdrRundownRoutines = g_bfe_rundowns,
  .pFormatTypes = g_bfe_type_format,
  .fCheckBounds = 1,
  .Version = 0xa000c,
  .MIDLVersion = 0x8010274,
  .CommFaultOffsets = g_bfe_comm_fault_offsets,
  .mFlags = 0x2000001,
  .pExprInfo = &g_bfe_expr_desc,
};

static MIDL_SERVER_INFO g_bfe_server_info = {
  .pStubDesc = &g_bfe_stub_desc,
  .DispatchTable = g_bfe_routines,
  .ProcString = g_bfe_proc_format,
  .FmtStringOffset = g_bfe_fmt_offsets,
};

RPC_SERVER_INTERFACE g_bfe_ifspec = {
  sizeof(RPC_SERVER_INTERFACE),
  {
    {
      0xdd490425, 0x5325, 0x4565,
      { 0xb7, 0x74, 0x7e, 0x27, 0xd6, 0xc0, 0x9c, 0x24 },
    },
    { 1, 0 },
  },
  {
    {
      0x8A885D04, 0x1CEB, 0x11C9,
      { 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 },
    },
    { 2, 0 },
  },
  &g_bfe_dispatch,
  0,
  0,
  0,
  &g_bfe_server_info,
  0,
};
