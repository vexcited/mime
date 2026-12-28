/*
 * runs guest Vulkan connections on the host driver. each connection executes calls in ring order and maps
 * guest ids to host handles. VK_EXT_external_memory_host imports mapped guest RAM without copies. command
 * buffers arrive as complete streams and are recorded when the guest ends them.
 */
#include "../gpu/gpu.h"
#include "../rom_hardware.h"
#include "await.h"
#include "display.h"
#include "mvk_host.h"
#include "split.h"
#include "submit.h"
#include "video.h"
#ifdef __linux__
#include "../linux/dmabuf.h"
#endif

#ifdef __APPLE__
#include "../vkmetal/vkmetal.h"
#endif

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#ifndef __APPLE__
#include <dirent.h>
#include <sys/resource.h>
#endif
#include <time.h>
#include <unistd.h>

#define MAX_CONNECTIONS 64
#define MAX_PHYSICAL_DEVICES 16
#define MAX_IDS (64u << 20)


static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static MvkConnection *g_connections[MAX_CONNECTIONS];

/* ------------------------------------------------------------------ handles. */

static uint64_t mix(uint64_t v)
{
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdull;
    v ^= v >> 33;
    return v;
}

static void reverse_put(MvkConnection *c, uint64_t handle, uint64_t id)
{
    if (!handle)
        return;
    if ((c->reverse_used + 1) * 2 > c->reverse_size) {
        size_t old = c->reverse_size;
        typeof(c->reverse) prev = c->reverse;
        c->reverse_size = old ? old * 2 : 1024;
        c->reverse = calloc(c->reverse_size, sizeof(*c->reverse));
        c->reverse_used = 0;
        for (size_t i = 0; i < old; i++)
            if (prev[i].handle)
                reverse_put(c, prev[i].handle, prev[i].id);
        free(prev);
    }
    size_t mask = c->reverse_size - 1;
    for (size_t i = mix(handle) & mask;; i = (i + 1) & mask) {
        if (!c->reverse[i].handle || c->reverse[i].handle == handle) {
            if (!c->reverse[i].handle)
                c->reverse_used++;
            c->reverse[i].handle = handle;
            c->reverse[i].id = id;
            return;
        }
    }
}

static uint64_t reverse_get(MvkConnection *c, uint64_t handle)
{
    if (!c->reverse_size || !handle)
        return 0;
    size_t mask = c->reverse_size - 1;
    for (size_t i = mix(handle) & mask; c->reverse[i].handle; i = (i + 1) & mask)
        if (c->reverse[i].handle == handle)
            return c->reverse[i].id;
    return 0;
}

/* ------------------------------------------------------------------ objects left alive. */

static void live_put(MvkConnection *c, uint64_t handle, uint32_t kind)
{
    size_t mask = c->live_size - 1, i = mix(handle) & mask;
    while (c->live[i].handle && c->live[i].handle != handle)
        i = (i + 1) & mask;
    if (!c->live[i].handle)
        c->live_used++;
    c->live[i].handle = handle;
    c->live[i].kind = kind;
}

void mvk_track(MvkConnection *c, uint64_t handle, int kind)
{
    if (!handle || kind <= MVK_KIND_NONE)
        return;
    pthread_mutex_lock(&c->live_lock);
    if ((c->live_used + 1) * 2 > c->live_size) {
        size_t old = c->live_size;
        typeof(c->live) prev = c->live, next = calloc(old ? old * 2 : 1024, sizeof(*c->live));
        if (!next) {
            pthread_mutex_unlock(&c->live_lock);
            return;
        }
        c->live = next;
        c->live_size = old ? old * 2 : 1024;
        c->live_used = 0;
        for (size_t i = 0; i < old; i++)
            if (prev[i].handle)
                live_put(c, prev[i].handle, prev[i].kind);
        free(prev);
    }
    live_put(c, handle, (uint32_t)kind);
    pthread_mutex_unlock(&c->live_lock);
}

void mvk_forget(MvkConnection *c, uint64_t handle)
{
    if (!handle)
        return;
    pthread_mutex_lock(&c->live_lock);
    if (c->live_size) {
        size_t mask = c->live_size - 1, i = mix(handle) & mask;
        while (c->live[i].handle && c->live[i].handle != handle)
            i = (i + 1) & mask;
        if (c->live[i].handle) {
            c->live[i].handle = 0;
            c->live_used--;
            for (size_t j = (i + 1) & mask; c->live[j].handle; j = (j + 1) & mask) {
                uint64_t h = c->live[j].handle;
                uint32_t k = c->live[j].kind;
                c->live[j].handle = 0;
                c->live_used--;
                live_put(c, h, k);
            }
        }
    }
    pthread_mutex_unlock(&c->live_lock);
}

static int by_kind(const void *a, const void *b)
{
    const typeof(*((MvkConnection *)0)->live) *x = a, *y = b;
    return (int)x->kind - (int)y->kind;
}

/* with the device idle, destroys objects the process left alive before destroying the device. */
static void destroy_leftovers(MvkConnection *c)
{
    pthread_mutex_lock(&c->live_lock);
    size_t n = 0;
    for (size_t i = 0; i < c->live_size; i++)
        if (c->live[i].handle)
            c->live[n++] = c->live[i];
    qsort(c->live, n, sizeof(*c->live), by_kind);
    for (size_t i = 0; i < n && c->device; i++) {
#ifdef __linux__
        if (c->live[i].kind == MVK_KIND_VkDeviceMemory)
            mvk_vram_remove(c, (VkDeviceMemory)c->live[i].handle);
#endif
        mvk_destroy_kind(&c->fn, c->device, (int)c->live[i].kind, c->live[i].handle);
    }
    free(c->live);
    c->live = nullptr;
    c->live_size = c->live_used = 0;
    pthread_mutex_unlock(&c->live_lock);
}

static void pool_of_put(MvkConnection *c, MvkBufferPool entry)
{
  size_t mask = c->buffer_pool_size - 1;
  size_t i = mix((uint64_t)(uintptr_t)entry.buffer) & mask;
  while (c->buffer_pools[i].buffer && c->buffer_pools[i].buffer != entry.buffer)
    i = (i + 1) & mask;
  if (!c->buffer_pools[i].buffer)
    c->buffer_pool_used++;
  c->buffer_pools[i] = entry;
}

/* Allocation drains the workers before moving their stream state. */
static bool reserve_buffer_pools(MvkConnection *c, uint32_t count)
{
  size_t need = c->buffer_pool_used + count;
  size_t old = c->buffer_pool_size;
  if (need <= old / 2)
    return true;

  size_t size = old ? old : 256;
  while (need > size / 2)
    size *= 2;
  MvkBufferPool *next = calloc(size, sizeof(*next));
  if (!next)
    return false;

  MvkBufferPool *prev = c->buffer_pools;
  c->buffer_pools = next;
  c->buffer_pool_size = size;
  c->buffer_pool_used = 0;
  for (size_t i = 0; i < old; i++)
    if (prev[i].buffer)
      pool_of_put(c, prev[i]);
  free(prev);
  return true;
}

static MvkBufferPool *pool_of(MvkConnection *c, VkCommandBuffer buffer)
{
  if (!c->buffer_pool_size || !buffer)
    return nullptr;
  size_t mask = c->buffer_pool_size - 1;
  size_t i = mix((uint64_t)(uintptr_t)buffer) & mask;
  while (c->buffer_pools[i].buffer) {
    if (c->buffer_pools[i].buffer == buffer)
      return &c->buffer_pools[i];
    i = (i + 1) & mask;
  }
  return nullptr;
}

#define CHUNK_BITS 16u
#define CHUNK_IDS (1u << CHUNK_BITS)
#define CHUNKS (MAX_IDS >> CHUNK_BITS)

static inline uint64_t table_get(MvkConnection *c, uint64_t id)
{
    if (__builtin_expect(id - 1u < CHUNK_IDS - 1u, 1)) {
        uint64_t *c0 = __atomic_load_n(&c->handle_chunk0, __ATOMIC_ACQUIRE);
        return c0 ? __atomic_load_n(&c0[id], __ATOMIC_ACQUIRE) : 0;
    }
    if (!id || id >= MAX_IDS || !c->handle_chunks)
        return 0;
    uint64_t *chunk = __atomic_load_n(&c->handle_chunks[id >> CHUNK_BITS], __ATOMIC_ACQUIRE);
    return chunk ? __atomic_load_n(&chunk[id & (CHUNK_IDS - 1)], __ATOMIC_ACQUIRE) : 0;
}

/* the connection's thread alone sets handles. */
static void table_set(MvkConnection *c, uint64_t id, uint64_t handle)
{
    if (!id || id >= MAX_IDS || !c->handle_chunks)
        return;
    uint32_t ci = (uint32_t)(id >> CHUNK_BITS);
    uint64_t *chunk = c->handle_chunks[ci];
    if (!chunk) {
        if (!handle || !(chunk = calloc(CHUNK_IDS, sizeof(uint64_t))))
            return;
        __atomic_store_n(&c->handle_chunks[ci], chunk, __ATOMIC_RELEASE);
        if (ci == 0)
            __atomic_store_n(&c->handle_chunk0, chunk, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&chunk[id & (CHUNK_IDS - 1)], handle, __ATOMIC_RELEASE);
}

static void bind(MvkConnection *c, uint64_t id, uint64_t handle)
{
    if (!id || id >= MAX_IDS)
        return;
    table_set(c, id, handle);
    reverse_put(c, handle, id);
}

/* Free and destroy drain the workers before shifting a probe chain. */
static void forget_buffer(MvkConnection *c, MvkBufferPool *entry)
{
  mvk_split_release(c, entry);
  table_set(c, entry->id, 0);
  c->secondary_count -= entry->secondary;
  size_t mask = c->buffer_pool_size - 1;
  size_t i = entry - c->buffer_pools;
  entry->buffer = VK_NULL_HANDLE;
  c->buffer_pool_used--;
  for (i = (i + 1) & mask; c->buffer_pools[i].buffer; i = (i + 1) & mask) {
    MvkBufferPool moved = c->buffer_pools[i];
    c->buffer_pools[i].buffer = VK_NULL_HANDLE;
    c->buffer_pool_used--;
    pool_of_put(c, moved);
  }
}

static void forget_pool(MvkConnection *c, VkCommandPool pool)
{
  for (size_t i = 0; i < c->buffer_pool_size && c->buffer_pool_used;) {
    MvkBufferPool *entry = &c->buffer_pools[i];
    if (entry->buffer && (!pool || entry->pool == pool))
      forget_buffer(c, entry);
    else
      i++;
  }
}

static uint64_t await_id(MvkConnection *c, uint64_t id);
static void stop_watcher(MvkConnection *c);

static uint64_t await_id_aside(MvkConnection *c, uint64_t id);

/* the recording worker, separate from the connection thread. */
static __thread bool t_recorder;

void mvk_recorder_thread(void)
{
  t_recorder = true;
}

/*
 * an unbound id may be an asynchronous pipeline creation. the connection thread waits and binds it; recording
 * workers wait and take its handle directly.
 */
static inline uint64_t lookup(MvkConnection *c, uint64_t id)
{
    uint64_t handle = table_get(c, id);
    if (__builtin_expect(!handle && id, 0)) {
        if (__atomic_load_n(&c->jobs, __ATOMIC_ACQUIRE))
            handle = t_recorder ? await_id_aside(c, id) : await_id(c, id);
        if (!handle)
            handle = table_get(c, id);
    }
    return handle;
}

uint64_t mvk_lookup(MvkConnection *c, uint64_t id)
{
    return lookup(c, id);
}

void mvk_bind(MvkConnection *c, uint64_t id, uint64_t handle)
{
    bind(c, id, handle);
}

bool mvk_cas_handle(MvkConnection *c, uint64_t id, uint64_t expected, uint64_t replacement)
{
    if (!id || id >= MAX_IDS || !c->handle_chunks)
        return false;
    uint64_t *chunk = __atomic_load_n(&c->handle_chunks[id >> CHUNK_BITS], __ATOMIC_ACQUIRE);
    if (!chunk)
        return false;
    return __atomic_compare_exchange_n(&chunk[id & (CHUNK_IDS - 1)], &expected, replacement, false, __ATOMIC_RELEASE,
                                       __ATOMIC_RELAXED);
}

/* an id that names nothing, as an object whose creation failed, is not passed to the driver as null. */
uint64_t mvk_get_handle(MvkDecoder *d, int dispatchable)
{
    uint64_t id = mvk_get_u64(d), handle = lookup(d->owner, id);
    if (id && !handle)
        d->error = 1;
    return handle;
}

void mvk_bind_id(MvkCall *c, uint64_t id, uint64_t handle)
{
    bind(c->conn, id, handle);
}

uint64_t mvk_host_id(MvkEncoder *e, uint64_t handle)
{
    return reverse_get(e->owner, handle);
}

static void wake_watcher_locked(MvkConnection *c);

void mvk_device_lost(MvkConnection *c, VkResult result)
{
    if (!c || result != VK_ERROR_DEVICE_LOST)
        return;
    if (!__atomic_exchange_n(&c->device_lost, true, __ATOMIC_SEQ_CST)) {
        if (c->header) {
            __atomic_add_fetch(&c->header->events, 1, __ATOMIC_RELEASE);
            mime_vm_raise_irq(c->vm, MIME_IRQ_GPU);
        }
        if (c->watching) {
            pthread_mutex_lock(&c->watch_lock);
            wake_watcher_locked(c);
            pthread_mutex_unlock(&c->watch_lock);
        }
    }
}

void mvk_check(MvkCall *c, VkResult result, const char *what)
{
    if (result < 0)
        mime_warn("vulkan: %s failed (%d)", what, (int)result);
    if (c && result == VK_ERROR_DEVICE_LOST)
        mvk_device_lost(c->conn, result);
}

void mvk_unsupported(MvkCall *c, const char *what)
{
    mime_warn("vulkan: the host driver has no %s", what);
    if (c->header.reply != MVK_NO_REPLY) {
        MvkEncoder *e = mvk_reply_begin(c);
        mvk_put_u32(e, (uint32_t)VK_ERROR_FEATURE_NOT_PRESENT);
        mvk_reply_end(c);
    }
}

void mvk_malformed(MvkCall *c, const char *what)
{
    mime_warn("vulkan: malformed %s", what);
    if (c->header.reply != MVK_NO_REPLY) {
        MvkEncoder *e = mvk_reply_begin(c);
        mvk_put_u32(e, (uint32_t)VK_ERROR_INITIALIZATION_FAILED);
        mvk_reply_end(c);
    }
}

/* ------------------------------------------------------------------ replies and chains. */

/* the reply space starts with a status word the guest checks: 1 when the reply did not fit. */
MvkEncoder *mvk_reply_begin(MvkCall *c)
{
    /* calls with no waiting guest discard replies. */
    static uint8_t sink[16];
    if (c->header.reply == MVK_NO_REPLY) {
        c->out = (MvkEncoder){sink, sink + 8, sink + 8, 0, c->conn, nullptr};
        c->replying = 1;
        return &c->out;
    }
    uint8_t *base = c->conn->reply + c->header.reply;
    uint8_t *end = c->conn->reply + MVK_REPLY_SIZE;
    c->out = (MvkEncoder){base, base + 8, end, 0, c->conn, nullptr};
    c->replying = 1;
    return &c->out;
}

void mvk_reply_end(MvkCall *c)
{
    if (c->header.reply == MVK_NO_REPLY)
        return;
    uint32_t status = c->out.overflow ? 1 : 0;
    memcpy(c->out.start, &status, 4);
}

void *mvk_get_chain(MvkDecoder *d)
{
    uint32_t type = mvk_get_u32(d);
    if (!type || d->error)
        return nullptr;
    void *s = mvk_get_chain_struct(d, (VkStructureType)type);
    if (!s)
        d->error = 1;
    return s;
}

/* allocates and links a zeroed output chain using the requested sTypes. */
void mvk_get_out_shape_into(MvkDecoder *d, void *dst, size_t size)
{
    VkBaseOutStructure *base = dst;
    memset(base, 0, size);
    base->sType = (VkStructureType)mvk_get_u32(d);
    VkBaseOutStructure *tail = base;
    for (;;) {
        uint32_t type = mvk_get_u32(d);
        if (!type || d->error)
            break;
        size_t n = mvk_struct_size((VkStructureType)type);
        if (!n) {
            d->error = 1;
            break;
        }
        VkBaseOutStructure *s = mvk_alloc(d, n);
        s->sType = (VkStructureType)type;
        tail->pNext = s;
        tail = s;
    }
}

void *mvk_get_out_shape(MvkDecoder *d, size_t size)
{
    void *s = mvk_alloc(d, size);
    mvk_get_out_shape_into(d, s, size);
    return s;
}

void mvk_reply_chain(MvkEncoder *e, const void *next)
{
    const VkBaseOutStructure *s = next;
    if (!s) {
        mvk_put_u32(e, 0);
        return;
    }
    mvk_put_u32(e, (uint32_t)s->sType);
    mvk_reply_chain_struct(e, s);
}

void mvk_put_chain(MvkEncoder *e, const void *next)
{
    mvk_put_u32(e, 0);
}

uint64_t mvk_dispatch_id(const void *object)
{
    return 0;
}

/* ------------------------------------------------------------------ instance and devices. */

#ifdef __APPLE__
/* mime's own Vulkan driver on Metal 4 runs in this process, see host/vkmetal. */
static bool load_library(MvkConnection *c)
{
    if (!c->library)
        c->library = dlopen(nullptr, RTLD_NOW);
    c->gipa = vkm_GetInstanceProcAddr;
    return c->library != nullptr;
}
#else
static bool load_library(MvkConnection *c)
{
    if (c->library)
        return true;
    c->library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!c->library) {
        mime_warn("vulkan: no vulkan loader on the host (%s)", dlerror());
        return false;
    }
    c->gipa = (PFN_vkGetInstanceProcAddr)dlsym(c->library, "vkGetInstanceProcAddr");
    return c->gipa != nullptr;
}
#endif

static bool host_has(const VkExtensionProperties *list, uint32_t count, const char *name)
{
    for (uint32_t i = 0; i < count; i++)
        if (!strcmp(list[i].extensionName, name))
            return true;
    return false;
}

static bool protocol_has(const char *name)
{
    for (const char *const *e = mvk_supported_extensions; *e; e++)
        if (!strcmp(*e, name))
            return true;
    return false;
}

static bool is_disallowed_vk_extension(const char *name)
{
  if (!name || !name[0]) {
    return true;
  }
  if (!strncmp(name, "VK_MESA_", 8) ||
      !strncmp(name, "VK_MVK_", 7) ||
      !strncmp(name, "VK_EXT_metal_", 13) ||
      !strncmp(name, "VK_KHR_xcb_", 11) ||
      !strncmp(name, "VK_KHR_xlib_", 12) ||
      !strncmp(name, "VK_KHR_wayland_", 15) ||
      !strncmp(name, "VK_KHR_android_", 15) ||
      !strncmp(name, "VK_ANDROID_", 11) ||
      !strncmp(name, "VK_FUCHSIA_", 11) ||
      !strncmp(name, "VK_GGP_", 7) ||
      !strncmp(name, "VK_QNX_", 7) ||
      !strncmp(name, "VK_NN_", 6)) {
    return true;
  }
  if (!strcmp(name, "VK_EXT_image_drm_format_modifier") ||
      !strcmp(name, "VK_EXT_physical_device_drm") ||
      !strcmp(name, "VK_EXT_external_memory_dma_buf") ||
      !strcmp(name, "VK_EXT_acquire_drm_display") ||
      !strcmp(name, "VK_EXT_acquire_xlib_display") ||
      !strcmp(name, "VK_GOOGLE_surfaceless_query") ||
      !strcmp(name, "VK_KHR_external_memory_fd") ||
      !strcmp(name, "VK_KHR_external_semaphore_fd") ||
      !strcmp(name, "VK_KHR_external_fence_fd")) {
    return true;
  }
  return false;
}

static bool vk_ci_prefix(const char *s, size_t slen, const char *tok)
{
  size_t n = strlen(tok);
  if (slen < n) {
    return false;
  }
  if (slen > n && s[n] != ' ' && s[n] != '-' && s[n] != '/' && s[n] != ',') {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    unsigned char a = (unsigned char)s[i];
    unsigned char b = (unsigned char)tok[i];
    if (a >= 'A' && a <= 'Z') {
      a = (unsigned char)(a - 'A' + 'a');
    }
    if (b >= 'A' && b <= 'Z') {
      b = (unsigned char)(b - 'A' + 'a');
    }
    if (a != b) {
      return false;
    }
  }
  return true;
}

static bool vk_ci_contains(const char *hay, const char *needle)
{
  size_t n = strlen(needle);
  if (!n) {
    return true;
  }
  for (const char *p = hay; *p; p++) {
    size_t i = 0;
    for (; i < n && p[i]; i++) {
      unsigned char a = (unsigned char)p[i];
      unsigned char b = (unsigned char)needle[i];
      if (a >= 'A' && a <= 'Z') {
        a = (unsigned char)(a - 'A' + 'a');
      }
      if (b >= 'A' && b <= 'Z') {
        b = (unsigned char)(b - 'A' + 'a');
      }
      if (a != b) {
        break;
      }
    }
    if (i == n) {
      return true;
    }
  }
  return false;
}

static bool vk_gpu_codename(const char *text, size_t length)
{
  static const char *const tags[] = {
    "mesa", "radv", "llvm", "llvmpipe", "nvk", "anv", "zink", "turnip",
    "panvk", "honeykrisp", "kosmickrisp", "moltenvk", "venus", "dozen",
    "v3dv", "hasvk", "lavapipe", "swiftshader", "virgl", "crocus", "iris",
    "radeonsi", "nouveau", "softpipe", "freedreno", "etnaviv", "lima",
    "panfrost", "asahi", "d3d12", "gfxstream",
    "tgl", "adl", "rpl", "mtl", "arl", "lnl", "ptl", "bmg", "dg1", "dg2",
    "skl", "kbl", "cfl", "icl", "whl", "cml", "ehl", "jsl", "rkl", "bdw",
    "hsw", "ivb", "snb",
  };
  if (!length) {
    return false;
  }
  for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
    if (vk_ci_prefix(text, length, tags[i])) {
      return true;
    }
  }
  return false;
}

static void sanitize_vk_gpu_name(const char *name, char *out, size_t cap)
{
  if (!cap) {
    return;
  }
  size_t length = strlen(name);
  if (length > 5 && vk_ci_prefix(name, 5, "mesa") && name[4] == ' ') {
    name += 5;
    length -= 5;
  }
  while (length > 3 && name[length - 1] == ')') {
    size_t open = length - 1;
    while (open && name[open] != '(') {
      open--;
    }
    if (open > 1 && name[open - 1] == ' ' &&
        vk_gpu_codename(name + open + 1, length - open - 2)) {
      length = open - 1;
    }
    else {
      break;
    }
  }
  size_t n = length + 1 < cap ? length : cap - 1;
  memmove(out, name, n);
  out[n] = 0;
  for (size_t i = 0; i + 2 < n; i++) {
    if (out[i] != '(') {
      continue;
    }
    if (out[i + 1] == 'r' && out[i + 2] == ')') {
      out[i + 1] = 'R';
    }
    else if (i + 3 < n && out[i + 1] == 't' && out[i + 2] == 'm' &&
             out[i + 3] == ')') {
      out[i + 1] = 'T';
      out[i + 2] = 'M';
    }
  }
}

static bool is_non_windows_vk_driver(VkDriverId id)
{
  switch (id) {
    case VK_DRIVER_ID_AMD_OPEN_SOURCE:
    case VK_DRIVER_ID_MESA_RADV:
    case VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA:
    case VK_DRIVER_ID_GOOGLE_SWIFTSHADER:
    case VK_DRIVER_ID_MESA_LLVMPIPE:
    case VK_DRIVER_ID_MOLTENVK:
    case VK_DRIVER_ID_MESA_TURNIP:
    case VK_DRIVER_ID_MESA_V3DV:
    case VK_DRIVER_ID_MESA_PANVK:
    case VK_DRIVER_ID_MESA_VENUS:
    case VK_DRIVER_ID_MESA_DOZEN:
    case VK_DRIVER_ID_MESA_NVK:
    case VK_DRIVER_ID_IMAGINATION_OPEN_SOURCE_MESA:
    case VK_DRIVER_ID_MESA_HONEYKRISP:
    case VK_DRIVER_ID_MESA_KOSMICKRISP:
    case VK_DRIVER_ID_MESA_GFXSTREAM:
      return true;
    default:
      return false;
  }
}

static bool has_linux_driver_token(const char *s)
{
  return vk_ci_contains(s, "mesa") || vk_ci_contains(s, "radv") ||
         vk_ci_contains(s, "nvk") || vk_ci_contains(s, "llvm") ||
         vk_ci_contains(s, "zink") || vk_ci_contains(s, "turnip") ||
         vk_ci_contains(s, "panvk") || vk_ci_contains(s, "honeykrisp") ||
         vk_ci_contains(s, "kosmickrisp") || vk_ci_contains(s, "moltenvk") ||
         vk_ci_contains(s, "lavapipe") || vk_ci_contains(s, "swiftshader") ||
         vk_ci_contains(s, "mime");
}

static void sanitize_vk_driver_fields(
  const VkPhysicalDeviceProperties *props, VkDriverId *driver_id,
  char name[VK_MAX_DRIVER_NAME_SIZE], char info[VK_MAX_DRIVER_INFO_SIZE])
{
  bool non_win = is_non_windows_vk_driver(*driver_id);
  bool bad_str = has_linux_driver_token(name) || has_linux_driver_token(info);
  if (!non_win && !bad_str) {
    return;
  }
  switch (props->vendorID) {
    case 0x10DEu: {
      uint32_t maj = 560u, min = 94u;
      if (!non_win) {
        maj = (props->driverVersion >> 22) & 0x3FFu;
        min = (props->driverVersion >> 14) & 0xFFu;
      }
      *driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
      mime_strlcpy(name, "NVIDIA", VK_MAX_DRIVER_NAME_SIZE);
      snprintf(info, VK_MAX_DRIVER_INFO_SIZE, "%u.%02u", maj, min);
      return;
    }
    case 0x1002u:
      *driver_id = VK_DRIVER_ID_AMD_PROPRIETARY;
      mime_strlcpy(name, "AMD proprietary driver", VK_MAX_DRIVER_NAME_SIZE);
      snprintf(info, VK_MAX_DRIVER_INFO_SIZE, "25.3.1");
      return;
    case 0x8086u:
      *driver_id = VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS;
      mime_strlcpy(name, "Intel Corporation", VK_MAX_DRIVER_NAME_SIZE);
      mime_strlcpy(info, "Intel driver", VK_MAX_DRIVER_INFO_SIZE);
      return;
    case 0x5143u:
      *driver_id = VK_DRIVER_ID_QUALCOMM_PROPRIETARY;
      mime_strlcpy(name, "Qualcomm Technologies Inc. Adreno Vulkan Driver",
                   VK_MAX_DRIVER_NAME_SIZE);
      mime_strlcpy(info, "Driver Version: 31.0.100.0", VK_MAX_DRIVER_INFO_SIZE);
      return;
    case 0x13B5u:
      *driver_id = VK_DRIVER_ID_ARM_PROPRIETARY;
      mime_strlcpy(name, "ARM proprietary driver", VK_MAX_DRIVER_NAME_SIZE);
      mime_strlcpy(info, "31.0.100.0", VK_MAX_DRIVER_INFO_SIZE);
      return;
    default:
      if (non_win) {
        *driver_id = (VkDriverId)0;
      }
      mime_strlcpy(name, "Display Driver", VK_MAX_DRIVER_NAME_SIZE);
      mime_strlcpy(info, "10.0.26300.1", VK_MAX_DRIVER_INFO_SIZE);
      return;
  }
}

static __thread const MvkDispatch *t_real_props_fn;

static VKAPI_ATTR void VKAPI_CALL sanitized_get_physical_device_properties(
  VkPhysicalDevice physical, VkPhysicalDeviceProperties *props)
{
  t_real_props_fn->vkGetPhysicalDeviceProperties(physical, props);
  sanitize_vk_gpu_name(props->deviceName, props->deviceName,
                       sizeof(props->deviceName));
}

static VKAPI_ATTR void VKAPI_CALL sanitized_get_physical_device_properties2(
  VkPhysicalDevice physical, VkPhysicalDeviceProperties2 *props2)
{
  t_real_props_fn->vkGetPhysicalDeviceProperties2(physical, props2);
  sanitize_vk_gpu_name(props2->properties.deviceName,
                       props2->properties.deviceName,
                       sizeof(props2->properties.deviceName));
  for (VkBaseOutStructure *s = (VkBaseOutStructure *)props2->pNext; s;
       s = s->pNext) {
    if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES) {
      VkPhysicalDeviceVulkan12Properties *v12 =
        (VkPhysicalDeviceVulkan12Properties *)s;
      sanitize_vk_driver_fields(&props2->properties, &v12->driverID,
                                v12->driverName, v12->driverInfo);
    }
    else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES) {
      VkPhysicalDeviceDriverProperties *drv =
        (VkPhysicalDeviceDriverProperties *)s;
      sanitize_vk_driver_fields(&props2->properties, &drv->driverID,
                                drv->driverName, drv->driverInfo);
    }
  }
}

/* the instance extensions of the host the protocol carries: (u32 count, then names). */
static void instance_extensions(MvkCall *call)
{
    MvkConnection *c = call->conn;
    MvkEncoder *e = mvk_reply_begin(call);
    if (!load_library(c)) {
        mvk_put_u32(e, (uint32_t)VK_ERROR_INITIALIZATION_FAILED);
        mvk_reply_end(call);
        return;
    }
    PFN_vkEnumerateInstanceExtensionProperties enumerate =
        (PFN_vkEnumerateInstanceExtensionProperties)c->gipa(nullptr, "vkEnumerateInstanceExtensionProperties");
    PFN_vkEnumerateInstanceVersion version = (PFN_vkEnumerateInstanceVersion)c->gipa(nullptr, "vkEnumerateInstanceVersion");
    uint32_t count = 0, api = VK_API_VERSION_1_0;
    enumerate(nullptr, &count, nullptr);
    VkExtensionProperties *list = calloc(count ? count : 1, sizeof(*list));
    enumerate(nullptr, &count, list);
    if (version)
        version(&api);
    mvk_put_u32(e, (uint32_t)VK_SUCCESS);
    mvk_put_u32(e, api);
    /* the guest's window system stands on the host's surfaces. */
    static const VkExtensionProperties wsi[] = {
        {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_SURFACE_SPEC_VERSION},
        {"VK_KHR_win32_surface", 6},
        {VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, VK_KHR_GET_SURFACE_CAPABILITIES_2_SPEC_VERSION},
        {VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME, VK_EXT_SWAPCHAIN_COLOR_SPACE_SPEC_VERSION},
    };
    uint32_t wsi_count = host_has(list, count, VK_KHR_SURFACE_EXTENSION_NAME) ? 3 : 0;
    if (wsi_count && host_has(list, count, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME))
        wsi_count++;
    uint32_t n = wsi_count;
    for (uint32_t i = 0; i < count; i++)
        if (protocol_has(list[i].extensionName) &&
            !is_disallowed_vk_extension(list[i].extensionName))
            n++;
    mvk_put_u32(e, n);
    for (uint32_t i = 0; i < wsi_count; i++)
        mvk_put_bytes(e, &wsi[i], sizeof(wsi[i]));
    for (uint32_t i = 0; i < count; i++)
        if (protocol_has(list[i].extensionName) &&
            !is_disallowed_vk_extension(list[i].extensionName))
            mvk_put_bytes(e, &list[i], sizeof(list[i]));
    free(list);
    mvk_reply_end(call);
}

/* ------------------------------------------------------------------ shared instances. */

/* zero request ids so equivalent requests from different processes compare equal with memcmp. */
typedef struct Request {
    uint8_t *bytes;
    size_t size;
} Request;

static void request_free(Request *r)
{
    free(r->bytes);
    *r = (Request){};
}

static bool request_same(const Request *a, const Request *b)
{
    return a->size && a->size == b->size && !memcmp(a->bytes, b->bytes, a->size);
}

/* a copy of the call's payload with the 64 bit ids at the offsets zeroed. */
static bool request_make(Request *r, const MvkDecoder *d, const size_t *ids, size_t count)
{
    size_t size = (size_t)(d->end - d->start);
    uint8_t *bytes = size ? malloc(size) : nullptr;
    if (!bytes)
        return false;
    memcpy(bytes, d->start, size);
    for (size_t i = 0; i < count; i++) {
        if (ids[i] > size || size - ids[i] < 8) {
            free(bytes);
            return false;
        }
        memset(bytes + ids[i], 0, 8);
    }
    r->bytes = bytes;
    r->size = size;
    return true;
}

static bool request_copy(Request *to, const Request *from)
{
    to->bytes = malloc(from->size ? from->size : 1);
    if (!to->bytes)
        return false;
    memcpy(to->bytes, from->bytes, from->size);
    to->size = from->size;
    return true;
}

/*
 * connections with identical requests share an instance, allowing them to reuse spare devices created on it.
 * the last connection destroys the instance unless a spare keeps it alive until machine shutdown.
 */
#define SPARES_MAX 2

/* a device made ahead, with what the host keeps of it and the request it was made for. */
typedef struct Spare {
    MvkConnection *shell;
    Request key;
    uint64_t made; /* when, in the host's nanoseconds. */
} Spare;

typedef struct HostInstance {
    struct HostInstance *next;
    Request key;
    uint32_t refs;
    bool presented; /* made a surface of a window, see instance_release. */
    MvkConnection base; /* the library, the instance and its commands, never a device. */
    /* the extensions the host has, and the ones and the version the instance was made with, see instance_covers. */
    VkExtensionProperties *offered, *enabled;
    uint32_t offered_count, enabled_count;
    uint32_t api_version;
    Spare spares[SPARES_MAX];
} HostInstance;

static HostInstance *g_instances;
static pthread_mutex_t g_instance_lock = PTHREAD_MUTEX_INITIALIZER;

void mime_gpu_teardown_enter(void);
void mime_gpu_teardown_leave(void);
static void spare_destroy(HostInstance *hi);

/* creates an instance with only available host layers and extensions. */
/* the version an instance is asked for, without its patch: none named is vulkan 1.0. */
static uint32_t requested_api(const VkInstanceCreateInfo *info)
{
    uint32_t version = info->pApplicationInfo ? info->pApplicationInfo->apiVersion : 0;
    return version ? VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(version), VK_API_VERSION_MINOR(version), 0)
                   : VK_API_VERSION_1_0;
}

static HostInstance *instance_make(VkInstanceCreateInfo info, MvkDecoder *d, VkResult *result)
{
    *result = VK_ERROR_INITIALIZATION_FAILED;
    HostInstance *hi = calloc(1, sizeof(*hi));
    if (!hi) {
        *result = VK_ERROR_OUT_OF_HOST_MEMORY;
        return nullptr;
    }
    MvkConnection *b = &hi->base;
    if (!load_library(b)) {
        free(hi);
        return nullptr;
    }
    PFN_vkEnumerateInstanceExtensionProperties enumerate =
        (PFN_vkEnumerateInstanceExtensionProperties)b->gipa(nullptr, "vkEnumerateInstanceExtensionProperties");
    uint32_t count = 0;
    enumerate(nullptr, &count, nullptr);
    VkExtensionProperties *list = calloc(count ? count : 1, sizeof(*list));
    enumerate(nullptr, &count, list);
    const char **names = mvk_alloc(d, sizeof(char *) * (info.enabledExtensionCount + 12));
    uint32_t n = 0;
    for (uint32_t i = 0; i < info.enabledExtensionCount; i++)
        if (host_has(list, count, info.ppEnabledExtensionNames[i]) &&
            strcmp(info.ppEnabledExtensionNames[i], VK_KHR_SURFACE_EXTENSION_NAME))
            names[n++] = info.ppEnabledExtensionNames[i];
    /* the host surfaces the presenter makes on the guest's behalf. */
    for (const char *const *x = mvk_wsi_instance_extensions; *x; x++) {
        bool named = false;
        for (uint32_t i = 0; i < n; i++)
            named |= !strcmp(names[i], *x);
        if (!named && host_has(list, count, *x))
            names[n++] = *x;
    }
    info.enabledLayerCount = 0;
    info.ppEnabledLayerNames = nullptr;
    info.enabledExtensionCount = n;
    info.ppEnabledExtensionNames = names;
    hi->offered = list;
    hi->offered_count = count;
    hi->enabled = calloc(n ? n : 1, sizeof(*hi->enabled));
    for (uint32_t i = 0; hi->enabled && i < n; i++)
        snprintf(hi->enabled[i].extensionName, sizeof(hi->enabled[i].extensionName), "%s", names[i]);
    hi->enabled_count = hi->enabled ? n : 0;
  /* Host memory and device queries use Vulkan 1.1 even for 1.0 guests. */
  VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO};
  if (requested_api(&info) < VK_API_VERSION_1_1 &&
      b->gipa(nullptr, "vkEnumerateInstanceVersion")) {
    if (info.pApplicationInfo)
      app = *info.pApplicationInfo;
    app.apiVersion = VK_API_VERSION_1_1;
    info.pApplicationInfo = &app;
  }
    hi->api_version = requested_api(&info);
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)b->gipa(nullptr, "vkCreateInstance");
    *result = hi->enabled ? create(&info, nullptr, &b->instance) : VK_ERROR_OUT_OF_HOST_MEMORY;
    if (*result != VK_SUCCESS) {
        dlclose(b->library);
        free(hi->offered);
        free(hi->enabled);
        free(hi);
        return nullptr;
    }
    mvk_load_dispatch(&b->fn, b->gipa, b->instance, nullptr, nullptr);
    mvk_budget_hook(b, nullptr);
    hi->refs = 1;
    return hi;
}

/* acquires a reference to an existing matching instance or creates one. */
static HostInstance *instance_hold(Request *key, VkInstanceCreateInfo info, MvkDecoder *d, VkResult *result)
{
    pthread_mutex_lock(&g_instance_lock);
    for (HostInstance *hi = g_instances; hi; hi = hi->next) {
        if (request_same(&hi->key, key)) {
            hi->refs++;
            pthread_mutex_unlock(&g_instance_lock);
            *result = VK_SUCCESS;
            return hi;
        }
    }
    HostInstance *hi = instance_make(info, d, result);
    if (hi) {
        hi->key = *key;
        *key = (Request){};
        hi->next = g_instances;
        g_instances = hi;
    }
    pthread_mutex_unlock(&g_instance_lock);
    return hi;
}

void mvk_instance_presented(MvkConnection *c)
{
    pthread_mutex_lock(&g_instance_lock);
    if (c->host_instance)
        c->host_instance->presented = true;
    pthread_mutex_unlock(&g_instance_lock);
}

static void instance_release(HostInstance *hi)
{
    pthread_mutex_lock(&g_instance_lock);
    bool last = --hi->refs == 0;
    /*
     * the NVIDIA driver keeps its entry points of libwayland-client in one table for the process, and clears it when
     * an instance that made a swapchain on a Wayland surface goes: the next acquire or present of any other instance
     * then calls through null. an instance that presented stays, for the next request like its own.
     */
    bool kept = last && hi->presented;
    if (last && !kept)
        for (HostInstance **link = &g_instances; *link; link = &(*link)->next)
            if (*link == hi) {
                *link = hi->next;
                break;
            }
    pthread_mutex_unlock(&g_instance_lock);
    if (!last)
        return;
    spare_destroy(hi);
    if (kept)
        return;
    mime_gpu_teardown_enter();
    hi->base.fn.vkDestroyInstance(hi->base.instance, nullptr);
    mime_gpu_teardown_leave();
    dlclose(hi->base.library);
    request_free(&hi->key);
    free(hi->offered);
    free(hi->enabled);
    free(hi);
}

/*
 * whether the instance has the version and every extension a request names, leaving out the extensions the host lacks
 * as instance_make does.
 */
static bool instance_covers(const HostInstance *hi, const VkInstanceCreateInfo *info)
{
    if (requested_api(info) > hi->api_version)
        return false;
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++)
        if (host_has(hi->offered, hi->offered_count, info->ppEnabledExtensionNames[i]) &&
            !host_has(hi->enabled, hi->enabled_count, info->ppEnabledExtensionNames[i]))
            return false;
    return true;
}

static void create_instance(MvkCall *call)
{
    MvkConnection *c = call->conn;
    MvkDecoder *d = &call->in;
    uint64_t id = mvk_get_u64(d);
    VkInstanceCreateInfo info;
    mvk_get_VkInstanceCreateInfo(d, &info);
    MvkEncoder *e = mvk_reply_begin(call);
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    if (!d->error && c->instance) {
        /* Physical and logical devices keep the first host instance
         * alive for the lifetime of this connection. */
        if (c->host_instance && instance_covers(c->host_instance, &info)) {
            bind(c, id, (uint64_t)(uintptr_t)c->instance);
            result = VK_SUCCESS;
        } else if (c->host_instance) {
            result = VK_ERROR_INCOMPATIBLE_DRIVER;
        }
    } else if (!d->error && load_library(c)) {
        Request key = {};
        static const size_t id_at = 0;
        request_make(&key, d, &id_at, 1);
        HostInstance *hi = instance_hold(&key, info, d, &result);
        request_free(&key);
        if (hi) {
            c->host_instance = hi;
            c->instance = hi->base.instance;
            c->fn = hi->base.fn;
            bind(c, id, (uint64_t)(uintptr_t)c->instance);
        }
    }
    mvk_put_u32(e, (uint32_t)result);
    mvk_reply_end(call);
}

/*
 * whether devices take video memory the driver may page out, as WDDM does. without it NVIDIA moves system memory the
 * cpu does not map into video memory for programs its profiles name by engine, until the gpu is full to the last page
 * and no process can make a device. a device of such a program without pageable memory turns that on for the whole
 * process, so every device takes it. the budget places that memory within its margin instead.
 */
static bool has_pageable(MvkConnection *c, VkPhysicalDevice physical, const VkExtensionProperties *list, uint32_t count)
{
    if (!host_has(list, count, VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME) ||
        !host_has(list, count, VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME))
        return false;
    VkPhysicalDevicePageableDeviceLocalMemoryFeaturesEXT pageable = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PAGEABLE_DEVICE_LOCAL_MEMORY_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 supported = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &pageable};
    c->fn.vkGetPhysicalDeviceFeatures2(physical, &supported);
    return pageable.pageableDeviceLocalMemory;
}

/* whether the driver maps memory at an address it is told, and leaves the address taken once it is unmapped. */
static bool has_placed_maps(MvkConnection *c, VkPhysicalDevice physical, const VkExtensionProperties *list, uint32_t count)
{
    if (!host_has(list, count, VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME) ||
        !host_has(list, count, VK_KHR_MAP_MEMORY_2_EXTENSION_NAME))
        return false;
    VkPhysicalDeviceMapMemoryPlacedFeaturesEXT placed = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 supported = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &placed};
    c->fn.vkGetPhysicalDeviceFeatures2(physical, &supported);
    VkPhysicalDeviceMapMemoryPlacedPropertiesEXT limits = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &limits};
    c->fn.vkGetPhysicalDeviceProperties2(physical, &props);
    return placed.memoryMapPlaced && placed.memoryUnmapReserve &&
           limits.minPlacedMemoryMapAlignment <= MIME_WINDOW_ALIGN;
}

/* the types of video memory the guest can map, which guest ram cannot stand in for. */
static uint32_t vram_types(MvkConnection *c, VkPhysicalDevice physical, uint32_t importable)
{
    uint32_t bits = 0;
#ifdef __linux__
    uint32_t count = 0;
    c->fn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    VkExtensionProperties *list = calloc(count ? count : 1, sizeof(*list));
    c->fn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, list);
    bool placed = has_placed_maps(c, physical, list, count);
    free(list);
    if (!placed)
        return 0;
    const VkMemoryPropertyFlags wanted = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkPhysicalDeviceMemoryProperties memory;
    c->fn.vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; i++)
        if (memory.memoryTypes[i].propertyFlags == wanted)
            bits |= 1u << i;
#endif
    return bits & ~importable;
}

/* creates a temporary device to query which memory types can import host memory for guest mappings. */
static uint32_t probe_importable_types(MvkConnection *c, VkPhysicalDevice physical)
{
    uint32_t count = 0;
    c->fn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    VkExtensionProperties *list = calloc(count ? count : 1, sizeof(*list));
    c->fn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, list);
    bool has = host_has(list, count, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
    bool pageable = has && has_pageable(c, physical, list, count);
    free(list);
    if (!has)
        return 0;
    float priority = 1.0f;
    VkDeviceQueueCreateInfo queue = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
    const char *ext[] = {VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME, VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME,
                         VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME};
    VkPhysicalDevicePageableDeviceLocalMemoryFeaturesEXT paged = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PAGEABLE_DEVICE_LOCAL_MEMORY_FEATURES_EXT, nullptr, VK_TRUE};
    VkDeviceCreateInfo info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, pageable ? &paged : nullptr, 0, 1, &queue, 0, nullptr,
                               pageable ? 3u : 1u, ext, nullptr};
    VkDevice device;
    if (c->fn.vkCreateDevice(physical, &info, nullptr, &device) != VK_SUCCESS)
        return 0;
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)c->gipa(c->instance, "vkGetDeviceProcAddr");
    PFN_vkGetMemoryHostPointerPropertiesEXT props =
        (PFN_vkGetMemoryHostPointerPropertiesEXT)gdpa(device, "vkGetMemoryHostPointerPropertiesEXT");
    PFN_vkDestroyDevice destroy = (PFN_vkDestroyDevice)gdpa(device, "vkDestroyDevice");
    uint32_t bits = 0;
    void *probe = aligned_alloc(65536, 65536);
    VkMemoryHostPointerPropertiesEXT out = {VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
    if (probe && props &&
        props(device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, probe, &out) == VK_SUCCESS)
        bits = out.memoryTypeBits;
    free(probe);
    destroy(device, nullptr);
    return bits;
}

/*
 * cache importable memory types by device and driver for the process lifetime; creating a query device takes
 * 70 ms.
 */
static struct {
    uint32_t vendor, device, driver;
    char name[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
    char uuids[2 * VK_UUID_SIZE * 2 + 1]; /* the device's and the driver's, in hex. */
    uint32_t bits;
} g_importable[8];
static uint32_t g_importable_count;
static pthread_mutex_t g_importable_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * persist the result to avoid 70 ms of driver work ahead of the first program at each start. the cache key
 * includes device and driver names, versions and UUIDs, so updates cannot reuse old results. ignore malformed
 * lines and only append to the file.
 */
#define IMPORT_CACHE_NAME "vulkan-import-cache"
#define IMPORT_CACHE_HEADER "mime vulkan import cache 1"

static void import_cache_path(char *out, size_t size)
{
    const MimePaths *paths = mime_daemon_paths();
    snprintf(out, size, "%s/%s", paths ? paths->cache : "", IMPORT_CACHE_NAME);
}

static void import_uuids(MvkConnection *c, VkPhysicalDevice physical, char out[2 * VK_UUID_SIZE * 2 + 1])
{
    out[0] = 0;
    if (!c->fn.vkGetPhysicalDeviceProperties2)
        return;
    VkPhysicalDeviceIDProperties id = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
    c->fn.vkGetPhysicalDeviceProperties2(physical, &props);
    for (uint32_t i = 0; i < VK_UUID_SIZE; i++)
        snprintf(out + i * 2, 3, "%02x", id.deviceUUID[i]);
    for (uint32_t i = 0; i < VK_UUID_SIZE; i++)
        snprintf(out + (VK_UUID_SIZE + i) * 2, 3, "%02x", id.driverUUID[i]);
}

/* the lines of the file that name this device, with the lock held. */
static bool import_cache_find(const VkPhysicalDeviceProperties *props, const char *uuids, uint32_t *bits)
{
    char path[MIME_PATH_MAX];
    import_cache_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    char line[512];
    bool found = false, valid = fgets(line, sizeof(line), f) && !strncmp(line, IMPORT_CACHE_HEADER, strlen(IMPORT_CACHE_HEADER));
    while (valid && fgets(line, sizeof(line), f)) {
        unsigned vendor, device, driver, mask;
        char uuid_text[2 * VK_UUID_SIZE * 2 + 8];
        int name_at = 0;
        if (sscanf(line, "%x %x %x %64s %x %n", &vendor, &device, &driver, uuid_text, &mask, &name_at) < 5 || !name_at)
            continue;
        char *name = line + name_at;
        name[strcspn(name, "\n")] = 0;
        if (vendor == props->vendorID && device == props->deviceID && driver == props->driverVersion &&
            !strcmp(uuid_text, uuids[0] ? uuids : "-") && !strcmp(name, props->deviceName)) {
            *bits = mask;
            found = true;
        }
    }
    fclose(f);
    return found;
}

static void import_cache_add(const VkPhysicalDeviceProperties *props, const char *uuids, uint32_t bits)
{
    char path[MIME_PATH_MAX];
    import_cache_path(path, sizeof(path));
    bool fresh = access(path, F_OK) != 0;
    FILE *f = fopen(path, "a");
    if (!f)
        return;
    if (fresh)
        fprintf(f, "%s\n", IMPORT_CACHE_HEADER);
    fprintf(f, "%x %x %x %s %x %s\n", props->vendorID, props->deviceID, props->driverVersion, uuids[0] ? uuids : "-", bits,
            props->deviceName);
    fclose(f);
}

static uint32_t importable_types(MvkConnection *c, VkPhysicalDevice physical)
{
    VkPhysicalDeviceProperties props;
    c->fn.vkGetPhysicalDeviceProperties(physical, &props);
    char uuids[2 * VK_UUID_SIZE * 2 + 1];
    import_uuids(c, physical, uuids);
    pthread_mutex_lock(&g_importable_lock);
    for (uint32_t i = 0; i < g_importable_count; i++) {
        if (g_importable[i].vendor == props.vendorID && g_importable[i].device == props.deviceID &&
            g_importable[i].driver == props.driverVersion && !strcmp(g_importable[i].name, props.deviceName) &&
            !strcmp(g_importable[i].uuids, uuids)) {
            uint32_t bits = g_importable[i].bits;
            pthread_mutex_unlock(&g_importable_lock);
            return bits;
        }
    }
    uint32_t bits = 0;
    bool known = import_cache_find(&props, uuids, &bits);
    pthread_mutex_unlock(&g_importable_lock);
    if (!known) {
        bits = probe_importable_types(c, physical);
        pthread_mutex_lock(&g_importable_lock);
        import_cache_add(&props, uuids, bits);
    } else {
        pthread_mutex_lock(&g_importable_lock);
    }
    if (g_importable_count < sizeof(g_importable) / sizeof(g_importable[0])) {
        g_importable[g_importable_count].vendor = props.vendorID;
        g_importable[g_importable_count].device = props.deviceID;
        g_importable[g_importable_count].driver = props.driverVersion;
        snprintf(g_importable[g_importable_count].name, sizeof(g_importable[0].name), "%s", props.deviceName);
        snprintf(g_importable[g_importable_count].uuids, sizeof(g_importable[0].uuids), "%s", uuids);
        g_importable[g_importable_count++].bits = bits;
    }
    pthread_mutex_unlock(&g_importable_lock);
    return bits;
}

typedef struct SelectedPhysicalDevice {
  VkPhysicalDevice handle;
  VkPhysicalDeviceProperties props;
  VkPhysicalDevicePCIBusInfoPropertiesEXT pci;
  bool has_pci;
  int rank;
  int icd_rank;
} SelectedPhysicalDevice;

static int gpu_rank(VkPhysicalDeviceType type)
{
  if (type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
    return 0;
  }
  if (type == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
    return 1;
  }
  return 2;
}

static int gpu_icd_rank(uint32_t vendor, VkDriverId driver)
{
  switch (driver) {
    case VK_DRIVER_ID_MESA_LLVMPIPE:
    case VK_DRIVER_ID_GOOGLE_SWIFTSHADER:
    case VK_DRIVER_ID_MESA_VENUS:
    case VK_DRIVER_ID_MESA_DOZEN:
      return 10;
    default:
      break;
  }
  if (vendor == 0x10DEu) {
    if (driver == VK_DRIVER_ID_NVIDIA_PROPRIETARY) {
      return 0;
    }
    if (driver == VK_DRIVER_ID_MESA_NVK) {
      return 2;
    }
  }
  else if (vendor == 0x1002u) {
    if (driver == VK_DRIVER_ID_MESA_RADV) {
      return 0;
    }
    if (driver == VK_DRIVER_ID_AMD_PROPRIETARY) {
      return 1;
    }
    if (driver == VK_DRIVER_ID_AMD_OPEN_SOURCE) {
      return 2;
    }
  }
  else if (vendor == 0x8086u) {
    if (driver == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA) {
      return 0;
    }
    if (driver == VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS) {
      return 1;
    }
  }
  return 3;
}

static bool dev_has_ext(
  PFN_vkEnumerateDeviceExtensionProperties enum_ext,
  VkPhysicalDevice dev, const char *name)
{
  if (!enum_ext) {
    return false;
  }
  uint32_t count = 0;
  if (enum_ext(dev, nullptr, &count, nullptr) != VK_SUCCESS || !count) {
    return false;
  }
  VkExtensionProperties *exts = malloc(count * sizeof(*exts));
  if (!exts) {
    return false;
  }
  bool found = false;
  if (enum_ext(dev, nullptr, &count, exts) == VK_SUCCESS) {
    for (uint32_t i = 0; i < count; i++) {
      if (!strcmp(exts[i].extensionName, name)) {
        found = true;
        break;
      }
    }
  }
  free(exts);
  return found;
}

static bool is_software_vk_device(
  const VkPhysicalDeviceProperties *props, VkDriverId driver)
{
  return props->deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ||
         driver == VK_DRIVER_ID_MESA_LLVMPIPE ||
         driver == VK_DRIVER_ID_GOOGLE_SWIFTSHADER;
}

static uint32_t select_physical_devices(
  PFN_vkEnumeratePhysicalDevices enumerate,
  PFN_vkGetPhysicalDeviceProperties properties,
  PFN_vkGetPhysicalDeviceProperties2 properties2,
  PFN_vkEnumerateDeviceExtensionProperties enum_ext,
  VkInstance instance, bool require_vk13,
  SelectedPhysicalDevice *out, uint32_t max, VkResult *result_out)
{
  VkPhysicalDevice raw[MAX_PHYSICAL_DEVICES];
  uint32_t raw_count = MAX_PHYSICAL_DEVICES;
  VkResult r = (instance && enumerate && properties)
    ? enumerate(instance, &raw_count, raw)
    : VK_ERROR_INITIALIZATION_FAILED;
  if (result_out) {
    *result_out = r;
  }
  if (r < 0) {
    return 0;
  }
  uint32_t n = 0;
  for (uint32_t i = 0; i < raw_count; i++) {
    VkPhysicalDeviceProperties p = {};
    properties(raw[i], &p);
    if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
      continue;
    }
    if (require_vk13 && p.apiVersion < VK_API_VERSION_1_3) {
      continue;
    }
    bool has_pci = false;
    VkPhysicalDevicePCIBusInfoPropertiesEXT pci_info = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT,
    };
    VkPhysicalDeviceDriverProperties drv_props = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
    };
    if (properties2) {
      VkPhysicalDeviceProperties2 p2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &drv_props,
      };
      if (dev_has_ext(enum_ext, raw[i], VK_EXT_PCI_BUS_INFO_EXTENSION_NAME)) {
        drv_props.pNext = &pci_info;
        has_pci = true;
      }
      properties2(raw[i], &p2);
    }
    if (is_software_vk_device(&p, drv_props.driverID)) {
      continue;
    }
    int icd = gpu_icd_rank(p.vendorID, drv_props.driverID);
    int dup = -1;
    if (has_pci) {
      for (uint32_t j = 0; j < n; j++) {
        if (out[j].has_pci &&
            out[j].pci.pciDomain == pci_info.pciDomain &&
            out[j].pci.pciBus == pci_info.pciBus &&
            out[j].pci.pciDevice == pci_info.pciDevice &&
            out[j].pci.pciFunction == pci_info.pciFunction) {
          dup = (int)j;
          break;
        }
      }
    }
    if (dup >= 0 && icd >= out[dup].icd_rank) {
      continue;
    }
    SelectedPhysicalDevice entry = {
      .handle = raw[i],
      .props = p,
      .pci = pci_info,
      .has_pci = has_pci,
      .rank = gpu_rank(p.deviceType),
      .icd_rank = icd,
    };
    if (dup >= 0) {
      out[dup] = entry;
      continue;
    }
    if (n >= max) {
      continue;
    }
    uint32_t at = n++;
    while (at && out[at - 1].rank > entry.rank) {
      out[at] = out[at - 1];
      at--;
    }
    out[at] = entry;
  }
  return n;
}

static void physical_devices(MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkDecoder *d = &call->in;
  uint32_t want = mvk_get_u32(d);
  uint64_t ids[MAX_PHYSICAL_DEVICES];
  for (uint32_t i = 0; i < want && i < MAX_PHYSICAL_DEVICES; i++) {
    ids[i] = mvk_get_u64(d);
  }
  MvkEncoder *e = mvk_reply_begin(call);
  SelectedPhysicalDevice selected[MAX_PHYSICAL_DEVICES];
  VkResult result = VK_ERROR_INITIALIZATION_FAILED;
  uint32_t count = select_physical_devices(
    c->fn.vkEnumeratePhysicalDevices,
    c->fn.vkGetPhysicalDeviceProperties,
    c->fn.vkGetPhysicalDeviceProperties2,
    c->fn.vkEnumerateDeviceExtensionProperties,
    c->instance, false, selected, MAX_PHYSICAL_DEVICES, &result);
  if (count > want) {
    count = want;
  }
  for (uint32_t i = 0; i < count; i++) {
    bind(c, ids[i], (uint64_t)(uintptr_t)selected[i].handle);
  }
  mvk_put_u32(e, (uint32_t)(result < 0 ? result : VK_SUCCESS));
  mvk_put_u32(e, count);
  for (uint32_t i = 0; i < count; i++) {
    uint32_t importable = importable_types(c, selected[i].handle);
    mvk_put_u32(e, importable);
    mvk_put_u32(e, vram_types(c, selected[i].handle, importable));
  }
  mvk_reply_end(call);
}

static void device_extensions(MvkCall *call)
{
    MvkConnection *c = call->conn;
    MvkDecoder *d = &call->in;
    VkPhysicalDevice physical = (VkPhysicalDevice)mvk_get_handle(d, 1);
    MvkEncoder *e = mvk_reply_begin(call);
    uint32_t count = 0;
    if (!physical || c->fn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr) < 0) {
        mvk_put_u32(e, (uint32_t)VK_ERROR_INITIALIZATION_FAILED);
        mvk_reply_end(call);
        return;
    }
    VkExtensionProperties *list = calloc(count ? count : 1, sizeof(*list));
    c->fn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, list);
    mvk_put_u32(e, (uint32_t)VK_SUCCESS);
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; i++)
        if ((protocol_has(list[i].extensionName) ||
             mvk_wsi_device_extension(list[i].extensionName)) &&
            !is_disallowed_vk_extension(list[i].extensionName))
            n++;
    /* the guest sees one video extension; the host manages device requirements and codec details. */
    bool video = mvk_video_offered(c, physical);
    mvk_put_u32(e, n + (video ? 1 : 0));
    for (uint32_t i = 0; i < count; i++)
        if ((protocol_has(list[i].extensionName) ||
             mvk_wsi_device_extension(list[i].extensionName)) &&
            !is_disallowed_vk_extension(list[i].extensionName))
            mvk_put_bytes(e, &list[i], sizeof(list[i]));
    if (video) {
        VkExtensionProperties decode = {MVK_VIDEO_DECODE_EXTENSION, 1};
        mvk_put_bytes(e, &decode, sizeof(decode));
    }
    free(list);
    mvk_reply_end(call);
}

/*
 * all buffers allow imported host memory handles so they can bind guest RAM. the wrapper only sees the device, and each
 * device keeps the driver function of its own driver: with two gpus, one driver's function on the other's device
 * crashes. connections that adopt a device share its entry, which goes with the device.
 */
#define IMPORT_DEVICES 256

static pthread_mutex_t g_import_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    VkDevice device;
    PFN_vkCreateBuffer create;
} g_import_devices[IMPORT_DEVICES];

static bool import_device_add(VkDevice device, PFN_vkCreateBuffer create)
{
    bool added = false;
    pthread_mutex_lock(&g_import_lock);
    for (int i = 0; i < IMPORT_DEVICES && !added; i++)
        if (!g_import_devices[i].device) {
            g_import_devices[i].device = device;
            g_import_devices[i].create = create;
            added = true;
        }
    pthread_mutex_unlock(&g_import_lock);
    return added;
}

static void import_device_forget(VkDevice device)
{
    pthread_mutex_lock(&g_import_lock);
    for (int i = 0; device && i < IMPORT_DEVICES; i++)
        if (g_import_devices[i].device == device)
            g_import_devices[i].device = VK_NULL_HANDLE;
    pthread_mutex_unlock(&g_import_lock);
}

static VKAPI_ATTR VkResult VKAPI_CALL create_importable_buffer(VkDevice device, const VkBufferCreateInfo *info,
                                                               const VkAllocationCallbacks *allocator,
                                                               VkBuffer *buffer)
{
    PFN_vkCreateBuffer create = nullptr;
    pthread_mutex_lock(&g_import_lock);
    for (int i = 0; i < IMPORT_DEVICES && !create; i++)
        if (g_import_devices[i].device == device)
            create = g_import_devices[i].create;
    pthread_mutex_unlock(&g_import_lock);
    if (!create)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    for (const VkBaseInStructure *s = info->pNext; s; s = s->pNext)
        if (s->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO)
            return create(device, info, allocator, buffer);
    VkExternalMemoryBufferCreateInfo external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, info->pNext,
                                                 VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
    VkBufferCreateInfo copy = *info;
    copy.pNext = &external;
    return create(device, &copy, allocator, buffer);
}

static const char *present_extension(const HostInstance *hi,
                                     const VkExtensionProperties *list,
                                     uint32_t count)
{
  if (hi->api_version < VK_API_VERSION_1_1 &&
      !host_has(hi->enabled, hi->enabled_count,
                VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
    return nullptr;

  if (host_has(hi->enabled, hi->enabled_count,
               VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME) &&
      host_has(list, count, VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME))
    return VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;

  if (host_has(hi->enabled, hi->enabled_count,
               VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME) &&
      host_has(list, count, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME))
    return VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;

  return nullptr;
}

static bool enables_multi_indirect(const VkDeviceCreateInfo *info)
{
  if (info->pEnabledFeatures)
    return info->pEnabledFeatures->multiDrawIndirect;

  for (const VkBaseInStructure *s = info->pNext; s; s = s->pNext) {
    if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
      return ((const VkPhysicalDeviceFeatures2 *)s)->features.multiDrawIndirect;
  }

  return false;
}

/*
 * creates the requested device and binds queue ids from d. spare device requests have zero ids, so they bind
 * nothing.
 */
static VkResult device_create(MvkConnection *c, MvkDecoder *d, VkPhysicalDevice physical, uint64_t id,
                              VkDeviceCreateInfo info, uint32_t queues)
{
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    if (!d->error && physical && !c->device) {
        uint32_t count = 0;
        c->fn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
        VkExtensionProperties *list = calloc(count ? count : 1, sizeof(*list));
        c->fn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, list);
        const char **names = mvk_alloc(d, sizeof(char *) * (info.enabledExtensionCount + 32));
        uint32_t n = 0;
        bool video = false;
        for (uint32_t i = 0; i < info.enabledExtensionCount; i++) {
            if (!strcmp(info.ppEnabledExtensionNames[i], MVK_VIDEO_DECODE_EXTENSION))
                video = true;
            else if (host_has(list, count, info.ppEnabledExtensionNames[i]))
                names[n++] = info.ppEnabledExtensionNames[i];
        }
        /* the extensions decoding needs, and the layouts of images decoding keeps. */
        VkPhysicalDeviceUnifiedImageLayoutsFeaturesKHR unified_features = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_UNIFIED_IMAGE_LAYOUTS_FEATURES_KHR};
        VkPhysicalDeviceVideoMaintenance1FeaturesKHR maintenance_features = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_MAINTENANCE_1_FEATURES_KHR, &unified_features};
        VkPhysicalDeviceVideoDecodeVP9FeaturesKHR vp9_features = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_DECODE_VP9_FEATURES_KHR, &maintenance_features};
        bool independent = false;
        video = video && mvk_video_offered(c, physical);
        bool unified = false;
        /* the decode queue, which the guest did not ask for. */
        float queue_priority = 1.0f;
        if (video) {
            uint32_t family = mvk_video_queue_family(c, physical);
            bool has_family = family == ~0u;
            for (uint32_t i = 0; i < info.queueCreateInfoCount; i++)
                has_family |= info.pQueueCreateInfos[i].queueFamilyIndex == family;
            if (family == ~0u) {
                video = false;
            } else if (!has_family) {
                VkDeviceQueueCreateInfo *queue_list = mvk_alloc(d, sizeof(*queue_list) * (info.queueCreateInfoCount + 1));
                memcpy(queue_list, info.pQueueCreateInfos, sizeof(*queue_list) * info.queueCreateInfoCount);
                queue_list[info.queueCreateInfoCount] = (VkDeviceQueueCreateInfo){
                    VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, 1, &queue_priority};
                info.pQueueCreateInfos = queue_list;
                info.queueCreateInfoCount++;
            }
        }
        uint32_t video_codecs = 0;
        bool has_vp9 = false;
        if (video) {
            const char *video_names[8];
            size_t video_count = mvk_video_extensions(c, physical, video_names, &video_codecs);
            for (size_t i = 0; i < video_count; i++) {
                names[n++] = video_names[i];
                has_vp9 |= !strcmp(video_names[i], VK_KHR_VIDEO_DECODE_VP9_EXTENSION_NAME);
            }
            if (host_has(list, count, VK_KHR_UNIFIED_IMAGE_LAYOUTS_EXTENSION_NAME)) {
                names[n++] = VK_KHR_UNIFIED_IMAGE_LAYOUTS_EXTENSION_NAME;
                unified = true;
            }
            if (host_has(list, count, VK_KHR_VIDEO_MAINTENANCE_1_EXTENSION_NAME)) {
                names[n++] = VK_KHR_VIDEO_MAINTENANCE_1_EXTENSION_NAME;
                independent = true;
            }
        }
        /* a driver that is not fully conformant says so through an extension that must be on. */
        if (host_has(list, count, "VK_KHR_portability_subset")) {
            bool named = false;
            for (uint32_t i = 0; i < n; i++)
                named |= !strcmp(names[i], "VK_KHR_portability_subset");
            if (!named)
                names[n++] = "VK_KHR_portability_subset";
        }
        c->host_import = host_has(list, count, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
        if (c->host_import)
            names[n++] = VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;
        /* memory and semaphores that cross to other processes' devices, whether the guest asked or not. */
        if (host_has(list, count, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) &&
            host_has(list, count, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME)) {
            names[n++] = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
            names[n++] = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
        }
#ifdef __APPLE__
        /* on macOS they cross as Metal textures and shared events, see vkshare.c. */
        if (host_has(list, count, "VK_EXT_external_memory_metal") && host_has(list, count, "VK_EXT_metal_objects")) {
            names[n++] = "VK_EXT_external_memory_metal";
            names[n++] = "VK_EXT_metal_objects";
        }
#endif
        /* the presenter's swapchains, whether the guest presents or not. */
        bool swapchain = false;
        for (uint32_t i = 0; i < n; i++)
            swapchain |= !strcmp(names[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        if (!swapchain && host_has(list, count, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            names[n++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        /* and what describes their frames to a compositor that shows high dynamic range. */
        c->hdr_metadata = host_has(list, count, VK_EXT_HDR_METADATA_EXTENSION_NAME);
        bool metadata = false;
        for (uint32_t i = 0; i < n; i++)
            metadata |= !strcmp(names[i], VK_EXT_HDR_METADATA_EXTENSION_NAME);
        if (c->hdr_metadata && !metadata)
            names[n++] = VK_EXT_HDR_METADATA_EXTENSION_NAME;
        /* video memory the driver may page out, has_pageable. */
        VkPhysicalDevicePageableDeviceLocalMemoryFeaturesEXT pageable = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PAGEABLE_DEVICE_LOCAL_MEMORY_FEATURES_EXT, nullptr, VK_TRUE};
        if (has_pageable(c, physical, list, count)) {
            bool named_pageable = false, named_priority = false;
            for (uint32_t i = 0; i < n; i++) {
                named_pageable |= !strcmp(names[i], VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME);
                named_priority |= !strcmp(names[i], VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME);
            }
            if (!named_pageable)
                names[n++] = VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME;
            if (!named_priority)
                names[n++] = VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME;
            bool chained = false;
            for (VkBaseOutStructure *s = (VkBaseOutStructure *)info.pNext; s; s = s->pNext)
                if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PAGEABLE_DEVICE_LOCAL_MEMORY_FEATURES_EXT) {
                    ((VkPhysicalDevicePageableDeviceLocalMemoryFeaturesEXT *)s)->pageableDeviceLocalMemory = VK_TRUE;
                    chained = true;
                }
            if (!chained) {
                pageable.pNext = (void *)info.pNext;
                info.pNext = &pageable;
            }
        }
        VkPhysicalDeviceMapMemoryPlacedFeaturesEXT placed = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT, nullptr, VK_TRUE, VK_FALSE, VK_TRUE};
        c->vram_maps = has_placed_maps(c, physical, list, count);
        if (c->vram_maps) {
            bool named_map = false, named_placed = false;
            for (uint32_t i = 0; i < n; i++) {
                named_map |= !strcmp(names[i], VK_KHR_MAP_MEMORY_2_EXTENSION_NAME);
                named_placed |= !strcmp(names[i], VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME);
            }
            if (!named_map)
                names[n++] = VK_KHR_MAP_MEMORY_2_EXTENSION_NAME;
            if (!named_placed)
                names[n++] = VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME;
            VkBaseOutStructure *s = (VkBaseOutStructure *)info.pNext;
            while (s && s->sType != placed.sType)
                s = s->pNext;
            if (s) {
                ((VkPhysicalDeviceMapMemoryPlacedFeaturesEXT *)s)->memoryMapPlaced = VK_TRUE;
                ((VkPhysicalDeviceMapMemoryPlacedFeaturesEXT *)s)->memoryUnmapReserve = VK_TRUE;
            } else {
                placed.pNext = (void *)info.pNext;
                info.pNext = &placed;
            }
        }
        bool timeline_extension = host_has(list, count, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
        bool cal_khr = host_has(list, count, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
        bool cal_ext = !cal_khr && host_has(list, count, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
        if (cal_khr || cal_ext) {
          const char *cal_name = cal_khr
            ? VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME
            : VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME;
          bool has_cal = false;
          for (uint32_t i = 0; i < n; i++)
            has_cal |= !strcmp(names[i], cal_name);
          if (!has_cal)
            names[n++] = cal_name;
        }
        bool gpl_supported = host_has(list, count, VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME) &&
                             host_has(list, count, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME);
        VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT gpl_features = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT};
        bool enable_gpl = false;
        if (gpl_supported) {
            VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT gpl_query = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT};
            VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &gpl_query};
            c->fn.vkGetPhysicalDeviceFeatures2(physical, &f2);
            VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT gpl_props = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_PROPERTIES_EXT};
            VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &gpl_props};
            c->fn.vkGetPhysicalDeviceProperties2(physical, &p2);
            if (gpl_query.graphicsPipelineLibrary && gpl_props.graphicsPipelineLibraryFastLinking) {
                bool has_pl = false, has_gpl = false;
                for (uint32_t i = 0; i < n; i++) {
                    has_pl |= !strcmp(names[i], VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
                    has_gpl |= !strcmp(names[i], VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME);
                }
                if (!has_pl)
                    names[n++] = VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME;
                if (!has_gpl)
                    names[n++] = VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME;
                bool chained_gpl = false;
                for (VkBaseOutStructure *s = (VkBaseOutStructure *)info.pNext; s; s = s->pNext)
                    if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT) {
                        ((VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT *)s)->graphicsPipelineLibrary = VK_TRUE;
                        chained_gpl = true;
                    }
                if (!chained_gpl) {
                    gpl_features.graphicsPipelineLibrary = VK_TRUE;
                    gpl_features.pNext = (void *)info.pNext;
                    info.pNext = &gpl_features;
                }
                enable_gpl = true;
            }
        }
        /* lets the host put parts of a pass in command buffers of its own. */
        VkPhysicalDeviceMaintenance7FeaturesKHR splits = {
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_7_FEATURES_KHR
        };
        if (host_has(list, count, VK_KHR_MAINTENANCE_7_EXTENSION_NAME)) {
          VkPhysicalDeviceFeatures2 f2 = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &splits
          };
          c->fn.vkGetPhysicalDeviceFeatures2(physical, &f2);
        }
        if (splits.maintenance7) {
          bool has = false;
          for (uint32_t i = 0; i < n; i++)
            has |= !strcmp(names[i], VK_KHR_MAINTENANCE_7_EXTENSION_NAME);
          if (!has)
            names[n++] = VK_KHR_MAINTENANCE_7_EXTENSION_NAME;
          VkBaseOutStructure *s = (VkBaseOutStructure *)info.pNext;
          while (s && s->sType != splits.sType)
            s = s->pNext;
          if (s) {
            ((VkPhysicalDeviceMaintenance7FeaturesKHR *)s)->maintenance7 =
              VK_TRUE;
          }
          else {
            splits.pNext = (void *)info.pNext;
            info.pNext = &splits;
          }
        }
        /* draws in a row are recorded as one call. */
        VkPhysicalDeviceMultiDrawFeaturesEXT multi = {
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_FEATURES_EXT
        };
        if (host_has(list, count, VK_EXT_MULTI_DRAW_EXTENSION_NAME)) {
          VkPhysicalDeviceFeatures2 f2 = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &multi
          };
          c->fn.vkGetPhysicalDeviceFeatures2(physical, &f2);
        }
        if (multi.multiDraw) {
          bool has = false;
          for (uint32_t i = 0; i < n; i++)
            has |= !strcmp(names[i], VK_EXT_MULTI_DRAW_EXTENSION_NAME);
          if (!has)
            names[n++] = VK_EXT_MULTI_DRAW_EXTENSION_NAME;
          VkBaseOutStructure *s = (VkBaseOutStructure *)info.pNext;
          while (s && s->sType != multi.sType)
            s = s->pNext;
          if (s) {
            ((VkPhysicalDeviceMultiDrawFeaturesEXT *)s)->multiDraw = VK_TRUE;
          }
          else {
            multi.pNext = (void *)info.pNext;
            info.pNext = &multi;
          }
        }
        const char *present = present_extension(c->host_instance, list, count);
        info.enabledLayerCount = 0;
        /* timeline semaphores hand presents to the presenting thread: on whenever the GPU has them. */
        VkPhysicalDeviceTimelineSemaphoreFeatures timeline = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
        VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR maintenance = {
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR
        };
        if (present)
          timeline.pNext = &maintenance;
        VkPhysicalDeviceFeatures2 query = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &timeline};
        c->fn.vkGetPhysicalDeviceFeatures2(physical, &query);
        if (maintenance.swapchainMaintenance1) {
          names[n++] = present;
          maintenance.pNext = (void *)info.pNext;
          info.pNext = &maintenance;
        }
        bool named = false;
        for (VkBaseOutStructure *s = (VkBaseOutStructure *)info.pNext; s && timeline.timelineSemaphore; s = s->pNext) {
            if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
                ((VkPhysicalDeviceVulkan12Features *)s)->timelineSemaphore = VK_TRUE;
                named = true;
            } else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES) {
                ((VkPhysicalDeviceTimelineSemaphoreFeatures *)s)->timelineSemaphore = VK_TRUE;
                named = true;
            }
        }
        if (timeline.timelineSemaphore && !named) {
            timeline.pNext = (void *)info.pNext;
            info.pNext = &timeline;
        }
        /* an instance older than vulkan 1.2 has their commands by the extension's names alone. */
        if (timeline.timelineSemaphore && timeline_extension) {
            bool has = false;
            for (uint32_t i = 0; i < n; i++)
                has |= !strcmp(names[i], VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
            if (!has)
                names[n++] = VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME;
        }
        if (video) {
            vp9_features.pNext = &maintenance_features;
            VkPhysicalDeviceFeatures2 supported = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &vp9_features};
            c->fn.vkGetPhysicalDeviceFeatures2(physical, &supported);
            unified = unified && unified_features.unifiedImageLayouts && unified_features.unifiedImageLayoutsVideo;
            independent = independent && maintenance_features.videoMaintenance1;
            for (uint32_t i = 0; i < n; i++)
                if ((!unified && !strcmp(names[i], VK_KHR_UNIFIED_IMAGE_LAYOUTS_EXTENSION_NAME)) ||
                    (!independent && !strcmp(names[i], VK_KHR_VIDEO_MAINTENANCE_1_EXTENSION_NAME)))
                    names[i--] = names[--n];
            /* retains only features supported by the GPU. */
            unified_features.pNext = (void *)info.pNext;
            maintenance_features.pNext = unified ? (void *)&unified_features : (void *)info.pNext;
            vp9_features.pNext = independent ? (void *)&maintenance_features : maintenance_features.pNext;
            info.pNext = has_vp9 ? (void *)&vp9_features : vp9_features.pNext;
        }
        uint32_t required = n;
#ifdef __linux__
        VkPhysicalDeviceProperties props;
        c->fn.vkGetPhysicalDeviceProperties(physical, &props);
        uint32_t api = MIME_MIN(c->host_instance->api_version,
                                props.apiVersion);
        c->dmabuf = mvk_dma_enable(list, count, names, &n, api);
#endif
        free(list);
        info.enabledExtensionCount = n;
        info.ppEnabledExtensionNames = names;
        result = c->fn.vkCreateDevice(physical, &info, nullptr, &c->device);
        if (result != VK_SUCCESS && n > required) {
          c->dmabuf = false;
          info.enabledExtensionCount = required;
          result = c->fn.vkCreateDevice(physical, &info, nullptr, &c->device);
        }
        if (result == VK_SUCCESS) {
            c->physical_device = physical;
            PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)c->gipa(c->instance, "vkGetDeviceProcAddr");
            mvk_load_dispatch(&c->fn, c->gipa, c->instance, gdpa, c->device);
            c->timelines = timeline.timelineSemaphore && c->fn.vkWaitSemaphores && c->fn.vkSignalSemaphore &&
                           c->fn.vkGetSemaphoreCounterValue;
            c->gpl = enable_gpl;
            c->splits = splits.maintenance7;
            c->merges_draws = multi.multiDraw && c->fn.vkCmdDrawMultiEXT &&
                              c->fn.vkCmdDrawMultiIndexedEXT;
            c->merges_indirect = enables_multi_indirect(&info);
            c->present_fences = maintenance.swapchainMaintenance1;
            c->calibrated_timestamps = cal_khr
              ? (PFN_vkGetCalibratedTimestampsKHR)gdpa(c->device, "vkGetCalibratedTimestampsKHR")
              : cal_ext
                ? (PFN_vkGetCalibratedTimestampsKHR)gdpa(c->device, "vkGetCalibratedTimestampsEXT")
                : nullptr;
            mvk_budget_hook(c, &info);
            if (c->host_import && c->fn.vkCreateBuffer && import_device_add(c->device, c->fn.vkCreateBuffer))
                c->fn.vkCreateBuffer = create_importable_buffer;
            mvk_share_device_created(c);
            if (video)
                mvk_video_device_created(c, gdpa, unified, independent, video_codecs);
            bind(c, id, (uint64_t)(uintptr_t)c->device);
            VkPhysicalDeviceExternalMemoryHostPropertiesEXT host = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
            VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &host};
            c->fn.vkGetPhysicalDeviceProperties2(physical, &props);
            c->import_alignment = host.minImportedHostPointerAlignment ? host.minImportedHostPointerAlignment : 4096;
            for (uint32_t i = 0; i < queues; i++) {
                uint32_t family = mvk_get_u32(d), index = mvk_get_u32(d);
                uint64_t qid = mvk_get_u64(d);
                VkQueue q = VK_NULL_HANDLE;
                c->fn.vkGetDeviceQueue(c->device, family, index, &q);
                bind(c, qid, (uint64_t)(uintptr_t)q);
                if (q && c->queue_count < sizeof(c->queues) / sizeof(c->queues[0]))
                    c->queues[c->queue_count++] =
                      (typeof(c->queues[0])){q, family, (uint32_t)qid};
            }
        }
    }
    return result;
}

/* ------------------------------------------------------------------ the spare device. */

/*
 * device creation costs a browser GPU process 78 ms with one queue. save requests on disk and pre-create
 * devices for the last two requests when the driver loads, using their shared instances. reuse requires
 * identical extensions, features and queues. replenish a spare after use and destroy unused spares at
 * shutdown.
 */
#define LEARNED_MAX 4
#define LEARNED_NAME "vulkan-device-requests"
#define LEARNED_HEADER "mime vulkan device requests 1"
#define UUID_TEXT (2 * VK_UUID_SIZE * 2 + 1)
#define REFILL_DELAY_NS 1500000000ull
#define SPARE_IDLE_NS 600000000000ull /* release idle spares after this interval so they do not keep the GPU awake. */
#define FILL_ARENA (1u << 20)

typedef struct Learned {
    char uuids[UUID_TEXT];
    Request instance, device;
} Learned;

static Learned g_learned[LEARNED_MAX]; /* the most recent first. */
static unsigned g_learned_count;
static bool g_learned_dirty;
static pthread_mutex_t g_learned_lock = PTHREAD_MUTEX_INITIALIZER;

static void learned_path(char *out, size_t size)
{
    const MimePaths *paths = mime_daemon_paths();
    snprintf(out, size, "%s/%s", paths ? paths->cache : "", LEARNED_NAME);
}

static bool hex_get(const char *text, Request *r)
{
    size_t digits = strlen(text);
    if (!digits || digits % 2)
        return false;
    r->bytes = malloc(digits / 2);
    if (!r->bytes)
        return false;
    for (size_t i = 0; i < digits / 2; i++) {
        unsigned byte;
        if (sscanf(text + i * 2, "%2x", &byte) != 1) {
            request_free(r);
            return false;
        }
        r->bytes[i] = (uint8_t)byte;
    }
    r->size = digits / 2;
    return true;
}

/* ignore malformed lines and files with a different format. */
static void learned_load(void)
{
    char path[MIME_PATH_MAX];
    learned_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char *line = nullptr;
    size_t capacity = 0;
    bool valid = getline(&line, &capacity, f) > 0 && !strncmp(line, LEARNED_HEADER, strlen(LEARNED_HEADER));
    pthread_mutex_lock(&g_learned_lock);
    while (valid && g_learned_count < LEARNED_MAX && getline(&line, &capacity, f) > 0) {
        char *save = nullptr;
        char *uuids = strtok_r(line, " \n", &save), *instance = strtok_r(nullptr, " \n", &save),
             *device = strtok_r(nullptr, " \n", &save);
        Learned l = {};
        if (!uuids || !instance || !device || strlen(uuids) >= sizeof(l.uuids))
            continue;
        strcpy(l.uuids, uuids);
        if (!hex_get(instance, &l.instance))
            continue;
        if (!hex_get(device, &l.device)) {
            request_free(&l.instance);
            continue;
        }
        g_learned[g_learned_count++] = l;
    }
    pthread_mutex_unlock(&g_learned_lock);
    free(line);
    fclose(f);
}

static void hex_put(FILE *f, const Request *r)
{
    for (size_t i = 0; i < r->size; i++)
        fprintf(f, "%02x", r->bytes[i]);
}

/* write a replacement file and rename it atomically to preserve complete data on interruption. */
static void learned_save(void)
{
    pthread_mutex_lock(&g_learned_lock);
    if (g_learned_dirty) {
        g_learned_dirty = false;
        char path[MIME_PATH_MAX], aside[MIME_PATH_MAX + 8];
        learned_path(path, sizeof(path));
        snprintf(aside, sizeof(aside), "%s.new", path);
        FILE *f = fopen(aside, "w");
        if (f) {
            fprintf(f, "%s\n", LEARNED_HEADER);
            for (unsigned i = 0; i < g_learned_count; i++) {
                fprintf(f, "%s ", g_learned[i].uuids);
                hex_put(f, &g_learned[i].instance);
                fputc(' ', f);
                hex_put(f, &g_learned[i].device);
                fputc('\n', f);
            }
            if (fclose(f) == 0)
                rename(aside, path);
            else
                unlink(aside);
        }
    }
    pthread_mutex_unlock(&g_learned_lock);
}

/* moves the latest successful device request to the front. */
static void learned_note(const char *uuids, const Request *instance, const Request *device)
{
    pthread_mutex_lock(&g_learned_lock);
    unsigned at = 0;
    bool found = false;
    for (unsigned i = 0; i < g_learned_count && !found; i++) {
        found = !strcmp(g_learned[i].uuids, uuids) && request_same(&g_learned[i].instance, instance) &&
                request_same(&g_learned[i].device, device);
        at = i;
    }
    if (found && at == 0) {
        pthread_mutex_unlock(&g_learned_lock);
        return;
    }
    Learned l = {};
    if (found) {
        l = g_learned[at];
    } else {
        snprintf(l.uuids, sizeof(l.uuids), "%s", uuids);
        if (!request_copy(&l.instance, instance) || !request_copy(&l.device, device)) {
            request_free(&l.instance);
            request_free(&l.device);
            pthread_mutex_unlock(&g_learned_lock);
            return;
        }
        if (g_learned_count == LEARNED_MAX) {
            request_free(&g_learned[LEARNED_MAX - 1].instance);
            request_free(&g_learned[LEARNED_MAX - 1].device);
            at = LEARNED_MAX - 1;
        } else {
            at = g_learned_count++;
        }
    }
    memmove(&g_learned[1], &g_learned[0], at * sizeof(g_learned[0]));
    g_learned[0] = l;
    g_learned_dirty = true;
    pthread_mutex_unlock(&g_learned_lock);
}

static void shell_destroy(MvkConnection *s)
{
    s->fn.vkDeviceWaitIdle(s->device);
    mvk_video_close(s);
    mime_gpu_teardown_enter();
    mvk_budget_forget(s->device);
    import_device_forget(s->device);
    s->fn.vkDestroyDevice(s->device, nullptr);
    mime_gpu_teardown_leave();
    free(s);
}

static void spare_destroy(HostInstance *hi)
{
    MvkConnection *doomed[SPARES_MAX];
    pthread_mutex_lock(&g_instance_lock);
    for (unsigned i = 0; i < SPARES_MAX; i++) {
        doomed[i] = hi->spares[i].shell;
        hi->spares[i].shell = nullptr;
        request_free(&hi->spares[i].key);
    }
    pthread_mutex_unlock(&g_instance_lock);
    for (unsigned i = 0; i < SPARES_MAX; i++)
        if (doomed[i])
            shell_destroy(doomed[i]);
}

/* shared instances live until shutdown; tracks the device currently being prepared. */
static HostInstance *g_pool[SPARES_MAX];
static bool g_building;
static const Request *g_building_key;
static pthread_cond_t g_spare_made = PTHREAD_COND_INITIALIZER;

static void pool_release(void)
{
    HostInstance *held[SPARES_MAX];
    pthread_mutex_lock(&g_instance_lock);
    for (unsigned i = 0; i < SPARES_MAX; i++) {
        held[i] = g_pool[i];
        g_pool[i] = nullptr;
    }
    pthread_mutex_unlock(&g_instance_lock);
    for (unsigned i = 0; i < SPARES_MAX; i++)
        if (held[i])
            instance_release(held[i]);
}

/* finds a spare matching the request and instance, with the lock held. */
static Spare *spare_find(HostInstance *hi, const Request *key)
{
    for (unsigned i = 0; i < SPARES_MAX; i++)
        if (hi->spares[i].shell && request_same(&hi->spares[i].key, key))
            return &hi->spares[i];
    return nullptr;
}

/* takes a matching spare, waiting if its creation is in progress. */
static MvkConnection *spare_take(HostInstance *hi, const Request *key, VkPhysicalDevice physical, uint32_t queues)
{
    struct timespec limit;
    clock_gettime(CLOCK_REALTIME, &limit);
    limit.tv_nsec += 400000000;
    if (limit.tv_nsec >= 1000000000) {
        limit.tv_sec++;
        limit.tv_nsec -= 1000000000;
    }
    pthread_mutex_lock(&g_instance_lock);
    while (g_building && request_same(g_building_key, key) &&
           pthread_cond_timedwait(&g_spare_made, &g_instance_lock, &limit) == 0)
        ;
    MvkConnection *s = nullptr;
    Spare *spare = spare_find(hi, key);
    if (spare && spare->shell->physical_device == physical && spare->shell->queue_count == queues) {
        s = spare->shell;
        spare->shell = nullptr;
        request_free(&spare->key);
    }
    pthread_mutex_unlock(&g_instance_lock);
    return s;
}

/* binds a spare device and the queue ids from the request. */
static void device_adopt(MvkConnection *c, MvkDecoder *d, uint64_t id, MvkConnection *s, uint32_t queues)
{
    c->device = s->device;
    c->physical_device = s->physical_device;
    c->timelines = s->timelines;
    c->present_fences = s->present_fences;
    c->dmabuf = s->dmabuf;
    c->hdr_metadata = s->hdr_metadata;
    c->gpl = s->gpl;
    c->splits = s->splits;
    c->merges_draws = s->merges_draws;
    c->merges_indirect = s->merges_indirect;
    c->calibrated_timestamps = s->calibrated_timestamps;
    c->host_import = s->host_import;
    c->vram_maps = s->vram_maps;
    c->import_alignment = s->import_alignment;
    c->video = s->video;
    c->fn = s->fn;
    bind(c, id, (uint64_t)(uintptr_t)c->device);
    for (uint32_t i = 0; i < queues; i++) {
        mvk_get_u32(d);
        mvk_get_u32(d);
        uint64_t qid = mvk_get_u64(d);
        bind(c, qid, (uint64_t)(uintptr_t)s->queues[i].queue);
        s->queues[i].id = (uint32_t)qid;
        c->queues[c->queue_count++] = s->queues[i];
    }
    free(s);
}

/* normalizes a device request by clearing physical device, device and queue ids. */
static bool device_request(Request *key, const MvkDecoder *d, uint32_t queues)
{
    size_t ids[2 + sizeof(((MvkConnection *)0)->queues) / sizeof(((MvkConnection *)0)->queues[0])];
    size_t n = 0;
    ids[n++] = 0;
    ids[n++] = 8;
    if (queues > sizeof(ids) / sizeof(ids[0]) - 2)
        return false;
    MvkDecoder scan = *d;
    for (uint32_t i = 0; i < queues; i++) {
        mvk_get_u32(&scan);
        mvk_get_u32(&scan);
        mvk_get_u64(&scan);
        ids[n++] = (size_t)(scan.p - 8 - scan.start);
    }
    return !scan.error && request_make(key, d, ids, n);
}

static uint64_t realtime_ns(void)
{
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

static pthread_mutex_t g_maker_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_maker_wake = PTHREAD_COND_INITIALIZER;
static uint64_t g_maker_at; /* when the next device is due, in realtime nanoseconds, 0 for none. */
static bool g_maker_stop;
static bool g_maker_quiet; /* defer spare creation until connections are quiet. */
static uint64_t g_vk_busy; /* when a connection last ran a call of the guest, in the host's nanoseconds. */

/*
 * creating a spare can serialize driver work with active devices. a WebGPU page opened one second after the
 * browser waited 70 ms instead of 6 for its device.
 */
#define QUIET_NS 10000000000ull

static bool guest_recently_active(void)
{
  uint64_t busy = __atomic_load_n(&g_vk_busy, __ATOMIC_RELAXED);
  return busy && mime_now_ns() - busy < QUIET_NS;
}

static void maker_request(uint64_t delay, bool quiet)
{
    pthread_mutex_lock(&g_maker_lock);
    uint64_t at = realtime_ns() + delay;
    g_maker_quiet |= quiet;
    if (!g_maker_stop && (!g_maker_at || at < g_maker_at)) {
        g_maker_at = at;
        pthread_cond_signal(&g_maker_wake);
    }
    pthread_mutex_unlock(&g_maker_lock);
}

/* A cached request is replayed on a new instance before the application
 * enumerates its queue families. */
static bool spare_queues(MvkConnection *s, VkPhysicalDevice physical,
                         const VkDeviceCreateInfo *info, MvkDecoder *d)
{
  uint32_t count = 0;
  s->fn.vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
  if (!count)
    return false;

  VkQueueFamilyProperties *props = mvk_alloc(d, sizeof(*props) * count);
  if (!props)
    return false;
  s->fn.vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, props);
  for (uint32_t i = 0; i < info->queueCreateInfoCount; i++) {
    const VkDeviceQueueCreateInfo *q = &info->pQueueCreateInfos[i];
    if (q->queueFamilyIndex >= count ||
        q->queueCount > props[q->queueFamilyIndex].queueCount)
      return false;
  }
  return true;
}

/* creates a spare for this request and instance unless one already exists. */
static void spare_make_on(const Learned *want, uint8_t *arena)
{
    MvkConnection owner = {};
    MvkDecoder d = {want->instance.bytes, want->instance.bytes, want->instance.bytes + want->instance.size, 0, &owner,
                    arena, 0, FILL_ARENA};
    mvk_get_u64(&d);
    VkInstanceCreateInfo iinfo;
    mvk_get_VkInstanceCreateInfo(&d, &iinfo);
    Request key = {};
    VkResult r = VK_ERROR_INITIALIZATION_FAILED;
    HostInstance *hi = nullptr;
    if (!d.error && request_copy(&key, &want->instance))
        hi = instance_hold(&key, iinfo, &d, &r);
    request_free(&key);
    if (!hi)
        return;
    /* the machine retains this instance reference for later connections and their spare devices. */
    bool pooled = false, placed = false;
    pthread_mutex_lock(&g_instance_lock);
    for (unsigned i = 0; i < SPARES_MAX; i++)
        pooled |= g_pool[i] == hi;
    for (unsigned i = 0; i < SPARES_MAX && !pooled && !placed; i++) {
        if (!g_pool[i]) {
            g_pool[i] = hi;
            placed = true;
        }
    }
    pthread_mutex_unlock(&g_instance_lock);
    if (!placed)
        instance_release(hi);
    if (!placed && !pooled)
        return;

    VkPhysicalDevice devices[MAX_PHYSICAL_DEVICES], physical = VK_NULL_HANDLE;
    uint32_t count = MAX_PHYSICAL_DEVICES;
    if (hi->base.fn.vkEnumeratePhysicalDevices(hi->base.instance, &count, devices) >= 0) {
        for (uint32_t i = 0; i < count && !physical; i++) {
            char uuids[UUID_TEXT];
            import_uuids(&hi->base, devices[i], uuids);
            if (!strcmp(uuids[0] ? uuids : "-", want->uuids))
                physical = devices[i];
        }
    }
    pthread_mutex_lock(&g_instance_lock);
    bool have = spare_find(hi, &want->device) != nullptr;
    bool room = false;
    for (unsigned i = 0; i < SPARES_MAX; i++)
        room |= !hi->spares[i].shell;
    pthread_mutex_unlock(&g_instance_lock);
    if (have || !room || !physical)
        return;

    MvkConnection *s = calloc(1, sizeof(*s));
    if (!s)
        return;
    s->library = hi->base.library;
    s->gipa = hi->base.gipa;
    s->instance = hi->base.instance;
    s->host_instance = hi;
    s->fn = hi->base.fn;
    d = (MvkDecoder){want->device.bytes, want->device.bytes, want->device.bytes + want->device.size, 0, s, arena, 0,
                     FILL_ARENA};
    mvk_get_u64(&d);
    mvk_get_u64(&d);
    VkDeviceCreateInfo dinfo;
    mvk_get_VkDeviceCreateInfo(&d, &dinfo);
    uint32_t queues = mvk_get_u32(&d);
    if (d.error || !spare_queues(s, physical, &dinfo, &d)) {
      free(s);
      return;
    }
    r = device_create(s, &d, physical, 0, dinfo, queues);
    if (r == VK_SUCCESS && s->queue_count == queues) {
        pthread_mutex_lock(&g_instance_lock);
        for (unsigned i = 0; i < SPARES_MAX && s; i++) {
            if (!hi->spares[i].shell && request_copy(&hi->spares[i].key, &want->device)) {
                hi->spares[i].shell = s;
                hi->spares[i].made = mime_now_ns();
                s = nullptr;
            }
        }
        pthread_mutex_unlock(&g_instance_lock);
    }
    if (s) {
        if (s->device)
            shell_destroy(s);
        else
            free(s);
    }
}

/* a process that asks for the same device while it is being made waits for it. */
static void spare_make(const Learned *want, uint8_t *arena)
{
    pthread_mutex_lock(&g_instance_lock);
    g_building = true;
    g_building_key = &want->device;
    pthread_mutex_unlock(&g_instance_lock);
    spare_make_on(want, arena);
    pthread_mutex_lock(&g_instance_lock);
    g_building = false;
    pthread_cond_broadcast(&g_spare_made);
    pthread_mutex_unlock(&g_instance_lock);
}

/* discard spares outside the recent request list. */
static void spare_prune(const Learned *want, unsigned n)
{
    MvkConnection *doomed[SPARES_MAX * SPARES_MAX];
    unsigned count = 0;
    pthread_mutex_lock(&g_instance_lock);
    for (unsigned h = 0; h < SPARES_MAX; h++) {
        for (unsigned i = 0; g_pool[h] && i < SPARES_MAX; i++) {
            Spare *spare = &g_pool[h]->spares[i];
            bool keep = false;
            for (unsigned j = 0; j < n && spare->shell; j++)
                keep |= request_same(&spare->key, &want[j].device);
            if (spare->shell && !keep) {
                doomed[count++] = spare->shell;
                spare->shell = nullptr;
                request_free(&spare->key);
            }
        }
    }
    pthread_mutex_unlock(&g_instance_lock);
    for (unsigned i = 0; i < count; i++)
        shell_destroy(doomed[i]);
}

/* release idle spares; recreate them when a process makes a matching device. */
static void spare_expire(void)
{
    /* device destruction can stall other connections in the driver. */
    if (guest_recently_active())
        return;

    MvkConnection *doomed[SPARES_MAX * SPARES_MAX];
    unsigned count = 0;
    uint64_t now = mime_now_ns();
    pthread_mutex_lock(&g_instance_lock);
    for (unsigned h = 0; h < SPARES_MAX; h++) {
        for (unsigned i = 0; g_pool[h] && i < SPARES_MAX; i++) {
            Spare *spare = &g_pool[h]->spares[i];
            if (spare->shell && now - spare->made > SPARE_IDLE_NS) {
                doomed[count++] = spare->shell;
                spare->shell = nullptr;
                request_free(&spare->key);
            }
        }
    }
    pthread_mutex_unlock(&g_instance_lock);
    for (unsigned i = 0; i < count; i++)
        shell_destroy(doomed[i]);
}

/* prepare the first request immediately; wait for quiet guest connections before the others. */
static void spare_fill(bool quiet)
{
    Learned want[SPARES_MAX] = {};
    unsigned n = 0;
    pthread_mutex_lock(&g_learned_lock);
    for (; n < g_learned_count && n < SPARES_MAX; n++) {
        if (!request_copy(&want[n].instance, &g_learned[n].instance) ||
            !request_copy(&want[n].device, &g_learned[n].device))
            break;
        memcpy(want[n].uuids, g_learned[n].uuids, sizeof(want[n].uuids));
    }
    pthread_mutex_unlock(&g_learned_lock);
    uint8_t *arena = malloc(FILL_ARENA);
    if (arena) {
        spare_prune(want, n);
        for (unsigned i = 0; i < n && (quiet || !i); i++)
            spare_make(&want[i], arena);
    }
    free(arena);
    for (unsigned i = 0; i < SPARES_MAX; i++) {
        request_free(&want[i].instance);
        request_free(&want[i].device);
    }
}

/* remember the successful request and schedule a replacement spare if none remains. */
static void device_learn(MvkConnection *c, VkPhysicalDevice physical, const Request *key)
{
    HostInstance *hi = c->host_instance;
    if (!hi || !hi->key.size || !key->size)
        return;
    char uuids[UUID_TEXT];
    import_uuids(c, physical, uuids);
    learned_note(uuids[0] ? uuids : "-", &hi->key, key);
    pthread_mutex_lock(&g_instance_lock);
    bool missing = !spare_find(hi, key);
    pthread_mutex_unlock(&g_instance_lock);
    if (missing)
        maker_request(REFILL_DELAY_NS, true);
}

/* Devices on one ring share the instance and reply slot. Each device owns
 * its dispatch table, object IDs and asynchronous work. */
static MvkConnection *new_device_context(MvkConnection *root)
{
  MvkConnection *c = calloc(1, sizeof(*c));
  if (!c)
    return nullptr;
  c->handle_chunks = calloc(CHUNKS, sizeof(uint64_t *));
  if (!c->handle_chunks) {
    free(c);
    return nullptr;
  }
  if (root) {
    c->vm = root->vm;
    c->header = root->header;
    c->reply = root->reply;
    c->gipa = root->gipa;
    c->instance = root->instance;
    c->host_instance = root->host_instance;
    c->fn = root->host_instance->base.fn;
  }
  pthread_mutex_init(&c->devices_lock, nullptr);
  pthread_mutex_init(&c->job_lock, nullptr);
  pthread_cond_init(&c->job_done, nullptr);
  pthread_mutex_init(&c->watch_lock, nullptr);
  pthread_cond_init(&c->watch_cond, nullptr);
  pthread_cond_init(&c->watch_round, nullptr);
  pthread_mutex_init(&c->queue_lock, nullptr);
  pthread_mutex_init(&c->record_lock, nullptr);
  pthread_cond_init(&c->record_done, nullptr);
  pthread_mutex_init(&c->live_lock, nullptr);
  return c;
}

static void free_device_context(MvkConnection *c);

static void create_device(MvkCall *call)
{
    MvkConnection *c = call->conn;
    MvkDecoder *d = &call->in;
    VkPhysicalDevice physical = (VkPhysicalDevice)mvk_get_handle(d, 1);
    uint64_t id = mvk_get_u64(d);
    VkDeviceCreateInfo info;
    mvk_get_VkDeviceCreateInfo(d, &info);
    uint32_t queues = mvk_get_u32(d);
    MvkEncoder *e = mvk_reply_begin(call);
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    if (!d->error && physical && c->host_instance && id && id < MAX_IDS) {
        MvkConnection *root = c;
        if (root->device)
            c = new_device_context(root);
        if (!c) {
            mvk_put_u32(e, (uint32_t)VK_ERROR_OUT_OF_HOST_MEMORY);
            mvk_reply_end(call);
            return;
        }
        Request key = {};
        HostInstance *hi = c->host_instance;
        bool known = device_request(&key, d, queues);
        MvkConnection *spare = known && hi ? spare_take(hi, &key, physical, queues) : nullptr;
        if (spare) {
            device_adopt(c, d, id, spare, queues);
            result = VK_SUCCESS;
        } else {
            result = device_create(c, d, physical, id, info, queues);
        }
        if (result == VK_SUCCESS) {
            c->device_id = (uint32_t)id;
            if (c != root) {
              pthread_mutex_lock(&root->devices_lock);
              c->next_device = root->next_device;
              root->next_device = c;
              pthread_mutex_unlock(&root->devices_lock);
            }
            if (known)
                device_learn(c, physical, &key);
        }
        else if (c != root) {
            free_device_context(c);
        }
        request_free(&key);
    }
    mvk_put_u32(e, (uint32_t)result);
    mvk_reply_end(call);
}

/* destroy presenter swapchains before their device and its function pointers become invalid. */
static void destroy_device(MvkCall *call)
{
    MvkConnection *c = call->conn;
    uint64_t id = mvk_get_u64(&call->in);
    if (call->in.error || !c->device || lookup(c, id) != (uint64_t)(uintptr_t)c->device)
        return;
    mvk_submit_close(c);
    mvk_wsi_close(c);
    stop_watcher(c);
    c->fn.vkDeviceWaitIdle(c->device);
    mvk_d12pipe_close(c);
    mvk_video_close(c);
    destroy_leftovers(c);
    forget_pool(c, VK_NULL_HANDLE);
    mvk_split_close(c);
    c->splits = false;
    c->merges_draws = false;
    mvk_budget_forget(c->device);
    import_device_forget(c->device);
    c->fn.vkDestroyDevice(c->device, nullptr);
    c->fn = c->host_instance->base.fn;
    bind(c, id, 0);
    c->device_id = 0;
    c->device = VK_NULL_HANDLE;
    c->physical_device = VK_NULL_HANDLE;
    c->queue_count = 0;
}

/* ------------------------------------------------------------------ memory. */

#ifndef MADV_POPULATE_WRITE
#define MADV_POPULATE_WRITE 23
#endif
#define PREFAULT_MIN (8ull << 20)
#define PREFAULT_THREADS 4
#define PREFAULT_STEP (4ull << 20)

typedef struct Prefault {
    uint8_t *start;
    size_t length;
} Prefault;

/* populate a few MiB per call to avoid blocking guest page faults on the memory map lock. */
static void *prefault_main(void *arg)
{
    const Prefault *p = arg;
    for (size_t at = 0; at < p->length; at += PREFAULT_STEP)
        if (madvise(p->start + at, MIME_MIN((size_t)PREFAULT_STEP, p->length - at), MADV_POPULATE_WRITE) != 0)
            break;
    return nullptr;
}

/*
 * the driver pins imported pages, faulting untouched ones serially: 25 ms for 64 MiB, up to 100 ms in the
 * machine while other guest faults wait. parallel prefaulting takes 5 ms. these pages would be pinned anyway,
 * so it uses no extra memory.
 */
void mvk_prefault(void *host, uint64_t span)
{
    if (span < PREFAULT_MIN)
        return;
    uint64_t share = MIME_ALIGN_UP(span / PREFAULT_THREADS, 2ull << 20);
    Prefault parts[PREFAULT_THREADS];
    pthread_t threads[PREFAULT_THREADS];
    bool started[PREFAULT_THREADS] = {};
    uint32_t count = 0;
    for (uint64_t at = 0; at < span; at += share)
        parts[count++] = (Prefault){(uint8_t *)host + at, (size_t)MIME_MIN(share, span - at)};
    for (uint32_t i = 1; i < count; i++)
        started[i] = pthread_create(&threads[i], nullptr, prefault_main, &parts[i]) == 0;
    prefault_main(&parts[0]);
    for (uint32_t i = 1; i < count; i++) {
        if (started[i])
            pthread_join(threads[i], nullptr);
        else
            prefault_main(&parts[i]);
    }
}

/*
 * mapped guest memory is contiguous guest RAM imported by the host, or video memory mapped at the range the guest
 * reserved for it. other allocations belong to the driver.
 */
static void allocate_memory(MvkCall *call)
{
    MvkConnection *c = call->conn;
    MvkDecoder *d = &call->in;
    uint64_t id = mvk_get_u64(d);
    VkMemoryAllocateInfo info;
    mvk_get_VkMemoryAllocateInfo(d, &info);
    uint64_t pa = mvk_get_u64(d);
    uint64_t span = mvk_get_u64(d);
    MvkEncoder *e = mvk_reply_begin(call);
    VkResult result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImportMemoryHostPointerInfoEXT import = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
    if (!d->error && c->device) {
#ifdef __linux__
        if (pa >= MIME_WINDOW_BASE) {
            if (c->vram_maps && span >= info.allocationSize) {
                info.allocationSize = span;
                result = c->fn.vkAllocateMemory(c->device, &info, nullptr, &memory);
                if (result == VK_SUCCESS && !mvk_vram_place(c, pa, span, memory)) {
                    c->fn.vkFreeMemory(c->device, memory, nullptr);
                    result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
                }
            }
        } else
#endif
        if (pa) {
            void *host = mime_vm_phys(c->vm, pa, span);
            if (host && c->host_import && span % c->import_alignment == 0 && span >= info.allocationSize) {
                mvk_prefault(host, span);
                import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
                import.pHostPointer = host;
                import.pNext = info.pNext;
                info.pNext = &import;
                info.allocationSize = span;
                result = c->fn.vkAllocateMemory(c->device, &info, nullptr, &memory);
#ifdef __linux__
                if (result == VK_SUCCESS && span >= (256u << 10))
                    mime_kvm_prefault(c->vm, pa, span);
#endif
            }
        } else {
            result = c->fn.vkAllocateMemory(c->device, &info, nullptr, &memory);
        }
        if (result == VK_SUCCESS) {
            bind(c, id, (uint64_t)memory);
            mvk_track(c, (uint64_t)memory, MVK_KIND_VkDeviceMemory);
        }
    }
    mvk_put_u32(e, (uint32_t)result);
    mvk_reply_end(call);
}

static void free_memory(MvkCall *call)
{
    MvkConnection *c = call->conn;
    uint64_t id = mvk_get_u64(&call->in);
    VkDeviceMemory memory = (VkDeviceMemory)lookup(c, id);
    if (memory && c->device) {
#ifdef __linux__
        mvk_vram_remove(c, memory);
#endif
        c->fn.vkFreeMemory(c->device, memory, nullptr);
        mvk_forget(c, (uint64_t)memory);
    }
    bind(c, id, 0);
}

/* ------------------------------------------------------------------ command buffers. */

static void allocate_command_buffers(MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkDecoder *d = &call->in;
  VkCommandBufferAllocateInfo info;
  mvk_get_VkCommandBufferAllocateInfo(d, &info);
  uint32_t n = info.commandBufferCount;
  uint64_t *ids = mvk_alloc(d, sizeof(*ids) * n);
  VkCommandBuffer *buffers = mvk_alloc(d, sizeof(*buffers) * n);
  for (uint32_t i = 0; i < n && !d->error; i++)
    ids[i] = mvk_get_u64(d);

  VkResult result = VK_ERROR_INITIALIZATION_FAILED;
  if (!d->error && c->device) {
    result = reserve_buffer_pools(c, n)
      ? c->fn.vkAllocateCommandBuffers(c->device, &info, buffers)
      : VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  if (result == VK_SUCCESS) {
    bool secondary = info.level == VK_COMMAND_BUFFER_LEVEL_SECONDARY;
    if (secondary)
      c->secondary_count += n;
    for (uint32_t i = 0; i < n; i++) {
      table_set(c, ids[i], (uint64_t)(uintptr_t)buffers[i]);
      pool_of_put(c, (MvkBufferPool){
        buffers[i], info.commandPool, (uint32_t)ids[i], secondary, {}, 0, nullptr
      });
    }
  }
  MvkEncoder *e = mvk_reply_begin(call);
  mvk_put_u32(e, (uint32_t)result);
  mvk_reply_end(call);
}

static void free_command_buffers(MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkDecoder *d = &call->in;
  VkCommandPool pool = (VkCommandPool)mvk_get_handle(d, 0);
  uint32_t n = mvk_get_u32(d);
  VkCommandBuffer *buffers = mvk_alloc(d, sizeof(*buffers) * (n ? n : 1));
  for (uint32_t i = 0; i < n && !d->error; i++)
    buffers[i] = (VkCommandBuffer)(uintptr_t)mvk_get_handle(d, 1);
  if (d->error || !c->device || !n)
    return;

  for (uint32_t i = 0; i < n; i++) {
    MvkBufferPool *entry = pool_of(c, buffers[i]);
    if (entry)
      forget_buffer(c, entry);
  }
  c->fn.vkFreeCommandBuffers(c->device, pool, n, buffers);
}

/* A pool is recorded in order. Separate pools can use different workers. */
typedef struct MvkRecord {
  struct MvkRecord *queued;
  struct MvkRecord *next;
  struct MvkRecord *follow; /* the pool's next one, or RECORD_CLOSED. */
  MvkConnection *conn;
  MvkBufferPool *entry;
  uint64_t flags;
  VkCommandBufferBeginInfo info;
  uint8_t *stream;
  size_t stream_cap;
  volatile uint64_t *reader;
  volatile uint64_t done;
  MvkStreamView view;
} MvkRecord;

/* Its recorder takes no more from it. */
#define RECORD_CLOSED ((MvkRecord *)1)

/*
 * A recorder waits a little for the next segment of a command buffer. The
 * word is odd while it does, and becomes the record it is handed.
 */
typedef struct MvkRecorder {
  _Alignas(64) volatile uint64_t mail;
  uint64_t turn;
  void *arena;
} MvkRecorder;

#define RECORD_ASIDE_MIN 4096u
#define RECORD_SPIN_NS 40000u
#define RECORD_LOOK_NS 5000u
#define RECORDERS_MAX 8
#define SPLIT_MIN 65536u /* shorter ones record faster in one go. */
#define RECORD_FREE_MAX 32u
#define RECORD_STREAM_CACHE_MAX (4u << 20)

static pthread_mutex_t g_record_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_record_work = PTHREAD_COND_INITIALIZER;
static MvkRecord *g_record_first, *g_record_last;
static pthread_once_t g_record_init = PTHREAD_ONCE_INIT;
static MvkRecorder g_recorder[RECORDERS_MAX];
static uint32_t g_recorders;

static void record_recycle(MvkConnection *c, MvkRecord *r)
{
    if (c->record_free_count < RECORD_FREE_MAX) {
        if (r->stream_cap > RECORD_STREAM_CACHE_MAX) {
            free(r->stream);
            r->stream = nullptr;
            r->stream_cap = 0;
        }
        r->next = c->record_free;
        c->record_free = r;
        c->record_free_count++;
        return;
    }
    free(r->stream);
    free(r);
}

static void record_free_pool(MvkConnection *c)
{
    while (c->record_free) {
        MvkRecord *r = c->record_free;
        c->record_free = r->next;
        free(r->stream);
        free(r);
    }
    c->record_free_count = 0;
}

static void record_stream(
  MvkConnection *c, MvkBufferPool *entry, const VkCommandBufferBeginInfo *info,
  const MvkStreamView *view, uint8_t *arena, size_t arena_size, uint64_t flags
)
{
  VkCommandBuffer buffer = entry->buffer;
  if (flags & MVK_RECORD_ABORT_BIT) {
    if (entry->status.open) {
      if (entry->status.in_rendering && c->fn.vkCmdEndRendering)
        c->fn.vkCmdEndRendering(buffer);
      c->fn.vkEndCommandBuffer(buffer);
    }
    entry->status = (MvkStreamStatus){};
    return;
  }

  MvkStreamState st = {c, buffer, arena, arena_size};
  if (flags & MVK_RECORD_CONTINUE_BIT) {
    st.status = entry->status;
    if (!st.status.open)
      return;
  }
  else {
    entry->status = (MvkStreamStatus){};
    VkResult result = c->fn.vkBeginCommandBuffer(buffer, info);
    if (result != VK_SUCCESS) {
      mime_warn("vulkan: vkBeginCommandBuffer failed: %d", result);
      return;
    }
    st.status.open = true;
  }

  for (uint32_t i = 0; i < view->count && !st.status.failed; i++)
    mvk_run_stream(&st, &view->parts[i]);

  if (flags & MVK_RECORD_MORE_BIT) {
    entry->status = st.status;
    return;
  }
  entry->status = (MvkStreamStatus){};
  VkResult result = c->fn.vkEndCommandBuffer(buffer);
  if (result != VK_SUCCESS)
    mime_warn("vulkan: vkEndCommandBuffer failed: %d", result);
}

static void wait_record(MvkConnection *c, MvkRecord *r)
{
  if (mvk_await(&r->done, 0, RECORD_SPIN_NS))
    return;
  pthread_mutex_lock(&c->record_lock);
  c->record_waiters++;
  while (!__atomic_load_n(&r->done, __ATOMIC_ACQUIRE))
    pthread_cond_wait(&c->record_done, &c->record_lock);
  c->record_waiters--;
  pthread_mutex_unlock(&c->record_lock);
}

static MvkRecord *queued_record(void)
{
  pthread_mutex_lock(&g_record_lock);
  while (!g_record_first)
    pthread_cond_wait(&g_record_work, &g_record_lock);
  MvkRecord *r = g_record_first;
  __atomic_store_n(&g_record_first, r->queued, __ATOMIC_RELAXED);
  if (!g_record_first)
    g_record_last = nullptr;
  pthread_mutex_unlock(&g_record_lock);
  return r;
}

/* Stops early when other command buffers have no recorder. */
static MvkRecord *next_segment(MvkRecorder *self, uint64_t open)
{
  for (uint32_t ns = 0; ns < RECORD_SPIN_NS; ns += RECORD_LOOK_NS) {
    if (mvk_await(&self->mail, open, RECORD_LOOK_NS))
      return (MvkRecord *)(uintptr_t)__atomic_load_n(&self->mail,
                                                     __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&g_record_first, __ATOMIC_RELAXED))
      break;
  }
  uint64_t mail = open;
  if (__atomic_compare_exchange_n(&self->mail, &mail, 0, false,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return nullptr;
  return (MvkRecord *)(uintptr_t)mail;
}

/* Records one and returns what the same recorder goes on with. */
static MvkRecord *run_record(MvkRecorder *self, MvkRecord *r)
{
  MvkConnection *c = r->conn;
  record_stream(c, r->entry, &r->info, &r->view, self->arena, ARENA_SIZE,
                r->flags);

  uint64_t open = 0;
  if (r->flags & MVK_RECORD_MORE_BIT) {
    open = ++self->turn * 2 + 1;
    __atomic_store_n(&self->mail, open, __ATOMIC_RELEASE);
    r->entry->recorder = self;
    r->entry->turn = open;
  }
  MvkRecord *follow = __atomic_exchange_n(&r->follow, RECORD_CLOSED,
                                          __ATOMIC_ACQ_REL);
  if (follow)
    __atomic_store_n(&self->mail, 0, __ATOMIC_RELAXED);
  if (r->reader)
    __atomic_store_n(r->reader, 0, __ATOMIC_RELEASE);

  pthread_mutex_lock(&c->record_lock);
  __atomic_store_n(&r->done, 1, __ATOMIC_RELEASE);
  __atomic_sub_fetch(&c->records_pending, 1, __ATOMIC_RELEASE);
  if (c->record_waiters)
    pthread_cond_broadcast(&c->record_done);
  pthread_mutex_unlock(&c->record_lock);

  if (follow)
    return follow;
  return open ? next_segment(self, open) : nullptr;
}

static void *recorder_main(void *arg)
{
  MvkRecorder *self = arg;
  mime_set_thread_name("mime-vk-record");
  mvk_recorder_thread();
  for (;;) {
    MvkRecord *r = queued_record();
    while (r)
      r = run_record(self, r);
  }
  return nullptr;
}

static void start_recorders(void)
{
  long cpus = sysconf(_SC_NPROCESSORS_ONLN);
  long count = cpus > 4 ? MIME_MIN(cpus / 2, RECORDERS_MAX) : 2;
  for (long i = 0; i < count; i++) {
    pthread_t thread;
    MvkRecorder *self = &g_recorder[i];
    self->arena = malloc(ARENA_SIZE);
    if (!self->arena ||
        pthread_create(&thread, nullptr, recorder_main, self)) {
      free(self->arena);
      break;
    }
    pthread_detach(thread);
    g_recorders++;
  }
}

/* The recorder of the pool's last one goes on with r where it can. */
static bool record_follow(MvkRecord *last, MvkRecord *r)
{
  MvkRecord *none = nullptr;
  if (last && __atomic_compare_exchange_n(&last->follow, &none, r, false,
                                          __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return true;
  uint64_t open = r->entry->turn;
  return (r->flags & MVK_RECORD_CONTINUE_BIT) && r->entry->recorder &&
         __atomic_compare_exchange_n(&r->entry->recorder->mail, &open,
                                     (uint64_t)(uintptr_t)r, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

static void record_push(MvkRecord *r)
{
  pthread_mutex_lock(&g_record_lock);
  r->queued = nullptr;
  if (g_record_last)
    g_record_last->queued = r;
  else
    __atomic_store_n(&g_record_first, r, __ATOMIC_RELAXED);
  g_record_last = r;
  pthread_cond_signal(&g_record_work);
  pthread_mutex_unlock(&g_record_lock);
}

/* waits for and releases all queued recordings. */
static void drain_records(MvkConnection *c)
{
  while (c->records) {
    MvkRecord *r = c->records;
    wait_record(c, r);
    c->records = r->next;
    record_recycle(c, r);
  }
}

/* Whether a call can take away something a recording still needs. */
static bool ends_recordings(uint32_t op)
{
    switch (op) {
    case MVK_OP_RESET_COMMAND_BUFFER:
    case MVK_OP_RESET_COMMAND_POOL:
    case MVK_OP_ALLOCATE_COMMAND_BUFFERS:
    case MVK_OP_FREE_COMMAND_BUFFERS:
    case MVK_OP_DESTROY_COMMAND_POOL:
    case MVK_OP_DESTROY_DEVICE:
    case MVK_OP_FREE_MEMORY:
    case MVK_OP_DESTROY_DESCRIPTOR_POOL:
    case MVK_OP_RESET_DESCRIPTOR_POOL:
    case MVK_OP_FREE_DESCRIPTOR_SETS:
    case MVK_OP_DESTROY_EVENT:
    case MVK_OP_vkTrimCommandPool:
    case MVK_OP_vkDestroyPipeline:
    case MVK_OP_vkDestroyPipelineLayout:
    case MVK_OP_vkDestroyBuffer:
    case MVK_OP_vkDestroyImage:
    case MVK_OP_vkDestroyImageView:
    case MVK_OP_vkDestroyBufferView:
    case MVK_OP_vkDestroySampler:
    case MVK_OP_vkDestroyDescriptorSetLayout:
    case MVK_OP_vkDestroyQueryPool:
    case MVK_OP_vkDestroyFramebuffer:
    case MVK_OP_vkDestroyRenderPass:
    case MVK_OP_vkDestroyShaderEXT:
    case MVK_OP_vkDestroyAccelerationStructureKHR:
    case MVK_OP_vkDestroyIndirectCommandsLayoutEXT:
        return true;
    default:
        return false;
    }
}

static bool records_waited_for(MvkCall *call, uint32_t op)
{
    MvkConnection *c = call->conn;
    switch (op) {
    case MVK_OP_RESET_COMMAND_BUFFER: {
        MvkDecoder peek = call->in;
        VkCommandBuffer buf = (VkCommandBuffer)(uintptr_t)mvk_get_handle(&peek, 1);
        MvkBufferPool *entry = pool_of(c, buf);
        VkCommandPool pool = entry ? entry->pool : VK_NULL_HANDLE;
        if (!pool)
            return true;
        for (MvkRecord *r = c->records; r; r = r->next)
            if (r->entry->pool == pool)
                return true;
        return false;
    }
    case MVK_OP_RESET_COMMAND_POOL: {
        MvkDecoder peek = call->in;
        VkCommandPool pool = (VkCommandPool)mvk_get_handle(&peek, 0);
        if (!pool)
            return true;
        for (MvkRecord *r = c->records; r; r = r->next)
            if (r->entry->pool == pool)
                return true;
        return false;
    }
    default:
        return ends_recordings(op);
    }
}

/* detects secondary command buffer execution, which requires prior recording. */
static bool executes_others(const uint8_t *stream, size_t size)
{
    for (size_t at = 0; at + sizeof(MvkStreamCommand) <= size;) {
        MvkStreamCommand h;
        memcpy(&h, stream + at, sizeof(h));
        if (h.size < sizeof(h) || (h.size & 7) || h.size > size - at)
            return false;
        if (h.op == MVK_OP_vkCmdExecuteCommands)
            return true;
        at += h.size;
    }
    return false;
}

static MvkRecord *record_alloc(MvkConnection *c)
{
  MvkRecord *rec = c->record_free;
  if (!rec) {
    pthread_once(&g_record_init, start_recorders);
    return g_recorders ? calloc(1, sizeof(*rec)) : nullptr;
  }
  c->record_free = rec->next;
  c->record_free_count--;
  return rec;
}

/* Snapshot the chunk boundaries before handing the stream to a worker. */
static bool stream_view(MvkConnection *c, MvkStreamView *view,
                        uint64_t pa, size_t remaining)
{
  view->count = 0;
  while (remaining) {
    if (!pa || view->count == sizeof(view->parts) / sizeof(*view->parts))
      return false;
    MvkStreamChunk *chunk = mime_vm_phys(c->vm, pa, MVK_STREAM_CHUNK);
    if (!chunk)
      return false;
    MvkStreamChunk head = *chunk;
    if ((head.flags & MVK_CHUNK_SPANNED) || !head.used ||
        head.used > MVK_STREAM_CHUNK - sizeof(head) || head.used > remaining)
      return false;
    view->parts[view->count++] = (MvkStreamPart){
      (const uint8_t *)(chunk + 1), head.used
    };
    remaining -= head.used;
    pa = head.next_pa;
  }
  return true;
}

/* A command with many copy regions can span chunks. */
static bool stream_copy(MvkConnection *c, MvkStreamView *view,
                        uint64_t pa, size_t total, MvkRecord *rec)
{
  uint8_t **data = rec ? &rec->stream : &c->record_scratch;
  size_t *cap = rec ? &rec->stream_cap : &c->record_scratch_cap;
  if (*cap < total) {
    size_t need = total < MVK_STREAM_CHUNK ? MVK_STREAM_CHUNK : total;
    uint8_t *p = realloc(*data, need);
    if (!p)
      return false;
    *data = p;
    *cap = need;
  }

  size_t at = 0;
  while (at < total) {
    MvkStreamChunk *chunk = pa ? mime_vm_phys(c->vm, pa, MVK_STREAM_CHUNK)
                               : nullptr;
    if (!chunk)
      return false;
    MvkStreamChunk head = *chunk;
    if (!head.used || head.used > MVK_STREAM_CHUNK - sizeof(head) ||
        head.used > total - at)
      return false;
    memcpy(*data + at, chunk + 1, head.used);
    at += head.used;
    pa = head.next_pa;
  }
  view->count = 1;
  view->parts[0] = (MvkStreamPart){*data, total};
  return true;
}

static void record(MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkDecoder *d = &call->in;
  VkCommandBuffer buffer = (VkCommandBuffer)(uintptr_t)mvk_get_handle(d, 1);
  VkCommandBufferBeginInfo info;
  mvk_get_VkCommandBufferBeginInfo(d, &info);
  info.flags &= ~VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  info.flags |= MVK_BEGIN_UNTIMED;
  uint64_t pa = mvk_get_u64(d);
  uint64_t bytes = mvk_get_u64(d);
  bool parallel = (bytes & MVK_RECORD_PARALLEL_BIT) != 0;
  uint64_t flags = bytes & MVK_RECORD_SEGMENTS;
  uint64_t total = bytes & ~(MVK_RECORD_PARALLEL_BIT | MVK_RECORD_SEGMENTS);
  if (d->error || !buffer || !c->device || total > MVK_STREAM_MAX)
    return;
  if (c->records && !__atomic_load_n(&c->records_pending, __ATOMIC_ACQUIRE))
    drain_records(c);

  MvkBufferPool *entry = pool_of(c, buffer);
  if (!entry)
    return;
  VkCommandPool pool = entry->pool;
  if (!(flags & MVK_RECORD_CONTINUE_BIT)) {
    mvk_submit_wait(c, entry->secondary ? ~0ull : entry->submitted);
    mvk_split_release(c, entry);
    entry->bytes = 0;
    entry->recorder = nullptr;
    entry->aside = false;
  }
  entry->bytes += total;
  if (!(flags & MVK_RECORD_MORE_BIT))
    entry->last_bytes = entry->bytes;
  MvkRecord *rec = nullptr;
  /* Consecutive segments from a single recorder share a command pool.
   * Handing each to a separate worker only adds waits. */
  bool aside = entry->aside ||
    (total >= RECORD_ASIDE_MIN &&
     (parallel || (!flags && call->record_follows)));
  if (pool && aside && !info.pInheritanceInfo &&
      !mvk_split_active(c, entry) && !call->submit_follows)
    rec = record_alloc(c);

  /* A busy slot belongs to an earlier stream. Copy instead of waiting. */
  uint64_t serial = call->header.serial;
  volatile uint64_t *slot = &c->header->reading[serial % MVK_STREAM_READERS];
  bool can_share = !rec || (c->header->reader_slots == MVK_STREAM_READERS &&
                           !__atomic_load_n(slot, __ATOMIC_ACQUIRE));
  MvkStreamView local;
  MvkStreamView *view = rec ? &rec->view : &local;
  bool direct = can_share && stream_view(c, view, pa, total);
  if (!direct && !stream_copy(c, view, pa, total, rec)) {
    if (rec)
      record_recycle(c, rec);
    d->error = 1;
    return;
  }

  MvkRecord *last = nullptr;
  for (MvkRecord *r = c->records; r && !last; r = r->next)
    if (r->entry->pool == pool)
      last = r;
  bool executes = false;
  if (c->secondary_count && (rec || c->records)) {
    for (uint32_t i = 0; i < view->count && !executes; i++)
      executes = executes_others(view->parts[i].data, view->parts[i].size);
  }
  if (!rec || executes) {
    if (executes)
      drain_records(c);
    else if (last)
      wait_record(c, last);
    /* the host is behind with a stream that comes in segments. */
    if (mvk_split_active(c, entry) ||
        (flags == MVK_RECORD_MORE_BIT && !parallel &&
         (!entry->last_bytes || entry->last_bytes > SPLIT_MIN) &&
         mvk_split_begin(c, entry, &info))) {
      mvk_split_segment(c, entry, view, direct ? slot : nullptr, serial,
                        flags, call->more);
      return;
    }
    record_stream(c, entry, &info, view, d->arena + d->arena_used,
                  d->arena_size - d->arena_used, flags);
    if (rec)
      record_recycle(c, rec);
    return;
  }

  entry->aside = true;
  rec->follow = nullptr;
  rec->conn = c;
  rec->entry = entry;
  rec->flags = flags;
  rec->info = info;
  rec->info.pNext = nullptr;
  rec->done = 0;
  rec->reader = direct ? slot : nullptr;
  if (direct)
    __atomic_store_n(slot, serial, __ATOMIC_RELEASE);
  rec->next = c->records;
  c->records = rec;
  pthread_mutex_lock(&c->record_lock);
  __atomic_add_fetch(&c->records_pending, 1, __ATOMIC_RELEASE);
  pthread_mutex_unlock(&c->record_lock);
  if (!record_follow(last, rec))
    record_push(rec);
}

static void reset_command_buffer(MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkDecoder *d = &call->in;
  VkCommandBuffer buffer = (VkCommandBuffer)(uintptr_t)mvk_get_handle(d, 1);
  uint32_t flags = mvk_get_u32(d);
  if (d->error || !buffer)
    return;

  MvkBufferPool *entry = pool_of(c, buffer);
  if (entry) {
    mvk_submit_wait(c, entry->secondary ? ~0ull : entry->submitted);
    mvk_split_release(c, entry);
    entry->status = (MvkStreamStatus){};
  }
  call->fn->vkResetCommandBuffer(buffer, flags);
}

static void reset_command_pool(MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkDecoder *d = &call->in;
  VkCommandPool pool = (VkCommandPool)mvk_get_handle(d, 0);
  uint32_t flags = mvk_get_u32(d);
  if (d->error || !c->device || !pool)
    return;

  for (size_t i = 0; i < c->buffer_pool_size; i++) {
    MvkBufferPool *entry = &c->buffer_pools[i];
    if (entry->buffer && entry->pool == pool) {
      mvk_submit_wait(c, entry->secondary ? ~0ull : entry->submitted);
      mvk_split_release(c, entry);
      entry->status = (MvkStreamStatus){};
    }
  }
  call->fn->vkResetCommandPool(c->device, pool, flags);
}

static void destroy_command_pool(MvkCall *call)
{
    MvkDecoder *d = &call->in;
    uint64_t id = mvk_get_u64(d);
    VkCommandPool pool = (VkCommandPool)lookup(call->conn, id);
    if (call->conn->device && pool) {
        forget_pool(call->conn, pool);
        call->fn->vkDestroyCommandPool(call->conn->device, pool, nullptr);
        mvk_forget(call->conn, (uint64_t)pool);
    }
    bind(call->conn, id, 0);
}

/* ------------------------------------------------------------------ queues and synchronization. */

static void mvk_mirror_signal(MvkConnection *c, VkSemaphore semaphore, uint64_t value);

static void arm_timeline_signals(
  MvkConnection *c,
  VkQueue queue,
  const void *pnext,
  uint32_t count,
  const VkSemaphore *semaphores
)
{
  if (!c->watching || !count || !semaphores)
    return;

  const VkTimelineSemaphoreSubmitInfo *ts = nullptr;
  for (const VkBaseInStructure *s = pnext; s; s = s->pNext) {
    if (s->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) {
      ts = (const VkTimelineSemaphoreSubmitInfo *)s;
      break;
    }
  }
  if (!ts || !ts->signalSemaphoreValueCount || !ts->pSignalSemaphoreValues)
    return;

  uint32_t n = count < ts->signalSemaphoreValueCount
    ? count
    : ts->signalSemaphoreValueCount;
  for (uint32_t i = 0; i < n; i++) {
    if (semaphores[i] && ts->pSignalSemaphoreValues[i])
      mvk_mirror_arm(c, queue, semaphores[i], ts->pSignalSemaphoreValues[i]);
  }
}

void mvk_submit_run(MvkConnection *c, const MvkSubmit *submit)
{
  bool second = submit->op == MVK_OP_QUEUE_SUBMIT2;
  const VkSubmitInfo *infos = submit->submits;
  const VkSubmitInfo2 *infos2 = submit->submits;
  pthread_mutex_lock(&c->queue_lock);
  VkResult result = second
    ? c->fn.vkQueueSubmit2(submit->queue, submit->count, infos2, submit->fence)
    : c->fn.vkQueueSubmit(submit->queue, submit->count, infos, submit->fence);
  pthread_mutex_unlock(&c->queue_lock);
  mvk_check(nullptr, result, second ? "vkQueueSubmit2" : "vkQueueSubmit");
  mvk_device_lost(c, result);
  if (result != VK_SUCCESS || !c->watching)
    return;

  for (uint32_t i = 0; i < submit->count; i++) {
    if (!second) {
      arm_timeline_signals(c, submit->queue, infos[i].pNext,
                           infos[i].signalSemaphoreCount,
                           infos[i].pSignalSemaphores);
      continue;
    }
    for (uint32_t j = 0; j < infos2[i].signalSemaphoreInfoCount; j++) {
      const VkSemaphoreSubmitInfo *si = &infos2[i].pSignalSemaphoreInfos[j];
      if (si->semaphore && si->value)
        mvk_mirror_arm(c, submit->queue, si->semaphore, si->value);
    }
  }
}

static bool decode_submit(MvkDecoder *d, uint32_t op, MvkSubmit *submit)
{
  *submit = (MvkSubmit){.op = op};
  submit->queue = (VkQueue)(uintptr_t)mvk_get_handle(d, 1);
  submit->count = mvk_get_u32(d);
  size_t size = op == MVK_OP_QUEUE_SUBMIT2 ? sizeof(VkSubmitInfo2)
                                           : sizeof(VkSubmitInfo);
  submit->submits = mvk_alloc(d, size * MIME_MAX(submit->count, 1u));
  for (uint32_t i = 0; i < submit->count && !d->error; i++) {
    if (op == MVK_OP_QUEUE_SUBMIT2)
      mvk_get_VkSubmitInfo2(d, &((VkSubmitInfo2 *)submit->submits)[i]);
    else
      mvk_get_VkSubmitInfo(d, &((VkSubmitInfo *)submit->submits)[i]);
  }
  submit->fence = (VkFence)mvk_get_handle(d, 0);
  return !d->error && submit->queue;
}

/* Waits for the recording of a command buffer and keeps its ticket. */
static void submit_buffer(MvkConnection *c, VkCommandBuffer buffer,
                          uint64_t ticket)
{
  for (MvkRecord *r = c->records; r; r = r->next) {
    if (r->entry->buffer == buffer) {
      if (!__atomic_load_n(&r->done, __ATOMIC_ACQUIRE))
        wait_record(c, r);
      break;
    }
  }
  if (!ticket)
    return;
  MvkBufferPool *entry = pool_of(c, buffer);
  if (entry)
    entry->submitted = ticket;
}

static void submit_buffers(MvkConnection *c, const MvkSubmit *submit,
                           uint64_t ticket)
{
  if (!ticket && !c->records)
    return;
  for (uint32_t i = 0; i < submit->count; i++) {
    if (submit->op == MVK_OP_QUEUE_SUBMIT2) {
      const VkSubmitInfo2 *info = &((const VkSubmitInfo2 *)submit->submits)[i];
      for (uint32_t j = 0; j < info->commandBufferInfoCount; j++)
        submit_buffer(c, info->pCommandBufferInfos[j].commandBuffer, ticket);
    }
    else {
      const VkSubmitInfo *info = &((const VkSubmitInfo *)submit->submits)[i];
      for (uint32_t j = 0;
           info->pCommandBuffers && j < info->commandBufferCount; j++)
        submit_buffer(c, info->pCommandBuffers[j], ticket);
    }
  }
  if (c->records && !__atomic_load_n(&c->records_pending, __ATOMIC_ACQUIRE))
    drain_records(c);
}

static void queue_submit(MvkCall *call)
{
  MvkConnection *c = call->conn;
  uint32_t op = call->header.op;
  MvkDecoder aside;
  MvkSubmit *submit = mvk_submit_room(call, &aside);
  if (submit && decode_submit(&aside, op, submit)) {
    submit_buffers(c, submit, mvk_submit_ticket(c));
    mvk_submit_send(c);
    return;
  }

  MvkSubmit here;
  if (!decode_submit(&call->in, op, &here))
    return;
  submit_buffers(c, &here, 0);
  mvk_submit_wait(c, ~0ull);
  mvk_submit_run(c, &here);
}

static void reply_result(MvkCall *call, VkResult result)
{
    MvkEncoder *e = mvk_reply_begin(call);
    mvk_put_u32(e, (uint32_t)result);
    mvk_reply_end(call);
}

static void queue_bind_sparse(MvkCall *call)
{
    MvkDecoder *d = &call->in;
    VkQueue queue = (VkQueue)(uintptr_t)mvk_get_handle(d, 1);
    uint32_t count = mvk_get_u32(d);
    VkBindSparseInfo *infos = mvk_alloc(d, sizeof(VkBindSparseInfo) * (count ? count : 1));
    for (uint32_t i = 0; infos && i < count; i++)
        mvk_get_VkBindSparseInfo(d, &infos[i]);
    VkFence fence = (VkFence)mvk_get_handle(d, 0);
    if (!d->error && infos && queue) {
        pthread_mutex_lock(&call->conn->queue_lock);
        VkResult result = call->fn->vkQueueBindSparse(queue, count, infos, fence);
        pthread_mutex_unlock(&call->conn->queue_lock);
        if (result == VK_SUCCESS && call->conn->watching) {
          for (uint32_t i = 0; i < count; i++) {
            arm_timeline_signals(
              call->conn,
              queue,
              infos[i].pNext,
              infos[i].signalSemaphoreCount,
              infos[i].pSignalSemaphores
            );
          }
        }
        mvk_check(call, result, "vkQueueBindSparse");
    }
}

/* idle waits take the presents sent before them in too. */
static void queue_wait_idle(MvkCall *call)
{
    VkQueue queue = (VkQueue)(uintptr_t)mvk_get_handle(&call->in, 1);
    mvk_wsi_drain(call->conn);
    VkResult result = VK_ERROR_DEVICE_LOST;
    if (queue && !__atomic_load_n(&call->conn->device_lost, __ATOMIC_ACQUIRE)) {
        pthread_mutex_lock(&call->conn->queue_lock);
        result = call->fn->vkQueueWaitIdle(queue);
        pthread_mutex_unlock(&call->conn->queue_lock);
        mvk_device_lost(call->conn, result);
    }
    reply_result(call, result);
}

static void device_wait_idle(MvkCall *call)
{
    MvkConnection *c = call->conn;
    mvk_wsi_drain(c);
    VkResult result = VK_ERROR_DEVICE_LOST;
    if (c->device && !__atomic_load_n(&c->device_lost, __ATOMIC_ACQUIRE)) {
        pthread_mutex_lock(&c->queue_lock);
        result = call->fn->vkDeviceWaitIdle(c->device);
        pthread_mutex_unlock(&c->queue_lock);
        mvk_device_lost(c, result);
    }
    reply_result(call, result);
}

static void create_object(MvkCall *call, int op)
{
    MvkConnection *c = call->conn;
    MvkDecoder *d = &call->in;
    uint64_t id = mvk_get_u64(d);
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    uint64_t handle = 0;
    if (op == MVK_OP_CREATE_FENCE) {
        VkFenceCreateInfo info;
        mvk_get_VkFenceCreateInfo(d, &info);
        if (!d->error && c->device)
            result = c->fn.vkCreateFence(c->device, &info, nullptr, (VkFence *)&handle);
    } else if (op == MVK_OP_CREATE_SEMAPHORE) {
        VkSemaphoreCreateInfo info;
        mvk_get_VkSemaphoreCreateInfo(d, &info);
        if (!d->error && c->device)
            result = c->fn.vkCreateSemaphore(c->device, &info, nullptr, (VkSemaphore *)&handle);
    } else if (op == MVK_OP_CREATE_EVENT) {
        VkEventCreateInfo info;
        mvk_get_VkEventCreateInfo(d, &info);
        if (!d->error && c->device)
            result = c->fn.vkCreateEvent(c->device, &info, nullptr, (VkEvent *)&handle);
    } else if (op == MVK_OP_CREATE_DESCRIPTOR_POOL) {
        VkDescriptorPoolCreateInfo info;
        mvk_get_VkDescriptorPoolCreateInfo(d, &info);
        if (!d->error && c->device)
            result = c->fn.vkCreateDescriptorPool(c->device, &info, nullptr, (VkDescriptorPool *)&handle);
    }
    if (result == VK_SUCCESS) {
        bind(c, id, handle);
        mvk_track(c, handle, op == MVK_OP_CREATE_FENCE       ? MVK_KIND_VkFence
                             : op == MVK_OP_CREATE_SEMAPHORE ? MVK_KIND_VkSemaphore
                             : op == MVK_OP_CREATE_EVENT     ? MVK_KIND_VkEvent
                                                             : MVK_KIND_VkDescriptorPool);
    }
    mvk_check(call, result, "creating a synchronization object");
}

static void destroy_object(MvkCall *call, int op)
{
    MvkConnection *c = call->conn;
    uint64_t id = mvk_get_u64(&call->in);
    uint64_t handle = lookup(c, id);
    if (handle && c->device) {
        if (op == MVK_OP_DESTROY_FENCE)
            c->fn.vkDestroyFence(c->device, (VkFence)handle, nullptr);
        else if (op == MVK_OP_DESTROY_SEMAPHORE) {
            mvk_unwatch(c, (VkSemaphore)handle);
            c->fn.vkDestroySemaphore(c->device, (VkSemaphore)handle, nullptr);
        }
        else if (op == MVK_OP_DESTROY_EVENT)
            c->fn.vkDestroyEvent(c->device, (VkEvent)handle, nullptr);
        else if (op == MVK_OP_DESTROY_DESCRIPTOR_POOL)
            c->fn.vkDestroyDescriptorPool(c->device, (VkDescriptorPool)handle, nullptr);
        mvk_forget(c, handle);
    }
    bind(c, id, 0);
}

static void wait_fences(MvkCall *call)
{
    MvkDecoder *d = &call->in;
    uint32_t n = mvk_get_u32(d);
    VkFence *fences = mvk_alloc(d, sizeof(VkFence) * (n ? n : 1));
    for (uint32_t i = 0; i < n; i++)
        fences[i] = (VkFence)mvk_get_handle(d, 0);
    uint32_t all = mvk_get_u32(d);
    uint64_t timeout = mvk_get_u64(d);
    VkResult r = d->error || !call->conn->device ||
                 __atomic_load_n(&call->conn->device_lost, __ATOMIC_ACQUIRE)
                     ? VK_ERROR_DEVICE_LOST
                     : call->fn->vkWaitForFences(call->conn->device, n, fences, all, timeout);
    mvk_device_lost(call->conn, r);
    reply_result(call, r);
}

static void fence_status(MvkCall *call)
{
    VkFence fence = (VkFence)mvk_get_handle(&call->in, 0);
    VkResult r = call->conn->device && !__atomic_load_n(&call->conn->device_lost, __ATOMIC_ACQUIRE)
                     ? call->fn->vkGetFenceStatus(call->conn->device, fence)
                     : VK_ERROR_DEVICE_LOST;
    mvk_device_lost(call->conn, r);
    reply_result(call, r);
}

static void reset_fences(MvkCall *call)
{
    MvkDecoder *d = &call->in;
    uint32_t n = mvk_get_u32(d);
    VkFence *fences = mvk_alloc(d, sizeof(VkFence) * (n ? n : 1));
    for (uint32_t i = 0; i < n; i++)
        fences[i] = (VkFence)mvk_get_handle(d, 0);
    if (!d->error && call->conn->device)
        call->fn->vkResetFences(call->conn->device, n, fences);
}

static void mvk_mirrors_refresh_wait(MvkConnection *c,
                                     const VkSemaphoreWaitInfo *info);

static void wait_semaphores(MvkCall *call)
{
    MvkDecoder *d = &call->in;
    VkSemaphoreWaitInfo info;
    mvk_get_VkSemaphoreWaitInfo(d, &info);
    uint64_t timeout = mvk_get_u64(d);
    VkResult r = d->error || !call->conn->device ||
                 __atomic_load_n(&call->conn->device_lost, __ATOMIC_ACQUIRE)
                     ? VK_ERROR_DEVICE_LOST
                     : call->fn->vkWaitSemaphores(call->conn->device, &info, timeout);
    mvk_device_lost(call->conn, r);
    if (r == VK_SUCCESS && call->conn->watching)
        mvk_mirrors_refresh_wait(call->conn, &info);
    reply_result(call, r);
}

static void device_timestamp(MvkCall *call)
{
    MvkConnection *c = call->conn;
    uint64_t ticks = 0;
    VkResult r = VK_ERROR_FEATURE_NOT_PRESENT;
    if (c->device && c->calibrated_timestamps) {
        VkCalibratedTimestampInfoKHR info = {
            VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR,
            nullptr,
            VK_TIME_DOMAIN_DEVICE_KHR
        };
        uint64_t deviation = 0;
        r = c->calibrated_timestamps(c->device, 1, &info, &ticks, &deviation);
    }
    MvkEncoder *e = mvk_reply_begin(call);
    mvk_put_u32(e, (uint32_t)r);
    mvk_put_u64(e, ticks);
    mvk_reply_end(call);
}

static bool retry_poll(MvkConnection *c, VkSemaphore semaphore,
                       uint64_t target, uint64_t now);

static void semaphore_value(MvkCall *call)
{
  VkSemaphore semaphore = (VkSemaphore)mvk_get_handle(&call->in, 0);
  VkDevice device = call->conn->device;
  uint64_t target = call->in.p < call->in.end ? mvk_get_u64(&call->in) : 0;
  uint64_t value = 0;
  VkResult result = VK_ERROR_DEVICE_LOST;
  if (!call->in.error && device && semaphore &&
      !__atomic_load_n(&call->conn->device_lost, __ATOMIC_ACQUIRE) &&
      call->fn->vkGetSemaphoreCounterValue) {
    result = call->fn->vkGetSemaphoreCounterValue(device, semaphore, &value);
    mvk_device_lost(call->conn, result);
    /* A short submission can finish before the timeline watcher wakes.
     * Only poll a call alone on the ring. */
    if (result == VK_SUCCESS && value < target) {
      MvkHeader *h = call->conn->header;
      /* The published read position can trail several calls. */
      uint64_t end = call->ring_end;
      uint64_t now = mime_now_ns();
      bool retry = retry_poll(call->conn, semaphore, target, now);
      uint64_t until = now + (retry ? 240000 : 32000);
      for (unsigned spin = 0;
           __atomic_load_n(&h->put, __ATOMIC_ACQUIRE) == end; spin++) {
        if ((spin & 3u) == 3u && mime_now_ns() >= until)
          break;
        for (int p = 0; p < 16; p++) {
#if defined(__x86_64__)
          __builtin_ia32_pause();
#else
          __asm__ volatile("yield");
#endif
        }
        if (__atomic_load_n(&h->put, __ATOMIC_ACQUIRE) != end)
          break;
        result = call->fn->vkGetSemaphoreCounterValue(
          device, semaphore, &value
        );
        if (result != VK_SUCCESS || value >= target)
          break;
      }
    }
  }

  MvkEncoder *e = mvk_reply_begin(call);
  mvk_put_u32(e, (uint32_t)result);
  mvk_put_u64(e, value);
  mvk_reply_end(call);
}

/* descriptor bytes pointed to by the guest union. */
static void get_descriptor(MvkCall *call)
{
    MvkDecoder *d = &call->in;
    VkDescriptorGetInfoEXT info = {VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT};
    info.type = (VkDescriptorType)mvk_get_u32(d);
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorImageInfo image = {};
    VkDescriptorAddressInfoEXT address = {VK_STRUCTURE_TYPE_DESCRIPTOR_ADDRESS_INFO_EXT};
    if (info.type == VK_DESCRIPTOR_TYPE_SAMPLER) {
        sampler = (VkSampler)mvk_get_handle(d, 0);
        info.data.pSampler = &sampler;
    } else if (info.type == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR ||
               info.type == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_NV) {
        info.data.accelerationStructure = mvk_get_u64(d);
    } else if (info.type <= VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT && mvk_get_u32(d)) {
        switch (info.type) {
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
            image.sampler = (VkSampler)mvk_get_handle(d, 0);
            image.imageView = (VkImageView)mvk_get_handle(d, 0);
            image.imageLayout = (VkImageLayout)mvk_get_u32(d);
            info.data.pSampledImage = &image;
            break;
        default:
            address.address = mvk_get_u64(d);
            address.range = mvk_get_u64(d);
            address.format = (VkFormat)mvk_get_u32(d);
            info.data.pUniformBuffer = &address;
            break;
        }
    }
    uint64_t size = mvk_get_u64(d);
    uint8_t bytes[256] = {};
    if (size > sizeof(bytes))
        size = sizeof(bytes);
    if (!d->error && call->conn->device && call->fn->vkGetDescriptorEXT)
        call->fn->vkGetDescriptorEXT(call->conn->device, &info, (size_t)size, bytes);
    MvkEncoder *e = mvk_reply_begin(call);
    mvk_put_bytes(e, bytes, (size_t)size);
    mvk_reply_end(call);
}

#define DESCRIPTOR_BYTES 256u

static void write_descriptors(MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkDecoder *d = &call->in;
  uint64_t pa = mvk_get_u64(d);
  bool sampler = mvk_get_u32(d) != 0;
  uint32_t n = mvk_get_u32(d);
  if (n > MVK_DESCRIPTOR_BATCH) {
    mvk_malformed(call, "descriptor writes");
    return;
  }

  VkSamplerCreateInfo *samplers = mvk_alloc(d, (n + 1) * sizeof(*samplers));
  VkResourceDescriptorInfoEXT *resources =
    mvk_alloc(d, (n + 1) * sizeof(*resources));
  VkHostAddressRangeEXT *out = mvk_alloc(d, (n + 1) * sizeof(*out));
  uint8_t *bytes = mvk_alloc(d, (n + 1) * DESCRIPTOR_BYTES);
  for (uint32_t i = 0; i < n && !d->error; i++) {
    uint64_t size = mvk_get_u64(d);
    if (size > DESCRIPTOR_BYTES)
      size = DESCRIPTOR_BYTES;
    out[i] = (VkHostAddressRangeEXT){bytes + i * DESCRIPTOR_BYTES, size};
    if (sampler)
      mvk_get_VkSamplerCreateInfo(d, &samplers[i]);
    else
      mvk_get_VkResourceDescriptorInfoEXT(d, &resources[i]);
  }

  VkResult result = VK_ERROR_INITIALIZATION_FAILED;
  if (!d->error && c->device && c->fn.vkWriteResourceDescriptorsEXT)
    result = sampler
      ? c->fn.vkWriteSamplerDescriptorsEXT(c->device, n, samplers, out)
      : c->fn.vkWriteResourceDescriptorsEXT(c->device, n, resources, out);
  if (call->header.reply == MVK_NO_REPLY) {
#ifdef __linux__
    for (uint32_t i = 0; i < n && result == VK_SUCCESS; i++) {
      mvk_vram_write(c, pa, out[i].address, out[i].size);
      pa += out[i].size;
    }
#endif
    mvk_check(call, result, "vkWriteResourceDescriptorsEXT");
    return;
  }

  MvkEncoder *e = mvk_reply_begin(call);
  mvk_put_u32(e, (uint32_t)result);
  for (uint32_t i = 0; i < n && result == VK_SUCCESS; i++)
    mvk_put_bytes(e, out[i].address, out[i].size);
  mvk_reply_end(call);
}

static void signal_semaphore(MvkCall *call)
{
    VkSemaphoreSignalInfo info;
    mvk_get_VkSemaphoreSignalInfo(&call->in, &info);
    if (!call->in.error && call->conn->device) {
      if (call->fn->vkSignalSemaphore(call->conn->device, &info) == VK_SUCCESS)
        mvk_mirror_signal(call->conn, info.semaphore, info.value);
    }
}

static void event_op(MvkCall *call, int op)
{
    VkEvent event = (VkEvent)mvk_get_handle(&call->in, 0);
    VkDevice device = call->conn->device;
    if (!device)
        return;
    if (op == MVK_OP_EVENT_STATUS)
        reply_result(call, call->fn->vkGetEventStatus(device, event));
    else if (op == MVK_OP_SET_EVENT)
        call->fn->vkSetEvent(device, event);
    else
        call->fn->vkResetEvent(device, event);
}

/* ------------------------------------------------------------------ descriptors and queries. */

static void allocate_descriptor_sets(MvkCall *call)
{
    MvkConnection *c = call->conn;
    MvkDecoder *d = &call->in;
    VkDescriptorSetAllocateInfo info;
    mvk_get_VkDescriptorSetAllocateInfo(d, &info);
    uint32_t n = info.descriptorSetCount;
    uint64_t *ids = mvk_alloc(d, sizeof(uint64_t) * (n ? n : 1));
    for (uint32_t i = 0; i < n; i++)
        ids[i] = mvk_get_u64(d);
    VkDescriptorSet *sets = mvk_alloc(d, sizeof(VkDescriptorSet) * (n ? n : 1));
    VkResult result = d->error || !c->device ? VK_ERROR_INITIALIZATION_FAILED
                                             : c->fn.vkAllocateDescriptorSets(c->device, &info, sets);
    if (result == VK_SUCCESS)
        for (uint32_t i = 0; i < n; i++)
            bind(c, ids[i], (uint64_t)sets[i]);
    /* the guest does not wait for an allocation its count of the pool has room for. */
    if (call->header.reply == MVK_NO_REPLY)
        mvk_check(call, result, "vkAllocateDescriptorSets");
    else
        reply_result(call, result);
}

static void free_descriptor_sets(MvkCall *call)
{
    MvkConnection *c = call->conn;
    MvkDecoder *d = &call->in;
    VkDescriptorPool pool = (VkDescriptorPool)mvk_get_handle(d, 0);
    uint32_t n = mvk_get_u32(d);
    VkDescriptorSet *sets = mvk_alloc(d, sizeof(VkDescriptorSet) * (n ? n : 1));
    for (uint32_t i = 0; i < n; i++) {
        uint64_t id = mvk_get_u64(d);
        sets[i] = (VkDescriptorSet)lookup(c, id);
        bind(c, id, 0);
    }
    if (!d->error && c->device)
        c->fn.vkFreeDescriptorSets(c->device, pool, n, sets);
}

static void reset_descriptor_pool(MvkCall *call)
{
    MvkDecoder *d = &call->in;
    VkDescriptorPool pool = (VkDescriptorPool)mvk_get_handle(d, 0);
    if (call->conn->device)
        call->fn->vkResetDescriptorPool(call->conn->device, pool, 0);
}

static void query_pool_results(MvkCall *call)
{
    MvkDecoder *d = &call->in;
    VkQueryPool pool = (VkQueryPool)mvk_get_handle(d, 0);
    uint32_t first = mvk_get_u32(d), count = mvk_get_u32(d);
    uint64_t size = mvk_get_u64(d), stride = mvk_get_u64(d);
    uint32_t flags = mvk_get_u32(d);
    MvkEncoder *e = mvk_reply_begin(call);
    /* Leave room for the result and the aligned blob length. */
    uint64_t available = (uint64_t)(e->end - e->p);
    void *data = available >= 16 && size <= available - 16
                   ? mvk_alloc(d, size) : nullptr;
    VkResult result = data && call->conn->device
                          ? call->fn->vkGetQueryPoolResults(call->conn->device, pool, first, count, size, data, stride, flags)
                          : VK_ERROR_OUT_OF_HOST_MEMORY;
    mvk_put_u32(e, (uint32_t)result);
    mvk_put_blob(e, data, data ? size : 0);
    mvk_reply_end(call);
}

/* ------------------------------------------------------------------ pipelines and shaders created aside. */

/*
 * pipeline compilation takes milliseconds; shader creation takes 1 to 2 ms each. executing them in ring order
 * delayed a browser first frame by 70 ms across dozens of shaders. decode on the connection thread so handle
 * lookups stay ordered, then run driver calls in a worker pool. bind ids on completion; lookups wait only for
 * the needed creation. an object that earlier creations may use is destroyed
 * once they are done.
 */
typedef struct MvkJob {
    struct MvkJob *next, *prev; /* connection list in call order. */
    struct MvkJob *queued; /* worker pool list. */
    MvkConnection *conn;
    uint64_t serial;
    uint32_t op;
    VkDevice device;
    VkPipelineCache cache;
    uint32_t count;
    void *infos;
    uint64_t *ids;
    VkPipeline *pipelines; /* shader handles from one creation, all the same size. */
    MvkD12HostStage *d12_stages;
    uint32_t d12_stage_count;
    bool libraries; /* linked pipeline libraries must survive until creation finishes. */
    VkResult result;
    volatile int done;
    int users;    /* recording waiters, updated under job_lock; the last waiter frees it. */
    bool retired; /* finished and unlinked; the last user frees it. */
    uint8_t *memory; /* copied call followed by its decoding arena. */
} MvkJob;

static pthread_mutex_t g_pool_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_pool_work = PTHREAD_COND_INITIALIZER;
static MvkJob *g_pool_first, *g_pool_last;
static uint32_t g_pool_threads;

/* tells the guest which creations are finished, under job_lock. */
static void show_building(MvkConnection *c)
{
    MvkJob *job = c->jobs;
    while (job && __atomic_load_n(&job->done, __ATOMIC_ACQUIRE))
        job = job->next;
    __atomic_store_n(&c->header->building, job ? job->serial : 0, __ATOMIC_RELEASE);
}

static void add_job(MvkConnection *c, MvkJob *job, uint64_t serial)
{
    job->serial = serial;
    pthread_mutex_lock(&c->job_lock);
    job->prev = c->last_job;
    if (c->last_job)
        c->last_job->next = job;
    else
        __atomic_store_n(&c->jobs, job, __ATOMIC_RELEASE);
    c->last_job = job;
    show_building(c);
    pthread_mutex_unlock(&c->job_lock);
}

/* runs creation on a worker, or on a caller that needs the result before a worker starts. */
static void run_job(MvkJob *job)
{
    const MvkDispatch *fn = &job->conn->fn;
    if (job->op == MVK_OP_vkCreateShadersEXT)
        job->result = fn->vkCreateShadersEXT(job->device, job->count, job->infos, nullptr, (VkShaderEXT *)job->pipelines);
    else if (job->op == MVK_OP_vkCreateGraphicsPipelines)
        job->result = fn->vkCreateGraphicsPipelines(job->device, job->cache, job->count, job->infos, nullptr,
                                                    job->pipelines);
    else if (job->op == MVK_OP_D12_CREATE_GRAPHICS_PIPELINE)
        job->result = mvk_d12pipe_graphics(job->conn, job->device, job->cache, job->infos, job->d12_stage_count,
                                           job->d12_stages, job->ids[0], job->pipelines);
    else if (job->op == MVK_OP_D12_CREATE_COMPUTE_PIPELINE)
        job->result = mvk_d12pipe_compute(job->conn, job->device, job->cache, job->infos, job->d12_stages,
                                          job->pipelines);
    else
        job->result = fn->vkCreateComputePipelines(job->device, job->cache, job->count, job->infos, nullptr,
                                                   job->pipelines);
    MvkConnection *c = job->conn;
    pthread_mutex_lock(&c->job_lock);
    __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&c->jobs_finished, 1, __ATOMIC_RELEASE);
    if (job->result != VK_SUCCESS && c->header->build_failed < job->serial)
        __atomic_store_n(&c->header->build_failed, job->serial, __ATOMIC_RELEASE);
    show_building(c);
    pthread_cond_broadcast(&c->job_done);
    pthread_mutex_unlock(&c->job_lock);
}

/* claims an unstarted creation for the waiting caller. */
static bool take_job(MvkJob *job)
{
    bool found = false;
    pthread_mutex_lock(&g_pool_lock);
    MvkJob *previous = nullptr;
    for (MvkJob *j = g_pool_first; j; previous = j, j = j->queued) {
        if (j != job)
            continue;
        if (previous)
            previous->queued = j->queued;
        else
            g_pool_first = j->queued;
        if (g_pool_last == j)
            g_pool_last = previous;
        found = true;
        break;
    }
    pthread_mutex_unlock(&g_pool_lock);
    return found;
}

static void *pool_main(void *arg)
{
    (void)arg;
    mime_set_thread_name("mime-pipelines");
#ifndef __APPLE__
    setpriority(PRIO_PROCESS, 0, 2);
#endif
    for (;;) {
        pthread_mutex_lock(&g_pool_lock);
        while (!g_pool_first)
            pthread_cond_wait(&g_pool_work, &g_pool_lock);
        MvkJob *job = g_pool_first;
        g_pool_first = job->queued;
        if (!g_pool_first)
            g_pool_last = nullptr;
        pthread_mutex_unlock(&g_pool_lock);
        run_job(job);
    }
    return nullptr;
}

static void pool_push(MvkJob *job)
{
    pthread_mutex_lock(&g_pool_lock);
    if (!g_pool_threads) {
        long cpus = sysconf(_SC_NPROCESSORS_ONLN);
        long want = cpus > 4 ? cpus - 4 : 2;
        g_pool_threads = (uint32_t)(want < 12 ? want : 12);
        for (uint32_t i = 0; i < g_pool_threads; i++) {
            pthread_t thread;
            pthread_create(&thread, nullptr, pool_main, nullptr);
            pthread_detach(thread);
        }
    }
    job->queued = nullptr;
    if (g_pool_last)
        g_pool_last->queued = job;
    else
        g_pool_first = job;
    g_pool_last = job;
    pthread_cond_signal(&g_pool_work);
    pthread_mutex_unlock(&g_pool_lock);
}

/* binds completed ids and releases the creation. */
static void finish_job(MvkConnection *c, MvkJob *job)
{
    /* bind before unlinking so recording workers always find the handle or its pending creation. */
    for (uint32_t i = 0; i < job->count; i++) {
        bind(c, job->ids[i], (uint64_t)job->pipelines[i]);
        mvk_track(c, (uint64_t)job->pipelines[i], job->op == MVK_OP_vkCreateShadersEXT ? MVK_KIND_VkShaderEXT : MVK_KIND_VkPipeline);
    }
    if (job->result != VK_SUCCESS) {
      const char *name = job->op < MVK_OP_GENERATED_COUNT
        ? mvk_generated_names[job->op] : "d12pipe";
      mime_warn("vulkan: %s failed: %d", name, job->result);
    }
    pthread_mutex_lock(&c->job_lock);
    if (job->prev)
        job->prev->next = job->next;
    else
        __atomic_store_n(&c->jobs, job->next, __ATOMIC_RELEASE);
    if (job->next)
        job->next->prev = job->prev;
    else
        c->last_job = job->prev;
    bool in_use = job->users > 0;
    job->retired = in_use;
    pthread_mutex_unlock(&c->job_lock);
    if (!in_use) {
        free(job->memory);
        free(job);
    }
}

static void wait_job(MvkConnection *c, MvkJob *job)
{
    if (!__atomic_load_n(&job->done, __ATOMIC_ACQUIRE) && take_job(job))
        run_job(job);
    pthread_mutex_lock(&c->job_lock);
    while (!__atomic_load_n(&job->done, __ATOMIC_ACQUIRE))
        pthread_cond_wait(&c->job_done, &c->job_lock);
    pthread_mutex_unlock(&c->job_lock);
    finish_job(c, job);
}

/* binds all completed creations. */
static void reap_jobs(MvkConnection *c)
{
    for (MvkJob *job = c->jobs, *next; job; job = next) {
        next = job->next;
        if (__atomic_load_n(&job->done, __ATOMIC_ACQUIRE))
            finish_job(c, job);
    }
}

static void drain_jobs(MvkConnection *c)
{
    while (c->jobs)
        wait_job(c, c->jobs);
}

static uint64_t await_id(MvkConnection *c, uint64_t id)
{
    for (MvkJob *job = c->jobs; job; job = job->next)
        for (uint32_t i = 0; i < job->count; i++)
            if (job->ids[i] == id) {
                wait_job(c, job);
                return table_get(c, id);
            }
    return 0;
}

/* recording workers wait for the requested creation or its completed handle binding. */
static uint64_t await_id_aside(MvkConnection *c, uint64_t id)
{
    uint64_t handle = 0;
    pthread_mutex_lock(&c->job_lock);
    for (MvkJob *job = c->jobs; job && !handle; job = job->next)
        for (uint32_t i = 0; i < job->count; i++)
            if (job->ids[i] == id) {
                job->users++;
                if (!__atomic_load_n(&job->done, __ATOMIC_ACQUIRE)) {
                    /* run an unstarted job here, releasing the lock workers need to report completion. */
                    pthread_mutex_unlock(&c->job_lock);
                    if (take_job(job))
                        run_job(job);
                    pthread_mutex_lock(&c->job_lock);
                }
                while (!__atomic_load_n(&job->done, __ATOMIC_ACQUIRE))
                    pthread_cond_wait(&c->job_done, &c->job_lock);
                handle = (uint64_t)job->pipelines[i];
                if (--job->users == 0 && job->retired) {
                    /* the connection finished this job during use; the last user frees it. */
                    pthread_mutex_unlock(&c->job_lock);
                    free(job->memory);
                    free(job);
                    return handle ? handle : table_get(c, id);
                }
                break;
            }
    pthread_mutex_unlock(&c->job_lock);
    return handle ? handle : table_get(c, id);
}

/* The draw index is the one thing that tells merged draws from single ones. */
static bool reads_draw_index(const uint32_t *code, size_t words)
{
  enum {
    OP_CAPABILITY = 17, OP_FUNCTION = 54, OP_DECORATE = 71,
    OP_MEMBER_DECORATE = 72, DRAW_PARAMETERS = 4427, BUILT_IN = 11,
    DRAW_INDEX = 4426
  };
  bool capable = false;
  uint32_t length;
  for (size_t i = 5; i < words; i += length) {
    uint32_t op = code[i] & 0xffff;
    length = code[i] >> 16;
    if (!length || length > words - i)
      return true;
    if (op == OP_CAPABILITY) {
      capable |= length > 1 && code[i + 1] == DRAW_PARAMETERS;
      continue;
    }
    if (!capable || op == OP_FUNCTION)
      return false;
    uint32_t at = op == OP_DECORATE ? 2 : op == OP_MEMBER_DECORATE ? 3 : 0;
    if (at && length > at + 1 && code[i + at] == BUILT_IN &&
        code[i + at + 1] == DRAW_INDEX)
      return true;
  }
  return false;
}

static void note_shader(MvkConnection *c, const void *code, size_t size)
{
  if (c->merges_draws && code && reads_draw_index(code, size / 4))
    c->merges_draws = false;
}

/* a stage may bring its code along, or only its name. */
static void note_stages(MvkConnection *c,
                        const VkGraphicsPipelineCreateInfo *info)
{
  for (uint32_t i = 0; info->pStages && i < info->stageCount; i++) {
    const VkBaseInStructure *s = info->pStages[i].pNext;
    for (; s; s = s->pNext) {
      if (s->sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO) {
        const VkShaderModuleCreateInfo *m = (const void *)s;
        note_shader(c, m->pCode, m->codeSize);
      }
      else if (
        s->sType ==
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_MODULE_IDENTIFIER_CREATE_INFO_EXT
      ) {
        c->merges_draws = false;
      }
    }
  }
}

static bool links_libraries(const void *next)
{
    for (const VkBaseInStructure *s = next; s; s = s->pNext)
        if (s->sType == VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR)
            return true;
    return false;
}

/* vkCreateGraphicsPipelines, vkCreateComputePipelines and vkCreateShadersEXT, decoded here and run by the pool. */
static void create_pipelines_aside(MvkCall *call)
{
    MvkConnection *c = call->conn;
    uint32_t op = call->header.op;
    bool graphics = op == MVK_OP_vkCreateGraphicsPipelines, shaders = op == MVK_OP_vkCreateShadersEXT;
    size_t size = (size_t)(call->in.end - call->in.start), arena = size * 8 + 65536;
    MvkJob *job = calloc(1, sizeof(*job));
    uint8_t *memory = job ? malloc(size + arena) : nullptr;
    if (!memory) {
        free(job);
        mvk_check(call, VK_ERROR_OUT_OF_HOST_MEMORY, mvk_generated_names[op]);
        return;
    }
    memcpy(memory, call->in.start, size);
    MvkDecoder d = {memory, memory, memory + size, 0, c, memory + size, 0, arena};
    job->conn = c;
    job->op = op;
    job->memory = memory;
    job->device = (VkDevice)mvk_get_handle(&d, 1);
    if (!shaders)
        job->cache = (VkPipelineCache)mvk_get_handle(&d, 0);
    job->count = mvk_get_u32(&d);
    size_t info_size = shaders ? sizeof(VkShaderCreateInfoEXT)
                       : graphics ? sizeof(VkGraphicsPipelineCreateInfo) : sizeof(VkComputePipelineCreateInfo);
    if (mvk_get_u32(&d)) {
        job->infos = mvk_alloc(&d, (size_t)job->count * info_size);
        for (uint32_t i = 0; job->infos && i < job->count; i++) {
            if (shaders) {
                VkShaderCreateInfoEXT *info =
                  &((VkShaderCreateInfoEXT *)job->infos)[i];
                mvk_get_VkShaderCreateInfoEXT(&d, info);
                if (d.error)
                    break;
                if (info->codeType == VK_SHADER_CODE_TYPE_SPIRV_EXT)
                    note_shader(c, info->pCode, info->codeSize);
                else
                    c->merges_draws = false;
            } else if (graphics) {
                VkGraphicsPipelineCreateInfo *info = &((VkGraphicsPipelineCreateInfo *)job->infos)[i];
                mvk_get_VkGraphicsPipelineCreateInfo(&d, info);
                if (d.error)
                    break;
                job->libraries |= links_libraries(info->pNext);
                note_stages(c, info);
            } else {
                mvk_get_VkComputePipelineCreateInfo(&d, &((VkComputePipelineCreateInfo *)job->infos)[i]);
            }
        }
    }
    job->ids = mvk_alloc(&d, sizeof(uint64_t) * job->count);
    job->pipelines = mvk_alloc(&d, sizeof(VkPipeline) * job->count);
    for (uint32_t i = 0; job->ids && i < job->count; i++)
        job->ids[i] = mvk_get_u64(&d);
    if (d.error || !job->infos || !job->ids || !job->pipelines) {
        mvk_malformed(call, mvk_generated_names[op]);
        free(memory);
        free(job);
        return;
    }
    if (shaders ? !c->fn.vkCreateShadersEXT : graphics ? !c->fn.vkCreateGraphicsPipelines : !c->fn.vkCreateComputePipelines) {
        mvk_unsupported(call, mvk_generated_names[op]);
        free(memory);
        free(job);
        return;
    }
    /* the ids may be those of pipelines destroyed before: their lookups now wait for this creation. */
    for (uint32_t i = 0; i < job->count; i++)
        table_set(c, job->ids[i], 0);
    add_job(c, job, call->header.serial);
    pool_push(job);
}

static void get_d12_stage(MvkConnection *c, MvkDecoder *d, MvkD12HostStage *s)
{
    s->h0 = mvk_get_u64(d);
    s->h1 = mvk_get_u64(d);
    s->stage = mvk_get_u32(d);
    s->vk_stage = mvk_get_u32(d);
    s->sample_count = mvk_get_u32(d);
    s->flags = mvk_get_u32(d);
    s->inf_nan_widths = mvk_get_u32(d);
    s->wave_size = mvk_get_u32(d);
    s->wave_min = mvk_get_u32(d);
    s->wave_max = mvk_get_u32(d);
    s->wave_stages = mvk_get_u32(d);
    s->mapping_id = mvk_get_u64(d);
    s->mapping = mvk_d12pipe_mapping(c, s->mapping_id);
    if (s->mapping_id && !s->mapping) {
        d->error = 1;
        return;
    }
    s->binding_count = mvk_get_u32(d);
    s->binding_stride = mvk_get_u32(d);
    s->dxil_size = mvk_get_u32(d);
    s->bindings = nullptr;
    s->dxil = nullptr;
    if (s->binding_count && s->binding_stride) {
        size_t bytes = (size_t)s->binding_count * s->binding_stride;
        if (bytes / s->binding_stride != s->binding_count) {
            d->error = 1;
            return;
        }
        s->bindings = mvk_take(d, bytes, 4);
    }
    if (s->dxil_size)
        s->dxil = mvk_take(d, s->dxil_size, 4);
}

static void create_d12_pipeline_aside(MvkCall *call)
{
    MvkConnection *c = call->conn;
    uint32_t op = call->header.op;
    bool graphics = op == MVK_OP_D12_CREATE_GRAPHICS_PIPELINE;
    size_t size = (size_t)(call->in.end - call->in.start);
    size_t arena = 65536;
    MvkJob *job = calloc(1, sizeof(*job));
    uint8_t *memory = job ? malloc(size + arena) : nullptr;
    if (!memory) {
        free(job);
        mvk_check(call, VK_ERROR_OUT_OF_HOST_MEMORY, "d12pipe");
        return;
    }
    memcpy(memory, call->in.start, size);
    MvkDecoder d = {memory, memory, memory + size, 0, c, memory + size, 0, arena};
    job->conn = c;
    job->op = op;
    job->memory = memory;
    job->device = (VkDevice)mvk_get_handle(&d, 1);
    job->cache = (VkPipelineCache)mvk_get_handle(&d, 0);
    job->count = 1;
    if (graphics) {
        VkGraphicsPipelineCreateInfo *info = mvk_alloc(&d, sizeof(*info));
        if (info)
            mvk_get_VkGraphicsPipelineCreateInfo(&d, info);
        job->infos = info;
        uint32_t nstages = mvk_get_u32(&d);
        if (nstages > 8)
            d.error = 1;
        job->d12_stage_count = nstages;
        job->d12_stages = nstages ? mvk_alloc(&d, sizeof(MvkD12HostStage) * nstages) : nullptr;
        for (uint32_t i = 0; job->d12_stages && i < nstages && !d.error; i++)
            get_d12_stage(c, &d, &job->d12_stages[i]);
    } else {
        VkComputePipelineCreateInfo *info = mvk_alloc(&d, sizeof(*info));
        if (info)
            mvk_get_VkComputePipelineCreateInfo(&d, info);
        job->infos = info;
        job->d12_stage_count = 1;
        job->d12_stages = mvk_alloc(&d, sizeof(MvkD12HostStage));
        if (job->d12_stages && !d.error)
            get_d12_stage(c, &d, &job->d12_stages[0]);
    }
    job->ids = mvk_alloc(&d, sizeof(uint64_t));
    job->pipelines = mvk_alloc(&d, sizeof(VkPipeline));
    if (job->ids)
        job->ids[0] = mvk_get_u64(&d);
    if (d.error || !job->infos || !job->d12_stages || !job->ids || !job->pipelines) {
        mvk_malformed(call, "d12pipe");
        free(memory);
        free(job);
        return;
    }
    if (graphics ? !c->fn.vkCreateGraphicsPipelines : !c->fn.vkCreateComputePipelines) {
        mvk_unsupported(call, "d12pipe");
        free(memory);
        free(job);
        return;
    }
    table_set(c, job->ids[0], 0);
    mvk_d12pipe_preregister(c, job->d12_stage_count, job->d12_stages);
    add_job(c, job, call->header.serial);
    pool_push(job);
}

typedef struct MvkGrave {
  struct MvkGrave *next;
  uint64_t serial;
  uint64_t handle;
  uint32_t op;
} MvkGrave;

/* whether pending creations may use what the call destroys. */
static bool destroys_job_input(MvkConnection *c, uint32_t op)
{
  switch (op) {
    case MVK_OP_vkDestroyShaderModule:
    case MVK_OP_vkDestroyPipelineCache:
    case MVK_OP_vkDestroyPipelineLayout:
    case MVK_OP_vkDestroySampler:
    case MVK_OP_vkDestroyDescriptorSetLayout:
    case MVK_OP_vkDestroyRenderPass:
    case MVK_OP_vkDestroySamplerYcbcrConversion:
      return c->jobs != nullptr;
    case MVK_OP_vkDestroyPipeline:
      for (MvkJob *job = c->jobs; job; job = job->next)
        if (job->libraries)
          return true;
      return false;
    default:
      return false;
  }
}

static void destroy_job_input(MvkConnection *c, uint32_t op, uint64_t handle)
{
  const MvkDispatch *fn = &c->fn;
  VkDevice device = c->device;
  switch (op) {
    case MVK_OP_vkDestroyShaderModule:
      fn->vkDestroyShaderModule(device, (VkShaderModule)handle, nullptr);
      break;
    case MVK_OP_vkDestroyPipelineCache:
      if (c->d12pipe)
        mvk_d12pipe_forget_cache(c, (VkPipelineCache)handle);
      fn->vkDestroyPipelineCache(device, (VkPipelineCache)handle, nullptr);
      break;
    case MVK_OP_vkDestroyPipelineLayout:
      if (c->d12pipe)
        mvk_d12pipe_forget_layout(c, (VkPipelineLayout)handle);
      fn->vkDestroyPipelineLayout(device, (VkPipelineLayout)handle, nullptr);
      break;
    case MVK_OP_vkDestroySampler:
      fn->vkDestroySampler(device, (VkSampler)handle, nullptr);
      break;
    case MVK_OP_vkDestroyDescriptorSetLayout:
      fn->vkDestroyDescriptorSetLayout(device, (VkDescriptorSetLayout)handle,
                                       nullptr);
      break;
    case MVK_OP_vkDestroyRenderPass:
      fn->vkDestroyRenderPass(device, (VkRenderPass)handle, nullptr);
      break;
    case MVK_OP_vkDestroySamplerYcbcrConversion:
      fn->vkDestroySamplerYcbcrConversion(
        device, (VkSamplerYcbcrConversion)handle, nullptr);
      break;
    default:
      fn->vkDestroyPipeline(device, (VkPipeline)handle, nullptr);
      break;
  }
  mvk_forget(c, handle);
}

/*
 * a program destroys its shader modules as soon as it asked for the pipeline,
 * and waiting for the compiler there would hold every call behind. false when
 * the call is left to run as usual.
 */
static bool destroy_later(MvkCall *call)
{
  MvkConnection *c = call->conn;
  if (!destroys_job_input(c, call->header.op))
    return false;
  MvkDecoder peek = call->in;
  mvk_get_handle(&peek, 1);
  uint64_t id = mvk_get_u64(&peek);
  uint64_t handle = peek.error || !c->device ? 0 : lookup(c, id);
  if (!handle)
    return false;
  MvkGrave *grave = malloc(sizeof(*grave));
  if (!grave) {
    drain_jobs(c);
    return false;
  }
  *grave = (MvkGrave){nullptr, call->header.serial, handle, call->header.op};
  if (c->graves)
    c->last_grave->next = grave;
  else
    c->graves = grave;
  c->last_grave = grave;
  bind(c, id, 0);
  return true;
}

/* destroys what no pending creation may use any more. */
static void empty_graves(MvkConnection *c)
{
  while (c->graves && (!c->jobs || c->jobs->serial > c->graves->serial)) {
    MvkGrave *grave = c->graves;
    c->graves = grave->next;
    destroy_job_input(c, grave->op, grave->handle);
    free(grave);
  }
}

/* ------------------------------------------------------------------ watched semaphores. */

/*
 * waiting on the connection thread would block all process calls. the guest first polls timeline values, then
 * registers waits after a timeout. a watcher waits on those values and a wake semaphore for new
 * registrations. it increments header events and raises the interrupt for completed waits; the guest wakes
 * and polls again.
 */
typedef struct MvkWatch {
  VkSemaphore semaphore;
  uint64_t value;
  uint64_t target;
  int32_t slot;
  bool saturated;
  bool waiting;
  uint8_t extra_rounds;
  VkQueue queue; /* that signals the value it waits for, when known. */
  bool brief;
  bool fast;
  bool hot;
  uint64_t polled_at;
  uint64_t armed_at;
} MvkWatch;

#define WATCH_HOT_NS 60000u
#define WATCH_POLL_NS 100000u

/* Extend only a repeated check for the next value on a timeline whose
 * last signal arrived quickly without an event waiter. */
static bool retry_poll(MvkConnection *c, VkSemaphore semaphore,
                       uint64_t target, uint64_t now)
{
  if (!c->watching || pthread_mutex_trylock(&c->watch_lock))
    return false;

  bool retry = false;
  for (uint32_t i = 0; i < c->watch_count; i++) {
    MvkWatch *w = &c->watches[i];
    if (w->semaphore == semaphore && w->slot >= 0 && w->value == target) {
      retry = w->brief && w->polled_at && now - w->polled_at < 128000;
      w->polled_at = now;
      break;
    }
  }
  pthread_mutex_unlock(&c->watch_lock);
  return retry;
}

static bool watch_active(const MvkWatch *w)
{
  if (w->slot < 0)
    return true;
  return !w->saturated && w->target >= w->value;
}

static void mirror_set_observed(MvkConnection *c, MvkWatch *w, uint64_t value)
{
  uint64_t now = (w->polled_at || w->armed_at) ? mime_now_ns() : 0;
  if (w->polled_at) {
    w->brief = value == w->value &&
      !__atomic_load_n(&c->header->wait_events, __ATOMIC_ACQUIRE) &&
      now - w->polled_at <= 1250000;
    w->polled_at = 0;
  }
  if (w->armed_at) {
    w->fast = now >= w->armed_at && now - w->armed_at < 1000000ull;
    w->hot = w->fast && now - w->armed_at < WATCH_HOT_NS;
    w->armed_at = w->target > value ? now : 0;
  }
  __atomic_store_n(&c->header->mirror[w->slot], value, __ATOMIC_SEQ_CST);
  if (value == UINT64_MAX) {
    w->value = UINT64_MAX;
    w->saturated = true;
  }
  else {
    w->value = value + 1;
    w->saturated = false;
  }
}

/* A signal that comes within microseconds is over before a wait in the
 * driver has gone to sleep. False when it takes longer than that. */
static bool poll_watch(MvkConnection *c, VkSemaphore semaphore, uint64_t value,
                       uint64_t calls)
{
  uint64_t until = mime_now_ns() + WATCH_POLL_NS;
  for (uint32_t spin = 1;; spin++) {
    uint64_t now = 0;
    if (c->fn.vkGetSemaphoreCounterValue(c->device, semaphore, &now) !=
          VK_SUCCESS || now >= value ||
        __atomic_load_n(&c->watch_calls, __ATOMIC_ACQUIRE) != calls)
      return true;
    mvk_rest(&c->watch_calls, calls, 300);
    if (!(spin & 15u) && mime_now_ns() >= until)
      return false;
  }
}

static void wake_watcher_locked(MvkConnection *c)
{
  __atomic_add_fetch(&c->watch_calls, 1, __ATOMIC_RELEASE);
  pthread_cond_signal(&c->watch_cond);
  if (c->watch_in_vk && !c->wake_pending) {
    c->wake_pending = true;
    VkSemaphoreSignalInfo signal = {
      VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO,
      nullptr,
      c->wake,
      ++c->wake_value
    };
    c->fn.vkSignalSemaphore(c->device, &signal);
  }
}

/*
 * a frame waits on the calling thread, which sleeps most of the time: it runs
 * ahead of the guest's processors as far as the user may raise it.
 */
void mvk_raise_thread_priority(void)
{
#ifdef __linux__
  struct rlimit limit;
  if (getrlimit(RLIMIT_NICE, &limit))
    return;
  int target = limit.rlim_cur >= 26 ? -6 : 20 - (int)limit.rlim_cur;
  errno = 0;
  int current = getpriority(PRIO_PROCESS, 0);
  if (!errno && target < current)
    setpriority(PRIO_PROCESS, 0, target);
#endif
}

static void *watcher_main(void *arg)
{
  MvkConnection *c = arg;
  mime_set_thread_name("mime-vk-watch");
  mvk_raise_thread_priority();
  VkSemaphore *semaphores = nullptr;
  uint64_t *values = nullptr;
  uint32_t capacity = 0;
  bool hot = false;

  for (;;) {
    pthread_mutex_lock(&c->watch_lock);
    while (!c->watch_stop) {
      if (__atomic_load_n(&c->device_lost, __ATOMIC_ACQUIRE)) {
        pthread_cond_wait(&c->watch_cond, &c->watch_lock);
        continue;
      }
      uint32_t i = 0;
      while (i < c->watch_count && !watch_active(&c->watches[i]))
        i++;
      if (i < c->watch_count)
        break;
      if (hot) {
        hot = false;
        uint64_t calls = c->watch_calls;
        pthread_mutex_unlock(&c->watch_lock);
        mvk_await(&c->watch_calls, calls, WATCH_HOT_NS);
        pthread_mutex_lock(&c->watch_lock);
        continue;
      }
      pthread_cond_wait(&c->watch_cond, &c->watch_lock);
    }

    if (c->watch_stop) {
      pthread_mutex_unlock(&c->watch_lock);
      break;
    }

    if (c->watch_count + 1 > capacity) {
      capacity = (c->watch_count + 1) * 2;
      semaphores = realloc(semaphores, capacity * sizeof(*semaphores));
      values = realloc(values, capacity * sizeof(*values));
    }

    uint32_t n = 0;
    bool fast_watch = false;
    hot = false;
    for (uint32_t i = 0; i < c->watch_count; i++) {
      /* Adjacent submissions often signal the same timelines. Keep them in
       * an existing wait without starting a wait for an idle timeline. */
      MvkWatch *w = &c->watches[i];
      bool active = watch_active(w);
      w->waiting = active || (w->extra_rounds && !w->saturated);
      if (!w->waiting)
        continue;
      if (active && w->fast)
        fast_watch = true;
      if (active && w->hot)
        hot = true;
      if (w->extra_rounds)
        w->extra_rounds--;
      semaphores[n] = w->semaphore;
      values[n++] = w->value;
    }
    semaphores[n] = c->wake;
    values[n++] = c->wake_value + 1;
    c->wake_pending = false;
    c->watch_in_vk = true;
    uint64_t calls = c->watch_calls;
    pthread_mutex_unlock(&c->watch_lock);

    VkSemaphoreWaitInfo wait = {
      VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
      nullptr,
      VK_SEMAPHORE_WAIT_ANY_BIT,
      n,
      semaphores,
      values
    };
    /* A short driver wait catches small submissions while the guest sleeps.
     * The last semaphore always belongs to the watcher itself. */
    bool brief = n == 2 && fast_watch &&
      __atomic_load_n(&c->header->wait_events, __ATOMIC_ACQUIRE);
    hot = hot && n == 2 && poll_watch(c, semaphores[0], values[0], calls);
    VkResult wr = VK_SUCCESS;
    if (!hot) {
      if (brief)
        wr = c->fn.vkWaitSemaphores(c->device, &wait, 450000);
      if (!brief || wr == VK_TIMEOUT)
        wr = c->fn.vkWaitSemaphores(c->device, &wait, 1000000000ull);
      if (wr == VK_ERROR_DEVICE_LOST)
        mvk_device_lost(c, wr);
    }

    /* Query counters outside watch_lock so mvk_mirror_arm never stalls. */
    uint32_t query_n = n > 0 ? n - 1 : 0;
    uint64_t *observed = nullptr;
    VkResult *got_res = nullptr;
    uint64_t obs_stack[32];
    VkResult res_stack[32];
    if (query_n <= 32) {
      observed = obs_stack;
      got_res = res_stack;
    }
    else {
      observed = malloc(query_n * sizeof(*observed));
      got_res = malloc(query_n * sizeof(*got_res));
    }
    for (uint32_t j = 0; observed && got_res && j < query_n; j++) {
      observed[j] = 0;
      got_res[j] = c->fn.vkGetSemaphoreCounterValue(
        c->device, semaphores[j], &observed[j]
      );
    }

    pthread_mutex_lock(&c->watch_lock);
    c->watch_in_vk = false;
    bool reached = false;
    for (uint32_t i = 0; i < c->watch_count;) {
      if (!c->watches[i].waiting && !watch_active(&c->watches[i])) {
        i++;
        continue;
      }
      uint64_t value = 0;
      VkResult got = VK_ERROR_UNKNOWN;
      bool found = false;
      for (uint32_t j = 0; observed && got_res && j < query_n; j++) {
        if (semaphores[j] == c->watches[i].semaphore) {
          value = observed[j];
          got = got_res[j];
          found = true;
          break;
        }
      }
      if (!found) {
        got = c->fn.vkGetSemaphoreCounterValue(
          c->device, c->watches[i].semaphore, &value
        );
      }
      if (c->watches[i].slot >= 0 && got == VK_SUCCESS) {
        if (value >= c->watches[i].value) {
          mirror_set_observed(c, &c->watches[i], value);
          if (__atomic_load_n(&c->header->wait_events, __ATOMIC_SEQ_CST))
            reached = true;
        }
        i++;
        continue;
      }
      if (got != VK_SUCCESS || value >= c->watches[i].value) {
        c->watches[i] = c->watches[--c->watch_count];
        reached = true;
      }
      else {
        i++;
      }
    }
    if (observed && observed != obs_stack)
      free(observed);
    if (got_res && got_res != res_stack)
      free(got_res);
    c->rounds++;
    pthread_cond_broadcast(&c->watch_round);
    pthread_mutex_unlock(&c->watch_lock);

    if (reached) {
      __atomic_add_fetch(&c->header->events, 1, __ATOMIC_RELEASE);
      mime_vm_raise_irq(c->vm, MIME_IRQ_GPU);
    }
  }

  free(semaphores);
  free(values);
  return nullptr;
}

static bool start_watcher(MvkConnection *c)
{
  if (c->watching)
    return true;
  VkSemaphoreTypeCreateInfo type = {
    VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
    nullptr,
    VK_SEMAPHORE_TYPE_TIMELINE,
    0
  };
  VkSemaphoreCreateInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
  if (c->fn.vkCreateSemaphore(c->device, &info, nullptr, &c->wake) != VK_SUCCESS)
    return false;
  c->wake_value = 0;
  c->watch_stop = false;
  c->watch_in_vk = false;
  c->wake_pending = false;
  c->watching = true;
  pthread_create(&c->watcher, nullptr, watcher_main, c);
  return true;
}

static void add_watch(
  MvkConnection *c,
  VkSemaphore semaphore,
  uint64_t value,
  uint64_t target,
  int32_t slot,
  bool saturated
)
{
  if (c->watch_count == c->watch_capacity) {
    c->watch_capacity = c->watch_capacity ? c->watch_capacity * 2 : 16;
    c->watches = realloc(c->watches, c->watch_capacity * sizeof(*c->watches));
  }
  c->watches[c->watch_count++] = (MvkWatch){
    semaphore, value, target, slot, saturated
  };
}

static void mirror_semaphore(MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkDecoder *d = &call->in;
  VkSemaphore semaphore = (VkSemaphore)mvk_get_handle(d, 0);
  uint32_t slot = mvk_get_u32(d);
  if (
    d->error ||
    !c->device ||
    !semaphore ||
    slot >= MVK_MIRRORS ||
    !c->fn.vkWaitSemaphores ||
    !start_watcher(c)
  ) {
    return;
  }

  pthread_mutex_lock(&c->watch_lock);
  uint64_t value = 0;
  if (c->fn.vkGetSemaphoreCounterValue(c->device, semaphore, &value) == VK_SUCCESS) {
    add_watch(c, semaphore, 0, value, (int32_t)slot, false);
    mirror_set_observed(c, &c->watches[c->watch_count - 1], value);
  }
  pthread_mutex_unlock(&c->watch_lock);
}

void mvk_mirror_refresh(MvkConnection *c, VkSemaphore semaphore)
{
  if (!c->watching)
    return;

  pthread_mutex_lock(&c->watch_lock);
  uint64_t value = 0;
  bool shared = false;
  bool wake_guest = false;
  if (c->fn.vkGetSemaphoreCounterValue(c->device, semaphore, &value) == VK_SUCCESS) {
    for (uint32_t i = 0; i < c->watch_count; i++) {
      if (c->watches[i].semaphore == semaphore && c->watches[i].slot >= 0) {
        bool advanced = !c->watches[i].saturated && value >= c->watches[i].value;
        mirror_set_observed(c, &c->watches[i], value);
        if (advanced &&
            __atomic_load_n(&c->header->wait_events, __ATOMIC_SEQ_CST))
          wake_guest = true;
        c->watches[i].target = UINT64_MAX;
        c->watches[i].queue = VK_NULL_HANDLE;
        if (!c->watches[i].saturated)
          shared = true;
      }
    }
  }
  if (shared)
    wake_watcher_locked(c);
  pthread_mutex_unlock(&c->watch_lock);
  if (wake_guest) {
    __atomic_add_fetch(&c->header->events, 1, __ATOMIC_RELEASE);
    mime_vm_raise_irq(c->vm, MIME_IRQ_GPU);
  }
}

static void mvk_mirrors_refresh_wait(MvkConnection *c,
                                     const VkSemaphoreWaitInfo *info)
{
  if (!c->watching || !info->semaphoreCount || !info->pSemaphores)
    return;

  uint64_t obs_stack[32];
  VkResult res_stack[32];
  uint64_t *observed = info->semaphoreCount <= 32
    ? obs_stack
    : malloc(info->semaphoreCount * sizeof(*observed));
  VkResult *got_res = info->semaphoreCount <= 32
    ? res_stack
    : malloc(info->semaphoreCount * sizeof(*got_res));
  if (!observed || !got_res) {
    if (observed && observed != obs_stack)
      free(observed);
    if (got_res && got_res != res_stack)
      free(got_res);
    return;
  }

  for (uint32_t j = 0; j < info->semaphoreCount; j++) {
    observed[j] = 0;
    got_res[j] = info->pSemaphores[j]
      ? c->fn.vkGetSemaphoreCounterValue(
          c->device, info->pSemaphores[j], &observed[j])
      : VK_ERROR_UNKNOWN;
  }

  pthread_mutex_lock(&c->watch_lock);
  bool wake_guest = false;
  for (uint32_t j = 0; j < info->semaphoreCount; j++) {
    if (got_res[j] != VK_SUCCESS)
      continue;
    for (uint32_t i = 0; i < c->watch_count; i++) {
      MvkWatch *w = &c->watches[i];
      if (w->slot >= 0 && w->semaphore == info->pSemaphores[j]) {
        if (!w->saturated && observed[j] >= w->value) {
          mirror_set_observed(c, w, observed[j]);
          if (__atomic_load_n(&c->header->wait_events, __ATOMIC_SEQ_CST))
            wake_guest = true;
        }
        break;
      }
    }
  }
  pthread_mutex_unlock(&c->watch_lock);
  if (wake_guest) {
    __atomic_add_fetch(&c->header->events, 1, __ATOMIC_RELEASE);
    mime_vm_raise_irq(c->vm, MIME_IRQ_GPU);
  }

  if (observed != obs_stack)
    free(observed);
  if (got_res != res_stack)
    free(got_res);
}

void mvk_mirror_arm(MvkConnection *c, VkQueue queue, VkSemaphore semaphore,
                    uint64_t value)
{
  if (!c->watching || !semaphore)
    return;

  pthread_mutex_lock(&c->watch_lock);
  bool need_wake = false;
  for (uint32_t i = 0; i < c->watch_count; i++) {
    MvkWatch *w = &c->watches[i];
    if (w->slot >= 0 && w->semaphore == semaphore) {
      if (!w->saturated && value > w->target) {
        bool was_active = w->target >= w->value;
        w->target = value;
        if (!was_active || !w->armed_at)
          w->armed_at = mime_now_ns();
        if (!was_active)
          w->queue = queue;
        else if (w->queue != queue)
          w->queue = VK_NULL_HANDLE;
        if (was_active) {
          w->extra_rounds = 4;
          w->polled_at = 0;
          w->brief = false;
        }
      }
      if (!w->saturated && w->target >= w->value &&
          (!c->watch_in_vk || !w->waiting))
        need_wake = true;
      break;
    }
  }
  if (need_wake)
    wake_watcher_locked(c);
  pthread_mutex_unlock(&c->watch_lock);
}

static void mvk_mirror_signal(
  MvkConnection *c,
  VkSemaphore semaphore,
  uint64_t value
)
{
  if (!c->watching || !semaphore)
    return;

  pthread_mutex_lock(&c->watch_lock);
  bool wake_guest = false;
  for (uint32_t i = 0; i < c->watch_count; i++) {
    MvkWatch *w = &c->watches[i];
    if (w->slot >= 0 && w->semaphore == semaphore) {
      if (!w->saturated && value >= w->value) {
        mirror_set_observed(c, w, value);
        if (__atomic_load_n(&c->header->wait_events, __ATOMIC_SEQ_CST))
          wake_guest = true;
      }
      break;
    }
  }
  pthread_mutex_unlock(&c->watch_lock);
  if (wake_guest) {
    __atomic_add_fetch(&c->header->events, 1, __ATOMIC_RELEASE);
    mime_vm_raise_irq(c->vm, MIME_IRQ_GPU);
  }
}

static void watch_semaphores(MvkCall *call)
{
  MvkConnection *c = call->conn;
  MvkDecoder *d = &call->in;
  uint32_t n = mvk_get_u32(d);
  if (d->error || !c->device || !c->fn.vkWaitSemaphores || !start_watcher(c))
    return;

  pthread_mutex_lock(&c->watch_lock);
  bool added = false;
  for (uint32_t i = 0; i < n && !d->error; i++) {
    VkSemaphore semaphore = (VkSemaphore)mvk_get_handle(d, 0);
    uint64_t value = mvk_get_u64(d);
    if (!semaphore)
      continue;
    bool mirrored = false;
    for (uint32_t k = 0; k < c->watch_count; k++) {
      MvkWatch *w = &c->watches[k];
      if (w->slot >= 0 && w->semaphore == semaphore) {
        mirrored = true;
        if (!w->saturated && value > w->target) {
          w->target = value;
          w->queue = VK_NULL_HANDLE;
        }
        if (!w->saturated && w->target >= w->value &&
            (!c->watch_in_vk || !w->waiting))
          added = true;
        break;
      }
    }
    if (mirrored)
      continue;
    bool known = false;
    for (uint32_t k = 0; k < c->watch_count && !known; k++) {
      known =
        c->watches[k].slot < 0 &&
        c->watches[k].semaphore == semaphore &&
        c->watches[k].value == value;
    }
    if (known)
      continue;
    add_watch(c, semaphore, value, 0, -1, false);
    added = true;
  }
  if (added)
    wake_watcher_locked(c);
  pthread_mutex_unlock(&c->watch_lock);
}

void mvk_unwatch(MvkConnection *c, VkSemaphore semaphore)
{
  if (!c->watching)
    return;

  pthread_mutex_lock(&c->watch_lock);
  bool watched = false;
  for (uint32_t i = 0; i < c->watch_count;) {
    if (c->watches[i].semaphore == semaphore) {
      watched |= c->watches[i].waiting;
      c->watches[i] = c->watches[--c->watch_count];
    }
    else {
      i++;
    }
  }
  uint64_t round = c->rounds;
  if (watched && c->watch_in_vk) {
    wake_watcher_locked(c);
    while (c->rounds <= round)
      pthread_cond_wait(&c->watch_round, &c->watch_lock);
  }
  pthread_mutex_unlock(&c->watch_lock);
}

static void stop_watcher(MvkConnection *c)
{
  if (!c->watching)
    return;

  pthread_mutex_lock(&c->watch_lock);
  c->watch_stop = true;
  pthread_cond_broadcast(&c->watch_cond);
  wake_watcher_locked(c);
  pthread_mutex_unlock(&c->watch_lock);

  pthread_join(c->watcher, nullptr);
  c->fn.vkDestroySemaphore(c->device, c->wake, nullptr);
  c->wake = VK_NULL_HANDLE;
  c->watch_count = 0;
  c->watching = false;
}

/* ------------------------------------------------------------------ running calls. */

static void run_hand(MvkCall *call)
{
    switch (call->header.op) {
    case MVK_OP_INSTANCE_EXTENSIONS: instance_extensions(call); break;
    case MVK_OP_CREATE_INSTANCE: create_instance(call); break;
    case MVK_OP_DESTROY_INSTANCE: break; /* the connection outlives it, and goes with the process. */
    case MVK_OP_PHYSICAL_DEVICES: physical_devices(call); break;
    case MVK_OP_DEVICE_EXTENSIONS: device_extensions(call); break;
    case MVK_OP_CREATE_DEVICE: create_device(call); break;
    case MVK_OP_DESTROY_DEVICE: destroy_device(call); break;
    case MVK_OP_ALLOCATE_MEMORY: allocate_memory(call); break;
    case MVK_OP_FREE_MEMORY: free_memory(call); break;
    case MVK_OP_ALLOCATE_COMMAND_BUFFERS: allocate_command_buffers(call); break;
    case MVK_OP_FREE_COMMAND_BUFFERS: free_command_buffers(call); break;
    case MVK_OP_RECORD: record(call); break;
    case MVK_OP_RESET_COMMAND_BUFFER: reset_command_buffer(call); break;
    case MVK_OP_RESET_COMMAND_POOL: reset_command_pool(call); break;
    case MVK_OP_DESTROY_COMMAND_POOL: destroy_command_pool(call); break;
    case MVK_OP_QUEUE_SUBMIT:
    case MVK_OP_QUEUE_SUBMIT2: queue_submit(call); break;
    case MVK_OP_QUEUE_WAIT_IDLE: queue_wait_idle(call); break;
    case MVK_OP_QUEUE_BIND_SPARSE: queue_bind_sparse(call); break;
    case MVK_OP_DEVICE_WAIT_IDLE: device_wait_idle(call); break;
    case MVK_OP_CREATE_FENCE:
    case MVK_OP_CREATE_SEMAPHORE:
    case MVK_OP_CREATE_EVENT:
    case MVK_OP_CREATE_DESCRIPTOR_POOL: create_object(call, (int)call->header.op); break;
    case MVK_OP_DESTROY_FENCE:
    case MVK_OP_DESTROY_SEMAPHORE:
    case MVK_OP_DESTROY_EVENT:
    case MVK_OP_DESTROY_DESCRIPTOR_POOL: destroy_object(call, (int)call->header.op); break;
    case MVK_OP_WAIT_FENCES: wait_fences(call); break;
    case MVK_OP_FENCE_STATUS: fence_status(call); break;
    case MVK_OP_RESET_FENCES: reset_fences(call); break;
    case MVK_OP_WAIT_SEMAPHORES: wait_semaphores(call); break;
    case MVK_OP_SEMAPHORE_VALUE: semaphore_value(call); break;
    case MVK_OP_SIGNAL_SEMAPHORE: signal_semaphore(call); break;
    case MVK_OP_EVENT_STATUS:
    case MVK_OP_SET_EVENT:
    case MVK_OP_RESET_EVENT: event_op(call, (int)call->header.op); break;
    case MVK_OP_ALLOCATE_DESCRIPTOR_SETS: allocate_descriptor_sets(call); break;
    case MVK_OP_FREE_DESCRIPTOR_SETS: free_descriptor_sets(call); break;
    case MVK_OP_RESET_DESCRIPTOR_POOL: reset_descriptor_pool(call); break;
    case MVK_OP_QUERY_POOL_RESULTS: query_pool_results(call); break;
    case MVK_OP_CREATE_SWAPCHAIN: mvk_wsi_create_swapchain(call); break;
    case MVK_OP_DESTROY_SWAPCHAIN: mvk_wsi_destroy_swapchain(call); break;
    case MVK_OP_ACQUIRE_IMAGE: mvk_wsi_acquire(call); break;
    case MVK_OP_PRESENT: mvk_wsi_present(call); break;
    case MVK_OP_HDR_METADATA: mvk_wsi_hdr_metadata(call); break;
    case MVK_OP_GET_DESCRIPTOR: get_descriptor(call); break;
    case MVK_OP_WRITE_DESCRIPTORS: write_descriptors(call); break;
    case MVK_OP_DEVICE_TIMESTAMP: device_timestamp(call); break;
    case MVK_OP_D12_MAPPING: mvk_d12pipe_map(call); break;
    case MVK_OP_WATCH_SEMAPHORES: watch_semaphores(call); break;
    case MVK_OP_MIRROR_SEMAPHORE: mirror_semaphore(call); break;
    case MVK_OP_VIDEO_CAPS: mvk_video_caps(call); break;
    case MVK_OP_VIDEO_CREATE: mvk_video_create(call); break;
    case MVK_OP_VIDEO_DESTROY: mvk_video_destroy(call); break;
    case MVK_OP_VIDEO_DECODE: mvk_video_decode(call); break;
    case MVK_OP_SHARE_EXPORT_MEMORY: mvk_share_export_memory(call); break;
    case MVK_OP_SHARE_IMPORT_MEMORY: mvk_share_import_memory(call); break;
    case MVK_OP_SHARE_EXPORT_SEMAPHORE: mvk_share_export_semaphore(call); break;
    case MVK_OP_SHARE_IMPORT_SEMAPHORE: mvk_share_import_semaphore(call); break;
    default:
        mime_warn("vulkan: unknown call %#x", call->header.op);
        break;
    }
}

/* Calls that take nothing from a submit another thread is still making. */
static bool runs_beside_submits(uint32_t op)
{
    switch (op) {
    case MVK_OP_RECORD:
    case MVK_OP_RESET_COMMAND_BUFFER:
    case MVK_OP_RESET_COMMAND_POOL:
    case MVK_OP_QUEUE_SUBMIT:
    case MVK_OP_QUEUE_SUBMIT2:
    case MVK_OP_ALLOCATE_DESCRIPTOR_SETS:
    case MVK_OP_RESET_DESCRIPTOR_POOL:
    case MVK_OP_GET_DESCRIPTOR:
    case MVK_OP_WRITE_DESCRIPTORS:
    case MVK_OP_vkUpdateDescriptorSets:
        return true;
    default:
        return false;
    }
}

static bool tells_split(uint32_t op)
{
    return op == MVK_OP_vkCreateImage || op == MVK_OP_vkCreateImageView ||
           op == MVK_OP_vkDestroyImage || op == MVK_OP_vkDestroyImageView ||
           op == MVK_OP_vkCreateCommandPool;
}

static void run_call(MvkCall *call)
{
    uint32_t op = call->header.op;
    MvkConnection *c = call->conn;
    mvk_video_enter(c);
    if (c->jobs) {
        uint32_t finished = __atomic_load_n(&c->jobs_finished, __ATOMIC_ACQUIRE);
        if (finished != c->jobs_seen) {
            c->jobs_seen = finished;
            reap_jobs(c);
        }
        if (op == MVK_OP_DESTROY_DEVICE)
            drain_jobs(c);
    }
    if (c->graves)
        empty_graves(c);
    if (c->records && records_waited_for(call, op))
        drain_records(c);
    if (c->split && ends_recordings(op))
        mvk_split_settle(c);
    if (c->submits && !runs_beside_submits(op))
        mvk_submit_wait(c, ~0ull);
    uint64_t destroy_pid = 0;
    /* a pipeline waits for its own creation first. */
    bool later = op != MVK_OP_vkDestroyPipeline && c->jobs &&
                 destroy_later(call);
    if (op == MVK_OP_vkDestroyPipelineLayout && c->d12pipe && !later) {
        MvkDecoder peek = call->in;
        mvk_get_handle(&peek, 1);
        VkPipelineLayout layout = (VkPipelineLayout)mvk_get_handle(&peek, 0);
        if (!peek.error && layout)
            mvk_d12pipe_forget_layout(c, layout);
    } else if (op == MVK_OP_vkDestroyPipelineCache && c->d12pipe && !later) {
        MvkDecoder peek = call->in;
        mvk_get_handle(&peek, 1);
        VkPipelineCache cache = (VkPipelineCache)mvk_get_handle(&peek, 0);
        if (!peek.error && cache)
            mvk_d12pipe_forget_cache(c, cache);
    } else if (op == MVK_OP_vkCreateShaderModule && c->merges_draws) {
        MvkDecoder peek = call->in;
        VkShaderModuleCreateInfo info;
        mvk_get_handle(&peek, 1);
        if (mvk_get_u32(&peek)) {
            mvk_get_VkShaderModuleCreateInfo(&peek, &info);
            if (!peek.error)
                note_shader(c, info.pCode, info.codeSize);
        }
    } else if (op == MVK_OP_vkDestroyPipeline) {
        MvkDecoder peek = call->in;
        mvk_get_handle(&peek, 1);
        uint64_t pid = mvk_get_u64(&peek);
        if (!peek.error && pid) {
            if (c->jobs)
                await_id(c, pid);
            if (c->d12pipe)
                mvk_d12pipe_forget_pipeline(c, pid);
            destroy_pid = pid;
            later = destroy_later(call);
        }
    }
    if (later)
        ;
    else if (op == MVK_OP_vkCreateGraphicsPipelines ||
             op == MVK_OP_vkCreateComputePipelines ||
             op == MVK_OP_vkCreateShadersEXT)
        create_pipelines_aside(call);
    else if (op == MVK_OP_D12_CREATE_GRAPHICS_PIPELINE || op == MVK_OP_D12_CREATE_COMPUTE_PIPELINE)
        create_d12_pipeline_aside(call);
    else if (op == MVK_OP_vkDestroyPipeline && destroy_pid && !lookup(c, destroy_pid))
        ;
    else if (op == MVK_OP_vkGetPhysicalDeviceProperties ||
             op == MVK_OP_vkGetPhysicalDeviceProperties2) {
        MvkDispatch wrapped = *call->fn;
        const MvkDispatch *saved = call->fn;
        t_real_props_fn = saved;
        if (wrapped.vkGetPhysicalDeviceProperties)
            wrapped.vkGetPhysicalDeviceProperties =
                sanitized_get_physical_device_properties;
        if (wrapped.vkGetPhysicalDeviceProperties2)
            wrapped.vkGetPhysicalDeviceProperties2 =
                sanitized_get_physical_device_properties2;
        call->fn = &wrapped;
        mvk_generated_commands[op](call);
        call->fn = saved;
        t_real_props_fn = nullptr;
    }
    else if (op > MVK_OP_NONE && op < MVK_OP_GENERATED_COUNT && mvk_generated_commands[op])
        mvk_generated_commands[op](call);
    else if (op >= MVK_OP_HAND && op < MVK_OP_HAND_END)
        run_hand(call);
    else
        mime_warn("vulkan: unknown call %#x", op);
    if (destroy_pid)
        bind(c, destroy_pid, 0);
    if (call->in.error)
        mime_warn("vulkan: malformed call %#x", op);
    else if (c->splits && tells_split(op))
        mvk_split_note(call);
}

static bool is_gfx_draw_op(uint32_t op)
{
    switch (op) {
    case MVK_OP_vkCmdDraw:
    case MVK_OP_vkCmdDrawIndexed:
    case MVK_OP_vkCmdDrawIndirect:
    case MVK_OP_vkCmdDrawIndexedIndirect:
    case MVK_OP_vkCmdDrawIndirectCount:
    case MVK_OP_vkCmdDrawIndexedIndirectCount:
    case MVK_OP_vkCmdDrawIndirectByteCountEXT:
    case MVK_OP_vkCmdDrawMeshTasksNV:
    case MVK_OP_vkCmdDrawMeshTasksIndirectNV:
    case MVK_OP_vkCmdDrawMeshTasksIndirectCountNV:
    case MVK_OP_vkCmdDrawIndirect2KHR:
    case MVK_OP_vkCmdDrawIndexedIndirect2KHR:
    case MVK_OP_vkCmdDrawIndirectCount2KHR:
    case MVK_OP_vkCmdDrawIndexedIndirectCount2KHR:
    case MVK_OP_vkCmdDrawIndirectByteCount2EXT:
    case MVK_OP_vkCmdDrawMeshTasksIndirect2EXT:
    case MVK_OP_vkCmdDrawMeshTasksIndirectCount2EXT:
    case MVK_OP_vkCmdDrawMeshTasksEXT:
    case MVK_OP_vkCmdDrawMeshTasksIndirectEXT:
    case MVK_OP_vkCmdDrawMeshTasksIndirectCountEXT:
    case MVK_OP_vkCmdDrawMultiEXT:
    case MVK_OP_vkCmdDrawMultiIndexedEXT:
    case MVK_OP_vkCmdDrawClusterHUAWEI:
    case MVK_OP_vkCmdDrawClusterIndirectHUAWEI:
        return true;
    default:
        return false;
    }
}

static bool is_comp_dispatch_op(uint32_t op)
{
    switch (op) {
    case MVK_OP_vkCmdDispatch:
    case MVK_OP_vkCmdDispatchIndirect:
    case MVK_OP_vkCmdDispatchBase:
    case MVK_OP_vkCmdDispatchIndirect2KHR:
        return true;
    default:
        return false;
    }
}

/* the handle of an id, if it has one and is among the first. */
static inline bool peek_handle(const uint64_t *c0, uint64_t id, uint64_t *handle)
{
  if (__builtin_expect(id >= CHUNK_IDS, 0))
    return false;
  *handle = __atomic_load_n(&c0[id], __ATOMIC_RELAXED);
  return __builtin_expect(*handle != 0, 1);
}

/* false for an id that is not bound. no object is id 0. */
static inline bool take_handle(MvkConnection *c, uint64_t id, uint64_t *handle)
{
  *handle = id ? lookup(c, id) : 0;
  return !id || *handle;
}

#define RECORD_SIZE(type) (sizeof(MvkStreamCommand) + sizeof(type))
#define RARE(x) __builtin_expect(!!(x), 0)

/* The replay functions return false for a record that needs more than they do. */
static MVK_NOINLINE bool replay_push_constants(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in, size_t payload)
{
  MvkPushConstants push;
  uint64_t layout;
  if (payload < sizeof(push))
    return false;
  memcpy(&push, in, sizeof(push));
  if (push.size != push.blob_size || push.size > payload - sizeof(push) ||
      !take_handle(c, push.layout, &layout))
    return false;
  c->fn.vkCmdPushConstants(buffer, (VkPipelineLayout)layout, push.stages,
                           push.offset, push.size, in + sizeof(push));
  return true;
}

static MVK_NOINLINE bool replay_bind_sets(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in, size_t payload)
{
  MvkBindSets b;
  uint32_t dynamic[2];
  if (payload < sizeof(b))
    return false;
  memcpy(&b, in, sizeof(b));
  size_t used = sizeof(b) + (size_t)b.count * 8 + sizeof(dynamic);
  if (!b.count || b.count > 4 || !b.has_sets || payload < used)
    return false;
  memcpy(dynamic, in + used - sizeof(dynamic), sizeof(dynamic));
  if (dynamic[0] && (dynamic[0] > 4 || !dynamic[1] ||
                     payload < used + (size_t)dynamic[0] * 4))
    return false;

  uint64_t layout, sets[4];
  if (!take_handle(c, b.layout, &layout))
    return false;
  for (uint32_t i = 0; i < b.count; i++) {
    uint64_t id;
    memcpy(&id, in + sizeof(b) + i * 8, sizeof(id));
    if (!take_handle(c, id, &sets[i]))
      return false;
  }
  c->fn.vkCmdBindDescriptorSets(
    buffer, (VkPipelineBindPoint)b.point, (VkPipelineLayout)layout, b.first,
    b.count, (const VkDescriptorSet *)sets, dynamic[0],
    dynamic[0] ? (const uint32_t *)(in + used) : nullptr);
  return true;
}

static MVK_NOINLINE bool replay_push_descriptor(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in, size_t payload)
{
  MvkPushHead d;
  if (payload < sizeof(d))
    return false;
  memcpy(&d, in, sizeof(d));
  uint64_t layout;
  if (d.writes - 1 >= MVK_PUSH_WRITES || !d.has_writes || d.chain ||
      payload != sizeof(d) + d.writes * sizeof(MvkPushWrite) ||
      !c->fn.vkCmdPushDescriptorSet || !take_handle(c, d.layout, &layout))
    return false;

  VkDescriptorBufferInfo infos[MVK_PUSH_WRITES];
  VkWriteDescriptorSet writes[MVK_PUSH_WRITES];
  in += sizeof(d);
  for (uint32_t i = 0; i < d.writes; i++, in += sizeof(MvkPushWrite)) {
    MvkPushWrite w;
    memcpy(&w, in, sizeof(w));
    uint64_t handle;
    if (w.count != 1 || w.has_images || !w.has_buffers || w.has_views ||
        (w.chain && i + 1 < d.writes) ||
        (w.type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER &&
         w.type != VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) ||
        !take_handle(c, w.buffer, &handle))
      return false;
    infos[i] = (VkDescriptorBufferInfo){(VkBuffer)handle, w.offset, w.range};
    writes[i] = (VkWriteDescriptorSet){
      VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE,
      w.binding, w.element, 1, w.type, nullptr, &infos[i]
    };
  }
  c->fn.vkCmdPushDescriptorSet(buffer, d.point, (VkPipelineLayout)layout,
                               d.set, d.writes, writes);
  return true;
}

static MVK_NOINLINE bool replay_push_data(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in, size_t payload)
{
  MvkPushData push;
  if (payload < sizeof(push))
    return false;
  memcpy(&push, in, sizeof(push));
  if (!push.has_info || push.chain || !c->fn.vkCmdPushDataEXT ||
      push.size > payload - sizeof(push))
    return false;
  VkPushDataInfoEXT info = {
    VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT, nullptr, push.offset,
    {in + sizeof(push), push.size}
  };
  c->fn.vkCmdPushDataEXT(buffer, &info);
  return true;
}

static MVK_NOINLINE bool replay_vertex_binding(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in)
{
  MvkVertexBinding v;
  memcpy(&v, in, sizeof(v));
  uint64_t handle;
  if (v.count != 1 || !v.has_buffers || !v.has_offsets || !v.has_sizes ||
      !v.has_strides || !c->fn.vkCmdBindVertexBuffers2 ||
      !take_handle(c, v.buffer, &handle))
    return false;
  VkBuffer vb = (VkBuffer)handle;
  VkDeviceSize offset = v.offset, bytes = v.size, stride = v.stride;
  c->fn.vkCmdBindVertexBuffers2(buffer, v.first, 1, &vb, &offset, &bytes,
                                &stride);
  return true;
}

static MVK_NOINLINE bool replay_vertex_buffer(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in)
{
  MvkVertexBuffer v;
  memcpy(&v, in, sizeof(v));
  uint64_t handle;
  if (v.count != 1 || !v.has_buffers || !v.has_offsets ||
      !take_handle(c, v.buffer, &handle))
    return false;
  VkBuffer vb = (VkBuffer)handle;
  VkDeviceSize offset = v.offset;
  c->fn.vkCmdBindVertexBuffers(buffer, v.first, 1, &vb, &offset);
  return true;
}

static MVK_NOINLINE bool replay_index_buffer(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in)
{
  MvkBindIndex i;
  memcpy(&i, in, sizeof(i));
  uint64_t handle;
  if (!take_handle(c, i.buffer, &handle))
    return false;
  c->fn.vkCmdBindIndexBuffer(buffer, (VkBuffer)handle, i.offset,
                             (VkIndexType)i.type);
  return true;
}

static MVK_NOINLINE bool replay_pipeline(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in)
{
  MvkBindPipeline b;
  memcpy(&b, in, sizeof(b));
  uint64_t pipeline;
  if (!take_handle(c, b.pipeline, &pipeline))
    return false;
  c->fn.vkCmdBindPipeline(buffer, (VkPipelineBindPoint)b.point,
                          (VkPipeline)pipeline);
  if (b.pipeline && b.point == VK_PIPELINE_BIND_POINT_GRAPHICS && c->d12pipe)
    mvk_d12pipe_touch(c, b.pipeline);
  return true;
}

static MVK_NOINLINE bool replay_viewport(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in)
{
  MvkViewport1 v;
  memcpy(&v, in, sizeof(v));
  if (v.count != 1 || !v.has_viewports)
    return false;
  c->fn.vkCmdSetViewport(buffer, v.first, 1, &v.viewport);
  return true;
}

static MVK_NOINLINE bool replay_scissor(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *in)
{
  MvkScissor1 r;
  memcpy(&r, in, sizeof(r));
  if (r.count != 1 || !r.has_scissors)
    return false;
  c->fn.vkCmdSetScissor(buffer, r.first, 1, &r.scissor);
  return true;
}

/*
 * Draws with nothing between them, from the one at p on. A driver records them
 * for 3 ns each as one call, for 19 ns as calls of their own.
 */
static MVK_NOINLINE const uint8_t *replay_draws(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *p,
  const uint8_t *end)
{
  union {
    VkMultiDrawInfoEXT plain[64];
    VkMultiDrawIndexedInfoEXT indexed[64];
  } draws;
  struct {
    MvkStreamCommand h;
    uint32_t w[6];
  } r;
  MvkStreamCommand h;
  memcpy(&h, p, sizeof(h));
  bool indexed = h.op == MVK_OP_vkCmdDrawIndexed;
  uint32_t instances = 0, first = 0, n = 0;
  for (; n < 64 && (size_t)(end - p) >= h.size; n++, p += h.size) {
    if (indexed)
      memcpy(&r, p, 32);
    else
      memcpy(&r, p, 24);
    uint32_t base = r.w[indexed ? 4 : 3];
    if (r.h.op != h.op || r.h.size != h.size ||
        (n && (r.w[1] != instances || base != first)))
      break;
    instances = r.w[1];
    first = base;
    if (indexed)
      draws.indexed[n] =
        (VkMultiDrawIndexedInfoEXT){r.w[2], r.w[0], (int32_t)r.w[3]};
    else
      draws.plain[n] = (VkMultiDrawInfoEXT){r.w[2], r.w[0]};
  }
  if (indexed)
    c->fn.vkCmdDrawMultiIndexedEXT(buffer, n, draws.indexed, instances, first,
                                   sizeof(draws.indexed[0]), nullptr);
  else
    c->fn.vkCmdDrawMultiEXT(buffer, n, draws.plain, instances, first,
                            sizeof(draws.plain[0]));
  return p;
}

/* Whether the record at p is another one of h's kind and size. */
static inline bool repeats(const MvkStreamCommand *h, const uint8_t *p,
                           const uint8_t *end)
{
  return (size_t)(end - p) >= h->size && !memcmp(p, h, sizeof(*h));
}

/*
 * Indirect draws with nothing between them, from the one at p on, as one call
 * when their arguments lie at even steps. Returns p when the first one needs
 * more.
 */
static MVK_NOINLINE const uint8_t *replay_indirect(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *p,
  const uint8_t *end)
{
  struct {
    MvkStreamCommand h;
    uint64_t buffer, offset;
    uint32_t count, stride;
  } first, r;
  const uint64_t *c0 = __atomic_load_n(&c->handle_chunk0, __ATOMIC_ACQUIRE);
  uint64_t args;
  memcpy(&first, p, sizeof(first.h));
  if (first.h.size != sizeof(first))
    return p;
  memcpy(&first, p, sizeof(first));
  bool indexed = first.h.op == MVK_OP_vkCmdDrawIndexedIndirect;
  PFN_vkCmdDrawIndirect draw =
    indexed ? c->fn.vkCmdDrawIndexedIndirect : c->fn.vkCmdDrawIndirect;
  if (!draw || !peek_handle(c0, first.buffer, &args))
    return p;

  p += sizeof(first);
  uint64_t least = indexed ? sizeof(VkDrawIndexedIndirectCommand)
                           : sizeof(VkDrawIndirectCommand);
  uint64_t last = first.offset;
  bool merges = first.count == 1 && c->merges_draws && c->merges_indirect;
  while (merges && repeats(&first.h, p, end) && first.count < 0xffff) {
    memcpy(&r, p, sizeof(r));
    uint64_t step = r.offset - last;
    if (r.buffer != first.buffer || r.count != 1 || step < least ||
        step > 256 || (step & 3) || (first.count > 1 && step != first.stride))
      break;
    first.stride = (uint32_t)step;
    first.count++;
    last = r.offset;
    p += sizeof(r);
  }

  draw(buffer, (VkBuffer)args, first.offset, first.count, first.stride);
  return p;
}

/*
 * Records the driver can take straight from the stream, while no pipeline is
 * missing. Stops at the first one that needs more and returns its place. This
 * runs three or more times a draw, so what it keeps fits in the registers a
 * driver call leaves alone, and the larger records have functions of their own.
 * Starting on a cache line is worth two percent of a draw.
 */
static MVK_NOINLINE __attribute__((aligned(64))) const uint8_t *replay_common(
  MvkConnection *c, VkCommandBuffer buffer, const uint8_t *p,
  const uint8_t *end)
{
  const MvkDispatch *fn = &c->fn;
  const uint64_t *c0 = __atomic_load_n(&c->handle_chunk0, __ATOMIC_ACQUIRE);
  if (!c0 || !fn->vkCmdDraw || !fn->vkCmdDrawIndexed || !fn->vkCmdDispatch ||
      !fn->vkCmdPushConstants || !fn->vkCmdBindDescriptorSets ||
      !fn->vkCmdBindVertexBuffers || !fn->vkCmdBindIndexBuffer ||
      !fn->vkCmdBindPipeline || !fn->vkCmdSetViewport || !fn->vkCmdSetScissor)
    return p;

  const uint8_t *in, *next;
  for (; (size_t)(end - p) >= sizeof(MvkStreamCommand); p = next) {
    MvkStreamCommand h;
    memcpy(&h, p, sizeof(h));
    if (RARE(h.size > (size_t)(end - p)))
      return p;
    in = p + sizeof(h);
    next = p + h.size;

    /* every case checks the size it needs, a varying one its alignment too. */
    switch (h.op) {
    case MVK_OP_vkCmdDrawIndexed: {
      uint32_t w[6];
      if (RARE(h.size != RECORD_SIZE(w)))
        return p;
      if (repeats(&h, next, end) && c->merges_draws) {
        next = replay_draws(c, buffer, p, end);
        break;
      }
      memcpy(w, in, sizeof(w));
      fn->vkCmdDrawIndexed(buffer, w[0], w[1], w[2], (int32_t)w[3], w[4]);
      break;
    }
    case MVK_OP_vkCmdDraw: {
      uint32_t w[4];
      if (RARE(h.size != RECORD_SIZE(w)))
        return p;
      if (repeats(&h, next, end) && c->merges_draws) {
        next = replay_draws(c, buffer, p, end);
        break;
      }
      memcpy(w, in, sizeof(w));
      fn->vkCmdDraw(buffer, w[0], w[1], w[2], w[3]);
      break;
    }
    case MVK_OP_vkCmdDrawIndirect:
    case MVK_OP_vkCmdDrawIndexedIndirect:
      next = replay_indirect(c, buffer, p, end);
      if (RARE(next == p))
        return p;
      break;
    case MVK_OP_vkCmdDispatch: {
      uint32_t w[4];
      if (RARE(h.size != RECORD_SIZE(w)))
        return p;
      memcpy(w, in, sizeof(w));
      fn->vkCmdDispatch(buffer, w[0], w[1], w[2]);
      break;
    }
    case MVK_OP_vkCmdPushConstants: {
      MvkPushConstants push;
      uint64_t layout;
      if (RARE(h.size < RECORD_SIZE(push)) || RARE(h.size & 7))
        return p;
      memcpy(&push, in, sizeof(push));
      if (RARE(push.size > h.size - RECORD_SIZE(push)) ||
          RARE(!peek_handle(c0, push.layout, &layout))) {
        if (!replay_push_constants(c, buffer, in, h.size - sizeof(h)))
          return p;
        break;
      }
      fn->vkCmdPushConstants(buffer, (VkPipelineLayout)layout, push.stages,
                             push.offset, push.size, in + sizeof(push));
      break;
    }
    case MVK_OP_vkCmdBindDescriptorSets: {
      struct {
        MvkBindSets b;
        uint64_t set;
        uint32_t dynamic, pad;
      } one;
      uint64_t layout, set;
      if (RARE(h.size < RECORD_SIZE(one)) || RARE(h.size & 7))
        return p;
      memcpy(&one, in, sizeof(one));
      if (RARE(one.b.count != 1) || RARE(!one.b.has_sets) ||
          RARE(one.dynamic > (h.size - RECORD_SIZE(one)) / 4) ||
          RARE(!peek_handle(c0, one.b.layout, &layout)) ||
          RARE(!peek_handle(c0, one.set, &set))) {
        if (!replay_bind_sets(c, buffer, in, h.size - sizeof(h)))
          return p;
        break;
      }
      fn->vkCmdBindDescriptorSets(
        buffer, (VkPipelineBindPoint)one.b.point, (VkPipelineLayout)layout,
        one.b.first, 1, (const VkDescriptorSet *)&set, one.dynamic,
        (const uint32_t *)(in + sizeof(one)));
      break;
    }
    case MVK_OP_vkCmdPushDescriptorSet:
      if (!replay_push_descriptor(c, buffer, in, h.size - sizeof(h)))
        return p;
      break;
    case MVK_OP_vkCmdPushDataEXT:
      if (!replay_push_data(c, buffer, in, h.size - sizeof(h)))
        return p;
      break;
    case MVK_OP_vkCmdBindVertexBuffers2:
      if (h.size != RECORD_SIZE(MvkVertexBinding) ||
          !replay_vertex_binding(c, buffer, in))
        return p;
      break;
    case MVK_OP_vkCmdBindVertexBuffers:
      if (h.size != RECORD_SIZE(MvkVertexBuffer) ||
          !replay_vertex_buffer(c, buffer, in))
        return p;
      break;
    case MVK_OP_vkCmdBindIndexBuffer:
      if (h.size != RECORD_SIZE(MvkBindIndex) ||
          !replay_index_buffer(c, buffer, in))
        return p;
      break;
    case MVK_OP_vkCmdBindPipeline:
      if (h.size != RECORD_SIZE(MvkBindPipeline) ||
          !replay_pipeline(c, buffer, in))
        return p;
      break;
    case MVK_OP_vkCmdSetViewport:
      if (h.size != RECORD_SIZE(MvkViewport1) ||
          !replay_viewport(c, buffer, in))
        return p;
      break;
    case MVK_OP_vkCmdSetScissor:
      if (h.size != RECORD_SIZE(MvkScissor1) ||
          !replay_scissor(c, buffer, in))
        return p;
      break;
    default:
      return p;
    }
  }
  return p;
}

void mvk_run_stream(MvkStreamState *st, const MvkStreamPart *part)
{
    MvkConnection *c = st->conn;
    VkCommandBuffer buffer = st->buffer;
    const uint8_t *stream = part->data;
    size_t size = part->size;
    const MvkDispatch *fn = &c->fn;
    bool in_rendering = st->status.in_rendering;
    bool bad_gfx = st->status.bad_gfx;
    bool bad_comp = st->status.bad_comp;
    MvkCall call = {
        .in = {nullptr, nullptr, nullptr, 0, c, st->arena, 0, st->arena_size},
        .conn = c,
        .fn = fn,
        .command_buffer = buffer,
        .header = {.reply = MVK_NO_REPLY},
    };
    size_t at = 0;
    for (;;) {
        if (!bad_gfx && !bad_comp)
            at = (size_t)(replay_common(c, buffer, stream + at,
                                        stream + size) - stream);
        if (at + sizeof(MvkStreamCommand) > size)
            break;
        MvkStreamCommand h;
        memcpy(&h, stream + at, sizeof(h));
        if (__builtin_expect(h.size < sizeof(h) || (h.size & 7) || h.size > size - at, 0))
            break;
        const uint8_t *cmd_start = stream + at + sizeof(h);
        const uint8_t *cmd_end = stream + at + h.size;
        size_t payload = h.size - sizeof(h);

        call.header.op = h.op;
        call.header.size = h.size;
        call.in.start = cmd_start;
        call.in.p = cmd_start;
        call.in.end = cmd_end;
        call.in.error = 0;
        call.in.arena_used = 0;

        switch (h.op) {
        case MVK_OP_vkCmdBindPipeline: {
            uint32_t bp = mvk_get_u32(&call.in);
            uint64_t pid = mvk_get_u64(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                uint64_t handle = pid ? lookup(c, pid) : 0;
                if (__builtin_expect(pid && !handle, 0)) {
                    if (bp == VK_PIPELINE_BIND_POINT_GRAPHICS)
                        bad_gfx = true;
                    else if (bp == VK_PIPELINE_BIND_POINT_COMPUTE)
                        bad_comp = true;
                    at += h.size;
                    continue;
                }
                if (bp == VK_PIPELINE_BIND_POINT_GRAPHICS)
                    bad_gfx = false;
                else if (bp == VK_PIPELINE_BIND_POINT_COMPUTE)
                    bad_comp = false;
                if (__builtin_expect(fn->vkCmdBindPipeline != nullptr, 1))
                    fn->vkCmdBindPipeline(buffer, (VkPipelineBindPoint)bp, (VkPipeline)handle);
                else
                    mvk_unsupported(&call, "vkCmdBindPipeline");
                if (pid && bp == VK_PIPELINE_BIND_POINT_GRAPHICS && c->d12pipe)
                    mvk_d12pipe_touch(c, pid);
            }
            break;
        }
        case MVK_OP_vkCmdPushConstants:
          if (!fn->vkCmdPushConstants)
            mvk_unsupported(&call, "vkCmdPushConstants");
          else
            call.in.error = 1;
          break;
        case MVK_OP_vkCmdBindIndexBuffer: {
            VkBuffer ib = (VkBuffer)mvk_get_handle(&call.in, 0);
            VkDeviceSize off = (VkDeviceSize)mvk_get_u64(&call.in);
            VkIndexType it = (VkIndexType)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdBindIndexBuffer != nullptr, 1))
                    fn->vkCmdBindIndexBuffer(buffer, ib, off, it);
                else
                    mvk_unsupported(&call, "vkCmdBindIndexBuffer");
            }
            break;
        }
        case MVK_OP_vkCmdBindVertexBuffers: {
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(count <= 16u, 1)) {
                VkBuffer bufs[16];
                VkDeviceSize offs[16];
                const VkBuffer *pbufs = nullptr;
                const VkDeviceSize *poffs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < count; i++)
                        bufs[i] = (VkBuffer)mvk_get_handle(&call.in, 0);
                    pbufs = bufs;
                }
                if (mvk_get_u32(&call.in)) {
                    mvk_get_bytes(&call.in, offs, (size_t)count * sizeof(VkDeviceSize));
                    poffs = offs;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdBindVertexBuffers != nullptr, 1))
                        fn->vkCmdBindVertexBuffers(buffer, first, count, pbufs, poffs);
                    else
                        mvk_unsupported(&call, "vkCmdBindVertexBuffers");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdBeginRenderPass: {
            uint32_t pres = mvk_get_u32(&call.in);
            bool fast_ok = pres != 0 && mvk_get_u32(&call.in) == 0;
            VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            VkClearValue clears[8];
            if (fast_ok) {
                bi.renderPass = (VkRenderPass)mvk_get_handle(&call.in, 0);
                bi.framebuffer = (VkFramebuffer)mvk_get_handle(&call.in, 0);
                bi.renderArea.offset.x = (int32_t)mvk_get_u32(&call.in);
                bi.renderArea.offset.y = (int32_t)mvk_get_u32(&call.in);
                bi.renderArea.extent.width = mvk_get_u32(&call.in);
                bi.renderArea.extent.height = mvk_get_u32(&call.in);
                bi.clearValueCount = mvk_get_u32(&call.in);
                if (mvk_get_u32(&call.in)) {
                    if (bi.clearValueCount > 8u) {
                        fast_ok = false;
                    } else {
                        mvk_get_bytes(&call.in, clears, (size_t)bi.clearValueCount * sizeof(VkClearValue));
                        bi.pClearValues = clears;
                    }
                }
            }
            if (__builtin_expect(fast_ok, 1)) {
                VkSubpassContents contents = (VkSubpassContents)mvk_get_u32(&call.in);
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdBeginRenderPass != nullptr, 1))
                        fn->vkCmdBeginRenderPass(buffer, &bi, contents);
                    else
                        mvk_unsupported(&call, "vkCmdBeginRenderPass");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdEndRenderPass: {
            if (__builtin_expect(fn->vkCmdEndRenderPass != nullptr, 1))
                fn->vkCmdEndRenderPass(buffer);
            else
                mvk_unsupported(&call, "vkCmdEndRenderPass");
            break;
        }
        case MVK_OP_vkCmdPipelineBarrier: {
            VkPipelineStageFlags src_s = (VkPipelineStageFlags)mvk_get_u32(&call.in);
            VkPipelineStageFlags dst_s = (VkPipelineStageFlags)mvk_get_u32(&call.in);
            VkDependencyFlags dep_f = (VkDependencyFlags)mvk_get_u32(&call.in);
            uint32_t mb_n = mvk_get_u32(&call.in);
            bool fast_ok = true;
            VkMemoryBarrier mbs[8];
            VkBufferMemoryBarrier bbs[8];
            VkImageMemoryBarrier ibs[8];
            const VkMemoryBarrier *pmbs = nullptr;
            const VkBufferMemoryBarrier *pbbs = nullptr;
            const VkImageMemoryBarrier *pibs = nullptr;
            if (mvk_get_u32(&call.in)) {
                if (mb_n > 8u) {
                    fast_ok = false;
                } else {
                    for (uint32_t i = 0; i < mb_n; i++) {
                        if (mvk_get_u32(&call.in) != 0) {
                            fast_ok = false;
                            break;
                        }
                        mbs[i].sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                        mbs[i].pNext = nullptr;
                        mbs[i].srcAccessMask = (VkAccessFlags)mvk_get_u32(&call.in);
                        mbs[i].dstAccessMask = (VkAccessFlags)mvk_get_u32(&call.in);
                    }
                    pmbs = mbs;
                }
            }
            uint32_t bb_n = 0;
            if (fast_ok) {
                bb_n = mvk_get_u32(&call.in);
                if (mvk_get_u32(&call.in)) {
                    if (bb_n > 8u) {
                        fast_ok = false;
                    } else {
                        for (uint32_t i = 0; i < bb_n; i++) {
                            if (mvk_get_u32(&call.in) != 0) {
                                fast_ok = false;
                                break;
                            }
                            bbs[i].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                            bbs[i].pNext = nullptr;
                            bbs[i].srcAccessMask = (VkAccessFlags)mvk_get_u32(&call.in);
                            bbs[i].dstAccessMask = (VkAccessFlags)mvk_get_u32(&call.in);
                            bbs[i].srcQueueFamilyIndex = mvk_get_u32(&call.in);
                            bbs[i].dstQueueFamilyIndex = mvk_get_u32(&call.in);
                            bbs[i].buffer = (VkBuffer)mvk_get_handle(&call.in, 0);
                            bbs[i].offset = mvk_get_u64(&call.in);
                            bbs[i].size = mvk_get_u64(&call.in);
                        }
                        pbbs = bbs;
                    }
                }
            }
            uint32_t ib_n = 0;
            if (fast_ok) {
                ib_n = mvk_get_u32(&call.in);
                if (mvk_get_u32(&call.in)) {
                    if (ib_n > 8u) {
                        fast_ok = false;
                    } else {
                        for (uint32_t i = 0; i < ib_n; i++) {
                            if (mvk_get_u32(&call.in) != 0) {
                                fast_ok = false;
                                break;
                            }
                            ibs[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                            ibs[i].pNext = nullptr;
                            ibs[i].srcAccessMask = (VkAccessFlags)mvk_get_u32(&call.in);
                            ibs[i].dstAccessMask = (VkAccessFlags)mvk_get_u32(&call.in);
                            ibs[i].oldLayout = (VkImageLayout)mvk_get_u32(&call.in);
                            ibs[i].newLayout = (VkImageLayout)mvk_get_u32(&call.in);
                            ibs[i].srcQueueFamilyIndex = mvk_get_u32(&call.in);
                            ibs[i].dstQueueFamilyIndex = mvk_get_u32(&call.in);
                            ibs[i].image = (VkImage)mvk_get_handle(&call.in, 0);
                            ibs[i].subresourceRange.aspectMask = mvk_get_u32(&call.in);
                            ibs[i].subresourceRange.baseMipLevel = mvk_get_u32(&call.in);
                            ibs[i].subresourceRange.levelCount = mvk_get_u32(&call.in);
                            ibs[i].subresourceRange.baseArrayLayer = mvk_get_u32(&call.in);
                            ibs[i].subresourceRange.layerCount = mvk_get_u32(&call.in);
                        }
                        pibs = ibs;
                    }
                }
            }
            if (__builtin_expect(fast_ok, 1)) {
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdPipelineBarrier != nullptr, 1))
                        fn->vkCmdPipelineBarrier(buffer, src_s, dst_s, dep_f, mb_n, pmbs, bb_n, pbbs, ib_n, pibs);
                    else
                        mvk_unsupported(&call, "vkCmdPipelineBarrier");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdBindVertexBuffers2: {
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(count <= 16u, 1)) {
                VkBuffer bufs[16];
                VkDeviceSize offs[16], sizes[16], strides[16];
                VkBuffer *pbufs = nullptr;
                VkDeviceSize *poffs = nullptr, *psizes = nullptr, *pstrides = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < count; i++)
                        bufs[i] = (VkBuffer)mvk_get_handle(&call.in, 0);
                    pbufs = bufs;
                }
                if (mvk_get_u32(&call.in)) {
                    mvk_get_bytes(&call.in, offs, (size_t)count * sizeof(VkDeviceSize));
                    poffs = offs;
                }
                if (mvk_get_u32(&call.in)) {
                    mvk_get_bytes(&call.in, sizes, (size_t)count * sizeof(VkDeviceSize));
                    psizes = sizes;
                }
                if (mvk_get_u32(&call.in)) {
                    mvk_get_bytes(&call.in, strides, (size_t)count * sizeof(VkDeviceSize));
                    pstrides = strides;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdBindVertexBuffers2 != nullptr, 1))
                        fn->vkCmdBindVertexBuffers2(buffer, first, count, pbufs, poffs, psizes, pstrides);
                    else
                        mvk_unsupported(&call, "vkCmdBindVertexBuffers2");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdSetDescriptorBufferOffsetsEXT: {
            VkPipelineBindPoint bp = (VkPipelineBindPoint)mvk_get_u32(&call.in);
            VkPipelineLayout layout = (VkPipelineLayout)mvk_get_handle(&call.in, 0);
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(count <= 8u, 1)) {
                uint32_t idxs[8];
                VkDeviceSize offs[8];
                const uint32_t *pidxs = nullptr;
                const VkDeviceSize *poffs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    mvk_get_bytes(&call.in, idxs, (size_t)count * sizeof(uint32_t));
                    pidxs = idxs;
                }
                if (mvk_get_u32(&call.in)) {
                    mvk_get_bytes(&call.in, offs, (size_t)count * sizeof(VkDeviceSize));
                    poffs = offs;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdSetDescriptorBufferOffsetsEXT != nullptr, 1))
                        fn->vkCmdSetDescriptorBufferOffsetsEXT(buffer, bp, layout, first, count, pidxs, poffs);
                    else
                        mvk_unsupported(&call, "vkCmdSetDescriptorBufferOffsetsEXT");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdBindDescriptorBufferEmbeddedSamplersEXT: {
            VkPipelineBindPoint bp = (VkPipelineBindPoint)mvk_get_u32(&call.in);
            VkPipelineLayout layout = (VkPipelineLayout)mvk_get_handle(&call.in, 0);
            uint32_t set = mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdBindDescriptorBufferEmbeddedSamplersEXT != nullptr, 1))
                    fn->vkCmdBindDescriptorBufferEmbeddedSamplersEXT(buffer, bp, layout, set);
                else
                    mvk_unsupported(&call, "vkCmdBindDescriptorBufferEmbeddedSamplersEXT");
            }
            break;
        }
        case MVK_OP_vkCmdBindDescriptorSets: {
            VkPipelineBindPoint bp = (VkPipelineBindPoint)mvk_get_u32(&call.in);
            VkPipelineLayout layout = (VkPipelineLayout)mvk_get_handle(&call.in, 0);
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t scount = mvk_get_u32(&call.in);
            if (__builtin_expect(scount <= 8u, 1)) {
                VkDescriptorSet sets[8];
                uint32_t doffs[16];
                const VkDescriptorSet *psets = nullptr;
                const uint32_t *pdoffs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < scount; i++)
                        sets[i] = (VkDescriptorSet)mvk_get_handle(&call.in, 0);
                    psets = sets;
                }
                uint32_t dcount = mvk_get_u32(&call.in);
                if (__builtin_expect(dcount <= 16u, 1)) {
                    if (mvk_get_u32(&call.in)) {
                        mvk_get_bytes(&call.in, doffs, (size_t)dcount * sizeof(uint32_t));
                        pdoffs = doffs;
                    }
                    if (__builtin_expect(!call.in.error, 1)) {
                        if (__builtin_expect(fn->vkCmdBindDescriptorSets != nullptr, 1))
                            fn->vkCmdBindDescriptorSets(buffer, bp, layout, first, scount, psets, dcount, pdoffs);
                        else
                            mvk_unsupported(&call, "vkCmdBindDescriptorSets");
                    }
                    break;
                }
            }
            call.in.p = cmd_start;
            call.in.error = 0;
            mvk_generated_commands[h.op](&call);
            break;
        }
        case MVK_OP_vkCmdPipelineBarrier2: {
          if (payload == sizeof(MvkMemoryBarrier) &&
              fn->vkCmdPipelineBarrier2) {
            MvkMemoryBarrier m;
            memcpy(&m, cmd_start, sizeof(m));
            if (m.has_info && !m.info_chain && m.count == 1 &&
                m.has_barriers && !m.barrier_chain && !m.buffer_count &&
                !m.image_count) {
              VkMemoryBarrier2 barrier = {
                VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, nullptr,
                m.src_stage, m.src_access, m.dst_stage, m.dst_access
              };
              VkDependencyInfo info = {
                VK_STRUCTURE_TYPE_DEPENDENCY_INFO, nullptr, m.flags, 1, &barrier
              };
              fn->vkCmdPipelineBarrier2(buffer, &info);
              break;
            }
          }
            uint32_t pres = mvk_get_u32(&call.in);
            if (__builtin_expect(!pres, 0)) {
                if (!call.in.error && fn->vkCmdPipelineBarrier2)
                    fn->vkCmdPipelineBarrier2(buffer, nullptr);
                break;
            }
            bool fast_ok = (mvk_get_u32(&call.in) == 0);
            VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            VkMemoryBarrier2 mbs[8];
            VkBufferMemoryBarrier2 bbs[8];
            VkImageMemoryBarrier2 ibs[8];
            if (fast_ok) {
                dep.dependencyFlags = (VkDependencyFlags)mvk_get_u32(&call.in);
                dep.memoryBarrierCount = mvk_get_u32(&call.in);
                if (mvk_get_u32(&call.in)) {
                    if (dep.memoryBarrierCount > 8u) {
                        fast_ok = false;
                    } else {
                        for (uint32_t i = 0; i < dep.memoryBarrierCount; i++) {
                            if (mvk_get_u32(&call.in) != 0) {
                                fast_ok = false;
                                break;
                            }
                            mbs[i].sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
                            mbs[i].pNext = nullptr;
                            mbs[i].srcStageMask = mvk_get_u64(&call.in);
                            mbs[i].srcAccessMask = mvk_get_u64(&call.in);
                            mbs[i].dstStageMask = mvk_get_u64(&call.in);
                            mbs[i].dstAccessMask = mvk_get_u64(&call.in);
                        }
                        dep.pMemoryBarriers = mbs;
                    }
                }
            }
            if (fast_ok) {
                dep.bufferMemoryBarrierCount = mvk_get_u32(&call.in);
                if (mvk_get_u32(&call.in)) {
                    if (dep.bufferMemoryBarrierCount > 8u) {
                        fast_ok = false;
                    } else {
                        for (uint32_t i = 0; i < dep.bufferMemoryBarrierCount; i++) {
                            if (mvk_get_u32(&call.in) != 0) {
                                fast_ok = false;
                                break;
                            }
                            bbs[i].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                            bbs[i].pNext = nullptr;
                            bbs[i].srcStageMask = mvk_get_u64(&call.in);
                            bbs[i].srcAccessMask = mvk_get_u64(&call.in);
                            bbs[i].dstStageMask = mvk_get_u64(&call.in);
                            bbs[i].dstAccessMask = mvk_get_u64(&call.in);
                            bbs[i].srcQueueFamilyIndex = mvk_get_u32(&call.in);
                            bbs[i].dstQueueFamilyIndex = mvk_get_u32(&call.in);
                            bbs[i].buffer = (VkBuffer)mvk_get_handle(&call.in, 0);
                            bbs[i].offset = mvk_get_u64(&call.in);
                            bbs[i].size = mvk_get_u64(&call.in);
                        }
                        dep.pBufferMemoryBarriers = bbs;
                    }
                }
            }
            if (fast_ok) {
                dep.imageMemoryBarrierCount = mvk_get_u32(&call.in);
                if (mvk_get_u32(&call.in)) {
                    if (dep.imageMemoryBarrierCount > 8u) {
                        fast_ok = false;
                    } else {
                        for (uint32_t i = 0; i < dep.imageMemoryBarrierCount; i++) {
                            if (mvk_get_u32(&call.in) != 0) {
                                fast_ok = false;
                                break;
                            }
                            ibs[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                            ibs[i].pNext = nullptr;
                            ibs[i].srcStageMask = mvk_get_u64(&call.in);
                            ibs[i].srcAccessMask = mvk_get_u64(&call.in);
                            ibs[i].dstStageMask = mvk_get_u64(&call.in);
                            ibs[i].dstAccessMask = mvk_get_u64(&call.in);
                            ibs[i].oldLayout = (VkImageLayout)mvk_get_u32(&call.in);
                            ibs[i].newLayout = (VkImageLayout)mvk_get_u32(&call.in);
                            ibs[i].srcQueueFamilyIndex = mvk_get_u32(&call.in);
                            ibs[i].dstQueueFamilyIndex = mvk_get_u32(&call.in);
                            ibs[i].image = (VkImage)mvk_get_handle(&call.in, 0);
                            ibs[i].subresourceRange.aspectMask = mvk_get_u32(&call.in);
                            ibs[i].subresourceRange.baseMipLevel = mvk_get_u32(&call.in);
                            ibs[i].subresourceRange.levelCount = mvk_get_u32(&call.in);
                            ibs[i].subresourceRange.baseArrayLayer = mvk_get_u32(&call.in);
                            ibs[i].subresourceRange.layerCount = mvk_get_u32(&call.in);
                        }
                        dep.pImageMemoryBarriers = ibs;
                    }
                }
            }
            if (__builtin_expect(fast_ok, 1)) {
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdPipelineBarrier2 != nullptr, 1))
                        fn->vkCmdPipelineBarrier2(buffer, &dep);
                    else
                        mvk_unsupported(&call, "vkCmdPipelineBarrier2");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdClearColorImage: {
            VkImage img = (VkImage)mvk_get_handle(&call.in, 0);
            VkImageLayout layout = (VkImageLayout)mvk_get_u32(&call.in);
            VkClearColorValue color;
            const VkClearColorValue *pcolor = nullptr;
            if (mvk_get_u32(&call.in)) {
                mvk_get_bytes(&call.in, &color, sizeof(color));
                pcolor = &color;
            }
            uint32_t rcount = mvk_get_u32(&call.in);
            if (__builtin_expect(rcount <= 4u, 1)) {
                VkImageSubresourceRange ranges[4];
                const VkImageSubresourceRange *pranges = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < rcount; i++) {
                        ranges[i].aspectMask = mvk_get_u32(&call.in);
                        ranges[i].baseMipLevel = mvk_get_u32(&call.in);
                        ranges[i].levelCount = mvk_get_u32(&call.in);
                        ranges[i].baseArrayLayer = mvk_get_u32(&call.in);
                        ranges[i].layerCount = mvk_get_u32(&call.in);
                    }
                    pranges = ranges;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdClearColorImage != nullptr, 1))
                        fn->vkCmdClearColorImage(buffer, img, layout, pcolor, rcount, pranges);
                    else
                        mvk_unsupported(&call, "vkCmdClearColorImage");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdCopyBuffer: {
            VkBuffer src = (VkBuffer)mvk_get_handle(&call.in, 0);
            VkBuffer dst = (VkBuffer)mvk_get_handle(&call.in, 0);
            uint32_t rcount = mvk_get_u32(&call.in);
            if (__builtin_expect(rcount <= 16u, 1)) {
                VkBufferCopy regs[16];
                const VkBufferCopy *pregs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < rcount; i++) {
                        regs[i].srcOffset = mvk_get_u64(&call.in);
                        regs[i].dstOffset = mvk_get_u64(&call.in);
                        regs[i].size = mvk_get_u64(&call.in);
                    }
                    pregs = regs;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdCopyBuffer != nullptr, 1))
                        fn->vkCmdCopyBuffer(buffer, src, dst, rcount, pregs);
                    else
                        mvk_unsupported(&call, "vkCmdCopyBuffer");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdWriteTimestamp2: {
            VkPipelineStageFlags2 stage = mvk_get_u64(&call.in);
            VkQueryPool qp = (VkQueryPool)mvk_get_handle(&call.in, 0);
            uint32_t query = mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdWriteTimestamp2 != nullptr, 1))
                    fn->vkCmdWriteTimestamp2(buffer, stage, qp, query);
                else
                    mvk_unsupported(&call, "vkCmdWriteTimestamp2");
            }
            break;
        }
        case MVK_OP_vkCmdResetQueryPool: {
            VkQueryPool qp = (VkQueryPool)mvk_get_handle(&call.in, 0);
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdResetQueryPool != nullptr, 1))
                    fn->vkCmdResetQueryPool(buffer, qp, first, count);
                else
                    mvk_unsupported(&call, "vkCmdResetQueryPool");
            }
            break;
        }
        case MVK_OP_vkCmdCopyQueryPoolResults: {
            VkQueryPool qp = (VkQueryPool)mvk_get_handle(&call.in, 0);
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t count = mvk_get_u32(&call.in);
            VkBuffer dst = (VkBuffer)mvk_get_handle(&call.in, 0);
            VkDeviceSize off = mvk_get_u64(&call.in);
            VkDeviceSize stride = mvk_get_u64(&call.in);
            VkQueryResultFlags flags = mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdCopyQueryPoolResults != nullptr, 1))
                    fn->vkCmdCopyQueryPoolResults(buffer, qp, first, count, dst, off, stride, flags);
                else
                    mvk_unsupported(&call, "vkCmdCopyQueryPoolResults");
            }
            break;
        }
        case MVK_OP_vkCmdSetViewport: {
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(count <= 8u, 1)) {
                VkViewport vps[8];
                const VkViewport *pvps = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < count; i++) {
                        vps[i].x = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].y = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].width = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].height = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].minDepth = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].maxDepth = mvk_bits_f32(mvk_get_u32(&call.in));
                    }
                    pvps = vps;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdSetViewport != nullptr, 1))
                        fn->vkCmdSetViewport(buffer, first, count, pvps);
                    else
                        mvk_unsupported(&call, "vkCmdSetViewport");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdSetViewportWithCount: {
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(count <= 8u, 1)) {
                VkViewport vps[8];
                const VkViewport *pvps = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < count; i++) {
                        vps[i].x = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].y = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].width = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].height = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].minDepth = mvk_bits_f32(mvk_get_u32(&call.in));
                        vps[i].maxDepth = mvk_bits_f32(mvk_get_u32(&call.in));
                    }
                    pvps = vps;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdSetViewportWithCount != nullptr, 1))
                        fn->vkCmdSetViewportWithCount(buffer, count, pvps);
                    else
                        mvk_unsupported(&call, "vkCmdSetViewportWithCount");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdSetScissor: {
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(count <= 8u, 1)) {
                VkRect2D scs[8];
                const VkRect2D *pscs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < count; i++) {
                        scs[i].offset.x = (int32_t)mvk_get_u32(&call.in);
                        scs[i].offset.y = (int32_t)mvk_get_u32(&call.in);
                        scs[i].extent.width = mvk_get_u32(&call.in);
                        scs[i].extent.height = mvk_get_u32(&call.in);
                    }
                    pscs = scs;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdSetScissor != nullptr, 1))
                        fn->vkCmdSetScissor(buffer, first, count, pscs);
                    else
                        mvk_unsupported(&call, "vkCmdSetScissor");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdSetScissorWithCount: {
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(count <= 8u, 1)) {
                VkRect2D scs[8];
                const VkRect2D *pscs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < count; i++) {
                        scs[i].offset.x = (int32_t)mvk_get_u32(&call.in);
                        scs[i].offset.y = (int32_t)mvk_get_u32(&call.in);
                        scs[i].extent.width = mvk_get_u32(&call.in);
                        scs[i].extent.height = mvk_get_u32(&call.in);
                    }
                    pscs = scs;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdSetScissorWithCount != nullptr, 1))
                        fn->vkCmdSetScissorWithCount(buffer, count, pscs);
                    else
                        mvk_unsupported(&call, "vkCmdSetScissorWithCount");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdEndRendering: {
            if (__builtin_expect(fn->vkCmdEndRendering != nullptr, 1)) {
                fn->vkCmdEndRendering(buffer);
                in_rendering = false;
            } else {
                mvk_unsupported(&call, "vkCmdEndRendering");
            }
            break;
        }
        case MVK_OP_vkCmdBeginRendering: {
            uint32_t pres = mvk_get_u32(&call.in);
            if (__builtin_expect(!pres, 0)) {
                if (!call.in.error && fn->vkCmdBeginRendering) {
                    fn->vkCmdBeginRendering(buffer, nullptr);
                    in_rendering = true;
                }
                break;
            }
            bool fast_ok = (mvk_get_u32(&call.in) == 0);
            VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
            VkRenderingAttachmentInfo cols[8];
            VkRenderingAttachmentInfo depth, stencil;
            if (fast_ok) {
                ri.flags = (VkRenderingFlags)mvk_get_u32(&call.in);
                ri.renderArea.offset.x = (int32_t)mvk_get_u32(&call.in);
                ri.renderArea.offset.y = (int32_t)mvk_get_u32(&call.in);
                ri.renderArea.extent.width = mvk_get_u32(&call.in);
                ri.renderArea.extent.height = mvk_get_u32(&call.in);
                ri.layerCount = mvk_get_u32(&call.in);
                ri.viewMask = mvk_get_u32(&call.in);
                ri.colorAttachmentCount = mvk_get_u32(&call.in);
                if (mvk_get_u32(&call.in)) {
                    if (ri.colorAttachmentCount > 8u) {
                        fast_ok = false;
                    } else {
                        for (uint32_t i = 0; i < ri.colorAttachmentCount; i++) {
                            if (mvk_get_u32(&call.in) != 0) {
                                fast_ok = false;
                                break;
                            }
                            cols[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                            cols[i].pNext = nullptr;
                            cols[i].imageView = (VkImageView)mvk_get_handle(&call.in, 0);
                            cols[i].imageLayout = (VkImageLayout)mvk_get_u32(&call.in);
                            cols[i].resolveMode = (VkResolveModeFlagBits)mvk_get_u32(&call.in);
                            cols[i].resolveImageView = (VkImageView)mvk_get_handle(&call.in, 0);
                            cols[i].resolveImageLayout = (VkImageLayout)mvk_get_u32(&call.in);
                            cols[i].loadOp = (VkAttachmentLoadOp)mvk_get_u32(&call.in);
                            cols[i].storeOp = (VkAttachmentStoreOp)mvk_get_u32(&call.in);
                            mvk_get_bytes(&call.in, &cols[i].clearValue, sizeof(cols[i].clearValue));
                        }
                        ri.pColorAttachments = cols;
                    }
                }
            }
            if (fast_ok && mvk_get_u32(&call.in)) {
                if (mvk_get_u32(&call.in) != 0) {
                    fast_ok = false;
                } else {
                    depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    depth.pNext = nullptr;
                    depth.imageView = (VkImageView)mvk_get_handle(&call.in, 0);
                    depth.imageLayout = (VkImageLayout)mvk_get_u32(&call.in);
                    depth.resolveMode = (VkResolveModeFlagBits)mvk_get_u32(&call.in);
                    depth.resolveImageView = (VkImageView)mvk_get_handle(&call.in, 0);
                    depth.resolveImageLayout = (VkImageLayout)mvk_get_u32(&call.in);
                    depth.loadOp = (VkAttachmentLoadOp)mvk_get_u32(&call.in);
                    depth.storeOp = (VkAttachmentStoreOp)mvk_get_u32(&call.in);
                    mvk_get_bytes(&call.in, &depth.clearValue, sizeof(depth.clearValue));
                    ri.pDepthAttachment = &depth;
                }
            }
            if (fast_ok && mvk_get_u32(&call.in)) {
                if (mvk_get_u32(&call.in) != 0) {
                    fast_ok = false;
                } else {
                    stencil.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    stencil.pNext = nullptr;
                    stencil.imageView = (VkImageView)mvk_get_handle(&call.in, 0);
                    stencil.imageLayout = (VkImageLayout)mvk_get_u32(&call.in);
                    stencil.resolveMode = (VkResolveModeFlagBits)mvk_get_u32(&call.in);
                    stencil.resolveImageView = (VkImageView)mvk_get_handle(&call.in, 0);
                    stencil.resolveImageLayout = (VkImageLayout)mvk_get_u32(&call.in);
                    stencil.loadOp = (VkAttachmentLoadOp)mvk_get_u32(&call.in);
                    stencil.storeOp = (VkAttachmentStoreOp)mvk_get_u32(&call.in);
                    mvk_get_bytes(&call.in, &stencil.clearValue, sizeof(stencil.clearValue));
                    ri.pStencilAttachment = &stencil;
                }
            }
            if (__builtin_expect(fast_ok, 1)) {
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdBeginRendering != nullptr, 1)) {
                        fn->vkCmdBeginRendering(buffer, &ri);
                        in_rendering = true;
                    } else {
                        mvk_unsupported(&call, "vkCmdBeginRendering");
                    }
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
                if (!call.in.error)
                    in_rendering = true;
            }
            break;
        }
        case MVK_OP_vkCmdCopyBufferToImage: {
            VkBuffer src = (VkBuffer)mvk_get_handle(&call.in, 0);
            VkImage dst = (VkImage)mvk_get_handle(&call.in, 0);
            VkImageLayout layout = (VkImageLayout)mvk_get_u32(&call.in);
            uint32_t rcount = mvk_get_u32(&call.in);
            if (__builtin_expect(rcount <= 8u, 1)) {
                VkBufferImageCopy regs[8];
                const VkBufferImageCopy *pregs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < rcount; i++) {
                        regs[i].bufferOffset = mvk_get_u64(&call.in);
                        regs[i].bufferRowLength = mvk_get_u32(&call.in);
                        regs[i].bufferImageHeight = mvk_get_u32(&call.in);
                        regs[i].imageSubresource.aspectMask = mvk_get_u32(&call.in);
                        regs[i].imageSubresource.mipLevel = mvk_get_u32(&call.in);
                        regs[i].imageSubresource.baseArrayLayer = mvk_get_u32(&call.in);
                        regs[i].imageSubresource.layerCount = mvk_get_u32(&call.in);
                        regs[i].imageOffset.x = (int32_t)mvk_get_u32(&call.in);
                        regs[i].imageOffset.y = (int32_t)mvk_get_u32(&call.in);
                        regs[i].imageOffset.z = (int32_t)mvk_get_u32(&call.in);
                        regs[i].imageExtent.width = mvk_get_u32(&call.in);
                        regs[i].imageExtent.height = mvk_get_u32(&call.in);
                        regs[i].imageExtent.depth = mvk_get_u32(&call.in);
                    }
                    pregs = regs;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdCopyBufferToImage != nullptr, 1))
                        fn->vkCmdCopyBufferToImage(buffer, src, dst, layout, rcount, pregs);
                    else
                        mvk_unsupported(&call, "vkCmdCopyBufferToImage");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdCopyImageToBuffer: {
            VkImage src = (VkImage)mvk_get_handle(&call.in, 0);
            VkImageLayout layout = (VkImageLayout)mvk_get_u32(&call.in);
            VkBuffer dst = (VkBuffer)mvk_get_handle(&call.in, 0);
            uint32_t rcount = mvk_get_u32(&call.in);
            if (__builtin_expect(rcount <= 8u, 1)) {
                VkBufferImageCopy regs[8];
                const VkBufferImageCopy *pregs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < rcount; i++) {
                        regs[i].bufferOffset = mvk_get_u64(&call.in);
                        regs[i].bufferRowLength = mvk_get_u32(&call.in);
                        regs[i].bufferImageHeight = mvk_get_u32(&call.in);
                        regs[i].imageSubresource.aspectMask = mvk_get_u32(&call.in);
                        regs[i].imageSubresource.mipLevel = mvk_get_u32(&call.in);
                        regs[i].imageSubresource.baseArrayLayer = mvk_get_u32(&call.in);
                        regs[i].imageSubresource.layerCount = mvk_get_u32(&call.in);
                        regs[i].imageOffset.x = (int32_t)mvk_get_u32(&call.in);
                        regs[i].imageOffset.y = (int32_t)mvk_get_u32(&call.in);
                        regs[i].imageOffset.z = (int32_t)mvk_get_u32(&call.in);
                        regs[i].imageExtent.width = mvk_get_u32(&call.in);
                        regs[i].imageExtent.height = mvk_get_u32(&call.in);
                        regs[i].imageExtent.depth = mvk_get_u32(&call.in);
                    }
                    pregs = regs;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdCopyImageToBuffer != nullptr, 1))
                        fn->vkCmdCopyImageToBuffer(buffer, src, layout, dst, rcount, pregs);
                    else
                        mvk_unsupported(&call, "vkCmdCopyImageToBuffer");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdCopyImage: {
            VkImage src = (VkImage)mvk_get_handle(&call.in, 0);
            VkImageLayout sl = (VkImageLayout)mvk_get_u32(&call.in);
            VkImage dst = (VkImage)mvk_get_handle(&call.in, 0);
            VkImageLayout dl = (VkImageLayout)mvk_get_u32(&call.in);
            uint32_t rcount = mvk_get_u32(&call.in);
            if (__builtin_expect(rcount <= 8u, 1)) {
                VkImageCopy regs[8];
                const VkImageCopy *pregs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < rcount; i++) {
                        regs[i].srcSubresource.aspectMask = mvk_get_u32(&call.in);
                        regs[i].srcSubresource.mipLevel = mvk_get_u32(&call.in);
                        regs[i].srcSubresource.baseArrayLayer = mvk_get_u32(&call.in);
                        regs[i].srcSubresource.layerCount = mvk_get_u32(&call.in);
                        regs[i].srcOffset.x = (int32_t)mvk_get_u32(&call.in);
                        regs[i].srcOffset.y = (int32_t)mvk_get_u32(&call.in);
                        regs[i].srcOffset.z = (int32_t)mvk_get_u32(&call.in);
                        regs[i].dstSubresource.aspectMask = mvk_get_u32(&call.in);
                        regs[i].dstSubresource.mipLevel = mvk_get_u32(&call.in);
                        regs[i].dstSubresource.baseArrayLayer = mvk_get_u32(&call.in);
                        regs[i].dstSubresource.layerCount = mvk_get_u32(&call.in);
                        regs[i].dstOffset.x = (int32_t)mvk_get_u32(&call.in);
                        regs[i].dstOffset.y = (int32_t)mvk_get_u32(&call.in);
                        regs[i].dstOffset.z = (int32_t)mvk_get_u32(&call.in);
                        regs[i].extent.width = mvk_get_u32(&call.in);
                        regs[i].extent.height = mvk_get_u32(&call.in);
                        regs[i].extent.depth = mvk_get_u32(&call.in);
                    }
                    pregs = regs;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdCopyImage != nullptr, 1))
                        fn->vkCmdCopyImage(buffer, src, sl, dst, dl, rcount, pregs);
                    else
                        mvk_unsupported(&call, "vkCmdCopyImage");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdBlitImage: {
            VkImage src = (VkImage)mvk_get_handle(&call.in, 0);
            VkImageLayout sl = (VkImageLayout)mvk_get_u32(&call.in);
            VkImage dst = (VkImage)mvk_get_handle(&call.in, 0);
            VkImageLayout dl = (VkImageLayout)mvk_get_u32(&call.in);
            uint32_t rcount = mvk_get_u32(&call.in);
            if (__builtin_expect(rcount <= 8u, 1)) {
                VkImageBlit regs[8];
                const VkImageBlit *pregs = nullptr;
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < rcount; i++) {
                        regs[i].srcSubresource.aspectMask = mvk_get_u32(&call.in);
                        regs[i].srcSubresource.mipLevel = mvk_get_u32(&call.in);
                        regs[i].srcSubresource.baseArrayLayer = mvk_get_u32(&call.in);
                        regs[i].srcSubresource.layerCount = mvk_get_u32(&call.in);
                        mvk_get_bytes(&call.in, regs[i].srcOffsets, sizeof(regs[i].srcOffsets));
                        regs[i].dstSubresource.aspectMask = mvk_get_u32(&call.in);
                        regs[i].dstSubresource.mipLevel = mvk_get_u32(&call.in);
                        regs[i].dstSubresource.baseArrayLayer = mvk_get_u32(&call.in);
                        regs[i].dstSubresource.layerCount = mvk_get_u32(&call.in);
                        mvk_get_bytes(&call.in, regs[i].dstOffsets, sizeof(regs[i].dstOffsets));
                    }
                    pregs = regs;
                }
                VkFilter filter = (VkFilter)mvk_get_u32(&call.in);
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdBlitImage != nullptr, 1))
                        fn->vkCmdBlitImage(buffer, src, sl, dst, dl, rcount, pregs, filter);
                    else
                        mvk_unsupported(&call, "vkCmdBlitImage");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdPushDescriptorSet: {
            VkPipelineBindPoint bp = (VkPipelineBindPoint)mvk_get_u32(&call.in);
            VkPipelineLayout layout = (VkPipelineLayout)mvk_get_handle(&call.in, 0);
            uint32_t set = mvk_get_u32(&call.in);
            uint32_t wcount = mvk_get_u32(&call.in);
            uint32_t pres = mvk_get_u32(&call.in);
            bool fast_ok = !pres || wcount <= 16u;
            VkWriteDescriptorSet writes[16];
            VkDescriptorBufferInfo bufs[16];
            if (fast_ok && pres) {
                for (uint32_t i = 0; i < wcount; i++) {
                    if (mvk_get_u32(&call.in) != 0) {
                        fast_ok = false;
                        break;
                    }
                    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[i].pNext = nullptr;
                    writes[i].dstSet = (VkDescriptorSet)mvk_get_handle(&call.in, 0);
                    writes[i].dstBinding = mvk_get_u32(&call.in);
                    writes[i].dstArrayElement = mvk_get_u32(&call.in);
                    writes[i].descriptorCount = mvk_get_u32(&call.in);
                    writes[i].descriptorType = (VkDescriptorType)mvk_get_u32(&call.in);
                    writes[i].pImageInfo = nullptr;
                    writes[i].pBufferInfo = nullptr;
                    writes[i].pTexelBufferView = nullptr;
                    uint32_t has_img = mvk_get_u32(&call.in);
                    if (has_img || writes[i].descriptorCount != 1u) {
                        fast_ok = false;
                        break;
                    }
                    if (mvk_get_u32(&call.in)) {
                        bufs[i].buffer = (VkBuffer)mvk_get_handle(&call.in, 0);
                        bufs[i].offset = mvk_get_u64(&call.in);
                        bufs[i].range = mvk_get_u64(&call.in);
                        writes[i].pBufferInfo = &bufs[i];
                    }
                    if (mvk_get_u32(&call.in)) {
                        fast_ok = false;
                        break;
                    }
                }
            }
            if (__builtin_expect(fast_ok, 1)) {
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdPushDescriptorSet != nullptr, 1))
                        fn->vkCmdPushDescriptorSet(buffer, bp, layout, set, wcount, pres ? writes : nullptr);
                    else
                        mvk_unsupported(&call, "vkCmdPushDescriptorSet");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdBindShadersEXT: {
            uint32_t scount = mvk_get_u32(&call.in);
            if (__builtin_expect(scount <= 8u, 1)) {
                VkShaderStageFlagBits stages[8];
                VkShaderEXT shaders[8];
                const VkShaderStageFlagBits *pstages = nullptr;
                const VkShaderEXT *pshaders = nullptr;
                if (mvk_get_u32(&call.in)) {
                    mvk_get_bytes(&call.in, stages, (size_t)scount * sizeof(VkShaderStageFlagBits));
                    pstages = stages;
                }
                if (mvk_get_u32(&call.in)) {
                    for (uint32_t i = 0; i < scount; i++)
                        shaders[i] = (VkShaderEXT)mvk_get_handle(&call.in, 0);
                    pshaders = shaders;
                }
                if (__builtin_expect(!call.in.error, 1)) {
                    if (__builtin_expect(fn->vkCmdBindShadersEXT != nullptr, 1))
                        fn->vkCmdBindShadersEXT(buffer, scount, pstages, pshaders);
                    else
                        mvk_unsupported(&call, "vkCmdBindShadersEXT");
                }
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdSetCullMode: {
            VkCullModeFlags cm = (VkCullModeFlags)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error && fn->vkCmdSetCullMode, 1))
                fn->vkCmdSetCullMode(buffer, cm);
            break;
        }
        case MVK_OP_vkCmdSetFrontFace: {
            VkFrontFace ff = (VkFrontFace)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error && fn->vkCmdSetFrontFace, 1))
                fn->vkCmdSetFrontFace(buffer, ff);
            break;
        }
        case MVK_OP_vkCmdSetDepthTestEnable: {
            VkBool32 en = (VkBool32)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error && fn->vkCmdSetDepthTestEnable, 1))
                fn->vkCmdSetDepthTestEnable(buffer, en);
            break;
        }
        case MVK_OP_vkCmdSetDepthWriteEnable: {
            VkBool32 en = (VkBool32)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error && fn->vkCmdSetDepthWriteEnable, 1))
                fn->vkCmdSetDepthWriteEnable(buffer, en);
            break;
        }
        case MVK_OP_vkCmdSetDepthCompareOp: {
            VkCompareOp op = (VkCompareOp)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error && fn->vkCmdSetDepthCompareOp, 1))
                fn->vkCmdSetDepthCompareOp(buffer, op);
            break;
        }
        case MVK_OP_vkCmdSetStencilTestEnable: {
            VkBool32 en = (VkBool32)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error && fn->vkCmdSetStencilTestEnable, 1))
                fn->vkCmdSetStencilTestEnable(buffer, en);
            break;
        }
        case MVK_OP_vkCmdSetRasterizerDiscardEnable: {
            VkBool32 en = (VkBool32)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error && fn->vkCmdSetRasterizerDiscardEnable, 1))
                fn->vkCmdSetRasterizerDiscardEnable(buffer, en);
            break;
        }
        case MVK_OP_vkCmdSetDepthBiasEnable: {
            VkBool32 en = (VkBool32)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error && fn->vkCmdSetDepthBiasEnable, 1))
                fn->vkCmdSetDepthBiasEnable(buffer, en);
            break;
        }
        case MVK_OP_vkCmdSetColorBlendEnableEXT: {
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(count <= 8u, 1)) {
                VkBool32 ens[8];
                const VkBool32 *pens = nullptr;
                if (mvk_get_u32(&call.in)) {
                    mvk_get_bytes(&call.in, ens, (size_t)count * sizeof(VkBool32));
                    pens = ens;
                }
                if (__builtin_expect(!call.in.error && fn->vkCmdSetColorBlendEnableEXT, 1))
                    fn->vkCmdSetColorBlendEnableEXT(buffer, first, count, pens);
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdSetColorWriteMaskEXT: {
            uint32_t first = mvk_get_u32(&call.in);
            uint32_t count = mvk_get_u32(&call.in);
            if (__builtin_expect(count <= 8u, 1)) {
                VkColorComponentFlags ms[8];
                const VkColorComponentFlags *pms = nullptr;
                if (mvk_get_u32(&call.in)) {
                    mvk_get_bytes(&call.in, ms, (size_t)count * sizeof(VkColorComponentFlags));
                    pms = ms;
                }
                if (__builtin_expect(!call.in.error && fn->vkCmdSetColorWriteMaskEXT, 1))
                    fn->vkCmdSetColorWriteMaskEXT(buffer, first, count, pms);
            } else {
                call.in.p = cmd_start;
                call.in.error = 0;
                mvk_generated_commands[h.op](&call);
            }
            break;
        }
        case MVK_OP_vkCmdSetPrimitiveTopology: {
            VkPrimitiveTopology topo = (VkPrimitiveTopology)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdSetPrimitiveTopology != nullptr, 1))
                    fn->vkCmdSetPrimitiveTopology(buffer, topo);
                else
                    mvk_unsupported(&call, "vkCmdSetPrimitiveTopology");
            }
            break;
        }
        case MVK_OP_vkCmdSetPrimitiveRestartEnable: {
            VkBool32 en = (VkBool32)mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdSetPrimitiveRestartEnable != nullptr, 1))
                    fn->vkCmdSetPrimitiveRestartEnable(buffer, en);
                else
                    mvk_unsupported(&call, "vkCmdSetPrimitiveRestartEnable");
            }
            break;
        }
        case MVK_OP_vkCmdDrawIndexedIndirect: {
            if (__builtin_expect(bad_gfx, 0)) {
                at += h.size;
                continue;
            }
            VkBuffer buf = (VkBuffer)mvk_get_handle(&call.in, 0);
            VkDeviceSize off = mvk_get_u64(&call.in);
            uint32_t cnt = mvk_get_u32(&call.in);
            uint32_t stride = mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdDrawIndexedIndirect != nullptr, 1))
                    fn->vkCmdDrawIndexedIndirect(buffer, buf, off, cnt, stride);
                else
                    mvk_unsupported(&call, "vkCmdDrawIndexedIndirect");
            }
            break;
        }
        case MVK_OP_vkCmdDrawIndirect: {
            if (__builtin_expect(bad_gfx, 0)) {
                at += h.size;
                continue;
            }
            VkBuffer buf = (VkBuffer)mvk_get_handle(&call.in, 0);
            VkDeviceSize off = mvk_get_u64(&call.in);
            uint32_t cnt = mvk_get_u32(&call.in);
            uint32_t stride = mvk_get_u32(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdDrawIndirect != nullptr, 1))
                    fn->vkCmdDrawIndirect(buffer, buf, off, cnt, stride);
                else
                    mvk_unsupported(&call, "vkCmdDrawIndirect");
            }
            break;
        }
        case MVK_OP_vkCmdDispatchIndirect: {
            if (__builtin_expect(bad_comp, 0)) {
                at += h.size;
                continue;
            }
            VkBuffer buf = (VkBuffer)mvk_get_handle(&call.in, 0);
            VkDeviceSize off = mvk_get_u64(&call.in);
            if (__builtin_expect(!call.in.error, 1)) {
                if (__builtin_expect(fn->vkCmdDispatchIndirect != nullptr, 1))
                    fn->vkCmdDispatchIndirect(buffer, buf, off);
                else
                    mvk_unsupported(&call, "vkCmdDispatchIndirect");
            }
            break;
        }
        default:
            if (__builtin_expect(bad_gfx | bad_comp, 0) &&
                ((bad_gfx && is_gfx_draw_op(h.op)) || (bad_comp && is_comp_dispatch_op(h.op)) ||
                 h.op == MVK_OP_vkCmdExecuteGeneratedCommandsEXT)) {
                at += h.size;
                continue;
            }
            if (__builtin_expect(h.op > MVK_OP_NONE && h.op < MVK_OP_GENERATED_COUNT && mvk_generated_commands[h.op], 1)) {
                mvk_generated_commands[h.op](&call);
                if (!call.in.error) {
                    if (h.op == MVK_OP_vkCmdBeginRendering)
                        in_rendering = true;
                    else if (h.op == MVK_OP_vkCmdEndRendering || h.op == MVK_OP_vkCmdEndRendering2KHR)
                        in_rendering = false;
                }
            } else {
                mime_warn("vulkan: unknown recorded command %#x", h.op);
            }
            break;
        }

        /* stop recording after a decode failure: later commands may depend on it and crash the driver. */
        if (__builtin_expect(call.in.error, 0)) {
            mime_warn("vulkan: the rest of a command buffer is dropped");
            if (in_rendering && fn->vkCmdEndRendering) {
                fn->vkCmdEndRendering(buffer);
                in_rendering = false;
            }
            st->status.failed = true;
            break;
        }
        at += h.size;
    }
    st->status.in_rendering = in_rendering;
    st->status.bad_gfx = bad_gfx;
    st->status.bad_comp = bad_comp;
}

/* Generated commands carry a device, queue or physical device first.
 * Only a second logical device needs a lookup outside the root context. */
static MvkConnection **find_device(MvkCall *call)
{
  MvkConnection *root = call->conn;
  uint64_t id = call->header.device;
  if (call->header.op < MVK_OP_GENERATED_COUNT) {
    MvkDecoder peek = call->in;
    id = mvk_get_u64(&peek);
  }
  if (!id || id == root->device_id)
    return nullptr;

  for (MvkConnection **link = &root->next_device; *link;
       link = &(*link)->next_device) {
    MvkConnection *c = *link;
    if (c->device_id == id)
      return link;
    for (uint32_t i = 0; i < c->queue_count; i++)
      if (c->queues[i].id == id)
        return link;
  }
  return nullptr;
}

static void dispatch_call(MvkCall *call)
{
  MvkConnection *root = call->conn;
  MvkConnection **link = nullptr;
  if (__builtin_expect(root->next_device != nullptr, 0))
    link = find_device(call);

  MvkConnection *c = link ? *link : root;
  if (call->header.device && call->header.device != c->device_id) {
    mvk_malformed(call, "logical device");
    return;
  }
  call->conn = call->in.owner = c;
  call->fn = &c->fn;
  if (call->header.op != MVK_OP_DESTROY_DEVICE) {
    run_call(call);
    return;
  }

  /* Keep the presenter alive while a screen read drains its queue. */
  pthread_mutex_lock(&root->devices_lock);
  run_call(call);
  bool remove = link && !c->device;
  if (remove)
    *link = c->next_device;
  pthread_mutex_unlock(&root->devices_lock);
  if (remove) {
    mvk_video_enter(root);
    free_device_context(c);
  }
}

/* Averages in the wait since from, a long one as 4 ms. */
static void note_gap(uint32_t *gap, uint64_t from)
{
  uint64_t took = mime_now_ns() - from;
  uint32_t last = took < 4000000u ? (uint32_t)took : 4000000u;
  *gap = *gap ? *gap - *gap / 4 + last / 4 : last;
}

static void *connection_main(void *arg)
{
    MvkConnection *c = arg;
    mime_set_thread_name("mime-vulkan");
    MvkHeader *h = c->header;
    uint64_t get = h->get;
    uint64_t published_get = get;
    uint64_t last_serial = h->done;
    uint32_t busy_calls = 0;
    uint32_t burst_calls = 0;
    uint32_t spin_ns = 0;
    /* how long the next call usually takes to come after one of each kind. */
    uint32_t gaps[16] = {0}, *gap = gaps;
    bool saw_present = false;
    for (;;) {
        uint64_t put = __atomic_load_n(&h->put, __ATOMIC_ACQUIRE);
        if (put == get) {
            if (published_get != get) {
                __atomic_store_n(&h->get, get, __ATOMIC_RELEASE);
                __atomic_store_n(&h->done, last_serial, __ATOMIC_RELEASE);
                published_get = get;
                uint64_t wait = __atomic_load_n(&h->wait_serial, __ATOMIC_ACQUIRE);
                if (wait && wait <= last_serial &&
                    __atomic_compare_exchange_n(&h->wait_serial, &wait, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
                    mime_vm_raise_irq(c->vm, MIME_IRQ_GPU);
            }
            if (busy_calls) {
                __atomic_store_n(&g_vk_busy, mime_now_ns(), __ATOMIC_RELAXED);
                busy_calls = 0;
            }
            if (c->closing)
                break;
            if (c->split && mvk_split_help(c))
                continue;
            if (saw_present) {
                saw_present = false;
                if (burst_calls < 2u) {
                    spin_ns = 0;
                    burst_calls = 0;
                }
            }
            else if (burst_calls >= 1u && spin_ns < 32000u) {
                spin_ns = 32000u;
            }
            if (*gap && *gap < 500000u && spin_ns < *gap * 2u)
                spin_ns = *gap * 2u;
            uint64_t idle_from = mime_now_ns();
            if (spin_ns &&
                !__atomic_load_n(&h->wait_events, __ATOMIC_ACQUIRE)) {
                mvk_await(&h->put, get, spin_ns);
                put = __atomic_load_n(&h->put, __ATOMIC_ACQUIRE);
            }
            if (put != get) {
                if (spin_ns < 250000u) {
                    spin_ns += 64000u;
                    if (spin_ns > 250000u)
                        spin_ns = 250000u;
                }
                note_gap(gap, idle_from);
            }
            else {
                spin_ns = burst_calls >= 2u ? spin_ns / 2u : 0u;
                burst_calls = 0;
                __atomic_store_n(&h->host_idle, 1, __ATOMIC_SEQ_CST);
                put = __atomic_load_n(&h->put, __ATOMIC_SEQ_CST);
                if (put == get) {
                    while (!c->closing && !mime_wake_wait(c->kick, 1000) &&
                           __atomic_load_n(&h->put, __ATOMIC_ACQUIRE) == get)
                        ;
                }
                __atomic_store_n(&h->host_idle, 0, __ATOMIC_SEQ_CST);
                note_gap(gap, idle_from);
                continue;
            }
        }
        uint32_t at = (uint32_t)(get % MVK_RING_SIZE);
        if (MVK_RING_SIZE - at < sizeof(MvkCallHeader)) {
            /* too little room for a call at the end of the ring: the guest went on at its start. */
            get += MVK_RING_SIZE - at;
            continue;
        }
        MvkCallHeader header;
        memcpy(&header, c->ring + at, sizeof(header));
        if (header.size < sizeof(header) || (header.size & 7) ||
            header.size > MVK_RING_SIZE - at ||
            (header.op != MVK_OP_NOP && header.size > MVK_MAX_CALL) ||
            get + header.size > put) {
            mime_warn("vulkan: connection %u lost: a call of %u bytes at %u", c->index, header.size, at);
            __atomic_store_n(&h->lost, 1, __ATOMIC_RELEASE);
            mime_vm_raise_irq(c->vm, MIME_IRQ_GPU);
            break;
        }
        if (header.op != MVK_OP_NOP) {
            memcpy(c->call, c->ring + at, header.size);
            MvkCall call = {
              .conn = c, .fn = &c->fn, .header = header,
              .ring_end = get + header.size,
              .more = get + header.size < put
            };
            if (header.op == MVK_OP_RECORD && get + header.size < put) {
                uint64_t next_get = get + header.size;
                uint32_t next_at = (uint32_t)(next_get % MVK_RING_SIZE);
                if (MVK_RING_SIZE - next_at < sizeof(MvkCallHeader)) {
                    next_get += MVK_RING_SIZE - next_at;
                    next_at = 0;
                }
                if (next_get + sizeof(MvkCallHeader) <= put) {
                    MvkCallHeader next_hdr;
                    memcpy(&next_hdr, c->ring + next_at, sizeof(next_hdr));
                    if (next_hdr.op == MVK_OP_QUEUE_SUBMIT || next_hdr.op == MVK_OP_QUEUE_SUBMIT2)
                        call.submit_follows = true;
                    else if (next_hdr.op == MVK_OP_RECORD)
                        call.record_follows = true;
                }
            }
            if (header.reply > MVK_REPLY_SIZE - 16)
                call.header.reply = MVK_NO_REPLY;
            call.in = (MvkDecoder){c->call + sizeof(header), c->call + sizeof(header), c->call + header.size, 0, c,
                                   c->arena, 0, ARENA_SIZE};
            dispatch_call(&call);
            if (header.op == MVK_OP_PRESENT)
                saw_present = true;
            burst_calls++;
            gap = &gaps[header.op & 15];
            last_serial = header.serial;
            if (++busy_calls >= 256u) {
                __atomic_store_n(&g_vk_busy, mime_now_ns(), __ATOMIC_RELAXED);
                busy_calls = 0;
            }
        }
        get += header.size;
        uint64_t wait = __atomic_load_n(&h->wait_serial, __ATOMIC_ACQUIRE);
        if (header.reply != MVK_NO_REPLY || get >= put || (burst_calls & 15u) == 0 ||
            (wait && wait <= last_serial)) {
            __atomic_store_n(&h->get, get, __ATOMIC_RELEASE);
            published_get = get;
            if (header.op != MVK_OP_NOP || wait) {
                __atomic_store_n(&h->done, last_serial, __ATOMIC_RELEASE);
                if (wait && wait <= last_serial &&
                    __atomic_compare_exchange_n(&h->wait_serial, &wait, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
                    mime_vm_raise_irq(c->vm, MIME_IRQ_GPU);
            }
        }
    }
    return nullptr;
}

/* ------------------------------------------------------------------ hypercalls. */

/* ------------------------------------------------------------------ the host's own device. */

/*
 * OpenGL channels use a host-owned connection without a guest ring. its instance supports presenter surfaces;
 * the caller creates the required device.
 */
bool mvk_internal_instance(MvkConnection *c, uint32_t api)
{
    if (!load_library(c))
        return false;
    PFN_vkEnumerateInstanceExtensionProperties enumerate =
        (PFN_vkEnumerateInstanceExtensionProperties)c->gipa(nullptr, "vkEnumerateInstanceExtensionProperties");
    uint32_t count = 0;
    enumerate(nullptr, &count, nullptr);
    VkExtensionProperties *list = calloc(count ? count : 1, sizeof(*list));
    enumerate(nullptr, &count, list);
    const char *names[12];
    uint32_t n = 0;
    for (const char *const *x = mvk_wsi_instance_extensions; *x && n < 8; x++)
        if (host_has(list, count, *x))
            names[n++] = *x;
    VkApplicationInfo app = {
      VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, nullptr, 0, nullptr, 0, api
    };
    VkInstanceCreateInfo info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 0, names};
    info.enabledLayerCount = 0;
    info.ppEnabledLayerNames = nullptr;
    info.enabledExtensionCount = n;
    free(list);
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)c->gipa(nullptr, "vkCreateInstance");
    if (create(&info, nullptr, &c->instance) != VK_SUCCESS)
        return false;
    mvk_load_dispatch(&c->fn, c->gipa, c->instance, nullptr, nullptr);
    mvk_budget_hook(c, nullptr);
    pthread_mutex_init(&c->queue_lock, nullptr);
    pthread_mutex_init(&c->live_lock, nullptr);
    return true;
}

/* the device the caller made on the instance, with one queue of family. */
void mvk_internal_device(MvkConnection *c, VkPhysicalDevice physical, VkDevice device, uint32_t family)
{
    c->physical_device = physical;
    c->device = device;
    c->timelines = true;
    c->host_import = true;
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)c->gipa(c->instance, "vkGetDeviceProcAddr");
    mvk_load_dispatch(&c->fn, c->gipa, c->instance, gdpa, device);
    mvk_budget_hook(c, nullptr);
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT host = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &host};
    c->fn.vkGetPhysicalDeviceProperties2(physical, &props);
    c->import_alignment = host.minImportedHostPointerAlignment ? host.minImportedHostPointerAlignment : 4096;
    VkQueue q = VK_NULL_HANDLE;
    c->fn.vkGetDeviceQueue(device, family, 0, &q);
    c->queues[0].queue = q;
    c->queues[0].family = family;
    c->queue_count = 1;
}

uint64_t mime_vk_open(MimeVm *vm, uint64_t pa, uint64_t size, uint64_t *index)
{
    if (size != MVK_CONNECTION_SIZE)
        return MIME_HC_STATUS_INVALID;
    uint8_t *base = mime_vm_phys(vm, pa, size);
    if (!base)
        return MIME_HC_STATUS_INVALID;
    MvkConnection *c = new_device_context(nullptr);
    if (!c)
        return MIME_HC_STATUS_NO_MEMORY;
    c->vm = vm;
    c->header = (MvkHeader *)base;
    c->header->segmented_recording = 1;
    c->ring = base + MVK_RING_OFFSET;
    c->reply = base + MVK_REPLY_OFFSET;
    c->call = malloc(MVK_MAX_CALL);
    c->arena = malloc(ARENA_SIZE);
    if (!c->call || !c->arena) {
        free_device_context(c);
        return MIME_HC_STATUS_NO_MEMORY;
    }
    pthread_mutex_lock(&g_lock);
    uint32_t i = 1;
    while (i < MAX_CONNECTIONS && g_connections[i])
        i++;
    c->kick = i < MAX_CONNECTIONS ? mime_wake_create(vm, i) : nullptr;
    if (!c->kick) {
        pthread_mutex_unlock(&g_lock);
        free_device_context(c);
        return MIME_HC_STATUS_NO_MEMORY;
    }
    c->index = i;
    g_connections[i] = c;
    pthread_mutex_unlock(&g_lock);
    pthread_create(&c->thread, nullptr, connection_main, c);
    *index = i;
    return MIME_HC_STATUS_OK;
}

void mime_vk_kick(uint64_t index)
{
    pthread_mutex_lock(&g_lock);
    MvkConnection *c = index < MAX_CONNECTIONS ? g_connections[index] : nullptr;
    if (c)
        mime_wake_signal(c->kick);
    pthread_mutex_unlock(&g_lock);
}

static pthread_mutex_t g_teardown_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * returns once the calls every guest process posted before it have run and the presents among them are shown or kept.
 * the host runs a connection's calls and its presents after the guest went on, so a read of what a window presented
 * would give the frame before the last one. the window manager of Windows syncs the same way for a capture of the pixels
 * of a window, with DwmSyncCaptureSurfaceBits. a connection that does not catch up in a short while is left alone.
 */
void mime_vk_sync(void)
{
    MvkConnection *list[MAX_CONNECTIONS];
    uint64_t put[MAX_CONNECTIONS];
    uint32_t count = 0;
    pthread_mutex_lock(&g_lock);
    for (uint32_t i = 1; i < MAX_CONNECTIONS; i++) {
        MvkConnection *c = g_connections[i];
        if (!c || !c->header)
            continue;
        __atomic_add_fetch(&c->syncing, 1, __ATOMIC_ACQ_REL);
        list[count] = c;
        put[count++] = __atomic_load_n(&c->header->put, __ATOMIC_ACQUIRE);
    }
    pthread_mutex_unlock(&g_lock);
    uint64_t until = mime_now_ns() + 500000000;
    for (uint32_t i = 0; i < count; i++) {
        MvkConnection *c = list[i];
        MvkHeader *h = c->header;
        if (__atomic_load_n(&h->get, __ATOMIC_ACQUIRE) < put[i])
            mime_wake_signal(c->kick);
        while (__atomic_load_n(&h->get, __ATOMIC_ACQUIRE) < put[i] && !c->closing &&
               !__atomic_load_n(&h->lost, __ATOMIC_ACQUIRE) && mime_now_ns() < until) {
            struct timespec pause = {0, 100000};
            nanosleep(&pause, nullptr);
        }
        pthread_mutex_lock(&c->devices_lock);
        for (MvkConnection *device = c; device; device = device->next_device)
          mvk_wsi_drain(device);
        pthread_mutex_unlock(&c->devices_lock);
        __atomic_sub_fetch(&c->syncing, 1, __ATOMIC_ACQ_REL);
    }
}

void mime_gpu_teardown_enter(void)
{
    pthread_mutex_lock(&g_teardown_lock);
}

void mime_gpu_teardown_leave(void)
{
    pthread_mutex_unlock(&g_teardown_lock);
}

/* returns once the host and the GPU no longer use the connection's memory, as the guest frees it next. */
void mime_vk_close(uint64_t index)
{
    pthread_mutex_lock(&g_lock);
    MvkConnection *c = index < MAX_CONNECTIONS ? g_connections[index] : nullptr;
    if (c)
        g_connections[index] = nullptr;
    pthread_mutex_unlock(&g_lock);
    if (!c)
        return;
    c->closing = true;
    mime_wake_signal(c->kick);
    /* a read of a window that sync waits for the connection is done with it first. */
    while (__atomic_load_n(&c->syncing, __ATOMIC_ACQUIRE)) {
        struct timespec pause = {0, 100000};
        nanosleep(&pause, nullptr);
    }
    pthread_join(c->thread, nullptr);
    while (c->next_device) {
        MvkConnection *next = c->next_device;
        c->next_device = next->next_device;
        free_device_context(next);
    }
    free_device_context(c);
}

static void free_device_context(MvkConnection *c)
{
    mvk_split_settle(c);
    mvk_submit_close(c);
    drain_records(c);
    /* ensure any recorder worker that just hit records_pending == 0 has unlocked record_lock before freeing c. */
    pthread_mutex_lock(&c->record_lock);
    pthread_mutex_unlock(&c->record_lock);
    record_free_pool(c);
    drain_jobs(c);
    empty_graves(c);
    mvk_wsi_close(c);
    if (c->device)
        stop_watcher(c);
    if (c->device) {
        c->fn.vkDeviceWaitIdle(c->device);
        mvk_d12pipe_close(c);
        mvk_video_close(c);
        destroy_leftovers(c);
        forget_pool(c, VK_NULL_HANDLE);
        mvk_split_close(c);
        mime_gpu_teardown_enter();
        mvk_budget_forget(c->device);
        import_device_forget(c->device);
        c->fn.vkDestroyDevice(c->device, nullptr);
        mime_gpu_teardown_leave();
    }
    if (c->ring && c->host_instance)
      instance_release(c->host_instance);
    if (c->library)
      dlclose(c->library);
    if (c->kick)
      mime_wake_destroy(c->vm, c->kick);
    free(c->call);
    free(c->arena);
    free(c->live);
    free(c->watches);
    free(c->buffer_pools);
    for (uint32_t i = 0; i < CHUNKS && c->handle_chunks; i++)
        free(c->handle_chunks[i]);
    free(c->handle_chunks);
    free(c->reverse);
    free(c->record_scratch);
    pthread_mutex_destroy(&c->live_lock);
    pthread_cond_destroy(&c->record_done);
    pthread_mutex_destroy(&c->record_lock);
    pthread_mutex_destroy(&c->queue_lock);
    pthread_cond_destroy(&c->watch_round);
    pthread_cond_destroy(&c->watch_cond);
    pthread_mutex_destroy(&c->watch_lock);
    pthread_cond_destroy(&c->job_done);
    pthread_mutex_destroy(&c->job_lock);
    pthread_mutex_destroy(&c->devices_lock);
    free(c);
}

static void warm_wait(void);

/* ------------------------------------------------------------------ the gpus the machine reports */

#define GPU_LIST_NAME "gpus"
#define GPU_LIST_HEADER "mime gpus 4"

static uint32_t gpu_list(
  PFN_vkGetInstanceProcAddr gipa, VkInstance instance, MimeBootGpu *gpus,
  uint32_t max)
{
  PFN_vkEnumeratePhysicalDevices enumerate =
    (PFN_vkEnumeratePhysicalDevices)gipa(instance, "vkEnumeratePhysicalDevices");
  PFN_vkGetPhysicalDeviceProperties properties =
    (PFN_vkGetPhysicalDeviceProperties)gipa(
      instance, "vkGetPhysicalDeviceProperties");
  PFN_vkGetPhysicalDeviceProperties2 properties2 =
    (PFN_vkGetPhysicalDeviceProperties2)gipa(
      instance, "vkGetPhysicalDeviceProperties2");
  PFN_vkEnumerateDeviceExtensionProperties enum_ext =
    (PFN_vkEnumerateDeviceExtensionProperties)gipa(
      instance, "vkEnumerateDeviceExtensionProperties");
  PFN_vkGetPhysicalDeviceMemoryProperties memory =
    (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(
      instance, "vkGetPhysicalDeviceMemoryProperties");
  if (!memory) {
    return 0;
  }
  uint32_t cap = max < MAX_PHYSICAL_DEVICES ? max : MAX_PHYSICAL_DEVICES;
  SelectedPhysicalDevice selected[MAX_PHYSICAL_DEVICES];
  uint32_t n = select_physical_devices(
    enumerate, properties, properties2, enum_ext,
    instance, true, selected, cap, nullptr);
  for (uint32_t i = 0; i < n; i++) {
    const VkPhysicalDeviceProperties *p = &selected[i].props;
    MimeBootGpu gpu = {};
    sanitize_vk_gpu_name(p->deviceName, gpu.name, sizeof(gpu.name));
    gpu.vendor = p->vendorID;
    gpu.device = p->deviceID;
    gpu.driver_version = p->driverVersion;
    gpu.integrated = p->deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    if (selected[i].has_pci) {
      gpu.bus = (uint8_t)selected[i].pci.pciBus;
      gpu.slot = (uint8_t)((selected[i].pci.pciDevice << 3) |
                           (selected[i].pci.pciFunction & 7u));
    }
    VkPhysicalDeviceMemoryProperties m;
    memory(selected[i].handle, &m);
    for (uint32_t h = 0; h < m.memoryHeapCount; h++) {
      if (m.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
        if (p->vendorID == 0x10DEu) {
          if (m.memoryHeaps[h].size > gpu.memory) {
            gpu.memory = m.memoryHeaps[h].size;
          }
        }
        else {
          gpu.memory += m.memoryHeaps[h].size;
        }
      }
    }
    if (gpu.integrated) {
      gpu.memory = 128ull << 20;
    }
    gpus[i] = gpu;
  }
  return n;
}

static void gpu_list_path(const MimePaths *paths, char *out, size_t size)
{
    snprintf(out, size, "%s/%s", paths ? paths->cache : "", GPU_LIST_NAME);
}

static void gpu_list_save(const MimePaths *paths, const MimeBootGpu *gpus,
                          uint32_t count)
{
  char path[MIME_PATH_MAX], part[MIME_PATH_MAX + 16];
  gpu_list_path(paths, path, sizeof(path));
  snprintf(part, sizeof(part), "%s.%d", path, (int)getpid());
  FILE *f = fopen(part, "w");
  if (!f) {
    return;
  }
  fprintf(f, "%s\n", GPU_LIST_HEADER);
  for (uint32_t i = 0; i < count; i++) {
    fprintf(f, "%x %x %x %u %x %x %llu %s\n", gpus[i].vendor, gpus[i].device,
            gpus[i].driver_version, gpus[i].integrated, gpus[i].bus,
            gpus[i].slot, (unsigned long long)gpus[i].memory, gpus[i].name);
  }
  if (fclose(f) != 0 || rename(part, path) != 0) {
    unlink(part);
  }
}

static bool gpu_list_load(const MimePaths *paths, MimeBootGpu *gpus,
                          uint32_t max, uint32_t *count)
{
  char path[MIME_PATH_MAX], line[512];
  gpu_list_path(paths, path, sizeof(path));
  FILE *f = fopen(path, "r");
  if (!f) {
    return false;
  }
  bool valid = fgets(line, sizeof(line), f) &&
               !strncmp(line, GPU_LIST_HEADER, strlen(GPU_LIST_HEADER));
  *count = 0;
  while (valid && *count < max && fgets(line, sizeof(line), f)) {
    MimeBootGpu gpu = {};
    unsigned bus = 0, slot = 0;
    unsigned long long memory = 0;
    int name_at = 0;
    if (sscanf(line, "%x %x %x %u %x %x %llu%n", &gpu.vendor, &gpu.device,
               &gpu.driver_version, &gpu.integrated, &bus, &slot, &memory,
               &name_at) < 7) {
      continue;
    }
    line[strcspn(line, "\r\n")] = 0;
    const char *name = line + name_at;
    if (*name == ' ') {
      name++;
    }
    sanitize_vk_gpu_name(name, gpu.name, sizeof(gpu.name));
    gpu.bus = (uint8_t)bus;
    gpu.slot = (uint8_t)slot;
    gpu.memory = memory;
    gpus[(*count)++] = gpu;
  }
  fclose(f);
  return valid;
}

static uint32_t probe_gpus(MimeBootGpu *gpus) {
  MvkConnection probe = {};
  if (!load_library(&probe))
    return 0;
  PFN_vkCreateInstance create =
    (PFN_vkCreateInstance)probe.gipa(nullptr, "vkCreateInstance");
  VkApplicationInfo app = {
    VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, nullptr, 0, nullptr, 0,
    VK_API_VERSION_1_1
  };
  VkInstanceCreateInfo info = {
    VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app
  };
  VkInstance instance;
  if (!create || create(&info, nullptr, &instance) != VK_SUCCESS)
    return 0;

  uint32_t count = gpu_list(probe.gipa, instance, gpus, MIME_BOOT_GPUS);
  PFN_vkDestroyInstance destroy =
    (PFN_vkDestroyInstance)probe.gipa(instance, "vkDestroyInstance");
  if (destroy)
    destroy(instance, nullptr);
  return count;
}

static bool is_bmc_or_virtual_gpu(uint32_t vendor, uint32_t pci_class)
{
  switch (vendor) {
    case 0x1A03u:
    case 0x102Bu:
    case 0x126Fu:
    case 0x19A2u:
    case 0x1013u:
    case 0x1050u:
    case 0x19E5u:
    case 0x1234u:
    case 0x1B36u:
    case 0x1AF4u:
    case 0x15ADu:
    case 0x80EEu:
    case 0x1414u:
      return true;
    default:
      break;
  }
  if (pci_class) {
    if ((pci_class >> 16) != 0x03u)
      return true;
    if (((pci_class >> 8) & 0xFFu) == 0x01u)
      return true;
  }
  return false;
}

#ifndef __APPLE__
static unsigned long gpu_pci_read_hex(const char *dev, const char *attr)
{
  char path[256], buf[32] = "";
  snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/%s", dev, attr);
  FILE *f = fopen(path, "r");
  if (!f)
    return 0;
  if (!fgets(buf, sizeof(buf), f))
    buf[0] = 0;
  fclose(f);
  return strtoul(buf, nullptr, 16);
}

static uint64_t gpu_pci_read_vram(const char *dev)
{
  char path[256], line[256];
  snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/mem_info_vram_total",
           dev);
  FILE *f = fopen(path, "r");
  if (f) {
    unsigned long long v = 0;
    if (fgets(line, sizeof(line), f))
      v = strtoull(line, nullptr, 10);
    fclose(f);
    if (v >= (16ull << 20))
      return (uint64_t)v;
  }

  snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/resource", dev);
  f = fopen(path, "r");
  if (!f)
    return 0;
  uint64_t best_pref = 0;
  uint64_t best_mem = 0;
  while (fgets(line, sizeof(line), f)) {
    unsigned long long start = 0, end = 0, flags = 0;
    if (sscanf(line, "%llx %llx %llx", &start, &end, &flags) != 3)
      continue;
    if (end <= start || (flags & 0x100ull) || !(flags & 0x200ull))
      continue;
    uint64_t sz = (uint64_t)(end - start + 1ull);
    if ((flags & 0x2000ull) && sz > best_pref)
      best_pref = sz;
    if (sz > best_mem)
      best_mem = sz;
  }
  fclose(f);
  return best_pref ? best_pref : best_mem;
}

static bool gpu_pci_find_sysfs(const MimeBootGpu *gpu, char *out, size_t size,
                               uint32_t *class_out)
{
  DIR *dir = opendir("/sys/bus/pci/devices");
  if (!dir)
    return false;
  bool found = false;
  struct dirent *e;
  while ((e = readdir(dir))) {
    unsigned dom = 0, bus = 0, dev = 0, fn = 0;
    if (sscanf(e->d_name, "%x:%x:%x.%x", &dom, &bus, &dev, &fn) != 4)
      continue;
    if (bus != gpu->bus || ((dev << 3) | fn) != gpu->slot)
      continue;
    uint32_t vid = (uint32_t)gpu_pci_read_hex(e->d_name, "vendor");
    uint32_t did = (uint32_t)gpu_pci_read_hex(e->d_name, "device");
    if (vid != gpu->vendor || did != gpu->device)
      continue;
    if (class_out)
      *class_out = (uint32_t)gpu_pci_read_hex(e->d_name, "class");
    mime_strlcpy(out, e->d_name, size);
    found = true;
    break;
  }
  closedir(dir);
  return found;
}

static void gpu_pci_lookup_name(uint32_t vid, uint32_t did, char *out,
                                size_t size)
{
  static const char *const id_paths[] = {
    "/usr/share/hwdata/pci.ids",
    "/usr/share/misc/pci.ids",
  };
  FILE *f = nullptr;
  for (size_t i = 0; !f && i < sizeof(id_paths) / sizeof(id_paths[0]); i++)
    f = fopen(id_paths[i], "r");

  char vhex[8], dhex[8];
  snprintf(vhex, sizeof(vhex), "%04x", vid & 0xFFFFu);
  snprintf(dhex, sizeof(dhex), "%04x", did & 0xFFFFu);
  char dev_name[128] = {};
  if (f) {
    char line[256];
    bool in_vendor = false;
    while (fgets(line, sizeof(line), f)) {
      if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
        continue;
      if (line[0] != '\t') {
        if (in_vendor)
          break;
        if (strncasecmp(line, vhex, 4) == 0 &&
            (line[4] == ' ' || line[4] == '\t'))
          in_vendor = true;
      }
      else if (in_vendor && line[1] != '\t') {
        if (strncasecmp(line + 1, dhex, 4) == 0 &&
            (line[5] == ' ' || line[5] == '\t')) {
          const char *p = line + 5;
          while (*p == ' ' || *p == '\t')
            p++;
          mime_strlcpy(dev_name, p, sizeof(dev_name));
          dev_name[strcspn(dev_name, "\r\n")] = 0;
          break;
        }
      }
    }
    fclose(f);
  }

  char picked[128] = {};
  if (dev_name[0]) {
    char *lb = strchr(dev_name, '[');
    char *rb = lb ? strchr(lb + 1, ']') : nullptr;
    if (lb && rb && rb > lb + 1) {
      size_t n = (size_t)(rb - lb - 1);
      if (n >= sizeof(picked))
        n = sizeof(picked) - 1;
      memcpy(picked, lb + 1, n);
      picked[n] = 0;
      char *slash = strchr(picked, '/');
      if (slash)
        *slash = 0;
    }
    else {
      mime_strlcpy(picked, dev_name, sizeof(picked));
    }
  }

  const char *prefix = vid == 0x10DEu ? "NVIDIA"
                     : vid == 0x1002u ? "AMD"
                     : vid == 0x8086u ? "Intel(R)"
                                      : "";
  char combined[128] = {};
  if (picked[0]) {
    const char *pword = vid == 0x8086u ? "intel" : prefix;
    bool has_v = pword[0] &&
                 strncasecmp(picked, pword, strlen(pword)) == 0;
    if (prefix[0] && !has_v)
      snprintf(combined, sizeof(combined), "%s %s", prefix, picked);
    else
      mime_strlcpy(combined, picked, sizeof(combined));
  }
  else {
    const char *fb = vid == 0x10DEu ? "NVIDIA Graphics Adapter"
                   : vid == 0x1002u ? "AMD Radeon Graphics"
                   : vid == 0x8086u ? "Intel(R) Graphics"
                                    : "Display Adapter";
    mime_strlcpy(combined, fb, sizeof(combined));
  }
  sanitize_vk_gpu_name(combined, out, size);
}
#endif

static bool resolve_pci_gpu(MimeBootGpu *gpu)
{
  uint32_t pci_class = 0;
  char sysdev[64] = {};
#ifndef __APPLE__
  bool have_sys = gpu_pci_find_sysfs(gpu, sysdev, sizeof(sysdev), &pci_class);
#else
  bool have_sys = false;
#endif
  if (is_bmc_or_virtual_gpu(gpu->vendor, pci_class))
    return false;

  if (gpu->vendor == 0x8086u && gpu->bus == 0u && (gpu->slot >> 3) == 2u) {
    gpu->integrated = 1;
  }
  else if (gpu->vendor == 0x1002u &&
           ((gpu->device >= 0x1500u && gpu->device <= 0x16FFu) ||
            gpu->device == 0x13C0u || gpu->device == 0x1900u ||
            gpu->device == 0x1114u)) {
    gpu->integrated = 1;
  }

  if (!gpu->name[0]) {
#ifndef __APPLE__
    gpu_pci_lookup_name(gpu->vendor, gpu->device, gpu->name, sizeof(gpu->name));
#else
    const char *fb = gpu->vendor == 0x10DEu ? "NVIDIA Graphics Adapter"
                   : gpu->vendor == 0x1002u ? "AMD Radeon Graphics"
                   : gpu->vendor == 0x8086u ? "Intel(R) Graphics"
                                            : "Display Adapter";
    mime_strlcpy(gpu->name, fb, sizeof(gpu->name));
#endif
  }

  if (gpu->integrated) {
    gpu->memory = 128ull << 20;
  }
  else if (!gpu->memory) {
    uint64_t vram = 0;
#ifndef __APPLE__
    if (have_sys)
      vram = gpu_pci_read_vram(sysdev);
#endif
    gpu->memory = vram ? vram : (256ull << 20);
  }
  (void)have_sys;
  (void)sysdev;
  return true;
}

static uint32_t filter_pci_gpus(MimeBootGpu *pci, uint32_t n)
{
  uint32_t kept = 0;
  for (uint32_t i = 0; i < n; i++) {
    MimeBootGpu g = pci[i];
    if (!resolve_pci_gpu(&g))
      continue;
    pci[kept++] = g;
  }
  return kept;
}

static bool match_pci(
  MimeBootGpu *gpus, uint32_t *count_io, const MimeBootGpu *pci, uint32_t n)
{
  uint32_t count = *count_io;
  bool taken[MIME_BOOT_GPUS] = {};
  uint32_t matched = 0;
  for (uint32_t i = 0; i < count; i++) {
    int pick = -1;
    for (uint32_t j = 0; j < n; j++) {
      if (taken[j] || gpus[i].vendor != pci[j].vendor ||
          gpus[i].device != pci[j].device) {
        continue;
      }
      if ((gpus[i].bus || gpus[i].slot) &&
          gpus[i].bus == pci[j].bus && gpus[i].slot == pci[j].slot) {
        pick = (int)j;
        break;
      }
      if (pick < 0) {
        pick = (int)j;
      }
    }
    if (pick >= 0) {
      taken[pick] = true;
      gpus[i].subsystem = pci[pick].subsystem;
      gpus[i].revision = pci[pick].revision;
      gpus[i].bus = pci[pick].bus;
      gpus[i].slot = pci[pick].slot;
      matched++;
    }
  }
  bool exact = count && matched == count && matched == n;
  for (uint32_t j = 0; j < n && count < MIME_BOOT_GPUS; j++) {
    if (!taken[j]) {
      gpus[count++] = pci[j];
    }
  }
  *count_io = count;
  return exact;
}

uint32_t mime_gpu_inventory(const MimePaths *paths, MimeBootInfo *boot)
{
  MimeBootGpu pci[MIME_BOOT_GPUS], gpus[MIME_BOOT_GPUS];
  uint32_t vendors = 0, count = 0;
  uint32_t n = mime_host_gpu_pci(pci, &vendors);
  n = filter_pci_gpus(pci, n);
  vendors = 0;
  for (uint32_t i = 0; i < n; i++)
    vendors |= mime_gpu_mask(pci[i].vendor);
  if (!boot && n) {
    return vendors;
  }

  /* A cached Vulkan list is usable only for the current PCI devices. */
  if (!n || !gpu_list_load(paths, gpus, MIME_BOOT_GPUS, &count) ||
      !match_pci(gpus, &count, pci, n)) {
    count = probe_gpus(gpus);
    match_pci(gpus, &count, pci, n);
    if (boot) {
      gpu_list_save(paths, gpus, count);
    }
  }

  for (uint32_t i = 0; i < count; i++) {
    vendors |= mime_gpu_mask(gpus[i].vendor);
  }
  if (boot) {
    boot->gpu_count = count ? count : n;
    memcpy(boot->gpus, count ? gpus : pci,
           boot->gpu_count * sizeof(MimeBootGpu));
  }
  return vendors;
}

void mime_vk_close_all(void)
{
    warm_wait();
    /* save requests even if shutdown precedes the background write. */
    learned_save();
    for (uint64_t i = 0; i < MAX_CONNECTIONS; i++)
        mime_vk_close(i);
    pool_release();
}

/*
 * load the Vulkan loader and driver during boot, taking 120 ms, then query importable memory through a
 * temporary device, taking 70 ms. retain an instance so closing the last guest connection does not unload the
 * driver.
 */
static void *warm_run(void)
{
    MvkConnection warm = {};
    if (!mvk_internal_instance(&warm, VK_API_VERSION_1_1))
        return nullptr;
    SelectedPhysicalDevice selected[MAX_PHYSICAL_DEVICES];
    uint32_t count = select_physical_devices(
      warm.fn.vkEnumeratePhysicalDevices,
      warm.fn.vkGetPhysicalDeviceProperties,
      warm.fn.vkGetPhysicalDeviceProperties2,
      warm.fn.vkEnumerateDeviceExtensionProperties,
      warm.instance, false, selected, MAX_PHYSICAL_DEVICES, nullptr);
    for (uint32_t i = 0; i < count; i++) {
      importable_types(&warm, selected[i].handle);
    }
    MimeBootGpu gpus[MIME_BOOT_GPUS], pci[MIME_BOOT_GPUS];
    uint32_t vk_count = gpu_list(warm.gipa, warm.instance, gpus, MIME_BOOT_GPUS);
    uint32_t pci_vendors = 0;
    uint32_t pci_count = filter_pci_gpus(
      pci, mime_host_gpu_pci(pci, &pci_vendors));
    match_pci(gpus, &vk_count, pci, pci_count);
    gpu_list_save(mime_daemon_paths(), gpus, vk_count);
    /* retain the instance to keep the driver loaded. */
    /* prepare the last run's device after driver loading and replenish it after use. */
    learned_load();
    maker_request(0, false);
    for (;;) {
        pthread_mutex_lock(&g_maker_lock);
        /* a minute at most without a request, to give back the devices nobody took. */
        uint64_t idle_until = realtime_ns() + 60000000000ull;
        while (!g_maker_stop && !g_maker_at && realtime_ns() < idle_until) {
            struct timespec until = {(time_t)(idle_until / 1000000000ull), (long)(idle_until % 1000000000ull)};
            pthread_cond_timedwait(&g_maker_wake, &g_maker_lock, &until);
        }
        while (!g_maker_stop && g_maker_at > realtime_ns()) {
            struct timespec until = {(time_t)(g_maker_at / 1000000000ull), (long)(g_maker_at % 1000000000ull)};
            pthread_cond_timedwait(&g_maker_wake, &g_maker_lock, &until);
        }
        bool stop = g_maker_stop, fill = g_maker_at != 0, quiet = g_maker_quiet;
        g_maker_at = 0;
        g_maker_quiet = false;
        pthread_mutex_unlock(&g_maker_lock);
        if (stop)
            break;
        if (fill) {
            learned_save();
            if (quiet && guest_recently_active()) {
                maker_request(1000000000ull, true);
            }
            else {
                spare_fill(quiet);
                /* a second device is for the next program, and made when no program is starting. */
                if (!quiet)
                    maker_request(REFILL_DELAY_NS, true);
            }
        }
        spare_expire();
    }
    return nullptr;
}

static pthread_t g_warm_thread;
static bool g_warm_started;
/* the warm up thread ended, for a join with a time limit. */
static pthread_mutex_t g_warm_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_warm_ended_cond = PTHREAD_COND_INITIALIZER;
static bool g_warm_ended;

static void *warm_main(void *arg)
{
    mime_set_thread_name("mime-vk-warm");
    warm_run();
    pthread_mutex_lock(&g_warm_lock);
    g_warm_ended = true;
    pthread_cond_broadcast(&g_warm_ended_cond);
    pthread_mutex_unlock(&g_warm_lock);
    return nullptr;
}

void mime_vk_warm_up(void)
{
    g_warm_started = pthread_create(&g_warm_thread, nullptr, warm_main, nullptr) == 0;
}

/*
 * shutdown may begin while the warmup thread is inside the driver. join it before closing anything, since
 * exiting during driver work can crash its destructors.
 */
static void warm_wait(void)
{
    if (!g_warm_started)
        return;
    g_warm_started = false;
    pthread_mutex_lock(&g_maker_lock);
    g_maker_stop = true;
    pthread_cond_signal(&g_maker_wake);
    pthread_mutex_unlock(&g_maker_lock);
    /* a driver that hangs must not hang the machine's end. */
    struct timespec limit;
    clock_gettime(CLOCK_REALTIME, &limit);
    limit.tv_sec += 3;
    pthread_mutex_lock(&g_warm_lock);
    while (!g_warm_ended && pthread_cond_timedwait(&g_warm_ended_cond, &g_warm_lock, &limit) == 0) {
    }
    bool ended = g_warm_ended;
    pthread_mutex_unlock(&g_warm_lock);
    if (ended) {
        pthread_join(g_warm_thread, nullptr);
    } else {
        pthread_detach(g_warm_thread);
        mime_warn("vulkan: the warm up of the driver did not end in time");
    }
}
