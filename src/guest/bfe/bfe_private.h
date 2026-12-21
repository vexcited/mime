#ifndef MIME_BFE_PRIVATE_H
#define MIME_BFE_PRIVATE_H

#include <mime/ntapi.h>
#include <mime/win32/winbase.h>
#include <mime/win32/rpc.h>
#include <mime/win32/rpcndr.h>
#include <mime/win32/winsvc.h>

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

typedef struct FWPM_CALLOUT_ENUM_TEMPLATE0_U {
  FWP_GUID *providerKey;
  FWP_GUID layerKey;
} FWPM_CALLOUT_ENUM_TEMPLATE0_U;

typedef struct FWPM_FILTER_ENUM_TEMPLATE0_U {
  FWP_GUID *providerKey;
  FWP_GUID layerKey;
} FWPM_FILTER_ENUM_TEMPLATE0_U;

_Static_assert(sizeof(FWP_VALUE0_U) == 0x10, "FWP_VALUE0_U size");
_Static_assert(sizeof(FWPM_PROVIDER0_U) == 0x40, "FWPM_PROVIDER0_U size");
_Static_assert(sizeof(FWPM_SUBLAYER0_U) == 0x48, "FWPM_SUBLAYER0_U size");
_Static_assert(sizeof(FWPM_CALLOUT0_U) == 0x58, "FWPM_CALLOUT0_U size");
_Static_assert(sizeof(FWPM_FILTER0_U) == 0xc8, "FWPM_FILTER0_U size");
_Static_assert(
  sizeof(FWPM_PROVIDER_CONTEXT0_U) == 0x58,
  "FWPM_PROVIDER_CONTEXT0_U size"
);
_Static_assert(sizeof(FWPM_LAYER0_U) == 0x48, "FWPM_LAYER0_U size");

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

extern const unsigned char g_bfe_type_format[];
extern const unsigned char g_bfe_proc_format[];
extern const unsigned short g_bfe_fmt_offsets[198];
extern const NDR_EXPR_DESC g_bfe_expr_desc;
extern const COMM_FAULT_OFFSETS g_bfe_comm_fault_offsets[198];

extern RPC_SERVER_INTERFACE g_bfe_ifspec;

#endif
