/*
 * kernel pool. small allocations come from per size class slabs in physmap pages. allocations above
 * 2 KiB are whole page aligned pages, like on Windows, with their size kept in the pfn.
 */
#include "../ntos.h"

#define POOL_MAGIC 0xB39Au

typedef struct POOL_HEADER {
    ULONG Tag;
    USHORT Class;
    USHORT Magic;
    ULONG64 Size;
} POOL_HEADER;
MIME_STATIC_ASSERT(sizeof(POOL_HEADER) == 16, "pool header");

typedef struct POOL_FREE {
    struct POOL_FREE *Next;
} POOL_FREE;

static constexpr ULONG g_class_size[] = {32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2064};
#define POOL_CLASSES (sizeof(g_class_size) / sizeof(g_class_size[0]))
static POOL_FREE *g_class_free[POOL_CLASSES];
/* real locks, one a size class: a service without the kernel lock frees and allocates too. */
static volatile LONG g_class_lock[POOL_CLASSES];
static SIZE_T g_pool_bytes;

#define POOL_CLASS_PAGED 0x8000u /* in POOL_HEADER.Class: asked as paged pool. */

/*
 * what SystemPoolTagInformation and SystemBigPoolInformation tell: the allocations and frees of each tag with the
 * bytes it holds, paged and not, and every block of whole pages with its size and its tag. a tag takes a slot of the
 * table the first time it allocates and keeps it; the counters are atomic, so the pool's own locks are not held longer.
 */
typedef struct POOL_TAG_USE {
    volatile ULONG Tag;
    volatile ULONG Allocs[2], Frees[2]; /* not paged, then paged */
    volatile SIZE_T Used[2];
} POOL_TAG_USE;

#define POOL_TAG_SLOTS 4096
static POOL_TAG_USE g_tag_use[POOL_TAG_SLOTS];

typedef struct WIN_POOL_BIG_PAGE {
  PVOID Va;
  ULONG Key;
  ULONG Pattern;
  ULONG_PTR NumberOfBytes;
} WIN_POOL_BIG_PAGE;
MIME_STATIC_ASSERT(sizeof(WIN_POOL_BIG_PAGE) == 0x18, "WIN_POOL_BIG_PAGE");

typedef struct WIN_POOL_TRACKER {
  volatile LONG Key;
  volatile LONG NonPagedAllocs;
  volatile LONG NonPagedFrees;
  ULONG Pad;
  volatile SIZE_T NonPagedBytes;
  volatile ULONG PagedAllocs;
  volatile ULONG PagedFrees;
  volatile SIZE_T PagedBytes;
} WIN_POOL_TRACKER;
MIME_STATIC_ASSERT(sizeof(WIN_POOL_TRACKER) == 0x28, "WIN_POOL_TRACKER");

static WIN_POOL_TRACKER *g_win_track;

typedef struct POOL_BIG_BLOCK {
  PVOID Address;
  SIZE_T Size;
  SIZE_T Pages;
  ULONG Tag;
  BOOLEAN Used;
  BOOLEAN Paged;
  BOOLEAN SysVa;
  BOOLEAN Exec;
} POOL_BIG_BLOCK;

#define POOL_BIG_INITIAL 16384u
#define POOL_BIG_MAX (1u << 20)
static POOL_BIG_BLOCK *g_big;
static WIN_POOL_BIG_PAGE *g_win_big;
static ULONG g_big_cap;
static ULONG g_big_used;
static volatile LONG g_big_lock;
static PVOID *g_adopt_big_table;
static SIZE_T *g_adopt_big_size;
static PVOID *g_adopt_track_table;

