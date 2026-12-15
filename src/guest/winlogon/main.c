#include <mime/ntapi.h>

/*
 * The logon program of the interactive session. The Mime kernel logs the
 * user on and starts the shell, so this program only waits forever.
 */
int entry(void)
{
  NTSTATUS status = NtWaitForSingleObject((HANDLE)-1, FALSE, nullptr);
  NtTerminateProcess((HANDLE)-1, status);
  return 0;
}
