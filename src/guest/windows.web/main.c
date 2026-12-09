/*
 * Windows.Web.dll: the library genuine combase loads for the Windows.Data.Json classes, as the registry names it.
 * the html and atom classes windows also keeps here are not served.
 */
#include "windows_web_private.h"

/* the compiler references this symbol from code that uses floating point. */
int _fltused = 0x9875;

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
    if (is(class_id, L"Windows.Data.Json.JsonObject"))
        return JsonObjectFactory(factory);
    if (is(class_id, L"Windows.Data.Json.JsonArray"))
        return JsonArrayFactory(factory);
    if (is(class_id, L"Windows.Data.Json.JsonValue"))
        return JsonValueFactory(factory);
    if (is(class_id, L"Windows.Data.Json.JsonError"))
        return JsonErrorFactory(factory);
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
