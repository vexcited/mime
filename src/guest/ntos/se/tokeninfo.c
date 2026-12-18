/*
 * access token system services: opening, querying, setting, copying, filtering, adjusting privileges and groups,
 * thread identity and the token of a new process.
 */
#include "se.h"

#define TAG_OUT KI_TAG('S', 'e', 'Q', 'r')
#define STATUS_CANT_DISABLE_MANDATORY ((NTSTATUS)0xC000005DL)

enum {
    TokenUser = 1,
    TokenGroups,
    TokenPrivileges,
    TokenOwner,
    TokenPrimaryGroup,
    TokenDefaultDacl,
    TokenSource,
    TokenType,
    TokenImpersonationLevel,
    TokenStatistics,
    TokenRestrictedSids,
    TokenSessionId,
    TokenGroupsAndPrivileges,
    TokenSessionReference,
    TokenSandBoxInert,
    TokenAuditPolicy,
    TokenOrigin,
    TokenElevationType,
    TokenLinkedToken,
    TokenElevation,
    TokenHasRestrictions,
    TokenAccessInformation,
    TokenVirtualizationAllowed,
    TokenVirtualizationEnabled,
    TokenIntegrityLevel,
    TokenUIAccess,
    TokenMandatoryPolicy,
    TokenLogonSid,
    TokenIsAppContainer,
    TokenCapabilities,
    TokenAppContainerSid,
    TokenAppContainerNumber,
    TokenUserClaimAttributes,
    TokenDeviceClaimAttributes,
    TokenRestrictedUserClaimAttributes,
    TokenRestrictedDeviceClaimAttributes,
    TokenDeviceGroups,
    TokenRestrictedDeviceGroups,
    TokenSecurityAttributes,
    TokenIsRestricted,
    TokenProcessTrustLevel,
    TokenPrivateNameSpace,
    TokenSingletonAttributes,
    TokenBnoIsolation,
    TokenChildProcessFlags,
    TokenIsLessPrivilegedAppContainer,
    TokenIsSandboxed,
    TokenIsAppSilo,
};

/* ------------------------------------------------------------------ the caller's memory */

static NTSTATUS read_from(KPROCESSOR_MODE mode, void *dst, const void *src, SIZE_T length)
{
    if (!length)
        return STATUS_SUCCESS;
    if (mode == UserMode)
        return KiCopyFromUser(dst, src, length);
    memcpy(dst, src, length);
    return STATUS_SUCCESS;
}

static NTSTATUS read_caller(void *dst, const void *src, SIZE_T length)
{
    if (!length)
        return STATUS_SUCCESS;
    if (KeGetPreviousMode() == UserMode)
        return KiCopyFromUser(dst, src, length);
    memcpy(dst, src, length);
    return STATUS_SUCCESS;
}

static NTSTATUS write_caller(void *dst, const void *src, SIZE_T length)
{
    if (!length)
        return STATUS_SUCCESS;
    if (KeGetPreviousMode() == UserMode)
        return KiCopyToUser(dst, src, length);
    memcpy(dst, src, length);
    return STATUS_SUCCESS;
}

static NTSTATUS write_length(PULONG returned, ULONG value)
{
    return write_caller(returned, &value, sizeof(value));
}

/* validates a caller sid. sid must hold SEP_SID_MAX bytes. */
static NTSTATUS capture_sid_from(KPROCESSOR_MODE mode, const void *user, UCHAR *sid)
{
    UCHAR header[2];
    NTSTATUS status = read_from(mode, header, user, 2);
    if (!NT_SUCCESS(status))
        return status;
    if (header[1] > 15)
        return STATUS_INVALID_SID;
    status = read_from(mode, sid, user, 8 + 4 * (SIZE_T)header[1]);
    if (!NT_SUCCESS(status))
        return status;
    return SepSidValid(sid, 8 + 4 * (SIZE_T)header[1]) ? STATUS_SUCCESS : STATUS_INVALID_SID;
}

/* a caller TOKEN_GROUPS as groups. free the array with ExFreePool. */
static NTSTATUS capture_groups_from(KPROCESSOR_MODE mode, const void *user, SEP_GROUP **out, ULONG *count)
{
    *out = nullptr;
    *count = 0;
    if (!user)
        return STATUS_SUCCESS;
    ULONG n;
    NTSTATUS status = read_from(mode, &n, user, sizeof(n));
    if (!NT_SUCCESS(status) || !n)
        return status;
    if (n > SEP_MAX_GROUPS)
        return STATUS_INVALID_PARAMETER;
    SEP_GROUP *groups = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)n * sizeof(SEP_GROUP), KI_TAG('S', 'e', 'G', 'p'));
    if (!groups)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (ULONG i = 0; i < n && NT_SUCCESS(status); i++) {
        struct {
            const void *Sid;
            ULONG Attributes;
        } entry;
        status = read_from(mode, &entry, (const UCHAR *)user + 8 + 16 * (SIZE_T)i, sizeof(entry));
        if (!NT_SUCCESS(status))
            break;
        status = capture_sid_from(mode, entry.Sid, groups[i].Sid);
        if (NT_SUCCESS(status) && (entry.Attributes & SE_GROUP_INVALID_BITS))
            status = STATUS_INVALID_PARAMETER;
        groups[i].Attributes = entry.Attributes;
    }
    if (!NT_SUCCESS(status)) {
        ExFreePool(groups);
        return status;
    }
    *out = groups;
    *count = n;
    return STATUS_SUCCESS;
}

/* a caller TOKEN_PRIVILEGES: the luids, of which only the low part counts, and the attributes. */
static NTSTATUS capture_privileges_from(KPROCESSOR_MODE mode, const void *user, ULONG **luids, ULONG **attributes,
                                       ULONG *count)
{
    *luids = *attributes = nullptr;
    *count = 0;
    if (!user)
        return STATUS_SUCCESS;
    ULONG n;
    NTSTATUS status = read_from(mode, &n, user, sizeof(n));
    if (!NT_SUCCESS(status) || !n)
        return status;
    if (n > SEP_MAX_GROUPS)
        return STATUS_INVALID_PARAMETER;
    ULONG *l = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)n * 8, KI_TAG('S', 'e', 'P', 'v'));
    if (!l)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (ULONG i = 0; i < n && NT_SUCCESS(status); i++) {
        ULONG entry[3];
        status = read_from(mode, entry, (const UCHAR *)user + 4 + 12 * (SIZE_T)i, sizeof(entry));
        l[i] = entry[1] ? ~0u : entry[0];
        l[n + i] = entry[2];
    }
    if (!NT_SUCCESS(status)) {
        ExFreePool(l);
        return status;
    }
    *luids = l;
    *attributes = l + n;
    *count = n;
    return STATUS_SUCCESS;
}

static NTSTATUS capture_sid(const void *user, UCHAR *sid)
{
    return capture_sid_from(KeGetPreviousMode(), user, sid);
}

static NTSTATUS capture_groups(const void *user, SEP_GROUP **out, ULONG *count)
{
    return capture_groups_from(KeGetPreviousMode(), user, out, count);
}

static NTSTATUS capture_privileges(const void *user, ULONG **luids, ULONG **attributes, ULONG *count)
{
    return capture_privileges_from(KeGetPreviousMode(), user, luids, attributes, count);
}

/* ------------------------------------------------------------------ opening */

NTSTATUS NTAPI NtOpenProcessTokenEx(HANDLE process_handle, ACCESS_MASK access, ULONG attributes, PHANDLE token_handle)
{
    PEPROCESS process;
    NTSTATUS status = PsReferenceProcessHandle(process_handle, PROCESS_QUERY_LIMITED_INFORMATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    PTOKEN t = SepReferencePrimaryToken(process);
    ObDereferenceObject(process);
    if (!t)
        return STATUS_NO_TOKEN;
    return SepOpenToken(t, access, attributes, FALSE, token_handle);
}

NTSTATUS NTAPI NtOpenProcessToken(HANDLE process, ACCESS_MASK access, PHANDLE token)
{
    return NtOpenProcessTokenEx(process, access, 0, token);
}

static NTSTATUS assign_impersonation_security(PTOKEN token, PTOKEN primary,
                                              BOOLEAN open_as_self)
{
  static const UCHAR restricted_sid[12] = {
    1, 1, 0, 0, 0, 0, 0, 5, 12, 0, 0, 0
  };
  UCHAR primary_user[SEP_SID_MAX];
  UCHAR client_user[SEP_SID_MAX];
  UCHAR client_ac[SEP_SID_MAX];
  UCHAR primary_ac[SEP_SID_MAX];
  BOOLEAN has_primary_user = FALSE;
  BOOLEAN has_client_user = FALSE;
  BOOLEAN has_client_ac = FALSE;
  BOOLEAN has_primary_ac = FALSE;
  BOOLEAN restricted = FALSE;

  ExAcquireFastMutex(&SeLock);
  if (primary && primary->GroupCount) {
    memcpy(primary_user, primary->Groups[0].Sid,
           SepSidLength(primary->Groups[0].Sid));
    has_primary_user = TRUE;
  }
  if (token->GroupCount) {
    memcpy(client_user, token->Groups[0].Sid,
           SepSidLength(token->Groups[0].Sid));
    has_client_user = TRUE;
  }
  if (token->Flags & TOKEN_LOWBOX) {
    memcpy(client_ac, token->AppContainerSid,
           SepSidLength(token->AppContainerSid));
    has_client_ac = TRUE;
  }
  if (primary && (primary->Flags & TOKEN_LOWBOX)) {
    if (!has_client_ac || !SepSidEqual(primary->AppContainerSid, client_ac)) {
      memcpy(primary_ac, primary->AppContainerSid,
             SepSidLength(primary->AppContainerSid));
      has_primary_ac = TRUE;
    }
  }
  restricted = (primary && primary->RestrictedCount) || token->RestrictedCount;
  ExReleaseFastMutex(&SeLock);

  SD_ACE aces[7];
  ULONG count = 0;
  if (has_primary_user)
    aces[count++] = (SD_ACE){0, TOKEN_ALL_ACCESS, primary_user};
  if (has_client_user)
    aces[count++] = (SD_ACE){0, TOKEN_ALL_ACCESS, client_user};
  aces[count++] = (SD_ACE){0, TOKEN_ALL_ACCESS, SeSidAdministrators};
  aces[count++] = (SD_ACE){0, TOKEN_ALL_ACCESS, SeSidSystem};
  if (has_client_ac)
    aces[count++] = (SD_ACE){0, TOKEN_ALL_ACCESS, client_ac};
  if (has_primary_ac)
    aces[count++] = (SD_ACE){0, TOKEN_ALL_ACCESS, primary_ac};
  if (restricted)
    aces[count++] = (SD_ACE){0, TOKEN_ALL_ACCESS, restricted_sid};

  SD_BLOB *dacl_sd = nullptr;
  NTSTATUS status = SeSdBuild(nullptr, nullptr, 0, aces, count, &dacl_sd);
  if (!NT_SUCCESS(status))
    return status;

  PTOKEN subject = open_as_self ? SepReferencePrimaryToken(PsCurrentProcess())
                                : SepReferenceEffectiveToken(PsCurrentThread());
  SD_BLOB *final_sd = nullptr;
  status = SeSdAssignForToken(
    dacl_sd, SeTokenObjectType->Init.GenericMapping, KernelMode,
    subject ? subject : token, &final_sd);
  if (subject)
    ObDereferenceObject(subject);
  SeSdDereference(dacl_sd);
  if (!NT_SUCCESS(status))
    return status;

  ObAttachSecurity(token, final_sd);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtOpenThreadTokenEx(HANDLE thread_handle, ACCESS_MASK access,
                                   BOOLEAN open_as_self, ULONG attributes,
                                   PHANDLE token_handle)
{
  PETHREAD thread;
  ACCESS_MASK granted;
  NTSTATUS status = ObReferenceHandle(
    thread_handle, PsThreadTypeObject, KeGetPreviousMode(),
    (PVOID *)&thread, &granted);
  if (!NT_SUCCESS(status))
    return status;
  if (!(granted & THREAD_QUERY_LIMITED_INFORMATION)) {
    ObDereferenceObject(thread);
    return STATUS_ACCESS_DENIED;
  }

  PTOKEN t = nullptr;
  PTOKEN primary = nullptr;
  BOOLEAN copy_on_open = FALSE;
  BOOLEAN effective_only = FALSE;
  ULONG level = 0;

  ExAcquireFastMutex(&SeLock);
  t = thread->ImpersonationToken;
  if (!t) {
    status = STATUS_NO_TOKEN;
  }
  else if (thread->ImpersonationLevel == SecurityAnonymous) {
    status = STATUS_CANT_OPEN_ANONYMOUS;
  }
  else {
    copy_on_open = thread->CopyOnOpen;
    level = thread->ImpersonationLevel;
    effective_only = thread->EffectiveOnly;
    ObReferenceObject(t);
    if (copy_on_open) {
      primary = ((PEPROCESS)thread->Tcb.Process)->Token;
      if (primary)
        ObReferenceObject(primary);
    }
  }
  ExReleaseFastMutex(&SeLock);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(thread);
    return status;
  }

  if (copy_on_open) {
    PTOKEN dup = nullptr;
    ExAcquireFastMutex(&SeLock);
    dup = SepDuplicate(t, TokenImpersonation, level, effective_only, &status);
    ExReleaseFastMutex(&SeLock);
    if (dup)
      status = assign_impersonation_security(dup, primary, open_as_self);
    if (NT_SUCCESS(status) && dup) {
      PTOKEN old = nullptr;
      ExAcquireFastMutex(&SeLock);
      if (thread->ImpersonationToken == t && thread->CopyOnOpen) {
        ObReferenceObject(dup);
        thread->ImpersonationToken = dup;
        thread->CopyOnOpen = FALSE;
        old = t;
      }
      ExReleaseFastMutex(&SeLock);
      if (old)
        ObDereferenceObject(old);
      ObDereferenceObject(t);
      t = dup;
    }
    else if (dup) {
      ObDereferenceObject(dup);
    }
  }

  if (primary)
    ObDereferenceObject(primary);
  ObDereferenceObject(thread);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(t);
    return status;
  }
  return SepOpenToken(t, access, attributes, open_as_self, token_handle);
}

NTSTATUS NTAPI NtOpenThreadToken(HANDLE thread, ACCESS_MASK access, BOOLEAN open_as_self, PHANDLE token)
{
    return NtOpenThreadTokenEx(thread, access, open_as_self, 0, token);
}

/* ------------------------------------------------------------------ copies and filters */

NTSTATUS NTAPI NtAllocateLocallyUniqueId(PLUID luid)
{
    ULONG64 value = SepAllocateLuid();
    return write_caller(luid, &value, sizeof(value));
}

static BOOLEAN same_groups(const SEP_GROUP *a, const SEP_GROUP *b, ULONG count)
{
  for (ULONG i = 0; i < count; i++) {
    BOOLEAN found = FALSE;
    ULONG attr = a[i].Attributes;
    UCHAR sub_count = a[i].Sid[1];
    UCHAR auth = a[i].Sid[7];
    for (ULONG j = 0; j < count && !found; j++) {
      if (b[j].Attributes == attr && b[j].Sid[1] == sub_count &&
          b[j].Sid[7] == auth && SepSidEqual(a[i].Sid, b[j].Sid))
        found = TRUE;
    }
    if (!found)
      return FALSE;
  }
  return TRUE;
}

/*
 * NtCompareTokens: whether two tokens give their holders the same rights, which is when the user, the groups with their
 * attributes, the restricting sids and the privileges with their states are the same, whatever the order of the lists.
 */
NTSTATUS NTAPI NtCompareTokens(HANDLE first_handle, HANDLE second_handle, PBOOLEAN equal)
{
    if (!equal)
        return STATUS_INVALID_PARAMETER;
    PTOKEN first = nullptr, second = nullptr;
    NTSTATUS status = SepReferenceTokenByHandle(first_handle, TOKEN_QUERY, &first, nullptr);
    if (NT_SUCCESS(status))
        status = SepReferenceTokenByHandle(second_handle, TOKEN_QUERY, &second, nullptr);
    BOOLEAN same = FALSE;
    if (NT_SUCCESS(status)) {
        ExAcquireFastMutex(&SeLock);
        same = first->GroupCount == second->GroupCount && first->RestrictedCount == second->RestrictedCount &&
               first->Present == second->Present && first->Enabled == second->Enabled &&
               (first->Flags & TOKEN_IS_RESTRICTED) == (second->Flags & TOKEN_IS_RESTRICTED) &&
               same_groups(first->Groups, second->Groups, first->GroupCount) &&
               same_groups(first->Restricted, second->Restricted, first->RestrictedCount);
        ExReleaseFastMutex(&SeLock);
        status = write_caller(equal, &same, sizeof(same));
    }
    if (first)
        ObDereferenceObject(first);
    if (second)
        ObDereferenceObject(second);
    return status;
}

NTSTATUS NTAPI NtDuplicateToken(HANDLE token_handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                BOOLEAN effective_only, ULONG type, PHANDLE new_token)
{
    if (KeGetPreviousMode() == UserMode && type != TokenPrimary && type != TokenImpersonation)
        return STATUS_INVALID_PARAMETER;
    OBJECT_ATTRIBUTES oa = {};
    BOOLEAN qos_present = FALSE;
    struct {
        ULONG Length, Level;
        UCHAR Tracking, Effective;
    } qos = {};
    if (attributes) {
        NTSTATUS status = read_caller(&oa, attributes, sizeof(oa));
        if (!NT_SUCCESS(status))
            return status;
        if (oa.SecurityQualityOfService) {
            status = read_caller(&qos, oa.SecurityQualityOfService, sizeof(qos));
            if (!NT_SUCCESS(status))
                return status;
            if (qos.Length != 12 || qos.Tracking >= 2)
                return STATUS_INVALID_PARAMETER;
            if (qos.Level > SecurityDelegation)
                return STATUS_BAD_IMPERSONATION_LEVEL;
            qos_present = TRUE;
        }
    }
    PTOKEN source;
    ACCESS_MASK granted;
    NTSTATUS status = SepReferenceTokenByHandle(token_handle, TOKEN_DUPLICATE, &source, &granted);
    if (!NT_SUCCESS(status))
        return status;
    PTOKEN dup = nullptr;
    ExAcquireFastMutex(&SeLock);
    ULONG level = qos_present ? qos.Level : source->ImpersonationLevel;
    if (source->Type == TokenImpersonation &&
        ((type == TokenImpersonation && level > source->ImpersonationLevel) ||
         (type == TokenPrimary && source->ImpersonationLevel < SecurityImpersonation)))
        status = STATUS_BAD_IMPERSONATION_LEVEL;
    else
        dup = SepDuplicate(source, type, level, effective_only, &status);
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(source);
    if (!dup)
        return status;
    /* the copy has the descriptor its maker offered, else its own default; the process that runs with it can open it. */
    status = SepAssignTokenSecurity(dup, &oa, FALSE);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(dup);
        return status;
    }
    return SepInsertToken(dup, access ? access : granted, oa.Attributes & OBJ_INHERIT, new_token);
}

/* ------------------------------------------------------------------ app containers */

#define SEP_LOWBOX_MAX 256u
#define TAG_LOWBOX KI_TAG('S', 'e', 'L', 'b')

static UCHAR (*g_lowbox_sids)[SEP_SID_MAX];
static ULONG g_lowbox_count;
static const UCHAR g_zero_pad[256];

static ULONG lowbox_number(const UCHAR *package)
{
  if (!g_lowbox_sids) {
    g_lowbox_sids = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)SEP_LOWBOX_MAX * SEP_SID_MAX, TAG_LOWBOX);
    if (!g_lowbox_sids)
      return 0;
  }
  for (ULONG i = 0; i < g_lowbox_count; i++) {
    if (g_lowbox_sids[i][1] == package[1] &&
        SepSidEqual(g_lowbox_sids[i], package))
      return i + 1;
  }
  if (g_lowbox_count == SEP_LOWBOX_MAX)
    return 0;
  memcpy(g_lowbox_sids[g_lowbox_count], package, SepSidLength(package));
  return ++g_lowbox_count;
}

