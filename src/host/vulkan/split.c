#include "split.h"

#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "await.h"

#define HELPERS_MAX 3
#define HELPER_SPIN_NS 60000u
#define PIECE_MIN 4096u
#define PIECE_SIZE 16384u
#define PIECE_LAST 8192u /* the least at the end of a stream. */
#define PIECES_AT_ONCE 16u
#define PIECES_KEPT 192u
#define LOG_MAX 256u
#define EARLY_MAX 24576u
#define LOG_AT_ONCE 1024
#define NOTE_BITS 16u
#define NOTE_CHUNKS 1024u
#define NOTE_IMAGE (1ull << 60)
#define NOTE_VIEW (2ull << 60)
#define NOTE_POOL (3ull << 60)
#define NOTE_KIND (15ull << 60)
#define PUSH_POINTS 2u
#define PUSH_SETS 4u
#define PUSH_BINDINGS 128u
#define PUSH_WRITES 16u

/* What a command means to the one that cuts the stream. */
enum {
  OP_STOP, /* anything not listed: the rest stays in one piece. */
  OP_PLAIN,
  OP_DRAW,
  OP_STATE,
  OP_LOOSE, /* state that is only ever added to. */
  OP_PUSH,
  OP_SHADERS,
  OP_PASS,
  OP_SUBPASS,
  OP_PASS_END,
  OP_OPEN,
  OP_CLOSE,
  OP_EXECUTE,
};

/* Two pieces of the payload tell which part of the state a command sets. */
enum { KEY_NONE, KEY_WORD, KEY_PAIR };

typedef struct OpRule {
  uint8_t kind;
  uint8_t at, take;
  uint8_t at2, take2;
  bool chained; /* the second word is an extension chain. */
} OpRule;

#define PLAIN(name) [MVK_OP_##name] = {OP_PLAIN}
#define DRAW(name) [MVK_OP_##name] = {OP_DRAW}
#define STATE(name, ...) [MVK_OP_##name] = {OP_STATE, __VA_ARGS__}
#define KIND(name, kind) [MVK_OP_##name] = {kind}

static const OpRule g_rules[MVK_OP_GENERATED_COUNT] = {
  PLAIN(vkCmdCopyBuffer),
  PLAIN(vkCmdCopyImage),
  PLAIN(vkCmdCopyBufferToImage),
  PLAIN(vkCmdCopyImageToBuffer),
  PLAIN(vkCmdUpdateBuffer),
  PLAIN(vkCmdFillBuffer),
  PLAIN(vkCmdPipelineBarrier),
  PLAIN(vkCmdResetQueryPool),
  PLAIN(vkCmdWriteTimestamp),
  PLAIN(vkCmdCopyQueryPoolResults),
  PLAIN(vkCmdClearColorImage),
  PLAIN(vkCmdClearDepthStencilImage),
  PLAIN(vkCmdClearAttachments),
  PLAIN(vkCmdResolveImage),
  PLAIN(vkCmdBlitImage),
  PLAIN(vkCmdSetEvent),
  PLAIN(vkCmdResetEvent),
  PLAIN(vkCmdWaitEvents),
  PLAIN(vkCmdPipelineBarrier2),
  PLAIN(vkCmdWriteTimestamp2),
  PLAIN(vkCmdCopyBuffer2),
  PLAIN(vkCmdCopyImage2),
  PLAIN(vkCmdCopyBufferToImage2),
  PLAIN(vkCmdCopyImageToBuffer2),
  PLAIN(vkCmdSetEvent2),
  PLAIN(vkCmdResetEvent2),
  PLAIN(vkCmdWaitEvents2),
  PLAIN(vkCmdBlitImage2),
  PLAIN(vkCmdResolveImage2),
  PLAIN(vkCmdBuildAccelerationStructuresKHR),
  PLAIN(vkCmdBuildAccelerationStructuresIndirectKHR),
  PLAIN(vkCmdCopyAccelerationStructureKHR),
  PLAIN(vkCmdCopyAccelerationStructureToMemoryKHR),
  PLAIN(vkCmdCopyMemoryToAccelerationStructureKHR),
  PLAIN(vkCmdWriteAccelerationStructuresPropertiesKHR),
  PLAIN(vkCmdWriteBufferMarkerAMD),
  PLAIN(vkCmdWriteBufferMarker2AMD),

  DRAW(vkCmdDraw),
  DRAW(vkCmdDrawIndexed),
  DRAW(vkCmdDrawIndirect),
  DRAW(vkCmdDrawIndexedIndirect),
  DRAW(vkCmdDrawIndirectCount),
  DRAW(vkCmdDrawIndexedIndirectCount),
  DRAW(vkCmdDrawIndirectByteCountEXT),
  DRAW(vkCmdDrawMultiEXT),
  DRAW(vkCmdDrawMultiIndexedEXT),
  DRAW(vkCmdDrawMeshTasksEXT),
  DRAW(vkCmdDrawMeshTasksIndirectEXT),
  DRAW(vkCmdDrawMeshTasksIndirectCountEXT),
  DRAW(vkCmdDispatch),
  DRAW(vkCmdDispatchBase),
  DRAW(vkCmdDispatchIndirect),
  DRAW(vkCmdTraceRaysKHR),
  DRAW(vkCmdTraceRaysIndirectKHR),
  DRAW(vkCmdTraceRaysIndirect2KHR),
  DRAW(vkCmdExecuteGeneratedCommandsEXT),

  STATE(vkCmdBindPipeline, 0, KEY_WORD),
  STATE(vkCmdBindDescriptorSets, 0, KEY_WORD, 16, KEY_PAIR),
  STATE(vkCmdBindDescriptorSets2, 8, KEY_WORD, 24, KEY_PAIR, true),
  STATE(vkCmdPushConstants, 8, KEY_PAIR, 16, KEY_WORD),
  STATE(vkCmdPushConstants2, 16, KEY_PAIR, 24, KEY_WORD, true),
  STATE(vkCmdSetDescriptorBufferOffsetsEXT, 0, KEY_WORD, 16, KEY_PAIR),
  STATE(vkCmdBindDescriptorBufferEmbeddedSamplersEXT, 0, KEY_WORD, 16,
        KEY_WORD),
  STATE(vkCmdBindDescriptorBuffersEXT),
  STATE(vkCmdBindVertexBuffers, 0, KEY_PAIR),
  STATE(vkCmdBindVertexBuffers2, 0, KEY_PAIR),
  STATE(vkCmdBindIndexBuffer),
  STATE(vkCmdBindIndexBuffer2),
  STATE(vkCmdBindTransformFeedbackBuffersEXT, 0, KEY_PAIR),
  STATE(vkCmdSetViewport, 0, KEY_PAIR),
  STATE(vkCmdSetScissor, 0, KEY_PAIR),
  STATE(vkCmdSetViewportWithCount),
  STATE(vkCmdSetScissorWithCount),
  STATE(vkCmdSetLineWidth),
  STATE(vkCmdSetDepthBias),
  STATE(vkCmdSetDepthBias2EXT),
  STATE(vkCmdSetBlendConstants),
  STATE(vkCmdSetDepthBounds),
  STATE(vkCmdSetStencilCompareMask, 0, KEY_WORD),
  STATE(vkCmdSetStencilWriteMask, 0, KEY_WORD),
  STATE(vkCmdSetStencilReference, 0, KEY_WORD),
  STATE(vkCmdSetStencilOp, 0, KEY_WORD),
  STATE(vkCmdSetCullMode),
  STATE(vkCmdSetFrontFace),
  STATE(vkCmdSetPrimitiveTopology),
  STATE(vkCmdSetDepthTestEnable),
  STATE(vkCmdSetDepthWriteEnable),
  STATE(vkCmdSetDepthCompareOp),
  STATE(vkCmdSetDepthBoundsTestEnable),
  STATE(vkCmdSetStencilTestEnable),
  STATE(vkCmdSetRasterizerDiscardEnable),
  STATE(vkCmdSetDepthBiasEnable),
  STATE(vkCmdSetPrimitiveRestartEnable),
  STATE(vkCmdSetLineStipple),
  STATE(vkCmdSetSampleLocationsEXT),
  STATE(vkCmdSetRayTracingPipelineStackSizeKHR),
  STATE(vkCmdSetFragmentShadingRateKHR),
  STATE(vkCmdSetVertexInputEXT),
  STATE(vkCmdSetPatchControlPointsEXT),
  STATE(vkCmdSetLogicOpEXT),
  STATE(vkCmdSetColorWriteEnableEXT),
  STATE(vkCmdSetDepthClampEnableEXT),
  STATE(vkCmdSetPolygonModeEXT),
  STATE(vkCmdSetRasterizationSamplesEXT),
  STATE(vkCmdSetSampleMaskEXT),
  STATE(vkCmdSetAlphaToCoverageEnableEXT),
  STATE(vkCmdSetAlphaToOneEnableEXT),
  STATE(vkCmdSetLogicOpEnableEXT),
  STATE(vkCmdSetColorBlendEnableEXT, 0, KEY_PAIR),
  STATE(vkCmdSetColorBlendEquationEXT, 0, KEY_PAIR),
  STATE(vkCmdSetColorWriteMaskEXT, 0, KEY_PAIR),
  STATE(vkCmdSetColorBlendAdvancedEXT, 0, KEY_PAIR),
  STATE(vkCmdSetTessellationDomainOriginEXT),
  STATE(vkCmdSetRasterizationStreamEXT),
  STATE(vkCmdSetConservativeRasterizationModeEXT),
  STATE(vkCmdSetExtraPrimitiveOverestimationSizeEXT),
  STATE(vkCmdSetDepthClipEnableEXT),
  STATE(vkCmdSetSampleLocationsEnableEXT),
  STATE(vkCmdSetProvokingVertexModeEXT),
  STATE(vkCmdSetLineRasterizationModeEXT),
  STATE(vkCmdSetLineStippleEnableEXT),
  STATE(vkCmdSetDepthClipNegativeOneToOneEXT),
  STATE(vkCmdSetDepthClampRangeEXT),
  STATE(vkCmdSetAttachmentFeedbackLoopEnableEXT),

  KIND(vkCmdPushDescriptorSet, OP_PUSH),
  KIND(vkCmdPushDescriptorSet2, OP_LOOSE),
  KIND(vkCmdBindShadersEXT, OP_SHADERS),
  KIND(vkCmdBeginRendering, OP_PASS),
  KIND(vkCmdBeginRenderPass, OP_PASS),
  KIND(vkCmdBeginRenderPass2, OP_PASS),
  KIND(vkCmdNextSubpass, OP_SUBPASS),
  KIND(vkCmdNextSubpass2, OP_SUBPASS),
  KIND(vkCmdEndRendering, OP_PASS_END),
  KIND(vkCmdEndRendering2KHR, OP_PASS_END),
  KIND(vkCmdEndRenderPass, OP_PASS_END),
  KIND(vkCmdEndRenderPass2, OP_PASS_END),
  KIND(vkCmdBeginQuery, OP_OPEN),
  KIND(vkCmdBeginQueryIndexedEXT, OP_OPEN),
  KIND(vkCmdBeginTransformFeedbackEXT, OP_OPEN),
  KIND(vkCmdBeginConditionalRenderingEXT, OP_OPEN),
  KIND(vkCmdEndQuery, OP_CLOSE),
  KIND(vkCmdEndQueryIndexedEXT, OP_CLOSE),
  KIND(vkCmdEndTransformFeedbackEXT, OP_CLOSE),
  KIND(vkCmdEndConditionalRenderingEXT, OP_CLOSE),
  KIND(vkCmdExecuteCommands, OP_EXECUTE),
};

