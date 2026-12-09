#include "tool.h"

/*
 * the features program has no 32-bit build, so this starts the one of System32 under the same name and ends with its
 * exit code. a 32-bit mscoreei.dll looks for fondue.exe in GetSystemDirectory, which is SysWOW64 for it.
 */
int tool_main(void)
{
    WCHAR self[MAX_PATH], path[MAX_PATH];
    DWORD length = GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return GetLastError();
    const WCHAR *name = self + length;
    while (name > self && name[-1] != L'\\')
        name--;
    UINT root = GetSystemWindowsDirectoryW(path, MAX_PATH);
    if (!root || _snwprintf(path + root, MAX_PATH - root, L"\\Sysnative\\%ls", name) < 0)
        return ERROR_FILENAME_EXCED_RANGE;
    TU_STR line = {};
    tu_str_format(&line, L"\"%s\"", path);
    if (*tu_tail)
        tu_str_format(&line, L" %s", tu_tail);
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process;
    if (!CreateProcessW(path, (WCHAR *)tu_str_text(&line), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup,
                        &process))
        return GetLastError();
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = ERROR_GEN_FAILURE;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    return code;
}
