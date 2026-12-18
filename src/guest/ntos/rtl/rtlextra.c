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

NTSTATUS NTAPI LdrFindResource_U(PVOID image, const ULONG_PTR *path,
                                 ULONG level,
                                 const IMAGE_RESOURCE_DATA_ENTRY **entry);
NTSTATUS NTAPI LdrAccessResource(PVOID image,
                                 const IMAGE_RESOURCE_DATA_ENTRY *entry,
                                 PVOID *resource, PULONG size);
NTSTATUS NTAPI RtlConvertSidToUnicodeString(PUNICODE_STRING string, PVOID sid,
                                            BOOLEAN allocate);
NTSTATUS NTAPI RtlStringFromGUIDEx(const GUID *guid, PUNICODE_STRING string,
                                   BOOLEAN allocate);
NTSTATUS NTAPI NtQueryInformationToken(HANDLE handle, ULONG klass, PVOID info,
                                       ULONG length, PULONG returned);
NTSTATUS NTAPI ZwUpdateWnfStateData(const ULONG64 *name, const VOID *buffer,
                                    ULONG length, const GUID *type_id,
                                    const VOID *explicit_scope,
                                    ULONG matching_stamp, ULONG check_stamp);

#define RTL_ATOM_MAX_ATOMS 0x4000
#define RTL_ATOM_MAX_NAME 255
#define RTL_ATOM_BUCKETS 1024
#define RTL_ATOM_PINNED 0x01

typedef struct _RTL_ATOM_ENTRY {
  USHORT Count;
  USHORT Flags;
  USHORT Length;
  USHORT Next;
  WCHAR Name[RTL_ATOM_MAX_NAME];
} RTL_ATOM_ENTRY;

typedef struct _RTL_ATOM_TABLE {
  RTL_ATOM_ENTRY *Atoms[RTL_ATOM_MAX_ATOMS];
  USHORT Buckets[RTL_ATOM_BUCKETS];
  ULONG Used;
  ULONG Free;
} RTL_ATOM_TABLE;

NTSTATUS NTAPI RtlEmptyAtomTable(PVOID atom_table_handle, BOOLEAN delete_pinned)
{
  if (!atom_table_handle) {
    return STATUS_INVALID_PARAMETER_;
  }

  RTL_ATOM_TABLE *t = (RTL_ATOM_TABLE *)atom_table_handle;
  if (delete_pinned) {
    for (ULONG i = 0; i < RTL_ATOM_MAX_ATOMS; i++) {
      if (t->Atoms[i]) {
        ExFreePool(t->Atoms[i]);
        t->Atoms[i] = nullptr;
      }
    }
    memset(t->Buckets, 0, sizeof(t->Buckets));
    t->Used = 0;
    t->Free = 0;
    return STATUS_SUCCESS;
  }

  for (ULONG b = 0; b < RTL_ATOM_BUCKETS; b++) {
    USHORT *link = &t->Buckets[b];
    while (*link) {
      ULONG idx = (ULONG)(*link - 1u);
      if (idx >= RTL_ATOM_MAX_ATOMS || !t->Atoms[idx]) {
        *link = 0;
        break;
      }

      RTL_ATOM_ENTRY *e = t->Atoms[idx];
      if ((e->Flags & RTL_ATOM_PINNED) && e->Count) {
        link = &e->Next;
      }
      else {
        *link = e->Next;
        ExFreePool(e);
        t->Atoms[idx] = nullptr;
        if (t->Used) {
          t->Used--;
        }
        if (idx < t->Free) {
          t->Free = idx;
        }
      }
    }
  }

  return STATUS_SUCCESS;
}

typedef struct _RTL_CULTURE_ENTRY {
  ULONG Lcid;
  const WCHAR *Name;
} RTL_CULTURE_ENTRY;

