#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define EDP_CONTEXT_IS_EXEMPT 0x00000001u
#define EDP_CONTEXT_IS_ENLIGHTENED 0x00000002u
#define EDP_CONTEXT_IS_UNENLIGHTENED_ALLOWED 0x00000004u
#define EDP_CONTEXT_IS_PERMISSIVE 0x00000008u
#define EDP_CONTEXT_IS_COPY_EXEMPT 0x00000010u

#define EDP_POLICY_RESULT_ALLOWED 1u

#define EDP_MAX_STR_CHARS 260
#define EDP_AUDIT_RING_CAP 64

typedef struct EDP_CONTEXT {
  ULONG contextStates;
  ULONG allowedEnterpriseIdForClipboardCount;
  PWSTR enterpriseIdForUIEnforcement;
  PWSTR allowedEnterpriseIds[1];
} EDP_CONTEXT;

typedef struct EDP_ENTERPRISE_CONTEXT_DATA {
  ULONG Flags;
  ULONG Count;
  PWSTR Identities[1];
} EDP_ENTERPRISE_CONTEXT_DATA;

typedef struct EDP_ENTERPRISE_CONTEXT {
  EDP_ENTERPRISE_CONTEXT_DATA *Data;
  ULONG Reserved;
} EDP_ENTERPRISE_CONTEXT;

typedef struct EDP_CLIPBOARD_STATE {
  WCHAR EnterpriseId[EDP_MAX_STR_CHARS];
  BOOLEAN HasEnterpriseId;
  WCHAR SourceAppId[EDP_MAX_STR_CHARS];
  BOOLEAN HasSourceAppId;
  BOOL SourceIsEnlightened;
} EDP_CLIPBOARD_STATE;

typedef struct EDP_AUDIT_RECORD {
  DWORD Action;
  DWORD Flags;
  LARGE_INTEGER Timestamp;
  WCHAR TargetId[64];
  WCHAR SourceId[64];
} EDP_AUDIT_RECORD;

static SRWLOCK g_edp_lock = SRWLOCK_INIT;
static EDP_CLIPBOARD_STATE g_clip;
static EDP_AUDIT_RECORD g_audit_ring[EDP_AUDIT_RING_CAP];
static ULONG g_audit_seq;
static DWORD g_ui_policy_tls = TLS_OUT_OF_INDEXES;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reserved;

  if (reason == DLL_PROCESS_ATTACH) {
    g_ui_policy_tls = TlsAlloc();
    if (g_ui_policy_tls == TLS_OUT_OF_INDEXES) {
      return FALSE;
    }
  }
  else if (reason == DLL_PROCESS_DETACH) {
    if (g_ui_policy_tls != TLS_OUT_OF_INDEXES) {
      TlsFree(g_ui_policy_tls);
      g_ui_policy_tls = TLS_OUT_OF_INDEXES;
    }
  }

  return TRUE;
}

static PWSTR edp_dup_wstr(PCWSTR src)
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

