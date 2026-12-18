#include <mime/win32/winbase.h>
#include <rtl.h>

#define NETPROV_MAGIC 0x56504E4Du

typedef struct NETPROV_PKG_HDR {
  DWORD Magic;
  DWORD Version;
  DWORD Flags;
  DWORD DataSize;
} NETPROV_PKG_HDR;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

DECLSPEC_EXPORT DWORD WINAPI NetpCreateProvisioningPackage(
  const void *pkg_data,
  PBYTE *pkg_bin_data,
  PDWORD pkg_bin_size,
  LPWSTR *pkg_text_data
) {
  if (!pkg_data || (!pkg_bin_data && !pkg_text_data)) {
    return ERROR_INVALID_PARAMETER;
  }

  if (pkg_bin_data && !pkg_bin_size) {
    return ERROR_INVALID_PARAMETER;
  }

  NETPROV_PKG_HDR hdr = {NETPROV_MAGIC, 1, 0, 0};
  if (pkg_bin_data) {
    PBYTE buf = LocalAlloc(LMEM_FIXED, sizeof(hdr));
    if (!buf) {
      return ERROR_NOT_ENOUGH_MEMORY;
    }

    memcpy(buf, &hdr, sizeof(hdr));
    *pkg_bin_data = buf;
    *pkg_bin_size = sizeof(hdr);
  }

  if (pkg_text_data) {
    static const WCHAR empty_b64[] = L"TUVOUAEAAAAAAAAAAAAAAA==";
    LPWSTR txt = LocalAlloc(LMEM_FIXED, sizeof(empty_b64));
    if (!txt) {
      return ERROR_NOT_ENOUGH_MEMORY;
    }

    memcpy(txt, empty_b64, sizeof(empty_b64));
    *pkg_text_data = txt;
  }

  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpRequestProvisioningPackageInstall(
  const BYTE *pkg_bin_data,
  DWORD pkg_bin_size,
  DWORD options,
  LPCWSTR windows_path,
  PVOID reserved
) {
  (void)options;
  (void)windows_path;
  (void)reserved;
  if (!pkg_bin_data || pkg_bin_size < sizeof(NETPROV_PKG_HDR)) {
    return ERROR_INVALID_PARAMETER;
  }

  const NETPROV_PKG_HDR *hdr = (const NETPROV_PKG_HDR *)pkg_bin_data;
  if (hdr->Magic != NETPROV_MAGIC) {
    return ERROR_INVALID_DATA;
  }

  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpProvContinueProvisioningPackageInstall(
  PVOID reserved
) {
  (void)reserved;
  HKEY key = nullptr;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Services\\Netlogon\\JoinDomain",
        0, KEY_READ, &key
      ) == ERROR_SUCCESS) {
    RegCloseKey(key);
  }

  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpProvCheckOfflineLsaPolicyUpdate(
  PVOID *policy_info
) {
  if (!policy_info) {
    return ERROR_INVALID_PARAMETER;
  }

  *policy_info = nullptr;
  HKEY key = nullptr;
  LONG err = RegOpenKeyExW(
    HKEY_LOCAL_MACHINE,
    L"SYSTEM\\CurrentControlSet\\Control\\Lsa\\OfflineJoin",
    0,
    KEY_READ,
    &key
  );
  if (err != ERROR_SUCCESS) {
    return ERROR_NOT_FOUND;
  }

  DWORD type = 0;
  DWORD size = 0;
  err = RegQueryValueExW(
    key,
    L"PolicyUpdate",
    nullptr,
    &type,
    nullptr,
    &size
  );
  if (err != ERROR_SUCCESS || !size) {
    RegCloseKey(key);
    return ERROR_NOT_FOUND;
  }

  PVOID buf = LocalAlloc(LPTR, size);
  if (!buf) {
    RegCloseKey(key);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  err = RegQueryValueExW(
    key,
    L"PolicyUpdate",
    nullptr,
    &type,
    (BYTE *)buf,
    &size
  );
  RegCloseKey(key);
  if (err != ERROR_SUCCESS) {
    LocalFree(buf);
    return (DWORD)err;
  }

  *policy_info = buf;
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpProvDomainJoinLicensingCheck(
  LPCWSTR domain_name
) {
  if (!domain_name || !*domain_name) {
    return ERROR_INVALID_PARAMETER;
  }

  HKEY key = nullptr;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\ProductOptions",
        0,
        KEY_READ,
        &key
      ) == ERROR_SUCCESS) {
    RegCloseKey(key);
  }

  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT void WINAPI NetpProvFreeLdapLsaDomainInfo(PVOID info)
{
  if (info) {
    PVOID *slot = (PVOID *)info;
    if (*slot) {
      LocalFree(*slot);
      *slot = nullptr;
    }
  }
}
