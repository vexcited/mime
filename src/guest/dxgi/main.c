/*
 * dxgi.dll exports and the gpus behind its adapters. the vulkan instance is
 * made with the first factory and lives as long as the process.
 */
#include "dxgi_private.h"
#include <mime/gpu_identity.h>

int _fltused = 0x9875;

static DxgiVulkan g_vulkan;
static INIT_ONCE g_vulkan_once = INIT_ONCE_STATIC_INIT;

void mvk_process_detach(void);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name);

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
    if (reason == DLL_PROCESS_DETACH)
        mvk_process_detach();
    return TRUE;
}

/*
 * the user mode driver version as windows numbers it, read by programs through CheckInterfaceSupport. on x64 the
 * host gpu's package is told as windows tells one, the same number as the display key's DriverVersion. the arm64
 * machine's adreno package is 31.0.63.7, which its translated programs see too.
 */
static LARGE_INTEGER umd_version(const VkPhysicalDeviceProperties *p)
{
    LARGE_INTEGER v;
    v.HighPart = (31 << 16);
    v.LowPart = (63 << 16) | 7;
    if (MimeArm64Machine())
        return v;
#if !defined(__aarch64__)
    USHORT parts[4];
    MimeGpuDriverVersion(p->vendorID, p->driverVersion, parts);
    v.HighPart = (parts[0] << 16) | parts[1];
    v.LowPart = (parts[2] << 16) | parts[3];
#endif
    return v;
}

/*
 * an arm64 machine presents the reference machine, a qualcomm adreno x1-85, whatever the host gpu is, to its x64 and
 * x86 programs as well. the adreno is an acpi device, whose vendor and device windows give as the four characters of
 * VEN_QCOM and DEV_0C36. on x64 the host gpu is real hardware the guest runs, so it is described as itself.
 */
static void identify(const VkPhysicalDeviceProperties *p, DXGI_ADAPTER_DESC3 *desc)
{
    if (MimeArm64Machine()) {
        static const WCHAR name[] = L"Qualcomm(R) Adreno(TM) X1-85 GPU";
        memcpy(desc->Description, name, sizeof(name));
        desc->VendorId = DXGI_VENDOR_QUALCOMM;
        desc->DeviceId = 0x36334330; /* "0C36" */
        desc->SubSysId = 0x10280C69;
        desc->Revision = 0x0086;
        return;
    }
    MimeGpuName(p->deviceName, desc->Description, RTL_NUMBER_OF(desc->Description));
    desc->VendorId = p->vendorID;
    desc->DeviceId = p->deviceID;
    desc->Revision = 0;
    desc->SubSysId = 0;
}

typedef struct KmtAdapterSlot {
  LUID luid;
  UINT type;
  UINT vendor;
  UINT device;
  UINT subsys;
  UINT rev;
  LARGE_INTEGER umd_version;
  ULONG64 dedicated;
  ULONG64 shared;
  UINT order;
  BOOL queried;
  BOOL used;
} KmtAdapterSlot;

