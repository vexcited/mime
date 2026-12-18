#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/ntrtlsec.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#ifndef STATUS_INVALID_ACCOUNT_NAME
#define STATUS_INVALID_ACCOUNT_NAME ((NTSTATUS)0xC0000062L)
#endif
#ifndef STATUS_USER_EXISTS
#define STATUS_USER_EXISTS ((NTSTATUS)0xC0000063L)
#endif
#ifndef STATUS_NO_SUCH_USER
#define STATUS_NO_SUCH_USER ((NTSTATUS)0xC0000064L)
#endif
#ifndef STATUS_NONE_MAPPED
#define STATUS_NONE_MAPPED ((NTSTATUS)0xC0000073L)
#endif
#ifndef STATUS_SPECIAL_ACCOUNT
#define STATUS_SPECIAL_ACCOUNT ((NTSTATUS)0xC0000124L)
#endif
#ifndef STATUS_NO_SUCH_ALIAS
#define STATUS_NO_SUCH_ALIAS ((NTSTATUS)0xC0000151L)
#endif
#ifndef STATUS_MEMBER_NOT_IN_ALIAS
#define STATUS_MEMBER_NOT_IN_ALIAS ((NTSTATUS)0xC0000153L)
#endif

#define SAMSRV_MAX_HANDLES 128
#define SAMSRV_MAX_USERS 64
#define SAMSRV_MAX_ALIAS_MEMBERS 32
#define SAMSRV_MAX_NAME_CHARS 64

#define SAM_HANDLE_SERVER 1u
#define SAM_HANDLE_DOMAIN 2u
#define SAM_HANDLE_USER 3u
#define SAM_HANDLE_ALIAS 4u

#define SAM_USER_NORMAL_ACCOUNT 0x00000010u
#define SAM_USER_ACCOUNT_DISABLED 0x00000001u
#define SAM_USER_DONT_EXPIRE_PASSWORD 0x00000200u

#define SAM_GROUP_ATTRS 0x00000007u

#define SID_TYPE_USER 1u
#define SID_TYPE_GROUP 2u
#define SID_TYPE_ALIAS 4u
#define SID_TYPE_UNKNOWN 8u

typedef struct SAMPR_ULONG_ARRAY {
  ULONG Count;
  PULONG Element;
} SAMPR_ULONG_ARRAY, *PSAMPR_ULONG_ARRAY;

typedef struct SAMPR_RETURNED_USTRING_ARRAY {
  ULONG Count;
  PUNICODE_STRING Element;
} SAMPR_RETURNED_USTRING_ARRAY, *PSAMPR_RETURNED_USTRING_ARRAY;

typedef struct SAMPR_RID_ENUMERATION {
  ULONG RelativeId;
  UNICODE_STRING Name;
} SAMPR_RID_ENUMERATION;

typedef struct SAMPR_ENUMERATION_BUFFER {
  ULONG EntriesRead;
  SAMPR_RID_ENUMERATION *Buffer;
} SAMPR_ENUMERATION_BUFFER, *PSAMPR_ENUMERATION_BUFFER;

typedef struct SAMPR_GROUP_MEMBERSHIP {
  ULONG RelativeId;
  ULONG Attributes;
} SAMPR_GROUP_MEMBERSHIP;

typedef struct SAMPR_GET_GROUPS_BUFFER {
  ULONG MembershipCount;
  SAMPR_GROUP_MEMBERSHIP *Groups;
} SAMPR_GET_GROUPS_BUFFER, *PSAMPR_GET_GROUPS_BUFFER;

typedef struct SAMPR_SID_INFORMATION {
  PSID SidPointer;
} SAMPR_SID_INFORMATION;

typedef struct SAMPR_PSID_ARRAY {
  ULONG Count;
  SAMPR_SID_INFORMATION *Sids;
} SAMPR_PSID_ARRAY, *PSAMPR_PSID_ARRAY;

typedef struct SAM_SID_AND_ATTRIBUTES_LIST {
  ULONG Count;
  PSID_AND_ATTRIBUTES Sids;
} SAM_SID_AND_ATTRIBUTES_LIST;

typedef struct SAM_CLAIMS_BLOB {
  ULONG Size;
  BYTE *Data;
} SAM_CLAIMS_BLOB;

typedef struct SAM_USER_ACCOUNT {
  BOOLEAN InUse;
  ULONG Rid;
  WCHAR UserName[SAMSRV_MAX_NAME_CHARS];
  WCHAR FullName[SAMSRV_MAX_NAME_CHARS];
  WCHAR AdminComment[SAMSRV_MAX_NAME_CHARS];
  ULONG PrimaryGroupId;
  ULONG UserAccountControl;
  USHORT BadPasswordCount;
  USHORT LogonCount;
  LARGE_INTEGER LastLogon;
  LARGE_INTEGER PasswordLastSet;
} SAM_USER_ACCOUNT;

typedef struct SAM_ALIAS_RECORD {
  ULONG Rid;
  WCHAR Name[SAMSRV_MAX_NAME_CHARS];
  ULONG MemberCount;
  BYTE Members[SAMSRV_MAX_ALIAS_MEMBERS][SECURITY_MAX_SID_SIZE];
  ULONG MemberLens[SAMSRV_MAX_ALIAS_MEMBERS];
} SAM_ALIAS_RECORD;

typedef struct SAM_HANDLE_SLOT {
  BOOLEAN InUse;
  ULONG Type;
  ACCESS_MASK Access;
  ULONG Rid;
  BYTE DomainSid[SECURITY_MAX_SID_SIZE];
  ULONG DomainSidLen;
} SAM_HANDLE_SLOT;

static SRWLOCK g_sam_lock = SRWLOCK_INIT;
static BOOLEAN g_sam_init;
static SAM_HANDLE_SLOT g_handles[SAMSRV_MAX_HANDLES];
static SAM_USER_ACCOUNT g_users[SAMSRV_MAX_USERS];
static SAM_ALIAS_RECORD g_aliases[3];
static ULONG g_next_rid = 1001u;
static ULONG g_sam_capabilities;
static BOOLEAN g_sam_ds_running;
static BOOLEAN g_sam_using_ds_data;
static BOOLEAN g_sam_mixed_domain;
static volatile LONG g_sam_fsmo_epoch;
static volatile LONG g_sam_audit_seq;
static BYTE g_account_domain_sid[SECURITY_MAX_SID_SIZE];
static ULONG g_account_domain_sid_len;
static BYTE g_builtin_domain_sid[SECURITY_MAX_SID_SIZE];

static void make_sid_with_rid(
  const void *dom_sid,
  ULONG rid,
  BYTE out[SECURITY_MAX_SID_SIZE],
  ULONG *out_len
) {
  const SID *dom = (const SID *)dom_sid;
  PISID dst = (PISID)out;
  dst->Revision = SID_REVISION;
  dst->SubAuthorityCount = (UCHAR)(dom->SubAuthorityCount + 1);
  dst->IdentifierAuthority = dom->IdentifierAuthority;
  for (UCHAR i = 0; i < dom->SubAuthorityCount; i++) {
    dst->SubAuthority[i] = dom->SubAuthority[i];
  }
  dst->SubAuthority[dom->SubAuthorityCount] = rid;
  *out_len = 8u + 4u * (ULONG)dst->SubAuthorityCount;
}

