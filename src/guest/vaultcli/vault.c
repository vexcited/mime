#define VAULT_CLIENT_ONLY
#include "vaultcli_private.h"
#include <mime/win32/rpc.h>
#include <mime/win32/winsvc.h>
#include "vaultsvc/vault.h"

/* RpcBindingCreateW and its blocks, which rpcrt4 of windows exports since windows 8. */
typedef struct BINDING_TEMPLATE {
    ULONG Version, Flags, ProtocolSequence;
    WCHAR *NetworkAddress, *StringEndpoint, *Reserved;
    UUID ObjectUuid;
} BINDING_TEMPLATE;

typedef struct SECURITY_QOS_V4 {
    ULONG Version, Capabilities, IdentityTracking, ImpersonationType, AdditionalSecurityInfoType;
    void *Info, *Sid;
    ULONG EffectiveOnly;
} SECURITY_QOS_V4;

typedef struct BINDING_SECURITY {
    ULONG Version;
    WCHAR *ServerPrincName;
    ULONG AuthnLevel, AuthnSvc;
    void *AuthIdentity;
    SECURITY_QOS_V4 *SecurityQos;
} BINDING_SECURITY;

typedef struct BINDING_OPTIONS {
    ULONG Version, Flags, ComTimeout, CallTimeout;
} BINDING_OPTIONS;

typedef RPC_STATUS(RPC_ENTRY *BINDING_CREATE)(BINDING_TEMPLATE *, BINDING_SECURITY *, BINDING_OPTIONS *,
                                              RPC_BINDING_HANDLE *);
typedef RPC_STATUS(RPC_ENTRY *BINDING_BIND)(void *, RPC_BINDING_HANDLE, RPC_IF_HANDLE);
typedef RPC_STATUS(RPC_ENTRY *BINDING_UNBIND)(RPC_BINDING_HANDLE);

#define PROTSEQ_LRPC 3
#define SERVICE_QUERY_STATUS_ 0x4
#define SERVICE_START_ 0x10
#define SC_MANAGER_CONNECT_ 0x1

void *WINAPI MIDL_user_allocate(size_t size)
{
    return HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
}

void WINAPI MIDL_user_free(void *p)
{
    if (p)
        HeapFree(GetProcessHeap(), 0, p);
}

/* the stub description names the rundown of the context handle, which only the service runs. */
void WINAPI VAULT_HANDLE_rundown(void *handle)
{
}

