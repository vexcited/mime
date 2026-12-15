#include "engine.h"

#define KRPC_POOL_TAG 'BcpR'
#define KRPC_BINDING_MAGIC 0x89ABCDEFu
#define KRPC_ASYNC_CALL_MAGIC 0x63797341u
#define KRPC_CCTX_MAGIC 0xFEDCBA98u
#define STATUS_PORT_CONNECTION_REFUSED ((NTSTATUS)0xC0000041L)

#define RPC_PROTSEQ_LRPC 3u
#define RPC_BHT_OBJECT_UUID_VALID 1u

#define ALPC_MSGFLG_SYNC_REQUEST 0x20000u
#define ALPC_ATTR_VIEW 0x40000000u
#define ALPC_VIEWFLG_RELEASE 0x40000u
#define ALPC_MAX_MESSAGE_LEN 0x1000u

#define LRPC_MSG_REQUEST 0ull
#define LRPC_MSG_BIND 1ull
#define LRPC_MSG_RESPONSE 3ull

#define LRPC_REQ_OBJECT_UUID 0x1u
#define LRPC_REQ_VIEW_PRESENT 0x4u
#define LRPC_RESP_VIEW_PRESENT 0x4u

#define LRPC_INLINE_MAX (ALPC_MAX_MESSAGE_LEN - 0x68u)

NTSYSAPI NTSTATUS NTAPI ExUuidCreate(UUID *uuid);
NTSYSAPI NTSTATUS NTAPI ZwClose(HANDLE handle);
NTSYSAPI NTSTATUS NTAPI ZwAlpcConnectPort(
  PHANDLE port_handle,
  PUNICODE_STRING port_name,
  POBJECT_ATTRIBUTES object_attributes,
  PVOID port_attributes,
  ULONG flags,
  PVOID required_server_sid,
  PVOID connection_message,
  PSIZE_T buffer_length,
  PVOID out_message_attributes,
  PVOID in_message_attributes,
  PLARGE_INTEGER timeout);
NTSYSAPI NTSTATUS NTAPI ZwAlpcSendWaitReceivePort(
  HANDLE port_handle,
  ULONG flags,
  PVOID send_message,
  PVOID send_attributes,
  PVOID receive_message,
  PSIZE_T buffer_length,
  PVOID receive_attributes,
  PLARGE_INTEGER timeout);
NTSYSAPI NTSTATUS NTAPI ZwAlpcDisconnectPort(
  HANDLE port_handle,
  ULONG flags);
NTSYSAPI NTSTATUS NTAPI ZwAlpcCreatePortSection(
  HANDLE port_handle,
  ULONG flags,
  HANDLE section_handle,
  SIZE_T section_size,
  PHANDLE alpc_section_handle,
  PSIZE_T actual_section_size);
NTSYSAPI NTSTATUS NTAPI ZwAlpcDeletePortSection(
  HANDLE port_handle,
  ULONG flags,
  HANDLE alpc_section_handle);
NTSYSAPI NTSTATUS NTAPI ZwAlpcCreateSectionView(
  HANDLE port_handle,
  ULONG flags,
  PVOID view_attributes);
NTSYSAPI NTSTATUS NTAPI ZwAlpcDeleteSectionView(
  HANDLE port_handle,
  ULONG flags,
  PVOID view_base);
NTSYSAPI NTSTATUS NTAPI AlpcInitializeMessageAttribute(
  ULONG attribute_flags,
  PULONG buffer,
  SIZE_T buffer_size,
  PSIZE_T required_buffer_size);
NTSYSAPI PVOID NTAPI AlpcGetMessageAttribute(
  PULONG buffer,
  ULONG attribute_flag);

typedef struct KRPC_ALPC_HEADER {
  USHORT DataLength;
  USHORT TotalLength;
  USHORT Type;
  USHORT DataInfoOffset;
  ULONG64 Process;
  ULONG64 Thread;
  ULONG MessageId;
  ULONG Pad;
  ULONG64 CallbackId;
} KRPC_ALPC_HEADER;
MIME_STATIC_ASSERT(sizeof(KRPC_ALPC_HEADER) == 0x28, "KRPC_ALPC_HEADER");

typedef struct KRPC_ALPC_QOS {
  ULONG Length;
  ULONG ImpersonationLevel;
  UCHAR ContextTrackingMode;
  UCHAR EffectiveOnly;
  USHORT Pad;
} KRPC_ALPC_QOS;

typedef struct KRPC_ALPC_PORT_ATTRS {
  ULONG Flags;
  KRPC_ALPC_QOS SecurityQos;
  SIZE_T MaxMessageLength;
  SIZE_T MemoryBandwidth;
  SIZE_T MaxPoolUsage;
  SIZE_T MaxSectionSize;
  SIZE_T MaxViewSize;
  SIZE_T MaxTotalSectionSize;
  ULONG DupObjectTypes;
  ULONG Reserved;
} KRPC_ALPC_PORT_ATTRS;
MIME_STATIC_ASSERT(sizeof(KRPC_ALPC_PORT_ATTRS) == 0x48, "ALPC_PORT_ATTRS");

typedef struct KRPC_ALPC_VIEW_ATTR {
  ULONG Flags;
  ULONG Pad;
  ULONG64 SectionHandle;
  PVOID ViewBase;
  SIZE_T ViewSize;
} KRPC_ALPC_VIEW_ATTR;

typedef struct LRPC_BIND_MESSAGE {
  KRPC_ALPC_HEADER Header;
  ULONG64 MessageType;
  ULONG Status;
  RPC_SYNTAX_IDENTIFIER Interface;
  ULONG TransferSyntaxSet;
  USHORT DceNdrContextId;
  USHORT Ndr64ContextId;
  USHORT FeatureContextId;
  USHORT Pad0;
  ULONG Flags;
  ULONG SequenceNumber;
  ULONG Pad1;
  ULONG64 ContextKey;
  ULONG64 Pad2;
} LRPC_BIND_MESSAGE;
MIME_FIELD_AT(LRPC_BIND_MESSAGE, MessageType, 0x28);
MIME_FIELD_AT(LRPC_BIND_MESSAGE, Status, 0x30);
MIME_FIELD_AT(LRPC_BIND_MESSAGE, Interface, 0x34);
MIME_FIELD_AT(LRPC_BIND_MESSAGE, TransferSyntaxSet, 0x48);
MIME_FIELD_AT(LRPC_BIND_MESSAGE, DceNdrContextId, 0x4C);
MIME_STATIC_ASSERT(sizeof(LRPC_BIND_MESSAGE) == 0x70, "LRPC_BIND_MESSAGE");

typedef struct LRPC_REQUEST_HEADER {
  KRPC_ALPC_HEADER Header;
  ULONG64 MessageType;
  ULONG Flags;
  ULONG CallId;
  ULONG BindingId;
  ULONG ProcNum;
  ULONG Pad0;
  ULONG Pad1;
  ULONG64 Reserved[2];
  GUID ObjectUuid;
} LRPC_REQUEST_HEADER;
MIME_FIELD_AT(LRPC_REQUEST_HEADER, MessageType, 0x28);
MIME_FIELD_AT(LRPC_REQUEST_HEADER, Flags, 0x30);
MIME_FIELD_AT(LRPC_REQUEST_HEADER, CallId, 0x34);
MIME_FIELD_AT(LRPC_REQUEST_HEADER, BindingId, 0x38);
MIME_FIELD_AT(LRPC_REQUEST_HEADER, ProcNum, 0x3C);
MIME_FIELD_AT(LRPC_REQUEST_HEADER, ObjectUuid, 0x58);
MIME_STATIC_ASSERT(sizeof(LRPC_REQUEST_HEADER) == 0x68, "LRPC_REQUEST_HEADER");

typedef struct LRPC_RESPONSE_HEADER {
  KRPC_ALPC_HEADER Header;
  ULONG64 MessageType;
  ULONG Flags;
  ULONG CallId;
  ULONG64 Pad;
} LRPC_RESPONSE_HEADER;
MIME_FIELD_AT(LRPC_RESPONSE_HEADER, MessageType, 0x28);
MIME_FIELD_AT(LRPC_RESPONSE_HEADER, Flags, 0x30);
MIME_FIELD_AT(LRPC_RESPONSE_HEADER, CallId, 0x34);
MIME_STATIC_ASSERT(sizeof(LRPC_RESPONSE_HEADER) == 0x40, "LRPC_RESPONSE_HEADER");

