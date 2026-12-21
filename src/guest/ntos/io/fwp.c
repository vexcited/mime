#include "../ntos.h"

#define FWP_TAG KI_TAG('F', 'w', 'p', 'K')

#define FWP_ENGINE_MAGIC 0x46575045u
#define FWP_ENUM_MAGIC   0x4657504Eu
#define FWP_SUB_MAGIC    0x46575053u

#define FWPM_SERVICE_RUNNING 3u

#define STATUS_FWP_CALLOUT_NOT_FOUND_          ((NTSTATUS)0xC0220001L)
#define STATUS_FWP_FILTER_NOT_FOUND_           ((NTSTATUS)0xC0220003L)
#define STATUS_FWP_LAYER_NOT_FOUND_            ((NTSTATUS)0xC0220004L)
#define STATUS_FWP_PROVIDER_NOT_FOUND_         ((NTSTATUS)0xC0220005L)
#define STATUS_FWP_PROVIDER_CONTEXT_NOT_FOUND_ ((NTSTATUS)0xC0220006L)
#define STATUS_FWP_SUBLAYER_NOT_FOUND_         ((NTSTATUS)0xC0220007L)
#define STATUS_FWP_NOT_FOUND_                  ((NTSTATUS)0xC0220008L)
#define STATUS_FWP_ALREADY_EXISTS_             ((NTSTATUS)0xC0220009L)
#define STATUS_FWP_NULL_POINTER_               ((NTSTATUS)0xC022001CL)
#define STATUS_FWP_INVALID_ENUMERATOR_         ((NTSTATUS)0xC022001DL)
#define STATUS_FWP_INVALID_PARAMETER_          ((NTSTATUS)0xC0220022L)
#define STATUS_FWP_TXN_IN_PROGRESS_            ((NTSTATUS)0xC022002DL)
#define STATUS_FWP_NO_TXN_IN_PROGRESS_         ((NTSTATUS)0xC022002EL)

typedef struct _FWPM_DISPLAY_DATA0_K {
  PWSTR Name;
  PWSTR Description;
} FWPM_DISPLAY_DATA0_K;

typedef struct _FWP_BYTE_BLOB_K {
  ULONG Size;
  ULONG Pad;
  PUCHAR Data;
} FWP_BYTE_BLOB_K;

typedef struct _FWP_VALUE0_K {
  ULONG Type;
  ULONG Pad;
  ULONG64 Value;
} FWP_VALUE0_K;

typedef struct _FWPM_PROVIDER0_K {
  GUID ProviderKey;
  FWPM_DISPLAY_DATA0_K DisplayData;
  ULONG Flags;
  ULONG Pad;
  FWP_BYTE_BLOB_K ProviderData;
  PWSTR ServiceName;
} FWPM_PROVIDER0_K;

typedef struct _FWPM_SUBLAYER0_K {
  GUID SubLayerKey;
  FWPM_DISPLAY_DATA0_K DisplayData;
  ULONG Flags;
  ULONG Pad;
  GUID *ProviderKey;
  FWP_BYTE_BLOB_K ProviderData;
  USHORT Weight;
  USHORT Pad2[3];
} FWPM_SUBLAYER0_K;

typedef struct _FWPM_CALLOUT0_K {
  GUID CalloutKey;
  FWPM_DISPLAY_DATA0_K DisplayData;
  ULONG Flags;
  ULONG Pad;
  GUID *ProviderKey;
  FWP_BYTE_BLOB_K ProviderData;
  GUID ApplicableLayer;
  ULONG CalloutId;
  ULONG Pad2;
} FWPM_CALLOUT0_K;

typedef struct _FWPM_ACTION0_K {
  ULONG Type;
  GUID FilterType;
} FWPM_ACTION0_K;

typedef struct _FWPM_FILTER_CONDITION0_K {
  GUID FieldKey;
  ULONG MatchType;
  ULONG Pad;
  FWP_VALUE0_K ConditionValue;
} FWPM_FILTER_CONDITION0_K;

typedef struct _FWPM_FILTER0_K {
  GUID FilterKey;
  FWPM_DISPLAY_DATA0_K DisplayData;
  ULONG Flags;
  ULONG Pad;
  GUID *ProviderKey;
  FWP_BYTE_BLOB_K ProviderData;
  GUID LayerKey;
  GUID SubLayerKey;
  FWP_VALUE0_K Weight;
  ULONG NumFilterConditions;
  ULONG Pad2;
  FWPM_FILTER_CONDITION0_K *FilterCondition;
  FWPM_ACTION0_K Action;
  ULONG Pad3;
  GUID ProviderContextKey;
  GUID *Reserved;
  ULONG64 FilterId;
  FWP_VALUE0_K EffectiveWeight;
} FWPM_FILTER0_K;

typedef struct _FWPM_PROVIDER_CONTEXT0_K {
  GUID ProviderContextKey;
  FWPM_DISPLAY_DATA0_K DisplayData;
  ULONG Flags;
  ULONG Pad;
  GUID *ProviderKey;
  FWP_BYTE_BLOB_K ProviderData;
  ULONG Type;
  ULONG Pad2;
  PVOID Data;
  ULONG64 ProviderContextId;
} FWPM_PROVIDER_CONTEXT0_K;

typedef struct _FWPM_LAYER0_K {
  GUID LayerKey;
  FWPM_DISPLAY_DATA0_K DisplayData;
  ULONG Flags;
  ULONG NumFields;
  PVOID Field;
  GUID DefaultSubLayerKey;
  USHORT LayerId;
  USHORT Pad[3];
} FWPM_LAYER0_K;

typedef struct _FWPS_CALLOUT_HDR_K {
  GUID CalloutKey;
  ULONG Flags;
} FWPS_CALLOUT_HDR_K;

typedef struct _FWP_USER_ENUM {
  LIST_ENTRY Links;
  ULONG Id;
  ULONG Kind;
  ULONG Cursor;
  GUID FilterLayerKey;
} FWP_USER_ENUM;

typedef struct _FWP_ENGINE {
  ULONG Magic;
  BOOLEAN InTransaction;
  ULONG NextEnumId;
  LIST_ENTRY UserEnums;
} FWP_ENGINE;

enum {
  FWP_KIND_PROVIDER = 0,
  FWP_KIND_SUBLAYER = 1,
  FWP_KIND_CALLOUT = 2,
  FWP_KIND_FILTER = 3,
  FWP_KIND_PCTX = 4,
  FWP_KIND_COUNT = 5,
  FWP_KIND_LAYER = 5,
};

typedef struct _FWP_RECORD {
  LIST_ENTRY Links;
  ULONG Kind;
  GUID Key;
  ULONG64 Id;
  ULONG StructSize;
  PVOID Blob;
  SIZE_T BlobSize;
  FWP_ENGINE *PendingAdd;
  FWP_ENGINE *PendingDel;
} FWP_RECORD;

typedef struct _FWP_REG_CALLOUT {
  LIST_ENTRY Links;
  GUID Key;
  ULONG Id;
  PVOID Device;
  ULONG Flags;
} FWP_REG_CALLOUT;

typedef struct _FWP_ENUM {
  ULONG Magic;
  ULONG Kind;
  FWP_ENGINE *Engine;
  ULONG Cursor;
} FWP_ENUM;

typedef struct _FWP_SUB {
  ULONG Magic;
  PVOID Callback;
  PVOID Context;
} FWP_SUB;

static volatile LONG64 g_fwp_next_id = 1;
static KSPIN_LOCK g_fwp_lock;
static LIST_ENTRY g_fwp_tables[FWP_KIND_COUNT];
static LIST_ENTRY g_fwp_reg_callouts;
static BOOLEAN g_fwp_init;

static void fwp_ensure_init(void)
{
  if (g_fwp_init)
    return;
  KeInitializeSpinLock(&g_fwp_lock);
  for (ULONG i = 0; i < FWP_KIND_COUNT; i++)
    InitializeListHead(&g_fwp_tables[i]);
  InitializeListHead(&g_fwp_reg_callouts);
  g_fwp_init = TRUE;
}

static BOOLEAN fwp_guid_zero(const GUID *g)
{
  const ULONG64 *p = (const ULONG64 *)g;
  return p[0] == 0 && p[1] == 0;
}

static BOOLEAN fwp_guid_eq(const GUID *a, const GUID *b)
{
  return memcmp(a, b, sizeof(GUID)) == 0;
}

static void fwp_synth_guid(GUID *out, ULONG kind, ULONG64 id)
{
  out->Data1 = (ULONG)id;
  out->Data2 = (USHORT)((id >> 32) ^ 0xF700u);
  out->Data3 = (USHORT)(0x4000u | (kind & 0xFFu));
  out->Data4[0] = 0x80u;
  out->Data4[1] = 0x57u;
  out->Data4[2] = 0x46u;
  out->Data4[3] = 0x50u;
  out->Data4[4] = (UCHAR)(id >> 24);
  out->Data4[5] = (UCHAR)(id >> 16);
  out->Data4[6] = (UCHAR)(id >> 8);
  out->Data4[7] = (UCHAR)id;
}

static FWP_ENGINE *fwp_engine_check(HANDLE handle)
{
  if (!handle || !MmIsAddressValid(handle))
    return nullptr;
  FWP_ENGINE *e = (FWP_ENGINE *)handle;
  if (e->Magic != FWP_ENGINE_MAGIC)
    return nullptr;
  return e;
}

static FWP_ENUM *fwp_enum_check(HANDLE handle)
{
  if (!handle || !MmIsAddressValid(handle))
    return nullptr;
  FWP_ENUM *en = (FWP_ENUM *)handle;
  if (en->Magic != FWP_ENUM_MAGIC)
    return nullptr;
  return en;
}

static SIZE_T fwp_wstr_bytes(PCWSTR s)
{
  if (!s || !MmIsAddressValid((PVOID)s))
    return 0;
  SIZE_T n = 0;
  while (n < 1024 && s[n])
    n++;
  return (n + 1) * sizeof(WCHAR);
}

static SIZE_T fwp_align8(SIZE_T v)
{
  return (v + 7u) & ~(SIZE_T)7u;
}

typedef struct _FWP_BUILTIN_LAYER {
  GUID LayerKey;
  USHORT LayerId;
  ULONG Flags;
  GUID DefaultSubLayerKey;
  PCWSTR Name;
  PCWSTR Description;
} FWP_BUILTIN_LAYER;

