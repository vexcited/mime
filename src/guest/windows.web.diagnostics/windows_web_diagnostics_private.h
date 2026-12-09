#ifndef MIME_WINDOWS_WEB_DIAGNOSTICS_PRIVATE_H
#define MIME_WINDOWS_WEB_DIAGNOSTICS_PRIVATE_H

#include <winrt/winrt.h>
#include <mime/win32/roapi.h>
#include <mime/win32/winrt_streams.h>

MIME_DEFINE_GUID(IID_IHttpDiagnosticProvider, 0xBD811501, 0xA056, 0x4D39, 0xB1, 0x74, 0x83, 0x3B, 0x7B, 0x03, 0xB0,
                 0x2C);
MIME_DEFINE_GUID(IID_IHttpDiagnosticProviderStatics, 0x5B824EC1, 0x6A6C, 0x47CC, 0xAF, 0xEC, 0x1E, 0x86, 0xBC, 0x26,
                 0x05, 0x3B);
MIME_DEFINE_GUID(IID_IHttpDiagnosticProviderRequestSentEventArgs, 0x3F5196D0, 0x4C1F, 0x4EBE, 0xA5, 0x7A, 0x06, 0x93,
                 0x07, 0x71, 0xC5, 0x0D);
MIME_DEFINE_GUID(IID_IHttpDiagnosticProviderResponseReceivedEventArgs, 0xA0A2566C, 0xAB5F, 0x4D66, 0xBB, 0x2D, 0x08,
                 0x4C, 0xF4, 0x16, 0x35, 0xD0);
MIME_DEFINE_GUID(IID_IHttpDiagnosticProviderRequestResponseCompletedEventArgs, 0x735F98EE, 0x94F6, 0x4532, 0xB2, 0x6E,
                 0x61, 0xE1, 0xB1, 0xE4, 0xEF, 0xD4);
MIME_DEFINE_GUID(IID_IHttpDiagnosticProviderRequestResponseTimestamps, 0xE0AFDE10, 0x55CF, 0x4C01, 0x91, 0xD4, 0xA2,
                 0x05, 0x57, 0xD8, 0x49, 0xF0);
MIME_DEFINE_GUID(IID_IHttpDiagnosticSourceLocation, 0x54A9D260, 0x8860, 0x423F, 0xB6, 0xFA, 0xD7, 0x77, 0x16, 0xF6,
                 0x47, 0xA7);
/* IVectorView, IIterable and IIterator of HttpDiagnosticSourceLocation. */
MIME_DEFINE_GUID(IID_IVectorView_HttpDiagnosticSourceLocation, 0xE9AF27D3, 0x80E8, 0x5AFF, 0xA7, 0xE5, 0x1B, 0x22, 0x17,
                 0x87, 0xF0, 0x96);
MIME_DEFINE_GUID(IID_IIterable_HttpDiagnosticSourceLocation, 0x4286CA1A, 0xA4C5, 0x5AE8, 0x9D, 0xA9, 0x5B, 0xFA, 0x24,
                 0x76, 0x8E, 0x22);
MIME_DEFINE_GUID(IID_IIterator_HttpDiagnosticSourceLocation, 0x807B6ED4, 0x5F42, 0x5199, 0xB2, 0x31, 0x60, 0xCC, 0xE2,
                 0xC7, 0x69, 0x40);

/* the classes of Windows.Web.Http and Windows.Foundation the messages are made of. */
MIME_DEFINE_GUID(IID_IHttpMethodFactory, 0x3C51D10D, 0x36D7, 0x40F8, 0xA8, 0x6D, 0xE7, 0x59, 0xCA, 0xF2, 0xF8, 0x3F);
MIME_DEFINE_GUID(IID_IHttpRequestMessageFactory, 0x5BAC994E, 0x3886, 0x412E, 0xAE, 0xC3, 0x52, 0xEC, 0x7F, 0x25, 0x61,
                 0x6F);
MIME_DEFINE_GUID(IID_IHttpResponseMessageFactory, 0x52A8AF99, 0xF095, 0x43DA, 0xB6, 0x0F, 0x7C, 0xFC, 0x2B, 0xC7, 0xEA,
                 0x2F);
MIME_DEFINE_GUID(IID_IHttpStreamContentFactory, 0xF3E64D9D, 0xF725, 0x407E, 0x94, 0x2F, 0x0E, 0xDA, 0x18, 0x98, 0x09,
                 0xF4);
MIME_DEFINE_GUID(IID_IHttpMediaTypeHeaderValueStatics, 0xE04D83DF, 0x1D41, 0x4D8C, 0xA2, 0xDE, 0x6F, 0xD2, 0xED, 0x87,
                 0x39, 0x9B);
MIME_DEFINE_GUID(IID_IUriRuntimeClassFactory, 0x44A9796F, 0x723E, 0x4FDF, 0xA2, 0x18, 0x03, 0x3E, 0x75, 0xB0, 0xC0,
                 0x84);
