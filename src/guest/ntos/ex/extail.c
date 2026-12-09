#include "../ntos.h"

/*
 * the small executive services drivers import: auto expanding push locks, the shim and errata engines mime has no
 * database for, and the authentication package calls of the local security authority, which no extension serves.
 */
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define STATUS_NOT_IMPLEMENTED_ ((NTSTATUS)0xC0000002L)
#define EM_RULE_STATE_UNDETERMINED 1

/* EX_PUSH_LOCK_AUTO_EXPAND: a push lock that windows spreads over processors under contention; one lock here. */
typedef struct {
    EX_PUSH_LOCK LocalLock;
    ULONG State;
    ULONG Stats;
} AUTO_EXPAND_PUSH_LOCK;

void NTAPI ExInitializeAutoExpandPushLock(AUTO_EXPAND_PUSH_LOCK *lock, ULONG flags)
{
    lock->Stats = 0;
    lock->State = (flags & 1) ? 0 : 4;
    lock->LocalLock.Value = 0;
}

void NTAPI ExCleanupAutoExpandPushLock(AUTO_EXPAND_PUSH_LOCK *lock)
{
}

void NTAPI ExAcquireAutoExpandPushLockExclusive(AUTO_EXPAND_PUSH_LOCK *lock, ULONG flags)
{
    ExfAcquirePushLockExclusive(&lock->LocalLock);
}

void NTAPI ExReleaseAutoExpandPushLockExclusive(AUTO_EXPAND_PUSH_LOCK *lock, ULONG flags)
{
    ExfReleasePushLockExclusive(&lock->LocalLock);
}

PVOID NTAPI ExAcquireAutoExpandPushLockShared(AUTO_EXPAND_PUSH_LOCK *lock, ULONG flags)
{
    ExfAcquirePushLockShared(&lock->LocalLock);
    return &lock->LocalLock;
}

void NTAPI ExReleaseAutoExpandPushLockShared(PEX_PUSH_LOCK slot, ULONG flags)
{
    ExfReleasePushLockShared(slot);
}

/* the file system run time library's names for a lock of pool, allocated and freed whole. */
AUTO_EXPAND_PUSH_LOCK *NTAPI FsRtlAllocateAePushLock(POOL_TYPE type, ULONG tag)
{
    AUTO_EXPAND_PUSH_LOCK *lock = ExAllocatePoolWithTag(type, sizeof(*lock), tag);
    if (lock)
        ExInitializeAutoExpandPushLock(lock, type & 1 ? 0 : 1);
    return lock;
}

void NTAPI FsRtlFreeAePushLock(AUTO_EXPAND_PUSH_LOCK *lock)
{
    ExCleanupAutoExpandPushLock(lock);
    ExFreePoolWithTag(lock, 0);
}

/* the kernel shim engine holds no device entries, so a device has no flags of it. */
NTSTATUS NTAPI KseQueryDeviceFlags(PCWSTR bus, PCWSTR device, PULONG64 flags)
{
    return STATUS_NOT_FOUND_;
}

/* the errata manager holds no rules, so a rule's state is undetermined. */
NTSTATUS NTAPI EmClientQueryRuleState(const GUID *rule, PULONG state)
{
    if (!rule || !state)
        return STATUS_SUCCESS;
    *state = EM_RULE_STATE_UNDETERMINED;
    return STATUS_NOT_FOUND_;
}

NTSTATUS NTAPI LsaFreeReturnBuffer(PVOID buffer)
{
    return STATUS_NOT_IMPLEMENTED_;
}

NTSTATUS NTAPI LsaRegisterLogonProcess(PVOID name, PHANDLE handle, PULONG mode)
{
    return STATUS_NOT_IMPLEMENTED_;
}

NTSTATUS NTAPI LsaDeregisterLogonProcess(HANDLE handle)
{
    return STATUS_NOT_IMPLEMENTED_;
}

NTSTATUS NTAPI LsaLookupAuthenticationPackage(HANDLE handle, PVOID name, PULONG package)
{
    return STATUS_NOT_IMPLEMENTED_;
}

NTSTATUS NTAPI LsaCallAuthenticationPackage(HANDLE handle, ULONG package, PVOID buffer, ULONG length, PVOID *ret,
                                            PULONG ret_length, PNTSTATUS protocol)
{
    return STATUS_NOT_IMPLEMENTED_;
}

NTSTATUS NTAPI LsaLogonUser(HANDLE handle, PVOID origin, ULONG type, ULONG package, PVOID info, ULONG length,
                             PVOID groups, PVOID source, PVOID *profile, PULONG profile_length, PLUID logon_id,
                             PHANDLE token, PVOID quotas, PNTSTATUS sub_status)
{
    return STATUS_NOT_IMPLEMENTED_;
}

/* the coverage points of a driver go to telemetry, which mime does not collect; a point counted past its range is refused. */
NTSTATUS NTAPI EtwTelemetryCoverageReport(PVOID point)
{
    if (((PULONG)point)[3] >= 0xFFFFFF00)
        return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

/*
 * a provider of errata rules registers the callbacks that evaluate its rules. the manager holds no rule database here,
 * so a provider is kept until it goes and a client's rule is never found.
 */
typedef struct {
    PVOID Object;
} EM_PROVIDER;

NTSTATUS NTAPI EmProviderRegister(PVOID driver, PVOID entries, ULONG entry_count, PVOID callbacks,
                                  ULONG callback_count, PVOID *handle)
{
    if (!driver)
        return STATUS_INVALID_PARAMETER;
    EM_PROVIDER *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), KI_TAG('E', 'M', 'p', 'r'));
    if (!p)
        return STATUS_INSUFFICIENT_RESOURCES;
    p->Object = driver;
    ObReferenceObject(driver);
    *handle = p;
    return STATUS_SUCCESS;
}

void NTAPI EmProviderDeregister(PVOID handle)
{
    EM_PROVIDER *p = handle;
    if (!p)
        return;
    ObDereferenceObject(p->Object);
    ExFreePool(p);
}

NTSTATUS NTAPI EmClientRuleEvaluate(const GUID *rule, PVOID entries, ULONG count, PULONG state)
{
    if (!rule || !entries || !state || !count)
        return STATUS_INVALID_PARAMETER;
    *state = EM_RULE_STATE_UNDETERMINED;
    return STATUS_NOT_FOUND_;
}

BOOLEAN NTAPI ExTryAcquirePushLockExclusiveEx(PEX_PUSH_LOCK lock, ULONG flags);
BOOLEAN NTAPI ExTryAcquirePushLockSharedEx(PEX_PUSH_LOCK lock, ULONG flags);

/* one lock rather than one per processor, so a try takes it or not at once. */
BOOLEAN NTAPI ExTryAcquireAutoExpandPushLockExclusive(AUTO_EXPAND_PUSH_LOCK *lock, ULONG flags)
{
    if (flags & ~7u)
        KeBugCheckEx(0x152, flags, (ULONG_PTR)lock, 0, 0);
    return ExTryAcquirePushLockExclusiveEx(&lock->LocalLock, flags);
}

PVOID NTAPI ExTryAcquireAutoExpandPushLockShared(AUTO_EXPAND_PUSH_LOCK *lock, ULONG flags)
{
    if (flags & ~7u)
        KeBugCheckEx(0x152, flags, (ULONG_PTR)lock, 0, 0);
    return ExTryAcquirePushLockSharedEx(&lock->LocalLock, flags) ? &lock->LocalLock : nullptr;
}
