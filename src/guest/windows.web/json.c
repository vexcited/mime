/*
 * Windows.Data.Json: JsonValue, JsonObject and JsonArray. every value is one object of this file, a container keeps
 * the IJsonValue of each member or element, its own or one handed in. as measured on windows 11: members keep the
 * order they came in and a repeated name replaces the value in place, names are compared ordinally, text that is
 * not json fails with WEB_E_INVALID_JSON_STRING, a number out of range with WEB_E_INVALID_JSON_NUMBER, a missing name
 * with WEB_E_JSON_VALUE_NOT_FOUND, a value of another type with E_ILLEGAL_METHOD_CALL and an index past the end with
 * E_BOUNDS. Stringify writes no spaces, escapes quotes, backslashes and controls, and writes numbers with 15
 * significant digits, or 17 when 15 do not give the number back.
 */
#include "windows_web_private.h"
#include <rtl.h>

double __cdecl strtod(const char *text, char **end);
int __cdecl _ecvt_s(char *buffer, SIZE_T size, double value, int digits, int *point, int *sign);
int __cdecl _snprintf(char *buffer, SIZE_T count, const char *format, ...);

typedef enum JSON_TYPE { JSON_NULL, JSON_BOOLEAN, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } JSON_TYPE;

typedef struct MEMBER {
    HSTRING Name;
    IInspectable *Value;
} MEMBER;

typedef struct JSON {
    WRT_AGILE Object;
    JSON_TYPE Type;
    SRWLOCK Lock;
    BOOLEAN Boolean;
    double Number;
    HSTRING String;
    MEMBER *Members;
    IInspectable **Items;
    UINT32 Count, Capacity;
} JSON;

/* the slots of IJsonValue, for a value that may not be one of ours. */
typedef HRESULT(STDMETHODCALLTYPE *VALUE_TYPE)(void *, INT32 *);
typedef HRESULT(STDMETHODCALLTYPE *VALUE_STRING)(void *, HSTRING *);
typedef HRESULT(STDMETHODCALLTYPE *VALUE_NUMBER)(void *, double *);
typedef HRESULT(STDMETHODCALLTYPE *VALUE_BOOLEAN)(void *, BOOLEAN *);
typedef HRESULT(STDMETHODCALLTYPE *VALUE_OBJECT)(void *, void **);
#define SLOT(p, i) ((*(void ***)(p))[i])
enum { SLOT_TYPE = 6, SLOT_STRINGIFY, SLOT_STRING, SLOT_NUMBER, SLOT_BOOLEAN, SLOT_ARRAY, SLOT_OBJECT };

extern const void *const JsonValueVtbl[];

static JSON *json_of(void *iface)
{
    return (JSON *)((WRT_IFACE *)iface)->Owner;
}

/* the json object behind an IJsonValue, nullptr for one that is not ours. */
static JSON *ours(void *value)
{
    return value && ((WRT_IFACE *)value)->Vtbl == JsonValueVtbl ? json_of(value) : nullptr;
}

static IInspectable *value_iface(JSON *j)
{
    return (IInspectable *)&j->Object.Base.Ifaces[j->Type >= JSON_ARRAY ? 1 : 0];
}

static void release(void *p)
{
    if (p)
        ((IUnknown *)p)->lpVtbl->Release(p);
}

static void add_ref(void *p)
{
    if (p)
        ((IUnknown *)p)->lpVtbl->AddRef(p);
}

static BOOL same_name(HSTRING a, HSTRING b)
{
    INT32 order = 1;
    return SUCCEEDED(WindowsCompareStringOrdinal(a, b, &order)) && !order;
}

/* ------------------------------------------------------------------ text */

typedef struct TEXT {
    WCHAR *Data;
    SIZE_T Length, Capacity;
    BOOL Failed;
} TEXT;

