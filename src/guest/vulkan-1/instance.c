/*
 * the instance, its physical devices and entry point lookup. host gpu
 * properties pass through unchanged, except that the guest can only map
 * memory the host imports from guest ram, so other memory types lose their
 * host visibility.
 */
#include "mvk_guest.h"
#include <mime/gpu_identity.h>

static void sanitize_device_name(char dst[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE])
{
  WCHAR wname[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
  MimeGpuName(dst, wname, RTL_NUMBER_OF(wname));
  size_t i = 0;
  for (; i + 1 < VK_MAX_PHYSICAL_DEVICE_NAME_SIZE && wname[i]; i++)
    dst[i] = (char)(unsigned char)wname[i];
  dst[i] = 0;
}

static void copy_cstr(char *dst, size_t cap, const char *src)
{
  if (!cap)
    return;
  size_t i = 0;
  for (; i + 1 < cap && src[i]; i++)
    dst[i] = src[i];
  dst[i] = 0;
}

static BOOL is_non_windows_driver(VkDriverId id)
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
      return TRUE;
    default:
      return FALSE;
  }
}

static uint64_t fnv64_bytes(const char *s, size_t n)
{
  uint64_t h = 14695981039346656037ULL;
  for (size_t i = 0; i < n; i++) {
    h = (h ^ (uint8_t)s[i]) * 1099511628211ULL;
  }
  return h;
}

static BOOL has_disallowed_driver_tag(const char *s)
{
  if (!s) {
    return FALSE;
  }
  for (size_t i = 0; s[i] && s[i + 1] && s[i + 2] && s[i + 3]; i++) {
    uint32_t h = 2166136261u;
    for (size_t k = 0; k < 4; k++) {
      uint8_t c = (uint8_t)s[i + k];
      if (c >= 'A' && c <= 'Z') {
        c = (uint8_t)(c - 'A' + 'a');
      }
      h = (h ^ c) * 16777619u;
    }
    if (h == 0x6E8C131Du || h == 0xAA00CCE7u) {
      return TRUE;
    }
  }
  return FALSE;
}

static BOOL is_disallowed_vk_extension(const char *name)
{
  if (!name || !name[0]) {
    return TRUE;
  }
  static const struct {
    uint8_t len;
    uint64_t hash;
  } prefix_hashes[] = {
    {8, 0xB7045A426BABFEF2ULL},
    {7, 0x8049C461811AACDEULL},
    {13, 0xB235C616F53B3803ULL},
    {11, 0xE2F0593774D8B4E9ULL},
    {12, 0x7839F29630CA8215ULL},
    {15, 0xF5C68788E2FF15F4ULL},
    {15, 0x4C1AD16775FE890FULL},
    {11, 0x5054C8F1505E98C7ULL},
    {11, 0xAD2C156B564739FDULL},
    {7, 0x9D907D932AD42D8CULL},
    {7, 0xED039BFCDAFFBB05ULL},
    {6, 0x0C78493D69EF7244ULL},
    {9, 0x0E93FFEA4C6FC334ULL},
  };
  static const uint64_t exact_hashes[] = {
    0xAE9AB97184385F58ULL,
    0x7185CE9B30EA2377ULL,
    0xECA59AC057DB2C31ULL,
    0x712651A1B99ED0F2ULL,
    0xC6A7E79320D1B070ULL,
    0x2833B5C28A41735EULL,
    0x36B8316E4C6F0EC9ULL,
    0x5F5E8F31DEE7D4F4ULL,
    0xFF3DA96E3826ADD1ULL,
    0x09F73D40B6779DB3ULL,
    0xE057EE3796C5D1E4ULL,
    0x7BC547D85630BBCEULL,
    0x5F4D5E4643836105ULL,
    0x6732347DCA9DD5B1ULL,
    0x253B339B1A4F8B8CULL,
    0x7445945A17837668ULL,
    0x7AE533A884C6F880ULL,
    0xDBE94D3E50F25AE1ULL,
    0xC527EF200B76C4AAULL,
    0x6968D03590C73969ULL,
    0xF1ACD14C74B48542ULL,
  };
  size_t len = strlen(name);
  for (size_t i = 0; i < RTL_NUMBER_OF(prefix_hashes); i++) {
    if (len >= prefix_hashes[i].len &&
        fnv64_bytes(name, prefix_hashes[i].len) == prefix_hashes[i].hash) {
      return TRUE;
    }
  }
  uint64_t full = fnv64_bytes(name, len);
  for (size_t i = 0; i < RTL_NUMBER_OF(exact_hashes); i++) {
    if (full == exact_hashes[i]) {
      return TRUE;
    }
  }
  return FALSE;
}

static uint64_t uuid_mix64(uint64_t x)
{
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ULL;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBULL;
  x ^= x >> 31;
  return x;
}

static void synth_uuid(uint8_t out[VK_UUID_SIZE], uint64_t seed_lo,
                       uint64_t seed_hi, const void *extra, size_t extra_len)
{
  uint64_t a = 0xCBF29CE484222325ULL ^ seed_lo;
  uint64_t b = 0x84222325CBF29CE4ULL ^ seed_hi;
  const uint8_t *p = (const uint8_t *)extra;
  for (size_t i = 0; i < extra_len; i++) {
    a = (a ^ p[i]) * 0x100000001B3ULL;
    b = (b ^ (uint64_t)(p[i] ^ 0x5Au)) * 0x100000001B3ULL;
  }
  a = uuid_mix64(a ^ (b >> 17));
  b = uuid_mix64(b ^ (a >> 23));
  memcpy(out, &a, 8);
  memcpy(out + 8, &b, 8);
  out[6] = (uint8_t)((out[6] & 0x0Fu) | 0x40u);
  out[8] = (uint8_t)((out[8] & 0x3Fu) | 0x80u);
}

static void sanitize_driver_fields(
  const VkPhysicalDeviceProperties *props,
  const USHORT parts[4],
  ULONG raw_driver,
  VkDriverId *driver_id,
  char name[VK_MAX_DRIVER_NAME_SIZE],
  char info[VK_MAX_DRIVER_INFO_SIZE]
)
{
  switch (props->vendorID) {
    case 0x10DE: {
      ULONG nv_maj = 0, nv_min = 0;
      MimeGpuNvidiaVersion(raw_driver, &nv_maj, &nv_min);
      *driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
      copy_cstr(name, VK_MAX_DRIVER_NAME_SIZE, "NVIDIA");
      _snprintf(info, VK_MAX_DRIVER_INFO_SIZE - 1, "%lu.%02lu",
                nv_maj, nv_min);
      info[VK_MAX_DRIVER_INFO_SIZE - 1] = 0;
      return;
    }
    case 0x1002: {
      const MIME_GPU_AMD_RELEASE *release = MimeGpuAmdRelease(raw_driver);
      *driver_id = VK_DRIVER_ID_AMD_PROPRIETARY;
      copy_cstr(name, VK_MAX_DRIVER_NAME_SIZE, "AMD proprietary driver");
      _snprintf(info, VK_MAX_DRIVER_INFO_SIZE - 1, "%u.%u.%u (LLPC)",
                release->Year, release->Month, release->Revision);
      info[VK_MAX_DRIVER_INFO_SIZE - 1] = 0;
      return;
    }
    case 0x8086:
      *driver_id = VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS;
      copy_cstr(name, VK_MAX_DRIVER_NAME_SIZE, "Intel Corporation");
      _snprintf(info, VK_MAX_DRIVER_INFO_SIZE - 1, "%u.%u",
                parts[2], parts[3]);
      info[VK_MAX_DRIVER_INFO_SIZE - 1] = 0;
      return;
    case 0x5143:
      *driver_id = VK_DRIVER_ID_QUALCOMM_PROPRIETARY;
      copy_cstr(name, VK_MAX_DRIVER_NAME_SIZE,
                "Qualcomm Technologies Inc. Adreno Vulkan Driver");
      _snprintf(info, VK_MAX_DRIVER_INFO_SIZE - 1,
                "Driver Version: %u.%u.%u.%u",
                parts[0], parts[1], parts[2], parts[3]);
      info[VK_MAX_DRIVER_INFO_SIZE - 1] = 0;
      return;
    case 0x13B5:
      *driver_id = VK_DRIVER_ID_ARM_PROPRIETARY;
      copy_cstr(name, VK_MAX_DRIVER_NAME_SIZE, "ARM proprietary driver");
      _snprintf(info, VK_MAX_DRIVER_INFO_SIZE - 1, "%u.%u.%u.%u",
                parts[0], parts[1], parts[2], parts[3]);
      info[VK_MAX_DRIVER_INFO_SIZE - 1] = 0;
      return;
    default:
      if (is_non_windows_driver(*driver_id) ||
          has_disallowed_driver_tag(name) ||
          has_disallowed_driver_tag(info)) {
        if (is_non_windows_driver(*driver_id))
          *driver_id = (VkDriverId)0;
        copy_cstr(name, VK_MAX_DRIVER_NAME_SIZE, "Display Driver");
        _snprintf(info, VK_MAX_DRIVER_INFO_SIZE - 1, "%u.%u.%u.%u",
                  parts[0], parts[1], parts[2], parts[3]);
        info[VK_MAX_DRIVER_INFO_SIZE - 1] = 0;
      }
      return;
  }
}

#define MVK_API_VERSION VK_API_VERSION_1_4

/* host instance extensions the protocol carries, queried once. */
static VkExtensionProperties *g_instance_extensions;
static uint32_t g_instance_extension_count;
static uint32_t g_host_api = VK_API_VERSION_1_0;
static SRWLOCK g_lock = SRWLOCK_INIT;

