#include "../ntos.h"
#include "../se/se.h"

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

void NTAPI ObDeleteCapturedInsertInfo(PVOID object)
{
  if (!object)
    return;
  OBJECT_HEADER *hdr = (OBJECT_HEADER *)object - 1;
  if (hdr->WinFlags & 0x01u)
    hdr->WinFlags &= (UCHAR)~0x01u;
}

NTSTATUS NTAPI ObCreateObjectTypeEx(PCUNICODE_STRING type_name,
                                    const OBJECT_TYPE_INITIALIZER *init,
                                    PVOID sd, ULONG flags,
                                    POBJECT_TYPE *type_out)
{
  (void)sd;
  (void)flags;
  if (!type_name || !type_name->Buffer || !type_name->Length || !init ||
      !type_out) {
    return STATUS_INVALID_PARAMETER;
  }
  WCHAR name_buf[128];
  ULONG chars = type_name->Length / sizeof(WCHAR);
  if (chars >= RTL_NUMBER_OF(name_buf))
    return STATUS_NAME_TOO_LONG;
  memcpy(name_buf, type_name->Buffer, chars * sizeof(WCHAR));
  name_buf[chars] = L'\0';
  POBJECT_TYPE t = ObCreateObjectType(name_buf, init);
  if (!t)
    return STATUS_INSUFFICIENT_RESOURCES;
  *type_out = t;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ObOpenObjectByNameEx(POBJECT_ATTRIBUTES attributes,
                                    POBJECT_TYPE type, KPROCESSOR_MODE mode,
                                    PVOID access_state, ACCESS_MASK access,
                                    PVOID parse_context, PVOID extra,
                                    PHANDLE handle_out)
{
  (void)extra;
  return ObOpenObjectByName(attributes, type, mode, access_state, access,
                            parse_context, handle_out);
}

NTSTATUS NTAPI ObWaitForSingleObject(HANDLE handle, KPROCESSOR_MODE mode,
                                     BOOLEAN alertable, BOOLEAN user_wait,
                                     PLARGE_INTEGER timeout)
{
  (void)user_wait;
  PVOID obj = nullptr;
  NTSTATUS status = ObReferenceObjectByHandle(handle, SYNCHRONIZE, nullptr,
                                              mode, &obj, nullptr);
  if (!NT_SUCCESS(status))
    return status;
  status = KeWaitForSingleObject(obj, Executive, mode, alertable, timeout);
  ObDereferenceObject(obj);
  return status;
}

/* the dos devices of every logon are the global ones, \?? leads to \GLOBAL??: no drive letter is mapped locally. */
NTSTATUS NTAPI ObIsDosDeviceLocallyMapped(ULONG index, PBOOLEAN mapped)
{
    if (index - 1 > 25)
        return STATUS_INVALID_PARAMETER;
    *mapped = FALSE;
    return STATUS_SUCCESS;
}

BOOLEAN NTAPI ObCheckCreateObjectAccess(PVOID dir_object,
                                        ACCESS_MASK create_access,
                                        PVOID access_state,
                                        PUNICODE_STRING component_name,
                                        BOOLEAN type_locked,
                                        KPROCESSOR_MODE mode,
                                        PNTSTATUS access_status)
{
  (void)dir_object;
  (void)create_access;
  (void)access_state;
  (void)component_name;
  (void)type_locked;
  (void)mode;
  if (access_status)
    *access_status = STATUS_SUCCESS;
  return TRUE;
}

PVOID NTAPI ObQueryNameInfo(PVOID object)
{
  if (!object)
    return nullptr;
  OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
  return h->Name.Length ? &h->Name : nullptr;
}

NTSTATUS NTAPI ObSetHandleAttributes(HANDLE handle, PVOID handle_flags,
                                     KPROCESSOR_MODE mode)
{
  if (!handle_flags)
    return STATUS_INVALID_PARAMETER;
  PKTHREAD t = KiCurrentThread();
  KPROCESSOR_MODE saved = t->PreviousMode;
  t->PreviousMode = mode;
  NTSTATUS status = NtSetInformationObject(handle, 4 /* ObjectHandleFlag */,
                                           handle_flags, 2);
  t->PreviousMode = saved;
  return status;
}

NTSTATUS NTAPI ObSetSecurityDescriptorInfo(PVOID object, PULONG sec_info,
                                           PVOID sec_desc, PVOID *obj_sd,
                                           ULONG pool_type, PVOID mapping)
{
  (void)pool_type;
  (void)mapping;
  if (!object || !sec_info || !sec_desc)
    return STATUS_INVALID_PARAMETER;

  SD_BLOB *sd = nullptr;
  NTSTATUS status = SeSdCapture(sec_desc, KernelMode, &sd);
  if (!NT_SUCCESS(status))
    return status;
  ObAttachSecurity(object, sd);
  if (obj_sd)
    *obj_sd = sec_desc;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ObWaitForMultipleObjects(ULONG count, HANDLE *handles,
                                        WAIT_TYPE wait_type, BOOLEAN alertable,
                                        PLARGE_INTEGER timeout)
{
  return ExWaitHandlesAndObject(count, handles, wait_type, alertable, timeout,
                                KernelMode, nullptr);
}
