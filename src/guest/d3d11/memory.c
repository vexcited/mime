/*
 * memory: large sub-allocated blocks, given back once they stay empty a while. a buffer block is one vulkan buffer
 * over the whole block, so a direct3d buffer is just a range and needs no vulkan object or round trip of its own.
 * image blocks hold images bound at offsets.
 *
 * the ring is upload memory for one command buffer: binding tables and UpdateSubresource bytes. a chunk is reused
 * once the submissions that used it are done.
 */
#include "d3d11_private.h"

#define BLOCK_SIZE (64ull << 20)
/* the host pins mapped memory page by page while every other call waits. */
#define MAPPED_BLOCK_SIZE (16ull << 20)
#define RING_CHUNK_SIZE (4ull << 20)
/* chunks past these are upload memory, as when a program loads its textures. */
#define RING_LOCAL_MAX 16
/* a block empty this long is given back, looked for at most this often. */
#define EMPTY_MS 2000
#define SWEEP_MS 500
#define LOCAL_RETRY_MS 1000

struct D3dRingChunk {
    D3dRingChunk *next;
    D3dAllocation alloc;
    VkDeviceAddress address;
    VkDeviceSize head;
    UINT64 serial;
    /* slices whose copy is not recorded yet, so that no serial covers them. */
    UINT pins;
    VkDescriptorSet table_set;
    BOOL local;
};

static const VkBufferUsageFlags BUFFER_USAGE =
    VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT |
    VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
    VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;

static VkBufferUsageFlags buffer_usage(D3dDevice *device)
{
    VkBufferUsageFlags usage = BUFFER_USAGE;
    if (device->has_transform_feedback)
        usage |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT;
    if (device->has_conditional)
        usage |= VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT;
    if (device->has_descriptor_heap)
        usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    return usage;
}

int D3dMemoryType(D3dDevice *device, D3dMemoryKind kind, UINT allowed)
{
    static const VkMemoryPropertyFlags wanted[D3D_MEMORY_KINDS][3] = {
        [D3D_MEMORY_DEVICE] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, 0},
        [D3D_MEMORY_UPLOAD] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0, 0},
        [D3D_MEMORY_READBACK] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                     VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0},
        [D3D_MEMORY_LOCAL] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0, 0},
    };
    for (UINT w = 0; w < 3 && wanted[kind][w]; w++)
        for (UINT i = 0; i < device->memory.memoryTypeCount; i++) {
            VkMemoryPropertyFlags flags = device->memory.memoryTypes[i].propertyFlags;
            if ((allowed & (1u << i)) && (flags & wanted[kind][w]) == wanted[kind][w])
                return (int)i;
        }
    /* device memory falls back to any type, for gpus whose memory is all host visible. */
    if (kind == D3D_MEMORY_DEVICE)
        for (UINT i = 0; i < device->memory.memoryTypeCount; i++)
            if (allowed & (1u << i))
                return (int)i;
    return -1;
}

/* Prefer unmapped system memory when the video memory budget runs out. */
static int system_type(D3dDevice *device, UINT allowed)
{
    for (UINT pass = 0; pass < 2; pass++)
        for (UINT i = 0; i < device->memory.memoryTypeCount; i++) {
            VkMemoryPropertyFlags flags = device->memory.memoryTypes[i].propertyFlags;
            if ((allowed & (1u << i)) && !(flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
                (pass || !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)))
                return (int)i;
        }
    return -1;
}