/* A pool of its own lets any thread record a piece. */
typedef struct MvkPiece {
  struct MvkPiece *next;
  VkCommandPool pool;
  VkCommandBuffer buffer;
  uint32_t family;
} MvkPiece;

typedef struct PassInherit {
  VkRenderPass pass;
  VkFramebuffer framebuffer;
  uint32_t subpass;
  VkRenderingFlags flags;
  uint32_t view_mask;
  uint32_t colors;
  VkFormat color[8];
  VkFormat depth, stencil;
  VkSampleCountFlagBits samples;
} PassInherit;

enum { ITEM_INLINE, ITEM_PASS, ITEM_PIECE };

typedef struct Item {
  struct Item *next;
  struct Item *queued, *before;
  MvkConnection *conn;
  uint8_t kind;
  bool taken;    /* no longer in the queue. */
  bool in_pass;
  bool restores; /* has the state it starts from. */
  bool lost;     /* the piece could not begin. */
  volatile uint64_t done;
  uint32_t reader;
  MvkStreamPart part;
  uint8_t *state;
  size_t state_size, state_cap;
  MvkPiece *piece;
  VkCommandBufferUsageFlags usage;
  PassInherit inherit;
  MvkStreamStatus status;
} Item;

typedef struct Entry {
  const uint8_t *at;
  uint32_t size;
  uint32_t op;
  uint64_t order;
  uint64_t key, key2;
  uint32_t next;
  uint32_t live; /* bindings of a push nothing newer covers. */
} Entry;

/* The newest command for each part of the state. Indexes count from 1. */
typedef struct StateLog {
  Entry *entries;
  uint32_t count, cap;
  uint32_t used;
  uint32_t unused;
  uint64_t order;
  uint32_t head[MVK_OP_GENERATED_COUNT];
  uint32_t pushed[PUSH_POINTS][PUSH_SETS][PUSH_BINDINGS];
  uint8_t *store, *spare;
  size_t store_cap, spare_cap;
  uint32_t *sorted;
  uint32_t sorted_cap;
} StateLog;

enum { PASS_NONE, PASS_DYNAMIC, PASS_OBJECT, PASS_CLOSED };

typedef struct MvkSplit {
  uint64_t *notes[NOTE_CHUNKS];
  uint8_t *arena;

  VkCommandBuffer buffer; /* null while nothing is split. */
  uint32_t family;
  VkCommandBufferUsageFlags usage;
  MvkStreamStatus status;
  MvkPiece *used;

  Item *first, *last;
  Item *items; /* free ones. */
  MvkPiece *pieces;
  uint32_t piece_count;
  bool stale; /* the primary has not the state the log has. */
  bool stopped;

  uint8_t pass;
  bool pass_shared; /* begun in the primary, for pieces to continue. */
  uint32_t depth;
  PassInherit inherit;

  StateLog log;
  const uint8_t *logged;

  /* A short stream stays whole. What it had is kept for the log a long one
   * needs. */
  size_t early, seen;
  bool whole;
  bool behind;
  bool leads; /* the next piece is for the primary, helpers do the others. */
  size_t piece_size;
  _Alignas(8) uint8_t kept[EARLY_MAX];

  uint32_t reader;
  bool sharing[MVK_STREAM_READERS];
  uint32_t reading[MVK_STREAM_READERS];
  volatile uint64_t *readers;
} MvkSplit;

static pthread_mutex_t g_queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_queue_work = PTHREAD_COND_INITIALIZER;
static pthread_once_t g_helpers_once = PTHREAD_ONCE_INIT;
static Item *g_queue_first, *g_queue_last;
static uint64_t g_queued;
static uint32_t g_sleeping;
static uint32_t g_helpers;

