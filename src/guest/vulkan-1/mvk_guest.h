/* vulkan-1.dll: the guest vulkan api, run by the host driver over the mime/mvk_wire.h wire. */
#ifndef MVK_GUEST_H
#define MVK_GUEST_H

#include <mime/nt.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>

#define VK_USE_PLATFORM_WIN32_KHR 1
#include <mime/mvk_wire.h>
#include <vulkan/vulkan_win32.h>

#include "mvk_protocol.h"
#include "mvk_guest_out.h"

#define MVK_LOADER_MAGIC 0x01CDC0DEu

/* every dispatchable object: what loaders expect first, then the wire id. */
typedef struct MvkObject {
    uintptr_t loader_magic;
    uint64_t id;
} MvkObject;

struct VkInstance_T {
    MvkObject obj;
    uint32_t api_version;
    uint32_t physical_count;
    struct VkPhysicalDevice_T *physical[16];
};

typedef struct MvkPhysicalCache MvkPhysicalCache;

struct VkPhysicalDevice_T {
    MvkObject obj;
    VkInstance instance;
    VkPhysicalDeviceProperties properties;
    VkPhysicalDeviceMemoryProperties memory;
    uint32_t memory_known;
    MvkPhysicalCache *cache;
};

struct VkQueue_T {
    MvkObject obj;
    VkDevice device;
    uint32_t family, index, flags;
    struct VkQueue_T *next;
    /* the timeline semaphore its fenced submits signal, see vkQueueSubmit: 1 made, -1 none, 0 not tried. */
    int fence_state;
    int fence_slot;
    uint64_t fence_timeline, fence_value;
};

typedef struct MvkDeviceCache MvkDeviceCache;

struct VkDevice_T {
    MvkObject obj;
    VkPhysicalDevice physical;
    struct VkQueue_T *queues;
    MvkDeviceCache *cache;
};

struct MvkCommandPool;

#define MVK_BEGIN_MAX 512

struct VkCommandBuffer_T {
  MvkObject obj;
  VkDevice device;
  struct MvkCommandPool *pool;
  struct VkCommandBuffer_T *pool_next;
  MvkStreamChunk *cur_chunk;
  struct BufferUpdate *last_update;
  const MvkPushConstants *last_push;
  uint64_t bound_pipeline[2];
  uint64_t index_buffer, index_offset;
  uint64_t vb_buffer, vb_offset, vb_size, vb_stride;
  uint32_t index_type, vb_first;
  VkViewport viewport;
  VkRect2D scissor;
  uint8_t has_index, has_viewport, has_scissor, vb_valid;
  uint64_t bytes;
  BOOLEAN secondary;
  BOOLEAN recording;
  BOOLEAN active;
  BOOLEAN failed;
  BOOLEAN continuing;
  uint32_t chunk_limit;
  uint32_t batch;
  struct Chunk *first, *cur, *last;
  uint64_t read_serial;
  uint8_t *scratch;
  size_t scratch_size;
  uint32_t begin_size;
  _Alignas(8) uint8_t begin[MVK_BEGIN_MAX]; /* the encoded begin info. */
};

/* main.c: the connection and calls. */
BOOL mvk_connect(void);
uint64_t mvk_new_id(void);
void mvk_free_id(uint64_t id);
MvkEncoder *mvk_call_begin(uint32_t op);

static inline MvkEncoder *mvk_device_begin(VkDevice device, uint32_t op)
{
  MvkEncoder *e = mvk_call_begin(op);
  if (e)
    ((MvkCallHeader *)e->start)->device = (uint32_t)device->obj.id;
  return e;
}

