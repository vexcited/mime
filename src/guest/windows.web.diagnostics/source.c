#include "windows_web_diagnostics_private.h"

/* EVENT_RECORD, as the consumer is handed it. */
typedef struct RECORD {
    USHORT Size, HeaderType, Flags, EventProperty;
    ULONG ThreadId, ProcessId;
    INT64 TimeStamp;
    GUID ProviderId;
    USHORT Id;
    UCHAR Version, Channel, Level, Opcode;
    USHORT Task;
    ULONGLONG Keyword;
    ULONG64 ProcessorTime;
    GUID ActivityId;
    ULONG BufferContext;
    USHORT ExtendedDataCount, UserDataLength;
    PVOID ExtendedData, UserData, UserContext;
} RECORD;

typedef struct PROPERTY_DATA_DESCRIPTOR_ {
    ULONGLONG PropertyName;
    ULONG ArrayIndex, Reserved;
} PROPERTY_DATA_DESCRIPTOR_;

DECLSPEC_IMPORT ULONG WINAPI TdhGetProperty(PVOID event, ULONG context_count, PVOID contexts, ULONG count,
                                            PROPERTY_DATA_DESCRIPTOR_ *data, ULONG size, PBYTE buffer);
DECLSPEC_IMPORT ULONG WINAPI TdhGetPropertySize(PVOID event, ULONG context_count, PVOID contexts, ULONG count,
                                                PROPERTY_DATA_DESCRIPTOR_ *data, ULONG *size);

static const GUID g_wininet = {0x43D1A55C, 0x76D6, 0x4F7E, {0x99, 0x5C, 0x64, 0xC7, 0x11, 0xE5, 0xCA, 0xFE}};
static const GUID g_capture = {0xA70FF94F, 0x570B, 0x4979, {0xBA, 0x5C, 0xE5, 0x9C, 0x9F, 0xEA, 0xB6, 0x1B}};
static const GUID g_urlmon = {0x245F975D, 0x909D, 0x49ED, {0xB8, 0xF9, 0x9A, 0x75, 0x69, 0x1D, 0x6B, 0x6B}};
static const GUID g_mshtml = {0x9E3B3947, 0xCA5D, 0x4614, {0x91, 0xA2, 0x7B, 0x62, 0x4E, 0x0E, 0x72, 0x44}};

/* the WinINet events the source follows, by id. */
enum {
    EV_HANDLE_CREATED = 104,
    EV_HANDLE_CLOSED = 105,
    EV_SERVER_DETAILS = 108,
    EV_API_CALL = 200,
    EV_REQUEST_SENT = 201,
    EV_RESPONSE_RECEIVED = 203,
    EV_RESPONSE_BODY_RECEIVED = 209,
    EV_REQUEST_HEADERS = 210,
    EV_RESPONSE_HEADERS = 211,
    EV_TCP_ESTABLISHED = 301,
    EV_TCP_CLOSED = 303,
    EV_HTTPS_STARTED = 701,
    EV_HTTPS_COMPLETED = 702,
    EV_CACHE_LOOKUP = 1015,
    EV_PRENET_CACHE_HIT = 1017,
    EV_CACHE_MISS = 1019,
    EV_POSTNET_CACHE_HIT = 1023,
    EV_RESOLVE_START = 1029,
    EV_RESOLVE_STOP = 1030,
    EV_SEND_MAIN = 1031,
    EV_READ_DATA = 1037,
    EV_POST_RECEIVE = 1041,
    EV_CONNECT_START = 1045,
    EV_CONNECT_STOP = 1046,
    EV_REDIRECT = 1049,
    EV_SOCKET_START = 1059,
    EV_SOCKET_STOP = 1060,
    EV_READ_STREAM = 1064,
};

static const USHORT g_known[] = {EV_API_CALL,       EV_HANDLE_CREATED,    EV_SERVER_DETAILS,  EV_REQUEST_SENT,
                                 EV_HANDLE_CLOSED,  EV_READ_DATA,         EV_READ_STREAM,     EV_REQUEST_HEADERS,
                                 EV_RESPONSE_HEADERS, EV_REDIRECT,        EV_CONNECT_START,   EV_CONNECT_STOP,
                                 EV_RESOLVE_START,  EV_RESOLVE_STOP,      EV_SOCKET_START,    EV_SOCKET_STOP,
                                 EV_SEND_MAIN,      EV_POST_RECEIVE,      EV_RESPONSE_RECEIVED, EV_RESPONSE_BODY_RECEIVED,
                                 EV_PRENET_CACHE_HIT, EV_POSTNET_CACHE_HIT, EV_CACHE_MISS,    EV_CACHE_LOOKUP,
                                 EV_HTTPS_STARTED,  EV_HTTPS_COMPLETED,   EV_TCP_ESTABLISHED, EV_TCP_CLOSED};

#define CAPTURE_REQUEST_BODY 2002
#define CAPTURE_RESPONSE_BODY 2004
#define CAPTURE_FLAG_FIRST 1
#define CAPTURE_FLAG_LAST 2

