/*
 * file windows of the host backed volumes. a file opened for reading is
 * mapped whole and read only into the guest window range by the host,
 * MIME_HC_FS_MAP, when a section maps it or it is read again: reads copy
 * from it and sections use its pages in place. the host fills the window
 * as it is touched, so the guest keeps no copy of its own. small reads of
 * unmapped files and the first pass over a file go to the host, which reads
 * ahead and takes one exit for each read where a window takes one for each
 * page.
 *
 * an entry is checked against the file size and write time on every open,
 * and dropped as soon as the guest opens the file for writing. a dropped
 * entry keeps its window until its last reference goes.
 *
 * g_lock guards the entries and is never held across a call to the host.
 */
#include "../ntos.h"

#define CACHE_BUCKETS 256
#define CACHE_IDLE_MAX 256 /* unreferenced entries kept for reopening. */
#define CACHE_BIG_FILE (16ull << 20)    /* a window of a file this big is closed after CACHE_BIG_IDLE. */
#define CACHE_BIG_IDLE (60ull * 10000000) /* a minute. */
#define CACHE_DRIVE_IDLE (2ull * 10000000) /* a window on a host drive is closed after two seconds. */
#define CACHE_SMALL_READ 0x10000 /* smaller reads of an unmapped file go to the host directly... */
#define CACHE_SMALL_READS 32     /* ... until the file has been read this often, then it is mapped. */
#define CACHE_READ_MAP_MAX (64ull << 20)

struct _MIMEFS_CACHE {
    struct _MIMEFS_CACHE *Next;
    LIST_ENTRY Lru;             /* most recently opened first. */
    ULONG Volume;
    LONG References; /* opens and sections. */
    ULONG64 FileId;
    ULONG64 Size;
    ULONG64 WriteTime;
    ULONG64 Window; /* guest physical address, 0 until mapped. */
    ULONG64 FirstPass; /* bytes the host read before there was a window. */
    ULONG SmallReads; /* the count of the other reads that did. */
    BOOLEAN Warmed;   /* the host was asked to map the window into the guest's tables. */
    ULONG64 IdleSince; /* when the last reference went, in 100 ns. */
};

#define DETACHED (~0ull)

static FAST_MUTEX g_lock;
static MIMEFS_CACHE *g_buckets[CACHE_BUCKETS];
static LIST_ENTRY g_lru;
static ULONG g_entries;

void FsCacheInitialize(void)
{
    ExInitializeFastMutex(&g_lock);
    InitializeListHead(&g_lru);
}

static ULONG bucket(ULONG volume, ULONG64 file_id)
{
    return (ULONG)((file_id * 0x9E3779B97F4A7C15ull) >> 56 ^ volume) % CACHE_BUCKETS;
}

static MIMEFS_CACHE *find(ULONG volume, ULONG64 file_id)
{
    for (MIMEFS_CACHE *c = g_buckets[bucket(volume, file_id)]; c; c = c->Next)
        if (c->Volume == volume && c->FileId == file_id)
            return c;
    return nullptr;
}

static void unhash(MIMEFS_CACHE *c)
{
    MIMEFS_CACHE **link = &g_buckets[bucket(c->Volume, c->FileId)];
    while (*link != c)
        link = &(*link)->Next;
    *link = c->Next;
    c->FileId = DETACHED;
}

/* lock held. the entry goes to a list of the caller, for discard. */
static void release(MIMEFS_CACHE *c, PLIST_ENTRY gone)
{
  RemoveEntryList(&c->Lru);
  g_entries--;
  InsertTailList(gone, &c->Lru);
}

/* after the lock is let go: other files need not wait for the host. */
static void discard(PLIST_ENTRY gone)
{
  while (!IsListEmpty(gone)) {
    MIMEFS_CACHE *c =
      CONTAINING_RECORD(RemoveHeadList(gone), MIMEFS_CACHE, Lru);

    if (c->Window)
      HalHypercallUnlocked(MIME_HC_FS_UNMAP, c->Window, 0, 0, 0, 0, 0,
                           nullptr);
    ExFreePool(c);
  }
}

/* unhashes an entry; its references keep the window until they go. */
static void detach(MIMEFS_CACHE *c, PLIST_ENTRY gone)
{
    unhash(c);
    if (c->References == 0)
        release(c, gone);
}

/* drops unreferenced entries, oldest first, down to `keep`. */
static void trim(ULONG keep, PLIST_ENTRY gone)
{
    PLIST_ENTRY e = g_lru.Blink;
    while (g_entries > keep && e != &g_lru) {
        MIMEFS_CACHE *c = CONTAINING_RECORD(e, MIMEFS_CACHE, Lru);
        e = e->Blink;
        if (c->References == 0) {
            if (c->FileId != DETACHED)
                unhash(c);
            release(c, gone);
        }
    }
}

