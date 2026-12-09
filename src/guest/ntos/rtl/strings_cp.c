#include "strings.h"

/*
 * the code pages are the files C_<page>.NLS of System32 for the ansi and oem pages of the machine, as the boot loader
 * of windows hands them to the kernel. a page whose file cannot be read is utf-8, as on windows.
 */
typedef struct NLS_TABLES {
    CPTABLEINFO Ansi;
    CPTABLEINFO Oem;
    PVOID AnsiFile;
    PVOID OemFile;
    PUSHORT AnsiLead;
    PUSHORT OemLead;
    BOOLEAN Truncated;
} NLS_TABLES;

static const CPTABLEINFO g_utf8_table = {
    .CodePage = CP_UTF8_ID,
    .MaximumCharacterSize = 4,
    .DefaultChar = '?',
    .UniDefaultChar = 0xFFFD,
    .TransDefaultChar = '?',
    .TransUniDefaultChar = '?',
};

static const USHORT g_empty_lead[256];

static NLS_TABLES *g_tables;

/* what windows exports of the tables, for the macros of the file system headers. */
KI_PAGEDATA USHORT NlsAnsiCodePage = 1252;
KI_PAGEDATA USHORT NlsOemCodePage = 437;
KI_PAGEDATA BOOLEAN NlsMbCodePageTag;
KI_PAGEDATA BOOLEAN NlsMbOemCodePageTag;
KI_PAGEDATA PUSHORT NlsLeadByteInfo = (PUSHORT)g_empty_lead;
KI_PAGEDATA PUSHORT NlsOemLeadByteInfo = (PUSHORT)g_empty_lead;

void NTAPI RtlInitCodePageTable(PUSHORT base, PCPTABLEINFO table)
{
    if (!base || base[1] == CP_UTF8_ID) {
        *table = g_utf8_table;
        return;
    }
    ULONG header = base[0];
    PUSHORT multi = &base[header + 1];
    ULONG wide = base[header] + header;
    table->MaximumCharacterSize = base[2];
    table->DefaultChar = base[3];
    table->UniDefaultChar = base[4];
    table->TransDefaultChar = base[5];
    table->TransUniDefaultChar = base[6];
    memcpy(table->LeadByte, &base[7], MAXIMUM_LEADBYTES);
    table->MultiByteTable = multi;
    /* a table of glyphs may follow the 256 characters, then the count of double byte ranges. */
    ULONG glyphs = multi[256] ? 256 : 0;
    if (multi[257 + glyphs]) {
        table->DBCSOffsets = &multi[258 + glyphs];
        table->DBCSCodePage = 1;
    } else {
        table->DBCSOffsets = nullptr;
        table->DBCSCodePage = 0;
    }
    table->WideCharTable = &base[(USHORT)wide + 1];
    table->CodePage = base[1];
}

static PVOID read_code_page(ULONG page)
{
    WCHAR path[48];
    _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"\\SystemRoot\\System32\\C_%03u.NLS", page);
    path[RTL_NUMBER_OF(path) - 1] = 0;
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, path);
    PFILE_OBJECT file;
    if (!NT_SUCCESS(IopOpenFileObject(&name, FILE_READ_DATA | SYNCHRONIZE, FILE_NON_DIRECTORY_FILE, &file)))
        return nullptr;
    ULONG64 size = 0;
    PVOID data = nullptr;
    if (NT_SUCCESS(IoQueryFileSize(file, &size)) && size >= 0x40 && size < 0x1000000) {
        data = ExAllocatePool2(POOL_FLAG_PAGED, size, STRINGS_POOL_TAG);
        ULONG got = 0;
        if (data && (!NT_SUCCESS(IoReadFileObject(file, data, (ULONG)size, 0, &got)) || got != size)) {
            ExFreePool(data);
            data = nullptr;
        }
    }
    ObDereferenceObject(file);
    return data;
}

/* a value of the file system key that is there and not zero turns the windows 95 form off. */
static BOOLEAN truncated_extensions(void)
{
    ULONG type = 0, value = 0, length = sizeof(value);
    if (NT_SUCCESS(CmQueryValue(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\FileSystem",
                                L"Win95TruncatedExtensions", &type, &value, &length)) &&
        length && value)
        return FALSE;
    return TRUE;
}