/* a value of a map of the source, kept in a list. */
typedef struct PAIR {
    struct PAIR *Next;
    UINT64 Key;
    GUID Guid;
    void *Value;
    INT64 Number;
    WCHAR *Url;
    UINT64 Line, Column;
    INT32 Initiator;
} PAIR;

struct DIAG_SOURCE {
    DIAG_RAISE Raise;
    void *Context;
    INT64 Cursor;
    DIAG_DOWNLOAD *Downloads;
    /* where the events of no download go, which raise nothing. */
    DIAG_DOWNLOAD *Nowhere;
    PAIR *ByHandle, *BySocket, *Contexts, *Bindings, *Initiators;
};

/* ------------------------------------------------------------------ fields */

static BOOL field(const RECORD *r, const WCHAR *name, void *buffer, ULONG size)
{
    PROPERTY_DATA_DESCRIPTOR_ d = {(ULONGLONG)(ULONG_PTR)name, 0xFFFFFFFFu, 0};
    memset(buffer, 0, size);
    return !TdhGetProperty((PVOID)r, 0, nullptr, 1, &d, size, buffer);
}

static BOOL field_u32(const RECORD *r, const WCHAR *name, UINT32 *value)
{
    return field(r, name, value, sizeof(*value));
}

static BOOL field_u64(const RECORD *r, const WCHAR *name, UINT64 *value)
{
    return field(r, name, value, sizeof(*value));
}

/* a string the event carries in the code page of the system, as a wide one. */
static BOOL field_text(const RECORD *r, const WCHAR *name, WCHAR *out)
{
    char ansi[4096];
    if (!field(r, name, ansi, sizeof(ansi)))
        return FALSE;
    ansi[sizeof(ansi) - 1] = 0;
    if (!MultiByteToWideChar(CP_ACP, 0, ansi, -1, out, 4096))
        out[0] = 0;
    return TRUE;
}

/* ------------------------------------------------------------------ maps */

static PAIR *pair_find(PAIR *list, UINT64 key)
{
    for (PAIR *p = list; p; p = p->Next)
        if (p->Key == key)
            return p;
    return nullptr;
}

static PAIR *pair_find_guid(PAIR *list, const GUID *guid)
{
    for (PAIR *p = list; p; p = p->Next)
        if (!memcmp(&p->Guid, guid, sizeof(GUID)))
            return p;
    return nullptr;
}

static PAIR *pair_add(PAIR **list, UINT64 key)
{
    PAIR *p = pair_find(*list, key);
    if (p)
        return p;
    p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*p));
    if (p) {
        p->Key = key;
        p->Next = *list;
        *list = p;
    }
    return p;
}

static void pair_remove(PAIR **list, PAIR *p)
{
    for (PAIR **at = list; *at; at = &(*at)->Next) {
        if (*at == p) {
            *at = p->Next;
            HeapFree(GetProcessHeap(), 0, p->Url);
            HeapFree(GetProcessHeap(), 0, p);
            return;
        }
    }
}

static void pairs_free(PAIR **list)
{
    while (*list)
        pair_remove(list, *list);
}

/* ------------------------------------------------------------------ downloads */

static void access_free(DIAG_ACCESS *a)
{
    HeapFree(GetProcessHeap(), 0, a->Address);
    HeapFree(GetProcessHeap(), 0, a->Version);
    HeapFree(GetProcessHeap(), 0, a->Reason);
    HeapFree(GetProcessHeap(), 0, a->RequestHeaders);
    HeapFree(GetProcessHeap(), 0, a->ResponseHeaders);
    HeapFree(GetProcessHeap(), 0, a);
}

static DIAG_ACCESS *access_push(DIAG_DOWNLOAD *d)
{
    DIAG_ACCESS *a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*a));
    if (!a)
        return nullptr;
    if (d->Current)
        d->Current->Next = a;
    else
        d->Accesses = a;
    d->Current = a;
    return a;
}

static void download_free(DIAG_DOWNLOAD *d)
{
    while (d->Accesses) {
        DIAG_ACCESS *a = d->Accesses;
        d->Accesses = a->Next;
        access_free(a);
    }
    WCHAR **strings[] = {&d->Uri, &d->Requested, &d->Service, &d->Server, &d->Object, &d->Verb, &d->Source};
    for (SIZE_T i = 0; i < ARRAYSIZE(strings); i++)
        HeapFree(GetProcessHeap(), 0, *strings[i]);
    if (d->RequestStream)
        d->RequestStream->lpVtbl->Release(d->RequestStream);
    if (d->ResponseStream)
        d->ResponseStream->lpVtbl->Release(d->ResponseStream);
    HeapFree(GetProcessHeap(), 0, d);
}

static void drop_stream(IWeakReference **stream)
{
    if (*stream)
        (*stream)->lpVtbl->Release(*stream);
    *stream = nullptr;
}

/* a download nothing names any more is forgotten. */
static void release_if_unused(DIAG_SOURCE *s, DIAG_DOWNLOAD *d)
{
    if (d == s->Nowhere || d->Mapped || d->Sockets)
        return;
    for (DIAG_DOWNLOAD **at = &s->Downloads; *at; at = &(*at)->Next) {
        if (*at == d) {
            *at = d->Next;
            download_free(d);
            return;
        }
    }
}

