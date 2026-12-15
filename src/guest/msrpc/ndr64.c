#include "engine.h"

#define FC64_INT8 0x01u
#define FC64_UINT8 0x02u
#define FC64_INT16 0x03u
#define FC64_UINT16 0x04u
#define FC64_INT32 0x05u
#define FC64_UINT32 0x06u
#define FC64_INT64 0x07u
#define FC64_UINT64 0x08u
#define FC64_FLOAT32 0x0Bu
#define FC64_FLOAT64 0x0Cu
#define FC64_CHAR 0x10u
#define FC64_WCHAR 0x11u
#define FC64_INT3264 0x12u
#define FC64_ERROR_STATUS_T 0x13u
#define FC64_POINTER 0x14u

#define FC64_RP 0x20u
#define FC64_UP 0x21u
#define FC64_OP 0x22u
#define FC64_FP 0x23u

#define FC64_STRUCT 0x30u
#define FC64_PSTRUCT 0x31u
#define FC64_CONF_STRUCT 0x32u
#define FC64_CONF_PSTRUCT 0x33u
#define FC64_BOGUS_STRUCT 0x34u
#define FC64_FORCED_BOGUS_STRUCT 0x35u
#define FC64_CONF_BOGUS_STRUCT 0x36u
#define FC64_FORCED_CONF_BOGUS_STRUCT 0x37u

#define FC64_FIX_ARRAY 0x40u
#define FC64_CONF_ARRAY 0x41u
#define FC64_CONFVAR_ARRAY 0x42u
#define FC64_VAR_ARRAY 0x43u
#define FC64_FIX_BOGUS_ARRAY 0x44u
#define FC64_CONF_BOGUS_ARRAY 0x45u
#define FC64_CONFVAR_BOGUS_ARRAY 0x46u
#define FC64_VAR_BOGUS_ARRAY 0x47u

#define FC64_ENCAP_UNION 0x50u
#define FC64_NON_ENCAP_UNION 0x51u

#define FC64_CHAR_STRING 0x60u
#define FC64_WCHAR_STRING 0x61u
#define FC64_STRUCT_STRING 0x62u
#define FC64_CONF_CHAR_STRING 0x63u
#define FC64_CONF_WCHAR_STRING 0x64u
#define FC64_CONF_STRUCT_STRING 0x65u

#define FC64_BIND_CONTEXT 0x70u
#define FC64_EMBEDDED_COMPLEX 0x75u

#define FC64_NO_REPEAT 0x80u
#define FC64_FIXED_REPEAT 0x81u
#define FC64_VARIABLE_REPEAT 0x82u

#define FC64_STRUCTPADN 0x90u
#define FC64_BUFFER_ALIGN 0x91u
#define FC64_SIMPLE_REGION 0x92u
#define FC64_END 0x93u

#define FC64_RANGE 0xA4u

#define NDR64_FC_EXPLICIT_HANDLE 0u
#define NDR64_FC_BIND_GENERIC 1u
#define NDR64_FC_BIND_PRIMITIVE 2u

#define NDR64_PTR_DEREF 0x10u

#define NDR64_EXPR_CONST32 1u
#define NDR64_EXPR_CONST64 2u
#define NDR64_EXPR_VAR 3u
#define NDR64_EXPR_OPER 4u
#define NDR64_EXPR_NOOP 5u

#define NDR64_OP_UNARY_PLUS 0x01u
#define NDR64_OP_UNARY_MINUS 0x02u
#define NDR64_OP_UNARY_NOT 0x03u
#define NDR64_OP_UNARY_COMPLEMENT 0x04u
#define NDR64_OP_UNARY_INDIRECTION 0x05u
#define NDR64_OP_UNARY_CAST 0x06u
#define NDR64_OP_PLUS 0x09u
#define NDR64_OP_MINUS 0x0Au
#define NDR64_OP_STAR 0x0Bu
#define NDR64_OP_SLASH 0x0Cu
#define NDR64_OP_MOD 0x0Du
#define NDR64_OP_LSHIFT 0x0Eu
#define NDR64_OP_RSHIFT 0x0Fu
#define NDR64_OP_LT 0x10u
#define NDR64_OP_LE 0x11u
#define NDR64_OP_GE 0x12u
#define NDR64_OP_GT 0x13u
#define NDR64_OP_EQ 0x14u
#define NDR64_OP_NE 0x15u
#define NDR64_OP_AND 0x16u
#define NDR64_OP_OR 0x17u
#define NDR64_OP_XOR 0x18u
#define NDR64_OP_LOG_AND 0x19u
#define NDR64_OP_LOG_OR 0x1Au

typedef struct NDR64_PROC_FORMAT {
  ULONG Flags;
  ULONG StackSize;
  ULONG ConstantClientBufferSize;
  ULONG ConstantServerBufferSize;
  USHORT RpcFlags;
  USHORT FloatDoubleMask;
  USHORT NumberOfParams;
  USHORT ExtensionSize;
} NDR64_PROC_FORMAT;

typedef struct NDR64_PARAM_FORMAT {
  const void *Type;
  USHORT Attributes;
  USHORT Reserved;
  ULONG StackOffset;
} NDR64_PARAM_FORMAT;

typedef struct NDR64_BIND_HDR {
  UCHAR HandleType;
  UCHAR Flags;
  USHORT StackOffset;
  UCHAR RoutineIndex;
  UCHAR SizeOrOrdinal;
} NDR64_BIND_HDR;

typedef struct NDR64_POINTER_FORMAT {
  UCHAR FormatCode;
  UCHAR Flags;
  USHORT Reserved;
  const void *Pointee;
} NDR64_POINTER_FORMAT;

typedef struct NDR64_STRUCT_HDR {
  UCHAR FormatCode;
  UCHAR Alignment;
  UCHAR Flags;
  UCHAR Reserve;
  ULONG MemorySize;
} NDR64_STRUCT_HDR;

typedef struct NDR64_CONF_STRUCT_HDR {
  NDR64_STRUCT_HDR Base;
  const void *ArrayDesc;
} NDR64_CONF_STRUCT_HDR;

typedef struct NDR64_BOGUS_STRUCT_HDR {
  NDR64_STRUCT_HDR Base;
  const void *OrigMemberLayout;
  const void *OrigPointerLayout;
  const void *PointerLayout;
} NDR64_BOGUS_STRUCT_HDR;

typedef struct NDR64_CONF_BOGUS_STRUCT_HDR {
  NDR64_BOGUS_STRUCT_HDR Base;
  const void *ConfArrayDesc;
} NDR64_CONF_BOGUS_STRUCT_HDR;

typedef struct NDR64_FIX_ARRAY_HDR {
  UCHAR FormatCode;
  UCHAR Alignment;
  UCHAR Flags;
  UCHAR Reserved;
  ULONG TotalSize;
} NDR64_FIX_ARRAY_HDR;

typedef struct NDR64_CONF_ARRAY_HDR {
  UCHAR FormatCode;
  UCHAR Alignment;
  UCHAR Flags;
  UCHAR Reserved;
  ULONG ElementSize;
  const void *ConfDesc;
} NDR64_CONF_ARRAY_HDR;

typedef struct NDR64_CONFVAR_ARRAY_HDR {
  UCHAR FormatCode;
  UCHAR Alignment;
  UCHAR Flags;
  UCHAR Reserved;
  ULONG ElementSize;
  const void *ConfDesc;
  const void *VarDesc;
} NDR64_CONFVAR_ARRAY_HDR;

