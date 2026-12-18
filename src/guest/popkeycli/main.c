#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define POP_MAX_KEYS 16u

typedef struct POP_KEY_SLOT {
  BOOL InUse;
  WCHAR Name[128];
  BYTE Material[32];
} POP_KEY_SLOT;

static SRWLOCK g_pop_lock = SRWLOCK_INIT;
static POP_KEY_SLOT g_pop_keys[POP_MAX_KEYS];
static BOOL g_aik_created;
static BYTE g_aik_blob[64];

static SIZE_T pop_wlen(const WCHAR *s) {
  SIZE_T n = 0;
  while (s[n]) {
    n++;
  }
  return n;
}

static BOOL pop_weq(const WCHAR *a, const WCHAR *b) {
  while (*a && *b) {
    if (*a++ != *b++) {
      return FALSE;
    }
  }
  return *a == *b;
}

static void pop_fill_random(BYTE *buf, SIZE_T len) {
  UINT64 s = GetTickCount64() ^
      ((UINT64)(ULONG_PTR)buf * 0x9E3779B97F4A7C15ULL);
  for (SIZE_T i = 0; i < len; i++) {
    s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    buf[i] = (BYTE)(s >> 56);
  }
}

__declspec(dllexport) HRESULT WINAPI NgcCreateTokenBindingAik(
    PCWSTR container_name, BYTE **out_blob, DWORD *out_blob_len) {
  (void)container_name;

  AcquireSRWLockExclusive(&g_pop_lock);
  if (!g_aik_created) {
    pop_fill_random(g_aik_blob, sizeof(g_aik_blob));
    g_aik_created = TRUE;
  }
  ReleaseSRWLockExclusive(&g_pop_lock);

  if (out_blob && out_blob_len) {
    BYTE *copy = (BYTE *)HeapAlloc(GetProcessHeap(), 0, sizeof(g_aik_blob));
    if (!copy) {
      return (HRESULT)0x8007000Eu;
    }
    memcpy(copy, g_aik_blob, sizeof(g_aik_blob));
    *out_blob = copy;
    *out_blob_len = (DWORD)sizeof(g_aik_blob);
  }
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI NgcDeleteTokenBindingAik(
    PCWSTR container_name) {
  (void)container_name;

  AcquireSRWLockExclusive(&g_pop_lock);
  g_aik_created = FALSE;
  memset(g_aik_blob, 0, sizeof(g_aik_blob));
  ReleaseSRWLockExclusive(&g_pop_lock);
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI NgcGetSymmetricPopKeyTransportKey(
    PCWSTR key_name, BYTE **out_key, DWORD *out_key_len) {
  if (!key_name || !out_key || !out_key_len) {
    return (HRESULT)0x80070057u;
  }
  *out_key = NULL;
  *out_key_len = 0;

  AcquireSRWLockExclusive(&g_pop_lock);
  DWORD slot = POP_MAX_KEYS;
  DWORD free_slot = POP_MAX_KEYS;
  for (DWORD i = 0; i < POP_MAX_KEYS; i++) {
    if (g_pop_keys[i].InUse) {
      if (pop_weq(g_pop_keys[i].Name, key_name)) {
        slot = i;
        break;
      }
    }
    else if (free_slot == POP_MAX_KEYS) {
      free_slot = i;
    }
  }

  if (slot == POP_MAX_KEYS) {
    if (free_slot == POP_MAX_KEYS) {
      ReleaseSRWLockExclusive(&g_pop_lock);
      return (HRESULT)0x8007000Eu;
    }
    slot = free_slot;
    g_pop_keys[slot].InUse = TRUE;
    SIZE_T len = pop_wlen(key_name);
    if (len >= 128u) {
      len = 127u;
    }
    memcpy(g_pop_keys[slot].Name, key_name, len * sizeof(WCHAR));
    g_pop_keys[slot].Name[len] = 0;
    pop_fill_random(g_pop_keys[slot].Material,
                    sizeof(g_pop_keys[slot].Material));
  }

  BYTE *copy = (BYTE *)HeapAlloc(GetProcessHeap(), 0, 32u);
  if (!copy) {
    ReleaseSRWLockExclusive(&g_pop_lock);
    return (HRESULT)0x8007000Eu;
  }
  memcpy(copy, g_pop_keys[slot].Material, 32u);
  ReleaseSRWLockExclusive(&g_pop_lock);

  *out_key = copy;
  *out_key_len = 32u;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI NgcDeleteSymmetricPopKeyTransportKey(
    PCWSTR key_name) {
  if (!key_name) {
    return (HRESULT)0x80070057u;
  }

  AcquireSRWLockExclusive(&g_pop_lock);
  for (DWORD i = 0; i < POP_MAX_KEYS; i++) {
    if (g_pop_keys[i].InUse && pop_weq(g_pop_keys[i].Name, key_name)) {
      memset(g_pop_keys[i].Material, 0, sizeof(g_pop_keys[i].Material));
      g_pop_keys[i].InUse = FALSE;
      ReleaseSRWLockExclusive(&g_pop_lock);
      return S_OK;
    }
  }
  ReleaseSRWLockExclusive(&g_pop_lock);
  return (HRESULT)0x80090016u;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