static DIAG_DOWNLOAD *find_download(DIAG_SOURCE *s, const GUID *activity, DIAG_ACCESS **access)
{
    *access = nullptr;
    for (DIAG_DOWNLOAD *d = s->Downloads; d; d = d->Next) {
        if (d->Mapped && !memcmp(&d->Activity, activity, sizeof(GUID))) {
            *access = d->Current;
            return d;
        }
    }
    return nullptr;
}

static DIAG_DOWNLOAD *download_new(DIAG_SOURCE *s, const RECORD *r, UINT64 handle)
{
    DIAG_DOWNLOAD *d = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*d));
    if (!d)
        return nullptr;
    if (!access_push(d)) {
        HeapFree(GetProcessHeap(), 0, d);
        return nullptr;
    }
    d->Start = r->TimeStamp;
    d->Activity = r->ActivityId;
    d->Handle = handle;
    d->Pid = r->ProcessId;
    d->Tid = r->ThreadId;
    d->Current->Stamp[STAMP_CREATED] = r->TimeStamp;
    d->Mapped = TRUE;
    d->Next = s->Downloads;
    s->Downloads = d;
    if (handle) {
        PAIR *p = pair_add(&s->ByHandle, handle);
        if (p)
            p->Value = d;
    }
    return d;
}

/* the download leaves the maps of activities and handles, for good. */
static void remove_download(DIAG_SOURCE *s, const GUID *activity, UINT64 handle)
{
    DIAG_ACCESS *a;
    DIAG_DOWNLOAD *d = find_download(s, activity, &a);
    PAIR *p = handle ? pair_find(s->ByHandle, handle) : nullptr;
    if (p)
        d = p->Value;
    if (!d)
        return;
    p = d->Handle ? pair_find(s->ByHandle, d->Handle) : nullptr;
    if (p && p->Value == d)
        pair_remove(&s->ByHandle, p);
    d->Mapped = FALSE;
    release_if_unused(s, d);
}

/* ------------------------------------------------------------------ the times and the status of the accesses */

/* the span [first, second] kept within outer, an empty one taking its start when fill is asked. */
static void fix_span(INT64 *span, const INT64 *outer, BOOL fill)
{
    if (!span[0] && !span[1]) {
        if (fill)
            span[0] = span[1] = outer[0];
        return;
    }
    if (span[0] < outer[0])
        span[0] = outer[0];
    if (!span[1] || span[1] > outer[1])
        span[1] = outer[1];
    if (span[1] < span[0])
        span[1] = span[0];
}

static void parse_status_line(DIAG_ACCESS *a)
{
    const WCHAR *text = a->ResponseHeaders;
    const WCHAR *end = text ? wcschr(text, L'\n') : nullptr;
    if (!end || end == text)
        return;
    const WCHAR *stop = end - 1;
    const WCHAR *space = text;
    while (space < stop && *space != L' ')
        space++;
    if (space >= stop)
        return;
    WCHAR version[64] = {0};
    SIZE_T n = (SIZE_T)(space - text) < 63 ? (SIZE_T)(space - text) : 63;
    memcpy(version, text, n * sizeof(WCHAR));
    DiagSet(&a->Version, version);
    const WCHAR *code = space + 1, *second = code;
    while (second < stop && *second != L' ')
        second++;
    if (second >= stop)
        return;
    a->Status = DiagNumber(code, 10);
    SIZE_T length = (SIZE_T)(stop - second - 1);
    WCHAR *reason = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
    if (reason) {
        memcpy(reason, second + 1, length * sizeof(WCHAR));
        reason[length] = 0;
        HeapFree(GetProcessHeap(), 0, a->Reason);
        a->Reason = reason;
    }
}

