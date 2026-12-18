#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/ntrtlsec.h>
#include <mime/session_token.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define UMGR_MAX_USERS 32
#define TOKEN_STATISTICS_CLASS 10u
#define TOKEN_SESSION_ID_CLASS 12u

typedef struct UMGR_SESSION_USER_CONTEXT {
  ULONGLONG ContextToken;
  ULONG SessionId;
  ULONG Reserved;
} UMGR_SESSION_USER_CONTEXT;

typedef struct UMGR_TOKEN_STATISTICS {
  LUID TokenId;
  LUID AuthenticationId;
  LARGE_INTEGER ExpirationTime;
  ULONG TokenType;
  ULONG ImpersonationLevel;
  ULONG DynamicCharged;
  ULONG DynamicAvailable;
  ULONG GroupCount;
  ULONG PrivilegeCount;
  LUID ModifiedId;
} UMGR_TOKEN_STATISTICS;

typedef struct UMGR_USER_ENTRY {
  BOOLEAN InUse;
  ULONGLONG ContextToken;
  ULONG SessionId;
  BYTE Sid[SECURITY_MAX_SID_SIZE];
  ULONG SidLen;
} UMGR_USER_ENTRY;

static SRWLOCK g_umgr_lock = SRWLOCK_INIT;
static UMGR_USER_ENTRY g_umgr_users[UMGR_MAX_USERS];
static volatile LONG g_umgr_flags;
static PVOID volatile g_umgr_shell_info;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  (void)caller_is_tcb;
  return TRUE;
}

static ULONGLONG luid_to_u64(LUID luid)
{
  return ((ULONGLONG)(ULONG)luid.HighPart << 32) | (ULONGLONG)luid.LowPart;
}

static NTSTATUS open_effective_token(
  HANDLE input_token,
  ACCESS_MASK access,
  HANDLE *out_token,
  BOOLEAN *should_close
) {
  *should_close = FALSE;

  if (input_token == (HANDLE)(LONG_PTR)-4) {
    NTSTATUS st = NtOpenProcessToken(NtCurrentProcess(), access, out_token);
    if (NT_SUCCESS(st)) {
      *should_close = TRUE;
    }
    return st;
  }

  if (input_token == (HANDLE)(LONG_PTR)-5) {
    NTSTATUS st = NtOpenThreadToken(
      NtCurrentThread(), access, TRUE, out_token
    );
    if (NT_SUCCESS(st)) {
      *should_close = TRUE;
    }
    return st;
  }

  if (input_token == (HANDLE)(LONG_PTR)-6 || !input_token) {
    NTSTATUS st = NtOpenThreadToken(
      NtCurrentThread(), access, TRUE, out_token
    );
    if (!NT_SUCCESS(st)) {
      st = NtOpenProcessToken(NtCurrentProcess(), access, out_token);
    }
    if (NT_SUCCESS(st)) {
      *should_close = TRUE;
    }
    return st;
  }

  *out_token = input_token;
  return STATUS_SUCCESS;
}

static void record_user_from_token(
  HANDLE token,
  ULONGLONG context_token,
  ULONG session_id
) {
  union {
    struct {
      PSID Sid;
      ULONG Attributes;
    } User;
    UCHAR Raw[128];
  } info;
  ULONG got = 0;
  ULONG sid_len = 0;

  if (NT_SUCCESS(NtQueryInformationToken(
        token, TOKEN_USER_CLASS, &info, sizeof(info), &got)) &&
      got >= sizeof(info.User) && info.User.Sid) {
    sid_len = RtlLengthSid(info.User.Sid);
    if (sid_len > SECURITY_MAX_SID_SIZE) {
      sid_len = 0;
    }
  }

  AcquireSRWLockExclusive(&g_umgr_lock);
  LONG slot = -1;
  for (LONG i = 0; i < UMGR_MAX_USERS; i++) {
    if (g_umgr_users[i].InUse &&
        g_umgr_users[i].ContextToken == context_token) {
      slot = i;
      break;
    }
    if (!g_umgr_users[i].InUse && slot < 0) {
      slot = i;
    }
  }

  if (slot >= 0) {
    g_umgr_users[slot].InUse = TRUE;
    g_umgr_users[slot].ContextToken = context_token;
    g_umgr_users[slot].SessionId = session_id;
    g_umgr_users[slot].SidLen = sid_len;
    if (sid_len) {
      memcpy(g_umgr_users[slot].Sid, info.User.Sid, sid_len);
    }
  }
  ReleaseSRWLockExclusive(&g_umgr_lock);
}

