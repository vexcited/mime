/*
 * the contents of requests and responses. a response's is read from the request handle of its transfer as it is
 * asked for, or kept in memory once something wants all of it; input streams over it read on from where the content
 * is, or from their own place in the memory. the contents a program makes, of a string, a buffer, an input stream,
 * form fields or other contents in parts, give their bytes in memory. every operation runs on the thread pool, and
 * canceling one that reads a response closes its request.
 */
#include "windows_web_http_private.h"
#include <rtl.h>

typedef enum CONTENT_KIND {
    KIND_RESPONSE,
    KIND_STRING,
    KIND_BUFFER,
    KIND_STREAM,
    KIND_FORM,
    KIND_MULTIPART,
    KIND_FORM_DATA,
} CONTENT_KIND;

typedef struct PART {
    IUnknown *Content;
    WCHAR *Name, *FileName;
} PART;

struct CONTENT {
    WRT_AGILE Object;
    CONTENT_KIND Kind;
    CRITICAL_SECTION Lock;
    SRWLOCK TransferLock;
    TRANSFER *Transfer;
    IUnknown *Input;
    HEADERS *Headers;
    BYTE *Data;
    SIZE_T Size, Capacity;
    BOOL Buffered;
    HRESULT Error;
    PART *Parts;
    UINT32 PartCount, PartCapacity;
    WCHAR *Boundary;
};

static const WRT_ASYNC_TYPE g_uint64_op = {
    L"Windows.Foundation.IAsyncOperationWithProgress`2<UInt64, UInt64>", &IID_IAsyncOperationWithProgress_UInt64_UInt64,
    WRT_RESULT_UINT64, TRUE, &IID_Completed_U64_U64, &IID_Progress_U64_U64};
static const WRT_ASYNC_TYPE g_buffer_op = {
    L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, UInt64>",
    &IID_IAsyncOperationWithProgress_Buffer_UInt64, WRT_RESULT_OBJECT, TRUE, &IID_Completed_Buffer_U64, &IID_Progress_Buffer_U64};
static const WRT_ASYNC_TYPE g_stream_op = {
    L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IInputStream, UInt64>",
    &IID_IAsyncOperationWithProgress_InputStream_UInt64, WRT_RESULT_OBJECT, TRUE, &IID_Completed_Stream_U64, &IID_Progress_Stream_U64};
static const WRT_ASYNC_TYPE g_string_op = {L"Windows.Foundation.IAsyncOperationWithProgress`2<String, UInt64>",
                                           &IID_IAsyncOperationWithProgress_String_UInt64, WRT_RESULT_STRING, TRUE, &IID_Completed_String_U64, &IID_Progress_String_U64};
static const WRT_ASYNC_TYPE g_read_op = {
    L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, UInt32>",
    &IID_IAsyncOperationWithProgress_Buffer_UInt32, WRT_RESULT_OBJECT, TRUE, &IID_Completed_Buffer_U32, &IID_Progress_Buffer_U32};

static CONTENT *content_of(void *iface)
{
    return (CONTENT *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT last_error(void)
{
    DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

static WCHAR *copy_text(const WCHAR *text, SIZE_T length)
{
    WCHAR *out = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
    if (out) {
        if (length)
            memcpy(out, text, length * sizeof(WCHAR));
        out[length] = 0;
    }
    return out;
}

/* ------------------------------------------------------------------ transfers */

void HttpTransferAbort(TRANSFER *t)
{
    HINTERNET request = InterlockedExchangePointer((void *volatile *)&t->Request, nullptr);
    if (request)
        InternetCloseHandle(request);
}

void HttpTransferRelease(TRANSFER *t)
{
    if (!t || InterlockedDecrement(&t->Refs))
        return;
    HttpTransferAbort(t);
    if (t->Connection)
        InternetCloseHandle(t->Connection);
    HeapFree(GetProcessHeap(), 0, t);
}

static TRANSFER *transfer_of(CONTENT *c)
{
    AcquireSRWLockShared(&c->TransferLock);
    TRANSFER *t = c->Transfer;
    if (t)
        InterlockedIncrement(&t->Refs);
    ReleaseSRWLockShared(&c->TransferLock);
    return t;
}

static void drop_transfer(CONTENT *c)
{
    AcquireSRWLockExclusive(&c->TransferLock);
    TRANSFER *t = c->Transfer;
    c->Transfer = nullptr;
    ReleaseSRWLockExclusive(&c->TransferLock);
    HttpTransferRelease(t);
}

static void cancel_content(void *context)
{
    TRANSFER *t = transfer_of(context);
    if (t) {
        HttpTransferAbort(t);
        HttpTransferRelease(t);
    }
}

/* ------------------------------------------------------------------ reading */

/* up to size bytes from the handle, fewer only at the end, the transfer dropped there. under the lock. */
static HRESULT read_live(CONTENT *c, BYTE *to, DWORD size, DWORD *got, BOOL partial)
{
    *got = 0;
    TRANSFER *t = transfer_of(c);
    if (!t)
        return S_OK;
    HRESULT hr = S_OK;
    while (*got < size) {
        DWORD n = 0;
        HINTERNET request = t->Request;
        if (!request || !InternetReadFile(request, to + *got, size - *got, &n)) {
            hr = c->Error = request ? last_error() : HRESULT_FROM_WIN32(ERROR_INTERNET_OPERATION_CANCELLED);
            break;
        }
        if (!n) {
            drop_transfer(c);
            break;
        }
        *got += n;
        if (partial)
            break;
    }
    HttpTransferRelease(t);
    return hr;
}

static void append_bytes(CONTENT *c, const void *bytes, SIZE_T length);

/* a Windows.Storage.Streams.Buffer of that capacity, empty. */
static HRESULT empty_buffer(UINT32 capacity, IUnknown **out)
{
    static const WCHAR name[] = L"Windows.Storage.Streams.Buffer";
    *out = nullptr;
    HSTRING_HEADER header;
    HSTRING class_id;
    void *factory = nullptr;
    HRESULT hr = WindowsCreateStringReference(name, RTL_NUMBER_OF(name) - 1, &header, &class_id);
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(class_id, &IID_IBufferFactory_, &factory);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32, IUnknown **))SLOT(factory, 6))(factory, capacity, out);
    HttpRelease(factory);
    return hr;
}

/* the bytes of an input stream until its end, read 64 kib at a time. under the lock. */
static HRESULT read_input(CONTENT *c, WRT_ASYNC *operation)
{
    IUnknown *buffer;
    HRESULT hr = empty_buffer(0x10000, &buffer);
    UINT32 length = 1;
    while (SUCCEEDED(hr) && length && !(operation && WrtAsyncCanceled(operation))) {
        IUnknown *op = nullptr, *got = nullptr;
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown *, UINT32, INT32, IUnknown **))SLOT(c->Input, 6))(
            c->Input, buffer, 0x10000, 0, &op);
        if (SUCCEEDED(hr))
            hr = HttpWait(op, 10, &got);
        HttpRelease(op);
        BYTE *bytes = nullptr;
        length = 0;
        if (SUCCEEDED(hr) && got)
            hr = HttpBufferBytes(got, &bytes, nullptr, &length);
        if (SUCCEEDED(hr) && length) {
            append_bytes(c, bytes, length);
            hr = c->Error;
            HttpReportUInt64(operation, c->Size);
        }
        HttpRelease(got);
    }
    if (SUCCEEDED(hr))
        hr = c->Error;
    if (buffer)
        HttpRelease(buffer);
    return hr;
}

