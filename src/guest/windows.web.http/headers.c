/*
 * the header collections of requests, responses and contents: names compared without case, one entry a name, a value
 * added to a name already there joined to it with ", ". each answers its own typed interface, of which the content
 * length, the content range and the appending of headers are served, and the IMap<String, String> of every header.
 */
#include "windows_web_http_private.h"
#include <rtl.h>

WCHAR NTAPI RtlUpcaseUnicodeChar(WCHAR source);

typedef struct ENTRY {
    WCHAR *Name, *Value;
    UINT32 Hash;
} ENTRY;

struct HEADERS {
    WRT_AGILE Object;
    HEADERS_KIND Kind;
    SRWLOCK Lock;
    ENTRY *Entries;
    UINT32 Count, Capacity, Bins;
};

void HttpRelease(void *p)
{
    if (p)
        ((IUnknown *)p)->lpVtbl->Release(p);
}

void HttpAddRef(void *p)
{
    if (p)
        ((IUnknown *)p)->lpVtbl->AddRef(p);
}

HRESULT HttpString(const WCHAR *text, SIZE_T length, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    return WindowsCreateString(text ? text : L"", (UINT32)length, out);
}

static WCHAR *copy(const WCHAR *text, SIZE_T length)
{
    WCHAR *out = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
    if (out) {
        memcpy(out, text, length * sizeof(WCHAR));
        out[length] = 0;
    }
    return out;
}

static HEADERS *headers_of(void *iface)
{
    return (HEADERS *)((WRT_IFACE *)iface)->Owner;
}

static INT32 find(HEADERS *h, const WCHAR *name, SIZE_T length)
{
    for (UINT32 i = 0; i < h->Count; i++)
        if (wcslen(h->Entries[i].Name) == length && !_wcsnicmp(h->Entries[i].Name, name, length))
            return (INT32)i;
    return -1;
}

/*
 * genuine keeps the headers in an XHashMap of 17 bins at first, a new name at the head of its bin, and walks it bin
 * after bin. the entries are kept in that order, the order every walk of a collection and the request itself see.
 */
static UINT32 name_hash(const WCHAR *name, SIZE_T length)
{
    UINT32 hash = 2166136261u;
    for (SIZE_T i = 0; i < length; i++) {
        WCHAR c = RtlUpcaseUnicodeChar(name[i]);
        hash = (hash ^ (BYTE)c) * 16777619u;
        hash = (hash ^ (BYTE)(c >> 8)) * 16777619u;
    }
    return hash;
}

static UINT32 pick_bins(UINT32 count)
{
    static const UINT32 primes[] = {17,     23,     29,     37,     41,     53,     67,     83,      103,     131,
                                    163,    211,    257,    331,    409,    521,    647,    821,     1031,    1291,
                                    1627,   2053,   2591,   3251,   4099,   5167,   6521,   8209,    10331,   13007,
                                    16411,  20663,  26017,  32771,  41299,  52021,  65537,  82571,   104033,  131101,
                                    165161, 208067, 262147, 330287, 416147, 524309, 660563, 832291,  1048583, 1321139,
                                    1664543, 2097169, 2642257, 3329023, 4194319, 5284493, 6658049, 8388617, 10568993,
                                    13316089};
    UINT32 bins = (UINT32)((float)count / 0.75f);
    for (ULONG i = 0; i < RTL_NUMBER_OF(primes); i++)
        if (bins <= primes[i])
            return primes[i];
    return bins;
}

static UINT32 bins_of(HEADERS *h)
{
    return h->Bins ? h->Bins : 17;
}

static void place(ENTRY *entries, UINT32 count, ENTRY e, UINT32 bins)
{
    UINT32 at = 0;
    while (at < count && entries[at].Hash % bins < e.Hash % bins)
        at++;
    memmove(entries + at + 1, entries + at, (count - at) * sizeof(ENTRY));
    entries[at] = e;
}

static void rehash(HEADERS *h, UINT32 bins)
{
    if (bins == bins_of(h))
        return;
    ENTRY *moved = HeapAlloc(GetProcessHeap(), 0, (h->Count ? h->Count : 1) * sizeof(ENTRY));
    if (!moved)
        return;
    for (UINT32 i = 0; i < h->Count; i++)
        place(moved, i, h->Entries[i], bins);
    memcpy(h->Entries, moved, h->Count * sizeof(ENTRY));
    HeapFree(GetProcessHeap(), 0, moved);
    h->Bins = bins;
}

static void remove_at(HEADERS *h, INT32 at)
{
    HeapFree(GetProcessHeap(), 0, h->Entries[at].Name);
    HeapFree(GetProcessHeap(), 0, h->Entries[at].Value);
    memmove(h->Entries + at, h->Entries + at + 1, (h->Count - (UINT32)at - 1) * sizeof(ENTRY));
    h->Count--;
    UINT32 low = (UINT32)((float)bins_of(h) * 0.25f);
    if (low >= 17 && h->Count < low)
        rehash(h, pick_bins(h->Count));
}

static BOOL is_token(const WCHAR *name, SIZE_T length)
{
    if (!length)
        return FALSE;
    for (SIZE_T i = 0; i < length; i++) {
        WCHAR c = name[i];
        if (c <= 0x20 || c >= 0x7F || wcschr(L"()<>@,;:\\\"/[]?={}", c))
            return FALSE;
    }
    return TRUE;
}

static HRESULT put_value(HEADERS *h, const WCHAR *name, SIZE_T name_length, const WCHAR *value, SIZE_T value_length,
                         BOOL join, BOOLEAN *replaced)
{
    while (value_length && (*value == L' ' || *value == L'\t')) {
        value++;
        value_length--;
    }
    while (value_length && (value[value_length - 1] == L' ' || value[value_length - 1] == L'\t'))
        value_length--;
    INT32 at = find(h, name, name_length);
    if (replaced)
        *replaced = at >= 0;
    if (at >= 0) {
        ENTRY *e = &h->Entries[at];
        SIZE_T old = join ? wcslen(e->Value) : 0;
        BOOL separate = join && old && value_length;
        WCHAR *joined = HeapAlloc(GetProcessHeap(), 0, (old + 2 + value_length + 1) * sizeof(WCHAR));
        if (!joined)
            return E_OUTOFMEMORY;
        memcpy(joined, e->Value, old * sizeof(WCHAR));
        SIZE_T n = old;
        if (separate) {
            joined[n++] = L',';
            joined[n++] = L' ';
        }
        memcpy(joined + n, value, value_length * sizeof(WCHAR));
        joined[n + value_length] = 0;
        HeapFree(GetProcessHeap(), 0, e->Value);
        e->Value = joined;
        return S_OK;
    }
    if (h->Count == h->Capacity) {
        UINT32 capacity = h->Capacity ? h->Capacity * 2 : 8;
        ENTRY *grown = h->Entries ? HeapReAlloc(GetProcessHeap(), 0, h->Entries, capacity * sizeof(ENTRY))
                                  : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(ENTRY));
        if (!grown)
            return E_OUTOFMEMORY;
        h->Entries = grown;
        h->Capacity = capacity;
    }
    ENTRY e = {copy(name, name_length), copy(value, value_length), name_hash(name, name_length)};
    if (!e.Name || !e.Value) {
        HeapFree(GetProcessHeap(), 0, e.Name);
        HeapFree(GetProcessHeap(), 0, e.Value);
        return E_OUTOFMEMORY;
    }
    place(h->Entries, h->Count++, e, bins_of(h));
    if (h->Count > (UINT32)((float)bins_of(h) * 2.25f))
        rehash(h, pick_bins(h->Count));
    return S_OK;
}

