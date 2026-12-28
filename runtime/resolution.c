// Game resolution: the size the game composes its frame in (its output: canvas, UI and swapchain) and the size of its
// 3D scene, above the shipped 1920x1080 and 1600x900. The game does the rendering itself, as with the community
// resolution mods (UltraCam, Visual Fixes): the patch sets output and scene (recomp/patches-v121.txt,
// patches-v143.txt; MacNativeGames games/totk/runtime/game_patches.c and game_patches_v143.c, MIT, Copyright (c) 2026
// MacNativeGames contributors) make the game read both sizes from the patch page, and the texture heap that holds the
// output- and scene-sized render targets grows with them.
//
// Settings, read at start: TOTK_OUTPUT_RES = <w>x<h> (default 1920x1080, the game's own), TOTK_RENDER_SCALE = the
// scene's size relative to the output: "game" (default, 5/6, the game's 1600x900 at 1080p) or a percentage; above 100
// the game supersamples its scene, which smooths edges (anti-aliasing) at the cost of GPU time. The game's own final
// pass (FSR 1 EASU) scales the scene to the output; the present scales the output to the window (vk_fsr.c).
//
// Patch page: +16 the scene size {w, h} as floats, +32 the output size and +48 the swapchain size as {w, h} in one
// 64-bit word, +40 the renderer (1.2.1) or display configuration (1.4.3) the patched code stores there.
// +56 the camera's aspect ratio as a float when the output is not 16:9 (set aspect), +60 the field-of-view factor
// (set fov, res_fov_live).
// 1.4.3 scales the scene it reads by output width / 1920 (a 2560x1440 output renders its 1600x900 scene at 2128x1200;
// MacNativeGames measured the same), so its page holds the wanted size divided by that factor and the game's 5/6 needs
// no scene patch. 1.2.1 renders the size it reads (1600x900 on a 2560x1440 output): its page holds the wanted size, and
// the scene set is on whenever the output differs from 1920x1080.
//
// Heap: agl's DynamicTextureAllocator is one fixed heap, "DynamicTextureAllocatorMem" in
// System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs (113664 KiB, carved from "Graphics", 201728 KiB). At 2560x1440
// the shipped size runs out at the title screen. Both heaps grow by the same amount: the shipped size times the output's
// pixel ratio above 1920x1080 plus the scene's above 1600x900 (MacNativeGames' measurement: a 3440x1440 canvas with a
// 4620x1935 scene crashed at +258 MiB and loaded at +400 MiB; this formula gives +750 MiB there). romfs.c serves the
// rewritten table (res_heapdef_build) in place of the original; memory.c adds the amount to the application pool, so
// no other heap shrinks. Without the rewritten table (a RomFS that lacks it, a format this code does not know) the
// patch sets stay off and the game keeps its own sizes.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "platform/platform.h"

#define BASE_W 1920
#define BASE_H 1080
#define SCENE_W 1600
#define SCENE_H 900
#define DTA_KIB 113664u      // DynamicTextureAllocatorMem, shipped
#define SCENE_MAX 4096       // per side, as MacNativeGames' TOTK_RENDER_RES

static struct {
    int decided;
    unsigned ow, oh, sw, sh;   // output and scene
    int scene_set;             // the scene differs from the game's 5/6 of the output
    int heapdef_ok;            // romfs.c serves the grown HeapDef
    int on;                    // res_init switched the patch sets on
    uint32_t shadow_side;      // the side res_shadow_init patched the shadow map to; 0 = the game's own
    int shadow_off;            // TOTK_SHADOW_RES=off: the shadow map is never drawn into
} R;

