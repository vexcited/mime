#include <mime/nt.h>
#include <mime/win32/winbase.h>

__declspec(dllexport) ULONG_PTR WINAPI IsInteractiveUserSession(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI QueryActiveSession(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI QueryUserToken(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI RegisterUsertokenForNoWinlogon(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSActiveSessionExists(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSCloudAuthClose(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSCloudAuthConvertAssertionToSerializedUserCredential(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSCloudAuthDuplicateSerializedUserCredential(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSCloudAuthGetServerNonce(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSCloudAuthNetworkLogonWithSerializedCredential(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSCloudAuthOpen(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSConnectSessionA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSConnectSessionW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSCreateListenerA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSCreateListenerW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnableChildSessions(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateListenersA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateListenersW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateProcessesA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateProcessesExA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateProcessesExW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateServersA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateServersW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateSessionsA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateSessionsExA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSEnumerateSessionsExW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSFreeMemoryExA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSFreeMemoryExW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSGetChildSessionId(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSGetListenerSecurityA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSGetListenerSecurityW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSIsChildSessionsEnabled(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSOpenServerA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSOpenServerExA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSOpenServerExW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSQueryListenerConfigA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSQueryListenerConfigW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSQueryUserConfigA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSQueryUserConfigW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSSendMessageA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSSetListenerSecurityA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSSetListenerSecurityW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSSetRenderHint(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSSetSessionInformationA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSSetSessionInformationW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSSetUserConfigA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSSetUserConfigW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSShutdownSystem(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSStartRemoteControlSessionA(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSStartRemoteControlSessionW(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSStopRemoteControlSession(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSTerminateProcess(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSVirtualChannelClose(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSVirtualChannelOpen(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSVirtualChannelOpenEx(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSVirtualChannelPurgeInput(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSVirtualChannelPurgeOutput(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSVirtualChannelQuery(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSVirtualChannelRead(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSVirtualChannelWrite(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

__declspec(dllexport) ULONG_PTR WINAPI WTSWaitSystemEvent(void)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}
