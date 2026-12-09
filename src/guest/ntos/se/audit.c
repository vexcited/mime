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

/* the checks windows makes before it hands the record to the local security authority. */
NTSTATUS NTAPI SeReportSecurityEventWithSubCategory(ULONG flags, PUNICODE_STRING source, PSID user,
                                                    PSE_ADT_PARAMETER_ARRAY parameters, ULONG subcategory)
{
    if (flags || !source || !source->Buffer || !source->Length || !parameters || subcategory - 100 > 0x3B ||
        parameters->ParameterCount > 0x1C || !(parameters->Type & 0x18))
        return STATUS_INVALID_PARAMETER;
    if (KeGetCurrentIrql() >= DISPATCH_LEVEL)
        return STATUS_NOT_SUPPORTED_;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI SeReportSecurityEvent(ULONG flags, PUNICODE_STRING source, PSID user, PSE_ADT_PARAMETER_ARRAY parameters)
{
    if (flags || !source || !source->Buffer || !source->Length || !parameters || parameters->ParameterCount > 0x1C)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

/* no subcategory of object access is audited, so nothing is generated on the close either. */
void NTAPI SeOpenObjectAuditAlarm(PUNICODE_STRING type, PVOID object, PUNICODE_STRING name, PSECURITY_DESCRIPTOR sd,
                                  PACCESS_STATE state, BOOLEAN created, BOOLEAN granted, KPROCESSOR_MODE mode,
                                  PBOOLEAN generate_on_close)
{
    *generate_on_close = FALSE;
}

void NTAPI SeOpenObjectAuditAlarmForNonObObject(PUNICODE_STRING type, PVOID object, PUNICODE_STRING name,
                                                PSECURITY_DESCRIPTOR sd, PACCESS_STATE state, BOOLEAN created,
                                                BOOLEAN granted, KPROCESSOR_MODE mode, PBOOLEAN generate_on_close)
{
    *generate_on_close = FALSE;
}

void NTAPI SeAuditFipsCryptoSelftests(BOOLEAN success, ULONG algorithms)
{
}
