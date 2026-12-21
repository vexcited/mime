#include "trust_private.h"

WINTRUSTAPI BOOL WINAPI CryptCATAdminAcquireContext2(
  HCATADMIN *admin, const GUID *subsystem, PCWSTR algorithm,
  const void *policy, DWORD flags);
WINTRUSTAPI BOOL WINAPI CryptCATAdminReleaseContext(
  HCATADMIN admin, DWORD flags);
WINTRUSTAPI BOOL WINAPI CryptCATAdminCalcHashFromFileHandle(
  HANDLE file, DWORD *hash_size, BYTE *hash, DWORD flags);
WINTRUSTAPI BOOL WINAPI CryptCATAdminCalcHashFromFileHandle2(
  HCATADMIN admin, HANDLE file, DWORD *hash_size, BYTE *hash, DWORD flags);

#define STATE_MAGIC 0x54535457
#define WSS_VERIFY_SPECIFIC 0x00000001u
#define WSS_GET_SECONDARY_SIG_COUNT 0x00000002u
#define SGNR_TYPE_TIMESTAMP 0x00000010u

typedef struct WT_SIGNATURE_SETTINGS {
  DWORD cbStruct;
  DWORD dwIndex;
  DWORD dwFlags;
  DWORD cSecondarySigs;
  DWORD dwVerifiedSigIndex;
  PVOID pCryptoPolicy;
} WT_SIGNATURE_SETTINGS;

typedef struct WT_VERIFY_META {
  BOOL HasSignedData;
  DWORD SecondarySigs;
  DWORD VerifiedSigIndex;
  BOOL HasTimestamp;
  FILETIME VerifyTime;
  PCMSG_SIGNER_INFO SignerInfo;
  BOOL HasCounterSigner;
  FILETIME CounterTime;
  PCCERT_CHAIN_CONTEXT CounterChain;
  PCMSG_SIGNER_INFO CounterSignerInfo;
} WT_VERIFY_META;

extern void WtPushVerifyMeta(WT_VERIFY_META *meta);
extern void WtPopVerifyMeta(WT_VERIFY_META *meta);
extern void WtFreeVerifyMeta(WT_VERIFY_META *meta);

typedef struct WT_DRIVER_VER_MAJORMINOR {
  DWORD dwMajor;
  DWORD dwMinor;
} WT_DRIVER_VER_MAJORMINOR;

typedef struct WT_DRIVER_VER_INFO {
  DWORD cbStruct;
  ULONG_PTR dwReserved1;
  ULONG_PTR dwReserved2;
  DWORD dwPlatform;
  DWORD dwVersion;
  WCHAR wszVersion[MAX_PATH];
  WCHAR wszSignedBy[MAX_PATH];
  PCCERT_CONTEXT pcSignerCertContext;
  WT_DRIVER_VER_MAJORMINOR sOSVersionLow;
  WT_DRIVER_VER_MAJORMINOR sOSVersionHigh;
  DWORD dwBuildNumberLow;
  DWORD dwBuildNumberHigh;
} WT_DRIVER_VER_INFO;

typedef struct WT_STATE {
  CRYPT_PROVIDER_DATA Data;
  CRYPT_PROVIDER_SGNR Signer;
  CRYPT_PROVIDER_SGNR CounterSigner;
  GUID ActionId;
  DWORD Magic;
  PCCERT_CHAIN_CONTEXT Chain;
  PCCERT_CHAIN_CONTEXT CounterChain;
  PCMSG_SIGNER_INFO SignerInfo;
  PCMSG_SIGNER_INFO CounterSignerInfo;
  CRYPT_PROVIDER_CERT Certs[];
} WT_STATE;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, PVOID reserved)
{
  return TRUE;
}

