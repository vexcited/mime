#include "vaultcli_private.h"
#include <mime/win32/winrt_async.h>
#include <mime/win32/winrt_streams.h>

MIME_DEFINE_GUID(IID_IWebAccountProviderFactory, 0x1D767DF1, 0xE1E1, 0x4B9A, 0xA7, 0x74, 0x5C, 0x7C, 0x7E, 0x3B, 0xF3,
                 0x71);
MIME_DEFINE_GUID(IID_IWebAccountProvider, 0x29DCC8C3, 0x7AB9, 0x4A7C, 0xA3, 0x36, 0xB9, 0x42, 0xF9, 0xDB, 0xF7, 0xC7);
MIME_DEFINE_GUID(IID_IWebAccountProvider2, 0x4A01EB05, 0x4E42, 0x41D4, 0xB5, 0x18, 0xE0, 0x08, 0xA5, 0x16, 0x36, 0x14);
MIME_DEFINE_GUID(IID_IWebAccountProvider3, 0xDA1C518B, 0x970D, 0x4D49, 0x82, 0x5C, 0xF2, 0x70, 0x6F, 0x8C, 0xA7, 0xFE);
MIME_DEFINE_GUID(IID_IWebAccountProvider4, 0x718FD8DB, 0xE796, 0x4210, 0xB7, 0x4E, 0x84, 0xD2, 0x98, 0x94, 0xB0, 0x80);
MIME_DEFINE_GUID(IID_IWebAccountFactory, 0xAC9AFB39, 0x1DE9, 0x4E92, 0xB7, 0x8F, 0x05, 0x81, 0xA8, 0x7F, 0x6E, 0x5C);
MIME_DEFINE_GUID(IID_IWebAccount, 0x69473EB2, 0x8031, 0x49BE, 0x80, 0xBB, 0x96, 0xCB, 0x46, 0xD9, 0x9A, 0xBA);
MIME_DEFINE_GUID(IID_IWebAccount2, 0x7B56D6F8, 0x990B, 0x4EB5, 0x94, 0xA7, 0x56, 0x21, 0xF3, 0xA8, 0xB8, 0x24);
MIME_DEFINE_GUID(IID_IMap_String_String, 0xF6D1F700, 0x49C2, 0x52AE, 0x81, 0x54, 0x82, 0x6F, 0x99, 0x08, 0x77, 0x3C);

/* CWebAccountProvider::RuntimeClassInitialize keeps 256 characters of the id and of the name at most. */
#define NAME_LIMIT 256

static const WRT_ASYNC_TYPE g_picture_op = {
    L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Streams.IRandomAccessStream>",
    &IID_IAsyncOperationRandomAccessStream, WRT_RESULT_OBJECT, FALSE};
static const WRT_ASYNC_TYPE g_action = {L"Windows.Foundation.IAsyncAction", &IID_IAsyncAction, WRT_RESULT_NONE, FALSE};

typedef struct PROVIDER {
    WRT_AGILE Object;
    HSTRING Id, DisplayName;
    IInspectable *IconUri;
} PROVIDER;

typedef struct ACCOUNT {
    WRT_AGILE Object;
    IInspectable *Provider;
    HSTRING UserName;
    INT32 State;
    IInspectable *Properties;
} ACCOUNT;

static void release(void *object)
{
    if (object)
        ((IUnknown *)object)->lpVtbl->Release(object);
}

static HRESULT truncated(HSTRING text, HSTRING *out)
{
    UINT32 length = 0;
    const WCHAR *raw = WindowsGetStringRawBuffer(text, &length);
    return WindowsCreateString(raw, length < NAME_LIMIT ? length : NAME_LIMIT, out);
}

/* ------------------------------------------------------------------ WebAccountProvider */

