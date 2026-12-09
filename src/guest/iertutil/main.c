/*
 * iertutil.dll: the library genuine combase loads for Windows.Foundation.Uri and WwwFormUrlDecoder, as the registry
 * names it, and genuine wininet for the settings, features, profile files and public suffixes of the browser.
 */
#include "iertutil_private.h"

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(instance);
    return TRUE;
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
    if (is(class_id, L"Windows.Foundation.Uri"))
        return IeUriFactory(factory);
    if (is(class_id, L"Windows.Foundation.WwwFormUrlDecoder"))
        return IeDecoderFactory(factory);
    return CLASS_E_CLASSNOTAVAILABLE;
}

/* the uri objects keep no count of themselves, so the library stays. */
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
