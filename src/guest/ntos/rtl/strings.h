#ifndef MIME_NTOS_RTL_STRINGS_H
#define MIME_NTOS_RTL_STRINGS_H

#include "../ntos.h"

typedef CHAR *PCH;
typedef CHAR *PSZ;

#ifndef STATUS_UNMAPPABLE_CHARACTER
#define STATUS_UNMAPPABLE_CHARACTER ((NTSTATUS)0xC0000162L)
#endif

typedef const STRING *PCOEM_STRING;

#define MAXIMUM_LEADBYTES 12

typedef struct _CPTABLEINFO {
    USHORT CodePage;
    USHORT MaximumCharacterSize;
    USHORT DefaultChar;
    USHORT UniDefaultChar;
    USHORT TransDefaultChar;
    USHORT TransUniDefaultChar;
    USHORT DBCSCodePage;
    UCHAR LeadByte[MAXIMUM_LEADBYTES];
    PUSHORT MultiByteTable;
    PVOID WideCharTable;
    PUSHORT DBCSRanges;
    PUSHORT DBCSOffsets;
} CPTABLEINFO, *PCPTABLEINFO;

typedef struct _GENERATE_NAME_CONTEXT {
    USHORT Checksum;
    BOOLEAN ChecksumInserted;
    UCHAR NameLength;
    WCHAR NameBuffer[8];
    ULONG ExtensionLength;
    WCHAR ExtensionBuffer[4];
    ULONG LastIndexValue;
} GENERATE_NAME_CONTEXT, *PGENERATE_NAME_CONTEXT;

static_assert(sizeof(CPTABLEINFO) == 0x40);
static_assert(sizeof(GENERATE_NAME_CONTEXT) == 0x24);

#define STRINGS_POOL_TAG KI_TAG('S', 't', 'r', 'g')
#define CP_UTF8_ID 0xFDE9

/*
 * the code pages of the machine as the kernel converts with them, read from System32 on first use. the oem and ansi
 * routines call this; the boot calls it once the system root can be read.
 */
void RtlpStringsInitializeCodePages(void);
PCPTABLEINFO RtlpStringsAnsiTable(void);
PCPTABLEINFO RtlpStringsOemTable(void);
/* the lead byte table of the ansi or oem code page, 256 words that are all zero for a single byte one. */
PUSHORT RtlpStringsLeadBytes(BOOLEAN oem);
BOOLEAN RtlpIsUtf8Process(BOOLEAN oem);
/* windows 95 truncated extensions: a long extension of a short name ends with a tilde. */
BOOLEAN RtlpStringsTruncatedExtensions(void);
WCHAR RtlpStringsUpcase(WCHAR c);
WCHAR RtlpStringsDowncase(WCHAR c);

NTSTATUS NTAPI RtlCustomCPToUnicodeN(PCPTABLEINFO table, PWCH unicode, ULONG max_unicode_bytes, PULONG unicode_bytes,
                                     PCH custom, ULONG custom_bytes);
NTSTATUS NTAPI RtlUnicodeToCustomCPN(PCPTABLEINFO table, PCH custom, ULONG max_custom_bytes, PULONG custom_bytes,
                                     PWCH unicode, ULONG unicode_bytes);
NTSTATUS NTAPI RtlUnicodeToOemN(PCHAR oem, ULONG max_oem_bytes, PULONG oem_bytes, PCWCH unicode, ULONG unicode_bytes);
NTSTATUS NTAPI RtlOemToUnicodeN(PWCH unicode, ULONG max_unicode_bytes, PULONG unicode_bytes, PCCH oem, ULONG oem_bytes);
NTSTATUS NTAPI RtlUpcaseUnicodeToOemN(PCHAR oem, ULONG max_oem_bytes, PULONG oem_bytes, PCWCH unicode,
                                      ULONG unicode_bytes);
NTSTATUS NTAPI RtlMultiByteToUnicodeSize(PULONG unicode_bytes, const CHAR *multi, ULONG multi_bytes);
NTSTATUS NTAPI RtlUnicodeToMultiByteSize(PULONG multi_bytes, PCWCH unicode, ULONG unicode_bytes);
NTSTATUS NTAPI RtlUpcaseUnicodeStringToCountedOemString(POEM_STRING dst, PCUNICODE_STRING src, BOOLEAN allocate);
BOOLEAN NTAPI RtlIsValidOemCharacter(PWCHAR c);
NTSTATUS NTAPI RtlLargeIntegerToChar(PLARGE_INTEGER value, ULONG base, LONG length, PSZ string);
NTSTATUS NTAPI RtlIntegerToUnicode(ULONG value, ULONG base, LONG length, PWSTR string);

/* the string buffer checks of every conversion of windows: allocated from paged pool, or big enough and present. */
NTSTATUS RtlpStringsBuffer(BOOLEAN allocate, ULONG bytes, PVOID *buffer, PUSHORT maximum);

#endif