MIME_DEFINE_GUID(IID_IReference_DateTime, 0x5541D8A7, 0x497C, 0x5AA4, 0x86, 0xFC, 0x77, 0x13, 0xAD, 0xBF, 0x2A, 0x2C);
MIME_DEFINE_GUID(IID_IReference_UInt64, 0x6755E376, 0x53BB, 0x568B, 0xA1, 0x1D, 0x17, 0x23, 0x98, 0x68, 0x30, 0x9E);

#define E_BOUNDS_ ((HRESULT)0x8000000BL)
#define SLOT(p, i) ((*(void ***)(p))[i])

ROAPI BOOL WINAPI RoOriginateError(HRESULT error, HSTRING message);
ROAPI BOOL WINAPI RoOriginateErrorW(HRESULT error, UINT length, LPCWSTR message);

HRESULT STDMETHODCALLTYPE DiagPartialTrust(void *This, TrustLevel *level);

HRESULT ProviderFactory(IActivationFactory **out);
HRESULT DiagProxyGetClassObject(REFCLSID clsid, REFIID riid, void **object);

/* a request or a response as the events show it: the times of its phases, its headers and its bodies. */
typedef struct DIAG_ACCESS DIAG_ACCESS;
typedef struct DIAG_DOWNLOAD DIAG_DOWNLOAD;

/* the indexes of the times of an access, the slots windows keeps them at. */
enum {
    STAMP_CREATED = 0,
    STAMP_LAST = 1,
    STAMP_CACHE_LOOKUP = 6,
    STAMP_CACHE_CHECKED = 7,
    STAMP_CONNECT_START = 8,
    STAMP_CONNECT_STOP = 9,
    STAMP_RESOLVE_START = 10,
    STAMP_RESOLVE_STOP = 11,
    STAMP_SOCKET_START = 12,
    STAMP_SOCKET_STOP = 13,
    STAMP_SSL_START = 14,
    STAMP_SSL_STOP = 15,
    STAMP_REQUEST_SENT = 16,
    STAMP_REQUEST_DONE = 17,
    STAMP_RESPONSE_RECEIVED = 18,
    STAMP_RESPONSE_DONE = 19,
    STAMP_CACHE_HIT = 20,
    STAMP_COUNT = 21,
};

struct DIAG_ACCESS {
    DIAG_ACCESS *Next;
    INT64 Stamp[STAMP_COUNT];
    INT64 LastRead;
    UINT32 Socket, Protocol, Status;
    BOOLEAN CaptureStarted, RequestBodyEnded, ResponseBodyEnded, SentPending, ReceivedPending, BodyPending,
        CompletedPending, Redirected;
    USHORT LastEvent;
    WCHAR *Address, *Version, *Reason, *RequestHeaders, *ResponseHeaders;
};

struct DIAG_DOWNLOAD {
    DIAG_DOWNLOAD *Next;
    INT64 Start, Last;
    UINT64 Handle;
    GUID Activity;
    UINT32 Pid, Tid, Port, Sockets;
    INT32 Initiator;
    UINT64 Line, Column;
    BOOLEAN Mapped;
    WCHAR *Uri, *Requested, *Service, *Server, *Object, *Verb, *Source;
    DIAG_ACCESS *Accesses, *Current;
    IWeakReference *RequestStream, *ResponseStream;
};

/* the state the WinINet events build, kept by the thread that consumes them. */
typedef struct DIAG_SOURCE DIAG_SOURCE;
typedef void (*DIAG_RAISE)(void *context, int kind, DIAG_DOWNLOAD *d);
enum { DIAG_SENT, DIAG_RECEIVED, DIAG_COMPLETED };

DIAG_SOURCE *DiagSourceNew(DIAG_RAISE raise, void *context);
void DiagSourceFree(DIAG_SOURCE *s);
void DiagSourceEvent(DIAG_SOURCE *s, const void *record);

/* the arguments of an event of the download; the bodies of the messages are handed to the download as streams. */
HRESULT DiagSentArgsNew(DIAG_DOWNLOAD *d, IInspectable **out);
HRESULT DiagReceivedArgsNew(DIAG_DOWNLOAD *d, IInspectable **out);
HRESULT DiagCompletedArgsNew(DIAG_DOWNLOAD *d, IInspectable **out);

/* an input stream the packets of a body are queued to; a stream that is gone or ended takes no more. */
HRESULT DiagStreamNew(IInspectable **out, IWeakReference **weak);
BOOL DiagStreamForward(IWeakReference *weak, const BYTE *data, UINT32 length, BOOL end);

WCHAR *DiagDup(const WCHAR *text);
UINT32 DiagNumber(const WCHAR *text, int base);
void DiagSet(WCHAR **field, const WCHAR *text);
void DiagAppend(WCHAR **field, const WCHAR *text);

#endif
