/*
 * HttpTransportInformation: what the request message tells of the secure connection it was sent over, filled when the
 * request is being sent, as HttpTransportInformationImpl::Update and CertificateHelper::ParseCertificateInformation of
 * windows do it from the chain of the server.
 */
#include "windows_web_http_private.h"
#include <mime/win32/wincrypt.h>
#include <rtl.h>

MIME_DEFINE_GUID(IID_ICertificateFactory_, 0x17B4221C, 0x4BAF, 0x44A2, 0x96, 0x08, 0x04, 0xFB, 0x62, 0xB1, 0x69, 0x42);

typedef struct TRANSPORT {
    WRT_AGILE Object;
    SRWLOCK Lock;
    INT32 Severity;
    IUnknown *Certificate;
    INT32 Errors[16];
    UINT32 ErrorCount;
    IUnknown **Intermediates;
    UINT32 IntermediateCount;
} TRANSPORT;

static TRANSPORT *transport_of(void *iface)
{
    return (TRANSPORT *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE transport_certificate(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    TRANSPORT *t = transport_of(This);
    AcquireSRWLockShared(&t->Lock);
    *out = t->Certificate;
    HttpAddRef(*out);
    ReleaseSRWLockShared(&t->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE transport_severity(void *This, INT32 *out)
{
    if (!out)
        return E_POINTER;
    TRANSPORT *t = transport_of(This);
    AcquireSRWLockShared(&t->Lock);
    *out = t->Severity;
    ReleaseSRWLockShared(&t->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE transport_errors(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    TRANSPORT *t = transport_of(This);
    INT32 errors[16];
    AcquireSRWLockShared(&t->Lock);
    UINT32 count = t->ErrorCount;
    memcpy(errors, t->Errors, count * sizeof(INT32));
    ReleaseSRWLockShared(&t->Lock);
    return HttpEnumVectorNew(&HttpChainValidationResults, TRUE, errors, count, out);
}

static HRESULT STDMETHODCALLTYPE transport_intermediates(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    TRANSPORT *t = transport_of(This);
    AcquireSRWLockShared(&t->Lock);
    HRESULT hr = HttpCertificateViewNew(t->Intermediates, t->IntermediateCount, out);
    ReleaseSRWLockShared(&t->Lock);
    return hr;
}

static const WCHAR *const g_results[] = {L"Success",
                                         L"Untrusted",
                                         L"Revoked",
                                         L"Expired",
                                         L"IncompleteChain",
                                         L"InvalidSignature",
                                         L"WrongUsage",
                                         L"InvalidName",
                                         L"InvalidCertificateAuthorityPolicy",
                                         L"BasicConstraintsError",
                                         L"UnknownCriticalExtension",
                                         L"RevocationInformationMissing",
                                         L"RevocationFailure",
                                         L"OtherErrors"};

typedef struct TEXT {
    WCHAR *Data;
    SIZE_T Length, Capacity;
    BOOL Failed;
} TEXT;

static void append(TEXT *t, const WCHAR *s, SIZE_T n)
{
    if (t->Failed)
        return;
    if (t->Length + n + 1 > t->Capacity) {
        SIZE_T capacity = (t->Length + n + 1) * 2;
        WCHAR *grown = t->Data ? HeapReAlloc(GetProcessHeap(), 0, t->Data, capacity * sizeof(WCHAR))
                               : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(WCHAR));
        if (!grown) {
            t->Failed = TRUE;
            return;
        }
        t->Data = grown;
        t->Capacity = capacity;
    }
    memcpy(t->Data + t->Length, s, n * sizeof(WCHAR));
    t->Length += n;
}

static void append_text(TEXT *t, const WCHAR *s)
{
    append(t, s, wcslen(s));
}

/* the subject of a certificate, slot 12 of ICertificate. */
static void append_subject(TEXT *t, IUnknown *certificate)
{
    HSTRING subject = nullptr;
    if (SUCCEEDED(((HRESULT(STDMETHODCALLTYPE *)(void *, HSTRING *))SLOT(certificate, 12))(certificate, &subject))) {
        UINT32 n = 0;
        const WCHAR *s = WindowsGetStringRawBuffer(subject, &n);
        append(t, s, n);
    }
    WindowsDeleteString(subject);
}

/* CertificateHelper::StringifyCertificateInformation. */
static HRESULT STDMETHODCALLTYPE transport_to_string(void *This, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    TRANSPORT *t = transport_of(This);
    TEXT text = {0};
    AcquireSRWLockShared(&t->Lock);
    append_text(&text, L"ServerCertificate: '");
    if (t->Certificate)
        append_subject(&text, t->Certificate);
    else
        append_text(&text, L"<null>");
    append_text(&text, L"', ServerCertificateErrorSeverity: ");
    WCHAR number[12];
    if (t->Severity == 0)
        append_text(&text, L"None");
    else if (t->Severity == 1)
        append_text(&text, L"Ignorable");
    else if (t->Severity == 2)
        append_text(&text, L"Fatal");
    else {
        _snwprintf(number, RTL_NUMBER_OF(number), L"%u", (UINT32)t->Severity);
        append_text(&text, number);
    }
    append_text(&text, L", ServerCertificateErrors:\r\n{\r\n");
    for (UINT32 i = 0; i < t->ErrorCount; i++) {
        append_text(&text, L"  ");
        if (t->Errors[i] >= 0 && t->Errors[i] < (INT32)RTL_NUMBER_OF(g_results)) {
            append_text(&text, g_results[t->Errors[i]]);
        } else {
            _snwprintf(number, RTL_NUMBER_OF(number), L"%u", (UINT32)t->Errors[i]);
            append_text(&text, number);
        }
        append_text(&text, L"\r\n");
    }
    append_text(&text, L"}, ServerIntermediateCertificates:\r\n{\r\n");
    for (UINT32 i = 0; i < t->IntermediateCount; i++) {
        append_subject(&text, t->Intermediates[i]);
        append_text(&text, L"\r\n");
    }
    append_text(&text, L"}");
    ReleaseSRWLockShared(&t->Lock);
    HRESULT hr = text.Failed ? E_OUTOFMEMORY : HttpString(text.Data, text.Length, out);
    HeapFree(GetProcessHeap(), 0, text.Data);
    return hr;
}

static const void *const g_transport_vtbl[] = {WRT_SLOTS_INSPECTABLE, transport_certificate, transport_severity,
                                               transport_errors, transport_intermediates};
static const void *const g_transport_string_vtbl[] = {WRT_SLOTS_INSPECTABLE, transport_to_string};

static void clear(TRANSPORT *t, IUnknown **certificate, IUnknown ***intermediates, UINT32 *count)
{
    *certificate = t->Certificate;
    *intermediates = t->Intermediates;
    *count = t->IntermediateCount;
    t->Certificate = nullptr;
    t->Intermediates = nullptr;
    t->IntermediateCount = t->ErrorCount = 0;
    t->Severity = 0;
}

static void release_all(IUnknown *certificate, IUnknown **intermediates, UINT32 count)
{
    HttpRelease(certificate);
    for (UINT32 i = 0; i < count; i++)
        HttpRelease(intermediates[i]);
    HeapFree(GetProcessHeap(), 0, intermediates);
}

static void transport_destroy(WRT_OBJECT *object)
{
    TRANSPORT *t = (TRANSPORT *)object;
    IUnknown *certificate, **intermediates;
    UINT32 count;
    clear(t, &certificate, &intermediates, &count);
    release_all(certificate, intermediates, count);
    HeapFree(GetProcessHeap(), 0, t);
}

static const WRT_CLASS g_transport_class = {L"Windows.Web.Http.HttpTransportInformation",
                                            3,
                                            {&IID_IHttpTransportInformation, &IID_IWeakReferenceSource,
                                             &IID_IWrtStringable},
                                            0,
                                            transport_destroy};

HRESULT HttpTransportNew(IUnknown **out)
{
    *out = nullptr;
    TRANSPORT *t = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*t));
    if (!t)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_transport_vtbl, &WrtWeakSourceVtbl, g_transport_string_vtbl};
    WrtAgileInit(&t->Object, &g_transport_class, vtables);
    InitializeSRWLock(&t->Lock);
    *out = (IUnknown *)WrtAgileIface(&t->Object);
    return S_OK;
}

/* a Certificate of certenroll made from the bytes of a context, as windows' makes it through the factory. */
static HRESULT make_certificate(PCCERT_CONTEXT context, IUnknown **out)
{
    static const WCHAR name[] = L"Windows.Security.Cryptography.Certificates.Certificate";
    *out = nullptr;
    HSTRING_HEADER header;
    HSTRING class_id;
    void *factory = nullptr;
    HRESULT hr = WindowsCreateStringReference(name, RTL_NUMBER_OF(name) - 1, &header, &class_id);
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(class_id, &IID_ICertificateFactory_, &factory);
    IUnknown *buffer = nullptr;
    if (SUCCEEDED(hr))
        hr = HttpNewBuffer(context->pbCertEncoded, context->cbCertEncoded, &buffer);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, IUnknown *, IUnknown **))SLOT(factory, 6))(factory, buffer, out);
    HttpRelease(buffer);
    HttpRelease(factory);
    return hr;
}

