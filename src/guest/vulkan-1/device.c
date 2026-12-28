/*
 * devices and the objects the wire describes by hand: queues, memory, command
 * buffers and their streams, submission, synchronization, descriptor sets and
 * query results.
 */
#include "mvk_guest.h"

/* ------------------------------------------------------------------ guest side maps */

/* maps wire ids to guest records, for objects the guest keeps state about. */
typedef struct MapEntry {
    uint64_t id;
    void *value;
} MapEntry;

typedef struct Map {
    SRWLOCK lock;
    MapEntry *entries;
    size_t size, used;
} Map;

static uint64_t mix(uint64_t v)
{
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdull;
    return v ^ (v >> 33);
}

static void map_put_locked(Map *m, uint64_t id, void *value);

static void map_grow(Map *m)
{
    size_t old = m->size;
    MapEntry *prev = m->entries;
    m->size = old ? old * 2 : 256;
    m->entries = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, m->size * sizeof(MapEntry));
    m->used = 0;
    for (size_t i = 0; i < old; i++)
        if (prev[i].id && prev[i].value)
            map_put_locked(m, prev[i].id, prev[i].value);
    if (prev)
        HeapFree(GetProcessHeap(), 0, prev);
}

static void map_put_locked(Map *m, uint64_t id, void *value)
{
    if ((m->used + 1) * 2 > m->size)
        map_grow(m);
    size_t mask = m->size - 1;
    for (size_t i = mix(id) & mask;; i = (i + 1) & mask) {
        if (!m->entries[i].id || m->entries[i].id == id) {
            if (!m->entries[i].id)
                m->used++;
            m->entries[i].id = id;
            m->entries[i].value = value;
            return;
        }
    }
}

static void map_put(Map *m, uint64_t id, void *value)
{
    AcquireSRWLockExclusive(&m->lock);
    map_put_locked(m, id, value);
    ReleaseSRWLockExclusive(&m->lock);
}

static void *map_get(Map *m, uint64_t id)
{
    void *v = nullptr;
    AcquireSRWLockShared(&m->lock);
    if (m->size) {
        size_t mask = m->size - 1;
        for (size_t i = mix(id) & mask; m->entries[i].id; i = (i + 1) & mask)
            if (m->entries[i].id == id) {
                v = m->entries[i].value;
                break;
            }
    }
    ReleaseSRWLockShared(&m->lock);
    return v;
}

/* removal keeps the slot so probe chains stay whole; a later put reuses it. */
static void *map_take(Map *m, uint64_t id)
{
    void *v = nullptr;
    AcquireSRWLockExclusive(&m->lock);
    if (m->size) {
        size_t mask = m->size - 1;
        for (size_t i = mix(id) & mask; m->entries[i].id; i = (i + 1) & mask)
            if (m->entries[i].id == id) {
                v = m->entries[i].value;
                m->entries[i].value = nullptr;
                break;
            }
    }
    ReleaseSRWLockExclusive(&m->lock);
    return v;
}

static void *zalloc(size_t n)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n);
}

static void zfree(void *p)
{
    if (p)
        HeapFree(GetProcessHeap(), 0, p);
}

/* ------------------------------------------------------------------ devices and queues */

VkResult mvk_device_extensions(VkPhysicalDevice physical, VkExtensionProperties **list, uint32_t *count);

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
                                              const VkAllocationCallbacks *allocator, VkDevice *out)
{
    VkExtensionProperties *list;
    uint32_t n;
    VkResult r = mvk_device_extensions(physical, &list, &n);
    if (r != VK_SUCCESS)
        return r;
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++) {
        BOOL found = FALSE;
        for (uint32_t j = 0; j < n && !found; j++)
            found = !strcmp(list[j].extensionName, info->ppEnabledExtensionNames[i]);
        if (!found)
            return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    VkDevice device = zalloc(sizeof(*device));
    if (!device)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    device->obj.loader_magic = MVK_LOADER_MAGIC;
    device->obj.id = mvk_new_id();
    device->physical = physical;
    MvkEncoder *e = mvk_call_begin(MVK_OP_CREATE_DEVICE);
    mvk_put_u64(e, physical->obj.id);
    mvk_put_u64(e, device->obj.id);
    mvk_put_VkDeviceCreateInfo(e, info);
    uint32_t queues = 0;
    for (uint32_t i = 0; i < info->queueCreateInfoCount; i++)
        queues += info->pQueueCreateInfos[i].queueCount;
    mvk_put_u32(e, queues);
    for (uint32_t i = 0; i < info->queueCreateInfoCount; i++) {
        const VkDeviceQueueCreateInfo *q = &info->pQueueCreateInfos[i];
        for (uint32_t k = 0; k < q->queueCount; k++) {
            struct VkQueue_T *queue = zalloc(sizeof(*queue));
            if (!queue)
                continue;
            queue->obj.loader_magic = MVK_LOADER_MAGIC;
            queue->obj.id = mvk_new_id();
            queue->device = device;
            queue->family = q->queueFamilyIndex;
            queue->index = k;
            queue->flags = q->flags;
            queue->next = device->queues;
            device->queues = queue;
            mvk_put_u32(e, q->queueFamilyIndex);
            mvk_put_u32(e, k);
            mvk_put_u64(e, queue->obj.id);
        }
    }
    MvkDecoder *d = mvk_call_wait(e);
    r = d ? (VkResult)mvk_get_u32(d) : VK_ERROR_INITIALIZATION_FAILED;
    mvk_call_done(d);
    if (r != VK_SUCCESS) {
        while (device->queues) {
            struct VkQueue_T *q = device->queues;
            device->queues = q->next;
            zfree(q);
        }
        zfree(device);
        return r;
    }
    *out = device;
    return VK_SUCCESS;
}

static void free_device_cache(MvkDeviceCache *c);

VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice device, const VkAllocationCallbacks *allocator)
{
    if (!device)
        return;
    for (struct VkQueue_T *q = device->queues; q; q = q->next)
        if (q->fence_state > 0)
            vkDestroySemaphore(device, (VkSemaphore)q->fence_timeline, nullptr);
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_DESTROY_DEVICE);
    mvk_put_u64(e, device->obj.id);
    mvk_call_end(e);
    while (device->queues) {
        struct VkQueue_T *q = device->queues;
        device->queues = q->next;
        zfree(q);
    }
    free_device_cache(device->cache);
    zfree(device);
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue *out)
{
    *out = nullptr;
    for (struct VkQueue_T *q = device->queues; q; q = q->next)
        if (q->family == family && q->index == index && !q->flags) {
            *out = q;
            return;
        }
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2 *info, VkQueue *out)
{
    *out = nullptr;
    for (struct VkQueue_T *q = device->queues; q; q = q->next)
        if (q->family == info->queueFamilyIndex && q->index == info->queueIndex && q->flags == info->flags) {
            *out = q;
            return;
        }
}

/* ------------------------------------------------------------------ memory */

typedef struct Memory {
    void *base;      /* guest ram the host imported or video memory, NULL when the guest cannot map it. */
    VkDeviceSize size;
    BOOL vram;
    ULONG64 pa;
} Memory;

static Map g_memory;

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo *info,
                                                const VkAllocationCallbacks *allocator, VkDeviceMemory *out)
{
    VkPhysicalDevice physical = device->physical;
    if (info->memoryTypeIndex >= physical->memory.memoryTypeCount)
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkMemoryPropertyFlags flags = physical->memory.memoryTypes[info->memoryTypeIndex].propertyFlags;
    Memory *m = zalloc(sizeof(*m));
    if (!m)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    m->size = info->allocationSize;
    ULONG64 pa = 0;
    VkDeviceSize span = 0;
    if (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
        /* fresh kernel pages come zeroed, and d3d12 relies on that for its buffers. */
        span = (info->allocationSize + 0xFFFF) & ~(VkDeviceSize)0xFFFF;
        m->vram = (physical->vram_types >> info->memoryTypeIndex) & 1;
        m->base = (SIZE_T)span == span
          ? mvk_block_alloc((SIZE_T)span | (m->vram ? MVK_BLOCK_VRAM : 0), &pa) : nullptr;
        if (!m->base) {
            VkResult failed = m->vram ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_ERROR_OUT_OF_HOST_MEMORY;
            zfree(m);
            return failed;
        }
    }
    m->pa = pa;
    uint64_t id = mvk_new_id();
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_ALLOCATE_MEMORY);
    mvk_put_u64(e, id);
    mvk_put_VkMemoryAllocateInfo(e, info);
    mvk_put_u64(e, pa);
    mvk_put_u64(e, span);
    MvkDecoder *d = mvk_call_wait(e);
    VkResult r = d ? (VkResult)mvk_get_u32(d) : VK_ERROR_DEVICE_LOST;
    mvk_call_done(d);
    if (r != VK_SUCCESS) {
        if (m->base)
            mvk_block_free(m->base);
        zfree(m);
        mvk_free_id(id);
        return r;
    }
    map_put(&g_memory, id, m);
    mvk_memory_changed();
    *out = (VkDeviceMemory)id;
    return VK_SUCCESS;
}

/* imported from another process's device, so the guest cannot map it. */
VkResult mvk_memory_imported(VkDeviceMemory memory, VkDeviceSize size)
{
    Memory *m = zalloc(sizeof(*m));
    if (!m)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    m->size = size;
    map_put(&g_memory, (uint64_t)memory, m);
    mvk_memory_changed();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *allocator)
{
    if (!memory)
        return;
    Memory *m = map_take(&g_memory, (uint64_t)memory);
    /* no access may be left when the host takes the memory away. */
    if (m && m->vram)
        mvk_block_free(m->base);
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_FREE_MEMORY);
    mvk_put_u64(e, (uint64_t)memory);
    mvk_call_end(e);
    mvk_memory_changed();
    /* the ram is released once the host freed its import. */
    if (m && m->base && !m->vram)
        mvk_block_free_after(m->base, mvk_last_serial());
    zfree(m);
    mvk_free_id((uint64_t)memory);
}

VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset,
                                           VkDeviceSize size, VkMemoryMapFlags flags, void **data)
{
    Memory *m = map_get(&g_memory, (uint64_t)memory);
    if (!m || !m->base) {
        *data = nullptr;
        return VK_ERROR_MEMORY_MAP_FAILED;
    }
    *data = (uint8_t *)m->base + offset;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory2(VkDevice device, const VkMemoryMapInfo *info, void **data)
{
    return vkMapMemory(device, info->memory, info->offset, info->size, info->flags, data);
}

VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice device, VkDeviceMemory memory)
{
}

VKAPI_ATTR VkResult VKAPI_CALL vkUnmapMemory2(VkDevice device, const VkMemoryUnmapInfo *info)
{
    return VK_SUCCESS;
}

