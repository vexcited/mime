#include <mime/ddk.h>
#include "rtl.h"

#define RNDIS_TAG 'dnrR'
#define RNDIS_WRAPPER_MAGIC 0x524E4453u

typedef struct _RNDIS_MINIPORT_WRAPPER {
  LIST_ENTRY Link;
  ULONG Magic;
  PVOID DriverObject;
  PVOID RegistryPath;
  ULONG MajorVersion;
  ULONG MinorVersion;
  ULONGLONG RxPackets;
  ULONGLONG RxErrors;
  ULONGLONG TxComplete;
  ULONGLONG TxErrors;
  NTSTATUS LastRxStatus;
  NTSTATUS LastTxStatus;
  UCHAR Characteristics[128];
} RNDIS_MINIPORT_WRAPPER, *PRNDIS_MINIPORT_WRAPPER;

static KSPIN_LOCK g_rndis_lock = 0;
static LIST_ENTRY g_rndis_wrappers = {
  &g_rndis_wrappers,
  &g_rndis_wrappers
};

static PRNDIS_MINIPORT_WRAPPER rndis_find_wrapper_locked(PVOID context) {
  PLIST_ENTRY entry;
  PRNDIS_MINIPORT_WRAPPER w = (PRNDIS_MINIPORT_WRAPPER)context;

  if (w && w->Magic == RNDIS_WRAPPER_MAGIC) {
    return w;
  }

  for (entry = g_rndis_wrappers.Flink; entry != &g_rndis_wrappers;
    entry = entry->Flink) {
    PRNDIS_MINIPORT_WRAPPER item = CONTAINING_RECORD(
      entry,
      RNDIS_MINIPORT_WRAPPER,
      Link
    );
    if (item == w || item->DriverObject == context) {
      return item;
    }
  }

  return NULL;
}

NTSTATUS NTAPI RndisMInitializeWrapper(
  PVOID *rndis_wrapper_handle,
  PVOID system_specific1,
  PVOID system_specific2,
  PVOID characteristics
) {
  PRNDIS_MINIPORT_WRAPPER wrapper;
  KIRQL old_irql;

  if (!rndis_wrapper_handle || !characteristics) {
    return STATUS_INVALID_PARAMETER;
  }


  wrapper = (PRNDIS_MINIPORT_WRAPPER)ExAllocatePoolWithTag(
    NonPagedPoolNx,
    sizeof(*wrapper),
    RNDIS_TAG
  );
  if (!wrapper) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memset(wrapper, 0, sizeof(*wrapper));
  wrapper->Magic = RNDIS_WRAPPER_MAGIC;
  wrapper->DriverObject = system_specific1;
  wrapper->RegistryPath = system_specific2;
  wrapper->MajorVersion = 1u;
  wrapper->MinorVersion = 0u;
  memcpy(wrapper->Characteristics, characteristics, 64u);

  KeAcquireSpinLock(&g_rndis_lock, &old_irql);
  InsertTailList(&g_rndis_wrappers, &wrapper->Link);
  KeReleaseSpinLock(&g_rndis_lock, old_irql);

  *rndis_wrapper_handle = wrapper;
  return STATUS_SUCCESS;
}

void NTAPI RndisMIndicateReceive(
  PVOID miniport_adapter_context,
  PVOID message_head,
  PVOID microport_message_context,
  ULONG channel_type,
  NTSTATUS status
) {
  PRNDIS_MINIPORT_WRAPPER wrapper;
  KIRQL old_irql;

  (void)message_head;
  (void)microport_message_context;
  (void)channel_type;


  KeAcquireSpinLock(&g_rndis_lock, &old_irql);
  wrapper = rndis_find_wrapper_locked(miniport_adapter_context);
  if (wrapper) {
    wrapper->LastRxStatus = status;
    if (NT_SUCCESS(status)) {
      wrapper->RxPackets++;
    }
    else {
      wrapper->RxErrors++;
    }
  }
  KeReleaseSpinLock(&g_rndis_lock, old_irql);
}

void NTAPI RndisMSendComplete(
  PVOID miniport_adapter_context,
  PVOID message_head,
  NTSTATUS status
) {
  PRNDIS_MINIPORT_WRAPPER wrapper;
  KIRQL old_irql;

  (void)message_head;


  KeAcquireSpinLock(&g_rndis_lock, &old_irql);
  wrapper = rndis_find_wrapper_locked(miniport_adapter_context);
  if (wrapper) {
    wrapper->LastTxStatus = status;
    if (NT_SUCCESS(status)) {
      wrapper->TxComplete++;
    }
    else {
      wrapper->TxErrors++;
    }
  }
  KeReleaseSpinLock(&g_rndis_lock, old_irql);
}

NTSTATUS NTAPI DriverEntry(
  PDRIVER_OBJECT driver_object,
  PUNICODE_STRING registry_path
) {
  (void)driver_object;
  (void)registry_path;
  return STATUS_SUCCESS;
}
