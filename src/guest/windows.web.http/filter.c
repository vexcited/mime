/*
 * HttpBaseProtocolFilter: the settings of the transport and the send itself, a request of wininet. the send is over
 * once the headers of the response are in; its content is read later from the same request handle. redirects,
 * decompression, the cache, cookies and the proxy are wininet's, set from the filter.
 */
#include "windows_web_http_private.h"
#include <rtl.h>

struct FILTER {
    WRT_AGILE Object;
    SRWLOCK Lock;
    BOOLEAN AllowAutoRedirect, AllowUI, AutomaticDecompression, UseProxy;
    UINT32 MaxConnections;
    INT32 MaxVersion, CookieUsage, ReadBehavior, WriteBehavior;
    IUnknown *ClientCertificate, *ProxyCredential, *ServerCredential, *Ignorable, *Cookies;
    WRT_EVENT Validation;
    HINTERNET Session;
    BOOL SessionProxied, SessionHttp2, Closed;
    HWND Window;
};

static FILTER *filter_of(void *iface)
{
    return (FILTER *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT get_flag(void *This, BOOLEAN *field, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = *field;
    return S_OK;
}

static HRESULT get_number(INT32 *field, INT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = *field;
    return S_OK;
}

static HRESULT get_object(FILTER *f, IUnknown **field, void **out)
{
    if (!out)
        return E_POINTER;
    AcquireSRWLockShared(&f->Lock);
    *out = *field;
    HttpAddRef(*out);
    ReleaseSRWLockShared(&f->Lock);
    return S_OK;
}

static HRESULT put_object(FILTER *f, IUnknown **field, IUnknown *value)
{
    HttpAddRef(value);
    AcquireSRWLockExclusive(&f->Lock);
    IUnknown *old = *field;
    *field = value;
    ReleaseSRWLockExclusive(&f->Lock);
    HttpRelease(old);
    return S_OK;
}

#define FLAG_ACCESSORS(name, field)                                                                                    \
    static HRESULT STDMETHODCALLTYPE get_##name(void *This, BOOLEAN *out)                                              \
    {                                                                                                                  \
        return get_flag(This, &filter_of(This)->field, out);                                                           \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE put_##name(void *This, BOOLEAN value)                                             \
    {                                                                                                                  \
        filter_of(This)->field = value != 0;                                                                           \
        return S_OK;                                                                                                   \
    }

FLAG_ACCESSORS(redirect, AllowAutoRedirect)
FLAG_ACCESSORS(ui, AllowUI)
FLAG_ACCESSORS(decompression, AutomaticDecompression)
FLAG_ACCESSORS(proxy, UseProxy)

/* ------------------------------------------------------------------ HttpCacheControl */

typedef struct CACHE {
    WRT_AGILE Object;
    FILTER *Filter;
} CACHE;

static FILTER *cache_filter(void *iface)
{
    return ((CACHE *)((WRT_IFACE *)iface)->Owner)->Filter;
}

static HRESULT STDMETHODCALLTYPE cache_get_read(void *This, INT32 *out)
{
    return get_number(&cache_filter(This)->ReadBehavior, out);
}

/* HttpCacheReadBehavior: Default, MostRecent, OnlyFromCache, NoCache. */
static HRESULT STDMETHODCALLTYPE cache_put_read(void *This, INT32 value)
{
    if (value < 0 || value > 3)
        return E_INVALIDARG;
    cache_filter(This)->ReadBehavior = value;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cache_get_write(void *This, INT32 *out)
{
    return get_number(&cache_filter(This)->WriteBehavior, out);
}

/* HttpCacheWriteBehavior: Default, NoCache. */
static HRESULT STDMETHODCALLTYPE cache_put_write(void *This, INT32 value)
{
    if (value < 0 || value > 1)
        return E_INVALIDARG;
    cache_filter(This)->WriteBehavior = value;
    return S_OK;
}

static const void *const g_cache_vtbl[] = {WRT_SLOTS_INSPECTABLE, cache_get_read, cache_put_read, cache_get_write,
                                           cache_put_write};

static void cache_destroy(WRT_OBJECT *object)
{
    CACHE *c = (CACHE *)object;
    HttpRelease(HttpFilterIface(c->Filter));
    HeapFree(GetProcessHeap(), 0, c);
}

static const WRT_CLASS g_cache_class = {L"Windows.Web.Http.Filters.HttpCacheControl", 1, {&IID_IHttpCacheControl}, 0,
                                        cache_destroy};

static HRESULT STDMETHODCALLTYPE get_cache_control(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    CACHE *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_cache_vtbl};
    WrtAgileInit(&c->Object, &g_cache_class, vtables);
    c->Filter = filter_of(This);
    HttpAddRef(HttpFilterIface(c->Filter));
    *out = WrtAgileIface(&c->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ IHttpBaseProtocolFilter and its versions */

static HRESULT STDMETHODCALLTYPE get_client_certificate(void *This, void **out)
{
    return get_object(filter_of(This), &filter_of(This)->ClientCertificate, out);
}

static HRESULT STDMETHODCALLTYPE put_client_certificate(void *This, IUnknown *value)
{
    return put_object(filter_of(This), &filter_of(This)->ClientCertificate, value);
}

static HRESULT STDMETHODCALLTYPE get_max_connections(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = filter_of(This)->MaxConnections;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE put_max_connections(void *This, UINT32 value)
{
    if (!value)
        return E_INVALIDARG;
    filter_of(This)->MaxConnections = value;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_proxy_credential(void *This, void **out)
{
    return get_object(filter_of(This), &filter_of(This)->ProxyCredential, out);
}

static HRESULT STDMETHODCALLTYPE put_proxy_credential(void *This, IUnknown *value)
{
    return put_object(filter_of(This), &filter_of(This)->ProxyCredential, value);
}

static HRESULT STDMETHODCALLTYPE get_server_credential(void *This, void **out)
{
    return get_object(filter_of(This), &filter_of(This)->ServerCredential, out);
}

static HRESULT STDMETHODCALLTYPE put_server_credential(void *This, IUnknown *value)
{
    return put_object(filter_of(This), &filter_of(This)->ServerCredential, value);
}

/* one manager a filter, over the jar of wininet every filter shares. */
static HRESULT STDMETHODCALLTYPE get_cookie_manager(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    FILTER *f = filter_of(This);
    IUnknown *made = nullptr;
    AcquireSRWLockShared(&f->Lock);
    BOOL have = f->Cookies != nullptr;
    ReleaseSRWLockShared(&f->Lock);
    if (!have) {
        HRESULT hr = HttpCookieManagerNew((void **)&made);
        if (FAILED(hr))
            return hr;
        AcquireSRWLockExclusive(&f->Lock);
        if (!f->Cookies) {
            f->Cookies = made;
            made = nullptr;
        }
        ReleaseSRWLockExclusive(&f->Lock);
        HttpRelease(made);
    }
    return get_object(f, &f->Cookies, out);
}

static HRESULT STDMETHODCALLTYPE get_ignorable(void *This, void **out)
{
    return get_object(filter_of(This), &filter_of(This)->Ignorable, out);
}

static const void *const g_filter_vtbl[] = {
    WRT_SLOTS_INSPECTABLE, get_redirect,           put_redirect,          get_ui,
    put_ui,                get_decompression,      put_decompression,     get_cache_control,
    get_cookie_manager,    get_client_certificate, put_client_certificate, get_ignorable,
    get_max_connections,   put_max_connections,    get_proxy_credential,  put_proxy_credential,
    get_server_credential, put_server_credential,  get_proxy,             put_proxy};

/* HttpVersion: None, Http10, Http11, Http20. */
static HRESULT STDMETHODCALLTYPE get_max_version(void *This, INT32 *out)
{
    return get_number(&filter_of(This)->MaxVersion, out);
}

static HRESULT STDMETHODCALLTYPE put_max_version(void *This, INT32 value)
{
    if (value < 0 || value > 3)
        return E_INVALIDARG;
    filter_of(This)->MaxVersion = value;
    return S_OK;
}

/* HttpCookieUsageBehavior: Default, NoCookies. */
static HRESULT STDMETHODCALLTYPE get_cookie_usage(void *This, INT32 *out)
{
    return get_number(&filter_of(This)->CookieUsage, out);
}

static HRESULT STDMETHODCALLTYPE put_cookie_usage(void *This, INT32 value)
{
    if (value < 0 || value > 1)
        return E_INVALIDARG;
    filter_of(This)->CookieUsage = value;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE clear_authentication_cache(void *This)
{
    return S_OK;
}

/* the handlers of ServerCustomValidationRequested are called while each request over https is being sent. */
static HRESULT STDMETHODCALLTYPE add_validation(void *This, IUnknown *handler, EventRegistrationToken *token)
{
    if (!handler)
        return E_INVALIDARG;
    return WrtEventAdd(&filter_of(This)->Validation, (IWrtEventHandler *)handler, token);
}

static HRESULT STDMETHODCALLTYPE remove_validation(void *This, EventRegistrationToken token)
{
    return WrtEventRemove(&filter_of(This)->Validation, token);
}

/* the filter of no particular user. */
static HRESULT STDMETHODCALLTYPE get_user(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    return S_OK;
}

static const void *const g_filter2_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_max_version, put_max_version};
static const void *const g_filter3_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_cookie_usage, put_cookie_usage};
static const void *const g_filter4_vtbl[] = {WRT_SLOTS_INSPECTABLE, add_validation, remove_validation,
                                             clear_authentication_cache};
static const void *const g_filter5_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_user};

/* ------------------------------------------------------------------ ServerCustomValidationRequested */

MIME_DEFINE_GUID(IID_IHttpServerCustomValidationRequestedEventArgs, 0x3165FE32, 0xE7DD, 0x48B7, 0xA3, 0x61, 0x93,
                 0x9C, 0x75, 0x0E, 0x63, 0xCC);
MIME_DEFINE_GUID(IID_IDeferralFactory, 0x65A1ECC5, 0x3FB5, 0x4832, 0x8C, 0xA9, 0xF0, 0x61, 0xB2, 0x81, 0xD1, 0x3A);
MIME_DEFINE_GUID(IID_DeferralCompletedHandler, 0xED32A372, 0xF3C8, 0x4FAA, 0x9C, 0xFB, 0x47, 0x01, 0x48, 0xDA, 0x38,
                 0x88);

/*
 * the arguments: the request message, whose transport information answers for the certificate, and the deferrals of
 * DeferrableEventArgs, which the send waits for once every handler returned.
 */
typedef struct VALIDATION {
    WRT_AGILE Object;
    IInspectable *Request;
    IUnknown *Transport;
    volatile LONG Pending;
    HANDLE Done;
    volatile LONG Rejected;
} VALIDATION;

static VALIDATION *validation_of(void *iface)
{
    return (VALIDATION *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE validation_request(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = validation_of(This)->Request;
    HttpAddRef(*out);
    return S_OK;
}

/* the members of the transport information, slots 6 to 9 of IHttpTransportInformation. */
static HRESULT STDMETHODCALLTYPE validation_certificate(void *This, void **out)
{
    IUnknown *t = validation_of(This)->Transport;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, void **))SLOT(t, 6))(t, out);
}

static HRESULT STDMETHODCALLTYPE validation_severity(void *This, INT32 *out)
{
    IUnknown *t = validation_of(This)->Transport;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, INT32 *))SLOT(t, 7))(t, out);
}

static HRESULT STDMETHODCALLTYPE validation_errors(void *This, void **out)
{
    IUnknown *t = validation_of(This)->Transport;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, void **))SLOT(t, 8))(t, out);
}

