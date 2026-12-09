#include "vaultsvc_private.h"
#include "vaultsvc/vault.h"

WINADVAPI BOOL WINAPI CredEnumerateW(LPCWSTR filter, DWORD flags, DWORD *count, void ***credentials);
WINADVAPI VOID WINAPI CredFree(PVOID buffer);

#define OPENED_MAGIC 0x544c5641
#define ADD_FLAGS_KNOWN 0x5021
#define ITEM_FLAGS_UNKNOWN 0xFFFF0300
#define LIST_FLAGS_KNOWN 0x2200
#define LIST_OTHER_PACKAGES 0x200
#define ADD_PRESERVE_BLOB 0x1
#define ADD_SYSTEM_AUTHENTICATOR 0x20
#define ITEM_EPHEMERAL 0x40
#define ITEM_HIDDEN 0x800
#define CRED_HIDDEN 0x200
#define ITEM_DO_NOT_ROAM 0x400

typedef struct OPENED {
    DWORD Magic;
    GUID Id;
} OPENED;

/* a call made as its caller, with the folder of the vault it names and the keys of that vault. */
typedef struct CALL {
    BOOL Impersonating, Credman;
    VUSER User;
    WCHAR Folder[MAX_PATH];
    VKEYS Keys;
} CALL;

static SRWLOCK g_lock = SRWLOCK_INIT;

void *WINAPI MIDL_user_allocate(size_t size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
}

void WINAPI MIDL_user_free(void *p)
{
    if (p)
        HeapFree(GetProcessHeap(), 0, p);
}

static void end_call(CALL *c)
{
    if (c->Impersonating)
        RpcRevertToSelf();
    SecureZeroMemory(&c->Keys, sizeof(c->Keys));
    ReleaseSRWLockExclusive(&g_lock);
}

static DWORD begin_call(CALL *c, const GUID *vault, BOOL keys)
{
    memset(c, 0, sizeof(*c));
    AcquireSRWLockExclusive(&g_lock);
    DWORD error = RpcImpersonateClient(nullptr);
    c->Impersonating = !error;
    if (!error)
        error = VaultUser(&c->User);
    if (!error && vault) {
        c->Credman = VaultSameGuid(vault, &VaultCredmanId);
        if (c->Credman)
            wcscpy(c->Folder, c->User.Root);
        else if (!VaultSameGuid(vault, &VaultWebId))
            error = ERROR_NOT_FOUND;
        else if (!VaultFolder(c->User.Root, vault, c->Folder))
            error = ERROR_FILENAME_EXCED_RANGE;
        else if (keys)
            error = VaultOpenStore(c->Folder, vault, L"Web Credentials", VAULT_TYPE_SSO, &c->Keys);
    }
    if (error)
        end_call(c);
    return error;
}

static OPENED *opened_of(VAULT_HANDLE handle)
{
    OPENED *o = handle;
    return o && o->Magic == OPENED_MAGIC ? o : nullptr;
}

void WINAPI VAULT_HANDLE_rundown(void *handle)
{
    OPENED *o = opened_of(handle);
    if (o) {
        o->Magic = 0;
        VaultFree(o);
    }
}

/* ------------------------------------------------------------------ the global schema vault */

/* the folder of the schemas every user shares, in the program data of the machine, read as the service. */
static DWORD global_schema(const GUID *id, VSCHEMA *out)
{
    WCHAR folder[MAX_PATH];
    RPC_STATUS impersonating = RpcRevertToSelf();
    DWORD error = VaultGlobalFolder(folder);
    if (!error)
        error = VaultSchemaRead(folder, id, out);
    if (!impersonating)
        RpcImpersonateClient(nullptr);
    if (error) {
        DWORD count;
        const VSCHEMA *builtin = VaultBuiltinSchemas(&count, FALSE);
        for (DWORD i = 0; i < count; i++)
            if (VaultSameGuid(&builtin[i].Id, id))
                return VaultSchemaCopy(&builtin[i], out);
        return ERROR_NOT_FOUND;
    }
    return 0;
}

/* the global schema vault, made at the start of the service when the machine has none. */
static void make_global_vault(void)
{
    WCHAR folder[MAX_PATH];
    VKEYS keys;
    if (VaultGlobalFolder(folder) || VaultOpenStore(folder, &VaultGlobalId, L"System Schema Vault",
                                                    VAULT_TYPE_GLOBAL_SCHEMA, &keys))
        return;
    SecureZeroMemory(&keys, sizeof(keys));
    DWORD count;
    const VSCHEMA *builtin = VaultBuiltinSchemas(&count, FALSE);
    for (DWORD i = 0; i < count; i++) {
        VSCHEMA have;
        if (!VaultSchemaRead(folder, &builtin[i].Id, &have))
            VaultSchemaFree(&have);
        else
            VaultSchemaWrite(folder, &builtin[i]);
    }
}

/*
 * VaultGetSchema: the schema of the vault, or the global one of that id, which an item of the vault copies into it as
 * windows does when it first stores or reads one.
 */
static DWORD find_schema(CALL *c, const GUID *id, VSCHEMA *out, BOOL copy)
{
    memset(out, 0, sizeof(*out));
    if (c->Credman) {
        DWORD count;
        const VSCHEMA *builtin = VaultBuiltinSchemas(&count, TRUE);
        for (DWORD i = 0; i < count; i++)
            if (VaultSameGuid(&builtin[i].Id, id))
                return VaultSchemaCopy(&builtin[i], out);
        return ERROR_NOT_FOUND;
    }
    DWORD error = VaultSchemaRead(c->Folder, id, out);
    if (error != ERROR_NOT_FOUND)
        return error;
    error = global_schema(id, out);
    if (!error && copy)
        VaultSchemaWrite(c->Folder, out);
    return error;
}

/* ------------------------------------------------------------------ values */

