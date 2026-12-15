#ifndef MIME_WIN32_SLPUBLIC_H
#define MIME_WIN32_SLPUBLIC_H

#include <mime/win32/winbase.h>

#ifndef SLAPI
#define SLAPI DECLSPEC_IMPORT
#endif

typedef GUID SLID;
typedef PVOID HSLC;

#define SL_E_INVALID_HANDLE ((HRESULT)0xC004F00CL)
#define SL_E_VALUE_NOT_FOUND ((HRESULT)0xC004F012L)
#define SL_E_RIGHT_NOT_GRANTED ((HRESULT)0xC004F013L)
#define SL_E_LICENSE_NOT_INSTALLED ((HRESULT)0xC004F014L)
#define SL_E_PRODUCT_SKU_NOT_INSTALLED ((HRESULT)0xC004F015L)
#define SL_E_NOT_SUPPORTED ((HRESULT)0xC004F016L)
#define SL_E_DATATYPE_MISMATCHED ((HRESULT)0xC004F01EL)

typedef enum _tagSLDATATYPE {
  SL_DATA_NONE = REG_NONE,
  SL_DATA_SZ = REG_SZ,
  SL_DATA_DWORD = REG_DWORD,
  SL_DATA_BINARY = REG_BINARY,
  SL_DATA_MULTI_SZ = REG_MULTI_SZ,
  SL_DATA_SUM = 100,
} SLDATATYPE;

typedef enum _tagSLIDTYPE {
  SL_ID_APPLICATION = 0,
  SL_ID_PRODUCT_SKU = 1,
  SL_ID_LICENSE_FILE = 2,
  SL_ID_LICENSE = 3,
  SL_ID_PKEY = 4,
  SL_ID_ALL_LICENSES = 5,
  SL_ID_ALL_LICENSE_FILES = 6,
  SL_ID_STORE_TOKEN = 7,
  SL_ID_LAST = 8,
} SLIDTYPE;

typedef enum _tagSLLICENSINGSTATUS {
  SL_LICENSING_STATUS_UNLICENSED = 0,
  SL_LICENSING_STATUS_LICENSED = 1,
  SL_LICENSING_STATUS_IN_GRACE_PERIOD = 2,
  SL_LICENSING_STATUS_NOTIFICATION = 3,
  SL_LICENSING_STATUS_LAST = 4,
} SLLICENSINGSTATUS;

typedef struct _tagSL_LICENSING_STATUS {
  SLID SkuId;
  SLLICENSINGSTATUS eStatus;
  DWORD dwGraceTime;
  DWORD dwTotalGraceDays;
  HRESULT hrReason;
  UINT64 qwValidityExpiration;
} SL_LICENSING_STATUS;

typedef enum _SL_GENUINE_STATE {
  SL_GEN_STATE_IS_GENUINE = 0,
  SL_GEN_STATE_INVALID_LICENSE = 1,
  SL_GEN_STATE_TAMPERED = 2,
  SL_GEN_STATE_OFFLINE = 3,
  SL_GEN_STATE_LAST = 4,
} SL_GENUINE_STATE;

typedef struct _tagSL_NONGENUINE_UI_OPTIONS {
  DWORD cbSize;
  const SLID *pComponentId;
  HRESULT hResultUI;
} SL_NONGENUINE_UI_OPTIONS;

SLAPI HRESULT WINAPI SLOpen(HSLC *phSLC);
SLAPI HRESULT WINAPI SLClose(HSLC hSLC);

SLAPI HRESULT WINAPI SLGetWindowsInformation(
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
);

SLAPI HRESULT WINAPI SLGetWindowsInformationDWORD(
  PCWSTR pwszValueName,
  DWORD *pdwValue
);

SLAPI HRESULT WINAPI SLIsWindowsGenuineLocal(SL_GENUINE_STATE *pGenuineState);

SLAPI HRESULT WINAPI SLIsGenuineLocal(
  const SLID *pAppId,
  SL_GENUINE_STATE *pGenuineState,
  SL_NONGENUINE_UI_OPTIONS *pUIOptions
);

SLAPI HRESULT WINAPI SLIsGenuineLocalEx(
  const SLID *pAppId,
  const SLID *pSkuId,
  SL_GENUINE_STATE *pGenuineState
);

SLAPI HRESULT WINAPI SLGetLicensingStatusInformation(
  HSLC hSLC,
  const SLID *pAppID,
  const SLID *pProductSkuId,
  PCWSTR pwszRightName,
  UINT *pnStatusCount,
  SL_LICENSING_STATUS **ppLicensingStatus
);

SLAPI HRESULT WINAPI SLGetProductSkuInformation(
  HSLC hSLC,
  const SLID *pProductSkuId,
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
);

SLAPI HRESULT WINAPI SLGetApplicationInformation(
  HSLC hSLC,
  const SLID *pApplicationId,
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
);

SLAPI HRESULT WINAPI SLGetServiceInformation(
  HSLC hSLC,
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
);

SLAPI HRESULT WINAPI SLGetSLIDList(
  HSLC hSLC,
  SLIDTYPE eQueryIdType,
  const SLID *pQueryId,
  SLIDTYPE eReturnIdType,
  UINT *pnReturnIds,
  SLID **ppReturnIds
);

SLAPI HRESULT WINAPI SLGetInstalledProductKeyIds(
  HSLC hSLC,
  const SLID *pProductSkuId,
  UINT *pnProductKeyIds,
  SLID **ppProductKeyIds
);

SLAPI HRESULT WINAPI SLGetPKeyInformation(
  HSLC hSLC,
  const SLID *pPKeyId,
  PCWSTR pwszValueName,
  SLDATATYPE *peDataType,
  UINT *pcbValue,
  PBYTE *ppbValue
);

SLAPI HRESULT WINAPI SLFireEvent(
  HSLC hSLC,
  PCWSTR pwszEventId,
  const SLID *pApplicationId
);

#endif
