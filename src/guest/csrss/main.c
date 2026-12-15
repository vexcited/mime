#include <mime/ntapi.h>

/*
 * The Windows subsystem process of a session. win32k and the kernel of
 * Mime are the whole subsystem, so this program only waits forever.
 */
void NTAPI entry(PPEB peb)
{
  (void)peb;

  NTSTATUS status = NtWaitForSingleObject((HANDLE)-1, FALSE, nullptr);
  NtTerminateProcess((HANDLE)-1, status);
}