static const FWP_BUILTIN_LAYER g_fwp_layers[] = {
  {
    {0xc86fd1bf, 0x21cd, 0x497e, {0xa0, 0xbb, 0x17, 0x42, 0x5c, 0x88, 0x5c, 0x58}},
    0, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_INBOUND_IPPACKET_V4", L"Inbound IPv4 Packet Layer",
  },
  {
    {0xf52032cb, 0x991c, 0x46e7, {0x97, 0x1d, 0x26, 0x01, 0x45, 0x9a, 0x91, 0xca}},
    2, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_INBOUND_IPPACKET_V6", L"Inbound IPv6 Packet Layer",
  },
  {
    {0x1e5c9fae, 0x8a84, 0x4135, {0xa3, 0x31, 0x95, 0x0b, 0x54, 0x22, 0x9e, 0xcd}},
    4, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_OUTBOUND_IPPACKET_V4", L"Outbound IPv4 Packet Layer",
  },
  {
    {0xa3b3ab6b, 0x3564, 0x488c, {0x91, 0x17, 0xf3, 0x4e, 0x82, 0x14, 0x27, 0x63}},
    6, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_OUTBOUND_IPPACKET_V6", L"Outbound IPv6 Packet Layer",
  },
  {
    {0x5926dfc8, 0xe3cf, 0x4426, {0xa2, 0x83, 0xdc, 0x39, 0x3f, 0x5d, 0x0f, 0x9d}},
    12, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_INBOUND_TRANSPORT_V4", L"Inbound IPv4 Transport Layer",
  },
  {
    {0x634a869f, 0xfc23, 0x4b90, {0xb0, 0xc1, 0xbf, 0x62, 0x0a, 0x36, 0xae, 0x6f}},
    14, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_INBOUND_TRANSPORT_V6", L"Inbound IPv6 Transport Layer",
  },
  {
    {0x09e61aea, 0xd214, 0x46e2, {0x9b, 0x21, 0xb2, 0x6b, 0x0b, 0x2f, 0x28, 0xc8}},
    16, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_OUTBOUND_TRANSPORT_V4", L"Outbound IPv4 Transport Layer",
  },
  {
    {0xe1735bde, 0x013f, 0x4655, {0xb3, 0x51, 0xa4, 0x9e, 0x15, 0x76, 0x2d, 0xf0}},
    18, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_OUTBOUND_TRANSPORT_V6", L"Outbound IPv6 Transport Layer",
  },
  {
    {0x3b89653c, 0xc170, 0x49e4, {0xb1, 0xcd, 0xe0, 0xee, 0xee, 0xe1, 0x9a, 0x3e}},
    20, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_STREAM_V4", L"IPv4 Stream Layer",
  },
  {
    {0x47c9137a, 0x7ec4, 0x46b3, {0xb6, 0xe4, 0x48, 0xe9, 0x26, 0xb1, 0xed, 0xa4}},
    22, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_STREAM_V6", L"IPv6 Stream Layer",
  },
  {
    {0x3d08bf4e, 0x45f6, 0x4930, {0xa9, 0x22, 0x41, 0x70, 0x98, 0xe2, 0x00, 0x27}},
    24, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_DATAGRAM_DATA_V4", L"IPv4 Datagram Data Layer",
  },
  {
    {0xfa45fe2f, 0x3cba, 0x4427, {0x87, 0xfc, 0x57, 0xb9, 0xa4, 0xb1, 0x0d, 0x00}},
    26, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_DATAGRAM_DATA_V6", L"IPv6 Datagram Data Layer",
  },
  {
    {0xe1cd9fe7, 0xf4b5, 0x4273, {0x96, 0xc0, 0x59, 0x2e, 0x48, 0x7b, 0x86, 0x50}},
    44, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4", L"ALE Receive/Accept v4 Layer",
  },
  {
    {0xa3b42c97, 0x9f04, 0x4672, {0xb8, 0x7e, 0xce, 0xe9, 0xc4, 0x83, 0x25, 0x7f}},
    46, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V6", L"ALE Receive/Accept v6 Layer",
  },
  {
    {0xc38d57d1, 0x05a7, 0x4c33, {0x90, 0x4f, 0x7f, 0xbc, 0xee, 0xe6, 0x0e, 0x82}},
    48, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_ALE_AUTH_CONNECT_V4", L"ALE Auth Connect v4 Layer",
  },
  {
    {0x4a72393b, 0x319f, 0x44bc, {0x84, 0xc3, 0xba, 0x54, 0xdc, 0xb3, 0xb6, 0xb4}},
    50, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_ALE_AUTH_CONNECT_V6", L"ALE Auth Connect v6 Layer",
  },
  {
    {0xaf80470a, 0x5596, 0x4c13, {0x99, 0x92, 0x53, 0x9e, 0x6f, 0xe5, 0x79, 0x67}},
    52, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_ALE_FLOW_ESTABLISHED_V4", L"ALE Flow Established v4 Layer",
  },
  {
    {0x7021d2b3, 0xdfa4, 0x406e, {0xaf, 0xeb, 0x6a, 0xfa, 0xf7, 0xe7, 0x0e, 0xfd}},
    54, 1,
    {0xeabe448a, 0xa711, 0x4d64, {0x85, 0xb7, 0x3e, 0xce, 0x04, 0xcb, 0x8b, 0x1d}},
    L"FWPM_LAYER_ALE_FLOW_ESTABLISHED_V6", L"ALE Flow Established v6 Layer",
  },
};

static SIZE_T fwp_layer_blob_size(const FWP_BUILTIN_LAYER *l)
{
  SIZE_T name_sz = fwp_wstr_bytes(l->Name);
  SIZE_T desc_sz = fwp_wstr_bytes(l->Description);
  return fwp_align8(sizeof(FWPM_LAYER0_K)) + fwp_align8(name_sz) +
         fwp_align8(desc_sz);
}

static SIZE_T fwp_layer_fill_blob(const FWP_BUILTIN_LAYER *l, UCHAR *dst)
{
  SIZE_T name_sz = fwp_wstr_bytes(l->Name);
  SIZE_T desc_sz = fwp_wstr_bytes(l->Description);
  SIZE_T total = fwp_align8(sizeof(FWPM_LAYER0_K)) + fwp_align8(name_sz) +
                 fwp_align8(desc_sz);
  memset(dst, 0, total);
  FWPM_LAYER0_K *o = (FWPM_LAYER0_K *)dst;
  o->LayerKey = l->LayerKey;
  o->Flags = l->Flags;
  o->DefaultSubLayerKey = l->DefaultSubLayerKey;
  o->LayerId = l->LayerId;
  SIZE_T pos = fwp_align8(sizeof(FWPM_LAYER0_K));
  if (name_sz) {
    o->DisplayData.Name = (PWSTR)(dst + pos);
    memcpy(dst + pos, l->Name, name_sz);
    pos += fwp_align8(name_sz);
  }
  if (desc_sz) {
    o->DisplayData.Description = (PWSTR)(dst + pos);
    memcpy(dst + pos, l->Description, desc_sz);
  }
  return total;
}

static BOOLEAN fwp_visible(const FWP_RECORD *r, FWP_ENGINE *e)
{
  if (r->PendingAdd && r->PendingAdd != e)
    return FALSE;
  if (r->PendingDel && r->PendingDel == e)
    return FALSE;
  return TRUE;
}

static PVOID fwp_pack_object(ULONG kind, const void *src, const GUID *key,
                             ULONG64 id, SIZE_T *out_size, ULONG *out_struct)
{
  SIZE_T base_sz = 0;
  const FWPM_DISPLAY_DATA0_K *dd = nullptr;
  const GUID *prov_key = nullptr;
  const FWP_BYTE_BLOB_K *pdata = nullptr;
  PCWSTR svc_name = nullptr;
  ULONG cond_count = 0;
  const FWPM_FILTER_CONDITION0_K *conds = nullptr;

  if (kind == FWP_KIND_PROVIDER) {
    const FWPM_PROVIDER0_K *o = src;
    base_sz = sizeof(*o);
    dd = &o->DisplayData;
    pdata = &o->ProviderData;
    svc_name = o->ServiceName;
  }
  else if (kind == FWP_KIND_SUBLAYER) {
    const FWPM_SUBLAYER0_K *o = src;
    base_sz = sizeof(*o);
    dd = &o->DisplayData;
    prov_key = o->ProviderKey;
    pdata = &o->ProviderData;
  }
  else if (kind == FWP_KIND_CALLOUT) {
    const FWPM_CALLOUT0_K *o = src;
    base_sz = sizeof(*o);
    dd = &o->DisplayData;
    prov_key = o->ProviderKey;
    pdata = &o->ProviderData;
  }
  else if (kind == FWP_KIND_FILTER) {
    const FWPM_FILTER0_K *o = src;
    base_sz = sizeof(*o);
    dd = &o->DisplayData;
    prov_key = o->ProviderKey;
    pdata = &o->ProviderData;
    cond_count = o->NumFilterConditions;
    if (cond_count > 64)
      cond_count = 64;
    conds = o->FilterCondition;
  }
  else {
    const FWPM_PROVIDER_CONTEXT0_K *o = src;
    base_sz = sizeof(*o);
    dd = &o->DisplayData;
    prov_key = o->ProviderKey;
    pdata = &o->ProviderData;
  }

  SIZE_T name_sz = dd ? fwp_wstr_bytes(dd->Name) : 0;
  SIZE_T desc_sz = dd ? fwp_wstr_bytes(dd->Description) : 0;
  SIZE_T svc_sz = fwp_wstr_bytes(svc_name);
  SIZE_T pkey_sz = (prov_key && MmIsAddressValid((PVOID)prov_key))
                     ? sizeof(GUID)
                     : 0;
  SIZE_T pdata_sz = (pdata && pdata->Size && pdata->Size <= 0x10000u &&
                     pdata->Data && MmIsAddressValid(pdata->Data))
                      ? pdata->Size
                      : 0;
  SIZE_T cond_sz = (cond_count && conds && MmIsAddressValid((PVOID)conds))
                     ? (SIZE_T)cond_count * sizeof(FWPM_FILTER_CONDITION0_K)
                     : 0;

  SIZE_T total = fwp_align8(base_sz) + fwp_align8(name_sz) +
                 fwp_align8(desc_sz) + fwp_align8(svc_sz) +
                 fwp_align8(pkey_sz) + fwp_align8(pdata_sz) +
                 fwp_align8(cond_sz);
  PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, total, FWP_TAG);
  if (!buf)
    return nullptr;
  memset(buf, 0, total);
  memcpy(buf, src, base_sz);

  SIZE_T pos = fwp_align8(base_sz);
  PWSTR name_dst = nullptr;
  PWSTR desc_dst = nullptr;
  PWSTR svc_dst = nullptr;
  GUID *pkey_dst = nullptr;
  PUCHAR pdata_dst = nullptr;
  FWPM_FILTER_CONDITION0_K *cond_dst = nullptr;

  if (name_sz) {
    name_dst = (PWSTR)(buf + pos);
    memcpy(name_dst, dd->Name, name_sz - sizeof(WCHAR));
    pos += fwp_align8(name_sz);
  }
  if (desc_sz) {
    desc_dst = (PWSTR)(buf + pos);
    memcpy(desc_dst, dd->Description, desc_sz - sizeof(WCHAR));
    pos += fwp_align8(desc_sz);
  }
  if (svc_sz) {
    svc_dst = (PWSTR)(buf + pos);
    memcpy(svc_dst, svc_name, svc_sz - sizeof(WCHAR));
    pos += fwp_align8(svc_sz);
  }
  if (pkey_sz) {
    pkey_dst = (GUID *)(buf + pos);
    *pkey_dst = *prov_key;
    pos += fwp_align8(pkey_sz);
  }
  if (pdata_sz) {
    pdata_dst = buf + pos;
    memcpy(pdata_dst, pdata->Data, pdata_sz);
    pos += fwp_align8(pdata_sz);
  }
  if (cond_sz) {
    cond_dst = (FWPM_FILTER_CONDITION0_K *)(buf + pos);
    memcpy(cond_dst, conds, cond_sz);
    pos += fwp_align8(cond_sz);
  }

  if (kind == FWP_KIND_PROVIDER) {
    FWPM_PROVIDER0_K *o = (FWPM_PROVIDER0_K *)buf;
    o->ProviderKey = *key;
    o->DisplayData.Name = name_dst;
    o->DisplayData.Description = desc_dst;
    o->ProviderData.Size = (ULONG)pdata_sz;
    o->ProviderData.Data = pdata_dst;
    o->ServiceName = svc_dst;
  }
  else if (kind == FWP_KIND_SUBLAYER) {
    FWPM_SUBLAYER0_K *o = (FWPM_SUBLAYER0_K *)buf;
    o->SubLayerKey = *key;
    o->DisplayData.Name = name_dst;
    o->DisplayData.Description = desc_dst;
    o->ProviderKey = pkey_dst;
    o->ProviderData.Size = (ULONG)pdata_sz;
    o->ProviderData.Data = pdata_dst;
  }
  else if (kind == FWP_KIND_CALLOUT) {
    FWPM_CALLOUT0_K *o = (FWPM_CALLOUT0_K *)buf;
    o->CalloutKey = *key;
    o->DisplayData.Name = name_dst;
    o->DisplayData.Description = desc_dst;
    o->ProviderKey = pkey_dst;
    o->ProviderData.Size = (ULONG)pdata_sz;
    o->ProviderData.Data = pdata_dst;
    o->CalloutId = (ULONG)id;
  }
  else if (kind == FWP_KIND_FILTER) {
    FWPM_FILTER0_K *o = (FWPM_FILTER0_K *)buf;
    o->FilterKey = *key;
    o->DisplayData.Name = name_dst;
    o->DisplayData.Description = desc_dst;
    o->ProviderKey = pkey_dst;
    o->ProviderData.Size = (ULONG)pdata_sz;
    o->ProviderData.Data = pdata_dst;
    o->NumFilterConditions = cond_dst ? cond_count : 0;
    o->FilterCondition = cond_dst;
    o->Reserved = nullptr;
    o->FilterId = id;
    o->EffectiveWeight = o->Weight;
  }
  else {
    FWPM_PROVIDER_CONTEXT0_K *o = (FWPM_PROVIDER_CONTEXT0_K *)buf;
    o->ProviderContextKey = *key;
    o->DisplayData.Name = name_dst;
    o->DisplayData.Description = desc_dst;
    o->ProviderKey = pkey_dst;
    o->ProviderData.Size = (ULONG)pdata_sz;
    o->ProviderData.Data = pdata_dst;
    o->Data = nullptr;
    o->ProviderContextId = id;
  }

  *out_size = total;
  *out_struct = (ULONG)base_sz;
  return buf;
}