static const RTL_CULTURE_ENTRY g_cultures[] = {
    {0x007Fu, L""},
    {0x0409u, L"en-US"},
    {0x0809u, L"en-GB"},
    {0x0C09u, L"en-AU"},
    {0x1009u, L"en-CA"},
    {0x1409u, L"en-NZ"},
    {0x1809u, L"en-IE"},
    {0x1C09u, L"en-ZA"},
    {0x4009u, L"en-IN"},
    {0x0009u, L"en"},
    {0x040Cu, L"fr-FR"},
    {0x080Cu, L"fr-BE"},
    {0x0C0Cu, L"fr-CA"},
    {0x100Cu, L"fr-CH"},
    {0x000Cu, L"fr"},
    {0x0407u, L"de-DE"},
    {0x0807u, L"de-CH"},
    {0x0C07u, L"de-AT"},
    {0x0007u, L"de"},
    {0x0C0Au, L"es-ES"},
    {0x080Au, L"es-MX"},
    {0x2C0Au, L"es-AR"},
    {0x240Au, L"es-CO"},
    {0x000Au, L"es"},
    {0x0410u, L"it-IT"},
    {0x0810u, L"it-CH"},
    {0x0010u, L"it"},
    {0x0416u, L"pt-BR"},
    {0x0816u, L"pt-PT"},
    {0x0016u, L"pt"},
    {0x0411u, L"ja-JP"},
    {0x0011u, L"ja"},
    {0x0412u, L"ko-KR"},
    {0x0012u, L"ko"},
    {0x0804u, L"zh-CN"},
    {0x0404u, L"zh-TW"},
    {0x0C04u, L"zh-HK"},
    {0x1004u, L"zh-SG"},
    {0x0004u, L"zh-Hans"},
    {0x7C04u, L"zh-Hant"},
    {0x0419u, L"ru-RU"},
    {0x0019u, L"ru"},
    {0x0413u, L"nl-NL"},
    {0x0813u, L"nl-BE"},
    {0x0013u, L"nl"},
    {0x0415u, L"pl-PL"},
    {0x0015u, L"pl"},
    {0x041Du, L"sv-SE"},
    {0x001Du, L"sv"},
    {0x0414u, L"nb-NO"},
    {0x0814u, L"nn-NO"},
    {0x0406u, L"da-DK"},
    {0x040Bu, L"fi-FI"},
    {0x0405u, L"cs-CZ"},
    {0x040Eu, L"hu-HU"},
    {0x041Fu, L"tr-TR"},
    {0x0408u, L"el-GR"},
    {0x040Du, L"he-IL"},
    {0x0401u, L"ar-SA"},
    {0x0C01u, L"ar-EG"},
    {0x0001u, L"ar"},
    {0x041Eu, L"th-TH"},
    {0x042Au, L"vi-VN"},
    {0x0422u, L"uk-UA"},
    {0x0418u, L"ro-RO"},
    {0x0402u, L"bg-BG"},
    {0x041Au, L"hr-HR"},
    {0x041Bu, L"sk-SK"},
    {0x0424u, L"sl-SI"},
    {0x241Au, L"sr-Latn-RS"},
    {0x281Au, L"sr-Cyrl-RS"},
    {0x0421u, L"id-ID"},
    {0x043Eu, L"ms-MY"},
    {0x0439u, L"hi-IN"},
    {0x0403u, L"ca-ES"},
    {0x042Du, L"eu-ES"},
    {0x0456u, L"gl-ES"},
    {0x0425u, L"et-EE"},
    {0x0426u, L"lv-LV"},
    {0x0427u, L"lt-LT"},
    {0x0429u, L"fa-IR"},
    {0x0420u, L"ur-PK"},
    {0x0445u, L"bn-IN"},
    {0x0449u, L"ta-IN"},
    {0x044Au, L"te-IN"},
    {0x044Eu, L"mr-IN"},
    {0x0447u, L"gu-IN"},
    {0x044Bu, L"kn-IN"},
    {0x044Cu, L"ml-IN"},
    {0x0446u, L"pa-IN"},
    {0x0436u, L"af-ZA"},
    {0x040Fu, L"is-IS"},
    {0x041Cu, L"sq-AL"},
    {0x042Fu, L"mk-MK"},
    {0x0423u, L"be-BY"},
    {0x043Fu, L"kk-KZ"},
    {0x042Cu, L"az-Latn-AZ"},
    {0x0443u, L"uz-Latn-UZ"},
    {0x0437u, L"ka-GE"},
    {0x042Bu, L"hy-AM"},
    {0x0441u, L"sw-KE"},
    {0x0464u, L"fil-PH"},
    {0x0452u, L"cy-GB"},
    {0x083Cu, L"ga-IE"},
    {0x043Au, L"mt-MT"},
};

static BOOLEAN culture_eq(PCUNICODE_STRING name, const WCHAR *ref)
{
  SIZE_T n = name->Length / sizeof(WCHAR);
  SIZE_T i = 0;

  for (; i < n && ref[i]; i++) {
    WCHAR a = name->Buffer[i];
    WCHAR b = ref[i];
    if (a == L'_') {
      a = L'-';
    }
    if (a >= L'a' && a <= L'z') {
      a -= 32;
    }
    if (b >= L'a' && b <= L'z') {
      b -= 32;
    }
    if (a != b) {
      return FALSE;
    }
  }
  return i == n && !ref[i];
}

