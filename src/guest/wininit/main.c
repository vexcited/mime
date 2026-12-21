#include <mime/ntapi.h>
#include <mime/win32/winbase.h>
#include <mime/win32/rpc.h>
#include <mime/win32/rpcndr.h>

#define SHUTDOWN_RESTART_FLAG 0x00000004u
#define SHUTDOWN_POWEROFF_FLAG 0x00000008u
#define SHUTDOWN_NOREBOOT_FLAG 0x00000010u

#define SE_SHUTDOWN_LUID 19u
#define WININIT_TOKEN_QUERY 0x0008u
#define WININIT_TOKEN_ADJUST_PRIVILEGES 0x0020u
#define WININIT_TOKEN_PRIVILEGES_CLASS 3u
#define WININIT_SE_PRIVILEGE_ENABLED 0x00000002u
#define ERROR_NO_SHUTDOWN_IN_PROGRESS_CODE 1116u

typedef struct WININIT_LUID_AND_ATTRIBUTES {
  LUID Luid;
  DWORD Attributes;
} WININIT_LUID_AND_ATTRIBUTES;

typedef struct WININIT_TOKEN_PRIVILEGES {
  DWORD PrivilegeCount;
  WININIT_LUID_AND_ATTRIBUTES Privileges[1];
} WININIT_TOKEN_PRIVILEGES;

typedef struct SHUTDOWN_UNICODE_STRING {
  USHORT Length;
  USHORT MaximumLength;
  USHORT *Buffer;
} SHUTDOWN_UNICODE_STRING;

static void *WINAPI wininit_alloc(size_t size)
{
  return HeapAlloc(GetProcessHeap(), 0, size);
}

static void WINAPI wininit_free(void *p)
{
  if (p) {
    HeapFree(GetProcessHeap(), 0, p);
  }
}

static const BYTE g_shut_sd[] = {
  0x01, 0x00, 0x04, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x02, 0x00, 0x34, 0x00,
  0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00,
  0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x18, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x02, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x0f, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
};

static const unsigned char g_shut_type_format[] = {
  0x00, 0x00, 0x12, 0x08, 0x05, 0x5c, 0x12, 0x00, 0x14, 0x00, 0x1c, 0x01,
  0x02, 0x00, 0x17, 0x55, 0x02, 0x00, 0x01, 0x00, 0x17, 0x55, 0x00, 0x00,
  0x01, 0x00, 0x06, 0x5b, 0x1a, 0x03, 0x10, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x06, 0x06, 0x40, 0x36, 0x5c, 0x5b, 0x12, 0x20, 0xde, 0xff, 0x11, 0x08,
  0x02, 0x5c, 0x00, 0x00,
};

static const unsigned char g_shut_proc_format[] = {
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x00, 0x31, 0x08,
  0x00, 0x00, 0x00, 0x5c, 0x2c, 0x00, 0x08, 0x00, 0x46, 0x06, 0x0a, 0x05,
  0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00,
  0x02, 0x00, 0x0b, 0x00, 0x08, 0x00, 0x06, 0x00, 0x48, 0x00, 0x10, 0x00,
  0x08, 0x00, 0x48, 0x00, 0x18, 0x00, 0x02, 0x00, 0x48, 0x00, 0x20, 0x00,
  0x02, 0x00, 0x70, 0x00, 0x28, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00,
  0x00, 0x00, 0x01, 0x00, 0x10, 0x00, 0x31, 0x08, 0x00, 0x00, 0x00, 0x5c,
  0x1a, 0x00, 0x08, 0x00, 0x44, 0x02, 0x0a, 0x01, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x02, 0x00, 0x70, 0x00,
  0x08, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00,
  0x38, 0x00, 0x31, 0x08, 0x00, 0x00, 0x00, 0x5c, 0x34, 0x00, 0x08, 0x00,
  0x46, 0x07, 0x0a, 0x05, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x0a, 0x00, 0x00, 0x00, 0x02, 0x00, 0x0b, 0x00, 0x08, 0x00, 0x06, 0x00,
  0x48, 0x00, 0x10, 0x00, 0x08, 0x00, 0x48, 0x00, 0x18, 0x00, 0x02, 0x00,
  0x48, 0x00, 0x20, 0x00, 0x02, 0x00, 0x48, 0x00, 0x28, 0x00, 0x08, 0x00,
  0x70, 0x00, 0x30, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x38, 0x00, 0x32, 0x00, 0x00, 0x00, 0x18, 0x00, 0x08, 0x00,
  0x46, 0x06, 0x0a, 0x05, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x0b, 0x00, 0x08, 0x00, 0x06, 0x00, 0x48, 0x00, 0x10, 0x00, 0x08, 0x00,
  0x48, 0x00, 0x18, 0x00, 0x08, 0x00, 0x48, 0x00, 0x20, 0x00, 0x08, 0x00,
  0x0b, 0x00, 0x28, 0x00, 0x06, 0x00, 0x70, 0x00, 0x30, 0x00, 0x08, 0x00,
  0x00, 0x48, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x18, 0x00, 0x32, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x46, 0x02, 0x0a, 0x05, 0x00, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x08, 0x00, 0x06, 0x00,
  0x70, 0x00, 0x10, 0x00, 0x08, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x00,
  0x02, 0x00, 0x28, 0x00, 0x32, 0x00, 0x00, 0x00, 0x1e, 0x00, 0x21, 0x00,
  0x46, 0x04, 0x0a, 0x05, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x58, 0x01, 0x08, 0x00, 0x02, 0x00, 0x48, 0x00, 0x10, 0x00, 0x02, 0x00,
  0x0b, 0x00, 0x18, 0x00, 0x06, 0x00, 0x70, 0x00, 0x20, 0x00, 0x08, 0x00,
};

