#include <mime/win32/winbase.h>
#include <rtl.h>

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static HRESULT read_policy_dword(PCWSTR subkey, PCWSTR val_name, DWORD *out)
{
  HKEY key = nullptr;
  LSTATUS st = RegOpenKeyExW(
    HKEY_LOCAL_MACHINE, subkey, 0, KEY_READ, &key
  );
  if (st != ERROR_SUCCESS) {
    return HRESULT_FROM_WIN32((DWORD)st);
  }

  DWORD type = 0, cb = sizeof(DWORD), val = 0;
  st = RegQueryValueExW(
    key, val_name, nullptr, &type, (BYTE *)&val, &cb
  );
  RegCloseKey(key);
  if (st != ERROR_SUCCESS) {
    return HRESULT_FROM_WIN32((DWORD)st);
  }

  if (type != REG_DWORD) {
    return HRESULT_FROM_WIN32(ERROR_INVALID_DATATYPE);
  }

  *out = val;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI PolicyManager_GetPolicyInt(
  PCWSTR area,
  PCWSTR name,
  DWORD *value
) {
  if (!area || !*area || !name || !*name || !value) {
    return E_INVALIDARG;
  }

  *value = 0;
  WCHAR path[512];
  int n = _snwprintf(
    path, RTL_NUMBER_OF(path),
    L"SOFTWARE\\Microsoft\\PolicyManager\\current\\device\\%ls", area
  );
  if (n > 0 && n < (int)RTL_NUMBER_OF(path)) {
    HRESULT hr = read_policy_dword(path, name, value);
    if (SUCCEEDED(hr)) {
      return S_OK;
    }
  }

  n = _snwprintf(
    path, RTL_NUMBER_OF(path),
    L"SOFTWARE\\Microsoft\\PolicyManager\\default\\%ls\\%ls", area, name
  );
  if (n > 0 && n < (int)RTL_NUMBER_OF(path)) {
    HRESULT hr = read_policy_dword(path, L"value", value);
    if (SUCCEEDED(hr)) {
      return S_OK;
    }
  }

  return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

DECLSPEC_EXPORT HRESULT WINAPI PolicyManager_GetPolicyIntGivenEnrollmentId(
  PCWSTR enrollment_id,
  PCWSTR area,
  PCWSTR name,
  DWORD *value
) {
  (void)enrollment_id;
  return PolicyManager_GetPolicyInt(area, name, value);
}