static void serialize_parts(CONTENT *c);

static void report_bytes(WRT_ASYNC *operation, const HTTP_PROGRESS *progress, UINT64 size)
{
    if (!progress) {
        HttpReportUInt64(operation, size);
        return;
    }
    HTTP_PROGRESS p = *progress;
    p.Stage = STAGE_RECEIVING_CONTENT;
    p.BytesReceived = size;
    HttpReportProgress(operation, &p);
}

HRESULT HttpContentBuffer(CONTENT *c, WRT_ASYNC *operation, const HTTP_PROGRESS *progress)
{
    EnterCriticalSection(&c->Lock);
    HRESULT hr = c->Error;
    if (SUCCEEDED(hr) && !c->Buffered && c->Kind == KIND_STREAM) {
        hr = read_input(c, operation);
        if (SUCCEEDED(hr))
            c->Buffered = TRUE;
    }
    if (SUCCEEDED(hr) && !c->Buffered && (c->Kind == KIND_MULTIPART || c->Kind == KIND_FORM_DATA)) {
        serialize_parts(c);
        hr = c->Error;
    }
    while (SUCCEEDED(hr) && !c->Buffered) {
        if (c->Capacity - c->Size < 0x10000) {
            SIZE_T capacity = c->Capacity ? c->Capacity * 2 : 0x20000;
            BYTE *grown = c->Data ? HeapReAlloc(GetProcessHeap(), 0, c->Data, capacity)
                                  : HeapAlloc(GetProcessHeap(), 0, capacity);
            if (!grown) {
                hr = E_OUTOFMEMORY;
                break;
            }
            c->Data = grown;
            c->Capacity = capacity;
        }
        DWORD got;
        hr = read_live(c, c->Data + c->Size, 0x10000, &got, FALSE);
        c->Size += got;
        if (got)
            report_bytes(operation, progress, c->Size);
        if (SUCCEEDED(hr) && !c->Transfer)
            c->Buffered = TRUE;
        if (SUCCEEDED(hr) && operation && WrtAsyncCanceled(operation))
            break;
    }
    LeaveCriticalSection(&c->Lock);
    return hr;
}

HRESULT HttpContentReadAll(CONTENT *c, BYTE **data, UINT64 *size)
{
    HRESULT hr = HttpContentBuffer(c, nullptr, nullptr);
    *data = c->Data;
    *size = SUCCEEDED(hr) ? c->Size : 0;
    return hr;
}

HRESULT HttpContentBufferObject(CONTENT *c, void **out)
{
    BYTE *data;
    UINT64 size;
    HRESULT hr = HttpContentReadAll(c, &data, &size);
    return SUCCEEDED(hr) ? HttpNewBuffer(data, size, (IUnknown **)out) : hr;
}

/* the text in the charset the content type names, utf-8 when it names none, a byte order mark first. */
HRESULT HttpContentString(CONTENT *c, HSTRING *out)
{
    *out = nullptr;
    BYTE *data;
    UINT64 size;
    HRESULT hr = HttpContentReadAll(c, &data, &size);
    if (FAILED(hr))
        return hr;
    if (size > 0x7FFFFFFF)
        return E_OUTOFMEMORY;
    UINT code_page = CP_UTF8;
    int utf16 = 0;
    WCHAR *type = HttpHeadersFind(c->Headers, L"Content-Type");
    if (type) {
        for (WCHAR *p = type; *p; p++)
            if (*p >= L'A' && *p <= L'Z')
                *p = (WCHAR)(*p + 32);
        WCHAR *charset = wcsstr(type, L"charset=");
        if (charset) {
            charset += 8;
            if (*charset == L'"')
                charset++;
            if (!wcsncmp(charset, L"utf-16be", 8))
                utf16 = 2;
            else if (!wcsncmp(charset, L"utf-16", 6) || !wcsncmp(charset, L"unicode", 7))
                utf16 = 1;
            else if (!wcsncmp(charset, L"iso-8859-1", 10) || !wcsncmp(charset, L"windows-1252", 12) ||
                     !wcsncmp(charset, L"us-ascii", 8))
                code_page = 1252;
        }
        HeapFree(GetProcessHeap(), 0, type);
    }
    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        data += 3;
        size -= 3;
        code_page = CP_UTF8;
        utf16 = 0;
    } else if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        data += 2;
        size -= 2;
        utf16 = 1;
    } else if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        data += 2;
        size -= 2;
        utf16 = 2;
    }
    if (utf16) {
        UINT64 count = size / 2;
        WCHAR *text = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(count ? count : 1) * sizeof(WCHAR));
        if (!text)
            return E_OUTOFMEMORY;
        for (UINT64 i = 0; i < count; i++)
            text[i] = utf16 == 1 ? (WCHAR)(data[2 * i] | data[2 * i + 1] << 8)
                                 : (WCHAR)(data[2 * i] << 8 | data[2 * i + 1]);
        hr = HttpString(text, (SIZE_T)count, out);
        HeapFree(GetProcessHeap(), 0, text);
        return hr;
    }
    int length = size ? MultiByteToWideChar(code_page, 0, (const char *)data, (int)size, nullptr, 0) : 0;
    WCHAR *text = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)length + 1) * sizeof(WCHAR));
    if (!text)
        return E_OUTOFMEMORY;
    if (length)
        MultiByteToWideChar(code_page, 0, (const char *)data, (int)size, text, length);
    hr = HttpString(text, (SIZE_T)length, out);
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

/* "name: value" lines of the IIterable<IKeyValuePair<String, String>> of any header collection. */
static WCHAR *headers_text_of(IUnknown *collection)
{
    HEADERS *ours = HttpHeadersOf(collection);
    if (ours)
        return HttpHeadersText(ours);
    IUnknown *iterable = nullptr, *it = nullptr;
    WCHAR *text = copy_text(L"", 0);
    SIZE_T length = 0;
    if (FAILED(collection->lpVtbl->QueryInterface(collection, &IID_IIterable_Pair_String_String, (void **)&iterable)))
        return text;
    ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))SLOT(iterable, 6))(iterable, &it);
    BOOLEAN has = FALSE;
    while (it && text && SUCCEEDED(((HRESULT(STDMETHODCALLTYPE *)(void *, BOOLEAN *))SLOT(it, 7))(it, &has)) && has) {
        IUnknown *pair = nullptr;
        HSTRING key = nullptr, value = nullptr;
        ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))SLOT(it, 6))(it, &pair);
        if (pair) {
            ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(pair, 6))(pair, &key);
            ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(pair, 7))(pair, &value);
            UINT32 k, v;
            const WCHAR *key_text = WindowsGetStringRawBuffer(key, &k);
            const WCHAR *value_text = WindowsGetStringRawBuffer(value, &v);
            WCHAR *grown = HeapReAlloc(GetProcessHeap(), 0, text, (length + k + v + 5) * sizeof(WCHAR));
            if (grown) {
                text = grown;
                memcpy(text + length, key_text, k * sizeof(WCHAR));
                length += k;
                text[length++] = L':';
                text[length++] = L' ';
                memcpy(text + length, value_text, v * sizeof(WCHAR));
                length += v;
                text[length++] = L'\r';
                text[length++] = L'\n';
                text[length] = 0;
            }
            WindowsDeleteString(key);
            WindowsDeleteString(value);
            HttpRelease(pair);
        }
        ((HRESULT(STDMETHODCALLTYPE *)(void *, BOOLEAN *))SLOT(it, 8))(it, &has);
    }
    HttpRelease(it);
    HttpRelease(iterable);
    return text;
}

