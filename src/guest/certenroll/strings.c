#include "certenroll_private.h"

/* IVector<String>, or the IVectorView<String> of a copy when Fixed, with its IIterable. */
struct STRINGS {
    WRT_AGILE Object;
    SRWLOCK Lock;
    BOOL Fixed;
    HSTRING *Items;
    UINT32 Count, Capacity;
};

static STRINGS *strings_of(void *iface)
{
    return (STRINGS *)((WRT_IFACE *)iface)->Owner;
}

static BOOL grow(STRINGS *s)
{
    if (s->Count < s->Capacity)
        return TRUE;
    UINT32 capacity = s->Capacity ? s->Capacity * 2 : 4;
    HSTRING *grown = s->Items ? HeapReAlloc(GetProcessHeap(), 0, s->Items, capacity * sizeof(HSTRING))
                              : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(HSTRING));
    if (!grown)
        return FALSE;
    s->Items = grown;
    s->Capacity = capacity;
    return TRUE;
}

static HRESULT STDMETHODCALLTYPE get_at(void *This, UINT32 index, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    STRINGS *s = strings_of(This);
    AcquireSRWLockShared(&s->Lock);
    HRESULT hr = index < s->Count ? WindowsDuplicateString(s->Items[index], out) : E_BOUNDS_;
    ReleaseSRWLockShared(&s->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    STRINGS *s = strings_of(This);
    AcquireSRWLockShared(&s->Lock);
    *out = s->Count;
    ReleaseSRWLockShared(&s->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE index_of(void *This, HSTRING value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    STRINGS *s = strings_of(This);
    *index = 0;
    *found = FALSE;
    AcquireSRWLockShared(&s->Lock);
    for (UINT32 i = 0; i < s->Count && !*found; i++) {
        INT32 order = 1;
        if (SUCCEEDED(WindowsCompareStringOrdinal(s->Items[i], value, &order)) && !order) {
            *index = i;
            *found = TRUE;
        }
    }
    ReleaseSRWLockShared(&s->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_many(void *This, UINT32 start, UINT32 capacity, HSTRING *items, UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    STRINGS *s = strings_of(This);
    *actual = 0;
    AcquireSRWLockShared(&s->Lock);
    HRESULT hr = start <= s->Count ? S_OK : E_BOUNDS_;
    for (UINT32 i = start; SUCCEEDED(hr) && i < s->Count && *actual < capacity; i++) {
        hr = WindowsDuplicateString(s->Items[i], &items[*actual]);
        if (SUCCEEDED(hr))
            (*actual)++;
    }
    ReleaseSRWLockShared(&s->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE get_view(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    return CeStringsView(strings_of(This), out);
}

static HRESULT STDMETHODCALLTYPE set_at(void *This, UINT32 index, HSTRING value)
{
    STRINGS *s = strings_of(This);
    HSTRING copy;
    HRESULT hr = WindowsDuplicateString(value, &copy);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&s->Lock);
    hr = index < s->Count ? S_OK : E_BOUNDS_;
    if (SUCCEEDED(hr)) {
        HSTRING old = s->Items[index];
        s->Items[index] = copy;
        copy = old;
    }
    ReleaseSRWLockExclusive(&s->Lock);
    WindowsDeleteString(copy);
    return hr;
}

static HRESULT STDMETHODCALLTYPE insert_at(void *This, UINT32 index, HSTRING value)
{
    STRINGS *s = strings_of(This);
    HSTRING copy;
    HRESULT hr = WindowsDuplicateString(value, &copy);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&s->Lock);
    if (index > s->Count)
        hr = E_BOUNDS_;
    else if (!grow(s))
        hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) {
        memmove(s->Items + index + 1, s->Items + index, (s->Count - index) * sizeof(HSTRING));
        s->Items[index] = copy;
        s->Count++;
        copy = nullptr;
    }
    ReleaseSRWLockExclusive(&s->Lock);
    WindowsDeleteString(copy);
    return hr;
}

static HRESULT STDMETHODCALLTYPE remove_at(void *This, UINT32 index)
{
    STRINGS *s = strings_of(This);
    HSTRING gone = nullptr;
    AcquireSRWLockExclusive(&s->Lock);
    HRESULT hr = index < s->Count ? S_OK : E_BOUNDS_;
    if (SUCCEEDED(hr)) {
        gone = s->Items[index];
        memmove(s->Items + index, s->Items + index + 1, (s->Count - index - 1) * sizeof(HSTRING));
        s->Count--;
    }
    ReleaseSRWLockExclusive(&s->Lock);
    WindowsDeleteString(gone);
    return hr;
}

static HRESULT STDMETHODCALLTYPE append(void *This, HSTRING value)
{
    UINT32 count;
    get_size(This, &count);
    return insert_at(This, count, value);
}

static HRESULT STDMETHODCALLTYPE remove_at_end(void *This)
{
    STRINGS *s = strings_of(This);
    HSTRING gone = nullptr;
    AcquireSRWLockExclusive(&s->Lock);
    HRESULT hr = s->Count ? S_OK : E_BOUNDS_;
    if (SUCCEEDED(hr))
        gone = s->Items[--s->Count];
    ReleaseSRWLockExclusive(&s->Lock);
    WindowsDeleteString(gone);
    return hr;
}

static void clear_items(STRINGS *s)
{
    for (UINT32 i = 0; i < s->Count; i++)
        WindowsDeleteString(s->Items[i]);
    s->Count = 0;
}

static HRESULT STDMETHODCALLTYPE clear(void *This)
{
    STRINGS *s = strings_of(This);
    AcquireSRWLockExclusive(&s->Lock);
    clear_items(s);
    ReleaseSRWLockExclusive(&s->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE replace_all(void *This, UINT32 count, HSTRING *items)
{
    if (count && !items)
        return E_POINTER;
    STRINGS *s = strings_of(This);
    AcquireSRWLockExclusive(&s->Lock);
    clear_items(s);
    HRESULT hr = S_OK;
    for (UINT32 i = 0; i < count && SUCCEEDED(hr); i++) {
        if (!grow(s))
            hr = E_OUTOFMEMORY;
        else if (SUCCEEDED(hr = WindowsDuplicateString(items[i], &s->Items[s->Count])))
            s->Count++;
    }
    ReleaseSRWLockExclusive(&s->Lock);
    return hr;
}

/* ------------------------------------------------------------------ iteration */

typedef struct ITERATOR {
    WRT_AGILE Object;
    STRINGS *View;
    UINT32 Index;
} ITERATOR;

static ITERATOR *iterator_of(void *iface)
{
    return (ITERATOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE iterator_current(void *This, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    *out = nullptr;
    return it->Index < it->View->Count ? WindowsDuplicateString(it->View->Items[it->Index], out) : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE iterator_has(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    *out = it->Index < it->View->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    if (it->Index < it->View->Count)
        it->Index++;
    *out = it->Index < it->View->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_many(void *This, UINT32 capacity, HSTRING *items, UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    UINT32 n = 0;
    HRESULT hr = S_OK;
    while (n < capacity && it->Index < it->View->Count && SUCCEEDED(hr)) {
        hr = WindowsDuplicateString(it->View->Items[it->Index], &items[n]);
        if (SUCCEEDED(hr)) {
            n++;
            it->Index++;
        }
    }
    *actual = n;
    return hr;
}

static const void *const g_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterator_current, iterator_has, iterator_next,
                                              iterator_many};

static void iterator_destroy(WRT_OBJECT *object)
{
    ITERATOR *it = (ITERATOR *)object;
    CeRelease(CeStringsIface(it->View));
    HeapFree(GetProcessHeap(), 0, it);
}

static const WRT_CLASS g_iterator_class = {L"Windows.Foundation.Collections.IIterator`1<String>",
                                           1,
                                           {&IID_IIterator_String},
                                           0,
                                           iterator_destroy};

static HRESULT STDMETHODCALLTYPE first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    ITERATOR *it = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*it));
    if (!it)
        return E_OUTOFMEMORY;
    STRINGS *s = strings_of(This);
    /* a view is fixed and is iterated itself, a vector through a copy. */
    HRESULT hr = s->Fixed ? S_OK : CeStringsView(s, (void **)&it->View);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, it);
        return hr;
    }
    if (s->Fixed) {
        WrtAgileAddRef((WRT_IFACE *)This);
        it->View = s;
    } else {
        it->View = strings_of(it->View);
    }
    const void *vtables[] = {g_iterator_vtbl};
    WrtAgileInit(&it->Object, &g_iterator_class, vtables);
    *out = WrtAgileIface(&it->Object);
    return S_OK;
}

static const void *const g_vector_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_at, get_size, get_view, index_of,
                                            set_at, insert_at, remove_at, append, remove_at_end, clear, get_many,
                                            replace_all};
static const void *const g_view_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_at, get_size, index_of, get_many};
static const void *const g_iterable_vtbl[] = {WRT_SLOTS_INSPECTABLE, first};

static void strings_destroy(WRT_OBJECT *object)
{
    STRINGS *s = (STRINGS *)object;
    clear_items(s);
    HeapFree(GetProcessHeap(), 0, s->Items);
    HeapFree(GetProcessHeap(), 0, s);
}

/* measured on windows 11: both list IWeakReferenceSource between the collection and its iterable. */
static const WRT_CLASS g_vector_class = {L"Windows.Foundation.Collections.IVector`1<String>",
                                         3,
                                         {&IID_IVector_String, &IID_IWeakReferenceSource, &IID_IIterable_String},
                                         0,
                                         strings_destroy};
static const WRT_CLASS g_view_class = {L"Windows.Foundation.Collections.IVectorView`1<String>",
                                       3,
                                       {&IID_IVectorView_String, &IID_IWeakReferenceSource, &IID_IIterable_String},
                                       0,
                                       strings_destroy};

static HRESULT strings_new(BOOL fixed, STRINGS **out)
{
    *out = nullptr;
    STRINGS *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s));
    if (!s)
        return E_OUTOFMEMORY;
    const void *vtables[] = {fixed ? g_view_vtbl : g_vector_vtbl, &WrtWeakSourceVtbl, g_iterable_vtbl};
    WrtAgileInit(&s->Object, fixed ? &g_view_class : &g_vector_class, vtables);
    InitializeSRWLock(&s->Lock);
    s->Fixed = fixed;
    *out = s;
    return S_OK;
}

