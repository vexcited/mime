#include <mime/ntapi.h>

/*
 * The desktop window manager. win32k and the host of Mime compose the
 * desktop, so this program only waits forever.
 */
int entry(void)
{
  NTSTATUS status = NtWaitForSingleObject((HANDLE)-1, FALSE, nullptr);
  NtTerminateProcess((HANDLE)-1, status);
  return 0;
}
