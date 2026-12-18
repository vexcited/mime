#include "se.h"
#include <mime/ntse.h>

/* claims, linked tokens and signing levels of tokens that drivers ask about. */
#define TOKEN_SECURITY_ATTRIBUTES_CLASS 39
#define TOKEN_SECURITY_ATTRIBUTE_DISABLED_ 0x0010
#define SEP_ELEVATION_TYPE_FULL 2
#define SEP_ELEVATION_TYPE_LIMITED 3

NTSTATUS SepQueryTokenToPool(PTOKEN token, ULONG klass, PVOID *out);

typedef struct {
    UNICODE_STRING Name;
    USHORT ValueType;
    USHORT Reserved;
    ULONG Flags;
    ULONG ValueCount;
    PVOID Values;
} TOKEN_SECURITY_ATTRIBUTE_V1_;

typedef struct {
    USHORT Version;
    USHORT Reserved;
    ULONG AttributeCount;
    TOKEN_SECURITY_ATTRIBUTE_V1_ *Attribute;
} TOKEN_SECURITY_ATTRIBUTES_INFORMATION_;

/* an enabled attribute of the token of that name, compared without case. */
BOOLEAN NTAPI SeSecurityAttributePresent(PACCESS_TOKEN token, PCUNICODE_STRING name)
{
    TOKEN_SECURITY_ATTRIBUTES_INFORMATION_ *info = nullptr;
    if (!NT_SUCCESS(SepQueryTokenToPool(token, TOKEN_SECURITY_ATTRIBUTES_CLASS, (PVOID *)&info)) || !info)
        return FALSE;
    BOOLEAN found = FALSE;
    for (ULONG i = 0; i < info->AttributeCount && !found; i++)
        found = !(info->Attribute[i].Flags & TOKEN_SECURITY_ATTRIBUTE_DISABLED_) &&
                RtlEqualUnicodeString(&info->Attribute[i].Name, name, TRUE);
    ExFreePool(info);
    return found;
}

/* Windows signing level dominance matrix: returns TRUE if first satisfies second. */
BOOLEAN NTAPI SeCompareSigningLevels(UCHAR first, UCHAR second)
{
    static const USHORT allowed[16] = {
        [0] = 0x0001u,  /* UNCHECKED */
        [1] = 0x0003u,  /* UNSIGNED */
        [2] = 0x0007u,  /* ENTERPRISE */
        [3] = 0x000Bu,  /* DEVELOPER / CUSTOM_1 */
        [4] = 0x0013u,  /* AUTHENTICODE */
        [5] = 0x0023u,  /* CUSTOM_2 */
        [6] = 0x0053u,  /* STORE */
        [7] = 0x0093u,  /* ANTIMALWARE */
        [8] = 0x0153u,  /* MICROSOFT */
        [9] = 0x0203u,  /* CUSTOM_4 */
        [10] = 0x0403u, /* CUSTOM_5 */
        [11] = 0x0813u, /* DYNAMIC_CODEGEN */
        [12] = 0x11D7u, /* WINDOWS */
        [13] = 0x2003u, /* CUSTOM_7 */
        [14] = 0x51D7u, /* WINDOWS_TCB */
        [15] = 0x8003u, /* CUSTOM_6 */
    };
    if (first >= 16 || second >= 16)
        return FALSE;
    return (allowed[first] & (1u << second)) != 0;
}

/*
 * a primary token of the other half of a split administrator's pair when the elevation asked for is that half's, a
 * copy of the token itself otherwise.
 */
NTSTATUS NTAPI SeGetLinkedToken(ULONG elevation, PACCESS_TOKEN token, PACCESS_TOKEN *linked)
{
    *linked = nullptr;
    if (elevation != SEP_ELEVATION_TYPE_FULL && elevation != SEP_ELEVATION_TYPE_LIMITED)
        return STATUS_INVALID_PARAMETER;
    PTOKEN t = token;
    NTSTATUS status = STATUS_SUCCESS;
    ExAcquireFastMutex(&SeLock);
    PTOKEN source = t;
    if (t->Linked && ((elevation == SEP_ELEVATION_TYPE_FULL && t->ElevationType == SEP_ELEVATION_LIMITED) ||
                      (elevation == SEP_ELEVATION_TYPE_LIMITED && t->ElevationType == SEP_ELEVATION_FULL)))
        source = t->Linked;
    PTOKEN copy = SepDuplicate(source, TokenPrimary, SecurityAnonymous, FALSE, &status);
    ExReleaseFastMutex(&SeLock);
    if (!copy)
        return status;
    *linked = copy;
    return STATUS_SUCCESS;
}

/* the hint names what the caller knows of the descriptor beforehand; the check is the same without it. */
BOOLEAN NTAPI SeAccessCheckWithHint(PSECURITY_DESCRIPTOR sd, ULONG hint, PSECURITY_SUBJECT_CONTEXT subject,
                                    BOOLEAN locked, ACCESS_MASK desired, ACCESS_MASK previous,
                                    PPRIVILEGE_SET *privileges, PGENERIC_MAPPING mapping, KPROCESSOR_MODE mode,
                                    PACCESS_MASK granted, PNTSTATUS status)
{
    return SeAccessCheck(sd, subject, locked, desired, previous, privileges, mapping, mode, granted, status);
}

/*
 * logon sessions, counted by the tokens that carry their id. when the last token of a session goes, the routines file
 * systems registered hear of it, for a session one of them marked. the sessions of the system's own accounts never
 * end.
 */
typedef struct LOGON_SESSION {
    struct LOGON_SESSION *Next;
    ULONG64 Id;
    LONG Tokens;
    BOOLEAN Marked;
} LOGON_SESSION;

