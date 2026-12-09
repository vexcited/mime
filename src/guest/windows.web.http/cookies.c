/*
 * HttpCookie, HttpCookieManager and HttpCookieCollection over the cookie jar of wininet, which the requests of the
 * filters share as on windows. a cookie is set through InternetSetCookieEx with its attributes, read back whole
 * through InternetGetCookieEx2, and deleted by setting it expired.
 */
#include "windows_web_http_private.h"
#include <rtl.h>

typedef struct INET_COOKIE2 {
    PWSTR Name, Value, Domain, Path;
    DWORD Flags;
    FILETIME Expires;
    BOOL ExpiresSet;
} INET_COOKIE2;

DWORD WINAPI InternetGetCookieEx2(LPCWSTR url, LPCWSTR name, DWORD flags, INET_COOKIE2 **cookies, DWORD *count);
VOID WINAPI InternetFreeCookies(INET_COOKIE2 *cookies, DWORD count);

#define COOKIE2_SECURE 0x1
#define COOKIE2_NON_SCRIPT 0x40

typedef struct COOKIE {
    WRT_AGILE Object;
    SRWLOCK Lock;
    HSTRING Name, Domain, Path, Value;
    BOOL HasExpires;
    INT64 Expires;
    BOOLEAN HttpOnly, Secure;
} COOKIE;

