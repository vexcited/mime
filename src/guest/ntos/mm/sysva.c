/* system virtual address space: kernel stacks, driver images and other mappings outside the physmap. */
#include "../ntos.h"

typedef struct SYSVA_RANGE {
    struct SYSVA_RANGE *Next;
    ULONG_PTR Start;
    SIZE_T Pages;
} SYSVA_RANGE;

static SYSVA_RANGE *g_free_ranges;
static ULONG_PTR g_bump = MIME_KVA_SYSTEM;
static KSPIN_LOCK g_lock;

PVOID MmAllocateSystemVa(SIZE_T pages)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    SYSVA_RANGE **link = &g_free_ranges;
    for (SYSVA_RANGE *r = g_free_ranges; r; link = &r->Next, r = r->Next) {
        if (r->Pages >= pages) {
            ULONG_PTR va = r->Start;
            r->Start += pages * PAGE_SIZE;
            r->Pages -= pages;
            if (r->Pages == 0) {
                *link = r->Next;
                ExFreePool(r);
            }
            KeReleaseSpinLock(&g_lock, irql);
            return (PVOID)va;
        }
    }
    ULONG_PTR va = g_bump;
    if (va + pages * PAGE_SIZE > MIME_KVA_SYSTEM + MIME_KVA_SYSTEM_SIZE) {
        KeReleaseSpinLock(&g_lock, irql);
        return nullptr;
    }
    g_bump += pages * PAGE_SIZE;
    KeReleaseSpinLock(&g_lock, irql);
    return (PVOID)va;
}

void MmFreeSystemVa(PVOID va, SIZE_T pages)
{
    SYSVA_RANGE *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), KI_TAG('M', 'm', 'S', 'v'));
    if (!r)
        return; /* leaks the range, which is harmless. */
    r->Start = (ULONG_PTR)va;
    r->Pages = pages;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    r->Next = g_free_ranges;
    g_free_ranges = r;
    KeReleaseSpinLock(&g_lock, irql);
}

ULONG64 MmAllocateContiguousNoZero(SIZE_T pages);

PVOID MiAllocateSystemPages(SIZE_T pages, ULONG64 attrs, BOOLEAN zero)
{
  if (!pages)
    return nullptr;
#ifdef __x86_64__
  ULONG64 took = KiCurrentThread() ? KiForeignEnter(nullptr, nullptr) : 0;
#endif
  PUCHAR va = MmAllocateSystemVa(pages);
  if (!va) {
#ifdef __x86_64__
    KiForeignLeave(took);
#endif
    return nullptr;
  }
  ULONG64 contig = zero ? MmAllocateContiguous(pages)
                        : MmAllocateContiguousNoZero(pages);
  for (SIZE_T i = 0; i < pages; i++) {
    ULONG64 page = contig ? contig + (i << PAGE_SHIFT)
                          : (zero ? MmAllocatePage() : MmAllocatePageNoZero());
    if (!page ||
        !MiMapPage(MiKernelRoot(), (ULONG_PTR)va + i * PAGE_SIZE, page, attrs)) {
      if (contig) {
        for (SIZE_T j = 0; j < i; j++)
          MiUnmapPage(MiKernelRoot(), (ULONG_PTR)va + j * PAGE_SIZE, 0);
        MmFreeContiguous(contig, pages);
      }
      else {
        if (page)
          MmFreePage(page);
        for (SIZE_T j = 0; j < i; j++)
          MmFreePage(
            MiUnmapPage(MiKernelRoot(), (ULONG_PTR)va + j * PAGE_SIZE, 0) &
            MM_PTE_ADDR_MASK);
      }
      MmFreeSystemVa(va, pages);
#ifdef __x86_64__
      KiForeignLeave(took);
#endif
      return nullptr;
    }
  }
#ifdef __x86_64__
  KiForeignLeave(took);
#endif
  return va;
}

PVOID MmAllocateIndependentPages(SIZE_T bytes, ULONG node)
{
  (void)node;
  return MiAllocateSystemPages(BYTES_TO_PAGES(bytes), MM_KERNEL_RW, TRUE);
}

static void unmap_and_free_range(ULONG_PTR va, SIZE_T count)
{
  ULONG64 *root = MiKernelRoot();
#ifdef __x86_64__
  ULONG64 freed[256];
  ULONG n = 0;
  BOOLEAN has_global = FALSE;
  ULONG_PTR first_va = 0;
  ULONG_PTR last_va = 0;

  while (count) {
    SIZE_T chunk = 512 - ((va >> PAGE_SHIFT) & 0x1FF);
    if (chunk > count)
      chunk = count;
    ULONG64 *pte = MiWalk(root, va, FALSE, 3);
    if (pte) {
      for (SIZE_T i = 0; i < chunk; i++) {
        ULONG64 e = pte[i];
        pte[i] = 0;
        if (!(e & MM_PTE_VALID))
          continue;
        ULONG_PTR pva = va + (i << PAGE_SHIFT);
        MiForgetLeafPfn(e, pva);
        if (!n)
          first_va = pva;
        last_va = pva;
        if (e & MM_PTE_GLOBAL)
          has_global = TRUE;
        freed[n++] = e & MM_PTE_ADDR_MASK;
        if (n == RTL_NUMBER_OF(freed)) {
          MiFlushTlbKernelRange(first_va,
                                ((last_va - first_va) >> PAGE_SHIFT) + 1,
                                has_global);
          MmFreePages(freed, n);
          n = 0;
          has_global = FALSE;
        }
      }
    }
    va += chunk << PAGE_SHIFT;
    count -= chunk;
  }
  if (n) {
    MiFlushTlbKernelRange(first_va, ((last_va - first_va) >> PAGE_SHIFT) + 1,
                          has_global);
    MmFreePages(freed, n);
  }
#else
  while (count) {
    SIZE_T chunk = 512 - ((va >> PAGE_SHIFT) & 0x1FF);
    if (chunk > count)
      chunk = count;
    if (chunk > 64)
      chunk = 64;
    ULONG64 *pte = MiWalk(root, va, FALSE, 3);
    if (pte) {
      ULONG64 old[64];
      MiClearPtes(pte, va, chunk, 0, old);
      for (SIZE_T i = 0; i < chunk; i++) {
        if (old[i] & MM_PTE_VALID)
          MmFreePage(old[i] & MM_PTE_ADDR_MASK);
      }
    }
    va += chunk << PAGE_SHIFT;
    count -= chunk;
  }
#endif
}