static void ensure_win_track(void)
{
  if (__atomic_load_n(&g_win_track, __ATOMIC_ACQUIRE))
    return;
  SIZE_T pages = BYTES_TO_PAGES((SIZE_T)POOL_TAG_SLOTS * sizeof(WIN_POOL_TRACKER));
  ULONG64 pa = MmAllocateContiguous(pages);
  if (!pa)
    return;
  WIN_POOL_TRACKER *tbl = HalPhysmap(pa);
  for (ULONG i = 0; i < POOL_TAG_SLOTS; i++) {
    ULONG tag = __atomic_load_n(&g_tag_use[i].Tag, __ATOMIC_RELAXED);
    if (!tag)
      continue;
    tbl[i].Key = (LONG)tag;
    tbl[i].NonPagedAllocs = (LONG)__atomic_load_n(&g_tag_use[i].Allocs[0], __ATOMIC_RELAXED);
    tbl[i].NonPagedFrees = (LONG)__atomic_load_n(&g_tag_use[i].Frees[0], __ATOMIC_RELAXED);
    tbl[i].NonPagedBytes = __atomic_load_n(&g_tag_use[i].Used[0], __ATOMIC_RELAXED);
    tbl[i].PagedAllocs = __atomic_load_n(&g_tag_use[i].Allocs[1], __ATOMIC_RELAXED);
    tbl[i].PagedFrees = __atomic_load_n(&g_tag_use[i].Frees[1], __ATOMIC_RELAXED);
    tbl[i].PagedBytes = __atomic_load_n(&g_tag_use[i].Used[1], __ATOMIC_RELAXED);
  }
  WIN_POOL_TRACKER *expected = nullptr;
  if (!__atomic_compare_exchange_n(&g_win_track, &expected, tbl, FALSE,
                                   __ATOMIC_RELEASE, __ATOMIC_RELAXED))
    MmFreeContiguous(pa, pages);
}