/* S-1-15-2 and eight sub authorities, or twelve for a child of a package; S-1-15-3 for a capability. */
static BOOLEAN sid_is_package(const UCHAR *sid)
{
    return sid[7] == 15 && !sid[2] && !sid[3] && !sid[4] && !sid[5] && !sid[6] && (sid[1] == 8 || sid[1] == 12) &&
           ((const ULONG *)(sid + 8))[0] == 2;
}

static BOOLEAN sid_is_capability(const UCHAR *sid)
{
    return sid[7] == 15 && !sid[2] && !sid[3] && !sid[4] && !sid[5] && !sid[6] && sid[1] >= 2 &&
           ((const ULONG *)(sid + 8))[0] == 3;
}

/*
 * a copy of a token that acts inside an app container, for the package with the capabilities. the handles are of
 * the directories windows keeps the container's names in, which do not exist here, so they are read and ignored.
 */
NTSTATUS NTAPI NtCreateLowBoxToken(PHANDLE new_token, HANDLE token_handle, ACCESS_MASK access,
                                   POBJECT_ATTRIBUTES attributes, PVOID package_sid, ULONG capability_count,
                                   PVOID capabilities, ULONG handle_count, PHANDLE handles)
{
    if (!package_sid)
        return STATUS_INVALID_PARAMETER;
    if ((handle_count != 0) != (handles != nullptr) || (capability_count != 0) != (capabilities != nullptr))
        return STATUS_INVALID_PARAMETER_MIX;
    if (capability_count > SEP_MAX_GROUPS || handle_count > 0x10)
        return STATUS_INVALID_PARAMETER;
    OBJECT_ATTRIBUTES oa = {};
    NTSTATUS status = attributes ? read_caller(&oa, attributes, sizeof(oa)) : STATUS_SUCCESS;
    if (!NT_SUCCESS(status))
        return status;
    HANDLE copies[0x10];
    if (handle_count) {
        status = read_caller(copies, handles, handle_count * sizeof(HANDLE));
        if (!NT_SUCCESS(status))
            return status;
    }
    PTOKEN source;
    ACCESS_MASK granted;
    status = SepReferenceTokenByHandle(token_handle, TOKEN_DUPLICATE, &source, &granted);
    if (!NT_SUCCESS(status))
        return status;
    UCHAR package[SEP_SID_MAX];
    SEP_GROUP *caps = nullptr;
    status = capture_sid(package_sid, package);
    if (NT_SUCCESS(status) && !sid_is_package(package))
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status) && source->Type != TokenPrimary && source->ImpersonationLevel < SecurityImpersonation)
        status = STATUS_BAD_IMPERSONATION_LEVEL;
    if (NT_SUCCESS(status) && capability_count) {
        caps = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)capability_count * sizeof(SEP_GROUP), KI_TAG('S', 'e', 'C', 'p'));
        if (!caps)
            status = STATUS_INSUFFICIENT_RESOURCES;
    }
    for (ULONG i = 0; NT_SUCCESS(status) && i < capability_count; i++) {
        struct {
            const void *Sid;
            ULONG Attributes;
        } entry;
        status = read_caller(&entry, (const UCHAR *)capabilities + 16 * (SIZE_T)i, sizeof(entry));
        if (NT_SUCCESS(status))
            status = capture_sid(entry.Sid, caps[i].Sid);
        if (NT_SUCCESS(status) && (!sid_is_capability(caps[i].Sid) || (entry.Attributes & SE_GROUP_INVALID_BITS)))
            status = STATUS_INVALID_PARAMETER;
        /* no duplicates. */
        for (ULONG j = 0; NT_SUCCESS(status) && j < i; j++)
            if (SepSidEqual(caps[i].Sid, caps[j].Sid))
                status = STATUS_INVALID_PARAMETER;
        caps[i].Attributes = entry.Attributes;
    }
    PTOKEN t = nullptr;
    if (NT_SUCCESS(status)) {
        ExAcquireFastMutex(&SeLock);
        t = SepDuplicate(source, source->Type, source->ImpersonationLevel, FALSE, &status);
        if (t) {
            ULONG number = lowbox_number(package);
            if (!number) {
                status = STATUS_INSUFFICIENT_RESOURCES;
            } else {
                t->Flags |= TOKEN_LOWBOX;
                t->LowboxNumber = number;
                memcpy(t->AppContainerSid, package, SepSidLength(package));
                if (t->Capabilities)
                    ExFreePool(t->Capabilities);
                t->Capabilities = caps;
                t->CapabilityCount = capability_count;
                caps = nullptr;
                t->ParentTokenId = source->TokenId;
            }
        }
        ExReleaseFastMutex(&SeLock);
    }
    if (caps)
        ExFreePool(caps);
    ObDereferenceObject(source);
    if (t && !NT_SUCCESS(status)) {
        ObDereferenceObject(t);
        t = nullptr;
    }
    if (!t)
        return status;
    SepAddPackageToDefaultList(t);
    status = SepAssignTokenSecurity(t, &oa, FALSE);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(t);
        return status;
    }
    return SepInsertToken(t, access ? access : granted, oa.Attributes & OBJ_INHERIT, new_token);
}

NTSTATUS NTAPI NtFilterToken(HANDLE token_handle, ULONG flags, PVOID sids_to_disable, PVOID privileges_to_delete,
                             PVOID restricted_sids, PHANDLE new_token)
{
    SEP_GROUP *disable = nullptr, *restricting = nullptr;
    ULONG disable_count = 0, restrict_count = 0, delete_count = 0, *luids = nullptr, *attributes;
    NTSTATUS status = capture_groups(sids_to_disable, &disable, &disable_count);
    if (NT_SUCCESS(status))
        status = capture_privileges(privileges_to_delete, &luids, &attributes, &delete_count);
    if (NT_SUCCESS(status))
        status = capture_groups(restricted_sids, &restricting, &restrict_count);
    /* a restricting sid has no attributes of its own. */
    for (ULONG i = 0; NT_SUCCESS(status) && i < restrict_count; i++)
        if (restricting[i].Attributes)
            status = STATUS_INVALID_PARAMETER;
    PTOKEN source = nullptr, filtered = nullptr;
    if (NT_SUCCESS(status))
        status = SepReferenceTokenByHandle(token_handle, TOKEN_DUPLICATE, &source, nullptr);
    if (NT_SUCCESS(status)) {
        for (ULONG i = 0; i < restrict_count; i++) {
            /* packages and capabilities cannot be restricting sids. */
            ULONG first = restricting[i].Sid[1] ? ((ULONG *)(restricting[i].Sid + 8))[0] : 0;
            if (restricting[i].Sid[7] == 15 && restricting[i].Sid[1] && (first == 2 || first == 3))
                status = STATUS_INVALID_PARAMETER;
        }
    }
    if (NT_SUCCESS(status)) {
        ExAcquireFastMutex(&SeLock);
        status = SepFilter(source, flags, disable_count, disable, delete_count, luids, restrict_count, restricting,
                           &filtered);
        PTOKEN process_token = PsCurrentProcess()->Token;
        if (NT_SUCCESS(status) && (flags & SANDBOX_INERT) && process_token && SepIsSystemToken(process_token))
            filtered->Flags |= TOKEN_SANDBOX_INERT;
        ExReleaseFastMutex(&SeLock);
    }
    if (source)
        ObDereferenceObject(source);
    if (disable)
        ExFreePool(disable);
    if (restricting)
        ExFreePool(restricting);
    if (luids)
        ExFreePool(luids);
    if (!NT_SUCCESS(status))
        return status;
    status = SepAssignTokenSecurity(filtered, nullptr, FALSE);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(filtered);
        return status;
    }
    return SepInsertToken(filtered, TOKEN_ALL_ACCESS, 0, new_token);
}

/* NtFilterToken for a driver: kernel structures in, the filtered token object out, no handle. */
NTSTATUS NTAPI SeFilterToken(PVOID existing, ULONG flags, PVOID sids_to_disable, PVOID privileges_to_delete,
                             PVOID restricted_sids, PVOID *filtered_token)
{
    *filtered_token = nullptr;
    SEP_GROUP *disable = nullptr, *restricting = nullptr;
    ULONG disable_count = 0, restrict_count = 0, delete_count = 0, *luids = nullptr, *attributes;
    NTSTATUS status = capture_groups_from(KernelMode, restricted_sids, &restricting, &restrict_count);
    for (ULONG i = 0; NT_SUCCESS(status) && i < restrict_count; i++)
        if (restricting[i].Attributes)
            status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status))
        status = capture_groups_from(KernelMode, sids_to_disable, &disable, &disable_count);
    if (NT_SUCCESS(status))
        status = capture_privileges_from(KernelMode, privileges_to_delete, &luids, &attributes, &delete_count);
    PTOKEN filtered = nullptr;
    if (NT_SUCCESS(status)) {
        ExAcquireFastMutex(&SeLock);
        status = SepFilter(existing, flags, disable_count, disable, delete_count, luids, restrict_count, restricting,
                           &filtered);
        ExReleaseFastMutex(&SeLock);
    }
    if (disable)
        ExFreePool(disable);
    if (restricting)
        ExFreePool(restricting);
    if (luids)
        ExFreePool(luids);
    if (!NT_SUCCESS(status))
        return status;
    status = SepAssignTokenSecurity(filtered, nullptr, FALSE);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(filtered);
        return status;
    }
    *filtered_token = filtered;
    return STATUS_SUCCESS;
}

/*
 * NtCreateToken: makes a token from nothing, for the service control manager and logon code. it needs
 * SeCreateTokenPrivilege enabled. the user comes first, then the groups, and a group with SE_GROUP_INTEGRITY is the
 * label. the owner must be the user or a group that may own, the primary group one of the token's sids.
 */
NTSTATUS NTAPI NtCreateToken(PHANDLE token_handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, ULONG type,
                             PLUID authentication_id, PLARGE_INTEGER expiration, PVOID user, PVOID groups,
                             PVOID privileges, PVOID owner, PVOID primary_group, PVOID default_dacl, PVOID source)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    if (type != TokenPrimary && type != TokenImpersonation)
        return STATUS_BAD_TOKEN_TYPE;
    if (!user || !groups || !privileges || !primary_group || !source || !authentication_id)
        return STATUS_INVALID_PARAMETER;
    if (!SepSinglePrivilegeCheck(SE_CREATE_TOKEN_PRIVILEGE, mode))
        return STATUS_PRIVILEGE_NOT_HELD;
    OBJECT_ATTRIBUTES oa = {};
    ULONG level = SecurityImpersonation;
    NTSTATUS status = STATUS_SUCCESS;
    if (attributes) {
        status = read_caller(&oa, attributes, sizeof(oa));
        if (NT_SUCCESS(status) && oa.SecurityQualityOfService) {
            struct {
                ULONG Length, Level;
                UCHAR Tracking, Effective;
            } qos;
            status = read_caller(&qos, oa.SecurityQualityOfService, sizeof(qos));
            if (NT_SUCCESS(status) && qos.Level > SecurityDelegation)
                status = STATUS_BAD_IMPERSONATION_LEVEL;
            level = qos.Level;
        }
    }
    UCHAR source_copy[16], primary[SEP_SID_MAX], owner_sid[SEP_SID_MAX];
    LUID luid = {};
    LARGE_INTEGER expires = {.QuadPart = 0x7FFFFFFFFFFFFFFFll};
    SEP_GROUP user_group = {}, *group_list = nullptr;
    ULONG group_count = 0, *luids = nullptr, *privilege_attributes = nullptr, privilege_count = 0;
    BOOLEAN has_owner = FALSE;
    PUCHAR dacl = nullptr;
    ULONG dacl_size = 0;
    if (NT_SUCCESS(status))
        status = read_caller(source_copy, source, sizeof(source_copy));
    if (NT_SUCCESS(status))
        status = read_caller(&luid, authentication_id, sizeof(luid));
    if (NT_SUCCESS(status) && expiration)
        status = read_caller(&expires, expiration, sizeof(expires));
    if (NT_SUCCESS(status)) {
        struct {
            const void *Sid;
            ULONG Attributes;
        } entry;
        status = read_caller(&entry, user, sizeof(entry));
        if (NT_SUCCESS(status))
            status = capture_sid(entry.Sid, user_group.Sid);
    }
    if (NT_SUCCESS(status))
        status = capture_groups(groups, &group_list, &group_count);
    if (NT_SUCCESS(status))
        status = capture_privileges(privileges, &luids, &privilege_attributes, &privilege_count);
    if (NT_SUCCESS(status)) {
        const void *sid;
        status = read_caller(&sid, primary_group, sizeof(sid));
        if (NT_SUCCESS(status))
            status = capture_sid(sid, primary);
        if (status == STATUS_INVALID_SID)
            status = STATUS_INVALID_PRIMARY_GROUP;
    }
    if (NT_SUCCESS(status) && owner) {
        const void *sid;
        status = read_caller(&sid, owner, sizeof(sid));
        if (NT_SUCCESS(status) && sid) {
            status = capture_sid(sid, owner_sid);
            has_owner = NT_SUCCESS(status);
            if (status == STATUS_INVALID_SID)
                status = STATUS_INVALID_OWNER;
        }
    }
    if (NT_SUCCESS(status) && default_dacl) {
        const UCHAR *acl;
        status = read_caller(&acl, default_dacl, sizeof(acl));
        if (NT_SUCCESS(status) && acl) {
            USHORT size;
            status = read_caller(&size, acl + 2, sizeof(size));
            if (NT_SUCCESS(status) && (size < 8 || size > 0x8000))
                status = STATUS_INVALID_PARAMETER;
            if (NT_SUCCESS(status)) {
                dacl = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('S', 'e', 'A', 'c'));
                status = dacl ? read_caller(dacl, acl, size) : STATUS_INSUFFICIENT_RESOURCES;
                dacl_size = size;
            }
        }
    }
    for (ULONG i = 0; NT_SUCCESS(status) && i < privilege_count; i++)
        if (luids[i] < SEP_PRIVILEGE_FIRST || luids[i] > SEP_PRIVILEGE_LAST || (privilege_attributes[i] & ~SE_PRIVILEGE_VALID))
            status = STATUS_INVALID_PARAMETER;
    PTOKEN t = nullptr;
    if (NT_SUCCESS(status)) {
        status = ObCreateObject(SeTokenObjectType, nullptr, KernelMode, sizeof(TOKEN), (PVOID *)&t);
        if (!NT_SUCCESS(status))
            t = nullptr;
    }
    if (t) {
        memset(t, 0, sizeof(*t));
        t->TokenId = SepAllocateLuid();
        t->ModifiedId = SepAllocateLuid();
        t->ExpirationTime = expires;
        t->IntegrityIndex = -1;
        t->DynamicCharged = 500;
        memcpy(t->Source, source_copy, sizeof(t->Source));
        t->AuthenticationId = ((ULONG64)(ULONG)luid.HighPart << 32) | luid.LowPart;
        SepLogonSessionReference(t->AuthenticationId);
        t->Type = type;
        t->ImpersonationLevel = type == TokenImpersonation ? level : 0;
        t->ElevationType = SEP_ELEVATION_DEFAULT;
        t->MandatoryPolicy = 1;
        t->Flags = TOKEN_VIRTUALIZE_ALLOWED | TOKEN_NOT_LOW;
        t->Groups = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)(group_count + 1) * sizeof(SEP_GROUP), KI_TAG('S', 'e', 'G', 'p'));
        if (!t->Groups)
            status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (NT_SUCCESS(status)) {
        t->GroupCount = group_count + 1;
        t->Groups[0] = user_group;
        if (group_count)
            memcpy(&t->Groups[1], group_list, (SIZE_T)group_count * sizeof(SEP_GROUP));
        t->OwnerIndex = 0;
        for (ULONG i = 1; i < t->GroupCount; i++) {
            if (t->Groups[i].Attributes & SE_GROUP_INTEGRITY) {
                t->IntegrityIndex = (LONG)i;
                if (!(t->Groups[i].Attributes & SE_GROUP_INTEGRITY_ENABLED))
                    t->Groups[i].Attributes |= SE_GROUP_INTEGRITY_ENABLED;
            }
        }
        if (has_owner) {
            ULONG i;
            for (i = 0; i < t->GroupCount; i++)
                if (SepSidEqual(owner_sid, t->Groups[i].Sid))
                    break;
            if (i < t->GroupCount && (i == 0 || (t->Groups[i].Attributes & SE_GROUP_OWNER)))
                t->OwnerIndex = i;
            else
                status = STATUS_INVALID_OWNER;
        }
        ULONG i;
        for (i = 0; i < t->GroupCount; i++)
            if (SepSidEqual(primary, t->Groups[i].Sid))
                break;
        if (i == t->GroupCount)
            status = STATUS_INVALID_PRIMARY_GROUP;
        memcpy(t->PrimaryGroup, primary, SepSidLength(primary));
        for (i = 0; i < privilege_count; i++) {
            ULONG64 bit = 1ull << luids[i];
            t->Present |= bit;
            if (privilege_attributes[i] & SE_PRIVILEGE_ENABLED)
                t->Enabled |= bit;
            if (privilege_attributes[i] & SE_PRIVILEGE_ENABLED_BY_DEFAULT)
                t->EnabledByDefault |= bit;
        }
        t->DefaultDacl = dacl;
        t->DefaultDaclSize = dacl_size;
        dacl = nullptr;
    }
    if (group_list)
        ExFreePool(group_list);
    if (luids)
        ExFreePool(luids);
    if (dacl)
        ExFreePool(dacl);
    if (!NT_SUCCESS(status)) {
        if (t)
            ObDereferenceObject(t);
        return status;
    }
    return SepInsertToken(t, access ? access : TOKEN_ALL_ACCESS, oa.Attributes & OBJ_INHERIT, token_handle);
}

/* ------------------------------------------------------------------ querying */

typedef struct OUTPUT {
    PUCHAR Data; /* NULL while only measuring. */
    ULONG_PTR Base;
    ULONG Size;
    ULONG Written; /* when the class writes less than the length it asks for. */
} OUTPUT;

static ULONG out_alloc(OUTPUT *o, ULONG bytes, ULONG alignment)
{
    ULONG at = (o->Size + alignment - 1) & ~(alignment - 1);
    o->Size = at + bytes;
    return at;
}

static void out_write(OUTPUT *o, ULONG at, const void *source, ULONG bytes)
{
    if (o->Data)
        memcpy(o->Data + at, source, bytes);
}

static void out_ulong(OUTPUT *o, ULONG at, ULONG value)
{
    out_write(o, at, &value, sizeof(value));
}

static void out_pointer(OUTPUT *o, ULONG at, ULONG target)
{
    ULONG_PTR p = o->Base + target;
    out_write(o, at, &p, sizeof(p));
}

/* a SID_AND_ATTRIBUTES entry, with the sid stored where the caller said. */
static void out_sid_entry(OUTPUT *o, ULONG entry, const void *sid, ULONG attributes)
{
    ULONG at = out_alloc(o, SepSidLength(sid), 4);
    out_write(o, at, sid, SepSidLength(sid));
    out_pointer(o, entry, at);
    out_ulong(o, entry + 8, attributes);
}

static void out_groups(OUTPUT *o, const SEP_GROUP *groups, ULONG count, ULONG start)
{
    ULONG head = out_alloc(o, 8 + 16 * (count - start), 8);
    out_ulong(o, head, count - start);
    /* an empty list asks for the eight bytes of its head and writes the count alone. */
    if (count == start)
        o->Written = 4;
    for (ULONG i = start; i < count; i++)
        out_sid_entry(o, head + 8 + 16 * (i - start), groups[i].Sid, groups[i].Attributes);
}

/* a pointer to a sid, or NULL, then the sid. */
static void out_sid_pointer(OUTPUT *o, const void *sid)
{
    ULONG head = out_alloc(o, 8, 8);
    if (sid) {
        ULONG at = out_alloc(o, SepSidLength(sid), 4);
        out_write(o, at, sid, SepSidLength(sid));
        out_pointer(o, head, at);
    }
}

