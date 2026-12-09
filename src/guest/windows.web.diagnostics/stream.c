#include "windows_web_diagnostics_private.h"

static const WRT_ASYNC_TYPE g_read_op = {
    L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, UInt32>",
    &IID_IAsyncOperationWithProgressBuffer, WRT_RESULT_OBJECT, TRUE};

typedef struct PACKET {
    struct PACKET *Next;
    UINT32 Length, Offset;
    BOOL End;
    BYTE Data[];
} PACKET;

/* the body of a message as the capture provider gives it, packet by packet, to one read at a time. */
typedef struct STREAM {
    WRT_AGILE Object;
    SRWLOCK Lock;
    CONDITION_VARIABLE Ready;
    PACKET *First, *Last;
    BOOL Ended, Reading, Canceled, Closed;
} STREAM;

typedef struct READ {
    STREAM *Stream;
    IUnknown *Buffer;
    UINT32 Count;
    INT32 Options;
} READ;

static STREAM *stream_of(void *iface)
{
    return (STREAM *)((WRT_IFACE *)iface)->Owner;
}

static void free_read(void *context)
{
    READ *r = context;
    r->Buffer->lpVtbl->Release(r->Buffer);
    WrtAgileRelease(&r->Stream->Object.Base.Ifaces[0]);
    HeapFree(GetProcessHeap(), 0, r);
}

static void cancel_read(void *context)
{
    STREAM *s = ((READ *)context)->Stream;
    AcquireSRWLockExclusive(&s->Lock);
    s->Canceled = TRUE;
    ReleaseSRWLockExclusive(&s->Lock);
    WakeAllConditionVariable(&s->Ready);
}

static HRESULT buffer_bytes(IUnknown *buffer, BYTE **bytes, UINT32 *capacity)
{
    IUnknown *access;
    HRESULT hr = buffer->lpVtbl->QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&access);
    if (FAILED(hr))
        return hr;
    hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, BYTE **))SLOT(access, 3))(access, bytes);
    access->lpVtbl->Release(access);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32 *))SLOT(buffer, 6))(buffer, capacity);
    return hr;
}

/*
 * fills the buffer from the packets: a read waits for the count it asks for or the end of the body, one of
 * InputStreamOptions.Partial for the first bytes there are.
 */
static void run_read(WRT_ASYNC *operation, void *context)
{
    READ *r = context;
    STREAM *s = r->Stream;
    BYTE *bytes = nullptr;
    UINT32 capacity = 0, got = 0;
    HRESULT hr = buffer_bytes(r->Buffer, &bytes, &capacity);
    UINT32 count = r->Count < capacity ? r->Count : capacity;
    AcquireSRWLockExclusive(&s->Lock);
    while (SUCCEEDED(hr) && got < count && !s->Ended && !s->Canceled) {
        PACKET *p = s->First;
        if (!p) {
            if (got && (r->Options & InputStreamOptions_Partial))
                break;
            SleepConditionVariableSRW(&s->Ready, &s->Lock, INFINITE, 0);
            continue;
        }
        UINT32 left = p->Length - p->Offset, take = left < count - got ? left : count - got;
        memcpy(bytes + got, p->Data + p->Offset, take);
        got += take;
        p->Offset += take;
        if (p->Offset == p->Length) {
            if (p->End)
                s->Ended = TRUE;
            s->First = p->Next;
            if (!s->First)
                s->Last = nullptr;
            HeapFree(GetProcessHeap(), 0, p);
        }
    }
    s->Reading = FALSE;
    ReleaseSRWLockExclusive(&s->Lock);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32))SLOT(r->Buffer, 8))(r->Buffer, got);
    if (SUCCEEDED(hr))
        r->Buffer->lpVtbl->AddRef(r->Buffer);
    WrtAsyncFinish(operation, hr, 0, SUCCEEDED(hr) ? r->Buffer : nullptr, nullptr);
}

