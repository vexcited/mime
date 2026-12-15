#include "adapter.h"

DECLSPEC_IMPORT LONG WINAPI D3DKMTOpenAdapterFromLuid(void *args);
DECLSPEC_IMPORT LONG WINAPI D3DKMTQueryAdapterInfo(void *args);
DECLSPEC_IMPORT LONG WINAPI D3DKMTCloseAdapter(void *args);

static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
GpuAdapter adapters[MIME_DXGI_MAX_GPUS];
UINT adapter_count;

void gpu_name(char *out, UINT size, const WCHAR *name) {
  UINT i = 0;
  while (i + 1 < size && name[i]) {
    out[i] = name[i] < 128 ? (char)name[i] : '?';
    i++;
  }
  out[i] = 0;
}

static void query_pci(GpuAdapter *gpu) {
  struct {
    LUID luid;
    UINT handle;
  } open = {gpu->desc.AdapterLuid};

  gpu->memory = gpu->desc.DedicatedVideoMemory;
  if (D3DKMTOpenAdapterFromLuid(&open))
    return;

  enum { KMT_SEGMENT_SIZE = 3, KMT_ADAPTER_ADDRESS = 6 };
  UINT address[3] = {};
  struct {
    UINT handle, type;
    void *data;
    UINT size;
  } query = {open.handle, KMT_ADAPTER_ADDRESS, address, sizeof(address)};

  if (!D3DKMTQueryAdapterInfo(&query)) {
    gpu->bus = address[0];
    gpu->device = address[1];
    gpu->function = address[2];
  }

  /* DXGI's SIZE_T cannot hold the full memory size on x86. */
  if (sizeof(SIZE_T) == 4) {
    UINT64 sizes[3] = {};
    query.type = KMT_SEGMENT_SIZE;
    query.data = sizes;
    query.size = sizeof(sizes);
    if (!D3DKMTQueryAdapterInfo(&query) && sizes[0])
      gpu->memory = sizes[0];
  }
  D3DKMTCloseAdapter(&open.handle);
}

static void describe(IDXGIAdapter1 *adapter, GpuAdapter *gpu) {
  adapter->lpVtbl->CheckInterfaceSupport(adapter, &IID_IDXGIDevice,
                                          &gpu->version);
  query_pci(gpu);

  IMimeDXGIAdapter *mime = nullptr;
  if (SUCCEEDED(adapter->lpVtbl->QueryInterface(
        adapter, &IID_IMimeDXGIAdapter, (void **)&mime))) {
    MIME_DXGI_VULKAN vk = {};
    if (SUCCEEDED(mime->lpVtbl->GetVulkan(mime, &vk)))
      gpu->integrated = vk.Integrated;
    mime->lpVtbl->Release(mime);
  }

  IDXGIOutput *output = nullptr;
  if (SUCCEEDED(adapter->lpVtbl->EnumOutputs(adapter, 0, &output))) {
    DXGI_OUTPUT_DESC desc;
    if (SUCCEEDED(output->lpVtbl->GetDesc(output, &desc)))
      gpu_name(gpu->display, sizeof(gpu->display), desc.DeviceName);
    output->lpVtbl->Release(output);
  }
}

static BOOL WINAPI probe(PINIT_ONCE init, PVOID param, PVOID *context) {
  UINT vendor = *(UINT *)param;
  IDXGIFactory1 *factory = nullptr;
  if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory)))
    return FALSE;

  for (UINT i = 0; adapter_count < RTL_NUMBER_OF(adapters); i++) {
    IDXGIAdapter1 *adapter = nullptr;
    if (FAILED(factory->lpVtbl->EnumAdapters1(factory, i, &adapter)))
      break;

    GpuAdapter *gpu = &adapters[adapter_count];
    if (SUCCEEDED(adapter->lpVtbl->GetDesc1(adapter, &gpu->desc)) &&
        gpu->desc.VendorId == vendor &&
        !(gpu->desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
      describe(adapter, gpu);
      adapter_count++;
    }
    adapter->lpVtbl->Release(adapter);
  }
  factory->lpVtbl->Release(factory);
  return TRUE;
}

BOOL gpu_init(UINT vendor) {
  return InitOnceExecuteOnce(&once, probe, &vendor, nullptr) && adapter_count;
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) {
  return TRUE;
}