static BOOL add_free(D3dBlock *block, VkDeviceSize offset, VkDeviceSize size)
{
    if (block->free_count == block->free_capacity) {
        UINT capacity = block->free_capacity ? block->free_capacity * 2 : 16;
        D3dRange *ranges = block->free ? HeapReAlloc(GetProcessHeap(), 0, block->free, capacity * sizeof(*ranges))
                                       : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(*ranges));
        if (!ranges)
            return FALSE;
        block->free = ranges;
        block->free_capacity = capacity;
    }
    /* kept sorted by offset and merged with neighbours. */
    UINT at = 0;
    while (at < block->free_count && block->free[at].offset < offset)
        at++;
    if (at && block->free[at - 1].offset + block->free[at - 1].size == offset) {
        block->free[at - 1].size += size;
        if (at < block->free_count && offset + size == block->free[at].offset) {
            block->free[at - 1].size += block->free[at].size;
            memmove(&block->free[at], &block->free[at + 1], (block->free_count - at - 1) * sizeof(D3dRange));
            block->free_count--;
        }
        return TRUE;
    }
    if (at < block->free_count && offset + size == block->free[at].offset) {
        block->free[at].offset = offset;
        block->free[at].size += size;
        return TRUE;
    }
    memmove(&block->free[at + 1], &block->free[at], (block->free_count - at) * sizeof(D3dRange));
    block->free[at].offset = offset;
    block->free[at].size = size;
    block->free_count++;
    return TRUE;
}

/* first fit. */
static BOOL take_range(D3dBlock *block, VkDeviceSize size, VkDeviceSize align, VkDeviceSize *out)
{
    for (UINT i = 0; i < block->free_count; i++) {
        D3dRange r = block->free[i];
        VkDeviceSize start = D3D_ALIGN(r.offset, align);
        if (start + size > r.offset + r.size)
            continue;
        VkDeviceSize tail = r.offset + r.size - (start + size);
        if (start == r.offset) {
            block->free[i].offset += size;
            block->free[i].size -= size;
            if (!block->free[i].size) {
                memmove(&block->free[i], &block->free[i + 1], (block->free_count - i - 1) * sizeof(D3dRange));
                block->free_count--;
            }
        } else {
            block->free[i].size = start - r.offset;
            if (tail && !add_free(block, start + size, tail))
                return FALSE;
        }
        *out = start;
        block->empty_since = 0;
        return TRUE;
    }
    return FALSE;
}

static BOOL block_empty(const D3dBlock *block)
{
    return block->free_count == 1 && !block->free[0].offset && block->free[0].size == block->size;
}

static void destroy_block(D3dDevice *device, D3dBlock *block)
{
    D3dVk *vk = &device->vk;
    if (block->buffer)
        vk->vkDestroyBuffer(vk->device, block->buffer, nullptr);
    vk->vkFreeMemory(vk->device, block->memory, nullptr);
    HeapFree(GetProcessHeap(), 0, block->free);
    HeapFree(GetProcessHeap(), 0, block);
}

static BOOL is_video_memory(const D3dDevice *device, UINT type)
{
  UINT local = device->buffer_types[D3D_MEMORY_DEVICE];
  return device->memory.memoryTypes[type].heapIndex ==
         device->memory.memoryTypes[local].heapIndex;
}

/* takes the empty blocks off the list. under the memory lock. */
static D3dBlock *sweep_blocks(D3dDevice *device, BOOL now)
{
  ULONGLONG tick = GetTickCount64();
  D3dBlock *gone = nullptr;
  device->blocks_swept = tick;
  for (D3dBlock **link = &device->blocks; *link;) {
    D3dBlock *block = *link;
    if (!block->empty_since ||
        (!now && tick - block->empty_since < EMPTY_MS)) {
      link = &block->next;
      continue;
    }
    *link = block->next;
    if (block->buffer)
      D3dCbvForget(device, block->buffer);
    if (is_video_memory(device, block->type))
      device->video_memory -= block->size;
    block->next = gone;
    gone = block;
  }
  return gone;
}

static UINT give_back_blocks(D3dDevice *device, BOOL now)
{
  AcquireSRWLockExclusive(&device->memory_lock);
  D3dBlock *gone = sweep_blocks(device, now);
  ReleaseSRWLockExclusive(&device->memory_lock);
  UINT count = 0;
  while (gone) {
    D3dBlock *next = gone->next;
    destroy_block(device, gone);
    gone = next;
    count++;
  }
  return count;
}

