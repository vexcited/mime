/*
 * the runtime's checks of a token: membership of a group, capabilities, sandboxing, elevated rids, package
 * identity and untrusted objects. windows asks its access check with a descriptor made for the question, an allow
 * ace for each sid it accepts; these ask the same of the token's sids, in the same passes.
 */
#include "../se/se.h"
#include <mime/ntrtlsec.h>
#include <crypto/crypto.h>

#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define CTMF_INCLUDE_APPCONTAINER 0x1
#define CTMF_INCLUDE_LPAC 0x2
#define CTMF_VALID_FLAGS (CTMF_INCLUDE_APPCONTAINER | CTMF_INCLUDE_LPAC)
#define MIC_MEDIUM 0x2000
#define MIC_STANDARD_WRITE 0x010D0000
#define KEY_READ_ 0x20019
#define LICENCE_SZ 1

NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                               PULONG returned);
NTSTATUS NTAPI ZwQuerySecurityObject(HANDLE handle, ULONG info, PVOID descriptor, ULONG length, PULONG returned);
BOOLEAN ExQueryLicenseValue(PCUNICODE_STRING name, PULONG type, const void **data, PULONG size);

/* SECURITY_SUBJECT_CONTEXT of the wdk. */
typedef struct {
    PVOID ClientToken;
    ULONG ImpersonationLevel;
    PVOID PrimaryToken;
    PVOID ProcessAuditId;
} SUBJECT_CONTEXT;

/* the generic mappings windows checks membership and capabilities with. */
static const ULONG g_membership_mapping[4] = {0x20001, 0x20000, 0x20000, 0x1F0001};
static const ULONG g_capability_mapping[4] = {0x20001, 0x30000, 0x20000, 0x1F0001};

static const UCHAR g_interactive[12] = {1, 1, 0, 0, 0, 0, 0, 5, 4, 0, 0, 0};
static const UCHAR g_device_owners[16] = {1, 2, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0, 0x47, 0x02, 0, 0};

/* whether an allow ace for one of the sids applies to an enabled sid of the list. */
static BOOLEAN list_matches(const SEP_GROUP *groups, ULONG count, BOOLEAN user_first, const UCHAR *const *sids,
                            ULONG n)
{
    for (ULONG i = 0; i < count; i++) {
        ULONG a = groups[i].Attributes;
        if (i == 0 && user_first)
            a |= SE_GROUP_ENABLED;
        if (!(a & SE_GROUP_ENABLED) || (a & SE_GROUP_USE_FOR_DENY_ONLY))
            continue;
        for (ULONG j = 0; j < n; j++)
            if (SepSidEqual(groups[i].Sid, sids[j]))
                return TRUE;
    }
    return FALSE;
}

/*
 * what a descriptor with no label and one allow ace of mask per sid grants the token. call with SeLock held. an
 * app container passes when one of the sids is its package, a capability or a package group, and goes past the
 * medium label the descriptor has by default; another token below medium loses what no write up takes.
 */
static ACCESS_MASK granted_by(const TOKEN *t, const UCHAR *const *sids, ULONG n, ACCESS_MASK mask, const ULONG *mapping)
{
    ACCESS_MASK granted = list_matches(t->Groups, t->GroupCount, TRUE, sids, n) ? mask : 0;
    if (t->RestrictedCount) {
        ACCESS_MASK second = list_matches(t->Restricted, t->RestrictedCount, FALSE, sids, n) ? mask : 0;
        if (t->Flags & TOKEN_WRITE_RESTRICTED)
            second |= ~((mapping[1] & ~(mapping[0] | mapping[2])) | MIC_STANDARD_WRITE);
        granted &= second;
    }
    if (t->Flags & TOKEN_LOWBOX) {
        BOOLEAN match = list_matches(t->Capabilities, t->CapabilityCount, FALSE, sids, n);
        for (ULONG i = 0; i < n && !match; i++)
            match = SepSidEqual(sids[i], t->AppContainerSid) || SepSidEqual(sids[i], SeSidAllAppPackages) ||
                    SepSidEqual(sids[i], SeSidRestrictedPackages);
        if (!match)
            granted = 0;
    } else if ((t->MandatoryPolicy & 1) && SepIntegrityRid(t) < MIC_MEDIUM) {
        ACCESS_MASK read = mapping[0], execute = mapping[2];
        ACCESS_MASK spared = (execute & ~read) | 0x100000 | read | 0x20000;
        ACCESS_MASK keep = (read | (execute & ~read) | 0x120000) & ~(~spared & (mapping[1] | MIC_STANDARD_WRITE));
        granted &= keep;
    }
    return granted;
}

