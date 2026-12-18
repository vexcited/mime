#include "misc.h"

/*
 * a memory range above 4 gb is a large memory descriptor whose length is kept shifted right by 8, 16 or 32 bits, the
 * least shift that fits; ports and small memory keep the length as it is.
 */
static ULONGLONG large_shift(USHORT flags)
{
    if (flags & CM_RESOURCE_MEMORY_LARGE_40)
        return 8;
    if (flags & CM_RESOURCE_MEMORY_LARGE_48)
        return 16;
    if (flags & CM_RESOURCE_MEMORY_LARGE_64)
        return 32;
    return 64;
}

static BOOLEAN is_small(UCHAR type)
{
    return type == CmResourceTypePort || type == CmResourceTypeMemory;
}

ULONGLONG NTAPI RtlCmDecodeMemIoResource(PCM_PARTIAL_RESOURCE_DESCRIPTOR descriptor, PULONGLONG start)
{
    ULONGLONG length = 0;
    if (is_small(descriptor->Type)) {
        length = descriptor->u.Generic.Length;
    } else {
        ULONGLONG shift = large_shift(descriptor->Flags);
        if (shift < 64)
            length = (ULONGLONG)descriptor->u.Generic.Length << shift;
    }
    if (start)
        *start = (ULONGLONG)descriptor->u.Generic.Start.QuadPart;
    return length;
}

/* the shift a large length needs, 0 when it is not a multiple of the unit of that shift. */
static ULONG encode_shift(ULONGLONG length, USHORT *flag)
{
    if (length <= 0xFFFFFFFF00ull) {
        *flag = CM_RESOURCE_MEMORY_LARGE_40;
        return length == (length >> 8) << 8 ? 8 : 0;
    }
    if (length <= 0xFFFFFFFF0000ull) {
        *flag = CM_RESOURCE_MEMORY_LARGE_48;
        return length == (length >> 16) << 16 ? 16 : 0;
    }
    if (length <= 0xFFFFFFFF00000000ull) {
        *flag = CM_RESOURCE_MEMORY_LARGE_64;
        return length == (length >> 32) << 32 ? 32 : 0;
    }
    return 0;
}

NTSTATUS NTAPI RtlCmEncodeMemIoResource(PCM_PARTIAL_RESOURCE_DESCRIPTOR descriptor, UCHAR type, ULONGLONG length,
                                        ULONGLONG start)
{
    if (type != CmResourceTypeMemory && type != CmResourceTypeMemoryLarge &&
        (type != CmResourceTypePort || length > 0xFFFFFFFFull))
        return STATUS_INVALID_PARAMETER;
    descriptor->u.Generic.Start.QuadPart = (LONGLONG)start;
    if (type == CmResourceTypePort) {
        descriptor->Type = CmResourceTypePort;
        descriptor->u.Generic.Length = (ULONG)length;
        return STATUS_SUCCESS;
    }
    descriptor->Flags &= ~CM_RESOURCE_MEMORY_LARGE;
    if (length <= 0xFFFFFFFFull) {
        descriptor->Type = CmResourceTypeMemory;
        descriptor->u.Generic.Length = (ULONG)length;
        return STATUS_SUCCESS;
    }
    USHORT flag;
    ULONG shift = encode_shift(length, &flag);
    if (!shift)
        return STATUS_UNSUCCESSFUL;
    descriptor->Type = CmResourceTypeMemoryLarge;
    descriptor->Flags |= flag;
    descriptor->u.Generic.Length = (ULONG)(length >> shift);
    return STATUS_SUCCESS;
}

ULONGLONG NTAPI RtlIoDecodeMemIoResource(PIO_RESOURCE_DESCRIPTOR descriptor, PULONGLONG alignment,
                                         PULONGLONG minimum, PULONGLONG maximum)
{
    ULONGLONG length = 0, align = 0;
    if (is_small(descriptor->Type)) {
        length = descriptor->u.Generic.Length;
        align = descriptor->u.Generic.Alignment;
    } else {
        ULONGLONG shift = large_shift(descriptor->Flags);
        if (shift < 64) {
            length = (ULONGLONG)descriptor->u.Generic.Length << shift;
            align = (ULONGLONG)descriptor->u.Generic.Alignment << shift;
        }
    }
    if (alignment)
        *alignment = align;
    if (minimum)
        *minimum = (ULONGLONG)descriptor->u.Generic.MinimumAddress.QuadPart;
    if (maximum)
        *maximum = (ULONGLONG)descriptor->u.Generic.MaximumAddress.QuadPart;
    return length;
}

