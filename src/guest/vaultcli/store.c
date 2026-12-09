#include "vaultcli_private.h"

/*
 * PasswordCredentialPropertyStore: a PropertySet of wintypes behind, the store checking what is inserted. only the
 * three properties of the table are taken, each with its type.
 */
typedef struct STORE {
    WRT_AGILE Object;
    IInspectable *Set;
    IInspectable *Map, *Iterable, *Observable;
} STORE;

static const struct {
    const WCHAR *Name;
    INT32 Type;
} g_properties[] = {
    {L"application", 12},
    {L"applicationid", 16},
    {L"hidden", 11},
};

#define PROPERTY_TYPE_EMPTY 0
#define PROPERTY_TYPE_INSPECTABLE 13
#define PROPERTY_TYPE_GUID 16

static const GUID g_ie_app_id = {0x4E3CB6D5, 0x2556, 0x4CD8, {0xA4, 0x8D, 0xC7, 0x55, 0xC7, 0x37, 0xCB, 0xA6}};

static STORE *store_of(void *iface)
{
    return (STORE *)((WRT_IFACE *)iface)->Owner;
}

/* ValidateProperty: the key, then the type of the value, then the application of the browser. */
static HRESULT validate(HSTRING key, IInspectable *value)
{
    IInspectable *pv = nullptr;
    HRESULT query = S_OK;
    if (value) {
        query = value->lpVtbl->QueryInterface(value, &IID_IPropertyValue, (void **)&pv);
        if (query == E_NOINTERFACE)
            query = S_OK;
    }
    ULONG i;
    for (i = 0; i < ARRAYSIZE(g_properties); i++) {
        HSTRING_HEADER header;
        HSTRING name;
        INT32 order = 1;
        WindowsCreateStringReference(g_properties[i].Name, (UINT32)wcslen(g_properties[i].Name), &header, &name);
        WindowsCompareStringOrdinal(name, key, &order);
        if (!order)
            break;
    }
    HRESULT hr = S_OK;
    if (i == ARRAYSIZE(g_properties)) {
        VaultOriginate(E_INVALIDARG, VAULT_PROPERTY_NOT_FOUND);
        hr = E_INVALIDARG;
        goto done;
    }
    if (FAILED(query)) {
        hr = query;
        goto done;
    }
    INT32 type = !value ? PROPERTY_TYPE_EMPTY : PROPERTY_TYPE_INSPECTABLE;
    if (pv) {
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, INT32 *))SLOT(pv, 6))(pv, &type);
        if (FAILED(hr))
            goto done;
    }
    if (type != g_properties[i].Type) {
        VaultOriginate(E_INVALIDARG, VAULT_INVALID_TYPE);
        hr = E_INVALIDARG;
        goto done;
    }
    if (type == PROPERTY_TYPE_GUID) {
        GUID id;
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, GUID *))SLOT(pv, 20))(pv, &id);
        if (FAILED(hr) || !IsEqualGUID(&id, &g_ie_app_id))
            goto done;
        /* an app container without the capability cannot claim the application of the browser. */
        BOOL unprivileged = FALSE;
        DWORD error = VaultPrivilege(TRUE, &unprivileged);
        if (error) {
            hr = HRESULT_FROM_WIN32(error);
        } else if (unprivileged) {
            VaultOriginate(E_INVALIDARG, VAULT_RESTRICTED);
            hr = E_INVALIDARG;
        }
    }
done:
    if (pv)
        pv->lpVtbl->Release(pv);
    return hr;
}

/* ------------------------------------------------------------------ IMap of String and Object */

static HRESULT STDMETHODCALLTYPE map_lookup(void *This, HSTRING key, IInspectable **value)
{
    IInspectable *m = store_of(This)->Map;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, IInspectable **))SLOT(m, 6))(m, key, value);
}

static HRESULT STDMETHODCALLTYPE map_size(void *This, UINT32 *size)
{
    IInspectable *m = store_of(This)->Map;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32 *))SLOT(m, 7))(m, size);
}

static HRESULT STDMETHODCALLTYPE map_has_key(void *This, HSTRING key, BOOLEAN *found)
{
    IInspectable *m = store_of(This)->Map;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, BOOLEAN *))SLOT(m, 8))(m, key, found);
}

static HRESULT STDMETHODCALLTYPE map_get_view(void *This, void **view)
{
    IInspectable *m = store_of(This)->Map;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, void **))SLOT(m, 9))(m, view);
}

static HRESULT STDMETHODCALLTYPE map_insert(void *This, HSTRING key, IInspectable *value, BOOLEAN *replaced)
{
    IInspectable *m = store_of(This)->Map;
    HRESULT hr = validate(key, value);
    if (FAILED(hr))
        return hr;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, IInspectable *, BOOLEAN *))SLOT(m, 10))(m, key, value,
                                                                                                  replaced);
}