uint64_t mvk_call_end(MvkEncoder *e);
MvkDecoder *mvk_call_wait(MvkEncoder *e);
MvkDecoder *mvk_call_try_wait(MvkEncoder *e);
VKAPI_ATTR VkResult VKAPI_CALL vkMxPollSemaphore(
  VkDevice device, VkSemaphore semaphore, uint64_t target, uint64_t *value
);
void mvk_call_done(MvkDecoder *d);
uint64_t mvk_last_serial(void);
void mvk_wait_serial(uint64_t serial);
uint64_t mvk_events(void);
void mvk_wait_events_enter(void);
void mvk_wait_events_leave(void);
/* header slots of mirrored timeline semaphores. */
volatile uint64_t *mvk_mirrors(void);
uint64_t mvk_done_serial(void);
BOOL mvk_stream_ready(uint64_t serial, uint64_t done);
BOOL mvk_can_segment(void);
BOOL mvk_lost(void);
/* the process allocated or freed device memory, so a budget read before is stale. */
void mvk_memory_changed(void);
/* Finite wait deadlines and remaining intervals use 100 ns units. */
uint64_t mvk_deadline(uint64_t timeout_ns);
uint64_t mvk_remaining(uint64_t deadline);
BOOL mvk_wait_events(uint64_t seen, uint64_t deadline, ULONG max_ms, BOOL spin);

/*
 * the pause of a spin that waits for the host, round by round. the host's processor counts the pauses that follow
 * each other within 128 cycles and, at 3000, leaves the guest to look for the holder of a lock. such a wait has
 * none, and rows of pauses with a gap between never get there.
 */
static inline void mvk_spin(unsigned round)
{
#if defined(__x86_64__) || defined(__i386__)
    if (round % 64 == 63) {
        for (uint64_t since = __builtin_ia32_rdtsc(); __builtin_ia32_rdtsc() - since < 512;)
            ;
        return;
    }
#endif
    YieldProcessor();
}

/*
 * Waits a moment for the host to write a value. The core rests meanwhile and
 * goes on some 200 ns after the write, where it has mwaitx.
 */
static inline void mvk_rest(volatile uint64_t *at, uint64_t old,
                            unsigned round)
{
#if defined(__x86_64__) || defined(__i386__)
  static int known;
  int rests = __atomic_load_n(&known, __ATOMIC_RELAXED);
  if (!rests) {
    uint32_t a = 0x80000001, b, c = 0, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    rests = c >> 29 & 1 ? 1 : -1;
    __atomic_store_n(&known, rests, __ATOMIC_RELAXED);
  }
  if (rests > 0 && round >= 32) {
    __asm__ volatile("monitorx" ::"a"(at), "c"(0), "d"(0) : "memory");
    if (__atomic_load_n(at, __ATOMIC_ACQUIRE) == old)
      __asm__ volatile("mwaitx" ::"a"(0), "b"(12000), "c"(2) : "memory");
    return;
  }
#endif
  mvk_spin(round);
}

void *mvk_block_alloc(SIZE_T size, ULONG64 *pa);
void mvk_block_free(void *base);
void mvk_block_free_after(void *base, uint64_t serial);
void mvk_log(const char *fmt, ...);

/* input chains are encoded, output chains are described then filled. */
void mvk_put_chain(MvkEncoder *e, const void *next);
void mvk_put_out_shape(MvkEncoder *e, const VkBaseOutStructure *s);
void mvk_out_chain(MvkDecoder *d, void *next);
void mvk_out_chain_struct(MvkDecoder *d, VkBaseOutStructure *s);
void mvk_skip_pointer(MvkDecoder *d);
uint64_t mvk_dispatch_id(const void *object);

/* commands go to the command buffer's stream. */
int mvk_cmd_spill(MvkEncoder *e, size_t n);
MvkStreamChunk *mvk_cmd_next(VkCommandBuffer buffer, uint32_t size);
void mvk_cmd_end_slow(VkCommandBuffer buffer, MvkEncoder *e);

static inline MvkStreamChunk *mvk_cmd_chunk(VkCommandBuffer buffer,
                                            uint32_t size)
{
  if (__builtin_expect(!buffer || !buffer->recording, 0))
    return nullptr;

  const uint32_t cap = MVK_STREAM_CHUNK - sizeof(MvkStreamChunk);
  if (__builtin_expect(size > cap, 0)) {
    buffer->failed = 1;
    return nullptr;
  }

  MvkStreamChunk *mem = buffer->cur_chunk;
  if (__builtin_expect(!mem || mem->used + size > buffer->chunk_limit, 0))
    return mvk_cmd_next(buffer, size);
  return mem;
}

