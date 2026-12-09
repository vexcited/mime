#include "windows_web_diagnostics_private.h"

static void release(void *object)
{
    if (object)
        ((IUnknown *)object)->lpVtbl->Release((IUnknown *)object);
}

static HRESULT factory_of(const WCHAR *name, const IID *iid, void **out)
{
    HSTRING_HEADER header;
    HSTRING class_id;
    *out = nullptr;
    HRESULT hr = WindowsCreateStringReference(name, (UINT32)wcslen(name), &header, &class_id);
    return SUCCEEDED(hr) ? RoGetActivationFactory(class_id, iid, out) : hr;
}

static HRESULT create_uri(const WCHAR *text, IInspectable **out)
{
    *out = nullptr;
    void *factory;
    HRESULT hr = factory_of(L"Windows.Foundation.Uri", &IID_IUriRuntimeClassFactory, &factory);
    if (FAILED(hr))
        return hr;
    HSTRING_HEADER header;
    HSTRING string;
    hr = WindowsCreateStringReference(text ? text : L"", text ? (UINT32)wcslen(text) : 0, &header, &string);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, IInspectable **))SLOT(factory, 6))(factory, string, out);
    release(factory);
    return hr;
}

static HRESULT date_reference(INT64 stamp, IInspectable **out)
{
    *out = nullptr;
    if (!stamp)
        return S_OK;
    void *statics;
    HRESULT hr = factory_of(L"Windows.Foundation.PropertyValue", &IID_IPropertyValueStatics, &statics);
    if (FAILED(hr))
        return hr;
    IInspectable *value = nullptr;
    hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, INT64, IInspectable **))SLOT(statics, 21))(statics, stamp, &value);
    release(statics);
    if (SUCCEEDED(hr))
        hr = value->lpVtbl->QueryInterface(value, &IID_IReference_DateTime, (void **)out);
    release(value);
    return hr;
}

static WCHAR *dup_range(const WCHAR *start, const WCHAR *end)
{
    SIZE_T n = (SIZE_T)(end - start);
    WCHAR *copy = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (copy) {
        memcpy(copy, start, n * sizeof(WCHAR));
        copy[n] = 0;
    }
    return copy;
}

/* ------------------------------------------------------------------ headers */

typedef struct HEADER_SINK {
    void *Message, *Content;
    BOOL Request;
} HEADER_SINK;

static HRESULT hstring(const WCHAR *text, HSTRING_HEADER *header, HSTRING *out)
{
    return WindowsCreateStringReference(text, (UINT32)wcslen(text), header, out);
}

/* Append, then TryAppendWithoutValidation, of a collection at their slots. */
static BOOL try_append(void *headers, int slot, HSTRING name, HSTRING value)
{
    if (SUCCEEDED(((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, HSTRING))SLOT(headers, slot))(headers, name, value)))
        return TRUE;
    BOOLEAN done = FALSE;
    HRESULT hr =
        ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, HSTRING, BOOLEAN *))SLOT(headers, slot + 1))(headers, name,
                                                                                                    value, &done);
    return SUCCEEDED(hr) && done;
}

/*
 * a header goes to the headers of the message, then to those of the content; Content-Length and Content-Type the
 * collections refuse are set as the length and the media type of the content.
 */
