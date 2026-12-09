#include "../ntos.h"

/* string, number, checksum, address and message routines of the kernel's rtl that drivers import. */
#define STATUS_INVALID_PARAMETER_ ((NTSTATUS)0xC000000DL)
#define STATUS_BUFFER_OVERFLOW_ ((NTSTATUS)0x80000005L)
#define STATUS_MESSAGE_NOT_FOUND_ ((NTSTATUS)0xC0000109L)
#define STATUS_RESOURCE_DATA_NOT_FOUND_ ((NTSTATUS)0xC0000089L)
#define STATUS_RESOURCE_TYPE_NOT_FOUND_ ((NTSTATUS)0xC000008AL)
#define STATUS_RESOURCE_NAME_NOT_FOUND_ ((NTSTATUS)0xC000008BL)
#define STATUS_RESOURCE_LANG_NOT_FOUND_ ((NTSTATUS)0xC0000204L)

NTSTATUS NTAPI RtlMultiByteToUnicodeN(PWCH dst, ULONG dst_bytes, PULONG written, const CHAR *src, ULONG src_bytes);
NTSTATUS NTAPI RtlUnicodeToMultiByteN(PCHAR dst, ULONG dst_bytes, PULONG written, PCWCH src, ULONG src_bytes);
WCHAR NTAPI RtlUpcaseUnicodeChar(WCHAR c);
WCHAR NTAPI RtlDowncaseUnicodeChar(WCHAR c);
void NTAPI RtlFreeAnsiString(PANSI_STRING s);

/* through the ansi code page: a character with no upper case form there stays as it is. */
CHAR NTAPI RtlUpperChar(CHAR c)
{
    if (c >= 'a' && c <= 'z')
        return (CHAR)(c - 'a' + 'A');
    if ((UCHAR)c < 0x80)
        return c;
    WCHAR w;
    ULONG n = 0;
    if (!NT_SUCCESS(RtlMultiByteToUnicodeN(&w, sizeof(w), &n, &c, 1)) || n != sizeof(w))
        return c;
    w = RtlUpcaseUnicodeChar(w);
    CHAR out[2];
    if (!NT_SUCCESS(RtlUnicodeToMultiByteN(out, sizeof(out), &n, &w, sizeof(w))) || n != 1)
        return c;
    return out[0];
}

BOOLEAN NTAPI RtlEqualString(const STRING *a, const STRING *b, BOOLEAN case_insensitive)
{
    if (a->Length != b->Length)
        return FALSE;
    for (USHORT i = 0; i < a->Length; i++) {
        CHAR x = a->Buffer[i], y = b->Buffer[i];
        if (case_insensitive) {
            x = RtlUpperChar(x);
            y = RtlUpperChar(y);
        }
        if (x != y)
            return FALSE;
    }
    return TRUE;
}

void NTAPI RtlFreeOemString(POEM_STRING s)
{
    RtlFreeAnsiString(s);
}

NTSTATUS NTAPI RtlDowncaseUnicodeString(PUNICODE_STRING dst, PCUNICODE_STRING src, BOOLEAN allocate)
{
    if (allocate) {
        dst->Buffer = MimeRtlAllocate(src->Length ? src->Length : 1);
        if (!dst->Buffer)
            return STATUS_NO_MEMORY;
        dst->MaximumLength = src->Length;
    } else if (src->Length > dst->MaximumLength) {
        return STATUS_BUFFER_OVERFLOW_;
    }
    for (USHORT i = 0; i < src->Length / sizeof(WCHAR); i++)
        dst->Buffer[i] = RtlDowncaseUnicodeChar(src->Buffer[i]);
    dst->Length = src->Length;
    return STATUS_SUCCESS;
}

