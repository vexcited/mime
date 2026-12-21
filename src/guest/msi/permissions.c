#include "msi_private.h"
#include <mime/ntrtlsec.h>
#include <mime/win32/winsvc.h>

WINADVAPI BOOL WINAPI ConvertStringSecurityDescriptorToSecurityDescriptorW(
  PCWSTR text, DWORD revision, PSECURITY_DESCRIPTOR *sd, PULONG size);
WINADVAPI BOOL WINAPI GetKernelObjectSecurity(
  HANDLE object, DWORD info, PSECURITY_DESCRIPTOR sd, DWORD size,
  DWORD *needed);
WINADVAPI BOOL WINAPI SetKernelObjectSecurity(
  HANDLE object, DWORD info, PSECURITY_DESCRIPTOR sd);

typedef struct {
  HANDLE Object;
  BOOL Service;
  DWORD Info;
  PSECURITY_DESCRIPTOR Previous;
} PERMISSIONS;

static UINT write_permissions(PERMISSIONS *state,
                              SECURITY_DESCRIPTOR_RELATIVE *sd)
{
  // The security manager keeps inherited flags only with a matching request.
  if (sd->Control & SE_DACL_AUTO_INHERITED) {
    sd->Control |= SE_DACL_AUTO_INHERIT_REQ;
  }
  if (sd->Control & SE_SACL_AUTO_INHERITED) {
    sd->Control |= SE_SACL_AUTO_INHERIT_REQ;
  }
  BOOL ok = state->Service
    ? SetServiceObjectSecurity(state->Object, state->Info, sd)
    : SetKernelObjectSecurity(state->Object, state->Info, sd);
  return ok ? ERROR_SUCCESS : GetLastError();
}

static UINT restore_permissions(void *context, BOOL rollback)
{
  PERMISSIONS *state = context;
  UINT error = rollback ? write_permissions(state, state->Previous) : 0;
  if (state->Service) {
    CloseServiceHandle(state->Object);
  }
  else {
    CloseHandle(state->Object);
  }
  MimeMsiFree(state->Previous);
  MimeMsiFree(state);
  return error;
}

static HANDLE open_object(PCWSTR name, BOOL service, DWORD access)
{
  if (!service) {
    HANDLE file = CreateFileW(name, access,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr);
    return file == INVALID_HANDLE_VALUE ? nullptr : file;
  }

  SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!manager) {
    return nullptr;
  }
  SC_HANDLE handle = OpenServiceW(manager, name, access);
  DWORD error = GetLastError();
  CloseServiceHandle(manager);
  SetLastError(error);
  return handle;
}

static UINT apply(MIME_MSI_PACKAGE *package, PCWSTR name, BOOL service,
                  SECURITY_DESCRIPTOR_RELATIVE *sd)
{
  DWORD info = 0, access = READ_CONTROL;
  if (sd->Owner) {
    info |= OWNER_SECURITY_INFORMATION;
    access |= WRITE_OWNER;
  }
  if (sd->Group) {
    info |= GROUP_SECURITY_INFORMATION;
    access |= WRITE_OWNER;
  }
  if (sd->Control & SE_DACL_PRESENT) {
    info |= DACL_SECURITY_INFORMATION;
    access |= WRITE_DAC;
  }
  if (sd->Control & SE_SACL_PRESENT) {
    info |= SACL_SECURITY_INFORMATION;
    access |= ACCESS_SYSTEM_SECURITY;
  }
  if (!info) {
    return ERROR_INVALID_SECURITY_DESCR;
  }

  PERMISSIONS *state = MimeMsiAllocate(sizeof(*state));
  if (!state) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  // Keep the handle in case the new permissions deny access on rollback.
  HANDLE object = open_object(name, service, access);
  if (!object) {
    DWORD error = GetLastError();
    MimeMsiFree(state);
    return error;
  }
  state->Object = object;
  state->Service = service;
  state->Info = info;

  auto query = service ? QueryServiceObjectSecurity : GetKernelObjectSecurity;
  DWORD needed = 0;
  query(object, info, nullptr, 0, &needed);
  UINT error = needed ? ERROR_SUCCESS : GetLastError();
  if (!error) {
    state->Previous = MimeMsiAllocate(needed);
    if (!state->Previous) {
      error = ERROR_NOT_ENOUGH_MEMORY;
    }
    else if (!query(object, info, state->Previous, needed, &needed)) {
      error = GetLastError();
    }
  }
  if (!error) {
    error = MimeMsiNoteUndo(package, restore_permissions, state);
  }
  if (error) {
    restore_permissions(state, FALSE);
    return error;
  }
  return write_permissions(state, sd);
}

static UINT fail(MIME_MSI_PACKAGE *package, ULONG id, PCWSTR name, UINT error)
{
  SIZE_T length = wcslen(name) + 96;
  PWSTR message = MimeMsiAllocate(length * sizeof(WCHAR));
  if (message) {
    _snwprintf(message, length,
      L"Error %u. Could not set permissions for '%s'. System error %u.",
      id, name, error);
    MimeMsiFree(package->LaunchMessage);
    package->LaunchMessage = message;
  }
  return ERROR_INSTALL_FAILURE;
}

UINT MimeMsiApplyPermissions(MIME_MSI_PACKAGE *package, PCWSTR owner,
                             PCWSTR key, PCWSTR name)
{
  MIME_MSI_TABLE *table;
  MIME_MSI_DATABASE *db = package->Database;
  UINT error = MimeMsiLoadTable(db, L"MsiLockPermissionsEx", &table);
  if (error) {
    return error == ERROR_BAD_QUERY_SYNTAX ? ERROR_SUCCESS : error;
  }

  ULONG target = MimeMsiColumn(table, L"Table", TRUE);
  ULONG object = MimeMsiColumn(table, L"LockObject", TRUE);
  ULONG text = MimeMsiColumn(table, L"SDDLText", TRUE);
  ULONG condition = MimeMsiColumn(table, L"Condition", TRUE);
  if (!key || target == UINT32_MAX || object == UINT32_MAX ||
      text == UINT32_MAX || condition == UINT32_MAX) {
    return ERROR_INSTALL_PACKAGE_INVALID;
  }

  PCWSTR sddl = nullptr;
  for (ULONG row = 0; row < table->Rows; row++) {
    PCWSTR type = MimeMsiText(db, table, row, target);
    PCWSTR id = MimeMsiText(db, table, row, object);
    if (!type || !id || wcscmp(type, owner) || wcscmp(id, key)) {
      continue;
    }
    PCWSTR when = MimeMsiText(db, table, row, condition);
    MSICONDITION result = MimeMsiEvaluateCondition(package, when ? when : L"");
    if (result == MSICONDITION_ERROR) {
      return ERROR_INSTALL_FAILURE;
    }
    if (result == MSICONDITION_FALSE) {
      continue;
    }
    if (sddl) {
      return fail(package, 1942, name, ERROR_INVALID_DATA);
    }
    sddl = MimeMsiText(db, table, row, text);
    if (!sddl) {
      return fail(package, 1943, name, ERROR_INVALID_SECURITY_DESCR);
    }
  }
  if (!sddl) {
    return ERROR_SUCCESS;
  }

  PSECURITY_DESCRIPTOR sd;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        sddl, SECURITY_DESCRIPTOR_REVISION, &sd, nullptr)) {
    return fail(package, 1943, name, GetLastError());
  }
  BOOL service = !wcscmp(owner, L"ServiceInstall");
  error = apply(package, name, service, sd);
  LocalFree(sd);
  return error ? fail(package, service ? 1944 : 1926, name, error) : 0;
}