/* ---------------------------------------------------------------- pieces. */

static void unqueue(Item *item)
{
  if (item->before)
    item->before->queued = item->queued;
  else
    g_queue_first = item->queued;
  if (item->queued)
    item->queued->before = item->before;
  else
    g_queue_last = item->before;
  item->taken = true;
  __atomic_store_n(&g_queued, g_queued - 1, __ATOMIC_RELEASE);
}

static void enqueue(Item *item)
{
  pthread_mutex_lock(&g_queue_lock);
  item->queued = nullptr;
  item->before = g_queue_last;
  if (g_queue_last)
    g_queue_last->queued = item;
  else
    g_queue_first = item;
  g_queue_last = item;
  __atomic_store_n(&g_queued, g_queued + 1, __ATOMIC_RELEASE);
  bool wake = g_sleeping != 0;
  pthread_mutex_unlock(&g_queue_lock);
  if (wake)
    pthread_cond_signal(&g_queue_work);
}

static bool take(Item *item)
{
  pthread_mutex_lock(&g_queue_lock);
  bool ours = !item->taken;
  if (ours)
    unqueue(item);
  pthread_mutex_unlock(&g_queue_lock);
  return ours;
}

static bool piece_begin(const Item *item)
{
  const MvkDispatch *fn = &item->conn->fn;
  VkDevice device = item->conn->device;
  MvkPiece *piece = item->piece;
  if (piece->pool) {
    if (fn->vkResetCommandPool(device, piece->pool, 0) != VK_SUCCESS)
      return false;
  }
  else {
    VkCommandPoolCreateInfo info = {
      VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .queueFamilyIndex = piece->family
    };
    if (fn->vkCreateCommandPool(device, &info, nullptr, &piece->pool) !=
        VK_SUCCESS)
      return false;
  }
  if (!piece->buffer) {
    VkCommandBufferAllocateInfo info = {
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, piece->pool,
      VK_COMMAND_BUFFER_LEVEL_SECONDARY, 1
    };
    if (fn->vkAllocateCommandBuffers(device, &info, &piece->buffer) !=
        VK_SUCCESS)
      return false;
  }

  const PassInherit *pass = &item->inherit;
  VkCommandBufferInheritanceRenderingInfo rendering = {
    VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO, nullptr,
    pass->flags, pass->view_mask, pass->colors, pass->color, pass->depth,
    pass->stencil, pass->samples
  };
  VkCommandBufferInheritanceInfo inherit = {
    VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO
  };
  VkCommandBufferBeginInfo begin = {
    VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, item->usage,
    &inherit
  };
  if (item->in_pass) {
    begin.flags |= VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
    if (pass->pass) {
      inherit.renderPass = pass->pass;
      inherit.subpass = pass->subpass;
      inherit.framebuffer = pass->framebuffer;
    }
    else {
      inherit.pNext = &rendering;
    }
  }
  return fn->vkBeginCommandBuffer(piece->buffer, &begin) == VK_SUCCESS;
}

/* A command the state no longer needs may name what is gone. */
static void restore_state(MvkStreamState *st, const Item *item)
{
  MvkStreamStatus status = st->status;
  for (size_t at = 0; at < item->state_size;) {
    MvkStreamCommand h;
    memcpy(&h, item->state + at, sizeof(h));
    MvkStreamPart part = {item->state + at, h.size};
    mvk_run_stream(st, &part);
    st->status.failed = status.failed;
    at += h.size;
  }
  st->status.in_rendering = status.in_rendering;
}

static void record_piece(Item *item, uint8_t *arena)
{
  if (piece_begin(item)) {
    MvkStreamState st = {
      item->conn, item->piece->buffer, arena, ARENA_SIZE, {.open = true}
    };
    if (item->restores)
      restore_state(&st, item);
    mvk_run_stream(&st, &item->part);
    item->status = st.status;
    VkResult result =
      item->conn->fn.vkEndCommandBuffer(item->piece->buffer);
    if (result != VK_SUCCESS) {
      mime_warn("vulkan: vkEndCommandBuffer failed: %d", result);
      item->lost = true;
    }
  }
  else {
    item->lost = true;
  }
  __atomic_store_n(&item->done, 1, __ATOMIC_RELEASE);
}

static Item *next_piece(void)
{
  if (!__atomic_load_n(&g_queued, __ATOMIC_ACQUIRE))
    return nullptr;
  pthread_mutex_lock(&g_queue_lock);
  Item *item = g_queue_first;
  if (item)
    unqueue(item);
  pthread_mutex_unlock(&g_queue_lock);
  return item;
}

static void *helper_main(void *arena)
{
  mime_set_thread_name("mime-vk-split");
  mvk_recorder_thread();
  for (;;) {
    Item *item = next_piece();
    if (!item) {
      while (!item && mvk_await(&g_queued, 0, HELPER_SPIN_NS))
        item = next_piece();
    }
    if (!item) {
      pthread_mutex_lock(&g_queue_lock);
      g_sleeping++;
      while (!g_queue_first)
        pthread_cond_wait(&g_queue_work, &g_queue_lock);
      g_sleeping--;
      item = g_queue_first;
      unqueue(item);
      pthread_mutex_unlock(&g_queue_lock);
    }
    record_piece(item, arena);
  }
  return nullptr;
}

static void start_helpers(void)
{
  long count = sysconf(_SC_NPROCESSORS_ONLN) / 4;
  for (long i = 0; i < MIME_MIN(count, HELPERS_MAX); i++) {
    pthread_t thread;
    void *arena = malloc(ARENA_SIZE);
    if (!arena || pthread_create(&thread, nullptr, helper_main, arena)) {
      free(arena);
      break;
    }
    pthread_detach(thread);
    g_helpers++;
  }
}

static MvkPiece *piece_get(MvkSplit *sp)
{
  for (MvkPiece **link = &sp->pieces; *link; link = &(*link)->next) {
    MvkPiece *piece = *link;
    if (piece->family == sp->family) {
      *link = piece->next;
      sp->piece_count--;
      return piece;
    }
  }
  MvkPiece *piece = calloc(1, sizeof(*piece));
  if (piece)
    piece->family = sp->family;
  return piece;
}

static void piece_free(MvkConnection *c, MvkPiece *piece)
{
  if (piece->pool)
    c->fn.vkDestroyCommandPool(c->device, piece->pool, nullptr);
  free(piece);
}

static void piece_put(MvkConnection *c, MvkPiece *piece)
{
  MvkSplit *sp = c->split;
  if (sp->piece_count >= PIECES_KEPT) {
    piece_free(c, piece);
    return;
  }
  piece->next = sp->pieces;
  sp->pieces = piece;
  sp->piece_count++;
}

/* ----------------------------------------------------------------- state. */

static Entry *log_add(StateLog *log, uint32_t *index)
{
  uint32_t i = log->unused;
  if (i) {
    log->unused = log->entries[i - 1].next;
  }
  else {
    if (log->count == log->cap) {
      uint32_t cap = log->cap ? log->cap * 2 : 128;
      Entry *entries = realloc(log->entries, cap * sizeof(*entries));
      if (!entries)
        abort();
      log->entries = entries;
      log->cap = cap;
    }
    i = ++log->count;
  }
  Entry *entry = &log->entries[i - 1];
  *entry = (Entry){};
  log->used++;
  *index = i;
  return entry;
}

static inline void log_set(StateLog *log, Entry *entry, const uint8_t *at,
                    MvkStreamCommand h)
{
  entry->at = at;
  entry->size = h.size;
  entry->op = h.op;
  entry->order = ++log->order;
}