/* the privileges as luid and attribute pairs in luid order. returns their count. */
static ULONG out_privilege_entries(OUTPUT *o, ULONG at, const TOKEN *t)
{
    ULONG n = 0;
    for (ULONG luid = SEP_PRIVILEGE_FIRST; luid <= SEP_PRIVILEGE_LAST; luid++) {
        if (!(t->Present & (1ull << luid)))
            continue;
        ULONG entry[3] = {luid, 0, ((t->Enabled >> luid) & 1 ? SE_PRIVILEGE_ENABLED : 0) |
                                       ((t->EnabledByDefault >> luid) & 1 ? SE_PRIVILEGE_ENABLED_BY_DEFAULT : 0)};
        out_write(o, at + 12 * n, entry, sizeof(entry));
        n++;
    }
    return n;
}

static void out_bytes_ulong(OUTPUT *o, ULONG value)
{
    out_ulong(o, out_alloc(o, 4, 4), value);
}

static void out_quad(OUTPUT *o, ULONG at, ULONG64 value)
{
    out_write(o, at, &value, sizeof(value));
}

/* the two numbers of the attribute every process token carries, TSA://ProcUnique: they tell tokens apart. */
static void proc_unique(const TOKEN *t, ULONG64 values[2])
{
    values[0] = 0x80 + (t->TokenId & 0x7F);
    values[1] = t->TokenId + 1;
}

static const WCHAR proc_unique_name[] = L"TSA://ProcUnique";

typedef struct SEP_ATTR_LIST SEP_ATTR_LIST;
static const SEP_ATTR_LIST *sep_token_attr_list(const TOKEN *t, ULONG which);
static ULONG sep_token_device_groups(const TOKEN *t, const SEP_GROUP **out);
static void out_attr_list(OUTPUT *o, const SEP_ATTR_LIST *list,
                          BOOLEAN with_proc_unique, const TOKEN *t);
static NTSTATUS query_sec_attrs_with_extra(PTOKEN token, PUNICODE_STRING names,
                                           ULONG count, PVOID info,
                                           ULONG length, PULONG returned);

/* a SID_AND_ATTRIBUTES_HASH: the count, the entries, a hash of the low byte of each last subauthority, the sids. */
static ULONG out_sid_hash(OUTPUT *o, const SEP_GROUP *groups, ULONG count)
{
    ULONG head = out_alloc(o, 0x110, 8);
    ULONG entries = out_alloc(o, 16 * count, 8);
    out_ulong(o, head, count);
    out_pointer(o, head + 8, entries);
    ULONG64 hash[32] = {};
    for (ULONG i = 0; i < count; i++) {
        const UCHAR *sid = groups[i].Sid;
        UCHAR low = sid[1] ? (UCHAR)((const ULONG *)(sid + 8))[sid[1] - 1] : 0;
        if (i < 64) {
            hash[low & 0xF] |= 1ull << i;
            hash[16 + (low >> 4)] |= 1ull << i;
        }
        out_sid_entry(o, entries + 16 * i, sid, groups[i].Attributes);
    }
    out_write(o, head + 0x10, hash, sizeof(hash));
    return head;
}

/*
 * TokenAccessInformation as windows 11 lays it out: the head, the hash of the groups with 0x30 bytes to spare
 * behind the sids, the empty hashes of the restricted sids and the capabilities, the security attributes as the kernel
 * links them, then the privileges.
 */
static void out_access_information(OUTPUT *o, const TOKEN *t)
{
    ULONG head = out_alloc(o, 0x58, 8);
    ULONG sids = out_sid_hash(o, t->Groups, t->GroupCount);
    out_alloc(o, 0x30, 4);
    ULONG restricted = out_sid_hash(o, t->Restricted, t->RestrictedCount);
    ULONG capabilities = out_sid_hash(o, t->Capabilities, t->CapabilityCount);
    /* one attribute: a list head, the attribute with its name and its two values, each on the lists of the other. */
    ULONG attributes = out_alloc(o, 0x140, 8);
    ULONG n = SepPrivilegeCount(t);
    ULONG privileges = out_alloc(o, 4 + 12 * n, 4);
    out_pointer(o, head, sids);
    out_pointer(o, head + 8, restricted);
    out_pointer(o, head + 0x10, privileges);
    out_write(o, head + 0x18, &t->AuthenticationId, 8);
    out_ulong(o, head + 0x20, t->Type);
    out_ulong(o, head + 0x24, t->ImpersonationLevel);
    out_ulong(o, head + 0x28, t->MandatoryPolicy);
    out_ulong(o, head + 0x2C, t->Flags & 0x3E00);
    out_ulong(o, head + 0x30, t->LowboxNumber);
    out_pointer(o, head + 0x40, capabilities);
    out_pointer(o, head + 0x50, attributes);
    ULONG64 values[2];
    proc_unique(t, values);
    ULONG a = attributes;
    out_quad(o, a, 1);
    out_pointer(o, a + 0x08, a + 0x30);
    out_pointer(o, a + 0x10, a + 0x30);
    out_pointer(o, a + 0x20, a + 0x20);
    out_pointer(o, a + 0x28, a + 0x20);
    out_pointer(o, a + 0x30, a + 0x08);
    out_pointer(o, a + 0x38, a + 0x08);
    out_quad(o, a + 0x50, 0x200020);
    out_pointer(o, a + 0x58, a + 0xA0);
    out_quad(o, a + 0x60, 0x4100000002ull);
    out_quad(o, a + 0x68, 0x200000000ull);
    out_pointer(o, a + 0x78, a + 0xC0);
    out_pointer(o, a + 0x80, a + 0x100);
    out_pointer(o, a + 0x90, a + 0x90);
    out_pointer(o, a + 0x98, a + 0x90);
    out_write(o, a + 0xA0, proc_unique_name, 0x20);
    out_pointer(o, a + 0xC0, a + 0x100);
    out_pointer(o, a + 0xC8, a + 0x78);
    out_quad(o, a + 0xE8, values[0]);
    out_pointer(o, a + 0x100, a + 0x78);
    out_pointer(o, a + 0x108, a + 0xC0);
    out_quad(o, a + 0x128, values[1]);
    out_ulong(o, privileges, n);
    out_privilege_entries(o, privileges + 4, t);
}

/*
 * NtQueryInformationToken in the 64-bit TOKEN_ layouts, with sizes matching windows byte for byte. call with the
 * lock held.
 */
static NTSTATUS query_fill(const TOKEN *t, ULONG klass, ULONG length, OUTPUT *o)
{
    ULONG at, n;
    switch (klass) {
    case TokenUser:
        at = out_alloc(o, 16, 8);
        out_sid_entry(o, at, t->Groups[0].Sid, t->Groups[0].Attributes);
        return STATUS_SUCCESS;
    case TokenGroups:
        out_groups(o, t->Groups, t->GroupCount, 1);
        return STATUS_SUCCESS;
    case TokenPrivileges:
        n = SepPrivilegeCount(t);
        at = out_alloc(o, n > 1 ? 4 + 12 * n : 16, 4);
        out_ulong(o, at, out_privilege_entries(o, at + 4, t));
        return STATUS_SUCCESS;
    case TokenOwner:
        out_sid_pointer(o, t->Groups[t->OwnerIndex].Sid);
        return STATUS_SUCCESS;
    case TokenPrimaryGroup:
        out_sid_pointer(o, t->PrimaryGroup);
        return STATUS_SUCCESS;
    case TokenDefaultDacl:
        at = out_alloc(o, 8, 8);
        if (t->DefaultDacl) {
            ULONG acl = out_alloc(o, t->DefaultDaclSize, 4);
            out_write(o, acl, t->DefaultDacl, t->DefaultDaclSize);
            out_pointer(o, at, acl);
        }
        return STATUS_SUCCESS;
    case TokenSource:
        out_write(o, out_alloc(o, 16, 8), t->Source, 16);
        return STATUS_SUCCESS;
    case TokenType:
        out_bytes_ulong(o, t->Type);
        return STATUS_SUCCESS;
    case TokenImpersonationLevel:
        if (t->Type != TokenImpersonation)
            return STATUS_INVALID_INFO_CLASS;
        out_bytes_ulong(o, t->ImpersonationLevel);
        return STATUS_SUCCESS;
    case TokenStatistics: {
        at = out_alloc(o, 56, 8);
        ULONG used = SepSidLength(t->PrimaryGroup) + (t->DefaultDacl ? t->DefaultDaclSize : 0);
        out_write(o, at, &t->TokenId, 8);
        out_write(o, at + 8, &t->AuthenticationId, 8);
        out_write(o, at + 16, &t->ExpirationTime, 8);
        out_ulong(o, at + 24, t->Type);
        out_ulong(o, at + 28, t->ImpersonationLevel);
        out_ulong(o, at + 32, t->DynamicCharged);
        out_ulong(o, at + 36, t->DynamicCharged > used ? t->DynamicCharged - used : 0);
        out_ulong(o, at + 40, t->GroupCount - 1);
        out_ulong(o, at + 44, SepPrivilegeCount(t));
        out_write(o, at + 48, &t->ModifiedId, 8);
        return STATUS_SUCCESS;
    }
    case TokenRestrictedSids:
        out_groups(o, t->Restricted, t->RestrictedCount, 0);
        return STATUS_SUCCESS;
    case TokenSessionId:
        out_bytes_ulong(o, t->SessionId);
        return STATUS_SUCCESS;
    case TokenGroupsAndPrivileges: {
        n = SepPrivilegeCount(t);
        at = out_alloc(o, 56, 8);
        /* the sids follow their entries without padding, with 0x30 bytes to spare, each array after the other. */
        ULONG sid_bytes = 16 * t->GroupCount + 0x30, restricted_bytes = 16 * t->RestrictedCount;
        for (ULONG i = 0; i < t->GroupCount; i++)
            sid_bytes += SepSidLength(t->Groups[i].Sid);
        for (ULONG i = 0; i < t->RestrictedCount; i++)
            restricted_bytes += SepSidLength(t->Restricted[i].Sid);
        ULONG sids = out_alloc(o, sid_bytes, 8);
        ULONG restricted = t->RestrictedCount ? out_alloc(o, restricted_bytes, 8) : 0;
        ULONG privileges = out_alloc(o, 12 * n, 4);
        out_ulong(o, at, t->GroupCount);
        out_ulong(o, at + 4, sid_bytes);
        out_pointer(o, at + 8, sids);
        out_ulong(o, at + 16, t->RestrictedCount);
        out_ulong(o, at + 20, restricted_bytes);
        if (t->RestrictedCount)
            out_pointer(o, at + 24, restricted);
        out_ulong(o, at + 32, n);
        out_ulong(o, at + 36, 12 * n);
        out_pointer(o, at + 40, privileges);
        out_write(o, at + 48, &t->AuthenticationId, 8);
        ULONG cursor = sids + 16 * t->GroupCount;
        for (ULONG i = 0; i < t->GroupCount; i++) {
            ULONG bytes = SepSidLength(t->Groups[i].Sid);
            out_pointer(o, sids + 16 * i, cursor);
            out_ulong(o, sids + 16 * i + 8, t->Groups[i].Attributes);
            out_write(o, cursor, t->Groups[i].Sid, bytes);
            cursor += bytes;
        }
        cursor = restricted + 16 * t->RestrictedCount;
        for (ULONG i = 0; i < t->RestrictedCount; i++) {
            ULONG bytes = SepSidLength(t->Restricted[i].Sid);
            out_pointer(o, restricted + 16 * i, cursor);
            out_ulong(o, restricted + 16 * i + 8, t->Restricted[i].Attributes);
            out_write(o, cursor, t->Restricted[i].Sid, bytes);
            cursor += bytes;
        }
        out_privilege_entries(o, privileges, t);
        return STATUS_SUCCESS;
    }
    case TokenSandBoxInert:
        out_bytes_ulong(o, (t->Flags & TOKEN_SANDBOX_INERT) != 0);
        return STATUS_SUCCESS;
    case TokenAuditPolicy:
        out_alloc(o, 31, 1);
        return STATUS_SUCCESS;
    case TokenOrigin:
        out_write(o, out_alloc(o, 8, 8), &t->Origin, 8);
        return STATUS_SUCCESS;
    case TokenElevationType:
        out_bytes_ulong(o, t->ElevationType);
        return STATUS_SUCCESS;
    case TokenElevation:
        /* a token of a pair reports its type. a lone token is elevated by what it holds. */
        out_bytes_ulong(o, t->ElevationType == SEP_ELEVATION_FULL      ? 1
                           : t->ElevationType == SEP_ELEVATION_LIMITED ? 0
                                                                       : SepElevated(t));
        return STATUS_SUCCESS;
    case TokenHasRestrictions:
        at = out_alloc(o, 1, 1);
        if (o->Data)
            o->Data[at] = (t->Flags & (TOKEN_IS_RESTRICTED | TOKEN_IS_FILTERED)) != 0;
        return STATUS_SUCCESS;
    case TokenVirtualizationAllowed:
        out_bytes_ulong(o, (t->Flags & TOKEN_VIRTUALIZE_ALLOWED) != 0);
        return STATUS_SUCCESS;
    case TokenVirtualizationEnabled:
        out_bytes_ulong(o, (t->Flags & TOKEN_VIRTUALIZE_ENABLED) != 0);
        return STATUS_SUCCESS;
    case TokenIntegrityLevel: {
        static const UCHAR untrusted[12] = {1, 1, 0, 0, 0, 0, 0, 16, 0, 0, 0, 0};
        at = out_alloc(o, 16, 8);
        if (t->IntegrityIndex < 0)
            out_sid_entry(o, at, untrusted, SE_GROUP_LABEL);
        else
            out_sid_entry(o, at, t->Groups[t->IntegrityIndex].Sid, t->Groups[t->IntegrityIndex].Attributes);
        return STATUS_SUCCESS;
    }
    case TokenUIAccess:
        out_bytes_ulong(o, (t->Flags & TOKEN_UIACCESS) != 0);
        return STATUS_SUCCESS;
    case TokenMandatoryPolicy:
        out_bytes_ulong(o, t->MandatoryPolicy);
        return STATUS_SUCCESS;
    case TokenLogonSid: {
        for (n = 0; n < t->GroupCount; n++)
            if ((t->Groups[n].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
                break;
        if (n == t->GroupCount)
            return STATUS_NOT_FOUND;
        at = out_alloc(o, 8 + 16, 8);
        out_ulong(o, at, 1);
        out_sid_entry(o, at + 8, t->Groups[n].Sid, t->Groups[n].Attributes);
        return STATUS_SUCCESS;
    }
    case TokenIsAppContainer:
        out_bytes_ulong(o, (t->Flags & TOKEN_LOWBOX) != 0);
        return STATUS_SUCCESS;
    case TokenCapabilities:
        out_groups(o, t->Capabilities, t->CapabilityCount, 0);
        return STATUS_SUCCESS;
    case TokenAppContainerSid:
        out_sid_pointer(o, (t->Flags & TOKEN_LOWBOX) ? t->AppContainerSid : nullptr);
        return STATUS_SUCCESS;
    case TokenAppContainerNumber:
        out_bytes_ulong(o, t->LowboxNumber);
        return STATUS_SUCCESS;
    case TokenUserClaimAttributes:
    case TokenDeviceClaimAttributes: {
        const SEP_ATTR_LIST *al =
          sep_token_attr_list(t, klass == TokenUserClaimAttributes ? 2 : 3);
        if (al) {
          out_attr_list(o, al, FALSE, t);
          return STATUS_SUCCESS;
        }
        /* no claims: a version, an attribute count of zero and no list. */
        at = out_alloc(o, 16, 8);
        out_ulong(o, at, 1);
        return STATUS_SUCCESS;
    }
    case TokenSecurityAttributes: {
        const SEP_ATTR_LIST *al = sep_token_attr_list(t, 0);
        if (al) {
          out_attr_list(o, al, TRUE, t);
          return STATUS_SUCCESS;
        }
        /* version 1, one attribute: its name, two 64-bit values, not inheritable and mandatory. */
        ULONG64 values[2];
        proc_unique(t, values);
        at = out_alloc(o, 0x68, 8);
        out_quad(o, at, 0x100000001ull);
        out_pointer(o, at + 0x08, at + 0x10);
        out_quad(o, at + 0x10, 0x200020);
        out_pointer(o, at + 0x18, at + 0x38);
        out_quad(o, at + 0x20, 0x4100000002ull);
        out_quad(o, at + 0x28, 2);
        out_pointer(o, at + 0x30, at + 0x58);
        out_write(o, at + 0x38, proc_unique_name, 0x20);
        out_write(o, at + 0x58, values, sizeof(values));
        return STATUS_SUCCESS;
    }
    case TokenAccessInformation:
        out_access_information(o, t);
        return STATUS_SUCCESS;
    case TokenPrivateNameSpace:
        out_bytes_ulong(o, 0);
        return STATUS_SUCCESS;
    case TokenSingletonAttributes: {
        const SEP_ATTR_LIST *al = sep_token_attr_list(t, 1);
        if (al) {
          out_attr_list(o, al, FALSE, t);
          return STATUS_SUCCESS;
        }
        at = out_alloc(o, 16, 8);
        out_ulong(o, at, 1);
        return STATUS_SUCCESS;
    }
    case 0x35:
        out_bytes_ulong(o, 0);
        return STATUS_SUCCESS;
    case 0x36:
    case 0x37:
    case 0x38:
        return STATUS_INVALID_PARAMETER;
    case 0x3A:
        return STATUS_NOT_FOUND;
    case TokenDeviceGroups: {
        const SEP_GROUP *dg = nullptr;
        ULONG dgc = sep_token_device_groups(t, &dg);
        if (dg && dgc) {
          out_groups(o, dg, dgc, 0);
          return STATUS_SUCCESS;
        }
        out_alloc(o, 24, 8);
        return STATUS_SUCCESS;
    }
    case TokenIsRestricted:
        out_bytes_ulong(o, (t->Flags & (TOKEN_IS_RESTRICTED | TOKEN_WRITE_RESTRICTED)) != 0);
        return STATUS_SUCCESS;
    case TokenProcessTrustLevel:
        out_alloc(o, 8, 8);
        return STATUS_SUCCESS;
    case TokenBnoIsolation:
        /* the prefix and the flag are written, not the padding behind them. */
        out_alloc(o, 16, 8);
        o->Written = 9;
        return STATUS_SUCCESS;
    case TokenIsSandboxed:
        out_bytes_ulong(o, (t->Flags & (TOKEN_LOWBOX | TOKEN_IS_RESTRICTED)) != 0);
        return STATUS_SUCCESS;
    case TokenIsAppSilo:
        out_bytes_ulong(o, 0);
        return STATUS_SUCCESS;
    default:
        return STATUS_INVALID_INFO_CLASS;
    }
}

/* TokenSource needs a right of its own. */
static ACCESS_MASK query_access(ULONG klass)
{
    return klass == TokenSource ? TOKEN_QUERY_SOURCE : TOKEN_QUERY;
}

/* a class laid out in a block of paged pool whose pointers point into it, as SeQueryInformationToken hands it out. */
NTSTATUS SepQueryTokenToPool(PTOKEN token, ULONG klass, PVOID *out)
{
    *out = nullptr;
    PUCHAR buffer = nullptr;
    ULONG capacity = 0;
    for (;;) {
        OUTPUT measure = {nullptr, (ULONG_PTR)buffer, 0, 0};
        ExAcquireFastMutex(&SeLock);
        NTSTATUS status = query_fill(token, klass, capacity, &measure);
        BOOLEAN filled = FALSE;
        if (NT_SUCCESS(status) && buffer && measure.Size <= capacity) {
            OUTPUT fill = {buffer, (ULONG_PTR)buffer, 0, 0};
            query_fill(token, klass, capacity, &fill);
            filled = TRUE;
        }
        ExReleaseFastMutex(&SeLock);
        if (!NT_SUCCESS(status) || filled) {
            if (!NT_SUCCESS(status) && buffer)
                ExFreePool(buffer);
            else
                *out = buffer;
            return status;
        }
        if (buffer)
            ExFreePool(buffer);
        capacity = measure.Size ? measure.Size : 1;
        buffer = ExAllocatePool2(POOL_FLAG_PAGED, capacity, KI_TAG('S', 'e', ' ', ' '));
        if (!buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
}

/* a handle to the linked token: an identify only copy, or a primary one for the trusted. */
static NTSTATUS query_linked(PTOKEN token, ULONG length, PVOID info, PULONG returned)
{
    NTSTATUS status = write_length(returned, 8);
    if (!NT_SUCCESS(status))
        return status;
    if (length != 8)
        return STATUS_INFO_LENGTH_MISMATCH;
    BOOLEAN trusted = SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, KeGetPreviousMode());
    PTOKEN dup = nullptr;
    ExAcquireFastMutex(&SeLock);
    if (!token->Linked)
        status = STATUS_NO_SUCH_LOGON_SESSION;
    else
        dup = SepDuplicate(token->Linked, trusted ? TokenPrimary : TokenImpersonation, SecurityIdentification, FALSE,
                           &status);
    ExReleaseFastMutex(&SeLock);
    if (!dup)
        return status;
    HANDLE h;
    status = ObInsertObject(dup, TOKEN_ALL_ACCESS, 0, &h);
    return NT_SUCCESS(status) ? ObStoreHandle(info, h) : status;
}

/* the classes windows 11 knows: the others are refused before the handle is looked at. */
static BOOLEAN query_class_known(ULONG klass)
{
    return (klass >= 1 && klass <= 0x22 && klass != TokenSessionReference) || klass == 0x25 ||
           (klass >= 0x27 && klass <= 0x2C) || klass == 0x2F || klass == 0x30 || (klass >= 0x35 && klass <= 0x38) ||
           klass == 0x3A;
}

/*
 * the order of the checks is that of windows 11: the buffer's boundary, the returned length, the class, the audit
 * privilege and the exact length of the elevation, and only then the handle.
 */
NTSTATUS NTAPI NtQueryInformationToken(HANDLE handle, ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    if (KeGetPreviousMode() != KernelMode && length && ((ULONG_PTR)info & 3))
        return STATUS_DATATYPE_MISALIGNMENT;
    if (!returned)
        return STATUS_ACCESS_VIOLATION;
    if (!query_class_known(klass))
        return STATUS_INVALID_INFO_CLASS;
    if (klass == TokenAuditPolicy && !SepSinglePrivilegeCheck(SE_SECURITY_PRIVILEGE, KeGetPreviousMode()))
        return STATUS_PRIVILEGE_NOT_HELD;
    if (klass == TokenElevation && length != 4) {
        write_length(returned, 4);
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    PTOKEN token;
    NTSTATUS status = SepReferenceTokenByHandle(handle, query_access(klass), &token, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    if (klass == TokenLinkedToken) {
        status = query_linked(token, length, info, returned);
        ObDereferenceObject(token);
        return status;
    }
    UCHAR scratch[256];
    PUCHAR buffer = scratch;
    ULONG capacity = sizeof(scratch);
    for (;;) {
      OUTPUT measure = {nullptr, (ULONG_PTR)info, 0, 0};
      ExAcquireFastMutex(&SeLock);
      status = query_fill(token, klass, length, &measure);
      if (NT_SUCCESS(status) && measure.Size <= length &&
          measure.Size <= capacity) {
        memset(buffer, 0, measure.Size);
        OUTPUT fill = {buffer, (ULONG_PTR)info, 0, 0};
        query_fill(token, klass, length, &fill);
      }
      ExReleaseFastMutex(&SeLock);
      if (!NT_SUCCESS(status))
        break;
      status = write_length(returned, measure.Size);
      if (!NT_SUCCESS(status))
        break;
      if (length < measure.Size) {
        status = STATUS_BUFFER_TOO_SMALL;
        break;
      }
      if (measure.Size <= capacity) {
        if (klass == TokenUser && measure.Size >= 16)
          KiCopyFromUser(buffer + 12, (PUCHAR)info + 12, 4);
        status = write_caller(
          info, buffer, measure.Written ? measure.Written : measure.Size);
        if (NT_SUCCESS(status) && klass == TokenSecurityAttributes) {
          for (ULONG at = measure.Size; at < length && NT_SUCCESS(status);
               at += sizeof(g_zero_pad)) {
            ULONG chunk = length - at < sizeof(g_zero_pad) ? length - at
                                                           : sizeof(g_zero_pad);
            status = write_caller((PUCHAR)info + at, g_zero_pad, chunk);
          }
        }
        break;
      }
      if (buffer != scratch)
        ExFreePool(buffer);
      capacity = measure.Size;
      buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, capacity, TAG_OUT);
      if (!buffer) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        break;
      }
    }
    if (buffer && buffer != scratch)
      ExFreePool(buffer);
    ObDereferenceObject(token);
    return status;
}

/*
 * the security attributes of a token by name, as windows 11 answers. no names ask for them all. a name matches
 * without regard to case, and one the token does not carry fails the whole query with STATUS_NOT_FOUND and a length of
 * 0. each name asked for gets its own entry: the array first, then the name and the values of each entry. the rest of
 * the buffer is cleared.
 */
NTSTATUS NTAPI NtQuerySecurityAttributesToken(HANDLE handle, PUNICODE_STRING names, ULONG count, PVOID info,
                                              ULONG length, PULONG returned)
{
    /* a buffer and its length come together or not at all. */
    if ((count && !names) || !length != !info)
        return STATUS_INVALID_PARAMETER;
    PTOKEN token;
    NTSTATUS status = SepReferenceTokenByHandle(handle, TOKEN_QUERY, &token, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    ExAcquireFastMutex(&SeLock);
    BOOLEAN has_extra = sep_token_attr_list(token, 0) != nullptr;
    ExReleaseFastMutex(&SeLock);
    if (has_extra) {
      status =
        query_sec_attrs_with_extra(token, names, count, info, length, returned);
      ObDereferenceObject(token);
      return status;
    }
    status = write_length(returned, 0);
    UNICODE_STRING wanted = {sizeof(proc_unique_name) - 2, sizeof(proc_unique_name), (PWSTR)proc_unique_name};
    for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
        UNICODE_STRING name;
        WCHAR text[sizeof(proc_unique_name) / 2];
        status = read_caller(&name, names + i, sizeof(name));
        if (!NT_SUCCESS(status))
            break;
        if (!name.Length || !name.Buffer) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if (name.Length != wanted.Length) {
            status = STATUS_NOT_FOUND;
            continue;
        }
        status = read_caller(text, name.Buffer, name.Length);
        name.Buffer = text;
        if (NT_SUCCESS(status) && !RtlEqualUnicodeString(&name, &wanted, TRUE))
            status = STATUS_NOT_FOUND;
    }
    ULONG entries = count ? count : 1;
    ULONG64 size = 0x10 + 0x28 * (ULONG64)entries + 0x30 * (ULONG64)entries;
    if (NT_SUCCESS(status) && size > 0xFFFFFFFFu)
        status = STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(status))
        status = write_length(returned, (ULONG)size);
    if (NT_SUCCESS(status) && length < size)
        status = STATUS_BUFFER_TOO_SMALL;
    PUCHAR buffer = NT_SUCCESS(status) ? ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)size, TAG_OUT) : nullptr;
    if (NT_SUCCESS(status) && !buffer)
        status = STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(status)) {
        ULONG64 values[2];
        ExAcquireFastMutex(&SeLock);
        proc_unique(token, values);
        ExReleaseFastMutex(&SeLock);
        OUTPUT o = {buffer, (ULONG_PTR)info, 0, 0};
        ULONG head = out_alloc(&o, 0x10, 8);
        ULONG array = out_alloc(&o, 0x28 * entries, 8);
        out_quad(&o, head, 1 | (ULONG64)entries << 32);
        out_pointer(&o, head + 8, array);
        for (ULONG i = 0; i < entries; i++) {
            ULONG entry = array + 0x28 * i;
            ULONG name = out_alloc(&o, 0x20, 8);
            ULONG value = out_alloc(&o, sizeof(values), 8);
            out_quad(&o, entry, 0x200020);
            out_pointer(&o, entry + 0x08, name);
            /* a 64-bit unsigned value, not inheritable and ignored by comparisons. */
            out_quad(&o, entry + 0x10, 0x4100000002ull);
            out_quad(&o, entry + 0x18, 2);
            out_pointer(&o, entry + 0x20, value);
            out_write(&o, name, proc_unique_name, 0x20);
            out_write(&o, value, values, sizeof(values));
        }
        status = write_caller(info, buffer, (SIZE_T)size);
        for (ULONG at = (ULONG)size; at < length && NT_SUCCESS(status);
             at += sizeof(g_zero_pad)) {
          ULONG chunk = length - at < sizeof(g_zero_pad) ? length - at
                                                         : sizeof(g_zero_pad);
          status = write_caller((PUCHAR)info + at, g_zero_pad, chunk);
        }
        ExFreePool(buffer);
    }
    ObDereferenceObject(token);
    return status;
}