static void put(TEXT *t, const WCHAR *s, SIZE_T n)
{
    if (t->Failed)
        return;
    if (t->Length + n + 1 > t->Capacity) {
        SIZE_T capacity = t->Capacity ? t->Capacity * 2 : 128;
        while (capacity < t->Length + n + 1)
            capacity *= 2;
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

static void put_ascii(TEXT *t, const char *s)
{
    while (*s) {
        WCHAR c = (WCHAR)(BYTE)*s++;
        put(t, &c, 1);
    }
}

static void put_quoted(TEXT *t, const WCHAR *s, UINT32 n)
{
    put(t, L"\"", 1);
    for (UINT32 i = 0; i < n; i++) {
        WCHAR c = s[i];
        if (c == L'"')
            put(t, L"\\\"", 2);
        else if (c == L'\\')
            put(t, L"\\\\", 2);
        else if (c == L'\n')
            put(t, L"\\n", 2);
        else if (c == L'\r')
            put(t, L"\\r", 2);
        else if (c == L'\t')
            put(t, L"\\t", 2);
        else if (c == L'\b')
            put(t, L"\\b", 2);
        else if (c == L'\f')
            put(t, L"\\f", 2);
        else if (c < 0x20) {
            char escape[8];
            _snprintf(escape, sizeof(escape), "\\u%04X", c);
            put_ascii(t, escape);
        } else
            put(t, &c, 1);
    }
    put(t, L"\"", 1);
}

/*
 * the number as %G of that many significant digits writes it, with no zeros before the digits of the exponent. the
 * digits come from the c runtime, ntdll's printf has no floating point.
 */
static void format_number(char *out, SIZE_T size, double value, int digits)
{
    char mantissa[32];
    int point = 0, negative = 0;
    if (_ecvt_s(mantissa, sizeof(mantissa), value, digits, &point, &negative)) {
        _snprintf(out, size, "0");
        return;
    }
    int n = (int)strlen(mantissa);
    while (n > 1 && mantissa[n - 1] == '0')
        mantissa[--n] = 0;
    int exponent = value == 0 ? 0 : point - 1;
    char *o = out, *limit = out + size - 1;
#define EMIT(c)                                                                                                        \
    do {                                                                                                               \
        if (o < limit)                                                                                                 \
            *o++ = (c);                                                                                                \
    } while (0)
    if (negative)
        EMIT('-');
    if (exponent < -4 || exponent >= digits) {
        EMIT(mantissa[0]);
        if (n > 1) {
            EMIT('.');
            for (int i = 1; i < n; i++)
                EMIT(mantissa[i]);
        }
        int e = exponent < 0 ? -exponent : exponent;
        EMIT('E');
        EMIT(exponent < 0 ? '-' : '+');
        if (e >= 100)
            EMIT((char)('0' + e / 100));
        if (e >= 10)
            EMIT((char)('0' + e / 10 % 10));
        EMIT((char)('0' + e % 10));
    } else if (exponent < 0) {
        EMIT('0');
        EMIT('.');
        for (int i = -1; i > exponent; i--)
            EMIT('0');
        for (int i = 0; i < n; i++)
            EMIT(mantissa[i]);
    } else {
        for (int i = 0; i <= exponent; i++)
            EMIT(i < n ? mantissa[i] : '0');
        if (n > exponent + 1) {
            EMIT('.');
            for (int i = exponent + 1; i < n; i++)
                EMIT(mantissa[i]);
        }
    }
#undef EMIT
    *o = 0;
}

static void put_number(TEXT *t, double value)
{
    char text[64];
    if (value != value) {
        put_ascii(t, value < 0 ? "-1.#IND" : "1.#QNAN");
        return;
    }
    if (value - value != 0) {
        put_ascii(t, value < 0 ? "-1.#INF" : "1.#INF");
        return;
    }
    format_number(text, sizeof(text), value, 15);
    if (strtod(text, nullptr) != value)
        format_number(text, sizeof(text), value, 17);
    put_ascii(t, text);
}

static void stringify(TEXT *t, void *value);

static void stringify_json(TEXT *t, JSON *j)
{
    switch (j->Type) {
    case JSON_NULL:
        put(t, L"null", 4);
        break;
    case JSON_BOOLEAN:
        put(t, j->Boolean ? L"true" : L"false", j->Boolean ? 4 : 5);
        break;
    case JSON_NUMBER:
        put_number(t, j->Number);
        break;
    case JSON_STRING: {
        UINT32 n;
        const WCHAR *s = WindowsGetStringRawBuffer(j->String, &n);
        put_quoted(t, s, n);
        break;
    }
    case JSON_ARRAY:
        AcquireSRWLockShared(&j->Lock);
        put(t, L"[", 1);
        for (UINT32 i = 0; i < j->Count; i++) {
            if (i)
                put(t, L",", 1);
            stringify(t, j->Items[i]);
        }
        put(t, L"]", 1);
        ReleaseSRWLockShared(&j->Lock);
        break;
    case JSON_OBJECT:
        AcquireSRWLockShared(&j->Lock);
        put(t, L"{", 1);
        for (UINT32 i = 0; i < j->Count; i++) {
            if (i)
                put(t, L",", 1);
            UINT32 n;
            const WCHAR *s = WindowsGetStringRawBuffer(j->Members[i].Name, &n);
            put_quoted(t, s, n);
            put(t, L":", 1);
            stringify(t, j->Members[i].Value);
        }
        put(t, L"}", 1);
        ReleaseSRWLockShared(&j->Lock);
        break;
    }
}

static void stringify(TEXT *t, void *value)
{
    JSON *j = ours(value);
    if (j) {
        stringify_json(t, j);
        return;
    }
    HSTRING text = nullptr;
    if (!value || FAILED(((VALUE_STRING)SLOT(value, SLOT_STRINGIFY))(value, &text))) {
        put(t, L"null", 4);
        return;
    }
    UINT32 n;
    const WCHAR *s = WindowsGetStringRawBuffer(text, &n);
    put(t, s, n);
    WindowsDeleteString(text);
}

static HRESULT text_string(TEXT *t, HSTRING *out)
{
    HRESULT hr = t->Failed ? E_OUTOFMEMORY : WindowsCreateString(t->Data ? t->Data : L"", (UINT32)t->Length, out);
    HeapFree(GetProcessHeap(), 0, t->Data);
    return hr;
}

/* ------------------------------------------------------------------ objects */

static const WRT_CLASS g_value_class, g_object_class, g_array_class;
extern const void *const JsonValueVtbls[], *const JsonObjectVtbls[], *const JsonArrayVtbls[];

static void json_destroy(WRT_OBJECT *object)
{
    JSON *j = (JSON *)object;
    if (j->String)
        WindowsDeleteString(j->String);
    for (UINT32 i = 0; i < j->Count; i++) {
        if (j->Type == JSON_OBJECT) {
            WindowsDeleteString(j->Members[i].Name);
            release(j->Members[i].Value);
        } else {
            release(j->Items[i]);
        }
    }
    HeapFree(GetProcessHeap(), 0, j->Members);
    HeapFree(GetProcessHeap(), 0, j->Items);
    HeapFree(GetProcessHeap(), 0, j);
}

static JSON *json_new(JSON_TYPE type)
{
    JSON *j = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*j));
    if (!j)
        return nullptr;
    const WRT_CLASS *class = type == JSON_OBJECT  ? &g_object_class
                             : type == JSON_ARRAY ? &g_array_class
                                                  : &g_value_class;
    const void *const *vtables = type == JSON_OBJECT  ? JsonObjectVtbls
                                 : type == JSON_ARRAY ? JsonArrayVtbls
                                                      : JsonValueVtbls;
    WrtAgileInit(&j->Object, class, vtables);
    InitializeSRWLock(&j->Lock);
    j->Type = type;
    return j;
}

/* room for one more member or element. */
static BOOL grow(JSON *j)
{
    if (j->Count < j->Capacity)
        return TRUE;
    UINT32 capacity = j->Capacity ? j->Capacity * 2 : 8;
    SIZE_T size = j->Type == JSON_OBJECT ? sizeof(MEMBER) : sizeof(IInspectable *);
    void **slot = j->Type == JSON_OBJECT ? (void **)&j->Members : (void **)&j->Items;
    void *grown = *slot ? HeapReAlloc(GetProcessHeap(), 0, *slot, capacity * size)
                        : HeapAlloc(GetProcessHeap(), 0, capacity * size);
    if (!grown)
        return FALSE;
    *slot = grown;
    j->Capacity = capacity;
    return TRUE;
}

static INT32 find(JSON *j, HSTRING name)
{
    for (UINT32 i = 0; i < j->Count; i++)
        if (same_name(j->Members[i].Name, name))
            return (INT32)i;
    return -1;
}

/* the value taken over; a name already there keeps its place. */
static HRESULT set_member(JSON *j, HSTRING name, IInspectable *value, BOOLEAN *replaced)
{
    INT32 at = find(j, name);
    if (replaced)
        *replaced = at >= 0;
    if (at >= 0) {
        release(j->Members[at].Value);
        j->Members[at].Value = value;
        return S_OK;
    }
    HSTRING copy;
    HRESULT hr = WindowsDuplicateString(name, &copy);
    if (FAILED(hr) || !grow(j)) {
        if (SUCCEEDED(hr))
            WindowsDeleteString(copy);
        release(value);
        return FAILED(hr) ? hr : E_OUTOFMEMORY;
    }
    j->Members[j->Count].Name = copy;
    j->Members[j->Count++].Value = value;
    return S_OK;
}

/* the IJsonValue of a value handed in, referenced. */
static HRESULT as_value(IUnknown *value, IInspectable **out)
{
    *out = nullptr;
    if (!value)
        return E_INVALIDARG;
    return value->lpVtbl->QueryInterface(value, &IID_IJsonValue, (void **)out);
}

/* ------------------------------------------------------------------ parsing */

typedef struct PARSER {
    const WCHAR *P, *End;
    HRESULT Error;
    UINT32 Depth;
} PARSER;

static void skip_space(PARSER *p)
{
    while (p->P < p->End && (*p->P == L' ' || *p->P == L'\t' || *p->P == L'\n' || *p->P == L'\r'))
        p->P++;
}

static int hex_digit(WCHAR c)
{
    if (c >= L'0' && c <= L'9')
        return c - L'0';
    if (c >= L'a' && c <= L'f')
        return c - L'a' + 10;
    if (c >= L'A' && c <= L'F')
        return c - L'A' + 10;
    return -1;
}