HRESULT HttpContentBody(IUnknown *content, BYTE **data, UINT64 *size, BOOL *owned, WCHAR **headers)
{
    *data = nullptr;
    *size = 0;
    *owned = FALSE;
    *headers = nullptr;
    CONTENT *c = HttpContentOf(content);
    if (c) {
        HRESULT hr = HttpContentReadAll(c, data, size);
        if (SUCCEEDED(hr) && !(*headers = HttpHeadersText(c->Headers)))
            hr = E_OUTOFMEMORY;
        return hr;
    }
    IUnknown *op = nullptr, *buffer = nullptr, *collection = nullptr;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))SLOT(content, 8))(content, &op);
    if (SUCCEEDED(hr))
        hr = HttpWait(op, 10, &buffer);
    HttpRelease(op);
    BYTE *bytes = nullptr;
    UINT32 length = 0;
    if (SUCCEEDED(hr) && buffer)
        hr = HttpBufferBytes(buffer, &bytes, nullptr, &length);
    if (SUCCEEDED(hr) && length) {
        if (!(*data = HeapAlloc(GetProcessHeap(), 0, length)))
            hr = E_OUTOFMEMORY;
        else {
            memcpy(*data, bytes, length);
            *size = length;
            *owned = TRUE;
        }
    }
    HttpRelease(buffer);
    if (SUCCEEDED(hr) &&
        SUCCEEDED(((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))SLOT(content, 6))(content, &collection)) &&
        collection) {
        *headers = headers_text_of(collection);
        HttpRelease(collection);
    }
    if (SUCCEEDED(hr) && !*headers && !(*headers = copy_text(L"", 0)))
        hr = E_OUTOFMEMORY;
    if (FAILED(hr) && *owned) {
        HeapFree(GetProcessHeap(), 0, *data);
        *data = nullptr;
        *owned = FALSE;
    }
    return hr;
}

/* ------------------------------------------------------------------ multipart bodies */

static void append_bytes(CONTENT *c, const void *bytes, SIZE_T length)
{
    if (FAILED(c->Error) || !length)
        return;
    if (c->Capacity - c->Size < length) {
        SIZE_T capacity = c->Capacity ? c->Capacity : 0x1000;
        while (capacity - c->Size < length)
            capacity *= 2;
        BYTE *grown = c->Data ? HeapReAlloc(GetProcessHeap(), 0, c->Data, capacity)
                              : HeapAlloc(GetProcessHeap(), 0, capacity);
        if (!grown) {
            c->Error = E_OUTOFMEMORY;
            return;
        }
        c->Data = grown;
        c->Capacity = capacity;
    }
    memcpy(c->Data + c->Size, bytes, length);
    c->Size += length;
}

static void append_text(CONTENT *c, const WCHAR *text)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    char *bytes = n > 0 ? HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n) : nullptr;
    if (n > 0 && !bytes) {
        c->Error = E_OUTOFMEMORY;
        return;
    }
    if (bytes) {
        WideCharToMultiByte(CP_UTF8, 0, text, -1, bytes, n, nullptr, nullptr);
        append_bytes(c, bytes, (SIZE_T)n - 1);
        HeapFree(GetProcessHeap(), 0, bytes);
    }
}

/*
 * each part after "--boundary": a form field's disposition, the part's headers, a blank line, its bytes and a line
 * end; "--boundary--" closes them. under the lock.
 */
static void serialize_parts(CONTENT *c)
{
    c->Size = 0;
    for (UINT32 i = 0; i < c->PartCount && SUCCEEDED(c->Error); i++) {
        PART *part = &c->Parts[i];
        BYTE *data;
        UINT64 size;
        BOOL owned;
        WCHAR *headers;
        HRESULT hr = HttpContentBody(part->Content, &data, &size, &owned, &headers);
        if (FAILED(hr)) {
            c->Error = hr;
            break;
        }
        append_text(c, L"--");
        append_text(c, c->Boundary);
        append_text(c, L"\r\n");
        if (c->Kind == KIND_FORM_DATA && part->Name) {
            append_text(c, L"Content-Disposition: form-data; name=\"");
            append_text(c, part->Name);
            append_text(c, L"\"");
            if (part->FileName) {
                append_text(c, L"; filename=\"");
                append_text(c, part->FileName);
                append_text(c, L"\"");
            }
            append_text(c, L"\r\n");
        }
        append_text(c, headers);
        append_text(c, L"\r\n");
        append_bytes(c, data, (SIZE_T)size);
        append_text(c, L"\r\n");
        HeapFree(GetProcessHeap(), 0, headers);
        if (owned)
            HeapFree(GetProcessHeap(), 0, data);
    }
    append_text(c, L"--");
    append_text(c, c->Boundary);
    append_text(c, L"--\r\n");
    if (SUCCEEDED(c->Error))
        c->Buffered = TRUE;
}

/* ------------------------------------------------------------------ input streams */

typedef struct STREAM {
    WRT_AGILE Object;
    CONTENT *Content;
    UINT64 Position;
    BOOL Closed;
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
    HttpRelease(WrtAgileIface(&r->Stream->Object));
    HttpRelease(r->Buffer);
    HeapFree(GetProcessHeap(), 0, r);
}

static void cancel_read(void *context)
{
    cancel_content(((READ *)context)->Stream->Content);
}

/*
 * InputStreamOptions.Partial answers with what one read of the handle gives, the others wait for the count or the
 * end. the buffer handed in is the one filled and given back.
 */
static void run_read(WRT_ASYNC *operation, void *context)
{
    READ *r = context;
    STREAM *s = r->Stream;
    CONTENT *c = s->Content;
    BYTE *bytes;
    UINT32 capacity, count = r->Count;
    HRESULT hr = HttpBufferBytes(r->Buffer, &bytes, &capacity, nullptr);
    if (SUCCEEDED(hr) && count > capacity)
        count = capacity;
    DWORD got = 0;
    if (SUCCEEDED(hr)) {
        if (c->Kind != KIND_RESPONSE)
            hr = HttpContentBuffer(c, nullptr, nullptr);
        EnterCriticalSection(&c->Lock);
        if (FAILED(hr)) {
        } else if (c->Buffered) {
            UINT64 left = s->Position < c->Size ? c->Size - s->Position : 0;
            got = (DWORD)(left < count ? left : count);
            if (got)
                memcpy(bytes, c->Data + s->Position, got);
        } else {
            hr = read_live(c, bytes, count, &got, (r->Options & 1) != 0);
        }
        LeaveCriticalSection(&c->Lock);
    }
    s->Position += got;
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32))SLOT(r->Buffer, 8))(r->Buffer, got);
    if (SUCCEEDED(hr)) {
        HttpReportUInt32(operation, got);
        HttpAddRef(r->Buffer);
    }
    WrtAsyncFinish(operation, hr, 0, SUCCEEDED(hr) ? r->Buffer : nullptr, nullptr);
}

