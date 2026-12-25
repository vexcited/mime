/*
 * watches the memory of the host and asks the guest to give pages back when it runs short. the guest already hands
 * free pages to the host as it frees them with MIME_HC_MEM_REPORT. this is for the memory it keeps because it is cheap to
 * keep: file windows the host maps into the process, pages in the processors' caches, the cache of the file system.
 *
 * the host is short when MemAvailable falls below a share of its memory or the kernel's own stall figures for memory
 * the pressure stall information say tasks wait for it. leaving a level takes a margin, so a host that sits on the line
 * does not make the guest trim twice a second.
 *
 * the guest sees all of the host's memory, but a page it has not written yet costs the host nothing, so before it starts
 * on a host memory block it asks for it with MIME_HC_MEM_GRANT. a grant never takes MemAvailable below a floor left for
 * the desktop: past it the guest's allocations and commits fail as they would on a Windows machine out of memory, and
 * the host never has to kill for the guest. half of the free swap counts as well, the way windows counts its page file:
 * the guest's memory is plain process memory the kernel may swap out, and the half leaves room for a zram swap's own
 * pages and for the desktop's.
 */
#include "../vmm/vmm.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <malloc.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define POLL_MS 1000
#define REPEAT_MS 4000 /* a guest that may hold more again is asked again this often. */
#define CRITICAL_REPEAT_MS 10000
#define LONGEST_REPEAT_MS 60000
#define GROWN_MB 128
#define HOLES_MB 256

typedef struct HostMemory {
    uint64_t total_mb, available_mb;
    double some, full; /* avg10 of the memory pressure, percent. */
} HostMemory;

static bool read_host(HostMemory *m)
{
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f)
        return false;
    char line[128];
    unsigned long long total = 0, avail = 0;
    while (fgets(line, sizeof(line), f)) {
        sscanf(line, "MemTotal: %llu kB", &total);
        sscanf(line, "MemAvailable: %llu kB", &avail);
    }
    fclose(f);
    if (!total)
        return false;
    m->total_mb = total / 1024;
    m->available_mb = avail / 1024;
    m->some = m->full = 0;
    f = fopen("/proc/pressure/memory", "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            double v;
            if (sscanf(line, "some avg10=%lf", &v) == 1)
                m->some = v;
            else if (sscanf(line, "full avg10=%lf", &v) == 1)
                m->full = v;
        }
        fclose(f);
    }
    return true;
}

static pthread_mutex_t g_grant_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_meminfo = -1;
static uint64_t g_floor;

uint64_t mime_memory_floor(uint64_t total) { return MIME_MAX(640ull << 20, total / 100 * 6); }

/*
 * MemAvailable in bytes, and SwapFree/SwapTotal when asked for. the kernel works them out on each read, so they count
 * what the GPU driver and every other program took.
 */
static uint64_t available_bytes(uint64_t *swap_free, uint64_t *swap_total)
{
    if (g_meminfo < 0)
        g_meminfo = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);
    char text[2048];
    ssize_t n = g_meminfo >= 0 ? pread(g_meminfo, text, sizeof(text) - 1, 0) : -1;
    if (n <= 0)
        return 0;
    text[n] = 0;
    unsigned long long total = 0, avail = 0;
    const char *t = strstr(text, "MemTotal:");
    const char *a = strstr(text, "MemAvailable:");
    if (t)
        sscanf(t, "MemTotal: %llu kB", &total);
    if (!a || sscanf(a, "MemAvailable: %llu kB", &avail) != 1)
        return 0;
    if (!g_floor)
        g_floor = mime_memory_floor((uint64_t)total * 1024);
    if (swap_free) {
        unsigned long long free = 0;
        const char *f = strstr(text, "SwapFree:");
        if (f)
            sscanf(f, "SwapFree: %llu kB", &free);
        *swap_free = (uint64_t)free * 1024;
    }
    if (swap_total) {
        unsigned long long st = 0;
        const char *s = strstr(text, "SwapTotal:");
        if (s)
            sscanf(s, "SwapTotal: %llu kB", &st);
        *swap_total = (uint64_t)st * 1024;
    }
    return (uint64_t)avail * 1024;
}