/*
 * the token a check runs with. a handle is duplicated by windows as an impersonation token, which an
 * identification token cannot be; without one the thread's subject is used, its client token if it impersonates.
 */
static NTSTATUS reference_subject(HANDLE handle, PTOKEN *out)
{
    PTOKEN t = nullptr;
    NTSTATUS status = STATUS_SUCCESS;
    if (handle) {
        LONG_PTR pseudo = (LONG_PTR)handle;
        ACCESS_MASK granted;
        if (pseudo >= -6 && pseudo <= -4)
            status = SepReferenceTokenByHandle(handle, TOKEN_QUERY, &t, &granted);
        else
            status = ObReferenceHandle(handle, SeTokenObjectType, KernelMode, (PVOID *)&t, &granted);
        if (!NT_SUCCESS(status))
            return status;
        ExAcquireFastMutex(&SeLock);
        if (t->Type == TokenImpersonation && t->ImpersonationLevel < SecurityImpersonation)
            status = STATUS_BAD_IMPERSONATION_LEVEL;
        ExReleaseFastMutex(&SeLock);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(t);
            return status;
        }
        *out = t;
        return STATUS_SUCCESS;
    }
    PETHREAD thread = PsCurrentThread();
    ExAcquireFastMutex(&SeLock);
    if (thread->ImpersonationToken) {
        t = thread->ImpersonationToken;
        if (thread->ImpersonationLevel < SecurityIdentification)
            status = STATUS_BAD_IMPERSONATION_LEVEL;
    } else {
        t = (PTOKEN)PsCurrentProcess()->Token;
    }
    if (NT_SUCCESS(status) && t)
        ObReferenceObject(t);
    ExReleaseFastMutex(&SeLock);
    if (!NT_SUCCESS(status))
        return status;
    if (!t)
        return STATUS_NO_TOKEN;
    *out = t;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlCheckTokenMembershipEx(HANDLE token_handle, PSID sid, ULONG flags, PBOOLEAN is_member)
{
    *is_member = FALSE;
    if (flags & ~(ULONG)CTMF_VALID_FLAGS)
        return STATUS_INVALID_PARAMETER;
    PTOKEN t;
    NTSTATUS status = reference_subject(token_handle, &t);
    if (!NT_SUCCESS(status))
        return status;
    /* an ace for a sid that is not valid is not added to the list, so it grants nothing. */
    const UCHAR *sids[3];
    ULONG n = 0;
    if (sid && RtlValidSid(sid) && SepSidLength(sid) <= SEP_SID_MAX)
        sids[n++] = sid;
    if (flags & CTMF_VALID_FLAGS)
        sids[n++] = SeSidAllAppPackages;
    if (flags & CTMF_INCLUDE_LPAC)
        sids[n++] = SeSidRestrictedPackages;
    ExAcquireFastMutex(&SeLock);
    *is_member = granted_by(t, sids, n, 1, g_membership_mapping) == 1;
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(t);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlCheckTokenMembership(HANDLE token_handle, PSID sid, PBOOLEAN is_member)
{
    return RtlCheckTokenMembershipEx(token_handle, sid, 0, is_member);
}

/* a token without the capability is answered with STATUS_ACCESS_DENIED, as the access check of windows says. */
NTSTATUS NTAPI RtlCheckTokenCapability(HANDLE token_handle, PSID capability, PBOOLEAN has_capability)
{
    *has_capability = FALSE;
    if (!RtlIsCapabilitySid(capability))
        return STATUS_INVALID_PARAMETER;
    PTOKEN t;
    NTSTATUS status = reference_subject(token_handle, &t);
    if (!NT_SUCCESS(status))
        return status;
    ExAcquireFastMutex(&SeLock);
    const UCHAR *sids[2] = {t->Groups[0].Sid, capability};
    ACCESS_MASK granted = granted_by(t, sids, SepSidLength(capability) <= SEP_SID_MAX ? 2 : 1, 0x10001,
                                     g_capability_mapping);
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(t);
    if (granted != 0x10001)
        return STATUS_ACCESS_DENIED;
    *has_capability = TRUE;
    return STATUS_SUCCESS;
}

static const UNICODE_STRING g_legacy_capabilities[12] = {
    RTL_CONSTANT_STRING(L"INTERNETCLIENT"),
    RTL_CONSTANT_STRING(L"INTERNETCLIENTSERVER"),
    RTL_CONSTANT_STRING(L"PRIVATENETWORKCLIENTSERVER"),
    RTL_CONSTANT_STRING(L"PICTURESLIBRARY"),
    RTL_CONSTANT_STRING(L"VIDEOSLIBRARY"),
    RTL_CONSTANT_STRING(L"MUSICLIBRARY"),
    RTL_CONSTANT_STRING(L"DOCUMENTSLIBRARY"),
    RTL_CONSTANT_STRING(L"ENTERPRISEAUTHENTICATION"),
    RTL_CONSTANT_STRING(L"SHAREDUSERCERTIFICATES"),
    RTL_CONSTANT_STRING(L"REMOVABLESTORAGE"),
    RTL_CONSTANT_STRING(L"APPOINTMENTS"),
    RTL_CONSTANT_STRING(L"CONTACTS"),
};

/*
 * the group sid is S-1-5-32 and the sha-256 of the upper case name, the capability sid S-1-15-3 and either the
 * number of a capability windows 8 knew or 1024, 65536 for isolatedWin32- ones, with the same hash.
 */
NTSTATUS NTAPI RtlDeriveCapabilitySidsFromName(PCUNICODE_STRING name, PSID group_sid, PSID capability_sid)
{
    if (!name || !group_sid || !capability_sid)
        __fastfail(5); /* FAST_FAIL_INVALID_ARG. */
    memset(capability_sid, 0, 48);
    memset(group_sid, 0, 44);
    UNICODE_STRING upper = {};
    NTSTATUS status = RtlUpcaseUnicodeString(&upper, name, TRUE);
    if (!NT_SUCCESS(status))
        return status;
    ULONG hash[8];
    mime_hash(&mime_sha256, upper.Buffer, upper.Length, (uint8_t *)hash);
    ULONG sub[10] = {32};
    memcpy(sub + 1, hash, sizeof(hash));
    SepMakeSid(group_sid, 5, 9, sub);
    ULONG legacy = 0;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_legacy_capabilities) && !legacy; i++)
        if (RtlEqualUnicodeString(&upper, &g_legacy_capabilities[i], FALSE))
            legacy = i + 1;
    RtlFreeUnicodeString(&upper);
    if (legacy) {
        ULONG two[2] = {3, legacy};
        SepMakeSid(capability_sid, 15, 2, two);
    } else {
        static const UNICODE_STRING isolated = RTL_CONSTANT_STRING(L"isolatedWin32-");
        sub[0] = 3;
        sub[1] = RtlPrefixUnicodeString(&isolated, name, TRUE) ? 0x10000 : 1024;
        memcpy(sub + 2, hash, sizeof(hash));
        SepMakeSid(capability_sid, 15, 10, sub);
    }
    return STATUS_SUCCESS;
}

