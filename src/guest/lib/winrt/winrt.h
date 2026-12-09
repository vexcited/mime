#ifndef MIME_LIB_WINRT_H
#define MIME_LIB_WINRT_H

#include <mime/win32/objbase.h>
#include <mime/winrt_object.h>
#include <mime/win32/winrt_async.h>

MIME_DEFINE_GUID(IID_WrtMarshal, 0x00000003, 0x0000, 0x0000, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
MIME_DEFINE_GUID(IID_IWeakReference, 0x00000037, 0x0000, 0x0000, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
MIME_DEFINE_GUID(IID_IWeakReferenceSource, 0x00000038, 0x0000, 0x0000, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                 0x46);

#define RO_E_CLOSED_ ((HRESULT)0x80000013L)

typedef struct IWeakReference IWeakReference;
#define IWeakReference_METHODS(T)                                                                                      \
    MIME_IUNKNOWN_METHODS(T)                                                                                           \
    HRESULT(STDMETHODCALLTYPE *Resolve)(T * This, REFIID riid, IInspectable * *object);
MIME_COM_INTERFACE(IWeakReference)

typedef struct IWeakReferenceSource IWeakReferenceSource;
#define IWeakReferenceSource_METHODS(T)                                                                                \
    MIME_IUNKNOWN_METHODS(T)                                                                                           \
    HRESULT(STDMETHODCALLTYPE *GetWeakReference)(T * This, IWeakReference * *reference);
MIME_COM_INTERFACE(IWeakReferenceSource)

/* TypedEventHandler and EventHandler of any sender and arguments. */
typedef struct IWrtEventHandler IWrtEventHandler;
#define IWrtEventHandler_METHODS(T)                                                                                    \
    MIME_IUNKNOWN_METHODS(T)                                                                                           \
    HRESULT(STDMETHODCALLTYPE *Invoke)(T * This, IInspectable * sender, IInspectable * args);
MIME_COM_INTERFACE(IWrtEventHandler)

/*
 * an object agile through the free threaded marshaler, as WRL makes them. when the class lists IWeakReferenceSource
 * its interface takes WrtWeakSourceVtbl and hands out weak references.
 */
typedef struct WRT_WEAK WRT_WEAK;
typedef struct WRT_AGILE {
    WRT_OBJECT Base;
    IUnknown *volatile Ftm;
    WRT_WEAK *volatile Weak;
} WRT_AGILE;

extern const IWeakReferenceSourceVtbl WrtWeakSourceVtbl;

void WrtAgileInit(WRT_AGILE *object, const WRT_CLASS *class, const void *const *vtables);
HRESULT WrtAgileQuery(WRT_IFACE *self, REFIID riid, void **object);
ULONG WrtAgileAddRef(WRT_IFACE *self);
ULONG WrtAgileRelease(WRT_IFACE *self);
/* a reference unless the object is already being destroyed. */
BOOL WrtAgileTryAddRef(WRT_AGILE *object);

FORCEINLINE IInspectable *WrtAgileIface(WRT_AGILE *object)
{
    return (IInspectable *)&object->Base.Ifaces[0];
}

FORCEINLINE WRT_AGILE *WrtAgileOf(void *iface)
{
    return (WRT_AGILE *)((WRT_IFACE *)iface)->Owner;
}

#define WRT_AGILE_THUNKS(T)                                                                                            \
    static HRESULT STDMETHODCALLTYPE T##_QueryInterface(T *This, REFIID riid, void **object)                           \
    {                                                                                                                  \
        return WrtAgileQuery((WRT_IFACE *)This, riid, object);                                                         \
    }                                                                                                                  \
    static ULONG STDMETHODCALLTYPE T##_AddRef(T *This)                                                                 \
    {                                                                                                                  \
        return WrtAgileAddRef((WRT_IFACE *)This);                                                                      \
    }                                                                                                                  \
    static ULONG STDMETHODCALLTYPE T##_Release(T *This)                                                                \
    {                                                                                                                  \
        return WrtAgileRelease((WRT_IFACE *)This);                                                                     \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE T##_GetIids(T *This, ULONG *count, IID **iids)                                    \
    {                                                                                                                  \
        return WrtGetIids((WRT_IFACE *)This, count, iids);                                                             \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE T##_GetRuntimeClassName(T *This, HSTRING *name)                                   \
    {                                                                                                                  \
        return WrtGetRuntimeClassName((WRT_IFACE *)This, name);                                                        \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE T##_GetTrustLevel(T *This, TrustLevel *level)                                     \
    {                                                                                                                  \
        return WrtGetTrustLevel((WRT_IFACE *)This, level);                                                             \
    }

/* the handlers of an event, called in the order they were added. */
typedef struct WRT_EVENT {
    SRWLOCK Lock;
    UINT32 Count, Capacity;
    struct WRT_EVENT_ENTRY {
        INT64 Token;
        IWrtEventHandler *Handler;
    } *Entries;
} WRT_EVENT;

HRESULT WrtEventAdd(WRT_EVENT *event, IWrtEventHandler *handler, EventRegistrationToken *token);
HRESULT WrtEventRemove(WRT_EVENT *event, EventRegistrationToken token);
UINT32 WrtEventCount(WRT_EVENT *event);
void WrtEventInvoke(WRT_EVENT *event, IInspectable *sender, IInspectable *args);
void WrtEventClear(WRT_EVENT *event);

/*
 * asynchronous operations that are over when they are handed out, agile like the system's. the type tells the
 * parameterized iid of the operation, its class name, whether it reports progress and how its result is kept.
 */
typedef enum WRT_RESULT_KIND {
    WRT_RESULT_NONE,
    WRT_RESULT_BOOL,
    WRT_RESULT_UINT32,
    WRT_RESULT_UINT64,
    WRT_RESULT_OBJECT,
    WRT_RESULT_STRING,
} WRT_RESULT_KIND;

/*
 * with the iids of its completed and progress handlers, an operation keeps its handlers as agile references, as
 * Windows::Internal::AsyncBaseFTM does: each is given once, and one that cannot be referenced so is refused.
 */
typedef struct WRT_ASYNC_TYPE {
    LPCWSTR Name;
    const IID *Iid;
    WRT_RESULT_KIND Result;
    BOOL Progress;
    const IID *CompletedIid, *ProgressIid;
} WRT_ASYNC_TYPE;

/* the object or the string, when there is one, is taken over even on failure. */
HRESULT WrtAsyncCompleted(const WRT_ASYNC_TYPE *type, HRESULT error, UINT32 value, IUnknown *object,
                          void **operation);
HRESULT WrtAsyncCompleted64(const WRT_ASYNC_TYPE *type, HRESULT error, UINT64 value, void **operation);
HRESULT WrtAsyncCompletedString(const WRT_ASYNC_TYPE *type, HRESULT error, HSTRING string, void **operation);

/*
 * an operation that runs: the work is called on the thread pool with the operation and the context, and ends it with
 * WrtAsyncFinish, whose object or string is taken over. cancel, when given, is called once when a Cancel comes while
 * the operation runs; the work still finishes it, and it ends as canceled. the context is freed with the operation.
 */
typedef struct WRT_ASYNC WRT_ASYNC;
typedef void (*WRT_ASYNC_WORK)(WRT_ASYNC *operation, void *context);
/* calls the progress handler of an operation with what it reports, the handler and sender referenced. */
typedef void (*WRT_ASYNC_REPORT)(IUnknown *handler, IInspectable *sender, const void *progress);
HRESULT WrtAsyncRun(const WRT_ASYNC_TYPE *type, WRT_ASYNC_WORK work, void *context, void (*free_context)(void *),
                    void (*cancel)(void *), void **operation);
void WrtAsyncFinish(WRT_ASYNC *operation, HRESULT error, UINT64 value, IUnknown *object, HSTRING string);
BOOL WrtAsyncCanceled(WRT_ASYNC *operation);
void WrtAsyncReport(WRT_ASYNC *operation, WRT_ASYNC_REPORT report, const void *progress);

/*
 * vtables written as arrays: the entries of IInspectable for an object built on WRT_AGILE, and the answer of a
 * method that is not served. a caller cleans the stack on x64, so one function stands for any signature.
 */
HRESULT STDMETHODCALLTYPE WrtSlotQuery(void *This, REFIID riid, void **object);
ULONG STDMETHODCALLTYPE WrtSlotAddRef(void *This);
ULONG STDMETHODCALLTYPE WrtSlotRelease(void *This);
HRESULT STDMETHODCALLTYPE WrtSlotGetIids(void *This, ULONG *count, IID **iids);
HRESULT STDMETHODCALLTYPE WrtSlotGetRuntimeClassName(void *This, HSTRING *name);
HRESULT STDMETHODCALLTYPE WrtSlotGetTrustLevel(void *This, TrustLevel *level);
HRESULT STDMETHODCALLTYPE WrtSlotNotImplemented(void);
#define WRT_SLOTS_INSPECTABLE                                                                                          \
    (const void *)WrtSlotQuery, (const void *)WrtSlotAddRef, (const void *)WrtSlotRelease,                             \
        (const void *)WrtSlotGetIids, (const void *)WrtSlotGetRuntimeClassName, (const void *)WrtSlotGetTrustLevel
#define WRT_SLOT_NONE ((const void *)WrtSlotNotImplemented)

#endif
