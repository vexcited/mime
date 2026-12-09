/*
 * vectors of header values. a vector of the parameters of a value tells the value when it changes. a collection
 * bound to a header reads its elements from the text of the header whenever that text is not the one it wrote
 * last, and writes the header again after every change of itself or of one of its elements. the cache directives
 * of Cache-Control have their own properties over the elements of the same names.
 */
#include "windows_web_http_private.h"
#include <rtl.h>

struct VECTOR {
    WRT_AGILE Object;
    WRT_CLASS Class;
    VALUE_KIND Kind;
    SRWLOCK Lock;
    IUnknown **Items;
    UINT32 Count, Capacity;
    void (*Changed)(void *context);
    void *Context;
    HEADERS *Headers;
    WCHAR *Name, *Last;
    BOOL Bound, CacheDirectives, Synced;
};

static VECTOR *vector_of(void *iface)
{
    return (VECTOR *)((WRT_IFACE *)iface)->Owner;
}

static WCHAR *dup(const WCHAR *text)
{
    if (!text)
        return nullptr;
    SIZE_T n = wcslen(text);
    WCHAR *out = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (out)
        memcpy(out, text, (n + 1) * sizeof(WCHAR));
    return out;
}

static void element_changed(void *context);

/* an element is watched while it is in the vector. under the lock. */
static void watch(VECTOR *v, IUnknown *element, BOOL on)
{
    VALUE *value = v->Kind == KIND_METHOD ? nullptr : HttpValueOf(element, v->Kind);
    if (value)
        HttpValueWatch(value, on ? element_changed : nullptr, on ? v : nullptr);
}

static void clear_items(VECTOR *v)
{
    for (UINT32 i = 0; i < v->Count; i++) {
        watch(v, v->Items[i], FALSE);
        HttpRelease(v->Items[i]);
    }
    v->Count = 0;
}

static BOOL grow(VECTOR *v)
{
    if (v->Count < v->Capacity)
        return TRUE;
    UINT32 capacity = v->Capacity ? v->Capacity * 2 : 4;
    IUnknown **grown = v->Items ? HeapReAlloc(GetProcessHeap(), 0, v->Items, capacity * sizeof(IUnknown *))
                                : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(IUnknown *));
    if (!grown)
        return FALSE;
    v->Items = grown;
    v->Capacity = capacity;
    return TRUE;
}

/* the text of an element as the header holds it. */
static WCHAR *element_text(VECTOR *v, IUnknown *element)
{
    if (v->Kind == KIND_METHOD) {
        HSTRING name = nullptr;
        ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(element, 6))(element, &name);
        UINT32 n;
        const WCHAR *text = WindowsGetStringRawBuffer(name, &n);
        WCHAR *out = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
        if (out) {
            memcpy(out, text, n * sizeof(WCHAR));
            out[n] = 0;
        }
        WindowsDeleteString(name);
        return out;
    }
    return HttpValueText(HttpValueOf(element, v->Kind));
}

/* the header written from the elements, or removed when there are none. under the lock. */
static void sync_out(VECTOR *v)
{
    if (!v->Bound)
        return;
    SIZE_T size = 1;
    WCHAR **texts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (v->Count ? v->Count : 1) * sizeof(WCHAR *));
    if (!texts)
        return;
    for (UINT32 i = 0; i < v->Count; i++) {
        texts[i] = element_text(v, v->Items[i]);
        size += (texts[i] ? wcslen(texts[i]) : 0) + 2;
    }
    WCHAR *joined = HeapAlloc(GetProcessHeap(), 0, size * sizeof(WCHAR));
    if (joined) {
        WCHAR separator = HttpValueSeparator(v->Kind);
        SIZE_T n = 0;
        for (UINT32 i = 0; i < v->Count; i++) {
            if (i) {
                if (separator != L' ')
                    joined[n++] = separator;
                joined[n++] = L' ';
            }
            SIZE_T k = texts[i] ? wcslen(texts[i]) : 0;
            memcpy(joined + n, texts[i], k * sizeof(WCHAR));
            n += k;
        }
        joined[n] = 0;
        HttpHeadersSet(v->Headers, v->Name, v->Count ? joined : nullptr);
        HeapFree(GetProcessHeap(), 0, v->Last);
        v->Last = v->Count ? joined : nullptr;
        if (!v->Count)
            HeapFree(GetProcessHeap(), 0, joined);
    }
    for (UINT32 i = 0; i < v->Count; i++)
        HeapFree(GetProcessHeap(), 0, texts[i]);
    HeapFree(GetProcessHeap(), 0, texts);
}

