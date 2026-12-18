#include "engine.h"

#define MES_POOL_TAG 'McpR'
#define MES_SIGNATURE 0x5C5B5351

#define NDR_VERSION_NEWEST 0xA000C

typedef enum { MES_ENCODE, MES_DECODE, MES_ENCODE_NDR64, MES_DECODE_NDR64 } MIDL_ES_CODE;
typedef enum { MES_INCREMENTAL_HANDLE, MES_FIXED_BUFFER_HANDLE, MES_DYNAMIC_BUFFER_HANDLE } MIDL_ES_HANDLE_STYLE;

typedef void(__RPC_USER *MIDL_ES_ALLOC)(void *state, char **buffer, unsigned int *size);
typedef void(__RPC_USER *MIDL_ES_WRITE)(void *state, char *buffer, unsigned int size);
typedef void(__RPC_USER *MIDL_ES_READ)(void *state, char **buffer, unsigned int *size);

/* HandleFlags: the common header went through the buffer, and its size was counted. */
#define MES_HEADER_DONE 0x4
#define MES_HEADER_SIZED 0x8

/* the handle of the serialization services, MIDL_ES_MESSAGE_EX of Windows: 632 bytes there too. */
typedef struct MES_HANDLE {
    MIDL_STUB_MESSAGE StubMsg;
    MIDL_ES_CODE Operation;
    void *UserState;
    UCHAR MesVersion;
    UCHAR HandleStyle;
    UCHAR HandleFlags;
    UCHAR Reserve;
    MIDL_ES_ALLOC Alloc;
    MIDL_ES_WRITE Write;
    MIDL_ES_READ Read;
    unsigned char *Buffer;
    ULONG BufferSize;
    unsigned char **DynBuffer;
    ULONG *EncodedSize;
    RPC_SYNTAX_IDENTIFIER InterfaceId;
    ULONG ProcNumber;
    ULONG AlienDataRep;
    ULONG IncrDataSize;
    ULONG ByteCount;
    ULONG Pad;
    ULONG Signature;
    RPC_MESSAGE RpcMsg;
    ULONG_PTR Reserved[3];
} MES_HANDLE;
MIME_FIELD_AT(MES_HANDLE, Operation, 400);
MIME_FIELD_AT(MES_HANDLE, MesVersion, 416);
MIME_FIELD_AT(MES_HANDLE, Alloc, 424);
MIME_FIELD_AT(MES_HANDLE, Buffer, 448);
MIME_FIELD_AT(MES_HANDLE, AlienDataRep, 504);
MIME_FIELD_AT(MES_HANDLE, Signature, 520);
MIME_FIELD_AT(MES_HANDLE, RpcMsg, 528);
MIME_STATIC_ASSERT(sizeof(MES_HANDLE) == 632, "MES_HANDLE");

static const ULONG g_fatal[] = {
    0xC0000005, /* access violation. */
    0xC0000194, /* possible deadlock. */
    0xC00000AA, /* instruction misalignment. */
    0x80000002, /* datatype misalignment. */
    0xC0000096, /* privileged instruction. */
    0xC000001D, /* illegal instruction. */
    0x80000003, /* breakpoint. */
    0xC00000FD, /* stack overflow. */
    0xC0000235, /* handle not closable. */
    0xC0000006, /* in page error. */
    0xC0000420, /* assertion failure. */
    0xC0000409, /* stack buffer overrun. */
    0x80000001, /* guard page violation. */
    0xC00002C9, /* register nat consumption. */
};

/* an exception filter: 1 runs the handler, 0 lets the faults a handler must never swallow go on. */
int RPC_ENTRY RpcExceptionFilter(ULONG code)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_fatal); i++)
        if (g_fatal[i] == code)
            return 0;
    return 1;
}

static NTSTATUS handle_status(const MES_HANDLE *h)
{
    return h && h->Signature == MES_SIGNATURE && h->MesVersion >= 1 && h->MesVersion <= 2 ? STATUS_SUCCESS
                                                                                           : STATUS_INVALID_PARAMETER;
}

