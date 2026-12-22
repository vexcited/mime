/*
 * the descriptor heap: one update-after-bind array per descriptor kind, so a view's descriptor is written once when
 * the view is made, without waiting. index 0 of each array is a null descriptor, so unbound slots read zeros.
 * with VK_EXT_descriptor_heap one array in mapped memory holds every kind but samplers. a kind's null descriptor
 * is then at the kind's own number, and the arrays the shaders declare all start at its beginning.
 *
 * also deferred destruction of objects the gpu may still use.
 */
#include "d3d11_private.h"

typedef struct D3dCbvEntry {
    VkBuffer buffer;
    VkDeviceSize offset, size;
    UINT index;
} D3dCbvEntry;

UINT D3dHeapAlloc(D3dDevice *device, UINT kind)
{
    D3dHeap *heap = &device->heap;
    UINT index = 0;
    kind = heap->pool[kind];
    AcquireSRWLockExclusive(&heap->lock);
    UINT64 completed = device->completed;
    /* reuse a freed index the gpu is done with, else take a new one. */
    for (UINT i = 0; i < heap->freed[kind].count; i++)
        if (heap->freed[kind].serial[i] <= completed) {
            index = heap->freed[kind].index[i];
            heap->freed[kind].count--;
            heap->freed[kind].index[i] = heap->freed[kind].index[heap->freed[kind].count];
            heap->freed[kind].serial[i] = heap->freed[kind].serial[heap->freed[kind].count];
            break;
        }
    if (!index && heap->next[kind] < heap->capacity[kind])
        index = heap->next[kind]++;
    ReleaseSRWLockExclusive(&heap->lock);
    if (!index)
        D3dLog("d3d11: descriptor heap %u is full", kind);
    return index;
}

UINT D3dHeapAllocRange(D3dDevice *device, UINT kind, UINT count)
{
    D3dHeap *heap = &device->heap;
    UINT index = 0;
    kind = heap->pool[kind];
    AcquireSRWLockExclusive(&heap->lock);
    if (heap->next[kind] + count <= heap->capacity[kind]) {
        index = heap->next[kind];
        heap->next[kind] += count;
    }
    ReleaseSRWLockExclusive(&heap->lock);
    return index;
}

static void heap_release(D3dDevice *device, UINT kind, UINT index, UINT64 serial)
{
    D3dHeap *heap = &device->heap;
    kind = heap->pool[kind];
    AcquireSRWLockExclusive(&heap->lock);
    if (heap->freed[kind].count == heap->freed[kind].capacity) {
        UINT capacity = heap->freed[kind].capacity ? heap->freed[kind].capacity * 2 : 256;
        UINT *index_array = heap->freed[kind].index
                                ? HeapReAlloc(GetProcessHeap(), 0, heap->freed[kind].index, capacity * sizeof(UINT))
                                : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(UINT));
        if (index_array)
            heap->freed[kind].index = index_array;
        UINT64 *serial_array =
            heap->freed[kind].serial
                ? HeapReAlloc(GetProcessHeap(), 0, heap->freed[kind].serial, capacity * sizeof(UINT64))
                : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(UINT64));
        if (serial_array)
            heap->freed[kind].serial = serial_array;
        if (index_array && serial_array)
            heap->freed[kind].capacity = capacity;
    }
    if (heap->freed[kind].count < heap->freed[kind].capacity) {
        heap->freed[kind].index[heap->freed[kind].count] = index;
        heap->freed[kind].serial[heap->freed[kind].count] = serial;
        heap->freed[kind].count++;
    }
    ReleaseSRWLockExclusive(&heap->lock);
}

/* the index is reused once what is recorded now has run. */
void D3dHeapFree(D3dDevice *device, UINT kind, UINT index)
{
    if (index)
        heap_release(device, kind, index, device->next_serial);
}

static const VkDescriptorType HEAP_TYPES[D3D_HEAP_KINDS] = {
    VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
    VK_DESCRIPTOR_TYPE_SAMPLER,              VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
};

static void write_one(D3dDevice *device, UINT kind, UINT index, const VkDescriptorImageInfo *image,
                      const VkBufferView *texel, const VkDescriptorBufferInfo *buffer)
{
    VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = device->heap.set;
    write.dstBinding = kind;
    write.dstArrayElement = index;
    write.descriptorCount = 1;
    write.descriptorType = HEAP_TYPES[kind];
    write.pImageInfo = image;
    write.pTexelBufferView = texel;
    write.pBufferInfo = buffer;
    device->vk.vkUpdateDescriptorSets(device->vk.device, 1, &write, 0, nullptr);
}

static VkResult write_direct(D3dDevice *device, UINT index, UINT count, const VkResourceDescriptorInfoEXT *infos)
{
    D3dHeap *heap = &device->heap;
    return device->vk.vkMxWriteDescriptors(device->vk.device, heap->memory, (VkDeviceSize)index * heap->stride, count,
                                           nullptr, infos, heap->stride);
}