static HRESULT parse_string(PARSER *p, HSTRING *out)
{
    *out = nullptr;
    p->P++;
    const WCHAR *start = p->P;
    BOOL plain = TRUE;
    while (p->P < p->End && *p->P != L'"') {
        if (*p->P < 0x20)
            return WEB_E_INVALID_JSON_STRING;
        if (*p->P == L'\\') {
            plain = FALSE;
            p->P++;
            if (p->P == p->End)
                return WEB_E_INVALID_JSON_STRING;
        }
        p->P++;
    }
    if (p->P == p->End)
        return WEB_E_INVALID_JSON_STRING;
    const WCHAR *end = p->P++;
    if (plain)
        return WindowsCreateString(start, (UINT32)(end - start), out);
    WCHAR *buffer = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(end - start + 1) * sizeof(WCHAR));
    if (!buffer)
        return E_OUTOFMEMORY;
    UINT32 n = 0;
    HRESULT hr = S_OK;
    for (const WCHAR *s = start; s < end && SUCCEEDED(hr); s++) {
        if (*s != L'\\') {
            buffer[n++] = *s;
            continue;
        }
        switch (*++s) {
        case L'"': buffer[n++] = L'"'; break;
        case L'\\': buffer[n++] = L'\\'; break;
        case L'/': buffer[n++] = L'/'; break;
        case L'b': buffer[n++] = L'\b'; break;
        case L'f': buffer[n++] = L'\f'; break;
        case L'n': buffer[n++] = L'\n'; break;
        case L'r': buffer[n++] = L'\r'; break;
        case L't': buffer[n++] = L'\t'; break;
        case L'u': {
            if (end - s < 5) {
                hr = WEB_E_INVALID_JSON_STRING;
                break;
            }
            int value = 0;
            for (int i = 1; i <= 4; i++) {
                int d = hex_digit(s[i]);
                if (d < 0)
                    hr = WEB_E_INVALID_JSON_STRING;
                value = value << 4 | (d & 15);
            }
            buffer[n++] = (WCHAR)value;
            s += 4;
            break;
        }
        default:
            hr = WEB_E_INVALID_JSON_STRING;
        }
    }
    if (SUCCEEDED(hr))
        hr = WindowsCreateString(buffer, n, out);
    HeapFree(GetProcessHeap(), 0, buffer);
    return hr;
}

static HRESULT parse_number(PARSER *p, double *out)
{
    const WCHAR *start = p->P;
    if (p->P < p->End && *p->P == L'-')
        p->P++;
    if (p->P == p->End || *p->P < L'0' || *p->P > L'9')
        return WEB_E_INVALID_JSON_STRING;
    if (*p->P == L'0')
        p->P++;
    else
        while (p->P < p->End && *p->P >= L'0' && *p->P <= L'9')
            p->P++;
    if (p->P < p->End && *p->P == L'.') {
        p->P++;
        if (p->P == p->End || *p->P < L'0' || *p->P > L'9')
            return WEB_E_INVALID_JSON_STRING;
        while (p->P < p->End && *p->P >= L'0' && *p->P <= L'9')
            p->P++;
    }
    if (p->P < p->End && (*p->P == L'e' || *p->P == L'E')) {
        p->P++;
        if (p->P < p->End && (*p->P == L'+' || *p->P == L'-'))
            p->P++;
        if (p->P == p->End || *p->P < L'0' || *p->P > L'9')
            return WEB_E_INVALID_JSON_STRING;
        while (p->P < p->End && *p->P >= L'0' && *p->P <= L'9')
            p->P++;
    }
    SIZE_T n = (SIZE_T)(p->P - start);
    char small[64], *text = n < sizeof(small) ? small : HeapAlloc(GetProcessHeap(), 0, n + 1);
    if (!text)
        return E_OUTOFMEMORY;
    for (SIZE_T i = 0; i < n; i++)
        text[i] = (char)start[i];
    text[n] = 0;
    double value = strtod(text, nullptr);
    if (text != small)
        HeapFree(GetProcessHeap(), 0, text);
    if (value - value != 0)
        return WEB_E_INVALID_JSON_NUMBER;
    *out = value;
    return S_OK;
}

static BOOL literal(PARSER *p, const WCHAR *word)
{
    SIZE_T n = wcslen(word);
    if ((SIZE_T)(p->End - p->P) < n || memcmp(p->P, word, n * sizeof(WCHAR)))
        return FALSE;
    p->P += n;
    return TRUE;
}

static IInspectable *parse_value(PARSER *p);

static IInspectable *fail(PARSER *p, JSON *j, HRESULT hr)
{
    if (SUCCEEDED(p->Error))
        p->Error = hr;
    if (j)
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&j->Object));
    return nullptr;
}

static IInspectable *parse_container(PARSER *p, JSON_TYPE type)
{
    if (++p->Depth > 512)
        return fail(p, nullptr, WEB_E_INVALID_JSON_STRING);
    JSON *j = json_new(type);
    if (!j)
        return fail(p, nullptr, E_OUTOFMEMORY);
    WCHAR close = type == JSON_OBJECT ? L'}' : L']';
    p->P++;
    skip_space(p);
    if (p->P < p->End && *p->P == close) {
        p->P++;
        p->Depth--;
        return value_iface(j);
    }
    for (;;) {
        skip_space(p);
        HSTRING name = nullptr;
        if (type == JSON_OBJECT) {
            if (p->P == p->End || *p->P != L'"')
                return fail(p, j, WEB_E_INVALID_JSON_STRING);
            HRESULT hr = parse_string(p, &name);
            if (FAILED(hr))
                return fail(p, j, hr);
            skip_space(p);
            if (p->P == p->End || *p->P != L':') {
                WindowsDeleteString(name);
                return fail(p, j, WEB_E_INVALID_JSON_STRING);
            }
            p->P++;
        }
        IInspectable *value = parse_value(p);
        if (!value) {
            if (name)
                WindowsDeleteString(name);
            return fail(p, j, WEB_E_INVALID_JSON_STRING);
        }
        if (type == JSON_OBJECT) {
            HRESULT hr = set_member(j, name, value, nullptr);
            WindowsDeleteString(name);
            if (FAILED(hr))
                return fail(p, j, hr);
        } else {
            if (!grow(j)) {
                release(value);
                return fail(p, j, E_OUTOFMEMORY);
            }
            j->Items[j->Count++] = value;
        }
        skip_space(p);
        if (p->P < p->End && *p->P == L',') {
            p->P++;
            continue;
        }
        if (p->P < p->End && *p->P == close) {
            p->P++;
            p->Depth--;
            return value_iface(j);
        }
        return fail(p, j, WEB_E_INVALID_JSON_STRING);
    }
}

static IInspectable *parse_value(PARSER *p)
{
    skip_space(p);
    if (p->P == p->End)
        return fail(p, nullptr, WEB_E_INVALID_JSON_STRING);
    WCHAR c = *p->P;
    if (c == L'{')
        return parse_container(p, JSON_OBJECT);
    if (c == L'[')
        return parse_container(p, JSON_ARRAY);
    JSON *j;
    if (c == L'"') {
        HSTRING text;
        HRESULT hr = parse_string(p, &text);
        if (FAILED(hr))
            return fail(p, nullptr, hr);
        if (!(j = json_new(JSON_STRING))) {
            WindowsDeleteString(text);
            return fail(p, nullptr, E_OUTOFMEMORY);
        }
        j->String = text;
        return value_iface(j);
    }
    if (c == L'-' || (c >= L'0' && c <= L'9')) {
        double number;
        HRESULT hr = parse_number(p, &number);
        if (FAILED(hr))
            return fail(p, nullptr, hr);
        if (!(j = json_new(JSON_NUMBER)))
            return fail(p, nullptr, E_OUTOFMEMORY);
        j->Number = number;
        return value_iface(j);
    }
    if (literal(p, L"true") || literal(p, L"false")) {
        if (!(j = json_new(JSON_BOOLEAN)))
            return fail(p, nullptr, E_OUTOFMEMORY);
        j->Boolean = p->P[-1] == L'e' && p->P[-2] == L'u';
        return value_iface(j);
    }
    if (literal(p, L"null"))
        return (j = json_new(JSON_NULL)) ? value_iface(j) : fail(p, nullptr, E_OUTOFMEMORY);
    return fail(p, nullptr, WEB_E_INVALID_JSON_STRING);
}

