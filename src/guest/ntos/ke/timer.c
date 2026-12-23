/*
 * timers and the clock interrupt.
 *
 * each processor's virtual timer is one-shot. a busy processor programs
 * it for its next quantum tick; the timer processor, the last one that
 * queued the earliest timer, also programs the first expiring timer and
 * the periodic 15.625 ms tick that keeps KUSER_SHARED_DATA fresh. short
 * sleeps are precise without a fast tick, and idle processors sleep.
 */
#include "../ntos.h"

/* TimerControlFlags in the header of a KTIMER: set for a system time. */
#define KI_TIMER_ABSOLUTE 0x01u

#ifndef __x86_64__
static LIST_ENTRY g_timer_list; /* sorted by due interrupt time. */
#else
static ULONG64 g_earliest_timer_due = ~0ull;
#endif
static ULONG64 g_next_tick;
static ULONG64 g_boot_counter;
static ULONG g_timer_cpu;
static ULONG64 g_next_rng_reseed;
static ULONG g_last_input_serial;
ULONG64 KeBootFiletime;
/* the two keys windows draws from the counter at boot and encodes kernel pointers with, see KdEncodeDataBlock. */
ULONG64 KiWaitNever, KiWaitAlways;
/*
 * the cookie the load configuration of the kernel names. the loader of windows replaces the default every image is
 * built with, and the kernel keeps the complement beside it.
 */
ULONG_PTR __security_cookie = 0x2B992DDFA232, __security_cookie_complement = ~(ULONG_PTR)0x2B992DDFA232;

ULONG64 KiQueryInterruptTime(void)
{
    return HalCounterToHns(HalReadCounter() - g_boot_counter);
}

/*
 * the performance counter is the hal's counter since boot. a tsc runs in
 * gigahertz while windows programs expect tens of megahertz, and some
 * multiply it by a billion, so it is divided by a power of two below 30 MHz.
 * a counter that already is, like the 24 MHz of the architected timer, comes
 * through whole. user mode reads it itself, with the bias and shift in
 * KUSER_SHARED_DATA.
 */
static UCHAR qpc_shift(void)
{
#ifdef __x86_64__
  return 0;
#else
  ULONG64 f = HalBootInfo->timer_frequency;
  UCHAR shift = 0;
  while (shift < 63 && (f >> shift) > 30000000)
    shift++;
  return shift;
#endif
}

static MIME_HYPERVISOR_SHARED_PAGE *g_hypervisor_page;

static BOOLEAN hypervisor_qpc(void)
{
  return g_hypervisor_page != nullptr;
}

/* 10^7 * 2^64 / frequency by long division, for a frequency above 10 MHz. */
static ULONG64 hns_per_count(ULONG64 f)
{
    ULONG64 remainder = 10000000, quotient = 0;
    for (int bit = 63; bit >= 0; bit--) {
        /* remainder < f, so doubling it never overflows while f stays below 2^63. */
        remainder <<= 1;
        if (remainder >= f) {
            remainder -= f;
            quotient |= 1ull << bit;
        }
    }
    return quotient;
}

#ifdef __x86_64__
static BOOLEAN hypervisor_present(void)
{
  ULONG regs[4] = {};
  KiCpuid(1, 0, regs);
  return (regs[2] & (1u << 31)) != 0;
}
#endif

static void initialize_hypervisor_page(void)
{
#ifdef __x86_64__
  if (!hypervisor_present() || HalBootInfo->timer_frequency <= 10000000)
    return;
  ULONG64 pa = MmAllocatePage();
  if (!pa)
    return;
  MIME_HYPERVISOR_SHARED_PAGE *page = HalPhysmap(pa);
  ULONG leaves[4][4] = {};
  if (KiQueryHypervisorLeaves(leaves, 4) && (leaves[3][0] & 0x200u))
    KiWriteMsr(MIME_HV_MSR_REFERENCE_TSC, pa | 1ull);
  if (!page->QpcMultiplier) {
    page->QpcMultiplier = hns_per_count(HalBootInfo->timer_frequency);
    page->QpcBias = -MimeMulHigh(g_boot_counter, page->QpcMultiplier);
    page->TimeUpdateLock = 1;
  }
  MiSetHypervisorSharedPage(pa);
  g_hypervisor_page = page;
#endif
}

ULONG64 KiQpcFrequency(void)
{
    return hypervisor_qpc() ? 10000000 : HalBootInfo->timer_frequency >> qpc_shift();
}

