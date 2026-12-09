/*
 * asynchronous operations, agile like the system's. one is either over when it is handed out, or running: its work
 * goes to the thread pool and ends it with WrtAsyncFinish, reporting progress on the way. as in the system's: the
 * completed handler is given once and called when the operation ends, at once when it is over already; Cancel asks
 * a running operation to stop and ends it as canceled; the results are there only for a completed operation, the
 * error of a failed one, and E_ILLEGAL_METHOD_CALL otherwise; Close of a running operation is an illegal change of
 * state.
 */
#include "winrt.h"

#define E_ILLEGAL_STATE_CHANGE_ ((HRESULT)0x8000000DL)

struct WRT_ASYNC {
    WRT_AGILE Object;
    SRWLOCK Lock;
    const WRT_ASYNC_TYPE *Type;
    WRT_CLASS Class;
    UINT32 Id;
    AsyncStatus Status;
    HRESULT Error;
    BOOL Closed, CancelAsked;
    IAsyncCompletedHandler *Handler; /* or the agile reference of it, when the type names its iid. */
    IUnknown *Progress;
    LONG CompletedGiven, ProgressGiven;
    UINT64 Value;
    IUnknown *Result;
    HSTRING String;
    WRT_ASYNC_WORK Work;
    void *Context;
    void (*FreeContext)(void *context);
    void (*Cancel)(void *context);
};

typedef struct WRT_ASYNC ASYNC;

/* IAsyncOperationWithProgress: the progress handler comes before the completed one. */
typedef struct IWrtAsyncProgress IWrtAsyncProgress;
#define IWrtAsyncProgress_METHODS(T)                                                                                   \
    MIME_INSPECTABLE_METHODS(T)                                                                                        \
    HRESULT(STDMETHODCALLTYPE *put_Progress)(T * This, IUnknown * handler);                                            \
    HRESULT(STDMETHODCALLTYPE *get_Progress)(T * This, IUnknown * *handler);                                           \
    HRESULT(STDMETHODCALLTYPE *put_Completed)(T * This, IAsyncCompletedHandler * handler);                             \
    HRESULT(STDMETHODCALLTYPE *get_Completed)(T * This, IAsyncCompletedHandler * *handler);                            \
    HRESULT(STDMETHODCALLTYPE *GetResults)(T * This, void *result);
MIME_COM_INTERFACE(IWrtAsyncProgress)

static volatile LONG g_ids;

/* strings belong to combase, which not every library linking this one imports. */
static FARPROC combase_proc(LPCSTR name)
{
    HMODULE combase = LoadLibraryW(L"combase.dll");
    return combase ? GetProcAddress(combase, name) : nullptr;
}

typedef struct IWrtAgileReference IWrtAgileReference;
#define IWrtAgileReference_METHODS(T)                                                                                  \
    MIME_IUNKNOWN_METHODS(T)                                                                                           \
    HRESULT(STDMETHODCALLTYPE *Resolve)(T * This, REFIID riid, void **object);
MIME_COM_INTERFACE(IWrtAgileReference)

/* RoGetAgileReference of combase, AGILEREFERENCE_DEFAULT. */
static HRESULT agile_reference(const IID *iid, IUnknown *object, IUnknown **out)
{
    typedef HRESULT(WINAPI * GET)(ULONG, REFIID, IUnknown *, IUnknown **);
    GET get = (GET)(void *)combase_proc("RoGetAgileReference");
    *out = nullptr;
    return get ? get(0, iid, object, out) : E_NOTIMPL;
}

/* the handler a stored one stands for, referenced: itself, or what its agile reference resolves to. */
static IUnknown *resolve_handler(IUnknown *stored, const IID *iid)
{
    if (!stored)
        return nullptr;
    if (!iid) {
        stored->lpVtbl->AddRef(stored);
        return stored;
    }
    IUnknown *handler = nullptr;
    if (FAILED(((IWrtAgileReference *)stored)->lpVtbl->Resolve((IWrtAgileReference *)stored, iid, (void **)&handler)))
        handler = nullptr;
    return handler;
}

static void delete_string(HSTRING string)
{
    typedef HRESULT(WINAPI * DELETE_STRING)(HSTRING);
    DELETE_STRING free_string = string ? (DELETE_STRING)(void *)combase_proc("WindowsDeleteString") : nullptr;
    if (free_string)
        free_string(string);
}

