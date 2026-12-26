/*
 * d3d11.dll: direct3d 11 over vulkan 1.3. every call into mime's vulkan-1.dll
 * is a message to the host, so nothing a frame does may wait for an answer.
 * resources live in a few large allocations, views are descriptors in heaps
 * indexed by the shaders, and shaders are vulkan shader objects with all other
 * state dynamic, so a draw only records commands.
 */
#ifndef D3D11_PRIVATE_H
#define D3D11_PRIVATE_H

#define MIME_BUILD_D3D11
#include <mime/win32/winbase.h>
#include <mime/win32/winuser.h>
#include <mime/win32/d3d11.h>
#include <mime/dxgi_mime.h>
#include <mime/d3d11_mime.h>
#include "../lib/privdata/privdata.h"
#include "../lib/dxbc/dxbc.h"
#include <mime/mvk_video.h>
#include "vkprofile.h"
#include "gfxshare.h"
#include <mime/mvk_share.h>

#define VK_USE_PLATFORM_WIN32_KHR 1
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_win32.h>

WINBASEAPI BOOL WINAPI TrySubmitThreadpoolCallback(
  void (WINAPI *callback)(void *, void *), void *context, void *environment
);
WINBASEAPI BOOL WINAPI CallbackMayRunLong(void *instance);

#define D3D_MAX(a, b) ((a) > (b) ? (a) : (b))
#define D3D_MIN(a, b) ((a) < (b) ? (a) : (b))
#define D3D_ALIGN(v, a) (((v) + (a)-1) & ~((UINT64)(a)-1))

/* ------------------------------------------------------------------ vulkan entry points */

#define D3D_VK_INSTANCE_FUNCS(X)                                                                                       \
    X(vkGetPhysicalDeviceProperties2)                                                                                  \
    X(vkGetPhysicalDeviceFeatures2)                                                                                    \
    X(vkGetPhysicalDeviceFormatProperties)                                                                             \
    X(vkGetPhysicalDeviceImageFormatProperties)                                                                        \
    X(vkGetPhysicalDeviceMemoryProperties)                                                                             \
    X(vkGetPhysicalDeviceQueueFamilyProperties)                                                                        \
    X(vkEnumerateDeviceExtensionProperties)                                                                            \
    X(vkCreateDevice)                                                                                                  \
    X(vkGetDeviceProcAddr)                                                                                             \
    X(vkCreateWin32SurfaceKHR)                                                                                         \
    X(vkDestroySurfaceKHR)                                                                                             \
    X(vkGetPhysicalDeviceSurfaceSupportKHR)                                                                            \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)                                                                       \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR)                                                                            \
    X(vkGetPhysicalDeviceSurfacePresentModesKHR)

#define D3D_VK_DEVICE_FUNCS(X)                                                                                         \
    X(vkDestroyDevice)                                                                                                 \
    X(vkGetDeviceQueue)                                                                                                \
    X(vkDeviceWaitIdle)                                                                                                \
    X(vkQueueSubmit2)                                                                                                  \
    X(vkCreateCommandPool)                                                                                             \
    X(vkDestroyCommandPool)                                                                                            \
    X(vkDestroyDescriptorSetLayout)                                                                                    \
    X(vkDestroyPipelineLayout)                                                                                         \
    X(vkDestroyDescriptorPool)                                                                                         \
    X(vkAllocateCommandBuffers)                                                                                        \
    X(vkResetCommandBuffer)                                                                                            \
    X(vkResetCommandPool)                                                                                              \
    X(vkBeginCommandBuffer)                                                                                            \
    X(vkEndCommandBuffer)                                                                                              \
    X(vkCreateSemaphore)                                                                                               \
    X(vkDestroySemaphore)                                                                                              \
    X(vkWaitSemaphores)                                                                                                \
    X(vkGetSemaphoreCounterValue)                                                                                      \
    X(vkAllocateMemory)                                                                                                \
    X(vkFreeMemory)                                                                                                    \
    X(vkMapMemory)                                                                                                     \
    X(vkCreateBuffer)                                                                                                  \
    X(vkDestroyBuffer)                                                                                                 \
    X(vkGetBufferMemoryRequirements)                                                                                   \
    X(vkBindBufferMemory)                                                                                              \
    X(vkCreateImage)                                                                                                   \
    X(vkDestroyImage)                                                                                                  \
    X(vkGetImageMemoryRequirements)                                                                                    \
    X(vkBindImageMemory)                                                                                               \
    X(vkCreateImageView)                                                                                               \
    X(vkDestroyImageView)                                                                                              \
    X(vkCreateBufferView)                                                                                              \
    X(vkDestroyBufferView)                                                                                             \
    X(vkCreateSampler)                                                                                                 \
    X(vkDestroySampler)                                                                                                \
    X(vkCreateDescriptorSetLayout)                                                                                     \
    X(vkCreatePipelineLayout)                                                                                          \
    X(vkCreateDescriptorPool)                                                                                          \
    X(vkAllocateDescriptorSets)                                                                                        \
    X(vkFreeDescriptorSets)                                                                                            \
    X(vkUpdateDescriptorSets)                                                                                          \
    X(vkCreateShadersEXT)                                                                                              \
    X(vkDestroyShaderEXT)                                                                                              \
    X(vkCreateGraphicsPipelines)                                                                                       \
    X(vkDestroyPipeline)                                                                                               \
    X(vkCreateQueryPool)                                                                                               \
    X(vkDestroyQueryPool)                                                                                              \
    X(vkGetQueryPoolResults)                                                                                           \
    X(vkResetQueryPool)                                                                                                \
    X(vkCreateSwapchainKHR)                                                                                            \
    X(vkDestroySwapchainKHR)                                                                                           \
    X(vkGetSwapchainImagesKHR)                                                                                         \
    X(vkAcquireNextImageKHR)                                                                                           \
    X(vkQueuePresentKHR)                                                                                               \
    X(vkSetHdrMetadataEXT)                                                                                             \
    X(vkCmdPipelineBarrier2)                                                                                           \
    X(vkCmdBeginRendering)                                                                                             \
    X(vkCmdEndRendering)                                                                                               \
    X(vkCmdClearColorImage)                                                                                            \
    X(vkCmdClearDepthStencilImage)                                                                                     \
    X(vkCmdClearAttachments)                                                                                           \
    X(vkCmdCopyBuffer)                                                                                                 \
    X(vkCmdCopyImage)                                                                                                  \
    X(vkCmdCopyBufferToImage)                                                                                          \
    X(vkCmdCopyImageToBuffer)                                                                                          \
    X(vkCmdBlitImage)                                                                                                  \
    X(vkCmdResolveImage)                                                                                               \
    X(vkCmdUpdateBuffer)                                                                                               \
    X(vkCmdFillBuffer)                                                                                                 \
    X(vkCmdBindShadersEXT)                                                                                             \
    X(vkCmdBindPipeline)                                                                                               \
    X(vkCmdBindDescriptorSets)                                                                                         \
    X(vkCmdBindResourceHeapEXT)                                                                                        \
    X(vkCmdBindSamplerHeapEXT)                                                                                         \
    X(vkCmdPushDataEXT)                                                                                                \
    X(vkGetBufferDeviceAddress)                                                                                        \
    X(vkWriteResourceDescriptorsEXT)                                                                                   \
    X(vkRegisterCustomBorderColorEXT)                                                                                  \
    X(vkUnregisterCustomBorderColorEXT)                                                                                \
    X(vkCmdPushDescriptorSetKHR)                                                                                       \
    X(vkCmdBindVertexBuffers2)                                                                                         \
    X(vkCmdBindIndexBuffer)                                                                                            \
    X(vkCmdDraw)                                                                                                       \
    X(vkCmdDrawIndexed)                                                                                                \
    X(vkCmdDrawIndirect)                                                                                               \
    X(vkCmdDrawIndexedIndirect)                                                                                        \
    X(vkCmdDispatch)                                                                                                   \
    X(vkCmdDispatchIndirect)                                                                                           \
    X(vkCmdSetViewportWithCount)                                                                                       \
    X(vkCmdSetScissorWithCount)                                                                                        \
    X(vkCmdSetRasterizerDiscardEnable)                                                                                 \
    X(vkCmdSetCullMode)                                                                                                \
    X(vkCmdSetFrontFace)                                                                                               \
    X(vkCmdSetPrimitiveTopology)                                                                                       \
    X(vkCmdSetPrimitiveRestartEnable)                                                                                  \
    X(vkCmdSetDepthTestEnable)                                                                                         \
    X(vkCmdSetDepthWriteEnable)                                                                                        \
    X(vkCmdSetDepthCompareOp)                                                                                          \
    X(vkCmdSetDepthBoundsTestEnable)                                                                                   \
    X(vkCmdSetStencilTestEnable)                                                                                       \
    X(vkCmdSetStencilOp)                                                                                               \
    X(vkCmdSetStencilCompareMask)                                                                                      \
    X(vkCmdSetStencilWriteMask)                                                                                        \
    X(vkCmdSetStencilReference)                                                                                        \
    X(vkCmdSetDepthBiasEnable)                                                                                         \
    X(vkCmdSetDepthBias)                                                                                               \
    X(vkCmdSetBlendConstants)                                                                                          \
    X(vkCmdSetLineWidth)                                                                                               \
    X(vkCmdSetPolygonModeEXT)                                                                                          \
    X(vkCmdSetRasterizationSamplesEXT)                                                                                 \
    X(vkCmdSetSampleMaskEXT)                                                                                           \
    X(vkCmdSetAlphaToCoverageEnableEXT)                                                                                \
    X(vkCmdSetLogicOpEnableEXT)                                                                                        \
    X(vkCmdSetLogicOpEXT)                                                                                              \
    X(vkCmdSetColorBlendEnableEXT)                                                                                     \
    X(vkCmdSetColorBlendEquationEXT)                                                                                   \
    X(vkCmdSetColorWriteMaskEXT)                                                                                       \
    X(vkCmdSetDepthClampEnableEXT)                                                                                     \
    X(vkCmdSetDepthClipEnableEXT)                                                                                      \
    X(vkCmdSetVertexInputEXT)                                                                                          \
    X(vkCmdSetPatchControlPointsEXT)                                                                                   \
    X(vkCmdSetTessellationDomainOriginEXT)                                                                             \
    X(vkCmdSetRasterizationStreamEXT)                                                                                  \
    X(vkCmdSetConservativeRasterizationModeEXT)                                                                        \
    X(vkCmdSetFragmentShadingRateKHR)                                                                                  \
    X(vkCmdSetLineRasterizationModeEXT)                                                                                \
    X(vkCmdSetLineStippleEnableEXT)                                                                                    \
    X(vkCmdBeginQuery)                                                                                                 \
    X(vkCmdEndQuery)                                                                                                   \
    X(vkCmdResetQueryPool)                                                                                             \
    X(vkCmdWriteTimestamp2)                                                                                            \
    X(vkCmdCopyQueryPoolResults)                                                                                       \
    X(vkCmdBeginQueryIndexedEXT)                                                                                       \
    X(vkCmdEndQueryIndexedEXT)                                                                                         \
    X(vkCmdBindTransformFeedbackBuffersEXT)                                                                            \
    X(vkCmdBeginTransformFeedbackEXT)                                                                                  \
    X(vkCmdEndTransformFeedbackEXT)                                                                                    \
    X(vkCmdDrawIndirectByteCountEXT)

