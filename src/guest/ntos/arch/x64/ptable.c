/*
 * x64 page tables: walking, mapping and tlb maintenance.
 *
 * the upper half of every process root copies the kernel root, whose 256
 * entries the loader creates, so all address spaces share the kernel tables.
 * x64 has no broadcast invalidation: a processor that changes a translation
 * invalidates its own tlb, sets FlushPending on the others, which settle it
 * before using translations again, and interrupts those running the same
 * address space in user mode.
 */
#include "../../ntos.h"

static ULONG64 *g_kernel_root;
static ULONG64 g_kernel_root_phys;
ULONG64 MmPteBase = 0xFFFFF68000000000ull;
static ULONG g_self_map_index = 493;

ULONG64 *MiKernelRoot(void)
{
  return g_kernel_root;
}

void MiInitializeKernelTables(MimeBootInfo *boot)
{
  if (boot->physmap_base) {
    KiPhysmapBase = boot->physmap_base;
    KiApicEoiVa = KiPhysmapBase + MIME_APIC_BASE + 0xB0ull;
  }
  g_kernel_root_phys = boot->ttbr1_phys;
  g_kernel_root = (ULONG64 *)HalPhysmap(boot->ttbr1_phys);
  if (boot->pte_base) {
    MmPteBase = boot->pte_base;
    g_self_map_index = (ULONG)((boot->pte_base >> 39) & 0x1FFu);
  }
}

ULONG64 MiCreateSystemRoot(void)
{
  return g_kernel_root_phys;
}

#define MI_PFN_DATABASE_BASE 0xFFFFDE0000000000ull

static inline ULONG64 mi_pte_va(ULONG_PTR va)
{
  return MmPteBase + (((va & 0xFFFFFFFFFFFFull) >> 9) & ~7ull);
}

ULONG64 MiPteEntryVa(ULONG_PTR va)
{
  return mi_pte_va(va);
}

static inline ULONG64 mi_level_entry_va(ULONG_PTR va, int level)
{
  ULONG64 a = mi_pte_va(va);
  for (int i = 3; i > level; i--)
    a = mi_pte_va(a);
  return a;
}

static BOOLEAN mi_is_backing_kernel_va(ULONG64 va)
{
  if (HalBootInfo && HalBootInfo->kernel_virt && HalBootInfo->kernel_size &&
      va >= HalBootInfo->kernel_virt &&
      va < HalBootInfo->kernel_virt + ROUND_TO_PAGES(HalBootInfo->kernel_size)) {
    return TRUE;
  }
  return FALSE;
}

static void mi_mark_pt_pfn(ULONG64 pa, ULONG64 entry_va, ULONG64 table_pa)
{
  if (MiIsHiddenPhysical(pa))
    return;
  PMMPFN pfn = MiGetPfn(pa);
  if (!pfn || (pfn->Flags & (MM_PFN_FREE | MM_PFN_CACHED)))
    return;
  pfn->Flags |= MM_PFN_PAGE_TABLE;
  pfn->PteAddress = entry_va;
  pfn->PteFrame = table_pa >> PAGE_SHIFT;
  if (!pfn->ShareCount)
    pfn->ShareCount = 1;
  if (!pfn->RefCount)
    pfn->RefCount = 1;
  MiSetPfnLocation(pfn, MM_PFN_LOC_ACTIVE);
}

static void mi_unmark_pt_pfn(ULONG64 pa)
{
  PMMPFN pfn = MiGetPfn(pa);
  if (!pfn || !(pfn->Flags & MM_PFN_PAGE_TABLE))
    return;
  pfn->Flags &= ~MM_PFN_PAGE_TABLE;
  MiResetPfnMapping(pfn, pa);
}