static ULONG64 qpc_of(ULONG64 counter)
{
    if (hypervisor_qpc())
        return g_hypervisor_page->QpcBias + MimeMulHigh(counter, g_hypervisor_page->QpcMultiplier);
    return (counter - g_boot_counter) >> qpc_shift();
}

/*
 * a counter of 10 MHz or less advances by one 100 ns unit or more per count, which 64.64 fixed point cannot hold:
 * windows halves the increment until it fits and has the reader shift the count left by as much. at 10 MHz, the
 * frequency under microsoft's hypervisor, this is 2^63 with a shift of 1, as the reference machine shows.
 */
static UCHAR qpc_increment_shift(void)
{
    ULONG64 f = KiQpcFrequency();
    UCHAR shift = 0;
    while (f && (f << shift) <= 10000000)
        shift++;
    return shift;
}

/* 100 ns per count in 64.64 fixed point, 10^7 * 2^64 / frequency by long division, lowered by the shift above. */
static ULONG64 qpc_increment(void)
{
    static ULONG64 cached, cached_frequency;
    ULONG64 f = KiQpcFrequency();
    if (f != cached_frequency) {
        cached = f ? hns_per_count(f << qpc_increment_shift()) : 0;
        cached_frequency = f;
    }
    return cached;
}

ULONGLONG NTAPI KeQueryInterruptTime(void)
{
  if (!SharedUserData)
    return KiQueryInterruptTime();
  LONG high;
  ULONG low;
  do {
    high = __atomic_load_n(&SharedUserData->InterruptTime.High1Time,
                           __ATOMIC_ACQUIRE);
    low = __atomic_load_n(&SharedUserData->InterruptTime.LowPart,
                          __ATOMIC_ACQUIRE);
  } while (high != __atomic_load_n(&SharedUserData->InterruptTime.High2Time,
                                   __ATOMIC_ACQUIRE));
  return ((ULONGLONG)(ULONG)high << 32) | low;
}

void NTAPI KeQuerySystemTime(PLARGE_INTEGER time)
{
    time->QuadPart = (LONGLONG)(KeBootFiletime + KiQueryInterruptTime());
}

/* the system time of the last tick, the one GetSystemTimeAsFileTime reads: windows stamps processes and threads with it. */
ULONG64 KiQueryTickSystemTime(void)
{
    if (!SharedUserData)
        return KeBootFiletime + KiQueryInterruptTime();
    LONG high;
    ULONG low;
    do {
        high = __atomic_load_n(&SharedUserData->SystemTime.High1Time, __ATOMIC_ACQUIRE);
        low = __atomic_load_n(&SharedUserData->SystemTime.LowPart, __ATOMIC_ACQUIRE);
    } while (high != __atomic_load_n(&SharedUserData->SystemTime.High2Time, __ATOMIC_ACQUIRE));
    return (ULONG64)(ULONG)high << 32 | low;
}

void NTAPI KeQueryTickCount(PLARGE_INTEGER count)
{
    count->QuadPart = (LONGLONG)(KiQueryInterruptTime() / KI_CLOCK_TICK_HNS);
}

ULONG KeMaximumIncrement = KI_CLOCK_TICK_HNS;
ULONG NtGlobalFlag;

ULONG NTAPI KeQueryTimeIncrement(void)
{
  return __atomic_load_n(&KeMaximumIncrement, __ATOMIC_RELAXED);
}

LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER frequency)
{
    LARGE_INTEGER r;
    if (frequency)
        frequency->QuadPart = (LONGLONG)KiQpcFrequency();
    r.QuadPart = (LONGLONG)qpc_of(HalReadCounter());
    return r;
}

#ifdef __x86_64__
void KiInitializeProcessorTimerTable(PKPRCB prcb)
{
  if (!prcb)
    return;
  for (ULONG i = 0; i < 64u; i++)
    prcb->TimerTable.TimerExpiry[i] = ~0ull;
  for (ULONG tbl = 0; tbl < 2u; tbl++) {
    for (ULONG h = 0; h < 256u; h++) {
      PKTIMER_TABLE_ENTRY te = &prcb->TimerTable.TimerEntries[tbl][h];
      te->Lock = 0;
      InitializeListHead(&te->Entry);
      te->Time.QuadPart = ~0ull;
    }
  }
  for (ULONG q = 0; q < 4u; q++)
    prcb->ActiveTimerBuckets[q] = 0;
}

PKDPC KiEncodeTimerDpc(PKTIMER timer, PKDPC dpc)
{
  if (!dpc)
    return nullptr;
  ULONG64 enc = KiWaitNever ^
                __builtin_rotateright64(
                  (ULONG64)(ULONG_PTR)timer ^
                    __builtin_bswap64((ULONG64)(ULONG_PTR)dpc ^ KiWaitAlways),
                  KiWaitNever & 63u);
  return (PKDPC)(ULONG_PTR)enc;
}

