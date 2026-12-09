#ifndef MIME_VAULTCLI_PRIVATE_H
#define MIME_VAULTCLI_PRIVATE_H

#include <winrt/winrt.h>
#include <mime/win32/roapi.h>
#include <mime/win32/winuser.h>

MIME_DEFINE_GUID(IID_ICredentialFactory, 0x54EF13A1, 0xBF26, 0x47B5, 0x97, 0xDD, 0xDE, 0x77, 0x9B, 0x7C, 0xAD, 0x58);
MIME_DEFINE_GUID(IID_IPasswordCredential, 0x6AB18989, 0xC720, 0x41A7, 0xA6, 0xC1, 0xFE, 0xAD, 0xB3, 0x63, 0x29, 0xA0);
/* IMap, IIterable of IKeyValuePair and IObservableMap of String and Object. */
MIME_DEFINE_GUID(IID_IMap_String_Object, 0x1B0D3570, 0x0877, 0x5EC2, 0x8A, 0x2C, 0x3B, 0x95, 0x39, 0x50, 0x6A, 0xCA);
MIME_DEFINE_GUID(IID_IIterable_Pair_String_Object, 0xFE2F3D47, 0x5D47, 0x5499, 0x83, 0x74, 0x43, 0x0C, 0x7C, 0xDA,
                 0x02, 0x04);
MIME_DEFINE_GUID(IID_IObservableMap_String_Object, 0x236AAC9D, 0xFB12, 0x5C4D, 0xA4, 0x1C, 0x9E, 0x44, 0x5F, 0xB4,
                 0xD7, 0xEC);

ROAPI BOOL WINAPI RoOriginateError(HRESULT error, HSTRING message);
ROAPI BOOL WINAPI RoOriginateErrorW(HRESULT error, UINT length, LPCWSTR message);

#define SLOT(p, i) ((*(void ***)(p))[i])

/* the strings of the errors, numbered as the string table of windows' library. */
enum {
    VAULT_INVALID_CREDENTIAL = 1000,
    VAULT_PROPERTY_NOT_FOUND = 1002,
    VAULT_INVALID_RESOURCE = 1003,
    VAULT_INVALID_USERNAME = 1004,
    VAULT_INVALID_PASSWORD = 1005,
    VAULT_GET_FAILED = 1009,
    VAULT_CREATE_CREDENTIAL = 1013,
    VAULT_INVALID_ARGUMENT = 1014,
    VAULT_CREATE_FACTORY = 1015,
    VAULT_CREATE_PASSWORD = 1016,
    VAULT_INVALID_TYPE = 1017,
    VAULT_CREATE_SET = 1018,
    VAULT_INSERT_FAILED = 1019,
    VAULT_RESTRICTED = 1020,
    VAULT_OPEN_FAILED = 1006,
    VAULT_ADD_FAILED = 1007,
    VAULT_REMOVE_FAILED = 1008,
    VAULT_INVALID_SEARCH = 1010,
    VAULT_FIND_FAILED = 1011,
    VAULT_ENUMERATE_FAILED = 1012,
    VAULT_LIMIT = 1021,
};

/* the items of the vault as the interface of the service has them, for the classes of the library. */
typedef struct VLT_ELEMENT {
    int Id;
    struct {
        int Type;
        union {
            BYTE Boolean;
            INT32 Int;
            double Double;
            GUID Guid;
            WCHAR *String;
            struct {
                DWORD Size;
                BYTE *Data;
            } Bytes;
            void *Sid;
        };
    } Value;
} VLT_ELEMENT;

typedef struct VLT_ITEM {
    GUID SchemaId;
    WCHAR *Name;
    VLT_ELEMENT *Resource, *Identity, *Authenticator, *PackageSid;
    FILETIME LastModified;
    DWORD Flags, Count;
    VLT_ELEMENT *Properties;
} VLT_ITEM;

#define VLT_STRING 7
#define VLT_BYTES 8
#define VLT_HIDDEN 0x800

#ifndef VAULT_CLIENT_ONLY
DWORD WINAPI VaultOpenVault(const GUID *VaultId, DWORD Flags, HANDLE *Vault);
DWORD WINAPI VaultCloseVault(HANDLE *Vault);
DWORD WINAPI VaultAddItem(HANDLE Vault, VLT_ITEM *Item, void *Reserved, HWND Parent, DWORD Flags);
DWORD WINAPI VaultGetItem(HANDLE Vault, const GUID *SchemaId, VLT_ELEMENT *Resource, VLT_ELEMENT *Identity,
                          VLT_ELEMENT *PackageSid, HWND Owner, DWORD Flags, VLT_ITEM **Item);
DWORD WINAPI VaultRemoveItem(HANDLE Vault, const GUID *SchemaId, VLT_ELEMENT *Resource, VLT_ELEMENT *Identity,
                             VLT_ELEMENT *PackageSid, DWORD Flags);
DWORD WINAPI VaultFindItems(HANDLE Vault, const GUID *SchemaId, VLT_ELEMENT *Value, HWND Parent, DWORD Flags,
                            DWORD *Count, VLT_ITEM **Items);
DWORD WINAPI VaultEnumerateItems(HANDLE Vault, DWORD Flags, DWORD *Count, VLT_ITEM **Items);
void WINAPI VaultFree(void *Memory);
#endif

extern const GUID VaultDefaultVault, VaultWebPasswordSchema;

extern HINSTANCE VaultModule;

void VaultOriginate(HRESULT error, UINT message);
DWORD VaultPrivilege(BOOL unprivileged, BOOL *matches);
HRESULT VaultFactoryNew(const WRT_CLASS *class, const void *const *vtables, IActivationFactory **out);
void VaultFactoryDestroy(WRT_OBJECT *object);
HRESULT STDMETHODCALLTYPE VaultFactoryQuery(void *This, REFIID riid, void **object);
ULONG STDMETHODCALLTYPE VaultFactoryAddRef(void *This);
ULONG STDMETHODCALLTYPE VaultFactoryRelease(void *This);
#define VAULT_FACTORY_SLOTS                                                                                            \
    (const void *)VaultFactoryQuery, (const void *)VaultFactoryAddRef, (const void *)VaultFactoryRelease,              \
        (const void *)WrtSlotGetIids, (const void *)WrtSlotGetRuntimeClassName, (const void *)WrtSlotGetTrustLevel

HRESULT CredentialFactory(IActivationFactory **out);
HRESULT StoreFactory(IActivationFactory **out);
HRESULT StoreNew(IInspectable **out);
HRESULT StoreCreateSet(const WCHAR *application, const GUID *application_id, BOOLEAN hidden, IInspectable **out);
HRESULT StoreRead(IInspectable *store, HSTRING *application, GUID *application_id, BOOLEAN *hidden);
HRESULT CredentialFromItem(const VLT_ITEM *item, void **out);
HRESULT CredentialFields(void *credential, HSTRING *resource, HSTRING *user, HSTRING *password, IInspectable **store);
HRESULT PasswordVaultFactory(IActivationFactory **out);
HRESULT WebAccountProviderFactory(IActivationFactory **out);
HRESULT WebAccountFactory(IActivationFactory **out);
HRESULT VaultHresult(DWORD error);

#endif