typedef struct NDR64_VAR_ARRAY_HDR {
  UCHAR FormatCode;
  UCHAR Alignment;
  UCHAR Flags;
  UCHAR Reserved;
  ULONG TotalSize;
  ULONG ElementSize;
  const void *VarDesc;
} NDR64_VAR_ARRAY_HDR;

typedef struct NDR64_BOGUS_ARRAY_HDR {
  UCHAR FormatCode;
  UCHAR Alignment;
  UCHAR Flags;
  UCHAR NumberDims;
  ULONG NumberElements;
  const void *Element;
} NDR64_BOGUS_ARRAY_HDR;

typedef struct NDR64_CONFVAR_BOGUS_ARRAY_HDR {
  NDR64_BOGUS_ARRAY_HDR Fixed;
  const void *ConfDesc;
  const void *VarDesc;
  const void *OffsetDesc;
} NDR64_CONFVAR_BOGUS_ARRAY_HDR;

typedef struct NDR64_STRING_HDR {
  UCHAR FormatCode;
  UCHAR Flags;
  USHORT ElementSize;
} NDR64_STRING_HDR;

typedef struct NDR64_NONCONF_STRING_HDR {
  NDR64_STRING_HDR Header;
  ULONG TotalSize;
} NDR64_NONCONF_STRING_HDR;

typedef struct NDR64_SIZED_STRING_HDR {
  NDR64_STRING_HDR Header;
  const void *SizeDesc;
} NDR64_SIZED_STRING_HDR;

typedef struct NDR64_ENCAP_UNION_HDR {
  UCHAR FormatCode;
  UCHAR Alignment;
  UCHAR Flags;
  UCHAR SwitchType;
  ULONG MemoryOffset;
  ULONG MemorySize;
  ULONG Reserved;
} NDR64_ENCAP_UNION_HDR;

typedef struct NDR64_NONENCAP_UNION_HDR {
  UCHAR FormatCode;
  UCHAR Alignment;
  UCHAR Flags;
  UCHAR SwitchType;
  ULONG MemorySize;
  const void *SwitchDesc;
  ULONG Reserved;
} NDR64_NONENCAP_UNION_HDR;

typedef struct NDR64_UNION_ARM_SELECTOR {
  UCHAR Reserved1;
  UCHAR Alignment;
  USHORT Reserved2;
  ULONG Arms;
} NDR64_UNION_ARM_SELECTOR;

typedef struct NDR64_UNION_ARM {
  LONG64 CaseValue;
  const void *Type;
  ULONG Reserved;
} NDR64_UNION_ARM;

typedef struct NDR64_PTR_REPEAT {
  UCHAR FormatCode;
  UCHAR Flags;
  USHORT Reserved;
  ULONG Increment;
  ULONG OffsetToArray;
  ULONG NumberOfPointers;
} NDR64_PTR_REPEAT;

typedef struct NDR64_QITEM {
  struct NDR64_QITEM *Next;
  uchar **Slot;
  const void *Format;
  uchar *ParentMem;
} NDR64_QITEM;

typedef struct NDR64_CTX {
  PMIDL_STUB_MESSAGE M;
  NDR_PASS Pass;
  uchar *Memory;
  NDR64_QITEM *QHead;
  NDR64_QITEM *QTail;
  ULONG NextRefId;
  ULONG Depth;
} NDR64_CTX;

static ULONG simple_size(UCHAR fc)
{
  switch (fc) {
    case FC64_INT8:
    case FC64_UINT8:
    case FC64_CHAR:
      return 1;
    case FC64_INT16:
    case FC64_UINT16:
    case FC64_WCHAR:
      return 2;
    case FC64_INT32:
    case FC64_UINT32:
    case FC64_FLOAT32:
    case FC64_ERROR_STATUS_T:
      return 4;
    case FC64_INT64:
    case FC64_UINT64:
    case FC64_FLOAT64:
    case FC64_INT3264:
      return 8;
    default:
      return 0;
  }
}

static void *ndr64_alloc(NDR64_CTX *c, SIZE_T sz)
{
  SIZE_T n = sz ? sz : 1;
  void *p = c->M->pfnAllocate
    ? c->M->pfnAllocate(n)
    : NdrpPoolAllocate(n);
  if (!p)
    ExRaiseStatus(STATUS_NO_MEMORY);
  memset(p, 0, n);
  return p;
}

static void ndr64_align(NDR64_CTX *c, ULONG mask)
{
  if (!mask)
    return;

  if (c->Pass == NDR_SIZE) {
    ULONG len = c->M->BufferLength;
    ULONG aligned = (len + mask) & ~mask;
    if (aligned < len)
      ExRaiseStatus(RPC_NT_INVALID_BOUND);
    c->M->BufferLength = aligned;
    return;
  }

  ULONG_PTR cur = (ULONG_PTR)c->M->Buffer;
  ULONG_PTR aligned = (cur + mask) & ~(ULONG_PTR)mask;
  if (c->Pass == NDR_MARSHAL) {
    while (cur < aligned)
      *(uchar *)cur++ = 0;
  }
  if ((uchar *)aligned > c->M->BufferEnd)
    ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
  c->M->Buffer = (uchar *)aligned;
}

static uchar *ndr64_take(NDR64_CTX *c, ULONG count)
{
  if (c->Pass == NDR_SIZE) {
    if (c->M->BufferLength + count < c->M->BufferLength)
      ExRaiseStatus(RPC_NT_INVALID_BOUND);
    c->M->BufferLength += count;
    return nullptr;
  }

  uchar *p = c->M->Buffer;
  if (p > c->M->BufferEnd || (SIZE_T)(c->M->BufferEnd - p) < count)
    ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
  c->M->Buffer = p + count;
  return p;
}

static ULONG64 ndr64_u64(NDR64_CTX *c, ULONG64 val)
{
  ndr64_align(c, 7);
  uchar *p = ndr64_take(c, 8);
  if (c->Pass == NDR_MARSHAL) {
    memcpy(p, &val, 8);
    return val;
  }
  if (c->Pass == NDR_UNMARSHAL) {
    ULONG64 v = 0;
    memcpy(&v, p, 8);
    return v;
  }
  return val;
}

static void ndr64_simple(NDR64_CTX *c, uchar *mem, UCHAR fc)
{
  ULONG sz = simple_size(fc);
  if (!sz)
    ExRaiseStatus(RPC_NT_UNSUPPORTED_TYPE);
  ndr64_align(c, sz - 1);
  uchar *p = ndr64_take(c, sz);
  if (c->Pass == NDR_MARSHAL)
    memcpy(p, mem, sz);
  else if (c->Pass == NDR_UNMARSHAL)
    memcpy(mem, p, sz);
}

static LONG64 read_var_typed(const uchar *addr, UCHAR vt)
{
  switch (vt) {
    case FC64_INT8:
      return *(const signed char *)addr;
    case FC64_UINT8:
    case FC64_CHAR:
      return *(const unsigned char *)addr;
    case FC64_INT16:
      return *(const short *)addr;
    case FC64_UINT16:
    case FC64_WCHAR:
      return *(const unsigned short *)addr;
    case FC64_INT32:
    case FC64_ERROR_STATUS_T:
      return *(const LONG *)addr;
    case FC64_UINT32:
      return *(const ULONG *)addr;
    case FC64_INT64:
    case FC64_INT3264:
      return *(const LONG64 *)addr;
    case FC64_UINT64:
      return (LONG64)*(const ULONG64 *)addr;
    default:
      return *(const LONG *)addr;
  }
}

