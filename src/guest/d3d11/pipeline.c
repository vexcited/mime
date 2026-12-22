#include "d3d11_private.h"

#define BUCKETS 1024
/*
 * the gpu's compiler sees shader objects one stage at a time and fetches vertex attributes for outputs no stage
 * reads. shaders that keep drawing together are linked, with everything but the target formats left dynamic.
 */
#define DRAWS_TO_LINK 16
#define STAGES D3D_CS

extern const MimeAllocator g_d3d_allocator;

typedef struct D3dPipelineKey {
    /* twice the shader's id, and one more for the pixel shader with its second output blended. */
    UINT64 shaders[STAGES];
    D3dPassFormats formats;
} D3dPipelineKey;

typedef enum D3dPipelineState { LINK_COUNTING, LINK_QUEUED, LINK_BUILDING, LINK_READY, LINK_FAILED } D3dPipelineState;

struct D3dPipeline {
    /* in the bucket, and among the pipelines waiting for the worker. */
    D3dPipeline *next, *queued;
    /* the table's, and the worker's. */
    LONG refs;
    LONG draws;
    LONG state;
    D3dPipelineKey key;
    D3dShader *shaders[STAGES];
    D3dShaderCode *code[STAGES];
    VkPipeline pipeline;
    UINT64 before, serial;
};

static UINT hash(const D3dPipelineKey *key)
{
    _Static_assert(sizeof(*key) % sizeof(UINT64) == 0, "the key is hashed by words");
    const UINT64 *words = (const UINT64 *)key;
    UINT64 h = 0;
    for (UINT i = 0; i < sizeof(*key) / sizeof(UINT64); i++)
        h = (h ^ words[i]) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
    return (UINT)h % BUCKETS;
}

static void release(D3dDevice *device, D3dPipeline *p)
{
    if (InterlockedDecrement(&p->refs))
        return;
    D3dDefer(device, device->next_serial, D3D_GARBAGE_PIPELINE, (UINT64)p->pipeline);
    for (UINT i = 0; i < STAGES; i++)
        D3dShaderCodeRelease(p->code[i]);
    HeapFree(GetProcessHeap(), 0, p);
}

static UINT dynamic_states(const D3dDevice *device, VkDynamicState *out)
{
    static const VkDynamicState ALWAYS[] = {
        VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT,       VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT,
        VK_DYNAMIC_STATE_BLEND_CONSTANTS,           VK_DYNAMIC_STATE_LINE_WIDTH,
        VK_DYNAMIC_STATE_CULL_MODE,                 VK_DYNAMIC_STATE_FRONT_FACE,
        VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE, VK_DYNAMIC_STATE_DEPTH_BIAS,
        VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE,         VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
        VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,        VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
        VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE,  VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,
        VK_DYNAMIC_STATE_STENCIL_OP,                VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
        VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,        VK_DYNAMIC_STATE_STENCIL_REFERENCE,
        VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,        VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE,
        VK_DYNAMIC_STATE_VERTEX_INPUT_EXT,          VK_DYNAMIC_STATE_POLYGON_MODE_EXT,
        VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT,    VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT,
        VK_DYNAMIC_STATE_SAMPLE_MASK_EXT,           VK_DYNAMIC_STATE_ALPHA_TO_COVERAGE_ENABLE_EXT,
        VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT,    VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT,
        VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT,      VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE,
    };
    memcpy(out, ALWAYS, sizeof(ALWAYS));
    UINT n = RTL_NUMBER_OF(ALWAYS);
    if (device->has_depth_clip)
        out[n++] = VK_DYNAMIC_STATE_DEPTH_CLIP_ENABLE_EXT;
    if (device->has_tessellation) {
        out[n++] = VK_DYNAMIC_STATE_PATCH_CONTROL_POINTS_EXT;
        out[n++] = VK_DYNAMIC_STATE_TESSELLATION_DOMAIN_ORIGIN_EXT;
    }
    if (device->has_conservative)
        out[n++] = VK_DYNAMIC_STATE_CONSERVATIVE_RASTERIZATION_MODE_EXT;
    if (device->has_vrs)
        out[n++] = VK_DYNAMIC_STATE_FRAGMENT_SHADING_RATE_KHR;
    if (device->has_transform_feedback)
        out[n++] = VK_DYNAMIC_STATE_RASTERIZATION_STREAM_EXT;
    if (device->has_logic_op) {
        out[n++] = VK_DYNAMIC_STATE_LOGIC_OP_ENABLE_EXT;
        out[n++] = VK_DYNAMIC_STATE_LOGIC_OP_EXT;
    }
    return n;
}

