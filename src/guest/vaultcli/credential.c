#include "vaultcli_private.h"

typedef struct CREDENTIAL {
    WRT_AGILE Object;
    SRWLOCK Lock;
    HSTRING Resource, UserName, Password;
    BOOL PasswordLoaded;
    IInspectable *Properties;
} CREDENTIAL;

static CREDENTIAL *credential_of(void *iface)
{
    return (CREDENTIAL *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT get_string(CREDENTIAL *c, HSTRING *field, HSTRING *out, UINT message)
{
    if (!out) {
        VaultOriginate(E_INVALIDARG, message);
        return E_INVALIDARG;
    }
    AcquireSRWLockShared(&c->Lock);
    HRESULT hr = WindowsDuplicateString(*field, out);
    ReleaseSRWLockShared(&c->Lock);
    if (FAILED(hr))
        RoOriginateError(hr, nullptr);
    return hr;
}

/* an empty string is refused, as the null string it is. */
static HRESULT put_string(CREDENTIAL *c, HSTRING *field, HSTRING value, UINT message)
{
    if (!value) {
        VaultOriginate(E_INVALIDARG, message);
        return E_INVALIDARG;
    }
    HSTRING copy;
    HRESULT hr = WindowsDuplicateString(value, &copy);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&c->Lock);
    HSTRING old = *field;
    *field = copy;
    ReleaseSRWLockExclusive(&c->Lock);
    WindowsDeleteString(old);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_resource(void *This, HSTRING *out)
{
    return get_string(credential_of(This), &credential_of(This)->Resource, out, VAULT_INVALID_RESOURCE);
}

static HRESULT STDMETHODCALLTYPE put_resource(void *This, HSTRING value)
{
    return put_string(credential_of(This), &credential_of(This)->Resource, value, VAULT_INVALID_RESOURCE);
}

static HRESULT STDMETHODCALLTYPE get_user_name(void *This, HSTRING *out)
{
    return get_string(credential_of(This), &credential_of(This)->UserName, out, VAULT_INVALID_USERNAME);
}

static HRESULT STDMETHODCALLTYPE put_user_name(void *This, HSTRING value)
{
    return put_string(credential_of(This), &credential_of(This)->UserName, value, VAULT_INVALID_USERNAME);
}

/* a credential whose password is neither given nor retrieved answers the null string. */
static HRESULT STDMETHODCALLTYPE get_password(void *This, HSTRING *out)
{
    CREDENTIAL *c = credential_of(This);
    if (!out) {
        VaultOriginate(E_INVALIDARG, VAULT_INVALID_PASSWORD);
        return E_INVALIDARG;
    }
    *out = nullptr;
    AcquireSRWLockShared(&c->Lock);
    HRESULT hr = c->PasswordLoaded ? WindowsDuplicateString(c->Password, out) : S_OK;
    ReleaseSRWLockShared(&c->Lock);
    if (FAILED(hr))
        RoOriginateError(hr, nullptr);
    return hr;
}

static HRESULT STDMETHODCALLTYPE put_password(void *This, HSTRING value)
{
    CREDENTIAL *c = credential_of(This);
    if (!value) {
        VaultOriginate(E_INVALIDARG, VAULT_INVALID_PASSWORD);
        return E_INVALIDARG;
    }
    HSTRING copy;
    HRESULT hr = WindowsDuplicateString(value, &copy);
    if (FAILED(hr)) {
        VaultOriginate(hr, VAULT_CREATE_PASSWORD);
        return hr;
    }
    AcquireSRWLockExclusive(&c->Lock);
    HSTRING old = c->Password;
    c->Password = copy;
    c->PasswordLoaded = TRUE;
    ReleaseSRWLockExclusive(&c->Lock);
    WindowsDeleteString(old);
    return S_OK;
}

HRESULT VaultHresult(DWORD error)
{
    return (HRESULT)error <= 0 ? (HRESULT)error : (HRESULT)((error & 0xFFFF) | 0x80070000);
}

const GUID VaultDefaultVault = {0x4BF4C442, 0x9B8A, 0x41A0, {0xB3, 0x80, 0xDD, 0x4A, 0x70, 0x4D, 0xDB, 0x28}};
const GUID VaultWebPasswordSchema = {0x3CCD5499, 0x87A8, 0x4B10, {0xA2, 0x15, 0x60, 0x88, 0x88, 0xDD, 0x3B, 0x55}};

/* the password of a named credential comes from its web password item of the default vault. */
static HRESULT STDMETHODCALLTYPE retrieve_password(void *This)
{
    CREDENTIAL *c = credential_of(This);
    AcquireSRWLockShared(&c->Lock);
    BOOL have = c->Password || c->PasswordLoaded, named = c->Resource && c->UserName;
    VLT_ELEMENT resource = {1, {VLT_STRING}}, identity = {2, {VLT_STRING}};
    resource.Value.String = (WCHAR *)WindowsGetStringRawBuffer(c->Resource, nullptr);
    identity.Value.String = (WCHAR *)WindowsGetStringRawBuffer(c->UserName, nullptr);
    ReleaseSRWLockShared(&c->Lock);
    if (have)
        return S_OK;
    if (!named) {
        VaultOriginate(E_INVALIDARG, VAULT_INVALID_ARGUMENT);
        return E_INVALIDARG;
    }
    HANDLE vault = nullptr;
    DWORD error = VaultOpenVault(&VaultDefaultVault, 0, &vault);
    if (error) {
        VaultOriginate(VaultHresult(error), VAULT_OPEN_FAILED);
        return VaultHresult(error);
    }
    VLT_ITEM *item = nullptr;
    error = VaultGetItem(vault, &VaultWebPasswordSchema, &resource, &identity, nullptr, nullptr, 0, &item);
    VaultCloseVault(&vault);
    if (error) {
        VaultFree(item);
        VaultOriginate(VaultHresult(error), VAULT_GET_FAILED);
        return VaultHresult(error);
    }
    HRESULT hr = S_OK;
    HSTRING password = nullptr;
    if (item->Authenticator && item->Authenticator->Value.String) {
        hr = WindowsCreateString(item->Authenticator->Value.String, (UINT32)wcslen(item->Authenticator->Value.String),
                                 &password);
        if (FAILED(hr))
            VaultOriginate(hr, VAULT_CREATE_PASSWORD);
    }
    VaultFree(item);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&c->Lock);
    HSTRING old = c->Password;
    c->Password = password;
    c->PasswordLoaded = TRUE;
    ReleaseSRWLockExclusive(&c->Lock);
    WindowsDeleteString(old);
    return S_OK;
}

/* the property set is made with the first call and kept. */
static HRESULT STDMETHODCALLTYPE get_properties(void *This, void **out)
{
    CREDENTIAL *c = credential_of(This);
    if (!out) {
        VaultOriginate(E_INVALIDARG, VAULT_INVALID_ARGUMENT);
        return E_INVALIDARG;
    }
    AcquireSRWLockExclusive(&c->Lock);
    HRESULT hr = S_OK;
    if (!c->Properties) {
        hr = StoreCreateSet(nullptr, nullptr, FALSE, &c->Properties);
        if (FAILED(hr))
            VaultOriginate(hr, VAULT_CREATE_SET);
    }
    IInspectable *set = c->Properties;
    if (set)
        set->lpVtbl->AddRef(set);
    ReleaseSRWLockExclusive(&c->Lock);
    if (FAILED(hr))
        return hr;
    *out = nullptr;
    hr = set->lpVtbl->QueryInterface(set, &IID_IPropertySet, out);
    set->lpVtbl->Release(set);
    return hr;
}

static const void *const g_credential_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_resource, put_resource, get_user_name,
                                                put_user_name,         get_password, put_password, retrieve_password,
                                                get_properties};

