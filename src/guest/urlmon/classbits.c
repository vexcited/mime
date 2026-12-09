#include "urlmon_private.h"

WINBASEAPI DWORD WINAPI GetFileVersionInfoSizeExW(DWORD flags, LPCWSTR file, LPDWORD handle);
WINBASEAPI BOOL WINAPI GetFileVersionInfoExW(DWORD flags, LPCWSTR file, DWORD handle, DWORD size, LPVOID data);
WINBASEAPI BOOL WINAPI VerQueryValueW(LPCVOID block, LPCWSTR sub, LPVOID *buffer, PUINT length);

typedef struct {
    DWORD dwSignature, dwStrucVersion, dwFileVersionMS, dwFileVersionLS;
} FIXED_VERSION_HEAD;

/* the version of the library a class is served by, zero when it has none. */
static BOOL server_version(HKEY key, DWORD *ms, DWORD *ls)
{
    WCHAR raw[MAX_PATH], path[MAX_PATH];
    DWORD bytes = sizeof(raw);
    *ms = *ls = 0;
    if (RegGetValueW(key, L"InprocServer32", nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr,
                     raw, &bytes))
        return FALSE;
    if (!ExpandEnvironmentStringsW(raw, path, MAX_PATH))
        return FALSE;
    DWORD unused, size = GetFileVersionInfoSizeExW(1 /* FILE_VER_GET_LOCALISED */, path, &unused);
    BYTE *data = size ? UrlAlloc(size) : nullptr;
    BOOL ok = data && GetFileVersionInfoExW(1, path, 0, size, data);
    FIXED_VERSION_HEAD *fixed = nullptr;
    UINT length = 0;
    if (ok && VerQueryValueW(data, L"\\", (LPVOID *)&fixed, &length) && fixed && length >= sizeof(*fixed)) {
        *ms = fixed->dwFileVersionMS;
        *ls = fixed->dwFileVersionLS;
    }
    UrlFree(data);
    return TRUE;
}

/*
 * what ole32 asks before it binds a class moniker: whether the class is there in the version asked for, else its code
 * would be fetched from the code base. a class registered with any server is there, whatever context is asked; one
 * that is not, or is older than asked, fails, as Mime fetches no code. measured on windows.
 */
DECLSPEC_EXPORT HRESULT WINAPI AsyncGetClassBits(REFCLSID clsid, LPCWSTR type, LPCWSTR extension, DWORD version_ms,
                                                 DWORD version_ls, LPCWSTR code_base, IBindCtx *context, DWORD clsctx,
                                                 LPVOID reserved, REFIID riid, DWORD flags)
{
    if (!clsid || IsEqualGUID(clsid, &GUID_NULL))
        return E_FAIL;
    WCHAR text[40], path[64];
    StringFromGUID2(clsid, text, RTL_NUMBER_OF(text));
    wsprintfW(path, L"CLSID\\%s", text);
    HKEY key;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key))
        return E_FAIL;
    static const PCWSTR servers[] = {L"InprocServer32", L"LocalServer32", L"InprocHandler32", L"LocalServer"};
    BOOL served = FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(servers) && !served; i++) {
        HKEY server;
        if (!RegOpenKeyExW(key, servers[i], 0, KEY_READ, &server)) {
            served = TRUE;
            RegCloseKey(server);
        }
    }
    DWORD have_ms = 0, have_ls = 0;
    if (served && (version_ms || version_ls))
        server_version(key, &have_ms, &have_ls);
    RegCloseKey(key);
    if (!served)
        return E_FAIL;
    if (version_ms > have_ms || (version_ms == have_ms && version_ls > have_ls))
        return E_FAIL;
    return S_OK;
}
