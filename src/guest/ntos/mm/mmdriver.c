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
    if ((ULONG_PTR)address >= KiPhysmapBase &&
        (ULONG_PTR)address < KiPhysmapBase + 0x8000000000ull)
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
    if ((ULONG_PTR)address >= KiPhysmapBase &&
        (ULONG_PTR)address < KiPhysmapBase + 0x8000000000ull)
        return nullptr;
    PKLDR_DATA_TABLE_ENTRY m = MiLookupModule((ULONG_PTR)address);
    return m ? m->DllBase : nullptr;
}

extern BOOLEAN VfVerifierEnabled;

void NTAPI MmResetDriverPaging(PVOID address)
{
  if (!address)
    return;
  PKLDR_DATA_TABLE_ENTRY m = MiLookupModule((ULONG_PTR)address);
  if (m)
    m->Flags &= ~0x00000020u;
}

LOGICAL NTAPI MmIsDriverVerifying(PDRIVER_OBJECT driver)
{
  if (!driver)
    return FALSE;
  if (!__atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE))
    return FALSE;
  return (driver->Flags & 0x00000100u) != 0;
}

LOGICAL NTAPI MmIsDriverVerifyingByAddress(PVOID address)
{
  if (!address)
    return FALSE;
  if (!__atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE))
    return FALSE;
  PKLDR_DATA_TABLE_ENTRY m = MiLookupModule((ULONG_PTR)address);
  return m && (m->Flags & 0x02000000u) != 0;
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

#define MM_CONTIG_TAG_RESERVED_1 0x546E6F43u
#define MM_CONTIG_TAG_RESERVED_2 0x746E6F43u
#define MM_PROTECT_DRIVER_ALLOW_UNLOAD_ 0x00000001u
#define MM_THUNK_TAG_ KI_TAG('M', 'm', 'V', 't')
#define STATUS_INVALID_PARAMETER_8_ ((NTSTATUS)0xC00000F6L)
#define STATUS_INVALID_PARAMETER_9_ ((NTSTATUS)0xC00000F7L)

typedef struct _MM_VERIFIER_THUNK_NODE {
  LIST_ENTRY Links;
  ULONG Size;
  BOOLEAN Special;
  UCHAR Data[];
} MM_VERIFIER_THUNK_NODE;

static EX_PUSH_LOCK g_verifier_thunk_lock;
static LIST_ENTRY g_verifier_thunks = {&g_verifier_thunks, &g_verifier_thunks};
static volatile LONG64 g_trim_count;

PVOID NTAPI MmLockPagableImageSection(PVOID address)
{
  return section_handle(address);
}

PVOID NTAPI MmAllocateContiguousMemorySpecifyCacheNode(
    SIZE_T size, PHYSICAL_ADDRESS lowest, PHYSICAL_ADDRESS highest,
    PHYSICAL_ADDRESS boundary, MEMORY_CACHING_TYPE cache, ULONG preferred_node)
{
  (void)preferred_node;
  if (!size || (ULONG)cache >= 6u ||
      (boundary.QuadPart & 0xFFF)) {
    return nullptr;
  }

  return MiAllocateContiguousMemory(size, lowest, highest, boundary, cache,
                                    FALSE);
}

