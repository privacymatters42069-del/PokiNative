// Draws, binds and dispatches of the Vulkan op-stream replay: the strong
// vk_exec_op_draw behind vk_exec.c's weak hook. The bind ops fill the VkExec slots; a draw opens the pass, resolves the
// bound program to translated shaders (the translator's answers come from the bound state), asks vk_pipeline.c for the
// pipeline, pushes (or allocates) set 0 as VkPipeInfo.bindings says and records the dynamic state, vertex and index
// buffers and the draw. A dispatch ends the pass and does the same for the compute shader. UPDATE_UB is a buffer copy
// from transient memory between full barriers.
//
// Per command buffer the replay keeps transient memory (support buffers, copied uniform ranges, generated indices),
// descriptor pools, image views and the storage-buffer ranges the GPU may write; all of it is freed, and the ranges are
// reported with vk_gpu_written, from one completion callback once the submission's fence is done (the write watch
// does not see GPU writes). Nothing here locks: it runs on the submitting thread under vk_sync_submit's lock.
//
// Provenance: the op semantics (bind ops, program and slot conventions, draw and dispatch flow, vertex streams with a
// zeroed buffer for unbound ones) follow MacNativeGames games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m:7409-7460,
// 9365-9488, 9489-9921, 10013-10079 @ b75be8cf (MIT, Copyright (c) 2026 jhaizhou); the uniform-buffer spans, texture and
// sampler descriptor lookups and the dispatch flow follow LAS Recomp runtime/nvn/vulkan/exec.c:1851-1908, 2300-2516
// @ da35b83a (MIT, Copyright (c) 2026 Peiikai). The support buffer layout is Ryujinx's SupportBuffer.cs (MIT).
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input_map.h"
#include "input_wsys.h"
#include "nvn_api.h"
#include "nvn_hmap.h"
#include "tex.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_lighting.h"
#include "vk_mesh_probe.h"
#include "vk_taa.h"
#include "platform/platform.h"

#define MAX_BINDINGS 128
#define MAX_DESC 1024
#define CHUNK_BYTES (4u << 20)
#define ZERO_BYTES 65536u
#define SUPPORT_BYTES 1408u   // Ryujinx SupportBuffer (std140): alpha_test, is_bgra[8], viewport_inverse, viewport_size, ...
#define NVN_STAGE_VS 0
#define NVN_STAGE_FS 1
#define NVN_STAGE_CS 5
#define ONESHOT_WAIT_MS 30000u   // prepare_draw: how long a one-shot draw waits for its pipeline before it is skipped

enum { W_PROGRAM, W_SHADER, W_PIPELINE, W_NO_VS, W_INDEX, W_UB, W_BIND, W_SSBO_ALIGN, W_SSBO_SLOT, W_RESTART, W_INDIRECT, W_COUNT };

static void warn_once(int key, const char *fmt, ...) {
    static volatile int32_t seen[W_COUNT];
    if (__atomic_exchange_n(&seen[key], 1, __ATOMIC_RELAXED)) return;
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    rt_log("vk: %s (logged once)", msg);
}

static void *grow(void *p, int *cap, size_t elem) {
    *cap = *cap ? *cap * 2 : 8;
    p = realloc(p, elem * (size_t)*cap);
    if (!p) rt_fatal("vk: out of memory");
    return p;
}

// ---- resources of one command buffer, freed by its completion callback

typedef struct { VkBuffer buf; VmaAllocation alloc; uint8_t *map; uint64_t size, used; } Chunk;
typedef struct {
    VkImage image;
    VkFormat format;
    VkImageViewType type;
    uint32_t aspect, level0, levels, layer0, layers, swz;
} ViewKey;
_Static_assert(sizeof(ViewKey) == 40, "ViewKey is hashed as bytes: no padding");
typedef struct { uint64_t addr, size; } Range;
typedef struct {
    Chunk *chunks;
    int nchunks, cchunks;
    VkDescriptorPool *pools;
    int npools, cpools;
    Range *written;
    int nwritten, cwritten;
} CbRes;

static CbRes *cur;
static uint64_t cur_fence;

// Descriptor pools and full-size transient chunks go back to these lists when their command buffer completes, instead
// of being destroyed and created again for the next one: each creation is a driver memory allocation (on Windows an
// allocation, a map and a paging-fence wait on the CPU), about ten of them per frame inside the replay.
#define SPARE_POOLS 64
#define SPARE_CHUNKS 16
static PlatMutex spare_lock = PLAT_MUTEX_INIT;
static VkDescriptorPool spare_pool[SPARE_POOLS];
static Chunk spare_chunk[SPARE_CHUNKS];
static int nspare_pool, nspare_chunk;

// State of the command buffer being recorded that the Vulkan command buffer itself holds.
static struct {
    VkPipeline pipe[2];                  // bound per bind point: 0 graphics, 1 compute
    VkPipeState st;                      // the state vk_pipeline_set_dynamic last recorded
    int st_valid;
    VkBuffer vb[17];                     // vertex buffers last bound
    VkDeviceSize vo[17], vsz[17], vstr[17];
    int vcls[17];                        // their pool class and pool record, for the census
    void *vpool[17];
    NVNbufferRange vin[16];              // the ranges they were resolved from, under vk_mem_gen vgen
    uint64_t vgen;
    int vb_valid;
    uint8_t support[SUPPORT_BYTES];      // last support buffer and where it lives
    float sup_in[3];                     // the support_fill arguments it was filled from
    VkBuffer sup_buf;
    VkDeviceSize sup_off;
    int sup_valid;
    uint8_t c0[3][VK_C0_BYTES];          // last c0 bank per stage (vertex, fragment, compute) and where it lives
    VkBuffer c0_buf[3];
    VkDeviceSize c0_off[3];
    int c0_valid[3];
    struct { p_bind_buf ssbo[16], ubo[16]; uint32_t dim[3], binst; } c0_in[3];   // what vk_c0_fill read for c0[k]
    VkPipelineLayout ds_layout;          // graphics layout the sets below were last pushed or bound with
    VkDescriptorSet ds_bound[2];         // allocated set bound per set number (0: none or pushed since)
    VkDescriptorSet ds_last[2];          // last allocated and written set per set number, contents in DS
    VkDescriptorSetLayout ds_last_layout[2];
    int ds_pushed[2];                    // set number holds the push of DS.psig under ds_layout
    int res_valid;                       // the graphics sets bound hold what the inputs in RS give (bind_resources)
    uint32_t res_pc_vs, res_pc_fs;       // TOTK_PCIE_RANK: imported buffer bindings of the sets bound, by stage
    uint8_t vimp[17];                    // TOTK_PCIE_RANK: vertex stream b reads imported guest memory
} B;

// Contents of B.ds_last: the set's packed descriptors (VkDescSlot), which with its layout determine every write. A draw
// whose allocated set would hold the same reuses the set instead of allocating and writing one (a per-draw
// cost). psig: the same for the last push per set number; a push equal to it under the same layout is not recorded
// again (the descriptors stay bound across pipeline binds of that layout).
#define DS_SIG_BYTES (MAX_DESC * sizeof(VkDescSlot))
static struct { uint32_t n[2], pn[2]; uint8_t sig[2][DS_SIG_BYTES], psig[2][DS_SIG_BYTES]; } DS;

// TOTK_BIND_STATS counters (bind_stats).
static struct {
    int on;
    uint64_t draws, bind[2], desc[2], push, push_skip, set_new, set_reuse, ac_miss, same_prog, same_all, bind_skip;
} BS = {-1};

// The inputs of the last graphics bind_resources (bind_sig) and what its build counted for the traffic census, which a
// skipped build counts again. RS_BYTES bounds the bound-slot bytes a pipeline reads (RsList): per binding at most one
// c0 storage table, otherwise one bound range or handle per descriptor.
#define RS_BYTES (MAX_BINDINGS * sizeof(((VkExec *)0)->ssbo[0]) + MAX_DESC * sizeof(p_bind_buf))
typedef struct { int cls, use; uint64_t bytes; } RsCount;
static struct {
    int on;                              // TOTK_BIND_SKIP: 1 skip (default), 2 check, 0 off
    uint32_t hn;                         // words of h the last signature filled; 0: none
    uint64_t h[24];                      // generations, feedback images, support inputs, base instance
    const VkPipeInfo *info;              // the pipeline whose RsList ranges body holds, as of bind op generation gen
    uint64_t gen;
    uint8_t body[RS_BYTES];
    int rec;                             // a graphics build is running: count_use records, scratch copies mark volatile
    int volatile_;                       // the build copied guest bytes into transient memory: a rebuild differs
    RsCount cnt[2 * VK_MCLS_N], pcnt[2 * VK_MCLS_N];
    int ncnt, pncnt, cnt_over;
    int cmds;                            // check mode: pushes, binds and set writes the build recorded
    uint32_t ckn;                        // check mode: the last build's packed descriptors (bytes in ck)
    uint8_t ck[DS_SIG_BYTES];
} RS = {-1};

// The bound-slot bytes of VkExec a pipeline's descriptors read, as ranges merged where they touch, built once per
// pipeline info: c0's storage table, the uniform and storage ranges of the bound slots and the texture and image
// handles. sup and c0: the support inputs and the base instance count too. p: storage buffers whose address the shader
// loads from a user uniform block; the address read from the block counts too. ok 0: never skipped (too many
// descriptors or such buffers).
#define RS_PTRS 4
typedef struct { uint32_t off, len; } RsRange;
typedef struct { int st; const GfxShaderRes *res; } RsPtr;
typedef struct { uint32_t n, bytes; uint8_t sup, c0, ok, np; RsPtr p[RS_PTRS]; RsRange r[]; } RsList;
static nvn_hmap rs_lists;                // VkPipeInfo pointer -> RsList, until shutdown
static const VkPipeInfo *rs_last;        // the last lookup
static const RsList *rs_last_l;

static uint32_t c0_dim[3], c0_binst;     // the dispatch size and base instance of the draw or dispatch being bound
static uint64_t bind_gen = 1;            // bumped by every bind op that writes ex->prog, ubo, ssbo, tex or img

static void cb_done(void *arg) {   // completion thread
    CbRes *r = arg;
    VkCtx *c = vk_ctx();
    for (int i = 0; i < r->nwritten; i++) vk_gpu_written(r->written[i].addr, r->written[i].size);
    for (int i = 0; i < r->npools; i++) {
        vkResetDescriptorPool(c->device, r->pools[i], 0);
        plat_mutex_lock(&spare_lock);
        int kept = nspare_pool < SPARE_POOLS;
        if (kept) spare_pool[nspare_pool++] = r->pools[i];
        plat_mutex_unlock(&spare_lock);
        if (!kept) vkDestroyDescriptorPool(c->device, r->pools[i], NULL);
    }
    for (int i = 0; i < r->nchunks; i++) {
        plat_mutex_lock(&spare_lock);
        int kept = r->chunks[i].size == CHUNK_BYTES && nspare_chunk < SPARE_CHUNKS;
        if (kept) spare_chunk[nspare_chunk++] = r->chunks[i];
        plat_mutex_unlock(&spare_lock);
        if (!kept) vmaDestroyBuffer(c->vma, r->chunks[i].buf, r->chunks[i].alloc);
    }
    free(r->written), free(r->pools), free(r->chunks), free(r);
}

void vk_exec_draw_new_cb(void) { memset(&B, 0, sizeof B); }

static CbRes *cb_res(VkExec *ex) {
    if (cur && cur_fence == ex->fence) return cur;
    cur = calloc(1, sizeof *cur);
    if (!cur) rt_fatal("vk: out of memory");
    cur_fence = ex->fence;
    memset(&B, 0, sizeof B);
    vk_completion_add(ex->fence, cb_done, cur);
    return cur;
}

static uint8_t *scratch(VkExec *ex, uint64_t size, VkBuffer *buf, VkDeviceSize *off) {
    CbRes *r = cb_res(ex);
    size = (size + 255) & ~255ull;
    Chunk *c = r->nchunks ? &r->chunks[r->nchunks - 1] : NULL;
    if (!c || c->used + size > c->size) {
        if (r->nchunks == r->cchunks) r->chunks = grow(r->chunks, &r->cchunks, sizeof *r->chunks);
        c = &r->chunks[r->nchunks];
        uint64_t n = size > CHUNK_BYTES ? size : CHUNK_BYTES;
        int reused = 0;
        if (n == CHUNK_BYTES) {
            plat_mutex_lock(&spare_lock);
            if (nspare_chunk) *c = spare_chunk[--nspare_chunk], reused = 1;
            plat_mutex_unlock(&spare_lock);
        }
        if (reused) {
            c->used = 0;
            r->nchunks++;
            *buf = c->buf;
            *off = 0;
            c->used = size;
            return c->map;
        }
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n,
                                 .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                          VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                      .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo info;
        VkResult res = vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &c->buf, &c->alloc, &info);
        if (res != VK_SUCCESS) rt_fatal("vk: transient buffer of %llu bytes failed (%d)", (unsigned long long)n, (int)res);
        c->map = info.pMappedData, c->size = n, c->used = 0;
        r->nchunks++;
    }
    *buf = c->buf;
    *off = c->used;
    uint8_t *p = c->map + c->used;
    c->used += size;
    return p;
}

void vk_exec_note_written(VkExec *ex, uint64_t addr, uint64_t size) {
    CbRes *r = cb_res(ex);
    for (int i = 0; i < r->nwritten; i++)
        if (r->written[i].addr == addr && r->written[i].size == size) return;
    if (r->nwritten == r->cwritten) r->written = grow(r->written, &r->cwritten, sizeof *r->written);
    r->written[r->nwritten++] = (Range){addr, size};
    vk_mem_gpu_pending(addr, size, ex->fence);
}

// ---- stand-ins for what a binding names but the game did not bind (zeros, a 1x1 image, the default sampler)

enum { DV_1D, DV_1D_ARRAY, DV_2D, DV_2D_ARRAY, DV_3D, DV_CUBE, DV_CUBE_ARRAY, DV_2D_MS, DV_2D_MS_ARRAY, DV_COUNT };

static struct {
    int ready;
    VkBuffer zbuf;
    VmaAllocation zalloc;
    VkBufferView zview;
    VkSampler samp, samp_shadow;
    struct { VkImage image; VmaAllocation alloc; VkImageView view, sview; } img[DV_COUNT];
} Z;

static const struct { VkImageType t; VkImageViewType vt; uint32_t layers; VkSampleCountFlagBits s; VkImageCreateFlags f; } dinfo[DV_COUNT] = {
    {VK_IMAGE_TYPE_1D, VK_IMAGE_VIEW_TYPE_1D, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_1D, VK_IMAGE_VIEW_TYPE_1D_ARRAY, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_3D, VK_IMAGE_VIEW_TYPE_3D, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_CUBE, 6, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, 6, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 1, VK_SAMPLE_COUNT_4_BIT, 0},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1, VK_SAMPLE_COUNT_4_BIT, 0}};

// A 1x1 stand-in image of view type dinfo[i] in `fmt`, moved to GENERAL by the upload batch (which reaches the queue before
// the submission that uses it). *sview is the view a storage descriptor takes (a cube becomes a 2D array).
static void make_dummy(int i, VkFormat fmt, VkImage *image, VmaAllocation *alloc, VkImageView *view, VkImageView *sview) {
    VkCtx *c = vk_ctx();
    int ms = dinfo[i].s != VK_SAMPLE_COUNT_1_BIT;
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = dinfo[i].f, .imageType = dinfo[i].t,
                            .format = fmt, .extent = {1, 1, 1}, .mipLevels = 1, .arrayLayers = dinfo[i].layers,
                            .samples = dinfo[i].s, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | (ms ? 0 : VK_IMAGE_USAGE_STORAGE_BIT),
                            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VmaAllocationCreateInfo ia = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ia, image, alloc, NULL) != VK_SUCCESS) rt_fatal("vk: stand-in image %d failed", i);
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *image,
                                .viewType = dinfo[i].vt, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, dinfo[i].layers}};
    if (vkCreateImageView(c->device, &vi, NULL, view) != VK_SUCCESS) rt_fatal("vk: stand-in view failed");
    *sview = *view;
    if (!ms && (dinfo[i].vt == VK_IMAGE_VIEW_TYPE_CUBE || dinfo[i].vt == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY)) {
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        if (vkCreateImageView(c->device, &vi, NULL, sview) != VK_SUCCESS) rt_fatal("vk: stand-in view failed");
    }
    VkImageMemoryBarrier2 bar = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                 .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                 .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                 .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                 .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                 .image = *image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, dinfo[i].layers}};
    VkCommandBuffer cb = vk_upload_begin();
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &bar};
    vkCmdPipelineBarrier2(cb, &di);
    vk_upload_end();
}

// Storage image stand-ins in the format a shader declares (GfxShaderRes.format: Ryujinx TextureFormat order); Vulkan wants
// the view format to match the declaration. Created on first use.
static const VkFormat tex_format[40] = {
    VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8_UNORM, VK_FORMAT_R8_SNORM, VK_FORMAT_R8_UINT, VK_FORMAT_R8_SINT,
    VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16_UNORM, VK_FORMAT_R16_SNORM, VK_FORMAT_R16_UINT, VK_FORMAT_R16_SINT,
    VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32_UINT, VK_FORMAT_R32_SINT, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8_SNORM,
    VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8_SINT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16_SNORM,
    VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16_SINT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32_SINT,
    VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SNORM, VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R8G8B8A8_SINT,
    VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_R16G16B16A16_UINT,
    VK_FORMAT_R16G16B16A16_SINT, VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_R32G32B32A32_SINT,
    VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_A2B10G10R10_UINT_PACK32, VK_FORMAT_B10G11R11_UFLOAT_PACK32};
static struct { int used, di; VkFormat fmt; VkImage image; VmaAllocation alloc; VkImageView view, sview; } SD[48];

static VkImageView storage_dummy(int di, int code) {
    VkFormat fmt = code > 0 && code < 40 ? tex_format[code] : VK_FORMAT_R8G8B8A8_UNORM;
    if (fmt == VK_FORMAT_R8G8B8A8_UNORM || dinfo[di].s != VK_SAMPLE_COUNT_1_BIT) return Z.img[di].sview;
    for (int i = 0; i < 48; i++) {
        if (!SD[i].used) {
            SD[i].used = 1, SD[i].di = di, SD[i].fmt = fmt;
            make_dummy(di, fmt, &SD[i].image, &SD[i].alloc, &SD[i].view, &SD[i].sview);
            return SD[i].sview;
        }
        if (SD[i].di == di && SD[i].fmt == fmt) return SD[i].sview;
    }
    return Z.img[di].sview;
}

static void dummies_init(void) {
    if (Z.ready) return;
    VkCtx *c = vk_ctx();
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = ZERO_BYTES,
                             .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                      VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(c->vma, &bi, &ai, &Z.zbuf, &Z.zalloc, &info) != VK_SUCCESS) rt_fatal("vk: zero buffer failed");
    memset(info.pMappedData, 0, ZERO_BYTES);
    VkBufferViewCreateInfo bv = {.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, .buffer = Z.zbuf,
                                 .format = VK_FORMAT_R32G32B32A32_SFLOAT, .range = ZERO_BYTES};
    if (vkCreateBufferView(c->device, &bv, NULL, &Z.zview) != VK_SUCCESS) rt_fatal("vk: zero buffer view failed");
    samp_par sp;
    memset(&sp, 0, sizeof sp);
    sp.lod_max = 1000.0f;
    Z.samp = vk_sampler_for(&sp);
    sp.cmp_mode = 1, sp.cmp_func = NVN_DEPTH_FUNC_ALWAYS;
    Z.samp_shadow = vk_sampler_for(&sp);

    for (int i = 0; i < DV_COUNT; i++)
        make_dummy(i, VK_FORMAT_R8G8B8A8_UNORM, &Z.img[i].image, &Z.img[i].alloc, &Z.img[i].view, &Z.img[i].sview);
    Z.ready = 1;
}

static void twins_release(VkCtx *c);

// Releases the stand-ins and the depth twins. The device must be idle; the game path leaves them to process exit like
// the pipelines.
void vk_exec_draw_shutdown(void) {
    if (!Z.ready) return;
    VkCtx *c = vk_ctx();
    twins_release(c);
    for (int i = 0; i < DV_COUNT; i++) {
        if (Z.img[i].sview != Z.img[i].view) vkDestroyImageView(c->device, Z.img[i].sview, NULL);
        vkDestroyImageView(c->device, Z.img[i].view, NULL);
        vmaDestroyImage(c->vma, Z.img[i].image, Z.img[i].alloc);
    }
    for (int i = 0; i < 48 && SD[i].used; i++) {
        if (SD[i].sview != SD[i].view) vkDestroyImageView(c->device, SD[i].sview, NULL);
        vkDestroyImageView(c->device, SD[i].view, NULL);
        vmaDestroyImage(c->vma, SD[i].image, SD[i].alloc);
    }
    memset(SD, 0, sizeof SD);
    nvn_hm_clear(&rs_lists, free);
    rs_last = NULL, rs_last_l = NULL;
    for (int i = 0; i < nspare_pool; i++) vkDestroyDescriptorPool(c->device, spare_pool[i], NULL);
    for (int i = 0; i < nspare_chunk; i++) vmaDestroyBuffer(c->vma, spare_chunk[i].buf, spare_chunk[i].alloc);
    nspare_pool = nspare_chunk = 0;
    vk_usnap_shutdown();
    vkDestroyBufferView(c->device, Z.zview, NULL);
    vmaDestroyBuffer(c->vma, Z.zbuf, Z.zalloc);
    memset(&Z, 0, sizeof Z);
}

// ---- resource types

static VkImageViewType res_view_type(uint16_t t) {
    int arr = t & 0x100;
    switch (t & 0xff) {
    case 1: return arr ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
    case 4: return VK_IMAGE_VIEW_TYPE_3D;
    case 5: return arr ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
    default: return arr ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    }
}

static int dummy_index(VkImageViewType vt, int ms) {
    switch (vt) {
    case VK_IMAGE_VIEW_TYPE_1D: return DV_1D;
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY: return DV_1D_ARRAY;
    case VK_IMAGE_VIEW_TYPE_3D: return DV_3D;
    case VK_IMAGE_VIEW_TYPE_CUBE: return DV_CUBE;
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY: return DV_CUBE_ARRAY;
    case VK_IMAGE_VIEW_TYPE_2D_ARRAY: return ms ? DV_2D_MS_ARRAY : DV_2D_ARRAY;
    default: return ms ? DV_2D_MS : DV_2D;
    }
}

// GFX_TEX_* of a bound texture slot (the translator's tex_type / img_type answers).
static int gfx_type_of(const VkTexImage *img, const view_t *v, int hv) {
    if (hv && v->set_target) return vk_pipeline_tex_type(v->target);
    int ms = img->samples > 1;
    switch (img->view_type) {
    case VK_IMAGE_VIEW_TYPE_1D: return GFX_TEX_1D;
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY: return GFX_TEX_1D_ARRAY;
    case VK_IMAGE_VIEW_TYPE_2D_ARRAY: return ms ? GFX_TEX_2D_MS_ARRAY : GFX_TEX_2D_ARRAY;
    case VK_IMAGE_VIEW_TYPE_3D: return GFX_TEX_3D;
    case VK_IMAGE_VIEW_TYPE_CUBE: return GFX_TEX_CUBE;
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY: return GFX_TEX_CUBE_ARRAY;
    default: return ms ? GFX_TEX_2D_MS : GFX_TEX_2D;
    }
}

static VkComponentSwizzle swz_of(uint8_t s) {
    switch (s) {
    case NVN_TEXTURE_SWIZZLE_ZERO: return VK_COMPONENT_SWIZZLE_ZERO;
    case NVN_TEXTURE_SWIZZLE_ONE: return VK_COMPONENT_SWIZZLE_ONE;
    case NVN_TEXTURE_SWIZZLE_R: return VK_COMPONENT_SWIZZLE_R;
    case NVN_TEXTURE_SWIZZLE_G: return VK_COMPONENT_SWIZZLE_G;
    case NVN_TEXTURE_SWIZZLE_B: return VK_COMPONENT_SWIZZLE_B;
    default: return VK_COMPONENT_SWIZZLE_A;
    }
}

// A view in STENCIL mode samples the stencil plane (TextureViewSetDepthStencilMode); otherwise depth wins. The
// translator declares every sampled image float and the shader takes the raw bits, as for integer formats (nxnative
// nvn_mtl.m).
VkImageAspectFlags vk_exec_view_aspect(const VkTexImage *img, const view_t *v, int hv) {
    if (hv && v->set_dsmode && v->dsmode == NVN_TEXTURE_DEPTH_STENCIL_MODE_STENCIL && (img->aspect & VK_IMAGE_ASPECT_STENCIL_BIT))
        return VK_IMAGE_ASPECT_STENCIL_BIT;
    return img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT     ? VK_IMAGE_ASPECT_DEPTH_BIT
           : img->aspect & VK_IMAGE_ASPECT_STENCIL_BIT ? VK_IMAGE_ASPECT_STENCIL_BIT
                                                       : VK_IMAGE_ASPECT_COLOR_BIT;
}

// Image views of registered textures, kept for their image's lifetime: made per command buffer they were created again
// every frame (vkCreateImageView took about 8% of the fight replay on the 7900X). Used under the texture lock, as
// vk_exec_image_gone is (destroy_tex), which hands the views of a destroyed image to the deferred release with it.
typedef struct ViewNode { struct ViewNode *next; ViewKey k; VkImageView view; } ViewNode;
static nvn_hmap view_of;                 // ViewKey -> VkImageView
static nvn_hmap views_by_image;          // VkImage -> its first ViewNode

// PokiNative: the UNORM and sRGB formats of the same bytes; a sampled view takes the view format the game set when it is the
// other one of such a pair (TOTK_VIEW_SRGB=0 keeps the image's). Violet renders the Pokedex and wardrobe models into an
// sRGB target and samples it through an RGBA8 UNORM view (no decode); read as sRGB they came out darker and too
// saturated (docs/progress.md 2026-11-03).
static int srgb_pair(VkFormat a, VkFormat b) {
    static const VkFormat p[][2] = {
        {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB}, {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB},
        {VK_FORMAT_A8B8G8R8_UNORM_PACK32, VK_FORMAT_A8B8G8R8_SRGB_PACK32},
        {VK_FORMAT_BC1_RGB_UNORM_BLOCK, VK_FORMAT_BC1_RGB_SRGB_BLOCK}, {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_FORMAT_BC1_RGBA_SRGB_BLOCK},
        {VK_FORMAT_BC2_UNORM_BLOCK, VK_FORMAT_BC2_SRGB_BLOCK}, {VK_FORMAT_BC3_UNORM_BLOCK, VK_FORMAT_BC3_SRGB_BLOCK},
        {VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_BC7_SRGB_BLOCK}};
    for (unsigned i = 0; i < sizeof p / sizeof *p; i++)
        if ((a == p[i][0] && b == p[i][1]) || (a == p[i][1] && b == p[i][0])) return 1;
    return 0;
}

static VkFormat sampled_format(const VkTexImage *img, const view_t *v, int hv) {
    static int on = -1;
    if (on < 0) on = rt_knob("VIEW_SRGB", "1");
    TexVkFormat b;
    if (!on || !hv || !v->set_format || !tex_vk_format(v->format, &b) || b.vk != b.ideal || !srgb_pair(img->format, b.vk))
        return img->format;
    return b.vk;
}

