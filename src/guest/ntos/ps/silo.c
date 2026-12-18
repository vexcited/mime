#include "../ntos.h"
#include <mime/ntse.h>

/*
 * server silos. mime runs no server silo, so every thread and process is in the host silo, which drivers name with a
 * NULL silo. the host silo still keeps the per silo storage drivers use: slots, allocated once for the whole system,
 * that each hold a context object, referenced while a caller looks at it, permanent once made so.
 */
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define STATUS_NOT_SUPPORTED_ ((NTSTATUS)0xC00000BBL)
#define STATUS_OBJECT_NAME_EXISTS_ ((NTSTATUS)0xC0000035L)
#define STATUS_NOT_A_SILO_ ((NTSTATUS)0xC0000509L)
#define STATUS_NOT_HOST_SILO_ ((NTSTATUS)0xC0000161L)
#define SILO_SLOTS (32 + 256)
#define SILO_TAG KI_TAG('S', 'i', 'l', 'o')

typedef struct _SILO_CONTEXT {
    volatile LONG References;
    SILO_CONTEXT_CLEANUP_CALLBACK Cleanup;
    alignas(16) UCHAR Data[]; /* what the driver sees. */
} SILO_CONTEXT;

typedef struct _SERVERSILO_MONITOR {
    LIST_ENTRY Links;
    ULONG Slot;
    BOOLEAN MonitorHost, MonitorExisting, Started;
    SILO_MONITOR_CREATE_CALLBACK Create;
    SILO_MONITOR_TERMINATE_CALLBACK Terminate;
} SERVERSILO_MONITOR;

typedef struct _SILO_INFO {
  struct _SILO_INFO *Next;
  PESILO Silo;
  PESILO Parent;
  ULONG Identifier;
  ULONG ServiceSessionId;
  BOOLEAN IsServerSilo;
  GUID ContainerId;
  volatile LONG HardRefCount;
  volatile LONG Terminated;
  NTSTATUS TerminationStatus;
  UNICODE_STRING Name;
} SILO_INFO;

KI_PAGEDATA POBJECT_TYPE PsSiloContextNonPagedType;
KI_PAGEDATA POBJECT_TYPE PsSiloContextPagedType;

static const UNICODE_STRING g_host_silo_name =
  RTL_CONSTANT_STRING(L"PsHostSilo");

static ULONG_PTR g_slots[SILO_SLOTS];
static UCHAR g_slot_used[SILO_SLOTS];
static KSPIN_LOCK g_lock;
static LIST_ENTRY g_monitors = {&g_monitors, &g_monitors};
static SILO_INFO *g_silos;
static ULONG g_host_service_session_id;

NTSTATUS PspRegisterSiloInfo(PESILO silo, PESILO parent, ULONG id,
                             ULONG session_id, BOOLEAN is_server,
                             const GUID *container_id)
{
  if (!silo)
    return STATUS_INVALID_PARAMETER;

  SILO_INFO *entry =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry), SILO_TAG);
  if (!entry)
    return STATUS_INSUFFICIENT_RESOURCES;

  entry->Silo = silo;
  entry->Parent = parent;
  entry->Identifier = id;
  entry->ServiceSessionId = session_id;
  entry->IsServerSilo = is_server != 0;
  entry->HardRefCount = 1;
  entry->Terminated = 0;
  entry->TerminationStatus = STATUS_SUCCESS;
  if (container_id)
    entry->ContainerId = *container_id;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  entry->Next = g_silos;
  g_silos = entry;
  KeReleaseSpinLock(&g_lock, irql);
  return STATUS_SUCCESS;
}

void PspSetHostServiceSessionId(ULONG session_id)
{
  __atomic_store_n(&g_host_service_session_id, session_id, __ATOMIC_RELEASE);
}

static SILO_INFO *find_silo_locked(PESILO silo)
{
  for (SILO_INFO *e = g_silos; e; e = e->Next) {
    if (e->Silo == silo)
      return e;
  }
  return nullptr;
}

static SILO_CONTEXT *context_of(PVOID data)
{
    return CONTAINING_RECORD(data, SILO_CONTEXT, Data);
}

PESILO NTAPI PsGetHostSilo(void)
{
    return nullptr;
}