static BOOLEAN multi_session_sku(void)
{
    return (SharedUserData->SharedDataFlags & 0x100) != 0;
}

/* whether the token of the handle, else the thread's own one, is an app container. */
static NTSTATUS is_app_container(HANDLE token_handle, BOOLEAN *result)
{
    *result = FALSE;
    PTOKEN t = nullptr;
    if (token_handle) {
        NTSTATUS status = reference_subject(token_handle, &t);
        if (!NT_SUCCESS(status))
            return status;
    } else {
        t = SepReferenceEffectiveToken(PsCurrentThread());
        if (!t)
            return STATUS_NO_TOKEN;
    }
    ExAcquireFastMutex(&SeLock);
    *result = (t->Flags & TOKEN_LOWBOX) != 0;
    ExReleaseFastMutex(&SeLock);
    ObDereferenceObject(t);
    return STATUS_SUCCESS;
}

/*
 * a capability the licence names as a system capability is only granted to an app container that is also a device
 * owner, "DO", or interactive, "IU". without such a licence value the capability stands.
 */
static NTSTATUS system_capability(HANDLE token_handle, PCUNICODE_STRING name, PBOOLEAN has_capability)
{
    static const WCHAR prefix[] = L"Security-System-Capability-";
    USHORT size = name->Length + 56;
    PWSTR buffer = ExAllocatePool2(POOL_FLAG_PAGED, size, KI_TAG('S', 't', 'r', 'g'));
    if (!buffer)
        return STATUS_NO_MEMORY;
    memcpy(buffer, prefix, sizeof(prefix) - sizeof(WCHAR));
    memcpy(buffer + RTL_NUMBER_OF(prefix) - 1, name->Buffer, name->Length);
    UNICODE_STRING full = {(USHORT)(sizeof(prefix) - sizeof(WCHAR) + name->Length), size, buffer};
    ULONG type = 0, length = 0;
    const void *data = nullptr;
    BOOLEAN found = ExQueryLicenseValue(&full, &type, &data, &length);
    ExFreePool(buffer);
    if (!found)
        return STATUS_SUCCESS;
    *has_capability = FALSE;
    if (type != LICENCE_SZ)
        return STATUS_UNSUCCESSFUL;
    SIZE_T chars = length / sizeof(WCHAR);
    while (chars && !((const WCHAR *)data)[chars - 1])
        chars--;
    const UCHAR *sid;
    if (!RtlCompareUnicodeStrings(data, chars, L"DO", 2, FALSE))
        sid = g_device_owners;
    else if (!RtlCompareUnicodeStrings(data, chars, L"IU", 2, FALSE))
        sid = g_interactive;
    else
        return STATUS_UNSUCCESSFUL;
    BOOLEAN member = FALSE, container = FALSE;
    NTSTATUS status = RtlCheckTokenMembershipEx(token_handle, (PSID)sid, CTMF_INCLUDE_LPAC, &member);
    if (NT_SUCCESS(status) && member) {
        status = is_app_container(token_handle, &container);
        if (NT_SUCCESS(status) && container)
            *has_capability = TRUE;
    }
    return status;
}

