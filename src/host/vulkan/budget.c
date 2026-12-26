#include "mvk_host.h"

#include <stdlib.h>
#include <string.h>

#define MAX_DEVICES 256
#define MARGIN_MIN (256ull << 20)
#define WARN_INTERVAL_NS 1000000000ull

typedef struct BudgetDevice {
    VkDevice device;
    VkPhysicalDevice physical;
    PFN_vkAllocateMemory allocate;
    VkPhysicalDeviceMemoryProperties memory;
    PFN_vkGetImageMemoryRequirements image_requirements;
    PFN_vkGetBufferMemoryRequirements buffer_requirements;
    bool budgets; /* the device reports VK_EXT_memory_budget. */
    bool pageable; /* its video memory is memory of the host the kernel may swap out. */
    /*
     * for each type of video memory, the one of system memory its resources
     * take as well, or -1.
     */
    int8_t spill[VK_MAX_MEMORY_TYPES];
    /* video memory without host access every image and buffer takes, or -1. */
    int32_t promote;
} BudgetDevice;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static BudgetDevice g_devices[MAX_DEVICES];
static PFN_vkGetPhysicalDeviceMemoryProperties2 g_properties2;
static PFN_vkEnumerateDeviceExtensionProperties g_extensions;
/* bytes being allocated on each heap, which the driver does not count yet. */
static VkDeviceSize g_pending[VK_MAX_MEMORY_HEAPS];
static uint64_t g_warned;

/*
 * the room the desktop and the driver keep on a heap of size bytes: a twelfth
 * or 256 MiB. the driver takes what it needs for a process's command streams
 * and shaders from there, and without it a game that fills its budget sees the
 * gpu fault on command memory the driver could not get.
 */
static VkDeviceSize margin_of(VkDeviceSize size)
{
  return MIME_MAX(size / 12, MARGIN_MIN);
}

static bool has_budget_extension(VkPhysicalDevice physical)
{
    uint32_t count = 0;
    if (!g_extensions || g_extensions(physical, nullptr, &count, nullptr) < 0 || !count)
        return false;
    VkExtensionProperties *list = calloc(count, sizeof(*list));
    bool found = false;
    if (list && g_extensions(physical, nullptr, &count, list) >= 0)
        for (uint32_t i = 0; i < count && !found; i++)
            found = !strcmp(list[i].extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    free(list);
    return found;
}

/*
 * the video memory of an intel gpu that shares the host's memory is shmem of the kernel's i915 or xe driver, which
 * swaps out what the gpu does not use when the host needs memory, so it fills the swap past the host's memory. memory
 * imported from a file is pinned by the same drivers and never written out.
 */
static bool pageable_memory(MvkConnection *c)
{
    if (!c->fn.vkGetPhysicalDeviceProperties2)
        return false;
    VkPhysicalDeviceDriverProperties driver = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &driver};
    c->fn.vkGetPhysicalDeviceProperties2(c->physical_device, &props);
    return props.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU &&
           driver.driverID == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA;
}

/* under g_lock. */
static BudgetDevice *find_device(VkDevice device)
{
    for (int i = 0; i < MAX_DEVICES; i++)
        if (g_devices[i].device == device)
            return &g_devices[i];
    return nullptr;
}

/*
 * what the driver says the process may still take from each heap, the margin left out. the driver's budget is what the
 * host has free, and a pageable heap may also take the swap, as WDDM pages video memory out to the page file: the
 * program goes on, slower, where windows would not fail it.
 */
