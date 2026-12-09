#include "windows_web_diagnostics_private.h"

typedef UINT64 TRACEHANDLE_;
#define INVALID_TRACE_ ((TRACEHANDLE_)-1)

/* EVENT_TRACE_PROPERTIES with the room for the name after it. */
typedef struct TRACE_PROPERTIES {
    ULONG WnodeSize, ProviderId;
    UINT64 HistoricalContext;
    INT64 TimeStamp;
    GUID Guid;
    ULONG ClientContext, Flags;
    ULONG BufferSize, MinimumBuffers, MaximumBuffers, MaximumFileSize, LogFileMode, FlushTimer, EnableFlags;
    LONG AgeLimit;
    ULONG NumberOfBuffers, FreeBuffers, EventsLost, BuffersWritten, LogBuffersLost, RealTimeBuffersLost;
    HANDLE LoggerThreadId;
    ULONG LogFileNameOffset, LoggerNameOffset;
} TRACE_PROPERTIES;

typedef struct TRACE_FILTER {
    UINT64 Ptr;
    ULONG Size, Type;
} TRACE_FILTER;

typedef struct TRACE_ENABLE {
    ULONG Version, EnableProperty, ControlFlags;
    GUID SourceId;
    TRACE_FILTER *Filters;
    ULONG FilterCount;
} TRACE_ENABLE;

/* EVENT_TRACE_LOGFILEW: the members the consumer sets, the others zero. */
typedef struct TRACE_LOGFILE {
    PWSTR LogFileName, LoggerName;
    INT64 CurrentTime;
    ULONG BuffersRead, ProcessTraceMode;
#ifdef _WIN64
    BYTE Middle[392];
#else
    BYTE Middle[376];
#endif
    void(WINAPI *EventRecordCallback)(void *record);
    ULONG IsKernelTrace;
    PVOID Context;
} TRACE_LOGFILE;

DECLSPEC_IMPORT ULONG WINAPI StartTraceW(TRACEHANDLE_ *handle, LPCWSTR name, TRACE_PROPERTIES *properties);
DECLSPEC_IMPORT ULONG WINAPI StopTraceW(TRACEHANDLE_ handle, LPCWSTR name, TRACE_PROPERTIES *properties);
DECLSPEC_IMPORT ULONG WINAPI QueryAllTracesW(TRACE_PROPERTIES **properties, ULONG count, ULONG *loggers);
DECLSPEC_IMPORT ULONG WINAPI EnableTraceEx2(TRACEHANDLE_ handle, const GUID *provider, ULONG control, UCHAR level,
                                            ULONGLONG any, ULONGLONG all, ULONG timeout, TRACE_ENABLE *parameters);
DECLSPEC_IMPORT TRACEHANDLE_ WINAPI OpenTraceW(TRACE_LOGFILE *logfile);
DECLSPEC_IMPORT ULONG WINAPI ProcessTrace(TRACEHANDLE_ *handles, ULONG count, FILETIME *start, FILETIME *end);
DECLSPEC_IMPORT ULONG WINAPI CloseTrace(TRACEHANDLE_ handle);

#define EVENT_TRACE_REAL_TIME_MODE_ 0x100
#define PROCESS_TRACE_MODE_EVENT_RECORD_ 0x10000000
#define EVENT_FILTER_TYPE_PID_ 0x80000004
#define TRACE_NAME_ROOM 104

static const GUID g_wininet = {0x43D1A55C, 0x76D6, 0x4F7E, {0x99, 0x5C, 0x64, 0xC7, 0x11, 0xE5, 0xCA, 0xFE}};
static const GUID g_capture = {0xA70FF94F, 0x570B, 0x4979, {0xBA, 0x5C, 0xE5, 0x9C, 0x9F, 0xEA, 0xB6, 0x1B}};
static const GUID g_urlmon = {0x245F975D, 0x909D, 0x49ED, {0xB8, 0xF9, 0x9A, 0x75, 0x69, 0x1D, 0x6B, 0x6B}};
static const GUID g_mshtml = {0x9E3B3947, 0xCA5D, 0x4614, {0x91, 0xA2, 0x7B, 0x62, 0x4E, 0x0E, 0x72, 0x44}};

