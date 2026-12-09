#include "../ntos.h"

/* the run time library routines of ntoskrnl drivers call that the shared rtl does not carry. */

/*
 * a data directory of an image, mapped as the loader lays it or as its file is: the low bit of the base also tells
 * a file layout, as on windows.
 */
PVOID NTAPI RtlImageDirectoryEntryToData(PVOID base, BOOLEAN mapped, USHORT entry, PULONG size)
{
    if ((ULONG_PTR)base & 1) {
        base = (PVOID)((ULONG_PTR)base & ~(ULONG_PTR)1);
        mapped = FALSE;
    }
    PIMAGE_NT_HEADERS64 nt = RtlImageNtHeader(base);
    if (!nt)
        return nullptr;
    ULONG rva, length;
    if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        if (entry >= nt->OptionalHeader.NumberOfRvaAndSizes)
            return nullptr;
        rva = nt->OptionalHeader.DataDirectory[entry].VirtualAddress;
        length = nt->OptionalHeader.DataDirectory[entry].Size;
    } else {
        PIMAGE_NT_HEADERS32 nt32 = (PIMAGE_NT_HEADERS32)nt;
        if (entry >= nt32->OptionalHeader.NumberOfRvaAndSizes)
            return nullptr;
        rva = nt32->OptionalHeader.DataDirectory[entry].VirtualAddress;
        length = nt32->OptionalHeader.DataDirectory[entry].Size;
    }
    if (!rva)
        return nullptr;
    *size = length;
    if (mapped || rva < nt->OptionalHeader.SizeOfHeaders)
        return (PUCHAR)base + rva;
    PIMAGE_SECTION_HEADER section = IMAGE_FIRST_SECTION(nt);
    for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (rva >= section[i].VirtualAddress && rva < section[i].VirtualAddress + section[i].SizeOfRawData)
            return (PUCHAR)base + section[i].PointerToRawData + (rva - section[i].VirtualAddress);
    }
    return nullptr;
}

/* "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}" in a buffer RtlFreeUnicodeString frees. */
NTSTATUS NTAPI RtlStringFromGUID(const GUID *guid, PUNICODE_STRING out)
{
    static const USHORT chars = 38;
    PWCHAR buffer = MimeRtlAllocate((chars + 1) * sizeof(WCHAR));
    if (!buffer)
        return STATUS_NO_MEMORY;
    _snwprintf(buffer, chars + 1, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", guid->Data1, guid->Data2,
               guid->Data3, guid->Data4[0], guid->Data4[1], guid->Data4[2], guid->Data4[3], guid->Data4[4],
               guid->Data4[5], guid->Data4[6], guid->Data4[7]);
    buffer[chars] = 0;
    out->Buffer = buffer;
    out->Length = chars * sizeof(WCHAR);
    out->MaximumLength = (chars + 1) * sizeof(WCHAR);
    return STATUS_SUCCESS;
}

static BOOLEAN hex_digits(const WCHAR *s, ULONG count, ULONG64 *value)
{
    *value = 0;
    for (ULONG i = 0; i < count; i++) {
        WCHAR c = s[i];
        ULONG d = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : c >= L'A' && c <= L'F' ? c - L'A' + 10 : 16;
        if (d == 16)
            return FALSE;
        *value = *value << 4 | d;
    }
    return TRUE;
}

/* exactly the braced form RtlStringFromGUID writes, digits of either case. */
NTSTATUS NTAPI RtlGUIDFromString(PCUNICODE_STRING string, GUID *guid)
{
    const WCHAR *s = string->Buffer;
    if (string->Length != 38 * sizeof(WCHAR) || s[0] != L'{' || s[9] != L'-' || s[14] != L'-' || s[19] != L'-' ||
        s[24] != L'-' || s[37] != L'}')
        return STATUS_INVALID_PARAMETER;
    ULONG64 v;
    GUID g;
    if (!hex_digits(s + 1, 8, &v))
        return STATUS_INVALID_PARAMETER;
    g.Data1 = (ULONG)v;
    if (!hex_digits(s + 10, 4, &v))
        return STATUS_INVALID_PARAMETER;
    g.Data2 = (USHORT)v;
    if (!hex_digits(s + 15, 4, &v))
        return STATUS_INVALID_PARAMETER;
    g.Data3 = (USHORT)v;
    static const UCHAR at[8] = {20, 22, 25, 27, 29, 31, 33, 35};
    for (ULONG i = 0; i < 8; i++) {
        if (!hex_digits(s + at[i], 2, &v))
            return STATUS_INVALID_PARAMETER;
        g.Data4[i] = (UCHAR)v;
    }
    *guid = g;
    return STATUS_SUCCESS;
}

/* enumerating a generic table without splaying walks it in order from the entry the restart key names. */
#define TABLE_USER_DATA(links) ((PVOID)((PUCHAR)(links) + sizeof(RTL_SPLAY_LINKS) + sizeof(LIST_ENTRY)))

static PRTL_SPLAY_LINKS leftmost(PRTL_SPLAY_LINKS node)
{
    while (node->LeftChild)
        node = node->LeftChild;
    return node;
}

static PRTL_SPLAY_LINKS successor(PRTL_SPLAY_LINKS node)
{
    if (node->RightChild)
        return leftmost(node->RightChild);
    /* the root is its own parent. */
    while (node->Parent != node && node->Parent->RightChild == node)
        node = node->Parent;
    return node->Parent != node ? node->Parent : nullptr;
}

PVOID NTAPI RtlEnumerateGenericTableWithoutSplaying(PRTL_GENERIC_TABLE table, PVOID *restart)
{
    if (!table->TableRoot)
        return nullptr;
    PRTL_SPLAY_LINKS next = *restart ? successor(*restart) : leftmost(table->TableRoot);
    if (!next)
        return nullptr;
    *restart = next;
    return TABLE_USER_DATA(next);
}
