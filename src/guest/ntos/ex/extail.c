#include "../ntos.h"
#include "../se/se.h"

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
  if (!lock)
    return;
  lock->State = 0;
  lock->Stats = 0;
  __atomic_store_n(&lock->LocalLock.Value, 0, __ATOMIC_RELEASE);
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

NTSTATUS NTAPI KseQueryDeviceFlags(PCWSTR bus, PCWSTR device, PULONG64 flags)
{
  if (!bus || !device || !flags)
    return STATUS_INVALID_PARAMETER;
  *flags = 0;
  return STATUS_SUCCESS;
}

/* the errata manager holds no rules, so a rule's state is undetermined. */
NTSTATUS NTAPI EmClientQueryRuleState(const GUID *rule, PULONG state)
{
    if (!rule || !state)
        return STATUS_SUCCESS;
    *state = EM_RULE_STATE_UNDETERMINED;
    return STATUS_NOT_FOUND_;
}

typedef struct _LSA_LOGON_PROC {
  LIST_ENTRY Links;
  ULONG Id;
  CHAR Name[64];
} LSA_LOGON_PROC;

typedef struct _LSA_ANSI_STRING {
  USHORT Length;
  USHORT MaximumLength;
  PCHAR Buffer;
} LSA_ANSI_STRING;

static LIST_ENTRY g_lsa_procs = {&g_lsa_procs, &g_lsa_procs};
static EX_PUSH_LOCK g_lsa_lock;
static volatile LONG g_lsa_next_id;

static BOOLEAN lsa_handle_valid(HANDLE handle)
{
  BOOLEAN ok = FALSE;
  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_lsa_lock);
  for (PLIST_ENTRY e = g_lsa_procs.Flink; e != &g_lsa_procs; e = e->Flink) {
    if (CONTAINING_RECORD(e, LSA_LOGON_PROC, Links) == handle) {
      ok = TRUE;
      break;
    }
  }
  ExfReleasePushLockShared(&g_lsa_lock);
  KeLeaveCriticalRegion();
  return ok;
}

NTSTATUS NTAPI LsaFreeReturnBuffer(PVOID buffer)
{
  if (buffer)
    ExFreePool(buffer);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI LsaRegisterLogonProcess(PVOID name, PHANDLE handle, PULONG mode)
{
  if (!name || !handle)
    return STATUS_INVALID_PARAMETER;

  const LSA_ANSI_STRING *s = (const LSA_ANSI_STRING *)name;
  if (!s->Buffer || !s->Length)
    return STATUS_INVALID_PARAMETER;

  LSA_LOGON_PROC *proc = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*proc),
                                         KI_TAG('L', 's', 'a', 'P'));
  if (!proc)
    return STATUS_INSUFFICIENT_RESOURCES;

  memset(proc, 0, sizeof(*proc));
  proc->Id = (ULONG)__atomic_add_fetch(&g_lsa_next_id, 1, __ATOMIC_RELAXED);
  USHORT copy_len = s->Length < sizeof(proc->Name) - 1
                        ? s->Length
                        : (USHORT)(sizeof(proc->Name) - 1);
  memcpy(proc->Name, s->Buffer, copy_len);

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_lsa_lock);
  InsertTailList(&g_lsa_procs, &proc->Links);
  ExfReleasePushLockExclusive(&g_lsa_lock);
  KeLeaveCriticalRegion();

  *handle = (HANDLE)proc;
  if (mode)
    *mode = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI LsaDeregisterLogonProcess(HANDLE handle)
{
  if (!handle)
    return STATUS_INVALID_HANDLE;

  NTSTATUS status = STATUS_INVALID_HANDLE;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_lsa_lock);
  for (PLIST_ENTRY e = g_lsa_procs.Flink; e != &g_lsa_procs; e = e->Flink) {
    LSA_LOGON_PROC *p = CONTAINING_RECORD(e, LSA_LOGON_PROC, Links);
    if (p == handle) {
      RemoveEntryList(&p->Links);
      ExFreePool(p);
      status = STATUS_SUCCESS;
      break;
    }
  }
  ExfReleasePushLockExclusive(&g_lsa_lock);
  KeLeaveCriticalRegion();
  return status;
}