BOOLEAN NTAPI RtlCultureNameToLCID(PCUNICODE_STRING culture_name, PULONG lcid)
{
  if (!culture_name || !lcid || !culture_name->Buffer) {
    return FALSE;
  }

  for (ULONG i = 0; i < RTL_NUMBER_OF(g_cultures); i++) {
    if (culture_eq(culture_name, g_cultures[i].Name)) {
      *lcid = g_cultures[i].Lcid;
      return TRUE;
    }
  }

  return FALSE;
}

BOOLEAN NTAPI RtlLCIDToCultureName(ULONG lcid, PUNICODE_STRING culture_name)
{
  if (!lcid || lcid == 0x1000u || !culture_name || !culture_name->Buffer) {
    return FALSE;
  }

  if (lcid == 0x0400u || lcid == 0x0800u || lcid == 0x0C00u) {
    lcid = 0x0409u;
  }

  ULONG base_lcid = lcid & 0xFFFFu;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_cultures); i++) {
    if (g_cultures[i].Lcid == base_lcid) {
      UNICODE_STRING found;
      RtlInitUnicodeString(&found, g_cultures[i].Name);
      if (found.Length + sizeof(WCHAR) > culture_name->MaximumLength) {
        return FALSE;
      }
      RtlCopyUnicodeString(culture_name, &found);
      return TRUE;
    }
  }

  return FALSE;
}

typedef struct _LATIN1_DECOMP {
  USHORT Pre;
  USHORT Base;
  USHORT Mark;
} LATIN1_DECOMP;

static const LATIN1_DECOMP g_latin1_decomp[] = {
    {0x00C0, 'A', 0x0300}, {0x00C1, 'A', 0x0301}, {0x00C2, 'A', 0x0302},
    {0x00C3, 'A', 0x0303}, {0x00C4, 'A', 0x0308}, {0x00C5, 'A', 0x030A},
    {0x00C7, 'C', 0x0327}, {0x00C8, 'E', 0x0300}, {0x00C9, 'E', 0x0301},
    {0x00CA, 'E', 0x0302}, {0x00CB, 'E', 0x0308}, {0x00CC, 'I', 0x0300},
    {0x00CD, 'I', 0x0301}, {0x00CE, 'I', 0x0302}, {0x00CF, 'I', 0x0308},
    {0x00D1, 'N', 0x0303}, {0x00D2, 'O', 0x0300}, {0x00D3, 'O', 0x0301},
    {0x00D4, 'O', 0x0302}, {0x00D5, 'O', 0x0303}, {0x00D6, 'O', 0x0308},
    {0x00D9, 'U', 0x0300}, {0x00DA, 'U', 0x0301}, {0x00DB, 'U', 0x0302},
    {0x00DC, 'U', 0x0308}, {0x00DD, 'Y', 0x0301}, {0x00E0, 'a', 0x0300},
    {0x00E1, 'a', 0x0301}, {0x00E2, 'a', 0x0302}, {0x00E3, 'a', 0x0303},
    {0x00E4, 'a', 0x0308}, {0x00E5, 'a', 0x030A}, {0x00E7, 'c', 0x0327},
    {0x00E8, 'e', 0x0300}, {0x00E9, 'e', 0x0301}, {0x00EA, 'e', 0x0302},
    {0x00EB, 'e', 0x0308}, {0x00EC, 'i', 0x0300}, {0x00ED, 'i', 0x0301},
    {0x00EE, 'i', 0x0302}, {0x00EF, 'i', 0x0308}, {0x00F1, 'n', 0x0303},
    {0x00F2, 'o', 0x0300}, {0x00F3, 'o', 0x0301}, {0x00F4, 'o', 0x0302},
    {0x00F5, 'o', 0x0303}, {0x00F6, 'o', 0x0308}, {0x00F9, 'u', 0x0300},
    {0x00FA, 'u', 0x0301}, {0x00FB, 'u', 0x0302}, {0x00FC, 'u', 0x0308},
    {0x00FD, 'y', 0x0301}, {0x00FF, 'y', 0x0308},
};

static UCHAR norm_ccc(ULONG cp)
{
  if (cp < 0x0300u || cp > 0x036Fu) {
    return 0;
  }
  if (cp == 0x0327u || cp == 0x0328u) {
    return 202;
  }
  if (cp >= 0x0316u && cp <= 0x0333u) {
    return 220;
  }
  if (cp >= 0x0334u && cp <= 0x0338u) {
    return 1;
  }
  return 230;
}