/* the ndr routines take handles of the first version only. */
static void handle_check(const MES_HANDLE *h)
{
    if (!h || h->Signature != MES_SIGNATURE || h->MesVersion != 1)
        ExRaiseStatus(STATUS_INVALID_PARAMETER);
}

static NTSTATUS handle_allocate(MES_HANDLE **out)
{
    if (!out)
        return STATUS_INVALID_PARAMETER;
    *out = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(MES_HANDLE), MES_POOL_TAG);
    return *out ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

/* a handle starts over: the stub message and the message it points at, in the local data representation. */
static void handle_clear(MES_HANDLE *h, MIDL_ES_CODE operation)
{
    memset(&h->StubMsg, 0, sizeof(h->StubMsg));
    memset(&h->RpcMsg, 0, sizeof(h->RpcMsg));
    h->RpcMsg.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    h->StubMsg.RpcMsg = &h->RpcMsg;
    h->StubMsg.IsClient = TRUE;
    h->Operation = operation;
    h->ByteCount = 0;
    h->HandleFlags = 0;
}

RPC_STATUS RPC_ENTRY MesHandleFree(handle_t handle)
{
    if (handle)
        ExFreePoolWithTag(handle, MES_POOL_TAG);
    return RPC_S_OK;
}

RPC_STATUS RPC_ENTRY MesEncodeIncrementalHandleCreate(void *state, MIDL_ES_ALLOC alloc, MIDL_ES_WRITE write,
                                                      handle_t *handle)
{
    MES_HANDLE *h;
    if (!handle)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = handle_allocate(&h);
    if (!NT_SUCCESS(status))
        return status;
    h->HandleStyle = MES_INCREMENTAL_HANDLE;
    h->MesVersion = 1;
    h->Signature = MES_SIGNATURE;
    handle_clear(h, MES_ENCODE);
    h->UserState = state;
    h->Alloc = alloc;
    h->Write = write;
    if (!alloc || !write) {
        MesHandleFree(h);
        *handle = nullptr;
        return STATUS_INVALID_PARAMETER;
    }
    *handle = h;
    return STATUS_SUCCESS;
}

RPC_STATUS RPC_ENTRY MesEncodeDynBufferHandleCreate(
  char **buffer,
  ULONG *encoded_size,
  handle_t *handle
)
{
  if (!buffer || !encoded_size || !handle) {
    return STATUS_INVALID_PARAMETER;
  }
  MES_HANDLE *h = nullptr;
  NTSTATUS status = handle_allocate(&h);
  if (!NT_SUCCESS(status)) {
    return status;
  }
  h->HandleStyle = MES_DYNAMIC_BUFFER_HANDLE;
  h->MesVersion = 1;
  h->Signature = MES_SIGNATURE;
  handle_clear(h, MES_ENCODE);
  h->DynBuffer = (unsigned char **)buffer;
  h->EncodedSize = encoded_size;
  *handle = h;
  return STATUS_SUCCESS;
}

