#include "../ntos.h"

/* the page frame numbers follow the header, one per page the buffer spans. */
#define MDL_PFNS(mdl) ((PULONG64)((PMDL)(mdl) + 1))
#define MDL_PAGES(mdl) ADDRESS_AND_SIZE_TO_SPAN_PAGES((PUCHAR)(mdl)->StartVa + (mdl)->ByteOffset, (mdl)->ByteCount)

static void initialize_mdl(PMDL mdl, PVOID va, SIZE_T length)
{
    mdl->Next = nullptr;
    mdl->Size = (CSHORT)(sizeof(MDL) + sizeof(ULONG64) * ADDRESS_AND_SIZE_TO_SPAN_PAGES(va, length));
    mdl->MdlFlags = 0;
    mdl->Process = nullptr;
    mdl->MappedSystemVa = nullptr;
    mdl->StartVa = PAGE_ALIGN(va);
    mdl->ByteCount = (ULONG)length;
    mdl->ByteOffset = BYTE_OFFSET(va);
}

PMDL NTAPI IoAllocateMdl(PVOID va, ULONG length, BOOLEAN secondary, BOOLEAN charge, PIRP irp)
{
    if (!length || (ULONG_PTR)va + length < (ULONG_PTR)va)
        return nullptr;
    SIZE_T pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(va, length);
    if (!pages || sizeof(MDL) + pages * sizeof(ULONG64) > 0xFFFFu)
        return nullptr;
    PMDL mdl = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MDL) + pages * sizeof(ULONG64), KI_TAG('I', 'o', 'M', 'd'));
    if (!mdl)
        return nullptr;
    initialize_mdl(mdl, va, length);
    if (irp) {
        if (!secondary) {
            irp->MdlAddress = mdl;
        } else {
            PMDL last = irp->MdlAddress;
            while (last && last->Next)
                last = last->Next;
            if (last)
                last->Next = mdl;
            else
                irp->MdlAddress = mdl;
        }
    }
    return mdl;
}

void NTAPI IoFreeMdl(PMDL mdl)
{
  if (mdl &&
      (mdl->MdlFlags &
       (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL)) ==
        (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL) &&
      mdl->MappedSystemVa) {
    MmUnmapLockedPages(mdl->MappedSystemVa, mdl);
  }
  ExFreePool(mdl);
}

SIZE_T NTAPI MmSizeOfMdl(PVOID base, SIZE_T length)
{
    return sizeof(MDL) + sizeof(ULONG64) * ADDRESS_AND_SIZE_TO_SPAN_PAGES(base, length);
}

PMDL NTAPI MmCreateMdl(PMDL mdl, PVOID base, SIZE_T length)
{
    if (!mdl) {
        mdl = ExAllocatePool2(POOL_FLAG_NON_PAGED, MmSizeOfMdl(base, length), KI_TAG('I', 'o', 'M', 'd'));
        if (!mdl)
            return nullptr;
    }
    initialize_mdl(mdl, base, length);
    return mdl;
}

/* the frame behind a mapped address of the kernel or of the given address space, or 0. */
static ULONG64 frame_of(ULONG64 *root, ULONG_PTR va, ULONG64 *pte_out)
{
#ifdef __x86_64__
    ULONG64 pa = 0;
    ULONG64 pte = 0;
    if (!MiTranslateLargePte(root, va, &pa, &pte) &&
        root == MiKernelRoot() && MiSystemImageFault(va)) {
        MiTranslateLargePte(root, va, &pa, &pte);
    }
    if (!(pte & MM_PTE_VALID))
        return 0;
    if (pte_out)
        *pte_out = pte;
    return pa >> PAGE_SHIFT;
#else
    ULONG64 pte = MiReadPte(root, va);
    if (!(pte & MM_PTE_VALID) && root == MiKernelRoot() && MiSystemImageFault(va))
        pte = MiReadPte(root, va);
    if (!(pte & MM_PTE_VALID))
        return 0;
    if (pte_out)
        *pte_out = pte;
    return (pte & MM_PTE_ADDR_MASK) >> PAGE_SHIFT;
#endif
}

void NTAPI MmBuildMdlForNonPagedPool(PMDL mdl)
{
    PUCHAR va = mdl->StartVa;
    SIZE_T pages = MDL_PAGES(mdl);
    for (SIZE_T i = 0; i < pages; i++)
        MDL_PFNS(mdl)[i] = frame_of(MiKernelRoot(), (ULONG_PTR)va + i * PAGE_SIZE, nullptr);
    mdl->MappedSystemVa = va + mdl->ByteOffset;
    mdl->MdlFlags |= MDL_SOURCE_IS_NONPAGED_POOL;
}

/*
 * the pages are made present, written once for an operation that writes, and their frames recorded. a page that
 * cannot be raises STATUS_ACCESS_VIOLATION, which callers catch, as on windows.
 */
