// AMD FSR 3.1.4 frame interpolation for the Vulkan backend.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    VkImage color, depth, mv, optical_flow_color, hudless, out;
    VkFormat color_format, depth_format, out_format;
    uint32_t w, h, ow, oh;
    float jx, jy, dt_ms, near_z, far_z, fov_y;
    float camera_position[3], camera_up[3], camera_right[3], camera_forward[3];
    bool reset, depth_inv, color_linear;
} VkFsr3FgFrame;

bool vk_fsr3_fg_record(VkPhysicalDevice phys, VkDevice dev, VkCommandBuffer cmd, const VkFsr3FgFrame *f);
void vk_fsr3_fg_invalidate(void);
void vk_fsr3_fg_destroy(VkDevice dev);

#ifdef __cplusplus
}
#endif