RPC_STATUS RPC_ENTRY MesBufferHandleReset(
  handle_t handle,
  ULONG handle_style,
  MIDL_ES_CODE operation,
  char **buffer,
  ULONG buffer_size,
  ULONG *encoded_size
)
{
  MES_HANDLE *h = handle;
  NTSTATUS status = handle_status(h);
  if (!NT_SUCCESS(status)) {
    return status;
  }
  if ((ULONG)operation > MES_DECODE_NDR64) {
    return STATUS_INVALID_PARAMETER;
  }
  if (
    handle_style != MES_FIXED_BUFFER_HANDLE &&
    handle_style != MES_DYNAMIC_BUFFER_HANDLE
  ) {
    return STATUS_INVALID_PARAMETER;
  }
  if (handle_style == MES_FIXED_BUFFER_HANDLE) {
    if (!buffer || !*buffer || buffer_size < 16) {
      return STATUS_INVALID_PARAMETER;
    }
    if ((ULONG_PTR)(*buffer) & 7) {
      return STATUS_INVALID_BUFFER_SIZE;
    }
  }
  else {
    if (!buffer || !encoded_size) {
      return STATUS_INVALID_PARAMETER;
    }
  }

  handle_clear(h, operation);
  h->HandleStyle = (UCHAR)handle_style;
  h->MesVersion =
    (operation == MES_ENCODE_NDR64 || operation == MES_DECODE_NDR64) ? 2 : 1;

  if (handle_style == MES_FIXED_BUFFER_HANDLE) {
    h->Buffer = (unsigned char *)*buffer;
    h->BufferSize = buffer_size;
    h->DynBuffer = nullptr;
    h->EncodedSize = encoded_size;
    h->RpcMsg.Buffer = *buffer;
    h->RpcMsg.BufferLength = buffer_size;
    h->StubMsg.Buffer = (unsigned char *)*buffer;
    h->StubMsg.BufferStart = (unsigned char *)*buffer;
    h->StubMsg.BufferEnd = (unsigned char *)*buffer + buffer_size;
  }
  else {
    h->Buffer = nullptr;
    h->BufferSize = 0;
    h->DynBuffer = (unsigned char **)buffer;
    h->EncodedSize = encoded_size;
  }
  return STATUS_SUCCESS;
}

