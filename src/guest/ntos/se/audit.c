#include "se.h"
#include <mime/ntse.h>

/*
 * access checks against the access information of a token instead of the token, the audit records drivers build and
 * send, and the token queries left. mime keeps no security event log, so a record that passes the checks windows
 * makes is accepted and goes nowhere, as on a machine whose audit policy leaves its subcategory off.
 */
#define STATUS_BUFFER_TOO_SMALL_ ((NTSTATUS)0xC0000023L)
#define STATUS_NOT_SUPPORTED_ ((NTSTATUS)0xC00000BBL)
#define STATUS_NOT_IMPLEMENTED_ ((NTSTATUS)0xC0000002L)
#define TOKEN_FROM_ACCESS_SIZE 0x5C8
#define TOKEN_FROM_ACCESS_MAGIC KI_TAG('S', 'e', 'A', 'I')
#define SE_TAG KI_TAG('S', 'e', 'A', 'c')

NTSTATUS NTAPI NtQuerySecurityAttributesToken(HANDLE handle, PUNICODE_STRING names, ULONG count, PVOID info,
                                              ULONG length, PULONG returned);
void SepTokenGrant(PTOKEN token, const void *sd, const ULONG *mapping, ACCESS_MASK *by_list, ACCESS_MASK *granted,
                   BOOLEAN *security, BOOLEAN *ownership);

/* TOKEN_ACCESS_INFORMATION of the wdk. */
typedef struct {
    ULONG SidCount;
    SID_AND_ATTRIBUTES *SidAttr;
    ULONG_PTR Hash[32];
} SID_HASH;

typedef struct {
    SID_HASH *SidHash;
    SID_HASH *RestrictedSidHash;
    TOKEN_PRIVILEGES *Privileges;
    LUID AuthenticationId;
    ULONG TokenType;
    ULONG ImpersonationLevel;
    ULONG MandatoryPolicy;
    ULONG Flags;
    ULONG AppContainerNumber;
    PSID PackageSid;
    SID_HASH *CapabilitiesHash;
    PSID TrustLevelSid;
    PVOID SecurityAttributes;
} ACCESS_INFO;

/* what SeTokenFromAccessInformation leaves in the caller's token buffer: the information it stands for. */
typedef struct {
    ULONG Magic;
    const ACCESS_INFO *Info;
} ACCESS_TOKEN_STUB;

static BOOLEAN copy_groups(const SID_HASH *hash, SEP_GROUP **out, ULONG *count)
{
    *out = nullptr;
    *count = 0;
    if (!hash || !hash->SidCount)
        return TRUE;
    SEP_GROUP *g = ExAllocatePool2(POOL_FLAG_NON_PAGED, hash->SidCount * sizeof(SEP_GROUP), SE_TAG);
    if (!g)
        return FALSE;
    for (ULONG i = 0; i < hash->SidCount; i++) {
        ULONG length = SepSidLength(hash->SidAttr[i].Sid);
        memcpy(g[i].Sid, hash->SidAttr[i].Sid, length <= SEP_SID_MAX ? length : SEP_SID_MAX);
        g[i].Attributes = hash->SidAttr[i].Attributes;
    }
    *out = g;
    *count = hash->SidCount;
    return TRUE;
}

static void free_token(PTOKEN t)
{
    if (!t)
        return;
    if (t->Groups)
        ExFreePoolWithTag(t->Groups, SE_TAG);
    if (t->Restricted)
        ExFreePoolWithTag(t->Restricted, SE_TAG);
    if (t->Capabilities)
        ExFreePoolWithTag(t->Capabilities, SE_TAG);
    ExFreePoolWithTag(t, SE_TAG);
}