static ASYNC *async_of(void *iface)
{
    return (ASYNC *)((WRT_IFACE *)iface)->Owner;
}

WRT_AGILE_THUNKS(IAsyncInfo)
WRT_AGILE_THUNKS(IAsyncAction)
WRT_AGILE_THUNKS(IAsyncOperation)
WRT_AGILE_THUNKS(IWrtAsyncProgress)

static HRESULT live(ASYNC *a)
{
    return a->Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}

static HRESULT STDMETHODCALLTYPE info_get_id(IAsyncInfo *This, UINT32 *id)
{
    ASYNC *a = async_of(This);
    if (!id)
        return E_POINTER;
    AcquireSRWLockShared(&a->Lock);
    HRESULT hr = live(a);
    *id = SUCCEEDED(hr) ? a->Id : 0;
    ReleaseSRWLockShared(&a->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE info_get_status(IAsyncInfo *This, AsyncStatus *status)
{
    ASYNC *a = async_of(This);
    if (!status)
        return E_POINTER;
    AcquireSRWLockShared(&a->Lock);
    HRESULT hr = live(a);
    *status = SUCCEEDED(hr) ? a->Status : AsyncStatus_Started;
    ReleaseSRWLockShared(&a->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE info_get_error(IAsyncInfo *This, HRESULT *error)
{
    ASYNC *a = async_of(This);
    if (!error)
        return E_POINTER;
    AcquireSRWLockShared(&a->Lock);
    HRESULT hr = live(a);
    *error = SUCCEEDED(hr) ? a->Error : S_OK;
    ReleaseSRWLockShared(&a->Lock);
    return hr;
}

/* a running operation is asked to stop once; an operation that is over stays as it ended. */
static HRESULT STDMETHODCALLTYPE info_cancel(IAsyncInfo *This)
{
    ASYNC *a = async_of(This);
    AcquireSRWLockExclusive(&a->Lock);
    HRESULT hr = live(a);
    BOOL ask = SUCCEEDED(hr) && a->Status == AsyncStatus_Started && !a->CancelAsked;
    if (ask)
        a->CancelAsked = TRUE;
    void (*cancel)(void *) = ask ? a->Cancel : nullptr;
    ReleaseSRWLockExclusive(&a->Lock);
    if (cancel)
        cancel(a->Context);
    return hr;
}

static HRESULT STDMETHODCALLTYPE info_close(IAsyncInfo *This)
{
    ASYNC *a = async_of(This);
    AcquireSRWLockExclusive(&a->Lock);
    HRESULT hr = a->Status == AsyncStatus_Started && !a->Closed ? E_ILLEGAL_STATE_CHANGE_ : S_OK;
    if (SUCCEEDED(hr))
        a->Closed = TRUE;
    ReleaseSRWLockExclusive(&a->Lock);
    return hr;
}

static const IAsyncInfoVtbl info_vtbl = {WRT_INSPECTABLE_ENTRIES(IAsyncInfo), info_get_id, info_get_status,
                                         info_get_error, info_cancel, info_close};

/* PutOnComplete of AsyncBaseFTM: once, a closed operation refuses, no handler takes none. */
static HRESULT put_completed_agile(ASYNC *a, IAsyncCompletedHandler *handler)
{
    AcquireSRWLockExclusive(&a->Lock);
    HRESULT hr = a->Closed ? E_ILLEGAL_METHOD_CALL : InterlockedIncrement(&a->CompletedGiven) != 1
                                                       ? E_ILLEGAL_DELEGATE_ASSIGNMENT
                                                       : S_OK;
    IUnknown *reference = nullptr;
    if (SUCCEEDED(hr) && handler)
        hr = agile_reference(a->Type->CompletedIid, (IUnknown *)handler, &reference);
    if (SUCCEEDED(hr))
        a->Handler = (IAsyncCompletedHandler *)reference;
    AsyncStatus status = a->Status;
    ReleaseSRWLockExclusive(&a->Lock);
    if (SUCCEEDED(hr) && reference && status != AsyncStatus_Started)
        handler->lpVtbl->Invoke(handler, WrtAgileIface(&a->Object), status);
    return hr;
}

/* the handler is given once, and called at once when the operation is over already. */
static HRESULT put_completed(ASYNC *a, IAsyncCompletedHandler *handler)
{
    if (a->Type->CompletedIid)
        return put_completed_agile(a, handler);
    AcquireSRWLockExclusive(&a->Lock);
    HRESULT hr = live(a);
    if (SUCCEEDED(hr) && a->Handler)
        hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
    if (SUCCEEDED(hr) && !handler)
        hr = E_INVALIDARG;
    AsyncStatus status = a->Status;
    if (SUCCEEDED(hr)) {
        handler->lpVtbl->AddRef(handler);
        a->Handler = handler;
    }
    ReleaseSRWLockExclusive(&a->Lock);
    if (SUCCEEDED(hr) && status != AsyncStatus_Started)
        handler->lpVtbl->Invoke(handler, WrtAgileIface(&a->Object), status);
    return hr;
}

static HRESULT get_completed(ASYNC *a, IAsyncCompletedHandler **handler)
{
    if (!handler)
        return E_POINTER;
    AcquireSRWLockShared(&a->Lock);
    HRESULT hr = live(a);
    *handler = SUCCEEDED(hr) ? (IAsyncCompletedHandler *)resolve_handler((IUnknown *)a->Handler, a->Type->CompletedIid)
                             : nullptr;
    ReleaseSRWLockShared(&a->Lock);
    return hr;
}

static HRESULT get_results(ASYNC *a, void *result)
{
    WRT_RESULT_KIND kind = a->Type->Result;
    if (kind != WRT_RESULT_NONE && !result)
        return E_POINTER;
    if (kind == WRT_RESULT_BOOL)
        *(BOOLEAN *)result = FALSE;
    else if (kind == WRT_RESULT_UINT32)
        *(UINT32 *)result = 0;
    else if (kind == WRT_RESULT_UINT64)
        *(UINT64 *)result = 0;
    else if (kind == WRT_RESULT_OBJECT || kind == WRT_RESULT_STRING)
        *(void **)result = nullptr;
    AcquireSRWLockShared(&a->Lock);
    HRESULT hr = live(a);
    if (SUCCEEDED(hr))
        hr = a->Status == AsyncStatus_Error       ? a->Error
             : a->Status == AsyncStatus_Completed ? S_OK
                                                  : E_ILLEGAL_METHOD_CALL;
    if (SUCCEEDED(hr)) {
        if (kind == WRT_RESULT_BOOL)
            *(BOOLEAN *)result = a->Value != 0;
        else if (kind == WRT_RESULT_UINT32)
            *(UINT32 *)result = (UINT32)a->Value;
        else if (kind == WRT_RESULT_UINT64)
            *(UINT64 *)result = a->Value;
        else if (kind == WRT_RESULT_STRING && a->String) {
            typedef HRESULT(WINAPI * DUPLICATE)(HSTRING, HSTRING *);
            DUPLICATE duplicate = (DUPLICATE)(void *)combase_proc("WindowsDuplicateString");
            hr = duplicate ? duplicate(a->String, (HSTRING *)result) : E_FAIL;
        } else if (kind == WRT_RESULT_OBJECT && a->Result) {
            a->Result->lpVtbl->AddRef(a->Result);
            *(void **)result = a->Result;
        }
    }
    ReleaseSRWLockShared(&a->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE action_put_completed(IAsyncAction *This, IAsyncCompletedHandler *handler)
{
    return put_completed(async_of(This), handler);
}

static HRESULT STDMETHODCALLTYPE action_get_completed(IAsyncAction *This, IAsyncCompletedHandler **handler)
{
    return get_completed(async_of(This), handler);
}

static HRESULT STDMETHODCALLTYPE action_get_results(IAsyncAction *This)
{
    return get_results(async_of(This), nullptr);
}

static HRESULT STDMETHODCALLTYPE op_put_completed(IAsyncOperation *This, IAsyncCompletedHandler *handler)
{
    return put_completed(async_of(This), handler);
}

static HRESULT STDMETHODCALLTYPE op_get_completed(IAsyncOperation *This, IAsyncCompletedHandler **handler)
{
    return get_completed(async_of(This), handler);
}

static HRESULT STDMETHODCALLTYPE op_get_results(IAsyncOperation *This, void *result)
{
    return get_results(async_of(This), result);
}

static HRESULT STDMETHODCALLTYPE progress_put_progress(IWrtAsyncProgress *This, IUnknown *handler)
{
    ASYNC *a = async_of(This);
    AcquireSRWLockExclusive(&a->Lock);
    HRESULT hr = live(a);
    /* PutOnProgress of AsyncBaseWithProgressFTM: once, through an agile reference. */
    if (SUCCEEDED(hr) && a->Type->ProgressIid) {
        IUnknown *reference = nullptr;
        if (InterlockedIncrement(&a->ProgressGiven) != 1)
            hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
        else if (handler)
            hr = agile_reference(a->Type->ProgressIid, handler, &reference);
        if (SUCCEEDED(hr))
            a->Progress = reference;
        ReleaseSRWLockExclusive(&a->Lock);
        return hr;
    }
    if (SUCCEEDED(hr)) {
        if (handler)
            handler->lpVtbl->AddRef(handler);
        if (a->Progress)
            a->Progress->lpVtbl->Release(a->Progress);
        a->Progress = handler;
    }
    ReleaseSRWLockExclusive(&a->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE progress_get_progress(IWrtAsyncProgress *This, IUnknown **handler)
{
    ASYNC *a = async_of(This);
    if (!handler)
        return E_POINTER;
    AcquireSRWLockShared(&a->Lock);
    HRESULT hr = live(a);
    *handler = SUCCEEDED(hr) ? resolve_handler(a->Progress, a->Type->ProgressIid) : nullptr;
    ReleaseSRWLockShared(&a->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE progress_put_completed(IWrtAsyncProgress *This, IAsyncCompletedHandler *handler)
{
    return put_completed(async_of(This), handler);
}

static HRESULT STDMETHODCALLTYPE progress_get_completed(IWrtAsyncProgress *This, IAsyncCompletedHandler **handler)
{
    return get_completed(async_of(This), handler);
}

static HRESULT STDMETHODCALLTYPE progress_get_results(IWrtAsyncProgress *This, void *result)
{
    return get_results(async_of(This), result);
}

static const IAsyncActionVtbl action_vtbl = {WRT_INSPECTABLE_ENTRIES(IAsyncAction), action_put_completed,
                                             action_get_completed, action_get_results};
static const IAsyncOperationVtbl op_vtbl = {WRT_INSPECTABLE_ENTRIES(IAsyncOperation), op_put_completed,
                                            op_get_completed, op_get_results};
static const IWrtAsyncProgressVtbl progress_vtbl = {WRT_INSPECTABLE_ENTRIES(IWrtAsyncProgress),
                                                    progress_put_progress,
                                                    progress_get_progress,
                                                    progress_put_completed,
                                                    progress_get_completed,
                                                    progress_get_results};

static void release_result(IUnknown *object, HSTRING string)
{
    if (object)
        object->lpVtbl->Release(object);
    delete_string(string);
}

static void async_destroy(WRT_OBJECT *object)
{
    ASYNC *a = (ASYNC *)object;
    if (a->Handler)
        a->Handler->lpVtbl->Release(a->Handler);
    if (a->Progress)
        a->Progress->lpVtbl->Release(a->Progress);
    release_result(a->Result, a->String);
    if (a->FreeContext)
        a->FreeContext(a->Context);
    HeapFree(GetProcessHeap(), 0, a);
}

static ASYNC *async_new(const WRT_ASYNC_TYPE *type)
{
    ASYNC *a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*a));
    if (!a)
        return nullptr;
    /* each object carries its class, which names the operation it is. */
    a->Class = (WRT_CLASS){type->Name, 2, {type->Iid, &IID_IAsyncInfo}, 0, async_destroy};
    const void *vtables[2] = {type->Progress                     ? (const void *)&progress_vtbl
                              : type->Result == WRT_RESULT_NONE ? (const void *)&action_vtbl
                                                                : (const void *)&op_vtbl,
                              &info_vtbl};
    WrtAgileInit(&a->Object, &a->Class, vtables);
    InitializeSRWLock(&a->Lock);
    a->Type = type;
    a->Id = (UINT32)InterlockedIncrement(&g_ids);
    a->Status = AsyncStatus_Started;
    return a;
}

static HRESULT completed(const WRT_ASYNC_TYPE *type, HRESULT error, UINT64 value, IUnknown *object, HSTRING string,
                         void **operation)
{
    *operation = nullptr;
    ASYNC *a = async_new(type);
    if (!a) {
        release_result(object, string);
        return E_OUTOFMEMORY;
    }
    a->Status = FAILED(error) ? AsyncStatus_Error : AsyncStatus_Completed;
    a->Error = error;
    a->Value = value;
    a->Result = object;
    a->String = string;
    *operation = WrtAgileIface(&a->Object);
    return S_OK;
}

HRESULT WrtAsyncCompleted(const WRT_ASYNC_TYPE *type, HRESULT error, UINT32 value, IUnknown *object,
                          void **operation)
{
    return completed(type, error, value, object, nullptr, operation);
}

HRESULT WrtAsyncCompleted64(const WRT_ASYNC_TYPE *type, HRESULT error, UINT64 value, void **operation)
{
    return completed(type, error, value, nullptr, nullptr, operation);
}

HRESULT WrtAsyncCompletedString(const WRT_ASYNC_TYPE *type, HRESULT error, HSTRING string, void **operation)
{
    return completed(type, error, 0, nullptr, string, operation);
}

/* ------------------------------------------------------------------ running operations */

static DWORD WINAPI run(void *parameter)
{
    ASYNC *a = parameter;
    a->Work(a, a->Context);
    WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&a->Object));
    return 0;
}

HRESULT WrtAsyncRun(const WRT_ASYNC_TYPE *type, WRT_ASYNC_WORK work, void *context, void (*free_context)(void *),
                    void (*cancel)(void *), void **operation)
{
    *operation = nullptr;
    ASYNC *a = async_new(type);
    if (!a) {
        if (free_context)
            free_context(context);
        return E_OUTOFMEMORY;
    }
    a->Work = work;
    a->Context = context;
    a->FreeContext = free_context;
    a->Cancel = cancel;
    /* the work holds a reference of its own until it is done. */
    WrtAgileAddRef((WRT_IFACE *)WrtAgileIface(&a->Object));
    if (!QueueUserWorkItem(run, a, WT_EXECUTELONGFUNCTION)) {
        DWORD error = GetLastError();
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&a->Object));
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&a->Object));
        return HRESULT_FROM_WIN32(error);
    }
    *operation = WrtAgileIface(&a->Object);
    return S_OK;
}

BOOL WrtAsyncCanceled(WRT_ASYNC *a)
{
    AcquireSRWLockShared(&a->Lock);
    BOOL canceled = a->CancelAsked;
    ReleaseSRWLockShared(&a->Lock);
    return canceled;
}

void WrtAsyncFinish(WRT_ASYNC *a, HRESULT error, UINT64 value, IUnknown *object, HSTRING string)
{
    AcquireSRWLockExclusive(&a->Lock);
    if (a->Status != AsyncStatus_Started) {
        ReleaseSRWLockExclusive(&a->Lock);
        release_result(object, string);
        return;
    }
    if (a->CancelAsked) {
        /* measured on windows 11: a canceled operation tells no error. */
        a->Status = AsyncStatus_Canceled;
        a->Error = S_OK;
        release_result(object, string);
    } else {
        a->Status = FAILED(error) ? AsyncStatus_Error : AsyncStatus_Completed;
        a->Error = error;
        a->Value = value;
        a->Result = object;
        a->String = string;
    }
    AsyncStatus status = a->Status;
    IAsyncCompletedHandler *handler = (IAsyncCompletedHandler *)resolve_handler((IUnknown *)a->Handler, a->Type->CompletedIid);
    ReleaseSRWLockExclusive(&a->Lock);
    if (handler) {
        handler->lpVtbl->Invoke(handler, WrtAgileIface(&a->Object), status);
        handler->lpVtbl->Release(handler);
    }
}

void WrtAsyncReport(WRT_ASYNC *a, WRT_ASYNC_REPORT report, const void *progress)
{
    AcquireSRWLockShared(&a->Lock);
    IUnknown *handler =
        a->Status == AsyncStatus_Started && !a->CancelAsked ? resolve_handler(a->Progress, a->Type->ProgressIid) : nullptr;
    ReleaseSRWLockShared(&a->Lock);
    if (handler) {
        report(handler, WrtAgileIface(&a->Object), progress);
        handler->lpVtbl->Release(handler);
    }
}