/* the providers the session enables for the process and the keywords of the events it reads. */
static const struct {
    const GUID *Provider;
    ULONGLONG Keywords;
} g_providers[] = {
    {&g_wininet, 0x200},
    {&g_capture, 0x40000000000ULL},
    {&g_urlmon, 0x2},
    {&g_mshtml, 0x2000000000ULL},
};

/* IAgileReference of combase: a handler of an apartment called back from any thread through its proxy. */
typedef struct IAgileReference_ IAgileReference_;
typedef struct IAgileReference_Vtbl {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(IAgileReference_ *This, REFIID riid, void **object);
    ULONG(STDMETHODCALLTYPE *AddRef)(IAgileReference_ *This);
    ULONG(STDMETHODCALLTYPE *Release)(IAgileReference_ *This);
    HRESULT(STDMETHODCALLTYPE *Resolve)(IAgileReference_ *This, REFIID riid, void **object);
} IAgileReference_Vtbl;
struct IAgileReference_ {
    const IAgileReference_Vtbl *lpVtbl;
};

DECLSPEC_IMPORT HRESULT WINAPI RoGetAgileReference(ULONG options, REFIID riid, IUnknown *object,
                                                   IAgileReference_ **reference);

MIME_DEFINE_GUID(IID_HttpDiagnosticProviderRequestSentEventHandler, 0xF8E10321, 0x47BD, 0x526A, 0xA9, 0xB2, 0x3B, 0xF1,
                 0x2F, 0x72, 0x5F, 0x8B);
MIME_DEFINE_GUID(IID_HttpDiagnosticProviderResponseReceivedEventHandler, 0x2EEF1846, 0x8176, 0x52AF, 0x8D, 0x2B, 0xE0,
                 0xC9, 0x32, 0x51, 0x2E, 0x9F);
MIME_DEFINE_GUID(IID_HttpDiagnosticProviderRequestResponseCompletedEventHandler, 0x2281AD23, 0x9C8D, 0x5D82, 0x9B,
                 0x20, 0xBC, 0xF1, 0x57, 0xB0, 0x4F, 0xD9);

typedef struct AGILE_HANDLER {
    IWrtEventHandler Iface;
    volatile LONG Refs;
    const IID *Iid;
    IAgileReference_ *Reference;
} AGILE_HANDLER;

static HRESULT STDMETHODCALLTYPE agile_query(IWrtEventHandler *This, REFIID riid, void **object)
{
    AGILE_HANDLER *h = (AGILE_HANDLER *)This;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAgileObject) || IsEqualIID(riid, h->Iid)) {
        InterlockedIncrement(&h->Refs);
        *object = This;
        return S_OK;
    }
    *object = nullptr;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE agile_add_ref(IWrtEventHandler *This)
{
    return (ULONG)InterlockedIncrement(&((AGILE_HANDLER *)This)->Refs);
}