typedef struct NOTIFY_ROUTINE {
    struct NOTIFY_ROUTINE *Next;
    PVOID Routine;
    PVOID Context;
    BOOLEAN Ex;
} NOTIFY_ROUTINE;

static LOGON_SESSION *g_sessions;
static KSPIN_LOCK g_sessions_lock;
static NOTIFY_ROUTINE *g_notify;
static FAST_MUTEX g_notify_lock;

#define SE_FS_TAG KI_TAG('S', 'e', 'F', 'S')

static void notify_lock(void)
{
    ExAcquireFastMutex(&g_notify_lock);
}

void SepInitializeLogonSessions(void)
{
    KeInitializeSpinLock(&g_sessions_lock);
    ExInitializeFastMutex(&g_notify_lock);
}

void SepLogonSessionReference(ULONG64 id)
{
    LOGON_SESSION *fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh), SE_FS_TAG);
    KIRQL irql;
    KeAcquireSpinLock(&g_sessions_lock, &irql);
    LOGON_SESSION *s = g_sessions;
    while (s && s->Id != id)
        s = s->Next;
    if (!s && fresh) {
        s = fresh;
        fresh = nullptr;
        s->Id = id;
        s->Next = g_sessions;
        g_sessions = s;
    }
    if (s)
        s->Tokens++;
    KeReleaseSpinLock(&g_sessions_lock, irql);
    if (fresh)
        ExFreePool(fresh);
}

typedef struct {
    struct {
        LIST_ENTRY List;
        void(NTAPI *WorkerRoutine)(PVOID parameter);
        PVOID Parameter;
    } Item;
    LUID Id;
} SESSION_GONE;

NTKERNELAPI void NTAPI ExQueueWorkItem(PVOID item, ULONG type);

typedef void(NTAPI *TERMINATED_ROUTINE)(PLUID id);
typedef void(NTAPI *TERMINATED_ROUTINE_EX)(PLUID id, PVOID silo, PVOID context);

static void NTAPI notify_file_systems(PVOID parameter)
{
    SESSION_GONE *g = parameter;
    notify_lock();
    for (NOTIFY_ROUTINE *r = g_notify; r; r = r->Next)
        if (!r->Ex)
            ((TERMINATED_ROUTINE)r->Routine)(&g->Id);
    for (NOTIFY_ROUTINE *r = g_notify; r; r = r->Next)
        if (r->Ex)
            ((TERMINATED_ROUTINE_EX)r->Routine)(&g->Id, nullptr, r->Context);
    ExReleaseFastMutex(&g_notify_lock);
    ExFreePool(g);
}

void SepLogonSessionDereference(ULONG64 id)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_sessions_lock, &irql);
    LOGON_SESSION **at = &g_sessions;
    while (*at && (*at)->Id != id)
        at = &(*at)->Next;
    LOGON_SESSION *gone = nullptr;
    if (*at && --(*at)->Tokens <= 0 && id > 0x3E7) {
        gone = *at;
        *at = gone->Next;
    }
    KeReleaseSpinLock(&g_sessions_lock, irql);
    if (!gone)
        return;
    if (gone->Marked) {
        SESSION_GONE *g = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*g), SE_FS_TAG);
        if (g) {
            g->Id.LowPart = (ULONG)id;
            g->Id.HighPart = (LONG)(id >> 32);
            g->Item.WorkerRoutine = notify_file_systems;
            g->Item.Parameter = g;
            ExQueueWorkItem(&g->Item, 1 /* DelayedWorkQueue */);
        }
    }
    ExFreePool(gone);
}

/* a session marked of the silo given, any silo without one; mime's sessions are all of the host. */
NTSTATUS NTAPI SeMarkLogonSessionForTerminationNotificationEx(PLUID id, PVOID silo)
{
    ULONG64 key = (ULONG64)(ULONG)id->HighPart << 32 | id->LowPart;
    KIRQL irql;
    KeAcquireSpinLock(&g_sessions_lock, &irql);
    LOGON_SESSION *s = g_sessions;
    while (s && s->Id != key)
        s = s->Next;
    if (s && !silo)
        s->Marked = TRUE;
    KeReleaseSpinLock(&g_sessions_lock, irql);
    return s && !silo ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

NTSTATUS NTAPI SeMarkLogonSessionForTerminationNotification(PLUID id)
{
    return SeMarkLogonSessionForTerminationNotificationEx(id, nullptr);
}

static NTSTATUS add_routine(PVOID routine, PVOID context, BOOLEAN ex)
{
    if (!routine)
        return STATUS_INVALID_PARAMETER;
    NOTIFY_ROUTINE *r = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*r), SE_FS_TAG);
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    r->Routine = routine;
    r->Context = context;
    r->Ex = ex;
    notify_lock();
    r->Next = g_notify;
    g_notify = r;
    ExReleaseFastMutex(&g_notify_lock);
    return STATUS_SUCCESS;
}