// An image view of a registered texture for a shader resource of type `rtype` (GfxShaderRes.type); VK_NULL_HANDLE when
// the image cannot serve it (the caller binds a stand-in). Texture lock held.
static VkImageView get_view(VkExec *ex, const VkTexImage *img, const view_t *v, int hv, uint16_t rtype, int storage) {
    VkImageViewType vt = res_view_type(rtype);
    int ms = (rtype & 0x200) != 0;
    if ((img->samples > 1) != ms || (storage && ms)) return VK_NULL_HANDLE;
    if (storage && !(img->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return VK_NULL_HANDLE;
    int cube = vt == VK_IMAGE_VIEW_TYPE_CUBE || vt == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    int ok = 0;
    switch (vt) {
    case VK_IMAGE_VIEW_TYPE_1D:
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY: ok = img->type == VK_IMAGE_TYPE_1D; break;
    case VK_IMAGE_VIEW_TYPE_3D: ok = img->type == VK_IMAGE_TYPE_3D; break;
    case VK_IMAGE_VIEW_TYPE_CUBE:
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY:
        ok = img->type == VK_IMAGE_TYPE_2D &&
             (img->view_type == VK_IMAGE_VIEW_TYPE_CUBE || img->view_type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY || img->cube_ok);
        break;
    default: ok = img->type == VK_IMAGE_TYPE_2D; break;
    }
    if (!ok) return VK_NULL_HANDLE;
    uint32_t l0 = hv && v->set_levels ? v->base_level : 0;
    if (l0 >= img->levels) return VK_NULL_HANDLE;
    uint32_t nl = hv && v->set_levels && v->nlevels ? v->nlevels : img->levels - l0;
    if (l0 + nl > img->levels) nl = img->levels - l0;
    if (storage) nl = 1;
    uint32_t y0 = 0, ny = 1;
    if (vt != VK_IMAGE_VIEW_TYPE_3D) {
        y0 = hv && v->set_layers ? v->min_layer : 0;
        if (y0 >= img->layers) return VK_NULL_HANDLE;
        uint32_t rest = hv && v->set_layers && v->nlayers ? v->nlayers : img->layers - y0;
        if (y0 + rest > img->layers) rest = img->layers - y0;
        if (vt == VK_IMAGE_VIEW_TYPE_1D || vt == VK_IMAGE_VIEW_TYPE_2D) ny = 1;
        else if (vt == VK_IMAGE_VIEW_TYPE_CUBE) ny = 6;
        else if (vt == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) ny = rest / 6 * 6;
        else ny = rest;
        if (!ny || y0 + ny > img->layers) return VK_NULL_HANDLE;
    }
    if (storage && cube) vt = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    uint32_t aspect = vk_exec_view_aspect(img, v, hv);
    uint8_t sw[4] = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A};
    if (!storage) {   // MNG nvn_mtl.m tex_swizzle_sel: view selectors replace the texture's, then the format remap
        memcpy(sw, hv && v->set_swizzle ? v->swz : img->swz, 4);
        if (img->alpha_one || img->chan[0])
            for (int i = 0; i < 4; i++) {
                if (img->alpha_one && sw[i] == NVN_TEXTURE_SWIZZLE_A) sw[i] = NVN_TEXTURE_SWIZZLE_ONE;
                else if (img->chan[0] && sw[i] >= NVN_TEXTURE_SWIZZLE_R && sw[i] <= NVN_TEXTURE_SWIZZLE_A)
                    sw[i] = img->chan[sw[i] - NVN_TEXTURE_SWIZZLE_R];
            }
    }
    uint32_t swz = (uint32_t)sw[0] | (uint32_t)sw[1] << 8 | (uint32_t)sw[2] << 16 | (uint32_t)sw[3] << 24;
    VkFormat vfmt = storage ? img->format : sampled_format(img, v, hv);
    ViewKey k = {img->image, vfmt, vt, aspect, l0, nl, y0, ny, swz};
    if (!view_of.klen) nvn_hm_init(&view_of, sizeof(ViewKey)), nvn_hm_init(&views_by_image, sizeof(VkImage));
    VkImageView found = (VkImageView)nvn_hm_get(&view_of, &k);
    if (found) return found;
    VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img->image, .viewType = vt,
                                .format = vfmt,
                                .components = {swz_of(sw[0]), swz_of(sw[1]), swz_of(sw[2]), swz_of(sw[3])},
                                .subresourceRange = {aspect, l0, nl, y0, ny}};
    VkImageViewUsageCreateInfo use = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,
                                      .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
    if (img->block_views) ci.pNext = &use;   // the image's COLOR_ATTACHMENT usage is its block views' (vk_texture.c)
    VkImageView view;
    if (vkCreateImageView(vk_ctx()->device, &ci, NULL, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
    ViewNode *n = malloc(sizeof *n);
    if (!n) rt_fatal("vk: out of memory");
    *n = (ViewNode){nvn_hm_get(&views_by_image, &img->image), k, view};
    nvn_hm_put(&views_by_image, &img->image, n);
    nvn_hm_put(&view_of, &k, (void *)view);
    return view;
}

// An attachment view of a registered texture, kept with its sampled views for the image's lifetime: made per command
// buffer, every render target's views were created again each frame (vkCreateImageView under vk_exec_pass_begin, 2%
// of the fight replay on the 7900X). Attachment keys carry a swizzle word no sampled key has (those hold four NVN
// selectors, each below 8). The texture lock guards the tables, as for get_view; vk_exec_pass_begin may already hold it.
VkImageView vk_exec_target_view(const VkTexImage *img, VkFormat format, VkImageViewType type, uint32_t aspect,
                                uint32_t level, uint32_t base, uint32_t layers, int blocks) {
    ViewKey k = {img->image, format, type, aspect, level, 1, base, layers, blocks ? 0xfffffffeu : 0xffffffffu};
    vk_texture_lock();
    if (!view_of.klen) nvn_hm_init(&view_of, sizeof(ViewKey)), nvn_hm_init(&views_by_image, sizeof(VkImage));
    VkImageView view = (VkImageView)nvn_hm_get(&view_of, &k);
    if (!view) {
        VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img->image,
                                    .viewType = type, .format = format, .subresourceRange = {aspect, level, 1, base, layers}};
        VkImageViewUsageCreateInfo use = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,
                                          .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
        if (blocks) ci.pNext = &use;   // not the BC image's sampling and transfer usages
        if (vkCreateImageView(vk_ctx()->device, &ci, NULL, &view) != VK_SUCCESS)
            rt_fatal("vk: render target view (format %d) could not be created", (int)format);
        ViewNode *n = malloc(sizeof *n);
        if (!n) rt_fatal("vk: out of memory");
        *n = (ViewNode){nvn_hm_get(&views_by_image, &img->image), k, view};
        nvn_hm_put(&views_by_image, &img->image, n);
        nvn_hm_put(&view_of, &k, (void *)view);
    }
    vk_texture_unlock();
    return view;
}

void vk_exec_image_gone(VkImage image) {
    vk_exec_bc_gone(image);
    if (!views_by_image.klen) return;
    for (ViewNode *n = nvn_hm_del(&views_by_image, &image), *next; n; n = next) {
        next = n->next;
        nvn_hm_del(&view_of, &n->k);
        vk_defer_view(n->view);
        free(n);
    }
}

// ---- program to shaders

// (program, stage, answers) -> shader, 4-way set-associative, most recently used first. A miss costs a SHA-256 of the
// whole shader code (gfx_shader.c req_init), slow on CPUs without SHA instructions: a field frame looks up ~3000 and
// the 2048-slot direct-mapped table this replaced missed 3% of them on conflicts.
#define SHADER_SETS 2048
#define SHADER_WAYS 4
typedef struct { uint64_t serial; int stage; int used; GfxShaderAnswers a; const GfxShader *s; } ShaderEnt;
static ShaderEnt shader_tab[SHADER_SETS][SHADER_WAYS];

static int find_stage_scan(const prog_t *p, int nvn_stage, const uint8_t **ctl, const uint8_t **code, uint32_t *len) {
    for (uint32_t i = 0; i < p->nstage && i < 6; i++) {
        const uint8_t *c = p->sd[i].control;
        if (!c || !p->sd[i].data) continue;
        uint32_t st;
        memcpy(&st, c + 0x714, 4);
        if ((int)st != nvn_stage) continue;
        memcpy(len, c + 0x704, 4);
        *ctl = c, *code = (const uint8_t *)(uintptr_t)p->sd[i].data;
        return 1;
    }
    return 0;
}

// Which shader of a program serves each NVN stage, and its code length, per program serial (new at every
// nvnProgramSetShaders): the scan reads two words of every stage's control block, cold guest cache lines, and runs
// several times a draw. Direct-mapped; a collision only scans again.
#define STAGEM_N 512
static struct { uint64_t serial; int8_t idx[6]; uint32_t len[6]; } stagem[STAGEM_N];

static int find_stage(const prog_t *p, int nvn_stage, const uint8_t **ctl, const uint8_t **code, uint32_t *len) {
    if (!p->serial || (unsigned)nvn_stage >= 6) return find_stage_scan(p, nvn_stage, ctl, code, len);
    typeof(stagem[0]) *m = &stagem[p->serial * 0x9E3779B97F4A7C15ull >> 55];
    if (m->serial != p->serial) {
        m->serial = p->serial;
        memset(m->idx, -1, sizeof m->idx);
        for (uint32_t i = 0; i < p->nstage && i < 6; i++) {
            const uint8_t *c = p->sd[i].control;
            if (!c || !p->sd[i].data) continue;
            uint32_t st;
            memcpy(&st, c + 0x714, 4);
            if (st < 6 && m->idx[st] < 0) m->idx[st] = (int8_t)i, memcpy(&m->len[st], c + 0x704, 4);
        }
    }
    int i = m->idx[nvn_stage];
    if (i < 0) return 0;
    *ctl = p->sd[i].control, *code = (const uint8_t *)(uintptr_t)p->sd[i].data, *len = m->len[nvn_stage];
    return 1;
}

// Texture and image types of a stage's first 32 slots, each kept with the handle and the generation and slot token it
// was looked up under: a slot is looked up again, a hash probe, only when the handle changed or its slot may resolve
// otherwise (slot_still).
static struct { uint64_t tex[32], img[32], ttok[32], itok[32]; uint32_t tgen[32], igen[32]; uint8_t tt[32], it[32]; } AC[6];

// vk_texture_slot_token of the slot a texture or image handle names; an empty handle always resolves to nothing.
static uint64_t token_of(uint64_t h) { return h ? vk_texture_slot_token((int)(h & 0xfffff)) : 1; }

// Whether what handle h resolved to under the global generation *egen and its slot token etok (both read before that
// lookup) still holds at global generation gen: nothing at all changed since, or not its slot (the token, read only when
// the global generation moved, about every 16 draws). A token hit moves *egen to gen.
static int slot_still(uint32_t *egen, uint64_t etok, uint64_t h, uint32_t gen) {
    if (*egen == gen) return 1;
    uint64_t t = token_of(h);
    if (!t || t != etok) return 0;
    *egen = gen;
    return 1;
}
static int shader_memo_on(void);

// The slots of (program, stage) whose types its translation reads (gfx_shader_slot_mask), learned from its first
// shader; ~0u while unknown. The types of other slots select the same shader, so answers_for leaves them zero instead
// of looking up all 64 handles. Direct-mapped by serial and stage; a collision only relearns.
#define SLOTM_N 4096
static struct { uint64_t serial; int st; uint32_t m; } slotm[SLOTM_N];

static uint32_t slotm_idx(uint64_t serial, int st) { return (uint32_t)((serial * 8 + (uint64_t)st) * 0x9E3779B97F4A7C15ull >> 52); }

static uint32_t slot_mask_of(uint64_t serial, int st) {
    const typeof(slotm[0]) *e = &slotm[slotm_idx(serial, st)];
    return serial && e->serial == serial && e->st == st ? e->m : ~0u;
}

static void slot_mask_learn(uint64_t serial, int st, const GfxShader *s) {
    if (!serial || slot_mask_of(serial, st) != ~0u) return;
    slotm[slotm_idx(serial, st)] = (typeof(slotm[0])){serial, st, gfx_shader_slot_mask(s)};
}

static uint8_t type_of_handle(uint64_t h) {   // texture lock held
    view_t v;
    int hv;
    const VkTexImage *img = h ? vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv) : NULL;
    return img ? (uint8_t)gfx_type_of(img, &v, hv) : 0;
}

// The answers of stage st for the slots in mask; the types of other slots stay zero.
static void answers_for(VkExec *ex, int st, const uint8_t *ctl, uint32_t mask, GfxShaderAnswers *a) {
    memset(a, 0, sizeof *a);
    if (st == NVN_STAGE_VS) vk_pipeline_answers(&ex->pipe, a, NULL);
    else if (st == NVN_STAGE_FS) vk_pipeline_answers(&ex->pipe, NULL, a);
    else
        for (int k = 0; k < 3; k++) {
            uint32_t l;
            memcpy(&l, ctl + 0x748 + 4 * k, 4);
            a->local[k] = (uint16_t)(l ? l : 1);
        }
    typeof(AC[0]) *c = &AC[st];
    // The generation and tokens are read before the lookups (one that creates an entry changes them) and unlocked: a
    // registration racing with them is ordered after this draw, and a slot stored under older ones is only looked up
    // again.
    uint32_t gen = vk_texture_slots_gen();
    int locked = 0, check = shader_memo_on() == 2;
    for (uint32_t m = mask; m; m &= m - 1) {
        int slot = __builtin_ctz(m);
        uint64_t h = ex->tex[st][slot], hi = ex->img[st][slot];
        int tmiss = c->tex[slot] != h || !c->ttok[slot] || !slot_still(&c->tgen[slot], c->ttok[slot], h, gen);
        int imiss = c->img[slot] != hi || !c->itok[slot] || !slot_still(&c->igen[slot], c->itok[slot], hi, gen);
        uint64_t tt = tmiss ? token_of(h) : 0, it = imiss ? token_of(hi) : 0;
        if ((tmiss || imiss || check) && !locked) vk_texture_lock(), locked = 1, BS.ac_miss++;
        if (tmiss) c->tt[slot] = type_of_handle(h), c->tex[slot] = h, c->ttok[slot] = tt, c->tgen[slot] = gen;
        if (imiss) c->it[slot] = type_of_handle(hi), c->img[slot] = hi, c->itok[slot] = it, c->igen[slot] = gen;
        if (check && (type_of_handle(h) != c->tt[slot] || type_of_handle(hi) != c->it[slot]))   // TOTK_SHADER_MEMO=check
            rt_fatal("vk_exec: kept texture types of stage %d slot %d differ from a lookup", st, slot);
        a->tex_type[slot] = c->tt[slot], a->img_type[slot] = c->it[slot];
    }
    if (locked) vk_texture_unlock();
}

// *present: the program has this stage. Returns NULL when it has not or the translation failed. pending (graphics
// stages, vk_pipeline_async_on): a shader not translated yet is queued and NULL returned with *pending = 1. await: a
// shader queued earlier is waited for (gfx_shader_await) instead.
static const GfxShader *shader_for(VkExec *ex, int st, int *present, int *pending, int await) {
    const uint8_t *ctl, *code;
    uint32_t len;
    *present = 0;
    if (pending) *pending = 0;
    if (!ex->prog || !find_stage(ex->prog, st, &ctl, &code, &len)) return NULL;
    *present = 1;
    GfxShaderAnswers a;
    uint64_t serial = ex->prog->serial;
    answers_for(ex, st, ctl, slot_mask_of(serial, st), &a);
    ShaderEnt *set = NULL;
    if (serial) {
        uint64_t h = (serial * 0x9E3779B97F4A7C15ull ^ (uint64_t)st) ^ nvn_hm_hash(&a, sizeof a);   // a is zero-padded
        set = shader_tab[(h ^ h >> 29) & (SHADER_SETS - 1)];
        for (int w = 0; w < SHADER_WAYS && set[w].used; w++) {
            ShaderEnt *e = &set[w];
            if (e->serial != serial || e->stage != st || memcmp(&e->a, &a, sizeof a)) continue;
            if (w) {   // to the front
                ShaderEnt hit = *e;
                memmove(&set[1], &set[0], w * sizeof *set);
                set[0] = hit;
            }
            return set[0].s;
        }
    }
    int gs = st == NVN_STAGE_VS ? GFX_STAGE_VS : st == NVN_STAGE_FS ? GFX_STAGE_FS : GFX_STAGE_CS;
    const GfxShader *s = await ? gfx_shader_await(gs, ctl, code, len, &a)
                       : pending && vk_pipeline_async_on() ? gfx_shader_get_async(gs, ctl, code, len, &a, pending)
                                                           : gfx_shader_get(gs, ctl, code, len, NULL, &a);
    if (pending && *pending) return NULL;
    if (s) slot_mask_learn(serial, st, s);
    if (!s) warn_once(W_SHADER, "a stage %d shader of program %llu failed to translate: draws with it are skipped", st,
                      (unsigned long long)serial);
    else if (set) {   // in front, the least recently used way drops out
        memmove(&set[1], &set[0], (SHADER_WAYS - 1) * sizeof *set);
        set[0] = (ShaderEnt){.serial = serial, .stage = st, .used = 1, .a = a, .s = s};
    }
    return s;
}

// ---- descriptors

static int nvn_stage_of(int gfx_stage) {
    return gfx_stage == GFX_STAGE_VS ? NVN_STAGE_VS : gfx_stage == GFX_STAGE_FS ? NVN_STAGE_FS : NVN_STAGE_CS;
}

static VkDescriptorBufferInfo zero_info(uint64_t max) {
    return (VkDescriptorBufferInfo){Z.zbuf, 0, max < ZERO_BYTES ? max : ZERO_BYTES};
}

// vk_mem_count, also kept per (class, use) while a graphics build runs (RS).
static void count_use(int cls, int use, uint64_t n) {
    vk_mem_count(cls, use, n);
    if (!RS.rec) return;
    for (int i = 0; i < RS.ncnt; i++)
        if (RS.cnt[i].cls == cls && RS.cnt[i].use == use) {
            RS.cnt[i].bytes += n;
            return;
        }
    if (RS.ncnt < (int)(sizeof RS.cnt / sizeof RS.cnt[0])) RS.cnt[RS.ncnt++] = (RsCount){cls, use, n};
    else RS.cnt_over = 1;
}

// A buffer descriptor for [addr, addr+size) of guest memory: its backing (a pool's VRAM mirror when it has one) when
// aligned, a copy in transient memory when the backing is host memory with an unaligned offset. 0 when neither works.
// written: the shader stores into it (a mirror's range goes back to guest memory at the end of the submission).
static int twin_dispatch;   // defined with its comment below
static int fs_desc;         // defined with its comment below
static uint32_t pc_vs, pc_fs;   // TOTK_PCIE_RANK: buffer bindings of the descriptor build that stay in imported memory
static int vs_shadow(VkDescriptorBufferInfo *out, VkBuffer src, VkDeviceSize off, VkDeviceSize n, uint64_t align);
static int vs_redirected;       // TOTK_VS_VRAM: this descriptor build bound a ring copy (the next draw builds again)
static int pc_stage;            // the NVN stage whose buffer bind_range binds (ubo_info, ssbo_info)

// TOTK_SKIP_FS draw descriptions: where a bound buffer lies (imported guest memory is read over PCIe)
static const char *where_of(uint64_t addr, VkBuffer used) {
    VkMemSpan sp;
    if (!vk_mem_resolve(addr, 1, &sp)) return "not backed";
    if (!sp.pool) return "device memory";
    return used == sp.buffer ? "IMPORTED guest memory" : "VRAM mirror";
}

static int bind_range(VkExec *ex, uint64_t addr, uint64_t size, uint64_t align, uint64_t max, int use, int written,
                      VkDescriptorBufferInfo *out) {
    VkMemSpan sp;
    if (!addr || !vk_mem_resolve(addr, 1, &sp)) return 0;
    uint64_t n = size && size < sp.avail ? size : sp.avail;
    if (n > max) n = max;
    if (!n) return 0;
    if (sp.offset % align == 0) {
        vk_mem_use_kind = use + (twin_dispatch ? VK_MUSE_N : 0);
        VkBuffer imported = sp.buffer;
        VK_MEM_USE_N(sp, n);
        if (sp.pool && sp.buffer == imported && !written && pc_stage != NVN_STAGE_FS && !twin_dispatch &&
            vs_shadow(out, sp.buffer, sp.offset, n, align))
            vs_redirected = 1;   // TOTK_VS_VRAM: a ring copy, made right before the draw
        else if (sp.pool && sp.buffer == imported) {   // TOTK_PCIE_RANK: read over PCIe
            if (pc_stage == NVN_STAGE_FS) pc_fs++;
            else pc_vs++;
        }
        *out = (VkDescriptorBufferInfo){sp.buffer, sp.offset, n};
        if (fs_desc)
            rt_log("vk_exec:   %s buffer: %llu bytes, %s", use == VK_MUSE_UBO ? "uniform" : use == VK_MUSE_SSBO ? "storage" : "other",
                   (unsigned long long)n, where_of(addr, sp.buffer));
        if (written) vk_mem_gpu_wrote(&sp, n), vk_usnap_drop(addr, n);
        count_use(sp.cls, use, n);
        VK_MEM_BOUND(sp);
        return 1;
    }
    if (sp.alloc) return 0;
    if (fs_desc) rt_log("vk_exec:   buffer of kind %d: %llu bytes, unaligned: copied into scratch memory", use, (unsigned long long)n);
    VkBuffer b;
    VkDeviceSize o;
    RS.volatile_ = 1;
    memcpy(scratch(ex, n, &b, &o), (const void *)(uintptr_t)addr, n);
    vk_mem_count(sp.cls, VK_MUSE_CPU_READ, n);
    vk_mem_count(VK_MCLS_SCRATCH, use, n);
    *out = (VkDescriptorBufferInfo){b, o, n};
    return 1;
}

static void c0_table(uint8_t *at, const p_bind_buf b[16]) {
    for (int r = 0; r < 16; r++) {
        uint64_t a = b[r].addr;
        uint32_t n = (uint32_t)b[r].size;
        memcpy(at + 16 * r, &a, 8);
        memcpy(at + 16 * r + 8, &n, 4);
    }
}

// The driver constant bank c0 as GLSLC-compiled shaders read it. Storage-buffer tables {u64 address, u32 size} every
// 16 bytes at 0x110 (vertex), 0x510 (fragment), 0x310 (compute): Ryujinx's GlobalToStorage fallback loads each
// candidate base from here and compares the global pointer against it. Compute: dispatch size at 0x200, the uniform
// buffer table at 0x210 + 16 r. Graphics: the largest point size (Maxwell's limit, GLSLC clamps gl_PointSize to it) at
// 0x610, the base instance at 0x644. Other stages: zeros. Unbound slots read zero, since the replay keeps them zero.
// Layout: nxnative dm/gfx/nvn/nvn_mtl.m (MIT).
void vk_c0_fill(uint8_t bank[VK_C0_BYTES], int stage, const p_bind_buf ssbo[16], const p_bind_buf ubo[16],
                const uint32_t dispatch[3], uint32_t base_instance) {
    memset(bank, 0, VK_C0_BYTES);
    int base = stage == NVN_STAGE_VS ? 0x110 : stage == NVN_STAGE_FS ? 0x510 : stage == NVN_STAGE_CS ? 0x310 : -1;
    if (base < 0) return;
    c0_table(bank + base, ssbo);
    if (stage == NVN_STAGE_CS) {
        memcpy(bank + 0x200, dispatch, 12);
        c0_table(bank + 0x210, ubo);
        return;
    }
    const float max_point = 2047.0f;
    memcpy(bank + 0x610, &max_point, 4);
    memcpy(bank + 0x644, &base_instance, 4);
}

static int c0_on(void) {   // TOTK_FIX_C0=0: c0 reads zeros instead of the driver constants
    static int on = -1;
    if (on < 0) {
        on = cfg_bool("TOTK_FIX_C0");
    }
    return on;
}

// c0 from replay scratch; a bank equal to the stage's previous one reuses its range, so it costs no copy.
static VkDescriptorBufferInfo c0_info(VkExec *ex, int st) {
    int k = st == NVN_STAGE_VS ? 0 : st == NVN_STAGE_FS ? 1 : 2;
    // vk_c0_fill reads the storage slots, and the uniform slots and dispatch size for compute or the base instance for
    // graphics: equal inputs give the same bank, so neither the fill nor the 2 KiB compare is needed.
    typeof(B.c0_in[0]) in;
    memset(&in, 0, sizeof in);
    memcpy(in.ssbo, ex->ssbo[st], sizeof in.ssbo);
    if (st == NVN_STAGE_CS) memcpy(in.ubo, ex->ubo[st], sizeof in.ubo), memcpy(in.dim, c0_dim, sizeof in.dim);
    else in.binst = c0_binst;
    if (B.c0_valid[k] && !memcmp(&in, &B.c0_in[k], sizeof in))
        return (VkDescriptorBufferInfo){B.c0_buf[k], B.c0_off[k], VK_C0_BYTES};
    B.c0_in[k] = in;
    uint8_t tmp[VK_C0_BYTES];
    vk_c0_fill(tmp, st, ex->ssbo[st], ex->ubo[st], c0_dim, c0_binst);
    if (!B.c0_valid[k] || memcmp(tmp, B.c0[k], VK_C0_BYTES)) {
        memcpy(scratch(ex, VK_C0_BYTES, &B.c0_buf[k], &B.c0_off[k]), tmp, VK_C0_BYTES);
        memcpy(B.c0[k], tmp, VK_C0_BYTES);
        B.c0_valid[k] = 1;
    }
    return (VkDescriptorBufferInfo){B.c0_buf[k], B.c0_off[k], VK_C0_BYTES};
}

// The buffer range limits, read once: the device's properties are a cold cache line on every binding of every draw.
static struct { uint64_t ubo_max, ubo_align, sbo_max, sbo_align; } LIM;

static void limits_init(void) {
    const VkPhysicalDeviceLimits *l = &vk_ctx()->props.limits;
    LIM.ubo_align = l->minUniformBufferOffsetAlignment, LIM.sbo_max = l->maxStorageBufferRange;
    LIM.sbo_align = l->minStorageBufferOffsetAlignment;
    __atomic_store_n(&LIM.ubo_max, l->maxUniformBufferRange, __ATOMIC_RELEASE);
}

static VkDescriptorBufferInfo ubo_info(VkExec *ex, int st, int slot) {
    pc_stage = st;
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    uint64_t max = LIM.ubo_max, align = LIM.ubo_align;
    VkDescriptorBufferInfo bi;
    if (slot == 0 && c0_on()) return c0_info(ex, st);
    if (slot == 1 && ex->prog) {   // compiler constants stored after the shader code
        const uint8_t *ctl, *code;
        uint32_t len, c1;
        if (find_stage(ex->prog, st, &ctl, &code, &len)) {
            memcpy(&c1, ctl + 0x700, 4);
            if (c1 < len && bind_range(ex, (uint64_t)(uintptr_t)code + c1, len - c1, align, max, VK_MUSE_UBO, 0, &bi))
                return bi;
        }
    } else if (slot >= 3 && slot - 3 < 18) {
        const p_bind_buf *b = &ex->ubo[st][slot - 3];
        if (b->size && vk_usnap_find(b->addr, b->size < max ? b->size : max, align, &bi)) {   // as of the submit call
            count_use(VK_MCLS_SCRATCH, VK_MUSE_UBO, bi.range);
            return bi;
        }
        if (bind_range(ex, b->addr, b->size, align, max, VK_MUSE_UBO, 0, &bi)) return bi;
    }
    return zero_info(max);
}

// The NVN slot of a storage binding. Ryujinx numbers a shader's storage buffers in the order it meets them
// (GfxShaderRes.slot); the NVN slot is the entry of the driver constant buffer c0 that holds the buffer's address
// (cbuf_slot 0, handle = word offset): 16-byte entries at byte 0x110 (vertex), 0x510 (fragment) and 0x310 (compute).
// A compute address at c0 0x210..0x30f is uniform block (offset - 0x210) / 16 read as storage: *ubo is set. -1: the
// address is not in c0 (the shader loads it from a user uniform block: ubo_ptr) or the stage has no known table.
// Mapping: MacNativeGames games/totk/tools/totk_xlate/Service.cs:206-222 @ b75be8cf (MIT, Copyright (c) 2026 jhaizhou).
static int ssbo_slot(const GfxShaderRes *r, int st, int *ubo) {
    *ubo = 0;
    if (r->cbuf_slot != 0) return -1;
    int off = r->handle * 4, base = st == NVN_STAGE_VS ? 0x110 : st == NVN_STAGE_FS ? 0x510 : st == NVN_STAGE_CS ? 0x310 : -1;
    if (st == NVN_STAGE_CS && off >= 0x210 && off < 0x310 && (off - 0x210) % 16 == 0) {
        *ubo = 1;
        return (off - 0x210) / 16;
    }
    return base >= 0 && off >= base && off < base + 0x100 && (off - base) % 16 == 0 ? (off - base) / 16 : -1;
}

// 1 when the shader loads the storage buffer's address from a user uniform block (cbuf_slot 3.., NVN uniform slot
// cbuf_slot - 3, byte offset handle * 4). The Depths terrain reads its vertices through one, about 500 draws a frame;
// with a zero buffer they collapse and the ground is missing. MacNativeGames resolves these the same way (NVN_RB_SBUFU,
// games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m @ b75be8cf).
static int ubo_ptr_res(const GfxShaderRes *r) {
    return r->cbuf_slot >= 3 && r->cbuf_slot - 3 < 18;
}

// The inline uniform updates of the submission being replayed, newest last (a ring of UPD_N). op_update_ub writes them
// into the buffer's GPU copy; guest memory gets them only from the write-back when the submission ends. The terrain
// rewrites its pointer block this way before every draw, all at one address, so ubo_ptr reads the latest update that
// covers the pointer, else memory. Payloads stay in the recorded command buffer for the whole replay.
#define UPD_N 4096
static struct {
    uint64_t fence;                      // the submission the entries belong to
    uint32_t n;                          // updates noted in it
    struct { uint64_t lo, hi; const uint8_t *data; } u[UPD_N];
} UPD;

static void upd_note(const VkExec *ex, const p_update_ub *u) {
    if (UPD.fence != ex->fence) UPD.fence = ex->fence, UPD.n = 0;
    UPD.u[UPD.n++ % UPD_N] = (typeof(UPD.u[0])){u->dst, u->dst + u->size, u->data};
}

// 1 when an update of this submission supplied [a, a+n).
static int upd_read(const VkExec *ex, uint64_t a, void *out, size_t n) {
    if (UPD.fence != ex->fence) return 0;
    for (uint32_t i = UPD.n, end = UPD.n > UPD_N ? UPD.n - UPD_N : 0; i-- > end;) {
        const typeof(UPD.u[0]) *e = &UPD.u[i % UPD_N];
        if (a >= e->hi || a + n <= e->lo) continue;
        if (a < e->lo || a + n > e->hi) return 0;   // partly covered: memory
        memcpy(out, e->data + (a - e->lo), n);
        return 1;
    }
    return 0;
}

// That address as the bound block holds it at this point of the replay; 0 when the block is unbound or too short. The
// block has no size field.
static uint64_t ubo_ptr(const VkExec *ex, int st, const GfxShaderRes *r) {
    const p_bind_buf *u = &ex->ubo[st][r->cbuf_slot - 3];
    uint64_t off = (uint64_t)r->handle * 4, a = 0;
    VkMemSpan sp;
    if (!u->addr || u->size < off + 8 || upd_read(ex, u->addr + off, &a, 8)) return a;
    if (vk_mem_resolve(u->addr + off, 8, &sp)) memcpy(&a, (const void *)(uintptr_t)(u->addr + off), 8);
    return a;
}

static int twin_dispatch;   // defined with its comment below
// ---- PokiNative TOTK_CAM_PROBE=1 (diagnostic, default off): where the scene camera's view-projection lives. A temporal
// anti-aliasing (DLAA, FSR 2) needs this frame's and the last frame's camera to make motion vectors from the depth. ZA
// Recomp (Pokémon Legends: Z-A, MIT; runtime/nvn/vulkan/exec.c mv_note_draw) takes it from the G-buffer draws (4+ colour
// targets): vertex uniform block c5 (NVN uniform slot 2), offset 0, rows. Violet likely shares that engine. Per draw with
// a depth target, every 16-byte offset of the first 1 KiB of each uniform block the vertex shader reads is checked for a
// perspective 4x4 matrix (finite, row 3's xyz not zero, not singular); per (colour targets, block, offset) the probe counts
// draws, distinct matrices in a frame and frames in which the frame's first one changed. Every 600 frames the leading ones
// go to the log with the field of view and aspect the matrix implies (for P x V with V a rotation and translation,
// |row1.xyz| / |row3.xyz| = cot(fov/2)). Only numbers: no matrix values.
#define CP_N 128
static struct {
    int ncolor, slot, off, col;          // key: colour targets of the pass, c[slot], byte offset, layout (1: columns)
    uint64_t draws, frames, changed;     // draws seen; frames it was seen in; frames whose first matrix differed
    uint32_t distinct, distinct_max;     // distinct matrices in the current frame; the most in one frame
    uint64_t hs[8];                      // hashes of this frame's matrices (up to 8: then "8+")
    int nhs;
    float first[16], prev[16];           // this frame's first matrix, the last frame's first one
    int has_first, has_prev;
    float fov, aspect;                   // from the latest frame's first matrix
    uint32_t w, h;                       // depth target size
} CP[CP_N];
static int cp_n;
// The game's last steps into the presented image (where a temporal anti-aliasing would replace its copy): per frame the
// draws into one colour target, consecutive ones with the same shader and target merged, each with the first texture
// it samples (tex_info_lookup notes it). At the report, the draws into the presented image and, from the first of them,
// the chain back: the draw that wrote the texture it samples, and so on.
#define FC_N 1024
static struct { const VkTexImage *dst, *src[4]; uint32_t fs, ntex, n, nsrc; uint8_t depth; } FC[FC_N];
static int fc_n, fc_cur = -1;
// c5 +0x180 of the G-buffer pass against +0: this frame's +0, last frame's +0, or neither, in frames the camera moved
static float cam0[16], cam180[16], cam0_prev[16];
static int cam_have, cam_have_prev;
static uint64_t cam_moved, cam_same_now, cam_same_prev, cam_neither;

static int cp_on(void) {
    static int on = -1;
    if (on < 0) {
        on = rt_knob("CAM_PROBE", "0");
        if (on) rt_log("cam_probe: looking for the scene camera in vertex uniform blocks (TOTK_CAM_PROBE=1)");
    }
    return on;
}

// Test BU (2026-11-08) found only blocks whose fov and aspect made no sense (171 deg, aspect 1.000 at 1920x1080), so a
// candidate must also have rows 0, 1 and 3 (xyz) orthogonal, as P x V has for a centred projection and a rotation, and
// both layouts are tried: rows as stored (col 0) and the transpose (col 1, the block holds columns).
static int cp_perspective(const float *in, int col, float *fov, float *aspect) {
    float m[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) m[4 * i + j] = col ? in[4 * j + i] : in[4 * i + j];
    for (int i = 0; i < 16; i++) if (!isfinite(m[i]) || fabsf(m[i]) > 1e7f) return 0;
    float r3 = sqrtf(m[12] * m[12] + m[13] * m[13] + m[14] * m[14]);
    if (r3 < 1e-6f) return 0;   // row 3 xyz zero: w does not depend on the position (orthographic, or not a matrix)
    float r0 = sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]) / r3, r1 = sqrtf(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]) / r3;
    if (r0 < 1e-3f || r1 < 1e-3f || r0 > 1e3f || r1 > 1e3f) return 0;
    float a0 = m[0] * m[5] - m[1] * m[4], a1 = m[0] * m[6] - m[2] * m[4], a2 = m[0] * m[7] - m[3] * m[4], a3 = m[1] * m[6] - m[2] * m[5],
          a4 = m[1] * m[7] - m[3] * m[5], a5 = m[2] * m[7] - m[3] * m[6], b0 = m[8] * m[13] - m[9] * m[12], b1 = m[8] * m[14] - m[10] * m[12],
          b2 = m[8] * m[15] - m[11] * m[12], b3 = m[9] * m[14] - m[10] * m[13], b4 = m[9] * m[15] - m[11] * m[13], b5 = m[10] * m[15] - m[11] * m[14];
    if (fabsf(a0 * b5 - a1 * b4 + a2 * b3 + a3 * b2 - a4 * b1 + a5 * b0) < 1e-9f) return 0;
    const float *r[3] = {m, m + 4, m + 12};
    for (int i = 0; i < 3; i++)
        for (int j = i + 1; j < 3; j++) {
            float d = r[i][0] * r[j][0] + r[i][1] * r[j][1] + r[i][2] * r[j][2];
            float li = sqrtf(r[i][0] * r[i][0] + r[i][1] * r[i][1] + r[i][2] * r[i][2]);
            float lj = sqrtf(r[j][0] * r[j][0] + r[j][1] * r[j][1] + r[j][2] * r[j][2]);
            if (fabsf(d) > 0.05f * li * lj) return 0;
        }
    *fov = 2.0f * atanf(1.0f / r1) * 57.29578f, *aspect = r1 / r0;
    return 1;
}