typedef struct KRPC_TEMPLATE_V1_W {
  ULONG Version;
  ULONG Flags;
  ULONG ProtocolSequence;
  ULONG Pad;
  PWSTR NetworkAddress;
  PWSTR StringEndpoint;
  PWSTR Reserved1;
  UUID ObjectUuid;
} KRPC_TEMPLATE_V1_W;
MIME_FIELD_AT(KRPC_TEMPLATE_V1_W, NetworkAddress, 0x10);
MIME_FIELD_AT(KRPC_TEMPLATE_V1_W, StringEndpoint, 0x18);
MIME_FIELD_AT(KRPC_TEMPLATE_V1_W, Reserved1, 0x20);
MIME_FIELD_AT(KRPC_TEMPLATE_V1_W, ObjectUuid, 0x28);

typedef struct KRPC_SECURITY_QOS {
  ULONG Version;
  ULONG Capabilities;
  ULONG IdentityTracking;
  ULONG ImpersonationType;
  ULONG AdditionalSecurityInfoType;
  ULONG Pad;
  PVOID AdditionalSecurityInfo;
} KRPC_SECURITY_QOS;

typedef struct KRPC_SECURITY_V1_W {
  ULONG Version;
  ULONG Pad;
  PWSTR ServerPrincName;
  ULONG AuthnLevel;
  ULONG AuthnSvc;
  PVOID AuthIdentity;
  KRPC_SECURITY_QOS *SecurityQos;
} KRPC_SECURITY_V1_W;
MIME_FIELD_AT(KRPC_SECURITY_V1_W, AuthnLevel, 0x10);
MIME_FIELD_AT(KRPC_SECURITY_V1_W, AuthnSvc, 0x14);
MIME_FIELD_AT(KRPC_SECURITY_V1_W, AuthIdentity, 0x18);
MIME_FIELD_AT(KRPC_SECURITY_V1_W, SecurityQos, 0x20);

typedef struct KRPC_OPTIONS_V1 {
  ULONG Version;
  ULONG Flags;
  ULONG ComTimeout;
  ULONG CallTimeout;
} KRPC_OPTIONS_V1;

typedef struct KRPC_BINDING {
  ULONG Magic;
  ULONG Flags;
  volatile LONG Refs;
  FAST_MUTEX Lock;
  PWSTR Endpoint;
  PWSTR ResolvedEndpoint;
  BOOLEAN HasObjectUuid;
  UUID ObjectUuid;
  ULONG AuthnLevel;
  ULONG AuthnSvc;
  ULONG ImpersonationType;
  ULONG IdentityTracking;
  ULONG ComTimeout;
  ULONG CallTimeout;
  HANDLE Port;
  BOOLEAN Bound;
  BOOLEAN UseNdr64;
  ULONG AcceptedSyntaxes;
  USHORT DceNdrContextId;
  USHORT Ndr64ContextId;
  RPC_SYNTAX_IDENTIFIER BoundInterface;
  ULONG NextCallId;
} KRPC_BINDING;

typedef struct KRPC_ASYNC_CALL {
  ULONG Magic;
  NTSTATUS Status;
  BOOLEAN HasReply;
  ULONG_PTR ReplyValue;
} KRPC_ASYNC_CALL;

typedef struct KRPC_CCTX {
  KRPC_BINDING *Binding;
  ULONG Magic;
  UCHAR Wire[20];
} KRPC_CCTX;

static const GUID g_epmp_iid = {
  0xE1AF8308, 0x5D1F, 0x11C9,
  {0x91, 0xA4, 0x08, 0x00, 0x2B, 0x14, 0xA0, 0xFA}
};

static const GUID g_ndr20_iid = {
  0x8A885D04, 0x1CEB, 0x11C9,
  {0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60}
};

static const GUID g_ndr64_iid = {
  0x71710533, 0xBEBA, 0x4937,
  {0x83, 0x19, 0xB5, 0xDB, 0xEF, 0x9C, 0xCC, 0x36}
};

NTSTATUS KrpcMapWin32ToNtStatus(ULONG err)
{
  if (!err)
    return STATUS_SUCCESS;
  if ((LONG)err < 0)
    return (NTSTATUS)err;

  switch (err) {
    case ERROR_ACCESS_DENIED:
      return STATUS_ACCESS_DENIED;
    case ERROR_INVALID_HANDLE:
      return STATUS_INVALID_HANDLE;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
      return STATUS_NO_MEMORY;
    case ERROR_INVALID_PARAMETER:
      return STATUS_INVALID_PARAMETER;
    case RPC_S_INVALID_BINDING:
      return RPC_NT_INVALID_BINDING;
    case RPC_S_PROTSEQ_NOT_SUPPORTED:
      return RPC_NT_PROTSEQ_NOT_SUPPORTED;
    case RPC_S_UNKNOWN_IF:
      return RPC_NT_UNKNOWN_IF;
    case RPC_S_NO_BINDINGS:
      return RPC_NT_NO_BINDINGS;
    case RPC_S_SERVER_UNAVAILABLE:
      return RPC_NT_SERVER_UNAVAILABLE;
    case RPC_S_CALL_FAILED:
      return RPC_NT_CALL_FAILED;
    case RPC_S_CALL_FAILED_DNE:
      return RPC_NT_CALL_FAILED_DNE;
    case RPC_S_PROTOCOL_ERROR:
      return RPC_NT_PROTOCOL_ERROR;
    case RPC_S_UNSUPPORTED_TRANS_SYN:
      return RPC_NT_UNSUPPORTED_TRANS_SYN;
    case RPC_S_INVALID_TAG:
      return RPC_NT_INVALID_TAG;
    case RPC_S_INVALID_BOUND:
      return RPC_NT_INVALID_BOUND;
    case RPC_S_PROCNUM_OUT_OF_RANGE:
      return RPC_NT_PROCNUM_OUT_OF_RANGE;
    case RPC_S_UNSUPPORTED_TYPE:
      return RPC_NT_UNSUPPORTED_TYPE;
    case RPC_S_INTERNAL_ERROR:
      return RPC_NT_INTERNAL_ERROR;
    case RPC_S_CALL_CANCELLED:
      return RPC_NT_CALL_CANCELLED;
    case RPC_S_INVALID_ASYNC_HANDLE:
      return RPC_NT_INVALID_ASYNC_HANDLE;
    case RPC_S_INVALID_ASYNC_CALL:
      return RPC_NT_INVALID_ASYNC_CALL;
    case RPC_X_INVALID_BUFFER:
      return STATUS_INVALID_USER_BUFFER;
    case RPC_X_SS_IN_NULL_CONTEXT:
      return RPC_NT_SS_IN_NULL_CONTEXT;
    case RPC_X_NULL_REF_POINTER:
      return RPC_NT_NULL_REF_POINTER;
    case RPC_X_ENUM_VALUE_OUT_OF_RANGE:
      return RPC_NT_ENUM_VALUE_OUT_OF_RANGE;
    case RPC_X_BYTE_COUNT_TOO_SMALL:
      return RPC_NT_BYTE_COUNT_TOO_SMALL;
    case RPC_X_BAD_STUB_DATA:
      return RPC_NT_BAD_STUB_DATA;
    default:
      return STATUS_UNSUCCESSFUL;
  }
}

static BOOLEAN binding_valid(const KRPC_BINDING *b)
{
  return b && b->Magic == KRPC_BINDING_MAGIC;
}

static PWSTR dup_wstr(PCWSTR src)
{
  if (!src)
    return nullptr;

  SIZE_T chars = wcslen(src);
  SIZE_T bytes = (chars + 1) * sizeof(WCHAR);
  PWSTR dst = ExAllocatePool2(POOL_FLAG_PAGED, bytes, KRPC_POOL_TAG);
  if (!dst)
    return nullptr;

  memcpy(dst, src, bytes);
  return dst;
}

static void free_wstr(PWSTR *p)
{
  if (*p) {
    ExFreePoolWithTag(*p, KRPC_POOL_TAG);
    *p = nullptr;
  }
}

static BOOLEAN guid_is_nil(const UUID *u)
{
  static const UUID zero = {};
  return !u || memcmp(u, &zero, sizeof(zero)) == 0;
}

static void binding_close_port(KRPC_BINDING *b)
{
  if (b->Port) {
    ZwAlpcDisconnectPort(b->Port, 0);
    ZwClose(b->Port);
    b->Port = nullptr;
  }
  b->Bound = FALSE;
  b->UseNdr64 = FALSE;
  b->AcceptedSyntaxes = 0;
  b->DceNdrContextId = 0;
  b->Ndr64ContextId = 0;
  memset(&b->BoundInterface, 0, sizeof(b->BoundInterface));
}