#define CGROUP_LEVELS 16
#define CGROUP_MARGIN (256ull << 20)

typedef struct CgroupLimit {
  int max, high, current, stat;
  int swap_max, swap_high, swap_current;
} CgroupLimit;

static CgroupLimit g_limits[CGROUP_LEVELS];
static int g_limit_count = -1;

static uint64_t read_number(int fd)
{
    char text[32];
    ssize_t n = fd >= 0 ? pread(fd, text, sizeof(text) - 1, 0) : -1;
    if (n <= 0 || text[0] == 'm')
        return UINT64_MAX;
    text[n] = 0;
    return strtoull(text, nullptr, 10);
}

static uint64_t read_bound(int max_fd, int high_fd)
{
  uint64_t max = read_number(max_fd);
  uint64_t high = read_number(high_fd);
  return MIME_MIN(max, high);
}

static uint64_t read_cache(int fd, uint64_t *anon)
{
  char text[512] = "\n";
  ssize_t n = pread(fd, text + 1, sizeof(text) - 2, 0);
  if (n <= 0) {
    return 0;
  }
  text[n + 1] = 0;
  const char *a = strstr(text, "\nanon ");
  const char *f = strstr(text, "\nfile ");
  *anon = a ? strtoull(a + 6, nullptr, 10) : 0;
  return f ? strtoull(f + 6, nullptr, 10) : 0;
}

static void add_limit(int dir)
{
  const int flags = O_RDONLY | O_CLOEXEC;
  CgroupLimit l = {
    .max = openat(dir, "memory.max", flags),
    .high = openat(dir, "memory.high", flags),
    .swap_max = openat(dir, "memory.swap.max", flags),
    .swap_high = openat(dir, "memory.swap.high", flags),
  };
  if (read_bound(l.max, l.high) == UINT64_MAX &&
      read_bound(l.swap_max, l.swap_high) == UINT64_MAX) {
    int files[] = {l.max, l.high, l.swap_max, l.swap_high};
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) {
      if (files[i] >= 0) {
        close(files[i]);
      }
    }
    return;
  }
  l.current = openat(dir, "memory.current", flags);
  l.stat = openat(dir, "memory.stat", flags);
  l.swap_current = openat(dir, "memory.swap.current", flags);
  g_limits[g_limit_count++] = l;
}

static void open_limits(void)
{
  g_limit_count = 0;
  char line[512] = {}, path[640];
  FILE *f = fopen("/proc/self/cgroup", "r");
  if (!f) {
    return;
  }
  while (fgets(line, sizeof(line), f) && strncmp(line, "0::", 3))
    ;
  fclose(f);
  if (strncmp(line, "0::", 3)) {
    return;
  }
  char *group = line + 3;
  group[strcspn(group, "\n")] = 0;
  while (*group && g_limit_count < CGROUP_LEVELS) {
    snprintf(path, sizeof(path), "/sys/fs/cgroup%s", group);
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir >= 0) {
      add_limit(dir);
      close(dir);
    }
    char *slash = strrchr(group, '/');
    if (!slash) {
      break;
    }
    *slash = 0;
  }
}

static uint64_t usable_swap(uint64_t free)
{
  for (int i = 0; i < g_limit_count && free; i++) {
    const CgroupLimit *group = &g_limits[i];
    uint64_t limit = read_bound(group->swap_max, group->swap_high);
    if (limit == UINT64_MAX) {
      continue;
    }
    uint64_t used = read_number(group->swap_current);
    uint64_t left = limit > used ? limit - used : 0;
    free = MIME_MIN(free, left);
  }
  return free / 2;
}

static uint64_t limit_room(const CgroupLimit *group, uint64_t swap,
                           uint64_t *capacity)
{
  uint64_t max = read_number(group->max);
  uint64_t high = read_number(group->high);
  *capacity = MIME_MIN(max, high);
  if (*capacity == UINT64_MAX) {
    return UINT64_MAX;
  }

  uint64_t current = read_number(group->current);
  uint64_t anon = 0;
  uint64_t cache = read_cache(group->stat, &anon);
  uint64_t used = current > cache ? current - cache : 0;

  // memory.high triggers reclaim. Only pageable grants can use swap.
  // Leave half the anonymous pages resident and always honor memory.max.
  if (high < max && swap) {
    uint64_t reclaim = MIME_MIN(swap, anon / 2);
    *capacity += MIME_MIN(reclaim, max - high);
  }
  uint64_t left = *capacity > used ? *capacity - used : 0;
  return left > CGROUP_MARGIN ? left - CGROUP_MARGIN : 0;
}