/* the alignment is doubled until it is a multiple of the unit, as the length must already be. */
NTSTATUS NTAPI RtlIoEncodeMemIoResource(PIO_RESOURCE_DESCRIPTOR descriptor, UCHAR type, ULONGLONG length,
                                        ULONGLONG alignment, ULONGLONG minimum, ULONGLONG maximum)
{
    if (type != CmResourceTypeMemory && type != CmResourceTypeMemoryLarge &&
        (type != CmResourceTypePort || length > 0xFFFFFFFFull || alignment > 0xFFFFFFFFull))
        return STATUS_INVALID_PARAMETER;
    descriptor->u.Generic.MinimumAddress.QuadPart = (LONGLONG)minimum;
    descriptor->u.Generic.MaximumAddress.QuadPart = (LONGLONG)maximum;
    if (type == CmResourceTypePort) {
        descriptor->Type = CmResourceTypePort;
        descriptor->u.Generic.Length = (ULONG)length;
        descriptor->u.Generic.Alignment = (ULONG)alignment;
        return STATUS_SUCCESS;
    }
    descriptor->Flags &= ~CM_RESOURCE_MEMORY_LARGE;
    if (length <= 0xFFFFFFFFull && alignment <= 0xFFFFFFFFull) {
        descriptor->Type = CmResourceTypeMemory;
        descriptor->u.Generic.Length = (ULONG)length;
        descriptor->u.Generic.Alignment = (ULONG)alignment;
        return STATUS_SUCCESS;
    }
    USHORT flag;
    ULONG shift = encode_shift(length, &flag);
    if (!shift || alignment > 0xFFFFFFFFull << shift)
        return STATUS_UNSUCCESSFUL;
    while (alignment != (alignment >> shift) << shift) {
        ULONGLONG before = alignment;
        alignment *= 2;
        if (alignment < before)
            return STATUS_UNSUCCESSFUL;
    }
    descriptor->Type = CmResourceTypeMemoryLarge;
    descriptor->Flags |= flag;
    descriptor->u.Generic.Length = (ULONG)(length >> shift);
    descriptor->u.Generic.Alignment = (ULONG)(alignment >> shift);
    return STATUS_SUCCESS;
}

/* a binary search of the name table; a forwarder, whose address falls in the export directory, is not a routine. */
PVOID NTAPI RtlFindExportedRoutineByName(PVOID base, PCSTR name)
{
    ULONG size = 0;
    const IMAGE_EXPORT_DIRECTORY *exports = RtlImageDirectoryEntryToData(base, TRUE, IMAGE_DIRECTORY_ENTRY_EXPORT,
                                                                         &size);
    if (!exports)
        return nullptr;
    PUCHAR image = base;
    const ULONG *names = (const ULONG *)(image + exports->AddressOfNames);
    const USHORT *ordinals = (const USHORT *)(image + exports->AddressOfNameOrdinals);
    LONG low = 0, high = (LONG)exports->NumberOfNames - 1;
    while (low <= high) {
        LONG middle = (low + high) >> 1;
        const UCHAR *a = (const UCHAR *)name, *b = image + names[middle];
        while (*a && *a == *b)
            a++, b++;
        int order = *a == *b ? 0 : *a < *b ? -1 : 1;
        if (order < 0) {
            if (!middle)
                return nullptr;
            high = middle - 1;
        } else if (order > 0) {
            low = middle + 1;
        } else {
            USHORT ordinal = ordinals[middle];
            if (ordinal >= exports->NumberOfFunctions)
                return nullptr;
            PUCHAR address = image + ((const ULONG *)(image + exports->AddressOfFunctions))[ordinal];
            if (address > (const UCHAR *)exports && address < (const UCHAR *)exports + size)
                return nullptr;
#ifdef __x86_64__
            if (KiIsForeignCaller((ULONG_PTR)__builtin_return_address(0)) &&
                !KiIsForeignCode((ULONG_PTR)address)) {
                PKLDR_DATA_TABLE_ENTRY owner = MiLookupModule((ULONG_PTR)address);
                if (owner && MiIsSystemImageRecord(owner))
                    return address;
                return KiForeignImport(address, name);
            }
#endif
            return address;
        }
    }
    return nullptr;
}

#define RTL_IMAGE_NT_HEADER_EX_FLAG_NO_RANGE_CHECK 0x00000001u
#define MM_HIGHEST_USER_ADDRESS_VALUE 0x7FFFFFFEFFFFull