static HRESULT STDMETHODCALLTYPE validation_intermediates(void *This, void **out)
{
    IUnknown *t = validation_of(This)->Transport;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, void **))SLOT(t, 9))(t, out);
}

static HRESULT STDMETHODCALLTYPE validation_reject(void *This)
{
    validation_of(This)->Rejected = TRUE;
    return S_OK;
}

static void validation_done(VALIDATION *v)
{
    if (!InterlockedDecrement(&v->Pending))
        SetEvent(v->Done);
}

/* the DeferralCompletedHandler of one deferral, which holds the arguments until it is called. */
typedef struct COMPLETED {
    const void *const *Vtbl;
    volatile LONG Refs;
    VALIDATION *Validation;
    volatile LONG Called;
} COMPLETED;

static HRESULT STDMETHODCALLTYPE completed_query(COMPLETED *c, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAgileObject) ||
        IsEqualIID(riid, &IID_DeferralCompletedHandler)) {
        InterlockedIncrement(&c->Refs);
        *out = c;
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE completed_add_ref(COMPLETED *c)
{
    return (ULONG)InterlockedIncrement(&c->Refs);
}

/* as with windows, a deferral that is let go without being completed holds the request. */
static ULONG STDMETHODCALLTYPE completed_release(COMPLETED *c)
{
    LONG refs = InterlockedDecrement(&c->Refs);
    if (!refs) {
        HttpRelease(WrtAgileIface(&c->Validation->Object));
        HeapFree(GetProcessHeap(), 0, c);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE completed_invoke(COMPLETED *c)
{
    if (!InterlockedExchange(&c->Called, TRUE))
        validation_done(c->Validation);
    return S_OK;
}

static const void *const g_completed_vtbl[] = {completed_query, completed_add_ref, completed_release,
                                               completed_invoke};

/* a Windows.Foundation.Deferral of wintypes, completed through its handler. */
static HRESULT STDMETHODCALLTYPE validation_deferral(void *This, void **out)
{
    static const WCHAR name[] = L"Windows.Foundation.Deferral";
    if (!out)
        return E_POINTER;
    *out = nullptr;
    VALIDATION *v = validation_of(This);
    COMPLETED *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c)
        return E_OUTOFMEMORY;
    c->Vtbl = g_completed_vtbl;
    c->Refs = 1;
    c->Validation = v;
    HttpAddRef(This);
    InterlockedIncrement(&v->Pending);
    HSTRING_HEADER header;
    HSTRING class_id;
    void *factory = nullptr;
    HRESULT hr = WindowsCreateStringReference(name, RTL_NUMBER_OF(name) - 1, &header, &class_id);
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(class_id, &IID_IDeferralFactory, &factory);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, void *, void **))SLOT(factory, 6))(factory, c, out);
    HttpRelease(factory);
    if (FAILED(hr))
        completed_invoke(c);
    completed_release(c);
    return hr;
}

