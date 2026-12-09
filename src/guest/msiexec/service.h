#ifndef MIME_MSIEXEC_SERVICE_H
#define MIME_MSIEXEC_SERVICE_H

/* what msi.dll asks of the installer service over its pipe. the answer is one error code. */
#define MIME_MSI_SERVER_PIPE L"\\\\.\\pipe\\MsiServer"
enum { MIME_MSI_SERVER_CACHE = 1, MIME_MSI_SERVER_REMOVE = 2 };

typedef struct MIME_MSI_SERVER_REQUEST {
    DWORD Operation;
    /* the packed product code, which names the cached package. */
    WCHAR Product[33];
    WCHAR Source[1024];
} MIME_MSI_SERVER_REQUEST;

void MimeMsiRunService(void);

#endif