/* SetupDownloadData: the uri of the download, the status lines of its accesses and their times kept in order. */
static void setup(DIAG_SOURCE *s, DIAG_DOWNLOAD *d)
{
    if (d == s->Nowhere)
        return;
    if (!d->Requested || !*d->Requested) {
        WCHAR port[16] = L"";
        if (d->Port && d->Port != 80) {
            WCHAR digits[12];
            int n = 0;
            for (UINT32 v = d->Port; v; v /= 10)
                digits[n++] = (WCHAR)(L'0' + v % 10);
            port[0] = L':';
            for (int i = 0; i < n; i++)
                port[1 + i] = digits[n - 1 - i];
            port[1 + n] = 0;
        }
        SIZE_T size = 8 + (d->Service ? wcslen(d->Service) : 0) + (d->Server ? wcslen(d->Server) : 0) + wcslen(port) +
                      (d->Object ? wcslen(d->Object) : 0);
        WCHAR *uri = HeapAlloc(GetProcessHeap(), 0, size * sizeof(WCHAR));
        if (uri) {
            uri[0] = 0;
            if (d->Service && *d->Service) {
                lstrcatW(uri, d->Service);
                lstrcatW(uri, L"://");
            }
            if (d->Server)
                lstrcatW(uri, d->Server);
            lstrcatW(uri, port);
            if (d->Object)
                lstrcatW(uri, d->Object);
            DiagSet(&d->Uri, uri);
            DiagSet(&d->Requested, uri);
            HeapFree(GetProcessHeap(), 0, uri);
        }
    }
    d->Last = s->Cursor;
    INT64 outer[2] = {d->Start, d->Last};
    for (DIAG_ACCESS *a = d->Accesses; a; a = a->Next) {
        INT64 *t = a->Stamp;
        parse_status_line(a);
        if (t[STAMP_CACHE_HIT] && !a->LastRead)
            t[STAMP_LAST] = t[STAMP_CACHE_HIT];
        fix_span(&t[STAMP_CREATED], outer, TRUE);
        if (a->LastRead && !t[STAMP_RESPONSE_DONE])
            t[STAMP_RESPONSE_DONE] = a->LastRead;
        if (!t[STAMP_RESPONSE_RECEIVED] && t[STAMP_REQUEST_DONE])
            t[STAMP_RESPONSE_RECEIVED] = t[STAMP_REQUEST_DONE];
        if (t[STAMP_RESOLVE_STOP] && t[STAMP_SOCKET_START] < t[STAMP_RESOLVE_STOP])
            t[STAMP_SOCKET_START] = t[STAMP_RESOLVE_STOP];
        if (t[STAMP_SSL_START] && (!t[STAMP_SOCKET_STOP] || t[STAMP_SOCKET_STOP] > t[STAMP_SSL_START]))
            t[STAMP_SOCKET_STOP] = t[STAMP_SSL_START];
        /* an access that looked in no cache checked it when it began, as the times windows gives say. */
        fix_span(&t[STAMP_CACHE_LOOKUP], &t[STAMP_CREATED], TRUE);
        fix_span(&t[STAMP_CONNECT_START], &t[STAMP_CREATED], FALSE);
        fix_span(&t[STAMP_SOCKET_START], &t[STAMP_CONNECT_START], FALSE);
        fix_span(&t[STAMP_REQUEST_SENT], &t[STAMP_CREATED], TRUE);
        fix_span(&t[STAMP_RESPONSE_RECEIVED], &t[STAMP_CREATED], TRUE);
    }
}

/* ------------------------------------------------------------------ raising */

static void raise(DIAG_SOURCE *s, int kind, DIAG_DOWNLOAD *d)
{
    if (d != s->Nowhere)
        s->Raise(s->Context, kind, d);
}

static void end_stream(IWeakReference **stream)
{
    DiagStreamForward(*stream, nullptr, 0, TRUE);
    drop_stream(stream);
}

static void raise_outstanding(DIAG_SOURCE *s, DIAG_DOWNLOAD *d, DIAG_ACCESS *a)
{
    if (a->ReceivedPending || a->CompletedPending)
        setup(s, d);
    if (a->ReceivedPending) {
        raise(s, DIAG_RECEIVED, d);
        a->ReceivedPending = FALSE;
    }
    if (a->BodyPending) {
        end_stream(&d->ResponseStream);
        a->BodyPending = FALSE;
    }
    if (a->CompletedPending) {
        raise(s, DIAG_COMPLETED, d);
        a->CompletedPending = FALSE;
    }
}

/* a redirect goes on as a new access of the download, a GET of the address the redirect named. */
static DIAG_ACCESS *push_redirect(DIAG_SOURCE *s, DIAG_DOWNLOAD *d, DIAG_ACCESS *a)
{
    DiagSet(&d->Verb, L"GET");
    DiagSet(&d->Requested, a->Address);
    DIAG_ACCESS *next = access_push(d);
    if (!next)
        return a;
    next->Stamp[STAMP_CREATED] = s->Cursor;
    next->Redirected = TRUE;
    return next;
}

static BOOL has_header(const WCHAR *headers, const WCHAR *name)
{
    SIZE_T n = wcslen(name);
    for (const WCHAR *line = headers ? wcschr(headers, L'\n') : nullptr; line; line = wcschr(line + 1, L'\n'))
        if (!wcsncmp(line + 1, name, n) && line[1 + n] == L':')
            return TRUE;
    return FALSE;
}

/* the source of the request, when the browser told which script or element started it. */
static void find_initiator(DIAG_SOURCE *s, DIAG_DOWNLOAD *d)
{
    PAIR *context = pair_find_guid(s->Contexts, &d->Activity);
    if (!context)
        return;
    PAIR *binding = pair_find(s->Bindings, (UINT64)context->Number);
    PAIR *initiator = binding ? pair_find(s->Initiators, (UINT64)(ULONG_PTR)binding->Value) : nullptr;
    if (initiator) {
        DiagSet(&d->Source, initiator->Url);
        d->Line = initiator->Line;
        d->Column = initiator->Column;
        d->Initiator = initiator->Initiator;
        pair_remove(&s->Initiators, initiator);
    }
    if (binding)
        pair_remove(&s->Bindings, binding);
    pair_remove(&s->Contexts, context);
}

