#include "mvk_guest.h"

#define MAX_PAYLOAD \
  (MVK_STREAM_CHUNK - sizeof(MvkStreamChunk) - sizeof(MvkStreamCommand))

/* Reserve the complete wire record once, including its padding. */
static inline void *reserve(VkCommandBuffer buffer, uint32_t op,
                            uint32_t payload)
{
  uint32_t size = sizeof(MvkStreamCommand) + payload;
  MvkStreamChunk *mem = mvk_cmd_chunk(buffer, size);
  if (!mem)
    return nullptr;

  uint8_t *at = (uint8_t *)(mem + 1) + mem->used;
  mem->used += size;
  buffer->bytes += size;
  MvkStreamCommand *h = (MvkStreamCommand *)at;
  *h = (MvkStreamCommand){op, size};
  return h + 1;
}

VKAPI_ATTR void VKAPI_CALL vkCmdDraw(
  VkCommandBuffer buffer, uint32_t vertices, uint32_t instances,
  uint32_t first_vertex, uint32_t first_instance
)
{
  uint32_t words[] = {vertices, instances, first_vertex, first_instance};
  void *p = reserve(buffer, MVK_OP_vkCmdDraw, sizeof(words));
  if (p)
    MVK_COPY(p, words, sizeof(words));
}

VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexed(
  VkCommandBuffer buffer, uint32_t indices, uint32_t instances,
  uint32_t first_index, int32_t vertex_offset, uint32_t first_instance
)
{
  uint32_t words[] = {
    indices, instances, first_index, (uint32_t)vertex_offset, first_instance, 0
  };
  void *p = reserve(buffer, MVK_OP_vkCmdDrawIndexed, sizeof(words));
  if (p)
    MVK_COPY(p, words, sizeof(words));
}

VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(
  VkCommandBuffer buffer, uint32_t x, uint32_t y, uint32_t z
)
{
  uint32_t words[] = {x, y, z, 0};
  void *p = reserve(buffer, MVK_OP_vkCmdDispatch, sizeof(words));
  if (p)
    MVK_COPY(p, words, sizeof(words));
}

typedef struct BufferUpdate {
  MvkStreamCommand command;
  uint64_t dst, offset, size, blob_size;
} BufferUpdate;

_Static_assert(sizeof(BufferUpdate) == 40, "buffer update wire size");
_Static_assert(MVK_STREAM_CHUNK <= 65536, "updates must fit the Vulkan limit");