/*
 * a token has a capability when it is in the capability's group, is the system, an administrator or interactive,
 * and its capabilities, if it is an app container, hold it. on a multi session sku a capability listed under
 * AdminCapabilities is only for the system and administrators.
 */
NTSTATUS NTAPI RtlCapabilityCheck(HANDLE token_handle, PUNICODE_STRING name, PBOOLEAN has_capability)
{
    if (!name || !has_capability)
        return STATUS_INVALID_PARAMETER;
    *has_capability = FALSE;
    UCHAR group[SEP_SID_MAX], capability[SEP_SID_MAX];
    NTSTATUS status = RtlDeriveCapabilitySidsFromName(name, group, capability);
    if (!NT_SUCCESS(status))
        return status;
    BOOLEAN admin_only = FALSE;
    if (multi_session_sku()) {
        UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\Software\\Microsoft\\SecurityManager\\AdminCapabilities");
        OBJECT_ATTRIBUTES oa = {sizeof(oa), nullptr, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr};
        HANDLE key = nullptr;
        if (NT_SUCCESS(ZwOpenKey(&key, KEY_READ_, &oa))) {
            ULONG64 value[2] = {};
            ULONG returned = 0;
            admin_only = NT_SUCCESS(ZwQueryValueKey(key, name, 2, value, sizeof(value), &returned));
            ZwClose(key);
        }
    }
    BOOLEAN member = FALSE, system = FALSE, admin = FALSE, check = FALSE;
    if (!admin_only) {
        status = RtlCheckTokenMembershipEx(token_handle, group, CTMF_INCLUDE_LPAC, &member);
        if (!NT_SUCCESS(status))
            return status;
        check = member;
    }
    if (!check) {
        status = RtlCheckTokenMembership(token_handle, (PSID)SeSidSystem, &system);
        if (!NT_SUCCESS(status))
            return status;
        check = system;
    }
    if (!check) {
        status = RtlCheckTokenMembership(token_handle, (PSID)SeSidAdministrators, &admin);
        if (!NT_SUCCESS(status))
            return status;
        check = admin;
    }
    if (!check && !admin_only) {
        status = RtlCheckTokenMembershipEx(token_handle, (PSID)g_interactive, CTMF_INCLUDE_LPAC, &member);
        if (!NT_SUCCESS(status))
            return status;
        check = member;
    }
    if (check) {
        BOOLEAN has = FALSE;
        status = RtlCheckTokenCapability(token_handle, capability, &has);
        if (!NT_SUCCESS(status))
            return status;
        *has_capability = has;
    }
    if (*has_capability && !admin && !system)
        status = system_capability(token_handle, name, has_capability);
    return status;
}