HRESULT HttpHeadersAppend(HEADERS *h, const WCHAR *name, SIZE_T name_length, const WCHAR *value, SIZE_T value_length)
{
    AcquireSRWLockExclusive(&h->Lock);
    HRESULT hr = put_value(h, name, name_length, value, value_length, TRUE, nullptr);
    ReleaseSRWLockExclusive(&h->Lock);
    return hr;
}

HRESULT HttpHeadersSet(HEADERS *h, const WCHAR *name, const WCHAR *value)
{
    SIZE_T n = wcslen(name);
    AcquireSRWLockExclusive(&h->Lock);
    INT32 at = find(h, name, n);
    if (at >= 0 && !value)
        remove_at(h, at);
    HRESULT hr = value ? put_value(h, name, n, value, wcslen(value), FALSE, nullptr) : S_OK;
    ReleaseSRWLockExclusive(&h->Lock);
    return hr;
}

WCHAR *HttpHeadersFind(HEADERS *h, const WCHAR *name)
{
    AcquireSRWLockShared(&h->Lock);
    INT32 at = find(h, name, wcslen(name));
    WCHAR *value = at >= 0 ? copy(h->Entries[at].Value, wcslen(h->Entries[at].Value)) : nullptr;
    ReleaseSRWLockShared(&h->Lock);
    return value;
}

WCHAR *HttpHeadersText(HEADERS *h)
{
    AcquireSRWLockShared(&h->Lock);
    SIZE_T size = 1;
    for (UINT32 i = 0; i < h->Count; i++)
        size += wcslen(h->Entries[i].Name) + wcslen(h->Entries[i].Value) + 4;
    WCHAR *text = HeapAlloc(GetProcessHeap(), 0, size * sizeof(WCHAR));
    if (text) {
        WCHAR *p = text;
        for (UINT32 i = 0; i < h->Count; i++) {
            SIZE_T n = wcslen(h->Entries[i].Name);
            memcpy(p, h->Entries[i].Name, n * sizeof(WCHAR));
            p += n;
            *p++ = L':';
            *p++ = L' ';
            n = wcslen(h->Entries[i].Value);
            memcpy(p, h->Entries[i].Value, n * sizeof(WCHAR));
            p += n;
            *p++ = L'\r';
            *p++ = L'\n';
        }
        *p = 0;
    }
    ReleaseSRWLockShared(&h->Lock);
    return text;
}

HRESULT HttpHeadersMerge(HEADERS *to, HEADERS *from)
{
    if (to == from)
        return S_OK;
    HRESULT hr = S_OK;
    AcquireSRWLockShared(&from->Lock);
    AcquireSRWLockExclusive(&to->Lock);
    for (UINT32 i = 0; i < from->Count && SUCCEEDED(hr); i++) {
        ENTRY *e = &from->Entries[i];
        if (find(to, e->Name, wcslen(e->Name)) < 0)
            hr = put_value(to, e->Name, wcslen(e->Name), e->Value, wcslen(e->Value), FALSE, nullptr);
    }
    ReleaseSRWLockExclusive(&to->Lock);
    ReleaseSRWLockShared(&from->Lock);
    return hr;
}

/* ------------------------------------------------------------------ boxed numbers */

/* a value boxed by the PropertyValue class through its Create method of that slot, as windows hands them out. */
static HRESULT box(int slot, const IID *iid, UINT64 bits, BOOL is_double, void **out)
{
    static const WCHAR name[] = L"Windows.Foundation.PropertyValue";
    *out = nullptr;
    HSTRING_HEADER header;
    HSTRING class_id;
    HRESULT hr = WindowsCreateStringReference(name, RTL_NUMBER_OF(name) - 1, &header, &class_id);
    void *statics = nullptr;
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(class_id, &IID_IPropertyValueStatics_, &statics);
    if (FAILED(hr))
        return hr;
    IUnknown *boxed = nullptr;
    if (is_double) {
        double value;
        memcpy(&value, &bits, sizeof(value));
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, double, IUnknown **))SLOT(statics, slot))(statics, value, &boxed);
    } else if (slot == 11) {
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32, IUnknown **))SLOT(statics, slot))(statics, (UINT32)bits,
                                                                                               &boxed);
    } else {
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT64, IUnknown **))SLOT(statics, slot))(statics, bits, &boxed);
    }
    HttpRelease(statics);
    if (FAILED(hr))
        return hr;
    hr = boxed->lpVtbl->QueryInterface(boxed, iid, out);
    boxed->lpVtbl->Release(boxed);
    return hr;
}

HRESULT HttpBoxUInt64(UINT64 value, void **out)
{
    return box(13, &IID_IReference_UInt64, value, FALSE, out);
}

HRESULT HttpBoxUInt32(UINT32 value, void **out)
{
    return box(11, &IID_IReference_UInt32, value, FALSE, out);
}

HRESULT HttpBoxDateTime(INT64 ticks, void **out)
{
    return box(21, &IID_IReference_DateTime, (UINT64)ticks, FALSE, out);
}

HRESULT HttpBoxTimeSpan(INT64 ticks, void **out)
{
    return box(22, &IID_IReference_TimeSpan, (UINT64)ticks, FALSE, out);
}

HRESULT HttpBoxDouble(double value, void **out)
{
    UINT64 bits;
    memcpy(&bits, &value, sizeof(bits));
    return box(15, &IID_IReference_Double, bits, TRUE, out);
}

HRESULT HttpUnbox64(IUnknown *reference, INT64 *out)
{
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, INT64 *))SLOT(reference, 6))(reference, out);
}

HRESULT HttpUnbox32(IUnknown *reference, UINT32 *out)
{
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32 *))SLOT(reference, 6))(reference, out);
}

static BOOL parse_uint64(const WCHAR *text, SIZE_T length, UINT64 *out)
{
    if (!length)
        return FALSE;
    UINT64 value = 0;
    for (SIZE_T i = 0; i < length; i++) {
        if (text[i] < L'0' || text[i] > L'9' || value > (~0ull - 9) / 10)
            return FALSE;
        value = value * 10 + (UINT64)(text[i] - L'0');
    }
    *out = value;
    return TRUE;
}

/* ------------------------------------------------------------------ content range */