void NTAPI MmProbeAndLockPages(PMDL mdl, KPROCESSOR_MODE mode, LOCK_OPERATION operation)
{
    PUCHAR va = mdl->StartVa;
    SIZE_T pages = MDL_PAGES(mdl);
    BOOLEAN user = (ULONG_PTR)va <= MIME_USER_ADDRESS_LIMIT;
    if (user && (ULONG_PTR)va + (SIZE_T)mdl->ByteOffset + mdl->ByteCount > MmUserProbeAddress)
        ExRaiseStatus(STATUS_ACCESS_VIOLATION);
    if (!user && mode == UserMode)
        ExRaiseStatus(STATUS_ACCESS_VIOLATION);
    PEPROCESS process = user ? PsGetCurrentProcess() : nullptr;
    ULONG64 *root = user ? process->AddressSpace.Root : MiKernelRoot();
    for (SIZE_T i = 0; i < pages; i++) {
        volatile UCHAR *page = va + i * PAGE_SIZE + (i ? 0 : mdl->ByteOffset);
        UCHAR value = *page;
        if (operation != IoReadAccess && user)
            *page = value;
        ULONG64 pte = 0;
        ULONG64 frame = frame_of(root, (ULONG_PTR)page, &pte);
        if (!frame)
            ExRaiseStatus(STATUS_ACCESS_VIOLATION);
        if (operation != IoReadAccess && !user && MI_PTE_IS_RO(pte))
            ExRaiseStatus(STATUS_ACCESS_VIOLATION);
        MDL_PFNS(mdl)[i] = frame;
    }
    for (SIZE_T i = 0; i < pages; i++)
        MmReferencePage(MDL_PFNS(mdl)[i] << PAGE_SHIFT);
    mdl->Process = process;
    mdl->MdlFlags |= MDL_PAGES_LOCKED;
}

void NTAPI MmUnlockPages(PMDL mdl)
{
    if (mdl->MdlFlags & MDL_MAPPED_TO_SYSTEM_VA)
        MmUnmapLockedPages(mdl->MappedSystemVa, mdl);
    if (mdl->MdlFlags & MDL_PAGES_LOCKED) {
        SIZE_T pages = MDL_PAGES(mdl);
        for (SIZE_T i = 0; i < pages; i++)
            MmDereferencePage(MDL_PFNS(mdl)[i] << PAGE_SHIFT);
        mdl->MdlFlags &= ~MDL_PAGES_LOCKED;
    }
}

static BOOLEAN mdl_va_is_4k_mapped(ULONG_PTR va, SIZE_T pages)
{
  ULONG64 ram_start = KiPhysmapBase + HalBootInfo->ram_base;
  ULONG64 span = (ULONG64)pages << PAGE_SHIFT;
  if (va + span < va)
    return FALSE;
  if (va < ram_start + HalBootInfo->ram_size && va + span > ram_start)
    return FALSE;
  ULONG64 *root = MiKernelRoot();
  for (SIZE_T i = 0; i < pages; i++) {
    ULONG_PTR pva = va + (i << PAGE_SHIFT);
    if (!MiWalk(root, pva, FALSE, 3))
      return FALSE;
  }
  return TRUE;
}

static BOOLEAN mdl_has_hidden_pfn(PMDL mdl, SIZE_T pages)
{
  const ULONG64 *pfns = MDL_PFNS(mdl);
  for (SIZE_T i = 0; i < pages; i++) {
    if (MiIsHiddenPhysical(pfns[i] << PAGE_SHIFT))
      return TRUE;
  }
  return FALSE;
}

static PUCHAR map_mdl_system_alias(PMDL mdl, ULONG64 attrs)
{
  SIZE_T pages = MDL_PAGES(mdl);
  if (mdl_has_hidden_pfn(mdl, pages))
    return nullptr;
  ULONG64 frames[64];
  ULONG64 *list =
    pages <= RTL_NUMBER_OF(frames)
      ? frames
      : ExAllocatePool2(POOL_FLAG_NON_PAGED, pages * sizeof(ULONG64),
                        KI_TAG('M', 'm', 'M', 'l'));
  if (!list)
    return nullptr;
  for (SIZE_T i = 0; i < pages; i++)
    list[i] = MDL_PFNS(mdl)[i] << PAGE_SHIFT;
  PUCHAR va = MmMapPagesInSystem(list, pages, attrs);
  if (list != frames)
    ExFreePool(list);
  return va;
}

