#include <mime/ntapi.h>

/*
 * The host of the user mode font driver. win32k of Mime rasterizes fonts
 * itself, so this program only waits forever.
 */
int entry(void)
{
  NTSTATUS status = NtWaitForSingleObject((HANDLE)-1, FALSE, nullptr);
  NtTerminateProcess((HANDLE)-1, status);
  return 0;
}