static void raise_sent(DIAG_SOURCE *s, DIAG_DOWNLOAD *d, DIAG_ACCESS *a)
{
    if (!a->SentPending)
        return;
    a->SentPending = FALSE;
    a->Stamp[STAMP_REQUEST_SENT] = s->Cursor;
    setup(s, d);
    DiagSet(&d->Uri, d->Requested);
    find_initiator(s, d);
    raise(s, DIAG_SENT, d);
    if (!has_header(a->RequestHeaders, L"Content-Length") && !has_header(a->RequestHeaders, L"Transfer-Encoding"))
        end_stream(&d->RequestStream);
    a->Stamp[STAMP_RESPONSE_RECEIVED] = 0;
    a->Stamp[STAMP_RESPONSE_DONE] = 0;
}

static DIAG_ACCESS *capture_session_end(DIAG_SOURCE *s, DIAG_DOWNLOAD *d, DIAG_ACCESS *a)
{
    a->Stamp[STAMP_RESPONSE_DONE] = s->Cursor;
    setup(s, d);
    raise(s, DIAG_COMPLETED, d);
    a->CompletedPending = FALSE;
    DiagSet(&a->RequestHeaders, nullptr);
    DiagSet(&a->ResponseHeaders, nullptr);
    return a->Address && *a->Address ? push_redirect(s, d, a) : a;
}

/* ------------------------------------------------------------------ the WinINet events */

static void connection_times(DIAG_ACCESS *a, INT64 ts)
{
    a->Stamp[STAMP_CONNECT_STOP] = ts;
    a->Stamp[STAMP_LAST] = ts;
    for (int i = STAMP_REQUEST_SENT; i <= STAMP_RESPONSE_DONE; i++)
        a->Stamp[i] = ts;
}

static BOOL span_contains(const INT64 *outer, const INT64 *inner)
{
    return outer[0] <= inner[0] && outer[1] >= inner[1];
}

