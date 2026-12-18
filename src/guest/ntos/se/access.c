/*
 * the access check of a descriptor against a token's sids and privileges. NtAccessCheck offers it to servers that
 * decide what a client may do, and SeCheckAccess is the kernel's check when user mode opens or creates an object, a
 * file or a key: the calling thread's token against the object's descriptor, in the order windows uses.
 *
 * a token is granted what the aces give its user and enabled groups, in order, minus what an ace denies them, plus
 * the owner's rights and, for enabled privileges, take ownership and access to the system list. restricted and app
 * container tokens are checked a second time against their restricting sids and get what both checks grant. the
 * mandatory label takes away what a lower integrity level may not do.
 */
#include "se.h"
#include <mime/ntrtlsec.h>

#define STATUS_INVALID_SECURITY_DESCR ((NTSTATUS)0xC0000079L)
#define STATUS_NO_IMPERSONATION_TOKEN ((NTSTATUS)0xC000005CL)
#define STATUS_GENERIC_NOT_MAPPED ((NTSTATUS)0xC00000E6L)

#define READ_CONTROL_ 0x00020000
#define WRITE_DAC_ 0x00040000
#define WRITE_OWNER_ 0x00080000
#define SYNCHRONIZE_ 0x00100000
#define GENERIC_BITS 0xF0000000u
#define SE_TAKE_OWNERSHIP_PRIVILEGE 9
#define SE_RELABEL_PRIVILEGE 32

#define PRIVILEGE_SET_HEADER 8
#define LUID_AND_ATTRIBUTES_SIZE 12

/* the sids a check matches aces against, with their token attributes. */
typedef struct {
    const SEP_GROUP *Groups;
    ULONG Count;
    BOOLEAN UserFirst; /* the first sid is the user, which cannot be disabled. */
    const UCHAR *Self; /* what an ace for principal self, S-1-5-10, stands for in this check, or NULL. */
} IDENTITY;

static const UCHAR g_owner_rights[12] = {1, 1, 0, 0, 0, 0, 0, 3, 4, 0, 0, 0};
static const UCHAR g_principal_self[12] = {1, 1, 0, 0, 0, 0, 0, 5, 10, 0, 0, 0};

static inline BOOLEAN sid_equal_fast(const UCHAR *a, const UCHAR *b)
{
  UCHAR n = a[1];
  if (n != b[1] || a[7] != b[7])
    return FALSE;
  if (n && n <= 15 &&
      *(const ULONG *)(a + 8 + 4 * (n - 1)) !=
        *(const ULONG *)(b + 8 + 4 * (n - 1)))
    return FALSE;
  return SepSidEqual(a, b);
}

static inline BOOLEAN sid_is_owner_rights(const UCHAR *sid)
{
  return sid[1] == 1 && sid[7] == 3 && SepSidEqual(sid, g_owner_rights);
}

static inline BOOLEAN sid_is_principal_self(const UCHAR *sid)
{
  return sid[1] == 1 && sid[7] == 5 && SepSidEqual(sid, g_principal_self);
}

static inline ACCESS_MASK map_generic_inline(ACCESS_MASK mask, const ULONG *m)
{
  if (mask & GENERIC_BITS) {
    if (mask & 0x80000000u)
      mask |= m[0];
    if (mask & 0x40000000u)
      mask |= m[1];
    if (mask & 0x20000000u)
      mask |= m[2];
    if (mask & 0x10000000u)
      mask |= m[3];
    mask &= ~GENERIC_BITS;
  }
  return mask;
}

static BOOLEAN identity_has(const IDENTITY *id, const UCHAR *sid, BOOLEAN deny)
{
  UCHAR sid_count = sid[1];
  UCHAR sid_auth = sid[7];
  ULONG sid_last = (sid_count && sid_count <= 15)
                     ? *(const ULONG *)(sid + 8 + 4 * (sid_count - 1))
                     : 0;

  for (ULONG i = 0; i < id->Count; i++) {
    const SEP_GROUP *g = &id->Groups[i];
    ULONG a = g->Attributes;
    if (i == 0 && id->UserFirst)
      a |= SE_GROUP_ENABLED;
    ULONG deny_mask = SE_GROUP_ENABLED | SE_GROUP_USE_FOR_DENY_ONLY;
    BOOLEAN usable = deny ? (a & deny_mask) != 0
                          : (a & SE_GROUP_ENABLED) &&
                                !(a & SE_GROUP_USE_FOR_DENY_ONLY);
    if (!usable)
      continue;
    if (g->Sid[1] != sid_count || g->Sid[7] != sid_auth)
      continue;
    if (sid_count && sid_count <= 15 &&
        *(const ULONG *)(g->Sid + 8 + 4 * (sid_count - 1)) != sid_last)
      continue;
    if (SepSidEqual(g->Sid, sid))
      return TRUE;
  }
  return FALSE;
}

/* the sid of an ace laid out like an access ace, or NULL for an ace without a sid. */
static const UCHAR *ace_sid(const UCHAR *ace)
{
    switch (ace[0]) {
    case ACCESS_ALLOWED_ACE_TYPE:
    case ACCESS_DENIED_ACE_TYPE:
    case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
    case ACCESS_DENIED_CALLBACK_ACE_TYPE:
        return ace + 8;
    case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
    case ACCESS_DENIED_OBJECT_ACE_TYPE:
    case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
    case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE: {
        ULONG flags = *(const ULONG *)(ace + 8);
        return ace + 12 + ((flags & 1) ? 16 : 0) + ((flags & 2) ? 16 : 0);
    }
    default:
        return nullptr;
    }
}

static BOOLEAN is_allow(UCHAR type)
{
    return type == ACCESS_ALLOWED_ACE_TYPE || type == ACCESS_ALLOWED_CALLBACK_ACE_TYPE ||
           type == ACCESS_ALLOWED_OBJECT_ACE_TYPE || type == ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE;
}

static void evaluate(const ACL *dacl, const UCHAR *owner, const IDENTITY *id,
                     const ULONG *mapping, BOOLEAN owns, ACCESS_MASK *allowed,
                     ACCESS_MASK *denied)
{
  (void)owner;
  ULONG ace_count = dacl->AceCount;
  if (!ace_count) {
    if (owns)
      *allowed |= READ_CONTROL_ | WRITE_DAC_;
    return;
  }

  const UCHAR *ace;
  BOOLEAN rights_entry = FALSE;
  if (owns) {
    ace = (const UCHAR *)(dacl + 1);
    for (ULONG i = 0; i < ace_count; i++, ace += *(const USHORT *)(ace + 2)) {
      const UCHAR *sid = ace_sid(ace);
      if (sid && !(ace[1] & INHERIT_ONLY_ACE) && sid_is_owner_rights(sid)) {
        rights_entry = TRUE;
        break;
      }
    }
    if (!rights_entry)
      *allowed |= READ_CONTROL_ | WRITE_DAC_;
  }

  ace = (const UCHAR *)(dacl + 1);
  for (ULONG i = 0; i < ace_count; i++, ace += *(const USHORT *)(ace + 2)) {
    const UCHAR *sid = ace_sid(ace);
    if (!sid || (ace[1] & INHERIT_ONLY_ACE) || *(const USHORT *)(ace + 2) < 12)
      continue;
    BOOLEAN allow = is_allow(ace[0]);
    if (id->Self && sid_is_principal_self(sid))
      sid = id->Self;
    BOOLEAN match = sid_is_owner_rights(sid) ? owns
                                             : identity_has(id, sid, !allow);
    if (!match)
      continue;
    ACCESS_MASK mask = map_generic_inline(*(const ULONG *)(ace + 4), mapping);
    if (allow)
      *allowed |= mask & ~*denied;
    else
      *denied |= mask & ~*allowed;
  }
}

/*
 * what an object's mandatory label lets a lower token do. a token that does not enforce the policy, or dominates the
 * object's level, loses nothing. a token below it keeps the read and execute rights and the standard rights that go
 * with them, and loses what the label policy names: no read up takes read rights, no execute up execute rights, no
 * write up write rights plus delete, write dac, write owner and system security. a right that is also a read or
 * execute right stays while the policy spares that one, so synchronize and read control survive no write up.
 */
