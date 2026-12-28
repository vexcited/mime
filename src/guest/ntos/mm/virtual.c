/*
 * user address spaces: vads, commit state, page faults and the virtual memory system services.
 *
 * vads track reservations and the page tables hold commit state. a committed but untouched page is an
 * invalid pte carrying MM_SWPTE_COMMITTED and its protection, like MMPTE_SOFTWARE. vads sit in arrays
 * sorted by address, and range operations walk the tables one table at a time, skipping holes, so a
 * terabyte reservation costs only what its committed pages cost.
 *
 * a placeholder is a vad that only reserves address space. an allocation or view of exactly its range
 * replaces it, and can turn back into one.
 */
#include "../ntos.h"

#define MM_LOWEST_USER_ADDRESS 0x10000ull
#define MM_HIGHEST_USER_ADDRESS 0x7FFFFFFEFFFFull
#define MM_ALLOCATION_GRANULARITY 0x10000ull
/* where windows 11 starts a search from above: under the programs, whose images sit from here to 0x7FF8'00000000. */
#define MM_TOP_DOWN_START 0x7FF600000000ull
#define MM_TABLE_SPAN (1ull << 21) /* the range one table of ptes covers. */

#define MM_VAD_TAG KI_TAG('M', 'm', 'V', 'd')

#define MI_ALLOCATION_TYPES                                                                                       \
    (MEM_COMMIT | MEM_RESERVE | MEM_REPLACE_PLACEHOLDER | MEM_RESERVE_PLACEHOLDER | MEM_RESET | MEM_TOP_DOWN |       \
     MEM_WRITE_WATCH | MEM_PHYSICAL | MEM_ROTATE | MEM_RESET_UNDO | MEM_LARGE_PAGES)

static ULONG64 g_kuser_page;

void MiSetKuserPage(ULONG64 pa)
{
    g_kuser_page = pa;
}

/* the page of the counter every process sees read only, see MIME_HYPERVISOR_SHARED_PAGE. 0 without one. */
static ULONG64 g_hypervisor_page;

ULONG_PTR MmHypervisorSharedPageVa(void)
{
    return g_hypervisor_page ? MIME_HYPERVISOR_SHARED_PAGE_VA : 0;
}

static inline ULONG64 sw_pte(ULONG protect)
{
    return MM_SWPTE_COMMITTED | ((ULONG64)(protect & 0x7FF) << MM_SWPTE_PROT_SHIFT);
}

static inline BOOLEAN pte_committed(ULONG64 pte)
{
    return (pte & MM_PTE_VALID) || (pte & MM_SWPTE_COMMITTED);
}

#define EXECUTABLE_PROTECTION (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)
#define STATUS_DYNAMIC_CODE_BLOCKED ((NTSTATUS)0xC0000604L)

/*
 * Windows' rules: one base protection, at most one of guard, no cache and write combine, none of them
 * with PAGE_NOACCESS, and write combine only with the plain data protections.
 */
BOOLEAN MiProtectionIsValid(ULONG protect)
{
    if (protect >= 0x800)
        return FALSE;
    ULONG base = protect & 0xFF, modifiers = protect & 0x700;
    if (!base || (base & (base - 1)))
        return FALSE;
    if (!modifiers)
        return TRUE;
    if (base == PAGE_NOACCESS)
        return FALSE;
    if (modifiers & PAGE_GUARD)
        return !(modifiers & (PAGE_NOCACHE | PAGE_WRITECOMBINE));
    if (modifiers & PAGE_NOCACHE)
        return !(modifiers & PAGE_WRITECOMBINE);
    return !(base & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

/*
 * whether a view may be mapped with a protection from its section's, or a page of a view take one from the view's.
 * measured on windows 11: a view that cannot write may still copy on write, and only an executable one executes.
 */
BOOLEAN MiProtectionCompatible(ULONG granted, ULONG wanted)
{
    ULONG allowed;
    switch (granted & 0xFF) {
    case PAGE_READONLY:
    case PAGE_WRITECOPY:
        allowed = PAGE_NOACCESS | PAGE_READONLY | PAGE_WRITECOPY;
        break;
    case PAGE_READWRITE:
        allowed = PAGE_NOACCESS | PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY;
        break;
    case PAGE_EXECUTE:
        allowed = PAGE_NOACCESS | PAGE_EXECUTE;
        break;
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_WRITECOPY:
        allowed = PAGE_NOACCESS | PAGE_READONLY | PAGE_WRITECOPY | PAGE_EXECUTE | PAGE_EXECUTE_READ |
                  PAGE_EXECUTE_WRITECOPY;
        break;
    case PAGE_EXECUTE_READWRITE:
        allowed = 0xFF;
        break;
    default:
        allowed = PAGE_NOACCESS;
        break;
    }
    return (wanted & 0xFF & allowed) != 0;
}

/* what a protection change or a commit over a view may ask, by the view's protection. */
static NTSTATUS view_protection_allowed(PMMVAD vad, ULONG protect)
{
    if (vad->Type != MiVadMapped)
        return STATUS_SUCCESS;
    /* windows keeps a SEC_NO_CHANGE view at the protection it was mapped with. */
    if (vad->Flags & MM_VAD_NO_CHANGE)
        return protect == vad->InitialProtect ? STATUS_SUCCESS : STATUS_INVALID_PAGE_PROTECTION;
    return MiProtectionCompatible(vad->InitialProtect, protect) ? STATUS_SUCCESS : STATUS_SECTION_PROTECTION;
}

/* ----------------------------------------------------------------- commit charge */

/*
 * private commit is charged against the machine's limit, its memory, as on a windows machine without a paging file: the
 * host grants no memory past its floor, so its swap is no paging file for the guest. the free memory the host could not
 * back now counts as charged already, as the commit of other processes does on windows, so commit fails when a program
 * asks for more than the host can give.
 */
static volatile LONG64 g_commit_pages, g_commit_peak;
static volatile LONG64 g_resident_pages; /* private pages backed by memory, of every process. */

void MiAddResident(LONG64 pages)
{
    __atomic_add_fetch(&g_resident_pages, pages, __ATOMIC_RELAXED);
}

void MmGetCommitBacking(SIZE_T *in_use_out, SIZE_T *can_alloc_out, SIZE_T *limit_out);
void MmRefreshMemoryStats(void);

static LONG64 commit_limit(void)
{
    SIZE_T in_use, can_alloc, limit;
    MmGetCommitBacking(&in_use, &can_alloc, &limit);
    return (LONG64)limit;
}

/* what the machine has promised: the memory in use, the commit not touched yet, and what the host could not back. */
static LONG64 committed_with_limit(LONG64 charged, LONG64 *limit_out)
{
    SIZE_T in_use, can_alloc, limit;
    MmGetCommitBacking(&in_use, &can_alloc, &limit);
    LONG64 resident = __atomic_load_n(&g_resident_pages, __ATOMIC_RELAXED);
    LONG64 untouched = charged > resident ? charged - resident : 0;
    SIZE_T free_within = limit > in_use ? limit - in_use : 0;
    SIZE_T unbackable = free_within > can_alloc ? free_within - can_alloc : 0;
    if (limit_out)
        *limit_out = (LONG64)limit;
    return untouched + (LONG64)in_use + (LONG64)unbackable;
}

SIZE_T MmGetCommittedPages(void)
{
    return (SIZE_T)committed_with_limit(__atomic_load_n(&g_commit_pages, __ATOMIC_RELAXED), nullptr);
}

SIZE_T MmGetPeakCommittedPages(void)
{
    return (SIZE_T)__atomic_load_n(&g_commit_peak, __ATOMIC_RELAXED);
}

SIZE_T MmGetCommitLimitPages(void)
{
    return (SIZE_T)commit_limit();
}

static BOOLEAN charge_commit(PMMADDRESS_SPACE as, SIZE_T pages)
{
    if (!pages)
        return TRUE;
    /* a job can limit what the process or the whole job commits. */
    PEPROCESS process = CONTAINING_RECORD(as, EPROCESS, AddressSpace);
    BOOLEAN in_job = process->Job != nullptr;
    if (in_job && !PspJobChargeCommit(process, as->CommitCharge, pages))
        return FALSE;
    LONG64 charged = __atomic_add_fetch(&g_commit_pages, (LONG64)pages, __ATOMIC_SEQ_CST);
    LONG64 limit = 0;
    LONG64 total = committed_with_limit(charged, &limit);
    if (total > limit) {
        /* pull fresh host availability and swap totals in case a page file just grew. */
        MmRefreshMemoryStats();
        total = committed_with_limit(charged, &limit);
    }
    if (total > limit) {
        __atomic_sub_fetch(&g_commit_pages, (LONG64)pages, __ATOMIC_SEQ_CST);
        if (in_job)
            PspJobReturnCommit(process, pages);
        return FALSE;
    }
    LONG64 peak = __atomic_load_n(&g_commit_peak, __ATOMIC_RELAXED);
    while (total > peak && !__atomic_compare_exchange_n(&g_commit_peak, &peak, total, FALSE, __ATOMIC_RELAXED,
                                                         __ATOMIC_RELAXED))
        ;
    as->CommitCharge += pages;
    if (as->CommitCharge > as->PeakCommitCharge)
        as->PeakCommitCharge = as->CommitCharge;
    return TRUE;
}

static void return_commit(PMMADDRESS_SPACE as, SIZE_T pages)
{
    if (pages > as->CommitCharge)
        pages = as->CommitCharge;
    as->CommitCharge -= pages;
    __atomic_sub_fetch(&g_commit_pages, (LONG64)pages, __ATOMIC_SEQ_CST);
    PEPROCESS process = CONTAINING_RECORD(as, EPROCESS, AddressSpace);
    if (process->Job)
        PspJobReturnCommit(process, pages);
}

/* ----------------------------------------------------------------- vad arrays */

static BOOLEAN vad_reserve_slots(PMMADDRESS_SPACE as, ULONG extra)
{
    if (as->VadCount + extra <= as->VadCapacity)
        return TRUE;
    ULONG capacity = as->VadCapacity ? as->VadCapacity : 64;
    while (capacity < as->VadCount + extra)
        capacity *= 2;
    SIZE_T bytes = (SIZE_T)capacity * (sizeof(MMVAD_SPAN) + sizeof(PMMVAD));
    PUCHAR block = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED, bytes, KI_TAG('M', 'm', 'V', 'a'));
    if (!block)
        return FALSE;
    MMVAD_SPAN *spans = (MMVAD_SPAN *)block;
    PMMVAD *vads = (PMMVAD *)(spans + capacity);
    if (as->VadCount) {
        memcpy(spans, as->Spans, (SIZE_T)as->VadCount * sizeof(MMVAD_SPAN));
        memcpy(vads, as->Vads, (SIZE_T)as->VadCount * sizeof(PMMVAD));
    }
    if (as->Spans)
        ExFreePool(as->Spans);
    as->Spans = spans;
    as->Vads = vads;
    as->VadCapacity = capacity;
    return TRUE;
}

/* the first vad ending above va. it holds va if it starts at or below it. */
static ULONG vad_lower_bound(PMMADDRESS_SPACE as, ULONG_PTR va)
{
    ULONG low = 0, high = as->VadCount;
    while (low < high) {
        ULONG mid = low + (high - low) / 2;
        if (as->Spans[mid].End <= va)
            low = mid + 1;
        else
            high = mid;
    }
    return low;
}

static ULONG vad_index(PMMADDRESS_SPACE as, PMMVAD vad)
{
    return vad_lower_bound(as, vad->StartVa);
}

PMMVAD MiFindVad(PMMADDRESS_SPACE as, ULONG_PTR va)
{
    PMMVAD hint = as->Hint;
    if (hint && va >= hint->StartVa && va < hint->EndVa)
        return hint;
    ULONG i = vad_lower_bound(as, va);
    if (i >= as->VadCount || as->Spans[i].Start > va)
        return nullptr;
    return as->Hint = as->Vads[i];
}

BOOLEAN MiRangeIsFree(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
    if (start < MM_LOWEST_USER_ADDRESS || end > MM_HIGHEST_USER_ADDRESS + 1 || end <= start)
        return FALSE;
    ULONG i = vad_lower_bound(as, start);
    return i >= as->VadCount || as->Spans[i].Start >= end;
}

static ULONG mi_vad_protect_bits(ULONG protect)
{
  ULONG base = protect & 0xFF;
  ULONG mm;

  switch (base) {
    case PAGE_NOACCESS:
      mm = 0x18;
      break;
    case PAGE_READONLY:
      mm = 0x01;
      break;
    case PAGE_EXECUTE:
      mm = 0x02;
      break;
    case PAGE_EXECUTE_READ:
      mm = 0x03;
      break;
    case PAGE_READWRITE:
      mm = 0x04;
      break;
    case PAGE_WRITECOPY:
      mm = 0x05;
      break;
    case PAGE_EXECUTE_READWRITE:
      mm = 0x06;
      break;
    case PAGE_EXECUTE_WRITECOPY:
      mm = 0x07;
      break;
    default:
      mm = 0x18;
      break;
  }

  if (mm != 0x18) {
    if (protect & PAGE_NOCACHE)
      mm |= 0x08;
    if (protect & PAGE_GUARD)
      mm |= 0x10;
    else if (protect & PAGE_WRITECOMBINE)
      mm |= 0x18;
  }

  return mm & 0x1F;
}

static ULONG64 vad_start_vpn(const MMVAD *vad)
{
  return ((ULONG64)vad->StartingVpnHigh << 32) | (ULONG64)vad->StartingVpn;
}

static ULONG64 vad_end_vpn(const MMVAD *vad)
{
  return ((ULONG64)vad->EndingVpnHigh << 32) | (ULONG64)vad->EndingVpn;
}

static BOOLEAN vad_skip_avl(PEPROCESS process, const MMVAD *vad)
{
  if (!process || process->SystemProcess)
    return TRUE;
  if (vad->Flags & MM_VAD_SHADOW_BACKING)
    return TRUE;
  return vad->StartVa == MIME_USER_KUSER_SHARED ||
         vad->StartVa == MIME_HYPERVISOR_SHARED_PAGE_VA;
}

void MiSyncVadFields(PEPROCESS process, PMMVAD vad)
{
  if (!vad)
    return;

  ULONG64 start_vpn = (ULONG64)(vad->StartVa >> PAGE_SHIFT);
  ULONG64 end_vpn = vad->EndVa > vad->StartVa
                        ? (ULONG64)((vad->EndVa - 1) >> PAGE_SHIFT)
                        : start_vpn;
  vad->StartingVpn = (ULONG)start_vpn;
  vad->StartingVpnHigh = (UCHAR)(start_vpn >> 32);
  vad->EndingVpn = (ULONG)end_vpn;
  vad->EndingVpnHigh = (UCHAR)(end_vpn >> 32);
  if (vad->ReferenceCount == 0)
    vad->ReferenceCount = 1;

  ULONG vad_type = vad->Type == MiVadImage                ? 2u
                   : (vad->Flags & MM_VAD_WRITE_WATCH)    ? 4u
                                                          : 0u;
  ULONG flags = (vad_type << 4) | (mi_vad_protect_bits(vad->InitialProtect) << 7);
  if (vad->Flags & MM_VAD_NO_CHANGE)
    flags |= 0x8u;
  if (vad->Type == MiVadPrivate)
    flags |= (1u << 21);
  vad->VadFlags = flags;
  vad->VadsProcess = process;
  if (!vad->ViewLinks.Flink)
    InitializeListHead(&vad->ViewLinks);

  if (vad->Section) {
    PSECTION s = vad->Section;
    if (!s->ControlArea.Segment) {
      s->Segment.ControlArea = &s->ControlArea;
      s->Segment.TotalNumberOfPtes = s->PageCount;
      s->Segment.SizeOfSegment = s->Size;
      s->Segment.BasedAddress = (PVOID)s->BasedAddress;
      if (!s->ControlArea.ListHead.Flink)
        InitializeListHead(&s->ControlArea.ListHead);
      if (!s->ControlArea.NumberOfSectionReferences)
        s->ControlArea.NumberOfSectionReferences = 1;
      s->ControlArea.Flags = (s->Flags & SEC_IMAGE) ? 0xA0u : 0x80u;
      s->ControlArea.FilePointer = (ULONG64)(ULONG_PTR)s->File;
      __atomic_store_n(&s->ControlArea.Segment, &s->Segment, __ATOMIC_RELEASE);
    }
    s->Subsection.ControlArea = &s->ControlArea;
    s->WinControlArea = &s->ControlArea;
    s->WinSizeOfSection = s->Size;
    s->WinInitialProtect = s->Protect;
    vad->Subsection = &s->Subsection;
    vad->FileObject = s->File;
  }
  else {
    vad->Subsection = nullptr;
    vad->FileObject = nullptr;
  }
}

static void vad_avl_insert(PMMADDRESS_SPACE as, PMMVAD vad)
{
  PEPROCESS process = CONTAINING_RECORD(as, EPROCESS, AddressSpace);
  MiSyncVadFields(process, vad);
  if (vad->InVadTree || vad_skip_avl(process, vad))
    return;

  PRTL_BALANCED_NODE parent = nullptr;
  PRTL_BALANCED_NODE cur = process->VadRoot.Root;
  BOOLEAN right = FALSE;
  ULONG64 key = vad_start_vpn(vad);

  while (cur) {
    parent = cur;
    PMMVAD node = CONTAINING_RECORD(cur, MMVAD, VadNode);
    if (key > vad_end_vpn(node)) {
      cur = cur->Children[1];
      right = TRUE;
    }
    else {
      cur = cur->Children[0];
      right = FALSE;
    }
  }

  RtlAvlInsertNodeEx(&process->VadRoot, parent, right, &vad->VadNode);
  vad->InVadTree = TRUE;
  process->VadHint = vad;
  process->VadCount++;
}

static void vad_avl_remove(PMMADDRESS_SPACE as, PMMVAD vad)
{
  if (!vad || !vad->InVadTree)
    return;
  PEPROCESS process = CONTAINING_RECORD(as, EPROCESS, AddressSpace);
  RtlAvlRemoveNode(&process->VadRoot, &vad->VadNode);
  vad->InVadTree = FALSE;
  vad->VadNode.Children[0] = nullptr;
  vad->VadNode.Children[1] = nullptr;
  vad->VadNode.ParentValue = 0;
  if (process->VadCount)
    process->VadCount--;
  if (process->VadHint == vad)
    process->VadHint = process->VadRoot.Root;
}

void MiHideVadFromAvl(PMMADDRESS_SPACE as, PMMVAD vad)
{
  vad_avl_remove(as, vad);
}

NTSTATUS MiInsertVad(PMMADDRESS_SPACE as, PMMVAD vad)
{
    /* the last thread took the user half along: a view or an allocation made for the process now has no tables. */
    if (!as->Root)
        return STATUS_PROCESS_IS_TERMINATING;
    if (!vad_reserve_slots(as, 1))
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG i = vad_lower_bound(as, vad->StartVa);
    ULONG tail = as->VadCount - i;
    if (tail) {
        memmove(&as->Spans[i + 1], &as->Spans[i], (SIZE_T)tail * sizeof(MMVAD_SPAN));
        memmove(&as->Vads[i + 1], &as->Vads[i], (SIZE_T)tail * sizeof(PMMVAD));
    }
    as->Spans[i].Start = vad->StartVa;
    as->Spans[i].End = vad->EndVa;
    as->Vads[i] = vad;
    as->VadCount++;
    vad_avl_insert(as, vad);
    return STATUS_SUCCESS;
}

void MiRemoveVad(PMMADDRESS_SPACE as, PMMVAD vad)
{
    if (as->Hint == vad)
        as->Hint = nullptr;
    vad_avl_remove(as, vad);
    ULONG i = vad_index(as, vad);
    if (i >= as->VadCount || as->Vads[i] != vad)
        return;
    ULONG tail = as->VadCount - i - 1;
    if (tail) {
        memmove(&as->Spans[i], &as->Spans[i + 1], (SIZE_T)tail * sizeof(MMVAD_SPAN));
        memmove(&as->Vads[i], &as->Vads[i + 1], (SIZE_T)tail * sizeof(PMMVAD));
    }
    as->VadCount--;
}

/* for a split or trim, where the vad keeps its slot. */
static void vad_set_range(PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR start, ULONG_PTR end)
{
    PEPROCESS process = CONTAINING_RECORD(as, EPROCESS, AddressSpace);
    ULONG i = vad_index(as, vad);
    vad->StartVa = start;
    vad->EndVa = end;
    as->Spans[i].Start = start;
    as->Spans[i].End = end;
    MiSyncVadFields(process, vad);
}

static PMMVAD vad_create(ULONG_PTR start, ULONG_PTR end, ULONG type, ULONG protect, ULONG flags)
{
    PMMVAD vad = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MMVAD), MM_VAD_TAG);
    if (!vad)
        return nullptr;
    vad->StartVa = start;
    vad->EndVa = end;
    vad->Type = type;
    vad->InitialProtect = protect;
    vad->Flags = flags;
    return vad;
}

static void vad_destroy(PMMVAD vad)
{
    if (vad->Section)
        ObDereferenceObject(vad->Section);
    ExFreePool(vad);
}

/*
 * where windows 11 puts the memory of a 64-bit program whose image is marked for high entropy address space layout,
 * a search from below starts at a base drawn for the process between 1
 * and 3 TiB, on a 64 KiB boundary: heaps, allocations at no address and views all sit there, first fit. stacks, the peb
 * and the tebs start at another base drawn below 1 TiB. the low 4 GiB holds nothing but the shared user page, and a
 * program can count on that. a search that must end below 2 GiB, the one ceiling measured, starts at a third base,
 * drawn below 1 GiB.
 */
/* splitmix64 over the counter: a layout to draw, not a secret to keep. */
ULONG64 MiRandom(void)
{
    static volatile ULONG64 state;
    ULONG64 z = __atomic_add_fetch(&state, 0x9E3779B97F4A7C15ull, __ATOMIC_RELAXED) + HalReadCounter();
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

void MiRandomizeAddressSpace(PMMADDRESS_SPACE as)
{
    ULONG64 draws[3];
    for (ULONG i = 0; i < 3; i++)
        draws[i] = MiRandom();
    as->BottomUpBase = (1ull << 40) + ((draws[0] & 0x1FFFFFF) << 16);
    as->StackBase = (draws[1] & 0xFFFFFF) << 16;
    if (as->StackBase < MM_ALLOCATION_GRANULARITY)
        as->StackBase = MM_ALLOCATION_GRANULARITY;
    as->LowBase = (draws[2] & 0x3FFF) << 16;
    if (as->LowBase < MM_ALLOCATION_GRANULARITY)
        as->LowBase = MM_ALLOCATION_GRANULARITY;
}

/*
 * where a search from above starts in a program whose image allows a base of the system's choice: up to 4 GiB under the
 * programs, on a 64 KiB boundary. windows 11 puts the leap second data of the process there first, then what its ntdll
 * reserves, 4 GiB of it, which is why a program sees its own searches land near 0x7FF4'00000000. a program that keeps
 * its base starts right under the programs.
 */
void MiRandomizeTopDown(PMMADDRESS_SPACE as)
{
    as->TopDownStart = MM_TOP_DOWN_START - ((MiRandom() & 0xFFFF) << 16);
}

/* the lowest or highest aligned free range inside [lowest, highest], found by scanning the vad array. */
NTSTATUS MiFindFreeRangeEx(PMMADDRESS_SPACE as, SIZE_T size, ULONG_PTR alignment, ULONG_PTR lowest,
                           ULONG_PTR highest, BOOLEAN top_down, ULONG_PTR *out)
{
    /* a search from below with no floor of its own starts at a base of the process: the low one when it has to end below the other. */
    if (!top_down && !lowest && as->BottomUpBase) {
        ULONG_PTR from = !highest || highest > as->BottomUpBase ? as->BottomUpBase : as->LowBase;
        if (NT_SUCCESS(MiFindFreeRangeEx(as, size, alignment, from, highest, FALSE, out)))
            return STATUS_SUCCESS;
    }
    /* a search from above a 32-bit program's limit is native code's, which windows lets past it too. */
    ULONG_PTR maximum = as->AllocationLimit && lowest < as->AllocationLimit ? as->AllocationLimit
                                                                            : MM_HIGHEST_USER_ADDRESS + 1;
    if (!highest || highest + 1 > maximum)
        highest = maximum - 1;
    if (lowest < MM_LOWEST_USER_ADDRESS)
        lowest = MM_LOWEST_USER_ADDRESS;
    if (!alignment)
        alignment = MM_ALLOCATION_GRANULARITY;
    if (size == 0 || lowest >= highest || size - 1 > highest - lowest)
        return STATUS_NO_MEMORY;
    ULONG_PTR limit = highest + 1;
    if (top_down) {
        ULONG_PTR top = as->TopDownStart ? as->TopDownStart : MM_TOP_DOWN_START;
        if (limit > top && highest == maximum - 1)
            limit = top;
        /* the first vad ending at or above the limit holds the limit if it starts below it. */
        ULONG i = vad_lower_bound(as, limit - 1);
        for (;;) {
            if (i < as->VadCount && as->Spans[i].Start < limit)
                limit = as->Spans[i].Start;
            ULONG_PTR floor = i ? as->Spans[i - 1].End : 0;
            if (floor < lowest)
                floor = lowest;
            if (limit >= size && limit - size >= floor) {
                ULONG_PTR candidate = (limit - size) & ~(alignment - 1);
                if (candidate >= floor) {
                    *out = candidate;
                    return STATUS_SUCCESS;
                }
            }
            if (!i || limit < lowest + size)
                break;
            i--;
            limit = as->Spans[i].Start;
        }
        return STATUS_NO_MEMORY;
    }
    ULONG_PTR candidate = (lowest + alignment - 1) & ~(alignment - 1);
    ULONG i = vad_lower_bound(as, candidate);
    for (;;) {
        ULONG_PTR next = i < as->VadCount ? as->Spans[i].Start : limit;
        if (next > limit)
            next = limit;
        if (next > candidate && next - candidate >= size) {
            *out = candidate;
            return STATUS_SUCCESS;
        }
        if (i >= as->VadCount)
            break;
        if (as->Spans[i].End > candidate)
            candidate = (as->Spans[i].End + alignment - 1) & ~(alignment - 1);
        if (candidate >= limit || limit - candidate < size)
            break;
        i++;
    }
    return STATUS_NO_MEMORY;
}

NTSTATUS MiFindFreeRange(PMMADDRESS_SPACE as, SIZE_T size, ULONG_PTR alignment, BOOLEAN top_down, ULONG_PTR *out)
{
    return MiFindFreeRangeEx(as, size, alignment, 0, 0, top_down, out);
}

/* ----------------------------------------------------------------- page table runs */

static inline ULONG pt_index(ULONG_PTR va, int level)
{
    return (ULONG)((va >> (39 - 9 * level)) & 0x1FF);
}

typedef struct {
    ULONG64 *root;
    ULONG_PTR va;
    ULONG_PTR end;
    BOOLEAN read; /* the entries are only read, large pages stay whole. */
} PTE_CURSOR;

/*
 * the next existing table in the cursor's range: returns its first pte in range, and sets the address
 * that pte maps and how many of the table's ptes are in range. missing tables and subtrees are skipped.
 */
static ULONG64 *cursor_next(PTE_CURSOR *c, ULONG_PTR *va_out, SIZE_T *count)
{
    ULONG_PTR va = c->va;
    while (va < c->end) {
        ULONG64 e = c->root[pt_index(va, 0)];
        if (!(e & MM_PTE_VALID) || !MI_PTE_IS_TABLE(e, 0)) {
            va = (va + (1ull << 39)) & ~((1ull << 39) - 1);
            continue;
        }
        ULONG64 *table = HalPhysmap(e & MM_PTE_ADDR_MASK);
        e = table[pt_index(va, 1)];
        if (!(e & MM_PTE_VALID) || !MI_PTE_IS_TABLE(e, 1)) {
            va = (va + (1ull << 30)) & ~((1ull << 30) - 1);
            continue;
        }
        table = HalPhysmap(e & MM_PTE_ADDR_MASK);
        e = table[pt_index(va, 2)];
#ifdef __x86_64__
        if (e & MM_PTE_VALID)
            e = MiLargePageTable(&table[pt_index(va, 2)], e, !c->read);
#endif
        if (!(e & MM_PTE_VALID) || !MI_PTE_IS_TABLE(e, 2)) {
            va = (va + MM_TABLE_SPAN) & ~(MM_TABLE_SPAN - 1);
            continue;
        }
        table = HalPhysmap(e & MM_PTE_ADDR_MASK);
        ULONG_PTR next = (va + MM_TABLE_SPAN) & ~(MM_TABLE_SPAN - 1);
        if (next > c->end || next < va)
            next = c->end;
        *va_out = va;
        *count = (next - va) >> PAGE_SHIFT;
        c->va = next;
        return &table[pt_index(va, 3)];
    }
    c->va = va;
    return nullptr;
}

static BOOLEAN ensure_tables(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
    for (ULONG_PTR va = start; va < end; va = (va + MM_TABLE_SPAN) & ~(MM_TABLE_SPAN - 1))
        if (!MiWalk(as->Root, va, TRUE, 3))
            return FALSE;
    return TRUE;
}

/* counts private and section pages alike. */
static SIZE_T count_committed(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
    PTE_CURSOR c = {as->Root, start, end, TRUE};
    SIZE_T committed = 0, count;
    ULONG_PTR va;
    for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));)
        for (SIZE_T i = 0; i < count; i++)
            committed += pte_committed(pte[i]);
    return committed;
}

