#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define NGC_MAX_CONTAINERS 32
#define NGC_MAX_KEYS 64
#define NGC_MAX_STR_CHARS 256

#define NTE_BAD_KEYSET ((HRESULT)0x80090016L)
#define NTE_NOT_FOUND ((HRESULT)0x80090011L)
#define NTE_NO_MORE_ITEMS ((HRESULT)0x8009002AL)
#define NTE_EXISTS ((HRESULT)0x8009000FL)

typedef struct NGC_CONTAINER {
  BOOLEAN InUse;
  WCHAR Id[NGC_MAX_STR_CHARS];
  WCHAR UserSid[128];
  WCHAR Name[128];
  DWORD Flags;
  DWORD Status;
  LARGE_INTEGER CreatedAt;
} NGC_CONTAINER;

typedef struct NGC_USER_KEY {
  BOOLEAN InUse;
  WCHAR KeyName[NGC_MAX_STR_CHARS];
  WCHAR ContainerId[NGC_MAX_STR_CHARS];
  WCHAR Domain[128];
  WCHAR Account[128];
  BYTE PublicKey[96];
  DWORD PublicKeyLen;
  BYTE Attestation[64];
  DWORD AttestationLen;
  DWORD Flags;
} NGC_USER_KEY;

typedef struct NGC_ENUM_STATE {
  ULONG Magic;
  ULONG Kind;
  ULONG NextIndex;
} NGC_ENUM_STATE;

typedef struct NGC_KEY_NAME_DESC {
  PCWSTR UserSid;
  PCWSTR KeyName;
  PCWSTR IdpDomain;
  PCWSTR TenantDomain;
} NGC_KEY_NAME_DESC;

typedef struct NGC_KEY_ENUM_ITEM {
  PWSTR KeyName;
  PWSTR ContainerId;
  PWSTR IdpDomain;
  PWSTR TenantDomain;
  DWORD Flags;
  DWORD Reserved;
} NGC_KEY_ENUM_ITEM;

static SRWLOCK g_ngc_lock = SRWLOCK_INIT;
static NGC_CONTAINER g_containers[NGC_MAX_CONTAINERS];
static NGC_USER_KEY g_keys[NGC_MAX_KEYS];
static ULONG g_ngc_seed;
static volatile LONG g_ngc_seq;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reserved;

  if (reason == DLL_PROCESS_ATTACH) {
    LARGE_INTEGER now = {0};
    NtQuerySystemTime(&now);
    g_ngc_seed = (ULONG)(now.LowPart ^ now.HighPart ^ GetCurrentProcessId());
    if (!g_ngc_seed) {
      g_ngc_seed = 0x4E474331u;
    }
  }

  return TRUE;
}

static PWSTR ngc_dup_wstr(PCWSTR src)
{
  if (!src) {
    return nullptr;
  }

  size_t chars = wcslen(src) + 1;
  PWSTR dst = (PWSTR)HeapAlloc(GetProcessHeap(), 0, chars * sizeof(WCHAR));
  if (!dst) {
    return nullptr;
  }

  memcpy(dst, src, chars * sizeof(WCHAR));
  return dst;
}

static void ngc_fill_random(BYTE *buf, DWORD len)
{
  for (DWORD i = 0; i < len; i += 4) {
    ULONG v = RtlRandomEx(&g_ngc_seed);
    DWORD chunk = (len - i < 4) ? (len - i) : 4;
    memcpy(buf + i, &v, chunk);
  }
}

static void ngc_make_guid_str(WCHAR out[64])
{
  ULONG a = RtlRandomEx(&g_ngc_seed);
  ULONG b = RtlRandomEx(&g_ngc_seed);
  ULONG c = RtlRandomEx(&g_ngc_seed);
  ULONG d = RtlRandomEx(&g_ngc_seed);
  ULONG seq = InterlockedIncrement(&g_ngc_seq);

  _snwprintf(
    out, 64, L"{%08X-%04X-%04X-%04X-%04X%08X}",
    a, (b >> 16) & 0xFFFFu, (b & 0x0FFFu) | 0x4000u,
    ((c >> 16) & 0x3FFFu) | 0x8000u, c & 0xFFFFu, d ^ seq
  );
}