/* a null routine or state keeps the one the handle has. */
RPC_STATUS RPC_ENTRY MesIncrementalHandleReset(handle_t handle, void *state, MIDL_ES_ALLOC alloc, MIDL_ES_WRITE write,
                                               MIDL_ES_READ read, MIDL_ES_CODE operation)
{
    MES_HANDLE *h = handle;
    NTSTATUS status = handle_status(h);
    if (!NT_SUCCESS(status))
        return status;
    if (h->HandleStyle != MES_INCREMENTAL_HANDLE || (ULONG)operation > MES_DECODE_NDR64)
        return STATUS_INVALID_PARAMETER;
    handle_clear(h, operation);
    h->MesVersion = operation == MES_ENCODE_NDR64 || operation == MES_DECODE_NDR64 ? 2 : 1;
    if (state)
        h->UserState = state;
    if (alloc)
        h->Alloc = alloc;
    if (write)
        h->Write = write;
    if (read)
        h->Read = read;
    if (operation == MES_ENCODE || operation == MES_ENCODE_NDR64)
        return h->Alloc && h->Write ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
    return h->Read ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

RPC_STATUS RPC_ENTRY MesDecodeBufferHandleCreate(char *buffer, ULONG size, handle_t *handle)
{
    if (!buffer || size < 16)
        return STATUS_INVALID_PARAMETER;
    if ((ULONG_PTR)buffer & 7)
        return STATUS_INVALID_BUFFER_SIZE;
    if (!handle)
        return STATUS_INVALID_PARAMETER;
    MES_HANDLE *h;
    NTSTATUS status = handle_allocate(&h);
    if (!NT_SUCCESS(status))
        return status;
    h->HandleStyle = MES_FIXED_BUFFER_HANDLE;
    h->MesVersion = 1;
    h->Signature = MES_SIGNATURE;
    handle_clear(h, MES_DECODE);
    h->Buffer = (unsigned char *)buffer;
    h->BufferSize = size;
    h->RpcMsg.Buffer = buffer;
    h->RpcMsg.BufferLength = size;
    h->StubMsg.Buffer = (unsigned char *)buffer;
    h->StubMsg.BufferStart = (unsigned char *)buffer;
    h->StubMsg.BufferEnd = (unsigned char *)buffer + size;
    *handle = h;
    return STATUS_SUCCESS;
}

/* the next bytes of a decoding handle: an incremental one asks its reader, a fixed one already has them. */
static void read_buffer(MES_HANDLE *h, ULONG size)
{
    PMIDL_STUB_MESSAGE m = &h->StubMsg;
    if (h->HandleStyle == MES_INCREMENTAL_HANDLE) {
        unsigned int got = size;
        h->Read(h->UserState, (char **)&m->Buffer, &got);
        if (got < size)
            ExRaiseStatus(STATUS_NO_MEMORY);
        m->RpcMsg->BufferLength = got;
        m->RpcMsg->Buffer = m->Buffer;
        m->BufferStart = m->Buffer;
        m->BufferEnd = m->Buffer + got;
    } else if (m->Buffer > m->BufferEnd || (SIZE_T)(m->BufferEnd - m->Buffer) < size) {
        ExRaiseStatus(RPC_NT_BAD_STUB_DATA);
    }
    if ((ULONG_PTR)m->Buffer & 7)
        ExRaiseStatus(STATUS_INVALID_BUFFER_SIZE);
}

static const GUID g_syntax_ndr = {0x8A885D04, 0x1CEB, 0x11C9, {0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60}};
static const GUID g_syntax_ndr64 = {0x71710533, 0xBEBA, 0x4937, {0x83, 0x19, 0xB5, 0xDB, 0xEF, 0x9C, 0xCC, 0x36}};

/*
 * the common type header starts a serialized buffer once, whatever number of objects follow: version, byte order, its
 * length, a filler. version 2 goes on with the transfer syntax of the objects, 64 bytes in all, and that syntax
 * settles how the handle decodes. Ndr64pCommonTypeHeaderUnmarshall of msrpc.
 */
static void common_header_read(MES_HANDLE *h)
{
    PMIDL_STUB_MESSAGE m = &h->StubMsg;
    if (h->Operation != MES_DECODE && h->Operation != MES_DECODE_NDR64)
        ExRaiseStatus(RPC_X_INVALID_ES_ACTION);
    if (h->HandleFlags & MES_HEADER_DONE)
        return;
    if (h->HandleStyle != MES_INCREMENTAL_HANDLE && h->BufferSize < 8)
        ExRaiseStatus(STATUS_INVALID_PARAMETER);
    read_buffer(h, 8);
    const unsigned char *header = m->Buffer;
    if (header[0] != 1 && header[0] != 2)
        ExRaiseStatus(STATUS_INVALID_PARAMETER);
    if (header[1] != NDR_LOCAL_DATA_REPRESENTATION)
        ExRaiseStatus(RPC_NT_UNSUPPORTED_TYPE);
    h->AlienDataRep = NDR_LOCAL_DATA_REPRESENTATION;
    m->Buffer += 8;
    if (header[0] == 1) {
        h->Operation = MES_DECODE;
    } else {
        if (h->HandleStyle != MES_INCREMENTAL_HANDLE && h->BufferSize < 64)
            ExRaiseStatus(STATUS_INVALID_PARAMETER);
        read_buffer(h, 56);
        /* a syntax is told by the first field of its identifier, there as in the table of a stub. */
        ULONG syntax = *(const ULONG *)(m->Buffer + 16);
        if (syntax == g_syntax_ndr.Data1)
            h->Operation = MES_DECODE;
        else if (syntax == g_syntax_ndr64.Data1)
            h->Operation = MES_DECODE_NDR64;
        else
            ExRaiseStatus(RPC_NT_UNSUPPORTED_TRANS_SYN);
        m->Buffer += 56;
    }
    h->HandleFlags |= MES_HEADER_DONE;
}

static BOOLEAN is_pointer_type(PFORMAT_STRING format)
{
    return format[0] == FC_RP || format[0] == FC_UP || format[0] == FC_OP || format[0] == FC_FP || format[0] == FC_IP;
}

/* what every walk of a type needs of the stub message, and the tables full pointers are told apart with. */
static void walk_begin(MES_HANDLE *h, const MIDL_TYPE_PICKLING_INFO *info, PMIDL_STUB_DESC desc)
{
    PMIDL_STUB_MESSAGE m = &h->StubMsg;
    m->fIsOicf = TRUE;
    if (info->Flags & 2) {
        m->fHasNewCorrDesc = TRUE;
        m->CorrDespIncrement = info->Flags & 4 ? 12 : 2;
    }
    m->StubDesc = desc;
    m->pfnAllocate = desc->pfnAllocate;
    m->pfnFree = desc->pfnFree;
    m->pPointerQueueState = nullptr;
    m->pCorrInfo = nullptr;
    m->FullPtrXlatTables = NdrFullPointerXlatInit(0, XLAT_CLIENT);
}

static void walk_end(MES_HANDLE *h)
{
    PMIDL_STUB_MESSAGE m = &h->StubMsg;
    NdrpCheckRelease(m);
    if (m->FullPtrXlatTables)
        NdrFullPointerXlatFree(m->FullPtrXlatTables);
    m->FullPtrXlatTables = nullptr;
}

/*
 * one object goes out as the common header, when the buffer has none yet, then eight bytes that hold the length of
 * what follows, then the object, padded to eight. an incremental handle is asked for the bytes after they are counted
 * and told when they are written. NdrMesTypeEncode2 of msrpc.
 */
static void type_encode(MES_HANDLE *h, const MIDL_TYPE_PICKLING_INFO *info, PMIDL_STUB_DESC desc,
                        PFORMAT_STRING format, void *object)
{
    PMIDL_STUB_MESSAGE m = &h->StubMsg;
    handle_check(h);
    if (!object)
        ExRaiseStatus(RPC_NT_NULL_REF_POINTER);
    unsigned char *start = m->Buffer;
    if ((ULONG_PTR)start & 7)
        ExRaiseStatus(STATUS_INVALID_BUFFER_SIZE);
    if (desc->Version > NDR_VERSION_NEWEST)
        ExRaiseStatus(RPC_X_WRONG_STUB_VERSION);
    walk_begin(h, info, desc);
    __try {
        unsigned char *memory = is_pointer_type(format) ? *(unsigned char **)object : object;
        ULONG needed = 0;
        m->BufferLength = (ULONG)((ULONG_PTR)start & 0xF);
        if (h->HandleStyle != MES_FIXED_BUFFER_HANDLE) {
            ULONG before = m->BufferLength;
            if (h->Operation != MES_ENCODE)
                ExRaiseStatus(RPC_X_INVALID_ES_ACTION);
            if (!(h->HandleFlags & MES_HEADER_SIZED)) {
                m->BufferLength += 8;
                h->HandleFlags |= MES_HEADER_SIZED;
            }
            m->BufferLength += 8;
            NdrpWalkTop(m, NDR_SIZE, &memory, format, 0);
            if (m->BufferLength + 7 < m->BufferLength)
                ExRaiseStatus(RPC_NT_INVALID_BOUND);
            m->BufferLength = (m->BufferLength + 7) & ~7u;
            needed = m->BufferLength - before;
            if (h->HandleStyle == MES_DYNAMIC_BUFFER_HANDLE) {
              SIZE_T prev_len = h->ByteCount;
              SIZE_T total_len = prev_len + needed;
              unsigned char *buf = desc->pfnAllocate
                ? (unsigned char *)desc->pfnAllocate(total_len)
                : (unsigned char *)I_RpcAllocate((unsigned int)total_len);
              if (!buf) {
                ExRaiseStatus(STATUS_NO_MEMORY);
              }
              if (prev_len && h->DynBuffer && *h->DynBuffer) {
                memcpy(buf, *h->DynBuffer, prev_len);
                if (desc->pfnFree) {
                  desc->pfnFree(*h->DynBuffer);
                }
                else {
                  I_RpcFreeBuffer(&h->RpcMsg);
                }
              }
              if (h->DynBuffer) {
                *h->DynBuffer = buf;
              }
              m->Buffer = buf + prev_len;
              m->RpcMsg->Buffer = buf;
              m->RpcMsg->BufferLength = (unsigned int)total_len;
              m->BufferStart = buf;
              m->BufferEnd = buf + total_len;
              start = m->Buffer;
            }
            else {
              unsigned int given = needed;
              h->Alloc(h->UserState, (char **)&m->Buffer, &given);
              if (given < needed || !m->Buffer)
                  ExRaiseStatus(STATUS_NO_MEMORY);
              m->RpcMsg->BufferLength = given;
              m->RpcMsg->Buffer = m->Buffer;
              m->BufferStart = m->Buffer;
              m->BufferEnd = m->Buffer + given;
              start = m->Buffer;
              if ((ULONG_PTR)start & 7)
                  ExRaiseStatus(STATUS_INVALID_BUFFER_SIZE);
            }
        }
        ULONG header = 0;
        if (!(h->HandleFlags & MES_HEADER_DONE)) {
            static const unsigned char common[8] = {1, NDR_LOCAL_DATA_REPRESENTATION, 8, 0, 0xCC, 0xCC, 0xCC, 0xCC};
            memcpy(m->Buffer, common, sizeof(common));
            m->Buffer += sizeof(common);
            h->HandleFlags |= MES_HEADER_DONE;
            header = sizeof(common);
        }
        memset(m->Buffer, 0, 8);
        m->Buffer += 8;
        NdrpWalkTop(m, NDR_MARSHAL, &memory, format, 0);
        /* Windows clears the padding only when it reaches into the low half of the last eight bytes. */
        while ((ULONG_PTR)m->Buffer & 7)
            *m->Buffer++ = 0;
        ULONG written = (ULONG)(m->Buffer - start);
        *(ULONG *)(start + header) = written - header - 8;
        if (h->HandleStyle == MES_INCREMENTAL_HANDLE) {
            if (needed < written)
                ExRaiseStatus(RPC_NT_INTERNAL_ERROR);
            h->Write(h->UserState, (char *)start, written);
        } else {
            h->ByteCount += written;
            if (h->EncodedSize)
                *h->EncodedSize = h->ByteCount;
        }
    }
    __finally {
        walk_end(h);
    }
}

/* NdrMesTypeDecode2 of msrpc: the reverse, for an object the caller holds or, for a pointer type, receives. */
static void type_decode(MES_HANDLE *h, const MIDL_TYPE_PICKLING_INFO *info, PMIDL_STUB_DESC desc,
                        PFORMAT_STRING format, void *object)
{
    PMIDL_STUB_MESSAGE m = &h->StubMsg;
    handle_check(h);
    if (desc->Version > NDR_VERSION_NEWEST)
        ExRaiseStatus(RPC_X_WRONG_STUB_VERSION);
    if (h->Operation != MES_DECODE)
        ExRaiseStatus(RPC_X_INVALID_ES_ACTION);
    walk_begin(h, info, desc);
    __try {
        read_buffer(h, 8);
        ULONG length = *(ULONG *)m->Buffer;
        m->Buffer += 8;
        if (h->HandleStyle == MES_INCREMENTAL_HANDLE)
            read_buffer(h, length);
        unsigned char *memory = object;
        NdrpWalkTop(m, NDR_UNMARSHAL, is_pointer_type(format) ? (unsigned char **)object : &memory, format, 0);
        m->Buffer = (unsigned char *)(((ULONG_PTR)m->Buffer + 7) & ~(ULONG_PTR)7);
        NdrpCheckDeferred(m);
    }
    __finally {
        walk_end(h);
    }
}

/* where the stub keeps what it was compiled with for a transfer syntax, nullptr when it has none for it. */
static const MIDL_SYNTAX_INFO *syntax_info(const MIDL_STUBLESS_PROXY_INFO *proxy, const GUID *syntax, ULONG_PTR *at)
{
    for (ULONG_PTR i = 0; i < proxy->nCount; i++) {
        if (proxy->pSyntaxInfo[i].TransferSyntax.SyntaxGUID.Data1 != syntax->Data1)
            continue;
        *at = i;
        return &proxy->pSyntaxInfo[i];
    }
    return nullptr;
}

/*
 * the type format of the ndr transfer syntax, at the offset the stub lists for the type. the engine does not walk the
 * ndr64 syntax: a handle that asks for it fails the way one does whose stub has no syntax the runtime knows.
 */
static PFORMAT_STRING type_format(const MES_HANDLE *h, const MIDL_STUBLESS_PROXY_INFO *proxy, const ULONG **offsets,
                                  ULONG index)
{
    BOOLEAN ndr64 = h->Operation == MES_ENCODE_NDR64 || h->Operation == MES_DECODE_NDR64;
    ULONG_PTR at = 0;
    const MIDL_SYNTAX_INFO *info = syntax_info(proxy, ndr64 ? &g_syntax_ndr64 : &g_syntax_ndr, &at);
    if (!info || ndr64)
        ExRaiseStatus(RPC_NT_UNSUPPORTED_TRANS_SYN);
    return info->TypeString + offsets[at][index];
}

void RPC_ENTRY NdrMesTypeEncode3(handle_t handle, const MIDL_TYPE_PICKLING_INFO *info,
                                 const MIDL_STUBLESS_PROXY_INFO *proxy, const ULONG **offsets, ULONG index,
                                 void *object)
{
    MES_HANDLE *h = handle;
    if (h->Operation != MES_ENCODE && h->Operation != MES_ENCODE_NDR64)
        ExRaiseStatus(RPC_X_INVALID_ES_ACTION);
    type_encode(h, info, proxy->pStubDesc, type_format(h, proxy, offsets, index), object);
}

void RPC_ENTRY NdrMesTypeDecode3(handle_t handle, const MIDL_TYPE_PICKLING_INFO *info,
                                 const MIDL_STUBLESS_PROXY_INFO *proxy, const ULONG **offsets, ULONG index,
                                 void *object)
{
    MES_HANDLE *h = handle;
    if (!object)
        ExRaiseStatus(RPC_NT_NULL_REF_POINTER);
    common_header_read(h);
    type_decode(h, info, proxy->pStubDesc, type_format(h, proxy, offsets, index), object);
}

SIZE_T RPC_ENTRY NdrMesTypeAlignSize3(
  handle_t handle,
  const MIDL_TYPE_PICKLING_INFO *info,
  const MIDL_STUBLESS_PROXY_INFO *proxy,
  const ULONG **offsets,
  ULONG index,
  const void *object
)
{
  MES_HANDLE *h = handle;
  handle_check(h);
  if (!object) {
    ExRaiseStatus(RPC_NT_NULL_REF_POINTER);
  }
  PFORMAT_STRING format = type_format(h, proxy, offsets, index);
  PMIDL_STUB_MESSAGE m = &h->StubMsg;
  SIZE_T result = 0;
  walk_begin(h, info, proxy->pStubDesc);
  __try {
    unsigned char *memory = is_pointer_type(format)
      ? *(unsigned char *const *)object
      : (unsigned char *)object;
    m->BufferLength = 0;
    if (!(h->HandleFlags & MES_HEADER_SIZED)) {
      m->BufferLength += 8;
      h->HandleFlags |= MES_HEADER_SIZED;
    }
    m->BufferLength += 8;
    NdrpWalkTop(m, NDR_SIZE, &memory, format, 0);
    if (m->BufferLength + 7 < m->BufferLength) {
      ExRaiseStatus(RPC_NT_INVALID_BOUND);
    }
    result = (SIZE_T)((m->BufferLength + 7u) & ~7u);
  }
  __finally {
    walk_end(h);
  }
  return result;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

/* a library of the kernel and nothing more: started as a driver it refuses, as DriverEntry of msrpc does. */
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_NOT_IMPLEMENTED;
}