static NTSTATUS remove_routine(PVOID routine, PVOID context, BOOLEAN ex)
{
    if (!routine)
        return STATUS_INVALID_PARAMETER;
    notify_lock();
    NOTIFY_ROUTINE **at = &g_notify;
    while (*at && !((*at)->Routine == routine && (*at)->Ex == ex && (!ex || (*at)->Context == context)))
        at = &(*at)->Next;
    NOTIFY_ROUTINE *r = *at;
    if (r)
        *at = r->Next;
    ExReleaseFastMutex(&g_notify_lock);
    if (!r)
        return STATUS_NOT_FOUND;
    ExFreePool(r);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI SeRegisterLogonSessionTerminatedRoutine(PVOID routine)
{
    return add_routine(routine, nullptr, FALSE);
}

NTSTATUS NTAPI SeUnregisterLogonSessionTerminatedRoutine(PVOID routine)
{
    return remove_routine(routine, nullptr, FALSE);
}

NTSTATUS NTAPI SeRegisterLogonSessionTerminatedRoutineEx(PVOID routine, PVOID context)
{
    return add_routine(routine, context, TRUE);
}

NTSTATUS NTAPI SeUnregisterLogonSessionTerminatedRoutineEx(PVOID routine, PVOID context)
{
    return remove_routine(routine, context, TRUE);
}

/* the server silo of the token's session: mime's two sessions are the host's, which has none. */
NTSTATUS NTAPI SeQueryServerSiloToken(PVOID token, PVOID *silo)
{
    PTOKEN t = token;
    ExAcquireFastMutex(&SeLock);
    ULONG session = t->SessionId;
    ExReleaseFastMutex(&SeLock);
    if (session > 1)
        return (NTSTATUS)0xC0000455L; /* no such session. */
    *silo = nullptr;
    return STATUS_SUCCESS;
}

/* the token the local security authority keeps with a logon session; mime's sessions keep none. */
NTSTATUS NTAPI SeGetLogonSessionToken(HANDLE handle, KPROCESSOR_MODE mode, PHANDLE session_token)
{
    PTOKEN t;
    NTSTATUS status = SepReferenceTokenByHandle(handle, TOKEN_QUERY, &t, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    ObDereferenceObject(t);
    return STATUS_NO_TOKEN;
}

/* SE_ACCESS_REQUEST and SE_ACCESS_REPLY of the wdk, the access check of file systems in one request. */
typedef struct {
    ULONG Size;
    ULONG Flags;
    PSECURITY_DESCRIPTOR SecurityDescriptor;
} SE_SECURITY_DESCRIPTOR_;

typedef struct {
    ULONG Size;
    SE_SECURITY_DESCRIPTOR_ *SeSecurityDescriptor;
    ACCESS_MASK DesiredAccess;
    ACCESS_MASK PreviouslyGrantedAccess;
    PSID PrincipalSelfSid;
    PGENERIC_MAPPING GenericMapping;
    ULONG ObjectTypeListCount;
    PVOID ObjectTypeList;
} SE_ACCESS_REQUEST_;

typedef struct {
    ULONG Size;
    ULONG ResultListCount;
    PACCESS_MASK GrantedAccess;
    PNTSTATUS AccessStatus;
    PVOID AccessReason;
    PPRIVILEGE_SET *Privileges;
} SE_ACCESS_REPLY_;

/*
 * the descriptor's access check for a request: one result for the object, or the same one for each entry of its
 * type list. a kernel caller is granted what it asks. the reasons of a denial are not told.
 */
BOOLEAN NTAPI SeAccessCheckEx(PSECURITY_SUBJECT_CONTEXT subject, BOOLEAN locked, SE_ACCESS_REQUEST_ *request,
                              SE_ACCESS_REPLY_ *reply, PVOID admin, KPROCESSOR_MODE mode)
{
    if (!reply || reply->Size != sizeof(*reply) || !reply->AccessStatus)
        return FALSE;
    if (!subject || !request || request->Size != sizeof(*request) || !reply->GrantedAccess ||
        (request->SeSecurityDescriptor &&
         (request->SeSecurityDescriptor->Size != sizeof(SE_SECURITY_DESCRIPTOR_) ||
          (request->SeSecurityDescriptor->Flags & ~7u))) ||
        (admin && *(PULONG)admin != 96)) {
        *reply->AccessStatus = STATUS_INVALID_PARAMETER;
        return FALSE;
    }
    ULONG results = reply->ResultListCount ? reply->ResultListCount : 1;
    if (reply->Privileges)
        *reply->Privileges = nullptr;
    if (mode == KernelMode) {
        ACCESS_MASK all = request->DesiredAccess | request->PreviouslyGrantedAccess;
        if ((request->DesiredAccess & MAXIMUM_ALLOWED) && request->GenericMapping)
            all = (all & ~MAXIMUM_ALLOWED) | request->GenericMapping->GenericAll;
        for (ULONG i = 0; i < results; i++) {
            reply->GrantedAccess[i] = all;
            reply->AccessStatus[i] = STATUS_SUCCESS;
        }
        return TRUE;
    }
    if (!request->SeSecurityDescriptor || !request->SeSecurityDescriptor->SecurityDescriptor) {
        *reply->AccessStatus = STATUS_ACCESS_DENIED;
        return FALSE;
    }
    if (reply->ResultListCount != 1 && reply->ResultListCount != request->ObjectTypeListCount) {
        *reply->AccessStatus = STATUS_INVALID_PARAMETER;
        return FALSE;
    }
    ACCESS_MASK granted = 0;
    NTSTATUS status = STATUS_ACCESS_DENIED;
    BOOLEAN ok = SeAccessCheck(request->SeSecurityDescriptor->SecurityDescriptor, subject, locked,
                               request->DesiredAccess, request->PreviouslyGrantedAccess, reply->Privileges,
                               request->GenericMapping, mode, &granted, &status);
    for (ULONG i = 0; i < results; i++) {
        reply->GrantedAccess[i] = granted;
        reply->AccessStatus[i] = status;
    }
    return ok;
}

/* the access check of software restriction policies, which mime does not apply beyond the descriptor's. */
BOOLEAN NTAPI SeSrpAccessCheck(PSECURITY_SUBJECT_CONTEXT subject, BOOLEAN locked, SE_ACCESS_REQUEST_ *request,
                               SE_ACCESS_REPLY_ *reply, PVOID admin, KPROCESSOR_MODE mode)
{
    return SeAccessCheckEx(subject, locked, request, reply, admin, mode);
}

#define SEP_AUDIT_SUBCAT_FILE_SYSTEM 116u
#define SEP_AUDIT_SUBCAT_HARD_LINK 117u
#define SEP_AUDIT_SUBCAT_HANDLE_MANIP 123u
#define SEP_AUDIT_SUBCAT_OTHER_OBJECT 128u
#define SEP_DELETE_ACCESS_ 0x00010000u
#define SEP_FILE_WRITE_ATTRIBUTES_ 0x00000100u
#define SEP_BACKUP_FILE_MASK_ 0x01120089u
#define SEP_RESTORE_FILE_MASK_ 0x011F0116u
#define SYSTEM_PROCESS_TRUST_LABEL_ACE_TYPE_ 0x14u
#define SYSTEM_ACCESS_FILTER_ACE_TYPE_ 0x15u

BOOLEAN SepAuditSubcategoryEnabled(ULONG subcategory, BOOLEAN success,
                                   BOOLEAN failure, PACCESS_TOKEN token);
void SepAuditRecordEvent(ULONG subcategory, ULONG event_id, BOOLEAN success,
                         PVOID object, HANDLE handle, const GUID *transaction,
                         ULONG flags);
void NTAPI SeExamineSacl(PACL sacl, PACL resource_sacl, PACCESS_TOKEN token,
                         ACCESS_MASK desired, BOOLEAN granted, PBOOLEAN audit,
                         PBOOLEAN alarm);

static BOOLEAN sd_sacl_nonempty(PSECURITY_DESCRIPTOR sd, PACL *out_sacl)
{
  *out_sacl = nullptr;
  if (!sd)
    return FALSE;
  USHORT control = ((const USHORT *)sd)[1];
  if (!(control & SE_SACL_PRESENT))
    return FALSE;
  BOOLEAN present = FALSE;
  BOOLEAN defaulted = FALSE;
  PACL sacl = nullptr;
  if (!NT_SUCCESS(
        RtlGetSaclSecurityDescriptor(sd, &present, &sacl, &defaulted)))
    return FALSE;
  if (!present || !sacl || !sacl->AceCount)
    return FALSE;
  *out_sacl = sacl;
  return TRUE;
}

BOOLEAN NTAPI SeAuditingHardLinkEventsWithContext(
  BOOLEAN granted, PSECURITY_DESCRIPTOR sd, PSECURITY_SUBJECT_CONTEXT subject)
{
  PACL sacl = nullptr;
  if (!sd_sacl_nonempty(sd, &sacl))
    return FALSE;

  PACCESS_TOKEN token = subject ? SeQuerySubjectContextToken(subject) : nullptr;
  if (!SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_HARD_LINK, granted, !granted,
                                  token))
    return FALSE;
  if (!token)
    return TRUE;

  BOOLEAN audit = FALSE;
  BOOLEAN alarm = FALSE;
  SeExamineSacl(sacl, nullptr, token, SEP_FILE_WRITE_ATTRIBUTES_, granted,
                &audit, &alarm);
  return audit;
}

BOOLEAN NTAPI SeAuditingFileEventsWithContextEx(
  BOOLEAN granted, PSECURITY_DESCRIPTOR sd, PSECURITY_SUBJECT_CONTEXT subject,
  PBOOLEAN staging)
{
  if (staging)
    *staging = FALSE;
  PACL sacl = nullptr;
  if (!sd_sacl_nonempty(sd, &sacl))
    return FALSE;

  PACCESS_TOKEN token = subject ? SeQuerySubjectContextToken(subject) : nullptr;
  return SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_FILE_SYSTEM, granted,
                                    !granted, token);
}