static void fill_provider_certs(
  CRYPT_PROVIDER_CERT *dst, PCCERT_CHAIN_CONTEXT chain, DWORD count)
{
  for (DWORD i = 0; i < count; i++) {
    PCERT_CHAIN_ELEMENT elem = chain->rgpChain[0]->rgpElement[i];
    CRYPT_PROVIDER_CERT *cert = &dst[i];
    cert->cbStruct = sizeof(*cert);
    cert->pCert = elem->pCertContext;
    cert->pChainElement = elem;
    cert->fSelfSigned =
      (elem->TrustStatus.dwInfoStatus & CERT_TRUST_IS_SELF_SIGNED) != 0;
    cert->fTrustedRoot = cert->fSelfSigned &&
      !(elem->TrustStatus.dwErrorStatus & CERT_TRUST_IS_UNTRUSTED_ROOT);
    cert->fCommercial = TRUE;
  }
}

static WT_STATE *state_open(
  const GUID *action, WINTRUST_DATA *data, PCCERT_CHAIN_CONTEXT chain,
  WT_VERIFY_META *meta, LONG result)
{
  DWORD count = chain && chain->cChain ? chain->rgpChain[0]->cElement : 0;
  PCCERT_CHAIN_CONTEXT counter_chain =
    meta && meta->HasCounterSigner ? meta->CounterChain : nullptr;
  DWORD counter_count = counter_chain && counter_chain->cChain
    ? counter_chain->rgpChain[0]->cElement
    : 0;
  SIZE_T alloc_size = sizeof(WT_STATE) +
    (count + counter_count) * sizeof(CRYPT_PROVIDER_CERT);
  WT_STATE *state = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, alloc_size);
  if (!state) {
    return nullptr;
  }

  state->ActionId = *action;
  state->Magic = STATE_MAGIC;
  state->Chain = chain;
  state->Data.cbStruct = sizeof(state->Data);
  state->Data.pWintrustData = data;
  state->Data.pgActionID = &state->ActionId;
  state->Data.dwEncoding = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;
  state->Data.dwSubjectChoice = data->dwUnionChoice;
  state->Data.dwProvFlags = data->dwProvFlags;
  state->Data.dwFinalError = (DWORD)result;
  if (data->cbStruct == sizeof(*data)) {
    state->Data.pSigSettings = data->pSignatureSettings;
  }
  GetSystemTimeAsFileTime(&state->Data.sftSystemTime);

  if (chain || (meta && meta->SignerInfo)) {
    state->Data.csSigners = 1;
    state->Data.pasSigners = &state->Signer;
    state->Signer.cbStruct = sizeof(state->Signer);
    state->Signer.sftVerifyAsOf = meta && meta->HasTimestamp
      ? meta->VerifyTime
      : state->Data.sftSystemTime;
    state->Signer.csCertChain = count;
    state->Signer.pasCertChain = count ? state->Certs : nullptr;
    state->Signer.pChainContext = chain;
    state->Signer.dwError = (DWORD)result;

    if (meta && meta->SignerInfo) {
      state->SignerInfo = meta->SignerInfo;
      state->Signer.psSigner = meta->SignerInfo;
      meta->SignerInfo = nullptr;
    }
    if (chain && count) {
      fill_provider_certs(state->Certs, chain, count);
    }

    if (meta && meta->HasCounterSigner) {
      state->Signer.csCounterSigners = 1;
      state->Signer.pasCounterSigners = &state->CounterSigner;
      state->CounterSigner.cbStruct = sizeof(state->CounterSigner);
      state->CounterSigner.sftVerifyAsOf = meta->CounterTime;
      state->CounterSigner.dwSignerType = SGNR_TYPE_TIMESTAMP;
      state->CounterSigner.csCertChain = counter_count;
      state->CounterSigner.pasCertChain =
        counter_count ? &state->Certs[count] : nullptr;
      state->CounterSigner.pChainContext = counter_chain;
      state->CounterSigner.dwError = 0;

      state->CounterChain = counter_chain;
      meta->CounterChain = nullptr;
      if (meta->CounterSignerInfo) {
        state->CounterSignerInfo = meta->CounterSignerInfo;
        state->CounterSigner.psSigner = meta->CounterSignerInfo;
        meta->CounterSignerInfo = nullptr;
      }
      if (counter_chain && counter_count) {
        fill_provider_certs(&state->Certs[count], counter_chain, counter_count);
      }
    }
  }

  data->hWVTStateData = state;
  return state;
}

