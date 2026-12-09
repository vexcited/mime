#include "windows_system_diagnostics_private.h"

MIME_DEFINE_GUID(IID_IAppDiagnosticInfo, 0xE348A69A, 0x8889, 0x4CA3, 0xBE, 0x07, 0xD5, 0xFF, 0xFF, 0x5F, 0x08, 0x04);
MIME_DEFINE_GUID(IID_IAppDiagnosticInfo2, 0xDF46FBD7, 0x191A, 0x446C, 0x94, 0x73, 0x8F, 0xBC, 0x23, 0x74, 0xA3, 0x54);
MIME_DEFINE_GUID(IID_IAppDiagnosticInfo3, 0xC895C63D, 0xDD61, 0x4C65, 0xBA, 0xBD, 0x81, 0xA1, 0x0B, 0x4F, 0x98, 0x15);
MIME_DEFINE_GUID(IID_IAppDiagnosticInfoStatics, 0xCE6925BF, 0x10CA, 0x40C8, 0xA9, 0xCA, 0xC5, 0xC9, 0x65, 0x01, 0x86,
                 0x6E);
MIME_DEFINE_GUID(IID_IAppDiagnosticInfoStatics2, 0x05B24B86, 0x1000, 0x4C90, 0xBB, 0x9F, 0x72, 0x35, 0x07, 0x1C, 0x50,
                 0xFE);
MIME_DEFINE_GUID(IID_IAppDiagnosticInfoWatcher, 0x75575070, 0x01D3, 0x489A, 0x93, 0x25, 0x52, 0xF9, 0xCC, 0x6E, 0xDE,
                 0x0A);
MIME_DEFINE_GUID(IID_IAppDiagnosticInfoWatcherEventArgs, 0x7017C716, 0xE1DA, 0x4C65, 0x99, 0xDF, 0x04, 0x6D, 0xFF,
                 0x5B, 0xE7, 0x1A);
MIME_DEFINE_GUID(IID_IAppInfoStatics, 0xCF1F782A, 0xE48B, 0x4F0C, 0x9B, 0x0B, 0x79, 0xC3, 0xF8, 0x95, 0x7D, 0xD7);
/* IAsyncOperation of IList of AppDiagnosticInfo and of DiagnosticAccessStatus. */
MIME_DEFINE_GUID(IID_IAsyncOperation_AppDiagnosticInfos, 0xD6A9D3B9, 0xF63C, 0x59BE, 0xA0, 0x96, 0x3E, 0x95, 0x57,
                 0xC4, 0x11, 0x82);
MIME_DEFINE_GUID(IID_IAsyncOperation_DiagnosticAccessStatus, 0x61C11BBE, 0x2618, 0x588A, 0xA7, 0xCA, 0xF6, 0x06,
                 0x91, 0x27, 0x23, 0x24);

#define E_ILLEGAL_METHOD_CALL_ ((HRESULT)0x8000000EL)
#define DIAGNOSTIC_ACCESS_LIMITED 2
#define DIAGNOSTIC_ACCESS_ALLOWED 3

static const WRT_ASYNC_TYPE g_list_op = {
    L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVector`1<Windows.System.AppDiagnosticInfo>>",
    &IID_IAsyncOperation_AppDiagnosticInfos, WRT_RESULT_OBJECT, FALSE};
static const WRT_ASYNC_TYPE g_access_op = {L"Windows.Foundation.IAsyncOperation`1<Windows.System.DiagnosticAccessStatus>",
                                           &IID_IAsyncOperation_DiagnosticAccessStatus, WRT_RESULT_UINT32, FALSE};

static void object_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static HRESULT STDMETHODCALLTYPE partial_trust(void *This, TrustLevel *level)
{
    if (!level)
        return E_POINTER;
    *level = PartialTrust;
    return S_OK;
}