/* ------------------------------------------------------------------ setting */

static ULONG sid_rid_of(const UCHAR *sid)
{
    return sid[1] ? ((const ULONG *)(sid + 8))[sid[1] - 1] : 0;
}

/* a label sid, S-1-16-rid. */
static BOOLEAN is_label(const UCHAR *sid)
{
    return sid[1] == 1 && sid[7] == 16 && !sid[2] && !sid[3] && !sid[4] && !sid[5] && !sid[6];
}

NTSTATUS NTAPI NtSetInformationToken(HANDLE handle, ULONG klass, PVOID info, ULONG length)
{
    /* the classes that can be set. */
    static const ULONG64 settable = 0x41024802F8B5070ull;
    if (klass > 63 || !((settable >> klass) & 1))
        return STATUS_INVALID_INFO_CLASS;
    ACCESS_MASK required = klass == TokenSessionId ? TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID
                           : klass == TokenLinkedToken ? TOKEN_ADJUST_DEFAULT | TOKEN_QUERY
                                                       : TOKEN_ADJUST_DEFAULT;
    PTOKEN t;
    NTSTATUS status = SepReferenceTokenByHandle(handle, required, &t, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    switch (klass) {
    case TokenOwner: {
        UCHAR sid[SEP_SID_MAX];
        const void *user;
        if (length < sizeof(PVOID)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = read_caller(&user, info, sizeof(user));
        if (NT_SUCCESS(status))
            status = capture_sid(user, sid);
        if (!NT_SUCCESS(status))
            break;
        ExAcquireFastMutex(&SeLock);
        ULONG i;
        for (i = 0; i < t->GroupCount; i++)
            if (SepSidEqual(sid, t->Groups[i].Sid))
                break;
        /* the user, or a group marked as able to own. */
        if (i < t->GroupCount && (i == 0 || (t->Groups[i].Attributes & SE_GROUP_OWNER))) {
            t->OwnerIndex = i;
            t->ModifiedId = SepAllocateLuid();
        } else {
            status = STATUS_INVALID_OWNER;
        }
        ExReleaseFastMutex(&SeLock);
        break;
    }
    case TokenPrimaryGroup: {
        UCHAR sid[SEP_SID_MAX];
        const void *user;
        if (length < sizeof(PVOID)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = read_caller(&user, info, sizeof(user));
        if (NT_SUCCESS(status))
            status = capture_sid(user, sid);
        if (!NT_SUCCESS(status))
            break;
        ExAcquireFastMutex(&SeLock);
        ULONG i;
        for (i = 0; i < t->GroupCount; i++)
            if (SepSidEqual(sid, t->Groups[i].Sid))
                break;
        if (i == t->GroupCount) {
            status = STATUS_INVALID_PRIMARY_GROUP;
        } else if (SepSidLength(sid) + (t->DefaultDacl ? t->DefaultDaclSize : 0) > t->DynamicCharged) {
            status = STATUS_ALLOTTED_SPACE_EXCEEDED;
        } else {
            memset(t->PrimaryGroup, 0, sizeof(t->PrimaryGroup));
            memcpy(t->PrimaryGroup, sid, SepSidLength(sid));
            t->ModifiedId = SepAllocateLuid();
        }
        ExReleaseFastMutex(&SeLock);
        break;
    }
    case TokenDefaultDacl: {
        const void *user;
        PUCHAR acl = nullptr;
        ULONG size = 0;
        if (length < sizeof(PVOID)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = read_caller(&user, info, sizeof(user));
        if (NT_SUCCESS(status) && user) {
            /* the size is in the acl's own header, with room for what the aces claim. */
            USHORT header[4];
            status = read_caller(header, user, sizeof(header));
            size = header[1];
            if (NT_SUCCESS(status) && (size < 8 || (((PUCHAR)header)[0] < 2 || ((PUCHAR)header)[0] > 4)))
                status = STATUS_INVALID_PARAMETER;
            if (NT_SUCCESS(status)) {
                acl = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('S', 'e', 'A', 'c'));
                status = acl ? read_caller(acl, user, size) : STATUS_INSUFFICIENT_RESOURCES;
            }
        }
        if (!NT_SUCCESS(status)) {
            if (acl)
                ExFreePool(acl);
            break;
        }
        ExAcquireFastMutex(&SeLock);
        if (size + SepSidLength(t->PrimaryGroup) > t->DynamicCharged) {
            status = STATUS_ALLOTTED_SPACE_EXCEEDED;
        } else {
            PUCHAR old = t->DefaultDacl;
            t->DefaultDacl = acl;
            t->DefaultDaclSize = size;
            acl = old;
            t->ModifiedId = SepAllocateLuid();
        }
        ExReleaseFastMutex(&SeLock);
        if (acl)
            ExFreePool(acl);
        break;
    }
    case TokenSessionId: {
        ULONG session;
        if (length != 4) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = read_caller(&session, info, sizeof(session));
        if (!NT_SUCCESS(status))
            break;
        if (!SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, mode)) {
            status = STATUS_PRIVILEGE_NOT_HELD;
            break;
        }
        ExAcquireFastMutex(&SeLock);
        if (t->InUse)
            status = STATUS_TOKEN_ALREADY_IN_USE;
        else
            t->SessionId = session;
        ExReleaseFastMutex(&SeLock);
        break;
    }
    case TokenVirtualizationAllowed:
    case TokenUIAccess:
    case TokenVirtualizationEnabled: {
        ULONG value;
        if (length != 4) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = read_caller(&value, info, sizeof(value));
        if (!NT_SUCCESS(status))
            break;
        /* allowing virtualization needs the create token privilege, turning on ui access the tcb privilege. */
        if ((klass == TokenVirtualizationAllowed && !SepSinglePrivilegeCheck(SE_CREATE_TOKEN_PRIVILEGE, mode)) ||
            (klass == TokenUIAccess && value && !SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, mode))) {
            status = STATUS_PRIVILEGE_NOT_HELD;
            break;
        }
        if (klass == TokenVirtualizationEnabled) {
            SeSetVirtualizationToken(t, value != 0);
            break;
        }
        ExAcquireFastMutex(&SeLock);
        if (klass == TokenVirtualizationAllowed)
            t->Flags = value ? t->Flags | TOKEN_VIRTUALIZE_ALLOWED : t->Flags & ~TOKEN_VIRTUALIZE_ALLOWED;
        else
            t->Flags = value ? t->Flags | TOKEN_UIACCESS : t->Flags & ~TOKEN_UIACCESS;
        t->ModifiedId = SepAllocateLuid();
        ExReleaseFastMutex(&SeLock);
        break;
    }
    case TokenIntegrityLevel: {
        struct {
            const void *Sid;
            ULONG Attributes;
        } label;
        UCHAR sid[SEP_SID_MAX];
        if (length < 16) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = read_caller(&label, info, sizeof(label));
        if (NT_SUCCESS(status))
            status = capture_sid(label.Sid, sid);
        if (!NT_SUCCESS(status))
            break;
        if (!is_label(sid) || sid_rid_of(sid) > 0x4000) {
            status = STATUS_INVALID_LABEL;
            break;
        }
        ULONG rid = sid_rid_of(sid);
        /* checked before taking the lock, since the check takes it too. */
        BOOLEAN trusted = SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, mode);
        ExAcquireFastMutex(&SeLock);
        if (t->IntegrityIndex < 0) {
            status = STATUS_INVALID_LABEL;
        } else {
            ULONG current = sid_rid_of(t->Groups[t->IntegrityIndex].Sid);
            if (rid > current && !trusted) {
                status = STATUS_PRIVILEGE_NOT_HELD;
            } else if (rid > current && t->InUse) {
                status = STATUS_TOKEN_ALREADY_IN_USE;
            } else {
                if (rid < current)
                    t->Flags &= ~TOKEN_UIACCESS;
                memcpy(t->Groups[t->IntegrityIndex].Sid, sid, SepSidLength(sid));
                /* below high the lua rules take privileges away; below medium the token is low. */
                if (rid < 0x3000) {
                    t->Enabled &= 0xFFFFFFEEDFE9F97Bull;
                    t->EnabledByDefault &= 0xFFFFFFEEDFE9F97Bull;
                }
                if (rid >= 0x2000) {
                    t->Flags |= TOKEN_NOT_LOW;
                } else {
                    t->Enabled &= 0x202800000ull;
                    t->EnabledByDefault &= 0x202800000ull;
                    t->Flags &= ~TOKEN_NOT_LOW;
                }
                t->ModifiedId = SepAllocateLuid();
            }
        }
        ExReleaseFastMutex(&SeLock);
        break;
    }
    case TokenMandatoryPolicy: {
        ULONG policy;
        if (length != 4) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = read_caller(&policy, info, sizeof(policy));
        if (!NT_SUCCESS(status))
            break;
        if (!SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, mode)) {
            status = STATUS_PRIVILEGE_NOT_HELD;
            break;
        }
        ExAcquireFastMutex(&SeLock);
        if (t->InUse)
            status = STATUS_TOKEN_ALREADY_IN_USE;
        else if (policy & ~3u)
            status = STATUS_INVALID_PARAMETER;
        else {
            t->MandatoryPolicy = policy;
            t->ModifiedId = SepAllocateLuid();
        }
        ExReleaseFastMutex(&SeLock);
        break;
    }
    case TokenOrigin: {
        ULONG64 origin;
        if (length != 8) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = read_caller(&origin, info, sizeof(origin));
        if (!NT_SUCCESS(status))
            break;
        if (!SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, mode)) {
            status = STATUS_PRIVILEGE_NOT_HELD;
            break;
        }
        ExAcquireFastMutex(&SeLock);
        if (!t->Origin)
            t->Origin = origin;
        t->ModifiedId = SepAllocateLuid();
        ExReleaseFastMutex(&SeLock);
        break;
    }
    case TokenSessionReference: {
        ULONG value;
        if (length != 4) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = read_caller(&value, info, sizeof(value));
        if (!NT_SUCCESS(status))
            break;
        if (!SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, mode))
            status = STATUS_PRIVILEGE_NOT_HELD;
        else if (value)
            status = STATUS_INVALID_PARAMETER;
        else
            t->Flags |= TOKEN_SESSION_NOT_REFERENCED;
        break;
    }
    case TokenAuditPolicy:
        status = SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, mode) ? STATUS_SUCCESS : STATUS_PRIVILEGE_NOT_HELD;
        break;
    case TokenLinkedToken:
        status = length == 8 ? STATUS_PRIVILEGE_NOT_HELD : STATUS_INFO_LENGTH_MISMATCH;
        break;
    default:
        status = STATUS_INVALID_INFO_CLASS;
        break;
    }
    ObDereferenceObject(t);
    return status;
}

/* ------------------------------------------------------------------ privileges and groups */

/*
 * tells whether a token holds the privileges of a set enabled, all of them with PRIVILEGE_SET_ALL_NECESSARY and any of
 * them without. measured on windows 11: a primary token is taken as well as an impersonation one, and every privilege
 * of the set the token has enabled comes back with SE_PRIVILEGE_USED_FOR_ACCESS.
 */