static void credential_destroy(WRT_OBJECT *object)
{
    CREDENTIAL *c = (CREDENTIAL *)object;
    WindowsDeleteString(c->Resource);
    WindowsDeleteString(c->UserName);
    WindowsDeleteString(c->Password);
    if (c->Properties)
        c->Properties->lpVtbl->Release(c->Properties);
    HeapFree(GetProcessHeap(), 0, c);
}

/* GetIids of windows' class lists IInspectable last, which QueryInterface answers with the first interface. */
static const WRT_CLASS g_credential_class = {L"Windows.Security.Credentials.PasswordCredential",
                                             3,
                                             {&IID_IPasswordCredential, &IID_IWeakReferenceSource, &IID_IInspectable},
                                             0,
                                             credential_destroy};

static HRESULT credential_new(CREDENTIAL **out)
{
    CREDENTIAL *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    *out = c;
    if (!c)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_credential_vtbl, &WrtWeakSourceVtbl, g_credential_vtbl};
    WrtAgileInit(&c->Object, &g_credential_class, vtables);
    InitializeSRWLock(&c->Lock);
    return S_OK;
}

/*
 * CPasswordCredential::Initialize: the three strings, then the property set, with the application of the browser in
 * an app container that holds its capability.
 */
static HRESULT credential_initialize(CREDENTIAL *c, HSTRING resource, HSTRING user, HSTRING password)
{
    if (!resource || !user || !password) {
        VaultOriginate(E_INVALIDARG, VAULT_INVALID_ARGUMENT);
        return E_INVALIDARG;
    }
    HRESULT hr = WindowsDuplicateString(resource, &c->Resource);
    if (SUCCEEDED(hr))
        hr = WindowsDuplicateString(user, &c->UserName);
    if (SUCCEEDED(hr))
        hr = WindowsDuplicateString(password, &c->Password);
    if (FAILED(hr))
        return hr;
    BOOL privileged = FALSE;
    DWORD error = VaultPrivilege(FALSE, &privileged);
    if (error)
        return HRESULT_FROM_WIN32(error);
    static const GUID ie_app_id = {0x4E3CB6D5, 0x2556, 0x4CD8, {0xA4, 0x8D, 0xC7, 0x55, 0xC7, 0x37, 0xCB, 0xA6}};
    hr = StoreCreateSet(nullptr, privileged ? &ie_app_id : nullptr, FALSE, &c->Properties);
    if (FAILED(hr)) {
        VaultOriginate(hr, VAULT_CREATE_SET);
        return hr;
    }
    c->PasswordLoaded = TRUE;
    return S_OK;
}

