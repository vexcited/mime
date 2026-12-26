#include "../ntos.h"

#define POOL_HDR_TYPE_FREE 0x00u
#define POOL_HDR_TYPE_NONPAGED 0x02u
#define POOL_HDR_TYPE_PAGED 0x03u

typedef struct POOL_HEADER {
  UCHAR PreviousSize;
  UCHAR PoolIndex;
  UCHAR BlockSize;
  UCHAR PoolType;
  ULONG PoolTag;
  PVOID ProcessBilled;
} POOL_HEADER;
MIME_STATIC_ASSERT(sizeof(POOL_HEADER) == 16, "pool header");

typedef struct POOL_FREE {
  struct POOL_FREE *Next;
} POOL_FREE;

static constexpr ULONG g_class_size[] = {
  32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048,
  2064,
};
#define POOL_CLASSES (sizeof(g_class_size) / sizeof(g_class_size[0]))
static POOL_FREE *g_class_free[POOL_CLASSES];
static volatile LONG g_class_lock[POOL_CLASSES];
static SIZE_T g_pool_bytes;

#define POOL_SLAB_WINDOW (MIME_KVA_SYSTEM + 0x6000000000ull)
#define POOL_SLAB_MAX_PAGES (1u << 20)
#define POOL_SLAB_RUN 4u

/* class + 1 of each page, 0 for none. too large for the .data of windows. */
static UCHAR *g_slab_class;
static ULONG_PTR g_pool_va_base;
static ULONG64 g_pool_va_next_page;