static DWORD value_in(const VAULT_ITEM_ELEMENT *e, const VSCHEMA_ELEMENT *s, VVALUE *v)
{
    memset(v, 0, sizeof(*v));
    if ((DWORD)e->ItemValue.Type != s->Type)
        return ERROR_INVALID_PARAMETER;
    v->Id = s->Id;
    v->Type = s->Type;
    const VAULT_VARIANT_VALUE *u = &e->ItemValue.Value;
    const void *data = u;
    DWORD size;
    switch (s->Type) {
    case VAULT_BOOLEAN:
        size = 1;
        break;
    case VAULT_SHORT:
    case VAULT_USHORT:
        size = 2;
        break;
    case VAULT_INT:
    case VAULT_UINT:
        size = 4;
        break;
    case VAULT_DOUBLE:
        size = 8;
        break;
    case VAULT_GUID:
        size = 16;
        break;
    case VAULT_STRING:
        data = u->String;
        size = u->String ? (DWORD)((wcslen((const WCHAR *)u->String) + 1) * sizeof(WCHAR)) : 0;
        break;
    case VAULT_BYTES:
    case VAULT_PROTECTED:
        data = u->ByteArray.pByteArray;
        size = u->ByteArray.pByteArray ? u->ByteArray.NumBytes : 0;
        break;
    default:
        return ERROR_INVALID_PARAMETER;
    }
    v->Size = size;
    v->Data = size ? VaultAlloc(size) : nullptr;
    if (size && !v->Data)
        return ERROR_NOT_ENOUGH_MEMORY;
    if (size)
        memcpy(v->Data, data, size);
    return 0;
}

static void value_free(VVALUE *v)
{
    if (v->Data) {
        SecureZeroMemory(v->Data, v->Size);
        VaultFree(v->Data);
    }
    memset(v, 0, sizeof(*v));
}

static void *rpc_copy(const void *data, SIZE_T size)
{
    void *p = MIDL_user_allocate(size);
    if (p && size)
        memcpy(p, data, size);
    return p;
}

static DWORD element_out(const VVALUE *v, VAULT_ITEM_ELEMENT *e)
{
    memset(e, 0, sizeof(*e));
    e->SchemaElementId = (VAULT_SCHEMA_ELEMENT_ID)v->Id;
    e->ItemValue.Type = (VAULT_ELEMENT_TYPE)v->Type;
    VAULT_VARIANT_VALUE *u = &e->ItemValue.Value;
    switch (v->Type) {
    case VAULT_STRING:
        if (v->Size >= 2) {
            u->String = rpc_copy(v->Data, v->Size);
            if (!u->String)
                return ERROR_NOT_ENOUGH_MEMORY;
            u->String[v->Size / 2 - 1] = 0;
        }
        return 0;
    case VAULT_BYTES:
    case VAULT_PROTECTED:
        u->ByteArray.NumBytes = v->Size;
        u->ByteArray.pByteArray = v->Size ? rpc_copy(v->Data, v->Size) : nullptr;
        return v->Size && !u->ByteArray.pByteArray ? ERROR_NOT_ENOUGH_MEMORY : 0;
    default:
        if (v->Size > sizeof(*u))
            return ERROR_INVALID_DATA;
        memcpy(u, v->Data, v->Size);
        return 0;
    }
}

static VAULT_ITEM_ELEMENT *element_new(const VVALUE *v, DWORD *error)
{
    VAULT_ITEM_ELEMENT *e = MIDL_user_allocate(sizeof(*e));
    if (!e) {
        *error = ERROR_NOT_ENOUGH_MEMORY;
        return nullptr;
    }
    *error = element_out(v, e);
    return e;
}

/* ConvertPackageSidWorker: the package of the credential as the sid element of the item. */
static VAULT_ITEM_ELEMENT *package_out(const VPACKAGE *p)
{
    BYTE count = p->Data[6];
    VAULT_ITEM_ELEMENT *e = MIDL_user_allocate(sizeof(*e));
    VAULT_SID *sid = e ? MIDL_user_allocate(8 + 4 * (count ? count : 1)) : nullptr;
    if (!sid) {
        MIDL_user_free(e);
        return nullptr;
    }
    sid->Revision = 1;
    sid->SubAuthorityCount = count;
    memcpy(sid->IdentifierAuthority.Value, p->Data, 6);
    memcpy(sid->SubAuthority, p->Data + 7, count * 4u);
    e->SchemaElementId = ElementId_PackageSid;
    e->ItemValue.Type = ElementType_Sid;
    e->ItemValue.Value.Sid = sid;
    return e;
}

/* VaultValidatePackageSidElement: a sid element of the item, in the form of the files. */
static DWORD package_in(const VAULT_ITEM_ELEMENT *e, VPACKAGE *out)
{
    memset(out, 0, sizeof(*out));
    const VAULT_SID *sid = e->ItemValue.Value.Sid;
    if (e->ItemValue.Type != ElementType_Sid || !sid || sid->Revision != 1 || sid->SubAuthorityCount > 15)
        return ERROR_INVALID_PARAMETER;
    out->Size = 7 + sid->SubAuthorityCount * 4u;
    memcpy(out->Data, sid->IdentifierAuthority.Value, 6);
    out->Data[6] = sid->SubAuthorityCount;
    memcpy(out->Data + 7, sid->SubAuthority, sid->SubAuthorityCount * 4u);
    return 0;
}

static BOOL same_package(const VPACKAGE *a, const VPACKAGE *b)
{
    return a->Size == b->Size && !memcmp(a->Data, b->Data, a->Size);
}

