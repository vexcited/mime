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