static bool read_room(VkPhysicalDevice physical, const VkPhysicalDeviceMemoryProperties *memory, bool pageable,
                      VkDeviceSize room[VK_MAX_MEMORY_HEAPS])
{
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, &budget};
    if (!g_properties2)
        return false;
    g_properties2(physical, &props);
    for (uint32_t i = 0; i < memory->memoryHeapCount; i++) {
        VkDeviceSize size = memory->memoryHeaps[i].size, limit = budget.heapBudget[i] ? budget.heapBudget[i] : size;
        limit = limit > margin_of(size) ? limit - margin_of(size) : 0;
        room[i] = limit > budget.heapUsage[i] ? limit - budget.heapUsage[i] : 0;
        if (pageable && (memory->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) {
            /* the heap is this process's alone, the desktop's share is kept by the host's room. */
            VkDeviceSize cap = size > budget.heapUsage[i] ? size - budget.heapUsage[i] : 0;
            room[i] = MIME_MAX(room[i], MIME_MIN(cap, mime_memory_pageable_room()));
        }
    }
    return true;
}

static bool imports(const VkMemoryAllocateInfo *info)
{
    for (const VkBaseInStructure *s = info->pNext; s; s = s->pNext)
        if (s->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT ||
            s->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR)
            return true;
    return false;
}

/* takes size bytes of heap if they fit, to be given back by release once the driver has them. */
static bool reserve(const BudgetDevice *d, uint32_t heap, VkDeviceSize size)
{
    VkDeviceSize room[VK_MAX_MEMORY_HEAPS];
    bool fits;
    if (d->budgets && read_room(d->physical, &d->memory, d->pageable, room))
        fits = g_pending[heap] + size <= room[heap];
    else
        fits = size <= d->memory.memoryHeaps[heap].size - MIME_MIN(margin_of(d->memory.memoryHeaps[heap].size),
                                                                    d->memory.memoryHeaps[heap].size);
    if (fits)
        g_pending[heap] += size;
    return fits;
}

/* under g_lock. */
static void warn_refused(const BudgetDevice *d, uint32_t heap, VkDeviceSize size)
{
    uint64_t now = mime_now_ns();
    if (now - g_warned > WARN_INTERVAL_NS) {
        g_warned = now;
        mime_warn("vulkan: %llu KiB more on heap %u do not fit with %llu MiB "
                  "kept for the desktop, and cannot go to system memory, "
                  "refused",
                  (unsigned long long)(size >> 10), heap,
                  (unsigned long long)(margin_of(d->memory.memoryHeaps[heap].size) >> 20));
    }
}

#define PROBES_MAX 8

/*
 * the memory types that each kind of resource the gpu has takes, a mask for
 * each. returns how many, 0 when they cannot be told.
 */
static uint32_t probe_resources(MvkConnection *c, bool addresses,
                                uint32_t bits[PROBES_MAX])
{
  if (!c->fn.vkCreateImage || !c->fn.vkGetImageMemoryRequirements ||
      !c->fn.vkDestroyImage || !c->fn.vkCreateBuffer ||
      !c->fn.vkGetBufferMemoryRequirements || !c->fn.vkDestroyBuffer)
    return 0;
  static const struct {
    VkFormat format;
    VkImageUsageFlags usage;
    VkSampleCountFlagBits samples;
    VkImageTiling tiling;
  } images[] = {
    {VK_FORMAT_R8G8B8A8_UNORM,
     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
     VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL},
    {VK_FORMAT_R16G16B16A16_SFLOAT,
     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
     VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL},
    {VK_FORMAT_D32_SFLOAT,
     VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
     VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL},
    {VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
     VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL},
    {VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
     VK_SAMPLE_COUNT_4_BIT, VK_IMAGE_TILING_OPTIMAL},
    {VK_FORMAT_BC7_UNORM_BLOCK,
     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
     VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL},
    {VK_FORMAT_R8G8B8A8_UNORM,
     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
       VK_IMAGE_USAGE_TRANSFER_DST_BIT,
     VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_LINEAR},
  };
  static_assert(MIME_ARRAY_COUNT(images) < PROBES_MAX);
  uint32_t count = 0;
  VkMemoryRequirements req;
  for (size_t i = 0; i < MIME_ARRAY_COUNT(images); i++) {
    VkImageCreateInfo info = {
      VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, nullptr, 0, VK_IMAGE_TYPE_2D,
      images[i].format, {256, 256, 1}, 1, 1, images[i].samples,
      images[i].tiling, images[i].usage, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr,
      VK_IMAGE_LAYOUT_UNDEFINED
    };
    VkImage image;
    /* a format the gpu does not have is left out. */
    if (c->fn.vkCreateImage(c->device, &info, nullptr, &image) != VK_SUCCESS)
      continue;
    c->fn.vkGetImageMemoryRequirements(c->device, image, &req);
    c->fn.vkDestroyImage(c->device, image, nullptr);
    bits[count++] = req.memoryTypeBits;
  }
  VkBufferCreateInfo binfo = {
    VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, 65536,
    VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
      VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
      VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
      VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
    VK_SHARING_MODE_EXCLUSIVE
  };
  if (addresses)
    binfo.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  VkBuffer buffer;
  if (c->fn.vkCreateBuffer(c->device, &binfo, nullptr, &buffer) != VK_SUCCESS) {
    if (!addresses)
      return 0;
    binfo.usage &= ~VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    if (c->fn.vkCreateBuffer(c->device, &binfo, nullptr, &buffer) != VK_SUCCESS)
      return 0;
  }
  c->fn.vkGetBufferMemoryRequirements(c->device, buffer, &req);
  c->fn.vkDestroyBuffer(c->device, buffer, nullptr);
  bits[count++] = req.memoryTypeBits;
  return count;
}