static void item_free(VAULT_ITEM *it)
{
    VAULT_ITEM_ELEMENT *elements[] = {it->pResourceElement, it->pIdentityElement, it->pAuthenticatorElement};
    for (int i = 0; i < 3; i++)
        if (elements[i]) {
            if (elements[i]->ItemValue.Type == ElementType_String)
                MIDL_user_free(elements[i]->ItemValue.Value.String);
            else if (elements[i]->ItemValue.Type == ElementType_ByteArray ||
                     elements[i]->ItemValue.Type == ElementType_ProtectedArray)
                MIDL_user_free(elements[i]->ItemValue.Value.ByteArray.pByteArray);
            MIDL_user_free(elements[i]);
        }
    if (it->pPackageSid) {
        MIDL_user_free(it->pPackageSid->ItemValue.Value.Sid);
        MIDL_user_free(it->pPackageSid);
    }
    for (DWORD i = 0; it->pPropertyElements && i < it->dwPropertiesCount; i++) {
        VAULT_ITEM_ELEMENT *e = &it->pPropertyElements[i];
        if (e->ItemValue.Type == ElementType_String)
            MIDL_user_free(e->ItemValue.Value.String);
        else if (e->ItemValue.Type == ElementType_ByteArray || e->ItemValue.Type == ElementType_ProtectedArray)
            MIDL_user_free(e->ItemValue.Value.ByteArray.pByteArray);
    }
    MIDL_user_free(it->pPropertyElements);
    MIDL_user_free(it->pszCredentialFriendlyName);
    memset(it, 0, sizeof(*it));
}

/*
 * VaultConvertCredential: the item of a credential. its package shows only when it is not the caller's, and the flags
 * of the file come back with the hidden and roaming ones of the interface.
 */
static DWORD item_out(const CALL *c, const VCRED *cred, VAULT_ITEM *it)
{
    memset(it, 0, sizeof(*it));
    DWORD error = 0;
    it->SchemaId = cred->Schema;
    if (cred->Name && !(it->pszCredentialFriendlyName = rpc_copy(cred->Name, (wcslen(cred->Name) + 1) * 2)))
        error = ERROR_NOT_ENOUGH_MEMORY;
    if (!error && cred->HasResource)
        it->pResourceElement = element_new(&cred->Resource, &error);
    if (!error)
        it->pIdentityElement = element_new(&cred->Identity, &error);
    if (!error && cred->HasAuthenticator)
        it->pAuthenticatorElement = element_new(&cred->Authenticator, &error);
    if (!error && cred->Package.Size && !same_package(&cred->Package, &c->User.Package) &&
        !(it->pPackageSid = package_out(&cred->Package)))
        error = ERROR_NOT_ENOUGH_MEMORY;
    it->LastModified.dwLowDateTime = cred->Modified.dwLowDateTime;
    it->LastModified.dwHighDateTime = cred->Modified.dwHighDateTime;
    DWORD flags = cred->Flags;
    it->dwFlags = (flags & 0xF0FF) | ITEM_DO_NOT_ROAM | (flags & CRED_HIDDEN ? ITEM_HIDDEN : 0);
    if (!error && cred->Count) {
        it->pPropertyElements = MIDL_user_allocate(cred->Count * sizeof(VAULT_ITEM_ELEMENT));
        if (!it->pPropertyElements)
            error = ERROR_NOT_ENOUGH_MEMORY;
        for (DWORD i = 0; !error && i < cred->Count; i++) {
            error = element_out(&cred->Properties[i], &it->pPropertyElements[i]);
            it->dwPropertiesCount = i + 1;
        }
    }
    if (error)
        item_free(it);
    return error;
}

/* the credentials of the vault the caller may see, as the items of an array, in the order of their names. */
typedef BOOL (*CRED_FILTER)(const VCRED *cred, const void *context);

static DWORD list_items(CALL *c, DWORD flags, CRED_FILTER filter, const void *context, VAULT_ITEM_ARRAY *out)
{
    WCHAR (*names)[48];
    DWORD n, error = VaultCredList(c->Folder, &names, &n);
    if (error)
        return error;
    VAULT_ITEM *items = n ? MIDL_user_allocate(n * sizeof(VAULT_ITEM)) : nullptr;
    DWORD count = 0;
    if (n && !items)
        error = ERROR_NOT_ENOUGH_MEMORY;
    for (DWORD i = 0; !error && i < n; i++) {
        VCRED cred;
        if (VaultCredRead(c->Folder, &c->Keys, names[i], FALSE, &cred))
            continue;
        BOOL mine = same_package(&cred.Package, &c->User.Package);
        BOOL shown = (mine || ((flags & LIST_OTHER_PACKAGES) && !c->User.Container)) && (!filter || filter(&cred, context));
        if (shown && !item_out(c, &cred, &items[count]))
            count++;
        VaultCredFree(&cred);
    }
    VaultFree(names);
    if (error) {
        for (DWORD i = 0; i < count; i++)
            item_free(&items[i]);
        MIDL_user_free(items);
        return error;
    }
    if (!count) {
        MIDL_user_free(items);
        items = nullptr;
    }
    out->ItemsCount = count;
    out->Items = items;
    return 0;
}

/* ------------------------------------------------------------------ vaults */

unsigned long WINAPI vault_VltOpenVault_s(handle_t h, GUID *VaultId, unsigned long dwFlags, VAULT_HANDLE *Vault)
{
    *Vault = nullptr;
    if (!VaultSameGuid(VaultId, &VaultWebId) && !VaultSameGuid(VaultId, &VaultCredmanId))
        return ERROR_NOT_FOUND;
    CALL c;
    DWORD error = begin_call(&c, VaultId, TRUE);
    if (error)
        return error;
    end_call(&c);
    OPENED *o = VaultAlloc(sizeof(*o));
    if (!o)
        return ERROR_NOT_ENOUGH_MEMORY;
    o->Magic = OPENED_MAGIC;
    o->Id = *VaultId;
    *Vault = o;
    return 0;
}

unsigned long WINAPI vault_VltCloseVault_s(handle_t h, VAULT_HANDLE *Vault)
{
    OPENED *o = opened_of(*Vault);
    if (!o)
        return ERROR_INVALID_HANDLE;
    o->Magic = 0;
    VaultFree(o);
    *Vault = nullptr;
    return 0;
}

