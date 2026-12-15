#define SLAPI
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/slpublic.h>

#define SLC_HANDLE_MAGIC 0x534C4331u

typedef struct SLC_CONTEXT {
  ULONG Magic;
} SLC_CONTEXT;

static const SLID g_windows_app_id = {
  0x55C92734u, 0xD682u, 0x4D71u,
  {0x98u, 0x3Eu, 0xD6u, 0xECu, 0x3Fu, 0x16u, 0x05u, 0x9Fu},
};

static const SLID g_pro_sku_id = {
  0x4DE7CB65u, 0xCDF1u, 0x4DE9u,
  {0x8Au, 0xE8u, 0xE3u, 0xCCu, 0xE2u, 0x7Bu, 0x9Fu, 0x2Cu},
};

static const SLID g_core_sku_id = {
  0x2B1F36BBu, 0xC1CDu, 0x4306u,
  {0xBFu, 0x5Cu, 0xA0u, 0x36u, 0x7Cu, 0x2Du, 0x97u, 0xD8u},
};

static const SLID g_pro_pkey_id = {
  0x2DE67392u, 0xB7A7u, 0x462Au,
  {0xB1u, 0xCAu, 0x10u, 0x8Du, 0xD1u, 0x89u, 0xF5u, 0x88u},
};

static const SLID g_core_pkey_id = {
  0x58E97C99u, 0xF377u, 0x4EF1u,
  {0x81u, 0xD5u, 0x4Au, 0xD5u, 0x52u, 0x2Bu, 0x5Fu, 0xD8u},
};

static const WCHAR g_cv_key[] =
  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
static const WCHAR g_slp_key[] =
  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\"
  L"SoftwareLicensingProduct";
static const WCHAR g_sls_key[] =
  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\"
  L"SoftwareLicensingService";
static const WCHAR g_spp_key[] =
  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\"
  L"SoftwareProtectionPlatform";

static BOOL guid_eq(const SLID *a, const SLID *b)
{
  return a && b && memcmp(a, b, sizeof(SLID)) == 0;
}

static BOOL read_reg_sz(
  PCWSTR subkey,
  PCWSTR name,
  WCHAR *out,
  DWORD cap
)
{
  if (!out || !cap) {
    return FALSE;
  }
  out[0] = 0;

  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, subkey, 0, KEY_READ, &key) != 0) {
    return FALSE;
  }

  DWORD type = 0;
  DWORD size = (cap - 1) * sizeof(WCHAR);
  LSTATUS rc = RegQueryValueExW(key, name, nullptr, &type, (LPBYTE)out, &size);
  RegCloseKey(key);
  if (rc != 0 || (type != REG_SZ && type != REG_EXPAND_SZ)) {
    out[0] = 0;
    return FALSE;
  }

  DWORD chars = size / sizeof(WCHAR);
  if (chars >= cap) {
    chars = cap - 1;
  }
  out[chars] = 0;
  return out[0] != 0;
}

static BOOL read_reg_dword(PCWSTR subkey, PCWSTR name, DWORD *out)
{
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, subkey, 0, KEY_READ, &key) != 0) {
    return FALSE;
  }

  DWORD type = 0;
  DWORD val = 0;
  DWORD size = sizeof(val);
  LSTATUS rc = RegQueryValueExW(key, name, nullptr, &type, (LPBYTE)&val, &size);
  RegCloseKey(key);
  if (rc != 0 || type != REG_DWORD || size != sizeof(val)) {
    return FALSE;
  }

  *out = val;
  return TRUE;
}

static BOOL is_core_edition(void)
{
  WCHAR ed[64];
  return read_reg_sz(g_cv_key, L"EditionID", ed, RTL_NUMBER_OF(ed)) &&
    _wcsicmp(ed, L"Core") == 0;
}

static const SLID *active_sku_id(void)
{
  return is_core_edition() ? &g_core_sku_id : &g_pro_sku_id;
}

static const SLID *active_pkey_id(void)
{
  return is_core_edition() ? &g_core_pkey_id : &g_pro_pkey_id;
}

static BOOL handle_valid(HSLC handle)
{
  const SLC_CONTEXT *ctx = (const SLC_CONTEXT *)handle;
  return ctx && ctx->Magic == SLC_HANDLE_MAGIC;
}