/*
 * the nt headers of an image, checked to lie in the size given unless flag 1 says not to; headers of an image in
 * user space must also end in user space.
 */
NTSTATUS NTAPI RtlImageNtHeaderEx(ULONG flags, PVOID base, ULONG64 size, PIMAGE_NT_HEADERS *out)
{
    if (!out)
        return STATUS_INVALID_PARAMETER;
    *out = nullptr;
    if ((flags & ~RTL_IMAGE_NT_HEADER_EX_FLAG_NO_RANGE_CHECK) || !base || base == (PVOID)~(ULONG_PTR)0)
        return STATUS_INVALID_PARAMETER;
    BOOLEAN check = !(flags & RTL_IMAGE_NT_HEADER_EX_FLAG_NO_RANGE_CHECK);
    if (check && size < sizeof(IMAGE_DOS_HEADER))
        return STATUS_INVALID_IMAGE_FORMAT;
    const IMAGE_DOS_HEADER *dos = base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return STATUS_INVALID_IMAGE_FORMAT;
    ULONG64 offset = (ULONG)dos->e_lfanew;
    if (check && (offset >= size || offset >= 0xFFFFFFE7u || offset + 24 >= size))
        return STATUS_INVALID_IMAGE_FORMAT;
    ULONG_PTR start = (ULONG_PTR)base, headers = start + offset;
    if (headers < start)
        return STATUS_INVALID_IMAGE_FORMAT;
    if (start <= MM_HIGHEST_USER_ADDRESS_VALUE && (headers + 263 < headers || headers + 263 > MM_HIGHEST_USER_ADDRESS_VALUE))
        return STATUS_INVALID_IMAGE_FORMAT;
    if (((const IMAGE_NT_HEADERS *)headers)->Signature != IMAGE_NT_SIGNATURE)
        return STATUS_INVALID_IMAGE_FORMAT;
    *out = (PIMAGE_NT_HEADERS)headers;
    return STATUS_SUCCESS;
}

#define STATUS_RES_DATA_NOT_FOUND ((NTSTATUS)0xC0000089L)
#define STATUS_RES_TYPE_NOT_FOUND ((NTSTATUS)0xC000008AL)
#define STATUS_RES_NAME_NOT_FOUND ((NTSTATUS)0xC000008BL)
#define STATUS_RES_LANG_NOT_FOUND ((NTSTATUS)0xC0000204L)

typedef struct _LDR_ENUM_RESOURCE_ENTRY {
  union {
    ULONG_PTR NameOrId;
    PVOID Name;
    struct {
      USHORT Id;
      USHORT NameIsPresent;
    };
  } Path[3];
  PVOID Data;
  ULONG Size;
  ULONG Reserved;
} LDR_ENUM_RESOURCE_ENTRY, *PLDR_ENUM_RESOURCE_ENTRY;

MIME_STATIC_ASSERT(sizeof(LDR_ENUM_RESOURCE_ENTRY) == 0x28,
                   "LDR_ENUM_RESOURCE_ENTRY");

static PVOID ldr_rva_to_ptr(PVOID image, ULONG rva)
{
  PVOID base = (PVOID)((ULONG_PTR)image & ~(ULONG_PTR)3);

  if (!((ULONG_PTR)image & 1)) {
    return (PUCHAR)base + rva;
  }

  PIMAGE_NT_HEADERS nt = RtlImageNtHeader(base);
  if (!nt) {
    return nullptr;
  }

  PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
  for (ULONG i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
    if (rva >= sec->VirtualAddress &&
        rva < sec->VirtualAddress + sec->SizeOfRawData) {
      return (PUCHAR)base + sec->PointerToRawData +
             (rva - sec->VirtualAddress);
    }
  }
  return nullptr;
}