static PROVIDER *provider_of(void *iface)
{
    return (PROVIDER *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE provider_id(void *This, HSTRING *out)
{
    return WindowsDuplicateString(provider_of(This)->Id, out);
}

static HRESULT STDMETHODCALLTYPE provider_name(void *This, HSTRING *out)
{
    return WindowsDuplicateString(provider_of(This)->DisplayName, out);
}

static HRESULT STDMETHODCALLTYPE provider_icon(void *This, IInspectable **out)
{
    IInspectable *icon = provider_of(This)->IconUri;
    if (icon)
        icon->lpVtbl->AddRef(icon);
    *out = icon;
    return S_OK;
}

/* a provider made by a program has no purpose nor authority, which only the account broker gives its providers. */
static HRESULT STDMETHODCALLTYPE provider_purpose(void *This, HSTRING *out)
{
    *out = nullptr;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE provider_authority(void *This, HSTRING *out)
{
    *out = nullptr;
    return S_OK;
}

/* the user of the provider is the one of its user context, which a provider made by a program does not have. */
static HRESULT STDMETHODCALLTYPE provider_user(void *This, IInspectable **out)
{
    *out = nullptr;
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

static HRESULT STDMETHODCALLTYPE provider_is_system(void *This, BOOLEAN *out)
{
    if (!out)
        return E_INVALIDARG;
    *out = FALSE;
    return S_OK;
}

static const void *const g_provider_vtbl[] = {WRT_SLOTS_INSPECTABLE, provider_id, provider_name, provider_icon};
static const void *const g_provider2_vtbl[] = {WRT_SLOTS_INSPECTABLE, provider_purpose, provider_authority};
static const void *const g_provider3_vtbl[] = {WRT_SLOTS_INSPECTABLE, provider_user};
static const void *const g_provider4_vtbl[] = {WRT_SLOTS_INSPECTABLE, provider_is_system};

static void provider_destroy(WRT_OBJECT *object)
{
    PROVIDER *p = (PROVIDER *)object;
    WindowsDeleteString(p->Id);
    WindowsDeleteString(p->DisplayName);
    release(p->IconUri);
    HeapFree(GetProcessHeap(), 0, p);
}

static const WRT_CLASS g_provider_class = {L"Windows.Security.Credentials.WebAccountProvider",
                                           5,
                                           {&IID_IWebAccountProvider, &IID_IWeakReferenceSource,
                                            &IID_IWebAccountProvider2, &IID_IWebAccountProvider3,
                                            &IID_IWebAccountProvider4},
                                           0,
                                           provider_destroy};

static HRESULT STDMETHODCALLTYPE provider_create(void *This, HSTRING id, HSTRING name, IInspectable *icon, void **out)
{
    *out = nullptr;
    if (!id || !name)
        return E_POINTER;
    PROVIDER *p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*p));
    if (!p)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_provider_vtbl, &WrtWeakSourceVtbl, g_provider2_vtbl, g_provider3_vtbl,
                             g_provider4_vtbl};
    WrtAgileInit(&p->Object, &g_provider_class, vtables);
    HRESULT hr = truncated(id, &p->Id);
    if (SUCCEEDED(hr))
        hr = truncated(name, &p->DisplayName);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&p->Object));
        return hr;
    }
    if (icon) {
        icon->lpVtbl->AddRef(icon);
        p->IconUri = icon;
    }
    *out = WrtAgileIface(&p->Object);
    return S_OK;
}

/* unlike those of PasswordVault, the factories of the web accounts are agile. */
static HRESULT STDMETHODCALLTYPE factory_query(void *This, REFIID riid, void **object)
{
    return WrtQuery(This, riid, object);
}

#define AGILE_FACTORY_SLOTS                                                                                            \
    (const void *)factory_query, (const void *)VaultFactoryAddRef, (const void *)VaultFactoryRelease,                  \
        (const void *)WrtSlotGetIids, (const void *)WrtSlotGetRuntimeClassName, (const void *)WrtSlotGetTrustLevel

static HRESULT STDMETHODCALLTYPE not_activatable(void *This, IInspectable **out)
{
    *out = nullptr;
    return E_NOTIMPL;
}

static const void *const g_provider_activate_vtbl[] = {AGILE_FACTORY_SLOTS, not_activatable};
static const void *const g_provider_factory_vtbl[] = {AGILE_FACTORY_SLOTS, provider_create};

static const WRT_CLASS g_provider_factory_class = {
    nullptr, 2, {&IID_IActivationFactory, &IID_IWebAccountProviderFactory}, 0, VaultFactoryDestroy};

HRESULT WebAccountProviderFactory(IActivationFactory **out)
{
    const void *vtables[] = {g_provider_activate_vtbl, g_provider_factory_vtbl};
    return VaultFactoryNew(&g_provider_factory_class, vtables, out);
}

/* ------------------------------------------------------------------ WebAccount */