/* the elements read again from the header when its text is not the one written last. under the lock. */
static void sync_in(VECTOR *v)
{
    if (!v->Bound)
        return;
    WCHAR *text = HttpHeadersFind(v->Headers, v->Name);
    BOOL same = v->Synced && ((!text && !v->Last) || (text && v->Last && !wcscmp(text, v->Last)));
    if (same) {
        HeapFree(GetProcessHeap(), 0, text);
        return;
    }
    clear_items(v);
    HeapFree(GetProcessHeap(), 0, v->Last);
    v->Last = text;
    v->Synced = TRUE;
    if (!text)
        return;
    if (v->Kind == KIND_METHOD || v->Kind == KIND_LANGUAGE) {
        for (const WCHAR *p = text; *p;) {
            while (*p == L' ' || *p == L',')
                p++;
            const WCHAR *start = p;
            while (*p && *p != L',' && *p != L' ')
                p++;
            if (p == start)
                continue;
            WCHAR *word = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)(p - start) + 1) * sizeof(WCHAR));
            if (!word || !grow(v)) {
                HeapFree(GetProcessHeap(), 0, word);
                break;
            }
            memcpy(word, start, (SIZE_T)(p - start) * sizeof(WCHAR));
            word[p - start] = 0;
            IUnknown *element = nullptr;
            if (v->Kind == KIND_METHOD) {
                HttpMethodNew(word, (void **)&element);
            } else {
                VALUE *language = HttpValueNew(KIND_LANGUAGE, word, nullptr);
                element = language ? (IUnknown *)HttpValueIface(language) : nullptr;
            }
            HeapFree(GetProcessHeap(), 0, word);
            if (element)
                v->Items[v->Count++] = element;
        }
        return;
    }
    VALUE **values;
    UINT32 count;
    if (FAILED(HttpValueParseList(text, wcslen(text), v->Kind, &values, &count)))
        return;
    for (UINT32 i = 0; i < count; i++) {
        if (grow(v)) {
            v->Items[v->Count++] = (IUnknown *)HttpValueIface(values[i]);
            watch(v, v->Items[v->Count - 1], TRUE);
        } else {
            HttpRelease(HttpValueIface(values[i]));
        }
    }
    HeapFree(GetProcessHeap(), 0, values);
}

static void notify(VECTOR *v)
{
    sync_out(v);
}

static void element_changed(void *context)
{
    VECTOR *v = context;
    AcquireSRWLockExclusive(&v->Lock);
    sync_out(v);
    ReleaseSRWLockExclusive(&v->Lock);
    if (v->Changed)
        v->Changed(v->Context);
}

/* an element handed in, as one of ours: a value of another program's is copied through its text. */
static HRESULT own_element(VECTOR *v, IUnknown *element, IUnknown **out)
{
    *out = nullptr;
    if (!element)
        return E_INVALIDARG;
    if (v->Kind == KIND_METHOD) {
        IUnknown *method = nullptr;
        HRESULT hr = element->lpVtbl->QueryInterface(element, &IID_IHttpMethod, (void **)&method);
        if (FAILED(hr))
            return hr;
        *out = method;
        return S_OK;
    }
    VALUE *value = HttpValueFrom(element, v->Kind);
    if (!value)
        return E_INVALIDARG;
    *out = (IUnknown *)HttpValueIface(value);
    return S_OK;
}

/* ------------------------------------------------------------------ IVector<T> */

/* every operation reads the header again first, under the lock of the vector. */
static void begin(VECTOR *v, BOOL write)
{
    AcquireSRWLockExclusive(&v->Lock);
    sync_in(v);
}