void D3dMemorySweep(D3dDevice *device, BOOL now)
{
    if (!now && GetTickCount64() - device->blocks_swept < SWEEP_MS)
        return;
    if (now) {
        /* ring chunks the gpu is done with go back to their blocks. */
        UINT64 completed = D3dCompleted(device);
        AcquireSRWLockExclusive(&device->ring_lock);
        for (D3dRingChunk **link = &device->ring_chunks; *link;) {
            D3dRingChunk *chunk = *link;
            if (!chunk->pins && chunk->serial <= completed) {
                *link = chunk->next;
                if (chunk->table_set)
                    device->vk.vkFreeDescriptorSets(device->vk.device, device->table_pool, 1, &chunk->table_set);
                D3dFree(device, &chunk->alloc);
                device->ring_local_count -= chunk->local;
                HeapFree(GetProcessHeap(), 0, chunk);
            } else {
                link = &chunk->next;
            }
        }
        ReleaseSRWLockExclusive(&device->ring_lock);
    }
    give_back_blocks(device, now);
}

static D3dBlock *new_block(D3dDevice *device, D3dMemoryKind kind, BOOL image, UINT type, VkDeviceSize size)
{
    D3dVk *vk = &device->vk;
    D3dBlock *block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*block));
    if (!block)
        return nullptr;
    block->kind = kind;
    block->image = image;
    block->type = type;
    block->size = size;
    VkMemoryAllocateFlagsInfo flags = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    BOOL addressed = !image && device->has_descriptor_heap;
    if (addressed)
        flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags, size, type};
    if (vk->vkAllocateMemory(vk->device, &info, nullptr, &block->memory) != VK_SUCCESS)
        goto fail;
    if (device->memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
        void *mapped = nullptr;
        if (vk->vkMapMemory(vk->device, block->memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
            goto fail;
        block->mapped = mapped;
    }
    if (!image) {
        VkBufferCreateInfo buffer = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer.size = size;
        buffer.usage = buffer_usage(device);
        if (vk->vkCreateBuffer(vk->device, &buffer, nullptr, &block->buffer) != VK_SUCCESS)
            goto fail;
        vk->vkBindBufferMemory(vk->device, block->buffer, block->memory, 0);
        VkBufferDeviceAddressInfo at = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        at.buffer = block->buffer;
        if (addressed)
            block->address = vk->vkGetBufferDeviceAddress(vk->device, &at);
    }
    if (!add_free(block, 0, size))
        goto fail;
    return block;
fail:
    if (block->buffer)
        vk->vkDestroyBuffer(vk->device, block->buffer, nullptr);
    if (block->memory)
        vk->vkFreeMemory(vk->device, block->memory, nullptr);
    HeapFree(GetProcessHeap(), 0, block);
    return nullptr;
}

static D3dBlock *take_from_blocks(D3dDevice *device, D3dMemoryKind kind,
                                  BOOL image, UINT type, VkDeviceSize size,
                                  VkDeviceSize align, VkDeviceSize *offset)
{
  AcquireSRWLockExclusive(&device->memory_lock);
  D3dBlock *b = device->blocks;
  while (b && !(b->kind == kind && b->image == image && b->type == type &&
                take_range(b, size, align, offset)))
    b = b->next;
  ReleaseSRWLockExclusive(&device->memory_lock);
  return b;
}

static D3dBlock *grow(D3dDevice *device, D3dMemoryKind kind, BOOL image,
                      UINT type, VkDeviceSize size, VkDeviceSize align,
                      VkDeviceSize *offset)
{
  VkDeviceSize whole = D3D_ALIGN(size, 1 << 16);
  VkDeviceSize usual = kind == D3D_MEMORY_DEVICE ? BLOCK_SIZE :
                                                   MAPPED_BLOCK_SIZE;
  VkDeviceSize most = D3D_MAX(usual, whole);
  D3dBlock *block = new_block(device, kind, image, type, most);
  /*
   * near the end of the budget, empty blocks go back and a block just big
   * enough may still fit.
   */
  if (!block && give_back_blocks(device, TRUE))
    block = new_block(device, kind, image, type, most);
  if (!block && whole < usual)
    block = new_block(device, kind, image, type, whole);
  if (!block)
    return nullptr;
  AcquireSRWLockExclusive(&device->memory_lock);
  BOOL taken = take_range(block, size, align, offset);
  if (is_video_memory(device, type))
    device->video_memory += block->size;
  block->next = device->blocks;
  device->blocks = block;
  ReleaseSRWLockExclusive(&device->memory_lock);
  return taken ? block : nullptr;
}

static HRESULT allocate(D3dDevice *device, D3dMemoryKind kind, BOOL image,
                        UINT type, VkDeviceSize size, VkDeviceSize align,
                        D3dAllocation *out)
{
  memset(out, 0, sizeof(*out));
  if (!size)
    size = 1;
  VkDeviceSize offset = 0;
  D3dBlock *block =
    take_from_blocks(device, kind, image, type, size, align, &offset);
  if (!block) {
    /*
     * a block takes the host milliseconds. only what no block has room for
     * waits, and finds room in the one another thread made meanwhile.
     */
    AcquireSRWLockExclusive(&device->grow_lock);
    block = take_from_blocks(device, kind, image, type, size, align, &offset);
    if (!block)
      block = grow(device, kind, image, type, size, align, &offset);
    ReleaseSRWLockExclusive(&device->grow_lock);
  }
  if (!block)
    return E_OUTOFMEMORY;
  out->block = block;
  out->memory = block->memory;
  out->buffer = block->buffer;
  out->offset = offset;
  out->size = size;
  out->mapped = block->mapped ? block->mapped + offset : nullptr;
  return S_OK;
}

BOOL D3dVideoMemoryAmple(D3dDevice *device)
{
  if (device->properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
    return FALSE;
  UINT local = device->buffer_types[D3D_MEMORY_DEVICE];
  UINT heap = device->memory.memoryTypes[local].heapIndex;
  AcquireSRWLockShared(&device->memory_lock);
  UINT64 taken = device->video_memory;
  ReleaseSRWLockShared(&device->memory_lock);
  return taken < device->memory.memoryHeaps[heap].size / 2;
}

HRESULT D3dAllocBuffer(D3dDevice *device, D3dMemoryKind kind, VkDeviceSize size, VkDeviceSize align,
                       D3dAllocation *out)
{
    UINT type = device->buffer_types[kind];
    if (type == ~0u)
        return E_OUTOFMEMORY;
    if (kind == D3D_MEMORY_LOCAL && (type == device->buffer_types[D3D_MEMORY_UPLOAD] ||
                                     GetTickCount64() < device->local_retry)) {
        kind = D3D_MEMORY_UPLOAD;
        type = device->buffer_types[kind];
    }
    /*
     * texel views, uniform buffers and whole-texel copies all align to 256 bytes. sizes round up too, so small
     * buffers leave no gaps in the free list.
     */
    align = D3D_MAX(align, 256);
    HRESULT hr = allocate(device, kind, FALSE, type, D3D_ALIGN(size, align), align, out);
    int other;
    if (FAILED(hr) && kind == D3D_MEMORY_DEVICE && (other = system_type(device, device->buffer_bits)) >= 0 &&
        (UINT)other != type)
        hr = allocate(device, kind, FALSE, (UINT)other, D3D_ALIGN(size, align), align, out);
    if (FAILED(hr) && kind == D3D_MEMORY_LOCAL) {
        device->local_retry = GetTickCount64() + LOCAL_RETRY_MS;
        hr = allocate(device, D3D_MEMORY_UPLOAD, FALSE, device->buffer_types[D3D_MEMORY_UPLOAD],
                      D3D_ALIGN(size, align), align, out);
    }
    return hr;
}

/*
 * what an image needs. vulkan-1 remembers it for images made without a format
 * list, and asking the host for the others waits for all it was sent before.
 * the list follows from the format.
 */
static void image_needs(D3dDevice *device, VkImage image,
                        const VkImageCreateInfo *info,
                        VkMemoryRequirements *req)
{
  D3dVk *vk = &device->vk;
  if (!info->pNext) {
    vk->vkGetImageMemoryRequirements(vk->device, image, req);
    return;
  }
  D3dImageKey key = {
    info->flags, info->imageType, info->format, info->extent, info->mipLevels,
    info->arrayLayers, info->samples, info->usage
  };
  BOOL known = FALSE;
  AcquireSRWLockShared(&device->needs_lock);
  UINT count = D3D_MIN(device->need_count, D3D_IMAGE_NEEDS);
  for (UINT i = 0; i < count && !known; i++) {
    known = !memcmp(&device->needs[i].key, &key, sizeof(key));
    if (known)
      *req = device->needs[i].req;
  }
  ReleaseSRWLockShared(&device->needs_lock);
  if (known)
    return;
  vk->vkGetImageMemoryRequirements(vk->device, image, req);
  AcquireSRWLockExclusive(&device->needs_lock);
  UINT at = device->need_count++ % D3D_IMAGE_NEEDS;
  device->needs[at].key = key;
  device->needs[at].req = *req;
  ReleaseSRWLockExclusive(&device->needs_lock);
}

HRESULT D3dAllocImage(D3dDevice *device, VkImage image,
                      const VkImageCreateInfo *info, D3dAllocation *out)
{
    D3dVk *vk = &device->vk;
    VkMemoryRequirements req;
    image_needs(device, image, info, &req);
    int type = D3dMemoryType(device, D3D_MEMORY_DEVICE, req.memoryTypeBits);
    if (type < 0)
        return E_OUTOFMEMORY;
    HRESULT hr = allocate(device, D3D_MEMORY_DEVICE, TRUE, (UINT)type, req.size, req.alignment, out);
    int other;
    if (FAILED(hr) && (other = system_type(device, req.memoryTypeBits)) >= 0 && other != type)
        hr = allocate(device, D3D_MEMORY_DEVICE, TRUE, (UINT)other, req.size, req.alignment, out);
    if (FAILED(hr))
        return hr;
    if (vk->vkBindImageMemory(vk->device, image, out->memory, out->offset) != VK_SUCCESS) {
        D3dFree(device, out);
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/*
 * shared images get dedicated memory that other devices import under the share object's id. the first device
 * exports it, the others import it with the exporter's memory type and size.
 */
HRESULT D3dAllocImageShared(D3dDevice *device, VkImage image, UINT64 import_id, const MimeShareBlob *blob,
                            D3dAllocation *out, UINT *type_index)
{
    D3dVk *vk = &device->vk;
    VkMemoryRequirements req;
    vk->vkGetImageMemoryRequirements(vk->device, image, &req);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    UINT type = 0;
    VkDeviceSize size = req.size;
    if (import_id) {
        type = blob->type_index;
        size = blob->memory_size;
        if (vk->vkMxShareImportMemory(vk->device, import_id, image, size, type, &memory) != VK_SUCCESS)
            return E_FAIL;
    } else {
        int picked = D3dMemoryType(device, D3D_MEMORY_DEVICE, req.memoryTypeBits);
        if (picked < 0)
            return E_OUTOFMEMORY;
        type = (UINT)picked;
        VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, image};
        VkExportMemoryAllocateInfo export = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &dedicated,
                                             VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
        VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &export, size, type};
        VkResult made =
            vk->vkAllocateMemory(vk->device, &info, nullptr, &memory);
        if (made != VK_SUCCESS) {
            /* the host keeps exports in the type they ask for. */
            picked = system_type(device, req.memoryTypeBits);
            if (picked < 0 || (UINT)picked == type)
                return E_OUTOFMEMORY;
            info.memoryTypeIndex = type = (UINT)picked;
            made = vk->vkAllocateMemory(vk->device, &info, nullptr, &memory);
        }
        if (made != VK_SUCCESS)
            return E_OUTOFMEMORY;
    }
    if (vk->vkBindImageMemory(vk->device, image, memory, 0) != VK_SUCCESS) {
        vk->vkFreeMemory(vk->device, memory, nullptr);
        return E_OUTOFMEMORY;
    }
    memset(out, 0, sizeof(*out));
    out->memory = memory;
    out->size = size;
    *type_index = type;
    return S_OK;
}

void D3dFree(D3dDevice *device, D3dAllocation *alloc)
{
    if (!alloc->block) {
        /* dedicated memory of a shared image. */
        if (alloc->memory) {
            device->vk.vkFreeMemory(device->vk.device, alloc->memory, nullptr);
            memset(alloc, 0, sizeof(*alloc));
        }
        return;
    }
    AcquireSRWLockExclusive(&device->memory_lock);
    D3dBlock *block = alloc->block;
    add_free(block, alloc->offset, alloc->size);
    if (block_empty(block))
        block->empty_since = GetTickCount64();
    ReleaseSRWLockExclusive(&device->memory_lock);
    memset(alloc, 0, sizeof(*alloc));
}

VkDeviceAddress D3dBufferAddress(D3dDevice *device, VkBuffer buffer)
{
    VkDeviceAddress address = 0;
    AcquireSRWLockShared(&device->memory_lock);
    for (const D3dBlock *b = device->blocks; b && !address; b = b->next)
        if (b->buffer == buffer)
            address = b->address;
    ReleaseSRWLockShared(&device->memory_lock);
    return address;
}

/* picks each kind's buffer memory type from a probe buffer's requirements. */
HRESULT D3dMemoryInit(D3dDevice *device)
{
    D3dVk *vk = &device->vk;
    VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = 65536;
    info.usage = buffer_usage(device);
    VkBuffer probe;
    if (vk->vkCreateBuffer(vk->device, &info, nullptr, &probe) != VK_SUCCESS)
        return E_FAIL;
    VkMemoryRequirements req;
    vk->vkGetBufferMemoryRequirements(vk->device, probe, &req);
    vk->vkDestroyBuffer(vk->device, probe, nullptr);
    device->buffer_bits = req.memoryTypeBits;
    for (UINT kind = 0; kind < D3D_MEMORY_KINDS; kind++) {
        int type = D3dMemoryType(device, kind, req.memoryTypeBits);
        device->buffer_types[kind] = type < 0 ? ~0u : (UINT)type;
    }
    if (device->buffer_types[D3D_MEMORY_DEVICE] == ~0u || device->buffer_types[D3D_MEMORY_UPLOAD] == ~0u)
        return E_FAIL;
    if (device->buffer_types[D3D_MEMORY_READBACK] == ~0u)
        device->buffer_types[D3D_MEMORY_READBACK] = device->buffer_types[D3D_MEMORY_UPLOAD];
    if (device->buffer_types[D3D_MEMORY_LOCAL] == ~0u)
        device->buffer_types[D3D_MEMORY_LOCAL] = device->buffer_types[D3D_MEMORY_UPLOAD];
    return S_OK;
}

/* ------------------------------------------------------------------ the ring */

/*
 * a chunk the gpu is done with, a local one when it can be. without one, tells
 * whether the chunk to make is local, and counts it. under the ring lock.
 */
static D3dRingChunk *reuse_chunk(D3dDevice *device, VkDeviceSize size, BOOL far,
                                 BOOL *local)
{
  UINT64 completed = D3dCompleted(device);
  D3dRingChunk **found = nullptr;
  for (D3dRingChunk **link = &device->ring_chunks; *link;
       link = &(*link)->next) {
    D3dRingChunk *chunk = *link;
    if (chunk->pins || chunk->serial > completed || chunk->alloc.size < size ||
        (far && chunk->local))
      continue;
    if (!found || chunk->local)
      found = link;
    if (chunk->local)
      break;
  }
  *local = !far && size <= RING_CHUNK_SIZE &&
           device->ring_local_count < RING_LOCAL_MAX;
  if (found && ((*found)->local || !*local)) {
    D3dRingChunk *chunk = *found;
    *found = chunk->next;
    chunk->next = nullptr;
    chunk->head = 0;
    return chunk;
  }
  device->ring_local_count += *local;
  return nullptr;
}

/* memory for it may take the host milliseconds, so no lock is held. */
static D3dRingChunk *make_chunk(D3dDevice *device, VkDeviceSize size,
                                BOOL local)
{
  D3dRingChunk *chunk =
    HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*chunk));
  if (chunk) {
    chunk->local = local;
    D3dMemoryKind kind = local ? D3D_MEMORY_LOCAL : D3D_MEMORY_UPLOAD;
    if (SUCCEEDED(D3dAllocBuffer(device, kind, D3D_MAX(RING_CHUNK_SIZE, size),
                                 256, &chunk->alloc))) {
      chunk->address = chunk->alloc.block->address + chunk->alloc.offset;
      return chunk;
    }
    HeapFree(GetProcessHeap(), 0, chunk);
  }
  AcquireSRWLockExclusive(&device->ring_lock);
  device->ring_local_count -= local;
  ReleaseSRWLockExclusive(&device->ring_lock);
  return nullptr;
}