/* guest and host share the same ram, so there is nothing to flush or invalidate. */
VKAPI_ATTR VkResult VKAPI_CALL vkFlushMappedMemoryRanges(VkDevice device, uint32_t count,
                                                         const VkMappedMemoryRange *ranges)
{
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkInvalidateMappedMemoryRanges(VkDevice device, uint32_t count,
                                                              const VkMappedMemoryRange *ranges)
{
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceMemoryCommitment(VkDevice device, VkDeviceMemory memory, VkDeviceSize *bytes)
{
    Memory *m = map_get(&g_memory, (uint64_t)memory);
    *bytes = m ? m->size : 0;
}

/* ------------------------------------------------------------------ command buffer streams */

#define STREAM_BLOCK (4u << 20)

typedef struct Chunk {
  struct Chunk *next;
  MvkStreamChunk *memory;
  uint64_t pa;
  uint64_t serial;
} Chunk;

typedef struct MvkCommandPool {
  VkCommandBuffer buffers;
  volatile LONG active;
  int beside; /* its last one was recorded while others were. */
} MvkCommandPool;

static volatile LONG g_active_pools;
static SRWLOCK g_chunk_lock = SRWLOCK_INIT;
static Chunk *g_free_chunks, *g_pending_chunks;

static void cmd_mark_active(VkCommandBuffer buffer)
{
  if (buffer->active)
    return;
  buffer->active = 1;
  MvkCommandPool *p = buffer->pool;
  if (p && InterlockedIncrement(&p->active) == 1)
    InterlockedIncrement(&g_active_pools);
}

static LONG cmd_clear_active(VkCommandBuffer buffer)
{
  if (!buffer->active)
    return __atomic_load_n(&g_active_pools, __ATOMIC_RELAXED);
  buffer->active = 0;
  MvkCommandPool *p = buffer->pool;
  if (p) {
    if (InterlockedDecrement(&p->active) == 0)
      return InterlockedDecrement(&g_active_pools);
    LONG pools = __atomic_load_n(&g_active_pools, __ATOMIC_RELAXED);
    return pools > 0 ? pools - 1 : 0;
  }
  return __atomic_load_n(&g_active_pools, __ATOMIC_RELAXED);
}

static Chunk *chunk_alloc(void)
{
  AcquireSRWLockExclusive(&g_chunk_lock);
  if (!g_free_chunks && g_pending_chunks) {
    uint64_t done = mvk_done_serial();
    for (Chunk **link = &g_pending_chunks; *link;) {
      Chunk *c = *link;
      if (mvk_stream_ready(c->serial, done)) {
        *link = c->next;
        c->next = g_free_chunks;
        g_free_chunks = c;
      }
      else {
        link = &c->next;
      }
    }
  }

  if (!g_free_chunks) {
    ULONG64 pa;
    uint8_t *block = mvk_block_alloc(STREAM_BLOCK, &pa);
    for (uint32_t i = 0; block && i < STREAM_BLOCK / MVK_STREAM_CHUNK; i++) {
      Chunk *c = zalloc(sizeof(*c));
      if (!c)
        break;
      size_t off = (size_t)i * MVK_STREAM_CHUNK;
      c->memory = (MvkStreamChunk *)(block + off);
      c->pa = pa + off;
      c->next = g_free_chunks;
      g_free_chunks = c;
    }
  }

  Chunk *c = g_free_chunks;
  if (c) {
    g_free_chunks = c->next;
    c->next = nullptr;
  }
  ReleaseSRWLockExclusive(&g_chunk_lock);
  return c;
}

static MvkStreamChunk *stream_use(VkCommandBuffer buffer, Chunk *chunk)
{
  *chunk->memory = (MvkStreamChunk){};
  buffer->last_update = nullptr;
  buffer->last_push = nullptr;
  buffer->cur = chunk;
  buffer->cur_chunk = chunk->memory;
  return chunk->memory;
}

static uint64_t record_commands(VkCommandBuffer buffer, uint64_t flags);

static void retire_chunks(Chunk *head, Chunk *tail, uint64_t serial)
{
  if (serial) {
    for (Chunk *c = head; ; c = c->next) {
      c->serial = serial;
      if (c == tail)
        break;
    }
  }

  Chunk **list = serial ? &g_pending_chunks : &g_free_chunks;
  AcquireSRWLockExclusive(&g_chunk_lock);
  tail->next = *list;
  *list = head;
  ReleaseSRWLockExclusive(&g_chunk_lock);
}

/* Reuse a completed chain in place. Only the host's readers can delay it. */
static void stream_reset(VkCommandBuffer buffer, BOOL release)
{
  uint64_t serial = buffer->read_serial;
  buffer->read_serial = 0;
  buffer->continuing = FALSE;
  buffer->bytes = 0;
  buffer->last_update = nullptr;
  buffer->last_push = nullptr;
  buffer->bound_pipeline[0] = 0;
  buffer->bound_pipeline[1] = 0;
  buffer->has_index = 0;
  buffer->has_viewport = 0;
  buffer->has_scissor = 0;
  buffer->vb_valid = 0;
  if (!buffer->first)
    return;

  BOOL ready = !serial || mvk_stream_ready(serial, mvk_done_serial());
  if (!release && ready) {
    stream_use(buffer, buffer->first);
    return;
  }

  retire_chunks(buffer->first, buffer->last, ready ? 0 : serial);
  buffer->first = buffer->cur = buffer->last = nullptr;
  buffer->cur_chunk = nullptr;
}

/* A single recorder hands its first commands over as soon as the host has
 * nothing left to do, then in batches of twice the size. */
#define FIRST_BATCH 4096u

static BOOL sends_batch(VkCommandBuffer buffer, BOOL parallel, BOOL full)
{
  if (buffer->secondary || !mvk_can_segment() ||
      (buffer->cur_chunk->flags & MVK_CHUNK_SPANNED))
    return FALSE;
  if (buffer->bytes < buffer->batch)
    return FALSE;
  /* The host goes on with each of them on a thread of its own. */
  if (parallel)
    return full || buffer->batch < MVK_STREAM_CHUNK / 2;
  return full || mvk_done_serial() >= mvk_last_serial() ||
    (!buffer->continuing && buffer->bytes >= MVK_STREAM_CHUNK / 2);
}

MvkStreamChunk *mvk_cmd_next(VkCommandBuffer buffer, uint32_t size)
{
  cmd_mark_active(buffer);
  Chunk *cur = buffer->cur;
  MvkCommandPool *pool = buffer->pool;
  if (__atomic_load_n(&g_active_pools, __ATOMIC_RELAXED) > 1)
    buffer->beside = 1;
  BOOL parallel = buffer->beside || (pool && pool->beside);
  BOOL send = FALSE;
  if (cur) {
    const uint32_t cap = MVK_STREAM_CHUNK - sizeof(MvkStreamChunk);
    uint32_t used = cur->memory->used;
    BOOL full = used > cap - size;
    send = sends_batch(buffer, parallel, full);
    if (!send && !full) {
      uint32_t next = used + size + FIRST_BATCH;
      buffer->chunk_limit = next < cap ? next : cap;
      return cur->memory;
    }
  }

  Chunk *next = cur ? cur->next : nullptr;
  if (!next) {
    next = chunk_alloc();
    if (!next) {
      buffer->failed = 1;
      return nullptr;
    }
    if (cur)
      cur->next = next;
    else
      buffer->first = next;
    buffer->last = next;
  }

  if (cur) {
    if (send) {
      uint64_t flags = MVK_RECORD_MORE_BIT;
      if (parallel)
        flags |= MVK_RECORD_PARALLEL_BIT;
      uint64_t serial = record_commands(buffer, flags);
      if (!serial) {
        buffer->failed = 1;
        return nullptr;
      }
      retire_chunks(buffer->first, cur, serial);
      buffer->first = next;
      buffer->bytes = 0;
      buffer->continuing = TRUE;
      if (buffer->batch < MVK_STREAM_CHUNK / 2)
        buffer->batch *= 2;
    }
    else {
      cur->memory->next_pa = next->pa;
    }
  }
  buffer->chunk_limit = FIRST_BATCH;
  return stream_use(buffer, next);
}

static void stream_append(VkCommandBuffer buffer, const uint8_t *data,
                          size_t size)
{
  const size_t cap = MVK_STREAM_CHUNK - sizeof(MvkStreamChunk);
  BOOL spans = size > cap;
  MvkStreamChunk *mem = buffer->cur_chunk;
  while (size) {
    size_t room = cap - mem->used;
    if (!room || (!spans && room < size)) {
      mem = mvk_cmd_next(buffer, cap);
      if (!mem)
        return;
      room = cap;
    }
    if (spans)
      mem->flags |= MVK_CHUNK_SPANNED;
    size_t take = size < room ? size : room;
    memcpy((uint8_t *)(mem + 1) + mem->used, data, take);
    mem->used += (uint32_t)take;
    buffer->bytes += take;
    data += take;
    size -= take;
  }
}

static int cmd_grow(MvkEncoder *e, size_t n)
{
  VkCommandBuffer buffer = e->owner;
  size_t used = (size_t)(e->p - e->start);
  size_t want = buffer->scratch_size ? buffer->scratch_size : 4096;
  if (used > SIZE_MAX - 64 || n > SIZE_MAX - 64 - used)
    return 0;
  while (want < used + n + 64) {
    if (want > SIZE_MAX / 2)
      return 0;
    want *= 2;
  }

  uint8_t *scratch = HeapAlloc(GetProcessHeap(), 0, want);
  if (!scratch)
    return 0;
  memcpy(scratch, e->start, used);
  zfree(buffer->scratch);
  buffer->scratch = scratch;
  buffer->scratch_size = want;
  e->start = scratch;
  e->p = scratch + used;
  e->end = scratch + want;
  return 1;
}

/* A command that crosses a chunk boundary continues in scratch memory. */
int mvk_cmd_spill(MvkEncoder *e, size_t n)
{
  VkCommandBuffer buffer = e->owner;
  size_t used = (size_t)(e->p - e->start);
  e->grow = cmd_grow;
  if (buffer->scratch_size < used || buffer->scratch_size - used < n)
    return cmd_grow(e, n);

  memcpy(buffer->scratch, e->start, used);
  e->start = buffer->scratch;
  e->p = buffer->scratch + used;
  e->end = buffer->scratch + buffer->scratch_size;
  return 1;
}

void mvk_cmd_end_slow(VkCommandBuffer buffer, MvkEncoder *e)
{
  mvk_align(e, 8);
  if (e->overflow || (size_t)(e->p - e->start) > MVK_STREAM_MAX) {
    buffer->failed = 1;
    return;
  }
  MvkStreamCommand *h = (MvkStreamCommand *)e->start;
  h->size = (uint32_t)(e->p - e->start);
  stream_append(buffer, e->start, h->size);
}

/* ------------------------------------------------------------------ command pools and buffers */

static Map g_pools;

/* Recording threads only need space for a reset or a begin info. */
typedef union CommandCall {
  MvkCallHeader header;
  uint8_t bytes[64 + MVK_BEGIN_MAX];
} CommandCall;

static MvkEncoder command_call(CommandCall *call, VkDevice device, uint32_t op)
{
  call->header.op = op;
  call->header.device = (uint32_t)device->obj.id;
  return (MvkEncoder){
    call->bytes, call->bytes + sizeof(call->header), call->bytes + sizeof(*call)
  };
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo *info,
                                                   const VkAllocationCallbacks *allocator, VkCommandPool *pool)
{
    MvkCommandPool *p = zalloc(sizeof(*p));
    if (!p)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkResult r = mvk_raw_vkCreateCommandPool(device, info, allocator, pool);
    if (r != VK_SUCCESS) {
        zfree(p);
        return r;
    }
    map_put(&g_pools, (uint64_t)*pool, p);
    return VK_SUCCESS;
}

static void forget_buffer(VkCommandBuffer buffer)
{
  cmd_clear_active(buffer);
  buffer->recording = 0;
  stream_reset(buffer, TRUE);
  zfree(buffer->scratch);
  mvk_free_id(buffer->obj.id);
  zfree(buffer);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice device, VkCommandPool pool,
                                                const VkAllocationCallbacks *allocator)
{
    if (!pool)
        return;
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_DESTROY_COMMAND_POOL);
    mvk_put_u64(e, (uint64_t)pool);
    mvk_call_end(e);
    MvkCommandPool *p = map_take(&g_pools, (uint64_t)pool);
    while (p && p->buffers) {
        VkCommandBuffer b = p->buffers;
        p->buffers = b->pool_next;
        forget_buffer(b);
    }
    zfree(p);
    mvk_free_id((uint64_t)pool);
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandPool(
  VkDevice device, VkCommandPool pool, VkCommandPoolResetFlags flags
)
{
  MvkCommandPool *p = map_get(&g_pools, (uint64_t)pool);
  VkCommandBuffer first = p ? p->buffers : nullptr;
  BOOL release = (flags & VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT) ||
                 (first && first->pool_next);
  for (VkCommandBuffer b = first; b; b = b->pool_next) {
    stream_reset(b, release);
    cmd_clear_active(b);
    b->recording = 0;
  }

  CommandCall call;
  MvkEncoder e = command_call(&call, device, MVK_OP_RESET_COMMAND_POOL);
  mvk_put_u64(&e, (uint64_t)pool);
  mvk_put_u32(&e, flags);
  return mvk_call_end(&e) ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo *info,
                                                        VkCommandBuffer *out)
{
    MvkCommandPool *p = map_get(&g_pools, (uint64_t)info->commandPool);
    for (uint32_t i = 0; i < info->commandBufferCount; i++) {
        VkCommandBuffer b = zalloc(sizeof(*b));
        if (!b) {
            for (uint32_t k = 0; k < i; k++)
                forget_buffer(out[k]);
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        b->obj.loader_magic = MVK_LOADER_MAGIC;
        b->obj.id = mvk_new_id();
        b->device = device;
        b->pool = p;
        b->secondary = info->level == VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        out[i] = b;
    }
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_ALLOCATE_COMMAND_BUFFERS);
    mvk_put_VkCommandBufferAllocateInfo(e, info);
    for (uint32_t i = 0; i < info->commandBufferCount; i++)
        mvk_put_u64(e, out[i]->obj.id);
    mvk_call_end(e);
    for (uint32_t i = 0; p && i < info->commandBufferCount; i++) {
        out[i]->pool_next = p->buffers;
        p->buffers = out[i];
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkFreeCommandBuffers(VkDevice device, VkCommandPool pool, uint32_t count,
                                                const VkCommandBuffer *buffers)
{
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_FREE_COMMAND_BUFFERS);
    mvk_put_u64(e, (uint64_t)pool);
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; i++)
        n += buffers[i] != nullptr;
    mvk_put_u32(e, n);
    for (uint32_t i = 0; i < count; i++)
        if (buffers[i])
            mvk_put_u64(e, buffers[i]->obj.id);
    mvk_call_end(e);
    MvkCommandPool *p = map_get(&g_pools, (uint64_t)pool);
    for (uint32_t i = 0; i < count; i++) {
        VkCommandBuffer b = buffers[i];
        if (!b)
            continue;
        for (VkCommandBuffer *link = p ? &p->buffers : nullptr; link && *link; link = &(*link)->pool_next)
            if (*link == b) {
                *link = b->pool_next;
                break;
            }
        forget_buffer(b);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(
  VkCommandBuffer buffer, const VkCommandBufferBeginInfo *info
)
{
  cmd_clear_active(buffer);
  stream_reset(buffer, FALSE);
  buffer->failed = 0;
  buffer->beside = 0;
  buffer->chunk_limit = buffer->batch = FIRST_BATCH;

  /* the caller's structures are gone by the time the commands are sent. */
  VkCommandBufferBeginInfo begin = *info;
  begin.pNext = nullptr;
  if (!buffer->secondary)
    begin.pInheritanceInfo = nullptr;
  MvkEncoder e = {
    buffer->begin, buffer->begin, buffer->begin + sizeof(buffer->begin)
  };
  mvk_put_VkCommandBufferBeginInfo(&e, &begin);
  if (e.overflow)
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  buffer->begin_size = (uint32_t)(e.p - e.start);
  buffer->recording = 1;
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer buffer)
{
  LONG others = cmd_clear_active(buffer);
  buffer->recording = 0;
  if (buffer->failed || buffer->bytes > MVK_STREAM_MAX) {
    if (buffer->continuing) {
      buffer->bytes = 0;
      buffer->read_serial = record_commands(buffer, MVK_RECORD_ABORT_BIT);
      buffer->continuing = FALSE;
    }
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }

  if (buffer->pool)
    buffer->pool->beside = buffer->beside || others > 0;
  uint64_t flags = others > 0 ? MVK_RECORD_PARALLEL_BIT : 0;
  buffer->read_serial = record_commands(buffer, flags);
  return buffer->read_serial ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
}

static uint64_t record_commands(VkCommandBuffer buffer, uint64_t flags)
{
  if (buffer->continuing)
    flags |= MVK_RECORD_CONTINUE_BIT;
  uint64_t pa = (flags & MVK_RECORD_ABORT_BIT) || !buffer->first
    ? 0 : buffer->first->pa;
  CommandCall call;
  MvkEncoder e = command_call(&call, buffer->device, MVK_OP_RECORD);
  mvk_put_u64(&e, buffer->obj.id);
  mvk_put_bytes(&e, buffer->begin, buffer->begin_size);
  mvk_put_u64(&e, pa);
  mvk_put_u64(&e, buffer->bytes | flags);
  return mvk_call_end(&e);
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandBuffer(
  VkCommandBuffer buffer, VkCommandBufferResetFlags flags
)
{
  stream_reset(buffer, flags & VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT);
  cmd_clear_active(buffer);
  buffer->recording = 0;

  CommandCall call;
  MvkEncoder e = command_call(
    &call, buffer->device, MVK_OP_RESET_COMMAND_BUFFER
  );
  mvk_put_u64(&e, buffer->obj.id);
  mvk_put_u32(&e, flags);
  return mvk_call_end(&e) ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
}

/* ------------------------------------------------------------------ submission */

static BOOL fence_timeline(VkQueue queue);
static void fence_submitted(VkFence fence, VkQueue queue, uint64_t value);

/*
 * a fenced submit also signals the queue's timeline semaphore in a last batch of its own, with the next value. its
 * mirror then answers for the fence, see vkWaitForFences. protected batches are left alone.
 */
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo *submits, VkFence fence)
{
    BOOL tracked = fence != VK_NULL_HANDLE;
    for (uint32_t i = 0; i < count && tracked; i++)
        for (const VkBaseInStructure *p = submits[i].pNext; p; p = p->pNext)
            if (p->sType == VK_STRUCTURE_TYPE_PROTECTED_SUBMIT_INFO && ((const VkProtectedSubmitInfo *)p)->protectedSubmit)
                tracked = FALSE;
    tracked = tracked && fence_timeline(queue);
    uint64_t value = tracked ? queue->fence_value + 1 : 0;
    const VkTimelineSemaphoreSubmitInfo *orig_ts = nullptr;
    BOOL merge = tracked && count > 0 &&
                 submits[count - 1].signalSemaphoreCount < 16u &&
                 (!submits[count - 1].signalSemaphoreCount ||
                  submits[count - 1].pSignalSemaphores != nullptr);
    if (merge) {
      const VkSubmitInfo *last = &submits[count - 1];
      for (const VkBaseInStructure *p = last->pNext; p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) {
          if (p != (const VkBaseInStructure *)last->pNext)
            merge = FALSE;
          else
            orig_ts = (const VkTimelineSemaphoreSubmitInfo *)p;
        }
        else if (p->sType == VK_STRUCTURE_TYPE_DEVICE_GROUP_SUBMIT_INFO) {
          merge = FALSE;
        }
      }
      if (orig_ts) {
        if (orig_ts->signalSemaphoreValueCount > last->signalSemaphoreCount)
          merge = FALSE;
      }
      else if (last->waitSemaphoreCount > 16u) {
        merge = FALSE;
      }
    }
    MvkEncoder *e = mvk_device_begin(queue->device, MVK_OP_QUEUE_SUBMIT);
    mvk_put_u64(e, queue->obj.id);
    mvk_put_u32(e, count + (tracked && !merge ? 1 : 0));
    uint32_t plain = merge ? count - 1 : count;
    for (uint32_t i = 0; i < plain; i++)
        mvk_put_VkSubmitInfo(e, &submits[i]);
    if (merge) {
        const VkSubmitInfo *last = &submits[count - 1];
        VkSemaphore sigs[17];
        uint64_t wait_vals[16];
        uint64_t sig_vals[17];
        uint32_t orig_sig = orig_ts && orig_ts->pSignalSemaphoreValues
          ? orig_ts->signalSemaphoreValueCount : 0;
        for (uint32_t i = 0; i < last->signalSemaphoreCount; i++) {
            sigs[i] = last->pSignalSemaphores[i];
            sig_vals[i] = i < orig_sig ? orig_ts->pSignalSemaphoreValues[i] : 0;
        }
        sigs[last->signalSemaphoreCount] = (VkSemaphore)queue->fence_timeline;
        sig_vals[last->signalSemaphoreCount] = value;
        VkTimelineSemaphoreSubmitInfo ts;
        if (orig_ts) {
          ts = (VkTimelineSemaphoreSubmitInfo){
            VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, orig_ts->pNext,
            orig_ts->waitSemaphoreValueCount, orig_ts->pWaitSemaphoreValues,
            last->signalSemaphoreCount + 1, sig_vals
          };
        }
        else {
          for (uint32_t i = 0; i < last->waitSemaphoreCount; i++)
            wait_vals[i] = 0;
          ts = (VkTimelineSemaphoreSubmitInfo){
            VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, last->pNext,
            last->waitSemaphoreCount,
            last->waitSemaphoreCount ? wait_vals : nullptr,
            last->signalSemaphoreCount + 1, sig_vals
          };
        }
        VkSubmitInfo combined = *last;
        combined.pNext = &ts;
        combined.signalSemaphoreCount = last->signalSemaphoreCount + 1;
        combined.pSignalSemaphores = sigs;
        mvk_put_VkSubmitInfo(e, &combined);
    }
    else if (tracked) {
        VkSemaphore timeline = (VkSemaphore)queue->fence_timeline;
        VkTimelineSemaphoreSubmitInfo values = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, nullptr, 0, nullptr, 1,
                                                &value};
        VkSubmitInfo signal = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &values, 0, nullptr, nullptr, 0, nullptr, 1, &timeline};
        mvk_put_VkSubmitInfo(e, &signal);
    }
    mvk_put_u64(e, tracked ? 0 : (uint64_t)fence);
    mvk_call_end(e);
    if (tracked)
        fence_submitted(fence, queue, value);
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue queue, uint32_t count, const VkSubmitInfo2 *submits,
                                              VkFence fence)
{
    BOOL tracked = fence != VK_NULL_HANDLE;
    for (uint32_t i = 0; i < count && tracked; i++)
        if (submits[i].flags & VK_SUBMIT_PROTECTED_BIT)
            tracked = FALSE;
    tracked = tracked && fence_timeline(queue);
    uint64_t value = tracked ? queue->fence_value + 1 : 0;
    BOOL merge = tracked && count > 0 && submits[count - 1].signalSemaphoreInfoCount < 16u;
    MvkEncoder *e = mvk_device_begin(queue->device, MVK_OP_QUEUE_SUBMIT2);
    mvk_put_u64(e, queue->obj.id);
    mvk_put_u32(e, count + (tracked && !merge ? 1 : 0));
    uint32_t plain = merge ? count - 1 : count;
    for (uint32_t i = 0; i < plain; i++)
        mvk_put_VkSubmitInfo2(e, &submits[i]);
    if (merge) {
        const VkSubmitInfo2 *last = &submits[count - 1];
        VkSemaphoreSubmitInfo sigs[17];
        for (uint32_t i = 0; i < last->signalSemaphoreInfoCount; i++)
            sigs[i] = last->pSignalSemaphoreInfos[i];
        sigs[last->signalSemaphoreInfoCount] = (VkSemaphoreSubmitInfo){
            VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr,
            (VkSemaphore)queue->fence_timeline, value,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0
        };
        VkSubmitInfo2 combined = *last;
        combined.signalSemaphoreInfoCount = last->signalSemaphoreInfoCount + 1;
        combined.pSignalSemaphoreInfos = sigs;
        mvk_put_VkSubmitInfo2(e, &combined);
    } else if (tracked) {
        VkSemaphoreSubmitInfo timeline = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr,
                                          (VkSemaphore)queue->fence_timeline, value,
                                          VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0};
        VkSubmitInfo2 signal = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, nullptr, 0, 0, nullptr, 0, nullptr, 1, &timeline};
        mvk_put_VkSubmitInfo2(e, &signal);
    }
    mvk_put_u64(e, tracked ? 0 : (uint64_t)fence);
    mvk_call_end(e);
    if (tracked)
        fence_submitted(fence, queue, value);
    return VK_SUCCESS;
}