static HRESULT STDMETHODCALLTYPE stream_read(void *This, IUnknown *buffer, UINT32 count, INT32 options, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (!buffer)
        return E_INVALIDARG;
    STREAM *s = stream_of(This);
    if (s->Closed)
        return RO_E_CLOSED_;
    READ *r = HeapAlloc(GetProcessHeap(), 0, sizeof(*r));
    if (!r)
        return E_OUTOFMEMORY;
    *r = (READ){s, buffer, count, options};
    HttpAddRef(WrtAgileIface(&s->Object));
    HttpAddRef(buffer);
    return WrtAsyncRun(&g_read_op, run_read, r, free_read, cancel_read, out);
}

static HRESULT STDMETHODCALLTYPE stream_close(void *This)
{
    stream_of(This)->Closed = TRUE;
    return S_OK;
}

static const void *const g_stream_vtbl[] = {WRT_SLOTS_INSPECTABLE, stream_read};
static const void *const g_stream_closable_vtbl[] = {WRT_SLOTS_INSPECTABLE, stream_close};

static void stream_destroy(WRT_OBJECT *object)
{
    STREAM *s = (STREAM *)object;
    HttpRelease(HttpContentIface(s->Content));
    HeapFree(GetProcessHeap(), 0, s);
}

static const WRT_CLASS g_stream_class = {L"Windows.Storage.Streams.IInputStream", 2,
                                         {&IID_IInputStream, &IID_IClosable}, 0, stream_destroy};

HRESULT HttpContentInputStream(CONTENT *c, void **out)
{
    *out = nullptr;
    STREAM *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s));
    if (!s)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_stream_vtbl, g_stream_closable_vtbl};
    WrtAgileInit(&s->Object, &g_stream_class, vtables);
    s->Content = c;
    HttpAddRef(HttpContentIface(c));
    *out = WrtAgileIface(&s->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ IHttpContent */

typedef enum OP_KIND { OP_BUFFER_ALL, OP_READ_BUFFER, OP_READ_STREAM, OP_READ_STRING, OP_WRITE } OP_KIND;

typedef struct CONTENT_OP {
    CONTENT *Content;
    OP_KIND Kind;
    IUnknown *Target;
} CONTENT_OP;

static void free_op(void *context)
{
    CONTENT_OP *op = context;
    HttpRelease(HttpContentIface(op->Content));
    HttpRelease(op->Target);
    HeapFree(GetProcessHeap(), 0, op);
}

static void cancel_op(void *context)
{
    cancel_content(((CONTENT_OP *)context)->Content);
}

/* the bytes written to an IOutputStream in one buffer, then flushed. */
static HRESULT write_to(IUnknown *output, const BYTE *data, UINT64 size)
{
    IUnknown *buffer = nullptr, *op = nullptr;
    HRESULT hr = HttpNewBuffer(data, size, &buffer);
    UINT32 written = 0;
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown *, IUnknown **))SLOT(output, 6))(output, buffer, &op);
    if (SUCCEEDED(hr))
        hr = HttpWait(op, 10, &written);
    HttpRelease(op);
    HttpRelease(buffer);
    op = nullptr;
    BOOLEAN flushed = FALSE;
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))SLOT(output, 7))(output, &op);
    if (SUCCEEDED(hr))
        hr = HttpWait(op, 8, &flushed);
    HttpRelease(op);
    return hr;
}

static void run_op(WRT_ASYNC *operation, void *context)
{
    CONTENT_OP *op = context;
    CONTENT *c = op->Content;
    IUnknown *object = nullptr;
    HSTRING text = nullptr;
    HRESULT hr = op->Kind == OP_READ_STREAM ? S_OK : HttpContentBuffer(c, operation, nullptr);
    if (SUCCEEDED(hr)) {
        switch (op->Kind) {
        case OP_READ_BUFFER:
            hr = HttpContentBufferObject(c, (void **)&object);
            break;
        case OP_READ_STREAM:
            hr = HttpContentInputStream(c, (void **)&object);
            break;
        case OP_READ_STRING:
            hr = HttpContentString(c, &text);
            break;
        case OP_WRITE:
            hr = write_to(op->Target, c->Data, c->Size);
            break;
        case OP_BUFFER_ALL:
            break;
        }
    }
    WrtAsyncFinish(operation, hr, SUCCEEDED(hr) ? c->Size : 0, object, text);
}

static HRESULT start_op(void *This, OP_KIND kind, IUnknown *target, const WRT_ASYNC_TYPE *type, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    CONTENT_OP *op = HeapAlloc(GetProcessHeap(), 0, sizeof(*op));
    if (!op)
        return E_OUTOFMEMORY;
    *op = (CONTENT_OP){content_of(This), kind, target};
    HttpAddRef(This);
    HttpAddRef(target);
    return WrtAsyncRun(type, run_op, op, free_op, cancel_op, out);
}