unsigned long WINAPI vault_VltEnumerateVaults_s(handle_t h, unsigned long dwFlags, VAULT_ARRAY *VaultsArray)
{
    GUID *ids = MIDL_user_allocate(2 * sizeof(GUID));
    if (!ids)
        return ERROR_NOT_ENOUGH_MEMORY;
    ids[0] = VaultWebId;
    ids[1] = VaultCredmanId;
    VaultsArray->VaultsCount = 2;
    VaultsArray->VaultGuids = ids;
    return 0;
}

unsigned long WINAPI vault_VltGetInformation_s(handle_t h, VAULT_HANDLE Vault, unsigned long dwFlags,
                                               VAULT_INFORMATION *VaultInfo)
{
    OPENED *o = opened_of(Vault);
    if (!o)
        return ERROR_INVALID_PARAMETER;
    BOOL credman = VaultSameGuid(&o->Id, &VaultCredmanId);
    const WCHAR *name = credman ? L"Windows Credentials" : L"Web Credentials";
    switch (VaultInfo->Type) {
    case InfoFriendlyName:
        VaultInfo->Value.FriendlyName = rpc_copy(name, (wcslen(name) + 1) * sizeof(WCHAR));
        return VaultInfo->Value.FriendlyName ? 0 : ERROR_NOT_ENOUGH_MEMORY;
    case InfoDefaultProtection:
        VaultInfo->Value.ProtectionType = VaultDpapiId;
        return 0;
    case InfoVaultId:
        VaultInfo->Value.VaultId = o->Id;
        return 0;
    case InfoVaultLocation: {
        CALL c;
        DWORD error = begin_call(&c, &o->Id, FALSE);
        if (error)
            return error;
        VaultInfo->Value.Location = rpc_copy(c.Folder, (wcslen(c.Folder) + 1) * sizeof(WCHAR));
        end_call(&c);
        return VaultInfo->Value.Location ? 0 : ERROR_NOT_ENOUGH_MEMORY;
    }
    default:
        return ERROR_INVALID_PARAMETER;
    }
}

/* ------------------------------------------------------------------ schemas */

static DWORD schema_out(const VSCHEMA *s, VAULT_ITEM_SCHEMA *out)
{
    memset(out, 0, sizeof(*out));
    out->SchemaId = s->Id;
    VSCHEMA_ELEMENT *res = s->HasResource ? rpc_copy(&s->Resource, sizeof(VSCHEMA_ELEMENT)) : nullptr;
    VSCHEMA_ELEMENT *id = rpc_copy(&s->Identity, sizeof(VSCHEMA_ELEMENT));
    VSCHEMA_ELEMENT *auth = rpc_copy(&s->Authenticator, sizeof(VSCHEMA_ELEMENT));
    VSCHEMA_ELEMENT *props = s->Count ? rpc_copy(s->Properties, s->Count * sizeof(VSCHEMA_ELEMENT)) : nullptr;
    WCHAR *name = s->Name ? rpc_copy(s->Name, (wcslen(s->Name) + 1) * sizeof(WCHAR)) : nullptr;
    if ((s->HasResource && !res) || !id || !auth || (s->Count && !props) || (s->Name && !name)) {
        MIDL_user_free(res);
        MIDL_user_free(id);
        MIDL_user_free(auth);
        MIDL_user_free(props);
        MIDL_user_free(name);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    out->pszSchemaFriendlyName = (unsigned short *)name;
    out->pResourceElement = (VAULT_SCHEMA_ELEMENT *)res;
    out->pIdentityElement = (VAULT_SCHEMA_ELEMENT *)id;
    out->pAuthenticatorElement = (VAULT_SCHEMA_ELEMENT *)auth;
    out->dwPropertiesCount = s->Count;
    out->pPropertyElements = (VAULT_SCHEMA_ELEMENT *)props;
    return 0;
}

static void schema_out_free(VAULT_ITEM_SCHEMA *s)
{
    MIDL_user_free(s->pszSchemaFriendlyName);
    MIDL_user_free(s->pResourceElement);
    MIDL_user_free(s->pIdentityElement);
    MIDL_user_free(s->pAuthenticatorElement);
    MIDL_user_free(s->pPropertyElements);
}

static DWORD schemas_out(const VSCHEMA *list, DWORD count, VAULT_ITEM_SCHEMA_ARRAY *out)
{
    VAULT_ITEM_SCHEMA *schemas = count ? MIDL_user_allocate(count * sizeof(VAULT_ITEM_SCHEMA)) : nullptr;
    if (count && !schemas)
        return ERROR_NOT_ENOUGH_MEMORY;
    for (DWORD i = 0; i < count; i++)
        if (schema_out(&list[i], &schemas[i])) {
            while (i--)
                schema_out_free(&schemas[i]);
            MIDL_user_free(schemas);
            return ERROR_NOT_ENOUGH_MEMORY;
        }
    out->SchemaCount = count;
    out->Schemas = schemas;
    return 0;
}

static void schemas_free(VSCHEMA *list, DWORD count)
{
    for (DWORD i = 0; i < count; i++)
        VaultSchemaFree(&list[i]);
    VaultFree(list);
}

/* the schemas of the global vault, read as the service. */
static DWORD global_schemas(VSCHEMA **list, DWORD *count)
{
    WCHAR folder[MAX_PATH];
    RPC_STATUS impersonating = RpcRevertToSelf();
    DWORD error = VaultGlobalFolder(folder);
    if (!error)
        error = VaultSchemaList(folder, list, count);
    if (!impersonating)
        RpcImpersonateClient(nullptr);
    return error;
}

static BOOL null_guid(const GUID *id)
{
    static const GUID none = {};
    return VaultSameGuid(id, &none);
}

unsigned long WINAPI vault_VltEnumerateItemTypes_s(handle_t h, GUID *VaultId, unsigned long dwFlags,
                                                   VAULT_ITEM_SCHEMA_ARRAY *SchemasArray)
{
    if (null_guid(VaultId) && !(dwFlags & 1))
        return ERROR_INVALID_PARAMETER;
    VSCHEMA *list = nullptr;
    DWORD count = 0, error;
    CALL c;
    if (dwFlags & 1) {
        error = begin_call(&c, nullptr, FALSE);
        if (error)
            return error;
        error = global_schemas(&list, &count);
    } else {
        error = begin_call(&c, VaultId, FALSE);
        if (error)
            return error;
        if (c.Credman) {
            const VSCHEMA *builtin = VaultBuiltinSchemas(&count, TRUE);
            list = VaultAlloc(count * sizeof(VSCHEMA));
            for (DWORD i = 0; list && i < count; i++)
                VaultSchemaCopy(&builtin[i], &list[i]);
            error = list ? 0 : ERROR_NOT_ENOUGH_MEMORY;
        } else {
            error = VaultSchemaList(c.Folder, &list, &count);
        }
    }
    if (!error)
        error = schemas_out(list, count, SchemasArray);
    schemas_free(list, count);
    end_call(&c);
    return error;
}

unsigned long WINAPI vault_VltGetItemType_s(handle_t h, VAULT_HANDLE Vault, GUID *SchemaId, unsigned long dwFlags,
                                            VAULT_ITEM_SCHEMA_ARRAY *SchemasArray)
{
    OPENED *o = opened_of(Vault);
    if (!o)
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &o->Id, FALSE);
    if (error)
        return error;
    VSCHEMA schema;
    error = find_schema(&c, SchemaId, &schema, FALSE);
    if (!error) {
        error = schemas_out(&schema, 1, SchemasArray);
        VaultSchemaFree(&schema);
    }
    end_call(&c);
    return error;
}