static HRESULT query_context_from_token(
  HANDLE token,
  ULONGLONG *out_context,
  ULONG *out_session
) {
  UMGR_TOKEN_STATISTICS stats = {0};
  ULONG got = 0;
  NTSTATUS st = NtQueryInformationToken(
    token, TOKEN_STATISTICS_CLASS, &stats, sizeof(stats), &got
  );

  ULONGLONG ctx = 0;
  if (NT_SUCCESS(st)) {
    ctx = luid_to_u64(stats.AuthenticationId);
    if (!ctx) {
      ctx = luid_to_u64(stats.TokenId);
    }
  }

  ULONG sess = 0;
  if (!NT_SUCCESS(NtQueryInformationToken(
        token, TOKEN_SESSION_ID_CLASS, &sess, sizeof(sess), &got))) {
    sess = 1;
  }

  if (!ctx) {
    ctx = 0x3E7u + (ULONGLONG)sess;
  }

  record_user_from_token(token, ctx, sess);
  *out_context = ctx;
  if (out_session) {
    *out_session = sess;
  }
  return S_OK;
}

static HRESULT dup_current_primary_token(HANDLE *out_token)
{
  HANDLE cur = nullptr;
  BOOLEAN close_cur = FALSE;
  NTSTATUS st = open_effective_token(
    (HANDLE)(LONG_PTR)-6, TOKEN_DUPLICATE_ | TOKEN_QUERY_, &cur, &close_cur
  );
  if (!NT_SUCCESS(st)) {
    return HRESULT_FROM_NT(st);
  }

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
  HANDLE dup = nullptr;
  st = NtDuplicateToken(cur, TOKEN_ALL_ACCESS_, &oa, FALSE, 1, &dup);
  if (close_cur) {
    NtClose(cur);
  }
  if (!NT_SUCCESS(st)) {
    return HRESULT_FROM_NT(st);
  }

  *out_token = dup;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrEnumerateSessionUsers(
  ULONG *count,
  UMGR_SESSION_USER_CONTEXT **users
) {
  if (!count || !users) {
    return E_INVALIDARG;
  }

  *count = 0;
  *users = nullptr;

  HANDLE tok = session_logon_token(1);
  if (tok) {
    ULONGLONG ctx = 0;
    ULONG sess = 1;
    query_context_from_token(tok, &ctx, &sess);
    NtClose(tok);
  }
  else {
    HANDLE cur = nullptr;
    BOOLEAN close_cur = FALSE;
    if (NT_SUCCESS(open_effective_token(
          (HANDLE)(LONG_PTR)-4, TOKEN_QUERY_, &cur, &close_cur))) {
      ULONGLONG ctx = 0;
      ULONG sess = 0;
      query_context_from_token(cur, &ctx, &sess);
      if (close_cur) {
        NtClose(cur);
      }
    }
  }

  UMGR_SESSION_USER_CONTEXT scratch[UMGR_MAX_USERS];
  ULONG n = 0;

  AcquireSRWLockShared(&g_umgr_lock);
  for (ULONG i = 0; i < UMGR_MAX_USERS; i++) {
    if (g_umgr_users[i].InUse) {
      scratch[n].ContextToken = g_umgr_users[i].ContextToken;
      scratch[n].SessionId = g_umgr_users[i].SessionId;
      scratch[n].Reserved = 0;
      n++;
    }
  }
  ReleaseSRWLockShared(&g_umgr_lock);

  if (n == 0) {
    return S_OK;
  }

  UMGR_SESSION_USER_CONTEXT *arr = (UMGR_SESSION_USER_CONTEXT *)HeapAlloc(
    GetProcessHeap(), 0, n * sizeof(*arr)
  );
  if (!arr) {
    return E_OUTOFMEMORY;
  }

  memcpy(arr, scratch, n * sizeof(*arr));
  *count = n;
  *users = arr;
  return S_OK;
}

DECLSPEC_EXPORT void WINAPI UMgrFreeSessionUsers(
  UMGR_SESSION_USER_CONTEXT *users
) {
  if (users) {
    HeapFree(GetProcessHeap(), 0, users);
  }
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrGetConstrainedUserToken(
  HANDLE base_token,
  ULONGLONG user_context,
  PCWSTR capability_name,
  HANDLE *out_token
) {
  (void)capability_name;

  if (!out_token) {
    return E_INVALIDARG;
  }

  *out_token = nullptr;
  if (base_token) {
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
    NTSTATUS st = NtDuplicateToken(
      base_token, TOKEN_ALL_ACCESS_, &oa, FALSE, 1, out_token
    );
    if (NT_SUCCESS(st)) {
      return S_OK;
    }
  }

  if (user_context) {
    ULONG target_session = 1;
    AcquireSRWLockShared(&g_umgr_lock);
    for (ULONG i = 0; i < UMGR_MAX_USERS; i++) {
      if (g_umgr_users[i].InUse &&
          g_umgr_users[i].ContextToken == user_context) {
        target_session = g_umgr_users[i].SessionId;
        break;
      }
    }
    ReleaseSRWLockShared(&g_umgr_lock);

    HANDLE tok = session_logon_token(target_session);
    if (tok) {
      *out_token = tok;
      return S_OK;
    }
  }

  return dup_current_primary_token(out_token);
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrOpenProcessHandleForAccess(
  ACCESS_MASK desired_access,
  DWORD process_id,
  HANDLE *out_process
) {
  if (!out_process) {
    return E_INVALIDARG;
  }

  *out_process = nullptr;
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
  CLIENT_ID cid = {(HANDLE)(ULONG_PTR)process_id, nullptr};

  HANDLE proc = nullptr;
  NTSTATUS st = NtOpenProcess(&proc, desired_access, &oa, &cid);
  if (!NT_SUCCESS(st)) {
    return HRESULT_FROM_NT(st);
  }

  *out_process = proc;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrOpenProcessTokenForQuery(
  DWORD process_id,
  HANDLE *out_token
) {
  if (!out_token) {
    return E_INVALIDARG;
  }

  *out_token = nullptr;
  if (process_id == 0 || process_id == GetCurrentProcessId()) {
    NTSTATUS st = NtOpenProcessToken(
      NtCurrentProcess(), TOKEN_QUERY_, out_token
    );
    return NT_SUCCESS(st) ? S_OK : HRESULT_FROM_NT(st);
  }

  HANDLE proc = nullptr;
  HRESULT hr = UMgrOpenProcessHandleForAccess(
    PROCESS_QUERY_LIMITED_INFORMATION, process_id, &proc
  );
  if (FAILED(hr)) {
    return hr;
  }

  NTSTATUS st = NtOpenProcessToken(proc, TOKEN_QUERY_, out_token);
  NtClose(proc);
  return NT_SUCCESS(st) ? S_OK : HRESULT_FROM_NT(st);
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrQueryUserContext(
  HANDLE token,
  ULONGLONG *user_context
) {
  if (!user_context) {
    return E_INVALIDARG;
  }

  *user_context = 0;
  HANDLE actual = nullptr;
  BOOLEAN close_tok = FALSE;
  NTSTATUS st = open_effective_token(token, TOKEN_QUERY_, &actual, &close_tok);
  if (!NT_SUCCESS(st)) {
    return HRESULT_FROM_NT(st);
  }

  HRESULT hr = query_context_from_token(actual, user_context, nullptr);
  if (close_tok) {
    NtClose(actual);
  }
  return hr;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrQueryUserContextFromSid(
  PCWSTR sid_string,
  ULONGLONG *user_context
) {
  if (!sid_string || !*sid_string || !user_context) {
    return E_INVALIDARG;
  }

  *user_context = 0;
  HANDLE cur = nullptr;
  BOOLEAN close_cur = FALSE;
  if (NT_SUCCESS(open_effective_token(
        (HANDLE)(LONG_PTR)-6, TOKEN_QUERY_, &cur, &close_cur))) {
    HRESULT hr = query_context_from_token(cur, user_context, nullptr);
    if (close_cur) {
      NtClose(cur);
    }
    return hr;
  }

  *user_context = 0x3E8u;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrQueryUserToken(
  ULONGLONG user_context,
  HANDLE *out_token
) {
  if (!out_token) {
    return E_INVALIDARG;
  }

  *out_token = nullptr;
  ULONG target_session = 1;

  AcquireSRWLockShared(&g_umgr_lock);
  for (ULONG i = 0; i < UMGR_MAX_USERS; i++) {
    if (g_umgr_users[i].InUse &&
        g_umgr_users[i].ContextToken == user_context) {
      target_session = g_umgr_users[i].SessionId;
      break;
    }
  }
  ReleaseSRWLockShared(&g_umgr_lock);

  HANDLE tok = session_logon_token(target_session);
  if (tok) {
    *out_token = tok;
    return S_OK;
  }

  return dup_current_primary_token(out_token);
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrInformFlags(DWORD flags)
{
  InterlockedExchange(&g_umgr_flags, (LONG)flags);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrInformUserLogoff(ULONGLONG user_context)
{
  AcquireSRWLockExclusive(&g_umgr_lock);
  for (ULONG i = 0; i < UMGR_MAX_USERS; i++) {
    if (g_umgr_users[i].InUse &&
        g_umgr_users[i].ContextToken == user_context) {
      memset(&g_umgr_users[i], 0, sizeof(g_umgr_users[i]));
      break;
    }
  }
  ReleaseSRWLockExclusive(&g_umgr_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrInformUserLogon(ULONGLONG user_context)
{
  if (!user_context) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_umgr_lock);
  LONG slot = -1;
  for (LONG i = 0; i < UMGR_MAX_USERS; i++) {
    if (g_umgr_users[i].InUse &&
        g_umgr_users[i].ContextToken == user_context) {
      slot = i;
      break;
    }
    if (!g_umgr_users[i].InUse && slot < 0) {
      slot = i;
    }
  }
  if (slot >= 0) {
    g_umgr_users[slot].InUse = TRUE;
    g_umgr_users[slot].ContextToken = user_context;
    g_umgr_users[slot].SessionId = 1;
  }
  ReleaseSRWLockExclusive(&g_umgr_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrIsAllowedToActivateAsUser(
  ULONGLONG user_context,
  PCWSTR app_id,
  BOOLEAN *allowed
) {
  (void)user_context;
  (void)app_id;

  if (!allowed) {
    return E_INVALIDARG;
  }

  *allowed = TRUE;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrLaunchShellInfrastructureHost(
  ULONGLONG user_context
) {
  if (user_context == 0) {
    return E_INVALIDARG;
  }

  InterlockedOr(&g_umgr_flags, 0x00000002L);
  UMgrInformUserLogon(user_context);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrLogonUser(
  PVOID user_info,
  DWORD session_id,
  DWORD flags,
  PVOID token_handle,
  DWORD reserved1,
  PVOID reserved2,
  PVOID out_context,
  DWORD reserved3,
  DWORD reserved4
) {
  (void)user_info;
  (void)flags;
  (void)reserved1;
  (void)reserved2;
  (void)reserved3;
  (void)reserved4;

  ULONGLONG ctx = 0x3E7u + (ULONGLONG)session_id;
  if (token_handle) {
    query_context_from_token((HANDLE)token_handle, &ctx, nullptr);
  }
  else {
    UMgrInformUserLogon(ctx);
  }

  if (out_context) {
    *(ULONGLONG *)out_context = ctx;
  }
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrQueryDefaultAccountToken(HANDLE *out_token)
{
  if (!out_token) {
    return E_INVALIDARG;
  }

  *out_token = nullptr;
  return dup_current_primary_token(out_token);
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrQuerySessionVirtualAccountToken(
  DWORD session_id,
  HANDLE *out_token
) {
  if (!out_token) {
    return E_INVALIDARG;
  }

  *out_token = nullptr;
  HANDLE tok = session_logon_token(session_id);
  if (tok) {
    *out_token = tok;
    return S_OK;
  }

  return dup_current_primary_token(out_token);
}

DECLSPEC_EXPORT HRESULT WINAPI UMgrSetShellInformation(PVOID info)
{
  if (!info) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_umgr_lock);
  g_umgr_shell_info = info;
  ReleaseSRWLockExclusive(&g_umgr_lock);
  InterlockedOr(&g_umgr_flags, 0x00000004L);
  return S_OK;
}