/* The encoder only lives for the duration of the generated command. */
#define mvk_cmd_begin(buffer, op) mvk_cmd_init(&(MvkEncoder){}, buffer, op)

static inline MvkEncoder *mvk_cmd_init(MvkEncoder *e, VkCommandBuffer buffer,
                                      uint32_t op)
{
  MvkStreamChunk *mem = mvk_cmd_chunk(buffer, 256);
  if (!mem)
    return nullptr;

  /* Invalidate only state this opcode can disturb. */
  if (op == MVK_OP_vkCmdExecuteCommands) {
    buffer->last_push = nullptr;
    buffer->bound_pipeline[0] = 0;
    buffer->bound_pipeline[1] = 0;
    buffer->has_index = 0;
    buffer->has_viewport = 0;
    buffer->has_scissor = 0;
    buffer->vb_valid = 0;
  }
  else if (op == MVK_OP_vkCmdBindShadersEXT) {
    buffer->bound_pipeline[0] = 0;
    buffer->bound_pipeline[1] = 0;
    buffer->has_viewport = 0;
    buffer->has_scissor = 0;
    if (buffer->vb_valid == 2)
      buffer->vb_valid = 0;
  }
  else if (op == MVK_OP_vkCmdSetViewport ||
           op == MVK_OP_vkCmdSetViewportWithCount) {
    buffer->has_viewport = 0;
  }
  else if (op == MVK_OP_vkCmdSetScissor ||
           op == MVK_OP_vkCmdSetScissorWithCount) {
    buffer->has_scissor = 0;
  }
  else if (op == MVK_OP_vkCmdBindIndexBuffer2) {
    buffer->has_index = 0;
  }
  else if (op == MVK_OP_vkCmdBindVertexBuffers ||
           op == MVK_OP_vkCmdBindVertexBuffers2 ||
           op == MVK_OP_vkCmdBindVertexBuffers3KHR) {
    buffer->vb_valid = 0;
  }
  else if (op == MVK_OP_vkCmdPushConstants ||
           op == MVK_OP_vkCmdPushConstants2) {
    buffer->last_push = nullptr;
  }
  uint8_t *at = (uint8_t *)(mem + 1) + mem->used;
  ((MvkStreamCommand *)at)->op = op;
  *e = (MvkEncoder){
    at, at + sizeof(MvkStreamCommand), (uint8_t *)mem + MVK_STREAM_CHUNK,
    0, buffer, mvk_cmd_spill
  };
  return e;
}

static inline void mvk_cmd_end(VkCommandBuffer buffer, MvkEncoder *e)
{
  if (__builtin_expect(e->overflow || e->grow != mvk_cmd_spill, 0)) {
    mvk_cmd_end_slow(buffer, e);
    return;
  }

  /* The end of the chunk is aligned, so the final padding always fits. */
  size_t len = (size_t)(e->p - e->start);
  size_t pad = -len & 7u;
  for (size_t i = 0; i < pad; i++)
    e->p[i] = 0;
  uint32_t size = (uint32_t)(len + pad);
  ((MvkStreamCommand *)e->start)->size = size;
  buffer->cur_chunk->used += size;
  buffer->bytes += size;
}

typedef struct MvkProc {
    const char *name;
    PFN_vkVoidFunction fn;
    /* its first argument is a physical device, set in the generated table only. */
    int physical;
} MvkProc;
extern const MvkProc mvk_procs[];
extern const size_t mvk_proc_count;
/* video.c: private commands. */
extern const MvkProc mvk_video_procs[];
/* share.c: memory and semaphores shared with other processes' devices. */
extern const MvkProc mvk_share_procs[];
extern const MvkProc mvk_wsi_procs[];

