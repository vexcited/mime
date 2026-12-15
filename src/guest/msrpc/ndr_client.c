#include "engine.h"
#include <stdarg.h>

int _fltused = 0x9875;

#define NDR_VERSION_NEWEST 0xA000Cu

typedef struct KRPC_NDR_PROC {
  PFORMAT_STRING Format;
  PFORMAT_STRING Types;
  PFORMAT_STRING HandleDesc;
  PFORMAT_STRING Oif;
  PFORMAT_STRING Ext;
  PFORMAT_STRING Params;
  uchar *Args;
  ULONG RpcFlags;
  ULONG ProcNum;
  ULONG StackSize;
  ULONG ClientSize;
  ULONG ServerSize;
  ULONG NumParams;
  ULONG CorrIncrement;
  uchar HandleType;
  uchar OiFlags;
  uchar Oi2Flags;
  uchar Flags2;
} KRPC_NDR_PROC;

typedef struct KRPC_NDR_PARAM {
  ULONG Attrs;
  ULONG Offset;
  ULONG TypeOffset;
  uchar BaseType;
} KRPC_NDR_PARAM;

static const GUID g_krpc_ndr20_guid = {
  0x8A885D04, 0x1CEB, 0x11C9,
  {0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60}
};

static const GUID g_krpc_ndr64_guid = {
  0x71710533, 0xBEBA, 0x4937,
  {0x83, 0x19, 0xB5, 0xDB, 0xEF, 0x9C, 0xCC, 0x36}
};

void *RPC_ENTRY NdrAllocate(PMIDL_STUB_MESSAGE m, size_t len)
{
  return NdrpAlloc(m, len);
}

void NdrpContextHandle(NDRC *c, uchar **memory, PFORMAT_STRING format)
{
  PMIDL_STUB_MESSAGE m = c->M;
  NdrpAlign(c, 3);

  switch (c->Pass) {
    case NDR_SIZE:
      m->BufferLength += 20;
      return;
    case NDR_MARSHAL: {
      uchar *buf = NdrpTake(c, 20);
      NDR_CCONTEXT ctx = (format[1] & 0x80) ? *(NDR_CCONTEXT *)memory : (NDR_CCONTEXT)memory;
      if ((format[1] & NDR_CONTEXT_HANDLE_CANNOT_BE_NULL) && !ctx)
        ExRaiseStatus(RPC_NT_SS_IN_NULL_CONTEXT);
      NDRCContextMarshall(ctx, buf);
      return;
    }
    case NDR_UNMARSHAL: {
      uchar *buf = NdrpTake(c, 20);
      NDR_CCONTEXT *slot = (NDR_CCONTEXT *)memory;
      RPC_BINDING_HANDLE b = m->RpcMsg ? m->RpcMsg->Handle : nullptr;
      NDRCContextUnmarshall(slot, b, buf, m->RpcMsg ? m->RpcMsg->DataRepresentation : 0);
      return;
    }
    case NDR_MEMSIZE:
    case NDR_FREE:
      return;
  }
}

static void parse_proc(PFORMAT_STRING f, KRPC_NDR_PROC *p)
{
  memset(p, 0, sizeof(*p));
  p->Format = f;
  p->HandleType = f[0];
  p->OiFlags = f[1];
  PFORMAT_STRING at = f + 2;

  if (p->OiFlags & Oi_HAS_RPCFLAGS) {
    p->RpcFlags = *(const ULONG *)at;
    at += 4;
  }
  p->ProcNum = *(const USHORT *)at;
  p->StackSize = *(const USHORT *)(at + 2);
  at += 4;

  p->HandleDesc = at;
  if (p->HandleType == 0)
    at += (at[0] == FC_BIND_PRIMITIVE) ? 4 : 6;

  p->Oif = at;
  p->ClientSize = *(const USHORT *)at;
  p->ServerSize = *(const USHORT *)(at + 2);
  p->Oi2Flags = at[4];
  p->NumParams = at[5];
  at += 6;

  if (p->Oi2Flags & OIF_HAS_EXTENSIONS) {
    p->Ext = at;
    p->Flags2 = at[1];
    if (p->Flags2 & OIF2_HAS_NEW_CORR_DESC)
      p->CorrIncrement = 2;
    if (p->Flags2 & 0x40)
      p->CorrIncrement = 12;
    at += at[0];
  }
  p->Params = at;
}