static LONG64 eval_expr(NDR64_CTX *c, const uchar *expr, const uchar **next)
{
  UCHAR kind = expr[0];
  switch (kind) {
    case NDR64_EXPR_CONST32: {
      LONG v = *(const LONG *)(expr + 4);
      *next = expr + 8;
      return v;
    }
    case NDR64_EXPR_CONST64: {
      LONG64 v = *(const LONG64 *)(expr + 8);
      *next = expr + 16;
      return v;
    }
    case NDR64_EXPR_VAR: {
      LONG off = *(const LONG *)(expr + 4);
      const uchar *addr = c->Memory + off;
      *next = expr + 8;
      return read_var_typed(addr, expr[1]);
    }
    case NDR64_EXPR_NOOP: {
      const uchar *sub = expr + expr[1];
      return eval_expr(c, sub, next);
    }
    case NDR64_EXPR_OPER: {
      UCHAR op = expr[1];
      UCHAR cast_type = expr[2];
      const uchar *p = expr + 4;
      if (op >= NDR64_OP_UNARY_PLUS && op <= NDR64_OP_UNARY_CAST) {
        LONG64 a = eval_expr(c, p, next);
        switch (op) {
          case NDR64_OP_UNARY_PLUS:
            return a;
          case NDR64_OP_UNARY_MINUS:
            return -a;
          case NDR64_OP_UNARY_NOT:
            return !a;
          case NDR64_OP_UNARY_COMPLEMENT:
            return ~a;
          case NDR64_OP_UNARY_INDIRECTION:
            if (!a)
              ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
            return read_var_typed((const uchar *)(ULONG_PTR)a, cast_type);
          case NDR64_OP_UNARY_CAST:
            return a;
        }
      }
      LONG64 a = eval_expr(c, p, &p);
      LONG64 b = eval_expr(c, p, next);
      switch (op) {
        case NDR64_OP_PLUS: return a + b;
        case NDR64_OP_MINUS: return a - b;
        case NDR64_OP_STAR: return a * b;
        case NDR64_OP_SLASH: return b ? a / b : 0;
        case NDR64_OP_MOD: return b ? a % b : 0;
        case NDR64_OP_LSHIFT: return a << (b & 63);
        case NDR64_OP_RSHIFT: return a >> (b & 63);
        case NDR64_OP_LT: return a < b;
        case NDR64_OP_LE: return a <= b;
        case NDR64_OP_GE: return a >= b;
        case NDR64_OP_GT: return a > b;
        case NDR64_OP_EQ: return a == b;
        case NDR64_OP_NE: return a != b;
        case NDR64_OP_AND: return a & b;
        case NDR64_OP_OR: return a | b;
        case NDR64_OP_XOR: return a ^ b;
        case NDR64_OP_LOG_AND: return a && b;
        case NDR64_OP_LOG_OR: return a || b;
        default:
          ExRaiseStatus(RPC_NT_INTERNAL_ERROR);
      }
    }
    default:
      ExRaiseStatus(RPC_NT_INTERNAL_ERROR);
  }
  return 0;
}

static ULONG64 eval_corr_desc(NDR64_CTX *c, const void *desc)
{
  const uchar *p = (const uchar *)desc;
  UCHAR flags = p[0];
  const uchar *expr = p + 4;
  if (flags & 0x04u) {
    ULONG_PTR aligned = ((ULONG_PTR)expr + 7u) & ~(ULONG_PTR)7u;
    expr = (const uchar *)aligned + 24;
  }

  uchar *saved = c->Memory;
  if (flags & 0x01u)
    c->Memory = c->M->StackTop;

  const uchar *end = nullptr;
  LONG64 v = eval_expr(c, expr, &end);
  c->Memory = saved;
  return v < 0 ? 0ull : (ULONG64)v;
}

static SIZE_T ndr64_mem_size(const void *fmt)
{
  const uchar *f = (const uchar *)fmt;
  UCHAR fc = f[0];
  ULONG s = simple_size(fc);
  if (s)
    return s;

  switch (fc) {
    case FC64_RANGE:
      return simple_size(f[1]);
    case FC64_RP:
    case FC64_UP:
    case FC64_OP:
    case FC64_FP:
    case FC64_BIND_CONTEXT:
      return sizeof(void *);
    case FC64_STRUCT:
    case FC64_PSTRUCT:
    case FC64_CONF_STRUCT:
    case FC64_CONF_PSTRUCT:
    case FC64_BOGUS_STRUCT:
    case FC64_FORCED_BOGUS_STRUCT:
    case FC64_CONF_BOGUS_STRUCT:
    case FC64_FORCED_CONF_BOGUS_STRUCT:
      return ((const NDR64_STRUCT_HDR *)f)->MemorySize;
    case FC64_FIX_ARRAY:
      return ((const NDR64_FIX_ARRAY_HDR *)f)->TotalSize;
    case FC64_VAR_ARRAY:
      return ((const NDR64_VAR_ARRAY_HDR *)f)->TotalSize;
    case FC64_CHAR_STRING:
    case FC64_WCHAR_STRING:
    case FC64_STRUCT_STRING:
      return ((const NDR64_NONCONF_STRING_HDR *)f)->TotalSize;
    case FC64_ENCAP_UNION:
      return ((const NDR64_ENCAP_UNION_HDR *)f)->MemorySize;
    case FC64_NON_ENCAP_UNION:
      return ((const NDR64_NONENCAP_UNION_HDR *)f)->MemorySize;
    case FC64_EMBEDDED_COMPLEX:
      return ndr64_mem_size(*(const void *const *)(f + 8));
    default:
      return sizeof(void *);
  }
}

static void ndr64_walk(
  NDR64_CTX *c,
  uchar **slot,
  const void *fmt,
  BOOLEAN embedded);

static void ndr64_enqueue(
  NDR64_CTX *c,
  uchar **slot,
  const void *fmt)
{
  NDR64_QITEM *item = NdrpPoolAllocate(sizeof(*item));
  if (!item)
    ExRaiseStatus(STATUS_NO_MEMORY);
  item->Next = nullptr;
  item->Slot = slot;
  item->Format = fmt;
  item->ParentMem = c->Memory;
  if (c->QTail)
    c->QTail->Next = item;
  else
    c->QHead = item;
  c->QTail = item;
}

static void ndr64_drain_queue(NDR64_CTX *c)
{
  while (c->QHead) {
    NDR64_QITEM *item = c->QHead;
    c->QHead = item->Next;
    if (!c->QHead)
      c->QTail = nullptr;

    uchar *saved_mem = c->Memory;
    c->Memory = item->ParentMem;
    const NDR64_POINTER_FORMAT *pf = (const NDR64_POINTER_FORMAT *)item->Format;
    uchar **slot = item->Slot;
    NdrpPoolFree(item);

    uchar *pointee = *slot;
    if (c->Pass == NDR_UNMARSHAL) {
      if (pf->Flags & NDR64_PTR_DEREF) {
        if (!pointee) {
          pointee = ndr64_alloc(c, sizeof(void *));
          *slot = pointee;
        }
        ndr64_walk(c, (uchar **)pointee, pf->Pointee, FALSE);
      }
      else {
        ndr64_walk(c, slot, pf->Pointee, FALSE);
      }
    }
    else {
      if (pf->Flags & NDR64_PTR_DEREF) {
        ndr64_walk(c, (uchar **)pointee, pf->Pointee, FALSE);
      }
      else {
        ndr64_walk(c, slot, pf->Pointee, FALSE);
      }
    }
    c->Memory = saved_mem;
  }
}

