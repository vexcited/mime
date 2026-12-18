#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <mime/win32/wincrypt.h>
#include <rtl.h>

#define CERTCA_CA_MAGIC 0x4341494Eu
#define CERTCA_CT_MAGIC 0x43545950u

#define HRESULT_DS_NO_SUCH_OBJECT ((HRESULT)0x8007208DL)
#define HRESULT_CRYPT_NOT_FOUND ((HRESULT)0x80092004L)

#define CERTSVC_CONFIG_KEY \
  L"SYSTEM\\CurrentControlSet\\Services\\CertSvc\\Configuration"
#define CERTTPL_CACHE_KEY \
  L"SOFTWARE\\Microsoft\\Cryptography\\CertificateTemplateCache"

typedef struct CA_INFO_OBJ {
  ULONG Magic;
  DWORD Index;
  DWORD TotalCount;
  WCHAR Name[128];
  WCHAR DisplayName[128];
  WCHAR DnsName[260];
} CA_INFO_OBJ;

typedef struct CERT_TYPE_OBJ {
  ULONG Magic;
  WCHAR Name[128];
  WCHAR DisplayName[128];
  WCHAR Oid[128];
} CERT_TYPE_OBJ;

typedef struct BUILTIN_CERT_TEMPLATE {
  PCWSTR Name;
  PCWSTR DisplayName;
  PCWSTR Oid;
} BUILTIN_CERT_TEMPLATE;

static const BUILTIN_CERT_TEMPLATE g_builtin_templates[] = {
  {L"User", L"User", L"1.3.6.1.4.1.311.21.8.1"},
  {L"Machine", L"Computer", L"1.3.6.1.4.1.311.21.8.2"},
  {L"Administrator", L"Administrator", L"1.3.6.1.4.1.311.21.8.3"},
  {L"CodeSigning", L"Code Signing", L"1.3.6.1.4.1.311.21.8.4"},
  {L"WebServer", L"Web Server", L"1.3.6.1.4.1.311.21.8.5"},
  {L"EFS", L"Basic EFS", L"1.3.6.1.4.1.311.21.8.6"},
  {L"EFSRecovery", L"EFS Recovery Agent", L"1.3.6.1.4.1.311.21.8.7"},
  {L"SubCA", L"Subordinate Certification Authority", L"1.3.6.1.4.1.311.21.8.8"},
  {L"DomainController", L"Domain Controller", L"1.3.6.1.4.1.311.21.8.9"},
  {L"SmartcardLogon", L"Smartcard Logon", L"1.3.6.1.4.1.311.21.8.10"},
  {L"SmartcardUser", L"Smartcard User", L"1.3.6.1.4.1.311.21.8.11"},
  {L"IPSECIntermediateOffline", L"IPSec", L"1.3.6.1.4.1.311.21.8.12"},
};

static const CRYPT_OID_INFO g_oid_md5 = {
  sizeof(CRYPT_OID_INFO), "1.2.840.113549.2.5", L"md5", 1,
  {.Algid = 0x8003u}, {0, nullptr}, L"MD5", nullptr
};

static const CRYPT_OID_INFO g_oid_sha1 = {
  sizeof(CRYPT_OID_INFO), "1.3.14.3.2.26", L"sha1", 1,
  {.Algid = 0x8004u}, {0, nullptr}, L"SHA1", nullptr
};

static const CRYPT_OID_INFO g_oid_sha256 = {
  sizeof(CRYPT_OID_INFO), "2.16.840.1.101.3.4.2.1", L"sha256", 1,
  {.Algid = 0x800Cu}, {0, nullptr}, L"SHA256", nullptr
};

static const CRYPT_OID_INFO g_oid_sha384 = {
  sizeof(CRYPT_OID_INFO), "2.16.840.1.101.3.4.2.2", L"sha384", 1,
  {.Algid = 0x800Du}, {0, nullptr}, L"SHA384", nullptr
};

static const CRYPT_OID_INFO g_oid_sha512 = {
  sizeof(CRYPT_OID_INFO), "2.16.840.1.101.3.4.2.3", L"sha512", 1,
  {.Algid = 0x800Eu}, {0, nullptr}, L"SHA512", nullptr
};