static HRESULT STDMETHODCALLTYPE validation_to_string(void *This, HSTRING *out)
{
    IUnknown *string = nullptr;
    IUnknown *t = validation_of(This)->Transport;
    HRESULT hr = t->lpVtbl->QueryInterface(t, &IID_IWrtStringable, (void **)&string);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(string, 6))(string, out);
    HttpRelease(string);
    return hr;
}

static const void *const g_validation_vtbl[] = {WRT_SLOTS_INSPECTABLE,    validation_request,
                                                validation_certificate,   validation_severity,
                                                validation_errors,        validation_intermediates,
                                                validation_reject,        validation_deferral};
static const void *const g_validation_string_vtbl[] = {WRT_SLOTS_INSPECTABLE, validation_to_string};

static void validation_destroy(WRT_OBJECT *object)
{
    VALIDATION *v = (VALIDATION *)object;
    HttpRelease(v->Request);
    HttpRelease(v->Transport);
    if (v->Done)
        CloseHandle(v->Done);
    HeapFree(GetProcessHeap(), 0, v);
}

static const WRT_CLASS g_validation_class = {L"Windows.Web.Http.Filters.HttpServerCustomValidationRequestedEventArgs",
                                             3,
                                             {&IID_IHttpServerCustomValidationRequestedEventArgs,
                                              &IID_IWeakReferenceSource, &IID_IWrtStringable},
                                             0,
                                             validation_destroy};

/* the handlers of the filter called with the request, then the deferrals waited for: whether it is rejected. */
static BOOL validate(FILTER *f, REQUEST *request)
{
    VALIDATION *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v)
        return FALSE;
    const void *vtables[] = {g_validation_vtbl, &WrtWeakSourceVtbl, g_validation_string_vtbl};
    WrtAgileInit(&v->Object, &g_validation_class, vtables);
    v->Request = HttpRequestIface(request);
    HttpAddRef(v->Request);
    v->Transport = HttpRequestTransport(request);
    v->Pending = 1;
    v->Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    IInspectable *args = WrtAgileIface(&v->Object);
    if (!v->Done) {
        HttpRelease(args);
        return FALSE;
    }
    WrtEventInvoke(&f->Validation, HttpFilterIface(f), args);
    validation_done(v);
    WaitForSingleObject(v->Done, INFINITE);
    BOOL rejected = v->Rejected != 0;
    HttpRelease(args);
    return rejected;
}

/* ------------------------------------------------------------------ the send */

