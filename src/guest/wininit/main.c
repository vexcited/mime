#include <mime/ntapi.h>

/*
 * The program that starts the services, the security authority and the
 * font driver host of session 0. The Mime kernel and services.exe do that
 * work, so this program only waits forever.
 */
int entry(void)
{
  NTSTATUS status = NtWaitForSingleObject((HANDLE)-1, FALSE, nullptr);
  NtTerminateProcess((HANDLE)-1, status);
  return 0;
}
