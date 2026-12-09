/*
 * ActXPrxy.dll: the proxies and stubs windows names for IFileDialog2 and IFileDialogControlEvents, the two interfaces of
 * the item dialogs it keeps here. They are described in the proxy file the build generates, see gen/actxprxy/ps.h. The
 * methods IFileDialog2 has from IFileDialog go through the proxy and the stub the registry names for that interface.
 */
#include <mime/win32/shldisp.h>
#include <mime/win32/shobjidl.h>
#include <mime/win32/rpcproxy.h>
#include <mime/win32/rpcndr.h>

#include "actxprxy/ps.h"

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    return TRUE;
}

DECLSPEC_EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **object)
{
    return actxps_DllGetClassObject(clsid, iid, object);
}

DECLSPEC_EXPORT HRESULT WINAPI DllCanUnloadNow(void)
{
    return actxps_DllCanUnloadNow();
}

DECLSPEC_EXPORT HRESULT WINAPI DllRegisterServer(void)
{
    return actxps_DllRegisterProxy(GetModuleHandleW(nullptr));
}

DECLSPEC_EXPORT HRESULT WINAPI DllUnregisterServer(void)
{
    return actxps_DllUnregisterProxy(GetModuleHandleW(nullptr));
}
