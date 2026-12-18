// PokiNative temporal reconstruction with NVIDIA DLAA/DLSS or AMD FSR 2/3 (vk_taa.c).
#pragma once
#include <stdint.h>

#include "vk_exec.h"
#include "vk.h"
#include "vk_fsr3_fg.h"

int vk_taa_on(void);                    // a selected temporal backend is available
// A G-buffer draw (4+ colour targets, depth): the scene camera this frame (c5 +0 and the projection at c5 +0x80, both
// as columns; vk_exec_draw.c reads them) and the scene depth target. The first one of a frame counts.
int vk_taa_need_scene(void);            // 1 while this frame has no camera yet
void vk_taa_note_scene(const VkExec *ex, const float vp[16], const float proj[16]);
// record_fixed: the jitter for a viewport of a scene pass (the scene depth bound), in pixels
void vk_taa_viewport(const VkExec *ex, float *x, float *y);
// After a draw was recorded with fragment shader fs (its first 4 input id bytes): the tone mapping draw resolves
void vk_taa_after_draw(VkExec *ex, uint32_t fs);
// At each present: return whether upscaled and snapshot this frame's FSR inputs for the present thread.
int vk_taa_frame(VkFsr3FgFrame *fsr3_fg);
// The present thread: arm the next present's composite and FSR inputs, then, in the present's
// command buffer, the composite of the presented image (w x h) with the temporal result: 1 and *out (ow x oh,
// RGBA8 UNORM, GENERAL) to show in its place
void vk_taa_present_arm(int up, const VkFsr3FgFrame *fsr3_fg);
// The overlay status for the last frame: 0 no backend; -1 selected but no resolve; 1/2 successful resolve at
// game/output size, with the backend name and version written to buf.
int vk_taa_describe(char *buf, size_t cap);
int vk_taa_compose(VkCommandBuffer cb, unsigned slot, VkImage shown, VkFormat fmt, int w, int h, VkImage *out, int *ow, int *oh);
int vk_taa_fsr3_framegen_record(VkCommandBuffer cb, VkImage color, VkFormat format, int w, int h, VkImage *generated);