#define MIC_STANDARD_WRITE 0x010D0000 /* delete, write dac, write owner, access system security. */

static ACCESS_MASK label_mask(const TOKEN *token, ULONG level, ULONG policy, const ULONG *mapping)
{
    if (!(token->MandatoryPolicy & 1) || SepIntegrityRid(token) >= level)
        return ~(ACCESS_MASK)0;
    ACCESS_MASK read = mapping[0], write = mapping[1], execute = mapping[2];
    ACCESS_MASK mask = read | execute | READ_CONTROL_ | SYNCHRONIZE_;
    BOOLEAN read_ok = !(policy & 2), execute_ok = !(policy & 4);
    if (policy & 2) {
        ACCESS_MASK keep = execute_ok ? ((~read & execute) | SYNCHRONIZE_) : 0;
        mask &= keep | ~(read | READ_CONTROL_);
    }
    if (policy & 4) {
        ACCESS_MASK keep = read_ok ? (read | READ_CONTROL_) : 0;
        mask &= ~(~keep & ((execute & ~read) | SYNCHRONIZE_));
    }
    if (policy & 1) {
        ACCESS_MASK keep = (execute_ok ? ((execute & ~read) | SYNCHRONIZE_) : 0) | (read_ok ? (read | READ_CONTROL_) : 0);
        mask &= ~(~keep & (write | MIC_STANDARD_WRITE));
    }
    return mask;
}

/* the level and policy of a descriptor's label ace, else medium and no write up. */
static void sd_label(const UCHAR *sd, ULONG *level, ULONG *policy)
{
    *level = 0x2000;
    *policy = 1;
    PACL sacl = nullptr;
    BOOLEAN present, defaulted;
    RtlGetSaclSecurityDescriptor((PSECURITY_DESCRIPTOR)sd, &present, &sacl, &defaulted);
    if (!present || !sacl)
        return;
    const UCHAR *ace = (const UCHAR *)(sacl + 1);
    for (ULONG i = 0; i < sacl->AceCount; i++, ace += *(const USHORT *)(ace + 2)) {
        if (ace[0] != SYSTEM_MANDATORY_LABEL_ACE_TYPE || *(const USHORT *)(ace + 2) < 16)
            continue;
        if (ace[1] & INHERIT_ONLY_ACE)
            return;
        const UCHAR *sid = ace + 8;
        /* a sid of another authority is not a label. */
        if (sid[1] && sid[7] == 16 && !sid[2] && !sid[3] && !sid[4] && !sid[5] && !sid[6])
            *level = *(const ULONG *)(sid + 8 + 4 * (sid[1] - 1));
        *policy = *(const ULONG *)(ace + 4);
        return;
    }
}

/* medium for a descriptor without a label. */
ULONG SeSdIntegrityLevel(const SD_BLOB *sd)
{
    ULONG level, policy;
    sd_label(sd->Data, &level, &policy);
    return level;
}

typedef struct {
    ACCESS_MASK Granted;    /* including what privileges add. */
    ACCESS_MASK ByList;     /* excluding it. */
    BOOLEAN HasSecurity, HasOwnership;
} VERDICT;

static BOOLEAN token_owns(const TOKEN *token, const UCHAR *owner)
{
  if (!owner)
    return FALSE;
  BOOLEAN found = FALSE;
  for (ULONG i = 0; i < token->GroupCount && !found; i++) {
    const SEP_GROUP *g = &token->Groups[i];
    if (((i == 0 && !(g->Attributes & SE_GROUP_USE_FOR_DENY_ONLY)) ||
         (g->Attributes & SE_GROUP_ENABLED)) &&
        sid_equal_fast(g->Sid, owner))
      found = TRUE;
  }
  if (!found || !token->RestrictedCount)
    return found;
  for (ULONG i = 0; i < token->RestrictedCount; i++) {
    if (sid_equal_fast(token->Restricted[i].Sid, owner))
      return (token->Restricted[i].Attributes & SE_GROUP_ENABLED) != 0;
  }
  return FALSE;
}

/* the most a token is granted of the descriptor, for the bits asked for or all of them. */
static void check_token(const PTOKEN token, const UCHAR *sd, const ULONG *mapping, const UCHAR *self, VERDICT *v)
{
    PSID owner = nullptr;
    PACL dacl = nullptr;
    BOOLEAN present, defaulted;
    RtlGetOwnerSecurityDescriptor((PSECURITY_DESCRIPTOR)sd, &owner, &defaulted);
    RtlGetDaclSecurityDescriptor((PSECURITY_DESCRIPTOR)sd, &present, &dacl, &defaulted);
    ACCESS_MASK everything = mapping[3] | 0x1F0000;
    ACCESS_MASK allowed = 0, denied = 0;
    IDENTITY normal = {token->Groups, token->GroupCount, TRUE, self};
    BOOLEAN owns = token_owns(token, owner);
    if (!present || !dacl)
        allowed = everything;
    else
        evaluate(dacl, owner, &normal, mapping, owns, &allowed, &denied);
    ACCESS_MASK granted = allowed & ~denied;

    /* a second pass against the restricting sids. a write restricted token only checks write rights there. */
    if (token->RestrictedCount) {
        IDENTITY restricting = {token->Restricted, token->RestrictedCount, FALSE, self};
        ACCESS_MASK second_allowed = 0, second_denied = 0;
        if (!present || !dacl)
            second_allowed = everything;
        else
            evaluate(dacl, owner, &restricting, mapping, owns, &second_allowed, &second_denied);
        ACCESS_MASK second = second_allowed & ~second_denied;
        if (token->Flags & TOKEN_WRITE_RESTRICTED)
            second |= ~((mapping[1] & ~(mapping[0] | mapping[2])) | MIC_STANDARD_WRITE);
        granted &= second;
    }

    /* an app container is checked against its own sid, its capabilities and the packages everyone in one has. */
    if (token->Flags & TOKEN_LOWBOX) {
        SEP_GROUP own[8];
        SEP_GROUP *use = own;
        ULONG count = 0;
        if (token->CapabilityCount + 2 > RTL_NUMBER_OF(own))
            use = ExAllocatePool2(POOL_FLAG_NON_PAGED, (token->CapabilityCount + 2) * sizeof(SEP_GROUP),
                                  KI_TAG('S', 'e', 'A', 'c'));
        if (!use) {
            granted = 0;
        } else {
            memcpy(use[count].Sid, token->AppContainerSid, SEP_SID_MAX);
            use[count++].Attributes = SE_GROUP_ENABLED;
            for (ULONG i = 0; i < token->CapabilityCount; i++)
                use[count++] = token->Capabilities[i];
            memcpy(use[count].Sid, SeSidAllAppPackages, sizeof(SeSidAllAppPackages));
            use[count++].Attributes = SE_GROUP_ENABLED;
            IDENTITY container = {use, count, FALSE, self};
            ACCESS_MASK second_allowed = 0, second_denied = 0;
            if (!present || !dacl)
                second_allowed = everything;
            else
                evaluate(dacl, owner, &container, mapping, FALSE, &second_allowed, &second_denied);
            granted &= second_allowed & ~second_denied;
            if (use != own)
                ExFreePool(use);
        }
    }

    /* the privileges for ownership and the system list. */
    v->HasOwnership = (token->Present & token->Enabled & ((1ull << SE_TAKE_OWNERSHIP_PRIVILEGE) | (1ull << SE_RELABEL_PRIVILEGE))) != 0;
    v->HasSecurity = (token->Present & token->Enabled & (1ull << SE_SECURITY_PRIVILEGE)) != 0;
    ACCESS_MASK by_privilege = 0;
    if (v->HasOwnership)
        by_privilege |= WRITE_OWNER_;
    if (v->HasSecurity)
        by_privilege |= ACCESS_SYSTEM_SECURITY;

    /* the label: a token below the level of the object, or of the default one, may not do what the policy forbids. */
    ULONG level, policy;
    sd_label(sd, &level, &policy);
    ACCESS_MASK mask = label_mask(token, level, policy, mapping);
    v->ByList = granted & mask;
    v->Granted = (granted | by_privilege) & mask;
}