BOOLEAN NTAPI SeAuditingAnyFileEventsWithContextEx(
  PSECURITY_DESCRIPTOR sd, PSECURITY_SUBJECT_CONTEXT subject, PBOOLEAN staging)
{
  if (staging)
    *staging = FALSE;
  PACL sacl = nullptr;
  if (!sd_sacl_nonempty(sd, &sacl))
    return FALSE;

  PACCESS_TOKEN token = subject ? SeQuerySubjectContextToken(subject) : nullptr;
  return SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_FILE_SYSTEM, TRUE, TRUE,
                                    token);
}

BOOLEAN NTAPI SeAuditingWithTokenForSubcategory(ULONG subcategory,
                                                PACCESS_TOKEN token)
{
  if (subcategory < 100u || subcategory > 159u)
    return FALSE;
  return SepAuditSubcategoryEnabled(subcategory, TRUE, TRUE, token);
}

void NTAPI SeAuditHardLinkCreationWithTransaction(PUNICODE_STRING file,
                                                  PUNICODE_STRING link,
                                                  BOOLEAN success,
                                                  const GUID *transaction)
{
  if (!file || !link)
    return;
  if (!SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_HARD_LINK, success, !success,
                                  nullptr))
    return;
  SepAuditRecordEvent(SEP_AUDIT_SUBCAT_HARD_LINK, 0x1237u, success,
                      file->Buffer, nullptr, transaction, link->Length);
}

void NTAPI SeAuditHardLinkCreation(PUNICODE_STRING file, PUNICODE_STRING link,
                                   BOOLEAN success)
{
  SeAuditHardLinkCreationWithTransaction(file, link, success, nullptr);
}