BOOLEAN NTAPI PsIsHostSilo(PESILO silo)
{
    return silo == nullptr;
}

PESILO NTAPI PsGetEffectiveServerSilo(PESILO silo)
{
  if (!silo)
    return nullptr;

  KIRQL irql;
  PESILO result = nullptr;
  KeAcquireSpinLock(&g_lock, &irql);
  for (PESILO cur = silo; cur;) {
    SILO_INFO *info = find_silo_locked(cur);
    if (!info)
      break;
    if (info->IsServerSilo) {
      result = info->Silo;
      break;
    }
    cur = info->Parent;
  }
  KeReleaseSpinLock(&g_lock, irql);
  return result;
}

PESILO NTAPI PsGetProcessServerSilo(PEPROCESS process)
{
  if (!process || !process->Job)
    return nullptr;
  return PsGetEffectiveServerSilo(process->Job);
}

PESILO NTAPI PsGetCurrentServerSilo(void)
{
  PETHREAD thread = PsCurrentThread();
  if (!thread)
    return nullptr;

  PESILO attached = thread->AttachedSilo;
  if (attached && attached != (PESILO)(ULONG_PTR)-3)
    return PsGetEffectiveServerSilo(attached);
  return PsGetProcessServerSilo((PEPROCESS)thread->Tcb.Process);
}

PESILO NTAPI PsGetCurrentSilo(void)
{
    return PsCurrentThread()->AttachedSilo;
}

BOOLEAN NTAPI PsIsCurrentThreadInServerSilo(void)
{
  return PsGetCurrentServerSilo() != nullptr;
}

PESILO NTAPI PsGetParentSilo(PVOID job)
{
  if (!job)
    return nullptr;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked((PESILO)job);
  PESILO parent = info ? info->Parent : nullptr;
  KeReleaseSpinLock(&g_lock, irql);
  return parent;
}

PESILO NTAPI PsAttachSiloToCurrentThread(PESILO silo)
{
    PETHREAD thread = PsCurrentThread();
    PESILO previous = thread->AttachedSilo;
    thread->AttachedSilo = silo;
    return previous;
}

void NTAPI PsDetachSiloFromCurrentThread(PESILO previous)
{
    PsCurrentThread()->AttachedSilo = previous;
}

ULONG NTAPI PsGetSiloIdentifier(PESILO silo)
{
  if (!silo)
    return 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked(silo);
  ULONG id = info ? info->Identifier : 0;
  KeReleaseSpinLock(&g_lock, irql);
  return id;
}

ULONG NTAPI PsGetServerSiloServiceSessionId(PESILO silo)
{
  if (!silo)
    return __atomic_load_n(&g_host_service_session_id, __ATOMIC_RELAXED);

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked(silo);
  ULONG session_id = info ? info->ServiceSessionId : g_host_service_session_id;
  KeReleaseSpinLock(&g_lock, irql);
  return session_id;
}

const GUID *PspGetSiloContainerId(PESILO silo)
{
  if (!silo)
    return nullptr;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked(silo);
  const GUID *id = info ? &info->ContainerId : nullptr;
  KeReleaseSpinLock(&g_lock, irql);
  return id;
}