static uint64_t cgroup_room(uint64_t swap)
{
  uint64_t room = UINT64_MAX;
  for (int i = 0; i < g_limit_count; i++) {
    uint64_t capacity;
    uint64_t left = limit_room(&g_limits[i], swap, &capacity);
    room = MIME_MIN(room, left);
  }
  return room;
}

static uint64_t available_room(bool pageable, uint64_t *swap_limit)
{
  if (g_limit_count < 0) {
    open_limits();
  }
  uint64_t swap = 0, total = 0;
  uint64_t avail = available_bytes(pageable ? &swap : nullptr, &total);
  if (swap_limit) {
    *swap_limit = total / 2;
  }
  swap = usable_swap(swap);
  avail += swap;
  avail = avail > g_floor ? avail - g_floor : 0;
  uint64_t room = cgroup_room(swap);
  return MIME_MIN(avail, room);
}

static uint64_t grantable(MimeVm *vm, uint64_t *swap_limit)
{
  uint64_t avail = available_room(true, swap_limit);
  uint64_t credit = __atomic_load_n(&vm->shared->memory_credit,
                                     __ATOMIC_ACQUIRE);
  return avail > credit ? avail - credit : 0;
}

uint64_t mime_memory_grant(MimeVm *vm, uint64_t want)
{
    pthread_mutex_lock(&g_grant_lock);
    uint64_t swap_limit = 0;
    uint64_t can = grantable(vm, &swap_limit);
    uint64_t granted = MIME_MIN(want, can);
    __atomic_store_n(&vm->shared->memory_swap_limit, swap_limit, __ATOMIC_RELEASE);
    __atomic_store_n(&vm->shared->memory_grantable, can - granted, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_grant_lock);
    return granted;
}

/* memory the GPU driver pins for the guest cannot be swapped out, so swap does not count here. */
uint64_t mime_memory_room(void)
{
  pthread_mutex_lock(&g_grant_lock);
  uint64_t avail = available_room(false, nullptr);
  pthread_mutex_unlock(&g_grant_lock);
  return avail;
}

uint64_t mime_memory_pageable_room(void)
{
  pthread_mutex_lock(&g_grant_lock);
  uint64_t avail = available_room(true, nullptr);
  pthread_mutex_unlock(&g_grant_lock);
  return avail;
}

void mime_memory_publish(MimeVm *vm)
{
    pthread_mutex_lock(&g_grant_lock);
    uint64_t swap_limit = 0;
    uint64_t can = grantable(vm, &swap_limit);
    __atomic_store_n(&vm->shared->memory_swap_limit, swap_limit, __ATOMIC_RELEASE);
    __atomic_store_n(&vm->shared->memory_grantable, can, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_grant_lock);
}

static uint64_t resident_mb(uint64_t *private_mb)
{
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f)
        return 0;
    unsigned long long size = 0, resident = 0, shared = 0;
    if (fscanf(f, "%llu %llu %llu", &size, &resident, &shared) != 3)
        resident = shared = 0;
    fclose(f);
    if (private_mb)
      *private_mb = (resident - shared) * (uint64_t)sysconf(_SC_PAGESIZE) >> 20;
    return resident * (uint64_t)sysconf(_SC_PAGESIZE) >> 20;
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

/*
 * file pages the guest touched stay mapped in this process. they are clean copies of the page cache, so dropping the
 * mappings costs the guest a minor fault for each page it reads again, and lets the kernel have the pages.
 */
static void drop_window_mappings(MimeVm *vm)
{
    if (vm->window_host)
        madvise(vm->window_host, MIME_WINDOW_VRAM - MIME_WINDOW_BASE, MADV_DONTNEED);
}

