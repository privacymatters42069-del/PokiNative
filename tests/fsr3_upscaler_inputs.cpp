#include <cassert>
#include <cstdint>

#include "../runtime/vk_fsr3.cpp"

static FfxFsr3UpscalerDispatchDescription dispatch;

extern "C" void rt_log(const char *, ...) {}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice) { return VK_SUCCESS; }
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *) { return nullptr; }
extern "C" size_t ffxGetScratchMemorySizeVK(VkPhysicalDevice, size_t) { return 1; }
extern "C" FfxDevice ffxGetDeviceVK(VkDeviceContext *) { return nullptr; }
extern "C" FfxErrorCode ffxGetInterfaceVK(FfxInterface *, FfxDevice, void *, size_t, size_t) { return FFX_ERROR_BACKEND_API_ERROR; }
extern "C" FfxCommandList ffxGetCommandListVK(VkCommandBuffer cmd) { return cmd; }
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
extern "C" FfxErrorCode ffxFsr3UpscalerContextCreate(FfxFsr3UpscalerContext *, const FfxFsr3UpscalerContextDescription *) { return FFX_OK; }
extern "C" FfxErrorCode ffxFsr3UpscalerContextDestroy(FfxFsr3UpscalerContext *) { return FFX_OK; }
extern "C" FfxErrorCode ffxFsr3UpscalerGetSharedResourceDescriptions(FfxFsr3UpscalerContext *, FfxFsr3UpscalerSharedResourceDescriptions *) { return FFX_OK; }
extern "C" FfxErrorCode ffxFsr3UpscalerContextDispatch(FfxFsr3UpscalerContext *, const FfxFsr3UpscalerDispatchDescription *d) {
    dispatch = *d;
    return FFX_OK;
}
extern "C" int32_t ffxFsr3UpscalerGetJitterPhaseCount(int32_t, int32_t) { return 1; }
extern "C" FfxErrorCode ffxFsr3UpscalerGetJitterOffset(float *, float *, int32_t, int32_t) { return FFX_OK; }

static VkImage image(uintptr_t n) { return reinterpret_cast<VkImage>(n); }

int main() {
    have = true;
    cur_w = cur_ow = 1280;
    cur_h = cur_oh = 720;
    VkFsr3Frame f = {};
    f.w = f.ow = 1280;
    f.h = f.oh = 720;
    f.color = image(1);
    f.depth = image(2);
    f.mv = image(3);
    f.out = image(4);
    assert(vk_fsr3_record(nullptr, nullptr, nullptr, &f));
    assert(dispatch.color.state == FFX_RESOURCE_STATE_GENERIC_READ);
    assert(dispatch.depth.state == FFX_RESOURCE_STATE_GENERIC_READ);
    assert(dispatch.motionVectors.state == FFX_RESOURCE_STATE_GENERIC_READ);
    assert(dispatch.output.state == FFX_RESOURCE_STATE_UNORDERED_ACCESS);
}
