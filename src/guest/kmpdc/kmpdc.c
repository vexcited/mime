#include <mime/ddk.h>
#include "rtl.h"

#define KMPDC_TAG 'cdPK'

typedef struct _PDC_CLIENT {
  LIST_ENTRY Link;
  ULONG Kind;
  ULONG LastAck;
  PVOID Callback;
  PVOID Context;
} PDC_CLIENT;

static KSPIN_LOCK g_pdc_lock = 0;
static LIST_ENTRY g_pdc_clients = {&g_pdc_clients, &g_pdc_clients};

static NTSTATUS pdc_register_common(
  ULONG kind,
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE handle_out
)
{
  (void)params;
  if (!handle_out) {
    return STATUS_INVALID_PARAMETER;
  }
  PDC_CLIENT *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), KMPDC_TAG);
  if (!c) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(c, 0, sizeof(*c));
  c->Kind = kind;
  c->Callback = callback;
  c->Context = context;

  KIRQL irql;
  KeAcquireSpinLock(&g_pdc_lock, &irql);
  InsertTailList(&g_pdc_clients, &c->Link);
  KeReleaseSpinLock(&g_pdc_lock, irql);

  *handle_out = (HANDLE)c;
  return STATUS_SUCCESS;
}

static NTSTATUS pdc_unregister_common(HANDLE handle)
{
  PDC_CLIENT *c = (PDC_CLIENT *)handle;
  if (!c) {
    return STATUS_INVALID_PARAMETER;
  }
  BOOLEAN found = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_pdc_lock, &irql);
  for (PLIST_ENTRY p = g_pdc_clients.Flink; p != &g_pdc_clients; p = p->Flink) {
    if (CONTAINING_RECORD(p, PDC_CLIENT, Link) == c) {
      RemoveEntryList(&c->Link);
      found = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&g_pdc_lock, irql);

  if (!found) {
    return STATUS_INVALID_PARAMETER;
  }
  ExFreePoolWithTag(c, KMPDC_TAG);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PdcNotificationClientRegister(
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE handle_out
)
{
  return pdc_register_common(1, params, callback, context, handle_out);
}

NTSTATUS NTAPI PdcNotificationClientUnregister(HANDLE handle)
{
  return pdc_unregister_common(handle);
}

NTSTATUS NTAPI PdcNotificationClientAcknowledge(HANDLE handle, ULONG sequence)
{
  PDC_CLIENT *c = (PDC_CLIENT *)handle;
  if (!c) {
    return STATUS_INVALID_PARAMETER;
  }
  c->LastAck = sequence;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PdcResiliencyClientRegister(
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE handle_out
)
{
  return pdc_register_common(2, params, callback, context, handle_out);
}

NTSTATUS NTAPI PdcResiliencyClientUnregister(HANDLE handle)
{
  return pdc_unregister_common(handle);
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

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
  (void)driver;
  (void)registry;
  return STATUS_SUCCESS;
}