/* SepTokenFromAccessInformation: a token of the sids, privileges and kind the information describes. */
static PTOKEN token_from(const ACCESS_INFO *info)
{
    PTOKEN t = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*t), SE_TAG);
    if (!t)
        return nullptr;
    if (!copy_groups(info->SidHash, &t->Groups, &t->GroupCount) ||
        !copy_groups(info->RestrictedSidHash, &t->Restricted, &t->RestrictedCount) ||
        !copy_groups(info->CapabilitiesHash, &t->Capabilities, &t->CapabilityCount)) {
        free_token(t);
        return nullptr;
    }
    t->AuthenticationId = (ULONG64)(ULONG)info->AuthenticationId.LowPart | (ULONG64)info->AuthenticationId.HighPart << 32;
    t->Type = info->TokenType;
    t->ImpersonationLevel = info->ImpersonationLevel;
    t->MandatoryPolicy = info->MandatoryPolicy;
    t->Flags = info->Flags;
    t->LowboxNumber = info->AppContainerNumber;
    t->IntegrityIndex = -1;
    for (ULONG i = 0; i < t->GroupCount; i++)
        if (t->Groups[i].Attributes & SE_GROUP_INTEGRITY)
            t->IntegrityIndex = (LONG)i;
    if (info->PackageSid && SepSidLength(info->PackageSid) <= SEP_SID_MAX)
        memcpy(t->AppContainerSid, info->PackageSid, SepSidLength(info->PackageSid));
    if (info->Privileges)
        for (ULONG i = 0; i < info->Privileges->PrivilegeCount; i++) {
            const LUID_AND_ATTRIBUTES *p = &info->Privileges->Privileges[i];
            if (p->Luid.HighPart || p->Luid.LowPart >= 64)
                continue;
            t->Present |= 1ull << p->Luid.LowPart;
            if (p->Attributes & SE_PRIVILEGE_ENABLED)
                t->Enabled |= 1ull << p->Luid.LowPart;
        }
    return t;
}

static const ACCESS_INFO *info_of(PACCESS_TOKEN token)
{
    const ACCESS_TOKEN_STUB *stub = token;
    return stub && stub->Magic == TOKEN_FROM_ACCESS_MAGIC ? stub->Info : nullptr;
}

static BOOLEAN check_from(PSECURITY_DESCRIPTOR descriptor, const ACCESS_INFO *primary, const ACCESS_INFO *client,
                          ACCESS_MASK desired, ACCESS_MASK previous, PPRIVILEGE_SET *privileges,
                          PGENERIC_MAPPING mapping, KPROCESSOR_MODE mode, PACCESS_MASK granted, PNTSTATUS status)
{
    SECURITY_SUBJECT_CONTEXT subject = {};
    subject.PrimaryToken = primary ? token_from(primary) : nullptr;
    subject.ClientToken = client ? token_from(client) : nullptr;
    subject.ImpersonationLevel = client ? client->ImpersonationLevel : 0;
    BOOLEAN ok;
    if ((primary && !subject.PrimaryToken) || (client && !subject.ClientToken)) {
        *granted = 0;
        *status = STATUS_INSUFFICIENT_RESOURCES;
        ok = FALSE;
    } else {
        ok = SeAccessCheck(descriptor, &subject, TRUE, desired, previous, privileges, mapping, mode, granted, status);
    }
    free_token(subject.PrimaryToken);
    free_token(subject.ClientToken);
    return ok;
}

BOOLEAN NTAPI SeAccessCheckFromState(PSECURITY_DESCRIPTOR descriptor, PVOID primary, PVOID client,
                                     ACCESS_MASK desired, ACCESS_MASK previous, PPRIVILEGE_SET *privileges,
                                     PGENERIC_MAPPING mapping, KPROCESSOR_MODE mode, PACCESS_MASK granted,
                                     PNTSTATUS status)
{
    return check_from(descriptor, primary, client, desired, previous, privileges, mapping, mode, granted, status);
}

/* the tokens are those SeTokenFromAccessInformation made. */
BOOLEAN NTAPI SeAccessCheckFromStateEx(PSECURITY_DESCRIPTOR descriptor, PACCESS_TOKEN primary, PACCESS_TOKEN client,
                                       ACCESS_MASK desired, ACCESS_MASK previous, PPRIVILEGE_SET *privileges,
                                       PGENERIC_MAPPING mapping, KPROCESSOR_MODE mode, PACCESS_MASK granted,
                                       PNTSTATUS status)
{
    return check_from(descriptor, info_of(primary), info_of(client), desired, previous, privileges, mapping, mode,
                      granted, status);
}

