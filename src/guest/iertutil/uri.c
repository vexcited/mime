/*
 * Windows.Foundation.Uri: a string parsed into its parts once, then each part handed out. the parts are put back
 * together as the absolute form, as measured on windows 11: the scheme and the host in lower case, a default port
 * left out, an empty path of a server made "/", dot segments removed, spaces and controls of the path and the host
 * escaped, escapes of unreserved characters decoded and the others in upper case hex. the query, the fragment and
 * characters outside ascii stay as they are.
 */
#include "iertutil_private.h"
#include <rtl.h>

typedef struct URI {
    WRT_AGILE Object;
    WCHAR *Raw, *Scheme, *User, *Password, *Host, *Path, *Query, *Fragment;
    WCHAR *Absolute, *Display, *Domain, *Extension;
    INT32 Port;
    BOOL HasAuthority, HasUser, HasPassword, HasPort;
} URI;

static const WCHAR g_uri_class[] = L"Windows.Foundation.Uri";

/* ------------------------------------------------------------------ strings */

typedef struct BUILDER {
    WCHAR *Data;
    SIZE_T Length, Capacity;
    BOOL Failed;
} BUILDER;

static void put_chars(BUILDER *b, const WCHAR *text, SIZE_T length)
{
    if (b->Failed)
        return;
    if (b->Length + length + 1 > b->Capacity) {
        SIZE_T capacity = b->Capacity ? b->Capacity * 2 : 64;
        while (capacity < b->Length + length + 1)
            capacity *= 2;
        WCHAR *grown = b->Data ? HeapReAlloc(GetProcessHeap(), 0, b->Data, capacity * sizeof(WCHAR))
                               : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(WCHAR));
        if (!grown) {
            b->Failed = TRUE;
            return;
        }
        b->Data = grown;
        b->Capacity = capacity;
    }
    memcpy(b->Data + b->Length, text, length * sizeof(WCHAR));
    b->Length += length;
    b->Data[b->Length] = 0;
}

static void put_text(BUILDER *b, const WCHAR *text)
{
    if (text)
        put_chars(b, text, wcslen(text));
}

static void put_char(BUILDER *b, WCHAR c)
{
    put_chars(b, &c, 1);
}

/* the finished text, an empty string for nothing written; nullptr only when memory ran out. */
static WCHAR *finish(BUILDER *b)
{
    if (b->Failed) {
        HeapFree(GetProcessHeap(), 0, b->Data);
        return nullptr;
    }
    if (!b->Data)
        put_chars(b, L"", 0);
    return b->Failed ? nullptr : b->Data;
}

static WCHAR *copy_range(const WCHAR *start, SIZE_T length)
{
    BUILDER b = {};
    put_chars(&b, start, length);
    return finish(&b);
}

static void put_escaped_byte(BUILDER *b, BYTE value)
{
    static const WCHAR hex[] = L"0123456789ABCDEF";
    WCHAR text[3] = {L'%', hex[value >> 4], hex[value & 15]};
    put_chars(b, text, 3);
}

