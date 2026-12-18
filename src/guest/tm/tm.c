#include "tm.h"

POBJECT_TYPE TmTransactionManagerObjectType, TmTransactionObjectType, TmResourceManagerObjectType,
    TmEnlistmentObjectType;
KTMOBJECT_NAMESPACE TmpTmNamespace, TmpTransactionsNamespace;
BOOLEAN TmpShutdownOccurred;

/* one transaction manager at a time commits for the system volume, and one for the system hives. */
static volatile LONG g_system_volume_claimed, g_system_hives_claimed;

static KMUTANT g_freeze_mutex;
static KEVENT g_freeze_cancel_event;
static KTIMER g_thaw_timer;
static KDPC g_thaw_dpc;
static WORK_QUEUE_ITEM g_thaw_item;
static volatile LONG g_thaw_item_queued;
static BOOLEAN g_frozen, g_freeze_cancelled;
KEVENT TmpTransactionThawEvent, TmpTransactionFreezeCompleteEvent;
volatile LONG TmpTransactionsCommittedActive;

/* the service account of KtmRm, S-1-5-80 and its five numbers, which alone registers the promotion protocols. */
static const UCHAR g_ktmrm_sid[] = {1,    6,    0,    0,    0,    0,    0,    5,    80,   0,    0,    0,    0x90, 0x31,
                                    0xFC, 0xA7, 0x59, 0xFA, 0xE1, 0xC9, 0xD6, 0x33, 0x72, 0xEE, 0x94, 0xA1, 0x70, 0x14,
                                    0xFB, 0x1A, 0x3B, 0x08};
static const UCHAR g_system_sid[] = {1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0};
static const UCHAR g_administrators_sid[] = {1, 2, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0, 0x20, 0x02, 0, 0};
static const ULONG g_rm_mapping[4] = {0x120001, 0x12007E, 0x12005C, 0x1F007F};
PVOID TmpKtmRmDescriptor;

typedef struct SD_ACE {
    UCHAR Flags;
    ULONG Mask;
    const UCHAR *Sid;
} SD_ACE;
NTKERNELAPI NTSTATUS SeSdBuild(const UCHAR *owner, const UCHAR *group, USHORT control, const SD_ACE *dacl,
                               ULONG dacl_count, PVOID *out);
NTKERNELAPI NTSTATUS SeCheckAccess(PVOID sd, const ULONG *mapping, ACCESS_MASK desired, ACCESS_MASK previous,
                                   ULONG flags, ACCESS_MASK *granted);

/* TmpInitializeKtmRmSecurityDescriptor of tm.sys: all rights of a resource manager for KtmRm. */
static BOOLEAN initialize_ktmrm_descriptor(void)
{
    SD_ACE ace = {0, RESOURCEMANAGER_ALL_ACCESS, g_ktmrm_sid};
    return NT_SUCCESS(SeSdBuild(g_system_sid, g_administrators_sid, 0, &ace, 1, &TmpKtmRmDescriptor));
}

/* whether the caller is the one tm.sys lets register the promoting and OleTx protocols. */
NTSTATUS TmpCheckKtmRmAccess(void)
{
    ACCESS_MASK granted = 0;
    return SeCheckAccess(TmpKtmRmDescriptor, g_rm_mapping, RESOURCEMANAGER_REGISTER_PROTOCOL, 0, 0, &granted);
}

/* ------------------------------------------------------------ the clock of a transaction manager */

LARGE_INTEGER TmpReadVirtualClock(PKTM tm)
{
    ExAcquireFastMutex(&tm->CommitVirtualClockMutex);
    LARGE_INTEGER clock = tm->CommitVirtualClock;
    ExReleaseFastMutex(&tm->CommitVirtualClockMutex);
    return clock;
}

void TmpAdjustVirtualClock(PKTM tm, const LARGE_INTEGER *clock)
{
    if (!tm || !clock)
        return;
    ExAcquireFastMutex(&tm->CommitVirtualClockMutex);
    if (clock->QuadPart > tm->CommitVirtualClock.QuadPart)
        tm->CommitVirtualClock = *clock;
    ExReleaseFastMutex(&tm->CommitVirtualClockMutex);
}

void TmpAdvanceVirtualClock(PKTM tm)
{
    ExAcquireFastMutex(&tm->CommitVirtualClockMutex);
    tm->CommitVirtualClock.QuadPart++;
    ExReleaseFastMutex(&tm->CommitVirtualClockMutex);
}

/* ------------------------------------------------------------ transaction managers */

/* the table of transactions is changed under the mutex of the manager and that of the table. */
void TmpAcquireTxTable(PKTM tm)
{
    TmpLock(&tm->Mutex);
    TmpLock(&tm->Transactions.Mutex);
}

void TmpReleaseTxTable(PKTM tm)
{
    TmpUnlock(&tm->Transactions.Mutex);
    TmpUnlock(&tm->Mutex);
}