static ULONG norm_decompose(ULONG cp, BOOLEAN compat, ULONG out[4])
{
  if (cp >= 0xAC00u && cp <= 0xD7A3u) {
    ULONG s_idx = cp - 0xAC00u;
    ULONG l = 0x1100u + s_idx / 588u;
    ULONG v = 0x1161u + (s_idx % 588u) / 28u;
    ULONG t = s_idx % 28u;
    out[0] = l;
    out[1] = v;
    if (t) {
      out[2] = 0x11A7u + t;
      return 3;
    }
    return 2;
  }

  if (cp >= 0x00C0u && cp <= 0x00FFu) {
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_latin1_decomp); i++) {
      if (g_latin1_decomp[i].Pre == cp) {
        out[0] = g_latin1_decomp[i].Base;
        out[1] = g_latin1_decomp[i].Mark;
        return 2;
      }
    }
  }

  if (compat) {
    if (cp == 0x00A0u) {
      out[0] = ' ';
      return 1;
    }
    if (cp >= 0xFF01u && cp <= 0xFF5Eu) {
      out[0] = cp - 0xFEE0u;
      return 1;
    }
    if (cp == 0x3000u) {
      out[0] = ' ';
      return 1;
    }
    if (cp == 0xFB01u) {
      out[0] = 'f';
      out[1] = 'i';
      return 2;
    }
    if (cp == 0xFB02u) {
      out[0] = 'f';
      out[1] = 'l';
      return 2;
    }
  }

  out[0] = cp;
  return 1;
}

static ULONG norm_compose(ULONG a, ULONG b)
{
  if (a >= 0x1100u && a <= 0x1112u && b >= 0x1161u && b <= 0x1175u) {
    return 0xAC00u + ((a - 0x1100u) * 21u + (b - 0x1161u)) * 28u;
  }

  if (a >= 0xAC00u && a <= 0xD7A3u && ((a - 0xAC00u) % 28u) == 0 &&
      b >= 0x11A8u && b <= 0x11C2u) {
    return a + (b - 0x11A7u);
  }

  if (a < 0x80u && b >= 0x0300u && b <= 0x0330u) {
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_latin1_decomp); i++) {
      if (g_latin1_decomp[i].Base == a && g_latin1_decomp[i].Mark == b) {
        return g_latin1_decomp[i].Pre;
      }
    }
  }

  return 0;
}