static void cp_draw(const VkExec *ex, const GfxShader *vs, const GfxShader *fs) {
    int nc = 0;
    for (int i = 0; i < 8; i++) nc += ex->color[i].image != VK_NULL_HANDLE;
    fc_cur = -1;
    if (nc == 1 && ex->color[0].img) {
        uint32_t id = 0;
        const GfxShaderRes *tr;
        if (fs) memcpy(&id, gfx_shader_input_id(fs), sizeof id);
        if (fc_n && FC[fc_n - 1].dst == ex->color[0].img && FC[fc_n - 1].fs == id) FC[fc_n - 1].n++;
        else if (fc_n < FC_N) {
            FC[fc_n] = (typeof(FC[0])){.dst = ex->color[0].img, .fs = id, .ntex = fs ? (uint32_t)gfx_shader_resources(fs, GFX_RES_TEX, &tr) : 0,
                                       .n = 1, .depth = ex->depth.image != VK_NULL_HANDLE};
            fc_cur = fc_n++;
        }
    }
    if (!ex->depth.image) return;
    if (nc >= 4 && !cam_have) {
        const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][2];
        VkMemSpan sp;
        if (u->addr && u->size >= 0x1c0 && vk_mem_resolve(u->addr, 0x1c0, &sp)) {
            if (!upd_read(ex, u->addr, cam0, 64)) memcpy(cam0, (const void *)(uintptr_t)u->addr, 64);
            if (!upd_read(ex, u->addr + 0x180, cam180, 64)) memcpy(cam180, (const void *)(uintptr_t)(u->addr + 0x180), 64);
            cam_have = 1;
        }
    }
    const GfxShaderRes *res;
    int n = gfx_shader_resources(vs, GFX_RES_UBO, &res);
    for (int k = 0; k < n; k++) {
        int slot = res[k].slot;
        if (slot < 3 || slot - 3 >= 18) continue;   // c0..c2: the driver's banks
        const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][slot - 3];
        if (!u->addr || u->size < 64) continue;
        uint64_t len = u->size < 1024 ? u->size : 1024;
        float buf[256];
        VkMemSpan sp;
        if (!upd_read(ex, u->addr, buf, len)) {
            if (!vk_mem_resolve(u->addr, len, &sp)) continue;
            memcpy(buf, (const void *)(uintptr_t)u->addr, len);
        }
        for (uint64_t off = 0; off + 64 <= len; off += 16) {
          for (int col = 0; col < 2; col++) {
            const float *m = buf + off / 4;
            float fov, aspect;
            if (!cp_perspective(m, col, &fov, &aspect)) continue;
            int e = 0;
            while (e < cp_n && (CP[e].ncolor != nc || CP[e].slot != slot || CP[e].off != (int)off || CP[e].col != col)) e++;
            if (e == cp_n) {
                if (cp_n == CP_N) continue;
                memset(&CP[e], 0, sizeof CP[e]);
                CP[e].ncolor = nc, CP[e].slot = slot, CP[e].off = (int)off, CP[e].col = col, cp_n++;
            }
            typeof(CP[0]) *c = &CP[e];
            c->draws++;
            c->w = ex->depth.width, c->h = ex->depth.height;
            if (!c->has_first) memcpy(c->first, m, 64), c->has_first = 1, c->fov = fov, c->aspect = aspect;
            uint64_t h = 1469598103934665603ull;
            for (int i = 0; i < 64; i++) h = (h ^ ((const uint8_t *)m)[i]) * 1099511628211ull;
            int seen = 0;
            for (int i = 0; i < c->nhs; i++) seen |= c->hs[i] == h;
            if (!seen) {
                c->distinct++;
                if (c->nhs < 8) c->hs[c->nhs++] = h;
            }
          }
        }
    }
}

// ---- PokiNative TOTK_CAM_HEIGHT=1 (diagnostic, default off): the camera's eye point and view direction per frame,
// read from the scene camera's uniform block the same way TOTK_CAM_PROBE locates it (the G-buffer pass's vertex
// block c5: the view-projection at +0, the projection at +0x80). The dip-fix arc (issue #60 follow-up) needs the
// camera's height through the throw. No game-object reads: the block the game hands the vertex shaders is read
// instead, crash-proof by construction.
// logs119 WITHDREW the P^-1 x VP decomposition: its "positions" leaked the projection's far-plane row (ch_vz(N+1)
// = -ch_w(N) held for frames) and contradicted the ground truth (f3200: the raw matrix jumps while the "position"
// barely moves). v21 logs convention-free candidates instead: the eye point is the null space of the view-
// projection - the point that projects to the origin - so E = column 3 resp. row 3 of VP^-1 divided by the shared
// element (one inverse gives both storage interpretations at once: inv(M)^T = inv(M^T)); the view direction is
// the camera's z axis, the third row resp. third column of the same inverse, negated. Which candidate is the real
// camera reads from the ground truth (thumbnails + the user's frame labels), not from a self-check.
// Per frame while a storm-guard window is open: eyeA/eyeB/dirA/dirB; the full 16-float matrix at the window's
// open edge and on any raw jump (>30% on any element vs the previous frame, tagged "jump"); a baseline every
// 600th frame. The same 20 floats feed the flight recorder (frames.tsv ch_r3x..ch_w, ch_eax..ch_dbz).
#define CH_N 20
float vk_cam_height_log[CH_N];
static float ch_vp[16], ch_vp_prev[16];
static int ch_have, ch_was_in, ch_prev_valid, ch_hold = -1, ch_holds, ch_pending_frame;

// v27f probe A support: the render camera UBO's guest address, noted per frame by ch_draw and matched in
// nvnCommandBufferUpdateUniformBuffer. The matrix reaches the UBO as INLINE update data (no guest staging
// buffer exists), so the producer to name is that API call's caller. Range-based: an update covering any
// byte of the 64-byte block matches.
#define CH_UBO_RING 16
static struct { uint64_t lo, hi; } ch_ubo_ring[CH_UBO_RING];
static int ch_ubo_pos;

void vk_cam_ubo_note(uint64_t addr) {
    if (!addr) return;
    ch_ubo_ring[ch_ubo_pos++ % CH_UBO_RING] = (typeof(ch_ubo_ring[0])){addr, addr + 64};
}

int vk_cam_ubo_match(uint64_t dst, uint64_t n) {
    for (int i = 0; i < CH_UBO_RING; i++)
        if (ch_ubo_ring[i].lo && dst < ch_ubo_ring[i].hi && dst + n > ch_ubo_ring[i].lo) return 1;
    return 0;
}

// v27h: who writes the render camera UBO (rides TOTK_CAM_HEIGHT=1, no new knob). The matrix reaches the block by
// direct CPU writes to the mapped memory (logs132: 8/8 discriminator reads found no inline update), so the producer
// is found by watching the UBO's pages (plat_write_watch) while a storm window is open: every write names the lifted
// function and the return address it wrote from. Host writes (the runtime's inline updates, the CAM_HEIGHT hold's
// write-back) count apart: no lifted function and no guest thread. The value scan owns the platform's one watch set
// when it arms (the bisect's word, TOTK_WATCH_ADDR), so the probe stays off while that is active, and it leaves the
// set alone at close when the value scan took over mid-window.
// v27i: logs133 named the delivery: a 544-byte copy from the camera object's own data block at +0x7c into the mapped
// UBO (f_700262da4c's call through the pool Map import, guest return main+0x262dab8), fired exactly at the artifact
// frame. The copy runs in a host import (fn 0), and the Cpu holds the call's arguments while it runs: x0 the UBO
// side, x1 the source block, x2 the size. The capture below records x1, and the next drain watches the source
// block's pages in turn (the four-page set has room) - the lifted code that writes the block is the pose producer.
#define CH_WW_MAX 24
#define CH_WW_COPY 0x220ull   // the UBO copy's size; only that call shape reveals a source
static struct { uint64_t fn, lr, addr; int64_t n; int said, src; } ch_ww_tab[CH_WW_MAX];
static int ch_ww_n, ch_ww_on, ch_ww_skipped, ch_ww_flood;
static volatile int ch_ww_lock;
static volatile int64_t ch_ww_host, ch_ww_lost, ch_ww_frame;
static volatile uint64_t ch_ww_src[2];   // the copy's source blocks, first-seen first
static volatile int ch_ww_src_n, ch_ww_src_np;
static int ch_ww_src_said[2], ch_ww_src_armed;
static volatile uint64_t ch_ww_src_pg[2];

// v27j: the source-side hold (TOTK_CAM_HOLD=1). The copy's fault fires before its first store retries, and the
// copy reads its blocks forward, so the handler can rewrite the source block with the last whole block that did
// not teleport the eye: the held pose then reaches the UBO through the game's own copy, and every consumer
// reading the camera object sees it too - not only the GPU. v27k holds the full 544 bytes the copy reads
// (logs135: a VP-only hold left the block's orientation fresh and the glitchy window still tore down 535
// textures) and treats a pose whose inverse fails (f3099: a singular float32 matrix reached the UBO) as
// teleport-class. Whether that keeps the window's teardown small is the next run's experiment; the dtor audit
// (TOTK_DTOR_CLAMP=2) names what still tears down. Two sources are tracked separately (the double-buffered
// pair), each with its own held block.
static uint8_t ch_src_blk[2][CH_WW_COPY];
static int ch_src_valid[2], ch_src_said;
static volatile int64_t ch_src_holds;
static volatile struct { float dist, from[3], to[3]; int bad; } ch_src_last;
static _Thread_local int ch_src_in_hold;
// v28a: the pose trace (TOTK_CAM_POSE_TRACE=1): the source block's pose is snapshotted at every
// in-window copy (the eye extracts logged), so a one-frame teleport names the producer - the copy
// happens right before the draw consumes the UBO, and the trace covers the copy-time pose. The
// trace fires inside the first ch_tp_ms of each window (the teleport lands early) under a line cap.
static int ch_tp_on;
static uint64_t ch_tp_ms;
static uint64_t ch_tp_ns;   // the current window's trace end bound (armed at the window's first copy)
static uint32_t ch_tp_n;    // the window's line counter

static int ch_inv(float *out, const float *m);   // general 4x4 inverse, defined below

// One trace line: the source block's pose as the eye/dir extracts (the same candidates the hold's
// classifier uses). Runs on the writing thread inside the exception handler - plat_mem_read and the
// logging only, no dispatch, no locks the hold path could deadlock on.
static void ch_tp_pose(uint64_t src, int slot, const float *m) {
    if (!ch_tp_on || !cmd_storm_guard_peek()) return;
    uint64_t now = plat_now_ns();
    if (now > ch_tp_ns) return;
    if (ch_tp_n >= 64) return;
    ch_tp_n++;
    float inv[16];
    if (!ch_inv(inv, m)) {
        rt_log("cam pose trace: src %016llx slot %d: no inverse (a degenerate matrix reached the source)",
               (unsigned long long)src, slot);
        return;
    }
    float eyea[3], eyeb[3], dira[3], dirb[3];
    eyea[0] = fabsf(inv[14]) > 1e-9f ? inv[2] / inv[14] : 0;
    eyea[1] = fabsf(inv[14]) > 1e-9f ? inv[6] / inv[14] : 0;
    eyea[2] = fabsf(inv[14]) > 1e-9f ? inv[10] / inv[14] : 0;
    eyeb[0] = fabsf(inv[11]) > 1e-9f ? inv[8] / inv[11] : 0;
    eyeb[1] = fabsf(inv[11]) > 1e-9f ? inv[9] / inv[11] : 0;
    eyeb[2] = fabsf(inv[11]) > 1e-9f ? inv[10] / inv[11] : 0;
    float nx = m[12], ny = m[13], nz = m[14], l = sqrtf(nx * nx + ny * ny + nz * nz);
    if (l > 1e-9f) dira[0] = nx / l, dira[1] = ny / l, dira[2] = nz / l;
    nx = m[3], ny = m[7], nz = m[11], l = sqrtf(nx * nx + ny * ny + nz * nz);
    if (l > 1e-9f) dirb[0] = nx / l, dirb[1] = ny / l, dirb[2] = nz / l;
    rt_log("cam pose trace: src %016llx slot %d eyeA %.1f,%.1f,%.1f eyeB %.1f,%.1f,%.1f "
           "dirA %.3f,%.3f,%.3f dirB %.3f,%.3f,%.3f",
           (unsigned long long)src, slot, (double)eyea[0], (double)eyea[1], (double)eyea[2],
           (double)eyeb[0], (double)eyeb[1], (double)eyeb[2], (double)dira[0], (double)dira[1],
           (double)dira[2], (double)dirb[0], (double)dirb[1], (double)dirb[2]);
}

static void ch_ww_hit(uint64_t a, uintptr_t rip, int write) {   // the writing thread, inside the exception handler
    (void)write;
    if (ch_src_in_hold) return;   // the hold's own store: not a game write, and it must not hold again
    plat_inc64(&ch_ww_frame);
    uint64_t fn = rt_lifted_function(rip);
    Cpu *c = kern_cpu();
    if (!fn && !c) { plat_inc64(&ch_ww_host); return; }
    uint64_t lr = c ? c->x[30] : 0;
    // a host call from lifted code: the Cpu holds the call's arguments, so a copy into the UBO names its source -
    // and (v27j) is the point where the fresh pose can be held back
    if (!fn && c) {
        uint64_t dst = c->x[0], n = c->x[2];
        if (n == CH_WW_COPY && dst <= a && a - dst < n) {
            uint64_t s = c->x[1];
            int slot = -1;
            for (int k = 0; k < ch_ww_src_n && k < 2; k++)
                if (__atomic_load_n(&ch_ww_src[k], __ATOMIC_RELAXED) == s) slot = k;
            for (;;) {   // claim a slot; two sources are kept, more are dropped
                int sn = __atomic_load_n(&ch_ww_src_n, __ATOMIC_RELAXED);
                if (slot >= 0 || sn >= 2) break;
                if (__atomic_compare_exchange_n(&ch_ww_src_n, &sn, sn + 1, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                    __atomic_store_n(&ch_ww_src[sn], s, __ATOMIC_RELAXED);
                    slot = sn;
                    break;
                }
            }
            if (ch_tp_on && cmd_storm_guard_peek()) {   // v28a: the window's first trace call arms the bound
                uint64_t now = plat_now_ns();
                if (now > ch_tp_ns) ch_tp_ns = now + ch_tp_ms, ch_tp_n = 0;
            }
            if (ch_hold && !ch_src_in_hold && slot >= 0) {
                uint8_t fresh[CH_WW_COPY];   // 544 bytes of handler stack
                if (!ch_src_valid[slot]) {   // first view: the whole block becomes the held pose
                    if (plat_mem_read(s, ch_src_blk[slot], CH_WW_COPY)) ch_src_valid[slot] = 1;
                } else if (plat_mem_read(s, fresh, CH_WW_COPY)) {
                    float inv[16], invp[16];
                    // A pose without an inverse is teleport-class (f3099: the producer emitted a singular
                    // float32 matrix, the holds' ch_inv failed and the garbage reached the UBO).
                    int ok = ch_inv(inv, (const float *)fresh) && inv[11] != 0.0f && isfinite(inv[11]) &&
                             fabsf(inv[11]) > 1e-20f;
                    int okp = ch_inv(invp, (const float *)ch_src_blk[slot]) && invp[11] != 0.0f &&
                              isfinite(invp[11]) && fabsf(invp[11]) > 1e-20f;
                    float eye[3] = {0}, peye[3] = {0}, d[3], dist = 0;
                    int teleport = !ok || !okp;
                    if (ok && okp) {
                        eye[0] = inv[8] / inv[11], eye[1] = inv[9] / inv[11], eye[2] = inv[10] / inv[11];
                        peye[0] = invp[8] / invp[11], peye[1] = invp[9] / invp[11], peye[2] = invp[10] / invp[11];
                        for (int k = 0; k < 3; k++) d[k] = eye[k] - peye[k];
                        dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                        // 32: the UBO-side hold's threshold - four times the largest legitimate eye movement
                        // measured inside the windows, forty times below the smallest anomaly. The write faults
                        // into ww_claim, which opens the page and lets the store retry; ch_src_in_hold keeps the
                        // re-entered hit from holding again. 8 holds: the same cap the UBO-side hold uses.
                        teleport = dist > 32.0f && isfinite(dist);
                    }
                    if (teleport && ch_src_holds < 8) {
                        ch_src_in_hold = 1;
                        memcpy((void *)(uintptr_t)s, ch_src_blk[slot], CH_WW_COPY);
                        ch_src_in_hold = 0;
                        ch_src_last.dist = dist, ch_src_last.bad = !(ok && okp);
                        for (int k = 0; k < 3; k++) ch_src_last.from[k] = peye[k], ch_src_last.to[k] = eye[k];
                        plat_inc64(&ch_src_holds);
                    } else if (!teleport) {
                        memcpy(ch_src_blk[slot], fresh, CH_WW_COPY);   // legitimate: becomes the held block
                    }
                }
                if (ch_tp_on && slot >= 0 && cmd_storm_guard_peek()) {   // v28a: the copy-time pose,
                    uint8_t tf[64];                                      // independent of the hold (the
                    if (plat_mem_read(s, tf, 64))                        // trace fires with CAM_HOLD=0 too
                        ch_tp_pose(s, slot, (const float *)tf);          // - the teleport frames are the
                }                                                        // readout, not the hold's side effect)
            }
        }
    }
    int is_src = 0;   // writes to the source block's pages (armed by the drain) are the pose producer's
    for (int k = 0; k < ch_ww_src_np; k++) is_src |= (a & ~0xFFFull) == ch_ww_src_pg[k];
    while (__atomic_exchange_n(&ch_ww_lock, 1, __ATOMIC_ACQUIRE)) {}
    int i = 0;
    while (i < ch_ww_n && !(ch_ww_tab[i].fn == fn && ch_ww_tab[i].lr == lr && ch_ww_tab[i].src == is_src)) i++;
    if (i == ch_ww_n && ch_ww_n < CH_WW_MAX) ch_ww_tab[ch_ww_n++] = (typeof(ch_ww_tab[0])){fn, lr, a, 0, 0, is_src};
    if (i < ch_ww_n) ch_ww_tab[i].n++;
    else plat_inc64(&ch_ww_lost);
    __atomic_store_n(&ch_ww_lock, 0, __ATOMIC_RELEASE);
}

static void ch_ww_flush(uint64_t frame) {   // the entries not reported yet; the log runs outside the spinlock
    int idx[CH_WW_MAX], ni = 0;
    while (__atomic_exchange_n(&ch_ww_lock, 1, __ATOMIC_ACQUIRE)) {}
    for (int i = 0; i < ch_ww_n; i++)
        if (ch_ww_tab[i].n && !ch_ww_tab[i].said) ch_ww_tab[i].said = 1, idx[ni++] = i;
    __atomic_store_n(&ch_ww_lock, 0, __ATOMIC_RELEASE);
    for (int k = 0; k < ni; k++) {
        char a[96], b[96];
        typeof(ch_ww_tab[0]) *e = &ch_ww_tab[idx[k]];
        if (e->src)
            rt_log("cam height: the UBO copy's source block written by f_%llx = %s, returns to %s (%lld x)",
                   (unsigned long long)e->fn, ldr_describe(e->fn, a, sizeof a), ldr_describe(e->lr, b, sizeof b),
                   (long long)e->n);
        else
            rt_log("cam height: the camera UBO written by f_%llx = %s, returns to %s (%lld x)",
                   (unsigned long long)e->fn, ldr_describe(e->fn, a, sizeof a), ldr_describe(e->lr, b, sizeof b),
                   (long long)e->n);
    }
    if (ch_src_holds != ch_src_said) {
        ch_src_said = (int)ch_src_holds;
        if (ch_src_last.bad)
            rt_log("cam height: f %llu source hold: the copy's fresh pose has no inverse (a degenerate matrix); "
                   "the previous block sits back in the source (%lld hold%s)",
                   (unsigned long long)frame, (long long)ch_src_holds, ch_src_holds == 1 ? "" : "s");
        else
            rt_log("cam height: f %llu source hold: the copy's fresh pose teleports the eye %.0f units "
                   "((%.1f,%.1f,%.1f) -> (%.1f,%.1f,%.1f)); the previous block sits back in the source (%lld hold%s)",
                   (unsigned long long)frame, (double)ch_src_last.dist, (double)ch_src_last.from[0],
                   (double)ch_src_last.from[1], (double)ch_src_last.from[2], (double)ch_src_last.to[0],
                   (double)ch_src_last.to[1], (double)ch_src_last.to[2], (long long)ch_src_holds,
                   ch_src_holds == 1 ? "" : "s");
    }
}

static void ch_ww_close(uint64_t frame, const char *why) {
    if (!ch_ww_on) return;
    ch_ww_on = 0;
    if (!value_scan_watch_active()) plat_write_watch(0, 0, NULL);   // the set is the value scan's if it took over
    ch_ww_flush(frame);
    rt_log("cam height: the camera UBO write watch off at f %llu (%s): %lld host writes, %d writers in lifted code%s",
           (unsigned long long)frame, why, (long long)ch_ww_host, ch_ww_n, ch_ww_lost ? ", table full" : "");
}

static void ch_ww_arm(void) {
    if (ch_ww_on || ch_ww_flood) return;
    if (value_scan_watch_active()) {
        if (!ch_ww_skipped)
            ch_ww_skipped = 1,
            rt_log("cam height: the camera UBO write watch stays off while the value scan watches a word");
        return;
    }
    // The ring holds the recent UBOs, the current one last: both pages of each block (a 544-byte block can cross a
    // page boundary), current first, then the older blocks (the double-buffered alternation), until the platform's
    // four-page cap stops the adds.
    uint64_t pages[2 * CH_UBO_RING];
    int np = 0;
    for (int k = 0; k < CH_UBO_RING; k++) {
        typeof(ch_ubo_ring[0]) *e = &ch_ubo_ring[(ch_ubo_pos - 1 - k + 2 * CH_UBO_RING) % CH_UBO_RING];
        if (!e->lo) continue;
        uint64_t pg[2] = {e->lo & ~0xFFFull, (e->hi - 1) & ~0xFFFull};
        for (int w = 0; w < 2; w++) {
            int dup = 0;
            for (int j = 0; j < np; j++) dup |= pages[j] == pg[w];
            if (!dup) pages[np++] = pg[w];
        }
    }
    if (!np) {
        rt_log("cam height: no camera UBO address seen yet, the write watch stays off this window");
        return;
    }
    rt_lifted_function(0);   // builds its table here, not inside the exception handler
    memset(ch_ww_tab, 0, sizeof ch_ww_tab);
    ch_ww_n = 0, ch_ww_host = 0, ch_ww_lost = 0, ch_ww_frame = 0;
    for (int k = 0; k < 2; k++) __atomic_store_n(&ch_ww_src[k], 0, __ATOMIC_RELAXED), ch_ww_src_said[k] = 0;
    ch_ww_src_n = 0, ch_ww_src_armed = 0, ch_ww_src_np = 0;
    for (int k = 0; k < 2; k++) ch_src_valid[k] = 0;
    ch_src_holds = 0, ch_src_said = 0;
    int armed = plat_write_watch(pages[0], 0, ch_ww_hit) ? 1 : 0;
    while (armed && armed < np && plat_write_watch_add(pages[armed])) armed++;
    ch_ww_on = armed > 0;
    rt_log("cam height: watching writes to %d of the %d camera UBO pages seen", armed, np);
}

static void ch_ww_drain(uint64_t frame) {   // before each present while the window is open
    if (!ch_ww_on) return;
    if (ch_ww_frame > 256) {   // a flood is not a camera update, and each write costs a fault: the watch comes off.
                               // 256: the pose producer writes the source block field by field, several faults a frame
        ch_ww_flood = 1;
        ch_ww_close(frame, "the writes flood");
        return;
    }
    ch_ww_flush(frame);
    // the copy's source blocks: name each once, then watch the first one's pages - its writer is the pose producer
    for (int k = 0; k < ch_ww_src_n && k < 2; k++) {
        uint64_t s = __atomic_load_n(&ch_ww_src[k], __ATOMIC_RELAXED);
        if (!s || ch_ww_src_said[k]) continue;
        ch_ww_src_said[k] = 1;
        char d[96];
        rt_log("cam height: the UBO copy (%llu bytes) reads %s", (unsigned long long)CH_WW_COPY,
               ldr_describe(s, d, sizeof d));
    }
    if (!ch_ww_src_armed && ch_ww_src_n && !value_scan_watch_active()) {
        uint64_t s = __atomic_load_n(&ch_ww_src[0], __ATOMIC_RELAXED);
        // the block's pages (the whole 544 bytes the copy reads): what the producer overwrites and the only pages
        // the hold's restore writes - a store into an unwatched page would fall through to the crash path
        uint64_t pg[2] = {s & ~0xFFFull, (s + CH_WW_COPY - 1) & ~0xFFFull};
        for (int k = 0; k < 2 && ch_ww_src_np < 2; k++) {
            if (k && pg[k] == pg[0]) continue;
            ch_ww_src_pg[ch_ww_src_np] = pg[k];   // recorded before the arm: a fault can only follow it
            if (plat_write_watch_add(pg[k])) ch_ww_src_np++;
        }
        ch_ww_src_armed = ch_ww_src_np > 0;
        if (ch_ww_src_armed)
            rt_log("cam height: watching writes to the copy's source block (%d page%s): its writer is the pose producer",
                   ch_ww_src_np, ch_ww_src_np > 1 ? "s" : "");
        else
            rt_log("cam height: no free watch slot for the copy's source block at %#llx", (unsigned long long)s);
    }
    ch_ww_frame = 0;
}

static int ch_on(void) {
    static int on = -1;
    if (on < 0) {
        on = rt_knob("CAM_HEIGHT", "0");
        if (on) rt_log("cam height: reading the scene camera's view-projection per frame (TOTK_CAM_HEIGHT=1)");
        const char *h = cfg_get("TOTK_CAM_HOLD");   // lenient: not a settings-table row
        ch_hold = h && *h && strcmp(h, "0") ? 1 : 0;
        if (ch_hold) rt_log("cam height: holding the previous pose when the eye teleports in a storm window, in the "
                            "UBO and in the camera object the copy reads (TOTK_CAM_HOLD=1)");
        const char *tp = cfg_get("TOTK_CAM_POSE_TRACE");   // lenient: not a settings-table row
        ch_tp_on = tp && *tp && strcmp(tp, "0") ? 1 : 0;
        const char *tpm = cfg_get("TOTK_CAM_POSE_TRACE_MS");
        ch_tp_ms = tpm && *tpm ? strtoull(tpm, NULL, 10) : 3000;
        if (ch_tp_on)
            rt_log("cam pose trace: snapshotting the copy's source block's pose at every in-window copy "
                   "for the first %llu ms of each window (TOTK_CAM_POSE_TRACE=1)",
                   (unsigned long long)ch_tp_ms);
    }
    return on;
}

static int ch_inv(float *out, const float *m);   // general 4x4 inverse, defined below

static void ch_draw(const VkExec *ex) {
    if (ch_have) return;                     // the frame's first G-buffer pass decides (as cam_probe's cam0 gate)
    int nc = 0;
    for (int i = 0; i < 8; i++) nc += ex->color[i].image != VK_NULL_HANDLE;
    if (nc < 4 || !ex->depth.image) return;   // the scene camera's G-buffer pass, as cam_probe and the TAA path gate it
    const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][2];
    VkMemSpan sp;
    if (!u->addr || u->size < 64) return;
    int from_update = upd_read(ex, u->addr, ch_vp, 64);
    if (!from_update) {
        if (!vk_mem_resolve(u->addr, 64, &sp)) return;
        memcpy(ch_vp, (const void *)(uintptr_t)u->addr, 64);
    }
    // v27g: which path supplied the matrix - the inline update (then probe A names the producer) or a direct
    // CPU write to the mapped memory (then the producer hunt moves to the write-watch/heap route). Capped,
    // in-window only.
    static int ch_reads;
    if (ch_reads < 8 && cmd_storm_guard_peek()) {
        ch_reads++;
        rt_log("cam height: matrix read from the %s (ubo %#llx, read %d)",
               from_update ? "inline update" : "mapped memory", (unsigned long long)u->addr, ch_reads);
    }
    for (int i = 0; i < 16; i++)
        if (!isfinite(ch_vp[i]) || fabsf(ch_vp[i]) > 1e12f) {
            ch_have = 0;
            return;
        }
    ch_have = 1;
    vk_cam_ubo_note(u->addr);
    if (cmd_storm_guard_peek()) {
        static uint64_t ubo_logged;
        if (ubo_logged != u->addr) {
            ubo_logged = u->addr;
            char d[96];
            ldr_describe(u->addr, d, sizeof d);
            rt_log("cam height: the render camera UBO at %s (binding size %llu)",
                   d, (unsigned long long)u->size);
        }
    }
    // The hold (TOTK_CAM_HOLD=1, inside the storm window only): the throw's camera cut produced ONE frame whose
    // view-projection sits ~1300 units from every neighbor (logs120 f3203: eye 4323/122/2220 between 3236/62/-981
    // and 3228/62/-981, then back - the game's own bad matrix, mirrored to the GPU here). Legitimate cuts rotate
    // in place (the eye moved at most 8 units across every measured cut); the anomaly is an eye teleport. When the
    // eye jumps past 32 units between frames inside the window, the previous frame's matrix is written back into
    // the uniform block BEFORE the draw consumes it: the GPU renders the old camera for that one frame (a 1-frame
    // lag during a cut is invisible), and the garbage viewpoint never reaches the screen. The storm the game's
    // CPU already scheduled is not affected - this removes the visual artifact, the combine hold removes the cost.
    if (ch_hold && cmd_storm_guard_peek() && ch_prev_valid) {
        float inv[16], invp[16], eye[3] = {0}, peye[3] = {0};
        // A matrix without an inverse is teleport-class (v27k, f3099: the producer emitted a singular float32
        // matrix, the inverse failed, no hold fired and the garbage reached the UBO).
        int ok = ch_inv(inv, ch_vp) && inv[11] != 0.0f && isfinite(inv[11]) && fabsf(inv[11]) > 1e-20f;
        int okp = ch_inv(invp, ch_vp_prev) && invp[11] != 0.0f && isfinite(invp[11]) && fabsf(invp[11]) > 1e-20f;
        float dist = 0;
        int teleport = !ok || !okp;
        if (ok && okp) {
            eye[0] = inv[8] / inv[11], eye[1] = inv[9] / inv[11], eye[2] = inv[10] / inv[11];
            peye[0] = invp[8] / invp[11], peye[1] = invp[9] / invp[11], peye[2] = invp[10] / invp[11];
            float d[3];
            for (int k = 0; k < 3; k++) d[k] = eye[k] - peye[k];
            dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            // 32: four times the largest legitimate eye movement measured inside the windows (8.3 units),
            // forty times below the smallest anomaly (1100). The guard runs before the GPU reads the block.
            teleport = dist > 32.0f && isfinite(dist);
        }
        if (teleport && ch_holds < 8) {
            memcpy(ch_vp, ch_vp_prev, sizeof ch_vp);   // the GPU renders the previous camera this frame
            memcpy((void *)(uintptr_t)u->addr, ch_vp, 64);
            memcpy(vk_cam_height_log + 0, ch_vp + 12, 12);
            vk_cam_height_log[3] = ch_vp[3], vk_cam_height_log[4] = ch_vp[7], vk_cam_height_log[5] = ch_vp[11];
            vk_cam_height_log[6] = ch_vp[15];
            ch_holds++;
            if (ok && okp)
                rt_log("cam height: f %llu hold: eye jumped %.0f units ((%.1f,%.1f,%.1f) -> (%.1f,%.1f,%.1f)); "
                       "the previous frame's matrix is rendered instead",
                       (unsigned long long)ch_pending_frame, (double)dist, (double)peye[0], (double)peye[1],
                       (double)peye[2], (double)eye[0], (double)eye[1], (double)eye[2]);
            else
                rt_log("cam height: f %llu hold: the fresh matrix has no inverse (a degenerate matrix); "
                       "the previous frame's matrix is rendered instead",
                       (unsigned long long)ch_pending_frame);
        }
    }
    memcpy(vk_cam_height_log + 0, ch_vp + 12, 12);   // row 3 xyz as read
    vk_cam_height_log[3] = ch_vp[3];                 // column 3 x
    vk_cam_height_log[4] = ch_vp[7];                 // column 3 y
    vk_cam_height_log[5] = ch_vp[11];                // column 3 z
    vk_cam_height_log[6] = ch_vp[15];                // the shared w
}