static void binding_release(KRPC_BINDING *b)
{
  if (!b)
    return;
  if (InterlockedDecrement(&b->Refs) != 0)
    return;

  binding_close_port(b);
  free_wstr(&b->Endpoint);
  free_wstr(&b->ResolvedEndpoint);
  b->Magic = 0;
  ExFreePoolWithTag(b, KRPC_POOL_TAG);
}

static NTSTATUS alpc_connect_endpoint(
  PCWSTR endpoint,
  ULONG impersonation,
  ULONG tracking,
  HANDLE *port_out)
{
  static const WCHAR prefix[] = L"\\RPC Control\\";
  SIZE_T prefix_chars = RTL_NUMBER_OF(prefix) - 1;
  SIZE_T ep_chars = wcslen(endpoint);
  SIZE_T total_chars = prefix_chars + ep_chars;
  if (total_chars > 512)
    return STATUS_INVALID_PARAMETER;

  SIZE_T bytes = (total_chars + 1) * sizeof(WCHAR);
  PWSTR full = ExAllocatePool2(POOL_FLAG_PAGED, bytes, KRPC_POOL_TAG);
  if (!full)
    return STATUS_NO_MEMORY;

  memcpy(full, prefix, prefix_chars * sizeof(WCHAR));
  memcpy(full + prefix_chars, endpoint, (ep_chars + 1) * sizeof(WCHAR));

  UNICODE_STRING port_name = {
    .Length = (USHORT)(total_chars * sizeof(WCHAR)),
    .MaximumLength = (USHORT)bytes,
    .Buffer = full,
  };

  OBJECT_ATTRIBUTES oa = {};
  oa.Length = sizeof(oa);
  oa.Attributes = OBJ_KERNEL_HANDLE;

  KRPC_ALPC_PORT_ATTRS pa = {};
  pa.Flags = 0x110000u;
  pa.SecurityQos.Length = sizeof(pa.SecurityQos);
  pa.SecurityQos.ImpersonationLevel =
    impersonation ? impersonation - 1u : 2u;
  pa.SecurityQos.ContextTrackingMode = (UCHAR)(tracking ? 1 : 0);
  pa.SecurityQos.EffectiveOnly = 1;
  pa.MaxMessageLength = ALPC_MAX_MESSAGE_LEN;

  HANDLE port = nullptr;
  NTSTATUS status = ZwAlpcConnectPort(
    &port, &port_name, &oa, &pa, ALPC_MSGFLG_SYNC_REQUEST,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
  ExFreePoolWithTag(full, KRPC_POOL_TAG);

  if (!NT_SUCCESS(status)) {
    if (status == STATUS_OBJECT_NAME_NOT_FOUND ||
        status == STATUS_OBJECT_PATH_NOT_FOUND ||
        status == STATUS_PORT_CONNECTION_REFUSED)
      return RPC_NT_SERVER_UNAVAILABLE;
    return status;
  }

  *port_out = port;
  return STATUS_SUCCESS;
}

static NTSTATUS alpc_lrpc_bind(
  HANDLE port,
  const RPC_SYNTAX_IDENTIFIER *iface,
  ULONG syntax_mask,
  USHORT dce_ctx_id,
  USHORT ndr64_ctx_id,
  ULONG *accepted_mask)
{
  LRPC_BIND_MESSAGE req = {};
  req.Header.DataLength = sizeof(req) - sizeof(req.Header);
  req.Header.TotalLength = sizeof(req);
  req.MessageType = LRPC_MSG_BIND;
  req.Interface = *iface;
  req.TransferSyntaxSet = syntax_mask;
  req.DceNdrContextId = dce_ctx_id;
  req.Ndr64ContextId = ndr64_ctx_id;

  UCHAR reply_buf[0x100] = {};
  SIZE_T reply_len = sizeof(reply_buf);

  NTSTATUS status = ZwAlpcSendWaitReceivePort(
    port, ALPC_MSGFLG_SYNC_REQUEST, &req, nullptr,
    reply_buf, &reply_len, nullptr, nullptr);
  if (!NT_SUCCESS(status))
    return RPC_NT_SERVER_UNAVAILABLE;

  const LRPC_BIND_MESSAGE *rep = (const LRPC_BIND_MESSAGE *)reply_buf;
  if (reply_len < 0x4C)
    return RPC_NT_PROTOCOL_ERROR;
  if (rep->Status != 0)
    return KrpcMapWin32ToNtStatus(rep->Status);
  if (!(rep->TransferSyntaxSet & syntax_mask))
    return RPC_NT_UNSUPPORTED_TRANS_SYN;

  if (accepted_mask)
    *accepted_mask = rep->TransferSyntaxSet;
  return STATUS_SUCCESS;
}

static NTSTATUS alpc_lrpc_transact(
  HANDLE port,
  USHORT ctx_id,
  ULONG call_id,
  ULONG proc_num,
  BOOLEAN has_object,
  const UUID *object_uuid,
  const void *in_buf,
  ULONG in_len,
  void **out_buf,
  ULONG *out_len)
{
  *out_buf = nullptr;
  *out_len = 0;

  UCHAR *msg_buf = ExAllocatePool2(
    POOL_FLAG_PAGED, ALPC_MAX_MESSAGE_LEN, KRPC_POOL_TAG);
  if (!msg_buf)
    return STATUS_NO_MEMORY;

  memset(msg_buf, 0, ALPC_MAX_MESSAGE_LEN);
  LRPC_REQUEST_HEADER *req = (LRPC_REQUEST_HEADER *)msg_buf;
  req->MessageType = LRPC_MSG_REQUEST;
  req->CallId = call_id;
  req->BindingId = ctx_id;
  req->ProcNum = proc_num;
  if (has_object && object_uuid) {
    req->Flags |= LRPC_REQ_OBJECT_UUID;
    req->ObjectUuid = *object_uuid;
  }

  UCHAR send_attr_buf[0x80] = {};
  UCHAR recv_attr_buf[0x80] = {};
  PULONG send_attr = nullptr;
  PULONG recv_attr = (PULONG)recv_attr_buf;
  SIZE_T req_attr_len = 0;

  AlpcInitializeMessageAttribute(
    ALPC_ATTR_VIEW, recv_attr, sizeof(recv_attr_buf), &req_attr_len);

  HANDLE send_section = nullptr;
  PVOID send_view = nullptr;

  if (in_len <= LRPC_INLINE_MAX) {
    req->Header.DataLength = (USHORT)(0x40u + in_len);
    req->Header.TotalLength = (USHORT)(sizeof(*req) + in_len);
    if (in_len && in_buf)
      memcpy(msg_buf + sizeof(*req), in_buf, in_len);
  }
  else {
    SIZE_T actual_size = 0;
    NTSTATUS st = ZwAlpcCreatePortSection(
      port, 0, nullptr, in_len, &send_section, &actual_size);
    if (!NT_SUCCESS(st)) {
      ExFreePoolWithTag(msg_buf, KRPC_POOL_TAG);
      return STATUS_NO_MEMORY;
    }

    KRPC_ALPC_VIEW_ATTR va = {};
    va.SectionHandle = (ULONG64)(ULONG_PTR)send_section;
    va.ViewSize = in_len;
    st = ZwAlpcCreateSectionView(port, 0, &va);
    if (!NT_SUCCESS(st)) {
      ZwAlpcDeletePortSection(port, 0, send_section);
      ExFreePoolWithTag(msg_buf, KRPC_POOL_TAG);
      return STATUS_NO_MEMORY;
    }

    send_view = va.ViewBase;
    if (in_buf && in_len)
      memcpy(send_view, in_buf, in_len);

    req->Flags |= LRPC_REQ_VIEW_PRESENT;
    req->Header.DataLength = 0x48u;
    req->Header.TotalLength = 0x70u;
    *(ULONG64 *)(msg_buf + 0x68) = in_len;

    send_attr = (PULONG)send_attr_buf;
    AlpcInitializeMessageAttribute(
      ALPC_ATTR_VIEW, send_attr, sizeof(send_attr_buf), &req_attr_len);
    send_attr[1] = ALPC_ATTR_VIEW;
    KRPC_ALPC_VIEW_ATTR *sv = (KRPC_ALPC_VIEW_ATTR *)AlpcGetMessageAttribute(
      send_attr, ALPC_ATTR_VIEW);
    if (sv) {
      sv->Flags = ALPC_VIEWFLG_RELEASE;
      sv->SectionHandle = (ULONG64)(ULONG_PTR)send_section;
      sv->ViewBase = send_view;
      sv->ViewSize = in_len;
    }
  }

  UCHAR *reply_buf = ExAllocatePool2(
    POOL_FLAG_PAGED, ALPC_MAX_MESSAGE_LEN, KRPC_POOL_TAG);
  if (!reply_buf) {
    if (send_view)
      ZwAlpcDeleteSectionView(port, 0, send_view);
    if (send_section)
      ZwAlpcDeletePortSection(port, 0, send_section);
    ExFreePoolWithTag(msg_buf, KRPC_POOL_TAG);
    return STATUS_NO_MEMORY;
  }

  SIZE_T reply_len = ALPC_MAX_MESSAGE_LEN;
  NTSTATUS status = ZwAlpcSendWaitReceivePort(
    port, ALPC_MSGFLG_SYNC_REQUEST, msg_buf, send_attr,
    reply_buf, &reply_len, recv_attr, nullptr);

  if (send_view)
    ZwAlpcDeleteSectionView(port, 0, send_view);
  if (send_section)
    ZwAlpcDeletePortSection(port, 0, send_section);
  ExFreePoolWithTag(msg_buf, KRPC_POOL_TAG);

  if (!NT_SUCCESS(status)) {
    ExFreePoolWithTag(reply_buf, KRPC_POOL_TAG);
    return RPC_NT_CALL_FAILED;
  }

  const LRPC_RESPONSE_HEADER *rep = (const LRPC_RESPONSE_HEADER *)reply_buf;
  if (reply_len < 0x38) {
    ExFreePoolWithTag(reply_buf, KRPC_POOL_TAG);
    return RPC_NT_PROTOCOL_ERROR;
  }

  if (rep->MessageType != LRPC_MSG_RESPONSE) {
    ULONG fault_code = *(const ULONG *)(reply_buf + 0x30);
    ExFreePoolWithTag(reply_buf, KRPC_POOL_TAG);
    return fault_code ? KrpcMapWin32ToNtStatus(fault_code) : RPC_NT_CALL_FAILED;
  }

  if (rep->Flags & LRPC_RESP_VIEW_PRESENT) {
    if (reply_len < 0x48 || !(recv_attr[1] & ALPC_ATTR_VIEW)) {
      ExFreePoolWithTag(reply_buf, KRPC_POOL_TAG);
      return RPC_NT_PROTOCOL_ERROR;
    }

    ULONG64 view_data_len = *(const ULONG64 *)(reply_buf + 0x40);
    KRPC_ALPC_VIEW_ATTR *rv = (KRPC_ALPC_VIEW_ATTR *)AlpcGetMessageAttribute(
      recv_attr, ALPC_ATTR_VIEW);
    if (!rv || !rv->ViewBase || view_data_len > rv->ViewSize ||
        view_data_len > NDR_MAX_ALLOC) {
      if (rv && rv->ViewBase)
        ZwAlpcDeleteSectionView(port, 0, rv->ViewBase);
      ExFreePoolWithTag(reply_buf, KRPC_POOL_TAG);
      return RPC_NT_PROTOCOL_ERROR;
    }

    void *copy = ExAllocatePool2(
      POOL_FLAG_PAGED, view_data_len ? (SIZE_T)view_data_len : 1,
      KRPC_POOL_TAG);
    if (copy && view_data_len)
      memcpy(copy, rv->ViewBase, (SIZE_T)view_data_len);
    ZwAlpcDeleteSectionView(port, 0, rv->ViewBase);
    ExFreePoolWithTag(reply_buf, KRPC_POOL_TAG);

    if (!copy)
      return STATUS_NO_MEMORY;
    *out_buf = copy;
    *out_len = (ULONG)view_data_len;
    return STATUS_SUCCESS;
  }

  if (rep->Header.TotalLength < sizeof(*rep) ||
      rep->Header.TotalLength > reply_len) {
    ExFreePoolWithTag(reply_buf, KRPC_POOL_TAG);
    return RPC_NT_PROTOCOL_ERROR;
  }

  ULONG payload = rep->Header.TotalLength - (ULONG)sizeof(*rep);
  void *copy = ExAllocatePool2(
    POOL_FLAG_PAGED, payload ? payload : 1, KRPC_POOL_TAG);
  if (!copy) {
    ExFreePoolWithTag(reply_buf, KRPC_POOL_TAG);
    return STATUS_NO_MEMORY;
  }
  if (payload)
    memcpy(copy, reply_buf + sizeof(*rep), payload);

  ExFreePoolWithTag(reply_buf, KRPC_POOL_TAG);
  *out_buf = copy;
  *out_len = payload;
  return STATUS_SUCCESS;
}

static NTSTATUS resolve_via_epmapper(
  const RPC_SYNTAX_IDENTIFIER *iface,
  BOOLEAN has_object,
  const UUID *object_uuid,
  PWSTR *endpoint_out)
{
  *endpoint_out = nullptr;

  HANDLE port = nullptr;
  NTSTATUS status = alpc_connect_endpoint(L"epmapper", 3u, 1u, &port);
  if (!NT_SUCCESS(status))
    return status;

  RPC_SYNTAX_IDENTIFIER epmp_if = {
    .SyntaxGUID = g_epmp_iid,
    .SyntaxVersion = {3, 0},
  };
  status = alpc_lrpc_bind(port, &epmp_if, 1u, 1u, 0u, nullptr);
  if (!NT_SUCCESS(status)) {
    ZwAlpcDisconnectPort(port, 0);
    ZwClose(port);
    return status;
  }

  /* 4-floor ncalrpc tower: interface, ndr20, lrpc (0x0c), empty endpoint (0x10). */
  UCHAR tower[72] = {};
  ULONG t = 0;
  tower[t++] = 4;
  tower[t++] = 0;

  tower[t++] = 19;
  tower[t++] = 0;
  tower[t++] = 0x0D;
  memcpy(tower + t, &iface->SyntaxGUID, sizeof(GUID));
  t += sizeof(GUID);
  tower[t++] = (UCHAR)(iface->SyntaxVersion.MajorVersion & 0xFF);
  tower[t++] = (UCHAR)(iface->SyntaxVersion.MajorVersion >> 8);
  tower[t++] = 2;
  tower[t++] = 0;
  tower[t++] = (UCHAR)(iface->SyntaxVersion.MinorVersion & 0xFF);
  tower[t++] = (UCHAR)(iface->SyntaxVersion.MinorVersion >> 8);

  tower[t++] = 19;
  tower[t++] = 0;
  tower[t++] = 0x0D;
  memcpy(tower + t, &g_ndr20_iid, sizeof(GUID));
  t += sizeof(GUID);
  tower[t++] = 2;
  tower[t++] = 0;
  tower[t++] = 2;
  tower[t++] = 0;
  tower[t++] = 0;
  tower[t++] = 0;

  tower[t++] = 1;
  tower[t++] = 0;
  tower[t++] = 0x0C;
  tower[t++] = 2;
  tower[t++] = 0;
  tower[t++] = 0;
  tower[t++] = 0;

  tower[t++] = 1;
  tower[t++] = 0;
  tower[t++] = 0x10;
  tower[t++] = 2;
  tower[t++] = 0;
  tower[t++] = 0;
  tower[t++] = 0;

  /* NDR20 ept_map(obj, map_tower, entry_handle[20], max_towers=1). */
  UCHAR in[160] = {};
  ULONG pos = 0;

  if (has_object && object_uuid && !guid_is_nil(object_uuid)) {
    *(ULONG *)(in + pos) = 1u;
    pos += 4;
    memcpy(in + pos, object_uuid, sizeof(UUID));
    pos += sizeof(UUID);
  }
  else {
    *(ULONG *)(in + pos) = 0u;
    pos += 4;
  }

  *(ULONG *)(in + pos) = 2u;
  pos += 4;
  *(ULONG *)(in + pos) = t;
  pos += 4;
  *(ULONG *)(in + pos) = t;
  pos += 4;
  memcpy(in + pos, tower, t);
  pos += (t + 3u) & ~3u;

  /* 20-byte null context handle. */
  pos += 20;
  *(ULONG *)(in + pos) = 1u;
  pos += 4;

  void *out = nullptr;
  ULONG out_len = 0;
  status = alpc_lrpc_transact(
    port, 1u, 1u, 3u, FALSE, nullptr, in, pos, &out, &out_len);
  ZwAlpcDisconnectPort(port, 0);
  ZwClose(port);

  if (!NT_SUCCESS(status))
    return status;

  /*
   * ept_map reply:
   *   entry_handle[20], num_towers(4),
   *   conformant varying array of unique twr_p_t: max(4), off(4), act(4), ptr(4),
   *   [pointee: max(4), len(4), tower bytes...], pad4, error_status(4).
   */
  const UCHAR *p = (const UCHAR *)out;
  if (out_len < 44) {
    ExFreePoolWithTag(out, KRPC_POOL_TAG);
    return RPC_NT_SERVER_UNAVAILABLE;
  }

  ULONG num_towers = *(const ULONG *)(p + 20);
  ULONG actual = *(const ULONG *)(p + 32);
  ULONG status_off = out_len - 4;
  ULONG ept_status = *(const ULONG *)(p + status_off);
  if (ept_status != 0 || num_towers == 0 || actual == 0) {
    ExFreePoolWithTag(out, KRPC_POOL_TAG);
    return RPC_NT_SERVER_UNAVAILABLE;
  }

  ULONG cur = 36 + actual * 4;
  if (cur + 8 > status_off) {
    ExFreePoolWithTag(out, KRPC_POOL_TAG);
    return RPC_NT_PROTOCOL_ERROR;
  }

  ULONG ret_len = *(const ULONG *)(p + cur + 4);
  cur += 8;
  if (cur + ret_len > status_off || ret_len < 2) {
    ExFreePoolWithTag(out, KRPC_POOL_TAG);
    return RPC_NT_PROTOCOL_ERROR;
  }

  const UCHAR *rt = p + cur;
  ULONG floors = rt[0] | ((ULONG)rt[1] << 8);
  ULONG at = 2;
  const char *ep_ansi = nullptr;
  ULONG ep_ansi_len = 0;

  for (ULONG i = 0; i < floors; i++) {
    if (at + 2 > ret_len)
      break;
    USHORT lhs_len = (USHORT)(rt[at] | (rt[at + 1] << 8));
    at += 2;
    if (at + lhs_len + 2 > ret_len)
      break;
    UCHAR proto = lhs_len ? rt[at] : 0;
    at += lhs_len;
    USHORT rhs_len = (USHORT)(rt[at] | (rt[at + 1] << 8));
    at += 2;
    if (at + rhs_len > ret_len)
      break;
    if (proto == 0x10 && rhs_len > 1) {
      ep_ansi = (const char *)(rt + at);
      ep_ansi_len = rhs_len;
      if (ep_ansi[ep_ansi_len - 1] == '\0')
        ep_ansi_len--;
      break;
    }
    at += rhs_len;
  }

  if (!ep_ansi || !ep_ansi_len) {
    ExFreePoolWithTag(out, KRPC_POOL_TAG);
    return RPC_NT_SERVER_UNAVAILABLE;
  }

  PWSTR wide = ExAllocatePool2(
    POOL_FLAG_PAGED, (ep_ansi_len + 1) * sizeof(WCHAR), KRPC_POOL_TAG);
  if (!wide) {
    ExFreePoolWithTag(out, KRPC_POOL_TAG);
    return STATUS_NO_MEMORY;
  }

  for (ULONG i = 0; i < ep_ansi_len; i++)
    wide[i] = (WCHAR)(UCHAR)ep_ansi[i];
  wide[ep_ansi_len] = L'\0';

  ExFreePoolWithTag(out, KRPC_POOL_TAG);
  *endpoint_out = wide;
  return STATUS_SUCCESS;
}

static ULONG client_interface_syntax_mask(const RPC_CLIENT_INTERFACE *ci)
{
  if (!ci)
    return 1u;

  ULONG mask = 0;
  if (memcmp(&ci->TransferSyntax.SyntaxGUID, &g_ndr64_iid, sizeof(GUID)) == 0)
    mask |= 2u;
  else if (memcmp(&ci->TransferSyntax.SyntaxGUID, &g_ndr20_iid, sizeof(GUID)) == 0)
    mask |= 1u;

  if ((ci->Flags & 0x2000000u) && ci->InterpreterInfo) {
    const MIDL_STUBLESS_PROXY_INFO *pi =
      (const MIDL_STUBLESS_PROXY_INFO *)ci->InterpreterInfo;
    if (pi->pSyntaxInfo && pi->nCount && pi->nCount <= 8) {
      for (ULONG_PTR i = 0; i < pi->nCount; i++) {
        const GUID *g = &pi->pSyntaxInfo[i].TransferSyntax.SyntaxGUID;
        if (memcmp(g, &g_ndr20_iid, sizeof(GUID)) == 0)
          mask |= 1u;
        else if (memcmp(g, &g_ndr64_iid, sizeof(GUID)) == 0)
          mask |= 2u;
      }
    }
  }

  return mask ? mask : 1u;
}

static NTSTATUS binding_ensure_bound(
  KRPC_BINDING *b,
  const RPC_CLIENT_INTERFACE *ci)
{
  const RPC_SYNTAX_IDENTIFIER *iface = &ci->InterfaceId;
  if (b->Bound && b->Port &&
      memcmp(&b->BoundInterface, iface, sizeof(*iface)) == 0)
    return STATUS_SUCCESS;

  binding_close_port(b);

  PCWSTR ep = b->Endpoint;
  if (!ep || !ep[0]) {
    free_wstr(&b->ResolvedEndpoint);
    NTSTATUS st = resolve_via_epmapper(
      iface, b->HasObjectUuid, &b->ObjectUuid, &b->ResolvedEndpoint);
    if (!NT_SUCCESS(st))
      return st;
    ep = b->ResolvedEndpoint;
  }

  HANDLE port = nullptr;
  NTSTATUS status = alpc_connect_endpoint(
    ep, b->ImpersonationType, b->IdentityTracking, &port);
  if (!NT_SUCCESS(status))
    return status;

  ULONG offer = client_interface_syntax_mask(ci);
  ULONG accepted = 0;
  status = alpc_lrpc_bind(
    port, iface, offer, (offer & 1u) ? 1u : 0u, (offer & 2u) ? 2u : 0u,
    &accepted);
  if (!NT_SUCCESS(status)) {
    ZwAlpcDisconnectPort(port, 0);
    ZwClose(port);
    return status;
  }

  b->Port = port;
  b->Bound = TRUE;
  b->AcceptedSyntaxes = accepted;
  b->DceNdrContextId = (accepted & 1u) ? 1u : 0u;
  b->Ndr64ContextId = (accepted & 2u) ? 2u : 0u;
  b->UseNdr64 = (accepted & 2u) != 0;
  b->BoundInterface = *iface;
  return STATUS_SUCCESS;
}

BOOLEAN KrpcBindingUsesNdr64(RPC_BINDING_HANDLE binding)
{
  KRPC_BINDING *b = (KRPC_BINDING *)binding;
  if (!binding_valid(b))
    return FALSE;
  return b->UseNdr64;
}

static void async_notify(PKRPC_ASYNC_STATE async)
{
  if (!async)
    return;

  switch (async->NotificationType) {
    case RpcNotificationTypeEvent:
      if (async->u.NotificationEvent)
        KeSetEvent(async->u.NotificationEvent, IO_NO_INCREMENT, FALSE);
      break;
    case RpcNotificationTypeCallback:
      if (async->u.NotificationRoutine)
        async->u.NotificationRoutine(async, nullptr, RpcCallComplete);
      break;
    default:
      break;
  }
}

NTSTATUS KrpcAsyncFinish(
  PKRPC_ASYNC_STATE async,
  NTSTATUS status,
  ULONG_PTR reply_value,
  BOOLEAN has_reply)
{
  if (!async || async->Size != sizeof(*async) ||
      async->Signature != KRPC_ASYNC_SIGNATURE)
    return RPC_NT_INVALID_ASYNC_HANDLE;

  KRPC_ASYNC_CALL *call = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*call), KRPC_POOL_TAG);
  if (!call)
    return STATUS_NO_MEMORY;

  call->Magic = KRPC_ASYNC_CALL_MAGIC;
  call->Status = status;
  call->HasReply = has_reply;
  call->ReplyValue = reply_value;
  async->RuntimeInfo = call;
  async->Event = RpcCallComplete;
  async_notify(async);
  return STATUS_SUCCESS;
}

