#include "../ntos.h"
#include <mime/ntse.h>

/* thread creation, notifications and process queries of the process manager that drivers call. */
#define IMAGE_FILE_MACHINE_I386_ 0x014C
#define IMAGE_FILE_MACHINE_ARMNT_ 0x01C4

typedef struct {
    KAFFINITY Mask;
    USHORT Group;
    USHORT Reserved[3];
} GROUP_AFFINITY, *PGROUP_AFFINITY;

BOOLEAN NTAPI SeSecurityAttributePresent(PVOID token, PCUNICODE_STRING name);
PVOID NTAPI PsReferencePrimaryToken(PEPROCESS process);
void NTAPI PsDereferencePrimaryToken(PVOID token);
void NTAPI KeSetSystemGroupAffinityThread(PGROUP_AFFINITY affinity, PGROUP_AFFINITY previous);
USHORT NTAPI PsWow64GetProcessMachine(PEPROCESS process);
UCHAR NTAPI KeSetIdealProcessorThread(PKTHREAD thread, UCHAR processor);

/* mime keeps no energy account of components, so the time a component reports goes nowhere. */
void NTAPI PsUpdateComponentPower(PEPROCESS process, ULONG component, ULONGLONG value)
{
    if (component > 14 || !component)
        __fastfail(0x25);
}

/* whether the token carries the claims of a system app and of a packaged app. */
void NTAPI PsQueryProcessAttributesByToken(PVOID token, PBOOLEAN system_app, PBOOLEAN packaged)
{
    static const UNICODE_STRING sys_app = RTL_CONSTANT_STRING(L"WIN://SYSAPPID");
    static const UNICODE_STRING package = RTL_CONSTANT_STRING(L"WIN://PKG");
    if (system_app)
        *system_app = SeSecurityAttributePresent(token, &sys_app);
    if (packaged)
        *packaged = SeSecurityAttributePresent(token, &package);
}

HANDLE NTAPI PsGetProcessWin32WindowStation(PEPROCESS process)
{
    return process->Win32WindowStation;
}

void NTAPI PsSetProcessWindowStation(PEPROCESS process, HANDLE station)
{
    process->Win32WindowStation = station;
}

NTSTATUS PspSetCreateThreadNotifyRoutineEx(ULONG type, PVOID routine);

NTSTATUS NTAPI PsSetCreateThreadNotifyRoutineEx(ULONG type, PVOID routine)
{
  return PspSetCreateThreadNotifyRoutineEx(type, routine);
}

typedef struct {
    PKSTART_ROUTINE Start;
    PVOID Context;
    GROUP_AFFINITY Affinity;
    BOOLEAN HasAffinity;
    BOOLEAN HasIdeal;
    UCHAR Ideal;
} PLACED_THREAD;

static void NTAPI placed_start(PVOID parameter)
{
    PLACED_THREAD placed = *(PLACED_THREAD *)parameter;
    ExFreePool(parameter);
    if (placed.HasAffinity) {
        GROUP_AFFINITY previous;
        KeSetSystemGroupAffinityThread(&placed.Affinity, &previous);
    }
    if (placed.HasIdeal)
        KeSetIdealProcessorThread(KeGetCurrentThread(), placed.Ideal);
    placed.Start(placed.Context);
}

/* a system thread that starts on the given processors, or with the given ideal one. */
NTSTATUS NTAPI PsCreateSystemThreadEx(PHANDLE handle, ULONG access, POBJECT_ATTRIBUTES attributes, HANDLE process,
                                      PCLIENT_ID client, PKSTART_ROUTINE start, PVOID context,
                                      PGROUP_AFFINITY affinity, PULONG ideal)
{
    if (KeGetCurrentIrql() > APC_LEVEL)
        KeBugCheckEx(0xC8, (ULONG_PTR)KeGetCurrentIrql() << 16 | 4, 0, 0, 0);
    if (!affinity && !ideal)
        return PsCreateSystemThread(handle, access, attributes, process, client, start, context);
    PLACED_THREAD *placed = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*placed), KI_TAG('P', 's', 'T', 'x'));
    if (!placed)
        return STATUS_INSUFFICIENT_RESOURCES;
    placed->Start = start;
    placed->Context = context;
    placed->HasAffinity = affinity != nullptr;
    if (affinity)
        placed->Affinity = *affinity;
    placed->HasIdeal = ideal != nullptr;
    placed->Ideal = ideal ? (UCHAR)*ideal : 0;
    NTSTATUS status = PsCreateSystemThread(handle, access, attributes, process, client, placed_start, placed);
    if (!NT_SUCCESS(status))
        ExFreePool(placed);
    return status;
}

/* an apc routine of a 32 bit process is given as its negated address times four, which ntdll's wow64 side reads. */
NTSTATUS NTAPI PsWrapApcWow64Thread(PVOID *context, PVOID *routine)
{
    PEPROCESS process = PsGetCurrentProcess();
    USHORT machine = PsWow64GetProcessMachine(process);
    if (machine == IMAGE_FILE_MACHINE_I386_ || machine == IMAGE_FILE_MACHINE_ARMNT_)
        *routine = (PVOID)(-4 * (LONG_PTR)*routine);
    return STATUS_SUCCESS;
}

PVOID NTAPI PsGetProcessDxgProcess(PEPROCESS process)
{
    return process->DxgProcess;
}

void NTAPI PsSetProcessDxgProcess(PEPROCESS process, PVOID dxg)
{
    process->DxgProcess = dxg;
}