static LONG find_container_locked(PCWSTR id)
{
  if (!id || !*id) {
    return -1;
  }

  for (LONG i = 0; i < NGC_MAX_CONTAINERS; i++) {
    if (g_containers[i].InUse && _wcsicmp(g_containers[i].Id, id) == 0) {
      return i;
    }
  }
  return -1;
}

static LONG find_key_locked(PCWSTR key_name)
{
  if (!key_name || !*key_name) {
    return -1;
  }

  for (LONG i = 0; i < NGC_MAX_KEYS; i++) {
    if (g_keys[i].InUse && _wcsicmp(g_keys[i].KeyName, key_name) == 0) {
      return i;
    }
  }
  return -1;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcCreateContainer(
  PCWSTR user_sid,
  PCWSTR container_name,
  PCWSTR pin_or_secret,
  PVOID protector_info,
  PVOID option_1,
  PVOID option_2,
  DWORD flags,
  PVOID option_4,
  PVOID option_5,
  PVOID option_6,
  PWSTR *out_container_id
) {
  (void)pin_or_secret;
  (void)protector_info;
  (void)option_1;
  (void)option_2;
  (void)option_4;
  (void)option_5;
  (void)option_6;

  if (out_container_id) {
    *out_container_id = nullptr;
  }

  WCHAR guid[64];
  ngc_make_guid_str(guid);

  AcquireSRWLockExclusive(&g_ngc_lock);
  LONG slot = -1;
  for (LONG i = 0; i < NGC_MAX_CONTAINERS; i++) {
    if (!g_containers[i].InUse) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    ReleaseSRWLockExclusive(&g_ngc_lock);
    return E_OUTOFMEMORY;
  }

  NGC_CONTAINER *c = &g_containers[slot];
  memset(c, 0, sizeof(*c));
  c->InUse = TRUE;
  wcscpy(c->Id, guid);
  if (user_sid && *user_sid) {
    size_t len = wcsnlen(user_sid, RTL_NUMBER_OF(c->UserSid) - 1);
    memcpy(c->UserSid, user_sid, len * sizeof(WCHAR));
    c->UserSid[len] = 0;
  }
  if (container_name && *container_name) {
    size_t len = wcsnlen(container_name, RTL_NUMBER_OF(c->Name) - 1);
    memcpy(c->Name, container_name, len * sizeof(WCHAR));
    c->Name[len] = 0;
  }
  c->Flags = flags;
  c->Status = 1;
  NtQuerySystemTime(&c->CreatedAt);
  ReleaseSRWLockExclusive(&g_ngc_lock);

  if (out_container_id) {
    PWSTR dup = ngc_dup_wstr(guid);
    if (!dup) {
      return E_OUTOFMEMORY;
    }
    *out_container_id = dup;
  }

  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcCreateTicketForSmartCardVpn(
  PCWSTR container_id,
  DWORD flags,
  PVOID *out_ticket
) {
  (void)container_id;
  (void)flags;

  if (!out_ticket) {
    return E_INVALIDARG;
  }

  *out_ticket = nullptr;
  return NTE_BAD_KEYSET;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcCreateUserIdKey(
  const NGC_KEY_NAME_DESC *key_desc,
  PCWSTR container_id,
  PCWSTR pin,
  PCWSTR algorithm,
  DWORD flags,
  BYTE **out_pub_key,
  DWORD *out_pub_key_len,
  DWORD *out_key_status,
  PWSTR *out_key_name
) {
  (void)pin;
  (void)algorithm;

  if (!key_desc) {
    return E_INVALIDARG;
  }

  if (out_pub_key) {
    *out_pub_key = nullptr;
  }
  if (out_pub_key_len) {
    *out_pub_key_len = 0;
  }
  if (out_key_status) {
    *out_key_status = 0;
  }
  if (out_key_name) {
    *out_key_name = nullptr;
  }

  WCHAR name_buf[NGC_MAX_STR_CHARS];
  if (key_desc->KeyName && *key_desc->KeyName) {
    size_t len = wcsnlen(key_desc->KeyName, NGC_MAX_STR_CHARS - 1);
    memcpy(name_buf, key_desc->KeyName, len * sizeof(WCHAR));
    name_buf[len] = 0;
  }
  else {
    ngc_make_guid_str(name_buf);
  }

  AcquireSRWLockExclusive(&g_ngc_lock);
  if (find_key_locked(name_buf) >= 0) {
    ReleaseSRWLockExclusive(&g_ngc_lock);
    return NTE_EXISTS;
  }

  LONG slot = -1;
  for (LONG i = 0; i < NGC_MAX_KEYS; i++) {
    if (!g_keys[i].InUse) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    ReleaseSRWLockExclusive(&g_ngc_lock);
    return E_OUTOFMEMORY;
  }

  NGC_USER_KEY *k = &g_keys[slot];
  memset(k, 0, sizeof(*k));
  k->InUse = TRUE;
  wcscpy(k->KeyName, name_buf);
  if (container_id && *container_id) {
    size_t len = wcsnlen(container_id, NGC_MAX_STR_CHARS - 1);
    memcpy(k->ContainerId, container_id, len * sizeof(WCHAR));
    k->ContainerId[len] = 0;
  }
  if (key_desc->IdpDomain && *key_desc->IdpDomain) {
    size_t len = wcsnlen(key_desc->IdpDomain, RTL_NUMBER_OF(k->Domain) - 1);
    memcpy(k->Domain, key_desc->IdpDomain, len * sizeof(WCHAR));
    k->Domain[len] = 0;
  }
  if (key_desc->TenantDomain && *key_desc->TenantDomain) {
    size_t len = wcsnlen(key_desc->TenantDomain, RTL_NUMBER_OF(k->Account) - 1);
    memcpy(k->Account, key_desc->TenantDomain, len * sizeof(WCHAR));
    k->Account[len] = 0;
  }

  k->Flags = flags;
  k->PublicKey[0] = 'E';
  k->PublicKey[1] = 'C';
  k->PublicKey[2] = 'S';
  k->PublicKey[3] = '1';
  k->PublicKey[4] = 32;
  ngc_fill_random(k->PublicKey + 8, 64);
  k->PublicKeyLen = 72;
  ngc_fill_random(k->Attestation, 64);
  k->AttestationLen = 64;

  BYTE pub_copy[96];
  DWORD pub_len = k->PublicKeyLen;
  memcpy(pub_copy, k->PublicKey, pub_len);
  ReleaseSRWLockExclusive(&g_ngc_lock);

  if (out_pub_key && out_pub_key_len) {
    BYTE *buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, pub_len);
    if (!buf) {
      return E_OUTOFMEMORY;
    }
    memcpy(buf, pub_copy, pub_len);
    *out_pub_key = buf;
    *out_pub_key_len = pub_len;
  }
  if (out_key_status) {
    *out_key_status = 1;
  }
  if (out_key_name) {
    PWSTR dup = ngc_dup_wstr(name_buf);
    if (!dup) {
      return E_OUTOFMEMORY;
    }
    *out_key_name = dup;
  }

  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcCreateUserIdKeyHandle(
  const NGC_KEY_NAME_DESC *key_desc,
  PCWSTR provider_name,
  PCWSTR key_name,
  DWORD key_spec,
  ULONGLONG window_or_context,
  PVOID param6,
  DWORD param7,
  PVOID param8,
  DWORD creation_flags,
  DWORD param10,
  DWORD param11,
  PVOID param12,
  HANDLE *out_handle
) {
  (void)provider_name;
  (void)key_spec;
  (void)window_or_context;
  (void)param6;
  (void)param7;
  (void)param8;
  (void)param10;
  (void)param11;
  (void)param12;

  if (out_handle) {
    *out_handle = nullptr;
  }

  NGC_KEY_NAME_DESC desc = {0};
  if (key_desc) {
    desc = *key_desc;
  }
  if (!desc.KeyName && key_name) {
    desc.KeyName = key_name;
  }

  HRESULT hr = NgcCreateUserIdKey(
    &desc, nullptr, nullptr, nullptr, creation_flags,
    nullptr, nullptr, nullptr, nullptr
  );
  if (FAILED(hr)) {
    return hr;
  }

  if (out_handle) {
    *out_handle = (HANDLE)(ULONG_PTR)InterlockedIncrement(&g_ngc_seq);
  }
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcDeleteContainerEx(
  PCWSTR container_id,
  DWORD flags
) {
  (void)flags;

  if (!container_id || !*container_id) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_ngc_lock);
  LONG idx = find_container_locked(container_id);
  if (idx < 0) {
    ReleaseSRWLockExclusive(&g_ngc_lock);
    return NTE_BAD_KEYSET;
  }

  for (LONG i = 0; i < NGC_MAX_KEYS; i++) {
    if (g_keys[i].InUse &&
        _wcsicmp(g_keys[i].ContainerId, container_id) == 0) {
      memset(&g_keys[i], 0, sizeof(g_keys[i]));
    }
  }
  memset(&g_containers[idx], 0, sizeof(g_containers[idx]));
  ReleaseSRWLockExclusive(&g_ngc_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcDeleteUserIdKey(PCWSTR key_name)
{
  if (!key_name || !*key_name) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_ngc_lock);
  LONG idx = find_key_locked(key_name);
  if (idx < 0) {
    ReleaseSRWLockExclusive(&g_ngc_lock);
    return NTE_NOT_FOUND;
  }

  memset(&g_keys[idx], 0, sizeof(g_keys[idx]));
  ReleaseSRWLockExclusive(&g_ngc_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcEnumContainers(
  PCWSTR user_sid,
  PWSTR *out_container_id,
  PVOID *enum_state
) {
  if (!out_container_id || !enum_state) {
    return E_INVALIDARG;
  }

  *out_container_id = nullptr;
  NGC_ENUM_STATE *st = (NGC_ENUM_STATE *)(*enum_state);
  if (!st) {
    st = (NGC_ENUM_STATE *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*st)
    );
    if (!st) {
      return E_OUTOFMEMORY;
    }
    st->Magic = 0x4E474345u;
    st->Kind = 1;
    st->NextIndex = 0;
    *enum_state = st;
  }

  AcquireSRWLockShared(&g_ngc_lock);
  while (st->NextIndex < NGC_MAX_CONTAINERS) {
    ULONG idx = st->NextIndex++;
    NGC_CONTAINER *c = &g_containers[idx];
    if (!c->InUse) {
      continue;
    }
    if (user_sid && *user_sid && c->UserSid[0] &&
        _wcsicmp(c->UserSid, user_sid) != 0) {
      continue;
    }
    PWSTR dup = ngc_dup_wstr(c->Id);
    ReleaseSRWLockShared(&g_ngc_lock);
    if (!dup) {
      return E_OUTOFMEMORY;
    }
    *out_container_id = dup;
    return S_OK;
  }
  ReleaseSRWLockShared(&g_ngc_lock);
  return NTE_NO_MORE_ITEMS;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcEnumUserIdKeys(
  PCWSTR user_sid,
  PCWSTR idp_domain,
  PCWSTR tenant_domain,
  PCWSTR container_id,
  NGC_KEY_ENUM_ITEM **out_item,
  PVOID *enum_state
) {
  (void)user_sid;

  if (!out_item || !enum_state) {
    return E_INVALIDARG;
  }

  *out_item = nullptr;
  NGC_ENUM_STATE *st = (NGC_ENUM_STATE *)(*enum_state);
  if (!st) {
    st = (NGC_ENUM_STATE *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*st)
    );
    if (!st) {
      return E_OUTOFMEMORY;
    }
    st->Magic = 0x4E474345u;
    st->Kind = 2;
    st->NextIndex = 0;
    *enum_state = st;
  }

  AcquireSRWLockShared(&g_ngc_lock);
  while (st->NextIndex < NGC_MAX_KEYS) {
    ULONG idx = st->NextIndex++;
    NGC_USER_KEY *k = &g_keys[idx];
    if (!k->InUse) {
      continue;
    }
    if (container_id && *container_id && k->ContainerId[0] &&
        _wcsicmp(k->ContainerId, container_id) != 0) {
      continue;
    }
    if (idp_domain && *idp_domain && k->Domain[0] &&
        _wcsicmp(k->Domain, idp_domain) != 0) {
      continue;
    }
    if (tenant_domain && *tenant_domain && k->Account[0] &&
        _wcsicmp(k->Account, tenant_domain) != 0) {
      continue;
    }

    NGC_KEY_ENUM_ITEM *item = (NGC_KEY_ENUM_ITEM *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*item)
    );
    if (!item) {
      ReleaseSRWLockShared(&g_ngc_lock);
      return E_OUTOFMEMORY;
    }

    item->KeyName = ngc_dup_wstr(k->KeyName);
    item->ContainerId = k->ContainerId[0] ? ngc_dup_wstr(k->ContainerId)
                                          : nullptr;
    item->IdpDomain = k->Domain[0] ? ngc_dup_wstr(k->Domain) : nullptr;
    item->TenantDomain = k->Account[0] ? ngc_dup_wstr(k->Account) : nullptr;
    item->Flags = k->Flags;
    ReleaseSRWLockShared(&g_ngc_lock);

    *out_item = item;
    return S_OK;
  }
  ReleaseSRWLockShared(&g_ngc_lock);
  return NTE_NO_MORE_ITEMS;
}

DECLSPEC_EXPORT void WINAPI NgcFreeEnumState(PVOID enum_state)
{
  if (enum_state) {
    HeapFree(GetProcessHeap(), 0, enum_state);
  }
}

DECLSPEC_EXPORT HRESULT WINAPI NgcGetEventInterface(PVOID *out_interface)
{
  if (!out_interface) {
    return E_INVALIDARG;
  }

  *out_interface = nullptr;
  return E_NOINTERFACE;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcGetKeyAttestationForUserIdKey(
  PCWSTR key_name,
  PCWSTR nonce,
  BYTE **out_statement,
  DWORD *out_statement_len,
  BYTE **out_cert_chain,
  DWORD *out_cert_chain_len,
  DWORD *out_attestation_type
) {
  (void)nonce;

  if (!key_name || !*key_name) {
    return E_INVALIDARG;
  }

  if (out_statement) {
    *out_statement = nullptr;
  }
  if (out_statement_len) {
    *out_statement_len = 0;
  }
  if (out_cert_chain) {
    *out_cert_chain = nullptr;
  }
  if (out_cert_chain_len) {
    *out_cert_chain_len = 0;
  }
  if (out_attestation_type) {
    *out_attestation_type = 0;
  }

  AcquireSRWLockShared(&g_ngc_lock);
  LONG idx = find_key_locked(key_name);
  if (idx < 0) {
    ReleaseSRWLockShared(&g_ngc_lock);
    return NTE_NOT_FOUND;
  }

  BYTE copy[64];
  DWORD len = g_keys[idx].AttestationLen;
  memcpy(copy, g_keys[idx].Attestation, len);
  ReleaseSRWLockShared(&g_ngc_lock);

  if (out_statement && out_statement_len) {
    BYTE *buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, len);
    if (!buf) {
      return E_OUTOFMEMORY;
    }
    memcpy(buf, copy, len);
    *out_statement = buf;
    *out_statement_len = len;
  }
  if (out_attestation_type) {
    *out_attestation_type = 1;
  }
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcGetUserIdKeyContainerStatus(
  PCWSTR container_id,
  DWORD *out_status
) {
  if (!container_id || !*container_id || !out_status) {
    return E_INVALIDARG;
  }

  AcquireSRWLockShared(&g_ngc_lock);
  LONG idx = find_container_locked(container_id);
  if (idx < 0) {
    ReleaseSRWLockShared(&g_ngc_lock);
    *out_status = 0;
    return NTE_BAD_KEYSET;
  }

  *out_status = g_containers[idx].Status;
  ReleaseSRWLockShared(&g_ngc_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcGetUserIdKeyPublicKey(
  PCWSTR key_name,
  BYTE **out_public_key,
  DWORD *out_public_key_len
) {
  if (!key_name || !*key_name || !out_public_key || !out_public_key_len) {
    return E_INVALIDARG;
  }

  *out_public_key = nullptr;
  *out_public_key_len = 0;

  AcquireSRWLockShared(&g_ngc_lock);
  LONG idx = find_key_locked(key_name);
  if (idx < 0) {
    ReleaseSRWLockShared(&g_ngc_lock);
    return NTE_NOT_FOUND;
  }

  BYTE copy[96];
  DWORD len = g_keys[idx].PublicKeyLen;
  memcpy(copy, g_keys[idx].PublicKey, len);
  ReleaseSRWLockShared(&g_ngc_lock);

  BYTE *buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, len);
  if (!buf) {
    return E_OUTOFMEMORY;
  }

  memcpy(buf, copy, len);
  *out_public_key = buf;
  *out_public_key_len = len;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcPackAuthBuffer(
  PCWSTR user_name,
  PCWSTR domain_name,
  PCWSTR pin,
  PVOID key_info,
  PCWSTR extra_str,
  PVOID extra_buf,
  DWORD flags,
  BYTE **out_buffer,
  DWORD *out_buffer_len
) {
  (void)domain_name;
  (void)key_info;
  (void)extra_str;
  (void)extra_buf;
  (void)flags;

  if (!out_buffer || !out_buffer_len) {
    return E_INVALIDARG;
  }

  *out_buffer = nullptr;
  *out_buffer_len = 0;

  size_t ulen = user_name ? (wcslen(user_name) + 1) * sizeof(WCHAR) : 0;
  size_t plen = pin ? (wcslen(pin) + 1) * sizeof(WCHAR) : 0;
  DWORD total = (DWORD)(16u + ulen + plen);

  BYTE *buf = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
  if (!buf) {
    return E_OUTOFMEMORY;
  }

  DWORD hdr[4] = {1u, total, (DWORD)ulen, (DWORD)plen};
  memcpy(buf, hdr, sizeof(hdr));
  if (ulen) {
    memcpy(buf + 16, user_name, ulen);
  }
  if (plen) {
    memcpy(buf + 16 + ulen, pin, plen);
  }

  *out_buffer = buf;
  *out_buffer_len = total;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcQueryEnabled(
  PCWSTR user_sid,
  PCWSTR domain_name,
  BOOL *enabled,
  DWORD *policy_flags,
  DWORD *state_flags,
  DWORD *extra_flags
) {
  (void)user_sid;
  (void)domain_name;

  BOOL has_any = FALSE;
  AcquireSRWLockShared(&g_ngc_lock);
  for (ULONG i = 0; i < NGC_MAX_CONTAINERS; i++) {
    if (g_containers[i].InUse) {
      has_any = TRUE;
      break;
    }
  }
  ReleaseSRWLockShared(&g_ngc_lock);

  if (enabled) {
    *enabled = has_any;
  }
  if (policy_flags) {
    *policy_flags = 0;
  }
  if (state_flags) {
    *state_flags = 0;
  }
  if (extra_flags) {
    *extra_flags = 0;
  }
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcQueryHardwarePolicy(
  PCWSTR user_sid,
  PCWSTR domain_name,
  DWORD flags,
  DWORD *out_policy
) {
  (void)user_sid;
  (void)domain_name;
  (void)flags;

  if (!out_policy) {
    return E_INVALIDARG;
  }

  *out_policy = 0;
  return S_OK;
}
