#include "certenroll_private.h"

static HRESULT factory_new(const WRT_CLASS *class, const void *const *vtables, IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    WrtAgileInit(f, class, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}

static void factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

/* ------------------------------------------------------------------ CertificateKeyUsages */

struct KEY_USAGES {
    WRT_AGILE Object;
    BYTE Bits;
};

/* the bits of CertGetIntendedKeyUsage, in the order of the members: encipher only first, digital signature last. */
static const BYTE g_usage_bits[] = {CERT_ENCIPHER_ONLY_KEY_USAGE, CERT_CRL_SIGN_KEY_USAGE,
                                    CERT_KEY_CERT_SIGN_KEY_USAGE, CERT_KEY_AGREEMENT_KEY_USAGE,
                                    CERT_DATA_ENCIPHERMENT_KEY_USAGE, CERT_KEY_ENCIPHERMENT_KEY_USAGE,
                                    CERT_NON_REPUDIATION_KEY_USAGE, CERT_DIGITAL_SIGNATURE_KEY_USAGE};

static HRESULT get_usage(void *This, int n, BOOLEAN *value)
{
    if (!value)
        return E_INVALIDARG;
    *value = (((KEY_USAGES *)((WRT_IFACE *)This)->Owner)->Bits & g_usage_bits[n]) != 0;
    return S_OK;
}

static HRESULT put_usage(void *This, int n, BOOLEAN value)
{
    KEY_USAGES *k = (KEY_USAGES *)((WRT_IFACE *)This)->Owner;
    k->Bits = value ? k->Bits | g_usage_bits[n] : k->Bits & ~g_usage_bits[n];
    return S_OK;
}

#define USAGE(name, n)                                                                                                 \
    static HRESULT STDMETHODCALLTYPE get_##name(void *This, BOOLEAN *value)                                            \
    {                                                                                                                  \
        return get_usage(This, n, value);                                                                              \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE put_##name(void *This, BOOLEAN value)                                             \
    {                                                                                                                  \
        return put_usage(This, n, value);                                                                              \
    }
USAGE(encipher_only, 0)
USAGE(crl_sign, 1)
USAGE(key_certificate_sign, 2)
USAGE(key_agreement, 3)
USAGE(data_encipherment, 4)
USAGE(key_encipherment, 5)
USAGE(non_repudiation, 6)
USAGE(digital_signature, 7)

static const void *const g_usages_vtbl[] = {
    WRT_SLOTS_INSPECTABLE,     get_encipher_only,     put_encipher_only,     get_crl_sign,
    put_crl_sign,              get_key_certificate_sign, put_key_certificate_sign, get_key_agreement,
    put_key_agreement,         get_data_encipherment, put_data_encipherment, get_key_encipherment,
    put_key_encipherment,      get_non_repudiation,   put_non_repudiation,   get_digital_signature,
    put_digital_signature};

/* measured on windows 11: the classes of certenroll list IWeakReferenceSource and IInspectable among their iids. */
static const WRT_CLASS g_usages_class = {L"Windows.Security.Cryptography.Certificates.CertificateKeyUsages",
                                         3,
                                         {&IID_ICertificateKeyUsages, &IID_IWeakReferenceSource, &IID_IInspectable},
                                         0,
                                         factory_destroy};

HRESULT CeKeyUsagesNew(BYTE bits, void **out)
{
    *out = nullptr;
    KEY_USAGES *k = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*k));
    if (!k)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_usages_vtbl, &WrtWeakSourceVtbl, g_usages_vtbl};
    WrtAgileInit(&k->Object, &g_usages_class, vtables);
    k->Bits = bits;
    *out = WrtAgileIface(&k->Object);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE usages_activate(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    return CeKeyUsagesNew(0, (void **)out);
}

static const void *const g_usages_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, usages_activate};
static const WRT_CLASS g_usages_factory = {nullptr, 1, {&IID_IActivationFactory}, 0, factory_destroy};

HRESULT CeKeyUsagesFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_usages_factory_vtbl};
    return factory_new(&g_usages_factory, vtables, out);
}

/* ------------------------------------------------------------------ CertificateExtension */

