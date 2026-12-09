/*
 * the Windows Installer service, msiexec /V. an installation for one user runs in that user's program, which cannot
 * write the installer folder of windows: the service keeps the copy of the package there for it, and notes whose it is
 * so that only that user has it taken away again.
 */
#include <mime/win32/msi.h>
#include <mime/win32/winsvc.h>
#include <rtl.h>
#include "service.h"

WINADVAPI BOOL WINAPI ConvertStringSecurityDescriptorToSecurityDescriptorW(LPCWSTR text, DWORD revision,
                                                                           PSECURITY_DESCRIPTOR *descriptor, PULONG size);
WINADVAPI BOOL WINAPI ConvertSidToStringSidW(PSID sid, LPWSTR *text);
WINADVAPI BOOL WINAPI OpenThreadToken(HANDLE thread, DWORD access, BOOL as_self, PHANDLE token);
WINADVAPI BOOL WINAPI GetTokenInformation(HANDLE token, int class, LPVOID data, DWORD size, PDWORD needed);
WINADVAPI BOOL WINAPI ImpersonateNamedPipeClient(HANDLE pipe);
WINADVAPI BOOL WINAPI RevertToSelf(void);

#define TOKEN_QUERY 0x0008
#define TokenUser 1

static SERVICE_STATUS_HANDLE status_handle;

static void report(DWORD state)
{
    SERVICE_STATUS status = {.dwServiceType = SERVICE_WIN32_OWN_PROCESS, .dwCurrentState = state,
                             .dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0};
    SetServiceStatus(status_handle, &status);
}

static DWORD WINAPI control(DWORD code, DWORD type, LPVOID data, LPVOID context)
{
    if (code == SERVICE_CONTROL_STOP || code == SERVICE_CONTROL_SHUTDOWN) {
        report(SERVICE_STOPPED);
        ExitProcess(0);
    }
    return code == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

static BOOL packed_code(PCWSTR text)
{
    for (ULONG i = 0; i < 32; i++)
        if (!((text[i] >= L'0' && text[i] <= L'9') || (text[i] >= L'A' && text[i] <= L'F')))
            return FALSE;
    return !text[32];
}

/* the string sid of the user at the other end of the pipe, read while the thread acts as that user. the user of a
   token starts with the pointer to its sid. */
static BOOL client_sid(WCHAR sid[192])
{
    HANDLE token;
    BYTE buffer[256];
    DWORD size;
    PWSTR text = nullptr;
    BOOL found = FALSE;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
        return FALSE;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size) &&
        ConvertSidToStringSidW(*(PSID *)buffer, &text) && wcslen(text) < 192) {
        wcscpy(sid, text);
        found = TRUE;
    }
    if (text)
        LocalFree(text);
    CloseHandle(token);
    return found;
}

static void record_path(PCWSTR sid, PCWSTR product, WCHAR path[512])
{
    _snwprintf(path, 512, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData\\%s\\Products\\%s\\InstallProperties",
               sid, product);
}

static BOOL cache_path(PCWSTR product, WCHAR path[MAX_PATH])
{
    UINT length = GetWindowsDirectoryW(path, MAX_PATH);
    if (!length || length + 48 >= MAX_PATH)
        return FALSE;
    wcscpy(path + length, L"\\Installer");
    CreateDirectoryW(path, nullptr);
    _snwprintf(path + length + 10, MAX_PATH - length - 10, L"\\%s.msi", product);
    return TRUE;
}