static HRESULT sink_header(HEADER_SINK *sink, const WCHAR *name, const WCHAR *value)
{
    HSTRING_HEADER h1, h2;
    HSTRING n, v;
    if (FAILED(hstring(name, &h1, &n)) || FAILED(hstring(value, &h2, &v)))
        return E_INVALIDARG;
    if (try_append(sink->Message, sink->Request ? 33 : 20, n, v))
        return S_OK;
    if (try_append(sink->Content, 24, n, v))
        return S_OK;
    if (!_wcsicmp(name, L"Content-Length")) {
        void *statics;
        HRESULT hr = factory_of(L"Windows.Foundation.PropertyValue", &IID_IPropertyValueStatics, &statics);
        if (FAILED(hr))
            return hr;
        IInspectable *boxed = nullptr;
        IInspectable *reference = nullptr;
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT64, IInspectable **))SLOT(statics, 13))(
            statics, (UINT64)DiagNumber(value, 10), &boxed);
        release(statics);
        if (SUCCEEDED(hr))
            hr = boxed->lpVtbl->QueryInterface(boxed, &IID_IReference_UInt64, (void **)&reference);
        if (SUCCEEDED(hr))
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, void *))SLOT(sink->Content, 11))(sink->Content, reference);
        release(boxed);
        release(reference);
        return hr;
    }
    if (!_wcsicmp(name, L"Content-Type")) {
        void *statics;
        HRESULT hr =
            factory_of(L"Windows.Web.Http.Headers.HttpMediaTypeHeaderValue", &IID_IHttpMediaTypeHeaderValueStatics,
                       &statics);
        if (FAILED(hr))
            return hr;
        IInspectable *media = nullptr;
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, IInspectable **))SLOT(statics, 6))(statics, v, &media);
        release(statics);
        if (SUCCEEDED(hr))
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, void *))SLOT(sink->Content, 19))(sink->Content, media);
        release(media);
        return hr;
    }
    return E_INVALIDARG;
}

/*
 * the header block after its first line, one header a line, a line that starts with a space or a tab the rest of
 * the value before it. the first header that cannot be set ends it.
 */
static void parse_headers(const WCHAR *text, HEADER_SINK *sink)
{
    if (!text)
        return;
    WCHAR *name = nullptr, *value = nullptr;
    BOOL failed = FALSE;
    const WCHAR *line = wcschr(text, L'\n');
    while (line && !failed) {
        line++;
        const WCHAR *end = wcschr(line, L'\n');
        const WCHAR *stop = end ? end : line + wcslen(line);
        if (stop > line && stop[-1] == L'\r')
            stop--;
        if (stop > line) {
            if (*line == L' ' || *line == L'\t') {
                WCHAR *more = dup_range(line, stop);
                if (more)
                    DiagAppend(&value, more);
                HeapFree(GetProcessHeap(), 0, more);
            } else {
                if (name && *name)
                    failed = FAILED(sink_header(sink, name, value ? value : L""));
                HeapFree(GetProcessHeap(), 0, name);
                HeapFree(GetProcessHeap(), 0, value);
                name = value = nullptr;
                const WCHAR *colon = line;
                while (colon < stop && *colon != L':')
                    colon++;
                if (colon < stop) {
                    const WCHAR *v = colon + 1;
                    while (v < stop && *v == L' ')
                        v++;
                    name = dup_range(line, colon);
                    value = dup_range(v, stop);
                }
            }
        }
        line = end;
    }
    if (!failed && name && *name)
        sink_header(sink, name, value ? value : L"");
    HeapFree(GetProcessHeap(), 0, name);
    HeapFree(GetProcessHeap(), 0, value);
}

/* an HttpStreamContent over a stream the body is forwarded to, which the download keeps weakly. */
static HRESULT create_content(IWeakReference **weak, IInspectable **out)
{
    *out = nullptr;
    IInspectable *stream = nullptr;
    IWeakReference *reference = nullptr;
    HRESULT hr = DiagStreamNew(&stream, &reference);
    if (FAILED(hr))
        return hr;
    void *factory;
    hr = factory_of(L"Windows.Web.Http.HttpStreamContent", &IID_IHttpStreamContentFactory, &factory);
    if (SUCCEEDED(hr)) {
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IInspectable *, IInspectable **))SLOT(factory, 6))(factory, stream,
                                                                                                    out);
        release(factory);
    }
    release(stream);
    if (FAILED(hr)) {
        release(reference);
        return hr;
    }
    release(*weak);
    *weak = reference;
    return S_OK;
}

