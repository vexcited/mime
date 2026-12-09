#include "vaultcli_private.h"

WINBASEAPI BOOL WINAPI OpenThreadToken(HANDLE thread, DWORD access, BOOL as_self, HANDLE *token);
WINBASEAPI BOOL WINAPI OpenProcessToken(HANDLE process, DWORD access, HANDLE *token);
WINBASEAPI BOOL WINAPI GetTokenInformation(HANDLE token, DWORD klass, LPVOID info, DWORD length, PDWORD returned);
WINBASEAPI BOOL WINAPI EqualSid(PSID a, PSID b);
WINBASEAPI BOOL WINAPI ConvertStringSidToSidW(LPCWSTR text, PSID *sid);

#define TOKEN_QUERY_ 0x0008
#define TOKEN_CAPABILITIES_ 30
#define TOKEN_IS_APP_CONTAINER_ 29
#define SE_GROUP_ENABLED_ 0x4

typedef struct SID_ATTRIBUTES {
    PSID Sid;
    DWORD Attributes;
} SID_ATTRIBUTES;

typedef struct TOKEN_SID_GROUPS {
    DWORD Count;
    SID_ATTRIBUTES Groups[1];
} TOKEN_SID_GROUPS;

/* the capability an app container holds to reach the credentials of the browser, as windows' library checks it. */
static const WCHAR g_privileged_capability[] =
    L"S-1-15-3-1024-3826530540-457977918-831996869-4121746106-3747742610-578447321-1227403828-2925310924";

HINSTANCE VaultModule;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        VaultModule = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

void VaultOriginate(HRESULT error, UINT message)
{
    const WCHAR *text = nullptr;
    int length = LoadStringW(VaultModule, message, (LPWSTR)&text, 0);
    RoOriginateErrorW(error, length > 0 ? (UINT)length : 0, length > 0 ? text : nullptr);
}

static BOOL has_capability(HANDLE token, PSID capability)
{
    DWORD size = 0;
    GetTokenInformation(token, TOKEN_CAPABILITIES_, nullptr, 0, &size);
    TOKEN_SID_GROUPS *groups = size ? HeapAlloc(GetProcessHeap(), 0, size) : nullptr;
    BOOL found = FALSE;
    if (groups && GetTokenInformation(token, TOKEN_CAPABILITIES_, groups, size, &size))
        for (DWORD i = 0; i < groups->Count && !found; i++)
            found = (groups->Groups[i].Attributes & SE_GROUP_ENABLED_) && EqualSid(groups->Groups[i].Sid, capability);
    HeapFree(GetProcessHeap(), 0, groups);
    return found;
}

/*
 * IsRunningInCorrectPriv: whether the caller is an app container with the capability, or one without it when
 * unprivileged is asked. a process outside an app container matches neither. the answer is a win32 error.
 */
DWORD VaultPrivilege(BOOL unprivileged, BOOL *matches)
{
    if (!matches)
        return ERROR_INVALID_PARAMETER;
    *matches = FALSE;
    HANDLE token = nullptr;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY_, TRUE, &token)) {
        DWORD error = GetLastError();
        if (error != ERROR_NO_TOKEN)
            return error;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY_, &token))
            return GetLastError();
    }
    DWORD container = 0, size = 0, error = 0;
    if (!GetTokenInformation(token, TOKEN_IS_APP_CONTAINER_, &container, sizeof(container), &size)) {
        error = GetLastError();
    } else if (container) {
        PSID capability = nullptr;
        if (!ConvertStringSidToSidW(g_privileged_capability, &capability)) {
            error = GetLastError();
        } else {
            BOOL privileged = has_capability(token, capability);
            *matches = unprivileged ? !privileged : privileged;
            LocalFree(capability);
        }
    }
    CloseHandle(token);
    return error;
}

/* the factories of windows' library are neither agile nor marshaled by value. */
HRESULT STDMETHODCALLTYPE VaultFactoryQuery(void *This, REFIID riid, void **object)
{
    if (object && IsEqualIID(riid, &IID_IAgileObject)) {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    return WrtQuery(This, riid, object);
}

ULONG STDMETHODCALLTYPE VaultFactoryAddRef(void *This)
{
    return WrtAddRef(This);
}

ULONG STDMETHODCALLTYPE VaultFactoryRelease(void *This)
{
    return WrtRelease(This);
}

HRESULT VaultFactoryNew(const WRT_CLASS *class, const void *const *vtables, IActivationFactory **out)
{
    *out = nullptr;
    WRT_OBJECT *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    WrtInit(f, class, vtables);
    *out = (IActivationFactory *)&f->Ifaces[0];
    return S_OK;
}

void VaultFactoryDestroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static BOOL is(HSTRING class_id, const WCHAR *name)
{
    UINT32 length = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(class_id, &length);
    return text && length == wcslen(name) && !memcmp(text, name, length * sizeof(WCHAR));
}

HRESULT WINAPI DllGetActivationFactory(HSTRING class_id, IActivationFactory **factory)
{
    if (!factory)
        return E_POINTER;
    *factory = nullptr;
    if (is(class_id, L"Windows.Security.Credentials.PasswordCredential"))
        return CredentialFactory(factory);
    if (is(class_id, L"Windows.Security.Credentials.PasswordCredentialPropertyStore"))
        return StoreFactory(factory);
    if (is(class_id, L"Windows.Security.Credentials.PasswordVault"))
        return PasswordVaultFactory(factory);
    if (is(class_id, L"Windows.Security.Credentials.WebAccountProvider"))
        return WebAccountProviderFactory(factory);
    if (is(class_id, L"Windows.Security.Credentials.WebAccount"))
        return WebAccountFactory(factory);
    RoOriginateError(CLASS_E_CLASSNOTAVAILABLE, class_id);
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_FALSE;
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **object)
{
    if (object)
        *object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}
