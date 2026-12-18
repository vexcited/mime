#include <mime/win32/winbase.h>
#include <mime/ntapi.h>

#define KTM_TM_ALL_ACCESS 0x000F003Fu
#define KTM_TX_ALL_ACCESS 0x001F003Fu
#define KTM_RM_ALL_ACCESS 0x001F007Fu
#define KTM_EN_ALL_ACCESS 0x000F001Fu
#define KTM_MAX_DESC_CHARS 64u
#define KTM_OBJ_NAME_EXISTS ((NTSTATUS)0x40000000L)
#define KTM_STATUS_TIMEOUT ((NTSTATUS)0x00000102L)
#define KTM_STATUS_PENDING ((NTSTATUS)0x00000103L)
#define KTM_STATUS_PROC_NOT_FOUND ((NTSTATUS)0xC000007AL)

typedef struct KTM_TM_BASIC_INFO {
  GUID TmIdentity;
  LARGE_INTEGER VirtualClock;
} KTM_TM_BASIC_INFO;

typedef struct KTM_TX_BASIC_INFO {
  GUID TransactionId;
  DWORD State;
  DWORD Outcome;
} KTM_TX_BASIC_INFO;

typedef struct KTM_TX_PROPERTIES {
  DWORD IsolationLevel;
  DWORD IsolationFlags;
  LARGE_INTEGER Timeout;
  DWORD Outcome;
  DWORD DescriptionLength;
  WCHAR Description[KTM_MAX_DESC_CHARS + 1];
} KTM_TX_PROPERTIES;

typedef struct KTM_EN_BASIC_INFO {
  GUID EnlistmentId;
  GUID TransactionId;
  GUID ResourceManagerId;
} KTM_EN_BASIC_INFO;

typedef struct KTM_RM_COMPLETION_INFO {
  HANDLE IoCompletionPortHandle;
  ULONG_PTR CompletionKey;
} KTM_RM_COMPLETION_INFO;

typedef NTSTATUS (NTAPI *PFN_NtCreateTransactionManager)(
  PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PUNICODE_STRING, ULONG, ULONG
);
typedef NTSTATUS (NTAPI *PFN_NtOpenTransactionManager)(
  PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PUNICODE_STRING, PGUID, ULONG
);
typedef NTSTATUS (NTAPI *PFN_NtRenameTransactionManager)(
  PUNICODE_STRING, PGUID
);
typedef NTSTATUS (NTAPI *PFN_NtRollforwardTransactionManager)(
  HANDLE, PLARGE_INTEGER
);
typedef NTSTATUS (NTAPI *PFN_NtRecoverTransactionManager)(HANDLE);
typedef NTSTATUS (NTAPI *PFN_NtQueryInformationTransactionManager)(
  HANDLE, ULONG, PVOID, ULONG, PULONG
);
typedef NTSTATUS (NTAPI *PFN_NtCreateResourceManager)(
  PHANDLE, ACCESS_MASK, HANDLE, PGUID, POBJECT_ATTRIBUTES, ULONG,
  PUNICODE_STRING
);
typedef NTSTATUS (NTAPI *PFN_NtOpenResourceManager)(
  PHANDLE, ACCESS_MASK, HANDLE, PGUID, POBJECT_ATTRIBUTES
);
typedef NTSTATUS (NTAPI *PFN_NtRecoverResourceManager)(HANDLE);
typedef NTSTATUS (NTAPI *PFN_NtGetNotificationResourceManager)(
  HANDLE, PVOID, ULONG, PLARGE_INTEGER, PULONG, ULONG, ULONG_PTR
);
typedef NTSTATUS (NTAPI *PFN_NtSetInformationResourceManager)(
  HANDLE, ULONG, PVOID, ULONG
);
typedef NTSTATUS (NTAPI *PFN_NtCreateTransaction)(
  PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PGUID, HANDLE, ULONG, ULONG,
  ULONG, PLARGE_INTEGER, PUNICODE_STRING
);
typedef NTSTATUS (NTAPI *PFN_NtOpenTransaction)(
  PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PGUID, HANDLE
);
typedef NTSTATUS (NTAPI *PFN_NtCommitTransaction)(HANDLE, BOOLEAN);
typedef NTSTATUS (NTAPI *PFN_NtRollbackTransaction)(HANDLE, BOOLEAN);
typedef NTSTATUS (NTAPI *PFN_NtQueryInformationTransaction)(
  HANDLE, ULONG, PVOID, ULONG, PULONG
);
typedef NTSTATUS (NTAPI *PFN_NtSetInformationTransaction)(
  HANDLE, ULONG, PVOID, ULONG
);
typedef NTSTATUS (NTAPI *PFN_NtCreateEnlistment)(
  PHANDLE, ACCESS_MASK, HANDLE, HANDLE, POBJECT_ATTRIBUTES, ULONG, ULONG, PVOID
);
typedef NTSTATUS (NTAPI *PFN_NtOpenEnlistment)(
  PHANDLE, ACCESS_MASK, HANDLE, PGUID, POBJECT_ATTRIBUTES
);
typedef NTSTATUS (NTAPI *PFN_NtQueryInformationEnlistment)(
  HANDLE, ULONG, PVOID, ULONG, PULONG
);
typedef NTSTATUS (NTAPI *PFN_NtSetInformationEnlistment)(
  HANDLE, ULONG, PVOID, ULONG
);
typedef NTSTATUS (NTAPI *PFN_NtRecoverEnlistment)(HANDLE, PVOID);
typedef NTSTATUS (NTAPI *PFN_NtPrePrepareEnlistment)(HANDLE, PLARGE_INTEGER);
typedef NTSTATUS (NTAPI *PFN_NtPrepareEnlistment)(HANDLE, PLARGE_INTEGER);
typedef NTSTATUS (NTAPI *PFN_NtCommitEnlistment)(HANDLE, PLARGE_INTEGER);
typedef NTSTATUS (NTAPI *PFN_NtRollbackEnlistment)(HANDLE, PLARGE_INTEGER);
typedef NTSTATUS (NTAPI *PFN_NtPrePrepareComplete)(HANDLE, PLARGE_INTEGER);
typedef NTSTATUS (NTAPI *PFN_NtPrepareComplete)(HANDLE, PLARGE_INTEGER);
typedef NTSTATUS (NTAPI *PFN_NtCommitComplete)(HANDLE, PLARGE_INTEGER);
typedef NTSTATUS (NTAPI *PFN_NtRollbackComplete)(HANDLE, PLARGE_INTEGER);
typedef NTSTATUS (NTAPI *PFN_NtReadOnlyEnlistment)(HANDLE, PLARGE_INTEGER);
typedef NTSTATUS (NTAPI *PFN_NtSinglePhaseReject)(HANDLE, PLARGE_INTEGER);

