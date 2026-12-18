#include "../ntos.h"
#include <crypto/crypto.h>
#include <mime/ntrtlsec.h>

/* short names, name based guids, memory patterns and the System Volume Information folder of the kernel's rtl. */
#define STATUS_INVALID_PARAMETER_1_ ((NTSTATUS)0xC00000EFL)
#define STATUS_INVALID_PARAMETER_3_ ((NTSTATUS)0xC00000F1L)
#define STATUS_INVALID_PARAMETER_4_ ((NTSTATUS)0xC00000F2L)
#define SYSVOL_TAG KI_TAG('V', 'o', 'l', 'S')

typedef STRING OEM_STRING_;

NTSTATUS NTAPI RtlUpcaseUnicodeStringToCountedOemString(OEM_STRING_ *out, PCUNICODE_STRING in, BOOLEAN allocate);
NTSTATUS NTAPI ZwSetSecurityObject(HANDLE handle, SECURITY_INFORMATION information, PSECURITY_DESCRIPTOR sd);

/* the characters below 0x80 a fat name may not have, one bit each. */
static const ULONG fat_illegal[4] = {0xFFFFFFFF, 0xFC009C04, 0x38000000, 0x10000000};

/*
 * a name that is already a short name: at most eight characters, a dot and three, upper case in the oem code page,
 * none of the characters fat refuses, no space or dot at the end and no space before the dot. . and .. are legal.
 */
BOOLEAN NTAPI RtlIsNameLegalDOS8Dot3(PCUNICODE_STRING name, OEM_STRING_ *oem, PBOOLEAN spaces)
{
    UCHAR buffer[12];
    OEM_STRING_ local = {0, sizeof(buffer), (PCHAR)buffer};
    if (name->Length > 24)
        return FALSE;
    if (!oem)
        oem = &local;
    if (!NT_SUCCESS(RtlUpcaseUnicodeStringToCountedOemString(oem, name, FALSE)))
        return FALSE;
    ULONG length = oem->Length;
    const UCHAR *s = (const UCHAR *)oem->Buffer;
    if ((length == 1 && s[0] == '.') || (length == 2 && s[0] == '.' && s[1] == '.')) {
        if (spaces)
            *spaces = FALSE;
        return TRUE;
    }
    BOOLEAN dot = FALSE, space = FALSE;
    UCHAR c = 0;
    for (ULONG i = 0; i < length; i++) {
        c = s[i];
        if (c < 0x80 && (fat_illegal[c >> 5] & (1u << (c & 31))))
            return FALSE;
        if (c == ' ') {
            space = TRUE;
        } else if (c == '.') {
            if (dot || !i || s[i - 1] == ' ' || length - i - 1 > 3)
                return FALSE;
            dot = TRUE;
        }
        if (i >= 8 && !dot)
            return FALSE;
    }
    if (c == ' ' || c == '.')
        return FALSE;
    if (spaces)
        *spaces = space;
    return TRUE;
}

/* the length of the run at the start of the buffer of whole ulongs equal to the pattern, in bytes. */
SIZE_T NTAPI RtlCompareMemoryUlong(PVOID source, SIZE_T length, ULONG pattern)
{
    const ULONG *p = source;
    SIZE_T n = 0, count = length / sizeof(ULONG);
    while (n < count && p[n] == pattern)
        n++;
    return n * sizeof(ULONG);
}

static void swap_guid_fields(UCHAR *g)
{
    UCHAR t;
    t = g[0], g[0] = g[3], g[3] = t;
    t = g[1], g[1] = g[2], g[2] = t;
    t = g[4], g[4] = g[5], g[5] = t;
    t = g[6], g[6] = g[7], g[7] = t;
}

/* a version 5 guid of rfc 4122: sha-1 of the namespace in network order and the name. */
NTSTATUS NTAPI RtlGenerateClass5Guid(const GUID *namespace_guid, PVOID buffer, ULONG size, GUID *guid)
{
    if (!namespace_guid)
        return STATUS_INVALID_PARAMETER_1_;
    if (!guid)
        return STATUS_INVALID_PARAMETER_4_;
    if (!buffer && size)
        return STATUS_INVALID_PARAMETER_3_;
    UCHAR first[16], digest[20];
    memcpy(first, namespace_guid, 16);
    swap_guid_fields(first);
    MimeHashCtx ctx;
    mime_sha1.init(&ctx);
    mime_sha1.update(&ctx, first, 16);
    mime_sha1.update(&ctx, buffer, size);
    mime_sha1.final(&ctx, digest);
    swap_guid_fields(digest);
    memcpy(guid, digest, 16);
    guid->Data3 = (guid->Data3 & 0x0FFF) | 0x5000;
    guid->Data4[0] = (guid->Data4[0] & 0x3F) | 0x80;
    return STATUS_SUCCESS;
}

/*
 * the folder System Volume Information at the root of a volume, hidden and of the system, that only the system may
 * open: made if missing, its descriptor set again if it is there.
 */
NTSTATUS NTAPI RtlCreateSystemVolumeInformationFolder(PCUNICODE_STRING root)
{
    static const WCHAR folder[] = L"System Volume Information";
    USHORT folder_bytes = sizeof(folder) - sizeof(WCHAR);
    if (!root->Length || (USHORT)(root->Length + folder_bytes) < root->Length)
        return STATUS_INVALID_PARAMETER;
    BOOLEAN slash = root->Buffer[root->Length / sizeof(WCHAR) - 1] == L'\\';
    USHORT length = root->Length + (slash ? 0 : sizeof(WCHAR)) + folder_bytes;
    PWSTR path = ExAllocatePool2(POOL_FLAG_PAGED, length + sizeof(WCHAR), SYSVOL_TAG);
    if (!path)
        return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(path, root->Buffer, root->Length);
    USHORT at = root->Length / sizeof(WCHAR);
    if (!slash)
        path[at++] = L'\\';
    memcpy(path + at, folder, sizeof(folder));
    UNICODE_STRING name = {length, (USHORT)(length + sizeof(WCHAR)), path};
    /* a dacl of one ace: full control of the folder and all below it for local system, protected from inheritance. */
    static const SID system = {1, 1, {{0, 0, 0, 0, 0, 5}}, {18}};
    UCHAR acl_buffer[sizeof(ACL) + 8 + 12];
    PACL acl = (PACL)acl_buffer;
    RtlCreateAcl(acl, sizeof(acl_buffer), ACL_REVISION);
    RtlAddAccessAllowedAceEx(acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE, 0x1FFFFF, (PSID)&system);
    SECURITY_DESCRIPTOR sd;
    RtlCreateSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(&sd, TRUE, acl, FALSE);
    sd.Control |= SE_DACL_PROTECTED;
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, &sd);
    HANDLE h;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status = ZwCreateFile(&h, WRITE_DAC | WRITE_OWNER | READ_CONTROL, &oa, &iosb, nullptr,
                                   FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN_IF,
                                   FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
    ExFreePoolWithTag(path, SYSVOL_TAG);
    if (!NT_SUCCESS(status))
        return status;
    if (iosb.Information != FILE_CREATED)
        status = ZwSetSecurityObject(h, DACL_SECURITY_INFORMATION, &sd);
    ZwClose(h);
    return status;
}