static void fwp_rebase_ptr(PVOID *slot, const UCHAR *old_base, UCHAR *new_base,
                           SIZE_T blob_size)
{
  ULONG_PTR p = (ULONG_PTR)*slot;
  ULONG_PTR base = (ULONG_PTR)old_base;
  if (p >= base && p < base + blob_size)
    *slot = new_base + (p - base);
}

static void fwp_clone_blob_into(const FWP_RECORD *r, UCHAR *dst)
{
  const UCHAR *src = (const UCHAR *)r->Blob;
  memcpy(dst, src, r->BlobSize);
  if (r->Kind == FWP_KIND_PROVIDER) {
    FWPM_PROVIDER0_K *o = (FWPM_PROVIDER0_K *)dst;
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Name, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Description, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ProviderData.Data, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ServiceName, src, dst, r->BlobSize);
  }
  else if (r->Kind == FWP_KIND_SUBLAYER) {
    FWPM_SUBLAYER0_K *o = (FWPM_SUBLAYER0_K *)dst;
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Name, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Description, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ProviderKey, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ProviderData.Data, src, dst, r->BlobSize);
  }
  else if (r->Kind == FWP_KIND_CALLOUT) {
    FWPM_CALLOUT0_K *o = (FWPM_CALLOUT0_K *)dst;
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Name, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Description, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ProviderKey, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ProviderData.Data, src, dst, r->BlobSize);
  }
  else if (r->Kind == FWP_KIND_FILTER) {
    FWPM_FILTER0_K *o = (FWPM_FILTER0_K *)dst;
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Name, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Description, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ProviderKey, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ProviderData.Data, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->FilterCondition, src, dst, r->BlobSize);
  }
  else {
    FWPM_PROVIDER_CONTEXT0_K *o = (FWPM_PROVIDER_CONTEXT0_K *)dst;
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Name, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->DisplayData.Description, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ProviderKey, src, dst, r->BlobSize);
    fwp_rebase_ptr((PVOID *)&o->ProviderData.Data, src, dst, r->BlobSize);
  }
}

static PVOID fwp_clone_record(const FWP_RECORD *r)
{
  UCHAR *dst = ExAllocatePool2(POOL_FLAG_NON_PAGED, r->BlobSize, FWP_TAG);
  if (!dst)
    return nullptr;
  fwp_clone_blob_into(r, dst);
  return dst;
}

static NTSTATUS fwp_not_found_for(ULONG kind)
{
  switch (kind) {
  case FWP_KIND_PROVIDER:
    return STATUS_FWP_PROVIDER_NOT_FOUND_;
  case FWP_KIND_SUBLAYER:
    return STATUS_FWP_SUBLAYER_NOT_FOUND_;
  case FWP_KIND_CALLOUT:
    return STATUS_FWP_CALLOUT_NOT_FOUND_;
  case FWP_KIND_FILTER:
    return STATUS_FWP_FILTER_NOT_FOUND_;
  case FWP_KIND_PCTX:
    return STATUS_FWP_PROVIDER_CONTEXT_NOT_FOUND_;
  default:
    return STATUS_FWP_NOT_FOUND_;
  }
}

static void fwp_free_record(FWP_RECORD *r)
{
  if (r->Blob)
    ExFreePool(r->Blob);
  ExFreePool(r);
}

static void fwp_txn_finish_engine(FWP_ENGINE *e, BOOLEAN commit)
{
  fwp_ensure_init();
  LIST_ENTRY dead;
  InitializeListHead(&dead);
  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  for (ULONG k = 0; k < FWP_KIND_COUNT; k++) {
    PLIST_ENTRY cur = g_fwp_tables[k].Flink;
    while (cur != &g_fwp_tables[k]) {
      PLIST_ENTRY next = cur->Flink;
      FWP_RECORD *r = CONTAINING_RECORD(cur, FWP_RECORD, Links);
      if (commit) {
        if (r->PendingAdd == e)
          r->PendingAdd = nullptr;
        if (r->PendingDel == e) {
          RemoveEntryList(&r->Links);
          InsertTailList(&dead, &r->Links);
        }
      }
      else {
        if (r->PendingAdd == e) {
          RemoveEntryList(&r->Links);
          InsertTailList(&dead, &r->Links);
        }
        else if (r->PendingDel == e) {
          r->PendingDel = nullptr;
        }
      }
      cur = next;
    }
  }
  KeReleaseSpinLock(&g_fwp_lock, irql);
  while (!IsListEmpty(&dead)) {
    PLIST_ENTRY item = RemoveHeadList(&dead);
    fwp_free_record(CONTAINING_RECORD(item, FWP_RECORD, Links));
  }
}

static NTSTATUS fwp_add_common(HANDLE engine, ULONG kind, const void *obj,
                               PULONG64 id_out)
{
  FWP_ENGINE *e = fwp_engine_check(engine);
  if (!e || !obj)
    return STATUS_FWP_NULL_POINTER_;
  fwp_ensure_init();

  ULONG64 id = (ULONG64)__atomic_fetch_add(&g_fwp_next_id, 1, __ATOMIC_RELAXED);
  GUID key = *(const GUID *)obj;
  if (fwp_guid_zero(&key))
    fwp_synth_guid(&key, kind, id);

  SIZE_T blob_sz = 0;
  ULONG struct_sz = 0;
  PVOID blob = fwp_pack_object(kind, obj, &key, id, &blob_sz, &struct_sz);
  if (!blob)
    return STATUS_INSUFFICIENT_RESOURCES;
  FWP_RECORD *rec = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rec), FWP_TAG);
  if (!rec) {
    ExFreePool(blob);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(rec, 0, sizeof(*rec));
  rec->Kind = kind;
  rec->Key = key;
  rec->Id = id;
  rec->StructSize = struct_sz;
  rec->Blob = blob;
  rec->BlobSize = blob_sz;
  rec->PendingAdd = e->InTransaction ? e : nullptr;

  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  for (PLIST_ENTRY cur = g_fwp_tables[kind].Flink; cur != &g_fwp_tables[kind];
       cur = cur->Flink) {
    FWP_RECORD *ex = CONTAINING_RECORD(cur, FWP_RECORD, Links);
    if (fwp_visible(ex, e) && fwp_guid_eq(&ex->Key, &key)) {
      KeReleaseSpinLock(&g_fwp_lock, irql);
      fwp_free_record(rec);
      return STATUS_FWP_ALREADY_EXISTS_;
    }
  }
  InsertTailList(&g_fwp_tables[kind], &rec->Links);
  KeReleaseSpinLock(&g_fwp_lock, irql);

  if (id_out)
    *id_out = id;
  return STATUS_SUCCESS;
}

static NTSTATUS fwp_get_by_key_common(HANDLE engine, ULONG kind,
                                      const GUID *key, PVOID *out)
{
  FWP_ENGINE *e = fwp_engine_check(engine);
  if (!e || !key || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  fwp_ensure_init();

  PVOID copy = nullptr;
  BOOLEAN found = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  for (PLIST_ENTRY cur = g_fwp_tables[kind].Flink; cur != &g_fwp_tables[kind];
       cur = cur->Flink) {
    FWP_RECORD *r = CONTAINING_RECORD(cur, FWP_RECORD, Links);
    if (fwp_visible(r, e) && fwp_guid_eq(&r->Key, key)) {
      found = TRUE;
      copy = fwp_clone_record(r);
      break;
    }
  }
  KeReleaseSpinLock(&g_fwp_lock, irql);

  if (!found)
    return fwp_not_found_for(kind);
  if (!copy)
    return STATUS_INSUFFICIENT_RESOURCES;
  *out = copy;
  return STATUS_SUCCESS;
}

static NTSTATUS fwp_get_by_id_common(HANDLE engine, ULONG kind, ULONG64 id,
                                     PVOID *out)
{
  FWP_ENGINE *e = fwp_engine_check(engine);
  if (!e || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  fwp_ensure_init();

  PVOID copy = nullptr;
  BOOLEAN found = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  for (PLIST_ENTRY cur = g_fwp_tables[kind].Flink; cur != &g_fwp_tables[kind];
       cur = cur->Flink) {
    FWP_RECORD *r = CONTAINING_RECORD(cur, FWP_RECORD, Links);
    if (fwp_visible(r, e) && r->Id == id) {
      found = TRUE;
      copy = fwp_clone_record(r);
      break;
    }
  }
  KeReleaseSpinLock(&g_fwp_lock, irql);

  if (!found)
    return fwp_not_found_for(kind);
  if (!copy)
    return STATUS_INSUFFICIENT_RESOURCES;
  *out = copy;
  return STATUS_SUCCESS;
}

static NTSTATUS fwp_delete_common(HANDLE engine, ULONG kind, const GUID *key,
                                  ULONG64 id, BOOLEAN by_key)
{
  FWP_ENGINE *e = fwp_engine_check(engine);
  if (!e || (by_key && !key))
    return STATUS_FWP_NULL_POINTER_;
  fwp_ensure_init();

  FWP_RECORD *to_free = nullptr;
  BOOLEAN found = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  for (PLIST_ENTRY cur = g_fwp_tables[kind].Flink; cur != &g_fwp_tables[kind];
       cur = cur->Flink) {
    FWP_RECORD *r = CONTAINING_RECORD(cur, FWP_RECORD, Links);
    if (!fwp_visible(r, e))
      continue;
    if ((by_key && fwp_guid_eq(&r->Key, key)) || (!by_key && r->Id == id)) {
      found = TRUE;
      if (e->InTransaction && r->PendingAdd != e) {
        r->PendingDel = e;
      }
      else {
        RemoveEntryList(&r->Links);
        to_free = r;
      }
      break;
    }
  }
  KeReleaseSpinLock(&g_fwp_lock, irql);

  if (to_free)
    fwp_free_record(to_free);
  return found ? STATUS_SUCCESS : fwp_not_found_for(kind);
}

static NTSTATUS fwp_create_enum_kind(HANDLE engine_handle, ULONG kind,
                                     PHANDLE enum_handle)
{
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e || !enum_handle)
    return STATUS_FWP_NULL_POINTER_;
  FWP_ENUM *en = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*en), FWP_TAG);
  if (!en)
    return STATUS_INSUFFICIENT_RESOURCES;
  en->Magic = FWP_ENUM_MAGIC;
  en->Kind = kind;
  en->Engine = e;
  en->Cursor = 0;
  *enum_handle = (HANDLE)en;
  return STATUS_SUCCESS;
}