static BOOL create(D3dDevice *device, D3dPipeline *p, const DxbcShaderInfo *info, UINT count)
{
    VkPipelineShaderStageCreateInfo stages[STAGES];
    VkShaderModuleCreateInfo modules[STAGES];
    VkDescriptorSetAndBindingMappingEXT mappings[STAGES][D3D_MAPPINGS_MAX];
    VkShaderDescriptorSetAndBindingMappingInfoEXT mapping[STAGES];
    const D3dHeap *heap = &device->heap;
    for (UINT i = 0, n = 0; i < STAGES; i++) {
        if (!p->code[i])
            continue;
        modules[n] = (VkShaderModuleCreateInfo){VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        modules[n].codeSize = info[i].spirv_words * 4;
        modules[n].pCode = info[i].spirv;
        if (heap->direct) {
            mapping[n] = (VkShaderDescriptorSetAndBindingMappingInfoEXT){
                VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT};
            mapping[n].mappingCount =
                D3dHeapMappings((D3dStage)i, &info[i], heap->stride, heap->sampler_stride, mappings[n]);
            mapping[n].pMappings = mappings[n];
            modules[n].pNext = &mapping[n];
        }
        stages[n] = (VkPipelineShaderStageCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &modules[n]};
        stages[n].stage = D3dStageBits[i];
        stages[n++].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vertex = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = p->code[D3D_HS] ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineTessellationStateCreateInfo tessellation = {VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO};
    tessellation.patchControlPoints = 1;
    VkPipelineViewportStateCreateInfo viewport = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth = 1.0f;
    VkPipelineRasterizationConservativeStateCreateInfoEXT conservative = {
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_CONSERVATIVE_STATE_CREATE_INFO_EXT};
    if (device->has_conservative)
        raster.pNext = &conservative;
    VkPipelineMultisampleStateCreateInfo multisample = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.maxDepthBounds = 1.0f;
    const D3dPassFormats *formats = &p->key.formats;
    VkPipelineColorBlendAttachmentState blends[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    VkPipelineColorBlendStateCreateInfo blend = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = formats->color_count;
    blend.pAttachments = blends;
    VkDynamicState states[48];
    VkPipelineDynamicStateCreateInfo dynamic = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = dynamic_states(device, states);
    dynamic.pDynamicStates = states;
    VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = formats->color_count;
    rendering.pColorAttachmentFormats = formats->colors;
    rendering.depthAttachmentFormat = formats->depth;
    rendering.stencilAttachmentFormat = formats->stencil;

    VkPipelineCreateFlags2CreateInfo flags = {VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO, &rendering};
    flags.flags = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;
    VkGraphicsPipelineCreateInfo create = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
    if (heap->direct)
        create.pNext = &flags;
    create.stageCount = count;
    create.pStages = stages;
    create.pVertexInputState = &vertex;
    create.pInputAssemblyState = &assembly;
    create.pTessellationState = p->code[D3D_HS] ? &tessellation : nullptr;
    create.pViewportState = &viewport;
    create.pRasterizationState = &raster;
    create.pMultisampleState = &multisample;
    create.pDepthStencilState = &depth;
    create.pColorBlendState = &blend;
    create.pDynamicState = &dynamic;
    create.layout = device->pipeline_layout;
    D3dVk *vk = &device->vk;
    p->before = vk->vkMxBuildSerial(vk->device);
    if (vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &create, nullptr, &p->pipeline) != VK_SUCCESS)
        return FALSE;
    p->serial = vk->vkMxBuildSerial(vk->device);
    return TRUE;
}

static void build(D3dDevice *device, D3dPipeline *p)
{
    DxbcShaderInfo info[STAGES] = {};
    UINT count = 0;
    BOOL ok = TRUE;
    for (UINT i = 0; i < STAGES && ok; i++)
        if (p->code[i]) {
            ok = !D3dShaderCompile(device, p->code[i], p->key.shaders[i] & 1, &info[i]);
            count++;
        }
    ok = ok && create(device, p, info, count);
    for (UINT i = 0; i < STAGES; i++)
        dxbc_free(&info[i], &g_d3d_allocator);
    __atomic_store_n(&p->state, ok ? LINK_BUILDING : LINK_FAILED, __ATOMIC_RELEASE);
}

static void WINAPI worker(void *instance, void *context)
{
    CallbackMayRunLong(instance);
    D3dDevice *device = context;
    AcquireSRWLockExclusive(&device->pipeline_lock);
    while (device->pipeline_first) {
        D3dPipeline *p = device->pipeline_first;
        device->pipeline_first = p->queued;
        ReleaseSRWLockExclusive(&device->pipeline_lock);
        /* without the table's reference, one of its shaders is gone. */
        if (__atomic_load_n(&p->refs, __ATOMIC_ACQUIRE) > 1)
            build(device, p);
        release(device, p);
        AcquireSRWLockExclusive(&device->pipeline_lock);
    }
    device->pipeline_worker = FALSE;
    WakeAllConditionVariable(&device->pipeline_idle);
    ReleaseSRWLockExclusive(&device->pipeline_lock);
}

static void queue(D3dDevice *device, D3dPipeline *p)
{
    AcquireSRWLockExclusive(&device->pipeline_lock);
    InterlockedIncrement(&p->refs);
    p->queued = nullptr;
    if (device->pipeline_first)
        device->pipeline_last->queued = p;
    else
        device->pipeline_first = p;
    device->pipeline_last = p;
    if (!device->pipeline_worker)
        device->pipeline_worker = TrySubmitThreadpoolCallback(worker, device, nullptr);
    ReleaseSRWLockExclusive(&device->pipeline_lock);
}

static D3dPipeline *find(D3dDevice *device, const D3dPipelineKey *key, UINT bucket)
{
    D3dPipeline *p = device->pipelines ? device->pipelines[bucket] : nullptr;
    while (p && memcmp(&p->key, key, sizeof(*key)))
        p = p->next;
    return p;
}

static BOOL list(D3dShader *shader, D3dPipeline *p)
{
    if (shader->pipeline_count == shader->pipeline_capacity) {
        UINT capacity = shader->pipeline_capacity ? shader->pipeline_capacity * 2 : 4;
        SIZE_T bytes = capacity * sizeof(*shader->pipelines);
        D3dPipeline **grown = shader->pipelines ? HeapReAlloc(GetProcessHeap(), 0, shader->pipelines, bytes)
                                                : HeapAlloc(GetProcessHeap(), 0, bytes);
        if (!grown)
            return FALSE;
        shader->pipelines = grown;
        shader->pipeline_capacity = capacity;
    }
    shader->pipelines[shader->pipeline_count++] = p;
    return TRUE;
}

static void unlist(D3dShader *shader, const D3dPipeline *p)
{
    for (UINT i = 0; i < shader->pipeline_count; i++)
        if (shader->pipelines[i] == p) {
            shader->pipelines[i] = shader->pipelines[--shader->pipeline_count];
            return;
        }
}

/* takes it out of the table and of every shader's list, under the lock. */
static void drop(D3dDevice *device, D3dPipeline *p)
{
    D3dPipeline **at = &device->pipelines[hash(&p->key)];
    while (*at && *at != p)
        at = &(*at)->next;
    if (*at)
        *at = p->next;
    for (UINT i = 0; i < STAGES; i++)
        if (p->shaders[i])
            unlist(p->shaders[i], p);
    release(device, p);
}

/* under the lock. */
static D3dPipeline *add(D3dDevice *device, const D3dPipelineKey *key, UINT bucket, D3dShader *const shaders[STAGES])
{
    if (!device->pipelines &&
        !(device->pipelines = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, BUCKETS * sizeof(*device->pipelines))))
        return nullptr;
    D3dPipeline *p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*p));
    if (!p)
        return nullptr;
    p->refs = 1;
    p->key = *key;
    p->next = device->pipelines[bucket];
    device->pipelines[bucket] = p;
    BOOL ok = TRUE;
    for (UINT i = 0; i < STAGES; i++)
        if (shaders[i]) {
            ok &= list(shaders[i], p);
            p->shaders[i] = shaders[i];
            p->code[i] = shaders[i]->code;
            InterlockedIncrement(&p->code[i]->refs);
        }
    if (ok)
        return p;
    drop(device, p);
    return nullptr;
}

