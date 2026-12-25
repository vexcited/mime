/* physical memory: pfn database and buddy allocator. */
#include "../ntos.h"

#define MM_MAX_ORDER 16 /* 256 MiB runs, for the window surfaces of large displays. */

static PMMPFN g_pfn;
static ULONG64 g_ram_base;
static ULONG64 g_ram_pages;
static ULONG64 g_phys_pages;
static LIST_ENTRY g_free[MM_MAX_ORDER + 1];
static SIZE_T g_free_pages;
static SIZE_T g_total_pages;
static SIZE_T g_db_extra_pages;
static volatile SIZE_T g_freed_since_discard;
static volatile SIZE_T g_freed_since_sweep; /* pages freed since a trim or sweep handed the free pages back. */
static ULONG g_discard_min_order = 4; /* 64 KiB blocks, or the host's memory block. */
#define DISCARD_BATCH (384ull << 8) /* pages freed between discard passes, 384 MiB. */
#define DISCARD_KEEP_FREE (384ull << 8) /* keep a 384 MiB hot pool of backed pages during active runs. */
#define DISCARD_IDLE_KEEP (256ull << 8) /* keep 256 MiB warm across idle to avoid NPT re-fault storms. */
#define DISCARD_IDLE (1ull << 8)   /* pages freed before an idle discard, 1 MiB. */
#ifdef __x86_64__
#define HOST_PAGE_ORDER 0 /* 4 KiB host pages. */
#else
#define HOST_PAGE_ORDER 2 /* 16 KiB. */
#endif

/*
 * the host backs guest RAM a block at a time, a 2 MiB huge page or a host page, when the guest first writes it, and
 * has nothing for a block it was never given or that was handed back whole. a bit per block says the host may hold
 * memory for it. taking a page of a block without its bit spends a block of credit, which the host grants with
 * MIME_HC_MEM_GRANT only while it can spare the memory, so the guest runs out before the host does. every page of a
 * block without its bit is free, and free blocks that start in one sit on g_spare, so allocations take memory the
 * host already backs first.
 */
static LIST_ENTRY g_spare[MM_MAX_ORDER + 1];
static ULONG g_block_order;
static ULONG *g_backed;
static ULONG64 g_unbacked;          /* blocks without their bit. */
static ULONG64 g_credit;            /* blocks granted and not taken yet. */
static volatile ULONG64 g_refusals; /* allocations that found nothing the host would back. */
static volatile LONG g_granting;
static volatile ULONG64 g_refused_until;
#define CREDIT_LOW (16ull << 20)
#define CREDIT_CHUNK (64ull << 20)
#define REFUSED_HNS (20ull * 10000) /* a host that said no is asked again 20 ms later. */

/*
 * ticket lock over the free lists and counters, taken with interrupts off. user page faults run
 * without the kernel lock, see MmFastFault, so it is the innermost lock and never held across a wait.
 */
static volatile ULONG g_pfn_next, g_pfn_serving;

static ULONG64 pfn_lock(void)
{
    ULONG64 state = KiDisableInterrupts();
    ULONG ticket = __atomic_fetch_add(&g_pfn_next, 1, __ATOMIC_ACQUIRE);
    while (__atomic_load_n(&g_pfn_serving, __ATOMIC_ACQUIRE) != ticket)
        KiPause();
    return state;
}

static void pfn_unlock(ULONG64 state)
{
    __atomic_store_n(&g_pfn_serving, g_pfn_serving + 1, __ATOMIC_RELEASE);
    KiRestoreInterrupts(state);
}

PMMPFN MiGetPfn(ULONG64 pa)
{
    ULONG64 index = (pa - g_ram_base) >> PAGE_SHIFT;
    if (pa < g_ram_base || index >= g_ram_pages)
        return nullptr;
    return &g_pfn[index];
}

static ULONG64 index_to_pa(ULONG64 index)
{
    return g_ram_base + (index << PAGE_SHIFT);
}

static BOOLEAN block_backed(ULONG64 block)
{
    return !g_backed || ((g_backed[block / 32] >> (block % 32)) & 1);
}

static void publish_credit(void)
{
    __atomic_store_n(&HalSharedPage->memory_credit, g_credit << (g_block_order + PAGE_SHIFT), __ATOMIC_RELEASE);
}

/* the pfn lock is held. spends credit for the blocks of a range the host has nothing for yet, or fails. */
static BOOLEAN charge(ULONG64 index, ULONG64 count)
{
    if (!g_backed)
        return TRUE;
    ULONG64 first = index >> g_block_order, last = (index + count - 1) >> g_block_order, need = 0;
    for (ULONG64 b = first; b <= last; b++)
        need += !block_backed(b);
    if (!need)
        return TRUE;
    if (need > g_credit)
        return FALSE;
    for (ULONG64 b = first; b <= last; b++)
        g_backed[b / 32] |= 1u << (b % 32);
    g_credit -= need;
    g_unbacked -= need;
    publish_credit();
    return TRUE;
}

/* the pfn lock is held. a block handed back whole to the host costs it nothing until it is charged again. */
static void uncharge(ULONG64 index, ULONG order)
{
    if (!g_backed || order < g_block_order)
        return;
    ULONG64 first = index >> g_block_order, last = (index + (1ull << order) - 1) >> g_block_order;
    for (ULONG64 b = first; b <= last; b++) {
        if (block_backed(b)) {
            g_backed[b / 32] &= ~(1u << (b % 32));
            g_unbacked++;
        }
    }
}

/*
 * asks the host for credit once it runs low, enough for blocks at least. the caller holds no pfn lock. one
 * processor asks at a time, the others go on with what is left, and a host that refused is let be for a while.
 */
static void grant(ULONG64 blocks)
{
    ULONG64 block_bytes = PAGE_SIZE << g_block_order;
    ULONG64 low = CREDIT_LOW / block_bytes;
    if (low < blocks)
        low = blocks;
    if (!g_backed || !__atomic_load_n(&g_unbacked, __ATOMIC_RELAXED) || __atomic_load_n(&g_credit, __ATOMIC_RELAXED) >= low)
        return;
    if (KiQueryInterruptTime() < __atomic_load_n(&g_refused_until, __ATOMIC_RELAXED))
        return;
    if (__atomic_exchange_n(&g_granting, 1, __ATOMIC_ACQUIRE))
        return;
    ULONG64 want = blocks * block_bytes > CREDIT_CHUNK ? blocks * block_bytes : CREDIT_CHUNK;
    ULONG64 granted = 0;
    if (HalHypercall(MIME_HC_MEM_GRANT, want, 0, 0, 0, 0, 0, &granted) != MIME_HC_STATUS_OK)
        granted = 0;
    ULONG64 got = granted / block_bytes;
    ULONG64 state = pfn_lock();
    g_credit += got;
    publish_credit();
    pfn_unlock(state);
    if (got < blocks || !got)
        __atomic_store_n(&g_refused_until, KiQueryInterruptTime() + REFUSED_HNS, __ATOMIC_RELAXED);
    __atomic_store_n(&g_granting, 0, __ATOMIC_RELEASE);
}

