/*
 * HttpClient: requests sent through its filter, the default request headers added to each. with our own filter the
 * operation sends and reads as the method asks, on the thread pool; with another filter the client waits on that
 * filter's operation the same way. the try methods give a result object whatever happens, the others fail with
 * the error. HttpRequestResult and the get results are here too.
 */
#include "windows_web_http_private.h"
#include <rtl.h>

typedef struct CLIENT {
    WRT_AGILE Object;
    IUnknown *Filter;
    HEADERS *Defaults;
    SRWLOCK Lock;
    HSTRING Annotation;
} CLIENT;

static CLIENT *client_of(void *iface)
{
    return (CLIENT *)((WRT_IFACE *)iface)->Owner;
}

/* ------------------------------------------------------------------ results */

typedef struct RESULT {
    WRT_AGILE Object;
    SEND_RESULT Kind;
    HRESULT Error;
    IInspectable *Request, *Response;
    IUnknown *Value;
    HSTRING Text;
} RESULT;

static RESULT *result_of(void *iface)
{
    return (RESULT *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE result_error(void *This, HRESULT *out)
{
    if (!out)
        return E_POINTER;
    *out = result_of(This)->Error;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE result_request(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = result_of(This)->Request;
    HttpAddRef(*out);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE result_response(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = result_of(This)->Response;
    HttpAddRef(*out);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE result_succeeded(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = SUCCEEDED(result_of(This)->Error);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE result_value(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    RESULT *r = result_of(This);
    if (r->Kind == RESULT_TRY_STRING)
        return WindowsDuplicateString(r->Text, (HSTRING *)out);
    *out = r->Value;
    HttpAddRef(*out);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE result_close(void *This)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE result_to_string(void *This, HSTRING *out)
{
    WCHAR text[64];
    _snwprintf(text, RTL_NUMBER_OF(text), L"Succeeded: %s, ExtendedError: 0x%08lX",
               SUCCEEDED(result_of(This)->Error) ? L"True" : L"False", (unsigned long)result_of(This)->Error);
    return HttpString(text, wcslen(text), out);
}

static const void *const g_result_vtbl[] = {WRT_SLOTS_INSPECTABLE, result_error, result_request, result_response,
                                            result_succeeded, result_value};
static const void *const g_result_closable_vtbl[] = {WRT_SLOTS_INSPECTABLE, result_close};
static const void *const g_result_string_vtbl[] = {WRT_SLOTS_INSPECTABLE, result_to_string};

static void result_destroy(WRT_OBJECT *object)
{
    RESULT *r = (RESULT *)object;
    HttpRelease(r->Request);
    HttpRelease(r->Response);
    HttpRelease(r->Value);
    WindowsDeleteString(r->Text);
    HeapFree(GetProcessHeap(), 0, r);
}

#define RESULT_CLASS(name, iid)                                                                                        \
    {L"Windows.Web.Http." name, 3, {iid, &IID_IClosable, &IID_IWrtStringable}, 0, result_destroy}
static const WRT_CLASS g_result_classes[] = {
    [RESULT_TRY_RESPONSE] = RESULT_CLASS("HttpRequestResult", &IID_IHttpRequestResult),
    [RESULT_TRY_BUFFER] = RESULT_CLASS("HttpGetBufferResult", &IID_IHttpGetBufferResult),
    [RESULT_TRY_STREAM] = RESULT_CLASS("HttpGetInputStreamResult", &IID_IHttpGetInputStreamResult),
    [RESULT_TRY_STRING] = RESULT_CLASS("HttpGetStringResult", &IID_IHttpGetStringResult),
};

HRESULT HttpResultNew(SEND_RESULT kind, HRESULT error, IInspectable *request, IInspectable *response, IUnknown *value,
                      HSTRING text, IUnknown **out)
{
    *out = nullptr;
    RESULT *r = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*r));
    if (!r) {
        HttpRelease(request);
        HttpRelease(response);
        HttpRelease(value);
        WindowsDeleteString(text);
        return E_OUTOFMEMORY;
    }
    const void *vtables[] = {g_result_vtbl, g_result_closable_vtbl, g_result_string_vtbl};
    WrtAgileInit(&r->Object, &g_result_classes[kind], vtables);
    r->Kind = kind;
    r->Error = error;
    r->Request = request;
    r->Response = response;
    r->Value = value;
    r->Text = text;
    *out = (IUnknown *)WrtAgileIface(&r->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ another program's filter */

typedef struct FOREIGN {
    IUnknown *Filter;
    REQUEST *Request;
    SEND_RESULT Result;
    INT32 Option;
} FOREIGN;

static void free_foreign(void *context)
{
    FOREIGN *f = context;
    HttpRelease(f->Filter);
    HttpRelease(HttpRequestIface(f->Request));
    HeapFree(GetProcessHeap(), 0, f);
}

/* an operation of the content, of IAsyncOperationWithProgress, waited for: its GetResults is slot 10. */
static HRESULT content_call(IUnknown *content, int slot, void *result)
{
    IUnknown *op = nullptr;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))SLOT(content, slot))(content, &op);
    if (SUCCEEDED(hr))
        hr = HttpWait(op, 10, result);
    HttpRelease(op);
    return hr;
}

static void run_foreign(WRT_ASYNC *operation, void *context)
{
    FOREIGN *f = context;
    IUnknown *op = nullptr, *response = nullptr, *content = nullptr, *value = nullptr;
    HSTRING text = nullptr;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown *, IUnknown **))SLOT(f->Filter, 6))(
        f->Filter, (IUnknown *)HttpRequestIface(f->Request), &op);
    if (SUCCEEDED(hr))
        hr = HttpWait(op, 10, &response);
    HttpRelease(op);
    SEND_RESULT kind = f->Result;
    BOOL get = kind != RESULT_RESPONSE && kind != RESULT_TRY_RESPONSE;
    if (SUCCEEDED(hr) && (get || kind == RESULT_TRY_RESPONSE)) {
        INT32 status = 0;
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, INT32 *))SLOT(response, 16))(response, &status);
        if (SUCCEEDED(hr))
            hr = HttpStatusError((UINT32)status);
    }
    if (SUCCEEDED(hr) && (get || f->Option == CONTENT_READ))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))SLOT(response, 6))(response, &content);
    if (SUCCEEDED(hr) && content) {
        UINT64 size;
        if (kind == RESULT_BUFFER || kind == RESULT_TRY_BUFFER)
            hr = content_call(content, 8, &value);
        else if (kind == RESULT_STREAM || kind == RESULT_TRY_STREAM)
            hr = content_call(content, 9, &value);
        else if (kind == RESULT_STRING || kind == RESULT_TRY_STRING)
            hr = content_call(content, 10, &text);
        else
            hr = content_call(content, 7, &size);
    }
    HttpRelease(content);
    IUnknown *object = nullptr;
    if (kind >= RESULT_TRY_RESPONSE) {
        IInspectable *request = HttpRequestIface(f->Request);
        HttpAddRef(request);
        HRESULT made = HttpResultNew(kind, hr, request, (IInspectable *)response, value, text, &object);
        response = value = nullptr;
        text = nullptr;
        hr = made;
    } else if (kind == RESULT_RESPONSE) {
        object = response;
        response = nullptr;
    } else {
        object = value;
        value = nullptr;
    }
    HttpRelease(response);
    HttpRelease(value);
    WrtAsyncFinish(operation, hr, 0, SUCCEEDED(hr) ? object : nullptr, SUCCEEDED(hr) ? text : nullptr);
    if (FAILED(hr)) {
        HttpRelease(object);
        WindowsDeleteString(text);
    }
}