ULONG FsCacheTrim(ULONG keep)
{
    LIST_ENTRY gone;
    InitializeListHead(&gone);
    ExAcquireFastMutex(&g_lock);
    ULONG before = g_entries;
    trim(keep, &gone);
    ULONG closed = before - g_entries;
    ExReleaseFastMutex(&g_lock);
    discard(&gone);
    return closed;
}

/*
 * the windows of closed files stay mapped for a reopen, and every page read through one stays in the host process. a
 * big file is read once or streamed, so its window is closed after it has been idle for a while and the host keeps the
 * file in its page cache instead. a window on a host drive keeps the host from unmounting the drive, where windows lets
 * a volume go once its files are closed, so those are closed soon after the last program is done with the file.
 * returns how many windows went.
 */
ULONG FsCacheAge(ULONG64 now_100ns)
{
    ULONG closed = 0;
    LIST_ENTRY gone;
    InitializeListHead(&gone);
    ExAcquireFastMutex(&g_lock);
    PLIST_ENTRY e = g_lru.Blink;
    while (e != &g_lru) {
        MIMEFS_CACHE *c = CONTAINING_RECORD(e, MIMEFS_CACHE, Lru);
        e = e->Blink;
        ULONG64 idle = now_100ns - c->IdleSince;
        if (c->References == 0 && c->Window &&
            ((c->Size >= CACHE_BIG_FILE && idle >= CACHE_BIG_IDLE) ||
             (c->Volume >= MIME_FS_VOLUME_DRIVE && idle >= CACHE_DRIVE_IDLE))) {
            if (c->FileId != DETACHED)
                unhash(c);
            release(c, &gone);
            closed++;
        }
    }
    ExReleaseFastMutex(&g_lock);
    discard(&gone);
    return closed;
}

MIMEFS_CACHE *FsCacheOpen(ULONG volume, const MimeFsInfo *info)
{
    if (info->size == 0 || info->file_id == DETACHED)
        return nullptr;
    LIST_ENTRY gone;
    InitializeListHead(&gone);
    ExAcquireFastMutex(&g_lock);
    MIMEFS_CACHE *c = find(volume, info->file_id);
    if (c && (c->Size != info->size || c->WriteTime != info->write_time)) {
        /* changed behind our back, usually by a host program. */
        detach(c, &gone);
        c = nullptr;
    }
    if (!c) {
        c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), KI_TAG('M', 'f', 'C', 'f'));
        if (!c) {
            ExReleaseFastMutex(&g_lock);
            discard(&gone);
            return nullptr;
        }
        c->Volume = volume;
        c->FileId = info->file_id;
        c->Size = info->size;
        c->WriteTime = info->write_time;
        ULONG b = bucket(volume, info->file_id);
        c->Next = g_buckets[b];
        g_buckets[b] = c;
        g_entries++;
    } else {
        RemoveEntryList(&c->Lru);
    }
    InsertHeadList(&g_lru, &c->Lru);
    c->References++;
    trim(CACHE_IDLE_MAX, &gone);
    ExReleaseFastMutex(&g_lock);
    discard(&gone);
    return c;
}

void FsCacheClose(MIMEFS_CACHE *c)
{
    LIST_ENTRY gone;
    InitializeListHead(&gone);
    ExAcquireFastMutex(&g_lock);
    if (--c->References == 0) {
        if (c->FileId == DETACHED)
            release(c, &gone);
        else
            c->IdleSince = KeQueryInterruptTime();
    }
    ExReleaseFastMutex(&g_lock);
    discard(&gone);
}

void FsCacheInvalidate(ULONG volume, ULONG64 file_id)
{
    LIST_ENTRY gone;
    InitializeListHead(&gone);
    ExAcquireFastMutex(&g_lock);
    MIMEFS_CACHE *c = find(volume, file_id);
    if (c)
        detach(c, &gone);
    ExReleaseFastMutex(&g_lock);
    discard(&gone);
}

/*
 * the caller holds a reference. of two threads that map the file at once, the
 * window of the first one stays.
 */
static BOOLEAN map_window(MIMEFS_CACHE *c, ULONG64 host_handle)
{
  for (int attempt = 0; attempt < 2; attempt++) {
    if (__atomic_load_n(&c->Window, __ATOMIC_ACQUIRE))
      return TRUE;
    if (__atomic_load_n(&c->FileId, __ATOMIC_ACQUIRE) == DETACHED)
      return FALSE;

    ULONG64 pa = 0;
    ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_MAP, host_handle, 0, 0, 0, 0,
                                      0, &pa);
    if (hs == MIME_HC_STATUS_NO_MEMORY) {
      /* the window range is full, give back idle windows. */
      FsCacheTrim(0);
      continue;
    }
    if (hs != MIME_HC_STATUS_OK)
      return FALSE;

    ExAcquireFastMutex(&g_lock);
    BOOLEAN kept = !c->Window && c->FileId != DETACHED;
    if (kept)
      __atomic_store_n(&c->Window, pa, __ATOMIC_RELEASE);
    BOOLEAN ok = c->Window != 0;
    ExReleaseFastMutex(&g_lock);
    if (!kept)
      FsCacheUnmapPrivate(pa);

    return ok;
  }

  return FALSE;
}

