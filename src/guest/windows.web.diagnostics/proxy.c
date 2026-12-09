#include <mime/win32/objbase.h>
#include <mime/win32/roapi.h>
#include <mime/win32/rpcproxy.h>
#include <mime/win32/rpcndr.h>

typedef struct IProcessDiagnosticInfo IProcessDiagnosticInfo;
typedef struct IHttpDiagnosticProvider IHttpDiagnosticProvider;
typedef struct IHttpDiagnosticProviderRequestSentEventArgs IHttpDiagnosticProviderRequestSentEventArgs;
typedef struct IHttpDiagnosticProviderResponseReceivedEventArgs IHttpDiagnosticProviderResponseReceivedEventArgs;
typedef struct IHttpDiagnosticProviderRequestResponseCompletedEventArgs
    IHttpDiagnosticProviderRequestResponseCompletedEventArgs;

#include "windows.web.diagnostics/ps.h"

HRESULT DiagProxyGetClassObject(REFCLSID clsid, REFIID riid, void **object)
{
    return webdiagps_DllGetClassObject(clsid, riid, object);
}
