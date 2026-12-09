#include "vaultsvc_private.h"
#include <crypto/crypto.h>

#define POLICY_FILE L"Policy.vpol"
#define KEY_MAGIC 0x4d42444b
#define PROTECT_FLAGS (CRYPTPROTECT_UI_FORBIDDEN | 0x20000000)
#define UNPROTECT_FLAGS (CRYPTPROTECT_UI_FORBIDDEN | CRYPTPROTECT_VERIFY_PROTECTION | 0x20000000)
#define FILE_LIMIT 0x100000

const GUID VaultWebId = {0x4BF4C442, 0x9B8A, 0x41A0, {0xB3, 0x80, 0xDD, 0x4A, 0x70, 0x4D, 0xDB, 0x28}};
const GUID VaultCredmanId = {0x77BC582B, 0xF0A6, 0x4E15, {0x4E, 0x80, 0x61, 0x73, 0x6B, 0x6F, 0x3B, 0x29}};
const GUID VaultGlobalId = {0xAC658CB4, 0x9126, 0x49BD, {0xB8, 0x77, 0x31, 0xEE, 0xDA, 0xB3, 0xF2, 0x04}};
const GUID VaultDpapiId = {0xDD73DA0B, 0xFD83, 0x4712, {0xAF, 0x8B, 0xD1, 0x53, 0xC7, 0x10, 0xC6, 0xB9}};
const GUID VaultWebSchemaId = {0x3CCD5499, 0x87A8, 0x4B10, {0xA2, 0x15, 0x60, 0x88, 0x88, 0xDD, 0x3B, 0x55}};

void *mime_crypto_alloc(size_t size)
{
    return VaultAlloc(size);
}

void mime_crypto_free(void *p)
{
    VaultFree(p);
}

bool mime_crypto_random(void *out, size_t size)
{
    return SystemFunction036(out, (ULONG)size);
}

void *VaultAlloc(SIZE_T size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
}

void VaultFree(void *p)
{
    if (p)
        HeapFree(GetProcessHeap(), 0, p);
}

WCHAR *VaultStrDup(const WCHAR *s)
{
    if (!s)
        return nullptr;
    SIZE_T size = (wcslen(s) + 1) * sizeof(WCHAR);
    WCHAR *copy = VaultAlloc(size);
    if (copy)
        memcpy(copy, s, size);
    return copy;
}

void VaultGuidText(const GUID *id, WCHAR out[37])
{
    static const WCHAR digits[] = L"0123456789ABCDEF";
    BYTE b[16];
    b[0] = (BYTE)(id->Data1 >> 24), b[1] = (BYTE)(id->Data1 >> 16), b[2] = (BYTE)(id->Data1 >> 8), b[3] = (BYTE)id->Data1;
    b[4] = (BYTE)(id->Data2 >> 8), b[5] = (BYTE)id->Data2, b[6] = (BYTE)(id->Data3 >> 8), b[7] = (BYTE)id->Data3;
    memcpy(b + 8, id->Data4, 8);
    WCHAR *at = out;
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            *at++ = L'-';
        *at++ = digits[b[i] >> 4];
        *at++ = digits[b[i] & 15];
    }
    *at = 0;
}

/* the order of a std::map keyed by a guid: its sixteen bytes compared as they lie in memory. */
int VaultGuidCompare(const GUID *a, const GUID *b)
{
    return memcmp(a, b, sizeof(GUID));
}

/* ------------------------------------------------------------------ the caller */

static void package_of(const BYTE *sid, VPACKAGE *out)
{
    BYTE count = sid[1];
    out->Size = 7 + count * 4u;
    memcpy(out->Data, sid + 2, 6);
    out->Data[6] = count;
    memcpy(out->Data + 7, sid + 8, count * 4u);
}

DWORD VaultUser(VUSER *user)
{
    memset(user, 0, sizeof(*user));
    HANDLE token = nullptr;
    if (!OpenThreadToken(GetCurrentThread(), VAULT_TOKEN_QUERY, TRUE, &token))
        return GetLastError();
    BYTE buffer[256];
    DWORD size = 0, container = 0;
    WCHAR *text = nullptr;
    DWORD error = 0;
    if (!GetTokenInformation(token, VAULT_TOKEN_USER, buffer, sizeof(buffer), &size) ||
        !ConvertSidToStringSidW(*(PSID *)buffer, &text))
        error = GetLastError();
    else if (wcslen(text) >= RTL_NUMBER_OF(user->Sid))
        error = ERROR_INVALID_SID;
    else
        wcscpy(user->Sid, text);
    if (text)
        LocalFree(text);
    if (!error && GetTokenInformation(token, VAULT_TOKEN_IS_APP_CONTAINER, &container, sizeof(container), &size) &&
        container && GetTokenInformation(token, VAULT_TOKEN_APP_CONTAINER_SID, buffer, sizeof(buffer), &size) &&
        *(BYTE **)buffer && (*(BYTE **)buffer)[1] <= 15) {
        user->Container = TRUE;
        package_of(*(BYTE **)buffer, &user->Package);
    }
    CloseHandle(token);
    if (error)
        return error;
    WCHAR key[200], profile[MAX_PATH];
    DWORD bytes = sizeof(profile), type;
    wcscpy(key, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\");
    wcscat(key, user->Sid);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"ProfileImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, &type,
                     profile, &bytes) ||
        wcslen(profile) + 40 >= RTL_NUMBER_OF(user->Root))
        return 1312;
    wcscpy(user->Root, profile);
    wcscat(user->Root, L"\\AppData\\Local\\Microsoft\\Vault");
    return 0;
}

