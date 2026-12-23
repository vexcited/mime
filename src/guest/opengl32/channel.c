#include "opengl32.h"

#include <mime/hostwait.h>

GlDevice GlDev;

#define STREAM_OFFSET (MIME_GPU_HEADER_SIZE + MIME_GPU_RING_SIZE)
#define STREAM_SIZE (24u << 20)
#define HEAP0_OFFSET (STREAM_OFFSET + STREAM_SIZE)
#define PUBLISH_BYTES (64u << 10)

static BOOL g_fence_uploads;

void gl_device_lock(void)
{
    gl_lock(&GlDev.lock);
}

void gl_device_unlock(void)
{
  /* A draw can need several uploads. Fence only after its last command. */
  if (g_fence_uploads && GlDev.lock.Depth == 1) {
    gl_fence();
    gl_publish();
  }
  gl_unlock(&GlDev.lock);
}

static void heap_add_range(uint32_t block, uint64_t offset, uint64_t size);

BOOL gl_host_has(uint64_t features)
{
    return GlDev.open && (GlDev.features & features) == features;
}

BOOL gl_device_open(void)
{
    if (GlDev.open)
        return TRUE;
    if (GlDev.failed)
        return FALSE;
    gl_device_lock();
    if (!GlDev.open && !GlDev.failed) {
        PVOID base = nullptr;
        ULONG size = 0;
        NTSTATUS status = NtGdiMimeGpuOpen(&base, &size);
        if (!NT_SUCCESS(status)) {
            gl_log("no gpu channel: %08x", (ULONG)status);
            GlDev.failed = TRUE;
        } else {
            GlDev.base = base;
            GlDev.hdr = base;
            GlDev.features = GlDev.hdr->features;
            GlDev.ring = (uint8_t *)base + MIME_GPU_HEADER_SIZE;
            GlDev.put = GlDev.published = GlDev.hdr->put;
            GlDev.block_base[0] = base;
            GlDev.block_size[0] = size;
            GlDev.block_count = 1;
            if (size > HEAP0_OFFSET)
              heap_add_range(0, HEAP0_OFFSET, size - HEAP0_OFFSET);
            GlDev.open = TRUE;
        }
    }
    gl_device_unlock();
    return GlDev.open;
}

/* ---------------------------------------------------------------- ids */

uint32_t gl_new_id(int kind)
{
    gl_device_lock();
    uint32_t id;
    if (GlDev.free_count[kind])
        id = GlDev.free_ids[kind][--GlDev.free_count[kind]];
    else
        id = ++GlDev.next_id[kind];
    gl_device_unlock();
    return id;
}

void gl_free_id(int kind, uint32_t id)
{
    if (!id)
        return;
    gl_device_lock();
    if (GlDev.free_count[kind] == GlDev.free_cap[kind]) {
        uint32_t cap = GlDev.free_cap[kind] ? GlDev.free_cap[kind] * 2 : 64;
        uint32_t *ids = gl_realloc(GlDev.free_ids[kind], cap * sizeof(uint32_t));
        if (!ids) {
            gl_device_unlock();
            return;
        }
        GlDev.free_ids[kind] = ids;
        GlDev.free_cap[kind] = cap;
    }
    GlDev.free_ids[kind][GlDev.free_count[kind]++] = id;
    gl_device_unlock();
}

/* ---------------------------------------------------------------- ring */

void gl_publish(void)
{
    if (!GlDev.open)
        return;
    __atomic_store_n(&GlDev.hdr->put, GlDev.put, __ATOMIC_RELEASE);
    GlDev.published = GlDev.put;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (GlDev.hdr->host_idle)
        NtGdiMimeGpuKick();
}

static BOOL wait_space(uint32_t size)
{
  uint64_t end = GlDev.put + size;
  while (end - __atomic_load_n(&GlDev.hdr->get, __ATOMIC_ACQUIRE) >
         MIME_GPU_RING_SIZE) {
    if (GlDev.hdr->lost)
      return FALSE;
    gl_publish();
    NtYieldExecution();
  }
  return TRUE;
}

void *gl_discard_record(uint32_t size)
{
  static uint8_t sink[MIME_GPU_MAX_RECORD] __attribute__((aligned(16)));
  memset(sink, 0, size < sizeof(sink) ? size : sizeof(sink));
  return sink;
}