/* video decoding through private commands of mime's vulkan-1.dll, see include/mime/mvk_video.h. */
typedef VkResult(VKAPI_PTR *PFN_vkMxVideoGetCaps)(VkDevice device, uint32_t *count, MvkVideoCaps *caps, uint32_t capacity);
typedef VkResult(VKAPI_PTR *PFN_vkMxVideoCreateSession)(VkDevice device, const MvkVideoSessionInfo *info,
                                                          uint64_t *session);
typedef void(VKAPI_PTR *PFN_vkMxVideoDestroySession)(VkDevice device, uint64_t session);
typedef VkResult(VKAPI_PTR *PFN_vkMxVideoDecode)(VkDevice device, const MvkVideoDecodeInfo *info,
                                                   uint64_t picture_image, uint32_t picture_layer);

typedef struct D3dVk {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
#define X(name) PFN_##name name;
    D3D_VK_INSTANCE_FUNCS(X)
    D3D_VK_DEVICE_FUNCS(X)
#undef X
    /* NULL when the host cannot decode video. */
    PFN_vkMxVideoGetCaps vkMxVideoGetCaps;
    PFN_vkMxVideoCreateSession vkMxVideoCreateSession;
    PFN_vkMxVideoDestroySession vkMxVideoDestroySession;
    PFN_vkMxVideoDecode vkMxVideoDecode;
    PFN_vkMxWriteDescriptors vkMxWriteDescriptors;
    /* memory and semaphores shared with other devices, see mime/mvk_share.h. */
    PFN_vkMxShareExportMemory vkMxShareExportMemory;
    PFN_vkMxShareImportMemory vkMxShareImportMemory;
    PFN_vkMxShareExportSemaphore vkMxShareExportSemaphore;
    PFN_vkMxShareImportSemaphore vkMxShareImportSemaphore;
    PFN_vkMxBuildSerial vkMxBuildSerial;
    PFN_vkMxBuildStatus vkMxBuildStatus;
} D3dVk;

/* ------------------------------------------------------------------ formats */

#include "format.h"

/* video decode bit depths, from the picture formats. */
#define D3D_VIDEO_8BIT 1
#define D3D_VIDEO_10BIT 2

/* ------------------------------------------------------------------ memory */

typedef struct D3dBlock D3dBlock;

/* a range of one of the device's large allocations. */
typedef struct D3dAllocation {
    D3dBlock *block;
    VkDeviceMemory memory;
    /* spans the whole buffer block, NULL in image blocks. */
    VkBuffer buffer;
    VkDeviceSize offset;
    VkDeviceSize size;
    BYTE *mapped;
} D3dAllocation;

typedef enum D3dMemoryKind {
    D3D_MEMORY_DEVICE,   /* gpu memory, not mapped. */
    D3D_MEMORY_UPLOAD,   /* guest ram the cpu writes and the gpu reads. */
    D3D_MEMORY_READBACK, /* guest ram the gpu writes and the cpu reads, cached. */
    D3D_MEMORY_LOCAL,    /* gpu memory the cpu writes and is slow to read, or upload memory without any. */
    D3D_MEMORY_KINDS
} D3dMemoryKind;

/* the upload ring holds per frame data, renamed buffers and descriptor tables. */
typedef struct D3dRingChunk D3dRingChunk;
typedef struct D3dSpares D3dSpares;

typedef struct D3dRingSlice {
    D3dRingChunk *chunk;
    VkBuffer buffer;
    VkDeviceSize offset;
    VkDeviceAddress address;
    /* from the chunk's start, as the descriptors' dynamic offsets count. */
    VkDeviceSize chunk_offset;
    BYTE *mapped;
} D3dRingSlice;

/* ------------------------------------------------------------------ objects */

typedef struct D3dDevice D3dDevice;
typedef struct D3dContext D3dContext;
typedef struct D3dResource D3dResource;
typedef struct D3dView D3dView;
typedef struct D3dSwapChain D3dSwapChain;

/* the direct3d 10 interface an object also answers to, see d3d10_objects.c. */
typedef struct D3d10Iface {
    const void *lpVtbl;
} D3d10Iface;

/* common to everything the device makes. */
typedef struct D3dChild D3dChild;
struct D3dChild {
  /*
   * the immediate context binds tens of thousands of objects a frame, too many
   * to count. as on windows, one it had bound goes with the first submission
   * that finds it unbound.
   */
  BOOL bound;
  /* the references of the program, which together are one of its lives. */
  LONG refs;
  LONG lives;
  /* the last look at what is bound that found it. */
  UINT seen;
  D3dDevice *device;
  void (*destroy)(D3dChild *child);
  /* it has no life left and waits for a submission. */
  BOOL orphan;
  D3dChild *next_orphan;
  /* the list a state with its description is looked up in. */
  D3dChild **cache, *next_cached;
  MimePrivateData data;
};

/* descriptor array kinds. */
enum {
    D3D_HEAP_SAMPLED_IMAGE,
    D3D_HEAP_STORAGE_IMAGE,
    D3D_HEAP_UNIFORM_TEXEL,
    D3D_HEAP_STORAGE_TEXEL,
    D3D_HEAP_SAMPLER,
    D3D_HEAP_UNIFORM_BUFFER,
    D3D_HEAP_STORAGE_BUFFER,
    D3D_HEAP_KINDS
};

typedef struct D3dHeap {
    SRWLOCK lock;
    VkDescriptorSet set;
    /* instead of the set: descriptors in mapped video memory, and shaders given their indices as push data. */
    BOOL direct;
    /* a buffer's descriptor is its address and size as heap.c packs them, so it takes no call to write one. */
    BOOL plain;
    VkBuffer buffer;
    VkDeviceMemory memory;
    BYTE *mapped;
    UINT stride, sampler_stride;
    VkDeviceSize samplers;
    VkBindHeapInfoEXT resource_bind, sampler_bind;
    /* the index of each kind's null descriptor. */
    UINT null[D3D_HEAP_KINDS];
    /* where each kind's indices come from: every kind but samplers shares the descriptor heap. */
    UINT pool[D3D_HEAP_KINDS];
    UINT capacity[D3D_HEAP_KINDS];
    UINT next[D3D_HEAP_KINDS];
    /* freed indices and the submission after which the gpu is done with each. */
    struct {
        UINT *index;
        UINT64 *serial;
        UINT count, capacity;
    } freed[D3D_HEAP_KINDS];
} D3dHeap;

/* a uniform buffer's descriptor, as nvidia packs it: the address and the size in units of 16 bytes. */
static inline void D3dHeapWritePlain(const D3dHeap *heap, UINT index, VkDeviceAddress address, VkDeviceSize size)
{
    UINT64 *slot = (UINT64 *)(heap->mapped + (SIZE_T)index * heap->stride);
    slot[0] = address >> 4 | (size + 15) >> 4 << 45;
    slot[1] = 0;
}