static void decide(void) {
    if (R.decided) return;
    R.decided = 1;
    R.ow = BASE_W;
    R.oh = BASE_H;
    const char *o = cfg_value("TOTK_OUTPUT_RES");
    unsigned w = 0, h = 0;
    char tail;
    if (sscanf(o, "%ux%u%c", &w, &h, &tail) == 2 && w >= 1280 && h >= 720 && w <= 7680 && h <= 4320) {
        R.ow = w & ~1u;
        R.oh = h & ~1u;
    } else {
        rt_log("resolution: TOTK_OUTPUT_RES=%s is not <width>x<height> in 1280x720..7680x4320; 1920x1080", o);
    }
    const char *s = cfg_value("TOTK_RENDER_SCALE");
    double k = 5.0 / 6.0;
    if (strcmp(s, "game")) {
        char *end;
        double pct = strtod(s, &end);
        if (end != s && !*end && pct >= 25 && pct <= 400) {
            k = pct / 100.0;
            R.scene_set = 1;
        } else {
            rt_log("resolution: TOTK_RENDER_SCALE=%s is not game or a percentage 25..400; game", s);
        }
    }
    double sw = R.ow * k, sh = R.oh * k;
    double fit = fmin(1.0, fmin(SCENE_MAX / sw, SCENE_MAX / sh));
    if (fit < 1.0) R.scene_set = 1;
    R.sw = (unsigned)(sw * fit + 0.5);
    R.sh = (unsigned)(sh * fit + 0.5);
}

static int bigger(void) {
    decide();
    return R.ow != BASE_W || R.oh != BASE_H || R.scene_set;
}

// Violet 4.0.0: change the game's render dimensions, never its 268 MiB target
// pool or application pool. Enlarged targets get separate host images while
// the game reserves its original-sized slots, as with the existing shadow map.
static struct { int decided, requested, active; unsigned w, h; } SVHost;

int res_sv_ui_fit(void) {
    return SVHost.active && (uint64_t)SVHost.w * BASE_H != (uint64_t)SVHost.h * BASE_W;
}

// The perspective camera builder reads [x19 + 0x190] into s16 or s4. The
// replacement executes that original load before calling us, so it sees the
// correct guest register even when the lifter keeps x19 in a local variable.
// Only 16:9 cameras need a wider aspect; orthographic UI cameras take another path.
// Keeping the vertical FOV gives Hor+ without changing the camera object.
//
// TOTK_CAMERA_TRACE=1 logs every camera object's first build through these sites (pointer, aspect, and the
// floats of its 0x180..0x200 tail - the aspect field at +0x190 sits among them and a position plausibly
// nearby). Normal play keeps a stable set of cameras, so a new pointer mid-session is an event: the ball
// throw's tracking camera should appear as one at the throw and disappear (or hand back) at its end
// (2026-12-06, the camera-side detector for the LOD-freeze window; sv_detail/lod.c are the LOD side).
static int cam_trace = -1;
static uint64_t cam_seen[32];
static int cam_seen_n;
static uint64_t cam_builds;

static void cam_dump(uint64_t obj) {
    for (int half = 0; half < 2; half++) {
        uint8_t raw[0x40];
        if (!plat_mem_read(obj + 0x180 + half * 0x40, raw, sizeof raw)) {
            rt_log("camera build: object %#llx: tail unreadable", (unsigned long long)obj);
            return;
        }
        char line[300];
        int n = snprintf(line, sizeof line, "camera build: object %#llx +%#lx:", (unsigned long long)obj,
                         0x180 + half * 0x40);
        for (int i = 0; i < 16 && n < (int)sizeof line - 16; i++) {
            float f;
            memcpy(&f, raw + i * 4, sizeof f);
            n += snprintf(line + n, sizeof line - n, " %.4g", (double)f);
        }
        rt_log("%s", line);
    }
}

static void sv_camera_aspect(Cpu *c, unsigned reg) {
    float aspect;
    memcpy(&aspect, &c->v[reg], sizeof aspect);
    if (fabsf(aspect - 16.0f / 9.0f) < 0.01f)
        aspect = (float)SVHost.w / (float)SVHost.h;
    c->v[reg] = 0;
    memcpy(&c->v[reg], &aspect, sizeof aspect);
    cam_builds++;
    if (cam_trace < 0) cam_trace = cfg_bool("TOTK_CAMERA_TRACE");
    if (cam_trace != 1) return;
    uint64_t obj = c->x[19];
    for (int i = 0; i < cam_seen_n; i++)
        if (cam_seen[i] == obj) return;
    if (cam_seen_n < 32) cam_seen[cam_seen_n++] = obj;
    rt_log("camera build: object %#llx aspect %.4f (builds so far %llu)", (unsigned long long)obj,
           (double)aspect, (unsigned long long)cam_builds);
    cam_dump(obj);
}

