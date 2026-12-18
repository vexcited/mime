#include <mime/ddk.h>
#include "rtl.h"

#define VEMGR_TAG 'rgmV'

typedef struct _VEMGR_PROCESS_ENTRY {
  LIST_ENTRY Link;
  HANDLE ProcessId;
  GUID PackageId;
  GUID VersionId;
  ULONG Flags;
} VEMGR_PROCESS_ENTRY, *PVEMGR_PROCESS_ENTRY;

typedef struct _VEMGR_PROCESS_INFO {
  GUID PackageId;
  GUID VersionId;
  ULONG Flags;
} VEMGR_PROCESS_INFO, *PVEMGR_PROCESS_INFO;

static KSPIN_LOCK g_vemgr_lock = 0;
static LIST_ENTRY g_vemgr_processes = {
  &g_vemgr_processes,
  &g_vemgr_processes
};

NTSTATUS NTAPI VeMgrLookupProcess(
  HANDLE process_id,
  PVOID context,
  PVEMGR_PROCESS_INFO out_info,
  PBOOLEAN out_is_virtual
) {
  KIRQL old_irql;
  PLIST_ENTRY entry;
  BOOLEAN found = FALSE;

  (void)context;

  if (!out_info || !out_is_virtual) {
    return STATUS_INVALID_PARAMETER;
  }

  memset(out_info, 0, sizeof(*out_info));
  *out_is_virtual = FALSE;

  KeAcquireSpinLock(&g_vemgr_lock, &old_irql);
  for (entry = g_vemgr_processes.Flink; entry != &g_vemgr_processes;
    entry = entry->Flink) {
    PVEMGR_PROCESS_ENTRY p = CONTAINING_RECORD(
      entry,
      VEMGR_PROCESS_ENTRY,
      Link
    );
    if (p->ProcessId == process_id) {
      out_info->PackageId = p->PackageId;
      out_info->VersionId = p->VersionId;
      out_info->Flags = p->Flags;
      *out_is_virtual = TRUE;
      found = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&g_vemgr_lock, old_irql);

  return found ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

NTSTATUS NTAPI DriverEntry(
  PDRIVER_OBJECT driver_object,
  PUNICODE_STRING registry_path
) {
  (void)driver_object;
  (void)registry_path;
  return STATUS_SUCCESS;
}