/* generated entry points the hand written ones extend. */
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkCmdBindVertexBuffers(
  VkCommandBuffer buffer, uint32_t first, uint32_t count,
  const VkBuffer *buffers, const VkDeviceSize *offsets
);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkCmdSetViewport(
  VkCommandBuffer buffer, uint32_t first, uint32_t count,
  const VkViewport *viewports
);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkCmdSetScissor(
  VkCommandBuffer buffer, uint32_t first, uint32_t count,
  const VkRect2D *scissors
);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkCmdBindDescriptorSets(
  VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipelineLayout layout,
  uint32_t first, uint32_t count, const VkDescriptorSet *sets,
  uint32_t dynamic_count, const uint32_t *dynamic_offsets
);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkCmdBindVertexBuffers2(
  VkCommandBuffer buffer, uint32_t first, uint32_t count,
  const VkBuffer *buffers, const VkDeviceSize *offsets,
  const VkDeviceSize *sizes, const VkDeviceSize *strides
);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkCmdPushDescriptorSet(
  VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipelineLayout layout,
  uint32_t set, uint32_t count, const VkWriteDescriptorSet *writes
);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkCmdPushConstants(
  VkCommandBuffer buffer, VkPipelineLayout layout, VkShaderStageFlags stages,
  uint32_t offset, uint32_t size, const void *values
);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkCmdPipelineBarrier2(
  VkCommandBuffer buffer, const VkDependencyInfo *info
);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physical,
                                                                       VkPhysicalDeviceMemoryProperties *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physical,
                                                                        VkPhysicalDeviceMemoryProperties2 *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceProperties(VkPhysicalDevice physical,
                                                                 VkPhysicalDeviceProperties *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceProperties2(VkPhysicalDevice physical,
                                                                  VkPhysicalDeviceProperties2 *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceFeatures(VkPhysicalDevice physical,
                                                               VkPhysicalDeviceFeatures *features);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice physical,
                                                                VkPhysicalDeviceFeatures2 *features);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice physical, VkFormat format,
                                                                       VkFormatProperties *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice physical, VkFormat format,
                                                                        VkFormatProperties2 *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physical, uint32_t *count,
                                                                            VkQueueFamilyProperties *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice physical, uint32_t *count,
                                                                             VkQueueFamilyProperties2 *properties);
VKAPI_ATTR VkResult VKAPI_CALL mvk_raw_vkGetPhysicalDeviceImageFormatProperties(
    VkPhysicalDevice physical, VkFormat format, VkImageType type, VkImageTiling tiling, VkImageUsageFlags usage,
    VkImageCreateFlags flags, VkImageFormatProperties *properties);