static HRESULT STDMETHODCALLTYPE content_get_headers(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = HttpHeadersIface(content_of(This)->Headers);
    HttpAddRef(*out);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE content_buffer_all(void *This, void **out)
{
    return start_op(This, OP_BUFFER_ALL, nullptr, &g_uint64_op, out);
}

static HRESULT STDMETHODCALLTYPE content_read_buffer(void *This, void **out)
{
    return start_op(This, OP_READ_BUFFER, nullptr, &g_buffer_op, out);
}

static HRESULT STDMETHODCALLTYPE content_read_stream(void *This, void **out)
{
    return start_op(This, OP_READ_STREAM, nullptr, &g_stream_op, out);
}

static HRESULT STDMETHODCALLTYPE content_read_string(void *This, void **out)
{
    return start_op(This, OP_READ_STRING, nullptr, &g_string_op, out);
}

static HRESULT STDMETHODCALLTYPE content_write(void *This, IUnknown *output, void **out)
{
    if (!output)
        return E_INVALIDARG;
    return start_op(This, OP_WRITE, output, &g_uint64_op, out);
}

static BOOL parse_length(const WCHAR *text, UINT64 *out)
{
    UINT64 value = 0;
    if (!text || !*text)
        return FALSE;
    for (const WCHAR *p = text; *p; p++) {
        if (*p < L'0' || *p > L'9')
            return FALSE;
        value = value * 10 + (UINT64)(*p - L'0');
    }
    *out = value;
    return TRUE;
}

/*
 * what is in memory, else what the headers say, else what a random access stream has left. the parts of a
 * multipart content are put together for it when they are all ours, which reads none of them from a network.
 */
static HRESULT STDMETHODCALLTYPE content_try_length(void *This, UINT64 *length, BOOLEAN *succeeded)
{
    if (!length || !succeeded)
        return E_POINTER;
    CONTENT *c = content_of(This);
    *length = 0;
    *succeeded = FALSE;
    if (c->Kind == KIND_MULTIPART || c->Kind == KIND_FORM_DATA) {
        BOOL all_ours = TRUE;
        for (UINT32 i = 0; i < c->PartCount && all_ours; i++) {
            CONTENT *part = HttpContentOf(c->Parts[i].Content);
            all_ours = part && part->Kind != KIND_RESPONSE && part->Kind != KIND_STREAM;
        }
        if (all_ours && SUCCEEDED(HttpContentBuffer(c, nullptr, nullptr))) {
            *length = c->Size;
            *succeeded = TRUE;
        }
        return S_OK;
    }
    EnterCriticalSection(&c->Lock);
    if (c->Buffered) {
        *length = c->Size;
        *succeeded = TRUE;
    }
    LeaveCriticalSection(&c->Lock);
    if (*succeeded)
        return S_OK;
    WCHAR *text = HttpHeadersFind(c->Headers, L"Content-Length");
    *succeeded = parse_length(text, length);
    HeapFree(GetProcessHeap(), 0, text);
    if (!*succeeded && c->Input) {
        static const IID random_access = {0x905A0FE1, 0xBC53, 0x11DF, {0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA}};
        IUnknown *stream;
        if (SUCCEEDED(c->Input->lpVtbl->QueryInterface(c->Input, &random_access, (void **)&stream))) {
            UINT64 size = 0, position = 0;
            if (SUCCEEDED(((HRESULT(STDMETHODCALLTYPE *)(void *, UINT64 *))SLOT(stream, 6))(stream, &size)) &&
                SUCCEEDED(((HRESULT(STDMETHODCALLTYPE *)(void *, UINT64 *))SLOT(stream, 10))(stream, &position))) {
                *length = size > position ? size - position : 0;
                *succeeded = TRUE;
            }
            stream->lpVtbl->Release(stream);
        }
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE content_close(void *This)
{
    drop_transfer(content_of(This));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE content_to_string(void *This, HSTRING *out)
{
    return HttpContentString(content_of(This), out);
}

static const void *const g_content_vtbl[] = {WRT_SLOTS_INSPECTABLE, content_get_headers, content_buffer_all,
                                             content_read_buffer,   content_read_stream, content_read_string,
                                             content_try_length,    content_write};
static const void *const g_content_closable_vtbl[] = {WRT_SLOTS_INSPECTABLE, content_close};
static const void *const g_content_string_vtbl[] = {WRT_SLOTS_INSPECTABLE, content_to_string};

/* ------------------------------------------------------------------ parts */

static HRESULT add_part(CONTENT *c, IUnknown *content, HSTRING name, HSTRING file_name)
{
    if (!content)
        return E_INVALIDARG;
    IUnknown *http;
    HRESULT hr = content->lpVtbl->QueryInterface(content, &IID_IHttpContent, (void **)&http);
    if (FAILED(hr))
        return hr;
    UINT32 n = 0, f = 0;
    const WCHAR *name_text = name ? WindowsGetStringRawBuffer(name, &n) : nullptr;
    const WCHAR *file_text = file_name ? WindowsGetStringRawBuffer(file_name, &f) : nullptr;
    EnterCriticalSection(&c->Lock);
    if (c->PartCount == c->PartCapacity) {
        UINT32 capacity = c->PartCapacity ? c->PartCapacity * 2 : 4;
        PART *grown = c->Parts ? HeapReAlloc(GetProcessHeap(), 0, c->Parts, capacity * sizeof(PART))
                               : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(PART));
        if (grown) {
            c->Parts = grown;
            c->PartCapacity = capacity;
        } else {
            hr = E_OUTOFMEMORY;
        }
    }
    if (SUCCEEDED(hr)) {
        PART *part = &c->Parts[c->PartCount++];
        part->Content = http;
        part->Name = name ? copy_text(name_text, n) : nullptr;
        part->FileName = file_name ? copy_text(file_text, f) : nullptr;
        c->Buffered = FALSE;
        http = nullptr;
    }
    LeaveCriticalSection(&c->Lock);
    HttpRelease(http);
    return hr;
}

static HRESULT STDMETHODCALLTYPE multipart_add(void *This, IUnknown *content)
{
    return add_part(content_of(This), content, nullptr, nullptr);
}

static HRESULT STDMETHODCALLTYPE form_data_add(void *This, IUnknown *content)
{
    return add_part(content_of(This), content, nullptr, nullptr);
}

static HRESULT STDMETHODCALLTYPE form_data_add_name(void *This, IUnknown *content, HSTRING name)
{
    if (!WindowsGetStringLen(name))
        return E_INVALIDARG;
    return add_part(content_of(This), content, name, nullptr);
}

static HRESULT STDMETHODCALLTYPE form_data_add_file(void *This, IUnknown *content, HSTRING name, HSTRING file_name)
{
    if (!WindowsGetStringLen(name) || !WindowsGetStringLen(file_name))
        return E_INVALIDARG;
    return add_part(content_of(This), content, name, file_name);
}

static const void *const g_multipart_vtbl[] = {WRT_SLOTS_INSPECTABLE, multipart_add};
static const void *const g_form_data_vtbl[] = {WRT_SLOTS_INSPECTABLE, form_data_add, form_data_add_name,
                                               form_data_add_file};

/* the iterator of the parts, a copy of them taken when it starts. */
typedef struct ITERATOR {
    WRT_AGILE Object;
    IUnknown **Items;
    UINT32 Count, Index;
} ITERATOR;

static ITERATOR *iterator_of(void *iface)
{
    return (ITERATOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE iterator_current(void *This, IUnknown **out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    *out = it->Index < it->Count ? it->Items[it->Index] : nullptr;
    HttpAddRef(*out);
    return *out ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE iterator_has(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = iterator_of(This)->Index < iterator_of(This)->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    if (it->Index < it->Count)
        it->Index++;
    *out = it->Index < it->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_many(void *This, UINT32 capacity, IUnknown **items, UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    UINT32 n = 0;
    while (n < capacity && it->Index < it->Count) {
        items[n] = it->Items[it->Index++];
        HttpAddRef(items[n++]);
    }
    *actual = n;
    return S_OK;
}

static const void *const g_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterator_current, iterator_has, iterator_next,
                                              iterator_many};

static void iterator_destroy(WRT_OBJECT *object)
{
    ITERATOR *it = (ITERATOR *)object;
    for (UINT32 i = 0; i < it->Count; i++)
        HttpRelease(it->Items[i]);
    HeapFree(GetProcessHeap(), 0, it->Items);
    HeapFree(GetProcessHeap(), 0, it);
}

static const WRT_CLASS g_iterator_class = {
    L"Windows.Foundation.Collections.IIterator`1<Windows.Web.Http.IHttpContent>", 1, {&IID_IIterator_IHttpContent}, 0,
    iterator_destroy};

static HRESULT STDMETHODCALLTYPE parts_first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    CONTENT *c = content_of(This);
    ITERATOR *it = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*it));
    if (!it)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_iterator_vtbl};
    WrtAgileInit(&it->Object, &g_iterator_class, vtables);
    EnterCriticalSection(&c->Lock);
    it->Items = HeapAlloc(GetProcessHeap(), 0, (c->PartCount ? c->PartCount : 1) * sizeof(IUnknown *));
    for (UINT32 i = 0; it->Items && i < c->PartCount; i++) {
        it->Items[i] = c->Parts[i].Content;
        HttpAddRef(it->Items[it->Count++]);
    }
    LeaveCriticalSection(&c->Lock);
    if (!it->Items) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&it->Object));
        return E_OUTOFMEMORY;
    }
    *out = WrtAgileIface(&it->Object);
    return S_OK;
}