static DWORD schema_in(const VAULT_ITEM_SCHEMA *in, VSCHEMA *out)
{
    memset(out, 0, sizeof(*out));
    if (!in->pIdentityElement || !in->pAuthenticatorElement || in->pIdentityElement->SchemaElementId != 2 ||
        in->pAuthenticatorElement->SchemaElementId != 3 ||
        (in->pResourceElement && in->pResourceElement->SchemaElementId != 1) || in->dwPropertiesCount > 0xFFFF ||
        (in->dwPropertiesCount && !in->pPropertyElements))
        return ERROR_INVALID_PARAMETER;
    for (DWORD i = 0; i < in->dwPropertiesCount; i++)
        if (in->pPropertyElements[i].SchemaElementId < ElementId_AppStart ||
            in->pPropertyElements[i].SchemaElementId > ElementId_AppEnd)
            return ERROR_INVALID_PARAMETER;
    VSCHEMA s = {};
    s.Id = in->SchemaId;
    s.Name = (WCHAR *)in->pszSchemaFriendlyName;
    s.HasResource = in->pResourceElement != nullptr;
    if (s.HasResource)
        memcpy(&s.Resource, in->pResourceElement, sizeof(VSCHEMA_ELEMENT));
    memcpy(&s.Identity, in->pIdentityElement, sizeof(VSCHEMA_ELEMENT));
    memcpy(&s.Authenticator, in->pAuthenticatorElement, sizeof(VSCHEMA_ELEMENT));
    s.Count = in->dwPropertiesCount;
    s.Properties = (VSCHEMA_ELEMENT *)in->pPropertyElements;
    return VaultSchemaCopy(&s, out);
}

unsigned long WINAPI vault_VltCreateItemType_s(handle_t h, GUID *VaultId, VAULT_ITEM_SCHEMA ItemSchema,
                                               unsigned long dwFlags)
{
    if (null_guid(VaultId) && !(dwFlags & 1))
        return ERROR_INVALID_PARAMETER;
    if (VaultSameGuid(VaultId, &VaultCredmanId))
        return ERROR_NOT_SUPPORTED;
    CALL c;
    DWORD error = begin_call(&c, (dwFlags & 1) ? nullptr : VaultId, FALSE);
    if (error)
        return error;
    VSCHEMA have, schema;
    error = global_schema(&ItemSchema.SchemaId, &have);
    if (!error) {
        VaultSchemaFree(&have);
        error = ERROR_ALREADY_EXISTS;
    } else {
        error = 0;
    }
    if (!error && !(dwFlags & 1) && !VaultSchemaRead(c.Folder, &ItemSchema.SchemaId, &have)) {
        VaultSchemaFree(&have);
        error = ERROR_ALREADY_EXISTS;
    }
    if (!error)
        error = schema_in(&ItemSchema, &schema);
    if (!error) {
        if (dwFlags & 1) {
            WCHAR folder[MAX_PATH];
            RPC_STATUS impersonating = RpcRevertToSelf();
            error = VaultGlobalFolder(folder);
            if (!error)
                error = VaultSchemaWrite(folder, &schema);
            if (!impersonating)
                RpcImpersonateClient(nullptr);
        } else {
            error = VaultSchemaWrite(c.Folder, &schema);
        }
        VaultSchemaFree(&schema);
    }
    end_call(&c);
    return error;
}

unsigned long WINAPI vault_VltDeleteItemType_s(handle_t h, GUID *VaultId, GUID *SchemaId, unsigned long dwFlags)
{
    if (null_guid(VaultId) && !(dwFlags & 1))
        return ERROR_INVALID_PARAMETER;
    if (VaultSameGuid(VaultId, &VaultCredmanId))
        return ERROR_NOT_SUPPORTED;
    CALL c;
    DWORD error = begin_call(&c, (dwFlags & 1) ? nullptr : VaultId, FALSE);
    if (error)
        return error;
    if (dwFlags & 1) {
        WCHAR folder[MAX_PATH];
        RPC_STATUS impersonating = RpcRevertToSelf();
        error = VaultGlobalFolder(folder);
        if (!error)
            error = VaultSchemaDelete(folder, SchemaId);
        if (!impersonating)
            RpcImpersonateClient(nullptr);
    } else {
        error = VaultSchemaDelete(c.Folder, SchemaId);
    }
    end_call(&c);
    return error;
}

/* ------------------------------------------------------------------ items */