static VkResult load_instance_extensions(void)
{
    AcquireSRWLockExclusive(&g_lock);
    VkResult result = VK_SUCCESS;
    if (!g_instance_extensions) {
        result = VK_ERROR_INITIALIZATION_FAILED;
        MvkEncoder *e = mvk_call_begin(MVK_OP_INSTANCE_EXTENSIONS);
        MvkDecoder *d = mvk_call_wait(e);
        if (d) {
            result = (VkResult)mvk_get_u32(d);
            if (result == VK_SUCCESS) {
                g_host_api = mvk_get_u32(d);
                uint32_t n = mvk_get_u32(d);
                VkExtensionProperties *list = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(*list));
                if (list) {
                    uint32_t kept = 0;
                    for (uint32_t i = 0; i < n; i++) {
                        VkExtensionProperties ext;
                        mvk_get_bytes(d, &ext, sizeof(ext));
                        if (!is_disallowed_vk_extension(ext.extensionName))
                            list[kept++] = ext;
                    }
                    g_instance_extension_count = kept;
                    g_instance_extensions = list;
                } else {
                    result = VK_ERROR_OUT_OF_HOST_MEMORY;
                }
            }
        }
        mvk_call_done(d);
    }
    ReleaseSRWLockExclusive(&g_lock);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t *version)
{
    if (load_instance_extensions() != VK_SUCCESS)
        return VK_ERROR_INITIALIZATION_FAILED;
    *version = g_host_api < MVK_API_VERSION ? g_host_api : MVK_API_VERSION;
    return VK_SUCCESS;
}

static VkResult copy_properties(const VkExtensionProperties *list, uint32_t n, uint32_t *count,
                                VkExtensionProperties *out)
{
    if (!out) {
        *count = n;
        return VK_SUCCESS;
    }
    uint32_t copy = *count < n ? *count : n;
    memcpy(out, list, copy * sizeof(*list));
    *count = copy;
    return copy < n ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char *layer, uint32_t *count,
                                                                      VkExtensionProperties *properties)
{
    if (layer)
        return VK_ERROR_LAYER_NOT_PRESENT;
    VkResult r = load_instance_extensions();
    if (r != VK_SUCCESS)
        return r;
    return copy_properties(g_instance_extensions, g_instance_extension_count, count, properties);
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t *count, VkLayerProperties *properties)
{
    *count = 0;
    return VK_SUCCESS;
}

static BOOL listed(const VkExtensionProperties *list, uint32_t n, const char *name)
{
    for (uint32_t i = 0; i < n; i++)
        if (!strcmp(list[i].extensionName, name))
            return TRUE;
    return FALSE;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *allocator,
                                                VkInstance *out)
{
    VkResult r = load_instance_extensions();
    if (r != VK_SUCCESS)
        return r;
    if (info->enabledLayerCount)
        return VK_ERROR_LAYER_NOT_PRESENT;
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++)
        if (!listed(g_instance_extensions, g_instance_extension_count, info->ppEnabledExtensionNames[i]))
            return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkInstance instance = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*instance));
    if (!instance)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    instance->obj.loader_magic = MVK_LOADER_MAGIC;
    instance->obj.id = mvk_new_id();
    instance->api_version = info->pApplicationInfo ? info->pApplicationInfo->apiVersion : VK_API_VERSION_1_0;
    MvkEncoder *e = mvk_call_begin(MVK_OP_CREATE_INSTANCE);
    mvk_put_u64(e, instance->obj.id);
    mvk_put_VkInstanceCreateInfo(e, info);
    MvkDecoder *d = mvk_call_wait(e);
    r = d ? (VkResult)mvk_get_u32(d) : VK_ERROR_INITIALIZATION_FAILED;
    mvk_call_done(d);
    if (r != VK_SUCCESS) {
        HeapFree(GetProcessHeap(), 0, instance);
        return r;
    }
    *out = instance;
    return VK_SUCCESS;
}

static void free_physical_cache(MvkPhysicalCache *c);
static void physical_cache_set_driver(
  VkPhysicalDevice p, ULONG raw_driver, const USHORT parts[4]
);

VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks *allocator)
{
    if (!instance)
        return;
    MvkEncoder *e = mvk_call_begin(MVK_OP_DESTROY_INSTANCE);
    mvk_put_u64(e, instance->obj.id);
    mvk_call_end(e);
    for (uint32_t i = 0; i < instance->physical_count; i++) {
        free_physical_cache(instance->physical[i]->cache);
        HeapFree(GetProcessHeap(), 0, instance->physical[i]);
    }
    HeapFree(GetProcessHeap(), 0, instance);
}

/* ------------------------------------------------------------------ physical devices */

static VkResult load_physical_devices(VkInstance instance)
{
    if (instance->physical_count)
        return VK_SUCCESS;
    uint64_t ids[16];
    for (int i = 0; i < 16; i++)
        ids[i] = mvk_new_id();
    MvkEncoder *e = mvk_call_begin(MVK_OP_PHYSICAL_DEVICES);
    mvk_put_u32(e, 16);
    for (int i = 0; i < 16; i++)
        mvk_put_u64(e, ids[i]);
    MvkDecoder *d = mvk_call_wait(e);
    VkResult r = d ? (VkResult)mvk_get_u32(d) : VK_ERROR_INITIALIZATION_FAILED;
    uint32_t n = d ? mvk_get_u32(d) : 0;
    uint32_t importable[16] = {}, vram[16] = {};
    for (uint32_t i = 0; i < n && i < 16; i++) {
        importable[i] = d ? mvk_get_u32(d) : 0;
        vram[i] = d ? mvk_get_u32(d) : 0;
    }
    mvk_call_done(d);
    if (r != VK_SUCCESS)
        return r;
    VkPhysicalDevice found[16] = {};
    uint32_t found_imp[16] = {};
    uint32_t found_count = 0;
    BOOL has_hw = FALSE;
    for (uint32_t i = 0; i < n && i < 16; i++) {
      VkPhysicalDevice p = HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*p)
      );
      if (!p) {
        for (uint32_t k = 0; k < found_count; k++) {
          free_physical_cache(found[k]->cache);
          HeapFree(GetProcessHeap(), 0, found[k]);
        }
        return VK_ERROR_OUT_OF_HOST_MEMORY;
      }
      p->obj.loader_magic = MVK_LOADER_MAGIC;
      p->obj.id = ids[i];
      p->instance = instance;
      p->vram_types = vram[i];
      mvk_raw_vkGetPhysicalDeviceProperties(p, &p->properties);
      ULONG raw_driver = p->properties.driverVersion;
      USHORT parts[4] = {31, 0, 63, 7};
      if (MimeArm64Machine()) {
        p->properties.vendorID = 0x5143u;
        p->properties.deviceID = 0x36334330u;
        copy_cstr(p->properties.deviceName, sizeof(p->properties.deviceName),
                  "Qualcomm(R) Adreno(TM) X1-85 GPU");
        p->properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
        p->properties.driverVersion = (31u << 22) | (63u << 12) | 7u;
      }
      else {
        sanitize_device_name(p->properties.deviceName);
        MimeGpuDriverVersion(p->properties.vendorID, raw_driver, parts);
        p->properties.driverVersion =
          MimeGpuVulkanDriverVersion(p->properties.vendorID, raw_driver);
      }
      synth_uuid(p->properties.pipelineCacheUUID,
                 ((uint64_t)p->properties.vendorID << 32) |
                 p->properties.deviceID,
                 ((uint64_t)p->properties.driverVersion << 32) | 0x50435549ULL,
                 p->properties.deviceName, strlen(p->properties.deviceName));
      physical_cache_set_driver(p, raw_driver, parts);
      if (p->properties.apiVersion > MVK_API_VERSION)
        p->properties.apiVersion = MVK_API_VERSION;
      if (p->properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU)
        has_hw = TRUE;
      found[found_count] = p;
      found_imp[found_count] = importable[i];
      found_count++;
    }
    for (uint32_t i = 0; i < found_count; i++) {
      VkPhysicalDevice p = found[i];
      if (has_hw && p->properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
        free_physical_cache(p->cache);
        HeapFree(GetProcessHeap(), 0, p);
        continue;
      }
      instance->physical[instance->physical_count++] = p;
      mvk_raw_vkGetPhysicalDeviceMemoryProperties(p, &p->memory);
      /* the guest maps its ram the host imports, and video memory the host maps for it. */
      for (uint32_t t = 0; t < p->memory.memoryTypeCount; t++) {
        if (!((found_imp[i] | p->vram_types) & (1u << t))) {
          p->memory.memoryTypes[t].propertyFlags &=
            ~(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
              VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        }
      }
      p->memory_known = 1;
    }
    for (uint32_t i = n; i < 16; i++)
        mvk_free_id(ids[i]);
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance instance, uint32_t *count, VkPhysicalDevice *out)
{
    VkResult r = load_physical_devices(instance);
    if (r != VK_SUCCESS)
        return r;
    if (!out) {
        *count = instance->physical_count;
        return VK_SUCCESS;
    }
    uint32_t n = *count < instance->physical_count ? *count : instance->physical_count;
    for (uint32_t i = 0; i < n; i++)
        out[i] = instance->physical[i];
    *count = n;
    return n < instance->physical_count ? VK_INCOMPLETE : VK_SUCCESS;
}

/* every physical device is a group of its own. */
VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDeviceGroups(VkInstance instance, uint32_t *count,
                                                               VkPhysicalDeviceGroupProperties *out)
{
    VkResult r = load_physical_devices(instance);
    if (r != VK_SUCCESS)
        return r;
    if (!out) {
        *count = instance->physical_count;
        return VK_SUCCESS;
    }
    uint32_t n = *count < instance->physical_count ? *count : instance->physical_count;
    for (uint32_t i = 0; i < n; i++) {
        out[i].physicalDeviceCount = 1;
        memset(out[i].physicalDevices, 0, sizeof(out[i].physicalDevices));
        out[i].physicalDevices[0] = instance->physical[i];
        out[i].subsetAllocation = VK_FALSE;
    }
    *count = n;
    return n < instance->physical_count ? VK_INCOMPLETE : VK_SUCCESS;
}

/* ------------------------------------------------------------------ physical device query cache */

#define CORE_FORMATS 256
#define IMG_FMT_SLOTS 2048
#define CORE_DESC_TYPES 32