/*
 * a user mode subject is sandboxed when its token is an identification or anonymous one, or is below medium
 * integrity. the token is the client one of the context, else its primary one, or the calling thread's.
 */
BOOLEAN NTAPI RtlIsSandboxedToken(PVOID context, KPROCESSOR_MODE mode)
{
    if (mode == KernelMode)
        return FALSE;
    const SUBJECT_CONTEXT *subject = context;
    PTOKEN t = nullptr;
    if (subject) {
        t = subject->ClientToken ? subject->ClientToken : subject->PrimaryToken;
        if (t)
            ObReferenceObject(t);
    } else {
        t = SepReferenceEffectiveToken(PsCurrentThread());
    }
    if (!t)
        return FALSE;
    BOOLEAN sandboxed = FALSE;
    if (KeGetPreviousMode() != KernelMode) {
        ExAcquireFastMutex(&SeLock);
        sandboxed = (t->Type == TokenImpersonation && t->ImpersonationLevel < SecurityImpersonation) ||
                    !(t->Flags & TOKEN_NOT_LOW);
        ExReleaseFastMutex(&SeLock);
    }
    ObDereferenceObject(t);
    return sandboxed;
}

/* the rids of the groups an elevated token holds and a filtered one only has for deny, service sids aside. */
static const ULONG g_elevated_rids[19] = {0x200, 0x204, 0x209, 0x1F2, 0x205, 0x206, 0x207, 0x208, 0x220, 0x223,
                                          0x224, 0x225, 0x226, 0x227, 0x229, 0x22A, 0x22C, 0x239, 0x72};

BOOLEAN NTAPI RtlIsElevatedRid(PSID_AND_ATTRIBUTES group)
{
    if (!group || (group->Attributes & (SE_GROUP_USE_FOR_DENY_ONLY | SE_GROUP_INTEGRITY)))
        return FALSE;
    UCHAR count = *RtlSubAuthorityCountSid(group->Sid);
    if (!count || *RtlSubAuthoritySid(group->Sid, 0) - 80 <= 31)
        return FALSE;
    ULONG rid = *RtlSubAuthoritySid(group->Sid, count - 1u);
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_elevated_rids); i++)
        if (rid == g_elevated_rids[i])
            return TRUE;
    return FALSE;
}

/* the flags of SharedDataFlags as RTL_ELEVATION_FLAGS: elevation, virtualization, installer detection, and 8 or 16. */
NTSTATUS NTAPI RtlQueryElevationFlags(PULONG flags)
{
    ULONG shared = SharedUserData->SharedDataFlags, value = 0;
    if (shared & 2)
        value |= 1;
    if (shared & 4)
        value |= 2;
    if (shared & 8)
        value |= 4;
    *flags = value | (shared & 0x1000 ? 16 : 8);
    return STATUS_SUCCESS;
}

/*
 * the package of a token is its WIN://SYSAPPID security attribute. mime's tokens carry no such attribute, which is
 * how windows answers for a process outside a package: nothing is present and the attribute is not found.
 */
NTSTATUS NTAPI RtlQueryPackageClaims(PVOID token, PWSTR package_full_name,
                                     PSIZE_T package_size, PWSTR app_id,
                                     PSIZE_T app_id_size, PGUID dynamic_id,
                                     PVOID claim, PULONG64 attributes_present)
{
  if (package_full_name && !package_size)
    return STATUS_INVALID_PARAMETER;
  if (app_id && !app_id_size)
    return STATUS_INVALID_PARAMETER;
  if (attributes_present)
    *attributes_present = 0;
  if (package_size)
    *package_size = 0;
  if (app_id_size)
    *app_id_size = 0;
  if (dynamic_id)
    memset(dynamic_id, 0, sizeof(*dynamic_id));
  if (claim)
    *(PULONG64)claim = 0;

  if (!token)
    return STATUS_NOT_FOUND_;

  HANDLE tok_handle = (HANDLE)token;
  if (tok_handle == (HANDLE)(LONG_PTR)-4 ||
      tok_handle == (HANDLE)(LONG_PTR)-5 ||
      tok_handle == (HANDLE)(LONG_PTR)-6)
    return STATUS_NOT_FOUND_;

  return STATUS_NOT_FOUND_;
}