static void publish(const NLS_TABLES *t)
{
    if (t->Ansi.CodePage == CP_UTF8_ID || t->Oem.CodePage == CP_UTF8_ID) {
        NlsAnsiCodePage = NlsOemCodePage = CP_UTF8_ID;
        NlsMbCodePageTag = NlsMbOemCodePageTag = FALSE;
        return;
    }
    NlsAnsiCodePage = t->Ansi.CodePage;
    NlsLeadByteInfo = t->AnsiLead;
    NlsMbCodePageTag = t->Ansi.DBCSCodePage != 0;
    NlsOemCodePage = t->Oem.CodePage;
    NlsOemLeadByteInfo = t->OemLead;
    NlsMbOemCodePageTag = t->Oem.DBCSCodePage != 0;
}

static NLS_TABLES *tables(void)
{
    NLS_TABLES *t = __atomic_load_n(&g_tables, __ATOMIC_ACQUIRE);
    if (t)
        return t;
    t = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*t), STRINGS_POOL_TAG);
    if (!t) {
        static const NLS_TABLES fallback = {
            .Ansi = g_utf8_table,
            .Oem = g_utf8_table,
            .AnsiLead = (PUSHORT)g_empty_lead,
            .OemLead = (PUSHORT)g_empty_lead,
            .Truncated = TRUE,
        };
        return (NLS_TABLES *)&fallback;
    }
    ULONG ansi = HalBootInfo->ansi_code_page ? HalBootInfo->ansi_code_page : 1252;
    ULONG oem = HalBootInfo->oem_code_page ? HalBootInfo->oem_code_page : 437;
    if (ansi != CP_UTF8_ID && oem != CP_UTF8_ID) {
        t->AnsiFile = read_code_page(ansi);
        if (t->AnsiFile)
            t->OemFile = oem == ansi ? t->AnsiFile : read_code_page(oem);
        if (!t->OemFile) {
            if (t->AnsiFile)
                ExFreePool(t->AnsiFile);
            t->AnsiFile = nullptr;
        }
    }
    RtlInitCodePageTable(t->AnsiFile, &t->Ansi);
    RtlInitCodePageTable(t->OemFile, &t->Oem);
    t->AnsiLead = t->Ansi.DBCSCodePage ? t->Ansi.DBCSOffsets : (PUSHORT)g_empty_lead;
    t->OemLead = t->Oem.DBCSCodePage ? t->Oem.DBCSOffsets : (PUSHORT)g_empty_lead;
    t->Truncated = truncated_extensions();
    NLS_TABLES *expected = nullptr;
    if (!__atomic_compare_exchange_n(&g_tables, &expected, t, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        if (t->OemFile && t->OemFile != t->AnsiFile)
            ExFreePool(t->OemFile);
        if (t->AnsiFile)
            ExFreePool(t->AnsiFile);
        ExFreePool(t);
        return expected;
    }
    publish(t);
    return t;
}

void RtlpStringsInitializeCodePages(void)
{
    tables();
}

PCPTABLEINFO RtlpStringsAnsiTable(void)
{
    return &tables()->Ansi;
}

PCPTABLEINFO RtlpStringsOemTable(void)
{
    return &tables()->Oem;
}

PUSHORT RtlpStringsLeadBytes(BOOLEAN oem)
{
    NLS_TABLES *t = tables();
    return oem ? t->OemLead : t->AnsiLead;
}

BOOLEAN RtlpStringsTruncatedExtensions(void)
{
    return tables()->Truncated;
}

/* a utf-8 system, or a process whose manifest asked for utf-8 as its ansi or oem page. */
BOOLEAN RtlpIsUtf8Process(BOOLEAN oem)
{
    NLS_TABLES *t = tables();
    if (t->Ansi.CodePage == CP_UTF8_ID || t->Oem.CodePage == CP_UTF8_ID)
        return TRUE;
    PPEB peb = PsCurrentProcess()->Peb;
    if (!peb)
        return FALSE;
    USHORT page = 0;
    if (!NT_SUCCESS(KiCopyFromUser(&page, oem ? &peb->OemCodePage : &peb->ActiveCodePage, sizeof(page))))
        return FALSE;
    return page == CP_UTF8_ID;
}

/* the case table of windows changes nothing between z and U+00C0. */
WCHAR RtlpStringsUpcase(WCHAR c)
{
    if (c < 'a')
        return c;
    if (c <= 'z')
        return (WCHAR)(c - 32);
    return c < 0xC0 ? c : RtlUpcaseUnicodeChar(c);
}

WCHAR RtlpStringsDowncase(WCHAR c)
{
    if (c < 'A')
        return c;
    if (c <= 'Z')
        return (WCHAR)(c + 32);
    return c < 0xC0 ? c : RtlDowncaseUnicodeChar(c);
}

