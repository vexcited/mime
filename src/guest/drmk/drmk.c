#include <mime/ddk.h>
#include "rtl.h"

#define DRMK_TAG 'kmrD'

typedef struct _DRMRIGHTS {
  BOOLEAN CopyProtect;
  ULONG Reserved;
  BOOLEAN DigitalOutputDisable;
} DRMRIGHTS, *PDRMRIGHTS;

typedef struct _DRMFORWARD {
  ULONG Flags;
  PDEVICE_OBJECT DeviceObject;
  PFILE_OBJECT FileObject;
  PVOID Context;
} DRMFORWARD, *PDRMFORWARD;

typedef struct _DRM_CONTENT_ENTRY {
  LIST_ENTRY Link;
  ULONG ContentId;
  DRMRIGHTS Rights;
  PVOID *Handlers;
  ULONG NumHandlers;
} DRM_CONTENT_ENTRY;

static KSPIN_LOCK g_drmk_lock = 0;
static LIST_ENTRY g_drmk_contents = {&g_drmk_contents, &g_drmk_contents};
static volatile LONG g_next_content_id = 1;
static UCHAR g_drm_filter_desc[64];

static DRM_CONTENT_ENTRY *drm_find_locked(ULONG content_id)
{
  for (
    PLIST_ENTRY e = g_drmk_contents.Flink;
    e != &g_drmk_contents;
    e = e->Flink
  ) {
    DRM_CONTENT_ENTRY *cur = CONTAINING_RECORD(e, DRM_CONTENT_ENTRY, Link);
    if (cur->ContentId == content_id) {
      return cur;
    }
  }
  return nullptr;
}

NTSTATUS NTAPI DrmCreateContentMixed(
  PULONG pa_content_id,
  ULONG c_content_id,
  PULONG p_mixed_content_id
)
{
  if (!p_mixed_content_id) {
    return STATUS_INVALID_PARAMETER;
  }

  DRMRIGHTS merged = {FALSE, 0, FALSE};
  KIRQL irql;
  KeAcquireSpinLock(&g_drmk_lock, &irql);
  for (ULONG i = 0; i < c_content_id && pa_content_id; i++) {
    DRM_CONTENT_ENTRY *c = drm_find_locked(pa_content_id[i]);
    if (c) {
      if (c->Rights.CopyProtect) {
        merged.CopyProtect = TRUE;
      }
      if (c->Rights.DigitalOutputDisable) {
        merged.DigitalOutputDisable = TRUE;
      }
    }
  }
  KeReleaseSpinLock(&g_drmk_lock, irql);

  DRM_CONTENT_ENTRY *entry = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*entry), DRMK_TAG
  );
  if (!entry) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(entry, 0, sizeof(*entry));
  entry->ContentId = (ULONG)__atomic_fetch_add(
    &g_next_content_id, 1, __ATOMIC_RELAXED
  );
  entry->Rights = merged;

  KeAcquireSpinLock(&g_drmk_lock, &irql);
  InsertTailList(&g_drmk_contents, &entry->Link);
  KeReleaseSpinLock(&g_drmk_lock, irql);

  *p_mixed_content_id = entry->ContentId;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DrmDestroyContent(ULONG content_id)
{
  if (!content_id) {
    return STATUS_SUCCESS;
  }

  DRM_CONTENT_ENTRY *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_drmk_lock, &irql);
  found = drm_find_locked(content_id);
  if (found) {
    RemoveEntryList(&found->Link);
  }
  KeReleaseSpinLock(&g_drmk_lock, irql);

  if (!found) {
    return STATUS_INVALID_PARAMETER;
  }
  if (found->Handlers) {
    ExFreePoolWithTag(found->Handlers, DRMK_TAG);
  }
  ExFreePoolWithTag(found, DRMK_TAG);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DrmAddContentHandlers(
  ULONG content_id,
  PVOID *pa_handlers,
  ULONG num_handlers
)
{
  if (!pa_handlers || !num_handlers) {
    return STATUS_INVALID_PARAMETER;
  }
  if (!content_id) {
    return STATUS_SUCCESS;
  }

  PVOID *copy = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)num_handlers * sizeof(PVOID), DRMK_TAG
  );
  if (!copy) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memcpy(copy, pa_handlers, (SIZE_T)num_handlers * sizeof(PVOID));

  PVOID *old = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_drmk_lock, &irql);
  DRM_CONTENT_ENTRY *c = drm_find_locked(content_id);
  if (c) {
    old = c->Handlers;
    c->Handlers = copy;
    c->NumHandlers = num_handlers;
  }
  KeReleaseSpinLock(&g_drmk_lock, irql);

  if (!c) {
    ExFreePoolWithTag(copy, DRMK_TAG);
    return STATUS_INVALID_PARAMETER;
  }
  if (old) {
    ExFreePoolWithTag(old, DRMK_TAG);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DrmGetContentRights(ULONG content_id, PDRMRIGHTS rights)
{
  if (!rights) {
    return STATUS_INVALID_PARAMETER;
  }
  memset(rights, 0, sizeof(*rights));
  if (!content_id) {
    return STATUS_SUCCESS;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_drmk_lock, &irql);
  DRM_CONTENT_ENTRY *c = drm_find_locked(content_id);
  if (c) {
    *rights = c->Rights;
  }
  KeReleaseSpinLock(&g_drmk_lock, irql);
  return c ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI DrmForwardContentToDeviceObject(
  ULONG content_id,
  PVOID reserved,
  PDRMFORWARD drm_forward
)
{
  (void)reserved;
  if (!drm_forward || !drm_forward->DeviceObject) {
    return STATUS_INVALID_PARAMETER;
  }
  DRMRIGHTS rights = {};
  if (content_id) {
    NTSTATUS st = DrmGetContentRights(content_id, &rights);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DrmForwardContentToFileObject(
  ULONG content_id,
  PFILE_OBJECT file_object
)
{
  if (!file_object) {
    return STATUS_INVALID_PARAMETER;
  }
  DRMRIGHTS rights = {};
  if (content_id) {
    NTSTATUS st = DrmGetContentRights(content_id, &rights);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DrmForwardContentToInterface(
  ULONG content_id,
  PVOID unknown,
  ULONG num_methods
)
{
  if (!unknown || !num_methods) {
    return STATUS_INVALID_PARAMETER;
  }
  DRMRIGHTS rights = {};
  if (content_id) {
    NTSTATUS st = DrmGetContentRights(content_id, &rights);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }
  return STATUS_SUCCESS;
}

PVOID NTAPI DrmGetFilterDescriptor(void)
{
  return g_drm_filter_desc;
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
