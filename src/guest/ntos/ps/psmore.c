#include "../ntos.h"
#include <mime/ntse.h>

/* thread creation, notifications and process queries of the process manager that drivers call. */
#define STATUS_ACCESS_DENIED_ ((NTSTATUS)0xC0000022L)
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

/* the non-system kind is told of threads of user processes only, which mime's notification makes no difference of. */
NTSTATUS NTAPI PsSetCreateThreadNotifyRoutineEx(ULONG type, PVOID routine)
{
    if (type > 1)
        return STATUS_INVALID_PARAMETER;
    if (!MmIsAddressValid(routine))
        return STATUS_ACCESS_DENIED_;
    return PsSetCreateThreadNotifyRoutine((PCREATE_THREAD_NOTIFY_ROUTINE)routine);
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

/* the container id of a server silo; mime runs everything in the host, which has none. */
const GUID *NTAPI PsGetSiloContainerId(PVOID silo)
{
    return nullptr;
}

PVOID NTAPI PsGetThreadServerSilo(PETHREAD thread)
{
    return nullptr;
}

NTSTATUS NTAPI PsGetJobServerSilo(PVOID job, PVOID *silo)
{
    *silo = nullptr;
    return STATUS_SUCCESS;
}

/* paged pool a driver charges to a process: accepted, as the nonpaged charges are, with no quota block to keep. */
NTSTATUS NTAPI PsChargeProcessPagedPoolQuota(PEPROCESS process, SIZE_T amount)
{
    return STATUS_SUCCESS;
}

void NTAPI PsReturnProcessPagedPoolQuota(PEPROCESS process, SIZE_T amount)
{
}

/* wake counters keep a suspended modern app awake; mime suspends no process on its own, so nothing is counted. */
void NTAPI PsChargeProcessWakeCounter(PEPROCESS process)
{
}

void NTAPI PsReleaseProcessWakeCounter(PEPROCESS process)
{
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

/* a process gives its commit back when it is frozen in the background; mime freezes none. */
BOOLEAN NTAPI PsIsProcessCommitRelinquished(PEPROCESS process)
{
    return FALSE;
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

/* a region in which the thread's i/o keeps at least normal priority; mime's i/o runs unprioritized. */
void NTAPI PsEnterPriorityRegion(void)
{
}

void NTAPI PsLeavePriorityRegion(void)
{
}

/*
 * the terminal topology manager of the display stack tracks which session's console a display belongs to; mime's
 * displays are the host's, outside any of its sessions, so none arrives or departs.
 */
NTSTATUS NTAPI TtmNotifyDeviceArrival(ULONG token, PVOID device, PVOID info, ULONG flags, PVOID extra)
{
    if (!info || !*(PVOID *)info)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI TtmNotifyDeviceDeparture(ULONG token, PVOID device)
{
    return STATUS_SUCCESS;
}