static inline void log_keyed(StateLog *log, const uint8_t *at, MvkStreamCommand h,
                      uint64_t key, uint64_t key2)
{
  uint32_t i = log->head[h.op];
  for (; i; i = log->entries[i - 1].next) {
    Entry *entry = &log->entries[i - 1];
    if (entry->key == key && entry->key2 == key2) {
      log_set(log, entry, at, h);
      return;
    }
  }
  Entry *entry = log_add(log, &i);
  log_set(log, entry, at, h);
  entry->key = key;
  entry->key2 = key2;
  entry->next = log->head[h.op];
  log->head[h.op] = i;
}

static void log_loose(StateLog *log, const uint8_t *at, MvkStreamCommand h)
{
  uint32_t i;
  log_set(log, log_add(log, &i), at, h);
}

/* Payloads are made of 8 byte units, and so are the places of keys. */
static inline uint64_t key_of(const uint8_t *payload, size_t size,
                              uint32_t at, uint32_t take)
{
  static const uint64_t masks[] = {0, UINT32_MAX, UINT64_MAX};
  uint64_t key = 0;
  if (at + sizeof(key) <= size)
    memcpy(&key, payload + at, sizeof(key));
  return key & masks[take];
}

/* A push stays until newer ones cover every binding it wrote. */
static void log_push(StateLog *log, const uint8_t *at, MvkStreamCommand h)
{
  const size_t first = sizeof(h) + offsetof(MvkPushBuffer, binding);
  const size_t stride = 64;
  MvkPushBuffer push;
  if (h.size < sizeof(h) + sizeof(push))
    return;
  memcpy(&push, at + sizeof(h), sizeof(push));
  uint32_t *slots[PUSH_WRITES];
  uint32_t count = push.writes;
  bool known = count && count <= PUSH_WRITES && push.has_writes &&
    push.point < PUSH_POINTS && push.set < PUSH_SETS &&
    h.size == sizeof(h) + sizeof(push) + (count - 1) * stride;
  for (uint32_t i = 0; known && i < count; i++) {
    struct {
      uint32_t binding, element, count, type, has_images, has_buffers;
    } w;
    memcpy(&w, at + first + i * stride, sizeof(w));
    known = w.binding < PUSH_BINDINGS && !w.element && w.count == 1 &&
      !w.has_images && w.has_buffers;
    if (known)
      slots[i] = &log->pushed[push.point][push.set][w.binding];
    for (uint32_t j = 0; known && j < i; j++)
      known = slots[j] != slots[i];
  }
  if (!known) {
    log_loose(log, at, h);
    return;
  }

  uint32_t index = 0;
  for (uint32_t i = 0; i < count; i++) {
    uint32_t old = *slots[i];
    if (!old)
      continue;
    Entry *entry = &log->entries[old - 1];
    if (--entry->live)
      continue;
    if (!index) {
      index = old;
      continue;
    }
    entry->size = 0;
    entry->next = log->unused;
    log->unused = old;
    log->used--;
  }
  Entry *entry = index ? &log->entries[index - 1] : log_add(log, &index);
  log_set(log, entry, at, h);
  entry->live = count;
  for (uint32_t i = 0; i < count; i++)
    *slots[i] = index;
}

static void log_shaders(StateLog *log, const uint8_t *at, MvkStreamCommand h)
{
  uint32_t head[2];
  const uint8_t *in = at + sizeof(h);
  size_t size = h.size - sizeof(h);
  if (size < sizeof(head))
    return;
  memcpy(head, in, sizeof(head));
  if (!head[1] || head[0] > 8 || size < sizeof(head) + head[0] * 4) {
    log_loose(log, at, h);
    return;
  }
  uint64_t key = 0;
  for (uint32_t i = 0; i < head[0]; i++) {
    uint32_t stage;
    memcpy(&stage, in + sizeof(head) + i * 4, sizeof(stage));
    key = key << 8 | (stage ? (uint32_t)__builtin_ctz(stage) + 1 : 0);
  }
  log_keyed(log, at, h, key, head[0]);
}

/* Takes in commands from at on, stops after the one that reaches until. */
static const uint8_t *log_part(StateLog *log, const uint8_t *at,
                               const uint8_t *until, const uint8_t *end)
{
  while (at < until) {
    MvkStreamCommand h;
    memcpy(&h, at, sizeof(h));
    if (h.op >= MVK_OP_GENERATED_COUNT || h.size < sizeof(h) ||
        (h.size & 7) || h.size > (size_t)(end - at))
      break;
    const OpRule *rule = &g_rules[h.op];
    const uint8_t *in = at + sizeof(h);
    size_t size = h.size - sizeof(h);
    switch (rule->kind) {
    case OP_STATE: {
      uint32_t chain = 0;
      if (rule->chained && size >= 8)
        memcpy(&chain, in + 4, sizeof(chain));
      if (chain)
        log_loose(log, at, h);
      else
        log_keyed(log, at, h, key_of(in, size, rule->at, rule->take),
                  key_of(in, size, rule->at2, rule->take2));
      break;
    }
    case OP_LOOSE:
      log_loose(log, at, h);
      break;
    case OP_PUSH:
      log_push(log, at, h);
      break;
    case OP_SHADERS:
      log_shaders(log, at, h);
      break;
    default:
      break;
    }
    at += h.size;
  }
  return at;
}

static void log_until(MvkSplit *sp, const uint8_t *end)
{
  log_part(&sp->log, sp->logged, end, end);
  sp->logged = end;
}

/* Lists the entries in the order they were recorded and sums their sizes. */
static uint32_t log_sort(StateLog *log, size_t *bytes)
{
  if (log->sorted_cap < log->count) {
    uint32_t *sorted = realloc(log->sorted, log->cap * sizeof(*sorted));
    if (!sorted)
      abort();
    log->sorted = sorted;
    log->sorted_cap = log->cap;
  }
  uint32_t n = 0;
  *bytes = 0;
  for (uint32_t i = 0; i < log->count; i++) {
    const Entry *entry = &log->entries[i];
    if (!entry->size)
      continue;
    *bytes += entry->size;
    uint32_t at = n++;
    for (; at && log->entries[log->sorted[at - 1]].order > entry->order; at--)
      log->sorted[at] = log->sorted[at - 1];
    log->sorted[at] = i;
  }
  return n;
}

static bool room(uint8_t **data, size_t *cap, size_t need)
{
  if (*cap >= need)
    return true;
  size_t size = MIME_MAX(need, *cap * 2);
  uint8_t *p = realloc(*data, size);
  if (!p)
    return false;
  *data = p;
  *cap = size;
  return true;
}

static void log_copy(MvkSplit *sp, Item *item)
{
  StateLog *log = &sp->log;
  size_t bytes;
  uint32_t n = log_sort(log, &bytes);
  if (!room(&item->state, &item->state_cap, bytes))
    abort();
  item->state_size = 0;
  for (uint32_t i = 0; i < n; i++) {
    const Entry *entry = &log->entries[log->sorted[i]];
    memcpy(item->state + item->state_size, entry->at, entry->size);
    /* the guest can still write the size it has in the stream. */
    MvkStreamCommand h = {entry->op, entry->size};
    memcpy(item->state + item->state_size, &h, sizeof(h));
    item->state_size += entry->size;
  }
  item->restores = true;
}