static BOOLEAN pfn_inc_ref(PMMPFN p)
{
  USHORT cur = __atomic_load_n(&p->RefCount, __ATOMIC_RELAXED);
  while (cur > 0 && cur < 0xFFFFu) {
    if (__atomic_compare_exchange_n(&p->RefCount, &cur, (USHORT)(cur + 1u),
                                    FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN pfn_dec_ref(PMMPFN p, BOOLEAN *bad_out)
{
  USHORT cur = __atomic_load_n(&p->RefCount, __ATOMIC_RELAXED);
  while (cur > 0) {
    if (__atomic_compare_exchange_n(&p->RefCount, &cur, (USHORT)(cur - 1u),
                                    FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
      return cur == 1u;
  }
  if (bad_out)
    *bad_out = TRUE;
  return FALSE;
}

static void clear_pfn_free(PMMPFN p, BOOLEAN zero)
{
  p->WsIndex = 0;
  p->PteAddress = 0;
  p->Flags = 0;
  p->Span = 0;
  p->ShareCount = 0;
  p->Pad2 = 0;
  __atomic_store_n(&p->RefCount, 0, __ATOMIC_RELAXED);
  p->PfnEntry1 = zero ? MM_PFN_LOC_ZEROED : MM_PFN_LOC_FREE;
  p->PfnEntry3 = 0;
  p->Pad3 = 0;
  p->PteFrame = 0;
}

static void mark_cached(PMMPFN p, BOOLEAN zero)
{
  clear_pfn_free(p, zero);
  p->Flags = MM_PFN_CACHED;
}

/*
 * a block handed back to the host reads as zeros and costs no host memory. it stays so while it merges
 * only with blocks like it, and its halves stay zero after a split. such blocks sit at the tail of the
 * free lists so allocations reuse memory the host already backs.
 */
static void insert_free(PMMPFN p, ULONG order, BOOLEAN discarded)
{
  p->Flags = MM_PFN_FREE | (discarded ? MM_PFN_DISCARDED : 0);
  p->Order = (UCHAR)order;
  p->ShareCount = 0;
  p->Pad2 = 0;
  __atomic_store_n(&p->RefCount, 0, __ATOMIC_RELAXED);
  p->PfnEntry1 = discarded ? MM_PFN_LOC_ZEROED : MM_PFN_LOC_FREE;
  p->PfnEntry3 = 0;
  p->Pad3 = 0;
  p->PteFrame = 0;
  ULONG64 index = (ULONG64)(p - g_pfn);
  if (!block_backed(index >> g_block_order)) {
    if (index < g_phys_pages)
      InsertHeadList(&g_spare[order], &p->ListEntry);
    else
      InsertTailList(&g_spare[order], &p->ListEntry);
  }
  else if (discarded) {
    InsertTailList(&g_free[order], &p->ListEntry);
  }
  else {
    InsertHeadList(&g_free[order], &p->ListEntry);
  }
}

static void free_block(ULONG64 index, ULONG order, BOOLEAN discarded)
{
  while (order < MM_MAX_ORDER) {
    ULONG64 buddy = index ^ (1ull << order);
    if (buddy + (1ull << order) > g_ram_pages)
      break;
    PMMPFN b = &g_pfn[buddy];
    if (!(b->Flags & MM_PFN_FREE) || b->Order != order)
      break;
    discarded = discarded && (b->Flags & MM_PFN_DISCARDED);
    RemoveEntryList(&b->ListEntry);
    clear_pfn_free(b, discarded);
    index &= ~(1ull << order);
    order++;
  }
  insert_free(&g_pfn[index], order, discarded);
}

/*
 * *zeroed tells whether the block is known to hold zeros. the first need pages of the block are charged, a block the
 * host backs is taken before one it does not, and with no credit left only those are.
 */
static inline SIZE_T backed_free_pages(void)
{
    SIZE_T free = __atomic_load_n(&g_free_pages, __ATOMIC_RELAXED);
    ULONG64 unbacked = __atomic_load_n(&g_unbacked, __ATOMIC_RELAXED) << g_block_order;
    return free > unbacked ? free - (SIZE_T)unbacked : 0;
}

static BOOLEAN alloc_block_mode(ULONG order, ULONG64 need, ULONG64 *out_index,
                                BOOLEAN *zeroed, BOOLEAN allow_spare)
{
  PMMPFN p = nullptr;
  ULONG o = order;
  for (int k = 0; k < 4 && !p; k++) {
    BOOLEAN spare = (k & 1) != 0;
    if (spare && !allow_spare)
      continue;
    BOOLEAN phys_only = k < 2;
    PLIST_ENTRY lists = spare ? g_spare : g_free;
    for (o = order; o <= MM_MAX_ORDER; o++) {
      if (IsListEmpty(&lists[o]))
        continue;
      PMMPFN head = CONTAINING_RECORD(lists[o].Flink, MMPFN, ListEntry);
      ULONG64 idx = (ULONG64)(head - g_pfn);
      if (phys_only && idx + need > g_phys_pages)
        continue;
      if (charge(idx, need)) {
        p = head;
        break;
      }
      if (spare)
        break;
    }
  }
  if (!p)
    return FALSE;
  RemoveEntryList(&p->ListEntry);
  ULONG64 index = (ULONG64)(p - g_pfn);
  BOOLEAN discarded = (p->Flags & MM_PFN_DISCARDED) != 0;
  clear_pfn_free(p, discarded);
  while (o > order) {
    o--;
    insert_free(&g_pfn[index + (1ull << o)], o, discarded);
  }
  *out_index = index;
  *zeroed = discarded;
  return TRUE;
}

static BOOLEAN alloc_block(ULONG order, ULONG64 need, ULONG64 *out_index,
                           BOOLEAN *zeroed)
{
  return alloc_block_mode(order, need, out_index, zeroed, TRUE);
}

static void mark_allocated(ULONG64 index, ULONG64 count)
{
  for (ULONG64 i = 0; i < count; i++) {
    PMMPFN p = &g_pfn[index + i];
    p->WsIndex = 0;
    p->PteAddress = 0;
    p->Flags = MM_PFN_ALLOCATED;
    p->Span = 0;
    p->ShareCount = 1;
    p->Pad2 = 0;
    __atomic_store_n(&p->RefCount, 1, __ATOMIC_RELAXED);
    p->PfnEntry1 = MM_PFN_LOC_ACTIVE;
    p->PfnEntry3 = 0;
    p->Pad3 = 0;
    p->PteFrame = 0;
    MiResetPfnMapping(p, index_to_pa(index + i));
  }
}

/*
 * hands free blocks back to the host, which drops their memory until the guest writes them again. the
 * blocks of a pass are taken off their lists and sent in one report, 255 runs to a hypercall, so the
 * pfn lock is held only to take and to put back. normally only blocks of 64 KiB and more go, or the
 * host's memory block when it is larger, as a smaller piece would split a huge page of the host for a
 * few kilobytes. a block larger than a pass goes alone, when the machine idles, so the kernel lock is
 * never held long.
 */
#define DISCARD_PASS_BYTES (64ull << 20)
#define REPORT_RUNS (PAGE_SIZE / sizeof(MimeReportRun))

static MimeReportRun g_report[REPORT_RUNS] __attribute__((aligned(PAGE_SIZE)));
static ULONG64 g_report_index[REPORT_RUNS];
static volatile LONG g_report_busy;
static volatile ULONG64 g_released_bytes;

/* the pfn lock is held. */
static void take_block(PMMPFN p, ULONG at)
{
  ULONG64 bytes = PAGE_SIZE << p->Order;
  RemoveEntryList(&p->ListEntry);
  clear_pfn_free(p, FALSE);
  g_report_index[at] = (ULONG64)(p - g_pfn);
  g_report[at] = (MimeReportRun){index_to_pa(g_report_index[at]), bytes};
}

/* sends the runs taken and frees them again. false when the host refused. */
static BOOLEAN send_report(ULONG count, BOOLEAN unlocked)
{
  ULONG64 released = 0, done = 0, pa = HalPhysicalOf(g_report);
  ULONG64 status = unlocked ?
    HalHypercallUnlocked(MIME_HC_MEM_REPORT, pa, count, 0, 0, 0, 0,
                         &released) :
    HalHypercall(MIME_HC_MEM_REPORT, pa, count, 0, 0, 0, 0, &released);
  /* a refused report left the memory as it was, not zeroed. */
  BOOLEAN zero = status == MIME_HC_STATUS_OK;
  ULONG64 state = pfn_lock();
  for (ULONG i = 0; i < count; i++) {
    ULONG order = __builtin_ctzll(g_report[i].bytes >> PAGE_SHIFT);
    if (zero)
      uncharge(g_report_index[i], order);
    free_block(g_report_index[i], order, zero);
    done += g_report[i].bytes;
  }
  pfn_unlock(state);
  if (zero)
    __atomic_add_fetch(&g_released_bytes, done, __ATOMIC_RELAXED);
  return zero;
}

#define WHOLE_ORDER 9
#define WHOLE_PAGES (1u << WHOLE_ORDER)
#define WHOLE_KEEP 192u /* 384 MiB. */
#define WHOLE_WARM (128ull << 8) /* of the warm pool, for small pages. */

/*
 * a host that is up for days has few 2 MiB pages left, and one that is handed
 * back rarely comes again. some that the guest frees wait here for the large
 * pages of programs, where each miss of a TLB costs less with them.
 */
static ULONG g_whole[WHOLE_KEEP];
static volatile ULONG g_whole_count;

static SIZE_T whole_pages(void)
{
  return (SIZE_T)__atomic_load_n(&g_whole_count, __ATOMIC_RELAXED)
    << WHOLE_ORDER;
}

/* the pfn lock is held. */
static BOOLEAN take_whole(ULONG64 *index, BOOLEAN *zeroed)
{
  if (!g_whole_count)
    return FALSE;
  *index = (ULONG64)g_whole[--g_whole_count] << WHOLE_ORDER;
  *zeroed = MiGetPfnLocation(&g_pfn[*index]) == MM_PFN_LOC_ZEROED;
  return TRUE;
}

static void release_whole(void)
{
  ULONG64 state = pfn_lock(), index;
  BOOLEAN zeroed;
  while (take_whole(&index, &zeroed)) {
    free_block(index, WHOLE_ORDER, FALSE);
    g_free_pages += WHOLE_PAGES;
  }
  pfn_unlock(state);
}

/*
 * keeps the free blocks a huge page of the host backs. with make the host backs
 * others so, as long as it can. the caller owns the report.
 */
static void keep_whole(BOOLEAN make, BOOLEAN unlocked)
{
  if (g_block_order != WHOLE_ORDER ||
      __atomic_load_n(&g_whole_count, __ATOMIC_RELAXED) == WHOLE_KEEP ||
      __atomic_load_n(&HalSharedPage->memory_pressure, __ATOMIC_ACQUIRE) !=
        MIME_MEMORY_NORMAL)
    return;

  ULONG count = 0, most = make ? WHOLE_KEEP : REPORT_RUNS;
  BOOLEAN zeroed[REPORT_RUNS];
  if (make)
    grant(most);
  ULONG64 state = pfn_lock();
  while (count < most &&
         alloc_block_mode(WHOLE_ORDER, WHOLE_PAGES, &g_report_index[count],
                          &zeroed[count], make)) {
    g_report[count] = (MimeReportRun){index_to_pa(g_report_index[count]),
                                      WHOLE_PAGES << PAGE_SHIFT};
    count++;
  }
  pfn_unlock(state);
  if (!count)
    return;

  ULONG64 whole = 0, pa = HalPhysicalOf(g_report);
  ULONG64 status = unlocked ?
    HalHypercallUnlocked(MIME_HC_MEM_WHOLE, pa, count, make, 0, 0, 0,
                         &whole) :
    HalHypercall(MIME_HC_MEM_WHOLE, pa, count, make, 0, 0, 0, &whole);
  state = pfn_lock();
  for (ULONG i = 0; i < count; i++) {
    if (status == MIME_HC_STATUS_OK && g_report[i].bytes &&
        g_whole_count < WHOLE_KEEP) {
      g_whole[g_whole_count++] = (ULONG)(g_report_index[i] >> WHOLE_ORDER);
      g_free_pages -= WHOLE_PAGES;
    }
    else {
      if (zeroed[i])
        uncharge(g_report_index[i], WHOLE_ORDER);
      free_block(g_report_index[i], WHOLE_ORDER, zeroed[i]);
    }
  }
  pfn_unlock(state);
}

/* pages the guest keeps warm across idle, beside the whole blocks. */
static SIZE_T idle_keep(void)
{
  SIZE_T whole = whole_pages();
  return whole > DISCARD_IDLE_KEEP - WHOLE_WARM ? WHOLE_WARM :
                                                 DISCARD_IDLE_KEEP - whole;
}

static void discard_free(BOOLEAN idle)
{
    SIZE_T keep_pages = idle ? idle_keep() : DISCARD_KEEP_FREE;
    if (backed_free_pages() <= keep_pages) {
        __atomic_store_n(&g_freed_since_discard, 0, __ATOMIC_RELAXED);
        return;
    }
    if (__atomic_exchange_n(&g_report_busy, 1, __ATOMIC_ACQUIRE))
        return;
    keep_whole(FALSE, FALSE);
    if (idle)
      keep_pages = idle_keep();
    ULONG64 budget = DISCARD_PASS_BYTES;
    BOOLEAN left_some = FALSE, refused = FALSE;
    for (ULONG order = g_discard_min_order; order <= MM_MAX_ORDER && !left_some; order++) {
        ULONG64 bytes = (1ull << order) << PAGE_SHIFT;
        SIZE_T order_pages = (SIZE_T)1 << order;
        for (;;) {
            ULONG count = 0;
            ULONG64 state = pfn_lock();
            /* blocks not handed back yet sit at the head. */
            while (count < REPORT_RUNS && !IsListEmpty(&g_free[order])) {
                if (backed_free_pages() <= keep_pages + ((SIZE_T)count + 1u) * order_pages) {
                    left_some = FALSE;
                    break;
                }
                PMMPFN p = CONTAINING_RECORD(g_free[order].Flink, MMPFN, ListEntry);
                if (p->Flags & MM_PFN_DISCARDED)
                    break;
                if (bytes > budget && !(idle && budget == DISCARD_PASS_BYTES && !count)) {
                    /* leave the rest for the next idle pass, not every free until then. */
                    g_freed_since_discard = DISCARD_IDLE;
                    left_some = TRUE;
                    break;
                }
                budget -= (bytes < budget ? bytes : budget);
                take_block(p, count++);
            }
            pfn_unlock(state);
            if (!count)
                break;
            if (!send_report(count, FALSE))
                left_some = refused = TRUE; /* a retry would find the same blocks again. */
            if (left_some || budget == 0)
                break;
        }
        if (budget == 0)
            break;
    }
    /* a pass that used its whole budget leaves the rest for the next idle pass. */
    __atomic_store_n(&g_freed_since_discard, refused || (!left_some && budget) ? 0 : DISCARD_IDLE,
                     __ATOMIC_RELAXED);
    __atomic_store_n(&g_report_busy, 0, __ATOMIC_RELEASE);
}

#define LOOK_ORDER 9

/* whether at least so many pages of a range are free and the host's. */
static BOOLEAN enough_free(ULONG64 at, ULONG64 end, ULONG64 least)
{
  ULONG64 free = 0, state = KiDisableInterrupts();
  BOOLEAN held = KeGetPcr()->Irql < DISPATCH_LEVEL &&
    KiKernelLock[KI_LOCK_OWNER] == KeGetCurrentPrcb()->Number &&
    !KiDispatcherLockHeld();
  if (held)
    KiReleaseKernelLock();
  /* without the pfn lock a page may change meanwhile, take_free looks again. */
  while (at < end && free < least) {
    ULONG flags = __atomic_load_n(&g_pfn[at].Flags, __ATOMIC_RELAXED);
    ULONG order = __atomic_load_n(&g_pfn[at].Order, __ATOMIC_RELAXED);
    if (!(flags & MM_PFN_FREE)) {
      at++;
      continue;
    }
    if (!(flags & MM_PFN_DISCARDED) && order >= HOST_PAGE_ORDER)
      free += 1ull << order;
    at += 1ull << order;
  }
  if (held)
    KiAcquireKernelLock();
  KiRestoreInterrupts(state);
  return free >= least;
}

static ULONG64 take_free(ULONG64 at, ULONG64 end, ULONG *count)
{
  ULONG64 state = pfn_lock();
  while (at < end && *count < REPORT_RUNS) {
    PMMPFN p = &g_pfn[at];
    if (!(p->Flags & MM_PFN_FREE)) {
      at++;
      continue;
    }
    at += 1ull << p->Order;
    if (!(p->Flags & MM_PFN_DISCARDED) && p->Order >= HOST_PAGE_ORDER)
      take_block(p, (*count)++);
  }
  pfn_unlock(state);
  return at;
}

BOOLEAN MmDiscardIdleDue(void)
{
    return g_freed_since_discard >= DISCARD_IDLE &&
           backed_free_pages() > idle_keep();
}

/* the trim thread calls this now and then, the start once with make. */
void MmKeepWholeBlocks(BOOLEAN make)
{
  static SIZE_T seen;
  SIZE_T freed = __atomic_load_n(&g_freed_since_sweep, __ATOMIC_RELAXED);
  if ((freed == seen && !make) ||
      __atomic_exchange_n(&g_report_busy, 1, __ATOMIC_ACQUIRE))
    return;
  seen = freed;
  keep_whole(make, !make);
  __atomic_store_n(&g_report_busy, 0, __ATOMIC_RELEASE);
}

void MmDiscardIdle(void)
{
    if (MmDiscardIdleDue())
        discard_free(TRUE);
}

/* non-temporal stores: a normal fill first reads the page from memory, and the new owner touches little of it at first. */
static void zero_page_nosfence(void *page)
{
#ifdef __x86_64__
    ULONG lines = PAGE_SIZE / 64;
    __asm__ volatile("pxor %%xmm0, %%xmm0\n"
                     "1:\n"
                     "movntdq %%xmm0, (%0)\n"
                     "movntdq %%xmm0, 16(%0)\n"
                     "movntdq %%xmm0, 32(%0)\n"
                     "movntdq %%xmm0, 48(%0)\n"
                     "addq $64, %0\n"
                     "decl %1\n"
                     "jnz 1b\n"
                     : "+r"(page), "+r"(lines)
                     :
                     : "xmm0", "memory", "cc");
#else
    memset(page, 0, PAGE_SIZE);
#endif
}

static void zero_page(void *page)
{
    zero_page_nosfence(page);
#ifdef __x86_64__
    __asm__ volatile("sfence" ::: "memory");
#endif
}

#define CACHE_RUN 128
#define CACHE_MAX 256
#define CACHE_ZERO 1ull

typedef struct DECLSPEC_ALIGN(64) _MM_PAGE_CACHE {
    volatile LONG Busy;
    ULONG Count;
    ULONG64 Pages[CACHE_MAX];
} MM_PAGE_CACHE;

static MM_PAGE_CACHE g_cache[MAXIMUM_PROCESSORS];
static volatile LONG64 g_span_pages; /* free pages set aside, see MmSpanBlock. */

static void cache_lock(MM_PAGE_CACHE *c)
{
    while (__atomic_exchange_n(&c->Busy, 1, __ATOMIC_ACQUIRE))
        KiPause();
}

static void cache_unlock(MM_PAGE_CACHE *c)
{
    __atomic_store_n(&c->Busy, 0, __ATOMIC_RELEASE);
}

/* the pfn lock is held. */
static ULONG take_run(ULONG64 *pages)
{
  ULONG got = 0;
  for (int pass = 0; pass < 2 && got < CACHE_RUN; pass++) {
    BOOLEAN allow_spare = pass != 0;
    for (int order = 7; order >= 0 && got < CACHE_RUN;) {
      ULONG64 index;
      BOOLEAN zero;
      if (got + (1u << order) > CACHE_RUN ||
          !alloc_block_mode((ULONG)order, 1ull << order, &index, &zero,
                            allow_spare)) {
        order--;
        continue;
      }
      for (ULONG64 i = 0; i < (1ull << order); i++) {
        mark_cached(&g_pfn[index + i], zero);
        pages[got++] = index_to_pa(index + i) | (zero ? CACHE_ZERO : 0);
      }
    }
  }
  g_free_pages -= got;
  return got;
}

/* the pfn lock is held. */
static void return_run(const ULONG64 *pages, ULONG count)
{
  for (ULONG i = 0; i < count; i++) {
    ULONG64 pa = pages[i] & ~CACHE_ZERO;
    BOOLEAN zero = (pages[i] & CACHE_ZERO) != 0;
    PMMPFN p = MiGetPfn(pa);
    clear_pfn_free(p, zero);
    free_block((ULONG64)(p - g_pfn), 0, zero);
  }
  g_free_pages += count;
}

static void drain_caches(void)
{
    PKPRCB self = KeGetCurrentPrcb();
    for (ULONG i = 0; i < KeNumberProcessors; i++) {
        MM_PAGE_CACHE *c = &g_cache[i];
        if (i == self->Number)
            continue;
        /*
         * its processor waits for the cache with interrupts off and may hold the kernel lock, so a holder that an
         * interrupt takes away here, to wait for that lock or for its next turn, would never give the cache back.
         */
        ULONG64 interrupts = KiDisableInterrupts();
        if (!__atomic_exchange_n(&c->Busy, 1, __ATOMIC_ACQUIRE)) {
            ULONG64 state = pfn_lock();
            return_run(c->Pages, c->Count);
            c->Count = 0;
            pfn_unlock(state);
            cache_unlock(c);
        }
        KiRestoreInterrupts(interrupts);
    }
}

/* returns the pages the processors keep for their next faults, this one's too. */
static void drain_all_caches(void)
{
    ULONG64 state = KiDisableInterrupts();
    MM_PAGE_CACHE *c = &g_cache[KeGetCurrentPrcb()->Number];
    cache_lock(c);
    ULONG64 lock = pfn_lock();
    return_run(c->Pages, c->Count);
    c->Count = 0;
    pfn_unlock(lock);
    cache_unlock(c);
    KiRestoreInterrupts(state);
    drain_caches();
}

/* interrupts are off. */
static ULONG64 cache_pop(MM_PAGE_CACHE *c)
{
    if (!c->Count) {
        grant(1);
        ULONG64 state = pfn_lock();
        c->Count = take_run(c->Pages);
        pfn_unlock(state);
        if (!c->Count) {
            /* the lists are empty, but other processors' caches may not be. */
            cache_unlock(c);
            drain_caches();
            cache_lock(c);
            state = pfn_lock();
            c->Count = take_run(c->Pages);
            pfn_unlock(state);
#ifdef __x86_64__
            if (!c->Count) {
                MmReleaseSpans(FALSE);
                release_whole();
                state = pfn_lock();
                c->Count = take_run(c->Pages);
                pfn_unlock(state);
            }
#endif
            if (!c->Count) {
                __atomic_add_fetch(&g_refusals, 1, __ATOMIC_RELAXED);
                return 0;
            }
        }
    }
    return c->Pages[--c->Count];
}

/* pages are not cleared. returns how many it got, and zero[i] says page i is known zero. */
static ULONG allocate_pages(ULONG count, ULONG64 *pages, BOOLEAN *zero)
{
  ULONG64 state = KiDisableInterrupts();
  MM_PAGE_CACHE *c = &g_cache[KeGetCurrentPrcb()->Number];
  cache_lock(c);
  ULONG got = 0;
  while (got < count) {
    ULONG64 entry = cache_pop(c);
    if (!entry)
      break;
    pages[got] = entry & ~CACHE_ZERO;
    zero[got] = (entry & CACHE_ZERO) != 0;
    PMMPFN pfn = MiGetPfn(pages[got]);
    if (pfn)
      mark_allocated((ULONG64)(pfn - g_pfn), 1);
    got++;
  }
  cache_unlock(c);
  KiRestoreInterrupts(state);
  return got;
}

ULONG64 MmAllocatePageNoZero(void)
{
    ULONG64 pa;
    BOOLEAN zero;
    return allocate_pages(1, &pa, &zero) ? pa : 0;
}

ULONG64 MmAllocatePage(void)
{
    ULONG64 pa;
    BOOLEAN zero;
    if (!allocate_pages(1, &pa, &zero))
        return 0;
    if (!zero)
        zero_page(HalPhysmap(pa));
    return pa;
}

#ifdef __x86_64__
/* The per-CPU cache hands out runs in reverse order. Only untouched pages
 * need host backing. The zeroing loop touches the others itself. */
static void prepare_writes(const ULONG64 *pages, const BOOLEAN *zero, ULONG n)
{
  const ULONG minimum = 16;
  if (n < minimum ||
      __atomic_load_n(&HalSharedPage->memory_pressure, __ATOMIC_ACQUIRE) !=
        MIME_MEMORY_NORMAL)
    return;

  for (ULONG i = 0; i < n;) {
    ULONG start = i++;
    if (!zero[start])
      continue;
    while (i < n && zero[i] && pages[i] + PAGE_SIZE == pages[i - 1])
      i++;
    if (i - start >= minimum) {
      HalHypercall(MIME_HC_MEM_ADVISE, pages[i - 1], (i - start) * PAGE_SIZE,
                   MIME_MEM_BULK_WRITE, 0, 0, 0, nullptr);
    }
  }
}
#endif

ULONG MmAllocateZeroedPages(ULONG count, ULONG64 *pages, BOOLEAN write)
{
    BOOLEAN zero[MM_BATCH_PAGES];
    if (count > MM_BATCH_PAGES)
        count = MM_BATCH_PAGES;
    ULONG got = allocate_pages(count, pages, zero);
#ifdef __x86_64__
    if (write)
      prepare_writes(pages, zero, got);
#endif
    BOOLEAN did_nt = FALSE;
    for (ULONG i = 0; i < got; i++) {
        if (!zero[i]) {
            zero_page_nosfence(HalPhysmap(pages[i]));
            did_nt = TRUE;
        }
    }
#ifdef __x86_64__
    if (did_nt)
        __asm__ volatile("sfence" ::: "memory");
#endif
    return got;
}

#ifdef __x86_64__
/*
 * a free 2 MiB run, one the host backs whole while more than so many of those
 * are left. the pfn lock is held.
 */
static BOOLEAN take_large(ULONG64 *index, BOOLEAN *zeroed, ULONG leave)
{
  if (g_whole_count > leave && take_whole(index, zeroed))
    return TRUE;
  if (!alloc_block(WHOLE_ORDER, WHOLE_PAGES, index, zeroed))
    return FALSE;
  g_free_pages -= WHOLE_PAGES;
  return TRUE;
}

/* a zeroed 2 MiB run, or 0 without looking further when none is to spare. */
ULONG64 MmTryAllocateLargePage(BOOLEAN write)
{
  const ULONG order = 9;
  const SIZE_T bytes = PAGE_SIZE << order;
  if (MmGetAvailablePages() <= MmGetTotalPages() / 16 ||
      __atomic_load_n(&HalSharedPage->memory_pressure, __ATOMIC_ACQUIRE) !=
        MIME_MEMORY_NORMAL)
    return 0;

  ULONG64 index;
  BOOLEAN zeroed;
  grant((((1ull << order) - 1) >> g_block_order) + 1);
  ULONG64 state = pfn_lock();
  BOOLEAN got = take_large(&index, &zeroed, 0);
  pfn_unlock(state);
  if (!got)
    return 0;

  mark_allocated(index, 1ull << order);
  ULONG64 pa = index_to_pa(index);
  if (!zeroed) {
    for (SIZE_T offset = 0; offset < bytes; offset += PAGE_SIZE)
      zero_page_nosfence((PUCHAR)HalPhysmap(pa) + offset);
    __asm__ volatile("sfence" ::: "memory");
  }
  else if (write) {
    HalHypercall(MIME_HC_MEM_ADVISE, pa, bytes, MIME_MEM_BULK_WRITE, 0, 0, 0,
                 nullptr);
  }
  return pa;
}
#endif

#ifdef __x86_64__
#define SPAN_ORDER 9
#define SPAN_PAGES (1u << SPAN_ORDER)
#define SPAN_NONE 0xFFFFFFu
#define SPAN_QUIET 15 /* looks, 30 s. */
#define SPAN_UNUSED (SPAN_PAGES * 7 / 8)

/*
 * the pages of a 2 MiB range of a program come from one block, each from its
 * own place in it, however long it takes to touch them all. the range then
 * becomes a large page without a copy, and shares a huge page of the host until
 * then. what stays untouched goes back to the free pages after a while, or as
 * soon as memory is short.
 */
typedef struct {
  volatile ULONG64 Left[SPAN_PAGES / 64]; /* pages nobody took. */
  volatile ULONG64 Owner;                 /* the page table of the range. */
  ULONG Seen; /* pages left at the last look. */
  ULONG Quiet;
} MM_SPAN;

static MM_SPAN *g_spans; /* one for each 2 MiB of memory. */

void MmInitializeSpans(void)
{
  ULONG64 bytes = (g_ram_pages >> SPAN_ORDER) * sizeof(MM_SPAN);
  ULONG64 pa = MmAllocateContiguous(ROUND_TO_PAGES(bytes) >> PAGE_SHIFT);
  if (pa)
    __atomic_store_n(&g_spans, (MM_SPAN *)HalPhysmap(pa), __ATOMIC_RELEASE);
}

/*
 * a page nobody touched is zero and passes for one the host has nothing for.
 * with a huge page behind the block that is wrong, which backed says.
 */
static void release_span(ULONG64 block, BOOLEAN backed)
{
  MM_SPAN *s = &g_spans[block];
  for (ULONG w = 0; w < SPAN_PAGES / 64; w++) {
    if (!__atomic_load_n(&s->Left[w], __ATOMIC_RELAXED))
      continue;
    ULONG64 left = __atomic_exchange_n(&s->Left[w], 0, __ATOMIC_ACQ_REL);
    ULONG64 pages[64];
    ULONG count = 0;
    for (; left; left &= left - 1) {
      ULONG64 index = (block << SPAN_ORDER) + w * 64 + __builtin_ctzll(left);
      BOOLEAN zero = MiGetPfnLocation(&g_pfn[index]) == MM_PFN_LOC_ZEROED;
      pages[count++] = index_to_pa(index) |
        (zero && !backed ? CACHE_ZERO : 0);
    }
    if (!count)
      continue;
    __atomic_sub_fetch(&g_span_pages, count, __ATOMIC_RELAXED);
    ULONG64 state = pfn_lock();
    return_run(pages, count);
    pfn_unlock(state);
  }
}

static void unlink_span(ULONG64 block)
{
  ULONG64 owner = __atomic_exchange_n(&g_spans[block].Owner, 0,
                                      __ATOMIC_ACQ_REL);
  PMMPFN pfn = owner ? MiGetPfn(owner << PAGE_SHIFT) : nullptr;
  ULONG link = (ULONG)(block + 1) << 8;
  if (pfn)
    __atomic_compare_exchange_n(&pfn->Span, &link, 0, FALSE, __ATOMIC_ACQ_REL,
                                __ATOMIC_RELAXED);
}

static ULONG64 span_of(const ULONG64 *table, PMMPFN *pfn, ULONG64 *owner)
{
  *owner = HalPhysicalOf(table) >> PAGE_SHIFT;
  *pfn = g_spans ? MiGetPfn(*owner << PAGE_SHIFT) : nullptr;
  if (!*pfn)
    return SPAN_NONE;
  return __atomic_load_n(&(*pfn)->Span, __ATOMIC_ACQUIRE) >> 8;
}

/* the block of the range a table maps, or 0. fresh is set while it may ask. */
ULONG64 MmSpanBlock(const ULONG64 *table, BOOLEAN *fresh)
{
  PMMPFN pfn;
  ULONG64 owner, link = span_of(table, &pfn, &owner);
  if (fresh)
    *fresh = !link;
  if (!link || link == SPAN_NONE || g_spans[link - 1].Owner != owner)
    return 0;
  return index_to_pa((link - 1) << SPAN_ORDER);
}

void MmRefuseSpan(const ULONG64 *table)
{
  PMMPFN pfn;
  ULONG64 owner;
  ULONG none = 0;
  if (!span_of(table, &pfn, &owner))
    __atomic_compare_exchange_n(&pfn->Span, &none, SPAN_NONE << 8, FALSE,
                                __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

/* sets a block aside for the range a table maps, if there is one to spare. */
ULONG64 MmReserveSpan(const ULONG64 *table)
{
  PMMPFN pfn;
  ULONG64 owner;
  if (span_of(table, &pfn, &owner) ||
      MmGetAvailablePages() <= MmGetTotalPages() / 32 ||
      __atomic_load_n(&HalSharedPage->memory_pressure, __ATOMIC_ACQUIRE) !=
        MIME_MEMORY_NORMAL)
    return MmSpanBlock(table, nullptr);

  ULONG64 index;
  BOOLEAN zeroed;
  grant(((SPAN_PAGES - 1) >> g_block_order) + 1);
  ULONG64 state = pfn_lock();
  /* a program may never fill the range. */
  BOOLEAN got = take_large(&index, &zeroed, WHOLE_KEEP / 2);
  pfn_unlock(state);
  if (!got)
    return 0;

  for (ULONG i = 0; i < SPAN_PAGES; i++)
    mark_cached(&g_pfn[index + i], zeroed);
  ULONG64 block = index >> SPAN_ORDER;
  MM_SPAN *s = &g_spans[block];
  s->Owner = owner;
  s->Seen = SPAN_PAGES;
  s->Quiet = 0;
  __atomic_add_fetch(&g_span_pages, SPAN_PAGES, __ATOMIC_RELAXED);
  for (ULONG w = 0; w < SPAN_PAGES / 64; w++)
    __atomic_store_n(&s->Left[w], ~0ull, __ATOMIC_RELEASE);

  ULONG none = 0;
  if (__atomic_compare_exchange_n(&pfn->Span, &none, (ULONG)(block + 1) << 8,
                                  FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
    return index_to_pa(index);
  /* another processor reserved one for the range meanwhile. */
  s->Owner = 0;
  release_span(block, FALSE);
  return MmSpanBlock(table, nullptr);
}

/* zeroed. FALSE when the page is gone, or its owner gave it back. */
BOOLEAN MmTakeSpanPage(ULONG64 block, ULONG at, ULONG64 *page)
{
  ULONG64 index = ((block - g_ram_base) >> PAGE_SHIFT) + at;
  MM_SPAN *s = &g_spans[index >> SPAN_ORDER];
  ULONG64 bit = 1ull << (at & 63);
  if (!(__atomic_load_n(&s->Left[at / 64], __ATOMIC_RELAXED) & bit) ||
      !(__atomic_fetch_and(&s->Left[at / 64], ~bit, __ATOMIC_ACQ_REL) & bit))
    return FALSE;
  __atomic_sub_fetch(&g_span_pages, 1, __ATOMIC_RELAXED);
  BOOLEAN zero = MiGetPfnLocation(&g_pfn[index]) == MM_PFN_LOC_ZEROED;
  mark_allocated(index, 1);
  *page = index_to_pa(index);
  if (!zero)
    zero_page(HalPhysmap(*page));
  return TRUE;
}

/*
 * pages of a range that go while others stay wait in their places for the next
 * commit. returns how many are not of its block, moved to the front.
 */
ULONG MmKeepSpanPages(const ULONG64 *table, ULONG64 *pages, ULONG count)
{
  ULONG64 block = MmSpanBlock(table, nullptr);
  if (!block)
    return count;

  MM_SPAN *s = &g_spans[(block - g_ram_base) >> (PAGE_SHIFT + SPAN_ORDER)];
  ULONG others = 0, gone = 0;
  __atomic_add_fetch(&g_span_pages, count, __ATOMIC_RELAXED);
  for (ULONG i = 0; i < count; i++) {
    ULONG64 at = (pages[i] - block) >> PAGE_SHIFT;
    if (at >= SPAN_PAGES) {
      pages[others++] = pages[i];
      continue;
    }
    PMMPFN p = &g_pfn[((block - g_ram_base) >> PAGE_SHIFT) + at];
    BOOLEAN bad = FALSE;
    if (!(p->Flags & MM_PFN_ALLOCATED) || !pfn_dec_ref(p, &bad)) {
      if (bad)
        KiLogPrintf("MmFreePage: double free %llx", pages[i]);
      gone++;
      continue;
    }
    mark_cached(p, FALSE);
    __atomic_fetch_or(&s->Left[at / 64], 1ull << (at & 63), __ATOMIC_RELEASE);
  }
  __atomic_sub_fetch(&g_span_pages, others + gone, __ATOMIC_RELAXED);
  return others;
}

/* a block the range got whole, whose pages come back to it from now on. */
void MmAdoptSpan(const ULONG64 *table, ULONG64 block)
{
  PMMPFN pfn;
  ULONG64 owner, index = (block - g_ram_base) >> (PAGE_SHIFT + SPAN_ORDER);
  ULONG none = 0;
  if (span_of(table, &pfn, &owner))
    return;
  g_spans[index].Owner = owner;
  g_spans[index].Seen = 0;
  g_spans[index].Quiet = 0;
  __atomic_compare_exchange_n(&pfn->Span, &none, (ULONG)(index + 1) << 8,
                              FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

BOOLEAN MmSpanTaken(ULONG64 block)
{
  MM_SPAN *s = &g_spans[(block - g_ram_base) >> (PAGE_SHIFT + SPAN_ORDER)];
  ULONG64 left = 0;
  for (ULONG w = 0; w < SPAN_PAGES / 64; w++)
    left |= __atomic_load_n(&s->Left[w], __ATOMIC_ACQUIRE);
  return !left;
}

/* the range is unmapped whole, or its table goes. */
void MmReleaseSpan(const ULONG64 *table)
{
  ULONG64 owner = HalPhysicalOf(table) >> PAGE_SHIFT;
  PMMPFN pfn = MiGetPfn(owner << PAGE_SHIFT);
  if (!pfn)
    return;
  ULONG link = __atomic_exchange_n(&pfn->Span, 0, __ATOMIC_ACQ_REL) >> 8;
  if (!link || link == SPAN_NONE || g_spans[link - 1].Owner != owner)
    return;
  g_spans[link - 1].Owner = 0;
  release_span(link - 1, FALSE);
}

/* hands the free pages of a block nearly nobody uses to the host. */
static ULONG return_block(ULONG64 block, ULONG count)
{
  ULONG64 at = block << SPAN_ORDER, end = at + SPAN_PAGES;
  while (at < end) {
    at = take_free(at, end, &count);
    if (count == REPORT_RUNS) {
      send_report(count, TRUE);
      count = 0;
    }
  }
  return count;
}

void MmReleaseSpans(BOOLEAN quiet)
{
  if (!g_spans || !__atomic_load_n(&g_span_pages, __ATOMIC_RELAXED))
    return;
  BOOLEAN report = quiet &&
    !__atomic_exchange_n(&g_report_busy, 1, __ATOMIC_ACQUIRE);
  ULONG count = 0;
  for (ULONG64 block = 0; block < g_ram_pages >> SPAN_ORDER; block++) {
    MM_SPAN *s = &g_spans[block];
    ULONG left = 0;
    for (ULONG w = 0; w < SPAN_PAGES / 64; w++)
      left += __builtin_popcountll(
        __atomic_load_n(&s->Left[w], __ATOMIC_RELAXED));
    if (!left)
      continue;
    if (quiet && left != s->Seen) {
      s->Seen = left;
      s->Quiet = 0;
      continue;
    }
    if (quiet && ++s->Quiet < SPAN_QUIET)
      continue;
    /* a range nothing is mapped in may ask again. */
    if (left == SPAN_PAGES)
      unlink_span(block);
    BOOLEAN unused = report && left >= SPAN_UNUSED;
    release_span(block, unused);
    if (unused)
      count = return_block(block, count);
  }
  if (count)
    send_report(count, TRUE);
  if (report)
    __atomic_store_n(&g_report_busy, 0, __ATOMIC_RELEASE);
}
#endif

/* never triggers a discard pass, for paths that run without the kernel lock. */
static void free_pages(const ULONG64 *pages, ULONG count, BOOLEAN zero)
{
  ULONG64 state = KiDisableInterrupts();
  MM_PAGE_CACHE *c = &g_cache[KeGetCurrentPrcb()->Number];
  cache_lock(c);
  ULONG freed = 0;
  for (ULONG i = 0; i < count; i++) {
    PMMPFN p = MiGetPfn(pages[i]);
    if (!p || !(p->Flags & MM_PFN_ALLOCATED) ||
        (p->Flags & (MM_PFN_FREE | MM_PFN_CACHED | MM_PFN_RESERVED))) {
      KiLogPrintf("MmFreePage: bad page %llx", pages[i]);
      continue;
    }
    BOOLEAN bad = FALSE;
    if (!pfn_dec_ref(p, &bad)) {
      if (bad)
        KiLogPrintf("MmFreePage: double free %llx", pages[i]);
      continue;
    }
    mark_cached(p, zero);
    if (c->Count == CACHE_MAX) {
      ULONG64 lock = pfn_lock();
      return_run(c->Pages, CACHE_MAX / 2);
      pfn_unlock(lock);
      memmove(c->Pages, c->Pages + CACHE_MAX / 2,
              (CACHE_MAX - CACHE_MAX / 2) * sizeof(ULONG64));
      c->Count = CACHE_MAX - CACHE_MAX / 2;
    }
    c->Pages[c->Count++] = pages[i] | (zero ? CACHE_ZERO : 0);
    freed++;
  }
  cache_unlock(c);
  KiRestoreInterrupts(state);
  if (freed) {
    __atomic_add_fetch(&g_freed_since_discard, freed, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_freed_since_sweep, freed, __ATOMIC_RELAXED);
  }
}

/*
 * gives the host the free pages of every memory block of its that has a share
 * of 1 / 2^share or more of them. the others stay whole: the guest uses their
 * free pages first, and without its huge page each miss of a TLB in the block
 * costs more.
 */
void MmReleaseFreeMemory(ULONG share)
{
  __atomic_store_n(&g_freed_since_sweep, 0, __ATOMIC_RELAXED);
  drain_all_caches();
  if (__atomic_load_n(&HalSharedPage->memory_pressure, __ATOMIC_ACQUIRE) !=
      MIME_MEMORY_NORMAL)
    release_whole();
  if (__atomic_exchange_n(&g_report_busy, 1, __ATOMIC_ACQUIRE))
    return;
  BOOLEAN whole = g_block_order >= LOOK_ORDER, taken = TRUE;
  ULONG64 size = 1ull << (whole ? g_block_order : LOOK_ORDER);
  ULONG64 least = whole ? size >> share : 1;
  ULONG count = 0;
  for (ULONG64 at = 0; at < g_ram_pages && taken;) {
    ULONG64 end = (at | (size - 1)) + 1;
    if (end > g_ram_pages)
      end = g_ram_pages;
    if (!enough_free(at, end, least)) {
      at = end;
      continue;
    }
    while (at < end && taken) {
      at = take_free(at, end, &count);
      if (count == REPORT_RUNS) {
        taken = send_report(count, TRUE);
        count = 0;
      }
    }
    /* a free run may reach past the block. */
    at = (at + size - 1) & ~(size - 1);
  }
  if (count)
    send_report(count, TRUE);
  __atomic_store_n(&g_report_busy, 0, __ATOMIC_RELEASE);
}

SIZE_T MmFreedSinceSweep(void)
{
    return __atomic_load_n(&g_freed_since_sweep, __ATOMIC_RELAXED);
}

ULONG64 MmGetReleasedBytes(void)
{
    return __atomic_load_n(&g_released_bytes, __ATOMIC_RELAXED);
}

void MmFreePagesQuiet(const ULONG64 *pages, ULONG count)
{
    free_pages(pages, count, FALSE);
}

/* for pages taken for a fault and never used, which are still zero. */
void MmFreeZeroedPagesQuiet(const ULONG64 *pages, ULONG count)
{
    free_pages(pages, count, TRUE);
}

void MmFreePages(const ULONG64 *pages, ULONG count)
{
    free_pages(pages, count, FALSE);
    if (g_freed_since_discard >= DISCARD_BATCH &&
        backed_free_pages() > DISCARD_KEEP_FREE)
        discard_free(FALSE);
}

void MmFreePage(ULONG64 pa)
{
    MmFreePages(&pa, 1);
}

void MmReferencePage(ULONG64 pa)
{
  PMMPFN p = MiGetPfn(pa);
  if (p && (p->Flags & MM_PFN_ALLOCATED) &&
      !(p->Flags & (MM_PFN_FREE | MM_PFN_CACHED)))
    pfn_inc_ref(p);
}

void MmDereferencePage(ULONG64 pa)
{
  PMMPFN p = MiGetPfn(pa);
  if (p && (p->Flags & MM_PFN_ALLOCATED) &&
      !(p->Flags & (MM_PFN_FREE | MM_PFN_CACHED)))
    MmFreePage(pa);
}

static ULONG64 allocate_contiguous(SIZE_T pages, BOOLEAN unlocked, BOOLEAN zero)
{
    if (pages == 0)
        return 0;
    ULONG order = 0;
    while ((1ull << order) < pages)
        order++;
    if (order > MM_MAX_ORDER)
        return 0;
    grant(((pages - 1) >> g_block_order) + 2);
    ULONG64 state = pfn_lock();
    ULONG64 index;
    BOOLEAN zeroed;
    BOOLEAN ok = alloc_block(order, pages, &index, &zeroed);
    if (!ok) {
        /* cached pages may be what keeps a run from forming. */
        pfn_unlock(state);
        drain_caches();
#ifdef __x86_64__
        MmReleaseSpans(FALSE);
#endif
        release_whole();
        state = pfn_lock();
        ok = alloc_block(order, pages, &index, &zeroed);
    }
    if (ok) {
        for (ULONG64 i = pages; i < (1ull << order); i++)
            free_block(index + i, 0, zeroed);
        mark_allocated(index, pages);
        g_free_pages -= pages;
    }
    pfn_unlock(state);
    if (!ok) {
        __atomic_add_fetch(&g_refusals, 1, __ATOMIC_RELAXED);
        return 0;
    }
    ULONG64 pa = index_to_pa(index);
    if (zero && !zeroed) {
        if (unlocked)
            KiZeroUnlocked(HalPhysmap(pa), pages << PAGE_SHIFT);
        else
            memset(HalPhysmap(pa), 0, pages << PAGE_SHIFT);
    }
    return pa;
}

ULONG64 MmAllocateContiguous(SIZE_T pages)
{
    return allocate_contiguous(pages, FALSE, TRUE);
}

ULONG64 MmAllocateContiguousNoZero(SIZE_T pages)
{
    return allocate_contiguous(pages, FALSE, FALSE);
}

static void free_contiguous_run_state(ULONG64 start, ULONG64 end,
                                      BOOLEAN discarded)
{
  while (start < end) {
    ULONG order = 0;
    while (order < MM_MAX_ORDER &&
           (start & ((1ull << (order + 1)) - 1)) == 0 &&
           start + (1ull << (order + 1)) <= end)
      order++;
    free_block(start, order, discarded);
    start += 1ull << order;
  }
}

static void free_contiguous_run(ULONG64 start, ULONG64 end)
{
  free_contiguous_run_state(start, end, FALSE);
}

void MmFreeContiguous(ULONG64 pa, SIZE_T pages)
{
  if (pages <= 1) {
    if (pages == 1)
      MmFreePage(pa);
    return;
  }
  SIZE_T freed = 0;
  ULONG64 run_start = 0, run_end = 0;
  ULONG64 state = pfn_lock();
  for (SIZE_T i = 0; i < pages; i++) {
    ULONG64 page_pa = pa + (i << PAGE_SHIFT);
    PMMPFN p = MiGetPfn(page_pa);
    if (!p || !(p->Flags & MM_PFN_ALLOCATED) ||
        (p->Flags & (MM_PFN_FREE | MM_PFN_CACHED | MM_PFN_RESERVED))) {
      if (run_start < run_end) {
        free_contiguous_run(run_start, run_end);
        run_start = run_end = 0;
      }
      KiLogPrintf("MmFreePage: bad page %llx", page_pa);
      continue;
    }
    BOOLEAN bad = FALSE;
    if (!pfn_dec_ref(p, &bad)) {
      if (run_start < run_end) {
        free_contiguous_run(run_start, run_end);
        run_start = run_end = 0;
      }
      if (bad)
        KiLogPrintf("MmFreePage: double free %llx", page_pa);
      continue;
    }
    ULONG64 index = (ULONG64)(p - g_pfn);
    clear_pfn_free(p, FALSE);
    if (run_start == run_end)
      run_start = index;
    run_end = index + 1;
    freed++;
  }
  if (run_start < run_end)
    free_contiguous_run(run_start, run_end);
  g_free_pages += freed;
  pfn_unlock(state);
  if (freed) {
    __atomic_add_fetch(&g_freed_since_discard, freed, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_freed_since_sweep, freed, __ATOMIC_RELAXED);
    if (g_freed_since_discard >= DISCARD_BATCH &&
        backed_free_pages() > DISCARD_KEEP_FREE)
      discard_free(FALSE);
  }
}

SIZE_T MmGetFreePages(void)
{
    SIZE_T pages = __atomic_load_n(&g_free_pages, __ATOMIC_RELAXED);
    for (ULONG i = 0; i < KeNumberProcessors; i++)
        pages += g_cache[i].Count;
    return pages + whole_pages() +
      __atomic_load_n(&g_span_pages, __ATOMIC_RELAXED);
}

SIZE_T MmGetTotalPages(void)
{
    return g_total_pages;
}

/* pages of free blocks the host has nothing for, and how many of them it could still back. */
static void spare_pages(ULONG64 *spare, ULONG64 *backable)
{
    *spare = __atomic_load_n(&g_unbacked, __ATOMIC_RELAXED) << g_block_order;
    *backable = (__atomic_load_n(&g_credit, __ATOMIC_RELAXED) << g_block_order) +
                (__atomic_load_n(&HalSharedPage->memory_grantable, __ATOMIC_ACQUIRE) >> PAGE_SHIFT);
}

/* free physical memory a program could have now, bounded by both installed RAM and what the host can back. */
SIZE_T MmGetAvailablePages(void)
{
    SIZE_T free = MmGetFreePages();
    ULONG64 spare, backable;
    spare_pages(&spare, &backable);
    if (spare > free)
        spare = free;
    SIZE_T can_alloc = (SIZE_T)(free - spare + (spare < backable ? spare : backable));
    SIZE_T backing = (SIZE_T)(g_ram_pages - g_db_extra_pages);
    SIZE_T in_use = backing > free ? backing - free : 0;
    SIZE_T phys_left = g_total_pages > in_use ? g_total_pages - in_use : 0;
    return phys_left < can_alloc ? phys_left : can_alloc;
}

/* pages in use, pages the host can still back, and the current commit limit (RAM plus host swap). */
void MmGetCommitBacking(SIZE_T *in_use_out, SIZE_T *can_alloc_out, SIZE_T *limit_out)
{
    SIZE_T free = MmGetFreePages();
    ULONG64 spare, backable;
    spare_pages(&spare, &backable);
    if (spare > free)
        spare = free;
    SIZE_T can_alloc = (SIZE_T)(free - spare + (spare < backable ? spare : backable));
    SIZE_T backing = (SIZE_T)(g_ram_pages - g_db_extra_pages);
    SIZE_T in_use = backing > free ? backing - free : 0;
    SIZE_T swap_limit = (SIZE_T)(__atomic_load_n(&HalSharedPage->memory_swap_limit, __ATOMIC_ACQUIRE) >> PAGE_SHIFT);
    SIZE_T limit = g_total_pages + swap_limit;
    if (limit > backing)
        limit = backing;
    *in_use_out = in_use;
    *can_alloc_out = can_alloc;
    *limit_out = limit;
}

void MmRefreshMemoryStats(void)
{
    ULONG64 granted = 0;
    HalHypercall(MIME_HC_MEM_GRANT, 0, 0, 0, 0, 0, 0, &granted);
}

/* the free memory the host could not back now, which the commit limit leaves out. */
SIZE_T MmGetUnbackablePages(void)
{
    SIZE_T in_use, can_alloc, limit;
    MmGetCommitBacking(&in_use, &can_alloc, &limit);
    SIZE_T free_within = limit > in_use ? limit - in_use : 0;
    return free_within > can_alloc ? free_within - can_alloc : 0;
}

/* counts allocations that found no page, so a fault can tell whether it failed for want of memory. */
ULONG64 MmGetAllocationFailures(void)
{
    return __atomic_load_n(&g_refusals, __ATOMIC_RELAXED);
}

/* the host is short: the credit not spent yet goes back, and every block is asked for again. */
void MmReturnCredit(void)
{
    ULONG64 state = pfn_lock();
    g_credit = 0;
    publish_credit();
    pfn_unlock(state);
}

PVOID NTAPI MmAllocateContiguousPages(SIZE_T bytes)
{
    ULONG64 pa = MmAllocateContiguous(BYTES_TO_PAGES(bytes));
    return pa ? HalPhysmap(pa) : nullptr;
}

/*
 * clearing tens of megabytes the host backs again page by page takes a tenth of a second, so the kernel lock is let go
 * meanwhile. the caller is below dispatch level and relies on nothing only the kernel lock guards.
 */
PVOID NTAPI MmAllocateContiguousPagesUnlocked(SIZE_T bytes)
{
    ULONG64 pa = allocate_contiguous(BYTES_TO_PAGES(bytes), TRUE, TRUE);
    return pa ? HalPhysmap(pa) : nullptr;
}

void NTAPI MmFreeContiguousPages(PVOID va, SIZE_T bytes)
{
    if (va)
        MmFreeContiguous(HalPhysicalOf(va), BYTES_TO_PAGES(bytes));
}

typedef struct CONTIG_ALLOC {
  LIST_ENTRY Link;
  PVOID Va;
  ULONG64 Pa;
  SIZE_T Pages;
  BOOLEAN LowMem;
} CONTIG_ALLOC;

static LIST_ENTRY g_contig_list;
static KSPIN_LOCK g_contig_lock;

#define LOW_CONTIG_BASE 0x100000ull
#define LOW_CONTIG_MAX_PAGES 4096u
#define LOW_CONTIG_WORDS (LOW_CONTIG_MAX_PAGES / 64u)
static ULONG64 g_low_contig_base;
static ULONG64 g_low_contig_pages;
static ULONG64 g_low_contig_bitmap[LOW_CONTIG_WORDS];
static KSPIN_LOCK g_low_contig_lock;

static ULONG64 alloc_low_contiguous(SIZE_T pages, ULONG64 low_pa,
                                    ULONG64 high_pa, ULONG64 boundary_pages)
{
  if (!g_low_contig_pages || !pages || pages > g_low_contig_pages)
    return 0;
  ULONG64 slice_end = g_low_contig_base + (g_low_contig_pages << PAGE_SHIFT) - 1;
  ULONG64 min_pa = low_pa > g_low_contig_base ? low_pa : g_low_contig_base;
  ULONG64 max_pa = high_pa < slice_end ? high_pa : slice_end;
  ULONG64 alloc_bytes = (ULONG64)pages << PAGE_SHIFT;
  if (min_pa > max_pa || max_pa - min_pa < alloc_bytes - 1)
    return 0;
  ULONG64 max_span = max_pa - g_low_contig_base;
  if (max_span < PAGE_SIZE - 1)
    return 0;
  ULONG64 min_idx = (min_pa - g_low_contig_base) >> PAGE_SHIFT;
  ULONG64 max_idx = (max_span - (PAGE_SIZE - 1)) >> PAGE_SHIFT;
  if (max_idx < min_idx || max_idx - min_idx + 1 < pages)
    return 0;

  ULONG64 base_pfn = g_low_contig_base >> PAGE_SHIFT;
  KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_low_contig_lock);
  for (ULONG64 idx = min_idx; idx + pages <= max_idx + 1;) {
    if (boundary_pages) {
      ULONG64 pfn = base_pfn + idx;
      ULONG64 mask = ~(boundary_pages - 1);
      if ((pfn & mask) != ((pfn + pages - 1) & mask)) {
        ULONG64 next_pfn = (pfn + boundary_pages) & mask;
        if (next_pfn < base_pfn)
          break;
        idx = next_pfn - base_pfn;
        continue;
      }
    }
    BOOLEAN free_run = TRUE;
    ULONG64 bad = 0;
    for (ULONG64 k = 0; k < pages; k++) {
      ULONG64 bit = idx + k;
      if ((g_low_contig_bitmap[bit >> 6] >> (bit & 63u)) & 1ull) {
        free_run = FALSE;
        bad = bit;
        break;
      }
    }
    if (!free_run) {
      idx = bad + 1;
      continue;
    }
    for (ULONG64 k = 0; k < pages; k++) {
      ULONG64 bit = idx + k;
      g_low_contig_bitmap[bit >> 6] |= 1ull << (bit & 63u);
    }
    KeReleaseSpinLock(&g_low_contig_lock, irql);
    return g_low_contig_base + (idx << PAGE_SHIFT);
  }
  KeReleaseSpinLock(&g_low_contig_lock, irql);
  return 0;
}

static void free_low_contiguous(ULONG64 pa, SIZE_T pages)
{
  if (!g_low_contig_pages || pa < g_low_contig_base)
    return;
  ULONG64 idx = (pa - g_low_contig_base) >> PAGE_SHIFT;
  if (idx + pages > g_low_contig_pages)
    return;
  KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_low_contig_lock);
  for (SIZE_T k = 0; k < pages; k++) {
    ULONG64 bit = idx + k;
    g_low_contig_bitmap[bit >> 6] &= ~(1ull << (bit & 63u));
  }
  KeReleaseSpinLock(&g_low_contig_lock, irql);
}

static BOOLEAN alloc_block_range(ULONG64 pages, ULONG64 min_idx,
                                 ULONG64 max_idx, ULONG64 boundary_pages,
                                 ULONG64 *out_index, BOOLEAN *zeroed)
{
  ULONG min_order = 0;
  while ((1ull << min_order) < pages)
    min_order++;
  if (min_order > MM_MAX_ORDER)
    return FALSE;
  ULONG64 phys_base = g_ram_base >> PAGE_SHIFT;
  for (int k = 0; k < 2; k++) {
    PLIST_ENTRY lists = k ? g_spare : g_free;
    for (ULONG o = min_order; o <= MM_MAX_ORDER; o++) {
      for (PLIST_ENTRY cur = lists[o].Flink; cur != &lists[o];
           cur = cur->Flink) {
        PMMPFN p = CONTAINING_RECORD(cur, MMPFN, ListEntry);
        ULONG64 b_start = (ULONG64)(p - g_pfn);
        ULONG64 b_end = b_start + (1ull << o);
        ULONG64 cand_start = b_start > min_idx ? b_start : min_idx;
        ULONG64 cand_end = b_end < max_idx + 1 ? b_end : max_idx + 1;
        if (cand_start >= cand_end || cand_end - cand_start < pages)
          continue;
        if (boundary_pages) {
          ULONG64 pfn = phys_base + cand_start;
          ULONG64 mask = ~(boundary_pages - 1);
          if ((pfn & mask) != ((pfn + pages - 1) & mask)) {
            ULONG64 next_pfn = (pfn + boundary_pages) & mask;
            if (next_pfn < phys_base)
              continue;
            cand_start = next_pfn - phys_base;
            if (cand_start >= cand_end || cand_end - cand_start < pages)
              continue;
          }
        }
        if (!charge(cand_start, pages))
          continue;
        RemoveEntryList(&p->ListEntry);
        BOOLEAN discarded = (p->Flags & MM_PFN_DISCARDED) != 0;
        clear_pfn_free(p, discarded);
        if (cand_start > b_start)
          free_contiguous_run_state(b_start, cand_start, discarded);
        if (cand_start + pages < b_end)
          free_contiguous_run_state(cand_start + pages, b_end, discarded);
        *out_index = cand_start;
        *zeroed = discarded;
        return TRUE;
      }
    }
  }
  return FALSE;
}

static ULONG64 allocate_contiguous_range(SIZE_T pages, ULONG64 min_idx,
                                         ULONG64 max_idx,
                                         ULONG64 boundary_pages)
{
  if (pages == 0)
    return 0;
  grant(((pages - 1) >> g_block_order) + 2);
  ULONG64 state = pfn_lock();
  ULONG64 index = 0;
  BOOLEAN zeroed = FALSE;
  BOOLEAN ok = alloc_block_range(pages, min_idx, max_idx, boundary_pages,
                                 &index, &zeroed);
  if (!ok) {
    pfn_unlock(state);
    drain_caches();
    release_whole();
    state = pfn_lock();
    ok = alloc_block_range(pages, min_idx, max_idx, boundary_pages, &index,
                           &zeroed);
  }
  if (ok) {
    mark_allocated(index, pages);
    g_free_pages -= pages;
  }
  pfn_unlock(state);
  if (!ok) {
    __atomic_add_fetch(&g_refusals, 1, __ATOMIC_RELAXED);
    return 0;
  }
  ULONG64 pa = index_to_pa(index);
  if (!zeroed)
    memset(HalPhysmap(pa), 0, pages << PAGE_SHIFT);
  return pa;
}

enum {
  MM_CACHE_HW_COHERENT = 3,
  MM_CACHE_USWC = 5,
  MM_CACHE_MAXIMUM = 6,
};

static ULONG64 contiguous_pte_attrs(MEMORY_CACHING_TYPE cache,
                                    BOOLEAN executable)
{
  ULONG c = (ULONG)cache;
#ifdef __x86_64__
  if (c == (ULONG)MmCached || c == MM_CACHE_HW_COHERENT)
    return (executable && !VslIsHvciEnabled()) ? MM_KERNEL_RWX : MM_KERNEL_RW;
  if (c == (ULONG)MmWriteCombined || c == MM_CACHE_USWC)
    return MM_KERNEL_RW | MM_PTE_PWT;
  return MM_KERNEL_RW | MM_PTE_PCD | MM_PTE_PWT;
#else
  if (c == (ULONG)MmCached || c == MM_CACHE_HW_COHERENT)
    return (executable && !VslIsHvciEnabled()) ? MM_KERNEL_RWX : MM_KERNEL_RW;
  return (MM_KERNEL_RW & ~MM_PTE_ATTR(7)) | MM_PTE_UNCACHED;
#endif
}

PVOID MiAllocateContiguousMemory(SIZE_T size, PHYSICAL_ADDRESS lowest,
                                 PHYSICAL_ADDRESS highest,
                                 PHYSICAL_ADDRESS boundary,
                                 MEMORY_CACHING_TYPE cache, BOOLEAN executable)
{
  if (!size || size > (~(SIZE_T)0 - PAGE_SIZE + 1))
    return nullptr;
  if ((ULONG)cache >= MM_CACHE_MAXIMUM)
    return nullptr;
  ULONG64 bnd = (ULONG64)boundary.QuadPart;
  if (bnd && ((bnd & (PAGE_SIZE - 1)) != 0 || (bnd & (bnd - 1)) != 0))
    return nullptr;
  SIZE_T pages = BYTES_TO_PAGES(size);
  ULONG64 alloc_bytes = (ULONG64)pages << PAGE_SHIFT;
  if (bnd && alloc_bytes > bnd)
    return nullptr;
  ULONG64 low_raw = (ULONG64)lowest.QuadPart;
  if (low_raw > ~0ull - (PAGE_SIZE - 1))
    return nullptr;
  ULONG64 low_pa = (low_raw + PAGE_SIZE - 1) & ~(ULONG64)(PAGE_SIZE - 1);
  ULONG64 high_pa = (ULONG64)highest.QuadPart;
  if (low_pa > high_pa)
    return nullptr;
  ULONG64 boundary_pages = bnd >> PAGE_SHIFT;
  ULONG64 pa = 0;
  BOOLEAN low_mem = FALSE;

  if (high_pa < g_ram_base) {
    pa = alloc_low_contiguous(pages, low_pa, high_pa, boundary_pages);
    if (!pa)
      return nullptr;
    low_mem = TRUE;
  }
  else {
    ULONG64 ram_end = g_ram_base + (g_ram_pages << PAGE_SHIFT) - 1;
    ULONG64 min_pa = low_pa > g_ram_base ? low_pa : g_ram_base;
    ULONG64 max_pa = high_pa < ram_end ? high_pa : ram_end;
    if (min_pa <= max_pa && max_pa - min_pa >= alloc_bytes - 1) {
      ULONG64 max_span = max_pa - g_ram_base;
      if (max_span >= PAGE_SIZE - 1) {
        ULONG64 min_idx = (min_pa - g_ram_base) >> PAGE_SHIFT;
        ULONG64 max_idx = (max_span - (PAGE_SIZE - 1)) >> PAGE_SHIFT;
        if (max_idx >= min_idx && max_idx - min_idx + 1 >= pages) {
          pa = allocate_contiguous_range(pages, min_idx, max_idx,
                                         boundary_pages);
        }
      }
    }
    if (!pa && g_low_contig_pages && low_pa < g_ram_base) {
      pa = alloc_low_contiguous(pages, low_pa, high_pa, boundary_pages);
      if (pa)
        low_mem = TRUE;
    }
    if (!pa)
      return nullptr;
  }

  CONTIG_ALLOC *entry = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry),
                                        KI_TAG('M', 'm', 'C', 'm'));
  if (!entry) {
    if (low_mem)
      free_low_contiguous(pa, pages);
    else
      MmFreeContiguous(pa, pages);
    return nullptr;
  }
  PVOID va = MmAllocateSystemVa(pages);
  if (!va) {
    if (low_mem)
      free_low_contiguous(pa, pages);
    else
      MmFreeContiguous(pa, pages);
    ExFreePool(entry);
    return nullptr;
  }
  ULONG64 attrs = contiguous_pte_attrs(cache, executable);
  for (SIZE_T i = 0; i < pages; i++) {
    if (!MiMapPage(MiKernelRoot(), (ULONG_PTR)va + (i << PAGE_SHIFT),
                   pa + (i << PAGE_SHIFT), attrs)) {
      for (SIZE_T j = 0; j < i; j++)
        MiUnmapPage(MiKernelRoot(), (ULONG_PTR)va + (j << PAGE_SHIFT), 0);
      MmFreeSystemVa(va, pages);
      if (low_mem)
        free_low_contiguous(pa, pages);
      else
        MmFreeContiguous(pa, pages);
      ExFreePool(entry);
      return nullptr;
    }
  }
  if (low_mem)
    memset(va, 0, pages << PAGE_SHIFT);
  entry->Va = va;
  entry->Pa = pa;
  entry->Pages = pages;
  entry->LowMem = low_mem;
  KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_contig_lock);
  InsertHeadList(&g_contig_list, &entry->Link);
  KeReleaseSpinLock(&g_contig_lock, irql);
  return va;
}

PVOID NTAPI MmAllocateContiguousMemorySpecifyCache(SIZE_T size,
                                                   PHYSICAL_ADDRESS lowest,
                                                   PHYSICAL_ADDRESS highest,
                                                   PHYSICAL_ADDRESS boundary,
                                                   MEMORY_CACHING_TYPE cache)
{
  return MiAllocateContiguousMemory(size, lowest, highest, boundary, cache,
                                    FALSE);
}

PVOID NTAPI MmAllocateContiguousMemory(SIZE_T size, PHYSICAL_ADDRESS highest)
{
  PHYSICAL_ADDRESS zero = {};
  return MmAllocateContiguousMemorySpecifyCache(size, zero, highest, zero,
                                                MmCached);
}

void NTAPI MmFreeContiguousMemory(PVOID va)
{
  if (!va)
    return;
  CONTIG_ALLOC *found = nullptr;
  KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_contig_lock);
  for (PLIST_ENTRY cur = g_contig_list.Flink; cur != &g_contig_list;
       cur = cur->Flink) {
    CONTIG_ALLOC *e = CONTAINING_RECORD(cur, CONTIG_ALLOC, Link);
    if (e->Va == va) {
      RemoveEntryList(&e->Link);
      found = e;
      break;
    }
  }
  KeReleaseSpinLock(&g_contig_lock, irql);
  if (!found) {
    ExFreePool(va);
    return;
  }
#ifdef __x86_64__
  ULONG64 *root = MiKernelRoot();
  ULONG_PTR va_cur = (ULONG_PTR)found->Va;
  SIZE_T rem = found->Pages;
  BOOLEAN any = FALSE;
  BOOLEAN has_global = FALSE;
  ULONG_PTR first_va = 0;
  ULONG_PTR last_va = 0;

  while (rem) {
    SIZE_T chunk = 512 - ((va_cur >> PAGE_SHIFT) & 0x1FF);
    if (chunk > rem)
      chunk = rem;
    ULONG64 *pte = MiWalk(root, va_cur, FALSE, 3);
    if (pte) {
      for (SIZE_T i = 0; i < chunk; i++) {
        ULONG64 e = pte[i];
        if (e & MM_PTE_VALID) {
          ULONG_PTR pva = va_cur + (i << PAGE_SHIFT);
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
    va_cur += chunk << PAGE_SHIFT;
    rem -= chunk;
  }
  if (any) {
    MiFlushTlbKernelRange(first_va, ((last_va - first_va) >> PAGE_SHIFT) + 1,
                          has_global);
  }
#else
  for (SIZE_T i = 0; i < found->Pages; i++)
    MiUnmapPage(MiKernelRoot(), (ULONG_PTR)found->Va + (i << PAGE_SHIFT), 0);
#endif
  MmFreeSystemVa(found->Va, found->Pages);
  if (found->LowMem)
    free_low_contiguous(found->Pa, found->Pages);
  else
    MmFreeContiguous(found->Pa, found->Pages);
  ExFreePool(found);
}

void NTAPI MmFreeContiguousMemorySpecifyCache(PVOID va, SIZE_T size,
                                             MEMORY_CACHING_TYPE cache)
{
  (void)size, (void)cache;
  MmFreeContiguousMemory(va);
}

static LARGE_INTEGER mm_get_physical_address_impl(PVOID va)
{
    LARGE_INTEGER r;
    ULONG_PTR v = (ULONG_PTR)va;
#ifdef __x86_64__
    /* Windows MmGetPhysicalAddress masks BaseAddress >> 9 with 0x7FFFFFFFF8, ignoring bits 63:48. */
    ULONG64 *table = (ULONG64 *)HalPhysmap(KiReadCr3() & MM_PTE_ADDR_MASK);
    for (int level = 0; level < 4; level++) {
        ULONG idx = (ULONG)((v >> (39 - 9 * level)) & 0x1FF);
        ULONG64 e = table[idx];
        if (!(e & MM_PTE_VALID)) {
            if (v >= MIME_KVA_KERNEL && v < MIME_KVA_SYSTEM + MIME_KVA_SYSTEM_SIZE && MiSystemImageFault(v)) {
                e = table[idx];
                if (e & MM_PTE_VALID) {
                    if (level == 3 || !MI_PTE_IS_TABLE(e, level)) {
                        ULONG shift = 39 - 9 * level;
                        ULONG64 mask = (1ull << shift) - 1;
                        r.QuadPart = (LONGLONG)(((e & MM_PTE_ADDR_MASK) & ~mask) | (v & mask));
                        return r;
                    }
                    table = (ULONG64 *)HalPhysmap(e & MM_PTE_ADDR_MASK);
                    continue;
                }
            }
            r.QuadPart = 0;
            return r;
        }
        if (level == 3 || !MI_PTE_IS_TABLE(e, level)) {
            ULONG shift = 39 - 9 * level;
            ULONG64 mask = (1ull << shift) - 1;
            r.QuadPart = (LONGLONG)(((e & MM_PTE_ADDR_MASK) & ~mask) | (v & mask));
            return r;
        }
        table = (ULONG64 *)HalPhysmap(e & MM_PTE_ADDR_MASK);
    }
    r.QuadPart = 0;
    return r;
#else
    if (v >= MIME_KVA_KERNEL && v < MIME_KVA_SYSTEM + MIME_KVA_SYSTEM_SIZE) {
        if (!(MiReadPte(MiKernelRoot(), v) & MM_PTE_VALID))
            MiSystemImageFault(v);
        r.QuadPart = (LONGLONG)((MiReadPte(MiKernelRoot(), v) & MM_PTE_ADDR_MASK) + (v & 0xFFF));
        return r;
    }
    r.QuadPart = (LONGLONG)HalPhysicalOf(va);
    return r;
#endif
}

ULONG64 MiGetPhysicalAddressRaw(PVOID va)
{
  return (ULONG64)mm_get_physical_address_impl(va).QuadPart;
}

LARGE_INTEGER NTAPI MmGetPhysicalAddress(PVOID va)
{
  LARGE_INTEGER r = mm_get_physical_address_impl(va);
  if (r.QuadPart && MiIsHiddenPhysical((ULONG64)r.QuadPart))
    r.QuadPart = 0;
  return r;
}

void MmInitialize(MimeBootInfo *boot)
{
    g_ram_base = boot->ram_base;
    g_ram_pages = boot->ram_size >> PAGE_SHIFT;
    g_phys_pages = (boot->phys_ram_size && boot->phys_ram_size <= boot->ram_size
                      ? boot->phys_ram_size
                      : boot->ram_size) >>
                   PAGE_SHIFT;
    for (int i = 0; i <= MM_MAX_ORDER; i++) {
        InitializeListHead(&g_free[i]);
        InitializeListHead(&g_spare[i]);
    }
    InitializeListHead(&g_contig_list);
    g_low_contig_base = 0;
    g_low_contig_pages = 0;
    memset(g_low_contig_bitmap, 0, sizeof(g_low_contig_bitmap));
    KeInitializeSpinLock(&g_low_contig_lock);
    if (boot->low_ram_base && boot->low_ram_size >= PAGE_SIZE) {
      ULONG64 base = boot->low_ram_base;
      ULONG64 end = boot->low_ram_base + boot->low_ram_size;
      if (base < LOW_CONTIG_BASE)
        base = LOW_CONTIG_BASE;
      if (end > base) {
        ULONG64 avail = (end - base) >> PAGE_SHIFT;
        if (avail > LOW_CONTIG_MAX_PAGES)
          avail = LOW_CONTIG_MAX_PAGES;
        g_low_contig_base = base;
        g_low_contig_pages = avail;
      }
    }

    /* the pfn database follows what the loader used. the host's ram starts zeroed, so it needs no clearing. */
    ULONG64 db_phys = boot->first_free_phys;
    ULONG64 db_bytes = ROUND_TO_PAGES(g_ram_pages * sizeof(MMPFN));
    g_pfn = (PMMPFN)HalPhysmap(db_phys);
    /* entries are written sparsely, one per free block, and huge pages would commit each one whole. */
    HalHypercall(MIME_HC_MEM_ADVISE, db_phys, db_bytes, MIME_MEM_SPARSE, 0, 0, 0, nullptr);
    if (boot->memory_block_shift > PAGE_SHIFT + 4 && boot->memory_block_shift - PAGE_SHIFT <= MM_MAX_ORDER)
        g_discard_min_order = boot->memory_block_shift - PAGE_SHIFT;
    g_block_order = boot->memory_block_shift > PAGE_SHIFT ? boot->memory_block_shift - PAGE_SHIFT : 0;
    if (g_block_order < HOST_PAGE_ORDER || g_block_order > MM_MAX_ORDER)
        g_block_order = HOST_PAGE_ORDER;
    ULONG64 blocks = (g_ram_pages + (1ull << g_block_order) - 1) >> g_block_order;
    ULONG64 map_bytes = ROUND_TO_PAGES((blocks + 31) / 32 * sizeof(ULONG));
    ULONG *backed = (ULONG *)HalPhysmap(db_phys + db_bytes);
    ULONG64 start = (db_phys + db_bytes + map_bytes - g_ram_base) >> PAGE_SHIFT;
    for (ULONG64 i = 0; i < start; i++) {
      g_pfn[i].Flags = MM_PFN_RESERVED;
      g_pfn[i].ShareCount = 1;
      g_pfn[i].Pad2 = 0;
      g_pfn[i].RefCount = 1;
      g_pfn[i].PfnEntry1 = MM_PFN_LOC_ACTIVE;
      g_pfn[i].PfnEntry3 = 0;
    }
    /* what the loader used, and a last block the RAM ends in the middle of, are the host's already. */
    ULONG64 used = (start + (1ull << g_block_order) - 1) >> g_block_order;
    for (ULONG64 b = 0; b < blocks; b++)
        if (b < used || (b == blocks - 1 && (g_ram_pages & ((1ull << g_block_order) - 1))))
            backed[b / 32] |= 1u << (b % 32);
        else
            g_unbacked++;
    g_backed = backed;
    /* the host never backed this memory, so it is all zeros. */
    for (ULONG64 i = start; i < g_ram_pages;) {
        ULONG order = MM_MAX_ORDER;
        while (order && ((i & ((1ull << order) - 1)) || i + (1ull << order) > g_ram_pages))
            order--;
        free_block(i, order, TRUE);
        g_free_pages += 1ull << order;
        i += 1ull << order;
    }
    ULONG64 phys_pages = g_phys_pages;
    ULONG64 phys_db_bytes = ROUND_TO_PAGES(phys_pages * sizeof(MMPFN));
    ULONG64 phys_blocks = (phys_pages + (1ull << g_block_order) - 1) >> g_block_order;
    ULONG64 phys_map_bytes = ROUND_TO_PAGES((phys_blocks + 31) / 32 * sizeof(ULONG));
    ULONG64 phys_start = (db_phys + phys_db_bytes + phys_map_bytes - g_ram_base) >> PAGE_SHIFT;
    g_db_extra_pages = start > phys_start ? (SIZE_T)(start - phys_start) : 0;
    g_total_pages = (SIZE_T)phys_pages;

    void MiInitializeKernelTables(MimeBootInfo * boot);
    MiInitializeKernelTables(boot);
#ifdef __x86_64__
    void MiMapPfnDatabase(ULONG64 db_phys, ULONG64 ram_base, ULONG64 db_bytes);
    MiMapPfnDatabase(db_phys, g_ram_base, db_bytes);
    MiMarkKernelTables();
    for (ULONG64 i = 0; i < start; i++) {
      ULONG64 pa = index_to_pa(i);
      if (MiIsHiddenPhysical(pa)) {
        g_pfn[i].PteAddress = 0;
        g_pfn[i].PteFrame = 0;
      }
      else if (!g_pfn[i].PteAddress) {
        MiResetPfnMapping(&g_pfn[i], pa);
      }
    }
#endif
}