static NTSTATUS access_check(PVOID descriptor, const UCHAR *self, HANDLE token_handle, ACCESS_MASK desired,
                             PVOID mapping_pointer, PVOID privilege_set, PULONG privilege_length,
                             PACCESS_MASK granted_pointer, PNTSTATUS access_status_pointer)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    ULONG mapping[4], length = 0;
    NTSTATUS status;
    if (mode == UserMode) {
        status = KiCopyFromUser(mapping, mapping_pointer, sizeof(mapping));
        if (NT_SUCCESS(status))
            status = KiCopyFromUser(&length, privilege_length, sizeof(length));
    } else {
        memcpy(mapping, mapping_pointer, sizeof(mapping));
        length = *privilege_length;
        status = STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(status))
        return status;
    if (length < PRIVILEGE_SET_HEADER + LUID_AND_ATTRIBUTES_SIZE) {
        ULONG need = PRIVILEGE_SET_HEADER + LUID_AND_ATTRIBUTES_SIZE;
        if (mode == UserMode)
            KiCopyToUser(privilege_length, &need, sizeof(need));
        else
            *privilege_length = need;
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (desired & GENERIC_BITS)
        return STATUS_GENERIC_NOT_MAPPED;

    SD_BLOB *sd = nullptr;
    status = SeSdCapture(descriptor, mode, &sd);
    if (!NT_SUCCESS(status))
        return status;
    PSID owner = nullptr, group = nullptr;
    BOOLEAN defaulted;
    RtlGetOwnerSecurityDescriptor((PSECURITY_DESCRIPTOR)sd->Data, &owner, &defaulted);
    RtlGetGroupSecurityDescriptor((PSECURITY_DESCRIPTOR)sd->Data, &group, &defaulted);
    if (!owner || !group) {
        SeSdDereference(sd);
        return STATUS_INVALID_SECURITY_DESCR;
    }

    PTOKEN token = nullptr;
    ACCESS_MASK token_access;
    status = SepReferenceTokenByHandle(token_handle, TOKEN_QUERY, &token, &token_access);
    if (!NT_SUCCESS(status)) {
        SeSdDereference(sd);
        return status;
    }
    VERDICT v = {};
    ExAcquireFastMutex(&SeLock);
    if (token->Type != TokenImpersonation)
        status = STATUS_NO_IMPERSONATION_TOKEN;
    else if (token->ImpersonationLevel < SecurityIdentification)
        status = STATUS_BAD_IMPERSONATION_LEVEL;
    else
        check_token(token, sd->Data, mapping, self, &v);
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(token);
    SeSdDereference(sd);
    if (!NT_SUCCESS(status))
        return status;

    ACCESS_MASK wanted = desired & ~(ACCESS_MASK)MAXIMUM_ALLOWED;
    /* measured: the most allowed is what the list gives, a privilege only adds the rights asked for by name. */
    ACCESS_MASK maximum = v.ByList | (v.Granted & ~v.ByList & wanted);
    ACCESS_MASK granted = 0;
    NTSTATUS access_status = STATUS_SUCCESS;
    /* only the privilege grants the system list, and a caller that asked for it without one is told so. */
    if ((wanted & ACCESS_SYSTEM_SECURITY) && !v.HasSecurity) {
        access_status = STATUS_PRIVILEGE_NOT_HELD;
    } else if (desired & MAXIMUM_ALLOWED) {
        granted = maximum;
        if (wanted & ~maximum)
            access_status = STATUS_ACCESS_DENIED;
        else if (!granted)
            access_status = STATUS_ACCESS_DENIED;
    } else if (!wanted || (wanted & ~maximum)) {
        access_status = STATUS_ACCESS_DENIED;
    } else {
        granted = wanted;
    }
    if (access_status == STATUS_ACCESS_DENIED || access_status == STATUS_PRIVILEGE_NOT_HELD)
        granted = 0;

    /* report the privileges that decided it in the caller's set. */
    ULONG used = 0;
    UCHAR set[PRIVILEGE_SET_HEADER + 2 * LUID_AND_ATTRIBUTES_SIZE] = {};
    ACCESS_MASK counted = (desired & MAXIMUM_ALLOWED) ? granted : wanted;
    if (NT_SUCCESS(access_status)) {
        if (v.HasOwnership && (counted & WRITE_OWNER_) && !(v.ByList & WRITE_OWNER_)) {
            *(ULONG64 *)(set + PRIVILEGE_SET_HEADER + used * LUID_AND_ATTRIBUTES_SIZE) = SE_TAKE_OWNERSHIP_PRIVILEGE;
            *(ULONG *)(set + PRIVILEGE_SET_HEADER + used * LUID_AND_ATTRIBUTES_SIZE + 8) = 0x80000002; /* used for access, enabled. */
            used++;
        }
        if (v.HasSecurity && (counted & ACCESS_SYSTEM_SECURITY)) {
            *(ULONG64 *)(set + PRIVILEGE_SET_HEADER + used * LUID_AND_ATTRIBUTES_SIZE) = SE_SECURITY_PRIVILEGE;
            *(ULONG *)(set + PRIVILEGE_SET_HEADER + used * LUID_AND_ATTRIBUTES_SIZE + 8) = 0x80000002;
            used++;
        }
    }
    *(ULONG *)set = used;
    ULONG need = PRIVILEGE_SET_HEADER + (used ? used : 1) * LUID_AND_ATTRIBUTES_SIZE;
    if (length < need) {
        if (mode == UserMode)
            KiCopyToUser(privilege_length, &need, sizeof(need));
        else
            *privilege_length = need;
        return STATUS_BUFFER_TOO_SMALL;
    }
    /* measured: a set that fits leaves the length the caller gave as it was. */
    if (mode == UserMode) {
        status = KiCopyToUser(privilege_set, set, PRIVILEGE_SET_HEADER + (used ? used : 1) * LUID_AND_ATTRIBUTES_SIZE);
        if (NT_SUCCESS(status))
            status = KiCopyToUser(granted_pointer, &granted, sizeof(granted));
        if (NT_SUCCESS(status))
            status = KiCopyToUser(access_status_pointer, &access_status, sizeof(access_status));
    } else {
        memcpy(privilege_set, set, PRIVILEGE_SET_HEADER + (used ? used : 1) * LUID_AND_ATTRIBUTES_SIZE);
        *granted_pointer = granted;
        *access_status_pointer = access_status;
    }
    return status;
}

NTSTATUS NTAPI NtAccessCheck(PVOID descriptor, HANDLE token_handle, ACCESS_MASK desired, PVOID mapping_pointer,
                             PVOID privilege_set, PULONG privilege_length, PACCESS_MASK granted_pointer,
                             PNTSTATUS access_status_pointer)
{
    return access_check(descriptor, nullptr, token_handle, desired, mapping_pointer, privilege_set, privilege_length,
                        granted_pointer, access_status_pointer);
}

/*
 * the check of an object with parts, which combase's CoInitializeSecurity uses with a principal self sid: an ace for
 * S-1-5-10 grants or denies the sid the caller names. the result is the one of the whole object; object aces count as
 * plain ones, the list of object types is only checked to be readable.
 */