/* The guest takes its stream back, what the log needs moves out of it. */
static void log_keep(StateLog *log)
{
  size_t bytes = 0;
  for (uint32_t i = 0; i < log->count; i++)
    bytes += log->entries[i].size;
  if (!room(&log->spare, &log->spare_cap, bytes))
    abort();
  uint8_t *to = log->spare;
  for (uint32_t i = 0; i < log->count; i++) {
    Entry *entry = &log->entries[i];
    if (!entry->size)
      continue;
    memcpy(to, entry->at, entry->size);
    entry->at = to;
    to += entry->size;
  }
  log->spare = log->store;
  log->store = to - bytes;
  size_t cap = log->spare_cap;
  log->spare_cap = log->store_cap;
  log->store_cap = cap;
}

static void log_clear(StateLog *log)
{
  log->count = log->used = log->unused = 0;
  memset(log->head, 0, sizeof(log->head));
  memset(log->pushed, 0, sizeof(log->pushed));
}

/* ----------------------------------------------------- what passes render to. */

static uint64_t note_of(const MvkSplit *sp, uint64_t id)
{
  uint64_t chunk = id >> NOTE_BITS;
  if (chunk >= NOTE_CHUNKS || !sp->notes[chunk])
    return 0;
  return sp->notes[chunk][id & ((1u << NOTE_BITS) - 1)];
}

static void note_set(MvkSplit *sp, uint64_t id, uint64_t note)
{
  uint64_t chunk = id >> NOTE_BITS;
  if (!id || chunk >= NOTE_CHUNKS)
    return;
  if (!sp->notes[chunk]) {
    if (!note)
      return;
    sp->notes[chunk] = calloc(1u << NOTE_BITS, sizeof(uint64_t));
    if (!sp->notes[chunk])
      return;
  }
  sp->notes[chunk][id & ((1u << NOTE_BITS) - 1)] = note;
}

/* What was noted of an object, 0 when it is of another kind. */
static uint64_t note_of_handle(MvkConnection *c, uint64_t handle,
                               uint64_t kind)
{
  MvkEncoder e = {.owner = c};
  uint64_t note = handle ? note_of(c->split, mvk_host_id(&e, handle)) : 0;
  return (note & NOTE_KIND) == kind ? note & ~NOTE_KIND : 0;
}

static MvkSplit *split_of(MvkConnection *c)
{
  if (c->split || !c->splits)
    return c->split;
  MvkSplit *sp = calloc(1, sizeof(*sp));
  if (!sp)
    return nullptr;
  sp->arena = malloc(ARENA_SIZE);
  if (!sp->arena) {
    free(sp);
    return nullptr;
  }
  sp->readers = c->header->reading;
  c->split = sp;
  return sp;
}

void mvk_split_note(const MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkSplit *sp = split_of(c);
  if (!sp || call->in.error)
    return;
  MvkDecoder d = {
    call->in.start, call->in.start, call->in.end, 0, c, call->in.arena, 0,
    call->in.arena_size
  };
  mvk_get_u64(&d);
  uint64_t id = 0, note = 0;
  switch (call->header.op) {
  case MVK_OP_vkDestroyImage:
  case MVK_OP_vkDestroyImageView:
    id = mvk_get_u64(&d);
    break;
  case MVK_OP_vkCreateImage: {
    VkImageCreateInfo info;
    if (!mvk_get_u32(&d))
      return;
    mvk_get_VkImageCreateInfo(&d, &info);
    id = mvk_get_u64(&d);
    note = NOTE_IMAGE | info.samples;
    break;
  }
  case MVK_OP_vkCreateImageView: {
    VkImageViewCreateInfo info;
    if (!mvk_get_u32(&d))
      return;
    mvk_get_VkImageViewCreateInfo(&d, &info);
    id = mvk_get_u64(&d);
    uint64_t samples = note_of_handle(c, (uint64_t)info.image, NOTE_IMAGE);
    note = NOTE_VIEW | (samples ? samples : 1) << 32 | (uint32_t)info.format;
    break;
  }
  case MVK_OP_vkCreateCommandPool: {
    VkCommandPoolCreateInfo info;
    if (!mvk_get_u32(&d))
      return;
    mvk_get_VkCommandPoolCreateInfo(&d, &info);
    id = mvk_get_u64(&d);
    if (!(info.flags & VK_COMMAND_POOL_CREATE_PROTECTED_BIT))
      note = NOTE_POOL | (info.queueFamilyIndex + 1ull);
    break;
  }
  default:
    return;
  }
  if (!d.error)
    note_set(sp, id, note);
}

/* The guest can still write its stream, a size is read from it only once. */
static MvkDecoder payload(MvkConnection *c, const uint8_t *at,
                          const uint8_t *end)
{
  const uint8_t *in = at + sizeof(MvkStreamCommand);
  return (MvkDecoder){in, in, end, 0, c, c->split->arena, 0, ARENA_SIZE};
}

static bool inherit_view(MvkConnection *c, PassInherit *pass, VkImageView view,
                         VkFormat *format)
{
  uint64_t note = note_of_handle(c, (uint64_t)view, NOTE_VIEW);
  uint32_t samples = (uint32_t)(note >> 32);
  *format = (VkFormat)(uint32_t)note;
  if (!samples || (pass->samples && samples != pass->samples))
    return false;
  pass->samples = samples;
  return true;
}

/* Fills in what a piece has to know of a dynamic pass, false if unknown. */
static bool inherit_rendering(MvkConnection *c, const uint8_t *at,
                              const uint8_t *end)
{
  PassInherit *pass = &c->split->inherit;
  *pass = (PassInherit){};
  MvkDecoder d = payload(c, at, end);
  if (!mvk_get_u32(&d))
    return false;
  VkRenderingInfo info;
  mvk_get_VkRenderingInfo(&d, &info);
  if (d.error || info.pNext || info.colorAttachmentCount > 8)
    return false;

  pass->flags = info.flags | VK_RENDERING_CONTENTS_INLINE_BIT_KHR;
  pass->view_mask = info.viewMask;
  pass->colors = info.pColorAttachments ? info.colorAttachmentCount : 0;
  for (uint32_t i = 0; i < pass->colors; i++) {
    const VkRenderingAttachmentInfo *a = &info.pColorAttachments[i];
    if (a->pNext ||
        (a->imageView &&
         !inherit_view(c, pass, a->imageView, &pass->color[i])))
      return false;
  }
  const VkRenderingAttachmentInfo *depth = info.pDepthAttachment;
  const VkRenderingAttachmentInfo *stencil = info.pStencilAttachment;
  if (depth && (depth->pNext ||
                (depth->imageView &&
                 !inherit_view(c, pass, depth->imageView, &pass->depth))))
    return false;
  if (stencil && (stencil->pNext ||
                  (stencil->imageView &&
                   !inherit_view(c, pass, stencil->imageView,
                                 &pass->stencil))))
    return false;
  return pass->samples != 0;
}

static bool begins_inline(MvkDecoder *d, uint32_t op)
{
  if (op == MVK_OP_vkCmdBeginRenderPass || op == MVK_OP_vkCmdNextSubpass)
    return mvk_get_u32(d) == VK_SUBPASS_CONTENTS_INLINE;
  VkSubpassBeginInfo info;
  if (!mvk_get_u32(d))
    return false;
  mvk_get_VkSubpassBeginInfo(d, &info);
  return info.contents == VK_SUBPASS_CONTENTS_INLINE;
}