/*
 * CPasswordCredential::ItemToCredential: the resource and the user of the item, its application in the property
 * set, and its password when the item has one.
 */
HRESULT CredentialFromItem(const VLT_ITEM *item, void **out)
{
    *out = nullptr;
    CREDENTIAL *c;
    HRESULT hr = credential_new(&c);
    if (FAILED(hr)) {
        RoOriginateError(hr, nullptr);
        return hr;
    }
    const GUID *application_id = nullptr;
    for (DWORD i = 0; i < item->Count; i++)
        if (item->Properties[i].Id == 100 && item->Properties[i].Value.Type == VLT_BYTES &&
            item->Properties[i].Value.Bytes.Size == sizeof(GUID)) {
            application_id = (const GUID *)item->Properties[i].Value.Bytes.Data;
            break;
        }
    hr = StoreCreateSet(item->Name, application_id, (item->Flags & VLT_HIDDEN) != 0, &c->Properties);
    if (FAILED(hr))
        VaultOriginate(hr, VAULT_CREATE_SET);
    const WCHAR *texts[3] = {item->Resource && item->Resource->Value.Type == VLT_STRING ? item->Resource->Value.String
                                                                                        : nullptr,
                             item->Identity && item->Identity->Value.Type == VLT_STRING ? item->Identity->Value.String
                                                                                        : nullptr,
                             item->Authenticator && item->Authenticator->Value.Type == VLT_STRING
                                 ? item->Authenticator->Value.String
                                 : nullptr};
    HSTRING *fields[3] = {&c->Resource, &c->UserName, &c->Password};
    for (int i = 0; i < 3 && SUCCEEDED(hr); i++)
        if (texts[i])
            hr = WindowsCreateString(texts[i], (UINT32)wcslen(texts[i]), fields[i]);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&c->Object));
        return hr;
    }
    c->PasswordLoaded = texts[2] != nullptr;
    *out = WrtAgileIface(&c->Object);
    return S_OK;
}

/* the strings and the property set of a credential of this library, which PasswordVault takes as its own class. */
HRESULT CredentialFields(void *credential, HSTRING *resource, HSTRING *user, HSTRING *password, IInspectable **store)
{
    *resource = *user = *password = nullptr;
    *store = nullptr;
    if (!credential || *(const void *const **)credential != g_credential_vtbl)
        return E_INVALIDARG;
    CREDENTIAL *c = credential_of(credential);
    AcquireSRWLockShared(&c->Lock);
    HRESULT hr = WindowsDuplicateString(c->Resource, resource);
    if (SUCCEEDED(hr))
        hr = WindowsDuplicateString(c->UserName, user);
    if (SUCCEEDED(hr))
        hr = WindowsDuplicateString(c->Password, password);
    if (SUCCEEDED(hr) && c->Properties) {
        *store = c->Properties;
        (*store)->lpVtbl->AddRef(*store);
    }
    ReleaseSRWLockShared(&c->Lock);
    return hr;
}

/* ------------------------------------------------------------------ the factory */

static HRESULT STDMETHODCALLTYPE factory_activate(void *This, IInspectable **out)
{
    if (!out) {
        VaultOriginate(E_INVALIDARG, VAULT_INVALID_ARGUMENT);
        return E_INVALIDARG;
    }
    CREDENTIAL *c;
    HRESULT hr = credential_new(&c);
    if (FAILED(hr)) {
        RoOriginateError(hr, nullptr);
        return hr;
    }
    *out = WrtAgileIface(&c->Object);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_create(void *This, HSTRING resource, HSTRING user, HSTRING password,
                                                void **out)
{
    if (!out) {
        VaultOriginate(E_INVALIDARG, VAULT_INVALID_CREDENTIAL);
        return E_INVALIDARG;
    }
    CREDENTIAL *c;
    HRESULT hr = credential_new(&c);
    if (FAILED(hr)) {
        RoOriginateError(hr, nullptr);
        return hr;
    }
    hr = credential_initialize(c, resource, user, password);
    if (FAILED(hr)) {
        VaultOriginate(hr, VAULT_CREATE_CREDENTIAL);
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&c->Object));
        return hr;
    }
    *out = WrtAgileIface(&c->Object);
    return S_OK;
}

static const void *const g_activate_vtbl[] = {VAULT_FACTORY_SLOTS, factory_activate};
static const void *const g_create_vtbl[] = {VAULT_FACTORY_SLOTS, factory_create};

static const WRT_CLASS g_factory_class = {nullptr, 2, {&IID_IActivationFactory, &IID_ICredentialFactory}, 0,
                                          VaultFactoryDestroy};

HRESULT CredentialFactory(IActivationFactory **out)
{
    const void *vtables[] = {g_activate_vtbl, g_create_vtbl};
    return VaultFactoryNew(&g_factory_class, vtables, out);
}