// One inverse of the view-projection carries both storage interpretations (inv(M)^T = inv(M^T)):
// - eyeA (column-vector convention, clip = M x): the eye maps to the view origin, so (e,1) = M^-1 P (0,0,0,1);
//   P's last column is (0,0,c,0) up to scale, and the homogeneous divide removes that scale: e = column 3 of
//   VP^-1 divided by its last element (inv[2], inv[6], inv[10] / inv[14]).
// - eyeB (row-vector convention, clip = x M, stored matrix = math transpose): the same reading transposed:
//   e = row 3 of VP^-1 divided by its last element (inv[8], inv[9], inv[10] / inv[11]).
// - dirA/dirB: the view direction is the near-plane normal - row 4 resp. column 4 of VP as read (the r3/c3
//   triples), normalized. Which candidate is the real camera reads from the ground truth (thumbnails and the
//   user's frame labels), not from a self-check; slot 19 says whether the inverse existed at all.
static int ch_inv(float *out, const float *m);   // general 4x4 inverse, defined below
static void ch_nullvec(void) {
    float inv[16];
    if (!ch_inv(inv, ch_vp)) {
        vk_cam_height_log[19] = 0;
        return;
    }
    float da = inv[14], db = inv[11];
    vk_cam_height_log[7] = fabsf(da) > 1e-9f ? inv[2] / da : 0;
    vk_cam_height_log[8] = fabsf(da) > 1e-9f ? inv[6] / da : 0;
    vk_cam_height_log[9] = fabsf(da) > 1e-9f ? inv[10] / da : 0;
    vk_cam_height_log[10] = fabsf(db) > 1e-9f ? inv[8] / db : 0;
    vk_cam_height_log[11] = fabsf(db) > 1e-9f ? inv[9] / db : 0;
    vk_cam_height_log[12] = fabsf(db) > 1e-9f ? inv[10] / db : 0;
    float nx = ch_vp[12], ny = ch_vp[13], nz = ch_vp[14], l = sqrtf(nx * nx + ny * ny + nz * nz);
    if (l > 1e-9f) {
        vk_cam_height_log[13] = nx / l, vk_cam_height_log[14] = ny / l, vk_cam_height_log[15] = nz / l;
    }
    nx = ch_vp[3], ny = ch_vp[7], nz = ch_vp[11], l = sqrtf(nx * nx + ny * ny + nz * nz);
    if (l > 1e-9f) {
        vk_cam_height_log[16] = nx / l, vk_cam_height_log[17] = ny / l, vk_cam_height_log[18] = nz / l;
    }
    vk_cam_height_log[19] = 1;
}

// General 4x4 inverse (cofactor method); 0 when singular.
static int ch_inv(float *out, const float *m) {
    float inv[16], det;
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (fabsf(det) < 1e-10f) return 0;
    float s = 1.0f / det;
    for (int i = 0; i < 16; i++) out[i] = inv[i] * s;
    return 1;
}

static void ch_line(const char *what, uint64_t frame) {
    rt_log("cam height: f %llu %s: r3 %.2f %.2f %.2f | c3 %.2f %.2f %.2f | w %.4g | eyeA %.1f %.1f %.1f | "
           "eyeB %.1f %.1f %.1f | dirA %.3f %.3f %.3f | dirB %.3f %.3f %.3f | inv %g",
           (unsigned long long)frame, what,
           vk_cam_height_log[0], vk_cam_height_log[1], vk_cam_height_log[2],
           vk_cam_height_log[3], vk_cam_height_log[4], vk_cam_height_log[5], vk_cam_height_log[6],
           vk_cam_height_log[7], vk_cam_height_log[8], vk_cam_height_log[9],
           vk_cam_height_log[10], vk_cam_height_log[11], vk_cam_height_log[12],
           vk_cam_height_log[13], vk_cam_height_log[14], vk_cam_height_log[15],
           vk_cam_height_log[16], vk_cam_height_log[17], vk_cam_height_log[18], vk_cam_height_log[19]);
}

static void ch_matrix_line(const char *what, uint64_t frame) {
    char m[256];
    char *p = m, *e = m + sizeof m;
    for (int i = 0; i < 16 && p < e; i++) p += snprintf(p, (size_t)(e - p), "%s%.9g", i ? " " : "", ch_vp[i]);
    rt_log("cam height: f %llu %s, vp = %s", (unsigned long long)frame, what, m);
}

// Any element that moved by more than 30% of its own magnitude (with an absolute floor tied to the matrix's
// scale, so subnoise elements cannot trigger): the cut-like discontinuities the storm frames aligned with.
static int ch_jump(void) {
    float mx = 0;
    for (int i = 0; i < 16; i++) {
        float a = fabsf(ch_vp[i]);
        if (a > mx) mx = a;
    }
    if (mx < 1e-6f) return 0;
    for (int i = 0; i < 16; i++) {
        float a = ch_vp[i], b = ch_vp_prev[i];
        float s = fabsf(a) > fabsf(b) ? fabsf(a) : fabsf(b);
        if (fabsf(a - b) > 0.30f * (s > mx * 1e-4f ? s : mx * 1e-4f)) return 1;
    }
    return 0;
}

// ---- v27d probe 2: the camera-position census (TOTK_CAM_HEIGHT=1). At each storm-window open, scan main's
// data+bss and the LOD-manager object for float triples matching the frame's eye (the static globals a
// distance comparison would read); per window frame re-check them: the field that tracks the one-frame
// teleport (moves > 32 units) is the logic-camera the v27b clamp targets.
#define CH_CENSUS_MAX 64
static struct { uint64_t addr; float v[3]; } ch_census[CH_CENSUS_MAX];
static int ch_census_n, ch_census_moves;
static uint64_t ch_census_base;

static int ch_rd64(uint64_t a, uint64_t *out) {
    RtMemoryInfo info;
    if (!a || a >= RT_ADDRESS_LIMIT || mem_query(a, &info) || !(info.perm & 1) ||
        a - info.base > info.size - 8)
        return 0;
    memcpy(out, (const void *)(uintptr_t)a, 8);
    return 1;
}

static int ch_plausible(float f) {
    return f > -1000000.0f && f < 1000000.0f;   // NaN fails both compares
}

static void ch_census_add(uint64_t addr, const float *p) {
    if (ch_census_n >= CH_CENSUS_MAX) return;
    ch_census[ch_census_n].addr = addr;
    ch_census[ch_census_n].v[0] = p[0], ch_census[ch_census_n].v[1] = p[1], ch_census[ch_census_n].v[2] = p[2];
    ch_census_n++;
}

static void ch_census_scan(uint64_t frame) {
    ch_census_n = 0, ch_census_moves = 0;
    const RtLoaded *main = ldr_module(0);
    if (!main || main->size < 0x343fd00) return;
    ch_census_base = main->base;
    const float *eye = &vk_cam_height_log[10];
    int overflow = 0;
    // main is mapped as several separate VMAs (text/rodata/data), so one mem_query never covers the image
    // (logs128: the single-query gate zeroed every scan before it started). Walk VMA by VMA and scan each
    // readable intersection; the perm check keeps every deref on mapped, readable memory.
    uint64_t lo = main->base + 0x343fc90, hi = main->base + main->size, a = lo;
    while (a < hi) {
        RtMemoryInfo info;
        if (mem_query(a, &info) || info.base > a) break;
        uint64_t vend = info.base + info.size;
        if (vend <= a) break;
        if (info.perm & 1) {
            // Per-page validation inside the VMA: a decommitted page inside an approved VMA is the prime
            // suspect for logs129's page-aligned fault inside this range (the session died before the census
            // could print). Validate each 4 KiB page before its floats are read; straddling triples are
            // skipped (census granularity tolerates it).
            uint64_t cur = a > lo ? a : lo, iend = vend < hi ? vend : hi;
            while (cur < iend) {
                uint64_t page = cur & ~0xfffull, pend = page + 0x1000 < iend ? page + 0x1000 : iend;
                RtMemoryInfo pinfo;
                if (mem_query(page, &pinfo) && pinfo.base <= page && page + 0x1000 <= pinfo.base + pinfo.size &&
                    (pinfo.perm & 1)) {
                    const float *p0 = (const float *)(uintptr_t)cur;
                    const float *p1 = (const float *)(uintptr_t)pend;
                    for (const float *p = p0; p + 3 <= p1; p++) {
                        if (!ch_plausible(p[0]) || !ch_plausible(p[1]) || !ch_plausible(p[2]) ||
                            fabsf(p[0] - eye[0]) > 2.0f || fabsf(p[1] - eye[1]) > 2.0f || fabsf(p[2] - eye[2]) > 2.0f)
                            continue;
                        if (ch_census_n < CH_CENSUS_MAX)
                            ch_census_add(main->base + (uint64_t)((uintptr_t)p - (uintptr_t)main->base), p);
                        else
                            overflow++;
                    }
                }
                cur = pend;
            }
        }
        a = vend;
    }
    // The LOD-manager object (sv_detail's chain): a manager-embedded camera position would not be a static.
    // (`a` from the VMA walk above is reused; it is dead by this point.) The whole 0x400 window must sit in
    // one readable region before the direct float reads.
    uint64_t m = 0;
    if (ch_rd64(main->base + 0x46d4e00, &a) && ch_rd64(a, &a) && ch_rd64(a + 0x38, &a) &&
        ch_rd64(a + 0x50, &m) && ch_rd64(m, &a) && a == main->base + 0x44a00b8) {
        RtMemoryInfo minfo;
        if (mem_query(m, &minfo) && minfo.base <= m && m + 0x400 <= minfo.base + minfo.size && (minfo.perm & 1)) {
            for (uint64_t off = 0; off + 12 <= 0x400; off += 4) {
                const float *p = (const float *)(uintptr_t)(m + off);
                if (!ch_plausible(p[0]) || !ch_plausible(p[1]) || !ch_plausible(p[2]) ||
                    fabsf(p[0] - eye[0]) > 2.0f || fabsf(p[1] - eye[1]) > 2.0f || fabsf(p[2] - eye[2]) > 2.0f)
                    continue;
                if (ch_census_n < CH_CENSUS_MAX)
                    ch_census_add(m + off, p);
                else
                    overflow++;
            }
        }
    }
    rt_log("cam height: census: %d candidates within 2 units of the eye at the window open f %llu%s",
           ch_census_n, (unsigned long long)frame, overflow ? " (cap reached, more exist)" : "");
}

static void ch_census_check(uint64_t frame) {
    if (!ch_census_n || !ch_census_base) return;
    for (int i = 0; i < ch_census_n; i++) {
        const float *p = (const float *)(uintptr_t)ch_census[i].addr;
        if (fabsf(p[0] - ch_census[i].v[0]) <= 32.0f && fabsf(p[1] - ch_census[i].v[1]) <= 32.0f &&
            fabsf(p[2] - ch_census[i].v[2]) <= 32.0f)
            continue;
        if (ch_census_moves < 40)
            rt_log("cam height: census: f %llu main+0x%llx moved %.1f %.1f %.1f -> %.1f %.1f %.1f",
                   (unsigned long long)frame,
                   (unsigned long long)(ch_census[i].addr - ch_census_base), ch_census[i].v[0],
                   ch_census[i].v[1], ch_census[i].v[2], (double)p[0], (double)p[1], (double)p[2]);
        ch_census_moves++;
        ch_census[i].v[0] = p[0], ch_census[i].v[1] = p[1], ch_census[i].v[2] = p[2];
    }
}

void vk_cam_height_frame(const tex_t *shown, uint64_t frame) {
    (void)shown;
    ch_pending_frame = (int)frame;   // the hold lines name the frame the matrix they held against arrived in
    if (!ch_on()) return;
    if (ch_have) {
        int in = cmd_storm_guard_peek();
        if (in || frame % 600 == 0) {
            ch_nullvec();
            if (in && !ch_was_in) {
                ch_census_scan(frame);
                ch_matrix_line("window open", frame);
                ch_ww_arm();
            } else if (in) {
                ch_census_check(frame);
                if (ch_prev_valid && ch_jump())
                    ch_matrix_line("jump", frame);
                else
                    ch_line("window", frame);
                ch_ww_drain(frame);
            } else
                ch_line("baseline", frame);
        }
        if (!in && ch_was_in) ch_ww_close(frame, "the window closed");
        ch_was_in = in;
        memcpy(ch_vp_prev, ch_vp, sizeof ch_vp_prev);
        ch_prev_valid = 1;
    }
    ch_have = 0;
}

static void fc_desc(char *b, size_t cap, const VkTexImage *t) {
    if (t) snprintf(b, cap, "%ux%u format %d, %u levels", t->width, t->height, (int)t->format, t->levels);
    else snprintf(b, cap, "nothing");
}

// From the presented image back: the draw runs into it (up to 8, in order), then the same for the largest texture the
// first of them samples, 4 levels deep. The first run into an image is where its content starts; the later ones draw over
// it (the HUD over the scene).
static void fc_report(uint64_t frame, const VkTexImage *shown) {
    char d[96];
    fc_desc(d, sizeof d, shown);
    rt_log("cam_probe: frame %llu: presented image %s; %d draw runs into one colour target this frame", (unsigned long long)frame, d, fc_n);
    const VkTexImage *img = shown;
    for (int level = 0; level < 4 && img; level++) {
        int first = -1, runs = 0;
        for (int i = 0; i < fc_n; i++) {
            if (FC[i].dst != img) continue;
            if (first < 0) first = i;
            if (runs++ >= 8) continue;
            char t[4][48] = {"", "", "", ""};
            for (uint32_t k = 0; k < FC[i].nsrc; k++)
                snprintf(t[k], sizeof t[k], " %ux%u/f%d/L%u", FC[i].src[k]->width, FC[i].src[k]->height, (int)FC[i].src[k]->format,
                         FC[i].src[k]->levels);
            rt_log("cam_probe:   level %d run %d: fragment shader %08x, %u draws, %u textures, %s, samples%s%s%s%s", level, i, FC[i].fs,
                   FC[i].n, FC[i].ntex, FC[i].depth ? "with depth" : "no depth", t[0], t[1], t[2], t[3]);
        }
        fc_desc(d, sizeof d, img);
        if (first < 0) { rt_log("cam_probe:   level %d: no draw into %s this frame (a copy or a dispatch fills it)", level, d); break; }
        rt_log("cam_probe:   level %d: %d runs into %s", level, runs, d);
        const VkTexImage *next = NULL;
        for (uint32_t k = 0; k < FC[first].nsrc; k++)
            if (!next || (uint64_t)FC[first].src[k]->width * FC[first].src[k]->height > (uint64_t)next->width * next->height)
                next = FC[first].src[k];
        img = next;
    }
}

void vk_cam_probe_frame(const tex_t *shown, uint64_t frame) {
    if (!cp_on()) return;
    if (cam_have) {
        if (cam_have_prev && memcmp(cam0, cam0_prev, 64)) {
            cam_moved++;
            if (!memcmp(cam180, cam0, 64)) cam_same_now++;
            else if (!memcmp(cam180, cam0_prev, 64)) cam_same_prev++;
            else cam_neither++;
        }
        memcpy(cam0_prev, cam0, 64), cam_have_prev = 1, cam_have = 0;
    }
    if (frame && frame % 600 == 0) {
        fc_report(frame, shown ? vk_texture_get(shown) : NULL);
        rt_log("cam_probe: c5 +0x180 in the %llu frames the camera moved: this frame's +0 %llu, last frame's +0 %llu, neither %llu",
               (unsigned long long)cam_moved, (unsigned long long)cam_same_now, (unsigned long long)cam_same_prev,
               (unsigned long long)cam_neither);
        cam_moved = cam_same_now = cam_same_prev = cam_neither = 0;
    }
    fc_n = 0, fc_cur = -1;
    for (int e = 0; e < cp_n; e++) {
        typeof(CP[0]) *c = &CP[e];
        if (!c->has_first) continue;
        c->frames++;
        if (c->has_prev && memcmp(c->prev, c->first, 64)) c->changed++;
        memcpy(c->prev, c->first, 64), c->has_prev = 1;
        if (c->distinct > c->distinct_max) c->distinct_max = c->distinct;
        c->has_first = 0, c->distinct = 0, c->nhs = 0;
    }
    if (!frame || frame % 600) return;
    int ord[CP_N];   // the entries by draws, most first
    for (int e = 0; e < cp_n; e++) ord[e] = e;
    for (int i = 0; i < cp_n; i++)
        for (int j = i + 1; j < cp_n; j++)
            if (CP[ord[j]].draws > CP[ord[i]].draws) { int t = ord[i]; ord[i] = ord[j]; ord[j] = t; }
    rt_log("cam_probe: frame %llu: %d candidates (perspective matrices in vertex uniform blocks of draws with depth)",
           (unsigned long long)frame, cp_n);
    for (int i = 0; i < cp_n && i < 12; i++) {
        typeof(CP[0]) *c = &CP[ord[i]];
        if (!c->draws) break;
        rt_log("cam_probe:   %d colour targets, c%d (NVN slot %d) +%#x %s: %llu draws in %llu frames, changed in %llu, "
               "at most %u%s distinct per frame, fov %.1f deg, aspect %.3f, depth %ux%u",
               c->ncolor, c->slot, c->slot - 3, c->off, c->col ? "columns" : "rows", (unsigned long long)c->draws, (unsigned long long)c->frames,
               (unsigned long long)c->changed, c->distinct_max, c->distinct_max >= 8 ? "+" : "", c->fov, c->aspect, c->w, c->h);
    }
    for (int e = 0; e < cp_n; e++) CP[e].draws = CP[e].frames = CP[e].changed = 0, CP[e].distinct_max = 0;
}

static int skip_describe;   // TOTK_SKIP_FS: storage blocks of the named shader still to log
// PokiNative TOTK_SKIP_MODE=raster (with TOTK_SKIP_FS): F9 keeps the named shader's draws but discards their rasterization,
// so their vertex work still runs and their fragment work does not (where a draw's cost lies: Violet's ground grass,
// docs/progress.md 2026-11-07). The next draw sets the dynamic state again.
static int skip_raster;     // the draw being prepared is to be rasterization-discarded
static int fs_desc;         // TOTK_SKIP_FS (declared above bind_range): the draw being prepared is one of the named fragment shader's first 8: its
                            // textures, state and size go to the log (numbers only)

// ---- PokiNative: TOTK_COMPUTE_VRAM (on by default since 2026-11-08; 0 turns it off). A dispatch's storage blocks in imported guest memory are reached over
// PCIe on every access: the weather particle shader spent 11 ms per frame so, and 0.02 ms in VRAM (docs/progress.md
// 2026-11-04). Giving the whole pool its mirror back brought the frame drops of hot chunks instead, so here only the
// block moves: the command buffer copies it from guest memory into a device-local ring right before the dispatch and
// the written ones back right after it. The dispatch sees the bytes guest memory holds at that point of the GPU's work,
// as it would reading them there, except for CPU writes during the dispatch itself.
#define CV_RING (8ull << 20)
#define CV_MAX_BLOCK (1ull << 20)
#define CV_BLOCKS 32
typedef struct {
    VkDescriptorBufferInfo *info;
    int move, written;
} CvBinding;
static VkBuffer cv_ring;
static VmaAllocation cv_alloc;
static uint64_t cv_used;
static struct { VkBuffer src; VkDeviceSize src_off, off, range; int written; } cv_b[CV_BLOCKS];
static int cv_n, cv_copied;
static uint64_t cv_total, cv_overlaps;

static int cv_on(void) {
    static int on = -1;
    if (on < 0) {
        on = rt_knob("COMPUTE_VRAM", "1");   // PokiNative: on by default since 2026-11-08 (test BT)
        if (on) {
            VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = CV_RING,
                                     .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                              VK_BUFFER_USAGE_TRANSFER_DST_BIT};
            VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
            if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &cv_ring, &cv_alloc, NULL) != VK_SUCCESS) on = 0;
            rt_log("vk_exec: %s (TOTK_COMPUTE_VRAM)", on ? "storage blocks of dispatches in guest memory are copied to VRAM around the dispatch"
                                                         : "no VRAM ring: dispatches read guest memory");
        }
    }
    return on;
}

// Keep the existing direct-import path for Windows and for explicit non-shadow Linux configurations.
// The batch below only addresses aliases of the Linux shadow-backed host buffer.
static void cv_shadow_direct(VkExec *ex, VkDescriptorBufferInfo *bi, const VkMemSpan *sp, uint64_t align, int written) {
    if (!sp->pool || bi->buffer != sp->buffer || bi->range > CV_MAX_BLOCK || cv_n == CV_BLOCKS) return;
    for (int i = 0; i < cv_n; i++) {
        if (cv_b[i].src != bi->buffer) continue;
        if (cv_b[i].src_off == bi->offset && cv_b[i].range == bi->range) {
            cv_b[i].written |= written;
            bi->buffer = cv_ring, bi->offset = cv_b[i].off;
            return;
        }
        if (bi->offset < cv_b[i].src_off + cv_b[i].range && cv_b[i].src_off < bi->offset + bi->range) {
            cv_overlaps++;
            return;
        }
    }
    uint64_t off = (cv_used + align - 1) & ~(align - 1);
    if (off + bi->range > CV_RING) off = 0;
    cv_used = off + bi->range;
    VkBufferCopy cp = {bi->offset, off, bi->range};
    vkCmdCopyBuffer(ex->cb, bi->buffer, cv_ring, 1, &cp);
    ex->recorded++;
    cv_b[cv_n].src = bi->buffer, cv_b[cv_n].src_off = bi->offset, cv_b[cv_n].off = off;
    cv_b[cv_n].range = bi->range, cv_b[cv_n].written = written;
    cv_n++;
    cv_copied = 1;
    cv_total++;
    bi->buffer = cv_ring, bi->offset = off;
}

// The source ranges and ring space have already been checked for the whole dispatch.
static void cv_shadow(VkExec *ex, VkDescriptorBufferInfo *bi, uint64_t align, int written) {
    for (int i = 0; i < cv_n; i++) {
        if (cv_b[i].src != bi->buffer) continue;
        if (cv_b[i].src_off == bi->offset && cv_b[i].range == bi->range) {   // the same block bound twice: one copy
            cv_b[i].written |= written;
            bi->buffer = cv_ring, bi->offset = cv_b[i].off;
            return;
        }
    }
    uint64_t off = (cv_used + align - 1) & ~(align - 1);
    cv_used = off + bi->range;
    VkBufferCopy cp = {bi->offset, off, bi->range};
    vkCmdCopyBuffer(ex->cb, bi->buffer, cv_ring, 1, &cp);
    ex->recorded++;
    cv_b[cv_n].src = bi->buffer, cv_b[cv_n].src_off = bi->offset, cv_b[cv_n].off = off;
    cv_b[cv_n].range = bi->range, cv_b[cv_n].written = written;
    cv_n++;
    cv_copied = 1;
    cv_total++;
    bi->buffer = cv_ring, bi->offset = off;
}

// Leave overlapping bindings in their original buffer so the dispatch sees the same bytes through each binding.
// Check even bindings that cannot move, including uniforms. Exact aliases can share one ring range.
static void cv_prepare(VkExec *ex, const CvBinding *bindings, int count) {
    uint64_t align = LIM.sbo_align < 4 ? 4 : LIM.sbo_align;
    uint64_t bytes = 0;
    uint32_t movable = 0;
    for (int i = 0; i < count; i++) {
        if (!bindings[i].move) continue;
        const VkDescriptorBufferInfo *a = bindings[i].info;
        int alias = 0;
        for (int j = 0; j < count; j++) {
            if (j == i) continue;
            const VkDescriptorBufferInfo *b = bindings[j].info;
            if (a->buffer != b->buffer || a->offset >= b->offset + b->range || b->offset >= a->offset + a->range)
                continue;
            if (bindings[j].move && a->offset == b->offset && a->range == b->range) continue;
            alias = 1;
            break;
        }
        if (alias) { cv_overlaps++; continue; }
        movable |= UINT32_C(1) << i;
        bytes = ((bytes + align - 1) & ~(align - 1)) + a->range;
    }
    if (!movable || bytes > CV_RING) return;
    // Wrap only between dispatches. Earlier dispatches finish with the ring before this one starts.
    if (((cv_used + align - 1) & ~(align - 1)) + bytes > CV_RING) cv_used = 0;
    for (int i = 0; i < count; i++)
        if (movable & (UINT32_C(1) << i)) cv_shadow(ex, bindings[i].info, align, bindings[i].written);
}

static void cv_barrier(VkExec *ex, VkPipelineStageFlags2 src, VkAccessFlags2 sa, VkPipelineStageFlags2 dst, VkAccessFlags2 da) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = src, .srcAccessMask = sa,
                           .dstStageMask = dst, .dstAccessMask = da};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(ex->cb, &di);
}