static HRESULT last_error(void)
{
    DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

static HINTERNET session_of(FILTER *f)
{
    AcquireSRWLockExclusive(&f->Lock);
    BOOL http2 = f->MaxVersion == 3;
    if (f->Session && (f->SessionProxied != (BOOL)f->UseProxy || f->SessionHttp2 != http2)) {
        InternetCloseHandle(f->Session);
        f->Session = nullptr;
    }
    if (!f->Session) {
        f->Session = InternetOpenW(nullptr, f->UseProxy ? INTERNET_OPEN_TYPE_PRECONFIG : INTERNET_OPEN_TYPE_DIRECT,
                                   nullptr, nullptr, 0);
        f->SessionProxied = f->UseProxy;
        f->SessionHttp2 = http2;
        /* HttpSession::Initialize of genuine lets wininet speak http/2 when the filter allows it. */
        DWORD protocols = HTTP_PROTOCOL_FLAG_HTTP2;
        if (f->Session && http2)
            InternetSetOptionW(f->Session, INTERNET_OPTION_ENABLE_HTTP_PROTOCOL, &protocols, sizeof(protocols));
    }
    HINTERNET session = f->Session;
    ReleaseSRWLockExclusive(&f->Lock);
    return session;
}

static WCHAR *copy_range(const WCHAR *text, SIZE_T length)
{
    WCHAR *out = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
    if (out) {
        if (length)
            memcpy(out, text, length * sizeof(WCHAR));
        out[length] = 0;
    }
    return out;
}

/* a string the request answers for that query, a heap string, nullptr when it has none. */
static WCHAR *query_text(HINTERNET request, DWORD level)
{
    DWORD size = 0;
    HttpQueryInfoW(request, level, nullptr, &size, nullptr);
    if (!size)
        return nullptr;
    WCHAR *text = HeapAlloc(GetProcessHeap(), 0, size + sizeof(WCHAR));
    if (text && !HttpQueryInfoW(request, level, text, &size, nullptr)) {
        HeapFree(GetProcessHeap(), 0, text);
        return nullptr;
    }
    if (text)
        text[size / sizeof(WCHAR)] = 0;
    return text;
}

static void split_headers(const WCHAR *raw, HEADERS *response, HEADERS *content)
{
    const WCHAR *line = wcsstr(raw, L"\r\n");
    while (line && line[2]) {
        line += 2;
        const WCHAR *end = wcsstr(line, L"\r\n");
        SIZE_T length = end ? (SIZE_T)(end - line) : wcslen(line);
        const WCHAR *colon = line;
        while (colon < line + length && *colon != L':')
            colon++;
        if (colon > line && colon < line + length) {
            SIZE_T name_length = (SIZE_T)(colon - line);
            HEADERS *to = HttpIsContentHeader(line, name_length) ? content : response;
            HttpHeadersAppend(to, line, name_length, colon + 1, length - name_length - 1);
        }
        line = end;
    }
}

static INT32 version_of(const WCHAR *text)
{
    if (!text)
        return 2;
    if (!wcscmp(text, L"HTTP/1.0"))
        return 1;
    if (!wcsncmp(text, L"HTTP/2", 6))
        return 3;
    return 2;
}

/* the user name and the password of an IPasswordCredential, set on the handle with those options. */
static HRESULT apply_credential(HINTERNET request, IUnknown *credential, DWORD user_option, DWORD password_option)
{
    if (!credential)
        return S_OK;
    IUnknown *password_credential;
    HRESULT hr =
        credential->lpVtbl->QueryInterface(credential, &IID_IPasswordCredential, (void **)&password_credential);
    if (FAILED(hr))
        return hr;
    HSTRING user = nullptr, password = nullptr;
    hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(password_credential, 8))(password_credential, &user);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(password_credential, 10))(password_credential,
                                                                                            &password);
    password_credential->lpVtbl->Release(password_credential);
    UINT32 u = 0, p = 0;
    const WCHAR *user_text = WindowsGetStringRawBuffer(user, &u);
    const WCHAR *password_text = WindowsGetStringRawBuffer(password, &p);
    if (SUCCEEDED(hr) && !InternetSetOptionW(request, user_option, (void *)user_text, u))
        hr = last_error();
    if (SUCCEEDED(hr) && !InternetSetOptionW(request, password_option, (void *)password_text, p))
        hr = last_error();
    WindowsDeleteString(user);
    WindowsDeleteString(password);
    return hr;
}

/* ApplySecurityFlags of genuine: the security flags of the request with more set. */
static HRESULT add_security_flags(HINTERNET request, DWORD flags)
{
    DWORD current = 0, size = sizeof(current);
    if (!InternetQueryOptionW(request, INTERNET_OPTION_SECURITY_FLAGS, &current, &size))
        return last_error();
    current |= flags;
    if (!InternetSetOptionW(request, INTERNET_OPTION_SECURITY_FLAGS, &current, size))
        return last_error();
    return S_OK;
}

HRESULT HttpFilterApply(FILTER *f, HINTERNET request, DWORD *ignorable)
{
    INT32 *errors;
    UINT32 count;
    HRESULT hr = HttpEnumVectorItems(f->Ignorable, &errors, &count);
    if (FAILED(hr))
        return hr;
    DWORD flags = 0;
    for (UINT32 i = 0; i < count; i++) {
        /* ChainValidationResult: Untrusted, Expired, IncompleteChain, WrongUsage, InvalidName, the revocations. */
        if (errors[i] == 1 || errors[i] == 4)
            flags |= SECURITY_FLAG_IGNORE_UNKNOWN_CA;
        else if (errors[i] == 3)
            flags |= SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
        else if (errors[i] == 6)
            flags |= SECURITY_FLAG_IGNORE_WRONG_USAGE;
        else if (errors[i] == 7)
            flags |= SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
        else if (errors[i] == 11 || errors[i] == 12)
            flags |= SECURITY_FLAG_IGNORE_REVOCATION;
    }
    HeapFree(GetProcessHeap(), 0, errors);
    *ignorable = flags;
    AcquireSRWLockShared(&f->Lock);
    IUnknown *server = f->ServerCredential, *proxy = f->ProxyCredential;
    HttpAddRef(server);
    HttpAddRef(proxy);
    ReleaseSRWLockShared(&f->Lock);
    hr = apply_credential(request, server, INTERNET_OPTION_USERNAME, INTERNET_OPTION_PASSWORD);
    if (SUCCEEDED(hr))
        hr = apply_credential(request, proxy, INTERNET_OPTION_PROXY_USERNAME, INTERNET_OPTION_PROXY_PASSWORD);
    HttpRelease(server);
    HttpRelease(proxy);
    return hr;
}

/* a send running on the thread pool, and the transfer it may have to close when canceled. */
typedef struct SEND {
    FILTER *Filter;
    REQUEST *Request;
    INT32 Option;
    SEND_RESULT Result;
    SRWLOCK Lock;
    TRANSFER *Live;
    HRESULT Refused;
} SEND;

/*
 * HttpRequestContext::InternetStatusCallback and SendRequestOperation::SendingRequestCallback: when a request is being
 * sent, after the handshake of a secure connection, the message takes the url wininet sends to and the transport
 * information of the connection, and the filter's handlers may reject the server, which closes the request.
 */
static void CALLBACK status_callback(HINTERNET handle, DWORD_PTR context, DWORD status, LPVOID info, DWORD length)
{
    if (status != INTERNET_STATUS_SENDING_REQUEST)
        return;
    SEND *send = (SEND *)context;
    WCHAR *url = nullptr;
    DWORD size = 0;
    InternetQueryOptionW(handle, INTERNET_OPTION_URL, nullptr, &size);
    if (size && (url = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2 * sizeof(WCHAR))) &&
        !InternetQueryOptionW(handle, INTERNET_OPTION_URL, url, &size))
        url[0] = 0;
    if (!url || !*url) {
        HeapFree(GetProcessHeap(), 0, url);
        return;
    }
    HttpRequestSending(send->Request, url);
    IUnknown *transport = HttpRequestTransport(send->Request);
    HttpTransportUpdate(transport, handle, url);
    HttpRelease(transport);
    BOOL secure = !_wcsnicmp(url, L"https:", 6);
    HeapFree(GetProcessHeap(), 0, url);
    if (!secure || !WrtEventCount(&send->Filter->Validation))
        return;
    if (!validate(send->Filter, send->Request))
        return;
    send->Refused = INET_E_SECURITY_PROBLEM;
    AcquireSRWLockShared(&send->Lock);
    TRANSFER *t = send->Live;
    if (t)
        InterlockedIncrement(&t->Refs);
    ReleaseSRWLockShared(&send->Lock);
    if (t) {
        HttpTransferAbort(t);
        HttpTransferRelease(t);
    }
}