BOOL gl_make_space(uint32_t size)
{
  if (GlDev.put - GlDev.published >= PUBLISH_BYTES)
    gl_publish();

  uint32_t pos = GlDev.put % MIME_GPU_RING_SIZE;
  if (pos + size > MIME_GPU_RING_SIZE) {
    uint32_t pad = MIME_GPU_RING_SIZE - pos;
    if (!wait_space(pad))
      return FALSE;
    MimeGpuCmd *nop = (MimeGpuCmd *)(GlDev.ring + pos);
    nop->op = MIME_GPU_NOP;
    nop->size = pad;
    GlDev.put += pad;
    pos = 0;
  }
  if (!wait_space(size))
    return FALSE;

  /* The consumer only advances. Reserve up to the next wrap or publish. */
  uint64_t end = GlDev.put + MIME_GPU_RING_SIZE - pos;
  uint64_t get = __atomic_load_n(&GlDev.hdr->get, __ATOMIC_ACQUIRE);
  uint64_t publish = GlDev.published + PUBLISH_BYTES;
  GlDev.limit = get + MIME_GPU_RING_SIZE;
  if (end < GlDev.limit)
    GlDev.limit = end;
  if (publish < GlDev.limit)
    GlDev.limit = publish;
  return TRUE;
}

/* ---------------------------------------------------------------- fences */

#define MAX_MARKS 256

/* the stream position each fence covers, oldest first. */
static struct {
    uint64_t pos, fence;
} g_marks[MAX_MARKS];
static uint32_t g_mark_head, g_mark_count;
static uint64_t g_stream_head, g_stream_tail, g_stream_marked;

uint64_t gl_fence(void)
{
    gl_device_lock();
    while (GlDev.held)
      gl_buffer_send_held(GlDev.held);
    uint64_t value = ++GlDev.fence;
    MimeGpuFence *f = gl_emit(MIME_GPU_FENCE, sizeof(MimeGpuFence));
    f->value = value;
    GlDev.fenced = GlDev.put;
    g_fence_uploads = FALSE;
    if (g_stream_head != g_stream_marked && g_mark_count < MAX_MARKS) {
        uint32_t i = (g_mark_head + g_mark_count++) % MAX_MARKS;
        g_marks[i].pos = g_stream_head;
        g_marks[i].fence = value;
        g_stream_marked = g_stream_head;
    }
    gl_device_unlock();
    return value;
}

uint64_t gl_batch_fence(void)
{
    return GlDev.fence + 1;
}

static BOOL reached(volatile uint64_t *at, uint64_t value)
{
  return !GlDev.open || __atomic_load_n(at, __ATOMIC_ACQUIRE) >= value ||
         GlDev.hdr->lost;
}

BOOL gl_fence_done(uint64_t fence)
{
  return reached(&GlDev.hdr->done_fence, fence);
}

