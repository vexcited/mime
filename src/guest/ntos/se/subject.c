#include "se.h"
#include <mime/ntse.h>

/*
 * the subject of an access check for drivers: the thread's impersonation token, if any, and its process's primary
 * token, both referenced while the context lives. mime changes tokens under SeLock, so each check sees one state and
 * locking a context has nothing more to hold.
 */
#define STATUS_BAD_IMPERSONATION_LEVEL_ ((NTSTATUS)0xC00000A5L)
#define MAXIMUM_ALLOWED_ 0x02000000u
#define ACCESS_SYSTEM_SECURITY_ 0x01000000u
#define GENERIC_BITS_ 0xF0000000u
#define SE_TAG KI_TAG('S', 'e', 'S', 'c')

void SepTokenGrant(PTOKEN token, const void *sd, const ULONG *mapping, ACCESS_MASK *by_list, ACCESS_MASK *granted,
                   BOOLEAN *security, BOOLEAN *ownership);

void NTAPI SeCaptureSubjectContextEx(PETHREAD thread, PEPROCESS process, PSECURITY_SUBJECT_CONTEXT subject)
{
    subject->ProcessAuditId = process;
    subject->ClientToken = nullptr;
    subject->ImpersonationLevel = 0;
    ExAcquireFastMutex(&SeLock);
    if (thread && thread->ImpersonationToken) {
        subject->ClientToken = thread->ImpersonationToken;
        subject->ImpersonationLevel = thread->ImpersonationLevel;
        ObReferenceObject(subject->ClientToken);
    }
    ExReleaseFastMutex(&SeLock);
    subject->PrimaryToken = process ? SepReferencePrimaryToken(process) : nullptr;
}

void NTAPI SeCaptureSubjectContext(PSECURITY_SUBJECT_CONTEXT subject)
{
    SeCaptureSubjectContextEx(PsCurrentThread(), PsCurrentProcess(), subject);
}

void NTAPI SeReleaseSubjectContext(PSECURITY_SUBJECT_CONTEXT subject)
{
    if (subject->ClientToken)
        ObDereferenceObject(subject->ClientToken);
    if (subject->PrimaryToken)
        ObDereferenceObject(subject->PrimaryToken);
    subject->ClientToken = subject->PrimaryToken = nullptr;
}

#define SEP_TOKEN_LOCK_STRIPES 8u

static PERESOURCE g_token_locks;
static ERESOURCE g_fallback_token_lock;
static volatile LONG g_fallback_lock_ready;