static void init_stub_message(
  PMIDL_STUB_MESSAGE m,
  PRPC_MESSAGE msg,
  PMIDL_STUB_DESC desc,
  const KRPC_NDR_PROC *p)
{
  memset(m, 0, sizeof(*m));
  m->RpcMsg = msg;
  m->StubDesc = desc;
  m->pfnAllocate = desc->pfnAllocate;
  m->pfnFree = desc->pfnFree;
  m->IsClient = TRUE;
  m->dwDestContext = 2;
  m->fIsOicf = 1;

  if (p) {
    m->CorrDespIncrement = (unsigned char)p->CorrIncrement;
    m->fHasNewCorrDesc = (p->Flags2 & OIF2_HAS_NEW_CORR_DESC) != 0;
    m->fHasExtensions = p->Ext != nullptr;
    m->fHasReturn = (p->Oi2Flags & OIF_HAS_RETURN) != 0;
  }
  if (desc->pMallocFreeStruct) {
    m->pfnAllocate = desc->pMallocFreeStruct->pfnAllocate;
    m->pfnFree = desc->pMallocFreeStruct->pfnFree;
  }
  if (desc->Version > NDR_VERSION_NEWEST)
    ExRaiseStatus(RPC_X_WRONG_STUB_VERSION);
}

void RPC_ENTRY NdrClientInitializeNew(
  PRPC_MESSAGE rpc_msg,
  PMIDL_STUB_MESSAGE m,
  PMIDL_STUB_DESC desc,
  unsigned int proc_num)
{
  memset(rpc_msg, 0, sizeof(*rpc_msg));
  rpc_msg->RpcInterfaceInformation = desc->RpcInterfaceInformation;
  rpc_msg->ProcNum = proc_num;
  rpc_msg->DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
  init_stub_message(m, rpc_msg, desc, nullptr);
  m->fIsOicf = 0;
}

void RPC_ENTRY NdrClientInitialize(
  PRPC_MESSAGE rpc_msg,
  PMIDL_STUB_MESSAGE m,
  PMIDL_STUB_DESC desc,
  unsigned int proc_num)
{
  NdrClientInitializeNew(rpc_msg, m, desc, proc_num);
}

static BOOLEAN is_ptr_fc(uchar fc)
{
  return (fc >= FC_RP && fc <= FC_FP) || fc == FC_IP || fc == FC_BIND_CONTEXT;
}

static void walk_param(
  PMIDL_STUB_MESSAGE m,
  NDR_PASS pass,
  const KRPC_NDR_PROC *p,
  const KRPC_NDR_PARAM *prm,
  uchar *slot)
{
  PFORMAT_STRING type = p->Types + prm->TypeOffset;
  m->fIsIn = (prm->Attrs & PA_IS_IN) != 0;
  m->fIsOut = (prm->Attrs & PA_IS_OUT) != 0;

  if (is_ptr_fc(type[0])) {
    NdrpWalkTop(m, pass, (uchar **)slot, type, 0);
    return;
  }

  uchar *obj = (prm->Attrs & PA_IS_BY_VALUE) ? slot : *(uchar **)slot;
  NdrpWalkTop(m, pass, &obj, type, 0);
  if (pass == NDR_UNMARSHAL && !(prm->Attrs & PA_IS_BY_VALUE))
    *(uchar **)slot = obj;
}

static void walk_simple(
  PMIDL_STUB_MESSAGE m,
  NDR_PASS pass,
  uchar *slot,
  uchar fc)
{
  NDRC c = {m, pass, nullptr};
  NdrpSimple(&c, slot, fc);
}

