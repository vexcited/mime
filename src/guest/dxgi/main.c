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

static void query_pci_ids(LUID luid, UINT *subsys_out, UINT *rev_out)
{
    typedef LONG(WINAPI *OPEN_LUID_FN)(void *);
    typedef LONG(WINAPI *QUERY_INFO_FN)(void *);
    typedef LONG(WINAPI *CLOSE_FN)(void *);
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (!gdi)
        gdi = LoadLibraryW(L"gdi32.dll");
    if (!gdi)
        return;
    OPEN_LUID_FN open_fn = (OPEN_LUID_FN)GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid");
    QUERY_INFO_FN query_fn = (QUERY_INFO_FN)GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
    CLOSE_FN close_fn = (CLOSE_FN)GetProcAddress(gdi, "D3DKMTCloseAdapter");
    if (!open_fn || !query_fn || !close_fn)
        return;
    struct {
        LUID AdapterLuid;
        UINT hAdapter;
    } open_arg = {.AdapterLuid = luid};
    if (open_fn(&open_arg) != 0 || !open_arg.hAdapter)
        return;
    UINT ids[7] = {};
    struct {
        UINT hAdapter;
        UINT Type;
        void *PrivateDriverData;
        UINT PrivateDriverDataSize;
    } q = {open_arg.hAdapter, 31 /* KMTQAITYPE_PHYSICALADAPTERDEVICEIDS */, ids, sizeof(ids)};
    if (query_fn(&q) == 0) {
        *subsys_out = (ids[4] << 16) | (ids[3] & 0xFFFFu);
        *rev_out = ids[5];
    }
    struct {
        UINT hAdapter;
    } close_arg = {open_arg.hAdapter};
    close_fn(&close_arg);
}

static void describe(DxgiGpu *gpu, UINT index)
{
    DXGI_ADAPTER_DESC3 *desc = &gpu->desc;
    memset(desc, 0, sizeof(*desc));
    identify(&gpu->properties, desc);
    for (UINT i = 0; i < gpu->memory.memoryHeapCount; i++) {
        const VkMemoryHeap *heap = &gpu->memory.memoryHeaps[i];
        if (heap->flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
            desc->DedicatedVideoMemory += heap->size;
        else
            desc->SharedSystemMemory += heap->size;
    }
    /* like windows, an integrated gpu's memory counts as shared system memory. */
    if (gpu->properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
        desc->SharedSystemMemory += desc->DedicatedVideoMemory;
        desc->DedicatedVideoMemory = 128 << 20;
    }
    /* windows gives every adapter half of the physical memory as its shared segment, whatever the driver could map. */
    MEMORYSTATUSEX status = {sizeof(status)};
    if (GlobalMemoryStatusEx(&status))
        desc->SharedSystemMemory = (SIZE_T)(status.ullTotalPhys / 2);
    /* adapters keep their luid across processes: shared resources name them by it. */
    desc->AdapterLuid.LowPart = 0x0000D3D0 + index;
    if (!MimeArm64Machine())
        query_pci_ids(desc->AdapterLuid, &desc->SubSysId, &desc->Revision);
    desc->Flags = DXGI_ADAPTER_FLAG3_SUPPORT_MONITORED_FENCES | DXGI_ADAPTER_FLAG3_SUPPORT_NON_MONITORED_FENCES |
                  DXGI_ADAPTER_FLAG3_KEYED_MUTEX_CONFORMANCE;
    desc->GraphicsPreemptionGranularity = DXGI_GRAPHICS_PREEMPTION_PIXEL_BOUNDARY;
    desc->ComputePreemptionGranularity = DXGI_COMPUTE_PREEMPTION_DISPATCH_BOUNDARY;
    gpu->umd_version = umd_version(&gpu->properties);
}

/* discrete gpus first, like windows lists the one driving the display, since games pick the first. */
static int rank(const DxgiGpu *gpu)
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

static void find_gpus(DxgiVulkan *vk)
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
    for (uint32_t i = 0; i < count; i++) {
        DxgiGpu gpu = {physical[i]};
        properties(gpu.physical, &gpu.properties);
        if (gpu.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ||
            gpu.properties.apiVersion < VK_API_VERSION_1_3)
            continue;
        memory(gpu.physical, &gpu.memory);
        /* an insertion sort by rank, stable so vulkan's order holds within a kind. */
        UINT at = vk->count;
        while (at && rank(&vk->gpus[at - 1]) > rank(&gpu)) {
            vk->gpus[at] = vk->gpus[at - 1];
            at--;
        }
        vk->gpus[at] = gpu;
        vk->count++;
    }
    for (UINT i = 0; i < vk->count; i++)
        describe(&vk->gpus[i], i);
}