static void on_wininet(DIAG_SOURCE *s, const RECORD *r)
{
    static WCHAR text[4096];
    INT64 ts = r->TimeStamp;
    DIAG_ACCESS *a;
    DIAG_DOWNLOAD *d = find_download(s, &r->ActivityId, &a);
    USHORT id = 0;
    for (SIZE_T i = 0; i < ARRAYSIZE(g_known) && !id; i++)
        if (g_known[i] == r->Id)
            id = r->Id;
    if (a && a->LastEvent == EV_REDIRECT && id != EV_PRENET_CACHE_HIT && a->Address && *a->Address) {
        raise_outstanding(s, d, a);
        a = push_redirect(s, d, a);
    }
    switch (id) {
    case EV_CONNECT_STOP:
        if (!d || !a)
            return;
        if (!field_u32(r, L"Socket", &a->Socket))
            return;
        a->Stamp[STAMP_CONNECT_STOP] = a->Stamp[STAMP_LAST] = ts;
        d->Last = ts;
        if (a->Socket) {
            for (int i = STAMP_REQUEST_SENT; i <= STAMP_RESPONSE_DONE; i++)
                a->Stamp[i] = ts;
        } else {
            setup(s, d);
            raise(s, DIAG_COMPLETED, d);
            a->CompletedPending = FALSE;
        }
        a->Protocol = 0;
        if (r->Version && !field_u32(r, L"Protocol", &a->Protocol))
            return;
        break;
    case EV_REDIRECT:
        if (!d || !a || !field_text(r, L"AddressName", text))
            return;
        DiagSet(&a->Address, text);
        d->Last = a->Stamp[STAMP_LAST] = a->Stamp[STAMP_RESPONSE_DONE] = ts;
        setup(s, d);
        break;
    case EV_SOCKET_START:
        if (!d || !a)
            return;
        a->Stamp[STAMP_SOCKET_START] = ts;
        break;
    case EV_SOCKET_STOP:
        if (!d || !a)
            return;
        a->Stamp[STAMP_SOCKET_STOP] = ts;
        if (!field_u32(r, L"Socket", &a->Socket))
            return;
        connection_times(a, ts);
        d->Last = ts;
        break;
    case EV_READ_STREAM:
    case EV_READ_DATA:
        if (!d)
            a = s->Nowhere->Current;
        if (!a)
            return;
        if ((a->Protocol == 0 && id == EV_READ_STREAM) || (a->Protocol == 1 && id == EV_READ_DATA))
            return;
        a->LastRead = a->Stamp[STAMP_RESPONSE_DONE] = ts;
        break;
    case EV_CONNECT_START:
        if (!a)
            return;
        a->Stamp[STAMP_CONNECT_START] = ts;
        for (int i = STAMP_RESOLVE_START; i <= STAMP_SSL_STOP; i++)
            a->Stamp[i] = 0;
        break;
    case EV_RESOLVE_START:
        if (!d) {
            d = download_new(s, r, 0);
            if (!d)
                return;
            a = d->Current;
            if (field_text(r, L"HostName", text))
                DiagSet(&d->Server, text);
            a->Stamp[STAMP_CONNECT_START] = ts;
        }
        if (!a->Stamp[STAMP_RESOLVE_START])
            a->Stamp[STAMP_RESOLVE_START] = ts;
        break;
    case EV_RESOLVE_STOP:
        if (!a)
            return;
        if (a->Stamp[STAMP_RESOLVE_STOP])
            break;
        a->Stamp[STAMP_RESOLVE_STOP] = ts;
        if (d)
            d->Last = ts;
        connection_times(a, ts);
        break;
    case EV_SEND_MAIN:
        if (!d || !a)
            return;
        raise_sent(s, d, a);
        break;
    case EV_POST_RECEIVE:
        if (!a)
            return;
        if (!a->Stamp[STAMP_RESPONSE_RECEIVED])
            a->Stamp[STAMP_REQUEST_DONE] = ts;
        break;
    case EV_CACHE_MISS:
        if (!a)
            return;
        a->Stamp[STAMP_CACHE_CHECKED] = ts;
        break;
    case EV_TCP_ESTABLISHED: {
        UINT64 socket = 0;
        if (!d || !field_u64(r, L"SocketHandle", &socket))
            return;
        PAIR *p = pair_add(&s->BySocket, socket);
        if (p && p->Value != d) {
            if (p->Value)
                ((DIAG_DOWNLOAD *)p->Value)->Sockets--;
            p->Value = d;
            d->Sockets++;
        }
        break;
    }
    case EV_TCP_CLOSED: {
        UINT64 socket = 0;
        if (!field_u64(r, L"SocketHandle", &socket))
            return;
        PAIR *p = pair_find(s->BySocket, socket);
        if (!p)
            break;
        DIAG_DOWNLOAD *owner = p->Value;
        pair_remove(&s->BySocket, p);
        if (owner) {
            owner->Sockets--;
            if (!owner->Handle && owner->Mapped)
                remove_download(s, &owner->Activity, 0);
            else
                release_if_unused(s, owner);
        }
        return;
    }
    case EV_HTTPS_STARTED:
        if (!a)
            return;
        a->Stamp[STAMP_SSL_START] = ts;
        break;
    case EV_HTTPS_COMPLETED:
        if (!a)
            return;
        a->Stamp[STAMP_SSL_STOP] = ts;
        break;
    case EV_CACHE_LOOKUP:
        if (!a)
            return;
        a->Stamp[STAMP_CACHE_LOOKUP] = ts;
        break;
    case EV_PRENET_CACHE_HIT:
    case EV_POSTNET_CACHE_HIT:
        if (!d || !a)
            return;
        a->Stamp[STAMP_CACHE_HIT] = ts;
        if (id == EV_PRENET_CACHE_HIT) {
            a->SentPending = FALSE;
            a->Stamp[STAMP_CACHE_CHECKED] = ts;
            setup(s, d);
            if (a->LastEvent == EV_REDIRECT)
                a = push_redirect(s, d, a);
            else
                DiagSet(&d->Uri, d->Requested);
            raise(s, DIAG_COMPLETED, d);
        }
        break;
    case EV_RESPONSE_HEADERS:
        if (!d) {
            d = s->Nowhere;
            a = d->Current;
        }
        if (!a->Stamp[STAMP_REQUEST_DONE])
            a->Stamp[STAMP_REQUEST_DONE] = ts;
        if (!a->Stamp[STAMP_RESPONSE_RECEIVED] && !a->Stamp[STAMP_RESPONSE_DONE])
            a->Stamp[STAMP_RESPONSE_RECEIVED] = ts;
        if (!field_text(r, L"Headers", text))
            return;
        DiagAppend(&a->ResponseHeaders, text);
        {
            SIZE_T n = wcslen(a->ResponseHeaders);
            if (n >= 4 && !wcscmp(a->ResponseHeaders + n - 4, L"\r\n\r\n")) {
                d->Last = a->Stamp[STAMP_LAST] = ts;
                setup(s, d);
                raise(s, DIAG_RECEIVED, d);
                a->ReceivedPending = FALSE;
                if (a->Status == 101) {
                    end_stream(&d->ResponseStream);
                    a->BodyPending = FALSE;
                    raise(s, DIAG_COMPLETED, d);
                    a->CompletedPending = FALSE;
                }
            }
        }
        break;
    case EV_HANDLE_CREATED: {
        remove_download(s, &r->ActivityId, 0);
        UINT64 handle = 0;
        if (!field_u64(r, L"ConnectionHandle", &handle))
            return;
        d = download_new(s, r, handle);
        if (!d)
            return;
        a = d->Current;
        if (!field_text(r, L"Verb", text))
            return;
        DiagSet(&d->Verb, text);
        if (!field_text(r, L"ObjectName", text))
            return;
        DiagSet(&d->Object, text);
        break;
    }
    case EV_SERVER_DETAILS:
        if (!d || !a)
            return;
        if (!field_text(r, L"ServerName", text))
            return;
        DiagSet(&d->Server, text);
        if (!field_text(r, L"Service", text))
            return;
        DiagSet(&d->Service, text);
        if (!field_u32(r, L"ServerPort", &d->Port))
            return;
        break;
    case EV_API_CALL: {
        UINT64 context = 0;
        if (!field_u64(r, L"Context", &context))
            return;
        PAIR *p = pair_find_guid(s->Contexts, &r->ActivityId);
        if (!p) {
            p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*p));
            if (!p)
                return;
            p->Guid = r->ActivityId;
            p->Next = s->Contexts;
            s->Contexts = p;
        }
        p->Number = (INT64)context;
        break;
    }
    case EV_RESPONSE_RECEIVED: {
        if (!a)
            return;
        UINT64 socket = 0;
        if (!field_u64(r, L"SocketHandle", &socket))
            return;
        PAIR *p = pair_find(s->BySocket, socket);
        DIAG_DOWNLOAD *owner = p ? p->Value : nullptr;
        if (owner && owner->Current) {
            const INT64 *o = owner->Current->Stamp;
            INT64 *t = a->Stamp;
            if (span_contains(&t[STAMP_CONNECT_START], &o[STAMP_RESOLVE_START])) {
                t[STAMP_RESOLVE_START] = o[STAMP_RESOLVE_START];
                t[STAMP_RESOLVE_STOP] = o[STAMP_RESOLVE_STOP];
            }
            if (span_contains(&t[STAMP_CONNECT_START], &o[STAMP_SOCKET_START])) {
                t[STAMP_SOCKET_START] = o[STAMP_SOCKET_START];
                t[STAMP_SOCKET_STOP] = o[STAMP_SOCKET_STOP];
            }
            if (span_contains(&t[STAMP_CONNECT_START], &o[STAMP_SSL_START])) {
                t[STAMP_SSL_START] = o[STAMP_SSL_START];
                t[STAMP_SSL_STOP] = o[STAMP_SSL_STOP];
            }
        }
        INT64 *t = a->Stamp;
        if (t[STAMP_RESOLVE_START] == t[STAMP_RESOLVE_STOP] && t[STAMP_SOCKET_START] == t[STAMP_SOCKET_STOP] &&
            t[STAMP_SSL_START] == t[STAMP_SSL_STOP])
            t[STAMP_CONNECT_START] = t[STAMP_CONNECT_STOP] = 0;
        if (!t[STAMP_REQUEST_DONE])
            t[STAMP_REQUEST_DONE] = ts;
        t[STAMP_RESPONSE_RECEIVED] = ts;
        t[STAMP_RESPONSE_DONE] = 0;
        if (!a->Status) {
            UINT32 code = 0;
            if (!field_u32(r, L"ResponseCode", &code))
                return;
            a->Status = code;
        }
        a->ReceivedPending = a->BodyPending = a->CompletedPending = TRUE;
        break;
    }
    case EV_REQUEST_HEADERS:
        if (!d) {
            d = s->Nowhere;
            a = d->Current;
        }
        a->SentPending = TRUE;
        if (!a->Stamp[STAMP_REQUEST_SENT])
            a->Stamp[STAMP_REQUEST_SENT] = ts;
        if (!field_text(r, L"Headers", text))
            return;
        DiagAppend(&a->RequestHeaders, text);
        break;
    case EV_HANDLE_CLOSED: {
        if (!d) {
            UINT64 handle = 0;
            if (!field_u64(r, L"HINTERNET", &handle))
                return;
            PAIR *p = pair_find(s->ByHandle, handle);
            d = p ? p->Value : nullptr;
            if (!d || !d->Current)
                return;
            a = d->Current;
        }
        d->Last = a->Stamp[STAMP_LAST] = a->Stamp[STAMP_RESPONSE_DONE] = ts;
        raise_outstanding(s, d, a);
        if (a->CaptureStarted)
            break;
        remove_download(s, &r->ActivityId, d->Handle);
        return;
    }
    default:
        break;
    }
    if (a && id)
        a->LastEvent = id;
}