static ACCOUNT *account_of(void *iface)
{
    return (ACCOUNT *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE account_provider(void *This, IInspectable **out)
{
    IInspectable *p = account_of(This)->Provider;
    p->lpVtbl->AddRef(p);
    *out = p;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE account_user(void *This, HSTRING *out)
{
    return WindowsDuplicateString(account_of(This)->UserName, out);
}

static HRESULT STDMETHODCALLTYPE account_state(void *This, INT32 *out)
{
    *out = account_of(This)->State;
    return S_OK;
}

/* the id of an account is the one of the account broker, none for an account made by a program. */
static HRESULT STDMETHODCALLTYPE account_id(void *This, HSTRING *out)
{
    *out = nullptr;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE account_properties(void *This, IInspectable **out)
{
    IInspectable *p = account_of(This)->Properties;
    if (p)
        p->lpVtbl->AddRef(p);
    *out = p;
    return S_OK;
}

/* CGetPictureOperation asks the broker for the picture of the account, which refuses one it does not know. */
static HRESULT STDMETHODCALLTYPE account_picture(void *This, INT32 size, void **out)
{
    if (!out)
        return E_INVALIDARG;
    return WrtAsyncCompleted(&g_picture_op, E_INVALIDARG, 0, nullptr, out);
}

/* signing out goes through the broker, which finds no such account. */
static HRESULT STDMETHODCALLTYPE account_sign_out(void *This, void **out)
{
    if (!out)
        return E_INVALIDARG;
    return WrtAsyncCompleted(&g_action, HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), 0, nullptr, out);
}

static HRESULT STDMETHODCALLTYPE account_sign_out_client(void *This, HSTRING client, void **out)
{
    return account_sign_out(This, out);
}

static const void *const g_account_vtbl[] = {WRT_SLOTS_INSPECTABLE, account_provider, account_user, account_state};
static const void *const g_account2_vtbl[] = {WRT_SLOTS_INSPECTABLE, account_id,       account_properties,
                                              account_picture,       account_sign_out, account_sign_out_client};

static void account_destroy(WRT_OBJECT *object)
{
    ACCOUNT *a = (ACCOUNT *)object;
    release(a->Provider);
    WindowsDeleteString(a->UserName);
    release(a->Properties);
    HeapFree(GetProcessHeap(), 0, a);
}

static const WRT_CLASS g_account_class = {L"Windows.Security.Credentials.WebAccount",
                                          3,
                                          {&IID_IWebAccount, &IID_IWeakReferenceSource, &IID_IWebAccount2},
                                          0,
                                          account_destroy};

/* the properties of a new account, the view of an empty string map. */
static HRESULT empty_properties(IInspectable **out)
{
    *out = nullptr;
    static const WCHAR class_name[] = L"Windows.Foundation.Collections.StringMap";
    HSTRING_HEADER header;
    HSTRING name;
    IInspectable *created = nullptr, *map = nullptr;
    HRESULT hr = WindowsCreateStringReference(class_name, ARRAYSIZE(class_name) - 1, &header, &name);
    if (SUCCEEDED(hr))
        hr = RoActivateInstance(name, &created);
    if (SUCCEEDED(hr))
        hr = created->lpVtbl->QueryInterface(created, &IID_IMap_String_String, (void **)&map);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IInspectable **))SLOT(map, 9))(map, out);
    release(map);
    release(created);
    return hr;
}

static HRESULT STDMETHODCALLTYPE account_create(void *This, IInspectable *provider, HSTRING user, INT32 state,
                                                void **out)
{
    *out = nullptr;
    if (!provider)
        return E_POINTER;
    ACCOUNT *a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*a));
    if (!a)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_account_vtbl, &WrtWeakSourceVtbl, g_account2_vtbl};
    WrtAgileInit(&a->Object, &g_account_class, vtables);
    provider->lpVtbl->AddRef(provider);
    a->Provider = provider;
    a->State = state;
    HRESULT hr = WindowsDuplicateString(user, &a->UserName);
    if (SUCCEEDED(hr))
        hr = empty_properties(&a->Properties);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&a->Object));
        return hr;
    }
    *out = WrtAgileIface(&a->Object);
    return S_OK;
}

static const void *const g_account_activate_vtbl[] = {AGILE_FACTORY_SLOTS, not_activatable};
static const void *const g_account_factory_vtbl[] = {AGILE_FACTORY_SLOTS, account_create};

static const WRT_CLASS g_account_factory_class = {nullptr, 2, {&IID_IActivationFactory, &IID_IWebAccountFactory}, 0,
                                                  VaultFactoryDestroy};

HRESULT WebAccountFactory(IActivationFactory **out)
{
    const void *vtables[] = {g_account_activate_vtbl, g_account_factory_vtbl};
    return VaultFactoryNew(&g_account_factory_class, vtables, out);
}