const GUID *PspGetSiloContainerId(PESILO silo);
PESILO NTAPI PsGetEffectiveServerSilo(PESILO silo);
PESILO NTAPI PsGetProcessServerSilo(PEPROCESS process);
NTSTATUS NTAPI PsChargeProcessPoolQuota(PEPROCESS process, POOL_TYPE type,
                                        ULONG_PTR amount);
void NTAPI PsReturnPoolQuota(PEPROCESS process, POOL_TYPE type,
                             ULONG_PTR amount);

#define PS_PROC_WAKE_COUNTER_OFFSET 0x5e0u
#define PS_PROC_FLAGS3_OFFSET 0x5fcu
#define PS_PROC_COMMIT_RELINQUISHED_BIT 8u
#define PS_THREAD_PRIORITY_REGION_OFFSET 0x5e0u
#define PS_THREAD_SAVED_IOPRIO_OFFSET 0x5e4u
#define PS_THREAD_IOPRIO_BOOSTED_OFFSET 0x5e5u
#define PS_IO_PRIORITY_NORMAL 2u

const GUID *NTAPI PsGetSiloContainerId(PVOID silo)
{
  return PspGetSiloContainerId((PESILO)silo);
}

PVOID NTAPI PsGetThreadServerSilo(PETHREAD thread)
{
  if (!thread)
    return nullptr;

  PESILO attached = thread->AttachedSilo;
  if (attached && attached != (PESILO)(ULONG_PTR)-3)
    return PsGetEffectiveServerSilo(attached);
  return PsGetProcessServerSilo((PEPROCESS)thread->Tcb.Process);
}

NTSTATUS NTAPI PsGetJobServerSilo(PVOID job, PVOID *silo)
{
  if (!silo)
    return STATUS_INVALID_PARAMETER;
  *silo = PsGetEffectiveServerSilo((PESILO)job);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsChargeProcessPagedPoolQuota(PEPROCESS process, SIZE_T amount)
{
  return PsChargeProcessPoolQuota(process, PagedPool, amount);
}

void NTAPI PsReturnProcessPagedPoolQuota(PEPROCESS process, SIZE_T amount)
{
  PsReturnPoolQuota(process, PagedPool, amount);
}

ULONG_PTR NTAPI PsChargeProcessWakeCounter(PEPROCESS process, ULONG flags,
                                           ULONG reason, PVOID context)
{
  (void)flags;
  (void)reason;
  (void)context;
  if (!process)
    return 0;

  volatile LONG *counter =
    (volatile LONG *)((UCHAR *)process + PS_PROC_WAKE_COUNTER_OFFSET);
  __atomic_add_fetch(counter, 1, __ATOMIC_ACQ_REL);
  return (ULONG_PTR)process;
}

void NTAPI PsReleaseProcessWakeCounter(ULONG_PTR wake_cookie, PVOID context)
{
  (void)context;
  PEPROCESS process = (PEPROCESS)(wake_cookie & ~(ULONG_PTR)7);
  if (!process)
    return;

  volatile LONG *counter =
    (volatile LONG *)((UCHAR *)process + PS_PROC_WAKE_COUNTER_OFFSET);
  LONG cur = __atomic_load_n(counter, __ATOMIC_RELAXED);
  while (cur > 0) {
    if (__atomic_compare_exchange_n(counter, &cur, cur - 1, TRUE,
                                    __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
      return;
  }
}

BOOLEAN NTAPI PsGetThreadHardErrorsAreDisabled(PETHREAD thread)
{
    return thread->HardErrorsAreDisabled;
}

void NTAPI PsSetThreadHardErrorsAreDisabled(PETHREAD thread, BOOLEAN disabled)
{
    thread->HardErrorsAreDisabled = disabled;
}

PVOID NTAPI PsGetProcessSecurityPort(PEPROCESS process)
{
    return process->SecurityPort;
}

BOOLEAN NTAPI PsIsProcessCommitRelinquished(PEPROCESS process)
{
  if (!process)
    return FALSE;

  const volatile ULONG *flags =
    (const volatile ULONG *)((const UCHAR *)process + PS_PROC_FLAGS3_OFFSET);
  return ((__atomic_load_n(flags, __ATOMIC_RELAXED) >>
           PS_PROC_COMMIT_RELINQUISHED_BIT) & 1u) != 0;
}

BOOLEAN NTAPI PsIsCurrentThreadPrefetching(void)
{
    return PsCurrentThread()->Prefetching;
}

BOOLEAN NTAPI PsSetCurrentThreadPrefetching(BOOLEAN prefetching)
{
    PETHREAD thread = PsCurrentThread();
    BOOLEAN was = thread->Prefetching;
    thread->Prefetching = prefetching != 0;
    return was;
}

BOOLEAN NTAPI SeCompareSigningLevels(UCHAR first, UCHAR second);

/*
 * whether the image of the process was signed at the level. windows checks the file again through code integrity
 * when the level its section got falls short; without code integrity it stays short.
 */
NTSTATUS NTAPI PsCheckProcessFileSigningLevel(PEPROCESS process, UCHAR level)
{
    return SeCompareSigningLevels(process->SectionSignatureLevel, level) ? STATUS_SUCCESS
                                                                         : (NTSTATUS)0xC0000428L; /* INVALID_IMAGE_HASH. */
}

/* property sets of threads and jobs: referenced objects kept under a key, one each. */
typedef struct PS_PROPERTY {
    struct PS_PROPERTY *Next;
    ULONG_PTR Key;
    PVOID Value;
} PS_PROPERTY;

#define PROPERTY_TAG KI_TAG('P', 's', 'p', 'P')

static KSPIN_LOCK g_property_lock;

/* a value of none removes the key; a key set already is a collision. */
NTSTATUS PspSetProperty(PVOID *set, ULONG_PTR key, PVOID value)
{
    KIRQL irql;
    if (!value) {
        KeAcquireSpinLock(&g_property_lock, &irql);
        PS_PROPERTY **at = (PS_PROPERTY **)set;
        while (*at && (*at)->Key != key)
            at = &(*at)->Next;
        PS_PROPERTY *gone = *at;
        if (gone)
            *at = gone->Next;
        KeReleaseSpinLock(&g_property_lock, irql);
        if (gone) {
            ObDereferenceObject(gone->Value);
            ExFreePoolWithTag(gone, PROPERTY_TAG);
        }
        return STATUS_SUCCESS;
    }
    PS_PROPERTY *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), PROPERTY_TAG);
    if (!p)
        return STATUS_NO_MEMORY;
    p->Key = key;
    p->Value = value;
    KeAcquireSpinLock(&g_property_lock, &irql);
    PS_PROPERTY *e = *set;
    while (e && e->Key != key)
        e = e->Next;
    if (!e) {
        ObReferenceObject(value);
        p->Next = *set;
        *set = p;
    }
    KeReleaseSpinLock(&g_property_lock, irql);
    if (e) {
        ExFreePoolWithTag(p, PROPERTY_TAG);
        return STATUS_OBJECT_NAME_COLLISION;
    }
    return STATUS_SUCCESS;
}

/* the value under the key, referenced for the caller. */
PVOID PspGetProperty(PVOID *set, ULONG_PTR key)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_property_lock, &irql);
    PS_PROPERTY *e = *set;
    while (e && e->Key != key)
        e = e->Next;
    PVOID value = e ? e->Value : nullptr;
    if (value)
        ObReferenceObject(value);
    KeReleaseSpinLock(&g_property_lock, irql);
    return value;
}