static ULONG STDMETHODCALLTYPE agile_release(IWrtEventHandler *This)
{
    AGILE_HANDLER *h = (AGILE_HANDLER *)This;
    LONG refs = InterlockedDecrement(&h->Refs);
    if (!refs) {
        h->Reference->lpVtbl->Release(h->Reference);
        HeapFree(GetProcessHeap(), 0, h);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE agile_invoke(IWrtEventHandler *This, IInspectable *sender, IInspectable *args)
{
    AGILE_HANDLER *h = (AGILE_HANDLER *)This;
    IWrtEventHandler *handler = nullptr;
    HRESULT hr = h->Reference->lpVtbl->Resolve(h->Reference, h->Iid, (void **)&handler);
    if (SUCCEEDED(hr)) {
        hr = handler->lpVtbl->Invoke(handler, sender, args);
        handler->lpVtbl->Release(handler);
    }
    return hr;
}

static const IWrtEventHandlerVtbl g_agile_vtbl = {agile_query, agile_add_ref, agile_release, agile_invoke};

/* a handler that is not agile is kept as an agile reference and called in its apartment, as windows' event sources do. */
static HRESULT add_handler(WRT_EVENT *event, const IID *iid, IWrtEventHandler *handler, EventRegistrationToken *token)
{
    if (!handler || !token)
        return WrtEventAdd(event, handler, token);
    IUnknown *agile = nullptr;
    if (SUCCEEDED(handler->lpVtbl->QueryInterface(handler, &IID_IAgileObject, (void **)&agile))) {
        agile->lpVtbl->Release(agile);
        return WrtEventAdd(event, handler, token);
    }
    AGILE_HANDLER *h = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*h));
    if (!h)
        return E_OUTOFMEMORY;
    HRESULT hr = RoGetAgileReference(0, iid, (IUnknown *)handler, &h->Reference);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, h);
        return hr;
    }
    h->Iface.lpVtbl = &g_agile_vtbl;
    h->Refs = 1;
    h->Iid = iid;
    hr = WrtEventAdd(event, &h->Iface, token);
    agile_release(&h->Iface);
    return hr;
}

static HRESULT from_win32(ULONG error)
{
    return error ? HRESULT_FROM_WIN32(error) : S_OK;
}

typedef struct PROVIDER {
    WRT_AGILE Object;
    SRWLOCK Lock;
    UINT32 Pid;
    volatile LONG Started;
    WRT_EVENT Sent, Received, Completed;
    union {
        TRACE_PROPERTIES Properties;
        BYTE Room[sizeof(TRACE_PROPERTIES) + TRACE_NAME_ROOM];
    };
    TRACEHANDLE_ Session, Consumer;
    HANDLE Thread;
    DIAG_SOURCE *Source;
} PROVIDER;

static PROVIDER *provider_of(void *iface)
{
    return (PROVIDER *)((WRT_IFACE *)iface)->Owner;
}

static WCHAR *session_name(PROVIDER *p)
{
    return (WCHAR *)(p->Room + sizeof(TRACE_PROPERTIES));
}

static void hex(WCHAR *out, UINT64 value)
{
    WCHAR digits[17];
    int n = 0;
    do {
        digits[n++] = L"0123456789ABCDEF"[value & 15];
        value >>= 4;
    } while (value);
    while (n)
        *out++ = digits[--n];
    *out = 0;
}

/* the properties of the session, named after the process and the moment the provider was made. */
static void init_properties(PROVIDER *p)
{
    memset(p->Room, 0, sizeof(p->Room));
    p->Properties.WnodeSize = sizeof(p->Room);
    p->Properties.ClientContext = 1;
    p->Properties.MinimumBuffers = 32;
    p->Properties.LogFileMode = EVENT_TRACE_REAL_TIME_MODE_;
    p->Properties.LoggerNameOffset = sizeof(TRACE_PROPERTIES);
    LARGE_INTEGER counter;
    if (!QueryPerformanceCounter(&counter))
        counter.QuadPart = (LONGLONG)GetTickCount64();
    WCHAR *name = session_name(p);
    lstrcpyW(name, L"HttpDiagnosticProvider-");
    hex(name + lstrlenW(name), GetCurrentProcessId());
    lstrcatW(name, L"-");
    hex(name + lstrlenW(name), (UINT64)counter.QuadPart);
}

#define ORPHAN_ROOM 4216
#define ORPHAN_MAX 64