static void sv_wide_s16(Cpu *c) { sv_camera_aspect(c, 16); }
static void sv_wide_s4(Cpu *c) { sv_camera_aspect(c, 4); }

// Taller outputs keep the game's horizontal field of view. The patched FMUL
// has already produced fovy/2 in s0; x19 identifies that perspective camera.
static void sv_tall_fovy(Cpu *c) {
    float aspect, half;
    if (!plat_mem_read(c->x[19] + 0x190, &aspect, sizeof aspect) ||
        fabsf(aspect - 16.0f / 9.0f) >= 0.01f) return;
    memcpy(&half, &c->v[0], sizeof half);
    float shape = (float)SVHost.w * BASE_H / ((float)SVHost.h * BASE_W);
    if (!(shape > 0.05f && shape < 1.0f && half > 0.0f && half < 1.5707f)) return;
    half = atanf(tanf(half) / shape);
    c->v[0] = 0;
    memcpy(&c->v[0], &half, sizeof half);
    static int logged;
    if (!__atomic_exchange_n(&logged, 1, __ATOMIC_RELAXED))
        rt_log("resolution host: perspective camera vertical FOV adjusted for %ux%u", SVHost.w, SVHost.h);
}

void res_sv_wide_init(void) {
    if (rt_patch_set("svwide") < 0 || !rt_patch_page()) return;
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + 0xfa0, sv_wide_s16);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + 0xfb0, sv_wide_s4);
    if (rt_patch_set("svtall") >= 0)
        rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + 0xf80, sv_tall_fovy);
}

static void sv_host_decide(void) {
    if (SVHost.decided) return;
    SVHost.decided = 1;
    const char *enabled = cfg_get("TOTK_SVHOST_TEST");
    if (!enabled || strcmp(enabled, "1")) return;
    const char *size = cfg_value("TOTK_OUTPUT_RES");
    unsigned w = 0, h = 0;
    char tail;
    if (sscanf(size, "%ux%u%c", &w, &h, &tail) != 2 ||
        !((w == 800 && h == 450) || (w == 854 && h == 480) || (w == 1280 && (h == 720 || h == 800)) ||
          (w == 1920 && h == 1080) || (w == 2560 && h == 1440) ||
          (w == 3840 && h == 2160) || (w == 2560 && h == 1080) ||
          (w == 3440 && h == 1440) || (w == 5120 && h == 1440) ||
          (w == 1440 && h == 1080) || (w == 1620 && h == 1080) ||
          (w == 1920 && h == 1200) || (w == 1080 && h == 1920))) {
        // Unsupported choices previously left the game at its vanilla sizes with no patch sets, causing a black
        // screen. The game's own 1920x1080 through svhost is the known-good state until a supported size is chosen.
        rt_log("resolution host: unsupported output %s; rendering 1920x1080 until a Render scale is chosen", size);
        w = BASE_W, h = BASE_H;
    }
    SVHost.w = w, SVHost.h = h;
    SVHost.requested = 1;
}

int res_sv_host_active(void) { return SVHost.active; }
void res_sv_host_size(unsigned out[2]) {
    out[0] = SVHost.active ? SVHost.w : 0;
    out[1] = SVHost.active ? SVHost.h : 0;
}

uint64_t res_heap_extra_kib(void) {
    sv_host_decide();
    if (SVHost.requested) return 0;
    if (!bigger()) return 0;
    double grow = fmax(0.0, (double)R.ow * R.oh / (BASE_W * BASE_H) - 1.0) +
                  fmax(0.0, (double)R.sw * R.sh / (SCENE_W * SCENE_H) - 1.0);
    if (grow <= 0) return 0;
    return (uint64_t)ceil(DTA_KIB * (1.0 + grow) / 1024.0) * 1024 - DTA_KIB;
}