NTSTATUS NTAPI LsaLookupAuthenticationPackage(HANDLE handle, PVOID name,
                                              PULONG package)
{
  if (!name || !package)
    return STATUS_INVALID_PARAMETER;
  if (!lsa_handle_valid(handle))
    return STATUS_INVALID_HANDLE;

  const LSA_ANSI_STRING *s = (const LSA_ANSI_STRING *)name;
  if (!s->Buffer || !s->Length)
    return STATUS_INVALID_PARAMETER;

  static const struct {
    const char *Name;
    ULONG Id;
  } pkgs[] = {
    {"MICROSOFT_AUTHENTICATION_PACKAGE_V1_0", 1},
    {"MSV1_0", 1},
    {"Negotiate", 2},
    {"NEGOEXTS", 2},
    {"Kerberos", 3},
    {"MICROSOFT_KERBEROS_NAME_A", 3},
    {"Schannel", 4},
    {"WDigest", 5},
    {"PKU2U", 6},
    {"CloudAP", 7},
    {"Livessp", 8},
  };

  for (ULONG i = 0; i < RTL_NUMBER_OF(pkgs); i++) {
    SIZE_T plen = strlen(pkgs[i].Name);
    if (plen == s->Length && !_strnicmp(s->Buffer, pkgs[i].Name, plen)) {
      *package = pkgs[i].Id;
      return STATUS_SUCCESS;
    }
  }
  return (NTSTATUS)0xC00000FEL /* STATUS_NO_SUCH_PACKAGE */;
}

NTSTATUS NTAPI LsaCallAuthenticationPackage(HANDLE handle, ULONG package,
                                            PVOID buffer, ULONG length,
                                            PVOID *ret, PULONG ret_length,
                                            PNTSTATUS protocol)
{
  (void)buffer;
  (void)length;
  if (!lsa_handle_valid(handle))
    return STATUS_INVALID_HANDLE;
  if (!package || package > 8)
    return (NTSTATUS)0xC00000FEL;
  if (ret)
    *ret = nullptr;
  if (ret_length)
    *ret_length = 0;
  if (protocol)
    *protocol = STATUS_SUCCESS;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI LsaLogonUser(HANDLE handle, PVOID origin, ULONG type,
                            ULONG package, PVOID info, ULONG length,
                            PVOID groups, PVOID source, PVOID *profile,
                            PULONG profile_length, PLUID logon_id,
                            PHANDLE token, PVOID quotas, PNTSTATUS sub_status)
{
  (void)origin;
  (void)type;
  (void)info;
  (void)length;
  (void)groups;
  (void)source;
  if (!lsa_handle_valid(handle))
    return STATUS_INVALID_HANDLE;
  if (!package || package > 8 || !token || !logon_id)
    return STATUS_INVALID_PARAMETER;

  if (sub_status)
    *sub_status = STATUS_SUCCESS;

  ULONG64 luid_val = SepAllocateLuid();
  logon_id->LowPart = (ULONG)luid_val;
  logon_id->HighPart = (LONG)(luid_val >> 32);

  PTOKEN primary = SepReferencePrimaryToken(PsCurrentProcess());
  if (!primary)
    return STATUS_NO_TOKEN;

  NTSTATUS status = STATUS_SUCCESS;
  PTOKEN copy = SepDuplicate(primary, TokenPrimary, SecurityImpersonation,
                             FALSE, &status);
  ObDereferenceObject(primary);
  if (!NT_SUCCESS(status))
    return status;

  status = ObInsertObject(copy, TOKEN_ALL_ACCESS, 0, token);
  if (!NT_SUCCESS(status))
    return status;

  if (profile && profile_length) {
    PVOID buf = ExAllocatePool2(POOL_FLAG_PAGED, 64,
                                KI_TAG('L', 's', 'a', 'R'));
    if (buf) {
      memset(buf, 0, 64);
      *profile = buf;
      *profile_length = 64;
    }
    else {
      *profile = nullptr;
      *profile_length = 0;
    }
  }
  if (quotas)
    memset(quotas, 0, 48);

  return STATUS_SUCCESS;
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

AUTO_EXPAND_PUSH_LOCK *NTAPI ExAllocateAutoExpandPushLock(ULONG flags)
{
  ULONG pool_flags = (flags & 1u) ? POOL_FLAG_NON_PAGED : POOL_FLAG_PAGED;
  AUTO_EXPAND_PUSH_LOCK *lock = ExAllocatePool2(
      pool_flags, sizeof(*lock), KI_TAG('E', 'x', 'A', 'e'));
  if (lock)
    ExInitializeAutoExpandPushLock(lock, flags);
  return lock;
}

void NTAPI ExFreeAutoExpandPushLock(AUTO_EXPAND_PUSH_LOCK *lock)
{
  if (!lock)
    return;
  ExCleanupAutoExpandPushLock(lock);
  ExFreePool(lock);
}

SIZE_T NTAPI ExSizeOfAutoExpandPushLock(ULONG flags)
{
  SIZE_T extra = (flags & 1u) ? 0u : sizeof(ULONG_PTR);
  return sizeof(AUTO_EXPAND_PUSH_LOCK) + extra;
}

typedef struct _EM_RULE_NOTIF {
  struct _EM_RULE_NOTIF *Next;
  GUID Rule;
  PVOID Callback;
  PVOID Context;
} EM_RULE_NOTIF;

typedef struct _EM_ENTRY_REG {
  struct _EM_ENTRY_REG *Next;
  PVOID Provider;
  PVOID Entries;
  ULONG Count;
} EM_ENTRY_REG;

static KSPIN_LOCK g_em_lock;
static EM_RULE_NOTIF *g_em_notifs;
static EM_ENTRY_REG *g_em_entries;

NTSTATUS NTAPI EmpProviderRegister(PVOID driver, PVOID entries,
                                   ULONG entry_count, PVOID callbacks,
                                   ULONG callback_count, PVOID *handle)
{
  return EmProviderRegister(driver, entries, entry_count, callbacks,
                            callback_count, handle);
}

NTSTATUS NTAPI EmProviderRegisterEntry(PVOID provider, PVOID entries,
                                       ULONG count, PVOID *entry_handle)
{
  if (!provider || !entries || !count || !entry_handle)
    return STATUS_INVALID_PARAMETER;
  EM_ENTRY_REG *reg = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*reg),
                                      KI_TAG('E', 'M', 'e', 'n'));
  if (!reg)
    return STATUS_INSUFFICIENT_RESOURCES;
  reg->Provider = provider;
  reg->Entries = entries;
  reg->Count = count;
  KIRQL irql;
  KeAcquireSpinLock(&g_em_lock, &irql);
  reg->Next = g_em_entries;
  g_em_entries = reg;
  KeReleaseSpinLock(&g_em_lock, irql);
  *entry_handle = reg;
  return STATUS_SUCCESS;
}