PVOID NTAPI MmMapLockedPagesSpecifyCache(PMDL mdl, KPROCESSOR_MODE mode,
                                         MEMORY_CACHING_TYPE cache,
                                         PVOID address, ULONG bugcheck,
                                         ULONG priority)
{
  SIZE_T pages = MDL_PAGES(mdl);
  if (mode == UserMode) {
    if (mdl_has_hidden_pfn(mdl, pages))
      ExRaiseStatus(STATUS_ACCESS_VIOLATION);
    return MiMapMdlInUserSpace(mdl, MDL_PFNS(mdl), pages, cache,
                               address, priority);
  }
  if (mode != KernelMode)
    return nullptr;
  if (mdl_has_hidden_pfn(mdl, pages))
    return nullptr;
  if (mdl->MdlFlags & MDL_MAPPED_TO_SYSTEM_VA)
    return mdl->MappedSystemVa;
  if ((mdl->MdlFlags & MDL_SOURCE_IS_NONPAGED_POOL) && mdl->MappedSystemVa &&
      cache == MmCached &&
      mdl_va_is_4k_mapped((ULONG_PTR)PAGE_ALIGN(mdl->MappedSystemVa), pages)) {
    return mdl->MappedSystemVa;
  }
  ULONG64 attrs = MM_KERNEL_RW | (cache == MmCached ? 0 : MM_PTE_UNCACHED);
  PUCHAR va = map_mdl_system_alias(mdl, attrs);
  if (!va) {
    if (bugcheck)
      KeBugCheckEx(0x00000041, (ULONG_PTR)mdl, pages, 0, 0);
    return nullptr;
  }
  mdl->MappedSystemVa = va + mdl->ByteOffset;
  mdl->MdlFlags |= MDL_MAPPED_TO_SYSTEM_VA;
  return mdl->MappedSystemVa;
}

PVOID NTAPI MmMapLockedPages(PMDL mdl, KPROCESSOR_MODE mode)
{
    return MmMapLockedPagesSpecifyCache(mdl, mode, MmCached, nullptr, TRUE, 16);
}

static void unmap_range(PUCHAR base, SIZE_T pages)
{
  ULONG64 *root = MiKernelRoot();
  ULONG_PTR va = (ULONG_PTR)base;
#ifdef __x86_64__
  BOOLEAN any = FALSE;
  BOOLEAN has_global = FALSE;
  ULONG_PTR first_va = 0;
  ULONG_PTR last_va = 0;

  while (pages) {
    SIZE_T chunk = 512 - ((va >> PAGE_SHIFT) & 0x1FF);
    if (chunk > pages)
      chunk = pages;
    ULONG64 *pte = MiWalk(root, va, FALSE, 3);
    if (pte) {
      for (SIZE_T i = 0; i < chunk; i++) {
        ULONG64 e = pte[i];
        if (e & MM_PTE_VALID) {
          ULONG_PTR pva = va + (i << PAGE_SHIFT);
          if (!any)
            first_va = pva;
          last_va = pva;
          any = TRUE;
          if (e & MM_PTE_GLOBAL)
            has_global = TRUE;
          MiForgetLeafPfn(e, pva);
        }
        pte[i] = 0;
      }
    }
    va += chunk << PAGE_SHIFT;
    pages -= chunk;
  }
  if (any) {
    MiFlushTlbKernelRange(first_va, ((last_va - first_va) >> PAGE_SHIFT) + 1,
                          has_global);
  }
#else
  while (pages) {
    SIZE_T chunk = 512 - ((va >> PAGE_SHIFT) & 0x1FF);
    if (chunk > pages)
      chunk = pages;
    ULONG64 *pte = MiWalk(root, va, FALSE, 3);
    if (pte)
      MiClearPtes(pte, va, chunk, 0, nullptr);
    va += chunk << PAGE_SHIFT;
    pages -= chunk;
  }
#endif
}

void NTAPI MmUnmapLockedPages(PVOID base, PMDL mdl)
{
    if ((ULONG_PTR)base <= MIME_USER_ADDRESS_LIMIT) {
        MiUnmapMdlInUserSpace(base, MDL_PAGES(mdl));
        return;
    }
    if (!(mdl->MdlFlags & MDL_MAPPED_TO_SYSTEM_VA) || base != mdl->MappedSystemVa)
        return;
    PUCHAR va = PAGE_ALIGN(base);
    SIZE_T pages = MDL_PAGES(mdl);
    unmap_range(va, pages);
    MmFreeSystemVa(va, pages);
    mdl->MdlFlags &= ~MDL_MAPPED_TO_SYSTEM_VA;
    mdl->MappedSystemVa = nullptr;
}

#define STATUS_NOT_MAPPED_VIEW_ ((NTSTATUS)0xC0000019L)