/* whether what lives in type from may live in type to of system memory. */
static bool takes_over(const VkPhysicalDeviceMemoryProperties *memory,
                       uint32_t from, uint32_t to, const uint32_t *bits,
                       uint32_t count)
{
  const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                     VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                     VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
  const VkMemoryPropertyFlags special =
    VK_MEMORY_PROPERTY_PROTECTED_BIT |
    VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT |
    VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD |
    VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD;
  VkMemoryPropertyFlags had = memory->memoryTypes[from].propertyFlags;
  VkMemoryPropertyFlags has = memory->memoryTypes[to].propertyFlags;
  if ((memory->memoryHeaps[memory->memoryTypes[to].heapIndex].flags &
       VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ||
      (had & special) != (has & special) ||
      (has & (VK_MEMORY_PROPERTY_PROTECTED_BIT |
              VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT)))
    return false;
  /* the guest maps it as the type it asked for. */
  if ((had & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && (had & host & ~has))
    return false;
  bool taken = false;
  for (uint32_t i = 0; i < count; i++) {
    if (!(bits[i] & (1u << from)))
      continue;
    if (!(bits[i] & (1u << to)))
      return false;
    taken = true;
  }
  return taken;
}

/*
 * the types of system memory that video memory spills to. WDDM pages video
 * memory out to system memory when a program asks for more than the gpu has,
 * so its allocations succeed and the program runs slower. the Linux drivers
 * refuse instead, NVIDIA at the size of the heap with
 * VK_ERROR_OUT_OF_DEVICE_MEMORY, and a game that only retries freezes. NVIDIA
 * lets images of every kind and buffers live in its type 0, system memory
 * without any property, which is where they go. what the guest maps goes to
 * memory it can map the same way.
 */
static void place_types(MvkConnection *c, BudgetDevice *d, bool addresses)
{
  const VkPhysicalDeviceMemoryProperties *memory = &d->memory;
  const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                     VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                     VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
  uint32_t bits[PROBES_MAX], all = ~0u;
  uint32_t count = probe_resources(c, addresses, bits);
  for (uint32_t i = 0; i < count; i++)
    all &= bits[i];
  d->promote = -1;
  for (uint32_t i = 0; i < VK_MAX_MEMORY_TYPES; i++)
    d->spill[i] = -1;
  if (!count)
    return;
  for (uint32_t i = 0; i < memory->memoryTypeCount; i++) {
    const VkMemoryType *t = &memory->memoryTypes[i];
    if (!(memory->memoryHeaps[t->heapIndex].flags &
          VK_MEMORY_HEAP_DEVICE_LOCAL_BIT))
      continue;
    if (d->promote < 0 && (all & (1u << i)) &&
        t->propertyFlags == VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
      d->promote = (int32_t)i;
    /* the type with the same host access comes first. */
    bool same = false;
    for (uint32_t k = 0; k < memory->memoryTypeCount && !same; k++) {
      if (!takes_over(memory, i, k, bits, count))
        continue;
      VkMemoryPropertyFlags has = memory->memoryTypes[k].propertyFlags;
      same = !((t->propertyFlags ^ has) & host);
      if (same || d->spill[i] < 0)
        d->spill[i] = (int8_t)k;
    }
  }
}

/*
 * whether an allocation may be made of another type. an export keeps its type
 * for the importer, and a captured address its place. under g_lock.
 */
static bool may_move(const BudgetDevice *d, const VkMemoryAllocateInfo *info,
                     int32_t type)
{
  for (const VkBaseInStructure *s = info->pNext; s; s = s->pNext) {
    if (s->sType == VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO ||
        s->sType ==
          VK_STRUCTURE_TYPE_MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO)
      return false;
    if (s->sType != VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO)
      continue;
    const VkMemoryDedicatedAllocateInfo *dedicated =
      (const VkMemoryDedicatedAllocateInfo *)s;
    if (!dedicated->image && !dedicated->buffer)
      continue;
    VkMemoryRequirements req = {};
    if (dedicated->image && d->image_requirements)
      d->image_requirements(d->device, dedicated->image, &req);
    else if (dedicated->buffer && d->buffer_requirements)
      d->buffer_requirements(d->device, dedicated->buffer, &req);
    if (!(req.memoryTypeBits & (1u << type)))
      return false;
  }
  return true;
}

/*
 * system memory the cpu does not map, which the gpu alone uses, goes to video memory while the margin has room. that
 * is what NVIDIA does on windows for the programs its profiles name, and WDDM moves it out when the room is needed.
 * its driver here fills the gpu to the last page doing it, and does not on pageable devices, see vulkan.c. under
 * g_lock.
 */
static bool promotable(const BudgetDevice *d, const VkMemoryAllocateInfo *info,
                       uint32_t types)
{
  const VkMemoryType *t = &d->memory.memoryTypes[info->memoryTypeIndex];
  return d->promote >= 0 && (types & (1u << d->promote)) &&
         !t->propertyFlags &&
         !(d->memory.memoryHeaps[t->heapIndex].flags &
           VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) &&
         may_move(d, info, d->promote);
}

/* the system memory type video memory spills to, or -1. under g_lock. */
static int32_t spill_type(const BudgetDevice *d,
                          const VkMemoryAllocateInfo *info, uint32_t types)
{
  int32_t type = d->spill[info->memoryTypeIndex];
  return type >= 0 && (types & (1u << type)) && may_move(d, info, type) ? type :
                                                                          -1;
}

/*
 * video memory past the budget, or that the driver has none left for, goes to
 * system memory, as WDDM would page it out, and the program goes on slower.
 * only with room in system memory, else the program hears what windows tells
 * when both are full. under g_lock, which is let go while the driver works.
 */
static VkResult allocate_local(BudgetDevice *d,
                               const VkMemoryAllocateInfo *info,
                               const VkAllocationCallbacks *a, uint32_t types,
                               VkDeviceMemory *memory)
{
  VkDevice device = d->device;
  PFN_vkAllocateMemory allocate = d->allocate;
  uint32_t heap = d->memory.memoryTypes[info->memoryTypeIndex].heapIndex;
  VkResult r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
  if (reserve(d, heap, info->allocationSize)) {
    pthread_mutex_unlock(&g_lock);
    r = allocate(device, info, a, memory);
    pthread_mutex_lock(&g_lock);
    g_pending[heap] -= info->allocationSize;
  }
  if (r != VK_ERROR_OUT_OF_DEVICE_MEMORY)
    return r;
  int32_t spill = spill_type(d, info, types);
  if (spill >= 0 && info->allocationSize <= mime_memory_room()) {
    VkMemoryAllocateInfo moved = *info;
    moved.memoryTypeIndex = (uint32_t)spill;
    pthread_mutex_unlock(&g_lock);
    r = allocate(device, &moved, a, memory);
    pthread_mutex_lock(&g_lock);
    if (r == VK_SUCCESS)
      return r;
  }
  warn_refused(d, heap, info->allocationSize);
  return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

/*
 * system memory without host access, in video memory while it fits. under
 * g_lock, like allocate_local.
 */
static bool promote_memory(BudgetDevice *d, const VkMemoryAllocateInfo *info,
                           const VkAllocationCallbacks *a,
                           VkDeviceMemory *memory)
{
  VkDevice device = d->device;
  PFN_vkAllocateMemory allocate = d->allocate;
  VkMemoryAllocateInfo moved = *info;
  moved.memoryTypeIndex = (uint32_t)d->promote;
  uint32_t heap = d->memory.memoryTypes[d->promote].heapIndex;
  if (!reserve(d, heap, info->allocationSize))
    return false;
  pthread_mutex_unlock(&g_lock);
  VkResult r = allocate(device, &moved, a, memory);
  pthread_mutex_lock(&g_lock);
  g_pending[heap] -= info->allocationSize;
  return r == VK_SUCCESS;
}

static VkResult allocate_types(VkDevice device,
                               const VkMemoryAllocateInfo *info,
                               const VkAllocationCallbacks *a, uint32_t types,
                               VkDeviceMemory *memory)
{
  pthread_mutex_lock(&g_lock);
  BudgetDevice *d = find_device(device);
  if (!d) {
    pthread_mutex_unlock(&g_lock);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  PFN_vkAllocateMemory allocate = d->allocate;
  if (info->memoryTypeIndex < d->memory.memoryTypeCount && !imports(info)) {
    uint32_t heap = d->memory.memoryTypes[info->memoryTypeIndex].heapIndex;
    bool done = true;
    VkResult r = VK_SUCCESS;
    if (d->memory.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
      r = allocate_local(d, info, a, types, memory);
    else if (promotable(d, info, types) && promote_memory(d, info, a, memory))
      r = VK_SUCCESS;
    /* this is host RAM the guest's own grants do not cover. */
    else if (info->allocationSize > mime_memory_room())
      r = VK_ERROR_OUT_OF_HOST_MEMORY;
    else
      done = false;
    if (done) {
      pthread_mutex_unlock(&g_lock);
      return r;
    }
  }
  pthread_mutex_unlock(&g_lock);
  return allocate(device, info, a, memory);
}

static VKAPI_ATTR VkResult VKAPI_CALL
allocate_memory(VkDevice device, const VkMemoryAllocateInfo *info,
                const VkAllocationCallbacks *a, VkDeviceMemory *memory)
{
  return allocate_types(device, info, a, ~0u, memory);
}

VkResult mvk_budget_allocate(MvkConnection *c, const VkMemoryAllocateInfo *info,
                             uint32_t types, VkDeviceMemory *memory)
{
  if (c->fn.vkAllocateMemory != allocate_memory)
    return c->fn.vkAllocateMemory(c->device, info, nullptr, memory);
  return allocate_types(c->device, info, nullptr, types, memory);
}

bool mvk_budget_fits(MvkConnection *c, VkDeviceSize size)
{
    pthread_mutex_lock(&g_lock);
    BudgetDevice *d = c->device ? find_device(c->device) : nullptr;
    bool fits = true;
    if (d) {
        for (uint32_t i = 0; i < d->memory.memoryHeapCount; i++)
            if (d->memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                fits = reserve(d, i, size);
                if (fits)
                    g_pending[i] -= size;
                break;
            }
    }
    pthread_mutex_unlock(&g_lock);
    return fits;
}

/* the guest sees budgets with the desktop's margin taken out, which is what allocations are held to. */
static void lower_budgets(VkPhysicalDeviceMemoryProperties2 *props)
{
    for (VkBaseOutStructure *s = (VkBaseOutStructure *)props->pNext; s; s = s->pNext) {
        if (s->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT)
            continue;
        VkPhysicalDeviceMemoryBudgetPropertiesEXT *b = (VkPhysicalDeviceMemoryBudgetPropertiesEXT *)s;
        const VkPhysicalDeviceMemoryProperties *m = &props->memoryProperties;
        for (uint32_t i = 0; i < m->memoryHeapCount; i++) {
            if (!(m->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) || !b->heapBudget[i])
                continue;
            VkDeviceSize margin = margin_of(m->memoryHeaps[i].size);
            b->heapBudget[i] = b->heapBudget[i] > margin ? b->heapBudget[i] - margin : 0;
        }
    }
}

static VKAPI_ATTR void VKAPI_CALL memory_properties2(VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties2 *props)
{
    g_properties2(physical, props);
    lower_budgets(props);
}

static bool uses_addresses(const VkDeviceCreateInfo *info)
{
  const VkBaseInStructure *s = info ? info->pNext : nullptr;
  for (; s; s = s->pNext) {
    switch (s->sType) {
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES:
        if (((const VkPhysicalDeviceVulkan12Features *)s)
              ->bufferDeviceAddress)
          return true;
        break;
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES:
        if (((const VkPhysicalDeviceBufferDeviceAddressFeatures *)s)
              ->bufferDeviceAddress)
          return true;
        break;
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_EXT:
        if (((const VkPhysicalDeviceBufferDeviceAddressFeaturesEXT *)s)
              ->bufferDeviceAddress)
          return true;
        break;
      default:
        break;
    }
  }
  return false;
}

void mvk_budget_hook(MvkConnection *c, const VkDeviceCreateInfo *info)
{
    pthread_mutex_lock(&g_lock);
    if (c->fn.vkGetPhysicalDeviceMemoryProperties2 && c->fn.vkGetPhysicalDeviceMemoryProperties2 != memory_properties2) {
        g_properties2 = c->fn.vkGetPhysicalDeviceMemoryProperties2;
        c->fn.vkGetPhysicalDeviceMemoryProperties2 = memory_properties2;
    }
    if (c->fn.vkGetPhysicalDeviceMemoryProperties2KHR && g_properties2)
        c->fn.vkGetPhysicalDeviceMemoryProperties2KHR = memory_properties2;
    if (c->fn.vkEnumerateDeviceExtensionProperties)
        g_extensions = c->fn.vkEnumerateDeviceExtensionProperties;
    pthread_mutex_unlock(&g_lock);
    if (!c->device || !c->physical_device || !c->fn.vkAllocateMemory || c->fn.vkAllocateMemory == allocate_memory)
        return;
    BudgetDevice d = {c->device, c->physical_device, c->fn.vkAllocateMemory, {}, c->fn.vkGetImageMemoryRequirements,
                      c->fn.vkGetBufferMemoryRequirements};
    c->fn.vkGetPhysicalDeviceMemoryProperties(c->physical_device, &d.memory);
    d.budgets = has_budget_extension(c->physical_device);
    d.pageable = pageable_memory(c);
    place_types(c, &d, uses_addresses(info));
    pthread_mutex_lock(&g_lock);
    BudgetDevice *slot = find_device(c->device);
    if (!slot)
        slot = find_device(VK_NULL_HANDLE);
    if (slot) {
        *slot = d;
        c->fn.vkAllocateMemory = allocate_memory;
    }
    pthread_mutex_unlock(&g_lock);
}

void mvk_budget_forget(VkDevice device)
{
    pthread_mutex_lock(&g_lock);
    BudgetDevice *d = device ? find_device(device) : nullptr;
    if (d)
        memset(d, 0, sizeof(*d));
    pthread_mutex_unlock(&g_lock);
}
