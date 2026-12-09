#include "windows_web_diagnostics_private.h"

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(instance);
    return TRUE;
}

HRESULT STDMETHODCALLTYPE DiagPartialTrust(void *This, TrustLevel *level)
{
    if (!level)
        return E_POINTER;
    *level = PartialTrust;
    return S_OK;
}

WCHAR *DiagDup(const WCHAR *text)
{
    if (!text)
        return nullptr;
    SIZE_T size = (wcslen(text) + 1) * sizeof(WCHAR);
    WCHAR *copy = HeapAlloc(GetProcessHeap(), 0, size);
    if (copy)
        memcpy(copy, text, size);
    return copy;
}

/* the digits at the start of the text, after spaces, as wcstoul reads them. */
UINT32 DiagNumber(const WCHAR *text, int base)
{
    UINT32 value = 0;
    while (*text == L' ' || *text == L'\t')
        text++;
    for (;; text++) {
        int digit = *text >= L'0' && *text <= L'9'   ? *text - L'0'
                    : *text >= L'a' && *text <= L'f' ? *text - L'a' + 10
                    : *text >= L'A' && *text <= L'F' ? *text - L'A' + 10
                                                     : 99;
        if (digit >= base)
            return value;
        value = value * (UINT32)base + (UINT32)digit;
    }
}

void DiagSet(WCHAR **field, const WCHAR *text)
{
    WCHAR *copy = DiagDup(text);
    HeapFree(GetProcessHeap(), 0, *field);
    *field = copy;
}

void DiagAppend(WCHAR **field, const WCHAR *text)
{
    SIZE_T old = *field ? wcslen(*field) : 0, more = wcslen(text);
    WCHAR *joined = HeapAlloc(GetProcessHeap(), 0, (old + more + 1) * sizeof(WCHAR));
    if (!joined)
        return;
    if (old)
        memcpy(joined, *field, old * sizeof(WCHAR));
    memcpy(joined + old, text, (more + 1) * sizeof(WCHAR));
    HeapFree(GetProcessHeap(), 0, *field);
    *field = joined;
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
    if (is(class_id, L"Windows.Web.Http.Diagnostics.HttpDiagnosticProvider"))
        return ProviderFactory(factory);
    RoOriginateError(CLASS_E_CLASSNOTAVAILABLE, class_id);
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_FALSE;
}

/* the proxies and stubs of the statics and of the handlers of the events, Windows.Web.Http.Diagnostics.ProxyStubFactory. */
HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **object)
{
    return DiagProxyGetClassObject(clsid, riid, object);
}