NTSTATUS NTAPI NtPrivilegeCheck(HANDLE handle, PVOID set, PBOOLEAN result)
{
    ULONG head[2];
    NTSTATUS status = read_caller(head, set, sizeof(head));
    if (!NT_SUCCESS(status))
        return status;
    ULONG count = head[0];
    if (count > SEP_MAX_GROUPS)
        return STATUS_INVALID_PARAMETER;
    PTOKEN t;
    status = SepReferenceTokenByHandle(handle, TOKEN_QUERY, &t, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    if (t->Type == TokenImpersonation && t->ImpersonationLevel < SecurityIdentification) {
        ObDereferenceObject(t);
        return STATUS_BAD_IMPERSONATION_LEVEL;
    }
    ExAcquireFastMutex(&SeLock);
    ULONG64 enabled = t->Enabled & t->Present;
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(t);
    ULONG held = 0;
    for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
        ULONG entry[3];
        PUCHAR at = (PUCHAR)set + 8 + 12 * (SIZE_T)i;
        status = read_caller(entry, at, sizeof(entry));
        if (!NT_SUCCESS(status))
            break;
        if (entry[1] || entry[0] < SEP_PRIVILEGE_FIRST || entry[0] > SEP_PRIVILEGE_LAST || !((enabled >> entry[0]) & 1))
            continue;
        held++;
        entry[2] |= SE_PRIVILEGE_USED_FOR_ACCESS;
        status = write_caller(at + 8, &entry[2], sizeof(ULONG));
    }
    if (!NT_SUCCESS(status))
        return status;
    BOOLEAN answer = (head[1] & PRIVILEGE_SET_ALL_NECESSARY) ? held == count : held != 0;
    return write_caller(result, &answer, sizeof(answer));
}

NTSTATUS NTAPI NtAdjustPrivilegesToken(HANDLE handle, BOOLEAN disable_all, PVOID state, ULONG length, PVOID previous,
                                       PULONG returned)
{
    ULONG *luids = nullptr, *attributes = nullptr, count = 0;
    NTSTATUS status = STATUS_SUCCESS;
    if (!disable_all) {
        if (!state)
            return STATUS_INVALID_PARAMETER;
        status = capture_privileges(state, &luids, &attributes, &count);
        if (!NT_SUCCESS(status))
            return status;
    }
    PTOKEN t;
    NTSTATUS referenced = SepReferenceTokenByHandle(handle, TOKEN_ADJUST_PRIVILEGES | (previous ? TOKEN_QUERY : 0), &t, nullptr);
    if (!NT_SUCCESS(referenced)) {
        if (luids)
            ExFreePool(luids);
        return referenced;
    }
    /* the privileges whose state changes, with the state they had. */
    ULONG changed_luid[SEP_PRIVILEGE_LAST + 1], changed_state[SEP_PRIVILEGE_LAST + 1], changes = 0;
    BOOLEAN missing = FALSE;
    ExAcquireFastMutex(&SeLock);
    ULONG64 enabled = t->Enabled, present = t->Present, default_enabled = t->EnabledByDefault;
    if (disable_all) {
        for (ULONG luid = SEP_PRIVILEGE_FIRST; luid <= SEP_PRIVILEGE_LAST; luid++) {
            if ((enabled >> luid) & 1) {
                changed_luid[changes] = luid;
                changed_state[changes++] = SE_PRIVILEGE_ENABLED | ((default_enabled >> luid) & 1);
            }
        }
        enabled = 0;
    } else {
        for (ULONG i = 0; i < count; i++) {
            ULONG luid = luids[i];
            if (luid < SEP_PRIVILEGE_FIRST || luid > SEP_PRIVILEGE_LAST || !((present >> luid) & 1)) {
                missing = TRUE;
                continue;
            }
            ULONG64 bit = 1ull << luid;
            ULONG old = ((enabled & bit) ? SE_PRIVILEGE_ENABLED : 0) | ((default_enabled & bit) ? SE_PRIVILEGE_ENABLED_BY_DEFAULT : 0);
            BOOLEAN removing = (attributes[i] & SE_PRIVILEGE_REMOVED) != 0;
            BOOLEAN enabling = !removing && (attributes[i] & SE_PRIVILEGE_ENABLED);
            if (!removing && !!(enabled & bit) == enabling)
                continue;
            BOOLEAN listed = FALSE;
            for (ULONG j = 0; j < changes; j++)
                listed |= changed_luid[j] == luid;
            if (!listed) {
                changed_luid[changes] = luid;
                changed_state[changes++] = old;
            }
            if (removing) {
                present &= ~bit;
                enabled &= ~bit;
                default_enabled &= ~bit;
            } else if (enabling) {
                enabled |= bit;
            } else {
                enabled &= ~bit;
            }
        }
    }
    ULONG needed = 4 + 12 * changes;
    if (previous) {
        if (length < needed)
            status = STATUS_BUFFER_TOO_SMALL;
    }
    if (NT_SUCCESS(status)) {
        t->Enabled = enabled;
        t->Present = present;
        t->EnabledByDefault = default_enabled;
        if (changes)
            t->ModifiedId = SepAllocateLuid();
    }
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(t);
    if (luids)
        ExFreePool(luids);
    if (NT_SUCCESS(status) && previous) {
        PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, needed, TAG_OUT);
        if (!out)
            return STATUS_INSUFFICIENT_RESOURCES;
        *(PULONG)out = changes;
        for (ULONG i = 0; i < changes; i++) {
            ULONG entry[3] = {changed_luid[i], 0, changed_state[i]};
            memcpy(out + 4 + 12 * i, entry, 12);
        }
        status = write_caller(previous, out, needed);
        ExFreePool(out);
    }
    if (returned && (previous || status == STATUS_BUFFER_TOO_SMALL)) {
        NTSTATUS written = write_length(returned, needed);
        if (!NT_SUCCESS(written))
            return written;
    } else if (returned) {
        NTSTATUS written = write_length(returned, 0);
        if (!NT_SUCCESS(written))
            return written;
    }
    if (NT_SUCCESS(status) && missing)
        return STATUS_NOT_ALL_ASSIGNED;
    return status;
}

NTSTATUS NTAPI NtAdjustGroupsToken(HANDLE handle, BOOLEAN reset_to_default, PVOID state, ULONG length, PVOID previous,
                                   PULONG returned)
{
    SEP_GROUP *wanted = nullptr;
    ULONG count = 0;
    NTSTATUS status = STATUS_SUCCESS;
    if (!reset_to_default) {
        if (!state)
            return STATUS_INVALID_PARAMETER;
        status = capture_groups(state, &wanted, &count);
        if (!NT_SUCCESS(status))
            return status;
    }
    PTOKEN t;
    NTSTATUS referenced = SepReferenceTokenByHandle(handle, TOKEN_ADJUST_GROUPS | (previous ? TOKEN_QUERY : 0), &t, nullptr);
    if (!NT_SUCCESS(referenced)) {
        if (wanted)
            ExFreePool(wanted);
        return referenced;
    }
    SEP_GROUP *old = nullptr;
    ULONG changes = 0;
    BOOLEAN missing = FALSE;
    PUCHAR found = ExAllocatePool2(POOL_FLAG_NON_PAGED, count ? count : 1, KI_TAG('S', 'e', 'G', 'f'));
    if (!found) {
        ObDereferenceObject(t);
        if (wanted)
            ExFreePool(wanted);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ExAcquireFastMutex(&SeLock);
    /* the groups as they will be, kept apart until the whole request is known to work. */
    SEP_GROUP *next = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)t->GroupCount * sizeof(SEP_GROUP) * 2, KI_TAG('S', 'e', 'G', 'a'));
    if (!next) {
        ExReleaseFastMutex(&SeLock);
        ObDereferenceObject(t);
        ExFreePool(found);
        if (wanted)
            ExFreePool(wanted);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    old = next + t->GroupCount;
    memcpy(next, t->Groups, (SIZE_T)t->GroupCount * sizeof(SEP_GROUP));
    for (ULONG i = 1; i < t->GroupCount && NT_SUCCESS(status); i++) {
        SEP_GROUP *g = &next[i];
        if (g->Attributes & (SE_GROUP_USE_FOR_DENY_ONLY | SE_GROUP_INTEGRITY))
            continue;
        ULONG attributes = g->Attributes;
        if (reset_to_default) {
            attributes = (attributes & SE_GROUP_ENABLED_BY_DEFAULT) ? attributes | SE_GROUP_ENABLED : attributes & ~SE_GROUP_ENABLED;
        } else {
            for (ULONG j = 0; j < count; j++) {
                if (!SepSidEqual(g->Sid, wanted[j].Sid))
                    continue;
                if (wanted[j].Attributes & SE_GROUP_ENABLED)
                    attributes |= SE_GROUP_ENABLED;
                else if (g->Attributes & SE_GROUP_MANDATORY)
                    status = STATUS_CANT_DISABLE_MANDATORY;
                else
                    attributes &= ~SE_GROUP_ENABLED;
                found[j] = TRUE;
            }
        }
        if (attributes != g->Attributes) {
            old[changes] = *g;
            changes++;
            g->Attributes = attributes;
        }
    }
    for (ULONG j = 0; j < count; j++)
        if (!found[j])
            missing = TRUE;
    ULONG needed = 8 + 16 * changes;
    for (ULONG i = 0; i < changes; i++)
        needed += SepSidLength(old[i].Sid);
    if (NT_SUCCESS(status) && previous && length < needed)
        status = STATUS_BUFFER_TOO_SMALL;
    if (NT_SUCCESS(status)) {
        memcpy(t->Groups, next, (SIZE_T)t->GroupCount * sizeof(SEP_GROUP));
        if (changes)
            t->ModifiedId = SepAllocateLuid();
    }
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(t);
    ExFreePool(found);
    if (wanted)
        ExFreePool(wanted);
    if (NT_SUCCESS(status) && previous) {
        OUTPUT o = {nullptr, (ULONG_PTR)previous, 0};
        PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, needed, TAG_OUT);
        if (out) {
            o.Data = out;
            out_groups(&o, old, changes, 0);
            status = write_caller(previous, out, needed);
            ExFreePool(out);
        } else {
            status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    ExFreePool(next);
    if (returned && (previous || status == STATUS_BUFFER_TOO_SMALL))
        write_length(returned, needed);
    if (NT_SUCCESS(status) && missing)
        return STATUS_NOT_ALL_ASSIGNED;
    return status;
}

/* ------------------------------------------------------------------ impersonation */

/* ThreadImpersonationToken: a token handle, or none to go back to the process's identity. */
NTSTATUS SepSetThreadToken(HANDLE thread_handle, PVOID info, ULONG length)
{
    if (length != sizeof(HANDLE))
        return STATUS_INFO_LENGTH_MISMATCH;
    HANDLE token_handle;
    NTSTATUS status = read_caller(&token_handle, info, sizeof(token_handle));
    if (!NT_SUCCESS(status))
        return status;
    PETHREAD thread;
    ACCESS_MASK granted;
    status = ObReferenceHandle(thread_handle, PsThreadTypeObject, KeGetPreviousMode(), (PVOID *)&thread, &granted);
    if (!NT_SUCCESS(status))
        return status;
    if (!(granted & THREAD_SET_THREAD_TOKEN)) {
        ObDereferenceObject(thread);
        return STATUS_ACCESS_DENIED;
    }
    if (!token_handle) {
        status = SepImpersonateClient(thread, nullptr, FALSE, FALSE, SecurityImpersonation);
    } else {
        PTOKEN token;
        status = SepReferenceTokenByHandle(token_handle, TOKEN_IMPERSONATE, &token, nullptr);
        if (NT_SUCCESS(status)) {
            ULONG level = token->ImpersonationLevel;
            if (token->Type != TokenImpersonation)
                status = STATUS_BAD_TOKEN_TYPE;
            else
                status = SepImpersonateClient(thread, token, FALSE, FALSE, level);
            ObDereferenceObject(token);
        }
    }
    ObDereferenceObject(thread);
    return status;
}

NTSTATUS NTAPI NtImpersonateAnonymousToken(HANDLE thread_handle)
{
    PETHREAD thread;
    ACCESS_MASK granted;
    NTSTATUS status = ObReferenceHandle(thread_handle, PsThreadTypeObject, KeGetPreviousMode(), (PVOID *)&thread, &granted);
    if (!NT_SUCCESS(status))
        return status;
    if (!(granted & THREAD_IMPERSONATE)) {
        ObDereferenceObject(thread);
        return STATUS_ACCESS_DENIED;
    }
    /* a restricted process may not become anonymous, unless it is only write restricted. */
    PTOKEN process_token = SepReferencePrimaryToken(PsCurrentProcess());
    BOOLEAN restricted = FALSE;
    if (process_token) {
        ExAcquireFastMutex(&SeLock);
        restricted = (process_token->Flags & TOKEN_IS_RESTRICTED) && !(process_token->Flags & TOKEN_WRITE_RESTRICTED);
        ExReleaseFastMutex(&SeLock);
        ObDereferenceObject(process_token);
    }
    if (restricted)
        status = STATUS_ACCESS_DENIED;
    else
        status = SepImpersonateClient(thread, SepAnonymousToken(), TRUE, FALSE, SecurityImpersonation);
    ObDereferenceObject(thread);
    return status;
}

/* ------------------------------------------------------------------ the token of a process */

/*
 * a process may hand a token it descends from to a new process without a privilege. for a new process,
 * PspAllocateProcess first runs RtlAcquirePrivilege on a self impersonation of the process token, so the privilege
 * only has to be present there. NtSetInformationProcess does not, it needs the privilege enabled.
 */
static BOOLEAN token_assignable(PTOKEN token, BOOLEAN acquire)
{
    PTOKEN pt = SepReferencePrimaryToken(PsCurrentProcess());
    BOOLEAN free = FALSE;
    if (pt) {
        ExAcquireFastMutex(&SeLock);
        /* a child or a sibling of the caller's token, which is not more trusted than it. */
        if (SepIntegrityRid(pt) >= SepIntegrityRid(token) &&
            (token->ParentTokenId == pt->TokenId ||
             (token->ParentTokenId == pt->ParentTokenId && token->AuthenticationId == pt->AuthenticationId)))
            free = TRUE;
        if (acquire && (pt->Present & (1ull << SE_ASSIGNPRIMARYTOKEN_PRIVILEGE)))
            free = TRUE;
        ExReleaseFastMutex(&SeLock);
        ObDereferenceObject(pt);
    }
    return free || SepSinglePrivilegeCheck(SE_ASSIGNPRIMARYTOKEN_PRIVILEGE, KeGetPreviousMode());
}

/*
 * a token handle for a new process needs the right to be assigned, and the token must descend from the creator's or
 * the creator needs the privilege to assign tokens. an impersonation token whose level is low can only identify,
 * otherwise it is made primary.
 */
NTSTATUS SepReferenceTokenForNewProcess(HANDLE handle, PTOKEN *out)
{
    PTOKEN t;
    NTSTATUS status = SepReferenceTokenByHandle(handle, TOKEN_ASSIGN_PRIMARY, &t, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    if (t->Type == TokenImpersonation && t->ImpersonationLevel < SecurityImpersonation) {
        ObDereferenceObject(t);
        return STATUS_BAD_IMPERSONATION_LEVEL;
    }
    if (!token_assignable(t, TRUE)) {
        ObDereferenceObject(t);
        return STATUS_PRIVILEGE_NOT_HELD;
    }
    if (t->Type != TokenPrimary) {
        PTOKEN primary;
        ExAcquireFastMutex(&SeLock);
        primary = SepDuplicate(t, TokenPrimary, 0, FALSE, &status);
        ExReleaseFastMutex(&SeLock);
        ObDereferenceObject(t);
        t = primary;
        if (!t)
            return status;
    }
    *out = t;
    return STATUS_SUCCESS;
}

/*
 * like SeSetVirtualizationToken: virtualization turns on only where it is allowed, and either way the token counts
 * as modified. NtSetInformationToken and NtSetInformationProcess's ProcessTokenVirtualizationEnabled come here.
 */
void SeSetVirtualizationToken(PTOKEN token, BOOLEAN enable)
{
    ExAcquireFastMutex(&SeLock);
    if (!enable)
        token->Flags &= ~TOKEN_VIRTUALIZE_ENABLED;
    else if (token->Flags & TOKEN_VIRTUALIZE_ALLOWED)
        token->Flags |= TOKEN_VIRTUALIZE_ENABLED;
    token->ModifiedId = SepAllocateLuid();
    ExReleaseFastMutex(&SeLock);
}

/* NtSetInformationProcess(ProcessAccessToken): a process that has not started yet takes another primary token. */
NTSTATUS SepSetProcessAccessToken(HANDLE process_handle, PVOID info, ULONG length)
{
    HANDLE pair[2];
    if (length != sizeof(pair))
        return STATUS_INFO_LENGTH_MISMATCH;
    NTSTATUS status = read_caller(pair, info, sizeof(pair));
    if (!NT_SUCCESS(status))
        return status;
    PEPROCESS process;
    ACCESS_MASK granted;
    status = ObReferenceHandle(process_handle, PsProcessTypeObject, KeGetPreviousMode(), (PVOID *)&process, &granted);
    if (!NT_SUCCESS(status))
        return status;
    PTOKEN token;
    if (!(granted & PROCESS_SET_INFORMATION)) {
        ObDereferenceObject(process);
        return STATUS_ACCESS_DENIED;
    }
    status = SepReferenceTokenByHandle(pair[0], TOKEN_ASSIGN_PRIMARY, &token, nullptr);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(process);
        return status;
    }
    if (token->Type == TokenImpersonation && token->ImpersonationLevel < SecurityImpersonation)
        status = STATUS_BAD_IMPERSONATION_LEVEL;
    else if (!token_assignable(token, FALSE))
        status = STATUS_PRIVILEGE_NOT_HELD;
    else if (process->TokenFrozen)
        status = STATUS_NOT_SUPPORTED;
    if (NT_SUCCESS(status)) {
        PTOKEN old = nullptr;
        ExAcquireFastMutex(&SeLock);
        if (token->Type != TokenPrimary) {
            status = STATUS_BAD_TOKEN_TYPE;
        } else if (token->InUse) {
            status = STATUS_TOKEN_ALREADY_IN_USE;
        } else {
            token->InUse = TRUE;
            token->SessionId = 1;
            old = process->Token;
            ObReferenceObject(token);
            process->Token = token;
            if (old)
                old->InUse = FALSE;
        }
        ExReleaseFastMutex(&SeLock);
        if (old)
            ObDereferenceObject(old);
    }
    ObDereferenceObject(token);
    ObDereferenceObject(process);
    return status;
}

/* the session of a token not yet in use and of its linked token, the two halves of one logon. */
NTSTATUS NTAPI SeSetSessionIdTokenWithLinked(HANDLE handle, ULONG session, PVOID reserved, ULONG reserved2)
{
    PTOKEN t;
    NTSTATUS status = SepReferenceTokenByHandle(handle, TOKEN_QUERY, &t, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    ExAcquireFastMutex(&SeLock);
    if (t->InUse) {
        status = STATUS_TOKEN_ALREADY_IN_USE;
    } else {
        t->SessionId = session;
        if (t->Linked)
            t->Linked->SessionId = session;
    }
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(t);
    return status;
}

#define TAG_ATTR KI_TAG('S', 'e', 'S', 'a')
#define SEP_ATTR_MAX_COUNT 0x100u
#define SEP_ATTR_MAX_VALUES 0x100u
#define SEP_ATTR_MAX_NAME 0x2000u
#define SEP_ATTR_MAX_BYTES 0x4000u

#define SEC_ATTR_TYPE_INT64 1u
#define SEC_ATTR_TYPE_UINT64 2u
#define SEC_ATTR_TYPE_STRING 3u
#define SEC_ATTR_TYPE_FQBN 4u
#define SEC_ATTR_TYPE_SID 5u
#define SEC_ATTR_TYPE_BOOLEAN 6u
#define SEC_ATTR_TYPE_OCTET_STRING 16u

#define SEC_ATTR_OP_NONE 0u
#define SEC_ATTR_OP_REPLACE_ALL 1u
#define SEC_ATTR_OP_ADD 2u
#define SEC_ATTR_OP_DELETE 3u
#define SEC_ATTR_OP_REPLACE 4u

#define SEC_ATTR_FLAG_NON_INHERITABLE 0x0001u
#define SEC_ATTR_FLAG_DISABLED_BY_DEFAULT 0x0008u
#define SEC_ATTR_FLAG_DISABLED 0x0010u
#define SEC_ATTR_FLAG_MANDATORY 0x0020u

typedef struct {
  UNICODE_STRING Name;
  USHORT ValueType;
  USHORT Reserved;
  ULONG Flags;
  ULONG ValueCount;
  PVOID Values;
} RAW_SEC_ATTR_V1;

typedef struct {
  USHORT Version;
  USHORT Reserved;
  ULONG AttributeCount;
  RAW_SEC_ATTR_V1 *Attribute;
} RAW_SEC_ATTR_INFO;

typedef struct {
  RAW_SEC_ATTR_INFO *Attributes;
  ULONG *Operations;
} RAW_SEC_ATTR_AND_OP;

typedef struct {
  ULONG64 Version;
  UNICODE_STRING Name;
} RAW_FQBN_VALUE;

typedef struct {
  PVOID Value;
  ULONG Length;
} RAW_OCTET_VALUE;

typedef struct SEP_SEC_ATTR_VAL {
  ULONG64 Quad;
  ULONG Bytes;
  PUCHAR Data;
} SEP_SEC_ATTR_VAL;

typedef struct SEP_SEC_ATTR {
  PWCHAR Name;
  USHORT NameBytes;
  USHORT ValueType;
  ULONG Flags;
  ULONG ValueCount;
  SEP_SEC_ATTR_VAL *Values;
} SEP_SEC_ATTR;

struct SEP_ATTR_LIST {
  ULONG Count;
  SEP_SEC_ATTR *Items;
};

typedef struct SEP_TOKEN_EXTRA {
  struct SEP_TOKEN_EXTRA *Next;
  ULONG64 TokenId;
  SEP_ATTR_LIST SecAttrs;
  SEP_ATTR_LIST SingletonAttrs;
  SEP_ATTR_LIST UserClaims;
  SEP_ATTR_LIST DeviceClaims;
  SEP_ATTR_LIST RestrictedUserClaims;
  SEP_ATTR_LIST RestrictedDeviceClaims;
  SEP_GROUP *DeviceGroups;
  ULONG DeviceGroupCount;
  SEP_GROUP *RestrictedDeviceGroups;
  ULONG RestrictedDeviceGroupCount;
} SEP_TOKEN_EXTRA;

static SEP_TOKEN_EXTRA *g_token_extras;

static void free_sec_attr(SEP_SEC_ATTR *a)
{
  if (a->Name)
    ExFreePool(a->Name);
  if (a->Values) {
    for (ULONG i = 0; i < a->ValueCount; i++) {
      if (a->Values[i].Data)
        ExFreePool(a->Values[i].Data);
    }
    ExFreePool(a->Values);
  }
  memset(a, 0, sizeof(*a));
}

static void free_attr_list(SEP_ATTR_LIST *list)
{
  if (!list->Items)
    return;
  for (ULONG i = 0; i < list->Count; i++)
    free_sec_attr(&list->Items[i]);
  ExFreePool(list->Items);
  list->Items = nullptr;
  list->Count = 0;
}

static BOOLEAN clone_sec_attr(const SEP_SEC_ATTR *src, SEP_SEC_ATTR *dst)
{
  memset(dst, 0, sizeof(*dst));
  dst->NameBytes = src->NameBytes;
  dst->ValueType = src->ValueType;
  dst->Flags = src->Flags;
  dst->ValueCount = src->ValueCount;
  if (src->NameBytes) {
    dst->Name = ExAllocatePool2(POOL_FLAG_NON_PAGED, src->NameBytes, TAG_ATTR);
    if (!dst->Name)
      return FALSE;
    memcpy(dst->Name, src->Name, src->NameBytes);
  }
  if (src->ValueCount) {
    dst->Values = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)src->ValueCount * sizeof(SEP_SEC_ATTR_VAL),
      TAG_ATTR);
    if (!dst->Values) {
      free_sec_attr(dst);
      return FALSE;
    }
    for (ULONG i = 0; i < src->ValueCount; i++) {
      dst->Values[i].Quad = src->Values[i].Quad;
      dst->Values[i].Bytes = src->Values[i].Bytes;
      if (src->Values[i].Bytes && src->Values[i].Data) {
        dst->Values[i].Data =
          ExAllocatePool2(POOL_FLAG_NON_PAGED, src->Values[i].Bytes, TAG_ATTR);
        if (!dst->Values[i].Data) {
          free_sec_attr(dst);
          return FALSE;
        }
        memcpy(dst->Values[i].Data, src->Values[i].Data, src->Values[i].Bytes);
      }
    }
  }
  return TRUE;
}