HRESULT CeStringsNew(STRINGS **out)
{
    return strings_new(FALSE, out);
}

IInspectable *CeStringsIface(STRINGS *s)
{
    return WrtAgileIface(&s->Object);
}

static HRESULT add(STRINGS *s, HSTRING copy)
{
    AcquireSRWLockExclusive(&s->Lock);
    BOOL room = grow(s);
    if (room)
        s->Items[s->Count++] = copy;
    ReleaseSRWLockExclusive(&s->Lock);
    if (!room)
        WindowsDeleteString(copy);
    return room ? S_OK : E_OUTOFMEMORY;
}

HRESULT CeStringsAppend(STRINGS *s, const WCHAR *text)
{
    HSTRING copy;
    HRESULT hr = CeString(text, &copy);
    return SUCCEEDED(hr) ? add(s, copy) : hr;
}

HRESULT CeStringsView(STRINGS *s, void **out)
{
    *out = nullptr;
    STRINGS *view;
    HRESULT hr = strings_new(TRUE, &view);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockShared(&s->Lock);
    for (UINT32 i = 0; i < s->Count && SUCCEEDED(hr); i++) {
        HSTRING copy;
        hr = WindowsDuplicateString(s->Items[i], &copy);
        if (SUCCEEDED(hr))
            hr = add(view, copy);
    }
    ReleaseSRWLockShared(&s->Lock);
    if (FAILED(hr)) {
        CeRelease(CeStringsIface(view));
        return hr;
    }
    *out = CeStringsIface(view);
    return S_OK;
}