typedef struct RANGE {
    WRT_AGILE Object;
    BOOL HasFirst, HasLast, HasLength;
    UINT64 First, Last, Length;
    HSTRING Unit;
} RANGE;

static RANGE *range_of(void *iface)
{
    return (RANGE *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT boxed_or_null(BOOL has, UINT64 value, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    return has ? HttpBoxUInt64(value, out) : S_OK;
}

static HRESULT STDMETHODCALLTYPE range_get_first(void *This, void **out)
{
    RANGE *r = range_of(This);
    return boxed_or_null(r->HasFirst, r->First, out);
}

static HRESULT STDMETHODCALLTYPE range_get_last(void *This, void **out)
{
    RANGE *r = range_of(This);
    return boxed_or_null(r->HasLast, r->Last, out);
}

static HRESULT STDMETHODCALLTYPE range_get_length(void *This, void **out)
{
    RANGE *r = range_of(This);
    return boxed_or_null(r->HasLength, r->Length, out);
}

static HRESULT STDMETHODCALLTYPE range_get_unit(void *This, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    return WindowsDuplicateString(range_of(This)->Unit, out);
}

static HRESULT STDMETHODCALLTYPE range_put_unit(void *This, HSTRING unit)
{
    RANGE *r = range_of(This);
    HSTRING copy_unit;
    HRESULT hr = WindowsDuplicateString(unit, &copy_unit);
    if (SUCCEEDED(hr)) {
        WindowsDeleteString(r->Unit);
        r->Unit = copy_unit;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE range_to_string(void *This, HSTRING *out)
{
    RANGE *r = range_of(This);
    WCHAR text[128];
    UINT32 unit_length;
    const WCHAR *unit = WindowsGetStringRawBuffer(r->Unit, &unit_length);
    int n = _snwprintf(text, RTL_NUMBER_OF(text), L"%.*s ", (int)(unit_length < 32 ? unit_length : 32), unit);
    if (r->HasFirst)
        n += _snwprintf(text + n, RTL_NUMBER_OF(text) - n, L"%I64u-%I64u", r->First, r->Last);
    else
        n += _snwprintf(text + n, RTL_NUMBER_OF(text) - n, L"*");
    if (r->HasLength)
        _snwprintf(text + n, RTL_NUMBER_OF(text) - n, L"/%I64u", r->Length);
    else
        _snwprintf(text + n, RTL_NUMBER_OF(text) - n, L"/*");
    return HttpString(text, wcslen(text), out);
}

static const void *const g_range_vtbl[] = {WRT_SLOTS_INSPECTABLE, range_get_first, range_get_last,
                                           range_get_length,      range_get_unit,  range_put_unit};
static const void *const g_range_string_vtbl[] = {WRT_SLOTS_INSPECTABLE, range_to_string};

static void range_destroy(WRT_OBJECT *object)
{
    RANGE *r = (RANGE *)object;
    WindowsDeleteString(r->Unit);
    HeapFree(GetProcessHeap(), 0, r);
}

static const WRT_CLASS g_range_class = {L"Windows.Web.Http.Headers.HttpContentRangeHeaderValue",
                                        2,
                                        {&IID_IHttpContentRangeHeaderValue, &IID_IWrtStringable},
                                        0,
                                        range_destroy};

/* "unit first-last/length", a "*" for the range or the length when it is not known. */
static HRESULT range_parse(const WCHAR *text, void **out)
{
    *out = nullptr;
    const WCHAR *space = wcschr(text, L' ');
    if (!space)
        return S_OK;
    RANGE *r = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*r));
    if (!r)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_range_vtbl, g_range_string_vtbl};
    WrtAgileInit(&r->Object, &g_range_class, vtables);
    HRESULT hr = HttpString(text, (SIZE_T)(space - text), &r->Unit);
    const WCHAR *p = space + 1, *slash = wcschr(p, L'/'), *dash = wcschr(p, L'-');
    if (SUCCEEDED(hr) && dash && (!slash || dash < slash)) {
        r->HasFirst = parse_uint64(p, (SIZE_T)(dash - p), &r->First);
        const WCHAR *last_end = slash ? slash : p + wcslen(p);
        r->HasLast = parse_uint64(dash + 1, (SIZE_T)(last_end - dash - 1), &r->Last);
    }
    if (SUCCEEDED(hr) && slash)
        r->HasLength = parse_uint64(slash + 1, wcslen(slash + 1), &r->Length);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&r->Object));
        return hr;
    }
    *out = WrtAgileIface(&r->Object);
    return S_OK;
}

static HRESULT range_new(BOOL has_first, UINT64 first, UINT64 last, BOOL has_length, UINT64 length, void **out)
{
    *out = nullptr;
    if ((has_first && first > last) || (has_first && has_length && last >= length))
        return E_INVALIDARG;
    RANGE *r = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*r));
    if (!r)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_range_vtbl, g_range_string_vtbl};
    WrtAgileInit(&r->Object, &g_range_class, vtables);
    r->HasFirst = r->HasLast = has_first;
    r->First = first;
    r->Last = last;
    r->HasLength = has_length;
    r->Length = length;
    HRESULT hr = HttpString(L"bytes", 5, &r->Unit);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&r->Object));
        return hr;
    }
    *out = WrtAgileIface(&r->Object);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE range_from_length(void *This, UINT64 length, void **out)
{
    if (!out)
        return E_POINTER;
    return range_new(FALSE, 0, 0, TRUE, length, out);
}

static HRESULT STDMETHODCALLTYPE range_from_range(void *This, UINT64 from, UINT64 to, void **out)
{
    if (!out)
        return E_POINTER;
    return range_new(TRUE, from, to, FALSE, 0, out);
}

static HRESULT STDMETHODCALLTYPE range_from_range_length(void *This, UINT64 from, UINT64 to, UINT64 length,
                                                         void **out)
{
    if (!out)
        return E_POINTER;
    return range_new(TRUE, from, to, TRUE, length, out);
}

static HRESULT STDMETHODCALLTYPE range_parse_static(void *This, HSTRING input, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    UINT32 n;
    const WCHAR *text = WindowsGetStringRawBuffer(input, &n);
    WCHAR *copy = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (!copy)
        return E_OUTOFMEMORY;
    memcpy(copy, text, n * sizeof(WCHAR));
    copy[n] = 0;
    HRESULT hr = range_parse(copy, out);
    HeapFree(GetProcessHeap(), 0, copy);
    if (SUCCEEDED(hr) && !*out)
        hr = E_INVALIDARG;
    return hr;
}

static HRESULT STDMETHODCALLTYPE range_try_parse(void *This, HSTRING input, void **out, BOOLEAN *succeeded)
{
    if (!out || !succeeded)
        return E_POINTER;
    HRESULT hr = range_parse_static(This, input, out);
    *succeeded = SUCCEEDED(hr);
    return hr == E_OUTOFMEMORY ? hr : S_OK;
}

static HRESULT STDMETHODCALLTYPE range_activate(void *This, IInspectable **out)
{
    if (out)
        *out = nullptr;
    return E_NOTIMPL;
}

