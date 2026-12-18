#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/ntrtlsec.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#ifndef STATUS_NO_SUCH_USER
#define STATUS_NO_SUCH_USER ((NTSTATUS)0xC0000064L)
#endif
#ifndef STATUS_NO_SUCH_GROUP
#define STATUS_NO_SUCH_GROUP ((NTSTATUS)0xC0000066L)
#endif
#ifndef STATUS_NO_SUCH_ALIAS
#define STATUS_NO_SUCH_ALIAS ((NTSTATUS)0xC0000151L)
#endif

#define SAM_MAX_HANDLES 128

#define SAM_HANDLE_SERVER 1u
#define SAM_HANDLE_DOMAIN 2u
#define SAM_HANDLE_USER 3u
#define SAM_HANDLE_GROUP 4u
#define SAM_HANDLE_ALIAS 5u

#define SAM_USER_NORMAL_ACCOUNT 0x00000010u
#define SAM_USER_ACCOUNT_DISABLED 0x00000001u
#define SAM_USER_DONT_EXPIRE_PASSWORD 0x00000200u

#define SAM_SE_GROUP_MANDATORY 0x00000001u
#define SAM_SE_GROUP_ENABLED_BY_DEFAULT 0x00000002u
#define SAM_SE_GROUP_ENABLED 0x00000004u
#define SAM_GROUP_ATTRS \
  (SAM_SE_GROUP_MANDATORY | SAM_SE_GROUP_ENABLED_BY_DEFAULT | \
   SAM_SE_GROUP_ENABLED)

typedef struct SAM_GROUP_MEMBERSHIP {
  ULONG RelativeId;
  ULONG Attributes;
} SAM_GROUP_MEMBERSHIP;

typedef struct SAM_USER_PRIMARY_GROUP_INFO {
  ULONG PrimaryGroupId;
} SAM_USER_PRIMARY_GROUP_INFO;

typedef struct SAM_USER_CONTROL_INFO {
  ULONG UserAccountControl;
} SAM_USER_CONTROL_INFO;

typedef struct SAM_USER_NAME_INFO {
  UNICODE_STRING UserName;
  UNICODE_STRING FullName;
} SAM_USER_NAME_INFO;

typedef struct SAM_USER_ACCOUNT_NAME_INFO {
  UNICODE_STRING UserName;
} SAM_USER_ACCOUNT_NAME_INFO;

typedef struct SAM_USER_GENERAL_INFO {
  UNICODE_STRING UserName;
  UNICODE_STRING FullName;
  ULONG PrimaryGroupId;
  UNICODE_STRING AdminComment;
  UNICODE_STRING UserComment;
} SAM_USER_GENERAL_INFO;

typedef struct SAM_HANDLE_ENTRY {
  BOOLEAN InUse;
  ULONG Type;
  ACCESS_MASK Access;
  ULONG Rid;
  BYTE DomainSid[SECURITY_MAX_SID_SIZE];
  ULONG DomainSidLen;
} SAM_HANDLE_ENTRY;

typedef struct SAM_USER_RECORD {
  ULONG Rid;
  PCWSTR Name;
  PCWSTR FullName;
  ULONG PrimaryGroup;
  ULONG Control;
} SAM_USER_RECORD;

static const SAM_USER_RECORD k_users[] = {
  {500u, L"Administrator", L"Administrator", 513u,
   SAM_USER_NORMAL_ACCOUNT | SAM_USER_DONT_EXPIRE_PASSWORD},
  {501u, L"Guest", L"Guest", 514u,
   SAM_USER_NORMAL_ACCOUNT | SAM_USER_ACCOUNT_DISABLED},
  {503u, L"DefaultAccount", L"DefaultAccount", 513u,
   SAM_USER_NORMAL_ACCOUNT | SAM_USER_ACCOUNT_DISABLED},
  {1000u, L"User", L"User", 513u,
   SAM_USER_NORMAL_ACCOUNT | SAM_USER_DONT_EXPIRE_PASSWORD},
};