NTSTATUS TmpInsertTxTransactionManager(PKTM tm, PKTRANSACTION tx)
{
    if (tm->State == KKtmOffline)
        return STATUS_TRANSACTIONMANAGER_NOT_ONLINE_;
    NTSTATUS status = TmpNamespaceInsert(&tm->Transactions, tm, tx);
    if (!NT_SUCCESS(status))
        return status;
    tx->Tm = tm;
    if (tm->Flags & KTM_FLAG_FROZEN)
        __atomic_or_fetch(&tx->Flags, KTX_FLAG_FROZEN, __ATOMIC_SEQ_CST);
    return STATUS_SUCCESS;
}

/* the argument of TRANSACTION_NOTIFY_TM_ONLINE: the identity and whether the log is on a cluster. */
typedef struct TM_ONLINE_ARGUMENT {
    GUID TmIdentity;
    ULONG Flags;
} TM_ONLINE_ARGUMENT;

NTSTATUS TmpNotifyResourceManagerTmOnline(PVOID object, PVOID context)
{
    PKTM tm = object;
    NTSTATUS status = STATUS_SUCCESS;
    TmpLock(&tm->Mutex);
    if (tm->State == KKtmOnline) {
        TM_ONLINE_ARGUMENT argument = {tm->TmIdentity, (tm->Flags & KTM_FLAG_CLUSTERED) != 0};
        status = TmpSetNotificationResourceManager(context, nullptr, nullptr, TRANSACTION_NOTIFY_TM_ONLINE,
                                                   sizeof(argument), &argument);
    }
    TmpUnlock(&tm->Mutex);
    return status;
}

/* every communication resource manager that is online hears of a transaction manager that came online. */
NTSTATUS TmpNotifyAllCRM(PKTM tm)
{
    TM_ONLINE_ARGUMENT argument = {tm->TmIdentity, (tm->Flags & KTM_FLAG_CLUSTERED) != 0};
    NTSTATUS status = STATUS_SUCCESS;
    TmpLock(&TmpAllCRMListMutex);
    for (PLIST_ENTRY entry = TmpAllCRMList.Flink; entry != &TmpAllCRMList; entry = entry->Flink) {
        PKRESOURCEMANAGER rm = CONTAINING_RECORD(entry, KRESOURCEMANAGER, CRMListEntry);
        if (rm->State != KResourceManagerOnline)
            continue;
        NTSTATUS st = TmpSetNotificationResourceManager(rm, nullptr, nullptr, TRANSACTION_NOTIFY_TM_ONLINE,
                                                        sizeof(argument), &argument);
        if (NT_SUCCESS(status) && !NT_SUCCESS(st))
            status = st;
    }
    TmpUnlock(&TmpAllCRMListMutex);
    return status;
}

static NTSTATUS tm_online(PKTM tm)
{
    if (tm->State == KKtmOffline)
        return STATUS_UNSUCCESSFUL;
    tm->State = KKtmOnline;
    TmpNotifyAllCRM(tm);
    return STATUS_SUCCESS;
}

/*
 * the log of a durable transaction manager is a CLFS log, and there is no CLFS: every open of one fails as the open
 * of a log that is not there, and tm.sys hands that status on.
 */