/* the sessions of providers of processes that are gone: windows stops them before it starts one. */
static void close_orphaned_sessions(void)
{
    BYTE *room = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ORPHAN_ROOM * ORPHAN_MAX);
    if (!room)
        return;
    TRACE_PROPERTIES *list[ORPHAN_MAX];
    for (int i = 0; i < ORPHAN_MAX; i++) {
        list[i] = (TRACE_PROPERTIES *)(room + i * ORPHAN_ROOM);
        list[i]->WnodeSize = ORPHAN_ROOM;
        list[i]->LoggerNameOffset = sizeof(TRACE_PROPERTIES);
        list[i]->LogFileNameOffset = sizeof(TRACE_PROPERTIES) + 1024 * sizeof(WCHAR);
    }
    ULONG count = 0, error = QueryAllTracesW(list, ORPHAN_MAX, &count);
    for (ULONG i = 0; (error == ERROR_SUCCESS || error == ERROR_MORE_DATA) && i < count && i < ORPHAN_MAX; i++) {
        WCHAR *name = (WCHAR *)((BYTE *)list[i] + sizeof(TRACE_PROPERTIES));
        if (_wcsnicmp(name, L"HttpDiagnosticProvider", 22))
            continue;
        DWORD pid = DiagNumber(name + 23, 16);
        if (pid - 1 > 0xFFFFFFFDu)
            continue;
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        BOOL gone;
        if (process) {
            gone = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
            CloseHandle(process);
        } else {
            gone = GetLastError() == ERROR_INVALID_PARAMETER;
        }
        if (gone)
            StopTraceW(0, name, list[i]);
    }
    HeapFree(GetProcessHeap(), 0, room);
}

static void stop_session(PROVIDER *p)
{
    if (p->Session == INVALID_TRACE_)
        return;
    StopTraceW(p->Session, session_name(p), &p->Properties);
    p->Session = INVALID_TRACE_;
}

static void WINAPI on_record(void *record)
{
    const struct {
        BYTE Header[80];
        ULONG BufferContext;
        USHORT ExtendedDataCount, UserDataLength;
        PVOID ExtendedData, UserData, UserContext;
    } *r = record;
    PROVIDER *p = r->UserContext;
    DiagSourceEvent(p->Source, record);
}

static DWORD WINAPI consume(void *context)
{
    PROVIDER *p = context;
    TRACE_LOGFILE log;
    memset(&log, 0, sizeof(log));
    log.LoggerName = session_name(p);
    log.ProcessTraceMode = PROCESS_TRACE_MODE_EVENT_RECORD_ | EVENT_TRACE_REAL_TIME_MODE_;
    log.EventRecordCallback = on_record;
    log.Context = p;
    TRACEHANDLE_ handle = OpenTraceW(&log);
    if (handle == INVALID_TRACE_)
        return GetLastError();
    p->Consumer = handle;
    ULONG error = ProcessTrace(&handle, 1, nullptr, nullptr);
    return error;
}

/* the session for the process, its providers enabled for that process only, and the thread that reads it. */
static HRESULT trace_start(PROVIDER *p)
{
    close_orphaned_sessions();
    ULONG error = StartTraceW(&p->Session, session_name(p), &p->Properties);
    if (error) {
        p->Session = INVALID_TRACE_;
        return from_win32(error);
    }
    UINT32 pid = p->Pid;
    TRACE_FILTER filter = {(UINT64)(ULONG_PTR)&pid, sizeof(pid), EVENT_FILTER_TYPE_PID_};
    TRACE_ENABLE parameters = {1, 0, 0, g_wininet, &filter, 1};
    for (SIZE_T i = 0; i < ARRAYSIZE(g_providers); i++) {
        error = EnableTraceEx2(p->Session, g_providers[i].Provider, 1, 0, g_providers[i].Keywords, 0, 0, &parameters);
        if (error) {
            stop_session(p);
            return from_win32(error);
        }
    }
    p->Consumer = INVALID_TRACE_;
    p->Thread = CreateThread(nullptr, 0, consume, p, 0, nullptr);
    if (!p->Thread) {
        error = GetLastError();
        stop_session(p);
        return from_win32(error);
    }
    return S_OK;
}

static void trace_stop(PROVIDER *p)
{
    stop_session(p);
    if (p->Thread) {
        WaitForSingleObject(p->Thread, INFINITE);
        CloseHandle(p->Thread);
        p->Thread = nullptr;
    }
    if (p->Consumer != INVALID_TRACE_)
        CloseTrace(p->Consumer);
    p->Consumer = INVALID_TRACE_;
}