static void end(VECTOR *v, BOOL changed_now)
{
    if (changed_now)
        notify(v);
    ReleaseSRWLockExclusive(&v->Lock);
    if (changed_now && v->Changed)
        v->Changed(v->Context);
}

static HRESULT STDMETHODCALLTYPE get_at(void *This, UINT32 index, IUnknown **out)
{
    if (!out)
        return E_POINTER;
    VECTOR *v = vector_of(This);
    begin(v, FALSE);
    *out = index < v->Count ? v->Items[index] : nullptr;
    HttpAddRef(*out);
    end(v, FALSE);
    return *out ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    VECTOR *v = vector_of(This);
    begin(v, FALSE);
    *out = v->Count;
    end(v, FALSE);
    return S_OK;
}

static IUnknown *identity(IUnknown *p)
{
    IUnknown *unknown = nullptr;
    if (p && SUCCEEDED(p->lpVtbl->QueryInterface(p, &IID_IUnknown, (void **)&unknown)))
        unknown->lpVtbl->Release(unknown);
    return unknown;
}

static HRESULT STDMETHODCALLTYPE index_of(void *This, IUnknown *value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    VECTOR *v = vector_of(This);
    *index = 0;
    *found = FALSE;
    IUnknown *want = identity(value);
    begin(v, FALSE);
    for (UINT32 i = 0; i < v->Count && !*found; i++)
        if (identity(v->Items[i]) == want) {
            *index = i;
            *found = TRUE;
        }
    end(v, FALSE);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE set_at(void *This, UINT32 index, IUnknown *value)
{
    VECTOR *v = vector_of(This);
    IUnknown *element;
    HRESULT hr = own_element(v, value, &element);
    if (FAILED(hr))
        return hr;
    begin(v, TRUE);
    if (index < v->Count) {
        watch(v, v->Items[index], FALSE);
        HttpRelease(v->Items[index]);
        v->Items[index] = element;
        watch(v, element, TRUE);
        element = nullptr;
    } else {
        hr = E_BOUNDS_;
    }
    end(v, SUCCEEDED(hr));
    HttpRelease(element);
    return hr;
}

static HRESULT STDMETHODCALLTYPE insert_at(void *This, UINT32 index, IUnknown *value)
{
    VECTOR *v = vector_of(This);
    IUnknown *element;
    HRESULT hr = own_element(v, value, &element);
    if (FAILED(hr))
        return hr;
    begin(v, TRUE);
    if (index > v->Count)
        hr = E_BOUNDS_;
    else if (!grow(v))
        hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) {
        memmove(v->Items + index + 1, v->Items + index, (v->Count - index) * sizeof(IUnknown *));
        v->Items[index] = element;
        v->Count++;
        watch(v, element, TRUE);
        element = nullptr;
    }
    end(v, SUCCEEDED(hr));
    HttpRelease(element);
    return hr;
}