static BOOLEAN clone_attr_list(const SEP_ATTR_LIST *src, SEP_ATTR_LIST *dst)
{
  dst->Count = 0;
  dst->Items = nullptr;
  if (!src->Count)
    return TRUE;
  dst->Items = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)src->Count * sizeof(SEP_SEC_ATTR), TAG_ATTR);
  if (!dst->Items)
    return FALSE;
  for (ULONG i = 0; i < src->Count; i++) {
    if (!clone_sec_attr(&src->Items[i], &dst->Items[i])) {
      dst->Count = i;
      free_attr_list(dst);
      return FALSE;
    }
    dst->Count = i + 1;
  }
  return TRUE;
}

static BOOLEAN attr_name_equal(const SEP_SEC_ATTR *a, PCUNICODE_STRING name)
{
  UNICODE_STRING u = {a->NameBytes, a->NameBytes, a->Name};
  return RtlEqualUnicodeString(&u, name, TRUE);
}

static BOOLEAN attr_value_type_valid(USHORT vt)
{
  return (vt >= SEC_ATTR_TYPE_INT64 && vt <= SEC_ATTR_TYPE_BOOLEAN) ||
         vt == SEC_ATTR_TYPE_OCTET_STRING;
}

static NTSTATUS capture_attr_values(KPROCESSOR_MODE mode, USHORT vt,
                                    ULONG count, PVOID src,
                                    SEP_SEC_ATTR_VAL **out)
{
  *out = nullptr;
  if (!count)
    return STATUS_SUCCESS;
  if (!src || count > SEP_ATTR_MAX_VALUES)
    return STATUS_INVALID_PARAMETER;

  SEP_SEC_ATTR_VAL *vals = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)count * sizeof(*vals), TAG_ATTR);
  if (!vals)
    return STATUS_INSUFFICIENT_RESOURCES;

  NTSTATUS status = STATUS_SUCCESS;
  for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
    if (vt == SEC_ATTR_TYPE_INT64 || vt == SEC_ATTR_TYPE_UINT64 ||
        vt == SEC_ATTR_TYPE_BOOLEAN) {
      status = read_from(mode, &vals[i].Quad,
                         (const UCHAR *)src + (SIZE_T)i * sizeof(ULONG64),
                         sizeof(ULONG64));
    }
    else if (vt == SEC_ATTR_TYPE_STRING) {
      UNICODE_STRING us;
      status = read_from(mode, &us,
                         (const UCHAR *)src + (SIZE_T)i * sizeof(us),
                         sizeof(us));
      if (NT_SUCCESS(status) &&
          ((us.Length & 1) || us.Length > SEP_ATTR_MAX_BYTES))
        status = STATUS_INVALID_PARAMETER;
      if (NT_SUCCESS(status) && us.Length) {
        if (!us.Buffer) {
          status = STATUS_INVALID_PARAMETER;
        }
        else {
          vals[i].Data =
            ExAllocatePool2(POOL_FLAG_NON_PAGED, us.Length, TAG_ATTR);
          if (!vals[i].Data)
            status = STATUS_INSUFFICIENT_RESOURCES;
          else
            status = read_from(mode, vals[i].Data, us.Buffer, us.Length);
          vals[i].Bytes = us.Length;
        }
      }
    }
    else if (vt == SEC_ATTR_TYPE_FQBN) {
      RAW_FQBN_VALUE fq;
      status = read_from(mode, &fq,
                         (const UCHAR *)src + (SIZE_T)i * sizeof(fq),
                         sizeof(fq));
      if (NT_SUCCESS(status) &&
          ((fq.Name.Length & 1) || fq.Name.Length > SEP_ATTR_MAX_BYTES))
        status = STATUS_INVALID_PARAMETER;
      if (NT_SUCCESS(status)) {
        vals[i].Quad = fq.Version;
        if (fq.Name.Length) {
          if (!fq.Name.Buffer) {
            status = STATUS_INVALID_PARAMETER;
          }
          else {
            vals[i].Data =
              ExAllocatePool2(POOL_FLAG_NON_PAGED, fq.Name.Length, TAG_ATTR);
            if (!vals[i].Data)
              status = STATUS_INSUFFICIENT_RESOURCES;
            else
              status = read_from(mode, vals[i].Data, fq.Name.Buffer,
                                 fq.Name.Length);
            vals[i].Bytes = fq.Name.Length;
          }
        }
      }
    }
    else {
      RAW_OCTET_VALUE oct;
      status = read_from(mode, &oct,
                         (const UCHAR *)src + (SIZE_T)i * sizeof(oct),
                         sizeof(oct));
      if (NT_SUCCESS(status) && oct.Length > SEP_ATTR_MAX_BYTES)
        status = STATUS_INVALID_PARAMETER;
      if (NT_SUCCESS(status) && oct.Length) {
        if (!oct.Value) {
          status = STATUS_INVALID_PARAMETER;
        }
        else {
          vals[i].Data =
            ExAllocatePool2(POOL_FLAG_NON_PAGED, oct.Length, TAG_ATTR);
          if (!vals[i].Data)
            status = STATUS_INSUFFICIENT_RESOURCES;
          else
            status = read_from(mode, vals[i].Data, oct.Value, oct.Length);
          vals[i].Bytes = oct.Length;
        }
      }
    }
  }

  if (!NT_SUCCESS(status)) {
    for (ULONG i = 0; i < count; i++) {
      if (vals[i].Data)
        ExFreePool(vals[i].Data);
    }
    ExFreePool(vals);
    return status;
  }
  *out = vals;
  return STATUS_SUCCESS;
}

static NTSTATUS capture_attr_list(KPROCESSOR_MODE mode, const void *user,
                                  SEP_ATTR_LIST *out)
{
  out->Count = 0;
  out->Items = nullptr;
  if (!user)
    return STATUS_SUCCESS;

  RAW_SEC_ATTR_INFO hdr;
  NTSTATUS status = read_from(mode, &hdr, user, sizeof(hdr));
  if (!NT_SUCCESS(status))
    return status;
  if (hdr.Version != 1 || hdr.Reserved != 0 ||
      hdr.AttributeCount > SEP_ATTR_MAX_COUNT)
    return STATUS_INVALID_PARAMETER;
  if (!hdr.AttributeCount)
    return STATUS_SUCCESS;
  if (!hdr.Attribute)
    return STATUS_INVALID_PARAMETER;

  SEP_SEC_ATTR *items = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)hdr.AttributeCount * sizeof(*items), TAG_ATTR);
  if (!items)
    return STATUS_INSUFFICIENT_RESOURCES;

  for (ULONG i = 0; i < hdr.AttributeCount && NT_SUCCESS(status); i++) {
    RAW_SEC_ATTR_V1 raw;
    status = read_from(mode, &raw,
                       (const UCHAR *)hdr.Attribute + (SIZE_T)i * sizeof(raw),
                       sizeof(raw));
    if (!NT_SUCCESS(status))
      break;
    if (!raw.Name.Length || (raw.Name.Length & 1) || !raw.Name.Buffer ||
        raw.Name.Length > SEP_ATTR_MAX_NAME || raw.Reserved != 0 ||
        !attr_value_type_valid(raw.ValueType)) {
      status = STATUS_INVALID_PARAMETER;
      break;
    }
    items[i].Name = ExAllocatePool2(POOL_FLAG_NON_PAGED, raw.Name.Length,
                                    TAG_ATTR);
    if (!items[i].Name) {
      status = STATUS_INSUFFICIENT_RESOURCES;
      break;
    }
    status = read_from(mode, items[i].Name, raw.Name.Buffer, raw.Name.Length);
    if (!NT_SUCCESS(status))
      break;
    items[i].NameBytes = raw.Name.Length;
    items[i].ValueType = raw.ValueType;
    items[i].Flags = raw.Flags;
    items[i].ValueCount = raw.ValueCount;
    status = capture_attr_values(mode, raw.ValueType, raw.ValueCount,
                                 raw.Values, &items[i].Values);
  }

  if (!NT_SUCCESS(status)) {
    for (ULONG i = 0; i < hdr.AttributeCount; i++)
      free_sec_attr(&items[i]);
    ExFreePool(items);
    return status;
  }
  out->Count = hdr.AttributeCount;
  out->Items = items;
  return STATUS_SUCCESS;
}

static SEP_TOKEN_EXTRA *extra_find_locked(ULONG64 token_id)
{
  for (SEP_TOKEN_EXTRA *e = g_token_extras; e; e = e->Next) {
    if (e->TokenId == token_id)
      return e;
  }
  return nullptr;
}

static SEP_TOKEN_EXTRA *extra_get_or_create_locked(ULONG64 token_id)
{
  SEP_TOKEN_EXTRA *e = extra_find_locked(token_id);
  if (e)
    return e;
  e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), TAG_ATTR);
  if (!e)
    return nullptr;
  e->TokenId = token_id;
  e->Next = g_token_extras;
  g_token_extras = e;
  return e;
}

static const SEP_ATTR_LIST *sep_token_attr_list(const TOKEN *t, ULONG which)
{
  SEP_TOKEN_EXTRA *e = extra_find_locked(t->TokenId);
  if (!e)
    return nullptr;
  if (which == 0)
    return e->SecAttrs.Count ? &e->SecAttrs : nullptr;
  if (which == 1)
    return e->SingletonAttrs.Count ? &e->SingletonAttrs : nullptr;
  if (which == 2)
    return e->UserClaims.Count ? &e->UserClaims : nullptr;
  if (which == 3)
    return e->DeviceClaims.Count ? &e->DeviceClaims : nullptr;
  return nullptr;
}

static ULONG sep_token_device_groups(const TOKEN *t, const SEP_GROUP **out)
{
  *out = nullptr;
  SEP_TOKEN_EXTRA *e = extra_find_locked(t->TokenId);
  if (!e || !e->DeviceGroupCount)
    return 0;
  *out = e->DeviceGroups;
  return e->DeviceGroupCount;
}

static void out_one_attr(OUTPUT *o, ULONG entry, const SEP_SEC_ATTR *a)
{
  ULONG name_at = out_alloc(o, a->NameBytes, 8);
  out_write(o, name_at, a->Name, a->NameBytes);
  ULONG len_pair = (ULONG)a->NameBytes | ((ULONG)a->NameBytes << 16);
  out_ulong(o, entry, len_pair);
  out_pointer(o, entry + 0x08, name_at);
  out_ulong(o, entry + 0x10, (ULONG)a->ValueType);
  out_ulong(o, entry + 0x14, a->Flags);
  out_ulong(o, entry + 0x18, a->ValueCount);

  if (!a->ValueCount)
    return;

  if (a->ValueType == SEC_ATTR_TYPE_INT64 ||
      a->ValueType == SEC_ATTR_TYPE_UINT64 ||
      a->ValueType == SEC_ATTR_TYPE_BOOLEAN) {
    ULONG vals = out_alloc(o, 8 * a->ValueCount, 8);
    out_pointer(o, entry + 0x20, vals);
    for (ULONG i = 0; i < a->ValueCount; i++)
      out_quad(o, vals + 8 * i, a->Values[i].Quad);
  }
  else if (a->ValueType == SEC_ATTR_TYPE_STRING) {
    ULONG vals = out_alloc(o, 16 * a->ValueCount, 8);
    out_pointer(o, entry + 0x20, vals);
    for (ULONG i = 0; i < a->ValueCount; i++) {
      ULONG b = a->Values[i].Bytes;
      ULONG lp = b | (b << 16);
      out_ulong(o, vals + 16 * i, lp);
      if (b && a->Values[i].Data) {
        ULONG d = out_alloc(o, b, 2);
        out_write(o, d, a->Values[i].Data, b);
        out_pointer(o, vals + 16 * i + 8, d);
      }
    }
  }
  else if (a->ValueType == SEC_ATTR_TYPE_FQBN) {
    ULONG vals = out_alloc(o, 24 * a->ValueCount, 8);
    out_pointer(o, entry + 0x20, vals);
    for (ULONG i = 0; i < a->ValueCount; i++) {
      ULONG b = a->Values[i].Bytes;
      ULONG lp = b | (b << 16);
      out_quad(o, vals + 24 * i, a->Values[i].Quad);
      out_ulong(o, vals + 24 * i + 8, lp);
      if (b && a->Values[i].Data) {
        ULONG d = out_alloc(o, b, 2);
        out_write(o, d, a->Values[i].Data, b);
        out_pointer(o, vals + 24 * i + 16, d);
      }
    }
  }
  else {
    ULONG vals = out_alloc(o, 16 * a->ValueCount, 8);
    out_pointer(o, entry + 0x20, vals);
    for (ULONG i = 0; i < a->ValueCount; i++) {
      ULONG b = a->Values[i].Bytes;
      out_ulong(o, vals + 16 * i + 8, b);
      if (b && a->Values[i].Data) {
        ULONG d = out_alloc(o, b, 4);
        out_write(o, d, a->Values[i].Data, b);
        out_pointer(o, vals + 16 * i, d);
      }
    }
  }
}

static void out_proc_unique_entry(OUTPUT *o, ULONG entry, const TOKEN *t)
{
  ULONG64 values[2];
  proc_unique(t, values);
  ULONG name = out_alloc(o, 0x20, 8);
  ULONG value = out_alloc(o, sizeof(values), 8);
  out_quad(o, entry, 0x200020);
  out_pointer(o, entry + 0x08, name);
  out_quad(o, entry + 0x10, 0x4100000002ull);
  out_quad(o, entry + 0x18, 2);
  out_pointer(o, entry + 0x20, value);
  out_write(o, name, proc_unique_name, 0x20);
  out_write(o, value, values, sizeof(values));
}

static void out_attr_list(OUTPUT *o, const SEP_ATTR_LIST *list,
                          BOOLEAN with_proc_unique, const TOKEN *t)
{
  ULONG total = (list ? list->Count : 0) + (with_proc_unique ? 1 : 0);
  ULONG head = out_alloc(o, 16, 8);
  out_quad(o, head, 1ull | ((ULONG64)total << 32));
  if (!total)
    return;
  ULONG array = out_alloc(o, 0x28 * total, 8);
  out_pointer(o, head + 8, array);
  ULONG idx = 0;
  if (with_proc_unique) {
    out_proc_unique_entry(o, array, t);
    idx = 1;
  }
  if (list) {
    for (ULONG i = 0; i < list->Count; i++, idx++)
      out_one_attr(o, array + 0x28 * idx, &list->Items[i]);
  }
}