static void cancel_send(void *context)
{
    SEND *send = context;
    AcquireSRWLockShared(&send->Lock);
    TRANSFER *t = send->Live;
    if (t)
        InterlockedIncrement(&t->Refs);
    ReleaseSRWLockShared(&send->Lock);
    if (t) {
        HttpTransferAbort(t);
        HttpTransferRelease(t);
    }
}

static void free_send(void *context)
{
    SEND *send = context;
    HttpTransferRelease(send->Live);
    HttpRelease(HttpFilterIface(send->Filter));
    HttpRelease(HttpRequestIface(send->Request));
    HeapFree(GetProcessHeap(), 0, send);
}

static void report(WRT_ASYNC *operation, HTTP_PROGRESS *progress, INT32 stage)
{
    progress->Stage = stage;
    HttpReportProgress(operation, progress);
}

static BOOL canceled(WRT_ASYNC *operation)
{
    return operation && WrtAsyncCanceled(operation);
}

/* the body written 64 kib at a time, as wininet sends one of a known length. */
static HRESULT send_body(HINTERNET request, const BYTE *data, UINT64 size, WRT_ASYNC *operation,
                         HTTP_PROGRESS *progress)
{
    INTERNET_BUFFERSW buffers = {sizeof(buffers)};
    buffers.dwBufferTotal = (DWORD)size;
    if (size > 0xFFFFFFFFu)
        return E_INVALIDARG;
    if (!HttpSendRequestExW(request, &buffers, nullptr, 0, 0))
        return last_error();
    report(operation, progress, STAGE_SENDING_CONTENT);
    for (UINT64 sent = 0; sent < size;) {
        DWORD chunk = (DWORD)(size - sent < 0x10000 ? size - sent : 0x10000), written = 0;
        if (canceled(operation))
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        if (!InternetWriteFile(request, data + sent, chunk, &written))
            return last_error();
        sent += written;
        progress->BytesSent = sent;
        report(operation, progress, STAGE_SENDING_CONTENT);
    }
    report(operation, progress, STAGE_WAITING);
    if (!HttpEndRequestW(request, nullptr, 0, 0))
        return last_error();
    return S_OK;
}