static NTSTATUS rtl_normalize_impl(ULONG form, PCWSTR src, LONG src_len,
                                   PWSTR dst, PLONG dst_len)
{
  if ((form != 1u && form != 2u && form != 5u && form != 6u) || !src ||
      src_len < -1 || !dst_len || *dst_len < 0 || (*dst_len > 0 && !dst)) {
    return STATUS_INVALID_PARAMETER_;
  }

  LONG len = src_len < 0 ? (LONG)wcslen(src) + 1 : src_len;
  if (!len) {
    *dst_len = 0;
    return STATUS_SUCCESS;
  }

  BOOLEAN ascii_only = TRUE;
  for (LONG i = 0; i < len; i++) {
    WCHAR c = src[i];
    if (c >= 0x80u) {
      ascii_only = FALSE;
    }
    if (c >= 0xD800u && c <= 0xDBFFu) {
      if (i + 1 >= len || src[i + 1] < 0xDC00u || src[i + 1] > 0xDFFFu) {
        return (NTSTATUS)0xC0000162L;
      }
      i++;
    }
    else if (c >= 0xDC00u && c <= 0xDFFFu) {
      return (NTSTATUS)0xC0000162L;
    }
  }

  if (ascii_only) {
    LONG cap = *dst_len;
    *dst_len = len;
    if (!dst || !cap) {
      return STATUS_SUCCESS;
    }
    if (cap < len) {
      return STATUS_BUFFER_TOO_SMALL;
    }
    memcpy(dst, src, (SIZE_T)len * sizeof(WCHAR));
    return STATUS_SUCCESS;
  }

  BOOLEAN compat = (form == 5u || form == 6u);
  BOOLEAN composed = (form == 1u || form == 5u);
  ULONG stack_cps[256];
  SIZE_T max_cps = (SIZE_T)len * 3 + 4;
  ULONG *cps = max_cps <= RTL_NUMBER_OF(stack_cps)
                   ? stack_cps
                   : ExAllocatePool2(POOL_FLAG_PAGED, max_cps * sizeof(ULONG),
                                     KI_TAG('N', 'o', 'r', 'm'));
  if (!cps) {
    return STATUS_NO_MEMORY;
  }

  SIZE_T count = 0;
  for (LONG i = 0; i < len; i++) {
    ULONG cp = src[i];
    if (cp >= 0xD800u && cp <= 0xDBFFu) {
      cp = 0x10000u + ((cp - 0xD800u) << 10) + (src[i + 1] - 0xDC00u);
      i++;
    }
    ULONG parts[4];
    ULONG n = norm_decompose(cp, compat, parts);
    for (ULONG k = 0; k < n; k++) {
      cps[count++] = parts[k];
    }
  }

  for (SIZE_T i = 0; i < count;) {
    if (!norm_ccc(cps[i])) {
      i++;
      continue;
    }
    SIZE_T j = i;
    while (j < count && norm_ccc(cps[j])) {
      j++;
    }
    for (SIZE_T a = i + 1; a < j; a++) {
      ULONG c = cps[a];
      UCHAR cc = norm_ccc(c);
      SIZE_T b = a;
      while (b > i && norm_ccc(cps[b - 1]) > cc) {
        cps[b] = cps[b - 1];
        b--;
      }
      cps[b] = c;
    }
    i = j;
  }

  if (composed && count) {
    SIZE_T out_n = 0;
    SIZE_T starter = (SIZE_T)-1;
    UCHAR last_cc = 0;

    for (SIZE_T i = 0; i < count; i++) {
      ULONG c = cps[i];
      UCHAR cc = norm_ccc(c);
      if (starter != (SIZE_T)-1 && (out_n - 1 == starter || last_cc < cc)) {
        ULONG paired = norm_compose(cps[starter], c);
        if (paired) {
          cps[starter] = paired;
          continue;
        }
      }
      if (!cc) {
        starter = out_n;
        last_cc = 0;
      }
      else {
        last_cc = cc;
      }
      cps[out_n++] = c;
    }
    count = out_n;
  }

  LONG need = 0;
  for (SIZE_T i = 0; i < count; i++) {
    need += cps[i] >= 0x10000u ? 2 : 1;
  }

  LONG cap = *dst_len;
  *dst_len = need;
  NTSTATUS st = STATUS_SUCCESS;

  if (dst && cap) {
    if (cap < need) {
      st = STATUS_BUFFER_TOO_SMALL;
    }
    else {
      LONG pos = 0;
      for (SIZE_T i = 0; i < count; i++) {
        ULONG c = cps[i];
        if (c >= 0x10000u) {
          c -= 0x10000u;
          dst[pos++] = (WCHAR)(0xD800u + (c >> 10));
          dst[pos++] = (WCHAR)(0xDC00u + (c & 0x3FFu));
        }
        else {
          dst[pos++] = (WCHAR)c;
        }
      }
    }
  }

  if (cps != stack_cps) {
    ExFreePool(cps);
  }
  return st;
}

NTSTATUS NTAPI RtlNormalizeString(ULONG norm_form, PCWSTR source,
                                  LONG source_length, PWSTR dst,
                                  PLONG dst_length)
{
  return rtl_normalize_impl(norm_form, source, source_length, dst, dst_length);
}

NTSTATUS NTAPI RtlIsNormalizedString(ULONG norm_form, PCWSTR source,
                                     LONG length, PBOOLEAN is_normalized)
{
  if (!source || !is_normalized || length < -1) {
    return STATUS_INVALID_PARAMETER_;
  }

  LONG len = length < 0 ? (LONG)wcslen(source) : length;
  if (!len) {
    *is_normalized = TRUE;
    return STATUS_SUCCESS;
  }

  LONG need = 0;
  NTSTATUS st = rtl_normalize_impl(norm_form, source, len, nullptr, &need);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  if (need != len) {
    *is_normalized = FALSE;
    return STATUS_SUCCESS;
  }

  WCHAR stack_buf[256];
  PWSTR buf = need <= (LONG)RTL_NUMBER_OF(stack_buf)
                  ? stack_buf
                  : ExAllocatePool2(POOL_FLAG_PAGED,
                                    (SIZE_T)need * sizeof(WCHAR),
                                    KI_TAG('N', 'o', 'r', 'm'));
  if (!buf) {
    return STATUS_NO_MEMORY;
  }

  LONG out_len = need;
  st = rtl_normalize_impl(norm_form, source, len, buf, &out_len);
  if (NT_SUCCESS(st)) {
    *is_normalized = (out_len == len &&
                      memcmp(buf, source, (SIZE_T)len * sizeof(WCHAR)) == 0);
  }

  if (buf != stack_buf) {
    ExFreePool(buf);
  }
  return st;
}