void D3dHeapWriteImage(D3dDevice *device, UINT kind, UINT index, const VkImageViewCreateInfo *info, VkImageView view)
{
    if (device->heap.direct) {
        VkImageDescriptorInfoEXT image = {VK_STRUCTURE_TYPE_IMAGE_DESCRIPTOR_INFO_EXT};
        image.pView = info;
        image.layout = VK_IMAGE_LAYOUT_GENERAL;
        VkResourceDescriptorInfoEXT resource = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
        resource.type = HEAP_TYPES[kind];
        resource.data.pImage = &image;
        write_direct(device, index, 1, &resource);
        return;
    }
    VkDescriptorImageInfo image = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
    write_one(device, kind, index, &image, nullptr, nullptr);
}

void D3dHeapWriteTexel(D3dDevice *device, UINT kind, UINT index, const VkBufferViewCreateInfo *info, VkBufferView view)
{
    if (device->heap.direct) {
        VkTexelBufferDescriptorInfoEXT texel = {VK_STRUCTURE_TYPE_TEXEL_BUFFER_DESCRIPTOR_INFO_EXT};
        texel.format = info->format;
        texel.addressRange = (VkDeviceAddressRangeEXT){D3dBufferAddress(device, info->buffer) + info->offset, info->range};
        VkResourceDescriptorInfoEXT resource = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
        resource.type = HEAP_TYPES[kind];
        resource.data.pTexelBuffer = &texel;
        write_direct(device, index, 1, &resource);
        return;
    }
    write_one(device, kind, index, nullptr, &view, nullptr);
}

void D3dHeapWriteSampler(D3dDevice *device, UINT index, const VkSamplerCreateInfo *info, VkSampler sampler)
{
    D3dHeap *heap = &device->heap;
    if (heap->direct) {
        device->vk.vkMxWriteDescriptors(device->vk.device, heap->memory,
                                        heap->samplers + (VkDeviceSize)index * heap->sampler_stride, 1, info, nullptr,
                                        heap->sampler_stride);
        return;
    }
    VkDescriptorImageInfo image = {sampler};
    write_one(device, D3D_HEAP_SAMPLER, index, &image, nullptr, nullptr);
}

void D3dHeapWriteBuffer(D3dDevice *device, UINT index, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range)
{
    if (device->heap.direct) {
        D3dHeapWriteBuffers(device, index, buffer, offset, 0, range, 1);
        return;
    }
    VkDescriptorBufferInfo info = {buffer, offset, range};
    write_one(device, D3D_HEAP_UNIFORM_BUFFER, index, nullptr, nullptr, &info);
}

void D3dHeapWriteStorageBuffer(D3dDevice *device, UINT index, VkBuffer buffer, VkDeviceSize offset,
                               VkDeviceSize range)
{
    if (device->heap.direct) {
        VkDeviceAddressRangeEXT at = {D3dBufferAddress(device, buffer) + offset, range};
        VkResourceDescriptorInfoEXT resource = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
        resource.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        resource.data.pAddressRange = &at;
        write_direct(device, index, 1, &resource);
        return;
    }
    VkDescriptorBufferInfo info = {buffer, offset, range};
    write_one(device, D3D_HEAP_STORAGE_BUFFER, index, nullptr, nullptr, &info);
}

