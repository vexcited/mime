#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define FWP_MAX_ENGINES 64u
#define FWP_MAX_CTXS 64u
#define FWP_MAX_SOCKS 64u
#define FWP_ENGINE_TAG 0x46570000u

#define FWP_E_INVALID_PARAMETER 0x80320035u
#define FWP_E_NULL_POINTER 0x8032000Au
#define FWP_E_PROVIDER_CONTEXT_NOT_FOUND 0x80320006u
#define FWP_E_NOT_FOUND 0x80320005u
#define FWP_E_ALREADY_EXISTS 0x80320009u
#define FWP_E_SESSION_ABORTED 0x80320010u

typedef struct FWP_GUID {
  DWORD Data1;
  WORD Data2;
  WORD Data3;
  BYTE Data4[8];
} FWP_GUID;

typedef struct FWP_ENGINE_SLOT {
  BOOL InUse;
  UINT32 AuthnService;
  DWORD Generation;
} FWP_ENGINE_SLOT;

typedef struct FWP_PROV_CTX_SLOT {
  BOOL InUse;
  FWP_GUID Key;
  UINT64 Luid;
} FWP_PROV_CTX_SLOT;

typedef struct FWP_SOCK_SEC_SLOT {
  BOOL InUse;
  ULONG_PTR Socket;
  DWORD Protocol;
  DWORD Flags;
} FWP_SOCK_SEC_SLOT;

static SRWLOCK g_fwp_lock = SRWLOCK_INIT;
static FWP_ENGINE_SLOT g_engines[FWP_MAX_ENGINES];
static FWP_PROV_CTX_SLOT g_prov_ctxs[FWP_MAX_CTXS];
static FWP_SOCK_SEC_SLOT g_sock_sec[FWP_MAX_SOCKS];
static UINT64 g_next_luid = 1u;
static volatile LONG g_ns_callouts;

static BOOL fwp_valid_engine(HANDLE h, DWORD *out_idx) {
  ULONG_PTR v = (ULONG_PTR)h;
  if ((v & 0xFFFF0000u) != FWP_ENGINE_TAG) {
    return FALSE;
  }
  DWORD idx = (DWORD)(v & 0xFFu);
  DWORD gen = (DWORD)((v >> 8) & 0xFFu);
  if (idx >= FWP_MAX_ENGINES || !g_engines[idx].InUse ||
      (g_engines[idx].Generation & 0xFFu) != gen) {
    return FALSE;
  }
  *out_idx = idx;
  return TRUE;
}

__declspec(dllexport) DWORD WINAPI NamespaceCallout(
    PCWSTR name, DWORD count, PVOID addresses) {
  if (!name || (count > 0 && !addresses)) {
    return ERROR_INVALID_PARAMETER;
  }
  InterlockedIncrement(&g_ns_callouts);
  return 0;
}

