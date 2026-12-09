/* vectors of an enumeration: IVector<T> and its IIterable, and the IVectorView of a copy. */
#include "windows_web_http_private.h"
#include <rtl.h>

typedef struct ENUM_VECTOR {
    WRT_AGILE Object;
    WRT_CLASS Class;
    const ENUM_VECTOR_TYPE *Type;
    SRWLOCK Lock;
    INT32 *Items;
    UINT32 Count, Capacity;
} ENUM_VECTOR;

static ENUM_VECTOR *vector_of(void *iface)
{
    return (ENUM_VECTOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT check(ENUM_VECTOR *v, INT32 value)
{
    return v->Type->Valid && !v->Type->Valid(value) ? E_INVALIDARG : S_OK;
}

static BOOL grow(ENUM_VECTOR *v)
{
    if (v->Count < v->Capacity)
        return TRUE;
    UINT32 capacity = v->Capacity ? v->Capacity * 2 : 8;
    INT32 *grown = v->Items ? HeapReAlloc(GetProcessHeap(), 0, v->Items, capacity * sizeof(INT32))
                            : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(INT32));
    if (!grown)
        return FALSE;
    v->Items = grown;
    v->Capacity = capacity;
    return TRUE;
}

static HRESULT STDMETHODCALLTYPE get_at(void *This, UINT32 index, INT32 *out)
{
    if (!out)
        return E_POINTER;
    ENUM_VECTOR *v = vector_of(This);
    AcquireSRWLockShared(&v->Lock);
    HRESULT hr = index < v->Count ? S_OK : E_BOUNDS_;
    *out = SUCCEEDED(hr) ? v->Items[index] : 0;
    ReleaseSRWLockShared(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    ENUM_VECTOR *v = vector_of(This);
    AcquireSRWLockShared(&v->Lock);
    *out = v->Count;
    ReleaseSRWLockShared(&v->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_view(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    INT32 *items;
    UINT32 count;
    HRESULT hr = HttpEnumVectorItems(This, &items, &count);
    if (SUCCEEDED(hr))
        hr = HttpEnumVectorNew(vector_of(This)->Type, TRUE, items, count, out);
    HeapFree(GetProcessHeap(), 0, items);
    return hr;
}

static HRESULT STDMETHODCALLTYPE index_of(void *This, INT32 value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    ENUM_VECTOR *v = vector_of(This);
    *index = 0;
    *found = FALSE;
    AcquireSRWLockShared(&v->Lock);
    for (UINT32 i = 0; i < v->Count && !*found; i++)
        if (v->Items[i] == value) {
            *index = i;
            *found = TRUE;
        }
    ReleaseSRWLockShared(&v->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE set_at(void *This, UINT32 index, INT32 value)
{
    ENUM_VECTOR *v = vector_of(This);
    HRESULT hr = check(v, value);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&v->Lock);
    hr = index < v->Count ? S_OK : E_BOUNDS_;
    if (SUCCEEDED(hr))
        v->Items[index] = value;
    ReleaseSRWLockExclusive(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE insert_at(void *This, UINT32 index, INT32 value)
{
    ENUM_VECTOR *v = vector_of(This);
    HRESULT hr = check(v, value);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&v->Lock);
    if (index > v->Count)
        hr = E_BOUNDS_;
    else if (!grow(v))
        hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) {
        memmove(v->Items + index + 1, v->Items + index, (v->Count - index) * sizeof(INT32));
        v->Items[index] = value;
        v->Count++;
    }
    ReleaseSRWLockExclusive(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE remove_at(void *This, UINT32 index)
{
    ENUM_VECTOR *v = vector_of(This);
    AcquireSRWLockExclusive(&v->Lock);
    HRESULT hr = index < v->Count ? S_OK : E_BOUNDS_;
    if (SUCCEEDED(hr)) {
        memmove(v->Items + index, v->Items + index + 1, (v->Count - index - 1) * sizeof(INT32));
        v->Count--;
    }
    ReleaseSRWLockExclusive(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE append(void *This, INT32 value)
{
    ENUM_VECTOR *v = vector_of(This);
    HRESULT hr = check(v, value);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&v->Lock);
    if (grow(v))
        v->Items[v->Count++] = value;
    else
        hr = E_OUTOFMEMORY;
    ReleaseSRWLockExclusive(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE remove_at_end(void *This)
{
    ENUM_VECTOR *v = vector_of(This);
    AcquireSRWLockExclusive(&v->Lock);
    HRESULT hr = v->Count ? S_OK : E_BOUNDS_;
    if (SUCCEEDED(hr))
        v->Count--;
    ReleaseSRWLockExclusive(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE clear(void *This)
{
    ENUM_VECTOR *v = vector_of(This);
    AcquireSRWLockExclusive(&v->Lock);
    v->Count = 0;
    ReleaseSRWLockExclusive(&v->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_many(void *This, UINT32 start, UINT32 capacity, INT32 *items, UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    ENUM_VECTOR *v = vector_of(This);
    *actual = 0;
    AcquireSRWLockShared(&v->Lock);
    HRESULT hr = start <= v->Count ? S_OK : E_BOUNDS_;
    for (UINT32 i = start; SUCCEEDED(hr) && i < v->Count && *actual < capacity; i++)
        items[(*actual)++] = v->Items[i];
    ReleaseSRWLockShared(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE replace_all(void *This, UINT32 count, INT32 *items)
{
    if (count && !items)
        return E_POINTER;
    ENUM_VECTOR *v = vector_of(This);
    for (UINT32 i = 0; i < count; i++)
        if (FAILED(check(v, items[i])))
            return E_INVALIDARG;
    AcquireSRWLockExclusive(&v->Lock);
    v->Count = 0;
    HRESULT hr = S_OK;
    for (UINT32 i = 0; i < count && SUCCEEDED(hr); i++) {
        if (grow(v))
            v->Items[v->Count++] = items[i];
        else
            hr = E_OUTOFMEMORY;
    }
    ReleaseSRWLockExclusive(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE view_index_of(void *This, INT32 value, UINT32 *index, BOOLEAN *found)
{
    return index_of(This, value, index, found);
}

/* ------------------------------------------------------------------ iteration */

typedef struct ITERATOR {
    WRT_AGILE Object;
    WRT_CLASS Class;
    INT32 *Items;
    UINT32 Count, Index;
} ITERATOR;

static ITERATOR *iterator_of(void *iface)
{
    return (ITERATOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE iterator_current(void *This, INT32 *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    *out = it->Index < it->Count ? it->Items[it->Index] : 0;
    return it->Index < it->Count ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE iterator_has(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = iterator_of(This)->Index < iterator_of(This)->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    if (it->Index < it->Count)
        it->Index++;
    *out = it->Index < it->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_many(void *This, UINT32 capacity, INT32 *items, UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    UINT32 n = 0;
    while (n < capacity && it->Index < it->Count)
        items[n++] = it->Items[it->Index++];
    *actual = n;
    return S_OK;
}

static const void *const g_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterator_current, iterator_has, iterator_next,
                                              iterator_many};

static void iterator_destroy(WRT_OBJECT *object)
{
    ITERATOR *it = (ITERATOR *)object;
    HeapFree(GetProcessHeap(), 0, it->Items);
    HeapFree(GetProcessHeap(), 0, it);
}

static HRESULT STDMETHODCALLTYPE first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    ENUM_VECTOR *v = vector_of(This);
    ITERATOR *it = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*it));
    if (!it)
        return E_OUTOFMEMORY;
    it->Class = (WRT_CLASS){v->Type->IteratorName, 1, {v->Type->Iterator}, 0, iterator_destroy};
    const void *vtables[] = {g_iterator_vtbl};
    WrtAgileInit(&it->Object, &it->Class, vtables);
    HRESULT hr = HttpEnumVectorItems(This, &it->Items, &it->Count);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&it->Object));
        return hr;
    }
    *out = WrtAgileIface(&it->Object);
    return S_OK;
}

static const void *const g_vector_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_at, get_size, get_view, index_of,
                                            set_at, insert_at, remove_at, append, remove_at_end, clear, get_many,
                                            replace_all};
static const void *const g_view_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_at, get_size, view_index_of, get_many};
static const void *const g_iterable_vtbl[] = {WRT_SLOTS_INSPECTABLE, first};

static void vector_destroy(WRT_OBJECT *object)
{
    ENUM_VECTOR *v = (ENUM_VECTOR *)object;
    HeapFree(GetProcessHeap(), 0, v->Items);
    HeapFree(GetProcessHeap(), 0, v);
}

HRESULT HttpEnumVectorNew(const ENUM_VECTOR_TYPE *type, BOOL read_only, const INT32 *items, UINT32 count, void **out)
{
    *out = nullptr;
    ENUM_VECTOR *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v)
        return E_OUTOFMEMORY;
    v->Class = (WRT_CLASS){read_only ? type->ViewName : type->VectorName,
                           2,
                           {read_only ? type->View : type->Vector, type->Iterable},
                           0,
                           vector_destroy};
    const void *vtables[] = {read_only ? g_view_vtbl : g_vector_vtbl, g_iterable_vtbl};
    WrtAgileInit(&v->Object, &v->Class, vtables);
    InitializeSRWLock(&v->Lock);
    v->Type = type;
    for (UINT32 i = 0; i < count; i++) {
        if (!grow(v)) {
            WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&v->Object));
            return E_OUTOFMEMORY;
        }
        v->Items[v->Count++] = items[i];
    }
    *out = WrtAgileIface(&v->Object);
    return S_OK;
}

HRESULT HttpEnumVectorItems(void *vector, INT32 **items, UINT32 *count)
{
    ENUM_VECTOR *v = vector_of(vector);
    AcquireSRWLockShared(&v->Lock);
    *count = v->Count;
    *items = HeapAlloc(GetProcessHeap(), 0, (v->Count ? v->Count : 1) * sizeof(INT32));
    if (*items)
        memcpy(*items, v->Items, v->Count * sizeof(INT32));
    ReleaseSRWLockShared(&v->Lock);
    return *items ? S_OK : E_OUTOFMEMORY;
}

/*
 * the errors of ChainValidationResult a filter may be told to ignore: untrusted, expired, incomplete chain, wrong
 * usage, invalid name, revocation information missing and revocation failure.
 */
static BOOL ignorable(INT32 value)
{
    return value == 1 || value == 3 || value == 4 || value == 6 || value == 7 || value == 11 || value == 12;
}

const ENUM_VECTOR_TYPE HttpChainValidationResults = {
    &IID_IVector_ChainValidationResult,
    &IID_IVectorView_ChainValidationResult,
    &IID_IIterable_ChainValidationResult,
    &IID_IIterator_ChainValidationResult,
    L"Windows.Foundation.Collections.IVector`1<Windows.Security.Cryptography.Certificates.ChainValidationResult>",
    L"Windows.Foundation.Collections.IVectorView`1<Windows.Security.Cryptography.Certificates.ChainValidationResult>",
    L"Windows.Foundation.Collections.IIterator`1<Windows.Security.Cryptography.Certificates.ChainValidationResult>",
    ignorable};

/* ------------------------------------------------------------------ IVectorView<Certificate> */

typedef struct CERTIFICATES {
    WRT_AGILE Object;
    IUnknown **Items;
    UINT32 Count;
} CERTIFICATES;

typedef struct CERTIFICATE_ITERATOR {
    WRT_AGILE Object;
    CERTIFICATES *View;
    UINT32 Index;
} CERTIFICATE_ITERATOR;

static CERTIFICATES *certificates_of(void *iface)
{
    return (CERTIFICATES *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE certificates_get_at(void *This, UINT32 index, IUnknown **out)
{
    if (!out)
        return E_POINTER;
    CERTIFICATES *v = certificates_of(This);
    *out = index < v->Count ? v->Items[index] : nullptr;
    HttpAddRef(*out);
    return index < v->Count ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE certificates_get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = certificates_of(This)->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE certificates_index_of(void *This, IUnknown *value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    CERTIFICATES *v = certificates_of(This);
    *index = 0;
    *found = FALSE;
    IUnknown *identity = nullptr;
    if (value)
        value->lpVtbl->QueryInterface(value, &IID_IUnknown, (void **)&identity);
    for (UINT32 i = 0; identity && i < v->Count && !*found; i++) {
        IUnknown *other = nullptr;
        v->Items[i]->lpVtbl->QueryInterface(v->Items[i], &IID_IUnknown, (void **)&other);
        if (other == identity) {
            *index = i;
            *found = TRUE;
        }
        HttpRelease(other);
    }
    HttpRelease(identity);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE certificates_get_many(void *This, UINT32 start, UINT32 capacity, IUnknown **items,
                                                       UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    CERTIFICATES *v = certificates_of(This);
    *actual = 0;
    if (start > v->Count)
        return E_BOUNDS_;
    for (UINT32 i = start; i < v->Count && *actual < capacity; i++) {
        HttpAddRef(v->Items[i]);
        items[(*actual)++] = v->Items[i];
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE certificate_iterator_current(void *This, IUnknown **out)
{
    if (!out)
        return E_POINTER;
    CERTIFICATE_ITERATOR *it = (CERTIFICATE_ITERATOR *)((WRT_IFACE *)This)->Owner;
    return certificates_get_at(WrtAgileIface(&it->View->Object), it->Index, out);
}

static HRESULT STDMETHODCALLTYPE certificate_iterator_has(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    CERTIFICATE_ITERATOR *it = (CERTIFICATE_ITERATOR *)((WRT_IFACE *)This)->Owner;
    *out = it->Index < it->View->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE certificate_iterator_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    CERTIFICATE_ITERATOR *it = (CERTIFICATE_ITERATOR *)((WRT_IFACE *)This)->Owner;
    if (it->Index < it->View->Count)
        it->Index++;
    *out = it->Index < it->View->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE certificate_iterator_many(void *This, UINT32 capacity, IUnknown **items,
                                                           UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    CERTIFICATE_ITERATOR *it = (CERTIFICATE_ITERATOR *)((WRT_IFACE *)This)->Owner;
    UINT32 n = 0;
    while (n < capacity && it->Index < it->View->Count) {
        items[n] = it->View->Items[it->Index++];
        HttpAddRef(items[n++]);
    }
    *actual = n;
    return S_OK;
}

static const void *const g_certificate_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, certificate_iterator_current,
                                                          certificate_iterator_has, certificate_iterator_next,
                                                          certificate_iterator_many};

static void certificate_iterator_destroy(WRT_OBJECT *object)
{
    CERTIFICATE_ITERATOR *it = (CERTIFICATE_ITERATOR *)object;
    HttpRelease(WrtAgileIface(&it->View->Object));
    HeapFree(GetProcessHeap(), 0, it);
}

static const WRT_CLASS g_certificate_iterator_class = {
    L"Windows.Foundation.Collections.IIterator`1<Windows.Security.Cryptography.Certificates.Certificate>",
    1,
    {&IID_IIterator_Certificate},
    0,
    certificate_iterator_destroy};

static HRESULT STDMETHODCALLTYPE certificates_first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    CERTIFICATE_ITERATOR *it = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*it));
    if (!it)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_certificate_iterator_vtbl};
    WrtAgileInit(&it->Object, &g_certificate_iterator_class, vtables);
    it->View = certificates_of(This);
    HttpAddRef(This);
    *out = WrtAgileIface(&it->Object);
    return S_OK;
}

static const void *const g_certificates_vtbl[] = {WRT_SLOTS_INSPECTABLE, certificates_get_at, certificates_get_size,
                                                  certificates_index_of, certificates_get_many};
static const void *const g_certificates_iterable_vtbl[] = {WRT_SLOTS_INSPECTABLE, certificates_first};

static void certificates_destroy(WRT_OBJECT *object)
{
    CERTIFICATES *v = (CERTIFICATES *)object;
    for (UINT32 i = 0; i < v->Count; i++)
        HttpRelease(v->Items[i]);
    HeapFree(GetProcessHeap(), 0, v->Items);
    HeapFree(GetProcessHeap(), 0, v);
}

static const WRT_CLASS g_certificates_class = {
    L"Windows.Foundation.Collections.IVectorView`1<Windows.Security.Cryptography.Certificates.Certificate>",
    2,
    {&IID_IVectorView_Certificate, &IID_IIterable_Certificate},
    0,
    certificates_destroy};

HRESULT HttpCertificateViewNew(IUnknown *const *items, UINT32 count, void **out)
{
    *out = nullptr;
    CERTIFICATES *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v)
        return E_OUTOFMEMORY;
    if (count && !(v->Items = HeapAlloc(GetProcessHeap(), 0, count * sizeof(IUnknown *)))) {
        HeapFree(GetProcessHeap(), 0, v);
        return E_OUTOFMEMORY;
    }
    for (UINT32 i = 0; i < count; i++)
        HttpAddRef(v->Items[i] = items[i]);
    v->Count = count;
    const void *vtables[] = {g_certificates_vtbl, g_certificates_iterable_vtbl};
    WrtAgileInit(&v->Object, &g_certificates_class, vtables);
    *out = WrtAgileIface(&v->Object);
    return S_OK;
}