static HRESULT STDMETHODCALLTYPE map_remove(void *This, HSTRING key)
{
    IInspectable *m = store_of(This)->Map;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING))SLOT(m, 11))(m, key);
}

static HRESULT STDMETHODCALLTYPE map_clear(void *This)
{
    IInspectable *m = store_of(This)->Map;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *))SLOT(m, 12))(m);
}

static const void *const g_map_vtbl[] = {WRT_SLOTS_INSPECTABLE, map_lookup, map_size,   map_has_key, map_get_view,
                                         map_insert,            map_remove, map_clear};

/* ------------------------------------------------------------------ IIterable, IObservableMap, IPropertySet */

static HRESULT STDMETHODCALLTYPE iterable_first(void *This, void **first)
{
    IInspectable *i = store_of(This)->Iterable;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, void **))SLOT(i, 6))(i, first);
}

static const void *const g_iterable_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterable_first};

static HRESULT STDMETHODCALLTYPE observable_add(void *This, IUnknown *handler, EventRegistrationToken *token)
{
    IInspectable *o = store_of(This)->Observable;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown *, EventRegistrationToken *))SLOT(o, 6))(o, handler, token);
}

static HRESULT STDMETHODCALLTYPE observable_remove(void *This, EventRegistrationToken token)
{
    IInspectable *o = store_of(This)->Observable;
    return ((HRESULT(STDMETHODCALLTYPE *)(void *, EventRegistrationToken))SLOT(o, 7))(o, token);
}

static const void *const g_observable_vtbl[] = {WRT_SLOTS_INSPECTABLE, observable_add, observable_remove};
static const void *const g_set_vtbl[] = {WRT_SLOTS_INSPECTABLE};

static void release(IInspectable *object)
{
    if (object)
        object->lpVtbl->Release(object);
}

static void store_destroy(WRT_OBJECT *object)
{
    STORE *s = (STORE *)object;
    release(s->Map);
    release(s->Iterable);
    release(s->Observable);
    release(s->Set);
    HeapFree(GetProcessHeap(), 0, s);
}

static const WRT_CLASS g_store_class = {L"Windows.Security.Credentials.PasswordCredentialPropertyStore",
                                        5,
                                        {&IID_IMap_String_Object, &IID_IWeakReferenceSource,
                                         &IID_IIterable_Pair_String_Object, &IID_IObservableMap_String_Object,
                                         &IID_IPropertySet},
                                        0,
                                        store_destroy};

static HRESULT create(const WCHAR *class_name, IInspectable **out)
{
    HSTRING_HEADER header;
    HSTRING name;
    HRESULT hr = WindowsCreateStringReference(class_name, (UINT32)wcslen(class_name), &header, &name);
    return SUCCEEDED(hr) ? RoActivateInstance(name, out) : hr;
}

HRESULT StoreNew(IInspectable **out)
{
    *out = nullptr;
    STORE *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s));
    if (!s)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_map_vtbl, &WrtWeakSourceVtbl, g_iterable_vtbl, g_observable_vtbl, g_set_vtbl};
    WrtAgileInit(&s->Object, &g_store_class, vtables);
    IInspectable *created = nullptr;
    HRESULT hr = create(L"Windows.Foundation.Collections.PropertySet", &created);
    if (SUCCEEDED(hr)) {
        hr = created->lpVtbl->QueryInterface(created, &IID_IPropertySet, (void **)&s->Set);
        created->lpVtbl->Release(created);
    }
    if (FAILED(hr))
        VaultOriginate(hr, VAULT_CREATE_SET);
    if (SUCCEEDED(hr))
        hr = s->Set->lpVtbl->QueryInterface(s->Set, &IID_IMap_String_Object, (void **)&s->Map);
    if (SUCCEEDED(hr))
        hr = s->Set->lpVtbl->QueryInterface(s->Set, &IID_IIterable_Pair_String_Object, (void **)&s->Iterable);
    if (SUCCEEDED(hr))
        hr = s->Set->lpVtbl->QueryInterface(s->Set, &IID_IObservableMap_String_Object, (void **)&s->Observable);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&s->Object));
        return hr;
    }
    *out = WrtAgileIface(&s->Object);
    return S_OK;
}

static HRESULT insert(IInspectable *store, const WCHAR *key, IInspectable *value)
{
    HSTRING_HEADER header;
    HSTRING name;
    WindowsCreateStringReference(key, (UINT32)wcslen(key), &header, &name);
    BOOLEAN replaced;
    HRESULT hr = map_insert(store, name, value, &replaced);
    if (FAILED(hr))
        VaultOriginate(hr, VAULT_INSERT_FAILED);
    return hr;
}