/* the whole text as one value, of the type asked for when one is. */
static HRESULT parse(HSTRING text, INT32 want, IInspectable **out)
{
    *out = nullptr;
    UINT32 n;
    const WCHAR *s = WindowsGetStringRawBuffer(text, &n);
    PARSER p = {s, s + n, S_OK, 0};
    IInspectable *value = parse_value(&p);
    if (!value)
        return FAILED(p.Error) ? p.Error : WEB_E_INVALID_JSON_STRING;
    skip_space(&p);
    JSON *j = ours(value);
    if (p.P != p.End || (want >= 0 && (INT32)j->Type != want)) {
        release(value);
        return WEB_E_INVALID_JSON_STRING;
    }
    *out = value;
    return S_OK;
}

/* ------------------------------------------------------------------ IJsonValue */

static HRESULT STDMETHODCALLTYPE value_get_type(void *This, INT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = (INT32)json_of(This)->Type;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE value_stringify(void *This, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    TEXT t = {};
    stringify_json(&t, json_of(This));
    return text_string(&t, out);
}

static HRESULT STDMETHODCALLTYPE value_get_string(void *This, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    JSON *j = json_of(This);
    return j->Type == JSON_STRING ? WindowsDuplicateString(j->String, out) : E_ILLEGAL_METHOD_CALL;
}

static HRESULT STDMETHODCALLTYPE value_get_number(void *This, double *out)
{
    if (!out)
        return E_POINTER;
    JSON *j = json_of(This);
    *out = j->Type == JSON_NUMBER ? j->Number : 0;
    return j->Type == JSON_NUMBER ? S_OK : E_ILLEGAL_METHOD_CALL;
}

static HRESULT STDMETHODCALLTYPE value_get_boolean(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    JSON *j = json_of(This);
    *out = j->Type == JSON_BOOLEAN && j->Boolean;
    return j->Type == JSON_BOOLEAN ? S_OK : E_ILLEGAL_METHOD_CALL;
}

static HRESULT STDMETHODCALLTYPE value_get_array(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    JSON *j = json_of(This);
    if (j->Type != JSON_ARRAY)
        return E_ILLEGAL_METHOD_CALL;
    *out = WrtAgileIface(&j->Object);
    add_ref(*out);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE value_get_object(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    JSON *j = json_of(This);
    if (j->Type != JSON_OBJECT)
        return E_ILLEGAL_METHOD_CALL;
    *out = WrtAgileIface(&j->Object);
    add_ref(*out);
    return S_OK;
}

const void *const JsonValueVtbl[] = {WRT_SLOTS_INSPECTABLE, value_get_type,    value_stringify, value_get_string,
                                           value_get_number,      value_get_boolean, value_get_array, value_get_object};
static const void *const g_stringable_vtbl[] = {WRT_SLOTS_INSPECTABLE, value_stringify};

/* ------------------------------------------------------------------ IJsonObject */

/* the member of that name, referenced. */
static HRESULT member(JSON *j, HSTRING name, IInspectable **out)
{
    AcquireSRWLockShared(&j->Lock);
    INT32 at = find(j, name);
    *out = at >= 0 ? j->Members[at].Value : nullptr;
    add_ref(*out);
    ReleaseSRWLockShared(&j->Lock);
    return at >= 0 ? S_OK : WEB_E_JSON_VALUE_NOT_FOUND;
}

/* a member read through one of the getters of IJsonValue. */
static HRESULT member_as(void *This, HSTRING name, int slot, void *out)
{
    if (!out)
        return E_POINTER;
    IInspectable *value;
    HRESULT hr = member(json_of(This), name, &value);
    if (FAILED(hr))
        return hr;
    hr = ((VALUE_OBJECT)SLOT(value, slot))(value, out);
    release(value);
    return hr;
}

static HRESULT STDMETHODCALLTYPE object_get_value(void *This, HSTRING name, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    return member(json_of(This), name, out);
}

static HRESULT STDMETHODCALLTYPE object_set_value(void *This, HSTRING name, IUnknown *value)
{
    IInspectable *v;
    HRESULT hr = as_value(value, &v);
    if (FAILED(hr))
        return hr;
    JSON *j = json_of(This);
    AcquireSRWLockExclusive(&j->Lock);
    hr = set_member(j, name, v, nullptr);
    ReleaseSRWLockExclusive(&j->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE object_get_object(void *This, HSTRING name, void **out)
{
    if (out)
        *out = nullptr;
    return member_as(This, name, SLOT_OBJECT, out);
}

static HRESULT STDMETHODCALLTYPE object_get_array(void *This, HSTRING name, void **out)
{
    if (out)
        *out = nullptr;
    return member_as(This, name, SLOT_ARRAY, out);
}

static HRESULT STDMETHODCALLTYPE object_get_string(void *This, HSTRING name, HSTRING *out)
{
    if (out)
        *out = nullptr;
    return member_as(This, name, SLOT_STRING, out);
}

static HRESULT STDMETHODCALLTYPE object_get_number(void *This, HSTRING name, double *out)
{
    if (out)
        *out = 0;
    return member_as(This, name, SLOT_NUMBER, out);
}

static HRESULT STDMETHODCALLTYPE object_get_boolean(void *This, HSTRING name, BOOLEAN *out)
{
    if (out)
        *out = FALSE;
    return member_as(This, name, SLOT_BOOLEAN, out);
}

static const void *const g_object_vtbl[] = {WRT_SLOTS_INSPECTABLE, object_get_value,  object_set_value,
                                            object_get_object,     object_get_array,  object_get_string,
                                            object_get_number,     object_get_boolean};

/* IJsonObjectWithDefaultValues: a missing member gives the default, one of another type still fails. */
static HRESULT STDMETHODCALLTYPE defaults_get_value(void *This, HSTRING name, IInspectable *fallback,
                                                    IInspectable **out)
{
    if (!out)
        return E_POINTER;
    HRESULT hr = member(json_of(This), name, out);
    if (hr == WEB_E_JSON_VALUE_NOT_FOUND) {
        *out = fallback;
        add_ref(fallback);
        return S_OK;
    }
    return hr;
}

static HRESULT member_or(void *This, HSTRING name, int slot, void *out)
{
    IInspectable *value;
    HRESULT hr = member(json_of(This), name, &value);
    if (FAILED(hr))
        return hr;
    hr = ((VALUE_OBJECT)SLOT(value, slot))(value, out);
    release(value);
    return hr;
}

static HRESULT STDMETHODCALLTYPE defaults_get_object(void *This, HSTRING name, void *fallback, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    HRESULT hr = member_or(This, name, SLOT_OBJECT, out);
    if (hr == WEB_E_JSON_VALUE_NOT_FOUND) {
        *out = fallback;
        add_ref(fallback);
        return S_OK;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE defaults_get_string(void *This, HSTRING name, HSTRING fallback, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    HRESULT hr = member_or(This, name, SLOT_STRING, out);
    return hr == WEB_E_JSON_VALUE_NOT_FOUND ? WindowsDuplicateString(fallback, out) : hr;
}

static HRESULT STDMETHODCALLTYPE defaults_get_array(void *This, HSTRING name, void *fallback, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    HRESULT hr = member_or(This, name, SLOT_ARRAY, out);
    if (hr == WEB_E_JSON_VALUE_NOT_FOUND) {
        *out = fallback;
        add_ref(fallback);
        return S_OK;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE defaults_get_number(void *This, HSTRING name, double fallback, double *out)
{
    if (!out)
        return E_POINTER;
    *out = 0;
    HRESULT hr = member_or(This, name, SLOT_NUMBER, out);
    if (hr == WEB_E_JSON_VALUE_NOT_FOUND) {
        *out = fallback;
        return S_OK;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE defaults_get_boolean(void *This, HSTRING name, BOOLEAN fallback, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    *out = FALSE;
    HRESULT hr = member_or(This, name, SLOT_BOOLEAN, out);
    if (hr == WEB_E_JSON_VALUE_NOT_FOUND) {
        *out = fallback;
        return S_OK;
    }
    return hr;
}

static const void *const g_defaults_vtbl[] = {WRT_SLOTS_INSPECTABLE, defaults_get_value,  defaults_get_object,
                                              defaults_get_string,   defaults_get_array,  defaults_get_number,
                                              defaults_get_boolean};

/* ------------------------------------------------------------------ iterators and pairs */

typedef struct ITERATOR {
    WRT_AGILE Object;
    WRT_CLASS Class;
    IUnknown **Items;
    UINT32 Count, Index;
} ITERATOR;

static ITERATOR *iterator_of(void *iface)
{
    return (ITERATOR *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT STDMETHODCALLTYPE iterator_get_current(void *This, IUnknown **out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    *out = it->Index < it->Count ? it->Items[it->Index] : nullptr;
    add_ref(*out);
    return it->Index < it->Count ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE iterator_has_current(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    *out = it->Index < it->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_move_next(void *This, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    if (it->Index < it->Count)
        it->Index++;
    *out = it->Index < it->Count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_get_many(void *This, UINT32 capacity, IUnknown **items, UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    ITERATOR *it = iterator_of(This);
    UINT32 n = 0;
    while (n < capacity && it->Index < it->Count) {
        items[n] = it->Items[it->Index++];
        add_ref(items[n++]);
    }
    *actual = n;
    return S_OK;
}

static const void *const g_iterator_vtbl[] = {WRT_SLOTS_INSPECTABLE, iterator_get_current, iterator_has_current,
                                              iterator_move_next, iterator_get_many};

static void iterator_destroy(WRT_OBJECT *object)
{
    ITERATOR *it = (ITERATOR *)object;
    for (UINT32 i = 0; i < it->Count; i++)
        release(it->Items[i]);
    HeapFree(GetProcessHeap(), 0, it->Items);
    HeapFree(GetProcessHeap(), 0, it);
}

/* an iterator over items already referenced, which it takes over. */
static HRESULT iterator_new(const IID *iid, LPCWSTR name, IUnknown **items, UINT32 count, void **out)
{
    *out = nullptr;
    ITERATOR *it = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*it));
    if (!it) {
        for (UINT32 i = 0; i < count; i++)
            release(items[i]);
        HeapFree(GetProcessHeap(), 0, items);
        return E_OUTOFMEMORY;
    }
    it->Class = (WRT_CLASS){name, 1, {iid}, 0, iterator_destroy};
    const void *vtables[] = {g_iterator_vtbl};
    WrtAgileInit(&it->Object, &it->Class, vtables);
    it->Items = items;
    it->Count = count;
    *out = WrtAgileIface(&it->Object);
    return S_OK;
}

typedef struct PAIR {
    WRT_AGILE Object;
    HSTRING Key;
    IInspectable *Value;
} PAIR;

static HRESULT STDMETHODCALLTYPE pair_get_key(void *This, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    return WindowsDuplicateString(((PAIR *)((WRT_IFACE *)This)->Owner)->Key, out);
}

static HRESULT STDMETHODCALLTYPE pair_get_value(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = ((PAIR *)((WRT_IFACE *)This)->Owner)->Value;
    add_ref(*out);
    return S_OK;
}

static const void *const g_pair_vtbl[] = {WRT_SLOTS_INSPECTABLE, pair_get_key, pair_get_value};

static void pair_destroy(WRT_OBJECT *object)
{
    PAIR *pair = (PAIR *)object;
    WindowsDeleteString(pair->Key);
    release(pair->Value);
    HeapFree(GetProcessHeap(), 0, pair);
}

static const WRT_CLASS g_pair_class = {
    L"Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Data.Json.IJsonValue>",
    1,
    {&IID_IKeyValuePair_String_IJsonValue},
    0,
    pair_destroy};

static IUnknown *pair_new(HSTRING key, IInspectable *value)
{
    PAIR *pair = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pair));
    if (!pair || FAILED(WindowsDuplicateString(key, &pair->Key))) {
        HeapFree(GetProcessHeap(), 0, pair);
        return nullptr;
    }
    const void *vtables[] = {g_pair_vtbl};
    WrtAgileInit(&pair->Object, &g_pair_class, vtables);
    pair->Value = value;
    add_ref(value);
    return (IUnknown *)WrtAgileIface(&pair->Object);
}

/* ------------------------------------------------------------------ IMap and IIterable of an object */

static HRESULT STDMETHODCALLTYPE map_lookup(void *This, HSTRING key, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    HRESULT hr = member(json_of(This), key, out);
    return hr == WEB_E_JSON_VALUE_NOT_FOUND ? E_BOUNDS_ : hr;
}

static HRESULT STDMETHODCALLTYPE map_get_size(void *This, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    JSON *j = json_of(This);
    AcquireSRWLockShared(&j->Lock);
    *out = j->Count;
    ReleaseSRWLockShared(&j->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE map_has_key(void *This, HSTRING key, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    JSON *j = json_of(This);
    AcquireSRWLockShared(&j->Lock);
    *out = find(j, key) >= 0;
    ReleaseSRWLockShared(&j->Lock);
    return S_OK;
}

static HRESULT view_new(JSON *j, void **out);

static HRESULT STDMETHODCALLTYPE map_get_view(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    return view_new(json_of(This), out);
}

/* a view too small to split gives no halves, as the collections of windows do. */
static HRESULT STDMETHODCALLTYPE map_split(void *This, void **first, void **second)
{
    if (!first || !second)
        return E_POINTER;
    *first = *second = nullptr;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE map_insert(void *This, HSTRING key, IUnknown *value, BOOLEAN *replaced)
{
    if (!replaced)
        return E_POINTER;
    IInspectable *v;
    HRESULT hr = as_value(value, &v);
    if (FAILED(hr))
        return hr;
    JSON *j = json_of(This);
    AcquireSRWLockExclusive(&j->Lock);
    hr = set_member(j, key, v, replaced);
    ReleaseSRWLockExclusive(&j->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE map_remove(void *This, HSTRING key)
{
    JSON *j = json_of(This);
    AcquireSRWLockExclusive(&j->Lock);
    INT32 at = find(j, key);
    if (at >= 0) {
        WindowsDeleteString(j->Members[at].Name);
        release(j->Members[at].Value);
        memmove(j->Members + at, j->Members + at + 1, (j->Count - (UINT32)at - 1) * sizeof(MEMBER));
        j->Count--;
    }
    ReleaseSRWLockExclusive(&j->Lock);
    return at >= 0 ? S_OK : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE map_clear(void *This)
{
    JSON *j = json_of(This);
    AcquireSRWLockExclusive(&j->Lock);
    for (UINT32 i = 0; i < j->Count; i++) {
        WindowsDeleteString(j->Members[i].Name);
        release(j->Members[i].Value);
    }
    j->Count = 0;
    ReleaseSRWLockExclusive(&j->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE map_first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    JSON *j = json_of(This);
    AcquireSRWLockShared(&j->Lock);
    UINT32 count = j->Count;
    IUnknown **items = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (count ? count : 1) * sizeof(IUnknown *));
    HRESULT hr = items ? S_OK : E_OUTOFMEMORY;
    for (UINT32 i = 0; i < count && SUCCEEDED(hr); i++)
        if (!(items[i] = pair_new(j->Members[i].Name, j->Members[i].Value)))
            hr = E_OUTOFMEMORY;
    ReleaseSRWLockShared(&j->Lock);
    if (FAILED(hr)) {
        for (UINT32 i = 0; items && i < count; i++)
            release(items[i]);
        HeapFree(GetProcessHeap(), 0, items);
        return hr;
    }
    return iterator_new(&IID_IIterator_Pair_String_IJsonValue,
                        L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<"
                        L"String, Windows.Data.Json.IJsonValue>>",
                        items, count, out);
}

static const void *const g_map_vtbl[] = {WRT_SLOTS_INSPECTABLE, map_lookup, map_get_size, map_has_key,
                                         map_get_view,          map_insert, map_remove,   map_clear};
static const void *const g_pairs_vtbl[] = {WRT_SLOTS_INSPECTABLE, map_first};

/* ------------------------------------------------------------------ IJsonArray, IVector and IIterable */

static HRESULT element(JSON *j, UINT32 index, IInspectable **out)
{
    AcquireSRWLockShared(&j->Lock);
    *out = index < j->Count ? j->Items[index] : nullptr;
    add_ref(*out);
    ReleaseSRWLockShared(&j->Lock);
    return *out ? S_OK : E_BOUNDS_;
}

static HRESULT element_as(void *This, UINT32 index, int slot, void *out)
{
    if (!out)
        return E_POINTER;
    IInspectable *value;
    HRESULT hr = element(json_of(This), index, &value);
    if (FAILED(hr))
        return hr;
    hr = ((VALUE_OBJECT)SLOT(value, slot))(value, out);
    release(value);
    return hr;
}

static HRESULT STDMETHODCALLTYPE array_get_object(void *This, UINT32 index, void **out)
{
    if (out)
        *out = nullptr;
    return element_as(This, index, SLOT_OBJECT, out);
}

static HRESULT STDMETHODCALLTYPE array_get_array(void *This, UINT32 index, void **out)
{
    if (out)
        *out = nullptr;
    return element_as(This, index, SLOT_ARRAY, out);
}

static HRESULT STDMETHODCALLTYPE array_get_string(void *This, UINT32 index, HSTRING *out)
{
    if (out)
        *out = nullptr;
    return element_as(This, index, SLOT_STRING, out);
}

static HRESULT STDMETHODCALLTYPE array_get_number(void *This, UINT32 index, double *out)
{
    if (out)
        *out = 0;
    return element_as(This, index, SLOT_NUMBER, out);
}

static HRESULT STDMETHODCALLTYPE array_get_boolean(void *This, UINT32 index, BOOLEAN *out)
{
    if (out)
        *out = FALSE;
    return element_as(This, index, SLOT_BOOLEAN, out);
}

static const void *const g_array_vtbl[] = {WRT_SLOTS_INSPECTABLE, array_get_object, array_get_array,
                                           array_get_string,      array_get_number, array_get_boolean};

static HRESULT STDMETHODCALLTYPE vector_get_at(void *This, UINT32 index, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    return element(json_of(This), index, out);
}

static HRESULT STDMETHODCALLTYPE vector_get_size(void *This, UINT32 *out)
{
    return map_get_size(This, out);
}

static HRESULT STDMETHODCALLTYPE vector_get_view(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    return view_new(json_of(This), out);
}

static IUnknown *identity(void *p)
{
    IUnknown *unknown = nullptr;
    if (p && SUCCEEDED(((IUnknown *)p)->lpVtbl->QueryInterface(p, &IID_IUnknown, (void **)&unknown)))
        unknown->lpVtbl->Release(unknown);
    return unknown;
}

static HRESULT STDMETHODCALLTYPE vector_index_of(void *This, IUnknown *value, UINT32 *index, BOOLEAN *found)
{
    if (!index || !found)
        return E_POINTER;
    JSON *j = json_of(This);
    IUnknown *want = identity(value);
    *index = 0;
    *found = FALSE;
    AcquireSRWLockShared(&j->Lock);
    for (UINT32 i = 0; i < j->Count && !*found; i++)
        if (identity(j->Items[i]) == want) {
            *index = i;
            *found = TRUE;
        }
    ReleaseSRWLockShared(&j->Lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vector_set_at(void *This, UINT32 index, IUnknown *value)
{
    IInspectable *v;
    HRESULT hr = as_value(value, &v);
    if (FAILED(hr))
        return hr;
    JSON *j = json_of(This);
    AcquireSRWLockExclusive(&j->Lock);
    if (index < j->Count) {
        release(j->Items[index]);
        j->Items[index] = v;
        v = nullptr;
    } else {
        hr = E_BOUNDS_;
    }
    ReleaseSRWLockExclusive(&j->Lock);
    release(v);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vector_insert_at(void *This, UINT32 index, IUnknown *value)
{
    IInspectable *v;
    HRESULT hr = as_value(value, &v);
    if (FAILED(hr))
        return hr;
    JSON *j = json_of(This);
    AcquireSRWLockExclusive(&j->Lock);
    if (index > j->Count)
        hr = E_BOUNDS_;
    else if (!grow(j))
        hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) {
        memmove(j->Items + index + 1, j->Items + index, (j->Count - index) * sizeof(*j->Items));
        j->Items[index] = v;
        j->Count++;
        v = nullptr;
    }
    ReleaseSRWLockExclusive(&j->Lock);
    release(v);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vector_remove_at(void *This, UINT32 index)
{
    JSON *j = json_of(This);
    IInspectable *gone = nullptr;
    AcquireSRWLockExclusive(&j->Lock);
    if (index < j->Count) {
        gone = j->Items[index];
        memmove(j->Items + index, j->Items + index + 1, (j->Count - index - 1) * sizeof(*j->Items));
        j->Count--;
    }
    ReleaseSRWLockExclusive(&j->Lock);
    if (!gone)
        return E_BOUNDS_;
    release(gone);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vector_append(void *This, IUnknown *value)
{
    JSON *j = json_of(This);
    AcquireSRWLockShared(&j->Lock);
    UINT32 count = j->Count;
    ReleaseSRWLockShared(&j->Lock);
    return vector_insert_at(This, count, value);
}

static HRESULT STDMETHODCALLTYPE vector_remove_at_end(void *This)
{
    JSON *j = json_of(This);
    AcquireSRWLockShared(&j->Lock);
    UINT32 count = j->Count;
    ReleaseSRWLockShared(&j->Lock);
    return count ? vector_remove_at(This, count - 1) : E_BOUNDS_;
}

static HRESULT STDMETHODCALLTYPE vector_clear(void *This)
{
    JSON *j = json_of(This);
    AcquireSRWLockExclusive(&j->Lock);
    IInspectable **items = j->Items;
    UINT32 count = j->Count;
    j->Items = nullptr;
    j->Count = j->Capacity = 0;
    ReleaseSRWLockExclusive(&j->Lock);
    for (UINT32 i = 0; i < count; i++)
        release(items[i]);
    HeapFree(GetProcessHeap(), 0, items);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vector_get_many(void *This, UINT32 start, UINT32 capacity, IInspectable **items,
                                                 UINT32 *actual)
{
    if (!actual || (capacity && !items))
        return E_POINTER;
    JSON *j = json_of(This);
    *actual = 0;
    AcquireSRWLockShared(&j->Lock);
    HRESULT hr = start > j->Count ? E_BOUNDS_ : S_OK;
    for (UINT32 i = start; SUCCEEDED(hr) && i < j->Count && *actual < capacity; i++) {
        items[*actual] = j->Items[i];
        add_ref(items[(*actual)++]);
    }
    ReleaseSRWLockShared(&j->Lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE vector_replace_all(void *This, UINT32 count, IUnknown **values)
{
    if (count && !values)
        return E_POINTER;
    vector_clear(This);
    for (UINT32 i = 0; i < count; i++) {
        HRESULT hr = vector_append(This, values[i]);
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE vector_first(void *This, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    JSON *j = json_of(This);
    AcquireSRWLockShared(&j->Lock);
    UINT32 count = j->Count;
    IUnknown **items = HeapAlloc(GetProcessHeap(), 0, (count ? count : 1) * sizeof(IUnknown *));
    for (UINT32 i = 0; items && i < count; i++) {
        items[i] = (IUnknown *)j->Items[i];
        add_ref(items[i]);
    }
    ReleaseSRWLockShared(&j->Lock);
    if (!items)
        return E_OUTOFMEMORY;
    return iterator_new(&IID_IIterator_IJsonValue,
                        L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Json.IJsonValue>", items, count, out);
}

static const void *const g_vector_vtbl[] = {
    WRT_SLOTS_INSPECTABLE, vector_get_at,    vector_get_size, vector_get_view, vector_index_of,      vector_set_at,
    vector_insert_at,      vector_remove_at, vector_append,   vector_clear,    vector_remove_at_end, vector_get_many,
    vector_replace_all};
static const void *const g_elements_vtbl[] = {WRT_SLOTS_INSPECTABLE, vector_first};

/* ------------------------------------------------------------------ classes */

static const WRT_CLASS g_value_class = {
    L"Windows.Data.Json.JsonValue", 3, {&IID_IJsonValue, &IID_IWrtStringable, &IID_IWeakReferenceSource},
    1u << 2,                       json_destroy};
const void *const JsonValueVtbls[] = {JsonValueVtbl, g_stringable_vtbl, &WrtWeakSourceVtbl};

static const WRT_CLASS g_object_class = {L"Windows.Data.Json.JsonObject",
                                         7,
                                         {&IID_IJsonObject, &IID_IJsonValue, &IID_IMap_String_IJsonValue,
                                          &IID_IIterable_Pair_String_IJsonValue, &IID_IJsonObjectWithDefaultValues,
                                          &IID_IWrtStringable, &IID_IWeakReferenceSource},
                                         1u << 6,
                                         json_destroy};
const void *const JsonObjectVtbls[] = {g_object_vtbl,   JsonValueVtbl,      g_map_vtbl,       g_pairs_vtbl,
                                             g_defaults_vtbl, g_stringable_vtbl, &WrtWeakSourceVtbl};

static const WRT_CLASS g_array_class = {L"Windows.Data.Json.JsonArray",
                                        6,
                                        {&IID_IJsonArray, &IID_IJsonValue, &IID_IVector_IJsonValue,
                                         &IID_IIterable_IJsonValue, &IID_IWrtStringable, &IID_IWeakReferenceSource},
                                        1u << 5,
                                        json_destroy};
const void *const JsonArrayVtbls[] = {g_array_vtbl,      JsonValueVtbl,      g_vector_vtbl,
                                            g_elements_vtbl,   g_stringable_vtbl, &WrtWeakSourceVtbl};

/* ------------------------------------------------------------------ views */

static const void *const g_map_view_vtbl[] = {WRT_SLOTS_INSPECTABLE, map_lookup, map_get_size, map_has_key, map_split};
static const void *const g_vector_view_vtbl[] = {WRT_SLOTS_INSPECTABLE, vector_get_at, vector_get_size,
                                                 vector_index_of, vector_get_many};

static const WRT_CLASS g_map_view_class = {
    L"Windows.Foundation.Collections.IMapView`2<String, Windows.Data.Json.IJsonValue>",
    2,
    {&IID_IMapView_String_IJsonValue, &IID_IIterable_Pair_String_IJsonValue},
    0,
    json_destroy};
static const WRT_CLASS g_vector_view_class = {
    L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Json.IJsonValue>",
    2,
    {&IID_IVectorView_IJsonValue, &IID_IIterable_IJsonValue},
    0,
    json_destroy};

/* a copy of the members or elements as they are now, which no change to the container reaches. */
static HRESULT view_new(JSON *j, void **out)
{
    *out = nullptr;
    JSON *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v)
        return E_OUTOFMEMORY;
    BOOL object = j->Type == JSON_OBJECT;
    const void *vtables[] = {object ? g_map_view_vtbl : g_vector_view_vtbl, object ? g_pairs_vtbl : g_elements_vtbl};
    WrtAgileInit(&v->Object, object ? &g_map_view_class : &g_vector_view_class, vtables);
    InitializeSRWLock(&v->Lock);
    v->Type = j->Type;
    HRESULT hr = S_OK;
    AcquireSRWLockShared(&j->Lock);
    for (UINT32 i = 0; i < j->Count && SUCCEEDED(hr); i++) {
        if (!grow(v)) {
            hr = E_OUTOFMEMORY;
        } else if (object) {
            hr = WindowsDuplicateString(j->Members[i].Name, &v->Members[v->Count].Name);
            if (SUCCEEDED(hr)) {
                v->Members[v->Count].Value = j->Members[i].Value;
                add_ref(v->Members[v->Count++].Value);
            }
        } else {
            v->Items[v->Count] = j->Items[i];
            add_ref(v->Items[v->Count++]);
        }
    }
    ReleaseSRWLockShared(&j->Lock);
    if (FAILED(hr)) {
        WrtAgileRelease((WRT_IFACE *)WrtAgileIface(&v->Object));
        return hr;
    }
    *out = WrtAgileIface(&v->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ factories */

typedef struct FACTORY {
    WRT_AGILE Object;
} FACTORY;

static void factory_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static HRESULT factory_new(const WRT_CLASS *class, const void *const *vtables, IActivationFactory **out)
{
    FACTORY *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    WrtAgileInit(&f->Object, class, vtables);
    *out = (IActivationFactory *)WrtAgileIface(&f->Object);
    return S_OK;
}

/* the default interface of a container made by a factory. */
static HRESULT container_new(JSON_TYPE type, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    JSON *j = json_new(type);
    *out = j ? WrtAgileIface(&j->Object) : nullptr;
    return j ? S_OK : E_OUTOFMEMORY;
}

/* the default interface of a parsed container, from the IJsonValue parse gives. */
static HRESULT parse_container_text(HSTRING text, JSON_TYPE type, void **out)
{
    IInspectable *value;
    HRESULT hr = parse(text, (INT32)type, &value);
    if (FAILED(hr))
        return hr;
    *out = WrtAgileIface(&ours(value)->Object);
    return S_OK;
}

static HRESULT try_parse(HSTRING text, JSON_TYPE type, void **out, BOOLEAN *succeeded)
{
    if (!out || !succeeded)
        return E_POINTER;
    *out = nullptr;
    HRESULT hr = parse_container_text(text, type, out);
    *succeeded = SUCCEEDED(hr);
    if (FAILED(hr) && hr != E_OUTOFMEMORY)
        return container_new(type, (IInspectable **)out);
    return hr == E_OUTOFMEMORY ? hr : S_OK;
}

static HRESULT STDMETHODCALLTYPE object_activate(void *This, IInspectable **out)
{
    return container_new(JSON_OBJECT, out);
}

static HRESULT STDMETHODCALLTYPE object_parse(void *This, HSTRING text, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    return parse_container_text(text, JSON_OBJECT, out);
}

static HRESULT STDMETHODCALLTYPE object_try_parse(void *This, HSTRING text, void **out, BOOLEAN *succeeded)
{
    return try_parse(text, JSON_OBJECT, out, succeeded);
}

static const void *const g_activate_object_vtbl[] = {WRT_SLOTS_INSPECTABLE, object_activate};
static const void *const g_object_statics_vtbl[] = {WRT_SLOTS_INSPECTABLE, object_parse, object_try_parse};
static const WRT_CLASS g_object_factory = {nullptr, 2, {&IID_IActivationFactory, &IID_IJsonObjectStatics}, 0,
                                           factory_destroy};

HRESULT JsonObjectFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_activate_object_vtbl, g_object_statics_vtbl};
    return factory_new(&g_object_factory, vtables, out);
}

static HRESULT STDMETHODCALLTYPE array_activate(void *This, IInspectable **out)
{
    return container_new(JSON_ARRAY, out);
}

static HRESULT STDMETHODCALLTYPE array_parse(void *This, HSTRING text, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    return parse_container_text(text, JSON_ARRAY, out);
}

static HRESULT STDMETHODCALLTYPE array_try_parse(void *This, HSTRING text, void **out, BOOLEAN *succeeded)
{
    return try_parse(text, JSON_ARRAY, out, succeeded);
}

static const void *const g_activate_array_vtbl[] = {WRT_SLOTS_INSPECTABLE, array_activate};
static const void *const g_array_statics_vtbl[] = {WRT_SLOTS_INSPECTABLE, array_parse, array_try_parse};
static const WRT_CLASS g_array_factory = {nullptr, 2, {&IID_IActivationFactory, &IID_IJsonArrayStatics}, 0,
                                          factory_destroy};

HRESULT JsonArrayFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_activate_array_vtbl, g_array_statics_vtbl};
    return factory_new(&g_array_factory, vtables, out);
}

static HRESULT STDMETHODCALLTYPE value_activate(void *This, IInspectable **out)
{
    if (out)
        *out = nullptr;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE value_parse(void *This, HSTRING text, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    return parse(text, -1, out);
}

static HRESULT STDMETHODCALLTYPE value_try_parse(void *This, HSTRING text, IInspectable **out, BOOLEAN *succeeded)
{
    if (!out || !succeeded)
        return E_POINTER;
    HRESULT hr = parse(text, -1, out);
    *succeeded = SUCCEEDED(hr);
    if (FAILED(hr) && hr != E_OUTOFMEMORY) {
        JSON *j = json_new(JSON_NULL);
        *out = j ? value_iface(j) : nullptr;
        return j ? S_OK : E_OUTOFMEMORY;
    }
    return hr;
}

static HRESULT new_value(JSON_TYPE type, IInspectable **out, JSON **made)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    JSON *j = json_new(type);
    if (!j)
        return E_OUTOFMEMORY;
    *made = j;
    *out = value_iface(j);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE value_create_boolean(void *This, BOOLEAN value, IInspectable **out)
{
    JSON *j;
    HRESULT hr = new_value(JSON_BOOLEAN, out, &j);
    if (SUCCEEDED(hr))
        j->Boolean = value != 0;
    return hr;
}

static HRESULT STDMETHODCALLTYPE value_create_number(void *This, double value, IInspectable **out)
{
    JSON *j;
    HRESULT hr = new_value(JSON_NUMBER, out, &j);
    if (SUCCEEDED(hr))
        j->Number = value;
    return hr;
}

static HRESULT STDMETHODCALLTYPE value_create_string(void *This, HSTRING value, IInspectable **out)
{
    JSON *j;
    HRESULT hr = new_value(JSON_STRING, out, &j);
    if (SUCCEEDED(hr) && FAILED(hr = WindowsDuplicateString(value, &j->String))) {
        release(*out);
        *out = nullptr;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE value_create_null(void *This, IInspectable **out)
{
    JSON *j;
    return new_value(JSON_NULL, out, &j);
}

static const void *const g_activate_value_vtbl[] = {WRT_SLOTS_INSPECTABLE, value_activate};
static const void *const g_value_statics_vtbl[] = {WRT_SLOTS_INSPECTABLE, value_parse,         value_try_parse,
                                                   value_create_boolean,  value_create_number, value_create_string};
static const void *const g_value_statics2_vtbl[] = {WRT_SLOTS_INSPECTABLE, value_create_null};
static const WRT_CLASS g_value_factory = {
    nullptr, 3, {&IID_IActivationFactory, &IID_IJsonValueStatics, &IID_IJsonValueStatics2}, 0, factory_destroy};

HRESULT JsonValueFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_activate_value_vtbl, g_value_statics_vtbl, g_value_statics2_vtbl};
    return factory_new(&g_value_factory, vtables, out);
}

/* JsonErrorStatus: Unknown, InvalidJsonString, InvalidJsonNumber, JsonValueNotFound, ImplementationLimit. */
static HRESULT STDMETHODCALLTYPE error_get_status(void *This, INT32 hresult, INT32 *out)
{
    if (!out)
        return E_POINTER;
    UINT32 code = (UINT32)hresult;
    *out = code >= 0x83750007 && code <= 0x8375000A ? (INT32)(code - 0x83750006) : 0;
    return S_OK;
}

static const void *const g_error_statics_vtbl[] = {WRT_SLOTS_INSPECTABLE, error_get_status};
static const WRT_CLASS g_error_factory = {nullptr, 2, {&IID_IActivationFactory, &IID_IJsonErrorStatics2}, 0,
                                          factory_destroy};

HRESULT JsonErrorFactory(IActivationFactory **out)
{
    static const void *const vtables[] = {g_activate_value_vtbl, g_error_statics_vtbl};
    return factory_new(&g_error_factory, vtables, out);
}
