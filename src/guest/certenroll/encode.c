#include "certenroll_private.h"

BOOL WINAPI RoOriginateError(HRESULT error, HSTRING message);

static BOOL same(const WCHAR *a, SIZE_T length, const WCHAR *b)
{
    return wcslen(b) == length && !_wcsnicmp(a, b, length);
}

/*
 * EnumerateNameValuePairs: name=value entries joined by &, each handed to the worker. the worker answers whether
 * the entry is one it knows.
 */
typedef HRESULT (*PAIR_WORKER)(void *context, const WCHAR *name, SIZE_T name_length, const WCHAR *value,
                               SIZE_T value_length);

static HRESULT each_pair(const WCHAR *text, PAIR_WORKER worker, void *context)
{
    while (*text) {
        const WCHAR *end = wcschr(text, L'&');
        if (!end)
            end = text + wcslen(text);
        const WCHAR *equal = text;
        while (equal < end && *equal != L'=')
            equal++;
        if (equal == end)
            return E_INVALIDARG;
        const WCHAR *name = text, *value = equal + 1;
        SIZE_T name_length = equal - text, value_length = end - value;
        while (name_length && name[0] == L' ')
            name++, name_length--;
        while (name_length && name[name_length - 1] == L' ')
            name_length--;
        HRESULT hr = worker(context, name, name_length, value, value_length);
        if (FAILED(hr))
            return hr;
        text = *end ? end + 1 : end;
    }
    return S_OK;
}

static HRESULT encode(LPCSTR type, const void *info, BYTE **out, DWORD *size)
{
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, type, info, CRYPT_ENCODE_ALLOC_FLAG, nullptr, out, size)) {
        DWORD error = GetLastError();
        return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
    }
    return S_OK;
}

/* ------------------------------------------------------------------ basic constraints */

static HRESULT basic_worker(void *context, const WCHAR *name, SIZE_T name_length, const WCHAR *value,
                            SIZE_T value_length)
{
    CERT_BASIC_CONSTRAINTS2_INFO *info = context;
    WCHAR text[32];
    if (value_length >= RTL_NUMBER_OF(text))
        return E_INVALIDARG;
    memcpy(text, value, value_length * sizeof(WCHAR));
    text[value_length] = 0;
    if (same(name, name_length, L"ca")) {
        if (!_wcsicmp(text, L"true") || !_wcsicmp(text, L"1"))
            info->fCA = TRUE;
        else if (!_wcsicmp(text, L"false") || !_wcsicmp(text, L"0"))
            info->fCA = FALSE;
        else
            return E_INVALIDARG;
        return S_OK;
    }
    if (same(name, name_length, L"pathlength")) {
        DWORD length = 0;
        if (!*text)
            return E_INVALIDARG;
        for (const WCHAR *c = text; *c; c++) {
            if (*c < L'0' || *c > L'9')
                return E_INVALIDARG;
            length = length * 10 + (*c - L'0');
        }
        info->fPathLenConstraint = TRUE;
        info->dwPathLenConstraint = length;
        return S_OK;
    }
    return E_INVALIDARG;
}

static HRESULT basic_constraints(const WCHAR *text, BYTE **out, DWORD *size)
{
    CERT_BASIC_CONSTRAINTS2_INFO info = {0};
    HRESULT hr = each_pair(text, basic_worker, &info);
    return SUCCEEDED(hr) ? encode(X509_BASIC_CONSTRAINTS2, &info, out, size) : hr;
}

/* ------------------------------------------------------------------ enhanced key usage */