uint64_t res_heap_extra_bytes(void) {
    sv_host_decide();
    if (SVHost.requested) return 0;
    return ((res_heap_extra_kib() << 10) + 0x1fffff) & ~0x1fffffull;
}

// Isolated A/B experiment: the 4096 depth and R8UI shadow textures cost
// 120+30 MiB beyond their 1024 counterparts. Add 30 MiB margin, matching the
// old +180 MiB experiment. This is off unless the child process sets the flag.
uint32_t res_shadow_budget_extra_bytes(void) {
    const char *flag = cfg_get("TOTK_SHADOW_BUDGET_TEST");
    const char *side = cfg_get("TOTK_SHADOW_RES");
    return flag && !strcmp(flag, "1") && side && !strcmp(side, "4096") ? 180u * 1024u * 1024u : 0;
}

int res_shadow_budget_active(void) { return rt_patch_enabled(rt_patch_set("shadow_budget")); }

// Mods, 4K output and large crowds can use up the retail application pool, and Violet then aborts in
// OnAllocationFailed (issue #159). more_game_memory raises the pool and the game's GlobalHeap by the same amount;
// the SDK maps the larger pool by itself. 1084 MiB keeps the measured 3011 MiB GlobalHeap just below 4 GiB.
#define VIOLET_GLOBAL_HEAP_FIXED 0xB6800000u   // 2920 MiB, main+0x2b7db00
#define MORE_GAME_MEMORY_BYTES (1084u * 1024u * 1024u)

// Added to the application pool (mem_init) and to the GlobalHeap constant. 0 where the generated code has no
// GlobalHeap patch or TOTK_APP_POOL sets the pool, so that the two never differ.
uint32_t res_global_heap_extra_bytes(void) {
    const char *pool = cfg_get("TOTK_APP_POOL");
    if (rt_patch_set("global_heap") < 0 || (pool && *pool)) return 0;
    uint32_t shadow = res_shadow_budget_extra_bytes();
    if (shadow) return shadow;
    return cfg_bool("TOTK_MORE_GAME_MEMORY") ? MORE_GAME_MEMORY_BYTES : 0;
}

void res_global_heap_init(void) {
    int set = rt_patch_set("global_heap");
    uint32_t extra = res_global_heap_extra_bytes();
    if (set >= 0) {
        if (extra) {
            uint32_t fixed = VIOLET_GLOBAL_HEAP_FIXED + extra;
            memcpy((uint8_t *)rt_patch_page() + 84, &fixed, sizeof fixed);
        }
        rt_patch_switch(set, extra != 0);
    }
    if (extra)
        rt_log("game memory: application pool and GlobalHeap +%u MiB", extra >> 20);
    else if (cfg_bool("TOTK_MORE_GAME_MEMORY"))
        rt_log("game memory: more_game_memory does nothing here, %s",
               set < 0 ? "this game build has no GlobalHeap patch" : "TOTK_APP_POOL sets the pool");
}

// ---- the HeapDef table. BYML version 2..7, little endian ("YB"): a hash node is {u8 0xC1, u24 count} and count
// entries {u24 key index, u8 type, u32 value}; an int (type 0xD1) is stored in the entry, so a size changes in place.
typedef struct { uint8_t *p; size_t n; uint32_t keys; } Byml;

static int u32_at(const Byml *b, size_t off, uint32_t *v) {
    if (off + 4 > b->n) return 0;
    memcpy(v, b->p + off, 4);
    return 1;
}

static const char *key_name(const Byml *b, uint32_t k) {
    uint32_t head, at;
    if (!u32_at(b, b->keys, &head) || (head & 0xff) != 0xc2 || k >= head >> 8 || !u32_at(b, b->keys + 4 + 4 * k, &at) ||
        b->keys + at >= b->n || !memchr(b->p + b->keys + at, 0, b->n - b->keys - at))
        return NULL;
    return (const char *)b->p + b->keys + at;
}