static void ndr64_pointer(
  NDR64_CTX *c,
  uchar **slot,
  const NDR64_POINTER_FORMAT *pf,
  BOOLEAN embedded)
{
  UCHAR fc = pf->FormatCode;
  BOOLEAN is_ref = (fc == FC64_RP);

  if (!embedded) {
    if (!is_ref) {
      if (c->Pass == NDR_SIZE || c->Pass == NDR_MARSHAL) {
        ULONG64 ref = *slot ? (ULONG64)(++c->NextRefId) : 0ull;
        ndr64_u64(c, ref);
        if (!*slot)
          return;
      }
      else if (c->Pass == NDR_UNMARSHAL) {
        ULONG64 ref = ndr64_u64(c, 0);
        if (!ref) {
          *slot = nullptr;
          return;
        }
      }
    }
    else if (!*slot && c->Pass != NDR_UNMARSHAL) {
      ExRaiseStatus(RPC_NT_NULL_REF_POINTER);
    }

    if (pf->Flags & NDR64_PTR_DEREF) {
      if (c->Pass == NDR_UNMARSHAL && !*slot)
        *slot = ndr64_alloc(c, sizeof(void *));
      ndr64_walk(c, (uchar **)*slot, pf->Pointee, FALSE);
    }
    else {
      ndr64_walk(c, slot, pf->Pointee, FALSE);
    }
    return;
  }

  /* Embedded pointer: write/read 8-byte referent inline, queue pointee. */
  if (c->Pass == NDR_SIZE || c->Pass == NDR_MARSHAL) {
    if (is_ref && !*slot)
      ExRaiseStatus(RPC_NT_NULL_REF_POINTER);
    ULONG64 ref = *slot ? (ULONG64)(++c->NextRefId) : 0ull;
    ndr64_u64(c, ref);
    if (*slot)
      ndr64_enqueue(c, slot, pf);
  }
  else if (c->Pass == NDR_UNMARSHAL) {
    ULONG64 ref = ndr64_u64(c, 0);
    if (!ref) {
      *slot = nullptr;
    }
    else {
      *slot = nullptr;
      ndr64_enqueue(c, slot, pf);
    }
  }
}

static void ndr64_walk_pointer_layout(
  NDR64_CTX *c,
  uchar *base_mem,
  const uchar *layout,
  ULONG64 repeat_count)
{
  if (!layout)
    return;

  const uchar *p = layout;
  while (*p != FC64_END) {
    if (*p == FC64_NO_REPEAT) {
      p += 8;
      ULONG off = *(const ULONG *)p;
      p += 8;
      const NDR64_POINTER_FORMAT *pf = (const NDR64_POINTER_FORMAT *)p;
      p += sizeof(*pf);
      uchar **slot = (uchar **)(base_mem + off);
      if (c->Pass == NDR_UNMARSHAL) {
        if (*slot) {
          *slot = nullptr;
          ndr64_enqueue(c, slot, pf);
        }
      }
      else {
        if (*slot)
          ndr64_enqueue(c, slot, pf);
      }
    }
    else if (*p == FC64_FIXED_REPEAT || *p == FC64_VARIABLE_REPEAT) {
      BOOLEAN fixed = (*p == FC64_FIXED_REPEAT);
      const NDR64_PTR_REPEAT *rep = (const NDR64_PTR_REPEAT *)p;
      p += sizeof(*rep);
      ULONG64 iters = repeat_count;
      if (fixed) {
        iters = *(const ULONG *)p;
        p += 8;
      }
      const uchar *inst_start = p;
      for (ULONG64 k = 0; k < iters; k++) {
        const uchar *ip = inst_start;
        for (ULONG n = 0; n < rep->NumberOfPointers; n++) {
          ULONG off = *(const ULONG *)ip;
          ip += 8;
          const NDR64_POINTER_FORMAT *pf = (const NDR64_POINTER_FORMAT *)ip;
          ip += sizeof(*pf);
          uchar **slot = (uchar **)(base_mem + k * rep->Increment + off);
          if (c->Pass == NDR_UNMARSHAL) {
            if (*slot) {
              *slot = nullptr;
              ndr64_enqueue(c, slot, pf);
            }
          }
          else if (*slot) {
            ndr64_enqueue(c, slot, pf);
          }
        }
      }
      p = inst_start + rep->NumberOfPointers * (8 + sizeof(NDR64_POINTER_FORMAT));
    }
    else {
      ExRaiseStatus(RPC_NT_UNSUPPORTED_TYPE);
    }
  }
}

static void ndr64_string(
  NDR64_CTX *c,
  uchar **slot,
  const NDR64_STRING_HDR *sh)
{
  UCHAR fc = sh->FormatCode;
  ULONG esz = sh->ElementSize ? sh->ElementSize : 1u;
  BOOLEAN is_conf =
    (fc == FC64_CONF_CHAR_STRING ||
     fc == FC64_CONF_WCHAR_STRING ||
     fc == FC64_CONF_STRUCT_STRING);
  BOOLEAN is_sized = is_conf && ((sh->Flags & 1u) != 0);

  if (c->Pass == NDR_SIZE || c->Pass == NDR_MARSHAL) {
    uchar *str = *slot;
    if (!str)
      ExRaiseStatus(RPC_NT_NULL_REF_POINTER);

    ULONG64 actual = 0;
    if (esz == 1)
      actual = strlen((const char *)str) + 1;
    else if (esz == 2)
      actual = wcslen((const WCHAR *)str) + 1;
    else
      actual = 1;

    if (is_conf) {
      ULONG64 max_cnt = actual;
      if (is_sized) {
        const NDR64_SIZED_STRING_HDR *ssh = (const NDR64_SIZED_STRING_HDR *)sh;
        max_cnt = eval_corr_desc(c, ssh->SizeDesc);
        if (actual > max_cnt)
          max_cnt = actual;
      }
      ndr64_u64(c, max_cnt);
    }
    ndr64_u64(c, 0);
    ndr64_u64(c, actual);

    ULONG bytes = (ULONG)(actual * esz);
    uchar *dst = ndr64_take(c, bytes);
    if (c->Pass == NDR_MARSHAL && bytes)
      memcpy(dst, str, bytes);
    return;
  }

  if (c->Pass == NDR_UNMARSHAL) {
    ULONG64 max_cnt = 0;
    if (is_conf)
      max_cnt = ndr64_u64(c, 0);
    ULONG64 offset = ndr64_u64(c, 0);
    ULONG64 actual = ndr64_u64(c, 0);

    if (offset != 0 || actual > NDR_MAX_ALLOC / esz)
      ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
    if (is_conf && actual > max_cnt)
      ExRaiseStatus(RPC_NT_BAD_STUB_DATA);

    ULONG64 alloc_elems = is_conf && max_cnt > actual ? max_cnt : actual;
    if (alloc_elems > NDR_MAX_ALLOC / esz)
      ExRaiseStatus(RPC_NT_BAD_STUB_DATA);

    ULONG bytes = (ULONG)(actual * esz);
    uchar *src = ndr64_take(c, bytes);
    if (!*slot)
      *slot = ndr64_alloc(c, (SIZE_T)(alloc_elems * esz));
    if (bytes)
      memcpy(*slot, src, bytes);
  }
}

