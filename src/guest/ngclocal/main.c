#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/ntrtlsec.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define NGCLOCAL_MAX_ENTRIES 64
#define NGCLOCAL_MAX_KEY_BYTES 256
#define NGCLOCAL_MAX_CRED_CHARS 256

typedef struct NGCLOCAL_ENTRY {
  BOOLEAN InUse;
  BYTE KeyBytes[NGCLOCAL_MAX_KEY_BYTES];
  ULONG KeyLen;
  WCHAR Credential[NGCLOCAL_MAX_CRED_CHARS];
  DWORD Flags;
  LARGE_INTEGER UpdatedAt;
} NGCLOCAL_ENTRY;

static SRWLOCK g_ngclocal_lock = SRWLOCK_INIT;
static NGCLOCAL_ENTRY g_ngclocal_entries[NGCLOCAL_MAX_ENTRIES];

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static ULONG extract_user_key(
  const void *user_id,
  BYTE out[NGCLOCAL_MAX_KEY_BYTES]
) {
  if (!user_id) {
    return 0;
  }

  const BYTE *b = (const BYTE *)user_id;
  if (b[0] == SID_REVISION && b[1] <= SID_MAX_SUB_AUTHORITIES && b[1] > 0) {
    ULONG sid_len = 8u + 4u * (ULONG)b[1];
    if (sid_len <= NGCLOCAL_MAX_KEY_BYTES) {
      memcpy(out, b, sid_len);
      return sid_len;
    }
  }

  PCWSTR wstr = (PCWSTR)user_id;
  size_t chars = wcsnlen(wstr, (NGCLOCAL_MAX_KEY_BYTES / sizeof(WCHAR)) - 1);
  if (chars == 0) {
    return 0;
  }
  ULONG bytes = (ULONG)((chars + 1) * sizeof(WCHAR));
  for (size_t i = 0; i < chars; i++) {
    WCHAR ch = towlower(wstr[i]);
    memcpy(out + i * sizeof(WCHAR), &ch, sizeof(WCHAR));
  }
  WCHAR nul = 0;
  memcpy(out + chars * sizeof(WCHAR), &nul, sizeof(WCHAR));
  return bytes;
}

static LONG find_entry_locked(const BYTE *key, ULONG key_len)
{
  for (LONG i = 0; i < NGCLOCAL_MAX_ENTRIES; i++) {
    if (g_ngclocal_entries[i].InUse &&
        g_ngclocal_entries[i].KeyLen == key_len &&
        memcmp(g_ngclocal_entries[i].KeyBytes, key, key_len) == 0) {
      return i;
    }
  }
  return -1;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcLocalAddCredential(
  const void *user_id,
  PCWSTR credential,
  DWORD flags
) {
  if (!user_id || !credential) {
    return E_INVALIDARG;
  }

  BYTE key[NGCLOCAL_MAX_KEY_BYTES];
  ULONG key_len = extract_user_key(user_id, key);
  if (key_len == 0) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_ngclocal_lock);
  LONG idx = find_entry_locked(key, key_len);
  if (idx < 0) {
    for (LONG i = 0; i < NGCLOCAL_MAX_ENTRIES; i++) {
      if (!g_ngclocal_entries[i].InUse) {
        idx = i;
        break;
      }
    }
  }

  if (idx < 0) {
    ReleaseSRWLockExclusive(&g_ngclocal_lock);
    return E_OUTOFMEMORY;
  }

  NGCLOCAL_ENTRY *e = &g_ngclocal_entries[idx];
  e->InUse = TRUE;
  memcpy(e->KeyBytes, key, key_len);
  e->KeyLen = key_len;
  size_t len = wcsnlen(credential, NGCLOCAL_MAX_CRED_CHARS - 1);
  memcpy(e->Credential, credential, len * sizeof(WCHAR));
  e->Credential[len] = 0;
  e->Flags = flags;
  NtQuerySystemTime(&e->UpdatedAt);

  ReleaseSRWLockExclusive(&g_ngclocal_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcLocalChangeCredential(
  const void *user_id,
  PCWSTR new_credential
) {
  if (!user_id || !new_credential) {
    return E_INVALIDARG;
  }

  BYTE key[NGCLOCAL_MAX_KEY_BYTES];
  ULONG key_len = extract_user_key(user_id, key);
  if (key_len == 0) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_ngclocal_lock);
  LONG idx = find_entry_locked(key, key_len);
  if (idx < 0) {
    ReleaseSRWLockExclusive(&g_ngclocal_lock);
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
  }

  NGCLOCAL_ENTRY *e = &g_ngclocal_entries[idx];
  size_t len = wcsnlen(new_credential, NGCLOCAL_MAX_CRED_CHARS - 1);
  memcpy(e->Credential, new_credential, len * sizeof(WCHAR));
  e->Credential[len] = 0;
  NtQuerySystemTime(&e->UpdatedAt);

  ReleaseSRWLockExclusive(&g_ngclocal_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcLocalFindCredential(
  const void *user_id,
  BOOL *found
) {
  if (!user_id || !found) {
    return E_INVALIDARG;
  }

  *found = FALSE;

  BYTE key[NGCLOCAL_MAX_KEY_BYTES];
  ULONG key_len = extract_user_key(user_id, key);
  if (key_len == 0) {
    return E_INVALIDARG;
  }

  AcquireSRWLockShared(&g_ngclocal_lock);
  LONG idx = find_entry_locked(key, key_len);
  *found = (idx >= 0) ? TRUE : FALSE;
  ReleaseSRWLockShared(&g_ngclocal_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI NgcLocalRemoveCredential(
  const void *user_id,
  DWORD flags
) {
  (void)flags;

  if (!user_id) {
    return E_INVALIDARG;
  }

  BYTE key[NGCLOCAL_MAX_KEY_BYTES];
  ULONG key_len = extract_user_key(user_id, key);
  if (key_len == 0) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_ngclocal_lock);
  LONG idx = find_entry_locked(key, key_len);
  if (idx >= 0) {
    memset(&g_ngclocal_entries[idx], 0, sizeof(g_ngclocal_entries[idx]));
  }
  ReleaseSRWLockExclusive(&g_ngclocal_lock);
  return S_OK;
}