// The offset of the value of hash node `node`'s entry `name`, which must have type `type`; 0 when there is none.
static size_t field(const Byml *b, uint32_t node, const char *name, uint8_t type) {
    uint32_t head;
    if (!u32_at(b, node, &head) || (head & 0xff) != 0xc1) return 0;
    for (uint32_t i = 0; i < head >> 8; i++) {
        uint32_t e;
        if (!u32_at(b, node + 4 + 8 * (size_t)i, &e)) return 0;
        const char *k = key_name(b, e & 0xffffff);
        if (k && !strcmp(k, name)) return e >> 24 == type ? node + 8 + 8 * (size_t)i : 0;
    }
    return 0;
}

static size_t heap_size_field(const Byml *b, uint32_t heaps, const char *heap) {
    size_t at = field(b, heaps, heap, 0xc1);
    uint32_t node;
    return at && u32_at(b, at, &node) ? field(b, node, "Size", 0xd1) : 0;
}

int res_heapdef_build(const void *in, size_t n, void **out, size_t *out_n) {
    uint64_t extra = res_heap_extra_kib();
    *out = NULL;
    if (!extra) return 0;
    if (ZSTD_getDictID_fromFrame(in, n)) {
        rt_log("resolution: the HeapDef table needs a zstd dictionary; the game keeps its own resolution");
        return 0;
    }
    unsigned long long raw = ZSTD_getFrameContentSize(in, n);
    if (raw == ZSTD_CONTENTSIZE_UNKNOWN || raw == ZSTD_CONTENTSIZE_ERROR || raw > (64u << 20)) {
        rt_log("resolution: the HeapDef table is not a zstd frame with a size; the game keeps its own resolution");
        return 0;
    }
    Byml b = {malloc((size_t)raw), (size_t)raw, 0};
    if (!b.p) return 0;
    size_t got = ZSTD_decompress(b.p, b.n, in, n);
    uint32_t root, heaps = 0;
    uint16_t ver = 0;
    if (!ZSTD_isError(got) && got == b.n && b.n >= 16) memcpy(&ver, b.p + 2, 2);
    size_t heaps_at = 0, dta_at = 0, gfx_at = 0;
    if (ver >= 2 && ver <= 7 && !memcmp(b.p, "YB", 2) && u32_at(&b, 4, &b.keys) && u32_at(&b, 12, &root) &&
        (heaps_at = field(&b, root, "Heaps", 0xc1)) && u32_at(&b, heaps_at, &heaps)) {
        dta_at = heap_size_field(&b, heaps, "DynamicTextureAllocatorMem");
        gfx_at = heap_size_field(&b, heaps, "Graphics");
    }
    if (!dta_at || !gfx_at) {
        rt_log("resolution: the HeapDef table has no DynamicTextureAllocatorMem / Graphics sizes; the game keeps its own "
               "resolution");
        free(b.p);
        return 0;
    }
    int32_t dta, gfx;
    memcpy(&dta, b.p + dta_at, 4);
    memcpy(&gfx, b.p + gfx_at, 4);
    int32_t dta2 = dta + (int32_t)extra, gfx2 = gfx + (int32_t)extra;
    memcpy(b.p + dta_at, &dta2, 4);
    memcpy(b.p + gfx_at, &gfx2, 4);
    size_t cap = ZSTD_compressBound(b.n);
    void *z = malloc(cap);
    size_t zn = z ? ZSTD_compress(z, cap, b.p, b.n, 9) : 0;
    free(b.p);
    if (!z || ZSTD_isError(zn)) {
        free(z);
        return 0;
    }
    *out = z;
    *out_n = zn;
    rt_log("resolution: HeapDef DynamicTextureAllocatorMem %d -> %d KiB, Graphics %d -> %d KiB", dta, dta2, gfx, gfx2);
    return 1;
}

void res_heapdef_served(void) { R.heapdef_ok = 1; }

uint32_t res_shadow_side(void) { return R.shadow_side; }
int res_shadow_disabled(void) { return R.shadow_off; }
uint32_t res_shadow_map_side(void) { return R.shadow_side ? R.shadow_side : 1024; }

// ---- start: the patch page and the sets
static uint64_t pack(unsigned w, unsigned h) { return (uint64_t)h << 32 | w; }