PKDPC KiDecodeTimerDpc(PKTIMER timer, PKDPC encoded)
{
  if (!encoded)
    return nullptr;
  ULONG64 dec = KiWaitAlways ^
                __builtin_bswap64(
                  (ULONG64)(ULONG_PTR)timer ^
                    __builtin_rotateleft64(
                      (ULONG64)(ULONG_PTR)encoded ^ KiWaitNever,
                      KiWaitNever & 63u));
  return (PKDPC)(ULONG_PTR)dec;
}

static void update_timer_expiry_slot(PKPRCB prcb, ULONG hand)
{
  ULONG base = hand & ~3u;
  ULONG64 best = ~0ull;
  for (ULONG i = 0; i < 4u; i++) {
    ULONG64 t0 = prcb->TimerTable.TimerEntries[0][base + i].Time.QuadPart;
    ULONG64 t1 = prcb->TimerTable.TimerEntries[1][base + i].Time.QuadPart;
    if (t0 < best)
      best = t0;
    if (t1 < best)
      best = t1;
  }
  prcb->TimerTable.TimerExpiry[hand >> 2] = best;
}

static ULONG64 earliest_timer_due(void)
{
  ULONG64 best = ~0ull;
  ULONG cpus = KeNumberProcessors ? KeNumberProcessors : 1u;
  for (ULONG i = 0; i < cpus; i++) {
    PKPRCB p = KiProcessorBlock[i];
    if (!p)
      continue;
    for (ULONG q = 0; q < 4u; q++) {
      ULONG64 mask = p->ActiveTimerBuckets[q];
      while (mask) {
        ULONG bit = (ULONG)__builtin_ctzll(mask);
        mask &= mask - 1ull;
        ULONG hand = (q << 6) | bit;
        ULONG64 due = p->TimerTable.TimerEntries[0][hand].Time.QuadPart;
        if (due < best)
          best = due;
      }
    }
  }
  return best;
}
#else
void KiInitializeProcessorTimerTable(PKPRCB prcb)
{
  (void)prcb;
}

PKDPC KiEncodeTimerDpc(PKTIMER timer, PKDPC dpc)
{
  (void)timer;
  return dpc;
}

PKDPC KiDecodeTimerDpc(PKTIMER timer, PKDPC encoded)
{
  (void)timer;
  return encoded;
}
#endif

/* dispatcher lock held. */
void KiProgramNextTimer(void)
{
    PKPRCB prcb = KeGetCurrentPrcb();
    ULONG64 deadline = ~0ull;
    if (prcb->CurrentThread != prcb->IdleThread)
        deadline = prcb->TickTime + KI_CLOCK_TICK_HNS;
    if (prcb->Number == g_timer_cpu) {
        if (g_next_tick < deadline)
            deadline = g_next_tick;
#ifdef __x86_64__
        if (g_earliest_timer_due < deadline)
            deadline = g_earliest_timer_due;
#else
        if (!IsListEmpty(&g_timer_list)) {
            PKTIMER first = CONTAINING_RECORD(g_timer_list.Flink, KTIMER, TimerListEntry);
            if ((ULONG64)first->DueTime.QuadPart < deadline)
                deadline = first->DueTime.QuadPart;
        }
#endif
    }
#ifdef __x86_64__
    /*
     * the timer is one-shot and writing it exits to the host, which a thread that waits and wakes within a few
     * microseconds would pay twice each time. so a timer already armed for the same or an earlier time is left to
     * fire: its interrupt finds nothing due, or this deadline not yet come, and arms the next. there is no disarming
     * either, the interrupt does that.
     */
    if (deadline == ~0ull)
        return;
    ULONG64 target = g_boot_counter + HalHnsToCounter(deadline);
    if (prcb->TimerArmed && prcb->TimerArmed <= target)
        return;
    prcb->TimerArmed = target;
    /* the write waits until the dispatcher lock is let go, see KiDispatcherUnlockWork. */
    if (KiDispatcherLockHeld())
        prcb->UnlockWork |= KI_UNLOCK_TIMER;
    else
        HalArmTimer(target);
#else
    if (deadline == ~0ull) {
        HalDisarmTimer();
        return;
    }
    /*
     * macOS wakes an idle processor about an eighth of its wait late, so a
     * long wait aims at 7/8 and the early interrupt arms the rest.
     */
    ULONG64 now = KiQueryInterruptTime();
    if (deadline > now + 2000)
        deadline = now + (deadline - now) / 8 * 7;
    HalArmTimer(g_boot_counter + HalHnsToCounter(deadline));
#endif
}