static COOKIE *cookie_of(void *iface)
{
    return (COOKIE *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT get_string(COOKIE *c, HSTRING *field, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    AcquireSRWLockShared(&c->Lock);
    HRESULT hr = WindowsDuplicateString(*field, out);
    ReleaseSRWLockShared(&c->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE cookie_get_name(void *This, HSTRING *out)
{
    return get_string(cookie_of(This), &cookie_of(This)->Name, out);
}

static HRESULT STDMETHODCALLTYPE cookie_get_domain(void *This, HSTRING *out)
{
    return get_string(cookie_of(This), &cookie_of(This)->Domain, out);
}

static HRESULT STDMETHODCALLTYPE cookie_get_path(void *This, HSTRING *out)
{
    return get_string(cookie_of(This), &cookie_of(This)->Path, out);
}

static HRESULT STDMETHODCALLTYPE cookie_get_expires(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    COOKIE *c = cookie_of(This);
    return c->HasExpires ? HttpBoxDateTime(c->Expires, out) : S_OK;
}

static HRESULT STDMETHODCALLTYPE cookie_put_expires(void *This, IUnknown *value)
{
    COOKIE *c = cookie_of(This);
    INT64 ticks = 0;
    if (value) {
        HRESULT hr = HttpUnbox64(value, &ticks);
        if (FAILED(hr))
            return hr;
    }
    c->HasExpires = value != nullptr;
    c->Expires = ticks;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cookie_get_http_only(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = cookie_of(This)->HttpOnly;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cookie_put_http_only(void *This, BOOLEAN value)
{
    cookie_of(This)->HttpOnly = value != 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cookie_get_secure(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = cookie_of(This)->Secure;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cookie_put_secure(void *This, BOOLEAN value)
{
    cookie_of(This)->Secure = value != 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cookie_get_value(void *This, HSTRING *out)
{
    return get_string(cookie_of(This), &cookie_of(This)->Value, out);
}

static HRESULT STDMETHODCALLTYPE cookie_put_value(void *This, HSTRING value)
{
    COOKIE *c = cookie_of(This);
    HSTRING copy;
    HRESULT hr = WindowsDuplicateString(value, &copy);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&c->Lock);
    HSTRING old = c->Value;
    c->Value = copy;
    ReleaseSRWLockExclusive(&c->Lock);
    WindowsDeleteString(old);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cookie_to_string(void *This, HSTRING *out)
{
    COOKIE *c = cookie_of(This);
    AcquireSRWLockShared(&c->Lock);
    HSTRING parts[3] = {c->Name, nullptr, c->Value};
    HSTRING_HEADER header;
    HRESULT hr = WindowsCreateStringReference(L"=", 1, &header, &parts[1]);
    HSTRING half = nullptr;
    if (SUCCEEDED(hr))
        hr = WindowsConcatString(parts[0], parts[1], &half);
    if (SUCCEEDED(hr))
        hr = WindowsConcatString(half, parts[2], out);
    WindowsDeleteString(half);
    ReleaseSRWLockShared(&c->Lock);
    return hr;
}

static const void *const g_cookie_vtbl[] = {WRT_SLOTS_INSPECTABLE, cookie_get_name,      cookie_get_domain,
                                            cookie_get_path,       cookie_get_expires,   cookie_put_expires,
                                            cookie_get_http_only,  cookie_put_http_only, cookie_get_secure,
                                            cookie_put_secure,     cookie_get_value,     cookie_put_value};
static const void *const g_cookie_string_vtbl[] = {WRT_SLOTS_INSPECTABLE, cookie_to_string};

static void cookie_destroy(WRT_OBJECT *object)
{
    COOKIE *c = (COOKIE *)object;
    WindowsDeleteString(c->Name);
    WindowsDeleteString(c->Domain);
    WindowsDeleteString(c->Path);
    WindowsDeleteString(c->Value);
    HeapFree(GetProcessHeap(), 0, c);
}

static const WRT_CLASS g_cookie_class = {
    L"Windows.Web.Http.HttpCookie", 3, {&IID_IHttpCookie, &IID_IWeakReferenceSource, &IID_IWrtStringable}, 0,
    cookie_destroy};

static HRESULT cookie_new(const WCHAR *name, SIZE_T n, const WCHAR *domain, SIZE_T d, const WCHAR *path, SIZE_T p,
                          COOKIE **out)
{
    *out = nullptr;
    COOKIE *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_cookie_vtbl, &WrtWeakSourceVtbl, g_cookie_string_vtbl};
    WrtAgileInit(&c->Object, &g_cookie_class, vtables);
    InitializeSRWLock(&c->Lock);
    HRESULT hr = HttpString(name, n, &c->Name);
    if (SUCCEEDED(hr))
        hr = HttpString(domain, d, &c->Domain);
    if (SUCCEEDED(hr))
        hr = HttpString(path, p, &c->Path);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&c->Object));
        return hr;
    }
    *out = c;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cookie_create(void *This, HSTRING name, HSTRING domain, HSTRING path, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    UINT32 n, d, p;
    const WCHAR *name_text = WindowsGetStringRawBuffer(name, &n);
    const WCHAR *domain_text = WindowsGetStringRawBuffer(domain, &d), *path_text = WindowsGetStringRawBuffer(path, &p);
    if (!n)
        return E_INVALIDARG;
    for (UINT32 i = 0; i < n; i++)
        if (name_text[i] <= 0x20 || name_text[i] == L'=' || name_text[i] == L';' || name_text[i] == L',')
            return E_INVALIDARG;
    COOKIE *c;
    HRESULT hr = cookie_new(name_text, n, domain_text, d, path_text, p, &c);
    if (SUCCEEDED(hr))
        *out = WrtAgileIface(&c->Object);
    return hr;
}

static HRESULT STDMETHODCALLTYPE no_activation(void *This, IInspectable **out)
{
    if (out)
        *out = nullptr;
    return E_NOTIMPL;
}

static const void *const g_activate_vtbl[] = {WRT_SLOTS_INSPECTABLE, no_activation};
static const void *const g_cookie_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, cookie_create};

static void factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_cookie_factory = {nullptr, 2, {&IID_IActivationFactory, &IID_IHttpCookieFactory}, 0,
                                           factory_destroy};

HRESULT HttpCookieFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_activate_vtbl, g_cookie_factory_vtbl};
    WrtAgileInit(f, &g_cookie_factory, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}

/* ------------------------------------------------------------------ HttpCookieCollection */

typedef struct COLLECTION {
    WRT_AGILE Object;
    IUnknown **Items;
    UINT32 Count, Index;
} COLLECTION;

static COLLECTION *collection_of(void *iface)
{
    return (COLLECTION *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE view_get_at(void *This, UINT32 index, IUnknown **out)
{
    if (!out)
        return E_POINTER;
    COLLECTION *c = collection_of(This);
    *out = index < c->Count ? c->Items[index] : nullptr;
    HttpAddRef(*out);
    return *out ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE view_get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = collection_of(This)->Count;
    return S_OK;
}

static IUnknown *identity(IUnknown *p)
{
    IUnknown *unknown = nullptr;
    if (p && SUCCEEDED(p->lpVtbl->QueryInterface(p, &IID_IUnknown, (void **)&unknown)))
        unknown->lpVtbl->Release(unknown);
    return unknown;
}

static HRESULT STDMETHODCALLTYPE view_index_of(void *This, IUnknown *value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    COLLECTION *c = collection_of(This);
    *index = 0;
    *found = FALSE;
    for (UINT32 i = 0; i < c->Count && !*found; i++)
        if (identity(c->Items[i]) == identity(value)) {
            *index = i;
            *found = TRUE;
        }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_get_many(void *This, UINT32 start, UINT32 capacity, IUnknown **items,
                                               UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    COLLECTION *c = collection_of(This);
    *actual = 0;
    if (start > c->Count)
        return E_BOUNDS_;
    for (UINT32 i = start; i < c->Count && *actual < capacity; i++) {
        items[*actual] = c->Items[i];
        HttpAddRef(items[(*actual)++]);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_current(void *This, IUnknown **out)
{
    if (!out)
        return E_POINTER;
    COLLECTION *c = collection_of(This);
    *out = c->Index < c->Count ? c->Items[c->Index] : nullptr;
    HttpAddRef(*out);
    return *out ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE iterator_has(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = collection_of(This)->Index < collection_of(This)->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    COLLECTION *c = collection_of(This);
    if (c->Index < c->Count)
        c->Index++;
    *out = c->Index < c->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_many(void *This, UINT32 capacity, IUnknown **items, UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    COLLECTION *c = collection_of(This);
    UINT32 n = 0;
    while (n < capacity && c->Index < c->Count) {
        items[n] = c->Items[c->Index++];
        HttpAddRef(items[n++]);
    }
    *actual = n;
    return S_OK;
}

static void collection_destroy(WRT_OBJECT *object)
{
    COLLECTION *c = (COLLECTION *)object;
    for (UINT32 i = 0; i < c->Count; i++)
        HttpRelease(c->Items[i]);
    HeapFree(GetProcessHeap(), 0, c->Items);
    HeapFree(GetProcessHeap(), 0, c);
}

static const void *const g_view_vtbl[] = {WRT_SLOTS_INSPECTABLE, view_get_at, view_get_size, view_index_of,
                                          view_get_many};
static const void *const g_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterator_current, iterator_has, iterator_next,
                                              iterator_many};
static HRESULT collection_new(BOOL iterator, IUnknown **items, UINT32 count, void **out);

static HRESULT STDMETHODCALLTYPE view_first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    COLLECTION *c = collection_of(This);
    IUnknown **items = HeapAlloc(GetProcessHeap(), 0, (c->Count ? c->Count : 1) * sizeof(IUnknown *));
    if (!items)
        return E_OUTOFMEMORY;
    for (UINT32 i = 0; i < c->Count; i++) {
        items[i] = c->Items[i];
        HttpAddRef(items[i]);
    }
    return collection_new(TRUE, items, c->Count, out);
}

static const void *const g_iterable_vtbl[] = {WRT_SLOTS_INSPECTABLE, view_first};

static const WRT_CLASS g_collection_class = {L"Windows.Web.Http.HttpCookieCollection",
                                             2,
                                             {&IID_IVectorView_HttpCookie, &IID_IIterable_HttpCookie},
                                             0,
                                             collection_destroy};
static const WRT_CLASS g_iterator_class = {
    L"Windows.Foundation.Collections.IIterator`1<Windows.Web.Http.HttpCookie>", 1, {&IID_IIterator_HttpCookie}, 0,
    collection_destroy};

/* the collection or its iterator over items already referenced, which it takes over. */
static HRESULT collection_new(BOOL iterator, IUnknown **items, UINT32 count, void **out)
{
    *out = nullptr;
    COLLECTION *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c) {
        for (UINT32 i = 0; i < count; i++)
            HttpRelease(items[i]);
        HeapFree(GetProcessHeap(), 0, items);
        return E_OUTOFMEMORY;
    }
    const void *vtables[] = {iterator ? g_iterator_vtbl : g_view_vtbl, g_iterable_vtbl};
    WrtAgileInit(&c->Object, iterator ? &g_iterator_class : &g_collection_class, vtables);
    c->Items = items;
    c->Count = count;
    *out = WrtAgileIface(&c->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ HttpCookieManager */

/* the url a cookie belongs to: its domain without a leading dot, its path, https for a secure one. */
static WCHAR *cookie_url(COOKIE *c)
{
    UINT32 d, p;
    const WCHAR *domain = WindowsGetStringRawBuffer(c->Domain, &d), *path = WindowsGetStringRawBuffer(c->Path, &p);
    while (d && *domain == L'.') {
        domain++;
        d--;
    }
    SIZE_T size = d + p + 16;
    WCHAR *url = HeapAlloc(GetProcessHeap(), 0, size * sizeof(WCHAR));
    if (url)
        _snwprintf(url, size, L"%s://%.*s%s%.*s", c->Secure ? L"https" : L"http", (int)d, domain,
                   p && *path == L'/' ? L"" : L"/", (int)p, path);
    return url;
}

/* "value; path=...; domain=...; expires=...; secure; httponly", the expiry given when deleting. */
static WCHAR *cookie_data(COOKIE *c, BOOL expired)
{
    UINT32 v, p, d;
    const WCHAR *value = WindowsGetStringRawBuffer(c->Value, &v), *path = WindowsGetStringRawBuffer(c->Path, &p);
    const WCHAR *domain = WindowsGetStringRawBuffer(c->Domain, &d);
    SIZE_T size = v + p + d + 128;
    WCHAR *data = HeapAlloc(GetProcessHeap(), 0, size * sizeof(WCHAR));
    if (!data)
        return nullptr;
    int n = _snwprintf(data, size, L"%.*s", (int)v, value);
    if (p)
        n += _snwprintf(data + n, size - n, L"; path=%.*s", (int)p, path);
    if (d && *domain == L'.')
        n += _snwprintf(data + n, size - n, L"; domain=%.*s", (int)d, domain);
    if (expired || c->HasExpires) {
        static const WCHAR *const days[] = {L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};
        static const WCHAR *const months[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
                                              L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
        SYSTEMTIME st = {1970, 1, 4, 1};
        if (!expired) {
            FILETIME ft = {(DWORD)c->Expires, (DWORD)((UINT64)c->Expires >> 32)};
            FileTimeToSystemTime(&ft, &st);
        }
        n += _snwprintf(data + n, size - n, L"; expires=%s, %02u %s %04u %02u:%02u:%02u GMT", days[st.wDayOfWeek % 7],
                        st.wDay, months[(st.wMonth + 11) % 12], st.wYear, st.wHour, st.wMinute, st.wSecond);
    }
    if (c->Secure)
        n += _snwprintf(data + n, size - n, L"; secure");
    if (c->HttpOnly)
        _snwprintf(data + n, size - n, L"; httponly");
    return data;
}

static BOOL cookie_exists(const WCHAR *url, const WCHAR *name)
{
    INET_COOKIE2 *cookies = nullptr;
    DWORD count = 0;
    if (InternetGetCookieEx2(url, name, 0, &cookies, &count) != ERROR_SUCCESS)
        return FALSE;
    InternetFreeCookies(cookies, count);
    return count != 0;
}

static HRESULT set_cookie(IUnknown *cookie, BOOL third_party, BOOL expired, BOOLEAN *replaced)
{
    if (!cookie)
        return E_INVALIDARG;
    IUnknown *ours = nullptr;
    HRESULT hr = cookie->lpVtbl->QueryInterface(cookie, &IID_IHttpCookie, (void **)&ours);
    if (FAILED(hr))
        return hr;
    if (((WRT_IFACE *)ours)->Vtbl != g_cookie_vtbl) {
        ours->lpVtbl->Release(ours);
        return E_INVALIDARG;
    }
    COOKIE *c = cookie_of(ours);
    AcquireSRWLockShared(&c->Lock);
    WCHAR *url = cookie_url(c), *data = cookie_data(c, expired);
    UINT32 n;
    const WCHAR *name = WindowsGetStringRawBuffer(c->Name, &n);
    WCHAR *name_copy = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (name_copy) {
        memcpy(name_copy, name, n * sizeof(WCHAR));
        name_copy[n] = 0;
    }
    ReleaseSRWLockShared(&c->Lock);
    ours->lpVtbl->Release(ours);
    if (!url || !data || !name_copy)
        hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr) && replaced)
        *replaced = cookie_exists(url, name_copy);
    if (SUCCEEDED(hr)) {
        DWORD flags = INTERNET_COOKIE_HTTPONLY | (third_party ? INTERNET_COOKIE_THIRD_PARTY : 0);
        DWORD state = InternetSetCookieExW(url, name_copy, data, flags, 0);
        if (!state)
            hr = HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_INVALID_PARAMETER);
    }
    HeapFree(GetProcessHeap(), 0, url);
    HeapFree(GetProcessHeap(), 0, data);
    HeapFree(GetProcessHeap(), 0, name_copy);
    return hr;
}

static HRESULT STDMETHODCALLTYPE manager_set(void *This, IUnknown *cookie, BOOLEAN *replaced)
{
    if (!replaced)
        return E_POINTER;
    return set_cookie(cookie, FALSE, FALSE, replaced);
}

static HRESULT STDMETHODCALLTYPE manager_set_third_party(void *This, IUnknown *cookie, BOOLEAN third_party,
                                                         BOOLEAN *replaced)
{
    if (!replaced)
        return E_POINTER;
    return set_cookie(cookie, third_party != 0, FALSE, replaced);
}

static HRESULT STDMETHODCALLTYPE manager_delete(void *This, IUnknown *cookie)
{
    return set_cookie(cookie, FALSE, TRUE, nullptr);
}

static HRESULT STDMETHODCALLTYPE manager_get(void *This, IUnknown *uri, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (!uri)
        return E_INVALIDARG;
    HSTRING url = nullptr;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(uri, 6))(uri, &url);
    if (FAILED(hr))
        return hr;
    UINT32 n;
    const WCHAR *url_text = WindowsGetStringRawBuffer(url, &n);
    INET_COOKIE2 *cookies = nullptr;
    /* the flags it takes leave out httponly, which it returns anyway; it answers an hresult or a win32 error. */
    DWORD count = 0, error = InternetGetCookieEx2(url_text, nullptr, 0, &cookies, &count);
    WindowsDeleteString(url);
    if (error && error != ERROR_NO_MORE_ITEMS)
        return (HRESULT)error < 0 ? (HRESULT)error : HRESULT_FROM_WIN32(error);
    IUnknown **items = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (count ? count : 1) * sizeof(IUnknown *));
    if (!items)
        hr = E_OUTOFMEMORY;
    UINT32 made = 0;
    for (DWORD i = 0; SUCCEEDED(hr) && i < count; i++) {
        INET_COOKIE2 *k = &cookies[i];
        COOKIE *c;
        hr = cookie_new(k->Name, wcslen(k->Name), k->Domain, wcslen(k->Domain), k->Path, wcslen(k->Path), &c);
        if (SUCCEEDED(hr))
            hr = HttpString(k->Value, wcslen(k->Value), &c->Value);
        if (SUCCEEDED(hr)) {
            c->Secure = (k->Flags & COOKIE2_SECURE) != 0;
            c->HttpOnly = (k->Flags & COOKIE2_NON_SCRIPT) != 0;
            c->HasExpires = k->ExpiresSet;
            c->Expires = (INT64)((UINT64)k->Expires.dwHighDateTime << 32 | k->Expires.dwLowDateTime);
            items[made++] = (IUnknown *)WrtAgileIface(&c->Object);
        }
    }
    if (cookies)
        InternetFreeCookies(cookies, count);
    if (FAILED(hr)) {
        for (UINT32 i = 0; i < made; i++)
            HttpRelease(items[i]);
        HeapFree(GetProcessHeap(), 0, items);
        return hr;
    }
    return collection_new(FALSE, items, made, out);
}

static const void *const g_manager_vtbl[] = {WRT_SLOTS_INSPECTABLE, manager_set, manager_set_third_party,
                                             manager_delete, manager_get};

static void manager_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_manager_class = {L"Windows.Web.Http.HttpCookieManager", 2,
                                          {&IID_IHttpCookieManager, &IID_IWeakReferenceSource}, 0, manager_destroy};

HRESULT HttpCookieManagerNew(void **out)
{
    WRT_AGILE *m = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*m));
    if (!m)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_manager_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(m, &g_manager_class, vtables);
    *out = WrtAgileIface(m);
    return S_OK;
}