static HRESULT copy_out_bytes(
  SLDATATYPE type,
  const void *src,
  UINT size,
  SLDATATYPE *out_type,
  UINT *out_size,
  PBYTE *out_buf
)
{
  BYTE *buf = (BYTE *)LocalAlloc(LMEM_FIXED, size ? size : 1);
  if (!buf) {
    return E_OUTOFMEMORY;
  }

  if (size) {
    memcpy(buf, src, size);
  }
  if (out_type) {
    *out_type = type;
  }
  *out_size = size;
  *out_buf = buf;
  return S_OK;
}

static HRESULT copy_out_sz(
  PCWSTR text,
  SLDATATYPE *out_type,
  UINT *out_size,
  PBYTE *out_buf
)
{
  UINT bytes = (UINT)(wcslen(text) + 1) * sizeof(WCHAR);
  return copy_out_bytes(SL_DATA_SZ, text, bytes, out_type, out_size, out_buf);
}

static HRESULT copy_out_dword(
  DWORD value,
  SLDATATYPE *out_type,
  UINT *out_size,
  PBYTE *out_buf
)
{
  return copy_out_bytes(
    SL_DATA_DWORD, &value, sizeof(value), out_type, out_size, out_buf
  );
}

static HRESULT query_kernel_license(
  PCWSTR name,
  SLDATATYPE *out_type,
  UINT *out_size,
  PBYTE *out_buf
)
{
  UNICODE_STRING u;
  RtlInitUnicodeString(&u, name);

  ULONG type = 0;
  ULONG needed = 0;
  NTSTATUS st = NtQueryLicenseValue(&u, &type, nullptr, 0, &needed);
  if (st == STATUS_OBJECT_NAME_NOT_FOUND) {
    return SL_E_VALUE_NOT_FOUND;
  }
  if (st != STATUS_BUFFER_TOO_SMALL && !NT_SUCCESS(st)) {
    return SL_E_VALUE_NOT_FOUND;
  }

  BYTE *buf = (BYTE *)LocalAlloc(LMEM_FIXED, needed ? needed : 1);
  if (!buf) {
    return E_OUTOFMEMORY;
  }

  st = NtQueryLicenseValue(&u, &type, buf, needed, &needed);
  if (!NT_SUCCESS(st)) {
    LocalFree(buf);
    return SL_E_VALUE_NOT_FOUND;
  }

  if (out_type) {
    *out_type = (SLDATATYPE)type;
  }
  *out_size = needed;
  *out_buf = buf;
  return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}

HRESULT WINAPI SLOpen(HSLC *phSLC)
{
  if (!phSLC) {
    return E_INVALIDARG;
  }
  *phSLC = nullptr;

  SLC_CONTEXT *ctx = (SLC_CONTEXT *)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*ctx)
  );
  if (!ctx) {
    return E_OUTOFMEMORY;
  }

  ctx->Magic = SLC_HANDLE_MAGIC;
  *phSLC = ctx;
  return S_OK;
}

HRESULT WINAPI SLClose(HSLC hSLC)
{
  if (!handle_valid(hSLC)) {
    return E_INVALIDARG;
  }

  SLC_CONTEXT *ctx = (SLC_CONTEXT *)hSLC;
  ctx->Magic = 0;
  HeapFree(GetProcessHeap(), 0, ctx);
  return S_OK;
}

HRESULT WINAPI SLGetWindowsInformation(
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
)
{
  if (!pwszValueName || !pwszValueName[0] || !pcbValue || !ppbValue) {
    return E_INVALIDARG;
  }
  *pcbValue = 0;
  *ppbValue = nullptr;

  HRESULT hr = query_kernel_license(
    pwszValueName, peDataType, pcbValue, ppbValue
  );
  if (SUCCEEDED(hr) || hr == E_OUTOFMEMORY) {
    return hr;
  }

  WCHAR text[256];
  if (_wcsicmp(pwszValueName, L"EditionID") == 0) {
    if (!read_reg_sz(g_cv_key, L"EditionID", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"Professional");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"ProductName") == 0) {
    if (!read_reg_sz(g_cv_key, L"ProductName", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, is_core_edition() ? L"Windows 10 Home" : L"Windows 10 Pro");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"ProductKeyChannel") == 0) {
    if (!read_reg_sz(
          g_slp_key, L"ProductKeyChannel", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"Retail");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"PartialProductKey") == 0) {
    if (!read_reg_sz(
          g_slp_key, L"PartialProductKey", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, is_core_edition() ? L"8HVX7" : L"3V66T");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"Description") == 0) {
    if (!read_reg_sz(g_slp_key, L"Description", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"Windows(R) Operating System, RETAIL channel");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"Security-SPP-GenuineLocalStatus") == 0) {
    return copy_out_dword(1u, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"License-Status") == 0) {
    return copy_out_dword(
      SL_LICENSING_STATUS_LICENSED, peDataType, pcbValue, ppbValue
    );
  }

  return SL_E_VALUE_NOT_FOUND;
}