static void cred_values_free(VCRED *cred)
{
    value_free(&cred->Resource);
    value_free(&cred->Identity);
    value_free(&cred->Authenticator);
    for (DWORD i = 0; cred->Properties && i < cred->Count; i++)
        value_free(&cred->Properties[i]);
    VaultFree(cred->Properties);
    VaultFree(cred->Name);
    memset(cred, 0, sizeof(*cred));
}

static const VSCHEMA_ELEMENT *schema_property(const VSCHEMA *s, DWORD id)
{
    for (DWORD i = 0; i < s->Count; i++)
        if (s->Properties[i].Id == id)
            return &s->Properties[i];
    return nullptr;
}

/* the package a call names, or the caller's own: another package is for callers outside an app container. */
static DWORD package_for(const CALL *c, const VAULT_ITEM_ELEMENT *sid, VPACKAGE *out)
{
    if (!sid) {
        *out = c->User.Package;
        return 0;
    }
    DWORD error = package_in(sid, out);
    if (!error && c->User.Container && !same_package(out, &c->User.Package))
        error = ERROR_ACCESS_DENIED;
    return error;
}

/* VaultCreateCredential. */
static DWORD add_item(CALL *c, const VAULT_ITEM *item, DWORD flags)
{
    if (!item->pIdentityElement || (item->dwFlags & ITEM_FLAGS_UNKNOWN))
        return ERROR_INVALID_PARAMETER;
    if (c->Credman)
        return item->pPackageSid ? ERROR_INVALID_PARAMETER : ERROR_NOT_SUPPORTED;
    if ((item->dwFlags & ITEM_EPHEMERAL) && c->User.Container)
        return ERROR_ACCESS_DENIED;
    VSCHEMA schema;
    DWORD error = find_schema(c, &item->SchemaId, &schema, TRUE);
    if (error)
        return error;
    VCRED cred = {};
    cred.Schema = item->SchemaId;
    cred.HasResource = schema.HasResource;
    cred.HasAuthenticator = TRUE;
    error = package_for(c, item->pPackageSid, &cred.Package);
    if (!error)
        error = value_in(item->pIdentityElement, &schema.Identity, &cred.Identity);
    if (!error && schema.HasResource != (item->pResourceElement != nullptr))
        error = ERROR_INVALID_PARAMETER;
    if (!error && schema.HasResource)
        error = value_in(item->pResourceElement, &schema.Resource, &cred.Resource);
    if (!error && !item->pAuthenticatorElement != !!(flags & ADD_PRESERVE_BLOB))
        error = ERROR_INVALID_PARAMETER;
    if (!error)
        error = VaultDigest(&schema, &cred.Resource, &cred.Identity, &cred.Package, cred.File);
    if (!error && item->pAuthenticatorElement) {
        error = value_in(item->pAuthenticatorElement, &schema.Authenticator, &cred.Authenticator);
    } else if (!error) {
        /* a credential kept with its blob takes the authenticator it had. */
        VCRED before;
        error = VaultCredRead(c->Folder, &c->Keys, cred.File, TRUE, &before);
        if (!error) {
            cred.Authenticator = before.Authenticator;
            before.Authenticator.Data = nullptr;
            VaultCredFree(&before);
        }
    }
    if (!error && item->dwPropertiesCount) {
        cred.Properties = VaultAlloc(item->dwPropertiesCount * sizeof(VVALUE));
        if (!cred.Properties || !item->pPropertyElements)
            error = cred.Properties ? ERROR_INVALID_PARAMETER : ERROR_NOT_ENOUGH_MEMORY;
        for (DWORD i = 0; !error && i < item->dwPropertiesCount; i++) {
            const VSCHEMA_ELEMENT *e = schema_property(&schema, item->pPropertyElements[i].SchemaElementId);
            error = e ? value_in(&item->pPropertyElements[i], e, &cred.Properties[i]) : ERROR_INVALID_PARAMETER;
            cred.Count = i + 1;
        }
    }
    if (!error && item->pszCredentialFriendlyName &&
        !(cred.Name = VaultStrDup((const WCHAR *)item->pszCredentialFriendlyName)))
        error = ERROR_NOT_ENOUGH_MEMORY;
    if (!error) {
        DWORD f = item->dwFlags & ~ITEM_DO_NOT_ROAM;
        cred.Flags = (f & 0xF0FF) | (f & ITEM_HIDDEN ? CRED_HIDDEN : 0) | (flags & ADD_PRESERVE_BLOB ? 0x10000000 : 0) |
                     (flags & ADD_SYSTEM_AUTHENTICATOR ? 0x20 : 0);
        GetSystemTimeAsFileTime(&cred.Modified);
        error = VaultCredWrite(c->Folder, &c->Keys, &schema, &cred);
    }
    cred_values_free(&cred);
    VaultSchemaFree(&schema);
    return error;
}

unsigned long WINAPI vault_VltAddItem_s(handle_t h, VAULT_HANDLE Vault, VAULT_ITEM *Item, unsigned long Reserved,
                                        UINT_PTR hwndParent, unsigned long dwFlags)
{
    OPENED *o = opened_of(Vault);
    if (!o || (dwFlags & ~ADD_FLAGS_KNOWN) || Reserved)
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &o->Id, TRUE);
    if (error)
        return error;
    error = add_item(&c, Item, dwFlags);
    end_call(&c);
    return error;
}

/* the name of the credential the elements of a call name, in the vault the call opened. */
static DWORD named_file(CALL *c, GUID *SchemaId, VAULT_ITEM_ELEMENT *Resource, VAULT_ITEM_ELEMENT *Identity,
                        VAULT_ITEM_ELEMENT *PackageSid, WCHAR file[48])
{
    VSCHEMA schema;
    DWORD error = find_schema(c, SchemaId, &schema, TRUE);
    if (error)
        return error;
    VVALUE resource = {}, identity = {};
    VPACKAGE package;
    error = package_for(c, PackageSid, &package);
    if (!error && schema.HasResource)
        error = Resource ? value_in(Resource, &schema.Resource, &resource) : ERROR_INVALID_PARAMETER;
    if (!error)
        error = value_in(Identity, &schema.Identity, &identity);
    if (!error)
        error = VaultDigest(&schema, &resource, &identity, &package, file);
    value_free(&resource);
    value_free(&identity);
    VaultSchemaFree(&schema);
    return error == ERROR_INVALID_PARAMETER ? ERROR_NOT_FOUND : error;
}

