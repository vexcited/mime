#include <mime/ntapi.h>

/*
 * The session manager. The Mime kernel does its work: it starts the
 * subsystem, the logon programs and the services itself. As on Windows, the
 * instance of one session has arguments and ends once its programs run. The
 * first instance waits forever.
 */
void NTAPI entry(PPEB peb)
{
  PRTL_USER_PROCESS_PARAMETERS parameters = peb->ProcessParameters;
  UNICODE_STRING line = parameters->CommandLine;

  for (USHORT i = 0; i < line.Length / sizeof(WCHAR); i++) {
    if (line.Buffer[i] == L' ') {
      NtTerminateProcess((HANDLE)-1, STATUS_SUCCESS);
    }
  }

  NTSTATUS status = NtWaitForSingleObject((HANDLE)-1, FALSE, nullptr);
  NtTerminateProcess((HANDLE)-1, status);
}