NTSTATUS NTAPI RtlQueryPackageIdentity(PVOID token, PWSTR package_full_name,
                                       PSIZE_T package_size, PWSTR app_id,
                                       PSIZE_T app_id_size, PBOOLEAN packaged)
{
  if (packaged)
    *packaged = FALSE;
  ULONG64 claim = 0;
  NTSTATUS status = RtlQueryPackageClaims(
      token, package_full_name, package_size, app_id, app_id_size, nullptr,
      &claim, nullptr);
  if (NT_SUCCESS(status) && packaged)
    *packaged = (ULONG)claim != 0;
  return status;
}

NTSTATUS NTAPI RtlQueryPackageIdentityEx(PVOID token, PWSTR package_full_name,
                                         PSIZE_T package_size, PWSTR app_id,
                                         PSIZE_T app_id_size, PGUID dynamic_id,
                                         PULONG64 flags)
{
  if (flags)
    *flags = 0;
  ULONG64 claim = 0;
  NTSTATUS status = RtlQueryPackageClaims(
      token, package_full_name, package_size, app_id, app_id_size, dynamic_id,
      flags ? &claim : nullptr, nullptr);
  if (NT_SUCCESS(status) && flags)
    *flags = (ULONG)claim;
  return status;
}

/* untrusted is a label below medium; a descriptor without a label, or with a higher one, is trusted. */
static BOOLEAN label_untrusted(const UCHAR *sd)
{
    PACL sacl = nullptr;
    BOOLEAN present = FALSE, defaulted;
    if (!NT_SUCCESS(RtlGetSaclSecurityDescriptor((PSECURITY_DESCRIPTOR)sd, &present, &sacl, &defaulted)) || !present ||
        !sacl)
        return FALSE;
    const UCHAR *ace = (const UCHAR *)(sacl + 1);
    for (ULONG i = 0; i < sacl->AceCount; i++, ace += *(const USHORT *)(ace + 2)) {
        if (ace[0] != SYSTEM_MANDATORY_LABEL_ACE_TYPE || (ace[1] & INHERIT_ONLY_ACE))
            continue;
        UCHAR count = ace[9];
        return !count || *(const ULONG *)(ace + 16 + 4 * (count - 1)) < MIC_MEDIUM;
    }
    return FALSE;
}

NTSTATUS NTAPI RtlIsUntrustedObject(HANDLE handle, PVOID object, PBOOLEAN untrusted)
{
    *untrusted = TRUE;
    if (object) {
        if (handle)
            return STATUS_INVALID_PARAMETER;
        SD_BLOB *sd = nullptr;
        NTSTATUS status = ObReferenceSecurity(object, &sd);
        if (!NT_SUCCESS(status))
            return status;
        *untrusted = sd && label_untrusted(sd->Data);
        if (sd)
            SeSdDereference(sd);
        return STATUS_SUCCESS;
    }
    if (!handle)
        return STATUS_INVALID_PARAMETER;
    UCHAR small[128];
    PUCHAR buffer = small;
    ULONG needed = 0;
    NTSTATUS status = ZwQuerySecurityObject(handle, LABEL_SECURITY_INFORMATION, small, 124, &needed);
    if (status == STATUS_BUFFER_TOO_SMALL) {
        buffer = ExAllocatePool2(POOL_FLAG_PAGED, needed, KI_TAG('R', 't', 'P', 'b'));
        if (!buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        status = ZwQuerySecurityObject(handle, LABEL_SECURITY_INFORMATION, buffer, needed, &needed);
    }
    if (NT_SUCCESS(status))
        *untrusted = label_untrusted(buffer);
    if (buffer != small)
        ExFreePool(buffer);
    return status;
}