unsigned long WINAPI vault_VltGetItem_s(handle_t h, VAULT_HANDLE Vault, GUID *SchemaId, VAULT_ITEM_ELEMENT *Resource,
                                        VAULT_ITEM_ELEMENT *Identity, VAULT_ITEM_ELEMENT *PackageSid,
                                        UINT_PTR hwndOwner, unsigned long dwFlags, VAULT_ITEM **ppItem)
{
    *ppItem = nullptr;
    OPENED *o = opened_of(Vault);
    if (!o || dwFlags)
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &o->Id, TRUE);
    if (error)
        return error;
    WCHAR file[48];
    error = c.Credman ? ERROR_NOT_FOUND : named_file(&c, SchemaId, Resource, Identity, PackageSid, file);
    VCRED cred;
    if (!error)
        error = VaultCredRead(c.Folder, &c.Keys, file, TRUE, &cred);
    if (!error) {
        VAULT_ITEM *it = MIDL_user_allocate(sizeof(*it));
        error = it ? item_out(&c, &cred, it) : ERROR_NOT_ENOUGH_MEMORY;
        if (error)
            MIDL_user_free(it);
        else
            *ppItem = it;
        VaultCredFree(&cred);
    }
    end_call(&c);
    return error;
}

unsigned long WINAPI vault_VltRemoveItem_s(handle_t h, VAULT_HANDLE Vault, GUID *SchemaId,
                                           VAULT_ITEM_ELEMENT *Resource, VAULT_ITEM_ELEMENT *Identity,
                                           VAULT_ITEM_ELEMENT *PackageSid, unsigned long dwFlags)
{
    OPENED *o = opened_of(Vault);
    if (!o || dwFlags)
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &o->Id, FALSE);
    if (error)
        return error;
    WCHAR file[48];
    error = c.Credman ? ERROR_NOT_SUPPORTED : named_file(&c, SchemaId, Resource, Identity, PackageSid, file);
    if (!error)
        error = VaultCredDelete(c.Folder, file);
    end_call(&c);
    return error;
}

static DWORD credman_items(VAULT_ITEM_ARRAY *out)
{
    DWORD count = 0;
    void **creds = nullptr;
    if (!CredEnumerateW(nullptr, 0, &count, &creds))
        return GetLastError() == ERROR_NOT_FOUND ? 0 : GetLastError();
    CredFree(creds);
    out->ItemsCount = 0;
    out->Items = nullptr;
    return 0;
}

unsigned long WINAPI vault_VltEnumerateItems_s(handle_t h, VAULT_HANDLE Vault, unsigned long dwFlags,
                                               VAULT_ITEM_ARRAY *ItemsArray)
{
    OPENED *o = opened_of(Vault);
    if (!o || (dwFlags & ~LIST_FLAGS_KNOWN))
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &o->Id, TRUE);
    if (error)
        return error;
    error = c.Credman ? credman_items(ItemsArray) : list_items(&c, dwFlags, nullptr, nullptr, ItemsArray);
    end_call(&c);
    return error;
}

/* a string matches as the digest of the files does, its ascii letters in either case. */
static BOOL value_matches(const VVALUE *kept, const VAULT_ITEM_ELEMENT *wanted)
{
    VSCHEMA_ELEMENT e = {kept->Id, kept->Type};
    VVALUE v;
    if (value_in(wanted, &e, &v))
        return FALSE;
    BOOL same = v.Size == kept->Size;
    for (DWORD i = 0; same && i < v.Size; i++) {
        BYTE a = v.Data[i], b = kept->Data[i];
        if (v.Type == VAULT_STRING && !(i & 1)) {
            a = a >= 'A' && a <= 'Z' ? a + 32 : a;
            b = b >= 'A' && b <= 'Z' ? b + 32 : b;
        }
        same = a == b;
    }
    value_free(&v);
    return same;
}

typedef struct FIND {
    const GUID *Schema;
    const VAULT_ITEM_ELEMENT *Value;
} FIND;

static BOOL found(const VCRED *cred, const void *context)
{
    const FIND *f = context;
    if (!VaultSameGuid(&cred->Schema, f->Schema))
        return FALSE;
    DWORD id = f->Value->SchemaElementId;
    if (id == VAULT_RESOURCE)
        return cred->HasResource && value_matches(&cred->Resource, f->Value);
    if (id == VAULT_IDENTITY)
        return value_matches(&cred->Identity, f->Value);
    for (DWORD i = 0; i < cred->Count; i++)
        if (cred->Properties[i].Id == id)
            return value_matches(&cred->Properties[i], f->Value);
    return FALSE;
}

unsigned long WINAPI vault_VltFindItems_s(handle_t h, VAULT_HANDLE Vault, GUID *SchemaId,
                                          VAULT_ITEM_ELEMENT *ValueToMatch, UINT_PTR hwndParent, unsigned long dwFlags,
                                          VAULT_ITEM_ARRAY *ItemsArray)
{
    OPENED *o = opened_of(Vault);
    if (!o || (dwFlags & ~LIST_FLAGS_KNOWN))
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &o->Id, TRUE);
    if (error)
        return error;
    FIND f = {SchemaId, ValueToMatch};
    error = c.Credman ? ERROR_NOT_FOUND : list_items(&c, dwFlags, found, &f, ItemsArray);
    if (!error && !ItemsArray->ItemsCount)
        error = ERROR_NOT_FOUND;
    end_call(&c);
    return error;
}

/* ------------------------------------------------------------------ setting units */