static const IMAGE_RESOURCE_DIRECTORY_ENTRY *
ldr_find_entry(const UCHAR *root, const IMAGE_RESOURCE_DIRECTORY *dir,
               ULONG_PTR id)
{
  const IMAGE_RESOURCE_DIRECTORY_ENTRY *e =
      (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
  ULONG named = dir->NumberOfNamedEntries;
  ULONG count = named + dir->NumberOfIdEntries;

  if (id < 0x10000) {
    for (ULONG i = named; i < count; i++) {
      if (e[i].Name == id) {
        return &e[i];
      }
    }
    return nullptr;
  }

  PCWSTR name = (PCWSTR)id;
  SIZE_T length = wcslen(name);

  for (ULONG i = 0; i < named; i++) {
    const USHORT *s = (const USHORT *)(root + (e[i].Name & 0x7FFFFFFFu));
    if (s[0] != length) {
      continue;
    }

    SIZE_T k = 0;
    while (k < length &&
           RtlUpcaseUnicodeChar(s[1 + k]) == RtlUpcaseUnicodeChar(name[k])) {
      k++;
    }
    if (k == length) {
      return &e[i];
    }
  }
  return nullptr;
}

static NTSTATUS ldr_search_res(ULONG flags, PVOID dll_handle,
                               const ULONG_PTR *info, ULONG level, PVOID *out)
{
  if (!dll_handle || !out || level > 3 || (level && !info)) {
    return STATUS_INVALID_PARAMETER;
  }

  BOOLEAN datafile = ((ULONG_PTR)dll_handle & 1) != 0;
  PVOID base = (PVOID)((ULONG_PTR)dll_handle & ~(ULONG_PTR)3);
  ULONG dir_size = 0;
  const UCHAR *root = RtlImageDirectoryEntryToData(
      base, !datafile, IMAGE_DIRECTORY_ENTRY_RESOURCE, &dir_size);
  if (!root || !dir_size) {
    return STATUS_RES_DATA_NOT_FOUND;
  }

  BOOLEAN want_dir = (flags & 2) != 0;
  static const NTSTATUS missing[3] = {
      STATUS_RES_TYPE_NOT_FOUND,
      STATUS_RES_NAME_NOT_FOUND,
      STATUS_RES_LANG_NOT_FOUND,
  };

  const IMAGE_RESOURCE_DIRECTORY *dir = (const IMAGE_RESOURCE_DIRECTORY *)root;
  if (want_dir && level == 0) {
    *out = (PVOID)dir;
    return STATUS_SUCCESS;
  }

  ULONG depth = want_dir ? level : 3;
  const IMAGE_RESOURCE_DIRECTORY_ENTRY *e = nullptr;

  for (ULONG i = 0; i < depth; i++) {
    if (i < level) {
      e = ldr_find_entry(root, dir, info[i]);
      if (!e && i == 2 && !(flags & 1)) {
        e = ldr_find_entry(root, dir, 0);
        if (!e && dir->NumberOfNamedEntries + dir->NumberOfIdEntries) {
          e = (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
        }
      }
    }
    else {
      ULONG total = dir->NumberOfNamedEntries + dir->NumberOfIdEntries;
      e = total ? (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1) : nullptr;
    }

    if (!e) {
      return missing[i];
    }

    if (want_dir || i < 2) {
      if (!(e->OffsetToData & 0x80000000u)) {
        return want_dir ? STATUS_RES_DATA_NOT_FOUND : missing[i];
      }
      dir = (const IMAGE_RESOURCE_DIRECTORY *)(root +
                                               (e->OffsetToData & 0x7FFFFFFFu));
    }
  }

  if (want_dir) {
    *out = (PVOID)dir;
    return STATUS_SUCCESS;
  }

  if (e->OffsetToData & 0x80000000u) {
    return STATUS_RES_DATA_NOT_FOUND;
  }

  *out = (PVOID)(root + e->OffsetToData);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI LdrFindResourceDirectory_U(PVOID dll_handle,
                                          const ULONG_PTR *resource_info,
                                          ULONG level,
                                          IMAGE_RESOURCE_DIRECTORY **res_dir)
{
  return ldr_search_res(2, dll_handle, resource_info, level, (PVOID *)res_dir);
}

NTSTATUS NTAPI LdrFindResourceEx_U(ULONG flags, PVOID dll_handle,
                                   const ULONG_PTR *resource_info, ULONG level,
                                   const IMAGE_RESOURCE_DATA_ENTRY **entry)
{
  return ldr_search_res(flags, dll_handle, resource_info, level,
                        (PVOID *)entry);
}

static ULONG_PTR ldr_entry_key(const UCHAR *root,
                               const IMAGE_RESOURCE_DIRECTORY_ENTRY *e)
{
  if (e->Name & 0x80000000u) {
    return (ULONG_PTR)(root + (e->Name & 0x7FFFFFFFu));
  }
  return (ULONG_PTR)(e->Name & 0xFFFFu);
}

static BOOLEAN ldr_entry_matches(const UCHAR *root,
                                 const IMAGE_RESOURCE_DIRECTORY_ENTRY *e,
                                 ULONG_PTR want)
{
  if (want < 0x10000) {
    return !(e->Name & 0x80000000u) && e->Name == want;
  }

  if (!(e->Name & 0x80000000u)) {
    return FALSE;
  }

  PCWSTR name = (PCWSTR)want;
  SIZE_T length = wcslen(name);
  const USHORT *s = (const USHORT *)(root + (e->Name & 0x7FFFFFFFu));

  if (s[0] != length) {
    return FALSE;
  }

  for (SIZE_T k = 0; k < length; k++) {
    if (RtlUpcaseUnicodeChar(s[1 + k]) != RtlUpcaseUnicodeChar(name[k])) {
      return FALSE;
    }
  }
  return TRUE;
}

NTSTATUS NTAPI LdrEnumResources(PVOID dll_handle,
                                const ULONG_PTR *resource_info, ULONG level,
                                PULONG resource_count,
                                PLDR_ENUM_RESOURCE_ENTRY resources)
{
  if (!dll_handle || !resource_count || level > 3 ||
      (level && !resource_info)) {
    return STATUS_INVALID_PARAMETER;
  }

  BOOLEAN datafile = ((ULONG_PTR)dll_handle & 1) != 0;
  PVOID base = (PVOID)((ULONG_PTR)dll_handle & ~(ULONG_PTR)3);
  ULONG dir_size = 0;
  const UCHAR *root = RtlImageDirectoryEntryToData(
      base, !datafile, IMAGE_DIRECTORY_ENTRY_RESOURCE, &dir_size);
  if (!root || !dir_size) {
    return STATUS_RES_DATA_NOT_FOUND;
  }

  ULONG max_out = resources ? *resource_count : 0;
  ULONG total = 0;
  const IMAGE_RESOURCE_DIRECTORY *d0 = (const IMAGE_RESOURCE_DIRECTORY *)root;
  const IMAGE_RESOURCE_DIRECTORY_ENTRY *e0 =
      (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(d0 + 1);
  ULONG n0 = d0->NumberOfNamedEntries + d0->NumberOfIdEntries;

  for (ULONG i = 0; i < n0; i++) {
    if (level >= 1 && !ldr_entry_matches(root, &e0[i], resource_info[0])) {
      continue;
    }
    if (!(e0[i].OffsetToData & 0x80000000u)) {
      continue;
    }

    const IMAGE_RESOURCE_DIRECTORY *d1 =
        (const IMAGE_RESOURCE_DIRECTORY *)(root +
                                           (e0[i].OffsetToData & 0x7FFFFFFFu));
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *e1 =
        (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(d1 + 1);
    ULONG n1 = d1->NumberOfNamedEntries + d1->NumberOfIdEntries;

    for (ULONG j = 0; j < n1; j++) {
      if (level >= 2 && !ldr_entry_matches(root, &e1[j], resource_info[1])) {
        continue;
      }
      if (!(e1[j].OffsetToData & 0x80000000u)) {
        continue;
      }

      const IMAGE_RESOURCE_DIRECTORY *d2 =
          (const IMAGE_RESOURCE_DIRECTORY *)(root +
                                             (e1[j].OffsetToData &
                                              0x7FFFFFFFu));
      const IMAGE_RESOURCE_DIRECTORY_ENTRY *e2 =
          (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(d2 + 1);
      ULONG n2 = d2->NumberOfNamedEntries + d2->NumberOfIdEntries;

      for (ULONG k = 0; k < n2; k++) {
        if (level >= 3 && !ldr_entry_matches(root, &e2[k], resource_info[2])) {
          continue;
        }
        if (e2[k].OffsetToData & 0x80000000u) {
          continue;
        }

        const IMAGE_RESOURCE_DATA_ENTRY *data =
            (const IMAGE_RESOURCE_DATA_ENTRY *)(root + e2[k].OffsetToData);
        if (resources && total < max_out) {
          resources[total].Path[0].NameOrId = ldr_entry_key(root, &e0[i]);
          resources[total].Path[1].NameOrId = ldr_entry_key(root, &e1[j]);
          resources[total].Path[2].NameOrId = ldr_entry_key(root, &e2[k]);
          resources[total].Data =
              ldr_rva_to_ptr(dll_handle, data->OffsetToData);
          resources[total].Size = data->Size;
          resources[total].Reserved = 0;
        }
        total++;
      }
    }
  }

  *resource_count = total;
  if (!resources || total > max_out) {
    return STATUS_INFO_LENGTH_MISMATCH;
  }
  return STATUS_SUCCESS;
}