void res_init(void) {
    sv_host_decide();
    if (SVHost.requested) {
        // The svhost patch set is enabled by TOTK_SVHOST_TEST even at 1920x1080.
        // Its page must be populated there too: the zeroed page made every image
        // 1x1 when the launcher selected "Original".
        int set = rt_patch_set("svhost");
        uint8_t *page = rt_patch_page();
        if (set < 0 || !page) {
            rt_log("resolution host test: patch set unavailable; original image sizes retained");
            return;
        }
        int shape = (uint64_t)SVHost.w * BASE_H != (uint64_t)SVHost.h * BASE_W;
        int tall = (uint64_t)SVHost.w * BASE_H < (uint64_t)SVHost.h * BASE_W;
        if (shape) {
            int wide = rt_patch_set("svwide"), fovy = tall ? rt_patch_set("svtall") : -1;
            if (wide < 0 || (tall && fovy < 0)) {
                rt_log("resolution host: camera projection patch unavailable; shaped output disabled");
                return;
            }
            rt_patch_switch(wide, 1);
            if (tall) rt_patch_switch(fovy, 1);
        }
        uint32_t wh[2] = {SVHost.w, SVHost.h}, mode_w[2] = {1280, SVHost.w}, mode_h[2] = {720, SVHost.h};
        uint32_t half[2] = {SVHost.w / 2, SVHost.h / 2};
        float dims[2] = {(float)SVHost.w, (float)SVHost.h}, scale = 1.0f;
        memcpy(page + 128, wh, sizeof wh);
        memcpy(page + 136, mode_w, sizeof mode_w);
        memcpy(page + 144, mode_h, sizeof mode_h);
        memcpy(page + 152, dims, sizeof dims);
        memcpy(page + 164, half, sizeof half);
        memcpy(page + 172, &scale, sizeof scale);
        rt_patch_switch(set, 1);
        SVHost.active = 1;
        rt_log("resolution host: %ux%u images, original 268 MiB game GPU pool and application pool unchanged",
               SVHost.w, SVHost.h);
        if (res_sv_ui_fit())
            rt_log("resolution host: %s camera and centred 16:9 UI enabled", tall ? "Vert+" : "Hor+");
        return;
    }
    if (!bigger()) {
        rt_log("resolution: the game's own (output 1920x1080, scene 1600x900)");
        return;
    }
    int output = rt_patch_set("output"), scene = rt_patch_set("scene");
    if (output < 0 || scene < 0) {
        rt_log("resolution: the generated C has no output and scene patch sets; the game keeps its own resolution");
        return;
    }
    fs_init();   // romfs.c serves the grown HeapDef from here on (res_heapdef_served)
    if (res_heap_extra_kib() && !R.heapdef_ok) {   // sizes at or below the shipped ones fit the shipped heaps
        rt_log("resolution: no grown HeapDef table; the game keeps its own resolution");
        return;
    }
    uint8_t *page = rt_patch_page();
    double k = RT_V143 ? (double)R.ow / BASE_W : 1.0;   // 1.4.3's own scaling of the scene with the output width
    int scene_on = R.scene_set || (!RT_V143 && (R.ow != BASE_W || R.oh != BASE_H));
    float sc[2] = {(float)(R.sw / k), (float)(R.sh / k)};
    uint64_t out = pack(R.ow, R.oh), none = 0;
    memcpy(page + 16, sc, sizeof sc);
    memcpy(page + 32, &out, 8);
    memcpy(page + 40, &none, 8);
    memcpy(page + 48, &out, 8);
    rt_patch_switch(output, R.ow != BASE_W || R.oh != BASE_H);
    rt_patch_switch(scene, scene_on);
    R.on = 1;
    // Another shape than 16:9 (more than 1% off): the camera takes the output's ratio (recomp/patches-v121.txt and
    // patches-v143.txt, set aspect), so a 21:9 output shows more of the world at the sides instead of a stretched 16:9 view. The HUD's layouts
    // for that shape come from romfs-patches-<w>x<h> (romfs.c overlay_init, tools/make_romfs_patches.py --aspect).
    double ratio = (double)R.ow / R.oh, game = (double)BASE_W / BASE_H;
    int aspect = rt_patch_set("aspect");
    if (!res_is_16x9(R.ow, R.oh)) {
        if (aspect < 0) {
            rt_log("resolution: output %ux%u is not 16:9 and this game version has no camera aspect patch; the view "
                   "is stretched", R.ow, R.oh);
        } else {
            float r = (float)ratio;
            memcpy(page + 56, &r, sizeof r);
            rt_patch_switch(aspect, 1);
            rt_log("resolution: camera aspect ratio %.4f (16:9 is %.4f)", ratio, game);
        }
    } else {
        rt_patch_switch(aspect, 0);   // the page holds no ratio
    }
    rt_log("resolution: output %ux%u, scene %ux%u%s; texture heap +%llu KiB", R.ow, R.oh, R.sw, R.sh,
           scene_on ? "" : " (the game's own 5/6 of the output)", (unsigned long long)res_heap_extra_kib());
}