static const void *const g_range_activate_vtbl[] = {WRT_SLOTS_INSPECTABLE, range_activate};
static const void *const g_range_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, range_from_length, range_from_range,
                                                   range_from_range_length};
static const void *const g_range_statics_vtbl[] = {WRT_SLOTS_INSPECTABLE, range_parse_static, range_try_parse};

static void range_factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_range_factory = {nullptr,
                                          3,
                                          {&IID_IActivationFactory, &IID_IHttpContentRangeHeaderValueFactory,
                                           &IID_IHttpContentRangeHeaderValueStatics},
                                          0,
                                          range_factory_destroy};

HRESULT HttpRangeFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_range_activate_vtbl, g_range_factory_vtbl, g_range_statics_vtbl};
    WrtAgileInit(f, &g_range_factory, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}

/* ------------------------------------------------------------------ typed interfaces */

BOOL WINAPI RoOriginateError(HRESULT error, HSTRING message);

/* IsKnownContentHeader of genuine: the headers a content collection holds, and a message collection refuses. */
BOOL HttpIsContentHeader(const WCHAR *name, SIZE_T length)
{
    static const WCHAR *const names[] = {L"Content-Disposition", L"Content-Encoding", L"Content-Language",
                                         L"Content-Length",      L"Content-Location", L"Content-MD5",
                                         L"Content-Range",       L"Content-Type",     L"Expires",
                                         L"Last-Modified"};
    for (ULONG i = 0; i < RTL_NUMBER_OF(names); i++)
        if (wcslen(names[i]) == length && !_wcsnicmp(names[i], name, length))
            return TRUE;
    return FALSE;
}

/* CheckForNotAllowedHeaderName: a content collection takes the content headers alone, a message one all others. */
static BOOL allowed_name(HEADERS *h, const WCHAR *name, SIZE_T length)
{
    return HttpIsContentHeader(name, length) == (h->Kind == HEADERS_CONTENT);
}

/* The parsers HttpHeaderValueParserMap::Initialize registers without multiple values. */
static BOOL single_valued(const WCHAR *name, SIZE_T length)
{
    static const WCHAR *const names[] = {
        L"Age",           L"Authorization",       L"Content-Disposition", L"Content-Length", L"Content-Location",
        L"Content-MD5",   L"Content-Range",       L"Content-Type",        L"Date",           L"Expires",
        L"From",          L"Host",                L"If-Modified-Since",   L"If-Unmodified-Since",
        L"Last-Modified", L"Location",            L"Max-Forwards",        L"Proxy-Authorization",
        L"Referer",       L"Retry-After"};
    for (ULONG i = 0; i < RTL_NUMBER_OF(names); i++)
        if (wcslen(names[i]) == length && !_wcsnicmp(names[i], name, length))
            return TRUE;
    return FALSE;
}

static HRESULT STDMETHODCALLTYPE headers_append(void *This, HSTRING name, HSTRING value)
{
    UINT32 n, v;
    const WCHAR *name_text = WindowsGetStringRawBuffer(name, &n), *value_text = WindowsGetStringRawBuffer(value, &v);
    HEADERS *h = headers_of(This);
    if (!allowed_name(h, name_text, n)) {
        RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
        return E_ILLEGAL_METHOD_CALL;
    }
    if (!is_token(name_text, n))
        return E_INVALIDARG;
    if (single_valued(name_text, n)) {
        WCHAR *present = HttpHeadersFind(h, name_text);
        HeapFree(GetProcessHeap(), 0, present);
        if (present)
            return E_ILLEGAL_METHOD_CALL;
    }
    return HttpHeadersAppend(h, name_text, n, value_text, v);
}

static HRESULT STDMETHODCALLTYPE headers_try_append(void *This, HSTRING name, HSTRING value, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    UINT32 n, v;
    const WCHAR *name_text = WindowsGetStringRawBuffer(name, &n), *value_text = WindowsGetStringRawBuffer(value, &v);
    *out = allowed_name(headers_of(This), name_text, n) && is_token(name_text, n) &&
           SUCCEEDED(HttpHeadersAppend(headers_of(This), name_text, n, value_text, v));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE content_get_length(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WCHAR *text = HttpHeadersFind(headers_of(This), L"Content-Length");
    UINT64 length;
    BOOL known = text && parse_uint64(text, wcslen(text), &length);
    HeapFree(GetProcessHeap(), 0, text);
    return known ? HttpBoxUInt64(length, out) : S_OK;
}

static HRESULT STDMETHODCALLTYPE content_put_length(void *This, IUnknown *value)
{
    HEADERS *h = headers_of(This);
    AcquireSRWLockExclusive(&h->Lock);
    INT32 at = find(h, L"Content-Length", 14);
    if (at >= 0)
        remove_at(h, at);
    ReleaseSRWLockExclusive(&h->Lock);
    if (!value)
        return S_OK;
    UINT64 length;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT64 *))SLOT(value, 6))(value, &length);
    if (FAILED(hr))
        return hr;
    WCHAR text[24];
    _snwprintf(text, RTL_NUMBER_OF(text), L"%I64u", length);
    return HttpHeadersAppend(h, L"Content-Length", 14, text, wcslen(text));
}