NTSTATUS NTAPI NtAccessCheckByType(PVOID descriptor, PSID principal_self, HANDLE token_handle, ACCESS_MASK desired,
                                   PVOID object_types, ULONG object_type_count, PVOID mapping_pointer,
                                   PVOID privilege_set, PULONG privilege_length, PACCESS_MASK granted_pointer,
                                   PNTSTATUS access_status_pointer)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    UCHAR self[SEP_SID_MAX];
    const UCHAR *self_sid = nullptr;
    if (principal_self) {
        UCHAR head[8];
        NTSTATUS status = mode == UserMode ? KiCopyFromUser(head, principal_self, sizeof(head))
                                           : (memcpy(head, principal_self, sizeof(head)), STATUS_SUCCESS);
        if (!NT_SUCCESS(status))
            return status;
        if (head[0] != 1 || head[1] > 15)
            return STATUS_INVALID_SID;
        ULONG size = 8 + 4 * head[1];
        status = mode == UserMode ? KiCopyFromUser(self, principal_self, size)
                                  : (memcpy(self, principal_self, size), STATUS_SUCCESS);
        if (!NT_SUCCESS(status))
            return status;
        self_sid = self;
    }
    if (object_type_count) {
        /* an OBJECT_TYPE_LIST is a level, a sbz and a pointer to the guid; the first one must be readable. */
        UCHAR first[2 * sizeof(USHORT) + sizeof(PVOID)];
        if (object_type_count > 0x10000 || !object_types)
            return STATUS_INVALID_PARAMETER;
        if (mode == UserMode) {
            NTSTATUS status = KiCopyFromUser(first, object_types, sizeof(first));
            if (!NT_SUCCESS(status))
                return status;
        }
    }
    return access_check(descriptor, self_sid, token_handle, desired, mapping_pointer, privilege_set, privilege_length,
                        granted_pointer, access_status_pointer);
}

/* ---------------------------------------------------------------- the kernel's check */

#define CACHE_ENTRIES 256u
#define CACHE_TAG KI_TAG('S', 'e', 'V', 'c')

typedef struct {
  ULONG64 TokenId, ModifiedId, Serial;
  const ULONG *Mapping;
  VERDICT Verdict;
} CACHED_VERDICT;

static CACHED_VERDICT *g_cache;

