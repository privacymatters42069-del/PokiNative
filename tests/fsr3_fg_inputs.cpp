#include <cassert>
#include <cstdint>

#include "../runtime/vk_fsr3_fg.cpp"

static FfxOpticalflowDispatchDescription optical;
static FfxFrameInterpolationPrepareDescription preparation;
static FfxFrameInterpolationDispatchDescription interpolation;
static int optical_calls;

extern "C" void rt_log(const char *, ...) {}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice) { return VK_SUCCESS; }
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *) { return nullptr; }

extern "C" size_t ffxGetScratchMemorySizeVK(VkPhysicalDevice, size_t) { return 1; }
extern "C" FfxDevice ffxGetDeviceVK(VkDeviceContext *) { return nullptr; }
extern "C" FfxErrorCode ffxGetInterfaceVK(FfxInterface *, FfxDevice, void *, size_t, size_t) { return FFX_ERROR_BACKEND_API_ERROR; }
extern "C" FfxCommandList ffxGetCommandListVK(VkCommandBuffer cmd) { return cmd; }
extern "C" FfxSurfaceFormat ffxGetSurfaceFormatVK(VkFormat) { return FFX_SURFACE_FORMAT_R8G8B8A8_UNORM; }
extern "C" FfxResourceDescription ffxGetImageResourceDescriptionVK(VkImage, VkImageCreateInfo ci, FfxResourceUsage) {
    FfxResourceDescription d = {};
    d.width = ci.extent.width;
    d.height = ci.extent.height;
    return d;
}
extern "C" FfxResource ffxGetResourceVK(void *image, FfxResourceDescription d, const wchar_t *, FfxResourceStates state) {
    FfxResource r = {};
    r.resource = image;
    r.description = d;
    r.state = state;
    return r;
}
extern "C" FfxErrorCode ffxOpticalflowContextCreate(FfxOpticalflowContext *, FfxOpticalflowContextDescription *) { return FFX_OK; }
extern "C" FfxErrorCode ffxOpticalflowContextDestroy(FfxOpticalflowContext *) { return FFX_OK; }
extern "C" FfxErrorCode ffxOpticalflowGetSharedResourceDescriptions(FfxOpticalflowContext *, FfxOpticalflowSharedResourceDescriptions *) { return FFX_OK; }
extern "C" FfxErrorCode ffxOpticalflowContextDispatch(FfxOpticalflowContext *, const FfxOpticalflowDispatchDescription *d) {
    optical = *d;
    optical_calls++;
    return FFX_OK;
}
extern "C" FfxErrorCode ffxFrameInterpolationContextCreate(FfxFrameInterpolationContext *, FfxFrameInterpolationContextDescription *) { return FFX_OK; }
extern "C" FfxErrorCode ffxFrameInterpolationContextDestroy(FfxFrameInterpolationContext *) { return FFX_OK; }
extern "C" FfxErrorCode ffxFrameInterpolationGetSharedResourceDescriptions(FfxFrameInterpolationContext *, FfxFrameInterpolationSharedResourceDescriptions *) { return FFX_OK; }
extern "C" FfxErrorCode ffxFrameInterpolationPrepare(FfxFrameInterpolationContext *, const FfxFrameInterpolationPrepareDescription *d) {
    preparation = *d;
    return FFX_OK;
}
extern "C" FfxErrorCode ffxFrameInterpolationDispatch(FfxFrameInterpolationContext *, const FfxFrameInterpolationDispatchDescription *d) {
    interpolation = *d;
    return FFX_OK;
}

static VkImage image(uintptr_t n) { return reinterpret_cast<VkImage>(n); }

int main() {
    have_optical_flow = have_frame_interpolation = true;
    cur_w = cur_ow = 1280;
    cur_h = cur_oh = 720;
    frame_id = 2;

    VkFsr3FgFrame f = {};
    f.w = f.ow = 1280;
    f.h = f.oh = 720;
    f.color = image(1);
    f.hudless = image(2);
    f.optical_flow_color = image(3);
    f.depth = image(4);
    f.mv = image(5);
    f.out = image(6);
    f.color_linear = true;
    assert(vk_fsr3_fg_record(nullptr, nullptr, nullptr, &f));
    assert(optical.color.resource == reinterpret_cast<void *>(f.optical_flow_color));
    assert(optical.color.state == FFX_RESOURCE_STATE_GENERIC_READ);
    assert(optical.backbufferTransferFunction == FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB);
    assert(preparation.depth.state == FFX_RESOURCE_STATE_GENERIC_READ);
    assert(preparation.motionVectors.state == FFX_RESOURCE_STATE_GENERIC_READ);
    assert(interpolation.currentBackBuffer.resource == reinterpret_cast<void *>(f.color));
    assert(interpolation.currentBackBuffer_HUDLess.resource == reinterpret_cast<void *>(f.hudless));
    assert(interpolation.currentBackBuffer.state == FFX_RESOURCE_STATE_GENERIC_READ);
    assert(interpolation.currentBackBuffer_HUDLess.state == FFX_RESOURCE_STATE_GENERIC_READ);
    assert(interpolation.backBufferTransferFunction == FFX_BACKBUFFER_TRANSFER_FUNCTION_SCRGB);
    assert(interpolation.minMaxLuminance[0] == 0 && interpolation.minMaxLuminance[1] == 80);

    f.color_linear = false;
    assert(vk_fsr3_fg_record(nullptr, nullptr, nullptr, &f));
    assert(interpolation.backBufferTransferFunction == FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB);
    assert(interpolation.minMaxLuminance[1] == 1);

    vk_fsr3_fg_invalidate();
    assert(!vk_fsr3_fg_record(nullptr, nullptr, nullptr, &f));
    assert(optical.reset && interpolation.reset);
    assert(vk_fsr3_fg_record(nullptr, nullptr, nullptr, &f));
    assert(!optical.reset && !interpolation.reset);

    f.optical_flow_color = VK_NULL_HANDLE;
    assert(!vk_fsr3_fg_record(nullptr, nullptr, nullptr, &f));
    assert(optical_calls == 4);
    f.optical_flow_color = image(3);
    assert(!vk_fsr3_fg_record(nullptr, nullptr, nullptr, &f));
    assert(optical.reset && interpolation.reset);
}