static void add_alias_member_locked(
  SAM_ALIAS_RECORD *alias,
  const void *sid,
  ULONG sid_len
) {
  if (alias->MemberCount >= SAMSRV_MAX_ALIAS_MEMBERS || sid_len == 0 ||
      sid_len > SECURITY_MAX_SID_SIZE) {
    return;
  }

  for (ULONG i = 0; i < alias->MemberCount; i++) {
    if (alias->MemberLens[i] == sid_len &&
        memcmp(alias->Members[i], sid, sid_len) == 0) {
      return;
    }
  }

  memcpy(alias->Members[alias->MemberCount], sid, sid_len);
  alias->MemberLens[alias->MemberCount] = sid_len;
  alias->MemberCount++;
}

static void ensure_initialized_locked(void)
{
  if (g_sam_init) {
    return;
  }

  memset(g_users, 0, sizeof(g_users));
  memset(g_aliases, 0, sizeof(g_aliases));

  SID_IDENTIFIER_AUTHORITY nt_auth = {{0, 0, 0, 0, 0, 5}};
  PISID acct = (PISID)g_account_domain_sid;
  RtlInitializeSid(acct, &nt_auth, 4);
  *RtlSubAuthoritySid(acct, 0) = 21u;
  *RtlSubAuthoritySid(acct, 1) = 3623811015u;
  *RtlSubAuthoritySid(acct, 2) = 3361044348u;
  *RtlSubAuthoritySid(acct, 3) = 30300820u;
  g_account_domain_sid_len = RtlLengthSid(acct);

  PISID bi = (PISID)g_builtin_domain_sid;
  RtlInitializeSid(bi, &nt_auth, 1);
  *RtlSubAuthoritySid(bi, 0) = 32u;

  LARGE_INTEGER now = {0};
  NtQuerySystemTime(&now);

  g_users[0].InUse = TRUE;
  g_users[0].Rid = 500u;
  wcscpy(g_users[0].UserName, L"Administrator");
  wcscpy(g_users[0].FullName, L"Administrator");
  g_users[0].PrimaryGroupId = 513u;
  g_users[0].UserAccountControl = SAM_USER_NORMAL_ACCOUNT |
                                  SAM_USER_DONT_EXPIRE_PASSWORD;
  g_users[0].PasswordLastSet = now;

  g_users[1].InUse = TRUE;
  g_users[1].Rid = 501u;
  wcscpy(g_users[1].UserName, L"Guest");
  wcscpy(g_users[1].FullName, L"Guest");
  g_users[1].PrimaryGroupId = 514u;
  g_users[1].UserAccountControl = SAM_USER_NORMAL_ACCOUNT |
                                  SAM_USER_ACCOUNT_DISABLED;
  g_users[1].PasswordLastSet = now;

  g_users[2].InUse = TRUE;
  g_users[2].Rid = 503u;
  wcscpy(g_users[2].UserName, L"DefaultAccount");
  wcscpy(g_users[2].FullName, L"DefaultAccount");
  g_users[2].PrimaryGroupId = 513u;
  g_users[2].UserAccountControl = SAM_USER_NORMAL_ACCOUNT |
                                  SAM_USER_ACCOUNT_DISABLED;
  g_users[2].PasswordLastSet = now;

  g_users[3].InUse = TRUE;
  g_users[3].Rid = 1000u;
  wcscpy(g_users[3].UserName, L"User");
  wcscpy(g_users[3].FullName, L"User");
  g_users[3].PrimaryGroupId = 513u;
  g_users[3].UserAccountControl = SAM_USER_NORMAL_ACCOUNT |
                                  SAM_USER_DONT_EXPIRE_PASSWORD;
  g_users[3].PasswordLastSet = now;

  g_aliases[0].Rid = 544u;
  wcscpy(g_aliases[0].Name, L"Administrators");
  g_aliases[1].Rid = 545u;
  wcscpy(g_aliases[1].Name, L"Users");
  g_aliases[2].Rid = 546u;
  wcscpy(g_aliases[2].Name, L"Guests");

  BYTE sid_buf[SECURITY_MAX_SID_SIZE];
  ULONG sid_len = 0;
  make_sid_with_rid(g_account_domain_sid, 500u, sid_buf, &sid_len);
  add_alias_member_locked(&g_aliases[0], sid_buf, sid_len);

  make_sid_with_rid(g_account_domain_sid, 1000u, sid_buf, &sid_len);
  add_alias_member_locked(&g_aliases[0], sid_buf, sid_len);
  add_alias_member_locked(&g_aliases[1], sid_buf, sid_len);

  make_sid_with_rid(g_account_domain_sid, 501u, sid_buf, &sid_len);
  add_alias_member_locked(&g_aliases[2], sid_buf, sid_len);

  g_sam_init = TRUE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reserved;

  if (reason == DLL_PROCESS_ATTACH) {
    AcquireSRWLockExclusive(&g_sam_lock);
    ensure_initialized_locked();
    ReleaseSRWLockExclusive(&g_sam_lock);
  }

  return TRUE;
}

static PWSTR sam_dup_wstr(PCWSTR src, USHORT *out_bytes, USHORT *out_max)
{
  size_t chars = wcslen(src);
  size_t alloc_bytes = (chars + 1) * sizeof(WCHAR);
  PWSTR dst = (PWSTR)HeapAlloc(GetProcessHeap(), 0, alloc_bytes);
  if (!dst) {
    return nullptr;
  }
  memcpy(dst, src, alloc_bytes);
  if (out_bytes) {
    *out_bytes = (USHORT)(chars * sizeof(WCHAR));
  }
  if (out_max) {
    *out_max = (USHORT)alloc_bytes;
  }
  return dst;
}

static HANDLE alloc_handle_locked(
  ULONG type,
  ACCESS_MASK access,
  const void *dom_sid,
  ULONG dom_sid_len,
  ULONG rid
) {
  for (ULONG i = 0; i < SAMSRV_MAX_HANDLES; i++) {
    if (!g_handles[i].InUse) {
      SAM_HANDLE_SLOT *h = &g_handles[i];
      memset(h, 0, sizeof(*h));
      h->InUse = TRUE;
      h->Type = type;
      h->Access = access;
      h->Rid = rid;
      if (dom_sid && dom_sid_len > 0 && dom_sid_len <= SECURITY_MAX_SID_SIZE) {
        memcpy(h->DomainSid, dom_sid, dom_sid_len);
        h->DomainSidLen = dom_sid_len;
      }
      else {
        memcpy(h->DomainSid, g_account_domain_sid, g_account_domain_sid_len);
        h->DomainSidLen = g_account_domain_sid_len;
      }
      return (HANDLE)(ULONG_PTR)(0x5B000000u + i + 1u);
    }
  }
  return nullptr;
}

static SAM_HANDLE_SLOT *get_handle_locked(HANDLE h, ULONG expected_type)
{
  ULONG_PTR raw = (ULONG_PTR)h;
  if (raw <= 0x5B000000u || raw > 0x5B000000u + SAMSRV_MAX_HANDLES) {
    return nullptr;
  }
  ULONG idx = (ULONG)(raw - 0x5B000000u - 1u);
  if (!g_handles[idx].InUse) {
    return nullptr;
  }
  if (expected_type != 0 && g_handles[idx].Type != expected_type) {
    return nullptr;
  }
  return &g_handles[idx];
}