/* VaultStartService: the service is started and waited for ten seconds, its exit code when it stops. */
static DWORD start_service(void)
{
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT_);
    if (!manager)
        return GetLastError();
    SC_HANDLE service = OpenServiceW(manager, L"VaultSvc", SERVICE_QUERY_STATUS_ | SERVICE_START_);
    DWORD error = service ? 0 : GetLastError();
    if (service && !StartServiceW(service, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        error = GetLastError();
    for (int i = 0; service && !error && i < 20; i++) {
        SERVICE_STATUS status;
        if (!QueryServiceStatus(service, &status)) {
            error = GetLastError();
            break;
        }
        if (status.dwCurrentState == SERVICE_RUNNING)
            break;
        if (status.dwCurrentState == SERVICE_STOPPED) {
            error = status.dwWin32ExitCode;
            break;
        }
        Sleep(500);
        if (i == 19)
            error = ERROR_TIMEOUT;
    }
    if (service)
        CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return error;
}

/* no endpoint, an unknown interface, no server or nothing registered with the mapper. */
static BOOL service_missing(RPC_STATUS status)
{
    return status == 1708 || status == 1717 || status == 1722 || status == 1753;
}

/*
 * VaultBind: an lrpc binding to the endpoint Vault with privacy and impersonation, bound at once so that a service
 * not running yet is started and the binding tried again.
 */
static RPC_STATUS bind_service(RPC_BINDING_HANDLE *out)
{
    *out = nullptr;
    HMODULE rpcrt4 = GetModuleHandleW(L"rpcrt4.dll");
    BINDING_CREATE create = rpcrt4 ? (BINDING_CREATE)(void *)GetProcAddress(rpcrt4, "RpcBindingCreateW") : nullptr;
    BINDING_BIND bind = rpcrt4 ? (BINDING_BIND)(void *)GetProcAddress(rpcrt4, "RpcBindingBind") : nullptr;
    BINDING_UNBIND unbind = rpcrt4 ? (BINDING_UNBIND)(void *)GetProcAddress(rpcrt4, "RpcBindingUnbind") : nullptr;
    if (!create || !bind || !unbind)
        return ERROR_PROC_NOT_FOUND;
    static const BYTE local_system[] = {1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0};
    BINDING_TEMPLATE t = {1, 0, PROTSEQ_LRPC, nullptr, (WCHAR *)L"Vault"};
    t.ObjectUuid = ((RPC_CLIENT_INTERFACE *)vault_c_ifspec)->InterfaceId.SyntaxGUID;
    /* mutual authentication against the local system, static identity, impersonation, the token as it is. */
    SECURITY_QOS_V4 qos = {4, 0x11, 0, 3, 0, nullptr, (void *)local_system, TRUE};
    /* packet privacy over ntlm. */
    BINDING_SECURITY security = {1, nullptr, 6, 10, nullptr, &qos};
    BINDING_OPTIONS options = {1, 0, 5, 0};
    RPC_BINDING_HANDLE binding = nullptr;
    RPC_STATUS status = create(&t, &security, &options, &binding);
    if (status)
        return status;
    BOOL started = FALSE;
    status = bind(nullptr, binding, vault_c_ifspec);
    /* a service that does not answer is started, twice at most, the binding tried again after each. */
    for (int tries = 2; status && service_missing(status) && tries > 0; tries--) {
        status = start_service();
        if (status)
            break;
        started = TRUE;
        status = bind(nullptr, binding, vault_c_ifspec);
    }
    if (status && !started)
        status = ERROR_SERVICE_CANNOT_ACCEPT_CTRL;
    if (status) {
        RpcBindingFree(&binding);
        return status;
    }
    *out = binding;
    return 0;
}

static void unbind_service(RPC_BINDING_HANDLE *binding)
{
    if (!*binding)
        return;
    HMODULE rpcrt4 = GetModuleHandleW(L"rpcrt4.dll");
    BINDING_UNBIND unbind = (BINDING_UNBIND)(void *)GetProcAddress(rpcrt4, "RpcBindingUnbind");
    if (unbind)
        unbind(*binding);
    RpcBindingFree(binding);
}

#define CALL(expression)                                                                                               \
    RPC_BINDING_HANDLE b;                                                                                              \
    DWORD error = bind_service(&b);                                                                                    \
    if (!b)                                                                                                            \
        return error;                                                                                                  \
    __try {                                                                                                            \
        error = expression;                                                                                            \
    }                                                                                                                  \
    __except (EXCEPTION_EXECUTE_HANDLER) {                                                                             \
        error = __exception_code();                                                                                    \
    }                                                                                                                  \
    unbind_service(&b)

DWORD WINAPI VaultOpenVault(GUID *VaultId, DWORD Flags, HANDLE *Vault)
{
    CALL(vault_VltOpenVault(b, VaultId, Flags, Vault));
    return error;
}

DWORD WINAPI VaultCloseVault(HANDLE *Vault)
{
    CALL(vault_VltCloseVault(b, Vault));
    return error;
}

DWORD WINAPI VaultAddItem(HANDLE Vault, VAULT_ITEM *Item, void *Reserved, HWND Parent, DWORD Flags)
{
    CALL(vault_VltAddItem(b, Vault, Item, (unsigned long)(ULONG_PTR)Reserved, (UINT_PTR)Parent, Flags));
    return error;
}

DWORD WINAPI VaultGetItem(HANDLE Vault, GUID *SchemaId, VAULT_ITEM_ELEMENT *Resource, VAULT_ITEM_ELEMENT *Identity,
                          VAULT_ITEM_ELEMENT *PackageSid, HWND Owner, DWORD Flags, VAULT_ITEM **Item)
{
    if (!Item || *Item)
        return ERROR_INVALID_PARAMETER;
    CALL(vault_VltGetItem(b, Vault, SchemaId, Resource, Identity, PackageSid, (UINT_PTR)Owner, Flags, Item));
    return error;
}

DWORD WINAPI VaultRemoveItem(HANDLE Vault, GUID *SchemaId, VAULT_ITEM_ELEMENT *Resource, VAULT_ITEM_ELEMENT *Identity,
                             VAULT_ITEM_ELEMENT *PackageSid, DWORD Flags)
{
    CALL(vault_VltRemoveItem(b, Vault, SchemaId, Resource, Identity, PackageSid, Flags));
    return error;
}

DWORD WINAPI VaultFindItems(HANDLE Vault, GUID *SchemaId, VAULT_ITEM_ELEMENT *Value, HWND Parent, DWORD Flags,
                            DWORD *Count, VAULT_ITEM **Items)
{
    if (!Count || !Items)
        return ERROR_INVALID_PARAMETER;
    VAULT_ITEM_ARRAY found = {};
    CALL(vault_VltFindItems(b, Vault, SchemaId, Value, (UINT_PTR)Parent, Flags, &found));
    if (!error) {
        *Count = found.ItemsCount;
        *Items = found.Items;
    }
    return error;
}

DWORD WINAPI VaultEnumerateItems(HANDLE Vault, DWORD Flags, DWORD *Count, VAULT_ITEM **Items)
{
    if (!Count || !Items)
        return ERROR_INVALID_PARAMETER;
    VAULT_ITEM_ARRAY found = {};
    CALL(vault_VltEnumerateItems(b, Vault, Flags, &found));
    if (!error) {
        *Count = found.ItemsCount;
        *Items = found.Items;
    }
    return error;
}

DWORD WINAPI VaultEnumerateVaults(DWORD Flags, DWORD *Count, GUID **Vaults)
{
    if (!Count || !Vaults)
        return ERROR_INVALID_PARAMETER;
    VAULT_ARRAY found = {};
    CALL(vault_VltEnumerateVaults(b, Flags, &found));
    if (!error) {
        *Count = found.VaultsCount;
        *Vaults = found.VaultGuids;
    }
    return error;
}

DWORD WINAPI VaultGetInformation(HANDLE Vault, DWORD Flags, VAULT_INFORMATION *Information)
{
    CALL(vault_VltGetInformation(b, Vault, Flags, Information));
    return error;
}

/* the calls on the types of a vault name it by its id, none for a null or invalid handle. */
static DWORD vault_id(HANDLE vault, GUID *id)
{
    memset(id, 0, sizeof(*id));
    if (!vault || vault == INVALID_HANDLE_VALUE)
        return 0;
    VAULT_INFORMATION info = {};
    info.Type = InfoVaultId;
    DWORD error = VaultGetInformation(vault, 0, &info);
    if (!error)
        *id = info.Value.VaultId;
    return error;
}

DWORD WINAPI VaultEnumerateItemTypes(HANDLE Vault, DWORD Flags, DWORD *Count, VAULT_ITEM_SCHEMA **Types)
{
    if (!Count || !Types)
        return ERROR_INVALID_PARAMETER;
    GUID id;
    DWORD failed = vault_id(Vault, &id);
    if (failed)
        return failed;
    VAULT_ITEM_SCHEMA_ARRAY found = {};
    CALL(vault_VltEnumerateItemTypes(b, &id, Flags, &found));
    if (!error) {
        *Count = found.SchemaCount;
        *Types = found.Schemas;
    }
    return error;
}

DWORD WINAPI VaultGetItemType(HANDLE Vault, GUID *SchemaId, DWORD Flags, VAULT_ITEM_SCHEMA **Type)
{
    if (!Type)
        return ERROR_INVALID_PARAMETER;
    VAULT_ITEM_SCHEMA_ARRAY found = {};
    CALL(vault_VltGetItemType(b, Vault, SchemaId, Flags, &found));
    if (!error)
        *Type = found.Schemas;
    return error;
}

DWORD WINAPI VaultCreateItemType(HANDLE Vault, VAULT_ITEM_SCHEMA *Schema, DWORD Flags)
{
    GUID id;
    DWORD failed = vault_id(Vault, &id);
    if (failed)
        return failed;
    CALL(vault_VltCreateItemType(b, &id, *Schema, Flags));
    return error;
}

DWORD WINAPI VaultDeleteItemType(HANDLE Vault, GUID *SchemaId, DWORD Flags)
{
    GUID id;
    DWORD failed = vault_id(Vault, &id);
    if (failed)
        return failed;
    CALL(vault_VltDeleteItemType(b, &id, SchemaId, Flags));
    return error;
}

void WINAPI VaultFree(void *Memory)
{
    if (!Memory)
        return;
    SIZE_T size = HeapSize(GetProcessHeap(), 0, Memory);
    if (size != (SIZE_T)-1)
        SecureZeroMemory(Memory, size);
    MIDL_user_free(Memory);
}

/* ------------------------------------------------------------------ the setting units of the settings sync */

DWORD WINAPI GetSettingUnits(const WCHAR *SyncContext, ULONG *Count, SETTING_UNIT **Units)
{
    if (SyncContext || !Count || !Units || *Units)
        return ERROR_INVALID_PARAMETER;
    SETTING_UNIT_ARRAY found = {};
    CALL(vault_VltEnumerateSettingUnits(b, 0, &found));
    if (!error) {
        *Count = found.ItemsCount;
        *Units = found.Items;
    }
    return error;
}

DWORD WINAPI GetSettingUnit(const WCHAR *SyncContext, const WCHAR *Id, SETTING_UNIT **Unit)
{
    if (SyncContext || !Id || !Unit || *Unit)
        return ERROR_INVALID_PARAMETER;
    CALL(vault_VltGetSettingUnit(b, (unsigned short *)Id, 0, Unit));
    return error;
}

DWORD WINAPI ApplySettingUnit(const WCHAR *SyncContext, SETTING_UNIT *Unit)
{
    if (SyncContext || !Unit)
        return ERROR_INVALID_PARAMETER;
    CALL(vault_VltApplySettingUnit(b, 0, Unit));
    return error;
}

DWORD WINAPI RemoveSettingUnit(const WCHAR *SyncContext, const WCHAR *Id)
{
    if (SyncContext || !Id)
        return ERROR_INVALID_PARAMETER;
    CALL(vault_VltRemoveSettingUnit(b, (unsigned short *)Id, 0));
    return error;
}

DWORD WINAPI TriggerSync(const WCHAR *SyncContext)
{
    if (SyncContext)
        return ERROR_INVALID_PARAMETER;
    CALL(vault_VltTriggerSync(b, 0));
    return error;
}

DWORD WINAPI GetSettingUnitInfo(const WCHAR *Id, WCHAR **Account, WCHAR **Provider, WCHAR **Authority, GUID *ProviderId)
{
    if (!Id || !Account || !Provider || !Authority || !ProviderId)
        return ERROR_INVALID_PARAMETER;
    *Account = *Provider = *Authority = nullptr;
    memset(ProviderId, 0, sizeof(*ProviderId));
    unsigned short *account = nullptr, *provider = nullptr, *authority = nullptr;
    CALL(vault_VltGetSettingUnitInfo(b, 0, (unsigned short *)Id, &account, &provider, &authority, ProviderId));
    if (error) {
        MIDL_user_free(account);
        MIDL_user_free(provider);
        MIDL_user_free(authority);
        memset(ProviderId, 0, sizeof(*ProviderId));
        return error;
    }
    *Account = (WCHAR *)account;
    *Provider = (WCHAR *)provider;
    *Authority = (WCHAR *)authority;
    return 0;
}

void WINAPI FreeSettingUnits(ULONG Count, SETTING_UNIT *Units)
{
    VaultFree(Units);
}