static void ndr64_array(
  NDR64_CTX *c,
  uchar **slot,
  const uchar *f)
{
  UCHAR fc = f[0];
  UCHAR align = f[1];
  UCHAR flags = f[2];

  if (fc == FC64_FIX_ARRAY) {
    const NDR64_FIX_ARRAY_HDR *h = (const NDR64_FIX_ARRAY_HDR *)f;
    ndr64_align(c, align);
    uchar *wire = ndr64_take(c, h->TotalSize);
    if (c->Pass == NDR_MARSHAL) {
      if (!*slot)
        ExRaiseStatus(RPC_NT_NULL_REF_POINTER);
      memcpy(wire, *slot, h->TotalSize);
    }
    else if (c->Pass == NDR_UNMARSHAL) {
      if (!*slot)
        *slot = ndr64_alloc(c, h->TotalSize);
      memcpy(*slot, wire, h->TotalSize);
    }
    if (flags & 1u)
      ndr64_walk_pointer_layout(c, *slot, f + sizeof(*h), 0);
    return;
  }

  if (fc == FC64_CONF_ARRAY || fc == FC64_CONFVAR_ARRAY || fc == FC64_VAR_ARRAY) {
    ULONG esz = 1;
    const void *conf_desc = nullptr;
    const void *var_desc = nullptr;
    ULONG hdr_sz = 0;

    if (fc == FC64_CONF_ARRAY) {
      const NDR64_CONF_ARRAY_HDR *h = (const NDR64_CONF_ARRAY_HDR *)f;
      esz = h->ElementSize;
      conf_desc = h->ConfDesc;
      hdr_sz = sizeof(*h);
    }
    else if (fc == FC64_CONFVAR_ARRAY) {
      const NDR64_CONFVAR_ARRAY_HDR *h = (const NDR64_CONFVAR_ARRAY_HDR *)f;
      esz = h->ElementSize;
      conf_desc = h->ConfDesc;
      var_desc = h->VarDesc;
      hdr_sz = sizeof(*h);
    }
    else {
      const NDR64_VAR_ARRAY_HDR *h = (const NDR64_VAR_ARRAY_HDR *)f;
      esz = h->ElementSize;
      var_desc = h->VarDesc;
      hdr_sz = sizeof(*h);
    }
    if (!esz)
      esz = 1;

    ULONG64 max_cnt = 0;
    ULONG64 actual = 0;

    if (c->Pass == NDR_SIZE || c->Pass == NDR_MARSHAL) {
      if (conf_desc) {
        max_cnt = eval_corr_desc(c, conf_desc);
        ndr64_u64(c, max_cnt);
      }
      if (var_desc) {
        actual = eval_corr_desc(c, var_desc);
        ndr64_u64(c, 0);
        ndr64_u64(c, actual);
      }
      else {
        actual = max_cnt;
      }

      if (actual > NDR_MAX_ALLOC / esz)
        ExRaiseStatus(RPC_NT_INVALID_BOUND);
      ndr64_align(c, align);
      ULONG bytes = (ULONG)(actual * esz);
      uchar *wire = ndr64_take(c, bytes);
      if (c->Pass == NDR_MARSHAL && bytes) {
        if (!*slot)
          ExRaiseStatus(RPC_NT_NULL_REF_POINTER);
        memcpy(wire, *slot, bytes);
      }
    }
    else if (c->Pass == NDR_UNMARSHAL) {
      if (conf_desc)
        max_cnt = ndr64_u64(c, 0);
      if (var_desc) {
        ULONG64 offset = ndr64_u64(c, 0);
        actual = ndr64_u64(c, 0);
        if (offset != 0)
          ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
      }
      else {
        actual = max_cnt;
      }
      if (actual > NDR_MAX_ALLOC / esz)
        ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
      ULONG64 alloc_cnt = max_cnt > actual ? max_cnt : actual;
      if (alloc_cnt > NDR_MAX_ALLOC / esz)
        ExRaiseStatus(RPC_NT_BAD_STUB_DATA);

      ndr64_align(c, align);
      ULONG bytes = (ULONG)(actual * esz);
      uchar *wire = ndr64_take(c, bytes);
      if (!*slot)
        *slot = ndr64_alloc(c, (SIZE_T)(alloc_cnt * esz));
      if (bytes)
        memcpy(*slot, wire, bytes);
    }

    if (flags & 1u)
      ndr64_walk_pointer_layout(c, *slot, f + hdr_sz, actual);
    return;
  }

  /* Bogus arrays (0x44..0x47). */
  const NDR64_CONFVAR_BOGUS_ARRAY_HDR *bh =
    (const NDR64_CONFVAR_BOGUS_ARRAY_HDR *)f;
  SIZE_T elem_sz = ndr64_mem_size(bh->Fixed.Element);
  ULONG64 max_cnt = bh->Fixed.NumberElements;
  ULONG64 actual = max_cnt;

  if (c->Pass == NDR_SIZE || c->Pass == NDR_MARSHAL) {
    if (fc == FC64_CONF_BOGUS_ARRAY || fc == FC64_CONFVAR_BOGUS_ARRAY) {
      max_cnt = eval_corr_desc(c, bh->ConfDesc);
      ndr64_u64(c, max_cnt);
      actual = max_cnt;
    }
    if (fc == FC64_CONFVAR_BOGUS_ARRAY || fc == FC64_VAR_BOGUS_ARRAY) {
      actual = eval_corr_desc(c, bh->VarDesc);
      ndr64_u64(c, 0);
      ndr64_u64(c, actual);
    }
  }
  else if (c->Pass == NDR_UNMARSHAL) {
    if (fc == FC64_CONF_BOGUS_ARRAY || fc == FC64_CONFVAR_BOGUS_ARRAY) {
      max_cnt = ndr64_u64(c, 0);
      actual = max_cnt;
    }
    if (fc == FC64_CONFVAR_BOGUS_ARRAY || fc == FC64_VAR_BOGUS_ARRAY) {
      ULONG64 offset = ndr64_u64(c, 0);
      actual = ndr64_u64(c, 0);
      if (offset != 0)
        ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
    }
    if (actual > NDR_MAX_ALLOC / (elem_sz ? elem_sz : 1))
      ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
    ULONG64 alloc_cnt = max_cnt > actual ? max_cnt : actual;
    if (!*slot)
      *slot = ndr64_alloc(c, (SIZE_T)(alloc_cnt * elem_sz));
  }

  ndr64_align(c, align);
  uchar *base = *slot;
  for (ULONG64 i = 0; i < actual; i++) {
    uchar *elem = base + i * elem_sz;
    const uchar *ef = (const uchar *)bh->Fixed.Element;
    if (ef[0] >= FC64_RP && ef[0] <= FC64_FP)
      ndr64_walk(c, (uchar **)elem, ef, TRUE);
    else
      ndr64_walk(c, &elem, ef, TRUE);
  }
}