void D3dHeapWriteBuffers(D3dDevice *device, UINT index, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize stride,
                         VkDeviceSize range, UINT count)
{
    D3dHeap *heap = &device->heap;
    if (heap->direct) {
        VkDeviceAddress address = D3dBufferAddress(device, buffer) + offset;
        if (heap->plain) {
            for (UINT i = 0; i < count; i++)
                D3dHeapWritePlain(heap, index + i, address + i * stride, range);
            return;
        }
        VkDeviceAddressRangeEXT at[32];
        VkResourceDescriptorInfoEXT resources[32];
        for (UINT i = 0, n = 0; i < count; i++) {
            at[n] = (VkDeviceAddressRangeEXT){address + i * stride, range};
            resources[n] = (VkResourceDescriptorInfoEXT){VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
            resources[n].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            resources[n].data.pAddressRange = &at[n];
            if (++n == RTL_NUMBER_OF(at) || i + 1 == count) {
                write_direct(device, index + i + 1 - n, n, resources);
                n = 0;
            }
        }
        return;
    }
    VkDescriptorBufferInfo *infos = HeapAlloc(GetProcessHeap(), 0, count * sizeof(*infos));
    if (!infos)
        return;
    for (UINT i = 0; i < count; i++)
        infos[i] = (VkDescriptorBufferInfo){buffer, offset + i * stride, range};
    VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = heap->set;
    write.dstBinding = D3D_HEAP_UNIFORM_BUFFER;
    write.dstArrayElement = index;
    write.descriptorCount = count;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pBufferInfo = infos;
    device->vk.vkUpdateDescriptorSets(device->vk.device, 1, &write, 0, nullptr);
    HeapFree(GetProcessHeap(), 0, infos);
}

/* the heap is sized by the gpu's limits. direct3d allows only 4096 sampler states. */
#define NULL_BUFFER_SIZE 256

/*
 * without null descriptors, as on macOS, index 0 of each array holds a zeroed 1x1 image and a zeroed buffer,
 * which read zeros like direct3d's unbound slots. shaders that read another kind of image than 2d there get no
 * defined result.
 */
static HRESULT null_stand_ins(D3dDevice *device)
{
    D3dVk *vk = &device->vk;
    VkImageCreateInfo image = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_R8G8B8A8_UNORM;
    image.extent = (VkExtent3D){1, 1, 1};
    image.mipLevels = image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (vk->vkCreateImage(vk->device, &image, nullptr, &device->null_image) != VK_SUCCESS ||
        FAILED(D3dAllocImage(device, device->null_image, &device->null_image_memory)))
        return E_FAIL;
    VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = device->null_image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = image.format;
    view.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vk->vkCreateImageView(vk->device, &view, nullptr, &device->null_image_view) != VK_SUCCESS)
        return E_FAIL;
    if (FAILED(D3dAllocBuffer(device, D3D_MEMORY_DEVICE, NULL_BUFFER_SIZE, 256, &device->null_buffer)))
        return E_FAIL;
    VkBufferViewCreateInfo texel = {VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
    texel.buffer = device->null_buffer.buffer;
    texel.format = VK_FORMAT_R32_UINT;
    texel.offset = device->null_buffer.offset;
    texel.range = NULL_BUFFER_SIZE;
    for (UINT i = 0; i < 2; i++) {
        if (vk->vkCreateBufferView(vk->device, &texel, nullptr, &device->null_texel_views[i]) != VK_SUCCESS)
            return E_FAIL;
    }
    VkCommandBuffer cmd = D3dInitCommands(device);
    VkImageMemoryBarrier2 to_clear = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    to_clear.dstStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
    to_clear.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_clear.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_clear.srcQueueFamilyIndex = to_clear.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_clear.image = device->null_image;
    to_clear.subresourceRange = view.subresourceRange;
    VkDependencyInfo dependency = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &to_clear;
    vk->vkCmdPipelineBarrier2(cmd, &dependency);
    VkClearColorValue zero = {};
    vk->vkCmdClearColorImage(cmd, device->null_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1,
                             &view.subresourceRange);
    vk->vkCmdFillBuffer(cmd, device->null_buffer.buffer, device->null_buffer.offset, NULL_BUFFER_SIZE, 0);
    VkImageMemoryBarrier2 to_use = to_clear;
    to_use.srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
    to_use.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_use.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    to_use.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    to_use.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_use.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkMemoryBarrier2 buffer_ready = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    buffer_ready.srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
    buffer_ready.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    buffer_ready.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    buffer_ready.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    dependency.pImageMemoryBarriers = &to_use;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &buffer_ready;
    vk->vkCmdPipelineBarrier2(cmd, &dependency);
    D3dInitDone(device);
    D3dHeapWriteImage(device, D3D_HEAP_SAMPLED_IMAGE, 0, &view, device->null_image_view);
    D3dHeapWriteImage(device, D3D_HEAP_STORAGE_IMAGE, 0, &view, device->null_image_view);
    D3dHeapWriteTexel(device, D3D_HEAP_UNIFORM_TEXEL, 0, &texel, device->null_texel_views[0]);
    D3dHeapWriteTexel(device, D3D_HEAP_STORAGE_TEXEL, 0, &texel, device->null_texel_views[1]);
    D3dHeapWriteBuffer(device, 0, device->null_buffer.buffer, device->null_buffer.offset, NULL_BUFFER_SIZE);
    D3dHeapWriteStorageBuffer(device, 0, device->null_buffer.buffer, device->null_buffer.offset, NULL_BUFFER_SIZE);
    return S_OK;
}

/* ------------------------------------------------------------------ the heap in memory */

#define HEAP_SLOTS (1u << 18)
/* a rounding of the heap's parts no gpu asks more than. */
#define HEAP_ALIGN 65536

const D3dPushLayout D3dPushLayouts[D3D_STAGES] = {
    [D3D_PS] = {0, 16, 23, -1}, [D3D_VS] = {32, 8, 24, 1}, [D3D_HS] = {52, 4, 40, 1},
    [D3D_DS] = {56, 4, 44, 1},  [D3D_GS] = {60, 4, 48, 1}, [D3D_CS] = {0, 16, 16, 1},
};

UINT D3dHeapMappings(D3dStage stage, const DxbcShaderInfo *info, UINT stride, UINT sampler_stride,
                     VkDescriptorSetAndBindingMappingEXT out[D3D_MAPPINGS_MAX])
{
    const D3dPushLayout *layout = &D3dPushLayouts[stage];
    UINT n = 0;
    for (; n < D3D_MAPPINGS_MAX; n++) {
        out[n] = (VkDescriptorSetAndBindingMappingEXT){VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT};
        out[n].bindingCount = 1;
        out[n].resourceMask = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    }
    for (n = 0; n < D3D_HEAP_KINDS; n++) {
        out[n].descriptorSet = DXBC_SET_HEAP;
        out[n].firstBinding = n;
        out[n].source = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT;
        out[n].sourceData.constantOffset.heapArrayStride = n == D3D_HEAP_SAMPLER ? sampler_stride : stride;
    }
    out[n].descriptorSet = DXBC_SET_TABLE;
    out[n].firstBinding = stage;
    if (info->table_count <= layout->table_room) {
        out[n].source = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_DATA_EXT;
        out[n].sourceData.pushDataOffset = layout->table * 4;
    } else {
        out[n].source = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
        out[n].sourceData.pushAddressOffset = layout->table * 4;
    }
    n++;
    for (UINT mask = info->direct_cb_mask; mask; mask &= mask - 1) {
        UINT slot = (UINT)__builtin_ctz(mask);
        out[n].descriptorSet = DXBC_SET_CB;
        out[n].firstBinding = (UINT)dxbc_direct_cb_binding(info->program, slot);
        out[n].source = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT;
        out[n].sourceData.pushIndex.pushOffset = D3dPushCb(layout, slot) * 4;
        out[n].sourceData.pushIndex.heapIndexStride = stride;
        out[n].sourceData.pushIndex.heapArrayStride = stride;
        n++;
    }
    return n;
}

/* whether the gpu's buffer descriptors are what D3dHeapWritePlain writes. */
static BOOL plain_buffers(D3dDevice *device)
{
    static const VkDeviceAddressRangeEXT AT[] = {{0x1000, 256}, {0x7654321000, 65536}, {0xfedcba9100, 48}};
    D3dHeap *heap = &device->heap;
    for (UINT i = 0; i < RTL_NUMBER_OF(AT); i++) {
        VkResourceDescriptorInfoEXT resource = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
        resource.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        resource.data.pAddressRange = &AT[i];
        UINT64 real[2], ours[2];
        VkHostAddressRangeEXT to = {real, sizeof(real)};
        if (device->shared.profile->heap.bufferDescriptorSize != sizeof(real) ||
            device->vk.vkWriteResourceDescriptorsEXT(device->vk.device, 1, &resource, &to) != VK_SUCCESS)
            return FALSE;
        D3dHeap one = {.mapped = (BYTE *)ours, .stride = heap->stride};
        D3dHeapWritePlain(&one, 0, AT[i].address, AT[i].size);
        if (memcmp(real, ours, sizeof(real)))
            return FALSE;
    }
    return TRUE;
}

static void close_memory(D3dDevice *device)
{
    D3dVk *vk = &device->vk;
    D3dHeap *heap = &device->heap;
    if (heap->buffer)
        vk->vkDestroyBuffer(vk->device, heap->buffer, nullptr);
    if (heap->memory)
        vk->vkFreeMemory(vk->device, heap->memory, nullptr);
    heap->buffer = VK_NULL_HANDLE;
    heap->memory = VK_NULL_HANDLE;
    heap->direct = FALSE;
}

static BOOL open_memory(D3dDevice *device)
{
    D3dVk *vk = &device->vk;
    D3dHeap *heap = &device->heap;
    const VkPhysicalDeviceDescriptorHeapPropertiesEXT *p = &device->shared.profile->heap;
    if (!device->has_descriptor_heap || p->maxPushDataSize < D3D_PUSH_DWORDS * 4 || !vk->vkMxWriteDescriptors)
        return FALSE;
    heap->stride = (UINT)D3D_ALIGN(D3D_MAX(p->imageDescriptorSize, p->bufferDescriptorSize),
                                   D3D_MAX(p->imageDescriptorAlignment, p->bufferDescriptorAlignment));
    heap->sampler_stride = (UINT)D3D_ALIGN(p->samplerDescriptorSize, p->samplerDescriptorAlignment);
    VkDeviceSize slots = (VkDeviceSize)HEAP_SLOTS * heap->stride;
    VkDeviceSize resources = slots + p->minResourceHeapReservedRange;
    UINT samplers = (UINT)D3D_MIN(4096 + 1, (p->maxSamplerHeapSize - p->minSamplerHeapReservedRange) / heap->sampler_stride);
    VkDeviceSize sampler_slots = (VkDeviceSize)samplers * heap->sampler_stride;
    heap->samplers = D3D_ALIGN(resources, HEAP_ALIGN);
    if (resources > p->maxResourceHeapSize || samplers < 2048)
        return FALSE;

    VkBufferUsageFlags2CreateInfo usage = {VK_STRUCTURE_TYPE_BUFFER_USAGE_FLAGS_2_CREATE_INFO};
    usage.usage = VK_BUFFER_USAGE_2_DESCRIPTOR_HEAP_BIT_EXT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT;
    VkBufferCreateInfo buffer = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &usage};
    buffer.size = heap->samplers + sampler_slots + p->minSamplerHeapReservedRange;
    if (vk->vkCreateBuffer(vk->device, &buffer, nullptr, &heap->buffer) != VK_SUCCESS)
        return FALSE;
    VkMemoryRequirements req;
    vk->vkGetBufferMemoryRequirements(vk->device, heap->buffer, &req);
    int type = D3dMemoryType(device, D3D_MEMORY_LOCAL, req.memoryTypeBits);
    VkMemoryAllocateFlagsInfo flags = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags, req.size, (UINT)type};
    void *mapped;
    if (type < 0 || vk->vkAllocateMemory(vk->device, &info, nullptr, &heap->memory) != VK_SUCCESS ||
        vk->vkBindBufferMemory(vk->device, heap->buffer, heap->memory, 0) != VK_SUCCESS ||
        vk->vkMapMemory(vk->device, heap->memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
        return FALSE;
    heap->mapped = mapped;

    VkBufferDeviceAddressInfo at = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    at.buffer = heap->buffer;
    VkDeviceAddress address = vk->vkGetBufferDeviceAddress(vk->device, &at);
    heap->resource_bind = (VkBindHeapInfoEXT){VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT};
    heap->resource_bind.heapRange = (VkDeviceAddressRangeEXT){address, resources};
    heap->resource_bind.reservedRangeOffset = slots;
    heap->resource_bind.reservedRangeSize = p->minResourceHeapReservedRange;
    heap->sampler_bind = (VkBindHeapInfoEXT){VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT};
    heap->sampler_bind.heapRange =
        (VkDeviceAddressRangeEXT){address + heap->samplers, sampler_slots + p->minSamplerHeapReservedRange};
    heap->sampler_bind.reservedRangeOffset = sampler_slots;
    heap->sampler_bind.reservedRangeSize = p->minSamplerHeapReservedRange;

    for (UINT i = 0; i < D3D_HEAP_KINDS; i++) {
        if (i == D3D_HEAP_SAMPLER)
            continue;
        VkResourceDescriptorInfoEXT nothing = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
        nothing.type = HEAP_TYPES[i];
        if (write_direct(device, i, 1, &nothing) != VK_SUCCESS)
            return FALSE;
        heap->null[i] = i;
        heap->pool[i] = 0;
    }
    heap->pool[D3D_HEAP_SAMPLER] = D3D_HEAP_SAMPLER;
    heap->next[0] = D3D_HEAP_KINDS;
    heap->capacity[0] = HEAP_SLOTS;
    heap->next[D3D_HEAP_SAMPLER] = 1;
    heap->capacity[D3D_HEAP_SAMPLER] = samplers;
    heap->plain = plain_buffers(device);
    heap->direct = TRUE;
    return TRUE;
}

/* ------------------------------------------------------------------ the heap in a set */

static HRESULT open_sets(D3dDevice *device)
{
    D3dVk *vk = &device->vk;
    D3dHeap *heap = &device->heap;
    VkPhysicalDeviceVulkan12Properties p12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
    VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &p12};
    vk->vkGetPhysicalDeviceProperties2(vk->physical, &props);
    UINT limits[D3D_HEAP_KINDS] = {
        p12.maxDescriptorSetUpdateAfterBindSampledImages, p12.maxDescriptorSetUpdateAfterBindStorageImages,
        p12.maxDescriptorSetUpdateAfterBindSampledImages, p12.maxDescriptorSetUpdateAfterBindStorageImages,
        p12.maxDescriptorSetUpdateAfterBindSamplers,      p12.maxDescriptorSetUpdateAfterBindUniformBuffers,
        p12.maxDescriptorSetUpdateAfterBindStorageBuffers,
    };
    /* Each renamed buffer range needs its own descriptor. */
    static const UINT wanted[D3D_HEAP_KINDS] = {1 << 18, 1 << 16, 1 << 16, 1 << 16, 4096 + 1, 1 << 18, 1 << 16};
    VkDescriptorSetLayoutBinding bindings[D3D_HEAP_KINDS];
    VkDescriptorBindingFlags flags[D3D_HEAP_KINDS];
    VkDescriptorPoolSize sizes[D3D_HEAP_KINDS];
    for (UINT i = 0; i < D3D_HEAP_KINDS; i++) {
        heap->capacity[i] = D3D_MIN(wanted[i], limits[i]);
        heap->next[i] = 1;
        heap->pool[i] = i;
        heap->null[i] = 0;
        bindings[i] = (VkDescriptorSetLayoutBinding){i, HEAP_TYPES[i], heap->capacity[i], VK_SHADER_STAGE_ALL};
        flags[i] = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                   VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
        sizes[i] = (VkDescriptorPoolSize){HEAP_TYPES[i], heap->capacity[i]};
    }
    VkDescriptorSetLayoutBindingFlagsCreateInfo binding_flags = {
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    binding_flags.bindingCount = D3D_HEAP_KINDS;
    binding_flags.pBindingFlags = flags;
    VkDescriptorSetLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &binding_flags};
    layout.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    layout.bindingCount = D3D_HEAP_KINDS;
    layout.pBindings = bindings;
    if (vk->vkCreateDescriptorSetLayout(vk->device, &layout, nullptr, &device->heap_layout) != VK_SUCCESS)
        return E_FAIL;

    VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    pool.maxSets = 1;
    pool.poolSizeCount = D3D_HEAP_KINDS;
    pool.pPoolSizes = sizes;
    if (vk->vkCreateDescriptorPool(vk->device, &pool, nullptr, &device->heap_pool) != VK_SUCCESS)
        return E_FAIL;
    VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = device->heap_pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &device->heap_layout;
    if (vk->vkAllocateDescriptorSets(vk->device, &alloc, &heap->set) != VK_SUCCESS)
        return E_FAIL;

    /* binding tables: a dynamic uniform buffer per stage. */
    VkDescriptorSetLayoutBinding tables[D3D_STAGES];
    for (UINT i = 0; i < D3D_STAGES; i++)
        tables[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_ALL};
    VkDescriptorSetLayoutCreateInfo table_layout = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    table_layout.bindingCount = D3D_STAGES;
    table_layout.pBindings = tables;
    if (vk->vkCreateDescriptorSetLayout(vk->device, &table_layout, nullptr, &device->table_layout) != VK_SUCCESS)
        return E_FAIL;
    VkDescriptorPoolSize table_size = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1024 * D3D_STAGES};
    VkDescriptorPoolCreateInfo table_pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    /* a chunk's set goes back when the chunk does. */
    table_pool.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    table_pool.maxSets = 1024;
    table_pool.poolSizeCount = 1;
    table_pool.pPoolSizes = &table_size;
    if (vk->vkCreateDescriptorPool(vk->device, &table_pool, nullptr, &device->table_pool) != VK_SUCCESS)
        return E_FAIL;

    if (device->has_push_descriptor) {
        VkDescriptorSetLayoutBinding cbs[DXBC_DIRECT_CB_BINDINGS];
        for (UINT i = 0; i < DXBC_DIRECT_CB_BINDINGS; i++)
            cbs[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL};
        VkDescriptorSetLayoutCreateInfo cb_layout = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        cb_layout.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
        cb_layout.bindingCount = DXBC_DIRECT_CB_BINDINGS;
        cb_layout.pBindings = cbs;
        if (vk->vkCreateDescriptorSetLayout(vk->device, &cb_layout, nullptr, &device->cb_layout) != VK_SUCCESS)
            device->cb_layout = VK_NULL_HANDLE;
        device->direct_cbs = device->cb_layout != VK_NULL_HANDLE;
    }

    VkDescriptorSetLayout sets[3] = {device->heap_layout, device->table_layout, device->cb_layout};
    VkPipelineLayoutCreateInfo pipeline = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline.setLayoutCount = device->cb_layout ? 3 : 2;
    pipeline.pSetLayouts = sets;
    if (vk->vkCreatePipelineLayout(vk->device, &pipeline, nullptr, &device->pipeline_layout) != VK_SUCCESS)
        return E_FAIL;

    if (device->has_null_descriptor) {
        D3dHeapWriteImage(device, D3D_HEAP_SAMPLED_IMAGE, 0, nullptr, VK_NULL_HANDLE);
        D3dHeapWriteImage(device, D3D_HEAP_STORAGE_IMAGE, 0, nullptr, VK_NULL_HANDLE);
        D3dHeapWriteTexel(device, D3D_HEAP_UNIFORM_TEXEL, 0, nullptr, VK_NULL_HANDLE);
        D3dHeapWriteTexel(device, D3D_HEAP_STORAGE_TEXEL, 0, nullptr, VK_NULL_HANDLE);
        D3dHeapWriteBuffer(device, 0, VK_NULL_HANDLE, 0, VK_WHOLE_SIZE);
        D3dHeapWriteStorageBuffer(device, 0, VK_NULL_HANDLE, 0, VK_WHOLE_SIZE);
    } else if (FAILED(null_stand_ins(device))) {
        return E_FAIL;
    }
    return S_OK;
}

