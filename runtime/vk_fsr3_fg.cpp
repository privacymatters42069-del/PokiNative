// AMD FSR 3.1.4 optical flow and frame interpolation for the Vulkan present path.
#include <float.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "third_party/fsr3/include/FidelityFX/host/ffx_frameinterpolation.h"
#include "third_party/fsr3/include/FidelityFX/host/ffx_opticalflow.h"
#include "third_party/fsr3/include/FidelityFX/host/backends/vk/ffx_vk.h"
#include "vk_fsr3_fg.h"

extern "C" void rt_log(const char *fmt, ...);

static void log_fsr3_fg(const char *fmt, ...) {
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

static FfxFrameInterpolationContext ctx;
static FfxOpticalflowContext optical_flow_ctx;
static FfxInterface backend;
static bool have_frame_interpolation, have_optical_flow;
static void *scratch;
static uint32_t cur_w, cur_h, cur_ow, cur_oh;
static bool failed, history_invalid;
static FfxCreateBackendContextFunc create_backend_context;
static FfxUInt32 frame_interpolation_context_id, optical_flow_context_id;
static FfxResource shared_optical_flow_vector;
static FfxResource shared_optical_flow_scd;
static FfxResource shared_dilated_depth;
static FfxResource shared_dilated_motion_vectors;
static FfxResource shared_reconstructed_prev_depth;
static uint64_t frame_id;
static uint64_t successful_dispatches, ready_outputs;

static FfxErrorCode capture_backend_context(FfxInterface *interface, FfxEffect effect,
                                             FfxEffectBindlessConfig *config, FfxUInt32 *context_id) {
    FfxErrorCode e = create_backend_context(interface, effect, config, context_id);
    if (e == FFX_OK) {
        if (effect == FFX_EFFECT_OPTICALFLOW) optical_flow_context_id = *context_id;
        else if (effect == FFX_EFFECT_FRAMEINTERPOLATION) frame_interpolation_context_id = *context_id;
        else return FFX_ERROR_INVALID_ENUM;
    }
    return e;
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

static bool create_shared_resources(void) {
    FfxOpticalflowSharedResourceDescriptions optical_flow_descriptions = {};
    FfxErrorCode e = ffxOpticalflowGetSharedResourceDescriptions(&optical_flow_ctx, &optical_flow_descriptions);
    if (e != FFX_OK) {
        log_fsr3_fg("[fsr3-fg] optical-flow resource description query failed: %d", (int)e);
        return false;
    }

    FfxFrameInterpolationSharedResourceDescriptions descriptions = {};
    e = ffxFrameInterpolationGetSharedResourceDescriptions(&ctx, &descriptions);
    if (e != FFX_OK) {
        log_fsr3_fg("[fsr3-fg] shared resource description query failed: %d", (int)e);
        return false;
    }

    struct SharedResource {
        const FfxCreateResourceDescription *description;
        FfxResource *resource;
        FfxUInt32 context_id;
        const char *name;
    };
    const SharedResource resources[] = {
        {&optical_flow_descriptions.opticalFlowVector, &shared_optical_flow_vector,
         optical_flow_context_id, "optical-flow vectors"},
        {&optical_flow_descriptions.opticalFlowSCD, &shared_optical_flow_scd,
         optical_flow_context_id, "optical-flow scene-change data"},
        {&descriptions.dilatedDepth, &shared_dilated_depth, frame_interpolation_context_id, "dilated depth"},
        {&descriptions.dilatedMotionVectors, &shared_dilated_motion_vectors,
         frame_interpolation_context_id, "dilated motion vectors"},
        {&descriptions.reconstructedPrevNearestDepth, &shared_reconstructed_prev_depth,
         frame_interpolation_context_id, "reconstructed previous nearest depth"},
    };

    for (const SharedResource &shared : resources) {
        FfxResourceInternal internal = {};
        e = backend.fpCreateResource(&backend, shared.description, shared.context_id, &internal);
        if (e != FFX_OK) {
            log_fsr3_fg("[fsr3-fg] shared resource creation failed (%s): %d", shared.name, (int)e);
            return false;
        }
        *shared.resource = backend.fpGetResource(&backend, internal);
        if (!shared.resource->resource) {
            log_fsr3_fg("[fsr3-fg] shared resource has a null Vulkan image (%s)", shared.name);
            return false;
        }
    }
    return true;
}

void vk_fsr3_fg_destroy(VkDevice dev) {
    if (have_frame_interpolation || have_optical_flow) {
        vkDeviceWaitIdle(dev);
    }
    if (have_frame_interpolation) {
        FfxErrorCode e = ffxFrameInterpolationContextDestroy(&ctx);
        if (e != FFX_OK) log_fsr3_fg("[fsr3-fg] frame-interpolation context destroy failed: %d", (int)e);
        have_frame_interpolation = false;
    }
    if (have_optical_flow) {
        FfxErrorCode e = ffxOpticalflowContextDestroy(&optical_flow_ctx);
        if (e != FFX_OK) log_fsr3_fg("[fsr3-fg] optical-flow context destroy failed: %d", (int)e);
        have_optical_flow = false;
    }
    free(scratch);
    scratch = NULL;
    memset(&backend, 0, sizeof backend);
    memset(&ctx, 0, sizeof ctx);
    memset(&optical_flow_ctx, 0, sizeof optical_flow_ctx);
    cur_w = cur_h = cur_ow = cur_oh = 0;
    frame_id = 0;
    successful_dispatches = ready_outputs = 0;
    failed = history_invalid = false;
    create_backend_context = NULL;
    frame_interpolation_context_id = optical_flow_context_id = 0;
    memset(&shared_optical_flow_vector, 0, sizeof shared_optical_flow_vector);
    memset(&shared_optical_flow_scd, 0, sizeof shared_optical_flow_scd);
    memset(&shared_dilated_depth, 0, sizeof shared_dilated_depth);
    memset(&shared_dilated_motion_vectors, 0, sizeof shared_dilated_motion_vectors);
    memset(&shared_reconstructed_prev_depth, 0, sizeof shared_reconstructed_prev_depth);
}

void vk_fsr3_fg_invalidate(void) { history_invalid = true; }

static void fail_initialization(VkDevice dev, const VkFsr3FgFrame *f) {
    vk_fsr3_fg_destroy(dev);
    cur_w = f->w, cur_h = f->h, cur_ow = f->ow, cur_oh = f->oh;
    failed = true;
}

bool vk_fsr3_fg_record(VkPhysicalDevice phys, VkDevice dev, VkCommandBuffer cmd, const VkFsr3FgFrame *f) {
    if (!f || !f->color || !f->depth || !f->mv || !f->optical_flow_color || !f->hudless || !f->out ||
        !f->w || !f->h || !f->ow || !f->oh) {
        log_fsr3_fg("[fsr3-fg] frame input is incomplete");
        history_invalid = true;
        return false;
    }
    bool sizes = f->w != cur_w || f->h != cur_h || f->ow != cur_ow || f->oh != cur_oh;
    if (failed && !sizes) return false;

    if (!have_optical_flow || !have_frame_interpolation || sizes) {
        vk_fsr3_fg_destroy(dev);
        cur_w = f->w, cur_h = f->h, cur_ow = f->ow, cur_oh = f->oh;
        failed = true;
        size_t sz = ffxGetScratchMemorySizeVK(phys, 2);
        scratch = calloc(1, sz);
        if (!scratch) {
            log_fsr3_fg("[fsr3-fg] scratch allocation failed");
            return false;
        }
        VkDeviceContext vk = {dev, phys, vkGetDeviceProcAddr};
        FfxDevice ffxDevice = ffxGetDeviceVK(&vk);
        FfxErrorCode e = ffxGetInterfaceVK(&backend, ffxDevice, scratch, sz, 2);
        if (e != FFX_OK) {
            log_fsr3_fg("[fsr3-fg] Vulkan backend interface failed: %d", (int)e);
            fail_initialization(dev, f);
            return false;
        }
        create_backend_context = backend.fpCreateBackendContext;
        if (!create_backend_context) {
            log_fsr3_fg("[fsr3-fg] Vulkan backend context callback is missing");
            fail_initialization(dev, f);
            return false;
        }
        backend.fpCreateBackendContext = capture_backend_context;

        FfxOpticalflowContextDescription optical_flow_description = {};
        optical_flow_description.resolution = {f->ow, f->oh};
        optical_flow_description.backendInterface = backend;
        e = ffxOpticalflowContextCreate(&optical_flow_ctx, &optical_flow_description);
        if (e != FFX_OK) {
            log_fsr3_fg("[fsr3-fg] optical-flow context creation failed: %d", (int)e);
            fail_initialization(dev, f);
            return false;
        }
        have_optical_flow = true;

        FfxFrameInterpolationContextDescription d = {};
        d.flags = FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INFINITE |
                  (f->depth_inv ? FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INVERTED : 0);
        d.maxRenderSize = {f->w, f->h};
        d.displaySize = {f->ow, f->oh};
        d.backBufferFormat = ffxGetSurfaceFormatVK(f->color_format);
        d.previousInterpolationSourceFormat = ffxGetSurfaceFormatVK(f->color_format);
        d.backendInterface = backend;
        e = ffxFrameInterpolationContextCreate(&ctx, &d);
        if (e != FFX_OK) {
            log_fsr3_fg("[fsr3-fg] frame-interpolation context creation failed: %d", (int)e);
            fail_initialization(dev, f);
            return false;
        }
        have_frame_interpolation = true;
        if (!create_shared_resources()) {
            fail_initialization(dev, f);
            return false;
        }
        failed = false;
        frame_id = 1;
    }

    FfxOpticalflowDispatchDescription optical_flow = {};
    optical_flow.commandList = ffxGetCommandListVK(cmd);
    // The renderer owns these inputs in GENERAL; the backend restores each registered input to its declared state.
    optical_flow.color = resource(f->optical_flow_color, f->color_format, f->ow, f->oh,
                                  VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                                  L"FSR3_FG_OpticalFlowInput", FFX_RESOURCE_STATE_GENERIC_READ);
    optical_flow.opticalFlowVector = shared_optical_flow_vector;
    optical_flow.opticalFlowSCD = shared_optical_flow_scd;
    bool reset = f->reset || frame_id == 1 || history_invalid;
    optical_flow.reset = reset;
    optical_flow.backbufferTransferFunction = FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
    optical_flow.minMaxLuminance = {0, 1};
    FfxErrorCode e = ffxOpticalflowContextDispatch(&optical_flow_ctx, &optical_flow);
    if (e != FFX_OK) {
        log_fsr3_fg("[fsr3-fg] optical-flow dispatch failed: %d", (int)e);
        failed = true;
        return false;
    }

    FfxFrameInterpolationPrepareDescription prepare = {};
    prepare.commandList = ffxGetCommandListVK(cmd);
    prepare.renderSize = {f->w, f->h};
    prepare.jitterOffset = {f->jx, f->jy};
    prepare.motionVectorScale = {1, 1};
    prepare.frameTimeDelta = f->dt_ms;
    prepare.cameraNear = f->near_z;
    prepare.cameraFar = f->far_z > f->near_z ? f->far_z : FLT_MAX;
    prepare.viewSpaceToMetersFactor = 1;
    prepare.cameraFovAngleVertical = f->fov_y;
    prepare.depth = resource(f->depth, f->depth_format, f->w, f->h,
                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                             L"FSR3_FG_InputDepth", FFX_RESOURCE_STATE_GENERIC_READ);
    prepare.motionVectors = resource(f->mv, VK_FORMAT_R16G16_SFLOAT, f->w, f->h,
                                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                                     L"FSR3_FG_InputMotionVectors", FFX_RESOURCE_STATE_GENERIC_READ);
    bool output_ready = frame_id > 1 && !reset;
    prepare.frameID = frame_id++;
    prepare.dilatedDepth = shared_dilated_depth;
    prepare.dilatedMotionVectors = shared_dilated_motion_vectors;
    prepare.reconstructedPrevDepth = shared_reconstructed_prev_depth;
    memcpy(prepare.cameraPosition, f->camera_position, sizeof prepare.cameraPosition);
    memcpy(prepare.cameraUp, f->camera_up, sizeof prepare.cameraUp);
    memcpy(prepare.cameraRight, f->camera_right, sizeof prepare.cameraRight);
    memcpy(prepare.cameraForward, f->camera_forward, sizeof prepare.cameraForward);

    e = ffxFrameInterpolationPrepare(&ctx, &prepare);
    if (e != FFX_OK) {
        log_fsr3_fg("[fsr3-fg] prepare failed: %d", (int)e);
        failed = true;
        return false;
    }

    FfxFrameInterpolationDispatchDescription dispatch = {};
    dispatch.commandList = ffxGetCommandListVK(cmd);
    dispatch.displaySize = {f->ow, f->oh};
    dispatch.renderSize = {f->w, f->h};
    dispatch.currentBackBuffer = resource(f->color, f->color_format, f->ow, f->oh,
                                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                          L"FSR3_FG_CurrentBackBuffer", FFX_RESOURCE_STATE_GENERIC_READ);
    dispatch.currentBackBuffer_HUDLess = resource(f->hudless, f->color_format, f->ow, f->oh,
                                                   VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                                                   L"FSR3_FG_HUDLessBackBuffer", FFX_RESOURCE_STATE_GENERIC_READ);
    dispatch.output = resource(f->out, f->out_format, f->ow, f->oh,
                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                               L"FSR3_FG_Output", FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dispatch.interpolationRect.left = 0;
    dispatch.interpolationRect.top = 0;
    dispatch.interpolationRect.width = (int32_t)f->ow;
    dispatch.interpolationRect.height = (int32_t)f->oh;
    dispatch.opticalFlowVector = shared_optical_flow_vector;
    dispatch.opticalFlowSceneChangeDetection = shared_optical_flow_scd;
    dispatch.opticalFlowBufferSize = {shared_optical_flow_vector.description.width,
                                      shared_optical_flow_vector.description.height};
    dispatch.opticalFlowScale = {1.0f / (float)f->ow, 1.0f / (float)f->oh};
    dispatch.opticalFlowBlockSize = 8;
    dispatch.cameraNear = f->near_z;
    dispatch.cameraFar = f->far_z > f->near_z ? f->far_z : FLT_MAX;
    dispatch.viewSpaceToMetersFactor = 1;
    dispatch.cameraFovAngleVertical = f->fov_y;
    dispatch.frameTimeDelta = f->dt_ms;
    dispatch.reset = reset;
    dispatch.backBufferTransferFunction = f->color_linear ? FFX_BACKBUFFER_TRANSFER_FUNCTION_SCRGB
                                                         : FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
    dispatch.minMaxLuminance[0] = 0;
    dispatch.minMaxLuminance[1] = f->color_linear ? 80.0f : 1.0f;
    dispatch.frameID = prepare.frameID;
    dispatch.dilatedDepth = shared_dilated_depth;
    dispatch.dilatedMotionVectors = shared_dilated_motion_vectors;
    dispatch.reconstructedPrevDepth = shared_reconstructed_prev_depth;

    e = ffxFrameInterpolationDispatch(&ctx, &dispatch);
    if (e != FFX_OK) {
        log_fsr3_fg("[fsr3-fg] dispatch failed: %d", (int)e);
        failed = true;
        return false;
    }
    history_invalid = false;
    successful_dispatches++;
    if (output_ready) ready_outputs++;
    if (successful_dispatches == 1 || successful_dispatches % 120 == 0)
        log_fsr3_fg("[fsr3-fg] successful dispatches: %llu; outputs ready: %llu",
                    (unsigned long long)successful_dispatches, (unsigned long long)ready_outputs);
    return output_ready;
}