HRESULT WINAPI SLGetWindowsInformationDWORD(
  PCWSTR pwszValueName,
  DWORD *pdwValue
)
{
  if (!pwszValueName || !pwszValueName[0] || !pdwValue) {
    return E_INVALIDARG;
  }

  SLDATATYPE type = SL_DATA_NONE;
  UINT size = 0;
  PBYTE buf = nullptr;
  HRESULT hr = SLGetWindowsInformation(pwszValueName, &type, &size, &buf);
  if (FAILED(hr)) {
    return hr;
  }

  if (type != SL_DATA_DWORD || size != sizeof(DWORD)) {
    LocalFree(buf);
    return SL_E_DATATYPE_MISMATCHED;
  }

  *pdwValue = *(const DWORD *)buf;
  LocalFree(buf);
  return S_OK;
}

HRESULT WINAPI SLIsWindowsGenuineLocal(SL_GENUINE_STATE *pGenuineState)
{
  if (!pGenuineState) {
    return E_INVALIDARG;
  }

  *pGenuineState = SL_GEN_STATE_IS_GENUINE;
  return S_OK;
}

HRESULT WINAPI SLIsGenuineLocal(
  const SLID *pAppId,
  SL_GENUINE_STATE *pGenuineState,
  SL_NONGENUINE_UI_OPTIONS *pUIOptions
)
{
  if (!pAppId || !pGenuineState) {
    return E_INVALIDARG;
  }
  if (pUIOptions && pUIOptions->cbSize != sizeof(*pUIOptions)) {
    return E_INVALIDARG;
  }
  if (!guid_eq(pAppId, &g_windows_app_id)) {
    *pGenuineState = SL_GEN_STATE_INVALID_LICENSE;
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }

  *pGenuineState = SL_GEN_STATE_IS_GENUINE;
  return S_OK;
}

HRESULT WINAPI SLIsGenuineLocalEx(
  const SLID *pAppId,
  const SLID *pSkuId,
  SL_GENUINE_STATE *pGenuineState
)
{
  if (!pAppId || !pGenuineState) {
    return E_INVALIDARG;
  }
  if (!guid_eq(pAppId, &g_windows_app_id)) {
    *pGenuineState = SL_GEN_STATE_INVALID_LICENSE;
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }
  if (pSkuId && !guid_eq(pSkuId, active_sku_id())) {
    *pGenuineState = SL_GEN_STATE_INVALID_LICENSE;
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }

  *pGenuineState = SL_GEN_STATE_IS_GENUINE;
  return S_OK;
}

HRESULT WINAPI SLGetLicensingStatusInformation(
  HSLC hSLC,
  const SLID *pAppID,
  const SLID *pProductSkuId,
  PCWSTR pwszRightName,
  UINT *pnStatusCount,
  SL_LICENSING_STATUS **ppLicensingStatus
)
{
  if (!handle_valid(hSLC) || !pnStatusCount || !ppLicensingStatus) {
    return E_INVALIDARG;
  }
  *pnStatusCount = 0;
  *ppLicensingStatus = nullptr;

  if (pAppID && !guid_eq(pAppID, &g_windows_app_id)) {
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }

  const SLID *sku = active_sku_id();
  if (pProductSkuId && !guid_eq(pProductSkuId, sku)) {
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }

  SL_LICENSING_STATUS *status = (SL_LICENSING_STATUS *)LocalAlloc(
    LMEM_FIXED | LMEM_ZEROINIT, sizeof(*status)
  );
  if (!status) {
    return E_OUTOFMEMORY;
  }

  status->SkuId = *sku;
  status->eStatus = SL_LICENSING_STATUS_LICENSED;
  status->dwGraceTime = 0;
  status->dwTotalGraceDays = 0;
  status->hrReason = S_OK;
  status->qwValidityExpiration = 0;

  *pnStatusCount = 1;
  *ppLicensingStatus = status;
  return S_OK;
}

