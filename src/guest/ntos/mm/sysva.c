/* system virtual address space: kernel stacks, driver images and other mappings outside the physmap. */
#include "../ntos.h"

typedef struct SYSVA_RANGE {
    struct SYSVA_RANGE *Next;
    ULONG_PTR Start;
    SIZE_T Pages;
} SYSVA_RANGE;

#define SYSVA_LIMIT (MIME_KVA_SYSTEM + 0x6000000000ull)

static SYSVA_RANGE *g_free_ranges;
static ULONG_PTR g_bump = MIME_KVA_SYSTEM;
static volatile LONG g_lock;

#define KSTACK_CACHE_ENTRIES 256u
#define KSTACK_REUSE_AGE_HNS 2000000ull
#define KSTACK_EXPIRE_AGE_HNS 50000000ull

typedef struct KSTACK_CACHE_ENTRY {
  PVOID Allocation;
  PVOID Limit;
  SIZE_T Reserve;
  ULONG64 FreedTimeHns;
} KSTACK_CACHE_ENTRY;

static KSTACK_CACHE_ENTRY g_first_kstacks[KSTACK_CACHE_ENTRIES];
static KSTACK_CACHE_ENTRY *g_kstack_cache = g_first_kstacks;
static ULONG g_kstack_cap = KSTACK_CACHE_ENTRIES;
static ULONG g_kstack_head;
static ULONG g_kstack_count;
static volatile LONG g_kstack_lock;

PVOID MmAllocateSystemVa(SIZE_T pages)
{
  SYSVA_RANGE *depleted = nullptr;
  ULONG_PTR va = 0;
  ULONG64 state = KiAcquireRawLock(&g_lock);
#ifdef __x86_64__
  /* the range may be one another processor unmapped since the last flush. */
  if (KeGetPcr()->FlushPending)
    KiSettleTlbFlush();
#endif

  SYSVA_RANGE **link = &g_free_ranges;
  for (SYSVA_RANGE *r = g_free_ranges; r; link = &r->Next, r = r->Next) {
    if (r->Pages < pages)
      continue;
    va = r->Start;
    r->Start += pages * PAGE_SIZE;
    r->Pages -= pages;
    if (!r->Pages) {
      *link = r->Next;
      depleted = r;
    }
    break;
  }

  if (!va && pages <= (SYSVA_LIMIT - g_bump) >> PAGE_SHIFT) {
    va = g_bump;
    g_bump += pages * PAGE_SIZE;
  }
  KiReleaseRawLock(&g_lock, state);

  if (depleted)
    ExFreePool(depleted);
  return (PVOID)va;
}

void MmFreeSystemVa(PVOID va, SIZE_T pages)
{
  SYSVA_RANGE *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r),
                                   KI_TAG('M', 'm', 'S', 'v'));
  if (!r)
    return; /* leaks the range, which is harmless. */
  r->Start = (ULONG_PTR)va;
  r->Pages = pages;

  /* no two ranges of the list touch, so there is one on each side at most. */
  SYSVA_RANGE *merged = nullptr;
  ULONG64 state = KiAcquireRawLock(&g_lock);
  for (SYSVA_RANGE **link = &g_free_ranges; *link;) {
    SYSVA_RANGE *other = *link;
    BOOLEAN below = other->Start + other->Pages * PAGE_SIZE == r->Start;
    if (!below && r->Start + r->Pages * PAGE_SIZE != other->Start) {
      link = &other->Next;
      continue;
    }
    if (below)
      r->Start = other->Start;
    r->Pages += other->Pages;
    *link = other->Next;
    BOOLEAN both = merged != nullptr;
    other->Next = merged;
    merged = other;
    if (both)
      break;
  }
  r->Next = g_free_ranges;
  g_free_ranges = r;
  KiReleaseRawLock(&g_lock, state);

  while (merged) {
    SYSVA_RANGE *next = merged->Next;
    ExFreePool(merged);
    merged = next;
  }
}

ULONG64 MmAllocateContiguousNoZero(SIZE_T pages);