/*
 * the error of CertVerifyCertificateChainPolicy as a ChainValidationResult, its severity, and what to ignore so the
 * next round finds the next error: the policy flags and the checks of the SSL policy.
 */
static INT32 map_error(DWORD error, INT32 *severity, DWORD *policy_flags, DWORD *checks)
{
    *policy_flags = *checks = 0;
    *severity = 1;
    switch (error) {
    case CERT_E_UNTRUSTEDCA:
    case CERT_E_UNTRUSTEDROOT:
        *policy_flags = CERT_CHAIN_POLICY_ALLOW_UNKNOWN_CA_FLAG;
        *checks = SECURITY_FLAG_IGNORE_UNKNOWN_CA;
        return 1;
    case CERT_E_CHAINING:
        *policy_flags = CERT_CHAIN_POLICY_ALLOW_UNKNOWN_CA_FLAG;
        return 4;
    case CERT_E_EXPIRED:
    case CERT_E_VALIDITYPERIODNESTING:
        *policy_flags = CERT_CHAIN_POLICY_IGNORE_NOT_TIME_VALID_FLAG | CERT_CHAIN_POLICY_IGNORE_CTL_NOT_TIME_VALID_FLAG;
        *checks = SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
        return 3;
    case CERT_E_ROLE:
    case CERT_E_PURPOSE:
    case CERT_E_WRONG_USAGE:
        *policy_flags = CERT_CHAIN_POLICY_IGNORE_WRONG_USAGE_FLAG;
        *checks = SECURITY_FLAG_IGNORE_WRONG_USAGE;
        return 6;
    case CERT_E_CN_NO_MATCH:
    case CERT_E_INVALID_NAME:
        *policy_flags = CERT_CHAIN_POLICY_IGNORE_INVALID_NAME_FLAG;
        *checks = SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
        return 7;
    case CRYPT_E_NO_REVOCATION_DLL:
    case CRYPT_E_NO_REVOCATION_CHECK:
        *policy_flags = CERT_CHAIN_POLICY_IGNORE_ALL_REV_UNKNOWN_FLAGS;
        return 11;
    case CRYPT_E_REVOCATION_OFFLINE:
    case CERT_E_REVOCATION_FAILURE:
        *policy_flags = CERT_CHAIN_POLICY_IGNORE_ALL_REV_UNKNOWN_FLAGS;
        return 12;
    }
    *severity = 2;
    switch (error) {
    case TRUST_E_BASIC_CONSTRAINTS:
        return 9;
    case CRYPT_E_REVOKED:
    case 0x800B0111: /* TRUST_E_EXPLICIT_DISTRUST */
        return 2;
    case 0x80096004: /* TRUST_E_CERT_SIGNATURE */
        return 5;
    case CERT_E_CRITICAL:
        return 10;
    case 0x800B0113: /* CERT_E_INVALID_POLICY */
        return 8;
    }
    return 13;
}