NTSTATUS NTAPI SeTokenFromAccessInformation(PVOID info, PACCESS_TOKEN token, ULONG length, PULONG required)
{
    if (length < TOKEN_FROM_ACCESS_SIZE) {
        *required = TOKEN_FROM_ACCESS_SIZE;
        return STATUS_BUFFER_TOO_SMALL_;
    }
    memset(token, 0, TOKEN_FROM_ACCESS_SIZE);
    ((ACCESS_TOKEN_STUB *)token)->Magic = TOKEN_FROM_ACCESS_MAGIC;
    ((ACCESS_TOKEN_STUB *)token)->Info = info;
    return STATUS_SUCCESS;
}

ULONG NTAPI SeTokenImpersonationLevel(PACCESS_TOKEN token)
{
    return ((PTOKEN)token)->ImpersonationLevel;
}

/* through a kernel handle to the token, as the service reads it. */
NTSTATUS NTAPI SeQuerySecurityAttributesToken(PACCESS_TOKEN token, PUNICODE_STRING names, ULONG count, PVOID buffer,
                                              ULONG length, PULONG returned)
{
    HANDLE handle;
    NTSTATUS status = ObOpenObjectByPointer(token, OBJ_KERNEL_HANDLE, nullptr, TOKEN_QUERY, SeTokenObjectType,
                                            KernelMode, &handle);
    if (!NT_SUCCESS(status))
        return status;
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE mode = thread->PreviousMode;
    thread->PreviousMode = KernelMode;
    status = NtQuerySecurityAttributesToken(handle, names, count, buffer, length, returned);
    thread->PreviousMode = mode;
    ObCloseHandle(handle, KernelMode);
    return status;
}

/* ---------------------------------------------------------------- audit records */

enum {
    AdtNone = 0, AdtString, AdtFileSpec, AdtUlong, AdtSid, AdtLogonId, AdtNoLogonId, AdtAccessMask, AdtPrivs,
    AdtObjectTypes, AdtHexUlong, AdtPtr, AdtTime, AdtGuid, AdtLuid, AdtHexInt64, AdtStringList, AdtSidList,
    AdtDuration, AdtUserAccountControl, AdtNoUac, AdtMessage, AdtDateTime, AdtSockAddr, AdtSD, AdtLogonHours,
    AdtLogonIdNoSid, AdtUlongNoConv, AdtSockAddrNoPort, AdtAccessReason, AdtStagingReason, AdtResourceAttribute,
    AdtClaims, AdtLogonIdAsSid, AdtMultiSzString, AdtLogonIdEx,
};

/* SeSetAuditParameter: the entry of the index takes the value, or the address of it, and its length. */
NTSTATUS NTAPI SeSetAuditParameter(PSE_ADT_PARAMETER_ARRAY parameters, ULONG type, ULONG index, PVOID data)
{
    if (!parameters)
        return STATUS_INVALID_PARAMETER;
    SE_ADT_PARAMETER_ARRAY_ENTRY *e = &parameters->Parameters[index];
    ULONG length = 0;
    switch (type) {
    case AdtNone:
    case AdtNoLogonId:
        break;
    case AdtString:
    case AdtFileSpec:
    case AdtMultiSzString:
        length = *(PUSHORT)data + 16;
        e->Address = data;
        break;
    case AdtUlong:
    case AdtHexUlong:
    case AdtUlongNoConv:
    case AdtMessage:
        e->Data[0] = *(PULONG)data;
        length = 4;
        break;
    case AdtSid:
        length = 8 + 4 * (ULONG)((PUCHAR)data)[1];
        e->Address = data;
        break;
    case AdtLogonId:
    case AdtTime:
    case AdtLuid:
    case AdtHexInt64:
    case AdtDuration:
    case AdtDateTime:
    case AdtLogonIdEx:
    case AdtLogonIdNoSid:
        e->Data[0] = *(PULONG64)data;
        length = 8;
        break;
    case AdtAccessMask:
    case AdtObjectTypes:
    case AdtStringList:
    case AdtSidList:
    case AdtUserAccountControl:
    case AdtNoUac:
        return STATUS_NOT_IMPLEMENTED_;
    case AdtPrivs:
        length = data ? (*(PULONG)data ? 12 * *(PULONG)data + 8 : 8) : 0;
        e->Address = data;
        break;
    case AdtPtr:
        e->Data[0] = (ULONG_PTR)data;
        length = 8;
        break;
    case AdtGuid:
        length = 16;
        e->Address = data;
        break;
    case AdtSockAddr:
    case AdtSockAddrNoPort:
        length = *(PUSHORT)data == 23 ? 28 : *(PUSHORT)data == 33 ? 14 : 16;
        e->Address = data;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }
    e->Type = type;
    e->Length = length;
    return STATUS_SUCCESS;
}