HRESULT CeStringsItems(STRINGS *s, WCHAR ***items, UINT32 *count)
{
    *items = nullptr;
    *count = 0;
    AcquireSRWLockShared(&s->Lock);
    UINT32 n = s->Count;
    WCHAR **list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (n ? n : 1) * sizeof(WCHAR *));
    HRESULT hr = list ? S_OK : E_OUTOFMEMORY;
    for (UINT32 i = 0; i < n && SUCCEEDED(hr); i++) {
        UINT32 length = 0;
        const WCHAR *text = WindowsGetStringRawBuffer(s->Items[i], &length);
        list[i] = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
        if (!list[i]) {
            hr = E_OUTOFMEMORY;
            break;
        }
        memcpy(list[i], text, length * sizeof(WCHAR));
        list[i][length] = 0;
    }
    ReleaseSRWLockShared(&s->Lock);
    if (FAILED(hr)) {
        CeStringsFreeItems(list, n);
        return hr;
    }
    *items = list;
    *count = n;
    return S_OK;
}

void CeStringsFreeItems(WCHAR **items, UINT32 count)
{
    if (!items)
        return;
    for (UINT32 i = 0; i < count; i++)
        HeapFree(GetProcessHeap(), 0, items[i]);
    HeapFree(GetProcessHeap(), 0, items);
}

HRESULT CeStringViewNew(const WCHAR *const *items, UINT32 count, void **out)
{
    *out = nullptr;
    STRINGS *view;
    HRESULT hr = strings_new(TRUE, &view);
    for (UINT32 i = 0; i < count && SUCCEEDED(hr); i++)
        hr = CeStringsAppend(view, items[i]);
    if (FAILED(hr)) {
        if (view)
            CeRelease(CeStringsIface(view));
        return hr;
    }
    *out = CeStringsIface(view);
    return S_OK;
}