/* ex/hrtimer.c: the callback, the period and the deletion of the timers of KeInitializeTimer2 and ExAllocateTimer. */
void KiTimer2Expired(PKTIMER timer, ULONG64 now);

/* dispatcher lock held. */
void KiRemoveTimer(PKTIMER timer)
{
  if (!timer->TimerListEntry.Flink)
    return;
#ifdef __x86_64__
  ULONG cpu = timer->Processor & 0xFFFFu;
  ULONG tbl = (timer->Processor >> 16) & 1u;
  UCHAR hand = timer->Header.Size;
  RemoveEntryList(&timer->TimerListEntry);
  timer->TimerListEntry.Flink = nullptr;
  timer->Header.Reserved1 &= (UCHAR)~0x40u;
  if (cpu < MAXIMUM_PROCESSORS && KiProcessorBlock[cpu]) {
    PKPRCB prcb = KiProcessorBlock[cpu];
    PKTIMER_TABLE_ENTRY te = &prcb->TimerTable.TimerEntries[tbl][hand];
    if (IsListEmpty(&te->Entry)) {
      te->Time.QuadPart = ~0ull;
      if (tbl == 0)
        prcb->ActiveTimerBuckets[hand >> 6] &= ~(1ull << (hand & 63u));
    }
    else {
      PKTIMER head =
        CONTAINING_RECORD(te->Entry.Flink, KTIMER, TimerListEntry);
      te->Time.QuadPart = head->DueTime.QuadPart;
    }
    update_timer_expiry_slot(prcb, hand);
  }
#else
  RemoveEntryList(&timer->TimerListEntry);
  timer->TimerListEntry.Flink = nullptr;
#endif
}

/* dispatcher lock held. */
void KiInsertTimer(PKTIMER timer, ULONG64 due)
{
    if (timer->TimerListEntry.Flink)
        KiRemoveTimer(timer);
    timer->DueTime.QuadPart = due;
#ifdef __x86_64__
    ULONG cpu = KeGetCurrentPrcb()->Number;
    PKDPC dpc = KiDecodeTimerDpc(timer, timer->Dpc);
    if (dpc && dpc->Number >= 0x800u &&
        dpc->Number - 0x800u < KeNumberProcessors &&
        KiProcessorBlock[dpc->Number - 0x800u]) {
      cpu = dpc->Number - 0x800u;
    }
    PKPRCB prcb = KiProcessorBlock[cpu];
    if (!prcb)
      prcb = KeGetCurrentPrcb();
    UCHAR hand = (UCHAR)((due >> 18) & 0xFFu);
    timer->Header.Size = hand;
    timer->Header.Reserved1 |= 0x40u;
    timer->Processor = prcb->Number;
    PKTIMER_TABLE_ENTRY te = &prcb->TimerTable.TimerEntries[0][hand];
    PLIST_ENTRY e = te->Entry.Flink;
    while (e != &te->Entry) {
      PKTIMER t = CONTAINING_RECORD(e, KTIMER, TimerListEntry);
      if (t->DueTime.QuadPart > due)
        break;
      e = e->Flink;
    }
    timer->TimerListEntry.Flink = e;
    timer->TimerListEntry.Blink = e->Blink;
    e->Blink->Flink = &timer->TimerListEntry;
    e->Blink = &timer->TimerListEntry;
    PKTIMER head = CONTAINING_RECORD(te->Entry.Flink, KTIMER, TimerListEntry);
    te->Time.QuadPart = head->DueTime.QuadPart;
    prcb->ActiveTimerBuckets[hand >> 6] |= 1ull << (hand & 63u);
    update_timer_expiry_slot(prcb, hand);
    if (due < g_earliest_timer_due) {
      g_earliest_timer_due = due;
      ULONG64 target = g_boot_counter + HalHnsToCounter(due);
      PKPRCB owner = g_timer_cpu < KeNumberProcessors
                       ? KiProcessorBlock[g_timer_cpu]
                       : nullptr;
      if (!owner || !owner->TimerArmed || owner->TimerArmed > target) {
        g_timer_cpu = KeGetCurrentPrcb()->Number;
        KiProgramNextTimer();
      }
    }
#else
    PLIST_ENTRY e = g_timer_list.Flink;
    while (e != &g_timer_list) {
        PKTIMER t = CONTAINING_RECORD(e, KTIMER, TimerListEntry);
        if (t->DueTime.QuadPart > due)
            break;
        e = e->Flink;
    }
    timer->TimerListEntry.Flink = e;
    timer->TimerListEntry.Blink = e->Blink;
    e->Blink->Flink = &timer->TimerListEntry;
    e->Blink = &timer->TimerListEntry;
    if (g_timer_list.Flink == &timer->TimerListEntry) {
        /* this processor takes the earliest timer; the previous owner wakes once more and lets go. */
        g_timer_cpu = KeGetCurrentPrcb()->Number;
        KiProgramNextTimer();
    }
#endif
}