static HRESULT STDMETHODCALLTYPE content_get_range(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WCHAR *text = HttpHeadersFind(headers_of(This), L"Content-Range");
    HRESULT hr = text ? range_parse(text, out) : S_OK;
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

/* ------------------------------------------------------------------ typed properties */

static HRESULT bound(void *This, const WCHAR *name, VALUE_KIND kind, BOOL cache, void **out)
{
    if (!out)
        return E_POINTER;
    VECTOR_BINDING binding = {headers_of(This), name, cache};
    return HttpValueVectorNew(kind, &binding, nullptr, nullptr, (IUnknown **)out);
}

/* the value of a header, nullptr when it is not there or not one of that kind. */
static HRESULT get_typed(void *This, const WCHAR *name, VALUE_KIND kind, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WCHAR *text = HttpHeadersFind(headers_of(This), name);
    VALUE *v = text ? HttpValueParse(text, wcslen(text), kind) : nullptr;
    HeapFree(GetProcessHeap(), 0, text);
    *out = v ? HttpValueIface(v) : nullptr;
    return S_OK;
}

static HRESULT put_typed(void *This, const WCHAR *name, VALUE_KIND kind, IUnknown *value)
{
    if (!value)
        return HttpHeadersSet(headers_of(This), name, nullptr);
    VALUE *v = HttpValueFrom(value, kind);
    if (!v)
        return E_INVALIDARG;
    WCHAR *text = HttpValueText(v);
    HRESULT hr = text ? HttpHeadersSet(headers_of(This), name, text) : E_OUTOFMEMORY;
    HeapFree(GetProcessHeap(), 0, text);
    HttpRelease(HttpValueIface(v));
    return hr;
}

static HRESULT get_date_header(void *This, const WCHAR *name, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WCHAR *text = HttpHeadersFind(headers_of(This), name);
    INT64 ticks;
    BOOL ok = text && HttpParseDate(text, &ticks);
    HeapFree(GetProcessHeap(), 0, text);
    return ok ? HttpBoxDateTime(ticks, out) : S_OK;
}

static HRESULT put_date_header(void *This, const WCHAR *name, IUnknown *value)
{
    if (!value)
        return HttpHeadersSet(headers_of(This), name, nullptr);
    INT64 ticks;
    HRESULT hr = HttpUnbox64(value, &ticks);
    if (FAILED(hr))
        return hr;
    WCHAR text[32];
    HttpFormatDate(ticks, text);
    return HttpHeadersSet(headers_of(This), name, text);
}

static HRESULT get_text_header(void *This, const WCHAR *name, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    WCHAR *text = HttpHeadersFind(headers_of(This), name);
    HRESULT hr = HttpString(text, text ? wcslen(text) : 0, out);
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

static HRESULT put_text_header(void *This, const WCHAR *name, HSTRING value)
{
    UINT32 n;
    const WCHAR *text = WindowsGetStringRawBuffer(value, &n);
    if (!n)
        return HttpHeadersSet(headers_of(This), name, nullptr);
    WCHAR *copy = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (!copy)
        return E_OUTOFMEMORY;
    memcpy(copy, text, n * sizeof(WCHAR));
    copy[n] = 0;
    HRESULT hr = HttpHeadersSet(headers_of(This), name, copy);
    HeapFree(GetProcessHeap(), 0, copy);
    return hr;
}

/* a Windows.Foundation.Uri of the text of the header. */
static HRESULT get_uri_header(void *This, const WCHAR *name, void **out)
{
    static const WCHAR uri_class[] = L"Windows.Foundation.Uri";
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WCHAR *text = HttpHeadersFind(headers_of(This), name);
    if (!text)
        return S_OK;
    HSTRING_HEADER header, text_header;
    HSTRING class_id, input;
    void *factory = nullptr;
    HRESULT hr = WindowsCreateStringReference(uri_class, RTL_NUMBER_OF(uri_class) - 1, &header, &class_id);
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(class_id, &IID_IUriRuntimeClassFactory_, &factory);
    if (SUCCEEDED(hr))
        hr = WindowsCreateStringReference(text, (UINT32)wcslen(text), &text_header, &input);
    if (SUCCEEDED(hr))
        ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, void **))SLOT(factory, 6))(factory, input, out);
    HttpRelease(factory);
    HeapFree(GetProcessHeap(), 0, text);
    return S_OK;
}

static HRESULT put_uri_header(void *This, const WCHAR *name, IUnknown *value)
{
    if (!value)
        return HttpHeadersSet(headers_of(This), name, nullptr);
    HSTRING text = nullptr;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(value, 6))(value, &text);
    if (SUCCEEDED(hr))
        hr = put_text_header(This, name, text);
    WindowsDeleteString(text);
    return hr;
}

static HRESULT get_number_header(void *This, const WCHAR *name, BOOL timespan, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WCHAR *text = HttpHeadersFind(headers_of(This), name);
    UINT64 value;
    BOOL ok = text && parse_uint64(text, wcslen(text), &value) && (timespan || value <= 0xFFFFFFFFu);
    HeapFree(GetProcessHeap(), 0, text);
    if (!ok)
        return S_OK;
    return timespan ? HttpBoxTimeSpan((INT64)value * 10000000, out) : HttpBoxUInt32((UINT32)value, out);
}

static HRESULT put_number_header(void *This, const WCHAR *name, BOOL timespan, IUnknown *value)
{
    if (!value)
        return HttpHeadersSet(headers_of(This), name, nullptr);
    UINT64 number;
    HRESULT hr;
    if (timespan) {
        INT64 ticks;
        hr = HttpUnbox64(value, &ticks);
        number = (UINT64)(ticks < 0 ? 0 : ticks / 10000000);
    } else {
        UINT32 n;
        hr = HttpUnbox32(value, &n);
        number = n;
    }
    if (FAILED(hr))
        return hr;
    WCHAR text[24];
    _snwprintf(text, RTL_NUMBER_OF(text), L"%I64u", number);
    return HttpHeadersSet(headers_of(This), name, text);
}

/* Host as a HostName; any IHostName handed in gives its raw name, slot 7. */
static HRESULT get_host_header(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WCHAR *text = HttpHeadersFind(headers_of(This), L"Host");
    VALUE *v = text ? HttpValueNew(KIND_HOST, text, nullptr) : nullptr;
    HeapFree(GetProcessHeap(), 0, text);
    *out = v ? HttpValueIface(v) : nullptr;
    return S_OK;
}

static HRESULT put_host_header(void *This, IUnknown *value)
{
    if (!value)
        return HttpHeadersSet(headers_of(This), L"Host", nullptr);
    IUnknown *host = nullptr;
    HRESULT hr = value->lpVtbl->QueryInterface(value, &IID_IHostName, (void **)&host);
    HSTRING text = nullptr;
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(host, 7))(host, &text);
    HttpRelease(host);
    if (SUCCEEDED(hr))
        hr = put_text_header(This, L"Host", text);
    WindowsDeleteString(text);
    return hr;
}

/* Content-MD5 as the bytes its base64 text stands for. */
static HRESULT get_md5_header(void *This, void **out)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WCHAR *text = HttpHeadersFind(headers_of(This), L"Content-MD5");
    if (!text)
        return S_OK;
    SIZE_T n = wcslen(text);
    BYTE *bytes = HeapAlloc(GetProcessHeap(), 0, n + 1);
    SIZE_T count = 0;
    UINT32 bits = 0;
    int have = 0;
    for (SIZE_T i = 0; bytes && i < n; i++) {
        const char *at = text[i] < 0x80 ? strchr(alphabet, (char)text[i]) : nullptr;
        if (!at || !text[i])
            continue;
        bits = bits << 6 | (UINT32)(at - alphabet);
        have += 6;
        if (have >= 8) {
            have -= 8;
            bytes[count++] = (BYTE)(bits >> have);
        }
    }
    HRESULT hr = bytes ? HttpNewBuffer(bytes, count, (IUnknown **)out) : E_OUTOFMEMORY;
    HeapFree(GetProcessHeap(), 0, bytes);
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

static HRESULT put_md5_header(void *This, IUnknown *value)
{
    static const WCHAR alphabet[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!value)
        return HttpHeadersSet(headers_of(This), L"Content-MD5", nullptr);
    BYTE *bytes;
    UINT32 length;
    HRESULT hr = HttpBufferBytes(value, &bytes, nullptr, &length);
    if (FAILED(hr))
        return hr;
    WCHAR *text = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)length / 3 * 4 + 8) * sizeof(WCHAR));
    if (!text)
        return E_OUTOFMEMORY;
    SIZE_T n = 0;
    for (UINT32 i = 0; i < length; i += 3) {
        UINT32 chunk = (UINT32)bytes[i] << 16 | (i + 1 < length ? (UINT32)bytes[i + 1] << 8 : 0) |
                       (i + 2 < length ? bytes[i + 2] : 0);
        text[n++] = alphabet[chunk >> 18 & 63];
        text[n++] = alphabet[chunk >> 12 & 63];
        text[n++] = i + 1 < length ? alphabet[chunk >> 6 & 63] : L'=';
        text[n++] = i + 2 < length ? alphabet[chunk & 63] : L'=';
    }
    text[n] = 0;
    hr = HttpHeadersSet(headers_of(This), L"Content-MD5", text);
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