/*
 * a gpu driver frees most of what it takes to compile a shader, and malloc
 * keeps the holes between what stays. it holds up the threads that allocate
 * meanwhile, so it waits until the process has grown again.
 */
static void give_back_holes(void)
{
  static uint64_t kept_mb;
  uint64_t held_mb = resident_mb(nullptr);
  kept_mb = MIME_MIN(kept_mb, held_mb);
  if (held_mb - kept_mb < HOLES_MB) {
    return;
  }
  malloc_trim(0);
  kept_mb = resident_mb(nullptr);
}

/*
 * the stall figures lag, a burst of writeback shows in them, and a desktop that swaps a little always has some, so they
 * count only when MemAvailable is no longer plentiful and after they have been seen twice in a row.
 */
static uint32_t classify(uint32_t level, const HostMemory *m, bool stall)
{
  uint64_t low_mb = MIME_MAX(768, m->total_mb * 12 / 100);
  uint64_t critical_mb = MIME_MAX(384, m->total_mb * 5 / 100);
  bool critical = m->available_mb < critical_mb ||
    (stall && m->available_mb < m->total_mb / 5 &&
     (m->full > 5.0 || m->some > 30.0));
  bool low = m->available_mb < low_mb ||
    (stall && m->available_mb < m->total_mb * 3 / 10);
  if (level == MIME_MEMORY_NORMAL) {
    return critical ? MIME_MEMORY_CRITICAL :
      low ? MIME_MEMORY_LOW : MIME_MEMORY_NORMAL;
  }

  // Leaving a pressure level needs a margin.
  bool still_critical = critical || m->available_mb < critical_mb * 14 / 10;
  bool still_low = low || m->available_mb < low_mb * 14 / 10 ||
    (m->some > 4.0 && m->available_mb < m->total_mb * 3 / 10);
  if (level == MIME_MEMORY_CRITICAL && still_critical) {
    return MIME_MEMORY_CRITICAL;
  }
  return still_low ? MIME_MEMORY_LOW : MIME_MEMORY_NORMAL;
}

static uint32_t memory_pressure(uint32_t level, const HostMemory *host)
{
  static uint32_t stalled;
  stalled = host->some > 10.0 || host->full > 2.0 ? stalled + 1 : 0;
  uint32_t want = classify(level, host, stalled >= 2);

  // The host and each parent cgroup can run short independently.
  for (int i = 0; i < g_limit_count && want != MIME_MEMORY_CRITICAL; i++) {
    uint64_t capacity;
    uint64_t left = limit_room(&g_limits[i], 0, &capacity);
    HostMemory group = *host;
    group.total_mb = MIME_MIN(host->total_mb, capacity >> 20);
    group.available_mb = left >> 20;
    uint32_t local = classify(level, &group, stalled >= 2);
    want = MIME_MAX(want, local);
  }
  return want;
}

static void *monitor_main(void *arg)
{
    MimeVm *vm = arg;
    mime_set_thread_name("mime-memory");
    uint32_t level = MIME_MEMORY_NORMAL;
    uint64_t asked_ms = 0, asked_mb = 0;
    mime_memory_publish(vm);
    for (;;) {
        struct timespec nap = {POLL_MS / 1000, (POLL_MS % 1000) * 1000000l};
        nanosleep(&nap, nullptr);
        if (vm->stopping)
            return nullptr;
        mime_memory_publish(vm);
        HostMemory m;
        if (!read_host(&m))
            continue;
        uint32_t want = memory_pressure(level, &m);
        uint64_t now = now_ms();
        bool changed = want != level;
        uint64_t private_mb = 0, held_mb = resident_mb(&private_mb);
        /*
         * what comes back after each trim is in use, and only gets there in
         * small pages.
         */
        uint32_t repeat_ms = private_mb >= asked_mb + GROWN_MB ? REPEAT_MS :
          want == MIME_MEMORY_CRITICAL ? CRITICAL_REPEAT_MS :
          LONGEST_REPEAT_MS;
        bool again = want != MIME_MEMORY_NORMAL &&
          now - asked_ms >= repeat_ms;
        if (!changed && !again)
            continue;
        /* the guest has nothing to give while this process holds little, but its programs still hear about the level. */
        if (want != MIME_MEMORY_NORMAL && (changed || held_mb >= 256)) {
          drop_window_mappings(vm);
          give_back_holes();
        }
        level = want;
        asked_ms = now;
        asked_mb = private_mb;
        __atomic_store_n(&vm->shared->memory_pressure, level, __ATOMIC_RELEASE);
        __atomic_fetch_add(&vm->shared->memory_serial, 1, __ATOMIC_ACQ_REL);
        mime_vm_raise_irq(vm, MIME_IRQ_MEMORY);
    }
}

