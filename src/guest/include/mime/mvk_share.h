/*
 * memory and semaphores shared between processes. each process has its own vulkan device on the host, so these
 * private commands, found by direct3d through vkGetDeviceProcAddr, export a device's memory or timeline semaphore
 * under a shared object's id, see mime/gfxshare.h, and import it into another process's device.
 */
#ifndef MIME_MVK_SHARE_H
#define MIME_MVK_SHARE_H

#include <vulkan/vulkan_core.h>

/*
 * a swapchain whose images only take a copy recorded anew after each acquire.
 * the image behind one can then change from frame to frame.
 */
#define VK_SWAPCHAIN_CREATE_COPIED_BIT_MIME 0x40000000u

/*
 * in pNext of VkPresentInfoKHR: the submission to the queue that signals the
 * value on the timeline is the last that writes the images. such a program
 * needs no semaphore from its acquires: the queue it presents on waits for an
 * image that is still read.
 */
#define VK_STRUCTURE_TYPE_PRESENT_POINT_MIME ((VkStructureType)0x4d696d65)

typedef struct VkPresentPointMIME {
  VkStructureType sType;
  const void *pNext;
  VkSemaphore timeline;
  uint64_t value;
} VkPresentPointMIME;

typedef VkResult(VKAPI_PTR *PFN_vkMxPollSemaphore)(
  VkDevice device, VkSemaphore semaphore, uint64_t target, uint64_t *value
);
typedef VkResult(VKAPI_PTR *PFN_vkMxDeviceTimestamp)(
  VkDevice device, uint64_t *timestamp
);
#ifndef MVK_SIGNAL_FLAG_ANY
#define MVK_SIGNAL_FLAG_ANY 1u
#define MVK_SIGNAL_FLAG_SIGNAL 2u
#define MVK_SIGNAL_FLAG_SHARED 4u
#define MVK_SIGNAL_MAX 64u
#endif

typedef VkResult(VKAPI_PTR *PFN_vkMxSignalEvent)(
  VkDevice device, uint64_t device_tag, uint32_t count,
  const VkSemaphore *semaphores, const uint64_t *values,
  uint32_t flags, void *event
);
typedef void(VKAPI_PTR *PFN_vkMxCancelEvents)(
  VkDevice device, uint64_t device_tag, uint32_t signal
);

/*
 * shaders and pipelines are built after their creation returned. the serial of the last call, and how the creations
 * after one serial and up to another went: VK_NOT_READY until all are built.
 */
typedef uint64_t(VKAPI_PTR *PFN_vkMxBuildSerial)(VkDevice device);
typedef VkResult(VKAPI_PTR *PFN_vkMxBuildStatus)(VkDevice device, uint64_t before, uint64_t last);

/*
 * heap descriptors written to mapped video memory in the order of the submits
 * around it, with no wait. fails when the memory is not mapped video memory.
 */
typedef VkResult(VKAPI_PTR *PFN_vkMxWriteDescriptors)(
  VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, uint32_t count,
  const VkSamplerCreateInfo *samplers,
  const VkResourceDescriptorInfoEXT *resources, VkDeviceSize size
);

/* keeps memory allocated with VkExportMemoryAllocateInfo for opaque descriptors under the id. */
typedef VkResult(VKAPI_PTR *PFN_vkMxShareExportMemory)(VkDevice device, VkDeviceMemory memory, uint64_t id);
/* new device memory from the one kept under the id, with the exporter's size and type. */
typedef VkResult(VKAPI_PTR *PFN_vkMxShareImportMemory)(VkDevice device, uint64_t id, VkImage dedicated,
                                                         VkDeviceSize size, uint32_t type_index,
                                                         VkDeviceMemory *memory);
/* the timeline semaphore must be created with VkExportSemaphoreCreateInfo for opaque descriptors. */
typedef VkResult(VKAPI_PTR *PFN_vkMxShareExportSemaphore)(VkDevice device, VkSemaphore semaphore, uint64_t id);
/* makes the semaphore, a timeline of the device, share the payload kept under the id. */
typedef VkResult(VKAPI_PTR *PFN_vkMxShareImportSemaphore)(VkDevice device, VkSemaphore semaphore, uint64_t id);

/* raw DXIL stage sent to the host for native compilation and pipeline library linking. */
typedef struct MvkD12Stage {
    uint64_t h0;
    uint64_t h1;
    uint32_t stage;
    uint32_t vk_stage;
    const void *dxil;
    uint32_t dxil_size;
    const void *bindings;
    uint32_t binding_count;
    uint32_t binding_stride;
    uint32_t sample_count;
    uint32_t flags; /* bit0=dual_source, bit1=nonconstant_offsets, bit2=compute_derivatives, bit3=residency, bit4=mesh_derivatives, bit5=heap */
    uint32_t inf_nan_widths;
    uint32_t wave_size;
    uint32_t wave_min;
    uint32_t wave_max;
    uint32_t wave_stages;
    uint64_t mapping; /* an id given to vkMxD12Mapping, 0 for a pipeline with a layout. */
} MvkD12Stage;

/* keeps where shaders find their descriptors under the id, which stands for the same mappings from then on. */
typedef void(VKAPI_PTR *PFN_vkMxD12Mapping)(
  VkDevice device, uint64_t id,
  const VkShaderDescriptorSetAndBindingMappingInfoEXT *mapping
);

typedef VkResult(VKAPI_PTR *PFN_vkMxCreateD12GraphicsPipeline)(VkDevice device, VkPipelineCache cache,
                                                               const VkGraphicsPipelineCreateInfo *info,
                                                               uint32_t stage_count, const MvkD12Stage *stages,
                                                               VkPipeline *pipeline);
typedef VkResult(VKAPI_PTR *PFN_vkMxCreateD12ComputePipeline)(VkDevice device, VkPipelineCache cache,
                                                              const VkComputePipelineCreateInfo *info,
                                                              const MvkD12Stage *stage, VkPipeline *pipeline);

#endif