/* myParseOIDList: object identifiers parted by commas or blanks. */
static HRESULT key_usage(const WCHAR *text, BYTE **out, DWORD *size)
{
    char *oids[64];
    CERT_ENHKEY_USAGE usage = {0, oids};
    HRESULT hr = S_OK;
    for (const WCHAR *p = text; *p && SUCCEEDED(hr);) {
        while (*p == L',' || *p == L' ' || *p == L'\t')
            p++;
        const WCHAR *start = p;
        while (*p && *p != L',' && *p != L' ' && *p != L'\t')
            p++;
        if (p == start)
            break;
        if (usage.cUsageIdentifier == RTL_NUMBER_OF(oids)) {
            hr = E_INVALIDARG;
            break;
        }
        char *oid = HeapAlloc(GetProcessHeap(), 0, p - start + 1);
        if (!oid) {
            hr = E_OUTOFMEMORY;
            break;
        }
        for (SIZE_T i = 0; i < (SIZE_T)(p - start); i++) {
            if ((start[i] < L'0' || start[i] > L'9') && start[i] != L'.')
                hr = E_INVALIDARG;
            oid[i] = (char)start[i];
        }
        oid[p - start] = 0;
        oids[usage.cUsageIdentifier++] = oid;
    }
    if (SUCCEEDED(hr))
        hr = encode(X509_ENHANCED_KEY_USAGE, &usage, out, size);
    for (DWORD i = 0; i < usage.cUsageIdentifier; i++)
        HeapFree(GetProcessHeap(), 0, oids[i]);
    return hr;
}

/* ------------------------------------------------------------------ alternative names */

typedef struct NAMES {
    CERT_ALT_NAME_ENTRY Entries[64];
    WCHAR *Texts[64];
    BYTE Addresses[64][16];
    DWORD Count;
} NAMES;

static BOOL ipv4(const WCHAR *text, SIZE_T length, BYTE *out)
{
    DWORD part = 0, parts = 0, digits = 0;
    for (SIZE_T i = 0; i <= length; i++) {
        if (i == length || text[i] == L'.') {
            if (!digits || part > 255 || parts == 4)
                return FALSE;
            out[parts++] = (BYTE)part;
            part = digits = 0;
        } else if (text[i] >= L'0' && text[i] <= L'9' && digits < 3) {
            part = part * 10 + (text[i] - L'0');
            digits++;
        } else {
            return FALSE;
        }
    }
    return parts == 4;
}

static HRESULT names_worker(void *context, const WCHAR *name, SIZE_T name_length, const WCHAR *value,
                            SIZE_T value_length)
{
    NAMES *n = context;
    if (n->Count == RTL_NUMBER_OF(n->Entries))
        return E_INVALIDARG;
    CERT_ALT_NAME_ENTRY *e = &n->Entries[n->Count];
    if (same(name, name_length, L"ipaddress")) {
        if (!ipv4(value, value_length, n->Addresses[n->Count]))
            return E_INVALIDARG;
        e->dwAltNameChoice = CERT_ALT_NAME_IP_ADDRESS;
        e->IPAddress.cbData = 4;
        e->IPAddress.pbData = n->Addresses[n->Count];
        n->Count++;
        return S_OK;
    }
    DWORD choice = same(name, name_length, L"email") ? CERT_ALT_NAME_RFC822_NAME
                   : same(name, name_length, L"dns") ? CERT_ALT_NAME_DNS_NAME
                   : same(name, name_length, L"url") ? CERT_ALT_NAME_URL
                                                     : 0;
    if (!choice || !value_length)
        return E_INVALIDARG;
    WCHAR *text = HeapAlloc(GetProcessHeap(), 0, (value_length + 1) * sizeof(WCHAR));
    if (!text)
        return E_OUTOFMEMORY;
    memcpy(text, value, value_length * sizeof(WCHAR));
    text[value_length] = 0;
    n->Texts[n->Count] = text;
    e->dwAltNameChoice = choice;
    e->pwszDNSName = text;
    n->Count++;
    return S_OK;
}

static HRESULT alt_names(const WCHAR *text, BYTE **out, DWORD *size)
{
    NAMES *n = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*n));
    if (!n)
        return E_OUTOFMEMORY;
    HRESULT hr = each_pair(text, names_worker, n);
    CERT_ALT_NAME_INFO info = {n->Count, n->Entries};
    if (SUCCEEDED(hr))
        hr = encode(X509_ALTERNATE_NAME, &info, out, size);
    for (DWORD i = 0; i < n->Count; i++)
        HeapFree(GetProcessHeap(), 0, n->Texts[i]);
    HeapFree(GetProcessHeap(), 0, n);
    return hr;
}