#define PARTIAL_SLOTS                                                                                                  \
    (const void *)WrtSlotQuery, (const void *)WrtSlotAddRef, (const void *)WrtSlotRelease,                             \
        (const void *)WrtSlotGetIids, (const void *)WrtSlotGetRuntimeClassName, (const void *)partial_trust

/* ------------------------------------------------------------------ AppDiagnosticInfo */

typedef struct APP {
    WRT_AGILE Object;
    WCHAR *Aumid;
} APP;

static APP *app_of(void *iface)
{
    return (APP *)((WRT_IFACE *)iface)->Owner;
}

/* the AppInfo of the app, which Windows.ApplicationModel makes from its user model id. */
static HRESULT STDMETHODCALLTYPE app_get_app_info(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    HSTRING_HEADER h1, h2;
    HSTRING class_id, aumid;
    static const WCHAR name[] = L"Windows.ApplicationModel.AppInfo";
    void *statics = nullptr;
    HRESULT hr = WindowsCreateStringReference(name, RTL_NUMBER_OF(name) - 1, &h1, &class_id);
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(class_id, &IID_IAppInfoStatics, &statics);
    if (SUCCEEDED(hr))
        hr = WindowsCreateStringReference(app_of(This)->Aumid, (UINT32)wcslen(app_of(This)->Aumid), &h2, &aumid);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING, IInspectable **))(*(void ***)statics)[7])(statics, aumid,
                                                                                                    out);
    if (statics)
        ((IUnknown *)statics)->lpVtbl->Release(statics);
    return hr;
}

/* resource groups come from the process lifetime manager, which mime has not. */
static HRESULT STDMETHODCALLTYPE app_get_resource_groups(void *This, IInspectable **out)
{
    if (out)
        *out = nullptr;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE app_create_resource_group_watcher(void *This, IInspectable **out)
{
    if (out)
        *out = nullptr;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE app_launch(void *This, void **out)
{
    if (out)
        *out = nullptr;
    return E_NOTIMPL;
}

static const void *const g_app_vtbl[] = {PARTIAL_SLOTS, app_get_app_info};
static const void *const g_app2_vtbl[] = {PARTIAL_SLOTS, app_get_resource_groups, app_create_resource_group_watcher};
static const void *const g_app3_vtbl[] = {PARTIAL_SLOTS, app_launch};

static void app_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, ((APP *)object)->Aumid);
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_app_class = {
    L"Windows.System.AppDiagnosticInfo",
    4,
    {&IID_IAppDiagnosticInfo, &IID_IWeakReferenceSource, &IID_IAppDiagnosticInfo2, &IID_IAppDiagnosticInfo3},
    0,
    app_destroy};

static HRESULT app_new(const WCHAR *aumid, IInspectable **out)
{
    APP *a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*a));
    SIZE_T size = (wcslen(aumid) + 1) * sizeof(WCHAR);
    WCHAR *copy = a ? HeapAlloc(GetProcessHeap(), 0, size) : nullptr;
    if (!copy) {
        HeapFree(GetProcessHeap(), 0, a);
        return E_OUTOFMEMORY;
    }
    memcpy(copy, aumid, size);
    const void *vtables[] = {g_app_vtbl, &WrtWeakSourceVtbl, g_app2_vtbl, g_app3_vtbl};
    WrtAgileInit(&a->Object, &g_app_class, vtables);
    a->Aumid = copy;
    *out = WrtAgileIface(&a->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ the running apps */

/* the user model id of each app a process runs, once each, of the package or the app asked for when one is. */
static HRESULT running_apps(const WCHAR *package, const WCHAR *aumid, IInspectable **out)
{
    *out = nullptr;
    BYTE *buffer = ProcessSnapshot();
    if (!buffer)
        return E_OUTOFMEMORY;
    WCHAR (*ids)[130] = HeapAlloc(GetProcessHeap(), 0, 256 * sizeof(*ids));
    IInspectable **items = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 257 * sizeof(*items));
    UINT32 n = 0;
    HRESULT hr = ids && items ? S_OK : E_OUTOFMEMORY;
    for (const PROCESS_ENTRY *e = (const PROCESS_ENTRY *)buffer; e && SUCCEEDED(hr) && n < 256;
         e = e->NextEntryOffset ? (const PROCESS_ENTRY *)((const BYTE *)e + e->NextEntryOffset) : nullptr) {
        HANDLE pid = e->UniqueProcessId;
        HANDLE process = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)(ULONG_PTR)pid) : nullptr;
        if (process) {
            WCHAR id[130];
            UINT32 length = RTL_NUMBER_OF(id);
            if (!GetApplicationUserModelId(process, &length, id)) {
                BOOL wanted = !aumid || !_wcsicmp(id, aumid);
                if (wanted && package) {
                    WCHAR family[130];
                    UINT32 family_length = RTL_NUMBER_OF(family);
                    wanted = !GetPackageFamilyName(process, &family_length, family) && !_wcsicmp(family, package);
                }
                for (UINT32 k = 0; wanted && k < n; k++)
                    wanted = _wcsicmp(ids[k], id) != 0;
                if (wanted) {
                    lstrcpyW(ids[n], id);
                    hr = app_new(id, &items[n]);
                    if (SUCCEEDED(hr))
                        n++;
                }
            }
            CloseHandle(process);
        }
    }
    HeapFree(GetProcessHeap(), 0, ids);
    HeapFree(GetProcessHeap(), 0, buffer);
    if (FAILED(hr)) {
        for (UINT32 k = 0; k < n; k++)
            items[k]->lpVtbl->Release(items[k]);
        HeapFree(GetProcessHeap(), 0, items);
        return hr;
    }
    return VectorNew(&AppVectorType, items, n, out);
}