void MmFreeIndependentPages(PVOID va, SIZE_T bytes)
{
    SIZE_T count = BYTES_TO_PAGES(bytes);
    if (!count)
        return;
#ifdef __x86_64__
    ULONG64 took = KiCurrentThread() ? KiForeignEnter(nullptr, nullptr) : 0;
#endif
    unmap_and_free_range((ULONG_PTR)va, count);
    MmFreeSystemVa(va, count);
#ifdef __x86_64__
    KiForeignLeave(took);
#endif
}

PVOID MmMapPagesInSystem(const ULONG64 *pages, SIZE_T count, ULONG64 attrs)
{
  PUCHAR va = MmAllocateSystemVa(count);
  if (!va)
    return nullptr;
  for (SIZE_T i = 0; i < count; i++) {
    if (!MiMapPageView(MiKernelRoot(), (ULONG_PTR)va + i * PAGE_SIZE,
                       pages[i], attrs)) {
      for (SIZE_T j = 0; j < i; j++)
        MiUnmapPage(MiKernelRoot(), (ULONG_PTR)va + j * PAGE_SIZE, 0);
      MmFreeSystemVa(va, count);
      return nullptr;
    }
  }
  return va;
}

/* with an unmapped guard page below it. the pages of the top of the reserved room are mapped, the rest when it grows. */
PVOID MmAllocateKernelStack(SIZE_T size, SIZE_T reserve, PVOID *limit, PVOID *top)
{
    SIZE_T pages = BYTES_TO_PAGES(size), total = BYTES_TO_PAGES(reserve);
    if (pages > total)
        total = pages;
    PUCHAR va = MmAllocateSystemVa(total + 1);
    if (!va)
        return nullptr;
    SIZE_T first = total - pages + 1;
    for (SIZE_T i = first; i <= total; i++) {
        ULONG64 pa = MmAllocatePage();
        if (!pa || !MiMapPage(MiKernelRoot(), (ULONG_PTR)va + i * PAGE_SIZE, pa, MM_KERNEL_RW)) {
            if (pa)
                MmFreePage(pa);
            for (SIZE_T j = first; j < i; j++)
                MmFreePage(MiUnmapPage(MiKernelRoot(), (ULONG_PTR)va + j * PAGE_SIZE, 0) & MM_PTE_ADDR_MASK);
            MmFreeSystemVa(va, total + 1);
            return nullptr;
        }
    }
    if (limit)
        *limit = va + first * PAGE_SIZE;
    if (top)
        *top = va + (total + 1) * PAGE_SIZE;
    return va;
}

/* maps more pages below the lowest one the thread has, up to the room that was reserved. */
BOOLEAN MmGrowKernelStack(PKTHREAD thread, SIZE_T bytes)
{
    PUCHAR floor = (PUCHAR)thread->StackAllocation + PAGE_SIZE, limit = thread->StackLimit;
    SIZE_T pages = BYTES_TO_PAGES(bytes), room = (SIZE_T)(limit - floor) / PAGE_SIZE;
    if (pages > room)
        pages = room;
    if (!pages)
        return FALSE;
    for (SIZE_T i = 1; i <= pages; i++) {
        ULONG64 pa = MmAllocatePage();
        if (!pa || !MiMapPage(MiKernelRoot(), (ULONG_PTR)limit - i * PAGE_SIZE, pa, MM_KERNEL_RW)) {
            if (pa)
                MmFreePage(pa);
            for (SIZE_T j = 1; j < i; j++)
                MmFreePage(MiUnmapPage(MiKernelRoot(), (ULONG_PTR)limit - j * PAGE_SIZE, 0) & MM_PTE_ADDR_MASK);
            return FALSE;
        }
    }
    thread->StackLimit = limit - pages * PAGE_SIZE;
    return TRUE;
}

void MmFreeKernelStack(PVOID allocation, PVOID limit, SIZE_T reserve)
{
    SIZE_T total = BYTES_TO_PAGES(reserve);
    ULONG_PTR end = (ULONG_PTR)allocation + (total + 1) * PAGE_SIZE;
    ULONG_PTR start = (ULONG_PTR)limit;
    if (end > start)
        unmap_and_free_range(start, (end - start) >> PAGE_SHIFT);
    MmFreeSystemVa(allocation, total + 1);
}