typedef struct ChainEntry {
    VkStructureType sType;
    size_t size;
    uint8_t *bytes;
} ChainEntry;

typedef struct ChainCache {
    ChainEntry *items;
    uint32_t count, cap;
} ChainCache;

typedef struct ExtFmtEntry {
    VkFormat format;
    uint8_t has_fmt, has_fmt3;
    VkFormatProperties fmt;
    VkFormatProperties3 fmt3;
} ExtFmtEntry;

typedef struct ImgFmtKey {
    VkFormat format;
    VkImageType type;
    VkImageTiling tiling;
    VkImageUsageFlags usage;
    VkImageCreateFlags flags;
} ImgFmtKey;

typedef struct ImgFmtEntry {
    uint8_t used;
    ImgFmtKey key;
    VkResult result;
    VkImageFormatProperties props;
} ImgFmtEntry;

typedef struct SparseFmtEntry {
    VkFormat format;
    VkImageType type;
    VkSampleCountFlagBits samples;
    VkImageUsageFlags usage;
    VkImageTiling tiling;
    uint32_t count;
    VkSparseImageFormatProperties *items;
} SparseFmtEntry;

typedef struct ExtBufEntry {
    VkBufferCreateFlags flags;
    VkBufferUsageFlags usage;
    VkExternalMemoryHandleTypeFlagBits handle_type;
    VkExternalMemoryProperties props;
} ExtBufEntry;

typedef struct ExtSyncEntry {
    uint32_t handle_type;
    VkExternalFenceProperties fence;
    VkExternalSemaphoreProperties sem;
} ExtSyncEntry;

typedef struct DescSizeExtEntry {
    VkDescriptorType type;
    VkDeviceSize size;
} DescSizeExtEntry;

struct MvkPhysicalCache {
    SRWLOCK lock;
    uint8_t features_known;
    VkPhysicalDeviceFeatures features;
    ChainCache features_chain;
    ChainCache props_chain;

    uint8_t fmt_known[CORE_FORMATS];
    VkFormatProperties fmt[CORE_FORMATS];
    uint8_t fmt3_known[CORE_FORMATS];
    VkFormatProperties3 fmt3[CORE_FORMATS];
    ExtFmtEntry *ext_fmt;
    uint32_t ext_fmt_count, ext_fmt_cap;

    uint8_t queues_known;
    uint32_t queue_count;
    VkQueueFamilyProperties *queues;

    ImgFmtEntry *img_fmt;
    uint32_t img_fmt_used;

    SparseFmtEntry *sparse_fmt;
    uint32_t sparse_fmt_count, sparse_fmt_cap;

    ExtBufEntry *ext_buf;
    uint32_t ext_buf_count, ext_buf_cap;
    ExtSyncEntry *ext_fence;
    uint32_t ext_fence_count, ext_fence_cap;
    ExtSyncEntry *ext_sem;
    uint32_t ext_sem_count, ext_sem_cap;

    uint8_t desc_size_known[CORE_DESC_TYPES];
    VkDeviceSize desc_size[CORE_DESC_TYPES];
    DescSizeExtEntry *desc_size_ext;
    uint32_t desc_size_ext_count, desc_size_ext_cap;

    uint8_t luid_known;
    uint8_t luid_valid;
    LUID luid;

    uint8_t pci_known;
    uint8_t pci_valid;
    uint32_t pci_domain;
    uint32_t pci_bus;
    uint32_t pci_device;
    uint32_t pci_function;

    uint8_t driver_parts_known;
    ULONG raw_driver_version;
    USHORT driver_parts[4];
};