typedef struct {
    USHORT Checksum;
    BOOLEAN ChecksumInserted;
    UCHAR NameLength;
    WCHAR NameBuffer[8];
    ULONG ExtensionLength;
    WCHAR ExtensionBuffer[4];
    ULONG LastIndexValue;
} GENERATE_NAME_CONTEXT_;

BOOLEAN NTAPI RtlIsValidOemCharacter(PWCHAR c);

/* the checksum of a long name that stands in for most of it in a short one. */
static USHORT lfn_checksum(PCUNICODE_STRING name)
{
    USHORT h = 0;
    for (ULONG i = 0; i < name->Length / sizeof(WCHAR); i++)
        h = (USHORT)(name->Buffer[i] + 37 * h);
    LONG p = (LONG)((ULONG)h * 314159269u);
    if (p <= 0)
        p = (LONG)(0u - (ULONG)p);
    return (USHORT)(p % 1000000007);
}

/*
 * the next character of a name a short name keeps, from *at: none past the end. spaces, controls and what the oem
 * code page lacks are left out, so are dots unless asked for, the characters fat refuses become _, and letters are
 * upper case.
 */
static WCHAR short_char(PCUNICODE_STRING name, ULONG *at, BOOLEAN extended, BOOLEAN dots)
{
    while (*at < name->Length / sizeof(WCHAR)) {
        WCHAR c = name->Buffer[(*at)++];
        if (c <= 0x20)
            continue;
        if (c >= 0x7F && (!extended || !RtlIsValidOemCharacter(&c)))
            continue;
        if (c == L'.') {
            if (dots)
                return c;
            continue;
        }
        if (c < 0x80 && (fat_illegal[c >> 5] & (1u << (c & 31))))
            c = L'_';
        if (c >= L'a' && c <= L'z')
            c -= 32;
        return c;
    }
    return 0;
}

static void put_checksum(GENERATE_NAME_CONTEXT_ *context, ULONG at, USHORT checksum)
{
    for (ULONG i = 0; i < 4; i++, checksum >>= 4)
        context->NameBuffer[at + i] = (WCHAR)((checksum & 15) + ((checksum & 15) > 9 ? 55 : 48));
}

NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                               PULONG returned);

/* Win95TruncatedExtensions of the file system key, read once: set, a cut extension keeps its third character. */
static BOOLEAN truncated_extension_tilde(void)
{
    static volatile LONG state; /* 0 unread, 1 tilde, 2 plain. */
    LONG now = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (now)
        return now == 1;
    now = 1;
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\FileSystem");
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"Win95TruncatedExtensions");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE key;
    if (NT_SUCCESS(ZwOpenKey(&key, 0x0001 /* KEY_QUERY_VALUE */, &oa))) {
        UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
        ULONG got;
        PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
        if (NT_SUCCESS(ZwQueryValueKey(key, &value, KeyValuePartialInformation, buffer, sizeof(buffer), &got)) &&
            info->DataLength == sizeof(ULONG) && *(PULONG)info->Data)
            now = 2;
        ZwClose(key);
    }
    __atomic_store_n(&state, now, __ATOMIC_RELEASE);
    return now == 1;
}

/*
 * the next short name for a long one, as fat and ntfs make them: up to six characters of the name, ~ and a number,
 * and the first three characters of the last extension. a name that keeps two characters or less, or the fifth try,
 * puts four hex digits of a checksum of the long name after the first two. the context carries the tries along.
 */
NTSTATUS NTAPI RtlGenerate8dot3Name(PCUNICODE_STRING name, BOOLEAN extended, GENERATE_NAME_CONTEXT_ *context,
                                    PUNICODE_STRING short_name)
{
    ULONG length = name->Length / sizeof(WCHAR);
    if (!context->NameLength) {
        ULONG at = 0, extension = ~0u;
        BOOLEAN leading = length && name->Buffer[0] == L'.';
        /* the extension starts after the last dot, dots that lead the name not counting. */
        for (;;) {
            WCHAR c = short_char(name, &at, extended, !leading);
            if (!c)
                break;
            leading = FALSE;
            if (c == L'.')
                extension = at;
        }
        if (extension == length)
            extension = ~0u;
        at = 0;
        WCHAR c;
        while ((c = short_char(name, &at, extended, FALSE)) && at < extension && context->NameLength < 6)
            context->NameBuffer[context->NameLength++] = c;
        if (context->NameLength <= 2) {
            context->Checksum = lfn_checksum(name);
            put_checksum(context, context->NameLength, context->Checksum);
            context->NameLength += 4;
            context->ChecksumInserted = TRUE;
        }
        context->ExtensionLength = 0;
        if (extension != ~0u) {
            context->ExtensionBuffer[0] = L'.';
            context->ExtensionLength = 1;
            at = extension;
            while ((c = short_char(name, &at, extended, FALSE)) && context->ExtensionLength < 4)
                context->ExtensionBuffer[context->ExtensionLength++] = c;
            /* a cut extension ends in ~, unless the machine keeps windows 95's plain cut. */
            if (c && truncated_extension_tilde())
                context->ExtensionBuffer[context->ExtensionLength - 1] = L'~';
        }
    }
    if (++context->LastIndexValue > 4 && !context->ChecksumInserted) {
        context->Checksum = lfn_checksum(name);
        put_checksum(context, 2, context->Checksum);
        context->NameLength = 6;
        context->LastIndexValue = 1;
        context->ChecksumInserted = TRUE;
    }
    WCHAR digits[8];
    ULONG n = 0, index = context->LastIndexValue;
    BOOLEAN nines = TRUE;
    while (index && n < 7) {
        WCHAR d = (WCHAR)(L'0' + index % 10);
        index /= 10;
        digits[7 - n++] = d;
        nines = nines && d == L'9';
    }
    digits[7 - n] = L'~';
    n++;
    ULONG out = context->NameLength - 1u <= 11 ? context->NameLength : 0;
    memcpy(short_name->Buffer, context->NameBuffer, out * sizeof(WCHAR));
    memcpy(short_name->Buffer + out, digits + 8 - n, n * sizeof(WCHAR));
    out += n;
    memcpy(short_name->Buffer + out, context->ExtensionBuffer, context->ExtensionLength * sizeof(WCHAR));
    short_name->Length = (USHORT)((out + context->ExtensionLength) * sizeof(WCHAR));
    /* the number gains a digit next time, so the name gives one up. */
    if (nines) {
        context->NameLength--;
        if (!context->NameLength)
            return (NTSTATUS)0xC0000427L; /* STATUS_FILE_SYSTEM_LIMITATION. */
    }
    return STATUS_SUCCESS;
}

#define STATUS_RESOURCE_DATA_NOT_FOUND_ ((NTSTATUS)0xC0000089L)
#define STATUS_RESOURCE_TYPE_NOT_FOUND_ ((NTSTATUS)0xC000008AL)
#define STATUS_RESOURCE_NAME_NOT_FOUND_ ((NTSTATUS)0xC000008BL)
#define STATUS_RESOURCE_LANG_NOT_FOUND_ ((NTSTATUS)0xC0000204L)