typedef struct SIG_TO_HASH_MAP {
  PCSTR SigOid;
  const CRYPT_OID_INFO *HashInfo;
} SIG_TO_HASH_MAP;

static const SIG_TO_HASH_MAP g_sig_hash_map[] = {
  {"1.2.840.113549.1.1.4", &g_oid_md5},
  {"1.2.840.113549.1.1.5", &g_oid_sha1},
  {"1.3.14.3.2.29", &g_oid_sha1},
  {"1.2.840.113549.1.1.11", &g_oid_sha256},
  {"1.2.840.113549.1.1.12", &g_oid_sha384},
  {"1.2.840.113549.1.1.13", &g_oid_sha512},
  {"1.2.840.10045.4.1", &g_oid_sha1},
  {"1.2.840.10045.4.3.2", &g_oid_sha256},
  {"1.2.840.10045.4.3.3", &g_oid_sha384},
  {"1.2.840.10045.4.3.4", &g_oid_sha512},
  {"1.2.840.10040.4.3", &g_oid_sha1},
  {"2.16.840.1.101.3.4.3.2", &g_oid_sha256},
  {"1.2.840.113549.1.1.10", &g_oid_sha256},
};

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static void copy_wstr(PWSTR dst, ULONG cap, PCWSTR src)
{
  if (!cap) {
    return;
  }

  ULONG i = 0;
  while (src && i + 1 < cap && src[i]) {
    dst[i] = src[i];
    i++;
  }

  dst[i] = 0;
}

static ULONG wlen(PCWSTR s)
{
  ULONG n = 0;
  while (s && s[n]) {
    n++;
  }

  return n;
}

static BOOLEAN wcs_ieq(PCWSTR a, PCWSTR b)
{
  if (!a || !b) {
    return FALSE;
  }

  while (*a && *b) {
    WCHAR ca = *a++;
    WCHAR cb = *b++;
    if (ca >= L'A' && ca <= L'Z') {
      ca = (WCHAR)(ca + 32);
    }

    if (cb >= L'A' && cb <= L'Z') {
      cb = (WCHAR)(cb + 32);
    }

    if (ca != cb) {
      return FALSE;
    }
  }

  return *a == 0 && *b == 0;
}

static HRESULT alloc_single_prop_array(PCWSTR value, PWSTR **out_arr)
{
  ULONG chars = wlen(value) + 1u;
  SIZE_T arr_bytes = 2 * sizeof(PWSTR);
  SIZE_T str_bytes = (SIZE_T)chars * sizeof(WCHAR);

  PWSTR *arr = HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, arr_bytes + str_bytes
  );
  if (!arr) {
    return E_OUTOFMEMORY;
  }

  PWSTR str = (PWSTR)(arr + 2);
  memcpy(str, value, str_bytes);
  arr[0] = str;
  arr[1] = nullptr;
  *out_arr = arr;
  return S_OK;
}

static BOOLEAN load_ca_at_index(DWORD index, CA_INFO_OBJ *out)
{
  HKEY root = nullptr;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE, CERTSVC_CONFIG_KEY, 0, KEY_READ, &root
      ) != ERROR_SUCCESS) {
    return FALSE;
  }

  DWORD subkeys = 0;
  RegQueryInfoKeyW(
    root, nullptr, nullptr, nullptr, &subkeys,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr
  );
  if (index >= subkeys) {
    RegCloseKey(root);
    return FALSE;
  }

  WCHAR name[128];
  DWORD cch = RTL_NUMBER_OF(name);
  if (RegEnumKeyExW(
        root, index, name, &cch, nullptr, nullptr, nullptr, nullptr
      ) != ERROR_SUCCESS) {
    RegCloseKey(root);
    return FALSE;
  }

  HKEY ca_key = nullptr;
  memset(out, 0, sizeof(*out));
  out->Magic = CERTCA_CA_MAGIC;
  out->Index = index;
  out->TotalCount = subkeys;
  copy_wstr(out->Name, RTL_NUMBER_OF(out->Name), name);
  copy_wstr(out->DisplayName, RTL_NUMBER_OF(out->DisplayName), name);

  DWORD comp_len = RTL_NUMBER_OF(out->DnsName);
  if (!GetComputerNameW(out->DnsName, &comp_len)) {
    copy_wstr(out->DnsName, RTL_NUMBER_OF(out->DnsName), L"localhost");
  }

  if (RegOpenKeyExW(root, name, 0, KEY_READ, &ca_key) == ERROR_SUCCESS) {
    DWORD type = 0;
    DWORD cb = sizeof(out->DisplayName) - sizeof(WCHAR);
    RegQueryValueExW(
      ca_key, L"CommonName", nullptr, &type, (BYTE *)out->DisplayName, &cb
    );
    cb = sizeof(out->DnsName) - sizeof(WCHAR);
    RegQueryValueExW(
      ca_key, L"CAServerName", nullptr, &type, (BYTE *)out->DnsName, &cb
    );
    RegCloseKey(ca_key);
  }

  RegCloseKey(root);
  return TRUE;
}

