#include "certenroll_private.h"

MIME_DEFINE_GUID(IID_ICertificateChain, 0x20BF5385, 0x3691, 0x4501, 0xA6, 0x2C, 0xFD, 0x97, 0x27, 0x8B, 0x31, 0xEE);
MIME_DEFINE_GUID(IID_IAsyncOperation_CertificateChain, 0xF618C7D4, 0xAEE1, 0x58AE, 0xAF, 0xE8, 0xFC, 0x33, 0x6D, 0xAF,
                 0x03, 0x95);
MIME_DEFINE_GUID(IID_IVectorView_Certificate, 0x963F7013, 0x77C2, 0x51C5, 0x80, 0x38, 0xB5, 0xBC, 0xEF, 0x63, 0x3E,
                 0xDB);

/* ------------------------------------------------------------------ IVectorView<Certificate> */

typedef struct CERTIFICATES {
    WRT_AGILE Object;
    IInspectable **Items;
    UINT32 Count;
} CERTIFICATES;

static CERTIFICATES *certificates_of(void *iface)
{
    return (CERTIFICATES *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE view_get_at(void *This, UINT32 index, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    CERTIFICATES *v = certificates_of(This);
    *out = index < v->Count ? v->Items[index] : nullptr;
    if (!*out)
        return E_BOUNDS_;
    (*out)->lpVtbl->AddRef(*out);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = certificates_of(This)->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_index_of(void *This, IInspectable *value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    CERTIFICATES *v = certificates_of(This);
    *index = 0;
    *found = FALSE;
    for (UINT32 i = 0; i < v->Count && !*found; i++)
        if (v->Items[i] == value) {
            *index = i;
            *found = TRUE;
        }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_get_many(void *This, UINT32 start, UINT32 capacity, IInspectable **items,
                                               UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    CERTIFICATES *v = certificates_of(This);
    *actual = 0;
    if (start > v->Count)
        return E_BOUNDS_;
    for (UINT32 i = start; i < v->Count && *actual < capacity; i++) {
        items[*actual] = v->Items[i];
        v->Items[i]->lpVtbl->AddRef(v->Items[i]);
        (*actual)++;
    }
    return S_OK;
}

static const void *const g_view_vtbl[] = {WRT_SLOTS_INSPECTABLE, view_get_at, view_get_size, view_index_of,
                                          view_get_many};

static void view_destroy(WRT_OBJECT *object)
{
    CERTIFICATES *v = (CERTIFICATES *)object;
    for (UINT32 i = 0; i < v->Count; i++)
        CeRelease(v->Items[i]);
    HeapFree(GetProcessHeap(), 0, v->Items);
    HeapFree(GetProcessHeap(), 0, v);
}

static const WRT_CLASS g_view_class = {
    L"Windows.Foundation.Collections.IVectorView`1<Windows.Security.Cryptography.Certificates.Certificate>",
    1,
    {&IID_IVectorView_Certificate},
    0,
    view_destroy};

/* ------------------------------------------------------------------ CertificateChain */

typedef struct CHAIN {
    WRT_AGILE Object;
    PCCERT_CHAIN_CONTEXT Context;
} CHAIN;

static CHAIN *chain_of(void *iface)
{
    return (CHAIN *)((WRT_IFACE *)iface)->Owner;
}

BOOL WINAPI RoOriginateError(HRESULT error, HSTRING message);

/* CCertificateChain::Validate: the base policy of crypt32 told as a ChainValidationResult. */
static HRESULT STDMETHODCALLTYPE chain_validate(void *This, INT32 *status)
{
    if (!status)
        return E_INVALIDARG;
    *status = 13;
    CHAIN *c = chain_of(This);
    if (!c->Context)
        return S_OK;
    CERT_CHAIN_POLICY_STATUS policy = {sizeof(policy)};
    if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_BASE, c->Context, nullptr, &policy)) {
        DWORD error = GetLastError();
        HRESULT hr = error ? HRESULT_FROM_WIN32(error) : E_FAIL;
        RoOriginateError(hr, nullptr);
        return hr;
    }
    switch ((DWORD)policy.dwError) {
    case 0: *status = 0; break;
    case 0x800B0109: case 0x800B0112: *status = 1; break;
    case 0x80092010: *status = 2; break;
    case 0x800B0101: case 0x800B0102: *status = 3; break;
    case 0x800B010A: *status = 4; break;
    case 0x80096004: *status = 5; break;
    case 0x800B0103: case 0x800B0106: case 0x800B0110: *status = 6; break;
    case 0x800B010F: case 0x800B0114: *status = 7; break;
    case 0x800B0113: *status = 8; break;
    case 0x80096019: *status = 9; break;
    case 0x800B0105: *status = 10; break;
    case 0x80092011: case 0x80092012: *status = 11; break;
    case 0x80092013: case 0x800B010E: *status = 12; break;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE chain_validate_with(void *This, void *parameters, INT32 *status)
{
    if (status)
        *status = 13;
    return E_NOTIMPL;
}

/* CCertificateChain::GetCertificates: the certificates of the first simple chain, the root only when asked. */
static HRESULT STDMETHODCALLTYPE chain_certificates(void *This, BOOLEAN include_root, void **out)
{
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    CHAIN *c = chain_of(This);
    if (!c->Context)
        return S_OK;
    CERTIFICATES *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_view_vtbl};
    WrtAgileInit(&v->Object, &g_view_class, vtables);
    IInspectable *view = WrtAgileIface(&v->Object);
    const CERT_SIMPLE_CHAIN *simple = c->Context->cChain ? c->Context->rgpChain[0] : nullptr;
    UINT32 count = simple ? simple->cElement : 0;
    v->Items = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (count ? count : 1) * sizeof(IInspectable *));
    HRESULT hr = v->Items ? S_OK : E_OUTOFMEMORY;
    for (UINT32 i = 0; i < count && SUCCEEDED(hr); i++) {
        const CERT_CHAIN_ELEMENT *e = simple->rgpElement[i];
        if ((e->TrustStatus.dwInfoStatus & CERT_TRUST_IS_SELF_SIGNED) && !include_root)
            continue;
        PCCERT_CONTEXT copy = CertDuplicateCertificateContext(e->pCertContext);
        hr = CeCertificateNew(copy, &v->Items[v->Count]);
        if (SUCCEEDED(hr))
            v->Count++;
        else
            CertFreeCertificateContext(copy);
    }
    if (FAILED(hr)) {
        CeRelease(view);
        return hr;
    }
    *out = view;
    return S_OK;
}

static const void *const g_chain_vtbl[] = {WRT_SLOTS_INSPECTABLE, chain_validate, chain_validate_with,
                                           chain_certificates};

static void chain_destroy(WRT_OBJECT *object)
{
    CHAIN *c = (CHAIN *)object;
    if (c->Context)
        CertFreeCertificateChain(c->Context);
    HeapFree(GetProcessHeap(), 0, c);
}

static const WRT_CLASS g_chain_class = {L"Windows.Security.Cryptography.Certificates.CertificateChain",
                                        3,
                                        {&IID_ICertificateChain, &IID_IWeakReferenceSource, &IID_IInspectable},
                                        0,
                                        chain_destroy};

/* ------------------------------------------------------------------ BuildChainAsync */

typedef struct BUILD {
    PCCERT_CONTEXT Context;
    HCERTSTORE Extra;
} BUILD;

static const WRT_ASYNC_TYPE g_build_op = {
    L"Windows.Foundation.IAsyncOperation`1<Windows.Security.Cryptography.Certificates.CertificateChain>",
    &IID_IAsyncOperation_CertificateChain, WRT_RESULT_OBJECT, FALSE};

/* CBuildChainDefaultOperation::DoWork: the chain of the certificate, the others given helping. */
static void run_build(WRT_ASYNC *operation, void *context)
{
    BUILD *b = context;
    CERT_CHAIN_PARA para = {sizeof(para)};
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    HRESULT hr = S_OK;
    if (!CertGetCertificateChain(nullptr, b->Context, nullptr, b->Extra, &para, 0x48001400, nullptr, &chain)) {
        DWORD error = GetLastError();
        hr = error ? HRESULT_FROM_WIN32(error) : E_FAIL;
    }
    CHAIN *c = nullptr;
    if (SUCCEEDED(hr) && !(c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c))))
        hr = E_OUTOFMEMORY;
    if (FAILED(hr)) {
        if (chain)
            CertFreeCertificateChain(chain);
        WrtAsyncFinish(operation, hr, 0, nullptr, nullptr);
        return;
    }
    const void *vtables[] = {g_chain_vtbl, &WrtWeakSourceVtbl, g_chain_vtbl};
    WrtAgileInit(&c->Object, &g_chain_class, vtables);
    c->Context = chain;
    WrtAsyncFinish(operation, S_OK, 0, (IUnknown *)WrtAgileIface(&c->Object), nullptr);
}

