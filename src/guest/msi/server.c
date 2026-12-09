#include "msi_private.h"
#include <mime/win32/winsvc.h>
#include "../msiexec/service.h"

#ifndef ERROR_INSTALL_SERVICE_FAILURE
#define ERROR_INSTALL_SERVICE_FAILURE 1601L
#endif

static HANDLE connect_service(void)
{
    for (ULONG attempt = 0; attempt < 100; attempt++) {
        HANDLE pipe = CreateFileW(MIME_MSI_SERVER_PIPE, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                  SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) {
            DWORD mode = PIPE_READMODE_MESSAGE;
            SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
            return pipe;
        }
        if (GetLastError() == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(MIME_MSI_SERVER_PIPE, 1000);
            continue;
        }
        if (GetLastError() != ERROR_FILE_NOT_FOUND)
            break;
        if (!attempt) {
            /* the service starts on demand, for any user. */
            SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
            SC_HANDLE service = manager ? OpenServiceW(manager, L"msiserver", SERVICE_START) : nullptr;
            BOOL started = service && (StartServiceW(service, 0, nullptr) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING);
            if (service)
                CloseServiceHandle(service);
            if (manager)
                CloseServiceHandle(manager);
            if (!started)
                break;
        }
        Sleep(100);
    }
    return INVALID_HANDLE_VALUE;
}

static UINT ask_service(DWORD operation, PCWSTR product, PCWSTR source)
{
    MIME_MSI_SERVER_REQUEST *request = MimeMsiAllocate(sizeof(*request));
    if (!request)
        return ERROR_NOT_ENOUGH_MEMORY;
    request->Operation = operation;
    lstrcpynW(request->Product, product, RTL_NUMBER_OF(request->Product));
    if (source && wcslen(source) >= RTL_NUMBER_OF(request->Source)) {
        MimeMsiFree(request);
        return ERROR_BAD_PATHNAME;
    }
    if (source)
        wcscpy(request->Source, source);
    HANDLE pipe = connect_service();
    DWORD result = ERROR_INSTALL_SERVICE_FAILURE, done;
    if (pipe != INVALID_HANDLE_VALUE) {
        if (!WriteFile(pipe, request, sizeof(*request), &done, nullptr) ||
            !ReadFile(pipe, &result, sizeof(result), &done, nullptr) || done != sizeof(result))
            result = ERROR_INSTALL_SERVICE_FAILURE;
        CloseHandle(pipe);
    }
    MimeMsiFree(request);
    return result;
}

static UINT undo_cache(void *context, BOOL rollback)
{
    UINT error = rollback ? ask_service(MIME_MSI_SERVER_REMOVE, context, nullptr) : ERROR_SUCCESS;
    MimeMsiFree(context);
    return error;
}

/* the installer service keeps the copy of a package the user's own program may not write, until a rollback. */
UINT MimeMsiServerCachePackage(MIME_MSI_PACKAGE *package, PCWSTR product, PCWSTR source)
{
    UINT error = ask_service(MIME_MSI_SERVER_CACHE, product, source);
    if (error)
        return error;
    PWSTR noted = MimeMsiDuplicate(product);
    error = noted ? MimeMsiNoteUndo(package, undo_cache, noted) : ERROR_NOT_ENOUGH_MEMORY;
    if (error) {
        MimeMsiFree(noted);
        ask_service(MIME_MSI_SERVER_REMOVE, product, nullptr);
    }
    return error;
}

static UINT remove_at_commit(void *context, BOOL rollback)
{
    UINT error = rollback ? ERROR_SUCCESS : ask_service(MIME_MSI_SERVER_REMOVE, context, nullptr);
    MimeMsiFree(context);
    return error;
}

/* the service takes the package away once the removal of the product holds, a rollback leaves it where it is. */
UINT MimeMsiServerRemovePackage(MIME_MSI_PACKAGE *package, PCWSTR product)
{
    PWSTR noted = MimeMsiDuplicate(product);
    UINT error = noted ? MimeMsiNoteUndo(package, remove_at_commit, noted) : ERROR_NOT_ENOUGH_MEMORY;
    if (error)
        MimeMsiFree(noted);
    return error;
}