struct EXTENSION {
    WRT_AGILE Object;
    SRWLOCK Lock;
    HSTRING Oid;
    BOOLEAN Critical;
    BYTE *Value;
    UINT32 Size;
};

static EXTENSION *extension_of(void *iface)
{
    return (EXTENSION *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE extension_get_oid(void *This, HSTRING *value)
{
    if (!value)
        return E_INVALIDARG;
    EXTENSION *e = extension_of(This);
    AcquireSRWLockShared(&e->Lock);
    HRESULT hr = WindowsDuplicateString(e->Oid, value);
    ReleaseSRWLockShared(&e->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE extension_put_oid(void *This, HSTRING value)
{
    EXTENSION *e = extension_of(This);
    HSTRING copy;
    HRESULT hr = WindowsDuplicateString(value, &copy);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&e->Lock);
    HSTRING old = e->Oid;
    e->Oid = copy;
    ReleaseSRWLockExclusive(&e->Lock);
    WindowsDeleteString(old);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE extension_get_critical(void *This, BOOLEAN *value)
{
    if (!value)
        return E_INVALIDARG;
    *value = extension_of(This)->Critical;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE extension_put_critical(void *This, BOOLEAN value)
{
    extension_of(This)->Critical = value;
    return S_OK;
}

static HRESULT set_value(EXTENSION *e, const BYTE *data, UINT32 size)
{
    BYTE *copy = nullptr;
    if (size && !(copy = HeapAlloc(GetProcessHeap(), 0, size)))
        return E_OUTOFMEMORY;
    if (size)
        memcpy(copy, data, size);
    AcquireSRWLockExclusive(&e->Lock);
    BYTE *old = e->Value;
    e->Value = copy;
    e->Size = size;
    ReleaseSRWLockExclusive(&e->Lock);
    HeapFree(GetProcessHeap(), 0, old);
    return S_OK;
}

BOOL WINAPI RoOriginateError(HRESULT error, HSTRING message);

/* CCertificateExtension::EncodeValue: the value written from a string, critical when the string says so. */
static HRESULT STDMETHODCALLTYPE extension_encode(void *This, HSTRING value)
{
    EXTENSION *e = extension_of(This);
    if (!e->Oid) {
        RoOriginateError((HRESULT)0x80040007L, nullptr);
        return (HRESULT)0x80040007L;
    }
    UINT32 length = 0;
    const WCHAR *oid_text = WindowsGetStringRawBuffer(e->Oid, &length);
    char oid[128];
    if (length >= sizeof(oid))
        return E_INVALIDARG;
    for (UINT32 i = 0; i <= length; i++)
        oid[i] = (char)oid_text[i];
    BOOLEAN critical = FALSE;
    BYTE *data = nullptr;
    DWORD size = 0;
    HRESULT hr = CeEncodeExtension(oid, WindowsGetStringRawBuffer(value, nullptr), &critical, &data, &size);
    if (SUCCEEDED(hr))
        hr = set_value(e, data, size);
    LocalFree(data);
    if (FAILED(hr)) {
        RoOriginateError(hr, nullptr);
        return hr;
    }
    if (critical)
        e->Critical = TRUE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE extension_get_value(void *This, UINT32 *length, BYTE **value)
{
    if (!length || !value)
        return E_INVALIDARG;
    EXTENSION *e = extension_of(This);
    AcquireSRWLockShared(&e->Lock);
    HRESULT hr = CeArray(e->Value, e->Size, length, value);
    ReleaseSRWLockShared(&e->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE extension_put_value(void *This, UINT32 length, BYTE *value)
{
    if (length && !value)
        return E_INVALIDARG;
    return set_value(extension_of(This), value, length);
}

static const void *const g_extension_vtbl[] = {WRT_SLOTS_INSPECTABLE,  extension_get_oid,      extension_put_oid,
                                               extension_get_critical, extension_put_critical, extension_encode,
                                               extension_get_value,    extension_put_value};

static void extension_destroy(WRT_OBJECT *object)
{
    EXTENSION *e = (EXTENSION *)object;
    WindowsDeleteString(e->Oid);
    HeapFree(GetProcessHeap(), 0, e->Value);
    HeapFree(GetProcessHeap(), 0, e);
}

static const WRT_CLASS g_extension_class = {L"Windows.Security.Cryptography.Certificates.CertificateExtension",
                                            3,
                                            {&IID_ICertificateExtension, &IID_IWeakReferenceSource, &IID_IInspectable},
                                            0,
                                            extension_destroy};

static HRESULT extension_new(EXTENSION **out)
{
    *out = nullptr;
    EXTENSION *e = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*e));
    if (!e)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_extension_vtbl, &WrtWeakSourceVtbl, g_extension_vtbl};
    WrtAgileInit(&e->Object, &g_extension_class, vtables);
    InitializeSRWLock(&e->Lock);
    *out = e;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE extension_activate(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    EXTENSION *e;
    HRESULT hr = extension_new(&e);
    if (SUCCEEDED(hr))
        *out = WrtAgileIface(&e->Object);
    return hr;
}

static const void *const g_extension_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, extension_activate};

HRESULT CeExtensionFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_extension_factory_vtbl};
    return factory_new(&g_usages_factory, vtables, out);
}

/* ------------------------------------------------------------------ SubjectAlternativeNameInfo */

/* the kinds in the order of the members of ISubjectAlternativeNameInfo. */
enum { NAME_EMAIL, NAME_IP, NAME_URL, NAME_DNS, NAME_DN, NAME_PRINCIPAL, NAME_KINDS };

struct ALT_NAMES {
    WRT_AGILE Object;
    STRINGS *Names[NAME_KINDS];
    EXTENSION *Extension;
    SRWLOCK Lock;
};

static ALT_NAMES *names_of(void *iface)
{
    return (ALT_NAMES *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT view_of(void *This, int kind, void **value)
{
    if (!value)
        return E_INVALIDARG;
    return CeStringsView(names_of(This)->Names[kind], value);
}

static HRESULT vector_of(void *This, int kind, void **value)
{
    if (!value)
        return E_INVALIDARG;
    IInspectable *v = CeStringsIface(names_of(This)->Names[kind]);
    v->lpVtbl->AddRef(v);
    *value = v;
    return S_OK;
}

#define NAMES(name, kind)                                                                                              \
    static HRESULT STDMETHODCALLTYPE get_##name(void *This, void **value)                                              \
    {                                                                                                                  \
        return view_of(This, kind, value);                                                                             \
    }                                                                                                                  \
    static HRESULT STDMETHODCALLTYPE get_##name##s(void *This, void **value)                                           \
    {                                                                                                                  \
        return vector_of(This, kind, value);                                                                           \
    }
NAMES(email, NAME_EMAIL)
NAMES(ip, NAME_IP)
NAMES(url, NAME_URL)
NAMES(dns_name, NAME_DNS)
NAMES(directory, NAME_DN)
NAMES(principal, NAME_PRINCIPAL)

/* an address of four or sixteen bytes from its text, the reverse of ip_text. */
static BOOL ip_bytes(const WCHAR *text, BYTE *out, DWORD *size)
{
    DWORD parts = 0, value = 0;
    BOOL digits = FALSE;
    for (const WCHAR *p = text;; p++) {
        if (*p >= '0' && *p <= '9') {
            value = value * 10 + (*p - '0');
            digits = TRUE;
            if (value > 255)
                break;
        } else if ((*p == '.' || !*p) && digits && parts < 4) {
            out[parts++] = (BYTE)value;
            value = 0;
            digits = FALSE;
            if (!*p) {
                *size = 4;
                return parts == 4;
            }
        } else {
            break;
        }
    }
    USHORT groups[8] = {0};
    int n = 0, gap = -1;
    const WCHAR *p = text;
    if (p[0] == ':' && p[1] == ':') {
        gap = 0;
        p += 2;
    }
    while (*p && n < 8) {
        DWORD group = 0, length = 0;
        while (length < 4 && ((*p >= '0' && *p <= '9') || ((*p | 0x20) >= 'a' && (*p | 0x20) <= 'f'))) {
            group = group * 16 + (*p <= '9' ? *p - '0' : (*p | 0x20) - 'a' + 10);
            p++;
            length++;
        }
        if (!length)
            return FALSE;
        groups[n++] = (USHORT)group;
        if (!*p)
            break;
        if (*p != ':')
            return FALSE;
        p++;
        if (*p == ':') {
            if (gap >= 0)
                return FALSE;
            gap = n;
            p++;
        }
    }
    if (*p || (gap < 0 && n != 8))
        return FALSE;
    USHORT full[8] = {0};
    int tail = gap < 0 ? 0 : n - gap;
    for (int i = 0; i < (gap < 0 ? n : gap); i++)
        full[i] = groups[i];
    for (int i = 0; i < tail; i++)
        full[8 - tail + i] = groups[gap + i];
    for (int i = 0; i < 8; i++) {
        out[2 * i] = (BYTE)(full[i] >> 8);
        out[2 * i + 1] = (BYTE)full[i];
    }
    *size = 16;
    return TRUE;
}

/* the entries of every kind, in the order windows' encoder takes them: email, dns, directory, url, ip, principal. */
static HRESULT encode_names(ALT_NAMES *a, BYTE **out, DWORD *size)
{
    static const struct {
        int Kind;
        DWORD Choice;
    } order[] = {{NAME_EMAIL, CERT_ALT_NAME_RFC822_NAME}, {NAME_DNS, CERT_ALT_NAME_DNS_NAME},
                 {NAME_DN, CERT_ALT_NAME_DIRECTORY_NAME},  {NAME_URL, CERT_ALT_NAME_URL},
                 {NAME_IP, CERT_ALT_NAME_IP_ADDRESS},      {NAME_PRINCIPAL, CERT_ALT_NAME_OTHER_NAME}};
    WCHAR **items[NAME_KINDS] = {0};
    UINT32 counts[NAME_KINDS] = {0}, total = 0;
    HRESULT hr = S_OK;
    for (int i = 0; i < NAME_KINDS && SUCCEEDED(hr); i++) {
        hr = CeStringsItems(a->Names[i], &items[i], &counts[i]);
        total += counts[i];
    }
    CERT_ALT_NAME_ENTRY *entries = SUCCEEDED(hr) ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                             (total ? total : 1) * sizeof(*entries))
                                                 : nullptr;
    /* the blobs each entry points to: names, addresses, the principal names and their values. */
    BYTE **blobs = entries ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (total ? total : 1) * sizeof(BYTE *)) : nullptr;
    CERT_OTHER_NAME *others = blobs ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                (total ? total : 1) * sizeof(*others))
                                    : nullptr;
    if (SUCCEEDED(hr) && !others)
        hr = E_OUTOFMEMORY;
    UINT32 n = 0;
    for (int k = 0; k < (int)RTL_NUMBER_OF(order) && SUCCEEDED(hr); k++) {
        int kind = order[k].Kind;
        for (UINT32 i = 0; i < counts[kind] && SUCCEEDED(hr); i++, n++) {
            CERT_ALT_NAME_ENTRY *e = &entries[n];
            WCHAR *text = items[kind][i];
            e->dwAltNameChoice = order[k].Choice;
            if (kind == NAME_EMAIL || kind == NAME_DNS || kind == NAME_URL) {
                e->pwszRfc822Name = text;
            } else if (kind == NAME_DN) {
                DWORD bytes = 0;
                if (!CertStrToNameW(X509_ASN_ENCODING, text, CERT_X500_NAME_STR | CERT_NAME_STR_REVERSE_FLAG, nullptr,
                                    nullptr, &bytes, nullptr) ||
                    !(blobs[n] = HeapAlloc(GetProcessHeap(), 0, bytes)) ||
                    !CertStrToNameW(X509_ASN_ENCODING, text, CERT_X500_NAME_STR | CERT_NAME_STR_REVERSE_FLAG, nullptr,
                                    blobs[n], &bytes, nullptr))
                    hr = E_INVALIDARG;
                e->DirectoryName.pbData = blobs[n];
                e->DirectoryName.cbData = bytes;
            } else if (kind == NAME_IP) {
                DWORD bytes = 0;
                if (!(blobs[n] = HeapAlloc(GetProcessHeap(), 0, 16)) || !ip_bytes(text, blobs[n], &bytes))
                    hr = E_INVALIDARG;
                e->IPAddress.pbData = blobs[n];
                e->IPAddress.cbData = bytes;
            } else {
                CERT_NAME_VALUE value = {CERT_RDN_UTF8_STRING, {(DWORD)(wcslen(text) * sizeof(WCHAR)), (BYTE *)text}};
                DWORD bytes = 0;
                if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_UNICODE_ANY_STRING, &value, CRYPT_ENCODE_ALLOC_FLAG,
                                         nullptr, &blobs[n], &bytes))
                    hr = E_INVALIDARG;
                others[n].pszObjId = (LPSTR) "1.3.6.1.4.1.311.20.2.3";
                others[n].Value.pbData = blobs[n];
                others[n].Value.cbData = bytes;
                e->pOtherName = &others[n];
            }
        }
    }
    if (SUCCEEDED(hr)) {
        CERT_ALT_NAME_INFO info = {total, entries};
        if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_ALTERNATE_NAME, &info, CRYPT_ENCODE_ALLOC_FLAG, nullptr, out,
                                 size))
            hr = HRESULT_FROM_WIN32(GetLastError());
    }
    for (UINT32 i = 0; blobs && i < total; i++) {
        if (entries[i].dwAltNameChoice == CERT_ALT_NAME_OTHER_NAME)
            LocalFree(blobs[i]);
        else
            HeapFree(GetProcessHeap(), 0, blobs[i]);
    }
    HeapFree(GetProcessHeap(), 0, others);
    HeapFree(GetProcessHeap(), 0, blobs);
    HeapFree(GetProcessHeap(), 0, entries);
    for (int i = 0; i < NAME_KINDS; i++)
        CeStringsFreeItems(items[i], counts[i]);
    return hr;
}