static UINT kmt_load_adapters(KmtAdapterSlot *out, UINT cap,
                              LARGE_INTEGER *warp_version)
{
  typedef LONG(WINAPI *ENUM_FN)(void *);
  typedef LONG(WINAPI *QUERY_INFO_FN)(void *);
  typedef LONG(WINAPI *CLOSE_FN)(void *);
  HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
  if (!gdi)
    gdi = LoadLibraryW(L"gdi32.dll");
  if (!gdi)
    return 0;
  ENUM_FN enum_fn = (ENUM_FN)GetProcAddress(gdi, "D3DKMTEnumAdapters");
  QUERY_INFO_FN query_fn =
    (QUERY_INFO_FN)GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
  CLOSE_FN close_fn = (CLOSE_FN)GetProcAddress(gdi, "D3DKMTCloseAdapter");
  if (!enum_fn)
    return 0;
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
    return 0;
  UINT count = e.NumAdapters;
  if (count > RTL_NUMBER_OF(e.Adapters))
    count = RTL_NUMBER_OF(e.Adapters);
  if (count > cap)
    count = cap;
  for (UINT i = 0; i < count; i++) {
    memset(&out[i], 0, sizeof(out[i]));
    out[i].luid = e.Adapters[i].AdapterLuid;
    out[i].order = i;
    UINT h = e.Adapters[i].Handle;
    if (query_fn && h) {
      enum {
        SEG_SIZE = 3,
        ADAPTER_TYPE = 15,
        UMD_VERSION = 18,
        PHYSICAL_IDS = 31
      };
      UINT type = 0;
      struct {
        UINT hAdapter;
        UINT Type;
        void *PrivateDriverData;
        UINT PrivateDriverDataSize;
      } qt = {h, ADAPTER_TYPE, &type, sizeof(type)};
      if (query_fn(&qt) == 0) {
        out[i].type = type;
        out[i].queried = TRUE;
      }
      LARGE_INTEGER umd = {};
      qt.Type = UMD_VERSION;
      qt.PrivateDriverData = &umd;
      qt.PrivateDriverDataSize = sizeof(umd);
      if (query_fn(&qt) == 0) {
        out[i].umd_version = umd;
        if (out[i].queried && (out[i].type & 0x4u))
          *warp_version = umd;
      }
      ULONG64 segs[3] = {};
      qt.Type = SEG_SIZE;
      qt.PrivateDriverData = segs;
      qt.PrivateDriverDataSize = sizeof(segs);
      if (query_fn(&qt) == 0) {
        out[i].dedicated = segs[0];
        out[i].shared = segs[2];
      }
      UINT ids[7] = {};
      qt.Type = PHYSICAL_IDS;
      qt.PrivateDriverData = ids;
      qt.PrivateDriverDataSize = sizeof(ids);
      if (query_fn(&qt) == 0) {
        out[i].vendor = ids[1];
        out[i].device = ids[2];
        out[i].subsys = (ids[4] << 16) | (ids[3] & 0xFFFFu);
        out[i].rev = ids[5];
      }
    }
    if (close_fn && h) {
      struct {
        UINT hAdapter;
      } close_arg = {h};
      close_fn(&close_arg);
    }
  }
  return count;
}

static UINT fallback_luid_base(void)
{
  return 0x00010000u;
}

#define DISPLAY_CLASS_KEY \
  L"SYSTEM\\CurrentControlSet\\Control\\Class\\" \
  L"{4d36e968-e325-11ce-bfc1-08002be10318}"

static BOOL starts_with_ci(const WCHAR *s, const WCHAR *prefix, UINT *len_out)
{
  UINT i = 0;
  while (prefix[i]) {
    WCHAR a = s[i];
    WCHAR b = prefix[i];
    if (a >= L'A' && a <= L'Z')
      a += L'a' - L'A';
    if (b >= L'A' && b <= L'Z')
      b += L'a' - L'A';
    if (a != b)
      return FALSE;
    i++;
  }
  if (len_out)
    *len_out = i;
  return TRUE;
}

static BOOL hex_after_ci(const WCHAR **text, const WCHAR *tag, UINT *value)
{
  UINT skip;
  if (!starts_with_ci(*text, tag, &skip))
    return FALSE;
  const WCHAR *s = *text + skip;
  UINT v = 0;
  for (;; s++) {
    if (*s >= L'0' && *s <= L'9')
      v = v << 4 | (UINT)(*s - L'0');
    else if (*s >= L'A' && *s <= L'F')
      v = v << 4 | (UINT)(*s - L'A' + 10);
    else if (*s >= L'a' && *s <= L'f')
      v = v << 4 | (UINT)(*s - L'a' + 10);
    else
      break;
  }
  if (s == *text + skip)
    return FALSE;
  *text = s;
  *value = v;
  return TRUE;
}

/* the display class keeps what the card's pci config space told at boot. */
static void subsystem_from_class(DXGI_ADAPTER_DESC3 *desc)
{
  HKEY drivers;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, DISPLAY_CLASS_KEY, 0, KEY_READ,
                    &drivers))
    return;
  for (DWORD i = 0; ; i++) {
    WCHAR name[256];
    WCHAR id[96];
    DWORD len = RTL_NUMBER_OF(name);
    if (RegEnumKeyExW(drivers, i, name, &len, nullptr, nullptr, nullptr,
                      nullptr))
      break;
    DWORD size = sizeof(id);
    if (RegGetValueW(drivers, name, L"MatchingDeviceId", RRF_RT_REG_SZ,
                     nullptr, id, &size))
      continue;
    const WCHAR *s = id;
    UINT vendor, device, subsys, rev;
    if (hex_after_ci(&s, L"PCI\\VEN_", &vendor) &&
        hex_after_ci(&s, L"&DEV_", &device) && vendor == desc->VendorId &&
        device == desc->DeviceId && hex_after_ci(&s, L"&SUBSYS_", &subsys) &&
        hex_after_ci(&s, L"&REV_", &rev)) {
      desc->SubSysId = subsys;
      desc->Revision = rev;
      break;
    }
  }
  RegCloseKey(drivers);
}