void NTAPI RtlGetDefaultCodePage(PUSHORT ansi, PUSHORT oem)
{
    NLS_TABLES *t = tables();
    *ansi = t->Ansi.CodePage;
    *oem = t->Oem.CodePage;
}

/* ------------------------------------------------------------------ conversions with a table */

NTSTATUS NTAPI RtlCustomCPToUnicodeN(PCPTABLEINFO table, PWCH unicode, ULONG max_unicode_bytes, PULONG unicode_bytes,
                                     PCH custom, ULONG custom_bytes)
{
    if (!table || table->CodePage == CP_UTF8_ID) {
        ULONG ignored;
        PULONG written = unicode_bytes ? unicode_bytes : &ignored;
        if (!custom_bytes) {
            *written = 0;
            return STATUS_SUCCESS;
        }
        if (RtlUTF8ToUnicodeN(unicode, max_unicode_bytes, written, custom, custom_bytes) == STATUS_BUFFER_TOO_SMALL)
            return STATUS_BUFFER_OVERFLOW;
        return STATUS_SUCCESS;
    }
    ULONG room = max_unicode_bytes / sizeof(WCHAR), left = custom_bytes;
    const UCHAR *in = (const UCHAR *)custom;
    if (table->DBCSCodePage) {
        PWCH out = unicode;
        PUSHORT offsets = table->DBCSOffsets;
        while (room && left) {
            room--;
            left--;
            USHORT row = offsets[*in];
            if (row) {
                /* a lead byte with no trail byte gives a nul. */
                if (!left) {
                    *out++ = 0;
                    break;
                }
                left--;
                *out++ = offsets[row + in[1]];
                in += 2;
            } else {
                *out++ = table->MultiByteTable[*in++];
            }
        }
        if (unicode_bytes)
            *unicode_bytes = (ULONG)((PUCHAR)out - (PUCHAR)unicode);
    } else {
        ULONG n = room < custom_bytes ? room : custom_bytes;
        if (unicode_bytes)
            *unicode_bytes = n * sizeof(WCHAR);
        for (ULONG i = 0; i < n; i++)
            unicode[i] = table->MultiByteTable[in[i]];
        left = custom_bytes;
    }
    return room < left ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlUnicodeToCustomCPN(PCPTABLEINFO table, PCH custom, ULONG max_custom_bytes, PULONG custom_bytes,
                                     PWCH unicode, ULONG unicode_bytes)
{
    if (!table || table->CodePage == CP_UTF8_ID) {
        ULONG ignored;
        PULONG written = custom_bytes ? custom_bytes : &ignored;
        if (!unicode_bytes) {
            *written = 0;
            return STATUS_SUCCESS;
        }
        if (RtlUnicodeToUTF8N(custom, max_custom_bytes, written, unicode, unicode_bytes) == STATUS_BUFFER_TOO_SMALL)
            return STATUS_BUFFER_OVERFLOW;
        return STATUS_SUCCESS;
    }
    ULONG chars = unicode_bytes / sizeof(WCHAR), room = max_custom_bytes;
    PCH out = custom;
    if (table->DBCSCodePage) {
        const USHORT *wide = table->WideCharTable;
        for (PWCH in = unicode; chars && room;) {
            USHORT code = wide[*in++];
            if (code >> 8) {
                if (room-- < 2)
                    break;
                *out++ = (CHAR)(code >> 8);
            }
            *out++ = (CHAR)code;
            room--;
            chars--;
        }
        if (custom_bytes)
            *custom_bytes = (ULONG)(out - custom);
    } else {
        const UCHAR *wide = table->WideCharTable;
        ULONG n = chars < max_custom_bytes ? chars : max_custom_bytes;
        if (custom_bytes)
            *custom_bytes = n;
        for (ULONG i = 0; i < n; i++)
            custom[i] = (CHAR)wide[unicode[i]];
    }
    return room < chars ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

/* a character goes to the page and back before it is upcased, so the best fit of the page is what is upcased. */
NTSTATUS NTAPI RtlUpcaseUnicodeToCustomCPN(PCPTABLEINFO table, PCH custom, ULONG max_custom_bytes, PULONG custom_bytes,
                                           PWCH unicode, ULONG unicode_bytes)
{
    ULONG chars = unicode_bytes / sizeof(WCHAR), room = max_custom_bytes;
    if (table->DBCSCodePage) {
        PUSHORT offsets = table->DBCSOffsets;
        const USHORT *wide = table->WideCharTable;
        PCH out = custom;
        for (PWCH in = unicode; chars && room;) {
            USHORT code = wide[*in++];
            USHORT row = offsets[code >> 8];
            WCHAR back = row ? offsets[row + (UCHAR)code] : table->MultiByteTable[(UCHAR)code];
            code = wide[RtlpStringsUpcase(back)];
            if (code >> 8) {
                if (room-- < 2)
                    break;
                *out++ = (CHAR)(code >> 8);
            }
            *out++ = (CHAR)code;
            room--;
            chars--;
        }
        if (custom_bytes)
            *custom_bytes = (ULONG)(out - custom);
    } else {
        const UCHAR *wide = table->WideCharTable;
        ULONG n = chars < room ? chars : room;
        if (custom_bytes)
            *custom_bytes = n;
        for (ULONG i = 0; i < n; i++)
            custom[i] = (CHAR)wide[RtlpStringsUpcase(table->MultiByteTable[wide[unicode[i]]])];
    }
    return room < chars ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

static NTSTATUS upcase_single_byte(PCHAR out, ULONG room, PULONG written, PCWCH in, ULONG chars,
                                   const CPTABLEINFO *table)
{
    const UCHAR *wide = table->WideCharTable;
    ULONG n = chars < room ? chars : room;
    if (written)
        *written = n;
    for (ULONG i = 0; i < n; i++)
        out[i] = (CHAR)wide[RtlpStringsUpcase(table->MultiByteTable[wide[in[i]]])];
    return room < chars ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

/* windows takes the ansi tables here even for the oem page, which are the same page on every double byte system. */
static NTSTATUS upcase_multi_byte(PCHAR out, ULONG room, PULONG written, PCWCH in, ULONG chars)
{
    NLS_TABLES *t = tables();
    const USHORT *wide = t->Ansi.WideCharTable;
    PCHAR start = out;
    while (chars && room) {
        USHORT code = wide[*in++];
        USHORT row = t->AnsiLead[code >> 8];
        WCHAR back = row ? t->Ansi.DBCSOffsets[row + (UCHAR)code] : t->Ansi.MultiByteTable[(UCHAR)code];
        code = wide[RtlpStringsUpcase(back)];
        if (code >> 8) {
            if (room-- < 2)
                break;
            *out++ = (CHAR)(code >> 8);
        }
        *out++ = (CHAR)code;
        room--;
        chars--;
    }
    if (written)
        *written = (ULONG)(out - start);
    return room < chars ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

/* upcased 64 characters at a time, a surrogate pair never cut in two. */
static NTSTATUS upcase_utf8(PCHAR out, ULONG room, PULONG written, PCWCH in, ULONG chars)
{
    WCHAR chunk[64];
    ULONG total = 0;
    NTSTATUS status = STATUS_SUCCESS;
    while (chars && room) {
        ULONG n = chars;
        if (n >= 64) {
            n = 64;
            if (chars != 64 && in[63] >= 0xD800 && in[63] <= 0xDBFF)
                n = 63;
        }
        for (ULONG i = 0; i < n; i++)
            chunk[i] = RtlpStringsUpcase(in[i]);
        ULONG got = 0;
        if (!NT_SUCCESS(RtlUnicodeToUTF8N(out, room, &got, chunk, n * sizeof(WCHAR)))) {
            total += got;
            status = STATUS_BUFFER_OVERFLOW;
            break;
        }
        out += got;
        room -= got;
        total += got;
        chars -= n;
        in += n;
    }
    if (written)
        *written = total;
    return status;
}

/* ------------------------------------------------------------------ ansi */

NTSTATUS NTAPI RtlMultiByteToUnicodeSize(PULONG unicode_bytes, const CHAR *multi, ULONG multi_bytes)
{
    if (RtlpIsUtf8Process(FALSE)) {
        if (multi_bytes)
            RtlUTF8ToUnicodeN(nullptr, 0, unicode_bytes, multi, multi_bytes);
        else
            *unicode_bytes = 0;
        return STATUS_SUCCESS;
    }
    NLS_TABLES *t = tables();
    ULONG size = 0;
    if (!t->Ansi.DBCSCodePage) {
        size = multi_bytes * sizeof(WCHAR);
    } else {
        const UCHAR *in = (const UCHAR *)multi;
        while (multi_bytes) {
            multi_bytes--;
            if (t->AnsiLead[*in++]) {
                if (!multi_bytes) {
                    size += sizeof(WCHAR);
                    break;
                }
                multi_bytes--;
                in++;
            }
            size += sizeof(WCHAR);
        }
    }
    *unicode_bytes = size;
    return STATUS_SUCCESS;
}

static ULONG unicode_to_multi_size(PCWCH unicode, ULONG unicode_bytes)
{
    NLS_TABLES *t = tables();
    ULONG chars = unicode_bytes / sizeof(WCHAR);
    if (!t->Ansi.DBCSCodePage)
        return chars;
    const USHORT *wide = t->Ansi.WideCharTable;
    ULONG size = 0;
    while (chars--)
        size += (wide[*unicode++] >> 8 ? 1 : 0) + 1;
    return size;
}

NTSTATUS NTAPI RtlUnicodeToMultiByteSize(PULONG multi_bytes, PCWCH unicode, ULONG unicode_bytes)
{
    if (RtlpIsUtf8Process(FALSE)) {
        if (unicode_bytes)
            RtlUnicodeToUTF8N(nullptr, 0, multi_bytes, unicode, unicode_bytes);
        else
            *multi_bytes = 0;
        return STATUS_SUCCESS;
    }
    *multi_bytes = unicode_to_multi_size(unicode, unicode_bytes);
    return STATUS_SUCCESS;
}

ULONG NTAPI RtlxUnicodeStringToOemSize(PCUNICODE_STRING s)
{
    ULONG size = 0;
    if (RtlpIsUtf8Process(FALSE)) {
        if (s->Length)
            RtlUnicodeToUTF8N(nullptr, 0, &size, s->Buffer, s->Length);
    } else {
        size = unicode_to_multi_size(s->Buffer, s->Length);
    }
    return size + 1;
}

ULONG NTAPI RtlxUnicodeStringToAnsiSize(PCUNICODE_STRING s)
{
    return RtlxUnicodeStringToOemSize(s);
}

ULONG NTAPI RtlUnicodeStringToOemSize(PCUNICODE_STRING s)
{
    return RtlxUnicodeStringToOemSize(s);
}

ULONG NTAPI RtlxOemStringToUnicodeSize(PCOEM_STRING s)
{
    ULONG size = 0;
    RtlMultiByteToUnicodeSize(&size, s->Buffer, s->Length);
    return size + sizeof(WCHAR);
}

ULONG NTAPI RtlxAnsiStringToUnicodeSize(PCANSI_STRING s)
{
    return RtlxOemStringToUnicodeSize(s);
}

ULONG NTAPI RtlAnsiStringToUnicodeSize(PCANSI_STRING s)
{
    return RtlxOemStringToUnicodeSize(s);
}

ULONG NTAPI RtlOemStringToUnicodeSize(PCOEM_STRING s)
{
    return RtlxOemStringToUnicodeSize(s);
}

/* one character of an ansi string, the pointer moved past the bytes it takes. */
WCHAR NTAPI RtlAnsiCharToUnicodeChar(PUCHAR *source)
{
    WCHAR c = ' ';
    const UCHAR *in = *source;
    ULONG bytes = 1;
    BOOLEAN utf8 = RtlpIsUtf8Process(FALSE);
    if (utf8) {
        if (*in >= 0xC0)
            bytes = *in < 0xE0 ? 2 : *in < 0xF0 ? 3 : *in < 0xF8 ? 4 : 1;
    } else if (RtlpStringsLeadBytes(FALSE)[*in]) {
        bytes = 2;
    }
    const CPTABLEINFO *table = utf8 ? &g_utf8_table : RtlpStringsAnsiTable();
    if (table->CodePage == CP_UTF8_ID) {
        ULONG written;
        RtlUTF8ToUnicodeN(&c, sizeof(c), &written, (PCCH)in, bytes);
    } else if (table->DBCSCodePage) {
        USHORT row = table->DBCSOffsets[*in];
        if (!row)
            c = table->MultiByteTable[*in];
        else
            c = bytes < 2 ? 0 : table->DBCSOffsets[row + in[1]];
    } else {
        c = table->MultiByteTable[*in];
    }
    *source += bytes;
    return c;
}

NTSTATUS NTAPI RtlUpcaseUnicodeToMultiByteN(PCHAR multi, ULONG max_multi_bytes, PULONG multi_bytes, PCWCH unicode,
                                            ULONG unicode_bytes)
{
    ULONG chars = unicode_bytes / sizeof(WCHAR);
    if (RtlpIsUtf8Process(FALSE))
        return upcase_utf8(multi, max_multi_bytes, multi_bytes, unicode, chars);
    NLS_TABLES *t = tables();
    if (t->Ansi.DBCSCodePage)
        return upcase_multi_byte(multi, max_multi_bytes, multi_bytes, unicode, chars);
    return upcase_single_byte(multi, max_multi_bytes, multi_bytes, unicode, chars, &t->Ansi);
}

NTSTATUS RtlpStringsBuffer(BOOLEAN allocate, ULONG bytes, PVOID *buffer, PUSHORT maximum)
{
    if (allocate) {
        *buffer = ExAllocatePool2(POOL_FLAG_PAGED, bytes, STRINGS_POOL_TAG);
        if (!*buffer) {
            *maximum = 0;
            return STATUS_NO_MEMORY;
        }
        *maximum = (USHORT)bytes;
        return STATUS_SUCCESS;
    }
    return bytes <= *maximum && *buffer ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW;
}

static void drop_buffer(BOOLEAN allocate, PVOID *buffer, PUSHORT maximum)
{
    if (!allocate)
        return;
    ExFreePool(*buffer);
    *buffer = nullptr;
    *maximum = 0;
}

NTSTATUS NTAPI RtlUpcaseUnicodeStringToAnsiString(PANSI_STRING dst, PCUNICODE_STRING src, BOOLEAN allocate)
{
    ULONG bytes = 0;
    RtlUnicodeToMultiByteSize(&bytes, src->Buffer, src->Length);
    bytes++;
    if (bytes > 0xFFFF)
        return STATUS_INVALID_PARAMETER_2;
    NTSTATUS status = RtlpStringsBuffer(allocate, bytes, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    if (!NT_SUCCESS(status))
        return status;
    status = RtlUpcaseUnicodeToMultiByteN(dst->Buffer, dst->MaximumLength, &bytes, src->Buffer, src->Length);
    if (NT_SUCCESS(status)) {
        dst->Buffer[bytes] = 0;
        dst->Length = (USHORT)bytes;
        return STATUS_SUCCESS;
    }
    drop_buffer(allocate, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    return status;
}

/* ------------------------------------------------------------------ oem */

/* windows 26300 converts to the oem page with the ansi table, and from it with the oem table. */
NTSTATUS NTAPI RtlUnicodeToOemN(PCHAR oem, ULONG max_oem_bytes, PULONG oem_bytes, PCWCH unicode, ULONG unicode_bytes)
{
    PCPTABLEINFO table = RtlpIsUtf8Process(FALSE) ? (PCPTABLEINFO)&g_utf8_table : RtlpStringsAnsiTable();
    return RtlUnicodeToCustomCPN(table, oem, max_oem_bytes, oem_bytes, (PWCH)unicode, unicode_bytes);
}

NTSTATUS NTAPI RtlOemToUnicodeN(PWCH unicode, ULONG max_unicode_bytes, PULONG unicode_bytes, PCCH oem, ULONG oem_bytes)
{
    PCPTABLEINFO table;
    if (RtlpIsUtf8Process(TRUE)) {
        table = (PCPTABLEINFO)&g_utf8_table;
    } else {
        NLS_TABLES *t = tables();
        table = t->Ansi.CodePage == 1 ? &t->Ansi : &t->Oem;
    }
    return RtlCustomCPToUnicodeN(table, unicode, max_unicode_bytes, unicode_bytes, (PCH)oem, oem_bytes);
}

NTSTATUS NTAPI RtlUpcaseUnicodeToOemN(PCHAR oem, ULONG max_oem_bytes, PULONG oem_bytes, PCWCH unicode,
                                      ULONG unicode_bytes)
{
    ULONG chars = unicode_bytes / sizeof(WCHAR);
    if (RtlpIsUtf8Process(TRUE))
        return upcase_utf8(oem, max_oem_bytes, oem_bytes, unicode, chars);
    NLS_TABLES *t = tables();
    if (!t->Oem.DBCSCodePage)
        return upcase_single_byte(oem, max_oem_bytes, oem_bytes, unicode, chars, &t->Oem);
    return upcase_multi_byte(oem, max_oem_bytes, oem_bytes, unicode, chars);
}

/*
 * the conversion failed where the oem string holds the default character of the page and the unicode one did not
 * hold the character that stands for it.
 */
static BOOLEAN unicode_to_oem_worked(PCOEM_STRING oem, PCUNICODE_STRING unicode)
{
    if (RtlpIsUtf8Process(TRUE))
        return TRUE;
    NLS_TABLES *t = tables();
    USHORT fallback = t->Oem.DefaultChar;
    WCHAR stands = t->Oem.TransDefaultChar;
    const UCHAR *bytes = (const UCHAR *)oem->Buffer;
    ULONG length = oem->Length;
    if (t->Oem.DBCSCodePage) {
        for (ULONG i = 0, u = 0; i < length; i++, u++) {
            if (t->OemLead[bytes[i]] && i + 1 < length) {
                i++;
                if ((USHORT)(bytes[i - 1] << 8 | bytes[i]) == fallback && unicode->Buffer[u] != stands)
                    return FALSE;
            } else if ((CHAR)bytes[i] == (UCHAR)fallback && unicode->Buffer[u] != stands) {
                return FALSE;
            }
        }
    } else {
        for (ULONG i = 0; i < length; i++)
            if ((CHAR)bytes[i] == (UCHAR)fallback && unicode->Buffer[i] != stands)
                return FALSE;
    }
    return TRUE;
}

NTSTATUS NTAPI RtlOemStringToUnicodeString(PUNICODE_STRING dst, PCOEM_STRING src, BOOLEAN allocate)
{
    ULONG bytes = 0;
    RtlMultiByteToUnicodeSize(&bytes, src->Buffer, src->Length);
    bytes += sizeof(WCHAR);
    if (bytes > 0xFFFE)
        return STATUS_INVALID_PARAMETER_2;
    NTSTATUS status = RtlpStringsBuffer(allocate, bytes, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    if (!NT_SUCCESS(status))
        return status;
    status = RtlOemToUnicodeN(dst->Buffer, dst->MaximumLength, &bytes, src->Buffer, src->Length);
    if (NT_SUCCESS(status)) {
        dst->Buffer[bytes / sizeof(WCHAR)] = 0;
        dst->Length = (USHORT)bytes;
        return STATUS_SUCCESS;
    }
    drop_buffer(allocate, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    return status;
}

NTSTATUS NTAPI RtlOemStringToCountedUnicodeString(PUNICODE_STRING dst, PCOEM_STRING src, BOOLEAN allocate)
{
    ULONG bytes = 0;
    RtlMultiByteToUnicodeSize(&bytes, src->Buffer, src->Length);
    if (!bytes) {
        dst->Length = dst->MaximumLength = 0;
        dst->Buffer = nullptr;
        return STATUS_SUCCESS;
    }
    if (bytes > 0xFFFE)
        return STATUS_INVALID_PARAMETER_2;
    NTSTATUS status = RtlpStringsBuffer(allocate, bytes, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    if (!NT_SUCCESS(status))
        return status;
    status = RtlOemToUnicodeN(dst->Buffer, dst->MaximumLength, &bytes, src->Buffer, src->Length);
    if (NT_SUCCESS(status))
        dst->Length = (USHORT)bytes;
    else
        drop_buffer(allocate, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    return status;
}

NTSTATUS NTAPI RtlUnicodeStringToOemString(POEM_STRING dst, PCUNICODE_STRING src, BOOLEAN allocate)
{
    ULONG bytes = 0;
    RtlUnicodeToMultiByteSize(&bytes, src->Buffer, src->Length);
    bytes++;
    if (bytes > 0xFFFF)
        return STATUS_INVALID_PARAMETER_2;
    NTSTATUS status = RtlpStringsBuffer(allocate, bytes, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    if (!NT_SUCCESS(status))
        return status;
    status = RtlUnicodeToOemN(dst->Buffer, dst->MaximumLength, &bytes, src->Buffer, src->Length);
    if (NT_SUCCESS(status)) {
        dst->Buffer[bytes] = 0;
        dst->Length = (USHORT)bytes;
        return STATUS_SUCCESS;
    }
    drop_buffer(allocate, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    return status;
}

NTSTATUS NTAPI RtlUnicodeStringToCountedOemString(POEM_STRING dst, PCUNICODE_STRING src, BOOLEAN allocate)
{
    ULONG bytes = 0;
    RtlUnicodeToMultiByteSize(&bytes, src->Buffer, src->Length);
    if (!bytes) {
        dst->Length = dst->MaximumLength = 0;
        dst->Buffer = nullptr;
        return STATUS_SUCCESS;
    }
    if (bytes > 0xFFFF)
        return STATUS_INVALID_PARAMETER_2;
    NTSTATUS status = RtlpStringsBuffer(allocate, bytes, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    if (!NT_SUCCESS(status))
        return status;
    status = RtlUnicodeToOemN(dst->Buffer, dst->MaximumLength, &bytes, src->Buffer, src->Length);
    if (NT_SUCCESS(status)) {
        dst->Length = (USHORT)bytes;
        if (!unicode_to_oem_worked(dst, src))
            status = STATUS_UNMAPPABLE_CHARACTER;
    }
    if (!NT_SUCCESS(status))
        drop_buffer(allocate, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    return status;
}

NTSTATUS NTAPI RtlUpcaseUnicodeStringToOemString(POEM_STRING dst, PCUNICODE_STRING src, BOOLEAN allocate)
{
    ULONG bytes = 0;
    RtlUnicodeToMultiByteSize(&bytes, src->Buffer, src->Length);
    bytes++;
    if (bytes > 0xFFFF)
        return STATUS_INVALID_PARAMETER_2;
    NTSTATUS status = RtlpStringsBuffer(allocate, bytes, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    if (!NT_SUCCESS(status))
        return status;
    status = RtlUpcaseUnicodeToOemN(dst->Buffer, dst->MaximumLength, &bytes, src->Buffer, src->Length);
    if (NT_SUCCESS(status)) {
        dst->Length = (USHORT)bytes;
        dst->Buffer[bytes] = 0;
        if (!unicode_to_oem_worked(dst, src))
            status = STATUS_UNMAPPABLE_CHARACTER;
    }
    if (!NT_SUCCESS(status))
        drop_buffer(allocate, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    return status;
}

/* the size is the oem one here, not the ansi one the other routines take. */
NTSTATUS NTAPI RtlUpcaseUnicodeStringToCountedOemString(POEM_STRING dst, PCUNICODE_STRING src, BOOLEAN allocate)
{
    ULONG bytes = 0;
    if (RtlpIsUtf8Process(FALSE)) {
        if (src->Length)
            RtlUnicodeToUTF8N(nullptr, 0, &bytes, src->Buffer, src->Length);
    } else {
        bytes = unicode_to_multi_size(src->Buffer, src->Length);
    }
    if (!bytes) {
        dst->Length = dst->MaximumLength = 0;
        dst->Buffer = nullptr;
        return STATUS_SUCCESS;
    }
    if (bytes > 0xFFFF)
        return STATUS_INVALID_PARAMETER_2;
    NTSTATUS status = RtlpStringsBuffer(allocate, bytes, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    if (!NT_SUCCESS(status))
        return status;
    ULONG chars = src->Length / sizeof(WCHAR);
    if (RtlpIsUtf8Process(FALSE)) {
        status = upcase_utf8(dst->Buffer, dst->MaximumLength, &bytes, src->Buffer, chars);
    } else {
        NLS_TABLES *t = tables();
        if (!t->Oem.DBCSCodePage)
            status = upcase_single_byte(dst->Buffer, dst->MaximumLength, &bytes, src->Buffer, chars, &t->Oem);
        else
            status = upcase_multi_byte(dst->Buffer, dst->MaximumLength, &bytes, src->Buffer, chars);
    }
    if (NT_SUCCESS(status)) {
        dst->Length = (USHORT)bytes;
        if (!unicode_to_oem_worked(dst, src))
            status = STATUS_UNMAPPABLE_CHARACTER;
    }
    if (!NT_SUCCESS(status))
        drop_buffer(allocate, (PVOID *)&dst->Buffer, &dst->MaximumLength);
    return status;
}

/*
 * a character a short name may hold in the oem page: its round trip through the page, upcased, must not be the
 * default character. the character is replaced by that form.
 */
BOOLEAN NTAPI RtlIsValidOemCharacter(PWCHAR c)
{
    if (RtlpIsUtf8Process(TRUE)) {
        if (*c <= 0x7F) {
            *c = RtlpStringsUpcase(*c);
            return TRUE;
        }
        return FALSE;
    }
    NLS_TABLES *t = tables();
    WCHAR upper;
    USHORT code;
    if (t->Oem.DBCSCodePage) {
        const USHORT *wide = t->Oem.WideCharTable;
        USHORT oem = wide[*c];
        USHORT row = t->OemLead[oem >> 8];
        upper = RtlpStringsUpcase(row ? t->Oem.DBCSOffsets[row + (UCHAR)oem] : t->Oem.MultiByteTable[(UCHAR)oem]);
        code = wide[upper];
    } else {
        const UCHAR *wide = t->Oem.WideCharTable;
        upper = RtlpStringsUpcase(t->Oem.MultiByteTable[wide[*c]]);
        code = (USHORT)(SHORT)(CHAR)wide[upper];
    }
    if (code == t->Oem.DefaultChar)
        return FALSE;
    *c = upper;
    return TRUE;
}