UINT D3dHeapAlloc(D3dDevice *device, UINT kind);
void D3dHeapFree(D3dDevice *device, UINT kind, UINT index);
void D3dHeapWriteImage(D3dDevice *device, UINT kind, UINT index, const VkImageViewCreateInfo *info, VkImageView view);
void D3dHeapWriteTexel(D3dDevice *device, UINT kind, UINT index, const VkBufferViewCreateInfo *info,
                       VkBufferView view);
void D3dHeapWriteSampler(D3dDevice *device, UINT index, const VkSamplerCreateInfo *info, VkSampler sampler);
void D3dHeapWriteBuffer(D3dDevice *device, UINT index, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range);
void D3dHeapWriteStorageBuffer(D3dDevice *device, UINT index, VkBuffer buffer, VkDeviceSize offset,
                               VkDeviceSize range);

/* made on a cache line of its own, for draws read only the first two of it. */
struct D3dResource {
    /* the submission after which the gpu no longer reads or writes it. */
    UINT64 last_use;
    /*
     * the stages the immediate context has reads of it noted for, while its
     * hazard_epoch is this one. before the gpu's first write nothing waits for
     * its bytes, so these are then the only note of what read it.
     */
    UINT64 read_epoch;
    VkPipelineStageFlags2 read_stages;
    /* unique monotonic id, so context hazard tables never hold dangling pointers. */
    UINT64 id;
    D3D11_RESOURCE_DIMENSION dimension;
    D3D11_USAGE usage;
    UINT misc;
    /* the gpu wrote it for the immediate context, or another device may. */
    BOOL written;
    /* child.bound, on the cache line that draws read. */
    BOOL bound;
    UINT bind;
    /* buffer bytes live in a buffer block. */
    struct {
        UINT size;
        /* changes with each rename, so contexts rebind. */
        UINT version;
        VkBuffer buffer;
        VkDeviceSize offset;
        BYTE *mapped;
        /* uniform buffer descriptor of the whole current range, made on first bind. */
        UINT cbv;
        /* a binding table named it. */
        BOOL in_table;
        /* where renames take ranges from, once there was one. */
        D3dSpares *spares;
        D3dAllocation alloc;
        /* what the cpu wrote, from the first update of a part on. */
        BYTE *shadow;
        UINT stride;
        /* a copy may have changed the bytes since the cpu wrote them. */
        BOOL gpu_written;
        /* where the last command list to give it new bytes keeps them. */
        UINT list_range;
        /* stream output targets keep their written byte count here, after the data. */
        VkDeviceSize so_counter;
    } buf;
    ID3D11Resource *iface; /* a buffer or texture interface. */
    IDXGIResource1 dxgi;
    IDXGISurface2 surface;
    D3dChild child;
    void *memory; /* the heap block it is in. */
    UINT cpu_access;
    /* the video processor samples the image though the program did not bind it for shaders. */
    BOOL video_sampled;
    UINT eviction_priority;
    /* the last recording command list to note its use, so each list notes it once. */
    UINT64 list_mark;
    struct {
        DXGI_FORMAT format;
        const D3dFormat *fmt;
        UINT width, height, depth, mips, layers, samples;
        VkImage image;
        D3dAllocation alloc;
        VkImageAspectFlags aspect;
        /* staging and dynamic textures pack their subresources in a mapped buffer. */
        D3dAllocation staging;
        UINT *sub_offset;
        UINT *sub_row_pitch;
        UINT *sub_slice_pitch;
        /*
         * the texels a texture that is only ever read was made with, while it has no image: the image is made by the
         * first use of the texture, see D3dTextureRealize.
         */
        BYTE *kept;
        /* the levels of a dynamic texture that are mapped, whose bytes still need copying to the image. */
        UINT dirty;
    } tex;
    union {
        D3D11_BUFFER_DESC buffer;
        D3D11_TEXTURE1D_DESC texture1d;
        D3D11_TEXTURE2D_DESC1 texture2d;
        D3D11_TEXTURE3D_DESC1 texture3d;
    } desc;
    union {
        ID3D11Buffer buffer;
        ID3D11Texture1D texture1d;
        ID3D11Texture2D1 texture2d;
        ID3D11Texture3D1 texture3d;
    } u;
    D3dSwapChain *swapchain;
    D3d10Iface d3d10;
    /*
     * sharing: the description a shared texture was made with, the kernel object once it has or came from a
     * handle, and the keyed mutex, whose acquire the creating device notes.
     */
    MimeShareBlob *share_blob;
    MimeShare share;
    SRWLOCK share_lock;
    IDXGIKeyedMutex keyed;
    BOOL keyed_acquired;
};

D3dResource *D3dResourceFrom(ID3D11Resource *iface);
HRESULT D3dCreateBuffer(D3dDevice *device, const D3D11_BUFFER_DESC *desc, const D3D11_SUBRESOURCE_DATA *data,
                        D3dResource **out);
HRESULT D3dCreateTexture(D3dDevice *device, D3D11_RESOURCE_DIMENSION dimension, const void *desc,
                         const D3D11_SUBRESOURCE_DATA *data, D3dResource **out);
/* share.c: shared textures and their handles, keyed mutexes and fences. */
#define D3D_SHARE_MISC (D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX | D3D11_RESOURCE_MISC_SHARED_NTHANDLE)
HRESULT D3dShareCheck(D3D11_RESOURCE_DIMENSION dimension, UINT usage, UINT misc, UINT mips, UINT samples);
/* stores the shared texture's description in its kernel object's blob. */
void D3dShareDescribe(D3dResource *r, const VkImageCreateInfo *info, UINT type_index, UINT64 memory_size);
HRESULT D3dShareHandle(D3dResource *r, BOOL nt, const SECURITY_ATTRIBUTES *attributes, LPCWSTR name, HANDLE *out);
HRESULT D3dShareOpen(D3dDevice *device, HANDLE handle, BOOL nt, REFIID riid, void **out);
void D3dShareDestroy(D3dResource *r);
void *D3dShareKeyedMutex(D3dResource *r);
/* resource.c creates the texture with memory imported from the opened object. */
typedef struct D3dImport {
    const MimeShareBlob *blob;
    MimeShare share;
} D3dImport;
HRESULT D3dCreateTextureImported(D3dDevice *device, const D3D11_TEXTURE2D_DESC1 *desc, const D3dImport *import,
                                 D3dResource **out);
HRESULT D3dCreateFence(D3dDevice *device, UINT64 value, D3D11_FENCE_FLAG flags, REFIID riid, void **out);
HRESULT D3dOpenSharedFence(D3dDevice *device, HANDLE handle, REFIID riid, void **out);
HRESULT D3dFenceSignal(D3dContext *context, ID3D11Fence *fence, UINT64 value);
HRESULT D3dFenceWait(D3dContext *context, ID3D11Fence *fence, UINT64 value);
void D3dResourceHold(D3dResource *resource);
void D3dResourceLetGo(D3dResource *resource);
/* gives a texture that still waits for it its image, before anything reads or writes the image. */
HRESULT D3dTextureRealize(D3dResource *resource);
ULONG D3dResourceRelease(D3dResource *resource);
UINT D3dSubresourceCount(const D3dResource *resource);
void D3dSubresourceDecompose(const D3dResource *resource, UINT index, UINT *mip, UINT *layer);
VkExtent3D D3dMipExtent(const D3dResource *resource, UINT mip);
UINT D3dBufferCbv(D3dResource *resource, UINT offset, UINT size);
BOOL D3dBufferRename(D3dDevice *device, D3dResource *resource);
void D3dSparesTrim(D3dDevice *device);
void D3dSparesDestroy(D3dDevice *device);
void D3dImageCopyRegions(const D3dResource *resource, UINT index, VkDeviceSize base, VkBufferImageCopy *regions,
                         UINT *count);

typedef enum D3dViewKind { D3D_VIEW_SRV, D3D_VIEW_RTV, D3D_VIEW_DSV, D3D_VIEW_UAV } D3dViewKind;
/* a shader view the video processor makes without a bind flag. only D3dCreateView takes it. */
#define D3D_VIEW_PLANE ((D3dViewKind)4)

struct D3dView {
    union {
        ID3D11ShaderResourceView1 srv;
        ID3D11RenderTargetView1 rtv;
        ID3D11DepthStencilView dsv;
        ID3D11UnorderedAccessView1 uav;
    } iface;
    /* what draws read is next to each other. */
    D3dViewKind kind;
    UINT heap_kind;
    UINT heap_index;
    /* the buffer version the buffer view was made for. */
    UINT buffer_version;
    D3dResource *resource;
    D3dChild child;
    union {
        D3D11_SHADER_RESOURCE_VIEW_DESC1 srv;
        D3D11_RENDER_TARGET_VIEW_DESC1 rtv;
        D3D11_DEPTH_STENCIL_VIEW_DESC dsv;
        D3D11_UNORDERED_ACCESS_VIEW_DESC1 uav;
    } desc;
    VkImageView image_view;
    /* what the image view of a shader resource view is made with, once its texture has an image. */
    VkImageViewType image_type;
    VkComponentMapping mapping;
    VkBufferView buffer_view;
    VkFormat format;
    VkImageSubresourceRange range;
    VkExtent3D extent;
    UINT samples;
    /* buffer view range, in bytes. */
    UINT buffer_offset, buffer_size;
    /* the hidden counter of append and consume buffers. */
    D3dAllocation counter;
    VkBufferView counter_view;
    UINT counter_index;
    D3d10Iface d3d10;
};