/* moves the absolute timers of a list out of the table, to be put back. */
static void take_absolute_timers(PLIST_ENTRY from, PLIST_ENTRY to)
{
  PLIST_ENTRY e = from->Flink;
  while (e != from) {
    PKTIMER t = CONTAINING_RECORD(e, KTIMER, TimerListEntry);
    e = e->Flink;
    if (t->Header.Type != TimerNotificationObject &&
        t->Header.Type != TimerSynchronizationObject)
      continue;
    if (!(t->Header.Signalling & KI_TIMER_ABSOLUTE))
      continue;
    KiRemoveTimer(t);
    InsertTailList(to, &t->TimerListEntry);
  }
}

/*
 * timers are kept in interrupt time. a change of the system time moves the ones
 * set for a system time by as much, and leaves the relative ones.
 */
void KiAdjustAbsoluteTimers(LONGLONG delta_hns)
{
  if (!delta_hns)
    return;

  LIST_ENTRY moved;
  InitializeListHead(&moved);
  ULONG64 s = KiAcquireDispatcherLock();
#ifdef __x86_64__
  for (ULONG i = 0; i < KeNumberProcessors; i++) {
    PKPRCB prcb = KiProcessorBlock[i];
    if (!prcb)
      continue;
    for (ULONG hand = 0; hand < 256; hand++)
      take_absolute_timers(&prcb->TimerTable.TimerEntries[0][hand].Entry,
                           &moved);
  }
#else
  take_absolute_timers(&g_timer_list, &moved);
#endif

  while (!IsListEmpty(&moved)) {
    PKTIMER t = CONTAINING_RECORD(RemoveHeadList(&moved), KTIMER,
                                  TimerListEntry);
    t->TimerListEntry.Flink = nullptr;
    ULONG64 old_due = t->DueTime.QuadPart;
    ULONG64 due = old_due - (ULONG64)delta_hns;
    if (delta_hns > 0 && due > old_due)
      due = 0;
    else if (delta_hns < 0 && due < old_due)
      due = ~0ull;
    KiInsertTimer(t, due);
  }
  KiReleaseDispatcherLock(s);
}

void NTAPI KeInitializeTimerEx(PKTIMER timer, TIMER_TYPE type)
{
    memset(timer, 0, sizeof(*timer));
    timer->Header.Type = type == NotificationTimer ? TimerNotificationObject : TimerSynchronizationObject;
    timer->Header.Size = sizeof(KTIMER) / 8;
    InitializeListHead(&timer->Header.WaitListHead);
}

void NTAPI KeInitializeTimer(PKTIMER timer)
{
    KeInitializeTimerEx(timer, NotificationTimer);
}

BOOLEAN NTAPI KeSetTimerEx(PKTIMER timer, LARGE_INTEGER due, LONG period, PKDPC dpc)
{
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN was_set = timer->TimerListEntry.Flink != nullptr;
    ULONG64 abs_due;
    if (due.QuadPart < 0) {
        abs_due = KiQueryInterruptTime() + (ULONG64)(-due.QuadPart);
        timer->Header.Signalling &= (UCHAR)~KI_TIMER_ABSOLUTE;
    }
    else {
        abs_due = (ULONG64)due.QuadPart > KeBootFiletime ? (ULONG64)due.QuadPart - KeBootFiletime : 0;
        timer->Header.Signalling |= KI_TIMER_ABSOLUTE;
    }
    timer->Header.SignalState = 0;
    timer->Dpc = KiEncodeTimerDpc(timer, dpc);
    timer->Period = period;
    KiInsertTimer(timer, abs_due);
    KiReleaseDispatcherLock(s);
    return was_set;
}

BOOLEAN NTAPI KeSetTimer(PKTIMER timer, LARGE_INTEGER due, PKDPC dpc)
{
    return KeSetTimerEx(timer, due, 0, dpc);
}