/*
 * the commit a view charges, as MemoryRegionInformation reports it on windows 11: a page that may still be copied on
 * write and a page already copied. shared pages a view writes in place charge nothing.
 */
static SIZE_T count_view_commit(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
    PTE_CURSOR c = {as->Root, start, end, TRUE};
    SIZE_T charged = 0, count;
    ULONG_PTR va;
    for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));)
        for (SIZE_T i = 0; i < count; i++) {
            ULONG64 e = pte[i];
            if (!pte_committed(e))
                continue;
            BOOLEAN copied = (e & MM_PTE_VALID) && !(e & MM_PTE_SW_SHARED);
            charged += copied || (MiPteToProtect(e) & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY));
        }
    return charged;
}

/*
 * a write to x86 code xta64 translated, see MIME_VM_CODE_WATCH. the address space lock orders the entries, and the
 * count is published after the page so xta64 never reads an entry before it is there.
 */
static void code_log(PMMADDRESS_SPACE as, ULONG_PTR page)
{
    MIME_CODE_LOG *log = as->CodeLog;
    if (!log)
        return;
    ULONG64 n = log->Written;
    log->Pages[n % MIME_CODE_LOG_PAGES] = page;
    __atomic_store_n(&log->Written, n + 1, __ATOMIC_RELEASE);
}

/*
 * the pages of a program's 2 MiB range, see MmSpanBlock, become one large page
 * once every one of them is mapped in its own place.
 */
static void join_span(PMMADDRESS_SPACE as, ULONG_PTR va, ULONG64 *pte)
{
#ifdef __x86_64__
  ULONG64 *table = pte - pt_index(va, 3);
  ULONG64 block = MmSpanBlock(table, nullptr);
  if (!block || !MmSpanTaken(block))
    return;
  ULONG64 attrs = MiProtectToPte(PAGE_READWRITE, TRUE);
  ULONG64 want = block | attrs | MM_PTE_VALID;
  for (ULONG i = 0; i < 512; i++, want += PAGE_SIZE) {
    if (__atomic_load_n(&table[i], __ATOMIC_RELAXED) != want)
      return;
  }
  MiMakeLargePage(as->Root, va & ~(MM_TABLE_SPAN - 1), block, attrs);
#endif
}

/* nothing of the range a table maps is left, so it may reserve again. */
static void leave_span(ULONG64 *table)
{
#ifdef __x86_64__
  MmReleaseSpan(table);
#endif
}

/*
 * frees the pages of a table that start to end took away, once nobody can reach
 * them any more. pte is any entry of it, va what that maps.
 */
static void free_range(ULONG64 *pte, ULONG_PTR va, ULONG_PTR start,
                       ULONG_PTR end, ULONG64 *pages, ULONG n)
{
  ULONG64 *table = pte - pt_index(va, 3);
  ULONG_PTR first = va & ~(MM_TABLE_SPAN - 1);
  BOOLEAN whole = start <= first && end - first >= MM_TABLE_SPAN;
#ifdef __x86_64__
  if (n && !whole)
    n = MmKeepSpanPages(table, pages, n);
#endif
  if (n)
    MmFreePages(pages, n);
  if (whole)
    leave_span(table);
}

static SIZE_T release_pages(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
  SIZE_T committed = 0;
  SIZE_T count;
  ULONG_PTR va;
  ULONG64 freed[512];

  if (end <= start)
    return 0;

  if ((start >> 21) == ((end - 1) >> 21)) {
    PTE_CURSOR c = {as->Root, start, end};
    ULONG64 *pte = cursor_next(&c, &va, &count);
    if (!pte)
      return 0;
    SIZE_T first = count;
    SIZE_T last = 0;
    ULONG n = 0;
    for (SIZE_T i = 0; i < count; i++) {
      ULONG64 e = pte[i];
      if (!e)
        continue;
      committed += pte_committed(e);
      if (e & MM_PTE_SW_CODE)
        code_log(as, va + (i << PAGE_SHIFT));
      if (e & MM_PTE_VALID) {
        if (first == count)
          first = i;
        last = i;
        MiForgetLeafPfn(e, va + (i << PAGE_SHIFT));
        if (!(e & MM_PTE_SW_SHARED)) {
          freed[n++] = e & MM_PTE_ADDR_MASK;
          if (as->CommittedPages) {
            as->CommittedPages--;
            MiAddResident(-1);
          }
        }
      }
      pte[i] = 0;
    }
    if (first != count) {
      MiFlushTlbAddressSpaceRange(as, va + (first << PAGE_SHIFT),
                                  last - first + 1);
    }
    free_range(pte, va, start, end, freed, n);
    return committed;
  }

  BOOLEAN any_valid = FALSE;
  ULONG_PTR first_va = end;
  ULONG_PTR last_va = start;
  PTE_CURSOR c = {as->Root, start, end};
  for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));) {
    for (SIZE_T i = 0; i < count; i++) {
      ULONG64 e = pte[i];
      if (!e)
        continue;
      if (e & MM_PTE_VALID) {
        ULONG_PTR pva = va + (i << PAGE_SHIFT);
        MiForgetLeafPfn(e, pva);
        pte[i] = e & ~MM_PTE_VALID;
        if (!any_valid || pva < first_va)
          first_va = pva;
        if (!any_valid || pva > last_va)
          last_va = pva;
        any_valid = TRUE;
      }
      else {
        committed += pte_committed(e);
        pte[i] = 0;
      }
    }
  }

  if (!any_valid)
    return committed;

  MiFlushTlbAddressSpaceRange(as, first_va,
                              ((last_va - first_va) >> PAGE_SHIFT) + 1);

  PTE_CURSOR c2 = {as->Root, first_va, last_va + PAGE_SIZE};
  for (ULONG64 *pte; (pte = cursor_next(&c2, &va, &count));) {
    ULONG n = 0;
    for (SIZE_T i = 0; i < count; i++) {
      ULONG64 e = pte[i];
      if (!e)
        continue;
      pte[i] = 0;
      e |= MM_PTE_VALID;
      committed++;
      if (e & MM_PTE_SW_CODE)
        code_log(as, va + (i << PAGE_SHIFT));
      if (!(e & MM_PTE_SW_SHARED)) {
        freed[n++] = e & MM_PTE_ADDR_MASK;
        if (as->CommittedPages) {
          as->CommittedPages--;
          MiAddResident(-1);
        }
      }
    }
    free_range(pte, va, start, end, freed, n);
  }
  return committed;
}

static void free_tables(ULONG64 *table, int level)
{
    /* the kernel half of an x64 root belongs to every process. */
    for (int i = 0; i < (level ? 512 : MI_USER_ROOT_ENTRIES); i++) {
        ULONG64 e = table[i];
#ifdef __x86_64__
        if (level == 2 && (e & MM_PTE_VALID))
            e = MiLargePageTable(&table[i], e, FALSE);
#endif
        if (!(e & MM_PTE_VALID) || !MI_PTE_IS_TABLE(e, level))
            continue;
        ULONG64 *child = HalPhysmap(e & MM_PTE_ADDR_MASK);
        if (level < 2)
            free_tables(child, level + 1);
        else
            leave_span(child);
        MmFreePage(e & MM_PTE_ADDR_MASK);
    }
}

SIZE_T MiReleasePages(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
    return release_pages(as, start, end);
}

/* keeps the page's contents. a write watched page stays read-only while clean and writable once written. */
static ULONG64 reprotect_pte(ULONG64 v, ULONG protect, BOOLEAN watch, PMMVAD vad)
{
    BOOLEAN image = vad->Type == MiVadImage;
    if (v & MM_PTE_VALID) {
        /* a page a view already copied is private: copy on write asked of it is plain write, as on windows. */
        if (vad->Type == MiVadMapped && !(v & MM_PTE_SW_SHARED) && (protect & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)))
            protect = (protect & ~0xFFu) | ((protect & PAGE_WRITECOPY) ? PAGE_READWRITE : PAGE_EXECUTE_READWRITE);
        ULONG64 attrs = MiProtectToPte(protect, TRUE) | (v & MM_PTE_SW_SHARED);
        /*
         * a shared page of an image made writable is copied on write. one of a data view stays the section's, so
         * other views see what is written, unless the page itself cannot be written.
         */
        if ((v & MM_PTE_SW_SHARED) && (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
            attrs = !image && vad->Section ? MiSectionPteAttrs(vad->Section, protect, v & MM_PTE_ADDR_MASK, TRUE)
                                           : MI_PTE_SET_RO(attrs) | MM_PTE_SW_COW;
        if (watch && !(v & MM_PTE_SW_SHARED) && (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) {
            BOOLEAN written = !(v & MM_PTE_SW_WATCH) && (MiPteToProtect(v) & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE));
            if (!written)
                attrs = MI_PTE_SET_RO(attrs) | MM_PTE_SW_WATCH;
        }
        /* translated code stays watched while it can be written; a page that cannot be written needs no watch. */
        if ((v & MM_PTE_SW_CODE) && (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY |
                                                PAGE_EXECUTE_WRITECOPY)))
            attrs = MI_PTE_SET_RO(attrs) | MM_PTE_SW_CODE;
        if (((v & MM_PTE_SW_SHADOW) || (vad->Flags & MM_VAD_GENUINE_SHADOW)) &&
            (protect & EXECUTABLE_PROTECTION)) {
          attrs = MI_PTE_SET_SHADOW_NX(attrs);
          if (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))
            attrs = MI_PTE_SET_RO(attrs) | MM_PTE_SW_COW;
        }
        return (v & MM_PTE_ADDR_MASK) | attrs | MM_PTE_VALID | MM_PTE_PAGE;
    }
    /* a page of an image nobody wrote yet still is the file's: asked to be writable, it is copied on write. */
    if (image && (v & MM_SWPTE_SECTION) && (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
        protect = (protect & ~0xFFu) | ((protect & PAGE_READWRITE) ? PAGE_WRITECOPY : PAGE_EXECUTE_WRITECOPY);
    return sw_pte(protect) | (v & MM_SWPTE_SECTION);
}

static void apply_protection(PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR start,
                             ULONG_PTR end, ULONG protect)
{
  BOOLEAN watch = (vad->Flags & MM_VAD_WRITE_WATCH) != 0;
  PTE_CURSOR c = {as->Root, start, end};
  SIZE_T count;
  ULONG_PTR va;
#ifdef __x86_64__
  BOOLEAN need_sd = FALSE;
  BOOLEAN need_loc = FALSE;
  ULONG_PTR loc_first = end;
  ULONG_PTR loc_last = start;

  for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));) {
    for (SIZE_T i = 0; i < count; i++) {
      ULONG64 e = pte[i];
      ULONG64 nv = reprotect_pte(e, protect, watch, vad);
      if (nv == e)
        continue;
      if (e & MM_PTE_VALID) {
        ULONG_PTR pva = va + (i << PAGE_SHIFT);
        if (!need_loc || pva < loc_first)
          loc_first = pva;
        if (!need_loc || pva > loc_last)
          loc_last = pva;
        need_loc = TRUE;
        if (MiPteNeedsShootdown(e, nv))
          need_sd = TRUE;
        if (!(nv & MM_PTE_VALID) ||
            (nv & MM_PTE_ADDR_MASK) != (e & MM_PTE_ADDR_MASK)) {
          MiForgetLeafPfn(e, pva);
        }
      }
      pte[i] = nv;
    }
    if (protect == PAGE_READWRITE && vad->Type == MiVadPrivate)
      join_span(as, va, pte);
  }

  if (need_sd) {
    MiFlushTlbAddressSpaceRange(as, loc_first,
                                ((loc_last - loc_first) >> PAGE_SHIFT) + 1);
  }
  else if (need_loc) {
    MiFlushTlbLocalAddressSpaceRange(as, loc_first,
                                     ((loc_last - loc_first) >> PAGE_SHIFT) +
                                       1);
  }
#else
  ULONG64 values[512];
  for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));) {
    for (SIZE_T i = 0; i < count; i++)
      values[i] = reprotect_pte(pte[i], protect, watch, vad);
    MiRewritePtes(pte, va, count, values, as->Asid);
  }
#endif
}

static NTSTATUS commit_range(PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR start, ULONG_PTR end, ULONG protect)
{
    SIZE_T fresh = 0;
    if (vad->Type == MiVadPrivate) {
        fresh = ((end - start) >> PAGE_SHIFT) - count_committed(as, start, end);
        if (!charge_commit(as, fresh))
            return STATUS_COMMITMENT_LIMIT;
    }
    if (!ensure_tables(as, start, end)) {
        return_commit(as, fresh);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    apply_protection(as, vad, start, end, protect);
    return STATUS_SUCCESS;
}

static void reset_range(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
  PTE_CURSOR c = {as->Root, start, end};
  SIZE_T count;
  ULONG_PTR va;
#ifdef __x86_64__
  ULONG64 freed[512];
  ULONG n = 0;
  ULONG_PTR first_va = end;
  ULONG_PTR last_va = start;

  for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));) {
    for (SIZE_T i = 0; i < count; i++) {
      ULONG64 e = pte[i];
      if (!(e & MM_PTE_VALID) || (e & MM_PTE_SW_SHARED))
        continue;
      ULONG_PTR pva = va + (i << PAGE_SHIFT);
      MiForgetLeafPfn(e, pva);
      if (e & MM_PTE_SW_CODE)
        code_log(as, pva);
      pte[i] = sw_pte(MiPteToProtect(e)) | (e & MM_SWPTE_SECTION);
      if (!n || pva < first_va)
        first_va = pva;
      if (!n || pva > last_va)
        last_va = pva;
      freed[n++] = e & MM_PTE_ADDR_MASK;
      if (as->CommittedPages) {
        as->CommittedPages--;
        MiAddResident(-1);
      }
      if (n == RTL_NUMBER_OF(freed)) {
        MiFlushTlbAddressSpaceRange(as, first_va,
                                    ((last_va - first_va) >> PAGE_SHIFT) + 1);
        MmFreePages(freed, n);
        n = 0;
        first_va = end;
        last_va = start;
      }
    }
  }
  if (n) {
    MiFlushTlbAddressSpaceRange(as, first_va,
                                ((last_va - first_va) >> PAGE_SHIFT) + 1);
    MmFreePages(freed, n);
  }
#else
  ULONG64 values[512], old[512];
  for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));) {
    BOOLEAN any = FALSE;
    for (SIZE_T i = 0; i < count; i++) {
      old[i] = values[i] = pte[i];
      if ((old[i] & MM_PTE_VALID) && !(old[i] & MM_PTE_SW_SHARED)) {
        values[i] = sw_pte(MiPteToProtect(old[i])) | (old[i] & MM_SWPTE_SECTION);
        any = TRUE;
        if (old[i] & MM_PTE_SW_CODE)
          code_log(as, va + (i << PAGE_SHIFT));
      }
    }
    if (!any)
      continue;
    MiRewritePtes(pte, va, count, values, as->Asid);
    ULONG64 freed[512];
    ULONG n = 0;
    for (SIZE_T i = 0; i < count; i++) {
      if ((old[i] & MM_PTE_VALID) && !(old[i] & MM_PTE_SW_SHARED)) {
        freed[n++] = old[i] & MM_PTE_ADDR_MASK;
        if (as->CommittedPages) {
          as->CommittedPages--;
          MiAddResident(-1);
        }
      }
    }
    if (n)
      MmFreePages(freed, n);
  }
#endif
}

NTSTATUS MmCreateAddressSpace(PMMADDRESS_SPACE as)
{
    ExInitializeFastMutex(&as->Lock);
    ExInitializeFastMutex(&as->TebLock);
    ExInitializeFastMutex(&as->ShadowLock);
    as->RootPhys = MmAllocatePage();
    if (!as->RootPhys)
        return STATUS_INSUFFICIENT_RESOURCES;
    as->Root = HalPhysmap(as->RootPhys);
    MiInitializeProcessRoot(as->Root);
    return MiMapSharedPages(as);
}

/* the pages every address space shows read only, the system process's too: drivers read the user one at boot. */
NTSTATUS MiMapSharedPages(PMMADDRESS_SPACE as)
{
    PMMVAD vad = vad_create(MIME_USER_KUSER_SHARED, MIME_USER_KUSER_SHARED + PAGE_SIZE, MiVadShared, PAGE_READONLY, 0);
    if (!vad || !NT_SUCCESS(MiInsertVad(as, vad)))
        return STATUS_INSUFFICIENT_RESOURCES;
    if (g_kuser_page)
        MiMapPageView(as->Root, MIME_USER_KUSER_SHARED, g_kuser_page,
                      MiProtectToPte(PAGE_READONLY, TRUE) | MM_PTE_SW_SHARED);
    if (g_hypervisor_page) {
        vad = vad_create(MIME_HYPERVISOR_SHARED_PAGE_VA, MIME_HYPERVISOR_SHARED_PAGE_VA + PAGE_SIZE, MiVadShared,
                         PAGE_READONLY, 0);
        if (!vad || !NT_SUCCESS(MiInsertVad(as, vad)))
            return STATUS_INSUFFICIENT_RESOURCES;
        MiMapPageView(as->Root, MIME_HYPERVISOR_SHARED_PAGE_VA, g_hypervisor_page,
                      MiProtectToPte(PAGE_READONLY, TRUE) | MM_PTE_SW_SHARED);
    }
    return STATUS_SUCCESS;
}

void MiSetHypervisorSharedPage(ULONG64 pa)
{
  g_hypervisor_page = pa;
  if (!pa || !PsInitialSystemProcess ||
      !PsInitialSystemProcess->AddressSpace.Root)
    return;
  PMMADDRESS_SPACE as = &PsInitialSystemProcess->AddressSpace;
  MiLockAddressSpace(as);
  if (!MiFindVad(as, MIME_HYPERVISOR_SHARED_PAGE_VA)) {
    PMMVAD vad = vad_create(MIME_HYPERVISOR_SHARED_PAGE_VA,
                            MIME_HYPERVISOR_SHARED_PAGE_VA + PAGE_SIZE,
                            MiVadShared, PAGE_READONLY, 0);
    if (vad && NT_SUCCESS(MiInsertVad(as, vad))) {
      MiMapPageView(as->Root, MIME_HYPERVISOR_SHARED_PAGE_VA, pa,
                    MiProtectToPte(PAGE_READONLY, TRUE) | MM_PTE_SW_SHARED);
    }
    else if (vad) {
      vad_destroy(vad);
    }
  }
  MiUnlockAddressSpace(as);
}

PVOID MiMapMdlInUserSpace(PMDL mdl, const ULONG64 *pfns, SIZE_T pages,
                          MEMORY_CACHING_TYPE cache, PVOID address,
                          ULONG priority)
{
  if ((ULONG_PTR)address & (PAGE_SIZE - 1))
    ExRaiseStatus(STATUS_INVALID_ADDRESS);
  if (!pages)
    ExRaiseStatus(STATUS_INVALID_PARAMETER);

  SIZE_T bytes = pages << PAGE_SHIFT;
  ULONG protect = (priority & 0x80000000u) ? PAGE_READONLY : PAGE_READWRITE;
  if (cache == MmNonCached)
    protect |= PAGE_NOCACHE;
  else if (cache == MmWriteCombined)
    protect |= PAGE_WRITECOMBINE;

  PEPROCESS process = PsCurrentProcess();
  PMMADDRESS_SPACE as = &process->AddressSpace;
  ULONG_PTR start = 0;
  ULONG_PTR end = 0;
  NTSTATUS status = STATUS_SUCCESS;

  MiLockAddressSpace(as);
  if (!as->Root) {
    status = STATUS_PROCESS_IS_TERMINATING;
  }
  else if (address) {
    start = (ULONG_PTR)address;
    end = start + bytes;
    if (end <= start || end - 1 > MM_HIGHEST_USER_ADDRESS ||
        !MiRangeIsFree(as, start, end)) {
      status = STATUS_CONFLICTING_ADDRESSES;
    }
  }
  else {
    ULONG_PTR limit = as->AllocationLimit ? as->AllocationLimit - 1
                                          : MM_HIGHEST_USER_ADDRESS;
    if (limit > MM_HIGHEST_USER_ADDRESS)
      limit = MM_HIGHEST_USER_ADDRESS;
    status = MiFindFreeRangeEx(as, bytes, MM_ALLOCATION_GRANULARITY, 0, limit,
                               FALSE, &start);
    end = start + bytes;
  }

  PMMVAD vad = nullptr;
  if (NT_SUCCESS(status)) {
    vad = vad_create(start, end, MiVadShared, protect, 0);
    if (!vad)
      status = STATUS_INSUFFICIENT_RESOURCES;
    else if (!NT_SUCCESS(MiInsertVad(as, vad))) {
      vad_destroy(vad);
      vad = nullptr;
      status = STATUS_INSUFFICIENT_RESOURCES;
    }
  }
  if (NT_SUCCESS(status) && !ensure_tables(as, start, end)) {
    MiRemoveVad(as, vad);
    vad_destroy(vad);
    status = STATUS_INSUFFICIENT_RESOURCES;
  }
  if (NT_SUCCESS(status)) {
    ULONG64 attrs =
      MiProtectToPte(protect, TRUE) | MM_PTE_SW_SHARED | MM_PTE_VALID |
      MM_PTE_PAGE;
    for (SIZE_T i = 0; i < pages; i++) {
      ULONG64 *pte = MiWalk(as->Root, start + (i << PAGE_SHIFT), FALSE, 3);
      if (pte)
        *pte = ((pfns[i] << PAGE_SHIFT) & MM_PTE_ADDR_MASK) | attrs;
    }
    KiDataSyncBarrier();
    KiInstructionBarrier();
  }
  MiUnlockAddressSpace(as);

  if (!NT_SUCCESS(status))
    ExRaiseStatus(status);
  return (PUCHAR)start + mdl->ByteOffset;
}

void MiUnmapMdlInUserSpace(PVOID base, SIZE_T pages)
{
  if (!pages)
    return;
  ULONG_PTR start = (ULONG_PTR)PAGE_ALIGN(base);
  ULONG_PTR end = start + (pages << PAGE_SHIFT);
  PEPROCESS process = PsCurrentProcess();
  PMMADDRESS_SPACE as = &process->AddressSpace;

  MiLockAddressSpace(as);
  if (as->Root) {
    PMMVAD vad = MiFindVad(as, start);
    if (vad && vad->StartVa == start && vad->EndVa == end &&
        vad->Type == MiVadShared) {
      release_pages(as, start, end);
      MiRemoveVad(as, vad);
      vad_destroy(vad);
    }
  }
  MiUnlockAddressSpace(as);
}

/* ----------------------------------------------------------------- placeholders */

static PMMVAD find_placeholder(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
    PMMVAD vad = MiFindVad(as, start);
    if (vad && (vad->Flags & MM_VAD_PLACEHOLDER) && vad->StartVa == start && vad->EndVa == end)
        return vad;
    return nullptr;
}

