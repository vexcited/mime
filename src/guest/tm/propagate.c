#include "tm.h"

static KMUTANT g_protocol_mutex;
static LIST_ENTRY g_protocols;
static LIST_ENTRY g_prop_requests;
static ULONG g_information_length;

typedef struct _TM_PROP_REQUEST {
  LIST_ENTRY Link;
  ULONG Magic;
  ULONG Cookie;
  PKRESOURCEMANAGER ResourceManager;
  NTSTATUS Status;
  PVOID Buffer;
  ULONG Length;
  BOOLEAN Completed;
  BOOLEAN Cancelled;
  KEVENT Event;
} TM_PROP_REQUEST;

#define TM_PROP_MAGIC 0x52504D54u

void TmpInitializeProtocols(void)
{
  KeInitializeMutex(&g_protocol_mutex, 0);
  InitializeListHead(&g_protocols);
  InitializeListHead(&g_prop_requests);
}

/* the caller holds the mutex of the protocols. */
static void delete_protocol(TM_PROTOCOL *protocol)
{
    RemoveEntryList(&protocol->RmEntry);
    RemoveEntryList(&protocol->GlobalEntry);
    g_information_length -= protocol->InformationLength;
    if (protocol->Information)
        TmpFree(protocol->Information);
    ObDereferenceObject(protocol->ResourceManager);
    TmpFree(protocol);
}

/* the caller holds the mutex of the resource manager. */
void TmpDeleteProtocolsResourceManager(PKRESOURCEMANAGER rm)
{
    TmpLock(&g_protocol_mutex);
    while (!IsListEmpty(&rm->ProtocolListHead))
        delete_protocol(CONTAINING_RECORD(rm->ProtocolListHead.Flink, TM_PROTOCOL, RmEntry));
    TmpUnlock(&g_protocol_mutex);
}

/*
 * TmRegisterProtocolAddressInformation of tm.sys: a resource manager that is online registers a protocol once
 * for the whole system, with the address information other managers are told. the protocol keeps the manager.
 */