VKAPI_ATTR void VKAPI_CALL vkCmdUpdateBuffer(
  VkCommandBuffer buffer, VkBuffer dst, VkDeviceSize offset,
  VkDeviceSize size, const void *values
)
{
  if (!values || size > 65536 || (size & 3))
    return;

  const uint8_t *data = values;
  while (size) {
    MvkStreamChunk *mem = mvk_cmd_chunk(buffer, sizeof(BufferUpdate) + 8);
    if (!mem)
      return;

    /* Only extend the last command, and only for contiguous writes. */
    uint8_t *end = (uint8_t *)(mem + 1) + mem->used;
    BufferUpdate *u = buffer->last_update;
    if (!u || (uint8_t *)u + u->command.size != end ||
        u->dst != (uint64_t)dst || u->offset + u->size != offset) {
      u = (BufferUpdate *)end;
      *u = (BufferUpdate){
        {MVK_OP_vkCmdUpdateBuffer, 0}, (uint64_t)dst, offset, 0, 0
      };
      buffer->last_update = u;
    }

    /* Keep each record inside one chunk, even for a 64 KiB update. */
    uint8_t *out = (uint8_t *)(u + 1) + u->size;
    size_t room = (uint8_t *)mem + MVK_STREAM_CHUNK - out;
    size_t take = size < room ? (size_t)size : room;
    MVK_COPY(out, data, take);
    u->size += take;
    u->blob_size = u->size;
    if (u->size & 7)
      MVK_COPY(out + take, &(uint32_t){0}, 4);

    uint32_t len = sizeof(*u) + (((uint32_t)u->size + 7u) & ~7u);
    uint32_t added = len - u->command.size;
    u->command.size = len;
    mem->used += added;
    buffer->bytes += added;
    size -= take;
    offset += take;
    data += take;
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(
  VkCommandBuffer buffer, VkPipelineLayout layout, VkShaderStageFlags stages,
  uint32_t offset, uint32_t size, const void *values
)
{
  if (!values || (size & 3))
    return;
  if (size > MAX_PAYLOAD - sizeof(MvkPushConstants)) {
    mvk_raw_vkCmdPushConstants(buffer, layout, stages, offset, size, values);
    return;
  }

  if (!buffer || !buffer->recording)
    return;

  /* A stable prefix stays in the previous push. Only complete records
   * can become the reference for a later update. */
  const MvkPushConstants *prev = buffer->last_push;
  uint32_t whole = size;
  if (size >= 48 && prev && prev->size == size &&
      prev->layout == (uint64_t)layout && prev->stages == stages &&
      prev->offset == offset) {
    uint32_t prefix = (size - 1) & ~15u;
    if (!memcmp(values, prev + 1, prefix)) {
      size -= prefix;
      offset += prefix;
      values = (const uint8_t *)values + prefix;
    }
  }

  uint32_t padded = (size + 7u) & ~7u;
  MvkPushConstants *p = reserve(
    buffer, MVK_OP_vkCmdPushConstants, sizeof(*p) + padded
  );
  if (!p)
    return;

  *p = (MvkPushConstants){(uint64_t)layout, stages, offset, size, 0, size};
  if (whole == size)
    buffer->last_push = size >= 48 ? p : nullptr;
  uint8_t *data = (uint8_t *)(p + 1);
  if (size == 4)
    MVK_COPY(data, values, 4);
  else
    MVK_COPY(data, values, size);
  if (size < padded)
    MVK_COPY(data + size, &(uint32_t){0}, 4);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(
  VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipeline pipeline
)
{
  if (!buffer || !buffer->recording)
    return;

  uint64_t id = (uint64_t)pipeline;
  if ((point == VK_PIPELINE_BIND_POINT_GRAPHICS ||
       point == VK_PIPELINE_BIND_POINT_COMPUTE) &&
      id && buffer->bound_pipeline[point] == id)
    return;

  MvkBindPipeline *p = reserve(buffer, MVK_OP_vkCmdBindPipeline, sizeof(*p));
  if (!p)
    return;

  *p = (MvkBindPipeline){(uint32_t)point, 0, id};
  if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) {
    buffer->bound_pipeline[0] = id;
    buffer->has_viewport = 0;
    buffer->has_scissor = 0;
    if (buffer->vb_valid == 2)
      buffer->vb_valid = 0;
  }
  else if (point == VK_PIPELINE_BIND_POINT_COMPUTE) {
    buffer->bound_pipeline[1] = id;
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindIndexBuffer(
  VkCommandBuffer buffer, VkBuffer ib, VkDeviceSize offset, VkIndexType type
)
{
  if (!buffer || !buffer->recording)
    return;

  uint64_t id = (uint64_t)ib;
  if (buffer->has_index && buffer->index_buffer == id &&
      buffer->index_offset == offset && buffer->index_type == (uint32_t)type)
    return;

  MvkBindIndex *p = reserve(buffer, MVK_OP_vkCmdBindIndexBuffer, sizeof(*p));
  if (!p)
    return;

  *p = (MvkBindIndex){id, offset, (uint32_t)type, 0};
  buffer->has_index = 1;
  buffer->index_buffer = id;
  buffer->index_offset = offset;
  buffer->index_type = (uint32_t)type;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers(
  VkCommandBuffer buffer, uint32_t first, uint32_t count,
  const VkBuffer *buffers, const VkDeviceSize *offsets
)
{
  if (count != 1 || !buffers || !offsets) {
    mvk_raw_vkCmdBindVertexBuffers(buffer, first, count, buffers, offsets);
    return;
  }
  if (!buffer || !buffer->recording)
    return;

  uint64_t id = (uint64_t)*buffers;
  if (buffer->vb_valid == 1 && buffer->vb_first == first &&
      buffer->vb_buffer == id && buffer->vb_offset == *offsets)
    return;

  MvkVertexBuffer *p = reserve(
    buffer, MVK_OP_vkCmdBindVertexBuffers, sizeof(*p)
  );
  if (!p)
    return;

  *p = (MvkVertexBuffer){first, 1, 1, 0, id, 1, *offsets, 0};
  buffer->vb_valid = 1;
  buffer->vb_first = first;
  buffer->vb_buffer = id;
  buffer->vb_offset = *offsets;
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetViewport(
  VkCommandBuffer buffer, uint32_t first, uint32_t count,
  const VkViewport *viewports
)
{
  if (count != 1 || !viewports) {
    mvk_raw_vkCmdSetViewport(buffer, first, count, viewports);
    return;
  }
  if (!buffer || !buffer->recording)
    return;
  if (!first && buffer->has_viewport &&
      !memcmp(&buffer->viewport, viewports, sizeof(*viewports)))
    return;

  MvkViewport1 *p = reserve(buffer, MVK_OP_vkCmdSetViewport, sizeof(*p));
  if (!p)
    return;

  *p = (MvkViewport1){first, 1, 1, *viewports, 0};
  if (!first) {
    buffer->viewport = *viewports;
    buffer->has_viewport = 1;
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetScissor(
  VkCommandBuffer buffer, uint32_t first, uint32_t count,
  const VkRect2D *scissors
)
{
  if (count != 1 || !scissors) {
    mvk_raw_vkCmdSetScissor(buffer, first, count, scissors);
    return;
  }
  if (!buffer || !buffer->recording)
    return;
  if (!first && buffer->has_scissor &&
      !memcmp(&buffer->scissor, scissors, sizeof(*scissors)))
    return;

  MvkScissor1 *p = reserve(buffer, MVK_OP_vkCmdSetScissor, sizeof(*p));
  if (!p)
    return;

  *p = (MvkScissor1){first, 1, 1, *scissors, 0};
  if (!first) {
    buffer->scissor = *scissors;
    buffer->has_scissor = 1;
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(
  VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipelineLayout layout,
  uint32_t first, uint32_t count, const VkDescriptorSet *sets,
  uint32_t dynamic_count, const uint32_t *dynamic_offsets
)
{
  if (!count || count > 4 || !sets || dynamic_count > 4 ||
      (dynamic_count && !dynamic_offsets)) {
    mvk_raw_vkCmdBindDescriptorSets(
      buffer, point, layout, first, count, sets, dynamic_count, dynamic_offsets
    );
    return;
  }

  uint32_t dbytes = ((dynamic_count * 4u) + 7u) & ~7u;
  uint32_t payload = sizeof(MvkBindSets) + count * 8u + 8u + dbytes;
  uint8_t *out = reserve(buffer, MVK_OP_vkCmdBindDescriptorSets, payload);
  if (!out)
    return;

  MvkBindSets head = {
    (uint32_t)point, 0, (uint64_t)layout, first, count, 1, 0
  };
  MVK_COPY(out, &head, sizeof(head));
  uint8_t *at = out + sizeof(head);
  for (uint32_t i = 0; i < count; i++) {
    uint64_t id = (uint64_t)sets[i];
    MVK_COPY(at + i * 8u, &id, 8);
  }
  at += count * 8u;
  uint32_t dinfo[2] = {dynamic_count, dynamic_count ? 1u : 0u};
  MVK_COPY(at, dinfo, sizeof(dinfo));
  if (dynamic_count) {
    at += sizeof(dinfo);
    MVK_COPY(at, dynamic_offsets, (size_t)dynamic_count * 4u);
    if (dynamic_count & 1u)
      MVK_COPY(at + dynamic_count * 4u, &(uint32_t){0}, 4);
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers2(
  VkCommandBuffer buffer, uint32_t first, uint32_t count,
  const VkBuffer *buffers, const VkDeviceSize *offsets,
  const VkDeviceSize *sizes, const VkDeviceSize *strides
)
{
  if (count != 1 || !buffers || !offsets || !sizes || !strides) {
    mvk_raw_vkCmdBindVertexBuffers2(
      buffer, first, count, buffers, offsets, sizes, strides
    );
    return;
  }
  if (!buffer || !buffer->recording)
    return;

  uint64_t id = (uint64_t)*buffers;
  if (buffer->vb_valid == 2 && buffer->vb_first == first &&
      buffer->vb_buffer == id && buffer->vb_offset == *offsets &&
      buffer->vb_size == *sizes && buffer->vb_stride == *strides)
    return;

  MvkVertexBinding *p = reserve(
    buffer, MVK_OP_vkCmdBindVertexBuffers2, sizeof(*p)
  );
  if (!p)
    return;

  *p = (MvkVertexBinding){
    first, 1, 1, 0, id,
    1, *offsets, 1, *sizes, 1, *strides, 0
  };
  buffer->vb_valid = 2;
  buffer->vb_first = first;
  buffer->vb_buffer = id;
  buffer->vb_offset = *offsets;
  buffer->vb_size = *sizes;
  buffer->vb_stride = *strides;
}

VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(
  VkCommandBuffer buffer, const VkDependencyInfo *info
)
{
  if (!info || info->pNext || info->memoryBarrierCount != 1 ||
      info->bufferMemoryBarrierCount || info->imageMemoryBarrierCount ||
      !info->pMemoryBarriers || info->pMemoryBarriers->pNext) {
    mvk_raw_vkCmdPipelineBarrier2(buffer, info);
    return;
  }

  const VkMemoryBarrier2 *m = info->pMemoryBarriers;
  MvkMemoryBarrier *p = reserve(
    buffer, MVK_OP_vkCmdPipelineBarrier2, sizeof(*p)
  );
  if (p) {
    *p = (MvkMemoryBarrier){
      1, 0, info->dependencyFlags, 1, 1, 0,
      m->srcStageMask, m->srcAccessMask, m->dstStageMask, m->dstAccessMask
    };
  }
}

static inline bool push_buffer(
  MvkPushWrite *p, const VkWriteDescriptorSet *w
)
{
  const VkDescriptorBufferInfo *info = w->pBufferInfo;
  if (w->pNext || w->descriptorCount != 1 || !info ||
      (w->descriptorType != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER &&
       w->descriptorType != VK_DESCRIPTOR_TYPE_STORAGE_BUFFER))
    return false;

  *p = (MvkPushWrite){
    0, w->dstBinding, w->dstArrayElement, 1, w->descriptorType,
    0, 1, (uint64_t)info->buffer, info->offset, info->range
  };
  return true;
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushDescriptorSet(
  VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipelineLayout layout,
  uint32_t set, uint32_t count, const VkWriteDescriptorSet *writes
)
{
  if (count - 1 < MVK_PUSH_WRITES && writes) {
    uint32_t size = sizeof(MvkPushHead) + count * sizeof(MvkPushWrite);
    MvkPushHead *p = reserve(buffer, MVK_OP_vkCmdPushDescriptorSet, size);
    if (!p)
      return;

    *p = (MvkPushHead){point, 0, (uint64_t)layout, set, count, 1};
    MvkPushWrite *w = (MvkPushWrite *)(p + 1);
    uint32_t i = 0;
    while (i < count && push_buffer(&w[i], &writes[i]))
      i++;
    if (i == count)
      return;

    /* a write of another kind takes the long way, over what is here. */
    size += sizeof(MvkStreamCommand);
    buffer->cur_chunk->used -= size;
    buffer->bytes -= size;
  }
  mvk_raw_vkCmdPushDescriptorSet(buffer, point, layout, set, count, writes);
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushDataEXT(
  VkCommandBuffer buffer, const VkPushDataInfoEXT *info
)
{
  size_t size = info ? info->data.size : 0;
  if (!size || size > MVK_PUSH_DATA_MAX || (size & 3) || info->pNext ||
      !info->data.address) {
    mvk_raw_vkCmdPushDataEXT(buffer, info);
    return;
  }

  uint32_t padded = ((uint32_t)size + 7u) & ~7u;
  MvkPushData *p = reserve(
    buffer, MVK_OP_vkCmdPushDataEXT, sizeof(*p) + padded + sizeof(uint64_t)
  );
  if (!p)
    return;

  *p = (MvkPushData){1, 0, info->offset, 0, size};
  const uint8_t *from = info->data.address;
  uint8_t *to = (uint8_t *)(p + 1);
  size_t at = 0;
  for (; at + 8 <= size; at += 8)
    MVK_COPY(to + at, from + at, 8);
  if (at < size) {
    uint32_t last;
    MVK_COPY(&last, from + at, 4);
    MVK_COPY(to + at, &(uint64_t){last}, 8);
  }
  MVK_COPY(to + padded, &(uint64_t){size}, 8);
}