NTSTATUS RPC_ENTRY RpcBindingCreateW(
  const KRPC_TEMPLATE_V1_W *tmpl,
  const KRPC_SECURITY_V1_W *security,
  const KRPC_OPTIONS_V1 *options,
  RPC_BINDING_HANDLE *binding)
{
  if (!binding)
    return STATUS_INVALID_PARAMETER;
  *binding = nullptr;

  if (!tmpl || tmpl->Version != 1u ||
      (tmpl->Flags & ~RPC_BHT_OBJECT_UUID_VALID) != 0 ||
      tmpl->Reserved1 != nullptr)
    return STATUS_INVALID_PARAMETER;

  if (tmpl->NetworkAddress && tmpl->NetworkAddress[0])
    return STATUS_INVALID_PARAMETER;

  if (!security || security->Version != 1u ||
      security->AuthnLevel < 1u || security->AuthnLevel > 6u ||
      security->AuthIdentity != nullptr || !security->SecurityQos ||
      security->SecurityQos->ImpersonationType == 0)
    return STATUS_INVALID_PARAMETER;

  if (options &&
      (options->Version != 1u || (options->Flags & ~7u) != 0 ||
       options->ComTimeout > 9u))
    return STATUS_INVALID_PARAMETER;

  if (tmpl->ProtocolSequence != RPC_PROTSEQ_LRPC)
    return RPC_NT_PROTSEQ_NOT_SUPPORTED;

  KRPC_BINDING *b = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*b), KRPC_POOL_TAG);
  if (!b)
    return STATUS_NO_MEMORY;

  memset(b, 0, sizeof(*b));
  b->Magic = KRPC_BINDING_MAGIC;
  b->Refs = 1;
  ExInitializeFastMutex(&b->Lock);

  if (tmpl->StringEndpoint && tmpl->StringEndpoint[0]) {
    b->Endpoint = dup_wstr(tmpl->StringEndpoint);
    if (!b->Endpoint) {
      ExFreePoolWithTag(b, KRPC_POOL_TAG);
      return STATUS_NO_MEMORY;
    }
  }

  if ((tmpl->Flags & RPC_BHT_OBJECT_UUID_VALID) &&
      !guid_is_nil(&tmpl->ObjectUuid)) {
    b->HasObjectUuid = TRUE;
    b->ObjectUuid = tmpl->ObjectUuid;
  }

  b->AuthnLevel = security->AuthnLevel;
  b->AuthnSvc = security->AuthnSvc;
  b->ImpersonationType = security->SecurityQos->ImpersonationType;
  b->IdentityTracking = security->SecurityQos->IdentityTracking;
  b->ComTimeout = options ? options->ComTimeout : 5u;
  b->CallTimeout = options ? options->CallTimeout : 0u;

  *binding = b;
  return STATUS_SUCCESS;
}