NTSTATUS NTAPI PsGetJobSilo(PVOID job, PESILO *silo)
{
  if (!job || !silo)
    return STATUS_INVALID_PARAMETER;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked((PESILO)job);
  KeReleaseSpinLock(&g_lock, irql);

  if (!info) {
    *silo = nullptr;
    return STATUS_NOT_A_SILO_;
  }
  *silo = info->Silo;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsAllocSiloContextSlot(ULONG_PTR reserved, PULONG slot)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (ULONG i = 0; i < SILO_SLOTS; i++)
        if (!g_slot_used[i]) {
            g_slot_used[i] = 1;
            KeReleaseSpinLock(&g_lock, irql);
            *slot = i;
            return STATUS_SUCCESS;
        }
    KeReleaseSpinLock(&g_lock, irql);
    return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS NTAPI PsFreeSiloContextSlot(ULONG slot)
{
    if (slot >= SILO_SLOTS || !g_slot_used[slot])
        return STATUS_INVALID_PARAMETER;
    g_slot_used[slot] = 0;
    return STATUS_SUCCESS;
}

/* PsSiloContextPagedType or the nonpaged one, chosen by the pool type. */
NTSTATUS NTAPI PsCreateSiloContext(PESILO silo, ULONG size, POOL_TYPE type, SILO_CONTEXT_CLEANUP_CALLBACK cleanup,
                                   PVOID *context)
{
    if (type != PagedPool && type != NonPagedPoolNx)
        return STATUS_INVALID_PARAMETER;
    SILO_CONTEXT *c = ExAllocatePool2(type == PagedPool ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED,
                                      sizeof(*c) + size, SILO_TAG);
    if (!c)
        return STATUS_INSUFFICIENT_RESOURCES;
    c->References = 1;
    c->Cleanup = cleanup;
    *context = c->Data;
    return STATUS_SUCCESS;
}

void NTAPI PsReferenceSiloContext(PVOID context)
{
    __atomic_add_fetch(&context_of(context)->References, 1, __ATOMIC_ACQ_REL);
}

void NTAPI PsDereferenceSiloContext(PVOID context)
{
    SILO_CONTEXT *c = context_of(context);
    if (__atomic_sub_fetch(&c->References, 1, __ATOMIC_ACQ_REL))
        return;
    if (c->Cleanup)
        c->Cleanup(context);
    ExFreePoolWithTag(c, SILO_TAG);
}

static NTSTATUS insert(ULONG slot, PVOID context, BOOLEAN permanent)
{
    if (slot >= SILO_SLOTS || !context)
        return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    if (g_slots[slot]) {
        KeReleaseSpinLock(&g_lock, irql);
        return STATUS_OBJECT_NAME_EXISTS_;
    }
    PsReferenceSiloContext(context);
    g_slots[slot] = (ULONG_PTR)context | permanent;
    KeReleaseSpinLock(&g_lock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsInsertSiloContext(PESILO silo, ULONG slot, PVOID context)
{
    return silo ? STATUS_NOT_A_SILO_ : insert(slot, context, FALSE);
}

NTSTATUS NTAPI PsInsertPermanentSiloContext(PESILO silo, ULONG slot, PVOID context)
{
    return silo ? STATUS_NOT_A_SILO_ : insert(slot, context, TRUE);
}

NTSTATUS NTAPI PsGetSiloContext(PESILO silo, ULONG slot, PVOID *context)
{
    *context = nullptr;
    if (silo)
        return STATUS_NOT_A_SILO_;
    if (slot >= SILO_SLOTS)
        return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    PVOID c = (PVOID)(g_slots[slot] & ~(ULONG_PTR)1);
    if (c)
        PsReferenceSiloContext(c);
    KeReleaseSpinLock(&g_lock, irql);
    *context = c;
    return c ? STATUS_SUCCESS : STATUS_NOT_FOUND_;
}

/* without a reference, which only a permanent context may be looked at with. */
NTSTATUS NTAPI PsGetPermanentSiloContext(PESILO silo, ULONG slot, PVOID *context)
{
    *context = nullptr;
    if (silo)
        return STATUS_NOT_A_SILO_;
    if (slot >= SILO_SLOTS)
        return STATUS_INVALID_PARAMETER;
    ULONG_PTR value = __atomic_load_n(&g_slots[slot], __ATOMIC_ACQUIRE);
    if (!(value & ~(ULONG_PTR)1))
        return STATUS_NOT_FOUND_;
    if (!(value & 1))
        return STATUS_NOT_SUPPORTED_;
    *context = (PVOID)(value & ~(ULONG_PTR)1);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsMakeSiloContextPermanent(PESILO silo, ULONG slot)
{
    if (silo)
        return STATUS_NOT_A_SILO_;
    if (slot >= SILO_SLOTS)
        return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    NTSTATUS status = g_slots[slot] ? STATUS_SUCCESS : STATUS_NOT_FOUND_;
    g_slots[slot] |= g_slots[slot] ? 1 : 0;
    KeReleaseSpinLock(&g_lock, irql);
    return status;
}

/* a permanent context stays; the removed one is handed back with the slot's reference. */
NTSTATUS NTAPI PsRemoveSiloContext(PESILO silo, ULONG slot, PVOID *removed)
{
    if (silo)
        return STATUS_NOT_A_SILO_;
    if (slot >= SILO_SLOTS)
        return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    ULONG_PTR value = g_slots[slot];
    NTSTATUS status = !value ? STATUS_NOT_FOUND_ : (value & 1) ? STATUS_NOT_SUPPORTED_ : STATUS_SUCCESS;
    if (NT_SUCCESS(status))
        g_slots[slot] = 0;
    KeReleaseSpinLock(&g_lock, irql);
    if (!NT_SUCCESS(status))
        return status;
    if (removed)
        *removed = (PVOID)value;
    else
        PsDereferenceSiloContext((PVOID)value);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsReplaceSiloContext(PESILO silo, ULONG slot, PVOID context, PVOID *old)
{
    if (silo)
        return STATUS_NOT_A_SILO_;
    if (slot >= SILO_SLOTS || !context)
        return STATUS_INVALID_PARAMETER;
    PsReferenceSiloContext(context);
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    ULONG_PTR value = g_slots[slot];
    if (value & 1) {
        KeReleaseSpinLock(&g_lock, irql);
        PsDereferenceSiloContext(context);
        return STATUS_NOT_SUPPORTED_;
    }
    g_slots[slot] = (ULONG_PTR)context;
    KeReleaseSpinLock(&g_lock, irql);
    if (old)
        *old = (PVOID)value;
    else if (value)
        PsDereferenceSiloContext((PVOID)value);
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- monitors */

NTSTATUS NTAPI PsRegisterSiloMonitor(PSILO_MONITOR_REGISTRATION registration, PSILO_MONITOR *out)
{
    if (!registration->Version || !registration->DriverObjectName || !registration->DriverObjectName->Length ||
        (!registration->CreateCallback && !registration->TerminateCallback))
        return STATUS_INVALID_PARAMETER;
    if (!PsIsHostSilo(PsGetCurrentSilo()))
        return STATUS_NOT_HOST_SILO_;
    SERVERSILO_MONITOR *m = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*m), SILO_TAG);
    if (!m)
        return STATUS_INSUFFICIENT_RESOURCES;
    m->MonitorHost = registration->MonitorHost;
    m->MonitorExisting = registration->MonitorExistingSilos;
    m->Create = registration->CreateCallback;
    m->Terminate = registration->TerminateCallback;
    NTSTATUS status = PsAllocSiloContextSlot(0, &m->Slot);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(m, SILO_TAG);
        return status;
    }
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    InsertTailList(&g_monitors, &m->Links);
    KeReleaseSpinLock(&g_lock, irql);
    *out = m;
    return STATUS_SUCCESS;
}

/* the host silo is told of first when the monitor asks for it; the existing server silos are none. */
NTSTATUS NTAPI PsStartSiloMonitor(PSILO_MONITOR monitor)
{
    if (monitor->Started)
        return STATUS_INVALID_PARAMETER;
    monitor->Started = TRUE;
    if (monitor->MonitorHost && monitor->Create)
        return monitor->Create(nullptr);
    return STATUS_SUCCESS;
}

ULONG NTAPI PsGetSiloMonitorContextSlot(PSILO_MONITOR monitor)
{
    return monitor->Slot;
}

void NTAPI PsUnregisterSiloMonitor(PSILO_MONITOR monitor)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    RemoveEntryList(&monitor->Links);
    ULONG_PTR value = g_slots[monitor->Slot];
    g_slots[monitor->Slot] = 0;
    KeReleaseSpinLock(&g_lock, irql);
    if (value & ~(ULONG_PTR)1)
        PsDereferenceSiloContext((PVOID)(value & ~(ULONG_PTR)1));
    PsFreeSiloContextSlot(monitor->Slot);
    ExFreePoolWithTag(monitor, SILO_TAG);
}

NTSTATUS NTAPI PsAcquireSiloHardReference(PESILO silo)
{
  if (!silo)
    return STATUS_SUCCESS;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked(silo);
  if (!info || __atomic_load_n(&info->Terminated, __ATOMIC_ACQUIRE)) {
    KeReleaseSpinLock(&g_lock, irql);
    return STATUS_PROCESS_IS_TERMINATING;
  }

  LONG count = __atomic_load_n(&info->HardRefCount, __ATOMIC_RELAXED);
  for (;;) {
    if (count <= 0) {
      KeReleaseSpinLock(&g_lock, irql);
      return STATUS_PROCESS_IS_TERMINATING;
    }

    if (__atomic_compare_exchange_n(&info->HardRefCount, &count, count + 1,
                                    TRUE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
      break;
  }

  ObReferenceObject(silo);
  KeReleaseSpinLock(&g_lock, irql);
  return STATUS_SUCCESS;
}

void NTAPI PsReleaseSiloHardReference(PESILO silo)
{
  if (!silo)
    return;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked(silo);
  if (info) {
    LONG count = __atomic_load_n(&info->HardRefCount, __ATOMIC_RELAXED);
    while (count > 0) {
      if (__atomic_compare_exchange_n(&info->HardRefCount, &count, count - 1,
                                      TRUE, __ATOMIC_ACQ_REL,
                                      __ATOMIC_RELAXED))
        break;
    }
  }
  KeReleaseSpinLock(&g_lock, irql);

  ObDereferenceObject(silo);
}

PCUNICODE_STRING NTAPI PsGetCurrentServerSiloName(void)
{
  PESILO silo = PsGetCurrentServerSilo();
  if (!silo)
    return &g_host_silo_name;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked(silo);
  PCUNICODE_STRING name =
    (info && info->Name.Length) ? &info->Name : &g_host_silo_name;
  KeReleaseSpinLock(&g_lock, irql);
  return name;
}

PESILO NTAPI PsGetProcessSilo(PEPROCESS process)
{
  if (!process || !process->Job)
    return nullptr;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked(process->Job);
  PESILO silo = info ? info->Silo : nullptr;
  KeReleaseSpinLock(&g_lock, irql);
  return silo;
}

BOOLEAN NTAPI PsIsProcessInAppSilo(PEPROCESS process)
{
  PESILO silo = PsGetProcessSilo(process);
  if (!silo)
    return FALSE;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked(silo);
  BOOLEAN in_app = info && !info->IsServerSilo;
  KeReleaseSpinLock(&g_lock, irql);
  return in_app;
}

void NTAPI PsTerminateServerSilo(PESILO silo, NTSTATUS status)
{
  if (!silo)
    return;

  SILO_MONITOR_TERMINATE_CALLBACK callbacks[32];
  ULONG cb_count = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  SILO_INFO *info = find_silo_locked(silo);
  if (!info || !info->IsServerSilo) {
    KeReleaseSpinLock(&g_lock, irql);
    return;
  }

  LONG already = __atomic_exchange_n(&info->Terminated, 1, __ATOMIC_ACQ_REL);
  if (already) {
    KeReleaseSpinLock(&g_lock, irql);
    return;
  }

  info->TerminationStatus = status;
  for (PLIST_ENTRY l = g_monitors.Flink;
       l != &g_monitors && cb_count < RTL_NUMBER_OF(callbacks); l = l->Flink) {
    SERVERSILO_MONITOR *m = CONTAINING_RECORD(l, SERVERSILO_MONITOR, Links);
    if (m->Started && m->Terminate)
      callbacks[cb_count++] = m->Terminate;
  }
  KeReleaseSpinLock(&g_lock, irql);

  for (ULONG i = 0; i < cb_count; i++)
    callbacks[i](silo);

  PEPROCESS targets[64];
  ULONG proc_count = 0;
  ULONG64 disp = KiAcquireDispatcherLock();
  for (PLIST_ENTRY l = PsActiveProcessList()->Flink;
       l != PsActiveProcessList() && proc_count < RTL_NUMBER_OF(targets);
       l = l->Flink) {
    PEPROCESS p = CONTAINING_RECORD(l, EPROCESS, ActiveProcessLinks);
    if (p->Job == silo && !p->SystemProcess) {
      ObReferenceObject(p);
      targets[proc_count++] = p;
    }
  }
  KiReleaseDispatcherLock(disp);

  for (ULONG i = 0; i < proc_count; i++) {
    PspTerminateProcess(targets[i], status);
    ObDereferenceObject(targets[i]);
  }
}