static HRESULT fill_message(void *message, const WCHAR *headers, BOOL request, IWeakReference **weak)
{
    IInspectable *content = nullptr;
    HRESULT hr = create_content(weak, &content);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, void *))SLOT(message, 7))(message, content);
    void *message_headers = nullptr, *content_headers = nullptr;
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, void **))SLOT(message, 8))(message, &message_headers);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, void **))SLOT(content, 6))(content, &content_headers);
    if (SUCCEEDED(hr)) {
        HEADER_SINK sink = {message_headers, content_headers, request};
        parse_headers(headers, &sink);
    }
    release(message_headers);
    release(content_headers);
    release(content);
    return hr;
}

static HRESULT create_request(DIAG_DOWNLOAD *d, DIAG_ACCESS *a, IInspectable **out)
{
    *out = nullptr;
    void *methods, *messages;
    HRESULT hr = factory_of(L"Windows.Web.Http.HttpMethod", &IID_IHttpMethodFactory, &methods);
    if (FAILED(hr))
        return hr;
    HSTRING_HEADER header;
    HSTRING verb;
    IInspectable *method = nullptr, *uri = nullptr;
    hr = hstring(d->Verb ? d->Verb : L"", &header, &verb);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, IInspectable **))SLOT(methods, 6))(methods, verb, &method);
    release(methods);
    if (SUCCEEDED(hr))
        hr = create_uri(d->Requested, &uri);
    if (SUCCEEDED(hr))
        hr = factory_of(L"Windows.Web.Http.HttpRequestMessage", &IID_IHttpRequestMessageFactory, &messages);
    if (SUCCEEDED(hr)) {
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IInspectable *, IInspectable *, IInspectable **))SLOT(messages, 6))(
            messages, method, uri, out);
        release(messages);
    }
    release(method);
    release(uri);
    if (SUCCEEDED(hr))
        hr = fill_message(*out, a->RequestHeaders, TRUE, &d->RequestStream);
    if (FAILED(hr)) {
        release(*out);
        *out = nullptr;
    }
    return hr;
}

/* HttpVersion: Http10 1, Http11 2, Http20 3. */
static INT32 version_of(const DIAG_ACCESS *a)
{
    if (a->Protocol == 2)
        return 3;
    return a->Version && !wcscmp(a->Version, L"HTTP/1.0") ? 1 : 2;
}

static HRESULT create_response(DIAG_DOWNLOAD *d, DIAG_ACCESS *a, IInspectable **out)
{
    *out = nullptr;
    void *messages;
    HRESULT hr = factory_of(L"Windows.Web.Http.HttpResponseMessage", &IID_IHttpResponseMessageFactory, &messages);
    if (FAILED(hr))
        return hr;
    hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, INT32, IInspectable **))SLOT(messages, 6))(messages, (INT32)a->Status,
                                                                                          out);
    release(messages);
    if (SUCCEEDED(hr) && a->Reason) {
        HSTRING_HEADER header;
        HSTRING reason;
        hr = hstring(a->Reason, &header, &reason);
        if (SUCCEEDED(hr))
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING))SLOT(*out, 11))(*out, reason);
    }
    /* HttpResponseMessageSource.Network. */
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, INT32))SLOT(*out, 15))(*out, 2);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, INT32))SLOT(*out, 19))(*out, version_of(a));
    if (SUCCEEDED(hr))
        hr = fill_message(*out, a->ResponseHeaders, FALSE, &d->ResponseStream);
    if (FAILED(hr)) {
        release(*out);
        *out = nullptr;
    }
    return hr;
}

/* ------------------------------------------------------------------ HttpDiagnosticSourceLocation */

typedef struct LOCATION {
    WRT_AGILE Object;
    IInspectable *Uri;
    UINT64 Line, Column;
} LOCATION;