#if defined(PAGEMAP_SCAN) && defined(MADV_COLLAPSE)
#define HUGE_BLOCK (2ull << 20)
#define HUGE_ORDER 9
#define HUGE_PLENTY 2048 /* 4 GB of them, a first touch finds one then. */

/* 2 MiB blocks the kernel has free. */
static uint64_t free_huge_blocks(void)
{
  FILE *f = fopen("/proc/buddyinfo", "r");
  if (!f)
    return 0;
  uint64_t total = 0;
  char line[512];
  while (fgets(line, sizeof(line), f)) {
    char *at = strstr(line, "zone"), *next;
    if (!at)
      continue;
    at += 4 + strspn(at + 4, " ");
    at += strcspn(at, " ");
    for (uint32_t order = 0;; order++, at = next) {
      uint64_t blocks = strtoull(at, &next, 10);
      if (next == at)
        break;
      if (order >= HUGE_ORDER)
        total += blocks << (order - HUGE_ORDER);
    }
  }
  fclose(f);
  return total;
}

static bool is_huge(int pagemap, const uint8_t *at)
{
  struct page_region found;
  struct pm_scan_arg scan = {
    .size = sizeof(scan),
    .start = (uintptr_t)at,
    .end = (uintptr_t)at + HUGE_BLOCK,
    .vec = (uintptr_t)&found,
    .vec_len = 1,
    .category_mask = PAGE_IS_HUGE,
    .return_mask = PAGE_IS_HUGE,
  };
  return ioctl(pagemap, PAGEMAP_SCAN, &scan) == 1 &&
    found.end - found.start == HUGE_BLOCK;
}

uint32_t mime_memory_whole(MimeVm *vm, MimeReportRun *runs, uint32_t count,
                           bool make)
{
  int pagemap = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
  uint32_t whole = 0;
  uint64_t left = make ? free_huge_blocks() : 0;
  if (left > HUGE_PLENTY)
    left = 0;
  for (uint32_t i = 0; i < count; i++) {
    uint64_t at = runs[i].pa - MIME_RAM_BASE;
    bool huge = false;
    if (pagemap >= 0 && runs[i].bytes == HUGE_BLOCK && at < vm->ram_size &&
        at % HUGE_BLOCK == 0) {
      uint8_t *block = vm->ram + at;
      huge = is_huge(pagemap, block);
      if (!huge && left) {
        *(volatile uint8_t *)block = 0;
        huge = is_huge(pagemap, block);
        if (!huge)
          mime_vm_discard(vm, runs[i].pa, HUGE_BLOCK);
        left = huge ? left - 1 : 0;
      }
    }
    if (huge)
      whole++;
    else
      runs[i].bytes = 0;
  }
  if (pagemap >= 0)
    close(pagemap);
  return whole;
}

#define HUGE_FILLED 448 /* of the 512 pages, fewer would grow the process. */
#define HUGE_FULL 512 /* on a host that is short. */
#define HUGE_BATCH 4
#define HUGE_NAP_MS 10 /* for each block, its pages are out of reach while they are copied. */
#define HUGE_WAIT_MS 2000
#define HUGE_LONGEST_WAIT_MS 64000

static void nap_ms(uint32_t ms)
{
  struct timespec t = {ms / 1000, ms % 1000 * 1000000l};
  nanosleep(&t, nullptr);
}

/* false when the host has no block to give. */
static bool make_huge(MimeVm *vm, uint64_t block, uint32_t count,
                      uint32_t *made)
{
  uint8_t *at = vm->ram + block * HUGE_BLOCK;
  int failed = madvise(at, count * HUGE_BLOCK, MADV_COLLAPSE) ? errno : 0;
  nap_ms(count * HUGE_NAP_MS);
  if (!failed)
    *made += count;
  return failed != ENOMEM;
}