static PERESOURCE token_lock_for(PACCESS_TOKEN token)
{
  PERESOURCE locks = __atomic_load_n(&g_token_locks, __ATOMIC_ACQUIRE);
  if (!locks) {
    PERESOURCE fresh = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, SEP_TOKEN_LOCK_STRIPES * sizeof(ERESOURCE), SE_TAG);
    if (fresh) {
      for (ULONG i = 0; i < SEP_TOKEN_LOCK_STRIPES; i++)
        ExInitializeResourceLite(&fresh[i]);
      PERESOURCE expected = nullptr;
      if (__atomic_compare_exchange_n(&g_token_locks, &expected, fresh, FALSE,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        locks = fresh;
      }
      else {
        ExFreePoolWithTag(fresh, SE_TAG);
        locks = expected;
      }
    }
  }

  if (!locks) {
    LONG expected = 0;
    if (__atomic_compare_exchange_n(&g_fallback_lock_ready, &expected, 1, FALSE,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      ExInitializeResourceLite(&g_fallback_token_lock);
      __atomic_store_n(&g_fallback_lock_ready, 2, __ATOMIC_RELEASE);
    }
    while (__atomic_load_n(&g_fallback_lock_ready, __ATOMIC_ACQUIRE) != 2) {
    }
    return &g_fallback_token_lock;
  }

  ULONG idx = (ULONG)(((ULONG_PTR)token >> 6) ^ ((ULONG_PTR)token >> 12)) &
              (SEP_TOKEN_LOCK_STRIPES - 1u);
  return &locks[idx];
}

void NTAPI SeLockSubjectContext(PSECURITY_SUBJECT_CONTEXT subject)
{
  if (!subject)
    return;

  if (subject->PrimaryToken) {
    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(token_lock_for(subject->PrimaryToken), TRUE);
  }
  if (subject->ClientToken) {
    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(token_lock_for(subject->ClientToken), TRUE);
  }
}

void NTAPI SeUnlockSubjectContext(PSECURITY_SUBJECT_CONTEXT subject)
{
  if (!subject)
    return;

  if (subject->ClientToken) {
    ExReleaseResourceLite(token_lock_for(subject->ClientToken));
    KeLeaveCriticalRegion();
  }
  if (subject->PrimaryToken) {
    ExReleaseResourceLite(token_lock_for(subject->PrimaryToken));
    KeLeaveCriticalRegion();
  }
}

static ACCESS_MASK map_generic(ACCESS_MASK mask, const ULONG *m)
{
    if (mask & 0x80000000u)
        mask |= m[0];
    if (mask & 0x40000000u)
        mask |= m[1];
    if (mask & 0x20000000u)
        mask |= m[2];
    if (mask & 0x10000000u)
        mask |= m[3];
    return mask & ~GENERIC_BITS_;
}

/* SeAccessCheckWithHint: kernel callers get what they ask, others what the token's grant of the descriptor allows. */
BOOLEAN NTAPI SeAccessCheck(PSECURITY_DESCRIPTOR descriptor, PSECURITY_SUBJECT_CONTEXT subject, BOOLEAN locked,
                            ACCESS_MASK desired, ACCESS_MASK previous, PPRIVILEGE_SET *privileges,
                            PGENERIC_MAPPING mapping_pointer, KPROCESSOR_MODE mode, PACCESS_MASK granted,
                            PNTSTATUS status)
{
    const ULONG *mapping = (const ULONG *)mapping_pointer;
    *granted = 0;
    *status = STATUS_ACCESS_DENIED;
    if (privileges)
        *privileges = nullptr;
    if (mode == KernelMode) {
        if (desired & MAXIMUM_ALLOWED_)
            desired = mapping[3] | (desired & ~MAXIMUM_ALLOWED_);
        *granted = previous | desired;
        *status = STATUS_SUCCESS;
        return TRUE;
    }
    if (!descriptor)
        return FALSE;
    if (subject->ClientToken && subject->ImpersonationLevel < SecurityImpersonation) {
        *status = STATUS_BAD_IMPERSONATION_LEVEL_;
        return FALSE;
    }
    if (!desired) {
        if (!previous)
            return FALSE;
        *granted = previous;
        *status = STATUS_SUCCESS;
        return TRUE;
    }
    SD_BLOB *sd;
    NTSTATUS captured = SeSdCapture(descriptor, KernelMode, &sd);
    if (!NT_SUCCESS(captured)) {
        *status = captured;
        return FALSE;
    }
    PTOKEN token = subject->ClientToken ? subject->ClientToken : subject->PrimaryToken;
    BOOLEAN maximum = (desired & MAXIMUM_ALLOWED_) != 0;
    ACCESS_MASK want = map_generic(desired & ~MAXIMUM_ALLOWED_, mapping) & ~previous;
    ACCESS_MASK by_list, have;
    BOOLEAN security, ownership;
    if (!locked)
      SeLockSubjectContext(subject);
    ExAcquireFastMutex(&SeLock);
    SepTokenGrant(token, sd->Data, mapping, &by_list, &have, &security, &ownership);
    ExReleaseFastMutex(&SeLock);
    if (!locked)
      SeUnlockSubjectContext(subject);
    SeSdDereference(sd);
    if ((want & ACCESS_SYSTEM_SECURITY_) && !security) {
        *status = STATUS_PRIVILEGE_NOT_HELD;
        return FALSE;
    }
    if (want & ~have)
        return FALSE;
    ACCESS_MASK result = previous | (maximum ? have : want);
    if (!result)
        return FALSE;
    *granted = result;
    *status = STATUS_SUCCESS;
    return TRUE;
}

static ULONG64 enabled_privileges(PSECURITY_SUBJECT_CONTEXT subject)
{
    PTOKEN t = subject->ClientToken ? subject->ClientToken : subject->PrimaryToken;
    if (!t)
        return 0;
    ExAcquireFastMutex(&SeLock);
    ULONG64 enabled = t->Present & t->Enabled;
    ExReleaseFastMutex(&SeLock);
    return enabled;
}

/* each privilege the token has enabled is marked used; all of them or one of them, as the set's control asks. */
BOOLEAN NTAPI SePrivilegeCheck(PPRIVILEGE_SET required, PSECURITY_SUBJECT_CONTEXT subject, KPROCESSOR_MODE mode)
{
    if (mode == KernelMode)
        return TRUE;
    if (subject->ClientToken && subject->ImpersonationLevel < SecurityIdentification)
        return FALSE;
    ULONG64 enabled = enabled_privileges(subject);
    ULONG held = 0;
    for (ULONG i = 0; i < required->PrivilegeCount; i++) {
        LUID luid = required->Privilege[i].Luid;
        if (!luid.HighPart && luid.LowPart < 64 && ((enabled >> luid.LowPart) & 1)) {
            required->Privilege[i].Attributes |= SE_PRIVILEGE_USED_FOR_ACCESS;
            held++;
        }
    }
    return required->Control & PRIVILEGE_SET_ALL_NECESSARY ? held == required->PrivilegeCount : held != 0;
}

BOOLEAN NTAPI SeSinglePrivilegeCheck(LUID privilege, KPROCESSOR_MODE mode)
{
    if (privilege.HighPart || privilege.LowPart >= 64)
        return mode == KernelMode;
    return SepSinglePrivilegeCheck(privilege.LowPart, mode);
}

void NTAPI SeFreePrivileges(PPRIVILEGE_SET privileges)
{
    ExFreePool(privileges);
}

NTSTATUS NTAPI SeCreateAccessStateEx(PETHREAD thread, PEPROCESS process, PACCESS_STATE state, PAUX_ACCESS_DATA aux,
                                     ACCESS_MASK desired, PGENERIC_MAPPING mapping)
{
    memset(state, 0, sizeof(*state));
    memset(aux, 0, sizeof(*aux));
    if (mapping) {
        aux->GenericMapping = *mapping;
        desired = map_generic(desired, (const ULONG *)mapping);
    }
    state->AuxData = aux;
    state->RemainingDesiredAccess = state->OriginalDesiredAccess = desired;
    state->OperationID.LowPart = (ULONG)SepAllocateLuid();
    state->Privileges.InitialPrivilegeSet.Control = 0;
    aux->PrivilegesUsed = &state->Privileges.PrivilegeSet;
    SeCaptureSubjectContextEx(thread, process, &state->SubjectSecurityContext);
    ULONG64 enabled = enabled_privileges(&state->SubjectSecurityContext);
    if ((enabled >> SE_CHANGE_NOTIFY_PRIVILEGE) & 1)
        state->Flags |= TOKEN_HAS_TRAVERSE_PRIVILEGE;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI SeCreateAccessState(PACCESS_STATE state, PAUX_ACCESS_DATA aux, ACCESS_MASK desired,
                                   PGENERIC_MAPPING mapping)
{
    return SeCreateAccessStateEx(PsCurrentThread(), PsCurrentProcess(), state, aux, desired, mapping);
}

void NTAPI SeDeleteAccessState(PACCESS_STATE state)
{
    PAUX_ACCESS_DATA aux = state->AuxData;
    if (state->PrivilegesAllocated && aux && aux->PrivilegesUsed)
        ExFreePool(aux->PrivilegesUsed);
    if (state->ObjectName.Buffer)
        ExFreePool(state->ObjectName.Buffer);
    if (state->ObjectTypeName.Buffer)
        ExFreePool(state->ObjectTypeName.Buffer);
    SeReleaseSubjectContext(&state->SubjectSecurityContext);
}

/* the set grows past the three it starts with into pool, which the state frees when it goes. */
NTSTATUS NTAPI SeAppendPrivileges(PACCESS_STATE state, PPRIVILEGE_SET privileges)
{
    PAUX_ACCESS_DATA aux = state->AuxData;
    PPRIVILEGE_SET current = aux->PrivilegesUsed;
    ULONG count = current->PrivilegeCount + privileges->PrivilegeCount;
    if (count > INITIAL_PRIVILEGE_COUNT) {
        PPRIVILEGE_SET grown = ExAllocatePool2(POOL_FLAG_PAGED, 8 + count * sizeof(LUID_AND_ATTRIBUTES), SE_TAG);
        if (!grown)
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(grown, current, 8 + current->PrivilegeCount * sizeof(LUID_AND_ATTRIBUTES));
        if (state->PrivilegesAllocated)
            ExFreePool(current);
        aux->PrivilegesUsed = current = grown;
        state->PrivilegesAllocated = TRUE;
    }
    memcpy(&current->Privilege[current->PrivilegeCount], privileges->Privilege,
           privileges->PrivilegeCount * sizeof(LUID_AND_ATTRIBUTES));
    current->PrivilegeCount = count;
    return STATUS_SUCCESS;
}