static VkResult result_call(MvkEncoder *e)
{
    MvkDecoder *d = mvk_call_wait(e);
    VkResult r = d ? (VkResult)mvk_get_u32(d) : VK_ERROR_DEVICE_LOST;
    mvk_call_done(d);
    return r;
}


static void fence_idle(VkQueue queue);

VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue queue)
{
    MvkEncoder *e = mvk_device_begin(queue->device, MVK_OP_QUEUE_WAIT_IDLE);
    mvk_put_u64(e, queue->obj.id);
    VkResult r = result_call(e);
    if (r == VK_SUCCESS)
        fence_idle(queue);
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice device)
{
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_DEVICE_WAIT_IDLE);
    mvk_put_u64(e, device->obj.id);
    VkResult r = result_call(e);
    for (struct VkQueue_T *q = device->queues; q && r == VK_SUCCESS; q = q->next)
        fence_idle(q);
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueBindSparse(VkQueue queue, uint32_t count, const VkBindSparseInfo *info,
                                                 VkFence fence)
{
    MvkEncoder *e = mvk_device_begin(queue->device, MVK_OP_QUEUE_BIND_SPARSE);
    mvk_put_u64(e, queue->obj.id);
    mvk_put_u32(e, count);
    for (uint32_t i = 0; i < count; i++)
        mvk_put_VkBindSparseInfo(e, &info[i]);
    mvk_put_u64(e, (uint64_t)fence);
    mvk_call_end(e);
    return VK_SUCCESS;
}

/* ------------------------------------------------------------------ synchronization */

typedef void (*PutCreateInfo)(MvkEncoder *, const void *);

static VkResult create_object(VkDevice device, uint32_t op, uint64_t *out,
                              PutCreateInfo put, const void *info)
{
    uint64_t id = mvk_new_id();
    MvkEncoder *e = mvk_device_begin(device, op);
    mvk_put_u64(e, id);
    put(e, info);
    mvk_call_end(e);
    *out = id;
    return VK_SUCCESS;
}

static void destroy_object(VkDevice device, uint32_t op, uint64_t id)
{
    if (!id)
        return;
    MvkEncoder *e = mvk_device_begin(device, op);
    mvk_put_u64(e, id);
    mvk_call_end(e);
    mvk_free_id(id);
}

/*
 * the host keeps timeline semaphore values in header slots, so reading one
 * costs no call. a slot is reused once the host destroyed its last semaphore
 * and writes there no more.
 */
typedef struct Mirror {
    uint64_t semaphore;
    uint64_t freed;
    uint64_t signaled;
    uint64_t last_wait;
    uint64_t last_dur;
} Mirror;

static Mirror g_mirrors[MVK_MIRRORS];
static int g_mirror_high;
static SRWLOCK g_mirror_lock;
static volatile uint64_t g_mirror_seq;
static struct {
    uint64_t sem;
    int slot;
} g_mirror_hint[64];

static int find_mirror(uint64_t semaphore)
{
    uint32_t h = (uint32_t)(semaphore & 63u);
    if (g_mirror_hint[h].sem == semaphore) {
        int s = g_mirror_hint[h].slot;
        if (s >= 0 && s < g_mirror_high && g_mirrors[s].semaphore == semaphore)
            return s;
    }
    int limit = g_mirror_high;
    for (int i = 0; i < limit; i++)
        if (g_mirrors[i].semaphore == semaphore)
            return i;
    return -1;
}

/*
 * what the guest knows of a fence. one submitted with its queue's timeline is signaled once that semaphore's mirror
 * reaches the value of the submit, and a fence made signaled stays so until a reset. any other is the host's to answer.
 */
enum { FENCE_HOST, FENCE_SIGNALED, FENCE_PENDING };

typedef struct Fence {
    int state;
    int slot;
    uint64_t timeline, value;
} Fence;

static Map g_fences;
/* guards the records, which a wait reads while another thread may reset or destroy the fence. */
static SRWLOCK g_fence_lock;

static Fence fence_read(VkFence fence)
{
    Fence f = {FENCE_HOST, -1, 0, 0};
    AcquireSRWLockShared(&g_fence_lock);
    Fence *r = map_get(&g_fences, (uint64_t)fence);
    if (r)
        f = *r;
    ReleaseSRWLockShared(&g_fence_lock);
    return f;
}

static void fence_set(VkFence fence, Fence f)
{
    AcquireSRWLockExclusive(&g_fence_lock);
    Fence *r = map_get(&g_fences, (uint64_t)fence);
    if (r)
        *r = f;
    ReleaseSRWLockExclusive(&g_fence_lock);
}

static void fence_submitted(VkFence fence, VkQueue queue, uint64_t value)
{
    __atomic_store_n(&queue->fence_value, value, __ATOMIC_RELEASE);
    fence_set(fence, (Fence){FENCE_PENDING, queue->fence_slot, queue->fence_timeline, value});
}