NTSTATUS NTAPI MmProtectMdlSystemAddress(PMDL mdl, ULONG protect)
{
  if (!(mdl->MdlFlags &
        (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL)) ||
      !mdl->MappedSystemVa) {
    return STATUS_NOT_MAPPED_VIEW_;
  }
  if (protect >= 0x800u || (protect & PAGE_GUARD))
    return STATUS_INVALID_PAGE_PROTECTION;
  ULONG base = protect & 0xFFu;
  BOOLEAN noaccess = base == PAGE_NOACCESS;
  BOOLEAN want_exec = base == PAGE_EXECUTE || base == PAGE_EXECUTE_READ;
  BOOLEAN want_rwx =
    base == PAGE_EXECUTE_READWRITE || base == PAGE_EXECUTE_WRITECOPY;
  BOOLEAN hvci = VslIsHvciEnabled();
  if (want_rwx && hvci)
    return STATUS_INVALID_PAGE_PROTECTION;
  ULONG64 attrs = base == PAGE_READONLY    ? MM_KERNEL_RO
                  : base == PAGE_READWRITE ? MM_KERNEL_RW
                  : want_exec              ? MM_KERNEL_RX
                  : want_rwx               ? MM_KERNEL_RWX
                                           : 0;
  if (!noaccess && !attrs)
    return STATUS_INVALID_PAGE_PROTECTION;
  if (!noaccess && (protect & (PAGE_NOCACHE | PAGE_WRITECOMBINE)))
    attrs |= MM_PTE_UNCACHED;
  SIZE_T pages = MDL_PAGES(mdl);
  if (mdl_has_hidden_pfn(mdl, pages))
    return STATUS_INVALID_PAGE_PROTECTION;
  if (hvci) {
    if (want_exec) {
      for (SIZE_T i = 0; i < pages; i++) {
        PMMPFN p = MiGetPfn(MDL_PFNS(mdl)[i] << PAGE_SHIFT);
        if (!p || !(p->Flags & MM_PFN_HVCI_EXEC))
          return STATUS_INVALID_PAGE_PROTECTION;
      }
    }
    else if (base == PAGE_READWRITE) {
      for (SIZE_T i = 0; i < pages; i++) {
        PMMPFN p = MiGetPfn(MDL_PFNS(mdl)[i] << PAGE_SHIFT);
        if (p && (p->Flags & MM_PFN_HVCI_EXEC))
          return STATUS_INVALID_PAGE_PROTECTION;
      }
    }
  }
  ULONG_PTR va = (ULONG_PTR)PAGE_ALIGN(mdl->MappedSystemVa);
  if (!mdl_va_is_4k_mapped(va, pages)) {
    if ((mdl->MdlFlags & MDL_SOURCE_IS_NONPAGED_POOL) &&
        !(mdl->MdlFlags & MDL_MAPPED_TO_SYSTEM_VA)) {
      PUCHAR alias = map_mdl_system_alias(mdl, noaccess ? MM_KERNEL_RO : attrs);
      if (!alias)
        return STATUS_INSUFFICIENT_RESOURCES;
      mdl->MappedSystemVa = alias + mdl->ByteOffset;
      mdl->MdlFlags |= MDL_MAPPED_TO_SYSTEM_VA;
      va = (ULONG_PTR)alias;
    }
    else {
      return STATUS_NOT_SUPPORTED;
    }
  }
  ULONG64 *root = MiKernelRoot();
  SIZE_T idx = 0;
#ifdef __x86_64__
  BOOLEAN any = FALSE;
  BOOLEAN has_global = FALSE;
  ULONG_PTR first_va = 0;
  ULONG_PTR last_va = 0;

  while (idx < pages) {
    SIZE_T chunk = 512 - ((va >> PAGE_SHIFT) & 0x1FF);
    if (chunk > pages - idx)
      chunk = pages - idx;
    ULONG64 *pte = MiWalk(root, va, TRUE, 3);
    if (pte) {
      for (SIZE_T i = 0; i < chunk; i++) {
        ULONG64 pfn_bits =
          ((ULONG64)MDL_PFNS(mdl)[idx + i] << PAGE_SHIFT) & MM_PTE_ADDR_MASK;
        ULONG64 nv = noaccess ? pfn_bits : (pfn_bits | attrs | MM_PTE_VALID);
        ULONG64 e = pte[i];
        if (e == nv)
          continue;
        if (e & MM_PTE_VALID) {
          ULONG_PTR pva = va + (i << PAGE_SHIFT);
          if (!any)
            first_va = pva;
          last_va = pva;
          any = TRUE;
          if (e & MM_PTE_GLOBAL)
            has_global = TRUE;
          if (!(nv & MM_PTE_VALID) ||
              (nv & MM_PTE_ADDR_MASK) != (e & MM_PTE_ADDR_MASK)) {
            MiForgetLeafPfn(e, pva);
          }
        }
        pte[i] = nv;
      }
    }
    va += chunk << PAGE_SHIFT;
    idx += chunk;
  }
  if (any) {
    MiFlushTlbKernelRange(first_va, ((last_va - first_va) >> PAGE_SHIFT) + 1,
                          has_global);
  }
#else
  while (idx < pages) {
    SIZE_T chunk = 512 - ((va >> PAGE_SHIFT) & 0x1FF);
    if (chunk > pages - idx)
      chunk = pages - idx;
    if (chunk > 64)
      chunk = 64;
    ULONG64 vals[64];
    for (SIZE_T i = 0; i < chunk; i++) {
      ULONG64 pfn_bits =
        ((ULONG64)MDL_PFNS(mdl)[idx + i] << PAGE_SHIFT) & MM_PTE_ADDR_MASK;
      vals[i] = noaccess ? pfn_bits : (pfn_bits | attrs | MM_PTE_VALID);
    }
    ULONG64 *pte = MiWalk(root, va, TRUE, 3);
    if (pte)
      MiRewritePtes(pte, va, chunk, vals, 0);
    va += chunk << PAGE_SHIFT;
    idx += chunk;
  }
#endif
  return STATUS_SUCCESS;
}