static HRESULT list_op(const WCHAR *package, const WCHAR *aumid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    IInspectable *list = nullptr;
    HRESULT hr = running_apps(package, aumid, &list);
    return WrtAsyncCompleted(&g_list_op, hr, 0, (IUnknown *)list, out);
}

static BOOL own_app(WCHAR *id, UINT32 room)
{
    return !GetApplicationUserModelId(GetCurrentProcess(), &room, id);
}

/* ------------------------------------------------------------------ AppDiagnosticInfoWatcher */

typedef struct WATCHER {
    WRT_AGILE Object;
    SRWLOCK Lock;
    INT32 Status;
    WRT_EVENT Added, Removed, Completed, Stopped;
} WATCHER;

typedef struct WATCHER_ARGS {
    WRT_AGILE Object;
    IInspectable *App;
} WATCHER_ARGS;

static HRESULT STDMETHODCALLTYPE args_get_app(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = ((WATCHER_ARGS *)((WRT_IFACE *)This)->Owner)->App;
    (*out)->lpVtbl->AddRef(*out);
    return S_OK;
}

static const void *const g_args_vtbl[] = {WRT_SLOTS_INSPECTABLE, args_get_app};

static void args_destroy(WRT_OBJECT *object)
{
    WATCHER_ARGS *a = (WATCHER_ARGS *)object;
    a->App->lpVtbl->Release(a->App);
    HeapFree(GetProcessHeap(), 0, a);
}

static const WRT_CLASS g_args_class = {L"Windows.System.AppDiagnosticInfoWatcherEventArgs",
                                       2,
                                       {&IID_IAppDiagnosticInfoWatcherEventArgs, &IID_IWeakReferenceSource},
                                       0,
                                       args_destroy};

static WATCHER *watcher_of(void *iface)
{
    return (WATCHER *)((WRT_IFACE *)iface)->Owner;
}