static void ndr64_struct(
  NDR64_CTX *c,
  uchar **slot,
  const uchar *f)
{
  const NDR64_STRUCT_HDR *h = (const NDR64_STRUCT_HDR *)f;
  UCHAR fc = h->FormatCode;
  BOOLEAN has_ptrs = (h->Flags & 1u) != 0;
  BOOLEAN is_bogus = (fc >= FC64_BOGUS_STRUCT && fc <= FC64_FORCED_CONF_BOGUS_STRUCT);
  BOOLEAN is_conf =
    (fc == FC64_CONF_STRUCT || fc == FC64_CONF_PSTRUCT ||
     fc == FC64_CONF_BOGUS_STRUCT || fc == FC64_FORCED_CONF_BOGUS_STRUCT);

  if (c->Pass == NDR_UNMARSHAL && !*slot)
    *slot = ndr64_alloc(c, h->MemorySize);
  if (c->Pass != NDR_UNMARSHAL && !*slot)
    ExRaiseStatus(RPC_NT_NULL_REF_POINTER);

  uchar *saved_mem = c->Memory;
  c->Memory = *slot;

  if (!is_bogus) {
    const void *conf_arr = is_conf ? ((const NDR64_CONF_STRUCT_HDR *)f)->ArrayDesc : nullptr;
    ULONG hdr_sz = is_conf ? sizeof(NDR64_CONF_STRUCT_HDR) : sizeof(NDR64_STRUCT_HDR);

    if (conf_arr) {
      const NDR64_CONF_ARRAY_HDR *ah = (const NDR64_CONF_ARRAY_HDR *)conf_arr;
      if (c->Pass == NDR_SIZE || c->Pass == NDR_MARSHAL) {
        ULONG64 cnt = eval_corr_desc(c, ah->ConfDesc);
        ndr64_u64(c, cnt);
      }
      else if (c->Pass == NDR_UNMARSHAL) {
        ULONG64 cnt = ndr64_u64(c, 0);
        ULONG esz = ah->ElementSize ? ah->ElementSize : 1u;
        if (cnt > NDR_MAX_ALLOC / esz)
          ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
        *slot = ndr64_alloc(c, h->MemorySize + (SIZE_T)(cnt * esz));
        c->Memory = *slot;
      }
    }

    ndr64_align(c, h->Alignment);
    uchar *wire = ndr64_take(c, h->MemorySize);
    if (c->Pass == NDR_MARSHAL)
      memcpy(wire, *slot, h->MemorySize);
    else if (c->Pass == NDR_UNMARSHAL)
      memcpy(*slot, wire, h->MemorySize);

    if (has_ptrs)
      ndr64_walk_pointer_layout(c, *slot, f + hdr_sz, 0);

    c->Memory = saved_mem;
    return;
  }

  /* Bogus / complex struct: walk member layout. */
  const NDR64_BOGUS_STRUCT_HDR *bh = (const NDR64_BOGUS_STRUCT_HDR *)f;
  ULONG hdr_sz = is_conf
    ? sizeof(NDR64_CONF_BOGUS_STRUCT_HDR)
    : sizeof(NDR64_BOGUS_STRUCT_HDR);
  const uchar *ml = f + hdr_sz;
  const uchar *pl = (const uchar *)bh->PointerLayout;

  ndr64_align(c, h->Alignment);
  uchar *mem = *slot;

  while (*ml != FC64_END) {
    UCHAR mfc = *ml;
    if (mfc == FC64_STRUCTPADN) {
      USHORT pad = *(const USHORT *)(ml + 2);
      mem += pad;
      ml += 8;
    }
    else if (mfc == FC64_BUFFER_ALIGN) {
      ndr64_align(c, ml[1]);
      ml += 8;
    }
    else if (mfc == FC64_SIMPLE_REGION) {
      UCHAR align = ml[1];
      USHORT rsz = *(const USHORT *)(ml + 2);
      ndr64_align(c, align);
      uchar *wire = ndr64_take(c, rsz);
      if (c->Pass == NDR_MARSHAL)
        memcpy(wire, mem, rsz);
      else if (c->Pass == NDR_UNMARSHAL)
        memcpy(mem, wire, rsz);
      mem += rsz;
      ml += 8;
    }
    else if (mfc == FC64_POINTER) {
      if (pl && *pl != FC64_END) {
        const NDR64_POINTER_FORMAT *pf = (const NDR64_POINTER_FORMAT *)pl;
        pl += sizeof(*pf);
        ndr64_pointer(c, (uchar **)mem, pf, TRUE);
      }
      else {
        ndr64_u64(c, 0);
      }
      mem += sizeof(void *);
      ml += 8;
    }
    else if (mfc == FC64_EMBEDDED_COMPLEX) {
      const void *sub = *(const void *const *)(ml + 8);
      uchar *sub_ptr = mem;
      ndr64_walk(c, &sub_ptr, sub, TRUE);
      mem += ndr64_mem_size(sub);
      ml += 16;
    }
    else if (simple_size(mfc)) {
      ndr64_simple(c, mem, mfc);
      mem += simple_size(mfc);
      ml += 8;
    }
    else {
      ExRaiseStatus(RPC_NT_UNSUPPORTED_TYPE);
    }
  }

  c->Memory = saved_mem;
}

static void ndr64_union(
  NDR64_CTX *c,
  uchar **slot,
  const uchar *f)
{
  UCHAR fc = f[0];
  BOOLEAN encap = (fc == FC64_ENCAP_UNION);
  UCHAR sw_type = 0;
  ULONG arm_off = 0;
  ULONG mem_size = 0;
  const NDR64_UNION_ARM_SELECTOR *sel = nullptr;
  LONG64 sw_val = 0;

  if (encap) {
    const NDR64_ENCAP_UNION_HDR *h = (const NDR64_ENCAP_UNION_HDR *)f;
    sw_type = h->SwitchType;
    arm_off = h->MemoryOffset;
    mem_size = h->MemorySize;
    sel = (const NDR64_UNION_ARM_SELECTOR *)(f + sizeof(*h));
    if (c->Pass == NDR_UNMARSHAL && !*slot)
      *slot = ndr64_alloc(c, mem_size);
    ndr64_simple(c, *slot, sw_type);
    sw_val = read_var_typed(*slot, sw_type);
  }
  else {
    const NDR64_NONENCAP_UNION_HDR *h = (const NDR64_NONENCAP_UNION_HDR *)f;
    sw_type = h->SwitchType;
    mem_size = h->MemorySize;
    sel = (const NDR64_UNION_ARM_SELECTOR *)(f + sizeof(*h));
    if (c->Pass == NDR_UNMARSHAL && !*slot)
      *slot = ndr64_alloc(c, mem_size);
    if (c->Pass == NDR_SIZE || c->Pass == NDR_MARSHAL) {
      sw_val = (LONG64)eval_corr_desc(c, h->SwitchDesc);
      LONG64 tmp = sw_val;
      ndr64_simple(c, (uchar *)&tmp, sw_type);
    }
    else {
      LONG64 tmp = 0;
      ndr64_simple(c, (uchar *)&tmp, sw_type);
      sw_val = read_var_typed((const uchar *)&tmp, sw_type);
    }
  }

  ndr64_align(c, sel->Alignment);
  const NDR64_UNION_ARM *arms = (const NDR64_UNION_ARM *)(sel + 1);
  const void *arm_type = nullptr;
  for (ULONG i = 0; i < sel->Arms; i++) {
    if (arms[i].CaseValue == sw_val) {
      arm_type = arms[i].Type;
      break;
    }
  }
  if (!arm_type) {
    const void *def_arm = *(const void *const *)(arms + sel->Arms);
    if (def_arm && def_arm != (const void *)(LONG_PTR)-1)
      arm_type = def_arm;
  }

  if (arm_type) {
    uchar *body = *slot + arm_off;
    const uchar *af = (const uchar *)arm_type;
    if (af[0] >= FC64_RP && af[0] <= FC64_FP)
      ndr64_walk(c, (uchar **)body, af, TRUE);
    else
      ndr64_walk(c, &body, af, TRUE);
  }
}

