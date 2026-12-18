#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define JOIN_MAX_HANDLES 64u
#define JOIN_MAX_SECRETS 32u
#define JOIN_MAX_STR 260u
#define JOIN_POLICY_TAG 0x4A500000u
#define JOIN_SECRET_TAG 0x4A530000u

#define NETLOGON_PARAMS_KEY \
  L"SYSTEM\\CurrentControlSet\\Services\\Netlogon\\Parameters"
#define WINLOGON_KEY \
  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon"
#define W32TIME_PARAMS_KEY \
  L"SYSTEM\\CurrentControlSet\\Services\\W32Time\\Parameters"
#define LSA_KEY \
  L"SYSTEM\\CurrentControlSet\\Control\\Lsa"
#define TCPIP_PARAMS_KEY \
  L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters"

typedef struct JOIN_POLICY_SLOT {
  BOOLEAN Active;
  ULONG Generation;
  DWORD Access;
} JOIN_POLICY_SLOT;

typedef struct JOIN_SECRET_SLOT {
  BOOLEAN Active;
  ULONG Generation;
  WCHAR Name[128];
  BYTE Value[256];
  ULONG ValueLen;
} JOIN_SECRET_SLOT;

typedef struct JOIN_LSA_DOMAIN_INFO {
  UNICODE_STRING Name;
  PSID Sid;
  WCHAR NameBuf[128];
} JOIN_LSA_DOMAIN_INFO;

static SRWLOCK g_join_lock = SRWLOCK_INIT;
static JOIN_POLICY_SLOT g_policies[JOIN_MAX_HANDLES];
static JOIN_SECRET_SLOT g_secrets[JOIN_MAX_SECRETS];
static WCHAR g_primary_domain[128] = L"WORKGROUP";
static BYTE g_domain_sid[68];
static ULONG g_domain_sid_len = 0;
static ULONG g_machine_rid = 0;
static WCHAR g_initial_dc[JOIN_MAX_STR];
static volatile ULONG g_join_svc_state;
static volatile ULONG g_join_local_group_ops;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static void copy_wstr(PWSTR dst, ULONG cap, PCWSTR src)
{
  if (!cap) {
    return;
  }

  ULONG i = 0;
  while (src && i + 1 < cap && src[i]) {
    dst[i] = src[i];
    i++;
  }

  dst[i] = 0;
}

static ULONG wlen(PCWSTR s)
{
  ULONG n = 0;
  while (s && s[n]) {
    n++;
  }

  return n;
}

static BOOLEAN wcs_ieq(PCWSTR a, PCWSTR b)
{
  if (!a || !b) {
    return FALSE;
  }

  while (*a && *b) {
    WCHAR ca = *a++;
    WCHAR cb = *b++;
    if (ca >= L'A' && ca <= L'Z') {
      ca = (WCHAR)(ca + 32);
    }

    if (cb >= L'A' && cb <= L'Z') {
      cb = (WCHAR)(cb + 32);
    }

    if (ca != cb) {
      return FALSE;
    }
  }

  return *a == 0 && *b == 0;
}

static HANDLE make_tag(ULONG tag, ULONG idx, ULONG gen)
{
  return (HANDLE)(ULONG_PTR)(tag | ((gen & 0xFFu) << 8) | (idx & 0xFFu));
}

static BOOLEAN parse_tag(
  HANDLE h, ULONG tag, ULONG limit, ULONG *idx_out, ULONG *gen_out
) {
  ULONG_PTR raw = (ULONG_PTR)h;
  if (!raw || (raw & ~((ULONG_PTR)0xFFFFFFFFu)) != 0) {
    return FALSE;
  }

  ULONG v = (ULONG)raw;
  if ((v & 0xFFFF0000u) != tag) {
    return FALSE;
  }

  ULONG idx = v & 0xFFu;
  if (idx >= limit) {
    return FALSE;
  }

  *idx_out = idx;
  *gen_out = (v >> 8) & 0xFFu;
  return TRUE;
}

static DWORD write_reg_dword(PCWSTR path, PCWSTR name, DWORD val)
{
  HKEY key = nullptr;
  LSTATUS st = RegCreateKeyExW(
    HKEY_LOCAL_MACHINE, path, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
    nullptr
  );
  if (st != ERROR_SUCCESS) {
    return (DWORD)st;
  }

  st = RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
  RegCloseKey(key);
  return (DWORD)st;
}

static BOOLEAN read_reg_dword(PCWSTR path, PCWSTR name, DWORD *out)
{
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key) !=
      ERROR_SUCCESS) {
    return FALSE;
  }

  DWORD type = 0;
  DWORD cb = sizeof(DWORD);
  DWORD val = 0;
  LSTATUS st = RegQueryValueExW(key, name, nullptr, &type, (BYTE *)&val, &cb);
  RegCloseKey(key);
  if (st != ERROR_SUCCESS || type != REG_DWORD) {
    return FALSE;
  }

  *out = val;
  return TRUE;
}