BOOLEAN NTAPI KeCancelTimer(PKTIMER timer)
{
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN was_set = timer->TimerListEntry.Flink != nullptr;
    if (was_set)
        KiRemoveTimer(timer);
    KiReleaseDispatcherLock(s);
    return was_set;
}

BOOLEAN NTAPI KeReadStateTimer(PKTIMER timer)
{
    return timer->Header.SignalState != 0;
}

/*
 * the times at this tick, and what user mode needs to add the time since:
 * the performance counter then and 100 ns per count in 64.64 fixed point,
 * under TimeUpdateLock, which is odd while it changes.
 */
static void update_shared_time(ULONG64 counter)
{
    if (!SharedUserData)
        return;
    ULONG64 now = HalCounterToHns(counter - g_boot_counter);
    ULONG64 system = KeBootFiletime + now;
    ULONG64 ticks = now / KI_CLOCK_TICK_HNS;
    ULONG64 frequency = KiQpcFrequency();
    ULONG64 increment = qpc_increment();
    __atomic_add_fetch(&SharedUserData->TimeUpdateLock, 1, __ATOMIC_RELEASE);
    SharedUserData->QpcBias = hypervisor_qpc() ? 0 : -g_boot_counter;
    SharedUserData->QpcShift = hypervisor_qpc() ? 0 : qpc_shift();
    UCHAR bypass = MIME_QPC_BYPASS_ENABLED;
    if (hypervisor_qpc())
      bypass |= MIME_QPC_BYPASS_USE_HV_PAGE;
#ifdef __x86_64__
    if (SharedUserData->ProcessorFeatures[32])
      bypass |= MIME_QPC_BYPASS_USE_RDTSCP;
#endif
    SharedUserData->QpcBypassEnabled = bypass;
    if (now >= g_next_rng_reseed) {
      g_next_rng_reseed = now + 600000000ull;
      __atomic_add_fetch(&SharedUserData->RNGSeedVersion, 1, __ATOMIC_RELEASE);
    }
    if (HalSharedPage) {
      ULONG serial = __atomic_load_n(&HalSharedPage->input_serial,
                                     __ATOMIC_ACQUIRE);
      if (serial != g_last_input_serial) {
        g_last_input_serial = serial;
        ULONG ms = (ULONG)(now / 10000);
        SharedUserData->LastSystemRITEventTickCount = ms ? ms : 1u;
      }
    }
    if (SharedUserData->TimeZoneBiasEffectiveEnd.QuadPart == 0 &&
        (__atomic_load_n(&SharedUserData->TimeZoneBiasStamp,
                         __ATOMIC_ACQUIRE) & 1) == 0) {
      __atomic_add_fetch(&SharedUserData->TimeZoneBiasStamp, 1,
                         __ATOMIC_SEQ_CST);
      if (SharedUserData->TimeZoneBiasEffectiveStart.QuadPart == 0)
        SharedUserData->TimeZoneBiasEffectiveStart.QuadPart =
            (LONGLONG)KeBootFiletime;
      SharedUserData->TimeZoneBiasEffectiveEnd.QuadPart = 0x7FFFFFFFFFFFFFFFll;
      __atomic_add_fetch(&SharedUserData->TimeZoneBiasStamp, 1,
                         __ATOMIC_SEQ_CST);
    }
    SharedUserData->QpcFrequency = (LONGLONG)frequency;
    SharedUserData->BaselineSystemTimeQpc = SharedUserData->BaselineInterruptTimeQpc = qpc_of(counter);
    SharedUserData->QpcSystemTimeIncrement = SharedUserData->QpcInterruptTimeIncrement = increment;
    SharedUserData->QpcSystemTimeIncrementShift = SharedUserData->QpcInterruptTimeIncrementShift = qpc_increment_shift();
    __atomic_store_n(&SharedUserData->InterruptTime.High2Time,
                     (LONG)(now >> 32), __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->InterruptTime.LowPart, (ULONG)now,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->InterruptTime.High1Time,
                     (LONG)(now >> 32), __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->SystemTime.High2Time,
                     (LONG)(system >> 32), __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->SystemTime.LowPart, (ULONG)system,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->SystemTime.High1Time,
                     (LONG)(system >> 32), __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->TickCount.High2Time,
                     (LONG)(ticks >> 32), __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->TickCount.LowPart, (ULONG)ticks,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->TickCount.High1Time,
                     (LONG)(ticks >> 32), __ATOMIC_RELEASE);
    __atomic_add_fetch(&SharedUserData->TimeUpdateLock, 1, __ATOMIC_RELEASE);
}