static KmtAdapterSlot *pick_gpu_slot(KmtAdapterSlot *kmt, UINT kmt_count,
                                     UINT vendor, UINT device)
{
  for (UINT i = 0; i < kmt_count; i++) {
    if (kmt[i].used)
      continue;
    if (kmt[i].queried && ((kmt[i].type & 0x4u) || kmt[i].vendor == 0x1414u))
      continue;
    if (kmt[i].vendor == vendor && kmt[i].device == device) {
      kmt[i].used = TRUE;
      return &kmt[i];
    }
  }
  for (UINT i = 0; i < kmt_count; i++) {
    if (kmt[i].used)
      continue;
    if (kmt[i].queried && ((kmt[i].type & 0x4u) || kmt[i].vendor == 0x1414u))
      continue;
    if (!kmt[i].queried && kmt_count > 1 && i + 1 == kmt_count)
      continue;
    kmt[i].used = TRUE;
    return &kmt[i];
  }
  return nullptr;
}

static SIZE_T clamp_vram_size(ULONG64 bytes)
{
  if (sizeof(SIZE_T) == 4 && bytes >= 0x100000000ULL)
    return (SIZE_T)0xFFF00000u;
  return (SIZE_T)bytes;
}

static UINT describe(DxgiGpu *gpu, UINT index, KmtAdapterSlot *kmt,
                     UINT kmt_count, UINT fallback_base)
{
  DXGI_ADAPTER_DESC3 *desc = &gpu->desc;
  memset(desc, 0, sizeof(*desc));
  identify(&gpu->properties, desc);
  ULONG64 dedicated = 0;
  ULONG64 shared = 0;
  for (UINT i = 0; i < gpu->memory.memoryHeapCount; i++) {
    const VkMemoryHeap *heap = &gpu->memory.memoryHeaps[i];
    if (heap->flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
      if (gpu->properties.vendorID == 0x10DEu) {
        if (heap->size > dedicated) {
          dedicated = heap->size;
        }
      }
      else {
        dedicated += heap->size;
      }
    }
    else {
      shared += heap->size;
    }
  }
  KmtAdapterSlot *slot =
    pick_gpu_slot(kmt, kmt_count, desc->VendorId, desc->DeviceId);
  if (slot && slot->dedicated) {
    dedicated = slot->dedicated;
  }
  else if (gpu->properties.deviceType ==
           VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
    dedicated = 128ULL << 20;
  }
  if (slot && slot->shared) {
    shared = slot->shared;
  }
  else {
    MEMORYSTATUSEX status = {sizeof(status)};
    if (GlobalMemoryStatusEx(&status))
      shared = status.ullTotalPhys / 2;
  }
  desc->DedicatedVideoMemory = clamp_vram_size(dedicated);
  desc->SharedSystemMemory = clamp_vram_size(shared);
  UINT order = 0x1000u + index;
  if (slot) {
    desc->AdapterLuid = slot->luid;
    order = slot->order;
  }
  else {
    desc->AdapterLuid.LowPart = fallback_base + index;
    desc->AdapterLuid.HighPart = 0;
  }
  if (!MimeArm64Machine()) {
    if (slot && slot->vendor == desc->VendorId &&
        slot->device == desc->DeviceId) {
      desc->SubSysId = slot->subsys;
      desc->Revision = slot->rev;
    }
    else {
      subsystem_from_class(desc);
    }
  }
  desc->Flags = DXGI_ADAPTER_FLAG3_SUPPORT_MONITORED_FENCES |
    DXGI_ADAPTER_FLAG3_SUPPORT_NON_MONITORED_FENCES |
    DXGI_ADAPTER_FLAG3_KEYED_MUTEX_CONFORMANCE;
  desc->GraphicsPreemptionGranularity =
    DXGI_GRAPHICS_PREEMPTION_PIXEL_BOUNDARY;
  desc->ComputePreemptionGranularity =
    DXGI_COMPUTE_PREEMPTION_DISPATCH_BOUNDARY;
  if (slot && slot->umd_version.QuadPart && !MimeArm64Machine())
    gpu->umd_version = slot->umd_version;
  else
    gpu->umd_version = umd_version(&gpu->properties);
  return order;
}