#define SEP_AUDIT_SUBCAT_BASE 100u
#define SEP_AUDIT_SUBCAT_COUNT 60u
#define SEP_AUDIT_RING_SIZE 64u
#define SEP_AUDIT_TAG KI_TAG('S', 'e', 'A', 'u')

typedef struct _SEP_AUDIT_RECORD {
  ULONGLONG Timestamp;
  ULONG Subcategory;
  ULONG EventId;
  ULONG Flags;
  BOOLEAN Success;
  BOOLEAN HasTransaction;
  HANDLE ProcessId;
  HANDLE ThreadId;
  PVOID Object;
  HANDLE Handle;
  GUID TransactionId;
} SEP_AUDIT_RECORD;

static UCHAR g_audit_policy[SEP_AUDIT_SUBCAT_COUNT];
static KSPIN_LOCK g_audit_lock;
static SEP_AUDIT_RECORD *g_audit_ring;
static ULONG g_audit_ring_head;
static volatile LONG64 g_audit_event_count;
static volatile LONG g_fips_selftest_count;
static volatile ULONG g_fips_selftest_algorithms;
static volatile BOOLEAN g_fips_selftest_passed;

void SepSetAuditPolicySubcategory(ULONG subcategory, UCHAR policy)
{
  if (subcategory < SEP_AUDIT_SUBCAT_BASE ||
      subcategory >= SEP_AUDIT_SUBCAT_BASE + SEP_AUDIT_SUBCAT_COUNT)
    return;
  __atomic_store_n(&g_audit_policy[subcategory - SEP_AUDIT_SUBCAT_BASE],
                   policy & 3u, __ATOMIC_RELEASE);
}

BOOLEAN SepAuditSubcategoryEnabled(ULONG subcategory, BOOLEAN success,
                                   BOOLEAN failure, PACCESS_TOKEN token)
{
  (void)token;
  if (subcategory < SEP_AUDIT_SUBCAT_BASE ||
      subcategory >= SEP_AUDIT_SUBCAT_BASE + SEP_AUDIT_SUBCAT_COUNT)
    return FALSE;

  UCHAR policy = __atomic_load_n(
    &g_audit_policy[subcategory - SEP_AUDIT_SUBCAT_BASE], __ATOMIC_ACQUIRE);
  UCHAR mask = (UCHAR)((success ? 1u : 0u) | (failure ? 2u : 0u));
  return (policy & mask) != 0;
}

