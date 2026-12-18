#include "../ntos.h"

#define STATUS_INVALID_LEVEL_ ((NTSTATUS)0xC0000148L)
#define STATUS_DEVICE_NOT_READY_ ((NTSTATUS)0xC00000A3L)

/*
 * live kernel dumps need the dump stack and the memory manager's capture of a running system, which this kernel does
 * not have. it answers as windows does before DbgkInitialize readied the reports: after the level is checked, the
 * request is refused as the facility is not ready.
 */
NTSTATUS NTAPI DbgkWerCaptureLiveKernelDump2(PCWSTR component, ULONG bug_check_code, ULONG_PTR p1, ULONG_PTR p2,
                                             ULONG_PTR p3, ULONG_PTR p4, PVOID dump_control)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL_;
    return STATUS_DEVICE_NOT_READY_;
}

/* the first form: its flags and buffers make the dump control the second takes. */
NTSTATUS NTAPI DbgkWerCaptureLiveKernelDump(PCWSTR component, ULONG bug_check_code, ULONG_PTR p1, ULONG_PTR p2,
                                            ULONG_PTR p3, ULONG_PTR p4, ULONG_PTR seventh, ULONG_PTR eighth,
                                            ULONG flags)
{
    struct {
        ULONG Version;
        ULONG Size;
        ULONG_PTR Eighth;
        ULONG_PTR Seventh;
        ULONG Flags;
        ULONG Reserved[3];
    } control = {1, 40, eighth, seventh, flags, {}};
    return DbgkWerCaptureLiveKernelDump2(component, bug_check_code, p1, p2, p3, p4, &control);
}

typedef struct _LKMD_CALLBACK_ENTRY {
  PVOID Callback;
  PVOID Context;
  ULONG Flags;
} LKMD_CALLBACK_ENTRY;

static LKMD_CALLBACK_ENTRY g_lkmd_callbacks[16];
static EX_PUSH_LOCK g_lkmd_lock;

NTSTATUS NTAPI DbgkLkmdRegisterCallback(PVOID callback, PVOID context,
                                        ULONG flags)
{
  if (!callback)
    return STATUS_INVALID_PARAMETER;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_lkmd_lock);
  NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_lkmd_callbacks); i++) {
    if (!g_lkmd_callbacks[i].Callback) {
      g_lkmd_callbacks[i].Callback = callback;
      g_lkmd_callbacks[i].Context = context;
      g_lkmd_callbacks[i].Flags = flags;
      status = STATUS_SUCCESS;
      break;
    }
  }
  ExfReleasePushLockExclusive(&g_lkmd_lock);
  KeLeaveCriticalRegion();
  return status;
}