static NTSTATUS fwp_enum_table(HANDLE engine_handle, HANDLE enum_handle,
                               ULONG requested, PVOID **entries,
                               PULONG returned)
{
  if (!entries || !returned)
    return STATUS_FWP_NULL_POINTER_;
  *entries = nullptr;
  *returned = 0;
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e)
    return STATUS_FWP_NULL_POINTER_;
  FWP_ENUM *en = fwp_enum_check(enum_handle);
  if (!en)
    return STATUS_FWP_INVALID_ENUMERATOR_;
  if (en->Kind == FWP_KIND_LAYER) {
    if (!requested) {
      return STATUS_SUCCESS;
    }
    ULONG total_layers = (ULONG)RTL_NUMBER_OF(g_fwp_layers);
    if (en->Cursor >= total_layers) {
      return STATUS_SUCCESS;
    }
    ULONG avail = total_layers - en->Cursor;
    ULONG take = requested < avail ? requested : avail;
    SIZE_T data_bytes = 0;
    for (ULONG i = 0; i < take; i++) {
      data_bytes += fwp_align8(fwp_layer_blob_size(&g_fwp_layers[en->Cursor + i]));
    }
    SIZE_T ptrs_bytes = fwp_align8((SIZE_T)take * sizeof(PVOID));
    PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, ptrs_bytes + data_bytes,
                                 FWP_TAG);
    if (!out) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    PVOID *ptrs = (PVOID *)out;
    SIZE_T pos = ptrs_bytes;
    for (ULONG i = 0; i < take; i++) {
      SIZE_T sz = fwp_layer_fill_blob(&g_fwp_layers[en->Cursor + i], out + pos);
      ptrs[i] = out + pos;
      pos += fwp_align8(sz);
    }
    en->Cursor += take;
    *entries = ptrs;
    *returned = take;
    return STATUS_SUCCESS;
  }
  if (en->Kind > FWP_KIND_COUNT || !requested)
    return STATUS_SUCCESS;

  fwp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  ULONG idx = 0;
  ULONG take = 0;
  SIZE_T data_bytes = 0;
  for (PLIST_ENTRY cur = g_fwp_tables[en->Kind].Flink;
       cur != &g_fwp_tables[en->Kind]; cur = cur->Flink) {
    FWP_RECORD *r = CONTAINING_RECORD(cur, FWP_RECORD, Links);
    if (!fwp_visible(r, e))
      continue;
    if (idx >= en->Cursor && take < requested) {
      data_bytes += fwp_align8(r->BlobSize);
      take++;
    }
    idx++;
  }
  if (!take) {
    KeReleaseSpinLock(&g_fwp_lock, irql);
    return STATUS_SUCCESS;
  }
  SIZE_T ptrs_bytes = fwp_align8((SIZE_T)take * sizeof(PVOID));
  PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, ptrs_bytes + data_bytes,
                               FWP_TAG);
  if (!out) {
    KeReleaseSpinLock(&g_fwp_lock, irql);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  PVOID *ptrs = (PVOID *)out;
  SIZE_T pos = ptrs_bytes;
  idx = 0;
  ULONG written = 0;
  for (PLIST_ENTRY cur = g_fwp_tables[en->Kind].Flink;
       cur != &g_fwp_tables[en->Kind] && written < take; cur = cur->Flink) {
    FWP_RECORD *r = CONTAINING_RECORD(cur, FWP_RECORD, Links);
    if (!fwp_visible(r, e))
      continue;
    if (idx >= en->Cursor) {
      fwp_clone_blob_into(r, out + pos);
      ptrs[written++] = out + pos;
      pos += fwp_align8(r->BlobSize);
    }
    idx++;
  }
  en->Cursor += written;
  KeReleaseSpinLock(&g_fwp_lock, irql);

  *entries = ptrs;
  *returned = written;
  return STATUS_SUCCESS;
}

static ULONG NTAPI fwp_bfe_state_get(void)
{
  return FWPM_SERVICE_RUNNING;
}

static ULONG NTAPI fwp_bfe_reset_count(void)
{
  return 0;
}

static NTSTATUS NTAPI fwp_bfe_subscribe(PVOID device, PVOID callback,
                                        PVOID context, PHANDLE change_handle)
{
  (void)device;
  if (!callback || !change_handle)
    return STATUS_FWP_NULL_POINTER_;
  FWP_SUB *sub = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*sub), FWP_TAG);
  if (!sub)
    return STATUS_INSUFFICIENT_RESOURCES;
  sub->Magic = FWP_SUB_MAGIC;
  sub->Callback = callback;
  sub->Context = context;
  *change_handle = (HANDLE)sub;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_bfe_subscribe_no_device(PVOID callback, PVOID context,
                                                  PHANDLE change_handle)
{
  return fwp_bfe_subscribe(nullptr, callback, context, change_handle);
}

static NTSTATUS NTAPI fwp_bfe_unsubscribe(HANDLE change_handle)
{
  if (!change_handle)
    return STATUS_SUCCESS;
  if (!MmIsAddressValid(change_handle))
    return STATUS_FWP_INVALID_PARAMETER_;
  FWP_SUB *sub = (FWP_SUB *)change_handle;
  if (sub->Magic == FWP_SUB_MAGIC) {
    sub->Magic = 0;
    ExFreePool(sub);
  }
  return STATUS_SUCCESS;
}

static void NTAPI fwp_free_memory(PVOID *ptr)
{
  if (!ptr || !*ptr)
    return;
  if (MmIsAddressValid(*ptr))
    ExFreePool(*ptr);
  *ptr = nullptr;
}

static void NTAPI fwps_free_memory(PVOID ptr)
{
  if (ptr && MmIsAddressValid(ptr))
    ExFreePool(ptr);
}

static NTSTATUS NTAPI fwp_engine_open(PCWSTR server_name, ULONG authn_service,
                                      PVOID auth_identity, PVOID session,
                                      PHANDLE engine_handle)
{
  (void)server_name;
  (void)authn_service;
  (void)auth_identity;
  (void)session;
  if (!engine_handle)
    return STATUS_FWP_NULL_POINTER_;
  fwp_ensure_init();
  FWP_ENGINE *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), FWP_TAG);
  if (!e)
    return STATUS_INSUFFICIENT_RESOURCES;
  e->Magic = FWP_ENGINE_MAGIC;
  e->InTransaction = FALSE;
  e->NextEnumId = 1u;
  InitializeListHead(&e->UserEnums);
  *engine_handle = (HANDLE)e;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_engine_close(HANDLE engine_handle)
{
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e)
    return engine_handle ? STATUS_FWP_INVALID_PARAMETER_ : STATUS_SUCCESS;
  if (e->InTransaction)
    fwp_txn_finish_engine(e, FALSE);
  fwp_ensure_init();
  LIST_ENTRY dead_enums;
  InitializeListHead(&dead_enums);
  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  while (!IsListEmpty(&e->UserEnums)) {
    PLIST_ENTRY item = RemoveHeadList(&e->UserEnums);
    InsertTailList(&dead_enums, item);
  }
  KeReleaseSpinLock(&g_fwp_lock, irql);
  while (!IsListEmpty(&dead_enums)) {
    PLIST_ENTRY item = RemoveHeadList(&dead_enums);
    ExFreePool(CONTAINING_RECORD(item, FWP_USER_ENUM, Links));
  }
  e->Magic = 0;
  ExFreePool(e);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_engine_get_option(HANDLE engine_handle, ULONG option,
                                            PVOID *value)
{
  (void)option;
  if (!fwp_engine_check(engine_handle) || !value)
    return STATUS_FWP_NULL_POINTER_;
  ULONG64 *val = ExAllocatePool2(POOL_FLAG_NON_PAGED, 16, FWP_TAG);
  if (!val)
    return STATUS_INSUFFICIENT_RESOURCES;
  val[0] = 3;
  val[1] = 0;
  *value = val;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_engine_set_option(HANDLE engine_handle, ULONG option,
                                            PVOID value)
{
  (void)option;
  if (!fwp_engine_check(engine_handle) || !value)
    return STATUS_FWP_NULL_POINTER_;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_txn_begin(HANDLE engine_handle, ULONG flags)
{
  (void)flags;
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e)
    return STATUS_FWP_NULL_POINTER_;
  if (e->InTransaction)
    return STATUS_FWP_TXN_IN_PROGRESS_;
  e->InTransaction = TRUE;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_txn_commit(HANDLE engine_handle)
{
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e)
    return STATUS_FWP_NULL_POINTER_;
  if (!e->InTransaction)
    return STATUS_FWP_NO_TXN_IN_PROGRESS_;
  fwp_txn_finish_engine(e, TRUE);
  e->InTransaction = FALSE;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_txn_abort(HANDLE engine_handle)
{
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e)
    return STATUS_FWP_NULL_POINTER_;
  if (!e->InTransaction)
    return STATUS_FWP_NO_TXN_IN_PROGRESS_;
  fwp_txn_finish_engine(e, FALSE);
  e->InTransaction = FALSE;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_create_enum_empty(HANDLE engine_handle, PVOID tmpl,
                                            PHANDLE enum_handle)
{
  (void)tmpl;
  return fwp_create_enum_kind(engine_handle, FWP_KIND_COUNT + 1u, enum_handle);
}

static NTSTATUS NTAPI fwp_create_enum_layer(HANDLE engine_handle, PVOID tmpl,
                                            PHANDLE enum_handle)
{
  (void)tmpl;
  return fwp_create_enum_kind(engine_handle, FWP_KIND_LAYER, enum_handle);
}

static NTSTATUS NTAPI fwp_create_enum_filter(HANDLE engine_handle, PVOID tmpl,
                                             PHANDLE enum_handle)
{
  (void)tmpl;
  return fwp_create_enum_kind(engine_handle, FWP_KIND_FILTER, enum_handle);
}

static NTSTATUS NTAPI fwp_create_enum_callout(HANDLE engine_handle, PVOID tmpl,
                                              PHANDLE enum_handle)
{
  (void)tmpl;
  return fwp_create_enum_kind(engine_handle, FWP_KIND_CALLOUT, enum_handle);
}

static NTSTATUS NTAPI fwp_create_enum_provider(HANDLE engine_handle, PVOID tmpl,
                                               PHANDLE enum_handle)
{
  (void)tmpl;
  return fwp_create_enum_kind(engine_handle, FWP_KIND_PROVIDER, enum_handle);
}

static NTSTATUS NTAPI fwp_create_enum_sublayer(HANDLE engine_handle, PVOID tmpl,
                                               PHANDLE enum_handle)
{
  (void)tmpl;
  return fwp_create_enum_kind(engine_handle, FWP_KIND_SUBLAYER, enum_handle);
}

static NTSTATUS NTAPI fwp_create_enum_pctx(HANDLE engine_handle, PVOID tmpl,
                                           PHANDLE enum_handle)
{
  (void)tmpl;
  return fwp_create_enum_kind(engine_handle, FWP_KIND_PCTX, enum_handle);
}

static NTSTATUS NTAPI fwp_destroy_enum(HANDLE engine_handle, HANDLE enum_handle)
{
  (void)engine_handle;
  if (!enum_handle)
    return STATUS_SUCCESS;
  FWP_ENUM *en = fwp_enum_check(enum_handle);
  if (!en)
    return STATUS_FWP_INVALID_ENUMERATOR_;
  en->Magic = 0;
  ExFreePool(en);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_provider_add(HANDLE engine, PVOID obj, PVOID sd)
{
  (void)sd;
  return fwp_add_common(engine, FWP_KIND_PROVIDER, obj, nullptr);
}

static NTSTATUS NTAPI fwp_provider_get_by_key(HANDLE engine, const GUID *key,
                                              PVOID *out)
{
  return fwp_get_by_key_common(engine, FWP_KIND_PROVIDER, key, out);
}

static NTSTATUS NTAPI fwp_provider_del_by_key(HANDLE engine, const GUID *key)
{
  return fwp_delete_common(engine, FWP_KIND_PROVIDER, key, 0, TRUE);
}

static NTSTATUS NTAPI fwp_sublayer_add(HANDLE engine, PVOID obj, PVOID sd)
{
  (void)sd;
  return fwp_add_common(engine, FWP_KIND_SUBLAYER, obj, nullptr);
}

static NTSTATUS NTAPI fwp_sublayer_get_by_key(HANDLE engine, const GUID *key,
                                              PVOID *out)
{
  return fwp_get_by_key_common(engine, FWP_KIND_SUBLAYER, key, out);
}

static NTSTATUS NTAPI fwp_sublayer_del_by_key(HANDLE engine, const GUID *key)
{
  return fwp_delete_common(engine, FWP_KIND_SUBLAYER, key, 0, TRUE);
}

static NTSTATUS NTAPI fwp_callout_add(HANDLE engine, PVOID obj, PVOID sd,
                                      PULONG id_out)
{
  (void)sd;
  ULONG64 id = 0;
  NTSTATUS st = fwp_add_common(engine, FWP_KIND_CALLOUT, obj, &id);
  if (NT_SUCCESS(st) && id_out)
    *id_out = (ULONG)id;
  return st;
}

static NTSTATUS NTAPI fwp_callout_get_by_id(HANDLE engine, ULONG id, PVOID *out)
{
  return fwp_get_by_id_common(engine, FWP_KIND_CALLOUT, (ULONG64)id, out);
}

static NTSTATUS NTAPI fwp_callout_get_by_key(HANDLE engine, const GUID *key,
                                             PVOID *out)
{
  return fwp_get_by_key_common(engine, FWP_KIND_CALLOUT, key, out);
}

static NTSTATUS NTAPI fwp_callout_del_by_id(HANDLE engine, ULONG id)
{
  return fwp_delete_common(engine, FWP_KIND_CALLOUT, nullptr, (ULONG64)id,
                           FALSE);
}

static NTSTATUS NTAPI fwp_callout_del_by_key(HANDLE engine, const GUID *key)
{
  return fwp_delete_common(engine, FWP_KIND_CALLOUT, key, 0, TRUE);
}

static NTSTATUS NTAPI fwp_filter_add(HANDLE engine, PVOID obj, PVOID sd,
                                     PULONG64 id_out)
{
  (void)sd;
  return fwp_add_common(engine, FWP_KIND_FILTER, obj, id_out);
}

static NTSTATUS NTAPI fwp_filter_get_by_id(HANDLE engine, ULONG64 id,
                                           PVOID *out)
{
  return fwp_get_by_id_common(engine, FWP_KIND_FILTER, id, out);
}

static NTSTATUS NTAPI fwp_filter_get_by_key(HANDLE engine, const GUID *key,
                                            PVOID *out)
{
  return fwp_get_by_key_common(engine, FWP_KIND_FILTER, key, out);
}

static NTSTATUS NTAPI fwp_filter_del_by_id(HANDLE engine, ULONG64 id)
{
  return fwp_delete_common(engine, FWP_KIND_FILTER, nullptr, id, FALSE);
}

static NTSTATUS NTAPI fwp_filter_del_by_key(HANDLE engine, const GUID *key)
{
  return fwp_delete_common(engine, FWP_KIND_FILTER, key, 0, TRUE);
}

static NTSTATUS NTAPI fwp_pctx_add(HANDLE engine, PVOID obj, PVOID sd,
                                   PULONG64 id_out)
{
  (void)sd;
  return fwp_add_common(engine, FWP_KIND_PCTX, obj, id_out);
}

static NTSTATUS NTAPI fwp_pctx_get_by_id(HANDLE engine, ULONG64 id, PVOID *out)
{
  return fwp_get_by_id_common(engine, FWP_KIND_PCTX, id, out);
}

static NTSTATUS NTAPI fwp_pctx_get_by_key(HANDLE engine, const GUID *key,
                                          PVOID *out)
{
  return fwp_get_by_key_common(engine, FWP_KIND_PCTX, key, out);
}

static NTSTATUS NTAPI fwp_pctx_del_by_id(HANDLE engine, ULONG64 id)
{
  return fwp_delete_common(engine, FWP_KIND_PCTX, nullptr, id, FALSE);
}

static NTSTATUS NTAPI fwp_pctx_del_by_key(HANDLE engine, const GUID *key)
{
  return fwp_delete_common(engine, FWP_KIND_PCTX, key, 0, TRUE);
}

static NTSTATUS NTAPI fwp_layer_get_by_id(HANDLE engine, USHORT id,
                                          PVOID *out)
{
  if (!fwp_engine_check(engine) || !out) {
    return STATUS_FWP_NULL_POINTER_;
  }
  *out = nullptr;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_fwp_layers); i++) {
    if (g_fwp_layers[i].LayerId == id) {
      SIZE_T sz = fwp_layer_blob_size(&g_fwp_layers[i]);
      PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, FWP_TAG);
      if (!buf) {
        return STATUS_INSUFFICIENT_RESOURCES;
      }
      fwp_layer_fill_blob(&g_fwp_layers[i], buf);
      *out = buf;
      return STATUS_SUCCESS;
    }
  }
  return STATUS_FWP_LAYER_NOT_FOUND_;
}

