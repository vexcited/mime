#include "../ntos.h"

/*
 * the memory manager routines drivers call about their own image and its paging. mime never pages kernel memory, so
 * every section of a driver is always resident: locking one is only counting it, and the handle is what windows hands
 * back, the address of the section's header in the image.
 */
#define PAGE_READWRITE_ 0x04
#define PAGE_EXECUTE_READWRITE_ 0x40
#define PAGE_NOCACHE_ 0x200
#define PAGE_WRITECOMBINE_ 0x400
#define PHYSICAL_HANDLE ((PVOID)1)
#define MDL_PAGE_CONTENTS_INVARIANT 0x4000

KI_ALMOSTRO PVOID MmBadPointer = (PVOID)0xFFFFF7FFFFFF0000ull;

/* the section header of the image section the address lies in. */
static PVOID section_handle(PVOID address)
{
    if ((ULONG_PTR)address >= MIME_KVA_PHYSMAP && (ULONG_PTR)address < MIME_KVA_KUSER_SHARED)
        return PHYSICAL_HANDLE;
    PKLDR_DATA_TABLE_ENTRY m = MiLookupModule((ULONG_PTR)address);
    if (!m)
        KeBugCheckEx(0x1A, 0x1234, (ULONG_PTR)address, 0, 0); /* MEMORY_MANAGEMENT: not in a loaded image. */
    PIMAGE_NT_HEADERS64 nt = RtlImageNtHeader(m->DllBase);
    PIMAGE_SECTION_HEADER s = IMAGE_FIRST_SECTION(nt);
    ULONG rva = (ULONG)((ULONG_PTR)address - (ULONG_PTR)m->DllBase);
    for (ULONG i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        ULONG size = s->Misc.VirtualSize > s->SizeOfRawData ? s->Misc.VirtualSize : s->SizeOfRawData;
        if (rva >= s->VirtualAddress && rva < s->VirtualAddress + size)
            return s;
    }
    KeBugCheckEx(0x1A, 0x1234, (ULONG_PTR)address, 0, 0);
}

PVOID NTAPI MmLockPagableDataSection(PVOID address)
{
    return section_handle(address);
}

void NTAPI MmLockPagableSectionByHandle(PVOID handle)
{
    if (handle != PHYSICAL_HANDLE && !MiLookupModule((ULONG_PTR)handle))
        KeBugCheckEx(0x1A, 0x1012, (ULONG_PTR)handle, 1, 0);
}

void NTAPI MmUnlockPagableImageSection(PVOID handle)
{
    if (handle != PHYSICAL_HANDLE && !MiLookupModule((ULONG_PTR)handle))
        KeBugCheckEx(0x1A, 0x1012, (ULONG_PTR)handle, 0, 0);
}

/* the base of the driver, all of which may be paged: here it simply stays. */
PVOID NTAPI MmPageEntireDriver(PVOID address)
{
    if ((ULONG_PTR)address >= MIME_KVA_PHYSMAP && (ULONG_PTR)address < MIME_KVA_KUSER_SHARED)
        return nullptr;
    PKLDR_DATA_TABLE_ENTRY m = MiLookupModule((ULONG_PTR)address);
    return m ? m->DllBase : nullptr;
}

void NTAPI MmResetDriverPaging(PVOID address)
{
}

/* the driver verifier is never on. */
LOGICAL NTAPI MmIsDriverVerifying(PDRIVER_OBJECT driver)
{
    return FALSE;
}

LOGICAL NTAPI MmIsDriverVerifyingByAddress(PVOID address)
{
    return FALSE;
}

NTSTATUS NTAPI MmIsVerifierEnabled(PULONG flags)
{
    return flags ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER;
}

/* MDL_PAGE_CONTENTS_INVARIANT: read with 2, set with 1, cleared with 0; the state given back. */
ULONG NTAPI MmMdlPageContentsState(PMDL mdl, ULONG state)
{
    if (state == 2)
        return (mdl->MdlFlags & MDL_PAGE_CONTENTS_INVARIANT) != 0;
    if (state == 1)
        mdl->MdlFlags |= MDL_PAGE_CONTENTS_INVARIANT;
    else
        mdl->MdlFlags &= (CSHORT)~MDL_PAGE_CONTENTS_INVARIANT;
    return state;
}

/* read and write memory without execute, cached, uncached or write combined; the one node of the machine. */
PVOID NTAPI MmAllocateContiguousNodeMemory(SIZE_T size,
                                           PHYSICAL_ADDRESS lowest,
                                           PHYSICAL_ADDRESS highest,
                                           PHYSICAL_ADDRESS boundary,
                                           ULONG protect, ULONG node)
{
  (void)node;
  if (!size || (boundary.QuadPart & 0xFFF))
    return nullptr;
  ULONG base = protect & ~(ULONG)(PAGE_NOCACHE_ | PAGE_WRITECOMBINE_);
  if ((protect & PAGE_NOCACHE_) && (protect & PAGE_WRITECOMBINE_))
    return nullptr;
  BOOLEAN executable = FALSE;
  if (base == PAGE_EXECUTE_READWRITE_) {
    if (VslIsHvciEnabled())
      return nullptr;
    executable = TRUE;
  }
  else if (base != PAGE_READWRITE_) {
    return nullptr;
  }
  MEMORY_CACHING_TYPE cache = (protect & PAGE_NOCACHE_)      ? MmNonCached
                              : (protect & PAGE_WRITECOMBINE_) ? MmWriteCombined
                                                               : MmCached;
  return MiAllocateContiguousMemory(size, lowest, highest, boundary, cache,
                                    executable);
}