/* the reflected polynomial 0xEDB88320, the partial crc and the result inverted, as RtlComputeCrc32 gives it. */
ULONG NTAPI RtlComputeCrc32(ULONG partial, const void *buffer, ULONG length)
{
    const UCHAR *p = buffer;
    ULONG crc = ~partial;
    for (ULONG i = 0; i < length; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

/* blanks, then a sign, then 0x 0o 0b or the base given, 10 when none; the digits stop at the first that is not one. */
NTSTATUS NTAPI RtlCharToInteger(const CHAR *s, ULONG base, PULONG value)
{
    while (*s && (UCHAR)*s <= ' ')
        s++;
    BOOLEAN negative = FALSE;
    if (*s == '+' || *s == '-')
        negative = *s++ == '-';
    if (!base) {
        base = 10;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
            base = 16, s += 2;
        else if (s[0] == '0' && (s[1] == 'o' || s[1] == 'O'))
            base = 8, s += 2;
        else if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B'))
            base = 2, s += 2;
    } else if (base != 2 && base != 8 && base != 10 && base != 16) {
        return STATUS_INVALID_PARAMETER_;
    }
    ULONG result = 0;
    for (;; s++) {
        ULONG d = *s >= '0' && *s <= '9' ? (ULONG)(*s - '0') : *s >= 'a' && *s <= 'f' ? (ULONG)(*s - 'a' + 10)
                  : *s >= 'A' && *s <= 'F'               ? (ULONG)(*s - 'A' + 10)
                                                          : 99;
        if (d >= base)
            break;
        result = result * base + d;
    }
    *value = negative ? 0u - result : result;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlInt64ToUnicodeString(ULONGLONG value, ULONG base, PUNICODE_STRING string)
{
    if (!base)
        base = 10;
    if (base != 2 && base != 8 && base != 10 && base != 16)
        return STATUS_INVALID_PARAMETER_;
    WCHAR digits[65];
    ULONG n = 0;
    do {
        ULONG d = (ULONG)(value % base);
        digits[n++] = (WCHAR)(d < 10 ? L'0' + d : L'A' + d - 10);
        value /= base;
    } while (value);
    if ((n + 1) * sizeof(WCHAR) > string->MaximumLength)
        return STATUS_BUFFER_OVERFLOW_;
    for (ULONG i = 0; i < n; i++)
        string->Buffer[i] = digits[n - 1 - i];
    string->Buffer[n] = 0;
    string->Length = (USHORT)(n * sizeof(WCHAR));
    return STATUS_SUCCESS;
}

PCWSTR NTAPI RtlGetNtSystemRoot(void)
{
    return SharedUserData->NtSystemRoot;
}

/* ---------------------------------------------------------------- message tables */

typedef struct {
    ULONG LowId, HighId, OffsetToEntries;
} MESSAGE_BLOCK;

/* the entry of a resource directory with the id, or the first one for an id of ~0. */
static const IMAGE_RESOURCE_DIRECTORY_ENTRY *find_entry(const IMAGE_RESOURCE_DIRECTORY *dir, ULONG id)
{
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *e = (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
    ULONG count = dir->NumberOfNamedEntries + dir->NumberOfIdEntries;
    for (ULONG i = dir->NumberOfNamedEntries; i < count; i++)
        if (id == ~0u || e[i].Name == id)
            return &e[i];
    return nullptr;
}

/*
 * the message of the id in the image's message table of the type and name, in the language asked, else the neutral
 * one, else the first the table has, as the loader's resource search falls back.
 */
NTSTATUS NTAPI RtlFindMessage(PVOID image, ULONG type, ULONG language, ULONG id, PVOID *entry)
{
    ULONG size;
    const UCHAR *root = RtlImageDirectoryEntryToData(image, TRUE, IMAGE_DIRECTORY_ENTRY_RESOURCE, &size);
    if (!root)
        return STATUS_RESOURCE_DATA_NOT_FOUND_;
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *e = find_entry((const IMAGE_RESOURCE_DIRECTORY *)root, type);
    if (!e || !(e->OffsetToData & 0x80000000))
        return STATUS_RESOURCE_TYPE_NOT_FOUND_;
    e = find_entry((const IMAGE_RESOURCE_DIRECTORY *)(root + (e->OffsetToData & 0x7FFFFFFF)), 1);
    if (!e || !(e->OffsetToData & 0x80000000))
        return STATUS_RESOURCE_NAME_NOT_FOUND_;
    const IMAGE_RESOURCE_DIRECTORY *languages = (const IMAGE_RESOURCE_DIRECTORY *)(root + (e->OffsetToData & 0x7FFFFFFF));
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *l = find_entry(languages, language);
    if (!l)
        l = find_entry(languages, language & 0x3FF);
    if (!l)
        l = find_entry(languages, 0);
    if (!l)
        l = find_entry(languages, ~0u);
    if (!l || (l->OffsetToData & 0x80000000))
        return STATUS_RESOURCE_LANG_NOT_FOUND_;
    const IMAGE_RESOURCE_DATA_ENTRY *data = (const IMAGE_RESOURCE_DATA_ENTRY *)(root + l->OffsetToData);
    const UCHAR *table = (const UCHAR *)image + data->OffsetToData;
    ULONG blocks = *(const ULONG *)table;
    const MESSAGE_BLOCK *block = (const MESSAGE_BLOCK *)(table + 4);
    for (ULONG i = 0; i < blocks; i++, block++) {
        if (id < block->LowId || id > block->HighId)
            continue;
        const UCHAR *m = table + block->OffsetToEntries;
        for (ULONG k = block->LowId; k < id; k++)
            m += *(const USHORT *)m;
        *entry = (PVOID)m;
        return STATUS_SUCCESS;
    }
    return STATUS_MESSAGE_NOT_FOUND_;
}