static MvkPhysicalCache *physical_cache(VkPhysicalDevice physical)
{
    MvkPhysicalCache *c = __atomic_load_n(&physical->cache, __ATOMIC_ACQUIRE);
    if (c)
        return c;
    AcquireSRWLockExclusive(&g_lock);
    c = physical->cache;
    if (!c) {
        c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
        if (c) {
            InitializeSRWLock(&c->lock);
            __atomic_store_n(&physical->cache, c, __ATOMIC_RELEASE);
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    return c;
}

static void physical_cache_set_driver(
  VkPhysicalDevice p, ULONG raw_driver, const USHORT parts[4]
)
{
  MvkPhysicalCache *c = physical_cache(p);
  if (!c)
    return;
  c->raw_driver_version = raw_driver;
  memcpy(c->driver_parts, parts, sizeof(c->driver_parts));
  c->driver_parts_known = 1;
}

static void free_chain_cache(ChainCache *cc)
{
    for (uint32_t i = 0; i < cc->count; i++)
        HeapFree(GetProcessHeap(), 0, cc->items[i].bytes);
    if (cc->items)
        HeapFree(GetProcessHeap(), 0, cc->items);
}

static void free_physical_cache(MvkPhysicalCache *c)
{
    if (!c)
        return;
    free_chain_cache(&c->features_chain);
    free_chain_cache(&c->props_chain);
    if (c->ext_fmt)
        HeapFree(GetProcessHeap(), 0, c->ext_fmt);
    if (c->queues)
        HeapFree(GetProcessHeap(), 0, c->queues);
    if (c->img_fmt)
        HeapFree(GetProcessHeap(), 0, c->img_fmt);
    for (uint32_t i = 0; i < c->sparse_fmt_count; i++)
        if (c->sparse_fmt[i].items)
            HeapFree(GetProcessHeap(), 0, c->sparse_fmt[i].items);
    if (c->sparse_fmt)
        HeapFree(GetProcessHeap(), 0, c->sparse_fmt);
    if (c->ext_buf)
        HeapFree(GetProcessHeap(), 0, c->ext_buf);
    if (c->ext_fence)
        HeapFree(GetProcessHeap(), 0, c->ext_fence);
    if (c->ext_sem)
        HeapFree(GetProcessHeap(), 0, c->ext_sem);
    if (c->desc_size_ext)
        HeapFree(GetProcessHeap(), 0, c->desc_size_ext);
    HeapFree(GetProcessHeap(), 0, c);
}

static const ChainEntry *chain_find(const ChainCache *cc, VkStructureType sType)
{
    for (uint32_t i = 0; i < cc->count; i++)
        if (cc->items[i].sType == sType)
            return &cc->items[i];
    return nullptr;
}

static void chain_put(ChainCache *cc, const VkBaseOutStructure *s)
{
    size_t sz = mvk_struct_flat_size(s->sType);
    if (!sz || chain_find(cc, s->sType))
        return;
    if (cc->count == cc->cap) {
        uint32_t n = cc->cap ? cc->cap * 2 : 16;
        ChainEntry *list = HeapAlloc(GetProcessHeap(), 0, n * sizeof(*list));
        if (!list)
            return;
        if (cc->items) {
            memcpy(list, cc->items, cc->count * sizeof(*list));
            HeapFree(GetProcessHeap(), 0, cc->items);
        }
        cc->items = list;
        cc->cap = n;
    }
    uint8_t *copy = HeapAlloc(GetProcessHeap(), 0, sz);
    if (!copy)
        return;
    memcpy(copy, s, sz);
    cc->items[cc->count++] = (ChainEntry){s->sType, sz, copy};
}

static BOOL chain_try_fill(const ChainCache *cc, VkBaseOutStructure *next)
{
    for (VkBaseOutStructure *s = next; s; s = s->pNext) {
        if (!mvk_struct_size(s->sType))
            continue;
        if (!mvk_struct_flat_size(s->sType) || !chain_find(cc, s->sType))
            return FALSE;
    }
    size_t hdr = sizeof(VkBaseOutStructure);
    for (VkBaseOutStructure *s = next; s; s = s->pNext) {
        if (!mvk_struct_size(s->sType))
            continue;
        const ChainEntry *e = chain_find(cc, s->sType);
        if (e && e->size > hdr)
            memcpy((uint8_t *)s + hdr, e->bytes + hdr, e->size - hdr);
    }
    return TRUE;
}

static void chain_store_all(ChainCache *cc, const VkBaseOutStructure *next)
{
    for (const VkBaseOutStructure *s = next; s; s = s->pNext)
        chain_put(cc, s);
}

static BOOL query_kmt_luid(VkPhysicalDevice physical, LUID *out)
{
  typedef LONG(WINAPI *ENUM_FN)(void *);
  typedef LONG(WINAPI *QUERY_INFO_FN)(void *);
  typedef LONG(WINAPI *CLOSE_FN)(void *);

  HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
  if (!gdi)
    gdi = LoadLibraryW(L"gdi32.dll");
  if (!gdi)
    return FALSE;

  ENUM_FN enum_fn = (ENUM_FN)GetProcAddress(gdi, "D3DKMTEnumAdapters");
  QUERY_INFO_FN query_fn =
    (QUERY_INFO_FN)GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
  CLOSE_FN close_fn = (CLOSE_FN)GetProcAddress(gdi, "D3DKMTCloseAdapter");
  if (!enum_fn)
    return FALSE;

  struct {
    UINT NumAdapters;
    struct {
      UINT Handle;
      LUID AdapterLuid;
      ULONG NumOfSources;
      BOOL PrecisePresentRegionsPreferred;
    } Adapters[16];
  } e = {};
  if (enum_fn(&e) != 0)
    return FALSE;

  UINT count = e.NumAdapters;
  if (count > RTL_NUMBER_OF(e.Adapters))
    count = RTL_NUMBER_OF(e.Adapters);

  uint32_t same_ordinal = 0;
  uint32_t phys_index = 0;
  VkInstance inst = physical->instance;
  for (uint32_t i = 0; inst && i < inst->physical_count; i++) {
    if (inst->physical[i] == physical) {
      phys_index = i;
      break;
    }
    if (inst->physical[i]->properties.vendorID ==
          physical->properties.vendorID &&
        inst->physical[i]->properties.deviceID ==
          physical->properties.deviceID)
      same_ordinal++;
  }

  BOOL found_exact = FALSE;
  BOOL found_fallback = FALSE;
  LUID exact_luid = {};
  LUID fallback_luid = {};
  uint32_t exact_seen = 0;
  uint32_t hw_seen = 0;

  for (UINT i = 0; i < count; i++) {
    UINT h = e.Adapters[i].Handle;
    UINT type = 0;
    UINT vendor = 0;
    UINT device = 0;
    BOOL queried = FALSE;
    if (query_fn && h) {
      struct {
        UINT hAdapter;
        UINT Type;
        void *PrivateDriverData;
        UINT PrivateDriverDataSize;
      } qt = {h, 15u, &type, sizeof(type)};
      if (query_fn(&qt) == 0)
        queried = TRUE;
      UINT ids[7] = {};
      qt.Type = 31u;
      qt.PrivateDriverData = ids;
      qt.PrivateDriverDataSize = sizeof(ids);
      if (query_fn(&qt) == 0) {
        vendor = ids[1];
        device = ids[2];
      }
    }
    if (close_fn && h) {
      struct {
        UINT hAdapter;
      } close_arg = {h};
      close_fn(&close_arg);
    }

    if (queried && ((type & 0x4u) || vendor == 0x1414u))
      continue;
    if (!queried && count > 1 && i + 1 == count)
      continue;

    if (!found_fallback && hw_seen == phys_index) {
      fallback_luid = e.Adapters[i].AdapterLuid;
      found_fallback = TRUE;
    }
    hw_seen++;

    if (!found_exact && vendor == physical->properties.vendorID &&
        device == physical->properties.deviceID) {
      if (exact_seen == same_ordinal) {
        exact_luid = e.Adapters[i].AdapterLuid;
        found_exact = TRUE;
      }
      exact_seen++;
    }
  }

  if (found_exact) {
    *out = exact_luid;
    return TRUE;
  }
  if (found_fallback) {
    *out = fallback_luid;
    return TRUE;
  }
  return FALSE;
}

static BOOL resolve_kmt_luid(VkPhysicalDevice physical, LUID *out)
{
  MvkPhysicalCache *c = physical_cache(physical);
  if (c) {
    AcquireSRWLockShared(&c->lock);
    uint8_t known = c->luid_known;
    uint8_t valid = c->luid_valid;
    LUID cached = c->luid;
    ReleaseSRWLockShared(&c->lock);
    if (known) {
      if (valid)
        *out = cached;
      return valid != 0;
    }
  }

  LUID resolved = {};
  BOOL ok = query_kmt_luid(physical, &resolved);
  if (ok && c) {
    AcquireSRWLockExclusive(&c->lock);
    if (!c->luid_known) {
      c->luid = resolved;
      c->luid_valid = 1;
      c->luid_known = 1;
    }
    else {
      resolved = c->luid;
    }
    ReleaseSRWLockExclusive(&c->lock);
  }
  if (ok)
    *out = resolved;
  return ok;
}

static void sanitize_id_uuids(
  VkPhysicalDevice physical,
  uint8_t device_uuid[VK_UUID_SIZE],
  uint8_t driver_uuid[VK_UUID_SIZE],
  const LUID *luid,
  BOOL has_luid
)
{
  const VkPhysicalDeviceProperties *p = &physical->properties;
  uint64_t drv_lo = ((uint64_t)p->vendorID << 32) | p->driverVersion;
  uint64_t drv_hi = 0x4452565555494401ULL;
  synth_uuid(driver_uuid, drv_lo, drv_hi, p->deviceName,
             strlen(p->deviceName));

  uint64_t dev_lo = ((uint64_t)p->vendorID << 32) | p->deviceID;
  uint64_t dev_hi = has_luid
    ? (((uint64_t)(uint32_t)luid->HighPart << 32) | luid->LowPart)
    : 0x4445565555494401ULL;
  synth_uuid(device_uuid, dev_lo, dev_hi, p->deviceName,
             strlen(p->deviceName));
}

static BOOL parse_w_uint_after(const WCHAR *text, const WCHAR *prefix,
                               uint32_t *out)
{
  size_t plen = wcslen(prefix);
  for (const WCHAR *p = text; *p; p++) {
    if (_wcsnicmp(p, prefix, plen) == 0) {
      p += plen;
      if (*p < L'0' || *p > L'9') {
        return FALSE;
      }
      uint32_t v = 0;
      while (*p >= L'0' && *p <= L'9') {
        v = v * 10u + (uint32_t)(*p - L'0');
        p++;
      }
      *out = v;
      return TRUE;
    }
  }
  return FALSE;
}

static BOOL parse_w_hex16_after(const WCHAR *text, const WCHAR *prefix,
                                uint32_t *out)
{
  size_t plen = wcslen(prefix);
  for (const WCHAR *p = text; *p; p++) {
    if (_wcsnicmp(p, prefix, plen) == 0) {
      p += plen;
      uint32_t v = 0;
      uint32_t digits = 0;
      while (digits < 4) {
        WCHAR ch = p[digits];
        uint32_t d = 0;
        if (ch >= L'0' && ch <= L'9') {
          d = (uint32_t)(ch - L'0');
        }
        else if (ch >= L'a' && ch <= L'f') {
          d = (uint32_t)(ch - L'a' + 10);
        }
        else if (ch >= L'A' && ch <= L'F') {
          d = (uint32_t)(ch - L'A' + 10);
        }
        else {
          break;
        }
        v = (v << 4) | d;
        digits++;
      }
      if (digits) {
        *out = v;
        return TRUE;
      }
    }
  }
  return FALSE;
}

static BOOL query_guest_pci_bus_info(
  VkPhysicalDevice physical,
  uint32_t *dom_out,
  uint32_t *bus_out,
  uint32_t *dev_out,
  uint32_t *fn_out
)
{
  HKEY pci_key = nullptr;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Enum\\PCI",
        0, KEY_READ, &pci_key) != 0) {
    return FALSE;
  }

  uint32_t same_ordinal = 0;
  uint32_t phys_index = 0;
  VkInstance inst = physical->instance;
  for (uint32_t i = 0; inst && i < inst->physical_count; i++) {
    if (inst->physical[i] == physical) {
      phys_index = i;
      break;
    }
    if (inst->physical[i]->properties.vendorID ==
          physical->properties.vendorID &&
        inst->physical[i]->properties.deviceID ==
          physical->properties.deviceID) {
      same_ordinal++;
    }
  }

  BOOL found_exact = FALSE;
  BOOL found_fallback = FALSE;
  uint32_t ex_bus = 0, ex_dev = 0, ex_fn = 0;
  uint32_t fb_bus = 0, fb_dev = 0, fb_fn = 0;
  uint32_t exact_seen = 0;
  uint32_t disp_seen = 0;

  for (DWORD i = 0; ; i++) {
    WCHAR dev_name[256];
    DWORD dev_len = RTL_NUMBER_OF(dev_name);
    if (RegEnumKeyExW(
          pci_key, i, dev_name, &dev_len,
          nullptr, nullptr, nullptr, nullptr) != 0) {
      break;
    }
    uint32_t ven = 0, dev_id = 0;
    BOOL have_ven = parse_w_hex16_after(dev_name, L"VEN_", &ven);
    BOOL have_dev = parse_w_hex16_after(dev_name, L"DEV_", &dev_id);

    HKEY dev_key = nullptr;
    if (RegOpenKeyExW(pci_key, dev_name, 0, KEY_READ, &dev_key) != 0) {
      continue;
    }
    for (DWORD j = 0; ; j++) {
      WCHAR inst_name[128];
      DWORD inst_len = RTL_NUMBER_OF(inst_name);
      if (RegEnumKeyExW(
            dev_key, j, inst_name, &inst_len,
            nullptr, nullptr, nullptr, nullptr) != 0) {
        break;
      }
      HKEY inst_key = nullptr;
      if (RegOpenKeyExW(dev_key, inst_name, 0, KEY_READ, &inst_key) != 0) {
        continue;
      }
      WCHAR cls[64] = {};
      DWORD bytes = sizeof(cls) - sizeof(WCHAR), rtype = 0;
      BOOL is_disp = FALSE;
      if (RegQueryValueExW(
            inst_key, L"ClassGUID", nullptr, &rtype,
            (BYTE *)cls, &bytes) == 0 && rtype == REG_SZ &&
          _wcsicmp(cls, L"{4d36e968-e325-11ce-bfc1-08002be10318}") == 0) {
        is_disp = TRUE;
      }
      else {
        bytes = sizeof(cls) - sizeof(WCHAR);
        if (RegQueryValueExW(
              inst_key, L"Class", nullptr, &rtype,
              (BYTE *)cls, &bytes) == 0 && rtype == REG_SZ &&
            _wcsicmp(cls, L"Display") == 0) {
          is_disp = TRUE;
        }
      }
      if (is_disp) {
        uint32_t bus = 0, dev = 0, fn = 0;
        BOOL have_bdf = FALSE;
        WCHAR loc[256] = {};
        bytes = sizeof(loc) - sizeof(WCHAR);
        if (RegQueryValueExW(
              inst_key, L"LocationInformation", nullptr, &rtype,
              (BYTE *)loc, &bytes) == 0 && rtype == REG_SZ &&
            parse_w_uint_after(loc, L"PCI bus ", &bus) &&
            parse_w_uint_after(loc, L"device ", &dev) &&
            parse_w_uint_after(loc, L"function ", &fn)) {
          have_bdf = TRUE;
        }
        else {
          DWORD reg_bus = 0, reg_addr = 0;
          bytes = sizeof(reg_bus);
          BOOL ok_bus = RegQueryValueExW(
            inst_key, L"BusNumber", nullptr, &rtype,
            (BYTE *)&reg_bus, &bytes) == 0 && rtype == REG_DWORD;
          bytes = sizeof(reg_addr);
          BOOL ok_addr = RegQueryValueExW(
            inst_key, L"Address", nullptr, &rtype,
            (BYTE *)&reg_addr, &bytes) == 0 && rtype == REG_DWORD;
          if (ok_bus && ok_addr) {
            bus = reg_bus;
            dev = (reg_addr >> 16) & 0xFFFFu;
            fn = reg_addr & 0xFFFFu;
            have_bdf = TRUE;
          }
        }
        if (have_bdf) {
          if (!found_fallback && disp_seen == phys_index) {
            fb_bus = bus;
            fb_dev = dev;
            fb_fn = fn;
            found_fallback = TRUE;
          }
          disp_seen++;
          if (!found_exact && have_ven && have_dev &&
              ven == physical->properties.vendorID &&
              dev_id == physical->properties.deviceID) {
            if (exact_seen == same_ordinal) {
              ex_bus = bus;
              ex_dev = dev;
              ex_fn = fn;
              found_exact = TRUE;
            }
            exact_seen++;
          }
        }
      }
      RegCloseKey(inst_key);
    }
    RegCloseKey(dev_key);
  }
  RegCloseKey(pci_key);

  if (found_exact) {
    *dom_out = 0;
    *bus_out = ex_bus;
    *dev_out = ex_dev;
    *fn_out = ex_fn;
    return TRUE;
  }
  if (found_fallback) {
    *dom_out = 0;
    *bus_out = fb_bus;
    *dev_out = fb_dev;
    *fn_out = fb_fn;
    return TRUE;
  }
  return FALSE;
}