NTSTATUS RPC_ENTRY RpcBindingBind(
  PKRPC_ASYNC_STATE async,
  RPC_BINDING_HANDLE binding,
  RPC_IF_HANDLE if_spec)
{
  KRPC_BINDING *b = (KRPC_BINDING *)binding;
  if (!binding_valid(b))
    return RPC_NT_INVALID_BINDING;
  if (!if_spec)
    return STATUS_INVALID_PARAMETER;

  const RPC_CLIENT_INTERFACE *ci = (const RPC_CLIENT_INTERFACE *)if_spec;
  ExAcquireFastMutex(&b->Lock);
  NTSTATUS status = binding_ensure_bound(b, ci);
  ExReleaseFastMutex(&b->Lock);

  if (async)
    return KrpcAsyncFinish(async, status, 0, FALSE);
  return status;
}

NTSTATUS RPC_ENTRY RpcBindingUnbind(RPC_BINDING_HANDLE binding)
{
  KRPC_BINDING *b = (KRPC_BINDING *)binding;
  if (!binding_valid(b))
    return RPC_NT_INVALID_BINDING;

  ExAcquireFastMutex(&b->Lock);
  binding_close_port(b);
  ExReleaseFastMutex(&b->Lock);
  return STATUS_SUCCESS;
}