/*
 * the extension of the names, one object for the life of the info: subject alternative names, not critical, its value
 * encoded again from the names each time it is asked for.
 */
static HRESULT STDMETHODCALLTYPE get_extension(void *This, void **value)
{
    if (!value)
        return E_INVALIDARG;
    *value = nullptr;
    ALT_NAMES *a = names_of(This);
    AcquireSRWLockExclusive(&a->Lock);
    HRESULT hr = S_OK;
    if (!a->Extension) {
        EXTENSION *e;
        hr = extension_new(&e);
        if (SUCCEEDED(hr))
            hr = WindowsCreateString(L"2.5.29.17", 9, &e->Oid);
        if (SUCCEEDED(hr))
            a->Extension = e;
        else if (e)
            CeRelease(WrtAgileIface(&e->Object));
    }
    EXTENSION *e = a->Extension;
    ReleaseSRWLockExclusive(&a->Lock);
    if (FAILED(hr))
        return hr;
    BYTE *data = nullptr;
    DWORD size = 0;
    hr = encode_names(a, &data, &size);
    if (SUCCEEDED(hr))
        hr = set_value(e, data, size);
    LocalFree(data);
    if (FAILED(hr))
        return hr;
    IInspectable *iface = WrtAgileIface(&e->Object);
    iface->lpVtbl->AddRef(iface);
    *value = iface;
    return S_OK;
}