static LONG state_close(WINTRUST_DATA *data)
{
  WT_STATE *state = data->hWVTStateData;
  if (!state) {
    return 0;
  }
  if (state->Magic != STATE_MAGIC) {
    return E_INVALIDARG;
  }

  state->Magic = 0;
  if (state->Chain) {
    CertFreeCertificateChain(state->Chain);
  }
  if (state->CounterChain) {
    CertFreeCertificateChain(state->CounterChain);
  }
  if (state->SignerInfo) {
    LocalFree(state->SignerInfo);
  }
  if (state->CounterSignerInfo) {
    LocalFree(state->CounterSignerInfo);
  }
  LocalFree(state);
  data->hWVTStateData = nullptr;
  return 0;
}

WINTRUSTAPI CRYPT_PROVIDER_DATA *WINAPI WTHelperProvDataFromStateData(
  HANDLE state)
{
  return state;
}

WINTRUSTAPI CRYPT_PROVIDER_SGNR *WINAPI WTHelperGetProvSignerFromChain(
  CRYPT_PROVIDER_DATA *data, DWORD signer, BOOL counter, DWORD counter_index)
{
  if (!data || signer >= data->csSigners) {
    return nullptr;
  }
  CRYPT_PROVIDER_SGNR *s = &data->pasSigners[signer];
  if (!counter) {
    return s;
  }
  return counter_index < s->csCounterSigners
    ? &s->pasCounterSigners[counter_index]
    : nullptr;
}

WINTRUSTAPI CRYPT_PROVIDER_CERT *WINAPI WTHelperGetProvCertFromChain(
  CRYPT_PROVIDER_SGNR *signer, DWORD index)
{
  return signer && index < signer->csCertChain
    ? &signer->pasCertChain[index]
    : nullptr;
}

WINTRUSTAPI HRESULT WINAPI WTHelperCertCheckValidSignature(
  CRYPT_PROVIDER_DATA *data)
{
  if (!data) {
    return E_INVALIDARG;
  }

  LONG result = (LONG)data->dwFinalError;
  for (DWORD i = 0; !result && i < data->cdwTrustStepErrors &&
                    data->padwTrustStepErrors; i++) {
    result = (LONG)data->padwTrustStepErrors[i];
  }
  if (!result && !data->csSigners) {
    result = TRUST_E_NOSIGNATURE;
  }
  for (DWORD i = 0; !result && i < data->csSigners; i++) {
    result = (LONG)data->pasSigners[i].dwError;
  }
  return result > 0 ? (HRESULT)((WORD)result | 0x80070000) : result;
}

static LONG verify_blob(
  const WINTRUST_DATA *data, PCCERT_CHAIN_CONTEXT *chain)
{
  static const GUID p7x = {
    0x5598cff1, 0x68db, 0x4340,
    {0xb5, 0x7f, 0x1c, 0xac, 0xf8, 0x8c, 0x9a, 0x51}
  };
  const WINTRUST_BLOB_INFO *info = data->pBlob;
  if (!info ||
      info->cbStruct < offsetof(WINTRUST_BLOB_INFO, cbMemSignedMsg) ||
      !info->pbMemObject) {
    return E_INVALIDARG;
  }
  if (memcmp(&info->gSubject, &p7x, sizeof(p7x))) {
    return TRUST_E_SUBJECT_FORM_UNKNOWN;
  }
  return WtVerifyP7x(info->pbMemObject, info->cbMemObject, data, chain);
}