DECLSPEC_EXPORT HRESULT WINAPI CAFindByName(
  PCWSTR ca_name,
  PCWSTR scope,
  DWORD flags,
  HANDLE *ca_out
) {
  (void)scope;
  (void)flags;
  if (!ca_name || !*ca_name || !ca_out) {
    return E_INVALIDARG;
  }

  *ca_out = nullptr;
  for (DWORD idx = 0; idx < 64u; idx++) {
    CA_INFO_OBJ tmp;
    if (!load_ca_at_index(idx, &tmp)) {
      break;
    }

    if (wcs_ieq(tmp.Name, ca_name) || wcs_ieq(tmp.DisplayName, ca_name)) {
      CA_INFO_OBJ *obj = HeapAlloc(GetProcessHeap(), 0, sizeof(*obj));
      if (!obj) {
        return E_OUTOFMEMORY;
      }

      *obj = tmp;
      *ca_out = (HANDLE)obj;
      return S_OK;
    }
  }

  return HRESULT_DS_NO_SUCH_OBJECT;
}

DECLSPEC_EXPORT HRESULT WINAPI CAEnumFirstCA(
  PCWSTR scope,
  DWORD flags,
  HANDLE *ca_out
) {
  (void)scope;
  (void)flags;
  if (!ca_out) {
    return E_INVALIDARG;
  }

  *ca_out = nullptr;
  CA_INFO_OBJ tmp;
  if (!load_ca_at_index(0, &tmp)) {
    return S_OK;
  }

  CA_INFO_OBJ *obj = HeapAlloc(GetProcessHeap(), 0, sizeof(*obj));
  if (!obj) {
    return E_OUTOFMEMORY;
  }

  *obj = tmp;
  *ca_out = (HANDLE)obj;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CAEnumNextCA(
  HANDLE prev_ca,
  HANDLE *ca_out
) {
  if (!ca_out) {
    return E_INVALIDARG;
  }

  *ca_out = nullptr;
  CA_INFO_OBJ *prev = (CA_INFO_OBJ *)prev_ca;
  if (!prev || prev->Magic != CERTCA_CA_MAGIC) {
    return E_INVALIDARG;
  }

  CA_INFO_OBJ tmp;
  if (!load_ca_at_index(prev->Index + 1u, &tmp)) {
    return S_OK;
  }

  CA_INFO_OBJ *obj = HeapAlloc(GetProcessHeap(), 0, sizeof(*obj));
  if (!obj) {
    return E_OUTOFMEMORY;
  }

  *obj = tmp;
  *ca_out = (HANDLE)obj;
  return S_OK;
}

DECLSPEC_EXPORT DWORD WINAPI CACountCAs(HANDLE ca_handle)
{
  CA_INFO_OBJ *obj = (CA_INFO_OBJ *)ca_handle;
  if (!obj || obj->Magic != CERTCA_CA_MAGIC) {
    return 0u;
  }

  return obj->TotalCount;
}

DECLSPEC_EXPORT HRESULT WINAPI CACloseCA(HANDLE ca_handle)
{
  CA_INFO_OBJ *obj = (CA_INFO_OBJ *)ca_handle;
  if (!obj || obj->Magic != CERTCA_CA_MAGIC) {
    return E_INVALIDARG;
  }

  obj->Magic = 0;
  HeapFree(GetProcessHeap(), 0, obj);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CAGetCAProperty(
  HANDLE ca_handle,
  PCWSTR prop_name,
  PWSTR **values_out
) {
  CA_INFO_OBJ *obj = (CA_INFO_OBJ *)ca_handle;
  if (!obj || obj->Magic != CERTCA_CA_MAGIC || !prop_name || !values_out) {
    return E_INVALIDARG;
  }

  *values_out = nullptr;
  if (wcs_ieq(prop_name, L"displayName")) {
    return alloc_single_prop_array(obj->DisplayName, values_out);
  }

  if (wcs_ieq(prop_name, L"cn") || wcs_ieq(prop_name, L"name")) {
    return alloc_single_prop_array(obj->Name, values_out);
  }

  if (wcs_ieq(prop_name, L"dNSHostName")) {
    return alloc_single_prop_array(obj->DnsName, values_out);
  }

  return HRESULT_CRYPT_NOT_FOUND;
}

DECLSPEC_EXPORT HRESULT WINAPI CAFreeCAProperty(
  HANDLE ca_handle,
  PWSTR *values
) {
  (void)ca_handle;
  if (values) {
    HeapFree(GetProcessHeap(), 0, values);
  }

  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CAGetCACertificate(
  HANDLE ca_handle,
  PVOID *cert_out
) {
  CA_INFO_OBJ *obj = (CA_INFO_OBJ *)ca_handle;
  if (!obj || obj->Magic != CERTCA_CA_MAGIC || !cert_out) {
    return E_INVALIDARG;
  }

  *cert_out = nullptr;
  return HRESULT_CRYPT_NOT_FOUND;
}

DECLSPEC_EXPORT HRESULT WINAPI CAAccessCheck(
  HANDLE ca_handle,
  HANDLE client_token
) {
  CA_INFO_OBJ *obj = (CA_INFO_OBJ *)ca_handle;
  if (!obj || obj->Magic != CERTCA_CA_MAGIC || !client_token) {
    return E_INVALIDARG;
  }

  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CAFindCertTypeByName(
  PCWSTR cert_type,
  HANDLE ca_info,
  DWORD flags,
  HANDLE *type_out
) {
  (void)ca_info;
  (void)flags;
  if (!cert_type || !*cert_type || !type_out) {
    return E_INVALIDARG;
  }

  *type_out = nullptr;

  WCHAR key_path[320];
  _snwprintf(
    key_path, RTL_NUMBER_OF(key_path),
    L"%ls\\%ls", CERTTPL_CACHE_KEY, cert_type
  );

  HKEY reg_key = nullptr;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE, key_path, 0, KEY_READ, &reg_key
      ) == ERROR_SUCCESS) {
    CERT_TYPE_OBJ *obj = HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*obj)
    );
    if (!obj) {
      RegCloseKey(reg_key);
      return E_OUTOFMEMORY;
    }

    obj->Magic = CERTCA_CT_MAGIC;
    copy_wstr(obj->Name, RTL_NUMBER_OF(obj->Name), cert_type);
    copy_wstr(obj->DisplayName, RTL_NUMBER_OF(obj->DisplayName), cert_type);

    DWORD type = 0;
    DWORD cb = sizeof(obj->DisplayName) - sizeof(WCHAR);
    RegQueryValueExW(
      reg_key, L"DisplayName", nullptr, &type, (BYTE *)obj->DisplayName, &cb
    );
    cb = sizeof(obj->Oid) - sizeof(WCHAR);
    RegQueryValueExW(
      reg_key, L"msPKI-Cert-Template-OID", nullptr, &type, (BYTE *)obj->Oid, &cb
    );
    RegCloseKey(reg_key);

    *type_out = (HANDLE)obj;
    return S_OK;
  }

  for (ULONG i = 0; i < RTL_NUMBER_OF(g_builtin_templates); i++) {
    if (wcs_ieq(g_builtin_templates[i].Name, cert_type) ||
        wcs_ieq(g_builtin_templates[i].Oid, cert_type)) {
      CERT_TYPE_OBJ *obj = HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*obj)
      );
      if (!obj) {
        return E_OUTOFMEMORY;
      }

      obj->Magic = CERTCA_CT_MAGIC;
      copy_wstr(
        obj->Name, RTL_NUMBER_OF(obj->Name), g_builtin_templates[i].Name
      );
      copy_wstr(
        obj->DisplayName, RTL_NUMBER_OF(obj->DisplayName),
        g_builtin_templates[i].DisplayName
      );
      copy_wstr(obj->Oid, RTL_NUMBER_OF(obj->Oid), g_builtin_templates[i].Oid);

      *type_out = (HANDLE)obj;
      return S_OK;
    }
  }

  return HRESULT_CRYPT_NOT_FOUND;
}

