#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define FW_ASYNC_MAGIC 0x46574E49u

typedef void (CALLBACK *FW_ENTERPRISE_ID_CALLBACK)(
    void *context, LPCWSTR enterprise_id, DWORD error);

typedef struct FW_ASYNC_OP {
  DWORD Magic;
  BOOL Closed;
  WCHAR *EnterpriseId;
} FW_ASYNC_OP;

__declspec(dllexport) void WINAPI FwFree(void *ptr) {
  if (!ptr) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, ptr);
}

__declspec(dllexport) DWORD WINAPI
NetworkIsolationDiagnoseConnectFailureAndGetInfo(
    LPCWSTR server_name, DWORD *netiso_error) {
  if (!server_name || !netiso_error) {
    return ERROR_INVALID_PARAMETER;
  }
  *netiso_error = 0;
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI NetworkIsolationGetEnterpriseId(
    LPCWSTR server_name, DWORD flags, LPWSTR *enterprise_id) {
  (void)flags;

  if (!server_name || !enterprise_id) {
    return ERROR_INVALID_PARAMETER;
  }
  *enterprise_id = NULL;
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI NetworkIsolationGetEnterpriseIdAsync(
    LPCWSTR server_name, DWORD flags, void *context,
    FW_ENTERPRISE_ID_CALLBACK callback, HANDLE *operation) {
  (void)flags;

  if (!server_name || !callback || !operation) {
    return ERROR_INVALID_PARAMETER;
  }

  FW_ASYNC_OP *op = (FW_ASYNC_OP *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(FW_ASYNC_OP));
  if (!op) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  op->Magic = FW_ASYNC_MAGIC;
  *operation = (HANDLE)op;

  callback(context, NULL, ERROR_SUCCESS);
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI NetworkIsolationGetEnterpriseIdClose(
    HANDLE operation, BOOL wait_for_operation) {
  (void)wait_for_operation;

  if (!operation) {
    return ERROR_INVALID_PARAMETER;
  }

  FW_ASYNC_OP *op = (FW_ASYNC_OP *)operation;
  if (op->Magic != FW_ASYNC_MAGIC) {
    return ERROR_INVALID_HANDLE;
  }

  if (op->EnterpriseId) {
    HeapFree(GetProcessHeap(), 0, op->EnterpriseId);
  }
  op->Magic = 0;
  HeapFree(GetProcessHeap(), 0, op);
  return ERROR_SUCCESS;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