static HRESULT send_request(SEND *send, WRT_ASYNC *operation, HTTP_PROGRESS *progress, RESPONSE **out)
{
    *out = nullptr;
    FILTER *f = send->Filter;
    HSTRING method = nullptr, url = nullptr;
    HEADERS *headers;
    IUnknown *body;
    HRESULT hr = HttpRequestParts(send->Request, &method, &url, &headers, &body);
    if (FAILED(hr))
        return hr;
    TRANSFER *transfer = nullptr;
    WCHAR *host = nullptr, *object = nullptr, *user = nullptr, *password = nullptr, *text = nullptr;
    WCHAR *method_text = nullptr, *body_headers = nullptr;
    BYTE *body_data = nullptr;
    UINT64 body_size = 0;
    BOOL body_owned = FALSE;
    if (body)
        hr = HttpContentBody(body, &body_data, &body_size, &body_owned, &body_headers);
    UINT32 url_length = 0, method_length = 0;
    const WCHAR *url_raw = WindowsGetStringRawBuffer(url, &url_length);
    const WCHAR *method_raw = WindowsGetStringRawBuffer(method, &method_length);
    URL_COMPONENTSW parts = {sizeof(parts)};
    parts.dwSchemeLength = parts.dwHostNameLength = parts.dwUserNameLength = parts.dwPasswordLength = 1;
    parts.dwUrlPathLength = parts.dwExtraInfoLength = 1;
    if (SUCCEEDED(hr) && !InternetCrackUrlW(url_raw, url_length, 0, &parts))
        hr = last_error();
    if (SUCCEEDED(hr) && parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS)
        hr = E_INVALIDARG;
    if (SUCCEEDED(hr)) {
        host = copy_range(parts.lpszHostName, parts.dwHostNameLength);
        user = parts.dwUserNameLength ? copy_range(parts.lpszUserName, parts.dwUserNameLength) : nullptr;
        password = parts.dwPasswordLength ? copy_range(parts.lpszPassword, parts.dwPasswordLength) : nullptr;
        SIZE_T path_length = parts.dwUrlPathLength + parts.dwExtraInfoLength;
        object = path_length ? copy_range(parts.lpszUrlPath, path_length) : copy_range(L"/", 1);
        /* the fragment of a uri is never sent. */
        WCHAR *hash = object ? wcschr(object, L'#') : nullptr;
        if (hash)
            *hash = 0;
        method_text = copy_range(method_raw, method_length);
        if (!host || !object || !method_text)
            hr = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr) && body && body_size) {
        progress->TotalBytesToSend = nullptr;
        HttpBoxUInt64(body_size, (void **)&progress->TotalBytesToSend);
    }
    report(operation, progress, STAGE_CONNECTING);
    HINTERNET session = SUCCEEDED(hr) ? session_of(f) : nullptr;
    if (SUCCEEDED(hr) && !session)
        hr = last_error();
    if (SUCCEEDED(hr)) {
        transfer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*transfer));
        if (!transfer)
            hr = E_OUTOFMEMORY;
        else
            transfer->Refs = 1;
    }
    if (SUCCEEDED(hr)) {
        transfer->Connection =
            InternetConnectW(session, host, parts.nPort, user, password, INTERNET_SERVICE_HTTP, 0, 0);
        if (!transfer->Connection)
            hr = last_error();
    }
    if (SUCCEEDED(hr)) {
        DWORD flags = INTERNET_FLAG_KEEP_CONNECTION;
        if (parts.nScheme == INTERNET_SCHEME_HTTPS)
            flags |= INTERNET_FLAG_SECURE;
        if (!f->AllowAutoRedirect)
            flags |= INTERNET_FLAG_NO_AUTO_REDIRECT;
        if (!f->AllowUI)
            flags |= INTERNET_FLAG_NO_UI;
        if (f->ReadBehavior == 1)
            flags |= INTERNET_FLAG_RESYNCHRONIZE;
        else if (f->ReadBehavior == 2)
            flags |= INTERNET_FLAG_FROM_CACHE;
        else if (f->ReadBehavior == 3)
            flags |= INTERNET_FLAG_RELOAD | INTERNET_FLAG_PRAGMA_NOCACHE;
        if (f->WriteBehavior == 1)
            flags |= INTERNET_FLAG_NO_CACHE_WRITE;
        if (f->CookieUsage == 1)
            flags |= INTERNET_FLAG_NO_COOKIES;
        transfer->Request = HttpOpenRequestW(transfer->Connection, method_text, object, nullptr, nullptr, nullptr,
                                             flags, (DWORD_PTR)send);
        if (!transfer->Request)
            hr = last_error();
        else
            InternetSetStatusCallbackW(transfer->Request, status_callback);
    }
    if (SUCCEEDED(hr)) {
        AcquireSRWLockExclusive(&send->Lock);
        InterlockedIncrement(&transfer->Refs);
        send->Live = transfer;
        ReleaseSRWLockExclusive(&send->Lock);
        if (canceled(operation))
            hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    if (SUCCEEDED(hr) && f->AutomaticDecompression) {
        BOOL on = TRUE;
        InternetSetOptionW(transfer->Request, INTERNET_OPTION_HTTP_DECODING, &on, sizeof(on));
        /* CreateInternalRequest of genuine asks for the codings in the headers of the message itself. */
        WCHAR *codings = HttpHeadersFind(headers, L"Accept-Encoding");
        if (!codings)
            hr = HttpHeadersAppend(headers, L"Accept-Encoding", 15, L"gzip, deflate", 13);
        HeapFree(GetProcessHeap(), 0, codings);
    }
    DWORD ignorable = 0;
    if (SUCCEEDED(hr))
        hr = HttpFilterApply(f, transfer->Request, &ignorable);
    if (SUCCEEDED(hr)) {
        text = HttpHeadersText(headers);
        if (!text)
            hr = E_OUTOFMEMORY;
        else if (*text && !HttpAddRequestHeadersW(transfer->Request, text, (DWORD)-1,
                                                   HTTP_ADDREQ_FLAG_ADD | HTTP_ADDREQ_FLAG_REPLACE))
            hr = last_error();
    }
    if (SUCCEEDED(hr) && body && body_headers && *body_headers &&
        !HttpAddRequestHeadersW(transfer->Request, body_headers, (DWORD)-1,
                                HTTP_ADDREQ_FLAG_ADD | HTTP_ADDREQ_FLAG_REPLACE))
        hr = last_error();
    report(operation, progress, STAGE_SENDING_HEADERS);
    /*
     * HandleWininetError of genuine: a failed revocation check is let through, the certificate errors the filter
     * may ignore are ignored once they happen, and the request is sent again.
     */
    BOOL revocation_ignored = FALSE;
    for (BOOL again = SUCCEEDED(hr); again;) {
        again = FALSE;
        if (body)
            hr = send_body(transfer->Request, body_data, body_size, operation, progress);
        else if (!HttpSendRequestW(transfer->Request, nullptr, 0, nullptr, 0))
            hr = last_error();
        if (hr == HRESULT_FROM_WIN32(ERROR_INTERNET_SEC_CERT_REV_FAILED) && !revocation_ignored &&
            !canceled(operation)) {
            revocation_ignored = TRUE;
            again = SUCCEEDED(hr = add_security_flags(transfer->Request, SECURITY_FLAG_IGNORE_REVOCATION));
        } else if (ignorable && !canceled(operation) &&
                   (hr == HRESULT_FROM_WIN32(ERROR_INTERNET_SEC_CERT_DATE_INVALID) ||
                    hr == HRESULT_FROM_WIN32(ERROR_INTERNET_SEC_CERT_CN_INVALID) ||
                    hr == HRESULT_FROM_WIN32(ERROR_INTERNET_INVALID_CA) ||
                    hr == HRESULT_FROM_WIN32(ERROR_INTERNET_SEC_CERT_ERRORS))) {
            again = SUCCEEDED(hr = add_security_flags(transfer->Request, ignorable));
            ignorable = 0;
        }
    }
    if (FAILED(hr) && canceled(operation))
        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    /* the content is read later, when the send is gone. */
    HINTERNET sent = transfer ? transfer->Request : nullptr;
    if (sent)
        InternetSetStatusCallbackW(sent, nullptr);
    /* a request a handler rejected fails with INET_E_SECURITY_PROBLEM, whatever wininet made of its closing. */
    if (send->Refused)
        hr = send->Refused;
    DWORD status = 0, size = sizeof(status);
    if (SUCCEEDED(hr) &&
        !HttpQueryInfoW(transfer->Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &size, nullptr))
        hr = last_error();
    report(operation, progress, STAGE_RECEIVING_HEADERS);
    WCHAR *reason = nullptr, *version = nullptr, *raw = nullptr;
    if (SUCCEEDED(hr)) {
        reason = query_text(transfer->Request, HTTP_QUERY_STATUS_TEXT);
        version = query_text(transfer->Request, HTTP_QUERY_VERSION);
        raw = query_text(transfer->Request, HTTP_QUERY_RAW_HEADERS_CRLF);
    }
    RESPONSE *response = nullptr;
    CONTENT *content = nullptr;
    if (SUCCEEDED(hr))
        hr = HttpResponseNew(status, &response);
    /* the content takes the request handle over, even when it fails. */
    if (SUCCEEDED(hr)) {
        hr = HttpContentNew(transfer, &content);
        transfer = nullptr;
    }
    if (SUCCEEDED(hr)) {
        if (raw)
            split_headers(raw, HttpResponseHeaders(response), HttpContentHeaders(content));
        IInspectable *request_iface = HttpRequestIface(send->Request);
        HttpAddRef(request_iface);
        HttpResponseFill(response, reason ? reason : L"", version_of(version), request_iface,
                         HttpContentIface(content));
    } else {
        if (content)
            HttpRelease(HttpContentIface(content));
        if (response)
            HttpRelease(HttpResponseIface(response));
        response = nullptr;
    }
    HeapFree(GetProcessHeap(), 0, reason);
    HeapFree(GetProcessHeap(), 0, version);
    HeapFree(GetProcessHeap(), 0, raw);
    HttpTransferRelease(transfer);
    HeapFree(GetProcessHeap(), 0, host);
    HeapFree(GetProcessHeap(), 0, object);
    HeapFree(GetProcessHeap(), 0, user);
    HeapFree(GetProcessHeap(), 0, password);
    HeapFree(GetProcessHeap(), 0, text);
    HeapFree(GetProcessHeap(), 0, method_text);
    HeapFree(GetProcessHeap(), 0, body_headers);
    if (body_owned)
        HeapFree(GetProcessHeap(), 0, body_data);
    HttpRelease(body);
    WindowsDeleteString(method);
    WindowsDeleteString(url);
    *out = response;
    return hr;
}