#define WATCHER_EVENT(name, field)                                                                                     \
    static HRESULT STDMETHODCALLTYPE watcher_add_##name(void *This, IWrtEventHandler *handler,                         \
                                                        EventRegistrationToken *token)                                 \
    {                                                                                                                  \
        return WrtEventAdd(&watcher_of(This)->field, handler, token);                                                  \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE watcher_remove_##name(void *This, EventRegistrationToken token)                  \
    {                                                                                                                  \
        return WrtEventRemove(&watcher_of(This)->field, token);                                                        \
    }

WATCHER_EVENT(added, Added)
WATCHER_EVENT(removed, Removed)
WATCHER_EVENT(completed, Completed)
WATCHER_EVENT(stopped, Stopped)

static HRESULT STDMETHODCALLTYPE watcher_get_status(void *This, INT32 *out)
{
    if (!out)
        return E_POINTER;
    WATCHER *w = watcher_of(This);
    AcquireSRWLockShared(&w->Lock);
    *out = w->Status;
    ReleaseSRWLockShared(&w->Lock);
    return S_OK;
}

/* AppDiagnosticInfoWatcherStatus: Created, Started, EnumerationCompleted, Stopping, Stopped, Aborted. */
enum { WATCHER_CREATED, WATCHER_STARTED, WATCHER_ENUMERATED, WATCHER_STOPPING, WATCHER_STOPPED };

/* the apps running now are added, then the enumeration completes; apps that start or end later are not followed. */
static HRESULT STDMETHODCALLTYPE watcher_start(void *This)
{
    WATCHER *w = watcher_of(This);
    AcquireSRWLockExclusive(&w->Lock);
    BOOL ok = w->Status == WATCHER_CREATED || w->Status == WATCHER_STOPPED;
    if (ok)
        w->Status = WATCHER_STARTED;
    ReleaseSRWLockExclusive(&w->Lock);
    if (!ok)
        return E_ILLEGAL_METHOD_CALL_;
    IInspectable *list = nullptr;
    if (SUCCEEDED(running_apps(nullptr, nullptr, &list))) {
        UINT32 count = 0;
        ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32 *))(*(void ***)list)[7])(list, &count);
        for (UINT32 i = 0; i < count; i++) {
            IInspectable *app = nullptr;
            ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32, IInspectable **))(*(void ***)list)[6])(list, i, &app);
            WATCHER_ARGS *a = app ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*a)) : nullptr;
            if (a) {
                const void *vtables[] = {g_args_vtbl, &WrtWeakSourceVtbl};
                WrtAgileInit(&a->Object, &g_args_class, vtables);
                a->App = app;
                WrtEventInvoke(&w->Added, WrtAgileIface(&w->Object), WrtAgileIface(&a->Object));
                WrtAgileRelease(&a->Object.Base.Ifaces[0]);
            } else if (app) {
                app->lpVtbl->Release(app);
            }
        }
        list->lpVtbl->Release(list);
    }
    AcquireSRWLockExclusive(&w->Lock);
    w->Status = WATCHER_ENUMERATED;
    ReleaseSRWLockExclusive(&w->Lock);
    WrtEventInvoke(&w->Completed, WrtAgileIface(&w->Object), nullptr);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE watcher_stop(void *This)
{
    WATCHER *w = watcher_of(This);
    AcquireSRWLockExclusive(&w->Lock);
    BOOL ok = w->Status == WATCHER_STARTED || w->Status == WATCHER_ENUMERATED;
    if (ok)
        w->Status = WATCHER_STOPPED;
    ReleaseSRWLockExclusive(&w->Lock);
    if (!ok)
        return E_ILLEGAL_METHOD_CALL_;
    WrtEventInvoke(&w->Stopped, WrtAgileIface(&w->Object), nullptr);
    return S_OK;
}

static const void *const g_watcher_vtbl[] = {PARTIAL_SLOTS,          watcher_add_added,     watcher_remove_added,
                                             watcher_add_removed,    watcher_remove_removed, watcher_add_completed,
                                             watcher_remove_completed, watcher_add_stopped, watcher_remove_stopped,
                                             watcher_get_status,     watcher_start,         watcher_stop};