static NTSTATUS open_log(PCUNICODE_STRING name)
{
    (void)name;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

/* TmpCreateOrOpenLogTransactionManager of tm.sys. */
static NTSTATUS create_or_open_log(PKTM tm)
{
    tm->State = KKtmRecovering;
    NTSTATUS status = open_log(&tm->LogFileName);
    if (tm->State == KKtmRecovering && !NT_SUCCESS(status))
        tm->State = KKtmRecoveryFailed;
    return status;
}

/*
 * the resource manager every transaction manager has of its own, which tm.sys enlists in the transactions that
 * span two managers. nothing enlists it here, so its routine is never reached.
 */
static NTSTATUS NTAPI internal_crm_notification(PKENLISTMENT enlistment, PVOID rm_context, PVOID tx_context,
                                                ULONG notification, PLARGE_INTEGER clock, ULONG argument_length,
                                                PVOID argument)
{
    (void)enlistment, (void)rm_context, (void)tx_context, (void)notification, (void)clock, (void)argument_length;
    (void)argument;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS tm_offline(PKTM tm)
{
    KeEnterCriticalRegion();
    TmpLock(&tm->Mutex);
    if (tm->State == KKtmOffline) {
        TmpUnlock(&tm->Mutex);
        KeLeaveCriticalRegion();
        return STATUS_SUCCESS;
    }
    tm->State = KKtmOffline;
    if (tm->Flags & KTM_FLAG_SYSTEM_HIVES)
        __atomic_store_n(&g_system_hives_claimed, 0, __ATOMIC_SEQ_CST);
    if (tm->Flags & KTM_FLAG_SYSTEM_VOLUME)
        __atomic_store_n(&g_system_volume_claimed, 0, __ATOMIC_SEQ_CST);
    TmpNamespaceExpire(&tm->ResourceManagers);
    TmpNamespaceForEach(&tm->ResourceManagers, TmpExpireNamespaceResourceManager, nullptr);
    TmpNamespaceForEach(&tm->Transactions, TmpForgetAllEnlistmentsTransaction, nullptr);
    BOOLEAN linked = TmpNamespaceIsLinked(&tm->NamespaceLink);
    TmpUnlock(&tm->Mutex);
    KeLeaveCriticalRegion();
    if (linked)
        TmpNamespaceRemove(&TmpTmNamespace, nullptr, tm);
    return STATUS_SUCCESS;
}

static NTSTATUS shutdown_tm(PVOID tm, PVOID context)
{
    (void)context;
    return tm_offline(tm);
}

NTSTATUS NTAPI TmInitializeTransactionManager(PKTM tm, PCUNICODE_STRING log_file_name, PGUID id, ULONG options)
{
    NTSTATUS status;
    memset(tm, 0, sizeof(*tm));
    tm->cookie = 0xB00B0004;
    KeInitializeMutex(&tm->Mutex, 0);
    tm->State = KKtmInitialized;
    if (id) {
        tm->TmIdentity = *id;
    } else {
        tm->Flags |= KTM_FLAG_OWN_IDENTITY;
        TmpCreateGuid(&tm->TmIdentity);
    }
    TmpNamespaceInitialize(&tm->Transactions, offsetof(KTRANSACTION, TmNamespaceLink), offsetof(KTRANSACTION, UOW));
    TmpNamespaceInitialize(&tm->ResourceManagers, offsetof(KRESOURCEMANAGER, NamespaceLink),
                           offsetof(KRESOURCEMANAGER, RmId));
    tm->CommitVirtualClock.QuadPart = 1;
    ExInitializeFastMutex(&tm->CommitVirtualClockMutex);
    KeInitializeMutex(&tm->LsnOrderedMutex, 0);
    InitializeListHead(&tm->LsnOrderedList);
    KeInitializeEvent(&tm->LogFullNotifyEvent, NotificationEvent, TRUE);
    ExInitializeResourceLite(&tm->LogWriteResource);
    InitializeListHead(&tm->RestartOrderedList);

    if (options & TRANSACTION_MANAGER_COMMIT_SYSTEM_VOLUME) {
        if (__atomic_exchange_n(&g_system_volume_claimed, 1, __ATOMIC_SEQ_CST)) {
            status = STATUS_INVALID_PARAMETER;
            goto failed;
        }
        tm->Flags |= KTM_FLAG_SYSTEM_VOLUME;
    }
    if (options & TRANSACTION_MANAGER_COMMIT_SYSTEM_HIVES) {
        if (__atomic_exchange_n(&g_system_hives_claimed, 1, __ATOMIC_SEQ_CST)) {
            status = STATUS_INVALID_PARAMETER;
            goto failed;
        }
        tm->Flags |= KTM_FLAG_SYSTEM_HIVES;
    }
    if (options & TRANSACTION_MANAGER_COMMIT_LOWEST)
        tm->Flags |= KTM_FLAG_COMMIT_LOWEST;
    if (options & TRANSACTION_MANAGER_CORRUPT_FOR_RECOVERY)
        tm->Flags |= KTM_FLAG_CORRUPT_FOR_RECOVERY;
    if (options & TRANSACTION_MANAGER_CORRUPT_FOR_PROGRESS)
        tm->Flags |= KTM_FLAG_CORRUPT_FOR_PROGRESS;
    if (options & TRANSACTION_MANAGER_VOLATILE) {
        tm->Flags |= KTM_FLAG_VOLATILE;
    } else {
        status = TmpDuplicateString(log_file_name, &tm->LogFileName);
        if (!NT_SUCCESS(status))
            goto failed;
    }
    status = tm->Flags & KTM_FLAG_VOLATILE ? tm_online(tm) : create_or_open_log(tm);
    if (!NT_SUCCESS(status))
        goto failed;

    status = TmpCreateResourceManager(KernelMode, RESOURCEMANAGER_ALL_ACCESS, nullptr, &tm->TmIdentity, nullptr,
                                      tm->Flags & KTM_FLAG_VOLATILE, nullptr, &tm->TmRmHandle);
    if (!NT_SUCCESS(status))
        goto failed;
    status = ObReferenceObjectByHandle(tm->TmRmHandle, 0, TmResourceManagerObjectType, KernelMode,
                                       (PVOID *)&tm->TmRm, nullptr);
    if (!NT_SUCCESS(status))
        goto failed;
    TmEnableCallbacks(tm->TmRm, internal_crm_notification, tm->TmRmHandle);
    tm->TmRm->Tm = tm;
    if (!NT_SUCCESS(TmpNamespaceInsert(&tm->ResourceManagers, tm, tm->TmRm)))
        tm->TmRm->Tm = nullptr;
    status = TmpNamespaceInsert(&TmpTmNamespace, nullptr, tm);
    if (NT_SUCCESS(status))
        return status;

failed:
    tm->State = KKtmRecoveryFailed;
    if (tm->TmRmHandle) {
        ZwClose(tm->TmRmHandle);
        tm->TmRmHandle = nullptr;
    }
    if (tm->TmRm) {
        ObDereferenceObject(tm->TmRm);
        tm->TmRm = nullptr;
    }
    return status;
}

/* the last handle takes the manager offline and lets go of its own resource manager. */
static void close_tm(PEPROCESS process, PVOID object, ULONG handle_count)
{
    (void)process;
    PKTM tm = object;
    if (handle_count != 1)
        return;
    tm_offline(tm);
    TmpLock(&tm->Mutex);
    HANDLE handle = tm->TmRmHandle;
    PKRESOURCEMANAGER rm = tm->TmRm;
    tm->TmRmHandle = nullptr;
    tm->TmRm = nullptr;
    TmpUnlock(&tm->Mutex);
    if (handle)
        ZwClose(handle);
    if (rm)
        ObDereferenceObject(rm);
}

static void delete_tm(PVOID object)
{
    PKTM tm = object;
    if (tm->State == KKtmUninitialized)
        return;
    tm->Flags |= KTM_FLAG_DELETING;
    tm_offline(tm);
    TmpFreeString(&tm->LogFileName);
    ExDeleteResourceLite(&tm->LogWriteResource);
}

NTSTATUS NTAPI NtCreateTransactionManager(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                          PUNICODE_STRING log_file_name, ULONG options, ULONG commit_strength)
{
    (void)commit_strength;
    KPROCESSOR_MODE mode = ExGetPreviousMode();
    UNICODE_STRING log = {};
    BOOLEAN has_log = FALSE;
    TM_ATTRIBUTES captured = {};
    NTSTATUS status = TmpProbeHandle(mode, handle);
    if (NT_SUCCESS(status))
        status = TmpCaptureString(mode, log_file_name, &log, &has_log);
    if (!NT_SUCCESS(status))
        goto done;
    if (options > TRANSACTION_MANAGER_MAXIMUM_OPTION ||
        (mode == UserMode &&
         (options & (TRANSACTION_MANAGER_COMMIT_SYSTEM_VOLUME | TRANSACTION_MANAGER_COMMIT_SYSTEM_HIVES))) ||
        ((options & TRANSACTION_MANAGER_VOLATILE) != 0) == has_log) {
        status = STATUS_INVALID_PARAMETER;
        goto done;
    }
    status = TmpCaptureAttributes(mode, attributes, &captured);
    if (!NT_SUCCESS(status))
        goto done;
    PKTM tm;
    status = ObCreateObject(TmTransactionManagerObjectType, captured.Use, mode, sizeof(KTM), (PVOID *)&tm);
    if (!NT_SUCCESS(status))
        goto done;
    tm->State = KKtmUninitialized;
    status = TmInitializeTransactionManager(tm, has_log ? &log : nullptr, nullptr, options);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(tm);
        goto done;
    }
    HANDLE h;
    status = ObInsertObjectNamed(tm, captured.Use, access, mode, &h);
    if (NT_SUCCESS(status)) {
        NTSTATUS stored = TmpStore(mode, handle, &h, sizeof(h));
        if (!NT_SUCCESS(stored))
            status = stored;
    }
done:
    TmpReleaseAttributes(&captured);
    TmpFreeString(&log);
    return status;
}

NTSTATUS NTAPI NtOpenTransactionManager(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                        PUNICODE_STRING log_file_name, LPGUID identity, ULONG options)
{
    (void)options;
    KPROCESSOR_MODE mode = ExGetPreviousMode();
    UNICODE_STRING log = {};
    BOOLEAN has_log = FALSE, has_identity = identity != nullptr;
    GUID id = {};
    HANDLE h = nullptr;
    NTSTATUS status;
    if (!access)
        return STATUS_INVALID_PARAMETER;
    status = TmpProbeHandle(mode, handle);
    if (NT_SUCCESS(status))
        status = TmpCaptureString(mode, log_file_name, &log, &has_log);
    if (NT_SUCCESS(status) && has_identity)
        status = TmpCaptureValue(mode, identity, &id, sizeof(id), 4);
    if (!NT_SUCCESS(status))
        goto done;
    if (has_log && !has_identity) {
        /* the identity comes out of the log, which has to be opened for it. */
        status = open_log(&log);
        goto done;
    }
    if (!has_identity) {
        TM_ATTRIBUTES captured;
        if (!attributes) {
            status = STATUS_INVALID_PARAMETER;
            goto done;
        }
        status = TmpCaptureAttributes(mode, attributes, &captured);
        if (!NT_SUCCESS(status))
            goto done;
        status = ObOpenObjectByName(captured.Use, TmTransactionManagerObjectType, mode, nullptr, access, nullptr, &h);
        TmpReleaseAttributes(&captured);
    } else {
        PVOID tm;
        TmpNamespaceLookup(&TmpTmNamespace, &id, &tm);
        if (!tm) {
            status = STATUS_OBJECT_NAME_NOT_FOUND;
            goto done;
        }
        ULONG flags = mode == KernelMode && attributes ? attributes->Attributes : 0;
        status = TmpOpenByPointer(tm, flags, access, mode, &h);
        ObDereferenceObject(tm);
    }
    if (NT_SUCCESS(status)) {
        NTSTATUS stored = TmpStore(mode, handle, &h, sizeof(h));
        if (!NT_SUCCESS(stored))
            status = stored;
    }
done:
    TmpFreeString(&log);
    return status == STATUS_OBJECT_NAME_NOT_FOUND ? STATUS_TRANSACTIONMANAGER_NOT_FOUND_ : status;
}

NTSTATUS NTAPI NtQueryInformationTransactionManager(HANDLE handle, ULONG klass, PVOID information, ULONG length,
                                                    PULONG return_length)
{
    KPROCESSOR_MODE mode = ExGetPreviousMode();
    if (klass == 3 || klass > 5)
        return STATUS_INVALID_INFO_CLASS;
    if ((klass == 0 && length != 24) || (klass == 1 && length != 16) || (klass == 4 && length != 8) ||
        (klass == 5 && length != 16))
        return STATUS_INFO_LENGTH_MISMATCH;
    NTSTATUS status = TmpProbeWrite(mode, information, length, 4);
    if (NT_SUCCESS(status))
        status = TmpProbeUlong(mode, return_length);
    if (!NT_SUCCESS(status))
        return status;

    ULONG written = 0;
    PKTM tm;
    status = ObReferenceObjectByHandle(handle, TRANSACTIONMANAGER_QUERY_INFORMATION, TmTransactionManagerObjectType,
                                       mode, (PVOID *)&tm, nullptr);
    if (NT_SUCCESS(status)) {
        TmpLock(&tm->Mutex);
        switch (klass) {
        case 0: {
            struct {
                GUID TmIdentity;
                LARGE_INTEGER VirtualClock;
            } basic = {tm->TmIdentity, tm->CommitVirtualClock};
            status = TmpStore(mode, information, &basic, sizeof(basic));
            written = sizeof(basic);
            break;
        }
        case 1:
            /* the identity of the log is CLFS's to tell, and a manager that came to be has no log. */
            status = STATUS_INVALID_PARAMETER;
            break;
        case 2: {
            written = tm->LogFileName.Length + 8;
            if (length < written) {
                status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            ULONG path_length = tm->LogFileName.Length;
            status = TmpStore(mode, information, &path_length, sizeof(path_length));
            if (NT_SUCCESS(status) && path_length)
                status = TmpStore(mode, (PUCHAR)information + 4, tm->LogFileName.Buffer, path_length);
            break;
        }
        case 4:
            status = TmpStore(mode, information, &tm->LastRecoveredLsn, sizeof(tm->LastRecoveredLsn));
            written = sizeof(tm->LastRecoveredLsn);
            break;
        case 5: {
            /* the oldest transaction the log still needs. nothing is logged, so there is none. */
            GUID oldest = {};
            TmpUnlock(&tm->Mutex);
            TmpLock(&tm->LsnOrderedMutex);
            if (!IsListEmpty(&tm->LsnOrderedList))
                oldest = CONTAINING_RECORD(tm->LsnOrderedList.Flink, KTRANSACTION, LsnOrderedEntry)->UOW;
            TmpUnlock(&tm->LsnOrderedMutex);
            TmpLock(&tm->Mutex);
            status = TmpStore(mode, information, &oldest, sizeof(oldest));
            written = sizeof(oldest);
            break;
        }
        }
        TmpUnlock(&tm->Mutex);
        ObDereferenceObject(tm);
    }
    if (return_length)
        TmpStore(mode, return_length, &written, sizeof(written));
    return status;
}

/* TmpIsLogWritableTransactionManager of tm.sys, which class 3 asks for: a record written to prove the log. */
NTSTATUS NTAPI NtSetInformationTransactionManager(HANDLE handle, ULONG klass, PVOID information, ULONG length)
{
    (void)information;
    if (klass != 3)
        return STATUS_INVALID_INFO_CLASS;
    if (length)
        return STATUS_INFO_LENGTH_MISMATCH;
    PKTM tm;
    NTSTATUS status = ObReferenceObjectByHandle(handle, TRANSACTIONMANAGER_SET_INFORMATION,
                                                TmTransactionManagerObjectType, ExGetPreviousMode(), (PVOID *)&tm,
                                                nullptr);
    if (!NT_SUCCESS(status))
        return status;
    TmpLock(&tm->Mutex);
    if (tm->Flags & KTM_FLAG_VOLATILE)
        status = STATUS_TM_VOLATILE_;
    else if (tm->State == KKtmRecoveryFailed)
        status = STATUS_TM_INITIALIZATION_FAILED_;
    else
        status = STATUS_TRANSACTIONMANAGER_NOT_ONLINE_;
    TmpUnlock(&tm->Mutex);
    ObDereferenceObject(tm);
    return status;
}

/* recovery reads the log. a volatile manager has none, and no other kind comes to be here. */
NTSTATUS NTAPI TmRecoverTransactionManager(PKTM tm, PLARGE_INTEGER target_clock)
{
    (void)target_clock;
    NTSTATUS status;
    TmpAcquireTxTable(tm);
    if (tm->Flags & KTM_FLAG_VOLATILE)
        status = STATUS_TM_VOLATILE_;
    else if (tm->State == KKtmOnline)
        status = STATUS_SUCCESS;
    else if (tm->State == KKtmRecovering)
        status = open_log(&tm->LogFileName);
    else
        status = STATUS_UNSUCCESSFUL;
    if (tm->State == KKtmRecovering && !NT_SUCCESS(status)) {
        tm->State = KKtmRecoveryFailed;
        tm->RecoveryStatus = status;
    }
    TmpReleaseTxTable(tm);
    return status;
}

NTSTATUS NTAPI NtRecoverTransactionManager(HANDLE handle)
{
    PKTM tm;
    NTSTATUS status = ObReferenceObjectByHandle(handle, TRANSACTIONMANAGER_RECOVER, TmTransactionManagerObjectType,
                                                ExGetPreviousMode(), (PVOID *)&tm, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    status = TmRecoverTransactionManager(tm, nullptr);
    ObDereferenceObject(tm);
    return status;
}

NTSTATUS NTAPI NtRollforwardTransactionManager(HANDLE handle, PLARGE_INTEGER clock)
{
    KPROCESSOR_MODE mode = ExGetPreviousMode();
    LARGE_INTEGER target = {};
    if (clock) {
        NTSTATUS status = TmpCaptureValue(mode, clock, &target, sizeof(target), 1);
        if (!NT_SUCCESS(status))
            return status;
    }
    PKTM tm;
    NTSTATUS status = ObReferenceObjectByHandle(handle, TRANSACTIONMANAGER_RECOVER, TmTransactionManagerObjectType,
                                                mode, (PVOID *)&tm, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    status = TmRecoverTransactionManager(tm, clock ? &target : nullptr);
    ObDereferenceObject(tm);
    return status;
}

/* a new identity written into the restart area of a log that no manager has open. */
NTSTATUS NTAPI TmRenameTransactionManager(
  PUNICODE_STRING log_file_name,
  LPGUID existing
)
{
  if (!log_file_name || !log_file_name->Length || !log_file_name->Buffer) {
    return STATUS_INVALID_PARAMETER;
  }
  if (!existing) {
    return STATUS_INVALID_PARAMETER;
  }
  PVOID active = nullptr;
  if (
    NT_SUCCESS(TmpNamespaceLookup(&TmpTmNamespace, existing, &active)) &&
    active
  ) {
    ObDereferenceObject(active);
    return STATUS_SHARING_VIOLATION;
  }
  return open_log(log_file_name);
}

NTSTATUS NTAPI NtRenameTransactionManager(PUNICODE_STRING log_file_name, LPGUID existing)
{
    KPROCESSOR_MODE mode = ExGetPreviousMode();
    UNICODE_STRING log = {};
    BOOLEAN has_log = FALSE;
    GUID id;
    if (mode == KernelMode && !log_file_name)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = TmpCaptureString(mode, log_file_name, &log, &has_log);
    if (NT_SUCCESS(status))
        status = TmpCaptureValue(mode, existing, &id, sizeof(id), 4);
    if (NT_SUCCESS(status))
        status = has_log ? TmRenameTransactionManager(&log, &id) : STATUS_INVALID_PARAMETER;
    TmpFreeString(&log);
    return status;
}

/* ------------------------------------------------------------ enumeration */

typedef struct KTMOBJECT_CURSOR {
    GUID LastQuery;
    ULONG ObjectIdCount;
    GUID ObjectIds[1];
} KTMOBJECT_CURSOR;

NTSTATUS NTAPI NtEnumerateTransactionObject(HANDLE root, ULONG type, PVOID cursor, ULONG length, PULONG return_length)
{
    enum { KTMOBJECT_TRANSACTION, KTMOBJECT_TRANSACTION_MANAGER, KTMOBJECT_RESOURCE_MANAGER, KTMOBJECT_ENLISTMENT };
    KPROCESSOR_MODE mode = ExGetPreviousMode();
    if (type > KTMOBJECT_ENLISTMENT || length < offsetof(KTMOBJECT_CURSOR, ObjectIds) + sizeof(GUID))
        return STATUS_INVALID_PARAMETER;
    GUID after;
    NTSTATUS status = TmpProbeWrite(mode, cursor, length, 4);
    if (NT_SUCCESS(status))
        status = TmpProbeUlong(mode, return_length);
    if (NT_SUCCESS(status))
        status = TmpCaptureValue(mode, cursor, &after, sizeof(after), 4);
    if (!NT_SUCCESS(status))
        return status;

    KTMOBJECT_NAMESPACE *ns = nullptr;
    PVOID object = nullptr;
    if (type == KTMOBJECT_TRANSACTION_MANAGER) {
        ns = &TmpTmNamespace;
    } else if (type == KTMOBJECT_TRANSACTION && !root) {
        ns = &TmpTransactionsNamespace;
    } else if (type == KTMOBJECT_ENLISTMENT) {
        status = ObReferenceObjectByHandle(root, RESOURCEMANAGER_QUERY_INFORMATION, TmResourceManagerObjectType, mode,
                                           &object, nullptr);
        if (NT_SUCCESS(status))
            ns = &((PKRESOURCEMANAGER)object)->Enlistments;
    } else {
        status = ObReferenceObjectByHandle(root, TRANSACTIONMANAGER_QUERY_INFORMATION, TmTransactionManagerObjectType,
                                           mode, &object, nullptr);
        if (NT_SUCCESS(status))
            ns = type == KTMOBJECT_TRANSACTION ? &((PKTM)object)->Transactions : &((PKTM)object)->ResourceManagers;
    }
    if (!NT_SUCCESS(status))
        return status;

    ULONG capacity = (length - offsetof(KTMOBJECT_CURSOR, ObjectIds)) / sizeof(GUID), count = 0, written = 0;
    KTMOBJECT_CURSOR *answer = TmpAllocate(offsetof(KTMOBJECT_CURSOR, ObjectIds) + capacity * sizeof(GUID),
                                           TM_TAG('E', 'n'));
    if (!answer) {
        status = STATUS_INSUFFICIENT_RESOURCES;
    } else {
        status = TmpNamespaceEnumerate(ns, &after, answer->ObjectIds, capacity, &count);
        if (count) {
            answer->ObjectIdCount = count;
            answer->LastQuery = answer->ObjectIds[count - 1];
            written = offsetof(KTMOBJECT_CURSOR, ObjectIds) + count * sizeof(GUID);
            NTSTATUS stored = TmpStore(mode, cursor, answer, written);
            if (!NT_SUCCESS(stored))
                status = stored;
        }
        TmpFree(answer);
    }
    if (object)
        ObDereferenceObject(object);
    NTSTATUS stored = TmpStore(mode, return_length, &written, sizeof(written));
    return NT_SUCCESS(stored) ? status : stored;
}

/* ------------------------------------------------------------ freeze and thaw */

static NTSTATUS freeze_thaw_tm(PVOID object, PVOID context)
{
    PKTM tm = object;
    TM_FREEZE *freeze = context;
    TmpLock(&tm->Mutex);
    if (freeze->Freeze)
        __atomic_or_fetch(&tm->Flags, KTM_FLAG_FROZEN, __ATOMIC_SEQ_CST);
    else
        __atomic_and_fetch(&tm->Flags, ~(ULONG)KTM_FLAG_FROZEN, __ATOMIC_SEQ_CST);
    NTSTATUS status = TmpNamespaceForEach(&tm->Transactions, TmpFreezeThawTransaction, freeze);
    TmpUnlock(&tm->Mutex);
    return status;
}

NTSTATUS NTAPI TmThawTransactions(void)
{
    NTSTATUS status;
    KeSetEvent(&g_freeze_cancel_event, 0, FALSE);
    TmpLock(&g_freeze_mutex);
    KeSetEvent(&g_freeze_cancel_event, 0, FALSE);
    if (g_freeze_cancelled) {
        /* the freeze that was cancelled thaws on its own way out. */
        g_freeze_cancelled = FALSE;
        status = STATUS_SUCCESS;
    } else if (g_frozen) {
        TM_FREEZE thaw = {FALSE, &TmpTransactionsCommittedActive, &TmpTransactionFreezeCompleteEvent};
        KeSetEvent(&TmpTransactionThawEvent, 0, FALSE);
        KeCancelTimer(&g_thaw_timer);
        KeResetEvent(&TmpTransactionFreezeCompleteEvent);
        g_frozen = FALSE;
        status = TmpNamespaceForEach(&TmpTmNamespace, freeze_thaw_tm, &thaw);
        TmpTransactionsCommittedActive = 0;
    } else {
        status = STATUS_TRANSACTIONS_NOT_FROZEN_;
    }
    TmpUnlock(&g_freeze_mutex);
    return status;
}

static void NTAPI thaw_work(PVOID parameter)
{
    (void)parameter;
    __atomic_store_n(&g_thaw_item_queued, 0, __ATOMIC_SEQ_CST);
    TmThawTransactions();
}

/* the time a freeze may last is over. */
static void NTAPI thaw_dpc(PKDPC dpc, PVOID context, PVOID argument1, PVOID argument2)
{
    (void)dpc, (void)context, (void)argument1, (void)argument2;
    if (__atomic_exchange_n(&g_thaw_item_queued, 1, __ATOMIC_SEQ_CST))
        return;
    g_thaw_item.WorkerRoutine = thaw_work;
    g_thaw_item.Parameter = nullptr;
    ExQueueWorkItem(&g_thaw_item, 1);
}

/*
 * new commits wait until the thaw. the call returns once the transactions that were in their commit when it came
 * are through, or the first time is over, and the freeze ends by itself after the second.
 */
NTSTATUS NTAPI TmFreezeTransactions(PLARGE_INTEGER freeze_timeout, PLARGE_INTEGER thaw_timeout, KPROCESSOR_MODE mode)
{
    NTSTATUS status;
    BOOLEAN frozen = FALSE;
    TmpLock(&g_freeze_mutex);
    if (g_frozen) {
        status = STATUS_TRANSACTION_FREEZE_IN_PROGRESS_;
    } else {
        TM_FREEZE freeze = {TRUE, &TmpTransactionsCommittedActive, &TmpTransactionFreezeCompleteEvent};
        KeResetEvent(&TmpTransactionThawEvent);
        KeResetEvent(&TmpTransactionFreezeCompleteEvent);
        KeResetEvent(&g_freeze_cancel_event);
        g_frozen = frozen = TRUE;
        g_freeze_cancelled = FALSE;
        TmpTransactionsCommittedActive = 0;
        status = TmpNamespaceForEach(&TmpTmNamespace, freeze_thaw_tm, &freeze);
        if (NT_SUCCESS(status)) {
            status = STATUS_SUCCESS;
            if (TmpTransactionsCommittedActive) {
                PVOID objects[2] = {&TmpTransactionFreezeCompleteEvent, &g_freeze_cancel_event};
                status = KeWaitForMultipleObjects(2, objects, WaitAny, UserRequest, mode, FALSE, freeze_timeout,
                                                  nullptr);
                if (status == 1) {
                    status = STATUS_CANCELLED_;
                    g_freeze_cancelled = TRUE;
                }
            }
            if (status == STATUS_SUCCESS)
                KeSetTimer(&g_thaw_timer, *thaw_timeout, &g_thaw_dpc);
        }
    }
    if (frozen && status != STATUS_SUCCESS)
        TmThawTransactions();
    TmpUnlock(&g_freeze_mutex);
    return status;
}

NTSTATUS NTAPI NtFreezeTransactions(PLARGE_INTEGER freeze_timeout, PLARGE_INTEGER thaw_timeout)
{
    KPROCESSOR_MODE mode = ExGetPreviousMode();
    LARGE_INTEGER freeze, thaw;
    if (!freeze_timeout || !thaw_timeout)
        return STATUS_INVALID_PARAMETER;
    if (mode == UserMode && !MimeCurrentHasPrivilege(SE_RESTORE_PRIVILEGE))
        return STATUS_PRIVILEGE_NOT_HELD;
    NTSTATUS status = TmpCaptureValue(mode, freeze_timeout, &freeze, sizeof(freeze), 1);
    if (NT_SUCCESS(status))
        status = TmpCaptureValue(mode, thaw_timeout, &thaw, sizeof(thaw), 1);
    if (!NT_SUCCESS(status))
        return status;
    return TmFreezeTransactions(&freeze, &thaw, mode);
}

NTSTATUS NTAPI NtThawTransactions(void)
{
    if (ExGetPreviousMode() == UserMode && !MimeCurrentHasPrivilege(SE_RESTORE_PRIVILEGE))
        return STATUS_PRIVILEGE_NOT_HELD;
    return TmThawTransactions();
}

/* ------------------------------------------------------------ the system */

static void initialize_tm_type(void)
{
    OBJECT_TYPE_INITIALIZER init = {};
    init.PoolType = NonPagedPoolNx;
    init.ValidAccessMask = 0xF003F;
    init.DefaultObjectSize = sizeof(KTM);
    init.CloseProcedure = close_tm;
    init.DeleteProcedure = delete_tm;
    ObSetGenericMapping(&init, 0x20001, 0x2001E, 0x20000, 0xF003F);
    TmTransactionManagerObjectType = ObCreateObjectType(L"TmTm", &init);
}

/* TmInitSystem of tm.sys: the four types, handed to the kernel, and what all transaction managers share. */
NTSTATUS NTAPI TmInitSystem(POBJECT_TYPE *rm_type, POBJECT_TYPE *enlistment_type, POBJECT_TYPE *tm_type,
                            POBJECT_TYPE *tx_type)
{
    if (!rm_type || !enlistment_type || !tm_type || !tx_type)
        return STATUS_INVALID_PARAMETER;
    initialize_tm_type();
    TmpInitializeTransactionType();
    TmpInitializeResourceManagerType();
    TmpInitializeEnlistmentType();
    TmpInitializeProtocols();
    TmpNamespaceInitialize(&TmpTmNamespace, offsetof(KTM, NamespaceLink), offsetof(KTM, TmIdentity));
    TmpNamespaceInitialize(&TmpTransactionsNamespace, offsetof(KTRANSACTION, GlobalNamespaceLink),
                           offsetof(KTRANSACTION, UOW));
    KeInitializeEvent(&TmpTransactionFreezeCompleteEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&TmpTransactionThawEvent, NotificationEvent, FALSE);
    KeInitializeMutex(&g_freeze_mutex, 0);
    KeInitializeEvent(&g_freeze_cancel_event, NotificationEvent, FALSE);
    KeInitializeTimer(&g_thaw_timer);
    KeInitializeDpc(&g_thaw_dpc, thaw_dpc, nullptr);
    BOOLEAN descriptor = initialize_ktmrm_descriptor();
    TmpShutdownOccurred = FALSE;
    *rm_type = TmResourceManagerObjectType;
    *enlistment_type = TmEnlistmentObjectType;
    *tm_type = TmTransactionManagerObjectType;
    *tx_type = TmTransactionObjectType;
    return TmTransactionManagerObjectType && TmTransactionObjectType && TmResourceManagerObjectType &&
                   TmEnlistmentObjectType && descriptor
               ? STATUS_SUCCESS
               : STATUS_UNSUCCESSFUL;
}

/*
 * the second phase of tm.sys reads the interval of its log progress check and the identity of KtmRm's manager from
 * the registry, starts that check and registers its trace providers. all of it serves durable logs.
 */
static volatile LONG g_tm_phase2_done = 0;

NTSTATUS NTAPI TmInitSystemPhase2(void)
{
  if (__atomic_exchange_n(&g_tm_phase2_done, 1, __ATOMIC_ACQ_REL)) {
    return STATUS_SUCCESS;
  }
  return STATUS_SUCCESS;
}

void NTAPI TmShutdownSystem(void)
{
    TmpShutdownOccurred = TRUE;
    TmpNamespaceExpire(&TmpTmNamespace);
    TmpNamespaceForEach(&TmpTmNamespace, shutdown_tm, nullptr);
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

/* tm.sys is loaded as a library of the kernel and never started as a driver: its entry fails. */
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_UNSUCCESSFUL;
}