/* asks the host to commit a fence it holds back while a pass goes on. */
void gl_want(uint64_t fence)
{
    if (!GlDev.open)
        return;
    uint64_t want = __atomic_load_n(&GlDev.hdr->want_fence, __ATOMIC_ACQUIRE);
    while (want < fence &&
           !__atomic_compare_exchange_n(&GlDev.hdr->want_fence, &want, fence, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        ;
}

#define WAIT_SPIN_NS 160000u
#define WAIT_BRIEF_NS 5000u

static BOOL g_wait_slow;

/* The kernel knows what is waited for by the value and kind. */
static GLenum wait_value(volatile uint64_t *at, uint64_t value, uint64_t kind,
                         uint64_t spin, uint64_t timeout)
{
  uint64_t start = gl_timestamp();
  for (unsigned round = 0; !reached(at, value); round++) {
    uint64_t took = gl_timestamp() - start;
    if (took >= timeout)
      return GL_TIMEOUT_EXPIRED;
    if (took < spin) {
      uint64_t done = __atomic_load_n(at, __ATOMIC_ACQUIRE);
      if (done < value)
        host_rest(at, done, round);
      continue;
    }
    uint64_t left = timeout - took;
    ULONG ticks = left >= 1000000000 ? 10000000 : (ULONG)((left + 99) / 100);
    if (!NT_SUCCESS(NtGdiMimeGpuWait(value | kind, ticks)))
      return GL_WAIT_FAILED;
  }
  return GL_CONDITION_SATISFIED;
}

/* A short wait ends before a thread switch would. Once one has taken longer,
 * the next ones sleep soon. */
GLenum gl_wait_until(uint64_t fence, uint64_t timeout)
{
  uint64_t start = gl_timestamp();
  uint64_t spin = __atomic_load_n(&g_wait_slow, __ATOMIC_RELAXED) ?
                    WAIT_BRIEF_NS : WAIT_SPIN_NS;
  GLenum r = wait_value(&GlDev.hdr->done_fence, fence, 0, spin, timeout);
  if (r == GL_CONDITION_SATISFIED)
    __atomic_store_n(&g_wait_slow, gl_timestamp() - start >= WAIT_SPIN_NS,
                     __ATOMIC_RELAXED);
  return r;
}

/* Waits until the host is done with one more program than it had. */
BOOL gl_wait_program(uint64_t had)
{
  return wait_value(&GlDev.hdr->programs_done, had + 1,
                    MIME_GPU_WAIT_PROGRAMS, WAIT_SPIN_NS, UINT64_MAX) ==
         GL_CONDITION_SATISFIED;
}

void gl_wait(uint64_t fence)
{
  if (gl_fence_done(fence))
    return;
  gl_want(fence);
  gl_device_lock();
  gl_publish();
  gl_device_unlock();
  gl_wait_until(fence, UINT64_MAX);
}

/* ---------------------------------------------------------------- stream */

MimeGpuMem gl_mem(const GlMem *m)
{
    MimeGpuMem r = {m->block, 0, m->offset};
    return r;
}

/* A single draw can exceed the stream. Retire the extra storage with
 * the draw, never with a fence inserted halfway through its bindings. */
static BOOL spill_upload(uint64_t size, GlMem *mem)
{
  if (!gl_heap_alloc(size, mem))
    return FALSE;
  GlMem retired = *mem;
  gl_heap_free(&retired, gl_batch_fence());
  g_fence_uploads = TRUE;
  return TRUE;
}

BOOL gl_stream_alloc(uint64_t size, uint32_t align, GlMem *mem)
{
  if (!GlDev.open)
    return FALSE;
  if (align < 16)
    align = 16;
  if (size > STREAM_SIZE / 2)
    return spill_upload(size, mem);

  uint64_t head = (g_stream_head + align - 1) & ~(uint64_t)(align - 1);
  if (head % STREAM_SIZE + size > STREAM_SIZE)
    head = (head / STREAM_SIZE + 1) * STREAM_SIZE;

  while (head + size - g_stream_tail > STREAM_SIZE) {
    if (!g_mark_count)
      return spill_upload(size, mem);
    uint32_t i = g_mark_head;
    gl_wait(g_marks[i].fence);
    g_stream_tail = g_marks[i].pos;
    g_mark_head = (i + 1) % MAX_MARKS;
    g_mark_count--;
  }

  g_stream_head = head + size;
  if (g_mark_count < MAX_MARKS &&
      g_stream_head - g_stream_marked >= STREAM_SIZE / 2)
    g_fence_uploads = TRUE;
  mem->block = 0;
  mem->offset = STREAM_OFFSET + head % STREAM_SIZE;
  mem->ptr = GlDev.base + mem->offset;
  mem->size = size;
  return TRUE;
}

/* ---------------------------------------------------------------- heap */

typedef struct Range {
    uint32_t block;
    uint64_t offset, size;
    uint64_t fence; /* free once the gpu passed it. */
} Range;

static Range *g_ranges;
static uint32_t g_range_count, g_range_cap;

/* oldest first, so the ones the gpu passed are at the front. */
static struct {
  Range *items;
  uint32_t head, count, cap;
} g_retired;

/* freed memory of a small size waits here for the next request of it. */
#define BIN_STEP 256u
#define BINS 64

static struct {
  Range *items;
  uint32_t count, cap;
} g_bins[BINS];

static BOOL push_range(Range **list, uint32_t *count, uint32_t *cap, Range r)
{
  if (*count == *cap) {
    uint32_t n = *cap ? *cap * 2 : 64;
    Range *l = gl_realloc(*list, n * sizeof(Range));
    if (!l)
      return FALSE;
    *list = l;
    *cap = n;
  }
  (*list)[(*count)++] = r;
  return TRUE;
}

static BOOL before(const Range *r, uint32_t block, uint64_t offset)
{
  return r->block < block || (r->block == block && r->offset < offset);
}

/* keeps free ranges sorted by block and offset, merged with their neighbors. */
static void heap_add_range(uint32_t block, uint64_t offset, uint64_t size)
{
  uint32_t i = 0, end = g_range_count;
  while (i < end) {
    uint32_t mid = i + (end - i) / 2;
    if (before(&g_ranges[mid], block, offset))
      i = mid + 1;
    else
      end = mid;
  }

  Range *next = i < g_range_count ? &g_ranges[i] : nullptr;
  Range *last = i ? &g_ranges[i - 1] : nullptr;
  BOOL joins_next = next && next->block == block &&
                    offset + size == next->offset;
  if (last && last->block == block && last->offset + last->size == offset) {
    last->size += size;
    if (joins_next) {
      last->size += next->size;
      memmove(next, next + 1, (g_range_count - i - 1) * sizeof(Range));
      g_range_count--;
    }
    return;
  }
  if (joins_next) {
    next->offset = offset;
    next->size += size;
    return;
  }

  if (!push_range(&g_ranges, &g_range_count, &g_range_cap, (Range){0}))
    return;
  memmove(&g_ranges[i + 1], &g_ranges[i],
          (g_range_count - 1 - i) * sizeof(Range));
  g_ranges[i] = (Range){block, offset, size, 0};
}

static void give(Range r)
{
  uint64_t bin = r.size / BIN_STEP - 1;
  if (bin >= BINS || !push_range(&g_bins[bin].items, &g_bins[bin].count,
                                 &g_bins[bin].cap, r))
    heap_add_range(r.block, r.offset, r.size);
}

static void empty_bins(void)
{
  for (uint32_t i = 0; i < BINS; i++) {
    while (g_bins[i].count) {
      Range *r = &g_bins[i].items[--g_bins[i].count];
      heap_add_range(r->block, r->offset, r->size);
    }
  }
}

static Range *retired(uint32_t i)
{
  return &g_retired.items[(g_retired.head + i) & (g_retired.cap - 1)];
}

static void retire(Range r)
{
  if (g_retired.count == g_retired.cap) {
    uint32_t cap = g_retired.cap ? g_retired.cap * 2 : 64;
    Range *items = gl_alloc(cap * sizeof(Range));
    if (!items)
      return;
    for (uint32_t i = 0; i < g_retired.count; i++)
      items[i] = *retired(i);
    gl_free(g_retired.items);
    g_retired.items = items;
    g_retired.cap = cap;
    g_retired.head = 0;
  }
  g_retired.count++;
  *retired(g_retired.count - 1) = r;
}

static void reclaim(void)
{
  while (g_retired.count && gl_fence_done(retired(0)->fence)) {
    give(*retired(0));
    g_retired.head = (g_retired.head + 1) & (g_retired.cap - 1);
    g_retired.count--;
  }
}

/* An open batch can hold back older ranges that were freed after its own. */
static void reclaim_all(void)
{
  uint32_t keep = 0;
  for (uint32_t i = 0; i < g_retired.count; i++) {
    Range r = *retired(i);
    if (gl_fence_done(r.fence))
      give(r);
    else
      *retired(keep++) = r;
  }
  g_retired.count = keep;
}

static BOOL first_fit(uint64_t size, GlMem *mem)
{
  for (uint32_t i = 0; i < g_range_count; i++) {
    Range *r = &g_ranges[i];
    if (r->size < size)
      continue;
    *mem = (GlMem){.block = r->block, .offset = r->offset};
    r->offset += size;
    r->size -= size;
    if (!r->size) {
      memmove(r, r + 1, (g_range_count - i - 1) * sizeof(Range));
      g_range_count--;
    }
    return TRUE;
  }
  return FALSE;
}

/* size is a multiple of BIN_STEP. */
static BOOL take(uint64_t size, GlMem *mem)
{
  uint64_t bin = size / BIN_STEP - 1;
  if (bin < BINS && g_bins[bin].count) {
    const Range *r = &g_bins[bin].items[--g_bins[bin].count];
    *mem = (GlMem){.block = r->block, .offset = r->offset};
  }
  else if (!first_fit(size, mem)) {
    return FALSE;
  }
  mem->ptr = GlDev.block_base[mem->block] + mem->offset;
  mem->size = size;
  return TRUE;
}

static BOOL grow(uint64_t size)
{
    uint64_t block = 16u << 20;
    while (block < size)
        block <<= 1;
    if (block > MIME_GPU_MAX_BLOCK_SIZE)
        return FALSE;
    PVOID base = nullptr;
    ULONG index = 0;
    if (!NT_SUCCESS(NtGdiMimeGpuAddBlock((ULONG)block, &base, &index)) || index >= MIME_GPU_MAX_BLOCKS)
        return FALSE;
    GlDev.block_base[index] = base;
    GlDev.block_size[index] = block;
    if (index >= GlDev.block_count)
        GlDev.block_count = index + 1;
    heap_add_range(index, 0, block);
    return TRUE;
}

/* The most that small and large client arrays keep. */
static const uint64_t g_array_limits[2] = {8u << 20, 256u << 20};

static struct {
  const uint8_t *source;
  uint64_t size;
  uint32_t changes, rest;
  GlBuffer buffer;
} g_arrays[MIME_GPU_MAX_ATTRIBS];
static uint64_t g_array_bytes[2];

static BOOL large_array(uint64_t size)
{
  return size > g_array_limits[0] / 2;
}

static void trim_arrays(void)
{
  for (uint32_t i = 0; i < MIME_GPU_MAX_ATTRIBS; i++) {
    GlBuffer *b = &g_arrays[i].buffer;
    if (b->mem.size && gl_fence_done(b->last_use)) {
      gl_buffer_drop(b);
      g_array_bytes[large_array(b->mem.size)] -= b->mem.size;
      gl_heap_free(&b->mem, b->last_use);
    }
  }
}

static BOOL equal_vertices(const uint8_t *a, const uint8_t *b, size_t size)
{
  typedef uint32_t Vec __attribute__((vector_size(16), may_alias, aligned(1)));
  while (size >= 64) {
    const Vec *p = (const Vec *)a;
    const Vec *q = (const Vec *)b;
    Vec diff = (p[0] ^ q[0]) | (p[1] ^ q[1]) |
               (p[2] ^ q[2]) | (p[3] ^ q[3]);
    if (__builtin_reduce_or(diff != 0))
      return FALSE;
    size -= 64;
    a += 64;
    b += 64;
  }
  return !memcmp(a, b, size);
}

/* A client pointer can change between draws. Compare every byte, and
 * never stall an in-flight draw to cache an array. */
GlBuffer *gl_client_array(uint32_t slot, const uint8_t *src, uint64_t size)
{
  BOOL large = large_array(size);
  uint64_t limit = g_array_limits[large];
  if (!(GlDev.features & MIME_GPU_FEATURE_GEOMETRY_CACHE) ||
      !size || size > limit / 2)
    return nullptr;
  /* A constant attribute can come from a different stack slot each draw. */
  if (size > 16 &&
      (g_arrays[slot].source != src || g_arrays[slot].size != size)) {
    g_arrays[slot].source = src;
    g_arrays[slot].size = size;
    g_arrays[slot].changes = g_arrays[slot].rest = 0;
    return nullptr;
  }
  if (g_arrays[slot].rest) {
    g_arrays[slot].rest--;
    return nullptr;
  }

  GlBuffer *b = &g_arrays[slot].buffer;
  if (b->mem.ptr && b->size == size) {
    if (equal_vertices(b->mem.ptr, src, size)) {
      g_arrays[slot].changes = 0;
      return b;
    }
    /* A large one that keeps changing is compared less and less. */
    if (large) {
      g_arrays[slot].rest = 1u << g_arrays[slot].changes;
      if (g_arrays[slot].changes < 6)
        g_arrays[slot].changes++;
    }
  }
  if (b->mem.ptr && !gl_fence_done(b->last_use))
    return nullptr;

  if (b->mem.size < size) {
    uint64_t bytes = (size + 255) & ~255ull;
    if (b->mem.size)
      g_array_bytes[large_array(b->mem.size)] -= b->mem.size;
    gl_heap_free(&b->mem, b->last_use);
    if (g_array_bytes[large] + bytes > limit)
      trim_arrays();
    if (g_array_bytes[large] + bytes > limit)
      return nullptr;
    if (!take(bytes, &b->mem) &&
        !(large && grow(bytes) && take(bytes, &b->mem)))
      return nullptr;
    g_array_bytes[large] += bytes;
  }

  gl_buffer_drop(b);
  b->batches = 0;
  b->usage = GL_STATIC_DRAW;
  b->size = size;
  gl_copy_bytes(b->mem.ptr, src, (SIZE_T)size, PIXEL_COPY, UNCACHED_HEAP);
  return b;
}

BOOL gl_heap_alloc(uint64_t size, GlMem *mem)
{
  if (!GlDev.open || size > MIME_GPU_MAX_BLOCK_SIZE)
    return FALSE;
  size = (size + 255) & ~255ull;
  if (!size)
    size = 256;
  gl_device_lock();
  reclaim();
  BOOL ok = take(size, mem);
  if (!ok) {
    trim_arrays();
    reclaim_all();
    empty_bins();
    ok = take(size, mem);
  }
  if (!ok && g_retired.count) {
    /* A nested allocation can belong to an unfinished draw. */
    gl_wait(GlDev.lock.Depth == 1 ? gl_fence() : GlDev.fence);
    reclaim_all();
    empty_bins();
    ok = take(size, mem);
  }
  if (!ok && grow(size))
    ok = take(size, mem);
  gl_device_unlock();
  return ok;
}

void gl_heap_free(GlMem *mem, uint64_t fence)
{
  if (!mem->size)
    return;
  gl_device_lock();
  uint64_t size = (mem->size + 255) & ~255ull;
  Range r = {mem->block, mem->offset, size, fence};
  if (gl_fence_done(fence))
    give(r);
  else
    retire(r);
  gl_device_unlock();
  memset(mem, 0, sizeof(*mem));
}

/* ---------------------------------------------------------------- caches */

/* state objects by content: pipelines, depth stencil states and samplers. */
typedef struct CacheEntry {
    uint64_t hash;
    uint32_t id;
    uint32_t size;
    void *key;
} CacheEntry;

static struct {
    CacheEntry *entries;
    uint32_t count, cap; /* cap is a power of two. */
} g_cache[ID_KINDS];

uint64_t gl_cache_lookup(int kind, const void *key, SIZE_T size, BOOL *created)
{
    uint64_t h = gl_hash(key, size, (uint64_t)kind);
    *created = FALSE;
    gl_device_lock();
    if (g_cache[kind].count * 2 >= g_cache[kind].cap) {
        uint32_t cap = g_cache[kind].cap ? g_cache[kind].cap * 2 : 256;
        CacheEntry *e = gl_alloc(cap * sizeof(CacheEntry));
        for (uint32_t i = 0; e && i < g_cache[kind].cap; i++) {
            CacheEntry *o = &g_cache[kind].entries[i];
            if (!o->id)
                continue;
            uint32_t j = (uint32_t)o->hash & (cap - 1);
            while (e[j].id)
                j = (j + 1) & (cap - 1);
            e[j] = *o;
        }
        if (e) {
            gl_free(g_cache[kind].entries);
            g_cache[kind].entries = e;
            g_cache[kind].cap = cap;
        }
    }
    uint32_t j = (uint32_t)h & (g_cache[kind].cap - 1);
    for (;;) {
        CacheEntry *e = &g_cache[kind].entries[j];
        if (!e->id) {
            e->hash = h;
            e->size = (uint32_t)size;
            e->key = gl_alloc(size);
            if (e->key)
                memcpy(e->key, key, size);
            e->id = gl_new_id(kind);
            g_cache[kind].count++;
            *created = TRUE;
            gl_device_unlock();
            return e->id;
        }
        if (e->hash == h && e->size == size && e->key && !memcmp(e->key, key, size)) {
            gl_device_unlock();
            return e->id;
        }
        j = (j + 1) & (g_cache[kind].cap - 1);
    }
}