HRESULT D3dHeapInit(D3dDevice *device)
{
    D3dVk *vk = &device->vk;
    if (open_memory(device)) {
        device->direct_cbs = TRUE;
    } else {
        close_memory(device);
        HRESULT hr = open_sets(device);
        if (FAILED(hr))
            return hr;
    }
    /* the null sampler is direct3d's default sampler state. */
    VkSamplerCreateInfo sampler = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    if (!device->heap.direct && vk->vkCreateSampler(vk->device, &sampler, nullptr, &device->null_sampler) != VK_SUCCESS)
        return E_FAIL;
    D3dHeapWriteSampler(device, 0, &sampler, device->null_sampler);
    return S_OK;
}

/* ------------------------------------------------------------------ constant buffer descriptors */

static UINT64 cbv_hash(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size)
{
    return ((UINT64)(UINT_PTR)buffer * 0x9E3779B97F4A7C15ull) ^ (offset * 0xC2B2AE3D27D4EB4Full) ^ size;
}

/* cached per range, made the first time it is bound. */
UINT D3dCbvIndex(D3dDevice *device, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size)
{
    size = D3D_MIN(size, D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16);
    UINT64 hash = cbv_hash(buffer, offset, size);
    AcquireSRWLockShared(&device->cbv_lock);
    if (device->cbv_capacity) {
        UINT mask = device->cbv_capacity - 1;
        for (UINT i = (UINT)(hash >> 32) & mask;; i = (i + 1) & mask) {
            D3dCbvEntry *e = &device->cbv[i];
            if (!e->buffer)
                break;
            if (e->buffer == buffer && e->offset == offset && e->size == size) {
                UINT index = e->index;
                ReleaseSRWLockShared(&device->cbv_lock);
                return index;
            }
        }
    }
    ReleaseSRWLockShared(&device->cbv_lock);

    UINT index = D3dHeapAlloc(device, D3D_HEAP_UNIFORM_BUFFER);
    if (!index)
        return 0;
    D3dHeapWriteBuffer(device, index, buffer, offset, size);
    AcquireSRWLockExclusive(&device->cbv_lock);
    if ((device->cbv_count + 1) * 2 > device->cbv_capacity) {
        UINT capacity = device->cbv_capacity ? device->cbv_capacity * 2 : 1024;
        D3dCbvEntry *table = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, capacity * sizeof(*table));
        if (table) {
            for (UINT i = 0; i < device->cbv_capacity; i++) {
                D3dCbvEntry *e = &device->cbv[i];
                if (!e->buffer)
                    continue;
                UINT j = (UINT)(cbv_hash(e->buffer, e->offset, e->size) >> 32) & (capacity - 1);
                while (table[j].buffer)
                    j = (j + 1) & (capacity - 1);
                table[j] = *e;
            }
            HeapFree(GetProcessHeap(), 0, device->cbv);
            device->cbv = table;
            device->cbv_capacity = capacity;
        }
    }
    if ((device->cbv_count + 1) * 2 <= device->cbv_capacity) {
        UINT mask = device->cbv_capacity - 1;
        UINT i = (UINT)(hash >> 32) & mask;
        while (device->cbv[i].buffer && !(device->cbv[i].buffer == buffer && device->cbv[i].offset == offset &&
                                          device->cbv[i].size == size))
            i = (i + 1) & mask;
        if (!device->cbv[i].buffer) {
            device->cbv[i] = (D3dCbvEntry){buffer, offset, size, index};
            device->cbv_count++;
        } else {
            /* another thread made it first. */
            D3dHeapFree(device, D3D_HEAP_UNIFORM_BUFFER, index);
            index = device->cbv[i].index;
        }
    }
    ReleaseSRWLockExclusive(&device->cbv_lock);
    return index;
}