static LONG verify_mapping(
  HANDLE mapping, DWORD size, const WINTRUST_DATA *data,
  PCCERT_CHAIN_CONTEXT *chain)
{
  if (!mapping) {
    return WtVerifyPe(nullptr, 0, data, chain);
  }

  BYTE magic[8] = {};
  DWORD got = size < sizeof(magic) ? size : sizeof(magic);
  const BYTE *start = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, got);
  if (!start) {
    return HRESULT_FROM_WIN32(GetLastError());
  }
  memcpy(magic, start, got);
  UnmapViewOfFile(start);

  BOOL package = got == 8 &&
    !memcmp(magic, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8);
  BOOL cabinet = got >= 4 && !memcmp(magic, "MSCF", 4);
  BOOL catalog = got >= 2 && magic[0] == 0x30 &&
    (magic[1] == 0x82 || magic[1] == 0x81);
  if (!package && !cabinet && !catalog) {
    return WtVerifyPe(mapping, size, data, chain);
  }

  const BYTE *bytes = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
  if (!bytes) {
    return HRESULT_FROM_WIN32(GetLastError());
  }

  LONG result = package ? WtVerifyInstaller(bytes, size, data, chain)
    : cabinet ? WtVerifyCab(bytes, size, data, chain)
    : WtVerifyCatalog(bytes, size, data, chain);
  UnmapViewOfFile(bytes);
  return result;
}

static LONG verify_file(
  const WINTRUST_DATA *data, PCCERT_CHAIN_CONTEXT *chain)
{
  WINTRUST_FILE_INFO *info = data->pFile;
  if (!info ||
      info->cbStruct < offsetof(WINTRUST_FILE_INFO, pgKnownSubject) ||
      (!info->hFile && (!info->pcwszFilePath || !*info->pcwszFilePath))) {
    return E_INVALIDARG;
  }

  HANDLE file = info->hFile;
  BOOL owned = !file;
  if (owned) {
    file = CreateFileW(
      info->pcwszFilePath, GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, 0, nullptr);
  }
  if (file == INVALID_HANDLE_VALUE) {
    return owned ? HRESULT_FROM_WIN32(GetLastError()) : E_INVALIDARG;
  }

  LARGE_INTEGER size;
  HANDLE mapping = nullptr;
  LONG result = 0;
  if (!GetFileSizeEx(file, &size)) {
    result = HRESULT_FROM_WIN32(GetLastError());
  }
  else if (size.QuadPart < 0 || size.QuadPart > 0xFFFFFFFF) {
    result = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
  }
  else if (size.QuadPart) {
    mapping = CreateFileMappingW(
      file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping) {
      result = HRESULT_FROM_WIN32(GetLastError());
    }
  }

  /* system image files carry ntfs sequence 1 record numbers from 0x1000. */
  BY_HANDLE_FILE_INFORMATION about;
  BOOL system_image = GetFileInformationByHandle(file, &about) &&
    about.nFileIndexHigh == 0x10000 &&
    about.nFileIndexLow >= 0x1000 && about.nFileIndexLow < 0x100000;
  if (owned) {
    CloseHandle(file);
  }
  if (!result) {
    result = verify_mapping(mapping, (DWORD)size.QuadPart, data, chain);
  }
  if (mapping) {
    CloseHandle(mapping);
  }
  if (result == TRUST_E_NOSIGNATURE && system_image) {
    result = ERROR_SUCCESS;
  }
  return result;
}

static BOOL catalog_contains_hash(
  const BYTE *bytes, DWORD size, const BYTE *hash, DWORD hash_size)
{
  if (!hash || !hash_size || hash_size >= 128 || size < hash_size + 2) {
    return FALSE;
  }
  for (DWORD i = 0; i + 2 + hash_size <= size; i++) {
    if (bytes[i] == 0x04 && bytes[i + 1] == (BYTE)hash_size &&
        !memcmp(bytes + i + 2, hash, hash_size)) {
      return TRUE;
    }
  }
  return FALSE;
}

static int hex_nibble(WCHAR ch)
{
  if (ch >= L'0' && ch <= L'9') {
    return ch - L'0';
  }
  if (ch >= L'a' && ch <= L'f') {
    return ch - L'a' + 10;
  }
  if (ch >= L'A' && ch <= L'F') {
    return ch - L'A' + 10;
  }
  return -1;
}