static void ndr64_walk(
  NDR64_CTX *c,
  uchar **slot,
  const void *fmt,
  BOOLEAN embedded)
{
  if (++c->Depth > 64)
    ExRaiseStatus(RPC_NT_BAD_STUB_DATA);

  const uchar *f = (const uchar *)fmt;
  UCHAR fc = f[0];

  if (simple_size(fc)) {
    if (c->Pass == NDR_UNMARSHAL && !*slot)
      *slot = ndr64_alloc(c, simple_size(fc));
    ndr64_simple(c, *slot, fc);
    c->Depth--;
    return;
  }

  switch (fc) {
    case FC64_RANGE:
      if (c->Pass == NDR_UNMARSHAL && !*slot)
        *slot = ndr64_alloc(c, simple_size(f[1]));
      ndr64_simple(c, *slot, f[1]);
      break;
    case FC64_RP:
    case FC64_UP:
    case FC64_OP:
    case FC64_FP:
      ndr64_pointer(c, slot, (const NDR64_POINTER_FORMAT *)f, embedded);
      break;
    case FC64_CHAR_STRING:
    case FC64_WCHAR_STRING:
    case FC64_STRUCT_STRING:
    case FC64_CONF_CHAR_STRING:
    case FC64_CONF_WCHAR_STRING:
    case FC64_CONF_STRUCT_STRING:
      ndr64_string(c, slot, (const NDR64_STRING_HDR *)f);
      break;
    case FC64_FIX_ARRAY:
    case FC64_CONF_ARRAY:
    case FC64_CONFVAR_ARRAY:
    case FC64_VAR_ARRAY:
    case FC64_FIX_BOGUS_ARRAY:
    case FC64_CONF_BOGUS_ARRAY:
    case FC64_CONFVAR_BOGUS_ARRAY:
    case FC64_VAR_BOGUS_ARRAY:
      ndr64_array(c, slot, f);
      break;
    case FC64_STRUCT:
    case FC64_PSTRUCT:
    case FC64_CONF_STRUCT:
    case FC64_CONF_PSTRUCT:
    case FC64_BOGUS_STRUCT:
    case FC64_FORCED_BOGUS_STRUCT:
    case FC64_CONF_BOGUS_STRUCT:
    case FC64_FORCED_CONF_BOGUS_STRUCT:
      ndr64_struct(c, slot, f);
      break;
    case FC64_ENCAP_UNION:
    case FC64_NON_ENCAP_UNION:
      ndr64_union(c, slot, f);
      break;
    case FC64_BIND_CONTEXT: {
      ndr64_align(c, 3);
      uchar *wire = ndr64_take(c, 20);
      if (c->Pass == NDR_MARSHAL) {
        NDR_CCONTEXT ctx = (f[1] & 0x80u)
          ? *(NDR_CCONTEXT *)*slot
          : (NDR_CCONTEXT)*slot;
        if ((f[1] & 1u) && !ctx)
          ExRaiseStatus(RPC_NT_SS_IN_NULL_CONTEXT);
        NDRCContextMarshall(ctx, wire);
      }
      else if (c->Pass == NDR_UNMARSHAL) {
        NDR_CCONTEXT *target = (f[1] & 0x80u)
          ? (NDR_CCONTEXT *)*slot
          : (NDR_CCONTEXT *)slot;
        NDRCContextUnmarshall(
          target, c->M->RpcMsg ? c->M->RpcMsg->Handle : nullptr, wire, 0);
      }
      break;
    }
    case FC64_EMBEDDED_COMPLEX:
      ndr64_walk(c, slot, *(const void *const *)(f + 8), embedded);
      break;
    default:
      ExRaiseStatus(RPC_NT_UNSUPPORTED_TYPE);
  }

  if (!embedded)
    ndr64_drain_queue(c);
  c->Depth--;
}

static void ndr64_walk_param(
  NDR64_CTX *c,
  const NDR64_PARAM_FORMAT *prm,
  uchar *slot)
{
  USHORT a = prm->Attributes;
  BOOLEAN is_basetype = (a & (1u << 6)) != 0;
  BOOLEAN is_byval = (a & (1u << 7)) != 0;
  BOOLEAN is_simple_ref = (a & (1u << 8)) != 0;
  const uchar *f = (const uchar *)prm->Type;

  if (is_basetype) {
    uchar *target = is_simple_ref ? *(uchar **)slot : slot;
    if (!target)
      ExRaiseStatus(RPC_NT_NULL_REF_POINTER);
    if (c->Pass == NDR_MARSHAL && !is_simple_ref && f[0] == FC64_FLOAT32)
      *(float *)target = (float)*(double *)target;
    ndr64_simple(c, target, f[0]);
    return;
  }

  if (is_byval) {
    uchar *obj = slot;
    ndr64_walk(c, &obj, f, FALSE);
    return;
  }

  if (f[0] >= FC64_RP && f[0] <= FC64_FP) {
    ndr64_walk(c, (uchar **)slot, f, FALSE);
    return;
  }

  if (f[0] == FC64_BIND_CONTEXT) {
    ndr64_walk(c, (uchar **)slot, f, FALSE);
    return;
  }

  uchar *obj = *(uchar **)slot;
  ndr64_walk(c, &obj, f, FALSE);
  if (c->Pass == NDR_UNMARSHAL)
    *(uchar **)slot = obj;
}

static RPC_BINDING_HANDLE ndr64_resolve_handle(
  PMIDL_STUB_DESC desc,
  const NDR64_PROC_FORMAT *pf,
  uchar *args,
  void **generic_bound,
  const GENERIC_BINDING_ROUTINE_PAIR **generic_pair)
{
  *generic_bound = nullptr;
  *generic_pair = nullptr;
  ULONG htype = pf->Flags & 7u;

  if (htype == NDR64_FC_EXPLICIT_HANDLE) {
    const NDR64_BIND_HDR *bh = (const NDR64_BIND_HDR *)(pf + 1);
    uchar *slot = args + bh->StackOffset;
    if (bh->HandleType == FC64_BIND_CONTEXT) {
      if (bh->Flags & 0x80u)
        slot = *(uchar **)slot;
      NDR_CCONTEXT ctx = *(NDR_CCONTEXT *)slot;
      if (!ctx)
        ExRaiseStatus(RPC_NT_SS_IN_NULL_CONTEXT);
      return NDRCContextBinding(ctx);
    }
    if (bh->HandleType == FC_BIND_PRIMITIVE || bh->HandleType == 0x72u) {
      if (bh->Flags & 0x80u)
        slot = *(uchar **)slot;
      return *(RPC_BINDING_HANDLE *)slot;
    }
    /* Explicit primitive handle in NDR64 uses HandleType == 0x72 or 0x32. */
    if (bh->Flags & 0x80u)
      slot = *(uchar **)slot;
    return *(RPC_BINDING_HANDLE *)slot;
  }

  if (htype == NDR64_FC_BIND_PRIMITIVE)
    return *desc->IMPLICIT_HANDLE_INFO.pPrimitiveHandle;

  if (htype == NDR64_FC_BIND_GENERIC) {
    PGENERIC_BINDING_INFO info = desc->IMPLICIT_HANDLE_INFO.pGenericBindingInfo;
    void *bound = info->pfnBind(info->pObj);
    if (!bound)
      ExRaiseStatus(RPC_NT_INVALID_BINDING);
    *generic_bound = info->pObj;
    *generic_pair = (const GENERIC_BINDING_ROUTINE_PAIR *)info;
    return bound;
  }

  ExRaiseStatus(RPC_NT_NO_BINDINGS);
  return nullptr;
}

