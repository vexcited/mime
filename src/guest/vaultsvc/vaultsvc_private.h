#ifndef MIME_VAULTSVC_PRIVATE_H
#define MIME_VAULTSVC_PRIVATE_H

#include <mime/win32/winbase.h>
#include <mime/win32/winsvc.h>
#include <mime/win32/rpc.h>
#include <mime/win32/dpapi.h>

WINBASEAPI BOOL WINAPI OpenThreadToken(HANDLE thread, DWORD access, BOOL as_self, PHANDLE token);
WINBASEAPI BOOL WINAPI GetTokenInformation(HANDLE token, DWORD klass, LPVOID info, DWORD length, PDWORD returned);
WINBASEAPI BOOL WINAPI ConvertSidToStringSidW(PSID sid, LPWSTR *text);
BOOLEAN WINAPI SystemFunction036(PVOID buffer, ULONG length);

#define VaultSameGuid(a, b) (!memcmp((a), (b), sizeof(GUID)))

#define VAULT_TOKEN_QUERY 0x0008
#define VAULT_TOKEN_USER 1
#define VAULT_TOKEN_IS_APP_CONTAINER 29
#define VAULT_TOKEN_APP_CONTAINER_SID 31

/* the type of a vault as its policy keeps it, eVaultType of windows. */
enum { VAULT_TYPE_SSO = 1, VAULT_TYPE_CREDMAN = 2, VAULT_TYPE_GLOBAL_SCHEMA = 4 };

/* the properties of a schema file, the first one marks a schema without a resource. */
#define VAULT_SCHEMA_NO_RESOURCE 1

/* the element ids, types and protections of the interface. */
enum { VAULT_RESOURCE = 1, VAULT_IDENTITY = 2, VAULT_AUTHENTICATOR = 3, VAULT_PACKAGE_SID = 5, VAULT_APP_START = 100 };
enum {
    VAULT_BOOLEAN = 0,
    VAULT_SHORT,
    VAULT_USHORT,
    VAULT_INT,
    VAULT_UINT,
    VAULT_DOUBLE,
    VAULT_GUID,
    VAULT_STRING,
    VAULT_BYTES,
    VAULT_TIMESTAMP,
    VAULT_PROTECTED,
    VAULT_ATTRIBUTE_,
    VAULT_SID_,
    VAULT_TYPE_LAST
};
enum { VAULT_PROTECTED_ALWAYS = 0, VAULT_PROTECTED_ROAMING = 1, VAULT_CLEAR = 2 };

/* the flags of a schema element: 4 keeps a digest of the value beside it, 0x10 keeps the case of the name. */
#define VAULT_ELEMENT_INDEXED 0x4
#define VAULT_ELEMENT_CASE 0x10

/* ECredProperties: how a credential file keeps an element. */
enum { VAULT_KEPT_PROTECTED = 0, VAULT_KEPT_CLEAR = 1, VAULT_KEPT_INDEXED = 2 };

typedef struct VSCHEMA_ELEMENT {
    DWORD Id, Type, Protection, Flags;
} VSCHEMA_ELEMENT;

typedef struct VSCHEMA {
    GUID Id;
    WCHAR *Name;
    BOOL HasResource;
    VSCHEMA_ELEMENT Resource, Identity, Authenticator;
    DWORD Count;
    VSCHEMA_ELEMENT *Properties;
} VSCHEMA;

/* a value as the interface has it, flat: a string is its characters with the terminator, a byte array its bytes. */
typedef struct VVALUE {
    DWORD Id, Type, Size;
    BYTE *Data;
} VVALUE;

/* the package sid of a credential, as the files keep it: the authority, the count and the sub authorities. */
typedef struct VPACKAGE {
    DWORD Size;
    BYTE Data[7 + 15 * 4];
} VPACKAGE;

typedef struct VCRED {
    GUID Schema;
    WCHAR *Name;
    FILETIME Modified;
    DWORD Flags;
    BOOL HasResource, HasAuthenticator;
    VVALUE Resource, Identity, Authenticator;
    DWORD Count;
    VVALUE *Properties;
    VPACKAGE Package;
    WCHAR File[48];
} VCRED;

typedef struct VKEYS {
    BYTE Index[16];
    BYTE Data[32];
} VKEYS;

/* the caller of a call, read while the service impersonates it. */
typedef struct VUSER {
    WCHAR Sid[96];
    WCHAR Root[MAX_PATH];
    BOOL Container;
    VPACKAGE Package;
} VUSER;

extern const GUID VaultWebId, VaultCredmanId, VaultGlobalId, VaultDpapiId, VaultWebSchemaId;

void *VaultAlloc(SIZE_T size);
void VaultFree(void *p);
WCHAR *VaultStrDup(const WCHAR *s);
void VaultGuidText(const GUID *id, WCHAR out[37]);

DWORD VaultUser(VUSER *user);
BOOL VaultFolder(const WCHAR *root, const GUID *vault, WCHAR *out);
DWORD VaultGlobalFolder(WCHAR *out);

DWORD VaultOpenStore(const WCHAR *folder, const GUID *vault, const WCHAR *name, DWORD type, VKEYS *keys);

void VaultSchemaFree(VSCHEMA *schema);
const VSCHEMA *VaultBuiltinSchemas(DWORD *count, BOOL credman);
DWORD VaultSchemaCopy(const VSCHEMA *from, VSCHEMA *to);
DWORD VaultSchemaRead(const WCHAR *folder, const GUID *id, VSCHEMA *out);
DWORD VaultSchemaWrite(const WCHAR *folder, const VSCHEMA *schema);
DWORD VaultSchemaDelete(const WCHAR *folder, const GUID *id);
DWORD VaultSchemaList(const WCHAR *folder, VSCHEMA **out, DWORD *count);
int VaultGuidCompare(const GUID *a, const GUID *b);

void VaultCredFree(VCRED *cred);
DWORD VaultDigest(const VSCHEMA *schema, const VVALUE *resource, const VVALUE *identity, const VPACKAGE *package,
                  WCHAR out[48]);
DWORD VaultCredWrite(const WCHAR *folder, const VKEYS *keys, const VSCHEMA *schema, VCRED *cred);
DWORD VaultCredRead(const WCHAR *folder, const VKEYS *keys, const WCHAR *file, BOOL open, VCRED *out);
DWORD VaultCredDelete(const WCHAR *folder, const WCHAR *file);
DWORD VaultCredList(const WCHAR *folder, WCHAR (**out)[48], DWORD *count);

DWORD VaultRpcStart(void);
void VaultRpcStop(void);

#endif