static NTSTATUS query_sec_attrs_with_extra(PTOKEN token, PUNICODE_STRING names,
                                           ULONG count, PVOID info,
                                           ULONG length, PULONG returned)
{
  NTSTATUS status = write_length(returned, 0);
  if (!NT_SUCCESS(status))
    return status;

  UNICODE_STRING *wanted = nullptr;
  if (count) {
    if (count > SEP_ATTR_MAX_COUNT)
      return STATUS_INVALID_PARAMETER;
    wanted = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                             (SIZE_T)count * sizeof(UNICODE_STRING), TAG_OUT);
    if (!wanted)
      return STATUS_INSUFFICIENT_RESOURCES;
    for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
      UNICODE_STRING us;
      status = read_caller(&us, names + i, sizeof(us));
      if (!NT_SUCCESS(status))
        break;
      if (!us.Length || (us.Length & 1) || !us.Buffer ||
          us.Length > SEP_ATTR_MAX_NAME) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }
      wanted[i].Length = us.Length;
      wanted[i].MaximumLength = us.Length;
      wanted[i].Buffer =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, us.Length, TAG_OUT);
      if (!wanted[i].Buffer) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        break;
      }
      status = read_caller(wanted[i].Buffer, us.Buffer, us.Length);
    }
  }

  SEP_ATTR_LIST matched = {};
  BOOLEAN include_pu = FALSE;
  ULONG pu_slots = 0;
  UNICODE_STRING pu_name = {
    sizeof(proc_unique_name) - 2, sizeof(proc_unique_name),
    (PWSTR)proc_unique_name
  };

  if (NT_SUCCESS(status)) {
    ExAcquireFastMutex(&SeLock);
    SEP_TOKEN_EXTRA *e = extra_find_locked(token->TokenId);
    if (!count) {
      include_pu = TRUE;
      if (e && e->SecAttrs.Count && !clone_attr_list(&e->SecAttrs, &matched))
        status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else {
      matched.Items = ExAllocatePool2(
        POOL_FLAG_NON_PAGED, (SIZE_T)count * sizeof(SEP_SEC_ATTR), TAG_ATTR);
      if (!matched.Items) {
        status = STATUS_INSUFFICIENT_RESOURCES;
      }
      else {
        for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
          if (RtlEqualUnicodeString(&wanted[i], &pu_name, TRUE)) {
            pu_slots++;
            continue;
          }
          BOOLEAN found = FALSE;
          if (e) {
            for (ULONG j = 0; j < e->SecAttrs.Count; j++) {
              if (attr_name_equal(&e->SecAttrs.Items[j], &wanted[i])) {
                if (!clone_sec_attr(&e->SecAttrs.Items[j],
                                    &matched.Items[matched.Count]))
                  status = STATUS_INSUFFICIENT_RESOURCES;
                else
                  matched.Count++;
                found = TRUE;
                break;
              }
            }
          }
          if (NT_SUCCESS(status) && !found)
            status = STATUS_NOT_FOUND;
        }
      }
    }
    ExReleaseFastMutex(&SeLock);
  }

  if (wanted) {
    for (ULONG i = 0; i < count; i++) {
      if (wanted[i].Buffer)
        ExFreePool(wanted[i].Buffer);
    }
    ExFreePool(wanted);
  }

  if (!NT_SUCCESS(status)) {
    free_attr_list(&matched);
    return status;
  }

  ULONG total_pu = include_pu ? 1 : pu_slots;
  ULONG total_entries = total_pu + matched.Count;
  OUTPUT measure = {nullptr, (ULONG_PTR)info, 0, 0};
  ULONG head = out_alloc(&measure, 16, 8);
  (void)head;
  if (total_entries) {
    ULONG arr = out_alloc(&measure, 0x28 * total_entries, 8);
    for (ULONG i = 0; i < total_pu; i++)
      out_proc_unique_entry(&measure, arr + 0x28 * i, token);
    for (ULONG i = 0; i < matched.Count; i++)
      out_one_attr(&measure, arr + 0x28 * (total_pu + i), &matched.Items[i]);
  }

  status = write_length(returned, measure.Size);
  if (NT_SUCCESS(status) && length < measure.Size)
    status = STATUS_BUFFER_TOO_SMALL;

  if (NT_SUCCESS(status)) {
    PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, measure.Size, TAG_OUT);
    if (!buf) {
      status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else {
      OUTPUT fill = {buf, (ULONG_PTR)info, 0, 0};
      ULONG fh = out_alloc(&fill, 16, 8);
      out_quad(&fill, fh, 1ull | ((ULONG64)total_entries << 32));
      if (total_entries) {
        ULONG arr = out_alloc(&fill, 0x28 * total_entries, 8);
        out_pointer(&fill, fh + 8, arr);
        for (ULONG i = 0; i < total_pu; i++)
          out_proc_unique_entry(&fill, arr + 0x28 * i, token);
        for (ULONG i = 0; i < matched.Count; i++)
          out_one_attr(&fill, arr + 0x28 * (total_pu + i), &matched.Items[i]);
      }
      status = write_caller(info, buf, measure.Size);
      for (ULONG at = measure.Size; at < length && NT_SUCCESS(status);
           at += sizeof(g_zero_pad)) {
        ULONG chunk = length - at < sizeof(g_zero_pad) ? length - at
                                                       : sizeof(g_zero_pad);
        status = write_caller((PUCHAR)info + at, g_zero_pad, chunk);
      }
      ExFreePool(buf);
    }
  }

  free_attr_list(&matched);
  return status;
}

static NTSTATUS attr_list_append_or_replace(SEP_ATTR_LIST *list,
                                            const SEP_SEC_ATTR *item,
                                            BOOLEAN allow_replace)
{
  UNICODE_STRING name = {item->NameBytes, item->NameBytes, item->Name};
  for (ULONG i = 0; i < list->Count; i++) {
    if (attr_name_equal(&list->Items[i], &name)) {
      if (!allow_replace)
        return (NTSTATUS)0xC0000035L;
      SEP_SEC_ATTR copy;
      if (!clone_sec_attr(item, &copy))
        return STATUS_INSUFFICIENT_RESOURCES;
      free_sec_attr(&list->Items[i]);
      list->Items[i] = copy;
      return STATUS_SUCCESS;
    }
  }

  SEP_SEC_ATTR *grown = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)(list->Count + 1) * sizeof(SEP_SEC_ATTR),
    TAG_ATTR);
  if (!grown)
    return STATUS_INSUFFICIENT_RESOURCES;
  if (list->Count)
    memcpy(grown, list->Items, (SIZE_T)list->Count * sizeof(SEP_SEC_ATTR));
  if (!clone_sec_attr(item, &grown[list->Count])) {
    ExFreePool(grown);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  if (list->Items)
    ExFreePool(list->Items);
  list->Items = grown;
  list->Count++;
  return STATUS_SUCCESS;
}

static void attr_list_delete(SEP_ATTR_LIST *list, PCUNICODE_STRING name)
{
  for (ULONG i = 0; i < list->Count; i++) {
    if (attr_name_equal(&list->Items[i], name)) {
      free_sec_attr(&list->Items[i]);
      for (ULONG j = i + 1; j < list->Count; j++)
        list->Items[j - 1] = list->Items[j];
      list->Count--;
      if (!list->Count && list->Items) {
        ExFreePool(list->Items);
        list->Items = nullptr;
      }
      return;
    }
  }
}

NTSTATUS SepSetSecurityAttributesToken(PTOKEN token, KPROCESSOR_MODE mode,
                                       BOOLEAN singleton, PVOID info,
                                       ULONG length, PBOOLEAN set_singleton)
{
  if (set_singleton)
    *set_singleton = FALSE;
  if (!info)
    return STATUS_INVALID_PARAMETER;
  if (length < sizeof(RAW_SEC_ATTR_AND_OP))
    return STATUS_INFO_LENGTH_MISMATCH;

  RAW_SEC_ATTR_AND_OP req;
  NTSTATUS status = read_from(mode, &req, info, sizeof(req));
  if (!NT_SUCCESS(status))
    return status;

  SEP_ATTR_LIST captured = {};
  if (req.Attributes) {
    status = capture_attr_list(mode, req.Attributes, &captured);
    if (!NT_SUCCESS(status))
      return status;
  }

  ULONG *ops = nullptr;
  if (captured.Count) {
    if (!req.Operations) {
      free_attr_list(&captured);
      return STATUS_INVALID_PARAMETER;
    }
    ops = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                          (SIZE_T)captured.Count * sizeof(ULONG), TAG_ATTR);
    if (!ops) {
      free_attr_list(&captured);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = read_from(mode, ops, req.Operations,
                       (SIZE_T)captured.Count * sizeof(ULONG));
    if (NT_SUCCESS(status)) {
      for (ULONG i = 0; i < captured.Count; i++) {
        if (ops[i] > SEC_ATTR_OP_REPLACE) {
          status = STATUS_INVALID_PARAMETER;
          break;
        }
      }
    }
    if (!NT_SUCCESS(status)) {
      ExFreePool(ops);
      free_attr_list(&captured);
      return status;
    }
  }
  else if (req.Operations) {
    ULONG single_op = 0;
    status = read_from(mode, &single_op, req.Operations, sizeof(single_op));
    if (!NT_SUCCESS(status)) {
      free_attr_list(&captured);
      return status;
    }
    if (single_op > SEC_ATTR_OP_REPLACE) {
      free_attr_list(&captured);
      return STATUS_INVALID_PARAMETER;
    }
    if (single_op == SEC_ATTR_OP_REPLACE_ALL) {
      ExAcquireFastMutex(&SeLock);
      SEP_TOKEN_EXTRA *e = extra_find_locked(token->TokenId);
      if (e) {
        SEP_ATTR_LIST *target = singleton ? &e->SingletonAttrs : &e->SecAttrs;
        free_attr_list(target);
        token->ModifiedId = SepAllocateLuid();
      }
      ExReleaseFastMutex(&SeLock);
    }
    free_attr_list(&captured);
    return STATUS_SUCCESS;
  }

  BOOLEAN did_set = FALSE;
  ExAcquireFastMutex(&SeLock);
  SEP_TOKEN_EXTRA *e = extra_get_or_create_locked(token->TokenId);
  if (!e) {
    status = STATUS_INSUFFICIENT_RESOURCES;
  }
  else {
    SEP_ATTR_LIST *target = singleton ? &e->SingletonAttrs : &e->SecAttrs;
    for (ULONG i = 0; i < captured.Count && NT_SUCCESS(status); i++) {
      UNICODE_STRING uname = {
        captured.Items[i].NameBytes, captured.Items[i].NameBytes,
        captured.Items[i].Name
      };
      switch (ops[i]) {
      case SEC_ATTR_OP_NONE:
        break;
      case SEC_ATTR_OP_REPLACE_ALL:
        free_attr_list(target);
        status = attr_list_append_or_replace(target, &captured.Items[i], TRUE);
        if (NT_SUCCESS(status))
          did_set = TRUE;
        break;
      case SEC_ATTR_OP_ADD:
        status =
          attr_list_append_or_replace(target, &captured.Items[i], FALSE);
        if (NT_SUCCESS(status))
          did_set = TRUE;
        break;
      case SEC_ATTR_OP_DELETE:
        attr_list_delete(target, &uname);
        break;
      case SEC_ATTR_OP_REPLACE:
        status = attr_list_append_or_replace(target, &captured.Items[i], TRUE);
        if (NT_SUCCESS(status))
          did_set = TRUE;
        break;
      default:
        status = STATUS_INVALID_PARAMETER;
        break;
      }
    }
    if (NT_SUCCESS(status) && captured.Count)
      token->ModifiedId = SepAllocateLuid();
  }
  ExReleaseFastMutex(&SeLock);

  if (ops)
    ExFreePool(ops);
  free_attr_list(&captured);
  if (NT_SUCCESS(status) && singleton && set_singleton)
    *set_singleton = did_set;
  return status;
}

NTSTATUS NTAPI NtCreateTokenEx(
  PHANDLE token_handle, ACCESS_MASK desired_access,
  POBJECT_ATTRIBUTES object_attributes, ULONG token_type,
  PLUID authentication_id, PLARGE_INTEGER expiration_time, PVOID token_user,
  PVOID token_groups, PVOID token_privileges, PVOID user_attributes,
  PVOID device_attributes, PVOID device_groups, PVOID token_mandatory_policy,
  PVOID token_owner, PVOID token_primary_group, PVOID token_default_dacl,
  PVOID token_source)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  ULONG policy = 1;
  BOOLEAN has_policy = FALSE;
  NTSTATUS status = STATUS_SUCCESS;

  if (token_mandatory_policy) {
    status = read_from(mode, &policy, token_mandatory_policy, sizeof(policy));
    if (!NT_SUCCESS(status))
      return status;
    if (policy & ~3u)
      return STATUS_INVALID_PARAMETER;
    has_policy = TRUE;
  }

  SEP_ATTR_LIST user_claims = {};
  SEP_ATTR_LIST device_claims = {};
  SEP_GROUP *dev_groups = nullptr;
  ULONG dev_group_count = 0;

  if (user_attributes)
    status = capture_attr_list(mode, user_attributes, &user_claims);
  if (NT_SUCCESS(status) && device_attributes)
    status = capture_attr_list(mode, device_attributes, &device_claims);
  if (NT_SUCCESS(status) && device_groups)
    status = capture_groups_from(mode, device_groups, &dev_groups,
                                 &dev_group_count);
  if (!NT_SUCCESS(status)) {
    free_attr_list(&user_claims);
    free_attr_list(&device_claims);
    if (dev_groups)
      ExFreePool(dev_groups);
    return status;
  }

  HANDLE created = nullptr;
  PKTHREAD kthread = KiCurrentThread();
  KPROCESSOR_MODE saved = kthread->PreviousMode;
  status = NtCreateToken(
    token_handle, desired_access, object_attributes, token_type,
    authentication_id, expiration_time, token_user, token_groups,
    token_privileges, token_owner, token_primary_group, token_default_dacl,
    token_source);
  if (!NT_SUCCESS(status)) {
    free_attr_list(&user_claims);
    free_attr_list(&device_claims);
    if (dev_groups)
      ExFreePool(dev_groups);
    return status;
  }

  if (has_policy || user_claims.Count || device_claims.Count ||
      dev_group_count) {
    status = read_from(saved, &created, token_handle, sizeof(created));
    PTOKEN t = nullptr;
    if (NT_SUCCESS(status)) {
      status = ObReferenceHandle(created, SeTokenObjectType, KernelMode,
                                 (PVOID *)&t, nullptr);
    }
    if (NT_SUCCESS(status) && t) {
      ExAcquireFastMutex(&SeLock);
      if (has_policy)
        t->MandatoryPolicy = policy;
      if (user_claims.Count || device_claims.Count || dev_group_count) {
        SEP_TOKEN_EXTRA *e = extra_get_or_create_locked(t->TokenId);
        if (!e) {
          status = STATUS_INSUFFICIENT_RESOURCES;
        }
        else {
          e->UserClaims = user_claims;
          e->DeviceClaims = device_claims;
          e->DeviceGroups = dev_groups;
          e->DeviceGroupCount = dev_group_count;
          memset(&user_claims, 0, sizeof(user_claims));
          memset(&device_claims, 0, sizeof(device_claims));
          dev_groups = nullptr;
          dev_group_count = 0;
        }
      }
      ExReleaseFastMutex(&SeLock);
      ObDereferenceObject(t);
    }
  }

  free_attr_list(&user_claims);
  free_attr_list(&device_claims);
  if (dev_groups)
    ExFreePool(dev_groups);
  return status;
}

static NTSTATUS capture_name_array(KPROCESSOR_MODE mode, PUNICODE_STRING src,
                                   ULONG count, UNICODE_STRING **out)
{
  *out = nullptr;
  if (!count)
    return STATUS_SUCCESS;
  if (!src || count > SEP_ATTR_MAX_COUNT)
    return STATUS_INVALID_PARAMETER;

  UNICODE_STRING *arr = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)count * sizeof(*arr), TAG_ATTR);
  if (!arr)
    return STATUS_INSUFFICIENT_RESOURCES;

  NTSTATUS status = STATUS_SUCCESS;
  for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
    UNICODE_STRING us;
    status = read_from(mode, &us, src + i, sizeof(us));
    if (!NT_SUCCESS(status))
      break;
    if (!us.Length || (us.Length & 1) || !us.Buffer ||
        us.Length > SEP_ATTR_MAX_NAME) {
      status = STATUS_INVALID_PARAMETER;
      break;
    }
    arr[i].Length = us.Length;
    arr[i].MaximumLength = us.Length;
    arr[i].Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, us.Length, TAG_ATTR);
    if (!arr[i].Buffer) {
      status = STATUS_INSUFFICIENT_RESOURCES;
      break;
    }
    status = read_from(mode, arr[i].Buffer, us.Buffer, us.Length);
  }

  if (!NT_SUCCESS(status)) {
    for (ULONG i = 0; i < count; i++) {
      if (arr[i].Buffer)
        ExFreePool(arr[i].Buffer);
    }
    ExFreePool(arr);
    return status;
  }
  *out = arr;
  return STATUS_SUCCESS;
}

static void free_name_array(UNICODE_STRING *arr, ULONG count)
{
  if (!arr)
    return;
  for (ULONG i = 0; i < count; i++) {
    if (arr[i].Buffer)
      ExFreePool(arr[i].Buffer);
  }
  ExFreePool(arr);
}

static void disable_claims_by_name(SEP_ATTR_LIST *list,
                                   const UNICODE_STRING *names, ULONG count,
                                   BOOLEAN *changed)
{
  for (ULONG i = 0; i < count; i++) {
    for (ULONG j = 0; j < list->Count; j++) {
      if (attr_name_equal(&list->Items[j], &names[i])) {
        list->Items[j].Flags |= SEC_ATTR_FLAG_DISABLED;
        *changed = TRUE;
      }
    }
  }
}