/*
 * drops the ranges of a buffer about to be destroyed. vulkan-1 hands its handle to the next object made, and a later
 * buffer with it would otherwise find descriptors pointing at freed memory.
 */
void D3dCbvForget(D3dDevice *device, VkBuffer buffer)
{
    AcquireSRWLockExclusive(&device->cbv_lock);
    UINT mask = device->cbv_capacity - 1;
    for (UINT s = 0; s < device->cbv_capacity; s++) {
        while (device->cbv[s].buffer == buffer) {
            D3dHeapFree(device, D3D_HEAP_UNIFORM_BUFFER, device->cbv[s].index);
            device->cbv_count--;
            /* backward shift deletion keeps every probe chain unbroken. */
            UINT hole = s;
            for (UINT j = (hole + 1) & mask; device->cbv[j].buffer; j = (j + 1) & mask) {
                D3dCbvEntry *e = &device->cbv[j];
                UINT home = (UINT)(cbv_hash(e->buffer, e->offset, e->size) >> 32) & mask;
                if (((j - home) & mask) >= ((j - hole) & mask)) {
                    device->cbv[hole] = *e;
                    hole = j;
                }
            }
            device->cbv[hole] = (D3dCbvEntry){};
        }
    }
    ReleaseSRWLockExclusive(&device->cbv_lock);
}