/* ------------------------------------------------------------------ myEncodeExtensionFromString */

/*
 * the value of an extension written as certreq writes it: {critical} first when it is, then {text} and the fields of
 * a kind it knows, {octet} or {asn} and base64, or {hex} and hexadecimal; base64 alone otherwise. {octet} wraps the
 * bytes in an octet string.
 */
HRESULT CeEncodeExtension(const char *oid, const WCHAR *text, BOOLEAN *critical, BYTE **out, DWORD *size)
{
    *out = nullptr;
    *size = 0;
    *critical = FALSE;
    if (!text || !*text)
        return E_POINTER;
    BOOL octet = FALSE, marked = FALSE;
    DWORD format = CRYPT_STRING_BASE64;
    while (TRUE) {
        while (*text == L' ')
            text++;
        if (*text != L'{')
            break;
        const WCHAR *close = wcschr(text, L'}');
        if (!close || close - text >= 18)
            return E_INVALIDARG;
        SIZE_T length = close - text + 1;
        const WCHAR *tag = text;
        text = close + 1;
        if (!marked && same(tag, length, L"{critical}")) {
            marked = TRUE;
            *critical = TRUE;
            continue;
        }
        if (same(tag, length, L"{text}")) {
            HRESULT hr;
            BYTE *encoded = nullptr;
            DWORD bytes = 0;
            if (!strcmp(oid, szOID_BASIC_CONSTRAINTS2))
                hr = basic_constraints(text, &encoded, &bytes);
            else if (!strcmp(oid, szOID_ENHANCED_KEY_USAGE))
                hr = key_usage(text, &encoded, &bytes);
            else if (!strcmp(oid, szOID_SUBJECT_ALT_NAME2) || !strcmp(oid, szOID_ISSUER_ALT_NAME2))
                hr = alt_names(text, &encoded, &bytes);
            else
                hr = E_INVALIDARG;
            if (FAILED(hr)) {
                *critical = FALSE;
                return hr;
            }
            *out = encoded;
            *size = bytes;
            return S_OK;
        }
        if (same(tag, length, L"{octet}")) {
            octet = TRUE;
            if (!_wcsnicmp(text, L"{hex}", 5)) {
                text += 5;
                format = CRYPT_STRING_HEX;
            }
            break;
        }
        if (same(tag, length, L"{asn}"))
            break;
        if (same(tag, length, L"{hex}")) {
            format = CRYPT_STRING_HEX;
            break;
        }
        *critical = FALSE;
        return E_INVALIDARG;
    }
    SIZE_T length = wcslen(text);
    if (length >= 0xA0000) {
        *critical = FALSE;
        return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    }
    DWORD bytes = 0;
    HRESULT hr = S_OK;
    BYTE *data = nullptr;
    if (!CryptStringToBinaryW(text, (DWORD)length, format, nullptr, &bytes, nullptr, nullptr) ||
        !(data = LocalAlloc(0, bytes ? bytes : 1)) ||
        !CryptStringToBinaryW(text, (DWORD)length, format, data, &bytes, nullptr, nullptr)) {
        DWORD error = GetLastError();
        hr = data ? (error ? HRESULT_FROM_WIN32(error) : E_FAIL) : E_OUTOFMEMORY;
        if (!data && error)
            hr = HRESULT_FROM_WIN32(error);
    }
    if (SUCCEEDED(hr) && octet) {
        CRYPT_DATA_BLOB blob = {bytes, data};
        BYTE *wrapped = nullptr;
        DWORD wrapped_size = 0;
        hr = encode(X509_OCTET_STRING, &blob, &wrapped, &wrapped_size);
        LocalFree(data);
        data = wrapped;
        bytes = wrapped_size;
    }
    if (FAILED(hr)) {
        LocalFree(data);
        *critical = FALSE;
        return hr;
    }
    if (!marked)
        *critical = FALSE;
    *out = data;
    *size = bytes;
    return S_OK;
}