static const void *const g_names_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_email,    get_ip,       get_url,
                                           get_dns_name,          get_directory, get_principal};
static const void *const g_names2_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_emails,     get_ips,        get_urls,
                                            get_dns_names,         get_directorys, get_principals, get_extension};

static void names_destroy(WRT_OBJECT *object)
{
    ALT_NAMES *a = (ALT_NAMES *)object;
    for (int i = 0; i < NAME_KINDS; i++)
        if (a->Names[i])
            CeRelease(CeStringsIface(a->Names[i]));
    if (a->Extension)
        CeRelease(WrtAgileIface(&a->Extension->Object));
    HeapFree(GetProcessHeap(), 0, a);
}

static const WRT_CLASS g_names_class = {L"Windows.Security.Cryptography.Certificates.SubjectAlternativeNameInfo",
                                        4,
                                        {&IID_ISubjectAlternativeNameInfo, &IID_IWeakReferenceSource,
                                         &IID_ISubjectAlternativeNameInfo2, &IID_IInspectable},
                                        0,
                                        names_destroy};

/* the text of an address of four or sixteen bytes. */
static void ip_text(const BYTE *b, DWORD size, WCHAR *text)
{
    if (size == 4) {
        _snwprintf(text, 16, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
        return;
    }
    WCHAR *p = text;
    for (int i = 0; i < 8; i++)
        p += _snwprintf(p, 6, i ? L":%x" : L"%x", (b[2 * i] << 8) | b[2 * i + 1]);
}

HRESULT CeAltNamesNew(const CERT_ALT_NAME_INFO *info, void **out)
{
    *out = nullptr;
    ALT_NAMES *a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*a));
    if (!a)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_names_vtbl, &WrtWeakSourceVtbl, g_names2_vtbl, g_names_vtbl};
    WrtAgileInit(&a->Object, &g_names_class, vtables);
    InitializeSRWLock(&a->Lock);
    HRESULT hr = S_OK;
    for (int i = 0; i < NAME_KINDS && SUCCEEDED(hr); i++)
        hr = CeStringsNew(&a->Names[i]);
    for (DWORD i = 0; info && i < info->cAltEntry && SUCCEEDED(hr); i++) {
        const CERT_ALT_NAME_ENTRY *e = &info->rgAltEntry[i];
        switch (e->dwAltNameChoice) {
        case CERT_ALT_NAME_OTHER_NAME: {
            if (strcmp(e->pOtherName->pszObjId, "1.3.6.1.4.1.311.20.2.3"))
                break;
            CERT_NAME_VALUE *value = nullptr;
            DWORD bytes = 0;
            if (!CryptDecodeObjectEx(X509_ASN_ENCODING, X509_UNICODE_ANY_STRING, e->pOtherName->Value.pbData,
                                     e->pOtherName->Value.cbData, CRYPT_DECODE_ALLOC_FLAG, nullptr, &value, &bytes)) {
                hr = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            hr = value->Value.pbData ? CeStringsAppend(a->Names[NAME_PRINCIPAL], (const WCHAR *)value->Value.pbData)
                                     : E_POINTER;
            LocalFree(value);
            break;
        }
        case CERT_ALT_NAME_RFC822_NAME:
            hr = e->pwszRfc822Name ? CeStringsAppend(a->Names[NAME_EMAIL], e->pwszRfc822Name) : E_POINTER;
            break;
        case CERT_ALT_NAME_DNS_NAME:
            hr = e->pwszDNSName ? CeStringsAppend(a->Names[NAME_DNS], e->pwszDNSName) : E_POINTER;
            break;
        case CERT_ALT_NAME_URL:
            hr = e->pwszURL ? CeStringsAppend(a->Names[NAME_URL], e->pwszURL) : E_POINTER;
            break;
        case CERT_ALT_NAME_DIRECTORY_NAME: {
            DWORD flags = CERT_X500_NAME_STR | CERT_NAME_STR_REVERSE_FLAG;
            DWORD chars = CertNameToStrW(X509_ASN_ENCODING, (PCERT_NAME_BLOB)&e->DirectoryName, flags, nullptr, 0);
            WCHAR *text = chars ? HeapAlloc(GetProcessHeap(), 0, chars * sizeof(WCHAR)) : nullptr;
            if (!text) {
                hr = chars ? E_OUTOFMEMORY : CRYPT_E_NOT_FOUND;
                break;
            }
            CertNameToStrW(X509_ASN_ENCODING, (PCERT_NAME_BLOB)&e->DirectoryName, flags, text, chars);
            hr = CeStringsAppend(a->Names[NAME_DN], text);
            HeapFree(GetProcessHeap(), 0, text);
            break;
        }
        case CERT_ALT_NAME_IP_ADDRESS:
            if (e->IPAddress.cbData == 4 || e->IPAddress.cbData == 16) {
                WCHAR text[64];
                ip_text(e->IPAddress.pbData, e->IPAddress.cbData, text);
                hr = CeStringsAppend(a->Names[NAME_IP], text);
            }
            break;
        }
    }
    if (FAILED(hr)) {
        CeRelease(WrtAgileIface(&a->Object));
        return hr;
    }
    *out = WrtAgileIface(&a->Object);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE names_activate(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    return CeAltNamesNew(nullptr, (void **)out);
}

static const void *const g_names_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, names_activate};

HRESULT CeAltNamesFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_names_factory_vtbl};
    return factory_new(&g_usages_factory, vtables, out);
}