/*
 * reserved mappings: system addresses a driver takes once with MmAllocateMappingAddress and maps the pages of one mdl
 * after another into. the range keeps its size and tag here.
 */
#define RESERVED_MAPPINGS 64
#define MDL_PARTIAL_HAS_BEEN_MAPPED 0x0020

typedef struct RESERVED_MAPPING {
    PUCHAR Base;
    SIZE_T Pages;
    ULONG Tag;
} RESERVED_MAPPING;

static RESERVED_MAPPING g_reserved[RESERVED_MAPPINGS];
static KSPIN_LOCK g_reserved_lock;

static RESERVED_MAPPING *find_reserved(PVOID base, ULONG tag)
{
    for (ULONG i = 0; i < RESERVED_MAPPINGS; i++)
        if (g_reserved[i].Base && g_reserved[i].Base == base && g_reserved[i].Tag == tag)
            return &g_reserved[i];
    return nullptr;
}

static BOOLEAN map_mdl_at(PUCHAR base, SIZE_T room, PMDL mdl, ULONG64 attrs)
{
  SIZE_T pages = MDL_PAGES(mdl);
  if (pages > room)
    pages = room;
  if (mdl_has_hidden_pfn(mdl, pages))
    return FALSE;
  unmap_range(base, room);
  for (SIZE_T i = 0; i < pages; i++) {
    MiMapPageView(MiKernelRoot(), (ULONG_PTR)base + i * PAGE_SIZE,
                  MDL_PFNS(mdl)[i] << PAGE_SHIFT, attrs);
  }
  return TRUE;
}

PVOID NTAPI MmAllocateMappingAddress(SIZE_T bytes, ULONG tag)
{
    SIZE_T pages = BYTES_TO_PAGES(bytes);
    if (!pages || !tag)
        return nullptr;
    PUCHAR base = MmAllocateSystemVa(pages);
    if (!base)
        return nullptr;
    KIRQL irql;
    KeAcquireSpinLock(&g_reserved_lock, &irql);
    for (ULONG i = 0; i < RESERVED_MAPPINGS; i++) {
        if (!g_reserved[i].Base) {
            g_reserved[i] = (RESERVED_MAPPING){base, pages, tag};
            KeReleaseSpinLock(&g_reserved_lock, irql);
            return base;
        }
    }
    KeReleaseSpinLock(&g_reserved_lock, irql);
    MmFreeSystemVa(base, pages);
    return nullptr;
}

PVOID NTAPI MmAllocateMappingAddressEx(SIZE_T bytes, ULONG tag, ULONG flags)
{
    return flags ? nullptr : MmAllocateMappingAddress(bytes, tag);
}

void NTAPI MmFreeMappingAddress(PVOID base, ULONG tag)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_reserved_lock, &irql);
    RESERVED_MAPPING *r = find_reserved(base, tag);
    RESERVED_MAPPING taken = r ? *r : (RESERVED_MAPPING){};
    if (r)
        r->Base = nullptr;
    KeReleaseSpinLock(&g_reserved_lock, irql);
    if (!taken.Base)
        return;
    unmap_range(taken.Base, taken.Pages);
    MmFreeSystemVa(taken.Base, taken.Pages);
}

PVOID NTAPI MmMapLockedPagesWithReservedMapping(PVOID base, ULONG tag, PMDL mdl,
                                                MEMORY_CACHING_TYPE cache)
{
  RESERVED_MAPPING *r = find_reserved(base, tag);
  if (!r || MDL_PAGES(mdl) > r->Pages)
    return nullptr;
  ULONG64 attrs = MM_KERNEL_RW | (cache == MmCached ? 0 : MM_PTE_UNCACHED);
  if (!map_mdl_at(r->Base, r->Pages, mdl, attrs))
    return nullptr;
  mdl->MdlFlags |= MDL_PARTIAL_HAS_BEEN_MAPPED;
  return r->Base + mdl->ByteOffset;
}