static DWORD write_reg_sz(PCWSTR path, PCWSTR name, PCWSTR val)
{
  HKEY key = nullptr;
  LSTATUS st = RegCreateKeyExW(
    HKEY_LOCAL_MACHINE, path, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
    nullptr
  );
  if (st != ERROR_SUCCESS) {
    return (DWORD)st;
  }

  DWORD cb = (wlen(val) + 1u) * sizeof(WCHAR);
  st = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)val, cb);
  RegCloseKey(key);
  return (DWORD)st;
}

DECLSPEC_EXPORT DWORD WINAPI NetpAvoidNetlogonSpnSet(BOOL avoid)
{
  write_reg_dword(NETLOGON_PARAMS_KEY, L"AvoidSpnSet", avoid ? 1u : 0u);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpCompatibilityMode(void)
{
  DWORD val = 0;
  if (read_reg_dword(LSA_KEY, L"NetJoinCompatibilityMode", &val)) {
    return val;
  }

  return 0u;
}

DECLSPEC_EXPORT DWORD WINAPI NetpControlServices(
  ULONG service_bits,
  DWORD action
) {
  if (service_bits == 0) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_join_lock);
  if (action == 1u) {
    g_join_svc_state &= ~service_bits;
  }
  else {
    g_join_svc_state |= service_bits;
  }
  ReleaseSRWLockExclusive(&g_join_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT BOOLEAN WINAPI NetpDNSNameResolutionRequired(void)
{
  DWORD val = 0;
  if (read_reg_dword(NETLOGON_PARAMS_KEY, L"DNSNameResolutionRequired", &val)) {
    return val != 0;
  }

  return FALSE;
}

DECLSPEC_EXPORT void WINAPI NetpFreeJoinStateContents(PVOID join_state)
{
  if (!join_state) {
    return;
  }

  memset(join_state, 0, 0x80);
}

DECLSPEC_EXPORT DWORD WINAPI NetpGenerateDefaultPassword(
  PWSTR out_buf,
  DWORD cch_len
) {
  if (!out_buf || cch_len == 0) {
    return ERROR_INVALID_PARAMETER;
  }

  static const WCHAR k_chars[] =
    L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!@#$%^&*";
  ULONG alpha_len = (ULONG)(RTL_NUMBER_OF(k_chars) - 1u);

  LARGE_INTEGER qpc = {0};
  QueryPerformanceCounter(&qpc);
  ULONG seed = (ULONG)(qpc.LowPart ^ qpc.HighPart ^
                       GetCurrentProcessId() ^ GetCurrentThreadId() ^
                       GetTickCount());

  for (DWORD i = 0; i < cch_len; i++) {
    ULONG r = RtlRandomEx(&seed);
    out_buf[i] = k_chars[r % alpha_len];
  }

  out_buf[cch_len] = 0;
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI NetpGetLsaHandle(
  PCWSTR server,
  DWORD desired_access,
  HANDLE *policy_out
) {
  (void)server;
  if (!policy_out) {
    return STATUS_INVALID_PARAMETER;
  }

  *policy_out = nullptr;
  AcquireSRWLockExclusive(&g_join_lock);

  ULONG idx = JOIN_MAX_HANDLES;
  for (ULONG i = 0; i < JOIN_MAX_HANDLES; i++) {
    if (!g_policies[i].Active) {
      idx = i;
      break;
    }
  }

  if (idx == JOIN_MAX_HANDLES) {
    ReleaseSRWLockExclusive(&g_join_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  JOIN_POLICY_SLOT *slot = &g_policies[idx];
  slot->Generation++;
  if ((slot->Generation & 0xFFu) == 0) {
    slot->Generation++;
  }

  slot->Active = TRUE;
  slot->Access = desired_access;
  HANDLE h = make_tag(JOIN_POLICY_TAG, idx, slot->Generation);
  ReleaseSRWLockExclusive(&g_join_lock);

  *policy_out = h;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT void WINAPI NetpSetLsaHandle(HANDLE policy_handle, DWORD flags)
{
  (void)flags;
  ULONG idx = 0;
  ULONG gen = 0;
  if (!parse_tag(
        policy_handle, JOIN_POLICY_TAG, JOIN_MAX_HANDLES, &idx, &gen
      )) {
    return;
  }

  AcquireSRWLockExclusive(&g_join_lock);
  if (g_policies[idx].Active && (g_policies[idx].Generation & 0xFFu) == gen) {
    g_policies[idx].Active = FALSE;
  }
  ReleaseSRWLockExclusive(&g_join_lock);
}

DECLSPEC_EXPORT DWORD WINAPI NetpGetLsaPrimaryDomain(
  PCWSTR server,
  DWORD flags,
  PVOID *domain_info_out,
  HANDLE *policy_inout
) {
  (void)server;
  (void)flags;
  if (!domain_info_out) {
    return ERROR_INVALID_PARAMETER;
  }

  *domain_info_out = nullptr;
  if (policy_inout && !*policy_inout) {
    NetpGetLsaHandle(server, 0x000F0FFF, policy_inout);
  }

  JOIN_LSA_DOMAIN_INFO *info = LocalAlloc(LPTR, sizeof(*info));
  if (!info) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  AcquireSRWLockShared(&g_join_lock);
  copy_wstr(info->NameBuf, RTL_NUMBER_OF(info->NameBuf), g_primary_domain);
  ULONG sid_len = g_domain_sid_len;
  if (sid_len) {
    info->Sid = LocalAlloc(LPTR, sid_len);
    if (info->Sid) {
      memcpy(info->Sid, g_domain_sid, sid_len);
    }
  }
  ReleaseSRWLockShared(&g_join_lock);

  USHORT bytes = (USHORT)(wlen(info->NameBuf) * sizeof(WCHAR));
  info->Name.Buffer = info->NameBuf;
  info->Name.Length = bytes;
  info->Name.MaximumLength = (USHORT)(bytes + sizeof(WCHAR));

  *domain_info_out = info;
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpSetLsaPrimaryDomain(
  PCWSTR domain_name,
  PSID domain_sid,
  PVOID dns_info,
  HANDLE *policy_inout
) {
  (void)dns_info;
  (void)policy_inout;
  if (!domain_name || !*domain_name) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_join_lock);
  copy_wstr(g_primary_domain, RTL_NUMBER_OF(g_primary_domain), domain_name);
  if (domain_sid) {
    const BYTE *sb = (const BYTE *)domain_sid;
    ULONG sub_auths = sb[1];
    ULONG len = 8u + sub_auths * 4u;
    if (len <= sizeof(g_domain_sid)) {
      memcpy(g_domain_sid, domain_sid, len);
      g_domain_sid_len = len;
    }
  }
  else {
    g_domain_sid_len = 0;
  }
  ReleaseSRWLockExclusive(&g_join_lock);

  write_reg_sz(TCPIP_PARAMS_KEY, L"Domain", domain_name);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpGetLsaMachineAccountInfo(
  PVOID info_out,
  HANDLE *policy_inout
) {
  (void)policy_inout;
  if (!info_out) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_join_lock);
  *(ULONG *)info_out = g_machine_rid;
  ReleaseSRWLockShared(&g_join_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpSetLsaMachineAccountInfo(
  const void *info_in,
  HANDLE *policy_inout
) {
  (void)policy_inout;
  if (!info_in) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_join_lock);
  g_machine_rid = *(const ULONG *)info_in;
  ReleaseSRWLockExclusive(&g_join_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI NetpLsaOpenSecret(
  HANDLE policy_handle,
  const UNICODE_STRING *secret_name,
  DWORD desired_access,
  HANDLE *secret_out
) {
  (void)desired_access;
  if (!secret_name || !secret_name->Buffer || !secret_out) {
    return STATUS_INVALID_PARAMETER;
  }

  *secret_out = nullptr;
  ULONG pidx = 0;
  ULONG pgen = 0;
  if (!parse_tag(policy_handle, JOIN_POLICY_TAG, JOIN_MAX_HANDLES,
                 &pidx, &pgen)) {
    return STATUS_INVALID_HANDLE;
  }

  WCHAR name_buf[128];
  ULONG cch = secret_name->Length / sizeof(WCHAR);
  if (cch >= RTL_NUMBER_OF(name_buf)) {
    cch = RTL_NUMBER_OF(name_buf) - 1u;
  }

  memcpy(name_buf, secret_name->Buffer, cch * sizeof(WCHAR));
  name_buf[cch] = 0;

  AcquireSRWLockShared(&g_join_lock);
  if (!g_policies[pidx].Active ||
      (g_policies[pidx].Generation & 0xFFu) != pgen) {
    ReleaseSRWLockShared(&g_join_lock);
    return STATUS_INVALID_HANDLE;
  }

  for (ULONG i = 0; i < JOIN_MAX_SECRETS; i++) {
    if (g_secrets[i].Active && wcs_ieq(g_secrets[i].Name, name_buf)) {
      HANDLE h = make_tag(JOIN_SECRET_TAG, i, g_secrets[i].Generation);
      ReleaseSRWLockShared(&g_join_lock);
      *secret_out = h;
      return STATUS_SUCCESS;
    }
  }

  ReleaseSRWLockShared(&g_join_lock);
  return STATUS_OBJECT_NAME_NOT_FOUND;
}

DECLSPEC_EXPORT DWORD WINAPI NetpLoadParameters(PVOID params_out)
{
  if (params_out) {
    memset(params_out, 0, sizeof(DWORD));
  }

  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpManageLocalGroups(
  PSID domain_sid,
  BOOL remove
) {
  if (!domain_sid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_join_lock);
  if (remove) {
    if (g_join_local_group_ops > 0) {
      g_join_local_group_ops--;
    }
  }
  else {
    g_join_local_group_ops++;
  }
  ReleaseSRWLockExclusive(&g_join_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpManageMachineSecret(
  PCWSTR server,
  const UNICODE_STRING *password,
  BOOL delete_secret,
  BOOL old_password,
  HANDLE *policy_inout
) {
  (void)server;
  (void)old_password;
  (void)policy_inout;

  AcquireSRWLockExclusive(&g_join_lock);
  ULONG slot_idx = JOIN_MAX_SECRETS;
  for (ULONG i = 0; i < JOIN_MAX_SECRETS; i++) {
    if (g_secrets[i].Active && wcs_ieq(g_secrets[i].Name, L"$MACHINE.ACC")) {
      slot_idx = i;
      break;
    }

    if (!g_secrets[i].Active && slot_idx == JOIN_MAX_SECRETS) {
      slot_idx = i;
    }
  }

  if (delete_secret) {
    if (slot_idx < JOIN_MAX_SECRETS && g_secrets[slot_idx].Active) {
      memset(g_secrets[slot_idx].Value, 0, sizeof(g_secrets[slot_idx].Value));
      g_secrets[slot_idx].ValueLen = 0;
      g_secrets[slot_idx].Active = FALSE;
    }

    ReleaseSRWLockExclusive(&g_join_lock);
    return ERROR_SUCCESS;
  }

  if (slot_idx == JOIN_MAX_SECRETS) {
    ReleaseSRWLockExclusive(&g_join_lock);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  JOIN_SECRET_SLOT *s = &g_secrets[slot_idx];
  if (!s->Active) {
    s->Generation++;
    if ((s->Generation & 0xFFu) == 0) {
      s->Generation++;
    }

    s->Active = TRUE;
    copy_wstr(s->Name, RTL_NUMBER_OF(s->Name), L"$MACHINE.ACC");
  }

  if (password && password->Buffer && password->Length) {
    ULONG copy_len = password->Length;
    if (copy_len > sizeof(s->Value)) {
      copy_len = sizeof(s->Value);
    }

    memcpy(s->Value, password->Buffer, copy_len);
    s->ValueLen = copy_len;
  }
  else {
    s->ValueLen = 0;
  }

  ReleaseSRWLockExclusive(&g_join_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpManageMachineSecret2(
  PCWSTR server,
  const UNICODE_STRING *password,
  BOOL delete_secret,
  BOOL old_password
) {
  return NetpManageMachineSecret(
    server, password, delete_secret, old_password, nullptr
  );
}

DECLSPEC_EXPORT DWORD WINAPI NetpQueryService(
  PCWSTR service_name,
  DWORD *state_out,
  DWORD *start_type_out
) {
  if (!service_name || !*service_name) {
    return ERROR_INVALID_PARAMETER;
  }

  WCHAR path[256];
  _snwprintf(
    path, RTL_NUMBER_OF(path),
    L"SYSTEM\\CurrentControlSet\\Services\\%ls", service_name
  );

  DWORD start_type = 3u;
  if (!read_reg_dword(path, L"Start", &start_type)) {
    return ERROR_SERVICE_DOES_NOT_EXIST;
  }

  if (start_type_out) {
    *start_type_out = start_type;
  }

  if (state_out) {
    *state_out = (start_type <= 2u) ? 4u : 1u;
  }

  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpStopService(PCWSTR service_name)
{
  if (!service_name || !*service_name) {
    return ERROR_INVALID_PARAMETER;
  }

  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpSetWinlogonCAD(BOOL require_cad)
{
  return write_reg_dword(WINLOGON_KEY, L"DisableCAD", require_cad ? 0u : 1u);
}

DECLSPEC_EXPORT DWORD WINAPI NetpStoreInitialDcRecord(PCWSTR dc_name)
{
  AcquireSRWLockExclusive(&g_join_lock);
  copy_wstr(g_initial_dc, RTL_NUMBER_OF(g_initial_dc), dc_name ? dc_name : L"");
  ReleaseSRWLockExclusive(&g_join_lock);

  if (dc_name && *dc_name) {
    write_reg_sz(NETLOGON_PARAMS_KEY, L"DynamicSiteName", dc_name);
  }

  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT DWORD WINAPI NetpUpdateW32timeConfig(PCWSTR type_name)
{
  PCWSTR val = (type_name && *type_name) ? type_name : L"NT5DS";
  return write_reg_sz(W32TIME_PARAMS_KEY, L"Type", val);
}