/*
 * CreatePropertySet: a store with the name of the application, its id, null unless given, and whether it is hidden,
 * all made by the PropertyValue statics of wintypes.
 */
HRESULT StoreCreateSet(const WCHAR *application, const GUID *application_id, BOOLEAN hidden, IInspectable **out)
{
    *out = nullptr;
    IInspectable *store;
    HRESULT hr = StoreNew(&store);
    if (FAILED(hr))
        return hr;
    IInspectable *values = nullptr;
    HSTRING_HEADER header;
    HSTRING name;
    static const WCHAR property_value[] = L"Windows.Foundation.PropertyValue";
    hr = WindowsCreateStringReference(property_value, ARRAYSIZE(property_value) - 1, &header, &name);
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(name, &IID_IPropertyValueStatics, (void **)&values);
    if (FAILED(hr))
        VaultOriginate(hr, VAULT_CREATE_SET);
    IInspectable *value = nullptr;
    HSTRING_HEADER text_header;
    HSTRING text = nullptr;
    if (SUCCEEDED(hr) && application && *application)
        hr = WindowsCreateStringReference(application, (UINT32)wcslen(application), &text_header, &text);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, IInspectable **))SLOT(values, 18))(values, text, &value);
    if (SUCCEEDED(hr)) {
        hr = insert(store, g_properties[0].Name, value);
        release(value);
        value = nullptr;
    }
    static const GUID null_guid;
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, GUID, IInspectable **))SLOT(values, 20))(
            values, application_id ? *application_id : null_guid, &value);
    if (SUCCEEDED(hr)) {
        hr = insert(store, g_properties[1].Name, value);
        release(value);
        value = nullptr;
    }
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, BOOLEAN, IInspectable **))SLOT(values, 17))(values, hidden, &value);
    if (SUCCEEDED(hr)) {
        hr = insert(store, g_properties[2].Name, value);
        release(value);
    }
    release(values);
    if (FAILED(hr)) {
        release(store);
        return hr;
    }
    *out = store;
    return S_OK;
}

static HRESULT lookup(STORE *s, const WCHAR *key, IInspectable **value)
{
    HSTRING_HEADER header;
    HSTRING name;
    WindowsCreateStringReference(key, (UINT32)wcslen(key), &header, &name);
    *value = nullptr;
    IInspectable *found = nullptr;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, IInspectable **))SLOT(s->Map, 6))(s->Map, name, &found);
    if (FAILED(hr) || !found)
        return hr;
    hr = found->lpVtbl->QueryInterface(found, &IID_IPropertyValue, (void **)value);
    found->lpVtbl->Release(found);
    return hr;
}

/* GetCredentialProperties: the name, the id and the hidden flag of the application, those the store has. */
HRESULT StoreRead(IInspectable *store, HSTRING *application, GUID *application_id, BOOLEAN *hidden)
{
    *application = nullptr;
    memset(application_id, 0, sizeof(*application_id));
    *hidden = FALSE;
    STORE *s = store_of(store);
    IInspectable *value;
    HRESULT hr = lookup(s, g_properties[0].Name, &value);
    if (SUCCEEDED(hr) && value) {
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(value, 19))(value, application);
        release(value);
    }
    if (SUCCEEDED(hr) || hr == E_BOUNDS) {
        hr = lookup(s, g_properties[1].Name, &value);
        if (SUCCEEDED(hr) && value) {
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, GUID *))SLOT(value, 20))(value, application_id);
            release(value);
        }
    }
    if (SUCCEEDED(hr) || hr == E_BOUNDS) {
        hr = lookup(s, g_properties[2].Name, &value);
        if (SUCCEEDED(hr) && value) {
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, BOOLEAN *))SLOT(value, 18))(value, hidden);
            release(value);
        }
    }
    return hr == E_BOUNDS ? S_OK : hr;
}

/* ------------------------------------------------------------------ the factory */

static HRESULT STDMETHODCALLTYPE store_activate(void *This, IInspectable **out)
{
    *out = nullptr;
    return StoreNew(out);
}

static const void *const g_store_factory_vtbl[] = {VAULT_FACTORY_SLOTS, store_activate};

static const WRT_CLASS g_store_factory = {nullptr, 1, {&IID_IActivationFactory}, 0, VaultFactoryDestroy};

HRESULT StoreFactory(IActivationFactory **out)
{
    const void *vtables[] = {g_store_factory_vtbl};
    return VaultFactoryNew(&g_store_factory, vtables, out);
}