/* ------------------------------------------------------------------ deferred destruction */

static void destroy(D3dDevice *device, D3dGarbage *g)
{
    D3dVk *vk = &device->vk;
    switch (g->type) {
    case D3D_GARBAGE_IMAGE:
        vk->vkDestroyImage(vk->device, (VkImage)g->handle, nullptr);
        break;
    case D3D_GARBAGE_IMAGE_VIEW:
        vk->vkDestroyImageView(vk->device, (VkImageView)g->handle, nullptr);
        break;
    case D3D_GARBAGE_BUFFER_VIEW:
        vk->vkDestroyBufferView(vk->device, (VkBufferView)g->handle, nullptr);
        break;
    case D3D_GARBAGE_SAMPLER:
        vk->vkDestroySampler(vk->device, (VkSampler)g->handle, nullptr);
        break;
    case D3D_GARBAGE_SHADER:
        vk->vkDestroyShaderEXT(vk->device, (VkShaderEXT)g->handle, nullptr);
        break;
    case D3D_GARBAGE_PIPELINE:
        vk->vkDestroyPipeline(vk->device, (VkPipeline)g->handle, nullptr);
        break;
    case D3D_GARBAGE_QUERY_POOL:
        vk->vkDestroyQueryPool(vk->device, (VkQueryPool)g->handle, nullptr);
        break;
    case D3D_GARBAGE_MEMORY:
        D3dFree(device, &g->alloc);
        break;
    case D3D_GARBAGE_HEAP:
        heap_release(device, g->heap_kind, (UINT)g->handle, 0);
        break;
    case D3D_GARBAGE_BORDER_COLOR:
        vk->vkUnregisterCustomBorderColorEXT(vk->device, (UINT)g->handle - 1);
        break;
    case D3D_GARBAGE_COMMAND_POOL:
        vk->vkDestroyCommandPool(vk->device, (VkCommandPool)g->handle, nullptr);
        break;
    case D3D_GARBAGE_SEMAPHORE:
        vk->vkDestroySemaphore(vk->device, (VkSemaphore)g->handle, nullptr);
        break;
    case D3D_GARBAGE_SHARED_SEMAPHORE:
        device->shared.adapter->lpVtbl->ReleaseSemaphore(device->shared.adapter, device->shared.vk,
                                                         (void *)(UINT_PTR)g->handle);
        break;
    }
}