static NTSTATUS NTAPI fwp_layer_get_by_key(HANDLE engine, const GUID *key,
                                           PVOID *out)
{
  if (!fwp_engine_check(engine) || !key || !out) {
    return STATUS_FWP_NULL_POINTER_;
  }
  *out = nullptr;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_fwp_layers); i++) {
    if (fwp_guid_eq(&g_fwp_layers[i].LayerKey, key)) {
      SIZE_T sz = fwp_layer_blob_size(&g_fwp_layers[i]);
      PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, FWP_TAG);
      if (!buf) {
        return STATUS_INSUFFICIENT_RESOURCES;
      }
      fwp_layer_fill_blob(&g_fwp_layers[i], buf);
      *out = buf;
      return STATUS_SUCCESS;
    }
  }
  return STATUS_FWP_LAYER_NOT_FOUND_;
}

static NTSTATUS NTAPI fwp_get_generic_not_found(HANDLE engine, ULONG64 id,
                                                PVOID *out)
{
  (void)id;
  if (!fwp_engine_check(engine) || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  return STATUS_FWP_NOT_FOUND_;
}

static NTSTATUS NTAPI fwps_callout_register(PVOID device, PVOID callout,
                                            PULONG id_out)
{
  if (!callout)
    return STATUS_FWP_NULL_POINTER_;
  fwp_ensure_init();
  const FWPS_CALLOUT_HDR_K *hdr = (const FWPS_CALLOUT_HDR_K *)callout;
  ULONG id = (ULONG)__atomic_fetch_add(&g_fwp_next_id, 1, __ATOMIC_RELAXED);
  GUID key = hdr->CalloutKey;
  if (fwp_guid_zero(&key))
    fwp_synth_guid(&key, 0x80u, id);

  FWP_REG_CALLOUT *reg =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*reg), FWP_TAG);
  if (!reg)
    return STATUS_INSUFFICIENT_RESOURCES;
  reg->Key = key;
  reg->Id = id;
  reg->Device = device;
  reg->Flags = hdr->Flags;

  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  for (PLIST_ENTRY cur = g_fwp_reg_callouts.Flink; cur != &g_fwp_reg_callouts;
       cur = cur->Flink) {
    FWP_REG_CALLOUT *ex = CONTAINING_RECORD(cur, FWP_REG_CALLOUT, Links);
    if (fwp_guid_eq(&ex->Key, &key)) {
      KeReleaseSpinLock(&g_fwp_lock, irql);
      ExFreePool(reg);
      return STATUS_FWP_ALREADY_EXISTS_;
    }
  }
  InsertTailList(&g_fwp_reg_callouts, &reg->Links);
  KeReleaseSpinLock(&g_fwp_lock, irql);

  if (id_out)
    *id_out = id;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwps_callout_register_no_dev(PVOID callout, PULONG id_out)
{
  return fwps_callout_register(nullptr, callout, id_out);
}

static NTSTATUS NTAPI fwps_callout_unregister_by_id(ULONG id)
{
  fwp_ensure_init();
  FWP_REG_CALLOUT *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  for (PLIST_ENTRY cur = g_fwp_reg_callouts.Flink; cur != &g_fwp_reg_callouts;
       cur = cur->Flink) {
    FWP_REG_CALLOUT *ex = CONTAINING_RECORD(cur, FWP_REG_CALLOUT, Links);
    if (ex->Id == id) {
      RemoveEntryList(&ex->Links);
      found = ex;
      break;
    }
  }
  KeReleaseSpinLock(&g_fwp_lock, irql);
  if (!found)
    return STATUS_FWP_CALLOUT_NOT_FOUND_;
  ExFreePool(found);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwps_callout_unregister_by_key(const GUID *key)
{
  if (!key)
    return STATUS_FWP_NULL_POINTER_;
  fwp_ensure_init();
  FWP_REG_CALLOUT *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_fwp_lock, &irql);
  for (PLIST_ENTRY cur = g_fwp_reg_callouts.Flink; cur != &g_fwp_reg_callouts;
       cur = cur->Flink) {
    FWP_REG_CALLOUT *ex = CONTAINING_RECORD(cur, FWP_REG_CALLOUT, Links);
    if (fwp_guid_eq(&ex->Key, key)) {
      RemoveEntryList(&ex->Links);
      found = ex;
      break;
    }
  }
  KeReleaseSpinLock(&g_fwp_lock, irql);
  if (!found)
    return STATUS_FWP_CALLOUT_NOT_FOUND_;
  ExFreePool(found);
  return STATUS_SUCCESS;
}