void NTAPI SeDeleteObjectAuditAlarmWithTransaction(PVOID object, HANDLE handle,
                                                   const GUID *transaction)
{
  if (!object && !handle)
    return;
  if (!SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_HANDLE_MANIP, TRUE, FALSE,
                                  nullptr))
    return;

  SECURITY_SUBJECT_CONTEXT subject = {};
  SeCaptureSubjectContext(&subject);
  PACCESS_TOKEN token = SeQuerySubjectContextToken(&subject);
  if (SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_HANDLE_MANIP, TRUE, FALSE,
                                 token)) {
    SepAuditRecordEvent(SEP_AUDIT_SUBCAT_HANDLE_MANIP, 0x1234u, TRUE, object,
                        handle, transaction, 0);
  }
  SeReleaseSubjectContext(&subject);
}

void NTAPI SeDeleteObjectAuditAlarm(PVOID object, HANDLE handle)
{
  SeDeleteObjectAuditAlarmWithTransaction(object, handle, nullptr);
}

void NTAPI SeAuditTransactionStateChange(const GUID *transaction,
                                         const GUID *resource_manager,
                                         ULONG state)
{
  if (!transaction)
    return;
  if (!SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_OTHER_OBJECT, TRUE, FALSE,
                                  nullptr))
    return;
  SepAuditRecordEvent(SEP_AUDIT_SUBCAT_OTHER_OBJECT, 0x137Fu, TRUE,
                      (PVOID)resource_manager, nullptr, transaction, state);
}

static void open_object_audit_alarm(PUNICODE_STRING type, PVOID object,
                                    PUNICODE_STRING name,
                                    PSECURITY_DESCRIPTOR sd,
                                    PACCESS_STATE state, BOOLEAN created,
                                    BOOLEAN granted, KPROCESSOR_MODE mode,
                                    const GUID *transaction,
                                    PBOOLEAN generate_on_close,
                                    BOOLEAN for_delete)
{
  (void)type;
  (void)name;
  (void)created;
  if (generate_on_close)
    *generate_on_close = FALSE;
  if (mode == KernelMode || !state)
    return;

  PACCESS_TOKEN token =
    SeQuerySubjectContextToken(&state->SubjectSecurityContext);
  if (!SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_HANDLE_MANIP, granted,
                                  !granted, token))
    return;

  PACL sacl = nullptr;
  if (!sd_sacl_nonempty(sd, &sacl) || !token)
    return;

  ACCESS_MASK mask = state->OriginalDesiredAccess;
  if (for_delete)
    mask |= SEP_DELETE_ACCESS_;

  BOOLEAN audit = FALSE;
  BOOLEAN alarm = FALSE;
  SeExamineSacl(sacl, nullptr, token, mask, granted, &audit, &alarm);
  if (!audit)
    return;

  SepAuditRecordEvent(SEP_AUDIT_SUBCAT_HANDLE_MANIP,
                      for_delete ? 0x1233u : 0x1230u, granted, object, nullptr,
                      transaction, mask);
  if (granted && generate_on_close) {
    *generate_on_close = TRUE;
    state->GenerateOnClose = TRUE;
  }
}

void NTAPI SeOpenObjectForDeleteAuditAlarmWithTransaction(
  PUNICODE_STRING type, PVOID object, PUNICODE_STRING name,
  PSECURITY_DESCRIPTOR sd, PACCESS_STATE state, BOOLEAN created,
  BOOLEAN granted, KPROCESSOR_MODE mode, const GUID *transaction,
  PBOOLEAN generate_on_close)
{
  open_object_audit_alarm(type, object, name, sd, state, created, granted, mode,
                          transaction, generate_on_close, TRUE);
}

void NTAPI SeOpenObjectForDeleteAuditAlarm(
  PUNICODE_STRING type, PVOID object, PUNICODE_STRING name,
  PSECURITY_DESCRIPTOR sd, PACCESS_STATE state, BOOLEAN created,
  BOOLEAN granted, KPROCESSOR_MODE mode, PBOOLEAN generate_on_close)
{
  if (mode == KernelMode) {
    if (generate_on_close)
      *generate_on_close = FALSE;
    return;
  }
  SeOpenObjectForDeleteAuditAlarmWithTransaction(
    type, object, name, sd, state, created, granted, mode, nullptr,
    generate_on_close);
}

void NTAPI SeOpenObjectAuditAlarmWithTransaction(
  PUNICODE_STRING type, PVOID object, PUNICODE_STRING name,
  PSECURITY_DESCRIPTOR sd, PACCESS_STATE state, BOOLEAN created,
  BOOLEAN granted, KPROCESSOR_MODE mode, const GUID *transaction,
  PBOOLEAN generate_on_close)
{
  open_object_audit_alarm(type, object, name, sd, state, created, granted, mode,
                          transaction, generate_on_close, FALSE);
}

void NTAPI SeAdjustAccessStateForAccessConstraints(PVOID object_type,
                                                   PSECURITY_DESCRIPTOR sd,
                                                   PACCESS_STATE state)
{
  (void)object_type;
  if (!state || !sd)
    return;

  ULONG flags = state->Flags;
  if (!(flags & (TOKEN_HAS_BACKUP_PRIVILEGE | TOKEN_HAS_RESTORE_PRIVILEGE)))
    return;

  PACL sacl = nullptr;
  if (!sd_sacl_nonempty(sd, &sacl))
    return;

  ACCESS_MASK trust_mask = ~(ACCESS_MASK)0;
  const UCHAR *ace = (const UCHAR *)(sacl + 1);
  for (ULONG i = 0; i < sacl->AceCount; i++) {
    USHORT ace_size = *(const USHORT *)(ace + 2);
    if (ace_size < 8)
      break;
    UCHAR ace_type = ace[0];
    UCHAR ace_flags = ace[1];
    if (!(ace_flags & INHERIT_ONLY_ACE) &&
        (ace_type == SYSTEM_PROCESS_TRUST_LABEL_ACE_TYPE_ ||
         ace_type == SYSTEM_ACCESS_FILTER_ACE_TYPE_)) {
      trust_mask &= *(const ULONG *)(ace + 4);
    }
    ace += ace_size;
  }

  if (trust_mask == ~(ACCESS_MASK)0)
    return;

  ACCESS_MASK disallowed = ~trust_mask;
  ACCESS_MASK strip = 0;
  if (flags & TOKEN_HAS_BACKUP_PRIVILEGE)
    strip |= SEP_BACKUP_FILE_MASK_ & disallowed;
  if (flags & TOKEN_HAS_RESTORE_PRIVILEGE)
    strip |= SEP_RESTORE_FILE_MASK_ & disallowed;

  ACCESS_MASK removed = state->PreviouslyGrantedAccess & strip;
  if (removed) {
    state->PreviouslyGrantedAccess &= ~removed;
    state->RemainingDesiredAccess |= removed & state->OriginalDesiredAccess;
  }
}