/* ------------------------------------------------------------------ the bodies */

static BOOL forward_packet(IWeakReference **stream, const RECORD *r, UINT32 flags)
{
    UINT32 length = 0;
    PROPERTY_DATA_DESCRIPTOR_ desc = {(ULONGLONG)(ULONG_PTR)L"Payload", 0xFFFFFFFFu, 0};
    ULONG size = 0;
    BYTE *data = nullptr;
    if (!TdhGetPropertySize((PVOID)r, 0, nullptr, 1, &desc, &size) && size) {
        data = HeapAlloc(GetProcessHeap(), 0, size);
        if (data && !TdhGetProperty((PVOID)r, 0, nullptr, 1, &desc, size, data))
            length = size;
    }
    BOOL taken = DiagStreamForward(*stream, data, length, (flags & CAPTURE_FLAG_LAST) != 0);
    HeapFree(GetProcessHeap(), 0, data);
    return taken;
}

static void on_capture(DIAG_SOURCE *s, const RECORD *r)
{
    DIAG_ACCESS *a;
    DIAG_DOWNLOAD *d = find_download(s, &r->ActivityId, &a);
    if (!d || !a)
        return;
    UINT32 flags = 0;
    if (r->Id == CAPTURE_REQUEST_BODY) {
        raise_sent(s, d, a);
        a->CaptureStarted = TRUE;
        if (!field_u32(r, L"Flags", &flags))
            return;
        if (!forward_packet(&d->RequestStream, r, flags))
            drop_stream(&d->RequestStream);
        if (!a->RequestBodyEnded && (flags & CAPTURE_FLAG_LAST))
            a->RequestBodyEnded = TRUE;
    } else if (r->Id == CAPTURE_RESPONSE_BODY) {
        if (!field_u32(r, L"Flags", &flags))
            return;
        d->Last = a->Stamp[STAMP_LAST] = r->TimeStamp;
        if (a->ReceivedPending && (flags & CAPTURE_FLAG_FIRST)) {
            setup(s, d);
            raise(s, DIAG_RECEIVED, d);
            a->ReceivedPending = FALSE;
        }
        if (a->BodyPending && !forward_packet(&d->ResponseStream, r, flags))
            drop_stream(&d->ResponseStream);
        if (!a->CaptureStarted || (a->Address && *a->Address)) {
            if (a->CompletedPending && (flags & CAPTURE_FLAG_LAST)) {
                drop_stream(&d->ResponseStream);
                a = capture_session_end(s, d, a);
            }
        } else if (!a->ResponseBodyEnded && (flags & CAPTURE_FLAG_LAST)) {
            a->ResponseBodyEnded = TRUE;
            drop_stream(&d->ResponseStream);
        }
    } else {
        return;
    }
    if (a->CaptureStarted && !(a->Address && *a->Address) && a->RequestBodyEnded && a->ResponseBodyEnded) {
        a->RequestBodyEnded = a->ResponseBodyEnded = FALSE;
        capture_session_end(s, d, a);
        remove_download(s, &r->ActivityId, d->Handle);
    }
}