static int fallback_rank(const DxgiGpu *gpu)
{
  switch (gpu->properties.deviceType) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
      return 0;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
      return 1;
    default:
      return 2;
  }
}

static void find_gpus(DxgiVulkan *vk, KmtAdapterSlot *kmt, UINT kmt_count,
                      UINT fallback_base)
{
    vk->get_instance_proc = vkGetInstanceProcAddr;
    if (!vk->get_instance_proc)
        return;
    PFN_vkEnumerateInstanceVersion enumerate_version =
        (PFN_vkEnumerateInstanceVersion)vk->get_instance_proc(nullptr, "vkEnumerateInstanceVersion");
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)vk->get_instance_proc(nullptr, "vkCreateInstance");
    uint32_t version = VK_API_VERSION_1_0;
    if (!enumerate_version || !create || enumerate_version(&version) != VK_SUCCESS ||
        version < VK_API_VERSION_1_3)
        return;
    vk->api_version = version;
    static const char *const extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "dxgi";
    app.pEngineName = "DirectX";
    app.apiVersion = version;
    VkInstanceCreateInfo info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = RTL_NUMBER_OF(extensions);
    info.ppEnabledExtensionNames = extensions;
    if (create(&info, nullptr, &vk->instance) != VK_SUCCESS)
        return;

#define PROC(name) ((PFN_##name)vk->get_instance_proc(vk->instance, #name))
    PFN_vkEnumeratePhysicalDevices enumerate = PROC(vkEnumeratePhysicalDevices);
    PFN_vkGetPhysicalDeviceProperties properties = PROC(vkGetPhysicalDeviceProperties);
    PFN_vkGetPhysicalDeviceMemoryProperties memory = PROC(vkGetPhysicalDeviceMemoryProperties);
    vk->get_memory2 = PROC(vkGetPhysicalDeviceMemoryProperties2);
#undef PROC
    VkPhysicalDevice physical[RTL_NUMBER_OF(vk->gpus)];
    uint32_t count = RTL_NUMBER_OF(physical);
    VkResult r = enumerate(vk->instance, &count, physical);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE)
        count = 0;
    UINT orders[MIME_DXGI_MAX_GPUS] = {};
    for (uint32_t i = 0; i < count; i++) {
        DxgiGpu gpu = {physical[i]};
        properties(gpu.physical, &gpu.properties);
        if (gpu.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ||
            gpu.properties.apiVersion < VK_API_VERSION_1_3)
            continue;
        memory(gpu.physical, &gpu.memory);
        UINT order = describe(&gpu, vk->count, kmt, kmt_count, fallback_base);
        UINT at = vk->count;
        while (at) {
            BOOL swap = FALSE;
            if (orders[at - 1] != order)
                swap = orders[at - 1] > order;
            else
                swap = fallback_rank(&vk->gpus[at - 1]) > fallback_rank(&gpu);
            if (!swap)
                break;
            vk->gpus[at] = vk->gpus[at - 1];
            orders[at] = orders[at - 1];
            at--;
        }
        vk->gpus[at] = gpu;
        orders[at] = order;
        vk->count++;
    }
}

static void query_warp_version(LARGE_INTEGER *out)
{
  out->QuadPart = MimeDefaultWarpVersion();
  HMODULE mod = LoadLibraryExW(L"d3d10warp.dll", nullptr,
                               LOAD_LIBRARY_AS_DATAFILE);
  if (!mod)
    return;
  HRSRC res = FindResourceW(mod, (LPCWSTR)(ULONG_PTR)1,
                            (LPCWSTR)(ULONG_PTR)16);
  if (res) {
    DWORD size = SizeofResource(mod, res);
    HGLOBAL loaded = LoadResource(mod, res);
    const BYTE *raw = loaded ? (const BYTE *)LockResource(loaded) : nullptr;
    if (raw && size >= 52) {
      for (DWORD off = 0; off + 16 <= size; off += 4) {
        DWORD sig;
        memcpy(&sig, raw + off, sizeof(sig));
        if (sig == 0xFEEF04BDu) {
          DWORD ms, ls;
          memcpy(&ms, raw + off + 8, sizeof(ms));
          memcpy(&ls, raw + off + 12, sizeof(ls));
          if (ms || ls) {
            out->HighPart = (LONG)ms;
            out->LowPart = ls;
          }
          break;
        }
      }
    }
  }
  FreeLibrary(mod);
}

