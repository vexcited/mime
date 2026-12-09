#include "vaultcli_private.h"

MIME_DEFINE_GUID(IID_IPasswordVault, 0x61FD2C0B, 0xC8D4, 0x48C1, 0xA5, 0x4F, 0xBC, 0x5A, 0x64, 0x20, 0x5A, 0xF2);
MIME_DEFINE_GUID(IID_IVectorView_PasswordCredential, 0x4E6185AD, 0xA6DF, 0x5428, 0xAF, 0xF5, 0x17, 0xE4, 0x5F, 0x3F,
                 0x47, 0x6F);
MIME_DEFINE_GUID(IID_IIterable_PasswordCredential, 0x0D224A66, 0xBAD5, 0x5AD5, 0x9A, 0xDE, 0x1E, 0x9F, 0x5A, 0x60, 0xFE,
                 0x73);
MIME_DEFINE_GUID(IID_IIterator_PasswordCredential, 0xB01093D8, 0x4F52, 0x50F0, 0x9A, 0xA4, 0xE2, 0x26, 0x39, 0x11, 0x11,
                 0x62);

/* the application of the browser, whose credentials windows' library announces as it adds them. */
static const GUID g_ie_app_id = {0x4E3CB6D5, 0x2556, 0x4CD8, {0xA4, 0x8D, 0xC7, 0x55, 0xC7, 0x37, 0xCB, 0xA6}};

#define ADD_ANNOUNCE 0x4000
#define LIMIT_REACHED 1381

static void release(void *object)
{
    if (object)
        ((IUnknown *)object)->lpVtbl->Release(object);
}

static HRESULT invalid(UINT message)
{
    VaultOriginate(E_INVALIDARG, message);
    return E_INVALIDARG;
}

static HRESULT failed(DWORD error, UINT message)
{
    HRESULT hr = VaultHresult(error);
    VaultOriginate(hr, message);
    return hr;
}

/* ------------------------------------------------------------------ the view of credentials */

typedef struct VIEW {
    WRT_AGILE Object;
    UINT32 Count;
    IInspectable **Items;
} VIEW;

typedef struct ITERATOR {
    WRT_AGILE Object;
    VIEW *View;
    UINT32 At;
} ITERATOR;

static VIEW *view_of(void *iface)
{
    return (VIEW *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE view_get_at(void *This, UINT32 index, void **out)
{
    VIEW *v = view_of(This);
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (index >= v->Count)
        return E_BOUNDS;
    *out = v->Items[index];
    v->Items[index]->lpVtbl->AddRef(v->Items[index]);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = view_of(This)->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_index_of(void *This, void *value, UINT32 *index, BOOLEAN *found)
{
    VIEW *v = view_of(This);
    if (!index || !found)
        return E_POINTER;
    *index = 0;
    *found = FALSE;
    for (UINT32 i = 0; i < v->Count; i++)
        if ((void *)v->Items[i] == value) {
            *index = i;
            *found = TRUE;
            break;
        }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_get_many(void *This, UINT32 start, UINT32 capacity, void **items, UINT32 *actual)
{
    VIEW *v = view_of(This);
    if (!actual || (capacity && !items))
        return E_POINTER;
    *actual = 0;
    if (start > v->Count)
        return E_BOUNDS;
    for (UINT32 i = start; i < v->Count && *actual < capacity; i++) {
        items[(*actual)++] = v->Items[i];
        v->Items[i]->lpVtbl->AddRef(v->Items[i]);
    }
    return S_OK;
}

static ITERATOR *iterator_of(void *iface)
{
    return (ITERATOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE iterator_current(void *This, void **out)
{
    ITERATOR *it = iterator_of(This);
    return view_get_at(WrtAgileIface(&it->View->Object), it->At, out);
}

static HRESULT STDMETHODCALLTYPE iterator_has(void *This, BOOLEAN *out)
{
    ITERATOR *it = iterator_of(This);
    if (!out)
        return E_POINTER;
    *out = it->At < it->View->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_next(void *This, BOOLEAN *out)
{
    ITERATOR *it = iterator_of(This);
    if (!out)
        return E_POINTER;
    if (it->At < it->View->Count)
        it->At++;
    *out = it->At < it->View->Count;
    return it->At <= it->View->Count ? S_OK : E_BOUNDS;
}

static HRESULT STDMETHODCALLTYPE iterator_many(void *This, UINT32 capacity, void **items, UINT32 *actual)
{
    ITERATOR *it = iterator_of(This);
    HRESULT hr = view_get_many(WrtAgileIface(&it->View->Object), it->At, capacity, items, actual);
    if (SUCCEEDED(hr))
        it->At += *actual;
    return hr;
}

static const void *const g_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterator_current, iterator_has, iterator_next,
                                              iterator_many};

static void iterator_destroy(WRT_OBJECT *object)
{
    ITERATOR *it = (ITERATOR *)object;
    WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&it->View->Object));
    HeapFree(GetProcessHeap(), 0, it);
}

static const WRT_CLASS g_iterator_class = {
    L"Windows.Foundation.Collections.IIterator`1<Windows.Security.Credentials.PasswordCredential>",
    1,
    {&IID_IIterator_PasswordCredential},
    0,
    iterator_destroy};

static HRESULT STDMETHODCALLTYPE view_first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    ITERATOR *it = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*it));
    if (!it)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_iterator_vtbl};
    WrtAgileInit(&it->Object, &g_iterator_class, vtables);
    it->View = view_of(This);
    WrtAgileAddRef((WRT_IFACE *)WrtAgileIface(&it->View->Object));
    *out = WrtAgileIface(&it->Object);
    return S_OK;
}