static void defer(D3dDevice *device, const D3dGarbage *g)
{
    if (g->serial <= device->completed) {
        D3dGarbage copy = *g;
        destroy(device, &copy);
        return;
    }
    AcquireSRWLockExclusive(&device->garbage_lock);
    if (device->garbage_count == device->garbage_capacity) {
        UINT capacity = device->garbage_capacity ? device->garbage_capacity * 2 : 256;
        D3dGarbage *list = device->garbage
                               ? HeapReAlloc(GetProcessHeap(), 0, device->garbage, capacity * sizeof(*list))
                               : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(*list));
        if (!list) {
            ReleaseSRWLockExclusive(&device->garbage_lock);
            /* leak rather than free something still in use. */
            return;
        }
        device->garbage = list;
        device->garbage_capacity = capacity;
    }
    device->garbage[device->garbage_count++] = *g;
    ReleaseSRWLockExclusive(&device->garbage_lock);
}

void D3dDefer(D3dDevice *device, UINT64 serial, D3dGarbageType type, UINT64 handle)
{
    if (!handle)
        return;
    D3dGarbage g = {serial, type, handle};
    if (type == D3D_GARBAGE_HEAP) {
        g.heap_kind = (UINT)(handle >> 32);
        g.handle = (UINT)handle;
    }
    defer(device, &g);
}