static SRWLOCK g_samlib_lock = SRWLOCK_INIT;
static SAM_HANDLE_ENTRY g_handles[SAM_MAX_HANDLES];

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static void init_default_account_domain_sid(
  BYTE buf[SECURITY_MAX_SID_SIZE],
  ULONG *out_len
) {
  SID_IDENTIFIER_AUTHORITY nt_auth = {{0, 0, 0, 0, 0, 5}};
  PISID sid = (PISID)buf;
  RtlInitializeSid(sid, &nt_auth, 4);
  *RtlSubAuthoritySid(sid, 0) = 21u;
  *RtlSubAuthoritySid(sid, 1) = 3623811015u;
  *RtlSubAuthoritySid(sid, 2) = 3361044348u;
  *RtlSubAuthoritySid(sid, 3) = 30300820u;
  *out_len = RtlLengthSid(sid);
}

static void init_builtin_domain_sid(
  BYTE buf[SECURITY_MAX_SID_SIZE],
  ULONG *out_len
) {
  SID_IDENTIFIER_AUTHORITY nt_auth = {{0, 0, 0, 0, 0, 5}};
  PISID sid = (PISID)buf;
  RtlInitializeSid(sid, &nt_auth, 1);
  *RtlSubAuthoritySid(sid, 0) = 32u;
  *out_len = RtlLengthSid(sid);
}

static BOOLEAN is_builtin_sid(const void *sid_bytes, ULONG sid_len)
{
  if (!sid_bytes || sid_len < 12) {
    return FALSE;
  }
  const SID *s = (const SID *)sid_bytes;
  static const UCHAR nt[6] = {0, 0, 0, 0, 0, 5};
  return s->Revision == SID_REVISION &&
         s->SubAuthorityCount == 1 &&
         memcmp(s->IdentifierAuthority.Value, nt, 6) == 0 &&
         s->SubAuthority[0] == 32u;
}

static PSID build_sid_with_rid(const void *domain_sid, ULONG rid)
{
  const SID *dom = (const SID *)domain_sid;
  if (!dom || dom->Revision != SID_REVISION ||
      dom->SubAuthorityCount >= SID_MAX_SUB_AUTHORITIES) {
    return nullptr;
  }

  UCHAR new_count = (UCHAR)(dom->SubAuthorityCount + 1);
  ULONG bytes = 8u + 4u * (ULONG)new_count;
  PISID out = (PISID)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
  if (!out) {
    return nullptr;
  }

  out->Revision = SID_REVISION;
  out->SubAuthorityCount = new_count;
  out->IdentifierAuthority = dom->IdentifierAuthority;
  for (UCHAR i = 0; i < dom->SubAuthorityCount; i++) {
    out->SubAuthority[i] = dom->SubAuthority[i];
  }
  out->SubAuthority[dom->SubAuthorityCount] = rid;
  return out;
}

static HANDLE alloc_handle(
  ULONG type,
  ACCESS_MASK access,
  const void *domain_sid,
  ULONG domain_sid_len,
  ULONG rid
) {
  AcquireSRWLockExclusive(&g_samlib_lock);
  for (ULONG i = 0; i < SAM_MAX_HANDLES; i++) {
    if (!g_handles[i].InUse) {
      SAM_HANDLE_ENTRY *e = &g_handles[i];
      memset(e, 0, sizeof(*e));
      e->InUse = TRUE;
      e->Type = type;
      e->Access = access;
      e->Rid = rid;
      if (domain_sid && domain_sid_len > 0 &&
          domain_sid_len <= SECURITY_MAX_SID_SIZE) {
        memcpy(e->DomainSid, domain_sid, domain_sid_len);
        e->DomainSidLen = domain_sid_len;
      }
      else {
        init_default_account_domain_sid(e->DomainSid, &e->DomainSidLen);
      }
      ReleaseSRWLockExclusive(&g_samlib_lock);
      return (HANDLE)(ULONG_PTR)(0x5A000000u + i + 1u);
    }
  }
  ReleaseSRWLockExclusive(&g_samlib_lock);
  return nullptr;
}

static BOOLEAN lookup_handle(
  HANDLE h,
  ULONG expected_type,
  SAM_HANDLE_ENTRY *out
) {
  ULONG_PTR raw = (ULONG_PTR)h;
  if (raw <= 0x5A000000u || raw > 0x5A000000u + SAM_MAX_HANDLES) {
    return FALSE;
  }

  ULONG idx = (ULONG)(raw - 0x5A000000u - 1u);
  AcquireSRWLockShared(&g_samlib_lock);
  if (!g_handles[idx].InUse ||
      (expected_type != 0 && g_handles[idx].Type != expected_type)) {
    ReleaseSRWLockShared(&g_samlib_lock);
    return FALSE;
  }
  if (out) {
    *out = g_handles[idx];
  }
  ReleaseSRWLockShared(&g_samlib_lock);
  return TRUE;
}

