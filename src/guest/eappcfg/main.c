#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

typedef struct EAP_TYPE_ID {
  BYTE Type;
  DWORD VendorId;
  DWORD VendorType;
} EAP_TYPE_ID;

typedef struct EAP_METHOD_TYPE_ID {
  EAP_TYPE_ID EapType;
  DWORD AuthorId;
} EAP_METHOD_TYPE_ID;

typedef struct EAP_METHOD_INFO_REC {
  EAP_METHOD_TYPE_ID EapType;
  LPWSTR FriendlyName;
  DWORD Properties;
  struct EAP_METHOD_INFO_REC *InnerMethod;
} EAP_METHOD_INFO_REC;

typedef struct EAP_METHOD_INFO_LIST {
  DWORD NumberOfMethods;
  EAP_METHOD_INFO_REC *EapMethods;
} EAP_METHOD_INFO_LIST;

typedef struct EAP_ERROR_REC {
  DWORD WinError;
  EAP_METHOD_TYPE_ID Type;
  DWORD ReasonCode;
  BYTE RootCauseGuid[16];
  BYTE RepairGuid[16];
  BYTE HelpLinkGuid[16];
  LPWSTR RootCauseString;
  LPWSTR RepairString;
} EAP_ERROR_REC;

static const WCHAR g_eap_peap_name[] =
    L"Microsoft: Protected EAP (PEAP)";
static const WCHAR g_eap_tls_name[] =
    L"Microsoft: Smart Card or other certificate";
static const WCHAR g_eap_mschap_name[] =
    L"Microsoft: Secured password (EAP-MSCHAP v2)";

static SIZE_T eap_wlen(const WCHAR *s) {
  SIZE_T n = 0;
  while (s[n]) {
    n++;
  }
  return n;
}

__declspec(dllexport) void WINAPI EapHostPeerFreeMemory(BYTE *data) {
  if (!data) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, data);
}

__declspec(dllexport) void WINAPI EapHostPeerFreeErrorMemory(
    EAP_ERROR_REC *eap_error) {
  if (!eap_error) {
    return;
  }
  if (eap_error->RootCauseString) {
    HeapFree(GetProcessHeap(), 0, eap_error->RootCauseString);
  }
  if (eap_error->RepairString) {
    HeapFree(GetProcessHeap(), 0, eap_error->RepairString);
  }
  HeapFree(GetProcessHeap(), 0, eap_error);
}

__declspec(dllexport) DWORD WINAPI EapHostPeerGetMethods(
    EAP_METHOD_INFO_LIST *eap_method_info_array, EAP_ERROR_REC **eap_error) {
  if (eap_error) {
    *eap_error = NULL;
  }
  if (!eap_method_info_array) {
    return ERROR_INVALID_PARAMETER;
  }

  static const BYTE types[3] = { 13u, 25u, 26u };
  static const WCHAR *const names[3] = {
    g_eap_tls_name, g_eap_peap_name, g_eap_mschap_name
  };
  static const DWORD props[3] = { 0x0000001Du, 0x0000001Fu, 0x00000005u };

  SIZE_T total = 3u * sizeof(EAP_METHOD_INFO_REC);
  for (DWORD i = 0; i < 3u; i++) {
    total += (eap_wlen(names[i]) + 1u) * sizeof(WCHAR);
  }

  BYTE *blk = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
  if (!blk) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  EAP_METHOD_INFO_REC *recs = (EAP_METHOD_INFO_REC *)blk;
  BYTE *cur = blk + 3u * sizeof(EAP_METHOD_INFO_REC);
  for (DWORD i = 0; i < 3u; i++) {
    SIZE_T nb = (eap_wlen(names[i]) + 1u) * sizeof(WCHAR);
    recs[i].EapType.EapType.Type = types[i];
    recs[i].EapType.AuthorId = 311u;
    memcpy(cur, names[i], nb);
    recs[i].FriendlyName = (LPWSTR)cur;
    recs[i].Properties = props[i];
    cur += nb;
  }

  eap_method_info_array->NumberOfMethods = 3u;
  eap_method_info_array->EapMethods = recs;
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI EapHostPeerGetMethodProperties(
    DWORD version, DWORD flags, EAP_METHOD_TYPE_ID eap_method_type,
    HANDLE user_impersonation_token, DWORD config_data_size,
    const BYTE *config_data, DWORD user_data_size, const BYTE *user_data,
    void *method_property_array, EAP_ERROR_REC **eap_error) {
  (void)version;
  (void)flags;
  (void)user_impersonation_token;
  (void)config_data_size;
  (void)config_data;
  (void)user_data_size;
  (void)user_data;

  if (eap_error) {
    *eap_error = NULL;
  }
  if (!method_property_array) {
    return ERROR_INVALID_PARAMETER;
  }
  if (eap_method_type.EapType.Type == 0) {
    return ERROR_INVALID_PARAMETER;
  }

  DWORD *arr = (DWORD *)method_property_array;
  arr[0] = 0;
  *((void **)(arr + 2)) = NULL;
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI EapHostPeerConfigBlob2Xml(
    DWORD flags, EAP_METHOD_TYPE_ID eap_method_type, DWORD size_of_config_in,
    const BYTE *config_in, void **config_doc_out, EAP_ERROR_REC **eap_error) {
  (void)flags;
  (void)eap_method_type;

  if (eap_error) {
    *eap_error = NULL;
  }
  if (!config_doc_out || (size_of_config_in > 0 && !config_in)) {
    return ERROR_INVALID_PARAMETER;
  }

  *config_doc_out = NULL;
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI EapHostPeerConfigXml2Blob(
    DWORD flags, void *config_doc, DWORD *size_of_config_out,
    BYTE **config_out, EAP_METHOD_TYPE_ID *eap_method_type,
    EAP_ERROR_REC **eap_error) {
  (void)flags;

  if (eap_error) {
    *eap_error = NULL;
  }
  if (!config_doc || !size_of_config_out || !config_out || !eap_method_type) {
    return ERROR_INVALID_PARAMETER;
  }

  BYTE *blob = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 16u);
  if (!blob) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  *size_of_config_out = 16u;
  *config_out = blob;
  memset(eap_method_type, 0, sizeof(*eap_method_type));
  eap_method_type->EapType.Type = 25u;
  eap_method_type->AuthorId = 311u;
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI EapHostPeerCredentialsXml2Blob(
    DWORD flags, void *credentials_doc, DWORD size_of_config_in,
    const BYTE *config_in, DWORD *size_of_credentials_out,
    BYTE **credentials_out, EAP_METHOD_TYPE_ID *eap_method_type,
    EAP_ERROR_REC **eap_error) {
  (void)flags;
  (void)size_of_config_in;
  (void)config_in;

  if (eap_error) {
    *eap_error = NULL;
  }
  if (!credentials_doc || !size_of_credentials_out || !credentials_out ||
      !eap_method_type) {
    return ERROR_INVALID_PARAMETER;
  }

  BYTE *blob = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 16u);
  if (!blob) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  *size_of_credentials_out = 16u;
  *credentials_out = blob;
  memset(eap_method_type, 0, sizeof(*eap_method_type));
  eap_method_type->EapType.Type = 25u;
  eap_method_type->AuthorId = 311u;
  return ERROR_SUCCESS;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