static void size_params(PMIDL_STUB_MESSAGE m, const KRPC_NDR_PROC *p)
{
  m->BufferLength = p->ClientSize;
  if (!(p->Oi2Flags & OIF_CLIENT_MUST_SIZE))
    return;

  for (ULONG i = 0; i < p->NumParams; i++) {
    const uchar *d = p->Params + 6 * i;
    KRPC_NDR_PARAM prm = {
      *(const USHORT *)d,
      *(const USHORT *)(d + 2),
      *(const USHORT *)(d + 4),
      d[4],
    };
    if ((prm.Attrs & (PA_MUST_SIZE | PA_IS_IN | PA_IS_PIPE)) !=
        (PA_MUST_SIZE | PA_IS_IN))
      continue;

    uchar *slot = p->Args + prm.Offset;
    if (prm.Attrs & 0x800) {
      m->BufferLength = ((m->BufferLength + 3u) & ~3u) + 4u;
      continue;
    }
    if (prm.Attrs & PA_IS_BASETYPE) {
      if (prm.Attrs & PA_IS_SIMPLE_REF)
        slot = *(uchar **)slot;
      walk_simple(m, NDR_SIZE, slot, prm.BaseType);
      continue;
    }
    walk_param(m, NDR_SIZE, p, &prm, slot);
  }
}

static void marshal_params(PMIDL_STUB_MESSAGE m, const KRPC_NDR_PROC *p)
{
  for (ULONG i = 0; i < p->NumParams; i++) {
    const uchar *d = p->Params + 6 * i;
    KRPC_NDR_PARAM prm = {
      *(const USHORT *)d,
      *(const USHORT *)(d + 2),
      *(const USHORT *)(d + 4),
      d[4],
    };
    if ((prm.Attrs & (PA_IS_IN | PA_IS_PIPE)) != PA_IS_IN)
      continue;

    uchar *slot = p->Args + prm.Offset;
    if (prm.Attrs & 0x800) {
      NDRC c = {m, NDR_MARSHAL, nullptr};
      NdrpAlign(&c, 3);
      *(ULONG *)NdrpTake(&c, 4) = *(ULONG_PTR *)slot != 0;
      continue;
    }
    if (prm.Attrs & PA_IS_BASETYPE) {
      if (prm.Attrs & PA_IS_SIMPLE_REF)
        slot = *(uchar **)slot;
      else if (prm.BaseType == FC_FLOAT)
        *(float *)slot = (float)*(double *)slot;
      if (prm.BaseType == FC_ENUM16 && (*(ULONG *)slot & 0xFFFF8000u))
        ExRaiseStatus(RPC_NT_ENUM_VALUE_OUT_OF_RANGE);
      walk_simple(m, NDR_MARSHAL, slot, prm.BaseType);
      continue;
    }
    walk_param(m, NDR_MARSHAL, p, &prm, slot);
  }
}

static void unmarshal_params(
  PMIDL_STUB_MESSAGE m,
  const KRPC_NDR_PROC *p,
  ULONG_PTR *ret)
{
  for (ULONG i = 0; i < p->NumParams; i++) {
    m->ParamNumber = (LONG)i;
    const uchar *d = p->Params + 6 * i;
    KRPC_NDR_PARAM prm = {
      *(const USHORT *)d,
      *(const USHORT *)(d + 2),
      *(const USHORT *)(d + 4),
      d[4],
    };
    if ((prm.Attrs & PA_IS_PIPE) || !(prm.Attrs & PA_IS_OUT))
      continue;

    uchar *slot = (prm.Attrs & PA_IS_RETURN)
      ? (uchar *)ret
      : p->Args + prm.Offset;
    if (prm.Attrs & PA_IS_BASETYPE) {
      if (prm.Attrs & PA_IS_SIMPLE_REF)
        slot = *(uchar **)slot;
      walk_simple(m, NDR_UNMARSHAL, slot, prm.BaseType);
      continue;
    }
    walk_param(m, NDR_UNMARSHAL, p, &prm, slot);
  }
}