static const SAM_USER_RECORD *find_user(ULONG rid)
{
  for (ULONG i = 0; i < RTL_NUMBER_OF(k_users); i++) {
    if (k_users[i].Rid == rid) {
      return &k_users[i];
    }
  }
  return nullptr;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamCloseHandle(HANDLE sam_handle)
{
  ULONG_PTR raw = (ULONG_PTR)sam_handle;
  if (raw <= 0x5A000000u || raw > 0x5A000000u + SAM_MAX_HANDLES) {
    return STATUS_INVALID_HANDLE;
  }

  ULONG idx = (ULONG)(raw - 0x5A000000u - 1u);
  AcquireSRWLockExclusive(&g_samlib_lock);
  if (!g_handles[idx].InUse) {
    ReleaseSRWLockExclusive(&g_samlib_lock);
    return STATUS_INVALID_HANDLE;
  }
  memset(&g_handles[idx], 0, sizeof(g_handles[idx]));
  ReleaseSRWLockExclusive(&g_samlib_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamConnect(
  PUNICODE_STRING server_name,
  PHANDLE server_handle,
  ACCESS_MASK desired_access,
  POBJECT_ATTRIBUTES object_attributes
) {
  (void)server_name;
  (void)object_attributes;

  if (!server_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  HANDLE h = alloc_handle(SAM_HANDLE_SERVER, desired_access, nullptr, 0, 0);
  if (!h) {
    *server_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *server_handle = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamFreeMemory(PVOID buffer)
{
  if (buffer) {
    HeapFree(GetProcessHeap(), 0, buffer);
  }
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamOpenDomain(
  HANDLE server_handle,
  ACCESS_MASK desired_access,
  PSID domain_id,
  PHANDLE domain_handle
) {
  if (!domain_handle || !domain_id) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!lookup_handle(server_handle, SAM_HANDLE_SERVER, nullptr)) {
    return STATUS_INVALID_HANDLE;
  }

  ULONG sid_len = RtlLengthSid(domain_id);
  if (sid_len == 0 || sid_len > SECURITY_MAX_SID_SIZE) {
    return STATUS_INVALID_SID;
  }

  HANDLE h = alloc_handle(
    SAM_HANDLE_DOMAIN, desired_access, domain_id, sid_len, 0
  );
  if (!h) {
    *domain_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *domain_handle = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamOpenUser(
  HANDLE domain_handle,
  ACCESS_MASK desired_access,
  ULONG user_id,
  PHANDLE user_handle
) {
  if (!user_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  SAM_HANDLE_ENTRY dom;
  if (!lookup_handle(domain_handle, SAM_HANDLE_DOMAIN, &dom)) {
    return STATUS_INVALID_HANDLE;
  }

  if (!find_user(user_id)) {
    return STATUS_NO_SUCH_USER;
  }

  HANDLE h = alloc_handle(
    SAM_HANDLE_USER, desired_access, dom.DomainSid, dom.DomainSidLen, user_id
  );
  if (!h) {
    *user_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *user_handle = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamOpenGroup(
  HANDLE domain_handle,
  ACCESS_MASK desired_access,
  ULONG group_id,
  PHANDLE group_handle
) {
  if (!group_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  SAM_HANDLE_ENTRY dom;
  if (!lookup_handle(domain_handle, SAM_HANDLE_DOMAIN, &dom)) {
    return STATUS_INVALID_HANDLE;
  }

  if (group_id != 513u && group_id != 514u) {
    return STATUS_NO_SUCH_GROUP;
  }

  HANDLE h = alloc_handle(
    SAM_HANDLE_GROUP, desired_access, dom.DomainSid, dom.DomainSidLen, group_id
  );
  if (!h) {
    *group_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *group_handle = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamOpenAlias(
  HANDLE domain_handle,
  ACCESS_MASK desired_access,
  ULONG alias_id,
  PHANDLE alias_handle
) {
  if (!alias_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  SAM_HANDLE_ENTRY dom;
  if (!lookup_handle(domain_handle, SAM_HANDLE_DOMAIN, &dom)) {
    return STATUS_INVALID_HANDLE;
  }

  if (alias_id != 544u && alias_id != 545u && alias_id != 546u) {
    return STATUS_NO_SUCH_ALIAS;
  }

  HANDLE h = alloc_handle(
    SAM_HANDLE_ALIAS, desired_access, dom.DomainSid, dom.DomainSidLen, alias_id
  );
  if (!h) {
    *alias_handle = nullptr;
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *alias_handle = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamGetGroupsForUser(
  HANDLE user_handle,
  SAM_GROUP_MEMBERSHIP **groups,
  PULONG membership_count
) {
  if (!groups || !membership_count) {
    return STATUS_INVALID_PARAMETER;
  }

  SAM_HANDLE_ENTRY entry;
  if (!lookup_handle(user_handle, SAM_HANDLE_USER, &entry)) {
    return STATUS_INVALID_HANDLE;
  }

  const SAM_USER_RECORD *u = find_user(entry.Rid);
  if (!u) {
    return STATUS_NO_SUCH_USER;
  }

  SAM_GROUP_MEMBERSHIP *arr = (SAM_GROUP_MEMBERSHIP *)HeapAlloc(
    GetProcessHeap(), 0, sizeof(*arr)
  );
  if (!arr) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  arr[0].RelativeId = u->PrimaryGroup;
  arr[0].Attributes = SAM_GROUP_ATTRS;
  *groups = arr;
  *membership_count = 1;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamGetAliasMembership(
  HANDLE domain_handle,
  ULONG passed_count,
  PSID *sids,
  PULONG membership_count,
  PULONG *aliases
) {
  if (!membership_count || !aliases) {
    return STATUS_INVALID_PARAMETER;
  }

  SAM_HANDLE_ENTRY dom;
  if (!lookup_handle(domain_handle, SAM_HANDLE_DOMAIN, &dom)) {
    return STATUS_INVALID_HANDLE;
  }

  *membership_count = 0;
  *aliases = nullptr;

  if (!is_builtin_sid(dom.DomainSid, dom.DomainSidLen) || passed_count == 0 ||
      !sids) {
    return STATUS_SUCCESS;
  }

  ULONG found[4];
  ULONG n = 0;
  BOOLEAN is_admin = FALSE;
  BOOLEAN is_user = FALSE;
  BOOLEAN is_guest = FALSE;

  for (ULONG i = 0; i < passed_count; i++) {
    const SID *s = (const SID *)sids[i];
    if (!s || s->Revision != SID_REVISION || s->SubAuthorityCount == 0) {
      continue;
    }
    ULONG last = s->SubAuthority[s->SubAuthorityCount - 1];
    if (last == 500u || last == 1000u) {
      is_admin = TRUE;
      is_user = TRUE;
    }
    else if (last == 501u) {
      is_guest = TRUE;
    }
    else if (last == 503u || last == 11u) {
      is_user = TRUE;
    }
  }

  if (is_admin) {
    found[n++] = 544u;
  }
  if (is_user) {
    found[n++] = 545u;
  }
  if (is_guest) {
    found[n++] = 546u;
  }

  if (n == 0) {
    return STATUS_SUCCESS;
  }

  ULONG *out = (ULONG *)HeapAlloc(GetProcessHeap(), 0, n * sizeof(ULONG));
  if (!out) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memcpy(out, found, n * sizeof(ULONG));
  *aliases = out;
  *membership_count = n;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamGetMembersInAlias(
  HANDLE alias_handle,
  PSID **member_ids,
  PULONG member_count
) {
  if (!member_ids || !member_count) {
    return STATUS_INVALID_PARAMETER;
  }

  SAM_HANDLE_ENTRY entry;
  if (!lookup_handle(alias_handle, SAM_HANDLE_ALIAS, &entry)) {
    return STATUS_INVALID_HANDLE;
  }

  BYTE acct_dom[SECURITY_MAX_SID_SIZE];
  ULONG acct_dom_len = 0;
  init_default_account_domain_sid(acct_dom, &acct_dom_len);

  ULONG rids[2];
  ULONG count = 0;
  if (entry.Rid == 544u) {
    rids[count++] = 500u;
    rids[count++] = 1000u;
  }
  else if (entry.Rid == 545u) {
    rids[count++] = 1000u;
  }
  else if (entry.Rid == 546u) {
    rids[count++] = 501u;
  }

  if (count == 0) {
    *member_ids = nullptr;
    *member_count = 0;
    return STATUS_SUCCESS;
  }

  ULONG sid_sz = acct_dom_len + sizeof(ULONG);
  SIZE_T total = count * sizeof(PSID) + count * sid_sz;
  BYTE *block = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
  if (!block) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  PSID *ptrs = (PSID *)block;
  BYTE *cur = block + count * sizeof(PSID);
  const SID *dom = (const SID *)acct_dom;

  for (ULONG i = 0; i < count; i++) {
    PISID s = (PISID)cur;
    s->Revision = SID_REVISION;
    s->SubAuthorityCount = (UCHAR)(dom->SubAuthorityCount + 1);
    s->IdentifierAuthority = dom->IdentifierAuthority;
    for (UCHAR j = 0; j < dom->SubAuthorityCount; j++) {
      s->SubAuthority[j] = dom->SubAuthority[j];
    }
    s->SubAuthority[dom->SubAuthorityCount] = rids[i];
    ptrs[i] = s;
    cur += sid_sz;
  }

  *member_ids = ptrs;
  *member_count = count;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamGetMembersInGroup(
  HANDLE group_handle,
  PULONG *member_ids,
  PULONG *attributes,
  PULONG member_count
) {
  if (!member_ids || !attributes || !member_count) {
    return STATUS_INVALID_PARAMETER;
  }

  SAM_HANDLE_ENTRY entry;
  if (!lookup_handle(group_handle, SAM_HANDLE_GROUP, &entry)) {
    return STATUS_INVALID_HANDLE;
  }

  ULONG rids[3];
  ULONG count = 0;
  if (entry.Rid == 513u) {
    rids[count++] = 500u;
    rids[count++] = 503u;
    rids[count++] = 1000u;
  }
  else if (entry.Rid == 514u) {
    rids[count++] = 501u;
  }

  ULONG *ids = (ULONG *)HeapAlloc(GetProcessHeap(), 0, count * sizeof(ULONG));
  ULONG *attrs = (ULONG *)HeapAlloc(GetProcessHeap(), 0, count * sizeof(ULONG));
  if (!ids || !attrs) {
    if (ids) {
      HeapFree(GetProcessHeap(), 0, ids);
    }
    if (attrs) {
      HeapFree(GetProcessHeap(), 0, attrs);
    }
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  for (ULONG i = 0; i < count; i++) {
    ids[i] = rids[i];
    attrs[i] = SAM_GROUP_ATTRS;
  }

  *member_ids = ids;
  *attributes = attrs;
  *member_count = count;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamQueryInformationUser(
  HANDLE user_handle,
  ULONG info_class,
  PVOID *buffer
) {
  if (!buffer) {
    return STATUS_INVALID_PARAMETER;
  }

  *buffer = nullptr;
  SAM_HANDLE_ENTRY entry;
  if (!lookup_handle(user_handle, SAM_HANDLE_USER, &entry)) {
    return STATUS_INVALID_HANDLE;
  }

  const SAM_USER_RECORD *u = find_user(entry.Rid);
  if (!u) {
    return STATUS_NO_SUCH_USER;
  }

  HANDLE heap = GetProcessHeap();
  if (info_class == 9u) {
    SAM_USER_PRIMARY_GROUP_INFO *pg = (SAM_USER_PRIMARY_GROUP_INFO *)HeapAlloc(
      heap, HEAP_ZERO_MEMORY, sizeof(*pg)
    );
    if (!pg) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    pg->PrimaryGroupId = u->PrimaryGroup;
    *buffer = pg;
    return STATUS_SUCCESS;
  }

  if (info_class == 16u) {
    SAM_USER_CONTROL_INFO *ci = (SAM_USER_CONTROL_INFO *)HeapAlloc(
      heap, HEAP_ZERO_MEMORY, sizeof(*ci)
    );
    if (!ci) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    ci->UserAccountControl = u->Control;
    *buffer = ci;
    return STATUS_SUCCESS;
  }

  size_t nchars = wcslen(u->Name) + 1;
  size_t fchars = wcslen(u->FullName) + 1;
  if (info_class == 7u || info_class == 8u) {
    PCWSTR src = (info_class == 7u) ? u->Name : u->FullName;
    size_t chars = wcslen(src) + 1;
    SAM_USER_ACCOUNT_NAME_INFO *ni = (SAM_USER_ACCOUNT_NAME_INFO *)HeapAlloc(
      heap, HEAP_ZERO_MEMORY, sizeof(*ni) + chars * sizeof(WCHAR)
    );
    if (!ni) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    PWSTR dst = (PWSTR)(ni + 1);
    memcpy(dst, src, chars * sizeof(WCHAR));
    ni->UserName.Buffer = dst;
    ni->UserName.Length = (USHORT)((chars - 1) * sizeof(WCHAR));
    ni->UserName.MaximumLength = (USHORT)(chars * sizeof(WCHAR));
    *buffer = ni;
    return STATUS_SUCCESS;
  }

  if (info_class == 6u) {
    SAM_USER_NAME_INFO *ni = (SAM_USER_NAME_INFO *)HeapAlloc(
      heap, HEAP_ZERO_MEMORY, sizeof(*ni) + (nchars + fchars) * sizeof(WCHAR)
    );
    if (!ni) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    PWSTR dst1 = (PWSTR)(ni + 1);
    PWSTR dst2 = dst1 + nchars;
    memcpy(dst1, u->Name, nchars * sizeof(WCHAR));
    memcpy(dst2, u->FullName, fchars * sizeof(WCHAR));
    ni->UserName.Buffer = dst1;
    ni->UserName.Length = (USHORT)((nchars - 1) * sizeof(WCHAR));
    ni->UserName.MaximumLength = (USHORT)(nchars * sizeof(WCHAR));
    ni->FullName.Buffer = dst2;
    ni->FullName.Length = (USHORT)((fchars - 1) * sizeof(WCHAR));
    ni->FullName.MaximumLength = (USHORT)(fchars * sizeof(WCHAR));
    *buffer = ni;
    return STATUS_SUCCESS;
  }

  SAM_USER_GENERAL_INFO *gi = (SAM_USER_GENERAL_INFO *)HeapAlloc(
    heap, HEAP_ZERO_MEMORY, sizeof(*gi) + (nchars + fchars) * sizeof(WCHAR)
  );
  if (!gi) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  PWSTR dst1 = (PWSTR)(gi + 1);
  PWSTR dst2 = dst1 + nchars;
  memcpy(dst1, u->Name, nchars * sizeof(WCHAR));
  memcpy(dst2, u->FullName, fchars * sizeof(WCHAR));
  gi->UserName.Buffer = dst1;
  gi->UserName.Length = (USHORT)((nchars - 1) * sizeof(WCHAR));
  gi->UserName.MaximumLength = (USHORT)(nchars * sizeof(WCHAR));
  gi->FullName.Buffer = dst2;
  gi->FullName.Length = (USHORT)((fchars - 1) * sizeof(WCHAR));
  gi->FullName.MaximumLength = (USHORT)(fchars * sizeof(WCHAR));
  gi->PrimaryGroupId = u->PrimaryGroup;
  *buffer = gi;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI SamRidToSid(
  HANDLE object_handle,
  ULONG rid,
  PSID *sid
) {
  if (!sid) {
    return STATUS_INVALID_PARAMETER;
  }

  *sid = nullptr;
  SAM_HANDLE_ENTRY entry;
  if (!lookup_handle(object_handle, 0, &entry)) {
    return STATUS_INVALID_HANDLE;
  }

  BYTE dom_buf[SECURITY_MAX_SID_SIZE];
  ULONG dom_len = 0;
  const void *dom = entry.DomainSid;
  if (entry.DomainSidLen == 0) {
    init_builtin_domain_sid(dom_buf, &dom_len);
    dom = dom_buf;
  }

  PSID out = build_sid_with_rid(dom, rid);
  if (!out) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  *sid = out;
  return STATUS_SUCCESS;
}

static volatile LONG g_sam_key_epoch;

DECLSPEC_EXPORT NTSTATUS WINAPI SamiChangeKeys(void)
{
  AcquireSRWLockExclusive(&g_samlib_lock);
  InterlockedIncrement(&g_sam_key_epoch);
  ReleaseSRWLockExclusive(&g_samlib_lock);
  return STATUS_SUCCESS;
}