static const void *const g_parts_vtbl[] = {WRT_SLOTS_INSPECTABLE, parts_first};

/* ------------------------------------------------------------------ classes */

static void content_destroy(WRT_OBJECT *object)
{
    CONTENT *c = (CONTENT *)object;
    HttpTransferRelease(c->Transfer);
    HttpRelease(c->Input);
    if (c->Headers)
        HttpRelease(HttpHeadersIface(c->Headers));
    for (UINT32 i = 0; i < c->PartCount; i++) {
        HttpRelease(c->Parts[i].Content);
        HeapFree(GetProcessHeap(), 0, c->Parts[i].Name);
        HeapFree(GetProcessHeap(), 0, c->Parts[i].FileName);
    }
    HeapFree(GetProcessHeap(), 0, c->Parts);
    HeapFree(GetProcessHeap(), 0, c->Boundary);
    DeleteCriticalSection(&c->Lock);
    HeapFree(GetProcessHeap(), 0, c->Data);
    HeapFree(GetProcessHeap(), 0, c);
}

/*
 * the interfaces in the order GetIids of genuine gives them, IHttpContent twice as WRL lists it: once for the class
 * and once for the base it implements. a multipart content starts with its own interface.
 */
#define CONTENT_IIDS &IID_IHttpContent, &IID_IWeakReferenceSource, &IID_IHttpContent, &IID_IWrtStringable, &IID_IClosable
#define MULTIPART_IIDS(own)                                                                                          \
    own, &IID_IWeakReferenceSource, &IID_IHttpContent, &IID_IIterable_IHttpContent, &IID_IHttpContent,              \
        &IID_IWrtStringable, &IID_IClosable
static const WRT_CLASS g_classes[] = {
    [KIND_RESPONSE] = {L"Windows.Web.Http.HttpStreamContent", 5, {CONTENT_IIDS}, 0, content_destroy},
    [KIND_STRING] = {L"Windows.Web.Http.HttpStringContent", 5, {CONTENT_IIDS}, 0, content_destroy},
    [KIND_BUFFER] = {L"Windows.Web.Http.HttpBufferContent", 5, {CONTENT_IIDS}, 0, content_destroy},
    [KIND_STREAM] = {L"Windows.Web.Http.HttpStreamContent", 5, {CONTENT_IIDS}, 0, content_destroy},
    [KIND_FORM] = {L"Windows.Web.Http.HttpFormUrlEncodedContent", 5, {CONTENT_IIDS}, 0, content_destroy},
    [KIND_MULTIPART] = {L"Windows.Web.Http.HttpMultipartContent", 7, {MULTIPART_IIDS(&IID_IHttpMultipartContent)}, 0,
                        content_destroy},
    [KIND_FORM_DATA] = {L"Windows.Web.Http.HttpMultipartFormDataContent", 7,
                        {MULTIPART_IIDS(&IID_IHttpMultipartFormDataContent)}, 0, content_destroy},
};

static HRESULT content_new(CONTENT_KIND kind, CONTENT **out)
{
    *out = nullptr;
    CONTENT *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c)
        return E_OUTOFMEMORY;
    const void *multipart = kind == KIND_FORM_DATA ? g_form_data_vtbl : g_multipart_vtbl;
    const void *plain[] = {g_content_vtbl, &WrtWeakSourceVtbl, g_content_vtbl, g_content_string_vtbl,
                           g_content_closable_vtbl};
    const void *parts[] = {multipart,     &WrtWeakSourceVtbl,    g_content_vtbl,         g_parts_vtbl,
                           g_content_vtbl, g_content_string_vtbl, g_content_closable_vtbl};
    const void *const *vtables = kind == KIND_MULTIPART || kind == KIND_FORM_DATA ? parts : plain;
    WrtAgileInit(&c->Object, &g_classes[kind], vtables);
    InitializeCriticalSection(&c->Lock);
    InitializeSRWLock(&c->TransferLock);
    c->Kind = kind;
    c->Buffered = kind != KIND_RESPONSE && kind != KIND_STREAM;
    HRESULT hr = HttpHeadersNew(HEADERS_CONTENT, &c->Headers);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&c->Object));
        return hr;
    }
    *out = c;
    return S_OK;
}

HRESULT HttpContentNew(TRANSFER *transfer, CONTENT **out)
{
    HRESULT hr = content_new(KIND_RESPONSE, out);
    if (FAILED(hr)) {
        HttpTransferRelease(transfer);
        return hr;
    }
    (*out)->Transfer = transfer;
    (*out)->Buffered = !transfer;
    return S_OK;
}

/* IHttpContent of a content, which a multipart content has after its own interface. */
IInspectable *HttpContentIface(CONTENT *c)
{
    if (c->Kind == KIND_MULTIPART || c->Kind == KIND_FORM_DATA)
        return (IInspectable *)&c->Object.Base.Ifaces[2];
    return WrtAgileIface(&c->Object);
}

CONTENT *HttpContentOf(void *iface)
{
    return iface && ((WRT_IFACE *)iface)->Vtbl == g_content_vtbl ? content_of(iface) : nullptr;
}

HEADERS *HttpContentHeaders(CONTENT *c)
{
    return c->Headers;
}

/* the bytes in memory and their length among the headers. */
static HRESULT set_bytes(CONTENT *c, const void *data, SIZE_T size)
{
    if (size && !(c->Data = HeapAlloc(GetProcessHeap(), 0, size)))
        return E_OUTOFMEMORY;
    if (size)
        memcpy(c->Data, data, size);
    c->Size = c->Capacity = size;
    WCHAR text[24];
    _snwprintf(text, RTL_NUMBER_OF(text), L"%I64u", (UINT64)size);
    return HttpHeadersAppend(c->Headers, L"Content-Length", 14, text, wcslen(text));
}