static POOL_TAG_USE *tag_use(ULONG tag, ULONG *slot_out)
{
  if (!tag)
    tag = KI_TAG('N', 'o', 'n', 'e');
  ULONG at = (tag * 0x9E3779B1u) >> 20;
  for (ULONG i = 0; i < POOL_TAG_SLOTS; i++, at = (at + 1) % POOL_TAG_SLOTS) {
    ULONG seen = __atomic_load_n(&g_tag_use[at].Tag, __ATOMIC_RELAXED);
    if (!seen &&
        __atomic_compare_exchange_n(&g_tag_use[at].Tag, &seen, tag, FALSE,
                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
      WIN_POOL_TRACKER *wt = __atomic_load_n(&g_win_track, __ATOMIC_ACQUIRE);
      if (wt)
        __atomic_store_n(&wt[at].Key, (LONG)tag, __ATOMIC_RELAXED);
      if (slot_out)
        *slot_out = at;
      return &g_tag_use[at];
    }
    if (seen == tag) {
      if (slot_out)
        *slot_out = at;
      return &g_tag_use[at];
    }
  }
  return nullptr;
}

static void count_alloc(ULONG tag, BOOLEAN paged, SIZE_T bytes)
{
  ULONG slot = 0;
  POOL_TAG_USE *use = tag_use(tag, &slot);
  if (!use)
    return;
  __atomic_fetch_add(&use->Allocs[paged], 1, __ATOMIC_RELAXED);
  __atomic_fetch_add(&use->Used[paged], bytes, __ATOMIC_RELAXED);
  WIN_POOL_TRACKER *wt = __atomic_load_n(&g_win_track, __ATOMIC_ACQUIRE);
  if (!wt)
    return;
  if (paged) {
    __atomic_fetch_add(&wt[slot].PagedAllocs, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&wt[slot].PagedBytes, bytes, __ATOMIC_RELAXED);
  }
  else {
    __atomic_fetch_add(&wt[slot].NonPagedAllocs, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&wt[slot].NonPagedBytes, bytes, __ATOMIC_RELAXED);
  }
}

static void count_free(ULONG tag, BOOLEAN paged, SIZE_T bytes)
{
  ULONG slot = 0;
  POOL_TAG_USE *use = tag_use(tag, &slot);
  if (!use)
    return;
  __atomic_fetch_add(&use->Frees[paged], 1, __ATOMIC_RELAXED);
  __atomic_fetch_sub(&use->Used[paged], bytes, __ATOMIC_RELAXED);
  WIN_POOL_TRACKER *wt = __atomic_load_n(&g_win_track, __ATOMIC_ACQUIRE);
  if (!wt)
    return;
  if (paged) {
    __atomic_fetch_add(&wt[slot].PagedFrees, 1, __ATOMIC_RELAXED);
    __atomic_fetch_sub(&wt[slot].PagedBytes, bytes, __ATOMIC_RELAXED);
  }
  else {
    __atomic_fetch_add(&wt[slot].NonPagedFrees, 1, __ATOMIC_RELAXED);
    __atomic_fetch_sub(&wt[slot].NonPagedBytes, bytes, __ATOMIC_RELAXED);
  }
}

static ULONG big_hash(PVOID address, ULONG mask)
{
  ULONG64 k = (ULONG64)(ULONG_PTR)address >> PAGE_SHIFT;
  return (ULONG)((k * 0x9E3779B97F4A7C15ull) >> 32) & mask;
}

static void sync_adopted_big_locked(void)
{
  if (g_adopt_big_table)
    __atomic_store_n(g_adopt_big_table, g_win_big, __ATOMIC_RELEASE);
  if (g_adopt_big_size)
    __atomic_store_n(g_adopt_big_size, (SIZE_T)g_big_cap, __ATOMIC_RELEASE);
}

static BOOLEAN big_grow(ULONG target_cap)
{
  if (target_cap > POOL_BIG_MAX)
    return FALSE;
  SIZE_T pages = BYTES_TO_PAGES((SIZE_T)target_cap * sizeof(POOL_BIG_BLOCK));
  ULONG64 pa = MmAllocateContiguous(pages);
  if (!pa)
    return FALSE;
  SIZE_T wpages =
    BYTES_TO_PAGES((SIZE_T)target_cap * sizeof(WIN_POOL_BIG_PAGE));
  ULONG64 wpa = MmAllocateContiguous(wpages);
  if (!wpa) {
    MmFreeContiguous(pa, pages);
    return FALSE;
  }
  POOL_BIG_BLOCK *next = HalPhysmap(pa);
  WIN_POOL_BIG_PAGE *wnext = HalPhysmap(wpa);
  for (ULONG i = 0; i < target_cap; i++)
    wnext[i].Va = (PVOID)1;
  POOL_BIG_BLOCK *old = nullptr;
  WIN_POOL_BIG_PAGE *wold = nullptr;
  ULONG old_cap = 0;
  ULONG64 state = KiAcquireRawLock(&g_big_lock);
  if (g_big_cap >= target_cap) {
    KiReleaseRawLock(&g_big_lock, state);
    MmFreeContiguous(wpa, wpages);
    MmFreeContiguous(pa, pages);
    return TRUE;
  }
  ULONG mask = target_cap - 1u;
  if (g_big) {
    for (ULONG i = 0; i < g_big_cap; i++) {
      if (!g_big[i].Used)
        continue;
      ULONG slot = big_hash(g_big[i].Address, mask);
      while (next[slot].Used)
        slot = (slot + 1u) & mask;
      next[slot] = g_big[i];
      wnext[slot] = (WIN_POOL_BIG_PAGE){
        .Va = g_big[i].Address,
        .Key = g_big[i].Tag,
        .Pattern = g_big[i].Paged ? 1u : (g_big[i].Exec ? 0u : 512u),
        .NumberOfBytes = g_big[i].Pages * PAGE_SIZE,
      };
    }
    old = g_big;
    wold = g_win_big;
    old_cap = g_big_cap;
  }
  g_big = next;
  g_win_big = wnext;
  g_big_cap = target_cap;
  sync_adopted_big_locked();
  KiReleaseRawLock(&g_big_lock, state);
  if (old) {
    SIZE_T old_pages =
      BYTES_TO_PAGES((SIZE_T)old_cap * sizeof(POOL_BIG_BLOCK));
    MmFreeContiguous(HalPhysicalOf(old), old_pages);
  }
  if (wold) {
    SIZE_T wold_pages =
      BYTES_TO_PAGES((SIZE_T)old_cap * sizeof(WIN_POOL_BIG_PAGE));
    MmFreeContiguous(HalPhysicalOf(wold), wold_pages);
  }
  return TRUE;
}

static BOOLEAN big_insert(PVOID address, SIZE_T size, SIZE_T pages, ULONG tag,
                          BOOLEAN paged, BOOLEAN sysva, BOOLEAN exec)
{
  for (;;) {
    ULONG64 state = KiAcquireRawLock(&g_big_lock);
    if (!g_big || !g_big_cap) {
      KiReleaseRawLock(&g_big_lock, state);
      if (!big_grow(POOL_BIG_INITIAL))
        return FALSE;
      continue;
    }
    if (g_big_cap < POOL_BIG_MAX &&
        (g_big_used + 1u) * 4u >= g_big_cap * 3u) {
      ULONG next_cap = g_big_cap * 2u;
      KiReleaseRawLock(&g_big_lock, state);
      if (big_grow(next_cap))
        continue;
      state = KiAcquireRawLock(&g_big_lock);
    }
    if (g_big_used + 1u >= g_big_cap) {
      KiReleaseRawLock(&g_big_lock, state);
      return FALSE;
    }
    ULONG mask = g_big_cap - 1u;
    ULONG slot = big_hash(address, mask);
    while (g_big[slot].Used)
      slot = (slot + 1u) & mask;
    g_big[slot] = (POOL_BIG_BLOCK){
      .Address = address,
      .Size = size,
      .Pages = pages,
      .Tag = tag,
      .Used = TRUE,
      .Paged = paged,
      .SysVa = sysva,
      .Exec = exec,
    };
    if (g_win_big) {
      g_win_big[slot] = (WIN_POOL_BIG_PAGE){
        .Va = address,
        .Key = tag,
        .Pattern = paged ? 1u : (exec ? 0u : 512u),
        .NumberOfBytes = pages * PAGE_SIZE,
      };
    }
    g_big_used++;
    KiReleaseRawLock(&g_big_lock, state);
    return TRUE;
  }
}

static BOOLEAN big_remove(PVOID address, POOL_BIG_BLOCK *out)
{
  ULONG64 state = KiAcquireRawLock(&g_big_lock);
  if (!g_big || !g_big_cap) {
    KiReleaseRawLock(&g_big_lock, state);
    return FALSE;
  }
  ULONG mask = g_big_cap - 1u;
  ULONG slot = big_hash(address, mask);
  ULONG found = ~0u;
  for (ULONG probe = 0; probe < g_big_cap; probe++) {
    ULONG idx = (slot + probe) & mask;
    if (!g_big[idx].Used)
      break;
    if (g_big[idx].Address == address) {
      found = idx;
      break;
    }
  }
  if (found == ~0u) {
    KiReleaseRawLock(&g_big_lock, state);
    return FALSE;
  }
  *out = g_big[found];
  g_big_used--;
  ULONG hole = found;
  for (ULONG cur = (hole + 1u) & mask; g_big[cur].Used;
       cur = (cur + 1u) & mask) {
    ULONG home = big_hash(g_big[cur].Address, mask);
    if (((hole - home) & mask) < ((cur - home) & mask)) {
      g_big[hole] = g_big[cur];
      if (g_win_big)
        g_win_big[hole] = g_win_big[cur];
      hole = cur;
    }
  }
  g_big[hole].Used = FALSE;
  g_big[hole].Address = nullptr;
  if (g_win_big) {
    g_win_big[hole].Va = (PVOID)1;
    g_win_big[hole].Key = 0;
    g_win_big[hole].Pattern = 0;
    g_win_big[hole].NumberOfBytes = 0;
  }
  KiReleaseRawLock(&g_big_lock, state);
  return TRUE;
}

void ExAdoptPoolTables(PVOID *big_table_slot, SIZE_T *big_size_slot,
                       PVOID *track_table_slot)
{
  ensure_win_track();
  ULONG64 state = KiAcquireRawLock(&g_big_lock);
  g_adopt_big_table = big_table_slot;
  g_adopt_big_size = big_size_slot;
  g_adopt_track_table = track_table_slot;
  sync_adopted_big_locked();
  WIN_POOL_TRACKER *wt = __atomic_load_n(&g_win_track, __ATOMIC_ACQUIRE);
  if (g_adopt_track_table && wt)
    __atomic_store_n(g_adopt_track_table, wt, __ATOMIC_RELEASE);
  KiReleaseRawLock(&g_big_lock, state);
}

PVOID ExGetWinPoolTrackTable(void)
{
  ensure_win_track();
  return __atomic_load_n(&g_win_track, __ATOMIC_ACQUIRE);
}

PVOID ExGetWinBigPoolTable(SIZE_T *size_out)
{
  ULONG64 state = KiAcquireRawLock(&g_big_lock);
  PVOID ptr = g_win_big;
  if (size_out)
    *size_out = (SIZE_T)g_big_cap;
  KiReleaseRawLock(&g_big_lock, state);
  return ptr;
}

/* SYSTEM_POOLTAG for each tag, as many as the room holds: the count of all of them. */
ULONG ExQueryPoolTags(PVOID out, ULONG room)
{
    struct {
        ULONG Tag, PagedAllocs, PagedFrees, Pad;
        SIZE_T PagedUsed;
        ULONG NonPagedAllocs, NonPagedFrees;
        SIZE_T NonPagedUsed;
    } *entry = out;
    ULONG count = 0;
    for (ULONG i = 0; i < POOL_TAG_SLOTS; i++) {
        POOL_TAG_USE *use = &g_tag_use[i];
        if (!use->Tag)
            continue;
        if (count < room) {
            entry[count].Tag = use->Tag;
            entry[count].PagedAllocs = use->Allocs[1];
            entry[count].PagedFrees = use->Frees[1];
            entry[count].Pad = 0;
            entry[count].PagedUsed = use->Used[1];
            entry[count].NonPagedAllocs = use->Allocs[0];
            entry[count].NonPagedFrees = use->Frees[0];
            entry[count].NonPagedUsed = use->Used[0];
        }
        count++;
    }
    return count;
}

/* SYSTEM_BIGPOOL_ENTRY for each block of whole pages: kernel and SeDebugPrivilege callers get VirtualAddress | NonPaged. */
ULONG ExQueryBigPool(PVOID out, ULONG room, BOOLEAN include_va)
{
    if (!g_big)
        return 0;
    struct {
        ULONG_PTR VirtualAddress;
        SIZE_T Size;
        ULONG Tag, Pad;
    } *entry = out;
    ULONG count = 0;
    ULONG64 state = KiAcquireRawLock(&g_big_lock);
    for (ULONG i = 0; i < g_big_cap; i++) {
        if (!g_big[i].Used)
            continue;
        if (count < room) {
            ULONG_PTR va = include_va ? ((ULONG_PTR)g_big[i].Address & ~(ULONG_PTR)1) : 0;
            entry[count].VirtualAddress = va | (ULONG_PTR)(!g_big[i].Paged);
            entry[count].Size = g_big[i].Size;
            entry[count].Tag = g_big[i].Tag;
            entry[count].Pad = 0;
        }
        count++;
    }
    KiReleaseRawLock(&g_big_lock, state);
    return count;
}

static int class_for(SIZE_T total)
{
    for (int i = 0; i < (int)POOL_CLASSES; i++)
        if (total <= g_class_size[i])
            return i;
    return -1;
}

/* the pages come without the class lock held, which the page allocator never sees taken. */
static BOOLEAN refill(int cls)
{
    SIZE_T pages = g_class_size[cls] > 512 ? 4 : 1;
    ULONG64 pa = MmAllocateContiguous(pages);
    if (!pa)
        return FALSE;
    for (SIZE_T i = 0; i < pages; i++) {
        PMMPFN p = MiGetPfn(pa + i * PAGE_SIZE);
        if (p)
            p->Flags |= MM_PFN_POOL;
    }
    PUCHAR base = HalPhysmap(pa);
    SIZE_T count = (pages * PAGE_SIZE) / g_class_size[cls];
    POOL_FREE *first = nullptr, *last = (POOL_FREE *)base;
    for (SIZE_T i = 0; i < count; i++) {
        POOL_FREE *f = (POOL_FREE *)(base + i * g_class_size[cls]);
        f->Next = first;
        first = f;
    }
    ULONG64 state = KiAcquireRawLock(&g_class_lock[cls]);
    last->Next = g_class_free[cls];
    g_class_free[cls] = first;
    KiReleaseRawLock(&g_class_lock[cls], state);
    return TRUE;
}

/* above any real address space, and low enough that adding a header size cannot wrap. */
#define POOL_MAX_REQUEST (1ull << 46)

[[clang::noinline, noreturn]] __attribute__((cold)) static void bad_large_free(PVOID p, PVOID caller)
{
    KiLogPrintf("pool: free of %p, a page aligned address that is not a large block, called from %p", p, caller);
    KeBugCheckEx(0x000000C2, 7, (ULONG_PTR)p, (ULONG_PTR)caller, 0); /* BAD_POOL_CALLER, with the caller. */
    __builtin_unreachable();
}

[[clang::noinline, noreturn]] __attribute__((cold)) static void bad_header(PVOID p, const POOL_HEADER *h, PVOID caller)
{
    KiLogPrintf("pool: free of %p with a damaged header, tag %08x, class %u, magic %04x, size %llu, called from %p", p,
                h->Tag, h->Class, h->Magic, h->Size, caller);
    KeBugCheckEx(0x00000019, 0x20, (ULONG_PTR)p, h->Magic, h->Class); /* BAD_POOL_HEADER. */
    __builtin_unreachable();
}

ULONG64 MmAllocateContiguousNoZero(SIZE_T pages);
PVOID MiAllocateSystemPages(SIZE_T pages, ULONG64 attrs, BOOLEAN zero);

[[clang::always_inline]] static inline PVOID pool_alloc(SIZE_T size, ULONG tag,
                                                        BOOLEAN zero,
                                                        BOOLEAN paged,
                                                        BOOLEAN nx)
{
    if (size > POOL_MAX_REQUEST)
        return nullptr;
    if (size == 0)
        size = 1;
    BOOLEAN hvci = HalBootInfo && HalBootInfo->hvci_enabled;
    BOOLEAN exec = !nx && !paged && !hvci;
    SIZE_T total = size + sizeof(POOL_HEADER);
    int cls = exec ? -1 : class_for(total);
    if (cls < 0) {
      SIZE_T pages = BYTES_TO_PAGES(size);
      ULONG64 pa = 0;
      PVOID va = nullptr;
      BOOLEAN sysva = FALSE;
      if (exec || !paged) {
        ULONG64 attrs = exec ? MM_KERNEL_RWX : MM_KERNEL_RW;
        va = MiAllocateSystemPages(pages, attrs, zero);
        if (!va)
          return nullptr;
        sysva = TRUE;
      }
      else {
        pa = zero ? MmAllocateContiguous(pages)
                  : MmAllocateContiguousNoZero(pages);
        if (pa) {
          va = HalPhysmap(pa);
        }
        else {
          va = MiAllocateSystemPages(pages, MM_KERNEL_RW, zero);
          if (!va)
            return nullptr;
          sysva = TRUE;
        }
      }
      if (!big_insert(va, size, pages, tag, paged, sysva, exec)) {
        if (sysva)
          MmFreeIndependentPages(va, pages * PAGE_SIZE);
        else
          MmFreeContiguous(pa, pages);
        return nullptr;
      }
      if (sysva) {
        for (SIZE_T i = 0; i < pages; i++) {
          ULONG64 pte =
            MiReadPte(MiKernelRoot(), (ULONG_PTR)va + (i << PAGE_SHIFT));
          PMMPFN pfn = (pte & MM_PTE_VALID)
                         ? MiGetPfn(pte & MM_PTE_ADDR_MASK)
                         : nullptr;
          if (pfn)
            pfn->Flags |= MM_PFN_POOL;
        }
      }
      else {
        for (SIZE_T i = 0; i < pages; i++) {
          PMMPFN pfn = MiGetPfn(pa + (i << PAGE_SHIFT));
          if (pfn)
            pfn->Flags |= MM_PFN_POOL;
        }
      }
      count_alloc(tag, paged, pages * PAGE_SIZE);
      __atomic_fetch_add(&g_pool_bytes, pages * PAGE_SIZE, __ATOMIC_RELAXED);
      return va;
    }
    POOL_FREE *f;
    for (;;) {
        ULONG64 state = KiAcquireRawLock(&g_class_lock[cls]);
        f = g_class_free[cls];
        if (f)
            g_class_free[cls] = f->Next;
        KiReleaseRawLock(&g_class_lock[cls], state);
        if (f)
            break;
        if (!refill(cls))
            return nullptr;
    }
    __atomic_fetch_add(&g_pool_bytes, g_class_size[cls], __ATOMIC_RELAXED);
    POOL_HEADER *h = (POOL_HEADER *)f;
    h->Tag = tag;
    h->Class = (USHORT)(cls | (paged ? POOL_CLASS_PAGED : 0));
    h->Magic = POOL_MAGIC;
    count_alloc(tag, paged, g_class_size[cls]);
    h->Size = size;
    PVOID body = h + 1;
    if (zero)
        memset(body, 0, size);
    return body;
}

[[clang::always_inline]] static inline void pool_free(PVOID p, ULONG tag)
{
    if (!p)
        return;
    if (((ULONG_PTR)p & (PAGE_SIZE - 1)) == 0) {
      POOL_BIG_BLOCK blk;
      if (!big_remove(p, &blk))
        bad_large_free(p, __builtin_return_address(0));
      count_free(blk.Tag, blk.Paged, blk.Pages * PAGE_SIZE);
      __atomic_fetch_sub(&g_pool_bytes, blk.Pages * PAGE_SIZE,
                         __ATOMIC_RELAXED);
      if (blk.SysVa) {
        for (SIZE_T i = 0; i < blk.Pages; i++) {
          ULONG64 pte =
            MiReadPte(MiKernelRoot(), (ULONG_PTR)p + (i << PAGE_SHIFT));
          PMMPFN pfn = (pte & MM_PTE_VALID)
                         ? MiGetPfn(pte & MM_PTE_ADDR_MASK)
                         : nullptr;
          if (pfn)
            pfn->Flags &= ~MM_PFN_POOL;
        }
        MmFreeIndependentPages(p, blk.Pages * PAGE_SIZE);
      }
      else {
        ULONG64 pa = HalPhysicalOf(p);
        for (SIZE_T i = 0; i < blk.Pages; i++) {
          PMMPFN pfn = MiGetPfn(pa + (i << PAGE_SHIFT));
          if (pfn)
            pfn->Flags &= ~MM_PFN_POOL;
        }
        MmFreeContiguous(pa, blk.Pages);
      }
      return;
    }
    POOL_HEADER *h = (POOL_HEADER *)p - 1;
    if (h->Magic != POOL_MAGIC || (h->Class & ~POOL_CLASS_PAGED) >= POOL_CLASSES)
        bad_header(p, h, __builtin_return_address(0));
    int cls = h->Class & ~POOL_CLASS_PAGED;
    count_free(h->Tag, !!(h->Class & POOL_CLASS_PAGED), g_class_size[cls]);
    h->Magic = 0;
    POOL_FREE *f = (POOL_FREE *)h;
    ULONG64 state = KiAcquireRawLock(&g_class_lock[cls]);
    f->Next = g_class_free[cls];
    g_class_free[cls] = f;
    KiReleaseRawLock(&g_class_lock[cls], state);
    __atomic_fetch_sub(&g_pool_bytes, g_class_size[cls], __ATOMIC_RELAXED);
}

static inline BOOLEAN pool_type_is_nx(POOL_TYPE type)
{
  return (type & 1) != 0 || (type & NonPagedPoolNx) != 0;
}

PVOID NTAPI ExAllocatePool2(POOL_FLAGS flags, SIZE_T size, ULONG tag)
{
  BOOLEAN paged = (flags & POOL_FLAG_PAGED) != 0;
  BOOLEAN nx = !(flags & POOL_FLAG_NON_PAGED_EXECUTE);
  PVOID p = pool_alloc(size, tag, !(flags & POOL_FLAG_UNINITIALIZED), paged, nx);
  if (!p && (flags & POOL_FLAG_RAISE_ON_FAILURE))
    ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
  return p;
}

PVOID NTAPI ExAllocatePoolWithTag(POOL_TYPE type, SIZE_T size, ULONG tag)
{
  return pool_alloc(size, tag, FALSE, (type & 1) != 0, pool_type_is_nx(type));
}

PVOID NTAPI ExAllocatePool(POOL_TYPE type, SIZE_T size)
{
  return pool_alloc(size, KI_TAG('N', 'o', 'n', 'e'), FALSE, (type & 1) != 0,
                    pool_type_is_nx(type));
}

PVOID NTAPI ExAllocatePoolZero(POOL_TYPE type, SIZE_T size, ULONG tag)
{
  return pool_alloc(size, tag, TRUE, (type & 1) != 0, pool_type_is_nx(type));
}

void NTAPI ExFreePoolWithTag(PVOID p, ULONG tag)
{
    pool_free(p, tag);
}

void NTAPI ExFreePool(PVOID p)
{
    pool_free(p, 0);
}

SIZE_T ExQueryPoolUsage(void)
{
    return g_pool_bytes;
}

BOOLEAN MmIsNonPagedPoolNx(PVOID address)
{
  ULONG_PTR va = (ULONG_PTR)address;
  ULONG64 *root = MiKernelRoot();
  if (!root || va <= MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  ULONG64 entry = 0;
  for (int level = 1; level <= 3; level++) {
    ULONG64 *slot = MiWalk(root, va, FALSE, level);
    if (!slot || !(*slot & MM_PTE_VALID))
      return FALSE;
    entry = *slot;
    if (!MI_PTE_IS_TABLE(entry, level))
      break;
  }
#ifdef __x86_64__
  return (entry & MM_PTE_NX) != 0;
#else
  return (entry & MM_PTE_PXN) != 0;
#endif
}

PVOID MimeRtlAllocate(SIZE_T size)
{
  return pool_alloc(size, KI_TAG('R', 't', 'l', ' '), TRUE, FALSE, TRUE);
}

void MimeRtlFree(PVOID p)
{
    pool_free(p, 0);
}

void ExInitializePool(void)
{
  ensure_win_track();
  big_grow(POOL_BIG_INITIAL);
}

SIZE_T NTAPI ExQueryPoolBlockSize(PVOID pool_block, PBOOLEAN quota_charged)
{
  if (quota_charged)
    *quota_charged = FALSE;
  if (!pool_block)
    return 0;
  if (((ULONG_PTR)pool_block & (PAGE_SIZE - 1)) == 0) {
    SIZE_T found = 0;
    ULONG64 state = KiAcquireRawLock(&g_big_lock);
    if (g_big && g_big_cap) {
      ULONG mask = g_big_cap - 1u;
      ULONG slot = big_hash(pool_block, mask);
      for (ULONG step = 0; step < g_big_cap; step++) {
        ULONG idx = (slot + step) & mask;
        if (!g_big[idx].Used)
          break;
        if (g_big[idx].Address == pool_block) {
          found = (SIZE_T)g_big[idx].Pages << PAGE_SHIFT;
          break;
        }
      }
    }
    KiReleaseRawLock(&g_big_lock, state);
    return found;
  }
  POOL_HEADER *h = (POOL_HEADER *)pool_block - 1;
  if (h->Magic == POOL_MAGIC)
    return (SIZE_T)h->Size;
  return 0;
}
