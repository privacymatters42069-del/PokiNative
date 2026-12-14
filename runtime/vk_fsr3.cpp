// AMD FSR 3.1.4's source-based Vulkan upscaler, using the scene inputs and motion vectors built by vk_taa.c.
#include <float.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "third_party/fsr3/include/FidelityFX/host/ffx_fsr3upscaler.h"
#include "third_party/fsr3/include/FidelityFX/host/backends/vk/ffx_vk.h"
#include "vk_fsr3.h"

extern "C" void rt_log(const char *fmt, ...);

static void LOG(const char *fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t end = (size_t)n < sizeof b ? (size_t)n : sizeof b - 1;
        while (end && (b[end - 1] == '\n' || b[end - 1] == '\r')) b[--end] = 0;
        rt_log("%s", b);
    }
}

static FfxFsr3UpscalerContext ctx;
static FfxInterface backend;
static bool have;
static void *scratch;
static uint32_t cur_w, cur_h, cur_ow, cur_oh;
static bool failed;
static bool trace_context_creation;
static FfxCreateBackendContextFunc create_backend_context;
static FfxGetDeviceCapabilitiesFunc get_device_capabilities;
static FfxCreateResourceFunc create_resource;
static FfxCreatePipelineFunc create_pipeline;
static FfxUInt32 backend_context_id;
static FfxResource shared_dilated_depth;
static FfxResource shared_dilated_motion_vectors;
static FfxResource shared_reconstructed_prev_nearest_depth;

static void narrow_name(char *out, size_t cap, const wchar_t *in) {
    size_t i = 0;
    for (; in && in[i] && i + 1 < cap; i++)
        out[i] = in[i] >= 32 && in[i] <= 126 ? (char)in[i] : '?';
    if (cap) out[i] = 0;
}

static FfxErrorCode trace_create_backend_context(FfxInterface *interface, FfxEffect effect,
                                                  FfxEffectBindlessConfig *config, FfxUInt32 *context_id) {
    if (trace_context_creation) LOG("[fsr3] backend context create begin\n");
    FfxErrorCode e = create_backend_context(interface, effect, config, context_id);
    if (e == FFX_OK)
        backend_context_id = *context_id;
    if (trace_context_creation) LOG("[fsr3] backend context create returned: %d\n", (int)e);
    return e;
}

static FfxErrorCode trace_get_device_capabilities(FfxInterface *interface, FfxDeviceCapabilities *caps) {
    if (trace_context_creation) LOG("[fsr3] device capabilities query begin\n");
    FfxErrorCode e = get_device_capabilities(interface, caps);
    if (trace_context_creation) {
        LOG("[fsr3] device capabilities query returned: %d (fp16 %d, wave %u-%u)\n", (int)e,
            e == FFX_OK && caps->fp16Supported, e == FFX_OK ? caps->waveLaneCountMin : 0,
            e == FFX_OK ? caps->waveLaneCountMax : 0);
    }
    return e;
}

static FfxErrorCode trace_create_resource(FfxInterface *interface,
                                           const FfxCreateResourceDescription *description,
                                           FfxUInt32 context_id, FfxResourceInternal *resource_out) {
    char name[128];
    narrow_name(name, sizeof name, description ? description->name : NULL);
    if (trace_context_creation) LOG("[fsr3] resource create begin: %s\n", name);
    FfxErrorCode e = create_resource(interface, description, context_id, resource_out);
    if (trace_context_creation) LOG("[fsr3] resource create returned: %s (%d)\n", name, (int)e);
    return e;
}