/* the setting units are the credentials of the web vault, each named by its file without the extension. */
static DWORD unit_file(CALL *c, const WCHAR *id, WCHAR file[48])
{
    if (!id || wcslen(id) != 40)
        return ERROR_INVALID_PARAMETER;
    wcscpy(file, id);
    wcscat(file, L".vcrd");
    VCRED cred;
    if (VaultCredRead(c->Folder, &c->Keys, file, FALSE, &cred))
        return ERROR_INVALID_PARAMETER;
    VaultCredFree(&cred);
    return 0;
}

unsigned long WINAPI vault_VltEnumerateSettingUnits_s(handle_t h, unsigned long Type, SETTING_UNIT_ARRAY *SettingUnits)
{
    if (Type)
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &VaultWebId, TRUE);
    if (error)
        return error;
    WCHAR (*names)[48];
    DWORD n;
    error = VaultCredList(c.Folder, &names, &n);
    SETTING_UNIT *units = !error && n ? MIDL_user_allocate(n * sizeof(SETTING_UNIT)) : nullptr;
    DWORD count = 0;
    for (DWORD i = 0; units && i < n; i++) {
        VCRED cred;
        if (VaultCredRead(c.Folder, &c.Keys, names[i], FALSE, &cred))
            continue;
        SETTING_UNIT *u = &units[count];
        u->pwszId = MIDL_user_allocate(41 * sizeof(WCHAR));
        if (u->pwszId) {
            memcpy(u->pwszId, names[i], 40 * sizeof(WCHAR));
            u->ftLastModified.dwLowDateTime = cred.Modified.dwLowDateTime;
            u->ftLastModified.dwHighDateTime = cred.Modified.dwHighDateTime;
            count++;
        }
        VaultCredFree(&cred);
    }
    if (!error) {
        if (!count) {
            MIDL_user_free(units);
            units = nullptr;
        }
        SettingUnits->ItemsCount = count;
        SettingUnits->Items = units;
    }
    VaultFree(names);
    end_call(&c);
    return error;
}

unsigned long WINAPI vault_VltGetSettingUnit_s(handle_t h, unsigned short *pwszId, unsigned long Type,
                                               SETTING_UNIT **ppSettingUnit)
{
    *ppSettingUnit = nullptr;
    if (Type)
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &VaultWebId, TRUE);
    if (error)
        return error;
    WCHAR file[48];
    error = unit_file(&c, (const WCHAR *)pwszId, file);
    end_call(&c);
    return error ? error : ERROR_NOT_SUPPORTED;
}

unsigned long WINAPI vault_VltApplySettingUnit_s(handle_t h, unsigned long Type, SETTING_UNIT *SettingUnit)
{
    if (Type || !SettingUnit || !SettingUnit->bDataPresent)
        return ERROR_INVALID_PARAMETER;
    return ERROR_NOT_SUPPORTED;
}

unsigned long WINAPI vault_VltRemoveSettingUnit_s(handle_t h, unsigned short *pwszId, unsigned long Type)
{
    if (Type)
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &VaultWebId, TRUE);
    if (error)
        return error;
    WCHAR file[48];
    error = unit_file(&c, (const WCHAR *)pwszId, file);
    if (!error)
        error = VaultCredDelete(c.Folder, file);
    end_call(&c);
    return error;
}

unsigned long WINAPI vault_VltTriggerSync_s(handle_t h, unsigned long Type)
{
    return Type ? ERROR_INVALID_PARAMETER : 0;
}

/* a credential of a web account names its account, provider and authority: those of the web vault name none. */
unsigned long WINAPI vault_VltGetSettingUnitInfo_s(handle_t h, unsigned long Type, unsigned short *pwszId,
                                                   unsigned short **ppwszAccountId, unsigned short **ppwszProviderId,
                                                   unsigned short **ppwszAuthorityId, GUID *pProviderGuid)
{
    *ppwszAccountId = *ppwszProviderId = *ppwszAuthorityId = nullptr;
    memset(pProviderGuid, 0, sizeof(*pProviderGuid));
    if (Type)
        return ERROR_INVALID_PARAMETER;
    CALL c;
    DWORD error = begin_call(&c, &VaultWebId, TRUE);
    if (error)
        return error;
    WCHAR file[48];
    error = unit_file(&c, (const WCHAR *)pwszId, file);
    end_call(&c);
    return error;
}

/* ------------------------------------------------------------------ the server */

/* Rpc_SecurityCallback: local rpc only. */
static RPC_STATUS RPC_ENTRY local_only(RPC_IF_HANDLE interface, void *context)
{
    RPC_WSTR binding = nullptr, protseq = nullptr;
    BOOL lpc = RpcBindingToStringBindingW(context, &binding) == RPC_S_OK &&
               RpcStringBindingParseW(binding, nullptr, &protseq, nullptr, nullptr, nullptr) == RPC_S_OK && protseq &&
               !_wcsicmp((const WCHAR *)protseq, L"ncalrpc");
    if (protseq)
        RpcStringFreeW(&protseq);
    if (binding)
        RpcStringFreeW(&binding);
    return lpc ? RPC_S_OK : ERROR_ACCESS_DENIED;
}

/* D:(A;;0x1;;;WD)(A;;0x1;;;AC): every local caller connects and calls, app containers included. */
static const BYTE g_endpoint_sd[] = {
    0x01, 0x00, 0x04, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x00,
    0x00, 0x00, 0x02, 0x00, 0x34, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
};

DWORD VaultRpcStart(void)
{
    make_global_vault();
    RPC_STATUS status = RpcServerUseProtseqEpW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                                               (RPC_WSTR)L"Vault", (void *)g_endpoint_sd);
    if (status == RPC_S_DUPLICATE_ENDPOINT)
        status = RPC_S_OK;
    if (!status)
        status = RpcServerRegisterIf3(vault_s_ifspec, nullptr, nullptr, RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY,
                                      RPC_C_LISTEN_MAX_CALLS_DEFAULT, (unsigned)-1, local_only,
                                      (void *)g_endpoint_sd);
    return status;
}

void VaultRpcStop(void)
{
    RpcServerUnregisterIf(vault_s_ifspec, nullptr, 1);
}