static void put_chunk(D3dDevice *device, D3dRingChunk *chunk)
{
  chunk->next = device->ring_chunks;
  device->ring_chunks = chunk;
}

static BOOL ring_alloc(D3dDevice *device, VkDeviceSize reserved,
                       VkDeviceSize used, VkDeviceSize align, BOOL far,
                       BOOL pinned, D3dRingSlice *out)
{
  D3dRingChunk **current = far ? &device->ring_far : &device->ring_current;
  D3dRingChunk *fresh = nullptr, *chunk;
  AcquireSRWLockExclusive(&device->ring_lock);
  for (;;) {
    chunk = *current;
    if (chunk && D3D_ALIGN(chunk->head, align) + reserved <= chunk->alloc.size)
      break;
    BOOL local;
    if (!fresh && !(fresh = reuse_chunk(device, reserved, far, &local))) {
      ReleaseSRWLockExclusive(&device->ring_lock);
      fresh = make_chunk(device, reserved, local);
      if (!fresh)
        return FALSE;
      AcquireSRWLockExclusive(&device->ring_lock);
      continue;
    }
    if (chunk) {
      /* reusable once what is recorded now has run. */
      chunk->serial = device->next_serial;
      put_chunk(device, chunk);
    }
    *current = fresh;
    fresh = nullptr;
  }
  /* another thread brought one meanwhile. */
  if (fresh)
    put_chunk(device, fresh);
  VkDeviceSize offset = D3D_ALIGN(chunk->head, align);
  chunk->head = offset + used;
  chunk->serial = device->next_serial;
  chunk->pins += pinned;
  out->chunk = chunk;
  out->address = chunk->address + offset;
  out->buffer = chunk->alloc.buffer;
  out->offset = chunk->alloc.offset + offset;
  out->chunk_offset = offset;
  out->mapped = chunk->alloc.mapped + offset;
  ReleaseSRWLockExclusive(&device->ring_lock);
  return TRUE;
}