/* Tells how the pass that begins at a command can be cut. */
static uint8_t pass_kind(MvkConnection *c, uint32_t op, const uint8_t *at,
                         const uint8_t *end)
{
  MvkSplit *sp = c->split;
  if (op == MVK_OP_vkCmdBeginRendering) {
    const uint32_t keep = VK_RENDERING_SUSPENDING_BIT |
      VK_RENDERING_RESUMING_BIT |
      VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
    uint32_t w[3];
    at += sizeof(MvkStreamCommand);
    if ((size_t)(end - at) < sizeof(w))
      return PASS_CLOSED;
    memcpy(w, at, sizeof(w));
    return w[0] && !w[1] && !(w[2] & keep) ? PASS_DYNAMIC : PASS_CLOSED;
  }

  MvkDecoder d = payload(c, at, end);
  VkRenderPassBeginInfo info;
  if (!mvk_get_u32(&d))
    return PASS_CLOSED;
  mvk_get_VkRenderPassBeginInfo(&d, &info);
  if (d.error || !begins_inline(&d, op) || d.error)
    return PASS_CLOSED;
  sp->inherit = (PassInherit){
    .pass = info.renderPass, .framebuffer = info.framebuffer
  };
  return PASS_OBJECT;
}

/* ------------------------------------------------------------ the primary. */

/* Begins a pass or subpass that takes commands and pieces. */
static void run_pass(MvkConnection *c, const Item *item)
{
  MvkSplit *sp = c->split;
  const MvkDispatch *fn = &c->fn;
  const VkSubpassContents both =
    VK_SUBPASS_CONTENTS_INLINE_AND_SECONDARY_COMMAND_BUFFERS_KHR;
  VkCommandBuffer buffer = sp->buffer;
  MvkStreamCommand h;
  memcpy(&h, item->part.data, sizeof(h));
  MvkDecoder d = payload(c, item->part.data,
                         item->part.data + item->part.size);
  VkRenderPassBeginInfo info;
  VkSubpassBeginInfo begin = {VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO};
  switch (h.op) {
  case MVK_OP_vkCmdBeginRendering: {
    VkRenderingInfo rendering;
    mvk_get_u32(&d);
    mvk_get_VkRenderingInfo(&d, &rendering);
    if (d.error || !fn->vkCmdBeginRendering)
      break;
    rendering.flags |= VK_RENDERING_CONTENTS_INLINE_BIT_KHR |
      VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
    fn->vkCmdBeginRendering(buffer, &rendering);
    sp->status.in_rendering = true;
    break;
  }
  case MVK_OP_vkCmdBeginRenderPass:
    mvk_get_u32(&d);
    mvk_get_VkRenderPassBeginInfo(&d, &info);
    if (!d.error && fn->vkCmdBeginRenderPass)
      fn->vkCmdBeginRenderPass(buffer, &info, both);
    break;
  case MVK_OP_vkCmdBeginRenderPass2:
    mvk_get_u32(&d);
    mvk_get_VkRenderPassBeginInfo(&d, &info);
    mvk_get_u32(&d);
    mvk_get_VkSubpassBeginInfo(&d, &begin);
    begin.contents = both;
    if (!d.error && fn->vkCmdBeginRenderPass2)
      fn->vkCmdBeginRenderPass2(buffer, &info, &begin);
    break;
  case MVK_OP_vkCmdNextSubpass:
    if (fn->vkCmdNextSubpass)
      fn->vkCmdNextSubpass(buffer, both);
    break;
  case MVK_OP_vkCmdNextSubpass2: {
    VkSubpassEndInfo end = {VK_STRUCTURE_TYPE_SUBPASS_END_INFO};
    mvk_get_u32(&d);
    mvk_get_VkSubpassBeginInfo(&d, &begin);
    if (mvk_get_u32(&d))
      mvk_get_VkSubpassEndInfo(&d, &end);
    begin.contents = both;
    if (!d.error && fn->vkCmdNextSubpass2)
      fn->vkCmdNextSubpass2(buffer, &begin, &end);
    break;
  }
  default:
    d.error = 1;
    break;
  }
  if (d.error) {
    mime_warn("vulkan: the rest of a command buffer is dropped");
    sp->status.failed = true;
  }
}

static void run_inline(MvkConnection *c, const Item *item)
{
  MvkSplit *sp = c->split;
  MvkStreamState st = {c, sp->buffer, sp->arena, ARENA_SIZE, sp->status};
  if (sp->stale && item->restores) {
    st.status.bad_gfx = st.status.bad_comp = false;
    restore_state(&st, item);
    sp->stale = false;
  }
  mvk_run_stream(&st, &item->part);
  sp->status = st.status;
}

/* Takes the oldest item off, with what it held. */
static void retire(MvkConnection *c)
{
  MvkSplit *sp = c->split;
  Item *item = sp->first;
  sp->first = item->next;
  if (!sp->first)
    sp->last = nullptr;
  if (item->piece) {
    piece_put(c, item->piece);
    item->piece = nullptr;
  }
  uint32_t reader = item->reader;
  if (!--sp->reading[reader] && sp->sharing[reader]) {
    sp->sharing[reader] = false;
    __atomic_store_n(&sp->readers[reader], 0, __ATOMIC_RELEASE);
  }
  item->next = sp->items;
  sp->items = item;
}

static void execute_done(MvkConnection *c)
{
  MvkSplit *sp = c->split;
  VkCommandBuffer buffers[PIECES_AT_ONCE];
  uint32_t n = 0;
  bool failed = false;
  while (sp->first && sp->first->kind == ITEM_PIECE && !failed &&
         n < PIECES_AT_ONCE &&
         __atomic_load_n(&sp->first->done, __ATOMIC_ACQUIRE) &&
         !sp->first->lost) {
    Item *item = sp->first;
    MvkPiece *piece = item->piece;
    buffers[n++] = piece->buffer;
    piece->next = sp->used;
    sp->used = piece;
    item->piece = nullptr;
    failed = item->status.failed;
    retire(c);
  }
  if (!n)
    return;
  c->fn.vkCmdExecuteCommands(sp->buffer, n, buffers);
  sp->stale = true;
  sp->status.failed = failed;
}

/*
 * Moves on in the primary, false when the next piece is not ready. One no
 * thread has yet is recorded there when the caller has the time for it.
 */
static bool advance(MvkConnection *c, bool idle)
{
  MvkSplit *sp = c->split;
  Item *item = sp->first;
  if (!item)
    return false;
  if (sp->status.failed) {
    if (item->kind == ITEM_PIECE && !take(item))
      while (!__atomic_load_n(&item->done, __ATOMIC_ACQUIRE))
        sched_yield();
    retire(c);
    return true;
  }
  if (item->kind == ITEM_PASS) {
    run_pass(c, item);
    retire(c);
    return true;
  }
  if (item->kind == ITEM_PIECE && !(idle && take(item))) {
    if (!__atomic_load_n(&item->done, __ATOMIC_ACQUIRE))
      return false;
    if (!item->lost) {
      execute_done(c);
      return true;
    }
  }
  run_inline(c, item);
  retire(c);
  return true;
}

/* Records a later piece while the next one is being recorded. */
static bool help(MvkConnection *c)
{
  MvkSplit *sp = c->split;
  for (Item *item = sp->first; item; item = item->next) {
    if (item->kind == ITEM_PIECE && !item->taken && take(item)) {
      record_piece(item, sp->arena);
      return true;
    }
  }
  return false;
}

bool mvk_split_help(MvkConnection *c)
{
  MvkSplit *sp = c->split;
  if (!sp)
    return false;
  if (sp->first)
    return advance(c, true) || help(c);
  if (!sp->buffer || !sp->whole || sp->stopped || sp->seen >= sp->early)
    return false;
  /* a longer stream will want the log. */
  const uint8_t *end = sp->kept + sp->early;
  const uint8_t *at = sp->kept + sp->seen;
  const uint8_t *to = log_part(&sp->log, at, at + MIME_MIN(LOG_AT_ONCE,
                                                           end - at), end);
  sp->seen = to == at ? sp->early : (size_t)(to - sp->kept);
  return true;
}