static CACHED_VERDICT *ensure_verdict_cache(void)
{
  CACHED_VERDICT *cache = __atomic_load_n(&g_cache, __ATOMIC_ACQUIRE);
  if (cache)
    return cache;

  CACHED_VERDICT *fresh = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, CACHE_ENTRIES * sizeof(CACHED_VERDICT), CACHE_TAG);
  if (!fresh)
    return nullptr;

  CACHED_VERDICT *expected = nullptr;
  if (__atomic_compare_exchange_n(&g_cache, &expected, fresh, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return fresh;
  ExFreePoolWithTag(fresh, CACHE_TAG);
  return expected;
}

static ACCESS_MASK map_generic(ACCESS_MASK mask, const ULONG *m)
{
  return map_generic_inline(mask, m);
}

/* call with SeLock held. the thread's token when it impersonates, else the process's. */
static PTOKEN subject_locked(ULONG flags, BOOLEAN *impersonating)
{
    PETHREAD thread = PsCurrentThread();
    PTOKEN primary = (PTOKEN)PsCurrentProcess()->Token;
    *impersonating = FALSE;
    if (!(flags & SE_ACCESS_AS_SELF) && thread->ImpersonationToken) {
        *impersonating = TRUE;
        return thread->ImpersonationToken;
    }
    return primary;
}

static BOOLEAN unrestricted_system(const TOKEN *t)
{
    return !(t->Flags & (TOKEN_IS_RESTRICTED | TOKEN_LOWBOX)) && SepIsSystemToken(t);
}

BOOLEAN SeAccessCheckRequired(void)
{
    BOOLEAN impersonating;
    ExAcquireFastMutex(&SeLock);
    PTOKEN t = subject_locked(0, &impersonating);
    BOOLEAN required = t && !unrestricted_system(t);
    ExReleaseFastMutex(&SeLock);
    return required;
}

BOOLEAN SeThreadHasPrivilege(ULONG luid)
{
    BOOLEAN impersonating;
    ExAcquireFastMutex(&SeLock);
    PTOKEN t = subject_locked(0, &impersonating);
    BOOLEAN held = !t || unrestricted_system(t) || (t->Present & t->Enabled & (1ull << luid)) != 0;
    ExReleaseFastMutex(&SeLock);
    return held;
}

BOOLEAN SeThreadBypassesTraverse(void)
{
    return SeThreadHasPrivilege(SE_CHANGE_NOTIFY_PRIVILEGE);
}

ULONG SeThreadIntegrityRid(void)
{
    BOOLEAN impersonating;
    ExAcquireFastMutex(&SeLock);
    PTOKEN t = subject_locked(0, &impersonating);
    ULONG rid = t ? SepIntegrityRid(t) : 0x4000;
    ExReleaseFastMutex(&SeLock);
    return rid;
}

NTSTATUS SeCheckAccess(const SD_BLOB *sd, SD_MAPPING mapping, ACCESS_MASK desired, ACCESS_MASK previous, ULONG flags,
                       ACCESS_MASK *granted)
{
    ACCESS_MASK want = map_generic(desired & ~(ACCESS_MASK)MAXIMUM_ALLOWED, mapping);
    BOOLEAN maximum = (desired & MAXIMUM_ALLOWED) != 0;
    if (!sd)
        goto everything;

    CACHED_VERDICT *cache = ensure_verdict_cache();
    ExAcquireFastMutex(&SeLock);
    BOOLEAN impersonating;
    PTOKEN t = subject_locked(flags, &impersonating);
    if (!t || unrestricted_system(t)) {
        ExReleaseFastMutex(&SeLock);
        goto everything;
    }
    if (impersonating && t->ImpersonationLevel < SecurityImpersonation) {
        ExReleaseFastMutex(&SeLock);
        return STATUS_BAD_IMPERSONATION_LEVEL;
    }
    VERDICT v;
    if (cache) {
      ULONG idx = (ULONG)((t->TokenId * 0x9E3779B97F4A7C15ull) ^
                          (sd->Serial * 0x517CC1B727220A95ull) ^
                          ((ULONG_PTR)mapping >> 4)) &
                  (CACHE_ENTRIES - 1u);
      CACHED_VERDICT *c = &cache[idx];
      if (c->TokenId == t->TokenId && c->ModifiedId == t->ModifiedId &&
          c->Serial == sd->Serial && c->Mapping == mapping) {
        v = c->Verdict;
      }
      else {
        check_token(t, sd->Data, mapping, nullptr, &v);
        c->TokenId = t->TokenId;
        c->ModifiedId = t->ModifiedId;
        c->Serial = sd->Serial;
        c->Mapping = mapping;
        c->Verdict = v;
      }
    }
    else {
      check_token(t, sd->Data, mapping, nullptr, &v);
    }
    ACCESS_MASK have = v.Granted;
    /* a file or key opened for backup or restore gets what those privileges allow, whatever the list says. */
    if (flags & SE_ACCESS_BACKUP_INTENT) {
        if (t->Present & t->Enabled & (1ull << SE_BACKUP_PRIVILEGE))
            have |= mapping[0] | mapping[2] | READ_CONTROL_ | SYNCHRONIZE_ | ACCESS_SYSTEM_SECURITY;
        if (t->Present & t->Enabled & (1ull << SE_RESTORE_PRIVILEGE))
            have |= mapping[1] | 0x10000 | WRITE_DAC_ | WRITE_OWNER_ | ACCESS_SYSTEM_SECURITY | (mapping[3] & 0x40);
    }
    BOOLEAN has_security = v.HasSecurity;
    ExReleaseFastMutex(&SeLock);
    if (!want && !maximum && !previous)
        return STATUS_ACCESS_DENIED;
    /* only the privilege grants the system list. */
    if ((want & ACCESS_SYSTEM_SECURITY) && !has_security && !(have & ACCESS_SYSTEM_SECURITY))
        return STATUS_PRIVILEGE_NOT_HELD;
    if (want & ~have)
        return STATUS_ACCESS_DENIED;
    if (maximum) {
        if (!have && !previous)
            return STATUS_ACCESS_DENIED;
        *granted = have | previous;
    } else {
        *granted = want | previous;
    }
    return STATUS_SUCCESS;

everything:
    *granted = want | previous | (maximum ? (mapping[3] ? mapping[3] : want) : 0);
    if (!want && !maximum && !previous)
        *granted = 0;
    return STATUS_SUCCESS;
}

/*
 * a token's grant of a descriptor for the kernel's exported checks: what the lists give, and what the privileges
 * for ownership and the system list add on top. call with SeLock held.
 */
void SepTokenGrant(PTOKEN token, const void *sd, const ULONG *mapping, ACCESS_MASK *by_list, ACCESS_MASK *granted,
                   BOOLEAN *security, BOOLEAN *ownership)
{
    VERDICT v;
    check_token(token, sd, mapping, nullptr, &v);
    *by_list = v.ByList;
    *granted = v.Granted;
    *security = v.HasSecurity;
    *ownership = v.HasOwnership;
}

#define SE_AUDIT_PRIVILEGE 21
#define ACCESS_MAX_LEVEL 4
#define AUDIT_ALLOW_NO_PRIVILEGE 0x1u
#define OBJECT_TYPE_LIMIT 0x1000u

typedef struct {
  USHORT Level;
  USHORT Sbz;
  const GUID *ObjectType;
} OBJECT_TYPE_ENTRY;

typedef struct {
  USHORT Level;
  GUID Guid;
} CAPTURED_OBJECT_TYPE;

static NTSTATUS copy_in(KPROCESSOR_MODE mode, void *dst, const void *src,
                        SIZE_T len)
{
  if (!len)
    return STATUS_SUCCESS;
  if (mode == UserMode)
    return KiCopyFromUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS copy_out(KPROCESSOR_MODE mode, void *dst, const void *src,
                         SIZE_T len)
{
  if (!len)
    return STATUS_SUCCESS;
  if (mode == UserMode)
    return KiCopyToUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static BOOLEAN caller_has_audit_privilege(KPROCESSOR_MODE mode)
{
  if (mode == KernelMode)
    return TRUE;
  PTOKEN primary = SepReferencePrimaryToken(PsCurrentProcess());
  if (!primary)
    return FALSE;
  ExAcquireFastMutex(&SeLock);
  BOOLEAN held = (primary->Present & primary->Enabled &
                  (1ull << SE_AUDIT_PRIVILEGE)) != 0;
  ExReleaseFastMutex(&SeLock);
  ObDereferenceObject(primary);
  return held;
}

static NTSTATUS probe_string(KPROCESSOR_MODE mode, PUNICODE_STRING str,
                             BOOLEAN required)
{
  if (!str)
    return required ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
  UNICODE_STRING u;
  NTSTATUS status = copy_in(mode, &u, str, sizeof(u));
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

static NTSTATUS capture_self_sid(KPROCESSOR_MODE mode, PSID principal_self,
                                 UCHAR *buf, const UCHAR **out_sid)
{
  *out_sid = nullptr;
  if (!principal_self)
    return STATUS_SUCCESS;
  UCHAR head[8];
  NTSTATUS status = copy_in(mode, head, principal_self, sizeof(head));
  if (!NT_SUCCESS(status))
    return status;
  if (head[0] != 1 || head[1] > 15)
    return STATUS_INVALID_SID;
  ULONG size = 8 + 4 * (ULONG)head[1];
  status = copy_in(mode, buf, principal_self, size);
  if (!NT_SUCCESS(status))
    return status;
  *out_sid = buf;
  return STATUS_SUCCESS;
}

static NTSTATUS capture_object_types(KPROCESSOR_MODE mode, PVOID list,
                                     ULONG count,
                                     CAPTURED_OBJECT_TYPE **out_types)
{
  *out_types = nullptr;
  if (!count)
    return STATUS_SUCCESS;
  if (!list || count > OBJECT_TYPE_LIMIT)
    return STATUS_INVALID_PARAMETER;

  CAPTURED_OBJECT_TYPE *types = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)count * sizeof(*types),
    KI_TAG('S', 'e', 'O', 't'));
  if (!types)
    return STATUS_INSUFFICIENT_RESOURCES;

  for (ULONG i = 0; i < count; i++) {
    OBJECT_TYPE_ENTRY entry;
    NTSTATUS status = copy_in(
      mode, &entry, (const UCHAR *)list + (SIZE_T)i * sizeof(entry),
      sizeof(entry));
    if (!NT_SUCCESS(status)) {
      ExFreePool(types);
      return status;
    }
    if (!entry.ObjectType || entry.Level > ACCESS_MAX_LEVEL) {
      ExFreePool(types);
      return STATUS_INVALID_PARAMETER;
    }
    if (i == 0 && entry.Level != 0) {
      ExFreePool(types);
      return STATUS_INVALID_PARAMETER;
    }
    if (i > 0 && (entry.Level == 0 || entry.Level > types[i - 1].Level + 1)) {
      ExFreePool(types);
      return STATUS_INVALID_PARAMETER;
    }
    status = copy_in(mode, &types[i].Guid, entry.ObjectType, sizeof(GUID));
    if (!NT_SUCCESS(status)) {
      ExFreePool(types);
      return status;
    }
    types[i].Level = entry.Level;
    for (ULONG j = 0; j < i; j++) {
      if (!memcmp(&types[i].Guid, &types[j].Guid, sizeof(GUID))) {
        ExFreePool(types);
        return STATUS_INVALID_PARAMETER;
      }
    }
  }

  *out_types = types;
  return STATUS_SUCCESS;
}

static ULONG subtree_end(const CAPTURED_OBJECT_TYPE *types, ULONG count,
                         ULONG index)
{
  ULONG end = index + 1;
  while (end < count && types[end].Level > types[index].Level)
    end++;
  return end;
}

static void evaluate_types(const ACL *dacl, const IDENTITY *id,
                           const ULONG *mapping, BOOLEAN owns,
                           const CAPTURED_OBJECT_TYPE *types, ULONG type_count,
                           ACCESS_MASK *allowed, ACCESS_MASK *denied)
{
  ULONG nodes = type_count ? type_count : 1;
  ULONG ace_count = dacl->AceCount;
  if (!ace_count) {
    if (owns) {
      for (ULONG n = 0; n < nodes; n++)
        allowed[n] |= READ_CONTROL_ | WRITE_DAC_;
    }
    return;
  }

  const UCHAR *ace;
  BOOLEAN rights_entry = FALSE;
  if (owns) {
    ace = (const UCHAR *)(dacl + 1);
    for (ULONG i = 0; i < ace_count; i++, ace += *(const USHORT *)(ace + 2)) {
      const UCHAR *sid = ace_sid(ace);
      if (sid && !(ace[1] & INHERIT_ONLY_ACE) && sid_is_owner_rights(sid)) {
        rights_entry = TRUE;
        break;
      }
    }
    if (!rights_entry) {
      for (ULONG n = 0; n < nodes; n++)
        allowed[n] |= READ_CONTROL_ | WRITE_DAC_;
    }
  }

  ace = (const UCHAR *)(dacl + 1);
  for (ULONG i = 0; i < ace_count; i++, ace += *(const USHORT *)(ace + 2)) {
    const UCHAR *sid = ace_sid(ace);
    USHORT ace_size = *(const USHORT *)(ace + 2);
    if (!sid || (ace[1] & INHERIT_ONLY_ACE) || ace_size < 12)
      continue;

    ULONG first = 0;
    ULONG last = nodes;
    ULONG ancestors = 0;
    UCHAR type = ace[0];
    BOOLEAN is_obj = type == ACCESS_ALLOWED_OBJECT_ACE_TYPE ||
                     type == ACCESS_DENIED_OBJECT_ACE_TYPE ||
                     type == ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE ||
                     type == ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE;

    if (is_obj) {
      ULONG obj_flags = *(const ULONG *)(ace + 8);
      if (obj_flags & 1) {
        if (!type_count || ace_size < 28)
          continue;
        const GUID *guid = (const GUID *)(ace + 12);
        ULONG node = 0;
        while (node < type_count &&
               memcmp(&types[node].Guid, guid, sizeof(GUID)) != 0)
          node++;
        if (node == type_count)
          continue;
        first = node;
        last = subtree_end(types, type_count, node);
        ancestors = node;
      }
    }

    BOOLEAN allow = is_allow(type);
    if (id->Self && sid_is_principal_self(sid))
      sid = id->Self;
    BOOLEAN match = sid_is_owner_rights(sid)
                      ? owns
                      : identity_has(id, sid, !allow);
    if (!match)
      continue;

    ACCESS_MASK mask = map_generic_inline(*(const ULONG *)(ace + 4), mapping);
    if (allow) {
      for (ULONG n = first; n < last; n++)
        allowed[n] |= mask & ~denied[n];
    }
    else {
      for (ULONG n = first; n < last; n++)
        denied[n] |= mask & ~allowed[n];
      ULONG level = first < type_count ? types[first].Level : 0;
      for (ULONG n = ancestors; n > 0 && level > 0; n--) {
        if (types[n - 1].Level < level) {
          denied[n - 1] |= mask & ~allowed[n - 1];
          level = types[n - 1].Level;
        }
      }
    }
  }
}

#define SE_STACK_NODES 8u

static NTSTATUS check_token_types(const PTOKEN token, const UCHAR *sd,
                                  const ULONG *mapping, const UCHAR *self,
                                  const CAPTURED_OBJECT_TYPE *types,
                                  ULONG type_count, VERDICT *verdicts)
{
  ULONG nodes = type_count ? type_count : 1;
  if (nodes == 1 && !type_count) {
    check_token(token, sd, mapping, self, &verdicts[0]);
    return STATUS_SUCCESS;
  }

  ACCESS_MASK stack_masks[SE_STACK_NODES * 4];
  ACCESS_MASK *masks = stack_masks;
  if (nodes <= SE_STACK_NODES) {
    memset(masks, 0, (SIZE_T)nodes * 4 * sizeof(ACCESS_MASK));
  }
  else {
    masks = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)nodes * 4 * sizeof(ACCESS_MASK),
      KI_TAG('S', 'e', 'A', 'm'));
    if (!masks)
      return STATUS_INSUFFICIENT_RESOURCES;
  }

  ACCESS_MASK *allowed = masks;
  ACCESS_MASK *denied = masks + nodes;
  ACCESS_MASK *granted = masks + 2 * nodes;
  ACCESS_MASK *sec_allowed = masks + 3 * nodes;

  PSID owner = nullptr;
  PACL dacl = nullptr;
  BOOLEAN present = FALSE;
  BOOLEAN defaulted = FALSE;
  RtlGetOwnerSecurityDescriptor((PSECURITY_DESCRIPTOR)sd, &owner, &defaulted);
  RtlGetDaclSecurityDescriptor((PSECURITY_DESCRIPTOR)sd, &present, &dacl,
                               &defaulted);

  ACCESS_MASK everything = mapping[3] | 0x1F0000;
  IDENTITY normal = {token->Groups, token->GroupCount, TRUE, self};
  BOOLEAN owns = token_owns(token, owner);

  if (!present || !dacl) {
    for (ULONG n = 0; n < nodes; n++)
      allowed[n] = everything;
  }
  else {
    evaluate_types(dacl, &normal, mapping, owns, types, type_count, allowed,
                   denied);
  }
  for (ULONG n = 0; n < nodes; n++)
    granted[n] = allowed[n] & ~denied[n];

  if (token->RestrictedCount) {
    IDENTITY restricting = {
      token->Restricted, token->RestrictedCount, FALSE, self
    };
    memset(sec_allowed, 0, (SIZE_T)nodes * sizeof(ACCESS_MASK));
    memset(denied, 0, (SIZE_T)nodes * sizeof(ACCESS_MASK));
    if (!present || !dacl) {
      for (ULONG n = 0; n < nodes; n++)
        sec_allowed[n] = everything;
    }
    else {
      evaluate_types(dacl, &restricting, mapping, owns, types, type_count,
                     sec_allowed, denied);
    }
    ACCESS_MASK write_keep =
      ~((mapping[1] & ~(mapping[0] | mapping[2])) | MIC_STANDARD_WRITE);
    for (ULONG n = 0; n < nodes; n++) {
      ACCESS_MASK second = sec_allowed[n] & ~denied[n];
      if (token->Flags & TOKEN_WRITE_RESTRICTED)
        second |= write_keep;
      granted[n] &= second;
    }
  }

  if (token->Flags & TOKEN_LOWBOX) {
    SEP_GROUP own[8];
    SEP_GROUP *use = own;
    ULONG count = 0;
    if (token->CapabilityCount + 2 > RTL_NUMBER_OF(own)) {
      use = ExAllocatePool2(
        POOL_FLAG_NON_PAGED,
        (SIZE_T)(token->CapabilityCount + 2) * sizeof(SEP_GROUP),
        KI_TAG('S', 'e', 'A', 'c'));
    }
    if (!use) {
      memset(granted, 0, (SIZE_T)nodes * sizeof(ACCESS_MASK));
    }
    else {
      memcpy(use[count].Sid, token->AppContainerSid, SEP_SID_MAX);
      use[count++].Attributes = SE_GROUP_ENABLED;
      for (ULONG i = 0; i < token->CapabilityCount; i++)
        use[count++] = token->Capabilities[i];
      memcpy(use[count].Sid, SeSidAllAppPackages, sizeof(SeSidAllAppPackages));
      use[count++].Attributes = SE_GROUP_ENABLED;
      IDENTITY container = {use, count, FALSE, self};
      memset(sec_allowed, 0, (SIZE_T)nodes * sizeof(ACCESS_MASK));
      memset(denied, 0, (SIZE_T)nodes * sizeof(ACCESS_MASK));
      if (!present || !dacl) {
        for (ULONG n = 0; n < nodes; n++)
          sec_allowed[n] = everything;
      }
      else {
        evaluate_types(dacl, &container, mapping, FALSE, types, type_count,
                       sec_allowed, denied);
      }
      for (ULONG n = 0; n < nodes; n++)
        granted[n] &= sec_allowed[n] & ~denied[n];
      if (use != own)
        ExFreePool(use);
    }
  }

  BOOLEAN has_ownership =
    (token->Present & token->Enabled &
     ((1ull << SE_TAKE_OWNERSHIP_PRIVILEGE) |
      (1ull << SE_RELABEL_PRIVILEGE))) != 0;
  BOOLEAN has_security =
    (token->Present & token->Enabled & (1ull << SE_SECURITY_PRIVILEGE)) != 0;
  ACCESS_MASK by_privilege = 0;
  if (has_ownership)
    by_privilege |= WRITE_OWNER_;
  if (has_security)
    by_privilege |= ACCESS_SYSTEM_SECURITY;

  ULONG level, policy;
  sd_label(sd, &level, &policy);
  ACCESS_MASK lmask = label_mask(token, level, policy, mapping);

  for (ULONG n = 0; n < nodes; n++) {
    verdicts[n].ByList = granted[n] & lmask;
    verdicts[n].Granted = (granted[n] | by_privilege) & lmask;
    verdicts[n].HasOwnership = has_ownership;
    verdicts[n].HasSecurity = has_security;
  }

  if (masks != stack_masks)
    ExFreePool(masks);
  return STATUS_SUCCESS;
}