CLIENT_CALL_RETURN KrpcNdr64ClientCall(
  MIDL_STUBLESS_PROXY_INFO *info,
  const MIDL_SYNTAX_INFO *syntax,
  ULONG proc,
  void *return_value,
  uchar *args,
  BOOLEAN is_async)
{
  CLIENT_CALL_RETURN result = {.Simple = 0};
  ULONG_PTR ret_val = 0;

  PKRPC_ASYNC_STATE async = is_async ? *(PKRPC_ASYNC_STATE *)args : nullptr;
  if (is_async &&
      (!async || async->Size != sizeof(*async) ||
       async->Signature != KRPC_ASYNC_SIGNATURE))
    ExRaiseStatus(RPC_NT_INVALID_ASYNC_HANDLE);

  const void *const *proc_table = (const void *const *)syntax->FmtStringOffset;
  if (!proc_table || !proc_table[proc] ||
      proc_table[proc] == (const void *)(LONG_PTR)-1) {
    if (is_async) {
      KrpcAsyncFinish(async, RPC_NT_PROCNUM_OUT_OF_RANGE, 0, FALSE);
      return result;
    }
    ExRaiseStatus(RPC_NT_PROCNUM_OUT_OF_RANGE);
  }

  const NDR64_PROC_FORMAT *pf = (const NDR64_PROC_FORMAT *)proc_table[proc];
  const NDR64_PARAM_FORMAT *params =
    (const NDR64_PARAM_FORMAT *)((const uchar *)(pf + 1) + pf->ExtensionSize);

  PMIDL_STUB_DESC desc = info->pStubDesc;
  RPC_MESSAGE msg = {};
  MIDL_STUB_MESSAGE m = {};
  msg.RpcInterfaceInformation = desc->RpcInterfaceInformation;
  msg.ProcNum = proc;
  msg.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
  msg.RpcFlags = pf->RpcFlags;

  m.RpcMsg = &msg;
  m.StubDesc = desc;
  m.pfnAllocate = desc->pfnAllocate;
  m.pfnFree = desc->pfnFree;
  m.IsClient = TRUE;
  m.StackTop = args;
  m.fHasReturn = (pf->Flags & (1u << 19)) != 0;

  void *generic_bound = nullptr;
  const GENERIC_BINDING_ROUTINE_PAIR *generic_pair = nullptr;
  NTSTATUS exception = STATUS_SUCCESS;
  BOOLEAN failed = FALSE;

  NDR64_CTX ctx = {};
  ctx.M = &m;
  ctx.Memory = args;
  ctx.NextRefId = 0x20000u;

  __try {
    RPC_BINDING_HANDLE handle = ndr64_resolve_handle(
      desc, pf, args, &generic_bound, &generic_pair);
    msg.Handle = handle;

    /* Size [in] parameters. */
    ctx.Pass = NDR_SIZE;
    m.BufferLength = pf->ConstantClientBufferSize;
    if (pf->Flags & (1u << 18)) {
      for (ULONG i = 0; i < pf->NumberOfParams; i++) {
        USHORT a = params[i].Attributes;
        if ((a & ((1u << 0) | (1u << 3) | (1u << 2))) !=
            ((1u << 0) | (1u << 3)))
          continue;
        ndr64_walk_param(&ctx, &params[i], args + params[i].StackOffset);
      }
    }
    m.BufferLength += 64;
    msg.BufferLength = m.BufferLength;

    NTSTATUS st = I_RpcGetBuffer(&msg);
    if (!NT_SUCCESS(st))
      ExRaiseStatus(st);
    m.Buffer = m.BufferStart = (unsigned char *)msg.Buffer;
    m.BufferEnd = m.BufferStart + msg.BufferLength;
    m.fBufferValid = 1;

    /* Marshal [in] parameters. */
    ctx.Pass = NDR_MARSHAL;
    ctx.NextRefId = 0x20000u;
    for (ULONG i = 0; i < pf->NumberOfParams; i++) {
      USHORT a = params[i].Attributes;
      if ((a & ((1u << 3) | (1u << 2))) != (1u << 3))
        continue;
      ndr64_walk_param(&ctx, &params[i], args + params[i].StackOffset);
    }

    msg.BufferLength = (ULONG)(m.Buffer - (unsigned char *)msg.Buffer);
    m.fBufferValid = 0;

    st = KrpcSendReceive(&msg, TRUE);
    if (!NT_SUCCESS(st))
      ExRaiseStatus(st);
    m.Buffer = m.BufferStart = (unsigned char *)msg.Buffer;
    m.BufferEnd = m.BufferStart + msg.BufferLength;
    m.fBufferValid = 1;

    /* Unmarshal [out] and [return] parameters. */
    ctx.Pass = NDR_UNMARSHAL;
    for (ULONG i = 0; i < pf->NumberOfParams; i++) {
      USHORT a = params[i].Attributes;
      if ((a & (1u << 2)) || !(a & (1u << 4)))
        continue;
      uchar *slot = (a & (1u << 5))
        ? (uchar *)&ret_val
        : args + params[i].StackOffset;
      ndr64_walk_param(&ctx, &params[i], slot);
    }
  }
  __except (EXCEPTION_EXECUTE_HANDLER) {
    exception = (NTSTATUS)GetExceptionCode();
    failed = TRUE;
  }

  while (ctx.QHead) {
    NDR64_QITEM *item = ctx.QHead;
    ctx.QHead = item->Next;
    NdrpPoolFree(item);
  }
  if (msg.Buffer)
    I_RpcFreeBuffer(&msg);
  if (generic_pair) {
    ((PGENERIC_BINDING_INFO)generic_pair)->pfnUnbind(
      generic_bound, (uchar *)msg.Handle);
  }

  if (is_async) {
    if (!failed && return_value && m.fHasReturn)
      *(ULONG_PTR *)return_value = ret_val;
    KrpcAsyncFinish(async, failed ? exception : STATUS_SUCCESS,
                    ret_val, (BOOLEAN)m.fHasReturn);
    return result;
  }

  if (failed)
    ExRaiseStatus(exception);

  if (m.fHasReturn) {
    result.Simple = (LONG_PTR)ret_val;
    if (return_value)
      *(ULONG_PTR *)return_value = ret_val;
  }
  return result;
}