static void factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static HRESULT factory_new(const WRT_CLASS *class, const void *const *vtables, IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    WrtAgileInit(f, class, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE no_activation(void *This, IInspectable **out)
{
    if (out)
        *out = nullptr;
    return E_NOTIMPL;
}

static HRESULT finish_new(CONTENT *c, HRESULT hr, void **out)
{
    if (FAILED(hr)) {
        HttpRelease(HttpContentIface(c));
        return hr;
    }
    *out = WrtAgileIface(&c->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ HttpStringContent */

/* UnicodeEncoding: Utf8, Utf16LE, Utf16BE. */
static HRESULT string_content(HSTRING text, INT32 encoding, HSTRING media_type, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (encoding < 0 || encoding > 2)
        return E_INVALIDARG;
    CONTENT *c;
    HRESULT hr = content_new(KIND_STRING, &c);
    if (FAILED(hr))
        return hr;
    UINT32 n;
    const WCHAR *chars = WindowsGetStringRawBuffer(text, &n);
    void *bytes = nullptr;
    SIZE_T size = 0;
    if (encoding == 0) {
        int length = n ? WideCharToMultiByte(CP_UTF8, 0, chars, (int)n, nullptr, 0, nullptr, nullptr) : 0;
        bytes = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)length + 1);
        if (bytes && length)
            WideCharToMultiByte(CP_UTF8, 0, chars, (int)n, bytes, length, nullptr, nullptr);
        size = (SIZE_T)length;
    } else {
        bytes = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n * 2 + 1);
        for (UINT32 i = 0; bytes && i < n; i++) {
            ((BYTE *)bytes)[2 * i + (encoding == 1 ? 0 : 1)] = (BYTE)chars[i];
            ((BYTE *)bytes)[2 * i + (encoding == 1 ? 1 : 0)] = (BYTE)(chars[i] >> 8);
        }
        size = (SIZE_T)n * 2;
    }
    if (!bytes)
        hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr))
        hr = set_bytes(c, bytes, size);
    HeapFree(GetProcessHeap(), 0, bytes);
    if (SUCCEEDED(hr)) {
        static const WCHAR *const charsets[] = {L"UTF-8", L"UTF-16LE", L"UTF-16BE"};
        UINT32 m = 0;
        const WCHAR *media = media_type ? WindowsGetStringRawBuffer(media_type, &m) : nullptr;
        WCHAR type[160];
        _snwprintf(type, RTL_NUMBER_OF(type), L"%.*s; charset=%s", (int)(m && m < 100 ? m : 10),
                   m && m < 100 ? media : L"text/plain", charsets[encoding]);
        hr = HttpHeadersAppend(c->Headers, L"Content-Type", 12, type, wcslen(type));
    }
    return finish_new(c, hr, out);
}

static HRESULT STDMETHODCALLTYPE string_from(void *This, HSTRING text, void **out)
{
    return string_content(text, 0, nullptr, out);
}

static HRESULT STDMETHODCALLTYPE string_from_encoding(void *This, HSTRING text, INT32 encoding, void **out)
{
    return string_content(text, encoding, nullptr, out);
}

static HRESULT STDMETHODCALLTYPE string_from_media(void *This, HSTRING text, INT32 encoding, HSTRING media, void **out)
{
    return string_content(text, encoding, media, out);
}

static const void *const g_no_activation_vtbl[] = {WRT_SLOTS_INSPECTABLE, no_activation};
static const void *const g_string_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, string_from, string_from_encoding,
                                                    string_from_media};
static const WRT_CLASS g_string_factory = {nullptr, 2, {&IID_IActivationFactory, &IID_IHttpStringContentFactory}, 0,
                                           factory_destroy};

HRESULT HttpStringContentFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_no_activation_vtbl, g_string_factory_vtbl};
    return factory_new(&g_string_factory, vtables, out);
}

/* ------------------------------------------------------------------ HttpBufferContent */

static HRESULT buffer_content(IUnknown *buffer, UINT32 offset, UINT32 count, BOOL whole, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (!buffer)
        return E_INVALIDARG;
    BYTE *bytes;
    UINT32 length;
    HRESULT hr = HttpBufferBytes(buffer, &bytes, nullptr, &length);
    if (FAILED(hr))
        return hr;
    if (whole) {
        offset = 0;
        count = length;
    } else if (offset > length || count > length - offset) {
        return E_BOUNDS_;
    }
    CONTENT *c;
    hr = content_new(KIND_BUFFER, &c);
    if (FAILED(hr))
        return hr;
    return finish_new(c, set_bytes(c, bytes + offset, count), out);
}

static HRESULT STDMETHODCALLTYPE buffer_from(void *This, IUnknown *buffer, void **out)
{
    return buffer_content(buffer, 0, 0, TRUE, out);
}

static HRESULT STDMETHODCALLTYPE buffer_from_range(void *This, IUnknown *buffer, UINT32 offset, UINT32 count,
                                                   void **out)
{
    return buffer_content(buffer, offset, count, FALSE, out);
}

static const void *const g_buffer_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, buffer_from, buffer_from_range};
static const WRT_CLASS g_buffer_factory = {nullptr, 2, {&IID_IActivationFactory, &IID_IHttpBufferContentFactory}, 0,
                                           factory_destroy};

HRESULT HttpBufferContentFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_no_activation_vtbl, g_buffer_factory_vtbl};
    return factory_new(&g_buffer_factory, vtables, out);
}

/* ------------------------------------------------------------------ HttpStreamContent */

static HRESULT STDMETHODCALLTYPE stream_from(void *This, IUnknown *input, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (!input)
        return E_INVALIDARG;
    IUnknown *stream;
    HRESULT hr = input->lpVtbl->QueryInterface(input, &IID_IInputStream, (void **)&stream);
    if (FAILED(hr))
        return hr;
    CONTENT *c;
    hr = content_new(KIND_STREAM, &c);
    if (FAILED(hr)) {
        HttpRelease(stream);
        return hr;
    }
    c->Input = stream;
    *out = HttpContentIface(c);
    return S_OK;
}

static const void *const g_stream_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, stream_from};
static const WRT_CLASS g_stream_factory = {nullptr, 2, {&IID_IActivationFactory, &IID_IHttpStreamContentFactory}, 0,
                                           factory_destroy};

HRESULT HttpStreamContentFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_no_activation_vtbl, g_stream_factory_vtbl};
    return factory_new(&g_stream_factory, vtables, out);
}

/* ------------------------------------------------------------------ HttpFormUrlEncodedContent */

/* utf-8 with unreserved characters as they are, spaces as "+" and the rest as escapes of upper case hex. */
static void form_escape(CONTENT *c, const WCHAR *text, UINT32 length)
{
    static const char hex[] = "0123456789ABCDEF";
    int n = length ? WideCharToMultiByte(CP_UTF8, 0, text, (int)length, nullptr, 0, nullptr, nullptr) : 0;
    BYTE *bytes = n ? HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n) : nullptr;
    if (n && !bytes) {
        c->Error = E_OUTOFMEMORY;
        return;
    }
    if (n)
        WideCharToMultiByte(CP_UTF8, 0, text, (int)length, (char *)bytes, n, nullptr, nullptr);
    for (int i = 0; i < n; i++) {
        BYTE b = bytes[i];
        if ((b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') || b == '-' || b == '_' ||
            b == '.' || b == '~') {
            append_bytes(c, &b, 1);
        } else if (b == ' ') {
            append_bytes(c, "+", 1);
        } else {
            char escape[3] = {'%', hex[b >> 4], hex[b & 15]};
            append_bytes(c, escape, 3);
        }
    }
    HeapFree(GetProcessHeap(), 0, bytes);
}