static BOOL resolve_pci_bus_info(
  VkPhysicalDevice physical,
  uint32_t *dom_out,
  uint32_t *bus_out,
  uint32_t *dev_out,
  uint32_t *fn_out
)
{
  MvkPhysicalCache *c = physical_cache(physical);
  if (c) {
    AcquireSRWLockShared(&c->lock);
    uint8_t known = c->pci_known;
    uint8_t valid = c->pci_valid;
    uint32_t dom = c->pci_domain;
    uint32_t bus = c->pci_bus;
    uint32_t dev = c->pci_device;
    uint32_t fn = c->pci_function;
    ReleaseSRWLockShared(&c->lock);
    if (known) {
      if (valid) {
        *dom_out = dom;
        *bus_out = bus;
        *dev_out = dev;
        *fn_out = fn;
      }
      return valid != 0;
    }
  }

  uint32_t dom = 0, bus = 0, dev = 0, fn = 0;
  BOOL ok = query_guest_pci_bus_info(physical, &dom, &bus, &dev, &fn);
  if (ok && c) {
    AcquireSRWLockExclusive(&c->lock);
    if (!c->pci_known) {
      c->pci_domain = dom;
      c->pci_bus = bus;
      c->pci_device = dev;
      c->pci_function = fn;
      c->pci_valid = 1;
      c->pci_known = 1;
    }
    else {
      dom = c->pci_domain;
      bus = c->pci_bus;
      dev = c->pci_device;
      fn = c->pci_function;
    }
    ReleaseSRWLockExclusive(&c->lock);
  }
  if (ok) {
    *dom_out = dom;
    *bus_out = bus;
    *dev_out = dev;
    *fn_out = fn;
  }
  return ok;
}

static BOOL sanitize_props_chain(
  VkPhysicalDevice physical,
  VkBaseOutStructure *next
)
{
  BOOL all_cacheable = TRUE;
  USHORT parts[4] = {};
  ULONG raw_driver = physical->properties.driverVersion;
  MvkPhysicalCache *c = physical_cache(physical);
  if (c && c->driver_parts_known) {
    memcpy(parts, c->driver_parts, sizeof(parts));
    raw_driver = c->raw_driver_version;
  }
  else {
    MimeGpuDriverVersion(physical->properties.vendorID, raw_driver, parts);
  }

  for (VkBaseOutStructure *s = next; s; s = s->pNext) {
    if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES) {
      VkPhysicalDeviceDriverProperties *dp =
        (VkPhysicalDeviceDriverProperties *)s;
      sanitize_driver_fields(&physical->properties, parts, raw_driver,
                             &dp->driverID, dp->driverName, dp->driverInfo);
    }
    else if (s->sType ==
             VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES) {
      VkPhysicalDeviceVulkan12Properties *p12 =
        (VkPhysicalDeviceVulkan12Properties *)s;
      sanitize_driver_fields(&physical->properties, parts, raw_driver,
                             &p12->driverID, p12->driverName, p12->driverInfo);
    }
    else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES) {
      VkPhysicalDeviceIDProperties *id = (VkPhysicalDeviceIDProperties *)s;
      LUID luid = {};
      BOOL ok = resolve_kmt_luid(physical, &luid);
      if (ok) {
        memcpy(id->deviceLUID, &luid, sizeof(luid));
        id->deviceNodeMask = 1u;
        id->deviceLUIDValid = VK_TRUE;
      }
      else {
        all_cacheable = FALSE;
      }
      sanitize_id_uuids(physical, id->deviceUUID, id->driverUUID, &luid, ok);
    }
    else if (s->sType ==
             VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES) {
      VkPhysicalDeviceVulkan11Properties *p11 =
        (VkPhysicalDeviceVulkan11Properties *)s;
      LUID luid = {};
      BOOL ok = resolve_kmt_luid(physical, &luid);
      if (ok) {
        memcpy(p11->deviceLUID, &luid, sizeof(luid));
        p11->deviceNodeMask = 1u;
        p11->deviceLUIDValid = VK_TRUE;
      }
      else {
        all_cacheable = FALSE;
      }
      sanitize_id_uuids(physical, p11->deviceUUID, p11->driverUUID, &luid, ok);
    }
    else if (s->sType ==
             VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT) {
      VkPhysicalDevicePCIBusInfoPropertiesEXT *pci =
        (VkPhysicalDevicePCIBusInfoPropertiesEXT *)s;
      uint32_t dom = 0, bus = 0, dev = 0, fn = 0;
      if (resolve_pci_bus_info(physical, &dom, &bus, &dev, &fn)) {
        pci->pciDomain = dom;
        pci->pciBus = bus;
        pci->pciDevice = dev;
        pci->pciFunction = fn;
      }
      else {
        all_cacheable = FALSE;
      }
    }
  }
  return all_cacheable;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice physical, VkPhysicalDeviceProperties *out)
{
    *out = physical->properties;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice physical, VkPhysicalDeviceProperties2 *out)
{
    if (!out->pNext) {
        out->properties = physical->properties;
        return;
    }
    MvkPhysicalCache *c = physical_cache(physical);
    if (c) {
        AcquireSRWLockShared(&c->lock);
        BOOL hit = chain_try_fill(&c->props_chain, out->pNext);
        ReleaseSRWLockShared(&c->lock);
        if (hit) {
            out->properties = physical->properties;
            return;
        }
    }
    mvk_raw_vkGetPhysicalDeviceProperties2(physical, out);
    out->properties = physical->properties;
    BOOL cacheable = sanitize_props_chain(physical, out->pNext);
    if (c && cacheable) {
        AcquireSRWLockExclusive(&c->lock);
        chain_store_all(&c->props_chain, out->pNext);
        ReleaseSRWLockExclusive(&c->lock);
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice physical, VkPhysicalDeviceFeatures *out)
{
    MvkPhysicalCache *c = physical_cache(physical);
    if (c) {
        AcquireSRWLockShared(&c->lock);
        BOOL hit = c->features_known != 0;
        if (hit)
            *out = c->features;
        ReleaseSRWLockShared(&c->lock);
        if (hit)
            return;
    }
    mvk_raw_vkGetPhysicalDeviceFeatures(physical, out);
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        c->features = *out;
        c->features_known = 1;
        ReleaseSRWLockExclusive(&c->lock);
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice physical, VkPhysicalDeviceFeatures2 *out)
{
    if (!out->pNext) {
        vkGetPhysicalDeviceFeatures(physical, &out->features);
        return;
    }
    MvkPhysicalCache *c = physical_cache(physical);
    if (c) {
        AcquireSRWLockShared(&c->lock);
        BOOL hit = c->features_known && chain_try_fill(&c->features_chain, out->pNext);
        if (hit)
            out->features = c->features;
        ReleaseSRWLockShared(&c->lock);
        if (hit)
            return;
    }
    mvk_raw_vkGetPhysicalDeviceFeatures2(physical, out);
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        c->features = out->features;
        c->features_known = 1;
        chain_store_all(&c->features_chain, out->pNext);
        ReleaseSRWLockExclusive(&c->lock);
    }
}

static ExtFmtEntry *ext_fmt_find(MvkPhysicalCache *c, VkFormat format)
{
    for (uint32_t i = 0; i < c->ext_fmt_count; i++)
        if (c->ext_fmt[i].format == format)
            return &c->ext_fmt[i];
    return nullptr;
}