#ifdef _WIN64

NTSYSAPI NTSTATUS NTAPI NtCreateTransactionManager(
  PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PUNICODE_STRING, ULONG, ULONG
);
NTSYSAPI NTSTATUS NTAPI NtOpenTransactionManager(
  PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PUNICODE_STRING, PGUID, ULONG
);
NTSYSAPI NTSTATUS NTAPI NtRenameTransactionManager(PUNICODE_STRING, PGUID);
NTSYSAPI NTSTATUS NTAPI NtRollforwardTransactionManager(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtRecoverTransactionManager(HANDLE);
NTSYSAPI NTSTATUS NTAPI NtQueryInformationTransactionManager(
  HANDLE, ULONG, PVOID, ULONG, PULONG
);
NTSYSAPI NTSTATUS NTAPI NtCreateResourceManager(
  PHANDLE, ACCESS_MASK, HANDLE, PGUID, POBJECT_ATTRIBUTES, ULONG,
  PUNICODE_STRING
);
NTSYSAPI NTSTATUS NTAPI NtOpenResourceManager(
  PHANDLE, ACCESS_MASK, HANDLE, PGUID, POBJECT_ATTRIBUTES
);
NTSYSAPI NTSTATUS NTAPI NtRecoverResourceManager(HANDLE);
NTSYSAPI NTSTATUS NTAPI NtGetNotificationResourceManager(
  HANDLE, PVOID, ULONG, PLARGE_INTEGER, PULONG, ULONG, ULONG_PTR
);
NTSYSAPI NTSTATUS NTAPI NtSetInformationResourceManager(
  HANDLE, ULONG, PVOID, ULONG
);
NTSYSAPI NTSTATUS NTAPI NtCreateTransaction(
  PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PGUID, HANDLE, ULONG, ULONG,
  ULONG, PLARGE_INTEGER, PUNICODE_STRING
);
NTSYSAPI NTSTATUS NTAPI NtOpenTransaction(
  PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PGUID, HANDLE
);
NTSYSAPI NTSTATUS NTAPI NtCommitTransaction(HANDLE, BOOLEAN);
NTSYSAPI NTSTATUS NTAPI NtRollbackTransaction(HANDLE, BOOLEAN);
NTSYSAPI NTSTATUS NTAPI NtQueryInformationTransaction(
  HANDLE, ULONG, PVOID, ULONG, PULONG
);
NTSYSAPI NTSTATUS NTAPI NtSetInformationTransaction(
  HANDLE, ULONG, PVOID, ULONG
);
NTSYSAPI NTSTATUS NTAPI NtCreateEnlistment(
  PHANDLE, ACCESS_MASK, HANDLE, HANDLE, POBJECT_ATTRIBUTES, ULONG, ULONG, PVOID
);
NTSYSAPI NTSTATUS NTAPI NtOpenEnlistment(
  PHANDLE, ACCESS_MASK, HANDLE, PGUID, POBJECT_ATTRIBUTES
);
NTSYSAPI NTSTATUS NTAPI NtQueryInformationEnlistment(
  HANDLE, ULONG, PVOID, ULONG, PULONG
);
NTSYSAPI NTSTATUS NTAPI NtSetInformationEnlistment(HANDLE, ULONG, PVOID, ULONG);
NTSYSAPI NTSTATUS NTAPI NtRecoverEnlistment(HANDLE, PVOID);
NTSYSAPI NTSTATUS NTAPI NtPrePrepareEnlistment(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtPrepareEnlistment(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtCommitEnlistment(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtRollbackEnlistment(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtPrePrepareComplete(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtPrepareComplete(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtCommitComplete(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtRollbackComplete(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtReadOnlyEnlistment(HANDLE, PLARGE_INTEGER);
NTSYSAPI NTSTATUS NTAPI NtSinglePhaseReject(HANDLE, PLARGE_INTEGER);

#define KTM_CALL(fn, ...) fn(__VA_ARGS__)

#else

#define KTM_SYSCALL_LIST(X) \
  X(NtCreateTransactionManager) \
  X(NtOpenTransactionManager) \
  X(NtRenameTransactionManager) \
  X(NtRollforwardTransactionManager) \
  X(NtRecoverTransactionManager) \
  X(NtQueryInformationTransactionManager) \
  X(NtCreateResourceManager) \
  X(NtOpenResourceManager) \
  X(NtRecoverResourceManager) \
  X(NtGetNotificationResourceManager) \
  X(NtSetInformationResourceManager) \
  X(NtCreateTransaction) \
  X(NtOpenTransaction) \
  X(NtCommitTransaction) \
  X(NtRollbackTransaction) \
  X(NtQueryInformationTransaction) \
  X(NtSetInformationTransaction) \
  X(NtCreateEnlistment) \
  X(NtOpenEnlistment) \
  X(NtQueryInformationEnlistment) \
  X(NtSetInformationEnlistment) \
  X(NtRecoverEnlistment) \
  X(NtPrePrepareEnlistment) \
  X(NtPrepareEnlistment) \
  X(NtCommitEnlistment) \
  X(NtRollbackEnlistment) \
  X(NtPrePrepareComplete) \
  X(NtPrepareComplete) \
  X(NtCommitComplete) \
  X(NtRollbackComplete) \
  X(NtReadOnlyEnlistment) \
  X(NtSinglePhaseReject)

typedef struct KTM_SYSCALLS {
#define KTM_FIELD(name) PFN_##name p##name;
  KTM_SYSCALL_LIST(KTM_FIELD)
#undef KTM_FIELD
} KTM_SYSCALLS;

static KTM_SYSCALLS g_ktm;
static INIT_ONCE g_ktm_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK ktm_init_syscalls(
  PINIT_ONCE once, PVOID param, PVOID *ctx
) {
  (void)once;
  (void)param;
  (void)ctx;
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (!ntdll) {
    return TRUE;
  }

#define KTM_LOAD(name) \
  g_ktm.p##name = (PFN_##name)(PVOID)GetProcAddress(ntdll, #name);
  KTM_SYSCALL_LIST(KTM_LOAD)
#undef KTM_LOAD
  return TRUE;
}

static void ktm_ensure_syscalls(void)
{
  InitOnceExecuteOnce(&g_ktm_once, ktm_init_syscalls, nullptr, nullptr);
}

#define KTM_CALL(fn, ...) \
  (ktm_ensure_syscalls(), \
   g_ktm.p##fn ? g_ktm.p##fn(__VA_ARGS__) : KTM_STATUS_PROC_NOT_FOUND)

#endif

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, PVOID reserved)
{
  (void)instance;
  (void)reserved;
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }

  return TRUE;
}

static void ktm_init_oa(
  POBJECT_ATTRIBUTES oa, LPSECURITY_ATTRIBUTES sa
) {
  ULONG attrs = (sa && sa->bInheritHandle) ? OBJ_INHERIT : 0;
  PVOID sd = sa ? sa->lpSecurityDescriptor : nullptr;
  InitializeObjectAttributes(oa, nullptr, attrs, nullptr, sd);
}

static BOOL ktm_finish_bool(NTSTATUS status)
{
  if (!NT_SUCCESS(status)) {
    SetLastError(RtlNtStatusToDosError(status));
    return FALSE;
  }

  return TRUE;
}

static HANDLE ktm_finish_create(NTSTATUS status, HANDLE handle)
{
  if (!NT_SUCCESS(status)) {
    SetLastError(RtlNtStatusToDosError(status));
    return INVALID_HANDLE_VALUE;
  }

  SetLastError(
    status == KTM_OBJ_NAME_EXISTS ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS
  );
  return handle;
}

static HANDLE ktm_finish_open(NTSTATUS status, HANDLE handle)
{
  if (!NT_SUCCESS(status)) {
    SetLastError(RtlNtStatusToDosError(status));
    return INVALID_HANDLE_VALUE;
  }

  return handle;
}

HANDLE WINAPI CreateTransaction(
  LPSECURITY_ATTRIBUTES lpTransactionAttributes,
  PGUID UOW,
  DWORD CreateOptions,
  DWORD IsolationLevel,
  DWORD IsolationFlags,
  DWORD Timeout,
  LPWSTR Description
) {
  if (UOW) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return INVALID_HANDLE_VALUE;
  }

  OBJECT_ATTRIBUTES oa;
  ktm_init_oa(&oa, lpTransactionAttributes);

  LARGE_INTEGER timeout_li;
  PLARGE_INTEGER p_timeout = nullptr;
  if (Timeout != 0 && Timeout != INFINITE) {
    timeout_li.QuadPart = -(LONGLONG)Timeout * 10000LL;
    p_timeout = &timeout_li;
  }

  UNICODE_STRING desc_us;
  PUNICODE_STRING p_desc = nullptr;
  if (Description) {
    NTSTATUS str_status = RtlInitUnicodeStringEx(&desc_us, Description);
    if (!NT_SUCCESS(str_status)) {
      SetLastError(RtlNtStatusToDosError(str_status));
      return INVALID_HANDLE_VALUE;
    }

    p_desc = &desc_us;
  }

  HANDLE handle = INVALID_HANDLE_VALUE;
  NTSTATUS status = KTM_CALL(
    NtCreateTransaction,
    &handle,
    KTM_TX_ALL_ACCESS,
    &oa,
    nullptr,
    nullptr,
    CreateOptions,
    IsolationLevel,
    IsolationFlags,
    p_timeout,
    p_desc
  );
  return ktm_finish_create(status, handle);
}

HANDLE WINAPI OpenTransaction(DWORD dwDesiredAccess, PGUID TransactionId)
{
  if (!TransactionId) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return INVALID_HANDLE_VALUE;
  }

  OBJECT_ATTRIBUTES oa;
  ktm_init_oa(&oa, nullptr);

  HANDLE handle = INVALID_HANDLE_VALUE;
  NTSTATUS status = KTM_CALL(
    NtOpenTransaction,
    &handle,
    dwDesiredAccess,
    &oa,
    TransactionId,
    nullptr
  );
  return ktm_finish_open(status, handle);
}

BOOL WINAPI CommitTransaction(HANDLE TransactionHandle)
{
  return ktm_finish_bool(
    KTM_CALL(NtCommitTransaction, TransactionHandle, TRUE)
  );
}

BOOL WINAPI CommitTransactionAsync(HANDLE TransactionHandle)
{
  return ktm_finish_bool(
    KTM_CALL(NtCommitTransaction, TransactionHandle, FALSE)
  );
}

BOOL WINAPI RollbackTransaction(HANDLE TransactionHandle)
{
  return ktm_finish_bool(
    KTM_CALL(NtRollbackTransaction, TransactionHandle, TRUE)
  );
}

BOOL WINAPI RollbackTransactionAsync(HANDLE TransactionHandle)
{
  return ktm_finish_bool(
    KTM_CALL(NtRollbackTransaction, TransactionHandle, FALSE)
  );
}

BOOL WINAPI GetTransactionId(HANDLE TransactionHandle, PGUID TransactionId)
{
  if (!TransactionId) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  KTM_TX_BASIC_INFO info = {};
  ULONG ret_len = 0;
  NTSTATUS status = KTM_CALL(
    NtQueryInformationTransaction,
    TransactionHandle,
    0,
    &info,
    (ULONG)sizeof(info),
    &ret_len
  );
  if (!NT_SUCCESS(status)) {
    SetLastError(RtlNtStatusToDosError(status));
    return FALSE;
  }

  *TransactionId = info.TransactionId;
  return TRUE;
}

BOOL WINAPI GetTransactionInformation(
  HANDLE TransactionHandle,
  PDWORD Outcome,
  PDWORD IsolationLevel,
  PDWORD IsolationFlags,
  PDWORD Timeout,
  DWORD BufferLength,
  LPWSTR Description
) {
  KTM_TX_PROPERTIES info = {};
  NTSTATUS status = KTM_CALL(
    NtQueryInformationTransaction,
    TransactionHandle,
    1,
    &info,
    (ULONG)sizeof(info),
    nullptr
  );
  if (!NT_SUCCESS(status)) {
    SetLastError(RtlNtStatusToDosError(status));
    return FALSE;
  }

  if (Outcome) {
    *Outcome = info.Outcome;
  }

  if (IsolationLevel) {
    *IsolationLevel = info.IsolationLevel;
  }

  if (IsolationFlags) {
    *IsolationFlags = info.IsolationFlags;
  }

  if (Timeout) {
    if (info.Timeout.QuadPart == 0 || info.Timeout.QuadPart == -1LL) {
      *Timeout = INFINITE;
    }
    else {
      *Timeout = (DWORD)(-info.Timeout.QuadPart / 10000LL);
    }
  }

  if (Description) {
    SIZE_T desc_bytes = info.DescriptionLength;
    SIZE_T max_bytes = (SIZE_T)BufferLength * sizeof(WCHAR);
    if (desc_bytes + sizeof(WCHAR) > max_bytes) {
      SetLastError(ERROR_INSUFFICIENT_BUFFER);
      return FALSE;
    }

    if (desc_bytes > 0) {
      memcpy(Description, info.Description, desc_bytes);
    }

    Description[desc_bytes / sizeof(WCHAR)] = L'\0';
  }

  return TRUE;
}

BOOL WINAPI SetTransactionInformation(
  HANDLE TransactionHandle,
  DWORD IsolationLevel,
  DWORD IsolationFlags,
  DWORD Timeout,
  LPWSTR Description
) {
  KTM_TX_PROPERTIES info = {};
  info.IsolationLevel = IsolationLevel;
  info.IsolationFlags = IsolationFlags;
  if (Timeout != 0 && Timeout != INFINITE) {
    info.Timeout.QuadPart = -(LONGLONG)Timeout * 10000LL;
  }

  ULONG length = (ULONG)offsetof(KTM_TX_PROPERTIES, Description) + 8u;
  if (Description) {
    SIZE_T chars = 0;
    while (chars < KTM_MAX_DESC_CHARS && Description[chars] != L'\0') {
      chars++;
    }

    if (Description[chars] != L'\0') {
      SetLastError(ERROR_INVALID_PARAMETER);
      return FALSE;
    }

    if (chars > 0) {
      memcpy(info.Description, Description, chars * sizeof(WCHAR));
    }

    info.Description[chars] = L'\0';
    info.DescriptionLength = (DWORD)(chars * sizeof(WCHAR));
    ULONG needed =
      (ULONG)offsetof(KTM_TX_PROPERTIES, Description) + info.DescriptionLength;
    if (needed > length) {
      length = needed;
    }
  }

  return ktm_finish_bool(
    KTM_CALL(NtSetInformationTransaction, TransactionHandle, 1, &info, length)
  );
}

HANDLE WINAPI CreateTransactionManager(
  LPSECURITY_ATTRIBUTES lpTransactionAttributes,
  LPWSTR LogFileName,
  ULONG CreateOptions,
  ULONG CommitStrength
) {
  UNICODE_STRING nt_path = {};
  PUNICODE_STRING p_path = nullptr;
  if (LogFileName) {
    NTSTATUS path_status = RtlDosPathNameToNtPathName_U_WithStatus(
      LogFileName, &nt_path, nullptr, nullptr
    );
    if (!NT_SUCCESS(path_status)) {
      SetLastError(RtlNtStatusToDosError(path_status));
      return INVALID_HANDLE_VALUE;
    }

    p_path = &nt_path;
  }

  OBJECT_ATTRIBUTES oa;
  ktm_init_oa(&oa, lpTransactionAttributes);

  HANDLE handle = INVALID_HANDLE_VALUE;
  NTSTATUS status = KTM_CALL(
    NtCreateTransactionManager,
    &handle,
    KTM_TM_ALL_ACCESS,
    &oa,
    p_path,
    CreateOptions,
    CommitStrength
  );

  if (nt_path.Buffer) {
    RtlFreeHeap(GetProcessHeap(), 0, nt_path.Buffer);
  }

  return ktm_finish_create(status, handle);
}

HANDLE WINAPI OpenTransactionManager(
  LPWSTR LogFileName,
  ACCESS_MASK DesiredAccess,
  ULONG OpenOptions
) {
  if (!LogFileName) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return INVALID_HANDLE_VALUE;
  }

  UNICODE_STRING nt_path = {};
  NTSTATUS path_status = RtlDosPathNameToNtPathName_U_WithStatus(
    LogFileName, &nt_path, nullptr, nullptr
  );
  if (!NT_SUCCESS(path_status)) {
    SetLastError(RtlNtStatusToDosError(path_status));
    return INVALID_HANDLE_VALUE;
  }

  OBJECT_ATTRIBUTES oa;
  ktm_init_oa(&oa, nullptr);

  HANDLE handle = INVALID_HANDLE_VALUE;
  NTSTATUS status = KTM_CALL(
    NtOpenTransactionManager,
    &handle,
    DesiredAccess,
    &oa,
    &nt_path,
    nullptr,
    OpenOptions
  );

  if (nt_path.Buffer) {
    RtlFreeHeap(GetProcessHeap(), 0, nt_path.Buffer);
  }

  return ktm_finish_open(status, handle);
}

HANDLE WINAPI OpenTransactionManagerById(
  PGUID TransactionManagerId,
  ACCESS_MASK DesiredAccess,
  ULONG OpenOptions
) {
  if (!TransactionManagerId) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return INVALID_HANDLE_VALUE;
  }

  OBJECT_ATTRIBUTES oa;
  ktm_init_oa(&oa, nullptr);

  HANDLE handle = INVALID_HANDLE_VALUE;
  NTSTATUS status = KTM_CALL(
    NtOpenTransactionManager,
    &handle,
    DesiredAccess,
    &oa,
    nullptr,
    TransactionManagerId,
    OpenOptions
  );
  return ktm_finish_open(status, handle);
}

BOOL WINAPI RenameTransactionManager(
  LPWSTR LogFileName, PGUID ExistingTransactionManagerGuid
) {
  if (!LogFileName) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  UNICODE_STRING nt_path = {};
  NTSTATUS path_status = RtlDosPathNameToNtPathName_U_WithStatus(
    LogFileName, &nt_path, nullptr, nullptr
  );
  if (!NT_SUCCESS(path_status)) {
    SetLastError(RtlNtStatusToDosError(path_status));
    return FALSE;
  }

  NTSTATUS status = KTM_CALL(
    NtRenameTransactionManager, &nt_path, ExistingTransactionManagerGuid
  );

  if (nt_path.Buffer) {
    RtlFreeHeap(GetProcessHeap(), 0, nt_path.Buffer);
  }

  return ktm_finish_bool(status);
}

BOOL WINAPI RollforwardTransactionManager(
  HANDLE TransactionManagerHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(
      NtRollforwardTransactionManager,
      TransactionManagerHandle,
      TmVirtualClock
    )
  );
}

BOOL WINAPI RecoverTransactionManager(HANDLE TransactionManagerHandle)
{
  return ktm_finish_bool(
    KTM_CALL(NtRecoverTransactionManager, TransactionManagerHandle)
  );
}

BOOL WINAPI GetCurrentClockTransactionManager(
  HANDLE TransactionManagerHandle, PLARGE_INTEGER TmVirtualClock
) {
  if (!TmVirtualClock) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  KTM_TM_BASIC_INFO info = {};
  NTSTATUS status = KTM_CALL(
    NtQueryInformationTransactionManager,
    TransactionManagerHandle,
    0,
    &info,
    (ULONG)sizeof(info),
    nullptr
  );
  if (!NT_SUCCESS(status)) {
    SetLastError(RtlNtStatusToDosError(status));
    return FALSE;
  }

  *TmVirtualClock = info.VirtualClock;
  return TRUE;
}

BOOL WINAPI GetTransactionManagerId(
  HANDLE TransactionManagerHandle, PGUID TransactionManagerId
) {
  if (!TransactionManagerId) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  KTM_TM_BASIC_INFO info = {};
  NTSTATUS status = KTM_CALL(
    NtQueryInformationTransactionManager,
    TransactionManagerHandle,
    0,
    &info,
    (ULONG)sizeof(info),
    nullptr
  );
  if (!NT_SUCCESS(status)) {
    SetLastError(RtlNtStatusToDosError(status));
    return FALSE;
  }

  *TransactionManagerId = info.TmIdentity;
  return TRUE;
}

HANDLE WINAPI CreateResourceManager(
  LPSECURITY_ATTRIBUTES lpResourceManagerAttributes,
  PGUID ResourceManagerId,
  DWORD CreateOptions,
  HANDLE TmHandle,
  LPWSTR Description
) {
  OBJECT_ATTRIBUTES oa;
  ktm_init_oa(&oa, lpResourceManagerAttributes);

  UNICODE_STRING desc_us;
  PUNICODE_STRING p_desc = nullptr;
  if (Description) {
    NTSTATUS str_status = RtlInitUnicodeStringEx(&desc_us, Description);
    if (!NT_SUCCESS(str_status)) {
      SetLastError(RtlNtStatusToDosError(str_status));
      return INVALID_HANDLE_VALUE;
    }

    p_desc = &desc_us;
  }

  HANDLE handle = INVALID_HANDLE_VALUE;
  NTSTATUS status = KTM_CALL(
    NtCreateResourceManager,
    &handle,
    KTM_RM_ALL_ACCESS,
    TmHandle,
    ResourceManagerId,
    &oa,
    CreateOptions,
    p_desc
  );
  return ktm_finish_create(status, handle);
}

HANDLE WINAPI OpenResourceManager(
  DWORD dwDesiredAccess, HANDLE TmHandle, PGUID ResourceManagerId
) {
  if (!ResourceManagerId) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return INVALID_HANDLE_VALUE;
  }

  OBJECT_ATTRIBUTES oa;
  ktm_init_oa(&oa, nullptr);

  HANDLE handle = INVALID_HANDLE_VALUE;
  NTSTATUS status = KTM_CALL(
    NtOpenResourceManager,
    &handle,
    dwDesiredAccess,
    TmHandle,
    ResourceManagerId,
    &oa
  );
  return ktm_finish_open(status, handle);
}

BOOL WINAPI RecoverResourceManager(HANDLE ResourceManagerHandle)
{
  return ktm_finish_bool(
    KTM_CALL(NtRecoverResourceManager, ResourceManagerHandle)
  );
}

BOOL WINAPI GetNotificationResourceManager(
  HANDLE ResourceManagerHandle,
  PVOID TransactionNotification,
  ULONG NotificationLength,
  DWORD dwMilliseconds,
  PULONG ReturnLength
) {
  LARGE_INTEGER timeout_li;
  PLARGE_INTEGER p_timeout = nullptr;
  if (dwMilliseconds != INFINITE) {
    timeout_li.QuadPart = -(LONGLONG)dwMilliseconds * 10000LL;
    p_timeout = &timeout_li;
  }

  NTSTATUS status = KTM_CALL(
    NtGetNotificationResourceManager,
    ResourceManagerHandle,
    TransactionNotification,
    NotificationLength,
    p_timeout,
    ReturnLength,
    0,
    0
  );
  if (status == KTM_STATUS_TIMEOUT) {
    SetLastError(WAIT_TIMEOUT);
    return FALSE;
  }

  return ktm_finish_bool(status);
}

BOOL WINAPI GetNotificationResourceManagerAsync(
  HANDLE ResourceManagerHandle,
  PVOID TransactionNotification,
  ULONG TransactionNotificationLength,
  PULONG ReturnLength,
  LPOVERLAPPED lpOverlapped
) {
  if (!lpOverlapped) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  NTSTATUS status = KTM_CALL(
    NtGetNotificationResourceManager,
    ResourceManagerHandle,
    TransactionNotification,
    TransactionNotificationLength,
    nullptr,
    ReturnLength,
    1,
    (ULONG_PTR)lpOverlapped
  );
  if (status == KTM_STATUS_PENDING) {
    SetLastError(ERROR_IO_PENDING);
    return FALSE;
  }

  return ktm_finish_bool(status);
}

BOOL WINAPI SetResourceManagerCompletionPort(
  HANDLE ResourceManagerHandle,
  HANDLE IoCompletionPortHandle,
  ULONG_PTR CompletionKey
) {
  KTM_RM_COMPLETION_INFO info;
  info.IoCompletionPortHandle = IoCompletionPortHandle;
  info.CompletionKey = CompletionKey;
  return ktm_finish_bool(
    KTM_CALL(
      NtSetInformationResourceManager,
      ResourceManagerHandle,
      1,
      &info,
      (ULONG)sizeof(info)
    )
  );
}

HANDLE WINAPI CreateEnlistment(
  LPSECURITY_ATTRIBUTES lpEnlistmentAttributes,
  HANDLE ResourceManagerHandle,
  HANDLE TransactionHandle,
  DWORD NotificationMask,
  DWORD CreateOptions,
  PVOID EnlistmentKey
) {
  OBJECT_ATTRIBUTES oa;
  ktm_init_oa(&oa, lpEnlistmentAttributes);

  HANDLE handle = INVALID_HANDLE_VALUE;
  NTSTATUS status = KTM_CALL(
    NtCreateEnlistment,
    &handle,
    KTM_EN_ALL_ACCESS,
    ResourceManagerHandle,
    TransactionHandle,
    &oa,
    CreateOptions,
    NotificationMask,
    EnlistmentKey
  );
  return ktm_finish_create(status, handle);
}

HANDLE WINAPI OpenEnlistment(
  DWORD dwDesiredAccess, HANDLE ResourceManagerHandle, PGUID EnlistmentId
) {
  if (!EnlistmentId) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return INVALID_HANDLE_VALUE;
  }

  OBJECT_ATTRIBUTES oa;
  ktm_init_oa(&oa, nullptr);

  HANDLE handle = INVALID_HANDLE_VALUE;
  NTSTATUS status = KTM_CALL(
    NtOpenEnlistment,
    &handle,
    dwDesiredAccess,
    ResourceManagerHandle,
    EnlistmentId,
    &oa
  );
  return ktm_finish_open(status, handle);
}

BOOL WINAPI GetEnlistmentId(HANDLE EnlistmentHandle, PGUID EnlistmentId)
{
  if (!EnlistmentId) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  KTM_EN_BASIC_INFO info = {};
  ULONG ret_len = 0;
  NTSTATUS status = KTM_CALL(
    NtQueryInformationEnlistment,
    EnlistmentHandle,
    0,
    &info,
    (ULONG)sizeof(info),
    &ret_len
  );
  if (!NT_SUCCESS(status)) {
    SetLastError(RtlNtStatusToDosError(status));
    return FALSE;
  }

  *EnlistmentId = info.EnlistmentId;
  return TRUE;
}

BOOL WINAPI GetEnlistmentRecoveryInformation(
  HANDLE EnlistmentHandle,
  ULONG BufferSize,
  PVOID Buffer,
  PULONG BufferUsed
) {
  return ktm_finish_bool(
    KTM_CALL(
      NtQueryInformationEnlistment,
      EnlistmentHandle,
      1,
      Buffer,
      BufferSize,
      BufferUsed
    )
  );
}

BOOL WINAPI SetEnlistmentRecoveryInformation(
  HANDLE EnlistmentHandle, ULONG BufferSize, PVOID Buffer
) {
  return ktm_finish_bool(
    KTM_CALL(
      NtSetInformationEnlistment,
      EnlistmentHandle,
      1,
      Buffer,
      BufferSize
    )
  );
}

BOOL WINAPI RecoverEnlistment(HANDLE EnlistmentHandle, PVOID EnlistmentKey)
{
  return ktm_finish_bool(
    KTM_CALL(NtRecoverEnlistment, EnlistmentHandle, EnlistmentKey)
  );
}

BOOL WINAPI PrePrepareEnlistment(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtPrePrepareEnlistment, EnlistmentHandle, TmVirtualClock)
  );
}