void HttpTransportUpdate(IUnknown *transport, HINTERNET request, const WCHAR *url)
{
    TRANSPORT *t = transport_of(transport);
    IUnknown *old_certificate, **old_intermediates;
    UINT32 old_count;
    AcquireSRWLockExclusive(&t->Lock);
    clear(t, &old_certificate, &old_intermediates, &old_count);
    ReleaseSRWLockExclusive(&t->Lock);
    release_all(old_certificate, old_intermediates, old_count);
    URL_COMPONENTSW parts = {sizeof(parts)};
    parts.dwHostNameLength = 1;
    if (!url || !InternetCrackUrlW(url, 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
        return;
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    DWORD size = sizeof(chain);
    if (!InternetQueryOptionW(request, INTERNET_OPTION_SERVER_CERT_CHAIN_CONTEXT, &chain, &size) || !chain)
        return;
    if (!chain->cChain || !chain->rgpChain[0]->cElement) {
        CertFreeCertificateChain(chain);
        return;
    }
    WCHAR host[256];
    SIZE_T host_length = parts.dwHostNameLength < RTL_NUMBER_OF(host) ? parts.dwHostNameLength : RTL_NUMBER_OF(host) - 1;
    memcpy(host, parts.lpszHostName, host_length * sizeof(WCHAR));
    host[host_length] = 0;

    /* each round of the policy finds one error, which is set aside for the next round unless it is fatal. */
    INT32 severity = 0, errors[16];
    UINT32 error_count = 0;
    HTTPSPolicyCallbackData ssl = {{sizeof(ssl)}, AUTHTYPE_SERVER, 0, host};
    CERT_CHAIN_POLICY_PARA para = {sizeof(para), 0, &ssl};
    CERT_CHAIN_POLICY_STATUS status = {sizeof(status)};
    DWORD last = 0;
    for (;;) {
        BOOL verified = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &para, &status);
        if (verified && !status.dwError)
            break;
        if (!verified || status.dwError == last) {
            severity = 2;
            if (error_count < RTL_NUMBER_OF(errors))
                memmove(errors + 1, errors, error_count++ * sizeof(INT32));
            errors[0] = 13;
            break;
        }
        last = status.dwError;
        INT32 level;
        DWORD policy_flags, checks;
        INT32 result = map_error(status.dwError, &level, &policy_flags, &checks);
        /* windows puts each error it finds at the front. */
        if (error_count < RTL_NUMBER_OF(errors)) {
            memmove(errors + 1, errors, error_count * sizeof(INT32));
            errors[0] = result;
            error_count++;
        }
        if (level > severity)
            severity = level;
        if (level == 2)
            break;
        para.dwFlags |= policy_flags;
        ssl.fdwChecks |= checks;
    }

    /* the end certificate, and every other element of the first chain, its root included. */
    const CERT_SIMPLE_CHAIN *simple = chain->rgpChain[0];
    IUnknown *certificate = nullptr, **intermediates = nullptr;
    UINT32 count = 0;
    if (FAILED(make_certificate(simple->rgpElement[0]->pCertContext, &certificate))) {
        CertFreeCertificateChain(chain);
        return;
    }
    if (simple->cElement > 1)
        intermediates = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (simple->cElement - 1) * sizeof(IUnknown *));
    for (DWORD i = 1; intermediates && i < simple->cElement; i++)
        if (SUCCEEDED(make_certificate(simple->rgpElement[i]->pCertContext, &intermediates[count])))
            count++;
    CertFreeCertificateChain(chain);
    AcquireSRWLockExclusive(&t->Lock);
    clear(t, &old_certificate, &old_intermediates, &old_count);
    t->Certificate = certificate;
    t->Intermediates = intermediates;
    t->IntermediateCount = count;
    t->Severity = severity;
    memcpy(t->Errors, errors, error_count * sizeof(INT32));
    t->ErrorCount = error_count;
    ReleaseSRWLockExclusive(&t->Lock);
    release_all(old_certificate, old_intermediates, old_count);
}