/* a character as utf-8 percent escapes, a surrogate pair as one character. */
static SIZE_T put_escaped_char(BUILDER *b, const WCHAR *text, SIZE_T available)
{
    UINT32 c = text[0];
    SIZE_T used = 1;
    if (c >= 0xD800 && c < 0xDC00 && available > 1 && text[1] >= 0xDC00 && text[1] < 0xE000) {
        c = 0x10000 + ((c - 0xD800) << 10) + (text[1] - 0xDC00);
        used = 2;
    }
    if (c < 0x80) {
        put_escaped_byte(b, (BYTE)c);
    } else if (c < 0x800) {
        put_escaped_byte(b, (BYTE)(0xC0 | c >> 6));
        put_escaped_byte(b, (BYTE)(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        put_escaped_byte(b, (BYTE)(0xE0 | c >> 12));
        put_escaped_byte(b, (BYTE)(0x80 | (c >> 6 & 0x3F)));
        put_escaped_byte(b, (BYTE)(0x80 | (c & 0x3F)));
    } else {
        put_escaped_byte(b, (BYTE)(0xF0 | c >> 18));
        put_escaped_byte(b, (BYTE)(0x80 | (c >> 12 & 0x3F)));
        put_escaped_byte(b, (BYTE)(0x80 | (c >> 6 & 0x3F)));
        put_escaped_byte(b, (BYTE)(0x80 | (c & 0x3F)));
    }
    return used;
}

static int hex_value(WCHAR c)
{
    if (c >= L'0' && c <= L'9')
        return c - L'0';
    if (c >= L'a' && c <= L'f')
        return c - L'a' + 10;
    if (c >= L'A' && c <= L'F')
        return c - L'A' + 10;
    return -1;
}

static BOOL unreserved(WCHAR c)
{
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'-' ||
           c == L'.' || c == L'_' || c == L'~';
}

/* a path or a host with spaces and controls escaped, and its escapes made canonical. */
static WCHAR *escaped_part(const WCHAR *start, SIZE_T length)
{
    static const WCHAR hex[] = L"0123456789ABCDEF";
    BUILDER b = {};
    for (SIZE_T i = 0; i < length;) {
        WCHAR c = start[i];
        if (c == L'%' && i + 2 < length && hex_value(start[i + 1]) >= 0 && hex_value(start[i + 2]) >= 0) {
            WCHAR value = (WCHAR)(hex_value(start[i + 1]) << 4 | hex_value(start[i + 2]));
            if (unreserved(value)) {
                put_char(&b, value);
            } else {
                WCHAR text[3] = {L'%', hex[value >> 4], hex[value & 15]};
                put_chars(&b, text, 3);
            }
            i += 3;
        } else if (c <= 0x20 || c == 0x7F) {
            i += put_escaped_char(&b, start + i, length - i);
        } else {
            put_char(&b, start[i++]);
        }
    }
    return finish(&b);
}

static WCHAR lower(WCHAR c)
{
    return c >= L'A' && c <= L'Z' ? (WCHAR)(c + 32) : c;
}

static WCHAR *lower_range(const WCHAR *start, SIZE_T length)
{
    WCHAR *text = copy_range(start, length);
    if (text)
        for (WCHAR *p = text; *p; p++)
            *p = lower(*p);
    return text;
}

/* ------------------------------------------------------------------ parsing */

static INT32 default_port(const WCHAR *scheme)
{
    if (!wcscmp(scheme, L"http") || !wcscmp(scheme, L"ws"))
        return 80;
    if (!wcscmp(scheme, L"https") || !wcscmp(scheme, L"wss"))
        return 443;
    if (!wcscmp(scheme, L"ftp"))
        return 21;
    return -1;
}

static BOOL backslash_is_slash(const WCHAR *scheme)
{
    return !wcscmp(scheme, L"http") || !wcscmp(scheme, L"https") || !wcscmp(scheme, L"ftp") ||
           !wcscmp(scheme, L"file") || !wcscmp(scheme, L"ws") || !wcscmp(scheme, L"wss");
}

/* the path without "." and ".." segments, as RFC 3986 removes them. */
static WCHAR *without_dots(const WCHAR *path)
{
    SIZE_T length = wcslen(path);
    WCHAR *out = HeapAlloc(GetProcessHeap(), 0, (length + 2) * sizeof(WCHAR));
    if (!out)
        return nullptr;
    SIZE_T n = 0;
    const WCHAR *in = path;
    while (*in) {
        if (!wcsncmp(in, L"../", 3)) {
            in += 3;
        } else if (!wcsncmp(in, L"./", 2)) {
            in += 2;
        } else if (!wcsncmp(in, L"/./", 3)) {
            in += 2;
        } else if (!wcscmp(in, L"/.")) {
            in += 1;
            out[n++] = L'/';
            break;
        } else if (!wcsncmp(in, L"/../", 4) || !wcscmp(in, L"/..")) {
            BOOL end = !in[3];
            in += 3;
            while (n && out[n - 1] != L'/')
                n--;
            if (n)
                n--;
            if (end) {
                out[n++] = L'/';
                break;
            }
        } else if (!wcscmp(in, L".") || !wcscmp(in, L"..")) {
            break;
        } else {
            do
                out[n++] = *in++;
            while (*in && *in != L'/');
        }
    }
    out[n] = 0;
    return out;
}

static void uri_free_parts(URI *u)
{
    WCHAR **parts[] = {&u->Raw,      &u->Scheme,  &u->User,   &u->Password, &u->Host,   &u->Path,
                       &u->Query,    &u->Fragment, &u->Absolute, &u->Display, &u->Domain, &u->Extension};
    for (ULONG i = 0; i < RTL_NUMBER_OF(parts); i++) {
        HeapFree(GetProcessHeap(), 0, *parts[i]);
        *parts[i] = nullptr;
    }
}

static BOOL is_ip_literal(const WCHAR *host)
{
    if (host[0] == L'[')
        return TRUE;
    for (const WCHAR *p = host; *p; p++)
        if ((*p < L'0' || *p > L'9') && *p != L'.')
            return FALSE;
    return *host != 0;
}

/*
 * the last two labels of a name, three when the top one is a country of two letters under a short label like
 * "co.uk", nothing for an address or a single label.
 */
static WCHAR *domain_of(const WCHAR *host)
{
    if (!*host || is_ip_literal(host) || !wcschr(host, L'.'))
        return copy_range(L"", 0);
    const WCHAR *end = host + wcslen(host), *dots[3] = {};
    int count = 0;
    for (const WCHAR *p = end; p > host && count < 3; p--)
        if (p[-1] == L'.')
            dots[count++] = p - 1;
    int labels = 2;
    if (count >= 2 && end - dots[0] - 1 == 2 && dots[0] - dots[1] - 1 <= 3)
        labels = 3;
    const WCHAR *start = count >= labels ? dots[labels - 1] + 1 : host;
    return copy_range(start, (SIZE_T)(end - start));
}

static WCHAR *extension_of(const WCHAR *path)
{
    const WCHAR *segment = wcsrchr(path, L'/');
    segment = segment ? segment + 1 : path;
    const WCHAR *dot = wcsrchr(segment, L'.');
    return dot && dot[1] ? copy_range(dot, wcslen(dot)) : copy_range(L"", 0);
}

static HRESULT compose(URI *u)
{
    BUILDER whole = {}, shown = {};
    BUILDER *both[] = {&whole, &shown};
    for (ULONG i = 0; i < 2; i++) {
        BUILDER *b = both[i];
        put_text(b, u->Scheme);
        put_char(b, L':');
        if (u->HasAuthority) {
            put_text(b, L"//");
            if (i == 0 && u->HasUser) {
                put_text(b, u->User);
                if (u->HasPassword) {
                    put_char(b, L':');
                    put_text(b, u->Password);
                }
                put_char(b, L'@');
            }
            put_text(b, u->Host);
            if (u->HasPort && u->Port != default_port(u->Scheme)) {
                WCHAR port[16];
                _snwprintf(port, RTL_NUMBER_OF(port), L":%d", u->Port);
                put_text(b, port);
            }
        }
        put_text(b, u->Path);
        put_text(b, u->Query);
        put_text(b, u->Fragment);
    }
    u->Absolute = finish(&whole);
    u->Display = finish(&shown);
    u->Domain = domain_of(u->Host);
    u->Extension = extension_of(u->Path);
    return u->Absolute && u->Display && u->Domain && u->Extension ? S_OK : E_OUTOFMEMORY;
}

static HRESULT parse(URI *u, const WCHAR *text, SIZE_T length)
{
    if (!length)
        return E_POINTER;
    while (length && text[0] <= 0x20) {
        text++;
        length--;
    }
    while (length && text[length - 1] <= 0x20)
        length--;
    if (!(u->Raw = copy_range(text, length)))
        return E_OUTOFMEMORY;
    const WCHAR *p = text, *end = text + length;
    if (p == end || !((*p >= L'a' && *p <= L'z') || (*p >= L'A' && *p <= L'Z')))
        return E_INVALIDARG;
    while (p < end && ((*p >= L'a' && *p <= L'z') || (*p >= L'A' && *p <= L'Z') || (*p >= L'0' && *p <= L'9') ||
                       *p == L'+' || *p == L'-' || *p == L'.'))
        p++;
    if (p == end || *p != L':')
        return E_INVALIDARG;
    if (!(u->Scheme = lower_range(text, (SIZE_T)(p - text))))
        return E_OUTOFMEMORY;
    p++;
    BOOL slashes = backslash_is_slash(u->Scheme);
    u->Port = default_port(u->Scheme) < 0 ? 0 : default_port(u->Scheme);
    if (end - p >= 2 && (p[0] == L'/' || (slashes && p[0] == L'\\')) && (p[1] == L'/' || (slashes && p[1] == L'\\'))) {
        p += 2;
        const WCHAR *authority = p;
        while (p < end && *p != L'/' && *p != L'?' && *p != L'#' && !(slashes && *p == L'\\'))
            p++;
        const WCHAR *authority_end = p, *host = authority;
        for (const WCHAR *q = authority_end; q > authority; q--)
            if (q[-1] == L'@') {
                host = q;
                break;
            }
        u->HasAuthority = TRUE;
        if (host != authority) {
            const WCHAR *info_end = host - 1, *colon = authority;
            while (colon < info_end && *colon != L':')
                colon++;
            u->HasUser = TRUE;
            if (!(u->User = escaped_part(authority, (SIZE_T)(colon - authority))))
                return E_OUTOFMEMORY;
            if (colon < info_end) {
                u->HasPassword = TRUE;
                if (!(u->Password = escaped_part(colon + 1, (SIZE_T)(info_end - colon - 1))))
                    return E_OUTOFMEMORY;
            }
        }
        const WCHAR *host_end = authority_end;
        if (host < authority_end && *host == L'[') {
            const WCHAR *close = host;
            while (close < authority_end && *close != L']')
                close++;
            if (close == authority_end)
                return E_INVALIDARG;
            host_end = close + 1;
        } else {
            for (const WCHAR *q = host; q < authority_end; q++)
                if (*q == L':') {
                    host_end = q;
                    break;
                }
        }
        if (host_end < authority_end) {
            if (*host_end != L':')
                return E_INVALIDARG;
            const WCHAR *digits = host_end + 1;
            if (digits < authority_end) {
                INT64 port = 0;
                for (const WCHAR *q = digits; q < authority_end; q++) {
                    if (*q < L'0' || *q > L'9')
                        return E_INVALIDARG;
                    port = port * 10 + (*q - L'0');
                    if (port > 65535)
                        return E_INVALIDARG;
                }
                u->Port = (INT32)port;
                u->HasPort = TRUE;
            }
        }
        if (!(u->Host = escaped_part(host, (SIZE_T)(host_end - host))))
            return E_OUTOFMEMORY;
        for (WCHAR *q = u->Host; *q; q++)
            *q = lower(*q);
    } else if (!(u->Host = copy_range(L"", 0))) {
        return E_OUTOFMEMORY;
    }
    const WCHAR *path = p;
    while (p < end && *p != L'?' && *p != L'#')
        p++;
    WCHAR *raw_path = escaped_part(path, (SIZE_T)(p - path));
    if (!raw_path)
        return E_OUTOFMEMORY;
    if (slashes)
        for (WCHAR *q = raw_path; *q; q++)
            if (*q == L'\\')
                *q = L'/';
    if (u->HasAuthority && !*raw_path) {
        HeapFree(GetProcessHeap(), 0, raw_path);
        raw_path = copy_range(L"/", 1);
        if (!raw_path)
            return E_OUTOFMEMORY;
    }
    u->Path = u->HasAuthority || raw_path[0] == L'/' ? without_dots(raw_path) : copy_range(raw_path, wcslen(raw_path));
    HeapFree(GetProcessHeap(), 0, raw_path);
    if (!u->Path)
        return E_OUTOFMEMORY;
    const WCHAR *query = p;
    if (p < end && *p == L'?')
        while (p < end && *p != L'#')
            p++;
    if (!(u->Query = copy_range(query, (SIZE_T)(p - query))))
        return E_OUTOFMEMORY;
    if (!(u->Fragment = copy_range(p, (SIZE_T)(end - p))))
        return E_OUTOFMEMORY;
    if (!u->User && !(u->User = copy_range(L"", 0)))
        return E_OUTOFMEMORY;
    if (!u->Password && !(u->Password = copy_range(L"", 0)))
        return E_OUTOFMEMORY;
    return compose(u);
}

/* ------------------------------------------------------------------ the object */

static URI *uri_of(void *iface)
{
    return (URI *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT give(const WCHAR *text, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    return WindowsCreateString(text, (UINT32)wcslen(text), out);
}

static HRESULT STDMETHODCALLTYPE get_absolute(void *This, HSTRING *out) { return give(uri_of(This)->Absolute, out); }
static HRESULT STDMETHODCALLTYPE get_display(void *This, HSTRING *out) { return give(uri_of(This)->Display, out); }
static HRESULT STDMETHODCALLTYPE get_domain(void *This, HSTRING *out) { return give(uri_of(This)->Domain, out); }
static HRESULT STDMETHODCALLTYPE get_extension(void *This, HSTRING *out) { return give(uri_of(This)->Extension, out); }
static HRESULT STDMETHODCALLTYPE get_fragment(void *This, HSTRING *out) { return give(uri_of(This)->Fragment, out); }
/* an address of ipv6 without its brackets. */
static HRESULT STDMETHODCALLTYPE get_host(void *This, HSTRING *out)
{
    const WCHAR *host = uri_of(This)->Host;
    SIZE_T length = wcslen(host);
    if (!out)
        return E_POINTER;
    if (length >= 2 && host[0] == L'[' && host[length - 1] == L']')
        return WindowsCreateString(host + 1, (UINT32)(length - 2), out);
    return give(host, out);
}
static HRESULT STDMETHODCALLTYPE get_password(void *This, HSTRING *out) { return give(uri_of(This)->Password, out); }
static HRESULT STDMETHODCALLTYPE get_path(void *This, HSTRING *out) { return give(uri_of(This)->Path, out); }
static HRESULT STDMETHODCALLTYPE get_query(void *This, HSTRING *out) { return give(uri_of(This)->Query, out); }
static HRESULT STDMETHODCALLTYPE get_raw(void *This, HSTRING *out) { return give(uri_of(This)->Raw, out); }
static HRESULT STDMETHODCALLTYPE get_scheme(void *This, HSTRING *out) { return give(uri_of(This)->Scheme, out); }
static HRESULT STDMETHODCALLTYPE get_user(void *This, HSTRING *out) { return give(uri_of(This)->User, out); }

static HRESULT STDMETHODCALLTYPE get_query_parsed(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    const WCHAR *query = uri_of(This)->Query;
    return IeDecoderNew(query, wcslen(query), out);
}

static HRESULT STDMETHODCALLTYPE get_port(void *This, INT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = uri_of(This)->Port;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_suspicious(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = FALSE;
    return S_OK;
}

typedef HRESULT(STDMETHODCALLTYPE *URI_GET_STRING)(void *, HSTRING *);

/* the absolute form of any uri object, through slot 6 of its IUriRuntimeClass. */
static HRESULT absolute_of(IUnknown *other, HSTRING *out)
{
    *out = nullptr;
    void *uri = nullptr;
    HRESULT hr = other->lpVtbl->QueryInterface(other, &IID_IUriRuntimeClass, &uri);
    if (FAILED(hr))
        return hr;
    hr = ((URI_GET_STRING)(*(void ***)uri)[6])(uri, out);
    ((IUnknown *)uri)->lpVtbl->Release(uri);
    return hr;
}

static HRESULT STDMETHODCALLTYPE equals(void *This, IUnknown *other, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = FALSE;
    if (!other)
        return S_OK;
    HSTRING text;
    HRESULT hr = absolute_of(other, &text);
    if (FAILED(hr))
        return hr;
    UINT32 length;
    const WCHAR *raw = WindowsGetStringRawBuffer(text, &length);
    const WCHAR *mine = uri_of(This)->Absolute;
    *out = wcslen(mine) == length && !memcmp(mine, raw, length * sizeof(WCHAR));
    WindowsDeleteString(text);
    return S_OK;
}

static HRESULT uri_create(const WCHAR *text, SIZE_T length, void **out);

/* a reference resolved against this uri as RFC 3986 does, then parsed like any other text. */
static HRESULT combine(URI *base, const WCHAR *relative, SIZE_T length, void **out)
{
    const WCHAR *p = relative;
    while (p < relative + length && ((*p >= L'a' && *p <= L'z') || (*p >= L'A' && *p <= L'Z') ||
                                     (*p >= L'0' && *p <= L'9') || *p == L'+' || *p == L'-' || *p == L'.'))
        p++;
    if (p > relative && p < relative + length && *p == L':' &&
        ((*relative >= L'a' && *relative <= L'z') || (*relative >= L'A' && *relative <= L'Z')))
        return uri_create(relative, length, out);
    BUILDER b = {};
    put_text(&b, base->Scheme);
    put_char(&b, L':');
    if (length >= 2 && relative[0] == L'/' && relative[1] == L'/') {
        put_chars(&b, relative, length);
    } else {
        if (base->HasAuthority) {
            put_text(&b, L"//");
            if (base->HasUser) {
                put_text(&b, base->User);
                if (base->HasPassword) {
                    put_char(&b, L':');
                    put_text(&b, base->Password);
                }
                put_char(&b, L'@');
            }
            put_text(&b, base->Host);
            if (base->HasPort) {
                WCHAR port[16];
                _snwprintf(port, RTL_NUMBER_OF(port), L":%d", base->Port);
                put_text(&b, port);
            }
        }
        if (!length) {
            put_text(&b, base->Path);
            put_text(&b, base->Query);
        } else if (relative[0] == L'/') {
            put_chars(&b, relative, length);
        } else if (relative[0] == L'?') {
            put_text(&b, base->Path);
            put_chars(&b, relative, length);
        } else if (relative[0] == L'#') {
            put_text(&b, base->Path);
            put_text(&b, base->Query);
            put_chars(&b, relative, length);
        } else {
            const WCHAR *slash = wcsrchr(base->Path, L'/');
            if (slash)
                put_chars(&b, base->Path, (SIZE_T)(slash - base->Path) + 1);
            else if (base->HasAuthority)
                put_char(&b, L'/');
            put_chars(&b, relative, length);
        }
    }
    WCHAR *text = finish(&b);
    if (!text)
        return E_OUTOFMEMORY;
    HRESULT hr = uri_create(text, wcslen(text), out);
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

static HRESULT STDMETHODCALLTYPE combine_uri(void *This, HSTRING relative, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    UINT32 length;
    const WCHAR *text = WindowsGetStringRawBuffer(relative, &length);
    if (!length)
        return E_POINTER;
    return combine(uri_of(This), text, length, out);
}

static HRESULT STDMETHODCALLTYPE to_string(void *This, HSTRING *out)
{
    return give(uri_of(This)->Absolute, out);
}

static const void *const g_uri_vtbl[] = {
    WRT_SLOTS_INSPECTABLE, get_absolute, get_display, get_domain,     get_extension, get_fragment, get_host,
    get_password,          get_path,     get_query,   get_query_parsed, get_raw,     get_scheme,   get_user,
    get_port,              get_suspicious, equals,    combine_uri};
static const void *const g_canonical_vtbl[] = {WRT_SLOTS_INSPECTABLE, get_absolute, get_display};
static const void *const g_stringable_vtbl[] = {WRT_SLOTS_INSPECTABLE, to_string};

static void uri_destroy(WRT_OBJECT *object)
{
    URI *u = (URI *)object;
    uri_free_parts(u);
    HeapFree(GetProcessHeap(), 0, u);
}

static const WRT_CLASS g_uri = {g_uri_class,
                                4,
                                {&IID_IUriRuntimeClass, &IID_IUriRuntimeClassWithAbsoluteCanonicalUri,
                                 &IID_IWrtStringable, &IID_IWeakReferenceSource},
                                1u << 3,
                                uri_destroy};

static HRESULT uri_create(const WCHAR *text, SIZE_T length, void **out)
{
    *out = nullptr;
    URI *u = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*u));
    if (!u)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_uri_vtbl, g_canonical_vtbl, g_stringable_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&u->Object, &g_uri, vtables);
    HRESULT hr = parse(u, text, length);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&u->Object));
        return hr;
    }
    *out = WrtAgileIface(&u->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ the factory */

static HRESULT STDMETHODCALLTYPE factory_activate(void *This, IInspectable **out)
{
    if (out)
        *out = nullptr;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE factory_create(void *This, HSTRING text, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    UINT32 length;
    const WCHAR *raw = WindowsGetStringRawBuffer(text, &length);
    return uri_create(raw, length, out);
}

static HRESULT STDMETHODCALLTYPE factory_create_relative(void *This, HSTRING base, HSTRING relative, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    void *first;
    HRESULT hr = factory_create(This, base, &first);
    if (FAILED(hr))
        return hr;
    UINT32 length;
    const WCHAR *text = WindowsGetStringRawBuffer(relative, &length);
    hr = combine(uri_of(first), text, length, out);
    WrtAgileRelease(first);
    return hr;
}

/* percent escapes decoded as utf-8; an escape that does not make utf-8 is kept as it is. */
static HRESULT STDMETHODCALLTYPE unescape_component(void *This, HSTRING text, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    UINT32 length;
    const WCHAR *in = WindowsGetStringRawBuffer(text, &length);
    BYTE *bytes = HeapAlloc(GetProcessHeap(), 0, length + 1);
    WCHAR *result = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
    if (!bytes || !result) {
        HeapFree(GetProcessHeap(), 0, bytes);
        HeapFree(GetProcessHeap(), 0, result);
        return E_OUTOFMEMORY;
    }
    UINT32 n = 0;
    for (UINT32 i = 0; i < length;) {
        UINT32 count = 0, j = i;
        while (j + 2 < length && in[j] == L'%' && hex_value(in[j + 1]) >= 0 && hex_value(in[j + 2]) >= 0) {
            bytes[count++] = (BYTE)(hex_value(in[j + 1]) << 4 | hex_value(in[j + 2]));
            j += 3;
        }
        int wide = count ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, (int)count,
                                               result + n, (int)(length + 1 - n))
                         : 0;
        if (wide > 0) {
            n += (UINT32)wide;
            i = j;
        } else {
            result[n++] = in[i++];
        }
    }
    HRESULT hr = WindowsCreateString(result, n, out);
    HeapFree(GetProcessHeap(), 0, bytes);
    HeapFree(GetProcessHeap(), 0, result);
    return hr;
}

/* everything but the unreserved characters of RFC 3986, as utf-8 escapes. */
static HRESULT STDMETHODCALLTYPE escape_component(void *This, HSTRING text, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    UINT32 length;
    const WCHAR *in = WindowsGetStringRawBuffer(text, &length);
    BUILDER b = {};
    for (UINT32 i = 0; i < length;) {
        WCHAR c = in[i];
        if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'-' ||
            c == L'_' || c == L'.' || c == L'~')
            put_char(&b, in[i++]);
        else
            i += (UINT32)put_escaped_char(&b, in + i, length - i);
    }
    WCHAR *result = finish(&b);
    if (!result)
        return E_OUTOFMEMORY;
    HRESULT hr = WindowsCreateString(result, (UINT32)wcslen(result), out);
    HeapFree(GetProcessHeap(), 0, result);
    return hr;
}

static const void *const g_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, factory_activate};
static const void *const g_factory_create_vtbl[] = {WRT_SLOTS_INSPECTABLE, factory_create, factory_create_relative};
static const void *const g_escape_vtbl[] = {WRT_SLOTS_INSPECTABLE, unescape_component, escape_component};

static void factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_factory = {nullptr,
                                    3,
                                    {&IID_IActivationFactory, &IID_IUriRuntimeClassFactory, &IID_IUriEscapeStatics},
                                    0,
                                    factory_destroy};

HRESULT IeUriFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_factory_vtbl, g_factory_create_vtbl, g_escape_vtbl};
    WrtAgileInit(f, &g_factory, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}