// After the dispatch's resources were bound: the copies finish before the shader reads.
static void cv_before(VkExec *ex) {
    if (!cv_copied) return;
    cv_barrier(ex, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
               VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    cv_copied = 0;
}

// After the dispatch: what it wrote goes back to guest memory. The next op's full barrier makes it visible.
static void cv_after(VkExec *ex) {
    if (!cv_n) return;
    int any = 0;
    for (int i = 0; i < cv_n; i++) any |= cv_b[i].written;
    if (any) {
        cv_barrier(ex, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                   VK_ACCESS_2_TRANSFER_READ_BIT);
        for (int i = 0; i < cv_n; i++) {
            if (!cv_b[i].written) continue;
            VkBufferCopy cp = {cv_b[i].off, cv_b[i].src_off, cv_b[i].range};
            vkCmdCopyBuffer(ex->cb, cv_ring, cv_b[i].src, 1, &cp);
            ex->recorded++;
        }
        cv_barrier(ex, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                   VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    }
    // A later dispatch may wrap the ring and overwrite blocks read by this dispatch.
    if (vk_mem_shadow_active())
        cv_barrier(ex, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                   VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    cv_n = 0;
    if (cv_total >= 36000) {
        rt_log("vk_exec: %llu storage blocks of dispatches moved to VRAM, %llu left in place for overlapping bindings",
               (unsigned long long)cv_total, (unsigned long long)cv_overlaps);
        cv_total = cv_overlaps = 0;
    }
}

static VkDescriptorBufferInfo ssbo_info(VkExec *ex, int st, const GfxShaderRes *r, int written, int *move) {
    pc_stage = st;
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    uint64_t max = LIM.sbo_max, align = LIM.sbo_align;
    VkDescriptorBufferInfo bi;
    int ubo, slot = ssbo_slot(r, st, &ubo);
    p_bind_buf up = {0};
    const p_bind_buf *b = NULL;
    if (slot >= 0 && slot < 16) b = ubo ? &ex->ubo[st][slot] : &ex->ssbo[st][slot];
    else if (ubo_ptr_res(r)) up.addr = ubo_ptr(ex, st, r), b = &up;   // size 0: up to the end of the backing
    if (b) {
        // vk_caps.c: shaders translated for sbuf_align address the buffer from its address rounded down to it.
        uint64_t lead = vk_caps.sbuf_align ? b->addr & (vk_caps.sbuf_align - 1) : 0;
        if (bind_range(ex, b->addr - lead, b->size ? b->size + lead : 0, align, max, ubo ? VK_MUSE_UBO : VK_MUSE_SSBO,
                       written, &bi)) {
            if (skip_describe > 0) {   // TOTK_SKIP_FS: where the shader's storage lies; a stay in imported memory is read over PCIe
                VkMemSpan sp;
                int have = vk_mem_resolve(b->addr - lead, 1, &sp);
                skip_describe--;
                rt_log("vk_exec:   storage block c%d+%#x: %llu bytes, %s, class %d, %s", r->cbuf_slot, r->handle * 4,
                       (unsigned long long)bi.range, written ? "written" : "read only", have ? sp.cls : -1,
                       !have ? "not backed" : !sp.pool ? "device memory" : bi.buffer == sp.buffer ? "IMPORTED guest memory" : "VRAM mirror");
            }
            if (move && bi.range <= CV_MAX_BLOCK && (bi.offset | bi.range) % 4 == 0) {
                VkMemSpan sp;
                *move = vk_mem_resolve(b->addr - lead, 1, &sp) && sp.pool && bi.buffer == sp.buffer;
            } else if (!vk_mem_shadow_active() && twin_dispatch && cv_on()) {
                VkMemSpan sp;
                if (vk_mem_resolve(b->addr - lead, 1, &sp)) cv_shadow_direct(ex, &bi, &sp, align, written);
            }
            if (written && bi.buffer != VK_NULL_HANDLE) vk_exec_note_written(ex, b->addr - lead, bi.range);
            return bi;
        }
        if (b->addr) warn_once(W_SSBO_ALIGN, "storage buffer %#llx is not backed or not aligned: a zero buffer is bound",
                               (unsigned long long)b->addr);
    } else {
        warn_once(W_SSBO_SLOT, "a storage buffer whose address is at c%d+%#x (stage %d) is not replayed: a zero buffer is bound",
                  r->cbuf_slot, r->handle * 4, st);
    }
    return zero_info(max);
}

// ---- feedback loops (maxwell.md 1.9, vk.h VkCtx.feedback)
// TotK's G-buffer and terrain shaders sample targets of the pass that renders them, at their own pixel, after earlier
// draws of the pass wrote them (albedo, normals, R32F linear depth). Maxwell reads see those writes; in Vulkan the read
// is undefined without a barrier, and on the RX 9070 it showed as dark screen-aligned blocks on the island ground
// and hid Tulin's sage spirit. Before a draw whose fragment shader samples an attachment of
// the open pass that a draw or clear of the pass wrote since the pass began or the last barrier:
// - VK_FEEDBACK_LAYOUT: the image is learned (VkTexImage.fb_learned; it has the feedback usage since its creation), the
//   pass restarts once with it in ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT, and from then on its passes attach it in that
//   layout, its descriptors carry that layout, the draws that sample it use a pipeline with the feedback flag
//   (VkPipeState.feedback) and a by-region barrier precedes such a draw.
// - VK_FEEDBACK_RESTART: the pass ends and restarts behind the full barrier (vk_exec_pass_begin).
static int in_fbl(const VkExec *ex, VkImage img) {
    for (int i = 0; i < ex->nfbl; i++)
        if (ex->fbl_img[i] == img) return 1;
    return 0;
}

// The image and the levels [l0, l1) and layers [a0, a1) a texture's view covers.
typedef struct { VkImage image; uint32_t l0, l1, a0, a1; } SubRange;

static SubRange sub_of(const VkTexImage *img, const view_t *v, int hv) {
    SubRange r = {img->image, 0, img->levels, 0, img->layers};
    if (hv && v->set_levels) r.l0 = v->base_level, r.l1 = v->base_level + (v->nlevels ? v->nlevels : img->levels);
    if (hv && v->set_layers) r.a0 = v->min_layer, r.a1 = v->min_layer + (v->nlayers ? v->nlayers : img->layers);
    return r;
}

// Attachment slots of the open pass (bit 8 depth) whose subresource r covers.
static uint32_t attached_as(const VkExec *ex, const SubRange *r) {
    uint32_t m = 0;
    if (!r->image) return 0;
    for (uint32_t i = 0; i < 9; i++) {
        const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
        if ((i < 8 && i >= ex->pass_ncolor) || t->image != r->image) continue;
        if (t->level < r->l0 || t->level >= r->l1) continue;
        if (!t->is3d && (t->base_layer + t->layers <= r->a0 || t->base_layer >= r->a1)) continue;
        m |= 1u << i;
    }
    return m;
}

// TOTK_TEX_MEMO (tex_info, feedback_scan): 0 off, 1 on, 2 (=check) computes every hit again and stops on a difference.
static int td_mode(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_value("TOTK_TEX_MEMO");
        on = !strcmp(e, "check") ? 2 : strcmp(e, "0") != 0;
    }
    return on;
}

// The subresource a texture handle samples, per handle, kept while its slot resolves the same (slot_still): a draw's
// texture bindings change the whole-scan memo below, but the handles they bind were mostly looked up before, in this
// pass or an earlier one. Direct-mapped.
#define FM_N 8192
static struct { uint64_t h, tok; uint32_t gen; SubRange r; } FM[FM_N];

static SubRange sampled_sub(uint64_t h) {   // texture lock held
    view_t v;
    int hv;
    const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv);
    return img ? sub_of(img, &v, hv) : (SubRange){0};
}

// Attachments of the open pass the fragment shader fs samples; kept while the shader, the texture bindings and the
// pass stay the same.
static uint32_t feedback_scan(VkExec *ex, const GfxShader *fs) {
    if (ex->fb_fs == fs && ex->fb_serial == ex->tex_serial && ex->fb_pass == ex->pass_serial) return ex->fb_sampled;
    const GfxShaderRes *res;
    int n = gfx_shader_resources(fs, GFX_RES_TEX, &res);
    uint32_t m = 0, gen = vk_texture_slots_gen();   // before any lookup
    int memo = td_mode(), locked = 0;
    for (int r = 0; r < n; r++)
        for (int k = 0; k < (res[r].count ? res[r].count : 1); k++) {
            int slot = res[r].slot + k;
            uint64_t h = slot >= 0 && slot < 128 ? ex->tex[NVN_STAGE_FS][slot] : 0;
            if (!h) continue;
            typeof(FM[0]) *f = &FM[(h * 0x9E3779B97F4A7C15ull) >> 51];
            if (memo && f->h == h && slot_still(&f->gen, f->tok, h, gen)) {
                if (memo == 2) {
                    if (!locked) vk_texture_lock(), locked = 1;
                    SubRange c = sampled_sub(h);
                    if (memcmp(&c, &f->r, sizeof c))
                        rt_fatal("vk_exec: feedback memo of handle %#llx differs from a lookup", (unsigned long long)h);
                }
                m |= attached_as(ex, &f->r);
                continue;
            }
            uint64_t tok = token_of(h);   // before the lookup
            if (!locked) vk_texture_lock(), locked = 1;
            SubRange sr = sampled_sub(h);
            m |= attached_as(ex, &sr);
            if (tok) *f = (typeof(*f)){.h = h, .tok = tok, .gen = gen, .r = sr};
            else f->h = 0;
        }
    if (locked) vk_texture_unlock();
    ex->fb_fs = fs, ex->fb_serial = ex->tex_serial, ex->fb_pass = ex->pass_serial, ex->fb_sampled = m;
    return m;
}

// ---- barrier tracking (vk_exec.h VkExec.hz_*): what a draw samples and whether it writes untracked memory
int vk_exec_hz_written(const VkExec *ex, VkImage img);   // vk_exec.c
void vk_exec_hz_read(VkExec *ex, VkImage img);

static int shader_writes(const GfxShader *s) {   // storage buffer writes or image stores
    if (!s) return 0;
    const GfxShaderRes *r;
    int n = gfx_shader_resources(s, GFX_RES_SSBO, &r);
    for (int i = 0; i < n; i++)
        if (r[i].flags & 1) return 1;
    n = gfx_shader_resources(s, GFX_RES_IMG, &r);
    for (int i = 0; i < n; i++)
        if (r[i].flags & 4) return 1;
    return 0;
}

// The images the vertex and fragment shaders sample or load, kept while the shaders, the bindings and the texture
// registrations stay the same.
static struct {
    const GfxShader *vs, *fs;
    uint32_t serial, slots, gen;
    int n, unknown, writes;
    VkImage img[64];
} HZ;

static void hz_scan(VkExec *ex, const GfxShader *vs, const GfxShader *fs) {
    uint32_t slots = vk_texture_slots_gen();   // before any lookup
    if (HZ.vs == vs && HZ.fs == fs && HZ.serial == ex->tex_serial && HZ.slots == slots) return;
    HZ.vs = vs, HZ.fs = fs, HZ.serial = ex->tex_serial, HZ.slots = slots, HZ.gen = ex->hz_gen - 1;
    HZ.n = HZ.unknown = 0;
    HZ.writes = shader_writes(vs) || shader_writes(fs);
    const GfxShader *sh[2] = {vs, fs};
    const int st[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
    vk_texture_lock();
    for (int k = 0; k < 2; k++) {
        if (!sh[k]) continue;
        for (int kind = GFX_RES_TEX; kind <= GFX_RES_IMG; kind++) {
            const GfxShaderRes *res;
            int n = gfx_shader_resources(sh[k], kind, &res);
            for (int r = 0; r < n; r++)
                for (int c = 0; c < (res[r].count ? res[r].count : 1); c++) {
                    int slot = res[r].slot + c, cap = kind == GFX_RES_TEX ? 128 : 32;
                    if (res[r].slot < 0 || slot >= cap) { HZ.unknown = 1; continue; }   // not a bound slot
                    uint64_t h = kind == GFX_RES_TEX ? ex->tex[st[k]][slot] : ex->img[st[k]][slot];
                    if (!h) continue;
                    VkImage img = sampled_sub(h).image;
                    if (!img) continue;
                    int seen = 0;
                    for (int i = 0; i < HZ.n && !seen; i++) seen = HZ.img[i] == img;
                    if (seen) continue;
                    if (HZ.n == 64) HZ.unknown = 1;
                    else HZ.img[HZ.n++] = img;
                }
        }
    }
    vk_texture_unlock();
}

// Before each draw (after its shaders are known): in a pass that began without a full barrier, a draw that samples an
// image written since the last full barrier restarts the pass behind one. Then the images it samples join the read
// list, and storage writes or transform feedback make the next pass take the full barrier.
void vk_exec_hazard_draw(VkExec *ex, const GfxShader *vs, const GfxShader *fs) {
    if (!vk_exec_track_on()) return;
    hz_scan(ex, vs, fs);
    if (ex->pass_deferred && ex->in_pass) {
        int hit = HZ.unknown;
        for (int i = 0; i < HZ.n && !hit; i++) hit = vk_exec_hz_written(ex, HZ.img[i]);
        if (hit) {
            ex->hz_other = VK_HZ_RESTART;   // the pass begins again behind the full barrier
            vk_exec_pass_end(ex);
            vk_exec_pass_begin(ex);
            ex->dirty |= VK_EXEC_DIRTY_ALL;
            vk_exec_frame.hz_restarts++;
        }
    }
    if (HZ.gen != ex->hz_gen) {
        for (int i = 0; i < HZ.n; i++) vk_exec_hz_read(ex, HZ.img[i]);
        if (HZ.unknown) ex->hz_rall = 1;
        HZ.gen = ex->hz_gen;
    }
    if (HZ.writes) VK_HZ_SET(ex, VK_HZ_DRAW_WRITES);
    if (ex->xfb_active) VK_HZ_SET(ex, VK_HZ_XFB);
}

// Before the pipeline lookup of a draw with fragment shader fs: learns and restarts as the mode says. Returns the
// sampled attachments in the feedback layout (the pipeline's feedback flag and feedback_barrier).
static uint32_t feedback_prepare(VkExec *ex, const GfxShader *fs) {
    int mode = vk_ctx()->feedback;
    if (mode == VK_FEEDBACK_OFF || !fs || !ex->in_pass) return 0;
    uint32_t m = feedback_scan(ex, fs);
    uint32_t d = m & ex->fb_dirty;
    if (d) vk_exec_frame.fb_draws++;
    if (d & ~(mode == VK_FEEDBACK_LAYOUT ? ex->fbl_mask : 0)) {
        if (mode == VK_FEEDBACK_LAYOUT)
            for (uint32_t i = 0; i < 9; i++) {
                const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
                if ((d >> i & 1) && t->img && t->img->fb_usage) ((VkTexImage *)t->img)->fb_learned = 1;
            }
        ex->hz_other = VK_HZ_RESTART;   // barrier tracking: the restart takes the full barrier
        vk_exec_pass_end(ex);
        vk_exec_pass_begin(ex);   // learned targets now in the feedback layout; the full barrier cleared fb_dirty
        vk_exec_frame.fb_restarts++;
    }
    return mode == VK_FEEDBACK_LAYOUT ? m & ex->fbl_mask : 0;
}

// By-region barrier inside the pass: earlier attachment writes become visible to this draw's fragment shader reads.
static void feedback_barrier(VkExec *ex) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                                           VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                           .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                           .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                           .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
                           .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(ex->cb, &di);
    ex->recorded++;
    ex->fb_dirty = 0;
    vk_exec_frame.fb_barriers++;
}

// Marks the attachments the draw with state s writes: colour targets with a nonzero effective write mask, depth with
// depth writes or the stencil test on.
static void feedback_written(VkExec *ex, const VkPipeState *s) {
    if (vk_ctx()->feedback == VK_FEEDBACK_OFF) return;
    if (ex->depth.image && !(ex->fb_dirty & 0x100) && ((s->ds.dt && s->ds.dw) || s->ds.st)) ex->fb_dirty |= 0x100;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++)
        if (ex->color[i].image && !(ex->fb_dirty >> i & 1) && vk_pipeline_target_wmask(s, (int)i)) ex->fb_dirty |= 1u << i;
}

static void tex_info_full(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate,
                          VkDescriptorImageInfo *out, VkImage *image);

// Sampled-texture descriptors per (handle, resource type, separate), kept while nothing they derive from changed: the
// slot's resolution and texture entry (slot_still) and the samplers (vk_sampler_gen); the layout is set again on every
// hit from the images in the feedback layout (in_fbl of the image kept with it). The first binding of a slot in a submission (vk_texture_epoch) still makes the slot lookup
// for its storage check; a re-upload writes the same image, so the descriptor stays. Draws bind the same textures
// thousands of times a frame (15,000 lookups a frame in the monsters fight); a hit skips the slot lookup, the view key
// with its hash probe and the sampler lookup. Storage images, which note their binding per submission, are
// not kept. Direct-mapped; texture lock held. TOTK_TEX_MEMO=0 turns it off; =check computes every hit again and stops
// on a difference.
#define TD_N 8192
_Alignas(64) static struct {
    uint64_t h, tok;
    uint32_t gen, epoch, sgen;
    uint16_t type;
    uint8_t separate, valid;
    VkImage image;
    VkDescriptorImageInfo out;
} TD[TD_N];

static void tex_info_lookup(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate,
                            VkDescriptorImageInfo *out) {
    if (fc_cur >= 0 && h && !storage && FC[fc_cur].nsrc < 4) {   // TOTK_CAM_PROBE: the first 4 textures this draw samples
        const VkTexImage *im = vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL);
        int dup = !im;
        for (uint32_t i = 0; i < FC[fc_cur].nsrc; i++) dup |= FC[fc_cur].src[i] == im;
        if (!dup) FC[fc_cur].src[FC[fc_cur].nsrc++] = im;
    }
    if (fs_desc && h) {   // TOTK_SKIP_FS: what the named shader's draws sample (texture lock held)
        view_t v;
        int hv;
        samp_par sp;
        const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv);
        int has_s = !storage && !separate && vk_sampler_params_locked((int)(h >> 20 & 0xfff), &sp);
        if (img)
            rt_log("vk_exec:   texture (type %#x%s): %ux%u, %u layers, %u levels (view levels %u+%u), Vulkan format %d, "
                   "%u samples; sampler %s min %d mag %d, lod %.2f..%.2f bias %.2f, aniso %.1f", r->type,
                   storage ? ", storage" : "", img->width, img->height, img->layers, img->levels,
                   hv && v.set_levels ? v.base_level : 0, hv && v.set_levels ? v.nlevels : img->levels, (int)img->format,
                   img->samples, has_s ? "" : "(none)", has_s ? sp.minf : -1, has_s ? sp.magf : -1, has_s ? sp.lod_min : 0.f,
                   has_s ? sp.lod_max : 0.f, has_s ? sp.lod_bias : 0.f, has_s ? sp.aniso : 0.f);
        else rt_log("vk_exec:   texture (type %#x): handle not registered", r->type);
    }
    int td_on = td_mode();
    VkImage image;
    if (!h || storage || !td_on) return tex_info_full(ex, r, h, storage, separate, out, &image);
    uint32_t gen = vk_texture_slots_gen(), ep = vk_texture_epoch(), sg = vk_sampler_gen();   // before any lookup
    // Fold the sampler ID into the texture slot. The hit test checks the full key.
    typeof(TD[0]) *m = &TD[(h ^ (h >> 13)) & (TD_N - 1)];
    if (m->valid && m->h == h && m->type == r->type && m->separate == separate && m->sgen == sg &&
        slot_still(&m->gen, m->tok, h, gen)) {
        if (m->epoch != ep) {   // the slot's first binding in this submission: only its storage check is due
            vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL);
            m->epoch = ep;
        }
        *out = m->out;
        out->imageLayout = m->image && ex->nfbl && in_fbl(ex, m->image) ? VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT
                                                                          : VK_IMAGE_LAYOUT_GENERAL;
        if (td_on == 2) {
            VkDescriptorImageInfo full;
            tex_info_full(ex, r, h, storage, separate, &full, &image);
            if (full.sampler != out->sampler || full.imageView != out->imageView || full.imageLayout != out->imageLayout)
                rt_fatal("vk_exec: texture descriptor memo of handle %#llx type %#x differs from a lookup",
                         (unsigned long long)h, r->type);
        }
        return;
    }
    uint64_t tok = token_of(h);   // before the lookup
    tex_info_full(ex, r, h, storage, separate, out, &image);
    *m = (typeof(*m)){.h = h, .tok = tok, .gen = gen, .epoch = ep, .sgen = sg, .type = r->type,
                      .separate = (uint8_t)separate, .valid = 1, .image = image, .out = *out};
}

static void tex_info_full(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate,
                          VkDescriptorImageInfo *out, VkImage *image) {
    int ms = (r->type & 0x200) != 0;
    *image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler samp = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
    if (h) {
        view_t v;
        int hv;
        const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv);
        if (img) view = get_view(ex, img, &v, hv, r->type, storage), *image = img->image;
        if (img && storage) vk_texture_storage_bound_locked(img);
        if (img && !storage && ex->nfbl && in_fbl(ex, img->image)) layout = VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT;
        if (!storage && !separate) {
            // A depth texture sampled without a compare reads one texel on the Switch, whatever the sampler's filter:
            // blending neighbouring depths puts reconstructed positions in mid-air at object edges (shadow masks).
            int sid = (int)(h >> 20 & 0xfff);
            int point = img && (img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && !(r->type & 0x400) &&
                        vk_exec_view_aspect(img, &v, hv) != VK_IMAGE_ASPECT_STENCIL_BIT;
            samp = point ? vk_sampler_point_by_id_locked(sid) : vk_sampler_by_id_locked(sid);
        }
    }
    if (!view && h) {   // PokiNative diagnostic: the shader names a texture, but a stand-in (black) is bound instead
        view_t v2;
        int hv2;
        const VkTexImage *im = vk_texture_by_id_locked((int)(h & 0xfffff), &v2, &hv2);
        static struct { uint16_t rtype; int itype, ivt; uint32_t layers; } seen[16];
        static int nseen, n_unreg;
        if (!im) {
            if (++n_unreg <= 3 || n_unreg % 10000 == 0)
                rt_log("vk_exec: a shader samples texture id %#x, which is not registered: stand-in bound (%d so far)",
                       (unsigned)(h & 0xfffff), n_unreg);
        } else {
            int fresh = 1;
            for (int i = 0; i < nseen && fresh; i++)
                fresh = !(seen[i].rtype == r->type && seen[i].itype == (int)im->type && seen[i].ivt == (int)im->view_type &&
                          seen[i].layers == im->layers);
            if (fresh && nseen < 16) {
                seen[nseen++] = (typeof(seen[0])){r->type, (int)im->type, (int)im->view_type, im->layers};
                rt_log("vk_exec: shader resource type %#x (view type %d%s) cannot use a texture of image type %d, view type "
                       "%d, %ux%u, %u layers, %u levels, view %s (layers %u+%u, levels %u+%u): stand-in bound",
                       r->type, (int)res_view_type(r->type), storage ? ", storage" : "", (int)im->type, (int)im->view_type,
                       im->width, im->height, im->layers, im->levels, hv2 ? "set" : "none",
                       hv2 && v2.set_layers ? v2.min_layer : 0, hv2 && v2.set_layers ? v2.nlayers : 0,
                       hv2 && v2.set_levels ? v2.base_level : 0, hv2 && v2.set_levels ? v2.nlevels : 0);
            }
        }
    }
    if (!view) {
        int di = dummy_index(res_view_type(r->type), ms);
        view = storage ? storage_dummy(di, r->format) : Z.img[di].view;
    }
    if (!samp) samp = r->type & 0x400 ? Z.samp_shadow : Z.samp;
    *out = (VkDescriptorImageInfo){separate || storage ? VK_NULL_HANDLE : samp, view, layout};
}

// ---- depth twins: colour images under a compare sampler in a compute shader
// TotK's compute passes sample an R32_SFLOAT texture through a shadow sampler. Maxwell compares any single-channel
// float or unorm texel; Vulkan only formats with SAMPLED_IMAGE_DEPTH_COMPARISON (VUID-vkCmdDispatch-None-06479), which
// AMD's drivers do not give R32_SFLOAT, so the result there is undefined. Such an image gets a depth twin of the same
// size and bits (R32_SFLOAT -> D32_SFLOAT, R16_UNORM -> D16_UNORM), copied through a buffer right before each dispatch
// that samples it (a dispatch is outside any render pass), and the dispatch samples the twin. Draws keep the colour
// image: a copy cannot go inside their pass. Design: Savage Wind Recomp runtime/nvn/vulkan/exec.c depth_twin_update
// (https://github.com/Revivedx/SavageWindRecomp, MIT); the code is ours. TOTK_DEPTH_TWIN=0: off.
#define TWINS 8
typedef struct { VkImage src, img; VmaAllocation mem; VkImageView view[2]; uint32_t w, h, layers; VkFormat fmt; } Twin;
static Twin twins[TWINS];
static unsigned twin_next;
static int twin_dispatch;                // op_dispatch*: the resources being bound are a dispatch's
static VkBuffer twin_buf;
static VmaAllocation twin_buf_mem;
static VkDeviceSize twin_buf_cap;

static void twin_free(void *arg) {   // completion thread, after the last submission that may sample it
    Twin *t = arg;
    VkCtx *c = vk_ctx();
    for (int k = 0; k < 2; k++)
        if (t->view[k]) vkDestroyImageView(c->device, t->view[k], NULL);
    vmaDestroyImage(c->vma, t->img, t->mem);
    free(t);
}

typedef struct { VkBuffer buf; VmaAllocation mem; } TwinBuf;
static void twin_buf_free(void *arg) {   // completion thread, after the last submission that may copy through it
    TwinBuf *b = arg;
    vmaDestroyBuffer(vk_ctx()->vma, b->buf, b->mem);
    free(b);
}

static VkFormat twin_format(const VkTexImage *img) {
    static int on = -1;
    if (on < 0) on = rt_knob("DEPTH_TWIN", "1");
    if (!on || (img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) || img->samples > 1 || img->depth > 1) return VK_FORMAT_UNDEFINED;
    VkFormat df = img->format == VK_FORMAT_R32_SFLOAT ? VK_FORMAT_D32_SFLOAT
                : img->format == VK_FORMAT_R16_UNORM  ? VK_FORMAT_D16_UNORM : VK_FORMAT_UNDEFINED;
    if (!df) return df;
    static int compares[2] = {-1, -1};   // per source format: the driver compares it as it is
    int i = df == VK_FORMAT_D16_UNORM;
    if (compares[i] < 0) {
        VkFormatProperties3 p3 = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        VkFormatProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &p3};
        vkGetPhysicalDeviceFormatProperties2(vk_ctx()->phys, img->format, &p2);
        compares[i] = (p3.optimalTilingFeatures & VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT) != 0;
        rt_log("vk_exec: %s under a compare sampler: %s", i ? "R16_UNORM" : "R32_SFLOAT",
               compares[i] ? "compared by the driver" : "sampled through a depth twin in compute passes");
    }
    return compares[i] ? VK_FORMAT_UNDEFINED : df;
}

static void twins_release(VkCtx *c) {
    for (int i = 0; i < TWINS; i++) {
        for (int k = 0; k < 2; k++)
            if (twins[i].view[k]) vkDestroyImageView(c->device, twins[i].view[k], NULL);
        if (twins[i].img) vmaDestroyImage(c->vma, twins[i].img, twins[i].mem);
    }
    memset(twins, 0, sizeof twins);
    if (twin_buf) vmaDestroyBuffer(c->vma, twin_buf, twin_buf_mem);
    twin_buf = VK_NULL_HANDLE, twin_buf_mem = NULL, twin_buf_cap = 0;
}

// The twin of img holding img's current texels, the copies recorded into ex->cb; NULL when img needs none or it cannot
// be made.
static Twin *twin_update(VkExec *ex, const VkTexImage *img) {
    VkFormat df = twin_format(img);
    if (!df) return NULL;
    VkCtx *c = vk_ctx();
    uint32_t bpp = df == VK_FORMAT_D32_SFLOAT ? 4 : 2, layers = img->layers ? img->layers : 1;
    VkDeviceSize bytes = (VkDeviceSize)img->width * img->height * layers * bpp;
    if (bytes > (64u << 20)) return NULL;
    if (bytes > twin_buf_cap) {   // one copy buffer, grown; the old one goes after the submission being recorded
        VkDeviceSize want = twin_buf_cap ? twin_buf_cap * 2 : 1u << 16;
        while (want < bytes) want *= 2;
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = want,
                                 .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        VkBuffer nb;
        VmaAllocation nm;
        if (vmaCreateBuffer(c->vma, &bi, &ai, &nb, &nm, NULL) != VK_SUCCESS) return NULL;
        if (twin_buf) {
            TwinBuf *old = malloc(sizeof *old);
            if (!old) rt_fatal("vk: out of memory (depth twin)");
            *old = (TwinBuf){twin_buf, twin_buf_mem};
            vk_completion_add(vk_sync_issued() + 1, twin_buf_free, old);
        }
        twin_buf = nb, twin_buf_mem = nm, twin_buf_cap = want;
    }
    Twin *t = NULL;
    for (int i = 0; i < TWINS && !t; i++)
        if (twins[i].img && twins[i].src == img->image && twins[i].w == img->width && twins[i].h == img->height &&
            twins[i].layers == layers && twins[i].fmt == df)
            t = &twins[i];
    if (!t) {
        t = &twins[twin_next++ % TWINS];
        if (t->img) {   // the submission being recorded may still sample the replaced twin
            Twin *old = malloc(sizeof *old);
            if (!old) rt_fatal("vk: out of memory (depth twin)");
            *old = *t;
            vk_completion_add(vk_sync_issued() + 1, twin_free, old);
        }
        *t = (Twin){.src = img->image, .w = img->width, .h = img->height, .layers = layers, .fmt = df};
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = df,
                                .extent = {img->width, img->height, 1}, .mipLevels = 1, .arrayLayers = layers,
                                .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ci, &ai, &t->img, &t->mem, NULL) != VK_SUCCESS) {
            *t = (Twin){0};
            return NULL;
        }
        for (int k = 0; k < 2; k++) {
            VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->img,
                                        .viewType = k ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, .format = df,
                                        .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, k ? layers : 1}};
            if (vkCreateImageView(c->device, &vi, NULL, &t->view[k]) != VK_SUCCESS) t->view[k] = VK_NULL_HANDLE;
        }
        static int nlog;
        if (nlog++ < 8)
            rt_log("vk_exec: depth twin %ux%ux%u %s for a compute pass's compare sampler", img->width, img->height,
                   layers, df == VK_FORMAT_D32_SFLOAT ? "D32_SFLOAT" : "D16_UNORM");
    }
    // The source's earlier writes and the twin's earlier readers before the copies; the twin's old texels are dropped.
    VkMemoryBarrier2 m0 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkImageMemoryBarrier2 ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .image = t->img, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, layers}};
    VkDependencyInfo d0 = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m0,
                           .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ib};
    vkCmdPipelineBarrier2(ex->cb, &d0);
    VkBufferImageCopy src = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, layers},
                             .imageExtent = {img->width, img->height, 1}};
    vkCmdCopyImageToBuffer(ex->cb, img->image, VK_IMAGE_LAYOUT_GENERAL, twin_buf, 1, &src);
    VkMemoryBarrier2 m1 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT};
    VkDependencyInfo d1 = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m1};
    vkCmdPipelineBarrier2(ex->cb, &d1);
    VkBufferImageCopy dst = {.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, layers},
                             .imageExtent = {img->width, img->height, 1}};
    vkCmdCopyBufferToImage(ex->cb, twin_buf, t->img, VK_IMAGE_LAYOUT_GENERAL, 1, &dst);
    // The twin's texels before the dispatch; the source's next writers and the buffer's next copy after these copies.
    VkMemoryBarrier2 m2 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo d2 = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m2};
    vkCmdPipelineBarrier2(ex->cb, &d2);
    ex->recorded += 5;
    return t;
}

// The image descriptor of slot h; in a dispatch, a compare-sampled colour image the driver cannot compare is swapped
// for its depth twin.
static void tex_info(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate, VkDescriptorImageInfo *out) {
    tex_info_lookup(ex, r, h, storage, separate, out);
    if (!twin_dispatch || storage || separate || !h || !(r->type & 0x400)) return;
    VkImageViewType vt = res_view_type(r->type);
    if (vt != VK_IMAGE_VIEW_TYPE_2D && vt != VK_IMAGE_VIEW_TYPE_2D_ARRAY) return;
    const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL);
    Twin *t = img ? twin_update(ex, img) : NULL;
    VkImageView v = t ? t->view[vt == VK_IMAGE_VIEW_TYPE_2D_ARRAY] : VK_NULL_HANDLE;
    if (v) out->imageView = v, out->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
}

static VkDescriptorSet alloc_set(VkExec *ex, VkDescriptorSetLayout layout) {
    CbRes *r = cb_res(ex);
    VkCtx *c = vk_ctx();
    for (int attempt = 0; attempt < 2; attempt++) {
        if (r->npools) {
            VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                              .descriptorPool = r->pools[r->npools - 1], .descriptorSetCount = 1,
                                              .pSetLayouts = &layout};
            VkDescriptorSet set;
            VkResult res = vkAllocateDescriptorSets(c->device, &ai, &set);
            if (res == VK_SUCCESS) return set;
            if (res != VK_ERROR_OUT_OF_POOL_MEMORY && res != VK_ERROR_FRAGMENTED_POOL) rt_fatal("vk: descriptor set allocation failed (%d)", (int)res);
        }
        static const VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4096}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2048},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4096}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1024},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1024}, {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 256},
            {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 256}};
        VkDescriptorPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 256,
                                         .poolSizeCount = sizeof sizes / sizeof sizes[0], .pPoolSizes = sizes};
        if (r->npools == r->cpools) r->pools = grow(r->pools, &r->cpools, sizeof *r->pools);
        VkDescriptorPool pool = VK_NULL_HANDLE;
        plat_mutex_lock(&spare_lock);
        if (nspare_pool) pool = spare_pool[--nspare_pool];
        plat_mutex_unlock(&spare_lock);
        if (!pool && vkCreateDescriptorPool(c->device, &pi, NULL, &pool) != VK_SUCCESS) rt_fatal("vk: descriptor pool failed");
        r->pools[r->npools++] = pool;
    }
    rt_fatal("vk: descriptor set allocation failed twice");
    return VK_NULL_HANDLE;
}

static void support_in(const VkExec *ex, float in[3]) {   // what support_fill reads: viewport size, point size
    in[0] = ex->in_pass && ex->has_vp ? ex->vp[0][2] : (float)ex->pass_w;
    in[1] = ex->in_pass && ex->has_vp ? ex->vp[0][3] : (float)ex->pass_h;
    in[2] = ex->point_size > 0 ? ex->point_size : 1.0f;
}

static void support_fill(uint8_t *b, float w, float h, float point_size) {
    memset(b, 0, SUPPORT_BYTES);
    float inv[4] = {w > 0 ? 2.0f / w : 0, h > 0 ? 2.0f / h : 0, 0, 0}, size[4] = {w, h, 0, 0};
    memcpy(b + 144, inv, 16);
    memcpy(b + 160, size, 16);
    const float one = 1.0f;
    memcpy(b + 1392, &point_size, 4);   // point_size (translator patch 0008): vertex shaders that write none output it
    for (int i = 0; i < 73; i++) memcpy(b + 192 + 16 * i, &one, 4);   // render scale 1: the host renders at guest size
}

// TOTK_BIND_STATS=1: bindings and descriptors per draw of each stage (Task 2.2's choice of the pushed stage), and how
// often a draw repeats the previous one, logged every 20000 draws: pushes recorded and skipped, allocated sets written
// and reused, stage texture-type recomputations (answers_for), draws with the previous draw's program, bound state
// and textures (shaders and pipeline would be the same) and those that also have its buffers and viewport (all
// descriptors would be the same). BS is declared beside DS.
static int bind_stats_on(void) {
    if (BS.on < 0) {
        const char *e = cfg_get("TOTK_BIND_STATS");
        BS.on = e && *e && strcmp(e, "0");
    }
    return BS.on;
}

static void bind_stats(const VkPipeInfo *info) {
    if (!bind_stats_on() || info->bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS) return;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        int fs = info->n_sets > 1 ? b->set : !(b->stages & VK_SHADER_STAGE_VERTEX_BIT);
        BS.bind[fs]++, BS.desc[fs] += b->count ? b->count : 1;
    }
    if (++BS.draws % 20000 == 0) {
        double d = (double)BS.draws;
        rt_log("vk_exec: per draw over %llu draws: vertex %.2f bindings %.2f descriptors, fragment %.2f bindings %.2f descriptors",
               (unsigned long long)BS.draws, BS.bind[0] / d, BS.desc[0] / d, BS.bind[1] / d, BS.desc[1] / d);
        rt_log("vk_exec: per draw: pushes %.3f skipped %.3f, sets written %.3f reused %.3f, texture types %.3f; "
               "same program and state as the draw before %.3f, also same buffers %.3f; descriptor builds skipped %.3f",
               BS.push / d, BS.push_skip / d, BS.set_new / d, BS.set_reuse / d, BS.ac_miss / d, BS.same_prog / d,
               BS.same_all / d, BS.bind_skip / d);
    }
}