NTSTATUS RPC_ENTRY RpcBindingFree(RPC_BINDING_HANDLE *binding)
{
  if (!binding || !binding_valid((KRPC_BINDING *)*binding))
    return RPC_NT_INVALID_BINDING;

  KRPC_BINDING *b = (KRPC_BINDING *)*binding;
  *binding = nullptr;
  binding_release(b);
  return STATUS_SUCCESS;
}

NTSTATUS RPC_ENTRY RpcBindingCopy(
  RPC_BINDING_HANDLE source,
  RPC_BINDING_HANDLE *dest)
{
  if (!dest)
    return STATUS_INVALID_PARAMETER;
  *dest = nullptr;

  KRPC_BINDING *src = (KRPC_BINDING *)source;
  if (!binding_valid(src))
    return RPC_NT_INVALID_BINDING;

  KRPC_BINDING *copy = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*copy), KRPC_POOL_TAG);
  if (!copy)
    return STATUS_NO_MEMORY;

  memset(copy, 0, sizeof(*copy));
  copy->Magic = KRPC_BINDING_MAGIC;
  copy->Refs = 1;
  ExInitializeFastMutex(&copy->Lock);

  ExAcquireFastMutex(&src->Lock);
  if (src->Endpoint)
    copy->Endpoint = dup_wstr(src->Endpoint);
  if (src->ResolvedEndpoint)
    copy->ResolvedEndpoint = dup_wstr(src->ResolvedEndpoint);
  copy->HasObjectUuid = src->HasObjectUuid;
  copy->ObjectUuid = src->ObjectUuid;
  copy->AuthnLevel = src->AuthnLevel;
  copy->AuthnSvc = src->AuthnSvc;
  copy->ImpersonationType = src->ImpersonationType;
  copy->IdentityTracking = src->IdentityTracking;
  copy->ComTimeout = src->ComTimeout;
  copy->CallTimeout = src->CallTimeout;
  BOOLEAN had_ep = src->Endpoint != nullptr;
  BOOLEAN had_resolved = src->ResolvedEndpoint != nullptr;
  ExReleaseFastMutex(&src->Lock);

  if ((had_ep && !copy->Endpoint) ||
      (had_resolved && !copy->ResolvedEndpoint)) {
    binding_release(copy);
    return STATUS_NO_MEMORY;
  }

  *dest = copy;
  return STATUS_SUCCESS;
}

NTSTATUS RPC_ENTRY RpcBindingReset(RPC_BINDING_HANDLE binding)
{
  KRPC_BINDING *b = (KRPC_BINDING *)binding;
  if (!binding_valid(b))
    return RPC_NT_INVALID_BINDING;

  ExAcquireFastMutex(&b->Lock);
  binding_close_port(b);
  free_wstr(&b->Endpoint);
  free_wstr(&b->ResolvedEndpoint);
  ExReleaseFastMutex(&b->Lock);
  return STATUS_SUCCESS;
}

NTSTATUS RPC_ENTRY RpcBindingSetOption(
  RPC_BINDING_HANDLE binding,
  ULONG option,
  ULONG_PTR option_value)
{
  KRPC_BINDING *b = (KRPC_BINDING *)binding;
  if (!binding_valid(b))
    return RPC_NT_INVALID_BINDING;

  if (option == RPC_C_OPT_DONT_LINGER && option_value == 0)
    return STATUS_INVALID_PARAMETER;

  ExAcquireFastMutex(&b->Lock);
  if (option == RPC_C_OPT_CALL_TIMEOUT)
    b->CallTimeout = (ULONG)option_value;
  ExReleaseFastMutex(&b->Lock);
  return STATUS_SUCCESS;
}

RPC_STATUS RPC_ENTRY RpcBindingSetAuthInfoExW(
  RPC_BINDING_HANDLE binding,
  RPC_WSTR server_princ_name,
  ULONG authn_level,
  ULONG authn_svc,
  RPC_AUTH_IDENTITY_HANDLE auth_identity,
  ULONG authz_svc,
  RPC_SECURITY_QOS *qos)
{
  (void)server_princ_name;
  (void)auth_identity;
  (void)authz_svc;

  KRPC_BINDING *b = (KRPC_BINDING *)binding;
  if (!binding_valid(b))
    return RPC_NT_INVALID_BINDING;

  ExAcquireFastMutex(&b->Lock);
  b->AuthnLevel = authn_level;
  b->AuthnSvc = authn_svc;
  if (qos) {
    if (qos->ImpersonationType)
      b->ImpersonationType = qos->ImpersonationType;
    b->IdentityTracking = qos->IdentityTracking;
  }
  ExReleaseFastMutex(&b->Lock);
  return STATUS_SUCCESS;
}

RPC_STATUS RPC_ENTRY RpcBindingSetAuthInfoW(
  RPC_BINDING_HANDLE binding,
  RPC_WSTR server_princ_name,
  ULONG authn_level,
  ULONG authn_svc,
  RPC_AUTH_IDENTITY_HANDLE auth_identity,
  ULONG authz_svc)
{
  return RpcBindingSetAuthInfoExW(
    binding, server_princ_name, authn_level, authn_svc,
    auth_identity, authz_svc, nullptr);
}

void *KrpcBindingRetainCopy(RPC_BINDING_HANDLE binding)
{
  KRPC_BINDING *b = (KRPC_BINDING *)binding;
  if (!binding_valid(b))
    return nullptr;
  InterlockedIncrement(&b->Refs);
  return b;
}