void NTAPI MmUnmapReservedMapping(PVOID base, ULONG tag, PMDL mdl)
{
    RESERVED_MAPPING *r = find_reserved(base, tag);
    if (!r)
        return;
    unmap_range(r->Base, MDL_PAGES(mdl) < r->Pages ? MDL_PAGES(mdl) : r->Pages);
    mdl->MdlFlags &= ~MDL_PARTIAL_HAS_BEEN_MAPPED;
}

/*
 * the window windows keeps for writing a crash dump, which MmMapMemoryDumpMdl maps the pages of an mdl into, each call
 * in place of the last. drivers use it to look at physical pages with no mapping of their own.
 */
#define DUMP_WINDOW_PAGES 16
#define MDL_PARTIAL 0x0010
#define DUMP_UNMAP 2

static PUCHAR g_dump_window;
static PUCHAR g_dump_windows[MAXIMUM_PROCESSORS];
static ULONG64 *g_dump_ptes[MAXIMUM_PROCESSORS][DUMP_WINDOW_PAGES];
static SIZE_T g_dump_mapped[MAXIMUM_PROCESSORS];
static BOOLEAN g_dump_windows_ready;

void MiInitializeDumpWindows(void)
{
  ULONG cpus = KeNumberProcessors;
  if (cpus > MAXIMUM_PROCESSORS)
    cpus = MAXIMUM_PROCESSORS;
  for (ULONG cpu = 0; cpu < cpus; cpu++) {
    PUCHAR win = MmAllocateSystemVa(DUMP_WINDOW_PAGES);
    if (!win)
      return;
    for (SIZE_T i = 0; i < DUMP_WINDOW_PAGES; i++) {
      ULONG64 *pte =
        MiWalk(MiKernelRoot(), (ULONG_PTR)win + (i << PAGE_SHIFT), TRUE, 3);
      if (!pte)
        return;
      *pte = 0;
      g_dump_ptes[cpu][i] = pte;
    }
    g_dump_windows[cpu] = win;
    g_dump_mapped[cpu] = 0;
  }
  __atomic_store_n(&g_dump_windows_ready, TRUE, __ATOMIC_RELEASE);
}

static BOOLEAN dump_mdl_pfn_valid(ULONG64 pfn)
{
  if (!HalBootInfo || pfn >= (1ull << (48 - PAGE_SHIFT)))
    return FALSE;
  ULONG64 pa = pfn << PAGE_SHIFT;
  if (MiIsHiddenPhysical(pa))
    return FALSE;
  if (HalBootInfo->low_base_size && pa >= HalBootInfo->low_base_phys &&
      pa < HalBootInfo->low_base_phys + HalBootInfo->low_base_size) {
    return TRUE;
  }
  if (HalBootInfo->low_ram_size && pa >= HalBootInfo->low_ram_base &&
      pa < HalBootInfo->low_ram_base + HalBootInfo->low_ram_size) {
    return TRUE;
  }
  if (HalBootInfo->acpi_reclaim_size &&
      pa >= HalBootInfo->acpi_reclaim_base &&
      pa < HalBootInfo->acpi_reclaim_base + HalBootInfo->acpi_reclaim_size) {
    return TRUE;
  }
  ULONG64 phys_ram =
    (HalBootInfo->phys_ram_size &&
     HalBootInfo->phys_ram_size <= HalBootInfo->ram_size)
      ? HalBootInfo->phys_ram_size
      : HalBootInfo->ram_size;
  return phys_ram && pa >= HalBootInfo->ram_base &&
         pa < HalBootInfo->ram_base + phys_ram;
}

static BOOLEAN dump_mdl_pfns_valid(PMDL mdl, SIZE_T room)
{
  SIZE_T pages = MDL_PAGES(mdl);
  if (!pages)
    return FALSE;
  if (pages > room)
    pages = room;
  const ULONG64 *pfns = MDL_PFNS(mdl);
  for (SIZE_T i = 0; i < pages; i++) {
    if (!dump_mdl_pfn_valid(pfns[i]))
      return FALSE;
  }
  return TRUE;
}

static BOOLEAN map_dump(PUCHAR base, SIZE_T room, PMDL mdl, ULONG flags)
{
  if (flags & DUMP_UNMAP) {
    mdl->MappedSystemVa = base + mdl->ByteOffset;
    unmap_range(base, room);
    mdl->MdlFlags &= ~(MDL_MAPPED_TO_SYSTEM_VA | MDL_PARTIAL_HAS_BEEN_MAPPED);
    return TRUE;
  }
  if (!dump_mdl_pfns_valid(mdl, room) ||
      !map_mdl_at(base, room, mdl, MM_KERNEL_RW)) {
    unmap_range(base, room);
    mdl->MappedSystemVa = nullptr;
    mdl->MdlFlags &= ~(MDL_MAPPED_TO_SYSTEM_VA | MDL_PARTIAL);
    return FALSE;
  }
  mdl->MappedSystemVa = base + mdl->ByteOffset;
  mdl->MdlFlags |= MDL_MAPPED_TO_SYSTEM_VA | MDL_PARTIAL;
  return TRUE;
}