static SAM_USER_ACCOUNT *find_user_by_rid_locked(ULONG rid)
{
  for (ULONG i = 0; i < SAMSRV_MAX_USERS; i++) {
    if (g_users[i].InUse && g_users[i].Rid == rid) {
      return &g_users[i];
    }
  }
  return nullptr;
}

static SAM_USER_ACCOUNT *find_user_by_name_locked(PCUNICODE_STRING name)
{
  if (!name || !name->Buffer || name->Length == 0) {
    return nullptr;
  }
  WCHAR tmp[SAMSRV_MAX_NAME_CHARS];
  size_t chars = name->Length / sizeof(WCHAR);
  if (chars >= SAMSRV_MAX_NAME_CHARS) {
    return nullptr;
  }
  memcpy(tmp, name->Buffer, chars * sizeof(WCHAR));
  tmp[chars] = 0;

  for (ULONG i = 0; i < SAMSRV_MAX_USERS; i++) {
    if (g_users[i].InUse && _wcsicmp(g_users[i].UserName, tmp) == 0) {
      return &g_users[i];
    }
  }
  return nullptr;
}

static SAM_ALIAS_RECORD *find_alias_by_rid_locked(ULONG rid)
{
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_aliases); i++) {
    if (g_aliases[i].Rid == rid) {
      return &g_aliases[i];
    }
  }
  return nullptr;
}