/* ------------------------------------------------------------------ the browser's initiators */

#define URLMON_CINET_BINDING 807
#define MSHTML_DOWNLOAD_INITIATOR_INFO 752

/* URLMON_CINET_BINDING and MSHTML_DOWNLOAD_INITIATOR_INFO tie a request to the script or element that made it. */
static void on_urlmon(DIAG_SOURCE *s, const RECORD *r)
{
    UINT64 cinet = 0, binding = 0;
    if (!field_u64(r, L"CInet", &cinet) || !field_u64(r, L"Binding", &binding))
        return;
    PAIR *p = pair_add(&s->Bindings, cinet);
    if (p)
        p->Value = (void *)(ULONG_PTR)binding;
}

static void on_mshtml(DIAG_SOURCE *s, const RECORD *r)
{
    static WCHAR url[2084];
    UINT64 bind = 0, line = 0, offset = 0, initiator = 0;
    if (!field_u64(r, L"BindInfo", &bind))
        return;
    if (!field(r, L"URL", url, sizeof(url)))
        return;
    url[2083] = 0;
    if (!wcscmp(url, L"NULL"))
        url[0] = 0;
    if (!field_u64(r, L"Line", &line) || !field_u64(r, L"Offset", &offset) ||
        !field_u64(r, L"Initiator", &initiator))
        return;
    PAIR *p = pair_add(&s->Initiators, bind);
    if (!p)
        return;
    DiagSet(&p->Url, url);
    p->Line = line;
    p->Column = offset;
    p->Initiator = (INT32)initiator;
}

/* ------------------------------------------------------------------ */

void DiagSourceEvent(DIAG_SOURCE *s, const void *record)
{
    const RECORD *r = record;
    s->Cursor = r->TimeStamp;
    if (IsEqualGUID(&r->ProviderId, &g_wininet))
        on_wininet(s, r);
    else if (IsEqualGUID(&r->ProviderId, &g_capture))
        on_capture(s, r);
    else if (IsEqualGUID(&r->ProviderId, &g_urlmon) && r->Id == URLMON_CINET_BINDING)
        on_urlmon(s, r);
    else if (IsEqualGUID(&r->ProviderId, &g_mshtml) && r->Id == MSHTML_DOWNLOAD_INITIATOR_INFO)
        on_mshtml(s, r);
}

DIAG_SOURCE *DiagSourceNew(DIAG_RAISE raise, void *context)
{
    DIAG_SOURCE *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s));
    if (!s)
        return nullptr;
    s->Nowhere = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s->Nowhere));
    if (!s->Nowhere || !access_push(s->Nowhere)) {
        HeapFree(GetProcessHeap(), 0, s->Nowhere);
        HeapFree(GetProcessHeap(), 0, s);
        return nullptr;
    }
    s->Raise = raise;
    s->Context = context;
    return s;
}

void DiagSourceFree(DIAG_SOURCE *s)
{
    if (!s)
        return;
    while (s->Downloads) {
        DIAG_DOWNLOAD *d = s->Downloads;
        s->Downloads = d->Next;
        download_free(d);
    }
    download_free(s->Nowhere);
    pairs_free(&s->ByHandle);
    pairs_free(&s->BySocket);
    pairs_free(&s->Contexts);
    pairs_free(&s->Bindings);
    pairs_free(&s->Initiators);
    HeapFree(GetProcessHeap(), 0, s);
}
