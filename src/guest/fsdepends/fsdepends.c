#include <mime/ddk.h>
#include "rtl.h"

#define FSDEP_TAG 'peDF'

typedef struct _FSDEP_ENTRY {
  LIST_ENTRY Link;
  volatile LONG Refs;
  PVOID RegistrationData;
  WCHAR DeviceName[128];
} FSDEP_ENTRY;

static KSPIN_LOCK g_fsdep_lock = 0;
static LIST_ENTRY g_fsdep_list = {&g_fsdep_list, &g_fsdep_list};

NTSTATUS NTAPI DependentFSRegister(PVOID reg_data, PVOID *handle_out)
{
  if (!reg_data || !handle_out) {
    return STATUS_INVALID_PARAMETER;
  }
  FSDEP_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), FSDEP_TAG);
  if (!e) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(e, 0, sizeof(*e));
  e->Refs = 1;
  e->RegistrationData = reg_data;

  KIRQL irql;
  KeAcquireSpinLock(&g_fsdep_lock, &irql);
  InsertTailList(&g_fsdep_list, &e->Link);
  KeReleaseSpinLock(&g_fsdep_lock, irql);

  *handle_out = e;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DependentFSUnregister(PVOID handle)
{
  FSDEP_ENTRY *e = (FSDEP_ENTRY *)handle;
  if (!e) {
    return STATUS_INVALID_PARAMETER;
  }
  BOOLEAN found = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_fsdep_lock, &irql);
  for (PLIST_ENTRY p = g_fsdep_list.Flink; p != &g_fsdep_list; p = p->Flink) {
    if (CONTAINING_RECORD(p, FSDEP_ENTRY, Link) == e) {
      RemoveEntryList(&e->Link);
      found = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&g_fsdep_lock, irql);

  if (!found) {
    return STATUS_INVALID_PARAMETER;
  }
  if (__atomic_sub_fetch(&e->Refs, 1, __ATOMIC_ACQ_REL) == 0) {
    ExFreePoolWithTag(e, FSDEP_TAG);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DependentFSRegisterDeviceName(
  PVOID handle,
  PCUNICODE_STRING device_name
)
{
  FSDEP_ENTRY *e = (FSDEP_ENTRY *)handle;
  if (!e || !device_name || !device_name->Buffer) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG chars = device_name->Length / sizeof(WCHAR);
  if (chars > 127) {
    chars = 127;
  }
  memcpy(e->DeviceName, device_name->Buffer, chars * sizeof(WCHAR));
  e->DeviceName[chars] = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DependentFSReferenceDependency(PVOID handle, PVOID target)
{
  (void)target;
  FSDEP_ENTRY *e = (FSDEP_ENTRY *)handle;
  if (!e) {
    return STATUS_INVALID_PARAMETER;
  }
  __atomic_add_fetch(&e->Refs, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DependentFSCheckFileHandle(HANDLE file_handle, PULONG flags_out)
{
  if (!file_handle) {
    return STATUS_INVALID_HANDLE;
  }
  if (flags_out) {
    *flags_out = 0;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DependentFSCheckStoragePrivilege(
  PVOID security_context,
  ACCESS_MASK desired_access
)
{
  (void)security_context;
  (void)desired_access;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DependentFSDismountForSystemEvent(PVOID handle, ULONG event_id)
{
  (void)event_id;
  if (!handle) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DependentFSDismountForUnsurface(PVOID handle)
{
  if (!handle) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DependentFSGetVirtualStoragePolicies(
  PVOID handle,
  PULONG policy_flags_out
)
{
  (void)handle;
  if (!policy_flags_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *policy_flags_out = 0;
  return STATUS_SUCCESS;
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