PVOID MiAllocateSystemPages(SIZE_T pages, ULONG64 attrs, BOOLEAN zero)
{
  if (!pages)
    return nullptr;
  PUCHAR va = MmAllocateSystemVa(pages);
  if (!va)
    return nullptr;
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
      return nullptr;
    }
  }
  return va;
}

PVOID MmAllocateIndependentPages(SIZE_T bytes, ULONG node)
{
  (void)node;
#ifdef __x86_64__
  ULONG64 took = KiCurrentThread() ? KiForeignEnter(nullptr, nullptr) : 0;
#endif
  PVOID va = MiAllocateSystemPages(BYTES_TO_PAGES(bytes), MM_KERNEL_RW, TRUE);
#ifdef __x86_64__
  KiForeignLeave(took);
#endif
  return va;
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

void MiFreeSystemPages(PVOID va, SIZE_T pages)
{
  if (!pages)
    return;
  unmap_and_free_range((ULONG_PTR)va, pages);
  MmFreeSystemVa(va, pages);
}

void MmFreeIndependentPages(PVOID va, SIZE_T bytes)
{
#ifdef __x86_64__
  ULONG64 took = KiCurrentThread() ? KiForeignEnter(nullptr, nullptr) : 0;
#endif
  MiFreeSystemPages(va, BYTES_TO_PAGES(bytes));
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

static void free_kernel_stack_now(PVOID allocation, PVOID limit,
                                  SIZE_T reserve)
{
  SIZE_T total = BYTES_TO_PAGES(reserve);
  ULONG_PTR end = (ULONG_PTR)allocation + (total + 1) * PAGE_SIZE;
  ULONG_PTR start = (ULONG_PTR)limit;
  if (end > start)
    unmap_and_free_range(start, (end - start) >> PAGE_SHIFT);
  MmFreeSystemVa(allocation, total + 1);
}

static ULONG64 kstack_age(const KSTACK_CACHE_ENTRY *entry, ULONG64 now)
{
  return now > entry->FreedTimeHns ? now - entry->FreedTimeHns : 0;
}

/* g_kstack_lock held. the oldest stack, if it has waited long enough. */
static BOOLEAN take_oldest_kstack(ULONG64 now, ULONG64 least,
                                  KSTACK_CACHE_ENTRY *out)
{
  if (!g_kstack_count ||
      kstack_age(&g_kstack_cache[g_kstack_head], now) < least)
    return FALSE;
  *out = g_kstack_cache[g_kstack_head];
  g_kstack_head = (g_kstack_head + 1) % g_kstack_cap;
  g_kstack_count--;
  return TRUE;
}

static BOOLEAN take_cached_kstack(SIZE_T pages, SIZE_T total, SIZE_T reserve,
                                  KSTACK_CACHE_ENTRY *out)
{
  ULONG64 now = KiQueryInterruptTime();
  ULONG64 state = KiAcquireRawLock(&g_kstack_lock);
  for (ULONG i = 0; i < g_kstack_count; i++) {
    ULONG idx = (g_kstack_head + i) % g_kstack_cap;
    KSTACK_CACHE_ENTRY *e = &g_kstack_cache[idx];
    if (e->Reserve != reserve)
      continue;
    ULONG_PTR end = (ULONG_PTR)e->Allocation + (total + 1) * PAGE_SIZE;
    if (end - (ULONG_PTR)e->Limit != pages * PAGE_SIZE)
      continue;
    if (kstack_age(e, now) < KSTACK_REUSE_AGE_HNS)
      continue;
    *out = *e;
    for (ULONG j = i; j + 1 < g_kstack_count; j++) {
      ULONG dst = (g_kstack_head + j) % g_kstack_cap;
      ULONG src = (g_kstack_head + j + 1) % g_kstack_cap;
      g_kstack_cache[dst] = g_kstack_cache[src];
    }
    g_kstack_count--;
    KiReleaseRawLock(&g_kstack_lock, state);
    return TRUE;
  }
  KiReleaseRawLock(&g_kstack_lock, state);
  return FALSE;
}

BOOLEAN MmHasCachedKernelStacks(void)
{
  return __atomic_load_n(&g_kstack_count, __ATOMIC_ACQUIRE) != 0;
}

void MmTrimKernelStackCache(void)
{
  ULONG64 now = KiQueryInterruptTime();
  for (;;) {
    KSTACK_CACHE_ENTRY evict;
    ULONG64 state = KiAcquireRawLock(&g_kstack_lock);
    ULONG64 least = g_kstack_count > KSTACK_CACHE_ENTRIES
                      ? KSTACK_REUSE_AGE_HNS
                      : KSTACK_EXPIRE_AGE_HNS;
    BOOLEAN evicted = take_oldest_kstack(now, least, &evict);
    KiReleaseRawLock(&g_kstack_lock, state);
    if (!evicted)
      break;
    free_kernel_stack_now(evict.Allocation, evict.Limit, evict.Reserve);
  }
}

/* with an unmapped guard page below it. the pages of the top of the reserved room are mapped, the rest when it grows. */
PVOID MmAllocateKernelStack(SIZE_T size, SIZE_T reserve, PVOID *limit, PVOID *top)
{
    SIZE_T pages = BYTES_TO_PAGES(size), total = BYTES_TO_PAGES(reserve);
    if (pages > total)
        total = pages;
    KSTACK_CACHE_ENTRY cached;
    if (take_cached_kstack(pages, total, reserve, &cached)) {
      memset(cached.Limit, 0, pages * PAGE_SIZE);
      if (limit)
        *limit = cached.Limit;
      if (top)
        *top = (PUCHAR)cached.Allocation + (total + 1) * PAGE_SIZE;
      return cached.Allocation;
    }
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

/* g_kstack_lock held. returns the old table when it came from the pool. */
static KSTACK_CACHE_ENTRY *grow_kstacks(KSTACK_CACHE_ENTRY *table, ULONG cap)
{
  KSTACK_CACHE_ENTRY *old = g_kstack_cache;
  for (ULONG i = 0; i < g_kstack_count; i++)
    table[i] = old[(g_kstack_head + i) % g_kstack_cap];
  g_kstack_cache = table;
  g_kstack_cap = cap;
  g_kstack_head = 0;
  return old == g_first_kstacks ? nullptr : old;
}

void MmFreeKernelStack(PVOID allocation, PVOID limit, SIZE_T reserve)
{
  if (reserve < 64 * 1024 || reserve > 4 * 1024 * 1024) {
    free_kernel_stack_now(allocation, limit, reserve);
    return;
  }

  KSTACK_CACHE_ENTRY entry = {
    .Allocation = allocation,
    .Limit = limit,
    .Reserve = reserve,
    .FreedTimeHns = KiQueryInterruptTime(),
  };
  KSTACK_CACHE_ENTRY *table = nullptr;
  ULONG cap = 0;
  ULONG64 least = KSTACK_REUSE_AGE_HNS;
  for (;;) {
    KSTACK_CACHE_ENTRY evict;
    BOOLEAN evicted = FALSE;
    ULONG64 state = KiAcquireRawLock(&g_kstack_lock);
    if (g_kstack_count >= KSTACK_CACHE_ENTRIES)
      evicted = take_oldest_kstack(entry.FreedTimeHns, least, &evict);
    if (g_kstack_count == g_kstack_cap && cap > g_kstack_cap)
      table = grow_kstacks(table, cap);
    BOOLEAN kept = g_kstack_count < g_kstack_cap;
    if (kept) {
      ULONG tail = (g_kstack_head + g_kstack_count) % g_kstack_cap;
      g_kstack_cache[tail] = entry;
      g_kstack_count++;
    }
    ULONG full = g_kstack_cap;
    KiReleaseRawLock(&g_kstack_lock, state);

    if (evicted)
      free_kernel_stack_now(evict.Allocation, evict.Limit, evict.Reserve);
    if (table)
      ExFreePool(table);
    if (kept)
      return;
    /* every stack of the table went too short a while ago to be unmapped. */
    cap = full * 2u;
    table = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED,
                            cap * sizeof(*table), KI_TAG('M', 'm', 'K', 's'));
    if (!table) {
      /* without memory for more, the oldest one is the least likely missed. */
      cap = 0;
      least = 0;
    }
  }
}