static HRESULT STDMETHODCALLTYPE stream_read(void *This, IUnknown *buffer, UINT32 count, INT32 options, void **out)
{
    if (!buffer) {
        RoOriginateErrorW(E_POINTER, 0, L"buffer");
        return E_POINTER;
    }
    if (!out)
        return E_POINTER;
    *out = nullptr;
    STREAM *s = stream_of(This);
    UINT32 capacity = 0;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32 *))SLOT(buffer, 6))(buffer, &capacity);
    if (FAILED(hr))
        return hr;
    if (count > capacity) {
        RoOriginateErrorW(E_INVALIDARG, 0, nullptr);
        return E_INVALIDARG;
    }
    AcquireSRWLockExclusive(&s->Lock);
    hr = s->Closed ? RO_E_CLOSED_ : s->Reading ? E_ILLEGAL_METHOD_CALL : S_OK;
    if (SUCCEEDED(hr)) {
        s->Reading = TRUE;
        s->Canceled = FALSE;
    }
    ReleaseSRWLockExclusive(&s->Lock);
    if (FAILED(hr)) {
        RoOriginateErrorW(hr, 0, nullptr);
        return hr;
    }
    READ *r = HeapAlloc(GetProcessHeap(), 0, sizeof(*r));
    if (!r)
        return E_OUTOFMEMORY;
    *r = (READ){s, buffer, count, options};
    WrtAgileAddRef(This);
    buffer->lpVtbl->AddRef(buffer);
    return WrtAsyncRun(&g_read_op, run_read, r, free_read, cancel_read, out);
}

static HRESULT STDMETHODCALLTYPE stream_close(void *This)
{
    STREAM *s = stream_of(This);
    AcquireSRWLockExclusive(&s->Lock);
    s->Closed = s->Canceled = TRUE;
    ReleaseSRWLockExclusive(&s->Lock);
    WakeAllConditionVariable(&s->Ready);
    return S_OK;
}

static const void *const g_stream_vtbl[] = {WRT_SLOTS_INSPECTABLE, stream_read};
static const void *const g_closable_vtbl[] = {WRT_SLOTS_INSPECTABLE, stream_close};

static void stream_destroy(WRT_OBJECT *object)
{
    STREAM *s = (STREAM *)object;
    while (s->First) {
        PACKET *p = s->First;
        s->First = p->Next;
        HeapFree(GetProcessHeap(), 0, p);
    }
    HeapFree(GetProcessHeap(), 0, s);
}

static const WRT_CLASS g_stream_class = {
    L"InputStreamAdapter", 3, {&IID_IInputStream, &IID_IClosable, &IID_IWeakReferenceSource}, 1 << 2, stream_destroy};

HRESULT DiagStreamNew(IInspectable **out, IWeakReference **weak)
{
    *out = nullptr;
    *weak = nullptr;
    STREAM *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s));
    if (!s)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_stream_vtbl, g_closable_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&s->Object, &g_stream_class, vtables);
    InitializeSRWLock(&s->Lock);
    InitializeConditionVariable(&s->Ready);
    IWeakReferenceSource *source = nullptr;
    HRESULT hr = WrtAgileQuery(&s->Object.Base.Ifaces[0], &IID_IWeakReferenceSource, (void **)&source);
    if (SUCCEEDED(hr)) {
        hr = source->lpVtbl->GetWeakReference(source, weak);
        source->lpVtbl->Release(source);
    }
    if (FAILED(hr)) {
        WrtAgileRelease(&s->Object.Base.Ifaces[0]);
        return hr;
    }
    *out = WrtAgileIface(&s->Object);
    return S_OK;
}

/* queues the packet to the stream when it is still there; FALSE when it ended or its read was canceled. */
BOOL DiagStreamForward(IWeakReference *weak, const BYTE *data, UINT32 length, BOOL end)
{
    if (!weak)
        return TRUE;
    IInspectable *object = nullptr;
    if (FAILED(weak->lpVtbl->Resolve(weak, &IID_IInputStream, &object)) || !object)
        return TRUE;
    STREAM *s = stream_of(object);
    BOOL taken = FALSE;
    PACKET *p = HeapAlloc(GetProcessHeap(), 0, sizeof(*p) + length);
    if (p) {
        p->Next = nullptr;
        p->Length = length;
        p->Offset = 0;
        p->End = end;
        if (length)
            memcpy(p->Data, data, length);
        AcquireSRWLockExclusive(&s->Lock);
        BOOL ended = s->Ended || s->Closed;
        for (PACKET *q = s->First; q && !ended; q = q->Next)
            ended = q->End;
        if (!ended && !(s->Reading && s->Canceled)) {
            if (s->Last)
                s->Last->Next = p;
            else
                s->First = p;
            s->Last = p;
            taken = TRUE;
        }
        ReleaseSRWLockExclusive(&s->Lock);
        if (taken)
            WakeAllConditionVariable(&s->Ready);
        else
            HeapFree(GetProcessHeap(), 0, p);
    }
    object->lpVtbl->Release(object);
    return taken;
}