static void free_build(void *context)
{
    BUILD *b = context;
    CertFreeCertificateContext(b->Context);
    if (b->Extra)
        CertCloseStore(b->Extra, 0);
    HeapFree(GetProcessHeap(), 0, b);
}

/* the certificates of the IIterable<Certificate> in a memory store, through ICertificateInternal. */
static HRESULT bag_store(IUnknown *certificates, HCERTSTORE *out)
{
    *out = nullptr;
    if (!certificates)
        return S_OK;
    IUnknown *it = nullptr;
    HRESULT hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))(*(void ***)certificates)[6])(certificates, &it);
    BOOLEAN has = FALSE;
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, BOOLEAN *))(*(void ***)it)[7])(it, &has);
    HCERTSTORE store = SUCCEEDED(hr) ? CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr)
                                     : nullptr;
    if (SUCCEEDED(hr) && !store)
        hr = HRESULT_FROM_WIN32(GetLastError());
    while (SUCCEEDED(hr) && has) {
        IUnknown *certificate = nullptr, *internal = nullptr;
        PCCERT_CONTEXT context = nullptr;
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown **))(*(void ***)it)[6])(it, &certificate);
        if (SUCCEEDED(hr))
            hr = certificate->lpVtbl->QueryInterface(certificate, &IID_ICertificateInternal, (void **)&internal);
        if (SUCCEEDED(hr))
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, PCCERT_CONTEXT *))(*(void ***)internal)[6])(internal,
                                                                                                  &context);
        if (SUCCEEDED(hr) && !CertAddCertificateContextToStore(store, context, CERT_STORE_ADD_REPLACE_EXISTING,
                                                               nullptr))
            hr = HRESULT_FROM_WIN32(GetLastError());
        if (context)
            CertFreeCertificateContext(context);
        CeRelease(internal);
        CeRelease(certificate);
        if (SUCCEEDED(hr))
            hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, BOOLEAN *))(*(void ***)it)[8])(it, &has);
    }
    CeRelease(it);
    if (FAILED(hr)) {
        if (store)
            CertCloseStore(store, 0);
        return hr;
    }
    *out = store;
    return S_OK;
}

HRESULT CeBuildChain(PCCERT_CONTEXT context, IUnknown *certificates, void **operation)
{
    BUILD *b = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*b));
    if (!b)
        return E_OUTOFMEMORY;
    HRESULT hr = bag_store(certificates, &b->Extra);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, b);
        return hr;
    }
    b->Context = CertDuplicateCertificateContext(context);
    return WrtAsyncRun(&g_build_op, run_build, b, free_build, nullptr, operation);
}