/* where an address of the image lies in a mapping of its file, by the section that holds it. */
static PVOID file_address(PVOID base, ULONG rva)
{
    PIMAGE_NT_HEADERS nt = RtlImageNtHeader(base);
    if (!nt)
        return nullptr;
    PIMAGE_SECTION_HEADER section = IMAGE_FIRST_SECTION(nt);
    for (ULONG i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
        if (rva >= section->VirtualAddress && rva < section->VirtualAddress + section->SizeOfRawData)
            return (PUCHAR)base + section->PointerToRawData + (rva - section->VirtualAddress);
    return nullptr;
}

/* the entry of a directory for an id below 0x10000 or a name, compared without case. */
static const IMAGE_RESOURCE_DIRECTORY_ENTRY *resource_entry(const UCHAR *root, const IMAGE_RESOURCE_DIRECTORY *dir,
                                                           ULONG_PTR id)
{
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *e = (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
    ULONG named = dir->NumberOfNamedEntries, count = named + dir->NumberOfIdEntries;
    if (id < 0x10000) {
        for (ULONG i = named; i < count; i++)
            if (e[i].Name == id)
                return &e[i];
        return nullptr;
    }
    PCWSTR name = (PCWSTR)id;
    SIZE_T length = wcslen(name);
    for (ULONG i = 0; i < named; i++) {
        const USHORT *s = (const USHORT *)(root + (e[i].Name & 0x7FFFFFFF));
        if (s[0] != length)
            continue;
        SIZE_T k = 0;
        while (k < length && RtlUpcaseUnicodeChar(s[1 + k]) == RtlUpcaseUnicodeChar(name[k]))
            k++;
        if (k == length)
            return &e[i];
    }
    return nullptr;
}

/*
 * a resource of an image by its path of type, name and language, each an id or a name. a missing language falls back
 * to the neutral one and then to the first the name has, as the loader's search does; a datafile mapping is marked by
 * the low bit of its base.
 */
static NTSTATUS find_resource(PVOID image, const ULONG_PTR *path, ULONG count,
                              const IMAGE_RESOURCE_DATA_ENTRY **out)
{
    BOOLEAN datafile = ((ULONG_PTR)image & 1) != 0;
    PVOID base = (PVOID)((ULONG_PTR)image & ~(ULONG_PTR)3);
    ULONG directory_size;
    const UCHAR *root = RtlImageDirectoryEntryToData(base, !datafile, IMAGE_DIRECTORY_ENTRY_RESOURCE, &directory_size);
    if (!root)
        return STATUS_RESOURCE_DATA_NOT_FOUND_;
    static const NTSTATUS missing[3] = {STATUS_RESOURCE_TYPE_NOT_FOUND_, STATUS_RESOURCE_NAME_NOT_FOUND_,
                                        STATUS_RESOURCE_LANG_NOT_FOUND_};
    const IMAGE_RESOURCE_DIRECTORY *dir = (const IMAGE_RESOURCE_DIRECTORY *)root;
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *e = nullptr;
    for (ULONG level = 0; level < 3; level++) {
        if (level < count) {
            e = resource_entry(root, dir, path[level]);
            if (!e && level == 2) {
                e = resource_entry(root, dir, 0);
                if (!e && dir->NumberOfIdEntries + dir->NumberOfNamedEntries)
                    e = (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
            }
        } else {
            e = dir->NumberOfIdEntries + dir->NumberOfNamedEntries ? (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1)
                                                                   : nullptr;
        }
        if (!e)
            return missing[level];
        if (level < 2) {
            if (!(e->OffsetToData & 0x80000000))
                return missing[level];
            dir = (const IMAGE_RESOURCE_DIRECTORY *)(root + (e->OffsetToData & 0x7FFFFFFF));
        }
    }
    if (e->OffsetToData & 0x80000000)
        return STATUS_RESOURCE_DATA_NOT_FOUND_;
    *out = (const IMAGE_RESOURCE_DATA_ENTRY *)(root + e->OffsetToData);
    return STATUS_SUCCESS;
}

/* the address of a resource's data, in the image or in a datafile mapping of it. */
static NTSTATUS access_resource(PVOID image, const IMAGE_RESOURCE_DATA_ENTRY *data, PVOID *resource, PSIZE_T size)
{
    PVOID base = (PVOID)((ULONG_PTR)image & ~(ULONG_PTR)3);
    PVOID at = ((ULONG_PTR)image & 1) ? file_address(base, data->OffsetToData) : (PUCHAR)base + data->OffsetToData;
    if (!at)
        return STATUS_RESOURCE_DATA_NOT_FOUND_;
    if (resource)
        *resource = at;
    if (size)
        *size = data->Size;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI LdrResSearchResource(PVOID image, const ULONG_PTR *path, ULONG count, ULONG flags, PVOID *resource,
                                    PSIZE_T size, PVOID reserved, PVOID reserved2)
{
    if (!image || !path || (reserved && !reserved2))
        return STATUS_INVALID_PARAMETER;
    if (flags & 0xC00)
        return STATUS_INVALID_PARAMETER_4_;
    if (!count || count > 3)
        return STATUS_INVALID_PARAMETER;
    const IMAGE_RESOURCE_DATA_ENTRY *data;
    NTSTATUS status = find_resource(image, path, count, &data);
    return NT_SUCCESS(status) ? access_resource(image, data, resource, size) : status;
}

NTSTATUS NTAPI LdrFindResource_U(PVOID image, const ULONG_PTR *path, ULONG level,
                                 const IMAGE_RESOURCE_DATA_ENTRY **entry)
{
    if (!image || !path || !level || level > 3)
        return STATUS_INVALID_PARAMETER;
    return find_resource(image, path, level, entry);
}

NTSTATUS NTAPI LdrAccessResource(PVOID image, const IMAGE_RESOURCE_DATA_ENTRY *entry, PVOID *resource, PULONG size)
{
    SIZE_T n = 0;
    NTSTATUS status = access_resource(image, entry, resource, &n);
    if (NT_SUCCESS(status) && size)
        *size = (ULONG)n;
    return status;
}

/* flags must be 0; a string must have even lengths in its maximum, below 0xFFFF, and a buffer when it has a length. */
NTSTATUS NTAPI RtlValidateUnicodeString(ULONG flags, PCUNICODE_STRING s)
{
    if (flags)
        return STATUS_INVALID_PARAMETER;
    if (s && ((s->Length & 1) || (s->MaximumLength & 1) || s->Length > s->MaximumLength || s->MaximumLength == 0xFFFF ||
              (!s->Buffer && (s->Length || s->MaximumLength))))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

/* a placeholder of the cloud files filter: a reparse point with one of its tags, any of the sixteen subtypes. */
BOOLEAN NTAPI RtlIsCloudFilesPlaceholder(ULONG attributes, ULONG tag)
{
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) && (tag & 0xFFFF0FFF) == 0x9000001A;
}

/* reflected crc tables of the castagnoli polynomial and of the one windows checksums 64 bits with, made once. */
static ULONG g_crc32c[256];
static ULONG64 g_crc64[256];
static volatile LONG g_crc_ready;

static void crc_tables(void)
{
    if (__atomic_load_n(&g_crc_ready, __ATOMIC_ACQUIRE))
        return;
    for (ULONG i = 0; i < 256; i++) {
        ULONG c = i;
        ULONG64 d = i;
        for (int k = 0; k < 8; k++) {
            c = c & 1 ? (c >> 1) ^ 0x82F63B78u : c >> 1;
            d = d & 1 ? (d >> 1) ^ 0x9A6C9329AC4BC9B5ull : d >> 1;
        }
        g_crc32c[i] = c;
        g_crc64[i] = d;
    }
    __atomic_store_n(&g_crc_ready, 1, __ATOMIC_RELEASE);
}

/* crc-32c, the polynomial of iscsi and sse 4.2, continued from a previous value. */
ULONG NTAPI RtlCrc32(const void *buffer, SIZE_T size, ULONG initial)
{
    crc_tables();
    ULONG crc = ~initial;
    for (SIZE_T i = 0; i < size; i++)
        crc = g_crc32c[(UCHAR)(crc ^ ((const UCHAR *)buffer)[i])] ^ (crc >> 8);
    return ~crc;
}

ULONG64 NTAPI RtlCrc64(const void *buffer, SIZE_T size, ULONG64 initial)
{
    crc_tables();
    ULONG64 crc = ~initial;
    for (SIZE_T i = 0; i < size; i++)
        crc = g_crc64[(UCHAR)(crc ^ ((const UCHAR *)buffer)[i])] ^ (crc >> 8);
    return ~crc;
}

/* whether the first string ends with the second. */
BOOLEAN NTAPI RtlSuffixUnicodeString(PCUNICODE_STRING string, PCUNICODE_STRING suffix, BOOLEAN ignore_case)
{
    if (string->Length < suffix->Length)
        return FALSE;
    const WCHAR *tail = string->Buffer + (string->Length - suffix->Length) / sizeof(WCHAR);
    ULONG n = suffix->Length / sizeof(WCHAR);
    if (!ignore_case)
        return !memcmp(tail, suffix->Buffer, n * sizeof(WCHAR));
    for (ULONG i = 0; i < n; i++)
        if (RtlUpcaseUnicodeChar(tail[i]) != RtlUpcaseUnicodeChar(suffix->Buffer[i]))
            return FALSE;
    return TRUE;
}

/*
 * a number in base 2, 8, 10 or 16 written to the buffer; a negative length pads it with zeros to that many characters.
 * the nul follows when there is room past the digits.
 */
NTSTATUS NTAPI RtlIntegerToUnicode(ULONG value, ULONG base, LONG length, PWSTR out)
{
    if (!base)
        base = 10;
    if (base != 2 && base != 8 && base != 10 && base != 16)
        return STATUS_INVALID_PARAMETER;
    WCHAR digits[33];
    LONG n = 0;
    do {
        digits[32 - ++n] = L"0123456789ABCDEF"[value % base];
        value /= base;
    } while (value);
    if (length < 0) {
        length = -length;
        for (; n < length; n++)
            digits[32 - n - 1] = L'0';
    }
    if (n > length)
        return STATUS_BUFFER_OVERFLOW;
    memcpy(out, digits + 32 - n, n * sizeof(WCHAR));
    if (n < length)
        out[n] = 0;
    return STATUS_SUCCESS;
}

/* the guid in braces, into the caller's buffer or a new one of paged pool. */
NTSTATUS NTAPI RtlStringFromGUIDEx(const GUID *guid, PUNICODE_STRING string, BOOLEAN allocate)
{
    if (allocate) {
        string->MaximumLength = 78;
        string->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, 78, KI_TAG('S', 't', 'r', 'g'));
        if (!string->Buffer)
            return STATUS_NO_MEMORY;
    } else if (string->MaximumLength < 78) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    string->Length = 76;
    _snwprintf(string->Buffer, string->MaximumLength / sizeof(WCHAR),
               L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", guid->Data1, guid->Data2, guid->Data3,
               guid->Data4[0], guid->Data4[1], guid->Data4[2], guid->Data4[3], guid->Data4[4], guid->Data4[5],
               guid->Data4[6], guid->Data4[7]);
    return STATUS_SUCCESS;
}

/*
 * altitudes of filters are decimal numbers as text: the whole parts compare by length without their leading zeros,
 * then digit by digit, then the fractions without their trailing zeros. 1 when the first is the higher.
 */
LONG NTAPI RtlCompareAltitudes(PCUNICODE_STRING first, PCUNICODE_STRING second)
{
    const WCHAR *a = first->Buffer, *b = second->Buffer;
    LONG na = first->Length / sizeof(WCHAR), nb = second->Length / sizeof(WCHAR);
    LONG wa = 0, wb = 0;
    while (wa < na && a[wa] != L'.')
        wa++;
    while (wb < nb && b[wb] != L'.')
        wb++;
    while (wa > 0 && *a == L'0') {
        a++;
        wa--;
        na--;
    }
    while (wb > 0 && *b == L'0') {
        b++;
        wb--;
        nb--;
    }
    if (wa != wb)
        return wa > wb ? 1 : -1;
    for (LONG i = 0; i < wa; i++)
        if (a[i] != b[i])
            return a[i] > b[i] ? 1 : -1;
    LONG fa = na - wa - 1 > 0 ? na - wa - 1 : 0, fb = nb - wb - 1 > 0 ? nb - wb - 1 : 0;
    for (LONG i = na - 1; i > wa && a[i] == L'0'; i--)
        fa--;
    for (LONG i = nb - 1; i > wb && b[i] == L'0'; i--)
        fb--;
    for (LONG i = 0; i < fa && i < fb; i++)
        if (a[wa + 1 + i] != b[wb + 1 + i])
            return a[wa + 1 + i] > b[wb + 1 + i] ? 1 : -1;
    if (fa == fb)
        return 0;
    return fa > fb ? 1 : -1;
}

#define STATUS_INVALID_BUFFER_SIZE_ ((NTSTATUS)0xC0000206L)

/* a time the shared page keeps in two halves, read until both agree. */
static ULONG64 read_ksystem_time(ULONG offset)
{
    volatile UCHAR *base = (volatile UCHAR *)SharedUserData;
    for (;;) {
        ULONG low = *(volatile ULONG *)(base + offset), high = *(volatile ULONG *)(base + offset + 4);
        if (high == *(volatile ULONG *)(base + offset + 8))
            return (ULONG64)high << 32 | low;
        KiPause();
    }
}

/* the fields of the shared user data a component may read by number, each of its own size. */
NTSTATUS NTAPI RtlGetSystemGlobalData(ULONG id, PVOID out, ULONG size)
{
    static const struct {
        USHORT Offset;
        UCHAR Size;
    } fields[] = {
        [1] = {0x250, 8}, [2] = {0x008, 8}, [3] = {0x020, 8}, [4] = {0x02C, 2}, [5] = {0x02E, 2}, [6] = {0x240, 4},
        [7] = {0x26C, 4}, [8] = {0x270, 4}, [9] = {0x2C8, 8}, [10] = {0x2D4, 1}, [11] = {0x2D6, 2}, [12] = {0x2EC, 1},
        [13] = {0x2E4, 4}, [14] = {0x2F0, 4}, [16] = {0x3C6, 1}, [17] = {0x3C6, 2}, [18] = {0x3B8, 8},
    };
    if (id >= RTL_NUMBER_OF(fields) || !fields[id].Size)
        return STATUS_INVALID_PARAMETER;
    if (size != fields[id].Size)
        return STATUS_INVALID_BUFFER_SIZE_;
    if (id == 2 || id == 3) {
        *(PULONG64)out = read_ksystem_time(fields[id].Offset);
        return STATUS_SUCCESS;
    }
    memcpy(out, (PUCHAR)SharedUserData + fields[id].Offset, size);
    return STATUS_SUCCESS;
}

/* the ones a component may write; number 14 sets or clears one bit of a flag word. */
NTSTATUS NTAPI RtlSetSystemGlobalData(ULONG id, PVOID in, ULONG size)
{
    static const struct {
        USHORT Offset;
        UCHAR Size;
    } fields[] = {
        [1] = {0x250, 8}, [4] = {0x02C, 2}, [5] = {0x02E, 2}, [6] = {0x240, 4}, [10] = {0x2D4, 1}, [13] = {0x2E4, 4},
        [15] = {0x030, 2}, [16] = {0x3C6, 1}, [17] = {0x3C6, 2}, [18] = {0x3B8, 8},
    };
    PUCHAR base = (PUCHAR)SharedUserData;
    if (id == 14) {
        if (size != 4)
            return STATUS_INVALID_BUFFER_SIZE_;
        ULONG value = *(PULONG)in;
        volatile LONG *word = (volatile LONG *)(base + 0x2F0);
        if (value & 0x40000000)
            __atomic_or_fetch(word, 1u << (value & 31), __ATOMIC_ACQ_REL);
        else if (value & 0x80000000)
            __atomic_and_fetch(word, ~(1u << (value & 31)), __ATOMIC_ACQ_REL);
        else
            return STATUS_INVALID_BUFFER_SIZE_;
        return STATUS_SUCCESS;
    }
    if (id >= RTL_NUMBER_OF(fields) || !fields[id].Size)
        return STATUS_INVALID_PARAMETER;
    if (size != fields[id].Size)
        return STATUS_INVALID_BUFFER_SIZE_;
    memcpy(base + fields[id].Offset, in, size);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlInitAnsiStringEx(PANSI_STRING string, const char *source)
{
    string->Length = string->MaximumLength = 0;
    string->Buffer = (PCHAR)source;
    if (!source)
        return STATUS_SUCCESS;
    SIZE_T n = strlen(source);
    if (n > 0xFFFE)
        return STATUS_NAME_TOO_LONG;
    string->Length = (USHORT)n;
    string->MaximumLength = (USHORT)(n + 1);
    return STATUS_SUCCESS;
}

/* a resource by its type, name and language. */
NTSTATUS NTAPI LdrResFindResource(PVOID image, ULONG_PTR type, ULONG_PTR name, ULONG_PTR language, PVOID *resource,
                                  PSIZE_T size, PVOID reserved, PVOID reserved2, ULONG flags)
{
    if (flags & 0xC02)
        return STATUS_INVALID_PARAMETER;
    ULONG_PTR path[3] = {type, name, language};
    return LdrResSearchResource(image, path, 3, flags, resource, size, reserved, reserved2);
}

/*
 * the loaded modules of the kernel, as their bases alone or as RTL_MODULE_EXTENDED_INFO of 272 bytes each. without a
 * buffer only the size is told, a generous one as windows guesses it.
 */
NTSTATUS NTAPI RtlQueryModuleInformation(PULONG size, ULONG element, PVOID buffer)
{
    if (element != 8 && element != 272)
        return STATUS_INVALID_PARAMETER_2;
    if ((ULONG_PTR)buffer & 7)
        return STATUS_INVALID_PARAMETER_3_;
    if (!buffer) {
        *size = 14510024 * element;
        return STATUS_SUCCESS;
    }
    ULONG length = 0x10000;
    PUCHAR info = nullptr;
    NTSTATUS status;
    for (;;) {
        info = ExAllocatePool2(POOL_FLAG_PAGED, length, KI_TAG('R', 't', 'l', 'M'));
        if (!info)
            return STATUS_INSUFFICIENT_RESOURCES;
        ULONG got = 0;
        status = ZwQuerySystemInformation((SYSTEM_INFORMATION_CLASS)11 /* SystemModuleInformation */, info, length, &got);
        if (status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        ExFreePool(info);
        length = got > length ? got + 0x1000 : length * 2;
    }
    if (NT_SUCCESS(status)) {
        ULONG count = *(PULONG)info, need = count * element;
        if (*size < need) {
            *size = need;
            status = STATUS_BUFFER_TOO_SMALL;
        } else {
            /* RTL_PROCESS_MODULE_INFORMATION of 296 bytes after the count: base, size, name offset and path. */
            for (ULONG i = 0; i < count; i++) {
                PUCHAR m = info + 8 + (SIZE_T)i * 296;
                if (element == 8) {
                    ((PVOID *)buffer)[i] = *(PVOID *)(m + 16);
                } else {
                    PUCHAR e = (PUCHAR)buffer + (SIZE_T)i * 272;
                    *(PVOID *)e = *(PVOID *)(m + 16);
                    *(PULONG)(e + 8) = *(PULONG)(m + 24);
                    *(PUSHORT)(e + 12) = *(PUSHORT)(m + 38);
                    memcpy(e + 14, m + 40, 256);
                }
            }
            *size = need;
        }
    }
    ExFreePool(info);
    return status;
}

NTSTATUS NTAPI ZwFlushBuffersFile(HANDLE handle, PIO_STATUS_BLOCK iosb);

#define BSD_TAG KI_TAG('B', 's', 'd', 'D')
#define BSD_DATA_VERSION 4u

typedef struct _RTL_BSD_STORE {
  ULONG Version;
  ULONG ProductType;
  UCHAR AabEnabled;
  UCHAR AabTimeout;
  UCHAR BootGood;
  UCHAR BootShutdown;
  UCHAR SleepInProgress;
  UCHAR BootAttemptCount;
  UCHAR BootCheckpoint;
  UCHAR Checksum;
  ULONG BootId;
  ULONG ShutdownBootId;
  ULONG ReportedAbnormalShutdownBootId;
  ULONG FeatureConfigState;
  UCHAR PowerTransition[48];
  UCHAR ErrorInfo[16];
  UCHAR PowerButtonPressInfo[16];
  UCHAR PowerTransitionExtension[16];
} RTL_BSD_STORE;

typedef struct _RTL_BSD_ITEM {
  ULONG Type;
  PVOID DataBuffer;
  ULONG DataLength;
} RTL_BSD_ITEM, *PRTL_BSD_ITEM;

static FAST_MUTEX g_bsd_lock;
static volatile LONG g_bsd_ready;
static RTL_BSD_STORE *g_bsd_store;
static LONG g_bsd_lock_depth;

static UCHAR bsd_compute_checksum(const RTL_BSD_STORE *s)
{
  const UCHAR *p = (const UCHAR *)s;
  ULONG sum = 0;

  for (SIZE_T i = 0; i < sizeof(*s); i++) {
    if (i == offsetof(RTL_BSD_STORE, Checksum)) {
      continue;
    }
    sum += p[i];
  }
  return (UCHAR)(0u - sum);
}

static void bsd_fill_defaults(RTL_BSD_STORE *s)
{
  memset(s, 0, sizeof(*s));
  s->Version = BSD_DATA_VERSION;
  s->ProductType = SharedUserData ? SharedUserData->NtProductType : 1u;
  s->AabEnabled = 1;
  s->AabTimeout = 30;
  s->BootGood = 1;
  s->BootShutdown = 1;
  s->BootCheckpoint = 1;
  s->BootId = SharedUserData ? SharedUserData->BootId : 1u;
  s->ShutdownBootId = s->BootId;
  s->Checksum = bsd_compute_checksum(s);
}

static RTL_BSD_STORE *bsd_ensure_ready(void)
{
  LONG state = __atomic_load_n(&g_bsd_ready, __ATOMIC_ACQUIRE);

  if (state == 2) {
    return g_bsd_store;
  }

  LONG expected = 0;
  if (__atomic_compare_exchange_n(&g_bsd_ready, &expected, 1, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    ExInitializeFastMutex(&g_bsd_lock);
    RTL_BSD_STORE *s =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), BSD_TAG);
    if (s) {
      bsd_fill_defaults(s);
      g_bsd_store = s;
    }
    __atomic_store_n(&g_bsd_ready, 2, __ATOMIC_RELEASE);
    return g_bsd_store;
  }

  while (__atomic_load_n(&g_bsd_ready, __ATOMIC_ACQUIRE) != 2) {
    KiPause();
  }
  return g_bsd_store;
}

static BOOLEAN bsd_field_info(RTL_BSD_STORE *s, ULONG item, PVOID *ptr,
                              ULONG *size)
{
  switch (item) {
    case 0:
      *ptr = &s->Version;
      *size = sizeof(s->Version);
      return TRUE;
    case 1:
      *ptr = &s->ProductType;
      *size = sizeof(s->ProductType);
      return TRUE;
    case 2:
      *ptr = &s->AabEnabled;
      *size = sizeof(s->AabEnabled);
      return TRUE;
    case 3:
      *ptr = &s->AabTimeout;
      *size = sizeof(s->AabTimeout);
      return TRUE;
    case 4:
      *ptr = &s->BootGood;
      *size = sizeof(s->BootGood);
      return TRUE;
    case 5:
      *ptr = &s->BootShutdown;
      *size = sizeof(s->BootShutdown);
      return TRUE;
    case 6:
      *ptr = &s->SleepInProgress;
      *size = sizeof(s->SleepInProgress);
      return TRUE;
    case 7:
      *ptr = s->PowerTransition;
      *size = sizeof(s->PowerTransition);
      return TRUE;
    case 8:
      *ptr = &s->BootAttemptCount;
      *size = sizeof(s->BootAttemptCount);
      return TRUE;
    case 9:
      *ptr = &s->BootCheckpoint;
      *size = sizeof(s->BootCheckpoint);
      return TRUE;
    case 10:
      *ptr = &s->BootId;
      *size = sizeof(s->BootId);
      return TRUE;
    case 11:
      *ptr = &s->ShutdownBootId;
      *size = sizeof(s->ShutdownBootId);
      return TRUE;
    case 12:
      *ptr = &s->ReportedAbnormalShutdownBootId;
      *size = sizeof(s->ReportedAbnormalShutdownBootId);
      return TRUE;
    case 13:
      *ptr = s->ErrorInfo;
      *size = sizeof(s->ErrorInfo);
      return TRUE;
    case 14:
      *ptr = s->PowerButtonPressInfo;
      *size = sizeof(s->PowerButtonPressInfo);
      return TRUE;
    case 15:
      *ptr = &s->Checksum;
      *size = sizeof(s->Checksum);
      return TRUE;
    case 16:
      *ptr = s->PowerTransitionExtension;
      *size = sizeof(s->PowerTransitionExtension);
      return TRUE;
    case 17:
      *ptr = &s->FeatureConfigState;
      *size = sizeof(s->FeatureConfigState);
      return TRUE;
    default:
      return FALSE;
  }
}

static NTSTATUS bsd_access_locked(RTL_BSD_STORE *s, BOOLEAN get, ULONG item,
                                  PVOID buffer, ULONG buffer_size,
                                  PULONG return_length)
{
  PVOID field = nullptr;
  ULONG field_size = 0;

  if (!bsd_field_info(s, item, &field, &field_size)) {
    return STATUS_INVALID_PARAMETER;
  }

  if (return_length) {
    *return_length = field_size;
  }

  if (!buffer) {
    return STATUS_INVALID_PARAMETER;
  }

  if (buffer_size < field_size) {
    return STATUS_BUFFER_TOO_SMALL;
  }

  if (get) {
    memcpy(buffer, field, field_size);
  }
  else {
    memcpy(field, buffer, field_size);
    if (item != 15) {
      s->Checksum = bsd_compute_checksum(s);
    }
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlLockBootStatusData(PHANDLE file_handle)
{
  if (!file_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  RTL_BSD_STORE *s = bsd_ensure_ready();
  if (!s) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ExAcquireFastMutex(&g_bsd_lock);
  g_bsd_lock_depth++;

  UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\SystemRoot\\bootstat.dat");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &path,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  HANDLE h = nullptr;
  IO_STATUS_BLOCK iosb = {};
  NTSTATUS st = ZwCreateFile(&h, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &oa,
                             &iosb, nullptr, FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ, FILE_OPEN,
                             FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
  if (NT_SUCCESS(st)) {
    LARGE_INTEGER off = {};
    RTL_BSD_STORE disk = {};
    if (NT_SUCCESS(ZwReadFile(h, nullptr, nullptr, nullptr, &iosb, &disk,
                              sizeof(disk), &off, nullptr)) &&
        iosb.Information == sizeof(disk) && disk.Version == BSD_DATA_VERSION) {
      *s = disk;
    }
    *file_handle = h;
  }
  else {
    *file_handle = (HANDLE)s;
  }

  ExReleaseFastMutex(&g_bsd_lock);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlUnlockBootStatusData(HANDLE file_handle)
{
  RTL_BSD_STORE *s = bsd_ensure_ready();

  if (!s) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ExAcquireFastMutex(&g_bsd_lock);
  if (g_bsd_lock_depth > 0) {
    g_bsd_lock_depth--;
  }

  if (file_handle && file_handle != (HANDLE)s) {
    IO_STATUS_BLOCK iosb = {};
    ZwFlushBuffersFile(file_handle, &iosb);
    ZwClose(file_handle);
  }
  ExReleaseFastMutex(&g_bsd_lock);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlGetSetBootStatusData(HANDLE file_handle, BOOLEAN get,
                                       ULONG data_class, PVOID buffer,
                                       ULONG buffer_size, PULONG return_length)
{
  RTL_BSD_STORE *s = bsd_ensure_ready();

  if (!s) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ExAcquireFastMutex(&g_bsd_lock);
  NTSTATUS st =
      bsd_access_locked(s, get, data_class, buffer, buffer_size, return_length);
  if (NT_SUCCESS(st) && !get && file_handle && file_handle != (HANDLE)s) {
    LARGE_INTEGER off = {};
    IO_STATUS_BLOCK iosb = {};
    ZwWriteFile(file_handle, nullptr, nullptr, nullptr, &iosb, s, sizeof(*s),
                &off, nullptr);
  }
  ExReleaseFastMutex(&g_bsd_lock);
  return st;
}

NTSTATUS NTAPI RtlGetSystemBootStatus(ULONG item, PVOID buffer, ULONG length,
                                      PULONG return_length)
{
  return RtlGetSetBootStatusData(nullptr, TRUE, item, buffer, length,
                                 return_length);
}

NTSTATUS NTAPI RtlSetSystemBootStatus(ULONG item, PVOID buffer, ULONG length,
                                      PULONG return_length)
{
  return RtlGetSetBootStatusData(nullptr, FALSE, item, buffer, length,
                                 return_length);
}

NTSTATUS NTAPI RtlGetSystemBootStatusEx(PRTL_BSD_ITEM items, ULONG count,
                                        PULONG return_length)
{
  if (!items || !count) {
    return STATUS_INVALID_PARAMETER;
  }

  RTL_BSD_STORE *s = bsd_ensure_ready();
  if (!s) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG total = 0;
  NTSTATUS st = STATUS_SUCCESS;
  ExAcquireFastMutex(&g_bsd_lock);

  for (ULONG i = 0; i < count; i++) {
    ULONG got = 0;
    st = bsd_access_locked(s, TRUE, items[i].Type, items[i].DataBuffer,
                           items[i].DataLength, &got);
    if (!NT_SUCCESS(st)) {
      break;
    }
    total += got;
  }

  ExReleaseFastMutex(&g_bsd_lock);
  if (return_length) {
    *return_length = total;
  }
  return st;
}

NTSTATUS NTAPI RtlSetSystemBootStatusEx(PRTL_BSD_ITEM items, ULONG count,
                                        PULONG return_length)
{
  if (!items || !count) {
    return STATUS_INVALID_PARAMETER;
  }

  RTL_BSD_STORE *s = bsd_ensure_ready();
  if (!s) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG total = 0;
  NTSTATUS st = STATUS_SUCCESS;
  ExAcquireFastMutex(&g_bsd_lock);

  for (ULONG i = 0; i < count; i++) {
    ULONG wrote = 0;
    st = bsd_access_locked(s, FALSE, items[i].Type, items[i].DataBuffer,
                           items[i].DataLength, &wrote);
    if (!NT_SUCCESS(st)) {
      break;
    }
    total += wrote;
  }

  ExReleaseFastMutex(&g_bsd_lock);
  if (return_length) {
    *return_length = total;
  }
  return st;
}

NTSTATUS NTAPI RtlCheckSystemBootStatusIntegrity(PBOOLEAN integrity_ok)
{
  if (!integrity_ok) {
    return STATUS_INVALID_PARAMETER;
  }

  RTL_BSD_STORE *s = bsd_ensure_ready();
  if (!s) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ExAcquireFastMutex(&g_bsd_lock);
  UCHAR expected = bsd_compute_checksum(s);
  *integrity_ok = (s->Version == BSD_DATA_VERSION && s->Checksum == expected);
  ExReleaseFastMutex(&g_bsd_lock);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlRestoreSystemBootStatusDefaults(void)
{
  RTL_BSD_STORE *s = bsd_ensure_ready();

  if (!s) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ExAcquireFastMutex(&g_bsd_lock);
  bsd_fill_defaults(s);
  ExReleaseFastMutex(&g_bsd_lock);
  return STATUS_SUCCESS;
}

#define TRACE_DB_MAGIC 0xABCDCCCCu
#define TRACE_BLK_MAGIC 0xABCDAAAAu
#define TRACE_IN_PAGED_POOL 0x00000001u

typedef ULONG(NTAPI *RTL_TRACE_HASH_FN)(ULONG count, PVOID *trace);

typedef struct _RTL_TRACE_BLOCK {
  ULONG Magic;
  ULONG Count;
  ULONG Size;
  ULONG UserCount;
  ULONG UserSize;
  PVOID UserContext;
  struct _RTL_TRACE_BLOCK *Next;
  PVOID *Trace;
} RTL_TRACE_BLOCK, *PRTL_TRACE_BLOCK;

typedef struct _RTL_TRACE_ENUMERATE {
  PVOID Database;
  ULONG Index;
  PRTL_TRACE_BLOCK Block;
} RTL_TRACE_ENUMERATE, *PRTL_TRACE_ENUMERATE;

typedef struct _RTL_TRACE_DATABASE {
  ULONG Magic;
  ULONG Flags;
  ULONG Tag;
  ULONG BucketCount;
  SIZE_T MaximumSize;
  SIZE_T CurrentSize;
  ULONG NumberOfTraces;
  RTL_TRACE_HASH_FN HashFunction;
  FAST_MUTEX PagedLock;
  KSPIN_LOCK NonPagedLock;
  KIRQL SavedIrql;
  PRTL_TRACE_BLOCK Buckets[1];
} RTL_TRACE_DATABASE, *PRTL_TRACE_DATABASE;

static ULONG NTAPI trace_default_hash(ULONG count, PVOID *trace)
{
  ULONG64 h = 0xCBF29CE484222325ull;

  for (ULONG i = 0; i < count; i++) {
    ULONG64 v = (ULONG64)(ULONG_PTR)trace[i];
    h ^= v;
    h *= 0x100000001B3ull;
  }
  return (ULONG)(h ^ (h >> 32));
}

void NTAPI RtlTraceDatabaseLock(PVOID db_ptr)
{
  PRTL_TRACE_DATABASE db = (PRTL_TRACE_DATABASE)db_ptr;

  if (!db || db->Magic != TRACE_DB_MAGIC) {
    return;
  }

  if (db->Flags & TRACE_IN_PAGED_POOL) {
    ExAcquireFastMutex(&db->PagedLock);
  }
  else {
    KeAcquireSpinLock(&db->NonPagedLock, &db->SavedIrql);
  }
}

void NTAPI RtlTraceDatabaseUnlock(PVOID db_ptr)
{
  PRTL_TRACE_DATABASE db = (PRTL_TRACE_DATABASE)db_ptr;

  if (!db || db->Magic != TRACE_DB_MAGIC) {
    return;
  }

  if (db->Flags & TRACE_IN_PAGED_POOL) {
    ExReleaseFastMutex(&db->PagedLock);
  }
  else {
    KeReleaseSpinLock(&db->NonPagedLock, db->SavedIrql);
  }
}

PVOID NTAPI RtlTraceDatabaseCreate(ULONG buckets, SIZE_T max_size, ULONG flags,
                                   ULONG tag, RTL_TRACE_HASH_FN hash_fn)
{
  if (buckets > 0x100000u) {
    return nullptr;
  }

  if (!buckets) {
    buckets = 64;
  }

  SIZE_T header_size =
      offsetof(RTL_TRACE_DATABASE, Buckets) + (SIZE_T)buckets * sizeof(PVOID);
  ULONG pool_tag = tag ? tag : KI_TAG('T', 'r', 'D', 'b');
  ULONG64 pool_flags =
      (flags & TRACE_IN_PAGED_POOL) ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED;
  PRTL_TRACE_DATABASE db = ExAllocatePool2(pool_flags, header_size, pool_tag);

  if (!db) {
    return nullptr;
  }

  db->Magic = TRACE_DB_MAGIC;
  db->Flags = flags;
  db->Tag = pool_tag;
  db->BucketCount = buckets;
  db->MaximumSize = max_size;
  db->CurrentSize = header_size;
  db->NumberOfTraces = 0;
  db->HashFunction = hash_fn ? hash_fn : trace_default_hash;
  ExInitializeFastMutex(&db->PagedLock);
  KeInitializeSpinLock(&db->NonPagedLock);
  return db;
}

BOOLEAN NTAPI RtlTraceDatabaseDestroy(PVOID db_ptr)
{
  PRTL_TRACE_DATABASE db = (PRTL_TRACE_DATABASE)db_ptr;

  if (!db || db->Magic != TRACE_DB_MAGIC) {
    return FALSE;
  }

  ULONG tag = db->Tag;
  for (ULONG i = 0; i < db->BucketCount; i++) {
    PRTL_TRACE_BLOCK cur = db->Buckets[i];
    while (cur) {
      PRTL_TRACE_BLOCK next = cur->Next;
      cur->Magic = 0;
      ExFreePoolWithTag(cur, tag);
      cur = next;
    }
  }

  db->Magic = 0;
  ExFreePoolWithTag(db, tag);
  return TRUE;
}

BOOLEAN NTAPI RtlTraceDatabaseValidate(PVOID db_ptr)
{
  PRTL_TRACE_DATABASE db = (PRTL_TRACE_DATABASE)db_ptr;

  if (!db || db->Magic != TRACE_DB_MAGIC) {
    return FALSE;
  }

  RtlTraceDatabaseLock(db);
  ULONG seen = 0;
  BOOLEAN ok = TRUE;

  for (ULONG i = 0; i < db->BucketCount && ok; i++) {
    for (PRTL_TRACE_BLOCK cur = db->Buckets[i]; cur; cur = cur->Next) {
      if (cur->Magic != TRACE_BLK_MAGIC || (cur->Size && !cur->Trace)) {
        ok = FALSE;
        break;
      }
      seen++;
    }
  }

  if (seen != db->NumberOfTraces) {
    ok = FALSE;
  }
  RtlTraceDatabaseUnlock(db);
  return ok;
}

static PRTL_TRACE_BLOCK trace_find_locked(PRTL_TRACE_DATABASE db, ULONG bucket,
                                          ULONG count, PVOID *trace)
{
  for (PRTL_TRACE_BLOCK cur = db->Buckets[bucket]; cur; cur = cur->Next) {
    if (cur->Size == count &&
        (!count || memcmp(cur->Trace, trace, count * sizeof(PVOID)) == 0)) {
      return cur;
    }
  }
  return nullptr;
}

BOOLEAN NTAPI RtlTraceDatabaseAdd(PVOID db_ptr, ULONG count, PVOID *trace,
                                  PRTL_TRACE_BLOCK *out_block)
{
  PRTL_TRACE_DATABASE db = (PRTL_TRACE_DATABASE)db_ptr;

  if (!db || db->Magic != TRACE_DB_MAGIC || (count && !trace)) {
    return FALSE;
  }

  ULONG hash = db->HashFunction(count, trace);
  ULONG bucket = hash % db->BucketCount;

  RtlTraceDatabaseLock(db);
  PRTL_TRACE_BLOCK existing = trace_find_locked(db, bucket, count, trace);
  if (existing) {
    existing->Count++;
    if (out_block) {
      *out_block = existing;
    }
    RtlTraceDatabaseUnlock(db);
    return TRUE;
  }

  SIZE_T alloc_size = sizeof(RTL_TRACE_BLOCK) + (SIZE_T)count * sizeof(PVOID);
  if (db->MaximumSize && db->CurrentSize + alloc_size > db->MaximumSize) {
    RtlTraceDatabaseUnlock(db);
    return FALSE;
  }

  ULONG64 pool_flags =
      (db->Flags & TRACE_IN_PAGED_POOL) ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED;
  PRTL_TRACE_BLOCK blk = ExAllocatePool2(pool_flags, alloc_size, db->Tag);
  if (!blk) {
    RtlTraceDatabaseUnlock(db);
    return FALSE;
  }

  blk->Magic = TRACE_BLK_MAGIC;
  blk->Count = 1;
  blk->Size = count;
  blk->UserCount = 0;
  blk->UserSize = 0;
  blk->UserContext = nullptr;
  blk->Trace = count ? (PVOID *)(blk + 1) : nullptr;
  if (count) {
    memcpy(blk->Trace, trace, (SIZE_T)count * sizeof(PVOID));
  }

  blk->Next = db->Buckets[bucket];
  db->Buckets[bucket] = blk;
  db->CurrentSize += alloc_size;
  db->NumberOfTraces++;

  if (out_block) {
    *out_block = blk;
  }
  RtlTraceDatabaseUnlock(db);
  return TRUE;
}

BOOLEAN NTAPI RtlTraceDatabaseFind(PVOID db_ptr, ULONG count, PVOID *trace,
                                   PRTL_TRACE_BLOCK *out_block)
{
  PRTL_TRACE_DATABASE db = (PRTL_TRACE_DATABASE)db_ptr;

  if (!db || db->Magic != TRACE_DB_MAGIC || (count && !trace)) {
    return FALSE;
  }

  ULONG hash = db->HashFunction(count, trace);
  ULONG bucket = hash % db->BucketCount;

  RtlTraceDatabaseLock(db);
  PRTL_TRACE_BLOCK found = trace_find_locked(db, bucket, count, trace);
  if (found && out_block) {
    *out_block = found;
  }
  RtlTraceDatabaseUnlock(db);
  return found != nullptr;
}

BOOLEAN NTAPI RtlTraceDatabaseEnumerate(PVOID db_ptr,
                                        PRTL_TRACE_ENUMERATE enum_ctx,
                                        PRTL_TRACE_BLOCK *out_block)
{
  PRTL_TRACE_DATABASE db = (PRTL_TRACE_DATABASE)db_ptr;

  if (!db || db->Magic != TRACE_DB_MAGIC || !enum_ctx || !out_block) {
    return FALSE;
  }

  RtlTraceDatabaseLock(db);

  if (enum_ctx->Database != db) {
    enum_ctx->Database = db;
    enum_ctx->Index = 0;
    enum_ctx->Block = nullptr;
  }

  PRTL_TRACE_BLOCK next = enum_ctx->Block ? enum_ctx->Block->Next : nullptr;
  ULONG idx = enum_ctx->Block ? enum_ctx->Index + 1 : enum_ctx->Index;

  while (!next && idx < db->BucketCount) {
    next = db->Buckets[idx];
    if (next) {
      enum_ctx->Index = idx;
      break;
    }
    idx++;
  }

  if (!next) {
    enum_ctx->Index = db->BucketCount;
    enum_ctx->Block = nullptr;
    *out_block = nullptr;
    RtlTraceDatabaseUnlock(db);
    return FALSE;
  }

  enum_ctx->Block = next;
  *out_block = next;
  RtlTraceDatabaseUnlock(db);
  return TRUE;
}