/* returns the entry in place, another processor's when it came first. */
static ULONG64 mi_install_table(ULONG64 *entry, ULONG64 entry_va,
                                ULONG64 table_pa, BOOLEAN user)
{
  ULONG64 pa = MmAllocatePage();
  if (!pa)
    return 0;

  mi_mark_pt_pfn(pa, entry_va, table_pa);
  ULONG64 nv = pa | MM_PTE_VALID | MM_PTE_RW | MM_PTE_ACCESSED |
               (user ? MM_PTE_USER : 0);
  ULONG64 expected = __atomic_load_n(entry, __ATOMIC_ACQUIRE);
  while (!(expected & MM_PTE_VALID)) {
    if (__atomic_compare_exchange_n(entry, &expected, nv, FALSE,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
      return nv;
  }

  mi_unmark_pt_pfn(pa);
  MmFreePage(pa);
  return expected;
}

static void mi_map_pfn_range(ULONG64 start_va, ULONG64 db_phys,
                             ULONG64 db_bytes)
{
  ULONG64 off = 0;
  while (off < db_bytes) {
    if (((start_va + off) & 0x1FFFFFull) == 0 &&
        ((db_phys + off) & 0x1FFFFFull) == 0 &&
        db_bytes - off >= 0x200000ull) {
      ULONG64 *pde = MiWalk(g_kernel_root, start_va + off, TRUE, 2);
      if (pde) {
        *pde = (db_phys + off) | MM_PTE_VALID | MM_PTE_RW | MM_PTE_ACCESSED |
               MM_PTE_DIRTY | MM_PTE_LARGE | MM_PTE_GLOBAL | MM_PTE_NX;
      }
      off += 0x200000ull;
    }
    else {
      MiMapPage(g_kernel_root, start_va + off, db_phys + off, MM_KERNEL_RW);
      off += PAGE_SIZE;
    }
  }
}

static inline ULONG64 mi_pxe_base(void)
{
  ULONG64 self = (MmPteBase >> 39) & 0x1FFull;
  return MmPteBase | (self << 30) | (self << 21) | (self << 12) | (self << 3);
}

void MiMapPfnDatabase(ULONG64 db_phys, ULONG64 ram_base, ULONG64 db_bytes)
{
  ULONG64 index = (ram_base >> PAGE_SHIFT) * sizeof(MMPFN);
  ULONG64 base = MiPfnDatabaseAddress();
  if (!base)
    base = MI_PFN_DATABASE_BASE;

  ULONG64 low_bytes = index & ~(ULONG64)(PAGE_SIZE - 1);
  if (low_bytes) {
    ULONG64 zero_pa = MmAllocatePage();
    if (zero_pa) {
      for (ULONG64 off = 0; off < low_bytes; off += PAGE_SIZE) {
        if (!off) {
          MiMapPage(g_kernel_root, base, zero_pa,
                    MM_KERNEL_RO | MM_PTE_GLOBAL);
        }
        else {
          MiMapPageView(g_kernel_root, base + off, zero_pa,
                        MM_KERNEL_RO | MM_PTE_GLOBAL);
        }
      }
    }
  }

  mi_map_pfn_range(base + index, db_phys, db_bytes);
  mi_mark_pt_pfn(g_kernel_root_phys, mi_pxe_base(), g_kernel_root_phys);
}

static void mi_mark_page(ULONG64 pa, ULONG64 entry_va, ULONG64 table_pa)
{
  if (MiIsHiddenPhysical(pa))
    return;
  PMMPFN e = MiGetPfn(pa);
  if (!e || (e->Flags & (MM_PFN_FREE | MM_PFN_CACHED)))
    return;
  e->PteAddress = entry_va;
  e->PteFrame = table_pa >> PAGE_SHIFT;
  if (!e->ShareCount)
    e->ShareCount = 1;
  if (!e->RefCount)
    e->RefCount = 1;
  MiSetPfnLocation(e, MM_PFN_LOC_ACTIVE);
}

static void mi_mark_table(ULONG64 *table, ULONG64 table_pa, ULONG level,
                          ULONG64 va_base)
{
  for (ULONG i = level ? 0 : 256; i < 512; i++) {
    ULONG64 e = table[i];
    if (!(e & MM_PTE_VALID))
      continue;
    ULONG64 va = va_base | ((ULONG64)i << (39 - 9 * level));
    ULONG64 entry_va = mi_level_entry_va(va, level);
    ULONG64 pa = e & MM_PTE_ADDR_MASK;
    BOOLEAN large = level < 3 && (e & MM_PTE_LARGE);
    BOOLEAN physmap = (va & ~0x7FFFFFFFFFull) == KiPhysmapBase;
    if (physmap)
      continue;
    if (level == 3 || large) {
      if (!large) {
        if (!mi_is_backing_kernel_va(va))
          mi_mark_page(pa, entry_va, table_pa);
        continue;
      }
      ULONG64 size = level == 1 ? 0x40000000ull : 0x200000ull;
      for (ULONG64 off = 0; off < size; off += PAGE_SIZE) {
        if (!mi_is_backing_kernel_va(va + off))
          mi_mark_page(pa + off, mi_pte_va(va + off), table_pa);
      }
      continue;
    }
    mi_mark_pt_pfn(pa, entry_va, table_pa);
    if (level == 0 && pa == g_kernel_root_phys)
      continue;
    mi_mark_table((ULONG64 *)HalPhysmap(pa), pa, level + 1, va);
  }
}

void MiMarkKernelTables(void)
{
  mi_mark_table(g_kernel_root, g_kernel_root_phys, 0, 0xFFFF000000000000ull);
}

/* an absent page table of the self map, made for a kernel read of a pte. */
static ULONG64 *self_map_table(ULONG64 *table, ULONG64 table_pa, ULONG index,
                               ULONG level, ULONG_PTR target_va, BOOLEAN user)
{
  ULONG64 *entry = &table[index];
  ULONG64 e = __atomic_load_n(entry, __ATOMIC_ACQUIRE);
  if (!(e & MM_PTE_VALID)) {
    if (!user && level == 0)
      return nullptr;
    e = mi_install_table(entry, mi_level_entry_va(target_va, level), table_pa,
                         user);
    if (!e)
      return nullptr;
  }
  return MI_PTE_IS_TABLE(e, level)
           ? (ULONG64 *)HalPhysmap(e & MM_PTE_ADDR_MASK)
           : nullptr;
}

static ULONG_PTR canonical_va_from_indices(ULONG i0, ULONG i1, ULONG i2)
{
  ULONG64 raw = ((ULONG64)i0 << 39) | ((ULONG64)i1 << 30) |
                ((ULONG64)i2 << 21);
  return (ULONG_PTR)((LONG64)(raw << 16) >> 16);
}

BOOLEAN FASTCALL ExTryToAcquireFastMutex(PFAST_MUTEX mutex);

BOOLEAN MiSelfMapFault(ULONG_PTR va)
{
  if (va < MmPteBase || va - MmPteBase >= 0x8000000000ull)
    return FALSE;

  ULONG self = g_self_map_index;
  ULONG p1 = (ULONG)((va >> 30) & 0x1FFu);
  ULONG p2 = (ULONG)((va >> 21) & 0x1FFu);
  ULONG p3 = (ULONG)((va >> 12) & 0x1FFu);
  ULONG idx[3] = {};
  ULONG depth = 0;

  if (p1 != self) {
    idx[0] = p1;
    idx[1] = p2;
    idx[2] = p3;
    depth = 3;
  }
  else if (p2 != self) {
    idx[0] = p2;
    idx[1] = p3;
    depth = 2;
  }
  else if (p3 != self) {
    idx[0] = p3;
    depth = 1;
  }
  else {
    return FALSE;
  }

  BOOLEAN user = idx[0] < 256u;
  ULONG_PTR target_va = canonical_va_from_indices(idx[0], idx[1], idx[2]);
  PKTHREAD thread = KiCurrentThread();
  PEPROCESS process = thread ? (PEPROCESS)thread->ApcStateProcess : nullptr;
  PMMADDRESS_SPACE as = nullptr;
  ULONG lock_mode = 0;
  BOOLEAN creation_locked = FALSE;

  if (user) {
    if (!process)
      return FALSE;
    as = &process->AddressSpace;
    if (as->Lock.Owner != thread) {
      if (KiCurrentIrql() < DISPATCH_LEVEL) {
        MiLockAddressSpace(as);
        lock_mode = 1;
      }
      else {
        if (as->CreationLock) {
          ULONG_PTR expected = 0;
          if (!__atomic_compare_exchange_n(&as->CreationLock->Value, &expected,
                                           1, FALSE, __ATOMIC_ACQUIRE,
                                           __ATOMIC_RELAXED)) {
            return FALSE;
          }
          creation_locked = TRUE;
        }
        if (!ExTryToAcquireFastMutex(&as->Lock)) {
          if (creation_locked)
            ExfReleasePushLockExclusive(as->CreationLock);
          return FALSE;
        }
        MiEnterFaultGateWriter(as);
        lock_mode = 2;
      }
    }
  }

  ULONG64 *table = user ? as->Root : g_kernel_root;
  BOOLEAN ok = table != nullptr;
  for (ULONG level = 0; ok && level < depth; level++) {
    table = self_map_table(table, HalPhysicalOf(table), idx[level], level,
                           target_va, user);
    if (!table)
      ok = FALSE;
  }

  if (ok)
    KiWriteCr3(KiReadCr3());

  if (lock_mode == 1) {
    MiUnlockAddressSpace(as);
  }
  else if (lock_mode == 2) {
    MiLeaveFaultGateWriter(as);
    ExReleaseFastMutex(&as->Lock);
    if (creation_locked)
      ExfReleasePushLockExclusive(as->CreationLock);
  }

  return ok;
}

void MiInitializeProcessRoot(ULONG64 *root)
{
  memcpy(root + MI_USER_ROOT_ENTRIES, g_kernel_root + MI_USER_ROOT_ENTRIES,
         MI_USER_ROOT_ENTRIES * sizeof(ULONG64));
  ULONG64 root_pa = HalPhysicalOf(root);
  root[g_self_map_index] = root_pa | MM_PTE_VALID | MM_PTE_RW |
                           MM_PTE_ACCESSED | MM_PTE_DIRTY | MM_PTE_NX;
  mi_mark_pt_pfn(root_pa, mi_pxe_base(), root_pa);
}

ULONG64 MiDirectoryTableBase(PMMADDRESS_SPACE as)
{
    return as->RootPhys;
}

static inline ULONG table_index(ULONG_PTR va, int level)
{
    return (ULONG)((va >> (39 - 9 * level)) & 0x1FF);
}

/*
 * a large page of a process keeps the table of its small pages, which stays
 * true. whoever may change one of them puts the table back first. that needs no
 * flush, every address still translates the same.
 */
ULONG64 MiLargePageTable(ULONG64 *entry, ULONG64 e, BOOLEAN split)
{
  while (e & MM_PTE_LARGE) {
    ULONG64 pa = e & MM_PTE_ADDR_MASK;
    ULONG64 frame = __atomic_load_n(&MiGetPfn(pa)->PteFrame, __ATOMIC_ACQUIRE);
    ULONG64 table = (frame << PAGE_SHIFT) | MM_PTE_VALID | MM_PTE_RW |
                    MM_PTE_ACCESSED | MM_PTE_USER;
    if (split) {
      if (__atomic_compare_exchange_n(entry, &e, table, FALSE,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return table;
    }
    else {
      ULONG64 now = __atomic_load_n(entry, __ATOMIC_ACQUIRE);
      if (now == e)
        return table;
      e = now;
    }
  }
  return e;
}

static ULONG64 *walk(ULONG64 *root, ULONG_PTR va, BOOLEAN create, int level,
                     BOOLEAN split)
{
  ULONG64 *table = root;
  ULONG64 table_pa = HalPhysicalOf(root);
  BOOLEAN user = va < 0x0000800000000000ull;

  for (int l = 0; l < level; l++) {
    ULONG64 *entry = &table[table_index(va, l)];
    ULONG64 e = __atomic_load_n(entry, __ATOMIC_ACQUIRE);
    if (!(e & MM_PTE_VALID)) {
      /* the kernel's root entries exist from boot, shared by every process. */
      if (!create || (!user && l == 0))
        return nullptr;
      e = mi_install_table(entry, mi_level_entry_va(va, l), table_pa, user);
      if (!e)
        return nullptr;
    }
    if (!MI_PTE_IS_TABLE(e, l)) {
      if (!user || l != 2)
        return nullptr;
      e = MiLargePageTable(entry, e, split);
    }
    table_pa = e & MM_PTE_ADDR_MASK;
    table = (ULONG64 *)HalPhysmap(table_pa);
  }

  return &table[table_index(va, level)];
}

ULONG64 *MiWalk(ULONG64 *root, ULONG_PTR va, BOOLEAN create, int level)
{
  return walk(root, va, create, level, TRUE);
}

ULONG64 *MiFindPte(ULONG64 *root, ULONG_PTR va)
{
  return walk(root, va, FALSE, 3, FALSE);
}

/* the small pages at va already map one run from pa with these attributes. */
void MiMakeLargePage(ULONG64 *root, ULONG_PTR va, ULONG64 pa, ULONG64 attrs)
{
  ULONG64 *entry = walk(root, va, FALSE, 2, FALSE);
  ULONG64 e = __atomic_load_n(entry, __ATOMIC_ACQUIRE);
  if (MiGetPfn(pa)->PteFrame != (e & MM_PTE_ADDR_MASK) >> PAGE_SHIFT)
    return;
  __atomic_compare_exchange_n(entry, &e,
                              pa | attrs | MM_PTE_LARGE | MM_PTE_VALID, FALSE,
                              __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

static void flush_local_all(BOOLEAN global)
{
    if (global) {
        ULONG64 cr4;
        __asm__ volatile("movq %%cr4, %0" : "=r"(cr4));
        __asm__ volatile("movq %0, %%cr4; movq %1, %%cr4" ::"r"(cr4 & ~(1ull << 7)), "r"(cr4) : "memory");
    } else {
        KiWriteCr3(KiReadCr3());
    }
}

static void flush_local_range(ULONG_PTR va, SIZE_T pages, BOOLEAN flush_global)
{
  if (pages > 8) {
    flush_local_all(flush_global);
  }
  else {
    for (SIZE_T i = 0; i < pages; i++)
      __asm__ volatile("invlpg (%0)" ::"r"(va + (i << PAGE_SHIFT)) : "memory");
  }
}

BOOLEAN MiPteNeedsShootdown(ULONG64 old, ULONG64 nv)
{
  if (!(old & MM_PTE_VALID))
    return FALSE;
  if (!(nv & MM_PTE_VALID))
    return TRUE;
  if ((old & MM_PTE_ADDR_MASK) != (nv & MM_PTE_ADDR_MASK))
    return TRUE;
  if ((old ^ nv) & (MM_PTE_PWT | MM_PTE_PCD | MM_PTE_LARGE | MM_PTE_GLOBAL))
    return TRUE;
  if ((old & ~nv) & (MM_PTE_USER | MM_PTE_RW | MM_PTE_ACCESSED | MM_PTE_DIRTY))
    return TRUE;
  if (!(old & MM_PTE_NX) && (nv & MM_PTE_NX))
    return TRUE;
  return FALSE;
}

/* two different requests become one for every page. the exchange orders the entry changed before the read of UserMode. */
static void request_flush(PKPCR pcr, ULONG64 request)
{
  ULONG64 old = __atomic_load_n(&pcr->FlushRequest, __ATOMIC_RELAXED);
  ULONG64 next;
  do {
    next = request;
    if (old && old != request)
      next = (old | request) & (KPCR_FLUSH_USER | KPCR_FLUSH_GLOBAL);
  } while (!__atomic_compare_exchange_n(&pcr->FlushRequest, &old, next, FALSE,
                                        __ATOMIC_SEQ_CST, __ATOMIC_RELAXED));
}

static void shootdown_target(BOOLEAN kernel, BOOLEAN flush_global,
                             ULONG64 target_cr3, ULONG_PTR va, SIZE_T pages)
{
  PKPRCB self = KeGetCurrentPrcb();
  PKTHREAD thread = KiCurrentThread();
  PKPROCESS process = thread ? thread->ApcStateProcess : nullptr;
  ULONG64 cr3 = target_cr3 ? target_cr3
                           : (process ? process->DirectoryTableBase : 0);
  ULONG64 request = flush_global ? (KPCR_FLUSH_GLOBAL | KPCR_FLUSH_USER)
                                 : KPCR_FLUSH_USER;
  if (!flush_global && pages > 0 && pages <= 4)
    request |= (va & ~(ULONG_PTR)(PAGE_SIZE - 1)) | pages << KPCR_FLUSH_PAGES_SHIFT;
  ULONG64 targets = 0;
  ULONG64 wait_mask = 0;

  /* a processor that loads the address space from here on walks the changed entries, see KiSwitchAddressSpace. */
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  for (ULONG i = 0; i < KeNumberProcessors; i++) {
    PKPRCB p = KiProcessorBlock[i];
    if (!p || p == self)
      continue;
    PKPCR pcr = CONTAINING_RECORD(p, KPCR, Prcb);
    ULONG64 active_cr3 = __atomic_load_n(&p->ActiveCr3, __ATOMIC_ACQUIRE);
    if (!kernel && active_cr3 && active_cr3 != cr3)
      continue;
    request_flush(pcr, request);
    if (!__atomic_load_n(&pcr->UserMode, __ATOMIC_SEQ_CST))
      continue;
    PKTHREAD t = __atomic_load_n(&p->CurrentThread, __ATOMIC_ACQUIRE);
    if (kernel) {
      if (flush_global || (t && t->ForeignUnlocked)) {
        targets |= 1ull << i;
        wait_mask |= 1ull << i;
      }
    }
    else if (t && t->ApcStateProcess &&
             t->ApcStateProcess->DirectoryTableBase == cr3) {
      targets |= 1ull << i;
      wait_mask |= 1ull << i;
    }
  }

  if (targets)
    HalSendFlushIpi(targets);

  UCHAR bit = flush_global ? KPCR_FLUSH_GLOBAL : KPCR_FLUSH_USER;
  while (wait_mask) {
    ULONG i = (ULONG)__builtin_ctzll(wait_mask);
    PKPCR pcr = CONTAINING_RECORD(KiProcessorBlock[i], KPCR, Prcb);
    if (!__atomic_load_n(&pcr->UserMode, __ATOMIC_SEQ_CST) ||
        !(__atomic_load_n(&pcr->FlushPending, __ATOMIC_SEQ_CST) & bit)) {
      wait_mask &= wait_mask - 1;
    }
    else {
      /* with interrupts off, two processors here would wait for each other. */
      if (!KiInterruptsEnabled() && KeGetPcr()->FlushPending)
        KiSettleTlbFlush();
      KiPause();
    }
  }
}

static void shootdown(BOOLEAN kernel, BOOLEAN flush_global, ULONG_PTR va,
                      SIZE_T pages)
{
  shootdown_target(kernel, flush_global, 0, va, pages);
}

static void flush_page(ULONG_PTR va, BOOLEAN kernel, BOOLEAN flush_global)
{
  __asm__ volatile("invlpg (%0)" ::"r"(va) : "memory");
  shootdown(kernel, flush_global, va, 1);
}

static void flush_range(ULONG_PTR va, SIZE_T pages, BOOLEAN kernel,
                        BOOLEAN flush_global)
{
  flush_local_range(va, pages, flush_global);
  shootdown(kernel, flush_global, va, pages);
}

void MiInvalidateLocalPage(ULONG_PTR va)
{
  __asm__ volatile("invlpg (%0)" ::"r"(va) : "memory");
}

void MiFlushTlbAddressSpace(PMMADDRESS_SPACE as)
{
  if (!as)
    return;
  if (KiReadCr3() == as->RootPhys)
    flush_local_all(FALSE);
  shootdown_target(FALSE, FALSE, as->RootPhys, 0, 0);
}

void MiFlushTlbAddressSpaceRange(PMMADDRESS_SPACE as, ULONG_PTR va,
                                 SIZE_T pages)
{
  if (!as || !pages)
    return;
  if (KiReadCr3() == as->RootPhys)
    flush_local_range(va, pages, FALSE);
  shootdown_target(FALSE, FALSE, as->RootPhys, va, pages);
}

void MiFlushTlbLocalAddressSpaceRange(PMMADDRESS_SPACE as, ULONG_PTR va,
                                      SIZE_T pages)
{
  if (!as || !pages)
    return;
  if (KiReadCr3() == as->RootPhys)
    flush_local_range(va, pages, FALSE);
}

void MiFlushTlbKernelRange(ULONG_PTR va, SIZE_T pages, BOOLEAN global)
{
  if (!pages)
    return;
  flush_range(va, pages, TRUE, global);
}

void MiFlushTlbPage(ULONG_PTR va, USHORT asid, BOOLEAN global)
{
    flush_page(va, global || va >= 0xFFFF800000000000ull, global);
}

/* long runs flush all of the process's translations instead. */
void MiFlushTlbRange(ULONG_PTR va, SIZE_T pages, USHORT asid)
{
    BOOLEAN kernel = va >= 0xFFFF800000000000ull;
    flush_range(va, pages, kernel, kernel);
}

void MiFlushTlbAsid(USHORT asid)
{
    flush_local_all(FALSE);
    shootdown(FALSE, FALSE, 0, 0);
}

void MiFlushTlbAll(void)
{
    flush_local_all(TRUE);
    shootdown(TRUE, TRUE, 0, 0);
}

/* interrupts off. the request is taken before the flush, so one made meanwhile stays. */
void KiSettleTlbFlush(void)
{
  ULONG64 request =
    __atomic_exchange_n(&KeGetPcr()->FlushRequest, 0, __ATOMIC_SEQ_CST);
  ULONG pages = (ULONG)(request >> KPCR_FLUSH_PAGES_SHIFT) & KPCR_FLUSH_PAGES_MASK;
  if (request & KPCR_FLUSH_GLOBAL)
    flush_local_all(TRUE);
  else if (pages)
    flush_local_range(request & ~(ULONG64)(PAGE_SIZE - 1), pages, FALSE);
  else if (request)
    flush_local_all(FALSE);
}

ULONG64 MiReadPte(ULONG64 *root, ULONG_PTR va)
{
    ULONG64 *pte = MiFindPte(root, va);
    return pte ? *pte : 0;
}

BOOLEAN MiTranslateLargePte(ULONG64 *root, ULONG_PTR va, ULONG64 *pa_out,
                            ULONG64 *pte_out)
{
  if (!root)
    return FALSE;
  ULONG64 *table = root;
  for (int level = 0; level < 4; level++) {
    int shift = 39 - 9 * level;
    ULONG64 e = table[(va >> shift) & 0x1FFu];
    if (!(e & MM_PTE_VALID))
      return FALSE;
    if (level == 3 || !MI_PTE_IS_TABLE(e, level)) {
      ULONG64 mask = (1ull << shift) - 1ull;
      if (pa_out)
        *pa_out = ((e & MM_PTE_ADDR_MASK) & ~mask) | (va & mask);
      if (pte_out)
        *pte_out = e;
      return TRUE;
    }
    table = (ULONG64 *)HalPhysmap(e & MM_PTE_ADDR_MASK);
  }
  return FALSE;
}

void MiWritePte(ULONG64 *root, ULONG_PTR va, ULONG64 value, USHORT asid)
{
  ULONG64 *pte = MiWalk(root, va, TRUE, 3);
  if (!pte)
    KeBugCheckEx(0x0000001A, va, 0, 0, 0);
  ULONG64 old = *pte;
  if (old == value)
    return;
  *pte = value;
  if ((old & MM_PTE_VALID) &&
      (!(value & MM_PTE_VALID) ||
       (value & MM_PTE_ADDR_MASK) != (old & MM_PTE_ADDR_MASK))) {
    MiForgetLeafPfn(old, va);
  }
  if (old & MM_PTE_VALID) {
    BOOLEAN kernel = va >= 0xFFFF800000000000ull;
    ULONG64 root_pa = kernel ? 0 : HalPhysicalOf(root);
    if (kernel || KiReadCr3() == root_pa)
      __asm__ volatile("invlpg (%0)" ::"r"(va) : "memory");
    if (kernel || MiPteNeedsShootdown(old, value))
      shootdown_target(kernel, (old & MM_PTE_GLOBAL) != 0, root_pa, va, 1);
  }
}

void MiRecordLeafPfn(ULONG64 pa, ULONG_PTR va, ULONG64 *pte)
{
  ULONG64 frame_pa = pa & MM_PTE_ADDR_MASK;
  if (MiIsHiddenPhysical(frame_pa) || mi_is_backing_kernel_va(va))
    return;
  PMMPFN pfn = MiGetPfn(frame_pa);
  if (!pfn ||
      (pfn->Flags & (MM_PFN_FREE | MM_PFN_CACHED | MM_PFN_PAGE_TABLE))) {
    return;
  }
  if (pfn->PteAddress >= MmPteBase &&
      pfn->PteAddress - MmPteBase < 0x8000000000ull &&
      pfn->PteFrame && MiGetPfn(pfn->PteFrame << PAGE_SHIFT)) {
    ULONG64 pt_pa = (pfn->PteFrame << PAGE_SHIFT) | (pfn->PteAddress & 0xFF8ull);
    ULONG64 cur = *(const ULONG64 *)HalPhysmap(pt_pa);
    if ((cur & MM_PTE_VALID) && (cur & MM_PTE_ADDR_MASK) == frame_pa)
      return;
  }
  pfn->PteAddress = mi_pte_va(va);
  pfn->PteFrame = HalPhysicalOf(pte) >> PAGE_SHIFT;
  if (!pfn->ShareCount)
    pfn->ShareCount = 1;
  if (!pfn->RefCount)
    pfn->RefCount = 1;
  MiSetPfnLocation(pfn, MM_PFN_LOC_ACTIVE);
}

void MiResetPfnMapping(PMMPFN pfn, ULONG64 pa)
{
  (void)pa;
  pfn->PteAddress = 0;
  pfn->PteFrame = 0;
}

/* the page a pte let go is back to its direct map address, unless another pte named it since. */
void MiForgetLeafPfn(ULONG64 old, ULONG_PTR va)
{
  if (!(old & MM_PTE_VALID))
    return;
  ULONG64 pa = old & MM_PTE_ADDR_MASK;
  PMMPFN pfn = MiGetPfn(pa);
  if (pfn &&
      !(pfn->Flags & (MM_PFN_FREE | MM_PFN_CACHED | MM_PFN_PAGE_TABLE)) &&
      pfn->PteAddress == mi_pte_va(va)) {
    MiResetPfnMapping(pfn, pa);
  }
}

static BOOLEAN map_page(ULONG64 *root, ULONG_PTR va, ULONG64 pa,
                        ULONG64 attrs, BOOLEAN owner)
{
  ULONG64 *pte = MiWalk(root, va, TRUE, 3);
  if (!pte)
    return FALSE;
  ULONG64 old = *pte;
  ULONG64 nv = (pa & MM_PTE_ADDR_MASK) | attrs | MM_PTE_VALID;
  if (old != nv)
    *pte = nv;
  if ((old & MM_PTE_ADDR_MASK) != (pa & MM_PTE_ADDR_MASK))
    MiForgetLeafPfn(old, va);
  if (owner)
    MiRecordLeafPfn(pa, va, pte);
  if (old != nv && (old & MM_PTE_VALID)) {
    BOOLEAN kernel = va >= 0xFFFF800000000000ull;
    ULONG64 root_pa = kernel ? 0 : HalPhysicalOf(root);
    if (kernel || KiReadCr3() == root_pa)
      __asm__ volatile("invlpg (%0)" ::"r"(va) : "memory");
    if (kernel || MiPteNeedsShootdown(old, nv))
      shootdown_target(kernel, (old & MM_PTE_GLOBAL) != 0, root_pa, va, 1);
  }
  return TRUE;
}

/* a page of a section keeps the entry of its owner: the views of it are many. */
BOOLEAN MiMapPage(ULONG64 *root, ULONG_PTR va, ULONG64 pa, ULONG64 attrs)
{
    return map_page(root, va, pa, attrs, !(attrs & MM_PTE_SW_SHARED));
}

/*
 * another view of a page something else owns, as the system address of an mdl: its pfn entry keeps naming the
 * first address, as on windows.
 */
BOOLEAN MiMapPageView(ULONG64 *root, ULONG_PTR va, ULONG64 pa, ULONG64 attrs)
{
    return map_page(root, va, pa, attrs, FALSE);
}

ULONG64 MiUnmapPage(ULONG64 *root, ULONG_PTR va, USHORT asid)
{
    ULONG64 *pte = MiWalk(root, va, FALSE, 3);
    if (!pte)
        return 0;
    ULONG64 old = *pte;
    *pte = 0;
    MiForgetLeafPfn(old, va);
    if (old & MM_PTE_VALID)
        flush_page(va, va >= 0xFFFF800000000000ull, (old & MM_PTE_GLOBAL) != 0);
    return old;
}

void MiRewritePtes(ULONG64 *pte, ULONG_PTR va, SIZE_T count,
                   const ULONG64 *values, USHORT asid)
{
  BOOLEAN kernel = va >= 0xFFFF800000000000ull;
  BOOLEAN need_sd = FALSE;
  SIZE_T first_loc = count;
  SIZE_T last_loc = 0;
  BOOLEAN has_global = FALSE;

  for (SIZE_T i = 0; i < count; i++) {
    ULONG64 e = pte[i];
    ULONG64 nv = values[i];
    if (e == nv)
      continue;
    if (e & MM_PTE_VALID) {
      if (first_loc == count)
        first_loc = i;
      last_loc = i;
      if (e & MM_PTE_GLOBAL)
        has_global = TRUE;
      if (kernel || MiPteNeedsShootdown(e, nv))
        need_sd = TRUE;
      if (!(nv & MM_PTE_VALID) ||
          (nv & MM_PTE_ADDR_MASK) != (e & MM_PTE_ADDR_MASK)) {
        MiForgetLeafPfn(e, va + (i << PAGE_SHIFT));
      }
    }
    pte[i] = nv;
  }

  if (need_sd) {
    flush_range(va + (first_loc << PAGE_SHIFT), last_loc - first_loc + 1,
                kernel, has_global);
  }
  else if (first_loc != count) {
    flush_local_range(va + (first_loc << PAGE_SHIFT), last_loc - first_loc + 1,
                      has_global);
  }
}

/* old gets the previous entries once the translations are gone. */
void MiClearPtes(ULONG64 *pte, ULONG_PTR va, SIZE_T count, USHORT asid, ULONG64 *old)
{
    SIZE_T first = count, last = 0;
    BOOLEAN has_global = FALSE;
    for (SIZE_T i = 0; i < count; i++) {
        ULONG64 e = pte[i];
        if (old)
            old[i] = e;
        if (e & MM_PTE_VALID) {
            if (first == count)
                first = i;
            last = i;
            if (e & MM_PTE_GLOBAL)
                has_global = TRUE;
            MiForgetLeafPfn(e, va + (i << PAGE_SHIFT));
        }
        pte[i] = 0;
    }
    if (first != count)
        flush_range(va + (first << PAGE_SHIFT), last - first + 1, va >= 0xFFFF800000000000ull, has_global);
}

ULONG64 MiProtectToPte(ULONG protect, BOOLEAN user)
{
    ULONG64 pte = MM_PTE_ACCESSED | MM_PTE_DIRTY | (user ? MM_PTE_USER : 0);
    ULONG base = protect & 0xFF;
    BOOLEAN exec = base & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
    BOOLEAN write = base & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE);
    BOOLEAN cow = base & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY);
    if (!exec)
        pte |= MM_PTE_NX;
    if (write)
        pte |= MM_PTE_RW;
    if (cow)
        pte |= MM_PTE_SW_COW;
    if (protect & PAGE_NOCACHE)
        pte |= MM_PTE_PCD | MM_PTE_PWT;
    /* the page and its data stay, but user mode cannot reach them. */
    if (user && (base == PAGE_NOACCESS || (protect & PAGE_GUARD))) {
        pte &= ~MM_PTE_USER;
        if (protect & PAGE_GUARD)
            pte |= MM_PTE_SW_GUARD;
    }
    return pte;
}

ULONG MiPteToProtect(ULONG64 pte)
{
    if (!(pte & MM_PTE_VALID)) {
        if (pte & MM_SWPTE_COMMITTED)
            return (ULONG)((pte & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
        return 0;
    }
    BOOLEAN ro = !(pte & (MM_PTE_RW | MM_PTE_SW_WATCH | MM_PTE_SW_CODE));
    BOOLEAN exec = !(pte & MM_PTE_NX) || (pte & MM_PTE_SW_SHADOW) != 0;
    ULONG protect;
    if (pte & MM_PTE_SW_COW)
        protect = exec ? PAGE_EXECUTE_WRITECOPY : PAGE_WRITECOPY;
    else if (exec)
        protect = ro ? PAGE_EXECUTE_READ : PAGE_EXECUTE_READWRITE;
    else
        protect = ro ? PAGE_READONLY : PAGE_READWRITE;
    /* a page out of the working set keeps its protection, only its residence changed. */
    if (!(pte & MM_PTE_USER) && !(pte & MM_PTE_SW_TRIMMED))
        return (pte & MM_PTE_SW_GUARD) ? protect | PAGE_GUARD : PAGE_NOACCESS;
    return protect;
}

/* adds access without a shootdown: a processor still holding the old entry faults, which flushes it. */
void MiUpgradePte(ULONG64 *root, ULONG_PTR va, ULONG64 value, USHORT asid)
{
    ULONG64 *pte = MiWalk(root, va, FALSE, 3);
    if (!pte)
        return;
    *pte = value;
    __asm__ volatile("invlpg (%0)" ::"r"(va) : "memory");
}

static volatile LONG g_physmap_unmap_lock;

static BOOLEAN unmap_physmap_page_noflush(ULONG64 pa)
{
  ULONG64 frame = pa & ~(ULONG64)(PAGE_SIZE - 1);
  ULONG_PTR va = (ULONG_PTR)(KiPhysmapBase + frame);

  for (;;) {
    ULONG64 state = KiAcquireRawLock(&g_physmap_unmap_lock);
    ULONG64 *pde = MiWalk(g_kernel_root, va, FALSE, 2);
    if (!pde || !(*pde & MM_PTE_VALID)) {
      KiReleaseRawLock(&g_physmap_unmap_lock, state);
      return FALSE;
    }
    if (!(*pde & MM_PTE_LARGE)) {
      ULONG64 *pt = (ULONG64 *)HalPhysmap(*pde & MM_PTE_ADDR_MASK);
      ULONG idx = (ULONG)((va >> PAGE_SHIFT) & 0x1FFu);
      if (!(pt[idx] & MM_PTE_VALID)) {
        KiReleaseRawLock(&g_physmap_unmap_lock, state);
        return FALSE;
      }
      __atomic_store_n(&pt[idx], 0ull, __ATOMIC_RELEASE);
      KiReleaseRawLock(&g_physmap_unmap_lock, state);
      return TRUE;
    }
    KiReleaseRawLock(&g_physmap_unmap_lock, state);

    ULONG64 pt_pa = MmAllocatePage();
    if (!pt_pa)
      return FALSE;

    state = KiAcquireRawLock(&g_physmap_unmap_lock);
    pde = MiWalk(g_kernel_root, va, FALSE, 2);
    if (!pde || !(*pde & MM_PTE_VALID)) {
      KiReleaseRawLock(&g_physmap_unmap_lock, state);
      MmFreePage(pt_pa);
      return FALSE;
    }
    if (!(*pde & MM_PTE_LARGE)) {
      ULONG64 *pt = (ULONG64 *)HalPhysmap(*pde & MM_PTE_ADDR_MASK);
      ULONG idx = (ULONG)((va >> PAGE_SHIFT) & 0x1FFu);
      BOOLEAN cleared = (pt[idx] & MM_PTE_VALID) != 0;
      if (cleared)
        __atomic_store_n(&pt[idx], 0ull, __ATOMIC_RELEASE);
      KiReleaseRawLock(&g_physmap_unmap_lock, state);
      MmFreePage(pt_pa);
      return cleared;
    }

    ULONG64 base_pa = *pde & MM_PTE_ADDR_MASK & ~0x1FFFFFull;
    ULONG64 leaf_attrs = *pde & ~(MM_PTE_ADDR_MASK | MM_PTE_LARGE);
    ULONG64 *pt = (ULONG64 *)HalPhysmap(pt_pa);
    for (ULONG i = 0; i < 512u; i++)
      pt[i] = (base_pa + ((ULONG64)i << PAGE_SHIFT)) | leaf_attrs;
    pt[(va >> PAGE_SHIFT) & 0x1FFu] = 0;
    ULONG64 pde_table_pa = HalPhysicalOf(pde) & ~(ULONG64)(PAGE_SIZE - 1);
    mi_mark_pt_pfn(pt_pa, mi_level_entry_va(va, 2), pde_table_pa);
    __atomic_store_n(pde,
                     pt_pa | MM_PTE_VALID | MM_PTE_RW | MM_PTE_ACCESSED |
                       MM_PTE_DIRTY,
                     __ATOMIC_RELEASE);
    KiReleaseRawLock(&g_physmap_unmap_lock, state);
    return TRUE;
  }
}

BOOLEAN MiUnmapPhysmapPageNoFlush(ULONG64 pa)
{
  return unmap_physmap_page_noflush(pa);
}

void MiUnmapPhysmapPage(ULONG64 pa)
{
  if (unmap_physmap_page_noflush(pa))
    MiFlushTlbAll();
}

void MiUnmapPhysmapRange(ULONG64 pa, ULONG64 size)
{
  if (!size)
    return;
  ULONG64 start = pa & ~(ULONG64)(PAGE_SIZE - 1);
  ULONG64 end = ROUND_TO_PAGES(pa + size);
  if (end <= start)
    return;
  BOOLEAN any = FALSE;
  for (ULONG64 cur = start; cur < end; cur += PAGE_SIZE) {
    if (unmap_physmap_page_noflush(cur))
      any = TRUE;
  }
  if (any)
    MiFlushTlbAll();
}

BOOLEAN MmIsAddressMappedNoFault(PVOID va)
{
  ULONG_PTR v = (ULONG_PTR)va;
  if ((ULONG_PTR)((LONG_PTR)(v << 16) >> 16) != v)
    return FALSE;
  ULONG64 ram_start = KiPhysmapBase + HalBootInfo->ram_base;
  if (v >= ram_start && v - ram_start < HalBootInfo->ram_size) {
    ULONG64 pa = HalBootInfo->ram_base + (v - ram_start);
    if (MiIsHiddenPhysical(pa))
      return FALSE;
    if (pa >= HalBootInfo->first_free_phys)
      return TRUE;
  }
  ULONG64 *table = (ULONG64 *)HalPhysmap(KiReadCr3() & MM_PTE_ADDR_MASK);
  for (int level = 0; level < 4; level++) {
    ULONG64 e = table[table_index(v, level)];
    if (!(e & MM_PTE_VALID))
      return FALSE;
    if (!MI_PTE_IS_TABLE(e, level)) {
      ULONG shift = 39 - 9 * level;
      ULONG64 mask = (1ull << shift) - 1;
      ULONG64 pa = ((e & MM_PTE_ADDR_MASK) & ~mask) | (v & mask);
      return !MiIsHiddenPhysical(pa);
    }
    table = (ULONG64 *)HalPhysmap(e & MM_PTE_ADDR_MASK);
  }
  return FALSE;
}

BOOLEAN NTAPI MmIsAddressValid(PVOID va)
{
  if (MmIsAddressMappedNoFault(va))
    return TRUE;
  ULONG_PTR v = (ULONG_PTR)va;
  if ((ULONG_PTR)((LONG_PTR)(v << 16) >> 16) != v)
    return FALSE;
  if (v > MIME_USER_ADDRESS_LIMIT && MiSystemImageFault(v))
    return MmIsAddressMappedNoFault(va);
  return FALSE;
}