BOOL D3dRingAllocReserved(D3dDevice *device, VkDeviceSize reserved, VkDeviceSize used, VkDeviceSize align,
                          D3dRingSlice *out)
{
    return ring_alloc(device, reserved, used, align, FALSE, FALSE, out);
}

BOOL D3dInitUpload(D3dDevice *device, VkDeviceSize size, VkDeviceSize align,
                   D3dRingSlice *out)
{
  BOOL far = size >= D3D_FAR_UPLOAD;
  return ring_alloc(device, size, size, align, far, TRUE, out);
}

void D3dInitUploaded(D3dDevice *device, const D3dRingSlice *slice)
{
  AcquireSRWLockExclusive(&device->ring_lock);
  slice->chunk->serial = D3D_MAX(slice->chunk->serial, device->next_serial);
  slice->chunk->pins--;
  ReleaseSRWLockExclusive(&device->ring_lock);
}

BOOL D3dRingAllocFar(D3dDevice *device, VkDeviceSize size, VkDeviceSize align,
                     D3dRingSlice *out)
{
    return ring_alloc(device, size, size, align, TRUE, FALSE, out);
}

D3dRingChunk *D3dRingChunkNew(D3dDevice *device, VkDeviceSize size)
{
    BOOL local;
    AcquireSRWLockExclusive(&device->ring_lock);
    D3dRingChunk *chunk = reuse_chunk(device, size, FALSE, &local);
    ReleaseSRWLockExclusive(&device->ring_lock);
    return chunk ? chunk : make_chunk(device, size, local);
}