HRESULT WINAPI SLGetProductSkuInformation(
  HSLC hSLC,
  const SLID *pProductSkuId,
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
)
{
  if (!handle_valid(hSLC) || !pProductSkuId || !pwszValueName ||
      !pwszValueName[0] || !pcbValue || !ppbValue) {
    return E_INVALIDARG;
  }
  *pcbValue = 0;
  *ppbValue = nullptr;

  if (!guid_eq(pProductSkuId, active_sku_id())) {
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }

  WCHAR text[256];
  if (_wcsicmp(pwszValueName, L"Name") == 0) {
    if (!read_reg_sz(g_slp_key, L"Name", text, RTL_NUMBER_OF(text))) {
      wcscpy(
        text,
        is_core_edition()
          ? L"Windows(R), Core edition"
          : L"Windows(R), Professional edition"
      );
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"Description") == 0) {
    if (!read_reg_sz(g_slp_key, L"Description", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"Windows(R) Operating System, RETAIL channel");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"PartialProductKey") == 0) {
    if (!read_reg_sz(
          g_slp_key, L"PartialProductKey", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"3V66T");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"ProductKeyChannel") == 0) {
    if (!read_reg_sz(
          g_slp_key, L"ProductKeyChannel", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"Retail");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"LicenseFamily") == 0 ||
      _wcsicmp(pwszValueName, L"EditionID") == 0) {
    if (!read_reg_sz(g_cv_key, L"EditionID", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"Professional");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"LicenseStatus") == 0) {
    return copy_out_dword(
      SL_LICENSING_STATUS_LICENSED, peDataType, pcbValue, ppbValue
    );
  }

  if (_wcsicmp(pwszValueName, L"GenuineStatus") == 0) {
    return copy_out_dword(
      SL_GEN_STATE_IS_GENUINE, peDataType, pcbValue, ppbValue
    );
  }

  if (_wcsicmp(pwszValueName, L"UXDifferentiator") == 0) {
    return copy_out_sz(L"RETAIL", peDataType, pcbValue, ppbValue);
  }

  return SL_E_VALUE_NOT_FOUND;
}

HRESULT WINAPI SLGetApplicationInformation(
  HSLC hSLC,
  const SLID *pApplicationId,
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
)
{
  if (!handle_valid(hSLC) || !pApplicationId || !pwszValueName ||
      !pwszValueName[0] || !pcbValue || !ppbValue) {
    return E_INVALIDARG;
  }
  *pcbValue = 0;
  *ppbValue = nullptr;

  if (!guid_eq(pApplicationId, &g_windows_app_id)) {
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }

  return SLGetWindowsInformation(pwszValueName, peDataType, pcbValue, ppbValue);
}