static void zero_out_params(PMIDL_STUB_MESSAGE m, const KRPC_NDR_PROC *p)
{
  for (ULONG i = 0; i < p->NumParams; i++) {
    const uchar *d = p->Params + 6 * i;
    KRPC_NDR_PARAM prm = {
      *(const USHORT *)d,
      *(const USHORT *)(d + 2),
      *(const USHORT *)(d + 4),
      d[4],
    };
    if ((prm.Attrs & (PA_IS_OUT | PA_IS_IN | PA_IS_RETURN | PA_IS_PIPE)) !=
        PA_IS_OUT)
      continue;

    uchar *slot = p->Args + prm.Offset;
    __try {
      if (prm.Attrs & PA_IS_BASETYPE) {
        if ((prm.Attrs & PA_IS_SIMPLE_REF) && *(uchar **)slot)
          memset(*(uchar **)slot, 0, NdrSimpleMem[prm.BaseType]);
        continue;
      }
      PFORMAT_STRING type = p->Types + prm.TypeOffset;
      uchar *obj = *(uchar **)slot;
      if (!obj)
        continue;
      if (type[0] == FC_RP) {
        if (type[1] & FC_POINTER_DEREF) {
          *(void **)obj = nullptr;
          continue;
        }
        if (type[1] & FC_SIMPLE_POINTER) {
          memset(obj, 0, NdrSimpleMem[type[2]]);
          continue;
        }
        type = type + 2 + *(const short *)(type + 2);
      }
      SIZE_T sz = NdrpOutMemory(m, type);
      if (sz <= NDR_MAX_ALLOC)
        memset(obj, 0, sz);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
  }
}

static RPC_BINDING_HANDLE resolve_call_handle(
  PMIDL_STUB_MESSAGE m,
  const KRPC_NDR_PROC *p,
  void **generic_bound,
  const GENERIC_BINDING_ROUTINE_PAIR **generic_pair)
{
  PMIDL_STUB_DESC desc = (PMIDL_STUB_DESC)m->StubDesc;
  *generic_bound = nullptr;
  *generic_pair = nullptr;

  if (p->HandleType == 0) {
    PFORMAT_STRING h = p->HandleDesc;
    uchar *slot = p->Args + *(const USHORT *)(h + 2);
    switch (h[0]) {
      case FC_BIND_PRIMITIVE:
        if (h[1] & HANDLE_PARAM_IS_VIA_PTR)
          slot = *(uchar **)slot;
        return *(RPC_BINDING_HANDLE *)slot;
      case FC_BIND_CONTEXT: {
        if (h[1] & HANDLE_PARAM_IS_VIA_PTR)
          slot = *(uchar **)slot;
        NDR_CCONTEXT ctx = *(NDR_CCONTEXT *)slot;
        if (!ctx)
          ExRaiseStatus(RPC_NT_SS_IN_NULL_CONTEXT);
        RPC_BINDING_HANDLE b = NDRCContextBinding(ctx);
        if (!b)
          ExRaiseStatus(STATUS_INVALID_HANDLE);
        return b;
      }
      case FC_BIND_GENERIC: {
        const GENERIC_BINDING_ROUTINE_PAIR *pair =
          &desc->aGenericBindingRoutinePairs[h[4]];
        uchar sz = h[1] & 0x0Fu;
        ULONG_PTR val = 0;
        uchar *src = (h[1] & HANDLE_PARAM_IS_VIA_PTR) ? *(uchar **)slot : slot;
        switch (sz) {
          case 1:
            val = *src;
            break;
          case 2:
            val = *(USHORT *)src;
            break;
          case 4:
            val = *(ULONG *)src;
            break;
          default:
            val = *(ULONG_PTR *)src;
            break;
        }
        void *bound = pair->pfnBind((void *)val);
        if (!bound)
          ExRaiseStatus(RPC_NT_INVALID_BINDING);
        *generic_bound = (void *)val;
        *generic_pair = pair;
        return bound;
      }
      default:
        ExRaiseStatus(RPC_NT_INTERNAL_ERROR);
    }
  }

  switch (p->HandleType) {
    case FC_BIND_PRIMITIVE:
      return *desc->IMPLICIT_HANDLE_INFO.pPrimitiveHandle;
    case FC_BIND_GENERIC: {
      PGENERIC_BINDING_INFO info = desc->IMPLICIT_HANDLE_INFO.pGenericBindingInfo;
      void *bound = info->pfnBind(info->pObj);
      if (!bound)
        ExRaiseStatus(RPC_NT_INVALID_BINDING);
      *generic_bound = info->pObj;
      *generic_pair = (const GENERIC_BINDING_ROUTINE_PAIR *)info;
      return bound;
    }
    case FC_AUTO_HANDLE:
      ExRaiseStatus(RPC_NT_NO_BINDINGS);
    default:
      ExRaiseStatus(RPC_NT_INTERNAL_ERROR);
  }
  return nullptr;
}

static const MIDL_SYNTAX_INFO *find_syntax(
  const MIDL_SYNTAX_INFO *list,
  ULONG_PTR count,
  const GUID *guid,
  USHORT major)
{
  for (ULONG_PTR i = 0; list && i < count; i++) {
    if (memcmp(&list[i].TransferSyntax.SyntaxGUID, guid, sizeof(GUID)) == 0 &&
        list[i].TransferSyntax.SyntaxVersion.MajorVersion == major)
      return &list[i];
  }
  return nullptr;
}

static NTSTATUS map_comm_or_fault(
  ULONG *comm,
  ULONG *fault,
  NTSTATUS status)
{
  if (!status)
    return STATUS_SUCCESS;

  BOOLEAN is_comm =
    status == RPC_NT_SERVER_UNAVAILABLE ||
    status == RPC_NT_CALL_FAILED ||
    status == RPC_NT_CALL_FAILED_DNE ||
    status == RPC_NT_PROTOCOL_ERROR ||
    status == RPC_NT_UNSUPPORTED_TRANS_SYN ||
    status == RPC_NT_UNSUPPORTED_TYPE ||
    status == RPC_NT_PROCNUM_OUT_OF_RANGE ||
    status == RPC_NT_UNKNOWN_IF;

  if (is_comm && comm) {
    *comm = (ULONG)status;
    return STATUS_SUCCESS;
  }
  if (!is_comm && fault) {
    *fault = (ULONG)status;
    return STATUS_SUCCESS;
  }
  return status;
}

static CLIENT_CALL_RETURN run_client_call(
  PMIDL_STUB_DESC desc,
  PFORMAT_STRING format,
  uchar *args,
  BOOLEAN is_async)
{
  KRPC_NDR_PROC p;
  parse_proc(format, &p);
  p.Types = desc->pFormatTypes;
  p.Args = args;

  PKRPC_ASYNC_STATE async = is_async ? *(PKRPC_ASYNC_STATE *)args : nullptr;
  if (is_async &&
      (!async || async->Size != sizeof(*async) ||
       async->Signature != KRPC_ASYNC_SIGNATURE))
    ExRaiseStatus(RPC_NT_INVALID_ASYNC_HANDLE);

  RPC_MESSAGE msg = {};
  MIDL_STUB_MESSAGE m = {};
  CLIENT_CALL_RETURN result = {.Simple = 0};
  ULONG_PTR ret[2] = {0, 0};

  msg.RpcInterfaceInformation = desc->RpcInterfaceInformation;
  msg.ProcNum = p.ProcNum;
  msg.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
  msg.RpcFlags = p.RpcFlags;
  init_stub_message(&m, &msg, desc, &p);
  m.StackTop = args;
  m.pContext = (struct _NDR_PROC_CONTEXT *)&p;

  void *generic_bound = nullptr;
  const GENERIC_BINDING_ROUTINE_PAIR *generic_pair = nullptr;
  NTSTATUS exception = STATUS_SUCCESS;
  BOOLEAN failed = FALSE;

  __try {
    if (p.OiFlags & Oi_FULL_PTR_USED)
      m.FullPtrXlatTables = NdrFullPointerXlatInit(0, XLAT_CLIENT);

    RPC_BINDING_HANDLE handle = resolve_call_handle(
      &m, &p, &generic_bound, &generic_pair);
    msg.Handle = handle;

    for (ULONG i = 0; i < p.NumParams; i++) {
      const uchar *d = p.Params + 6 * i;
      ULONG attrs = *(const USHORT *)d;
      if (attrs & PA_IS_RETURN)
        continue;
      if (((attrs & PA_IS_SIMPLE_REF) ||
           ((attrs & (PA_IS_OUT | PA_IS_BASETYPE)) == PA_IS_OUT &&
            desc->pFormatTypes[*(const USHORT *)(d + 4)] == FC_RP)) &&
          !*(void **)(args + *(const USHORT *)(d + 2)))
        ExRaiseStatus(RPC_NT_NULL_REF_POINTER);
    }

    size_params(&m, &p);
    m.BufferLength += NDR_BUFFER_SLACK;
    msg.BufferLength = m.BufferLength;

    NTSTATUS st = I_RpcGetBuffer(&msg);
    if (!NT_SUCCESS(st))
      ExRaiseStatus(st);
    m.Buffer = m.BufferStart = (unsigned char *)msg.Buffer;
    m.BufferEnd = m.BufferStart + msg.BufferLength;
    m.fBufferValid = 1;

    marshal_params(&m, &p);
    msg.BufferLength = (ULONG)(m.Buffer - (unsigned char *)msg.Buffer);
    m.fBufferValid = 0;

    st = KrpcSendReceive(&msg, FALSE);
    if (!NT_SUCCESS(st))
      ExRaiseStatus(st);
    m.Buffer = m.BufferStart = (unsigned char *)msg.Buffer;
    m.BufferEnd = m.BufferStart + msg.BufferLength;
    m.fBufferValid = 1;

    m.fIsIn = 0;
    unmarshal_params(&m, &p, ret);
    NdrpCheckDeferred(&m);
  }
  __except (EXCEPTION_EXECUTE_HANDLER) {
    exception = (NTSTATUS)GetExceptionCode();
    failed = TRUE;
  }

  __try {
    if (failed)
      zero_out_params(&m, &p);
    if (msg.Buffer)
      I_RpcFreeBuffer(&msg);
    NdrpCheckRelease(&m);
    if (m.FullPtrXlatTables)
      NdrFullPointerXlatFree(m.FullPtrXlatTables);
    if (generic_pair) {
      if (p.HandleType == 0)
        generic_pair->pfnUnbind(generic_bound, (uchar *)msg.Handle);
      else
        ((PGENERIC_BINDING_INFO)generic_pair)->pfnUnbind(
          generic_bound, (uchar *)msg.Handle);
    }
  }
  __except (EXCEPTION_EXECUTE_HANDLER) {
  }

  if (is_async) {
    NTSTATUS finish = KrpcAsyncFinish(
      async, failed ? exception : STATUS_SUCCESS,
      ret[0], (p.Oi2Flags & OIF_HAS_RETURN) != 0);
    if (!NT_SUCCESS(finish))
      ExRaiseStatus(finish);
    return result;
  }

  if (failed) {
    if (p.OiFlags & Oi_HAS_COMM_OR_FAULT) {
      const COMM_FAULT_OFFSETS *off = &desc->CommFaultOffsets[p.ProcNum];
      ULONG *comm = (off->CommOffset == -1 || off->CommOffset == -2)
        ? nullptr
        : *(ULONG **)(args + off->CommOffset);
      ULONG *fault = (off->FaultOffset == -1 || off->FaultOffset == -2)
        ? nullptr
        : *(ULONG **)(args + off->FaultOffset);
      NTSTATUS left = map_comm_or_fault(comm, fault, exception);
      if (!NT_SUCCESS(left))
        ExRaiseStatus(left);
      return result;
    }
    ExRaiseStatus(exception);
  }

  if (p.Oi2Flags & OIF_HAS_RETURN)
    result.Simple = (LONG_PTR)ret[0];
  return result;
}

static CLIENT_CALL_RETURN run_dual_client_call(
  MIDL_STUBLESS_PROXY_INFO *info,
  ULONG proc,
  void *return_value,
  uchar *args,
  BOOLEAN is_async)
{
  MIDL_STUB_DESC desc = *info->pStubDesc;
  PFORMAT_STRING procs = info->ProcFormatString;
  const unsigned short *offsets = info->FormatStringOffset;

  if (info->pSyntaxInfo) {
    ULONG_PTR count = info->nCount ? info->nCount : 2;
    const MIDL_SYNTAX_INFO *ndr64 = find_syntax(
      info->pSyntaxInfo, count, &g_krpc_ndr64_guid, 1);
    const MIDL_SYNTAX_INFO *ndr20 = find_syntax(
      info->pSyntaxInfo, count, &g_krpc_ndr20_guid, 2);

    BOOLEAN prefer_ndr64 = (ndr64 != nullptr);
    if (prefer_ndr64)
      return KrpcNdr64ClientCall(info, ndr64, proc, return_value, args, is_async);

    if (!ndr20) {
      if (is_async) {
        KrpcAsyncFinish(
          *(PKRPC_ASYNC_STATE *)args, RPC_NT_UNSUPPORTED_TRANS_SYN, 0, FALSE);
        return (CLIENT_CALL_RETURN){.Simple = 0};
      }
      ExRaiseStatus(RPC_NT_UNSUPPORTED_TRANS_SYN);
    }

    procs = ndr20->ProcString;
    offsets = ndr20->FmtStringOffset;
    desc.pFormatTypes = ndr20->TypeString;
    if (ndr20->aUserMarshalQuadruple)
      desc.aUserMarshalQuadruple =
        (const USER_MARSHAL_ROUTINE_QUADRUPLE *)ndr20->aUserMarshalQuadruple;
  }

  return run_client_call(&desc, procs + offsets[proc], args, is_async);
}

CLIENT_CALL_RETURN RPC_VAR_ENTRY NdrClientCall2(
  PMIDL_STUB_DESC desc,
  PFORMAT_STRING format,
  ...)
{
  va_list ap;
  va_start(ap, format);
  CLIENT_CALL_RETURN r = run_client_call(desc, format, (uchar *)ap, FALSE);
  va_end(ap);
  return r;
}

CLIENT_CALL_RETURN RPC_VAR_ENTRY NdrClientCall3(
  MIDL_STUBLESS_PROXY_INFO *info,
  ULONG proc,
  void *return_value,
  ...)
{
  va_list ap;
  va_start(ap, return_value);
  CLIENT_CALL_RETURN r = run_dual_client_call(
    info, proc, return_value, (uchar *)ap, FALSE);
  va_end(ap);
  return r;
}

CLIENT_CALL_RETURN RPC_VAR_ENTRY NdrAsyncClientCall(
  PMIDL_STUB_DESC desc,
  PFORMAT_STRING format,
  ...)
{
  va_list ap;
  va_start(ap, format);
  CLIENT_CALL_RETURN r = run_client_call(desc, format, (uchar *)ap, TRUE);
  va_end(ap);
  return r;
}

CLIENT_CALL_RETURN RPC_VAR_ENTRY Ndr64AsyncClientCall(
  MIDL_STUBLESS_PROXY_INFO *info,
  ULONG proc,
  void *return_value,
  ...)
{
  va_list ap;
  va_start(ap, return_value);
  CLIENT_CALL_RETURN r = run_dual_client_call(
    info, proc, return_value, (uchar *)ap, TRUE);
  va_end(ap);
  return r;
}