static FfxErrorCode trace_create_pipeline(FfxInterface *interface, FfxEffect effect, FfxPass pass,
                                           uint32_t permutation, const FfxPipelineDescription *description,
                                           FfxUInt32 context_id, FfxPipelineState *pipeline_out) {
    char name[64];
    narrow_name(name, sizeof name, description ? description->name : NULL);
    if (trace_context_creation)
        LOG("[fsr3] pipeline create begin: %s (pass %u, permutation %#x)\n", name, (unsigned)pass, permutation);
    FfxErrorCode e = create_pipeline(interface, effect, pass, permutation, description, context_id, pipeline_out);
    if (trace_context_creation) LOG("[fsr3] pipeline create returned: %s (%d)\n", name, (int)e);
    return e;
}

static bool trace_backend_callbacks(void) {
    create_backend_context = backend.fpCreateBackendContext;
    get_device_capabilities = backend.fpGetDeviceCapabilities;
    create_resource = backend.fpCreateResource;
    create_pipeline = backend.fpCreatePipeline;
    if (!create_backend_context || !get_device_capabilities || !create_resource || !create_pipeline ||
        !backend.fpGetResource) {
        LOG("[fsr3] Vulkan backend interface is missing a context, capabilities, resource, or pipeline callback\n");
        return false;
    }
    backend.fpCreateBackendContext = trace_create_backend_context;
    backend.fpGetDeviceCapabilities = trace_get_device_capabilities;
    backend.fpCreateResource = trace_create_resource;
    backend.fpCreatePipeline = trace_create_pipeline;
    return true;
}

static bool create_shared_resources(void) {
    FfxFsr3UpscalerSharedResourceDescriptions descriptions = {};
    FfxErrorCode e = ffxFsr3UpscalerGetSharedResourceDescriptions(&ctx, &descriptions);
    if (e != FFX_OK) {
        LOG("[fsr3] shared resource description query failed: %d\n", (int)e);
        return false;
    }

    struct SharedResource {
        const FfxCreateResourceDescription *description;
        FfxResource *resource;
        const char *name;
    };
    const SharedResource resources[] = {
        {&descriptions.dilatedDepth, &shared_dilated_depth, "dilated depth"},
        {&descriptions.dilatedMotionVectors, &shared_dilated_motion_vectors, "dilated motion vectors"},
        {&descriptions.reconstructedPrevNearestDepth, &shared_reconstructed_prev_nearest_depth,
         "reconstructed previous nearest depth"},
    };

    for (const SharedResource &shared : resources) {
        FfxResourceInternal internal = {};
        e = backend.fpCreateResource(&backend, shared.description, backend_context_id, &internal);
        if (e != FFX_OK) {
            LOG("[fsr3] shared resource creation failed (%s): %d\n", shared.name, (int)e);
            return false;
        }

        *shared.resource = backend.fpGetResource(&backend, internal);
        if (!shared.resource->resource) {
            LOG("[fsr3] shared resource has a null Vulkan image (%s)\n", shared.name);
            return false;
        }
        LOG("[fsr3] shared resource ready: %s\n", shared.name);
    }

    return true;
}

void vk_fsr3_version(char *buf, size_t cap) {
    if (buf && cap) snprintf(buf, cap, "%d.%d.%d",
                             FFX_FSR3UPSCALER_VERSION_MAJOR, FFX_FSR3UPSCALER_VERSION_MINOR,
                             FFX_FSR3UPSCALER_VERSION_PATCH);
}

static void message(FfxMsgType type, const wchar_t *m) {
    char b[512];
    size_t i = 0;
    for (; m && m[i] && i < sizeof b - 1; i++) b[i] = (char)m[i];
    b[i] = 0;
    static int n;
    if (n++ < 50)
        LOG("[fsr3] %s: %s\n", type == FFX_MESSAGE_TYPE_ERROR ? "error" : "warning", b);
}