static ExtFmtEntry *ext_fmt_get_or_add(MvkPhysicalCache *c, VkFormat format)
{
    ExtFmtEntry *e = ext_fmt_find(c, format);
    if (e)
        return e;
    if (c->ext_fmt_count == c->ext_fmt_cap) {
        uint32_t n = c->ext_fmt_cap ? c->ext_fmt_cap * 2 : 32;
        ExtFmtEntry *list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n * sizeof(*list));
        if (!list)
            return nullptr;
        if (c->ext_fmt) {
            memcpy(list, c->ext_fmt, c->ext_fmt_count * sizeof(*list));
            HeapFree(GetProcessHeap(), 0, c->ext_fmt);
        }
        c->ext_fmt = list;
        c->ext_fmt_cap = n;
    }
    e = &c->ext_fmt[c->ext_fmt_count++];
    memset(e, 0, sizeof(*e));
    e->format = format;
    return e;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice physical, VkFormat format,
                                                               VkFormatProperties *out)
{
    MvkPhysicalCache *c = physical_cache(physical);
    uint32_t f = (uint32_t)format;
    if (c) {
        AcquireSRWLockShared(&c->lock);
        BOOL hit = FALSE;
        if (f < CORE_FORMATS) {
            if (c->fmt_known[f]) {
                *out = c->fmt[f];
                hit = TRUE;
            }
        } else {
            ExtFmtEntry *e = ext_fmt_find(c, format);
            if (e && e->has_fmt) {
                *out = e->fmt;
                hit = TRUE;
            }
        }
        ReleaseSRWLockShared(&c->lock);
        if (hit)
            return;
    }
    mvk_raw_vkGetPhysicalDeviceFormatProperties(physical, format, out);
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        if (f < CORE_FORMATS) {
            c->fmt[f] = *out;
            c->fmt_known[f] = 1;
        } else {
            ExtFmtEntry *e = ext_fmt_get_or_add(c, format);
            if (e) {
                e->fmt = *out;
                e->has_fmt = 1;
            }
        }
        ReleaseSRWLockExclusive(&c->lock);
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice physical, VkFormat format,
                                                                VkFormatProperties2 *out)
{
    if (!out->pNext) {
        vkGetPhysicalDeviceFormatProperties(physical, format, &out->formatProperties);
        return;
    }
    VkFormatProperties3 *fp3 = out->pNext;
    if (fp3->sType != VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3 || fp3->pNext) {
        mvk_raw_vkGetPhysicalDeviceFormatProperties2(physical, format, out);
        return;
    }
    MvkPhysicalCache *c = physical_cache(physical);
    uint32_t f = (uint32_t)format;
    if (c) {
        AcquireSRWLockShared(&c->lock);
        BOOL hit = FALSE;
        if (f < CORE_FORMATS) {
            if (c->fmt_known[f] && c->fmt3_known[f]) {
                out->formatProperties = c->fmt[f];
                fp3->linearTilingFeatures = c->fmt3[f].linearTilingFeatures;
                fp3->optimalTilingFeatures = c->fmt3[f].optimalTilingFeatures;
                fp3->bufferFeatures = c->fmt3[f].bufferFeatures;
                hit = TRUE;
            }
        } else {
            ExtFmtEntry *e = ext_fmt_find(c, format);
            if (e && e->has_fmt && e->has_fmt3) {
                out->formatProperties = e->fmt;
                fp3->linearTilingFeatures = e->fmt3.linearTilingFeatures;
                fp3->optimalTilingFeatures = e->fmt3.optimalTilingFeatures;
                fp3->bufferFeatures = e->fmt3.bufferFeatures;
                hit = TRUE;
            }
        }
        ReleaseSRWLockShared(&c->lock);
        if (hit)
            return;
    }
    mvk_raw_vkGetPhysicalDeviceFormatProperties2(physical, format, out);
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        if (f < CORE_FORMATS) {
            c->fmt[f] = out->formatProperties;
            c->fmt_known[f] = 1;
            c->fmt3[f] = *fp3;
            c->fmt3_known[f] = 1;
        } else {
            ExtFmtEntry *e = ext_fmt_get_or_add(c, format);
            if (e) {
                e->fmt = out->formatProperties;
                e->has_fmt = 1;
                e->fmt3 = *fp3;
                e->has_fmt3 = 1;
            }
        }
        ReleaseSRWLockExclusive(&c->lock);
    }
}

static BOOL load_queue_families(VkPhysicalDevice physical, MvkPhysicalCache *c)
{
    AcquireSRWLockShared(&c->lock);
    BOOL known = c->queues_known != 0;
    ReleaseSRWLockShared(&c->lock);
    if (known)
        return TRUE;
    uint32_t n = 0;
    mvk_raw_vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
    VkQueueFamilyProperties *list = n ? HeapAlloc(GetProcessHeap(), 0, n * sizeof(*list)) : nullptr;
    if (n && !list)
        return FALSE;
    if (n)
        mvk_raw_vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, list);
    AcquireSRWLockExclusive(&c->lock);
    if (!c->queues_known) {
        c->queues = list;
        c->queue_count = n;
        c->queues_known = 1;
        list = nullptr;
    }
    ReleaseSRWLockExclusive(&c->lock);
    if (list)
        HeapFree(GetProcessHeap(), 0, list);
    return TRUE;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physical, uint32_t *count,
                                                                    VkQueueFamilyProperties *out)
{
    MvkPhysicalCache *c = physical_cache(physical);
    if (!c || !load_queue_families(physical, c)) {
        mvk_raw_vkGetPhysicalDeviceQueueFamilyProperties(physical, count, out);
        return;
    }
    if (!out) {
        *count = c->queue_count;
        return;
    }
    uint32_t n = *count < c->queue_count ? *count : c->queue_count;
    if (n)
        memcpy(out, c->queues, n * sizeof(*out));
    *count = n;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice physical, uint32_t *count,
                                                                     VkQueueFamilyProperties2 *out)
{
    MvkPhysicalCache *c = physical_cache(physical);
    if (out) {
        for (uint32_t i = 0; i < *count; i++)
            if (out[i].pNext) {
                mvk_raw_vkGetPhysicalDeviceQueueFamilyProperties2(physical, count, out);
                return;
            }
    }
    if (!c || !load_queue_families(physical, c)) {
        mvk_raw_vkGetPhysicalDeviceQueueFamilyProperties2(physical, count, out);
        return;
    }
    if (!out) {
        *count = c->queue_count;
        return;
    }
    uint32_t n = *count < c->queue_count ? *count : c->queue_count;
    for (uint32_t i = 0; i < n; i++)
        out[i].queueFamilyProperties = c->queues[i];
    *count = n;
}