static HRESULT STDMETHODCALLTYPE content_put_range(void *This, IUnknown *value)
{
    if (!value)
        return HttpHeadersSet(headers_of(This), L"Content-Range", nullptr);
    IUnknown *stringable = nullptr;
    HSTRING text = nullptr;
    HRESULT hr = value->lpVtbl->QueryInterface(value, &IID_IWrtStringable, (void **)&stringable);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(stringable, 6))(stringable, &text);
    HttpRelease(stringable);
    if (SUCCEEDED(hr))
        hr = put_text_header(This, L"Content-Range", text);
    WindowsDeleteString(text);
    return hr;
}

#define BOUND(fn, header, kind, cache)                                                                                \
    static HRESULT STDMETHODCALLTYPE fn(void *This, void **out)                                                        \
    {                                                                                                                  \
        return bound(This, header, kind, cache, out);                                                                  \
    }
#define TYPED(get, put, header, kind)                                                                                  \
    static HRESULT STDMETHODCALLTYPE get(void *This, void **out)                                                       \
    {                                                                                                                  \
        return get_typed(This, header, kind, out);                                                                     \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE put(void *This, IUnknown *value)                                                  \
    {                                                                                                                  \
        return put_typed(This, header, kind, value);                                                                   \
    }
#define DATE(get, put, header)                                                                                         \
    static HRESULT STDMETHODCALLTYPE get(void *This, void **out)                                                       \
    {                                                                                                                  \
        return get_date_header(This, header, out);                                                                     \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE put(void *This, IUnknown *value)                                                  \
    {                                                                                                                  \
        return put_date_header(This, header, value);                                                                   \
    }
#define URI(get, put, header)                                                                                          \
    static HRESULT STDMETHODCALLTYPE get(void *This, void **out)                                                       \
    {                                                                                                                  \
        return get_uri_header(This, header, out);                                                                      \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE put(void *This, IUnknown *value)                                                  \
    {                                                                                                                  \
        return put_uri_header(This, header, value);                                                                    \
    }

BOUND(req_accept, L"Accept", KIND_MEDIA_TYPE_QUALITY, FALSE)
BOUND(req_accept_encoding, L"Accept-Encoding", KIND_CODING_QUALITY, FALSE)
BOUND(req_accept_language, L"Accept-Language", KIND_LANGUAGE_QUALITY, FALSE)
TYPED(req_get_authorization, req_put_authorization, L"Authorization", KIND_CREDENTIALS)
BOUND(any_cache_control, L"Cache-Control", KIND_NAME_VALUE, TRUE)
BOUND(any_connection, L"Connection", KIND_CONNECTION, FALSE)
BOUND(req_cookie, L"Cookie", KIND_COOKIE_PAIR, FALSE)
DATE(any_get_date, any_put_date, L"Date")
BOUND(req_expect, L"Expect", KIND_EXPECTATION, FALSE)
DATE(req_get_if_modified, req_put_if_modified, L"If-Modified-Since")
DATE(req_get_if_unmodified, req_put_if_unmodified, L"If-Unmodified-Since")
TYPED(req_get_proxy_authorization, req_put_proxy_authorization, L"Proxy-Authorization", KIND_CREDENTIALS)
URI(req_get_referer, req_put_referer, L"Referer")
BOUND(any_transfer_encoding, L"Transfer-Encoding", KIND_TRANSFER, FALSE)
BOUND(req_user_agent, L"User-Agent", KIND_PRODUCT_INFO, FALSE)
BOUND(resp_allow, L"Allow", KIND_METHOD, FALSE)
URI(resp_get_location, resp_put_location, L"Location")
BOUND(resp_proxy_authenticate, L"Proxy-Authenticate", KIND_CHALLENGE, FALSE)
TYPED(resp_get_retry_after, resp_put_retry_after, L"Retry-After", KIND_DATE_OR_DELTA)
BOUND(resp_www_authenticate, L"WWW-Authenticate", KIND_CHALLENGE, FALSE)
TYPED(content_get_disposition, content_put_disposition, L"Content-Disposition", KIND_DISPOSITION)
BOUND(content_encoding, L"Content-Encoding", KIND_CODING, FALSE)
BOUND(content_language, L"Content-Language", KIND_LANGUAGE, FALSE)
URI(content_get_location, content_put_location, L"Content-Location")
TYPED(content_get_type, content_put_type, L"Content-Type", KIND_MEDIA_TYPE)
DATE(content_get_expires, content_put_expires, L"Expires")
DATE(content_get_last_modified, content_put_last_modified, L"Last-Modified")

static HRESULT STDMETHODCALLTYPE req_get_from(void *This, HSTRING *out) { return get_text_header(This, L"From", out); }
static HRESULT STDMETHODCALLTYPE req_put_from(void *This, HSTRING v) { return put_text_header(This, L"From", v); }
static HRESULT STDMETHODCALLTYPE req_get_host(void *This, void **out) { return get_host_header(This, out); }
static HRESULT STDMETHODCALLTYPE req_put_host(void *This, IUnknown *v) { return put_host_header(This, v); }
static HRESULT STDMETHODCALLTYPE req_get_max_forwards(void *This, void **out)
{
    return get_number_header(This, L"Max-Forwards", FALSE, out);
}
static HRESULT STDMETHODCALLTYPE req_put_max_forwards(void *This, IUnknown *v)
{
    return put_number_header(This, L"Max-Forwards", FALSE, v);
}
static HRESULT STDMETHODCALLTYPE resp_get_age(void *This, void **out)
{
    return get_number_header(This, L"Age", TRUE, out);
}
static HRESULT STDMETHODCALLTYPE resp_put_age(void *This, IUnknown *v)
{
    return put_number_header(This, L"Age", TRUE, v);
}
static HRESULT STDMETHODCALLTYPE content_get_md5(void *This, void **out) { return get_md5_header(This, out); }
static HRESULT STDMETHODCALLTYPE content_put_md5(void *This, IUnknown *v) { return put_md5_header(This, v); }

static const void *const g_content_vtbl[] = {
    WRT_SLOTS_INSPECTABLE,   content_get_disposition, content_put_disposition, content_encoding,
    content_language,        content_get_length,      content_put_length,      content_get_location,
    content_put_location,    content_get_md5,         content_put_md5,         content_get_range,
    content_put_range,       content_get_type,        content_put_type,        content_get_expires,
    content_put_expires,     content_get_last_modified, content_put_last_modified, headers_append,
    headers_try_append};
static const void *const g_request_vtbl[] = {
    WRT_SLOTS_INSPECTABLE,     req_accept,            req_accept_encoding,   req_accept_language,
    req_get_authorization,     req_put_authorization, any_cache_control,     any_connection,
    req_cookie,                any_get_date,          any_put_date,          req_expect,
    req_get_from,              req_put_from,          req_get_host,          req_put_host,
    req_get_if_modified,       req_put_if_modified,   req_get_if_unmodified, req_put_if_unmodified,
    req_get_max_forwards,      req_put_max_forwards,  req_get_proxy_authorization, req_put_proxy_authorization,
    req_get_referer,           req_put_referer,       any_transfer_encoding, req_user_agent,
    headers_append,            headers_try_append};
static const void *const g_response_vtbl[] = {
    WRT_SLOTS_INSPECTABLE, resp_get_age,         resp_put_age,          resp_allow,
    any_cache_control,     any_connection,       any_get_date,          any_put_date,
    resp_get_location,     resp_put_location,    resp_proxy_authenticate, resp_get_retry_after,
    resp_put_retry_after,  any_transfer_encoding, resp_www_authenticate, headers_append,
    headers_try_append};

/* ------------------------------------------------------------------ IMap<String, String> */

static HRESULT STDMETHODCALLTYPE map_lookup(void *This, HSTRING key, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    HEADERS *h = headers_of(This);
    UINT32 n;
    const WCHAR *name = WindowsGetStringRawBuffer(key, &n);
    AcquireSRWLockShared(&h->Lock);
    INT32 at = find(h, name, n);
    HRESULT hr = at >= 0 ? HttpString(h->Entries[at].Value, wcslen(h->Entries[at].Value), out) : E_BOUNDS_;
    ReleaseSRWLockShared(&h->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE map_get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    HEADERS *h = headers_of(This);
    AcquireSRWLockShared(&h->Lock);
    *out = h->Count;
    ReleaseSRWLockShared(&h->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE map_has_key(void *This, HSTRING key, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    HEADERS *h = headers_of(This);
    UINT32 n;
    const WCHAR *name = WindowsGetStringRawBuffer(key, &n);
    AcquireSRWLockShared(&h->Lock);
    *out = find(h, name, n) >= 0;
    ReleaseSRWLockShared(&h->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE map_insert(void *This, HSTRING key, HSTRING value, BOOLEAN *replaced)
{
    if (!replaced)
        return E_POINTER;
    HEADERS *h = headers_of(This);
    UINT32 n, v;
    const WCHAR *name = WindowsGetStringRawBuffer(key, &n), *text = WindowsGetStringRawBuffer(value, &v);
    if (!allowed_name(h, name, n)) {
        RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
        return E_ILLEGAL_METHOD_CALL;
    }
    if (!is_token(name, n))
        return E_INVALIDARG;
    AcquireSRWLockExclusive(&h->Lock);
    HRESULT hr = put_value(h, name, n, text, v, FALSE, replaced);
    ReleaseSRWLockExclusive(&h->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE map_remove(void *This, HSTRING key)
{
    HEADERS *h = headers_of(This);
    UINT32 n;
    const WCHAR *name = WindowsGetStringRawBuffer(key, &n);
    AcquireSRWLockExclusive(&h->Lock);
    INT32 at = find(h, name, n);
    if (at >= 0)
        remove_at(h, at);
    ReleaseSRWLockExclusive(&h->Lock);
    return at >= 0 ? S_OK : E_BOUNDS_;
}

static void clear_entries(HEADERS *h)
{
    for (UINT32 i = 0; i < h->Count; i++) {
        HeapFree(GetProcessHeap(), 0, h->Entries[i].Name);
        HeapFree(GetProcessHeap(), 0, h->Entries[i].Value);
    }
    h->Count = 0;
    h->Bins = 0;
}

static HRESULT STDMETHODCALLTYPE map_clear(void *This)
{
    HEADERS *h = headers_of(This);
    AcquireSRWLockExclusive(&h->Lock);
    clear_entries(h);
    ReleaseSRWLockExclusive(&h->Lock);
    return S_OK;
}

static HRESULT view_new(HEADERS *h, void **out);

static HRESULT STDMETHODCALLTYPE map_get_view(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    return view_new(headers_of(This), out);
}

/* a view too small to split gives no halves, as the collections of windows do. */
static HRESULT STDMETHODCALLTYPE map_split(void *This, void **first, void **second)
{
    if (!first || !second)
        return E_POINTER;
    *first = *second = nullptr;
    return S_OK;
}

static const void *const g_map_vtbl[] = {WRT_SLOTS_INSPECTABLE, map_lookup, map_get_size, map_has_key,
                                         map_get_view,          map_insert, map_remove,   map_clear};
static const void *const g_map_view_vtbl[] = {WRT_SLOTS_INSPECTABLE, map_lookup, map_get_size, map_has_key, map_split};

/* ------------------------------------------------------------------ iteration */

typedef struct PAIR {
    WRT_AGILE Object;
    HSTRING Key, Value;
} PAIR;

static PAIR *pair_of(void *iface)
{
    return (PAIR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE pair_get_key(void *This, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    return WindowsDuplicateString(pair_of(This)->Key, out);
}

static HRESULT STDMETHODCALLTYPE pair_get_value(void *This, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    return WindowsDuplicateString(pair_of(This)->Value, out);
}

static const void *const g_pair_vtbl[] = {WRT_SLOTS_INSPECTABLE, pair_get_key, pair_get_value};

static void pair_destroy(WRT_OBJECT *object)
{
    PAIR *p = (PAIR *)object;
    WindowsDeleteString(p->Key);
    WindowsDeleteString(p->Value);
    HeapFree(GetProcessHeap(), 0, p);
}

static const WRT_CLASS g_pair_class = {L"Windows.Foundation.Collections.IKeyValuePair`2<String, String>",
                                       1,
                                       {&IID_IKeyValuePair_String_String},
                                       0,
                                       pair_destroy};

typedef struct ITERATOR {
    WRT_AGILE Object;
    IUnknown **Pairs;
    UINT32 Count, Index;
} ITERATOR;

static ITERATOR *iterator_of(void *iface)
{
    return (ITERATOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE iterator_get_current(void *This, IUnknown **out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    *out = it->Index < it->Count ? it->Pairs[it->Index] : nullptr;
    HttpAddRef(*out);
    return *out ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE iterator_has_current(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    *out = it->Index < it->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_move_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    if (it->Index < it->Count)
        it->Index++;
    *out = it->Index < it->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_get_many(void *This, UINT32 capacity, IUnknown **items, UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    UINT32 n = 0;
    while (n < capacity && it->Index < it->Count) {
        items[n] = it->Pairs[it->Index++];
        HttpAddRef(items[n++]);
    }
    *actual = n;
    return S_OK;
}

static const void *const g_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterator_get_current, iterator_has_current,
                                              iterator_move_next, iterator_get_many};

static void iterator_destroy(WRT_OBJECT *object)
{
    ITERATOR *it = (ITERATOR *)object;
    for (UINT32 i = 0; i < it->Count; i++)
        HttpRelease(it->Pairs[i]);
    HeapFree(GetProcessHeap(), 0, it->Pairs);
    HeapFree(GetProcessHeap(), 0, it);
}

static const WRT_CLASS g_iterator_class = {
    L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, String>>",
    1,
    {&IID_IIterator_Pair_String_String},
    0,
    iterator_destroy};

static HRESULT STDMETHODCALLTYPE map_first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    HEADERS *h = headers_of(This);
    ITERATOR *it = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*it));
    if (!it)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_iterator_vtbl};
    WrtAgileInit(&it->Object, &g_iterator_class, vtables);
    HRESULT hr = S_OK;
    AcquireSRWLockShared(&h->Lock);
    it->Pairs = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (h->Count ? h->Count : 1) * sizeof(IUnknown *));
    if (!it->Pairs)
        hr = E_OUTOFMEMORY;
    for (UINT32 i = 0; SUCCEEDED(hr) && i < h->Count; i++) {
        PAIR *p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*p));
        if (!p) {
            hr = E_OUTOFMEMORY;
            break;
        }
        const void *pair_vtables[] = {g_pair_vtbl};
        WrtAgileInit(&p->Object, &g_pair_class, pair_vtables);
        it->Pairs[it->Count++] = (IUnknown *)WrtAgileIface(&p->Object);
        hr = HttpString(h->Entries[i].Name, wcslen(h->Entries[i].Name), &p->Key);
        if (SUCCEEDED(hr))
            hr = HttpString(h->Entries[i].Value, wcslen(h->Entries[i].Value), &p->Value);
    }
    ReleaseSRWLockShared(&h->Lock);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&it->Object));
        return hr;
    }
    *out = WrtAgileIface(&it->Object);
    return S_OK;
}

static const void *const g_iterable_vtbl[] = {WRT_SLOTS_INSPECTABLE, map_first};

static HRESULT STDMETHODCALLTYPE headers_to_string(void *This, HSTRING *out)
{
    WCHAR *text = HttpHeadersText(headers_of(This));
    if (!text)
        return E_OUTOFMEMORY;
    HRESULT hr = HttpString(text, wcslen(text), out);
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

static const void *const g_stringable_vtbl[] = {WRT_SLOTS_INSPECTABLE, headers_to_string};

/* ------------------------------------------------------------------ the collections */

static void headers_destroy(WRT_OBJECT *object)
{
    HEADERS *h = (HEADERS *)object;
    clear_entries(h);
    HeapFree(GetProcessHeap(), 0, h->Entries);
    HeapFree(GetProcessHeap(), 0, h);
}

static const WRT_CLASS g_classes[] = {
    {L"Windows.Web.Http.Headers.HttpRequestHeaderCollection",
     5,
     {&IID_IHttpRequestHeaderCollection, &IID_IWeakReferenceSource, &IID_IMap_String_String, &IID_IIterable_Pair_String_String,
      &IID_IWrtStringable},
     0,
     headers_destroy},
    {L"Windows.Web.Http.Headers.HttpResponseHeaderCollection",
     5,
     {&IID_IHttpResponseHeaderCollection, &IID_IWeakReferenceSource, &IID_IMap_String_String, &IID_IIterable_Pair_String_String,
      &IID_IWrtStringable},
     0,
     headers_destroy},
    {L"Windows.Web.Http.Headers.HttpContentHeaderCollection",
     5,
     {&IID_IHttpContentHeaderCollection, &IID_IWeakReferenceSource, &IID_IMap_String_String, &IID_IIterable_Pair_String_String,
      &IID_IWrtStringable},
     0,
     headers_destroy},
};

static const WRT_CLASS g_view_class = {L"Windows.Foundation.Collections.IMapView`2<String, String>",
                                       2,
                                       {&IID_IMapView_String_String, &IID_IIterable_Pair_String_String},
                                       0,
                                       headers_destroy};

/* a copy of the headers as they are now. */
static HRESULT view_new(HEADERS *h, void **out)
{
    *out = nullptr;
    HEADERS *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_map_view_vtbl, g_iterable_vtbl};
    WrtAgileInit(&v->Object, &g_view_class, vtables);
    InitializeSRWLock(&v->Lock);
    v->Kind = h->Kind;
    HRESULT hr = S_OK;
    AcquireSRWLockShared(&h->Lock);
    for (UINT32 i = 0; i < h->Count && SUCCEEDED(hr); i++)
        hr = put_value(v, h->Entries[i].Name, wcslen(h->Entries[i].Name), h->Entries[i].Value,
                       wcslen(h->Entries[i].Value), FALSE, nullptr);
    ReleaseSRWLockShared(&h->Lock);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&v->Object));
        return hr;
    }
    *out = WrtAgileIface(&v->Object);
    return S_OK;
}

HRESULT HttpHeadersNew(HEADERS_KIND kind, HEADERS **out)
{
    *out = nullptr;
    HEADERS *h = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*h));
    if (!h)
        return E_OUTOFMEMORY;
    const void *typed = kind == HEADERS_REQUEST    ? g_request_vtbl
                        : kind == HEADERS_RESPONSE ? g_response_vtbl
                                                   : g_content_vtbl;
    const void *vtables[] = {typed, &WrtWeakSourceVtbl, g_map_vtbl, g_iterable_vtbl, g_stringable_vtbl};
    WrtAgileInit(&h->Object, &g_classes[kind], vtables);
    InitializeSRWLock(&h->Lock);
    h->Kind = kind;
    *out = h;
    return S_OK;
}

IInspectable *HttpHeadersIface(HEADERS *h)
{
    return WrtAgileIface(&h->Object);
}

HEADERS *HttpHeadersOf(void *iface)
{
    if (!iface)
        return nullptr;
    const void *vtbl = ((WRT_IFACE *)iface)->Vtbl;
    return vtbl == g_request_vtbl || vtbl == g_response_vtbl || vtbl == g_content_vtbl ? headers_of(iface) : nullptr;
}

/* ------------------------------------------------------------------ the content collection made by a program */

static HRESULT STDMETHODCALLTYPE content_collection_activate(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    HEADERS *h;
    HRESULT hr = HttpHeadersNew(HEADERS_CONTENT, &h);
    if (SUCCEEDED(hr))
        *out = HttpHeadersIface(h);
    return hr;
}

static const void *const g_collection_activate_vtbl[] = {WRT_SLOTS_INSPECTABLE, content_collection_activate};

static void collection_factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_collection_factory = {nullptr, 1, {&IID_IActivationFactory}, 0, collection_factory_destroy};

HRESULT HttpContentHeadersFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_collection_activate_vtbl};
    WrtAgileInit(f, &g_collection_factory, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}