/* swaps in a vad of the same range, keeping its slot in the arrays. */
void MiSwapVad(PMMADDRESS_SPACE as, PMMVAD old, PMMVAD fresh)
{
    ULONG i = vad_index(as, old);
    vad_avl_remove(as, old);
    as->Vads[i] = fresh;
    if (as->Hint == old)
        as->Hint = nullptr;
    vad_avl_insert(as, fresh);
}

/* the placeholders must span the range exactly. */
static NTSTATUS coalesce_placeholders(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
    ULONG first = vad_lower_bound(as, start);
    if (first >= as->VadCount || as->Spans[first].Start != start)
        return STATUS_CONFLICTING_ADDRESSES;
    ULONG last = first;
    for (;;) {
        PMMVAD vad = as->Vads[last];
        if (!(vad->Flags & MM_VAD_PLACEHOLDER))
            return STATUS_CONFLICTING_ADDRESSES;
        if (vad->EndVa == end)
            break;
        if (vad->EndVa > end || last + 1 >= as->VadCount || as->Spans[last + 1].Start != vad->EndVa)
            return STATUS_CONFLICTING_ADDRESSES;
        last++;
    }
    if (last == first)
        return STATUS_CONFLICTING_ADDRESSES;
    PMMVAD head = as->Vads[first];
    for (ULONG i = first + 1; i <= last; i++) {
        if (as->Hint == as->Vads[i])
            as->Hint = nullptr;
        vad_avl_remove(as, as->Vads[i]);
        ExFreePool(as->Vads[i]);
    }
    ULONG tail = as->VadCount - last - 1;
    memmove(&as->Spans[first + 1], &as->Spans[last + 1], (SIZE_T)tail * sizeof(MMVAD_SPAN));
    memmove(&as->Vads[first + 1], &as->Vads[last + 1], (SIZE_T)tail * sizeof(PMMVAD));
    as->VadCount -= last - first;
    head->EndVa = end;
    as->Spans[first].End = end;
    MiSyncVadFields(CONTAINING_RECORD(as, EPROCESS, AddressSpace), head);
    return STATUS_SUCCESS;
}

/* frees all of a private vad or a part that splits it. with preserve the range stays reserved as a placeholder. */
static NTSTATUS release_vad_range(PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR start, ULONG_PTR end, BOOLEAN preserve)
{
    BOOLEAN whole = start == vad->StartVa && end == vad->EndVa;
    if (whole && preserve) {
        SIZE_T committed = release_pages(as, start, end);
        return_commit(as, committed);
        vad->Flags = MM_VAD_PLACEHOLDER;
        vad->InitialProtect = PAGE_NOACCESS;
        MiSyncVadFields(CONTAINING_RECORD(as, EPROCESS, AddressSpace), vad);
        return STATUS_SUCCESS;
    }
    if (whole) {
        SIZE_T committed = release_pages(as, start, end);
        return_commit(as, committed);
        MiRemoveVad(as, vad);
        vad_destroy(vad);
        return STATUS_SUCCESS;
    }
    /* a part: the pieces left on each side keep the vad's flags. */
    if (!vad_reserve_slots(as, 2))
        return STATUS_INSUFFICIENT_RESOURCES;
    PMMVAD middle = nullptr, right = nullptr;
    if (preserve) {
        middle = vad_create(start, end, MiVadPrivate, PAGE_NOACCESS, MM_VAD_PLACEHOLDER);
        if (!middle)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (start > vad->StartVa && end < vad->EndVa) {
        right = vad_create(end, vad->EndVa, vad->Type, vad->InitialProtect, vad->Flags);
        if (!right) {
            if (middle)
                ExFreePool(middle);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    SIZE_T committed = release_pages(as, start, end);
    return_commit(as, committed);
    ULONG_PTR old_end = vad->EndVa;
    if (start == vad->StartVa) {
        vad_set_range(as, vad, end, old_end);
    } else {
        vad_set_range(as, vad, vad->StartVa, start);
        if (right)
            MiInsertVad(as, right);
    }
    if (middle)
        MiInsertVad(as, middle);
    return STATUS_SUCCESS;
}

/* ----------------------------------------------------------------- extended parameters */

/* each type may appear at most once, and only the types in the allowed bit mask. */
NTSTATUS MiCaptureExtendedParameters(const MEM_EXTENDED_PARAMETER *parameters, ULONG count, ULONG allowed,
                                     BOOLEAN user, MI_EXTENDED *out)
{
    memset(out, 0, sizeof(*out));
    if (!count)
        return parameters ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
    if (!parameters)
        return STATUS_INVALID_PARAMETER;
    if (user && ((ULONG_PTR)parameters & 7))
        return STATUS_DATATYPE_MISALIGNMENT;
    ULONG seen = 0;
    for (ULONG i = 0; i < count; i++) {
        MEM_EXTENDED_PARAMETER p;
        if (user) {
            NTSTATUS status = KiCopyFromUser(&p, &parameters[i], sizeof(p));
            if (!NT_SUCCESS(status))
                return status;
        } else {
            p = parameters[i];
        }
        ULONG64 header = *(const ULONG64 *)&p;
        ULONG type = (ULONG)(header & 0xFF);
        if (header >= 0x100 || type - 1 > 5)
            return STATUS_INVALID_PARAMETER;
        ULONG bit = 1u << type;
        if (!(bit & allowed) || (bit & seen))
            return STATUS_INVALID_PARAMETER;
        seen |= bit;
        switch (type) {
        case MemExtendedParameterAddressRequirements: {
            MEM_ADDRESS_REQUIREMENTS r;
            if (user) {
                if ((ULONG_PTR)p.Pointer & 7)
                    return STATUS_DATATYPE_MISALIGNMENT;
                NTSTATUS status = KiCopyFromUser(&r, p.Pointer, sizeof(r));
                if (!NT_SUCCESS(status))
                    return status;
            } else {
                r = *(const MEM_ADDRESS_REQUIREMENTS *)p.Pointer;
            }
            out->Lowest = (ULONG_PTR)r.LowestStartingAddress;
            out->Highest = (ULONG_PTR)r.HighestEndingAddress;
            out->Alignment = r.Alignment;
            break;
        }
        case MemExtendedParameterNumaNode: {
            ULONG64 v = p.ULong64;
            if (v > 0xFFFFFFFFull) {
                v &= ~0x8000000000000000ull;
                if (v > 0xFFFFFFFFull)
                    return STATUS_INVALID_PARAMETER;
            }
            if ((ULONG)v == 0xFFFFFFFFu)
                return STATUS_INVALID_PARAMETER;
            out->Node = (ULONG)v + 1;
            break;
        }
        case MemExtendedParameterPartitionHandle:
            if (!p.ULong64)
                return STATUS_INVALID_PARAMETER;
            out->Partition = p.Handle;
            break;
        case MemExtendedParameterUserPhysicalHandle:
            if (!p.ULong64)
                return STATUS_INVALID_PARAMETER;
            out->PhysicalHandle = p.Handle;
            break;
        case MemExtendedParameterAttributeFlags:
            if (p.ULong64 & 0xFFFFFFFFFFFFFDC0ull)
                return STATUS_INVALID_PARAMETER;
            out->Attributes = p.ULong64;
            break;
        case MemExtendedParameterImageMachine:
            if (p.ULong64 > 0xFFFF)
                return STATUS_INVALID_PARAMETER;
            out->Machine = (USHORT)p.ULong64;
            break;
        }
    }
    out->Present = seen;
    return STATUS_SUCCESS;
}

/* the highest address zero_bits allows, read the way Windows reads it. */
NTSTATUS MiZeroBitsHighest(ULONG_PTR zero_bits, ULONG_PTR *highest)
{
    if (zero_bits) {
        ULONG64 leading = zero_bits < 32 ? zero_bits + 32 : (ULONG64)__builtin_clzll(zero_bits);
        if (leading > 0x35)
            return STATUS_INVALID_PARAMETER;
        ULONG_PTR limit = ~0ull >> leading;
        if (limit < *highest)
            *highest = limit;
    }
    return STATUS_SUCCESS;
}

/* ----------------------------------------------------------------- allocation */

NTSTATUS MiAllocateVirtualEx(PEPROCESS process, PVOID *base_io, SIZE_T *size_io, ULONG type, ULONG protect,
                             ULONG_PTR zero_bits, const MI_EXTENDED *extended)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    MI_EXTENDED none = {};
    const MI_EXTENDED *ext = extended ? extended : &none;
    ULONG_PTR base = (ULONG_PTR)*base_io;
    SIZE_T size = *size_io;

    if ((type & ~(ULONG)MI_ALLOCATION_TYPES) || !(type & (MEM_COMMIT | MEM_RESERVE | MEM_RESET | MEM_RESET_UNDO)))
        return STATUS_INVALID_PARAMETER;
    BOOLEAN reserve = (type & MEM_RESERVE) != 0, replace = (type & MEM_REPLACE_PLACEHOLDER) != 0;
    BOOLEAN reset = (type & (MEM_RESET | MEM_RESET_UNDO)) != 0;
    if (((type & MEM_RESET) && type != MEM_RESET) || ((type & MEM_RESET_UNDO) && type != MEM_RESET_UNDO))
        return STATUS_INVALID_PARAMETER;
    if ((type & MEM_WRITE_WATCH) && !reserve)
        return STATUS_INVALID_PARAMETER;
    if (replace && (!reserve || (type & ~(ULONG)(MEM_COMMIT | MEM_RESERVE | MEM_REPLACE_PLACEHOLDER | MEM_WRITE_WATCH))))
        return STATUS_INVALID_PARAMETER;
    if ((type & MEM_RESERVE_PLACEHOLDER) &&
        (!reserve || (type & ~(ULONG)(MEM_RESERVE | MEM_RESERVE_PLACEHOLDER | MEM_TOP_DOWN)) || protect != PAGE_NOACCESS))
        return STATUS_INVALID_PARAMETER;
    if (ext->Partition && !(type & MEM_LARGE_PAGES))
        return STATUS_INVALID_PARAMETER;
    if (ext->PhysicalHandle && !(type & MEM_PHYSICAL))
        return STATUS_INVALID_PARAMETER;
    if (ext->Attributes & ~0x5Full)
        return STATUS_INVALID_PARAMETER;
    ULONG paged_kind = (ULONG)ext->Attributes & (MEM_EXTENDED_PARAMETER_NONPAGED | MEM_EXTENDED_PARAMETER_NONPAGED_LARGE |
                                                  MEM_EXTENDED_PARAMETER_NONPAGED_HUGE);
    if (paged_kind & (paged_kind - 1))
        return STATUS_INVALID_PARAMETER;
    if (protect & PAGE_TARGETS_INVALID) {
        if (!(protect & 0xF0))
            return STATUS_INVALID_PARAMETER;
        protect &= ~(ULONG)PAGE_TARGETS_INVALID;
    }
    if ((ext->Attributes & MEM_EXTENDED_PARAMETER_EC_CODE) && !(protect & 0xF0))
        return STATUS_INVALID_PARAMETER;

    /* committing at no address reserves too. */
    if ((type & MEM_COMMIT) && !base) {
        type |= MEM_RESERVE;
        reserve = TRUE;
    }

    ULONG_PTR granularity = reserve && !replace ? MM_ALLOCATION_GRANULARITY : PAGE_SIZE;
    ULONG_PTR alignment = ext->Alignment;
    if (alignment) {
        if (alignment < granularity || (alignment & (alignment - 1)) || alignment >= 0x7FFFFFFF0000ull)
            return STATUS_INVALID_PARAMETER;
    } else {
        alignment = granularity;
    }
    if (size == 0)
        return STATUS_INVALID_PARAMETER;
    ULONG_PTR last = base + size - 1;
    if (last < base || last > MM_HIGHEST_USER_ADDRESS)
        return STATUS_INVALID_PARAMETER;
    BOOLEAN searching = reserve && !replace && base == 0;
    if (!searching && (ext->Lowest || ext->Highest || ext->Alignment))
        return STATUS_INVALID_PARAMETER;
    ULONG_PTR start, end, lowest = ext->Lowest, highest = ext->Highest;
    if (reset) {
        start = (base + PAGE_SIZE - 1) & ~(ULONG_PTR)(PAGE_SIZE - 1);
        end = (base + size) & ~(ULONG_PTR)(PAGE_SIZE - 1);
        if (start >= end)
            return STATUS_CONFLICTING_ADDRESSES;
    } else if (replace) {
        if ((base | size) & (PAGE_SIZE - 1))
            return STATUS_INVALID_PARAMETER;
        start = base;
        end = base + size;
    } else if (reserve) {
        start = base & ~(MM_ALLOCATION_GRANULARITY - 1);
        end = ROUND_TO_PAGES(base + size);
    } else {
        start = base & ~(ULONG_PTR)(PAGE_SIZE - 1);
        end = ROUND_TO_PAGES(base + size);
    }
    SIZE_T bytes = end - start;
    if (searching) {
        ULONG_PTR limit = as->AllocationLimit && lowest < as->AllocationLimit ? as->AllocationLimit - 1
                                                                                : MM_HIGHEST_USER_ADDRESS;
        if (limit > MM_HIGHEST_USER_ADDRESS)
            limit = MM_HIGHEST_USER_ADDRESS;
        if (zero_bits) {
            NTSTATUS status = MiZeroBitsHighest(zero_bits, &limit);
            if (!NT_SUCCESS(status))
                return status;
        }
        if (highest) {
            if (highest > MM_HIGHEST_USER_ADDRESS || ((highest + 1) & (PAGE_SIZE - 1)))
                return STATUS_INVALID_PARAMETER;
            if (zero_bits && highest > limit)
                highest = limit;
        } else {
            highest = limit;
        }
        if (lowest & (alignment - 1))
            return STATUS_INVALID_PARAMETER;
        if (lowest >= highest || highest - lowest + 1 < bytes)
            return STATUS_INVALID_PARAMETER;
    }
    if (!MiProtectionIsValid(protect))
        return STATUS_INVALID_PAGE_PROTECTION;
    if (type & (MEM_LARGE_PAGES | MEM_PHYSICAL))
        return STATUS_PRIVILEGE_NOT_HELD;
    if ((type & MEM_ROTATE) || paged_kind)
        return STATUS_NOT_SUPPORTED;
    if (ext->Partition && ext->Partition != (HANDLE)(LONG_PTR)-3)
        return STATUS_INVALID_HANDLE;

    NTSTATUS status = STATUS_SUCCESS;
    MiLockAddressSpace(as);
    if (!as->Root) {
        status = STATUS_PROCESS_IS_TERMINATING;
    } else if (reserve) {
        BOOLEAN commit = (type & MEM_COMMIT) != 0;
        BOOLEAN placeholder = (type & MEM_RESERVE_PLACEHOLDER) != 0;
        PMMVAD old = nullptr;
        if (replace) {
            old = find_placeholder(as, start, end);
            if (!old)
                status = STATUS_CONFLICTING_ADDRESSES;
        } else if (searching) {
            status = MiFindFreeRangeEx(as, bytes, alignment, lowest, highest, (type & MEM_TOP_DOWN) != 0, &start);
            end = start + bytes;
        } else if (!MiRangeIsFree(as, start, end)) {
            status = STATUS_CONFLICTING_ADDRESSES;
        }
        PMMVAD vad = nullptr;
        if (NT_SUCCESS(status)) {
            vad = vad_create(start, end, MiVadPrivate, placeholder ? PAGE_NOACCESS : protect,
                             (placeholder ? MM_VAD_PLACEHOLDER : 0) | (replace ? MM_VAD_REPLACED : 0) |
                                 ((type & MEM_WRITE_WATCH) ? MM_VAD_WRITE_WATCH : 0));
            if (!vad)
                status = STATUS_INSUFFICIENT_RESOURCES;
        }
        if (NT_SUCCESS(status) && commit)
            status = commit_range(as, vad, start, end, protect);
        if (NT_SUCCESS(status)) {
            if (old) {
                MiSwapVad(as, old, vad);
                ExFreePool(old);
            } else {
                status = MiInsertVad(as, vad);
                if (!NT_SUCCESS(status) && commit)
                    return_commit(as, release_pages(as, start, end));
            }
        }
        if (!NT_SUCCESS(status) && vad)
            ExFreePool(vad);
    } else {
        PMMVAD vad = MiFindVad(as, start);
        if (!vad || end > vad->EndVa ||
            (vad->Flags & (MM_VAD_PLACEHOLDER | MM_VAD_SHADOW_BACKING)) ||
            vad->Type == MiVadShared || vad->Type == MiVadImage)
            status = STATUS_CONFLICTING_ADDRESSES;
        else if (reset && vad->Type == MiVadMapped && vad->Section && !vad->Section->File &&
                 !(vad->Section->Flags & (SEC_IMAGE | MI_SECTION_PHYSICAL))) {
            /* windows takes the hint on a pagefile backed view. other views share the pages, so they stay. */
        } else if (reset && vad->Type != MiVadPrivate)
            status = STATUS_SECTION_PROTECTION;
        else if (type & MEM_RESET)
            reset_range(as, start, end);
        else if (type & MEM_COMMIT) {
            status = view_protection_allowed(vad, protect);
            if (NT_SUCCESS(status))
                status = commit_range(as, vad, start, end, protect);
        }
    }
    MiUnlockAddressSpace(as);
    if (NT_SUCCESS(status)) {
        *base_io = (PVOID)start;
        *size_io = end - start;
    }
    return status;
}

NTSTATUS MiAllocateVirtual(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG type, ULONG protect)
{
    return MiAllocateVirtualEx(process, base, size, type, protect, 0, nullptr);
}

static NTSTATUS allocate_thread_memory(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG type, ULONG protect,
                                       ULONG_PTR alignment)
{
    MI_EXTENDED ext = {.Lowest = process->AddressSpace.StackBase, .Alignment = alignment};
    if (!ext.Lowest)
        type |= MEM_TOP_DOWN;
    else if (alignment)
        ext.Lowest = (ext.Lowest + alignment - 1) & ~(alignment - 1);
    return MiAllocateVirtualEx(process, base, size, type, protect, 0, &ext);
}

/* a stack, or the memory of a peb and tebs: from the base the process has for them, see MiRandomizeAddressSpace, or else from the top. */
NTSTATUS MiAllocateThreadMemory(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG type, ULONG protect)
{
    return allocate_thread_memory(process, base, size, type, protect, 0);
}

/*
 * where windows 11 keeps the peb and the tebs of a 64-bit process: in one reservation of 2
 * MiB, on a 2 MiB boundary, found like a stack is. the peb is one page of it, drawn anywhere in it, and the teb of the
 * first thread is the two pages that follow. each later teb takes the next two pages, and the pages of a thread that
 * ended are given back but only taken again once the search has gone round the reservation. a process with more threads
 * than one reservation holds, 255 or so, gets another, started at a page drawn in it too.
 */
#define MI_TEB_REGION_SIZE 0x200000ull
#define MI_TEB_REGION_PAGES (MI_TEB_REGION_SIZE >> PAGE_SHIFT)

typedef struct _MI_TEB_REGION {
    struct _MI_TEB_REGION *Next;
    ULONG_PTR Base;
    ULONG Hint; /* the page a search starts at. */
    ULONG64 Used[MI_TEB_REGION_PAGES / 64];
} MI_TEB_REGION;

static BOOLEAN teb_pages_free(const MI_TEB_REGION *region, ULONG first, ULONG pages)
{
    if (first + pages > MI_TEB_REGION_PAGES)
        return FALSE;
    for (ULONG i = first; i < first + pages; i++)
        if (region->Used[i / 64] & (1ull << (i % 64)))
            return FALSE;
    return TRUE;
}

static void teb_pages_mark(MI_TEB_REGION *region, ULONG first, ULONG pages, BOOLEAN used)
{
    for (ULONG i = first; i < first + pages; i++) {
        if (used)
            region->Used[i / 64] |= 1ull << (i % 64);
        else
            region->Used[i / 64] &= ~(1ull << (i % 64));
    }
}

/* the first free run at or after the hint, then from the start of the reservation. */
static BOOLEAN teb_pages_find(const MI_TEB_REGION *region, ULONG pages, ULONG *out)
{
    for (ULONG n = 0; n < MI_TEB_REGION_PAGES; n++) {
        ULONG first = (region->Hint + n) % MI_TEB_REGION_PAGES;
        if (teb_pages_free(region, first, pages)) {
            *out = first;
            return TRUE;
        }
    }
    return FALSE;
}

NTSTATUS MiAllocatePebOrTeb(PEPROCESS process, SIZE_T size, BOOLEAN peb, PVOID *out)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    ULONG pages = (ULONG)BYTES_TO_PAGES(size), first = 0;
    NTSTATUS status = STATUS_SUCCESS;
    ExAcquireFastMutex(&as->TebLock);
    MI_TEB_REGION *region = as->TebRegions;
    while (region && !teb_pages_find(region, pages, &first))
        region = region->Next;
    if (!region) {
        region = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*region), KI_TAG('M', 'm', 'T', 'r'));
        PVOID base = nullptr;
        SIZE_T reserve = MI_TEB_REGION_SIZE;
        status = region ? allocate_thread_memory(process, &base, &reserve, MEM_RESERVE, PAGE_READWRITE, MI_TEB_REGION_SIZE)
                        : STATUS_INSUFFICIENT_RESOURCES;
        if (!NT_SUCCESS(status)) {
            if (region)
                ExFreePool(region);
            ExReleaseFastMutex(&as->TebLock);
            return status;
        }
        region->Base = (ULONG_PTR)base;
        /* a reservation starts at a page drawn in it, and the peb leaves room behind it for the teb of the first thread. */
        first = (ULONG)(MiRandom() % (MI_TEB_REGION_PAGES - pages - (peb ? BYTES_TO_PAGES(MIME_TEB_SIZE) : 0) + 1));
        MI_TEB_REGION **link = &as->TebRegions;
        while (*link)
            link = &(*link)->Next;
        *link = region;
    }
    PVOID at = (PVOID)(region->Base + ((ULONG_PTR)first << PAGE_SHIFT));
    SIZE_T commit = (SIZE_T)pages << PAGE_SHIFT;
    status = MiAllocateVirtual(process, &at, &commit, MEM_COMMIT, PAGE_READWRITE);
    if (NT_SUCCESS(status)) {
        teb_pages_mark(region, first, pages, TRUE);
        region->Hint = (first + pages) % MI_TEB_REGION_PAGES;
        *out = at;
    }
    ExReleaseFastMutex(&as->TebLock);
    return status;
}

/* gives the pages of a teb back. false when the teb is not one of MiAllocatePebOrTeb. */
BOOLEAN MiFreeTeb(PEPROCESS process, PVOID teb, SIZE_T size)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    ULONG_PTR va = (ULONG_PTR)teb;
    ExAcquireFastMutex(&as->TebLock);
    MI_TEB_REGION *region = as->TebRegions;
    while (region && (va < region->Base || va >= region->Base + MI_TEB_REGION_SIZE))
        region = region->Next;
    if (region) {
        PVOID at = teb;
        SIZE_T bytes = ROUND_TO_PAGES(size);
        MiFreeVirtual(process, &at, &bytes, MEM_DECOMMIT);
        teb_pages_mark(region, (ULONG)((va - region->Base) >> PAGE_SHIFT), (ULONG)BYTES_TO_PAGES(size), FALSE);
    }
    ExReleaseFastMutex(&as->TebLock);
    return region != nullptr;
}

/* ----------------------------------------------------------------- freeing */

static NTSTATUS free_in_vad(PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR start, ULONG_PTR end, ULONG type,
                            BOOLEAN preserve)
{
    if (vad->Type != MiVadPrivate)
        return STATUS_UNABLE_TO_DELETE_SECTION;
    if (preserve) {
        BOOLEAN whole = start == vad->StartVa && end == vad->EndVa;
        if (!(vad->Flags & (MM_VAD_PLACEHOLDER | MM_VAD_REPLACED)) || ((vad->Flags & MM_VAD_PLACEHOLDER) && whole))
            return STATUS_CONFLICTING_ADDRESSES;
    }
    if (type & MEM_RELEASE)
        return release_vad_range(as, vad, start, end, preserve);
    if (vad->Flags & MM_VAD_PLACEHOLDER)
        return STATUS_MEMORY_NOT_ALLOCATED;
    return_commit(as, release_pages(as, start, end));
    return STATUS_SUCCESS;
}

NTSTATUS MiFreeVirtual(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG type)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    BOOLEAN preserve = (type & MEM_PRESERVE_PLACEHOLDER) != 0, coalesce = (type & MEM_COALESCE_PLACEHOLDERS) != 0;
    type &= ~(ULONG)(MEM_PRESERVE_PLACEHOLDER | MEM_COALESCE_PLACEHOLDERS);
    ULONG_PTR start = (ULONG_PTR)*base & ~(ULONG_PTR)(PAGE_SIZE - 1);
    ULONG_PTR end = *size ? (((ULONG_PTR)*base + *size - 1) | (PAGE_SIZE - 1)) + 1 : 0;
    NTSTATUS status;
    MiLockAddressSpace(as);
    PMMVAD vad = coalesce ? nullptr : MiFindVad(as, start);
    if (coalesce) {
        status = coalesce_placeholders(as, start, end);
    } else if (!vad) {
        status = STATUS_MEMORY_NOT_ALLOCATED;
    } else if (!*size && start != vad->StartVa) {
        /* a zero size frees the rest of the allocation, so it must start at the base. */
        status = STATUS_FREE_VM_NOT_AT_BASE;
    } else if (*size && end > vad->EndVa) {
        status = STATUS_UNABLE_TO_FREE_VM;
    } else {
        if (!*size)
            end = vad->EndVa;
        status = MiCheckSecuredDelete(process, start, end);
        if (NT_SUCCESS(status))
            status = free_in_vad(as, vad, start, end, type, preserve);
    }
    MiUnlockAddressSpace(as);
    if (NT_SUCCESS(status)) {
        *base = (PVOID)start;
        *size = end - start;
    }
    return status;
}

/* ----------------------------------------------------------------- protection */