BOOL D3dRingChunkAllocReserved(D3dRingChunk *chunk, VkDeviceSize reserved, VkDeviceSize used, VkDeviceSize align,
                               D3dRingSlice *out)
{
    VkDeviceSize offset = D3D_ALIGN(chunk->head, align);
    if (offset + reserved > chunk->alloc.size)
        return FALSE;
    chunk->head = offset + used;
    out->chunk = chunk;
    out->address = chunk->address + offset;
    out->buffer = chunk->alloc.buffer;
    out->offset = chunk->alloc.offset + offset;
    out->chunk_offset = offset;
    out->mapped = chunk->alloc.mapped + offset;
    return TRUE;
}

BOOL D3dRingChunkAlloc(D3dRingChunk *chunk, VkDeviceSize size, VkDeviceSize align, D3dRingSlice *out)
{
    return D3dRingChunkAllocReserved(chunk, size, size, align, out);
}

/* gives back the unused end of the chunk's last slice. */
void D3dRingTrim(D3dDevice *device, const D3dRingSlice *slice, VkDeviceSize reserved, VkDeviceSize used)
{
    AcquireSRWLockExclusive(&device->ring_lock);
    if (slice->chunk->head == slice->chunk_offset + reserved)
        slice->chunk->head = slice->chunk_offset + used;
    ReleaseSRWLockExclusive(&device->ring_lock);
}