VKAPI_ATTR VkResult VKAPI_CALL mvk_raw_vkGetPhysicalDeviceImageFormatProperties2(
    VkPhysicalDevice physical, const VkPhysicalDeviceImageFormatInfo2 *info, VkImageFormatProperties2 *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceSparseImageFormatProperties(
    VkPhysicalDevice physical, VkFormat format, VkImageType type, VkSampleCountFlagBits samples,
    VkImageUsageFlags usage, VkImageTiling tiling, uint32_t *count, VkSparseImageFormatProperties *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceSparseImageFormatProperties2(
    VkPhysicalDevice physical, const VkPhysicalDeviceSparseImageFormatInfo2 *info, uint32_t *count,
    VkSparseImageFormatProperties2 *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceExternalBufferProperties(
    VkPhysicalDevice physical, const VkPhysicalDeviceExternalBufferInfo *info, VkExternalBufferProperties *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceExternalFenceProperties(
    VkPhysicalDevice physical, const VkPhysicalDeviceExternalFenceInfo *info, VkExternalFenceProperties *properties);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetPhysicalDeviceExternalSemaphoreProperties(
    VkPhysicalDevice physical, const VkPhysicalDeviceExternalSemaphoreInfo *info,
    VkExternalSemaphoreProperties *properties);
VKAPI_ATTR VkDeviceSize VKAPI_CALL mvk_raw_vkGetPhysicalDeviceDescriptorSizeEXT(VkPhysicalDevice physical,
                                                                                VkDescriptorType type);
VKAPI_ATTR VkResult VKAPI_CALL mvk_raw_vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo *info,
                                                           const VkAllocationCallbacks *allocator, VkCommandPool *pool);
VKAPI_ATTR VkResult VKAPI_CALL mvk_raw_vkCreateDescriptorSetLayout(VkDevice device,
                                                                   const VkDescriptorSetLayoutCreateInfo *info,
                                                                   const VkAllocationCallbacks *allocator,
                                                                   VkDescriptorSetLayout *layout);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkDestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout layout,
                                                                const VkAllocationCallbacks *allocator);
VKAPI_ATTR VkResult VKAPI_CALL mvk_raw_vkCreateBuffer(VkDevice device, const VkBufferCreateInfo *info,
                                                      const VkAllocationCallbacks *allocator, VkBuffer *buffer);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkDestroyBuffer(VkDevice device, VkBuffer buffer,
                                                   const VkAllocationCallbacks *allocator);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetBufferMemoryRequirements(VkDevice device, VkBuffer buffer,
                                                                 VkMemoryRequirements *requirements);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetBufferMemoryRequirements2(VkDevice device,
                                                                  const VkBufferMemoryRequirementsInfo2 *info,
                                                                  VkMemoryRequirements2 *requirements);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetDeviceBufferMemoryRequirements(VkDevice device,
                                                                       const VkDeviceBufferMemoryRequirements *info,
                                                                       VkMemoryRequirements2 *requirements);
VKAPI_ATTR VkDeviceAddress VKAPI_CALL mvk_raw_vkGetBufferDeviceAddress(VkDevice device,
                                                                       const VkBufferDeviceAddressInfo *info);
VKAPI_ATTR VkResult VKAPI_CALL mvk_raw_vkCreateImage(VkDevice device, const VkImageCreateInfo *info,
                                                     const VkAllocationCallbacks *allocator, VkImage *image);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkDestroyImage(VkDevice device, VkImage image,
                                                  const VkAllocationCallbacks *allocator);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetImageMemoryRequirements(VkDevice device, VkImage image,
                                                                VkMemoryRequirements *requirements);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetImageMemoryRequirements2(VkDevice device,
                                                                 const VkImageMemoryRequirementsInfo2 *info,
                                                                 VkMemoryRequirements2 *requirements);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetDeviceImageMemoryRequirements(VkDevice device,
                                                                      const VkDeviceImageMemoryRequirements *info,
                                                                      VkMemoryRequirements2 *requirements);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetDescriptorSetLayoutSizeEXT(VkDevice device, VkDescriptorSetLayout layout,
                                                                   VkDeviceSize *size);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetDescriptorSetLayoutBindingOffsetEXT(VkDevice device,
                                                                            VkDescriptorSetLayout layout,
                                                                            uint32_t binding, VkDeviceSize *offset);
VKAPI_ATTR VkResult VKAPI_CALL mvk_raw_vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo *info,
                                                          const VkAllocationCallbacks *allocator,
                                                          VkRenderPass *render_pass);
VKAPI_ATTR VkResult VKAPI_CALL mvk_raw_vkCreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2 *info,
                                                           const VkAllocationCallbacks *allocator,
                                                           VkRenderPass *render_pass);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkDestroyRenderPass(VkDevice device, VkRenderPass render_pass,
                                                       const VkAllocationCallbacks *allocator);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetRenderAreaGranularity(VkDevice device, VkRenderPass render_pass,
                                                              VkExtent2D *granularity);
VKAPI_ATTR void VKAPI_CALL mvk_raw_vkGetDeviceGroupPeerMemoryFeatures(VkDevice device, uint32_t heap_index,
                                                                      uint32_t local_device_index,
                                                                      uint32_t remote_device_index,
                                                                      VkPeerMemoryFeatureFlags *features);


#endif