void SepAuditRecordEvent(ULONG subcategory, ULONG event_id, BOOLEAN success,
                         PVOID object, HANDLE handle, const GUID *transaction,
                         ULONG flags)
{
  __atomic_add_fetch(&g_audit_event_count, 1, __ATOMIC_RELAXED);

  SEP_AUDIT_RECORD *ring = __atomic_load_n(&g_audit_ring, __ATOMIC_ACQUIRE);
  if (!ring && KeGetCurrentIrql() <= DISPATCH_LEVEL) {
    SEP_AUDIT_RECORD *fresh = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, SEP_AUDIT_RING_SIZE * sizeof(*fresh),
      SEP_AUDIT_TAG);
    if (fresh) {
      SEP_AUDIT_RECORD *expected = nullptr;
      if (__atomic_compare_exchange_n(&g_audit_ring, &expected, fresh, FALSE,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        ring = fresh;
      }
      else {
        ExFreePoolWithTag(fresh, SEP_AUDIT_TAG);
        ring = expected;
      }
    }
  }
  if (!ring)
    return;

  ULONGLONG now = KeQueryInterruptTime();
  PEPROCESS proc = PsCurrentProcess();
  PETHREAD thr = PsCurrentThread();
  KIRQL irql;
  KeAcquireSpinLock(&g_audit_lock, &irql);
  ULONG idx = g_audit_ring_head++ & (SEP_AUDIT_RING_SIZE - 1u);
  SEP_AUDIT_RECORD *rec = &ring[idx];
  rec->Timestamp = now;
  rec->Subcategory = subcategory;
  rec->EventId = event_id;
  rec->Flags = flags;
  rec->Success = success != 0;
  rec->HasTransaction = transaction != nullptr;
  rec->ProcessId = proc ? proc->UniqueProcessId : nullptr;
  rec->ThreadId = thr ? thr->Cid.UniqueThread : nullptr;
  rec->Object = object;
  rec->Handle = handle;
  if (transaction)
    rec->TransactionId = *transaction;
  else
    memset(&rec->TransactionId, 0, sizeof(rec->TransactionId));
  KeReleaseSpinLock(&g_audit_lock, irql);
}