// The bound state a draw reads, compared with the previous draw's (TOTK_BIND_STATS only).
static void repeat_stats(const VkExec *ex, const VkPipeInfo *info) {
    static struct {
        const prog_t *prog;
        VkPipeState pipe;
        uint64_t tex[2][128], img[2][32];
        const VkPipeInfo *info;
        p_bind_buf ubo[2][18], ssbo[2][16];
        float vp[6], point_size;
    } last, cur;
    if (!bind_stats_on()) return;
    memset(&cur, 0, sizeof cur);
    cur.prog = ex->prog, cur.pipe = ex->pipe, cur.info = info;
    const int st[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
    for (int k = 0; k < 2; k++) {
        memcpy(cur.tex[k], ex->tex[st[k]], sizeof cur.tex[k]), memcpy(cur.img[k], ex->img[st[k]], sizeof cur.img[k]);
        memcpy(cur.ubo[k], ex->ubo[st[k]], sizeof cur.ubo[k]), memcpy(cur.ssbo[k], ex->ssbo[st[k]], sizeof cur.ssbo[k]);
    }
    memcpy(cur.vp, ex->vp[0], sizeof cur.vp), cur.point_size = ex->point_size;
    size_t prog_part = offsetof(typeof(cur), info);
    if (!memcmp(&cur, &last, prog_part)) {
        BS.same_prog++;
        if (!memcmp((const char *)&cur + prog_part, (const char *)&last + prog_part, sizeof cur - prog_part)) BS.same_all++;
    }
    last = cur;
}

static int push_skip_on(void) {   // TOTK_PUSH_SKIP=0: every graphics draw pushes its set again
    static int on = -1;
    if (on < 0) {
        on = cfg_bool("TOTK_PUSH_SKIP");
    }
    return on;
}

// A graphics draw whose descriptor inputs equal the previous graphics draw's in this command buffer skips building its
// sets: every write would be the same, the push would be skipped and the allocated set reused without a bind (about a
// quarter of field and monsters2 draws, TOTK_BIND_STATS). The inputs, compared and stored in place, are what
// bind_resources and its helpers read beyond the pipeline info's fixed bindings and Z's stand-ins:
// - the info (bindings, layouts), the program and its serial (the compiler-constant range of UBO slot 1);
// - vk_texture_slots_gen, vk_texture_epoch (a slot's image, view and once-per-submit storage check), vk_sampler_gen;
// - vk_mem_gen (buffer and offset of a span, mirror creation and per-submission sync);
// - the images in the feedback layout (the sampled layout);
// - per binding: the support inputs, c0's storage table and base instance, the bound uniform and storage ranges, the
//   texture and image handles (RsList; compared only when a bind op ran since the last draw, bind_gen);
// - storage buffer addresses read from user uniform blocks (RsList.p, ubo_ptr): compared on every draw, since the
//   block's contents change without a bind op.
// The side effects of a build repeat as no-ops in the same command buffer and submission: c0 and support buffers kept
// in B, note_written's ranges, vk_mem_gpu_wrote's write-backs, the per-submission mirror sync and dirty census note,
// the views cached per submission. The census counts are added again. A build that copied guest bytes into transient
// memory (an unaligned host range) is never skipped after: the copy may differ. B.res_valid says the sets bound hold
// the last build; vk_exec_draw_new_cb's memset clears it, and every build clears it until it ends.
// TOTK_BIND_SKIP=0 builds every draw; =check builds every draw and stops when a draw with equal inputs gets other
// writes, census counts or descriptor commands.
static int bind_skip_on(void) {
    if (RS.on < 0) {
        const char *e = cfg_value("TOTK_BIND_SKIP");
        RS.on = !strcmp(e, "check") ? 2 : strcmp(e, "0") != 0;
        if (RS.on != 1) rt_log("vk_exec: descriptor build skip %s", RS.on ? "check" : "off");
    }
    return RS.on;
}

static void rs_add(RsRange *r, uint32_t *n, const VkExec *ex, const void *at, size_t len) {
    uint32_t off = (uint32_t)((const uint8_t *)at - (const uint8_t *)ex);
    if (*n && r[*n - 1].off + r[*n - 1].len == off) r[*n - 1].len += (uint32_t)len;
    else r[(*n)++] = (RsRange){off, (uint32_t)len};
}

static const RsList *rs_list(const VkExec *ex, const VkPipeInfo *info) {
    if (info == rs_last) return rs_last_l;
    if (!rs_lists.klen) nvn_hm_init(&rs_lists, sizeof info);
    RsList *l = nvn_hm_get(&rs_lists, &info);
    if (!l) {
        static RsRange tmp[MAX_DESC];
        RsPtr ptr[RS_PTRS];
        uint32_t n = 0, nd = 0, np = 0;
        int sup = 0, c0 = 0, ok = 1;
        for (uint32_t i = 0; i < info->n_bindings && ok; i++) {
            const VkPipeBinding *b = &info->bindings[i];
            const GfxShaderRes *r = b->res;
            uint32_t cnt = b->count ? b->count : 1;
            if ((nd += cnt) > MAX_DESC) { ok = 0; break; }   // the build stops on it
            int st = nvn_stage_of(b->stage);
            if (b->kind == VK_PIPE_SUPPORT) {
                sup = 1;
            } else if (b->kind == GFX_RES_UBO) {
                for (uint32_t k = 0; k < cnt; k++) {
                    int slot = r->slot + (int)k;
                    if (slot == 0 && c0_on()) c0 = 1, rs_add(tmp, &n, ex, ex->ssbo[st], sizeof ex->ssbo[st]);
                    else if (slot >= 3 && slot - 3 < 18) rs_add(tmp, &n, ex, &ex->ubo[st][slot - 3], sizeof(p_bind_buf));
                }   // slot 1: the program (bind_sig); others: the zero buffer
            } else if (b->kind == GFX_RES_SSBO) {   // every descriptor of the binding is the same range
                int ubo, slot = ssbo_slot(r, st, &ubo);
                if (slot >= 0 && slot < 16) {
                    rs_add(tmp, &n, ex, ubo ? &ex->ubo[st][slot] : &ex->ssbo[st][slot], sizeof(p_bind_buf));
                } else if (ubo_ptr_res(r)) {
                    if (np == RS_PTRS) { ok = 0; break; }
                    rs_add(tmp, &n, ex, &ex->ubo[st][r->cbuf_slot - 3], sizeof(p_bind_buf));
                    ptr[np++] = (RsPtr){st, r};
                }
            } else if ((b->kind == GFX_RES_TEX || b->kind == GFX_RES_IMG) && b->type != VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER &&
                       b->type != VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) {
                int img = b->kind == GFX_RES_IMG, cap = img ? 32 : 128;
                for (uint32_t k = 0; k < cnt; k++) {
                    int slot = r->slot + (int)k;
                    if (slot >= 0 && slot < cap) rs_add(tmp, &n, ex, img ? &ex->img[st][slot] : &ex->tex[st][slot], 8);
                }
            }
        }
        uint64_t bytes = 0;
        for (uint32_t i = 0; i < n; i++) bytes += tmp[i].len;
        if (bytes > RS_BYTES) ok = 0;
        l = malloc(sizeof *l + sizeof *tmp * n);
        if (!l) rt_fatal("vk: out of memory");
        l->n = n, l->bytes = (uint32_t)bytes, l->sup = (uint8_t)sup, l->c0 = (uint8_t)c0, l->ok = (uint8_t)ok;
        l->np = (uint8_t)np;
        memcpy(l->p, ptr, sizeof *ptr * np);
        memcpy(l->r, tmp, sizeof *tmp * n);
        nvn_hm_put(&rs_lists, &info, l);
    }
    rs_last = info, rs_last_l = l;
    return l;
}

// The signature of a graphics draw's descriptor inputs into RS; 1 when it equals the stored one. The bound-slot bytes
// are compared only when a bind op ran since they were stored or the pipeline changed: otherwise they are the same.
// Check mode compares them anyway and stops when the bind op generation said they could not differ but they do.
static int bind_sig(const VkExec *ex, const VkPipeInfo *info) {
    const RsList *l = rs_list(ex, info);
    if (!l->ok) return RS.hn = 0, RS.info = NULL, 0;
    uint64_t *h = RS.h, diff = 0;
    uint32_t n = 0;
#define PUT(v) do { uint64_t v_ = (uint64_t)(v); diff |= h[n] ^ v_; h[n++] = v_; } while (0)
    PUT((uintptr_t)info);
    PUT((uintptr_t)ex->prog);
    PUT(ex->prog->serial);
    PUT((uint64_t)vk_texture_slots_gen() << 32 | vk_texture_epoch());
    PUT((uint64_t)vk_sampler_gen() << 32 | (uint32_t)ex->nfbl);
    PUT(vk_mem_gen() + vk_usnap_gen());   // both only grow
    for (int i = 0; i < ex->nfbl && i < 9; i++) PUT((uintptr_t)ex->fbl_img[i]);
    if (l->sup) {
        float in[3];
        support_in(ex, in);
        uint64_t a;
        uint32_t ps;
        memcpy(&a, in, 8), memcpy(&ps, &in[2], 4);
        PUT(a);
        PUT(ps);
    }
    if (l->c0) PUT(c0_binst);
    for (int i = 0; i < l->np; i++) PUT(ubo_ptr(ex, l->p[i].st, l->p[i].res));
#undef PUT
    diff |= n != RS.hn;
    RS.hn = n;
    int fast = RS.info == info && RS.gen == bind_gen;
    if (fast && RS.on != 2) return !diff;
    const uint8_t *e = (const uint8_t *)ex;
    uint8_t *d = RS.body;
    int bd = 0;
    for (uint32_t i = 0; i < l->n; i++) {
        const RsRange *r = &l->r[i];
        if (!bd && memcmp(d, e + r->off, r->len)) bd = 1;
        if (bd) memcpy(d, e + r->off, r->len);
        d += r->len;
    }
    if (fast && bd) rt_fatal("vk_exec: descriptor build skip check: bound slots changed without a bind op");
    RS.info = info, RS.gen = bind_gen;
    return !diff && !bd;
}

// Writes allocated set s from its packed descriptors d: through the layout's update template, or with the write
// structs w[i0..i1) when it has none.
static void write_set(const VkPipeInfo *info, uint32_t s, VkDescriptorSet set, const VkDescSlot *d, VkWriteDescriptorSet *w,
                      uint32_t i0, uint32_t i1) {
    if (i1 == i0) return;
    if (info->tpl[s]) {
        vk_pipeline_update_tpl_fn()(vk_ctx()->device, set, info->tpl[s], d);
        return;
    }
    for (uint32_t k = i0; k < i1; k++) w[k].dstSet = set;
    vkUpdateDescriptorSets(vk_ctx()->device, i1 - i0, w + i0, 0, NULL);
}

// Writes the pipeline's sets from the bound state: set 0, and set 1 with independent layouts. Each is pushed into the
// command buffer, or allocated, written and bound; a graphics set whose contents equal the last one allocated for that
// set number in this command buffer is reused, and bound again only when another layout or a push came between. A
// graphics push equal to the last one at its set number, with no other layout or bind between, is not recorded.
// The descriptors go into one packed array d, a VkDescSlot per descriptor in binding order, which a set's update
// template reads directly (VkPipeInfo.tpl); write structs are filled only when a set has no template.
static void bind_resources(VkExec *ex, const VkPipeInfo *info) {
    static VkWriteDescriptorSet w[MAX_BINDINGS];
    static VkDescSlot d[MAX_DESC];
    static VkBufferView bv[MAX_DESC];
    if (info->n_bindings > MAX_BINDINGS) rt_fatal("vk: %u descriptor bindings exceed the replay's %d", info->n_bindings, MAX_BINDINGS);
    bind_stats(info);
    int gfx = info->bind_point == VK_PIPELINE_BIND_POINT_GRAPHICS;
    int skip = gfx ? bind_skip_on() : 0, same = 0, was_valid = B.res_valid;
    if (skip) {
        same = bind_sig(ex, info);
        if (same && was_valid && skip == 1) {
            for (int i = 0; i < RS.ncnt; i++) vk_mem_count(RS.cnt[i].cls, RS.cnt[i].use, RS.cnt[i].bytes);
            pc_vs = B.res_pc_vs, pc_fs = B.res_pc_fs;   // the sets bound are the previous draw's
            BS.bind_skip++;
            ex->recorded++;
            return;
        }
        B.res_valid = 0;   // until the build below ends
        if (skip == 2) memcpy(RS.pcnt, RS.cnt, sizeof RS.cnt), RS.pncnt = RS.ncnt;
        RS.rec = 1, RS.ncnt = 0, RS.cnt_over = 0, RS.volatile_ = 0, RS.cmds = 0;
    }
    pc_vs = pc_fs = 0;
    vs_redirected = 0;
    uint32_t n_sets = info->n_sets ? info->n_sets : 1;
    uint32_t lo[2] = {0, 0}, hi[2] = {0, 0}, d0[2] = {0, 0};   // bindings [lo, hi) and first descriptor per set
    int need_w = 0;                                             // a set without a template: fill the write structs
    for (uint32_t s = 0, i0 = 0; s < n_sets; s++) {
        uint32_t i1 = i0;
        while (i1 < info->n_bindings && (n_sets == 1 || info->bindings[i1].set == s)) i1++;
        lo[s] = i0, hi[s] = i1, i0 = i1;
        if (i1 > lo[s] && !info->tpl[s]) need_w = 1;
    }
    CvBinding cv_bindings[CV_BLOCKS];
    int cv_count = 0, use_cv = twin_dispatch && vk_mem_shadow_active() && cv_on();
    uint32_t nd = 0;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        const GfxShaderRes *r = b->res;
        uint32_t cnt = b->count ? b->count : 1;
        if (nd + cnt > MAX_DESC) rt_fatal("vk: %u descriptors exceed the replay's %d", nd + cnt, MAX_DESC);
        if (n_sets == 2 && i == lo[1]) d0[1] = nd;
        VkDescSlot *o = &d[nd];
        int st = nvn_stage_of(b->stage), kind = 0;   // kind: 0 buffer, 1 image, 2 texel buffer view
        if (b->kind == VK_PIPE_SUPPORT) {
            float in[3];
            support_in(ex, in);
            if (!B.sup_valid || memcmp(in, B.sup_in, sizeof in)) {   // support_fill reads only these
                uint8_t tmp[SUPPORT_BYTES];
                support_fill(tmp, in[0], in[1], in[2]);
                memcpy(B.sup_in, in, sizeof in);
                if (!B.sup_valid || memcmp(tmp, B.support, SUPPORT_BYTES)) {   // a new buffer only when the contents changed
                    VkBuffer sb;
                    VkDeviceSize so;
                    memcpy(scratch(ex, SUPPORT_BYTES, &sb, &so), tmp, SUPPORT_BYTES);
                    memcpy(B.support, tmp, SUPPORT_BYTES);
                    B.sup_buf = sb, B.sup_off = so, B.sup_valid = 1;
                }
            }
            o->buffer = (VkDescriptorBufferInfo){B.sup_buf, B.sup_off, SUPPORT_BYTES};
        } else if (b->kind == GFX_RES_UBO) {
            for (uint32_t k = 0; k < cnt; k++) o[k].buffer = ubo_info(ex, st, r->slot + (int)k);
        } else if (b->kind == GFX_RES_SSBO) {
            if (cnt > (uint32_t)(CV_BLOCKS - cv_count)) use_cv = 0;
            for (uint32_t k = 0; k < cnt; k++) {
                int move = 0;
                o[k].buffer = ssbo_info(ex, st, r, r->flags & 1, use_cv ? &move : NULL);
                if (use_cv) cv_bindings[cv_count++] = (CvBinding){&o[k].buffer, move, r->flags & 1};
            }
        } else if (b->kind == GFX_RES_TEX || b->kind == GFX_RES_IMG) {
            int img = b->kind == GFX_RES_IMG;
            if (b->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || b->type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) {
                kind = 2;
                for (uint32_t k = 0; k < cnt; k++) {   // buffer textures are not replayed yet
                    o[k].w[0] = 0, o[k].w[1] = 0, o[k].w[2] = 0;
                    o[k].view = Z.zview;
                    if (need_w) bv[nd + k] = Z.zview;
                }
            } else {
                kind = 1;
                vk_texture_lock();   // tex_info looks up with the texture lock held
                for (uint32_t k = 0; k < cnt; k++) {
                    int slot = r->slot + (int)k;
                    uint64_t h = 0;
                    if (img) h = slot >= 0 && slot < 32 ? ex->img[st][slot] : 0;
                    else h = slot >= 0 && slot < 128 ? ex->tex[st][slot] : 0;
                    tex_info(ex, r, h, img, r->separate, &o[k].image);
                    o[k].w[2] = (uint32_t)o[k].image.imageLayout;   // zero the tail padding
                }
                vk_texture_unlock();
            }
        } else {
            rt_fatal("vk: binding %u has an unknown kind %d", (unsigned)b->binding, (int)b->kind);
        }
        if (use_cv && kind == 0 && b->kind != GFX_RES_SSBO) {
            if (cnt > (uint32_t)(CV_BLOCKS - cv_count)) use_cv = 0;
            else for (uint32_t k = 0; k < cnt; k++)
                cv_bindings[cv_count++] = (CvBinding){.info = &o[k].buffer};
        }
        if (need_w) {
            w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                          .dstBinding = b->binding, .descriptorCount = cnt, .descriptorType = b->type};
            if (kind == 0) w[i].pBufferInfo = &o->buffer;   // a VkDescSlot is as large as either info struct
            else if (kind == 1) w[i].pImageInfo = &o->image;
            else w[i].pTexelBufferView = &bv[nd];
        }
        nd += cnt;
    }
    if (use_cv) cv_prepare(ex, cv_bindings, cv_count);
    // Under the validation layer, a new graphics layout binds set 1 before set 0 is pushed or bound. The layer (SDK
    // 1.4.363, PipelineLayoutCompatDef::operator==) takes any two INDEPENDENT_SETS layouts as compatible, so
    // vkCmdPushDescriptorSetKHR keeps the push set it made for an earlier layout and drops writes to bindings that
    // layout lacks (false VUID-vkCmdDrawIndexed-None-08114, then an access violation inside the layer). A bind at set 1
    // disturbs set 0 by its canonical id, which drops the layer's push set: the push after it gets a new one.
    int set1_first = 0;
    if (gfx && info->layout != B.ds_layout) {   // another layout: sets bound before may be disturbed
        B.ds_layout = info->layout;
        B.ds_bound[0] = B.ds_bound[1] = VK_NULL_HANDLE;
        B.ds_pushed[0] = B.ds_pushed[1] = 0;
        set1_first = n_sets == 2 && vk_ctx()->validation;
    }
    for (uint32_t k = 0; k < n_sets; k++) {
        uint32_t s = set1_first ? 1 - k : k, i0 = lo[s], i1 = hi[s];
        const VkDescSlot *ds = &d[d0[s]];
        uint32_t dbytes = (uint32_t)(((s + 1 < n_sets ? d0[s + 1] : nd) - d0[s]) * sizeof *d);
        if (s && i1 == i0) {               // no fragment stage: set 1 is empty and unused
            if (set1_first) {              // bound only to drop the layer's push set (comment above)
                VkDescriptorSet set = alloc_set(ex, info->set_layout1);
                vkCmdBindDescriptorSets(ex->cb, info->bind_point, info->layout, 1, 1, &set, 0, NULL);
                B.ds_bound[1] = set, B.ds_pushed[1] = 0;
                RS.cmds++;
            }
            continue;
        }
        if (s ? info->push1 : info->push) {
            uint32_t n = gfx && push_skip_on() ? dbytes : 0;
            if (n && B.ds_pushed[s] && DS.pn[s] == n && !memcmp(DS.psig[s], ds, n)) {
                BS.push_skip++;
                continue;
            }
            if (info->tpl[s]) rec_push_tpl(vk_pipeline_push_tpl_fn(), ex->cb, info->tpl[s], info->layout, s, ds, dbytes);
            else rec_push(vk_pipeline_push_fn(), ex->cb, info->bind_point, info->layout, s, i1 - i0, w + i0);
            BS.push++;
            RS.cmds++;
            if (gfx) {
                B.ds_bound[s] = VK_NULL_HANDLE, B.ds_pushed[s] = n != 0;
                if (n) DS.pn[s] = n, memcpy(DS.psig[s], ds, n);
            }
        } else if (!gfx || s > 1) {
            VkDescriptorSet set = alloc_set(ex, s ? info->set_layout1 : info->set_layout);
            write_set(info, s, set, ds, w, i0, i1);
            vkCmdBindDescriptorSets(ex->cb, info->bind_point, info->layout, s, 1, &set, 0, NULL);
        } else {
            VkDescriptorSetLayout sl = s ? info->set_layout1 : info->set_layout;
            VkDescriptorSet set = B.ds_last[s];
            if (!set || B.ds_last_layout[s] != sl || DS.n[s] != dbytes || memcmp(DS.sig[s], ds, dbytes)) {
                set = alloc_set(ex, sl);
                write_set(info, s, set, ds, w, i0, i1);
                B.ds_last[s] = set, B.ds_last_layout[s] = sl, DS.n[s] = dbytes;
                memcpy(DS.sig[s], ds, dbytes);
                BS.set_new++;
                RS.cmds++;
            } else {
                BS.set_reuse++;
            }
            if (B.ds_bound[s] != set) {
                vkCmdBindDescriptorSets(ex->cb, info->bind_point, info->layout, s, 1, &set, 0, NULL);
                B.ds_bound[s] = set, B.ds_pushed[s] = 0;
                RS.cmds++;
            }
        }
    }
    if (skip) {
        RS.rec = 0;
        // An equal next draw records nothing when every push set holds its push (TOTK_PUSH_SKIP on) and nothing made
        // the build unrepeatable; allocated sets are always bound to the one written last.
        int valid = !RS.volatile_ && !RS.cnt_over && RS.hn;
        for (uint32_t s = 0; s < n_sets; s++)
            if (hi[s] > lo[s] && (s ? info->push1 : info->push) && !B.ds_pushed[s]) valid = 0;
        if (skip == 2) {   // with the pipeline info equal (bind_sig), the packed descriptors determine every write
            uint32_t n = (uint32_t)(nd * sizeof *d);
            int wr = n != RS.ckn || memcmp(RS.ck, d, n);
            int cn = RS.ncnt != RS.pncnt || memcmp(RS.cnt, RS.pcnt, sizeof RS.cnt[0] * (size_t)RS.ncnt);
            if (same && was_valid && (wr || cn || RS.cmds))
                rt_fatal("vk_exec: descriptor build skip check: a draw of program %llu with the inputs of the previous one "
                         "gets %s", (unsigned long long)ex->prog->serial,
                         RS.cmds ? "descriptor commands" : wr ? "other writes" : "other census counts");
            if (same && was_valid) BS.bind_skip++;   // the draws a skip would have spared, compared instead
            RS.ckn = n;
            memcpy(RS.ck, d, n);
        }
        B.res_valid = valid;
    }
    B.res_pc_vs = pc_vs, B.res_pc_fs = pc_fs;
    if (vs_redirected) B.res_valid = 0;   // TOTK_VS_VRAM: ring copies hold this draw's bytes only
    ex->recorded++;
}

// ---- draws

static void bind_pipeline(VkExec *ex, VkPipelineBindPoint bp, VkPipeline p) {
    int k = bp == VK_PIPELINE_BIND_POINT_COMPUTE;
    if (B.pipe[k] == p) return;
    vkCmdBindPipeline(ex->cb, bp, p);
    ex->recorded++;
    B.pipe[k] = p;
    if (!k) B.st_valid = 0;
}

// Violet draws its UI into the same image after the tone-map composite. Keep
// those draws in the middle 16:9 area; scene and offscreen UI passes stay wide.
// This hash was identified in a live Violet 4.0.0 PokiNative frame: its draw into
// the wide output image is followed by the UI's 560-byte vertex-uniform draws.
#define SV_COMPOSITE_FS 0x931a23c4001ccd95ull
static uint64_t sv_shader_hash(const GfxShader *sh) {
    static struct { const GfxShader *shader; uint64_t hash; } cache[512];
    static unsigned next;
    for (unsigned i = 0; i < 512; i++)
        if (cache[i].shader == sh) return cache[i].hash;
    uint64_t words = 0, hash = 0xcbf29ce484222325ull;
    const uint8_t *bytes = (const uint8_t *)gfx_shader_spirv(sh, &words);
    for (uint64_t i = 0; bytes && i < words * 4; i++) hash = (hash ^ bytes[i]) * 0x100000001b3ull;
    cache[next % 512] = (typeof(cache[0])){sh, hash};
    next++;
    return hash;
}

static int sv_ui_fit_for(VkExec *ex, const GfxShader *vs, const GfxShader *fs) {
    static const GfxShader *composite_fs, *fullscreen_vs;
    static VkImage ui_image;
    if (!res_sv_ui_fit() || !ex->pass_ncolor) return 0;
    if (fs && !composite_fs && sv_shader_hash(fs) == SV_COMPOSITE_FS) composite_fs = fs;
    if (fs && fs == composite_fs) {
        ui_image = ex->color[0].image;
        fullscreen_vs = vs;
        static int logged;
        if (!logged++) rt_log("vk_exec: Violet composite found; subsequent UI draws use centred 16:9");
        return 0;
    }
    return ui_image && ex->color[0].image == ui_image && vs != fullscreen_vs;
}

static void record_fixed(VkExec *ex) {
    VkCommandBuffer cb = ex->cb;
    if (ex->dirty & VK_EXEC_DIRTY_VIEWPORT) {
        float x = 0, y = 0, w = (float)ex->pass_w, h = (float)ex->pass_h;
        if (ex->has_vp) x = ex->vp[0][0], y = ex->vp[0][1], w = ex->vp[0][2], h = ex->vp[0][3];
        if (ex->ui_fit) {
            if (ex->pass_w * 9ull > ex->pass_h * 16ull) {
                float fit = (float)ex->pass_h * 16.0f / 9.0f;
                float scale = fit / (float)ex->pass_w;
                x = ((float)ex->pass_w - fit) * 0.5f + x * scale;
                w *= scale;
            } else if (ex->pass_w * 9ull < ex->pass_h * 16ull) {
                float fit = (float)ex->pass_w * 9.0f / 16.0f;
                float scale = fit / (float)ex->pass_h;
                y = ((float)ex->pass_h - fit) * 0.5f + y * scale;
                h *= scale;
            }
        }
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        if (vk_taa_on()) vk_taa_viewport(ex, &x, &y);   // PokiNative TOTK_DLAA: the sub-pixel jitter of scene passes
        VkViewport v = {x, y + h, w, -h, ex->depth_range[0], ex->depth_range[1]};   // the y flip: negative height
        vkCmdSetViewportWithCount(cb, 1, &v);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_SCISSOR) {
        VkRect2D r = vk_exec_scissor(ex);
        vkCmdSetScissorWithCount(cb, 1, &r);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_DEPTH_BIAS) {
        vkCmdSetDepthBias(cb, ex->poly_offset.units, ex->poly_offset.clamp, ex->poly_offset.factor);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_BLEND_CONST) {
        vkCmdSetBlendConstants(cb, ex->blend_color);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_STENCIL) {
        for (int f = 0; f < 2; f++) {
            VkStencilFaceFlags face = f ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
            vkCmdSetStencilCompareMask(cb, face, ex->st_vmask[f]);
            vkCmdSetStencilWriteMask(cb, face, ex->st_wmask[f]);
            vkCmdSetStencilReference(cb, face, ex->st_ref[f]);
            ex->recorded += 3;
        }
    }
    ex->dirty = 0;
}

// ---- PokiNative TOTK_VB_VRAM=<vertex invocations> (default 4096 since 2026-11-08; 0 off; 1 means 4096): small vertex streams in imported guest
// memory, copied to VRAM right before a draw with many vertex invocations. Violet's ground grass (fragment shader
// e963d67a) draws a 14-triangle tuft in 100-900 instances, and every vertex reads four streams of 16-192 bytes with stride
// 0 from imported memory over PCIe: about 10 ms a frame where the grass is dense, with the fragments only a small part
// of it (docs/progress.md 2026-11-07). The copy runs on the GPU at the draw's place in the command buffer, so it holds
// what the draw would have read there. It ends the pass behind a full barrier and begins it again (as TOTK_HOT_REFRESH=2
// did); bindings and dynamic state stay with the command buffer.
#define VB_RING (16ull << 20)
#define VB_MAX_STREAM 4096
static VkBuffer vb_ring;
static VmaAllocation vb_alloc;
static uint64_t vb_used;
static uint64_t vb_min_inv;            // the threshold in vertex invocations; 0 off
static int vb_init;
static uint64_t vb_draw_inv;           // op_draw*: the coming draw's vertex invocations (count x instances); 0 unknown
static volatile int64_t m_vb_draws, m_vb_streams;

static int vb_on(void) {
    if (!vb_init) {
        vb_init = 1;
        const char *e = cfg_get("TOTK_VB_VRAM");
        // Default: on for discrete GPUs (test BT's case, the PCIe premise holds), off when no device-local heap is
        // private (unified memory: the streams never cross a bus, and every copy costs a full barrier, a pass break
        // and a re-begin - logs91 A/B: about 9% faster in battle without it on the Deck). The Deck's device-local
        // heap is host-visible but coherent, not cached, so a cached-bit test never fired there (logs95).
        vb_min_inv = e && *e ? strtoull(e, NULL, 10) : vk_memory_unified() ? 0 : 4096;
        if (vb_min_inv == 1) vb_min_inv = 4096;
        if (vb_min_inv) {
            VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = VB_RING,
                                     .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                              VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
            VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
            if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &vb_ring, &vb_alloc, NULL) != VK_SUCCESS) vb_min_inv = 0;
            rt_log("vk_exec: %s (TOTK_VB_VRAM=%llu)", vb_min_inv ? "small vertex streams in guest memory are copied to VRAM "
                   "before draws with this many vertex invocations" : "no VRAM ring for vertex streams",
                   (unsigned long long)vb_min_inv);
        } else if (e && *e) {
            rt_log("vk_exec: no VRAM ring for vertex streams (TOTK_VB_VRAM=%s)", e);   // the off arm's confirmation line
        } else {
            rt_log("vk_exec: no VRAM ring for vertex streams: the GPU has no private memory (unified memory), "
                   "the streams never cross a bus");
        }
    }
    return vb_min_inv != 0;
}

// ---- PokiNative TOTK_VS_VRAM=1 (default off; needs TOTK_VB_VRAM; in test BM it copied no buffer at all): the vertex stage's uniform and storage buffers (read
// only, up to 64 KiB) in imported guest memory move to the same ring for draws over the TOTK_VB_VRAM threshold. Test BK
// (docs/progress.md 2026-11-07): the fragment stage reads nothing over PCIe any more, but vertex stages of town and
// bush draws still did 1-1.6 million reads of imported memory a frame. bind_range binds the ring range at once and
// queues the copy; vb_move records it in the same pass break as the streams, before the draw.
#define VS_MAX_BUF (64ull << 10)
#define VS_PEND 64
static struct { VkBuffer src; VkDeviceSize src_off, off, n; } vs_pend[VS_PEND];
static int vs_npend;
static volatile int64_t m_vs_bufs;

static uint64_t vb_take(uint64_t n, uint64_t align) {   // a ring range; every reuse lies behind vb_move's full barrier
    if (align < 16) align = 16;
    uint64_t off = (vb_used + align - 1) & ~(align - 1);
    if (off + n > VB_RING) off = 0;
    vb_used = off + n;
    return off;
}

static int vs_shadow(VkDescriptorBufferInfo *out, VkBuffer src, VkDeviceSize off, VkDeviceSize n, uint64_t align) {
    static int on = -1;
    if (on < 0) {
        on = rt_knob("VS_VRAM", "0");
        if (on) rt_log("vk_exec: vertex-stage uniform and storage buffers in guest memory are copied to VRAM before heavy "
                       "draws (TOTK_VS_VRAM)");
    }
    if (!on || !vb_on() || vb_draw_inv < vb_min_inv || n > VS_MAX_BUF || vs_npend == VS_PEND || (align & (align - 1)))
        return 0;
    uint64_t r = vb_take(n, align);
    vs_pend[vs_npend++] = (typeof(vs_pend[0])){src, off, r, n};
    *out = (VkDescriptorBufferInfo){vb_ring, r, n};
    plat_inc64(&m_vs_bufs);
    return 1;
}

