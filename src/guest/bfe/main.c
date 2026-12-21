#include "bfe_private.h"

WINBASEAPI BOOL WINAPI ConvertStringSecurityDescriptorToSecurityDescriptorW(
  LPCWSTR text,
  DWORD revision,
  PSECURITY_DESCRIPTOR *sd,
  PULONG size
);

typedef DWORD(WINAPI *REGISTER_STOP)(
  HANDLE *wait,
  const WCHAR *service,
  HANDLE event,
  void *callback,
  void *context,
  DWORD flags
);

#define GLOBALS_REGISTER_STOP 24
#define BFE_ACCEPTED_CONTROLS (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN)

static void **g_globals;
static SERVICE_STATUS_HANDLE g_handle;
static SERVICE_STATUS g_status;
static HANDLE g_stop_event;
static HANDLE g_stop_wait;
static BOOL g_if_registered;
static BOOL g_ep_registered;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

void WINAPI SvchostPushServiceGlobals(void **globals)
{
  g_globals = globals;
}

static DWORD update_status(void)
{
  if (!g_handle) {
    return ERROR_INVALID_HANDLE;
  }
  return SetServiceStatus(g_handle, &g_status)
    ? ERROR_SUCCESS
    : GetLastError();
}

static DWORD WINAPI control_handler(
  DWORD control,
  DWORD event_type,
  LPVOID event_data,
  LPVOID context
)
{
  (void)event_type;
  (void)event_data;
  (void)context;
  switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
      if (g_status.dwCurrentState != SERVICE_STOP_PENDING) {
        g_status.dwCurrentState = SERVICE_STOP_PENDING;
        g_status.dwCheckPoint = 1;
        g_status.dwWaitHint = 30000;
        update_status();
        SetEvent(g_stop_event);
      }
      return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
      update_status();
      return NO_ERROR;
    default:
      return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

static RPC_STATUS RPC_ENTRY allow_local(RPC_IF_HANDLE iface, void *context)
{
  (void)iface;
  (void)context;
  return RPC_S_OK;
}

static DWORD WINAPI ep_register_worker(LPVOID context)
{
  RPC_BINDING_VECTOR *bindings = (RPC_BINDING_VECTOR *)context;
  for (int i = 0; i < 600; i++) {
    if (RpcEpRegisterW(
          (RPC_IF_HANDLE)&g_bfe_ifspec,
          bindings,
          nullptr,
          (RPC_WSTR)L"Base Filtering Engine"
        ) == RPC_S_OK) {
      g_ep_registered = TRUE;
      break;
    }
    Sleep(50);
  }
  RpcBindingVectorFree(&bindings);
  return 0;
}

static DWORD start_rpc(void)
{
  PSECURITY_DESCRIPTOR sd = nullptr;
  ConvertStringSecurityDescriptorToSecurityDescriptorW(
    L"D:(A;;GA;;;WD)(A;;GA;;;AC)", 1, &sd, nullptr
  );

  RPC_STATUS status = RpcServerUseProtseqW(
    (RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, sd
  );
  if (status == RPC_S_DUPLICATE_ENDPOINT) {
    status = RPC_S_OK;
  }

  if (status == RPC_S_OK) {
    RPC_WSTR princ = nullptr;
    if (RpcServerInqDefaultPrincNameW(RPC_C_AUTHN_WINNT, &princ) == RPC_S_OK) {
      RpcServerRegisterAuthInfoW(princ, RPC_C_AUTHN_WINNT, nullptr, nullptr);
      RpcStringFreeW(&princ);
    }
    status = RpcServerRegisterIf3(
      (RPC_IF_HANDLE)&g_bfe_ifspec,
      nullptr,
      nullptr,
      RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY |
        RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,
      RPC_C_LISTEN_MAX_CALLS_DEFAULT,
      (unsigned int)-1,
      allow_local,
      sd
    );
    if (status == RPC_S_OK) {
      g_if_registered = TRUE;
    }
  }

  if (status == RPC_S_OK) {
    RPC_BINDING_VECTOR *bindings = nullptr;
    if (RpcServerInqBindings(&bindings) == RPC_S_OK && bindings) {
      if (RpcEpRegisterW(
            (RPC_IF_HANDLE)&g_bfe_ifspec,
            bindings,
            nullptr,
            (RPC_WSTR)L"Base Filtering Engine"
          ) == RPC_S_OK) {
        g_ep_registered = TRUE;
        RpcBindingVectorFree(&bindings);
      }
      else {
        HANDLE th = CreateThread(
          nullptr, 0, ep_register_worker, bindings, 0, nullptr
        );
        if (th) {
          CloseHandle(th);
        }
        else {
          RpcBindingVectorFree(&bindings);
        }
      }
    }
  }

  if (sd) {
    LocalFree(sd);
  }
  return status;
}

static void WINAPI terminated(void *context, BOOLEAN timed_out)
{
  (void)context;
  (void)timed_out;
  if (g_ep_registered) {
    RPC_BINDING_VECTOR *bindings = nullptr;
    if (RpcServerInqBindings(&bindings) == RPC_S_OK && bindings) {
      RpcEpUnregister((RPC_IF_HANDLE)&g_bfe_ifspec, bindings, nullptr);
      RpcBindingVectorFree(&bindings);
    }
    g_ep_registered = FALSE;
  }
  if (g_if_registered) {
    RpcServerUnregisterIf((RPC_IF_HANDLE)&g_bfe_ifspec, nullptr, 1);
    g_if_registered = FALSE;
  }
  g_status.dwControlsAccepted = 0;
  g_status.dwCurrentState = SERVICE_STOPPED;
  g_status.dwCheckPoint = 0;
  g_status.dwWaitHint = 0;
  update_status();
}

static void fail(DWORD error)
{
  g_status.dwWin32ExitCode = error;
  g_status.dwServiceSpecificExitCode = error;
  terminated(nullptr, FALSE);
}

void WINAPI ServiceMain(DWORD argc, LPWSTR *argv)
{
  (void)argc;
  (void)argv;
  memset(&g_status, 0, sizeof(g_status));
  g_status.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
  g_status.dwCurrentState = SERVICE_START_PENDING;
  g_status.dwCheckPoint = 1;
  g_status.dwWaitHint = 30000;
  g_handle = RegisterServiceCtrlHandlerExW(L"BFE", control_handler, nullptr);
  if (!g_handle) {
    return;
  }
  update_status();

  g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!g_stop_event) {
    fail(GetLastError());
    return;
  }

  DWORD error = start_rpc();
  if (error) {
    fail(error);
    return;
  }

  g_status.dwCurrentState = SERVICE_RUNNING;
  g_status.dwControlsAccepted = BFE_ACCEPTED_CONTROLS;
  g_status.dwCheckPoint = 0;
  g_status.dwWaitHint = 0;
  error = update_status();
  if (!error && g_globals) {
    error = ((REGISTER_STOP)g_globals[GLOBALS_REGISTER_STOP])(
      &g_stop_wait, L"BFE", g_stop_event, (void *)terminated, nullptr,
      WT_EXECUTEONLYONCE | WT_EXECUTELONGFUNCTION
    );
  }
  else if (!error) {
    WaitForSingleObject(g_stop_event, INFINITE);
    terminated(nullptr, FALSE);
    return;
  }
  if (error) {
    fail(error);
  }
}