static NTSTATUS register_protocol(
  PKRESOURCEMANAGER rm,
  const GUID *id,
  ULONG length,
  PVOID information,
  ULONG options
)
{
  NTSTATUS status = STATUS_SUCCESS;
  TmpLock(&rm->Mutex);
  TmpLock(&g_protocol_mutex);

  TM_PROTOCOL *existing = nullptr;
  for (
    PLIST_ENTRY entry = g_protocols.Flink;
    entry != &g_protocols;
    entry = entry->Flink
  ) {
    TM_PROTOCOL *p = CONTAINING_RECORD(entry, TM_PROTOCOL, GlobalEntry);
    if (!memcmp(&p->ProtocolId, id, sizeof(GUID))) {
      existing = p;
      break;
    }
  }

  if (rm->State != KResourceManagerOnline) {
    status = STATUS_UNSUCCESSFUL;
  }
  else if (options == 2) {
    if (!existing || existing->ResourceManager != rm) {
      status = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    else {
      delete_protocol(existing);
    }
    TmpUnlock(&g_protocol_mutex);
    TmpUnlock(&rm->Mutex);
    return status;
  }
  else if (existing) {
    if ((options & 1u) && existing->ResourceManager == rm) {
      ULONG base_len = g_information_length - existing->InformationLength;
      if (base_len + length < base_len || base_len + length > 0x7FFFFFFFu) {
        status = STATUS_INSUFFICIENT_RESOURCES;
      }
      else {
        if (existing->Information) {
          TmpFree(existing->Information);
        }
        g_information_length = base_len + length;
        existing->InformationLength = length;
        existing->Information = length ? information : nullptr;
      }
      TmpUnlock(&g_protocol_mutex);
      TmpUnlock(&rm->Mutex);
      return status;
    }
    status = STATUS_CRM_PROTOCOL_ALREADY_EXISTS_;
  }
  else if (
    g_information_length + length < g_information_length ||
    g_information_length + length > 0x7FFFFFFFu
  ) {
    status = STATUS_INSUFFICIENT_RESOURCES;
  }

  TM_PROTOCOL *protocol = NT_SUCCESS(status)
    ? TmpAllocate(sizeof(*protocol), TM_TAG('P', 'r'))
    : nullptr;
  if (NT_SUCCESS(status) && !protocol) {
    status = STATUS_INSUFFICIENT_RESOURCES;
  }
  if (protocol) {
    memset(protocol, 0, sizeof(*protocol));
    protocol->ProtocolId = *id;
    protocol->InformationLength = length;
    protocol->Information = length ? information : nullptr;
    protocol->ResourceManager = rm;
    ObReferenceObject(rm);
    InsertTailList(&rm->ProtocolListHead, &protocol->RmEntry);
    InsertTailList(&g_protocols, &protocol->GlobalEntry);
    g_information_length += length;
  }
  TmpUnlock(&g_protocol_mutex);
  TmpUnlock(&rm->Mutex);
  return status;
}

NTSTATUS NTAPI NtRegisterProtocolAddressInformation(
  HANDLE handle,
  GUID *id,
  ULONG length,
  PVOID information,
  ULONG options
)
{
  KPROCESSOR_MODE mode = ExGetPreviousMode();
  GUID protocol;
  PVOID copy = nullptr;
  NTSTATUS status = STATUS_SUCCESS;

  if (mode != KernelMode) {
    if ((ULONG_PTR)id & 3) {
      return STATUS_DATATYPE_MISALIGNMENT;
    }
    if (length) {
      status = TmpCaptureBuffer(mode, information, length, 1, &copy);
    }
    if (NT_SUCCESS(status)) {
      status = TmpCaptureValue(mode, id, &protocol, sizeof(protocol), 1);
    }
  }
  else {
    if (!id) {
      return STATUS_INVALID_PARAMETER;
    }
    protocol = *id;
    copy = information;
  }

  if (NT_SUCCESS(status) && options > 3) {
    status = STATUS_INVALID_PARAMETER;
  }

  PKRESOURCEMANAGER rm = nullptr;
  if (NT_SUCCESS(status)) {
    status = ObReferenceObjectByHandle(
      handle,
      RESOURCEMANAGER_REGISTER_PROTOCOL,
      TmResourceManagerObjectType,
      mode,
      (PVOID *)&rm,
      nullptr
    );
  }
  if (NT_SUCCESS(status)) {
    status = register_protocol(rm, &protocol, length, copy, options);
    ObDereferenceObject(rm);
  }
  if (!NT_SUCCESS(status) && copy && mode != KernelMode) {
    TmpFree(copy);
  }
  return status;
}

static TM_PROP_REQUEST *find_prop_request_locked(
  PKRESOURCEMANAGER rm,
  ULONG cookie
)
{
  for (
    PLIST_ENTRY e = g_prop_requests.Flink;
    e != &g_prop_requests;
    e = e->Flink
  ) {
    TM_PROP_REQUEST *r = CONTAINING_RECORD(e, TM_PROP_REQUEST, Link);
    if (r->ResourceManager == rm && r->Cookie == cookie) {
      return r;
    }
  }
  return nullptr;
}

NTSTATUS NTAPI TmPropagationComplete(
  PKRESOURCEMANAGER rm,
  ULONG cookie,
  ULONG length,
  PVOID buffer
)
{
  if (!rm) {
    return STATUS_INVALID_PARAMETER;
  }
  TmpLock(&g_protocol_mutex);
  TM_PROP_REQUEST *req = find_prop_request_locked(rm, cookie);
  if (!req) {
    TmpUnlock(&g_protocol_mutex);
    return STATUS_OBJECT_NAME_NOT_FOUND;
  }
  if (length && buffer) {
    PVOID copy = TmpAllocate(length, TM_TAG('P', 'q'));
    if (!copy) {
      TmpUnlock(&g_protocol_mutex);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(copy, buffer, length);
    if (req->Buffer) {
      TmpFree(req->Buffer);
    }
    req->Buffer = copy;
    req->Length = length;
  }
  req->Status = STATUS_SUCCESS;
  req->Completed = TRUE;
  KeSetEvent(&req->Event, 0, FALSE);
  TmpUnlock(&g_protocol_mutex);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI TmPropagationFailed(
  PKRESOURCEMANAGER rm,
  ULONG cookie,
  NTSTATUS failure
)
{
  if (!rm) {
    return STATUS_INVALID_PARAMETER;
  }
  TmpLock(&g_protocol_mutex);
  TM_PROP_REQUEST *req = find_prop_request_locked(rm, cookie);
  if (!req) {
    TmpUnlock(&g_protocol_mutex);
    return STATUS_OBJECT_NAME_NOT_FOUND;
  }
  req->Status = failure;
  req->Completed = TRUE;
  KeSetEvent(&req->Event, 0, FALSE);
  TmpUnlock(&g_protocol_mutex);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtPropagationComplete(
  HANDLE handle,
  ULONG cookie,
  ULONG length,
  PVOID buffer
)
{
  KPROCESSOR_MODE mode = ExGetPreviousMode();
  PVOID copy = nullptr;
  NTSTATUS status = STATUS_SUCCESS;
  if (mode != KernelMode && length) {
    status = TmpCaptureBuffer(mode, buffer, length, 1, &copy);
  }
  PKRESOURCEMANAGER rm = nullptr;
  if (NT_SUCCESS(status)) {
    status = ObReferenceObjectByHandle(
      handle,
      RESOURCEMANAGER_COMPLETE_PROPAGATION,
      TmResourceManagerObjectType,
      mode,
      (PVOID *)&rm,
      nullptr
    );
  }
  if (NT_SUCCESS(status)) {
    status = TmPropagationComplete(
      rm, cookie, length, mode != KernelMode ? copy : buffer
    );
    ObDereferenceObject(rm);
  }
  if (copy) {
    TmpFree(copy);
  }
  return status;
}

NTSTATUS NTAPI NtPropagationFailed(
  HANDLE handle,
  ULONG cookie,
  NTSTATUS failure
)
{
  PKRESOURCEMANAGER rm = nullptr;
  NTSTATUS status = ObReferenceObjectByHandle(
    handle,
    RESOURCEMANAGER_COMPLETE_PROPAGATION,
    TmResourceManagerObjectType,
    ExGetPreviousMode(),
    (PVOID *)&rm,
    nullptr
  );
  if (!NT_SUCCESS(status)) {
    return status;
  }
  status = TmPropagationFailed(rm, cookie, failure);
  ObDereferenceObject(rm);
  return status;
}

NTSTATUS NTAPI TmCancelPropagationRequest(PVOID request)
{
  TM_PROP_REQUEST *req = (TM_PROP_REQUEST *)request;
  if (!req || req->Magic != TM_PROP_MAGIC) {
    return STATUS_INVALID_PARAMETER;
  }
  TmpLock(&g_protocol_mutex);
  req->Cancelled = TRUE;
  req->Status = STATUS_CANCELLED;
  KeSetEvent(&req->Event, 0, FALSE);
  TmpUnlock(&g_protocol_mutex);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI TmEndPropagationRequest(PVOID request)
{
  TM_PROP_REQUEST *req = (TM_PROP_REQUEST *)request;
  if (!req || req->Magic != TM_PROP_MAGIC) {
    return STATUS_INVALID_PARAMETER;
  }
  TmpLock(&g_protocol_mutex);
  RemoveEntryList(&req->Link);
  TmpUnlock(&g_protocol_mutex);
  if (req->Buffer) {
    TmpFree(req->Buffer);
  }
  req->Magic = 0;
  TmpFree(req);
  return STATUS_SUCCESS;
}