NTSTATUS NTAPI NtFilterTokenEx(
  HANDLE existing_token_handle, ULONG flags, PVOID sids_to_disable,
  PVOID privileges_to_delete, PVOID restricted_sids,
  ULONG disable_user_claims_count, PUNICODE_STRING user_claims_to_disable,
  ULONG disable_device_claims_count, PUNICODE_STRING device_claims_to_disable,
  PVOID device_groups_to_disable, PVOID restricted_user_attributes,
  PVOID restricted_device_attributes, PVOID restricted_device_groups,
  PHANDLE new_token_handle)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if ((disable_user_claims_count && !user_claims_to_disable) ||
      (disable_device_claims_count && !device_claims_to_disable))
    return STATUS_INVALID_PARAMETER;

  SEP_GROUP *disable = nullptr;
  SEP_GROUP *restricting = nullptr;
  SEP_GROUP *dev_disable = nullptr;
  SEP_GROUP *dev_restrict = nullptr;
  ULONG disable_count = 0;
  ULONG restrict_count = 0;
  ULONG delete_count = 0;
  ULONG dev_disable_count = 0;
  ULONG dev_restrict_count = 0;
  ULONG *luids = nullptr;
  ULONG *priv_attrs = nullptr;
  UNICODE_STRING *user_disable = nullptr;
  UNICODE_STRING *device_disable = nullptr;
  SEP_ATTR_LIST rest_user = {};
  SEP_ATTR_LIST rest_device = {};

  NTSTATUS status = capture_groups(sids_to_disable, &disable, &disable_count);
  if (NT_SUCCESS(status)) {
    status = capture_privileges(privileges_to_delete, &luids, &priv_attrs,
                                &delete_count);
  }
  if (NT_SUCCESS(status))
    status = capture_groups(restricted_sids, &restricting, &restrict_count);
  for (ULONG i = 0; NT_SUCCESS(status) && i < restrict_count; i++) {
    if (restricting[i].Attributes)
      status = STATUS_INVALID_PARAMETER;
  }
  if (NT_SUCCESS(status)) {
    status = capture_name_array(mode, user_claims_to_disable,
                                disable_user_claims_count, &user_disable);
  }
  if (NT_SUCCESS(status)) {
    status = capture_name_array(mode, device_claims_to_disable,
                                disable_device_claims_count, &device_disable);
  }
  if (NT_SUCCESS(status)) {
    status = capture_groups(device_groups_to_disable, &dev_disable,
                            &dev_disable_count);
  }
  if (NT_SUCCESS(status))
    status = capture_attr_list(mode, restricted_user_attributes, &rest_user);
  if (NT_SUCCESS(status)) {
    status =
      capture_attr_list(mode, restricted_device_attributes, &rest_device);
  }
  if (NT_SUCCESS(status)) {
    status = capture_groups(restricted_device_groups, &dev_restrict,
                            &dev_restrict_count);
  }

  PTOKEN source = nullptr;
  PTOKEN filtered = nullptr;
  if (NT_SUCCESS(status)) {
    status = SepReferenceTokenByHandle(existing_token_handle, TOKEN_DUPLICATE,
                                       &source, nullptr);
  }
  if (NT_SUCCESS(status)) {
    for (ULONG i = 0; i < restrict_count; i++) {
      ULONG first =
        restricting[i].Sid[1] ? ((ULONG *)(restricting[i].Sid + 8))[0] : 0;
      if (restricting[i].Sid[7] == 15 && restricting[i].Sid[1] &&
          (first == 2 || first == 3))
        status = STATUS_INVALID_PARAMETER;
    }
  }

  if (NT_SUCCESS(status)) {
    ExAcquireFastMutex(&SeLock);
    status = SepFilter(source, flags, disable_count, disable, delete_count,
                       luids, restrict_count, restricting, &filtered);
    if (NT_SUCCESS(status)) {
      PTOKEN pt = PsCurrentProcess()->Token;
      if ((flags & SANDBOX_INERT) && pt && SepIsSystemToken(pt))
        filtered->Flags |= TOKEN_SANDBOX_INERT;

      SEP_TOKEN_EXTRA *src_extra = extra_find_locked(source->TokenId);
      BOOLEAN need_extra = src_extra != nullptr || rest_user.Count ||
                           rest_device.Count || dev_restrict_count;
      if (need_extra) {
        SEP_TOKEN_EXTRA *dst_extra =
          extra_get_or_create_locked(filtered->TokenId);
        if (!dst_extra) {
          status = STATUS_INSUFFICIENT_RESOURCES;
        }
        else {
          BOOLEAN ok = TRUE;
          if (src_extra) {
            ok = clone_attr_list(&src_extra->SecAttrs, &dst_extra->SecAttrs) &&
                 clone_attr_list(&src_extra->UserClaims,
                                 &dst_extra->UserClaims) &&
                 clone_attr_list(&src_extra->DeviceClaims,
                                 &dst_extra->DeviceClaims);
            if (ok && src_extra->DeviceGroupCount) {
              SIZE_T bytes =
                (SIZE_T)src_extra->DeviceGroupCount * sizeof(SEP_GROUP);
              dst_extra->DeviceGroups =
                ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, TAG_ATTR);
              if (!dst_extra->DeviceGroups) {
                ok = FALSE;
              }
              else {
                memcpy(dst_extra->DeviceGroups, src_extra->DeviceGroups, bytes);
                dst_extra->DeviceGroupCount = src_extra->DeviceGroupCount;
              }
            }
          }
          if (!ok) {
            status = STATUS_INSUFFICIENT_RESOURCES;
          }
          else {
            BOOLEAN changed = FALSE;
            disable_claims_by_name(&dst_extra->UserClaims, user_disable,
                                   disable_user_claims_count, &changed);
            disable_claims_by_name(&dst_extra->DeviceClaims, device_disable,
                                   disable_device_claims_count, &changed);
            for (ULONG i = 0; i < dst_extra->DeviceGroupCount; i++) {
              for (ULONG j = 0; j < dev_disable_count; j++) {
                if (SepSidEqual(dst_extra->DeviceGroups[i].Sid,
                                dev_disable[j].Sid)) {
                  dst_extra->DeviceGroups[i].Attributes =
                    (dst_extra->DeviceGroups[i].Attributes & ~0xFu) |
                    SE_GROUP_USE_FOR_DENY_ONLY;
                  changed = TRUE;
                }
              }
            }
            if (rest_user.Count) {
              dst_extra->RestrictedUserClaims = rest_user;
              memset(&rest_user, 0, sizeof(rest_user));
              filtered->Flags |= TOKEN_IS_RESTRICTED | TOKEN_IS_FILTERED;
            }
            if (rest_device.Count) {
              dst_extra->RestrictedDeviceClaims = rest_device;
              memset(&rest_device, 0, sizeof(rest_device));
              filtered->Flags |= TOKEN_IS_RESTRICTED | TOKEN_IS_FILTERED;
            }
            if (dev_restrict_count) {
              dst_extra->RestrictedDeviceGroups = dev_restrict;
              dst_extra->RestrictedDeviceGroupCount = dev_restrict_count;
              dev_restrict = nullptr;
              dev_restrict_count = 0;
              filtered->Flags |= TOKEN_IS_RESTRICTED | TOKEN_IS_FILTERED;
            }
            if (changed)
              filtered->Flags |= TOKEN_IS_FILTERED;
          }
        }
      }
    }
    ExReleaseFastMutex(&SeLock);
  }

  if (source)
    ObDereferenceObject(source);
  if (disable)
    ExFreePool(disable);
  if (restricting)
    ExFreePool(restricting);
  if (dev_disable)
    ExFreePool(dev_disable);
  if (dev_restrict)
    ExFreePool(dev_restrict);
  if (luids)
    ExFreePool(luids);
  free_name_array(user_disable, disable_user_claims_count);
  free_name_array(device_disable, disable_device_claims_count);
  free_attr_list(&rest_user);
  free_attr_list(&rest_device);

  if (!NT_SUCCESS(status)) {
    if (filtered)
      ObDereferenceObject(filtered);
    return status;
  }

  status = SepAssignTokenSecurity(filtered, nullptr, FALSE);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(filtered);
    return status;
  }
  return SepInsertToken(filtered, TOKEN_ALL_ACCESS, 0, new_token_handle);
}

static NTSTATUS adjust_claim_list(SEP_ATTR_LIST *current, BOOLEAN reset,
                                  const SEP_ATTR_LIST *wanted,
                                  SEP_ATTR_LIST *next_out,
                                  SEP_ATTR_LIST *prev_out, BOOLEAN *missing)
{
  memset(next_out, 0, sizeof(*next_out));
  memset(prev_out, 0, sizeof(*prev_out));
  if (!reset && (!wanted || !wanted->Count))
    return STATUS_SUCCESS;
  if (!clone_attr_list(current, next_out))
    return STATUS_INSUFFICIENT_RESOURCES;

  ULONG cap = next_out->Count ? next_out->Count : 1;
  prev_out->Items = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)cap * sizeof(SEP_SEC_ATTR), TAG_ATTR);
  if (!prev_out->Items) {
    free_attr_list(next_out);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  NTSTATUS status = STATUS_SUCCESS;
  if (reset) {
    for (ULONG i = 0; i < next_out->Count && NT_SUCCESS(status); i++) {
      ULONG old_flags = next_out->Items[i].Flags;
      ULONG new_flags = old_flags;
      if (old_flags & SEC_ATTR_FLAG_DISABLED_BY_DEFAULT)
        new_flags |= SEC_ATTR_FLAG_DISABLED;
      else
        new_flags &= ~SEC_ATTR_FLAG_DISABLED;
      if (new_flags != old_flags) {
        if (!clone_sec_attr(&next_out->Items[i],
                            &prev_out->Items[prev_out->Count])) {
          status = STATUS_INSUFFICIENT_RESOURCES;
          break;
        }
        prev_out->Count++;
        next_out->Items[i].Flags = new_flags;
      }
    }
  }
  else {
    for (ULONG w = 0; w < wanted->Count && NT_SUCCESS(status); w++) {
      UNICODE_STRING wname = {
        wanted->Items[w].NameBytes, wanted->Items[w].NameBytes,
        wanted->Items[w].Name
      };
      BOOLEAN found = FALSE;
      for (ULONG i = 0; i < next_out->Count; i++) {
        if (!attr_name_equal(&next_out->Items[i], &wname))
          continue;
        found = TRUE;
        ULONG old_flags = next_out->Items[i].Flags;
        ULONG new_flags = old_flags;
        if (wanted->Items[w].Flags & SEC_ATTR_FLAG_DISABLED) {
          if (old_flags & SEC_ATTR_FLAG_MANDATORY) {
            status = STATUS_CANT_DISABLE_MANDATORY;
            break;
          }
          new_flags |= SEC_ATTR_FLAG_DISABLED;
        }
        else {
          new_flags &= ~SEC_ATTR_FLAG_DISABLED;
        }
        if (new_flags != old_flags) {
          if (!clone_sec_attr(&next_out->Items[i],
                              &prev_out->Items[prev_out->Count])) {
            status = STATUS_INSUFFICIENT_RESOURCES;
            break;
          }
          prev_out->Count++;
          next_out->Items[i].Flags = new_flags;
        }
        break;
      }
      if (!found)
        *missing = TRUE;
    }
  }

  if (!NT_SUCCESS(status)) {
    free_attr_list(next_out);
    free_attr_list(prev_out);
  }
  return status;
}

static NTSTATUS write_attr_list_to_caller(const SEP_ATTR_LIST *list, PVOID dst,
                                          ULONG dst_len, PULONG ret_len)
{
  OUTPUT m = {nullptr, (ULONG_PTR)dst, 0, 0};
  out_attr_list(&m, list, FALSE, nullptr);
  if (ret_len) {
    NTSTATUS st = write_length(ret_len, m.Size);
    if (!NT_SUCCESS(st))
      return st;
  }
  if (!dst)
    return STATUS_SUCCESS;
  if (dst_len < m.Size)
    return STATUS_BUFFER_TOO_SMALL;
  PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, m.Size, TAG_OUT);
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  OUTPUT fill = {buf, (ULONG_PTR)dst, 0, 0};
  out_attr_list(&fill, list, FALSE, nullptr);
  NTSTATUS st = write_caller(dst, buf, m.Size);
  ExFreePool(buf);
  return st;
}

NTSTATUS NTAPI NtAdjustTokenClaimsAndDeviceGroups(
  HANDLE token_handle, BOOLEAN user_reset_to_default,
  BOOLEAN device_reset_to_default, BOOLEAN device_groups_reset_to_default,
  PVOID user_claims_to_add, PVOID device_claims_to_add,
  PVOID device_groups_to_add, ULONG user_claims_buffer_length,
  PVOID previous_user_claims, ULONG device_claims_buffer_length,
  PVOID previous_device_claims, ULONG device_groups_buffer_length,
  PVOID previous_device_groups, PULONG user_claims_return_length,
  PULONG device_claims_return_length, PULONG device_groups_return_length)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  SEP_ATTR_LIST wanted_user = {};
  SEP_ATTR_LIST wanted_device = {};
  SEP_GROUP *wanted_groups = nullptr;
  ULONG wanted_group_count = 0;
  NTSTATUS status = STATUS_SUCCESS;

  if (!user_reset_to_default && user_claims_to_add)
    status = capture_attr_list(mode, user_claims_to_add, &wanted_user);
  if (NT_SUCCESS(status) && !device_reset_to_default && device_claims_to_add)
    status = capture_attr_list(mode, device_claims_to_add, &wanted_device);
  if (NT_SUCCESS(status) && !device_groups_reset_to_default &&
      device_groups_to_add) {
    status = capture_groups_from(mode, device_groups_to_add, &wanted_groups,
                                 &wanted_group_count);
  }
  if (!NT_SUCCESS(status)) {
    free_attr_list(&wanted_user);
    free_attr_list(&wanted_device);
    if (wanted_groups)
      ExFreePool(wanted_groups);
    return status;
  }

  BOOLEAN need_query = previous_user_claims || previous_device_claims ||
                       previous_device_groups;
  PTOKEN t = nullptr;
  status = SepReferenceTokenByHandle(
    token_handle, TOKEN_ADJUST_GROUPS | (need_query ? TOKEN_QUERY : 0), &t,
    nullptr);
  if (!NT_SUCCESS(status)) {
    free_attr_list(&wanted_user);
    free_attr_list(&wanted_device);
    if (wanted_groups)
      ExFreePool(wanted_groups);
    return status;
  }

  SEP_ATTR_LIST next_user = {};
  SEP_ATTR_LIST prev_user = {};
  SEP_ATTR_LIST next_device = {};
  SEP_ATTR_LIST prev_device = {};
  SEP_GROUP *next_dg = nullptr;
  SEP_GROUP *prev_dg = nullptr;
  ULONG prev_dg_count = 0;
  ULONG cur_dg_count = 0;
  BOOLEAN missing = FALSE;
  ULONG need_user = 0;
  ULONG need_device = 0;
  ULONG need_dg = 0;

  ExAcquireFastMutex(&SeLock);
  SEP_TOKEN_EXTRA *e = extra_find_locked(t->TokenId);
  SEP_ATTR_LIST empty_list = {};
  SEP_ATTR_LIST *cur_user = e ? &e->UserClaims : &empty_list;
  SEP_ATTR_LIST *cur_device = e ? &e->DeviceClaims : &empty_list;

  status = adjust_claim_list(cur_user, user_reset_to_default, &wanted_user,
                             &next_user, &prev_user, &missing);
  if (NT_SUCCESS(status)) {
    status = adjust_claim_list(cur_device, device_reset_to_default,
                               &wanted_device, &next_device, &prev_device,
                               &missing);
  }

  if (NT_SUCCESS(status) &&
      (device_groups_reset_to_default || wanted_group_count)) {
    cur_dg_count = e ? e->DeviceGroupCount : 0;
    if (cur_dg_count) {
      next_dg = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                (SIZE_T)cur_dg_count * sizeof(SEP_GROUP) * 2,
                                TAG_ATTR);
      if (!next_dg) {
        status = STATUS_INSUFFICIENT_RESOURCES;
      }
      else {
        prev_dg = next_dg + cur_dg_count;
        memcpy(next_dg, e->DeviceGroups,
               (SIZE_T)cur_dg_count * sizeof(SEP_GROUP));
        for (ULONG i = 0; i < cur_dg_count && NT_SUCCESS(status); i++) {
          SEP_GROUP *g = &next_dg[i];
          if (g->Attributes & (SE_GROUP_USE_FOR_DENY_ONLY | SE_GROUP_INTEGRITY))
            continue;
          ULONG attrs = g->Attributes;
          if (device_groups_reset_to_default) {
            attrs = (attrs & SE_GROUP_ENABLED_BY_DEFAULT)
                      ? attrs | SE_GROUP_ENABLED
                      : attrs & ~SE_GROUP_ENABLED;
          }
          else {
            for (ULONG j = 0; j < wanted_group_count; j++) {
              if (!SepSidEqual(g->Sid, wanted_groups[j].Sid))
                continue;
              if (wanted_groups[j].Attributes & SE_GROUP_ENABLED)
                attrs |= SE_GROUP_ENABLED;
              else if (g->Attributes & SE_GROUP_MANDATORY)
                status = STATUS_CANT_DISABLE_MANDATORY;
              else
                attrs &= ~SE_GROUP_ENABLED;
            }
          }
          if (attrs != g->Attributes) {
            prev_dg[prev_dg_count++] = *g;
            g->Attributes = attrs;
          }
        }
      }
    }
    if (NT_SUCCESS(status) && !device_groups_reset_to_default) {
      for (ULONG j = 0; j < wanted_group_count; j++) {
        BOOLEAN found = FALSE;
        for (ULONG i = 0; i < cur_dg_count; i++) {
          if (SepSidEqual(next_dg[i].Sid, wanted_groups[j].Sid)) {
            found = TRUE;
            break;
          }
        }
        if (!found)
          missing = TRUE;
      }
    }
  }

  if (NT_SUCCESS(status)) {
    OUTPUT mu = {nullptr, (ULONG_PTR)previous_user_claims, 0, 0};
    out_attr_list(&mu, &prev_user, FALSE, nullptr);
    need_user = mu.Size;

    OUTPUT md = {nullptr, (ULONG_PTR)previous_device_claims, 0, 0};
    out_attr_list(&md, &prev_device, FALSE, nullptr);
    need_device = md.Size;

    need_dg = 8 + 16 * prev_dg_count;
    for (ULONG i = 0; i < prev_dg_count; i++)
      need_dg += SepSidLength(prev_dg[i].Sid);

    if ((previous_user_claims && user_claims_buffer_length < need_user) ||
        (previous_device_claims && device_claims_buffer_length < need_device) ||
        (previous_device_groups && device_groups_buffer_length < need_dg))
      status = STATUS_BUFFER_TOO_SMALL;
  }

  if (NT_SUCCESS(status)) {
    BOOLEAN modified = prev_user.Count || prev_device.Count || prev_dg_count;
    if (e) {
      if (user_reset_to_default || wanted_user.Count) {
        free_attr_list(&e->UserClaims);
        e->UserClaims = next_user;
        memset(&next_user, 0, sizeof(next_user));
      }
      if (device_reset_to_default || wanted_device.Count) {
        free_attr_list(&e->DeviceClaims);
        e->DeviceClaims = next_device;
        memset(&next_device, 0, sizeof(next_device));
      }
      if (next_dg && cur_dg_count) {
        memcpy(e->DeviceGroups, next_dg,
               (SIZE_T)cur_dg_count * sizeof(SEP_GROUP));
      }
    }
    if (modified)
      t->ModifiedId = SepAllocateLuid();
  }
  ExReleaseFastMutex(&SeLock);
  ObDereferenceObject(t);

  if (status == STATUS_BUFFER_TOO_SMALL) {
    if (user_claims_return_length)
      write_length(user_claims_return_length, need_user);
    if (device_claims_return_length)
      write_length(device_claims_return_length, need_device);
    if (device_groups_return_length)
      write_length(device_groups_return_length, need_dg);
  }
  else if (NT_SUCCESS(status)) {
    if (previous_user_claims || user_claims_return_length) {
      status = write_attr_list_to_caller(&prev_user, previous_user_claims,
                                         user_claims_buffer_length,
                                         user_claims_return_length);
    }
    if (NT_SUCCESS(status) &&
        (previous_device_claims || device_claims_return_length)) {
      status = write_attr_list_to_caller(&prev_device, previous_device_claims,
                                         device_claims_buffer_length,
                                         device_claims_return_length);
    }
    if (NT_SUCCESS(status) && previous_device_groups) {
      PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, need_dg, TAG_OUT);
      if (!out) {
        status = STATUS_INSUFFICIENT_RESOURCES;
      }
      else {
        OUTPUT og = {out, (ULONG_PTR)previous_device_groups, 0, 0};
        out_groups(&og, prev_dg, prev_dg_count, 0);
        status = write_caller(previous_device_groups, out, need_dg);
        ExFreePool(out);
      }
    }
    if (NT_SUCCESS(status) && device_groups_return_length)
      status = write_length(device_groups_return_length, need_dg);
  }

  free_attr_list(&wanted_user);
  free_attr_list(&wanted_device);
  free_attr_list(&next_user);
  free_attr_list(&prev_user);
  free_attr_list(&next_device);
  free_attr_list(&prev_device);
  if (wanted_groups)
    ExFreePool(wanted_groups);
  if (next_dg)
    ExFreePool(next_dg);

  if (NT_SUCCESS(status) && missing)
    return STATUS_NOT_ALL_ASSIGNED;
  return status;
}

NTSTATUS NTAPI NtRevertContainerImpersonation(void)
{
  return SepImpersonateClient(PsCurrentThread(), nullptr, FALSE, FALSE,
                              SecurityImpersonation);
}

NTSTATUS NTAPI SeCreateClientSecurity(PETHREAD client, PVOID qos,
                                      BOOLEAN remote, PVOID context);
NTSTATUS NTAPI SeCreateClientSecurityFromSubjectContext(PVOID subject,
                                                        PVOID qos,
                                                        BOOLEAN remote,
                                                        PVOID context);
ULONG NTAPI PsGetServerSiloServiceSessionId(PVOID silo);

NTSTATUS NTAPI SeCreateClientSecurityEx(PETHREAD client, PVOID qos,
                                        BOOLEAN remote, PVOID context)
{
  if (!client || !qos || !context)
    return STATUS_INVALID_PARAMETER;

  return SeCreateClientSecurity(client, qos, remote, context);
}

NTSTATUS NTAPI SeCreateClientSecurityFromSubjectContextEx(PVOID subject,
                                                          PVOID qos,
                                                          BOOLEAN remote,
                                                          PVOID context)
{
  if (!subject || !qos || !context)
    return STATUS_INVALID_PARAMETER;

  return SeCreateClientSecurityFromSubjectContext(subject, qos, remote,
                                                  context);
}

NTSTATUS NTAPI SeQuerySessionIdTokenEx(PVOID token, PULONG session_id,
                                       PBOOLEAN is_service_session)
{
  if (!token || !session_id || !is_service_session)
    return STATUS_INVALID_PARAMETER;

  ExAcquireFastMutex(&SeLock);
  ULONG sid = ((PTOKEN)token)->SessionId;
  ExReleaseFastMutex(&SeLock);

  *session_id = sid;
  *is_service_session =
    (sid == 0 || sid == PsGetServerSiloServiceSessionId(nullptr));
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI SeTokenIsWriteRestricted(PVOID token)
{
  if (!token)
    return FALSE;

  return (((PTOKEN)token)->Flags & TOKEN_WRITE_RESTRICTED) != 0;
}