/*
 * an idle processor asked to dispatch does so within microseconds, unless
 * the kernel lock is held long, as while a process is created. one still
 * waiting after eight ticks gets its ipi again.
 */
static void check_stalled_dispatch(ULONG64 now)
{
    for (ULONG i = 0; i < KeNumberProcessors; i++) {
        PKPRCB p = KiProcessorBlock[i];
        BOOLEAN pending = p->DispatchPending && p->CurrentThread == p->IdleThread && KiReadySummary;
        if (!pending) {
            p->PendingSince = 0;
        } else if (!p->PendingSince) {
            p->PendingSince = now;
        } else if (now - p->PendingSince > 8 * KI_CLOCK_TICK_HNS && p != KeGetCurrentPrcb()) {
            p->PendingSince = now;
            KiSendIpi(i);
        }
    }
}

/*
 * time spent in an interrupt handler or in dpcs is the processor's kernel
 * time and its interrupt or dpc time, as windows reports them, and not the
 * interrupted thread's: its next clock tick skips it.
 */
void KiChargeServiceTime(PKPRCB prcb, ULONG64 start_counter, BOOLEAN dpc)
{
  ULONG64 elapsed = HalCounterToHns(HalReadCounter() - start_counter);
  if (dpc)
    prcb->DpcTime += elapsed;
  else
    prcb->InterruptTime += elapsed;
  prcb->KernelTime += elapsed;
#ifdef __x86_64__
  if (dpc)
    prcb->WinDpcTime = (ULONG)(prcb->DpcTime / KI_CLOCK_TICK_HNS);
  else
    prcb->WinInterruptTime = (ULONG)(prcb->InterruptTime / KI_CLOCK_TICK_HNS);
  prcb->WinKernelTime = (ULONG)(prcb->KernelTime / KI_CLOCK_TICK_HNS);
#endif
  if (prcb->CurrentThread != prcb->IdleThread)
    prcb->TickTime += elapsed;
}

/* interrupts masked. */
void KiClockInterrupt(PKTRAP_FRAME frame)
{
    ULONG64 s = KiAcquireDispatcherLock();
    KeGetCurrentPrcb()->TimerArmed = 0;
    ULONG64 counter = HalReadCounter();
    ULONG64 now = HalCounterToHns(counter - g_boot_counter);
    PKPRCB prcb = KeGetCurrentPrcb();

    if (now >= g_next_tick) {
        while (g_next_tick <= now)
            g_next_tick += KI_CLOCK_TICK_HNS;
        update_shared_time(counter);
        check_stalled_dispatch(now);
    }

    PKTHREAD cur = prcb->CurrentThread;
    if (cur != prcb->IdleThread &&
        now + 5000 >= prcb->TickTime + KI_CLOCK_TICK_HNS) {
        ULONG64 elapsed = now - prcb->TickTime;
        prcb->TickTime = now;
        if (frame && KI_TRAP_FROM_USER(frame)) {
          cur->UserTime += elapsed;
          prcb->UserTime += elapsed;
#ifdef __x86_64__
          prcb->WinUserTime = (ULONG)(prcb->UserTime / KI_CLOCK_TICK_HNS);
#endif
        }
        else {
          cur->KernelTime += elapsed;
          prcb->KernelTime += elapsed;
#ifdef __x86_64__
          prcb->WinKernelTime = (ULONG)(prcb->KernelTime / KI_CLOCK_TICK_HNS);
#endif
        }
        cur->Quantum -= (LONG)elapsed;
        if (KiFasterProcessorIdle(prcb))
            prcb->DispatchPending = TRUE;
        if (cur->Quantum <= 0) {
            cur->Quantum = 0;
            /* A pinned waiter may need us to move to an idle CPU. */
            if (KiReadySummary)
                prcb->DispatchPending = TRUE;
        }
    }

#ifdef __x86_64__
    if (now >= g_earliest_timer_due) {
      ULONG cpus = KeNumberProcessors ? KeNumberProcessors : 1u;
      for (ULONG i = 0; i < cpus; i++) {
        PKPRCB p = KiProcessorBlock[i];
        if (!p)
          continue;
        for (ULONG q = 0; q < 4u; q++) {
          ULONG64 mask = p->ActiveTimerBuckets[q];
          while (mask) {
            ULONG bit = (ULONG)__builtin_ctzll(mask);
            mask &= mask - 1ull;
            ULONG hand = (q << 6) | bit;
            PKTIMER_TABLE_ENTRY te = &p->TimerTable.TimerEntries[0][hand];
            while (!IsListEmpty(&te->Entry)) {
              PKTIMER t =
                CONTAINING_RECORD(te->Entry.Flink, KTIMER, TimerListEntry);
              if ((ULONG64)t->DueTime.QuadPart > now)
                break;
              KiRemoveTimer(t);
              t->Header.SignalState = 1;
              KiSignalWaiters(&t->Header, 0);
              if (t->Header.Type == KI_TIMER2_NOTIFICATION_OBJECT ||
                  t->Header.Type == KI_TIMER2_SYNCHRONIZATION_OBJECT) {
                KiTimer2Expired(t, now);
                continue;
              }
              PKDPC dpc = KiDecodeTimerDpc(t, t->Dpc);
              if (dpc)
                KeInsertQueueDpc(dpc, (PVOID)(ULONG_PTR)now, nullptr);
              if (t->Period > 0) {
                t->Header.Signalling &= (UCHAR)~KI_TIMER_ABSOLUTE;
                KiInsertTimer(t, now + (ULONG64)t->Period * 10000);
              }
            }
          }
        }
      }
      g_earliest_timer_due = earliest_timer_due();
    }
#else
    while (!IsListEmpty(&g_timer_list)) {
        PKTIMER t = CONTAINING_RECORD(g_timer_list.Flink, KTIMER, TimerListEntry);
        if ((ULONG64)t->DueTime.QuadPart > now)
            break;
        RemoveEntryList(&t->TimerListEntry);
        t->TimerListEntry.Flink = nullptr;
        t->Header.SignalState = 1;
        KiSignalWaiters(&t->Header, 0);
        if (t->Header.Type == KI_TIMER2_NOTIFICATION_OBJECT || t->Header.Type == KI_TIMER2_SYNCHRONIZATION_OBJECT) {
            KiTimer2Expired(t, now);
            continue;
        }
        if (t->Dpc)
            KeInsertQueueDpc(t->Dpc, (PVOID)(ULONG_PTR)now, nullptr);
        if (t->Period > 0) {
            t->Header.Signalling &= (UCHAR)~KI_TIMER_ABSOLUTE;
            KiInsertTimer(t, now + (ULONG64)t->Period * 10000);
        }
    }
#endif

    KiProgramNextTimer();
    KiReleaseDispatcherLock(s);
}