BOOL VaultFolder(const WCHAR *root, const GUID *vault, WCHAR *out)
{
    if (wcslen(root) + 40 >= MAX_PATH)
        return FALSE;
    WCHAR id[37];
    VaultGuidText(vault, id);
    wcscpy(out, root);
    wcscat(out, L"\\");
    wcscat(out, id);
    return TRUE;
}

DWORD VaultGlobalFolder(WCHAR *out)
{
    WCHAR root[MAX_PATH];
    DWORD n = ExpandEnvironmentStringsW(L"%ProgramData%\\Microsoft\\Vault", root, MAX_PATH);
    if (!n || n > MAX_PATH)
        return ERROR_PATH_NOT_FOUND;
    return VaultFolder(root, &VaultGlobalId, out) ? 0 : ERROR_FILENAME_EXCED_RANGE;
}

/* ------------------------------------------------------------------ files */

typedef struct WRITER {
    BYTE *Data;
    DWORD Size, Room;
    BOOL Failed;
} WRITER;

static void put(WRITER *w, const void *data, DWORD size)
{
    if (w->Failed)
        return;
    if (w->Size + size > w->Room) {
        DWORD room = (w->Room ? w->Room * 2 : 256) + size;
        BYTE *grown = VaultAlloc(room);
        if (!grown) {
            w->Failed = TRUE;
            return;
        }
        if (w->Data)
            memcpy(grown, w->Data, w->Size);
        VaultFree(w->Data);
        w->Data = grown, w->Room = room;
    }
    if (size)
        memcpy(w->Data + w->Size, data, size);
    w->Size += size;
}

static void put32(WRITER *w, DWORD v)
{
    put(w, &v, 4);
}

static void put16(WRITER *w, WORD v)
{
    put(w, &v, 2);
}

static void put8(WRITER *w, BYTE v)
{
    put(w, &v, 1);
}

static void put_text(WRITER *w, const WCHAR *s)
{
    DWORD size = s ? (DWORD)((wcslen(s) + 1) * sizeof(WCHAR)) : 0;
    put32(w, size);
    put(w, s, size);
}

static void writer_free(WRITER *w)
{
    if (w->Data) {
        SecureZeroMemory(w->Data, w->Room);
        VaultFree(w->Data);
    }
}

typedef struct READER {
    const BYTE *Data;
    DWORD Size, At;
    BOOL Failed;
} READER;

static const BYTE *take(READER *r, DWORD size)
{
    if (r->Failed || r->Size - r->At < size) {
        r->Failed = TRUE;
        return nullptr;
    }
    const BYTE *at = r->Data + r->At;
    r->At += size;
    return at;
}

static DWORD get32(READER *r)
{
    const BYTE *p = take(r, 4);
    DWORD v = 0;
    if (p)
        memcpy(&v, p, 4);
    return v;
}

static WORD get16(READER *r)
{
    const BYTE *p = take(r, 2);
    WORD v = 0;
    if (p)
        memcpy(&v, p, 2);
    return v;
}

static WCHAR *get_text(READER *r)
{
    DWORD size = get32(r);
    const BYTE *p = take(r, size);
    if (!p || !size || size % 2)
        return nullptr;
    WCHAR *s = VaultAlloc(size + sizeof(WCHAR));
    if (s)
        memcpy(s, p, size);
    return s;
}

static void path_of(const WCHAR *folder, const WCHAR *file, WCHAR *out)
{
    wcscpy(out, folder);
    wcscat(out, L"\\");
    wcscat(out, file);
}

static DWORD read_file(const WCHAR *folder, const WCHAR *file, BYTE **out, DWORD *size)
{
    WCHAR path[MAX_PATH + 64];
    path_of(folder, file, path);
    *out = nullptr;
    *size = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ERROR_NOT_FOUND : error;
    }
    DWORD length = GetFileSize(h, nullptr), done = 0, error = 0;
    BYTE *data = length != INVALID_FILE_SIZE && length <= FILE_LIMIT ? VaultAlloc(length) : nullptr;
    if (!data)
        error = ERROR_INVALID_DATA;
    else if (!ReadFile(h, data, length, &done, nullptr) || done != length)
        error = ERROR_READ_FAULT;
    CloseHandle(h);
    if (error) {
        VaultFree(data);
        return error;
    }
    *out = data;
    *size = length;
    return 0;
}

static void make_folders(const WCHAR *folder)
{
    WCHAR path[MAX_PATH + 64];
    wcscpy(path, folder);
    for (WCHAR *p = path + 3; *p; p++)
        if (*p == L'\\') {
            *p = 0;
            CreateDirectoryW(path, nullptr);
            *p = L'\\';
        }
    CreateDirectoryW(path, nullptr);
}

/* the file is written beside its place and moved over it, so that a reader never sees half of it. */
static DWORD write_file(const WCHAR *folder, const WCHAR *file, const BYTE *data, DWORD size)
{
    WCHAR path[MAX_PATH + 64], temp[MAX_PATH + 72];
    make_folders(folder);
    path_of(folder, file, path);
    wcscpy(temp, path);
    wcscat(temp, L".tmp");
    HANDLE h = CreateFileW(temp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError();
    DWORD done = 0, error = 0;
    if (!WriteFile(h, data, size, &done, nullptr) || done != size)
        error = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
    CloseHandle(h);
    if (!error && !MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING))
        error = GetLastError();
    if (error)
        DeleteFileW(temp);
    return error;
}

/* ------------------------------------------------------------------ crypto */

static void sha1(const void *data, DWORD size, BYTE out[20])
{
    mime_hash(&mime_sha1, data, size, out);
}