static SAM_ALIAS_RECORD *find_alias_by_name_locked(PCUNICODE_STRING name)
{
  if (!name || !name->Buffer || name->Length == 0) {
    return nullptr;
  }
  WCHAR tmp[SAMSRV_MAX_NAME_CHARS];
  size_t chars = name->Length / sizeof(WCHAR);
  if (chars >= SAMSRV_MAX_NAME_CHARS) {
    return nullptr;
  }
  memcpy(tmp, name->Buffer, chars * sizeof(WCHAR));
  tmp[chars] = 0;

  for (ULONG i = 0; i < RTL_NUMBER_OF(g_aliases); i++) {
    if (_wcsicmp(g_aliases[i].Name, tmp) == 0) {
      return &g_aliases[i];
    }
  }
  return nullptr;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIInitialize(void)
{
  AcquireSRWLockExclusive(&g_sam_lock);
  ensure_initialized_locked();
  ReleaseSRWLockExclusive(&g_sam_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT void WINAPI SamIUninitialize(void)
{
  AcquireSRWLockExclusive(&g_sam_lock);
  memset(g_handles, 0, sizeof(g_handles));
  g_sam_init = FALSE;
  ReleaseSRWLockExclusive(&g_sam_lock);
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIConnect(
  PUNICODE_STRING server_name,
  PHANDLE server_handle,
  ACCESS_MASK desired_access,
  BOOLEAN trusted_client
) {
  (void)server_name;
  (void)trusted_client;

  if (!server_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  ensure_initialized_locked();
  HANDLE h = alloc_handle_locked(
    SAM_HANDLE_SERVER, desired_access, nullptr, 0, 0
  );
  ReleaseSRWLockExclusive(&g_sam_lock);

  if (!h) {
    *server_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *server_handle = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrCloseHandle(PHANDLE sam_handle)
{
  if (!sam_handle || !*sam_handle) {
    return STATUS_INVALID_HANDLE;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  SAM_HANDLE_SLOT *slot = get_handle_locked(*sam_handle, 0);
  if (!slot) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }
  memset(slot, 0, sizeof(*slot));
  ReleaseSRWLockExclusive(&g_sam_lock);

  *sam_handle = nullptr;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrOpenDomain(
  HANDLE server_handle,
  ACCESS_MASK desired_access,
  PSID domain_id,
  PHANDLE domain_handle
) {
  if (!domain_handle || !domain_id) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG sid_len = RtlLengthSid(domain_id);
  if (sid_len == 0 || sid_len > SECURITY_MAX_SID_SIZE) {
    return STATUS_INVALID_SID;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  ensure_initialized_locked();
  if (!get_handle_locked(server_handle, SAM_HANDLE_SERVER)) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  HANDLE h = alloc_handle_locked(
    SAM_HANDLE_DOMAIN, desired_access, domain_id, sid_len, 0
  );
  ReleaseSRWLockExclusive(&g_sam_lock);

  if (!h) {
    *domain_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *domain_handle = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrOpenUser(
  HANDLE domain_handle,
  ACCESS_MASK desired_access,
  ULONG user_id,
  PHANDLE user_handle
) {
  if (!user_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  ensure_initialized_locked();
  SAM_HANDLE_SLOT *dom = get_handle_locked(domain_handle, SAM_HANDLE_DOMAIN);
  if (!dom) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  if (!find_user_by_rid_locked(user_id)) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_NO_SUCH_USER;
  }

  BYTE dom_sid[SECURITY_MAX_SID_SIZE];
  ULONG dom_len = dom->DomainSidLen;
  memcpy(dom_sid, dom->DomainSid, dom_len);

  HANDLE h = alloc_handle_locked(
    SAM_HANDLE_USER, desired_access, dom_sid, dom_len, user_id
  );
  ReleaseSRWLockExclusive(&g_sam_lock);

  if (!h) {
    *user_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *user_handle = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrCreateUserInDomain(
  HANDLE domain_handle,
  PUNICODE_STRING name,
  ACCESS_MASK desired_access,
  PHANDLE user_handle,
  PULONG relative_id
) {
  if (!name || !name->Buffer || name->Length == 0 || !user_handle ||
      !relative_id) {
    return STATUS_INVALID_PARAMETER;
  }

  size_t chars = name->Length / sizeof(WCHAR);
  if (chars == 0 || chars >= SAMSRV_MAX_NAME_CHARS) {
    return STATUS_INVALID_ACCOUNT_NAME;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  ensure_initialized_locked();
  SAM_HANDLE_SLOT *dom = get_handle_locked(domain_handle, SAM_HANDLE_DOMAIN);
  if (!dom) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  if (find_user_by_name_locked(name)) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_USER_EXISTS;
  }

  SAM_USER_ACCOUNT *slot = nullptr;
  for (ULONG i = 0; i < SAMSRV_MAX_USERS; i++) {
    if (!g_users[i].InUse) {
      slot = &g_users[i];
      break;
    }
  }
  if (!slot) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memset(slot, 0, sizeof(*slot));
  slot->InUse = TRUE;
  slot->Rid = g_next_rid++;
  memcpy(slot->UserName, name->Buffer, chars * sizeof(WCHAR));
  slot->UserName[chars] = 0;
  wcscpy(slot->FullName, slot->UserName);
  slot->PrimaryGroupId = 513u;
  slot->UserAccountControl = SAM_USER_NORMAL_ACCOUNT;
  NtQuerySystemTime(&slot->PasswordLastSet);

  BYTE dom_sid[SECURITY_MAX_SID_SIZE];
  ULONG dom_len = dom->DomainSidLen;
  memcpy(dom_sid, dom->DomainSid, dom_len);

  HANDLE h = alloc_handle_locked(
    SAM_HANDLE_USER, desired_access, dom_sid, dom_len, slot->Rid
  );
  ULONG rid = slot->Rid;
  ReleaseSRWLockExclusive(&g_sam_lock);

  if (!h) {
    *user_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *user_handle = h;
  *relative_id = rid;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrDeleteUser(PHANDLE user_handle)
{
  if (!user_handle || !*user_handle) {
    return STATUS_INVALID_HANDLE;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  SAM_HANDLE_SLOT *slot = get_handle_locked(*user_handle, SAM_HANDLE_USER);
  if (!slot) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  if (slot->Rid < 1000u) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_SPECIAL_ACCOUNT;
  }

  SAM_USER_ACCOUNT *u = find_user_by_rid_locked(slot->Rid);
  if (u) {
    memset(u, 0, sizeof(*u));
  }
  memset(slot, 0, sizeof(*slot));
  ReleaseSRWLockExclusive(&g_sam_lock);

  *user_handle = nullptr;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrEnumerateUsersInDomain2(
  HANDLE domain_handle,
  PULONG enumeration_context,
  ULONG user_account_control,
  PSAMPR_ENUMERATION_BUFFER *buffer,
  ULONG preferred_max_length,
  PULONG count_returned
) {
  (void)preferred_max_length;

  if (!enumeration_context || !buffer || !count_returned) {
    return STATUS_INVALID_PARAMETER;
  }

  *buffer = nullptr;
  *count_returned = 0;

  AcquireSRWLockShared(&g_sam_lock);
  if (!get_handle_locked(domain_handle, SAM_HANDLE_DOMAIN)) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  ULONG start = *enumeration_context;
  ULONG matched[SAMSRV_MAX_USERS];
  ULONG count = 0;
  for (ULONG i = start; i < SAMSRV_MAX_USERS; i++) {
    if (!g_users[i].InUse) {
      continue;
    }
    if (user_account_control != 0 &&
        (g_users[i].UserAccountControl & user_account_control) == 0) {
      continue;
    }
    matched[count++] = i;
  }

  PSAMPR_ENUMERATION_BUFFER out = (PSAMPR_ENUMERATION_BUFFER)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*out)
  );
  if (!out) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  if (count > 0) {
    out->Buffer = (SAMPR_RID_ENUMERATION *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(SAMPR_RID_ENUMERATION)
    );
    if (!out->Buffer) {
      HeapFree(GetProcessHeap(), 0, out);
      ReleaseSRWLockShared(&g_sam_lock);
      return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (ULONG j = 0; j < count; j++) {
      SAM_USER_ACCOUNT *u = &g_users[matched[j]];
      out->Buffer[j].RelativeId = u->Rid;
      out->Buffer[j].Name.Buffer = sam_dup_wstr(
        u->UserName, &out->Buffer[j].Name.Length,
        &out->Buffer[j].Name.MaximumLength
      );
    }
    out->EntriesRead = count;
  }

  ReleaseSRWLockShared(&g_sam_lock);

  *enumeration_context = SAMSRV_MAX_USERS;
  *buffer = out;
  *count_returned = count;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrOpenAlias(
  HANDLE domain_handle,
  ACCESS_MASK desired_access,
  ULONG alias_id,
  PHANDLE alias_handle
) {
  if (!alias_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  ensure_initialized_locked();
  SAM_HANDLE_SLOT *dom = get_handle_locked(domain_handle, SAM_HANDLE_DOMAIN);
  if (!dom) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  if (!find_alias_by_rid_locked(alias_id)) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_NO_SUCH_ALIAS;
  }

  BYTE dom_sid[SECURITY_MAX_SID_SIZE];
  ULONG dom_len = dom->DomainSidLen;
  memcpy(dom_sid, dom->DomainSid, dom_len);

  HANDLE h = alloc_handle_locked(
    SAM_HANDLE_ALIAS, desired_access, dom_sid, dom_len, alias_id
  );
  ReleaseSRWLockExclusive(&g_sam_lock);

  if (!h) {
    *alias_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *alias_handle = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrAddMemberToAlias(
  HANDLE alias_handle,
  PSID member_id
) {
  if (!member_id) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG sid_len = RtlLengthSid(member_id);
  if (sid_len == 0 || sid_len > SECURITY_MAX_SID_SIZE) {
    return STATUS_INVALID_SID;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  SAM_HANDLE_SLOT *slot = get_handle_locked(alias_handle, SAM_HANDLE_ALIAS);
  if (!slot) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  SAM_ALIAS_RECORD *alias = find_alias_by_rid_locked(slot->Rid);
  if (!alias) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_NO_SUCH_ALIAS;
  }

  add_alias_member_locked(alias, member_id, sid_len);
  ReleaseSRWLockExclusive(&g_sam_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrRemoveMemberFromAlias(
  HANDLE alias_handle,
  PSID member_id
) {
  if (!member_id) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG sid_len = RtlLengthSid(member_id);
  if (sid_len == 0 || sid_len > SECURITY_MAX_SID_SIZE) {
    return STATUS_INVALID_SID;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  SAM_HANDLE_SLOT *slot = get_handle_locked(alias_handle, SAM_HANDLE_ALIAS);
  if (!slot) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  SAM_ALIAS_RECORD *alias = find_alias_by_rid_locked(slot->Rid);
  if (!alias) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_NO_SUCH_ALIAS;
  }

  for (ULONG i = 0; i < alias->MemberCount; i++) {
    if (alias->MemberLens[i] == sid_len &&
        memcmp(alias->Members[i], member_id, sid_len) == 0) {
      ULONG last = alias->MemberCount - 1;
      if (i != last) {
        memcpy(
          alias->Members[i], alias->Members[last], alias->MemberLens[last]
        );
        alias->MemberLens[i] = alias->MemberLens[last];
      }
      alias->MemberCount--;
      ReleaseSRWLockExclusive(&g_sam_lock);
      return STATUS_SUCCESS;
    }
  }

  ReleaseSRWLockExclusive(&g_sam_lock);
  return STATUS_MEMBER_NOT_IN_ALIAS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrGetGroupsForUser(
  HANDLE user_handle,
  PSAMPR_GET_GROUPS_BUFFER *groups
) {
  if (!groups) {
    return STATUS_INVALID_PARAMETER;
  }

  *groups = nullptr;
  AcquireSRWLockShared(&g_sam_lock);
  SAM_HANDLE_SLOT *slot = get_handle_locked(user_handle, SAM_HANDLE_USER);
  if (!slot) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  SAM_USER_ACCOUNT *u = find_user_by_rid_locked(slot->Rid);
  ULONG pg = u ? u->PrimaryGroupId : 513u;
  ReleaseSRWLockShared(&g_sam_lock);

  PSAMPR_GET_GROUPS_BUFFER out = (PSAMPR_GET_GROUPS_BUFFER)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*out)
  );
  SAMPR_GROUP_MEMBERSHIP *arr = (SAMPR_GROUP_MEMBERSHIP *)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*arr)
  );
  if (!out || !arr) {
    if (out) {
      HeapFree(GetProcessHeap(), 0, out);
    }
    if (arr) {
      HeapFree(GetProcessHeap(), 0, arr);
    }
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  arr[0].RelativeId = pg;
  arr[0].Attributes = SAM_GROUP_ATTRS;
  out->MembershipCount = 1;
  out->Groups = arr;
  *groups = out;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIGetAliasMembership(
  HANDLE domain_handle,
  PSAMPR_PSID_ARRAY passed_sids,
  PSAMPR_ULONG_ARRAY membership
) {
  if (!membership) {
    return STATUS_INVALID_PARAMETER;
  }

  membership->Count = 0;
  membership->Element = nullptr;

  AcquireSRWLockShared(&g_sam_lock);
  SAM_HANDLE_SLOT *dom = get_handle_locked(domain_handle, SAM_HANDLE_DOMAIN);
  if (!dom) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  if (!passed_sids || passed_sids->Count == 0 || !passed_sids->Sids) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_SUCCESS;
  }

  ULONG found[3];
  ULONG n = 0;
  for (ULONG a = 0; a < RTL_NUMBER_OF(g_aliases); a++) {
    BOOLEAN hit = FALSE;
    for (ULONG s = 0; s < passed_sids->Count && !hit; s++) {
      PSID cand = passed_sids->Sids[s].SidPointer;
      if (!cand) {
        continue;
      }
      ULONG cand_len = RtlLengthSid(cand);
      for (ULONG m = 0; m < g_aliases[a].MemberCount; m++) {
        if (g_aliases[a].MemberLens[m] == cand_len &&
            memcmp(g_aliases[a].Members[m], cand, cand_len) == 0) {
          hit = TRUE;
          break;
        }
      }
    }
    if (hit) {
      found[n++] = g_aliases[a].Rid;
    }
  }
  ReleaseSRWLockShared(&g_sam_lock);

  if (n > 0) {
    PULONG arr = (PULONG)HeapAlloc(GetProcessHeap(), 0, n * sizeof(ULONG));
    if (!arr) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(arr, found, n * sizeof(ULONG));
    membership->Count = n;
    membership->Element = arr;
  }
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIGetResourceGroupMembershipsTransitive(
  HANDLE domain_handle,
  PSAMPR_PSID_ARRAY passed_sids,
  ULONG flags,
  PSAMPR_PSID_ARRAY out_groups
) {
  (void)domain_handle;
  (void)passed_sids;
  (void)flags;

  if (!out_groups) {
    return STATUS_INVALID_PARAMETER;
  }

  out_groups->Count = 0;
  out_groups->Sids = nullptr;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrRidToSid(
  HANDLE object_handle,
  ULONG rid,
  PSID *sid
) {
  if (!sid) {
    return STATUS_INVALID_PARAMETER;
  }

  *sid = nullptr;
  AcquireSRWLockShared(&g_sam_lock);
  SAM_HANDLE_SLOT *slot = get_handle_locked(object_handle, 0);
  if (!slot) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  BYTE buf[SECURITY_MAX_SID_SIZE];
  ULONG len = 0;
  make_sid_with_rid(slot->DomainSid, rid, buf, &len);
  ReleaseSRWLockShared(&g_sam_lock);

  PSID out = HeapAlloc(GetProcessHeap(), 0, len);
  if (!out) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memcpy(out, buf, len);
  *sid = out;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrLookupIdsInDomain(
  HANDLE domain_handle,
  ULONG count,
  PULONG relative_ids,
  PSAMPR_RETURNED_USTRING_ARRAY names,
  PSAMPR_ULONG_ARRAY uses
) {
  if (!names || !uses) {
    return STATUS_INVALID_PARAMETER;
  }

  names->Count = 0;
  names->Element = nullptr;
  uses->Count = 0;
  uses->Element = nullptr;

  if (count == 0 || !relative_ids) {
    return STATUS_SUCCESS;
  }

  AcquireSRWLockShared(&g_sam_lock);
  if (!get_handle_locked(domain_handle, SAM_HANDLE_DOMAIN)) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  PUNICODE_STRING out_names = (PUNICODE_STRING)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(UNICODE_STRING)
  );
  PULONG out_uses = (PULONG)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(ULONG)
  );
  if (!out_names || !out_uses) {
    if (out_names) {
      HeapFree(GetProcessHeap(), 0, out_names);
    }
    if (out_uses) {
      HeapFree(GetProcessHeap(), 0, out_uses);
    }
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG mapped = 0;
  for (ULONG i = 0; i < count; i++) {
    SAM_USER_ACCOUNT *u = find_user_by_rid_locked(relative_ids[i]);
    if (u) {
      out_names[i].Buffer = sam_dup_wstr(
        u->UserName, &out_names[i].Length, &out_names[i].MaximumLength
      );
      out_uses[i] = SID_TYPE_USER;
      mapped++;
      continue;
    }

    SAM_ALIAS_RECORD *a = find_alias_by_rid_locked(relative_ids[i]);
    if (a) {
      out_names[i].Buffer = sam_dup_wstr(
        a->Name, &out_names[i].Length, &out_names[i].MaximumLength
      );
      out_uses[i] = SID_TYPE_ALIAS;
      mapped++;
      continue;
    }

    if (relative_ids[i] == 513u) {
      out_names[i].Buffer = sam_dup_wstr(
        L"None", &out_names[i].Length, &out_names[i].MaximumLength
      );
      out_uses[i] = SID_TYPE_GROUP;
      mapped++;
    }
    else {
      out_uses[i] = SID_TYPE_UNKNOWN;
    }
  }
  ReleaseSRWLockShared(&g_sam_lock);

  names->Count = count;
  names->Element = out_names;
  uses->Count = count;
  uses->Element = out_uses;

  if (mapped == 0) {
    return STATUS_NONE_MAPPED;
  }
  if (mapped < count) {
    return STATUS_SOME_NOT_MAPPED;
  }
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrLookupNamesInDomain2(
  HANDLE domain_handle,
  ULONG count,
  PUNICODE_STRING names,
  PSAMPR_ULONG_ARRAY relative_ids,
  PSAMPR_ULONG_ARRAY uses
) {
  if (!relative_ids || !uses) {
    return STATUS_INVALID_PARAMETER;
  }

  relative_ids->Count = 0;
  relative_ids->Element = nullptr;
  uses->Count = 0;
  uses->Element = nullptr;

  if (count == 0 || !names) {
    return STATUS_SUCCESS;
  }

  AcquireSRWLockShared(&g_sam_lock);
  if (!get_handle_locked(domain_handle, SAM_HANDLE_DOMAIN)) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  PULONG out_rids = (PULONG)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(ULONG)
  );
  PULONG out_uses = (PULONG)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(ULONG)
  );
  if (!out_rids || !out_uses) {
    if (out_rids) {
      HeapFree(GetProcessHeap(), 0, out_rids);
    }
    if (out_uses) {
      HeapFree(GetProcessHeap(), 0, out_uses);
    }
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG mapped = 0;
  for (ULONG i = 0; i < count; i++) {
    SAM_USER_ACCOUNT *u = find_user_by_name_locked(&names[i]);
    if (u) {
      out_rids[i] = u->Rid;
      out_uses[i] = SID_TYPE_USER;
      mapped++;
      continue;
    }

    SAM_ALIAS_RECORD *a = find_alias_by_name_locked(&names[i]);
    if (a) {
      out_rids[i] = a->Rid;
      out_uses[i] = SID_TYPE_ALIAS;
      mapped++;
      continue;
    }

    out_rids[i] = 0;
    out_uses[i] = SID_TYPE_UNKNOWN;
  }
  ReleaseSRWLockShared(&g_sam_lock);

  relative_ids->Count = count;
  relative_ids->Element = out_rids;
  uses->Count = count;
  uses->Element = out_uses;

  if (mapped == 0) {
    return STATUS_NONE_MAPPED;
  }
  if (mapped < count) {
    return STATUS_SOME_NOT_MAPPED;
  }
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamILookupNamesBySid(
  HANDLE domain_handle,
  ULONG flags,
  PSAMPR_PSID_ARRAY sids,
  PVOID out_info
) {
  (void)flags;

  if (!sids || !out_info) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_sam_lock);
  BOOLEAN valid = (domain_handle == nullptr ||
                   get_handle_locked(domain_handle, 0) != nullptr);
  ReleaseSRWLockShared(&g_sam_lock);
  if (!valid) {
    return STATUS_INVALID_HANDLE;
  }

  *(PVOID *)out_info = nullptr;
  return STATUS_NONE_MAPPED;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamILookupSidsByName(
  HANDLE domain_handle,
  ULONG flags,
  ULONG count,
  PUNICODE_STRING names,
  PVOID out_info
) {
  (void)flags;

  if ((count > 0 && !names) || !out_info) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_sam_lock);
  BOOLEAN valid = (domain_handle == nullptr ||
                   get_handle_locked(domain_handle, 0) != nullptr);
  ReleaseSRWLockShared(&g_sam_lock);
  if (!valid) {
    return STATUS_INVALID_HANDLE;
  }

  *(PVOID *)out_info = nullptr;
  return STATUS_NONE_MAPPED;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrQueryInformationUser(
  HANDLE user_handle,
  ULONG info_class,
  PVOID *buffer
) {
  if (!buffer) {
    return STATUS_INVALID_PARAMETER;
  }

  *buffer = nullptr;
  AcquireSRWLockShared(&g_sam_lock);
  SAM_HANDLE_SLOT *slot = get_handle_locked(user_handle, SAM_HANDLE_USER);
  if (!slot) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  SAM_USER_ACCOUNT *u = find_user_by_rid_locked(slot->Rid);
  if (!u) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_NO_SUCH_USER;
  }

  SAM_USER_ACCOUNT copy = *u;
  ReleaseSRWLockShared(&g_sam_lock);

  BYTE *buf = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 256);
  if (!buf) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  if (info_class == 9u) {
    *(ULONG *)buf = copy.PrimaryGroupId;
  }
  else if (info_class == 16u) {
    *(ULONG *)buf = copy.UserAccountControl;
  }
  else if (info_class == 7u || info_class == 8u) {
    PUNICODE_STRING us = (PUNICODE_STRING)buf;
    PCWSTR src = (info_class == 7u) ? copy.UserName : copy.FullName;
    us->Buffer = sam_dup_wstr(src, &us->Length, &us->MaximumLength);
  }
  else {
    PUNICODE_STRING us = (PUNICODE_STRING)buf;
    us[0].Buffer = sam_dup_wstr(
      copy.UserName, &us[0].Length, &us[0].MaximumLength
    );
    us[1].Buffer = sam_dup_wstr(
      copy.FullName, &us[1].Length, &us[1].MaximumLength
    );
  }

  *buffer = buf;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrSetInformationUser(
  HANDLE user_handle,
  ULONG info_class,
  PVOID buffer
) {
  if (!buffer) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  SAM_HANDLE_SLOT *slot = get_handle_locked(user_handle, SAM_HANDLE_USER);
  if (!slot) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  SAM_USER_ACCOUNT *u = find_user_by_rid_locked(slot->Rid);
  if (!u) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_NO_SUCH_USER;
  }

  if (info_class == 8u) {
    PCUNICODE_STRING full = (PCUNICODE_STRING)buffer;
    if (full->Buffer && full->Length > 0) {
      size_t chars = full->Length / sizeof(WCHAR);
      if (chars >= SAMSRV_MAX_NAME_CHARS) {
        chars = SAMSRV_MAX_NAME_CHARS - 1;
      }
      memcpy(u->FullName, full->Buffer, chars * sizeof(WCHAR));
      u->FullName[chars] = 0;
    }
  }
  else if (info_class == 9u) {
    u->PrimaryGroupId = *(const ULONG *)buffer;
  }
  else if (info_class == 16u) {
    u->UserAccountControl = *(const ULONG *)buffer;
  }

  ReleaseSRWLockExclusive(&g_sam_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrQuerySecurityObject(
  HANDLE object_handle,
  SECURITY_INFORMATION security_information,
  PVOID *security_descriptor
) {
  (void)security_information;

  if (!security_descriptor) {
    return STATUS_INVALID_PARAMETER;
  }

  *security_descriptor = nullptr;
  AcquireSRWLockShared(&g_sam_lock);
  if (!get_handle_locked(object_handle, 0)) {
    ReleaseSRWLockShared(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }
  ReleaseSRWLockShared(&g_sam_lock);

  typedef struct SAMPR_SR_SECURITY_DESCRIPTOR {
    ULONG Length;
    BYTE *SecurityDescriptor;
  } SAMPR_SR_SECURITY_DESCRIPTOR;

  SAMPR_SR_SECURITY_DESCRIPTOR *out = (SAMPR_SR_SECURITY_DESCRIPTOR *)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*out)
  );
  if (!out) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG sd_len = sizeof(SECURITY_DESCRIPTOR_RELATIVE);
  BYTE *sd = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sd_len);
  if (!sd) {
    HeapFree(GetProcessHeap(), 0, out);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  SECURITY_DESCRIPTOR_RELATIVE *rel = (SECURITY_DESCRIPTOR_RELATIVE *)sd;
  rel->Revision = SECURITY_DESCRIPTOR_REVISION;
  rel->Control = 0x8000u;
  out->Length = sd_len;
  out->SecurityDescriptor = sd;

  *security_descriptor = out;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIGetUserLogonInformation(
  HANDLE domain_handle,
  ULONG flags,
  PUNICODE_STRING account_name,
  PVOID *user_info,
  PVOID *groups,
  PHANDLE user_handle
) {
  (void)flags;

  if (!account_name || !user_info) {
    return STATUS_INVALID_PARAMETER;
  }

  *user_info = nullptr;
  if (groups) {
    *groups = nullptr;
  }
  if (user_handle) {
    *user_handle = nullptr;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  SAM_HANDLE_SLOT *dom = get_handle_locked(domain_handle, SAM_HANDLE_DOMAIN);
  if (!dom) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }

  SAM_USER_ACCOUNT *u = find_user_by_name_locked(account_name);
  if (!u) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_NO_SUCH_USER;
  }

  BYTE dom_sid[SECURITY_MAX_SID_SIZE];
  ULONG dom_len = dom->DomainSidLen;
  memcpy(dom_sid, dom->DomainSid, dom_len);
  ULONG rid = u->Rid;
  SAM_USER_ACCOUNT copy = *u;
  HANDLE h = nullptr;
  if (user_handle) {
    h = alloc_handle_locked(SAM_HANDLE_USER, 0xF07FFu, dom_sid, dom_len, rid);
  }
  ReleaseSRWLockExclusive(&g_sam_lock);

  BYTE *info = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 320);
  if (!info) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  PUNICODE_STRING name_out = (PUNICODE_STRING)(info + 0x20);
  name_out->Buffer = sam_dup_wstr(
    copy.UserName, &name_out->Length, &name_out->MaximumLength
  );
  *(ULONG *)(info + 0x110) = copy.Rid;

  *user_info = info;
  if (user_handle) {
    *user_handle = h;
  }
  if (groups && h) {
    SamrGetGroupsForUser(h, (PSAMPR_GET_GROUPS_BUFFER *)groups);
  }
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIGetUserLogonInformation2(
  HANDLE domain_handle,
  ULONG flags,
  PUNICODE_STRING account_name,
  ULONG extended_flags,
  ULONG desired_access,
  PVOID reserved,
  PVOID *user_info,
  PVOID *groups,
  PHANDLE user_handle
) {
  (void)extended_flags;
  (void)desired_access;
  (void)reserved;

  return SamIGetUserLogonInformation(
    domain_handle, flags, account_name, user_info, groups, user_handle
  );
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIAccountRestrictions(
  HANDLE user_handle,
  PUNICODE_STRING logon_workstation,
  PUNICODE_STRING workstations,
  PVOID logon_hours,
  PLARGE_INTEGER logoff_time,
  PLARGE_INTEGER kickoff_time
) {
  (void)user_handle;
  (void)logon_workstation;
  (void)workstations;
  (void)logon_hours;

  if (logoff_time) {
    logoff_time->QuadPart = 0x7FFFFFFFFFFFFFFFLL;
  }
  if (kickoff_time) {
    kickoff_time->QuadPart = 0x7FFFFFFFFFFFFFFFLL;
  }
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIUpdateLogonStatistics(
  HANDLE user_handle,
  PVOID logon_stats
) {
  (void)logon_stats;

  AcquireSRWLockExclusive(&g_sam_lock);
  SAM_HANDLE_SLOT *slot = get_handle_locked(user_handle, SAM_HANDLE_USER);
  if (slot) {
    SAM_USER_ACCOUNT *u = find_user_by_rid_locked(slot->Rid);
    if (u) {
      u->LogonCount++;
      NtQuerySystemTime(&u->LastLogon);
    }
  }
  ReleaseSRWLockExclusive(&g_sam_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIScorePassword(
  PCUNICODE_STRING password,
  PULONG score
) {
  if (!score) {
    return STATUS_INVALID_PARAMETER;
  }

  *score = 0;
  if (!password || !password->Buffer || password->Length == 0) {
    return STATUS_SUCCESS;
  }

  ULONG len = password->Length / sizeof(WCHAR);
  BOOLEAN has_upper = FALSE, has_lower = FALSE;
  BOOLEAN has_digit = FALSE, has_sym = FALSE;
  for (ULONG i = 0; i < len; i++) {
    WCHAR ch = password->Buffer[i];
    if (ch >= L'A' && ch <= L'Z') {
      has_upper = TRUE;
    }
    else if (ch >= L'a' && ch <= L'z') {
      has_lower = TRUE;
    }
    else if (ch >= L'0' && ch <= L'9') {
      has_digit = TRUE;
    }
    else {
      has_sym = TRUE;
    }
  }

  ULONG classes = (ULONG)has_upper + (ULONG)has_lower +
                  (ULONG)has_digit + (ULONG)has_sym;
  ULONG pts = len * 4u + classes * 15u;
  if (pts > 100u) {
    pts = 100u;
  }
  *score = pts;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIValidateAccountName(
  PCUNICODE_STRING account_name,
  ULONG flags
) {
  (void)flags;

  if (!account_name || !account_name->Buffer || account_name->Length == 0) {
    return STATUS_INVALID_ACCOUNT_NAME;
  }

  ULONG len = account_name->Length / sizeof(WCHAR);
  if (len == 0 || len > 20u) {
    return STATUS_INVALID_ACCOUNT_NAME;
  }

  static const WCHAR invalid[] = L"\"/\\[]:;|=,+*?<>";
  for (ULONG i = 0; i < len; i++) {
    WCHAR ch = account_name->Buffer[i];
    if (ch < 0x20 || wcschr(invalid, ch)) {
      return STATUS_INVALID_ACCOUNT_NAME;
    }
  }
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamrValidatePassword(
  HANDLE server_handle,
  ULONG validation_type,
  PVOID input_arg,
  PVOID *output_arg
) {
  (void)server_handle;
  (void)validation_type;
  (void)input_arg;

  if (!output_arg) {
    return STATUS_INVALID_PARAMETER;
  }

  BYTE *out = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 64);
  if (!out) {
    *output_arg = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *output_arg = out;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamISetPasswordForeignUser2(
  HANDLE server_handle,
  ULONG flags,
  PCUNICODE_STRING domain_name,
  PCUNICODE_STRING user_name,
  PCUNICODE_STRING password,
  PVOID reserved1,
  PVOID reserved2
) {
  (void)flags;
  (void)domain_name;
  (void)reserved1;
  (void)reserved2;

  if (!user_name || !user_name->Buffer || !password) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  if (server_handle && !get_handle_locked(server_handle, 0)) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }
  SAM_USER_ACCOUNT *u = find_user_by_name_locked(user_name);
  if (u) {
    NtQuerySystemTime(&u->PasswordLastSet);
  }
  ReleaseSRWLockExclusive(&g_sam_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIIsSetupInProgress(BOOLEAN *in_progress)
{
  if (!in_progress) {
    return STATUS_INVALID_PARAMETER;
  }
  *in_progress = FALSE;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIIsExtendedSidMode(BOOLEAN *extended)
{
  if (!extended) {
    return STATUS_INVALID_PARAMETER;
  }
  *extended = FALSE;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT ULONG WINAPI SamIQueryCapabilities(void)
{
  AcquireSRWLockShared(&g_sam_lock);
  ULONG caps = g_sam_capabilities;
  ReleaseSRWLockShared(&g_sam_lock);
  return caps;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIQueryServerRole(
  HANDLE domain_handle,
  PULONG server_role
) {
  (void)domain_handle;

  if (!server_role) {
    return STATUS_INVALID_PARAMETER;
  }
  *server_role = 3u;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT BOOLEAN WINAPI SamIMixedDomain(HANDLE domain_handle)
{
  AcquireSRWLockShared(&g_sam_lock);
  BOOLEAN mixed = FALSE;
  if (!domain_handle || get_handle_locked(domain_handle, 0) != nullptr) {
    mixed = g_sam_mixed_domain;
  }
  ReleaseSRWLockShared(&g_sam_lock);
  return mixed;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIMixedDomain2(
  HANDLE domain_handle,
  BOOLEAN *mixed_domain
) {
  (void)domain_handle;

  if (!mixed_domain) {
    return STATUS_INVALID_PARAMETER;
  }
  *mixed_domain = FALSE;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIDoFSMORoleChange(HANDLE domain_handle)
{
  AcquireSRWLockExclusive(&g_sam_lock);
  if (domain_handle && !get_handle_locked(domain_handle, 0)) {
    ReleaseSRWLockExclusive(&g_sam_lock);
    return STATUS_INVALID_HANDLE;
  }
  InterlockedIncrement(&g_sam_fsmo_epoch);
  ReleaseSRWLockExclusive(&g_sam_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamISetAuditingInformation(PVOID audit_info)
{
  if (!audit_info) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_sam_lock);
  InterlockedIncrement(&g_sam_audit_seq);
  ReleaseSRWLockExclusive(&g_sam_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIQueryRealmList(
  ULONG flags,
  PSAMPR_RETURNED_USTRING_ARRAY realms
) {
  (void)flags;

  if (!realms) {
    return STATUS_INVALID_PARAMETER;
  }
  realms->Count = 0;
  realms->Element = nullptr;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT BOOLEAN WINAPI SampDsIsRunning(void)
{
  AcquireSRWLockShared(&g_sam_lock);
  BOOLEAN running = g_sam_init && g_sam_ds_running;
  ReleaseSRWLockShared(&g_sam_lock);
  return running;
}

DECLSPEC_EXPORT BOOLEAN WINAPI SampUsingDsData(void)
{
  AcquireSRWLockShared(&g_sam_lock);
  BOOLEAN using_ds = g_sam_init && g_sam_using_ds_data;
  ReleaseSRWLockShared(&g_sam_lock);
  return using_ds;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIConvertSecurityAttributesToClaimsBlob(
  PVOID sec_attrs,
  ULONG flags,
  SAM_CLAIMS_BLOB **claims_blob
) {
  (void)sec_attrs;
  (void)flags;

  if (!claims_blob) {
    return STATUS_INVALID_PARAMETER;
  }
  *claims_blob = nullptr;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamIDecodeClaimsBlob(
  SAM_CLAIMS_BLOB *claims_blob,
  ULONG flags,
  PVOID *sec_attrs
) {
  (void)claims_blob;
  (void)flags;

  if (!sec_attrs) {
    return STATUS_INVALID_PARAMETER;
  }
  *sec_attrs = nullptr;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamITransformClaims(
  PSID domain_sid,
  PVOID input_claims,
  BOOLEAN incoming,
  ULONG flags,
  PVOID policy,
  PVOID *output_claims
) {
  (void)domain_sid;
  (void)input_claims;
  (void)incoming;
  (void)flags;
  (void)policy;

  if (output_claims) {
    *output_claims = nullptr;
  }
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT void WINAPI SamIFreeVoid(PVOID ptr)
{
  if (ptr) {
    HeapFree(GetProcessHeap(), 0, ptr);
  }
}

DECLSPEC_EXPORT void WINAPI SamIFreeClaimsBlob(SAM_CLAIMS_BLOB *blob)
{
  if (!blob) {
    return;
  }
  if (blob->Data) {
    HeapFree(GetProcessHeap(), 0, blob->Data);
    blob->Data = nullptr;
  }
  HeapFree(GetProcessHeap(), 0, blob);
}

DECLSPEC_EXPORT void WINAPI SamIFreeSecurityAttributesInfo(PVOID info)
{
  if (info) {
    HeapFree(GetProcessHeap(), 0, info);
  }
}

DECLSPEC_EXPORT void WINAPI SamIFreeSidArray(PSAMPR_PSID_ARRAY sid_array)
{
  if (!sid_array) {
    return;
  }
  if (sid_array->Sids) {
    for (ULONG i = 0; i < sid_array->Count; i++) {
      if (sid_array->Sids[i].SidPointer) {
        HeapFree(GetProcessHeap(), 0, sid_array->Sids[i].SidPointer);
      }
    }
    HeapFree(GetProcessHeap(), 0, sid_array->Sids);
    sid_array->Sids = nullptr;
  }
  sid_array->Count = 0;
}

DECLSPEC_EXPORT void WINAPI SamIFreeSidAndAttributesList(
  SAM_SID_AND_ATTRIBUTES_LIST *list
) {
  if (!list) {
    return;
  }
  if (list->Sids) {
    for (ULONG i = 0; i < list->Count; i++) {
      if (list->Sids[i].Sid) {
        HeapFree(GetProcessHeap(), 0, list->Sids[i].Sid);
      }
    }
    HeapFree(GetProcessHeap(), 0, list->Sids);
    list->Sids = nullptr;
  }
  list->Count = 0;
}

DECLSPEC_EXPORT void WINAPI SamIFree_SAMPR_ULONG_ARRAY(
  PSAMPR_ULONG_ARRAY arr
) {
  if (!arr) {
    return;
  }
  if (arr->Element) {
    HeapFree(GetProcessHeap(), 0, arr->Element);
    arr->Element = nullptr;
  }
  arr->Count = 0;
}

DECLSPEC_EXPORT void WINAPI SamIFree_SAMPR_RETURNED_USTRING_ARRAY(
  PSAMPR_RETURNED_USTRING_ARRAY arr
) {
  if (!arr) {
    return;
  }
  if (arr->Element) {
    for (ULONG i = 0; i < arr->Count; i++) {
      if (arr->Element[i].Buffer) {
        HeapFree(GetProcessHeap(), 0, arr->Element[i].Buffer);
      }
    }
    HeapFree(GetProcessHeap(), 0, arr->Element);
    arr->Element = nullptr;
  }
  arr->Count = 0;
}

DECLSPEC_EXPORT void WINAPI SamIFreeRealmList(
  PSAMPR_RETURNED_USTRING_ARRAY realms
) {
  SamIFree_SAMPR_RETURNED_USTRING_ARRAY(realms);
}

DECLSPEC_EXPORT void WINAPI SamIFreeLookupNamesInfo(PVOID info)
{
  if (!info) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, info);
}

DECLSPEC_EXPORT void WINAPI SamIFreeLookupSidsInfo(PVOID info)
{
  if (!info) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, info);
}

DECLSPEC_EXPORT void WINAPI SamIFree_SAMPR_ENUMERATION_BUFFER(
  PSAMPR_ENUMERATION_BUFFER buf
) {
  if (!buf) {
    return;
  }
  if (buf->Buffer) {
    for (ULONG i = 0; i < buf->EntriesRead; i++) {
      if (buf->Buffer[i].Name.Buffer) {
        HeapFree(GetProcessHeap(), 0, buf->Buffer[i].Name.Buffer);
      }
    }
    HeapFree(GetProcessHeap(), 0, buf->Buffer);
  }
  HeapFree(GetProcessHeap(), 0, buf);
}

DECLSPEC_EXPORT void WINAPI SamIFree_SAMPR_GET_GROUPS_BUFFER(
  PSAMPR_GET_GROUPS_BUFFER buf
) {
  if (!buf) {
    return;
  }
  if (buf->Groups) {
    HeapFree(GetProcessHeap(), 0, buf->Groups);
  }
  HeapFree(GetProcessHeap(), 0, buf);
}

DECLSPEC_EXPORT void WINAPI SamIFree_SAMPR_USER_INFO_BUFFER(
  PVOID buf,
  ULONG info_class
) {
  if (!buf) {
    return;
  }

  if (info_class == 7u || info_class == 8u) {
    PUNICODE_STRING us = (PUNICODE_STRING)buf;
    if (us->Buffer) {
      HeapFree(GetProcessHeap(), 0, us->Buffer);
    }
  }
  else if (info_class != 9u && info_class != 16u) {
    PUNICODE_STRING us = (PUNICODE_STRING)buf;
    if (us[0].Buffer) {
      HeapFree(GetProcessHeap(), 0, us[0].Buffer);
    }
    if (us[1].Buffer) {
      HeapFree(GetProcessHeap(), 0, us[1].Buffer);
    }
  }
  HeapFree(GetProcessHeap(), 0, buf);
}

DECLSPEC_EXPORT void WINAPI SamIFree_UserInternal6Information(PVOID info)
{
  if (!info) {
    return;
  }
  PUNICODE_STRING name = (PUNICODE_STRING)((BYTE *)info + 0x20);
  if (name->Buffer) {
    HeapFree(GetProcessHeap(), 0, name->Buffer);
  }
  HeapFree(GetProcessHeap(), 0, info);
}
