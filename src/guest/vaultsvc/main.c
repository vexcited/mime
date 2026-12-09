#include "vaultsvc_private.h"

/*
 * the security authority's process calls the export with a third argument, a block that gets the stop callback, the
 * event that asks for the stop and the callback's argument, and the export returns once the service runs.
 */
typedef struct STOP_CONTEXT {
    LONG(WINAPI *callback)(void *argument);
    HANDLE event;
    void *argument;
} STOP_CONTEXT;

static SERVICE_STATUS_HANDLE g_handle;
static SERVICE_STATUS g_status;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(instance);
    return TRUE;
}

static void report(DWORD state, DWORD error)
{
    g_status.dwCurrentState = state;
    g_status.dwWin32ExitCode = error;
    g_status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    g_status.dwCheckPoint = 0;
    g_status.dwWaitHint = 0;
    SetServiceStatus(g_handle, &g_status);
}

static DWORD WINAPI control_handler(DWORD control, DWORD event_type, LPVOID event_data, LPVOID context)
{
    switch (control) {
    case SERVICE_CONTROL_INTERROGATE:
        SetServiceStatus(g_handle, &g_status);
        return NO_ERROR;
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        report(SERVICE_STOP_PENDING, 0);
        if (context)
            SetEvent(context);
        return NO_ERROR;
    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

LONG WINAPI VaultSvcStopCallback(void *argument)
{
    VaultRpcStop();
    CloseHandle(argument);
    report(SERVICE_STOPPED, 0);
    return 0;
}

LONG WINAPI ServiceMain(DWORD argc, LPWSTR *argv, STOP_CONTEXT *stop)
{
    memset(&g_status, 0, sizeof(g_status));
    g_status.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event)
        return HRESULT_FROM_WIN32(GetLastError());
    g_handle = RegisterServiceCtrlHandlerExW(L"VaultSvc", control_handler, event);
    if (!g_handle) {
        LONG status = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(event);
        return status;
    }
    report(SERVICE_START_PENDING, 0);
    DWORD error = VaultRpcStart();
    if (error) {
        CloseHandle(event);
        report(SERVICE_STOPPED, error);
        return 0;
    }
    stop->callback = VaultSvcStopCallback;
    stop->event = event;
    stop->argument = event;
    report(SERVICE_RUNNING, 0);
    return 0;
}