NTSTATUS NTAPI MmAllocateContiguousMemoryEx(
    PSIZE_T number_of_bytes, PHYSICAL_ADDRESS lowest,
    PHYSICAL_ADDRESS highest, PHYSICAL_ADDRESS boundary, ULONG preferred_node,
    ULONG protect, PVOID partition, ULONG tag, ULONG flags,
    PVOID *base_address)
{
  (void)partition;
  if (!number_of_bytes || !base_address)
    return STATUS_INVALID_PARAMETER;

  *base_address = nullptr;
  if (flags & ~1u)
    return STATUS_INVALID_PARAMETER_9_;
  if (!tag || tag == MM_CONTIG_TAG_RESERVED_1 ||
      tag == MM_CONTIG_TAG_RESERVED_2) {
    return STATUS_INVALID_PARAMETER_8_;
  }

  SIZE_T requested = *number_of_bytes;
  if (!requested)
    return STATUS_INVALID_PARAMETER_1;

  PVOID va = MmAllocateContiguousNodeMemory(requested, lowest, highest,
                                            boundary, protect, preferred_node);
  if (!va)
    return STATUS_INSUFFICIENT_RESOURCES;

  *number_of_bytes = (requested + PAGE_SIZE - 1u) & ~(SIZE_T)(PAGE_SIZE - 1u);
  *base_address = va;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmProtectDriverSection(PVOID address, SIZE_T size, ULONG flags)
{
  if (!address)
    return STATUS_INVALID_PARAMETER_1;
  if (flags & ~MM_PROTECT_DRIVER_ALLOW_UNLOAD_)
    return STATUS_INVALID_PARAMETER_3;

  PKLDR_DATA_TABLE_ENTRY mod = MiLookupModule((ULONG_PTR)address);
  if (!mod || !mod->DllBase)
    return STATUS_NOT_FOUND;

  PIMAGE_NT_HEADERS64 nt = RtlImageNtHeader(mod->DllBase);
  if (!nt)
    return STATUS_INVALID_IMAGE_FORMAT;

  ULONG_PTR base = (ULONG_PTR)mod->DllBase;
  ULONG rva = (ULONG)((ULONG_PTR)address - base);
  PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
  PIMAGE_SECTION_HEADER match = nullptr;

  for (ULONG i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
    ULONG sec_size = sec->Misc.VirtualSize > sec->SizeOfRawData
                       ? sec->Misc.VirtualSize
                       : sec->SizeOfRawData;
    if (rva >= sec->VirtualAddress && rva < sec->VirtualAddress + sec_size) {
      match = sec;
      break;
    }
  }

  if (!match)
    return STATUS_NOT_FOUND;

  ULONG sec_len = match->Misc.VirtualSize > match->SizeOfRawData
                    ? match->Misc.VirtualSize
                    : match->SizeOfRawData;
  ULONG_PTR start_va = (base + match->VirtualAddress) &
                       ~(ULONG_PTR)(PAGE_SIZE - 1u);
  ULONG_PTR end_va = (base + match->VirtualAddress + sec_len + PAGE_SIZE - 1u) &
                     ~(ULONG_PTR)(PAGE_SIZE - 1u);
  if (size) {
    ULONG_PTR req_start = (ULONG_PTR)address & ~(ULONG_PTR)(PAGE_SIZE - 1u);
    ULONG_PTR req_end = ((ULONG_PTR)address + size + PAGE_SIZE - 1u) &
                        ~(ULONG_PTR)(PAGE_SIZE - 1u);
    if (req_end < req_start || req_end > end_va)
      return STATUS_INVALID_PARAMETER_2;
    start_va = req_start;
    end_va = req_end;
  }

  ULONG64 *root = MiKernelRoot();
  SIZE_T pages = (end_va - start_va) >> PAGE_SHIFT;
  BOOLEAN any = FALSE;
  BOOLEAN has_global = FALSE;

  for (SIZE_T i = 0; i < pages; i++) {
    ULONG_PTR va = start_va + (i << PAGE_SHIFT);
    ULONG64 *pte = MiWalk(root, va, FALSE, 3);
    if (!pte || !(*pte & MM_PTE_VALID))
      continue;
    ULONG64 cur = *pte;
    ULONG64 pa = cur & MM_PTE_ADDR_MASK;
    ULONG64 keep_global = cur & MM_PTE_GLOBAL;
    ULONG64 nv = pa | MM_KERNEL_RO | keep_global | MM_PTE_VALID;
    if (nv != cur) {
      *pte = nv;
      any = TRUE;
      if (keep_global)
        has_global = TRUE;
    }
  }

  if (any)
    MiFlushTlbKernelRange(start_va, pages, has_global);

  return STATUS_SUCCESS;
}

static NTSTATUS add_verifier_thunks_common(PVOID thunk_buffer,
                                           ULONG thunk_buffer_size,
                                           BOOLEAN special)
{
  if (!thunk_buffer || thunk_buffer_size < sizeof(PVOID) * 2u)
    return STATUS_INVALID_PARAMETER;
  if (!__atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE))
    return STATUS_NOT_SUPPORTED;
  if (thunk_buffer_size > 0x100000u)
    return STATUS_INVALID_PARAMETER;

  MM_VERIFIER_THUNK_NODE *node = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*node) + thunk_buffer_size, MM_THUNK_TAG_);
  if (!node)
    return STATUS_INSUFFICIENT_RESOURCES;

  node->Size = thunk_buffer_size;
  node->Special = special;
  memcpy(node->Data, thunk_buffer, thunk_buffer_size);

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_verifier_thunk_lock);
  InsertTailList(&g_verifier_thunks, &node->Links);
  ExfReleasePushLockExclusive(&g_verifier_thunk_lock);
  KeLeaveCriticalRegion();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmAddVerifierThunks(PVOID thunk_buffer, ULONG thunk_buffer_size)
{
  return add_verifier_thunks_common(thunk_buffer, thunk_buffer_size, FALSE);
}

NTSTATUS NTAPI MmAddVerifierSpecialThunks(PVOID thunk_buffer,
                                          ULONG thunk_buffer_size)
{
  return add_verifier_thunks_common(thunk_buffer, thunk_buffer_size, TRUE);
}

BOOLEAN NTAPI MmTrimAllSystemPagableMemory(BOOLEAN purge_transition_list)
{
  if (KeGetCurrentIrql() > APC_LEVEL)
    return FALSE;

  __atomic_add_fetch(&g_trim_count, purge_transition_list ? 2 : 1,
                     __ATOMIC_RELAXED);
  return TRUE;
}