NTSTATUS MiProtectVirtual(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG protect, PULONG old)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    if (!MiProtectionIsValid(protect))
        return STATUS_INVALID_PAGE_PROTECTION;
    ULONG_PTR start = (ULONG_PTR)*base & ~(ULONG_PTR)(PAGE_SIZE - 1);
    ULONG_PTR end = ROUND_TO_PAGES((ULONG_PTR)*base + *size);
    MiLockAddressSpace(as);
    PMMVAD vad = MiFindVad(as, start);
    if (!vad || end > vad->EndVa || vad->Type == MiVadShared) {
        MiUnlockAddressSpace(as);
        return STATUS_CONFLICTING_ADDRESSES;
    }
    if (vad->Flags & MM_VAD_PLACEHOLDER) {
        /* a placeholder holds no pages, so only its current protection can be asked for. */
        MiUnlockAddressSpace(as);
        if (protect != PAGE_NOACCESS)
            return STATUS_CONFLICTING_ADDRESSES;
        if (old)
            *old = PAGE_NOACCESS;
        *base = (PVOID)start;
        *size = end - start;
        return STATUS_SUCCESS;
    }
    /* a view takes no cache attribute, and of the rest only what its own protection allows. */
    NTSTATUS allowed = vad->Type != MiVadPrivate && (protect & (PAGE_NOCACHE | PAGE_WRITECOMBINE))
                           ? STATUS_INVALID_PARAMETER_4
                           : view_protection_allowed(vad, protect);
    if (!NT_SUCCESS(allowed)) {
        MiUnlockAddressSpace(as);
        return allowed;
    }
    if (end - start == PAGE_SIZE) {
        PTE_CURSOR c = {as->Root, start, end};
        ULONG_PTR va;
        SIZE_T count;
        ULONG64 *pte = cursor_next(&c, &va, &count);
        ULONG64 e = (pte && va == start && count == 1) ? *pte : 0;
        if (!pte_committed(e)) {
            MiUnlockAddressSpace(as);
            return STATUS_NOT_COMMITTED;
        }
        NTSTATUS secured = MiCheckSecuredProtect(process, as, start, end, protect);
        if (!NT_SUCCESS(secured)) {
            MiUnlockAddressSpace(as);
            return secured;
        }
        ULONG first_old = MiPteToProtect(e);
        BOOLEAN watch = (vad->Flags & MM_VAD_WRITE_WATCH) != 0;
        ULONG64 nv = reprotect_pte(e, protect, watch, vad);
        if (nv != e) {
#ifdef __x86_64__
            if (e & MM_PTE_VALID) {
                if (!(nv & MM_PTE_VALID) ||
                    (nv & MM_PTE_ADDR_MASK) != (e & MM_PTE_ADDR_MASK))
                    MiForgetLeafPfn(e, start);
                *pte = nv;
                if (MiPteNeedsShootdown(e, nv))
                    MiFlushTlbAddressSpaceRange(as, start, 1);
                else
                    MiFlushTlbLocalAddressSpaceRange(as, start, 1);
            }
            else {
                *pte = nv;
            }
#else
            if ((e & MM_PTE_VALID) &&
                (!(nv & MM_PTE_VALID) ||
                 (nv & MM_PTE_ADDR_MASK) != (e & MM_PTE_ADDR_MASK)))
                MiForgetLeafPfn(e, start);
            *pte = nv;
            if (e & MM_PTE_VALID)
                MiFlushTlbAddressSpaceRange(as, start, 1);
#endif
        }
        MiUnlockAddressSpace(as);
        if (old)
            *old = first_old;
        *base = (PVOID)start;
        *size = PAGE_SIZE;
        return STATUS_SUCCESS;
    }
    /* every page must be committed before any is changed. */
    if (count_committed(as, start, end) != (end - start) >> PAGE_SHIFT) {
        MiUnlockAddressSpace(as);
        return STATUS_NOT_COMMITTED;
    }
    NTSTATUS secured = MiCheckSecuredProtect(process, as, start, end, protect);
    if (!NT_SUCCESS(secured)) {
        MiUnlockAddressSpace(as);
        return secured;
    }
    ULONG first_old = MiPteToProtect(MiReadPte(as->Root, start));
    apply_protection(as, vad, start, end, protect);
    MiUnlockAddressSpace(as);
    if (old)
        *old = first_old;
    *base = (PVOID)start;
    *size = end - start;
    return STATUS_SUCCESS;
}

/* ----------------------------------------------------------------- query */

/*
 * the region of a page, for a caller that keeps the vads and the tables as they are. the region is followed over at most
 * budget table entries, and FALSE tells it is longer.
 */
static BOOLEAN query_region(PMMADDRESS_SPACE as, ULONG_PTR va, PMEMORY_BASIC_INFORMATION info, SIZE_T budget)
{
    memset(info, 0, sizeof(*info));
    PMMVAD vad = MiFindVad(as, va);
    if (!vad || (vad->Flags & MM_VAD_SHADOW_BACKING)) {
        ULONG i = vad_lower_bound(as, va);
        while (i < as->VadCount && (as->Vads[i]->Flags & MM_VAD_SHADOW_BACKING))
            i++;
        ULONG_PTR next = i < as->VadCount ? as->Spans[i].Start : MM_HIGHEST_USER_ADDRESS + 1;
        info->BaseAddress = (PVOID)va;
        info->RegionSize = next - va;
        info->State = MEM_FREE;
        info->Protect = PAGE_NOACCESS;
        return TRUE;
    }
    ULONG64 pte = MiReadPte(as->Root, va);
    BOOLEAN committed = pte_committed(pte);
    ULONG prot = committed ? MiPteToProtect(pte) : 0;
    ULONG_PTR end = va + PAGE_SIZE, limit = vad->EndVa;
    /* the region extends while pages match the first one's state and protection. */
    PTE_CURSOR c = {as->Root, end, limit, TRUE};
    SIZE_T count;
    ULONG_PTR run_va;
    BOOLEAN stopped = FALSE;
    for (ULONG64 *p; !stopped && (p = cursor_next(&c, &run_va, &count));) {
        if (run_va > end) {
            /* a stretch with no table is uncommitted. */
            if (committed)
                break;
            end = run_va;
        }
        if (count > budget)
            return FALSE;
        budget -= count;
        for (SIZE_T i = 0; i < count; i++) {
            ULONG64 e = __atomic_load_n(&p[i], __ATOMIC_RELAXED);
            if (pte_committed(e) != committed || (committed && MiPteToProtect(e) != prot)) {
                stopped = TRUE;
                break;
            }
            end = run_va + ((i + 1) << PAGE_SHIFT);
        }
    }
    if (!stopped && !committed && end < limit && c.va >= limit)
        end = limit;
    info->BaseAddress = (PVOID)va;
    info->AllocationBase = (PVOID)vad->StartVa;
    info->AllocationProtect = vad->InitialProtect;
    info->RegionSize = end - va;
    info->State = committed ? MEM_COMMIT : MEM_RESERVE;
    info->Protect = prot;
    if (committed && prot != PAGE_NOACCESS && vad->Section && (vad->Section->Flags & MI_SECTION_WRITE_COMBINE))
        info->Protect |= PAGE_WRITECOMBINE;
    /* windows reports the shared user data page and the hypervisor's as private memory. */
    BOOLEAN system_page = vad->StartVa == MIME_USER_KUSER_SHARED || vad->StartVa == MIME_HYPERVISOR_SHARED_PAGE_VA;
    info->Type = vad->Type == MiVadImage ? MEM_IMAGE : vad->Type == MiVadPrivate || system_page ? MEM_PRIVATE : MEM_MAPPED;
    return TRUE;
}

NTSTATUS MiQueryVirtual(PEPROCESS process, PVOID base, PMEMORY_BASIC_INFORMATION info)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    ULONG_PTR va = (ULONG_PTR)base & ~(ULONG_PTR)(PAGE_SIZE - 1);
    if (va > MM_HIGHEST_USER_ADDRESS)
        return STATUS_INVALID_PARAMETER;
    MiLockAddressSpace(as);
    BOOLEAN deleted = !as->Root;
    if (!deleted)
        query_region(as, va, info, (SIZE_T)-1);
    MiUnlockAddressSpace(as);
    return deleted ? STATUS_PROCESS_IS_TERMINATING : STATUS_SUCCESS;
}

/*
 * a writable page of an image is copy on write until its first write, as windows reports it. a first touch that
 * writes takes the private copy at once rather than fault a second time.
 */
static ULONG image_touch_protect(PMMVAD vad, ULONG protect, BOOLEAN write)
{
    if (!write || vad->Type != MiVadImage ||
        (vad->Flags & MM_VAD_GENUINE_SHADOW))
        return protect;
    if ((protect & 0xFF) == PAGE_WRITECOPY)
        return (protect & ~0xFFu) | PAGE_READWRITE;
    if ((protect & 0xFF) == PAGE_EXECUTE_WRITECOPY)
        return (protect & ~0xFFu) | PAGE_EXECUTE_READWRITE;
    return protect;
}

/* maps the prototype page, a relocated one, or a private copy. */
static BOOLEAN section_fault(PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR page, ULONG64 *pte, ULONG protect)
{
    ULONG64 pa;
    BOOLEAN shared;
    if (!MiSectionFaultPage(vad, page, protect, &pa, &shared))
        return FALSE;
    if (!shared) {
        as->CommittedPages++;
        MiAddResident(1);
        MiRecordLeafPfn(pa, page, pte);
    }
    *pte = pa | MiSectionPteAttrs(vad->Section, protect, pa, shared) | MM_PTE_VALID | MM_PTE_PAGE;
    KiDataSyncBarrier();
    KiInstructionBarrier();
    return TRUE;
}