/* aes in cbc with the padding of pkcs 7, the block cipher of BCryptEncrypt with BCRYPT_BLOCK_PADDING. */
static BYTE *cbc_encrypt(const BYTE *key, DWORD key_size, const BYTE iv_in[16], const BYTE *in, DWORD size,
                         DWORD *out_size)
{
    DWORD padded = (size / 16 + 1) * 16;
    BYTE *out = VaultAlloc(padded), iv[16];
    if (!out)
        return nullptr;
    memcpy(out, in, size);
    memset(out + size, (int)(padded - size), padded - size);
    memcpy(iv, iv_in, 16);
    MimeAes aes;
    mime_aes_init(&aes, key, key_size);
    mime_cbc_encrypt(&mime_cipher_aes, &aes, iv, out, out, padded);
    mime_wipe(&aes, sizeof(aes));
    *out_size = padded;
    return out;
}

static BYTE *cbc_decrypt(const BYTE *key, DWORD key_size, const BYTE iv_in[16], const BYTE *in, DWORD size,
                         DWORD *out_size)
{
    if (!size || size % 16)
        return nullptr;
    BYTE *out = VaultAlloc(size), iv[16];
    if (!out)
        return nullptr;
    memcpy(iv, iv_in, 16);
    MimeAes aes;
    mime_aes_init(&aes, key, key_size);
    mime_cbc_decrypt(&mime_cipher_aes, &aes, iv, in, out, size);
    mime_wipe(&aes, sizeof(aes));
    BYTE pad = out[size - 1];
    if (!pad || pad > 16) {
        VaultFree(out);
        return nullptr;
    }
    *out_size = size - pad;
    return out;
}

/* a key blob of the vault: its version, its algorithm, then the BCRYPT_KEY_DATA_BLOB of bcrypt. */
static void put_key(WRITER *w, DWORD alg, const BYTE *key, DWORD size)
{
    put32(w, 20 + size);
    put32(w, 1);
    put32(w, alg);
    put32(w, KEY_MAGIC);
    put32(w, 1);
    put32(w, size);
    put(w, key, size);
}

static BOOL get_key(READER *r, DWORD alg, BYTE *key, DWORD size)
{
    DWORD length = get32(r);
    const BYTE *p = take(r, length);
    DWORD head[5];
    if (!p || length != 20 + size)
        return FALSE;
    memcpy(head, p, sizeof(head));
    if (head[0] != 1 || head[1] != alg || head[2] != KEY_MAGIC || head[3] != 1 || head[4] != size)
        return FALSE;
    memcpy(key, p + 20, size);
    return TRUE;
}

/*
 * the keys of a vault, sealed in its policy by dpapi as the security authority's own: the aes 128 key that makes the
 * digests of the indexed values, then the aes 256 key of the protected data.
 */
static DWORD seal_keys(const VKEYS *keys, DATA_BLOB *blob)
{
    WRITER w = {};
    put_key(&w, 2, keys->Index, sizeof(keys->Index));
    put_key(&w, 1, keys->Data, sizeof(keys->Data));
    if (w.Failed)
        return ERROR_NOT_ENOUGH_MEMORY;
    DATA_BLOB in = {w.Size, w.Data};
    DWORD error = CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, PROTECT_FLAGS, blob) ? 0 : GetLastError();
    writer_free(&w);
    return error;
}

static DWORD open_keys(const BYTE *sealed, DWORD size, VKEYS *keys)
{
    DATA_BLOB in = {size, (BYTE *)sealed}, out = {};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, UNPROTECT_FLAGS, &out))
        return GetLastError();
    READER r = {out.pbData, out.cbData};
    BOOL ok = get_key(&r, 2, keys->Index, sizeof(keys->Index)) && get_key(&r, 1, keys->Data, sizeof(keys->Data));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return ok ? 0 : ERROR_INVALID_DATA;
}

/* ------------------------------------------------------------------ the policy */

static DWORD write_policy(const WCHAR *folder, const GUID *vault, const WCHAR *name, DWORD type, VKEYS *keys)
{
    if (!SystemFunction036(keys->Index, sizeof(keys->Index)) || !SystemFunction036(keys->Data, sizeof(keys->Data)))
        return ERROR_NOT_ENOUGH_MEMORY;
    DATA_BLOB blob = {};
    DWORD error = seal_keys(keys, &blob);
    if (error)
        return error;
    WRITER w = {};
    put32(&w, 1);
    put(&w, vault, sizeof(GUID));
    put_text(&w, name);
    put8(&w, 1);
    put8(&w, 0);
    put32(&w, 0);
    put8(&w, 0);
    put8(&w, 0);
    put32(&w, type);
    put32(&w, 16 + 16 + 4 + blob.cbData);
    put(&w, &VaultDpapiId, sizeof(GUID));
    put(&w, &VaultDpapiId, sizeof(GUID));
    put32(&w, blob.cbData);
    put(&w, blob.pbData, blob.cbData);
    put32(&w, 0);
    LocalFree(blob.pbData);
    error = w.Failed ? ERROR_NOT_ENOUGH_MEMORY : write_file(folder, POLICY_FILE, w.Data, w.Size);
    writer_free(&w);
    return error;
}

static DWORD read_policy(const WCHAR *folder, const GUID *vault, VKEYS *keys)
{
    BYTE *data;
    DWORD size, error = read_file(folder, POLICY_FILE, &data, &size);
    if (error)
        return error;
    READER r = {data, size};
    DWORD version = get32(&r);
    const BYTE *id = take(&r, sizeof(GUID));
    VaultFree(get_text(&r));
    take(&r, 12);
    DWORD key_size = get32(&r);
    READER k = {take(&r, key_size), key_size};
    error = ERROR_INVALID_DATA;
    if (!r.Failed && version == 1 && !memcmp(id, vault, sizeof(GUID)) && k.Data) {
        take(&k, sizeof(GUID));
        while (!k.Failed && k.Size - k.At >= 20) {
            const BYTE *protection = take(&k, sizeof(GUID));
            DWORD blob = get32(&k);
            const BYTE *sealed = take(&k, blob);
            if (sealed && !memcmp(protection, &VaultDpapiId, sizeof(GUID))) {
                error = open_keys(sealed, blob, keys);
                break;
            }
        }
    }
    VaultFree(data);
    return error;
}

