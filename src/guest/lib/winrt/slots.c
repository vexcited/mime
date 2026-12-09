#include "winrt.h"

HRESULT STDMETHODCALLTYPE WrtSlotQuery(void *This, REFIID riid, void **object)
{
    return WrtAgileQuery(This, riid, object);
}

ULONG STDMETHODCALLTYPE WrtSlotAddRef(void *This)
{
    return WrtAgileAddRef(This);
}

ULONG STDMETHODCALLTYPE WrtSlotRelease(void *This)
{
    return WrtAgileRelease(This);
}

HRESULT STDMETHODCALLTYPE WrtSlotGetIids(void *This, ULONG *count, IID **iids)
{
    return WrtGetIids(This, count, iids);
}

HRESULT STDMETHODCALLTYPE WrtSlotGetRuntimeClassName(void *This, HSTRING *name)
{
    return WrtGetRuntimeClassName(This, name);
}

HRESULT STDMETHODCALLTYPE WrtSlotGetTrustLevel(void *This, TrustLevel *level)
{
    return WrtGetTrustLevel(This, level);
}

HRESULT STDMETHODCALLTYPE WrtSlotNotImplemented(void)
{
    return E_NOTIMPL;
}