NTSTATUS NTAPI SeReportSecurityEventWithSubCategory(
  ULONG flags, PUNICODE_STRING source, PSID user,
  PSE_ADT_PARAMETER_ARRAY parameters, ULONG subcategory)
{
  (void)user;
  if (flags || !source || !source->Buffer || !source->Length || !parameters ||
      subcategory - 100 > 0x3B || parameters->ParameterCount > 0x1C ||
      !(parameters->Type & 0x18))
    return STATUS_INVALID_PARAMETER;
  if (KeGetCurrentIrql() >= DISPATCH_LEVEL)
    return STATUS_NOT_SUPPORTED_;

  BOOLEAN success = (parameters->Type & 0x08) != 0;
  if (SepAuditSubcategoryEnabled(subcategory, success, !success, nullptr))
    SepAuditRecordEvent(subcategory, parameters->AuditId, success, source,
                        nullptr, nullptr, parameters->Flags);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SeReportSecurityEvent(ULONG flags, PUNICODE_STRING source,
                                     PSID user,
                                     PSE_ADT_PARAMETER_ARRAY parameters)
{
  (void)user;
  if (flags || !source || !source->Buffer || !source->Length || !parameters ||
      parameters->ParameterCount > 0x1C)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

void NTAPI SeOpenObjectAuditAlarm(PUNICODE_STRING type, PVOID object,
                                  PUNICODE_STRING name,
                                  PSECURITY_DESCRIPTOR sd, PACCESS_STATE state,
                                  BOOLEAN created, BOOLEAN granted,
                                  KPROCESSOR_MODE mode,
                                  PBOOLEAN generate_on_close)
{
  (void)type;
  (void)object;
  (void)name;
  (void)sd;
  (void)state;
  (void)created;
  (void)granted;
  (void)mode;
  if (generate_on_close)
    *generate_on_close = FALSE;
}

void NTAPI SeOpenObjectAuditAlarmForNonObObject(
  PUNICODE_STRING type, PVOID object, PUNICODE_STRING name,
  PSECURITY_DESCRIPTOR sd, PACCESS_STATE state, BOOLEAN created,
  BOOLEAN granted, KPROCESSOR_MODE mode, PBOOLEAN generate_on_close)
{
  (void)type;
  (void)object;
  (void)name;
  (void)sd;
  (void)state;
  (void)created;
  (void)granted;
  (void)mode;
  if (generate_on_close)
    *generate_on_close = FALSE;
}

void NTAPI SeAuditFipsCryptoSelftests(BOOLEAN success, ULONG algorithms)
{
  __atomic_add_fetch(&g_fips_selftest_count, 1, __ATOMIC_RELAXED);
  __atomic_store_n(&g_fips_selftest_algorithms, algorithms, __ATOMIC_RELAXED);
  __atomic_store_n(&g_fips_selftest_passed, success != 0, __ATOMIC_RELEASE);

  if (!success ||
      SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_BASE, success, !success,
                                 nullptr)) {
    SepAuditRecordEvent(SEP_AUDIT_SUBCAT_BASE, success ? 0x13C5u : 0x13C6u,
                        success, nullptr, nullptr, nullptr, algorithms);
  }
}

#define SE_AUDIT_PRIVILEGE_ 21

static NTSTATUS audit_copy_in(KPROCESSOR_MODE mode, void *dst, const void *src,
                              SIZE_T len)
{
  if (!len)
    return STATUS_SUCCESS;
  if (mode == UserMode)
    return KiCopyFromUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS audit_copy_out(KPROCESSOR_MODE mode, void *dst, const void *src,
                               SIZE_T len)
{
  if (!len)
    return STATUS_SUCCESS;
  if (mode == UserMode)
    return KiCopyToUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static BOOLEAN audit_has_privilege(KPROCESSOR_MODE mode)
{
  if (mode == KernelMode)
    return TRUE;
  PTOKEN primary = SepReferencePrimaryToken(PsCurrentProcess());
  if (!primary)
    return FALSE;
  ExAcquireFastMutex(&SeLock);
  BOOLEAN held = (primary->Present & primary->Enabled &
                  (1ull << SE_AUDIT_PRIVILEGE_)) != 0;
  ExReleaseFastMutex(&SeLock);
  ObDereferenceObject(primary);
  return held;
}

static NTSTATUS audit_probe_string(KPROCESSOR_MODE mode, PUNICODE_STRING str,
                                   BOOLEAN required)
{
  if (!str)
    return required ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
  UNICODE_STRING u;
  NTSTATUS status = audit_copy_in(mode, &u, str, sizeof(u));
  if (!NT_SUCCESS(status))
    return status;
  if (u.Length & 1)
    return STATUS_INVALID_PARAMETER;
  if (u.Length && !u.Buffer)
    return STATUS_INVALID_PARAMETER;
  if (mode == UserMode && u.Length && !KiIsUserRange(u.Buffer, u.Length))
    return STATUS_ACCESS_VIOLATION;
  return STATUS_SUCCESS;
}

static NTSTATUS audit_probe_privileges(KPROCESSOR_MODE mode, PPRIVILEGE_SET set,
                                       BOOLEAN required)
{
  if (!set)
    return required ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
  ULONG head[2];
  NTSTATUS status = audit_copy_in(mode, head, set, sizeof(head));
  if (!NT_SUCCESS(status))
    return status;
  if (head[0] > SEP_MAX_GROUPS)
    return STATUS_INVALID_PARAMETER;
  if (head[0]) {
    SIZE_T bytes = (SIZE_T)head[0] * sizeof(LUID_AND_ATTRIBUTES);
    if (mode == UserMode && !KiIsUserRange((const UCHAR *)set + 8, bytes))
      return STATUS_ACCESS_VIOLATION;
    LUID_AND_ATTRIBUTES tail;
    status = audit_copy_in(
      mode, &tail,
      (const UCHAR *)set + 8 + (SIZE_T)(head[0] - 1) * sizeof(tail),
      sizeof(tail));
    if (!NT_SUCCESS(status))
      return status;
  }
  return STATUS_SUCCESS;
}

static NTSTATUS audit_check_token(HANDLE client_token)
{
  PTOKEN token = nullptr;
  NTSTATUS status =
    SepReferenceTokenByHandle(client_token, TOKEN_QUERY, &token, nullptr);
  if (!NT_SUCCESS(status))
    return status;
  ExAcquireFastMutex(&SeLock);
  if (token->Type == TokenImpersonation &&
      token->ImpersonationLevel < SecurityIdentification)
    status = STATUS_BAD_IMPERSONATION_LEVEL;
  ExReleaseFastMutex(&SeLock);
  ObDereferenceObject(token);
  return status;
}

NTSTATUS NTAPI NtCloseObjectAuditAlarm(PUNICODE_STRING subsystem_name,
                                       PVOID handle_id,
                                       BOOLEAN generate_on_close)
{
  (void)handle_id;
  (void)generate_on_close;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!audit_has_privilege(mode))
    return STATUS_PRIVILEGE_NOT_HELD;
  return audit_probe_string(mode, subsystem_name, TRUE);
}

NTSTATUS NTAPI NtDeleteObjectAuditAlarm(PUNICODE_STRING subsystem_name,
                                        PVOID handle_id,
                                        BOOLEAN generate_on_close)
{
  (void)handle_id;
  (void)generate_on_close;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!audit_has_privilege(mode))
    return STATUS_PRIVILEGE_NOT_HELD;
  return audit_probe_string(mode, subsystem_name, TRUE);
}

NTSTATUS NTAPI NtOpenObjectAuditAlarm(
  PUNICODE_STRING subsystem_name, PVOID handle_id,
  PUNICODE_STRING object_type_name, PUNICODE_STRING object_name,
  PSECURITY_DESCRIPTOR security_descriptor, HANDLE client_token,
  ACCESS_MASK desired_access, ACCESS_MASK granted_access,
  PPRIVILEGE_SET privileges, BOOLEAN object_creation, BOOLEAN access_granted,
  PBOOLEAN generate_on_close)
{
  (void)handle_id;
  (void)desired_access;
  (void)granted_access;
  (void)object_creation;
  (void)access_granted;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!audit_has_privilege(mode))
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!generate_on_close)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = audit_probe_string(mode, subsystem_name, TRUE);
  if (NT_SUCCESS(status))
    status = audit_probe_string(mode, object_type_name, FALSE);
  if (NT_SUCCESS(status))
    status = audit_probe_string(mode, object_name, FALSE);
  if (NT_SUCCESS(status))
    status = audit_probe_privileges(mode, privileges, FALSE);
  if (!NT_SUCCESS(status))
    return status;

  if (security_descriptor) {
    SD_BLOB *sd = nullptr;
    status = SeSdCapture(security_descriptor, mode, &sd);
    if (!NT_SUCCESS(status))
      return status;
    SeSdDereference(sd);
  }

  status = audit_check_token(client_token);
  if (!NT_SUCCESS(status))
    return status;

  BOOLEAN gen = FALSE;
  return audit_copy_out(mode, generate_on_close, &gen, sizeof(gen));
}