/* goes through the guest's memory once and returns the blocks it made huge. */
static uint32_t huge_pass(MimeVm *vm, int pagemap, uint32_t filled)
{
  struct page_region found[256];
  uintptr_t at = (uintptr_t)vm->ram, end = at + vm->ram_size;
  uint64_t block = ~0ull, run = 0;
  uint32_t pages = 0, count = 0, made = 0;

  while (at < end && !vm->stopping) {
    struct pm_scan_arg scan = {
      .size = sizeof(scan),
      .start = at,
      .end = end,
      .vec = (uintptr_t)found,
      .vec_len = 256,
      .category_inverted = PAGE_IS_HUGE,
      .category_mask = PAGE_IS_PRESENT | PAGE_IS_HUGE,
      .return_mask = PAGE_IS_PRESENT,
    };
    int n = ioctl(pagemap, PAGEMAP_SCAN, &scan);
    if (n < 0 || scan.walk_end <= at)
      break;
    at = scan.walk_end;

    for (int i = 0; i < n; i++) {
      uint64_t from = found[i].start - (uintptr_t)vm->ram;
      uint64_t to = found[i].end - (uintptr_t)vm->ram;
      while (from < to) {
        uint64_t next = MIME_MIN(to, (from / HUGE_BLOCK + 1) * HUGE_BLOCK);
        if (from / HUGE_BLOCK != block) {
          block = from / HUGE_BLOCK;
          pages = 0;
        }
        uint32_t before = pages;
        pages += (uint32_t)((next - from) / MIME_HOST_PAGE);
        from = next;
        if (before >= filled || pages < filled)
          continue;

        /* a call makes every processor of the host empty its lists. */
        if (count && (block != run + count || count == HUGE_BATCH)) {
          if (!make_huge(vm, run, count, &made))
            return made;
          count = 0;
        }
        if (!count++)
          run = block;
      }
    }
  }
  if (count)
    make_huge(vm, run, count, &made);
  return made;
}

/*
 * the kernel backs a block with a huge page at the first touch only when it has one at hand, which it rarely has on a
 * host that is up for days, and then takes half an hour to replace the small ones. each miss of a processor's TLB
 * costs the guest a walk through two sets of tables, so this does it within seconds. it keeps the priority of the
 * others: it holds the lock of the address space, and set aside with it every vcpu that takes a fault would wait.
 */
static void *huge_main(void *arg)
{
  MimeVm *vm = arg;
  mime_set_thread_name("mime-hugepages");
  int pagemap = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
  uint32_t wait = HUGE_WAIT_MS;
  while (pagemap >= 0) {
    for (uint32_t slept = 0; slept < wait && !vm->stopping; slept += 500)
      nap_ms(500);
    if (vm->stopping)
      break;
    uint32_t level =
      __atomic_load_n(&vm->shared->memory_pressure, __ATOMIC_RELAXED);
    bool made = level != MIME_MEMORY_CRITICAL &&
      huge_pass(vm, pagemap, level ? HUGE_FULL : HUGE_FILLED);
    wait = made ? HUGE_WAIT_MS : MIME_MIN(wait * 2, HUGE_LONGEST_WAIT_MS);
  }
  if (pagemap >= 0)
    close(pagemap);
  return nullptr;
}
#else
uint32_t mime_memory_whole(MimeVm *vm, MimeReportRun *runs, uint32_t count,
                           bool make)
{
  (void)vm;
  (void)make;
  for (uint32_t i = 0; i < count; i++)
    runs[i].bytes = 0;
  return 0;
}
#endif

void mime_memory_monitor_start(MimeVm *vm)
{
    mime_memory_publish(vm);
    pthread_t thread;
    if (pthread_create(&thread, nullptr, monitor_main, vm) == 0)
        pthread_detach(thread);
#if defined(PAGEMAP_SCAN) && defined(MADV_COLLAPSE)
    if (1u << vm->boot->memory_block_shift == HUGE_BLOCK &&
        pthread_create(&thread, nullptr, huge_main, vm) == 0)
      pthread_detach(thread);
#endif
}