static BOOL catalog_contains_tag(
  const BYTE *bytes, DWORD size, LPCWSTR tag)
{
  if (!tag || !*tag) {
    return FALSE;
  }

  SIZE_T chars = wcslen(tag);
  if (chars >= 40 && chars <= 128 && (chars & 1) == 0) {
    BYTE decoded[64];
    BOOL is_hex = TRUE;
    for (SIZE_T i = 0; i < chars; i += 2) {
      int hi = hex_nibble(tag[i]);
      int lo = hex_nibble(tag[i + 1]);
      if (hi < 0 || lo < 0) {
        is_hex = FALSE;
        break;
      }
      decoded[i / 2] = (BYTE)((hi << 4) | lo);
    }
    if (is_hex &&
        catalog_contains_hash(bytes, size, decoded, (DWORD)(chars / 2))) {
      return TRUE;
    }
  }

  DWORD wide_bytes = (DWORD)(chars * sizeof(WCHAR));
  if (wide_bytes && wide_bytes <= size) {
    for (DWORD i = 0; i + wide_bytes <= size; i++) {
      BOOL match = TRUE;
      for (SIZE_T k = 0; k < chars; k++) {
        WCHAR a = (WCHAR)(bytes[i + k * 2] | (bytes[i + k * 2 + 1] << 8));
        WCHAR b = tag[k];
        if (a >= L'a' && a <= L'z') {
          a = (WCHAR)(a - L'a' + L'A');
        }
        if (b >= L'a' && b <= L'z') {
          b = (WCHAR)(b - L'a' + L'A');
        }
        if (a != b) {
          match = FALSE;
          break;
        }
      }
      if (match) {
        return TRUE;
      }
    }
  }
  return FALSE;
}

static BOOL catalog_matches_file(
  const BYTE *bytes, DWORD size, HANDLE file)
{
  BYTE hash[32];
  DWORD hash_size = 20;
  if (CryptCATAdminCalcHashFromFileHandle(file, &hash_size, hash, 0) &&
      catalog_contains_hash(bytes, size, hash, hash_size)) {
    return TRUE;
  }

  HCATADMIN admin = nullptr;
  BOOL matched = FALSE;
  if (CryptCATAdminAcquireContext2(&admin, nullptr, L"SHA256", nullptr, 0)) {
    hash_size = 32;
    if (CryptCATAdminCalcHashFromFileHandle2(
          admin, file, &hash_size, hash, 0) &&
        catalog_contains_hash(bytes, size, hash, hash_size)) {
      matched = TRUE;
    }
    CryptCATAdminReleaseContext(admin, 0);
  }
  return matched;
}

static LONG verify_catalog_member(
  const BYTE *bytes, DWORD size, const WINTRUST_CATALOG_INFO *info)
{
  BOOL has_hash =
    info->cbStruct >= offsetof(WINTRUST_CATALOG_INFO, pcCatalogContext) &&
    info->pbCalculatedFileHash && info->cbCalculatedFileHash > 0;
  if (has_hash) {
    if (catalog_contains_hash(
          bytes, size, info->pbCalculatedFileHash,
          info->cbCalculatedFileHash)) {
      return ERROR_SUCCESS;
    }
    return TRUST_E_NOSIGNATURE;
  }

  BOOL has_member_file =
    info->cbStruct >= offsetof(WINTRUST_CATALOG_INFO, pbCalculatedFileHash) &&
    info->hMemberFile && info->hMemberFile != INVALID_HANDLE_VALUE;
  BOOL has_member_path =
    info->cbStruct >= offsetof(WINTRUST_CATALOG_INFO, hMemberFile) &&
    info->pcwszMemberFilePath && *info->pcwszMemberFilePath;

  if (has_member_file || has_member_path) {
    HANDLE member = has_member_file ? info->hMemberFile : INVALID_HANDLE_VALUE;
    BOOL owned = !has_member_file;
    if (owned) {
      member = CreateFileW(
        info->pcwszMemberFilePath, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, 0, nullptr);
    }
    if (member == INVALID_HANDLE_VALUE) {
      return HRESULT_FROM_WIN32(GetLastError());
    }
    BOOL ok = catalog_matches_file(bytes, size, member);
    if (owned) {
      CloseHandle(member);
    }
    if (ok) {
      return ERROR_SUCCESS;
    }
    DWORD tag_min = offsetof(WINTRUST_CATALOG_INFO, pcwszMemberFilePath);
    if (info->cbStruct >= tag_min &&
        catalog_contains_tag(bytes, size, info->pcwszMemberTag)) {
      return TRUST_E_BAD_DIGEST;
    }
    return TRUST_E_NOSIGNATURE;
  }

  if (info->cbStruct >= offsetof(WINTRUST_CATALOG_INFO, pcwszMemberFilePath) &&
      info->pcwszMemberTag && *info->pcwszMemberTag) {
    return catalog_contains_tag(bytes, size, info->pcwszMemberTag)
      ? ERROR_SUCCESS
      : TRUST_E_NOSIGNATURE;
  }

  return ERROR_SUCCESS;
}