/* ------------------------------------------------------------------ sends */

static HRESULT send(CLIENT *c, REQUEST *request, INT32 option, SEND_RESULT result, void **out)
{
    *out = nullptr;
    if (option != CONTENT_READ && option != HEADERS_READ)
        return E_INVALIDARG;
    HRESULT hr = HttpHeadersMerge(HttpRequestHeaders(request), c->Defaults);
    if (FAILED(hr))
        return hr;
    FILTER *filter = HttpFilterOf(c->Filter);
    if (filter)
        return HttpSendAsync(filter, request, option, result, out);
    FOREIGN *f = HeapAlloc(GetProcessHeap(), 0, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    *f = (FOREIGN){c->Filter, request, result, option};
    HttpAddRef(c->Filter);
    HttpAddRef(HttpRequestIface(request));
    return WrtAsyncRun(HttpSendOperationType(result), run_foreign, f, free_foreign, nullptr, out);
}

/* a new request of that method for the uri, with a content when one is given, sent. */
static HRESULT send_new(void *This, const WCHAR *method_name, IUnknown *uri, IUnknown *body, INT32 option,
                        SEND_RESULT result, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (!uri)
        return E_INVALIDARG;
    IUnknown *method;
    HRESULT hr = HttpMethodNew(method_name, (void **)&method);
    if (FAILED(hr))
        return hr;
    REQUEST *request;
    hr = HttpRequestNew(method, uri, &request);
    HttpRelease(method);
    if (FAILED(hr))
        return hr;
    if (body)
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown *))SLOT(HttpRequestIface(request), 7))(
            HttpRequestIface(request), body);
    if (SUCCEEDED(hr))
        hr = send(client_of(This), request, option, result, out);
    HttpRelease(HttpRequestIface(request));
    return hr;
}