static DWORD cache_package(const MIME_MSI_SERVER_REQUEST *request, HANDLE pipe)
{
    WCHAR sid[192], target[MAX_PATH], record[512];
    if (!ImpersonateNamedPipeClient(pipe))
        return GetLastError();
    /* the package is opened as the user, who gets no file copied that the user could not read. */
    BOOL known = client_sid(sid);
    HANDLE source = CreateFileW(request->Source, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD error = source == INVALID_HANDLE_VALUE ? GetLastError() : known ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
    RevertToSelf();
    if (!error && !cache_path(request->Product, target))
        error = ERROR_BAD_PATHNAME;
    HANDLE file = INVALID_HANDLE_VALUE;
    if (!error) {
        file = CreateFileW(target, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            error = GetLastError();
    }
    BYTE *buffer = error ? nullptr : HeapAlloc(GetProcessHeap(), 0, 1 << 20);
    if (!error && !buffer)
        error = ERROR_NOT_ENOUGH_MEMORY;
    while (!error) {
        DWORD read, written;
        if (!ReadFile(source, buffer, 1 << 20, &read, nullptr))
            error = GetLastError();
        else if (!read)
            break;
        else if (!WriteFile(file, buffer, read, &written, nullptr) || written != read)
            error = GetLastError();
    }
    if (buffer)
        HeapFree(GetProcessHeap(), 0, buffer);
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    if (source != INVALID_HANDLE_VALUE)
        CloseHandle(source);
    if (!error) {
        HKEY key;
        record_path(sid, request->Product, record);
        error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, record, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr);
        if (!error) {
            error = RegSetValueExW(key, L"LocalPackage", 0, REG_SZ, (const BYTE *)target,
                                   (DWORD)(wcslen(target) + 1) * sizeof(WCHAR));
            RegCloseKey(key);
        }
    }
    if (error && file != INVALID_HANDLE_VALUE)
        DeleteFileW(target);
    return error;
}

static DWORD remove_package(const MIME_MSI_SERVER_REQUEST *request, HANDLE pipe)
{
    WCHAR sid[192], target[MAX_PATH], record[512], noted[MAX_PATH];
    if (!ImpersonateNamedPipeClient(pipe))
        return GetLastError();
    BOOL known = client_sid(sid);
    RevertToSelf();
    if (!known || !cache_path(request->Product, target))
        return ERROR_ACCESS_DENIED;
    record_path(sid, request->Product, record);
    DWORD size = sizeof(noted);
    DWORD error = RegGetValueW(HKEY_LOCAL_MACHINE, record, L"LocalPackage", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr,
                               noted, &size);
    /* a package the service did not keep for this user stays. */
    if (error || _wcsicmp(noted, target))
        return ERROR_ACCESS_DENIED;
    if (!DeleteFileW(target) && GetLastError() != ERROR_FILE_NOT_FOUND)
        return GetLastError();
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, record, KEY_WOW64_64KEY, 0);
    PWSTR separator = wcsrchr(record, L'\\');
    *separator = 0;
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, record, KEY_WOW64_64KEY, 0);
    return ERROR_SUCCESS;
}

static void WINAPI service_main(DWORD count, LPWSTR *arguments)
{
    status_handle = RegisterServiceCtrlHandlerExW(L"msiserver", control, nullptr);
    if (!status_handle)
        return;
    SECURITY_ATTRIBUTES security = {sizeof(security)};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GRGW;;;AU)(A;;GA;;;SY)(A;;GA;;;BA)", 1,
                                                              &security.lpSecurityDescriptor, nullptr)) {
        report(SERVICE_STOPPED);
        return;
    }
    report(SERVICE_RUNNING);
    for (;;) {
        HANDLE pipe = CreateNamedPipeW(MIME_MSI_SERVER_PIPE, PIPE_ACCESS_DUPLEX,
                                       PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                                       sizeof(DWORD), sizeof(MIME_MSI_SERVER_REQUEST), 0, &security);
        if (pipe == INVALID_HANDLE_VALUE)
            break;
        if (ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
            MIME_MSI_SERVER_REQUEST request;
            DWORD read, written;
            while (ReadFile(pipe, &request, sizeof(request), &read, nullptr) && read == sizeof(request)) {
                request.Source[RTL_NUMBER_OF(request.Source) - 1] = 0;
                request.Product[32] = 0;
                DWORD result = !packed_code(request.Product) ? ERROR_INVALID_PARAMETER :
                               request.Operation == MIME_MSI_SERVER_CACHE ? cache_package(&request, pipe) :
                               request.Operation == MIME_MSI_SERVER_REMOVE ? remove_package(&request, pipe) :
                               ERROR_INVALID_FUNCTION;
                if (!WriteFile(pipe, &result, sizeof(result), &written, nullptr))
                    break;
            }
            FlushFileBuffers(pipe);
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(pipe);
    }
    report(SERVICE_STOPPED);
}

void MimeMsiRunService(void)
{
    SERVICE_TABLE_ENTRYW table[] = {{(LPWSTR)L"msiserver", service_main}, {}};
    StartServiceCtrlDispatcherW(table);
}
