#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define DS_MAX_TOKENS 64u

typedef struct DS_TOKEN_ENTRY {
  BOOL InUse;
  WCHAR Token[48];
  WCHAR Path[MAX_PATH];
  DWORD Flags;
} DS_TOKEN_ENTRY;

static SRWLOCK g_ds_lock = SRWLOCK_INIT;
static DS_TOKEN_ENTRY g_ds_tokens[DS_MAX_TOKENS];
static DWORD g_ds_seq;

static SIZE_T ds_wlen(const WCHAR *s) {
  SIZE_T n = 0;
  while (s[n]) {
    n++;
  }
  return n;
}

static BOOL ds_weq(const WCHAR *a, const WCHAR *b) {
  while (*a && *b) {
    if (*a++ != *b++) {
      return FALSE;
    }
  }
  return *a == *b;
}

static WCHAR *ds_dup_wstr(const WCHAR *s) {
  SIZE_T nb = (ds_wlen(s) + 1u) * sizeof(WCHAR);
  WCHAR *copy = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, nb);
  if (copy) {
    memcpy(copy, s, nb);
  }
  return copy;
}

static void ds_format_token(DWORD seq, WCHAR out[48]) {
  static const WCHAR hex[] = L"0123456789abcdef";
  const WCHAR *prefix = L"DSTOKEN-";
  SIZE_T i = 0;
  while (prefix[i]) {
    out[i] = prefix[i];
    i++;
  }
  for (int sh = 28; sh >= 0; sh -= 4) {
    out[i++] = hex[(seq >> sh) & 0xFu];
  }
  out[i] = 0;
}

__declspec(dllexport) void WINAPI DSFreeString(PWSTR str) {
  if (!str) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, str);
}

__declspec(dllexport) HRESULT WINAPI DSCreateSharedFileToken(
    PCWSTR file_path, const void *params, DWORD flags, PWSTR *out_token) {
  (void)params;

  if (!file_path || !out_token) {
    return (HRESULT)0x80070057u;
  }
  *out_token = NULL;

  AcquireSRWLockExclusive(&g_ds_lock);
  DWORD slot = DS_MAX_TOKENS;
  for (DWORD i = 0; i < DS_MAX_TOKENS; i++) {
    if (!g_ds_tokens[i].InUse) {
      slot = i;
      break;
    }
  }
  if (slot == DS_MAX_TOKENS) {
    ReleaseSRWLockExclusive(&g_ds_lock);
    return (HRESULT)0x8007000Eu;
  }

  g_ds_seq++;
  ds_format_token(g_ds_seq, g_ds_tokens[slot].Token);
  SIZE_T len = ds_wlen(file_path);
  if (len >= MAX_PATH) {
    len = MAX_PATH - 1u;
  }
  memcpy(g_ds_tokens[slot].Path, file_path, len * sizeof(WCHAR));
  g_ds_tokens[slot].Path[len] = 0;
  g_ds_tokens[slot].Flags = flags;
  g_ds_tokens[slot].InUse = TRUE;

  WCHAR *copy = ds_dup_wstr(g_ds_tokens[slot].Token);
  ReleaseSRWLockExclusive(&g_ds_lock);

  if (!copy) {
    return (HRESULT)0x8007000Eu;
  }
  *out_token = copy;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI DSGetSharedFileName(
    PCWSTR token, PWSTR *out_path) {
  if (!token || !out_path) {
    return (HRESULT)0x80070057u;
  }
  *out_path = NULL;

  AcquireSRWLockShared(&g_ds_lock);
  WCHAR *copy = NULL;
  for (DWORD i = 0; i < DS_MAX_TOKENS; i++) {
    if (g_ds_tokens[i].InUse && ds_weq(g_ds_tokens[i].Token, token)) {
      copy = ds_dup_wstr(g_ds_tokens[i].Path);
      break;
    }
  }
  ReleaseSRWLockShared(&g_ds_lock);

  if (!copy) {
    return (HRESULT)0x80070002u;
  }
  *out_path = copy;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI DSGetSharingTokenInformation(
    PCWSTR token, PWSTR *out_path, DWORD *out_flags) {
  if (!token) {
    return (HRESULT)0x80070057u;
  }
  if (out_path) {
    *out_path = NULL;
  }
  if (out_flags) {
    *out_flags = 0;
  }

  AcquireSRWLockShared(&g_ds_lock);
  BOOL found = FALSE;
  WCHAR *copy = NULL;
  DWORD flags = 0;
  for (DWORD i = 0; i < DS_MAX_TOKENS; i++) {
    if (g_ds_tokens[i].InUse && ds_weq(g_ds_tokens[i].Token, token)) {
      found = TRUE;
      flags = g_ds_tokens[i].Flags;
      if (out_path) {
        copy = ds_dup_wstr(g_ds_tokens[i].Path);
      }
      break;
    }
  }
  ReleaseSRWLockShared(&g_ds_lock);

  if (!found) {
    return (HRESULT)0x80070002u;
  }
  if (out_path) {
    *out_path = copy;
  }
  if (out_flags) {
    *out_flags = flags;
  }
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI DSRemoveSharingToken(PCWSTR token) {
  if (!token) {
    return (HRESULT)0x80070057u;
  }

  AcquireSRWLockExclusive(&g_ds_lock);
  for (DWORD i = 0; i < DS_MAX_TOKENS; i++) {
    if (g_ds_tokens[i].InUse && ds_weq(g_ds_tokens[i].Token, token)) {
      g_ds_tokens[i].InUse = FALSE;
      ReleaseSRWLockExclusive(&g_ds_lock);
      return S_OK;
    }
  }
  ReleaseSRWLockExclusive(&g_ds_lock);
  return (HRESULT)0x80070002u;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