static void watcher_destroy(WRT_OBJECT *object)
{
    WATCHER *w = (WATCHER *)object;
    WrtEventClear(&w->Added);
    WrtEventClear(&w->Removed);
    WrtEventClear(&w->Completed);
    WrtEventClear(&w->Stopped);
    HeapFree(GetProcessHeap(), 0, w);
}

static const WRT_CLASS g_watcher_class = {L"Windows.System.AppDiagnosticInfoWatcher",
                                          3,
                                          {&IID_IInspectable, &IID_IWeakReferenceSource, &IID_IAppDiagnosticInfoWatcher},
                                          0,
                                          watcher_destroy};

/* ------------------------------------------------------------------ statics */

static HRESULT STDMETHODCALLTYPE factory_activate_instance(void *This, IInspectable **instance)
{
    if (instance)
        *instance = nullptr;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE statics_request_info(void *This, void **out)
{
    return list_op(nullptr, nullptr, out);
}

static HRESULT STDMETHODCALLTYPE statics_create_watcher(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WATCHER *w = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*w));
    if (!w)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_watcher_vtbl, &WrtWeakSourceVtbl, g_watcher_vtbl};
    WrtAgileInit(&w->Object, &g_watcher_class, vtables);
    InitializeSRWLock(&w->Lock);
    InitializeSRWLock(&w->Added.Lock);
    InitializeSRWLock(&w->Removed.Lock);
    InitializeSRWLock(&w->Completed.Lock);
    InitializeSRWLock(&w->Stopped.Lock);
    *out = WrtAgileIface(&w->Object);
    return S_OK;
}

/* a program outside an app container may look at every app; one inside is limited to its own. */
static HRESULT STDMETHODCALLTYPE statics_request_access(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    HANDLE token = nullptr;
    ULONG container = 0, size = 0;
    if (NtOpenProcessToken(GetCurrentProcess(), 0x0008, &token) >= 0) {
        NtQueryInformationToken(token, 29, &container, sizeof(container), &size);
        CloseHandle(token);
    }
    return WrtAsyncCompleted(&g_access_op, S_OK, container ? DIAGNOSTIC_ACCESS_LIMITED : DIAGNOSTIC_ACCESS_ALLOWED,
                             nullptr, out);
}

static HRESULT STDMETHODCALLTYPE statics_request_for_package(void *This, HSTRING package, void **out)
{
    UINT32 length = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(package, &length);
    return list_op(text ? text : L"", nullptr, out);
}

/* the app of the caller, which a program outside a package has not. */
static HRESULT STDMETHODCALLTYPE statics_request_for_this_app(void *This, void **out)
{
    WCHAR id[130];
    if (!own_app(id, RTL_NUMBER_OF(id))) {
        if (out)
            *out = nullptr;
        RoOriginateErrorW(E_ILLEGAL_METHOD_CALL_, 0, nullptr);
        return E_ILLEGAL_METHOD_CALL_;
    }
    return list_op(nullptr, id, out);
}

static HRESULT STDMETHODCALLTYPE statics_request_for_app(void *This, HSTRING aumid, void **out)
{
    UINT32 length = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(aumid, &length);
    return list_op(nullptr, text ? text : L"", out);
}

static const void *const g_factory_vtbl[] = {PARTIAL_SLOTS, factory_activate_instance};
static const void *const g_statics_vtbl[] = {PARTIAL_SLOTS, statics_request_info};
static const void *const g_statics2_vtbl[] = {PARTIAL_SLOTS,
                                              statics_create_watcher,
                                              statics_request_access,
                                              statics_request_for_package,
                                              statics_request_for_this_app,
                                              statics_request_for_app};

/* the factory of windows' library is agile but has no name and no weak references. */
static const WRT_CLASS g_factory_class = {
    nullptr, 3, {&IID_IActivationFactory, &IID_IAppDiagnosticInfoStatics, &IID_IAppDiagnosticInfoStatics2}, 0,
    object_destroy};

HRESULT AppFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_factory_vtbl, g_statics_vtbl, g_statics2_vtbl};
    WrtAgileInit(f, &g_factory_class, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}