static const void *const g_view_vtbl[] = {WRT_SLOTS_INSPECTABLE, view_get_at, view_get_size, view_index_of,
                                          view_get_many};
static const void *const g_iterable_vtbl[] = {WRT_SLOTS_INSPECTABLE, view_first};

static void view_destroy(WRT_OBJECT *object)
{
    VIEW *v = (VIEW *)object;
    for (UINT32 i = 0; i < v->Count; i++)
        release(v->Items[i]);
    HeapFree(GetProcessHeap(), 0, v->Items);
    HeapFree(GetProcessHeap(), 0, v);
}

static const WRT_CLASS g_view_class = {
    L"Windows.Foundation.Collections.IVectorView`1<Windows.Security.Credentials.PasswordCredential>",
    3,
    {&IID_IVectorView_PasswordCredential, &IID_IWeakReferenceSource, &IID_IIterable_PasswordCredential},
    0,
    view_destroy};

/* the credentials of the items, in their order, as the view the methods give. */
static HRESULT view_new(const VLT_ITEM *items, DWORD count, void **out)
{
    *out = nullptr;
    VIEW *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    IInspectable **list = v && count ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(*list)) : nullptr;
    if (!v || (count && !list)) {
        HeapFree(GetProcessHeap(), 0, v);
        return E_OUTOFMEMORY;
    }
    const void *vtables[] = {g_view_vtbl, &WrtWeakSourceVtbl, g_iterable_vtbl};
    WrtAgileInit(&v->Object, &g_view_class, vtables);
    v->Items = list;
    HRESULT hr = S_OK;
    for (DWORD i = 0; i < count && SUCCEEDED(hr); i++) {
        hr = CredentialFromItem(&items[i], (void **)&list[i]);
        if (SUCCEEDED(hr))
            v->Count++;
    }
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&v->Object));
        return hr;
    }
    *out = WrtAgileIface(&v->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ PasswordVault */

static HRESULT open_vault(HANDLE *vault)
{
    *vault = nullptr;
    DWORD error = VaultOpenVault(&VaultDefaultVault, 0, vault);
    return error ? failed(error, VAULT_OPEN_FAILED) : S_OK;
}

static VLT_ELEMENT string_element(int id, HSTRING text)
{
    VLT_ELEMENT e = {id, {VLT_STRING}};
    e.Value.String = (WCHAR *)WindowsGetStringRawBuffer(text, nullptr);
    return e;
}

/* CPasswordVault::Add: a web password item with the application of the credential, kept again when it exists. */
static HRESULT STDMETHODCALLTYPE vault_add(void *This, void *credential)
{
    if (!credential)
        return invalid(VAULT_INVALID_CREDENTIAL);
    HSTRING resource, user, password, application = nullptr;
    IInspectable *store;
    HRESULT hr = CredentialFields(credential, &resource, &user, &password, &store);
    if (FAILED(hr))
        return invalid(VAULT_INVALID_CREDENTIAL);
    GUID application_id = {};
    BOOLEAN hidden = FALSE;
    if (!resource)
        hr = invalid(VAULT_INVALID_RESOURCE);
    else if (!user)
        hr = invalid(VAULT_INVALID_USERNAME);
    else if (!password)
        hr = invalid(VAULT_INVALID_PASSWORD);
    else if (store)
        hr = StoreRead(store, &application, &application_id, &hidden);
    HANDLE vault = nullptr;
    if (SUCCEEDED(hr))
        hr = open_vault(&vault);
    if (SUCCEEDED(hr)) {
        static const GUID none;
        VLT_ELEMENT res = string_element(1, resource), id = string_element(2, user), auth = string_element(3, password),
                    app = {100, {VLT_BYTES}};
        app.Value.Bytes.Size = sizeof(GUID);
        app.Value.Bytes.Data = (BYTE *)&application_id;
        BOOL with_app = !IsEqualGUID(&application_id, &none);
        const WCHAR *name = application ? WindowsGetStringRawBuffer(application, nullptr) : nullptr;
        VLT_ITEM item = {};
        item.SchemaId = VaultWebPasswordSchema;
        item.Name = name && *name ? (WCHAR *)name : nullptr;
        item.Resource = &res;
        item.Identity = &id;
        item.Authenticator = &auth;
        item.Flags = hidden ? VLT_HIDDEN : 0;
        item.Count = with_app ? 1 : 0;
        item.Properties = with_app ? &app : nullptr;
        DWORD flags = IsEqualGUID(&application_id, &g_ie_app_id) ? ADD_ANNOUNCE : 0;
        DWORD error = VaultAddItem(vault, &item, nullptr, nullptr, flags);
        if (error)
            hr = failed(error, error == LIMIT_REACHED ? VAULT_LIMIT : VAULT_ADD_FAILED);
        VaultCloseVault(&vault);
    }
    WindowsDeleteString(resource);
    WindowsDeleteString(user);
    WindowsDeleteString(password);
    WindowsDeleteString(application);
    release(store);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vault_remove(void *This, void *credential)
{
    if (!credential)
        return invalid(VAULT_INVALID_CREDENTIAL);
    HSTRING resource, user, password;
    IInspectable *store;
    HRESULT hr = CredentialFields(credential, &resource, &user, &password, &store);
    if (FAILED(hr))
        return invalid(VAULT_INVALID_CREDENTIAL);
    if (!resource)
        hr = invalid(VAULT_INVALID_RESOURCE);
    else if (!user)
        hr = invalid(VAULT_INVALID_USERNAME);
    HANDLE vault = nullptr;
    if (SUCCEEDED(hr))
        hr = open_vault(&vault);
    if (SUCCEEDED(hr)) {
        VLT_ELEMENT res = string_element(1, resource), id = string_element(2, user);
        DWORD error = VaultRemoveItem(vault, &VaultWebPasswordSchema, &res, &id, nullptr, 0);
        if (error)
            hr = failed(error, VAULT_REMOVE_FAILED);
        VaultCloseVault(&vault);
    }
    WindowsDeleteString(resource);
    WindowsDeleteString(user);
    WindowsDeleteString(password);
    release(store);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vault_retrieve(void *This, HSTRING resource, HSTRING user, void **out)
{
    if (!out)
        return invalid(VAULT_INVALID_CREDENTIAL);
    *out = nullptr;
    if (!resource)
        return invalid(VAULT_INVALID_RESOURCE);
    if (!user)
        return invalid(VAULT_INVALID_USERNAME);
    HANDLE vault;
    HRESULT hr = open_vault(&vault);
    if (FAILED(hr))
        return hr;
    VLT_ELEMENT res = string_element(1, resource), id = string_element(2, user);
    VLT_ITEM *item = nullptr;
    DWORD error = VaultGetItem(vault, &VaultWebPasswordSchema, &res, &id, nullptr, nullptr, 0, &item);
    VaultCloseVault(&vault);
    if (error) {
        VaultFree(item);
        return failed(error, VAULT_GET_FAILED);
    }
    hr = CredentialFromItem(item, out);
    VaultFree(item);
    return hr;
}

/* FindInVault: the items of the web password schema whose resource or user is the one asked. */
static HRESULT find(HSTRING text, int element, void **out)
{
    if (!out)
        return invalid(VAULT_INVALID_CREDENTIAL);
    *out = nullptr;
    if (!text)
        return invalid(VAULT_INVALID_SEARCH);
    HANDLE vault;
    HRESULT hr = open_vault(&vault);
    if (FAILED(hr))
        return hr;
    VLT_ELEMENT wanted = string_element(element, text);
    DWORD count = 0;
    VLT_ITEM *items = nullptr;
    DWORD error = VaultFindItems(vault, &VaultWebPasswordSchema, &wanted, nullptr, 0, &count, &items);
    VaultCloseVault(&vault);
    if (error) {
        VaultFree(items);
        return failed(error, VAULT_FIND_FAILED);
    }
    hr = view_new(items, count, out);
    VaultFree(items);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vault_find_by_resource(void *This, HSTRING resource, void **out)
{
    return find(resource, 1, out);
}

static HRESULT STDMETHODCALLTYPE vault_find_by_user(void *This, HSTRING user, void **out)
{
    return find(user, 2, out);
}

/* the items of the caller's own package. */
static HRESULT STDMETHODCALLTYPE vault_retrieve_all(void *This, void **out)
{
    if (!out)
        return invalid(VAULT_INVALID_CREDENTIAL);
    *out = nullptr;
    HANDLE vault;
    HRESULT hr = open_vault(&vault);
    if (FAILED(hr))
        return hr;
    DWORD count = 0;
    VLT_ITEM *items = nullptr;
    DWORD error = VaultEnumerateItems(vault, 0, &count, &items);
    VaultCloseVault(&vault);
    if (error) {
        VaultFree(items);
        return failed(error, VAULT_ENUMERATE_FAILED);
    }
    hr = view_new(items, count, out);
    VaultFree(items);
    return hr;
}

static const void *const g_vault_vtbl[] = {WRT_SLOTS_INSPECTABLE, vault_add,          vault_remove,
                                           vault_retrieve,        vault_find_by_resource, vault_find_by_user,
                                           vault_retrieve_all};

static void vault_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_vault_class = {L"Windows.Security.Credentials.PasswordVault",
                                        3,
                                        {&IID_IPasswordVault, &IID_IWeakReferenceSource, &IID_IInspectable},
                                        0,
                                        vault_destroy};

static HRESULT STDMETHODCALLTYPE factory_activate(void *This, IInspectable **out)
{
    if (!out)
        return invalid(VAULT_INVALID_ARGUMENT);
    *out = nullptr;
    WRT_AGILE *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v) {
        RoOriginateError(E_OUTOFMEMORY, nullptr);
        return E_OUTOFMEMORY;
    }
    const void *vtables[] = {g_vault_vtbl, &WrtWeakSourceVtbl, g_vault_vtbl};
    WrtAgileInit(v, &g_vault_class, vtables);
    *out = WrtAgileIface(v);
    return S_OK;
}

static const void *const g_factory_vtbl[] = {VAULT_FACTORY_SLOTS, factory_activate};

static const WRT_CLASS g_factory_class = {nullptr, 1, {&IID_IActivationFactory}, 0, VaultFactoryDestroy};

HRESULT PasswordVaultFactory(IActivationFactory **out)
{
    const void *vtables[] = {g_factory_vtbl};
    return VaultFactoryNew(&g_factory_class, vtables, out);
}