static const MIME_SYSIMAGE_CALL g_fwp_sys_calls[] = {
  {"fwpkclnt.sys", "FwpmBfeStateGet0", fwp_bfe_state_get, nullptr},
  {"fwpkclnt.sys", "FwppBfeStateGetResetCount0", fwp_bfe_reset_count, nullptr},
  {"fwpkclnt.sys", "FwpmBfeStateSubscribeChanges0", fwp_bfe_subscribe, nullptr},
  {"fwpkclnt.sys", "FwpmBfeStateSubscribeChangesWithoutDevice0",
   fwp_bfe_subscribe_no_device, nullptr},
  {"fwpkclnt.sys", "FwpmBfeStateUnsubscribeChanges0", fwp_bfe_unsubscribe,
   nullptr},
  {"fwpkclnt.sys", "FwpmFreeMemory0", fwp_free_memory, nullptr},
  {"fwpkclnt.sys", "FwpsFreeMemory0", fwps_free_memory, nullptr},
  {"fwpkclnt.sys", "FwpmEngineOpen0", fwp_engine_open, nullptr},
  {"fwpkclnt.sys", "FwpmEngineClose0", fwp_engine_close, nullptr},
  {"fwpkclnt.sys", "FwpmEngineGetOption0", fwp_engine_get_option, nullptr},
  {"fwpkclnt.sys", "FwpmEngineSetOption0", fwp_engine_set_option, nullptr},
  {"fwpkclnt.sys", "FwpmTransactionBegin0", fwp_txn_begin, nullptr},
  {"fwpkclnt.sys", "FwpmTransactionCommit0", fwp_txn_commit, nullptr},
  {"fwpkclnt.sys", "FwpmTransactionAbort0", fwp_txn_abort, nullptr},

  {"fwpkclnt.sys", "FwpmFilterCreateEnumHandle0", fwp_create_enum_filter,
   nullptr},
  {"fwpkclnt.sys", "FwpmFilterEnum0", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmFilterDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmFilterGetById0", fwp_filter_get_by_id, nullptr},
  {"fwpkclnt.sys", "FwpmFilterGetByKey0", fwp_filter_get_by_key, nullptr},
  {"fwpkclnt.sys", "FwpmFilterAdd0", fwp_filter_add, nullptr},
  {"fwpkclnt.sys", "FwpmFilterDeleteById0", fwp_filter_del_by_id, nullptr},
  {"fwpkclnt.sys", "FwpmFilterDeleteByKey0", fwp_filter_del_by_key, nullptr},

  {"fwpkclnt.sys", "FwpmCalloutCreateEnumHandle0", fwp_create_enum_callout,
   nullptr},
  {"fwpkclnt.sys", "FwpmCalloutEnum0", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutGetById0", fwp_callout_get_by_id, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutGetByKey0", fwp_callout_get_by_key, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutAdd0", fwp_callout_add, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutDeleteById0", fwp_callout_del_by_id, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutDeleteByKey0", fwp_callout_del_by_key, nullptr},

  {"fwpkclnt.sys", "FwpmProviderCreateEnumHandle0", fwp_create_enum_provider,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderEnum0", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmProviderDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmProviderGetByKey0", fwp_provider_get_by_key, nullptr},
  {"fwpkclnt.sys", "FwpmProviderAdd0", fwp_provider_add, nullptr},
  {"fwpkclnt.sys", "FwpmProviderDeleteByKey0", fwp_provider_del_by_key,
   nullptr},

  {"fwpkclnt.sys", "FwpmSubLayerCreateEnumHandle0", fwp_create_enum_sublayer,
   nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerEnum0", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerGetByKey0", fwp_sublayer_get_by_key, nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerAdd0", fwp_sublayer_add, nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerDeleteByKey0", fwp_sublayer_del_by_key,
   nullptr},

  {"fwpkclnt.sys", "FwpmLayerCreateEnumHandle0", fwp_create_enum_layer,
   nullptr},
  {"fwpkclnt.sys", "FwpmLayerEnum0", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmLayerDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmLayerGetById0", fwp_layer_get_by_id, nullptr},
  {"fwpkclnt.sys", "FwpmLayerGetByKey0", fwp_layer_get_by_key, nullptr},

  {"fwpkclnt.sys", "FwpmProviderContextCreateEnumHandle0",
   fwp_create_enum_pctx, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextEnum0", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextEnum1", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextEnum2", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextEnum3", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextDestroyEnumHandle0", fwp_destroy_enum,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetById0", fwp_pctx_get_by_id, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetById1", fwp_pctx_get_by_id, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetById2", fwp_pctx_get_by_id, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetById3", fwp_pctx_get_by_id, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetByKey0", fwp_pctx_get_by_key,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetByKey1", fwp_pctx_get_by_key,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetByKey2", fwp_pctx_get_by_key,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetByKey3", fwp_pctx_get_by_key,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextAdd0", fwp_pctx_add, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextAdd1", fwp_pctx_add, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextAdd2", fwp_pctx_add, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextAdd3", fwp_pctx_add, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextDeleteById0", fwp_pctx_del_by_id,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextDeleteByKey0", fwp_pctx_del_by_key,
   nullptr},

  {"fwpkclnt.sys", "FwpmConnectionCreateEnumHandle0", fwp_create_enum_empty,
   nullptr},
  {"fwpkclnt.sys", "FwpmConnectionEnum0", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmConnectionDestroyEnumHandle0", fwp_destroy_enum,
   nullptr},
  {"fwpkclnt.sys", "FwpmConnectionGetById0", fwp_get_generic_not_found,
   nullptr},

  {"fwpkclnt.sys", "FwpmSessionCreateEnumHandle0", fwp_create_enum_empty,
   nullptr},
  {"fwpkclnt.sys", "FwpmSessionEnum0", fwp_enum_table, nullptr},
  {"fwpkclnt.sys", "FwpmSessionDestroyEnumHandle0", fwp_destroy_enum, nullptr},

  {"fwpkclnt.sys", "FwpsCalloutRegister0", fwps_callout_register, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutRegister1", fwps_callout_register, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutRegister2", fwps_callout_register, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutRegister3", fwps_callout_register, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutRegisterWithoutDevice0",
   fwps_callout_register_no_dev, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutUnregisterById0", fwps_callout_unregister_by_id,
   nullptr},
  {"fwpkclnt.sys", "FwpsCalloutUnregisterByKey0",
   fwps_callout_unregister_by_key, nullptr},
};

#define IOCTL_FWP_BFE_STATE_GET 0x00124000u
#define IOCTL_FWP_TXN_BEGIN     0x00124004u
#define IOCTL_FWP_TXN_COMMIT    0x00124008u
#define IOCTL_FWP_TXN_ABORT     0x0012400Cu
#define IOCTL_FWP_ADD           0x00124010u
#define IOCTL_FWP_DELETE_BY_KEY 0x00124014u
#define IOCTL_FWP_DELETE_BY_ID  0x00124018u
#define IOCTL_FWP_GET_BY_KEY    0x0012401Cu
#define IOCTL_FWP_GET_BY_ID     0x00124020u
#define IOCTL_FWP_ENUM_CREATE   0x00124024u
#define IOCTL_FWP_ENUM_NEXT     0x00124028u
#define IOCTL_FWP_ENUM_DESTROY  0x0012402Cu
#define IOCTL_FWP_ENGINE_OPT    0x00124030u

typedef struct _FWP_WIRE_COND {
  GUID FieldKey;
  ULONG MatchType;
  ULONG ValueType;
  ULONG64 Value;
} FWP_WIRE_COND;

typedef struct _FWP_WIRE_OBJ {
  ULONG TotalSize;
  ULONG Kind;
  GUID Key;
  ULONG64 Id;
  ULONG Flags;
  ULONG WeightType;
  ULONG64 WeightVal;
  USHORT SubLayerWeight;
  USHORT HasProviderKey;
  ULONG ActionType;
  GUID ProviderKey;
  GUID LayerKey;
  GUID SubLayerKey;
  GUID ActionFilterType;
  GUID ProviderContextKey;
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

typedef struct _FWP_WIRE_ADD_OUT {
  ULONG64 Id;
  GUID Key;
} FWP_WIRE_ADD_OUT;

typedef struct _FWP_WIRE_KEY_REQ {
  ULONG Kind;
  ULONG Pad;
  GUID Key;
} FWP_WIRE_KEY_REQ;

typedef struct _FWP_WIRE_ID_REQ {
  ULONG Kind;
  ULONG Pad;
  ULONG64 Id;
} FWP_WIRE_ID_REQ;

typedef struct _FWP_WIRE_ENUM_CREATE_REQ {
  ULONG Kind;
  ULONG Flags;
  GUID LayerKey;
} FWP_WIRE_ENUM_CREATE_REQ;

typedef struct _FWP_WIRE_ENUM_NEXT_REQ {
  ULONG EnumId;
  ULONG Requested;
} FWP_WIRE_ENUM_NEXT_REQ;

typedef struct _FWP_WIRE_ENUM_NEXT_HDR {
  ULONG Count;
  ULONG Pad;
} FWP_WIRE_ENUM_NEXT_HDR;

typedef struct _FWP_WIRE_OPT_REQ {
  ULONG IsSet;
  ULONG Option;
  ULONG Type;
  ULONG Pad;
  ULONG64 Value;
} FWP_WIRE_OPT_REQ;

static SIZE_T fwp_record_wire_size(const FWP_RECORD *r)
{
  const FWPM_DISPLAY_DATA0_K *dd = nullptr;
  const FWP_BYTE_BLOB_K *pdata = nullptr;
  PCWSTR svc = nullptr;
  ULONG conds = 0;

  if (r->Kind == FWP_KIND_PROVIDER) {
    const FWPM_PROVIDER0_K *o = (const FWPM_PROVIDER0_K *)r->Blob;
    dd = &o->DisplayData;
    pdata = &o->ProviderData;
    svc = o->ServiceName;
  }
  else if (r->Kind == FWP_KIND_SUBLAYER) {
    const FWPM_SUBLAYER0_K *o = (const FWPM_SUBLAYER0_K *)r->Blob;
    dd = &o->DisplayData;
    pdata = &o->ProviderData;
  }
  else if (r->Kind == FWP_KIND_CALLOUT) {
    const FWPM_CALLOUT0_K *o = (const FWPM_CALLOUT0_K *)r->Blob;
    dd = &o->DisplayData;
    pdata = &o->ProviderData;
  }
  else if (r->Kind == FWP_KIND_FILTER) {
    const FWPM_FILTER0_K *o = (const FWPM_FILTER0_K *)r->Blob;
    dd = &o->DisplayData;
    pdata = &o->ProviderData;
    conds = o->NumFilterConditions;
  }
  else {
    const FWPM_PROVIDER_CONTEXT0_K *o =
      (const FWPM_PROVIDER_CONTEXT0_K *)r->Blob;
    dd = &o->DisplayData;
    pdata = &o->ProviderData;
  }

  SIZE_T name_sz = dd ? fwp_wstr_bytes(dd->Name) : 0;
  SIZE_T desc_sz = dd ? fwp_wstr_bytes(dd->Description) : 0;
  SIZE_T svc_sz = fwp_wstr_bytes(svc);
  SIZE_T data_sz = (pdata && pdata->Data) ? pdata->Size : 0;
  SIZE_T cond_sz = (SIZE_T)conds * sizeof(FWP_WIRE_COND);
  return fwp_align8(sizeof(FWP_WIRE_OBJ)) + fwp_align8(name_sz) +
         fwp_align8(desc_sz) + fwp_align8(svc_sz) + fwp_align8(data_sz) +
         fwp_align8(cond_sz);
}

static SIZE_T fwp_record_write_wire(const FWP_RECORD *r, UCHAR *dst)
{
  SIZE_T total = fwp_record_wire_size(r);
  memset(dst, 0, total);
  FWP_WIRE_OBJ *w = (FWP_WIRE_OBJ *)dst;
  w->TotalSize = (ULONG)total;
  w->Kind = r->Kind;
  w->Key = r->Key;
  w->Id = r->Id;

  const FWPM_DISPLAY_DATA0_K *dd = nullptr;
  const GUID *pkey = nullptr;
  const FWP_BYTE_BLOB_K *pdata = nullptr;
  PCWSTR svc = nullptr;
  ULONG conds = 0;
  const FWPM_FILTER_CONDITION0_K *cond_arr = nullptr;

  if (r->Kind == FWP_KIND_PROVIDER) {
    const FWPM_PROVIDER0_K *o = (const FWPM_PROVIDER0_K *)r->Blob;
    dd = &o->DisplayData;
    w->Flags = o->Flags;
    pdata = &o->ProviderData;
    svc = o->ServiceName;
  }
  else if (r->Kind == FWP_KIND_SUBLAYER) {
    const FWPM_SUBLAYER0_K *o = (const FWPM_SUBLAYER0_K *)r->Blob;
    dd = &o->DisplayData;
    w->Flags = o->Flags;
    pkey = o->ProviderKey;
    pdata = &o->ProviderData;
    w->SubLayerWeight = o->Weight;
  }
  else if (r->Kind == FWP_KIND_CALLOUT) {
    const FWPM_CALLOUT0_K *o = (const FWPM_CALLOUT0_K *)r->Blob;
    dd = &o->DisplayData;
    w->Flags = o->Flags;
    pkey = o->ProviderKey;
    pdata = &o->ProviderData;
    w->LayerKey = o->ApplicableLayer;
  }
  else if (r->Kind == FWP_KIND_FILTER) {
    const FWPM_FILTER0_K *o = (const FWPM_FILTER0_K *)r->Blob;
    dd = &o->DisplayData;
    w->Flags = o->Flags;
    pkey = o->ProviderKey;
    pdata = &o->ProviderData;
    w->LayerKey = o->LayerKey;
    w->SubLayerKey = o->SubLayerKey;
    w->WeightType = o->Weight.Type;
    w->WeightVal = o->Weight.Value;
    w->ActionType = o->Action.Type;
    w->ActionFilterType = o->Action.FilterType;
    w->ProviderContextKey = o->ProviderContextKey;
    conds = o->NumFilterConditions;
    cond_arr = o->FilterCondition;
  }
  else {
    const FWPM_PROVIDER_CONTEXT0_K *o =
      (const FWPM_PROVIDER_CONTEXT0_K *)r->Blob;
    dd = &o->DisplayData;
    w->Flags = o->Flags;
    pkey = o->ProviderKey;
    pdata = &o->ProviderData;
    w->PctxType = o->Type;
  }

  if (pkey) {
    w->HasProviderKey = 1u;
    w->ProviderKey = *pkey;
  }

  SIZE_T pos = fwp_align8(sizeof(FWP_WIRE_OBJ));
  SIZE_T name_sz = dd ? fwp_wstr_bytes(dd->Name) : 0;
  if (name_sz) {
    w->NameOff = (ULONG)pos;
    w->NameBytes = (ULONG)name_sz;
    memcpy(dst + pos, dd->Name, name_sz);
    pos += fwp_align8(name_sz);
  }
  SIZE_T desc_sz = dd ? fwp_wstr_bytes(dd->Description) : 0;
  if (desc_sz) {
    w->DescOff = (ULONG)pos;
    w->DescBytes = (ULONG)desc_sz;
    memcpy(dst + pos, dd->Description, desc_sz);
    pos += fwp_align8(desc_sz);
  }
  SIZE_T svc_sz = fwp_wstr_bytes(svc);
  if (svc_sz) {
    w->SvcOff = (ULONG)pos;
    w->SvcBytes = (ULONG)svc_sz;
    memcpy(dst + pos, svc, svc_sz);
    pos += fwp_align8(svc_sz);
  }
  SIZE_T data_sz = (pdata && pdata->Data) ? pdata->Size : 0;
  if (data_sz) {
    w->DataOff = (ULONG)pos;
    w->DataBytes = (ULONG)data_sz;
    memcpy(dst + pos, pdata->Data, data_sz);
    pos += fwp_align8(data_sz);
  }
  if (conds && cond_arr) {
    w->NumConditions = conds;
    w->CondOff = (ULONG)pos;
    w->CondBytes = (ULONG)(conds * sizeof(FWP_WIRE_COND));
    FWP_WIRE_COND *wc = (FWP_WIRE_COND *)(dst + pos);
    for (ULONG i = 0; i < conds; i++) {
      wc[i].FieldKey = cond_arr[i].FieldKey;
      wc[i].MatchType = cond_arr[i].MatchType;
      wc[i].ValueType = cond_arr[i].ConditionValue.Type;
      wc[i].Value = cond_arr[i].ConditionValue.Value;
    }
  }
  return total;
}

static SIZE_T fwp_layer_wire_size(const FWP_BUILTIN_LAYER *l)
{
  return fwp_align8(sizeof(FWP_WIRE_OBJ)) +
         fwp_align8(fwp_wstr_bytes(l->Name)) +
         fwp_align8(fwp_wstr_bytes(l->Description));
}

static SIZE_T fwp_layer_write_wire(const FWP_BUILTIN_LAYER *l, UCHAR *dst)
{
  SIZE_T total = fwp_layer_wire_size(l);
  memset(dst, 0, total);
  FWP_WIRE_OBJ *w = (FWP_WIRE_OBJ *)dst;
  w->TotalSize = (ULONG)total;
  w->Kind = FWP_KIND_LAYER;
  w->Key = l->LayerKey;
  w->Id = l->LayerId;
  w->Flags = l->Flags;
  w->SubLayerKey = l->DefaultSubLayerKey;
  SIZE_T pos = fwp_align8(sizeof(FWP_WIRE_OBJ));
  SIZE_T name_sz = fwp_wstr_bytes(l->Name);
  if (name_sz) {
    w->NameOff = (ULONG)pos;
    w->NameBytes = (ULONG)name_sz;
    memcpy(dst + pos, l->Name, name_sz);
    pos += fwp_align8(name_sz);
  }
  SIZE_T desc_sz = fwp_wstr_bytes(l->Description);
  if (desc_sz) {
    w->DescOff = (ULONG)pos;
    w->DescBytes = (ULONG)desc_sz;
    memcpy(dst + pos, l->Description, desc_sz);
  }
  return total;
}

static BOOLEAN fwp_wire_slice_ok(ULONG off, ULONG len, ULONG total)
{
  if (!len) {
    return TRUE;
  }
  return off >= sizeof(FWP_WIRE_OBJ) && off <= total && len <= total - off;
}

static PWSTR fwp_wire_dup_wstr(const UCHAR *base, ULONG off, ULONG bytes)
{
  if (!bytes || (bytes & 1u) != 0 || bytes > 4096u) {
    return nullptr;
  }
  PWSTR s = ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes + sizeof(WCHAR), FWP_TAG);
  if (!s) {
    return nullptr;
  }
  memcpy(s, base + off, bytes);
  s[bytes / sizeof(WCHAR)] = 0;
  return s;
}

static NTSTATUS fwp_ioctl_add(
  FWP_ENGINE *e,
  const UCHAR *in_buf,
  ULONG in_len,
  FWP_WIRE_ADD_OUT *out
)
{
  if (in_len < sizeof(FWP_WIRE_OBJ)) {
    return STATUS_FWP_INVALID_PARAMETER_;
  }
  const FWP_WIRE_OBJ *w = (const FWP_WIRE_OBJ *)in_buf;
  if (w->Kind >= FWP_KIND_COUNT) {
    return STATUS_FWP_INVALID_PARAMETER_;
  }
  if (!fwp_wire_slice_ok(w->NameOff, w->NameBytes, in_len) ||
      !fwp_wire_slice_ok(w->DescOff, w->DescBytes, in_len) ||
      !fwp_wire_slice_ok(w->SvcOff, w->SvcBytes, in_len) ||
      !fwp_wire_slice_ok(w->DataOff, w->DataBytes, in_len) ||
      !fwp_wire_slice_ok(w->CondOff, w->CondBytes, in_len)) {
    return STATUS_FWP_INVALID_PARAMETER_;
  }

  PWSTR name = fwp_wire_dup_wstr(in_buf, w->NameOff, w->NameBytes);
  PWSTR desc = fwp_wire_dup_wstr(in_buf, w->DescOff, w->DescBytes);
  PWSTR svc = fwp_wire_dup_wstr(in_buf, w->SvcOff, w->SvcBytes);
  GUID pkey = w->ProviderKey;
  GUID *pkey_ptr = w->HasProviderKey ? &pkey : nullptr;
  PUCHAR pdata = w->DataBytes ? (PUCHAR)(in_buf + w->DataOff) : nullptr;
  FWPM_FILTER_CONDITION0_K *conds = nullptr;
  ULONG cond_cnt = w->NumConditions;
  if (cond_cnt > 64u) {
    cond_cnt = 64u;
  }
  if (cond_cnt && w->CondBytes >= cond_cnt * sizeof(FWP_WIRE_COND)) {
    conds = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, cond_cnt * sizeof(*conds), FWP_TAG
    );
    if (conds) {
      const FWP_WIRE_COND *wc = (const FWP_WIRE_COND *)(in_buf + w->CondOff);
      for (ULONG i = 0; i < cond_cnt; i++) {
        conds[i].FieldKey = wc[i].FieldKey;
        conds[i].MatchType = wc[i].MatchType;
        conds[i].Pad = 0;
        conds[i].ConditionValue.Type = wc[i].ValueType;
        conds[i].ConditionValue.Pad = 0;
        conds[i].ConditionValue.Value = wc[i].Value;
      }
    }
  }
  else {
    cond_cnt = 0;
  }

  ULONG64 id = 0;
  NTSTATUS st = STATUS_FWP_INVALID_PARAMETER_;
  if (w->Kind == FWP_KIND_PROVIDER) {
    FWPM_PROVIDER0_K o;
    memset(&o, 0, sizeof(o));
    o.ProviderKey = w->Key;
    o.DisplayData.Name = name;
    o.DisplayData.Description = desc;
    o.Flags = w->Flags;
    o.ProviderData.Size = w->DataBytes;
    o.ProviderData.Data = pdata;
    o.ServiceName = svc;
    st = fwp_add_common((HANDLE)e, FWP_KIND_PROVIDER, &o, &id);
  }
  else if (w->Kind == FWP_KIND_SUBLAYER) {
    FWPM_SUBLAYER0_K o;
    memset(&o, 0, sizeof(o));
    o.SubLayerKey = w->Key;
    o.DisplayData.Name = name;
    o.DisplayData.Description = desc;
    o.Flags = w->Flags;
    o.ProviderKey = pkey_ptr;
    o.ProviderData.Size = w->DataBytes;
    o.ProviderData.Data = pdata;
    o.Weight = w->SubLayerWeight;
    st = fwp_add_common((HANDLE)e, FWP_KIND_SUBLAYER, &o, &id);
  }
  else if (w->Kind == FWP_KIND_CALLOUT) {
    FWPM_CALLOUT0_K o;
    memset(&o, 0, sizeof(o));
    o.CalloutKey = w->Key;
    o.DisplayData.Name = name;
    o.DisplayData.Description = desc;
    o.Flags = w->Flags;
    o.ProviderKey = pkey_ptr;
    o.ProviderData.Size = w->DataBytes;
    o.ProviderData.Data = pdata;
    o.ApplicableLayer = w->LayerKey;
    st = fwp_add_common((HANDLE)e, FWP_KIND_CALLOUT, &o, &id);
  }
  else if (w->Kind == FWP_KIND_FILTER) {
    FWPM_FILTER0_K o;
    memset(&o, 0, sizeof(o));
    o.FilterKey = w->Key;
    o.DisplayData.Name = name;
    o.DisplayData.Description = desc;
    o.Flags = w->Flags;
    o.ProviderKey = pkey_ptr;
    o.ProviderData.Size = w->DataBytes;
    o.ProviderData.Data = pdata;
    o.LayerKey = w->LayerKey;
    o.SubLayerKey = w->SubLayerKey;
    o.Weight.Type = w->WeightType;
    o.Weight.Value = w->WeightVal;
    o.NumFilterConditions = cond_cnt;
    o.FilterCondition = conds;
    o.Action.Type = w->ActionType;
    o.Action.FilterType = w->ActionFilterType;
    o.ProviderContextKey = w->ProviderContextKey;
    st = fwp_add_common((HANDLE)e, FWP_KIND_FILTER, &o, &id);
  }
  else {
    FWPM_PROVIDER_CONTEXT0_K o;
    memset(&o, 0, sizeof(o));
    o.ProviderContextKey = w->Key;
    o.DisplayData.Name = name;
    o.DisplayData.Description = desc;
    o.Flags = w->Flags;
    o.ProviderKey = pkey_ptr;
    o.ProviderData.Size = w->DataBytes;
    o.ProviderData.Data = pdata;
    o.Type = w->PctxType;
    st = fwp_add_common((HANDLE)e, FWP_KIND_PCTX, &o, &id);
  }

  if (name) {
    ExFreePool(name);
  }
  if (desc) {
    ExFreePool(desc);
  }
  if (svc) {
    ExFreePool(svc);
  }
  if (conds) {
    ExFreePool(conds);
  }

  if (NT_SUCCESS(st)) {
    out->Id = id;
    out->Key = w->Key;
    if (fwp_guid_zero(&out->Key)) {
      fwp_synth_guid(&out->Key, w->Kind, id);
    }
  }
  return st;
}

static BOOLEAN fwp_record_matches_layer(
  const FWP_RECORD *r,
  const GUID *layer_key
)
{
  if (fwp_guid_zero(layer_key)) {
    return TRUE;
  }
  if (r->Kind == FWP_KIND_FILTER) {
    const FWPM_FILTER0_K *o = (const FWPM_FILTER0_K *)r->Blob;
    return fwp_guid_eq(&o->LayerKey, layer_key);
  }
  if (r->Kind == FWP_KIND_CALLOUT) {
    const FWPM_CALLOUT0_K *o = (const FWPM_CALLOUT0_K *)r->Blob;
    return fwp_guid_eq(&o->ApplicableLayer, layer_key);
  }
  return TRUE;
}

static NTSTATUS fwp_complete_irp(PIRP irp, NTSTATUS status, ULONG_PTR info)
{
  irp->IoStatus.Status = status;
  irp->IoStatus.Information = info;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static NTSTATUS NTAPI fwp_irp_create(PDEVICE_OBJECT dev, PIRP irp)
{
  (void)dev;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  HANDLE eng = nullptr;
  NTSTATUS st = fwp_engine_open(nullptr, 0, nullptr, nullptr, &eng);
  if (NT_SUCCESS(st)) {
    stack->FileObject->FsContext = eng;
  }
  return fwp_complete_irp(irp, st, 0);
}

static NTSTATUS NTAPI fwp_irp_cleanup(PDEVICE_OBJECT dev, PIRP irp)
{
  (void)dev;
  return fwp_complete_irp(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI fwp_irp_close(PDEVICE_OBJECT dev, PIRP irp)
{
  (void)dev;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  HANDLE eng = stack->FileObject->FsContext;
  stack->FileObject->FsContext = nullptr;
  if (eng) {
    fwp_engine_close(eng);
  }
  return fwp_complete_irp(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI fwp_irp_ioctl(PDEVICE_OBJECT dev, PIRP irp)
{
  (void)dev;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  FWP_ENGINE *e = fwp_engine_check(stack->FileObject->FsContext);
  ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
  ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
  PUCHAR buf = (PUCHAR)irp->AssociatedIrp.SystemBuffer;

  if (code == IOCTL_FWP_BFE_STATE_GET) {
    if (!buf || out_len < sizeof(ULONG)) {
      return fwp_complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
    }
    ULONG st = FWPM_SERVICE_RUNNING;
    memcpy(buf, &st, sizeof(st));
    return fwp_complete_irp(irp, STATUS_SUCCESS, sizeof(st));
  }
  if (!e) {
    return fwp_complete_irp(irp, STATUS_INVALID_HANDLE, 0);
  }

  switch (code) {
    case IOCTL_FWP_TXN_BEGIN: {
      ULONG flags = 0;
      if (buf && in_len >= sizeof(ULONG)) {
        memcpy(&flags, buf, sizeof(flags));
      }
      return fwp_complete_irp(irp, fwp_txn_begin((HANDLE)e, flags), 0);
    }
    case IOCTL_FWP_TXN_COMMIT:
      return fwp_complete_irp(irp, fwp_txn_commit((HANDLE)e), 0);
    case IOCTL_FWP_TXN_ABORT:
      return fwp_complete_irp(irp, fwp_txn_abort((HANDLE)e), 0);
    case IOCTL_FWP_ADD: {
      if (!buf || out_len < sizeof(FWP_WIRE_ADD_OUT)) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      FWP_WIRE_ADD_OUT add_out;
      memset(&add_out, 0, sizeof(add_out));
      NTSTATUS st = fwp_ioctl_add(e, buf, in_len, &add_out);
      if (!NT_SUCCESS(st)) {
        return fwp_complete_irp(irp, st, 0);
      }
      memcpy(buf, &add_out, sizeof(add_out));
      return fwp_complete_irp(irp, STATUS_SUCCESS, sizeof(add_out));
    }
    case IOCTL_FWP_DELETE_BY_KEY: {
      if (!buf || in_len < sizeof(FWP_WIRE_KEY_REQ)) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      FWP_WIRE_KEY_REQ req;
      memcpy(&req, buf, sizeof(req));
      if (req.Kind >= FWP_KIND_COUNT) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      return fwp_complete_irp(
        irp, fwp_delete_common((HANDLE)e, req.Kind, &req.Key, 0, TRUE), 0
      );
    }
    case IOCTL_FWP_DELETE_BY_ID: {
      if (!buf || in_len < sizeof(FWP_WIRE_ID_REQ)) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      FWP_WIRE_ID_REQ req;
      memcpy(&req, buf, sizeof(req));
      if (req.Kind >= FWP_KIND_COUNT) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      return fwp_complete_irp(
        irp, fwp_delete_common((HANDLE)e, req.Kind, nullptr, req.Id, FALSE), 0
      );
    }
    case IOCTL_FWP_GET_BY_KEY:
    case IOCTL_FWP_GET_BY_ID: {
      BOOLEAN by_key = code == IOCTL_FWP_GET_BY_KEY;
      ULONG kind = 0;
      GUID key = {};
      ULONG64 id = 0;
      if (by_key) {
        if (!buf || in_len < sizeof(FWP_WIRE_KEY_REQ)) {
          return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
        }
        FWP_WIRE_KEY_REQ req;
        memcpy(&req, buf, sizeof(req));
        kind = req.Kind;
        key = req.Key;
      }
      else {
        if (!buf || in_len < sizeof(FWP_WIRE_ID_REQ)) {
          return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
        }
        FWP_WIRE_ID_REQ req;
        memcpy(&req, buf, sizeof(req));
        kind = req.Kind;
        id = req.Id;
      }

      if (kind == FWP_KIND_LAYER) {
        const FWP_BUILTIN_LAYER *found = nullptr;
        for (ULONG i = 0; i < RTL_NUMBER_OF(g_fwp_layers); i++) {
          if ((by_key && fwp_guid_eq(&g_fwp_layers[i].LayerKey, &key)) ||
              (!by_key && g_fwp_layers[i].LayerId == id)) {
            found = &g_fwp_layers[i];
            break;
          }
        }
        if (!found) {
          return fwp_complete_irp(irp, STATUS_FWP_LAYER_NOT_FOUND_, 0);
        }
        SIZE_T need = fwp_layer_wire_size(found);
        if (out_len < need) {
          if (out_len >= sizeof(ULONG)) {
            ULONG need32 = (ULONG)need;
            memcpy(buf, &need32, sizeof(need32));
            return fwp_complete_irp(irp, STATUS_BUFFER_TOO_SMALL, sizeof(need32));
          }
          return fwp_complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        fwp_layer_write_wire(found, buf);
        return fwp_complete_irp(irp, STATUS_SUCCESS, need);
      }

      if (kind >= FWP_KIND_COUNT) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      fwp_ensure_init();
      NTSTATUS st = fwp_not_found_for(kind);
      ULONG_PTR info = 0;
      KIRQL irql;
      KeAcquireSpinLock(&g_fwp_lock, &irql);
      for (PLIST_ENTRY cur = g_fwp_tables[kind].Flink;
           cur != &g_fwp_tables[kind]; cur = cur->Flink) {
        FWP_RECORD *r = CONTAINING_RECORD(cur, FWP_RECORD, Links);
        if (!fwp_visible(r, e)) {
          continue;
        }
        if ((by_key && fwp_guid_eq(&r->Key, &key)) ||
            (!by_key && r->Id == id)) {
          SIZE_T need = fwp_record_wire_size(r);
          if (out_len < need) {
            st = STATUS_BUFFER_TOO_SMALL;
            if (out_len >= sizeof(ULONG)) {
              ULONG need32 = (ULONG)need;
              memcpy(buf, &need32, sizeof(need32));
              info = sizeof(need32);
            }
          }
          else {
            fwp_record_write_wire(r, buf);
            st = STATUS_SUCCESS;
            info = need;
          }
          break;
        }
      }
      KeReleaseSpinLock(&g_fwp_lock, irql);
      return fwp_complete_irp(irp, st, info);
    }
    case IOCTL_FWP_ENUM_CREATE: {
      if (!buf || in_len < sizeof(FWP_WIRE_ENUM_CREATE_REQ) ||
          out_len < sizeof(ULONG)) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      FWP_WIRE_ENUM_CREATE_REQ req;
      memcpy(&req, buf, sizeof(req));
      FWP_USER_ENUM *en =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*en), FWP_TAG);
      if (!en) {
        return fwp_complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
      }
      memset(en, 0, sizeof(*en));
      en->Kind = req.Kind;
      en->Cursor = 0;
      en->FilterLayerKey = req.LayerKey;
      fwp_ensure_init();
      KIRQL irql;
      KeAcquireSpinLock(&g_fwp_lock, &irql);
      en->Id = e->NextEnumId++;
      if (!en->Id) {
        en->Id = e->NextEnumId++;
      }
      ULONG eid = en->Id;
      InsertTailList(&e->UserEnums, &en->Links);
      KeReleaseSpinLock(&g_fwp_lock, irql);
      memcpy(buf, &eid, sizeof(eid));
      return fwp_complete_irp(irp, STATUS_SUCCESS, sizeof(eid));
    }
    case IOCTL_FWP_ENUM_DESTROY: {
      if (!buf || in_len < sizeof(ULONG)) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      ULONG eid = 0;
      memcpy(&eid, buf, sizeof(eid));
      fwp_ensure_init();
      FWP_USER_ENUM *found = nullptr;
      KIRQL irql;
      KeAcquireSpinLock(&g_fwp_lock, &irql);
      for (PLIST_ENTRY cur = e->UserEnums.Flink; cur != &e->UserEnums;
           cur = cur->Flink) {
        FWP_USER_ENUM *en = CONTAINING_RECORD(cur, FWP_USER_ENUM, Links);
        if (en->Id == eid) {
          RemoveEntryList(&en->Links);
          found = en;
          break;
        }
      }
      KeReleaseSpinLock(&g_fwp_lock, irql);
      if (found) {
        ExFreePool(found);
        return fwp_complete_irp(irp, STATUS_SUCCESS, 0);
      }
      return fwp_complete_irp(irp, STATUS_FWP_INVALID_ENUMERATOR_, 0);
    }
    case IOCTL_FWP_ENUM_NEXT: {
      if (!buf || in_len < sizeof(FWP_WIRE_ENUM_NEXT_REQ) ||
          out_len < sizeof(FWP_WIRE_ENUM_NEXT_HDR)) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      FWP_WIRE_ENUM_NEXT_REQ req;
      memcpy(&req, buf, sizeof(req));
      fwp_ensure_init();
      FWP_WIRE_ENUM_NEXT_HDR hdr = {0, 0};
      NTSTATUS st = STATUS_SUCCESS;
      ULONG_PTR info = sizeof(hdr);
      KIRQL irql;
      KeAcquireSpinLock(&g_fwp_lock, &irql);
      FWP_USER_ENUM *en = nullptr;
      for (PLIST_ENTRY cur = e->UserEnums.Flink; cur != &e->UserEnums;
           cur = cur->Flink) {
        FWP_USER_ENUM *cand = CONTAINING_RECORD(cur, FWP_USER_ENUM, Links);
        if (cand->Id == req.EnumId) {
          en = cand;
          break;
        }
      }
      if (!en) {
        KeReleaseSpinLock(&g_fwp_lock, irql);
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_ENUMERATOR_, 0);
      }

      if (!req.Requested) {
        memcpy(buf, &hdr, sizeof(hdr));
        KeReleaseSpinLock(&g_fwp_lock, irql);
        return fwp_complete_irp(irp, STATUS_SUCCESS, sizeof(hdr));
      }

      SIZE_T pos = sizeof(FWP_WIRE_ENUM_NEXT_HDR);
      ULONG written = 0;
      if (en->Kind == FWP_KIND_LAYER) {
        ULONG total_layers = (ULONG)RTL_NUMBER_OF(g_fwp_layers);
        while (en->Cursor < total_layers && written < req.Requested) {
          const FWP_BUILTIN_LAYER *l = &g_fwp_layers[en->Cursor];
          SIZE_T sz = fwp_layer_wire_size(l);
          if (pos + sz > out_len) {
            if (!written) {
              ULONG need = (ULONG)(pos + sz);
              memcpy(buf, &need, sizeof(need));
              st = STATUS_BUFFER_TOO_SMALL;
              info = sizeof(need);
            }
            break;
          }
          fwp_layer_write_wire(l, buf + pos);
          pos += sz;
          en->Cursor++;
          written++;
        }
        if (NT_SUCCESS(st)) {
          hdr.Count = written;
          memcpy(buf, &hdr, sizeof(hdr));
          info = pos;
        }
        KeReleaseSpinLock(&g_fwp_lock, irql);
        return fwp_complete_irp(irp, st, info);
      }

      if (en->Kind >= FWP_KIND_COUNT) {
        memcpy(buf, &hdr, sizeof(hdr));
        KeReleaseSpinLock(&g_fwp_lock, irql);
        return fwp_complete_irp(irp, STATUS_SUCCESS, sizeof(hdr));
      }

      ULONG idx = 0;
      for (PLIST_ENTRY cur = g_fwp_tables[en->Kind].Flink;
           cur != &g_fwp_tables[en->Kind] && written < req.Requested;
           cur = cur->Flink) {
        FWP_RECORD *r = CONTAINING_RECORD(cur, FWP_RECORD, Links);
        if (!fwp_visible(r, e) ||
            !fwp_record_matches_layer(r, &en->FilterLayerKey)) {
          continue;
        }
        if (idx >= en->Cursor) {
          SIZE_T sz = fwp_record_wire_size(r);
          if (pos + sz > out_len) {
            if (!written) {
              ULONG need = (ULONG)(pos + sz);
              memcpy(buf, &need, sizeof(need));
              st = STATUS_BUFFER_TOO_SMALL;
              info = sizeof(need);
            }
            break;
          }
          fwp_record_write_wire(r, buf + pos);
          pos += sz;
          written++;
        }
        idx++;
      }
      if (NT_SUCCESS(st)) {
        en->Cursor += written;
        hdr.Count = written;
        memcpy(buf, &hdr, sizeof(hdr));
        info = pos;
      }
      KeReleaseSpinLock(&g_fwp_lock, irql);
      return fwp_complete_irp(irp, st, info);
    }
    case IOCTL_FWP_ENGINE_OPT: {
      if (!buf || in_len < sizeof(FWP_WIRE_OPT_REQ)) {
        return fwp_complete_irp(irp, STATUS_FWP_INVALID_PARAMETER_, 0);
      }
      FWP_WIRE_OPT_REQ req;
      memcpy(&req, buf, sizeof(req));
      if (req.IsSet) {
        return fwp_complete_irp(irp, STATUS_SUCCESS, 0);
      }
      if (out_len < sizeof(FWP_WIRE_OPT_REQ)) {
        return fwp_complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
      }
      req.Type = 3u;
      req.Value = 0;
      memcpy(buf, &req, sizeof(req));
      return fwp_complete_irp(irp, STATUS_SUCCESS, sizeof(req));
    }
    default:
      return fwp_complete_irp(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  }
}

static NTSTATUS NTAPI fwp_driver_entry(PDRIVER_OBJECT driver,
                                       PUNICODE_STRING registry)
{
  (void)registry;
  driver->MajorFunction[IRP_MJ_CREATE] = fwp_irp_create;
  driver->MajorFunction[IRP_MJ_CLEANUP] = fwp_irp_cleanup;
  driver->MajorFunction[IRP_MJ_CLOSE] = fwp_irp_close;
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = fwp_irp_ioctl;

  UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\WfpAle");
  PDEVICE_OBJECT dev = nullptr;
  return IoCreateDevice(
    driver, 0, &name, 0x00000012u, 0, FALSE, &dev
  );
}

void IopInitializeFwp(void)
{
  fwp_ensure_init();
  MiRegisterSystemImageCalls(g_fwp_sys_calls, RTL_NUMBER_OF(g_fwp_sys_calls));
  if (!NT_SUCCESS(IoCreateDriver(L"\\Driver\\WfpAle", fwp_driver_entry,
                                 nullptr))) {
    KiLogPrintf("fwp device failed to start");
  }
}
