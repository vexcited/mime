#include <mime/ddk.h>
#include "rtl.h"

#define NDISTAPI_TAG 'ipTN'
#define NDISTAPI_MAX_EVENTS 32u

typedef struct _NDISTAPI_EVENT_ITEM {
  ULONG Size;
  UCHAR Payload[64];
} NDISTAPI_EVENT_ITEM;

typedef struct _NDISTAPI_PROVIDER {
  LIST_ENTRY Link;
  PVOID ProviderHandle;
  PVOID RequestHandler;
  ULONG BaseId;
  ULONG CompletedRequests;
  NTSTATUS LastStatus;
  ULONG EventHead;
  ULONG EventCount;
  NDISTAPI_EVENT_ITEM Events[NDISTAPI_MAX_EVENTS];
} NDISTAPI_PROVIDER, *PNDISTAPI_PROVIDER;

typedef struct _NDISTAPI_CHARACTERISTICS {
  PVOID RequestProc;
  GUID MediaType;
} NDISTAPI_CHARACTERISTICS, *PNDISTAPI_CHARACTERISTICS;

static KSPIN_LOCK g_tapi_lock = 0;
static LIST_ENTRY g_tapi_providers = {
  &g_tapi_providers,
  &g_tapi_providers
};
static LONG g_tapi_next_base_id = 0x1000;

static PNDISTAPI_PROVIDER tapi_find_locked(PVOID provider_handle) {
  PLIST_ENTRY entry;

  for (entry = g_tapi_providers.Flink; entry != &g_tapi_providers;
    entry = entry->Flink) {
    PNDISTAPI_PROVIDER p = CONTAINING_RECORD(
      entry,
      NDISTAPI_PROVIDER,
      Link
    );
    if (p->ProviderHandle == provider_handle) {
      return p;
    }
  }

  return NULL;
}

NTSTATUS NTAPI NdisTapiRegisterProvider(
  PVOID provider_handle,
  PNDISTAPI_CHARACTERISTICS characteristics
) {
  PNDISTAPI_PROVIDER prov;
  KIRQL old_irql;

  if (!provider_handle || !characteristics) {
    return STATUS_INVALID_PARAMETER;
  }


  prov = (PNDISTAPI_PROVIDER)ExAllocatePoolWithTag(
    NonPagedPoolNx,
    sizeof(*prov),
    NDISTAPI_TAG
  );
  if (!prov) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memset(prov, 0, sizeof(*prov));
  prov->ProviderHandle = provider_handle;
  prov->RequestHandler = characteristics->RequestProc;
  prov->BaseId = (ULONG)__atomic_add_fetch(
    &g_tapi_next_base_id,
    0x100,
    __ATOMIC_SEQ_CST
  );

  KeAcquireSpinLock(&g_tapi_lock, &old_irql);
  if (tapi_find_locked(provider_handle)) {
    KeReleaseSpinLock(&g_tapi_lock, old_irql);
    ExFreePoolWithTag(prov, NDISTAPI_TAG);
    return STATUS_OBJECT_NAME_COLLISION;
  }
  InsertTailList(&g_tapi_providers, &prov->Link);
  KeReleaseSpinLock(&g_tapi_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NdisTapiDeregisterProvider(PVOID provider_handle) {
  PNDISTAPI_PROVIDER prov;
  KIRQL old_irql;


  KeAcquireSpinLock(&g_tapi_lock, &old_irql);
  prov = tapi_find_locked(provider_handle);
  if (prov) {
    RemoveEntryList(&prov->Link);
  }
  KeReleaseSpinLock(&g_tapi_lock, old_irql);

  if (!prov) {
    return STATUS_NOT_FOUND;
  }

  ExFreePoolWithTag(prov, NDISTAPI_TAG);
  return STATUS_SUCCESS;
}

void NTAPI NdisTapiCompleteRequest(
  PVOID provider_handle,
  PVOID ndis_tapi_request,
  NTSTATUS status
) {
  PNDISTAPI_PROVIDER prov;
  KIRQL old_irql;


  if (ndis_tapi_request) {
    *(PNTSTATUS)ndis_tapi_request = status;
  }

  KeAcquireSpinLock(&g_tapi_lock, &old_irql);
  prov = tapi_find_locked(provider_handle);
  if (prov) {
    prov->CompletedRequests++;
    prov->LastStatus = status;
  }
  KeReleaseSpinLock(&g_tapi_lock, old_irql);
}

void NTAPI NdisTapiIndicateStatus(
  PVOID provider_handle,
  const void *status_buffer,
  ULONG status_buffer_size
) {
  PNDISTAPI_PROVIDER prov;
  KIRQL old_irql;
  ULONG slot;
  ULONG copy_len;

  if (!status_buffer || status_buffer_size == 0) {
    return;
  }


  KeAcquireSpinLock(&g_tapi_lock, &old_irql);
  prov = tapi_find_locked(provider_handle);
  if (prov) {
    slot = (prov->EventHead + prov->EventCount) % NDISTAPI_MAX_EVENTS;
    if (prov->EventCount == NDISTAPI_MAX_EVENTS) {
      prov->EventHead = (prov->EventHead + 1u) % NDISTAPI_MAX_EVENTS;
    }
    else {
      prov->EventCount++;
    }

    copy_len = status_buffer_size;
    if (copy_len > sizeof(prov->Events[slot].Payload)) {
      copy_len = sizeof(prov->Events[slot].Payload);
    }
    prov->Events[slot].Size = copy_len;
    memcpy(prov->Events[slot].Payload, status_buffer, copy_len);
  }
  KeReleaseSpinLock(&g_tapi_lock, old_irql);
}

NTSTATUS NTAPI DriverEntry(
  PDRIVER_OBJECT driver_object,
  PUNICODE_STRING registry_path
) {
  (void)driver_object;
  (void)registry_path;
  return STATUS_SUCCESS;
}