// Streams of the draw that read imported memory (bytes <= VB_MAX_STREAM) move to the ring, and the queued vertex-stage
// buffer copies run: returns 1 when any stream moved.
static int vb_move(VkExec *ex, VkBuffer *vb, VkDeviceSize *vo, const VkDeviceSize *vsz) {
    uint64_t inv = vb_draw_inv;
    vb_draw_inv = 0;
    if (!vb_on()) return 0;
    int which[16], n = 0;
    for (int b = 0; b < 16 && inv >= vb_min_inv; b++) {
        if (!ex->vbuf[b].address || vsz[b] > VB_MAX_STREAM || !vsz[b]) continue;
        VkMemSpan sp;
        if (!vk_mem_resolve(ex->vbuf[b].address, 1, &sp) || !sp.pool || vb[b] != sp.buffer) continue;
        which[n++] = b;
    }
    if (!n && !vs_npend) return 0;
    vk_exec_barrier(ex);   // ends the pass; the earlier work's writes to guest memory are done
    for (int i = 0; i < n; i++) {
        int b = which[i];
        uint64_t off = vb_take(vsz[b], 16);
        VkBufferCopy cp = {vo[b], off, vsz[b]};
        vkCmdCopyBuffer(ex->cb, vb[b], vb_ring, 1, &cp);
        vb[b] = vb_ring, vo[b] = off;
    }
    for (int i = 0; i < vs_npend; i++) {
        VkBufferCopy cp = {vs_pend[i].src_off, vs_pend[i].off, vs_pend[i].n};
        vkCmdCopyBuffer(ex->cb, vs_pend[i].src, vb_ring, 1, &cp);
    }
    ex->recorded += vs_npend;
    vs_npend = 0;
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(ex->cb, &di);
    ex->recorded += n + 1;
    vk_exec_pass_begin(ex);
    plat_inc64(&m_vb_draws);
    plat_add64(&m_vb_streams, n);
    if (m_vb_draws % 60000 == 0)
        rt_log("vk_exec: %lld draws had %lld small vertex streams and %lld vertex-stage buffers copied to VRAM so far "
               "(TOTK_VB_VRAM, TOTK_VS_VRAM)", (long long)m_vb_draws, (long long)m_vb_streams, (long long)m_vs_bufs);
    return n > 0;
}

// ---- PokiNative TOTK_PCIE_RANK=1 (default off): which draws read imported guest memory most often. A binding read over
// PCIe costs by how often the GPU reads it, not by its bytes: the grass's four 16-192 byte streams, read by each of
// ~150000 vertex invocations a frame, cost ~10 ms (docs/progress.md 2026-11-07). Each draw adds, per shader pair, its
// vertex invocations (count x instances) times its vertex-stage bindings and streams that stay imported; fragment-stage
// bindings are counted per draw (their reads scale with pixels, which the replay does not know). Every 600 frames the
// 8 pairs with the most weighted vertex reads and the 8 with the most fragment bindings go to the log.
static uint32_t pc_vb;   // the draw's vertex streams that stay imported
#define PC_N 1024
static struct { uint64_t key, vreads, draws, fsb, unknown; } PC[PC_N];
static int pc_on(void) {
    static int on = -1;
    if (on < 0) {
        on = rt_knob("PCIE_RANK", "0");
        if (on) rt_log("vk_exec: draws ranked by reads of imported guest memory every 600 frames (TOTK_PCIE_RANK)");
    }
    return on;
}

static int pc_cmp_v(const void *a, const void *b) {
    const typeof(PC[0]) *x = a, *y = b;
    return x->vreads < y->vreads ? 1 : x->vreads > y->vreads ? -1 : 0;
}
static int pc_cmp_f(const void *a, const void *b) {
    const typeof(PC[0]) *x = a, *y = b;
    return x->fsb < y->fsb ? 1 : x->fsb > y->fsb ? -1 : 0;
}

static void pc_report(uint64_t frames) {
    static typeof(PC[0]) t[PC_N];
    int n = 0;
    for (int i = 0; i < PC_N; i++)
        if (PC[i].key) t[n++] = PC[i];
    char a[1400] = "", c[1400] = "";
    qsort(t, (size_t)n, sizeof t[0], pc_cmp_v);
    for (int i = 0; i < n && i < 8 && t[i].vreads; i++) {
        size_t u = strlen(a);
        snprintf(a + u, sizeof a - u, " vs %08x fs %08x %.2fM reads in %.1f draws%s;", (uint32_t)(t[i].key >> 32),
                 (uint32_t)t[i].key, t[i].vreads / 1e6 / frames, (double)t[i].draws / frames,
                 t[i].unknown ? " (some indirect, not weighed)" : "");
    }
    qsort(t, (size_t)n, sizeof t[0], pc_cmp_f);
    for (int i = 0; i < n && i < 8 && t[i].fsb; i++) {
        size_t u = strlen(c);
        snprintf(c + u, sizeof c - u, " vs %08x fs %08x %.1f bindings in %.1f draws;", (uint32_t)(t[i].key >> 32),
                 (uint32_t)t[i].key, (double)t[i].fsb / frames, (double)t[i].draws / frames);
    }
    rt_log("vk_exec: PCIe reads per frame, vertex stage (invocations x imported bindings and streams):%s", *a ? a : " none");
    rt_log("vk_exec: PCIe bindings per frame, fragment stage (each read per pixel):%s", *c ? c : " none");
    memset(PC, 0, sizeof PC);
}

static void pc_note(const VkPipeState *s, uint64_t inv) {
    static uint64_t f0;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (!f0) f0 = f;
    if (f - f0 >= 600) pc_report(f - f0), f0 = f;
    uint32_t v = pc_vs + pc_vb, fsb = pc_fs;
    if (!v && !fsb) return;
    uint32_t vid = 0, fid = 0;
    if (s->vs) memcpy(&vid, gfx_shader_input_id(s->vs), sizeof vid);
    if (s->fs) memcpy(&fid, gfx_shader_input_id(s->fs), sizeof fid);
    uint64_t key = (uint64_t)vid << 32 | fid;
    key = key ? key : 1;
    uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 54);
    for (int i = 0; i < PC_N; i++, h = (h + 1) % PC_N) {
        if (PC[h].key && PC[h].key != key) continue;
        PC[h].key = key;
        PC[h].draws++;
        PC[h].fsb += fsb;
        if (inv) PC[h].vreads += inv * v;
        else if (v) PC[h].unknown++;
        return;
    }
}

static void bind_vertex_buffers(VkExec *ex) {
    VkBuffer vb[17];
    VkDeviceSize vo[17], vsz[17], vstr[17];
    int vcls[17] = {0};
    void *vpool[17] = {0};
    int dyn = vk_pipeline_vertex_input_dynamic();
    uint8_t vimp[17] = {0};   // TOTK_PCIE_RANK
    // A stream whose range is the one its bound buffer was resolved from, with no pool or mirror change since
    // (vk_mem_gen, read before any resolve), resolves to that buffer again: most draws change one stream or none.
    uint64_t gen = vk_mem_gen();
    int same_gen = B.vb_valid && B.vgen == gen;
    // With dynamic vertex input the strides are set separately. Identical ranges then
    // reuse all streams (including pc_vb) unless this draw may copy them to VRAM.
    if (same_gen && dyn && !fs_desc && !vb_on() && !memcmp(B.vin, ex->vbuf, sizeof B.vin)) {
        vb_draw_inv = 0;
        return;
    }
    for (int b = 0; b < 17; b++) {
        vb[b] = Z.zbuf, vo[b] = 0, vsz[b] = ZERO_BYTES, vstr[b] = b < 16 ? ex->pipe.vstream[b].stride : 0;
        if (b == VK_PIPE_ZERO_BINDING) continue;
        const NVNbufferRange *r = &ex->vbuf[b];
        if (same_gen && B.vin[b].address == r->address && B.vin[b].size == r->size) {
            vb[b] = B.vb[b], vo[b] = B.vo[b], vsz[b] = B.vsz[b], vcls[b] = B.vcls[b], vpool[b] = B.vpool[b];
            vimp[b] = B.vimp[b];
            continue;
        }
        VkMemSpan sp;
        if (!r->address || !vk_mem_resolve(r->address, 1, &sp)) continue;
        vk_mem_use_kind = VK_MUSE_VB;
        VkBuffer imported = sp.buffer;
        VK_MEM_USE_N(sp, r->size && r->size < sp.avail ? r->size : sp.avail);
        vimp[b] = sp.pool && sp.buffer == imported;
        uint64_t n = r->size && r->size < sp.avail ? r->size : sp.avail;
        vb[b] = sp.buffer, vo[b] = sp.offset, vsz[b] = n, vcls[b] = sp.cls, vpool[b] = sp.pool;
    }
    if (fs_desc)   // TOTK_SKIP_FS: the named shader's vertex streams
        for (int b = 0; b < 16; b++)
            if (ex->vbuf[b].address)
                rt_log("vk_exec:   vertex stream %d: %llu bytes, stride %u, divisor %u, %s", b, (unsigned long long)vsz[b],
                       ex->pipe.vstream[b].stride, ex->pipe.vstream[b].divisor, where_of(ex->vbuf[b].address, vb[b]));
    int moved = vb_move(ex, vb, vo, vsz);   // TOTK_VB_VRAM
    memcpy(B.vimp, vimp, sizeof vimp);
    pc_vb = 0;
    for (int b = 0; b < 16; b++) pc_vb += vimp[b] && vb[b] != vb_ring;
    memcpy(B.vcls, vcls, sizeof vcls), memcpy(B.vpool, vpool, sizeof vpool);
    memcpy(B.vin, ex->vbuf, sizeof B.vin);
    B.vgen = gen;
    if (moved) {   // ring copies hold this draw's bytes only: the next draw resolves its streams again
        vkCmdBindVertexBuffers2(ex->cb, 0, 17, vb, vo, vsz, dyn ? NULL : vstr);
        ex->recorded++;
        B.vb_valid = 0;
        return;
    }
    if (B.vb_valid && !memcmp(B.vb, vb, sizeof vb) && !memcmp(B.vo, vo, sizeof vo) && !memcmp(B.vsz, vsz, sizeof vsz) &&
        (dyn || !memcmp(B.vstr, vstr, sizeof vstr)))
        return;
    vkCmdBindVertexBuffers2(ex->cb, 0, 17, vb, vo, vsz, dyn ? NULL : vstr);
    ex->recorded++;
    for (int b = 0; b < 17; b++)
        if (vcls[b]) vk_mem_count(vcls[b], VK_MUSE_VB, vsz[b]);
    if (vk_dirty_census_on)
        for (int b = 0; b < 17; b++)
            if (vpool[b]) vk_mem_bound_note(vpool[b]);
    memcpy(B.vb, vb, sizeof vb), memcpy(B.vo, vo, sizeof vo), memcpy(B.vsz, vsz, sizeof vsz), memcpy(B.vstr, vstr, sizeof vstr);
    B.vb_valid = 1;
}

// TOTK_PIPE_SKIP: which draws are skipped, rather than waited for, while their shaders or pipeline build.
// strict (0): only draws whose pass targets were all rendered in the previous presented frame; a pass with a target
//   that was not counts as one-shot and waits.
// any (1): also draws in a pass with at least one target rendered in the previous frame (a per-frame depth
//   buffer or g-buffer with a colour target the frame before did not use: half-resolution effect buffers in fights).
//   Passes with none (volumes, LUTs, shadow layers seen for the first time) still wait.
// fullscreen (2, default): as any, and full-screen draws into such passes are skipped instead of waiting from their
//   budget. A full-screen pass whose stage libraries are cold in the driver cache took 86 ms on average (up to 194 ms)
//   in a fight on an RX 9070: three frames in a row each spent the 50 ms budget, and some of the draws were skipped
//   after all. Skipping costs the pass for the frames until the pipeline is ready.
static int pipe_skip_mode(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *e = cfg_value("TOTK_PIPE_SKIP");
        mode = !strcmp(e, "strict") || !strcmp(e, "0") ? 0 : !strcmp(e, "fullscreen") || !strcmp(e, "2") ? 2 : 1;
        static const char *const what[3] = {"only draws into per-frame passes (TOTK_PIPE_SKIP=strict)",
                                            "draws into passes with a target the previous frame rendered",
                                            "those and full-screen draws (TOTK_PIPE_SKIP=fullscreen)"};
        rt_log("vk_exec: draws skipped while their pipeline builds: %s", what[mode]);
    }
    return mode;
}

// The previous draw's shaders, kept while its program, bound pipeline state, the vertex and fragment stages' first 32
// texture and image handles and every slot's resolution (vk_texture_slots_gen, read unlocked: a registration racing
// with it is ordered after this draw, as answers_for's own check would order it) stay the same: answers_for reads
// nothing else, so shader_for would return the same shaders. About 65% of field draws repeat them
// (TOTK_BIND_STATS). TOTK_SHADER_MEMO=0 turns it off; =check looks the shaders up on every hit too, and every slot's
// texture type in answers_for, and stops on a difference.
// tex_serial (bumped by every texture and image bind) equal to the key's means the handles were not rebound since
// they were compared, so the 1 KiB compare is skipped; a rebind to the same handles still matches by the compare.
typedef struct {
    const prog_t *prog;
    uint64_t serial;
    uint32_t gen, tex_serial;
    uint64_t tex[2][32], img[2][32];
    VkPipeState pipe;
} MemoKey;
static struct { int on, valid, has_fs; MemoKey k; const GfxShader *vs, *fs; } SM = {-1};

static void memo_key(const VkExec *ex, uint32_t gen, MemoKey *k) {
    k->prog = ex->prog, k->serial = ex->prog->serial, k->gen = gen, k->tex_serial = ex->tex_serial;
    memcpy(k->tex[0], ex->tex[NVN_STAGE_VS], sizeof k->tex[0]), memcpy(k->tex[1], ex->tex[NVN_STAGE_FS], sizeof k->tex[1]);
    memcpy(k->img[0], ex->img[NVN_STAGE_VS], sizeof k->img[0]), memcpy(k->img[1], ex->img[NVN_STAGE_FS], sizeof k->img[1]);
    memcpy(&k->pipe, &ex->pipe, sizeof k->pipe);
}

static int memo_match(const VkExec *ex, uint32_t gen, MemoKey *k) {
    if (k->prog != ex->prog || k->serial != ex->prog->serial || k->gen != gen || memcmp(&k->pipe, &ex->pipe, sizeof k->pipe))
        return 0;
    if (k->tex_serial == ex->tex_serial) return 1;
    if (memcmp(k->tex[0], ex->tex[NVN_STAGE_VS], sizeof k->tex[0]) || memcmp(k->tex[1], ex->tex[NVN_STAGE_FS], sizeof k->tex[1]) ||
        memcmp(k->img[0], ex->img[NVN_STAGE_VS], sizeof k->img[0]) || memcmp(k->img[1], ex->img[NVN_STAGE_FS], sizeof k->img[1]))
        return 0;
    k->tex_serial = ex->tex_serial;
    return 1;
}

static int shader_memo_on(void) {
    if (SM.on < 0) {
        const char *e = cfg_value("TOTK_SHADER_MEMO");
        SM.on = !strcmp(e, "check") ? 2 : strcmp(e, "0") != 0;
    }
    return SM.on;
}

static struct { int on, valid; VkPipeState s; const VkPipeInfo *info; } PM = {-1};

static int pipe_memo_on(void) {
    if (PM.on < 0) PM.on = cfg_bool("TOTK_PIPE_MEMO");
    return PM.on;
}

// PokiNative diagnostic: draws skipped, by reason, summed over 600 presented frames and logged when any were (at most 30
// times a run). Objects missing on screen without a warning (Violet: some vases, a flower bed) show up here.
enum { SK_RENDER_OFF, SK_SCISSOR, SK_SHADER_WAIT, SK_SHADER_FAIL, SK_PIPE_WAIT, SK_PIPE_FAIL, SK_SHADOW_OFF, SK_N };
static uint64_t skips[SK_N], skip_draws, skip_frame0;
static int skip_logs;
static int skip_note(int why) {
    skips[why]++;
    return 0;
}
static void skip_tick(void) {
    skip_draws++;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (!skip_frame0) skip_frame0 = f ? f : 1;
    if (f < skip_frame0 + 600) return;
    uint64_t any = 0;
    for (int i = 0; i < SK_N; i++) any += skips[i];
    if (any && skip_logs < 30) {
        skip_logs++;
        rt_log("vk_exec: draws in frames %llu-%llu: %llu, skipped: render disabled/condition %llu, empty scissor %llu, "
               "shader pending %llu, shader missing %llu, pipeline pending %llu, pipeline failed %llu",
               (unsigned long long)skip_frame0, (unsigned long long)f, (unsigned long long)skip_draws,
               (unsigned long long)skips[SK_RENDER_OFF], (unsigned long long)skips[SK_SCISSOR],
               (unsigned long long)skips[SK_SHADER_WAIT], (unsigned long long)skips[SK_SHADER_FAIL],
               (unsigned long long)skips[SK_PIPE_WAIT], (unsigned long long)skips[SK_PIPE_FAIL]);
    }
    memset(skips, 0, sizeof skips);
    skip_draws = 0, skip_frame0 = f;
}

// Pass, shaders, pipeline, fixed state and resources for a draw. 0: the draw is skipped.
// PokiNative diagnostic: with TOTK_SKIP_FS=<8 hex digits, an id TOTK_PASS_TIME names> F9 in the game window switches skipping
// the draws or dispatches of that shader on and off, to see what it does and what it costs. It starts off: a shader the
// whole picture needs would leave the window black from the start. Off by default. *last: the shader's id.
static int shader_skipped(const GfxShader *sh, uint32_t *last) {
    static int skip_init, skip_on, skip_key, raster_mode;
    static uint32_t skip_id;
    if (!skip_init) {
        const char *e = cfg_get("TOTK_SKIP_FS");
        skip_id = e && *e ? (uint32_t)strtoul(e, NULL, 16) : 0;
        const char *m = cfg_get("TOTK_SKIP_MODE");
        raster_mode = m && !strcmp(m, "raster");
        if (skip_id)
            rt_log("vk_exec: F9 switches %s of shader %08x (TOTK_SKIP_FS%s)", raster_mode ? "the rasterization of the draws"
                   : "skipping the work", skip_id, raster_mode ? ", TOTK_SKIP_MODE=raster" : "");
        skip_init = 1;
    }
    skip_raster = 0;
    uint32_t id;
    memcpy(&id, gfx_shader_input_id(sh), sizeof id);
    *last = id;
    if (!skip_id) return 0;
    static int described, draws_left = 8;
    fs_desc = 0;
    if (described && id == skip_id && gfx_shader_stage(sh) == 4 && draws_left > 0) fs_desc = 1, draws_left--;
    if (!described && id == skip_id) {   // sizes only, no shader bytes
        const GfxShaderRes *r;
        uint32_t local[3];
        uint64_t words = 0;
        described = 1;
        gfx_shader_local_size(sh, local);
        gfx_shader_spirv(sh, &words);
        rt_log("vk_exec: shader %08x: stage %d, local size %ux%ux%u, %llu SPIR-V words, uniform blocks %d, storage blocks %d, "
               "textures %d, images %d", id, gfx_shader_stage(sh), local[0], local[1], local[2], (unsigned long long)words,
               gfx_shader_resources(sh, GFX_RES_UBO, &r), gfx_shader_resources(sh, GFX_RES_SSBO, &r),
               gfx_shader_resources(sh, GFX_RES_TEX, &r), gfx_shader_resources(sh, GFX_RES_IMG, &r));
        skip_describe = 2 * gfx_shader_resources(sh, GFX_RES_SSBO, &r);
    }
    int key = ikb_foreground() && ikb_down(KEY_F9);
    if (key && !skip_key) {
        skip_on = !skip_on;
        rt_log("vk_exec: F9: work of shader %08x %s at frame %llu", skip_id, skip_on ? "skipped" : "done",
               (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED));
    }
    skip_key = key;
    if (raster_mode) {   // the draw runs; prepare_draw turns its rasterization off
        skip_raster = skip_on && id == skip_id && gfx_shader_stage(sh) == 4;
        return 0;
    }
    return skip_on && id == skip_id;
}

static void mesh_probe_draw(const VkExec *ex, const GfxShader *vs, const GfxShader *fs) {
    static int enabled = -1, warned;
    static uint32_t shader;
    static VkMeshProbe probe = {.selected = -1};
    if (enabled < 0) {
        enabled = rt_knob("SKIP_MESH", "0");
        if (enabled) {
            const char *mode = cfg_get("TOTK_SKIP_MODE");
            const char *id = cfg_get("TOTK_SKIP_FS");
            shader = id && *id ? (uint32_t)strtoul(id, NULL, 16) : 0;
            if (!shader || !mode || strcmp(mode, "raster")) {
                rt_log("mesh_probe: SKIP_MESH requires SKIP_FS and SKIP_MODE=raster; disabled");
                enabled = 0;
            } else {
                rt_log("mesh_probe: F7 selects a vertex-buffer group, F9 hides or restores it; shader %08x", shader);
            }
        }
    }
    if (!enabled) return;
    uint32_t id;
    memcpy(&id, gfx_shader_input_id(fs), sizeof id);
    if (id != shader) return;
    if (ex->xfb_active || !ex->depth.image || !ex->color[3].image) {
        skip_raster = 0;
        return;
    }
    uint32_t attributes = gfx_shader_inputs(vs, NULL);
    int stream_zero = 0;
    for (int i = 0; i < 16; i++) {
        if (!(attributes & (1u << i))) continue;
        va_st a;
        memcpy(&a, &ex->pipe.vattr[i], sizeof a);
        if (a.fmt && a.stream == 0 && vk_vertex_format((int)a.fmt, NULL) != VK_FORMAT_UNDEFINED) stream_zero = 1;
    }
    uint64_t address = stream_zero && ex->vbuf[0].size ? ex->vbuf[0].address : 0;
    int before = probe.count;
    int index = vk_mesh_probe_add(&probe, address);
    if (index >= 0 && probe.count != before)
        rt_log("mesh_probe: group %d stream 0 address %#llx size %llu", index + 1,
               (unsigned long long)address, (unsigned long long)ex->vbuf[0].size);
    else if (index < 0 && address && !warned) {
        warned = 1;
        rt_log("mesh_probe: group limit reached; additional vertex buffers cannot be selected");
    }
    if (vk_mesh_probe_step(&probe, ikb_foreground() && ikb_down(KEY_F7)))
        rt_log("mesh_probe: selected group %d of %d, stream 0 address %#llx",
               probe.selected + 1, probe.count, (unsigned long long)probe.address[probe.selected]);
    if (skip_raster && !vk_mesh_probe_selected(&probe, address)) skip_raster = 0;
}

// TOTK_SHADOW_RES=off (resolution.c): the sun shadow map is the one square depth target drawn with no colour
// attachment, so dropping those draws leaves it at the value it was cleared to and nothing comes out shadowed. The
// whole shadow pass is then work the GPU never does.
static int shadow_pass_off(const VkExec *ex) {
    if (!res_shadow_disabled() || !ex->depth.image) return 0;
    if (ex->depth.width != ex->depth.height || ex->depth.width != res_shadow_map_side()) return 0;
    for (int i = 0; i < 8; i++)
        if (ex->color[i].image) return 0;
    return 1;
}