/* the keys of a vault, the vault made with its policy when the folder has none. */
DWORD VaultOpenStore(const WCHAR *folder, const GUID *vault, const WCHAR *name, DWORD type, VKEYS *keys)
{
    DWORD error = read_policy(folder, vault, keys);
    if (error == ERROR_NOT_FOUND)
        error = write_policy(folder, vault, name, type, keys);
    return error;
}

/* ------------------------------------------------------------------ schemas */

#define E(id, type, flags) {id, type, VAULT_PROTECTED_ALWAYS, flags}

static VSCHEMA_ELEMENT g_web_properties[] = {
    E(100, VAULT_BYTES, 8), E(101, VAULT_BYTES, 8), E(102, VAULT_BYTES, 8), E(103, VAULT_BYTES, 8),
    E(104, VAULT_BYTES, 8), E(105, VAULT_BYTES, 8), E(106, VAULT_BYTES, 8),
};

static VSCHEMA g_global[] = {
    {{0x2F1A6504, 0x0641, 0x44CF, {0x8B, 0xB5, 0x36, 0x12, 0xD8, 0x65, 0xF2, 0xE5}}, (WCHAR *)L"Windows Secure Note",
     FALSE, {}, E(2, VAULT_STRING, 4), E(3, VAULT_STRING, 0), 0, nullptr},
    {{0x3CCD5499, 0x87A8, 0x4B10, {0xA2, 0x15, 0x60, 0x88, 0x88, 0xDD, 0x3B, 0x55}},
     (WCHAR *)L"Windows Web Password Credential", TRUE, E(1, VAULT_STRING, 4), E(2, VAULT_STRING, 4),
     E(3, VAULT_STRING, 0), RTL_NUMBER_OF(g_web_properties), g_web_properties},
    {{0x154E23D0, 0xC644, 0x4E6F, {0x8C, 0xE6, 0x50, 0x69, 0x27, 0x2F, 0x99, 0x9F}},
     (WCHAR *)L"Windows Credential Picker Protector", TRUE, E(1, VAULT_STRING, 4), E(2, VAULT_STRING, 4),
     E(3, VAULT_STRING, 0), 0, nullptr},
};

/* the credentials of credman as the vault shows them: the flags, the comment and target alias, then 64 attributes. */
static VSCHEMA_ELEMENT g_credman_properties[67];

static VSCHEMA g_credman[] = {
    {{0xE69D7838, 0x91B5, 0x4FC9, {0x89, 0xD5, 0x23, 0x0D, 0x4D, 0x4C, 0xC2, 0xBC}},
     (WCHAR *)L"Windows Domain Certificate Credential", TRUE, E(1, VAULT_STRING, 4), E(2, VAULT_STRING, 4),
     E(3, VAULT_BYTES, 0), RTL_NUMBER_OF(g_credman_properties), g_credman_properties},
    {{0x3E0E35BE, 0x1B77, 0x43E7, {0xB8, 0x73, 0xAE, 0xD9, 0x01, 0xB6, 0x27, 0x5B}},
     (WCHAR *)L"Windows Domain Password Credential", TRUE, E(1, VAULT_STRING, 4), E(2, VAULT_STRING, 4),
     E(3, VAULT_BYTES, 0), RTL_NUMBER_OF(g_credman_properties), g_credman_properties},
    {{0x3C886FF3, 0x2669, 0x4AA2, {0xA8, 0xFB, 0x3F, 0x67, 0x59, 0xA7, 0x75, 0x48}},
     (WCHAR *)L"Windows Extended Credential", TRUE, E(1, VAULT_STRING, 4), E(2, VAULT_STRING, 4),
     E(3, VAULT_BYTES, 0), RTL_NUMBER_OF(g_credman_properties), g_credman_properties},
};

const VSCHEMA *VaultBuiltinSchemas(DWORD *count, BOOL credman)
{
    if (!credman) {
        *count = RTL_NUMBER_OF(g_global);
        return g_global;
    }
    if (!g_credman_properties[0].Id) {
        for (DWORD i = 0; i < RTL_NUMBER_OF(g_credman_properties); i++)
            g_credman_properties[i] = (VSCHEMA_ELEMENT)E(100 + i, i < 3 ? VAULT_STRING : VAULT_ATTRIBUTE_, 8);
        g_credman_properties[0].Type = VAULT_UINT;
        g_credman_properties[0].Flags = 0;
        g_credman_properties[2].Flags = 0xc;
    }
    *count = RTL_NUMBER_OF(g_credman);
    return g_credman;
}

void VaultSchemaFree(VSCHEMA *schema)
{
    VaultFree(schema->Name);
    VaultFree(schema->Properties);
    memset(schema, 0, sizeof(*schema));
}

