#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

typedef struct WA_ATTESTATION {
  DWORD Version;
  PCWSTR FormatType;
  DWORD CbAuthenticatorData;
  PBYTE PbAuthenticatorData;
  DWORD CbAttestation;
  PBYTE PbAttestation;
  DWORD AttestationDecodeType;
  PVOID AttestationDecode;
  DWORD CbAttestationObject;
  PBYTE PbAttestationObject;
  DWORD CbCredentialId;
  PBYTE PbCredentialId;
} WA_ATTESTATION;

static BOOL wa_wcsicmp(const WCHAR *a, const WCHAR *b) {
  while (*a && *b) {
    WCHAR ca = *a++;
    WCHAR cb = *b++;
    if (ca >= L'A' && ca <= L'Z') {
      ca = (WCHAR)(ca + (L'a' - L'A'));
    }
    if (cb >= L'A' && cb <= L'Z') {
      cb = (WCHAR)(cb + (L'a' - L'A'));
    }
    if (ca != cb) {
      return FALSE;
    }
  }
  return *a == *b;
}

__declspec(dllexport) HRESULT WINAPI WebAuthNGetCoseAlgorithmIdentifier(
    PCWSTR alg_name, LONG *out_cose_alg) {
  if (!alg_name || !out_cose_alg) {
    return (HRESULT)0x80070057u;
  }

  if (wa_wcsicmp(alg_name, L"ECDSA_P256_WITH_SHA256") ||
      wa_wcsicmp(alg_name, L"ES256")) {
    *out_cose_alg = -7;
    return S_OK;
  }
  if (wa_wcsicmp(alg_name, L"ECDSA_P384_WITH_SHA384") ||
      wa_wcsicmp(alg_name, L"ES384")) {
    *out_cose_alg = -35;
    return S_OK;
  }
  if (wa_wcsicmp(alg_name, L"ECDSA_P521_WITH_SHA512") ||
      wa_wcsicmp(alg_name, L"ES512")) {
    *out_cose_alg = -36;
    return S_OK;
  }
  if (wa_wcsicmp(alg_name, L"RSASSA_PKCS1_V1_5_WITH_SHA256") ||
      wa_wcsicmp(alg_name, L"RS256")) {
    *out_cose_alg = -257;
    return S_OK;
  }
  if (wa_wcsicmp(alg_name, L"RSASSA_PKCS1_V1_5_WITH_SHA384") ||
      wa_wcsicmp(alg_name, L"RS384")) {
    *out_cose_alg = -258;
    return S_OK;
  }
  if (wa_wcsicmp(alg_name, L"RSASSA_PKCS1_V1_5_WITH_SHA512") ||
      wa_wcsicmp(alg_name, L"RS512")) {
    *out_cose_alg = -259;
    return S_OK;
  }
  if (wa_wcsicmp(alg_name, L"RSASSA_PSS_WITH_SHA256") ||
      wa_wcsicmp(alg_name, L"PS256")) {
    *out_cose_alg = -37;
    return S_OK;
  }
  return (HRESULT)0x80070057u;
}

__declspec(dllexport) HRESULT WINAPI
WebAuthNGetCredentialIdFromAuthenticatorData(
    DWORD cb_auth_data, const BYTE *pb_auth_data,
    DWORD *pcb_cred_id, const BYTE **ppb_cred_id) {
  if (!pb_auth_data || !pcb_cred_id || !ppb_cred_id) {
    return (HRESULT)0x80070057u;
  }
  *pcb_cred_id = 0;
  *ppb_cred_id = NULL;

  /* WebAuthn authData: 32B rpIdHash + 1B flags + 4B signCount = 37B. */
  if (cb_auth_data < 55u || (pb_auth_data[32] & 0x40u) == 0) {
    return (HRESULT)0x8007000Du;
  }

  /* attestedCredentialData: 16B AAGUID + 2B big-endian credIdLen + credId. */
  DWORD cred_len = ((DWORD)pb_auth_data[53] << 8) | pb_auth_data[54];
  if (55u + cred_len > cb_auth_data) {
    return (HRESULT)0x8007000Du;
  }

  *pcb_cred_id = cred_len;
  *ppb_cred_id = pb_auth_data + 55u;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI WebAuthNCtapMakeCredential(
    HWND hwnd, const void *rp_info, const void *user_info,
    const void *pub_key_cred_params, const void *client_data,
    const void *make_cred_options, WA_ATTESTATION **out_attestation) {
  (void)hwnd;
  (void)make_cred_options;

  if (!rp_info || !user_info || !pub_key_cred_params || !client_data ||
      !out_attestation) {
    return (HRESULT)0x80070057u;
  }

  *out_attestation = NULL;
  return (HRESULT)0x8009002Eu;
}

__declspec(dllexport) void WINAPI WebAuthNFreeCredentialAttestation(
    WA_ATTESTATION *attestation) {
  if (!attestation) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, attestation);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