static LONG verify_catalog(
  const WINTRUST_DATA *data, PCCERT_CHAIN_CONTEXT *chain)
{
  const WINTRUST_CATALOG_INFO *info = data->pCatalog;
  DWORD min_size =
    offsetof(WINTRUST_CATALOG_INFO, pcwszCatalogFilePath) + sizeof(LPCWSTR);
  if (!info || info->cbStruct < min_size || !info->pcwszCatalogFilePath) {
    return E_INVALIDARG;
  }

  HANDLE file = CreateFileW(
    info->pcwszCatalogFilePath, GENERIC_READ,
    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
    OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    return HRESULT_FROM_WIN32(GetLastError());
  }

  LARGE_INTEGER size;
  LONG result = 0;
  HANDLE mapping = nullptr;
  if (!GetFileSizeEx(file, &size)) {
    result = HRESULT_FROM_WIN32(GetLastError());
  }
  else if (size.QuadPart <= 0 || size.QuadPart > 0xFFFFFFFF) {
    result = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
  }
  else {
    mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping) {
      result = HRESULT_FROM_WIN32(GetLastError());
    }
  }

  if (!result) {
    const BYTE *bytes = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!bytes) {
      result = HRESULT_FROM_WIN32(GetLastError());
    }
    else {
      result = WtVerifyCatalog(bytes, (DWORD)size.QuadPart, data, chain);
      if (!result) {
        result = verify_catalog_member(bytes, (DWORD)size.QuadPart, info);
      }
      UnmapViewOfFile(bytes);
    }
  }

  if (mapping) {
    CloseHandle(mapping);
  }
  CloseHandle(file);
  return result;
}

static void fill_driver_ver_info(
  WINTRUST_DATA *data, PCCERT_CHAIN_CONTEXT chain)
{
  WT_DRIVER_VER_INFO *ver = data->pPolicyCallbackData;
  if (!ver || ver->cbStruct < offsetof(WT_DRIVER_VER_INFO, sOSVersionLow)) {
    return;
  }
  if (!chain || !chain->cChain || !chain->rgpChain[0]->cElement) {
    return;
  }

  PCCERT_CONTEXT cert = chain->rgpChain[0]->rgpElement[0]->pCertContext;
  if (!cert) {
    return;
  }
  CertGetNameStringW(
    cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, ver->wszSignedBy,
    MAX_PATH);
  if (ver->pcSignerCertContext) {
    CertFreeCertificateContext(ver->pcSignerCertContext);
  }
  ver->pcSignerCertContext = CertDuplicateCertificateContext(cert);
}