void NTAPI EmProviderDeregisterEntry(PVOID entry_handle)
{
  if (!entry_handle)
    return;
  EM_ENTRY_REG *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_em_lock, &irql);
  for (EM_ENTRY_REG **pp = &g_em_entries; *pp; pp = &(*pp)->Next) {
    if (*pp == entry_handle) {
      found = *pp;
      *pp = found->Next;
      break;
    }
  }
  KeReleaseSpinLock(&g_em_lock, irql);
  if (found)
    ExFreePool(found);
}

NTSTATUS NTAPI EmClientRuleRegisterNotification(const GUID *rule,
                                                PVOID callback, PVOID context,
                                                PVOID *handle)
{
  if (!rule || !callback || !handle)
    return STATUS_INVALID_PARAMETER;
  EM_RULE_NOTIF *n = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*n),
                                     KI_TAG('E', 'M', 'n', 'f'));
  if (!n)
    return STATUS_INSUFFICIENT_RESOURCES;
  n->Rule = *rule;
  n->Callback = callback;
  n->Context = context;
  KIRQL irql;
  KeAcquireSpinLock(&g_em_lock, &irql);
  n->Next = g_em_notifs;
  g_em_notifs = n;
  KeReleaseSpinLock(&g_em_lock, irql);
  *handle = n;
  return STATUS_SUCCESS;
}

void NTAPI EmClientRuleDeregisterNotification(PVOID handle)
{
  if (!handle)
    return;
  EM_RULE_NOTIF *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_em_lock, &irql);
  for (EM_RULE_NOTIF **pp = &g_em_notifs; *pp; pp = &(*pp)->Next) {
    if (*pp == handle) {
      found = *pp;
      *pp = found->Next;
      break;
    }
  }
  KeReleaseSpinLock(&g_em_lock, irql);
  if (found)
    ExFreePool(found);
}