void D3dDeferFree(D3dDevice *device, UINT64 serial, D3dAllocation *alloc)
{
    if (!alloc->block && !alloc->memory)
        return;
    D3dGarbage g = {serial, D3D_GARBAGE_MEMORY};
    g.alloc = *alloc;
    memset(alloc, 0, sizeof(*alloc));
    defer(device, &g);
}

void D3dCollectGarbage(D3dDevice *device)
{
    AcquireSRWLockExclusive(&device->garbage_lock);
    UINT64 completed = device->completed;
    UINT kept = 0;
    for (UINT i = 0; i < device->garbage_count; i++) {
        if (device->garbage[i].serial <= completed)
            destroy(device, &device->garbage[i]);
        else
            device->garbage[kept++] = device->garbage[i];
    }
    device->garbage_count = kept;
    ReleaseSRWLockExclusive(&device->garbage_lock);
    D3dMemorySweep(device, FALSE);
}

void D3dHeapDestroy(D3dDevice *device)
{
    D3dVk *vk = &device->vk;
    for (UINT i = 0; i < 2; i++)
        if (device->null_texel_views[i])
            vk->vkDestroyBufferView(vk->device, device->null_texel_views[i], nullptr);
    if (device->null_image_view)
        vk->vkDestroyImageView(vk->device, device->null_image_view, nullptr);
    if (device->null_image)
        vk->vkDestroyImage(vk->device, device->null_image, nullptr);
    close_memory(device);
    for (UINT i = 0; i < D3D_HEAP_KINDS; i++) {
        HeapFree(GetProcessHeap(), 0, device->heap.freed[i].index);
        HeapFree(GetProcessHeap(), 0, device->heap.freed[i].serial);
    }
    HeapFree(GetProcessHeap(), 0, device->cbv);
    HeapFree(GetProcessHeap(), 0, device->garbage);
}