static void resolve_verdict(const VERDICT *v, ACCESS_MASK desired,
                            ACCESS_MASK *out_granted, NTSTATUS *out_status)
{
  ACCESS_MASK wanted = desired & ~(ACCESS_MASK)MAXIMUM_ALLOWED;
  ACCESS_MASK maximum = v->ByList | (v->Granted & ~v->ByList & wanted);
  ACCESS_MASK granted = 0;
  NTSTATUS st = STATUS_SUCCESS;

  if ((wanted & ACCESS_SYSTEM_SECURITY) && !v->HasSecurity) {
    st = STATUS_PRIVILEGE_NOT_HELD;
  }
  else if (desired & MAXIMUM_ALLOWED) {
    granted = maximum;
    if ((wanted & ~maximum) || !granted)
      st = STATUS_ACCESS_DENIED;
  }
  else if (!wanted || (wanted & ~maximum)) {
    st = STATUS_ACCESS_DENIED;
  }
  else {
    granted = wanted;
  }

  if (!NT_SUCCESS(st))
    granted = 0;
  *out_granted = granted;
  *out_status = st;
}

static NTSTATUS access_check_full(
  PVOID descriptor, PSID principal_self, HANDLE token_handle,
  BOOLEAN use_thread_token, BOOLEAN allow_primary, ACCESS_MASK desired,
  PVOID object_types, ULONG object_type_count, BOOLEAN result_list,
  PVOID mapping_pointer, PVOID privilege_set, PULONG privilege_length,
  PACCESS_MASK granted_out, PNTSTATUS status_out, PBOOLEAN generate_on_close)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!mapping_pointer || !granted_out || !status_out)
    return STATUS_INVALID_PARAMETER;
  if (result_list && !object_type_count)
    return STATUS_INVALID_PARAMETER;

  ULONG mapping[4];
  ULONG priv_len = 0;
  NTSTATUS status = copy_in(mode, mapping, mapping_pointer, sizeof(mapping));
  if (!NT_SUCCESS(status))
    return status;

  if (privilege_length) {
    status = copy_in(mode, &priv_len, privilege_length, sizeof(priv_len));
    if (!NT_SUCCESS(status))
      return status;
    ULONG min_priv = PRIVILEGE_SET_HEADER + LUID_AND_ATTRIBUTES_SIZE;
    if (priv_len < min_priv) {
      copy_out(mode, privilege_length, &min_priv, sizeof(min_priv));
      return STATUS_BUFFER_TOO_SMALL;
    }
    if (!privilege_set)
      return STATUS_ACCESS_VIOLATION;
  }

  if (desired & GENERIC_BITS)
    return STATUS_GENERIC_NOT_MAPPED;

  UCHAR self_buf[SEP_SID_MAX];
  const UCHAR *self_sid = nullptr;
  status = capture_self_sid(mode, principal_self, self_buf, &self_sid);
  if (!NT_SUCCESS(status))
    return status;

  CAPTURED_OBJECT_TYPE *types = nullptr;
  status = capture_object_types(mode, object_types, object_type_count, &types);
  if (!NT_SUCCESS(status))
    return status;

  SD_BLOB *sd = nullptr;
  status = SeSdCapture(descriptor, mode, &sd);
  if (!NT_SUCCESS(status)) {
    if (types)
      ExFreePool(types);
    return status;
  }

  PSID owner = nullptr;
  PSID group = nullptr;
  BOOLEAN defaulted = FALSE;
  RtlGetOwnerSecurityDescriptor((PSECURITY_DESCRIPTOR)sd->Data, &owner,
                                &defaulted);
  RtlGetGroupSecurityDescriptor((PSECURITY_DESCRIPTOR)sd->Data, &group,
                                &defaulted);
  if (!owner || !group) {
    SeSdDereference(sd);
    if (types)
      ExFreePool(types);
    return STATUS_INVALID_SECURITY_DESCR;
  }

  PTOKEN token = nullptr;
  ULONG imp_level = 0;
  if (use_thread_token) {
    PETHREAD thread = PsCurrentThread();
    ExAcquireFastMutex(&SeLock);
    token = thread->ImpersonationToken;
    imp_level = thread->ImpersonationLevel;
    if (token)
      ObReferenceObject(token);
    ExReleaseFastMutex(&SeLock);
    if (!token) {
      SeSdDereference(sd);
      if (types)
        ExFreePool(types);
      return STATUS_NO_IMPERSONATION_TOKEN;
    }
  }
  else {
    ACCESS_MASK token_access;
    status = SepReferenceTokenByHandle(token_handle, TOKEN_QUERY, &token,
                                       &token_access);
    if (!NT_SUCCESS(status)) {
      SeSdDereference(sd);
      if (types)
        ExFreePool(types);
      return status;
    }
  }

  ULONG nodes = object_type_count ? object_type_count : 1;
  VERDICT stack_verdicts[SE_STACK_NODES];
  VERDICT *verdicts = stack_verdicts;
  if (nodes > SE_STACK_NODES) {
    verdicts = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)nodes * sizeof(*verdicts),
      KI_TAG('S', 'e', 'A', 'v'));
    if (!verdicts) {
      ObDereferenceObject(token);
      SeSdDereference(sd);
      if (types)
        ExFreePool(types);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
  }

  ExAcquireFastMutex(&SeLock);
  ULONG token_type = token->Type;
  ULONG level = use_thread_token ? imp_level : token->ImpersonationLevel;
  if (!use_thread_token && !allow_primary && token_type != TokenImpersonation)
    status = STATUS_NO_IMPERSONATION_TOKEN;
  else if ((use_thread_token || token_type == TokenImpersonation) &&
           level < SecurityIdentification)
    status = STATUS_BAD_IMPERSONATION_LEVEL;
  else
    status = check_token_types(token, sd->Data, mapping, self_sid, types,
                               object_type_count, verdicts);
  ExReleaseFastMutex(&SeLock);

  ObDereferenceObject(token);
  SeSdDereference(sd);
  if (types)
    ExFreePool(types);
  if (!NT_SUCCESS(status)) {
    if (verdicts != stack_verdicts)
      ExFreePool(verdicts);
    return status;
  }

  ULONG results = result_list ? object_type_count : 1;
  ACCESS_MASK stack_granted[SE_STACK_NODES];
  NTSTATUS stack_status[SE_STACK_NODES];
  ACCESS_MASK *granted_arr = stack_granted;
  NTSTATUS *status_arr = stack_status;
  if (results > SE_STACK_NODES) {
    granted_arr = ExAllocatePool2(
      POOL_FLAG_NON_PAGED,
      (SIZE_T)results * (sizeof(ACCESS_MASK) + sizeof(NTSTATUS)),
      KI_TAG('S', 'e', 'A', 'r'));
    if (!granted_arr) {
      if (verdicts != stack_verdicts)
        ExFreePool(verdicts);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    status_arr = (NTSTATUS *)(granted_arr + results);
  }

  for (ULONG i = 0; i < results; i++)
    resolve_verdict(&verdicts[i], desired, &granted_arr[i], &status_arr[i]);

  if (privilege_set && privilege_length) {
    ULONG used = 0;
    UCHAR set[PRIVILEGE_SET_HEADER + 2 * LUID_AND_ATTRIBUTES_SIZE] = {};
    ACCESS_MASK wanted = desired & ~(ACCESS_MASK)MAXIMUM_ALLOWED;
    ACCESS_MASK counted = (desired & MAXIMUM_ALLOWED) ? granted_arr[0] : wanted;
    if (NT_SUCCESS(status_arr[0])) {
      if (verdicts[0].HasOwnership && (counted & WRITE_OWNER_) &&
          !(verdicts[0].ByList & WRITE_OWNER_)) {
        *(ULONG64 *)(set + PRIVILEGE_SET_HEADER +
                     used * LUID_AND_ATTRIBUTES_SIZE) =
          SE_TAKE_OWNERSHIP_PRIVILEGE;
        *(ULONG *)(set + PRIVILEGE_SET_HEADER +
                   used * LUID_AND_ATTRIBUTES_SIZE + 8) = 0x80000002u;
        used++;
      }
      if (verdicts[0].HasSecurity && (counted & ACCESS_SYSTEM_SECURITY)) {
        *(ULONG64 *)(set + PRIVILEGE_SET_HEADER +
                     used * LUID_AND_ATTRIBUTES_SIZE) = SE_SECURITY_PRIVILEGE;
        *(ULONG *)(set + PRIVILEGE_SET_HEADER +
                   used * LUID_AND_ATTRIBUTES_SIZE + 8) = 0x80000002u;
        used++;
      }
    }
    *(ULONG *)set = used;
    ULONG need =
      PRIVILEGE_SET_HEADER + (used ? used : 1) * LUID_AND_ATTRIBUTES_SIZE;
    if (priv_len < need) {
      copy_out(mode, privilege_length, &need, sizeof(need));
      if (granted_arr != stack_granted)
        ExFreePool(granted_arr);
      if (verdicts != stack_verdicts)
        ExFreePool(verdicts);
      return STATUS_BUFFER_TOO_SMALL;
    }
    status = copy_out(mode, privilege_set, set, need);
  }

  if (NT_SUCCESS(status)) {
    status = copy_out(mode, granted_out, granted_arr,
                      (SIZE_T)results * sizeof(ACCESS_MASK));
  }
  if (NT_SUCCESS(status)) {
    status = copy_out(mode, status_out, status_arr,
                      (SIZE_T)results * sizeof(NTSTATUS));
  }
  if (NT_SUCCESS(status) && generate_on_close) {
    BOOLEAN gen = FALSE;
    status = copy_out(mode, generate_on_close, &gen, sizeof(gen));
  }

  if (granted_arr != stack_granted)
    ExFreePool(granted_arr);
  if (verdicts != stack_verdicts)
    ExFreePool(verdicts);
  return status;
}