// A cached Vulkan pipeline built for one shadow map size, reused for another: Vulkan's own cache header check
// (vendor/device/driverUUID) does not know about TOTK_SHADOW_RES, so it does not reject that by itself, and a
// stale pipeline crashed the game (a guest null-pointer-ish fault) after switching the size a few times. A marker
// file next to the cache records the size it was built for; a mismatch drops the cache before Vulkan ever opens it.
static void invalidate_pipeline_cache_if_needed(int effective) {
    char exe[PLAT_PATH_MAX * 2];
    int n = plat_exe_path(exe, sizeof exe);
    if (!n || n >= (int)sizeof exe) return;
    char *cut = plat_last_sep(exe);
    if (!cut) return;
    *cut = 0;
    char cache[1024], marker[1024];
    snprintf(cache, sizeof cache, "%s/pipeline-cache.bin", exe);
    snprintf(marker, sizeof marker, "%s/pipeline-cache.bin.shadow_res", exe);
    int prev = -1;
    FILE *f = fopen(marker, "r");
    if (f) {
        if (fscanf(f, "%d", &prev) != 1) prev = -1;
        fclose(f);
    }
    if (prev != effective) {
        if (remove(cache) == 0)
            rt_log("resolution: shadow map size changed (%d -> %d); dropped the stale pipeline cache", prev, effective);
        f = fopen(marker, "w");
        if (f) {
            fprintf(f, "%d", effective);
            fclose(f);
        }
    }
}

// Shadow map size (TOTK_SHADOW_RES=<pixels>, 0: off, the game's own 1024x1024): the sun shadow map's render target
// is square, built once at load, from a 32-bit field on a renderer object that only one instruction ever reads
// (found this session by tracing the call chain into nvnTextureInitialize, not from another project's code: it is
// read fresh from somewhere else each time, so writing it at runtime does not stick). The "shadow" patch set
// replaces that one read with one from the patch page instead, so the field is never consulted for this at all.
void res_shadow_init(void) {
    // TOTK_SHADOW_RES=off needs no patch: vk_exec_draw.c drops every draw into the shadow map instead, so the map
    // keeps the value it was cleared to, the depth test finds nothing in front of the sun and nothing is shadowed.
    const char *set_to = cfg_value("TOTK_SHADOW_RES");
    if (!strcmp(set_to, "off")) {
        R.shadow_off = 1;
        invalidate_pipeline_cache_if_needed(1024);
        rt_log("resolution: sun shadows off (the shadow map is never drawn into)");
        return;
    }
    int shadow = rt_patch_set("shadow");
    if (shadow < 0) {
        rt_log("resolution: this game version has no shadow-map-size patch; TOTK_SHADOW_RES does nothing");
        return;
    }
    int want = atoi(set_to);
    if (want != 1024 && want != 2048 && want != 3072 && want != 4096) {
        rt_patch_switch(shadow, 0);
        invalidate_pipeline_cache_if_needed(1024);
        return;
    }
    uint32_t extra = res_shadow_budget_extra_bytes();
    if (extra) {
        int budget = rt_patch_set("shadow_budget");
        int global = rt_patch_set("global_heap");
        uint8_t *page = rt_patch_page();
        const char *pool = cfg_get("TOTK_APP_POOL");
        if (budget < 0 || global < 0 || !page || (pool && *pool))
            rt_fatal("shadow budget test: game patch sites unavailable or TOTK_APP_POOL overrides the shared budget");
        uint32_t size = 0x10c00000u + extra;  // game's 268 MiB pool plus 180 MiB
        memcpy(page + 80, &size, sizeof size);
        rt_patch_switch(budget, 1);
        rt_log("shadow budget test: application +180 MiB, GlobalHeap +180 MiB, game GPU pool 268 -> 448 MiB, shadow storage truthful");
    }
    // The map costs the game nothing: nvn_api_obj.c reports its storage as the 1024 map's, which is all the game
    // needs to know about a depth target the CPU never reads (storage_size_for_game, and why growing the game's
    // memory pool instead was wrong).
    uint32_t v = (uint32_t)want;
    memcpy(rt_patch_page() + 76, &v, sizeof v);
    rt_patch_switch(shadow, 1);
    R.shadow_side = v;
    invalidate_pipeline_cache_if_needed(want);
    rt_log("resolution: shadow map %ux%u (the game's own is 1024x1024)", v, v);
}