BOOL WINAPI PrepareEnlistment(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtPrepareEnlistment, EnlistmentHandle, TmVirtualClock)
  );
}

BOOL WINAPI CommitEnlistment(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtCommitEnlistment, EnlistmentHandle, TmVirtualClock)
  );
}

BOOL WINAPI RollbackEnlistment(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtRollbackEnlistment, EnlistmentHandle, TmVirtualClock)
  );
}

BOOL WINAPI PrePrepareComplete(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtPrePrepareComplete, EnlistmentHandle, TmVirtualClock)
  );
}

BOOL WINAPI PrepareComplete(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtPrepareComplete, EnlistmentHandle, TmVirtualClock)
  );
}

BOOL WINAPI CommitComplete(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtCommitComplete, EnlistmentHandle, TmVirtualClock)
  );
}

BOOL WINAPI RollbackComplete(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtRollbackComplete, EnlistmentHandle, TmVirtualClock)
  );
}

BOOL WINAPI ReadOnlyEnlistment(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtReadOnlyEnlistment, EnlistmentHandle, TmVirtualClock)
  );
}

BOOL WINAPI SinglePhaseReject(
  HANDLE EnlistmentHandle, PLARGE_INTEGER TmVirtualClock
) {
  return ktm_finish_bool(
    KTM_CALL(NtSinglePhaseReject, EnlistmentHandle, TmVirtualClock)
  );
}