DECLSPEC_EXPORT HRESULT WINAPI CACloseCertType(HANDLE cert_type)
{
  CERT_TYPE_OBJ *obj = (CERT_TYPE_OBJ *)cert_type;
  if (!obj || obj->Magic != CERTCA_CT_MAGIC) {
    return E_INVALIDARG;
  }

  obj->Magic = 0;
  HeapFree(GetProcessHeap(), 0, obj);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CAGetCertTypeProperty(
  HANDLE cert_type,
  PCWSTR prop_name,
  PWSTR **values_out
) {
  CERT_TYPE_OBJ *obj = (CERT_TYPE_OBJ *)cert_type;
  if (!obj || obj->Magic != CERTCA_CT_MAGIC || !prop_name || !values_out) {
    return E_INVALIDARG;
  }

  *values_out = nullptr;
  if (wcs_ieq(prop_name, L"displayName")) {
    return alloc_single_prop_array(obj->DisplayName, values_out);
  }

  if (wcs_ieq(prop_name, L"cn") || wcs_ieq(prop_name, L"name")) {
    return alloc_single_prop_array(obj->Name, values_out);
  }

  if (wcs_ieq(prop_name, L"msPKI-Cert-Template-OID") && obj->Oid[0]) {
    return alloc_single_prop_array(obj->Oid, values_out);
  }

  return HRESULT_CRYPT_NOT_FOUND;
}

DECLSPEC_EXPORT HRESULT WINAPI CAFreeCertTypeProperty(
  HANDLE cert_type,
  PWSTR *values
) {
  (void)cert_type;
  if (values) {
    HeapFree(GetProcessHeap(), 0, values);
  }

  return S_OK;
}

DECLSPEC_EXPORT PWSTR WINAPI myGetErrorMessageText(
  HRESULT hr,
  BOOL include_hr_string
) {
  WCHAR msg[256];
  DWORD chars = FormatMessageW(
    FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
    nullptr, (DWORD)hr, 0, msg, RTL_NUMBER_OF(msg), nullptr
  );

  while (chars > 0 &&
         (msg[chars - 1] == L'\r' || msg[chars - 1] == L'\n' ||
          msg[chars - 1] == L' ')) {
    chars--;
  }

  msg[chars] = 0;
  WCHAR full[320];
  if (chars > 0 && include_hr_string) {
    _snwprintf(
      full, RTL_NUMBER_OF(full), L"%ls 0x%08lx", msg, (unsigned long)hr
    );
  }
  else if (chars > 0) {
    copy_wstr(full, RTL_NUMBER_OF(full), msg);
  }
  else {
    _snwprintf(full, RTL_NUMBER_OF(full), L"0x%08lx", (unsigned long)hr);
  }

  ULONG need = wlen(full) + 1u;
  PWSTR out = LocalAlloc(LPTR, (SIZE_T)need * sizeof(WCHAR));
  if (!out) {
    return nullptr;
  }

  memcpy(out, full, (SIZE_T)need * sizeof(WCHAR));
  return out;
}

DECLSPEC_EXPORT HRESULT WINAPI myGetHashAlgorithmFromSignatureAlgorithm(
  const CRYPT_ALGORITHM_IDENTIFIER *sig_alg,
  const CRYPT_OID_INFO **oid_info_out
) {
  if (!sig_alg || !sig_alg->pszObjId || !oid_info_out) {
    return E_INVALIDARG;
  }

  *oid_info_out = nullptr;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_sig_hash_map); i++) {
    if (strcmp(sig_alg->pszObjId, g_sig_hash_map[i].SigOid) == 0) {
      *oid_info_out = g_sig_hash_map[i].HashInfo;
      return S_OK;
    }
  }

  return HRESULT_CRYPT_NOT_FOUND;
}