static const unsigned short g_init_shut_offsets[] = { 0, 68, 112 };
static const unsigned short g_win_shut_offsets[] = { 186, 252, 294 };

static CRITICAL_SECTION g_shut_lock;
static HANDLE g_abort_event;
static BOOL g_shut_pending;
static SHUTDOWN_ACTION g_shut_action = ShutdownPowerOff;
static DWORD g_shut_timeout_ms;

NTSYSCALLAPI NTSTATUS NTAPI NtAdjustPrivilegesToken(
  HANDLE token,
  BOOLEAN disable_all,
  WININIT_TOKEN_PRIVILEGES *new_state,
  ULONG buffer_length,
  WININIT_TOKEN_PRIVILEGES *previous_state,
  PULONG return_length
);

static DWORD check_caller_shutdown_priv(void)
{
  RPC_STATUS rpc_st = RpcImpersonateClient(nullptr);
  if (rpc_st != RPC_S_OK) {
    return ERROR_ACCESS_DENIED;
  }

  HANDLE tok = nullptr;
  NTSTATUS st = NtOpenThreadToken(
    (HANDLE)-2, WININIT_TOKEN_QUERY, TRUE, &tok
  );
  RpcRevertToSelf();
  if (!NT_SUCCESS(st)) {
    return ERROR_ACCESS_DENIED;
  }

  BYTE stack_buf[512];
  ULONG need = 0;
  st = NtQueryInformationToken(
    tok, WININIT_TOKEN_PRIVILEGES_CLASS, stack_buf, sizeof(stack_buf), &need
  );
  BYTE *buf = stack_buf;
  BYTE *heap_buf = nullptr;
  if (st == STATUS_BUFFER_TOO_SMALL && need > sizeof(stack_buf)) {
    heap_buf = wininit_alloc(need);
    if (!heap_buf) {
      NtClose(tok);
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    buf = heap_buf;
    st = NtQueryInformationToken(
      tok, WININIT_TOKEN_PRIVILEGES_CLASS, buf, need, &need
    );
  }
  NtClose(tok);

  DWORD err = ERROR_PRIVILEGE_NOT_HELD;
  if (NT_SUCCESS(st)) {
    const WININIT_TOKEN_PRIVILEGES *tp = (const WININIT_TOKEN_PRIVILEGES *)buf;
    for (ULONG i = 0; i < tp->PrivilegeCount; i++) {
      if (tp->Privileges[i].Luid.LowPart == SE_SHUTDOWN_LUID &&
          tp->Privileges[i].Luid.HighPart == 0 &&
          (tp->Privileges[i].Attributes & WININIT_SE_PRIVILEGE_ENABLED)) {
        err = ERROR_SUCCESS;
        break;
      }
    }
  }
  wininit_free(heap_buf);
  return err;
}

static void enable_self_shutdown_priv(void)
{
  HANDLE tok = nullptr;
  if (!NT_SUCCESS(NtOpenProcessToken(
        (HANDLE)-1, WININIT_TOKEN_ADJUST_PRIVILEGES | WININIT_TOKEN_QUERY, &tok
      ))) {
    return;
  }
  WININIT_TOKEN_PRIVILEGES tp = {};
  tp.PrivilegeCount = 1;
  tp.Privileges[0].Luid.LowPart = SE_SHUTDOWN_LUID;
  tp.Privileges[0].Luid.HighPart = 0;
  tp.Privileges[0].Attributes = WININIT_SE_PRIVILEGE_ENABLED;
  NtAdjustPrivilegesToken(tok, FALSE, &tp, 0, nullptr, nullptr);
  NtClose(tok);
}

static DWORD WINAPI shutdown_worker(LPVOID context)
{
  (void)context;
  EnterCriticalSection(&g_shut_lock);
  DWORD delay = g_shut_timeout_ms;
  SHUTDOWN_ACTION action = g_shut_action;
  LeaveCriticalSection(&g_shut_lock);

  DWORD wait_ms = delay < 50 ? 50 : delay;
  if (WaitForSingleObject(g_abort_event, wait_ms) == WAIT_OBJECT_0) {
    EnterCriticalSection(&g_shut_lock);
    g_shut_pending = FALSE;
    LeaveCriticalSection(&g_shut_lock);
    return 0;
  }

  enable_self_shutdown_priv();
  NtShutdownSystem(action);

  EnterCriticalSection(&g_shut_lock);
  g_shut_pending = FALSE;
  LeaveCriticalSection(&g_shut_lock);
  return 0;
}

static DWORD schedule_shutdown(DWORD timeout_sec, SHUTDOWN_ACTION action)
{
  DWORD err = check_caller_shutdown_priv();
  if (err != ERROR_SUCCESS) {
    return err;
  }

  EnterCriticalSection(&g_shut_lock);
  if (g_shut_pending) {
    LeaveCriticalSection(&g_shut_lock);
    return ERROR_SHUTDOWN_IN_PROGRESS;
  }
  g_shut_pending = TRUE;
  g_shut_action = action;
  g_shut_timeout_ms = timeout_sec > 3600000u ? 3600000000u : timeout_sec * 1000u;
  ResetEvent(g_abort_event);
  HANDLE th = CreateThread(nullptr, 0, shutdown_worker, nullptr, 0, nullptr);
  if (!th) {
    g_shut_pending = FALSE;
    LeaveCriticalSection(&g_shut_lock);
    return GetLastError();
  }
  CloseHandle(th);
  LeaveCriticalSection(&g_shut_lock);
  return ERROR_SUCCESS;
}

static DWORD abort_shutdown(void)
{
  DWORD err = check_caller_shutdown_priv();
  if (err != ERROR_SUCCESS) {
    return err;
  }

  EnterCriticalSection(&g_shut_lock);
  if (!g_shut_pending) {
    LeaveCriticalSection(&g_shut_lock);
    return ERROR_NO_SHUTDOWN_IN_PROGRESS_CODE;
  }
  SetEvent(g_abort_event);
  LeaveCriticalSection(&g_shut_lock);
  return ERROR_SUCCESS;
}

static unsigned long WINAPI base_init_shutdown(
  USHORT *server_name,
  SHUTDOWN_UNICODE_STRING *message,
  unsigned long timeout,
  unsigned char force_apps_closed,
  unsigned char reboot_after_shutdown
)
{
  (void)server_name;
  (void)message;
  (void)force_apps_closed;
  SHUTDOWN_ACTION action =
    reboot_after_shutdown ? ShutdownReboot : ShutdownPowerOff;
  return schedule_shutdown(timeout, action);
}

static unsigned long WINAPI base_abort_shutdown(USHORT *server_name)
{
  (void)server_name;
  return abort_shutdown();
}

static unsigned long WINAPI base_init_shutdown_ex(
  USHORT *server_name,
  SHUTDOWN_UNICODE_STRING *message,
  unsigned long timeout,
  unsigned char force_apps_closed,
  unsigned char reboot_after_shutdown,
  unsigned long reason
)
{
  (void)reason;
  return base_init_shutdown(
    server_name, message, timeout, force_apps_closed, reboot_after_shutdown
  );
}

static unsigned long WINAPI wsdr_init_shutdown(
  handle_t binding,
  SHUTDOWN_UNICODE_STRING *message,
  unsigned long grace_period,
  unsigned long shutdown_flags,
  unsigned long reason,
  SHUTDOWN_UNICODE_STRING *client_hint
)
{
  (void)binding;
  (void)message;
  (void)reason;
  (void)client_hint;
  SHUTDOWN_ACTION action = ShutdownPowerOff;
  if (shutdown_flags & SHUTDOWN_RESTART_FLAG) {
    action = ShutdownReboot;
  }
  else if (shutdown_flags & SHUTDOWN_NOREBOOT_FLAG) {
    action = ShutdownNoReboot;
  }
  else if (shutdown_flags & SHUTDOWN_POWEROFF_FLAG) {
    action = ShutdownPowerOff;
  }
  return schedule_shutdown(grace_period, action);
}

static unsigned long WINAPI wsdr_abort_shutdown(
  handle_t binding,
  SHUTDOWN_UNICODE_STRING *client_hint
)
{
  (void)binding;
  (void)client_hint;
  return abort_shutdown();
}

static unsigned long WINAPI wsdr_check_hiberboot(
  handle_t binding,
  unsigned char *state,
  unsigned char change,
  SHUTDOWN_UNICODE_STRING *client_hint
)
{
  (void)binding;
  (void)change;
  (void)client_hint;
  if (state) {
    *state = 0;
  }
  return ERROR_SUCCESS;
}

static const SERVER_ROUTINE g_init_shut_routines[] = {
  (SERVER_ROUTINE)(void *)base_init_shutdown,
  (SERVER_ROUTINE)(void *)base_abort_shutdown,
  (SERVER_ROUTINE)(void *)base_init_shutdown_ex,
};

static const SERVER_ROUTINE g_win_shut_routines[] = {
  (SERVER_ROUTINE)(void *)wsdr_init_shutdown,
  (SERVER_ROUTINE)(void *)wsdr_abort_shutdown,
  (SERVER_ROUTINE)(void *)wsdr_check_hiberboot,
};

static void __RPC_STUB shut_dispatch(PRPC_MESSAGE msg)
{
  NdrServerCall2(msg);
}

static RPC_DISPATCH_FUNCTION g_shut_dispatch_fns[] = {
  shut_dispatch,
  shut_dispatch,
  shut_dispatch,
};

static RPC_DISPATCH_TABLE g_init_shut_dispatch = { 3, g_shut_dispatch_fns, 0 };
static RPC_DISPATCH_TABLE g_win_shut_dispatch = { 3, g_shut_dispatch_fns, 0 };

static RPC_SERVER_INTERFACE g_init_shut_ifspec;
static RPC_SERVER_INTERFACE g_win_shut_ifspec;

static MIDL_STUB_DESC g_init_shut_stub_desc = {
  .RpcInterfaceInformation = &g_init_shut_ifspec,
  .pfnAllocate = wininit_alloc,
  .pfnFree = wininit_free,
  .pFormatTypes = g_shut_type_format,
  .fCheckBounds = 1,
  .Version = 0xa000c,
  .MIDLVersion = 0x8010274,
  .mFlags = 0x2000001,
};

static MIDL_STUB_DESC g_win_shut_stub_desc = {
  .RpcInterfaceInformation = &g_win_shut_ifspec,
  .pfnAllocate = wininit_alloc,
  .pfnFree = wininit_free,
  .pFormatTypes = g_shut_type_format,
  .fCheckBounds = 1,
  .Version = 0xa000c,
  .MIDLVersion = 0x8010274,
  .mFlags = 0x2000001,
};

static MIDL_SERVER_INFO g_init_shut_server_info = {
  .pStubDesc = &g_init_shut_stub_desc,
  .DispatchTable = g_init_shut_routines,
  .ProcString = g_shut_proc_format,
  .FmtStringOffset = g_init_shut_offsets,
};

static MIDL_SERVER_INFO g_win_shut_server_info = {
  .pStubDesc = &g_win_shut_stub_desc,
  .DispatchTable = g_win_shut_routines,
  .ProcString = g_shut_proc_format,
  .FmtStringOffset = g_win_shut_offsets,
};

static RPC_SERVER_INTERFACE g_init_shut_ifspec = {
  sizeof(RPC_SERVER_INTERFACE),
  {
    {
      0x894de0c0, 0x0d55, 0x11d3,
      { 0xa3, 0x22, 0x00, 0xc0, 0x4f, 0xa3, 0x21, 0xa1 },
    },
    { 1, 0 },
  },
  {
    {
      0x8A885D04, 0x1CEB, 0x11C9,
      { 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 },
    },
    { 2, 0 },
  },
  &g_init_shut_dispatch,
  0,
  0,
  0,
  &g_init_shut_server_info,
  0,
};

static RPC_SERVER_INTERFACE g_win_shut_ifspec = {
  sizeof(RPC_SERVER_INTERFACE),
  {
    {
      0xd95afe70, 0xa6d5, 0x4259,
      { 0x82, 0x2e, 0x2c, 0x84, 0xda, 0x1d, 0xdb, 0x0d },
    },
    { 1, 0 },
  },
  {
    {
      0x8A885D04, 0x1CEB, 0x11C9,
      { 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 },
    },
    { 2, 0 },
  },
  &g_win_shut_dispatch,
  0,
  0,
  0,
  &g_win_shut_server_info,
  0,
};

static RPC_STATUS RPC_ENTRY shut_allow_local(
  RPC_IF_HANDLE iface,
  void *context
)
{
  (void)iface;
  (void)context;
  return RPC_S_OK;
}

static DWORD WINAPI register_endpoints_worker(LPVOID context)
{
  (void)context;
  RPC_BINDING_VECTOR *bindings = nullptr;
  if (RpcServerInqBindings(&bindings) != RPC_S_OK || !bindings) {
    return 0;
  }

  for (int i = 0; i < 3000; i++) {
    RPC_STATUS st1 = RpcEpRegisterW(
      (RPC_IF_HANDLE)&g_init_shut_ifspec,
      bindings,
      nullptr,
      (RPC_WSTR)L"InitShutdown"
    );
    RPC_STATUS st2 = RpcEpRegisterW(
      (RPC_IF_HANDLE)&g_win_shut_ifspec,
      bindings,
      nullptr,
      (RPC_WSTR)L"WindowsShutdown"
    );
    if (st1 == RPC_S_OK && st2 == RPC_S_OK) {
      break;
    }
    Sleep(50);
  }
  RpcBindingVectorFree(&bindings);
  return 0;
}

static void start_shutdown_rpc(void)
{
  RpcServerUseProtseqEpW(
    (RPC_WSTR)L"ncalrpc",
    RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
    (RPC_WSTR)L"WindowsShutdown",
    (void *)g_shut_sd
  );
  RpcServerUseProtseqEpW(
    (RPC_WSTR)L"ncacn_np",
    RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
    (RPC_WSTR)L"\\PIPE\\InitShutdown",
    (void *)g_shut_sd
  );

  RPC_WSTR princ = nullptr;
  if (RpcServerInqDefaultPrincNameW(RPC_C_AUTHN_WINNT, &princ) == RPC_S_OK) {
    RpcServerRegisterAuthInfoW(princ, RPC_C_AUTHN_WINNT, nullptr, nullptr);
    RpcStringFreeW(&princ);
  }

  unsigned int flags =
    RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY |
    RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH;
  RpcServerRegisterIf3(
    (RPC_IF_HANDLE)&g_init_shut_ifspec,
    nullptr,
    nullptr,
    flags,
    RPC_C_LISTEN_MAX_CALLS_DEFAULT,
    (unsigned int)-1,
    shut_allow_local,
    (void *)g_shut_sd
  );
  RpcServerRegisterIf3(
    (RPC_IF_HANDLE)&g_win_shut_ifspec,
    nullptr,
    nullptr,
    flags,
    RPC_C_LISTEN_MAX_CALLS_DEFAULT,
    (unsigned int)-1,
    shut_allow_local,
    (void *)g_shut_sd
  );

  HANDLE th = CreateThread(
    nullptr, 0, register_endpoints_worker, nullptr, 0, nullptr
  );
  if (th) {
    CloseHandle(th);
  }
}

int entry(void)
{
  InitializeCriticalSection(&g_shut_lock);
  g_abort_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  start_shutdown_rpc();
  NTSTATUS status = NtWaitForSingleObject((HANDLE)-1, FALSE, nullptr);
  NtTerminateProcess((HANDLE)-1, status);
  return 0;
}