void PspDeleteProperties(PVOID *set)
{
    for (PS_PROPERTY *e = *set, *next; e; e = next) {
        next = e->Next;
        ObDereferenceObject(e->Value);
        ExFreePoolWithTag(e, PROPERTY_TAG);
    }
    *set = nullptr;
}

NTSTATUS NTAPI PsSetThreadProperty(PETHREAD thread, ULONG_PTR key, PVOID value)
{
    if (KeGetCurrentIrql() < DISPATCH_LEVEL && ObGetObjectType(thread) != PsThreadTypeObject)
        return STATUS_INVALID_PARAMETER;
    return PspSetProperty(&thread->Properties, key, value);
}

PVOID NTAPI PsGetJobProperty(PVOID job, ULONG_PTR key);
ULONG NTAPI SeTokenImpersonationLevel(PACCESS_TOKEN token);

/* the thread's own value, or without flag 1 the one of its process's job or a job above it. */
PVOID NTAPI PsGetThreadProperty(PETHREAD thread, ULONG_PTR key, ULONG flags)
{
    if (flags & ~1u)
        return nullptr;
    if (KeGetCurrentIrql() < DISPATCH_LEVEL && ObGetObjectType(thread) != PsThreadTypeObject)
        return nullptr;
    PVOID value = PspGetProperty(&thread->Properties, key);
    if (value || (flags & 1))
        return value;
    struct EJOB *job = CONTAINING_RECORD(thread->Tcb.Process, EPROCESS, Pcb)->Job;
    return job ? PsGetJobProperty(job, key) : nullptr;
}

USHORT NTAPI PsGetProcessMachine(PEPROCESS process)
{
    return process->Machine;
}

/* the container a thread works for; mime runs no containers, so it is none, of the host. */
NTSTATUS NTAPI PsGetEffectiveContainerId(ULONG kind, PETHREAD thread, PVOID id)
{
    if (kind >= 5)
        return STATUS_INVALID_PARAMETER_1;
    if (!thread)
        return STATUS_INVALID_PARAMETER_2;
    memset(id, 0, 20);
    return STATUS_SUCCESS;
}

/* the bytes a process sent and received, for its network counters, which mime does not keep. */
NTSTATUS NTAPI PsUpdateNetworkCounters(PEPROCESS process, PULONG64 counters, ULONG length)
{
    return length < 16 ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
}

/* a component the process turned off for itself; mime's processes turn none off. */
BOOLEAN NTAPI PsIsComponentEnabled(ULONG component)
{
    return TRUE;
}

/* a thread made to impersonate a token by handle, or to stop with none. */
NTSTATUS NTAPI PsAssignImpersonationToken(PETHREAD thread, HANDLE handle)
{
    if (!handle) {
        PsImpersonateClient(thread, nullptr, FALSE, FALSE, 2 /* SecurityImpersonation */);
        return STATUS_SUCCESS;
    }
    PVOID token;
    extern POBJECT_TYPE SeTokenObjectType;
    NTSTATUS status = ObReferenceObjectByHandle(handle, 0x0004 /* TOKEN_IMPERSONATE */, SeTokenObjectType, KeGetPreviousMode(),
                                                &token, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    if (SeTokenType(token) != 2 /* TokenImpersonation */)
        status = STATUS_BAD_TOKEN_TYPE;
    else
        status = PsImpersonateClient(thread, token, FALSE, FALSE, SeTokenImpersonationLevel(token));
    ObDereferenceObject(token);
    return status;
}

/*
 * the kernel's thread local storage: 239 slots a driver allocates, each with a routine that takes a thread's value
 * when the thread goes. a slot freed and allocated again starts empty in every thread, by its generation.
 */
#define TLS_SLOTS 0xF0
#define TLS_TAG KI_TAG('F', 'L', 'S', 'k')

typedef struct {
    PVOID Value;
    ULONG Generation;
} TLS_VALUE;

static struct {
    void(NTAPI *Cleanup)(PVOID value);
    ULONG Generation;
    BOOLEAN Used;
} g_tls[TLS_SLOTS];
static KSPIN_LOCK g_tls_lock;

NTSTATUS NTAPI PsTlsAlloc(void(NTAPI *cleanup)(PVOID value), ULONG flags, PULONG index)
{
    if (flags)
        return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&g_tls_lock, &irql);
    ULONG i = 1;
    while (i < TLS_SLOTS && g_tls[i].Used)
        i++;
    if (i < TLS_SLOTS) {
        g_tls[i].Used = TRUE;
        g_tls[i].Cleanup = cleanup;
        g_tls[i].Generation++;
    }
    KeReleaseSpinLock(&g_tls_lock, irql);
    if (i == TLS_SLOTS)
        return STATUS_NO_MEMORY;
    *index = i;
    return STATUS_SUCCESS;
}

