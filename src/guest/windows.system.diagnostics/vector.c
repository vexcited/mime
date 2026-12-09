#include "windows_system_diagnostics_private.h"

typedef struct VECTOR {
    WRT_AGILE Object;
    const VECTOR_TYPE *Type;
    SRWLOCK Lock;
    IInspectable **Items;
    UINT32 Count, Capacity;
} VECTOR;

typedef struct ITERATOR {
    WRT_AGILE Object;
    VECTOR *Vector;
    UINT32 Index;
} ITERATOR;

static VECTOR *vector_of(void *iface)
{
    return (VECTOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE vector_get_at(void *This, UINT32 index, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    VECTOR *v = vector_of(This);
    AcquireSRWLockShared(&v->Lock);
    *out = index < v->Count ? v->Items[index] : nullptr;
    if (*out)
        (*out)->lpVtbl->AddRef(*out);
    ReleaseSRWLockShared(&v->Lock);
    return *out ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE vector_get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    VECTOR *v = vector_of(This);
    AcquireSRWLockShared(&v->Lock);
    *out = v->Count;
    ReleaseSRWLockShared(&v->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vector_get_view(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    return WrtAgileQuery(This, vector_of(This)->Type->View, (void **)out);
}

/* the objects are the same when their IUnknown is. */
static BOOL same(IInspectable *a, IInspectable *b)
{
    IUnknown *ua = nullptr, *ub = nullptr;
    if (a)
        a->lpVtbl->QueryInterface(a, &IID_IUnknown, (void **)&ua);
    if (b)
        b->lpVtbl->QueryInterface(b, &IID_IUnknown, (void **)&ub);
    BOOL equal = ua == ub;
    if (ua)
        ua->lpVtbl->Release(ua);
    if (ub)
        ub->lpVtbl->Release(ub);
    return equal;
}

static HRESULT STDMETHODCALLTYPE vector_index_of(void *This, IInspectable *value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    VECTOR *v = vector_of(This);
    *index = 0;
    *found = FALSE;
    AcquireSRWLockShared(&v->Lock);
    for (UINT32 i = 0; i < v->Count && !*found; i++) {
        if (same(v->Items[i], value)) {
            *index = i;
            *found = TRUE;
        }
    }
    ReleaseSRWLockShared(&v->Lock);
    return S_OK;
}

static HRESULT grow(VECTOR *v, UINT32 count)
{
    if (count <= v->Capacity)
        return S_OK;
    UINT32 capacity = v->Capacity ? v->Capacity * 2 : 8;
    while (capacity < count)
        capacity *= 2;
    IInspectable **items = v->Items ? HeapReAlloc(GetProcessHeap(), 0, v->Items, capacity * sizeof(*items))
                                    : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(*items));
    if (!items)
        return E_OUTOFMEMORY;
    v->Items = items;
    v->Capacity = capacity;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vector_set_at(void *This, UINT32 index, IInspectable *value)
{
    VECTOR *v = vector_of(This);
    if (value)
        value->lpVtbl->AddRef(value);
    AcquireSRWLockExclusive(&v->Lock);
    IInspectable *old = nullptr;
    HRESULT hr = index < v->Count ? S_OK : E_BOUNDS_;
    if (SUCCEEDED(hr)) {
        old = v->Items[index];
        v->Items[index] = value;
        value = nullptr;
    }
    ReleaseSRWLockExclusive(&v->Lock);
    if (old)
        old->lpVtbl->Release(old);
    if (value)
        value->lpVtbl->Release(value);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vector_insert_at(void *This, UINT32 index, IInspectable *value)
{
    VECTOR *v = vector_of(This);
    AcquireSRWLockExclusive(&v->Lock);
    HRESULT hr = index <= v->Count ? grow(v, v->Count + 1) : E_BOUNDS_;
    if (SUCCEEDED(hr)) {
        memmove(v->Items + index + 1, v->Items + index, (v->Count - index) * sizeof(*v->Items));
        v->Items[index] = value;
        if (value)
            value->lpVtbl->AddRef(value);
        v->Count++;
    }
    ReleaseSRWLockExclusive(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vector_remove_at(void *This, UINT32 index)
{
    VECTOR *v = vector_of(This);
    AcquireSRWLockExclusive(&v->Lock);
    IInspectable *old = nullptr;
    HRESULT hr = index < v->Count ? S_OK : E_BOUNDS_;
    if (SUCCEEDED(hr)) {
        old = v->Items[index];
        memmove(v->Items + index, v->Items + index + 1, (v->Count - index - 1) * sizeof(*v->Items));
        v->Count--;
    }
    ReleaseSRWLockExclusive(&v->Lock);
    if (old)
        old->lpVtbl->Release(old);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vector_append(void *This, IInspectable *value)
{
    VECTOR *v = vector_of(This);
    AcquireSRWLockShared(&v->Lock);
    UINT32 count = v->Count;
    ReleaseSRWLockShared(&v->Lock);
    return vector_insert_at(This, count, value);
}

static HRESULT STDMETHODCALLTYPE vector_remove_at_end(void *This)
{
    VECTOR *v = vector_of(This);
    AcquireSRWLockShared(&v->Lock);
    UINT32 count = v->Count;
    ReleaseSRWLockShared(&v->Lock);
    return count ? vector_remove_at(This, count - 1) : E_BOUNDS_;
}

static void clear(VECTOR *v)
{
    AcquireSRWLockExclusive(&v->Lock);
    IInspectable **items = v->Items;
    UINT32 count = v->Count;
    v->Items = nullptr;
    v->Count = v->Capacity = 0;
    ReleaseSRWLockExclusive(&v->Lock);
    for (UINT32 i = 0; i < count; i++)
        if (items[i])
            items[i]->lpVtbl->Release(items[i]);
    HeapFree(GetProcessHeap(), 0, items);
}

static HRESULT STDMETHODCALLTYPE vector_clear(void *This)
{
    clear(vector_of(This));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vector_get_many(void *This, UINT32 start, UINT32 capacity, IInspectable **items,
                                                 UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    VECTOR *v = vector_of(This);
    *actual = 0;
    AcquireSRWLockShared(&v->Lock);
    HRESULT hr = start <= v->Count ? S_OK : E_BOUNDS_;
    for (UINT32 i = start; SUCCEEDED(hr) && i < v->Count && *actual < capacity; i++) {
        items[(*actual)++] = v->Items[i];
        if (v->Items[i])
            v->Items[i]->lpVtbl->AddRef(v->Items[i]);
    }
    ReleaseSRWLockShared(&v->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vector_replace_all(void *This, UINT32 count, IInspectable **items)
{
    if (count && !items)
        return E_POINTER;
    VECTOR *v = vector_of(This);
    clear(v);
    for (UINT32 i = 0; i < count; i++) {
        HRESULT hr = vector_insert_at(This, i, items[i]);
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vector_view_index_of(void *This, IInspectable *value, UINT32 *index, BOOLEAN *found)
{
    return vector_index_of(This, value, index, found);
}

/* ------------------------------------------------------------------ iterator */

static ITERATOR *iterator_of(void *iface)
{
    return (ITERATOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE iterator_get_current(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    return vector_get_at(&it->Vector->Object.Base.Ifaces[0], it->Index, out);
}

static HRESULT STDMETHODCALLTYPE iterator_get_has_current(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    UINT32 count = 0;
    vector_get_size(&it->Vector->Object.Base.Ifaces[0], &count);
    *out = it->Index < count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_move_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    UINT32 count = 0;
    vector_get_size(&it->Vector->Object.Base.Ifaces[0], &count);
    if (it->Index < count)
        it->Index++;
    *out = it->Index < count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_get_many(void *This, UINT32 capacity, IInspectable **items, UINT32 *actual)
{
    ITERATOR *it = iterator_of(This);
    HRESULT hr = vector_get_many(&it->Vector->Object.Base.Ifaces[0], it->Index, capacity, items, actual);
    if (SUCCEEDED(hr))
        it->Index += *actual;
    return hr;
}

static const void *const g_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterator_get_current, iterator_get_has_current,
                                              iterator_move_next, iterator_get_many};

static void iterator_destroy(WRT_OBJECT *object)
{
    ITERATOR *it = (ITERATOR *)object;
    WrtAgileRelease(&it->Vector->Object.Base.Ifaces[0]);
    HeapFree(GetProcessHeap(), 0, it);
}

static HRESULT STDMETHODCALLTYPE vector_first(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    ITERATOR *it = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*it));
    if (!it)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_iterator_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&it->Object, &vector_of(This)->Type->Iterator, vtables);
    it->Vector = vector_of(This);
    WrtAgileAddRef(&it->Vector->Object.Base.Ifaces[0]);
    *out = WrtAgileIface(&it->Object);
    return S_OK;
}

static const void *const g_vector_vtbl[] = {WRT_SLOTS_INSPECTABLE, vector_get_at,       vector_get_size,
                                            vector_get_view,       vector_index_of,     vector_set_at,
                                            vector_insert_at,      vector_remove_at,    vector_append,
                                            vector_remove_at_end,  vector_clear,        vector_get_many,
                                            vector_replace_all};
static const void *const g_view_vtbl[] = {WRT_SLOTS_INSPECTABLE, vector_get_at, vector_get_size, vector_view_index_of,
                                          vector_get_many};
static const void *const g_iterable_vtbl[] = {WRT_SLOTS_INSPECTABLE, vector_first};

static void vector_destroy(WRT_OBJECT *object)
{
    VECTOR *v = (VECTOR *)object;
    clear(v);
    HeapFree(GetProcessHeap(), 0, v);
}

const VECTOR_TYPE ProcessVectorType = {
    {L"Windows.Foundation.Collections.IVector`1<Windows.System.Diagnostics.ProcessDiagnosticInfo>",
     4,
     {&IID_IVector_ProcessDiagnosticInfo, &IID_IVectorView_ProcessDiagnosticInfo, &IID_IIterable_ProcessDiagnosticInfo,
      &IID_IWeakReferenceSource},
     1 << 3,
     vector_destroy},
    {L"Windows.Foundation.Collections.IIterator`1<Windows.System.Diagnostics.ProcessDiagnosticInfo>",
     2,
     {&IID_IIterator_ProcessDiagnosticInfo, &IID_IWeakReferenceSource},
     1 << 1,
     iterator_destroy},
    &IID_IVectorView_ProcessDiagnosticInfo,
    &IID_IVectorView_ProcessDiagnosticInfo,
    {0, 1, 2, 3}};

/* the vectors of AppDiagnosticInfo, as an IList, with the weak reference source shown as windows' are. */
const VECTOR_TYPE AppVectorType = {
    {L"Windows.Foundation.Collections.IVector`1<Windows.System.AppDiagnosticInfo>",
     4,
     {&IID_IVector_AppDiagnosticInfo, &IID_IIterable_AppDiagnosticInfo, &IID_IWeakReferenceSource,
      &IID_IVectorView_AppDiagnosticInfo},
     1 << 3,
     vector_destroy},
    {L"Windows.Foundation.Collections.IIterator`1<Windows.System.AppDiagnosticInfo>",
     2,
     {&IID_IIterator_AppDiagnosticInfo, &IID_IWeakReferenceSource},
     1 << 1,
     iterator_destroy},
    &IID_IVectorView_AppDiagnosticInfo,
    &IID_IVector_AppDiagnosticInfo,
    {0, 2, 3, 1}};

HRESULT VectorNew(const VECTOR_TYPE *type, IInspectable **items, UINT32 count, IInspectable **out)
{
    *out = nullptr;
    VECTOR *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v) {
        for (UINT32 i = 0; i < count; i++)
            items[i]->lpVtbl->Release(items[i]);
        HeapFree(GetProcessHeap(), 0, items);
        return E_OUTOFMEMORY;
    }
    /* the vtables in the order of the interfaces of the type: the vector, the view, the iterable, the weak source. */
    const void *kinds[] = {g_vector_vtbl, g_view_vtbl, g_iterable_vtbl, &WrtWeakSourceVtbl};
    const void *vtables[4];
    for (int i = 0; i < 4; i++)
        vtables[i] = kinds[type->Order[i]];
    WrtAgileInit(&v->Object, &type->Vector, vtables);
    v->Type = type;
    InitializeSRWLock(&v->Lock);
    v->Items = items;
    v->Count = v->Capacity = count;
    if (!count) {
        HeapFree(GetProcessHeap(), 0, items);
        v->Items = nullptr;
    }
    HRESULT hr = WrtAgileQuery(&v->Object.Base.Ifaces[0], type->Result, (void **)out);
    WrtAgileRelease(&v->Object.Base.Ifaces[0]);
    return hr;
}
