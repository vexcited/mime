/*
 * WerFault.exe: the reporter windows error reporting starts for a crash, -u -p <pid> -s <shared memory>, as
 * UserCrashMain of 26300 reads its command line. windows writes a report and a dump of the process there; mime keeps
 * none and sends nothing anywhere. it tells faultrep the report is done, S_OK at 0xB0 of the shared memory where
 * WerpReportFaultInternal reads it, and the process then ends with its exception code as on windows.
 */
#include <mime/ntapi.h>
#include <mime/win32/winbase.h>

#define SHARED_SIZE 0xF8
#define SHARED_PROCESS 0x04
#define SHARED_RESULT 0xB0
#define E_INVALIDARG_ 0x80070057u

/* the value after a switch of the command line, or 0. */
static ULONG64 switch_value(const WCHAR *line, const WCHAR *name)
{
    SIZE_T n = wcslen(name);
    for (const WCHAR *at = line; (at = wcsstr(at, name)); at += n) {
        if ((at != line && at[-1] != ' ') || at[n] != ' ')
            continue;
        const WCHAR *p = at + n;
        while (*p == ' ')
            p++;
        ULONG64 value = 0;
        for (; *p >= '0' && *p <= '9'; p++)
            value = value * 10 + (ULONG64)(*p - '0');
        return value;
    }
    return 0;
}

void entry(void)
{
    const WCHAR *line = GetCommandLineW();
    ULONG pid = (ULONG)switch_value(line, L"-p");
    HANDLE shared = (HANDLE)(ULONG_PTR)switch_value(line, L"-s");
    if (!wcsstr(line, L" -u") || !pid || !shared)
        ExitProcess(E_INVALIDARG_);
    PUCHAR view = MapViewOfFile(shared, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, SHARED_SIZE);
    if (!view)
        ExitProcess(GetLastError() | 0x80070000u);
    DWORD status = E_INVALIDARG_;
    if (*(PULONG)view == SHARED_SIZE && *(PULONG)(view + SHARED_PROCESS) == pid) {
        *(PULONG)(view + SHARED_RESULT) = 0;
        status = 0;
    }
    UnmapViewOfFile(view);
    CloseHandle(shared);
    ExitProcess(status);
}