HRESULT WINAPI SLGetServiceInformation(
  HSLC hSLC,
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
)
{
  if (!handle_valid(hSLC) || !pwszValueName || !pwszValueName[0] ||
      !pcbValue || !ppbValue) {
    return E_INVALIDARG;
  }
  *pcbValue = 0;
  *ppbValue = nullptr;

  WCHAR text[256];
  if (_wcsicmp(pwszValueName, L"Version") == 0) {
    if (!read_reg_sz(g_sls_key, L"Version", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"10.0.26300.9457");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  DWORD val = 0;
  if (_wcsicmp(pwszValueName, L"VLActivationInterval") == 0) {
    if (!read_reg_dword(g_spp_key, L"VLActivationInterval", &val)) {
      val = 120u;
    }
    return copy_out_dword(val, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"VLRenewalInterval") == 0) {
    if (!read_reg_dword(g_spp_key, L"VLRenewalInterval", &val)) {
      val = 10080u;
    }
    return copy_out_dword(val, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"RemainingWindowsReArmCount") == 0) {
    if (!read_reg_dword(g_sls_key, L"RemainingWindowsReArmCount", &val)) {
      val = 1001u;
    }
    return copy_out_dword(val, peDataType, pcbValue, ppbValue);
  }

  return SL_E_VALUE_NOT_FOUND;
}

HRESULT WINAPI SLGetSLIDList(
  HSLC hSLC,
  SLIDTYPE eQueryIdType,
  const SLID *pQueryId,
  SLIDTYPE eReturnIdType,
  UINT *pnReturnIds,
  SLID **ppReturnIds
)
{
  if (!handle_valid(hSLC) || !pnReturnIds || !ppReturnIds) {
    return E_INVALIDARG;
  }
  *pnReturnIds = 0;
  *ppReturnIds = nullptr;

  if (eQueryIdType == SL_ID_APPLICATION && pQueryId &&
      !guid_eq(pQueryId, &g_windows_app_id)) {
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }

  const SLID *result = nullptr;
  switch (eReturnIdType) {
    case SL_ID_APPLICATION:
      result = &g_windows_app_id;
      break;
    case SL_ID_PRODUCT_SKU:
      result = active_sku_id();
      break;
    case SL_ID_PKEY:
      result = active_pkey_id();
      break;
    default:
      return SL_E_NOT_SUPPORTED;
  }

  SLID *list = (SLID *)LocalAlloc(LMEM_FIXED, sizeof(*list));
  if (!list) {
    return E_OUTOFMEMORY;
  }

  *list = *result;
  *pnReturnIds = 1;
  *ppReturnIds = list;
  return S_OK;
}

HRESULT WINAPI SLGetInstalledProductKeyIds(
  HSLC hSLC,
  const SLID *pProductSkuId,
  UINT *pnProductKeyIds,
  SLID **ppProductKeyIds
)
{
  if (!handle_valid(hSLC) || !pnProductKeyIds || !ppProductKeyIds) {
    return E_INVALIDARG;
  }
  *pnProductKeyIds = 0;
  *ppProductKeyIds = nullptr;

  if (pProductSkuId && !guid_eq(pProductSkuId, active_sku_id())) {
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }

  SLID *list = (SLID *)LocalAlloc(LMEM_FIXED, sizeof(*list));
  if (!list) {
    return E_OUTOFMEMORY;
  }

  *list = *active_pkey_id();
  *pnProductKeyIds = 1;
  *ppProductKeyIds = list;
  return S_OK;
}

HRESULT WINAPI SLGetPKeyInformation(
  HSLC hSLC,
  const SLID *pPKeyId,
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
)
{
  if (!handle_valid(hSLC) || !pPKeyId || !pwszValueName ||
      !pwszValueName[0] || !pcbValue || !ppbValue) {
    return E_INVALIDARG;
  }
  *pcbValue = 0;
  *ppbValue = nullptr;

  if (!guid_eq(pPKeyId, active_pkey_id())) {
    return SL_E_PRODUCT_SKU_NOT_INSTALLED;
  }

  WCHAR text[256];
  if (_wcsicmp(pwszValueName, L"Channel") == 0 ||
      _wcsicmp(pwszValueName, L"ProductKeyChannel") == 0) {
    if (!read_reg_sz(
          g_slp_key, L"ProductKeyChannel", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"Retail");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"PartialProductKey") == 0) {
    if (!read_reg_sz(
          g_slp_key, L"PartialProductKey", text, RTL_NUMBER_OF(text))) {
      wcscpy(text, L"3V66T");
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  if (_wcsicmp(pwszValueName, L"DigitalPID") == 0 ||
      _wcsicmp(pwszValueName, L"ProductKeyID") == 0) {
    if (!read_reg_sz(g_cv_key, L"ProductId", text, RTL_NUMBER_OF(text))) {
      return SL_E_VALUE_NOT_FOUND;
    }
    return copy_out_sz(text, peDataType, pcbValue, ppbValue);
  }

  return SL_E_VALUE_NOT_FOUND;
}

HRESULT WINAPI SLFireEvent(
  HSLC hSLC,
  PCWSTR pwszEventId,
  const SLID *pApplicationId
)
{
  if (!handle_valid(hSLC) || !pwszEventId || !pwszEventId[0]) {
    return E_INVALIDARG;
  }
  return S_OK;
}