ULONG64 MmAllocateContiguousNoZero(SIZE_T pages);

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
  SIZE_T pages =
    BYTES_TO_PAGES((SIZE_T)POOL_TAG_SLOTS * sizeof(WIN_POOL_TRACKER));
  WIN_POOL_TRACKER *tbl = MiAllocateSystemPages(pages, MM_KERNEL_RW, TRUE);
  if (!tbl)
    return;
  for (ULONG i = 0; i < POOL_TAG_SLOTS; i++) {
    ULONG tag = __atomic_load_n(&g_tag_use[i].Tag, __ATOMIC_RELAXED);
    if (!tag)
      continue;
    tbl[i].Key = (LONG)tag;
    tbl[i].NonPagedAllocs =
      (LONG)__atomic_load_n(&g_tag_use[i].Allocs[0], __ATOMIC_RELAXED);
    tbl[i].NonPagedFrees =
      (LONG)__atomic_load_n(&g_tag_use[i].Frees[0], __ATOMIC_RELAXED);
    tbl[i].NonPagedBytes =
      __atomic_load_n(&g_tag_use[i].Used[0], __ATOMIC_RELAXED);
    tbl[i].PagedAllocs =
      __atomic_load_n(&g_tag_use[i].Allocs[1], __ATOMIC_RELAXED);
    tbl[i].PagedFrees =
      __atomic_load_n(&g_tag_use[i].Frees[1], __ATOMIC_RELAXED);
    tbl[i].PagedBytes =
      __atomic_load_n(&g_tag_use[i].Used[1], __ATOMIC_RELAXED);
  }
  WIN_POOL_TRACKER *expected = nullptr;
  if (!__atomic_compare_exchange_n(&g_win_track, &expected, tbl, FALSE,
                                   __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
    MiFreeSystemPages(tbl, pages);
  }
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
  WIN_POOL_BIG_PAGE *wnext = MiAllocateSystemPages(wpages, MM_KERNEL_RW, TRUE);
  if (!wnext) {
    MmFreeContiguous(pa, pages);
    return FALSE;
  }
  POOL_BIG_BLOCK *next = HalPhysmap(pa);
  for (ULONG i = 0; i < target_cap; i++)
    wnext[i].Va = (PVOID)1;
  POOL_BIG_BLOCK *old = nullptr;
  WIN_POOL_BIG_PAGE *wold = nullptr;
  ULONG old_cap = 0;
  ULONG64 state = KiAcquireRawLock(&g_big_lock);
  if (g_big_cap >= target_cap) {
    KiReleaseRawLock(&g_big_lock, state);
    MiFreeSystemPages(wnext, wpages);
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
    MiFreeSystemPages(wold, wold_pages);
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

/* the class table is in place before the base that leads to it. */
static ULONG_PTR slab_base(void)
{
  ULONG_PTR base = __atomic_load_n(&g_pool_va_base, __ATOMIC_ACQUIRE);
  if (base)
    return base;

  SIZE_T pages = BYTES_TO_PAGES(POOL_SLAB_MAX_PAGES * sizeof(UCHAR));
  ULONG64 pa = MmAllocateContiguous(pages);
  if (!pa)
    return 0;
  UCHAR *table = nullptr;
  if (!__atomic_compare_exchange_n(&g_slab_class, &table, HalPhysmap(pa),
                                   FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    MmFreeContiguous(pa, pages);

  /* one of the 128 large page slots in the first 256 MiB of the window. */
  ULONG64 seed = HalBootInfo->boot_entropy[0] ^ HalBootInfo->boot_entropy[1] ^
                 HalReadCounter();
  ULONG_PTR next =
    POOL_SLAB_WINDOW + (((seed * 0x9E3779B97F4A7C15ull) >> 57) << 21);
  if (__atomic_compare_exchange_n(&g_pool_va_base, &base, next, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return next;
  return base;
}

static BOOLEAN slab_find(ULONG_PTR page_va, UCHAR *cls_out)
{
  ULONG_PTR base = __atomic_load_n(&g_pool_va_base, __ATOMIC_ACQUIRE);
  if (!base || page_va < base ||
      page_va >= base + ((ULONG_PTR)POOL_SLAB_MAX_PAGES << PAGE_SHIFT))
    return FALSE;
  UCHAR entry = __atomic_load_n(&g_slab_class[(page_va - base) >> PAGE_SHIFT],
                                __ATOMIC_ACQUIRE);
  if (!entry)
    return FALSE;
  *cls_out = (UCHAR)(entry - 1);
  return TRUE;
}

static BOOLEAN slab_take_frames(ULONG64 *frames, SIZE_T pages)
{
  ULONG64 run = pages > 1 ? MmAllocateContiguous(pages) : 0;
  for (SIZE_T i = 0; i < pages; i++) {
    frames[i] = run ? run + (i << PAGE_SHIFT) : MmAllocatePage();
    if (!frames[i]) {
      MmFreePages(frames, (ULONG)i);
      return FALSE;
    }
  }
  return TRUE;
}

/* the frames come first: a refill without memory must not use up addresses. */
static PUCHAR slab_map(int cls, SIZE_T pages)
{
  ULONG64 frames[POOL_SLAB_RUN];
  ULONG_PTR base = slab_base();
  if (!base || !slab_take_frames(frames, pages))
    return nullptr;

  ULONG64 first =
    __atomic_fetch_add(&g_pool_va_next_page, pages, __ATOMIC_RELAXED);
  if (first + pages > POOL_SLAB_MAX_PAGES) {
    MmFreePages(frames, (ULONG)pages);
    return nullptr;
  }

  ULONG_PTR va = base + (first << PAGE_SHIFT);
  for (SIZE_T i = 0; i < pages; i++) {
    if (!MiMapPage(MiKernelRoot(), va + (i << PAGE_SHIFT), frames[i],
                   MM_KERNEL_RW)) {
      while (i--)
        MiUnmapPage(MiKernelRoot(), va + (i << PAGE_SHIFT), 0);
      MmFreePages(frames, (ULONG)pages);
      return nullptr;
    }
  }

  for (SIZE_T i = 0; i < pages; i++) {
    PMMPFN pfn = MiGetPfn(frames[i]);
    if (pfn)
      pfn->Flags |= MM_PFN_POOL;
    __atomic_store_n(&g_slab_class[first + i], (UCHAR)(cls + 1),
                     __ATOMIC_RELEASE);
  }
  return (PUCHAR)va;
}

static BOOLEAN refill(int cls)
{
  SIZE_T pages = g_class_size[cls] > 512 ? POOL_SLAB_RUN : 1;
  PUCHAR base = slab_map(cls, pages);
  if (!base)
    return FALSE;
  ULONG slot_size = g_class_size[cls];
  UCHAR blk_units = (UCHAR)(slot_size >> 4);
  SIZE_T per_page = PAGE_SIZE / slot_size;
  POOL_FREE *first = nullptr;
  POOL_FREE *last = nullptr;
  for (SIZE_T pg = 0; pg < pages; pg++) {
    PUCHAR page = base + (pg << PAGE_SHIFT);
    for (SIZE_T i = 0; i < per_page; i++) {
      POOL_HEADER *h = (POOL_HEADER *)(page + i * slot_size);
      h->PreviousSize = i ? blk_units : 0;
      h->PoolIndex = 0;
      h->BlockSize = blk_units;
      h->PoolType = POOL_HDR_TYPE_FREE;
      h->PoolTag = 0;
      h->ProcessBilled = nullptr;
      POOL_FREE *f = (POOL_FREE *)(h + 1);
      f->Next = first;
      if (!last)
        last = f;
      first = f;
    }
    SIZE_T rem = PAGE_SIZE - per_page * slot_size;
    if (rem >= sizeof(POOL_HEADER)) {
      POOL_HEADER *tail = (POOL_HEADER *)(page + per_page * slot_size);
      tail->PreviousSize = blk_units;
      tail->PoolIndex = 0;
      tail->BlockSize = (UCHAR)(rem >> 4);
      tail->PoolType = POOL_HDR_TYPE_FREE;
      tail->PoolTag = 0;
      tail->ProcessBilled = nullptr;
    }
  }
  ULONG64 state = KiAcquireRawLock(&g_class_lock[cls]);
  last->Next = g_class_free[cls];
  g_class_free[cls] = first;
  KiReleaseRawLock(&g_class_lock[cls], state);
  return TRUE;
}

#define POOL_MAX_REQUEST (1ull << 46)

[[clang::noinline, noreturn]] __attribute__((cold)) static void
bad_large_free(PVOID p, PVOID caller)
{
  KiLogPrintf("pool: free of %p, a page aligned address that is not a large "
              "block, called from %p",
              p, caller);
  KeBugCheckEx(0x000000C2, 7, (ULONG_PTR)p, (ULONG_PTR)caller, 0);
  __builtin_unreachable();
}

[[clang::noinline, noreturn]] __attribute__((cold)) static void
bad_header(PVOID p, const POOL_HEADER *h, PVOID caller)
{
  KiLogPrintf("pool: free of %p with a damaged header, tag %08x, blk %u, "
              "type %02x, prev %u, called from %p",
              p, h->PoolTag, h->BlockSize, h->PoolType, h->PreviousSize,
              caller);
  KeBugCheckEx(0x00000019, 0x20, (ULONG_PTR)p, h->PoolType, h->BlockSize);
  __builtin_unreachable();
}

static PVOID take_late_reuse(SIZE_T pages, BOOLEAN exec);
static void free_big_now(PVOID address, SIZE_T pages);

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
    PVOID va = !paged ? take_late_reuse(pages, exec) : nullptr;
    BOOLEAN reused = va != nullptr;
    if (reused) {
      if (zero)
        memset(va, 0, pages * PAGE_SIZE);
    }
    else {
      ULONG64 attrs = exec ? MM_KERNEL_RWX : MM_KERNEL_RW;
      va = MiAllocateSystemPages(pages, attrs, zero);
      if (!va)
        return nullptr;
    }
    if (!big_insert(va, size, pages, tag, paged, TRUE, exec)) {
      if (reused)
        free_big_now(va, pages);
      else
        MiFreeSystemPages(va, pages);
      return nullptr;
    }
    if (!reused) {
      for (SIZE_T i = 0; i < pages; i++) {
        ULONG64 pte =
          MiReadPte(MiKernelRoot(), (ULONG_PTR)va + (i << PAGE_SHIFT));
        PMMPFN pfn =
          (pte & MM_PTE_VALID) ? MiGetPfn(pte & MM_PTE_ADDR_MASK) : nullptr;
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
  ULONG slot_size = g_class_size[cls];
  UCHAR blk_units = (UCHAR)(slot_size >> 4);
  __atomic_fetch_add(&g_pool_bytes, slot_size, __ATOMIC_RELAXED);
  POOL_HEADER *h = (POOL_HEADER *)f - 1;
  ULONG off = (ULONG)((ULONG_PTR)h & (PAGE_SIZE - 1));
  h->PreviousSize = off ? blk_units : 0;
  h->PoolIndex = 0;
  h->BlockSize = blk_units;
  h->PoolTag = tag;
  h->ProcessBilled = nullptr;
  __atomic_store_n(&h->PoolType,
                   paged ? POOL_HDR_TYPE_PAGED : POOL_HDR_TYPE_NONPAGED,
                   __ATOMIC_RELEASE);
  count_alloc(tag, paged, slot_size);
  f->Next = nullptr;
  if (zero)
    memset(f, 0, size);
  return f;
}

static void free_big_now(PVOID address, SIZE_T pages)
{
  for (SIZE_T i = 0; i < pages; i++) {
    ULONG64 pte =
      MiReadPte(MiKernelRoot(), (ULONG_PTR)address + (i << PAGE_SHIFT));
    PMMPFN pfn =
      (pte & MM_PTE_VALID) ? MiGetPfn(pte & MM_PTE_ADDR_MASK) : nullptr;
    if (pfn)
      pfn->Flags &= ~MM_PFN_POOL;
  }
  MiFreeSystemPages(address, pages);
}

/*
 * a driver may look at an object a moment after it was freed, so small runs of
 * pages stay mapped for a while. the blocks themselves are left as they were.
 */
#define POOL_LATE_BLOCK_PAGES 16u
#define POOL_LATE_ENTRIES 256u
#define POOL_LATE_SCAN 64u
#define POOL_LATE_PAGES 16384u
#define POOL_LATE_GRACE_HNS 2000000ull
#define POOL_LATE_EXPIRE_HNS 50000000ull

typedef struct POOL_LATE_FREE {
  struct POOL_LATE_FREE *Next;
  PVOID Address;
  SIZE_T Pages;
  ULONG64 FreedTimeHns;
  BOOLEAN Exec;
} POOL_LATE_FREE;

static POOL_LATE_FREE *g_late_head;
static POOL_LATE_FREE *g_late_tail;
static ULONG g_late_count;
static SIZE_T g_late_pages;
static volatile LONG g_late_lock;

static PVOID take_late_reuse(SIZE_T pages, BOOLEAN exec)
{
  if (pages > POOL_LATE_BLOCK_PAGES ||
      !__atomic_load_n(&g_late_count, __ATOMIC_ACQUIRE))
    return nullptr;
  ULONG64 now = KiQueryInterruptTime();
  POOL_LATE_FREE *found = nullptr;
  ULONG64 state = KiAcquireRawLock(&g_late_lock);
  POOL_LATE_FREE *prev = nullptr;
  POOL_LATE_FREE *cur = g_late_head;
  for (ULONG n = 0; cur && n < POOL_LATE_SCAN; n++) {
    ULONG64 age = now > cur->FreedTimeHns ? now - cur->FreedTimeHns : 0;
    if (age < POOL_LATE_GRACE_HNS)
      break;
    if (cur->Pages == pages && cur->Exec == exec) {
      if (prev)
        prev->Next = cur->Next;
      else
        g_late_head = cur->Next;
      if (g_late_tail == cur)
        g_late_tail = prev;
      g_late_count--;
      g_late_pages -= cur->Pages;
      found = cur;
      break;
    }
    prev = cur;
    cur = cur->Next;
  }
  KiReleaseRawLock(&g_late_lock, state);
  if (!found)
    return nullptr;
  PVOID va = found->Address;
  ExFreePool(found);
  return va;
}

/* the oldest block, once its time has come or too much memory waits. */
static POOL_LATE_FREE *take_late_free(void)
{
  ULONG64 now = KiQueryInterruptTime();
  ULONG64 state = KiAcquireRawLock(&g_late_lock);
  POOL_LATE_FREE *late = g_late_head;
  if (late) {
    ULONG64 age = now > late->FreedTimeHns ? now - late->FreedTimeHns : 0;
    ULONG64 least = g_late_count > POOL_LATE_ENTRIES ? POOL_LATE_GRACE_HNS
                                                     : POOL_LATE_EXPIRE_HNS;
    if (age >= least || g_late_pages > POOL_LATE_PAGES) {
      g_late_head = late->Next;
      if (!g_late_head)
        g_late_tail = nullptr;
      g_late_count--;
      g_late_pages -= late->Pages;
    }
    else {
      late = nullptr;
    }
  }
  KiReleaseRawLock(&g_late_lock, state);
  return late;
}

static BOOLEAN trim_late_free(void)
{
  POOL_LATE_FREE *late = take_late_free();
  if (!late)
    return FALSE;
  free_big_now(late->Address, late->Pages);
  ExFreePool(late);
  return TRUE;
}

[[clang::noinline]] static BOOLEAN free_big_late(const POOL_BIG_BLOCK *blk)
{
  /* the interrupt time does not count from the boot yet. */
  if (!KeBootFiletime)
    return FALSE;
  POOL_LATE_FREE *late =
    ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED,
                    sizeof(*late), KI_TAG('M', 'm', 'L', 'f'));
  if (!late)
    return FALSE;
  late->Next = nullptr;
  late->Address = blk->Address;
  late->Pages = blk->Pages;
  late->FreedTimeHns = KiQueryInterruptTime();
  late->Exec = blk->Exec;
  ULONG64 state = KiAcquireRawLock(&g_late_lock);
  if (g_late_tail)
    g_late_tail->Next = late;
  else
    g_late_head = late;
  g_late_tail = late;
  g_late_count++;
  g_late_pages += late->Pages;
  BOOLEAN over = g_late_count > POOL_LATE_ENTRIES ||
                 g_late_pages > POOL_LATE_PAGES;
  KiReleaseRawLock(&g_late_lock, state);
  if (over && trim_late_free())
    trim_late_free();
  return TRUE;
}

BOOLEAN MmHasCachedBigPool(void)
{
  return __atomic_load_n(&g_late_count, __ATOMIC_ACQUIRE) != 0;
}

void MmTrimBigPoolCache(void)
{
  while (trim_late_free()) {
  }
}

[[clang::always_inline]] static inline void pool_free(PVOID p, ULONG tag)
{
  (void)tag;
  if (!p)
    return;
  if (((ULONG_PTR)p & (PAGE_SIZE - 1)) == 0) {
    POOL_BIG_BLOCK blk;
    if (!big_remove(p, &blk))
      bad_large_free(p, __builtin_return_address(0));
    count_free(blk.Tag, blk.Paged, blk.Pages * PAGE_SIZE);
    __atomic_fetch_sub(&g_pool_bytes, blk.Pages * PAGE_SIZE, __ATOMIC_RELAXED);
    if (blk.SysVa) {
      if (blk.Paged || blk.Pages > POOL_LATE_BLOCK_PAGES ||
          !free_big_late(&blk))
        free_big_now(blk.Address, blk.Pages);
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
  ULONG_PTR addr = (ULONG_PTR)p;
  ULONG_PTR page_va = addr & ~(ULONG_PTR)(PAGE_SIZE - 1);
  ULONG off = (ULONG)(addr - page_va);
  UCHAR cls = 0;
  POOL_HEADER *h = (POOL_HEADER *)p - 1;
  if (!slab_find(page_va, &cls) || cls >= POOL_CLASSES)
    bad_header(p, h, __builtin_return_address(0));
  ULONG slot_size = g_class_size[cls];
  if (off < sizeof(POOL_HEADER) ||
      ((off - sizeof(POOL_HEADER)) % slot_size) != 0 ||
      (off - sizeof(POOL_HEADER) + slot_size) > PAGE_SIZE ||
      h->BlockSize != (UCHAR)(slot_size >> 4)) {
    bad_header(p, h, __builtin_return_address(0));
  }
  UCHAR pool_type =
    __atomic_exchange_n(&h->PoolType, POOL_HDR_TYPE_FREE, __ATOMIC_ACQ_REL);
  if (pool_type != POOL_HDR_TYPE_NONPAGED && pool_type != POOL_HDR_TYPE_PAGED)
    bad_header(p, h, __builtin_return_address(0));
  BOOLEAN paged = pool_type == POOL_HDR_TYPE_PAGED;
  count_free(h->PoolTag, paged, slot_size);
  h->ProcessBilled = nullptr;
  POOL_FREE *f = (POOL_FREE *)p;
  ULONG64 state = KiAcquireRawLock(&g_class_lock[cls]);
  f->Next = g_class_free[cls];
  g_class_free[cls] = f;
  KiReleaseRawLock(&g_class_lock[cls], state);
  __atomic_fetch_sub(&g_pool_bytes, slot_size, __ATOMIC_RELAXED);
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
  slab_base();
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
  ULONG_PTR addr = (ULONG_PTR)pool_block;
  ULONG_PTR page_va = addr & ~(ULONG_PTR)(PAGE_SIZE - 1);
  ULONG off = (ULONG)(addr - page_va);
  UCHAR cls = 0;
  if (!slab_find(page_va, &cls) || cls >= POOL_CLASSES)
    return 0;
  ULONG slot_size = g_class_size[cls];
  if (off < sizeof(POOL_HEADER) ||
      ((off - sizeof(POOL_HEADER)) % slot_size) != 0 ||
      (off - sizeof(POOL_HEADER) + slot_size) > PAGE_SIZE) {
    return 0;
  }
  POOL_HEADER *h = (POOL_HEADER *)pool_block - 1;
  UCHAR pool_type = __atomic_load_n(&h->PoolType, __ATOMIC_ACQUIRE);
  if (pool_type != POOL_HDR_TYPE_NONPAGED && pool_type != POOL_HDR_TYPE_PAGED) {
    return 0;
  }
  if (h->BlockSize != (UCHAR)(slot_size >> 4))
    return 0;
  return ((SIZE_T)h->BlockSize << 4) - sizeof(POOL_HEADER);
}