static int prepare_draw(VkExec *ex, int prim, int32_t count, int restart) {
    skip_tick();
    if (ex->render_disabled) return skip_note(SK_RENDER_OFF);
    if (shadow_pass_off(ex)) return skip_note(SK_SHADOW_OFF);
    cb_res(ex);
    dummies_init();
    if (ex->pass_noatt) {   // no attachment: the pass covers this draw's viewport or scissor, reopened when it needs more
        uint32_t w, h;
        vk_exec_noatt_dims(ex, &w, &h);
        if (ex->in_pass && (w > ex->pass_w || h > ex->pass_h)) vk_exec_pass_end(ex);
        if (!ex->in_pass) ex->rt_resolved = 0;
    }
    if (!ex->in_pass) ex->dirty |= VK_EXEC_DIRTY_VIEWPORT | VK_EXEC_DIRTY_SCISSOR;
    vk_exec_pass_begin(ex);
    VkRect2D sc = vk_exec_scissor(ex);
    if (!sc.extent.width || !sc.extent.height) return skip_note(SK_SCISSOR);
    if (!ex->prog) return warn_once(W_PROGRAM, "a draw without a bound program is skipped"), 0;
    int has_vs, has_fs, vs_wait = 0, fs_wait = 0, memo = shader_memo_on();
    const GfxShader *vs, *fs;
    uint32_t gen = memo ? vk_texture_slots_gen() : 0;   // before shader_for, whose lookups may bump it
    if (memo && SM.valid && memo_match(ex, gen, &SM.k)) {
        vs = SM.vs, fs = SM.fs, has_vs = 1, has_fs = SM.has_fs;
        if (memo == 2) {
            int hv, hf, wv, wf;
            const GfxShader *v2 = shader_for(ex, NVN_STAGE_VS, &hv, &wv, 0), *f2 = shader_for(ex, NVN_STAGE_FS, &hf, &wf, 0);
            if (v2 != vs || f2 != fs || hf != has_fs || wv || wf)
                rt_fatal("vk_exec: shader memo of program %llu differs from the lookup", (unsigned long long)ex->prog->serial);
        }
    } else {
        SM.valid = 0;
        vs = shader_for(ex, NVN_STAGE_VS, &has_vs, &vs_wait, 0);
        fs = shader_for(ex, NVN_STAGE_FS, &has_fs, &fs_wait, 0);
        if (memo && vs && !vs_wait && !fs_wait && (!has_fs || fs))
            memo_key(ex, gen, &SM.k), SM.vs = vs, SM.fs = fs, SM.has_fs = has_fs, SM.valid = 1;
    }
    if (!has_vs) return warn_once(W_NO_VS, "a draw with a program that has no vertex stage is skipped"), 0;
    // PokiNative A/B switch: TOTK_DEPTH_ONLY=0 skips draws without a fragment stage (depth prepasses, shadow casters), as
    // before binds by stage made them reach the replay; transform feedback draws still run.
    static int depth_only = -1;
    if (depth_only < 0) {
        depth_only = rt_knob("DEPTH_ONLY", "1");
        if (!depth_only) rt_log("vk_exec: draws without a fragment shader are skipped (TOTK_DEPTH_ONLY=0)");
    }
    if (!has_fs && !depth_only && !ex->xfb_active) return 0;
    // A draw into a target the previous frame did not render (or into none) waits for a pending shader or pipeline:
    // one-shot draws (volumes and LUTs generated once, later only sampled) would leave their target empty for the
    // session. A draw into per-frame targets is skipped until they are ready and comes back next frame.
    int oneshot = -1, skip = pipe_skip_mode();   // -1: not looked up
    if (vs_wait || fs_wait) {
        if (!(oneshot = !vk_exec_targets_recent(ex, skip >= 1))) return perf_count(PERF_CNT_SHADER_SKIP), skip_note(SK_SHADER_WAIT);   // skipped until ready
        perf_count(PERF_CNT_ONESHOT_WAIT);
        if (vs_wait) vs = shader_for(ex, NVN_STAGE_VS, &has_vs, NULL, 1);
        if (fs_wait) fs = shader_for(ex, NVN_STAGE_FS, &has_fs, NULL, 1);
    }
    if (!vs || (has_fs && !fs)) return skip_note(SK_SHADER_FAIL);
    if (fs && shader_skipped(fs, &vk_exec_last_fs)) return 0;
    if (fs) mesh_probe_draw(ex, vs, fs);
    vk_exec_hazard_draw(ex, vs, fs);   // barrier tracking: may restart the pass behind a full barrier
    if (cp_on()) cp_draw(ex, vs, fs);  // PokiNative TOTK_CAM_PROBE (diagnostic)
    if (ch_on()) ch_draw(ex);          // PokiNative TOTK_CAM_HEIGHT (diagnostic)
    if (((vk_taa_on() && vk_taa_need_scene()) || vk_lighting_need_scene()) &&
        ex->depth.image && ex->color[3].image) {   // scene camera for temporal AA and optional screen-space lighting
        const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][2];   // c5: the view-projection at +0, the projection at +0x80
        float m[32];
        VkMemSpan sp;
        if (u->addr && u->size >= 0xc0 && (upd_read(ex, u->addr, m, 64) || (vk_mem_resolve(u->addr, 64, &sp) && memcpy(m, (const void *)(uintptr_t)u->addr, 64))) &&
            (upd_read(ex, u->addr + 0x80, m + 16, 64) || (vk_mem_resolve(u->addr + 0x80, 64, &sp) && memcpy(m + 16, (const void *)(uintptr_t)(u->addr + 0x80), 64))))
        {
            if (vk_taa_on() && vk_taa_need_scene()) vk_taa_note_scene(ex, m, m + 16);
            if (vk_lighting_need_scene()) vk_lighting_note_scene(ex, m + 16);
        }
    }
    uint32_t fbl = feedback_prepare(ex, fs);
    VkPipeState s = ex->pipe;
    s.vs = vs, s.fs = fs;
    // PokiNative diagnostic: the first draws whose vertex shader picks the layer (Violet's shadow cascades): the target's
    // layers, viewport 0, scissor, depth range, polygon offset and whether a fragment shader is bound.
    static int layer_logged;
    if (layer_logged < 6 && vk_pipeline_vs_writes_layer(vs)) {
        layer_logged++;
        if (layer_logged == 1) {
            VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
            VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
            vkGetPhysicalDeviceFeatures2(vk_ctx()->phys, &f2);
            rt_log("vk_exec: layered draws: device shaderOutputLayer %u, shaderOutputViewportIndex %u",
                   f12.shaderOutputLayer, f12.shaderOutputViewportIndex);
        }
        const VkExecTarget *d = &ex->depth;
        rt_log("vk_exec: layered draw %d: pass %ux%u, %u layers; depth target %s layers %u+%u of %u (format %#x), %u colour "
               "targets; fragment shader %s; viewport %g,%g %gx%g; scissor %d,%d %dx%d; depth range %g..%g; polygon offset "
               "%g %g %g; %d vertices",
               layer_logged, ex->pass_w, ex->pass_h, ex->pass_layers, d->image ? "yes" : "no", d->base_layer, d->layers,
               d->img ? d->img->layers : 0, d->nvn_format, ex->pass_ncolor, fs ? "yes" : "no", ex->vp[0][0], ex->vp[0][1],
               ex->vp[0][2], ex->vp[0][3], ex->scissor.x, ex->scissor.y, ex->scissor.w, ex->scissor.h, ex->depth_range[0],
               ex->depth_range[1], ex->poly_offset.factor, ex->poly_offset.units, ex->poly_offset.clamp, count);
    }
    s.feedback = (uint8_t)((fbl & 0xff ? 1 : 0) | (fbl & 0x100 ? 2 : 0));
    s.prim = (uint8_t)prim;
    s.depth_minus_w = (uint8_t)(nvn_depth_minus_w() != 0);
    s.y_flip = 1;
    s.prim_restart = (uint8_t)(restart != 0);
    const VkPipeInfo *info = NULL;
    int pending;
    // A draw of at most 6 vertices over half the render area or more (a full-screen triangle or quad, a tile) waits for
    // its pipeline: skipping it can leave a black tile. The waits share 50 ms per presented frame
    // (TOTK_PIPE_SKIP=fullscreen skips them instead). A one-shot draw waits without that budget. Everything else is
    // skipped while its pipeline is built.
    static uint64_t wait_frame;
    static uint64_t wait_left_ns;
    uint32_t wait_ms = 0;
    uint64_t t0 = 0;
    if (oneshot > 0) {
        wait_ms = ONESHOT_WAIT_MS;
    } else if (skip < 2 && count <= 6 && (uint64_t)sc.extent.width * sc.extent.height * 2 >= (uint64_t)ex->pass_w * ex->pass_h) {
        uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        if (f != wait_frame) wait_frame = f, wait_left_ns = 50000000;
        wait_ms = (uint32_t)(wait_left_ns / 1000000);
        if (wait_ms) t0 = kern_now_ns();
    }
    // The previous draw's pipeline while its state repeats (PM, TOTK_PIPE_MEMO=0 turns it off): the cache key is made
    // from the state alone, and a pipeline once found only changes from its fast link to its optimised build, read
    // from the info the cache entry keeps.
    VkPipeline p;
    const char *why = NULL;
    uint64_t w0 = 0;
    if (pipe_memo_on() && PM.valid && !memcmp(&PM.s, &s, sizeof s)) {
        info = PM.info, pending = 0;
        p = __atomic_load_n(&info->pipeline, __ATOMIC_ACQUIRE);
    } else {
        w0 = t0 ? t0 : wait_ms ? kern_now_ns() : 0;   // the clock is read only for draws that may wait
        p = vk_pipeline_graphics_async(&s, &info, &pending, wait_ms);
        if (t0) {
            uint64_t spent = kern_now_ns() - t0;
            wait_left_ns = spent < wait_left_ns ? wait_left_ns - spent : 0;
        }
        why = oneshot > 0 ? "one-shot, shader" : wait_ms ? "full-screen" : NULL;
        if (pending && oneshot < 0 && !vk_exec_targets_recent(ex, skip >= 1)) {
            perf_count(PERF_CNT_ONESHOT_WAIT);
            why = "one-shot";
            if (!w0) w0 = kern_now_ns();
            p = vk_pipeline_graphics_async(&s, &info, &pending, ONESHOT_WAIT_MS);
        }
        PM.valid = !pending && p && info;
        if (PM.valid) PM.s = s, PM.info = info;
    }
    uint64_t waited = w0 ? kern_now_ns() - w0 : 0;
    static int wait_logs;
    if (why && waited >= 2000000 && wait_logs < 200) {
        char tg[512];
        wait_logs++;
        vk_exec_targets_describe(ex, tg, sizeof tg);
        rt_log("vk_exec: frame %llu: a draw waited %.1f ms for its pipeline (%s%s): %u vertices, pass %ux%u, %s",
               (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1, waited / 1e6, why,
               pending ? ", skipped after all" : "", count, ex->pass_w, ex->pass_h, tg);
    }
    if (pending) return skip_note(SK_PIPE_WAIT);   // a background worker is building it: the draw is skipped until it is ready
    if (!p || !info) return warn_once(W_PIPELINE, "a graphics pipeline could not be created: draws with it are skipped"), skip_note(SK_PIPE_FAIL);
    bind_pipeline(ex, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    if (!B.st_valid || memcmp(&B.st, &s, sizeof s)) {
        static unsigned delta_seen = ~0u;   // the setting, looked up again only when the settings change
        static int delta;
        unsigned version = cfg_version();
        if (version != delta_seen) delta_seen = version, delta = cfg_bool("TOTK_DYN_DELTA");
        if (delta && B.st_valid) {
            uint32_t saved = 0;
            uint32_t commands = vk_pipeline_set_dynamic_delta(ex->cb, &s, &B.st, &saved);
            ex->recorded += commands != 0;
            if (rt_trace & RT_TRACE_PERF) {
                static uint64_t calls, skipped;
                calls++;
                skipped += saved;
                if (calls >= 10000) {
                    rt_log("perf: dynamic state delta: %llu state updates, %llu redundant Vulkan commands skipped",
                           (unsigned long long)calls, (unsigned long long)skipped);
                    calls = skipped = 0;
                }
            }
        } else {
            vk_pipeline_set_dynamic(ex->cb, &s);
            ex->recorded++;
        }
        B.st = s, B.st_valid = 1;
    }
    if (skip_raster) {   // TOTK_SKIP_MODE=raster: vertex work only; the next draw sets the dynamic state again
        vkCmdSetRasterizerDiscardEnable(ex->cb, VK_TRUE);
        ex->recorded++;
        B.st_valid = 0;
    }
    int ui_fit = sv_ui_fit_for(ex, vs, fs);
    if (ex->ui_fit != ui_fit) {
        ex->ui_fit = ui_fit;
        ex->dirty |= VK_EXEC_DIRTY_VIEWPORT | VK_EXEC_DIRTY_SCISSOR;
    }
    record_fixed(ex);
    repeat_stats(ex, info);
    bind_resources(ex, info);
    uint64_t inv_now = vb_draw_inv;   // bind_vertex_buffers (vb_move) clears it
    bind_vertex_buffers(ex);
    if (pc_on()) pc_note(&s, inv_now);
    vb_draw_inv = 0;
    if (fs_desc)   // TOTK_SKIP_FS: the named fragment shader's draw state (numbers only)
        rt_log("vk_exec:   draw: prim %d, %d vertices or indices, pass %ux%u, samples %u (ms enable %u, samples %u, raster %u, "
               "alpha to coverage %u, sample locations %u), blend enables %#x, alpha func %u, depth test %u write %u func %u, "
               "cull %u, colour targets %d/%d, depth target %d, feedback %u", prim, count, ex->pass_w, ex->pass_h, s.samples,
               s.ms.enable, s.ms.samples, s.ms.raster_samples, s.ms.a2c, s.ms.sl_en, (unsigned)s.color.blend_en,
               (unsigned)s.color.alpha_func, (unsigned)s.ds.dt, (unsigned)s.ds.dw, (unsigned)s.ds.df, (unsigned)s.poly.cull,
               s.color_fmt[0], s.color_fmt[1], s.depth_fmt, s.feedback);
    if (vk_mem_hot_refresh_due()) {   // PokiNative TOTK_HOT_REFRESH=2: hot mirror chunks copied right before this draw
        vk_exec_barrier(ex);          // ends the pass; earlier reads of the old bytes are done
        ex->recorded += vk_mem_hot_refresh_record(ex->cb);
        vk_exec_pass_begin(ex);       // bindings and dynamic state stay: they belong to the command buffer; the full
    }                                 // barrier left nothing dirty, so no feedback barrier follows
    if (fbl & ex->fb_dirty) feedback_barrier(ex);
    feedback_written(ex, &s);
    if (vk_dump_armed) vk_dump_draw(ex, &s, p, info);
    vk_exec_oq_draw(ex);
    vk_xfb_trace_draw(ex, vs, fs, prim, count);
    return 1;
}

static void bind_index(VkExec *ex, const void *data, uint64_t bytes, VkIndexType type) {
    VkBuffer b;
    VkDeviceSize o;
    memcpy(scratch(ex, bytes, &b, &o), data, bytes);
    vkCmdBindIndexBuffer(ex->cb, b, o, type);
    ex->recorded++;
}

static void op_draw(VkExec *ex, const p_draw *d) {
    c0_binst = (uint32_t)d->base_instance;
    vb_draw_inv = (uint64_t)(d->count > 0 ? d->count : 0) * (uint64_t)(d->instances > 0 ? d->instances : 1);
    if (d->count <= 0 || !prepare_draw(ex, d->prim, d->count, 0)) return;
    vk_exec_frame.draws++;
    uint32_t inst = d->instances > 0 ? (uint32_t)d->instances : 1, first = (uint32_t)d->first, n = (uint32_t)d->count;
    if (fs_desc) rt_log("vk_exec:   draw: %u vertices, %u instances", n, inst);
    if (d->prim == NVN_DRAW_PRIMITIVE_QUADS && n >= 4) {   // quads become two triangles each
        uint32_t q = n / 4;
        uint32_t *ix = malloc(sizeof *ix * 6 * q);
        if (!ix) rt_fatal("vk: out of memory");
        for (uint32_t i = 0; i < q; i++) {
            uint32_t v = first + 4 * i, k[6] = {0, 1, 2, 0, 2, 3};
            for (int j = 0; j < 6; j++) ix[6 * i + j] = v + k[j];
        }
        bind_index(ex, ix, sizeof *ix * 6 * q, VK_INDEX_TYPE_UINT32);
        free(ix);
        vkCmdDrawIndexed(ex->cb, 6 * q, inst, 0, 0, (uint32_t)d->base_instance);
    } else if (d->prim == NVN_DRAW_PRIMITIVE_LINE_LOOP && n >= 2) {   // a strip that returns to its first vertex
        uint32_t *ix = malloc(sizeof *ix * (n + 1));
        if (!ix) rt_fatal("vk: out of memory");
        for (uint32_t i = 0; i < n; i++) ix[i] = first + i;
        ix[n] = first;
        bind_index(ex, ix, sizeof *ix * (n + 1), VK_INDEX_TYPE_UINT32);
        free(ix);
        vkCmdDrawIndexed(ex->cb, n + 1, inst, 0, 0, (uint32_t)d->base_instance);
    } else {
        int xfb = vk_xfb_draw_begin(ex);   // PokiNative: transform feedback around the draw (vk_xfb.c)
        vkCmdDraw(ex->cb, n, inst, first, (uint32_t)d->base_instance);
        if (xfb) vk_xfb_draw_end(ex, d->prim, n, inst);
    }
    ex->recorded++;
}

// Primitive restart of an indexed draw. NVN restarts strips wherever an index equals the SetPrimitiveRestart value;
// Vulkan restarts only at the all-ones value of the bound index type, and only strips and fans without
// primitiveTopologyListRestart. Byte indices are widened to 16 bits, so their restart value becomes 0xffff
// (op_draw_idx). Without restart the 0xffff entries of TOTK's terrain and cliff strips fetch vertex 65535 + base and
// the triangles around them drop out.
static int restart_for(const VkExec *ex, int prim, int itype) {
    if (!ex->prim_restart.enable) return 0;
    switch (vk_pipeline_topology(prim)) {
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY: break;
    default: return 0;   // lists: a restart index only drops the unfinished primitive
    }
    static const uint32_t all_ones[3] = {0xffu, 0xffffu, 0xffffffffu};
    if (ex->prim_restart.index == all_ones[itype]) return 1;
    warn_once(W_RESTART, "primitive restart index %#x with %d-byte indices is not replayed: strips drawn without restart",
              ex->prim_restart.index, 1 << itype);
    return 0;
}

// PokiNative TOTK_HOT_EXACT (on by default since 2026-11-08; 0 turns it off): index buffers and indirect arguments give the mirror their real size. Without a
// size vk_memory.c takes a binding to cover 1 MiB: with hot chunks each such draw counts as reading every chunk in that
// span, so unrelated chunks turn hot, and with TOTK_HOT_REFRESH=0 static index data is read over PCIe.
static VkDeviceSize hot_exact(VkDeviceSize n) {
    static int on = -1;
    if (on < 0) {
        on = rt_knob("HOT_EXACT", "1");   // PokiNative: on by default since 2026-11-08 (test BT)
        if (on) rt_log("vk_exec: index buffers and indirect arguments tell the mirror their size (TOTK_HOT_EXACT)");
    }
    return on ? n : 0;
}

static void op_draw_idx(VkExec *ex, const p_draw_idx *d) {
    c0_binst = (uint32_t)d->base_instance;
    vb_draw_inv = (uint64_t)(d->count > 0 ? d->count : 0) * (uint64_t)(d->instances > 0 ? d->instances : 1);
    static const uint32_t isize[3] = {1, 2, 4};
    if (d->itype < 0 || d->itype > 2) return warn_once(W_INDEX, "index type %d is unknown: draw skipped", d->itype);
    int restart = restart_for(ex, d->prim, d->itype);
    if (d->count <= 0 || !prepare_draw(ex, d->prim, d->count, restart)) return;
    vk_exec_frame.draws++;
    uint64_t bytes = (uint64_t)d->count * isize[d->itype];
    VkMemSpan sp;
    if (!vk_mem_resolve(d->ibuf, bytes, &sp)) return warn_once(W_INDEX, "index buffer %#llx is not backed: draws with it are skipped", (unsigned long long)d->ibuf);
    if (d->itype == NVN_INDEX_TYPE_UNSIGNED_BYTE) {   // no uint8 index type here: widen (host-readable backing only)
        if (sp.alloc) return warn_once(W_INDEX, "byte indices in device-local memory: draw skipped");
        vk_mem_count(sp.cls, VK_MUSE_CPU_READ, bytes);
        vk_mem_count(VK_MCLS_SCRATCH, VK_MUSE_IB, 2 * bytes);
        uint16_t *ix = malloc(sizeof *ix * (size_t)d->count);
        if (!ix) rt_fatal("vk: out of memory");
        for (int i = 0; i < d->count; i++) {
            uint8_t v = ((const uint8_t *)(uintptr_t)d->ibuf)[i];
            ix[i] = restart && v == 0xff ? 0xffff : v;
        }
        bind_index(ex, ix, sizeof *ix * (size_t)d->count, VK_INDEX_TYPE_UINT16);
        free(ix);
    } else if (sp.offset % isize[d->itype]) {
        return warn_once(W_INDEX, "index buffer %#llx is not aligned to its index size: draw skipped", (unsigned long long)d->ibuf);
    } else {
        vk_mem_use_kind = VK_MUSE_IB;
        VK_MEM_USE_N(sp, hot_exact(bytes));
        vkCmdBindIndexBuffer(ex->cb, sp.buffer, sp.offset, d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        ex->recorded++;
        vk_mem_count(sp.cls, VK_MUSE_IB, bytes);
        VK_MEM_BOUND(sp);
    }
    int xfb = vk_xfb_draw_begin(ex);   // PokiNative: transform feedback around the draw (vk_xfb.c)
    if (fs_desc) rt_log("vk_exec:   draw: %d indices, %d instances", d->count, d->instances > 0 ? d->instances : 1);
    vkCmdDrawIndexed(ex->cb, (uint32_t)d->count, d->instances > 0 ? (uint32_t)d->instances : 1, 0, d->base_vertex,
                     (uint32_t)d->base_instance);
    if (xfb) vk_xfb_draw_end(ex, d->prim, (uint32_t)d->count, d->instances > 0 ? (uint32_t)d->instances : 1);
    ex->recorded++;
}

// DrawElementsIndirect: the arguments are read by the GPU from the pool buffer (they are often written by an earlier
// dispatch), as nxnative nvn_mtl.m does. The base instance stays out of c0 (0x644): c0 cannot be patched by a transfer
// inside a pass; gl_BaseInstance of the Vulkan draw is the argument's. Byte indices need the count to be widened: skipped.
// The base instance GLSLC shaders read from c0 (0x644) is the firstInstance of the arguments: the shader adds it to the
// instance index to find its per-instance data. Violet's indirect draws all have a nonzero one; with 0 every instance
// read another instance's data and objects disappeared (vases, a flower bed). A compute shader earlier in the same
// command buffer writes these arguments, so the value read here at record time can be stale: vertex shaders translated
// since 2026-11-01 read gl_BaseInstance instead (tools/xlate/Program.cs QueryHasConstantBufferDrawParameters), and c0
// only matters for shaders from an older translator. Arguments in GPU-only memory keep 0. TOTK_IND_BASE=0: always 0.
static uint32_t ind_first_instance(uint64_t ind) {
    static int on = -1;
    if (on < 0) {
        on = rt_knob("IND_BASE", "1");
        if (!on) rt_log("vk_exec: indirect draws tell the shader base instance 0 (TOTK_IND_BASE=0)");
    }
    if (!on || nvn_gpu_only(ind)) return 0;
    VkDrawIndexedIndirectCommand a;
    memcpy(&a, (const void *)(uintptr_t)ind, sizeof a);
    return a.firstInstance;
}

// The index bytes an indirect draw reads, from its arguments in guest memory. A compute shader may rewrite them later in
// the submission, but index data itself does not depend on that count. GPU-only or still empty arguments give one index:
// the mirror then looks only at the buffer's start, not at the 1 MiB it assumes for a binding of unknown size.
static VkDeviceSize ind_index_bytes(uint64_t ind, uint32_t index_size) {
    if (nvn_gpu_only(ind)) return index_size;
    VkDrawIndexedIndirectCommand a;
    memcpy(&a, (const void *)(uintptr_t)ind, sizeof a);
    VkDeviceSize n = ((VkDeviceSize)a.firstIndex + a.indexCount) * index_size;
    return n ? n : index_size;
}

static void op_draw_idx_ind(VkExec *ex, const p_draw_idx_ind *d) {
    c0_binst = 0;
    if (d->itype != NVN_INDEX_TYPE_UNSIGNED_SHORT && d->itype != NVN_INDEX_TYPE_UNSIGNED_INT)
        return warn_once(W_INDEX, "indirect draw with index type %d: skipped", d->itype);
    VkMemSpan ib, ip;
    if (!vk_mem_resolve(d->ind, sizeof(VkDrawIndexedIndirectCommand), &ip) || ip.offset % 4)
        return warn_once(W_INDIRECT, "indirect draw arguments at %#llx are not backed or not aligned: draws skipped", (unsigned long long)d->ind);
    if (!vk_mem_resolve(d->ibuf, 1, &ib) || ib.offset % (d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? 2 : 4))
        return warn_once(W_INDEX, "index buffer %#llx is not backed or not aligned: indirect draws skipped", (unsigned long long)d->ibuf);
    c0_binst = ind_first_instance(d->ind);
    if (!prepare_draw(ex, d->prim, 0x7fffffff, restart_for(ex, d->prim, d->itype))) return;
    vk_exec_frame.draws++;
    vk_mem_use_kind = VK_MUSE_IND;
    VK_MEM_USE_N(ip, hot_exact(sizeof(VkDrawIndexedIndirectCommand)));
    vk_mem_use_kind = VK_MUSE_IB;
    VK_MEM_USE_N(ib, hot_exact(ind_index_bytes(d->ind, d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? 2 : 4)));
    vkCmdBindIndexBuffer(ex->cb, ib.buffer, ib.offset, d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexedIndirect(ex->cb, ip.buffer, ip.offset, 1, sizeof(VkDrawIndexedIndirectCommand));
    ex->recorded += 2;
    vk_mem_count(ip.cls, VK_MUSE_IND, sizeof(VkDrawIndexedIndirectCommand));
    VK_MEM_BOUND(ip);
    VK_MEM_BOUND(ib);
}

// ---- dispatch and uniform buffer updates

// PokiNative, with TOTK_WRITE_LOG: the last 256 dispatches (frame, groups, whether the shader and the pipeline were there,
// the compute stage's storage buffers). A copy from a buffer into a logged texture names the dispatches whose storage
// buffers overlap that buffer (vk_exec_dispatch_report): which shader should have filled it and whether it ran (the
// trainer card photo's BC1 blocks arrive as zeros, docs/progress.md 2026-11-03).
typedef struct { uint64_t frame, prog, caller; int x, y, z, ind; uint8_t cs, pipe; uint64_t a[16], n[16]; } DispRec;
static DispRec drec[256];
static unsigned ndrec;
static int drec_on = -1;
static void disp_note(VkExec *ex, int x, int y, int z, int ind, uint64_t caller, int cs, int pipe) {
    if (drec_on < 0) drec_on = cfg_get("TOTK_WRITE_LOG") && *cfg_get("TOTK_WRITE_LOG");
    if (!drec_on) return;
    DispRec *r = &drec[ndrec++ % 256];
    *r = (DispRec){__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), (uint64_t)(uintptr_t)ex->prog, caller,
                   x, y, z, ind, (uint8_t)cs, (uint8_t)pipe, {0}, {0}};
    for (int i = 0; i < 16; i++) r->a[i] = ex->ssbo[NVN_STAGE_CS][i].addr, r->n[i] = ex->ssbo[NVN_STAGE_CS][i].size;
}

void vk_exec_dispatch_report(uint64_t a, uint64_t n) {
    if (drec_on <= 0) return;
    int shown = 0, skipped = 0;
    unsigned have = ndrec < 256 ? ndrec : 256;
    for (unsigned k = 0; k < have; k++) {
        const DispRec *r = &drec[(ndrec - 1 - k) % 256];
        skipped += !r->cs || !r->pipe;
        for (int i = 0; i < 16; i++) {
            if (!r->n[i] || r->a[i] >= a + n || r->a[i] + r->n[i] <= a) continue;
            if (shown++ < 8) {
                char caller[96];
                rt_log("vk: write log:   dispatch %u back (frame %llu, program %#llx, %s %dx%dx%d): storage buffer %d at "
                       "%#llx+%#llx overlaps the copy source; shader %s, pipeline %s, caller %s",
                       k, (unsigned long long)r->frame,
                       (unsigned long long)r->prog, r->ind ? "indirect" : "groups", r->x, r->y, r->z, i,
                       (unsigned long long)r->a[i], (unsigned long long)r->n[i], r->cs ? "yes" : "MISSING",
                       r->pipe ? "yes" : "MISSING",
                       ldr_describe(r->caller, caller, sizeof caller));
            }
            break;
        }
    }
    rt_log("vk: write log:   %d of the last %u dispatches wrote a storage buffer over the copy source; %d of them all "
           "were skipped (no shader or pipeline)", shown, have, skipped);
}

static void op_dispatch(VkExec *ex, const p_dispatch *d) {
    fc_cur = -1;   // (TOTK_CAM_PROBE: a dispatch's textures are not a draw's)
    if (d->x <= 0 || d->y <= 0 || d->z <= 0) return;
    if (!ex->prog) return warn_once(W_PROGRAM, "a dispatch without a bound program is skipped");
    cb_res(ex);
    dummies_init();
    int present;
    const GfxShader *cs = shader_for(ex, NVN_STAGE_CS, &present, NULL, 0);   // synchronous: a skipped dispatch changes results
    if (!cs) return disp_note(ex, d->x, d->y, d->z, 0, d->caller >= 4 ? d->caller - 4 : d->caller, 0, 0);
    if (shader_skipped(cs, &vk_exec_last_cs)) return;
    const VkPipeInfo *info = NULL;
    VkPipeline p = vk_pipeline_compute(cs, &info);
    disp_note(ex, d->x, d->y, d->z, 0, d->caller >= 4 ? d->caller - 4 : d->caller, 1, p && info);
    if (!p || !info) return warn_once(W_PIPELINE, "a compute pipeline could not be created: dispatches with it are skipped");
    vk_exec_barrier(ex);   // ends the pass; earlier writes are visible to the shader
    bind_pipeline(ex, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    c0_dim[0] = (uint32_t)d->x, c0_dim[1] = (uint32_t)d->y, c0_dim[2] = (uint32_t)d->z;
    twin_dispatch = 1;
    bind_resources(ex, info);
    twin_dispatch = 0;
    cv_before(ex);
    vkCmdDispatch(ex->cb, (uint32_t)d->x, (uint32_t)d->y, (uint32_t)d->z);
    ex->recorded++;
    cv_after(ex);
    if (vk_dump_armed) vk_dump_dispatch(ex, cs, p, info, d);
}

// DispatchComputeIndirect: vkCmdDispatchIndirect from the pool buffer. The shader reads the group counts from c0 0x200,
// so they are copied there on the GPU, into a c0 range no other dispatch uses, before the dispatch.
static void op_dispatch_ind(VkExec *ex, const p_dispatch_ind *d) {
    fc_cur = -1;   // (TOTK_CAM_PROBE, as op_dispatch)
    if (!ex->prog) return warn_once(W_PROGRAM, "a dispatch without a bound program is skipped");
    VkMemSpan ip;
    if (!vk_mem_resolve(d->ind, sizeof(VkDispatchIndirectCommand), &ip) || ip.offset % 4)
        return warn_once(W_INDIRECT, "indirect dispatch arguments at %#llx are not backed or not aligned: skipped", (unsigned long long)d->ind);
    cb_res(ex);
    dummies_init();
    int present;
    const GfxShader *cs = shader_for(ex, NVN_STAGE_CS, &present, NULL, 0);
    if (!cs) return disp_note(ex, 0, 0, 0, 1, d->caller >= 4 ? d->caller - 4 : d->caller, 0, 0);
    if (shader_skipped(cs, &vk_exec_last_cs)) return;
    const VkPipeInfo *info = NULL;
    VkPipeline p = vk_pipeline_compute(cs, &info);
    disp_note(ex, 0, 0, 0, 1, d->caller >= 4 ? d->caller - 4 : d->caller, 1, p && info);
    if (!p || !info) return warn_once(W_PIPELINE, "a compute pipeline could not be created: dispatches with it are skipped");
    vk_exec_barrier(ex);
    vk_mem_use_kind = VK_MUSE_N + VK_MUSE_IND;
    VK_MEM_USE_N(ip, hot_exact(sizeof(VkDispatchIndirectCommand)));
    bind_pipeline(ex, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    c0_dim[0] = c0_dim[1] = c0_dim[2] = 0;
    B.c0_valid[2] = 0;   // a fresh c0 range: the copy below must not change one an earlier dispatch reads
    twin_dispatch = 1;
    bind_resources(ex, info);
    twin_dispatch = 0;
    if (B.c0_valid[2]) {   // the shader binds c0
        VkBufferCopy cp = {ip.offset, B.c0_off[2] + 0x200, sizeof(VkDispatchIndirectCommand)};
        vkCmdCopyBuffer(ex->cb, ip.buffer, B.c0_buf[2], 1, &cp);
        ex->recorded++;
        vk_exec_barrier(ex);
        B.c0_valid[2] = 0;   // the range no longer holds B.c0[2]
    }
    cv_before(ex);
    vkCmdDispatchIndirect(ex->cb, ip.buffer, ip.offset);
    ex->recorded++;
    cv_after(ex);
    vk_mem_count(ip.cls, VK_MUSE_IND, sizeof(VkDispatchIndirectCommand));
    VK_MEM_BOUND(ip);
    if (vk_dump_armed) vk_dump_dispatch(ex, cs, p, info, &(p_dispatch){0, 0, 0, d->caller});
}

static void op_update_ub(VkExec *ex, const p_update_ub *u) {
    if (!u->size) return;
    VkMemSpan sp;
    if (!vk_mem_resolve(u->dst, u->size, &sp)) return warn_once(W_UB, "UpdateUniformBuffer to %#llx is not backed: dropped", (unsigned long long)u->dst);
    cb_res(ex);
    vk_exec_barrier(ex);   // earlier draws finished with the old contents
    VkBuffer b;
    VkDeviceSize o;
    memcpy(scratch(ex, u->size, &b, &o), u->data, u->size);
    VK_MEM_PICK_N(sp, u->size);
    VkBufferCopy cp = {o, sp.offset, u->size};
    vkCmdCopyBuffer(ex->cb, b, sp.buffer, 1, &cp);
    vk_mem_gpu_wrote(&sp, u->size);
    vk_usnap_drop(u->dst, u->size);
    ex->recorded++;
    vk_mem_count(sp.cls, VK_MUSE_GPU_WRITE, u->size);
    vk_exec_note_written(ex, u->dst, u->size);
    upd_note(ex, u);
}

// ---- bind ops

static void bind_handles(uint64_t *dst, int cap, const p_bind_handles *b) {
    if (b->stage < 0 || b->stage >= 6 || b->first < 0 || b->n < 0 || b->n > 32 || b->first + b->n > cap) {
        warn_once(W_BIND, "a bind of %d handles at %d of stage %d is out of range: ignored", b->n, b->first, b->stage);
        return;
    }
    memcpy(&dst[b->first], b->h, sizeof(uint64_t) * (size_t)b->n);
}

void vk_exec_op_draw(VkExec *ex, uint32_t op, const void *payload) {
    switch (op) {
    case OP_BIND_PROGRAM: {
        const p_bind_program *b = payload;
        ex->prog = b->prog, ex->prog_stages = b->stages;
        bind_gen++;
        break;
    }
    case OP_BIND_STATE: {
        const p_bind_state *b = payload;
        blend_st bs;
        switch (b->kind) {
        case 0:
            memcpy(&bs, b->bytes, sizeof bs);
            if (bs.target < 8) ex->pipe.blend[bs.target] = bs;
            break;
        case 1: memcpy(&ex->pipe.color, b->bytes, sizeof ex->pipe.color); break;
        case 2: memcpy(&ex->pipe.chmask, b->bytes, sizeof ex->pipe.chmask); break;
        case 3: memcpy(&ex->pipe.ms, b->bytes, sizeof ex->pipe.ms); break;
        case 4: memcpy(&ex->pipe.poly, b->bytes, sizeof ex->pipe.poly); break;
        case 5: memcpy(&ex->pipe.ds, b->bytes, sizeof ex->pipe.ds); break;
        case 6: memcpy(&ex->point_size, b->bytes, sizeof ex->point_size); break;
        }
        break;
    }
    case OP_BIND_VATTR: {
        const p_bind_vattr *b = payload;
        if (b->first < 0 || b->n < 0 || b->first + b->n > 16) break;
        memset(ex->pipe.vattr, 0, sizeof ex->pipe.vattr);   // MNG: the new list replaces the old one
        memcpy(&ex->pipe.vattr[b->first], b->st, sizeof(uint32_t) * (size_t)b->n);
        break;
    }
    case OP_BIND_VSTREAM: {
        const p_bind_vstream *b = payload;
        if (b->first < 0 || b->n < 0 || b->first + b->n > 16) break;
        memset(ex->pipe.vstream, 0, sizeof ex->pipe.vstream);
        memcpy(&ex->pipe.vstream[b->first], b->st, sizeof(vs_st) * (size_t)b->n);
        break;
    }
    case OP_BIND_VBUF: {
        const p_bind_vbuf *b = payload;
        if (b->first < 0 || b->n < 0 || b->first + b->n > 16) break;
        memcpy(&ex->vbuf[b->first], b->r, sizeof(NVNbufferRange) * (size_t)b->n);
        break;
    }
    case OP_BIND_UBO: {
        const p_bind_buf *b = payload;
        if (b->stage >= 0 && b->stage < 6 && b->index >= 0 && b->index < 18) ex->ubo[b->stage][b->index] = *b;
        bind_gen++;
        break;
    }
    case OP_BIND_SSBO: {
        const p_bind_buf *b = payload;
        if (b->stage >= 0 && b->stage < 6 && b->index >= 0 && b->index < 16) ex->ssbo[b->stage][b->index] = *b;
        bind_gen++;
        break;
    }
    case OP_BIND_TEX: {
        const p_bind_handles *b = payload;
        bind_handles(b->stage >= 0 && b->stage < 6 ? ex->tex[b->stage] : NULL, 128, b);
        ex->tex_serial++;
        bind_gen++;
        break;
    }
    case OP_BIND_SAMP: {
        const p_bind_handles *b = payload;
        bind_handles(b->stage >= 0 && b->stage < 6 ? ex->samp[b->stage] : NULL, 128, b);
        break;
    }
    case OP_BIND_IMG: {
        const p_bind_handles *b = payload;
        bind_handles(b->stage >= 0 && b->stage < 6 ? ex->img[b->stage] : NULL, 32, b);
        ex->tex_serial++;   // the shader memo's handle check (feedback_scan reads only textures: a rescan at most)
        bind_gen++;
        break;
    }
    case OP_UPDATE_UB: op_update_ub(ex, payload); break;
    case OP_DRAW: case OP_DRAW_IDX: {
        uint64_t before = vk_exec_frame.draws;
        if (op == OP_DRAW) op_draw(ex, payload);
        else op_draw_idx(ex, payload);
        if (vk_exec_frame.draws != before) {
            if (vk_lighting_on()) vk_lighting_after_draw(ex, vk_exec_last_fs);
            if (vk_taa_on()) vk_taa_after_draw(ex, vk_exec_last_fs);
        }
        break;
    }
    case OP_DISPATCH: op_dispatch(ex, payload); break;
    case OP_DRAW_IDX_IND: op_draw_idx_ind(ex, payload); break;
    case OP_DISPATCH_IND: op_dispatch_ind(ex, payload); break;
    default: rt_fatal("vk: op %s is not a draw op", nvn_op_name(op));
    }
}
