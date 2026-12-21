#include <mime/win32/winbase.h>
#include <mime/win32/winsvc.h>

static SERVICE_STATUS_HANDLE g_status_handle;
static SERVICE_STATUS g_status;
static HANDLE g_stop_event;

static void update_status(void)
{
  if (g_status_handle) {
    SetServiceStatus(g_status_handle, &g_status);
  }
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
      g_status.dwCurrentState = SERVICE_STOP_PENDING;
      g_status.dwControlsAccepted = 0;
      update_status();
      if (g_stop_event) {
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

static VOID WINAPI service_main(DWORD argc, LPWSTR *argv)
{
  (void)argc;
  (void)argv;
  memset(&g_status, 0, sizeof(g_status));
  g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  g_status.dwCurrentState = SERVICE_START_PENDING;

  g_status_handle = RegisterServiceCtrlHandlerExW(
    L"SecurityHealthService", control_handler, nullptr
  );
  if (!g_status_handle) {
    return;
  }
  update_status();

  g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!g_stop_event) {
    g_status.dwCurrentState = SERVICE_STOPPED;
    g_status.dwWin32ExitCode = GetLastError();
    update_status();
    return;
  }

  g_status.dwCurrentState = SERVICE_RUNNING;
  g_status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
  update_status();

  WaitForSingleObject(g_stop_event, INFINITE);

  g_status.dwCurrentState = SERVICE_STOPPED;
  g_status.dwControlsAccepted = 0;
  g_status.dwWin32ExitCode = NO_ERROR;
  update_status();

  CloseHandle(g_stop_event);
  g_stop_event = nullptr;
}

void entry(void)
{
  SERVICE_TABLE_ENTRYW table[] = {
    {(LPWSTR)L"SecurityHealthService", service_main},
    {nullptr, nullptr},
  };
  StartServiceCtrlDispatcherW(table);
  ExitProcess(0);
}