__declspec(dllexport) DWORD WINAPI FwpmEngineOpen0(
    PCWSTR server_name, UINT32 authn_service, PVOID auth_identity,
    PVOID session, PHANDLE engine_handle) {
  (void)server_name;
  (void)auth_identity;
  (void)session;

  if (!engine_handle) {
    return FWP_E_NULL_POINTER;
  }
  *engine_handle = NULL;

  AcquireSRWLockExclusive(&g_fwp_lock);
  DWORD slot = FWP_MAX_ENGINES;
  for (DWORD i = 0; i < FWP_MAX_ENGINES; i++) {
    if (!g_engines[i].InUse) {
      slot = i;
      break;
    }
  }
  if (slot == FWP_MAX_ENGINES) {
    ReleaseSRWLockExclusive(&g_fwp_lock);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  g_engines[slot].InUse = TRUE;
  g_engines[slot].AuthnService = authn_service;
  g_engines[slot].Generation++;
  HANDLE h = (HANDLE)(ULONG_PTR)(FWP_ENGINE_TAG |
      ((g_engines[slot].Generation & 0xFFu) << 8) | (slot & 0xFFu));
  ReleaseSRWLockExclusive(&g_fwp_lock);

  *engine_handle = h;
  return 0;
}

__declspec(dllexport) DWORD WINAPI FwpmEngineClose0(HANDLE engine_handle) {
  if (!engine_handle) {
    return FWP_E_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_fwp_lock);
  DWORD idx = 0;
  if (!fwp_valid_engine(engine_handle, &idx)) {
    ReleaseSRWLockExclusive(&g_fwp_lock);
    return FWP_E_SESSION_ABORTED;
  }
  g_engines[idx].InUse = FALSE;
  ReleaseSRWLockExclusive(&g_fwp_lock);
  return 0;
}

__declspec(dllexport) void WINAPI FwpmFreeMemory0(void **p) {
  if (!p || !*p) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, *p);
  *p = NULL;
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextAdd1(
    HANDLE engine_handle, const void *provider_context,
    PVOID sd, UINT64 *id) {
  (void)sd;

  if (!engine_handle || !provider_context) {
    return FWP_E_NULL_POINTER;
  }

  const FWP_GUID *key = (const FWP_GUID *)provider_context;

  AcquireSRWLockExclusive(&g_fwp_lock);
  DWORD idx = 0;
  if (!fwp_valid_engine(engine_handle, &idx)) {
    ReleaseSRWLockExclusive(&g_fwp_lock);
    return FWP_E_SESSION_ABORTED;
  }

  DWORD free_slot = FWP_MAX_CTXS;
  for (DWORD i = 0; i < FWP_MAX_CTXS; i++) {
    if (g_prov_ctxs[i].InUse) {
      if (memcmp(&g_prov_ctxs[i].Key, key, sizeof(FWP_GUID)) == 0) {
        ReleaseSRWLockExclusive(&g_fwp_lock);
        return FWP_E_ALREADY_EXISTS;
      }
    }
    else if (free_slot == FWP_MAX_CTXS) {
      free_slot = i;
    }
  }

  if (free_slot == FWP_MAX_CTXS) {
    ReleaseSRWLockExclusive(&g_fwp_lock);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  UINT64 luid = g_next_luid++;
  g_prov_ctxs[free_slot].InUse = TRUE;
  g_prov_ctxs[free_slot].Key = *key;
  g_prov_ctxs[free_slot].Luid = luid;
  ReleaseSRWLockExclusive(&g_fwp_lock);

  if (id) {
    *id = luid;
  }
  return 0;
}

__declspec(dllexport) DWORD WINAPI FwpmProviderContextDeleteByKey0(
    HANDLE engine_handle, const FWP_GUID *key) {
  if (!engine_handle || !key) {
    return FWP_E_NULL_POINTER;
  }

  AcquireSRWLockExclusive(&g_fwp_lock);
  DWORD idx = 0;
  if (!fwp_valid_engine(engine_handle, &idx)) {
    ReleaseSRWLockExclusive(&g_fwp_lock);
    return FWP_E_SESSION_ABORTED;
  }

  for (DWORD i = 0; i < FWP_MAX_CTXS; i++) {
    if (g_prov_ctxs[i].InUse &&
        memcmp(&g_prov_ctxs[i].Key, key, sizeof(FWP_GUID)) == 0) {
      g_prov_ctxs[i].InUse = FALSE;
      ReleaseSRWLockExclusive(&g_fwp_lock);
      return 0;
    }
  }
  ReleaseSRWLockExclusive(&g_fwp_lock);
  return FWP_E_PROVIDER_CONTEXT_NOT_FOUND;
}

__declspec(dllexport) DWORD WINAPI IkeextSaGetById1(
    HANDLE engine_handle, UINT64 id, const FWP_GUID *sa_lookup_context,
    void **sa) {
  (void)id;
  (void)sa_lookup_context;

  if (!engine_handle || !sa) {
    return FWP_E_NULL_POINTER;
  }
  *sa = NULL;

  AcquireSRWLockShared(&g_fwp_lock);
  DWORD idx = 0;
  BOOL valid = fwp_valid_engine(engine_handle, &idx);
  ReleaseSRWLockShared(&g_fwp_lock);
  if (!valid) {
    return FWP_E_SESSION_ABORTED;
  }
  return FWP_E_NOT_FOUND;
}

__declspec(dllexport) INT WINAPI WSASetSocketSecurity(
    ULONG_PTR sock, const void *security_settings,
    ULONG security_settings_len, PVOID overlapped, PVOID completion) {
  (void)overlapped;
  (void)completion;

  if (sock == (ULONG_PTR)-1) {
    SetLastError(10038u);
    return -1;
  }
  if (security_settings && security_settings_len < 8u) {
    SetLastError(10022u);
    return -1;
  }

  DWORD proto = 0;
  DWORD flags = 0;
  if (security_settings) {
    proto = ((const DWORD *)security_settings)[0];
    flags = ((const DWORD *)security_settings)[1];
  }

  AcquireSRWLockExclusive(&g_fwp_lock);
  DWORD slot = FWP_MAX_SOCKS;
  for (DWORD i = 0; i < FWP_MAX_SOCKS; i++) {
    if (g_sock_sec[i].InUse && g_sock_sec[i].Socket == sock) {
      slot = i;
      break;
    }
    if (!g_sock_sec[i].InUse && slot == FWP_MAX_SOCKS) {
      slot = i;
    }
  }
  if (slot < FWP_MAX_SOCKS) {
    g_sock_sec[slot].InUse = TRUE;
    g_sock_sec[slot].Socket = sock;
    g_sock_sec[slot].Protocol = proto;
    g_sock_sec[slot].Flags = flags;
  }
  ReleaseSRWLockExclusive(&g_fwp_lock);
  return 0;
}

__declspec(dllexport) INT WINAPI WSAQuerySocketSecurity(
    ULONG_PTR sock, const void *query_template, ULONG query_template_len,
    void *security_info, ULONG *security_info_len,
    PVOID overlapped, PVOID completion) {
  (void)query_template;
  (void)query_template_len;
  (void)overlapped;
  (void)completion;

  if (sock == (ULONG_PTR)-1) {
    SetLastError(10038u);
    return -1;
  }
  if (!security_info_len) {
    SetLastError(10022u);
    return -1;
  }
  if (!security_info || *security_info_len < 16u) {
    *security_info_len = 16u;
    SetLastError(10014u);
    return -1;
  }

  DWORD proto = 0;
  DWORD flags = 0;
  AcquireSRWLockShared(&g_fwp_lock);
  for (DWORD i = 0; i < FWP_MAX_SOCKS; i++) {
    if (g_sock_sec[i].InUse && g_sock_sec[i].Socket == sock) {
      proto = g_sock_sec[i].Protocol;
      flags = g_sock_sec[i].Flags;
      break;
    }
  }
  ReleaseSRWLockShared(&g_fwp_lock);

  memset(security_info, 0, *security_info_len);
  ((DWORD *)security_info)[0] = proto;
  ((DWORD *)security_info)[1] = flags;
  *security_info_len = 16u;
  return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, PVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