NTSTATUS NTAPI NtAccessCheckAndAuditAlarm(
  PUNICODE_STRING subsystem_name, PVOID handle_id,
  PUNICODE_STRING object_type_name, PUNICODE_STRING object_name,
  PSECURITY_DESCRIPTOR security_descriptor, ACCESS_MASK desired_access,
  PGENERIC_MAPPING generic_mapping, BOOLEAN object_creation,
  PACCESS_MASK granted_access, PNTSTATUS access_status,
  PBOOLEAN generate_on_close)
{
  (void)handle_id;
  (void)object_creation;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!caller_has_audit_privilege(mode))
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!generate_on_close)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = probe_string(mode, subsystem_name, TRUE);
  if (NT_SUCCESS(status))
    status = probe_string(mode, object_type_name, FALSE);
  if (NT_SUCCESS(status))
    status = probe_string(mode, object_name, FALSE);
  if (!NT_SUCCESS(status))
    return status;

  return access_check_full(
    security_descriptor, nullptr, nullptr, TRUE, FALSE, desired_access,
    nullptr, 0, FALSE, generic_mapping, nullptr, nullptr, granted_access,
    access_status, generate_on_close);
}

NTSTATUS NTAPI NtAccessCheckByTypeAndAuditAlarm(
  PUNICODE_STRING subsystem_name, PVOID handle_id,
  PUNICODE_STRING object_type_name, PUNICODE_STRING object_name,
  PSECURITY_DESCRIPTOR security_descriptor, PSID principal_self_sid,
  ACCESS_MASK desired_access, ULONG audit_type, ULONG flags,
  PVOID object_type_list, ULONG object_type_list_length,
  PGENERIC_MAPPING generic_mapping, BOOLEAN object_creation,
  PACCESS_MASK granted_access, PNTSTATUS access_status,
  PBOOLEAN generate_on_close)
{
  (void)handle_id;
  (void)object_creation;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (audit_type > 1 || (flags & ~AUDIT_ALLOW_NO_PRIVILEGE))
    return STATUS_INVALID_PARAMETER;
  if (!(flags & AUDIT_ALLOW_NO_PRIVILEGE) && !caller_has_audit_privilege(mode))
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!generate_on_close)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = probe_string(mode, subsystem_name, TRUE);
  if (NT_SUCCESS(status))
    status = probe_string(mode, object_type_name, FALSE);
  if (NT_SUCCESS(status))
    status = probe_string(mode, object_name, FALSE);
  if (!NT_SUCCESS(status))
    return status;

  return access_check_full(
    security_descriptor, principal_self_sid, nullptr, TRUE, FALSE,
    desired_access, object_type_list, object_type_list_length, FALSE,
    generic_mapping, nullptr, nullptr, granted_access, access_status,
    generate_on_close);
}