void KrpcBindingReleaseCopy(void *binding)
{
  binding_release((KRPC_BINDING *)binding);
}

/* ------------------------------------------------------------------ buffers */

void *RPC_ENTRY I_RpcAllocate(unsigned int size)
{
  return ExAllocatePool2(POOL_FLAG_PAGED, size ? size : 1, KRPC_POOL_TAG);
}

void RPC_ENTRY I_RpcFree(void *obj)
{
  if (obj)
    ExFreePoolWithTag(obj, KRPC_POOL_TAG);
}

NTSTATUS RPC_ENTRY I_RpcGetBufferWithObject(PRPC_MESSAGE msg, UUID *object_uuid)
{
  if (!msg)
    return STATUS_INVALID_PARAMETER;

  KRPC_BINDING *b = (KRPC_BINDING *)msg->Handle;
  if (!binding_valid(b))
    return RPC_NT_INVALID_BINDING;

  if (object_uuid) {
    ExAcquireFastMutex(&b->Lock);
    b->HasObjectUuid = !guid_is_nil(object_uuid);
    if (b->HasObjectUuid)
      b->ObjectUuid = *object_uuid;
    ExReleaseFastMutex(&b->Lock);
  }

  ULONG len = msg->BufferLength ? msg->BufferLength : 1u;
  void *buf = ExAllocatePool2(POOL_FLAG_PAGED, len, KRPC_POOL_TAG);
  if (!buf)
    return STATUS_NO_MEMORY;

  memset(buf, 0, len);
  msg->Buffer = buf;
  return STATUS_SUCCESS;
}

NTSTATUS RPC_ENTRY I_RpcGetBuffer(PRPC_MESSAGE msg)
{
  return I_RpcGetBufferWithObject(msg, nullptr);
}

NTSTATUS RPC_ENTRY I_RpcFreeBuffer(PRPC_MESSAGE msg)
{
  if (!msg)
    return STATUS_INVALID_PARAMETER;

  if (msg->Buffer) {
    ExFreePoolWithTag(msg->Buffer, KRPC_POOL_TAG);
    msg->Buffer = nullptr;
  }
  msg->BufferLength = 0;
  return STATUS_SUCCESS;
}

void RPC_ENTRY I_RpcFreePipeBuffer(PRPC_MESSAGE msg)
{
  I_RpcFreeBuffer(msg);
}

NTSTATUS KrpcSendReceive(PRPC_MESSAGE msg, BOOLEAN use_ndr64)
{
  if (!msg)
    return STATUS_INVALID_PARAMETER;

  KRPC_BINDING *b = (KRPC_BINDING *)msg->Handle;
  if (!binding_valid(b))
    return RPC_NT_INVALID_BINDING;

  const RPC_CLIENT_INTERFACE *ci =
    (const RPC_CLIENT_INTERFACE *)msg->RpcInterfaceInformation;
  if (!ci)
    return STATUS_INVALID_PARAMETER;

  ExAcquireFastMutex(&b->Lock);
  NTSTATUS status = binding_ensure_bound(b, ci);
  if (!NT_SUCCESS(status)) {
    ExReleaseFastMutex(&b->Lock);
    return status;
  }

  USHORT ctx_id = use_ndr64 ? b->Ndr64ContextId : b->DceNdrContextId;
  if (!ctx_id) {
    ExReleaseFastMutex(&b->Lock);
    return RPC_NT_UNSUPPORTED_TRANS_SYN;
  }

  ULONG call_id = ++b->NextCallId;
  void *out_buf = nullptr;
  ULONG out_len = 0;
  status = alpc_lrpc_transact(
    b->Port, ctx_id, call_id, msg->ProcNum & 0xFFFFu,
    b->HasObjectUuid, &b->ObjectUuid,
    msg->Buffer, msg->BufferLength, &out_buf, &out_len);
  ExReleaseFastMutex(&b->Lock);

  if (msg->Buffer) {
    ExFreePoolWithTag(msg->Buffer, KRPC_POOL_TAG);
    msg->Buffer = nullptr;
  }
  msg->BufferLength = 0;

  if (!NT_SUCCESS(status))
    return status;

  msg->Buffer = out_buf;
  msg->BufferLength = out_len;
  msg->DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
  return STATUS_SUCCESS;
}

int RPC_ENTRY I_RpcExceptionFilter(ULONG code)
{
  return RpcExceptionFilter(code);
}

void RPC_ENTRY I_RpcCompleteAndFree(void *ctx)
{
  if (ctx)
    ExFreePoolWithTag(ctx, KRPC_POOL_TAG);
}

PVOID RPC_ENTRY I_RpcGetCompleteAndFreeRoutine(void)
{
  return (PVOID)I_RpcCompleteAndFree;
}

/* ------------------------------------------------------------------ async */

RPC_STATUS RPC_ENTRY RpcAsyncInitializeHandle(
  PRPC_ASYNC_STATE state,
  unsigned int size)
{
  PKRPC_ASYNC_STATE async = (PKRPC_ASYNC_STATE)state;
  if (!async || size != sizeof(*async))
    return STATUS_INVALID_PARAMETER;

  async->Size = sizeof(*async);
  async->Signature = KRPC_ASYNC_SIGNATURE;
  async->Lock = 0;
  async->Flags = 0;
  async->StubInfo = nullptr;
  async->RuntimeInfo = nullptr;
  memset(async->Reserved, 0, sizeof(async->Reserved));
  return STATUS_SUCCESS;
}

RPC_STATUS RPC_ENTRY RpcAsyncCompleteCall(PRPC_ASYNC_STATE state, void *reply)
{
  PKRPC_ASYNC_STATE async = (PKRPC_ASYNC_STATE)state;
  if (!async || async->Size != sizeof(*async) ||
      async->Signature != KRPC_ASYNC_SIGNATURE)
    return RPC_NT_INVALID_ASYNC_HANDLE;

  KRPC_ASYNC_CALL *call = (KRPC_ASYNC_CALL *)async->RuntimeInfo;
  if (!call || call->Magic != KRPC_ASYNC_CALL_MAGIC)
    return RPC_NT_INVALID_ASYNC_CALL;

  NTSTATUS status = call->Status;
  if (NT_SUCCESS(status) && reply && call->HasReply)
    *(ULONG_PTR *)reply = call->ReplyValue;

  async->RuntimeInfo = nullptr;
  call->Magic = 0;
  ExFreePoolWithTag(call, KRPC_POOL_TAG);
  return status;
}

RPC_STATUS RPC_ENTRY RpcAsyncCancelCall(
  PRPC_ASYNC_STATE state,
  BOOL abortive)
{
  (void)abortive;
  PKRPC_ASYNC_STATE async = (PKRPC_ASYNC_STATE)state;
  if (!async || async->Size != sizeof(*async) ||
      async->Signature != KRPC_ASYNC_SIGNATURE)
    return RPC_NT_INVALID_ASYNC_HANDLE;

  KRPC_ASYNC_CALL *call = (KRPC_ASYNC_CALL *)async->RuntimeInfo;
  if (!call || call->Magic != KRPC_ASYNC_CALL_MAGIC)
    return RPC_NT_INVALID_ASYNC_CALL;

  return STATUS_SUCCESS;
}