DWORD VaultSchemaCopy(const VSCHEMA *from, VSCHEMA *to)
{
    *to = *from;
    to->Name = VaultStrDup(from->Name);
    to->Properties = VaultAlloc(from->Count * sizeof(VSCHEMA_ELEMENT));
    if ((from->Name && !to->Name) || !to->Properties) {
        VaultFree(to->Name);
        VaultFree(to->Properties);
        memset(to, 0, sizeof(*to));
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    memcpy(to->Properties, from->Properties, from->Count * sizeof(VSCHEMA_ELEMENT));
    return 0;
}

static void schema_file(const GUID *id, WCHAR out[48])
{
    VaultGuidText(id, out);
    wcscat(out, L".vsch");
}

/* a schema element in a schema file: its id, its type, its flags and its protection. */
static void put_schema_element(WRITER *w, const VSCHEMA_ELEMENT *e)
{
    put32(w, e->Id);
    put32(w, e->Type);
    put32(w, e->Flags);
    put32(w, e->Protection);
}

static void get_schema_element(READER *r, VSCHEMA_ELEMENT *e)
{
    e->Id = get32(r);
    e->Type = get32(r);
    e->Flags = get32(r);
    e->Protection = get32(r);
}

DWORD VaultSchemaWrite(const WCHAR *folder, const VSCHEMA *schema)
{
    WRITER w = {};
    put32(&w, 1);
    put(&w, &schema->Id, sizeof(GUID));
    put32(&w, schema->HasResource ? 0 : VAULT_SCHEMA_NO_RESOURCE);
    put32(&w, schema->Count + (schema->HasResource ? 3 : 2));
    put_text(&w, schema->Name);
    if (schema->HasResource)
        put_schema_element(&w, &schema->Resource);
    put_schema_element(&w, &schema->Identity);
    put_schema_element(&w, &schema->Authenticator);
    put16(&w, (WORD)schema->Count);
    for (DWORD i = 0; i < schema->Count; i++)
        put_schema_element(&w, &schema->Properties[i]);
    put32(&w, 0);
    WCHAR file[48];
    schema_file(&schema->Id, file);
    DWORD error = w.Failed ? ERROR_NOT_ENOUGH_MEMORY : write_file(folder, file, w.Data, w.Size);
    writer_free(&w);
    return error;
}

static DWORD parse_schema(const BYTE *data, DWORD size, VSCHEMA *out)
{
    memset(out, 0, sizeof(*out));
    READER r = {data, size};
    DWORD version = get32(&r);
    const BYTE *id = take(&r, sizeof(GUID));
    DWORD flags = get32(&r);
    get32(&r);
    if (r.Failed || version != 1)
        return ERROR_INVALID_DATA;
    memcpy(&out->Id, id, sizeof(GUID));
    out->Name = get_text(&r);
    out->HasResource = !(flags & VAULT_SCHEMA_NO_RESOURCE);
    if (out->HasResource)
        get_schema_element(&r, &out->Resource);
    get_schema_element(&r, &out->Identity);
    get_schema_element(&r, &out->Authenticator);
    out->Count = get16(&r);
    out->Properties = VaultAlloc(out->Count * sizeof(VSCHEMA_ELEMENT));
    for (DWORD i = 0; out->Properties && i < out->Count; i++)
        get_schema_element(&r, &out->Properties[i]);
    if (r.Failed || !out->Properties) {
        VaultSchemaFree(out);
        return ERROR_INVALID_DATA;
    }
    return 0;
}

DWORD VaultSchemaRead(const WCHAR *folder, const GUID *id, VSCHEMA *out)
{
    WCHAR file[48];
    schema_file(id, file);
    BYTE *data;
    DWORD size, error = read_file(folder, file, &data, &size);
    if (error)
        return error;
    error = parse_schema(data, size, out);
    VaultFree(data);
    if (!error && memcmp(&out->Id, id, sizeof(GUID))) {
        VaultSchemaFree(out);
        error = ERROR_INVALID_DATA;
    }
    return error;
}

DWORD VaultSchemaDelete(const WCHAR *folder, const GUID *id)
{
    WCHAR file[48], path[MAX_PATH + 64];
    schema_file(id, file);
    path_of(folder, file, path);
    if (DeleteFileW(path))
        return 0;
    DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ERROR_NOT_FOUND : error;
}

/* the names of the files of a folder that end as asked, in the order of windows' maps of them. */
static DWORD list_files(const WCHAR *folder, const WCHAR *ending, WCHAR (**out)[48], DWORD *count)
{
    WCHAR pattern[MAX_PATH + 64];
    wcscpy(pattern, folder);
    wcscat(pattern, L"\\*");
    wcscat(pattern, ending);
    *out = nullptr;
    *count = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    DWORD room = 0, n = 0;
    WCHAR (*names)[48] = nullptr;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || wcslen(fd.cFileName) >= 48)
            continue;
        if (n == room) {
            room = room ? room * 2 : 16;
            WCHAR (*grown)[48] = VaultAlloc(room * sizeof(*grown));
            if (!grown)
                break;
            if (names)
                memcpy(grown, names, n * sizeof(*grown));
            VaultFree(names);
            names = grown;
        }
        wcscpy(names[n++], fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (DWORD i = 1; i < n; i++)
        for (DWORD j = i; j > 0 && _wcsicmp(names[j - 1], names[j]) > 0; j--) {
            WCHAR swap[48];
            wcscpy(swap, names[j]);
            wcscpy(names[j], names[j - 1]);
            wcscpy(names[j - 1], swap);
        }
    *out = names;
    *count = n;
    return 0;
}

DWORD VaultSchemaList(const WCHAR *folder, VSCHEMA **out, DWORD *count)
{
    WCHAR (*names)[48];
    DWORD n;
    *out = nullptr;
    *count = 0;
    DWORD error = list_files(folder, L".vsch", &names, &n);
    VSCHEMA *list = error ? nullptr : VaultAlloc(n * sizeof(VSCHEMA));
    DWORD kept = 0;
    for (DWORD i = 0; list && i < n; i++) {
        BYTE *data;
        DWORD size;
        if (!read_file(folder, names[i], &data, &size)) {
            if (!parse_schema(data, size, &list[kept]))
                kept++;
            VaultFree(data);
        }
    }
    VaultFree(names);
    if (!list)
        return error ? error : ERROR_NOT_ENOUGH_MEMORY;
    for (DWORD i = 1; i < kept; i++)
        for (DWORD j = i; j > 0 && VaultGuidCompare(&list[j - 1].Id, &list[j].Id) > 0; j--) {
            VSCHEMA swap = list[j];
            list[j] = list[j - 1];
            list[j - 1] = swap;
        }
    *out = list;
    *count = kept;
    return 0;
}

/* ------------------------------------------------------------------ credentials */

void VaultCredFree(VCRED *cred)
{
    VaultFree(cred->Name);
    VVALUE *values[] = {&cred->Resource, &cred->Identity, &cred->Authenticator};
    for (int i = 0; i < 3; i++)
        if (values[i]->Data) {
            SecureZeroMemory(values[i]->Data, values[i]->Size);
            VaultFree(values[i]->Data);
        }
    for (DWORD i = 0; cred->Properties && i < cred->Count; i++)
        if (cred->Properties[i].Data) {
            SecureZeroMemory(cred->Properties[i].Data, cred->Properties[i].Size);
            VaultFree(cred->Properties[i].Data);
        }
    VaultFree(cred->Properties);
    memset(cred, 0, sizeof(*cred));
}

/* the name of a string the digest takes: its ascii letters lowered as _wcslwr_s does in the c locale. */
static void digest_value(MimeHashCtx *ctx, const VVALUE *v, const VSCHEMA_ELEMENT *e)
{
    if (!v || !v->Data)
        return;
    if (v->Type != VAULT_STRING || (e->Flags & VAULT_ELEMENT_CASE)) {
        mime_sha1.update(ctx, v->Data, v->Size);
        return;
    }
    for (DWORD i = 0; i + 1 < v->Size; i += 2) {
        WCHAR c = (WCHAR)(v->Data[i] | v->Data[i + 1] << 8);
        if (c >= L'A' && c <= L'Z')
            c += L'a' - L'A';
        BYTE b[2] = {(BYTE)c, (BYTE)(c >> 8)};
        mime_sha1.update(ctx, b, 2);
    }
}

/* ComputeItemDigest: sha 1 of the resource, the identity, the schema and the package, the name of the file. */
DWORD VaultDigest(const VSCHEMA *schema, const VVALUE *resource, const VVALUE *identity, const VPACKAGE *package,
                  WCHAR out[48])
{
    MimeHashCtx ctx;
    BYTE hash[20];
    mime_sha1.init(&ctx);
    if (schema->HasResource)
        digest_value(&ctx, resource, &schema->Resource);
    digest_value(&ctx, identity, &schema->Identity);
    mime_sha1.update(&ctx, &schema->Id, sizeof(GUID));
    if (package && package->Size)
        mime_sha1.update(&ctx, package->Data, package->Size);
    mime_sha1.final(&ctx, hash);
    static const WCHAR digits[] = L"0123456789ABCDEF";
    for (int i = 0; i < 20; i++) {
        out[i * 2] = digits[hash[i] >> 4];
        out[i * 2 + 1] = digits[hash[i] & 15];
    }
    wcscpy(out + 40, L".vcrd");
    return 0;
}

static BOOL fixed_size(DWORD type, DWORD *size)
{
    static const BYTE sizes[] = {1, 2, 2, 4, 4, 8, 16};
    if (type > VAULT_GUID)
        return FALSE;
    *size = sizes[type];
    return TRUE;
}

/* a value as a credential file keeps it: the fixed types as they are, strings and arrays after their size. */
static DWORD put_value(WRITER *w, DWORD type, const BYTE *data, DWORD size)
{
    DWORD fixed;
    if (fixed_size(type, &fixed)) {
        if (size != fixed)
            return ERROR_INVALID_PARAMETER;
        put(w, data, size);
        return 0;
    }
    if (type != VAULT_STRING && type != VAULT_BYTES && type != VAULT_PROTECTED)
        return ERROR_INVALID_PARAMETER;
    put32(w, size);
    put(w, data, size);
    return 0;
}

static BOOL get_value(READER *r, DWORD type, VVALUE *v)
{
    DWORD size;
    if (!fixed_size(type, &size)) {
        if (type != VAULT_STRING && type != VAULT_BYTES && type != VAULT_PROTECTED)
            return FALSE;
        size = get32(r);
    }
    const BYTE *p = take(r, size);
    if (!p)
        return FALSE;
    v->Size = size;
    v->Data = size ? VaultAlloc(size) : nullptr;
    if (size && !v->Data)
        return FALSE;
    if (size)
        memcpy(v->Data, p, size);
    return TRUE;
}

typedef struct DATAMAP {
    WRITER Entries;
    DWORD Count;
} DATAMAP;

/*
 * ValidateAndSetCredentialElement: an element the schema protects goes to the protected data and leaves in the file
 * an empty array, or for an indexed one a zero byte and the aes 128 of the sha 1 of the value.
 */
static DWORD put_element(WRITER *w, DATAMAP *map, const VKEYS *keys, const VSCHEMA_ELEMENT *e, const VVALUE *v)
{
    put32(w, v->Id);
    if (e->Protection == VAULT_CLEAR) {
        put32(w, VAULT_KEPT_CLEAR);
        put32(w, v->Type);
        put32(w, v->Type);
        return put_value(w, v->Type, v->Data, v->Size);
    }
    put32(&map->Entries, v->Id);
    put32(&map->Entries, v->Size);
    put(&map->Entries, v->Data, v->Size);
    map->Count++;
    BOOL indexed = (e->Flags & VAULT_ELEMENT_INDEXED) != 0;
    put32(w, indexed ? VAULT_KEPT_INDEXED : VAULT_KEPT_PROTECTED);
    put32(w, v->Type);
    put32(w, VAULT_PROTECTED);
    if (!indexed) {
        put32(w, 0);
        return 0;
    }
    BYTE hash[20], zero[16] = {};
    sha1(v->Data, v->Size, hash);
    DWORD size = 0;
    BYTE *sealed = cbc_encrypt(keys->Index, sizeof(keys->Index), zero, hash, sizeof(hash), &size);
    if (!sealed)
        return ERROR_NOT_ENOUGH_MEMORY;
    put32(w, size + 1);
    put8(w, 0);
    put(w, sealed, size);
    VaultFree(sealed);
    return 0;
}

static const VSCHEMA_ELEMENT *property_element(const VSCHEMA *schema, DWORD id)
{
    for (DWORD i = 0; i < schema->Count; i++)
        if (schema->Properties[i].Id == id)
            return &schema->Properties[i];
    return nullptr;
}

/* CVaultCredential::SerializeCredential, written at the name of its digest. */
DWORD VaultCredWrite(const WCHAR *folder, const VKEYS *keys, const VSCHEMA *schema, VCRED *cred)
{
    DWORD count = cred->Count + (cred->HasResource ? 3 : 2);
    WRITER w = {}, body = {};
    DATAMAP map = {};
    put32(&map.Entries, 1);
    put32(&map.Entries, 0);
    put32(&map.Entries, 0);
    put(&w, &cred->Schema, sizeof(GUID));
    put32(&w, count);
    put(&w, &cred->Modified, sizeof(FILETIME));
    put32(&w, 0xffffffff);
    put32(&w, cred->Flags & ~0x100u);
    put_text(&w, cred->Name);
    put32(&w, count * 12);
    DWORD head = w.Size + count * 12;
    DWORD error = 0;
    struct {
        const VSCHEMA_ELEMENT *Element;
        const VVALUE *Value;
    } order[3] = {{&schema->Resource, &cred->Resource}, {&schema->Identity, &cred->Identity},
                  {&schema->Authenticator, &cred->Authenticator}};
    DWORD *offsets = VaultAlloc(count * sizeof(DWORD)), k = 0;
    if (!offsets)
        return ERROR_NOT_ENOUGH_MEMORY;
    for (int i = cred->HasResource ? 0 : 1; !error && i < 3; i++) {
        offsets[k++] = head + body.Size;
        error = put_element(&body, &map, keys, order[i].Element, order[i].Value);
    }
    put16(&body, (WORD)cred->Count);
    for (DWORD i = 0; !error && i < cred->Count; i++) {
        offsets[k++] = head + body.Size;
        const VSCHEMA_ELEMENT *e = property_element(schema, cred->Properties[i].Id);
        error = e ? put_element(&body, &map, keys, e, &cred->Properties[i]) : ERROR_INVALID_PARAMETER;
    }
    DWORD ids[3] = {cred->Resource.Id, cred->Identity.Id, cred->Authenticator.Id};
    k = 0;
    for (int i = cred->HasResource ? 0 : 1; i < 3; i++, k++) {
        put32(&w, ids[i]);
        put32(&w, offsets[k]);
        put32(&w, 0);
    }
    for (DWORD i = 0; i < cred->Count; i++, k++) {
        put32(&w, cred->Properties[i].Id);
        put32(&w, offsets[k]);
        put32(&w, 0);
    }
    VaultFree(offsets);
    put(&w, body.Data, body.Size);
    memcpy(map.Entries.Data + 4, &map.Count, 4);
    BYTE iv[16];
    DWORD sealed_size = 0;
    BYTE *sealed = error || map.Entries.Failed || !SystemFunction036(iv, sizeof(iv))
                       ? nullptr
                       : cbc_encrypt(keys->Data, sizeof(keys->Data), iv, map.Entries.Data, map.Entries.Size,
                                     &sealed_size);
    if (!error && !sealed)
        error = ERROR_NOT_ENOUGH_MEMORY;
    put32(&w, 1 + 4 + 16 + sealed_size);
    put8(&w, 1);
    put32(&w, 16);
    put(&w, iv, 16);
    put(&w, sealed, sealed_size);
    VaultFree(sealed);
    put32(&w, 5);
    put32(&w, 0);
    put32(&w, VAULT_BYTES);
    put32(&w, cred->Package.Size);
    put(&w, cred->Package.Data, cred->Package.Size);
    for (DWORD i = 1; i <= 3; i++) {
        put32(&w, i);
        put32(&w, VAULT_STRING);
        put32(&w, 0);
    }
    GUID none = {};
    put32(&w, 4);
    put32(&w, VAULT_GUID);
    put(&w, &none, sizeof(none));
    if (!error && (w.Failed || body.Failed))
        error = ERROR_NOT_ENOUGH_MEMORY;
    if (!error)
        error = write_file(folder, cred->File, w.Data, w.Size);
    writer_free(&w);
    writer_free(&body);
    writer_free(&map.Entries);
    return error;
}

static BOOL get_element(READER *r, VVALUE *v, DWORD *kept)
{
    v->Id = get32(r);
    *kept = get32(r);
    v->Type = get32(r);
    DWORD stored = get32(r);
    if (r->Failed || v->Type >= VAULT_TYPE_LAST || (*kept != VAULT_KEPT_CLEAR && stored != VAULT_PROTECTED))
        return FALSE;
    return get_value(r, stored, v);
}

/* the value of a protected element out of the protected data of the credential. */
static BOOL open_element(VVALUE *v, const BYTE *map, DWORD map_size)
{
    READER r = {map, map_size};
    get32(&r);
    DWORD count = get32(&r);
    get32(&r);
    for (DWORD i = 0; !r.Failed && i < count; i++) {
        DWORD id = get32(&r), size = get32(&r);
        const BYTE *p = take(&r, size);
        if (p && id == v->Id) {
            if (v->Data) {
                SecureZeroMemory(v->Data, v->Size);
                VaultFree(v->Data);
            }
            v->Size = size;
            v->Data = size ? VaultAlloc(size) : nullptr;
            if (size && !v->Data)
                return FALSE;
            if (size)
                memcpy(v->Data, p, size);
            return TRUE;
        }
    }
    return FALSE;
}

/* CVaultFileStore::LoadCredentialFile: the authenticator only when it is asked, as VaultConvertCredential gives it. */
DWORD VaultCredRead(const WCHAR *folder, const VKEYS *keys, const WCHAR *file, BOOL open, VCRED *out)
{
    memset(out, 0, sizeof(*out));
    BYTE *data;
    DWORD size, error = read_file(folder, file, &data, &size);
    if (error)
        return error;
    READER r = {data, size};
    const BYTE *id = take(&r, sizeof(GUID));
    DWORD count = get32(&r);
    const BYTE *modified = take(&r, sizeof(FILETIME));
    get32(&r);
    out->Flags = get32(&r);
    out->Name = get_text(&r);
    DWORD map_size = get32(&r);
    const BYTE *map = take(&r, map_size);
    error = ERROR_INVALID_DATA;
    if (r.Failed || count < 2 || count > 0x10000 || map_size < 12)
        goto done;
    memcpy(&out->Schema, id, sizeof(GUID));
    memcpy(&out->Modified, modified, sizeof(FILETIME));
    wcscpy(out->File, file);
    /* the map lists the resource first when the schema has one. */
    DWORD first;
    memcpy(&first, map, 4);
    out->HasResource = first == VAULT_RESOURCE;
    DWORD kept[3];
    VVALUE *order[3] = {&out->Resource, &out->Identity, &out->Authenticator};
    for (int i = out->HasResource ? 0 : 1; i < 3; i++)
        if (!get_element(&r, order[i], &kept[i]))
            goto done;
    out->HasAuthenticator = TRUE;
    out->Count = get16(&r);
    out->Properties = VaultAlloc(out->Count * sizeof(VVALUE));
    DWORD *prop_kept = VaultAlloc(out->Count * sizeof(DWORD));
    BOOL ok = out->Properties && prop_kept && !r.Failed;
    for (DWORD i = 0; ok && i < out->Count; i++)
        ok = get_element(&r, &out->Properties[i], &prop_kept[i]);
    DWORD blob_size = get32(&r);
    const BYTE *blob = take(&r, blob_size);
    DWORD entries = get32(&r);
    for (DWORD i = 0; ok && !r.Failed && i < entries; i++) {
        DWORD pid = get32(&r), type = get32(&r);
        VVALUE v = {};
        ok = get_value(&r, type, &v);
        if (ok && !pid && type == VAULT_BYTES && v.Size <= sizeof(out->Package.Data)) {
            out->Package.Size = v.Size;
            memcpy(out->Package.Data, v.Data, v.Size);
        }
        VaultFree(v.Data);
    }
    if (!ok || r.Failed || !blob) {
        VaultFree(prop_kept);
        goto done;
    }
    error = 0;
    {
        READER b = {blob, blob_size};
        BYTE with_iv = blob_size ? *take(&b, 1) : 0, iv[16] = {};
        if (with_iv) {
            DWORD iv_size = get32(&b);
            const BYTE *p = take(&b, iv_size);
            if (p && iv_size == 16)
                memcpy(iv, p, 16);
            else
                b.Failed = TRUE;
        }
        DWORD plain_size = 0;
        BYTE *plain = b.Failed ? nullptr
                               : cbc_decrypt(keys->Data, sizeof(keys->Data), iv, b.Data + b.At, b.Size - b.At,
                                             &plain_size);
        if (!plain)
            error = ERROR_INVALID_DATA;
        for (int i = out->HasResource ? 0 : 1; !error && i < 3; i++)
            if (kept[i] != VAULT_KEPT_CLEAR && !open_element(order[i], plain, plain_size))
                error = ERROR_INVALID_DATA;
        for (DWORD i = 0; !error && i < out->Count; i++)
            if (prop_kept[i] != VAULT_KEPT_CLEAR && !open_element(&out->Properties[i], plain, plain_size))
                error = ERROR_INVALID_DATA;
        if (plain) {
            SecureZeroMemory(plain, plain_size);
            VaultFree(plain);
        }
    }
    if (!error && !open) {
        SecureZeroMemory(out->Authenticator.Data, out->Authenticator.Size);
        VaultFree(out->Authenticator.Data);
        out->Authenticator.Data = nullptr, out->Authenticator.Size = 0;
        out->HasAuthenticator = FALSE;
    }
    VaultFree(prop_kept);
done:
    VaultFree(data);
    if (error)
        VaultCredFree(out);
    return error;
}

DWORD VaultCredDelete(const WCHAR *folder, const WCHAR *file)
{
    WCHAR path[MAX_PATH + 64];
    path_of(folder, file, path);
    if (DeleteFileW(path))
        return 0;
    DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ERROR_NOT_FOUND : error;
}

DWORD VaultCredList(const WCHAR *folder, WCHAR (**out)[48], DWORD *count)
{
    return list_files(folder, L".vcrd", out, count);
}