static void map_dump_local(ULONG cpu, PMDL mdl)
{
  PUCHAR base = g_dump_windows[cpu];
  ULONG64 **ptes = g_dump_ptes[cpu];
  SIZE_T prev = g_dump_mapped[cpu];

  if (!dump_mdl_pfns_valid(mdl, DUMP_WINDOW_PAGES)) {
    for (SIZE_T i = 0; i < prev; i++) {
      if (*ptes[i] & MM_PTE_VALID) {
        *ptes[i] = 0;
        MiInvalidateLocalPage((ULONG_PTR)base + (i << PAGE_SHIFT));
      }
    }
    g_dump_mapped[cpu] = 0;
    mdl->MappedSystemVa = nullptr;
    mdl->MdlFlags &= ~(MDL_MAPPED_TO_SYSTEM_VA | MDL_PARTIAL);
    return;
  }

  SIZE_T pages = MDL_PAGES(mdl);
  if (pages > DUMP_WINDOW_PAGES)
    pages = DUMP_WINDOW_PAGES;
  const ULONG64 *pfns = MDL_PFNS(mdl);
  for (SIZE_T i = 0; i < pages; i++) {
    ULONG64 nv = (pfns[i] << PAGE_SHIFT) | MM_KERNEL_RW | MM_PTE_VALID;
    ULONG64 old = *ptes[i];
    if (old != nv) {
      *ptes[i] = nv;
      if (old & MM_PTE_VALID)
        MiInvalidateLocalPage((ULONG_PTR)base + (i << PAGE_SHIFT));
    }
  }
  for (SIZE_T i = pages; i < prev; i++) {
    if (*ptes[i] & MM_PTE_VALID) {
      *ptes[i] = 0;
      MiInvalidateLocalPage((ULONG_PTR)base + (i << PAGE_SHIFT));
    }
  }
  g_dump_mapped[cpu] = pages;
  mdl->MappedSystemVa = base + mdl->ByteOffset;
  mdl->MdlFlags |= MDL_MAPPED_TO_SYSTEM_VA | MDL_PARTIAL;
}

void NTAPI MmMapMemoryDumpMdl(PMDL mdl)
{
  if (!mdl)
    return;
  BOOLEAN irq_on = KiInterruptsEnabled();
  ULONG64 irq = KiDisableInterrupts();
  if (__atomic_load_n(&g_dump_windows_ready, __ATOMIC_ACQUIRE) &&
      (!irq_on || KeGetPcr()->Irql >= DISPATCH_LEVEL)) {
    ULONG cpu = KeGetCurrentPrcb()->Number;
    if (cpu < MAXIMUM_PROCESSORS && g_dump_windows[cpu]) {
      map_dump_local(cpu, mdl);
      KiRestoreInterrupts(irq);
      return;
    }
  }
  KiRestoreInterrupts(irq);

#ifdef __x86_64__
  ULONG64 took = KiCurrentThread() ? KiForeignEnter(nullptr, nullptr) : 0;
#endif
  if (!g_dump_window) {
    PUCHAR window = MmAllocateSystemVa(DUMP_WINDOW_PAGES);
    if (!window ||
        !__atomic_compare_exchange_n(&g_dump_window, &(PUCHAR){nullptr},
                                     window, FALSE, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE)) {
      if (window)
        MmFreeSystemVa(window, DUMP_WINDOW_PAGES);
      if (!g_dump_window)
        goto done;
    }
  }
  map_dump(g_dump_window, DUMP_WINDOW_PAGES, mdl, 0);
done:
#ifdef __x86_64__
  KiForeignLeave(took);
#else
  (void)0;
#endif
}

NTSTATUS NTAPI MmMapMemoryDumpMdlEx(PVOID base, ULONG pages, PMDL mdl,
                                    ULONG flags)
{
  if (flags & ~DUMP_UNMAP)
    return STATUS_INVALID_PARAMETER_4;
  return map_dump(base, pages, mdl, flags) ? STATUS_SUCCESS
                                           : STATUS_ACCESS_VIOLATION;
}

/*
 * the mdl moved forward by some bytes: its offset and count shrink, the frames of the pages left behind leave the
 * array. a system mapping moves along.
 */