RPC_STATUS RPC_ENTRY RpcAsyncGetCallStatus(PRPC_ASYNC_STATE state)
{
  PKRPC_ASYNC_STATE async = (PKRPC_ASYNC_STATE)state;
  if (!async || async->Size != sizeof(*async) ||
      async->Signature != KRPC_ASYNC_SIGNATURE)
    return RPC_NT_INVALID_ASYNC_HANDLE;

  KRPC_ASYNC_CALL *call = (KRPC_ASYNC_CALL *)async->RuntimeInfo;
  if (!call || call->Magic != KRPC_ASYNC_CALL_MAGIC)
    return RPC_NT_INVALID_ASYNC_CALL;

  return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ context */

static BOOLEAN wire_is_null(const UCHAR *wire)
{
  for (ULONG i = 0; i < 20; i++) {
    if (wire[i])
      return FALSE;
  }
  return TRUE;
}

RPC_BINDING_HANDLE RPC_ENTRY NDRCContextBinding(NDR_CCONTEXT context)
{
  KRPC_CCTX *c = (KRPC_CCTX *)context;
  if (!c || c->Magic != KRPC_CCTX_MAGIC)
    ExRaiseStatus(STATUS_INVALID_HANDLE);
  return c->Binding;
}

void RPC_ENTRY NDRCContextMarshall(NDR_CCONTEXT context, void *buffer)
{
  KRPC_CCTX *c = (KRPC_CCTX *)context;
  if (c) {
    if (c->Magic != KRPC_CCTX_MAGIC)
      ExRaiseStatus(STATUS_INVALID_HANDLE);
    memcpy(buffer, c->Wire, 20);
  }
  else {
    memset(buffer, 0, 20);
  }
}

void RPC_ENTRY NDRCContextUnmarshall(
  NDR_CCONTEXT *context,
  RPC_BINDING_HANDLE binding,
  void *buffer,
  ULONG drep)
{
  (void)drep;
  KRPC_CCTX *c = (KRPC_CCTX *)*context;
  if (wire_is_null((const UCHAR *)buffer)) {
    if (c) {
      if (c->Magic == KRPC_CCTX_MAGIC) {
        KrpcBindingReleaseCopy(c->Binding);
        c->Magic = 0;
        ExFreePoolWithTag(c, KRPC_POOL_TAG);
      }
      *context = nullptr;
    }
    return;
  }

  if (!c) {
    KRPC_BINDING *retained = (KRPC_BINDING *)KrpcBindingRetainCopy(binding);
    if (!retained)
      ExRaiseStatus(RPC_NT_INVALID_BINDING);
    c = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*c), KRPC_POOL_TAG);
    if (!c) {
      KrpcBindingReleaseCopy(retained);
      ExRaiseStatus(STATUS_NO_MEMORY);
    }
    c->Binding = retained;
    c->Magic = KRPC_CCTX_MAGIC;
    *context = c;
  }
  memcpy(c->Wire, buffer, 20);
}

void RPC_ENTRY RpcSsDestroyClientContext(void **context)
{
  if (!context)
    return;

  KRPC_CCTX *c = (KRPC_CCTX *)*context;
  if (c && c->Magic == KRPC_CCTX_MAGIC) {
    KrpcBindingReleaseCopy(c->Binding);
    c->Magic = 0;
    ExFreePoolWithTag(c, KRPC_POOL_TAG);
  }
  *context = nullptr;
}

void RPC_ENTRY NdrClientContextMarshall(
  PMIDL_STUB_MESSAGE m,
  NDR_CCONTEXT context,
  int check)
{
  if (check && !context)
    ExRaiseStatus(RPC_NT_SS_IN_NULL_CONTEXT);
  m->Buffer = (unsigned char *)(((ULONG_PTR)m->Buffer + 3u) & ~(ULONG_PTR)3u);
  NDRCContextMarshall(context, m->Buffer);
  m->Buffer += 20;
}

void RPC_ENTRY NdrClientContextUnmarshall(
  PMIDL_STUB_MESSAGE m,
  NDR_CCONTEXT *context,
  RPC_BINDING_HANDLE binding)
{
  m->Buffer = (unsigned char *)(((ULONG_PTR)m->Buffer + 3u) & ~(ULONG_PTR)3u);
  if ((SIZE_T)(m->BufferEnd - m->Buffer) < 20)
    ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
  NDRCContextUnmarshall(context, binding, m->Buffer, 0);
  m->Buffer += 20;
}

/* ------------------------------------------------------------------ uuids */

NTSTATUS RPC_ENTRY RpcStringFreeW(PWSTR *str)
{
  if (!str)
    return STATUS_INVALID_PARAMETER;
  if (*str) {
    ExFreePoolWithTag(*str, KRPC_POOL_TAG);
    *str = nullptr;
  }
  return STATUS_SUCCESS;
}

NTSTATUS RPC_ENTRY UuidCreate(UUID *uuid)
{
  if (!uuid)
    return STATUS_INVALID_PARAMETER;
  return ExUuidCreate(uuid);
}

NTSTATUS RPC_ENTRY UuidCreateSequential(UUID *uuid)
{
  return UuidCreate(uuid);
}

NTSTATUS RPC_ENTRY UuidCreateNil(UUID *uuid)
{
  if (!uuid)
    return STATUS_INVALID_PARAMETER;
  memset(uuid, 0, sizeof(*uuid));
  return STATUS_SUCCESS;
}

int RPC_ENTRY UuidIsNil(UUID *uuid, NTSTATUS *status)
{
  if (status)
    *status = STATUS_SUCCESS;
  return guid_is_nil(uuid) ? 1 : 0;
}

int RPC_ENTRY UuidCompare(UUID *a, UUID *b, NTSTATUS *status)
{
  if (status)
    *status = STATUS_SUCCESS;
  if (a == b)
    return 0;
  if (!a)
    return -1;
  if (!b)
    return 1;

  if (a->Data1 != b->Data1)
    return a->Data1 < b->Data1 ? -1 : 1;
  if (a->Data2 != b->Data2)
    return a->Data2 < b->Data2 ? -1 : 1;
  if (a->Data3 != b->Data3)
    return a->Data3 < b->Data3 ? -1 : 1;

  for (int i = 0; i < 8; i++) {
    if (a->Data4[i] != b->Data4[i])
      return a->Data4[i] < b->Data4[i] ? -1 : 1;
  }
  return 0;
}

int RPC_ENTRY UuidEqual(UUID *a, UUID *b, NTSTATUS *status)
{
  return UuidCompare(a, b, status) == 0 ? 1 : 0;
}

static int hex_val(WCHAR c)
{
  if (c >= L'0' && c <= L'9')
    return c - L'0';
  if (c >= L'a' && c <= L'f')
    return 10 + (c - L'a');
  if (c >= L'A' && c <= L'F')
    return 10 + (c - L'A');
  return -1;
}

static BOOLEAN parse_hex(PCWSTR s, int digits, ULONG *out)
{
  ULONG v = 0;
  for (int i = 0; i < digits; i++) {
    int d = hex_val(s[i]);
    if (d < 0)
      return FALSE;
    v = (v << 4) | (ULONG)d;
  }
  *out = v;
  return TRUE;
}

RPC_STATUS RPC_ENTRY UuidFromStringW(RPC_WSTR str, UUID *uuid)
{
  if (!uuid)
    return STATUS_INVALID_PARAMETER;
  if (!str) {
    memset(uuid, 0, sizeof(*uuid));
    return STATUS_SUCCESS;
  }

  ULONG d1, d2, d3, b;
  if (!parse_hex(str + 0, 8, &d1) || str[8] != L'-' ||
      !parse_hex(str + 9, 4, &d2) || str[13] != L'-' ||
      !parse_hex(str + 14, 4, &d3) || str[18] != L'-')
    return STATUS_INVALID_PARAMETER;

  UUID res = {};
  res.Data1 = d1;
  res.Data2 = (USHORT)d2;
  res.Data3 = (USHORT)d3;

  if (!parse_hex(str + 19, 2, &b))
    return STATUS_INVALID_PARAMETER;
  res.Data4[0] = (UCHAR)b;
  if (!parse_hex(str + 21, 2, &b) || str[23] != L'-')
    return STATUS_INVALID_PARAMETER;
  res.Data4[1] = (UCHAR)b;

  for (int i = 0; i < 6; i++) {
    if (!parse_hex(str + 24 + i * 2, 2, &b))
      return STATUS_INVALID_PARAMETER;
    res.Data4[2 + i] = (UCHAR)b;
  }
  if (str[36] != L'\0')
    return STATUS_INVALID_PARAMETER;

  *uuid = res;
  return STATUS_SUCCESS;
}

static void put_hex(PWSTR dst, ULONG val, int digits)
{
  static const WCHAR digits_hex[] = L"0123456789abcdef";
  for (int i = digits - 1; i >= 0; i--) {
    dst[i] = digits_hex[val & 0xFu];
    val >>= 4;
  }
}

NTSTATUS RPC_ENTRY UuidToStringW(const UUID *uuid, PWSTR *str)
{
  if (!str)
    return STATUS_INVALID_PARAMETER;
  *str = nullptr;

  UUID zero = {};
  const UUID *u = uuid ? uuid : &zero;

  PWSTR out = ExAllocatePool2(
    POOL_FLAG_PAGED, 37 * sizeof(WCHAR), KRPC_POOL_TAG);
  if (!out)
    return STATUS_NO_MEMORY;

  put_hex(out + 0, u->Data1, 8);
  out[8] = L'-';
  put_hex(out + 9, u->Data2, 4);
  out[13] = L'-';
  put_hex(out + 14, u->Data3, 4);
  out[18] = L'-';
  put_hex(out + 19, u->Data4[0], 2);
  put_hex(out + 21, u->Data4[1], 2);
  out[23] = L'-';
  for (int i = 0; i < 6; i++)
    put_hex(out + 24 + i * 2, u->Data4[2 + i], 2);
  out[36] = L'\0';

  *str = out;
  return STATUS_SUCCESS;
}