static uint32_t hash_img_fmt(const ImgFmtKey *k)
{
    uint32_t h = 2166136261u;
    const uint32_t v[5] = {(uint32_t)k->format, (uint32_t)k->type, (uint32_t)k->tiling, k->usage, k->flags};
    for (int i = 0; i < 5; i++)
        h = (h ^ v[i]) * 16777619u;
    return h;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties(
    VkPhysicalDevice physical, VkFormat format, VkImageType type, VkImageTiling tiling, VkImageUsageFlags usage,
    VkImageCreateFlags flags, VkImageFormatProperties *out)
{
    MvkPhysicalCache *c = physical_cache(physical);
    ImgFmtKey key = {format, type, tiling, usage, flags};
    uint32_t h = hash_img_fmt(&key);
    if (c) {
        AcquireSRWLockShared(&c->lock);
        if (c->img_fmt) {
            for (uint32_t step = 0; step < 32; step++) {
                ImgFmtEntry *e = &c->img_fmt[(h + step) & (IMG_FMT_SLOTS - 1)];
                if (!e->used)
                    break;
                if (memcmp(&e->key, &key, sizeof(key)) == 0) {
                    VkResult r = e->result;
                    if (out && r == VK_SUCCESS)
                        *out = e->props;
                    ReleaseSRWLockShared(&c->lock);
                    return r;
                }
            }
        }
        ReleaseSRWLockShared(&c->lock);
    }
    VkImageFormatProperties props = {};
    VkResult r = mvk_raw_vkGetPhysicalDeviceImageFormatProperties(physical, format, type, tiling, usage, flags, &props);
    if (out && r == VK_SUCCESS)
        *out = props;
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        if (!c->img_fmt)
            c->img_fmt = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, IMG_FMT_SLOTS * sizeof(*c->img_fmt));
        if (c->img_fmt) {
            if (c->img_fmt_used >= IMG_FMT_SLOTS / 2) {
                memset(c->img_fmt, 0, IMG_FMT_SLOTS * sizeof(*c->img_fmt));
                c->img_fmt_used = 0;
            }
            for (uint32_t step = 0; step < 32; step++) {
                ImgFmtEntry *e = &c->img_fmt[(h + step) & (IMG_FMT_SLOTS - 1)];
                if (!e->used || memcmp(&e->key, &key, sizeof(key)) == 0) {
                    if (!e->used)
                        c->img_fmt_used++;
                    e->used = 1;
                    e->key = key;
                    e->result = r;
                    e->props = props;
                    break;
                }
            }
        }
        ReleaseSRWLockExclusive(&c->lock);
    }
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties2(
    VkPhysicalDevice physical, const VkPhysicalDeviceImageFormatInfo2 *info, VkImageFormatProperties2 *out)
{
    if (!info->pNext && !out->pNext)
        return vkGetPhysicalDeviceImageFormatProperties(physical, info->format, info->type, info->tiling, info->usage,
                                                        info->flags, &out->imageFormatProperties);
    return mvk_raw_vkGetPhysicalDeviceImageFormatProperties2(physical, info, out);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceSparseImageFormatProperties(
    VkPhysicalDevice physical, VkFormat format, VkImageType type, VkSampleCountFlagBits samples,
    VkImageUsageFlags usage, VkImageTiling tiling, uint32_t *count, VkSparseImageFormatProperties *out)
{
    MvkPhysicalCache *c = physical_cache(physical);
    if (c) {
        AcquireSRWLockShared(&c->lock);
        for (uint32_t i = 0; i < c->sparse_fmt_count; i++) {
            const SparseFmtEntry *e = &c->sparse_fmt[i];
            if (e->format == format && e->type == type && e->samples == samples && e->usage == usage &&
                e->tiling == tiling) {
                if (!out) {
                    *count = e->count;
                } else {
                    uint32_t n = *count < e->count ? *count : e->count;
                    if (n)
                        memcpy(out, e->items, n * sizeof(*out));
                    *count = n;
                }
                ReleaseSRWLockShared(&c->lock);
                return;
            }
        }
        ReleaseSRWLockShared(&c->lock);
    }
    uint32_t total = 0;
    mvk_raw_vkGetPhysicalDeviceSparseImageFormatProperties(physical, format, type, samples, usage, tiling, &total,
                                                           nullptr);
    VkSparseImageFormatProperties *items = total ? HeapAlloc(GetProcessHeap(), 0, total * sizeof(*items)) : nullptr;
    if (total && items)
        mvk_raw_vkGetPhysicalDeviceSparseImageFormatProperties(physical, format, type, samples, usage, tiling, &total,
                                                               items);
    if (!out) {
        *count = total;
    } else if (items || !total) {
        uint32_t n = *count < total ? *count : total;
        if (n)
            memcpy(out, items, n * sizeof(*out));
        *count = n;
    } else {
        mvk_raw_vkGetPhysicalDeviceSparseImageFormatProperties(physical, format, type, samples, usage, tiling, count,
                                                               out);
    }
    if (c && (items || !total)) {
        AcquireSRWLockExclusive(&c->lock);
        BOOL dup = FALSE;
        for (uint32_t i = 0; i < c->sparse_fmt_count; i++) {
            const SparseFmtEntry *e = &c->sparse_fmt[i];
            if (e->format == format && e->type == type && e->samples == samples && e->usage == usage &&
                e->tiling == tiling) {
                dup = TRUE;
                break;
            }
        }
        if (!dup && c->sparse_fmt_count < 256) {
            if (c->sparse_fmt_count == c->sparse_fmt_cap) {
                uint32_t cap = c->sparse_fmt_cap ? c->sparse_fmt_cap * 2 : 16;
                SparseFmtEntry *list = HeapAlloc(GetProcessHeap(), 0, cap * sizeof(*list));
                if (list) {
                    if (c->sparse_fmt) {
                        memcpy(list, c->sparse_fmt, c->sparse_fmt_count * sizeof(*list));
                        HeapFree(GetProcessHeap(), 0, c->sparse_fmt);
                    }
                    c->sparse_fmt = list;
                    c->sparse_fmt_cap = cap;
                }
            }
            if (c->sparse_fmt_count < c->sparse_fmt_cap) {
                c->sparse_fmt[c->sparse_fmt_count++] = (SparseFmtEntry){format, type, samples, usage, tiling, total, items};
                items = nullptr;
            }
        }
        ReleaseSRWLockExclusive(&c->lock);
    }
    if (items)
        HeapFree(GetProcessHeap(), 0, items);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceSparseImageFormatProperties2(
    VkPhysicalDevice physical, const VkPhysicalDeviceSparseImageFormatInfo2 *info, uint32_t *count,
    VkSparseImageFormatProperties2 *out)
{
    if (info->pNext) {
        mvk_raw_vkGetPhysicalDeviceSparseImageFormatProperties2(physical, info, count, out);
        return;
    }
    if (out) {
        for (uint32_t i = 0; i < *count; i++)
            if (out[i].pNext) {
                mvk_raw_vkGetPhysicalDeviceSparseImageFormatProperties2(physical, info, count, out);
                return;
            }
    }
    if (!out) {
        vkGetPhysicalDeviceSparseImageFormatProperties(physical, info->format, info->type, info->samples, info->usage,
                                                       info->tiling, count, nullptr);
        return;
    }
    uint32_t cap = *count;
    VkSparseImageFormatProperties stack[16];
    VkSparseImageFormatProperties *tmp = cap <= 16 ? stack : HeapAlloc(GetProcessHeap(), 0, cap * sizeof(*tmp));
    if (!tmp) {
        mvk_raw_vkGetPhysicalDeviceSparseImageFormatProperties2(physical, info, count, out);
        return;
    }
    vkGetPhysicalDeviceSparseImageFormatProperties(physical, info->format, info->type, info->samples, info->usage,
                                                   info->tiling, count, tmp);
    for (uint32_t i = 0; i < *count; i++)
        out[i].properties = tmp[i];
    if (tmp != stack)
        HeapFree(GetProcessHeap(), 0, tmp);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceExternalBufferProperties(
    VkPhysicalDevice physical, const VkPhysicalDeviceExternalBufferInfo *info, VkExternalBufferProperties *out)
{
    if (info->pNext || out->pNext) {
        mvk_raw_vkGetPhysicalDeviceExternalBufferProperties(physical, info, out);
        return;
    }
    MvkPhysicalCache *c = physical_cache(physical);
    if (c) {
        AcquireSRWLockShared(&c->lock);
        for (uint32_t i = 0; i < c->ext_buf_count; i++) {
            const ExtBufEntry *e = &c->ext_buf[i];
            if (e->flags == info->flags && e->usage == info->usage && e->handle_type == info->handleType) {
                out->externalMemoryProperties = e->props;
                ReleaseSRWLockShared(&c->lock);
                return;
            }
        }
        ReleaseSRWLockShared(&c->lock);
    }
    mvk_raw_vkGetPhysicalDeviceExternalBufferProperties(physical, info, out);
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        BOOL dup = FALSE;
        for (uint32_t i = 0; i < c->ext_buf_count; i++)
            if (c->ext_buf[i].flags == info->flags && c->ext_buf[i].usage == info->usage &&
                c->ext_buf[i].handle_type == info->handleType)
                dup = TRUE;
        if (!dup && c->ext_buf_count < 256) {
            if (c->ext_buf_count == c->ext_buf_cap) {
                uint32_t cap = c->ext_buf_cap ? c->ext_buf_cap * 2 : 16;
                ExtBufEntry *list = HeapAlloc(GetProcessHeap(), 0, cap * sizeof(*list));
                if (list) {
                    if (c->ext_buf) {
                        memcpy(list, c->ext_buf, c->ext_buf_count * sizeof(*list));
                        HeapFree(GetProcessHeap(), 0, c->ext_buf);
                    }
                    c->ext_buf = list;
                    c->ext_buf_cap = cap;
                }
            }
            if (c->ext_buf_count < c->ext_buf_cap)
                c->ext_buf[c->ext_buf_count++] = (ExtBufEntry){info->flags, info->usage, info->handleType,
                                                               out->externalMemoryProperties};
        }
        ReleaseSRWLockExclusive(&c->lock);
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceExternalFenceProperties(
    VkPhysicalDevice physical, const VkPhysicalDeviceExternalFenceInfo *info, VkExternalFenceProperties *out)
{
    if (info->pNext || out->pNext) {
        mvk_raw_vkGetPhysicalDeviceExternalFenceProperties(physical, info, out);
        return;
    }
    MvkPhysicalCache *c = physical_cache(physical);
    if (c) {
        AcquireSRWLockShared(&c->lock);
        for (uint32_t i = 0; i < c->ext_fence_count; i++) {
            if (c->ext_fence[i].handle_type == (uint32_t)info->handleType) {
                out->exportFromImportedHandleTypes = c->ext_fence[i].fence.exportFromImportedHandleTypes;
                out->compatibleHandleTypes = c->ext_fence[i].fence.compatibleHandleTypes;
                out->externalFenceFeatures = c->ext_fence[i].fence.externalFenceFeatures;
                ReleaseSRWLockShared(&c->lock);
                return;
            }
        }
        ReleaseSRWLockShared(&c->lock);
    }
    mvk_raw_vkGetPhysicalDeviceExternalFenceProperties(physical, info, out);
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        BOOL dup = FALSE;
        for (uint32_t i = 0; i < c->ext_fence_count; i++)
            if (c->ext_fence[i].handle_type == (uint32_t)info->handleType)
                dup = TRUE;
        if (!dup && c->ext_fence_count < 32) {
            if (c->ext_fence_count == c->ext_fence_cap) {
                uint32_t cap = c->ext_fence_cap ? c->ext_fence_cap * 2 : 8;
                ExtSyncEntry *list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cap * sizeof(*list));
                if (list) {
                    if (c->ext_fence) {
                        memcpy(list, c->ext_fence, c->ext_fence_count * sizeof(*list));
                        HeapFree(GetProcessHeap(), 0, c->ext_fence);
                    }
                    c->ext_fence = list;
                    c->ext_fence_cap = cap;
                }
            }
            if (c->ext_fence_count < c->ext_fence_cap) {
                ExtSyncEntry *e = &c->ext_fence[c->ext_fence_count++];
                e->handle_type = (uint32_t)info->handleType;
                e->fence = *out;
            }
        }
        ReleaseSRWLockExclusive(&c->lock);
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceExternalSemaphoreProperties(
    VkPhysicalDevice physical, const VkPhysicalDeviceExternalSemaphoreInfo *info, VkExternalSemaphoreProperties *out)
{
    if (info->pNext || out->pNext) {
        mvk_raw_vkGetPhysicalDeviceExternalSemaphoreProperties(physical, info, out);
        return;
    }
    MvkPhysicalCache *c = physical_cache(physical);
    if (c) {
        AcquireSRWLockShared(&c->lock);
        for (uint32_t i = 0; i < c->ext_sem_count; i++) {
            if (c->ext_sem[i].handle_type == (uint32_t)info->handleType) {
                out->exportFromImportedHandleTypes = c->ext_sem[i].sem.exportFromImportedHandleTypes;
                out->compatibleHandleTypes = c->ext_sem[i].sem.compatibleHandleTypes;
                out->externalSemaphoreFeatures = c->ext_sem[i].sem.externalSemaphoreFeatures;
                ReleaseSRWLockShared(&c->lock);
                return;
            }
        }
        ReleaseSRWLockShared(&c->lock);
    }
    mvk_raw_vkGetPhysicalDeviceExternalSemaphoreProperties(physical, info, out);
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        BOOL dup = FALSE;
        for (uint32_t i = 0; i < c->ext_sem_count; i++)
            if (c->ext_sem[i].handle_type == (uint32_t)info->handleType)
                dup = TRUE;
        if (!dup && c->ext_sem_count < 32) {
            if (c->ext_sem_count == c->ext_sem_cap) {
                uint32_t cap = c->ext_sem_cap ? c->ext_sem_cap * 2 : 8;
                ExtSyncEntry *list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cap * sizeof(*list));
                if (list) {
                    if (c->ext_sem) {
                        memcpy(list, c->ext_sem, c->ext_sem_count * sizeof(*list));
                        HeapFree(GetProcessHeap(), 0, c->ext_sem);
                    }
                    c->ext_sem = list;
                    c->ext_sem_cap = cap;
                }
            }
            if (c->ext_sem_count < c->ext_sem_cap) {
                ExtSyncEntry *e = &c->ext_sem[c->ext_sem_count++];
                e->handle_type = (uint32_t)info->handleType;
                e->sem = *out;
            }
        }
        ReleaseSRWLockExclusive(&c->lock);
    }
}

VKAPI_ATTR VkDeviceSize VKAPI_CALL vkGetPhysicalDeviceDescriptorSizeEXT(VkPhysicalDevice physical,
                                                                        VkDescriptorType type)
{
    MvkPhysicalCache *c = physical_cache(physical);
    uint32_t t = (uint32_t)type;
    if (c) {
        AcquireSRWLockShared(&c->lock);
        if (t < CORE_DESC_TYPES && c->desc_size_known[t]) {
            VkDeviceSize sz = c->desc_size[t];
            ReleaseSRWLockShared(&c->lock);
            return sz;
        }
        if (t >= CORE_DESC_TYPES) {
            for (uint32_t i = 0; i < c->desc_size_ext_count; i++) {
                if (c->desc_size_ext[i].type == type) {
                    VkDeviceSize sz = c->desc_size_ext[i].size;
                    ReleaseSRWLockShared(&c->lock);
                    return sz;
                }
            }
        }
        ReleaseSRWLockShared(&c->lock);
    }
    VkDeviceSize sz = mvk_raw_vkGetPhysicalDeviceDescriptorSizeEXT(physical, type);
    if (c) {
        AcquireSRWLockExclusive(&c->lock);
        if (t < CORE_DESC_TYPES) {
            c->desc_size[t] = sz;
            c->desc_size_known[t] = 1;
        } else {
            BOOL dup = FALSE;
            for (uint32_t i = 0; i < c->desc_size_ext_count; i++)
                if (c->desc_size_ext[i].type == type)
                    dup = TRUE;
            if (!dup && c->desc_size_ext_count < 32) {
                if (c->desc_size_ext_count == c->desc_size_ext_cap) {
                    uint32_t cap = c->desc_size_ext_cap ? c->desc_size_ext_cap * 2 : 8;
                    DescSizeExtEntry *list = HeapAlloc(GetProcessHeap(), 0, cap * sizeof(*list));
                    if (list) {
                        if (c->desc_size_ext) {
                            memcpy(list, c->desc_size_ext, c->desc_size_ext_count * sizeof(*list));
                            HeapFree(GetProcessHeap(), 0, c->desc_size_ext);
                        }
                        c->desc_size_ext = list;
                        c->desc_size_ext_cap = cap;
                    }
                }
                if (c->desc_size_ext_count < c->desc_size_ext_cap)
                    c->desc_size_ext[c->desc_size_ext_count++] = (DescSizeExtEntry){type, sz};
            }
        }
        ReleaseSRWLockExclusive(&c->lock);
    }
    return sz;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physical,
                                                               VkPhysicalDeviceMemoryProperties *out)
{
    *out = physical->memory;
}

/*
 * programs ask for the memory budget every frame, and a reply waits behind everything the ring holds. so the last
 * one stands for a moment, unless the process allocated or freed memory since.
 */
#define BUDGET_AGE_MS 100
#define BUDGET_MIN_AGE_MS 16

static SRWLOCK g_budget_lock = SRWLOCK_INIT;
static LONG g_memory_generation;
static struct {
    VkPhysicalDevice physical;
    ULONGLONG tick;
    LONG generation;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget;
} g_budget;

void mvk_memory_changed(void)
{
    InterlockedIncrement(&g_memory_generation);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physical,
                                                                VkPhysicalDeviceMemoryProperties2 *out)
{
    VkPhysicalDeviceMemoryBudgetPropertiesEXT *budget = out->pNext;
    if (budget && (budget->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT || budget->pNext))
        budget = nullptr;
    ULONGLONG now = GetTickCount64();
    LONG generation = InterlockedCompareExchange(&g_memory_generation, 0, 0);
    if (budget) {
        AcquireSRWLockShared(&g_budget_lock);
        ULONGLONG age = now - g_budget.tick;
        BOOL fresh = g_budget.physical == physical &&
                     (age < BUDGET_MIN_AGE_MS || (g_budget.generation == generation && age < BUDGET_AGE_MS));
        if (fresh) {
            memcpy(budget->heapBudget, g_budget.budget.heapBudget, sizeof(budget->heapBudget));
            memcpy(budget->heapUsage, g_budget.budget.heapUsage, sizeof(budget->heapUsage));
        }
        ReleaseSRWLockShared(&g_budget_lock);
        if (fresh) {
            out->memoryProperties = physical->memory;
            return;
        }
    }
    /* the chain, such as the memory budget, comes from the host; the types are the guest's view. */
    mvk_raw_vkGetPhysicalDeviceMemoryProperties2(physical, out);
    out->memoryProperties = physical->memory;
    if (budget) {
        AcquireSRWLockExclusive(&g_budget_lock);
        g_budget.physical = physical;
        g_budget.tick = now;
        g_budget.generation = generation;
        g_budget.budget = *budget;
        ReleaseSRWLockExclusive(&g_budget_lock);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceLayerProperties(VkPhysicalDevice physical, uint32_t *count,
                                                                VkLayerProperties *properties)
{
    *count = 0;
    return VK_SUCCESS;
}

VkResult mvk_device_extensions(VkPhysicalDevice physical, VkExtensionProperties **list, uint32_t *count);

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice physical, const char *layer,
                                                                    uint32_t *count, VkExtensionProperties *out)
{
    if (layer)
        return VK_ERROR_LAYER_NOT_PRESENT;
    VkExtensionProperties *list;
    uint32_t n;
    VkResult r = mvk_device_extensions(physical, &list, &n);
    if (r != VK_SUCCESS)
        return r;
    return copy_properties(list, n, count, out);
}

/* host device extensions the protocol carries, queried once per physical device. */
VkResult mvk_device_extensions(VkPhysicalDevice physical, VkExtensionProperties **out, uint32_t *count)
{
    static struct {
        VkPhysicalDevice physical;
        VkExtensionProperties *list;
        uint32_t count;
    } cache[16];
    AcquireSRWLockExclusive(&g_lock);
    for (int i = 0; i < 16; i++) {
        if (cache[i].physical == physical) {
            *out = cache[i].list;
            *count = cache[i].count;
            ReleaseSRWLockExclusive(&g_lock);
            return VK_SUCCESS;
        }
    }
    MvkEncoder *e = mvk_call_begin(MVK_OP_DEVICE_EXTENSIONS);
    mvk_put_u64(e, physical->obj.id);
    MvkDecoder *d = mvk_call_wait(e);
    VkResult r = d ? (VkResult)mvk_get_u32(d) : VK_ERROR_INITIALIZATION_FAILED;
    VkExtensionProperties *list = nullptr;
    uint32_t n = 0;
    if (r == VK_SUCCESS) {
        n = mvk_get_u32(d);
        list = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(*list));
        uint32_t kept = 0;
        for (uint32_t i = 0; list && i < n; i++) {
            VkExtensionProperties ext;
            mvk_get_bytes(d, &ext, sizeof(ext));
            if (!is_disallowed_vk_extension(ext.extensionName))
                list[kept++] = ext;
        }
        n = kept;
    }
    mvk_call_done(d);
    if (r == VK_SUCCESS && list) {
        for (int i = 0; i < 16; i++) {
            if (!cache[i].physical) {
                cache[i].physical = physical;
                cache[i].list = list;
                cache[i].count = n;
                break;
            }
        }
        *out = list;
        *count = n;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return r == VK_SUCCESS && !list ? VK_ERROR_OUT_OF_HOST_MEMORY : r;
}

/* ------------------------------------------------------------------ entry points */

static const MvkProc *bsearch_proc(const char *name)
{
    size_t lo = 0, hi = mvk_proc_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int cmp = strcmp(mvk_procs[mid].name, name);
        if (cmp == 0)
            return &mvk_procs[mid];
        if (cmp < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return nullptr;
}

static PFN_vkVoidFunction find_proc(const char *name)
{
    if (!name)
        return nullptr;
    const MvkProc *hit = bsearch_proc(name);
    if (hit)
        return hit->fn;
    for (const MvkProc *p = mvk_video_procs; p->name; p++)
        if (!strcmp(p->name, name))
            return p->fn;
    for (const MvkProc *p = mvk_share_procs; p->name; p++)
        if (!strcmp(p->name, name))
            return p->fn;
    for (const MvkProc *p = mvk_wsi_procs; p->name; p++)
        if (!strcmp(p->name, name))
            return p->fn;
    return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name)
{
    if (!name)
        return nullptr;
    if (!strcmp(name, "vkGetInstanceProcAddr"))
        return (PFN_vkVoidFunction)vkGetInstanceProcAddr;
    /* without an instance, only the global commands resolve. */
    if (!instance && strcmp(name, "vkCreateInstance") && strcmp(name, "vkEnumerateInstanceVersion") &&
        strcmp(name, "vkEnumerateInstanceExtensionProperties") && strcmp(name, "vkEnumerateInstanceLayerProperties"))
        return nullptr;
    return find_proc(name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *name)
{
    return find_proc(name);
}

/*
 * the driver interface of the khronos loader. a program that ships its own vulkan-1.dll finds this one through the
 * VulkanDriverName of the adapter, see data/vulkan/vulkan-icd.json, and loads it as its driver. version 5 is the
 * last one that asks for nothing more than these: surfaces and vulkan 1.1 and later are the driver's. below version
 * 3 the loader makes the surfaces itself, which this driver cannot take.
 */
VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t *version)
{
    if (*version < 3)
        return VK_ERROR_INCOMPATIBLE_DRIVER;
    if (*version > 5)
        *version = 5;
    return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name)
{
    return vkGetInstanceProcAddr(instance, name);
}

/* tells the loader which commands it does not know take a physical device, the others it sends to a device. */
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetPhysicalDeviceProcAddr(VkInstance instance, const char *name)
{
    if (!name)
        return nullptr;
    const MvkProc *hit = bsearch_proc(name);
    return hit && hit->physical ? hit->fn : nullptr;
}
