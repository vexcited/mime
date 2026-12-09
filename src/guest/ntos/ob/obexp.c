#include "../ntos.h"

/* the leading fields of ACCESS_STATE as the wdk lays it out, those an access check reads and writes. */
typedef struct OB_ACCESS_STATE {
    LUID OperationID;
    BOOLEAN SecurityEvaluated;
    BOOLEAN GenerateAudit;
    BOOLEAN GenerateOnClose;
    BOOLEAN PrivilegesAllocated;
    ULONG Flags;
    ACCESS_MASK RemainingDesiredAccess;
    ACCESS_MASK PreviouslyGrantedAccess;
    ACCESS_MASK OriginalDesiredAccess;
} OB_ACCESS_STATE;

/* ObDuplicateHandle with the previous mode the caller names, which decides the checks of the rights it adds. */
NTSTATUS NTAPI ObDuplicateObject(PEPROCESS source_process, HANDLE source, PEPROCESS target_process, PHANDLE target,
                                 ACCESS_MASK access, ULONG attributes, ULONG options, KPROCESSOR_MODE previous_mode)
{
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE saved = thread->PreviousMode;
    thread->PreviousMode = previous_mode;
    NTSTATUS status = ObDuplicateHandle(source_process, source, target_process, target, access, attributes, options);
    thread->PreviousMode = saved;
    return status;
}

/* no handle is opened with an audit on close, see ObpCreateHandle: the answer is whether the handle is valid. */
NTSTATUS NTAPI ObQueryObjectAuditingByHandle(HANDLE handle, PBOOLEAN generate_on_close)
{
    PVOID object;
    NTSTATUS status = ObReferenceHandle(handle, nullptr, KeGetPreviousMode(), &object, nullptr);
    if (!NT_SUCCESS(status))
        return STATUS_INVALID_HANDLE;
    ObDereferenceObject(object);
    *generate_on_close = FALSE;
    return STATUS_SUCCESS;
}

/*
 * the rights still wanted checked against the object's descriptor: those granted move from remaining to granted.
 * a kernel mode check grants them all, as SeAccessCheck does.
 */
BOOLEAN NTAPI ObCheckObjectAccess(PVOID object, PVOID access_state, BOOLEAN type_locked, KPROCESSOR_MODE mode,
                                  PNTSTATUS access_status)
{
    OB_ACCESS_STATE *state = access_state;
    ACCESS_MASK desired = state->RemainingDesiredAccess;
    ACCESS_MASK granted = desired;
    NTSTATUS status = STATUS_SUCCESS;
    if (mode != KernelMode)
        status = ObCheckOpenAccessEx(object, desired, mode, 0, &granted);
    *access_status = status;
    if (!NT_SUCCESS(status))
        return FALSE;
    state->PreviouslyGrantedAccess |= granted;
    state->RemainingDesiredAccess &= ~(granted | MAXIMUM_ALLOWED);
    return TRUE;
}

NTSTATUS NTAPI ObOpenObjectByPointerWithTag(PVOID object, ULONG attributes, PVOID access_state, ACCESS_MASK access,
                                            POBJECT_TYPE type, KPROCESSOR_MODE mode, ULONG tag, PHANDLE handle)
{
    return ObOpenObjectByPointer(object, attributes, access_state, access, type, mode, handle);
}

BOOLEAN FASTCALL ObReferenceObjectSafeWithTag(PVOID object, ULONG tag)
{
    return ObReferenceObjectSafe(object);
}

/*
 * an object not yet inserted keeps no captured attributes here: ObCreateObject reads what it needs at once and the
 * descriptor is assigned at insertion. there is nothing to give back.
 */
void NTAPI ObDeleteCapturedInsertInfo(PVOID object)
{
}

/* the dos devices of every logon are the global ones, \?? leads to \GLOBAL??: no drive letter is mapped locally. */
NTSTATUS NTAPI ObIsDosDeviceLocallyMapped(ULONG index, PBOOLEAN mapped)
{
    if (index - 1 > 25)
        return STATUS_INVALID_PARAMETER;
    *mapped = FALSE;
    return STATUS_SUCCESS;
}