static BOOL fence_reached(const Fence *f)
{
    return f->state == FENCE_SIGNALED ||
           (f->state == FENCE_PENDING && (__atomic_load_n(&mvk_mirrors()[f->slot], __ATOMIC_ACQUIRE) >= f->value ||
                                          __atomic_load_n(&g_mirrors[f->slot].signaled, __ATOMIC_ACQUIRE) >= f->value));
}

/* A direct wait can finish before the host watcher updates its mirror. */
static void advance_mirror(int slot, uint64_t value)
{
  AcquireSRWLockExclusive(&g_mirror_lock);
  if (g_mirrors[slot].signaled < value)
    __atomic_store_n(&g_mirrors[slot].signaled, value, __ATOMIC_RELEASE);
  ReleaseSRWLockExclusive(&g_mirror_lock);
}

static void fence_idle(VkQueue queue)
{
  if (queue->fence_state > 0)
    advance_mirror(queue->fence_slot, queue->fence_value);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice device, const VkFenceCreateInfo *info,
                                             const VkAllocationCallbacks *allocator, VkFence *fence)
{
    VkResult r = create_object(
      device, MVK_OP_CREATE_FENCE, (uint64_t *)fence,
      (PutCreateInfo)mvk_put_VkFenceCreateInfo, info
    );
    Fence *f = zalloc(sizeof(*f));
    if (f) {
        *f = (Fence){(info->flags & VK_FENCE_CREATE_SIGNALED_BIT) ? FENCE_SIGNALED : FENCE_HOST, -1, 0, 0};
        AcquireSRWLockExclusive(&g_fence_lock);
        map_put(&g_fences, (uint64_t)*fence, f);
        ReleaseSRWLockExclusive(&g_fence_lock);
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice device, VkFence fence, const VkAllocationCallbacks *allocator)
{
    if (!fence)
        return;
    AcquireSRWLockExclusive(&g_fence_lock);
    zfree(map_take(&g_fences, (uint64_t)fence));
    ReleaseSRWLockExclusive(&g_fence_lock);
    destroy_object(device, MVK_OP_DESTROY_FENCE, (uint64_t)fence);
}

/*
 * a host wait would block every call of the process, so the guest polls with
 * zero timeouts: fences after short sleeps, semaphores after the host's
 * watcher reports one reached its value.
 */
static VkResult wait_fences_now(VkDevice device, uint32_t count,
                                const VkFence *fences, VkBool32 all)
{
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_WAIT_FENCES);
    mvk_put_u32(e, count);
    for (uint32_t i = 0; i < count; i++)
        mvk_put_u64(e, (uint64_t)fences[i]);
    mvk_put_u32(e, all);
    mvk_put_u64(e, 0);
    return result_call(e);
}

static VkResult wait_semaphores(
  VkDevice device, const VkSemaphoreWaitInfo *info, uint64_t timeout,
  BOOL direct
);

/* A fence can refer to an older frame. Let the host keep submitting the
 * newer frames while the watcher tracks the queue's timeline. */
static BOOL wait_fences_mirrored(VkDevice device, uint32_t count, const VkFence *fences, VkBool32 all,
                                 uint64_t timeout, VkResult *result)
{
    VkSemaphore timelines[64];
    uint64_t values[64];
    uint32_t left = 0;
    if (!count || count > 64)
        return FALSE;
    for (uint32_t i = 0; i < count; i++) {
        Fence f = fence_read(fences[i]);
        if (f.state == FENCE_HOST)
            return FALSE;
        BOOL reached = fence_reached(&f);
        if (reached && !all) {
            *result = VK_SUCCESS;
            return TRUE;
        }
        if (!reached) {
            timelines[left] = (VkSemaphore)f.timeline;
            values[left++] = f.value;
        }
    }
    if (!left)
        *result = VK_SUCCESS;
    else if (mvk_lost())
        *result = VK_ERROR_DEVICE_LOST;
    else if (!timeout)
        *result = VK_TIMEOUT;
    else {
        VkSemaphoreWaitInfo wait = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, nullptr, all ? 0 : VK_SEMAPHORE_WAIT_ANY_BIT,
                                    left, timelines, values};
        BOOL latest = FALSE;
        if (left == 1) {
          for (struct VkQueue_T *q = device->queues; q; q = q->next) {
            if (q->fence_state > 0 &&
                q->fence_timeline == (uint64_t)timelines[0]) {
              latest = __atomic_load_n(&q->fence_value, __ATOMIC_ACQUIRE) ==
                values[0];
              break;
            }
          }
        }
        *result = wait_semaphores(device, &wait, timeout, latest);
    }
    return TRUE;
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(
  VkDevice device, uint32_t count, const VkFence *fences, VkBool32 all,
  uint64_t timeout
)
{
  VkResult mirrored;
  if (wait_fences_mirrored(device, count, fences, all, timeout, &mirrored))
    return mirrored;

  uint64_t deadline = mvk_deadline(timeout);
  for (UINT round = 0;; round++) {
    VkResult r = wait_fences_now(device, count, fences, all);
    if (r != VK_TIMEOUT)
      return r;
    uint64_t left = mvk_remaining(deadline);
    if (!left)
      return VK_TIMEOUT;
    if (round < 64 || left < 500)
      YieldProcessor();
    else if (round < 128)
      SwitchToThread();
    else
      mvk_wait_events(mvk_events(), deadline, 1, FALSE);
  }
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice device, VkFence fence)
{
    Fence f = fence_read(fence);
    if (f.state != FENCE_HOST)
        return fence_reached(&f) ? VK_SUCCESS : mvk_lost() ? VK_ERROR_DEVICE_LOST : VK_NOT_READY;
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_FENCE_STATUS);
    mvk_put_u64(e, (uint64_t)fence);
    return result_call(e);
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice device, uint32_t count, const VkFence *fences)
{
    VkFence host_fences[64];
    uint32_t hn = 0;
    for (uint32_t i = 0; i < count; i++) {
        Fence prev = fence_read(fences[i]);
        fence_set(fences[i], (Fence){FENCE_HOST, -1, 0, 0});
        if (prev.state == FENCE_PENDING)
            continue;
        host_fences[hn++] = fences[i];
        if (hn == 64u) {
            MvkEncoder *e = mvk_device_begin(device, MVK_OP_RESET_FENCES);
            mvk_put_u32(e, hn);
            for (uint32_t k = 0; k < hn; k++)
                mvk_put_u64(e, (uint64_t)host_fences[k]);
            mvk_call_end(e);
            hn = 0;
        }
    }
    if (hn) {
        MvkEncoder *e = mvk_device_begin(device, MVK_OP_RESET_FENCES);
        mvk_put_u32(e, hn);
        for (uint32_t k = 0; k < hn; k++)
            mvk_put_u64(e, (uint64_t)host_fences[k]);
        mvk_call_end(e);
    }
    return VK_SUCCESS;
}

static void mirror(VkDevice device, uint64_t semaphore, uint64_t initial)
{
    volatile uint64_t *slots = mvk_mirrors();
    if (!slots)
        return;
    uint64_t done = mvk_done_serial();
    AcquireSRWLockExclusive(&g_mirror_lock);
    int slot = -1;
    for (int i = 0; i < MVK_MIRRORS && slot < 0; i++)
        if (!g_mirrors[i].semaphore && g_mirrors[i].freed <= done)
            slot = i;
    if (slot >= 0) {
        __atomic_add_fetch(&g_mirror_seq, 1, __ATOMIC_RELEASE);
        g_mirrors[slot] = (Mirror){semaphore, 0, initial, 0};
        if (slot + 1 > g_mirror_high)
            g_mirror_high = slot + 1;
        uint32_t h = (uint32_t)(semaphore & 63u);
        g_mirror_hint[h].sem = semaphore;
        g_mirror_hint[h].slot = slot;
        __atomic_add_fetch(&g_mirror_seq, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&slots[slot], initial, __ATOMIC_RELEASE);
        MvkEncoder *e = mvk_device_begin(device, MVK_OP_MIRROR_SEMAPHORE);
        mvk_put_u64(e, semaphore);
        mvk_put_u32(e, (uint32_t)slot);
        mvk_call_end(e);
    }
    ReleaseSRWLockExclusive(&g_mirror_lock);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo *info,
                                                 const VkAllocationCallbacks *allocator, VkSemaphore *semaphore)
{
  VkResult r = create_object(
    device, MVK_OP_CREATE_SEMAPHORE, (uint64_t *)semaphore,
    (PutCreateInfo)mvk_put_VkSemaphoreCreateInfo, info
  );
  for (const VkBaseInStructure *p = info->pNext; p; p = p->pNext) {
    if (p->sType != VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO)
      continue;
    const VkSemaphoreTypeCreateInfo *type = (const void *)p;
    if (type->semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE)
      mirror(device, (uint64_t)*semaphore, type->initialValue);
  }
  return r;
}

VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice device, VkSemaphore semaphore,
                                              const VkAllocationCallbacks *allocator)
{
    if (!semaphore)
        return;
    AcquireSRWLockExclusive(&g_mirror_lock);
    int slot = find_mirror((uint64_t)semaphore);
    destroy_object(device, MVK_OP_DESTROY_SEMAPHORE, (uint64_t)semaphore);
    if (slot >= 0) {
        __atomic_add_fetch(&g_mirror_seq, 1, __ATOMIC_RELEASE);
        g_mirrors[slot] = (Mirror){0, mvk_last_serial(), 0};
        uint32_t h = (uint32_t)((uint64_t)semaphore & 63u);
        if (g_mirror_hint[h].sem == (uint64_t)semaphore)
            g_mirror_hint[h].sem = 0;
        while (g_mirror_high > 0 && !g_mirrors[g_mirror_high - 1].semaphore)
            g_mirror_high--;
        __atomic_add_fetch(&g_mirror_seq, 1, __ATOMIC_RELEASE);
    }
    ReleaseSRWLockExclusive(&g_mirror_lock);
}

/* the queue's timeline semaphore for fences, made at its first fenced submit where the device has timelines. */
static BOOL fence_timeline(VkQueue queue)
{
    if (!queue->fence_state) {
        queue->fence_state = -1;
        VkPhysicalDeviceTimelineSemaphoreFeatures timeline = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
        VkPhysicalDeviceFeatures2 features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &timeline};
        vkGetPhysicalDeviceFeatures2(queue->device->physical, &features);
        VkSemaphoreTypeCreateInfo type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr, VK_SEMAPHORE_TYPE_TIMELINE, 0};
        VkSemaphoreCreateInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type, 0};
        VkSemaphore made;
        if (timeline.timelineSemaphore && mvk_mirrors() &&
            vkCreateSemaphore(queue->device, &info, nullptr, &made) == VK_SUCCESS) {
            AcquireSRWLockShared(&g_mirror_lock);
            int slot = find_mirror((uint64_t)made);
            ReleaseSRWLockShared(&g_mirror_lock);
            if (slot >= 0) {
                queue->fence_timeline = (uint64_t)made;
                queue->fence_slot = slot;
                queue->fence_state = 1;
            } else {
                vkDestroySemaphore(queue->device, made, nullptr);
            }
        }
    }
    return queue->fence_state > 0;
}

static VkResult get_semaphore_value(VkDevice device, VkSemaphore semaphore, uint64_t *value);

/* when the mirrored values already satisfy the wait, no call is needed. */
static BOOL mirrors_reached(VkDevice device, const VkSemaphoreWaitInfo *info)
{
    BOOL any = (info->flags & VK_SEMAPHORE_WAIT_ANY_BIT) != 0;
    for (uint32_t i = 0; i < info->semaphoreCount; i++) {
        AcquireSRWLockShared(&g_mirror_lock);
        int slot = find_mirror((uint64_t)info->pSemaphores[i]);
        ReleaseSRWLockShared(&g_mirror_lock);
        uint64_t value = 0;
        if (slot < 0 || get_semaphore_value(device, info->pSemaphores[i], &value) != VK_SUCCESS)
            return FALSE;
        BOOL reached = value >= info->pValues[i];
        if (any && reached)
            return TRUE;
        if (!any && !reached)
            return FALSE;
    }
    return !any && info->semaphoreCount;
}

#define MIRROR_WAIT 64

/* the slots of a wait whose semaphores are all mirrored. */
static BOOL mirror_slots(const VkSemaphoreWaitInfo *info, int *slots)
{
    if (!mvk_mirrors() || !info->semaphoreCount || info->semaphoreCount > MIRROR_WAIT)
        return FALSE;
    BOOL all = TRUE;
    AcquireSRWLockShared(&g_mirror_lock);
    for (uint32_t i = 0; i < info->semaphoreCount && all; i++)
        all = info->pSemaphores[i] && (slots[i] = find_mirror((uint64_t)info->pSemaphores[i])) >= 0;
    ReleaseSRWLockShared(&g_mirror_lock);
    return all;
}

static BOOL slots_reached(const VkSemaphoreWaitInfo *info, const int *slots)
{
    BOOL any = (info->flags & VK_SEMAPHORE_WAIT_ANY_BIT) != 0;
    volatile uint64_t *host = mvk_mirrors();
    for (uint32_t i = 0; i < info->semaphoreCount; i++) {
        BOOL reached = __atomic_load_n(&host[slots[i]], __ATOMIC_ACQUIRE) >= info->pValues[i] ||
                       __atomic_load_n(&g_mirrors[slots[i]].signaled, __ATOMIC_ACQUIRE) >= info->pValues[i];
        if (any && reached)
            return TRUE;
        if (!any && !reached)
            return FALSE;
    }
    return !any;
}