NTSTATUS NTAPI NtPrivilegeObjectAuditAlarm(
  PUNICODE_STRING subsystem_name, PVOID handle_id, HANDLE client_token,
  ACCESS_MASK desired_access, PPRIVILEGE_SET privileges,
  BOOLEAN access_granted)
{
  (void)handle_id;
  (void)desired_access;
  (void)access_granted;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!audit_has_privilege(mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  NTSTATUS status = audit_probe_string(mode, subsystem_name, TRUE);
  if (NT_SUCCESS(status))
    status = audit_probe_privileges(mode, privileges, TRUE);
  if (!NT_SUCCESS(status))
    return status;
  return audit_check_token(client_token);
}

NTSTATUS NTAPI NtPrivilegedServiceAuditAlarm(
  PUNICODE_STRING subsystem_name, PUNICODE_STRING service_name,
  HANDLE client_token, PPRIVILEGE_SET privileges, BOOLEAN access_granted)
{
  (void)access_granted;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!audit_has_privilege(mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  NTSTATUS status = audit_probe_string(mode, subsystem_name, TRUE);
  if (NT_SUCCESS(status))
    status = audit_probe_string(mode, service_name, FALSE);
  if (NT_SUCCESS(status))
    status = audit_probe_privileges(mode, privileges, TRUE);
  if (!NT_SUCCESS(status))
    return status;
  return audit_check_token(client_token);
}

void NTAPI SePrivilegeObjectAuditAlarm(
  HANDLE handle, PSECURITY_SUBJECT_CONTEXT subject_security_context,
  ACCESS_MASK desired_access, PPRIVILEGE_SET privileges,
  BOOLEAN access_granted, KPROCESSOR_MODE current_mode)
{
  if (current_mode == KernelMode)
    return;
  if (!subject_security_context || !privileges || !privileges->PrivilegeCount)
    return;

  PACCESS_TOKEN token = SeQuerySubjectContextToken(subject_security_context);
  if (!SepAuditSubcategoryEnabled(130u, access_granted, !access_granted, token))
    return;

  SepAuditRecordEvent(130u, 0x1242u, access_granted,
                      subject_security_context->ProcessAuditId, handle,
                      nullptr, desired_access);
}

BOOLEAN NTAPI SeIsParentOfChildAppContainer(PSID parent_sid, PSID child_sid)
{
  if (!parent_sid || !child_sid)
    return FALSE;
  const UCHAR *p = (const UCHAR *)parent_sid;
  const UCHAR *c = (const UCHAR *)child_sid;
  if (p[0] != 1 || c[0] != 1 || p[1] != 8 || c[1] != 12)
    return FALSE;
  if (p[2] || p[3] || p[4] || p[5] || p[6] || p[7] != 15)
    return FALSE;
  if (c[2] || c[3] || c[4] || c[5] || c[6] || c[7] != 15)
    return FALSE;
  const ULONG *psub = (const ULONG *)(p + 8);
  const ULONG *csub = (const ULONG *)(c + 8);
  if (psub[0] != 2 || csub[0] != 2)
    return FALSE;
  return memcmp(psub, csub, 8 * sizeof(ULONG)) == 0;
}

#define SEP_AUDIT_SUBCAT_HANDLE_CLOSE 123u
#define SEP_AUDIT_SUBCAT_CVE 100u

void NTAPI SeCloseObjectAuditAlarm(PVOID object, HANDLE handle,
                                   BOOLEAN perform_action)
{
  if (!perform_action)
    return;

  SECURITY_SUBJECT_CONTEXT subject = {};
  SeCaptureSubjectContext(&subject);
  PACCESS_TOKEN token = SeQuerySubjectContextToken(&subject);
  if (SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_HANDLE_CLOSE, TRUE, FALSE,
                                 token)) {
    SepAuditRecordEvent(SEP_AUDIT_SUBCAT_HANDLE_CLOSE, 0x1232u, TRUE, object,
                        handle, nullptr, 0);
  }
  SeReleaseSubjectContext(&subject);
}

void NTAPI SeCloseObjectAuditAlarmForNonObObject(
  PUNICODE_STRING subsystem_name, PVOID handle_id,
  PSECURITY_SUBJECT_CONTEXT subject, BOOLEAN perform_action)
{
  if (!perform_action)
    return;

  PACCESS_TOKEN token = subject ? SeQuerySubjectContextToken(subject) : nullptr;
  if (SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_HANDLE_CLOSE, TRUE, FALSE,
                                 token)) {
    SepAuditRecordEvent(SEP_AUDIT_SUBCAT_HANDLE_CLOSE, 0x1232u, TRUE,
                        subsystem_name, (HANDLE)handle_id, nullptr, 0);
  }
}

static const GUID g_se_cve_provider_guid = {
  0x85a62a0d, 0x7e17, 0x485f, {0x9d, 0x4f, 0x74, 0x9a, 0x28, 0x71, 0x93, 0xa6}
};

NTSTATUS NTAPI SeEtwWriteKMCveEvent(PCUNICODE_STRING cve_id,
                                    PCUNICODE_STRING additional_details)
{
  if (!cve_id)
    return STATUS_INVALID_PARAMETER;

  ULONG detail_len = additional_details ? additional_details->Length : 0;
  SepAuditRecordEvent(SEP_AUDIT_SUBCAT_CVE, 0x1380u, TRUE, cve_id->Buffer,
                      nullptr, nullptr,
                      ((ULONG)cve_id->Length << 16) | detail_len);
  EtwWriteProviderEvent(&g_se_cve_provider_guid);
  return STATUS_SUCCESS;
}