static HRESULT STDMETHODCALLTYPE form_create(void *This, IUnknown *pairs, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (!pairs)
        return E_INVALIDARG;
    /* RuntimeClassInitialize of genuine takes the argument as the IIterable it is declared as, without asking for it. */
    IUnknown *iterable = pairs, *it = nullptr;
    iterable->lpVtbl->AddRef(iterable);
    HRESULT hr;
    CONTENT *c = nullptr;
    hr = content_new(KIND_FORM, &c);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))SLOT(iterable, 6))(iterable, &it);
    BOOLEAN has = FALSE;
    BOOL first = TRUE;
    while (SUCCEEDED(hr) && it &&
           SUCCEEDED(hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, BOOLEAN *))SLOT(it, 7))(it, &has)) && has) {
        IUnknown *pair = nullptr;
        HSTRING key = nullptr, value = nullptr;
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))SLOT(it, 6))(it, &pair);
        if (SUCCEEDED(hr))
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(pair, 6))(pair, &key);
        if (SUCCEEDED(hr))
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(pair, 7))(pair, &value);
        if (SUCCEEDED(hr)) {
            UINT32 k, v;
            const WCHAR *key_text = WindowsGetStringRawBuffer(key, &k);
            const WCHAR *value_text = WindowsGetStringRawBuffer(value, &v);
            if (!first)
                append_bytes(c, "&", 1);
            form_escape(c, key_text, k);
            append_bytes(c, "=", 1);
            form_escape(c, value_text, v);
            first = FALSE;
            hr = c->Error;
        }
        WindowsDeleteString(key);
        WindowsDeleteString(value);
        HttpRelease(pair);
        if (SUCCEEDED(hr))
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, BOOLEAN *))SLOT(it, 8))(it, &has);
    }
    HttpRelease(it);
    HttpRelease(iterable);
    if (FAILED(hr)) {
        if (c)
            HttpRelease(HttpContentIface(c));
        return hr;
    }
    WCHAR text[24];
    _snwprintf(text, RTL_NUMBER_OF(text), L"%I64u", (UINT64)c->Size);
    hr = HttpHeadersAppend(c->Headers, L"Content-Length", 14, text, wcslen(text));
    if (SUCCEEDED(hr))
        hr = HttpHeadersAppend(c->Headers, L"Content-Type", 12, L"application/x-www-form-urlencoded", 33);
    return finish_new(c, hr, out);
}

static const void *const g_form_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, form_create};
static const WRT_CLASS g_form_factory = {
    nullptr, 2, {&IID_IActivationFactory, &IID_IHttpFormUrlEncodedContentFactory}, 0, factory_destroy};

HRESULT HttpFormContentFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_no_activation_vtbl, g_form_factory_vtbl};
    return factory_new(&g_form_factory, vtables, out);
}

/* ------------------------------------------------------------------ HttpMultipartContent and form data */

/* a boundary of a fresh guid when none is given, at most 70 characters of RFC 2046 when one is. */
static HRESULT multipart_new(CONTENT_KIND kind, const WCHAR *subtype, UINT32 subtype_length, HSTRING boundary,
                             void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    UINT32 b = 0;
    const WCHAR *boundary_text = boundary ? WindowsGetStringRawBuffer(boundary, &b) : nullptr;
    if (boundary && (!b || b > 70 || boundary_text[b - 1] == L' '))
        return E_INVALIDARG;
    if (!subtype_length || subtype_length > 64)
        return E_INVALIDARG;
    CONTENT *c;
    HRESULT hr = content_new(kind, &c);
    if (FAILED(hr))
        return hr;
    c->Buffered = FALSE;
    if (boundary) {
        c->Boundary = copy_text(boundary_text, b);
    } else {
        GUID guid;
        CoCreateGuid(&guid);
        WCHAR text[40];
        _snwprintf(text, RTL_NUMBER_OF(text), L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", guid.Data1,
                   guid.Data2, guid.Data3, guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4],
                   guid.Data4[5], guid.Data4[6], guid.Data4[7]);
        c->Boundary = copy_text(text, wcslen(text));
    }
    if (!c->Boundary)
        hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) {
        WCHAR type[200];
        _snwprintf(type, RTL_NUMBER_OF(type), L"multipart/%.*s; boundary=\"%s\"", (int)subtype_length, subtype,
                   c->Boundary);
        hr = HttpHeadersAppend(c->Headers, L"Content-Type", 12, type, wcslen(type));
    }
    return finish_new(c, hr, out);
}

static HRESULT STDMETHODCALLTYPE multipart_activate(void *This, IInspectable **out)
{
    return multipart_new(KIND_MULTIPART, L"mixed", 5, nullptr, (void **)out);
}

static HRESULT STDMETHODCALLTYPE multipart_with_subtype(void *This, HSTRING subtype, void **out)
{
    UINT32 n;
    const WCHAR *text = WindowsGetStringRawBuffer(subtype, &n);
    return multipart_new(KIND_MULTIPART, text, n, nullptr, out);
}

static HRESULT STDMETHODCALLTYPE multipart_with_boundary(void *This, HSTRING subtype, HSTRING boundary, void **out)
{
    UINT32 n;
    const WCHAR *text = WindowsGetStringRawBuffer(subtype, &n);
    if (!boundary)
        return E_INVALIDARG;
    return multipart_new(KIND_MULTIPART, text, n, boundary, out);
}

static const void *const g_multipart_activate_vtbl[] = {WRT_SLOTS_INSPECTABLE, multipart_activate};
static const void *const g_multipart_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, multipart_with_subtype,
                                                       multipart_with_boundary};
static const WRT_CLASS g_multipart_factory = {
    nullptr, 2, {&IID_IActivationFactory, &IID_IHttpMultipartContentFactory}, 0, factory_destroy};

HRESULT HttpMultipartContentFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_multipart_activate_vtbl, g_multipart_factory_vtbl};
    return factory_new(&g_multipart_factory, vtables, out);
}

static HRESULT STDMETHODCALLTYPE form_data_activate(void *This, IInspectable **out)
{
    return multipart_new(KIND_FORM_DATA, L"form-data", 9, nullptr, (void **)out);
}

static HRESULT STDMETHODCALLTYPE form_data_with_boundary(void *This, HSTRING boundary, void **out)
{
    if (!boundary)
        return E_INVALIDARG;
    return multipart_new(KIND_FORM_DATA, L"form-data", 9, boundary, out);
}

static const void *const g_form_data_activate_vtbl[] = {WRT_SLOTS_INSPECTABLE, form_data_activate};
static const void *const g_form_data_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, form_data_with_boundary};
static const WRT_CLASS g_form_data_factory = {
    nullptr, 2, {&IID_IActivationFactory, &IID_IHttpMultipartFormDataContentFactory}, 0, factory_destroy};

HRESULT HttpFormDataContentFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_form_data_activate_vtbl, g_form_data_factory_vtbl};
    return factory_new(&g_form_data_factory, vtables, out);
}