void mvk_split_settle(MvkConnection *c)
{
  MvkSplit *sp = c->split;
  if (!sp)
    return;
  while (sp->first)
    if (!mvk_split_help(c) &&
        !mvk_await(&sp->first->done, 0, HELPER_SPIN_NS))
      sched_yield();
}

/* ------------------------------------------------------------ the cutting. */

static Item *item_add(MvkConnection *c, uint8_t kind, const uint8_t *data,
                      size_t size)
{
  MvkSplit *sp = c->split;
  Item *item = sp->items;
  if (item) {
    sp->items = item->next;
  }
  else {
    item = calloc(1, sizeof(*item));
    if (!item)
      abort();
  }
  item->next = nullptr;
  item->conn = c;
  item->kind = kind;
  item->taken = false;
  item->restores = false;
  item->lost = false;
  item->done = 0;
  item->reader = sp->reader;
  item->part = (MvkStreamPart){data, size};
  sp->reading[sp->reader]++;
  if (sp->last)
    sp->last->next = item;
  else
    sp->first = item;
  sp->last = item;
  return item;
}

typedef struct Cut {
  const uint8_t *start; /* of what is not handed out yet. */
  const uint8_t *begin; /* a pass that began since. */
  const uint8_t *begun; /* what follows that command. */
  const uint8_t *open;  /* a scope that opened since. */
  bool draws;
  bool stale; /* the primary will lack the state by then. */
} Cut;

static void put_inline(MvkConnection *c, Cut *cut, const uint8_t *end,
                       bool draws)
{
  MvkSplit *sp = c->split;
  const uint8_t *start = cut->start;
  if (start == end)
    return;
  cut->start = end;
  bool restores = cut->stale && draws;
  Item *last = sp->last;
  if (last && last->kind == ITEM_INLINE && !restores &&
      last->part.data + last->part.size == start) {
    last->part.size += (size_t)(end - start);
    return;
  }
  if (restores)
    log_until(sp, start);
  Item *item = item_add(c, ITEM_INLINE, start, (size_t)(end - start));
  if (restores) {
    log_copy(sp, item);
    cut->stale = false;
  }
}

static void put_pass(MvkConnection *c, Cut *cut, const uint8_t *end)
{
  item_add(c, ITEM_PASS, cut->start, (size_t)(end - cut->start));
  cut->start = end;
}

/* Hands out what may become a piece. */
static void put_piece(MvkConnection *c, Cut *cut, const uint8_t *end,
                      bool in_pass)
{
  MvkSplit *sp = c->split;
  size_t size = (size_t)(end - cut->start);
  MvkPiece *piece = nullptr;
  bool leads = sp->leads && size >= PIECE_MIN && !cut->stale;
  if (leads)
    sp->leads = false;
  if (size >= PIECE_MIN && !leads && !sp->stopped && !sp->whole &&
      sp->behind) {
    log_until(sp, cut->start);
    if (sp->log.used > LOG_MAX)
      sp->stopped = true;
    else
      piece = piece_get(sp);
  }
  if (!piece) {
    put_inline(c, cut, end, cut->draws);
    return;
  }

  Item *item = item_add(c, ITEM_PIECE, cut->start, size);
  item->piece = piece;
  item->in_pass = in_pass;
  item->usage = sp->usage;
  if (in_pass)
    item->inherit = sp->inherit;
  if (cut->draws)
    log_copy(sp, item);
  cut->start = end;
  cut->stale = true;
  enqueue(item);
}

static bool in_shared(const MvkSplit *sp)
{
  return sp->pass != PASS_NONE && sp->pass_shared;
}

/* Hands out everything before a command that ends what can be cut. */
static void put_rest(MvkConnection *c, Cut *cut, const uint8_t *end)
{
  MvkSplit *sp = c->split;
  if (cut->open && (!cut->begin || cut->open < cut->begin)) {
    put_piece(c, cut, cut->open, in_shared(sp));
    put_inline(c, cut, cut->begin ? cut->begin : end, true);
  }
  if (cut->begin) {
    put_piece(c, cut, cut->begin, false);
    if (inherit_rendering(c, cut->begin, cut->begun)) {
      put_pass(c, cut, cut->begun);
      sp->pass_shared = true;
      if (!cut->open)
        put_piece(c, cut, end, true);
      else if (cut->open > cut->begin)
        put_piece(c, cut, cut->open, true);
    }
    else {
      sp->pass = PASS_CLOSED;
    }
  }
  if (sp->depth || sp->pass == PASS_CLOSED)
    put_inline(c, cut, end, true);
  else
    put_piece(c, cut, end, in_shared(sp));
  cut->begin = cut->open = nullptr;
  cut->draws = false;
}

/* Whether the commands from here on have to stay in the primary. */
static bool stays(const MvkSplit *sp)
{
  return sp->stopped || sp->depth || sp->pass == PASS_CLOSED;
}

/* Passes over commands that only need to be counted. */
static const uint8_t *skip_plain(const uint8_t *at, const uint8_t *until,
                                 const uint8_t *end, bool *draws)
{
  bool any = *draws;
  while (at < until && (size_t)(end - at) >= sizeof(MvkStreamCommand)) {
    MvkStreamCommand h;
    memcpy(&h, at, sizeof(h));
    if (h.op >= MVK_OP_GENERATED_COUNT || h.size < sizeof(h) ||
        (h.size & 7) || h.size > (size_t)(end - at))
      break;
    uint8_t kind = g_rules[h.op].kind;
    if (kind == OP_STOP || kind >= OP_PASS)
      break;
    any |= kind == OP_DRAW;
    at += h.size;
  }
  *draws = any;
  return at;
}

static void cut_part(MvkConnection *c, const MvkStreamPart *part, bool *stale)
{
  MvkSplit *sp = c->split;
  const uint8_t *at = part->data;
  const uint8_t *end = at + part->size;
  Cut cut = {.start = at, .stale = *stale};
  bool inlined = stays(sp);
  sp->logged = at;

  for (;;) {
    const uint8_t *from = cut.begin ? cut.begun : cut.start;
    const uint8_t *until = end;
    if (!inlined && !sp->stopped && !cut.open &&
        (size_t)(end - from) > sp->piece_size + PIECE_MIN)
      until = from + sp->piece_size;
    at = skip_plain(at, until, end, &cut.draws);
    if (at >= until && until != end) {
      if (cut.begin) {
        put_rest(c, &cut, at);
        inlined = stays(sp);
      }
      else {
        put_piece(c, &cut, at, in_shared(sp));
      }
      cut.draws = false;
      continue;
    }

    MvkStreamCommand h;
    if ((size_t)(end - at) < sizeof(h))
      break;
    memcpy(&h, at, sizeof(h));
    if (h.size < sizeof(h) || (h.size & 7) || h.size > (size_t)(end - at))
      break;
    const uint8_t *next = at + h.size;
    uint8_t kind = h.op < MVK_OP_GENERATED_COUNT ? g_rules[h.op].kind
                                                 : (uint8_t)OP_STOP;
    if (sp->stopped) {
      cut.draws = true;
      at = end;
      break;
    }

    switch (kind) {
    case OP_STOP:
    case OP_EXECUTE:
      cut.draws = true;
      if (!inlined)
        put_rest(c, &cut, at);
      if (kind == OP_STOP)
        sp->stopped = true;
      else if (!stays(sp))
        put_inline(c, &cut, next, true);
      break;
    case OP_PASS: {
      uint8_t pass = pass_kind(c, h.op, at, next);
      if (pass == PASS_DYNAMIC && !inlined) {
        cut.begin = at;
        cut.begun = next;
        sp->pass = pass;
        sp->pass_shared = false;
        break;
      }
      if (pass == PASS_DYNAMIC && !inherit_rendering(c, at, next))
        pass = PASS_CLOSED;
      if (!inlined)
        put_rest(c, &cut, at);
      else if (pass != PASS_CLOSED)
        put_inline(c, &cut, at, true);
      sp->pass = pass;
      sp->pass_shared = pass != PASS_CLOSED;
      if (sp->pass_shared)
        put_pass(c, &cut, next);
      break;
    }
    case OP_SUBPASS: {
      if (sp->pass != PASS_OBJECT)
        break;
      MvkDecoder d = payload(c, at, next);
      if (!inlined)
        put_rest(c, &cut, at);
      else
        put_inline(c, &cut, at, true);
      if (begins_inline(&d, h.op) && !d.error) {
        put_pass(c, &cut, next);
        sp->inherit.subpass++;
      }
      else {
        sp->pass = PASS_CLOSED;
      }
      break;
    }
    case OP_PASS_END:
      if (sp->pass == PASS_CLOSED) {
        sp->pass = PASS_NONE;
        put_inline(c, &cut, next, true);
      }
      else if (in_shared(sp)) {
        if (!inlined)
          put_rest(c, &cut, at);
        sp->pass = PASS_NONE;
        put_inline(c, &cut, next, inlined);
      }
      else {
        sp->pass = PASS_NONE;
        cut.begin = nullptr;
      }
      break;
    case OP_OPEN:
      if (!sp->depth++ && !inlined)
        cut.open = at;
      break;
    case OP_CLOSE:
      if (!sp->depth || --sp->depth)
        break;
      cut.open = nullptr;
      if (inlined)
        put_inline(c, &cut, next, true);
      break;
    default:
      break;
    }
    at = next;
    inlined = stays(sp) && !cut.open;
  }

  if (inlined || sp->stopped)
    put_inline(c, &cut, at, true);
  else
    put_rest(c, &cut, at);
  *stale = cut.stale;
}

