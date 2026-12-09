#include "certenroll_private.h"

typedef struct CERTIFICATE {
    WRT_AGILE Object;
    PCCERT_CONTEXT Context;
    BOOLEAN HasPrivateKey;
} CERTIFICATE;

static CERTIFICATE *certificate_of(void *iface)
{
    return (CERTIFICATE *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT last_error(void)
{
    DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE build_chain(void *This, IUnknown *certificates, void **operation)
{
    if (!operation)
        return E_INVALIDARG;
    *operation = nullptr;
    return CeBuildChain(certificate_of(This)->Context, certificates, operation);
}

static HRESULT STDMETHODCALLTYPE build_chain_with(void *This, void *certificates, void *parameters, void **operation)
{
    if (operation)
        *operation = nullptr;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE get_serial(void *This, UINT32 *length, BYTE **value)
{
    if (!length || !value)
        return E_INVALIDARG;
    *value = nullptr;
    const CRYPT_INTEGER_BLOB *serial = &certificate_of(This)->Context->pCertInfo->SerialNumber;
    return CeArray(serial->pbData, serial->cbData, length, value);
}

static HRESULT hash_property(CERTIFICATE *c, DWORD property, UINT32 *length, BYTE **value)
{
    BYTE hash[32];
    DWORD size = sizeof(hash);
    if (!CertGetCertificateContextProperty(c->Context, property, hash, &size))
        return last_error();
    return CeArray(hash, size, length, value);
}

static HRESULT STDMETHODCALLTYPE get_hash(void *This, UINT32 *length, BYTE **value)
{
    if (!length || !value)
        return E_INVALIDARG;
    *value = nullptr;
    return hash_property(certificate_of(This), CERT_SHA1_HASH_PROP_ID, length, value);
}

/* measured on windows 11: SHA256 is the one algorithm taken, in any case, the others are NTE_NOT_SUPPORTED. */
static HRESULT STDMETHODCALLTYPE get_hash_with(void *This, HSTRING algorithm, UINT32 *length, BYTE **value)
{
    if (!length || !value)
        return E_INVALIDARG;
    *value = nullptr;
    *length = 0;
    const WCHAR *name = WindowsGetStringRawBuffer(algorithm, nullptr);
    if (!name || _wcsicmp(name, L"SHA256"))
        return NTE_NOT_SUPPORTED;
    return hash_property(certificate_of(This), CERT_SHA256_HASH_PROP_ID, length, value);
}

static HRESULT STDMETHODCALLTYPE get_blob(void *This, IUnknown **value)
{
    if (!value)
        return E_INVALIDARG;
    PCCERT_CONTEXT context = certificate_of(This)->Context;
    return CeBuffer(context->pbCertEncoded, context->cbCertEncoded, value);
}

/* the simple display name, CERT_NAME_SIMPLE_DISPLAY_TYPE, of the subject or the issuer. */
static HRESULT name_of(CERTIFICATE *c, DWORD flags, HSTRING *value)
{
    *value = nullptr;
    DWORD chars = CertGetNameStringW(c->Context, CERT_NAME_SIMPLE_DISPLAY_TYPE, flags, nullptr, nullptr, 0);
    WCHAR *text = chars ? LocalAlloc(0, chars * sizeof(WCHAR)) : nullptr;
    if (!chars)
        return last_error();
    if (!text)
        return E_OUTOFMEMORY;
    HRESULT hr = CertGetNameStringW(c->Context, CERT_NAME_SIMPLE_DISPLAY_TYPE, flags, nullptr, text, chars)
                     ? CeString(text, value)
                     : last_error();
    LocalFree(text);
    return hr;
}

static HRESULT STDMETHODCALLTYPE get_subject(void *This, HSTRING *value)
{
    if (!value)
        return E_INVALIDARG;
    return name_of(certificate_of(This), 0, value);
}

static HRESULT STDMETHODCALLTYPE get_issuer(void *This, HSTRING *value)
{
    if (!value)
        return E_INVALIDARG;
    return name_of(certificate_of(This), CERT_NAME_ISSUER_FLAG, value);
}

static BOOL has_key(CERTIFICATE *c)
{
    DWORD size = 0;
    return CertGetCertificateContextProperty(c->Context, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &size);
}

/* windows remembers a key once it has seen one. */
static HRESULT STDMETHODCALLTYPE get_has_private_key(void *This, BOOLEAN *value)
{
    if (!value)
        return E_INVALIDARG;
    CERTIFICATE *c = certificate_of(This);
    if (has_key(c))
        c->HasPrivateKey = TRUE;
    *value = c->HasPrivateKey;
    return S_OK;
}

/* a key that asks its user before each use is strongly protected; without a key there is nothing to tell. */
static HRESULT STDMETHODCALLTYPE get_strongly_protected(void *This, BOOLEAN *value)
{
    if (!value)
        return E_INVALIDARG;
    *value = FALSE;
    return has_key(certificate_of(This)) ? S_OK : CRYPT_E_NOT_FOUND;
}

static HRESULT STDMETHODCALLTYPE get_valid_from(void *This, INT64 *value)
{
    if (!value)
        return E_INVALIDARG;
    FILETIME t = certificate_of(This)->Context->pCertInfo->NotBefore;
    *value = (INT64)(((UINT64)t.dwHighDateTime << 32) | t.dwLowDateTime);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_valid_to(void *This, INT64 *value)
{
    if (!value)
        return E_INVALIDARG;
    FILETIME t = certificate_of(This)->Context->pCertInfo->NotAfter;
    *value = (INT64)(((UINT64)t.dwHighDateTime << 32) | t.dwLowDateTime);
    return S_OK;
}

/* the usages of the extension, or else those of the property. */
static HRESULT STDMETHODCALLTYPE get_usages(void *This, void **value)
{
    if (!value)
        return E_INVALIDARG;
    *value = nullptr;
    PCCERT_CONTEXT context = certificate_of(This)->Context;
    static const DWORD sources[] = {CERT_FIND_EXT_ONLY_ENHKEY_USAGE_FLAG, CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG};
    CERT_ENHKEY_USAGE *usage = nullptr;
    for (int i = 0; i < 2 && !usage; i++) {
        DWORD size = 0;
        if (!CertGetEnhancedKeyUsage(context, sources[i], nullptr, &size))
            continue;
        usage = LocalAlloc(0, size);
        if (usage && !CertGetEnhancedKeyUsage(context, sources[i], usage, &size)) {
            LocalFree(usage);
            usage = nullptr;
        }
    }
    UINT32 count = usage ? usage->cUsageIdentifier : 0;
    WCHAR **names = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (count ? count : 1) * sizeof(WCHAR *));
    HRESULT hr = names ? S_OK : E_OUTOFMEMORY;
    for (UINT32 i = 0; i < count && SUCCEEDED(hr); i++) {
        const char *oid = usage->rgpszUsageIdentifier[i];
        int chars = MultiByteToWideChar(CP_ACP, 0, oid, -1, nullptr, 0);
        names[i] = HeapAlloc(GetProcessHeap(), 0, (chars ? chars : 1) * sizeof(WCHAR));
        if (!names[i])
            hr = E_OUTOFMEMORY;
        else if (!MultiByteToWideChar(CP_ACP, 0, oid, -1, names[i], chars))
            names[i][0] = 0;
    }
    if (SUCCEEDED(hr))
        hr = CeStringViewNew((const WCHAR *const *)names, count, value);
    CeStringsFreeItems(names, count);
    LocalFree(usage);
    return hr;
}

static HRESULT STDMETHODCALLTYPE put_friendly_name(void *This, HSTRING value)
{
    UINT32 length = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(value, &length);
    CRYPT_DATA_BLOB blob = {length * sizeof(WCHAR), (BYTE *)text};
    CertSetCertificateContextProperty(certificate_of(This)->Context, CERT_FRIENDLY_NAME_PROP_ID, 0, &blob);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_friendly_name(void *This, HSTRING *value)
{
    if (!value)
        return E_INVALIDARG;
    *value = nullptr;
    WCHAR text[260] = {0};
    DWORD size = sizeof(text) - sizeof(WCHAR);
    if (!CertGetCertificateContextProperty(certificate_of(This)->Context, CERT_FRIENDLY_NAME_PROP_ID, text, &size)) {
        HRESULT hr = last_error();
        if (hr != CRYPT_E_NOT_FOUND)
            return hr;
        text[0] = 0;
    }
    return CeString(text, value);
}

/* ------------------------------------------------------------------ ICertificate2 */

/* a key of a smart card or of the platform crypto provider is bound to a device. */
static HRESULT STDMETHODCALLTYPE get_device_bound(void *This, BOOLEAN *value)
{
    if (!value)
        return E_INVALIDARG;
    *value = FALSE;
    PCCERT_CONTEXT context = certificate_of(This)->Context;
    DWORD size = 0;
    if (!CertGetCertificateContextProperty(context, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &size)) {
        HRESULT hr = last_error();
        return hr == CRYPT_E_NOT_FOUND ? S_OK : hr;
    }
    CRYPT_KEY_PROV_INFO *info = LocalAlloc(0, size);
    if (!info)
        return E_OUTOFMEMORY;
    HRESULT hr = CertGetCertificateContextProperty(context, CERT_KEY_PROV_INFO_PROP_ID, info, &size) ? S_OK
                                                                                                   : last_error();
    if (SUCCEEDED(hr) && info->pwszProvName)
        *value = !_wcsicmp(info->pwszProvName, L"Microsoft Platform Crypto Provider") ||
                 !_wcsicmp(info->pwszProvName, L"Microsoft Smart Card Key Storage Provider") ||
                 !_wcsicmp(info->pwszProvName, L"Microsoft Base Smart Card Crypto Provider");
    LocalFree(info);
    return hr;
}

static HRESULT STDMETHODCALLTYPE get_key_usages(void *This, void **value)
{
    if (!value)
        return E_INVALIDARG;
    *value = nullptr;
    BYTE bits[2] = {0};
    if (!CertGetIntendedKeyUsage(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, certificate_of(This)->Context->pCertInfo,
                                 bits, sizeof(bits)))
        return S_OK;
    return CeKeyUsagesNew(bits[0], value);
}

static HRESULT oid_name(const char *oid, DWORD group, HSTRING *value)
{
    *value = nullptr;
    PCCRYPT_OID_INFO info = CryptFindOIDInfo(CRYPT_OID_INFO_OID_KEY, (void *)oid, group);
    if (!info)
        return CRYPT_E_NOT_FOUND;
    return CeString(info->pwszName, value);
}

static HRESULT STDMETHODCALLTYPE get_key_algorithm(void *This, HSTRING *value)
{
    if (!value)
        return E_INVALIDARG;
    return oid_name(certificate_of(This)->Context->pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId,
                    CRYPT_PUBKEY_ALG_OID_GROUP_ID, value);
}

static HRESULT STDMETHODCALLTYPE get_signature_algorithm(void *This, HSTRING *value)
{
    if (!value)
        return E_INVALIDARG;
    return oid_name(certificate_of(This)->Context->pCertInfo->SignatureAlgorithm.pszObjId,
                    CRYPT_SIGN_ALG_OID_GROUP_ID, value);
}

/* what follows the slash of CERT_SIGN_HASH_CNG_ALG_PROP_ID, "RSA/SHA256". */
static HRESULT STDMETHODCALLTYPE get_signature_hash(void *This, HSTRING *value)
{
    if (!value)
        return E_INVALIDARG;
    *value = nullptr;
    WCHAR text[260] = {0};
    DWORD size = sizeof(text) - sizeof(WCHAR);
    if (!CertGetCertificateContextProperty(certificate_of(This)->Context, CERT_SIGN_HASH_CNG_ALG_PROP_ID, text,
                                           &size)) {
        HRESULT hr = last_error();
        if (hr != CRYPT_E_NOT_FOUND)
            return hr;
    }
    WCHAR *slash = wcsrchr(text, '/');
    return slash ? CeString(slash + 1, value) : CRYPT_E_NOT_FOUND;
}

static HRESULT STDMETHODCALLTYPE get_alt_names(void *This, void **value)
{
    if (!value)
        return E_INVALIDARG;
    *value = nullptr;
    const CERT_INFO *info = certificate_of(This)->Context->pCertInfo;
    PCERT_EXTENSION extension = CertFindExtension(szOID_SUBJECT_ALT_NAME2, info->cExtension, info->rgExtension);
    if (!extension)
        return S_OK;
    CERT_ALT_NAME_INFO *names = nullptr;
    DWORD size = 0;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, X509_ALTERNATE_NAME, extension->Value.pbData, extension->Value.cbData,
                             CRYPT_DECODE_ALLOC_FLAG, nullptr, &names, &size))
        return last_error();
    HRESULT hr = CeAltNamesNew(names, value);
    LocalFree(names);
    return hr;
}

/* ------------------------------------------------------------------ ICertificate3 */

/* a certificate made from its bytes is in no store. */
static HRESULT STDMETHODCALLTYPE get_per_user(void *This, BOOLEAN *value)
{
    if (!value)
        return E_INVALIDARG;
    *value = FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_store_name(void *This, HSTRING *value)
{
    if (!value)
        return E_INVALIDARG;
    *value = nullptr;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_provider(void *This, HSTRING *value)
{
    if (!value)
        return E_INVALIDARG;
    *value = nullptr;
    PCCERT_CONTEXT context = certificate_of(This)->Context;
    DWORD size = 0;
    if (!CertGetCertificateContextProperty(context, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &size))
        return S_OK;
    CRYPT_KEY_PROV_INFO *info = LocalAlloc(0, size);
    HRESULT hr = S_OK;
    if (info && CertGetCertificateContextProperty(context, CERT_KEY_PROV_INFO_PROP_ID, info, &size))
        hr = CeString(info->pwszProvName, value);
    LocalFree(info);
    return hr;
}

static const void *const g_certificate_vtbl[] = {
    WRT_SLOTS_INSPECTABLE, build_chain,      build_chain_with,       get_serial,       get_hash,
    get_hash_with,         get_blob,         get_subject,            get_issuer,       get_has_private_key,
    get_strongly_protected, get_valid_from,  get_valid_to,           get_usages,       put_friendly_name,
    get_friendly_name};
static const void *const g_certificate2_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_device_bound,        get_key_usages,
                                                  get_key_algorithm,     get_signature_algorithm, get_signature_hash,
                                                  get_alt_names};
static const void *const g_certificate3_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_per_user, get_store_name, get_provider};

/* ICertificateInternal: the context, a reference of its own. */
static HRESULT STDMETHODCALLTYPE get_context(void *This, PCCERT_CONTEXT *value)
{
    if (!value)
        return E_INVALIDARG;
    PCCERT_CONTEXT context = certificate_of(This)->Context;
    *value = context ? CertDuplicateCertificateContext(context) : nullptr;
    return context ? S_OK : CRYPT_E_NOT_FOUND;
}

/* ICertificateInternal2: the context with its properties, serialized as a store element, CoTaskMemAlloc'd. */
static HRESULT STDMETHODCALLTYPE get_serialized(void *This, UINT32 *length, BYTE **value)
{
    if (!value)
        return E_INVALIDARG;
    *value = nullptr;
    PCCERT_CONTEXT context = certificate_of(This)->Context;
    DWORD size = 0;
    if (!CertSerializeCertificateStoreElement(context, 0, nullptr, &size))
        return last_error();
    BYTE *data = CoTaskMemAlloc(size);
    if (!data)
        return E_OUTOFMEMORY;
    if (!CertSerializeCertificateStoreElement(context, 0, data, &size)) {
        HRESULT hr = last_error();
        CoTaskMemFree(data);
        return hr;
    }
    *length = size;
    *value = data;
    return S_OK;
}

static const void *const g_internal_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_context};
static const void *const g_internal2_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_serialized};

static void certificate_destroy(WRT_OBJECT *object)
{
    CERTIFICATE *c = (CERTIFICATE *)object;
    CertFreeCertificateContext(c->Context);
    HeapFree(GetProcessHeap(), 0, c);
}

static const WRT_CLASS g_certificate_class = {L"Windows.Security.Cryptography.Certificates.Certificate",
                                              7,
                                              {&IID_ICertificate, &IID_IWeakReferenceSource, &IID_ICertificate2,
                                               &IID_ICertificate3, &IID_ICertificateInternal,
                                               &IID_ICertificateInternal2, &IID_IInspectable},
                                              0,
                                              certificate_destroy};

HRESULT CeCertificateNew(PCCERT_CONTEXT context, IInspectable **out)
{
    *out = nullptr;
    CERTIFICATE *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_certificate_vtbl, &WrtWeakSourceVtbl, g_certificate2_vtbl, g_certificate3_vtbl,
                             g_internal_vtbl,    g_internal2_vtbl,   g_certificate_vtbl};
    WrtAgileInit(&c->Object, &g_certificate_class, vtables);
    c->Context = context;
    *out = WrtAgileIface(&c->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ the factory */

/*
 * CreateCertificate takes a certificate in binary or base64, or a pkcs7 message of which it keeps the first
 * certificate that is neither self signed nor of an authority, as windows' does with CryptQueryObject.
 */
static HRESULT STDMETHODCALLTYPE create_certificate(void *This, IUnknown *blob, IInspectable **out)
{
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    if (!blob)
        return E_INVALIDARG;
    IBufferByteAccess *access = nullptr;
    BYTE *bytes = nullptr;
    UINT32 length = 0;
    HRESULT hr = blob->lpVtbl->QueryInterface(blob, &IID_IBufferByteAccess, (void **)&access);
    if (SUCCEEDED(hr))
        hr = ((HRESULT(STDMETHODCALLTYPE *)(void *, UINT32 *))(*(void ***)blob)[7])(blob, &length);
    if (SUCCEEDED(hr))
        hr = access->lpVtbl->Buffer(access, &bytes);
    CeRelease(access);
    if (FAILED(hr))
        return hr;
    if (!length)
        return E_INVALIDARG;
    CRYPT_DATA_BLOB data = {length, bytes};
    DWORD content = 0;
    HCERTSTORE store = nullptr;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &data,
                          CERT_QUERY_CONTENT_FLAG_CERT | CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED | (1u << 9), 0xE, 0,
                          nullptr, &content, nullptr, &store, nullptr, nullptr))
        return last_error();
    PCCERT_CONTEXT context = nullptr;
    if (content == CERT_QUERY_CONTENT_CERT) {
        context = CertEnumCertificatesInStore(store, nullptr);
    } else {
        for (PCCERT_CONTEXT c = nullptr; (c = CertEnumCertificatesInStore(store, c));) {
            BOOL self_signed = CertCompareCertificateName(X509_ASN_ENCODING, &c->pCertInfo->Subject,
                                                          &c->pCertInfo->Issuer);
            CERT_EXTENSION *basic = CertFindExtension(szOID_BASIC_CONSTRAINTS2, c->pCertInfo->cExtension,
                                                      c->pCertInfo->rgExtension);
            CERT_BASIC_CONSTRAINTS2_INFO constraints = {0};
            DWORD size = sizeof(constraints);
            BOOL authority = basic && CryptDecodeObjectEx(X509_ASN_ENCODING, X509_BASIC_CONSTRAINTS2,
                                                          basic->Value.pbData, basic->Value.cbData, 0, nullptr,
                                                          &constraints, &size) &&
                             constraints.fCA;
            if (!self_signed && !authority) {
                context = CertDuplicateCertificateContext(c);
                CertFreeCertificateContext(c);
                break;
            }
        }
    }
    CertCloseStore(store, 0);
    if (!context)
        return CRYPT_E_NOT_FOUND;
    return CeCertificateNew(context, out);
}

static HRESULT STDMETHODCALLTYPE factory_activate(void *This, IInspectable **out)
{
    if (out)
        *out = nullptr;
    return E_NOTIMPL;
}

static const void *const g_factory_activation_vtbl[] = {WRT_SLOTS_INSPECTABLE, factory_activate};
static const void *const g_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, create_certificate};

static void factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_factory_class = {nullptr, 2, {&IID_IActivationFactory, &IID_ICertificateFactory}, 0,
                                          factory_destroy};

HRESULT CeCertificateFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_factory_activation_vtbl, g_factory_vtbl};
    WrtAgileInit(f, &g_factory_class, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}