static const WRT_ASYNC_TYPE g_results[] = {
    [RESULT_RESPONSE] = {L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpResponseMessage, "
                         L"Windows.Web.Http.HttpProgress>",
                         &IID_IAsyncOperationWithProgress_Response, WRT_RESULT_OBJECT, TRUE, &IID_Completed_Response, &IID_Progress_Response},
    [RESULT_BUFFER] = {L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, "
                       L"Windows.Web.Http.HttpProgress>",
                       &IID_IAsyncOperationWithProgress_Buffer_HttpProgress, WRT_RESULT_OBJECT, TRUE, &IID_Completed_Buffer_HP, &IID_Progress_Buffer_HP},
    [RESULT_STREAM] = {L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IInputStream, "
                       L"Windows.Web.Http.HttpProgress>",
                       &IID_IAsyncOperationWithProgress_InputStream_HttpProgress, WRT_RESULT_OBJECT, TRUE, &IID_Completed_Stream_HP, &IID_Progress_Stream_HP},
    [RESULT_STRING] = {L"Windows.Foundation.IAsyncOperationWithProgress`2<String, Windows.Web.Http.HttpProgress>",
                       &IID_IAsyncOperationWithProgress_String_HttpProgress, WRT_RESULT_STRING, TRUE, &IID_Completed_String_HP, &IID_Progress_String_HP},
    [RESULT_TRY_RESPONSE] = {L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpRequestResult, "
                             L"Windows.Web.Http.HttpProgress>",
                             &IID_IAsyncOperationWithProgress_RequestResult, WRT_RESULT_OBJECT, TRUE, &IID_Completed_RequestResult, &IID_Progress_RequestResult},
    [RESULT_TRY_BUFFER] = {L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpGetBufferResult, "
                           L"Windows.Web.Http.HttpProgress>",
                           &IID_IAsyncOperationWithProgress_GetBufferResult, WRT_RESULT_OBJECT, TRUE, &IID_Completed_GetBufferResult, &IID_Progress_GetBufferResult},
    [RESULT_TRY_STREAM] = {L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http."
                           L"HttpGetInputStreamResult, Windows.Web.Http.HttpProgress>",
                           &IID_IAsyncOperationWithProgress_GetInputStreamResult, WRT_RESULT_OBJECT, TRUE, &IID_Completed_GetInputStreamResult, &IID_Progress_GetInputStreamResult},
    [RESULT_TRY_STRING] = {L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpGetStringResult, "
                           L"Windows.Web.Http.HttpProgress>",
                           &IID_IAsyncOperationWithProgress_GetStringResult, WRT_RESULT_OBJECT, TRUE, &IID_Completed_GetStringResult, &IID_Progress_GetStringResult},
};

const WRT_ASYNC_TYPE *HttpSendOperationType(SEND_RESULT result)
{
    return &g_results[result];
}

/*
 * the send, then the content read as the result asks: all of it in memory unless only the headers are wanted or a
 * stream is; the content of a status other than 2xx fails a get, and a try gives its result object whatever happens.
 */
static void run_send(WRT_ASYNC *operation, void *context)
{
    SEND *send = context;
    HTTP_PROGRESS progress = {};
    RESPONSE *response = nullptr;
    HRESULT hr = send_request(send, operation, &progress, &response);
    IInspectable *content = response ? HttpResponseContent(response) : nullptr;
    CONTENT *c = HttpContentOf(content);
    SEND_RESULT kind = send->Result;
    BOOL get = kind != RESULT_RESPONSE && kind != RESULT_TRY_RESPONSE;
    /* measured on windows 11: a try of any kind fails on a status other than 2xx and keeps the response. */
    if (SUCCEEDED(hr) && (get || kind == RESULT_TRY_RESPONSE))
        hr = HttpStatusError(HttpResponseStatus(response));
    BOOL whole = kind == RESULT_BUFFER || kind == RESULT_STRING || kind == RESULT_TRY_BUFFER ||
                 kind == RESULT_TRY_STRING || (!get && send->Option == CONTENT_READ);
    if (SUCCEEDED(hr) && c && whole) {
        UINT64 length = 0;
        BOOLEAN known = FALSE;
        ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT64 *, BOOLEAN *))SLOT(content, 11))(content, &length, &known);
        if (known)
            HttpBoxUInt64(length, (void **)&progress.TotalBytesToReceive);
        hr = HttpContentBuffer(c, operation, &progress);
    }
    IUnknown *value = nullptr;
    HSTRING text = nullptr;
    if (SUCCEEDED(hr) && c) {
        if (kind == RESULT_BUFFER || kind == RESULT_TRY_BUFFER)
            hr = HttpContentBufferObject(c, (void **)&value);
        else if (kind == RESULT_STREAM || kind == RESULT_TRY_STREAM)
            hr = HttpContentInputStream(c, (void **)&value);
        else if (kind == RESULT_STRING || kind == RESULT_TRY_STRING)
            hr = HttpContentString(c, &text);
    }
    HttpRelease(content);
    HttpRelease(progress.TotalBytesToSend);
    HttpRelease(progress.TotalBytesToReceive);
    /* the request is the content's from here: read to its end, wininet closes it, as it does on windows. */
    AcquireSRWLockExclusive(&send->Lock);
    TRANSFER *live = send->Live;
    send->Live = nullptr;
    ReleaseSRWLockExclusive(&send->Lock);
    HttpTransferRelease(live);
    IUnknown *object = nullptr;
    if (kind >= RESULT_TRY_RESPONSE) {
        IInspectable *request = HttpRequestIface(send->Request);
        HttpAddRef(request);
        HRESULT made = HttpResultNew(kind, hr, request, response ? HttpResponseIface(response) : nullptr, value, text,
                                     &object);
        response = nullptr;
        value = nullptr;
        text = nullptr;
        hr = made;
    } else if (kind == RESULT_RESPONSE) {
        object = response ? (IUnknown *)HttpResponseIface(response) : nullptr;
        response = nullptr;
    } else {
        object = value;
        value = nullptr;
    }
    if (response)
        HttpRelease(HttpResponseIface(response));
    HttpRelease(value);
    WrtAsyncFinish(operation, hr, 0, SUCCEEDED(hr) ? object : nullptr, SUCCEEDED(hr) ? text : nullptr);
    if (FAILED(hr)) {
        HttpRelease(object);
        WindowsDeleteString(text);
    }
}