VkPipeline D3dPipelineFor(D3dContext *c, BOOL dual, BOOL *waiting)
{
    D3dDevice *device = c->child.device;
    *waiting = FALSE;
    if (!device->has_pipelines)
        return VK_NULL_HANDLE;
    D3dPipelineKey key;
    D3dShader *shaders[STAGES];
    for (UINT i = 0; i < STAGES; i++) {
        shaders[i] = c->stages[i].shader;
        if (shaders[i] && !shaders[i]->code)
            return VK_NULL_HANDLE;
        key.shaders[i] = shaders[i] ? shaders[i]->id * 2 : 0;
    }
    if (dual && shaders[D3D_PS] && shaders[D3D_PS]->second_output)
        key.shaders[D3D_PS]++;
    key.formats = c->pass_formats;
    UINT bucket = hash(&key);
    AcquireSRWLockShared(&device->pipeline_lock);
    D3dPipeline *p = find(device, &key, bucket);
    ReleaseSRWLockShared(&device->pipeline_lock);
    if (!p) {
        AcquireSRWLockExclusive(&device->pipeline_lock);
        p = find(device, &key, bucket);
        if (!p)
            p = add(device, &key, bucket, shaders);
        ReleaseSRWLockExclusive(&device->pipeline_lock);
        if (!p)
            return VK_NULL_HANDLE;
    }
    /* the context holds the shaders, and they the pipeline. */
    LONG state = __atomic_load_n(&p->state, __ATOMIC_ACQUIRE);
    if (state == LINK_READY)
        return p->pipeline;
    *waiting = state != LINK_FAILED;
    if (state == LINK_COUNTING && InterlockedIncrement(&p->draws) == DRAWS_TO_LINK) {
        p->state = LINK_QUEUED;
        queue(device, p);
    }
    if (state != LINK_BUILDING)
        return VK_NULL_HANDLE;
    VkResult result = device->vk.vkMxBuildStatus(device->vk.device, p->before, p->serial);
    if (result == VK_NOT_READY)
        return VK_NULL_HANDLE;
    *waiting = FALSE;
    __atomic_store_n(&p->state, result == VK_SUCCESS ? LINK_READY : LINK_FAILED, __ATOMIC_RELEASE);
    return result == VK_SUCCESS ? p->pipeline : VK_NULL_HANDLE;
}

void D3dPipelinesForget(D3dShader *shader)
{
    D3dDevice *device = shader->child.device;
    if (shader->pipelines) {
        AcquireSRWLockExclusive(&device->pipeline_lock);
        while (shader->pipeline_count)
            drop(device, shader->pipelines[shader->pipeline_count - 1]);
        ReleaseSRWLockExclusive(&device->pipeline_lock);
        HeapFree(GetProcessHeap(), 0, shader->pipelines);
    }
}

/* the shaders are gone, and with them every pipeline but those that wait for the worker. */
void D3dPipelinesDestroy(D3dDevice *device)
{
    AcquireSRWLockExclusive(&device->pipeline_lock);
    while (device->pipeline_worker)
        SleepConditionVariableSRW(&device->pipeline_idle, &device->pipeline_lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&device->pipeline_lock);
    for (D3dPipeline *p; (p = device->pipeline_first); release(device, p))
        device->pipeline_first = p->queued;
    HeapFree(GetProcessHeap(), 0, device->pipelines);
    device->pipelines = nullptr;
}