static HRESULT STDMETHODCALLTYPE remove_at(void *This, UINT32 index)
{
    VECTOR *v = vector_of(This);
    IUnknown *gone = nullptr;
    begin(v, TRUE);
    if (index < v->Count) {
        gone = v->Items[index];
        watch(v, gone, FALSE);
        memmove(v->Items + index, v->Items + index + 1, (v->Count - index - 1) * sizeof(IUnknown *));
        v->Count--;
    }
    end(v, gone != nullptr);
    if (!gone)
        return E_BOUNDS_;
    HttpRelease(gone);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE append(void *This, IUnknown *value)
{
    VECTOR *v = vector_of(This);
    IUnknown *element;
    HRESULT hr = own_element(v, value, &element);
    if (FAILED(hr))
        return hr;
    begin(v, TRUE);
    if (grow(v)) {
        v->Items[v->Count++] = element;
        watch(v, element, TRUE);
        element = nullptr;
    } else {
        hr = E_OUTOFMEMORY;
    }
    end(v, SUCCEEDED(hr));
    HttpRelease(element);
    return hr;
}

static HRESULT STDMETHODCALLTYPE remove_at_end(void *This)
{
    VECTOR *v = vector_of(This);
    begin(v, TRUE);
    UINT32 count = v->Count;
    end(v, FALSE);
    return count ? remove_at(This, count - 1) : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE clear(void *This)
{
    VECTOR *v = vector_of(This);
    begin(v, TRUE);
    clear_items(v);
    end(v, TRUE);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_many(void *This, UINT32 start, UINT32 capacity, IUnknown **items,
                                          UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    VECTOR *v = vector_of(This);
    *actual = 0;
    begin(v, FALSE);
    HRESULT hr = start <= v->Count ? S_OK : E_BOUNDS_;
    for (UINT32 i = start; SUCCEEDED(hr) && i < v->Count && *actual < capacity; i++) {
        items[*actual] = v->Items[i];
        HttpAddRef(items[(*actual)++]);
    }
    end(v, FALSE);
    return hr;
}

static HRESULT STDMETHODCALLTYPE replace_all(void *This, UINT32 count, IUnknown **values)
{
    if (count && !values)
        return E_POINTER;
    VECTOR *v = vector_of(This);
    IUnknown **elements = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (count ? count : 1) * sizeof(IUnknown *));
    if (!elements)
        return E_OUTOFMEMORY;
    HRESULT hr = S_OK;
    for (UINT32 i = 0; i < count && SUCCEEDED(hr); i++)
        hr = own_element(v, values[i], &elements[i]);
    if (SUCCEEDED(hr)) {
        begin(v, TRUE);
        clear_items(v);
        for (UINT32 i = 0; i < count; i++) {
            if (!grow(v))
                break;
            v->Items[v->Count++] = elements[i];
            watch(v, elements[i], TRUE);
            elements[i] = nullptr;
        }
        end(v, TRUE);
    }
    for (UINT32 i = 0; i < count; i++)
        HttpRelease(elements[i]);
    HeapFree(GetProcessHeap(), 0, elements);
    return hr;
}

static HRESULT copy_of(VECTOR *v, BOOL iterator, void **out);

static HRESULT STDMETHODCALLTYPE get_view(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    return copy_of(vector_of(This), FALSE, out);
}

static HRESULT STDMETHODCALLTYPE first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    return copy_of(vector_of(This), TRUE, out);
}

/* ------------------------------------------------------------------ iterators and views */

typedef struct COPY {
    WRT_AGILE Object;
    WRT_CLASS Class;
    const VECTOR_TYPE *Type;
    IUnknown **Items;
    UINT32 Count, Index;
} COPY;

static COPY *copy_of_iface(void *iface)
{
    return (COPY *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE copy_get_at(void *This, UINT32 index, IUnknown **out)
{
    if (!out)
        return E_POINTER;
    COPY *c = copy_of_iface(This);
    *out = index < c->Count ? c->Items[index] : nullptr;
    HttpAddRef(*out);
    return *out ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE copy_get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = copy_of_iface(This)->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE copy_index_of(void *This, IUnknown *value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    COPY *c = copy_of_iface(This);
    *index = 0;
    *found = FALSE;
    for (UINT32 i = 0; i < c->Count && !*found; i++)
        if (identity(c->Items[i]) == identity(value)) {
            *index = i;
            *found = TRUE;
        }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE copy_get_many(void *This, UINT32 start, UINT32 capacity, IUnknown **items,
                                               UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    COPY *c = copy_of_iface(This);
    *actual = 0;
    if (start > c->Count)
        return E_BOUNDS_;
    for (UINT32 i = start; i < c->Count && *actual < capacity; i++) {
        items[*actual] = c->Items[i];
        HttpAddRef(items[(*actual)++]);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE copy_current(void *This, IUnknown **out)
{
    return copy_get_at(This, copy_of_iface(This)->Index, out);
}

static HRESULT STDMETHODCALLTYPE copy_has(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = copy_of_iface(This)->Index < copy_of_iface(This)->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE copy_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    COPY *c = copy_of_iface(This);
    if (c->Index < c->Count)
        c->Index++;
    *out = c->Index < c->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE copy_many(void *This, UINT32 capacity, IUnknown **items, UINT32 *actual)
{
    COPY *c = copy_of_iface(This);
    HRESULT hr = copy_get_many(This, c->Index, capacity, items, actual);
    if (SUCCEEDED(hr))
        c->Index += *actual;
    return hr;
}

static HRESULT copy_new(const VECTOR_TYPE *type, IUnknown **items, UINT32 count, BOOL iterator, void **out);

static HRESULT STDMETHODCALLTYPE copy_first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    COPY *c = copy_of_iface(This);
    return copy_new(c->Type, c->Items, c->Count, TRUE, out);
}

#define IN WRT_SLOTS_INSPECTABLE
static const void *const g_view_vtbl[] = {IN, copy_get_at, copy_get_size, copy_index_of, copy_get_many};
static const void *const g_view_iterable_vtbl[] = {IN, copy_first};
static const void *const g_iterator_vtbl[] = {IN, copy_current, copy_has, copy_next, copy_many};
#undef IN

static void copy_destroy(WRT_OBJECT *object)
{
    COPY *c = (COPY *)object;
    for (UINT32 i = 0; i < c->Count; i++)
        HttpRelease(c->Items[i]);
    HeapFree(GetProcessHeap(), 0, c->Items);
    HeapFree(GetProcessHeap(), 0, c);
}

/* a view or an iterator over the same items, referenced again. */
static HRESULT copy_new(const VECTOR_TYPE *type, IUnknown **items, UINT32 count, BOOL iterator, void **out)
{
    *out = nullptr;
    COPY *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c)
        return E_OUTOFMEMORY;
    c->Items = HeapAlloc(GetProcessHeap(), 0, (count ? count : 1) * sizeof(IUnknown *));
    if (!c->Items) {
        HeapFree(GetProcessHeap(), 0, c);
        return E_OUTOFMEMORY;
    }
    for (UINT32 i = 0; i < count; i++) {
        c->Items[i] = items[i];
        HttpAddRef(items[i]);
    }
    c->Count = count;
    c->Type = type;
    if (iterator) {
        c->Class = (WRT_CLASS){type->IteratorName, 1, {type->Iterator}, 0, copy_destroy};
        const void *vtables[] = {g_iterator_vtbl};
        WrtAgileInit(&c->Object, &c->Class, vtables);
    } else {
        c->Class = (WRT_CLASS){type->ViewName, 2, {type->View, type->Iterable}, 0, copy_destroy};
        const void *vtables[] = {g_view_vtbl, g_view_iterable_vtbl};
        WrtAgileInit(&c->Object, &c->Class, vtables);
    }
    *out = WrtAgileIface(&c->Object);
    return S_OK;
}

static HRESULT copy_of(VECTOR *v, BOOL iterator, void **out)
{
    begin(v, FALSE);
    HRESULT hr = copy_new(HttpValueVectorType(v->Kind), v->Items, v->Count, iterator, out);
    end(v, FALSE);
    return hr;
}

/* ------------------------------------------------------------------ the typed collections */

static HRESULT parse_add(VECTOR *v, HSTRING input)
{
    UINT32 n;
    const WCHAR *text = WindowsGetStringRawBuffer(input, &n);
    if (v->Kind == KIND_METHOD || v->Kind == KIND_LANGUAGE) {
        WCHAR *word = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
        if (!word)
            return E_OUTOFMEMORY;
        memcpy(word, text, n * sizeof(WCHAR));
        word[n] = 0;
        IUnknown *element = nullptr;
        HRESULT hr = E_INVALIDARG;
        BOOL token = n != 0;
        for (UINT32 i = 0; i < n && token; i++)
            token = word[i] > 0x20 && word[i] < 0x7F && word[i] != L',';
        if (token && v->Kind == KIND_METHOD) {
            hr = HttpMethodNew(word, (void **)&element);
        } else if (token) {
            VALUE *language = HttpValueNew(KIND_LANGUAGE, word, nullptr);
            hr = language ? S_OK : E_OUTOFMEMORY;
            element = language ? (IUnknown *)HttpValueIface(language) : nullptr;
        }
        HeapFree(GetProcessHeap(), 0, word);
        if (SUCCEEDED(hr))
            hr = append(WrtAgileIface(&v->Object), element);
        HttpRelease(element);
        return hr;
    }
    VALUE **values;
    UINT32 count;
    HRESULT hr = HttpValueParseList(text, n, v->Kind, &values, &count);
    if (FAILED(hr))
        return hr;
    for (UINT32 i = 0; i < count; i++) {
        if (SUCCEEDED(hr))
            hr = append(WrtAgileIface(&v->Object), (IUnknown *)HttpValueIface(values[i]));
        HttpRelease(HttpValueIface(values[i]));
    }
    HeapFree(GetProcessHeap(), 0, values);
    return hr;
}

static HRESULT STDMETHODCALLTYPE collection_parse_add(void *This, HSTRING input)
{
    return parse_add(vector_of(This), input);
}

static HRESULT STDMETHODCALLTYPE collection_try_parse_add(void *This, HSTRING input, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    HRESULT hr = parse_add(vector_of(This), input);
    *out = SUCCEEDED(hr);
    return hr == E_OUTOFMEMORY ? hr : S_OK;
}

/* the delta in seconds of a cache directive, as a TimeSpan. */
static HRESULT get_directive(void *This, const WCHAR *name, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    VECTOR *v = vector_of(This);
    BOOL found = FALSE;
    INT64 seconds = 0;
    begin(v, FALSE);
    for (UINT32 i = 0; i < v->Count && !found; i++) {
        VALUE *value = HttpValueOf(v->Items[i], KIND_NAME_VALUE);
        if (value && !_wcsicmp(HttpValueName(value), name)) {
            WCHAR *text = HttpValueText(value);
            const WCHAR *equals = text ? wcschr(text, L'=') : nullptr;
            if (equals) {
                found = TRUE;
                for (const WCHAR *p = equals + 1; *p >= L'0' && *p <= L'9'; p++)
                    seconds = seconds * 10 + (*p - L'0');
            }
            HeapFree(GetProcessHeap(), 0, text);
        }
    }
    end(v, FALSE);
    return found ? HttpBoxTimeSpan(seconds * 10000000, out) : S_OK;
}

static HRESULT put_directive(void *This, const WCHAR *name, IUnknown *value)
{
    VECTOR *v = vector_of(This);
    INT64 ticks = 0;
    if (value) {
        HRESULT hr = HttpUnbox64(value, &ticks);
        if (FAILED(hr))
            return hr;
    }
    begin(v, TRUE);
    for (UINT32 i = 0; i < v->Count;) {
        VALUE *existing = HttpValueOf(v->Items[i], KIND_NAME_VALUE);
        if (existing && !_wcsicmp(HttpValueName(existing), name)) {
            watch(v, v->Items[i], FALSE);
            HttpRelease(v->Items[i]);
            memmove(v->Items + i, v->Items + i + 1, (v->Count - i - 1) * sizeof(IUnknown *));
            v->Count--;
            continue;
        }
        i++;
    }
    HRESULT hr = S_OK;
    if (value) {
        WCHAR seconds[24];
        _snwprintf(seconds, RTL_NUMBER_OF(seconds), L"%I64d", ticks / 10000000);
        VALUE *directive = HttpValueNew(KIND_NAME_VALUE, name, seconds);
        if (directive && grow(v)) {
            v->Items[v->Count++] = (IUnknown *)HttpValueIface(directive);
            watch(v, v->Items[v->Count - 1], TRUE);
        } else {
            if (directive)
                HttpRelease(HttpValueIface(directive));
            hr = E_OUTOFMEMORY;
        }
    }
    end(v, TRUE);
    return hr;
}

static HRESULT STDMETHODCALLTYPE get_max_age(void *This, void **out) { return get_directive(This, L"max-age", out); }
static HRESULT STDMETHODCALLTYPE put_max_age(void *This, IUnknown *v) { return put_directive(This, L"max-age", v); }
static HRESULT STDMETHODCALLTYPE get_max_stale(void *This, void **out)
{
    return get_directive(This, L"max-stale", out);
}
static HRESULT STDMETHODCALLTYPE put_max_stale(void *This, IUnknown *v) { return put_directive(This, L"max-stale", v); }
static HRESULT STDMETHODCALLTYPE get_min_fresh(void *This, void **out)
{
    return get_directive(This, L"min-fresh", out);
}
static HRESULT STDMETHODCALLTYPE put_min_fresh(void *This, IUnknown *v) { return put_directive(This, L"min-fresh", v); }
static HRESULT STDMETHODCALLTYPE get_shared_max_age(void *This, void **out)
{
    return get_directive(This, L"s-maxage", out);
}
static HRESULT STDMETHODCALLTYPE put_shared_max_age(void *This, IUnknown *v)
{
    return put_directive(This, L"s-maxage", v);
}

static HRESULT STDMETHODCALLTYPE collection_to_string(void *This, HSTRING *out)
{
    VECTOR *v = vector_of(This);
    begin(v, FALSE);
    BOOL bound = v->Bound;
    end(v, FALSE);
    WCHAR *text = bound ? HttpHeadersFind(v->Headers, v->Name) : nullptr;
    HRESULT hr = HttpString(text, text ? wcslen(text) : 0, out);
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

#define IN WRT_SLOTS_INSPECTABLE
static const void *const g_vector_vtbl[] = {IN,     get_at,      get_size, get_view, index_of,      set_at,
                                            insert_at, remove_at, append,  clear,    remove_at_end, get_many,
                                            replace_all};
static const void *const g_iterable_vtbl[] = {IN, first};
static const void *const g_typed_vtbl[] = {IN, collection_parse_add, collection_try_parse_add};
static const void *const g_cache_vtbl[] = {IN,           get_max_age,   put_max_age,        get_max_stale,
                                           put_max_stale, get_min_fresh, put_min_fresh,      get_shared_max_age,
                                           put_shared_max_age, collection_parse_add, collection_try_parse_add};
static const void *const g_string_vtbl[] = {IN, collection_to_string};
#undef IN

static void vector_destroy(WRT_OBJECT *object)
{
    VECTOR *v = (VECTOR *)object;
    clear_items(v);
    HeapFree(GetProcessHeap(), 0, v->Items);
    HeapFree(GetProcessHeap(), 0, v->Name);
    HeapFree(GetProcessHeap(), 0, v->Last);
    if (v->Headers)
        HttpRelease(HttpHeadersIface(v->Headers));
    HeapFree(GetProcessHeap(), 0, v);
}

/* the typed interface of the collection of each kind and its class name. */
static const struct {
    const IID *Iid;
    LPCWSTR Name;
} g_collections[] = {
    [KIND_NAME_VALUE] = {&IID_IHttpCacheDirectiveHeaderValueCollection,
                         L"Windows.Web.Http.Headers.HttpCacheDirectiveHeaderValueCollection"},
    [KIND_MEDIA_TYPE_QUALITY] = {&IID_IHttpMediaTypeWithQualityHeaderValueCollection,
                                 L"Windows.Web.Http.Headers.HttpMediaTypeWithQualityHeaderValueCollection"},
    [KIND_CODING] = {&IID_IHttpContentCodingHeaderValueCollection,
                     L"Windows.Web.Http.Headers.HttpContentCodingHeaderValueCollection"},
    [KIND_CODING_QUALITY] = {&IID_IHttpContentCodingWithQualityHeaderValueCollection,
                             L"Windows.Web.Http.Headers.HttpContentCodingWithQualityHeaderValueCollection"},
    [KIND_LANGUAGE_QUALITY] = {&IID_IHttpLanguageRangeWithQualityHeaderValueCollection,
                               L"Windows.Web.Http.Headers.HttpLanguageRangeWithQualityHeaderValueCollection"},
    [KIND_CHALLENGE] = {&IID_IHttpChallengeHeaderValueCollection,
                        L"Windows.Web.Http.Headers.HttpChallengeHeaderValueCollection"},
    [KIND_CONNECTION] = {&IID_IHttpConnectionOptionHeaderValueCollection,
                         L"Windows.Web.Http.Headers.HttpConnectionOptionHeaderValueCollection"},
    [KIND_COOKIE_PAIR] = {&IID_IHttpCookiePairHeaderValueCollection,
                          L"Windows.Web.Http.Headers.HttpCookiePairHeaderValueCollection"},
    [KIND_EXPECTATION] = {&IID_IHttpExpectationHeaderValueCollection,
                          L"Windows.Web.Http.Headers.HttpExpectationHeaderValueCollection"},
    [KIND_TRANSFER] = {&IID_IHttpTransferCodingHeaderValueCollection,
                       L"Windows.Web.Http.Headers.HttpTransferCodingHeaderValueCollection"},
    [KIND_PRODUCT_INFO] = {&IID_IHttpProductInfoHeaderValueCollection,
                           L"Windows.Web.Http.Headers.HttpProductInfoHeaderValueCollection"},
    [KIND_METHOD] = {&IID_IHttpMethodHeaderValueCollection,
                     L"Windows.Web.Http.Headers.HttpMethodHeaderValueCollection"},
    [KIND_LANGUAGE] = {&IID_IHttpLanguageHeaderValueCollection,
                       L"Windows.Web.Http.Headers.HttpLanguageHeaderValueCollection"},
};

HRESULT HttpValueVectorNew(VALUE_KIND kind, const VECTOR_BINDING *binding, void (*changed)(void *context),
                           void *context, IUnknown **out)
{
    *out = nullptr;
    VECTOR *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v)
        return E_OUTOFMEMORY;
    const VECTOR_TYPE *type = HttpValueVectorType(kind);
    if (binding) {
        /* the typed interface is the default one of the class, the one a property hands out. */
        v->Class = (WRT_CLASS){g_collections[kind].Name,
                               4,
                               {g_collections[kind].Iid, type->Vector, type->Iterable, &IID_IWrtStringable},
                               0,
                               vector_destroy};
        const void *vtables[] = {binding->CacheDirectives ? g_cache_vtbl : g_typed_vtbl, g_vector_vtbl,
                                 g_iterable_vtbl, g_string_vtbl};
        WrtAgileInit(&v->Object, &v->Class, vtables);
        v->Bound = TRUE;
        v->CacheDirectives = binding->CacheDirectives;
        v->Headers = binding->Headers;
        HttpAddRef(HttpHeadersIface(v->Headers));
        if (!(v->Name = dup(binding->Name))) {
            WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&v->Object));
            return E_OUTOFMEMORY;
        }
    } else {
        v->Class = (WRT_CLASS){type->VectorName, 2, {type->Vector, type->Iterable}, 0, vector_destroy};
        const void *vtables[] = {g_vector_vtbl, g_iterable_vtbl};
        WrtAgileInit(&v->Object, &v->Class, vtables);
    }
    InitializeSRWLock(&v->Lock);
    v->Kind = kind;
    v->Changed = changed;
    v->Context = context;
    *out = (IUnknown *)WrtAgileIface(&v->Object);
    return S_OK;
}

HRESULT HttpValueVectorItems(IUnknown *vector, VALUE ***items, UINT32 *count)
{
    VECTOR *v = vector_of(vector);
    begin(v, FALSE);
    *count = 0;
    *items = HeapAlloc(GetProcessHeap(), 0, (v->Count ? v->Count : 1) * sizeof(VALUE *));
    for (UINT32 i = 0; *items && i < v->Count; i++) {
        VALUE *value = HttpValueOf(v->Items[i], v->Kind);
        if (value) {
            HttpAddRef(v->Items[i]);
            (*items)[(*count)++] = value;
        }
    }
    end(v, FALSE);
    return *items ? S_OK : E_OUTOFMEMORY;
}

HRESULT HttpValueVectorAppend(IUnknown *vector, VALUE *value)
{
    return append(vector, (IUnknown *)HttpValueIface(value));
}

HRESULT HttpValueVectorRemove(IUnknown *vector, VALUE *value)
{
    UINT32 index;
    BOOLEAN found;
    index_of(vector, (IUnknown *)HttpValueIface(value), &index, &found);
    return found ? remove_at(vector, index) : S_OK;
}
