#include "se.h"
#include <mime/ntse.h>

/* the token routines of drivers, impersonation through ps, the client contexts of servers, and SeExports. */
#define SE_TAG KI_TAG('S', 'e', 'i', 'S')
#define STATUS_BAD_IMPERSONATION_LEVEL_ ((NTSTATUS)0xC00000A5L)
#define SECURITY_QOS_V1_SIZE 12

NTSTATUS SepQueryTokenToPool(PTOKEN token, ULONG klass, PVOID *out);

NTSTATUS NTAPI SeQueryInformationToken(PACCESS_TOKEN token, ULONG klass, PVOID *information)
{
    return SepQueryTokenToPool(token, klass, information);
}

NTSTATUS NTAPI SeQueryAuthenticationIdToken(PACCESS_TOKEN token, PLUID id)
{
    ExAcquireFastMutex(&SeLock);
    ULONG64 value = ((PTOKEN)token)->AuthenticationId;
    ExReleaseFastMutex(&SeLock);
    id->LowPart = (ULONG)value;
    id->HighPart = (LONG)(value >> 32);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI SeQuerySessionIdToken(PACCESS_TOKEN token, PULONG session)
{
    ExAcquireFastMutex(&SeLock);
    *session = ((PTOKEN)token)->SessionId;
    ExReleaseFastMutex(&SeLock);
    return STATUS_SUCCESS;
}

TOKEN_TYPE NTAPI SeTokenType(PACCESS_TOKEN token)
{
    return ((PTOKEN)token)->Type;
}

/* TOKEN_HAS_ADMIN_GROUP: the administrators alias is a group the token may use, not one only for deny. */
BOOLEAN NTAPI SeTokenIsAdmin(PACCESS_TOKEN token)
{
    static const UCHAR admins[16] = {1, 2, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0, 0x20, 2, 0, 0};
    PTOKEN t = token;
    BOOLEAN admin = FALSE;
    ExAcquireFastMutex(&SeLock);
    for (ULONG i = 1; i < t->GroupCount && !admin; i++)
        admin = !(t->Groups[i].Attributes & SE_GROUP_USE_FOR_DENY_ONLY) && SepSidEqual(t->Groups[i].Sid, admins);
    ExReleaseFastMutex(&SeLock);
    return admin;
}

BOOLEAN NTAPI SeTokenIsRestricted(PACCESS_TOKEN token)
{
    return (((PTOKEN)token)->Flags & TOKEN_IS_RESTRICTED) != 0;
}

PACCESS_TOKEN NTAPI PsReferenceImpersonationToken(PETHREAD thread, PBOOLEAN copy_on_open, PBOOLEAN effective_only,
                                                  PSECURITY_IMPERSONATION_LEVEL level)
{
    ExAcquireFastMutex(&SeLock);
    PTOKEN t = thread->ImpersonationToken;
    if (t) {
        ObReferenceObject(t);
        *copy_on_open = thread->CopyOnOpen;
        *effective_only = thread->EffectiveOnly;
        *level = thread->ImpersonationLevel;
    }
    ExReleaseFastMutex(&SeLock);
    return t;
}

void NTAPI PsDereferenceImpersonationToken(PACCESS_TOKEN token)
{
    if (token)
        ObDereferenceObject(token);
}

NTSTATUS NTAPI PsImpersonateClient(PETHREAD thread, PACCESS_TOKEN token, BOOLEAN copy_on_open, BOOLEAN effective_only,
                                   SECURITY_IMPERSONATION_LEVEL level)
{
    return SepImpersonateClient(thread, token, copy_on_open, effective_only, level);
}

void NTAPI PsRevertToSelf(void)
{
    SepImpersonateClient(PsCurrentThread(), nullptr, FALSE, FALSE, 0);
}

/*
 * SepCreateClientSecurity: static tracking keeps a copy of the client's token made now, dynamic tracking the token
 * itself. a client that only allows anonymous or identification access stays at that level.
 */
static NTSTATUS client_security(PTOKEN token, BOOLEAN impersonating, ULONG token_level,
                                PSECURITY_QUALITY_OF_SERVICE qos, BOOLEAN remote, PSECURITY_CLIENT_CONTEXT context)
{
    if (impersonating && token_level < SecurityImpersonation && qos->ImpersonationLevel > token_level)
        return STATUS_BAD_IMPERSONATION_LEVEL_;
    context->SecurityQos = *qos;
    context->SecurityQos.Length = SECURITY_QOS_V1_SIZE;
    context->ServerIsRemote = remote;
    context->DirectlyAccessClientToken = qos->ContextTrackingMode == SECURITY_DYNAMIC_TRACKING;
    context->DirectAccessEffectiveOnly = qos->EffectiveOnly;
    if (context->DirectlyAccessClientToken) {
        ObReferenceObject(token);
        context->ClientToken = token;
    } else {
        NTSTATUS status = STATUS_SUCCESS;
        ExAcquireFastMutex(&SeLock);
        PTOKEN copy = SepDuplicate(token, TokenImpersonation, qos->ImpersonationLevel, qos->EffectiveOnly, &status);
        ExReleaseFastMutex(&SeLock);
        if (!copy)
            return NT_SUCCESS(status) ? STATUS_INSUFFICIENT_RESOURCES : status;
        context->ClientToken = copy;
    }
    PTOKEN t = context->ClientToken;
    ExAcquireFastMutex(&SeLock);
    context->ClientTokenControl.TokenId.LowPart = (ULONG)t->TokenId;
    context->ClientTokenControl.TokenId.HighPart = (LONG)(t->TokenId >> 32);
    context->ClientTokenControl.AuthenticationId.LowPart = (ULONG)t->AuthenticationId;
    context->ClientTokenControl.AuthenticationId.HighPart = (LONG)(t->AuthenticationId >> 32);
    context->ClientTokenControl.ModifiedId.LowPart = (ULONG)t->ModifiedId;
    context->ClientTokenControl.ModifiedId.HighPart = (LONG)(t->ModifiedId >> 32);
    memcpy(&context->ClientTokenControl.TokenSource, t->Source, sizeof(TOKEN_SOURCE));
    ExReleaseFastMutex(&SeLock);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI SeCreateClientSecurity(PETHREAD client, PSECURITY_QUALITY_OF_SERVICE qos, BOOLEAN remote,
                                      PSECURITY_CLIENT_CONTEXT context)
{
    BOOLEAN copy_on_open, effective_only;
    SECURITY_IMPERSONATION_LEVEL level = 0;
    PTOKEN token = PsReferenceImpersonationToken(client, &copy_on_open, &effective_only, &level);
    BOOLEAN impersonating = token != nullptr;
    if (!token)
        token = SepReferencePrimaryToken((PEPROCESS)client->Tcb.Process);
    if (!token)
        return STATUS_NO_TOKEN;
    NTSTATUS status = client_security(token, impersonating, level, qos, remote, context);
    ObDereferenceObject(token);
    return status;
}

NTSTATUS NTAPI SeCreateClientSecurityFromSubjectContext(PSECURITY_SUBJECT_CONTEXT subject,
                                                        PSECURITY_QUALITY_OF_SERVICE qos, BOOLEAN remote,
                                                        PSECURITY_CLIENT_CONTEXT context)
{
    PTOKEN token = subject->ClientToken ? subject->ClientToken : subject->PrimaryToken;
    if (!token)
        return STATUS_NO_TOKEN;
    return client_security(token, subject->ClientToken != nullptr, subject->ImpersonationLevel, qos, remote, context);
}

NTSTATUS NTAPI SeImpersonateClientEx(PSECURITY_CLIENT_CONTEXT context, PETHREAD server)
{
    BOOLEAN effective_only =
        context->DirectlyAccessClientToken ? context->SecurityQos.EffectiveOnly : context->DirectAccessEffectiveOnly;
    return PsImpersonateClient(server ? server : PsCurrentThread(), context->ClientToken, TRUE, effective_only,
                               context->SecurityQos.ImpersonationLevel);
}

void NTAPI SeImpersonateClient(PSECURITY_CLIENT_CONTEXT context, PETHREAD server)
{
    SeImpersonateClientEx(context, server);
}

void NTAPI SeDeleteClientSecurity(PSECURITY_CLIENT_CONTEXT context)
{
    if (context->ClientToken)
        ObDereferenceObject(context->ClientToken);
    context->ClientToken = nullptr;
}

NTSTATUS NTAPI NtImpersonateThread(HANDLE server_thread_handle,
                                   HANDLE client_thread_handle,
                                   PSECURITY_QUALITY_OF_SERVICE sqos)
{
  if (!sqos)
    return STATUS_INVALID_PARAMETER;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  SECURITY_QUALITY_OF_SERVICE qos;
  if (mode == UserMode) {
    if (!NT_SUCCESS(KiCopyFromUser(&qos, sqos, sizeof(qos))))
      return STATUS_ACCESS_VIOLATION;
  }
  else {
    qos = *sqos;
  }

  if (qos.Length < sizeof(SECURITY_QUALITY_OF_SERVICE) ||
      qos.ImpersonationLevel > SecurityDelegation)
    return STATUS_INVALID_PARAMETER;

  PETHREAD server_thread = nullptr;
  PETHREAD client_thread = nullptr;
  ACCESS_MASK server_access = 0;
  ACCESS_MASK client_access = 0;

  NTSTATUS status = ObReferenceHandle(server_thread_handle, PsThreadTypeObject,
                                      mode, (PVOID *)&server_thread,
                                      &server_access);
  if (!NT_SUCCESS(status))
    return status;

  if (mode == UserMode && !(server_access & THREAD_IMPERSONATE)) {
    ObDereferenceObject(server_thread);
    return STATUS_ACCESS_DENIED;
  }

  status = ObReferenceHandle(client_thread_handle, PsThreadTypeObject, mode,
                             (PVOID *)&client_thread, &client_access);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(server_thread);
    return status;
  }

  if (mode == UserMode && !(client_access & THREAD_DIRECT_IMPERSONATION)) {
    ObDereferenceObject(client_thread);
    ObDereferenceObject(server_thread);
    return STATUS_ACCESS_DENIED;
  }

  SECURITY_CLIENT_CONTEXT ctx = {};
  status = SeCreateClientSecurity(client_thread, &qos, FALSE, &ctx);
  if (NT_SUCCESS(status)) {
    status = SeImpersonateClientEx(&ctx, server_thread);
    SeDeleteClientSecurity(&ctx);
  }

  ObDereferenceObject(client_thread);
  ObDereferenceObject(server_thread);
  return status;
}

/* ---------------------------------------------------------------- SeExports */

KI_PAGEDATA PSE_EXPORTS SeExports;
KI_PAGEDATA PACL SePublicDefaultDacl;
KI_PAGEDATA PACL SeSystemDefaultDacl;
KI_PAGEDATA PSECURITY_DESCRIPTOR SeSystemDefaultSd;

/* an acl of allowed aces in pool, each a sid with its mask, as SepInitSystemDacls builds them. */
static PACL system_dacl(ULONG count, const ACCESS_MASK *masks, PSID const *sids)
{
    ULONG size = sizeof(ACL);
    for (ULONG i = 0; i < count; i++)
        size += 8 + RtlLengthSid(sids[i]);
    PACL acl = ExAllocatePool2(POOL_FLAG_PAGED, size, SE_TAG);
    if (!acl)
        return nullptr;
    RtlCreateAcl(acl, size, ACL_REVISION);
    for (ULONG i = 0; i < count; i++)
        RtlAddAccessAllowedAce(acl, ACL_REVISION, masks[i], sids[i]);
    return acl;
}

NTSTATUS NTAPI RtlDeriveCapabilitySidsFromName(PCUNICODE_STRING name, PSID group_sid, PSID capability_sid);

typedef struct {
    UCHAR Authority;
    UCHAR Count;
    ULONG Sub[6];
} SID_SPEC;

static PSID make_sid(PUCHAR *cursor, const SID_SPEC *spec)
{
    PUCHAR sid = *cursor;
    SepMakeSid(sid, spec->Authority, spec->Count, spec->Sub);
    *cursor += (8 + 4 * spec->Count + 7) & ~7u;
    return sid;
}

/* SepVariableInitialization: the privilege luids and the well known sids of windows, in one block of pool. */
void SepInitializeExports(void)
{
    static const SID_SPEC specs[] = {
        {0, 1, {0}},          {1, 1, {0}},          {2, 1, {0}},          {3, 1, {0}},          {3, 1, {1}},
        {5, 0, {0}},          {5, 1, {1}},          {5, 1, {2}},          {5, 1, {3}},          {5, 1, {4}},
        {5, 1, {18}},         {5, 2, {32, 544}},    {5, 2, {32, 545}},    {5, 2, {32, 546}},    {5, 2, {32, 547}},
        {5, 2, {32, 548}},    {5, 2, {32, 549}},    {5, 2, {32, 550}},    {5, 2, {32, 551}},    {5, 1, {11}},
        {5, 1, {12}},         {5, 1, {7}},          {5, 1, {19}},         {5, 1, {20}},         {5, 1, {17}},
        {16, 1, {0}},         {16, 1, {0x1000}},    {16, 1, {0x2000}},    {16, 1, {0x3000}},    {16, 1, {0x4000}},
        {3, 1, {4}},          {15, 2, {2, 1}},      {5, 6, {84, 0, 0, 0, 0, 0}},                {19, 2, {1024, 0x2000}},
        {5, 6, {80, 956008885, 3418522649u, 1831038044, 1853292631, 2271478464u}},             {15, 2, {3, 0x10000}},
        {15, 2, {2, 2}},
    };
    static const WCHAR *const silo_capabilities[] = {L"isolatedWin32-volumeRootMinimal",
                                                     L"isolatedWin32-profilesRootMinimal",
                                                     L"isolatedWin32-promptForAccess",
                                                     L"isolatedWin32-accessToPublisherDirectory"};
    ULONG size = sizeof(SE_EXPORTS) + RTL_NUMBER_OF(specs) * 32 + RTL_NUMBER_OF(silo_capabilities) * 48 + 48;
    PUCHAR block = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, SE_TAG);
    if (!block)
        return;
    PSE_EXPORTS e = (PSE_EXPORTS)block;
    PUCHAR cursor = block + ((sizeof(SE_EXPORTS) + 7) & ~7u);
#define LUID_OF(field, value) e->field.LowPart = (value)
    LUID_OF(SeCreateTokenPrivilege, 2);
    LUID_OF(SeAssignPrimaryTokenPrivilege, 3);
    LUID_OF(SeLockMemoryPrivilege, 4);
    LUID_OF(SeIncreaseQuotaPrivilege, 5);
    LUID_OF(SeUnsolicitedInputPrivilege, 6);
    LUID_OF(SeTcbPrivilege, 7);
    LUID_OF(SeSecurityPrivilege, 8);
    LUID_OF(SeTakeOwnershipPrivilege, 9);
    LUID_OF(SeLoadDriverPrivilege, 10);
    LUID_OF(SeSystemProfilePrivilege, 11);
    LUID_OF(SeSystemtimePrivilege, 12);
    LUID_OF(SeProfileSingleProcessPrivilege, 13);
    LUID_OF(SeIncreaseBasePriorityPrivilege, 14);
    LUID_OF(SeCreatePagefilePrivilege, 15);
    LUID_OF(SeCreatePermanentPrivilege, 16);
    LUID_OF(SeBackupPrivilege, 17);
    LUID_OF(SeRestorePrivilege, 18);
    LUID_OF(SeShutdownPrivilege, 19);
    LUID_OF(SeDebugPrivilege, 20);
    LUID_OF(SeAuditPrivilege, 21);
    LUID_OF(SeSystemEnvironmentPrivilege, 22);
    LUID_OF(SeChangeNotifyPrivilege, 23);
    LUID_OF(SeRemoteShutdownPrivilege, 24);
    LUID_OF(SeUndockPrivilege, 25);
    LUID_OF(SeSyncAgentPrivilege, 26);
    LUID_OF(SeEnableDelegationPrivilege, 27);
    LUID_OF(SeManageVolumePrivilege, 28);
    LUID_OF(SeImpersonatePrivilege, 29);
    LUID_OF(SeCreateGlobalPrivilege, 30);
    LUID_OF(SeTrustedCredManAccessPrivilege, 31);
    LUID_OF(SeRelabelPrivilege, 32);
    LUID_OF(SeIncreaseWorkingSetPrivilege, 33);
    LUID_OF(SeTimeZonePrivilege, 34);
    LUID_OF(SeCreateSymbolicLinkPrivilege, 35);
    LUID_OF(SeDelegateSessionUserImpersonatePrivilege, 36);
#undef LUID_OF
    PSID *targets[] = {
        &e->SeNullSid,           &e->SeWorldSid,          &e->SeLocalSid,           &e->SeCreatorOwnerSid,
        &e->SeCreatorGroupSid,   &e->SeNtAuthoritySid,    &e->SeDialupSid,          &e->SeNetworkSid,
        &e->SeBatchSid,          &e->SeInteractiveSid,    &e->SeLocalSystemSid,     &e->SeAliasAdminsSid,
        &e->SeAliasUsersSid,     &e->SeAliasGuestsSid,    &e->SeAliasPowerUsersSid, &e->SeAliasAccountOpsSid,
        &e->SeAliasSystemOpsSid, &e->SeAliasPrintOpsSid,  &e->SeAliasBackupOpsSid,  &e->SeAuthenticatedUsersSid,
        &e->SeRestrictedSid,     &e->SeAnonymousLogonSid, &e->SeLocalServiceSid,    &e->SeNetworkServiceSid,
        &e->SeIUserSid,          &e->SeUntrustedMandatorySid, &e->SeLowMandatorySid, &e->SeMediumMandatorySid,
        &e->SeHighMandatorySid,  &e->SeSystemMandatorySid, &e->SeOwnerRightsSid,    &e->SeAllAppPackagesSid,
        &e->SeUserModeDriversSid, &e->SeProcTrustWinTcbSid, &e->SeTrustedInstallerSid, &e->SeAppSiloSid,
        &e->SeAllRestrictedAppPackagesSid,
    };
    static_assert(RTL_NUMBER_OF(targets) == RTL_NUMBER_OF(specs));
    for (ULONG i = 0; i < RTL_NUMBER_OF(specs); i++)
        *targets[i] = make_sid(&cursor, &specs[i]);
    PSID *capabilities[] = {&e->SeAppSiloVolumeRootMinimalCapabilitySid, &e->SeAppSiloProfilesRootMinimalCapabilitySid,
                            &e->SeAppSiloPromptForAccessCapabilitySid,
                            &e->SeAppSiloAccessToPublisherDirectoryCapabilitySid};
    PUCHAR group = cursor;
    cursor += 48;
    for (ULONG i = 0; i < RTL_NUMBER_OF(silo_capabilities); i++) {
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, silo_capabilities[i]);
        if (NT_SUCCESS(RtlDeriveCapabilitySidsFromName(&name, group, cursor))) {
            *capabilities[i] = cursor;
            cursor += 48;
        }
    }
    SeExports = e;
    /* the public default lets everyone execute, the system default lets administrators read and execute. */
    static const ACCESS_MASK public_masks[] = {GENERIC_EXECUTE, GENERIC_ALL, GENERIC_ALL};
    PSID public_sids[] = {e->SeWorldSid, e->SeLocalSystemSid, e->SeAliasAdminsSid};
    SePublicDefaultDacl = system_dacl(3, public_masks, public_sids);
    static const ACCESS_MASK system_masks[] = {GENERIC_ALL, GENERIC_READ | GENERIC_EXECUTE | READ_CONTROL};
    PSID system_sids[] = {e->SeLocalSystemSid, e->SeAliasAdminsSid};
    SeSystemDefaultDacl = system_dacl(2, system_masks, system_sids);
    PSECURITY_DESCRIPTOR system_sd = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, sizeof(SECURITY_DESCRIPTOR),
      KI_TAG('S', 'e', 'S', 'd'));
    if (system_sd) {
      RtlCreateSecurityDescriptor(system_sd, SECURITY_DESCRIPTOR_REVISION);
      RtlSetDaclSecurityDescriptor(system_sd, TRUE, SeSystemDefaultDacl, FALSE);
      SeSystemDefaultSd = system_sd;
    }
}