BOOLEAN NTAPI SeShouldCheckForAccessRightsFromParent(PVOID object_type, PSECURITY_DESCRIPTOR sd, PACCESS_STATE state)
{
    return TRUE;
}

/* a child's lists inherit automatically when it has none of its own and the parent's were inherited so. */
ULONG NTAPI SeComputeAutoInheritByObjectType(PVOID object_type, PSECURITY_DESCRIPTOR sd, PSECURITY_DESCRIPTOR parent)
{
    ULONG flags = 0;
    if (!parent)
        return 0;
    USHORT control = ((PUSHORT)parent)[1], own = sd ? ((PUSHORT)sd)[1] : 0;
    if (!(own & SE_DACL_PRESENT) && (control & SE_DACL_AUTO_INHERITED))
        flags |= 1; /* SEF_DACL_AUTO_INHERIT. */
    if (!(own & SE_SACL_PRESENT) && (control & SE_SACL_AUTO_INHERITED))
        flags |= 2; /* SEF_SACL_AUTO_INHERIT. */
    return flags;
}

/*
 * the security attributes of the token an access information stands for. mime's access information carries none, so
 * all of them are an empty list and any named one is not found.
 */
NTSTATUS NTAPI SeQuerySecurityAttributesTokenAccessInformation(PVOID info, PUNICODE_STRING names, ULONG count,
                                                               PVOID buffer, ULONG length, PULONG returned)
{
    if (!length != !buffer)
        return STATUS_INVALID_PARAMETER;
    if (returned)
        *returned = 0;
    if (count)
        return STATUS_NOT_FOUND;
    if (returned)
        *returned = 16;
    if (length < 16)
        return STATUS_BUFFER_TOO_SMALL;
    memset(buffer, 0, length);
    *(PUSHORT)buffer = 1;
    return STATUS_SUCCESS;
}

/* whether the token holds the sid, its user or an enabled or deny only group. */
static BOOLEAN token_holds(PTOKEN t, const UCHAR *sid)
{
    for (ULONG i = 0; i < t->GroupCount; i++) {
        ULONG a = t->Groups[i].Attributes;
        if ((i == 0 || (a & (SE_GROUP_ENABLED | SE_GROUP_USE_FOR_DENY_ONLY))) && SepSidEqual(t->Groups[i].Sid, sid))
            return TRUE;
    }
    return FALSE;
}

/*
 * whether the audit aces of a sacl ask for an audit of the access: an ace of a sid the token holds whose mask meets
 * the desired access, flagged for success or failure as the access went. the anonymous logon audits as everyone.
 * MAXIMUM_ALLOWED audits on any mask.
 */
void NTAPI SeExamineSacl(PACL sacl, PACL resource_sacl, PACCESS_TOKEN token, ACCESS_MASK desired, BOOLEAN granted,
                         PBOOLEAN audit, PBOOLEAN alarm)
{
    static const UCHAR anonymous[12] = {1, 1, 0, 0, 0, 0, 0, 5, 7, 0, 0, 0};
    static const UCHAR world[12] = {1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0};
    *audit = FALSE;
    *alarm = FALSE;
    if (!sacl || !sacl->AceCount)
        return;
    PTOKEN t = token;
    BOOLEAN is_anonymous = t->GroupCount && SepSidEqual(t->Groups[0].Sid, anonymous);
    UCHAR any = desired & MAXIMUM_ALLOWED ? (granted ? SUCCESSFUL_ACCESS_ACE_FLAG : FAILED_ACCESS_ACE_FLAG) : 0;
    const UCHAR *ace = (const UCHAR *)(sacl + 1);
    for (ULONG i = 0; i < sacl->AceCount && !*audit; i++, ace += *(const USHORT *)(ace + 2)) {
        UCHAR type = ace[0], flags = ace[1];
        if (type != SYSTEM_AUDIT_ACE_TYPE || (flags & INHERIT_ONLY_ACE))
            continue;
        const UCHAR *sid = ace + 8;
        if (!token_holds(t, sid) && !(is_anonymous && SepSidEqual(sid, world)))
            continue;
        ACCESS_MASK mask = *(const ULONG *)(ace + 4);
        if (!(mask & desired)) {
            if (flags & any)
                *audit = TRUE;
            continue;
        }
        if (((flags & SUCCESSFUL_ACCESS_ACE_FLAG) && granted) || ((flags & FAILED_ACCESS_ACE_FLAG) && !granted))
            *audit = TRUE;
    }
}

NTSTATUS SepSetSecurityAttributesToken(PTOKEN token, KPROCESSOR_MODE mode,
                                       BOOLEAN singleton, PVOID info,
                                       ULONG length, PBOOLEAN set_singleton);

