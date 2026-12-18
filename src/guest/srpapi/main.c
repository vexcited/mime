#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define SRP_MAX_ID_CHARS 256
#define SRP_MAX_SAVED_CTX 128

typedef struct SRP_THREAD_STATE {
  WCHAR EnterpriseId[SRP_MAX_ID_CHARS];
  BOOLEAN HasEnterpriseId;
  ULONG RefCount;
} SRP_THREAD_STATE;

typedef struct SRP_THREAD_NETWORK_CONTEXT {
  DWORD ThreadId;
  HANDLE ThreadContext;
} SRP_THREAD_NETWORK_CONTEXT;

typedef struct SRP_SAVED_ENTRY {
  BOOLEAN InUse;
  BOOLEAN HadEnterpriseId;
  WCHAR EnterpriseId[SRP_MAX_ID_CHARS];
} SRP_SAVED_ENTRY;

static SRWLOCK g_srp_lock = SRWLOCK_INIT;
static DWORD g_srp_tls = TLS_OUT_OF_INDEXES;
static SRP_SAVED_ENTRY g_saved[SRP_MAX_SAVED_CTX];

static SRP_THREAD_STATE *srp_get_tls(BOOL create)
{
  if (g_srp_tls == TLS_OUT_OF_INDEXES) {
    return nullptr;
  }

  SRP_THREAD_STATE *st = (SRP_THREAD_STATE *)TlsGetValue(g_srp_tls);
  if (!st && create) {
    st = (SRP_THREAD_STATE *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*st)
    );
    if (st) {
      TlsSetValue(g_srp_tls, st);
    }
  }

  return st;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reserved;

  if (reason == DLL_PROCESS_ATTACH) {
    g_srp_tls = TlsAlloc();
    if (g_srp_tls == TLS_OUT_OF_INDEXES) {
      return FALSE;
    }
  }
  else if (reason == DLL_THREAD_DETACH) {
    if (g_srp_tls != TLS_OUT_OF_INDEXES) {
      SRP_THREAD_STATE *st = (SRP_THREAD_STATE *)TlsGetValue(g_srp_tls);
      if (st) {
        HeapFree(GetProcessHeap(), 0, st);
        TlsSetValue(g_srp_tls, nullptr);
      }
    }
  }
  else if (reason == DLL_PROCESS_DETACH) {
    if (g_srp_tls != TLS_OUT_OF_INDEXES) {
      SRP_THREAD_STATE *st = (SRP_THREAD_STATE *)TlsGetValue(g_srp_tls);
      if (st) {
        HeapFree(GetProcessHeap(), 0, st);
      }
      TlsFree(g_srp_tls);
      g_srp_tls = TLS_OUT_OF_INDEXES;
    }
  }

  return TRUE;
}

static HANDLE srp_save_current(const SRP_THREAD_STATE *st)
{
  AcquireSRWLockExclusive(&g_srp_lock);
  for (ULONG i = 0; i < SRP_MAX_SAVED_CTX; i++) {
    if (!g_saved[i].InUse) {
      g_saved[i].InUse = TRUE;
      if (st && st->HasEnterpriseId) {
        g_saved[i].HadEnterpriseId = TRUE;
        memcpy(
          g_saved[i].EnterpriseId, st->EnterpriseId,
          sizeof(g_saved[i].EnterpriseId)
        );
      }
      else {
        g_saved[i].HadEnterpriseId = FALSE;
        g_saved[i].EnterpriseId[0] = 0;
      }
      ReleaseSRWLockExclusive(&g_srp_lock);
      return (HANDLE)(ULONG_PTR)(i + 1u);
    }
  }
  ReleaseSRWLockExclusive(&g_srp_lock);
  return nullptr;
}

