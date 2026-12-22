#include "../vulkan/mvk_host.h"

#include <string.h>
#include <sys/mman.h>

uint32_t mime_kvm_alloc_slot(MimeVm *vm);
bool mime_kvm_set_slot(MimeVm *vm, uint32_t slot, uint64_t ipa, uint64_t size,
                       void *host, bool readonly);

/* the window range gets its memory slots in steps of this size. */
#define VRAM_CHUNK (2ull << 30)
#define VRAM_BLOCKS_MAX 4096u

/*
 * video memory at guest addresses the guest kernel reserved. a block is
 * ordinary memory until the driver maps the video memory over it, and again
 * before that memory is freed, as a guest access must always find a page. it
 * goes once the guest released it and nothing is mapped there.
 */
typedef struct VramBlock {
  uint64_t pa, size;
  VkDeviceMemory memory;
  MvkConnection *conn;
  bool released;
} VramBlock;

/* sorted by address, under the window lock. */
static VramBlock g_blocks[VRAM_BLOCKS_MAX];
static uint32_t g_block_count;
static uint64_t g_registered;

static void *host_of(MimeVm *vm, uint64_t pa)
{
  return vm->window_host + (pa - MIME_WINDOW_BASE);
}

static bool map_anonymous(MimeVm *vm, uint64_t pa, uint64_t size, int access)
{
  return mmap(host_of(vm, pa), size, access,
              MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED,
              -1, 0) != MAP_FAILED;
}

static bool register_to(MimeVm *vm, uint64_t end)
{
  while (MIME_WINDOW_VRAM + g_registered < end) {
    uint64_t pa = MIME_WINDOW_VRAM + g_registered;
    if (!mime_kvm_set_slot(vm, mime_kvm_alloc_slot(vm), pa, VRAM_CHUNK,
                           host_of(vm, pa), false))
      return false;
    g_registered += VRAM_CHUNK;
  }
  return true;
}

static VramBlock *block_at(uint64_t pa)
{
  for (uint32_t i = 0; i < g_block_count; i++)
    if (g_blocks[i].pa == pa)
      return &g_blocks[i];
  return nullptr;
}

static void remove_block(MimeVm *vm, VramBlock *b)
{
  map_anonymous(vm, b->pa, b->size, PROT_NONE);
  uint32_t at = (uint32_t)(b - g_blocks);
  memmove(b, b + 1, (g_block_count - at - 1) * sizeof(*b));
  g_block_count--;
}

uint64_t mime_vk_reserve(MimeVm *vm, uint64_t size, uint64_t *pa)
{
  if (!size || size % MIME_WINDOW_ALIGN || size > MIME_WINDOW_VRAM_SIZE)
    return MIME_HC_STATUS_INVALID;

  uint64_t status = MIME_HC_STATUS_NO_MEMORY;
  pthread_mutex_lock(&vm->window_lock);
  if (g_block_count < VRAM_BLOCKS_MAX && mime_window_reserve(vm)) {
    uint64_t at = MIME_WINDOW_VRAM;
    uint32_t i = 0;
    for (; i < g_block_count && at + size > g_blocks[i].pa; i++)
      at = g_blocks[i].pa + g_blocks[i].size;
    if (at + size <= MIME_WINDOW_VRAM + MIME_WINDOW_VRAM_SIZE &&
        register_to(vm, at + size) &&
        map_anonymous(vm, at, size, PROT_READ | PROT_WRITE)) {
      memmove(&g_blocks[i + 1], &g_blocks[i],
              (g_block_count - i) * sizeof(*g_blocks));
      g_blocks[i] = (VramBlock){.pa = at, .size = size};
      g_block_count++;
      *pa = at;
      status = MIME_HC_STATUS_OK;
    }
  }
  pthread_mutex_unlock(&vm->window_lock);
  return status;
}

uint64_t mime_vk_release(MimeVm *vm, uint64_t pa)
{
  pthread_mutex_lock(&vm->window_lock);
  VramBlock *b = block_at(pa);
  bool found = b && !b->released;
  if (found) {
    b->released = true;
    if (!b->memory)
      remove_block(vm, b);
  }
  pthread_mutex_unlock(&vm->window_lock);
  return found ? MIME_HC_STATUS_OK : MIME_HC_STATUS_INVALID;
}

bool mvk_vram_place(MvkConnection *c, uint64_t pa, uint64_t size,
                     VkDeviceMemory memory)
{
  MimeVm *vm = c->vm;
  PFN_vkMapMemory2 map = c->fn.vkMapMemory2 ? c->fn.vkMapMemory2 :
                                              c->fn.vkMapMemory2KHR;
  bool placed = false;
  pthread_mutex_lock(&vm->window_lock);
  VramBlock *b = block_at(pa);
  if (b && !b->released && !b->memory && b->size == size) {
    VkMemoryMapPlacedInfoEXT place = {
      VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT, nullptr, host_of(vm, pa)
    };
    VkMemoryMapInfo info = {
      VK_STRUCTURE_TYPE_MEMORY_MAP_INFO, &place,
      VK_MEMORY_MAP_PLACED_BIT_EXT, memory, 0, VK_WHOLE_SIZE
    };
    void *host = nullptr;
    if (map(c->device, &info, &host) == VK_SUCCESS) {
      b->memory = memory;
      b->conn = c;
      c->vram_blocks++;
      placed = true;
    }
  }
  pthread_mutex_unlock(&vm->window_lock);
  if (placed)
    mime_window_prefault(vm, pa, size);
  return placed;
}

void mvk_vram_remove(MvkConnection *c, VkDeviceMemory memory)
{
  if (!c->vram_blocks)
    return;

  MimeVm *vm = c->vm;
  PFN_vkUnmapMemory2 unmap = c->fn.vkUnmapMemory2 ? c->fn.vkUnmapMemory2 :
                                                    c->fn.vkUnmapMemory2KHR;
  pthread_mutex_lock(&vm->window_lock);
  for (uint32_t i = 0; i < g_block_count; i++) {
    VramBlock *b = &g_blocks[i];
    if (b->memory != memory || b->conn != c)
      continue;
    VkMemoryUnmapInfo info = {
      VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO, nullptr,
      VK_MEMORY_UNMAP_RESERVE_BIT_EXT, memory
    };
    unmap(c->device, &info);
    b->memory = VK_NULL_HANDLE;
    b->conn = nullptr;
    c->vram_blocks--;
    if (b->released)
      remove_block(vm, b);
    else
      map_anonymous(vm, b->pa, b->size, PROT_READ | PROT_WRITE);
    break;
  }
  pthread_mutex_unlock(&vm->window_lock);
}

bool mvk_vram_write(MvkConnection *c, uint64_t pa, const void *data,
                    size_t size)
{
  MimeVm *vm = c->vm;
  bool written = false;
  pthread_mutex_lock(&vm->window_lock);
  for (uint32_t i = 0; i < g_block_count && !written; i++) {
    VramBlock *b = &g_blocks[i];
    if (b->conn != c || pa < b->pa || pa - b->pa > b->size ||
        size > b->size - (pa - b->pa))
      continue;
    memcpy(host_of(vm, pa), data, size);
    written = true;
  }
  pthread_mutex_unlock(&vm->window_lock);
  return written;
}