/* ------------------------------------------------------------------ HttpDiagnosticProvider */

static void raise(void *context, int kind, DIAG_DOWNLOAD *d)
{
    PROVIDER *p = context;
    IInspectable *args = nullptr;
    HRESULT hr = kind == DIAG_SENT       ? DiagSentArgsNew(d, &args)
                 : kind == DIAG_RECEIVED ? DiagReceivedArgsNew(d, &args)
                                         : DiagCompletedArgsNew(d, &args);
    if (FAILED(hr))
        return;
    if (p->Started) {
        WRT_EVENT *event = kind == DIAG_SENT ? &p->Sent : kind == DIAG_RECEIVED ? &p->Received : &p->Completed;
        WrtEventInvoke(event, WrtAgileIface(&p->Object), args);
    }
    args->lpVtbl->Release(args);
}

static HRESULT STDMETHODCALLTYPE provider_start(void *This)
{
    PROVIDER *p = provider_of(This);
    AcquireSRWLockExclusive(&p->Lock);
    HRESULT hr = p->Started ? E_ILLEGAL_METHOD_CALL : trace_start(p);
    if (SUCCEEDED(hr))
        p->Started = TRUE;
    ReleaseSRWLockExclusive(&p->Lock);
    if (hr == E_ILLEGAL_METHOD_CALL)
        RoOriginateErrorW(hr, 0, nullptr);
    return hr;
}

static HRESULT STDMETHODCALLTYPE provider_stop(void *This)
{
    PROVIDER *p = provider_of(This);
    AcquireSRWLockExclusive(&p->Lock);
    HRESULT hr = p->Started ? S_OK : E_ILLEGAL_METHOD_CALL;
    if (SUCCEEDED(hr)) {
        trace_stop(p);
        p->Started = FALSE;
    }
    ReleaseSRWLockExclusive(&p->Lock);
    if (FAILED(hr))
        RoOriginateErrorW(hr, 0, nullptr);
    return hr;
}

static HRESULT STDMETHODCALLTYPE provider_add_sent(void *This, IWrtEventHandler *handler, EventRegistrationToken *token)
{
    return add_handler(&provider_of(This)->Sent, &IID_HttpDiagnosticProviderRequestSentEventHandler, handler, token);
}

static HRESULT STDMETHODCALLTYPE provider_remove_sent(void *This, EventRegistrationToken token)
{
    return WrtEventRemove(&provider_of(This)->Sent, token);
}

static HRESULT STDMETHODCALLTYPE provider_add_received(void *This, IWrtEventHandler *handler,
                                                       EventRegistrationToken *token)
{
    return add_handler(&provider_of(This)->Received, &IID_HttpDiagnosticProviderResponseReceivedEventHandler, handler,
                       token);
}

static HRESULT STDMETHODCALLTYPE provider_remove_received(void *This, EventRegistrationToken token)
{
    return WrtEventRemove(&provider_of(This)->Received, token);
}

static HRESULT STDMETHODCALLTYPE provider_add_completed(void *This, IWrtEventHandler *handler,
                                                        EventRegistrationToken *token)
{
    return add_handler(&provider_of(This)->Completed, &IID_HttpDiagnosticProviderRequestResponseCompletedEventHandler,
                       handler, token);
}

static HRESULT STDMETHODCALLTYPE provider_remove_completed(void *This, EventRegistrationToken token)
{
    return WrtEventRemove(&provider_of(This)->Completed, token);
}

static const void *const g_provider_vtbl[] = {(const void *)WrtSlotQuery,
                                              (const void *)WrtSlotAddRef,
                                              (const void *)WrtSlotRelease,
                                              (const void *)WrtSlotGetIids,
                                              (const void *)WrtSlotGetRuntimeClassName,
                                              (const void *)DiagPartialTrust,
                                              provider_start,
                                              provider_stop,
                                              provider_add_sent,
                                              provider_remove_sent,
                                              provider_add_received,
                                              provider_remove_received,
                                              provider_add_completed,
                                              provider_remove_completed};