static HRESULT srp_restore_handle(HANDLE saved)
{
  if (!saved) {
    return S_OK;
  }

  ULONG_PTR idx = (ULONG_PTR)saved;
  if (idx == 0 || idx > SRP_MAX_SAVED_CTX) {
    return E_INVALIDARG;
  }

  SRP_SAVED_ENTRY copy;
  AcquireSRWLockExclusive(&g_srp_lock);
  if (!g_saved[idx - 1].InUse) {
    ReleaseSRWLockExclusive(&g_srp_lock);
    return E_INVALIDARG;
  }
  copy = g_saved[idx - 1];
  g_saved[idx - 1].InUse = FALSE;
  ReleaseSRWLockExclusive(&g_srp_lock);

  SRP_THREAD_STATE *st = srp_get_tls(copy.HadEnterpriseId);
  if (st) {
    st->HasEnterpriseId = copy.HadEnterpriseId;
    if (copy.HadEnterpriseId) {
      memcpy(st->EnterpriseId, copy.EnterpriseId, sizeof(st->EnterpriseId));
    }
    else {
      st->EnterpriseId[0] = 0;
    }
  }

  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SrpCreateThreadNetworkContext(
  PCWSTR enterprise_id,
  SRP_THREAD_NETWORK_CONTEXT *context
) {
  if (!context) {
    return E_INVALIDARG;
  }

  context->ThreadId = GetCurrentThreadId();
  context->ThreadContext = nullptr;

  SRP_THREAD_STATE *st = srp_get_tls(TRUE);
  if (!st) {
    return E_OUTOFMEMORY;
  }

  HANDLE prev = srp_save_current(st);
  if (!prev) {
    return E_OUTOFMEMORY;
  }

  if (enterprise_id && *enterprise_id) {
    size_t len = wcsnlen(enterprise_id, SRP_MAX_ID_CHARS - 1);
    memcpy(st->EnterpriseId, enterprise_id, len * sizeof(WCHAR));
    st->EnterpriseId[len] = 0;
    st->HasEnterpriseId = TRUE;
  }
  else {
    st->EnterpriseId[0] = 0;
    st->HasEnterpriseId = FALSE;
  }

  context->ThreadContext = prev;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SrpCloseThreadNetworkContext(
  SRP_THREAD_NETWORK_CONTEXT *context
) {
  if (!context) {
    return E_INVALIDARG;
  }

  HRESULT hr = srp_restore_handle(context->ThreadContext);
  context->ThreadContext = nullptr;
  context->ThreadId = 0;
  return hr;
}

DECLSPEC_EXPORT HRESULT WINAPI SrpGetEnterpriseIds(
  HANDLE token_handle,
  ULONG *buffer_size,
  PCWSTR *enterprise_ids,
  ULONG *enterprise_id_count
) {
  (void)token_handle;

  if (!enterprise_id_count) {
    return E_INVALIDARG;
  }

  SRP_THREAD_STATE *st = srp_get_tls(FALSE);
  if (!st || !st->HasEnterpriseId || !st->EnterpriseId[0]) {
    *enterprise_id_count = 0;
    if (buffer_size) {
      *buffer_size = 0;
    }
    return S_OK;
  }

  size_t chars = wcslen(st->EnterpriseId) + 1;
  ULONG needed = (ULONG)(sizeof(PCWSTR) + chars * sizeof(WCHAR));
  *enterprise_id_count = 1;

  if (!buffer_size || !enterprise_ids || *buffer_size < needed) {
    if (buffer_size) {
      *buffer_size = needed;
    }
    return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
  }

  PWSTR dst = (PWSTR)((BYTE *)enterprise_ids + sizeof(PCWSTR));
  memcpy(dst, st->EnterpriseId, chars * sizeof(WCHAR));
  enterprise_ids[0] = dst;
  *buffer_size = needed;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SrpInheritEnterpriseContext(
  HANDLE source_token,
  ULONG flags,
  PVOID reserved,
  HANDLE *previous_context
) {
  (void)source_token;
  (void)flags;
  (void)reserved;

  if (!previous_context) {
    return E_INVALIDARG;
  }

  SRP_THREAD_STATE *st = srp_get_tls(FALSE);
  HANDLE prev = srp_save_current(st);
  if (!prev) {
    return E_OUTOFMEMORY;
  }

  *previous_context = prev;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SrpRestoreEnterpriseContext(
  HANDLE previous_context
) {
  return srp_restore_handle(previous_context);
}