static void describe_warp(DxgiVulkan *vk, DxgiGpu *gpu, LUID luid, UINT flags,
                          LARGE_INTEGER version)
{
  DXGI_ADAPTER_DESC3 *desc = &gpu->desc;
  if (vk->count) {
    gpu->physical = vk->gpus[0].physical;
    gpu->properties = vk->gpus[0].properties;
    gpu->memory = vk->gpus[0].memory;
  }
  static const WCHAR name[] = L"Microsoft Basic Render Driver";
  memcpy(desc->Description, name, sizeof(name));
  desc->VendorId = 0x1414;
  desc->DeviceId = 0x8C;
  MEMORYSTATUSEX status = {sizeof(status)};
  if (GlobalMemoryStatusEx(&status))
    desc->SharedSystemMemory = clamp_vram_size(status.ullTotalPhys / 2);
  desc->AdapterLuid = luid;
  desc->Flags = flags;
  desc->GraphicsPreemptionGranularity =
    DXGI_GRAPHICS_PREEMPTION_DMA_BUFFER_BOUNDARY;
  desc->ComputePreemptionGranularity =
    DXGI_COMPUTE_PREEMPTION_DMA_BUFFER_BOUNDARY;
  gpu->umd_version = version;
}

static BOOL resolve_video_key(WCHAR out[256])
{
  WCHAR raw[256] = {};
  DWORD size = sizeof(raw);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\VIDEO",
                   L"\\Device\\Video0", RRF_RT_REG_SZ, nullptr, raw, &size))
    return FALSE;
  UINT skip = 0;
  const WCHAR *sub = raw;
  if (starts_with_ci(raw, L"\\Registry\\Machine\\", &skip))
    sub = raw + skip;
  UINT len = 0;
  LONG last_sep = -1;
  while (sub[len] && len < 248) {
    if (sub[len] == L'\\')
      last_sep = (LONG)len;
    len++;
  }
  if (last_sep <= 0 || last_sep + 7 >= 256)
    return FALSE;
  memcpy(out, sub, (SIZE_T)last_sep * sizeof(WCHAR));
  static const WCHAR suffix[] = L"\\Video";
  memcpy(out + last_sep, suffix, sizeof(suffix));
  return TRUE;
}

static BOOL basic_display(BOOL *indirect, BOOL *gpus)
{
  WCHAR video_key[256] = {};
  WCHAR text[96];
  DWORD size = sizeof(text), count = 0;
  *indirect = *gpus = FALSE;
  if (!resolve_video_key(video_key))
    return FALSE;
  if (RegGetValueW(HKEY_LOCAL_MACHINE, video_key, L"Service", RRF_RT_REG_SZ,
                   nullptr, text, &size) ||
      lstrcmpiW(text, L"BasicDisplay"))
    return FALSE;
  size = sizeof(count);
  *indirect =
    !RegGetValueW(HKEY_LOCAL_MACHINE,
                  L"SYSTEM\\CurrentControlSet\\Services\\IndirectKmd\\Enum",
                  L"Count", RRF_RT_REG_DWORD, nullptr, &count, &size) &&
    count;
  HKEY drivers;
  if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, DISPLAY_CLASS_KEY, 0, KEY_READ,
                     &drivers)) {
    for (DWORD i = 0; ; i++) {
      WCHAR name[256];
      DWORD len = RTL_NUMBER_OF(name);
      if (RegEnumKeyExW(drivers, i, name, &len, nullptr, nullptr, nullptr,
                        nullptr))
        break;
      size = sizeof(text);
      if (!RegGetValueW(drivers, name, L"MatchingDeviceId", RRF_RT_REG_SZ,
                        nullptr, text, &size) &&
          starts_with_ci(text, L"PCI\\VEN_", nullptr)) {
        *gpus = TRUE;
        break;
      }
    }
    RegCloseKey(drivers);
  }
  return TRUE;
}

static LUID pick_warp_luid(KmtAdapterSlot *kmt, UINT kmt_count,
                           UINT fallback_low)
{
  for (UINT i = 0; i < kmt_count; i++) {
    if (!kmt[i].used && kmt[i].queried && (kmt[i].type & 0x4u)) {
      kmt[i].used = TRUE;
      return kmt[i].luid;
    }
  }
  if (kmt_count && !kmt[kmt_count - 1].used && !kmt[kmt_count - 1].queried) {
    kmt[kmt_count - 1].used = TRUE;
    return kmt[kmt_count - 1].luid;
  }
  LUID luid = {fallback_low, 0};
  return luid;
}