NTSTATUS NTAPI SeSetSecurityAttributesTokenEx(
  HANDLE token, KPROCESSOR_MODE mode, PVOID reserved, BOOLEAN singleton,
  PVOID information, ULONG length, PBOOLEAN set_singleton)
{
  if (set_singleton)
    *set_singleton = FALSE;
  if (reserved || !information)
    return STATUS_INVALID_PARAMETER;
  if (length < sizeof(PVOID) * 2)
    return STATUS_INFO_LENGTH_MISMATCH;
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  PTOKEN t = nullptr;
  ACCESS_MASK granted = 0;
  NTSTATUS status =
    ObReferenceHandle(token, SeTokenObjectType, mode, (PVOID *)&t, &granted);
  if (!NT_SUCCESS(status))
    return status;
  if (mode == UserMode && !(granted & TOKEN_ADJUST_DEFAULT)) {
    ObDereferenceObject(t);
    return STATUS_ACCESS_DENIED;
  }

  status = SepSetSecurityAttributesToken(t, mode, singleton, information,
                                         length, set_singleton);
  ObDereferenceObject(t);
  return status;
}

NTSTATUS NTAPI SeSetSecurityAttributesToken(HANDLE token, KPROCESSOR_MODE mode,
                                            PVOID information, ULONG length)
{
  return SeSetSecurityAttributesTokenEx(token, mode, nullptr, FALSE,
                                        information, length, nullptr);
}

static UCHAR g_se_il_signing_policy[64];
PVOID SeILSigningPolicyPtr = g_se_il_signing_policy;

void NTAPI SeAdjustAccessStateForTrustLabel(PVOID object_type,
                                            PSECURITY_DESCRIPTOR sd,
                                            PACCESS_STATE state)
{
  (void)object_type;
  if (!state || !sd)
    return;

  ULONG flags = state->Flags;
  if (!(flags & (TOKEN_HAS_BACKUP_PRIVILEGE | TOKEN_HAS_RESTORE_PRIVILEGE)))
    return;

  PACL sacl = nullptr;
  if (!sd_sacl_nonempty(sd, &sacl))
    return;

  ACCESS_MASK trust_mask = ~(ACCESS_MASK)0;
  const UCHAR *ace = (const UCHAR *)(sacl + 1);
  for (ULONG i = 0; i < sacl->AceCount; i++) {
    USHORT ace_size = *(const USHORT *)(ace + 2);
    if (ace_size < 8)
      break;
    UCHAR ace_type = ace[0];
    UCHAR ace_flags = ace[1];
    if (!(ace_flags & INHERIT_ONLY_ACE) &&
        ace_type == SYSTEM_PROCESS_TRUST_LABEL_ACE_TYPE_) {
      trust_mask &= *(const ULONG *)(ace + 4);
    }
    ace += ace_size;
  }

  if (trust_mask == ~(ACCESS_MASK)0)
    return;

  ACCESS_MASK disallowed = ~trust_mask;
  ACCESS_MASK strip = 0;
  if (flags & TOKEN_HAS_BACKUP_PRIVILEGE)
    strip |= SEP_BACKUP_FILE_MASK_ & disallowed;
  if (flags & TOKEN_HAS_RESTORE_PRIVILEGE)
    strip |= SEP_RESTORE_FILE_MASK_ & disallowed;

  ACCESS_MASK removed = state->PreviouslyGrantedAccess & strip;
  if (removed) {
    state->PreviouslyGrantedAccess &= ~removed;
    state->RemainingDesiredAccess |= removed & state->OriginalDesiredAccess;
  }
}

BOOLEAN NTAPI SeAuditingAnyFileEventsWithContext(
  PSECURITY_DESCRIPTOR sd, PSECURITY_SUBJECT_CONTEXT subject)
{
  return SeAuditingAnyFileEventsWithContextEx(sd, subject, nullptr);
}

BOOLEAN NTAPI SeAuditingFileEvents(BOOLEAN access_granted,
                                   PSECURITY_DESCRIPTOR sd)
{
  PACL sacl = nullptr;
  if (!sd_sacl_nonempty(sd, &sacl))
    return FALSE;

  return SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_FILE_SYSTEM,
                                    access_granted, !access_granted, nullptr);
}

BOOLEAN NTAPI SeAuditingFileEventsWithContext(
  BOOLEAN access_granted, PSECURITY_DESCRIPTOR sd,
  PSECURITY_SUBJECT_CONTEXT subject)
{
  return SeAuditingFileEventsWithContextEx(access_granted, sd, subject,
                                           nullptr);
}

BOOLEAN NTAPI SeAuditingFileOrGlobalEvents(
  BOOLEAN access_granted, PSECURITY_DESCRIPTOR sd,
  PSECURITY_SUBJECT_CONTEXT subject)
{
  if (SeAuditingFileEventsWithContextEx(access_granted, sd, subject, nullptr))
    return TRUE;

  PACCESS_TOKEN token = subject ? SeQuerySubjectContextToken(subject) : nullptr;
  return SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_HANDLE_MANIP,
                                    access_granted, !access_granted, token);
}

BOOLEAN NTAPI SeAuditingHardLinkEvents(BOOLEAN access_granted,
                                       PSECURITY_DESCRIPTOR sd)
{
  PACL sacl = nullptr;
  if (!sd_sacl_nonempty(sd, &sacl))
    return FALSE;

  return SepAuditSubcategoryEnabled(SEP_AUDIT_SUBCAT_HARD_LINK, access_granted,
                                    !access_granted, nullptr);
}

void NTAPI SeSetAccessStateGenericMapping(PACCESS_STATE state,
                                          PGENERIC_MAPPING mapping)
{
  if (!state || !state->AuxData || !mapping)
    return;

  ((PAUX_ACCESS_DATA)state->AuxData)->GenericMapping = *mapping;
}