/* reused once the command list's last execution is done. */
void D3dRingChunkRelease(D3dDevice *device, D3dRingChunk *chunk, UINT64 serial)
{
    AcquireSRWLockExclusive(&device->ring_lock);
    chunk->serial = serial;
    put_chunk(device, chunk);
    ReleaseSRWLockExclusive(&device->ring_lock);
}

/* binding tables: one dynamic uniform buffer per stage. */
VkDescriptorSet D3dRingTableSet(D3dDevice *device, D3dRingChunk *chunk)
{
    if (chunk->table_set)
        return chunk->table_set;
    D3dVk *vk = &device->vk;
    VkDescriptorSetAllocateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = device->table_pool;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &device->table_layout;
    if (vk->vkAllocateDescriptorSets(vk->device, &info, &chunk->table_set) != VK_SUCCESS) {
        chunk->table_set = VK_NULL_HANDLE;
        D3dLog("d3d11: no descriptor set for a binding table chunk");
        return VK_NULL_HANDLE;
    }
    VkDescriptorBufferInfo buffers[D3D_STAGES];
    VkWriteDescriptorSet writes[D3D_STAGES];
    for (UINT i = 0; i < D3D_STAGES; i++) {
        buffers[i] = (VkDescriptorBufferInfo){chunk->alloc.buffer, chunk->alloc.offset, DXBC_TABLE_DWORDS * 4};
        writes[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = chunk->table_set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[i].pBufferInfo = &buffers[i];
    }
    vk->vkUpdateDescriptorSets(vk->device, D3D_STAGES, writes, 0, nullptr);
    return chunk->table_set;
}

void D3dMemoryDestroy(D3dDevice *device)
{
    while (device->blocks) {
        D3dBlock *block = device->blocks;
        device->blocks = block->next;
        destroy_block(device, block);
    }
    if (device->ring_current) {
        put_chunk(device, device->ring_current);
        device->ring_current = nullptr;
    }
    if (device->ring_far) {
        put_chunk(device, device->ring_far);
        device->ring_far = nullptr;
    }
    while (device->ring_chunks) {
        D3dRingChunk *chunk = device->ring_chunks;
        device->ring_chunks = chunk->next;
        HeapFree(GetProcessHeap(), 0, chunk);
    }
}