static inline uint64_t qpc_now(void)
{
  LARGE_INTEGER time;
  QueryPerformanceCounter(&time);
  return (uint64_t)time.QuadPart;
}

static inline void record_wait_dur(int slot, uint64_t start)
{
  uint64_t now = qpc_now();
  uint64_t dur = now > start ? now - start : 1;
  __atomic_store_n(&g_mirrors[slot].last_dur, dur, __ATOMIC_RELAXED);
}

/* A stream of short waits can avoid a round trip through the interrupt
 * handler. Give up promptly if other work needs the connection. */
static VkResult wait_briefly(VkDevice device, const VkSemaphoreWaitInfo *info,
                             int slot, uint64_t timeout, BOOL *waited)
{
  uint64_t now = qpc_now();
  uint64_t prior = __atomic_exchange_n(&g_mirrors[slot].last_wait, now,
                                       __ATOMIC_RELAXED);
  uint64_t window = (uint64_t)USER_SHARED_DATA->QpcFrequency * 2000 / 1000000;
  if (!prior || now - prior >= window)
    return VK_TIMEOUT;

  MvkEncoder *e = mvk_device_begin(device, MVK_OP_WAIT_SEMAPHORES);
  if (!e)
    return VK_TIMEOUT;
  mvk_put_VkSemaphoreWaitInfo(e, info);
  mvk_put_u64(e, timeout < 160000 ? timeout : 160000);
  MvkDecoder *d = mvk_call_try_wait(e);
  if (!d)
    return mvk_lost() ? VK_ERROR_DEVICE_LOST : VK_TIMEOUT;

  *waited = TRUE;
  VkResult r = (VkResult)mvk_get_u32(d);
  mvk_call_done(d);
  if (r == VK_SUCCESS)
    advance_mirror(slot, info->pValues[0]);
  return r;
}

/* The host publishes the mirror before the event. Ask the driver directly
 * after a quiet interval so a lost device can still break the wait. */
static VkResult wait_semaphores(
  VkDevice device, const VkSemaphoreWaitInfo *info, uint64_t timeout,
  BOOL direct
)
{
  int slots[MIRROR_WAIT];
  BOOL mirrored = mirror_slots(info, slots);
  uint64_t deadline = mvk_deadline(timeout);
  uint64_t start = 0;
  if (mirrored) {
    if (slots_reached(info, slots)) {
      if (info->semaphoreCount == 1)
        __atomic_store_n(&g_mirrors[slots[0]].last_dur, 1, __ATOMIC_RELAXED);
      return VK_SUCCESS;
    }
    if (!timeout)
      return VK_TIMEOUT;

    start = qpc_now();
    BOOL waited = FALSE;
    if (direct && info->semaphoreCount == 1) {
      VkResult r = wait_briefly(device, info, slots[0], timeout, &waited);
      if (r != VK_TIMEOUT) {
        if (r == VK_SUCCESS)
          record_wait_dur(slots[0], start);
        return r;
      }
      if (waited && !mvk_remaining(deadline)) {
        record_wait_dur(slots[0], start);
        return slots_reached(info, slots) ? VK_SUCCESS : VK_TIMEOUT;
      }
    }

    if (!waited && info->semaphoreCount == 1) {
      uint64_t freq = USER_SHARED_DATA->QpcFrequency;
      uint64_t prev_dur = __atomic_load_n(&g_mirrors[slots[0]].last_dur,
                                          __ATOMIC_RELAXED);
      if (prev_dur && prev_dur < freq * 250 / 1000000) {
        uint64_t spin_until = qpc_now() + freq * 100 / 1000000;
        volatile uint64_t *value = &mvk_mirrors()[slots[0]];
        for (unsigned i = 0;; i++) {
          uint64_t old = __atomic_load_n(value, __ATOMIC_ACQUIRE);
          if (slots_reached(info, slots)) {
            record_wait_dur(slots[0], start);
            return VK_SUCCESS;
          }
          if (i >= 32 || !i) {
            if (mvk_lost())
              return VK_ERROR_DEVICE_LOST;
            if (!mvk_remaining(deadline)) {
              record_wait_dur(slots[0], start);
              return VK_TIMEOUT;
            }
            if (qpc_now() >= spin_until)
              break;
          }
          host_rest(value, old, i);
        }
      }
    }
  }
  else if (mirrors_reached(device, info)) {
    return VK_SUCCESS;
  }

  for (BOOL ask = !mirrored;;) {
    uint64_t seen = mvk_events();
    if (mirrored && !ask) {
      mvk_wait_events_enter();
      if (slots_reached(info, slots)) {
        mvk_wait_events_leave();
        record_wait_dur(slots[0], start);
        return VK_SUCCESS;
      }
      BOOL news = mvk_wait_events(seen, deadline, 100, FALSE);
      mvk_wait_events_leave();
      if (slots_reached(info, slots)) {
        record_wait_dur(slots[0], start);
        return VK_SUCCESS;
      }
      if (!mvk_remaining(deadline)) {
        record_wait_dur(slots[0], start);
        return VK_TIMEOUT;
      }
      ask = !news;
      continue;
    }
    if (mirrored && slots_reached(info, slots)) {
      record_wait_dur(slots[0], start);
      return VK_SUCCESS;
    }
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_WAIT_SEMAPHORES);
    mvk_put_VkSemaphoreWaitInfo(e, info);
    mvk_put_u64(e, 0);
    VkResult r = result_call(e);
    if (r != VK_TIMEOUT || !mvk_remaining(deadline)) {
      if (r == VK_SUCCESS && mirrored &&
          !(info->flags & VK_SEMAPHORE_WAIT_ANY_BIT)) {
        for (uint32_t i = 0; i < info->semaphoreCount; i++)
          advance_mirror(slots[i], info->pValues[i]);
      }
      if (mirrored)
        record_wait_dur(slots[0], start);
      return r;
    }

    e = mvk_device_begin(device, MVK_OP_WATCH_SEMAPHORES);
    mvk_put_u32(e, info->semaphoreCount);
    for (uint32_t i = 0; i < info->semaphoreCount; i++) {
      mvk_put_u64(e, (uint64_t)info->pSemaphores[i]);
      mvk_put_u64(e, info->pValues[i]);
    }
    mvk_call_end(e);
    BOOL news = mvk_wait_events(seen, deadline, 100, !mirrored);
    ask = !mirrored || !news;
  }
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(
  VkDevice device, const VkSemaphoreWaitInfo *info, uint64_t timeout
)
{
  return wait_semaphores(device, info, timeout, TRUE);
}

static VkResult query_semaphore(VkDevice device, VkSemaphore semaphore,
                                uint64_t *value, BOOL poll, uint64_t target)
{
  MvkEncoder *e = mvk_device_begin(device, MVK_OP_SEMAPHORE_VALUE);
  if (!e)
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  mvk_put_u64(e, (uint64_t)semaphore);
  if (target)
    mvk_put_u64(e, target);
  MvkDecoder *d = poll ? mvk_call_try_wait(e) : mvk_call_wait(e);
  if (!d)
    return poll && !mvk_lost() ? VK_NOT_READY : VK_ERROR_DEVICE_LOST;

  VkResult r = (VkResult)mvk_get_u32(d);
  *value = mvk_get_u64(d);
  mvk_call_done(d);
  return r;
}

VKAPI_ATTR VkResult VKAPI_CALL vkMxPollSemaphore(
  VkDevice device, VkSemaphore semaphore, uint64_t target, uint64_t *value
)
{
  return query_semaphore(device, semaphore, value, TRUE, target);
}

VKAPI_ATTR VkResult VKAPI_CALL vkMxDeviceTimestamp(
  VkDevice device, uint64_t *timestamp
)
{
  if (!timestamp)
    return VK_ERROR_UNKNOWN;
  MvkEncoder *e = mvk_device_begin(device, MVK_OP_DEVICE_TIMESTAMP);
  MvkDecoder *d = mvk_call_wait(e);
  if (!d)
    return VK_ERROR_DEVICE_LOST;
  VkResult r = (VkResult)mvk_get_u32(d);
  *timestamp = mvk_get_u64(d);
  mvk_call_done(d);
  return r;
}

VKAPI_ATTR VkResult VKAPI_CALL vkMxSignalEvent(
  VkDevice device, uint64_t device_tag, uint32_t count,
  const VkSemaphore *semaphores, const uint64_t *values,
  uint32_t flags, void *event
)
{
  volatile uint64_t *host = mvk_mirrors();
  if (!host || !count || count > MVK_SIGNAL_MAX || !semaphores || !values ||
      !event)
    return VK_ERROR_FEATURE_NOT_PRESENT;

  MvkSignalRequest req;
  VkSemaphore pending_sems[MVK_SIGNAL_MAX];
  BOOL any = (flags & MVK_SIGNAL_FLAG_ANY) != 0;
  BOOL already = FALSE;
  uint32_t pending = 0;

  AcquireSRWLockShared(&g_mirror_lock);
  for (uint32_t i = 0; i < count; i++) {
    int slot = semaphores[i] ? find_mirror((uint64_t)semaphores[i]) : -1;
    if (slot < 0) {
      ReleaseSRWLockShared(&g_mirror_lock);
      return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    uint64_t hval = __atomic_load_n(&host[slot], __ATOMIC_ACQUIRE);
    uint64_t sval = __atomic_load_n(&g_mirrors[slot].signaled,
                                    __ATOMIC_ACQUIRE);
    BOOL reached = hval >= values[i] || sval >= values[i];
    if (any && reached) {
      already = TRUE;
      break;
    }
    if (!reached) {
      req.entries[pending].slot = (uint32_t)slot;
      req.entries[pending].reserved = 0;
      req.entries[pending].target = values[i];
      pending_sems[pending] = semaphores[i];
      pending++;
    }
  }
  ReleaseSRWLockShared(&g_mirror_lock);

  if (already || !pending) {
    SetEvent((HANDLE)event);
    return VK_SUCCESS;
  }

  if (flags & MVK_SIGNAL_FLAG_SHARED) {
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_WATCH_SEMAPHORES);
    mvk_put_u32(e, pending);
    for (uint32_t i = 0; i < pending; i++) {
      mvk_put_u64(e, (uint64_t)pending_sems[i]);
      mvk_put_u64(e, req.entries[i].target);
    }
    mvk_call_end(e);
  }

  req.event_handle = (uint64_t)(uintptr_t)event;
  req.device_tag = device_tag;
  req.flags = any ? MVK_SIGNAL_FLAG_ANY : 0;
  req.count = pending;

  NTSTATUS st = mvk_signal_event_op(&req, MVK_SIGNAL_WAIT);
  if (NT_SUCCESS(st))
    return VK_SUCCESS;
  if (st == STATUS_INVALID_HANDLE || st == STATUS_OBJECT_TYPE_MISMATCH ||
      st == STATUS_ACCESS_DENIED)
    return VK_ERROR_INVALID_EXTERNAL_HANDLE;
  return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VKAPI_ATTR void VKAPI_CALL vkMxCancelEvents(
  VkDevice device, uint64_t device_tag, uint32_t signal
)
{
  (void)device;
  MvkSignalRequest req;
  req.event_handle = 0;
  req.device_tag = device_tag;
  req.flags = signal ? MVK_SIGNAL_FLAG_SIGNAL : 0;
  req.count = 0;
  mvk_signal_event_op(&req, MVK_SIGNAL_CANCEL);
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetSemaphoreCounterValue(VkDevice device, VkSemaphore semaphore, uint64_t *value)
{
    return get_semaphore_value(device, semaphore, value);
}

static VkResult get_semaphore_value(VkDevice device, VkSemaphore semaphore, uint64_t *value)
{
    volatile uint64_t *host = mvk_mirrors();
    if (__builtin_expect(semaphore && host != nullptr, 1)) {
        uint64_t sem = (uint64_t)semaphore;
        uint32_t h = (uint32_t)(sem & 63u);
        uint64_t s1 = __atomic_load_n(&g_mirror_seq, __ATOMIC_ACQUIRE);
        if (__builtin_expect(!(s1 & 1u) && g_mirror_hint[h].sem == sem, 1)) {
            int slot = g_mirror_hint[h].slot;
            if (__builtin_expect((unsigned)slot < MVK_MIRRORS && g_mirrors[slot].semaphore == sem, 1)) {
                uint64_t v = __atomic_load_n(&host[slot], __ATOMIC_ACQUIRE);
                uint64_t sig = __atomic_load_n(&g_mirrors[slot].signaled, __ATOMIC_ACQUIRE);
                if (__builtin_expect(__atomic_load_n(&g_mirror_seq, __ATOMIC_ACQUIRE) == s1, 1)) {
                    *value = v > sig ? v : sig;
                    return VK_SUCCESS;
                }
            }
        }
    }
    AcquireSRWLockShared(&g_mirror_lock);
    int slot = semaphore ? find_mirror((uint64_t)semaphore) : -1;
    if (slot >= 0) {
        uint64_t v = __atomic_load_n(&mvk_mirrors()[slot], __ATOMIC_ACQUIRE);
        *value = v > g_mirrors[slot].signaled ? v : g_mirrors[slot].signaled;
        ReleaseSRWLockShared(&g_mirror_lock);
        return VK_SUCCESS;
    }
    ReleaseSRWLockShared(&g_mirror_lock);
    return query_semaphore(device, semaphore, value, FALSE, 0);
}


/* the union's target crosses the wire, with ids for the sampler and view; the host returns its driver's bytes. */
VKAPI_ATTR void VKAPI_CALL vkGetDescriptorEXT(VkDevice device, const VkDescriptorGetInfoEXT *info, size_t size,
                                              void *out)
{
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_GET_DESCRIPTOR);
    mvk_put_u32(e, (uint32_t)info->type);
    const VkDescriptorImageInfo *image = nullptr;
    const VkDescriptorAddressInfoEXT *address = nullptr;
    switch (info->type) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
        mvk_put_u64(e, info->data.pSampler ? (uint64_t)*info->data.pSampler : 0);
        break;
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        image = info->data.pCombinedImageSampler;
        break;
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        image = info->data.pSampledImage;
        break;
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        image = info->data.pStorageImage;
        break;
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
        image = info->data.pInputAttachmentImage;
        break;
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
        address = info->data.pUniformTexelBuffer;
        break;
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
        address = info->data.pStorageTexelBuffer;
        break;
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        address = info->data.pUniformBuffer;
        break;
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        address = info->data.pStorageBuffer;
        break;
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_NV:
        mvk_put_u64(e, info->data.accelerationStructure);
        break;
    default:
        break;
    }
    if (info->type <= VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT && info->type != VK_DESCRIPTOR_TYPE_SAMPLER) {
        if (image || address) {
            mvk_put_u32(e, 1);
            if (image) {
                mvk_put_u64(e, (uint64_t)image->sampler);
                mvk_put_u64(e, (uint64_t)image->imageView);
                mvk_put_u32(e, (uint32_t)image->imageLayout);
            } else {
                mvk_put_u64(e, address->address);
                mvk_put_u64(e, address->range);
                mvk_put_u32(e, (uint32_t)address->format);
            }
        } else {
            mvk_put_u32(e, 0);
        }
    }
    mvk_put_u64(e, (uint64_t)size);
    MvkDecoder *d = mvk_call_wait(e);
    if (d)
        mvk_get_bytes(d, out, size);
    else
        memset(out, 0, size);
    mvk_call_done(d);
}