/*
 * the basic render driver, windows' warp adapter, and the adapters that render with it: the basic display adapter's,
 * which is not software by its flags, and an indirect display's. with a gpu, their devices run on the first gpu's
 * vulkan device: warp is complete there and fast, and only its identity tells it apart. a cpu vulkan driver like
 * lavapipe is never used for it, being slower than the gpu. without a gpu they have no vulkan device, and d3d11 makes
 * the software device of warp.c on them.
 */
static void describe_warp(DxgiVulkan *vk, DxgiGpu *gpu, UINT luid, UINT flags)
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
    /* windows gives the software adapter half of the physical memory as its shared segment. */
    MEMORYSTATUSEX status = {sizeof(status)};
    if (GlobalMemoryStatusEx(&status))
        desc->SharedSystemMemory = (SIZE_T)(status.ullTotalPhys / 2);
    desc->AdapterLuid.LowPart = luid;
    desc->Flags = flags;
    desc->GraphicsPreemptionGranularity = DXGI_GRAPHICS_PREEMPTION_DMA_BUFFER_BOUNDARY;
    desc->ComputePreemptionGranularity = DXGI_COMPUTE_PREEMPTION_DMA_BUFFER_BOUNDARY;
    /* the version of d3d10warp.dll. */
    gpu->umd_version.HighPart = (10 << 16) | 0;
    gpu->umd_version.LowPart = (26100 << 16) | 9278;
}

#define DISPLAY_CLASS_KEY L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}"

/* what the kernel's registry tells of the display: the service of its adapter, an indirect display, gpus with a driver. */
static BOOL basic_display(BOOL *indirect, BOOL *gpus)
{
    WCHAR text[96];
    DWORD size = sizeof(text), count = 0;
    *indirect = *gpus = FALSE;
    if (RegGetValueW(HKEY_LOCAL_MACHINE,
                     L"SYSTEM\\CurrentControlSet\\Control\\Video\\{b3f36b7e-6a4d-5a41-9e2c-4d8fa1c7e903}\\Video",
                     L"Service", RRF_RT_REG_SZ, nullptr, text, &size) ||
        lstrcmpiW(text, L"BasicDisplay"))
        return FALSE;
    size = sizeof(count);
    *indirect = !RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\IndirectKmd\\Enum", L"Count",
                              RRF_RT_REG_DWORD, nullptr, &count, &size) && count;
    static const PCWSTR drivers[] = {DISPLAY_CLASS_KEY L"\\0001", DISPLAY_CLASS_KEY L"\\0002"};
    for (UINT i = 0; i < RTL_NUMBER_OF(drivers); i++) {
        size = sizeof(text);
        if (!RegGetValueW(HKEY_LOCAL_MACHINE, drivers[i], L"MatchingDeviceId", RRF_RT_REG_SZ, nullptr, text, &size) &&
            !memcmp(text, L"PCI\\VEN_", 8 * sizeof(WCHAR)))
            *gpus = TRUE;
    }
    return TRUE;
}

static BOOL CALLBACK init_vulkan(INIT_ONCE *once, void *param, void **context)
{
    DxgiVulkan *vk = &g_vulkan;
    find_gpus(vk);
    /* adapters keep their luid across processes, the kernel tells the same ones in the directx key. */
    UINT luid = 0x0000D3D0 + RTL_NUMBER_OF(vk->gpus);
    describe_warp(vk, &vk->warp, luid, DXGI_ADAPTER_FLAG3_SOFTWARE);
    describe_warp(vk, &vk->basic, luid + 1, 0);
    describe_warp(vk, &vk->indirect, luid + 2, 0);
    BOOL indirect, gpus;
    if (basic_display(&indirect, &gpus)) {
        vk->list[vk->listed++] = &vk->basic;
        vk->list[vk->listed++] = &vk->warp;
        if (indirect)
            vk->list[vk->listed++] = &vk->indirect;
        for (UINT i = 0; gpus && i < vk->count; i++)
            vk->list[vk->listed++] = &vk->gpus[i];
    } else {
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