// 16:9 within 1% (1366x768 counts): the shape the game's own layouts and camera are made for.
int res_is_16x9(unsigned w, unsigned h) {
    double rel = ((double)w / h) / ((double)BASE_W / BASE_H);
    return rel >= 0.99 && rel <= 1.01;
}

// The game resolution asks for a romfs-patches-<w>x<h> overlay: it is not 16:9 and the game version has the camera
// aspect patch (set aspect); the UI layouts of another shape only fit a camera that follows the same shape.
int res_wants_wide_overlay(const unsigned out[2]) {
    return !res_is_16x9(out[0], out[1]) && rt_patch_set("aspect") >= 0;
}

// Field of view (TOTK_FOV, percent of the game's own, 70..140, live): the camera's vertical view angle times the
// factor on page +60 (recomp/patches-v143.txt, set fov). The horizontal angle follows through the aspect ratio. 100
// switches the set off, so the camera code is the game's own. Runs on a settings change (gfx_present.c
// window_settings_live), the first time at the first present.
#define FOV_MIN 70
#define FOV_MAX 140
void res_fov_live(void) {
    static int set = -2, shown = 100;
    if (set == -2) set = rt_patch_set("fov");
    int pct = cfg_int("TOTK_FOV");
    pct = pct < FOV_MIN ? FOV_MIN : pct > FOV_MAX ? FOV_MAX : pct;
    if (pct == shown) return;
    shown = pct;
    if (set < 0) {
        rt_log("resolution: this game version has no field-of-view patch; TOTK_FOV=%d does nothing", pct);
        return;
    }
    float k = pct / 100.0f;
    memcpy((uint8_t *)rt_patch_page() + 60, &k, sizeof k);   // before the switch: a site that sees it on reads k
    rt_patch_switch(set, pct != 100);
    rt_log("resolution: field of view %d%% of the game's", pct);
}

void res_wanted(unsigned out[2]) {
    sv_host_decide();
    if (SVHost.requested) { out[0] = SVHost.w, out[1] = SVHost.h; return; }
    decide();
    out[0] = R.ow, out[1] = R.oh;
}

void res_sizes(unsigned out[2], unsigned scene[2]) {
    if (SVHost.active) {
        out[0] = scene[0] = SVHost.w;
        out[1] = scene[1] = SVHost.h;
        return;
    }
    decide();
    out[0] = R.on ? R.ow : BASE_W, out[1] = R.on ? R.oh : BASE_H;
    scene[0] = R.on ? R.sw : SCENE_W, scene[1] = R.on ? R.sh : SCENE_H;
    if (!R.on) {   // PokiNative: without the patch sets the game picks its own size; show the one measured (vk_exec.c)
        unsigned m[2];
        vk_exec_scene_size(m);
        scene[0] = m[0] ? m[0] : out[0], scene[1] = m[1] ? m[1] : out[1];
    }
}
