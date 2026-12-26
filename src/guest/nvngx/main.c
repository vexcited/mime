#include <mime/win32/winbase.h>

typedef unsigned int NVSDK_NGX_Result;

#define NVSDK_NGX_Result_FAIL_FeatureNotSupported 0xBAD00001u
#define NVSDK_NGX_FeatureSupportResult_NotImplemented 16

typedef struct NVSDK_NGX_FeatureRequirement {
  int FeatureSupported;
  unsigned int MinHWArchitecture;
  char MinOSVersion[255];
} NVSDK_NGX_FeatureRequirement;

static NVSDK_NGX_Result ngx_not_supported(void)
{
  return NVSDK_NGX_Result_FAIL_FeatureNotSupported;
}

static NVSDK_NGX_Result ngx_feature_requirements(
    NVSDK_NGX_FeatureRequirement *out_supported)
{
  if (out_supported) {
    *out_supported = (NVSDK_NGX_FeatureRequirement){};
    out_supported->FeatureSupported =
      NVSDK_NGX_FeatureSupportResult_NotImplemented;
  }
  return NVSDK_NGX_Result_FAIL_FeatureNotSupported;
}

static NVSDK_NGX_Result ngx_clear_ptr(void **out_ptr)
{
  if (out_ptr)
    *out_ptr = nullptr;
  return NVSDK_NGX_Result_FAIL_FeatureNotSupported;
}

NVSDK_NGX_Result NVSDK_NGX_D3D11_Init(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_D3D11_Init_Ext(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_D3D11_Init_ProjectID(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D11_Shutdown(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_D3D11_Shutdown1(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_D3D11_AllocateParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_D3D11_GetParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_D3D11_GetCapabilityParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_D3D11_DestroyParameters(void *params)
{
  (void)params;
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D11_GetScratchBufferSize(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D11_CreateFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D11_ReleaseFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D11_EvaluateFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D11_GetFeatureRequirements(
    void *adapter, const void *discovery,
    NVSDK_NGX_FeatureRequirement *out_supported)
{
  (void)adapter;
  (void)discovery;
  return ngx_feature_requirements(out_supported);
}

NVSDK_NGX_Result NVSDK_NGX_D3D12_Init(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_D3D12_Init_Ext(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_D3D12_Init_ProjectID(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D12_Shutdown(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_D3D12_Shutdown1(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_D3D12_AllocateParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_D3D12_GetParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_D3D12_GetCapabilityParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_D3D12_DestroyParameters(void *params)
{
  (void)params;
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D12_GetScratchBufferSize(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D12_CreateFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D12_ReleaseFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D12_EvaluateFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_D3D12_GetFeatureRequirements(
    void *adapter, const void *discovery,
    NVSDK_NGX_FeatureRequirement *out_supported)
{
  (void)adapter;
  (void)discovery;
  return ngx_feature_requirements(out_supported);
}

NVSDK_NGX_Result NVSDK_NGX_VULKAN_Init(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_VULKAN_Init_Ext(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_VULKAN_Init_Ext2(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_Init_ProjectID(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_Init_ProjectID_Ext(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_Shutdown(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_VULKAN_Shutdown1(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_AllocateParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_GetParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_GetCapabilityParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_DestroyParameters(void *params)
{
  (void)params;
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_GetScratchBufferSize(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_CreateFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_CreateFeature1(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_ReleaseFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_EvaluateFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_RequiredExtensions(
    unsigned int *out_instance_count, const char ***out_instance_exts,
    unsigned int *out_device_count, const char ***out_device_exts)
{
  if (out_instance_count)
    *out_instance_count = 0;
  if (out_instance_exts)
    *out_instance_exts = nullptr;
  if (out_device_count)
    *out_device_count = 0;
  if (out_device_exts)
    *out_device_exts = nullptr;
  return NVSDK_NGX_Result_FAIL_FeatureNotSupported;
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_GetFeatureRequirements(
    const void *instance, const void *physical_device, const void *discovery,
    NVSDK_NGX_FeatureRequirement *out_supported)
{
  (void)instance;
  (void)physical_device;
  (void)discovery;
  return ngx_feature_requirements(out_supported);
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(
    const void *discovery, unsigned int *out_count, void **out_props)
{
  (void)discovery;
  if (out_count)
    *out_count = 0;
  if (out_props)
    *out_props = nullptr;
  return NVSDK_NGX_Result_FAIL_FeatureNotSupported;
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(
    void *instance, void *physical_device, const void *discovery,
    unsigned int *out_count, void **out_props)
{
  (void)instance;
  (void)physical_device;
  (void)discovery;
  if (out_count)
    *out_count = 0;
  if (out_props)
    *out_props = nullptr;
  return NVSDK_NGX_Result_FAIL_FeatureNotSupported;
}

NVSDK_NGX_Result NVSDK_NGX_CUDA_Init(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_CUDA_Init_Ext(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_CUDA_Init_ProjectID(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_CUDA_Shutdown(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_CUDA_AllocateParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_CUDA_GetParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_CUDA_GetCapabilityParameters(void **out_params)
{
  return ngx_clear_ptr(out_params);
}
NVSDK_NGX_Result NVSDK_NGX_CUDA_DestroyParameters(void *params)
{
  (void)params;
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_CUDA_GetScratchBufferSize(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_CUDA_CreateFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_CUDA_ReleaseFeature(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_CUDA_EvaluateFeature(void)
{
  return ngx_not_supported();
}

NVSDK_NGX_Result NVSDK_NGX_UpdateFeature(void) { return ngx_not_supported(); }
NVSDK_NGX_Result NVSDK_NGX_OTA_UPDATES_CheckForUpdate(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_OTA_UPDATES_GetPath(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_OTA_UPDATES_Install(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_OTA_UPDATES_Register(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_OTA_UPDATES_Unregister(void)
{
  return ngx_not_supported();
}
NVSDK_NGX_Result NVSDK_NGX_OTA_UPDATES_Update(void)
{
  return ngx_not_supported();
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}
