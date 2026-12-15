#ifndef MIME_MSRPC_ENGINE_H
#define MIME_MSRPC_ENGINE_H

#include <mime/ddk.h>

/* the engine's routines stay inside the module: only the definition file exports. */
#undef DECLSPEC_EXPORT
#define DECLSPEC_EXPORT

#include "../rpcrt4/ndr.h"

#define RPC_NT_INVALID_BINDING ((NTSTATUS)0xC0020003L)
#define RPC_NT_PROTSEQ_NOT_SUPPORTED ((NTSTATUS)0xC0020004L)
#define RPC_NT_SERVER_UNAVAILABLE ((NTSTATUS)0xC0020017L)
#define RPC_NT_CALL_FAILED ((NTSTATUS)0xC002001BL)
#define RPC_NT_CALL_FAILED_DNE ((NTSTATUS)0xC002001CL)
#define RPC_NT_PROTOCOL_ERROR ((NTSTATUS)0xC002001DL)
#define RPC_NT_UNSUPPORTED_TRANS_SYN ((NTSTATUS)0xC002001FL)
#define RPC_NT_UNKNOWN_IF ((NTSTATUS)0xC0020012L)
#define RPC_NT_INVALID_TAG ((NTSTATUS)0xC0020022L)
#define RPC_NT_INVALID_BOUND ((NTSTATUS)0xC0020023L)
#define RPC_NT_NO_BINDINGS ((NTSTATUS)0xC0020013L)
#define RPC_NT_PROCNUM_OUT_OF_RANGE ((NTSTATUS)0xC002002EL)
#define RPC_NT_CANNOT_SUPPORT ((NTSTATUS)0xC0020041L)
#define RPC_NT_UNSUPPORTED_TYPE ((NTSTATUS)0xC0020041L)
#define RPC_NT_INTERNAL_ERROR ((NTSTATUS)0xC0020043L)
#define RPC_NT_CALL_CANCELLED ((NTSTATUS)0xC0020050L)
#define RPC_NT_INVALID_ASYNC_HANDLE ((NTSTATUS)0xC0020062L)
#define RPC_NT_INVALID_ASYNC_CALL ((NTSTATUS)0xC0020063L)
#define RPC_NT_SS_IN_NULL_CONTEXT ((NTSTATUS)0xC0030004L)
#define RPC_NT_NULL_REF_POINTER ((NTSTATUS)0xC0030009L)
#define RPC_NT_ENUM_VALUE_OUT_OF_RANGE ((NTSTATUS)0xC003000AL)
#define RPC_NT_BYTE_COUNT_TOO_SMALL ((NTSTATUS)0xC003000BL)
#define RPC_NT_BAD_STUB_DATA ((NTSTATUS)0xC003000CL)

#define KRPC_ASYNC_SIGNATURE 0x43595341u

typedef struct KRPC_ASYNC_STATE {
  unsigned int Size;
  ULONG Signature;
  LONG Lock;
  ULONG Flags;
  void *StubInfo;
  void *UserInfo;
  void *RuntimeInfo;
  RPC_ASYNC_EVENT Event;
  RPC_NOTIFICATION_TYPES NotificationType;
  union {
    PKEVENT NotificationEvent;
    void (RPC_ENTRY *NotificationRoutine)(
      struct KRPC_ASYNC_STATE *async,
      void *context,
      RPC_ASYNC_EVENT event);
  } u;
  LONG_PTR Reserved[4];
} KRPC_ASYNC_STATE, *PKRPC_ASYNC_STATE;
MIME_STATIC_ASSERT(sizeof(KRPC_ASYNC_STATE) == 0x58, "KRPC_ASYNC_STATE");

void *NdrpPoolAllocate(SIZE_T size);
void NdrpPoolFree(void *memory);
NTSTATUS KrpcMapWin32ToNtStatus(ULONG err);
NTSTATUS KrpcSendReceive(PRPC_MESSAGE msg, BOOLEAN use_ndr64);
BOOLEAN KrpcBindingUsesNdr64(RPC_BINDING_HANDLE binding);
NTSTATUS KrpcAsyncFinish(
  PKRPC_ASYNC_STATE async,
  NTSTATUS status,
  ULONG_PTR reply_value,
  BOOLEAN has_reply);
void *KrpcBindingRetainCopy(RPC_BINDING_HANDLE binding);
void KrpcBindingReleaseCopy(void *binding);
CLIENT_CALL_RETURN KrpcNdr64ClientCall(
  MIDL_STUBLESS_PROXY_INFO *info,
  const MIDL_SYNTAX_INFO *syntax,
  ULONG proc,
  void *return_value,
  uchar *args,
  BOOLEAN is_async);

/* the engine keeps its queues and tables on the process heap in user mode, on pool here. */
#define GetProcessHeap() nullptr
#define HeapAlloc(heap, flags, size) NdrpPoolAllocate(size)
#define HeapFree(heap, flags, memory) NdrpPoolFree(memory)

#endif