void NTAPI PsTlsFree(ULONG index)
{
    if (index - 1 >= TLS_SLOTS - 1)
        KeBugCheckEx(0x139 /* KERNEL_SECURITY_CHECK_FAILURE */, 0x46, index, 0, 0);
    KIRQL irql;
    KeAcquireSpinLock(&g_tls_lock, &irql);
    g_tls[index].Used = FALSE;
    g_tls[index].Cleanup = nullptr;
    g_tls[index].Generation++;
    KeReleaseSpinLock(&g_tls_lock, irql);
}

NTSTATUS NTAPI PsTlsGetValue(ULONG index, PVOID *value)
{
    PETHREAD thread = PsCurrentThread();
    if (thread->Tcb.Terminating)
        return STATUS_THREAD_IS_TERMINATING;
    if (index - 1 >= TLS_SLOTS - 1)
        return STATUS_INVALID_PARAMETER;
    TLS_VALUE *slots = thread->TlsSlots;
    *value = slots && slots[index].Generation == g_tls[index].Generation ? slots[index].Value : nullptr;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsTlsSetValue(ULONG index, PVOID value)
{
    PETHREAD thread = PsCurrentThread();
    if (thread->Tcb.Terminating)
        return STATUS_THREAD_IS_TERMINATING;
    if (index - 1 >= TLS_SLOTS - 1)
        return STATUS_INVALID_PARAMETER;
    TLS_VALUE *slots = thread->TlsSlots;
    if (!slots) {
        slots = ExAllocatePool2(POOL_FLAG_PAGED, TLS_SLOTS * sizeof(TLS_VALUE), TLS_TAG);
        if (!slots)
            return STATUS_NO_MEMORY;
        thread->TlsSlots = slots;
    }
    slots[index].Value = value;
    slots[index].Generation = g_tls[index].Generation;
    return STATUS_SUCCESS;
}

/* the values a going thread leaves, each to the routine of its slot. */
void PspTlsRundown(PETHREAD thread)
{
    TLS_VALUE *slots = thread->TlsSlots;
    if (!slots)
        return;
    for (ULONG i = 1; i < TLS_SLOTS; i++) {
        if (!slots[i].Value || slots[i].Generation != g_tls[i].Generation || !g_tls[i].Used)
            continue;
        void(NTAPI *cleanup)(PVOID) = g_tls[i].Cleanup;
        if (cleanup)
            cleanup(slots[i].Value);
    }
    ExFreePoolWithTag(slots, TLS_TAG);
    thread->TlsSlots = nullptr;
}

void NTAPI PsEnterPriorityRegion(void)
{
  PETHREAD thread = PsCurrentThread();
  if (!thread)
    return;

  volatile LONG *depth =
    (volatile LONG *)((UCHAR *)thread + PS_THREAD_PRIORITY_REGION_OFFSET);
  LONG prev = __atomic_fetch_add(depth, 1, __ATOMIC_ACQ_REL);
  if (prev == 0 && thread->IoPriority < PS_IO_PRIORITY_NORMAL) {
    ((UCHAR *)thread)[PS_THREAD_SAVED_IOPRIO_OFFSET] = thread->IoPriority;
    ((UCHAR *)thread)[PS_THREAD_IOPRIO_BOOSTED_OFFSET] = 1;
    thread->IoPriority = PS_IO_PRIORITY_NORMAL;
  }
}

void NTAPI PsLeavePriorityRegion(void)
{
  PETHREAD thread = PsCurrentThread();
  if (!thread)
    return;

  volatile LONG *depth =
    (volatile LONG *)((UCHAR *)thread + PS_THREAD_PRIORITY_REGION_OFFSET);
  LONG cur = __atomic_load_n(depth, __ATOMIC_ACQUIRE);
  if (cur <= 0)
    return;

  LONG next = __atomic_sub_fetch(depth, 1, __ATOMIC_ACQ_REL);
  if (next == 0 && ((UCHAR *)thread)[PS_THREAD_IOPRIO_BOOSTED_OFFSET]) {
    thread->IoPriority = ((UCHAR *)thread)[PS_THREAD_SAVED_IOPRIO_OFFSET];
    ((UCHAR *)thread)[PS_THREAD_IOPRIO_BOOSTED_OFFSET] = 0;
  }
}

typedef struct _TTM_STATE {
  KSPIN_LOCK Lock;
  ULONG64 InputCount;
  ULONG64 LastInputTime;
  ULONG LastInputToken;
  ULONG LastInputType;
  PVOID LastInputDevice;
  ULONG64 DepartureCount;
  PVOID LastDepartedDevice;
} TTM_STATE;

static TTM_STATE g_ttm;

NTSTATUS NTAPI TtmNotifyDeviceArrival(ULONG token, PVOID device, PVOID info,
                                      ULONG flags, PVOID extra)
{
  (void)token;
  (void)device;
  (void)flags;
  (void)extra;
  if (!info || !*(PVOID *)info)
    return STATUS_INVALID_PARAMETER;
  return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI TtmNotifyDeviceDeparture(ULONG token, PVOID device)
{
  if (!token && !device)
    return STATUS_INVALID_PARAMETER;

  KIRQL irql;
  KeAcquireSpinLock(&g_ttm.Lock, &irql);
  g_ttm.DepartureCount++;
  g_ttm.LastDepartedDevice = device;
  if (device && g_ttm.LastInputDevice == device) {
    g_ttm.LastInputDevice = nullptr;
    g_ttm.LastInputToken = 0;
  }
  KeReleaseSpinLock(&g_ttm.Lock, irql);
  return STATUS_SUCCESS;
}

void NTAPI TtmNotifyDeviceInput(ULONG token, PVOID device, ULONG input_type)
{
  ULONGLONG now = KeQueryInterruptTime();
  KIRQL irql;
  KeAcquireSpinLock(&g_ttm.Lock, &irql);
  if (!device || device != g_ttm.LastDepartedDevice) {
    g_ttm.InputCount++;
    if (now >= g_ttm.LastInputTime)
      g_ttm.LastInputTime = now;
    g_ttm.LastInputToken = token;
    g_ttm.LastInputType = input_type;
    g_ttm.LastInputDevice = device;
  }
  KeReleaseSpinLock(&g_ttm.Lock, irql);
}

NTSTATUS NTAPI PsAdjustWin32kPriorityFloor(PEPROCESS process, ULONG floor)
{
  (void)floor;
  if (!process)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

void NTAPI PsReferenceKernelStack(PETHREAD thread)
{
  if (thread)
    ObReferenceObject(thread);
}

void NTAPI PsDereferenceKernelStack(PETHREAD thread)
{
  if (thread)
    ObDereferenceObject(thread);
}

PVOID NTAPI PsGetCurrentThreadWin32ThreadAndEnterCriticalRegion(
    PHANDLE process_id)
{
  KeEnterCriticalRegion();
  PETHREAD thread = PsCurrentThread();
  if (process_id)
    *process_id = thread->Cid.UniqueProcess;
  return thread->Tcb.Win32Thread;
}

ULONG PspGetJobUiRestrictions(PVOID job);

ULONG NTAPI PsGetJobUIRestrictionsClass(PVOID job)
{
  return PspGetJobUiRestrictions(job);
}

BOOLEAN NTAPI PsGetProcessCommonJob(PEPROCESS proc1, PEPROCESS proc2)
{
  if (!proc1 || !proc2)
    return FALSE;
  return proc1->Job && proc1->Job == proc2->Job;
}

ULONG NTAPI PsGetThreadFreezeCount(PETHREAD thread)
{
  if (!thread)
    return 0;
  return thread->Tcb.SuspendCount;
}

ULONG NTAPI PsGetWin32KFilterSet(void)
{
  PEPROCESS process = PsCurrentProcess();
  if (!process)
    return 0;

  ULONG set = process->Win32kFilter[1];
  if (set)
    return set;
  return process->MitigationPolicy[MIME_POLICY_SYSTEM_CALL_FILTER] & 0xFu;
}

BOOLEAN NTAPI PsIsWin32KFilterAuditEnabledForProcess(PEPROCESS process)
{
  if (!process)
    return FALSE;
  return (process->Win32kFilter[0] & 2u) != 0;
}

BOOLEAN NTAPI PsIsWin32KFilterAuditEnabled(void)
{
  return PsIsWin32KFilterAuditEnabledForProcess(PsCurrentProcess());
}

BOOLEAN NTAPI PsIsWin32KFilterEnabledForProcess(PEPROCESS process)
{
  if (!process)
    return FALSE;
  ULONG pol = process->MitigationPolicy[MIME_POLICY_SYSTEM_CALL_FILTER];
  return (process->Win32kFilter[0] & 1u) != 0 || (pol & 0xFu) != 0;
}

BOOLEAN NTAPI PsIsWin32KFilterEnabled(void)
{
  return PsIsWin32KFilterEnabledForProcess(PsCurrentProcess());
}

PVOID NTAPI PsQueryCurrentApiSetSchema(void)
{
  PEPROCESS process = PsCurrentProcess();
  return (process && process->Peb) ? process->Peb->ApiSetMap : nullptr;
}

NTSTATUS NTAPI PsSetProcessFaultInformation(PEPROCESS process, PULONG flags)
{
  if (!process || !flags)
    return STATUS_INVALID_PARAMETER;
  process->DefaultHardErrorMode = *flags;
  return STATUS_SUCCESS;
}

void NTAPI PsSetProcessPriorityClass(PEPROCESS process, UCHAR priority_class)
{
  if (process)
    PspSetPriorityClass(process, priority_class);
}

void NTAPI PsSetProcessPriorityByClass(PEPROCESS process, ULONG mode)
{
  (void)mode;
  if (process)
    PspSetPriorityClass(process, process->PriorityClass);
}

NTSTATUS NTAPI PsSetProcessesWindowState(ULONG count, PEPROCESS *processes,
                                         ULONG state)
{
  (void)state;
  if (count && !processes)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

#define STATUS_NO_CHANGE_ ((NTSTATUS)0x80000032L)
#define STATUS_TOO_LATE_ ((NTSTATUS)0xC0000189L)
#define STATUS_REVISION_MISMATCH_ ((NTSTATUS)0xC0000059L)
#define PS_AFFINITY_TOKEN_TAG KI_TAG('P', 's', 'a', 't')
#define PS_AVAIL_CPU_TAG KI_TAG('K', 'i', 'A', 'v')
#define PS_SYSCALL_PROV_TAG KI_TAG('P', 's', 'S', 'c')

USHORT NTAPI KeQueryActiveGroupCount(void);
ULONG NTAPI KeQueryActiveProcessorAffinity2(PKAFFINITY_EX affinity);
void NTAPI KeInitializeAffinityEx2(PKAFFINITY_EX affinity, USHORT size);
void NTAPI KeRevertToUserGroupAffinityThread(PGROUP_AFFINITY previous);
KAFFINITY NTAPI KeQueryActiveProcessors(void);
NTKERNELAPI void NTAPI ExQueueWorkItem(PVOID item, ULONG type);

typedef struct _PS_AFFINITY_TOKEN {
  GROUP_AFFINITY SavedAffinity;
  BOOLEAN Active;
  UCHAR Reserved[7];
  PKAFFINITY_EX Affinity;
  KAFFINITY_EX InlineAffinity;
} PS_AFFINITY_TOKEN;

NTSTATUS NTAPI PsAllocateAffinityToken(PVOID *token_out)
{
  if (!token_out)
    return STATUS_INVALID_PARAMETER;

  *token_out = nullptr;
  USHORT groups = KeQueryActiveGroupCount();
  if (!groups)
    groups = 1;

  SIZE_T size = offsetof(PS_AFFINITY_TOKEN, InlineAffinity.Bitmap) +
                (SIZE_T)groups * sizeof(KAFFINITY);
  PS_AFFINITY_TOKEN *tok = ExAllocatePool2(POOL_FLAG_NON_PAGED, size,
                                           PS_AFFINITY_TOKEN_TAG);
  if (!tok)
    return STATUS_INSUFFICIENT_RESOURCES;

  tok->Affinity = &tok->InlineAffinity;
  KeInitializeAffinityEx2(tok->Affinity, groups);
  *token_out = tok;
  return STATUS_SUCCESS;
}

void NTAPI PsFreeAffinityToken(PVOID token)
{
  if (token)
    ExFreePoolWithTag(token, PS_AFFINITY_TOKEN_TAG);
}

static volatile ULONG64 g_avail_cpus_seq = 1;

NTSTATUS NTAPI PsQueryProcessAvailableCpus(PEPROCESS process,
                                           PKAFFINITY_EX affinity,
                                           PULONG64 observed_seq,
                                           PULONG64 returned_seq)
{
  if (!process || !affinity || !returned_seq)
    return STATUS_INVALID_PARAMETER;

  USHORT groups = KeQueryActiveGroupCount();
  if (affinity->Size < groups)
    return STATUS_BUFFER_TOO_SMALL;

  ULONG64 seq = __atomic_load_n(&g_avail_cpus_seq, __ATOMIC_ACQUIRE);
  if (observed_seq && *observed_seq == seq) {
    *returned_seq = seq;
    return STATUS_NO_CHANGE_;
  }

  KeQueryActiveProcessorAffinity2(affinity);
  *returned_seq = seq;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsQueryProcessAvailableCpusCount(PEPROCESS process,
                                                PULONG count,
                                                PULONG64 returned_seq)
{
  if (!process || !count || !returned_seq)
    return STATUS_INVALID_PARAMETER;

  *count = KeNumberProcessors;
  *returned_seq = __atomic_load_n(&g_avail_cpus_seq, __ATOMIC_ACQUIRE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsQuerySystemAvailableCpus(PKAFFINITY_EX affinity,
                                          PULONG64 observed_seq,
                                          PULONG64 returned_seq)
{
  if (!affinity || !returned_seq)
    return STATUS_INVALID_PARAMETER;

  USHORT groups = KeQueryActiveGroupCount();
  if (affinity->Size < groups)
    return STATUS_BUFFER_TOO_SMALL;

  ULONG64 seq = __atomic_load_n(&g_avail_cpus_seq, __ATOMIC_ACQUIRE);
  if (observed_seq && *observed_seq == seq) {
    *returned_seq = seq;
    return STATUS_NO_CHANGE_;
  }

  KeQueryActiveProcessorAffinity2(affinity);
  *returned_seq = seq;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsQuerySystemAvailableCpusCount(PULONG count,
                                               PULONG64 returned_seq)
{
  if (!count || !returned_seq)
    return STATUS_INVALID_PARAMETER;

  *count = KeNumberProcessors;
  *returned_seq = __atomic_load_n(&g_avail_cpus_seq, __ATOMIC_ACQUIRE);
  return STATUS_SUCCESS;
}

typedef void(NTAPI *PS_AVAIL_CPUS_CALLBACK)(PVOID context);

typedef struct _PS_AVAIL_CPUS_NOTIFY {
  LIST_ENTRY Links;
  PEPROCESS Process;
  PS_AVAIL_CPUS_CALLBACK Routine;
  PVOID Context;
  struct {
    LIST_ENTRY List;
    void(NTAPI *WorkerRoutine)(PVOID parameter);
    PVOID Parameter;
  } WorkItem;
  volatile LONG Pending;
} PS_AVAIL_CPUS_NOTIFY;

static EX_PUSH_LOCK g_avail_cpus_lock;
static LIST_ENTRY g_avail_cpus_list = {&g_avail_cpus_list, &g_avail_cpus_list};

static void NTAPI avail_cpus_worker(PVOID parameter)
{
  PS_AVAIL_CPUS_NOTIFY *entry = parameter;
  entry->Routine(entry->Context);
  __atomic_store_n(&entry->Pending, 0, __ATOMIC_RELEASE);
}

static NTSTATUS register_avail_cpus_notify(PEPROCESS process, PVOID routine,
                                           PVOID context,
                                           PULONG64 observed_seq,
                                           PVOID *reg_handle)
{
  if (!routine || !reg_handle)
    return STATUS_INVALID_PARAMETER;

  *reg_handle = nullptr;
  PS_AVAIL_CPUS_NOTIFY *entry = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                sizeof(*entry),
                                                PS_AVAIL_CPU_TAG);
  if (!entry)
    return STATUS_INSUFFICIENT_RESOURCES;

  entry->Process = process;
  entry->Routine = (PS_AVAIL_CPUS_CALLBACK)routine;
  entry->Context = context;
  if (process)
    ObReferenceObject(process);

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_avail_cpus_lock);
  InsertTailList(&g_avail_cpus_list, &entry->Links);
  ExfReleasePushLockExclusive(&g_avail_cpus_lock);
  KeLeaveCriticalRegion();

  ULONG64 seq = __atomic_load_n(&g_avail_cpus_seq, __ATOMIC_ACQUIRE);
  if (observed_seq && *observed_seq != seq) {
    entry->Pending = 1;
    entry->WorkItem.WorkerRoutine = avail_cpus_worker;
    entry->WorkItem.Parameter = entry;
    ExQueueWorkItem(&entry->WorkItem, 1);
  }

  *reg_handle = entry;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsRegisterProcessAvailableCpusChangeNotification(
  PEPROCESS process, PVOID routine, PVOID context, PULONG64 observed_seq,
  PVOID *reg_handle)
{
  if (!process)
    return STATUS_INVALID_PARAMETER;

  return register_avail_cpus_notify(process, routine, context, observed_seq,
                                    reg_handle);
}

NTSTATUS NTAPI PsRegisterSystemAvailableCpusChangeNotification(
  PVOID routine, PVOID context, PULONG64 observed_seq, PVOID *reg_handle)
{
  return register_avail_cpus_notify(nullptr, routine, context, observed_seq,
                                    reg_handle);
}

void NTAPI PsUnregisterAvailableCpusChangeNotification(PVOID reg_handle)
{
  PS_AVAIL_CPUS_NOTIFY *entry = reg_handle;
  if (!entry)
    return;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_avail_cpus_lock);
  RemoveEntryList(&entry->Links);
  ExfReleasePushLockExclusive(&g_avail_cpus_lock);
  KeLeaveCriticalRegion();

  while (__atomic_load_n(&entry->Pending, __ATOMIC_ACQUIRE)) {
    LARGE_INTEGER delay = {.QuadPart = -10000};
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
  }

  if (entry->Process)
    ObDereferenceObject(entry->Process);

  ExFreePoolWithTag(entry, PS_AVAIL_CPU_TAG);
}

NTSTATUS NTAPI PsSetSystemMultipleGroupAffinityThread(
  PGROUP_AFFINITY group_affinities, USHORT group_count, PVOID affinity_token)
{
  if (KeGetCurrentIrql() > DISPATCH_LEVEL)
    return STATUS_INVALID_PARAMETER;

  USHORT max_groups = KeQueryActiveGroupCount();
  if (!group_affinities || !group_count || group_count > max_groups ||
      !affinity_token)
    return STATUS_INVALID_PARAMETER;

  KAFFINITY active = KeQueryActiveProcessors();
  GROUP_AFFINITY selected = {};
  BOOLEAN found = FALSE;

  for (USHORT i = 0; i < group_count; i++) {
    if (group_affinities[i].Group == 0 && (group_affinities[i].Mask & active)) {
      selected.Group = 0;
      selected.Mask |= group_affinities[i].Mask & active;
      found = TRUE;
    }
  }

  if (!found)
    return STATUS_INVALID_PARAMETER;

  PS_AFFINITY_TOKEN *tok = affinity_token;
  if (tok->Affinity && tok->Affinity->Size >= 1) {
    tok->Affinity->Count = 1;
    tok->Affinity->Bitmap[0] = selected.Mask;
  }

  KeSetSystemGroupAffinityThread(&selected, &tok->SavedAffinity);
  tok->Active = TRUE;
  return STATUS_SUCCESS;
}

void NTAPI PsRevertToUserMultipleGroupAffinityThread(PVOID affinity_token)
{
  PS_AFFINITY_TOKEN *tok = affinity_token;
  if (!tok || !tok->Active)
    return;

  tok->Active = FALSE;
  KeRevertToUserGroupAffinityThread(&tok->SavedAffinity);
}

static EX_PUSH_LOCK g_alt_syscall_lock;
static PVOID g_alt_syscall_handlers[2];

NTSTATUS NTAPI PsRegisterAltSystemCallHandler(PVOID handler, ULONG index)
{
  if (!handler || index >= RTL_NUMBER_OF(g_alt_syscall_handlers))
    return STATUS_INVALID_PARAMETER;

  if (index == 0)
    KeBugCheckEx(0x1E0u, 3, 0, 0, 0);

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_alt_syscall_lock);
  NTSTATUS status = STATUS_SUCCESS;
  if (g_alt_syscall_handlers[index])
    status = STATUS_OBJECT_NAME_COLLISION;
  else
    __atomic_store_n(&g_alt_syscall_handlers[index], handler, __ATOMIC_RELEASE);
  ExfReleasePushLockExclusive(&g_alt_syscall_lock);
  KeLeaveCriticalRegion();
  return status;
}

static volatile LONG g_pico_registered;
static PVOID g_pico_provider_copy;

NTSTATUS NTAPI PsRegisterPicoProvider(PVOID routines, PVOID kernel_routines)
{
  if (!routines || !kernel_routines)
    return STATUS_INVALID_PARAMETER;

  if (*(const SIZE_T *)routines != 0x58u ||
      *(const SIZE_T *)kernel_routines != 0x60u)
    return STATUS_INFO_LENGTH_MISMATCH;

  const ULONG *words = (const ULONG *)routines;
  if ((words[18] & 0xFFE00000u) || (words[19] & 0xFFE00000u))
    return STATUS_INVALID_PARAMETER;

  LONG expected = 0;
  if (!__atomic_compare_exchange_n(&g_pico_registered, &expected, 1, FALSE,
                                   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return STATUS_TOO_LATE_;

  PVOID copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x58u, PS_SYSCALL_PROV_TAG);
  if (!copy) {
    __atomic_store_n(&g_pico_registered, 0, __ATOMIC_RELEASE);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memcpy(copy, routines, 0x58u);
  __atomic_store_n(&g_pico_provider_copy, copy, __ATOMIC_RELEASE);

  SIZE_T ksize = *(const SIZE_T *)kernel_routines;
  memset((PUCHAR)kernel_routines + sizeof(SIZE_T), 0, ksize - sizeof(SIZE_T));
  return STATUS_SUCCESS;
}

typedef struct _PS_SYSCALL_PROVIDER_REG {
  UCHAR Version;
  UCHAR Reserved[3];
  GUID ProviderId;
  ULONG Reserved2;
  PVOID DispatchContext;
} PS_SYSCALL_PROVIDER_REG;

typedef struct _PS_SYSCALL_PROVIDER_PROC {
  LIST_ENTRY Links;
  HANDLE ProcessId;
} PS_SYSCALL_PROVIDER_PROC;

typedef struct _PS_SYSCALL_PROVIDER {
  LIST_ENTRY Links;
  GUID ProviderId;
  PDRIVER_OBJECT DriverObject;
  PVOID DispatchContext;
  volatile LONG References;
  EX_PUSH_LOCK ProcessLock;
  LIST_ENTRY Processes;
} PS_SYSCALL_PROVIDER;

static EX_PUSH_LOCK g_syscall_prov_lock;
static LIST_ENTRY g_syscall_providers = {
  &g_syscall_providers, &g_syscall_providers
};

NTSTATUS NTAPI PsRegisterSyscallProvider(PDRIVER_OBJECT driver, PVOID reg_info,
                                         PVOID *provider_out)
{
  if (!driver || !reg_info || !provider_out)
    return STATUS_INVALID_PARAMETER;

  *provider_out = nullptr;
  const PS_SYSCALL_PROVIDER_REG *reg = reg_info;
  if (reg->Version != 1)
    return STATUS_REVISION_MISMATCH_;

  PS_SYSCALL_PROVIDER *prov = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                              sizeof(*prov),
                                              PS_SYSCALL_PROV_TAG);
  if (!prov)
    return STATUS_INSUFFICIENT_RESOURCES;

  prov->ProviderId = reg->ProviderId;
  prov->DriverObject = driver;
  prov->DispatchContext = reg->DispatchContext;
  prov->References = 1;
  InitializeListHead(&prov->Processes);
  ObReferenceObject(driver);

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_syscall_prov_lock);
  InsertTailList(&g_syscall_providers, &prov->Links);
  ExfReleasePushLockExclusive(&g_syscall_prov_lock);
  KeLeaveCriticalRegion();

  *provider_out = prov;
  return STATUS_SUCCESS;
}

void NTAPI PsUnregisterSyscallProvider(PVOID provider)
{
  PS_SYSCALL_PROVIDER *prov = provider;
  if (!prov)
    return;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_syscall_prov_lock);
  RemoveEntryList(&prov->Links);
  ExfReleasePushLockExclusive(&g_syscall_prov_lock);

  ExfAcquirePushLockExclusive(&prov->ProcessLock);
  while (!IsListEmpty(&prov->Processes)) {
    PLIST_ENTRY link = RemoveHeadList(&prov->Processes);
    PS_SYSCALL_PROVIDER_PROC *p =
      CONTAINING_RECORD(link, PS_SYSCALL_PROVIDER_PROC, Links);
    ExFreePoolWithTag(p, PS_SYSCALL_PROV_TAG);
  }
  ExfReleasePushLockExclusive(&prov->ProcessLock);
  KeLeaveCriticalRegion();

  if (prov->DriverObject)
    ObDereferenceObject(prov->DriverObject);

  ExFreePoolWithTag(prov, PS_SYSCALL_PROV_TAG);
}

NTSTATUS NTAPI PsQuerySyscallProviderInformation(PVOID provider,
                                                 ULONG info_class,
                                                 PVOID buffer,
                                                 SIZE_T buffer_len,
                                                 PSIZE_T return_len)
{
  if (info_class != 0)
    return STATUS_INVALID_INFO_CLASS;

  PS_SYSCALL_PROVIDER *prov = provider;
  if (!prov)
    return STATUS_INVALID_PARAMETER;

  SIZE_T capacity = buffer ? (buffer_len / sizeof(HANDLE)) : 0;
  HANDLE *out = (HANDLE *)buffer;
  SIZE_T count = 0;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&prov->ProcessLock);
  for (PLIST_ENTRY l = prov->Processes.Flink; l != &prov->Processes;
       l = l->Flink) {
    PS_SYSCALL_PROVIDER_PROC *p =
      CONTAINING_RECORD(l, PS_SYSCALL_PROVIDER_PROC, Links);
    if (count < capacity)
      out[count] = p->ProcessId;
    count++;
  }
  ExfReleasePushLockShared(&prov->ProcessLock);
  KeLeaveCriticalRegion();

  if (return_len)
    *return_len = count * sizeof(HANDLE);

  return count > capacity ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}