static FfxResource resource(VkImage image, VkFormat format, uint32_t w, uint32_t h,
                            VkImageUsageFlags usage, const wchar_t *name, FfxResourceStates state) {
    VkImageCreateInfo ci = {};
    ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {w, h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    FfxResourceDescription desc = ffxGetImageResourceDescriptionVK(image, ci);
    return ffxGetResourceVK(reinterpret_cast<void *>(image), desc, name, state);
}

void vk_fsr3_destroy(VkDevice dev) {
    if (have) {
        vkDeviceWaitIdle(dev);
        FfxErrorCode e = ffxFsr3UpscalerContextDestroy(&ctx);
        if (e != FFX_OK) LOG("[fsr3] context destroy failed: %d\n", (int)e);
        have = false;
    }
    free(scratch);
    scratch = NULL;
    memset(&backend, 0, sizeof backend);
    cur_w = cur_h = cur_ow = cur_oh = 0;
    failed = false;
    backend_context_id = 0;
    memset(&shared_dilated_depth, 0, sizeof(shared_dilated_depth));
    memset(&shared_dilated_motion_vectors, 0, sizeof(shared_dilated_motion_vectors));
    memset(&shared_reconstructed_prev_nearest_depth, 0, sizeof(shared_reconstructed_prev_nearest_depth));
}

void vk_fsr3_jitter(uint32_t index, uint32_t render_w, uint32_t out_w, float *jx, float *jy) {
    int32_t phases = ffxFsr3UpscalerGetJitterPhaseCount((int32_t)render_w, (int32_t)out_w);
    if (phases < 1) phases = 1;
    *jx = *jy = 0;
    FfxErrorCode e = ffxFsr3UpscalerGetJitterOffset(jx, jy, (int32_t)(index % (uint32_t)phases), phases);
    if (e != FFX_OK) LOG("[fsr3] jitter calculation failed: %d\n", (int)e);
}

bool vk_fsr3_record(VkPhysicalDevice phys, VkDevice dev, VkCommandBuffer cmd, const VkFsr3Frame *f) {
    static unsigned trace_calls;
    unsigned trace_call = trace_calls < 8 ? ++trace_calls : 9;
    bool trace = trace_call <= 8;
    if (trace) LOG("[fsr3] resolve %u enter: %ux%u -> %ux%u\n", trace_call, f->w, f->h, f->ow, f->oh);
    bool sizes = f->w != cur_w || f->h != cur_h || f->ow != cur_ow || f->oh != cur_oh;
    if (failed && !sizes) {
        if (trace) LOG("[fsr3] resolve %u skipped: context setup previously failed\n", trace_call);
        return false;
    }
    if (!have || sizes) {
        if (trace) LOG("[fsr3] resolve %u context reset begin\n", trace_call);
        vk_fsr3_destroy(dev);
        cur_w = f->w, cur_h = f->h, cur_ow = f->ow, cur_oh = f->oh;
        failed = true;
        if (trace) LOG("[fsr3] resolve %u scratch size query begin\n", trace_call);
        size_t sz = ffxGetScratchMemorySizeVK(phys, 1);
        if (trace) LOG("[fsr3] resolve %u scratch size: %zu\n", trace_call, sz);
        scratch = calloc(1, sz);
        VkDeviceContext vk = {dev, phys, vkGetDeviceProcAddr};
        if (trace) LOG("[fsr3] resolve %u device handle query begin\n", trace_call);
        FfxDevice ffxDevice = ffxGetDeviceVK(&vk);
        if (trace) LOG("[fsr3] resolve %u device handle ready\n", trace_call);
        if (!scratch) {
            LOG("[fsr3] no Vulkan backend interface\n");
            return false;
        }
        if (trace) LOG("[fsr3] resolve %u backend interface query begin\n", trace_call);
        FfxErrorCode interface_result = ffxGetInterfaceVK(&backend, ffxDevice, scratch, sz, 1);
        if (trace) LOG("[fsr3] resolve %u backend interface returned: %d\n", trace_call, (int)interface_result);
        if (interface_result != FFX_OK) {
            LOG("[fsr3] no Vulkan backend interface\n");
            return false;
        }
        if (!trace_backend_callbacks()) return false;
        FfxFsr3UpscalerContextDescription d = {};
        d.flags = (f->depth_inv ? FFX_FSR3UPSCALER_ENABLE_DEPTH_INVERTED : 0) |
                  FFX_FSR3UPSCALER_ENABLE_DEPTH_INFINITE;
        d.maxRenderSize = {f->w, f->h};
        d.maxUpscaleSize = {f->ow, f->oh};
        d.fpMessage = message;
        d.backendInterface = backend;
        if (trace) LOG("[fsr3] resolve %u context creation begin\n", trace_call);
        trace_context_creation = trace;
        FfxErrorCode e = ffxFsr3UpscalerContextCreate(&ctx, &d);
        trace_context_creation = false;
        if (trace) LOG("[fsr3] resolve %u context creation returned: %d\n", trace_call, (int)e);
        if (e != FFX_OK) {
            LOG("[fsr3] context creation failed: %d\n", (int)e);
            return false;
        }
        have = true;
        if (!create_shared_resources()) {
            vk_fsr3_destroy(dev);
            cur_w = f->w, cur_h = f->h, cur_ow = f->ow, cur_oh = f->oh;
            failed = true;
            return false;
        }
        failed = false;
        LOG("[fsr3] context %ux%u -> %ux%u (FSR %d.%d.%d)\n", f->w, f->h, f->ow, f->oh,
            FFX_FSR3UPSCALER_VERSION_MAJOR, FFX_FSR3UPSCALER_VERSION_MINOR,
            FFX_FSR3UPSCALER_VERSION_PATCH);
    }

    if (trace) LOG("[fsr3] resolve %u resource setup begin\n", trace_call);
    FfxFsr3UpscalerDispatchDescription d = {};
    d.commandList = ffxGetCommandListVK(cmd);
    // The renderer owns these inputs in GENERAL; the backend restores each registered input to its declared state.
    d.color = resource(f->color, f->color_format, f->w, f->h,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, L"FSR3_InputColor",
                       FFX_RESOURCE_STATE_GENERIC_READ);
    d.depth = resource(f->depth, f->depth_format, f->w, f->h,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, L"FSR3_InputDepth",
                       FFX_RESOURCE_STATE_GENERIC_READ);
    d.motionVectors = resource(f->mv, VK_FORMAT_R16G16_SFLOAT, f->w, f->h,
                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, L"FSR3_InputMotionVectors",
                               FFX_RESOURCE_STATE_GENERIC_READ);
    d.output = resource(f->out, f->out_format, f->ow, f->oh,
                        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, L"FSR3_OutputUpscaledColor",
                        FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    d.dilatedDepth = shared_dilated_depth;
    d.dilatedMotionVectors = shared_dilated_motion_vectors;
    d.reconstructedPrevNearestDepth = shared_reconstructed_prev_nearest_depth;
    d.jitterOffset = {f->jx, f->jy};
    d.motionVectorScale = {1, 1};
    d.renderSize = {f->w, f->h};
    d.upscaleSize = {f->ow, f->oh};
    d.enableSharpening = f->sharpness > 0;
    d.sharpness = f->sharpness;
    d.frameTimeDelta = f->dt_ms;
    d.preExposure = 1;
    d.reset = f->reset;
    d.cameraNear = f->near_z;
    d.cameraFar = FLT_MAX;
    d.cameraFovAngleVertical = f->fov_y;
    d.viewSpaceToMetersFactor = 1;
    if (trace) LOG("[fsr3] resolve %u resource setup complete; dispatch begin\n", trace_call);
    FfxErrorCode e = ffxFsr3UpscalerContextDispatch(&ctx, &d);
    if (trace) LOG("[fsr3] resolve %u dispatch returned: %d\n", trace_call, (int)e);
    if (e != FFX_OK) {
        static int n;
        if (n++ < 10) LOG("[fsr3] dispatch failed: %d\n", (int)e);
        return false;
    }
    if (trace) LOG("[fsr3] resolve %u complete\n", trace_call);
    return true;
}