void KiInitializeTimers(void)
{
#ifdef __x86_64__
    g_earliest_timer_due = ~0ull;
    KiInitializeProcessorTimerTable(KiProcessorBlock[0]);
#else
    InitializeListHead(&g_timer_list);
#endif
    ULONG64 c = HalReadCounter() ^ HalBootInfo->boot_entropy[0];
    KiWaitNever = __builtin_rotateright64(c ^ __builtin_rotateleft64(c, 43), c & 0xF);
    c = HalReadCounter() ^ HalBootInfo->boot_entropy[1];
    KiWaitAlways = __builtin_rotateleft64(__builtin_rotateright64(c, 47) ^ c, c & 0xF);
    if (__security_cookie == 0 || __security_cookie == 0x2B992DDFA232) {
      c = (HalReadCounter() ^ KiWaitNever ^ (ULONG_PTR)&__security_cookie) &
          0xFFFFFFFFFFFF;
      __security_cookie = c && c != 0x2B992DDFA232 ? c : 0x2B992DDFA233;
    }
    __security_cookie_complement = ~__security_cookie;
    g_boot_counter = HalBootInfo->boot_counter;
    KeBootFiletime = HalBootInfo->boot_filetime;
    if (SharedUserData) {
      SharedUserData->RNGSeedVersion = 1;
      g_next_rng_reseed = 600000000ull;
      SharedUserData->LastSystemRITEventTickCount = 1;
      if (SharedUserData->TimeZoneBiasStamp == 0) {
        SharedUserData->TimeZoneBiasEffectiveStart.QuadPart =
            (LONGLONG)KeBootFiletime;
        SharedUserData->TimeZoneBiasEffectiveEnd.QuadPart =
            0x7FFFFFFFFFFFFFFFll;
        __atomic_store_n(&SharedUserData->TimeZoneBiasStamp, 2,
                         __ATOMIC_RELEASE);
      }
    }
    initialize_hypervisor_page();
    ULONG64 counter = HalReadCounter();
    ULONG64 now_hns = HalCounterToHns(counter - g_boot_counter);
    g_next_tick = (now_hns / KI_CLOCK_TICK_HNS + 1) * KI_CLOCK_TICK_HNS;
    update_shared_time(counter);
    ULONG64 s = KiAcquireDispatcherLock();
    KiProgramNextTimer();
    KiReleaseDispatcherLock(s);
}