static MvkEncoder *begin_descriptors(VkDevice device, uint64_t pa,
                                     uint32_t count,
                                     const VkSamplerCreateInfo *samplers)
{
  MvkEncoder *e = mvk_device_begin(device, MVK_OP_WRITE_DESCRIPTORS);
  mvk_put_u64(e, pa);
  mvk_put_u32(e, samplers != nullptr);
  mvk_put_u32(e, count);
  return e;
}

static VkResult write_descriptors(VkDevice device, uint32_t count,
                                  const VkSamplerCreateInfo *samplers,
                                  const VkResourceDescriptorInfoEXT *resources,
                                  const VkHostAddressRangeEXT *out)
{
  for (uint32_t at = 0; at < count;) {
    uint32_t n = min(count - at, MVK_DESCRIPTOR_BATCH);
    MvkEncoder *e = begin_descriptors(device, 0, n, samplers);
    for (uint32_t i = at; i < at + n; i++) {
      mvk_put_u64(e, out[i].size);
      if (samplers)
        mvk_put_VkSamplerCreateInfo(e, &samplers[i]);
      else
        mvk_put_VkResourceDescriptorInfoEXT(e, &resources[i]);
    }
    MvkDecoder *d = mvk_call_wait(e);
    VkResult result = d ? (VkResult)mvk_get_u32(d) : VK_ERROR_DEVICE_LOST;
    if (result == VK_SUCCESS)
      for (uint32_t i = at; i < at + n; i++)
        mvk_get_bytes(d, out[i].address, out[i].size);
    mvk_call_done(d);
    if (result != VK_SUCCESS)
      return result;
    at += n;
  }
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkMxWriteDescriptors(
  VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, uint32_t count,
  const VkSamplerCreateInfo *samplers,
  const VkResourceDescriptorInfoEXT *resources, VkDeviceSize size)
{
  Memory *m = map_get(&g_memory, (uint64_t)memory);
  if (!m || !m->vram)
    return VK_ERROR_FEATURE_NOT_PRESENT;

  for (uint32_t at = 0; at < count;) {
    uint32_t n = min(count - at, MVK_DESCRIPTOR_BATCH);
    MvkEncoder *e =
      begin_descriptors(device, m->pa + offset + at * size, n, samplers);
    for (uint32_t i = at; i < at + n; i++) {
      mvk_put_u64(e, size);
      if (samplers)
        mvk_put_VkSamplerCreateInfo(e, &samplers[i]);
      else
        mvk_put_VkResourceDescriptorInfoEXT(e, &resources[i]);
    }
    mvk_call_end(e);
    at += n;
  }
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkWriteSamplerDescriptorsEXT(
  VkDevice device, uint32_t count, const VkSamplerCreateInfo *samplers,
  const VkHostAddressRangeEXT *out)
{
  return write_descriptors(device, count, samplers, nullptr, out);
}

VKAPI_ATTR VkResult VKAPI_CALL vkWriteResourceDescriptorsEXT(
  VkDevice device, uint32_t count, const VkResourceDescriptorInfoEXT *resources,
  const VkHostAddressRangeEXT *out)
{
  return write_descriptors(device, count, nullptr, resources, out);
}

/* capture and replay needs ids stable across runs, which the protocol does not keep. */
VKAPI_ATTR VkResult VKAPI_CALL vkGetBufferOpaqueCaptureDescriptorDataEXT(VkDevice device,
                                                                         const VkBufferCaptureDescriptorDataInfoEXT *info,
                                                                         void *data)
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetImageOpaqueCaptureDescriptorDataEXT(VkDevice device,
                                                                        const VkImageCaptureDescriptorDataInfoEXT *info,
                                                                        void *data)
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetImageViewOpaqueCaptureDescriptorDataEXT(
    VkDevice device, const VkImageViewCaptureDescriptorDataInfoEXT *info, void *data)
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetSamplerOpaqueCaptureDescriptorDataEXT(
    VkDevice device, const VkSamplerCaptureDescriptorDataInfoEXT *info, void *data)
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetAccelerationStructureOpaqueCaptureDescriptorDataEXT(
    VkDevice device, const VkAccelerationStructureCaptureDescriptorDataInfoEXT *info, void *data)
{
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL vkSignalSemaphore(VkDevice device, const VkSemaphoreSignalInfo *info)
{
    AcquireSRWLockExclusive(&g_mirror_lock);
    int slot = find_mirror((uint64_t)info->semaphore);
    if (slot >= 0 && info->value > g_mirrors[slot].signaled)
        g_mirrors[slot].signaled = info->value;
    ReleaseSRWLockExclusive(&g_mirror_lock);
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_SIGNAL_SEMAPHORE);
    mvk_put_VkSemaphoreSignalInfo(e, info);
    mvk_call_end(e);
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateEvent(VkDevice device, const VkEventCreateInfo *info,
                                             const VkAllocationCallbacks *allocator, VkEvent *event)
{
  return create_object(
    device, MVK_OP_CREATE_EVENT, (uint64_t *)event,
    (PutCreateInfo)mvk_put_VkEventCreateInfo, info
  );
}

VKAPI_ATTR void VKAPI_CALL vkDestroyEvent(VkDevice device, VkEvent event, const VkAllocationCallbacks *allocator)
{
    destroy_object(device, MVK_OP_DESTROY_EVENT, (uint64_t)event);
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetEventStatus(VkDevice device, VkEvent event)
{
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_EVENT_STATUS);
    mvk_put_u64(e, (uint64_t)event);
    return result_call(e);
}

VKAPI_ATTR VkResult VKAPI_CALL vkSetEvent(VkDevice device, VkEvent event)
{
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_SET_EVENT);
    mvk_put_u64(e, (uint64_t)event);
    mvk_call_end(e);
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetEvent(VkDevice device, VkEvent event)
{
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_RESET_EVENT);
    mvk_put_u64(e, (uint64_t)event);
    mvk_call_end(e);
    return VK_SUCCESS;
}

/* ------------------------------------------------------------------ descriptors */

/*
 * the guest counts what a pool has left, so an allocation that fits is not waited for: a pool with no set freed since
 * it was made or reset cannot refuse one within its sets and its descriptors of each type. the count is kept for the
 * types a descriptor of a set takes one of. inline uniform blocks are counted in bytes, a mutable descriptor takes
 * from several types, a combined image sampler with an immutable sampler may take several for a multi planar format
 * and a binding of variable size takes what the allocation says: a layout or a pool with one of those asks the host.
 */
#define POOL_TYPES 24

typedef struct Counts {
    uint32_t types;
    struct {
        VkDescriptorType type;
        uint32_t count;
    } of[POOL_TYPES];
} Counts;

typedef struct BindingOffset {
    uint32_t binding;
    VkDeviceSize offset;
} BindingOffset;

typedef struct SetLayout {
    BOOL counted;
    Counts needs;
    SRWLOCK meta_lock;
    uint8_t size_known;
    VkDeviceSize layout_size;
    BindingOffset *offsets;
    uint32_t offset_count, offset_cap;
} SetLayout;

typedef struct SetPool {
    BOOL counted;
    /* no set freed and none of a layout that is not counted, since the pool was made or reset. */
    BOOL exact;
    uint32_t max_sets, sets;
    Counts sizes, used;
} SetPool;

static Map g_set_layouts, g_set_pools;

static BOOL counts_add(Counts *c, VkDescriptorType type, uint32_t count)
{
    if (type == VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK || type == VK_DESCRIPTOR_TYPE_MUTABLE_EXT)
        return FALSE;
    for (uint32_t i = 0; i < c->types; i++)
        if (c->of[i].type == type) {
            c->of[i].count += count;
            return TRUE;
        }
    if (c->types == POOL_TYPES)
        return FALSE;
    c->of[c->types].type = type;
    c->of[c->types++].count = count;
    return TRUE;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo *info,
                                                           const VkAllocationCallbacks *allocator,
                                                           VkDescriptorSetLayout *layout)
{
    VkResult r = mvk_raw_vkCreateDescriptorSetLayout(device, info, allocator, layout);
    SetLayout *l = r == VK_SUCCESS ? zalloc(sizeof(*l)) : nullptr;
    if (!l)
        return r;
    l->counted = !(info->flags & ~(VkDescriptorSetLayoutCreateFlags)VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT);
    for (const VkBaseInStructure *p = info->pNext; p; p = p->pNext) {
        const VkDescriptorSetLayoutBindingFlagsCreateInfo *flags = (const void *)p;
        if (p->sType != VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO)
            continue;
        for (uint32_t i = 0; i < flags->bindingCount; i++)
            if (flags->pBindingFlags[i] & VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT)
                l->counted = FALSE;
    }
    for (uint32_t i = 0; i < info->bindingCount && l->counted; i++) {
        const VkDescriptorSetLayoutBinding *b = &info->pBindings[i];
        if (!b->descriptorCount)
            continue;
        if (b->descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && b->pImmutableSamplers)
            l->counted = FALSE;
        else
            l->counted = counts_add(&l->needs, b->descriptorType, b->descriptorCount);
    }
    map_put(&g_set_layouts, (uint64_t)*layout, l);
    return r;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout layout,
                                                        const VkAllocationCallbacks *allocator)
{
    if (layout) {
        SetLayout *l = map_take(&g_set_layouts, (uint64_t)layout);
        if (l) {
            zfree(l->offsets);
            zfree(l);
        }
    }
    mvk_raw_vkDestroyDescriptorSetLayout(device, layout, allocator);
}

VKAPI_ATTR void VKAPI_CALL vkGetDescriptorSetLayoutSizeEXT(VkDevice device, VkDescriptorSetLayout layout,
                                                           VkDeviceSize *size)
{
    SetLayout *l = map_get(&g_set_layouts, (uint64_t)layout);
    if (l) {
        AcquireSRWLockShared(&l->meta_lock);
        if (l->size_known) {
            *size = l->layout_size;
            ReleaseSRWLockShared(&l->meta_lock);
            return;
        }
        ReleaseSRWLockShared(&l->meta_lock);
    }
    mvk_raw_vkGetDescriptorSetLayoutSizeEXT(device, layout, size);
    if (l) {
        AcquireSRWLockExclusive(&l->meta_lock);
        l->layout_size = *size;
        l->size_known = 1;
        ReleaseSRWLockExclusive(&l->meta_lock);
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetDescriptorSetLayoutBindingOffsetEXT(VkDevice device, VkDescriptorSetLayout layout,
                                                                    uint32_t binding, VkDeviceSize *offset)
{
    SetLayout *l = map_get(&g_set_layouts, (uint64_t)layout);
    if (l) {
        AcquireSRWLockShared(&l->meta_lock);
        for (uint32_t i = 0; i < l->offset_count; i++) {
            if (l->offsets[i].binding == binding) {
                *offset = l->offsets[i].offset;
                ReleaseSRWLockShared(&l->meta_lock);
                return;
            }
        }
        ReleaseSRWLockShared(&l->meta_lock);
    }
    mvk_raw_vkGetDescriptorSetLayoutBindingOffsetEXT(device, layout, binding, offset);
    if (l) {
        AcquireSRWLockExclusive(&l->meta_lock);
        BOOL dup = FALSE;
        for (uint32_t i = 0; i < l->offset_count; i++)
            if (l->offsets[i].binding == binding)
                dup = TRUE;
        if (!dup) {
            if (l->offset_count == l->offset_cap) {
                uint32_t cap = l->offset_cap ? l->offset_cap * 2 : 16;
                BindingOffset *list = zalloc(cap * sizeof(*list));
                if (list) {
                    if (l->offsets) {
                        memcpy(list, l->offsets, l->offset_count * sizeof(*list));
                        zfree(l->offsets);
                    }
                    l->offsets = list;
                    l->offset_cap = cap;
                }
            }
            if (l->offset_count < l->offset_cap)
                l->offsets[l->offset_count++] = (BindingOffset){binding, *offset};
        }
        ReleaseSRWLockExclusive(&l->meta_lock);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice device, const VkDescriptorPoolCreateInfo *info,
                                                      const VkAllocationCallbacks *allocator, VkDescriptorPool *pool)
{
    VkResult r = create_object(
      device, MVK_OP_CREATE_DESCRIPTOR_POOL, (uint64_t *)pool,
      (PutCreateInfo)mvk_put_VkDescriptorPoolCreateInfo, info
    );
    SetPool *p = zalloc(sizeof(*p));
    if (p) {
        p->counted = p->exact = TRUE;
        p->max_sets = info->maxSets;
        for (uint32_t i = 0; i < info->poolSizeCount && p->counted; i++)
            p->counted = counts_add(&p->sizes, info->pPoolSizes[i].type, info->pPoolSizes[i].descriptorCount);
        map_put(&g_set_pools, (uint64_t)*pool, p);
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice device, VkDescriptorPool pool,
                                                   const VkAllocationCallbacks *allocator)
{
    if (pool)
        zfree(map_take(&g_set_pools, (uint64_t)pool));
    destroy_object(device, MVK_OP_DESTROY_DESCRIPTOR_POOL, (uint64_t)pool);
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetDescriptorPool(VkDevice device, VkDescriptorPool pool,
                                                     VkDescriptorPoolResetFlags flags)
{
    SetPool *p = map_get(&g_set_pools, (uint64_t)pool);
    if (p) {
        p->sets = 0;
        p->used = (Counts){};
        p->exact = TRUE;
    }
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_RESET_DESCRIPTOR_POOL);
    mvk_put_u64(e, (uint64_t)pool);
    mvk_call_end(e);
    return VK_SUCCESS;
}

/* what the sets asked for take from the pool, FALSE when one of their layouts is not counted. */
static BOOL sets_need(const VkDescriptorSetAllocateInfo *info, Counts *need)
{
    *need = (Counts){};
    if (info->pNext)
        return FALSE;
    for (uint32_t i = 0; i < info->descriptorSetCount; i++) {
        const SetLayout *l = map_get(&g_set_layouts, (uint64_t)info->pSetLayouts[i]);
        if (!l || !l->counted)
            return FALSE;
        for (uint32_t k = 0; k < l->needs.types; k++)
            if (!counts_add(need, l->needs.of[k].type, l->needs.of[k].count))
                return FALSE;
    }
    return TRUE;
}

static BOOL pool_fits(const SetPool *p, uint32_t sets, const Counts *need)
{
    if (!p->counted || !p->exact || p->sets > p->max_sets || sets > p->max_sets - p->sets)
        return FALSE;
    for (uint32_t i = 0; i < need->types; i++) {
        uint32_t size = 0, used = 0;
        for (uint32_t k = 0; k < p->sizes.types; k++)
            if (p->sizes.of[k].type == need->of[i].type)
                size = p->sizes.of[k].count;
        for (uint32_t k = 0; k < p->used.types; k++)
            if (p->used.of[k].type == need->of[i].type)
                used = p->used.of[k].count;
        if (used > size || need->of[i].count > size - used)
            return FALSE;
    }
    return TRUE;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice device, const VkDescriptorSetAllocateInfo *info,
                                                        VkDescriptorSet *sets)
{
    SetPool *p = map_get(&g_set_pools, (uint64_t)info->descriptorPool);
    Counts need;
    BOOL known = p && sets_need(info, &need);
    BOOL fits = known && pool_fits(p, info->descriptorSetCount, &need);
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_ALLOCATE_DESCRIPTOR_SETS);
    mvk_put_VkDescriptorSetAllocateInfo(e, info);
    for (uint32_t i = 0; i < info->descriptorSetCount; i++) {
        sets[i] = (VkDescriptorSet)mvk_new_id();
        mvk_put_u64(e, (uint64_t)sets[i]);
    }
    VkResult r = VK_SUCCESS;
    if (fits)
        mvk_call_end(e);
    else
        r = result_call(e);
    if (r != VK_SUCCESS) {
        for (uint32_t i = 0; i < info->descriptorSetCount; i++) {
            mvk_free_id((uint64_t)sets[i]);
            sets[i] = VK_NULL_HANDLE;
        }
        return r;
    }
    if (p && known) {
        p->sets += info->descriptorSetCount;
        for (uint32_t i = 0; i < need.types; i++)
            if (!counts_add(&p->used, need.of[i].type, need.of[i].count))
                p->exact = FALSE;
    } else if (p) {
        p->exact = FALSE;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkFreeDescriptorSets(VkDevice device, VkDescriptorPool pool, uint32_t count,
                                                    const VkDescriptorSet *sets)
{
    SetPool *p = map_get(&g_set_pools, (uint64_t)pool);
    if (p)
        p->exact = FALSE;
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_FREE_DESCRIPTOR_SETS);
    mvk_put_u64(e, (uint64_t)pool);
    mvk_put_u32(e, count);
    for (uint32_t i = 0; i < count; i++)
        mvk_put_u64(e, (uint64_t)sets[i]);
    mvk_call_end(e);
    for (uint32_t i = 0; i < count; i++)
        mvk_free_id((uint64_t)sets[i]);
    return VK_SUCCESS;
}

/* ------------------------------------------------------------------ queries */

VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(VkDevice device, VkQueryPool pool, uint32_t first,
                                                     uint32_t count, size_t size, void *data, VkDeviceSize stride,
                                                     VkQueryResultFlags flags)
{
    MvkEncoder *e = mvk_device_begin(device, MVK_OP_QUERY_POOL_RESULTS);
    mvk_put_u64(e, (uint64_t)pool);
    mvk_put_u32(e, first);
    mvk_put_u32(e, count);
    mvk_put_u64(e, size);
    mvk_put_u64(e, stride);
    mvk_put_u32(e, flags);
    MvkDecoder *d = mvk_call_wait(e);
    VkResult r = d ? (VkResult)mvk_get_u32(d) : VK_ERROR_DEVICE_LOST;
    if (d) {
        size_t n = 0;
        const void *bytes = mvk_get_blob(d, &n);
        if (bytes && n <= size)
            memcpy(data, bytes, n);
    }
    mvk_call_done(d);
    return r;
}

/* ------------------------------------------------------------------ immutable resource & device query cache */

#define REQ_SLOTS 2048

typedef struct BufReqKey {
    uint32_t flags;
    uint32_t usage;
    uint32_t sharing_mode;
    uint32_t pad;
    uint64_t size;
} BufReqKey;

typedef struct BufReqEntry {
    uint8_t used;
    BufReqKey key;
    VkMemoryRequirements req;
} BufReqEntry;

typedef struct ImgReqKey {
    uint32_t flags;
    uint32_t image_type;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t mip_levels;
    uint32_t array_layers;
    uint32_t samples;
    uint32_t tiling;
    uint32_t usage;
    uint32_t sharing_mode;
    uint32_t initial_layout;
} ImgReqKey;

typedef struct ImgReqEntry {
    uint8_t used;
    ImgReqKey key;
    VkMemoryRequirements req;
} ImgReqEntry;

typedef struct PeerMemEntry {
    uint32_t heap_index;
    uint32_t local_index;
    uint32_t remote_index;
    VkPeerMemoryFeatureFlags features;
} PeerMemEntry;

#define BUF_RULE_SLOTS 256

typedef struct BufReqRule {
    uint8_t state; /* 0 = empty, 1 = one sample, 2 = verified linear, 3 = non-linear */
    uint32_t flags;
    uint32_t usage;
    uint32_t sharing_mode;
    uint64_t sample_size;
    uint64_t alignment;
    uint32_t memory_type_bits;
} BufReqRule;

struct MvkDeviceCache {
    SRWLOCK lock;
    BufReqEntry *buf_reqs;
    uint32_t buf_reqs_used;
    BufReqRule *buf_rules;
    ImgReqEntry *img_reqs;
    uint32_t img_reqs_used;
    PeerMemEntry *peer_mem;
    uint32_t peer_mem_count, peer_mem_cap;
};

static SRWLOCK g_dev_cache_lock = SRWLOCK_INIT;

static MvkDeviceCache *device_cache(VkDevice device)
{
    MvkDeviceCache *c = __atomic_load_n(&device->cache, __ATOMIC_ACQUIRE);
    if (c)
        return c;
    AcquireSRWLockExclusive(&g_dev_cache_lock);
    c = device->cache;
    if (!c) {
        c = zalloc(sizeof(*c));
        if (c) {
            InitializeSRWLock(&c->lock);
            __atomic_store_n(&device->cache, c, __ATOMIC_RELEASE);
        }
    }
    ReleaseSRWLockExclusive(&g_dev_cache_lock);
    return c;
}

static void free_device_cache(MvkDeviceCache *c)
{
    if (!c)
        return;
    zfree(c->buf_reqs);
    zfree(c->buf_rules);
    zfree(c->img_reqs);
    zfree(c->peer_mem);
    zfree(c);
}

static uint32_t hash_bytes(const void *data, size_t n)
{
    const uint32_t *p = data;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n / 4; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

typedef struct BufferRecord {
    uint8_t key_valid;
    uint8_t sparse;
    uint8_t req_known;
    uint8_t addr_known;
    BufReqKey key;
    VkMemoryRequirements req;
    VkDeviceAddress addr;
} BufferRecord;

typedef struct ImageRecord {
    uint8_t key_valid;
    uint8_t req_known;
    ImgReqKey key;
    VkMemoryRequirements req;
} ImageRecord;

typedef struct RenderPassRecord {
    uint8_t gran_known;
    VkExtent2D gran;
} RenderPassRecord;

static Map g_buffers, g_images, g_render_passes;

static BOOL buf_key_of(const VkBufferCreateInfo *info, BufReqKey *key)
{
    if (!info || info->pNext || (info->flags & VK_BUFFER_CREATE_SPARSE_BINDING_BIT) ||
        info->sharingMode != VK_SHARING_MODE_EXCLUSIVE)
        return FALSE;
    *key = (BufReqKey){info->flags, info->usage, (uint32_t)info->sharingMode, 0, info->size};
    return TRUE;
}

static uint32_t buf_rule_hash(uint32_t flags, uint32_t usage, uint32_t sharing_mode)
{
    uint32_t triple[3] = {flags, usage, sharing_mode};
    return hash_bytes(triple, sizeof(triple));
}

static BOOL buf_req_lookup(MvkDeviceCache *c, const BufReqKey *key, VkMemoryRequirements *out)
{
    uint32_t rh = buf_rule_hash(key->flags, key->usage, key->sharing_mode);
    uint32_t h = hash_bytes(key, sizeof(*key));
    BOOL hit = FALSE;
    AcquireSRWLockShared(&c->lock);
    if (c->buf_rules && key->size > 0) {
        for (uint32_t step = 0; step < 16; step++) {
            BufReqRule *r = &c->buf_rules[(rh + step) & (BUF_RULE_SLOTS - 1)];
            if (!r->state)
                break;
            if (r->flags == key->flags && r->usage == key->usage && r->sharing_mode == key->sharing_mode) {
                if (r->state == 2) {
                    uint64_t aligned = (key->size + r->alignment - 1) & ~(r->alignment - 1);
                    if (aligned >= key->size) {
                        out->size = aligned;
                        out->alignment = r->alignment;
                        out->memoryTypeBits = r->memory_type_bits;
                        hit = TRUE;
                    }
                }
                break;
            }
        }
    }
    if (!hit && c->buf_reqs) {
        for (uint32_t step = 0; step < 32; step++) {
            BufReqEntry *e = &c->buf_reqs[(h + step) & (REQ_SLOTS - 1)];
            if (!e->used)
                break;
            if (memcmp(&e->key, key, sizeof(*key)) == 0) {
                *out = e->req;
                hit = TRUE;
                break;
            }
        }
    }
    ReleaseSRWLockShared(&c->lock);
    return hit;
}

static void buf_req_store(MvkDeviceCache *c, const BufReqKey *key, const VkMemoryRequirements *req)
{
    uint32_t rh = buf_rule_hash(key->flags, key->usage, key->sharing_mode);
    uint32_t h = hash_bytes(key, sizeof(*key));
    BOOL pow2 = req->alignment > 0 && (req->alignment & (req->alignment - 1)) == 0;
    uint64_t aligned = pow2 ? ((key->size + req->alignment - 1) & ~(req->alignment - 1)) : 0;
    BOOL linear = pow2 && key->size > 0 && aligned >= key->size && req->size == aligned;
    AcquireSRWLockExclusive(&c->lock);
    if (!c->buf_rules)
        c->buf_rules = zalloc(BUF_RULE_SLOTS * sizeof(*c->buf_rules));
    if (c->buf_rules) {
        for (uint32_t step = 0; step < 16; step++) {
            BufReqRule *r = &c->buf_rules[(rh + step) & (BUF_RULE_SLOTS - 1)];
            if (!r->state) {
                r->flags = key->flags;
                r->usage = key->usage;
                r->sharing_mode = key->sharing_mode;
                if (linear) {
                    r->state = 1;
                    r->sample_size = key->size;
                    r->alignment = req->alignment;
                    r->memory_type_bits = req->memoryTypeBits;
                } else {
                    r->state = 3;
                }
                break;
            }
            if (r->flags == key->flags && r->usage == key->usage && r->sharing_mode == key->sharing_mode) {
                if (r->state == 1 && key->size != r->sample_size) {
                    if (linear && req->alignment == r->alignment && req->memoryTypeBits == r->memory_type_bits)
                        r->state = 2;
                    else
                        r->state = 3;
                }
                break;
            }
        }
    }
    if (!c->buf_reqs)
        c->buf_reqs = zalloc(REQ_SLOTS * sizeof(*c->buf_reqs));
    if (c->buf_reqs) {
        if (c->buf_reqs_used >= REQ_SLOTS / 2) {
            memset(c->buf_reqs, 0, REQ_SLOTS * sizeof(*c->buf_reqs));
            c->buf_reqs_used = 0;
        }
        for (uint32_t step = 0; step < 32; step++) {
            BufReqEntry *e = &c->buf_reqs[(h + step) & (REQ_SLOTS - 1)];
            if (!e->used || memcmp(&e->key, key, sizeof(*key)) == 0) {
                if (!e->used)
                    c->buf_reqs_used++;
                e->used = 1;
                e->key = *key;
                e->req = *req;
                break;
            }
        }
    }
    ReleaseSRWLockExclusive(&c->lock);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice device, const VkBufferCreateInfo *info,
                                              const VkAllocationCallbacks *allocator, VkBuffer *buffer)
{
    VkResult r = mvk_raw_vkCreateBuffer(device, info, allocator, buffer);
    if (r == VK_SUCCESS && *buffer) {
        BufferRecord *rec = zalloc(sizeof(*rec));
        if (rec) {
            rec->sparse = (info->flags & VK_BUFFER_CREATE_SPARSE_BINDING_BIT) != 0;
            rec->key_valid = buf_key_of(info, &rec->key) ? 1 : 0;
            map_put(&g_buffers, (uint64_t)*buffer, rec);
        }
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks *allocator)
{
    if (buffer)
        zfree(map_take(&g_buffers, (uint64_t)buffer));
    mvk_raw_vkDestroyBuffer(device, buffer, allocator);
}

VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(VkDevice device, VkBuffer buffer,
                                                         VkMemoryRequirements *out)
{
    BufferRecord *rec = map_get(&g_buffers, (uint64_t)buffer);
    if (rec && __atomic_load_n(&rec->req_known, __ATOMIC_ACQUIRE)) {
        *out = rec->req;
        return;
    }
    MvkDeviceCache *c = rec && rec->key_valid ? device_cache(device) : nullptr;
    if (c && buf_req_lookup(c, &rec->key, out)) {
        rec->req = *out;
        __atomic_store_n(&rec->req_known, 1, __ATOMIC_RELEASE);
        return;
    }
    mvk_raw_vkGetBufferMemoryRequirements(device, buffer, out);
    if (rec) {
        rec->req = *out;
        __atomic_store_n(&rec->req_known, 1, __ATOMIC_RELEASE);
        if (c)
            buf_req_store(c, &rec->key, out);
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements2(VkDevice device, const VkBufferMemoryRequirementsInfo2 *info,
                                                          VkMemoryRequirements2 *out)
{
    if (!info->pNext && !out->pNext) {
        vkGetBufferMemoryRequirements(device, info->buffer, &out->memoryRequirements);
        return;
    }
    mvk_raw_vkGetBufferMemoryRequirements2(device, info, out);
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceBufferMemoryRequirements(VkDevice device,
                                                               const VkDeviceBufferMemoryRequirements *info,
                                                               VkMemoryRequirements2 *out)
{
    BufReqKey key;
    if (!info->pNext && !out->pNext && buf_key_of(info->pCreateInfo, &key)) {
        MvkDeviceCache *c = device_cache(device);
        if (c && buf_req_lookup(c, &key, &out->memoryRequirements))
            return;
        mvk_raw_vkGetDeviceBufferMemoryRequirements(device, info, out);
        if (c)
            buf_req_store(c, &key, &out->memoryRequirements);
        return;
    }
    mvk_raw_vkGetDeviceBufferMemoryRequirements(device, info, out);
}

VKAPI_ATTR VkDeviceAddress VKAPI_CALL vkGetBufferDeviceAddress(VkDevice device, const VkBufferDeviceAddressInfo *info)
{
    if (!info->pNext) {
        BufferRecord *rec = map_get(&g_buffers, (uint64_t)info->buffer);
        if (rec && !rec->sparse && __atomic_load_n(&rec->addr_known, __ATOMIC_ACQUIRE))
            return rec->addr;
        VkDeviceAddress addr = mvk_raw_vkGetBufferDeviceAddress(device, info);
        if (rec && !rec->sparse && addr) {
            rec->addr = addr;
            __atomic_store_n(&rec->addr_known, 1, __ATOMIC_RELEASE);
        }
        return addr;
    }
    return mvk_raw_vkGetBufferDeviceAddress(device, info);
}

static BOOL img_key_of(const VkImageCreateInfo *info, ImgReqKey *key)
{
    if (!info || info->pNext || (info->flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT) ||
        info->sharingMode != VK_SHARING_MODE_EXCLUSIVE)
        return FALSE;
    *key = (ImgReqKey){
        info->flags,        (uint32_t)info->imageType, (uint32_t)info->format,       info->extent.width,
        info->extent.height, info->extent.depth,        info->mipLevels,              info->arrayLayers,
        (uint32_t)info->samples, (uint32_t)info->tiling, info->usage,                 (uint32_t)info->sharingMode,
        (uint32_t)info->initialLayout,
    };
    return TRUE;
}

static BOOL img_req_lookup(MvkDeviceCache *c, const ImgReqKey *key, VkMemoryRequirements *out)
{
    uint32_t h = hash_bytes(key, sizeof(*key));
    BOOL hit = FALSE;
    AcquireSRWLockShared(&c->lock);
    if (c->img_reqs) {
        for (uint32_t step = 0; step < 32; step++) {
            ImgReqEntry *e = &c->img_reqs[(h + step) & (REQ_SLOTS - 1)];
            if (!e->used)
                break;
            if (memcmp(&e->key, key, sizeof(*key)) == 0) {
                *out = e->req;
                hit = TRUE;
                break;
            }
        }
    }
    ReleaseSRWLockShared(&c->lock);
    return hit;
}

static void img_req_store(MvkDeviceCache *c, const ImgReqKey *key, const VkMemoryRequirements *req)
{
    uint32_t h = hash_bytes(key, sizeof(*key));
    AcquireSRWLockExclusive(&c->lock);
    if (!c->img_reqs)
        c->img_reqs = zalloc(REQ_SLOTS * sizeof(*c->img_reqs));
    if (c->img_reqs) {
        if (c->img_reqs_used >= REQ_SLOTS / 2) {
            memset(c->img_reqs, 0, REQ_SLOTS * sizeof(*c->img_reqs));
            c->img_reqs_used = 0;
        }
        for (uint32_t step = 0; step < 32; step++) {
            ImgReqEntry *e = &c->img_reqs[(h + step) & (REQ_SLOTS - 1)];
            if (!e->used || memcmp(&e->key, key, sizeof(*key)) == 0) {
                if (!e->used)
                    c->img_reqs_used++;
                e->used = 1;
                e->key = *key;
                e->req = *req;
                break;
            }
        }
    }
    ReleaseSRWLockExclusive(&c->lock);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice device, const VkImageCreateInfo *info,
                                             const VkAllocationCallbacks *allocator, VkImage *image)
{
    VkResult r = mvk_raw_vkCreateImage(device, info, allocator, image);
    if (r == VK_SUCCESS && *image) {
        ImageRecord *rec = zalloc(sizeof(*rec));
        if (rec) {
            rec->key_valid = img_key_of(info, &rec->key) ? 1 : 0;
            map_put(&g_images, (uint64_t)*image, rec);
        }
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks *allocator)
{
    if (image)
        zfree(map_take(&g_images, (uint64_t)image));
    mvk_raw_vkDestroyImage(device, image, allocator);
}

VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice device, VkImage image, VkMemoryRequirements *out)
{
    ImageRecord *rec = map_get(&g_images, (uint64_t)image);
    if (rec && __atomic_load_n(&rec->req_known, __ATOMIC_ACQUIRE)) {
        *out = rec->req;
        return;
    }
    MvkDeviceCache *c = rec && rec->key_valid ? device_cache(device) : nullptr;
    if (c && img_req_lookup(c, &rec->key, out)) {
        rec->req = *out;
        __atomic_store_n(&rec->req_known, 1, __ATOMIC_RELEASE);
        return;
    }
    mvk_raw_vkGetImageMemoryRequirements(device, image, out);
    if (rec) {
        rec->req = *out;
        __atomic_store_n(&rec->req_known, 1, __ATOMIC_RELEASE);
        if (c)
            img_req_store(c, &rec->key, out);
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements2(VkDevice device, const VkImageMemoryRequirementsInfo2 *info,
                                                         VkMemoryRequirements2 *out)
{
    if (!info->pNext && !out->pNext) {
        vkGetImageMemoryRequirements(device, info->image, &out->memoryRequirements);
        return;
    }
    mvk_raw_vkGetImageMemoryRequirements2(device, info, out);
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceImageMemoryRequirements(VkDevice device,
                                                              const VkDeviceImageMemoryRequirements *info,
                                                              VkMemoryRequirements2 *out)
{
    ImgReqKey key;
    if (!info->pNext && !out->pNext && img_key_of(info->pCreateInfo, &key)) {
        MvkDeviceCache *c = device_cache(device);
        if (c && img_req_lookup(c, &key, &out->memoryRequirements))
            return;
        mvk_raw_vkGetDeviceImageMemoryRequirements(device, info, out);
        if (c)
            img_req_store(c, &key, &out->memoryRequirements);
        return;
    }
    mvk_raw_vkGetDeviceImageMemoryRequirements(device, info, out);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo *info,
                                                  const VkAllocationCallbacks *allocator, VkRenderPass *render_pass)
{
    VkResult r = mvk_raw_vkCreateRenderPass(device, info, allocator, render_pass);
    if (r == VK_SUCCESS && *render_pass) {
        RenderPassRecord *rec = zalloc(sizeof(*rec));
        if (rec)
            map_put(&g_render_passes, (uint64_t)*render_pass, rec);
    }
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2 *info,
                                                   const VkAllocationCallbacks *allocator, VkRenderPass *render_pass)
{
    VkResult r = mvk_raw_vkCreateRenderPass2(device, info, allocator, render_pass);
    if (r == VK_SUCCESS && *render_pass) {
        RenderPassRecord *rec = zalloc(sizeof(*rec));
        if (rec)
            map_put(&g_render_passes, (uint64_t)*render_pass, rec);
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyRenderPass(VkDevice device, VkRenderPass render_pass,
                                               const VkAllocationCallbacks *allocator)
{
    if (render_pass)
        zfree(map_take(&g_render_passes, (uint64_t)render_pass));
    mvk_raw_vkDestroyRenderPass(device, render_pass, allocator);
}

VKAPI_ATTR void VKAPI_CALL vkGetRenderAreaGranularity(VkDevice device, VkRenderPass render_pass,
                                                      VkExtent2D *granularity)
{
    RenderPassRecord *rec = map_get(&g_render_passes, (uint64_t)render_pass);
    if (rec && __atomic_load_n(&rec->gran_known, __ATOMIC_ACQUIRE)) {
        *granularity = rec->gran;
        return;
    }
    mvk_raw_vkGetRenderAreaGranularity(device, render_pass, granularity);
    if (rec) {
        rec->gran = *granularity;
        __atomic_store_n(&rec->gran_known, 1, __ATOMIC_RELEASE);
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceGroupPeerMemoryFeatures(VkDevice device, uint32_t heap_index,
                                                              uint32_t local_device_index, uint32_t remote_device_index,
                                                              VkPeerMemoryFeatureFlags *features)
{
    MvkDeviceCache *c = device_cache(device);
    if (c) {
        AcquireSRWLockShared(&c->lock);
        for (uint32_t i = 0; i < c->peer_mem_count; i++) {
            const PeerMemEntry *e = &c->peer_mem[i];
            if (e->heap_index == heap_index && e->local_index == local_device_index &&
                e->remote_index == remote_device_index) {
                *features = e->features;
                ReleaseSRWLockShared(&c->lock);
                return;
            }
        }
        ReleaseSRWLockShared(&c->lock);
    }
    mvk_raw_vkGetDeviceGroupPeerMemoryFeatures(device, heap_index, local_device_index, remote_device_index, features);
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        BOOL dup = FALSE;
        for (uint32_t i = 0; i < c->peer_mem_count; i++)
            if (c->peer_mem[i].heap_index == heap_index && c->peer_mem[i].local_index == local_device_index &&
                c->peer_mem[i].remote_index == remote_device_index)
                dup = TRUE;
        if (!dup && c->peer_mem_count < 64) {
            if (c->peer_mem_count == c->peer_mem_cap) {
                uint32_t cap = c->peer_mem_cap ? c->peer_mem_cap * 2 : 16;
                PeerMemEntry *list = zalloc(cap * sizeof(*list));
                if (list) {
                    if (c->peer_mem) {
                        memcpy(list, c->peer_mem, c->peer_mem_count * sizeof(*list));
                        zfree(c->peer_mem);
                    }
                    c->peer_mem = list;
                    c->peer_mem_cap = cap;
                }
            }
            if (c->peer_mem_count < c->peer_mem_cap)
                c->peer_mem[c->peer_mem_count++] =
                    (PeerMemEntry){heap_index, local_device_index, remote_device_index, *features};
        }
        ReleaseSRWLockExclusive(&c->lock);
    }
}
