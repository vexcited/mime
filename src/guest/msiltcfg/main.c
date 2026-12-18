#include <mime/win32/winbase.h>

static volatile LONG g_msi_shutdown;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

DECLSPEC_EXPORT UINT WINAPI ShutdownMsi(DWORD reserved)
{
  (void)reserved;
  InterlockedExchange(&g_msi_shutdown, 1);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT UINT WINAPI RestartMsi(DWORD reserved)
{
  (void)reserved;
  InterlockedExchange(&g_msi_shutdown, 0);
  return ERROR_SUCCESS;
}