static LUID pick_basic_luid(KmtAdapterSlot *kmt, UINT kmt_count,
                            LUID warp_luid)
{
  for (UINT i = 0; i < kmt_count; i++) {
    if (!kmt[i].used && kmt[i].queried && !(kmt[i].type & 0x4u) &&
        kmt[i].vendor == 0x1414u) {
      kmt[i].used = TRUE;
      return kmt[i].luid;
    }
  }
  LUID luid = {warp_luid.LowPart + 1, warp_luid.HighPart};
  return luid;
}

static BOOL CALLBACK init_vulkan(INIT_ONCE *once, void *param, void **context)
{
  DxgiVulkan *vk = &g_vulkan;
  KmtAdapterSlot kmt[16];
  LARGE_INTEGER version = {};
  UINT kmt_count = kmt_load_adapters(kmt, RTL_NUMBER_OF(kmt), &version);
  if (!version.QuadPart)
    query_warp_version(&version);
  UINT fallback_base = fallback_luid_base();
  find_gpus(vk, kmt, kmt_count, fallback_base);
  LUID warp_luid =
    pick_warp_luid(kmt, kmt_count, fallback_base + RTL_NUMBER_OF(vk->gpus));
  LUID basic_luid = pick_basic_luid(kmt, kmt_count, warp_luid);
  LUID indirect_luid = {basic_luid.LowPart + 1, basic_luid.HighPart};
  describe_warp(vk, &vk->warp, warp_luid, DXGI_ADAPTER_FLAG3_SOFTWARE,
                version);
  describe_warp(vk, &vk->basic, basic_luid, 0, version);
  describe_warp(vk, &vk->indirect, indirect_luid, 0, version);
  BOOL indirect, gpus;
  if (basic_display(&indirect, &gpus)) {
    vk->list[vk->listed++] = &vk->basic;
    vk->list[vk->listed++] = &vk->warp;
    if (indirect)
      vk->list[vk->listed++] = &vk->indirect;
    for (UINT i = 0; gpus && i < vk->count; i++)
      vk->list[vk->listed++] = &vk->gpus[i];
  }
  else {
    for (UINT i = 0; i < vk->count; i++)
      vk->list[vk->listed++] = &vk->gpus[i];
    vk->list[vk->listed++] = &vk->warp;
  }
  return TRUE;
}

const DxgiVulkan *DxgiGetVulkan(void)
{
    InitOnceExecuteOnce(&g_vulkan_once, init_vulkan, nullptr, nullptr);
    return &g_vulkan;
}

const DxgiGpu *DxgiGpuAt(UINT index)
{
    const DxgiVulkan *vk = DxgiGetVulkan();
    return index < vk->listed ? vk->list[index] : nullptr;
}

BOOL DxgiHostGpu(const DxgiGpu *gpu)
{
    const DxgiVulkan *vk = DxgiGetVulkan();
    return gpu >= vk->gpus && gpu < vk->gpus + vk->count;
}

DXGIAPI HRESULT WINAPI CreateDXGIFactory2(UINT flags, REFIID riid, void **factory)
{
    if (!factory)
        return E_INVALIDARG;
    *factory = nullptr;
    if (flags & ~DXGI_CREATE_FACTORY_DEBUG)
        return DXGI_ERROR_INVALID_CALL;
    return DxgiCreateFactory(flags, riid, factory);
}

DXGIAPI HRESULT WINAPI CreateDXGIFactory1(REFIID riid, void **factory)
{
    return CreateDXGIFactory2(0, riid, factory);
}

DXGIAPI HRESULT WINAPI CreateDXGIFactory(REFIID riid, void **factory)
{
    return CreateDXGIFactory2(0, riid, factory);
}

/* absent, as when the graphics tools are not installed. */
DXGIAPI HRESULT WINAPI DXGIGetDebugInterface1(UINT flags, REFIID riid, void **debug)
{
    if (debug)
        *debug = nullptr;
    return E_NOINTERFACE;
}

DXGIAPI HRESULT WINAPI DXGIDeclareAdapterRemovalSupport(void)
{
    static LONG declared;
    return InterlockedExchange(&declared, 1) ? DXGI_ERROR_INVALID_CALL : S_OK;
}

/* windows tells the kernel driver through a process wide setting, here the vblanks of an output are never virtualized. */
DXGIAPI HRESULT WINAPI DXGIDisableVBlankVirtualization(void)
{
    return S_OK;
}