static void provider_destroy(WRT_OBJECT *object)
{
    PROVIDER *p = (PROVIDER *)object;
    if (p->Started)
        trace_stop(p);
    DiagSourceFree(p->Source);
    WrtEventClear(&p->Sent);
    WrtEventClear(&p->Received);
    WrtEventClear(&p->Completed);
    HeapFree(GetProcessHeap(), 0, p);
}

/* the weak reference source shows in the interfaces of the provider, as windows lists it. */
static const WRT_CLASS g_provider_class = {L"Windows.Web.Http.Diagnostics.HttpDiagnosticProvider",
                                           2,
                                           {&IID_IHttpDiagnosticProvider, &IID_IWeakReferenceSource},
                                           0,
                                           provider_destroy};

static HRESULT provider_new(UINT32 pid, IInspectable **out)
{
    PROVIDER *p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*p));
    if (!p)
        return E_OUTOFMEMORY;
    p->Source = DiagSourceNew(raise, p);
    if (!p->Source) {
        HeapFree(GetProcessHeap(), 0, p);
        return E_OUTOFMEMORY;
    }
    const void *vtables[] = {g_provider_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&p->Object, &g_provider_class, vtables);
    InitializeSRWLock(&p->Lock);
    InitializeSRWLock(&p->Sent.Lock);
    InitializeSRWLock(&p->Received.Lock);
    InitializeSRWLock(&p->Completed.Lock);
    p->Pid = pid;
    p->Session = p->Consumer = INVALID_TRACE_;
    init_properties(p);
    *out = WrtAgileIface(&p->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ factory */

static HRESULT STDMETHODCALLTYPE factory_query(void *This, REFIID riid, void **object)
{
    if (object && IsEqualIID(riid, &IID_IAgileObject)) {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    return WrtQuery(This, riid, object);
}

static ULONG STDMETHODCALLTYPE factory_add_ref(void *This)
{
    return WrtAddRef(This);
}

static ULONG STDMETHODCALLTYPE factory_release(void *This)
{
    return WrtRelease(This);
}

static HRESULT STDMETHODCALLTYPE factory_activate_instance(void *This, IInspectable **instance)
{
    if (instance)
        *instance = nullptr;
    return E_NOTIMPL;
}

/* the provider of the process the diagnostic information is of. */
static HRESULT STDMETHODCALLTYPE factory_create(void *This, IInspectable *info, IInspectable **out)
{
    if (!out) {
        RoOriginateErrorW(E_POINTER, 0, L"result");
        return E_POINTER;
    }
    *out = nullptr;
    if (!info)
        return E_INVALIDARG;
    UINT32 pid = 0;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32 *))SLOT(info, 6))(info, &pid);
    if (FAILED(hr)) {
        RoOriginateErrorW(hr, 0, nullptr);
        return hr;
    }
    return provider_new(pid, out);
}

#define FACTORY_SLOTS                                                                                                  \
    (const void *)factory_query, (const void *)factory_add_ref, (const void *)factory_release,                        \
        (const void *)WrtSlotGetIids, (const void *)WrtSlotGetRuntimeClassName, (const void *)DiagPartialTrust

static const void *const g_factory_vtbl[] = {FACTORY_SLOTS, factory_activate_instance};
static const void *const g_statics_vtbl[] = {FACTORY_SLOTS, factory_create};

static void factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

/* the factory of windows' library is neither agile nor named. */
static const WRT_CLASS g_factory_class = {
    nullptr, 2, {&IID_IActivationFactory, &IID_IHttpDiagnosticProviderStatics}, 0, factory_destroy};

HRESULT ProviderFactory(IActivationFactory **out)
{
    WRT_OBJECT *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_factory_vtbl, g_statics_vtbl};
    WrtInit(f, &g_factory_class, vtables);
    *out = (IActivationFactory *)&f->Ifaces[0];
    return S_OK;
}