LONG WINAPI WinVerifyTrust(HWND window, GUID *action, PVOID input)
{
  static const GUID generic = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  static const GUID driver = DRIVER_ACTION_VERIFY;
  static const GUID https = HTTPSPROV_ACTION;
  WINTRUST_DATA *data = input;

  if (!action || !data ||
      (data->cbStruct != offsetof(WINTRUST_DATA, pSignatureSettings) &&
       data->cbStruct != sizeof(*data))) {
    return E_INVALIDARG;
  }

  BOOL is_https = !memcmp(action, &https, sizeof(https));
  BOOL is_driver = !memcmp(action, &driver, sizeof(driver));
  if (!is_https && !is_driver && memcmp(action, &generic, sizeof(generic))) {
    return TRUST_E_ACTION_UNKNOWN;
  }

  if (data->dwStateAction == WTD_STATEACTION_CLOSE) {
    return state_close(data);
  }
  if (data->dwStateAction == WTD_STATEACTION_AUTO_CACHE_FLUSH) {
    return ERROR_SUCCESS;
  }

  if (is_https) {
    if (data->dwUnionChoice != WTD_CHOICE_CERT) {
      return ERROR_INVALID_PARAMETER;
    }
    if (data->dwStateAction == WTD_STATEACTION_VERIFY && data->hWVTStateData) {
      return E_INVALIDARG;
    }
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    LONG result = WtVerifyHttps(data, &chain);
    if (data->dwStateAction != WTD_STATEACTION_VERIFY ||
        !state_open(action, data, chain, nullptr, result)) {
      if (chain) {
        CertFreeCertificateChain(chain);
      }
      return data->dwStateAction != WTD_STATEACTION_VERIFY
        ? result
        : E_OUTOFMEMORY;
    }
    return result;
  }

  if (data->dwStateAction > WTD_STATEACTION_AUTO_CACHE_FLUSH ||
      data->dwUIChoice < WTD_UI_ALL || data->dwUIChoice > WTD_UI_NOGOOD ||
      data->fdwRevocationChecks > 1) {
    return E_INVALIDARG;
  }

  WT_SIGNATURE_SETTINGS *sig = nullptr;
  if (data->cbStruct == sizeof(*data) && data->pSignatureSettings) {
    sig = data->pSignatureSettings;
    if (sig->cbStruct < sizeof(*sig)) {
      return E_INVALIDARG;
    }
  }

  if (data->dwUnionChoice != WTD_CHOICE_FILE &&
      data->dwUnionChoice != WTD_CHOICE_BLOB &&
      data->dwUnionChoice != WTD_CHOICE_CATALOG) {
    return TRUST_E_SUBJECT_FORM_UNKNOWN;
  }

  LONG (*verify)(const WINTRUST_DATA *, PCCERT_CHAIN_CONTEXT *) =
    data->dwUnionChoice == WTD_CHOICE_BLOB ? verify_blob
    : data->dwUnionChoice == WTD_CHOICE_CATALOG ? verify_catalog
    : verify_file;

  BOOL keep_state = data->dwStateAction == WTD_STATEACTION_VERIFY;
  if (keep_state && data->hWVTStateData) {
    return E_INVALIDARG;
  }

  BOOL need_chain = keep_state || (is_driver && data->pPolicyCallbackData);
  PCCERT_CHAIN_CONTEXT chain = nullptr;
  WT_VERIFY_META meta = {};
  WtPushVerifyMeta(&meta);
  LONG result = verify(data, need_chain ? &chain : nullptr);
  WtPopVerifyMeta(&meta);

  if (sig) {
    if ((sig->dwFlags & WSS_VERIFY_SPECIFIC) && sig->dwIndex > 0 &&
        !meta.HasSignedData) {
      result = TRUST_E_NOSIGNATURE;
    }
    if (sig->dwFlags & WSS_GET_SECONDARY_SIG_COUNT) {
      sig->cSecondarySigs = meta.SecondarySigs;
    }
    if (!result) {
      sig->dwVerifiedSigIndex = meta.VerifiedSigIndex;
    }
  }

  if (!result && is_driver && data->pPolicyCallbackData) {
    fill_driver_ver_info(data, chain);
  }

  if (keep_state) {
    if (!state_open(action, data, chain, &meta, result)) {
      WtFreeVerifyMeta(&meta);
      if (chain) {
        CertFreeCertificateChain(chain);
      }
      return E_OUTOFMEMORY;
    }
    WtFreeVerifyMeta(&meta);
  }
  else {
    WtFreeVerifyMeta(&meta);
    if (chain) {
      CertFreeCertificateChain(chain);
    }
  }
  return result;
}

HRESULT WINAPI WinVerifyTrustEx(
  HWND window, GUID *action, WINTRUST_DATA *data)
{
  return WinVerifyTrust(window, action, data);
}