/* ------------------------------------------------------- command buffers. */

bool mvk_split_active(const MvkConnection *c, const MvkBufferPool *entry)
{
  return c->split && c->split->buffer == entry->buffer;
}

bool mvk_split_begin(MvkConnection *c, MvkBufferPool *entry,
                     const VkCommandBufferBeginInfo *info)
{
  MvkSplit *sp = split_of(c);
  if (!sp || sp->buffer || info->pInheritanceInfo)
    return false;
  uint64_t family = note_of_handle(c, (uint64_t)entry->pool, NOTE_POOL);
  if (!family)
    return false;
  pthread_once(&g_helpers_once, start_helpers);
  if (!g_helpers)
    return false;

  VkResult result = c->fn.vkBeginCommandBuffer(entry->buffer, info);
  if (result != VK_SUCCESS)
    mime_warn("vulkan: vkBeginCommandBuffer failed: %d", result);
  sp->buffer = entry->buffer;
  sp->family = (uint32_t)(family - 1);
  sp->usage = info->flags &
    (VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT |
     VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT);
  sp->status = (MvkStreamStatus){
    .open = result == VK_SUCCESS, .failed = result != VK_SUCCESS
  };
  sp->stale = sp->stopped = false;
  sp->early = sp->seen = 0;
  sp->whole = true;
  sp->pass = PASS_NONE;
  sp->pass_shared = false;
  sp->depth = 0;
  log_clear(&sp->log);
  return true;
}

static void finish(MvkConnection *c, MvkBufferPool *entry)
{
  MvkSplit *sp = c->split;
  if (sp->status.open) {
    if (sp->status.in_rendering && c->fn.vkCmdEndRendering)
      c->fn.vkCmdEndRendering(sp->buffer);
    VkResult result = c->fn.vkEndCommandBuffer(sp->buffer);
    if (result != VK_SUCCESS)
      mime_warn("vulkan: vkEndCommandBuffer failed: %d", result);
  }
  entry->pieces = sp->used;
  sp->used = nullptr;
  sp->buffer = VK_NULL_HANDLE;
}

void mvk_split_segment(MvkConnection *c, MvkBufferPool *entry,
                       const MvkStreamView *view, volatile uint64_t *reader,
                       uint64_t serial, uint64_t flags, bool behind)
{
  MvkSplit *sp = c->split;
  bool more = flags & MVK_RECORD_MORE_BIT;
  if (flags & MVK_RECORD_ABORT_BIT) {
    mvk_split_settle(c);
    finish(c, entry);
    return;
  }

  sp->reader = (uint32_t)(serial % MVK_STREAM_READERS);
  /* an earlier stream still has the slot, its pieces have to go first. */
  if (sp->reading[sp->reader])
    mvk_split_settle(c);
  bool stale = sp->stale;
  for (const Item *item = sp->first; item; item = item->next) {
    if (item->kind == ITEM_PIECE)
      stale = true;
    else if (item->restores)
      stale = false;
  }
  size_t size = 0;
  for (uint32_t i = 0; i < view->count; i++)
    size += view->parts[i].size;
  sp->behind = behind || sp->first || !more;
  sp->leads = !more && !sp->first;
  sp->piece_size = PIECE_SIZE;
  if (!more)
    sp->piece_size = MIME_MIN(MIME_MAX(size / 3, PIECE_LAST), PIECE_SIZE);
  if (sp->whole && (more ? size > EARLY_MAX - sp->early
                         : size >= 2 * PIECE_LAST)) {
    sp->whole = false;
    sp->logged = sp->kept + sp->seen;
    log_until(sp, sp->kept + sp->early);
  }
  for (uint32_t i = 0; i < view->count && !sp->status.failed; i++) {
    const MvkStreamPart *part = &view->parts[i];
    cut_part(c, part, &stale);
    if (sp->whole) {
      if (more)
        memcpy(sp->kept + sp->early, part->data, part->size);
      sp->early += part->size;
    }
    else if (!sp->stopped && (more || i + 1 < view->count)) {
      log_until(sp, part->data + part->size);
    }
  }

  if (!more) {
    mvk_split_settle(c);
    finish(c, entry);
    return;
  }
  if (!sp->stopped && !sp->whole)
    log_keep(&sp->log);
  while (advance(c, false))
    ;
  if (!sp->reading[sp->reader])
    return;
  if (!reader || __atomic_load_n(reader, __ATOMIC_ACQUIRE)) {
    mvk_split_settle(c);
    return;
  }
  sp->sharing[sp->reader] = true;
  __atomic_store_n(reader, serial, __ATOMIC_RELEASE);
}

void mvk_split_release(MvkConnection *c, MvkBufferPool *entry)
{
  MvkSplit *sp = c->split;
  if (!sp)
    return;
  if (sp->buffer && sp->buffer == entry->buffer) {
    mvk_split_settle(c);
    entry->pieces = sp->used;
    sp->used = nullptr;
    sp->buffer = VK_NULL_HANDLE;
  }
  while (entry->pieces) {
    MvkPiece *piece = entry->pieces;
    entry->pieces = piece->next;
    piece_put(c, piece);
  }
}

void mvk_split_close(MvkConnection *c)
{
  MvkSplit *sp = c->split;
  if (!sp)
    return;
  while (sp->pieces) {
    MvkPiece *piece = sp->pieces;
    sp->pieces = piece->next;
    piece_free(c, piece);
  }
  while (sp->items) {
    Item *item = sp->items;
    sp->items = item->next;
    free(item->state);
    free(item);
  }
  for (uint32_t i = 0; i < NOTE_CHUNKS; i++)
    free(sp->notes[i]);
  free(sp->log.entries);
  free(sp->log.sorted);
  free(sp->log.store);
  free(sp->log.spare);
  free(sp->arena);
  free(sp);
  c->split = nullptr;
}