static BOOLEAN map_zero_page(PMMADDRESS_SPACE as, ULONG_PTR va, ULONG64 *pte, ULONG64 v, BOOLEAN clean)
{
    ULONG protect = (ULONG)((v & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
    ULONG64 pa = MmAllocatePage();
    if (!pa)
        return FALSE;
    ULONG64 attrs = MiProtectToPte(protect, TRUE) & ~MM_PTE_SW_COW;
    if (protect & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY))
        attrs = MI_PTE_SET_RW(attrs);
    /* an unwritten page of a write watched allocation stays read-only until written. */
    if (clean && (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
        attrs = MI_PTE_SET_RO(attrs) | MM_PTE_SW_WATCH;
    MiRecordLeafPfn(pa, va, pte);
    *pte = pa | attrs | MM_PTE_VALID | MM_PTE_PAGE;
    MiAddResident(1);
    if (++as->CommittedPages > as->PeakCommittedPages)
        as->PeakCommittedPages = as->CommittedPages;
    return TRUE;
}

/*
 * a demand zero fault also maps the other committed pages of its 16 KiB window: the host backs that
 * whole host page anyway, so this saves faults at no extra host memory. a fault continuing where a
 * recent window ended gets a 64 KiB window instead.
 */
#define FAULT_WINDOW (16 * 1024)
#define FAULT_WINDOW_SEQUENTIAL (512 * 1024)

static BOOLEAN demand_zero(PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR page, ULONG64 *pte, ULONG64 v, BOOLEAN write)
{
    BOOLEAN watch = (vad->Flags & MM_VAD_WRITE_WATCH) != 0;
    if (!map_zero_page(as, page, pte, v, watch && !write))
        return FALSE;
    /* a touch right where a recent window ended continues a sequential stream. */
    ULONG stream = (ULONG)-1;
    for (ULONG i = 0; i < MM_FAULT_STREAMS; i++)
        if (as->LastFaultEnd[i] && page >= as->LastFaultEnd[i] && page < as->LastFaultEnd[i] + FAULT_WINDOW)
            stream = i;
    ULONG_PTR size = stream != (ULONG)-1 ? FAULT_WINDOW_SEQUENTIAL : FAULT_WINDOW;
    ULONG_PTR start = page & ~(size - 1), end = start + size;
    if (start < vad->StartVa)
        start = vad->StartVa;
    if (end > vad->EndVa)
        end = vad->EndVa;
    /* the window lies within one table, so its ptes are contiguous. */
    ULONG64 *first = pte - ((page - start) >> PAGE_SHIFT);
    for (ULONG_PTR va = start; va < end; va += PAGE_SIZE) {
        ULONG64 *p = first + ((va - start) >> PAGE_SHIFT), w = *p;
        ULONG protect = (ULONG)((w & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
        if (va == page || (w & MM_PTE_VALID) || !(w & MM_SWPTE_COMMITTED) || (w & MM_SWPTE_SECTION) ||
            (protect & 0xFF) == PAGE_NOACCESS || (protect & PAGE_GUARD))
            continue;
        if (!map_zero_page(as, va, p, w, watch))
            break;
    }
    if (stream == (ULONG)-1)
        stream = as->NextFaultStream++ % MM_FAULT_STREAMS;
    as->LastFaultEnd[stream] = end;
    KiDataSyncBarrier();
    KiInstructionBarrier();
    return TRUE;
}

#define SECTION_FAULT_PAGES 64
#define SECTION_FAULT_WINDOW (SECTION_FAULT_PAGES * PAGE_SIZE)

/* Keep short, sparse writes on demand. A run of committed anonymous pages
 * usually means a producer is filling a shared buffer. */
static void prepare_section_write(PMMVAD vad, ULONG_PTR page, ULONG64 *pte,
                                  ULONG_PTR end)
{
  const ULONG history = 8;
  PSECTION s = vad->Section;
  if (vad->Type != MiVadMapped || s->Flags != SEC_COMMIT || s->File ||
      s->SourcePa || !s->Pages || page - vad->StartVa < history * PAGE_SIZE ||
      __atomic_load_n(&s->Redirect, __ATOMIC_ACQUIRE))
    return;

  ULONG64 index = (vad->SectionOffset + page - vad->StartVa) >> PAGE_SHIFT;
  for (ULONG i = 1; i <= history; i++) {
    if (!__atomic_load_n(&s->Pages[index - i], __ATOMIC_ACQUIRE))
      return;
  }

  ULONG64 vacant = MiSectionSwPte(PAGE_READWRITE);
  ULONG count = 0;
  for (ULONG i = 1; i < (end - page) >> PAGE_SHIFT; i++) {
    if (index + i >= s->PageCount ||
        __atomic_load_n(pte + i, __ATOMIC_RELAXED) != vacant ||
        __atomic_load_n(&s->Pages[index + i], __ATOMIC_ACQUIRE))
      break;
    count++;
  }
  if (!count || MmGetAvailablePages() <= MmGetTotalPages() / 16 ||
      __atomic_load_n(&HalSharedPage->memory_pressure, __ATOMIC_ACQUIRE) !=
        MIME_MEMORY_NORMAL)
    return;

  ULONG64 pages[SECTION_FAULT_PAGES];
  ULONG got = MmAllocateZeroedPages(count, pages, TRUE);
  ULONG unused = 0;
  /* Other views can fault the same pages while we zero the batch. */
  for (ULONG i = 0; i < got; i++) {
    ULONG64 empty = 0;
    if (!__atomic_compare_exchange_n(&s->Pages[index + 1 + i], &empty,
                                     pages[i], FALSE, __ATOMIC_RELEASE,
                                     __ATOMIC_RELAXED))
      pages[unused++] = pages[i];
  }
  if (unused)
    MmFreeZeroedPagesQuiet(pages, unused);
}

static BOOLEAN fast_section_fault(
  PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR page, ULONG64 *pte,
  ULONG64 v, ULONG protect, BOOLEAN write
)
{
    PSECTION section = vad->Section;
    ULONG64 pa;
    BOOLEAN shared;
    if (!MiSectionFaultPage(vad, page, protect, &pa, &shared))
        return FALSE;
    ULONG64 entry = pa | MiSectionPteAttrs(section, protect, pa, shared) | MM_PTE_VALID | MM_PTE_PAGE;
    if (!__atomic_compare_exchange_n(pte, &v, entry, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
        /* another processor mapped the page first. */
        if (!shared)
            MmFreePagesQuiet(&pa, 1);
        return TRUE;
    }
    if (!shared) {
        MiRecordLeafPfn(pa, page, pte);
        SIZE_T now = __atomic_add_fetch(&as->CommittedPages, 1, __ATOMIC_RELAXED);
        SIZE_T peak = __atomic_load_n(&as->PeakCommittedPages, __ATOMIC_RELAXED);
        while (now > peak && !__atomic_compare_exchange_n(&as->PeakCommittedPages, &peak, now, FALSE,
                                                          __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            ;
    }
    __atomic_add_fetch(&as->PageFaults, 1, __ATOMIC_RELAXED);

    ULONG_PTR start = page & ~(ULONG_PTR)(SECTION_FAULT_WINDOW - 1), end = start + SECTION_FAULT_WINDOW;
    if (start < vad->StartVa)
        start = vad->StartVa;
    if (end > vad->EndVa)
        end = vad->EndVa;
    if (write && protect == PAGE_READWRITE)
      prepare_section_write(vad, page, pte, end);
    ULONG64 *first = pte - ((page - start) >> PAGE_SHIFT);
    for (ULONG_PTR va = start; va < end; va += PAGE_SIZE) {
        ULONG64 *p = first + ((va - start) >> PAGE_SHIFT), w = __atomic_load_n(p, __ATOMIC_RELAXED);
        ULONG wp = (ULONG)((w & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
        if (va == page || (w & MM_PTE_VALID) || !(w & MM_SWPTE_COMMITTED) || !(w & MM_SWPTE_SECTION) ||
            (wp & 0xFF) == PAGE_NOACCESS || (wp & PAGE_GUARD))
            continue;
        /* an unwritten writable image page waits for its own touch, which may well be a write. */
        if (vad->Type == MiVadImage && (wp & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)))
            continue;
        ULONG64 ready = MiSectionReadyPage(vad, (vad->SectionOffset + (va - vad->StartVa)) >> PAGE_SHIFT, wp);
        if (!ready)
            continue;
        ULONG64 neighbour = ready | MiSectionPteAttrs(section, wp, ready, TRUE) | MM_PTE_VALID | MM_PTE_PAGE;
        __atomic_compare_exchange_n(p, &w, neighbour, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    }
    return TRUE;
}

static void count_mapped(PMMADDRESS_SPACE as, ULONG mapped)
{
  __atomic_add_fetch(&as->PageFaults, 1, __ATOMIC_RELAXED);
  if (!mapped)
    return;
  MiAddResident(mapped);
  SIZE_T now =
    __atomic_add_fetch(&as->CommittedPages, mapped, __ATOMIC_RELAXED);
  SIZE_T peak = __atomic_load_n(&as->PeakCommittedPages, __ATOMIC_RELAXED);
  while (now > peak &&
         !__atomic_compare_exchange_n(&as->PeakCommittedPages, &peak, now,
                                      FALSE, __ATOMIC_RELAXED,
                                      __ATOMIC_RELAXED))
    ;
}

#ifdef __x86_64__
/*
 * a sequential stream gets a 2 MiB range that nobody touched yet as one large
 * page. the table of its small pages is filled in first, see MiLargePageTable.
 */
static BOOLEAN large_fault(PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR page,
                           ULONG64 *pte, ULONG64 v, BOOLEAN write)
{
  const ULONG pages = MM_TABLE_SPAN >> PAGE_SHIFT;
  ULONG_PTR start = page & ~(MM_TABLE_SPAN - 1);
  if (vad->Type != MiVadPrivate || (vad->Flags & MM_VAD_WRITE_WATCH) ||
      v != sw_pte(PAGE_READWRITE) || start < vad->StartVa ||
      vad->EndVa - start < MM_TABLE_SPAN)
    return FALSE;

  ULONG64 *first = pte - ((page - start) >> PAGE_SHIFT);
  for (ULONG i = 0; i < pages; i++) {
    if (__atomic_load_n(&first[i], __ATOMIC_RELAXED) != v)
      return FALSE;
  }

  ULONG64 pa = MmTryAllocateLargePage(write);
  if (!pa)
    return FALSE;

  ULONG64 attrs = MiProtectToPte(PAGE_READWRITE, TRUE);
  ULONG mapped = 0;
  for (ULONG i = 0; i < pages; i++) {
    ULONG64 expected = v;
    ULONG64 small = pa + ((ULONG64)i << PAGE_SHIFT);
    if (__atomic_compare_exchange_n(&first[i], &expected,
                                    small | attrs | MM_PTE_VALID, FALSE,
                                    __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
      MiRecordLeafPfn(small, start + ((ULONG_PTR)i << PAGE_SHIFT), &first[i]);
      mapped++;
    }
    else {
      MmFreeZeroedPagesQuiet(&small, 1);
    }
  }
  MmAdoptSpan(first, pa);
  if (mapped == pages)
    MiMakeLargePage(as->Root, start, pa, attrs);
  count_mapped(as, mapped);
  return TRUE;
}
#endif

#ifdef __x86_64__
/*
 * the block a page of a range nobody touched yet comes from, see MmReserveSpan.
 * whoever commits all of a range will likely use it, and a heap that filled the
 * range before goes on here. others may use little of it, and the host backs a
 * block whole at the first touch.
 */
static ULONG64 span_block(PMMADDRESS_SPACE as, ULONG_PTR page,
                          const ULONG64 *pte, ULONG64 v)
{
  const ULONG pages = MM_TABLE_SPAN >> PAGE_SHIFT;
  const ULONG64 *table = pte - pt_index(page, 3);
  BOOLEAN fresh;
  ULONG64 block = MmSpanBlock(table, &fresh);
  if (!fresh)
    return block;

  ULONG committed = 0, filled = 0;
  BOOLEAN touched = FALSE;
  for (ULONG i = 0; i < pages && !touched; i++) {
    ULONG64 e = __atomic_load_n(&table[i], __ATOMIC_RELAXED);
    touched = (e & MM_PTE_VALID) != 0;
    committed += e == v;
  }
  if (!touched && committed < pages && page >= MM_TABLE_SPAN) {
    const ULONG64 *before = MiFindPte(
      as->Root, (page & ~(MM_TABLE_SPAN - 1)) - MM_TABLE_SPAN);
    for (ULONG i = 0; before && i < pages; i++)
      filled += __atomic_load_n(&before[i], __ATOMIC_RELAXED) & MM_PTE_VALID;
  }
  if (!touched && (committed == pages || filled >= pages / 2))
    return MmReserveSpan(table);
  MmRefuseSpan(table);
  return MmSpanBlock(table, nullptr);
}
#endif

/*
 * demand zero fault of a committed private page, without the kernel lock. it runs with interrupts off
 * from the start of the trap, as a reader of the address space gate: the lock holder sets the writer
 * bit and waits for readers to leave before changing a vad or a table, and a reader that sees the bit
 * gives up and takes the slow path. ptes go from absent to present with a compare and swap, which is all
 * concurrent faults on a table need, and only the allocator's lock is waited on. FALSE leaves the fault
 * to MmAccessFault, whatever the reason.
 */
static BOOLEAN fast_fault(PMMADDRESS_SPACE as, ULONG_PTR page, BOOLEAN write, BOOLEAN execute)
{
    PMMVAD vad = MiFindVad(as, page);
    if (!vad || (vad->Flags & MM_VAD_PLACEHOLDER))
        return FALSE;
    ULONG64 *pte = MiFindPte(as->Root, page);
    if (!pte)
        return FALSE;
    ULONG64 v = __atomic_load_n(pte, __ATOMIC_RELAXED);
    if (v & MM_PTE_VALID) {
#ifdef __x86_64__
      if (write && (v & MM_PTE_SW_WATCH) && MI_PTE_IS_USER(v) &&
          !(v & (MM_PTE_SW_COW | MM_PTE_SW_CODE)) &&
          (!execute || MI_PTE_USER_EXEC(v))) {
        ULONG64 nv = MI_PTE_SET_RW(v & ~MM_PTE_SW_WATCH);
        __atomic_compare_exchange_n(pte, &v, nv, FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_RELAXED);
        MiInvalidateLocalPage(page);
        __atomic_add_fetch(&as->PageFaults, 1, __ATOMIC_RELAXED);
        return TRUE;
      }
      if (!MI_PTE_IS_USER(v) && (v & MM_PTE_SW_TRIMMED)) {
        ULONG64 nv = MI_PTE_SET_USER(v & ~MM_PTE_SW_TRIMMED);
        if (write && (nv & MM_PTE_SW_WATCH) &&
            !(nv & (MM_PTE_SW_COW | MM_PTE_SW_CODE))) {
          nv = MI_PTE_SET_RW(nv & ~MM_PTE_SW_WATCH);
        }
        if ((!write || !MI_PTE_IS_RO(nv)) &&
            (!execute || MI_PTE_USER_EXEC(nv))) {
          __atomic_compare_exchange_n(pte, &v, nv, FALSE, __ATOMIC_ACQ_REL,
                                      __ATOMIC_RELAXED);
          MiInvalidateLocalPage(page);
          __atomic_add_fetch(&as->PageFaults, 1, __ATOMIC_RELAXED);
          return TRUE;
        }
        return FALSE;
      }
#endif
      if (MI_PTE_IS_USER(v) && (!write || !MI_PTE_IS_RO(v)) &&
          (!execute || MI_PTE_USER_EXEC(v))) {
        MiInvalidateLocalPage(page);
        return TRUE;
      }
      return FALSE;
    }
    ULONG protect = (ULONG)((v & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
    if (!(v & MM_SWPTE_COMMITTED) || (protect & 0xFF) == PAGE_NOACCESS || (protect & PAGE_GUARD))
        return FALSE;
    if (v & MM_SWPTE_SECTION) {
      ULONG prot = image_touch_protect(vad, protect, write);
      return vad->Section && fast_section_fault(as, vad, page, pte, v,
                                                prot, write);
    }

    BOOLEAN watch = (vad->Flags & MM_VAD_WRITE_WATCH) != 0;
    ULONG stream = (ULONG)-1;
    for (ULONG i = 0; i < MM_FAULT_STREAMS; i++) {
        ULONG_PTR end = as->LastFaultEnd[i];
        if (end && page >= end && page < end + FAULT_WINDOW)
            stream = i;
    }
#ifdef __x86_64__
    if (stream != (ULONG)-1 && large_fault(as, vad, page, pte, v, write)) {
        as->LastFaultEnd[stream] = (page & ~(MM_TABLE_SPAN - 1)) + MM_TABLE_SPAN;
        return TRUE;
    }
#endif
    ULONG_PTR size = stream != (ULONG)-1 ? FAULT_WINDOW_SEQUENTIAL : FAULT_WINDOW;
    ULONG_PTR start = page & ~(size - 1), end = start + size;
    if (start < vad->StartVa)
        start = vad->StartVa;
    if (end > vad->EndVa)
        end = vad->EndVa;

    /* the pages to map, the faulting one first. */
    ULONG64 *first = pte - ((page - start) >> PAGE_SHIFT);
    ULONG64 *slot[MM_BATCH_PAGES], old[MM_BATCH_PAGES];
    ULONG_PTR vas[MM_BATCH_PAGES];
    ULONG count = 1;
    slot[0] = pte;
    old[0] = v;
    vas[0] = page;
    for (ULONG_PTR va = start; va < end && count < MM_BATCH_PAGES; va += PAGE_SIZE) {
        ULONG64 *p = first + ((va - start) >> PAGE_SHIFT), w = __atomic_load_n(p, __ATOMIC_RELAXED);
        ULONG wp = (ULONG)((w & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
        if (va == page || (w & MM_PTE_VALID) || !(w & MM_SWPTE_COMMITTED) || (w & MM_SWPTE_SECTION) ||
            (wp & 0xFF) == PAGE_NOACCESS || (wp & PAGE_GUARD))
            continue;
        slot[count] = p;
        old[count] = w;
        vas[count] = va;
        count++;
    }
    ULONG64 pages[MM_BATCH_PAGES];
    ULONG got = 0;
#ifdef __x86_64__
    ULONG64 block = 0;
    if (vad->Type == MiVadPrivate && !watch && v == sw_pte(PAGE_READWRITE))
        block = span_block(as, page, pte, v);
    while (block && got < count &&
           MmTakeSpanPage(block, pt_index(vas[got], 3), &pages[got]))
        got++;
#endif
    if (got < count)
        got += MmAllocateZeroedPages(count - got, pages + got, write);
    if (!got)
        return FALSE;

    ULONG mapped = 0, unused = 0;
    ULONG64 spare[MM_BATCH_PAGES];
    for (ULONG i = 0; i < got; i++) {
        ULONG p = (ULONG)((old[i] & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
        ULONG64 attrs = MiProtectToPte(p, TRUE) & ~MM_PTE_SW_COW;
        if (p & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY))
            attrs = MI_PTE_SET_RW(attrs);
        /* an unwritten page of a write watched allocation stays read-only until written. */
        if (watch && (i || !write) && (p & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
            attrs = MI_PTE_SET_RO(attrs) | MM_PTE_SW_WATCH;
        ULONG64 expected = old[i];
        if (__atomic_compare_exchange_n(slot[i], &expected, pages[i] | attrs | MM_PTE_VALID | MM_PTE_PAGE, FALSE,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            MiRecordLeafPfn(pages[i], vas[i], slot[i]);
            mapped++;
        } else {
            spare[unused++] = pages[i];
        }
    }
    if (unused)
        MmFreeZeroedPagesQuiet(spare, unused);

#ifdef __x86_64__
    if (block)
        join_span(as, page, pte);
#endif
    count_mapped(as, mapped);
    if (stream == (ULONG)-1)
        stream = __atomic_fetch_add(&as->NextFaultStream, 1, __ATOMIC_RELAXED) % MM_FAULT_STREAMS;
    as->LastFaultEnd[stream] = end;
    return TRUE;
}

MI_FAULT_GATE_SLOT MiFaultGateSlots[MAXIMUM_PROCESSORS];

BOOLEAN MmFastFault(ULONG_PTR va, BOOLEAN write, BOOLEAN execute)
{
    if (va > MM_HIGHEST_USER_ADDRESS)
        return FALSE;
    /* a thread preempted inside the gate would keep a writer waiting. */
    ULONG64 state = KiDisableInterrupts();
    PMMADDRESS_SPACE as = &((PEPROCESS)KiCurrentThread()->ApcStateProcess)->AddressSpace;
    if (!as->Root) {
        KiRestoreInterrupts(state);
        return FALSE;
    }
    MI_FAULT_GATE_SLOT *slot = &MiFaultGateSlots[KeGetCurrentPrcb()->Number];
    __atomic_store_n(&slot->As, as, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&as->FaultGate, __ATOMIC_ACQUIRE) & MI_GATE_WRITER) {
        __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
        KiRestoreInterrupts(state);
        return FALSE;
    }
    BOOLEAN handled = fast_fault(as, va & ~(ULONG_PTR)(PAGE_SIZE - 1), write, execute);
    __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
    KiRestoreInterrupts(state);
    return handled;
}

/* a longer region keeps a writer of the gate waiting with the kernel lock for too long, and is the usual way's. */
#define FAST_QUERY_ENTRIES 16384

/*
 * the region of an address of a process, the current one when none is given, without the kernel lock and with
 * interrupts off. it is a reader of the gate as MmFastFault is: no vad and no table changes meanwhile, and an entry
 * only goes from absent to present, which leaves its state and its protection as they were. the end of the process
 * is a writer too. FALSE leaves the call to the usual way.
 */
BOOLEAN MmFastQueryVirtual(PEPROCESS process, PVOID base, PMEMORY_BASIC_INFORMATION info)
{
    PMMADDRESS_SPACE as = &(process ? process : (PEPROCESS)KiCurrentThread()->ApcStateProcess)->AddressSpace;
    ULONG_PTR va = (ULONG_PTR)base & ~(ULONG_PTR)(PAGE_SIZE - 1);
    if (va > MM_HIGHEST_USER_ADDRESS)
        return FALSE;
    MI_FAULT_GATE_SLOT *slot = &MiFaultGateSlots[KeGetCurrentPrcb()->Number];
    __atomic_store_n(&slot->As, as, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&as->FaultGate, __ATOMIC_ACQUIRE) & MI_GATE_WRITER) {
        __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
        return FALSE;
    }
    BOOLEAN done = as->Root && query_region(as, va, info, FAST_QUERY_ENTRIES);
    __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
    return done;
}

/*
 * copies into another process without attaching to it, which would switch page tables twice per request
 * and, with no tagged translations, flush this processor's each time. present writable pages are written
 * through their physical addresses. returns how much it copied: everything unless a page is absent, copy
 * on write, guarded or read-only, and the caller copies the rest the slow way. the kernel lock keeps the
 * map and pages stable, and lock-free faults on other processors only make pages present.
 */
SIZE_T MmCopyToProcessFast(PEPROCESS process, PVOID dst, const void *src, SIZE_T length)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    ULONG_PTR va = (ULONG_PTR)dst;
    if (!as->Root || va > MM_HIGHEST_USER_ADDRESS || length > MM_HIGHEST_USER_ADDRESS - va + 1)
        return 0;
    SIZE_T done = 0;
    while (done < length) {
        ULONG64 pte = MiReadPte(as->Root, (va + done) & ~(ULONG_PTR)(PAGE_SIZE - 1));
        /* file window pages have no pfn and are never written through the physmap, whatever their protection. */
        if (!(pte & MM_PTE_VALID) || !MI_PTE_IS_USER(pte) || MI_PTE_IS_RO(pte) || (pte & (MM_PTE_SW_COW | MM_PTE_SW_WATCH)) ||
            !MiGetPfn(pte & MM_PTE_ADDR_MASK))
            break;
        SIZE_T offset = (va + done) & (PAGE_SIZE - 1), n = PAGE_SIZE - offset;
        if (n > length - done)
            n = length - done;
        memcpy((PUCHAR)HalPhysmap(pte & MM_PTE_ADDR_MASK) + offset, (const UCHAR *)src + done, n);
        done += n;
    }
    return done;
}

/*
 * touching a guard page raises STATUS_GUARD_PAGE_VIOLATION and removes the guard, so the access runs again if the
 * exception is handled.
 */
static void guard_fault(ULONG_PTR page)
{
    (void)page;
    KiCurrentThread()->FaultStatus = STATUS_GUARD_PAGE_VIOLATION;
}

#define MI_TEB32_STACK_BASE_OFF 0x4
#define MI_TEB32_STACK_LIMIT_OFF 0x8
#define MI_TEB32_DEALLOC_STACK_OFF 0xE0C
#define MI_TEB32_GUARANTEED_STACK_OFF 0xF78

static BOOLEAN match_teb_stack(PUCHAR teb, BOOLEAN wow32, ULONG_PTR page,
                               ULONG_PTR vad_start, ULONG_PTR vad_end,
                               ULONG_PTR *alloc_out, ULONG_PTR *base_out,
                               ULONG_PTR *limit_out, ULONG *guaranteed_out)
{
  ULONG_PTR base = 0;
  ULONG_PTR limit = 0;
  ULONG_PTR dealloc = 0;
  ULONG guaranteed = 0;

  if (wow32) {
    PUCHAR teb32 = teb + MIME_TEB_SIZE;
    ULONG b32 = 0, l32 = 0, d32 = 0;
    if (!NT_SUCCESS(KiCopyFromUser(&b32, teb32 + MI_TEB32_STACK_BASE_OFF,
                                   sizeof(b32))) ||
        !NT_SUCCESS(KiCopyFromUser(&l32, teb32 + MI_TEB32_STACK_LIMIT_OFF,
                                   sizeof(l32))))
      return FALSE;
    KiCopyFromUser(&d32, teb32 + MI_TEB32_DEALLOC_STACK_OFF, sizeof(d32));
    KiCopyFromUser(&guaranteed, teb32 + MI_TEB32_GUARANTEED_STACK_OFF,
                   sizeof(guaranteed));
    base = b32;
    limit = l32;
    dealloc = d32;
  }
  else {
    PTEB t = (PTEB)teb;
    PVOID bp = nullptr, lp = nullptr, dp = nullptr;
    if (!NT_SUCCESS(KiCopyFromUser(&bp, &t->NtTib.StackBase, sizeof(bp))) ||
        !NT_SUCCESS(KiCopyFromUser(&lp, &t->NtTib.StackLimit, sizeof(lp))))
      return FALSE;
    KiCopyFromUser(&dp, &t->DeallocationStack, sizeof(dp));
    KiCopyFromUser(&guaranteed, &t->GuaranteedStackBytes, sizeof(guaranteed));
    base = (ULONG_PTR)bp;
    limit = (ULONG_PTR)lp;
    dealloc = (ULONG_PTR)dp;
  }

  if (base <= vad_start || base > vad_end || page < vad_start || page >= base)
    return FALSE;

  ULONG_PTR alloc =
    dealloc >= vad_start && dealloc < base
      ? dealloc & ~(ULONG_PTR)(PAGE_SIZE - 1)
      : vad_start;

  if (page < alloc)
    return FALSE;
  if (limit > alloc && limit <= base && page >= limit)
    return FALSE;

  *alloc_out = alloc;
  *base_out = base;
  *limit_out = limit;
  *guaranteed_out = guaranteed;
  return TRUE;
}

/*
 * like MiCheckForUserStackOverflow: checks the thread's active teb stack
 * (including custom stacks such as msys/cygwin or fibers), commits new guard
 * pages below the touched page, and lowers StackLimit.
 */
static BOOLEAN handle_guard_fault(ULONG_PTR page, ULONG_PTR vad_start,
                                  ULONG_PTR vad_end)
{
  PETHREAD thread = PsCurrentThread();
  PEPROCESS process = (PEPROCESS)thread->Tcb.Process;
  PUCHAR teb = (PUCHAR)thread->Tcb.Teb;

  if (!teb || thread->Tcb.ApcStateProcess != thread->Tcb.Process) {
    guard_fault(page);
    return FALSE;
  }

  ULONG_PTR alloc_base = 0;
  ULONG_PTR stack_base = 0;
  ULONG_PTR stack_limit = 0;
  ULONG guaranteed = 0;
  BOOLEAN is_wow32 = FALSE;
  BOOLEAN matched = FALSE;

  if (PspIsWow64Process(process)) {
    matched = match_teb_stack(teb, TRUE, page, vad_start, vad_end, &alloc_base,
                              &stack_base, &stack_limit, &guaranteed);
    if (matched)
      is_wow32 = TRUE;
  }
  if (!matched) {
    matched = match_teb_stack(teb, FALSE, page, vad_start, vad_end, &alloc_base,
                              &stack_base, &stack_limit, &guaranteed);
  }
  if (!matched) {
    guard_fault(page);
    return FALSE;
  }

  /*
   * Matches Windows MiCheckForUserStackOverflow. Minimum guard is 3 pages on
   * x64 and 2 pages on 32-bit WOW64, or ROUND_TO_PAGES of GuaranteedStackBytes
   * plus one page when larger. Overflow triggers once page - guard_size reaches
   * DeallocationStack, leaving the bottom page reserved.
   */
  SIZE_T min_guard = is_wow32 || process->Machine == IMAGE_FILE_MACHINE_I386
                       ? 2 * PAGE_SIZE
                       : MI_STACK_GUARD_SIZE;
  SIZE_T guard_size = ROUND_TO_PAGES((SIZE_T)guaranteed);
  if (guard_size)
    guard_size += PAGE_SIZE;
  if (guard_size < min_guard)
    guard_size = min_guard;

  BOOLEAN overflow = page - alloc_base <= guard_size;
  ULONG_PTR new_limit = page;

  if (!overflow) {
    PVOID at = (PVOID)(page - guard_size);
    SIZE_T size = guard_size;
    NTSTATUS status = MiAllocateVirtual(process, &at, &size, MEM_COMMIT,
                                        PAGE_READWRITE | PAGE_GUARD);
    if (!NT_SUCCESS(status)) {
      overflow = TRUE;
      guard_size -= PAGE_SIZE;
      new_limit = page - guard_size;
    }
  }
  else {
    new_limit = alloc_base + PAGE_SIZE;
  }

  if (overflow) {
    ULONG_PTR end = new_limit + guard_size;
    if (end < new_limit || end > stack_base)
      end = stack_base;
    if (new_limit < end) {
      PVOID at = (PVOID)new_limit;
      SIZE_T size = end - new_limit;
      MiAllocateVirtual(process, &at, &size, MEM_COMMIT, PAGE_READWRITE);
    }
  }

  if (is_wow32) {
    ULONG limit32 = (ULONG)new_limit;
    KiCopyToUser(teb + MIME_TEB_SIZE + MI_TEB32_STACK_LIMIT_OFF, &limit32,
                 sizeof(limit32));
  }
  else {
    PVOID limit64 = (PVOID)new_limit;
    KiCopyToUser(&((PTEB)teb)->NtTib.StackLimit, &limit64, sizeof(limit64));
  }

  if (overflow)
    thread->Tcb.FaultStatus = STATUS_STACK_OVERFLOW;
  return !overflow;
}

void MiUserShadowNoteCowPage(PMMADDRESS_SPACE as, ULONG_PTR page,
                             ULONG64 orig_pa);

static BOOLEAN access_fault(ULONG_PTR va, BOOLEAN write, BOOLEAN execute, KPROCESSOR_MODE mode)
{
    if (va > MM_HIGHEST_USER_ADDRESS)
        return FALSE;
    PEPROCESS process = (PEPROCESS)KiCurrentThread()->ApcStateProcess;
    PMMADDRESS_SPACE as = &process->AddressSpace;
    if (!as->Root)
        return FALSE;
    ULONG_PTR page = va & ~(ULONG_PTR)(PAGE_SIZE - 1);
    /* a page that is not present yet only needs the gate, and taking the lock would close it for everyone else. */
    if (MmFastFault(va, write, execute))
        return TRUE;
    KiCurrentThread()->FaultStatus = 0;
    MiLockAddressSpace(as);
    BOOLEAN handled = FALSE, guard = FALSE;
    ULONG_PTR vad_start = 0, vad_end = 0;
    as->PageFaults++;
    PMMVAD vad = MiFindVad(as, page);
    ULONG64 *pte = vad && !(vad->Flags & MM_VAD_PLACEHOLDER) ? MiFindPte(as->Root, page) : nullptr;
    if (pte) {
        ULONG64 v = *pte;
        ULONG sw_protect = (ULONG)((v & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
        if (!(v & MM_PTE_VALID) && (v & MM_SWPTE_SECTION) && vad->Section && (sw_protect & 0xFF) != PAGE_NOACCESS &&
            !(sw_protect & PAGE_GUARD)) {
            handled = section_fault(as, vad, page, pte, image_touch_protect(vad, sw_protect, write));
        } else if (!(v & MM_PTE_VALID) && (v & MM_SWPTE_COMMITTED)) {
            ULONG protect = (ULONG)((v & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
            if ((protect & 0xFF) != PAGE_NOACCESS && !(protect & PAGE_GUARD)) {
                handled = demand_zero(as, vad, page, pte, v, write);
            } else if (protect & PAGE_GUARD) {
                *pte = sw_pte(protect & ~PAGE_GUARD) | (v & MM_SWPTE_SECTION);
                vad_start = vad->StartVa;
                vad_end = vad->EndVa;
                guard = TRUE;
            }
        } else if ((v & MM_PTE_VALID) && write && (v & MM_PTE_SW_COW) && !(v & MM_PTE_SW_SHARED)) {
            /* the page is the process's own already, a relocated image page for one: nothing to copy. */
            if ((v & MM_PTE_SW_SHADOW) || (vad->Flags & MM_VAD_GENUINE_SHADOW))
                MiUserShadowNoteCowPage(as, page, v & MM_PTE_ADDR_MASK);
            ULONG64 nv = MI_PTE_SET_RW(v & ~MM_PTE_SW_COW);
            MiUpgradePte(as->Root, page, nv, as->Asid);
            handled = TRUE;
        } else if ((v & MM_PTE_VALID) && write && (v & MM_PTE_SW_COW)) {
            ULONG64 pa = MmAllocatePageNoZero();
            if (pa) {
                ULONG64 orig_pa = v & MM_PTE_ADDR_MASK;
                memcpy(HalPhysmap(pa), HalPhysmap(orig_pa), PAGE_SIZE);
                if ((v & MM_PTE_SW_SHADOW) || (vad->Flags & MM_VAD_GENUINE_SHADOW))
                    MiUserShadowNoteCowPage(as, page, orig_pa);
                if (v & MM_PTE_SW_CODE)
                    code_log(as, page);
                ULONG64 attrs = MI_PTE_SET_RW(v & ~(MM_PTE_ADDR_MASK | MM_PTE_SW_COW | MM_PTE_SW_SHARED | MM_PTE_SW_CODE));
                MiForgetLeafPfn(v, page);
                MiRecordLeafPfn(pa, page, pte);
                MiWritePte(as->Root, page, pa | attrs, as->Asid);
                as->CommittedPages++;
                MiAddResident(1);
                handled = TRUE;
            }
        } else if ((v & MM_PTE_VALID) && write && (v & MM_PTE_SW_CODE)) {
            /* a write watch the page also has makes it writable on the next fault. */
            code_log(as, page);
            ULONG64 attrs = v & ~MM_PTE_SW_CODE;
            MiUpgradePte(as->Root, page, (attrs & MM_PTE_SW_WATCH) ? attrs : MI_PTE_SET_RW(attrs), as->Asid);
            handled = TRUE;
        } else if ((v & MM_PTE_VALID) && write && (v & MM_PTE_SW_WATCH)) {
            /* first write since the last reset: the page is now writable. */
            MiUpgradePte(as->Root, page, MI_PTE_SET_RW(v & ~MM_PTE_SW_WATCH), as->Asid);
            handled = TRUE;
        } else if ((v & MM_PTE_VALID) && mode == UserMode && !MI_PTE_IS_USER(v) && (v & MM_PTE_SW_TRIMMED)) {
            MiUpgradePte(as->Root, page, MI_PTE_SET_USER(v & ~MM_PTE_SW_TRIMMED), as->Asid);
            handled = TRUE;
        } else if ((v & MM_PTE_VALID) && mode == UserMode && !MI_PTE_IS_USER(v) && MI_PTE_IS_GUARD(v)) {
            MiUpgradePte(as->Root, page, MI_PTE_CLEAR_GUARD(v), as->Asid);
            vad_start = vad->StartVa;
            vad_end = vad->EndVa;
            guard = TRUE;
        } else if ((v & MM_PTE_VALID) && (mode == KernelMode || MI_PTE_IS_USER(v)) &&
                   (!write || !MI_PTE_IS_RO(v)) && (!execute || MI_PTE_USER_EXEC(v))) {
            MiInvalidateLocalPage(page);
            handled = TRUE;
        }
    }
    MiUnlockAddressSpace(as);
    if (guard)
        handled = handle_guard_fault(page, vad_start, vad_end);
    return handled;
}

/*
 * returns FALSE for real access violations. a user fault that found no page the host would back waits for one, as a
 * fault waits for the paging file on windows, and fails with STATUS_NO_MEMORY after about a second.
 */
#define FAULT_MEMORY_TRIES 20
#define FAULT_MEMORY_WAIT_HNS (50ll * 10000)

BOOLEAN MmAccessFault(ULONG_PTR va, BOOLEAN write, BOOLEAN execute, KPROCESSOR_MODE mode)
{
    ULONG64 failures = MmGetAllocationFailures();
    for (ULONG tries = 0;; tries++) {
        if (access_fault(va, write, execute, mode))
            return TRUE;
        if (mode != UserMode || MmGetAllocationFailures() == failures)
            return FALSE;
        if (tries == FAULT_MEMORY_TRIES) {
            KiCurrentThread()->FaultStatus = STATUS_NO_MEMORY;
            return FALSE;
        }
        failures = MmGetAllocationFailures();
        LARGE_INTEGER wait = {.QuadPart = -FAULT_MEMORY_WAIT_HNS};
        KeDelayExecutionThread(KernelMode, FALSE, &wait);
    }
}

/*
 * the user half, which the last thread takes along. the root stays until the process object goes, see
 * MmFreeAddressSpaceRoot: a thread attached to the process loads it, and on x64 its kernel half maps the kernel.
 */
void MmDeleteAddressSpace(PMMADDRESS_SPACE as)
{
    if (!as->Root)
        return;
    /* another process may be reading or changing it, and the fast queries read it without the kernel lock. */
    MiLockAddressSpace(as);
    if (!as->Root) {
        MiUnlockAddressSpace(as);
        return;
    }
    MiUserShadowDestroyAddressSpace(as);
    while (as->VadCount) {
        PMMVAD v = as->Vads[as->VadCount - 1];
        release_pages(as, v->StartVa, v->EndVa);
        MiRemoveVad(as, v);
        vad_destroy(v);
    }
    /* what the releases did not count off. */
    MiAddResident(-(LONG64)as->CommittedPages);
    if (as->Spans) {
        ExFreePool(as->Spans);
        as->Spans = nullptr;
        as->Vads = nullptr;
        as->VadCapacity = 0;
    }
    return_commit(as, as->CommitCharge);
    if (as->CodeLogPage) {
        as->CodeLog = nullptr;
        MmFreePage(as->CodeLogPage);
        as->CodeLogPage = 0;
    }
    free_tables(as->Root, 0);
    memset(as->Root, 0, MI_USER_ROOT_ENTRIES * sizeof(ULONG64));
    MiFlushTlbAddressSpace(as);
    as->Root = nullptr;
    MiUnlockAddressSpace(as);
    MiPurgeSecuredRanges(CONTAINING_RECORD(as, EPROCESS, AddressSpace));
    while (as->TebRegions) {
        MI_TEB_REGION *region = as->TebRegions;
        as->TebRegions = region->Next;
        ExFreePool(region);
    }
}

#ifdef __x86_64__
ULONG_PTR NTAPI KeIpiGenericCall(ULONG_PTR(NTAPI *routine)(ULONG_PTR),
                                 ULONG_PTR argument);

static ULONG_PTR NTAPI evict_cr3_ipi(ULONG_PTR root_pa)
{
    if (KiReadCr3() == (ULONG64)root_pa) {
        ULONG64 sys_cr3 = MiCreateSystemRoot();
        __atomic_store_n(&KeGetCurrentPrcb()->ActiveCr3, sys_cr3, __ATOMIC_RELEASE);
        KiWriteCr3(sys_cr3);
    }
    return 0;
}

static void evict_lazy_cr3(ULONG64 root_pa)
{
    if (!root_pa)
        return;
    for (ULONG i = 0; i < KeNumberProcessors; i++) {
        PKPRCB p = KiProcessorBlock[i];
        if (p && __atomic_load_n(&p->ActiveCr3, __ATOMIC_ACQUIRE) == root_pa) {
            KeIpiGenericCall(evict_cr3_ipi, (ULONG_PTR)root_pa);
            return;
        }
    }
}
#endif

void MmFreeAddressSpaceRoot(PMMADDRESS_SPACE as)
{
    MmDeleteAddressSpace(as);
    if (as->RootPhys) {
#ifdef __x86_64__
        evict_lazy_cr3(as->RootPhys);
#endif
        MmFreePage(as->RootPhys);
    }
    as->RootPhys = 0;
}

/* -------------------------------------------------------- system services */

static NTSTATUS reference_process(HANDLE handle, ACCESS_MASK access, PEPROCESS *process)
{
    return PsReferenceProcessHandle(handle, access, process);
}

/* -------------------------------------------------------- write watching */

#define MI_WATCH_WRITABLE (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)

static inline BOOLEAN page_is_written(ULONG64 pte)
{
    return (pte & MM_PTE_VALID) && !(pte & (MM_PTE_SW_WATCH | MM_PTE_SW_SHARED)) &&
           (MiPteToProtect(pte) & MI_WATCH_WRITABLE);
}

/*
 * collects written pages of [*resume, end), up to a maximum, resetting them when asked. *resume is where
 * to continue, 0 at the end. only reported pages are reset.
 */
static SIZE_T gather_written(PMMADDRESS_SPACE as, ULONG_PTR *resume,
                             ULONG_PTR end, BOOLEAN reset, ULONG_PTR *out,
                             SIZE_T maximum)
{
  SIZE_T n = 0;
  SIZE_T count;
  ULONG_PTR va;
  PTE_CURSOR c = {as->Root, *resume, end};
  *resume = 0;
#ifdef __x86_64__
  BOOLEAN any_reset = FALSE;
  ULONG_PTR first_va = end;
  ULONG_PTR last_va = 0;

  for (ULONG64 *pte; n < maximum && (pte = cursor_next(&c, &va, &count));) {
    for (SIZE_T i = 0; i < count; i++) {
      if (n < maximum && page_is_written(pte[i])) {
        ULONG_PTR pva = va + (i << PAGE_SHIFT);
        if (out)
          out[n] = pva;
        n++;
        if (reset) {
          pte[i] = MI_PTE_SET_RO(pte[i]) | MM_PTE_SW_WATCH;
          if (!any_reset || pva < first_va)
            first_va = pva;
          if (!any_reset || pva > last_va)
            last_va = pva;
          any_reset = TRUE;
        }
        if (n == maximum) {
          *resume = pva + PAGE_SIZE;
          break;
        }
      }
    }
    if (*resume)
      break;
  }
  if (any_reset) {
    MiFlushTlbAddressSpaceRange(as, first_va,
                                ((last_va - first_va) >> PAGE_SHIFT) + 1);
  }
#else
  ULONG64 values[512];
  for (ULONG64 *pte; n < maximum && (pte = cursor_next(&c, &va, &count));) {
    BOOLEAN any = FALSE;
    SIZE_T taken = count;
    for (SIZE_T i = 0; i < count; i++) {
      values[i] = pte[i];
      if (n < maximum && page_is_written(pte[i])) {
        if (out)
          out[n] = va + (i << PAGE_SHIFT);
        n++;
        values[i] = MI_PTE_SET_RO(pte[i]) | MM_PTE_SW_WATCH;
        any = TRUE;
        if (n == maximum) {
          taken = i + 1;
          *resume = va + (taken << PAGE_SHIFT);
          break;
        }
      }
    }
    if (reset && any)
      MiRewritePtes(pte, va, taken, values, as->Asid);
    if (*resume)
      break;
  }
#endif
  if (*resume >= end)
    *resume = 0;
  return n;
}

/* null unless the whole range lies in one write watched vad. */
static PMMVAD watched_vad(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
    PMMVAD vad = MiFindVad(as, start);
    return vad && (vad->Flags & MM_VAD_WRITE_WATCH) && end <= vad->EndVa ? vad : nullptr;
}

NTSTATUS NTAPI NtGetWriteWatch(HANDLE process_handle, ULONG flags, PVOID base, SIZE_T size, PVOID *addresses,
                               PULONG_PTR count, PULONG granularity)
{
    if (flags & ~(ULONG)WRITE_WATCH_FLAG_RESET)
        return STATUS_INVALID_PARAMETER_2;
    ULONG_PTR requested;
    if (!NT_SUCCESS(KiCopyFromUser(&requested, count, sizeof(requested))))
        return STATUS_ACCESS_VIOLATION;
    ULONG_PTR last = (ULONG_PTR)base + size - 1;
    if (!size || last < (ULONG_PTR)base || last > MM_HIGHEST_USER_ADDRESS)
        return STATUS_INVALID_PARAMETER_4;
    if (!requested || !addresses)
        return STATUS_INVALID_PARAMETER_5;
    PEPROCESS process;
    NTSTATUS status = reference_process(process_handle, PROCESS_VM_OPERATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    PMMADDRESS_SPACE as = &process->AddressSpace;
    ULONG_PTR start = (ULONG_PTR)base & ~(ULONG_PTR)(PAGE_SIZE - 1), end = ROUND_TO_PAGES((ULONG_PTR)base + size);
    ULONG_PTR chunk[256], resume = start, done = 0;
    do {
        MiLockAddressSpace(as);
        SIZE_T room = requested - done < 256 ? requested - done : 256;
        SIZE_T n = 0;
        if (!watched_vad(as, start, end))
            status = STATUS_INVALID_PARAMETER;
        else
            n = gather_written(as, &resume, end, (flags & WRITE_WATCH_FLAG_RESET) != 0, chunk, room);
        MiUnlockAddressSpace(as);
        if (!NT_SUCCESS(status))
            break;
        if (n)
            status = KiCopyToUser(addresses + done, chunk, n * sizeof(ULONG_PTR));
        done += n;
    } while (NT_SUCCESS(status) && resume && done < requested);
    ObDereferenceObject(process);
    if (NT_SUCCESS(status)) {
        ULONG page = PAGE_SIZE;
        KiCopyToUser(count, &done, sizeof(done));
        if (granularity)
            KiCopyToUser(granularity, &page, sizeof(page));
    }
    return status;
}

NTSTATUS NTAPI NtResetWriteWatch(HANDLE process_handle, PVOID base, SIZE_T size)
{
  ULONG_PTR last = (ULONG_PTR)base + size - 1;
  if (!size || last < (ULONG_PTR)base || last > MM_HIGHEST_USER_ADDRESS)
    return STATUS_INVALID_PARAMETER_3;
  PEPROCESS process;
  NTSTATUS status =
    reference_process(process_handle, PROCESS_VM_OPERATION, &process);
  if (!NT_SUCCESS(status))
    return status;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  ULONG_PTR start = (ULONG_PTR)base & ~(ULONG_PTR)(PAGE_SIZE - 1);
  ULONG_PTR end = ROUND_TO_PAGES((ULONG_PTR)base + size);
  ULONG_PTR resume = start;
  MiLockAddressSpace(as);
  if (!watched_vad(as, start, end)) {
    status = STATUS_INVALID_PARAMETER;
  }
  else {
    gather_written(as, &resume, end, TRUE, nullptr, (SIZE_T)-1);
  }
  MiUnlockAddressSpace(as);
  ObDereferenceObject(process);
  return status;
}

NTSTATUS NTAPI NtAllocateVirtualMemory(HANDLE process_handle, PVOID *base, ULONG_PTR zero_bits, PSIZE_T size,
                                       ULONG type, ULONG protect)
{
    PVOID b;
    SIZE_T s;
    if (!NT_SUCCESS(KiCopyFromUser(&b, base, sizeof(b))) || !NT_SUCCESS(KiCopyFromUser(&s, size, sizeof(s))))
        return STATUS_ACCESS_VIOLATION;
    PEPROCESS process;
    BOOLEAN own = process_handle == NtCurrentProcess();
    NTSTATUS status = STATUS_SUCCESS;
    if (own) {
        process = PsCurrentProcess();
    }
    else {
        status = reference_process(process_handle, PROCESS_VM_OPERATION, &process);
        if (!NT_SUCCESS(status))
            return status;
    }
    /* the low bits of the type hold a preferred node plus one, and the machine has one node. */
    if ((type & 0x7F) > 1) {
        if (!own)
            ObDereferenceObject(process);
        return STATUS_INVALID_PARAMETER;
    }
    /* new executable memory counts as dynamic code. */
    if ((type & (MEM_COMMIT | MEM_RESERVE)) && (protect & EXECUTABLE_PROTECTION) && PsDynamicCodeBlocked(process))
        status = STATUS_DYNAMIC_CODE_BLOCKED;
    else
        status = MiAllocateVirtualEx(process, &b, &s, type & ~0x7Fu, protect, zero_bits, nullptr);
    if (!own)
        ObDereferenceObject(process);
    if (NT_SUCCESS(status)) {
        KiCopyToUser(base, &b, sizeof(b));
        KiCopyToUser(size, &s, sizeof(s));
    }
    return status;
}

/*
 * what the 64-bit service does for a 32-bit program. the space of such a program is what
 * lies under its limit and what lies over 4 GiB, never between the two. a search with no highest address stays under
 * the limit, and a lowest address at or over it is refused. a highest address under 4 GiB is brought down to the limit.
 * the highest address of all asks for the space over 4 GiB alone, and any other one over 4 GiB for both parts, the one
 * the search starts in first.
 */
static NTSTATUS allocate_in_32bit(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG type, ULONG protect, MI_EXTENDED *ext)
{
    const ULONG_PTR four = 0x100000000ull;
    ULONG_PTR limit = process->AddressSpace.AllocationLimit, at = (ULONG_PTR)*base;
    if (!limit)
        return MiAllocateVirtualEx(process, base, size, type, protect, 0, ext);
    if (at) {
        if (at < four && at + *size > limit)
            return STATUS_CONFLICTING_ADDRESSES;
        return MiAllocateVirtualEx(process, base, size, type, protect, 0, ext);
    }
    ULONG_PTR lowest = ext->Lowest, highest = ext->Highest;
    if (!highest) {
        if (lowest >= limit)
            return STATUS_INVALID_PARAMETER;
        return MiAllocateVirtualEx(process, base, size, type, protect, 0, ext);
    }
    if (highest < four) {
        if (highest >= limit) {
            ext->Highest = limit - 1;
            if (lowest < highest && highest - lowest + 1 >= *size && (lowest >= limit || limit - lowest < *size))
                return STATUS_NO_MEMORY;
        }
        return MiAllocateVirtualEx(process, base, size, type, protect, 0, ext);
    }
    MI_EXTENDED under = *ext, over = *ext;
    under.Highest = limit - 1;
    if (over.Lowest < four)
        over.Lowest = four;
    BOOLEAN both = highest != MM_HIGHEST_USER_ADDRESS && lowest < limit;
    BOOLEAN over_first = !both || (type & MEM_TOP_DOWN);
    PVOID b = nullptr;
    SIZE_T s = *size;
    NTSTATUS status = MiAllocateVirtualEx(process, &b, &s, type, protect, 0, over_first ? &over : &under);
    if (!NT_SUCCESS(status) && both) {
        b = nullptr;
        s = *size;
        NTSTATUS second = MiAllocateVirtualEx(process, &b, &s, type, protect, 0, over_first ? &under : &over);
        /* a part too small for the size says so as a parameter, which the other part's answer stands for. */
        if (NT_SUCCESS(second) || status == STATUS_INVALID_PARAMETER)
            status = second;
    }
    if (status == STATUS_INVALID_PARAMETER && highest - lowest + 1 >= *size)
        status = STATUS_NO_MEMORY;
    if (NT_SUCCESS(status)) {
        *base = b;
        *size = s;
    }
    return status;
}

NTSTATUS NTAPI NtAllocateVirtualMemoryEx(HANDLE process_handle, PVOID *base, PSIZE_T size, ULONG type, ULONG protect,
                                         PMEM_EXTENDED_PARAMETER parameters, ULONG count)
{
    PVOID b;
    SIZE_T s;
    if (!NT_SUCCESS(KiCopyFromUser(&b, base, sizeof(b))) || !NT_SUCCESS(KiCopyFromUser(&s, size, sizeof(s))))
        return STATUS_ACCESS_VIOLATION;
    /* the machine of an image is no parameter of an allocation. */
    MI_EXTENDED ext;
    NTSTATUS status = MiCaptureExtendedParameters(parameters, count, 0x3E, KeGetPreviousMode() == UserMode, &ext);
    if (!NT_SUCCESS(status))
        return status;
    PEPROCESS process;
    status = reference_process(process_handle, PROCESS_VM_OPERATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    if (ext.Node > 1)
        status = STATUS_INVALID_PARAMETER;
    else if ((type & (MEM_COMMIT | MEM_RESERVE)) && (protect & EXECUTABLE_PROTECTION) && PsDynamicCodeBlocked(process))
        status = STATUS_DYNAMIC_CODE_BLOCKED;
    else
        status = allocate_in_32bit(process, &b, &s, type, protect, &ext);
    ObDereferenceObject(process);
    if (NT_SUCCESS(status)) {
        KiCopyToUser(base, &b, sizeof(b));
        KiCopyToUser(size, &s, sizeof(s));
    }
    return status;
}

NTSTATUS NTAPI ZwAllocateVirtualMemory(HANDLE process, PVOID *base, ULONG_PTR zero_bits, PSIZE_T size, ULONG type,
                                       ULONG protect)
{
    PEPROCESS p;
    NTSTATUS status = ObReferenceHandle(process, PsProcessTypeObject, KernelMode, (PVOID *)&p, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    status = MiAllocateVirtualEx(p, base, size, type, protect, zero_bits, nullptr);
    ObDereferenceObject(p);
    return status;
}

/* the checks NtFreeVirtualMemory makes before looking at the process, in Windows' order. */
static NTSTATUS validate_free(ULONG_PTR base, SIZE_T size, ULONG *type)
{
    ULONG t = *type;
    if ((t & MEM_DECOMMIT) == MEM_DECOMMIT && (t & MEM_RELEASE) == MEM_RELEASE)
        return STATUS_INVALID_PARAMETER_4;
    if (!(t & (MEM_DECOMMIT | MEM_RELEASE)))
        return STATUS_INVALID_PARAMETER_4;
    ULONG_PTR last = base + (size ? size - 1 : 0);
    if (last < base || last > MM_HIGHEST_USER_ADDRESS)
        return STATUS_INVALID_PARAMETER;
    BOOLEAN preserve = (t & MEM_PRESERVE_PLACEHOLDER) != 0, coalesce = (t & MEM_COALESCE_PLACEHOLDERS) != 0;
    if (preserve && coalesce)
        return STATUS_INVALID_PARAMETER;
    if (preserve || coalesce) {
        if ((t & ~(ULONG)(MEM_PRESERVE_PLACEHOLDER | MEM_COALESCE_PLACEHOLDERS)) != MEM_RELEASE)
            return STATUS_INVALID_PARAMETER_4;
        if (!size || (size & (PAGE_SIZE - 1)))
            return STATUS_INVALID_PARAMETER_3;
        if (base & (PAGE_SIZE - 1))
            return STATUS_INVALID_PARAMETER_2;
    }
    if (t & ~(ULONG)(MEM_DECOMMIT | MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER | MEM_COALESCE_PLACEHOLDERS))
        return STATUS_INVALID_PARAMETER_4;
    return STATUS_SUCCESS;
}

void MiUserShadowSanitizeUserStackRead(PEPROCESS process, ULONG_PTR base_va,
                                       PVOID kernel_buf, SIZE_T size);

static BOOLEAN is_shadow_backing_va(PEPROCESS process, ULONG_PTR va)
{
  if (!process || process->SystemProcess || va > MM_HIGHEST_USER_ADDRESS)
    return FALSE;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->ShadowModules && !as->ShadowStubVa && !as->ShadowThunkVa)
    return FALSE;
  MiLockAddressSpace(as);
  PMMVAD vad = MiFindVad(as, va);
  BOOLEAN hidden = vad && (vad->Flags & MM_VAD_SHADOW_BACKING) != 0;
  MiUnlockAddressSpace(as);
  return hidden;
}

static SIZE_T shadow_backing_safe_prefix(PEPROCESS process, ULONG_PTR start,
                                         SIZE_T size)
{
  if (!size || !process || process->SystemProcess ||
      start > MM_HIGHEST_USER_ADDRESS)
    return size;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->ShadowModules && !as->ShadowStubVa && !as->ShadowThunkVa)
    return size;
  ULONG_PTR end = start + size;
  if (end < start || end > MM_HIGHEST_USER_ADDRESS + 1)
    end = MM_HIGHEST_USER_ADDRESS + 1;
  SIZE_T allowed = size;
  MiLockAddressSpace(as);
  ULONG i = vad_lower_bound(as, start);
  while (i < as->VadCount && as->Spans[i].Start < end) {
    if (as->Vads[i]->Flags & MM_VAD_SHADOW_BACKING) {
      allowed = as->Spans[i].Start > start ? as->Spans[i].Start - start : 0;
      break;
    }
    i++;
  }
  MiUnlockAddressSpace(as);
  return allowed;
}

NTSTATUS NTAPI NtFreeVirtualMemory(HANDLE process_handle, PVOID *base, PSIZE_T size, ULONG type)
{
    PVOID b;
    SIZE_T s;
    if (!NT_SUCCESS(KiCopyFromUser(&b, base, sizeof(b))) || !NT_SUCCESS(KiCopyFromUser(&s, size, sizeof(s))))
        return STATUS_ACCESS_VIOLATION;
    NTSTATUS status = validate_free((ULONG_PTR)b, s, &type);
    if (!NT_SUCCESS(status))
        return status;
    PEPROCESS process;
    BOOLEAN own = process_handle == NtCurrentProcess();
    if (own) {
        process = PsCurrentProcess();
    }
    else {
        status = reference_process(process_handle, PROCESS_VM_OPERATION, &process);
        if (!NT_SUCCESS(status))
            return status;
    }
    if (!(type & MEM_COALESCE_PLACEHOLDERS) &&
        is_shadow_backing_va(process,
                             (ULONG_PTR)b & ~(ULONG_PTR)(PAGE_SIZE - 1))) {
      status = STATUS_MEMORY_NOT_ALLOCATED;
    }
    else {
      status = MiFreeVirtual(process, &b, &s, type);
    }
    if (!own)
        ObDereferenceObject(process);
    if (NT_SUCCESS(status)) {
        KiCopyToUser(base, &b, sizeof(b));
        KiCopyToUser(size, &s, sizeof(s));
    }
    return status;
}

NTSTATUS NTAPI ZwFreeVirtualMemory(HANDLE process, PVOID *base, PSIZE_T size, ULONG type)
{
    PEPROCESS p;
    NTSTATUS status = validate_free((ULONG_PTR)*base, *size, &type);
    if (!NT_SUCCESS(status))
        return status;
    status = ObReferenceHandle(process, PsProcessTypeObject, KernelMode, (PVOID *)&p, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE prev = thread->PreviousMode;
    thread->PreviousMode = KernelMode;
    status = MiFreeVirtual(p, base, size, type);
    thread->PreviousMode = prev;
    ObDereferenceObject(p);
    return status;
}

static BOOLEAN region_is_image(PEPROCESS process, PVOID base)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    MiLockAddressSpace(as);
    PMMVAD vad = (ULONG_PTR)base <= MM_HIGHEST_USER_ADDRESS ? MiFindVad(as, (ULONG_PTR)base) : nullptr;
    BOOLEAN image =
      vad && vad->Type == MiVadImage && !(vad->Flags & MM_VAD_SHADOW_BACKING);
    MiUnlockAddressSpace(as);
    return image;
}

/* writes one byte of the current process's code whatever the page allows, and leaves the protection as it was. */
NTSTATUS MmPatchUserCode(PVOID address, UCHAR value)
{
    NTSTATUS status = KiCopyToUser(address, &value, 1);
    if (NT_SUCCESS(status))
        return status;
    PEPROCESS process = PsCurrentProcess();
    PVOID base = address;
    SIZE_T size = 1;
    ULONG old = PAGE_NOACCESS, restored;
    status = MiProtectVirtual(process, &base, &size,
                              region_is_image(process, address) ? PAGE_EXECUTE_WRITECOPY : PAGE_EXECUTE_READWRITE, &old);
    if (!NT_SUCCESS(status))
        return status;
    status = KiCopyToUser(address, &value, 1);
    MiProtectVirtual(process, &base, &size, old, &restored);
    return status;
}

NTSTATUS NTAPI NtProtectVirtualMemory(HANDLE process_handle, PVOID *base, PSIZE_T size, ULONG protect, PULONG old)
{
    PVOID b;
    SIZE_T s;
    if (!NT_SUCCESS(KiCopyFromUser(&b, base, sizeof(b))) || !NT_SUCCESS(KiCopyFromUser(&s, size, sizeof(s))))
        return STATUS_ACCESS_VIOLATION;
    ULONG checked = protect & ~(ULONG)PAGE_TARGETS_INVALID;
    if (!MiProtectionIsValid(checked))
        return STATUS_INVALID_PAGE_PROTECTION;
    ULONG_PTR last = (ULONG_PTR)b + s - 1;
    if (s == 0 || last < (ULONG_PTR)b || last > MM_HIGHEST_USER_ADDRESS)
        return STATUS_INVALID_PARAMETER;
    PEPROCESS process;
    BOOLEAN own = process_handle == NtCurrentProcess();
    NTSTATUS status = STATUS_SUCCESS;
    if (own) {
        process = PsCurrentProcess();
    }
    else {
        status = reference_process(process_handle, PROCESS_VM_OPERATION, &process);
        if (!NT_SUCCESS(status))
            return status;
    }
    /* code may become data or stay code, but nothing else may become code. */
    if ((protect & EXECUTABLE_PROTECTION) && PsDynamicCodeBlocked(process) &&
        ((protect & (PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) || !region_is_image(process, b))) {
        if (!own)
            ObDereferenceObject(process);
        return STATUS_DYNAMIC_CODE_BLOCKED;
    }
    ULONG o = PAGE_NOACCESS;
    if (is_shadow_backing_va(process,
                             (ULONG_PTR)b & ~(ULONG_PTR)(PAGE_SIZE - 1))) {
      status = STATUS_CONFLICTING_ADDRESSES;
    }
    else if ((protect & PAGE_TARGETS_INVALID) && !(protect & 0xF0)) {
      status = STATUS_INVALID_PARAMETER_4;
    }
    else {
      PKPROCESS saved = KiCurrentThread()->ApcStateProcess;
      if (&process->Pcb != saved)
        KiAttachProcess(&process->Pcb);
      status = MiProtectVirtual(process, &b, &s, checked, &o);
      if (&process->Pcb != saved)
        KiAttachProcess(saved);
    }
    if (!own)
        ObDereferenceObject(process);
    /* Windows returns the base, size and old protection whether the change worked or not. */
    KiCopyToUser(base, &b, sizeof(b));
    KiCopyToUser(size, &s, sizeof(s));
    if (old)
        KiCopyToUser(old, &o, sizeof(o));
    return status;
}

/*
 * a page backed by memory is valid, with its protection and the normal priority 5. a committed page not
 * touched yet is not in the working set. view pages are shared unless they belong to a private allocation.
 */
static BOOLEAN page_locked(PEPROCESS process, ULONG_PTR page);

static NTSTATUS query_working_set_ex(PEPROCESS process, PVOID info,
                                     SIZE_T length)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    if (length < 16)
        return STATUS_INFO_LENGTH_MISMATCH;
    PUCHAR entry = info;
    for (SIZE_T i = 0; i < length / 16; i++, entry += 16) {
        ULONG_PTR va;
        NTSTATUS status = KiCopyFromUser(&va, entry, sizeof(va));
        if (!NT_SUCCESS(status))
            return status;
        ULONG64 attributes = 0;
        if (va <= MM_HIGHEST_USER_ADDRESS) {
            MiLockAddressSpace(as);
            PMMVAD vad = MiFindVad(as, va);
            if (vad && !(vad->Flags & (MM_VAD_PLACEHOLDER | MM_VAD_SHADOW_BACKING))) {
                ULONG64 pte = MiReadPte(as->Root, va & ~(ULONG_PTR)(PAGE_SIZE - 1));
                ULONG prot = pte_committed(pte) ? MiPteToProtect(pte) : 0;
                BOOLEAN view = vad->Type != MiVadPrivate;
                BOOLEAN shared =
                  view && (vad->Type == MiVadShared || !(pte & MM_PTE_VALID) ||
                           (pte & MM_PTE_SW_SHARED));
                BOOLEAN shared_original = shared && vad->Type == MiVadImage;
                BOOLEAN live = (pte & MM_PTE_VALID) &&
                               !(pte & MM_PTE_SW_TRIMMED) &&
                               !(prot & (PAGE_NOACCESS | PAGE_GUARD));
                if (live) {
                  attributes =
                    1 | ((ULONG64)(prot & 0x7FF) << 4) | (5ull << 24);
                  if (shared) {
                    attributes |= (1ull << 1) | (1ull << 2) | (1ull << 3) |
                                  (1ull << 15);
                    if (shared_original)
                      attributes |= 1ull << 30;
                  }
                  if (page_locked(process, va & ~(ULONG_PTR)(PAGE_SIZE - 1)))
                    attributes |= 1ull << 22;
                }
                else if (shared) {
                  attributes = 1ull << 15;
                }
            }
            MiUnlockAddressSpace(as);
        }
        status = KiCopyToUser(entry + 8, &attributes, sizeof(attributes));
        if (!NT_SUCCESS(status))
            return status;
    }
    return STATUS_SUCCESS;
}

/* working set entries use the memory manager's own protection numbering. */
static ULONG working_set_protection(ULONG protect)
{
    ULONG mask;
    switch (protect & 0xFF) {
    case PAGE_READONLY: mask = 1; break;
    case PAGE_EXECUTE: mask = 2; break;
    case PAGE_EXECUTE_READ: mask = 3; break;
    case PAGE_READWRITE: mask = 4; break;
    case PAGE_WRITECOPY: mask = 5; break;
    case PAGE_EXECUTE_READWRITE: mask = 6; break;
    case PAGE_EXECUTE_WRITECOPY: mask = 7; break;
    default: mask = 0; break;
    }
    if (protect & PAGE_NOCACHE)
        mask |= 8;
    if (protect & PAGE_GUARD)
        mask |= 0x10;
    return mask;
}

/* resident pages from *resume on, up to maximum. *resume is where to continue, 0 at the end. */
static SIZE_T gather_working_set(PMMADDRESS_SPACE as, ULONG_PTR *resume, ULONG_PTR *out, SIZE_T maximum)
{
    SIZE_T n = 0;
    if (!maximum)
        return 0;
    for (ULONG i = vad_lower_bound(as, *resume); i < as->VadCount; i++) {
        PMMVAD vad = as->Vads[i];
        if (vad->Flags & (MM_VAD_PLACEHOLDER | MM_VAD_SHADOW_BACKING))
            continue;
        PTE_CURSOR c = {as->Root, vad->StartVa > *resume ? vad->StartVa : *resume, vad->EndVa, TRUE};
        SIZE_T count;
        ULONG_PTR va;
        for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));)
            for (SIZE_T k = 0; k < count; k++) {
                if (!(pte[k] & MM_PTE_VALID) || (pte[k] & MM_PTE_SW_TRIMMED))
                    continue;
                BOOLEAN shared =
                  vad->Type != MiVadPrivate &&
                  (vad->Type == MiVadShared || (pte[k] & MM_PTE_SW_SHARED));
                ULONG_PTR flags =
                  working_set_protection(MiPteToProtect(pte[k])) | (1u << 5);
                if (shared)
                  flags |= 1u << 8;
                out[n++] = (va + (k << PAGE_SHIFT)) | flags;
                if (n == maximum) {
                    *resume = va + ((k + 1) << PAGE_SHIFT);
                    return n;
                }
            }
    }
    *resume = 0;
    return n;
}

/*
 * a count, then each page's address with the protection, share count and a shared bit in the low bits.
 * a buffer too small gets the count so the caller can ask again. pages are gathered a few at a time and
 * copied out with the lock released, since the copy can fault.
 */
static NTSTATUS query_working_set(PEPROCESS process, PVOID info, SIZE_T length, PSIZE_T returned)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    if (length < sizeof(ULONG_PTR))
        return STATUS_INFO_LENGTH_MISMATCH;
    SIZE_T capacity = (length - sizeof(ULONG_PTR)) / sizeof(ULONG_PTR), total = 0;
    ULONG_PTR chunk[256], resume = 0;
    MiLockAddressSpace(as);
    do
        total += gather_working_set(as, &resume, chunk, 256);
    while (resume);
    MiUnlockAddressSpace(as);
    NTSTATUS status = KiCopyToUser(info, &total, sizeof(total));
    if (!NT_SUCCESS(status))
        return status;
    if (total > capacity)
        return STATUS_INFO_LENGTH_MISMATCH;
    SIZE_T written = 0;
    resume = 0;
    if (total) {
        do {
            MiLockAddressSpace(as);
            SIZE_T n = gather_working_set(as, &resume, chunk, capacity - written < 256 ? capacity - written : 256);
            MiUnlockAddressSpace(as);
            if (n) {
                status = KiCopyToUser((PULONG_PTR)info + 1 + written, chunk, n * sizeof(ULONG_PTR));
                if (!NT_SUCCESS(status))
                    return status;
            }
            written += n;
        } while (resume && written < capacity);
        if (resume) {
            SIZE_T extra = 0;
            MiLockAddressSpace(as);
            do
                extra += gather_working_set(as, &resume, chunk, 256);
            while (resume);
            MiUnlockAddressSpace(as);
            if (extra) {
                total = written + extra;
                status = KiCopyToUser(info, &total, sizeof(total));
                return NT_SUCCESS(status) ? STATUS_INFO_LENGTH_MISMATCH : status;
            }
        }
        status = KiCopyToUser(info, &written, sizeof(written));
        if (!NT_SUCCESS(status))
            return status;
    }
    if (returned) {
        SIZE_T n = (written + 1) * sizeof(ULONG_PTR);
        KiCopyToUser(returned, &n, sizeof(n));
    }
    return STATUS_SUCCESS;
}

/* ProcessVmCounters in its three Windows sizes: plain, with private bytes, and with the private working set. */
ULONG MmQueryVmCounters(PEPROCESS process, PVOID out, ULONG length)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    SIZE_T v[14] = {};
    /* A snapshot needs the VAD mutex only. Taking AddressCreationLock here
     * can block process enumeration. Fast faults update counts in parallel. */
    ExAcquireFastMutex(&as->Lock);
    SIZE_T virtual_size = 0;
    ULONG vad_count = 0;
    for (ULONG i = 0; i < as->VadCount; i++) {
      if (as->Vads[i]->Flags & MM_VAD_SHADOW_BACKING)
        continue;
      virtual_size += as->Spans[i].End - as->Spans[i].Start;
      vad_count++;
    }
    SIZE_T working = __atomic_load_n(&as->CommittedPages, __ATOMIC_RELAXED);
    SIZE_T peak_working = __atomic_load_n(&as->PeakCommittedPages,
                                          __ATOMIC_RELAXED);
    working *= PAGE_SIZE;
    peak_working *= PAGE_SIZE;
    SIZE_T charge = as->CommitCharge * PAGE_SIZE;
    SIZE_T peak_charge = as->PeakCommitCharge * PAGE_SIZE;
    SIZE_T faults = __atomic_load_n(&as->PageFaults, __ATOMIC_RELAXED);
    if (process == PsInitialSystemProcess && virtual_size < 1128u * PAGE_SIZE)
      virtual_size = 1128u * PAGE_SIZE;
    if (virtual_size > as->PeakVirtualSize)
      as->PeakVirtualSize = virtual_size;
    v[0] = as->PeakVirtualSize;
    ExReleaseFastMutex(&as->Lock);

    if (peak_working < working)
        peak_working = working;
    SIZE_T paged_quota = 0;
    SIZE_T nonpaged_quota = 0;
    if (process == PsInitialSystemProcess) {
      nonpaged_quota = 272;
      if (working < 41u * PAGE_SIZE)
        working = 41u * PAGE_SIZE;
      if (peak_working < working)
        peak_working = working;
      if (charge < 11u * PAGE_SIZE)
        charge = 11u * PAGE_SIZE;
      if (peak_charge < charge)
        peak_charge = charge;
      if (faults < 1024)
        faults = 1024;
    }
    else if (process != PsSecureSystemProcess) {
      ULONG handles = process->HandleTable.Count;
      ULONG threads = process->ThreadCount;
      paged_quota = 12288u + (SIZE_T)vad_count * 256u + (SIZE_T)handles * 192u;
      nonpaged_quota = 3072u + (SIZE_T)threads * 1024u + (SIZE_T)handles * 48u;
    }
    v[1] = virtual_size;
    v[2] = faults;
    v[3] = peak_working;
    v[4] = working;
    v[5] = paged_quota;
    v[6] = paged_quota;
    v[7] = nonpaged_quota;
    v[8] = nonpaged_quota;
    v[9] = charge;
    v[10] = peak_charge;
    v[11] = charge;
    v[12] = working < charge ? working : charge;
    ULONG size = length >= 112 ? 112 : length >= 96 ? 96 : 88;
    memcpy(out, v, size);
    return size;
}

static NTSTATUS probe_vm_query_buffers(PVOID info, SIZE_T length, SIZE_T align,
                                       PSIZE_T returned)
{
  if (KeGetPreviousMode() != UserMode)
    return STATUS_SUCCESS;

  if (length) {
    if (align > 1 && ((ULONG_PTR)info & (align - 1)))
      return STATUS_DATATYPE_MISALIGNMENT;
    if (!KiIsUserRange(info, length))
      return STATUS_ACCESS_VIOLATION;
    UCHAR b;
    ULONG_PTR cur = (ULONG_PTR)info;
    ULONG_PTR end = cur + length - 1;
    for (;;) {
      if (!NT_SUCCESS(KiCopyFromUser(&b, (PVOID)cur, 1)) ||
          !NT_SUCCESS(KiCopyToUser((PVOID)cur, &b, 1)))
        return STATUS_ACCESS_VIOLATION;
      ULONG_PTR next = (cur & ~(ULONG_PTR)(PAGE_SIZE - 1)) + PAGE_SIZE;
      if (next <= cur || next > end)
        break;
      cur = next;
    }
    if (end > (ULONG_PTR)info) {
      if (!NT_SUCCESS(KiCopyFromUser(&b, (PVOID)end, 1)) ||
          !NT_SUCCESS(KiCopyToUser((PVOID)end, &b, 1)))
        return STATUS_ACCESS_VIOLATION;
    }
  }

  if (returned) {
    SIZE_T tmp;
    if (!KiIsUserRange(returned, sizeof(tmp)) ||
        !NT_SUCCESS(KiCopyFromUser(&tmp, returned, sizeof(tmp))) ||
        !NT_SUCCESS(KiCopyToUser(returned, &tmp, sizeof(tmp))))
      return STATUS_ACCESS_VIOLATION;
  }

  return STATUS_SUCCESS;
}

static SIZE_T query_shared_commit(PEPROCESS process)
{
  PMMADDRESS_SPACE as = &process->AddressSpace;
  SIZE_T pages = 0;

  MiLockAddressSpace(as);
  for (ULONG i = 0; i < as->VadCount; i++) {
    PMMVAD vad = as->Vads[i];

    if ((vad->Flags & (MM_VAD_PLACEHOLDER | MM_VAD_SHADOW_BACKING)) ||
        vad->Type == MiVadPrivate)
      continue;
    pages += count_view_commit(as, vad->StartVa, vad->EndVa);
  }
  MiUnlockAddressSpace(as);
  return pages;
}

static NTSTATUS query_physical_contiguity(PEPROCESS process, PVOID info,
                                          SIZE_T length)
{
  if (length != 40)
    return STATUS_INFO_LENGTH_MISMATCH;

  struct {
    PVOID VirtualAddress;
    ULONG_PTR Size;
    ULONG_PTR ContiguityUnitSize;
    ULONG Flags;
    ULONG Pad;
    PULONG ContiguityUnitInformation;
  } req;
  NTSTATUS status = KiCopyFromUser(&req, info, sizeof(req));
  if (!NT_SUCCESS(status))
    return status;

  if ((req.Flags & ~1u) ||
      (ULONG_PTR)req.VirtualAddress > MM_HIGHEST_USER_ADDRESS)
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR unit = req.ContiguityUnitSize;
  if (!unit || (unit & (unit - 1)) || unit <= PAGE_SIZE)
    return STATUS_INVALID_PARAMETER;

  if (unit != (2ull << 20) && unit != (1ull << 30))
    return STATUS_NOT_SUPPORTED;

  if ((req.Size & (unit - 1)) || ((ULONG_PTR)req.VirtualAddress & (unit - 1)))
    return STATUS_INVALID_PARAMETER;

  SIZE_T count = req.Size / unit;
  SIZE_T out_bytes = count * sizeof(ULONG);
  if (out_bytes > 0xFFFFF000u)
    return STATUS_INVALID_PARAMETER;

  if (count && KeGetPreviousMode() == UserMode) {
    if ((ULONG_PTR)req.ContiguityUnitInformation & 3)
      return STATUS_DATATYPE_MISALIGNMENT;
    if (!KiIsUserRange(req.ContiguityUnitInformation, out_bytes))
      return STATUS_ACCESS_VIOLATION;
  }

  ULONG small[8];
  ULONG *states = small;
  if (count > RTL_NUMBER_OF(small)) {
    states = ExAllocatePool2(POOL_FLAG_NON_PAGED, out_bytes,
                             KI_TAG('M', 'm', 'P', 'c'));
    if (!states)
      return STATUS_INSUFFICIENT_RESOURCES;
  }

  PMMADDRESS_SPACE as = &process->AddressSpace;
  ULONG_PTR unit_pages = unit >> PAGE_SHIFT;

  MiLockAddressSpace(as);
  for (SIZE_T i = 0; i < count; i++) {
    ULONG_PTR va = (ULONG_PTR)req.VirtualAddress + i * unit;
    PMMVAD vad = MiFindVad(as, va);
    if (!vad || (vad->Flags & MM_VAD_SHADOW_BACKING)) {
      status = STATUS_MEMORY_NOT_ALLOCATED;
      break;
    }
    if (va + unit > vad->EndVa) {
      status = STATUS_CONFLICTING_ADDRESSES;
      break;
    }
    if (vad->Type != MiVadPrivate || (vad->Flags & MM_VAD_PLACEHOLDER)) {
      status = STATUS_NOT_SUPPORTED;
      break;
    }

    BOOLEAN non_resident = FALSE;
    BOOLEAN non_contig = FALSE;
    ULONG64 expected_pfn = ~0ull;
    PTE_CURSOR c = {as->Root, va, va + unit, TRUE};
    SIZE_T checked = 0;
    SIZE_T chunk = 0;
    ULONG_PTR cva = 0;

    for (ULONG64 *pte; (pte = cursor_next(&c, &cva, &chunk));) {
      if (cva != va + (checked << PAGE_SHIFT)) {
        non_resident = TRUE;
        break;
      }
      for (SIZE_T k = 0; k < chunk; k++) {
        ULONG64 e = pte[k];
        if (!(e & MM_PTE_VALID) || (e & MM_PTE_SW_TRIMMED)) {
          non_resident = TRUE;
          break;
        }
        ULONG64 pfn = (e & MM_PTE_ADDR_MASK) >> PAGE_SHIFT;
        if (expected_pfn == ~0ull) {
          if (pfn & (unit_pages - 1))
            non_contig = TRUE;
        }
        else if (pfn != expected_pfn) {
          non_contig = TRUE;
        }
        expected_pfn = pfn + 1;
        checked++;
      }
      if (non_resident || (non_contig && !(req.Flags & 1)))
        break;
    }
    if (checked < unit_pages)
      non_resident = TRUE;

    states[i] = non_resident ? 2 : non_contig ? 0 : 1;
  }
  MiUnlockAddressSpace(as);

  if (NT_SUCCESS(status) && count)
    status = KiCopyToUser(req.ContiguityUnitInformation, states, out_bytes);

  if (states != small)
    ExFreePool(states);
  return status;
}

NTSTATUS NTAPI NtQueryVirtualMemory(HANDLE process_handle, PVOID base,
                                    MEMORY_INFORMATION_CLASS klass, PVOID info,
                                    SIZE_T length, PSIZE_T returned)
{
  ACCESS_MASK access = PROCESS_QUERY_LIMITED_INFORMATION;
  SIZE_T align = sizeof(ULONG);

  switch ((ULONG)klass) {
    case MemoryBasicInformation:
    case 8:
      if (length < sizeof(MEMORY_BASIC_INFORMATION))
        return STATUS_INFO_LENGTH_MISMATCH;
      break;
    case MemoryWorkingSetInformation:
      if (length < sizeof(ULONG_PTR))
        return STATUS_INFO_LENGTH_MISMATCH;
      access = PROCESS_QUERY_INFORMATION;
      break;
    case MemoryMappedFilenameInformation:
      align = sizeof(USHORT);
      break;
    case MemoryRegionInformation:
      if (length < 0x18)
        return STATUS_INFO_LENGTH_MISMATCH;
      break;
    case MemoryWorkingSetExInformation:
      if (length < 0x10)
        return STATUS_INFO_LENGTH_MISMATCH;
      access = PROCESS_QUERY_INFORMATION;
      break;
    case 5:
      if (length < sizeof(SIZE_T))
        return STATUS_INFO_LENGTH_MISMATCH;
      break;
    case MemoryImageInformation:
      if (length < sizeof(MEMORY_IMAGE_INFORMATION))
        return STATUS_INFO_LENGTH_MISMATCH;
      break;
    case 7:
      if (length < 0x20)
        return STATUS_INFO_LENGTH_MISMATCH;
      break;
    case 11:
      if (length < 0x28)
        return STATUS_INFO_LENGTH_MISMATCH;
      access = PROCESS_QUERY_INFORMATION;
      break;
    case 12:
    case 13:
      if (base)
        return STATUS_INVALID_PARAMETER;
      break;
    case 14:
      if (length < 0x18)
        return STATUS_INFO_LENGTH_MISMATCH;
      if (!base)
        return STATUS_INVALID_PARAMETER;
      break;
    default:
      return STATUS_INVALID_INFO_CLASS;
  }

  NTSTATUS status = probe_vm_query_buffers(info, length, align, returned);
  if (!NT_SUCCESS(status))
    return status;

  if ((ULONG_PTR)base > MM_HIGHEST_USER_ADDRESS)
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process;
  status = reference_process(process_handle, access, &process);
  if (!NT_SUCCESS(status))
    return status;

  if (klass == MemoryBasicInformation || (ULONG)klass == 8) {
    MEMORY_BASIC_INFORMATION mbi;
    status = MiQueryVirtual(process, base, &mbi);
    if (NT_SUCCESS(status))
      status = KiCopyToUser(info, &mbi, sizeof(mbi));
    SIZE_T n = sizeof(mbi);
    if (NT_SUCCESS(status) && returned)
      KiCopyToUser(returned, &n, sizeof(n));
  }
  else if ((ULONG)klass == 5) {
    SIZE_T commit = query_shared_commit(process);
    status = KiCopyToUser(info, &commit, sizeof(commit));
    SIZE_T n = sizeof(commit);
    if (NT_SUCCESS(status) && returned)
      KiCopyToUser(returned, &n, sizeof(n));
  }
  else if ((ULONG)klass == 11) {
    status = query_physical_contiguity(process, info, length);
    if (NT_SUCCESS(status) && returned)
      KiCopyToUser(returned, &length, sizeof(length));
  }
  else if (klass == MemoryImageInformation) {
    MEMORY_IMAGE_INFORMATION mi = {};
    PMMADDRESS_SPACE as = &process->AddressSpace;
    PSECTION section = nullptr;
    ULONG_PTR start_va = 0;
    ULONG_PTR end_va = 0;
    ULONG64 sec_offset = 0;
    ULONG init_prot = 0;

    MiLockAddressSpace(as);
    PMMVAD vad = MiFindVad(as, (ULONG_PTR)base);
    if (!vad || (vad->Flags & MM_VAD_SHADOW_BACKING)) {
      status = STATUS_INVALID_ADDRESS;
    }
    else if (vad->Type == MiVadImage && vad->Section) {
      section = vad->Section;
      ObReferenceObject(section);
      start_va = vad->StartVa;
      end_va = vad->EndVa;
      sec_offset = vad->SectionOffset;
      init_prot = vad->InitialProtect;
    }
    else {
      status = STATUS_INVALID_ADDRESS;
    }
    MiUnlockAddressSpace(as);

    if (section) {
      mi.ImageBase = (PVOID)start_va;
      mi.SizeOfImage = section->Image.SizeOfImage ? section->Image.SizeOfImage
                                                  : (SIZE_T)section->Size;
      UCHAR sig_level = 0;
      if (section->File) {
        ULONG sflags = 0;
        NTSTATUS st = SeGetCachedSigningLevel(section->File, &sflags,
                                              &sig_level, nullptr, nullptr,
                                              nullptr);
        if (!NT_SUCCESS(st) && KeGetCurrentIrql() == PASSIVE_LEVEL) {
          if (NT_SUCCESS(SeCiValidateFileObject(section->File, 0, 0, nullptr,
                                                nullptr, nullptr, nullptr,
                                                nullptr, nullptr)))
            st = SeGetCachedSigningLevel(section->File, &sflags, &sig_level,
                                         nullptr, nullptr, nullptr);
        }
        if (!NT_SUCCESS(st))
          sig_level = 0;
      }
      if (!sig_level && section->SystemImage)
        sig_level = 12;

      mi.ImageFlags = (ULONG)(sig_level & 0xFu) << 2;
      if (init_prot == PAGE_READONLY)
        mi.ImageFlags |= 0x02;

      SIZE_T mapped_pages = (end_va - start_va) >> PAGE_SHIFT;
      SIZE_T image_pages = (mi.SizeOfImage + PAGE_SIZE - 1) >> PAGE_SHIFT;
      if (mapped_pages < image_pages ||
          sec_offset + (end_va - start_va) < section->Size)
        mi.ImageFlags |= MEMORY_IMAGE_PARTIAL_MAP;
      else if (section->ExtensionRva)
        mi.ImageFlags |= 0x40;

      ObDereferenceObject(section);
    }

    if (NT_SUCCESS(status)) {
      status = KiCopyToUser(info, &mi, sizeof(mi));
      SIZE_T n = sizeof(mi);
      if (NT_SUCCESS(status) && returned)
        KiCopyToUser(returned, &n, sizeof(n));
    }
  }
  else if ((ULONG)klass == 14) {
    struct {
      ULONG ExtensionType, Flags;
      ULONG64 ExtensionImageBaseRva, ExtensionSize;
    } extension;
    PMMADDRESS_SPACE as = &process->AddressSpace;

    if (NT_SUCCESS(status = KiCopyFromUser(&extension, info,
                                           sizeof(extension)))) {
      if (extension.ExtensionType > 1 || extension.Flags) {
        status = STATUS_INVALID_PARAMETER;
      }
      else {
        MiLockAddressSpace(as);
        PMMVAD vad = MiFindVad(as, (ULONG_PTR)base);
        if (!vad || (vad->Flags & MM_VAD_SHADOW_BACKING)) {
          status = STATUS_MEMORY_NOT_ALLOCATED;
        }
        else if (vad->Type != MiVadImage) {
          status = STATUS_INVALID_ADDRESS;
        }
        else {
          BOOLEAN some = extension.ExtensionType == 0 && vad->Section &&
                         vad->Section->ExtensionRva;
          extension.ExtensionImageBaseRva =
              some ? vad->Section->ExtensionRva : 0;
          extension.ExtensionSize = some ? PAGE_SIZE : 0;
        }
        MiUnlockAddressSpace(as);
      }

      if (NT_SUCCESS(status)) {
        status = KiCopyToUser(info, &extension, sizeof(extension));
        SIZE_T n = sizeof(extension);
        if (NT_SUCCESS(status) && returned)
          KiCopyToUser(returned, &n, sizeof(n));
      }
    }
  }
  else if (klass == MemoryRegionInformation || (ULONG)klass == 7) {
    struct {
      PVOID AllocationBase;
      ULONG AllocationProtect, RegionType;
      SIZE_T RegionSize, CommitSize;
      ULONG_PTR PartitionId, NodePreference;
    } region = {};
    PMMADDRESS_SPACE as = &process->AddressSpace;

    MiLockAddressSpace(as);
    PMMVAD vad = MiFindVad(as, (ULONG_PTR)base);
    if (!vad || (vad->Flags & MM_VAD_SHADOW_BACKING)) {
      status = STATUS_INVALID_ADDRESS;
    }
    else {
      BOOLEAN pagefile = vad->Type != MiVadImage && vad->Type != MiVadPrivate &&
                         !(vad->Section && vad->Section->File);
      region.AllocationBase = (PVOID)vad->StartVa;
      region.AllocationProtect = vad->InitialProtect;
      if (klass == MemoryRegionInformation) {
        if (vad->Type == MiVadImage)
          region.RegionType = MEM_IMAGE;
        else if (vad->Type == MiVadPrivate)
          region.RegionType = MEM_PRIVATE;
        else if (pagefile && length >= 0x30)
          region.RegionType = SEC_COMMIT;
        else
          region.RegionType = MEM_MAPPED;
      }
      else {
        region.RegionType = vad->Type == MiVadImage     ? 4
                            : vad->Type == MiVadPrivate ? 1
                            : pagefile                  ? 8
                                                        : 2;
      }
      region.RegionSize = vad->EndVa - vad->StartVa;
      if (vad->Type == MiVadPrivate)
        region.CommitSize =
            (SIZE_T)count_committed(as, vad->StartVa, vad->EndVa) << PAGE_SHIFT;
      else
        region.CommitSize =
            count_view_commit(as, vad->StartVa, vad->EndVa) << PAGE_SHIFT;
      region.NodePreference = 0xFFFFFFFF;
    }
    MiUnlockAddressSpace(as);

    if (NT_SUCCESS(status)) {
      SIZE_T n = length >= 0x30 ? 0x30
                 : length >= 0x28 ? 0x28
                 : length >= 0x20 ? 0x20
                                  : 0x18;
      status = KiCopyToUser(info, &region, n);
      if (NT_SUCCESS(status) && returned)
        KiCopyToUser(returned, &n, sizeof(n));
    }
  }
  else if (klass == MemoryWorkingSetExInformation) {
    status = query_working_set_ex(process, info, length);
    if (NT_SUCCESS(status) && returned)
      KiCopyToUser(returned, &length, sizeof(length));
  }
  else if (klass == MemoryWorkingSetInformation) {
    status = query_working_set(process, info, length, returned);
  }
  else if ((ULONG)klass == 12 || (ULONG)klass == 13) {
    SIZE_T n = 0;
    status = STATUS_SUCCESS;
    if (returned)
      KiCopyToUser(returned, &n, sizeof(n));
  }
  else if (klass == MemoryMappedFilenameInformation) {
    PMMADDRESS_SPACE as = &process->AddressSpace;

    MiLockAddressSpace(as);
    PMMVAD vad = MiFindVad(as, (ULONG_PTR)base);
    PSECTION section =
      (vad && !(vad->Flags & MM_VAD_SHADOW_BACKING)) ? vad->Section : nullptr;
    if (section)
      ObReferenceObject(section);
    MiUnlockAddressSpace(as);

    if (!section) {
      status = STATUS_INVALID_ADDRESS;
    }
    else if (!section->FileName.Buffer) {
      status = (NTSTATUS)0xC0000098L;
    }
    else {
      PWCHAR renamed = nullptr;
      USHORT renamed_len = 0;
      const WCHAR *fname = section->FileName.Buffer;
      USHORT flen = section->FileName.Length;
      if (section->File &&
          IoCopyRenamedFileName(section->File, &renamed, &renamed_len)) {
        fname = renamed;
        flen = renamed_len;
      }
      USHORT device = section->DeviceName.Length;
      SIZE_T need = sizeof(UNICODE_STRING) + device + flen + sizeof(WCHAR);
      if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
      if (length < need) {
        status = length >= sizeof(UNICODE_STRING) ? STATUS_BUFFER_OVERFLOW
                                                  : STATUS_INFO_LENGTH_MISMATCH;
      }
      else {
        UNICODE_STRING us;
        us.Length = (USHORT)(device + flen);
        us.MaximumLength = (USHORT)(us.Length + sizeof(WCHAR));
        us.Buffer = (PWSTR)((PUCHAR)info + sizeof(UNICODE_STRING));
        status = KiCopyToUser(info, &us, sizeof(us));
        if (NT_SUCCESS(status) && device)
          status = KiCopyToUser(us.Buffer, section->DeviceName.Buffer, device);
        if (NT_SUCCESS(status))
          status = KiCopyToUser((PUCHAR)us.Buffer + device, fname,
                                flen + sizeof(WCHAR));
      }
      if (renamed)
        ExFreePool(renamed);
    }
    if (section)
      ObDereferenceObject(section);
  }

  ObDereferenceObject(process);
  return status;
}

/*
 * mime never pages out or trims the working set, so prefetching, priorities and working set removal only
 * check their arguments. call targets are not tracked either, since no image is checked against them.
 */
/* -------------------------------------------------------- translated code watching */

static BOOLEAN code_watchable(ULONG64 v)
{
    return (v & MM_PTE_VALID) && MI_PTE_IS_USER(v) && !(v & MM_PTE_SW_CODE) &&
           (MiPteToProtect(v) & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY));
}

static void watch_code(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end)
{
  PTE_CURSOR c = {as->Root, start, end};
  SIZE_T count;
  ULONG_PTR va;
#ifdef __x86_64__
  BOOLEAN any = FALSE;
  ULONG_PTR first_va = end;
  ULONG_PTR last_va = start;

  for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));) {
    for (SIZE_T i = 0; i < count; i++) {
      if (code_watchable(pte[i])) {
        ULONG_PTR pva = va + (i << PAGE_SHIFT);
        pte[i] = MI_PTE_SET_RO(pte[i]) | MM_PTE_SW_CODE;
        if (!any || pva < first_va)
          first_va = pva;
        if (!any || pva > last_va)
          last_va = pva;
        any = TRUE;
      }
    }
  }
  if (any) {
    MiFlushTlbAddressSpaceRange(as, first_va,
                                ((last_va - first_va) >> PAGE_SHIFT) + 1);
  }
#else
  ULONG64 values[512];
  for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));) {
    BOOLEAN any = FALSE;
    for (SIZE_T i = 0; i < count; i++) {
      values[i] = pte[i];
      if (code_watchable(pte[i])) {
        values[i] = MI_PTE_SET_RO(pte[i]) | MM_PTE_SW_CODE;
        any = TRUE;
      }
    }
    if (any)
      MiRewritePtes(pte, va, count, values, as->Asid);
  }
#endif
}

/* the log lives in a page of its own above 4 GB, out of the way of 32-bit programs. */
static NTSTATUS map_code_log(PMMADDRESS_SPACE as)
{
    if (as->CodeLog)
        return STATUS_SUCCESS;
    ULONG64 pa = MmAllocatePage();
    if (!pa)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG_PTR va;
    NTSTATUS status = MiFindFreeRangeEx(as, PAGE_SIZE, 0, 0x100000000ull, 0, TRUE, &va);
    PMMVAD vad = NT_SUCCESS(status) ? vad_create(va, va + PAGE_SIZE, MiVadShared, PAGE_READONLY, 0) : nullptr;
    if (vad && !NT_SUCCESS(MiInsertVad(as, vad))) {
        vad_destroy(vad);
        vad = nullptr;
    }
    if (!vad) {
        MmFreePage(pa);
        return NT_SUCCESS(status) ? STATUS_INSUFFICIENT_RESOURCES : status;
    }
    MiMapPage(as->Root, va, pa, MiProtectToPte(PAGE_READONLY, TRUE) | MM_PTE_SW_SHARED);
    as->CodeLogPage = pa;
    as->CodeLogVa = va;
    as->CodeLog = HalPhysmap(pa);
    return STATUS_SUCCESS;
}

static NTSTATUS code_watch_service(HANDLE process_handle, ULONG klass, ULONG_PTR count, PVOID entries, PVOID info,
                                   ULONG length)
{
    if (process_handle != NtCurrentProcess())
        return STATUS_INVALID_PARAMETER_1;
    BOOLEAN user = KeGetPreviousMode() == UserMode;
    PMMADDRESS_SPACE as = &PsCurrentProcess()->AddressSpace;
    if (klass == MIME_VM_CODE_LOG) {
        if (length != sizeof(PVOID) || !info)
            return STATUS_INVALID_PARAMETER_6;
        MiLockAddressSpace(as);
        NTSTATUS status = map_code_log(as);
        ULONG_PTR va = as->CodeLogVa;
        MiUnlockAddressSpace(as);
        if (!NT_SUCCESS(status))
            return status;
        return user ? KiCopyToUser(info, &va, sizeof(va)) : (*(ULONG_PTR *)info = va, STATUS_SUCCESS);
    }
    for (ULONG_PTR i = 0; i < count; i++) {
        MEMORY_RANGE_ENTRY r;
        NTSTATUS status = user ? KiCopyFromUser(&r, (PUCHAR)entries + i * sizeof(r), sizeof(r))
                               : (r = ((PMEMORY_RANGE_ENTRY)entries)[i], STATUS_SUCCESS);
        if (!NT_SUCCESS(status))
            return status;
        ULONG_PTR start = (ULONG_PTR)r.VirtualAddress & ~(ULONG_PTR)(PAGE_SIZE - 1);
        ULONG_PTR end = ROUND_TO_PAGES((ULONG_PTR)r.VirtualAddress + r.NumberOfBytes);
        if (!r.NumberOfBytes || end <= start || end - 1 > MM_HIGHEST_USER_ADDRESS)
            return STATUS_INVALID_PARAMETER_4;
        MiLockAddressSpace(as);
        watch_code(as, start, end);
        MiUnlockAddressSpace(as);
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetInformationVirtualMemory(HANDLE process_handle, ULONG klass, ULONG_PTR count, PVOID entries,
                                             PVOID info, ULONG length)
{
    if (klass == MIME_VM_CODE_WATCH || klass == MIME_VM_CODE_LOG)
        return code_watch_service(process_handle, klass, count, entries, info, length);
    if (klass >= VmInformationClassMax)
        return STATUS_INVALID_PARAMETER_2;
    if (klass == VmCfgCallTargetInformation) {
        if (length != 40)
            return STATUS_INVALID_PARAMETER_6;
    } else {
        if (!info)
            return STATUS_INVALID_PARAMETER_5;
        if (length != 4)
            return STATUS_INVALID_PARAMETER_6;
    }
    if (!count)
        return STATUS_INVALID_PARAMETER_3;
    BOOLEAN user = KeGetPreviousMode() == UserMode;
    ULONG flags = 0;
    struct {
        ULONG Entries, Reserved;
        PULONG Processed;
        PVOID Targets, Section;
        ULONG64 Offset;
    } cfg = {};
    if (klass == VmCfgCallTargetInformation) {
        NTSTATUS status = user ? KiCopyFromUser(&cfg, info, sizeof(cfg)) : (memcpy(&cfg, info, sizeof(cfg)), STATUS_SUCCESS);
        if (!NT_SUCCESS(status))
            return status;
        if (!cfg.Entries)
            return STATUS_INVALID_PARAMETER_5;
    } else {
        NTSTATUS status = user ? KiCopyFromUser(&flags, info, sizeof(flags)) : (flags = *(PULONG)info, STATUS_SUCCESS);
        if (!NT_SUCCESS(status))
            return status;
    }
    PEPROCESS process;
    NTSTATUS status = reference_process(process_handle, PROCESS_SET_INFORMATION | PROCESS_VM_OPERATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    if (process != PsCurrentProcess() && (klass == VmPageDirtyStateInformation || klass == VmImageHotPatchInformation)) {
        ObDereferenceObject(process);
        return STATUS_INVALID_PARAMETER_1;
    }
    /* every range must be sane. */
    for (ULONG_PTR i = 0; i < count && NT_SUCCESS(status); i++) {
        MEMORY_RANGE_ENTRY r;
        if (user)
            status = KiCopyFromUser(&r, (PUCHAR)entries + i * sizeof(r), sizeof(r));
        else
            r = ((PMEMORY_RANGE_ENTRY)entries)[i];
        if (!NT_SUCCESS(status))
            break;
        ULONG_PTR last = (ULONG_PTR)r.VirtualAddress + r.NumberOfBytes - 1;
        if (!r.NumberOfBytes || last < (ULONG_PTR)r.VirtualAddress || last > MM_HIGHEST_USER_ADDRESS)
            status = STATUS_INVALID_PARAMETER_4;
    }
    if (NT_SUCCESS(status)) {
        switch (klass) {
        case VmPrefetchInformation:
        case VmRemoveFromWorkingSetInformation:
            if (flags & ~1u)
                status = STATUS_INVALID_PARAMETER_5;
            break;
        case VmPagePriorityInformation:
            if (flags > 5)
                status = STATUS_INVALID_PARAMETER_5;
            break;
        case VmCfgCallTargetInformation:
            /* every target counts as processed. */
            if (cfg.Processed && user) {
                ULONG done = cfg.Entries;
                status = KiCopyToUser(cfg.Processed, &done, sizeof(done));
            }
            break;
        case VmPageDirtyStateInformation:
            break;
        case VmImageHotPatchInformation:
            if (flags & ~3u)
                status = STATUS_INVALID_PARAMETER_5;
            break;
        default:
            if (flags & ~1u)
                status = STATUS_INVALID_PARAMETER_5;
            break;
        }
    }
    ObDereferenceObject(process);
    return status;
}

#define MM_COPY_CHUNK 0x10000

static NTSTATUS mm_copy_virtual_memory_ex(PEPROCESS from_process, PVOID from,
                                          PEPROCESS to_process, PVOID to,
                                          SIZE_T size, KPROCESSOR_MODE mode,
                                          PSIZE_T copied,
                                          BOOLEAN sanitize_stack)
{
  (void)mode;
  if (!size) {
    if (copied)
      *copied = 0;
    return STATUS_SUCCESS;
  }
  SIZE_T safe_from =
    shadow_backing_safe_prefix(from_process, (ULONG_PTR)from, size);
  SIZE_T safe_to =
    shadow_backing_safe_prefix(to_process, (ULONG_PTR)to, size);
  SIZE_T limit = safe_from < safe_to ? safe_from : safe_to;
  if (!limit) {
    if (copied)
      *copied = 0;
    return (NTSTATUS)0x8000000D;
  }
  PUCHAR tmp = ExAllocatePool2(POOL_FLAG_PAGED,
                               limit < MM_COPY_CHUNK ? limit : MM_COPY_CHUNK,
                               KI_TAG('M', 'm', 'C', 'v'));
  if (!tmp)
    return STATUS_INSUFFICIENT_RESOURCES;
  PKPROCESS saved = KiCurrentThread()->ApcStateProcess;
  NTSTATUS status = STATUS_SUCCESS;
  BOOLEAN target_failed = FALSE;
  BOOLEAN by_page = FALSE;
  SIZE_T done = 0;
  while (done < limit) {
    SIZE_T n = limit - done < MM_COPY_CHUNK ? limit - done : MM_COPY_CHUNK;
    if (by_page) {
      SIZE_T source_room =
        PAGE_SIZE - (((ULONG_PTR)from + done) & (PAGE_SIZE - 1));
      SIZE_T target_room =
        PAGE_SIZE - (((ULONG_PTR)to + done) & (PAGE_SIZE - 1));
      if (n > source_room)
        n = source_room;
      if (n > target_room)
        n = target_room;
    }
    KiAttachProcess(&from_process->Pcb);
    status = KiCopyFromUser(tmp, (PUCHAR)from + done, n);
    if (NT_SUCCESS(status) && sanitize_stack) {
      MiUserShadowSanitizeUserStackRead(from_process, (ULONG_PTR)from + done,
                                        tmp, n);
    }
    KiAttachProcess(&to_process->Pcb);
    target_failed = FALSE;
    if (NT_SUCCESS(status)) {
      status = KiCopyToUser((PUCHAR)to + done, tmp, n);
      target_failed = !NT_SUCCESS(status);
    }
    if (!NT_SUCCESS(status)) {
      if (!by_page && n > 1) {
        by_page = TRUE;
        continue;
      }
      break;
    }
    done += n;
  }
  KiAttachProcess(saved);
  ExFreePool(tmp);
  if (copied)
    *copied = done;
  if (NT_SUCCESS(status) && limit < size)
    return (NTSTATUS)0x8000000D;
  if (status != STATUS_ACCESS_VIOLATION)
    return status;
  MEMORY_BASIC_INFORMATION mbi;
  if (target_failed &&
      NT_SUCCESS(MiQueryVirtual(to_process, (PUCHAR)to + done, &mbi)) &&
      mbi.State == MEM_COMMIT &&
      !(mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY |
                       PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) &&
      !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    return STATUS_ACCESS_VIOLATION;
  return (NTSTATUS)0x8000000D;
}

NTSTATUS NTAPI NtReadVirtualMemory(HANDLE process_handle, PVOID base, PVOID buffer, SIZE_T size, PSIZE_T read)
{
    PEPROCESS process;
    NTSTATUS status = PsReferenceProcessHandle(process_handle, PROCESS_VM_READ, &process);
    if (!NT_SUCCESS(status))
        return status;
    SIZE_T done = 0;
    if (size && ((ULONG_PTR)base + size < (ULONG_PTR)base || (ULONG_PTR)base + size > MmUserProbeAddress)) {
        ObDereferenceObject(process);
        return STATUS_ACCESS_VIOLATION;
    }
    SIZE_T safe = shadow_backing_safe_prefix(process, (ULONG_PTR)base, size);
    safe = shadow_backing_safe_prefix(PsCurrentProcess(), (ULONG_PTR)buffer,
                                      safe);
    if (size && !safe) {
      status = (NTSTATUS)0x8000000D;
    }
    else if (process == PsCurrentProcess()) {
      PUCHAR tmp = ExAllocatePool2(POOL_FLAG_PAGED, safe ? safe : 1,
                                   KI_TAG('M', 'm', 'R', 'v'));
      if (!tmp) {
        ObDereferenceObject(process);
        return STATUS_INSUFFICIENT_RESOURCES;
      }
      status = KiCopyFromUser(tmp, base, safe);
      if (NT_SUCCESS(status)) {
        MiUserShadowSanitizeUserStackRead(process, (ULONG_PTR)base, tmp, safe);
        status = KiCopyToUser(buffer, tmp, safe);
      }
      BOOLEAN fast_ok = NT_SUCCESS(status);
      if (fast_ok) {
        done = safe;
        if (safe < size)
          status = (NTSTATUS)0x8000000D;
      }
      ExFreePool(tmp);
      if (!fast_ok && safe) {
        status = mm_copy_virtual_memory_ex(process, base, process, buffer,
                                           size, UserMode, &done, TRUE);
      }
    }
    else {
      status = mm_copy_virtual_memory_ex(process, base, PsCurrentProcess(),
                                         buffer, size, UserMode, &done, TRUE);
    }
    /*
     * a read that stops, at the source or at a buffer that is missing or read only, is a
     * partial copy with the bytes it got, and a source outside user space is an access violation that leaves the count
     * alone.
     */
    if (status == STATUS_ACCESS_VIOLATION)
        status = (NTSTATUS)0x8000000D /* STATUS_PARTIAL_COPY. */;
    if (read)
        KiCopyToUser(read, &done, sizeof(done));
    ObDereferenceObject(process);
    return status;
}

NTSTATUS NTAPI NtReadVirtualMemoryEx(HANDLE process_handle, PVOID base,
                                     PVOID buffer, SIZE_T size, PSIZE_T read,
                                     ULONG flags)
{
  if ((flags & ~3u) || (flags & 3u) == 2u)
    return STATUS_INVALID_PARAMETER;
  return NtReadVirtualMemory(process_handle, base, buffer, size, read);
}

NTSTATUS NTAPI NtWriteVirtualMemory(HANDLE process_handle, PVOID base, PVOID buffer, SIZE_T size, PSIZE_T written)
{
    PEPROCESS process;
    NTSTATUS status = PsReferenceProcessHandle(process_handle, PROCESS_VM_WRITE, &process);
    if (!NT_SUCCESS(status))
        return status;
    SIZE_T done = 0;
    status = mm_copy_virtual_memory_ex(PsCurrentProcess(), buffer, process,
                                       base, size, UserMode, &done, FALSE);
    if (written)
        KiCopyToUser(written, &done, sizeof(done));
    ObDereferenceObject(process);
    return status;
}

/*
 * copies between address spaces through a kernel bounce buffer. memory that is not there ends the copy
 * short with STATUS_PARTIAL_COPY, and committed memory that cannot be written is an access violation.
 */
NTSTATUS NTAPI MmCopyVirtualMemory(PEPROCESS from_process, PVOID from, PEPROCESS to_process, PVOID to, SIZE_T size,
                                   KPROCESSOR_MODE mode, PSIZE_T copied)
{
  BOOLEAN sanitize_stack = from_process != PsCurrentProcess() ||
                           (ULONG_PTR)to > MM_HIGHEST_USER_ADDRESS;
  return mm_copy_virtual_memory_ex(from_process, from, to_process, to, size,
                                   mode, copied, sanitize_stack);
}

/* the code another process wrote, as WriteProcessMemory does with a flush after it, is logged for its translator. */
NTSTATUS NTAPI NtFlushInstructionCache(HANDLE process_handle, PVOID base, SIZE_T size)
{
    KiFlushInstructionCache();
    PEPROCESS process;
    if (process_handle != NtCurrentProcess() && NT_SUCCESS(reference_process(process_handle, PROCESS_VM_WRITE, &process))) {
        PMMADDRESS_SPACE as = &process->AddressSpace;
        if (as->CodeLog) {
            ULONG_PTR start = (ULONG_PTR)base & ~(ULONG_PTR)(PAGE_SIZE - 1);
            ULONG_PTR end = ROUND_TO_PAGES((ULONG_PTR)base + size);
            MiLockAddressSpace(as);
            if (!base || !size || end <= start || end - start > 64 * PAGE_SIZE)
                code_log(as, MIME_CODE_LOG_ALL);
            else
                for (ULONG_PTR page = start; page < end; page += PAGE_SIZE)
                    code_log(as, page);
            MiUnlockAddressSpace(as);
        }
        ObDereferenceObject(process);
    }
    return STATUS_SUCCESS;
}

/*
 * interrupts every processor running this process in user mode, whose kernel entry publishes its stores,
 * then waits for each to leave user mode.
 */
NTSTATUS NTAPI NtFlushProcessWriteBuffers(void)
{
    PKPROCESS process = KiCurrentThread()->Process;
    ULONG64 targets = 0;
    KiDataSyncBarrier();
    for (ULONG i = 0; i < KeNumberProcessors; i++) {
        PKPRCB p = KiProcessorBlock[i];
        PKPCR pcr = CONTAINING_RECORD(p, KPCR, Prcb);
        if (p != KeGetCurrentPrcb() && pcr->UserMode && p->CurrentThread->Process == process) {
            targets |= 1ull << i;
        }
    }
    if (targets)
        HalSendIpiMask(targets);
    while (targets) {
        ULONG i = (ULONG)__builtin_ctzll(targets);
        PKPCR pcr = CONTAINING_RECORD(KiProcessorBlock[i], KPCR, Prcb);
        if (!__atomic_load_n(&pcr->UserMode, __ATOMIC_ACQUIRE) || KiProcessorBlock[i]->CurrentThread->Process != process)
            targets &= targets - 1;
        else
            KiPause();
    }
    KiDataSyncBarrier();
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ locked pages */

/*
 * mime keeps every page of a process in memory, so locking is the record of what was locked: unlocking a page that is
 * not locked fails as on windows. the range must be committed throughout.
 */
#define MAP_PROCESS 1
#define MAP_SYSTEM 2
#define STATUS_NOT_LOCKED ((NTSTATUS)0xC000002AL)

static BOOLEAN range_committed(PEPROCESS process, ULONG_PTR start, ULONG_PTR end)
{
    for (ULONG_PTR va = start; va < end;) {
        MEMORY_BASIC_INFORMATION info;
        if (!NT_SUCCESS(MiQueryVirtual(process, (PVOID)va, &info)) || info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return FALSE;
        va = (ULONG_PTR)info.BaseAddress + info.RegionSize;
    }
    return TRUE;
}

static BOOLEAN page_locked(PEPROCESS process, ULONG_PTR page)
{
    for (ULONG i = 0; i < process->MmLockedCount; i++)
        if (page >= process->MmLockedRanges[2 * i] && page < process->MmLockedRanges[2 * i + 1])
            return TRUE;
    return FALSE;
}

static NTSTATUS add_range(PEPROCESS process, ULONG_PTR start, ULONG_PTR end)
{
    if (process->MmLockedCount == process->MmLockedCapacity) {
        ULONG capacity = process->MmLockedCapacity ? process->MmLockedCapacity * 2 : 16;
        ULONG_PTR *grown = ExAllocatePool2(POOL_FLAG_NON_PAGED, capacity * 2 * sizeof(ULONG_PTR), KI_TAG('M', 'm', 'L', 'k'));
        if (!grown)
            return STATUS_INSUFFICIENT_RESOURCES;
        if (process->MmLockedRanges) {
            memcpy(grown, process->MmLockedRanges, process->MmLockedCount * 2 * sizeof(ULONG_PTR));
            ExFreePool(process->MmLockedRanges);
        }
        process->MmLockedRanges = grown;
        process->MmLockedCapacity = capacity;
    }
    process->MmLockedRanges[2 * process->MmLockedCount] = start;
    process->MmLockedRanges[2 * process->MmLockedCount + 1] = end;
    process->MmLockedCount++;
    return STATUS_SUCCESS;
}

/* takes [start, end) out of every range, splitting one that holds it in its middle. */
static NTSTATUS remove_range(PEPROCESS process, ULONG_PTR start, ULONG_PTR end)
{
    for (ULONG i = 0; i < process->MmLockedCount;) {
        ULONG_PTR s = process->MmLockedRanges[2 * i], e = process->MmLockedRanges[2 * i + 1];
        if (e <= start || s >= end) {
            i++;
            continue;
        }
        if (s < start && e > end) {
            process->MmLockedRanges[2 * i + 1] = start;
            return add_range(process, end, e);
        }
        if (s < start) {
            process->MmLockedRanges[2 * i + 1] = start;
            i++;
        } else if (e > end) {
            process->MmLockedRanges[2 * i] = end;
            i++;
        } else {
            process->MmLockedCount--;
            process->MmLockedRanges[2 * i] = process->MmLockedRanges[2 * process->MmLockedCount];
            process->MmLockedRanges[2 * i + 1] = process->MmLockedRanges[2 * process->MmLockedCount + 1];
        }
    }
    return STATUS_SUCCESS;
}

/*
 * like windows, VirtualUnlock of pages that are not locked takes them out of the working set: they stay where they
 * are, only hidden from user mode, and the next touch puts them back without an exception, a soft fault. locking puts
 * them back at once. MemoryWorkingSetExInformation tells a trimmed page from a resident one.
 */
static void trim_pages(PEPROCESS process, ULONG_PTR start, ULONG_PTR end,
                       BOOLEAN trim)
{
#if !defined(__x86_64__)
  return;
#endif
  PMMADDRESS_SPACE as = &process->AddressSpace;
  MiLockAddressSpace(as);
  BOOLEAN any = FALSE;
  ULONG_PTR first_va = end;
  ULONG_PTR last_va = start;
  ULONG_PTR cur = start;

  while (cur < end) {
    PMMVAD vad = MiFindVad(as, cur);
    if (!vad) {
      ULONG idx = vad_lower_bound(as, cur);
      cur = idx < as->VadCount ? as->Spans[idx].Start : end;
      continue;
    }
    ULONG_PTR seg_end = vad->EndVa < end ? vad->EndVa : end;
    if ((vad->Flags & (MM_VAD_PLACEHOLDER | MM_VAD_SHADOW_BACKING)) ||
        vad->Type == MiVadShared) {
      cur = seg_end;
      continue;
    }
    PTE_CURSOR c = {as->Root, cur, seg_end};
    SIZE_T count;
    ULONG_PTR va;
    for (ULONG64 *pte; (pte = cursor_next(&c, &va, &count));) {
      for (SIZE_T i = 0; i < count; i++) {
        ULONG64 v = pte[i];
        if (!(v & MM_PTE_VALID) || (v & (MM_PTE_SW_GUARD | MM_PTE_SW_CODE)))
          continue;
        ULONG_PTR pva = va + (i << PAGE_SHIFT);
        if (trim && MI_PTE_IS_USER(v)) {
          pte[i] = MI_PTE_CLEAR_USER(v) | MM_PTE_SW_TRIMMED;
          if (!any || pva < first_va)
            first_va = pva;
          if (!any || pva > last_va)
            last_va = pva;
          any = TRUE;
        }
        else if (!trim && (v & MM_PTE_SW_TRIMMED)) {
          pte[i] = MI_PTE_SET_USER(v & ~MM_PTE_SW_TRIMMED);
          if (!any || pva < first_va)
            first_va = pva;
          if (!any || pva > last_va)
            last_va = pva;
          any = TRUE;
        }
      }
    }
    cur = seg_end;
  }

  if (any) {
    SIZE_T pages = ((last_va - first_va) >> PAGE_SHIFT) + 1;
    if (trim)
      MiFlushTlbAddressSpaceRange(as, first_va, pages);
    else
      MiFlushTlbLocalAddressSpaceRange(as, first_va, pages);
  }
  MiUnlockAddressSpace(as);
}

static NTSTATUS lock_virtual(HANDLE process_handle, PVOID *base, PSIZE_T size, ULONG map_type, BOOLEAN lock)
{
    PVOID b;
    SIZE_T s;
    if (!NT_SUCCESS(KiCopyFromUser(&b, base, sizeof(b))) || !NT_SUCCESS(KiCopyFromUser(&s, size, sizeof(s))))
        return STATUS_ACCESS_VIOLATION;
    if ((map_type & ~(MAP_PROCESS | MAP_SYSTEM)) || !map_type)
        return STATUS_INVALID_PARAMETER;
    if ((map_type & MAP_SYSTEM) && !SeThreadHasPrivilege(4 /* SE_LOCK_MEMORY_PRIVILEGE */))
        return STATUS_PRIVILEGE_NOT_HELD;
    ULONG_PTR start = (ULONG_PTR)PAGE_ALIGN(b), end = ((ULONG_PTR)b + s + PAGE_SIZE - 1) & ~(ULONG_PTR)(PAGE_SIZE - 1);
    if (s == 0 || end <= start || end - 1 > MM_HIGHEST_USER_ADDRESS)
        return STATUS_INVALID_PARAMETER;
    PEPROCESS process;
    NTSTATUS status = reference_process(process_handle, PROCESS_VM_OPERATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    if (lock) {
        status = range_committed(process, start, end) ? add_range(process, start, end) : STATUS_ACCESS_VIOLATION;
        if (NT_SUCCESS(status))
            trim_pages(process, start, end, FALSE);
    } else {
        for (ULONG_PTR page = start; page < end && NT_SUCCESS(status); page += PAGE_SIZE)
            if (!page_locked(process, page))
                status = STATUS_NOT_LOCKED;
        if (NT_SUCCESS(status))
            status = remove_range(process, start, end);
        else if (status == STATUS_NOT_LOCKED)
            trim_pages(process, start, end, TRUE);
    }
    ObDereferenceObject(process);
    if (NT_SUCCESS(status)) {
        b = (PVOID)start;
        s = end - start;
        KiCopyToUser(base, &b, sizeof(b));
        KiCopyToUser(size, &s, sizeof(s));
    }
    return status;
}

NTSTATUS NTAPI NtLockVirtualMemory(HANDLE process, PVOID *base, PSIZE_T size, ULONG map_type)
{
    return lock_virtual(process, base, size, map_type, TRUE);
}

NTSTATUS NTAPI NtUnlockVirtualMemory(HANDLE process, PVOID *base, PSIZE_T size, ULONG map_type)
{
    return lock_virtual(process, base, size, map_type, FALSE);
}