HRESULT HttpSendAsync(FILTER *f, REQUEST *request, INT32 option, SEND_RESULT result, void **out)
{
    *out = nullptr;
    SEND *send = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*send));
    if (!send)
        return E_OUTOFMEMORY;
    send->Filter = f;
    send->Request = request;
    send->Option = option;
    send->Result = result;
    InitializeSRWLock(&send->Lock);
    HttpAddRef(HttpFilterIface(f));
    HttpAddRef(HttpRequestIface(request));
    return WrtAsyncRun(&g_results[result], run_send, send, free_send, cancel_send, out);
}

/* the filter sends with the headers read, the client reading the content when it has to. */
static HRESULT STDMETHODCALLTYPE filter_send(void *This, IUnknown *message, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    REQUEST *request = HttpRequestOf(message);
    if (!request)
        return E_INVALIDARG;
    return HttpSendAsync(filter_of(This), request, HEADERS_READ, RESULT_RESPONSE, out);
}

static HRESULT STDMETHODCALLTYPE filter_close(void *This)
{
    FILTER *f = filter_of(This);
    AcquireSRWLockExclusive(&f->Lock);
    HINTERNET session = f->Session;
    f->Session = nullptr;
    f->Closed = TRUE;
    ReleaseSRWLockExclusive(&f->Lock);
    if (session)
        InternetCloseHandle(session);
    return S_OK;
}

/* the window the prompts of the filter are owned by. */
static HRESULT STDMETHODCALLTYPE filter_init_window(void *This, HWND window)
{
    FILTER *f = filter_of(This);
    if (f->Closed)
        return RO_E_CLOSED_;
    if (!window)
        return E_HANDLE;
    f->Window = window;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE filter_init_core_window(void *This, IUnknown *window)
{
    FILTER *f = filter_of(This);
    if (f->Closed)
        return RO_E_CLOSED_;
    if (!window)
        return E_POINTER;
    IUnknown *interop = nullptr;
    HRESULT hr = window->lpVtbl->QueryInterface(window, &IID_ICoreWindowInterop, (void **)&interop);
    if (SUCCEEDED(hr)) {
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HWND *))SLOT(interop, 3))(interop, &f->Window);
        interop->lpVtbl->Release(interop);
    }
    return hr;
}

static const void *const g_http_filter_vtbl[] = {WRT_SLOTS_INSPECTABLE, filter_send};
static const void *const g_closable_vtbl[] = {WRT_SLOTS_INSPECTABLE, filter_close};
static const void *const g_init_core_window_vtbl[] = {WRT_SLOTS_INSPECTABLE, filter_init_core_window};
static const void *const g_init_window_vtbl[] = {(const void *)WrtSlotQuery, (const void *)WrtSlotAddRef,
                                                  (const void *)WrtSlotRelease, filter_init_window};

static void filter_destroy(WRT_OBJECT *object)
{
    FILTER *f = (FILTER *)object;
    if (f->Session)
        InternetCloseHandle(f->Session);
    HttpRelease(f->ClientCertificate);
    HttpRelease(f->ProxyCredential);
    HttpRelease(f->ServerCredential);
    HttpRelease(f->Ignorable);
    HttpRelease(f->Cookies);
    WrtEventClear(&f->Validation);
    HeapFree(GetProcessHeap(), 0, f);
}

static const WRT_CLASS g_filter_class = {L"Windows.Web.Http.Filters.HttpBaseProtocolFilter",
                                         10,
                                         {&IID_IHttpBaseProtocolFilter, &IID_IWeakReferenceSource,
                                          &IID_IHttpBaseProtocolFilter2, &IID_IHttpBaseProtocolFilter3,
                                          &IID_IHttpBaseProtocolFilter4, &IID_IHttpBaseProtocolFilter5,
                                          &IID_IHttpFilter, &IID_IInitializeWithCoreWindow, &IID_IClosable,
                                          &IID_IInitializeWithWindow},
                                         1u << 9,
                                         filter_destroy};

HRESULT HttpFilterNew(FILTER **out)
{
    *out = nullptr;
    FILTER *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_filter_vtbl,      &WrtWeakSourceVtbl,      g_filter2_vtbl,  g_filter3_vtbl,
                             g_filter4_vtbl,     g_filter5_vtbl,          g_http_filter_vtbl, g_init_core_window_vtbl,
                             g_closable_vtbl,    g_init_window_vtbl};
    WrtAgileInit(&f->Object, &g_filter_class, vtables);
    InitializeSRWLock(&f->Lock);
    f->AllowAutoRedirect = f->AllowUI = f->AutomaticDecompression = f->UseProxy = TRUE;
    f->MaxConnections = 6;
    f->MaxVersion = 3;
    InitializeSRWLock(&f->Validation.Lock);
    HRESULT hr = HttpEnumVectorNew(&HttpChainValidationResults, FALSE, nullptr, 0, (void **)&f->Ignorable);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&f->Object));
        return hr;
    }
    *out = f;
    return S_OK;
}

IInspectable *HttpFilterIface(FILTER *f)
{
    return WrtAgileIface(&f->Object);
}

FILTER *HttpFilterOf(void *iface)
{
    if (!iface)
        return nullptr;
    const void *vtbl = ((WRT_IFACE *)iface)->Vtbl;
    return vtbl == g_filter_vtbl || vtbl == g_http_filter_vtbl || vtbl == g_closable_vtbl ? filter_of(iface)
                                                                                          : nullptr;
}

static HRESULT STDMETHODCALLTYPE filter_activate(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    FILTER *f;
    HRESULT hr = HttpFilterNew(&f);
    *out = SUCCEEDED(hr) ? HttpFilterIface(f) : nullptr;
    return hr;
}

static const void *const g_filter_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, filter_activate};

static void factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_filter_factory = {nullptr, 1, {&IID_IActivationFactory}, 0, factory_destroy};

HRESULT HttpFilterFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_filter_factory_vtbl};
    WrtAgileInit(f, &g_filter_factory, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}