/*
 * whether a read of a file that has no window yet is one for the host. a big
 * file is not in the page cache before it was read through once, and the host
 * reads nothing ahead for its window.
 */
static BOOLEAN reads_host(MIMEFS_CACHE *c, ULONG length)
{
  if (length < CACHE_SMALL_READ && c->Size < CACHE_BIG_FILE)
    return __atomic_add_fetch(&c->SmallReads, 1, __ATOMIC_RELAXED) <
           CACHE_SMALL_READS;

  return __atomic_add_fetch(&c->FirstPass, length, __ATOMIC_RELAXED) <=
         c->Size;
}

/* FALSE means the host must serve the read: the entry was invalidated or the file cannot be mapped. */
BOOLEAN FsCacheRead(MIMEFS_CACHE *c, ULONG64 host_handle, ULONG64 offset, PUCHAR out, ULONG length, PULONG done)
{
    *done = 0;
    /* the file was written since the window was made and may no longer match its size: the host answers. */
    if (__atomic_load_n(&c->FileId, __ATOMIC_ACQUIRE) == DETACHED)
        return FALSE;
    /* past the end the host knows whether the file got longer. */
    if (c->Size > CACHE_READ_MAP_MAX || offset >= c->Size)
        return FALSE;
    if (length > c->Size - offset)
        length = (ULONG)(c->Size - offset);
    if (!__atomic_load_n(&c->Window, __ATOMIC_ACQUIRE) &&
        (reads_host(c, length) || !map_window(c, host_handle)))
        return FALSE;
    ULONG64 window = c->Window;
    /*
     * the caller's open reference keeps the window mapped while it copies. the host reads the file as the window is
     * touched, which nobody waits for when the bytes go to pool memory.
     */
    ULONG_PTR dst = (ULONG_PTR)out;
    BOOLEAN kernel_nonpaged =
      dst + length >= dst &&
      ((dst >= KiPhysmapBase &&
        dst - KiPhysmapBase <= 0x8000000000ull - length) ||
       (dst >= MIME_KVA_SYSTEM &&
        dst - MIME_KVA_SYSTEM <= MIME_KVA_SYSTEM_SIZE - length));
    if (kernel_nonpaged)
        KiCopyUnlocked(out, (PUCHAR)HalPhysmap(window) + offset, length);
    else
        memcpy(out, (PUCHAR)HalPhysmap(window) + offset, length);
    *done = length;
    return TRUE;
}

/* takes a reference that FsCacheClose releases. */
BOOLEAN FsCacheGetWindow(MIMEFS_CACHE *c, ULONG64 host_handle, PULONG64 pa, PULONG64 size)
{
    if (!map_window(c, host_handle))
        return FALSE;
    ExAcquireFastMutex(&g_lock);
    c->References++;
    BOOLEAN warm = !c->Warmed;
    c->Warmed = TRUE;
    ExReleaseFastMutex(&g_lock);
    *pa = c->Window;
    *size = c->Size;
    /* the host maps the pages in the background, not at each first touch. */
    if (warm)
        HalHypercallUnlocked(MIME_HC_FS_WARM, c->Window, 0, 0, 0, 0, 0,
                             nullptr);
    return TRUE;
}

/* a private window for one section of a file opened for writing, so nothing that changes the file takes it away. */
BOOLEAN FsCacheMapPrivate(ULONG64 host_handle, BOOLEAN writable, PULONG64 pa)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_MAP, host_handle, writable ? MIME_FS_MAP_WRITABLE : 0, 0, 0, 0, 0, pa);
        if (hs == MIME_HC_STATUS_OK)
            return TRUE;
        if (hs != MIME_HC_STATUS_NO_MEMORY)
            return FALSE;
        FsCacheTrim(0); /* the window range is full, give back idle windows. */
    }
    return FALSE;
}

void FsCacheUnmapPrivate(ULONG64 pa)
{
    HalHypercallUnlocked(MIME_HC_FS_UNMAP, pa, 0, 0, 0, 0, 0, nullptr);
}

/* the host reclaimed window pages: the entries using them are dropped and read through the host from now on. */
void FsCacheWindowLost(ULONG64 begin, ULONG64 end)
{
    LIST_ENTRY gone;
    InitializeListHead(&gone);
    ExAcquireFastMutex(&g_lock);
    for (ULONG b = 0; b < CACHE_BUCKETS; b++) {
        for (MIMEFS_CACHE *c = g_buckets[b], *next; c; c = next) {
            next = c->Next;
            if (c->Window && c->Window < end && c->Window + ROUND_TO_PAGES(c->Size) > begin)
                detach(c, &gone);
        }
    }
    ExReleaseFastMutex(&g_lock);
    discard(&gone);
}