static LOCATION *location_of(void *iface)
{
    return (LOCATION *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE location_get_source_uri(void *This, IInspectable **value)
{
    if (!value)
        return E_POINTER;
    *value = location_of(This)->Uri;
    if (*value)
        (*value)->lpVtbl->AddRef(*value);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE location_get_line_number(void *This, UINT64 *value)
{
    if (!value)
        return E_POINTER;
    *value = location_of(This)->Line;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE location_get_column_number(void *This, UINT64 *value)
{
    if (!value)
        return E_POINTER;
    *value = location_of(This)->Column;
    return S_OK;
}

static const void *const g_location_vtbl[] = {WRT_SLOTS_INSPECTABLE, location_get_source_uri,
                                              location_get_line_number, location_get_column_number};

static void location_destroy(WRT_OBJECT *object)
{
    release(((LOCATION *)object)->Uri);
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_location_class = {L"Windows.Web.Http.Diagnostics.HttpDiagnosticSourceLocation",
                                           2,
                                           {&IID_IHttpDiagnosticSourceLocation, &IID_IWeakReferenceSource},
                                           0,
                                           location_destroy};

/* the place of the script or the element that started the download, when the browser told it. */
static HRESULT location_new(const DIAG_DOWNLOAD *d, IInspectable **out)
{
    *out = nullptr;
    if (!d->Source || !*d->Source)
        return S_OK;
    LOCATION *l = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*l));
    if (!l)
        return E_OUTOFMEMORY;
    HRESULT hr = create_uri(d->Source, &l->Uri);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, l);
        return hr;
    }
    const void *vtables[] = {g_location_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&l->Object, &g_location_class, vtables);
    l->Line = d->Line;
    l->Column = d->Column;
    *out = WrtAgileIface(&l->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ IVectorView<HttpDiagnosticSourceLocation> */

typedef struct LOCATIONS {
    WRT_AGILE Object;
    IInspectable *Item;
} LOCATIONS;

typedef struct LOCATION_ITERATOR {
    WRT_AGILE Object;
    LOCATIONS *View;
    UINT32 Index;
} LOCATION_ITERATOR;

static LOCATIONS *locations_of(void *iface)
{
    return (LOCATIONS *)((WRT_IFACE *)iface)->Owner;
}

static UINT32 locations_count(LOCATIONS *v)
{
    return v->Item ? 1 : 0;
}

static HRESULT STDMETHODCALLTYPE locations_get_at(void *This, UINT32 index, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    LOCATIONS *v = locations_of(This);
    *out = index < locations_count(v) ? v->Item : nullptr;
    if (!*out)
        return E_BOUNDS_;
    (*out)->lpVtbl->AddRef(*out);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE locations_get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = locations_count(locations_of(This));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE locations_index_of(void *This, IInspectable *value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    LOCATIONS *v = locations_of(This);
    *index = 0;
    *found = FALSE;
    if (v->Item && value) {
        IUnknown *a = nullptr, *b = nullptr;
        v->Item->lpVtbl->QueryInterface(v->Item, &IID_IUnknown, (void **)&a);
        value->lpVtbl->QueryInterface(value, &IID_IUnknown, (void **)&b);
        *found = a && a == b;
        release(a);
        release(b);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE locations_get_many(void *This, UINT32 start, UINT32 capacity, IInspectable **items,
                                                    UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    LOCATIONS *v = locations_of(This);
    UINT32 count = locations_count(v);
    *actual = 0;
    if (start > count)
        return E_BOUNDS_;
    if (start < count && capacity) {
        items[0] = v->Item;
        v->Item->lpVtbl->AddRef(v->Item);
        *actual = 1;
    }
    return S_OK;
}

static LOCATION_ITERATOR *iterator_of(void *iface)
{
    return (LOCATION_ITERATOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE iterator_get_current(void *This, IInspectable **out)
{
    LOCATION_ITERATOR *it = iterator_of(This);
    return locations_get_at(&it->View->Object.Base.Ifaces[0], it->Index, out);
}

static HRESULT STDMETHODCALLTYPE iterator_get_has_current(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    LOCATION_ITERATOR *it = iterator_of(This);
    *out = it->Index < locations_count(it->View);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_move_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    LOCATION_ITERATOR *it = iterator_of(This);
    UINT32 count = locations_count(it->View);
    if (it->Index < count)
        it->Index++;
    *out = it->Index < count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_get_many(void *This, UINT32 capacity, IInspectable **items, UINT32 *actual)
{
    LOCATION_ITERATOR *it = iterator_of(This);
    HRESULT hr = locations_get_many(&it->View->Object.Base.Ifaces[0], it->Index, capacity, items, actual);
    if (SUCCEEDED(hr))
        it->Index += *actual;
    return hr;
}

static const void *const g_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterator_get_current, iterator_get_has_current,
                                              iterator_move_next, iterator_get_many};

static void iterator_destroy(WRT_OBJECT *object)
{
    LOCATION_ITERATOR *it = (LOCATION_ITERATOR *)object;
    WrtAgileRelease(&it->View->Object.Base.Ifaces[0]);
    HeapFree(GetProcessHeap(), 0, it);
}

static const WRT_CLASS g_iterator_class = {
    L"Windows.Foundation.Collections.IIterator`1<Windows.Web.Http.Diagnostics.HttpDiagnosticSourceLocation>",
    2,
    {&IID_IIterator_HttpDiagnosticSourceLocation, &IID_IWeakReferenceSource},
    0,
    iterator_destroy};

static HRESULT STDMETHODCALLTYPE locations_first(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    LOCATION_ITERATOR *it = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*it));
    if (!it)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_iterator_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&it->Object, &g_iterator_class, vtables);
    it->View = locations_of(This);
    WrtAgileAddRef(This);
    *out = WrtAgileIface(&it->Object);
    return S_OK;
}

static const void *const g_locations_vtbl[] = {WRT_SLOTS_INSPECTABLE, locations_get_at, locations_get_size,
                                               locations_index_of, locations_get_many};
static const void *const g_locations_iterable_vtbl[] = {WRT_SLOTS_INSPECTABLE, locations_first};

static void locations_destroy(WRT_OBJECT *object)
{
    release(((LOCATIONS *)object)->Item);
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_locations_class = {
    L"Windows.Foundation.Collections.IVectorView`1<Windows.Web.Http.Diagnostics.HttpDiagnosticSourceLocation>",
    3,
    {&IID_IVectorView_HttpDiagnosticSourceLocation, &IID_IIterable_HttpDiagnosticSourceLocation,
     &IID_IWeakReferenceSource},
    0,
    locations_destroy};

static HRESULT locations_new(IInspectable *item, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    LOCATIONS *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_locations_vtbl, g_locations_iterable_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&v->Object, &g_locations_class, vtables);
    v->Item = item;
    if (item)
        item->lpVtbl->AddRef(item);
    *out = WrtAgileIface(&v->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ HttpDiagnosticProviderRequestResponseTimestamps */

typedef struct TIMESTAMPS {
    WRT_AGILE Object;
    INT64 Values[9];
} TIMESTAMPS;

#define TIMESTAMP_GETTER(name, index)                                                                                  \
    static HRESULT STDMETHODCALLTYPE name(void *This, IInspectable **value)                                            \
    {                                                                                                                  \
        if (!value) {                                                                                                  \
            RoOriginateErrorW(E_POINTER, 0, L"value");                                                                 \
            return E_POINTER;                                                                                          \
        }                                                                                                              \
        return date_reference(((TIMESTAMPS *)((WRT_IFACE *)This)->Owner)->Values[index], value);                       \
    }

TIMESTAMP_GETTER(stamps_cache_checked, 0)
TIMESTAMP_GETTER(stamps_connection_initiated, 1)
TIMESTAMP_GETTER(stamps_name_resolved, 2)
TIMESTAMP_GETTER(stamps_ssl_negotiated, 3)
TIMESTAMP_GETTER(stamps_connection_completed, 4)
TIMESTAMP_GETTER(stamps_request_sent, 5)
TIMESTAMP_GETTER(stamps_request_completed, 6)
TIMESTAMP_GETTER(stamps_response_received, 7)
TIMESTAMP_GETTER(stamps_response_completed, 8)

static const void *const g_stamps_vtbl[] = {WRT_SLOTS_INSPECTABLE,       stamps_cache_checked,
                                            stamps_connection_initiated, stamps_name_resolved,
                                            stamps_ssl_negotiated,       stamps_connection_completed,
                                            stamps_request_sent,         stamps_request_completed,
                                            stamps_response_received,    stamps_response_completed};

static void plain_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_stamps_class = {L"Windows.Web.Http.Diagnostics.HttpDiagnosticProviderRequestResponseTimestamps",
                                         2,
                                         {&IID_IHttpDiagnosticProviderRequestResponseTimestamps,
                                          &IID_IWeakReferenceSource},
                                         0,
                                         plain_destroy};

static HRESULT stamps_new(const DIAG_ACCESS *a, IInspectable **out)
{
    *out = nullptr;
    if (!a)
        return E_UNEXPECTED;
    TIMESTAMPS *t = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*t));
    if (!t)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_stamps_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&t->Object, &g_stamps_class, vtables);
    static const int order[9] = {STAMP_CACHE_CHECKED,  STAMP_CONNECT_START, STAMP_RESOLVE_START,
                                 STAMP_SSL_START,      STAMP_CONNECT_STOP,  STAMP_REQUEST_SENT,
                                 STAMP_REQUEST_DONE,   STAMP_RESPONSE_RECEIVED, STAMP_RESPONSE_DONE};
    for (int i = 0; i < 9; i++)
        t->Values[i] = a->Stamp[order[i]];
    *out = WrtAgileIface(&t->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ the arguments of the events */

/* tagDOWNLOAD_INITIATOR of the browser to HttpDiagnosticRequestInitiator, Other for the rest. */
static INT32 map_initiator(INT32 initiator)
{
    static const signed char table[101] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,  2,  2,  2,  2,  2, 2, 2, 3, 3, 6, 6, 9, 4, 4, 4,
        4, 4, 2, 2, 2, 4, 4, 9, 9, 9, 6, 5, 10, -1, -1, -1, 11, 12, 6, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 8,
        8, 8, 8, 8, 8};
    return initiator >= 0 && initiator <= 100 && table[initiator] >= 0 ? table[initiator] : 9;
}

typedef struct ARGS {
    WRT_AGILE Object;
    INT64 Timestamp;
    GUID Activity;
    IInspectable *Message, *Stamps, *Uri, *Location;
    UINT32 Pid, Tid;
    INT32 Initiator;
} ARGS;

static ARGS *args_of(void *iface)
{
    return (ARGS *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT give(IInspectable *object, IInspectable **value)
{
    if (!value)
        return E_POINTER;
    *value = object;
    if (object)
        object->lpVtbl->AddRef(object);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE args_get_timestamp(void *This, INT64 *value)
{
    if (!value)
        return E_POINTER;
    *value = args_of(This)->Timestamp;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE args_get_activity_id(void *This, GUID *value)
{
    if (!value)
        return E_POINTER;
    *value = args_of(This)->Activity;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE args_get_message(void *This, IInspectable **value)
{
    return give(args_of(This)->Message, value);
}

static HRESULT STDMETHODCALLTYPE args_get_process_id(void *This, UINT32 *value)
{
    if (!value)
        return E_POINTER;
    *value = args_of(This)->Pid;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE args_get_thread_id(void *This, UINT32 *value)
{
    if (!value)
        return E_POINTER;
    *value = args_of(This)->Tid;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE args_get_initiator(void *This, INT32 *value)
{
    if (!value)
        return E_POINTER;
    *value = args_of(This)->Initiator;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE args_get_source_locations(void *This, IInspectable **value)
{
    return locations_new(args_of(This)->Location, value);
}

static HRESULT STDMETHODCALLTYPE args_get_timestamps(void *This, IInspectable **value)
{
    return give(args_of(This)->Stamps, value);
}

static HRESULT STDMETHODCALLTYPE args_get_requested_uri(void *This, IInspectable **value)
{
    return give(args_of(This)->Uri, value);
}

static const void *const g_sent_vtbl[] = {WRT_SLOTS_INSPECTABLE, args_get_timestamp,  args_get_activity_id,
                                          args_get_message,      args_get_process_id, args_get_thread_id,
                                          args_get_initiator,    args_get_source_locations};
static const void *const g_received_vtbl[] = {WRT_SLOTS_INSPECTABLE, args_get_timestamp, args_get_activity_id,
                                              args_get_message};
static const void *const g_completed_vtbl[] = {WRT_SLOTS_INSPECTABLE, args_get_activity_id,   args_get_timestamps,
                                               args_get_requested_uri, args_get_process_id,   args_get_thread_id,
                                               args_get_initiator,     args_get_source_locations};

static void args_destroy(WRT_OBJECT *object)
{
    ARGS *a = (ARGS *)object;
    release(a->Message);
    release(a->Stamps);
    release(a->Uri);
    release(a->Location);
    HeapFree(GetProcessHeap(), 0, a);
}

static const WRT_CLASS g_sent_class = {L"Windows.Web.Http.Diagnostics.HttpDiagnosticProviderRequestSentEventArgs",
                                       2,
                                       {&IID_IHttpDiagnosticProviderRequestSentEventArgs, &IID_IWeakReferenceSource},
                                       0,
                                       args_destroy};
static const WRT_CLASS g_received_class = {
    L"Windows.Web.Http.Diagnostics.HttpDiagnosticProviderResponseReceivedEventArgs",
    2,
    {&IID_IHttpDiagnosticProviderResponseReceivedEventArgs, &IID_IWeakReferenceSource},
    0,
    args_destroy};
static const WRT_CLASS g_completed_class = {
    L"Windows.Web.Http.Diagnostics.HttpDiagnosticProviderRequestResponseCompletedEventArgs",
    2,
    {&IID_IHttpDiagnosticProviderRequestResponseCompletedEventArgs, &IID_IWeakReferenceSource},
    0,
    args_destroy};

static ARGS *args_new(const WRT_CLASS *class, const void *vtbl, const DIAG_DOWNLOAD *d)
{
    ARGS *a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*a));
    if (!a)
        return nullptr;
    const void *vtables[] = {vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&a->Object, class, vtables);
    a->Activity = d->Activity;
    a->Pid = d->Pid;
    a->Tid = d->Tid;
    a->Initiator = map_initiator(d->Initiator);
    return a;
}

static HRESULT args_done(ARGS *a, HRESULT hr, IInspectable **out)
{
    if (FAILED(hr)) {
        WrtAgileRelease(&a->Object.Base.Ifaces[0]);
        return hr;
    }
    *out = WrtAgileIface(&a->Object);
    return S_OK;
}

HRESULT DiagSentArgsNew(DIAG_DOWNLOAD *d, IInspectable **out)
{
    *out = nullptr;
    if (!d->Current)
        return E_UNEXPECTED;
    ARGS *a = args_new(&g_sent_class, g_sent_vtbl, d);
    if (!a)
        return E_OUTOFMEMORY;
    a->Timestamp = d->Current->Stamp[STAMP_REQUEST_SENT];
    HRESULT hr = create_request(d, d->Current, &a->Message);
    if (SUCCEEDED(hr))
        hr = location_new(d, &a->Location);
    return args_done(a, hr, out);
}

HRESULT DiagReceivedArgsNew(DIAG_DOWNLOAD *d, IInspectable **out)
{
    *out = nullptr;
    if (!d->Current)
        return E_UNEXPECTED;
    ARGS *a = args_new(&g_received_class, g_received_vtbl, d);
    if (!a)
        return E_OUTOFMEMORY;
    a->Timestamp = d->Current->Stamp[STAMP_RESPONSE_RECEIVED];
    return args_done(a, create_response(d, d->Current, &a->Message), out);
}

HRESULT DiagCompletedArgsNew(DIAG_DOWNLOAD *d, IInspectable **out)
{
    *out = nullptr;
    ARGS *a = args_new(&g_completed_class, g_completed_vtbl, d);
    if (!a)
        return E_OUTOFMEMORY;
    HRESULT hr = stamps_new(d->Current, &a->Stamps);
    if (SUCCEEDED(hr))
        hr = create_uri(d->Uri, &a->Uri);
    if (SUCCEEDED(hr))
        hr = location_new(d, &a->Location);
    return args_done(a, hr, out);
}
