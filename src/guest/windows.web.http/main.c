/*
 * Windows.Web.Http.dll: the library genuine combase loads for the Windows.Web.Http classes, as the registry names
 * it. the requests go through wininet like on windows.
 */
#include "windows_web_http_private.h"
#include <rtl.h>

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
    if (is(class_id, L"Windows.Web.Http.HttpClient"))
        return HttpClientFactory(factory);
    if (is(class_id, L"Windows.Web.Http.Filters.HttpBaseProtocolFilter"))
        return HttpFilterFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpMethod"))
        return HttpMethodFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpRequestMessage"))
        return HttpRequestFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpResponseMessage"))
        return HttpResponseFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpStringContent"))
        return HttpStringContentFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpBufferContent"))
        return HttpBufferContentFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpStreamContent"))
        return HttpStreamContentFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpFormUrlEncodedContent"))
        return HttpFormContentFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpMultipartContent"))
        return HttpMultipartContentFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpMultipartFormDataContent"))
        return HttpFormDataContentFactory(factory);
    if (is(class_id, L"Windows.Web.Http.HttpCookie"))
        return HttpCookieFactory(factory);
    if (is(class_id, L"Windows.Web.Http.Headers.HttpContentRangeHeaderValue"))
        return HttpRangeFactory(factory);
    if (is(class_id, L"Windows.Web.Http.Headers.HttpContentHeaderCollection"))
        return HttpContentHeadersFactory(factory);
    UINT32 length = 0;
    const WCHAR *name = WindowsGetStringRawBuffer(class_id, &length);
    static const WCHAR prefix[] = L"Windows.Web.Http.Headers.";
    if (name && length > RTL_NUMBER_OF(prefix) - 1 && length < 96 &&
        !memcmp(name, prefix, (RTL_NUMBER_OF(prefix) - 1) * sizeof(WCHAR))) {
        WCHAR short_name[96];
        memcpy(short_name, name + RTL_NUMBER_OF(prefix) - 1, (length - RTL_NUMBER_OF(prefix) + 1) * sizeof(WCHAR));
        short_name[length - RTL_NUMBER_OF(prefix) + 1] = 0;
        return HttpValueFactory(short_name, factory);
    }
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