NTSTATUS NTAPI MmAdvanceMdl(PMDL mdl, ULONG bytes)
{
    if (bytes >= mdl->ByteCount)
        return STATUS_INVALID_PARAMETER_2;
    ULONG offset = mdl->ByteOffset + bytes, skipped = offset >> PAGE_SHIFT;
    SIZE_T pages = MDL_PAGES(mdl);
    if (skipped) {
        memmove(MDL_PFNS(mdl), MDL_PFNS(mdl) + skipped, (pages - skipped) * sizeof(ULONG64));
        mdl->StartVa = (PUCHAR)mdl->StartVa + ((SIZE_T)skipped << PAGE_SHIFT);
    }
    mdl->ByteOffset = offset & (PAGE_SIZE - 1);
    mdl->ByteCount -= bytes;
    if (mdl->MdlFlags & MDL_MAPPED_TO_SYSTEM_VA)
        mdl->MappedSystemVa = (PUCHAR)mdl->MappedSystemVa + bytes;
    return STATUS_SUCCESS;
}

PVOID NTAPI MmAllocateContiguousMemorySpecifyCache(SIZE_T size, PHYSICAL_ADDRESS lowest, PHYSICAL_ADDRESS highest,
                                                   PHYSICAL_ADDRESS boundary, MEMORY_CACHING_TYPE cache);
void NTAPI MmFreeContiguousMemorySpecifyCache(PVOID va, SIZE_T size, MEMORY_CACHING_TYPE cache);

/* memory the processor does not cache, for a device that reads it behind the cache's back. */
PVOID NTAPI MmAllocateNonCachedMemory(SIZE_T bytes)
{
    if (bytes > 0xFFFFFFFF)
        return nullptr;
    PHYSICAL_ADDRESS none = {}, any = {.QuadPart = -1};
    return MmAllocateContiguousMemorySpecifyCache(bytes, none, any, none, MmNonCached);
}

void NTAPI MmFreeNonCachedMemory(PVOID base, SIZE_T bytes)
{
    MmFreeContiguousMemorySpecifyCache(base, bytes, MmNonCached);
}

typedef struct _MM_PHYSICAL_ADDRESS_LIST_ENTRY {
  PHYSICAL_ADDRESS PhysicalAddress;
  SIZE_T NumberOfBytes;
} MM_PHYSICAL_ADDRESS_LIST_ENTRY;

NTSTATUS NTAPI MmAllocateMdlForIoSpace(
    const MM_PHYSICAL_ADDRESS_LIST_ENTRY *list, SIZE_T count, PMDL *new_mdl)
{
  if (!list || !count || !new_mdl)
    return STATUS_INVALID_PARAMETER;

  *new_mdl = nullptr;
  SIZE_T total_bytes = 0;
  SIZE_T total_pages = 0;
  for (SIZE_T i = 0; i < count; i++) {
    if (!list[i].NumberOfBytes)
      return STATUS_INVALID_PARAMETER;
    if ((list[i].PhysicalAddress.QuadPart & (PAGE_SIZE - 1)) ||
        (list[i].NumberOfBytes & (PAGE_SIZE - 1)))
      return STATUS_INVALID_PARAMETER;
    if (MiIsHiddenPhysicalRange((ULONG64)list[i].PhysicalAddress.QuadPart,
                                list[i].NumberOfBytes))
      return STATUS_INVALID_PARAMETER;
    if (total_bytes + list[i].NumberOfBytes < total_bytes)
      return STATUS_INTEGER_OVERFLOW;
    total_bytes += list[i].NumberOfBytes;
    total_pages += list[i].NumberOfBytes >> PAGE_SHIFT;
  }

  if (total_bytes > 0xFFFFFFFFull)
    return STATUS_INVALID_PARAMETER;

  SIZE_T mdl_size = sizeof(MDL) + total_pages * sizeof(ULONG64);
  PMDL mdl = ExAllocatePool2(POOL_FLAG_NON_PAGED, mdl_size,
                             KI_TAG('M', 'm', 'I', 'o'));
  if (!mdl)
    return STATUS_INSUFFICIENT_RESOURCES;

  memset(mdl, 0, mdl_size);
  mdl->Size = (SHORT)mdl_size;
  mdl->MdlFlags = MDL_PAGES_LOCKED | 0x0800 /* MDL_IO_SPACE */;
  mdl->ByteCount = (ULONG)total_bytes;
  mdl->ByteOffset = 0;

  ULONG64 *pfns = MDL_PFNS(mdl);
  SIZE_T idx = 0;
  for (SIZE_T i = 0; i < count; i++) {
    ULONG64 pfn = (ULONG64)list[i].PhysicalAddress.QuadPart >> PAGE_SHIFT;
    SIZE_T pages = list[i].NumberOfBytes >> PAGE_SHIFT;
    for (SIZE_T p = 0; p < pages; p++)
      pfns[idx++] = pfn + p;
  }

  *new_mdl = mdl;
  return STATUS_SUCCESS;
}