NTSTATUS NTAPI NtAccessCheckByTypeResultList(
  PSECURITY_DESCRIPTOR security_descriptor, PSID principal_self_sid,
  HANDLE client_token, ACCESS_MASK desired_access, PVOID object_type_list,
  ULONG object_type_list_length, PGENERIC_MAPPING generic_mapping,
  PVOID privilege_set, PULONG privilege_set_length,
  PACCESS_MASK granted_access_list, PNTSTATUS access_status_list)
{
  if (!privilege_set_length)
    return STATUS_INVALID_PARAMETER;
  return access_check_full(
    security_descriptor, principal_self_sid, client_token, FALSE, FALSE,
    desired_access, object_type_list, object_type_list_length, TRUE,
    generic_mapping, privilege_set, privilege_set_length, granted_access_list,
    access_status_list, nullptr);
}

NTSTATUS NTAPI NtAccessCheckByTypeResultListAndAuditAlarm(
  PUNICODE_STRING subsystem_name, PVOID handle_id,
  PUNICODE_STRING object_type_name, PUNICODE_STRING object_name,
  PSECURITY_DESCRIPTOR security_descriptor, PSID principal_self_sid,
  ACCESS_MASK desired_access, ULONG audit_type, ULONG flags,
  PVOID object_type_list, ULONG object_type_list_length,
  PGENERIC_MAPPING generic_mapping, BOOLEAN object_creation,
  PACCESS_MASK granted_access_list, PNTSTATUS access_status_list,
  PBOOLEAN generate_on_close)
{
  (void)handle_id;
  (void)object_creation;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (audit_type > 1 || (flags & ~AUDIT_ALLOW_NO_PRIVILEGE))
    return STATUS_INVALID_PARAMETER;
  if (!(flags & AUDIT_ALLOW_NO_PRIVILEGE) && !caller_has_audit_privilege(mode))
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!generate_on_close)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = probe_string(mode, subsystem_name, TRUE);
  if (NT_SUCCESS(status))
    status = probe_string(mode, object_type_name, FALSE);
  if (NT_SUCCESS(status))
    status = probe_string(mode, object_name, FALSE);
  if (!NT_SUCCESS(status))
    return status;

  return access_check_full(
    security_descriptor, principal_self_sid, nullptr, TRUE, FALSE,
    desired_access, object_type_list, object_type_list_length, TRUE,
    generic_mapping, nullptr, nullptr, granted_access_list, access_status_list,
    generate_on_close);
}

NTSTATUS NTAPI NtAccessCheckByTypeResultListAndAuditAlarmByHandle(
  PUNICODE_STRING subsystem_name, PVOID handle_id, HANDLE client_token,
  PUNICODE_STRING object_type_name, PUNICODE_STRING object_name,
  PSECURITY_DESCRIPTOR security_descriptor, PSID principal_self_sid,
  ACCESS_MASK desired_access, ULONG audit_type, ULONG flags,
  PVOID object_type_list, ULONG object_type_list_length,
  PGENERIC_MAPPING generic_mapping, BOOLEAN object_creation,
  PACCESS_MASK granted_access_list, PNTSTATUS access_status_list,
  PBOOLEAN generate_on_close)
{
  (void)handle_id;
  (void)object_creation;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (audit_type > 1 || (flags & ~AUDIT_ALLOW_NO_PRIVILEGE))
    return STATUS_INVALID_PARAMETER;
  if (!(flags & AUDIT_ALLOW_NO_PRIVILEGE) && !caller_has_audit_privilege(mode))
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!generate_on_close)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = probe_string(mode, subsystem_name, TRUE);
  if (NT_SUCCESS(status))
    status = probe_string(mode, object_type_name, FALSE);
  if (NT_SUCCESS(status))
    status = probe_string(mode, object_name, FALSE);
  if (!NT_SUCCESS(status))
    return status;

  return access_check_full(
    security_descriptor, principal_self_sid, client_token, FALSE, TRUE,
    desired_access, object_type_list, object_type_list_length, TRUE,
    generic_mapping, nullptr, nullptr, granted_access_list, access_status_list,
    generate_on_close);
}