NTSTATUS NTAPI RtlLoadString(PVOID dll_handle, USHORT id, PCWSTR language,
                             ULONG flags, PCWSTR *string, PUSHORT length,
                             PWSTR fallback_lang, PULONG fallback_lang_len)
{
  (void)fallback_lang;
  (void)fallback_lang_len;
  if (!dll_handle || !string || (flags & ~1u)) {
    return STATUS_INVALID_PARAMETER_;
  }

  ULONG lang_id = 0;
  if (language && *language) {
    UNICODE_STRING lang_str;
    RtlInitUnicodeString(&lang_str, language);
    RtlCultureNameToLCID(&lang_str, &lang_id);
  }

  ULONG_PTR path[3] = {6 /* RT_STRING */, (ULONG_PTR)((id >> 4) + 1u),
                       (ULONG_PTR)(lang_id & 0xFFFFu)};
  const IMAGE_RESOURCE_DATA_ENTRY *entry = nullptr;
  NTSTATUS st = LdrFindResource_U(dll_handle, path, 3, &entry);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  PVOID raw = nullptr;
  ULONG res_size = 0;
  st = LdrAccessResource(dll_handle, entry, &raw, &res_size);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  const USHORT *p = (const USHORT *)raw;
  const USHORT *end = (const USHORT *)((const UCHAR *)raw + res_size);
  ULONG index = id & 0xFu;

  for (ULONG i = 0; i < index; i++) {
    if (p >= end) {
      return STATUS_RESOURCE_DATA_NOT_FOUND_;
    }
    USHORT chars = *p++;
    if ((ULONG_PTR)(end - p) < chars) {
      return STATUS_RESOURCE_DATA_NOT_FOUND_;
    }
    p += chars;
  }

  if (p >= end) {
    return STATUS_RESOURCE_DATA_NOT_FOUND_;
  }

  USHORT chars = *p++;
  if ((ULONG_PTR)(end - p) < chars) {
    return STATUS_RESOURCE_DATA_NOT_FOUND_;
  }

  *string = (PCWSTR)p;
  if (length) {
    *length = chars;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlOpenImageFileOptionsKey(PCUNICODE_STRING image_path,
                                          BOOLEAN wow64, PHANDLE key_handle)
{
  if (!image_path || !image_path->Buffer || !image_path->Length ||
      !key_handle) {
    return STATUS_INVALID_PARAMETER_;
  }

  *key_handle = nullptr;
  ULONG chars = image_path->Length / sizeof(WCHAR);
  const WCHAR *base = image_path->Buffer;
  ULONG start = chars;

  while (start > 0 && base[start - 1] != L'\\') {
    start--;
  }

  ULONG name_chars = chars - start;
  if (!name_chars) {
    return STATUS_INVALID_PARAMETER_;
  }

  static const WCHAR prefix_native[] =
      L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\"
      L"CurrentVersion\\Image File Execution Options\\";
  static const WCHAR prefix_wow64[] =
      L"\\Registry\\Machine\\Software\\Wow6432Node\\Microsoft\\Windows NT\\"
      L"CurrentVersion\\Image File Execution Options\\";
  const WCHAR *prefix = wow64 ? prefix_wow64 : prefix_native;
  SIZE_T prefix_chars = wcslen(prefix);
  SIZE_T total_chars = prefix_chars + name_chars;

  if (total_chars * sizeof(WCHAR) > 0xFFFCu) {
    return STATUS_NAME_TOO_LONG;
  }

  WCHAR stack_path[260];
  PWSTR buf = total_chars + 1 <= RTL_NUMBER_OF(stack_path)
                  ? stack_path
                  : ExAllocatePool2(POOL_FLAG_PAGED,
                                    (total_chars + 1) * sizeof(WCHAR),
                                    KI_TAG('I', 'F', 'E', 'O'));
  if (!buf) {
    return STATUS_NO_MEMORY;
  }

  memcpy(buf, prefix, prefix_chars * sizeof(WCHAR));
  memcpy(buf + prefix_chars, base + start, name_chars * sizeof(WCHAR));
  buf[total_chars] = 0;

  UNICODE_STRING full_path = {
      (USHORT)(total_chars * sizeof(WCHAR)),
      (USHORT)((total_chars + 1) * sizeof(WCHAR)),
      buf,
  };
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &full_path,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  NTSTATUS st = ZwOpenKey(key_handle, 0x00020019u /* KEY_READ */, &oa);

  if (buf != stack_path) {
    ExFreePool(buf);
  }
  return st;
}

static NTSTATUS build_named_obj_path(HANDLE token, PVOID sid, BOOLEAN relative,
                                     BOOLEAN require_appcontainer,
                                     PUNICODE_STRING out_path)
{
  if (!out_path) {
    return STATUS_INVALID_PARAMETER_;
  }

  HANDLE tok = token ? token : (HANDLE)(LONG_PTR)-6;
  ULONG session_id = 0;
  ULONG ret = 0;
  NTSTATUS st = NtQueryInformationToken(tok, 12 /* TokenSessionId */,
                                        &session_id, sizeof(session_id), &ret);
  if (!NT_SUCCESS(st)) {
    session_id = PsGetCurrentProcessSessionId();
  }

  UCHAR ac_buf[128];
  PVOID ac_sid = sid;
  BOOLEAN is_ac = sid != nullptr;

  if (!ac_sid) {
    ULONG ac_flag = 0;
    if (NT_SUCCESS(NtQueryInformationToken(tok, 29 /* TokenIsAppContainer */,
                                           &ac_flag, sizeof(ac_flag), &ret)) &&
        ac_flag) {
      if (NT_SUCCESS(NtQueryInformationToken(tok, 31 /* TokenAppContainerSid */,
                                             ac_buf, sizeof(ac_buf), &ret))) {
        ac_sid = *(PVOID *)ac_buf;
        is_ac = ac_sid != nullptr;
      }
    }
  }

  WCHAR tmp[256];
  int len = 0;

  if (is_ac) {
    UNICODE_STRING sid_str = {};
    st = RtlConvertSidToUnicodeString(&sid_str, ac_sid, TRUE);
    if (!NT_SUCCESS(st)) {
      return st;
    }

    if (relative) {
      len = _snwprintf(tmp, RTL_NUMBER_OF(tmp),
                       L"AppContainerNamedObjects\\%.*ls",
                       (int)(sid_str.Length / sizeof(WCHAR)), sid_str.Buffer);
    }
    else {
      len = _snwprintf(tmp, RTL_NUMBER_OF(tmp),
                       L"\\Sessions\\%lu\\AppContainerNamedObjects\\%.*ls",
                       session_id, (int)(sid_str.Length / sizeof(WCHAR)),
                       sid_str.Buffer);
    }
    RtlFreeUnicodeString(&sid_str);
  }
  else {
    if (require_appcontainer) {
      return STATUS_INVALID_PARAMETER_;
    }
    if (session_id == 0) {
      len = _snwprintf(tmp, RTL_NUMBER_OF(tmp), L"\\BaseNamedObjects");
    }
    else {
      len = _snwprintf(tmp, RTL_NUMBER_OF(tmp),
                       L"\\Sessions\\%lu\\BaseNamedObjects", session_id);
    }
  }

  if (len <= 0 || (ULONG)len >= RTL_NUMBER_OF(tmp)) {
    return STATUS_BUFFER_OVERFLOW_;
  }

  USHORT bytes = (USHORT)((ULONG)len * sizeof(WCHAR));
  PWSTR copy =
      ExAllocatePool2(POOL_FLAG_PAGED, bytes + sizeof(WCHAR),
                      KI_TAG('A', 'C', 'N', 'O'));
  if (!copy) {
    return STATUS_NO_MEMORY;
  }

  memcpy(copy, tmp, bytes);
  copy[len] = 0;
  out_path->Length = bytes;
  out_path->MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
  out_path->Buffer = copy;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlGetAppContainerNamedObjectPath(HANDLE token,
                                                 PVOID app_container_sid,
                                                 BOOLEAN relative_path,
                                                 PUNICODE_STRING object_path)
{
  return build_named_obj_path(token, app_container_sid, relative_path, TRUE,
                              object_path);
}

NTSTATUS NTAPI RtlGetTokenNamedObjectPath(HANDLE token, PVOID sid,
                                          PUNICODE_STRING object_path)
{
  return build_named_obj_path(token, sid, FALSE, FALSE, object_path);
}

static NTSTATUS construct_cross_vm_path(PUNICODE_STRING out_path,
                                        const GUID *obj_guid,
                                        const GUID *vm_guid)
{
  if (!out_path || !obj_guid) {
    return STATUS_INVALID_PARAMETER_;
  }

  UNICODE_STRING obj_str = {};
  UNICODE_STRING vm_str = {};
  NTSTATUS st = RtlStringFromGUIDEx(obj_guid, &obj_str, TRUE);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  if (vm_guid) {
    st = RtlStringFromGUIDEx(vm_guid, &vm_str, TRUE);
    if (!NT_SUCCESS(st)) {
      RtlFreeUnicodeString(&obj_str);
      return st;
    }
  }

  static const WCHAR root[] = L"\\SharedVmObjects";
  ULONG root_bytes = (ULONG)(sizeof(root) - sizeof(WCHAR));
  ULONG total_bytes =
      root_bytes + sizeof(WCHAR) + obj_str.Length +
      (vm_guid ? sizeof(WCHAR) + vm_str.Length : 0);

  PWSTR buf = ExAllocatePool2(POOL_FLAG_PAGED, total_bytes + sizeof(WCHAR),
                              KI_TAG('S', 't', 'r', 'g'));
  if (!buf) {
    RtlFreeUnicodeString(&obj_str);
    if (vm_guid) {
      RtlFreeUnicodeString(&vm_str);
    }
    return STATUS_NO_MEMORY;
  }

  UNICODE_STRING built = {0, (USHORT)(total_bytes + sizeof(WCHAR)), buf};
  RtlAppendUnicodeToString(&built, root);
  RtlAppendUnicodeToString(&built, L"\\");
  if (vm_guid) {
    RtlAppendUnicodeStringToString(&built, &vm_str);
    RtlAppendUnicodeToString(&built, L"\\");
  }
  RtlAppendUnicodeStringToString(&built, &obj_str);

  RtlFreeUnicodeString(&obj_str);
  if (vm_guid) {
    RtlFreeUnicodeString(&vm_str);
  }

  *out_path = built;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlConstructCrossVmEventPath(PUNICODE_STRING out_path,
                                            const GUID *event_guid,
                                            const GUID *vm_guid)
{
  return construct_cross_vm_path(out_path, event_guid, vm_guid);
}

NTSTATUS NTAPI RtlConstructCrossVmMutexPath(PUNICODE_STRING out_path,
                                            const GUID *mutex_guid,
                                            const GUID *vm_guid)
{
  return construct_cross_vm_path(out_path, mutex_guid, vm_guid);
}

NTSTATUS NTAPI RtlCreateUserThread(HANDLE process, PVOID sd, BOOLEAN suspended,
                                   ULONG zero_bits, SIZE_T max_stack,
                                   SIZE_T commit_stack, PVOID start,
                                   PVOID param, PHANDLE thread,
                                   PCLIENT_ID client_id)
{
  if (!start || !thread) {
    return STATUS_INVALID_PARAMETER_;
  }

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, sd);

  struct {
    SIZE_T TotalLength;
    struct {
      ULONG_PTR Attribute;
      SIZE_T Size;
      ULONG_PTR Value;
      PSIZE_T ReturnLength;
    } Entries[1];
  } attrs = {};
  PVOID attr_ptr = nullptr;

  if (client_id) {
    attrs.TotalLength = sizeof(attrs);
    attrs.Entries[0].Attribute = 0x00010003u /* PS_ATTRIBUTE_CLIENT_ID */;
    attrs.Entries[0].Size = sizeof(CLIENT_ID);
    attrs.Entries[0].Value = (ULONG_PTR)client_id;
    attrs.Entries[0].ReturnLength = nullptr;
    attr_ptr = &attrs;
  }

  HANDLE target = process ? process : (HANDLE)(LONG_PTR)-1;
  return NtCreateThreadEx(thread, 0x001FFFFFu, &oa, target, start, param,
                          suspended ? 1u : 0u, zero_bits, commit_stack,
                          max_stack, attr_ptr);
}

typedef struct _RTL_CUSTOM_SYSTEM_EVENT_TRIGGER_CONFIG {
  ULONG Size;
  PCWSTR TriggerId;
} RTL_CUSTOM_SYSTEM_EVENT_TRIGGER_CONFIG;

NTSTATUS NTAPI RtlRaiseCustomSystemEventTrigger(PVOID trigger_config)
{
  if (!trigger_config) {
    return STATUS_INVALID_PARAMETER_;
  }

  const RTL_CUSTOM_SYSTEM_EVENT_TRIGGER_CONFIG *cfg =
      (const RTL_CUSTOM_SYSTEM_EVENT_TRIGGER_CONFIG *)trigger_config;
  if (cfg->Size != sizeof(*cfg) || !cfg->TriggerId) {
    return STATUS_INVALID_PARAMETER_;
  }

  UNICODE_STRING id_str;
  RtlInitUnicodeString(&id_str, cfg->TriggerId);
  GUID guid = {};
  NTSTATUS st = RtlGUIDFromString(&id_str, &guid);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  static const ULONG64 wnf_custom_trigger = 0x0D83063EA3BC1075ULL;
  NTSTATUS wnf_st = ZwUpdateWnfStateData(&wnf_custom_trigger, &guid,
                                         sizeof(guid), nullptr, nullptr, 0, 0);
  return NT_SUCCESS(wnf_st) ? STATUS_SUCCESS : wnf_st;
}
