/* progress reports, waits on operations of any kind, and buffers of WinTypes. */
#include "windows_web_http_private.h"
#include <rtl.h>

static void report_http(IUnknown *handler, IInspectable *sender, const void *progress)
{
    ((HRESULT(STDMETHODCALLTYPE *)(void *, IInspectable *, HTTP_PROGRESS))SLOT(handler, 3))(
        handler, sender, *(const HTTP_PROGRESS *)progress);
}

static void report_uint64(IUnknown *handler, IInspectable *sender, const void *progress)
{
    ((HRESULT(STDMETHODCALLTYPE *)(void *, IInspectable *, UINT64))SLOT(handler, 3))(handler, sender,
                                                                                     *(const UINT64 *)progress);
}

static void report_uint32(IUnknown *handler, IInspectable *sender, const void *progress)
{
    ((HRESULT(STDMETHODCALLTYPE *)(void *, IInspectable *, UINT32))SLOT(handler, 3))(handler, sender,
                                                                                     *(const UINT32 *)progress);
}

void HttpReportProgress(WRT_ASYNC *operation, const HTTP_PROGRESS *progress)
{
    if (operation)
        WrtAsyncReport(operation, report_http, progress);
}

void HttpReportUInt64(WRT_ASYNC *operation, UINT64 value)
{
    if (operation)
        WrtAsyncReport(operation, report_uint64, &value);
}

void HttpReportUInt32(WRT_ASYNC *operation, UINT32 value)
{
    if (operation)
        WrtAsyncReport(operation, report_uint32, &value);
}

/* ------------------------------------------------------------------ waits */

/* a completed handler of any operation: its Invoke takes the sender and the status for every type. */
typedef struct WAITER {
    const void *const *Vtbl;
    volatile LONG Refs;
    HANDLE Event;
} WAITER;

static HRESULT STDMETHODCALLTYPE waiter_query(WAITER *w, REFIID riid, void **out)
{
    InterlockedIncrement(&w->Refs);
    *out = w;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE waiter_add_ref(WAITER *w)
{
    return (ULONG)InterlockedIncrement(&w->Refs);
}

static ULONG STDMETHODCALLTYPE waiter_release(WAITER *w)
{
    LONG refs = InterlockedDecrement(&w->Refs);
    if (!refs) {
        CloseHandle(w->Event);
        HeapFree(GetProcessHeap(), 0, w);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE waiter_invoke(WAITER *w, IUnknown *sender, INT32 status)
{
    SetEvent(w->Event);
    return S_OK;
}

static const void *const g_waiter_vtbl[] = {waiter_query, waiter_add_ref, waiter_release, waiter_invoke};

typedef HRESULT(STDMETHODCALLTYPE *GET_INT)(void *, INT32 *);

/*
 * the completed handler of an action or an operation is two slots before its GetResults, after the progress
 * handler for those with progress. when another handler is there already, the status is asked until it changes.
 */
HRESULT HttpWait(IUnknown *operation, int results_slot, void *result)
{
    IUnknown *info;
    HRESULT hr = operation->lpVtbl->QueryInterface(operation, &IID_IAsyncInfo, (void **)&info);
    if (FAILED(hr))
        return hr;
    INT32 status = AsyncStatus_Started;
    hr = ((GET_INT)SLOT(info, 7))(info, &status);
    if (SUCCEEDED(hr) && status == AsyncStatus_Started) {
        WAITER *w = HeapAlloc(GetProcessHeap(), 0, sizeof(*w));
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (w && event) {
            w->Vtbl = g_waiter_vtbl;
            w->Refs = 1;
            w->Event = event;
            HRESULT given = ((HRESULT(STDMETHODCALLTYPE *)(void *, void *))SLOT(operation, results_slot - 2))(
                operation, w);
            if (SUCCEEDED(given))
                WaitForSingleObject(event, INFINITE);
            waiter_release(w);
        } else {
            HeapFree(GetProcessHeap(), 0, w);
            if (event)
                CloseHandle(event);
        }
        for (DWORD wait = 1; SUCCEEDED(hr = ((GET_INT)SLOT(info, 7))(info, &status)) &&
                             status == AsyncStatus_Started;
             wait = wait < 50 ? wait * 2 : 50)
            Sleep(wait);
    }
    if (SUCCEEDED(hr) && status == AsyncStatus_Error) {
        HRESULT error = E_FAIL;
        ((GET_INT)SLOT(info, 8))(info, (INT32 *)&error);
        hr = FAILED(error) ? error : E_FAIL;
    } else if (SUCCEEDED(hr) && status == AsyncStatus_Canceled) {
        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    info->lpVtbl->Release(info);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, void *))SLOT(operation, results_slot))(operation, result);
    return hr;
}

/* ------------------------------------------------------------------ buffers */

HRESULT HttpBufferBytes(IUnknown *buffer, BYTE **bytes, UINT32 *capacity, UINT32 *length)
{
    IUnknown *access;
    HRESULT hr = buffer->lpVtbl->QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&access);
    if (FAILED(hr))
        return hr;
    hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, BYTE **))SLOT(access, 3))(access, bytes);
    access->lpVtbl->Release(access);
    if (SUCCEEDED(hr) && capacity)
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32 *))SLOT(buffer, 6))(buffer, capacity);
    if (SUCCEEDED(hr) && length)
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32 *))SLOT(buffer, 7))(buffer, length);
    return hr;
}

HRESULT HttpNewBuffer(const BYTE *data, UINT64 size, IUnknown **out)
{
    static const WCHAR name[] = L"Windows.Storage.Streams.Buffer";
    *out = nullptr;
    if (size > 0xFFFFFFFFu)
        return E_OUTOFMEMORY;
    HSTRING_HEADER header;
    HSTRING class_id;
    void *factory = nullptr;
    HRESULT hr = WindowsCreateStringReference(name, RTL_NUMBER_OF(name) - 1, &header, &class_id);
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(class_id, &IID_IBufferFactory_, &factory);
    if (FAILED(hr))
        return hr;
    IUnknown *buffer = nullptr;
    hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32, IUnknown **))SLOT(factory, 6))(factory, (UINT32)size, &buffer);
    HttpRelease(factory);
    BYTE *bytes;
    if (SUCCEEDED(hr))
        hr = HttpBufferBytes(buffer, &bytes, nullptr, nullptr);
    if (SUCCEEDED(hr)) {
        if (size)
            memcpy(bytes, data, (SIZE_T)size);
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32))SLOT(buffer, 8))(buffer, (UINT32)size);
    }
    if (FAILED(hr)) {
        HttpRelease(buffer);
        return hr;
    }
    *out = buffer;
    return S_OK;
}