#define STATUS_SECUREBOOT_POLICY_NOT_FOUND_ ((NTSTATUS)0xC0EB0006L)
#define STATUS_SECUREBOOT_POLICY_NOT_SIGNED_ ((NTSTATUS)0x80430006L)

typedef struct _SEP_SB_MANIFEST {
  ULONG Version;
  ULONG HashCount;
  UCHAR (*Hashes)[32];
} SEP_SB_MANIFEST;

typedef struct _SEP_SB_POLICY_VALUE {
  GUID Publisher;
  UNICODE_STRING Name;
  ULONG Type;
  ULONG Length;
  PVOID Data;
} SEP_SB_POLICY_VALUE;

typedef struct _SEP_SB_POLICY {
  ULONG Count;
  SEP_SB_POLICY_VALUE *Values;
} SEP_SB_POLICY;

static SEP_SB_MANIFEST *volatile g_sb_manifest;
static SEP_SB_POLICY *volatile g_sb_policy;

NTSTATUS NTAPI SeQuerySecureBootPlatformManifest(PVOID hash_buf, ULONG hash_len)
{
  SEP_SB_MANIFEST *manifest =
    __atomic_load_n(&g_sb_manifest, __ATOMIC_ACQUIRE);
  if (!manifest)
    return STATUS_SECUREBOOT_POLICY_NOT_FOUND_;

  if (!hash_buf)
    return STATUS_NOT_FOUND;

  if (hash_len != 32u)
    return STATUS_INVALID_PARAMETER;

  for (ULONG i = 0; i < manifest->HashCount; i++) {
    if (memcmp(manifest->Hashes[i], hash_buf, 32u) == 0)
      return STATUS_SUCCESS;
  }

  return STATUS_NOT_FOUND;
}

NTSTATUS NTAPI SeQuerySecureBootPolicyValue(const GUID *publisher,
                                            PCUNICODE_STRING name,
                                            ULONG value_type, PVOID buffer,
                                            ULONG buffer_len,
                                            PULONG return_len)
{
  if (return_len)
    *return_len = 0;

  SEP_SB_POLICY *policy = __atomic_load_n(&g_sb_policy, __ATOMIC_ACQUIRE);
  if (!policy)
    return STATUS_SECUREBOOT_POLICY_NOT_SIGNED_;

  if (!name || !name->Buffer || !return_len)
    return STATUS_INVALID_PARAMETER;

  for (ULONG i = 0; i < policy->Count; i++) {
    const SEP_SB_POLICY_VALUE *v = &policy->Values[i];
    if (publisher && memcmp(&v->Publisher, publisher, sizeof(GUID)) != 0)
      continue;
    if (!RtlEqualUnicodeString(&v->Name, name, TRUE))
      continue;
    if (v->Type != value_type)
      return STATUS_OBJECT_NAME_NOT_FOUND;

    *return_len = v->Length;
    if (!buffer)
      return STATUS_SUCCESS;
    if (buffer_len < v->Length)
      return STATUS_BUFFER_TOO_SMALL;

    memcpy(buffer, v->Data, v->Length);
    return STATUS_SUCCESS;
  }

  return STATUS_OBJECT_NAME_NOT_FOUND;
}

#define SEP_AC_DBG_MAGIC KI_TAG('S', 'e', 'D', 'c')
#define SEP_AC_DBG_TAG KI_TAG('S', 'e', 'D', 'g')

typedef struct _SEP_ACCESS_CHECK_DEBUG_CONTEXT {
  ULONG Magic;
  LIST_ENTRY Links;
  HANDLE ProcessId;
  HANDLE ThreadId;
  ULONG64 Timestamp;
  PVOID Parameters;
} SEP_ACCESS_CHECK_DEBUG_CONTEXT;

static EX_PUSH_LOCK g_ac_dbg_lock;
static LIST_ENTRY g_ac_dbg_list = {&g_ac_dbg_list, &g_ac_dbg_list};

NTSTATUS NTAPI SeCreateAndRegisterAccessCheckDebugContext(PVOID params,
                                                          PVOID *context_out)
{
  if (!context_out)
    return STATUS_INVALID_PARAMETER;

  *context_out = nullptr;
  SEP_ACCESS_CHECK_DEBUG_CONTEXT *ctx =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), SEP_AC_DBG_TAG);
  if (!ctx)
    return STATUS_INSUFFICIENT_RESOURCES;

  PEPROCESS proc = PsCurrentProcess();
  PETHREAD thr = PsCurrentThread();
  ctx->Magic = SEP_AC_DBG_MAGIC;
  ctx->ProcessId = proc ? proc->UniqueProcessId : nullptr;
  ctx->ThreadId = thr ? thr->Cid.UniqueThread : nullptr;
  ctx->Timestamp = KeQueryInterruptTime();
  ctx->Parameters = params;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ac_dbg_lock);
  InsertTailList(&g_ac_dbg_list, &ctx->Links);
  ExfReleasePushLockExclusive(&g_ac_dbg_lock);
  KeLeaveCriticalRegion();

  *context_out = ctx;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SeUnRegisterAndFreeAccessCheckDebugContext(PVOID context)
{
  SEP_ACCESS_CHECK_DEBUG_CONTEXT *ctx = context;
  if (!ctx || ctx->Magic != SEP_AC_DBG_MAGIC)
    return STATUS_INVALID_PARAMETER;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ac_dbg_lock);
  RemoveEntryList(&ctx->Links);
  ctx->Magic = 0;
  ExfReleasePushLockExclusive(&g_ac_dbg_lock);
  KeLeaveCriticalRegion();

  ExFreePoolWithTag(ctx, SEP_AC_DBG_TAG);
  return STATUS_SUCCESS;
}
