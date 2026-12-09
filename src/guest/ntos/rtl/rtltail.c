#include "../ntos.h"

/* string and memory routines of the kernel's rtl drivers import. */
#define STATUS_BUFFER_TOO_SMALL_ ((NTSTATUS)0xC0000023L)
#define STATUS_INVALID_PARAMETER_ ((NTSTATUS)0xC000000DL)

CHAR NTAPI RtlUpperChar(CHAR c);
WCHAR NTAPI RtlUpcaseUnicodeChar(WCHAR c);

BOOLEAN NTAPI RtlIsZeroMemory(const void *buffer, SIZE_T length)
{
    const UCHAR *p = buffer;
    for (SIZE_T i = 0; i < length; i++)
        if (p[i])
            return FALSE;
    return TRUE;
}

LONG NTAPI RtlCompareString(const STRING *a, const STRING *b, BOOLEAN case_insensitive)
{
    USHORT n = a->Length < b->Length ? a->Length : b->Length;
    for (USHORT i = 0; i < n; i++) {
        CHAR x = a->Buffer[i], y = b->Buffer[i];
        if (case_insensitive) {
            x = RtlUpperChar(x);
            y = RtlUpperChar(y);
        }
        if (x != y)
            return (LONG)(UCHAR)x - (LONG)(UCHAR)y;
    }
    return (LONG)a->Length - (LONG)b->Length;
}

BOOLEAN NTAPI RtlPrefixString(const STRING *prefix, const STRING *string, BOOLEAN case_insensitive)
{
    if (prefix->Length > string->Length)
        return FALSE;
    for (USHORT i = 0; i < prefix->Length; i++) {
        CHAR x = prefix->Buffer[i], y = string->Buffer[i];
        if (case_insensitive ? RtlUpperChar(x) != RtlUpperChar(y) : x != y)
            return FALSE;
    }
    return TRUE;
}

void NTAPI RtlUpperString(PSTRING dst, const STRING *src)
{
    USHORT n = src->Length < dst->MaximumLength ? src->Length : dst->MaximumLength;
    for (USHORT i = 0; i < n; i++)
        dst->Buffer[i] = RtlUpperChar(src->Buffer[i]);
    dst->Length = n;
}

NTSTATUS NTAPI RtlAppendStringToString(PSTRING dst, const STRING *src)
{
    if (!src->Length)
        return STATUS_SUCCESS;
    if ((ULONG)dst->Length + src->Length > dst->MaximumLength)
        return STATUS_BUFFER_TOO_SMALL_;
    memmove(dst->Buffer + dst->Length, src->Buffer, src->Length);
    dst->Length += src->Length;
    return STATUS_SUCCESS;
}

/* the first occurrence of the substring, case blind when asked, or nullptr. */
PWCHAR NTAPI RtlFindUnicodeSubstring(PCUNICODE_STRING full, PCUNICODE_STRING search, BOOLEAN case_insensitive)
{
    USHORT n = full->Length / sizeof(WCHAR), m = search->Length / sizeof(WCHAR);
    if (!m || m > n)
        return nullptr;
    for (USHORT i = 0; i + m <= n; i++) {
        USHORT k = 0;
        for (; k < m; k++) {
            WCHAR x = full->Buffer[i + k], y = search->Buffer[k];
            if (case_insensitive ? RtlUpcaseUnicodeChar(x) != RtlUpcaseUnicodeChar(y) : x != y)
                break;
        }
        if (k == m)
            return full->Buffer + i;
    }
    return nullptr;
}

/* blanks, a sign, then 0x 0o 0b or the base given; the digits stop at the first that is not one. */
NTSTATUS NTAPI RtlUnicodeStringToInt64(PCUNICODE_STRING string, ULONG base, LONGLONG *number, PWSTR *end)
{
    const WCHAR *s = string->Buffer, *e = s + string->Length / sizeof(WCHAR);
    while (s < e && *s <= L' ')
        s++;
    BOOLEAN negative = FALSE;
    if (s < e && (*s == L'+' || *s == L'-'))
        negative = *s++ == L'-';
    if (!base) {
        base = 10;
        if (e - s >= 2 && s[0] == L'0') {
            WCHAR c = s[1] | 0x20;
            base = c == L'x' ? 16 : c == L'o' ? 8 : c == L'b' ? 2 : 10;
            if (base != 10)
                s += 2;
        }
    } else if (base != 2 && base != 8 && base != 10 && base != 16) {
        return STATUS_INVALID_PARAMETER_;
    }
    ULONG64 value = 0;
    for (; s < e; s++) {
        WCHAR c = *s;
        ULONG d = c >= L'0' && c <= L'9' ? c - L'0' : (c | 0x20) >= L'a' && (c | 0x20) <= L'f' ? (c | 0x20) - L'a' + 10 : 99;
        if (d >= base)
            break;
        value = value * base + d;
    }
    if (end)
        *end = (PWSTR)s;
    *number = negative ? -(LONG64)value : (LONG64)value;
    return STATUS_SUCCESS;
}

ULONG64 NTAPI RtlGetEnabledExtendedFeatures(ULONG64 mask)
{
    return mask & (SharedUserData->XState.EnabledFeatures | SharedUserData->XState.EnabledSupervisorFeatures);
}

ULONG NTAPI RtlGetActiveConsoleId(void)
{
    return SharedUserData->ActiveConsoleId;
}

BOOLEAN NTAPI RtlIsMultiSessionSku(void)
{
    return (SharedUserData->SharedDataFlags & 0x100) != 0;
}