static HRESULT send_message(void *This, IUnknown *message, INT32 option, SEND_RESULT result, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    REQUEST *request = HttpRequestOf(message);
    if (!request)
        return E_INVALIDARG;
    return send(client_of(This), request, option, result, out);
}

static HRESULT STDMETHODCALLTYPE client_delete(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"DELETE", uri, nullptr, CONTENT_READ, RESULT_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE client_get(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"GET", uri, nullptr, CONTENT_READ, RESULT_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE client_get_option(void *This, IUnknown *uri, INT32 option, void **out)
{
    return send_new(This, L"GET", uri, nullptr, option, RESULT_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE client_get_buffer(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"GET", uri, nullptr, CONTENT_READ, RESULT_BUFFER, out);
}

static HRESULT STDMETHODCALLTYPE client_get_stream(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"GET", uri, nullptr, HEADERS_READ, RESULT_STREAM, out);
}

static HRESULT STDMETHODCALLTYPE client_get_string(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"GET", uri, nullptr, CONTENT_READ, RESULT_STRING, out);
}

static HRESULT STDMETHODCALLTYPE client_post(void *This, IUnknown *uri, IUnknown *body, void **out)
{
    return send_new(This, L"POST", uri, body, CONTENT_READ, RESULT_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE client_put(void *This, IUnknown *uri, IUnknown *body, void **out)
{
    return send_new(This, L"PUT", uri, body, CONTENT_READ, RESULT_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE client_send(void *This, IUnknown *message, void **out)
{
    return send_message(This, message, CONTENT_READ, RESULT_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE client_send_option(void *This, IUnknown *message, INT32 option, void **out)
{
    return send_message(This, message, option, RESULT_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE client_get_defaults(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = HttpHeadersIface(client_of(This)->Defaults);
    HttpAddRef(*out);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE try_delete(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"DELETE", uri, nullptr, CONTENT_READ, RESULT_TRY_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE try_get(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"GET", uri, nullptr, CONTENT_READ, RESULT_TRY_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE try_get_option(void *This, IUnknown *uri, INT32 option, void **out)
{
    return send_new(This, L"GET", uri, nullptr, option, RESULT_TRY_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE try_get_buffer(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"GET", uri, nullptr, CONTENT_READ, RESULT_TRY_BUFFER, out);
}

static HRESULT STDMETHODCALLTYPE try_get_stream(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"GET", uri, nullptr, HEADERS_READ, RESULT_TRY_STREAM, out);
}

static HRESULT STDMETHODCALLTYPE try_get_string(void *This, IUnknown *uri, void **out)
{
    return send_new(This, L"GET", uri, nullptr, CONTENT_READ, RESULT_TRY_STRING, out);
}

static HRESULT STDMETHODCALLTYPE try_post(void *This, IUnknown *uri, IUnknown *body, void **out)
{
    return send_new(This, L"POST", uri, body, CONTENT_READ, RESULT_TRY_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE try_put(void *This, IUnknown *uri, IUnknown *body, void **out)
{
    return send_new(This, L"PUT", uri, body, CONTENT_READ, RESULT_TRY_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE try_send(void *This, IUnknown *message, void **out)
{
    return send_message(This, message, CONTENT_READ, RESULT_TRY_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE try_send_option(void *This, IUnknown *message, INT32 option, void **out)
{
    return send_message(This, message, option, RESULT_TRY_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE client_get_annotation(void *This, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    CLIENT *c = client_of(This);
    AcquireSRWLockShared(&c->Lock);
    HRESULT hr = WindowsDuplicateString(c->Annotation, out);
    ReleaseSRWLockShared(&c->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE client_put_annotation(void *This, HSTRING value)
{
    CLIENT *c = client_of(This);
    HSTRING copy;
    HRESULT hr = WindowsDuplicateString(value, &copy);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&c->Lock);
    HSTRING old = c->Annotation;
    c->Annotation = copy;
    ReleaseSRWLockExclusive(&c->Lock);
    WindowsDeleteString(old);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE client_close(void *This)
{
    IUnknown *filter = client_of(This)->Filter, *closable = nullptr;
    if (SUCCEEDED(filter->lpVtbl->QueryInterface(filter, &IID_IClosable, (void **)&closable))) {
        ((HRESULT(STDMETHODCALLTYPE *)(void *))SLOT(closable, 6))(closable);
        closable->lpVtbl->Release(closable);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE client_to_string(void *This, HSTRING *out)
{
    return HttpString(L"Windows.Web.Http.HttpClient", 27, out);
}

static const void *const g_client_vtbl[] = {
    WRT_SLOTS_INSPECTABLE, client_delete,     client_get,  client_get_option, client_get_buffer,
    client_get_stream,     client_get_string, client_post, client_put,        client_send,
    client_send_option,    client_get_defaults};
static const void *const g_client2_vtbl[] = {WRT_SLOTS_INSPECTABLE, try_delete,     try_get,        try_get_option,
                                             try_get_buffer,        try_get_stream, try_get_string, try_post,
                                             try_put,               try_send,       try_send_option};
static const void *const g_client3_vtbl[] = {WRT_SLOTS_INSPECTABLE, client_get_annotation, client_put_annotation};
static const void *const g_closable_vtbl[] = {WRT_SLOTS_INSPECTABLE, client_close};
static const void *const g_string_vtbl[] = {WRT_SLOTS_INSPECTABLE, client_to_string};

static void client_destroy(WRT_OBJECT *object)
{
    CLIENT *c = (CLIENT *)object;
    HttpRelease(c->Filter);
    if (c->Defaults)
        HttpRelease(HttpHeadersIface(c->Defaults));
    WindowsDeleteString(c->Annotation);
    HeapFree(GetProcessHeap(), 0, c);
}

static const WRT_CLASS g_client_class = {
    L"Windows.Web.Http.HttpClient",
    6,
    {&IID_IHttpClient, &IID_IWeakReferenceSource, &IID_IHttpClient2, &IID_IHttpClient3, &IID_IWrtStringable,
     &IID_IClosable},
    0,
    client_destroy};

/* a client over the IHttpFilter of that filter, which it references. */
static HRESULT client_new(IUnknown *filter, void **out)
{
    *out = nullptr;
    IUnknown *http_filter;
    HRESULT hr = filter->lpVtbl->QueryInterface(filter, &IID_IHttpFilter, (void **)&http_filter);
    if (FAILED(hr))
        return hr;
    CLIENT *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c) {
        http_filter->lpVtbl->Release(http_filter);
        return E_OUTOFMEMORY;
    }
    const void *vtables[] = {g_client_vtbl,  &WrtWeakSourceVtbl, g_client2_vtbl,
                             g_client3_vtbl, g_string_vtbl,       g_closable_vtbl};
    WrtAgileInit(&c->Object, &g_client_class, vtables);
    InitializeSRWLock(&c->Lock);
    c->Filter = http_filter;
    hr = HttpHeadersNew(HEADERS_REQUEST, &c->Defaults);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&c->Object));
        return hr;
    }
    *out = WrtAgileIface(&c->Object);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE client_activate(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    FILTER *f;
    HRESULT hr = HttpFilterNew(&f);
    if (FAILED(hr))
        return hr;
    IInspectable *filter = HttpFilterIface(f);
    hr = client_new((IUnknown *)filter, (void **)out);
    HttpRelease(filter);
    return hr;
}

static HRESULT STDMETHODCALLTYPE client_create(void *This, IUnknown *filter, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (!filter)
        return E_INVALIDARG;
    return client_new(filter, out);
}

static const void *const g_activate_vtbl[] = {WRT_SLOTS_INSPECTABLE, client_activate};
static const void *const g_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, client_create};

static void factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_client_factory = {nullptr, 2, {&IID_IActivationFactory, &IID_IHttpClientFactory}, 0,
                                           factory_destroy};

HRESULT HttpClientFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_activate_vtbl, g_factory_vtbl};
    WrtAgileInit(f, &g_client_factory, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}