static HRESULT edp_alloc_personal_context(EDP_CONTEXT **out_ctx)
{
  if (!out_ctx) {
    return E_INVALIDARG;
  }

  EDP_CONTEXT *ctx = (EDP_CONTEXT *)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(EDP_CONTEXT)
  );
  if (!ctx) {
    *out_ctx = nullptr;
    return E_OUTOFMEMORY;
  }

  ctx->contextStates = EDP_CONTEXT_IS_EXEMPT | EDP_CONTEXT_IS_PERMISSIVE |
                       EDP_CONTEXT_IS_COPY_EXEMPT;
  ctx->allowedEnterpriseIdForClipboardCount = 0;
  ctx->enterpriseIdForUIEnforcement = nullptr;
  ctx->allowedEnterpriseIds[0] = nullptr;

  *out_ctx = ctx;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpAuditAction(
  PCWSTR target_enterprise_id,
  DWORD action,
  PCWSTR source_enterprise_id,
  PCWSTR source_app_id,
  PCWSTR target_app_id,
  PCWSTR data_description,
  DWORD flags
) {
  (void)source_app_id;
  (void)target_app_id;
  (void)data_description;

  AcquireSRWLockExclusive(&g_edp_lock);
  ULONG idx = g_audit_seq++ % EDP_AUDIT_RING_CAP;
  EDP_AUDIT_RECORD *rec = &g_audit_ring[idx];
  rec->Action = action;
  rec->Flags = flags;
  NtQuerySystemTime(&rec->Timestamp);

  if (target_enterprise_id) {
    size_t len = wcsnlen(
      target_enterprise_id, RTL_NUMBER_OF(rec->TargetId) - 1
    );
    memcpy(rec->TargetId, target_enterprise_id, len * sizeof(WCHAR));
    rec->TargetId[len] = 0;
  }
  else {
    rec->TargetId[0] = 0;
  }

  if (source_enterprise_id) {
    size_t len = wcsnlen(
      source_enterprise_id, RTL_NUMBER_OF(rec->SourceId) - 1
    );
    memcpy(rec->SourceId, source_enterprise_id, len * sizeof(WCHAR));
    rec->SourceId[len] = 0;
  }
  else {
    rec->SourceId[0] = 0;
  }

  ReleaseSRWLockExclusive(&g_edp_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpCanCallerAccessWin32Clipboard(BOOL *allowed)
{
  if (!allowed) {
    return E_INVALIDARG;
  }

  *allowed = TRUE;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpCheckAccess(
  PCWSTR source_enterprise_id,
  PCWSTR target_enterprise_id,
  DWORD *result
) {
  (void)source_enterprise_id;
  (void)target_enterprise_id;

  if (!result) {
    return E_INVALIDARG;
  }

  *result = EDP_POLICY_RESULT_ALLOWED;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpCheckAccessForContext(
  const EDP_CONTEXT *source_context,
  const EDP_CONTEXT *target_context,
  DWORD *result
) {
  (void)source_context;
  (void)target_context;

  if (!result) {
    return E_INVALIDARG;
  }

  *result = EDP_POLICY_RESULT_ALLOWED;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpClearClipboardMetaData(void)
{
  AcquireSRWLockExclusive(&g_edp_lock);
  memset(&g_clip, 0, sizeof(g_clip));
  ReleaseSRWLockExclusive(&g_edp_lock);
  return S_OK;
}

DECLSPEC_EXPORT void WINAPI EdpFreeContext(EDP_CONTEXT *context)
{
  if (!context) {
    return;
  }

  HANDLE heap = GetProcessHeap();
  if (context->enterpriseIdForUIEnforcement) {
    HeapFree(heap, 0, context->enterpriseIdForUIEnforcement);
  }
  for (ULONG i = 0; i < context->allowedEnterpriseIdForClipboardCount; i++) {
    if (context->allowedEnterpriseIds[i]) {
      HeapFree(heap, 0, context->allowedEnterpriseIds[i]);
    }
  }
  HeapFree(heap, 0, context);
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetAppLockerUniqueAppIdentifier(
  DWORD process_id,
  PWSTR *app_id
) {
  if (!app_id) {
    return E_INVALIDARG;
  }

  *app_id = nullptr;
  WCHAR path[MAX_PATH];
  DWORD chars = 0;

  if (process_id == 0 || process_id == GetCurrentProcessId()) {
    chars = GetModuleFileNameW(nullptr, path, MAX_PATH);
  }
  else {
    HANDLE proc = OpenProcess(
      PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id
    );
    if (proc) {
      DWORD cap = MAX_PATH;
      if (QueryFullProcessImageNameW(proc, 0, path, &cap)) {
        chars = cap;
      }
      CloseHandle(proc);
    }
  }

  if (chars == 0) {
    wcscpy(path, L"UNKNOWN");
  }

  PWSTR dup = edp_dup_wstr(path);
  if (!dup) {
    return E_OUTOFMEMORY;
  }

  *app_id = dup;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetClipboardAccessDeniedData(
  UINT format,
  HANDLE *data
) {
  (void)format;

  if (!data) {
    return E_INVALIDARG;
  }

  *data = nullptr;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetContextForBinaryPath(
  PCWSTR binary_path,
  EDP_CONTEXT **context
) {
  (void)binary_path;
  return edp_alloc_personal_context(context);
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetContextForImpersonatedToken(
  HANDLE token,
  EDP_CONTEXT **context
) {
  (void)token;
  return edp_alloc_personal_context(context);
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetContextForPackageFullName(
  PCWSTR package_full_name,
  EDP_CONTEXT **context
) {
  (void)package_full_name;
  return edp_alloc_personal_context(context);
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetContextForProcess(
  DWORD process_id,
  EDP_CONTEXT **context
) {
  (void)process_id;
  return edp_alloc_personal_context(context);
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetContextForWindow(
  HANDLE hwnd,
  EDP_CONTEXT **context
) {
  (void)hwnd;
  return edp_alloc_personal_context(context);
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetDataInfoFromDataObject(
  PVOID data_object,
  PVOID *data_info
) {
  (void)data_object;

  if (!data_info) {
    return E_INVALIDARG;
  }

  *data_info = nullptr;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetEnterpriseIdForClipboard(
  PWSTR *enterprise_id
) {
  if (!enterprise_id) {
    return E_INVALIDARG;
  }

  *enterprise_id = nullptr;
  AcquireSRWLockShared(&g_edp_lock);
  if (g_clip.HasEnterpriseId && g_clip.EnterpriseId[0]) {
    PWSTR dup = edp_dup_wstr(g_clip.EnterpriseId);
    ReleaseSRWLockShared(&g_edp_lock);
    if (!dup) {
      return E_OUTOFMEMORY;
    }
    *enterprise_id = dup;
    return S_OK;
  }
  ReleaseSRWLockShared(&g_edp_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetEnterpriseIdForDataObject(
  PVOID data_object,
  PWSTR *enterprise_id
) {
  (void)data_object;

  if (!enterprise_id) {
    return E_INVALIDARG;
  }

  *enterprise_id = nullptr;
  return S_OK;
}

DECLSPEC_EXPORT BOOL WINAPI EdpGetIsManaged(void)
{
  AcquireSRWLockShared(&g_edp_lock);
  BOOL managed = g_clip.HasEnterpriseId && g_clip.EnterpriseId[0] != 0;
  ReleaseSRWLockShared(&g_edp_lock);
  return managed;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetPrimaryIdentities(
  PVOID *identities,
  ULONG *count
) {
  if (identities) {
    *identities = nullptr;
  }
  if (count) {
    *count = 0;
  }
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetPrimaryIdentityIfManaged(
  PCWSTR identity,
  PWSTR *primary_identity
) {
  (void)identity;

  if (!primary_identity) {
    return E_INVALIDARG;
  }

  *primary_identity = nullptr;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetSourceAppIdForClipboard(
  PWSTR *source_app_id
) {
  if (!source_app_id) {
    return E_INVALIDARG;
  }

  *source_app_id = nullptr;
  AcquireSRWLockShared(&g_edp_lock);
  if (g_clip.HasSourceAppId && g_clip.SourceAppId[0]) {
    PWSTR dup = edp_dup_wstr(g_clip.SourceAppId);
    ReleaseSRWLockShared(&g_edp_lock);
    if (!dup) {
      return E_OUTOFMEMORY;
    }
    *source_app_id = dup;
    return S_OK;
  }
  ReleaseSRWLockShared(&g_edp_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpGetSourceIsEnlightenedForClipboard(
  BOOL *is_enlightened
) {
  if (!is_enlightened) {
    return E_INVALIDARG;
  }

  AcquireSRWLockShared(&g_edp_lock);
  *is_enlightened = g_clip.SourceIsEnlightened;
  ReleaseSRWLockShared(&g_edp_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpIsContextExemptOrEnlightenedAllowed(
  PCWSTR enterprise_id,
  const EDP_CONTEXT *context,
  BOOL *allowed
) {
  (void)enterprise_id;
  (void)context;

  if (!allowed) {
    return E_INVALIDARG;
  }

  *allowed = TRUE;
  return S_OK;
}

DECLSPEC_EXPORT BOOL WINAPI EdpIsUIPolicyEvaluationEnabledForThread(void)
{
  if (g_ui_policy_tls == TLS_OUT_OF_INDEXES) {
    return FALSE;
  }

  return TlsGetValue(g_ui_policy_tls) != nullptr ? TRUE : FALSE;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpIsValidSubjectForEncryption(
  PCWSTR subject,
  BOOL *is_valid
) {
  (void)subject;

  if (!is_valid) {
    return E_INVALIDARG;
  }

  *is_valid = FALSE;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpRequestAccess(
  HANDLE hwnd,
  PCWSTR source_enterprise_id,
  PCWSTR target_enterprise_id,
  ULONG caller_ui_policy,
  PVOID request_info,
  PVOID reserved,
  DWORD *result
) {
  (void)hwnd;
  (void)source_enterprise_id;
  (void)target_enterprise_id;
  (void)caller_ui_policy;
  (void)request_info;
  (void)reserved;

  if (!result) {
    return E_INVALIDARG;
  }

  *result = EDP_POLICY_RESULT_ALLOWED;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpRequestAccessForContext(
  HANDLE hwnd,
  const EDP_CONTEXT *source_context,
  const EDP_CONTEXT *target_context,
  ULONG caller_ui_policy,
  PVOID request_info,
  PVOID reserved,
  DWORD *result
) {
  (void)hwnd;
  (void)source_context;
  (void)target_context;
  (void)caller_ui_policy;
  (void)request_info;
  (void)reserved;

  if (!result) {
    return E_INVALIDARG;
  }

  *result = EDP_POLICY_RESULT_ALLOWED;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpSetEnterpriseIdForClipboard(
  PCWSTR enterprise_id
) {
  AcquireSRWLockExclusive(&g_edp_lock);
  if (enterprise_id && *enterprise_id) {
    size_t len = wcsnlen(enterprise_id, EDP_MAX_STR_CHARS - 1);
    memcpy(g_clip.EnterpriseId, enterprise_id, len * sizeof(WCHAR));
    g_clip.EnterpriseId[len] = 0;
    g_clip.HasEnterpriseId = TRUE;
  }
  else {
    g_clip.EnterpriseId[0] = 0;
    g_clip.HasEnterpriseId = FALSE;
  }
  ReleaseSRWLockExclusive(&g_edp_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpSetSourceAppIdForClipboard(
  PCWSTR source_app_id
) {
  AcquireSRWLockExclusive(&g_edp_lock);
  if (source_app_id && *source_app_id) {
    size_t len = wcsnlen(source_app_id, EDP_MAX_STR_CHARS - 1);
    memcpy(g_clip.SourceAppId, source_app_id, len * sizeof(WCHAR));
    g_clip.SourceAppId[len] = 0;
    g_clip.HasSourceAppId = TRUE;
  }
  else {
    g_clip.SourceAppId[0] = 0;
    g_clip.HasSourceAppId = FALSE;
  }
  ReleaseSRWLockExclusive(&g_edp_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EdpSetSourceIsEnlightenedForClipboard(
  BOOL is_enlightened
) {
  AcquireSRWLockExclusive(&g_edp_lock);
  g_clip.SourceIsEnlightened = is_enlightened ? TRUE : FALSE;
  ReleaseSRWLockExclusive(&g_edp_lock);
  return S_OK;
}

DECLSPEC_EXPORT void WINAPI EdpUtilFreeEnterpriseContext(
  EDP_ENTERPRISE_CONTEXT *context
) {
  if (!context) {
    return;
  }

  HANDLE heap = GetProcessHeap();
  if (context->Data) {
    for (ULONG i = 0; i < context->Data->Count; i++) {
      if (context->Data->Identities[i]) {
        HeapFree(heap, 0, context->Data->Identities[i]);
      }
    }
    HeapFree(heap, 0, context->Data);
  }
  HeapFree(heap, 0, context);
}

DECLSPEC_EXPORT NTSTATUS WINAPI EdpUtilGetEnterpriseContextByName(
  PCWSTR name,
  ULONG flags,
  EDP_ENTERPRISE_CONTEXT **context
) {
  (void)name;
  (void)flags;

  if (!context) {
    return STATUS_INVALID_PARAMETER;
  }

  HANDLE heap = GetProcessHeap();
  EDP_ENTERPRISE_CONTEXT *ctx = (EDP_ENTERPRISE_CONTEXT *)HeapAlloc(
    heap, HEAP_ZERO_MEMORY, sizeof(*ctx)
  );
  if (!ctx) {
    *context = nullptr;
    return STATUS_NO_MEMORY;
  }

  EDP_ENTERPRISE_CONTEXT_DATA *data = (EDP_ENTERPRISE_CONTEXT_DATA *)HeapAlloc(
    heap, HEAP_ZERO_MEMORY, sizeof(*data)
  );
  if (!data) {
    HeapFree(heap, 0, ctx);
    *context = nullptr;
    return STATUS_NO_MEMORY;
  }

  ctx->Data = data;
  *context = ctx;
  return STATUS_SUCCESS;
}