D3dView *D3dViewFrom(void *iface, D3dViewKind kind);
void D3dViewRefresh(D3dView *view);

/* ------------------------------------------------------------------ states */

typedef struct D3dBlendState {
    ID3D11BlendState1 iface;
    D3dChild child;
    D3D11_BLEND_DESC1 desc;
    D3d10Iface d3d10;
} D3dBlendState;

typedef struct D3dRasterizerState {
    ID3D11RasterizerState2 iface;
    D3dChild child;
    D3D11_RASTERIZER_DESC2 desc;
    D3d10Iface d3d10;
} D3dRasterizerState;

typedef struct D3dDepthStencilState {
    ID3D11DepthStencilState iface;
    D3dChild child;
    D3D11_DEPTH_STENCIL_DESC desc;
    D3d10Iface d3d10;
} D3dDepthStencilState;

typedef struct D3dSamplerState {
    ID3D11SamplerState iface;
    D3dChild child;
    D3D11_SAMPLER_DESC desc;
    VkSampler sampler;
    UINT heap_index;
    /* one more than the index its border color is registered at, 0 without one. */
    UINT border;
    D3d10Iface d3d10;
} D3dSamplerState;

typedef struct D3dInputLayout {
    ID3D11InputLayout iface;
    D3dChild child;
    UINT count;
    VkVertexInputAttributeDescription2EXT attributes[D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT];
    /* per slot: whether instanced and the step rate. */
    UINT slot_mask;
    BYTE instanced[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
    UINT step_rate[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
    D3d10Iface d3d10;
} D3dInputLayout;

/* ------------------------------------------------------------------ shaders */

typedef enum D3dStage { D3D_VS, D3D_HS, D3D_DS, D3D_GS, D3D_PS, D3D_CS, D3D_STAGES } D3dStage;

/*
 * where a stage's bindings are in the push data, in dwords. a table with more entries than fit is an address.
 * constant buffer 0 of the pixel shader is next to that of the vertex shader, the others go away from there.
 */
typedef struct D3dPushLayout {
    BYTE table, table_room, cbs;
    signed char cb_step;
} D3dPushLayout;

#define D3D_PUSH_DWORDS 64
extern const D3dPushLayout D3dPushLayouts[D3D_STAGES];

static inline UINT D3dPushCb(const D3dPushLayout *layout, UINT slot)
{
    return (UINT)(layout->cbs + layout->cb_step * (int)slot);
}

/* tells the driver where the stage's shader finds its descriptors. returns how many mappings there are. */
#define D3D_MAPPINGS_MAX (D3D_HEAP_KINDS + 1 + D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)
UINT D3dHeapMappings(D3dStage stage, const DxbcShaderInfo *info, UINT stride, UINT sampler_stride,
                     VkDescriptorSetAndBindingMappingEXT out[D3D_MAPPINGS_MAX]);

/* what a shader was made from, kept for its variants and pipelines. */
typedef struct D3dShaderCode {
    LONG refs;
    SIZE_T length;
    BYTE bytes[];
} D3dShaderCode;

typedef struct D3dPipeline D3dPipeline;

typedef struct D3dShader {
    union {
        ID3D11VertexShader vs;
        ID3D11HullShader hs;
        ID3D11DomainShader ds;
        ID3D11GeometryShader gs;
        ID3D11PixelShader ps;
        ID3D11ComputeShader cs;
    } iface;
    D3dStage stage;
    D3dChild child;
    VkShaderEXT shader;
    DxbcShaderInfo info;
    /*
     * stream output: the rasterized stream. one made from a vertex or domain
     * shader passes vertices through and is compiled per input primitive on
     * first draw, so it keeps its source, declaration and variants by
     * dcl_inputprimitive.
     */
    BOOL so;
    UINT rasterized_stream;
    void *so_source;
    SIZE_T so_source_length;
    DxbcStreamOutput *so_entries;
    UINT so_count;
    UINT so_strides[D3D11_SO_BUFFER_SLOT_COUNT];
    VkShaderEXT so_variants[8];
    /* NULL for stream output and compute shaders, which never go in pipelines. */
    D3dShaderCode *code;
    /* never used again after the shader. */
    UINT64 id;
    /* the pipelines the shader is in, guarded by the device's pipeline lock. */
    D3dPipeline **pipelines;
    UINT pipeline_count, pipeline_capacity;
    /*
     * a pixel shader with a second output: blending with that output takes it at location 0 and index 1 in vulkan,
     * which is another shader, compiled on the first draw that blends so.
     */
    BOOL second_output;
    VkShaderEXT dual;
    D3d10Iface d3d10;
} D3dShader;

VkShaderEXT D3dShaderVariant(D3dShader *shader, UINT primitive);
VkShaderEXT D3dShaderDual(D3dShader *shader);
extern const VkShaderStageFlagBits D3dStageBits[D3D_STAGES];
void D3dShaderCodeRelease(D3dShaderCode *code);
/* 0 when it worked. the info is freed with dxbc_free either way. */
int D3dShaderCompile(D3dDevice *device, const D3dShaderCode *code, BOOL dual, DxbcShaderInfo *info);

/* the formats of a render pass, unused ones undefined. */
typedef struct D3dPassFormats {
    VkFormat colors[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    VkFormat depth, stencil;
    UINT color_count, pad;
} D3dPassFormats;

/*
 * the pipeline of the bound shaders, null while the draw has to use the shaders on their own. waiting then says that
 * a later draw may get one.
 */
VkPipeline D3dPipelineFor(D3dContext *c, BOOL dual, BOOL *waiting);
void D3dPipelinesForget(D3dShader *shader);
void D3dPipelinesDestroy(D3dDevice *device);

/* per stage table of the heap indices the shader reads, laid out as dxbc.h says. */
typedef struct D3dBindingTable {
    UINT entries[DXBC_TABLE_DWORDS];
} D3dBindingTable;

/* ------------------------------------------------------------------ queries */

/* the vulkan query kinds behind direct3d's queries. */
typedef enum D3dQueryKind {
    D3D_QUERY_NONE,
    D3D_QUERY_OCCLUSION,
    D3D_QUERY_STATISTICS,
    D3D_QUERY_TIMESTAMP,
    D3D_QUERY_STREAM0,
    D3D_QUERY_KINDS = D3D_QUERY_STREAM0 + D3D11_SO_STREAM_COUNT
} D3dQueryKind;

/* vulkan queries of one kind, their readback memory, and how many direct3d queries hold each. */
typedef struct D3dQueryPool {
    struct D3dQueryPool *next;
    D3dQueryKind kind;
    VkQueryPool pool;
    D3dAllocation results;
    UINT used;
    LONG refs[256];
} D3dQueryPool;

typedef struct D3dQuerySlot {
    D3dQueryPool *pool;
    UINT index;
} D3dQuerySlot;

/* released slots, in release order, waiting for the gpu to finish with them. */
typedef struct D3dRetiredSlots {
    struct D3dRetiredSlot {
        D3dQuerySlot slot;
        UINT64 serial;
    } *list;
    UINT head, count, capacity;
} D3dRetiredSlots;

typedef struct D3dQuery {
    ID3D11Query1 iface;
    D3dChild child;
    D3D11_QUERY_DESC1 desc;
    /* the kinds it counts with. stream output over every stream uses all streams. */
    UINT kinds;
    /* the submission that carries its end. */
    UINT64 serial;
    BOOL begun, ended;
    /* GetData calls without a flush that found it not ready since End. */
    BYTE polls;
    /* the segments it spans. its result is their sum. */
    D3dQuerySlot *slots;
    UINT slot_count, slot_capacity;
    D3d10Iface d3d10;
} D3dQuery;

/* ------------------------------------------------------------------ device */

/* vulkan objects and memory released while the gpu may still use them, freed once it is done. */
typedef enum D3dGarbageType {
    D3D_GARBAGE_IMAGE,
    D3D_GARBAGE_IMAGE_VIEW,
    D3D_GARBAGE_BUFFER_VIEW,
    D3D_GARBAGE_SAMPLER,
    D3D_GARBAGE_SHADER,
    D3D_GARBAGE_PIPELINE,
    D3D_GARBAGE_QUERY_POOL,
    D3D_GARBAGE_MEMORY,
    D3D_GARBAGE_HEAP,
    D3D_GARBAGE_BORDER_COLOR,
    D3D_GARBAGE_COMMAND_POOL,
    D3D_GARBAGE_SEMAPHORE,
    D3D_GARBAGE_SHARED_SEMAPHORE,
} D3dGarbageType;

typedef struct D3dGarbage {
    UINT64 serial;
    D3dGarbageType type;
    UINT64 handle;
    D3dAllocation alloc;
    UINT heap_kind;
} D3dGarbage;

typedef struct D3dCommandBuffer {
    VkCommandBuffer buffer;
    UINT64 serial;
} D3dCommandBuffer;

/* what tells the memory needs of two images apart. */
typedef struct D3dImageKey {
    VkImageCreateFlags flags;
    VkImageType type;
    VkFormat format;
    VkExtent3D extent;
    UINT mips, layers;
    VkSampleCountFlagBits samples;
    VkImageUsageFlags usage;
} D3dImageKey;

struct D3dDevice {
    ID3D11Device5 iface;
    IDXGIDevice4 dxgi;
    IMimeDXGIPresenter presenter;
    IMimeD3D11Device mime;
    ID3D11Multithread multithread;
    ID3D11VideoDevice1 video;
    /* ID3D10Device1, for devices d3d10.dll and d3d10_1.dll make. */
    D3d10Iface d3d10;
    LONG refs;
    /* returned by GetAdapter. */
    IDXGIAdapter *adapter;
    D3D_FEATURE_LEVEL feature_level;
    UINT flags;
    UINT exception_mode;
    UINT max_frame_latency;
    MimePrivateData data;

    D3dVk vk;
    UINT api_version;
    VkQueue queue;
    UINT queue_family;
    VkPhysicalDeviceProperties properties;
    VkPhysicalDeviceMemoryProperties memory;
    BOOL has_depth_clip, has_custom_border, has_transform_feedback, has_conditional, has_line_rasterization;
    BOOL has_divisor, has_zero_divisor, has_statistics, has_precise_occlusion, has_so_queries;
    BOOL has_logic_op, has_depth_bounds, has_geometry, has_tessellation;
    BOOL has_null_descriptor;
    BOOL has_push_descriptor;
    BOOL has_descriptor_heap;
    BOOL has_raw_access_chains;
    UINT inf_nan_widths;
    BOOL has_video;
    /* features the shared device enables for direct3d 12, whose state shader objects need before every draw. */
    BOOL has_vrs, has_conservative, has_mesh;

    /* whole pipelines, built aside by one worker, see pipeline.c. */
    BOOL has_pipelines;
    LONG64 shader_ids;
    SRWLOCK pipeline_lock;
    CONDITION_VARIABLE pipeline_idle;
    D3dPipeline **pipelines;
    D3dPipeline *pipeline_first, *pipeline_last;
    BOOL pipeline_worker;

    /* all of the process's devices on the adapter share the queue, for context and swap chain submissions alike. */
    SRWLOCK *queue_lock;
    MimeVkShared shared;
    VkSemaphore timeline;
    /* fences the next submission waits for, guarded by the queue lock. */
#define D3D_MAX_FENCE_WAITS 8
    struct {
        VkSemaphore semaphore;
        UINT64 value;
    } fence_waits[D3D_MAX_FENCE_WAITS];
    UINT fence_wait_count;
    UINT64 next_serial;
    UINT64 awaited; /* next_serial when the program last had to wait. */
    LONGLONG early_ticks; /* see start_early in context.c. */
    volatile UINT64 completed;
    /* dynamic buffer renames since the last submission. */
    UINT renames;

    /*
     * video decoding: the host decode queue's capabilities, queried once, and the timeline it signals per decoded
     * picture, which the next submission waits for.
     */
    SRWLOCK video_lock;
    BOOL video_probed;
    UINT video_count;
    MvkVideoCaps video_caps[8];
    UINT video_depths;
    VkSemaphore video_timeline;
    UINT64 video_value, video_waited;
    void *video_processor;

    SRWLOCK memory_lock;
    /* one new block at a time, taken before the memory lock. */
    SRWLOCK grow_lock;
    D3dBlock *blocks;
    UINT64 video_memory; /* bytes of the blocks in it. */
    /* when empty blocks were last looked for, to give back the ones that stayed empty. */
    ULONGLONG blocks_swept;
    UINT buffer_types[D3D_MEMORY_KINDS];
    /* when to ask for local memory again after there was none. */
    ULONGLONG local_retry;
    UINT buffer_bits; /* the memory types buffers may take. */
    /* what images with a format list need, the oldest replaced first. */
#define D3D_IMAGE_NEEDS 64
    SRWLOCK needs_lock;
    struct {
        D3dImageKey key;
        VkMemoryRequirements req;
    } needs[D3D_IMAGE_NEEDS];
    UINT need_count;
    UINT image_type_device;

    SRWLOCK ring_lock;
    /* one texture gets its image at a time. the formats known to be sampled, or not, are found under it too. */
    SRWLOCK realize_lock;
    struct {
        VkFormat format;
        BOOL sampled;
    } kept_formats[8];
    UINT kept_format_count;
    D3dRingChunk *ring_chunks;
    D3dRingChunk *ring_current;
    /* the ring's part in guest memory. */
    D3dRingChunk *ring_far;
    UINT ring_local_count;

    /* what renames left behind, by size. */
#define D3D_SPARE_BUCKETS 64
    D3dSpares *spares[D3D_SPARE_BUCKETS];
    /* a buffer that took from them was destroyed since the last trim. */
    BOOL spares_left;
    /* renames of buffers that tables name. */
    UINT table_moves;

    D3dHeap heap;
    /* the first constant buffer slots of each stage are bound on their own, not through its table. */
    BOOL direct_cbs;
    VkDescriptorSetLayout heap_layout;
    VkDescriptorSetLayout table_layout;
    VkDescriptorSetLayout cb_layout;
    VkPipelineLayout pipeline_layout;
    VkDescriptorPool heap_pool;
    VkDescriptorPool table_pool;
    VkSampler null_sampler;
    /* zeroed stand-ins for null descriptors when the gpu has none, see heap.c. */
    VkImage null_image;
    VkImageView null_image_view;
    D3dAllocation null_image_memory, null_buffer;
    VkBufferView null_texel_views[2];

    /* the device's own work, initial data and image layouts, submitted before the context's. */
    CRITICAL_SECTION init_lock;
    VkCommandPool init_pool;
    D3dCommandBuffer *init_cmds;
    UINT init_cmd_count;
    D3dCommandBuffer *init_cmd; /* the one being recorded. */

    D3dContext *immediate;

    /* stream output target for empty slots, which keeps nothing. */
    D3dAllocation so_dummy;

    SRWLOCK query_lock;
    D3dQueryPool *query_pools[D3D_QUERY_KINDS];
    D3dRetiredSlots query_retired[D3D_QUERY_KINDS];

    SRWLOCK garbage_lock;
    D3dGarbage *garbage;
    UINT garbage_count, garbage_capacity;
#define D3D_LIST_POOL_CACHE 16
    struct {
        VkCommandPool pool;
        VkCommandBuffer cmd;
        UINT64 serial;
    } list_pools[D3D_LIST_POOL_CACHE];
    UINT list_pool_count;

    /* like direct3d, one state object per distinct description. */
    CRITICAL_SECTION state_lock;
    D3dChild *blend_states;
    D3dChild *rasterizer_states;
    D3dChild *depth_stencil_states;
    D3dChild *sampler_states;
    /* under the same lock: what died but was bound, and the last look at that. */
    D3dChild *orphans;
    UINT look;

    /* uniform buffer descriptors, keyed by buffer, offset and size. */
    SRWLOCK cbv_lock;
    struct D3dCbvEntry *cbv;
    UINT cbv_count, cbv_capacity;

    /* the reason GetDeviceRemovedReason gives once the gpu lost the device, and the events that hear of it. */
    volatile HRESULT removed;
    SRWLOCK removed_lock;
#define D3D_REMOVED_EVENTS 8
    struct {
        HANDLE event;
        DWORD cookie;
    } removed_events[D3D_REMOVED_EVENTS];
};

/* notes a lost device from a vulkan result; returns the result as an HRESULT for the program. */
HRESULT D3dCheckResult(D3dDevice *device, VkResult result);

void D3dDefer(D3dDevice *device, UINT64 serial, D3dGarbageType type, UINT64 handle);
void D3dDeferFree(D3dDevice *device, UINT64 serial, D3dAllocation *alloc);
HRESULT D3dMemoryInit(D3dDevice *device);
UINT D3dCbvIndex(D3dDevice *device, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size);
void D3dCbvForget(D3dDevice *device, VkBuffer buffer);

D3dDevice *D3dDeviceFrom(ID3D11Device *iface);
HRESULT D3dCreateDevice(IDXGIAdapter *adapter, UINT flags, const D3D_FEATURE_LEVEL *levels, UINT count,
                        D3dDevice **out);
void D3dChildInit(D3dChild *child, D3dDevice *device);
/* the references of the program. */
ULONG D3dChildAddRef(D3dChild *child);
ULONG D3dChildRelease(D3dChild *child);
/* what keeps an object without the program noticing. */
void D3dChildHold(D3dChild *child);
void D3dChildLetGo(D3dChild *child);
/* destroys what died and the look did not find bound. */
void D3dChildrenBury(D3dDevice *device, UINT look);
/* the end of an object that is only ever the program's, with refs of its own. */
void D3dChildEnd(D3dChild *child);

/* the device's queue and timeline. */
UINT64 D3dSubmit(D3dDevice *device, VkCommandBuffer cmd,
                 const VkSemaphoreSubmitInfo *signal);
UINT64 D3dCompleted(D3dDevice *device);
void D3dQueueWait(D3dDevice *device, VkSemaphore semaphore, UINT64 value);
void D3dWaitSerial(D3dDevice *device, UINT64 serial);
/* sets the event once the gpu is past the serial, without waiting for it. */
HRESULT D3dEventAtSerial(D3dDevice *device, UINT64 serial, HANDLE event);
VkCommandBuffer D3dInitCommands(D3dDevice *device);
void D3dInitDone(D3dDevice *device);
D3dCommandBuffer *D3dTakeInitCommands(D3dDevice *device);

/* memory.c. */
HRESULT D3dAllocBuffer(D3dDevice *device, D3dMemoryKind kind, VkDeviceSize size, VkDeviceSize align,
                       D3dAllocation *out);
HRESULT D3dAllocImage(D3dDevice *device, VkImage image,
                      const VkImageCreateInfo *info, D3dAllocation *out);
/* an image with its own memory that other devices can import, or memory imported by the object's shared id. */
HRESULT D3dAllocImageShared(D3dDevice *device, VkImage image, UINT64 import_id, const MimeShareBlob *blob,
                            D3dAllocation *out, UINT *type_index);
void D3dFree(D3dDevice *device, D3dAllocation *alloc);
/* whether a gpu with memory of its own has more than half of it left. */
BOOL D3dVideoMemoryAmple(D3dDevice *device);
/* below zero when there is none. */
int D3dMemoryType(D3dDevice *device, D3dMemoryKind kind, UINT allowed);
/* of one of the blocks' buffers. */
VkDeviceAddress D3dBufferAddress(D3dDevice *device, VkBuffer buffer);
/*
 * a slice for the init commands to copy from, which any thread fills. the
 * second is called between D3dInitCommands and D3dInitDone, with the copy.
 */
BOOL D3dInitUpload(D3dDevice *device, VkDeviceSize size, VkDeviceSize align,
                   D3dRingSlice *out);
void D3dInitUploaded(D3dDevice *device, const D3dRingSlice *slice);
/* from guest memory, for uploads of at least so many bytes. */
#define D3D_FAR_UPLOAD 65536
BOOL D3dRingAllocFar(D3dDevice *device, VkDeviceSize size, VkDeviceSize align,
                     D3dRingSlice *out);
BOOL D3dRingAllocReserved(D3dDevice *device, VkDeviceSize reserved, VkDeviceSize used, VkDeviceSize align,
                          D3dRingSlice *out);
/* chunks owned by command lists, made like the ring's and returned to it when the list is done. */
D3dRingChunk *D3dRingChunkNew(D3dDevice *device, VkDeviceSize size);
BOOL D3dRingChunkAlloc(D3dRingChunk *chunk, VkDeviceSize size, VkDeviceSize align, D3dRingSlice *out);
BOOL D3dRingChunkAllocReserved(D3dRingChunk *chunk, VkDeviceSize reserved, VkDeviceSize used, VkDeviceSize align,
                               D3dRingSlice *out);
void D3dRingTrim(D3dDevice *device, const D3dRingSlice *slice, VkDeviceSize reserved, VkDeviceSize used);
void D3dRingChunkRelease(D3dDevice *device, D3dRingChunk *chunk, UINT64 serial);
void D3dRingRetire(D3dDevice *device, UINT64 serial);
VkDescriptorSet D3dRingTableSet(D3dDevice *device, D3dRingChunk *chunk);
/* gives back blocks that stayed empty a while, or every empty block and idle chunk now. */
void D3dMemorySweep(D3dDevice *device, BOOL now);
void D3dMemoryDestroy(D3dDevice *device);

typedef struct D3dRange {
    VkDeviceSize offset, size;
} D3dRange;

struct D3dBlock {
    D3dBlock *next;
    D3dMemoryKind kind;
    BOOL image;
    UINT type;
    VkDeviceMemory memory;
    VkBuffer buffer;
    VkDeviceAddress address;
    BYTE *mapped;
    VkDeviceSize size;
    D3dRange *free;
    UINT free_count, free_capacity;
    /* since when nothing is in the block, 0 while something is. */
    ULONGLONG empty_since;
};

/* a range that a rename left behind. small, a frame goes through thousands. */
typedef struct D3dSpare {
  D3dBlock *block;
  UINT64 serial;
  UINT offset, size;
  /* whole-range descriptor, travels with the range. */
  UINT cbv;
} D3dSpare;

static inline D3dAllocation D3dSpareAlloc(const D3dSpare *spare)
{
  const D3dBlock *block = spare->block;

  return (D3dAllocation){
    spare->block, block->memory, block->buffer, spare->offset, spare->size,
    block->mapped + spare->offset
  };
}

/* the spares of one size, in serial order. */
struct D3dSpares {
    D3dSpares *next;
    UINT size;
    /* a ring, its capacity is a power of two. */
    UINT head, count, capacity;
    D3dSpare *list;
    /* the buffers that take from it, and those destroyed since the last trim. any thread may destroy one. */
    LONG users, gone;
};

/* swaps the buffer's range for the one left behind the longest ago. */
static inline void D3dBufferSwap(D3dDevice *device, D3dResource *r)
{
  D3dSpares *spares = r->buf.spares;
  UINT mask = spares->capacity - 1;
  D3dSpare next = spares->list[spares->head];
  D3dSpare *tail = &spares->list[(spares->head + spares->count) & mask];

  __builtin_prefetch(&spares->list[(spares->head + 4) & mask]);

  /* the old range waits for what was recorded up to now. */
  *tail = (D3dSpare){
    r->buf.alloc.block, D3D_MAX(r->last_use, device->next_serial),
    (UINT)r->buf.alloc.offset, (UINT)r->buf.alloc.size, r->buf.cbv
  };
  spares->head = (spares->head + 1) & mask;

  /* contexts rebind it, and tables that name it are stale. */
  r->buf.alloc = D3dSpareAlloc(&next);
  r->buf.buffer = r->buf.alloc.buffer;
  r->buf.offset = r->buf.alloc.offset;
  r->buf.mapped = r->buf.alloc.mapped;
  r->buf.cbv = next.cbv;
  r->buf.version++;
  if (r->buf.in_table)
    __atomic_store_n(&device->table_moves, device->table_moves + 1,
                     __ATOMIC_RELAXED);
}

/* a discard that finds a range the gpu is done with, for the immediate context. */
static inline BOOL D3dBufferDiscard(D3dDevice *device, D3dResource *r)
{
  const D3dSpares *spares = r->buf.spares;
  if (!spares || !spares->count ||
      spares->list[spares->head].serial > device->completed)
    return FALSE;
  if (r->last_use > device->completed)
    D3dBufferSwap(device, r);
  return TRUE;
}

/* for CheckFormatSupport. */
UINT D3dFormatSupport(D3dDevice *device, DXGI_FORMAT format, UINT *support2);
VkImageUsageFlags D3dImageUsage(UINT bind, UINT misc, D3D11_USAGE usage);

/* ------------------------------------------------------------------ the context */

typedef struct D3dStageState {
    D3dShader *shader;
    /* the last uploaded table matches what is bound. */
    BOOL table_valid;
    /*
     * the resource behind each table entry, and for buffers the version it
     * was read at: a renamed buffer makes the table stale.
     */
    D3dResource *table_resources[DXBC_TABLE_DWORDS];
    UINT table_versions[DXBC_TABLE_DWORDS];
    /* the submission or command list the table's resources were last marked used for. */
    UINT64 table_epoch;
    UINT table_moves;
    D3dResource *cb[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT];
    UINT cb_first[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT];
    UINT cb_count[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT];
    D3dView *srv[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT];
    /* every slot from here on is empty. */
    UINT srv_high;
    D3dSamplerState *sampler[D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT];
    /* compute unordered access views. */
    D3dView *uav[D3D11_1_UAV_SLOT_COUNT];
    D3dBindingTable table;
} D3dStageState;

struct D3dContext {
    ID3D11DeviceContext4 iface;
    ID3DUserDefinedAnnotation annotation;
    ID3D11Multithread multithread;
    ID3D11VideoContext1 video;
    D3dChild child;
    D3D11_DEVICE_CONTEXT_TYPE type;
    /* the device's one recursive lock, held by Enter and by every call while protected_ is set. */
    CRITICAL_SECTION lock;
    BOOL protected_;
    /* no call since the last draw could change what the next one needs. */
    enum { D3D_UNSETTLED, D3D_SETTLED, D3D_SETTLED_INDIRECT } settled;
    /* the buffer the last draw read its arguments from, by id. */
    UINT64 settled_from;
    VkBuffer settled_args;
    VkDeviceSize settled_base;

    VkCommandPool pool;
    D3dCommandBuffer *buffers;
    UINT buffer_count;
    D3dCommandBuffer *cmd;
    LONGLONG cmd_began; /* the counter then, on the immediate context. */
    BOOL rendering;
    /* full barrier pending, for deferred contexts and video processing. */
    BOOL pending_barrier;
    BOOL state_dirty;
    /* per-resource hazard table on the immediate context, keyed by resource id. */
#define D3D_HAZARD_SLOTS 512
#define D3D_PENDING_CLEARS 16
    struct D3dHazardEntry {
        UINT64 id;
        UINT64 serial;
        VkPipelineStageFlags2 write_stages;
        VkAccessFlags2 write_access;
        VkPipelineStageFlags2 visible_to;
        VkPipelineStageFlags2 read_stages;
        UINT write_sub;
    } hazards[D3D_HAZARD_SLOTS];
    USHORT hazard_active[D3D_HAZARD_SLOTS];
    UINT hazard_count;
    UINT hazard_write_count;
    UINT64 hazard_oldest_serial;
    /* goes up when a write is noted or the table changes otherwise. */
    UINT64 hazard_epoch;
    UINT64 hazard_serial;
    BOOL touched_shared;
    /* the inputs of draws are looked at, but for those bound since. */
    BOOL draw_hazards_clean;
    UINT vb_fresh, stages_fresh;
    BOOL ib_fresh;
    BOOL rp_dsv_store;
    /* the shader stages that had views to write in this pass. */
    VkPipelineStageFlags2 rp_uav_stages;
    BOOL rp_wrote_so;
    struct D3dPendingClear {
        D3dView *view;
        VkImageAspectFlags aspects;
        VkClearValue value;
    } pending_clears[D3D_PENDING_CLEARS];
    UINT pending_clear_count;
    /* the dynamic state set in the command buffer, so draws set only what changed. */
    struct {
        UINT discard, cull, front, polygon, bias_enable, clamp, clip, topology, restart, points, stream;
        float bias[3];
        UINT depth_test, depth_write, depth_op, stencil_test, stencil_ops[2][4], compare_mask, write_mask, reference;
        VkBool32 blend_enables[8];
        VkColorBlendEquationEXT equations[8];
        VkColorComponentFlags color_masks[8];
        UINT logic, logic_op, alpha_to_coverage, samples, sample_mask;
        float blend_constants[4];
    } dyn;
    D3dRingChunk *table_chunk;
    VkDescriptorSet table_set;
    UINT table_offsets[D3D_STAGES];
    BOOL tables_bound[2];
    BOOL heap_bound[2];
    struct {
        VkBuffer buffer;
        VkDeviceSize offset, range;
        BOOL valid;
    } pushed_cb[2][DXBC_DIRECT_CB_BINDINGS];
    /* the push data the command buffer has, the dwords known to be there, and whom it was last for. */
    UINT push[D3D_PUSH_DWORDS];
    UINT64 push_known;
    BOOL push_compute;
    BOOL compute_bound;
    /* the bound shaders, to avoid redundant binds. */
    VkShaderEXT bound_gs, bound_ps, bound_cs;
    BOOL pipeline_waiting;
    D3dPassFormats pass_formats;
    BOOL bound_dual;
    /* the stages with a shader, and those with constant buffers of their own binding. */
    UINT shader_stages, cb_stages;
    BOOL xfb_active;
    UINT render_samples;
    UINT render_color_count;
    /* its depth view's aspects and read only flags. */
    UINT render_depth;

    /* the input assembler. */
    D3dInputLayout *layout;
    D3D11_PRIMITIVE_TOPOLOGY topology;
    D3dResource *vb[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
    /* one past the last bound vertex buffer. */
    UINT vb_high;
    UINT vb_stride[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
    UINT vb_offset[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
    UINT vb_version[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
    D3dResource *ib;
    DXGI_FORMAT ib_format;
    UINT ib_offset;
    UINT ib_version;
    BOOL ia_dirty, vertex_input_dirty;

    D3dStageState stages[D3D_STAGES];
    BOOL shaders_dirty;

    /* the rasterizer and output merger. */
    D3dRasterizerState *rasterizer;
    D3dBlendState *blend;
    FLOAT blend_factor[4];
    UINT sample_mask;
    D3dDepthStencilState *depth_stencil;
    UINT stencil_ref;
    UINT viewport_count, scissor_count;
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    D3dView *rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    UINT rtv_count;
    D3dView *dsv;
    D3dView *om_uav[D3D11_1_UAV_SLOT_COUNT];
    UINT om_uav_start;
    BOOL targets_dirty, rs_dirty, om_dirty, blend_dirty, viewports_dirty;
    /* what the open pass draws to. others may be bound until the next draw. */
    D3dView *pass_rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    UINT pass_rtv_count;
    D3dView *pass_dsv;
    /* every resource bound for output, to check inputs against. */
    D3dResource *outputs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT + 1 + 2 * D3D11_1_UAV_SLOT_COUNT +
                         D3D11_SO_BUFFER_SLOT_COUNT];
    UINT output_count;
    BOOL outputs_dirty;

    /* deferred contexts: the recording's command pool, and the ring chunks and resources the command list will own. */
    VkCommandPool list_pool;
    D3dCommandBuffer list_cmd;
    D3dRingChunk **list_chunks;
    UINT list_chunk_count, list_chunk_capacity;
    D3dResource **list_resources;
    UINT list_resource_count, list_resource_capacity;
    UINT64 list_id;
    /* buffers a deferred context gave new bytes, which the list owns. */
    struct D3dListRange {
        D3dResource *resource;
        D3dRingSlice slice;
    } *list_ranges;
    UINT list_range_count, list_range_capacity;
    /* the shaders, views and samplers the commands recorded so far use. */
    D3dChild **list_held;
    UINT list_held_count, list_held_capacity;
    /* dynamic textures a deferred context mapped, written to list memory until unmapped. */
    struct {
        D3dResource *resource;
        UINT sub;
        D3dRingSlice slice;
    } list_maps[8];
    UINT list_map_count;

    /*
     * queries begun and not ended. they count in segments: one vulkan query
     * per kind at a time, since vulkan allows no more, nor any across render
     * pass instances or command buffers. a segment ends when the set of begun
     * queries changes, and counts for all of them. then the slots whose
     * results are still to copy.
     */
    D3dQuery **queries;
    UINT query_count, query_capacity;
    D3dQuerySlot segments[D3D_QUERY_KINDS];
    BOOL segment_open[D3D_QUERY_KINDS];
    D3dQuerySlot *query_copies;
    UINT query_copy_count, query_copy_capacity;

    D3dResource *so[D3D11_SO_BUFFER_SLOT_COUNT];
    UINT so_offset[D3D11_SO_BUFFER_SLOT_COUNT];
    ID3D11Predicate *predicate;
    BOOL predicate_value;
};

extern const MimeAllocator g_d3d_allocator;

/*
 * holds the device lock for the length of a call. immediate context calls take it only while multithread protection
 * is on, which costs a load and a branch when off. device calls that make objects or ask questions always take it,
 * unless the device is single threaded. put D3D_SYNC at the top of an immediate context method or D3D_DEVICE_SYNC at
 * the top of a device method: the lock is released when the scope ends, however it ends. D3D_SYNC_SETTLED is for
 * the methods that leave bindings, state and buffer ranges alone.
 */
static inline CRITICAL_SECTION *D3dSyncEnterSettled(D3dContext *context)
{
    if (!__atomic_load_n(&context->protected_, __ATOMIC_RELAXED))
        return nullptr;
    EnterCriticalSection(&context->lock);
    return &context->lock;
}

static inline CRITICAL_SECTION *D3dSyncEnter(D3dContext *context)
{
    CRITICAL_SECTION *held = D3dSyncEnterSettled(context);
    context->settled = D3D_UNSETTLED;
    return held;
}

static inline CRITICAL_SECTION *D3dDeviceSyncEnter(D3dDevice *device)
{
    if ((device->flags & D3D11_CREATE_DEVICE_SINGLETHREADED) || !device->immediate)
        return nullptr;
    EnterCriticalSection(&device->immediate->lock);
    return &device->immediate->lock;
}

static inline void D3dSyncLeave(CRITICAL_SECTION **held)
{
    if (*held)
        LeaveCriticalSection(*held);
}

#define D3D_SYNC(context) CRITICAL_SECTION *d3d_held_ __attribute__((cleanup(D3dSyncLeave))) = D3dSyncEnter(context)
#define D3D_SYNC_SETTLED(context)                                                                                      \
    CRITICAL_SECTION *d3d_held_ __attribute__((cleanup(D3dSyncLeave))) = D3dSyncEnterSettled(context)
#define D3D_DEVICE_SYNC(device)                                                                                        \
    CRITICAL_SECTION *d3d_held_ __attribute__((cleanup(D3dSyncLeave))) = D3dDeviceSyncEnter(device)

HRESULT D3dCreateContext(D3dDevice *device, D3D11_DEVICE_CONTEXT_TYPE type, D3dContext **out);
void D3dContextDestroy(D3dContext *context);
D3dContext *D3dContextFrom(ID3D11DeviceContext *iface);
/* the immediate context's ID3D11Multithread, if any. its state is the device's. */
void *D3dMultithreadInterface(D3dContext *context);
BOOL D3dSetProtected(D3dContext *context, BOOL protect);
/* records into the context's command buffer, ending rendering for transfers. */
VkCommandBuffer D3dContextCommands(D3dContext *context, BOOL transfer);
/* for transfers between buffers, which leave outstanding clears for the next pass. */
VkCommandBuffer D3dContextBufferCommands(D3dContext *context);
void D3dContextFlush(D3dContext *context);
void D3dContextUnbindResource(D3dContext *context, D3dResource *resource);
UINT64 D3dContextSubmit(D3dContext *context,
                        const VkSemaphoreSubmitInfo *signal);
void D3dContextUseList(D3dContext *context, D3dResource *resource);
/* marks the resource used by the recording: a serial on the immediate context. */
static inline void D3dContextUse(D3dContext *context, D3dResource *resource)
{
    if (!resource)
        return;
    if (context->type == D3D11_DEVICE_CONTEXT_IMMEDIATE)
        resource->last_use = context->child.device->next_serial;
    else
        D3dContextUseList(context, resource);
}
BOOL D3dContextRingAlloc(D3dContext *context, VkDeviceSize size, VkDeviceSize align, D3dRingSlice *out);
/* for a program's bytes. drawing says that draws come before and after. */
BOOL D3dContextUploadAlloc(D3dContext *context, VkDeviceSize size,
                           VkDeviceSize align, BOOL drawing,
                           D3dRingSlice *out);
const D3dRingSlice *D3dContextListRange(const D3dContext *context, const D3dResource *resource);
const D3dRingSlice *D3dContextListDiscard(D3dContext *context, D3dResource *resource);
/* the vulkan range of a buffer as the commands being recorded see it. */
void D3dContextBufferRange(const D3dContext *context, const D3dResource *resource, VkBuffer *buffer,
                           VkDeviceSize *offset);
void D3dBarrier(VkCommandBuffer cmd, D3dDevice *device);
void D3dBarrierScoped(VkCommandBuffer cmd, D3dDevice *device, VkPipelineStageFlags2 src_stage,
                      VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access);
void D3dContextFlushClears(D3dContext *context);
void D3dContextSyncTransfer(D3dContext *context, VkCommandBuffer cmd, D3dResource *src, D3dResource *dst,
                            UINT dst_sub, VkPipelineStageFlags2 stage);
void D3dContextMarkTransfer(D3dContext *context, D3dResource *src, D3dResource *dst, UINT dst_sub,
                            VkPipelineStageFlags2 stage);
void D3dContextEndRendering(D3dContext *context);
BOOL D3dContextQueueClear(D3dContext *context, D3dView *view, VkImageAspectFlags aspects, const VkClearValue *value);

/* states.c, shader.c, query.c: creation. */
HRESULT D3dCreateBlendState(D3dDevice *device, const D3D11_BLEND_DESC1 *desc, D3dBlendState **out);
HRESULT D3dCreateRasterizerState(D3dDevice *device, const D3D11_RASTERIZER_DESC2 *desc, D3dRasterizerState **out);
HRESULT D3dCreateDepthStencilState(D3dDevice *device, const D3D11_DEPTH_STENCIL_DESC *desc,
                                   D3dDepthStencilState **out);
HRESULT D3dCreateSamplerState(D3dDevice *device, const D3D11_SAMPLER_DESC *desc, D3dSamplerState **out);
HRESULT D3dCreateInputLayout(D3dDevice *device, const D3D11_INPUT_ELEMENT_DESC *elements, UINT count,
                             const void *bytecode, SIZE_T length, D3dInputLayout **out);
HRESULT D3dCreateShader(D3dDevice *device, D3dStage stage, const void *bytecode, SIZE_T length,
                        const D3D11_SO_DECLARATION_ENTRY *so, UINT so_count, const UINT *strides,
                        UINT stride_count, UINT rasterized_stream, D3dShader **out);
HRESULT D3dCreateQuery(D3dDevice *device, const D3D11_QUERY_DESC1 *desc, D3dQuery **out);
HRESULT D3dCreateView(D3dDevice *device, D3dViewKind kind, ID3D11Resource *resource, const void *desc,
                      UINT swizzle, D3dView **out);
void D3dCtxClearDepthStencilRects(D3dContext *c, ID3D11DepthStencilView *iface, UINT flags, FLOAT depth,
                                  UINT8 stencil, const D3D11_RECT *rects, UINT count);
void D3dCtxBlit(D3dContext *c, ID3D11Resource *dst, UINT dst_sub, const RECT *dst_rect, ID3D11Resource *src,
                UINT src_sub, const RECT *src_rect, BOOL linear);
void D3dCtxCopyResource(D3dContext *c, ID3D11Resource *dst, ID3D11Resource *src);
D3dBlendState *D3dBlendFrom(ID3D11BlendState *iface);
D3dRasterizerState *D3dRasterizerFrom(ID3D11RasterizerState *iface);
D3dDepthStencilState *D3dDepthStencilFrom(ID3D11DepthStencilState *iface);
D3dSamplerState *D3dSamplerFrom(ID3D11SamplerState *iface);
D3dInputLayout *D3dInputLayoutFrom(ID3D11InputLayout *iface);
D3dShader *D3dShaderFrom(void *iface, D3dStage stage);
D3dQuery *D3dQueryFrom(ID3D11Asynchronous *iface);
HRESULT D3dQueryGetData(D3dContext *context, D3dQuery *query, void *data, UINT size, UINT flags);
void D3dQueryBegin(D3dContext *context, D3dQuery *query);
void D3dQueryEnd(D3dContext *context, D3dQuery *query);
void D3dQueriesOpen(D3dContext *context, VkCommandBuffer cmd, BOOL drawing);
void D3dQueriesClose(D3dContext *context, VkCommandBuffer cmd);
void D3dQueriesCopy(D3dContext *context, VkCommandBuffer cmd);
void D3dQueriesRelease(D3dContext *context);
void D3dQueryPoolsDestroy(D3dDevice *device);

/*
 * d3d10_device.c and d3d10_objects.c: an object's direct3d 10 interface for an iid, or NULL. d3d10.dll and
 * d3d10_1.dll make devices with these flags to get ID3D10Device1.
 */
#define D3D_CREATE_DEVICE_D3D10 0x40000000
#define D3D_CREATE_DEVICE_D3D10_1 0x80000000
void *D3d10DeviceInterface(D3dDevice *device, REFIID riid);
void *D3d10ResourceInterface(D3dResource *resource, REFIID riid);
void *D3d10ViewInterface(D3dView *view, REFIID riid);
void *D3d10BlendInterface(D3dBlendState *state, REFIID riid);
void *D3d10RasterizerInterface(D3dRasterizerState *state, REFIID riid);
void *D3d10DepthStencilInterface(D3dDepthStencilState *state, REFIID riid);
void *D3d10SamplerInterface(D3dSamplerState *state, REFIID riid);
void *D3d10InputLayoutInterface(D3dInputLayout *layout, REFIID riid);
void *D3d10ShaderInterface(D3dShader *shader, REFIID riid);
void *D3d10AsyncInterface(D3dQuery *query, REFIID riid);

/* swapchain.c. */
HRESULT D3dCreateSwapChain(D3dDevice *device, IDXGIFactory *factory, HWND window, const DXGI_SWAP_CHAIN_DESC1 *desc,
                           const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen, IDXGISwapChain1 **out);
HRESULT D3dCreateCompositionSwapChain(D3dDevice *device, IDXGIFactory *factory, HANDLE surface,
                                     const DXGI_SWAP_CHAIN_DESC1 *desc, IDXGISwapChain1 **out);
void D3dSwapChainInternalRelease(D3dSwapChain *sc);

/* video.c: direct3d 11 video over the host's decode queue. */
void D3dVideoProbe(D3dDevice *device);
void *D3dVideoDeviceInterface(D3dDevice *device, REFIID riid);
void *D3dVideoContextInterface(D3dContext *context, REFIID riid);
void D3dVideoDeviceInit(D3dDevice *device);
void D3dVideoContextInit(D3dContext *context);
void D3dVideoDeviceDestroy(D3dDevice *device);
void D3dVideoProcessorDestroy(D3dDevice *device);
HRESULT D3dVideoCreateEnumerator(D3dDevice *device, const D3D11_VIDEO_PROCESSOR_CONTENT_DESC *desc,
                                 ID3D11VideoProcessorEnumerator **out);
HRESULT D3dVideoCreateProcessor(D3dDevice *device, ID3D11VideoProcessorEnumerator *enumerator, UINT rate_index,
                                ID3D11VideoProcessor **out);
HRESULT D3dVideoCreateInputView(D3dDevice *device, ID3D11Resource *resource, ID3D11VideoProcessorEnumerator *enumerator,
                                const D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC *desc, ID3D11VideoProcessorInputView **out);
HRESULT D3dVideoCreateOutputView(D3dDevice *device, ID3D11Resource *resource,
                                 ID3D11VideoProcessorEnumerator *enumerator,
                                 const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC *desc,
                                 ID3D11VideoProcessorOutputView **out);

/* writes to the kernel debugger log. */
void D3dLog(const char *format, ...);

/* warp.c: the device for warp on a machine without a gpu. */
HRESULT D3dCreateSoftwareDevice(UINT flags, const D3D_FEATURE_LEVEL *levels, UINT count, ID3D11Device **device,
                                D3D_FEATURE_LEVEL *level);

#endif
