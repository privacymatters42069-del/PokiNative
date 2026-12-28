// Interface of the host runtime: guest memory, modules, kernel, IPC, file system and boot.
//
// Guest addresses are host addresses. Every guest-visible region lies below 2^39 (IPC buffer descriptors carry 39
// address bits). Fixed parts of the guest address map:
//   modules           MOD_<X>_BASE from layout.h, from 0x70_0000_0000
//   kernel region     RT_KERNEL_BASE, 256 MiB: TLR, TLS blocks, host objects the guest reads (mem_kernel_alloc)
//   host functions    RT_HOSTFN_BASE, 1 MiB, never accessible: synthetic addresses of host functions
// The stack, heap and alias regions are placed at start-up (mem_layout).
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "cpu.h"
#include "dispatch.h"

// ---- logging and results
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   // routine "[host] <msg>\n"; disabled by LOGGING=0
void rt_log_force(const char *fmt, ...) __attribute__((format(printf, 1, 2))); // bypasses the routine log toggle
// The log is stderr plus, in a game run whose stderr is not a file, logs\totk.log next to pokinative.exe (main.c log_open).
// rt_logf_force and rt_log_raw bypass the toggle for crash reports and fatal errors.
void rt_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rt_logf_force(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rt_vlogf(const char *fmt, va_list ap);
void rt_log_raw(const char *p, size_t n);
const char *rt_log_path(void);                  // the log file, NULL when this run writes none
enum { RT_TRACE_SVC = 1, RT_TRACE_HOSTCALL = 2, RT_TRACE_IPC = 4, RT_TRACE_FS = 8, RT_TRACE_GFX = 16, RT_TRACE_PERF = 32,
       RT_TRACE_SCHED = 64, RT_TRACE_AUDIO = 128, RT_TRACE_PRESENT = 256 };
extern unsigned rt_trace;                       // from TOTK_TRACE=svc,host,ipc,fs,gfx,perf,sched,audio,present (or all)
// prof_win.c: TOTK_PROFILE=<path> sampling profiler; TOTK_TRACE=perf frame timing (waits of the render thread)
// PERF_TEX: texture uploads on the render thread (deswizzle, decode, staging), PERF_ASTC included
enum { PERF_PACE, PERF_FENCE, PERF_DRAIN, PERF_PIPE, PERF_XLATE, PERF_TEX, PERF_ASTC, PERF_N };
void prof_start(void);
void prof_write(void);                          // idempotent; boot.c calls it before _exit
uint64_t perf_begin(void);                      // start time of a wait; pair with perf_end
void perf_end(int kind, uint64_t t0);           // counts render-thread time only
void vk_sync_window_log(uint64_t frame, double frames);   // trace=perf: submit-time split per frame over a window
void perf_replay(uint64_t t0);                  // replay (NVN -> Vulkan recording) time on any thread, waits inside it included
void perf_replay_thread(void);                  // the calling thread replays for the render thread: perf_end counts its waits
void perf_main_thread(void);                    // the calling thread is the guest main thread (TOTK_PROFILE_MAIN)
// Events per 60-frame window: graphics pipelines finished by the background workers, draws skipped while pending,
// first texture uploads and re-uploads after CPU writes, draws skipped while a shader translates in the background,
// draws that waited for their pending pipeline and got it, draws into a target the previous frame did not render that
// waited for their pending shader or pipeline instead of being skipped (vk_exec_draw.c prepare_draw). The rest feed only
// the flight recorder (flight.c): graphics pipelines created on any thread, texture images created, images created at an
// address where a live image of another descriptor already starts, write-backs done and skipped because the CPU
// rewrote the storage after the GPU render (vk_texture.c vk_texture_write_back).
enum { PERF_CNT_PIPE_ASYNC, PERF_CNT_PIPE_SKIP, PERF_CNT_TEX_UP, PERF_CNT_TEX_REUP, PERF_CNT_SHADER_SKIP,
       PERF_CNT_PIPE_WAIT, PERF_CNT_ONESHOT_WAIT, PERF_CNT_PIPE_BUILT, PERF_CNT_TEX_NEW, PERF_CNT_TEX_ALIAS,
       PERF_CNT_WB, PERF_CNT_WB_SKIP, PERF_CNT_N };
void perf_count(int kind);
void perf_upload_peak(uint64_t bytes);          // largest single texture upload since the last 60-frame summary
void perf_present(uint64_t frame);
void perf_summary_flush(void);                  // prints the frame-time summary of the running period (exit); the 60 s lines come from perf_present
void gfx_exit_log(void);                        // back end's lines for the exit summary (weak no-op in prof_win.c)
void perf_gpu_wait(uint64_t t0);                // a wait for a GPU fence ended (any thread; the render thread's also counts as PERF_FENCE)
// GPU side of the 60-frame perf line, filled by the graphics back end when it set perf_gpu_stats. gpu_ns: GPU busy time
// since the previous call (timestamp queries, overlaps counted once), have_gpu 0 when the device has no timestamps.
typedef struct {
    int have_gpu, have_vram, vram_exact;
    uint64_t gpu_ns, gpu_parts, gpu_missed;     // busy time, submission parts timed, parts left untimed
    uint64_t vram_used, vram_budget;
} PerfGpu;
extern void (*perf_gpu_stats)(PerfGpu *out);
// The performance overlay (perfmon.c): mode 0 off, 1 fps, 2 full. While it is on, perf_present hands every frame to
// perfmon_frame; full also takes the event counts (perf_count) and the GPU timestamps as TOTK_TRACE=perf does.
void perf_set_overlay(int mode);
int perf_gpu_timing(void);                      // GPU timestamps wanted: TOTK_TRACE=perf or the full overlay
void perf_gpu_busy(uint64_t ns);                // GPU busy time of a timed submission part (vk_sync.c, any thread)
uint64_t perf_gpu_busy_total(void);             // its running total (the overlay's GPU time per frame)
#define RT_RESULT(module, desc) ((uint32_t)(module) | ((uint32_t)(desc) << 9))
void rt_sha256(const void *p, size_t n, uint8_t out[32]);   // BCrypt; fatal if the provider fails

// ---- guest address map (fixed part)
#define RT_ADDRESS_LIMIT (1ull << 39)
#define RT_KERNEL_BASE 0x7010000000ull
#define RT_KERNEL_SIZE 0x10000000ull
#define RT_HOSTFN_BASE 0x7020000000ull
#define RT_HOSTFN_SIZE 0x100000ull

// ---- AAPCS64 argument access for host functions (section 2.2)
static inline uint64_t arg_x(const Cpu *c, int i) { return i < 8 ? c->x[i] : LD64(c->sp + 8 * (uint64_t)(i - 8)); }
static inline void *arg_p(const Cpu *c, int i) { return (void *)(uintptr_t)arg_x(c, i); }
static inline float arg_s(const Cpu *c, int i) { uint32_t b = (uint32_t)c->v[i]; float f; memcpy(&f, &b, 4); return f; }
static inline double arg_d(const Cpu *c, int i) { uint64_t b = (uint64_t)c->v[i]; double d; memcpy(&d, &b, 8); return d; }
static inline void ret_x(Cpu *c, uint64_t v) { c->x[0] = v; }
static inline void ret_s(Cpu *c, float f) { uint32_t b; memcpy(&b, &f, 4); c->v[0] = b; }
static inline void ret_d(Cpu *c, double d) { uint64_t b; memcpy(&b, &d, 8); c->v[0] = b; }

// ---- host functions (hostfn.c)
// Every host function is a GuestFn at a synthetic address RT_HOSTFN_BASE + 16*i. It runs on the calling guest thread,
// may clobber x0-x18, v0-v7, v16-v31, must preserve x19-x29, sp, v8-v15, tpidr, and returns to the guest BL site with
// a C return. On entry c->pc holds the function's own synthetic address.
typedef struct { const char *name; GuestFn fn; } RtHostEntry;
#define RT_CAT2(a, b) a##b
#define RT_CAT(a, b) RT_CAT2(a, b)
// File-scope declarations; fn must be declared before. The loader binds them by symbol name. The entries of every
// object file meet in one section per kind, which hostfn.c walks: on PE/COFF ".ovr$m", which the linker sorts between
// hostfn.c's ".ovr$a" and ".ovr$z" markers; on Mach-O "__DATA,totk_ovr", found through getsectiondata; on ELF
// "totk_ovr", which the linker brackets with __start_totk_ovr and __stop_totk_ovr.
#ifdef _WIN32
#define RT_HOST_SECTION(kind) section("." #kind "$m")
#elif defined(__APPLE__)
#define RT_HOST_SECTION(kind) section("__DATA,totk_" #kind)
#else
#define RT_HOST_SECTION(kind) section("totk_" #kind)
#endif
#define HOST_OVERRIDE(sym, fn) /* replaces sym in every GOT/GLOB_DAT/ABS64 of every module */                  \
    __attribute__((used, RT_HOST_SECTION(ovr))) static const RtHostEntry RT_CAT(rt_ovr_, __COUNTER__) = {sym, fn}
#define HOST_OBSERVER(sym, fn) /* JUMP_SLOT only; fn calls rt_original(c) */                                    \
    __attribute__((used, RT_HOST_SECTION(obs))) static const RtHostEntry RT_CAT(rt_obs_, __COUNTER__) = {sym, fn}
uint64_t hostfn_register(const char *name, GuestFn fn);    // synthetic address; before hostfn_seal only. The same
                                                           // (name, fn) pair returns the same address
GuestFn hostfn_override(const char *name);                 // NULL if none
GuestFn hostfn_observer(const char *name);                 // NULL if none
void hostfn_add_override(const char *name, GuestFn fn);    // an override outside the linker table (probes); before
                                                           // ldr_load
const char *hostfn_name(uint64_t addr);                    // name registered at a synthetic address, NULL if none
void hostfn_seal(void);                                    // build the dispatch table (rt_dispatch_init over every
                                                           // linked module); idempotent; registration ends here
uint64_t hostfn_calls(void);                               // host-function calls so far, all threads
void hostfn_set_counting(int on);                          // probe-hostfn: skip the per-call count; the game path always counts
int hostfn_inflight(uint64_t addr);                        // calls in flight at a host-function address (0 past the end); the
                                                           // pc sampler drops samples pinned there with no call in flight
uint64_t hostfn_ns_take(void);                             // TOTK_TRACE=host: host-function time since the last take
int hostfn_count(void);                                    // registered host functions (slots); fixed after hostfn_seal
const char *hostfn_slot_name(int i);                       // name of slot i, NULL past the end
void hostfn_snapshot(uint64_t *out, int n);                // call counts of the first n slots (coverage.c phases)
void hostfn_report(void);                                  // call count per host function to stderr, busiest first
int hostfn_table_size(int observers);                      // linked HOST_OVERRIDE (0) / HOST_OBSERVER (1) entries
const char *hostfn_table_name(int observers, int i);       // symbol of linked entry i, NULL past the end
uint64_t rt_original(Cpu *c);                              // inside an observer: call the guest definition with the
                                                           // current x0..x7, return x0. Uses c->pc, so call it before
                                                           // anything that changes c->pc (rt_call restores it)
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...);         // host -> guest, section 2.3. n <= 8 arguments, each read
                                                           // as uint64_t: cast every argument. Seals the dispatch
                                                           // table on first use. Sets x30 = RT_RET_HOST, restores
                                                           // x30 and pc, returns x0. Does not touch sp
#define RT_RET_HOST 0x70200ff000ull                        // x30 sentinel inside the host-function window; a jump to
                                                           // it is a named fatal

// ---- guest memory (memory.c)
typedef struct { uint64_t base, size; } RtRange;
typedef struct { RtRange aslr, stack, heap, alias, kernel, hostfn; uint64_t pool; } RtGuestLayout;
typedef struct { uint64_t base, size; uint32_t state, attr, perm, ipc, device, pad; } RtMemoryInfo;   // Horizon layout
void mem_init(void);                                       // reserve every region; on a collision re-run the process
                                                           // (up to 20 times, TOTK_REEXEC), then fatal
const RtGuestLayout *mem_layout(void);
uint32_t mem_set_heap_size(uint64_t size, uint64_t *addr);                      // 0x01
uint32_t mem_set_permission(uint64_t a, uint64_t n, uint32_t perm);             // 0x02
uint32_t mem_set_attribute(uint64_t a, uint64_t n, uint32_t mask, uint32_t at); // 0x03
uint32_t mem_map(uint64_t dst, uint64_t src, uint64_t n);                       // 0x04
uint32_t mem_unmap(uint64_t dst, uint64_t src, uint64_t n);                     // 0x05
uint32_t mem_query(uint64_t a, RtMemoryInfo *out);                              // 0x06
uint32_t mem_query_local(uint64_t a, RtMemoryInfo *out); // may truncate alias regions after the next page
int mem_extra_add(uint64_t base, uint64_t size, uint32_t state, uint32_t perm);  // plugin.c: a region QueryMemory reports
void mem_extra_remove(uint64_t base);
int mem_commit_free(uint64_t a, uint64_t n);               // plugin.c: commit free guest pages read-write; 1 on success
void mem_decommit_free(uint64_t a, uint64_t n);
uint32_t mem_map_physical(uint64_t a, uint64_t n);                              // 0x2C
uint32_t mem_unmap_physical(uint64_t a, uint64_t n);                            // 0x2D
void mem_alias_fault_info(uint64_t a);                     // crash report: map/history state of one alias page
int mem_info(uint32_t id, uint64_t *out);                  // GetInfo memory ids 2-7, 12-17, 21, 22, 28; 0 if not a memory id
void *mem_kernel_alloc(uint64_t size, uint64_t align);     // zeroed, guest-visible, in the kernel region; align <= 64 KiB
uint64_t mem_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max);
                                                           // GetWriteWatch(RESET): fills pages[] (4 KiB addresses)
                                                           // with the pages of [addr, addr+size) written since the
                                                           // last call, returns their count (at most max; a page
                                                           // past max stays reported next time). The range must lie
                                                           // inside the stack/heap block or the alias region
                                                           // (write watch); otherwise returns UINT64_MAX
uint64_t mem_written_peek(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max);
                                                           // the same without the reset: the bits stay for the next
                                                           // mem_written_pages (verify checks only)
int mem_freeze(uint64_t a);                                // makes the 2 MiB region at a (2 MiB aligned, watched,
                                                           // committed PAGE_READWRITE) read-only until a write or
                                                           // mem_thaw thaws it; 1 frozen (or already), 0 refused
int mem_frozen(uint64_t a);                                // the 2 MiB region of a is frozen: no page in it changed
                                                           // since its freeze
void mem_thaw(uint64_t a, uint64_t n);                     // makes the frozen regions over [a, a+n) writable again;
                                                           // before a kernel write (file read) into guest memory
void mem_freeze_stats(uint64_t *frozen, uint64_t *freezes, uint64_t *fault_thaws, uint64_t *other_thaws);
                                                           // regions frozen now; freezes and thaws since the last call
// PokiNative readback watch (memory.c, used by readback_watch.c, TOTK_READBACK_WATCH)
int mem_rbw_init(void);                                    // allocates the page bits; 0 out of memory
int mem_rbw_arm(uint64_t page);                            // makes a watched read-write page inaccessible; 1 armed,
                                                           // 2 armed already, 0 refused
int mem_rbw_fault(uint64_t a, int write);                  // fault on a: 1 was armed (now accessible), 2 retry, 0 not ours
void mem_rbw_release(uint64_t a, uint64_t n);              // read-write again before a kernel access (file write)
void rbw_arm_range(uint64_t addr, uint64_t size, uint64_t fence);   // readback_watch.c: GPU writes back there at fence
void rbw_cpu_synced(uint64_t fence);                       // readback_watch.c: the game waited for this fence
void rbw_present(uint64_t frame);                          // readback_watch.c: summary every 600 presents
void rbw_exit(void);                                       // readback_watch.c: summary at the end of the run
// PokiNative rewind snapshot (rewind.c drives it, TOTK_REWIND)
int mem_rbw_armed(void);                                   // the readback watch has armed pages (the rewind refuses)
int mem_rewind_snapshot(uint64_t *out_runs, uint64_t *out_bytes);   // snapshot the guest memory, 1 taken
int mem_rewind_restore(uint64_t *out_runs, uint64_t *out_bytes);    // put it back, 1 restored (consumes it)
// The restored run list for the rerun's object sanitize (rewind.c): which guest ranges the restore
// actually put back. A foreign snapshot (the replay's file view) keeps its run list; a live capture
// consumes it - the Deck's in-session rewind needs no scan (its pointers stay valid in-process).
int mem_rewind_runs(void (*cb)(uint64_t addr, uint64_t size, void *ctx), void *ctx);
void mem_rewind_drop(void);                                // forget a pending snapshot
int mem_rewind_captured(uint64_t addr, uint64_t *out);     // P1: the capture's value at addr (0 uncovered)
void mem_rewind_release(void);                             // v27m.6: decommit the snapshot buffer after a restore
void mem_rewind_capture_hold(int on);                      // TOTK_REWIND_EVIDENCE: keep the capture bytes committed
int mem_rewind_capture_read(uint64_t addr, void *out, uint32_t len);   // read capture bytes at a guest address
int mem_rewind_stream(const char *path);                   // capture: write the live snapshot buffer to path
int mem_rewind_stream_extra(const char *path, const void *extra, size_t bytes);
const void *mem_rewind_extra(const void *buf, size_t size, size_t *bytes);
void *nvn_recordings_save(size_t *size);
void nvn_recordings_drain(void);
int nvn_recordings_load(const void *src, size_t size, int install);
void nvn_rewind_bindings(void);
int mem_rewind_load(const void *buf, uint64_t size);       // replay: point the snapshot machinery at a loaded
void *mem_rewind_buffer(void);                             // the machinery's own buffer (the pre-load rollback)
void mem_rewind_point(void *buf);                          // re-point at a self-snapshotted buffer (rollback)
                                                           // capture file (the magic is checked here)
uint64_t gfx_frames_for_meta(void);                        // the present counter (the capture meta's provenance)
int mem_rewind_test(void);                                 // selftest round-trip, 0 ok
int mem_stack_test(void);                                  // selftest: the withheld-span contract, 0 ok
int kern_sync_test(void);                                  // selftest: the sync-wake contracts, 0 ok
void mem_kernel_free(void *p, uint64_t size);              // TLR/TLS reuse after thread exit
void *mem_spare_near(uint64_t after, uint64_t size);       // PokiNative: guest-visible memory the game never uses, within
                                                           // 2 GiB after `after` (size <= 64 KiB); NULL if none;
                                                           // never freed

// ---- modules (loader.c)
typedef struct {
    const char *name; uint64_t base, size, text_end, data_off;   // text_end, data_off: offsets from base
    uint64_t init, init_array, init_array_size, ctor_flag;  // absolute guest addresses; init_array_size in bytes
} RtLoaded;
void ldr_load(const char *exefs_dir);                      // load, relocate (overrides applied), seal; once
int ldr_count(void);
const RtLoaded *ldr_module(int i);                         // order: main, subsdk0, sdk, then loaded exefs plugins
const RtLoaded *ldr_find(const char *name);                // loaded module by name, NULL if not loaded
// Exefs plugins (plugin.c): MapProcessMemory/UnmapProcessMemory, and what a plugin's init wrote into code.
int plugin_svc(Cpu *c, uint32_t imm);                        // 1 if imm is a process memory SVC (handled)
void plugin_init_done(const RtLoaded *m);                    // after a plugin module's DT_INIT returned
void plugin_inits_done(void);                                // after all module inits
void lod_init(void);                                       // PokiNative lod.c: from rt_patches_init
void cmd_trace_init(void);                                 // PokiNative cmd_trace.c: from rt_patches_init
int cmd_camera_selftest(void);                             // nonzero on success
int cmd_storm_guard_mode(void);                            // 0 off, 1 log, 2 skip (TOTK_LOD_STORM_GUARD)
void cmd_cam_height_present(uint64_t frame);               // TOTK_CAM_HEIGHT: log candidate objects' float
                                                           // triples while a storm window is open (nvn_api_obj.c)
int cmd_storm_guard(void);                                 // 1 while a camera-animation storm window is open
                                                           // (watchdog-checked; cmd_trace.c owns the state)
int cmd_storm_guard_peek(void);                            // the same, read-only: no watchdog side effects
void cmd_storm_rebase(void);                               // restart the window's watchdog caps (the deferred arm)
// PokiNative rewind (rewind.c, TOTK_REWIND): the storm window is snapshotted at CameraAnimation/Play and re-run at
// its closing teardown - one throw becomes an A/B experiment (variant 0 replays the window, 3 suppresses the
// rerun's Play so the watchdog closes the rerun's window).
int rewind_requested(void);
void rewind_init(void);                                    // from rt_patches_init, after cmd_trace_init
int rewind_rerun(void);                                   // 1 while a rerun window runs (the restored world)
int rewind_replaying(void);                               // 1 while the replay's reborn world runs at all (past the close too)
int rewind_break_continue(void);                          // the rerun's SDK Break logs and resumes (the knob)
int rewind_no_nudge(void);                                // bar311: hold the consumers in their captured waits (the knob)
int rewind_stagger(void);                                 // bar332: the ranked release (option A) - the knob
void rewind_break_lock_dump(const Cpu *c);                // P1: the dtor registry's lock words at the Break
int rewind_gpu_mute(void);                                 // v27n.9: submits are skipped while a rerun window runs
int rewind_flight_ok(void);                                // may an automatic flight dump trigger now (the
                                                           // rerun suppresses them unless TOTK_REWIND_FLIGHT)
int rewind_rewound(void);                                  // 1 since the last restore: the window's memory is
                                                           // the arm-time world, the LOD clamps stand down
int rewind_swallow(void);                                  // 1 while the rewind owns the animation's teardown
                                                           // pair: the aux host swallows the residue member
int rewind_play(Cpu *c, uint64_t play_host);               // at the window's open: -1 suppress the Play (the
                                                           // caller returns x0 = 0), 1 armed (the caller rebases
                                                           // the watchdog cap), 0 nothing
int rewind_close(Cpu *c, uint64_t flow);                   // at the teardown close: 1 = the caller returns
                                                           // without dispatching (the rerun was re-dispatched)
void rewind_watchdog_closed(void);                         // the watchdog closed the window
void rewind_input_hook(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
                                                           // input_poll: record in the base window, replay in the rerun
int rewind_replay_active(void);                            // --rewind-replay: the local replay mode is on
int rewind_fault_skip_active(void);                        // TOTK_REWIND_FAULT_CONTINUE while a rerun runs
int rewind_nvn_swallow(void);                              // TOTK_REWIND_NVN_SWALLOW: the null-handle submit gap
int rewind_nvn_fresh(void);                                // TOTK_REWIND_NVN_FRESH: the GPU restarts, not restores
int rewind_hotkey(int key);                                // F5 arms a capture, F7 loads TOTK_REWIND_DIR
int mem_rewind_file_check(const void *buf, uint64_t size); // the snapshot's P0 CRC footer: 1 ok, 0 absent, -1 bad
int rewind_presents_stalled(uint64_t ns);                  // the frame kick's gate: no reborn present in ns
void rewind_present(Cpu *c, uint64_t presents);            // the present hook: at TOTK_REPLAY_AT restore the
                                                           // captured world and re-run the window's Play
uint64_t cmd_play_host(void);                              // the absolutized CameraAnimation/Play page host
void lod_release_report(void);                             // window close: the refcount clamp's audit summary
void lod_dtor_report(void);                                // window close: the dtor clamp's audit summary
void vk_tex_watch_reset(void);                             // storm window open: zero the destroyer detector
void vk_tex_watch_report(void);                            // storm window close: the releases and their guest callers
void vk_tex_watch_finalize(uint64_t caller, uint64_t bytes); // TextureFinalize: count + caller while a window is open
void vk_cam_ubo_note(uint64_t addr);                       // ch_draw: the render camera UBO's guest address per frame
int vk_cam_ubo_match(uint64_t dst, uint64_t n);            // UpdateUniformBuffer: dst covers the camera block?
void sv_detail_present(uint64_t frame);                    // Violet model detail thresholds, once per presented frame
float sv_bound(uint64_t hash, float radius);
int shader_census_wanted(void);
void sv_bounds_init(const char *dir, const char *image, int census, int mods);
void sv_bounds_save(void);
void lod_freeze_present(uint64_t frame);                   // Violet: skip the LOD-selection calls in the throw window
void data_patch_init(void);                                // PokiNative data_patch.c: from romfs.c init
void data_patch_read(uint64_t off, void *buf, uint64_t n);  // PokiNative data_patch.c: after each RomFS image read
int data_patch_script_step_enabled(void);                  // SCRIPT_STEP is cached at the first file read
void data_patch_overlay_read(void *buf, uint64_t n, const uint8_t *prefix, uint8_t prefix_n,
                             const uint8_t *suffix, uint8_t suffix_n);
int data_patch_script_step_selftest(void);                 // boundary-safe overlay replacement; no game files
void data_patch_decoded(const uint8_t *packed, uint64_t packed_n, uint8_t *out, uint64_t n);   // after an Oodle decode
int data_patch_wants_decodes(void);                         // the list has fields in Oodle-packed files
int data_patch_open(void);
uint64_t data_patch_replace(const uint8_t *packed, uint64_t packed_n, uint8_t *out, uint64_t out_n);   // a mod file for this decode, or 0                                 // fields of packed files not set yet
void data_watch_init(void);                                // PokiNative data_watch.c: from rt_patches_init
int data_patch_ui_loaded(void);                            // data_patch.c: the UI list (game/ui_patch.txt) is in use
void data_patch_overlay_file(const char *name, void *buf, uint64_t n);   // data_patch.c: a mod pack file read whole
int data_patch_prompts_restart(void);                     // data_patch.c: pad_prompts asks for other letters now
void data_patch_prompts_prepare(void);                    // data_patch.c: rt_boot, before the patches: the pad_prompts choice
void data_patch_prompts_icons(Cpu *c, uint64_t decoder, const uint64_t a[8]);   // data_patch.c: data_watch.c, after a decode
void data_patch_prompts_pad(int layout, int south, int east);   // data_patch.c: input.c picked a gamepad's layout
void lua_mod_init(void);                                   // PokiNative lua_mod.c: from rt_patches_init
void lua_mod_command(const char *text, uint64_t n);        // lua_mod.c: a guest debug string; acts on POKINATIVE_CMD lines
void sv_move_arrival_init(void);                           // sv_move_arrival.c: scripted-walk hook
void frame_dt_init(void);                                  // PokiNative frame_dt.c: from rt_patches_init
void frame_dt_present(void);                               // PokiNative frame_dt.c: before each present
void coverage_present(uint64_t frame);                     // PokiNative coverage.c: TOTK_COVERAGE, before each present
void coverage_exit(void);                                  // coverage.c: write the lists at the end of the run (once)
int coverage_gpu_counters(uint64_t *v, const char **names); // vk_exec.c: replay totals (v) and their names; returns the
                                                           // count; either pointer may be NULL
void value_scan_present(uint64_t frame);                   // PokiNative value_scan.c: before each present
int value_scan_watch_active(void);                         // value_scan.c: a write-watch set is armed; the camera-UBO
                                                           // probe stays off while it is (plat_write_watch replaces the set)
uint64_t ldr_symbol(const char *name);                     // exported definition, 0 if none
uint64_t ldr_plt_stub(const char *module, const char *name); // PLT stub whose GOT slot holds name, 0 if none
const char *ldr_describe(uint64_t a, char *buf, int n);    // "main+0x1234 (symbol+0x10)", "host <name>", or the address
uint8_t *ldr_read_verified(const char *dir, const char *file, size_t *len);   // whole file, SHA-256 checked against
                                                           // modules.c (fatal on mismatch); free() it

// Written by tools/build_game.py into build/<version>/modules.c.
typedef struct { const char *file, *sha256; } RtFileHash;
extern const RtFileHash rt_exefs_sha256[];                 // tools/data/expected-<version>.json "exefs_sha256"
extern const int rt_exefs_sha256_count;
// Exefs plugins of installed mods (build/plugins.json): module name (subsdkN), mod pack folder, SHA-256 of
// mods/<mod>/exefs/<module>, the patch set of its captured hooks. loader.c loads one only with its mod pack.
typedef struct { const char *module, *mod, *sha256, *set; } RtPlugin;
extern const RtPlugin rt_plugins[];
extern const int rt_plugin_count;
extern const char rt_default_exefs[], rt_default_romfs[], rt_default_profile[];
extern const uint64_t rt_application_id;                  // the base game's title ID (tools/build_game.py)
extern const int rt_game_version;                          // the game build: 111 (1.1.1), 121 (1.2.1) or 143 (1.4.3)
extern const char rt_game_version_text[];                  // display-only target version; does not select runtime constants
extern const char rt_port_version[];                       // VERSION at the build's root: 0.1.0, 0.1.0+973c626 in a release
extern const char rt_port_build_type[];                    // Test or Development, supplied by the launcher build
#define RT_V111 (rt_game_version == 111)                    // 1.1.1: its own boot constants and data slots
#define RT_V143 (rt_game_version >= 143)

// ---- kernel (kernel.c)
typedef struct RtThread RtThread;
uint64_t rt_lifted_function(uintptr_t rip);              // main.c: guest address of the lifted function holding rip, 0
Cpu *kern_cpu(void);                                       // current guest thread's Cpu, NULL on host threads
uint32_t kern_thread_debug_id(void);                       // the calling guest thread's id, 0 on host threads
uint64_t kern_stack_live_probe(uint64_t a, uint64_t n, uint64_t self_id);
uint64_t kern_stack_page_probe(uint64_t a);   // bar340: does the word sit in a live thread's stack span? the stack-commit cure's probe
                                                            // 0, or the id of a live thread whose saved guest frames rest in [a, a+n) (run 164)
uint32_t kern_main_thread(Cpu **cpu);                      // main thread object and Cpu for the calling host thread
                                                           // (main.npdm: 1 MiB stack at the top of the stack region,
                                                           // priority 44, core 0); on the main thread: its handle
void kern_main_stack(uint64_t *base, uint64_t *size);      // the main thread's stack, size 0 before kern_main_thread;
                                                           // svc.c reports it to QueryMemory, memory.c does not know it
void kern_set_main_params(int prio, int core, uint64_t stack);   // from main.npdm (boot.c), before the guest starts
void kern_run_on_guest_main(void (*fn)(Cpu *c));           // start the guest main host thread, run fn there, join
int kern_core_away(void);                                  // give the virtual core up around a blocking host wait
void kern_core_back(int *away);
void kern_checkpoint(void);                                // preemption point, at every SVC and indirect call
// PokiNative rewind (rewind.c, TOTK_REWIND): the storm-window savestate parks the guest threads at their safe points
// while memory.c snapshots or restores. The phase (kernel.c's rw_phase) is odd while they stand still; the
// controller, the thread driving the rewind, never parks. Thread objects are void* here: RtThread is kernel.c's.
extern volatile int32_t rw_phase;
void *kern_rewind_self(void);                              // the calling guest thread's object, NULL on host threads
void kern_rewind_watch_report(uint64_t addr, int target);   // the write watch's guest-context report (kernel.c)
int mem_watch_rearm(void);                                 // re-arm the watched page (1 = it saw writes, keep it)
void mem_watch_queue(uint64_t addr);                       // TOTK_REWIND_WATCH_ALL: queue a page for the sweep
int mem_watch_armed(uint64_t addr);                        // the page is watch-armed read-only: a write is
                                                           // legal through the thaw (the kick's guard ORs it)
void mem_watch_rotate(void);                               // arm the next queued page when the current one is idle
void mem_watch_arm(uint64_t addr);                         // arm the corruption family's page read-only (memory.c)
void mem_watch_arm_keep(uint64_t addr);                     // bar370: arm WITHOUT re-seeding the poll shadow - the
                                                            // first-present re-arm must not swallow the restore
                                                            // burst's transitions (the fold-value question)
void mem_watch_poll(void);                                 // log the watched window's value changes per round (bar310)
void mem_watch_pulse(void);                                // re-protect the env target page at the pop-fault event (bar338)
void mem_watch_trace(int on);                              // bar367: the word-precise watch (TOTK_REWIND_WATCH_TRACE)
int kern_rewind_am_controller(void);                       // 1 when the calling thread drives the rewind
void kern_rewind_set_controller(void *t);                  // the rewind's driver, or NULL between phases
void kern_rewind_park_current(void);                       // the calling thread parks while the phase is odd
int kern_rewind_roster(void **out, uint64_t *ids, int max); // started, not-yet-exited threads + their ids
void kern_rewind_park_request(void **roster, const uint64_t *ids, int n);   // preempt=1 on all but the controller
int kern_rewind_poll(void **roster, const uint64_t *ids, int n, uint32_t ms);   // 1 settled (parked/blocked/gone)
int kern_rewind_roster_check(void **roster, const uint64_t *ids, int n);        // nonzero: fail the rewind open
void kern_rewind_phase(int32_t phase);                     // store; an even phase also wakes the parked threads
int kern_rewind_begin_park(int32_t phase, uint32_t timeout_ms);
void kern_rewind_phase_ranked(int32_t phase, const uint64_t *ids, int n, int visa_ms);
                                                            // bar332 (option A, L1): the listed ids signal in
                                                            // rank order with a visa between the steps; the
                                                            // remainder keeps the plain phase broadcast
int kern_rewind_save_cpus(void **roster, const uint64_t *ids, int n, void *self, Cpu *out, void **curs);
                                                           // v27m.4: the parked threads' checkpoint Cpus at the arm
int kern_rewind_restore_cpus(void **roster, const uint64_t *ids, int n, void *self, const Cpu *in, void **curs);
                                                           // ...and the write-back at the close, before the release

// v27n.3 thread capture (threads.bin, rewind.c): the arm-time state a reborn thread needs beyond the memory
// snapshot - its checkpoint Cpu, its TLS and TLR blocks (kernel-region, outside the snapshot) and, for the
// main thread, the live stack span (the snapshot's runs exclude the stack region; the moved stacks ride the
// snapshot's stack maps). Recorded at the arm's phase-1 park: every roster thread parked or blocked.
#define RW_THREADS_MAGIC 0x0000000052575431ull   // 'RWT1', the threads.bin layout version 1
#define RW_FIBERS_MAGIC 0x0000000052574631ull    // 'RWF1', the fiber section at the end of threads.bin (v4)
#define RW_KERNELS_MAGIC 0x0000000052574b31ull   // 'RWK1', the kernel-object section after the fibers (P1 v2)
#define RW_SNAP_FOOT_MAGIC 0x0000000052574352ull // 'RWCR', snapshot.bin's P0 integrity footer
#define RW_THREADS_FOOT_MAGIC 0x0000000052575452ull // 'RWTR', threads.bin's P0 integrity footer
#define RW_META_FOOT_MAGIC 0x0000000052574d52ull // 'RWMR', meta.bin's P0 integrity footer
#define RW_META_EXT_MAGIC 0x0000000052574d58ull  // 'RWMX', meta.bin's P0 extension block (the build fingerprint)
#define TLS_SIZE 0x2000                          // the per-thread TLS block (kernel.c's allocation)
#define TLR_SIZE 0x200                           // the TLR block; the thread object rides at +TLR_SIZE
#define THREAD_OBJ_SIZE 0x400                    // "current thread object" pointer at TLR+0x1F8
typedef struct {
    uint64_t magic, count;
} RwThreadsHead;

typedef struct {
    uint64_t id, handle, cur;   // cur: the host Cpu the checkpoint context lives in (a fiber switch between
                                // the arm and the replay invalidates the record)
    int64_t prio, core;
    uint64_t mask, is_main;
    uint64_t sp, stack_top;     // every member's live stack span [sp, stack_top) follows the TLR block
    uint64_t cpu_bytes, tls_bytes, tlr_bytes, stack_bytes;
} RwThreadRec;

uint64_t kern_rewind_capture_threads(void **roster, const uint64_t *ids, int n, void *buf, uint64_t cap);
                                                           // buf NULL queries the size; 0 on overflow/no threads
// P1 v2: the kernel-object section ('RWK1' after the fibers) - the SVC-visible kernel state the memory
// snapshot does not carry. Events' signaled flags and user sessions' request bookkeeping are applied at the
// rebirth (the reborn threads re-enter their SVC waits themselves - the objects' state must match the
// captured world's); host-service sessions and transfer memories ride as report-only records.
typedef struct {
    uint64_t kind, h1, h2;   // kind 1 = EVENT (h1 writable end, h2 readable end, a = signaled, b = refs);
                             // kind 2 = USER_SESSION (h1, a = server_open, b = client_open, c = pending,
                             // d = taken | replied << 32); kind 3 = host-service session, kind 4 = tmem
                             // (report-only); h2 = 0 when unused
    uint64_t a, b, c, d, pad;
} RwKernelRec;
#define RW_WAITS_MAGIC 0x52575731   // the wait-state section in threads.bin ('RWW1'); see below
// P1 (A): the kernel wait-state section ('RWW1' after the kernel section) - the per-thread wait state
// the object records imply but do not carry. At the arm every blocked thread's wait kind, key/address,
// tag and registration order are live under the kernel lock; serializing them lets the restore replay
// the wakeups the capture consumed EXACTLY (the keyed svc-0x1D/0x35 shapes) instead of blanket-nudging
// every condvar. parent rides along (P1 (C)): the family tree names the join/exit chains.
typedef struct {
    uint64_t id, wkind;      // wkind: W_NONE/W_LOCK/W_CONDVAR/W_ADDRESS/W_SYNC (kernel.c's enum)
    uint64_t waddr, wkey;    // the wait's address and key (wobj == wkey for a CV, == waddr for an address)
    uint64_t wtag_wres;      // wtag | wres << 32 (the lock_acquire_for tag; the wres a late wake would carry)
    uint64_t wseq, wobj, parent;   // registration order, the wait object, the creator's id (0 = none)
} RwWaitRec;
uint64_t kern_rewind_replay_waits(const void *buf, uint64_t bytes);
void kern_rewind_bind_waits(const void *buf, uint64_t bytes);
int kern_rewind_supported_stack(const Cpu *c, const uint8_t *end, uint64_t top, uint64_t size);
void kern_rewind_main_dispatch(Cpu *c);
void kern_rewind_cv_return(Cpu *c);
                                                           // replays the captured wakeups; the count woken
int kern_rewind_restore_kernel(const void *buf, uint64_t bytes);
                                                           // the RWK1 kernel-object reconcile at restore
uint64_t kern_rewind_write_tlr(void *t, const void *buf, uint64_t bytes);
                                                           // v27n.3 rebirth: the captured TLR over the local one
uint64_t kern_rewind_tlr(void *t);                         // the thread's TLR block address, 0 without a thread
int kern_rewind_lock_free(void);                           // 1 when the kernel lock can be taken without blocking
int kern_rewind_wait_table(uint64_t *out, int max);        // the stall sampler: 9 u64 per thread (id prio parked st
                                                           // wobj st_since pc sp wkind), the count
uint64_t kern_rewind_spin_word(uint64_t id);               // the lock word a thread stuck in an sdk sync spin holds (0 = not)
void kern_rewind_spin_init(void);                          // seed the spin watch's pc windows
// The guest frame chain of a thread's live Cpu (the crash report's walk, sampler edition): up to max
// return addresses read from [fp+8] along the x29 chain of the thread with the debug id. The count
// written, 0 for an unknown id or an unreadable chain. The heartbeat names the aged CV waiters' call
// chains - the predicate's owner is whoever should signal them.
int kern_rewind_thread_frames(uint64_t id, uint64_t *out, int max);
int kern_rewind_owner_is_running(uint32_t owner);          // the lock word's owner (sdk internal tid) resolves through the identity chain
uint32_t kern_rewind_internal_tid(uint64_t id);            // a kernel id's sdk internal tid (the spinner-is-owner diagnostic)
void kern_rewind_pump_request(void *p);                    // the matched main enters the pump at its next park release
int kern_rewind_pump_pending(uint64_t id);                 // 1 when the main's pump request is pending or its pump is active
int kern_rewind_core_sweep(void);                          // audit + fix the core ownership: reclaim exited owners, grant free cores (the heartbeat)
uint64_t kern_rewind_force_exit_joins(void);               // P4 (logs164): an aged W_SYNC join on a reborn target presents the target as exited
void kern_rewind_family_dump(void);                        // log every live thread's creator once (the family tree, read after a rebirth)
int kern_rewind_ap_nudge(uint64_t id, int force);          // force an AP-style interruption of a running thread (the pump's entry; force=1 hands the core over)
uint64_t kern_rewind_klock_holder(void);                   // the kernel id of G's holder (the wedge diagnostic)
int kern_rewind_pump_main_dead(uint64_t *id);              // the run220 signature: the pump main parked with its
                                                           // request consumed - the heartbeat names the wedge
int kern_rewind_klock_force_release(uint64_t id);          // run 134: force-release a kernel lock wedged past 30 s (the heartbeat's last net)
const char *kern_sched_state_name(int st);                 // S_RUN/S_HOST/... for the sampler's log lines
int kern_rewind_nudge_condvars(int deliver);               // P1 run 69: replay svc 0x1D per condvar key;
                                                           // deliver=1 (the restore) hands each waiter
                                                           // its lock first; deliver=0 (the heartbeat) is
                                                           // contract-honest without lock-word writes:
                                                           // finite waiters get R_TIMEOUT (their
                                                           // TimedWait re-locks natively), infinite ones
                                                           // stay asleep, and a drained key's word is
                                                           // cleared guarded (the review #14 F2)
int kern_rewind_frame_kick(void);                          // the pump's terminal park: hand every infinite
                                                           // condvar waiter group its mutex once (the honest
                                                           // deliver=1 shape, live-owner guarded) - the frame
                                                           // driver is leaving, the presenters' predicates get
                                                           // one honest re-check
extern volatile uint64_t rt_fault_addr;                    // the last fault's access address (crash_handler
                                                           // stashes it before the fault skip's longjmp; the
                                                           // pump's pop-fault line reads it)
extern volatile int rt_fault_access;                       // 1 write / 8 exec / else read; -1 none yet
int kern_rewind_nudge_addresses(void);                     // P1 run 132: replay the lost light-event wakes
int kern_rewind_release_light_locks(void);                 // P1 run 134: clear a stale light-lock claim above a free tag
int kern_rewind_release_light_locks_all(void);             // P1 run 136: the restore-time release - every registered address waiter counts (run 141: + the counter replay 1->2)
void kern_rewind_tid_census(void);                         // run 138: the one-time identity census - every live thread's kernel id -> sdk internal tid
void kern_rewind_self_ids(uint64_t *guest, uint32_t *host_tid);   // run 157/162: the present-hook instrument's ids
int kern_rewind_release_locks(void);                       // P1 run 70: zero locks with waiters aged >= 15 s
void *kern_rewind_birth(int64_t prio, int64_t core, uint64_t mask, uint64_t stack_top, int is_main,
                        uint64_t *id_out);                 // the multi-thread rebirth: a born thread, parked at
                                                           // birth, that dispatches the Cpu the replay loads
int kern_rewind_poll_parked(void **roster, const uint64_t *ids, int n, uint32_t ms);
                                                           // the birth gate: parked only (blocked does not count)
void kern_rewind_write_cpu(void *t, const Cpu *c, uint64_t stack_top);   // the reborn Cpu over the live context
void kern_rewind_sanitize_cpu(const Cpu *c);   // the recycled-event state clamp (see kernel.c)
int kern_rewind_fault_recover(Cpu *c);         // the rerun's fault skip: redo or fabricate + longjmp; 0 = no guard
int kern_rewind_guard_arm(void);               // the nested-dispatch fault guard: 1 = run the dispatch, 0 = a fault was recovered
void kern_rewind_guard_disarm(void);
void kern_rewind_main_loop_pump(int on);       // the replay's main-loop pump: a completed main continuation re-runs its slice
void kern_rewind_pump_reset(void);             // per restore: the pump's once-per-world counters back to 0 (the head-zero gate)
const Cpu *rewind_record_cpu(void *rec);       // the record's captured Cpu (the pump's chain-walk fallback)
void kern_rewind_redo_hook(int (*fn)(void *t));   // rewind.c registers the record-redo for fault skips
void kern_rewind_note_record(void *t, void *rec);  // the thread's rebirth record, for the fault redo
void kern_rewind_main_entry_hook(uint64_t fn);     // the main's nnMain: the fault pump's entry for the main
// bar378: include interior returns into either SDK launch function.
#define RW_TRAMPOLINE_PC 0x700537e9f0ull
#define RW_TRAMPOLINE_END 0x700537ea64ull
#define RW_WRAPPER_PC 0x70053783c0ull
#define RW_WRAPPER_END 0x7005378494ull
int kern_rewind_launch_gate(const Cpu *c);         // bar378: the dispatch target is the thread-start launch machinery
void kern_rewind_launch_park(Cpu *c);              // bar378: park at that boundary (the initial frame is one-shot)
void kern_rewind_shape(void *t, int64_t *prio, int64_t *core, uint64_t *mask);   // P0: the boot-shape assert
uint32_t kern_rewind_handle(void *t);                      // P1 (C): the member's kernel handle (the match-time handle assert)
uint32_t kern_rewind_conform_handle(void *t, uint64_t want); // C2 (bar362): move the member's table slot to its
                                                            // record's captured handle so restored owner tokens resolve; 0 = refused
uint64_t kern_rewind_stability_digest(void);   // P0: the parked world's identity before/after the snapshot
int kern_rewind_stability_table(uint64_t *out, int max);
                                                            // the digest's inputs, 5 words per live thread
uint64_t kern_rewind_thread_id(const void *t);             // the live thread's kernel id (0 unknown)
uint64_t kern_rewind_place_tlr(void *t, uint64_t addr, const void *buf, uint64_t bytes);
                                                           // the captured TLR block at the captured address
void kern_rewind_hold(void *t, int on);                    // keep a thread parked across the release (no record)
uint64_t kern_rewind_capture_fibers(void *buf, uint64_t cap);
                                                           // capture v4: the fibers' saved Cpus (threads.bin tail)
int kern_rewind_restore_fibers(const void *buf, uint64_t bytes);
                                                           // ...and their write-back before the release
void mem_kernel_bump_past(uint64_t addr);                  // keep the allocator off the placed TLR range

// A preempt request is pending for the thread (Cpu.thread): its RtThread starts with the flag (kernel.c).
static inline int kern_preempt_pending(const void *thread) { return __atomic_load_n((const int *)thread, __ATOMIC_RELAXED); }
// Set once before guest threads start (TOTK_CORE_DIAG, TOTK_ASYNC_PREEMPT): host calls (hostfn.c) and SVCs (svc.c) count their depth in
// the thread's second int, so the kernel knows whether a core owner runs game code at the top level.
extern int kern_host_track;
static inline int *kern_host_depth(void *thread) { return (int *)thread + 1; }
void kern_host_left(void *thread);                         // back at depth 0 with a preempt request pending
int kern_core_diag_on(void);                               // TOTK_CORE_DIAG
void kern_core_diag_frame(uint64_t frame, uint64_t interval_ns);   // perf_present, every present (also logs the
                                                           // asynchronous preemption counters)
void kern_sched_report(uint64_t frame);                    // TOTK_TRACE=sched: per-thread time split, on present
void kern_pc_frame_end(uint64_t frame_ns);                 // TOTK_TRACE=sched: clear the frame's pc samples; a 150 ms frame reports them
void kern_pc_report(void);                                 // TOTK_TRACE=sched: where the presenting thread's lifted code ran, at exit
void kern_pc_report_crash(void);                           // the same report from the crash reporter, without taking the kernel mutex
uint32_t kern_handle_new(int kind, void *obj);             // kind: KERN_SESSION or KERN_TMEM (ipc.c)
void *kern_handle_get(uint32_t h, int kind);
void kern_handle_close(uint32_t h);                        // CloseHandle from the host side, any thread; fatal on a
                                                           // bad handle
enum { KERN_SESSION = 4, KERN_TMEM = 5 };
uint32_t kern_event_new(void);                             // writable handle
uint32_t kern_event_readable(uint32_t writable);
void kern_event_signal(uint32_t writable);
void kern_bind_system_event(Cpu *c, uint64_t ev, int autoclear);   // guest thread only
void kern_signal_system_event(uint64_t ev);                // any thread
int kern_svc(Cpu *c, uint32_t imm);                        // thread/sync SVCs; 1 if handled
uint64_t kern_now_ns(void);
extern uint64_t rt_guest_start_ns;   // kern_now_ns when the guest started (boot.c), 0 before
typedef struct { uint64_t svcs, threads, host_calls; } RtStats;
RtStats rt_stats(void);                                    // host_calls: hostfn_calls()

// ---- IPC (ipc.c)
int ipc_svc(Cpu *c, uint32_t imm);                         // 0x15, 0x1F, 0x21, 0x22; 1 if handled
void ipc_handle_closed(int kind, void *obj);               // CloseHandle on a KERN_SESSION/KERN_TMEM handle

// ---- file system (romfs.c / fs_host.c)
void fs_init(void);                                        // idempotent; paths from rt_config()

// ---- account (ov_system.c)
void account_uid(uint64_t out[2]);                         // the local user's nn::account::Uid {lo, hi}, persistent in
                                                           // <profile>/account.uid; fs_host.c names save data after it

// ---- movies (ov_movie.c)
void movie_tick(Cpu *c);                                   // at every present, on the presenting guest thread: hands
                                                           // decoded movie frames over when due, signals their events
// ---- game resolution (resolution.c): TOTK_OUTPUT_RES, TOTK_RENDER_SCALE
uint64_t res_heap_extra_bytes(void);                       // added to the application pool (mem_init), 2 MiB steps
uint32_t res_shadow_budget_extra_bytes(void);              // opt-in 4096 shadow budget experiment; 0 normally
int res_shadow_budget_active(void);
uint32_t res_global_heap_extra_bytes(void);                // more_game_memory or the shadow budget; 0 normally
void res_global_heap_init(void);                           // after res_shadow_init: the "global_heap" set
int res_sv_host_active(void);                               // Violet host-owned render-target experiment; no pool growth
void res_sv_host_size(unsigned out[2]);                     // selected Violet output size, or zero when inactive
int res_sv_ui_fit(void);                                     // non-16:9 Violet output needs a centred 16:9 UI
void res_sv_wide_init(void);                                 // register camera aspect host calls before hostfn_seal
uint32_t res_shadow_side(void);                             // the patched shadow map side; 0 = the game's own 1024
int res_shadow_disabled(void);                              // TOTK_SHADOW_RES=off: skip every draw into the shadow map
uint32_t res_shadow_map_side(void);                        // the shadow map's side in play, patched or the game's own
uint64_t res_heap_extra_kib(void);                         // added to the HeapDef texture heap and its parent; 0 = none
int res_heapdef_build(const void *in, size_t n, void **out, size_t *out_n);   // the HeapDef table (.byml.zs) with
                                                           // the grown heaps, malloc'd; 0 = cannot (logged)
void res_heapdef_served(void);                             // romfs.c serves the grown table
void res_init(void);                                       // after rt_patches_init: the patch page and the sets
void res_shadow_init(void);                                // after rt_patches_init: TOTK_SHADOW_RES, the "shadow" set
void vk_exec_scene_size(unsigned out[2]);                  // PokiNative vk_exec.c: the measured scene size, 0x0 at first
void res_sizes(unsigned out[2], unsigned scene[2]);      // the output and scene sizes in effect (the game's own
                                                           // until res_init switched the sets on)
int res_is_16x9(unsigned w, unsigned h);                   // within 1% of 16:9 (the test res_init and romfs.c share)
int res_wants_wide_overlay(const unsigned out[2]);         // not 16:9 on a game version with the camera aspect patch
void res_wanted(unsigned out[2]);                          // the output size TOTK_OUTPUT_RES asks for
void res_fov_live(void);                                   // TOTK_FOV to the camera (set fov); on a settings change
// ---- code patches (patches.c) and the frame step (frame_rate.c)
void rt_patches_init(void);                                // after ldr_load: switches from the environment, the patch
                                                           // page committed; logs the sets
int rt_patch_set(const char *name);                        // index of a set of generated patches.h, -1 if absent
int rt_patch_count(void);                                  // sets in the generated patches.h
const char *rt_patch_name(int set);                        // a set's name, NULL out of range
void rt_patch_enable(int set);                             // turns a set on (before the game runs)
int rt_patch_enabled(int set);                             // the set is on (0 for -1)
void rt_patch_disable(int set);                            // a set off (also live: the generated code reads the flag per call)
void rt_patch_switch(int set, int on);                     // at run time (live settings): each site takes the new code
                                                           // the next time it runs
void *rt_patch_page(void);                                 // the page the patched code reads (NULL without the table)
void frame_step_init(void);                                // after rt_patches_init: the real-time step's first value
int frame_step_realtime(void);                             // the real-time step is on: presents ignore the interval
int frame_limit_hz(void);                                  // TOTK_FPS_LIMIT as set now: 30..360, 0 for the monitor's
                                                           // rate; only reads the setting, usable before the patches
uint64_t frame_step_cap_ns(void);                          // with the real-time step: the shortest frame in ns
double frame_step_limit_hz(void);                         // the frame rate the limit gives (overlay); 0 unknown
int64_t frame_step_world_us(void);                         // game time since the loaded save's first frame, -1 before
                                                           // (TOTK_FPS_LIMIT, live)
uint64_t frame_step_ticks(void);                           // game time since the first present in 60 Hz ticks (input scripts)
// In-launch A/B measurement: TOTK_AB=<seconds> splits the world clock (frame_step_world_us) into blocks of that much
// game time in the order A B B A (repeated); rt_ab() is 1 in the B blocks, 0 in A blocks, before the world clock and
// without TOTK_AB. rt_knob(name, def) reads the switch
// TOTK_<name> once per call (def when unset): 0 off, 2 for "ab" (on in the B blocks only), 1 for anything else;
// callers keep it and test it with RT_KNOB_ON. The perf line counts the B frames of its window (tools/ab_summary.py
// compares the windows that are wholly A or wholly B).
int rt_ab(void);
int rt_knob(const char *name, const char *def);
#define RT_KNOB_ON(mode) ((mode) == 2 ? rt_ab() : (mode))
void frame_step_present(uint64_t display_ns, int interval); // nvnQueuePresentTexture: the frame's display time and
                                                           // present interval (60 Hz ticks)
// ---- boot (boot.c, main.c)
typedef struct { const char *exefs, *romfs, *profile; int boot; double seconds; const char *shot, *gpu; } RtConfig;
                                                           // romfs: directory with romfs.bin and index.json;
                                                           // frames: --frames N (0 = no limit); shot: --shot
                                                           // PATH; gpu: TOTK_GPU
const RtConfig *rt_config(void);
void rt_boot_event(const char *what, Cpu *c, const char *detail);   // checkpoint log; "nvn" ends --boot
void rt_boot(void);                                        // boot.c
// Modes of pokinative.exe. main.c has run mem_init and parsed the paths; each mode calls ldr_load itself if it needs the
// modules, registers its host functions, then seals (hostfn_seal, or implicitly at the first rt_call). Return the
// process exit code.
int probe_cfg(void);                                       // cfg_probe.c
int probe_settings(void);                                  // cfg_probe.c: every setting as this machine resolves it
int probe_audio(void);                                     // audio_mixer.c: the audio driver, the playback devices, a 1 s tone
int probe_dpi(void);                                       // dpi_probe_win.c (Windows only)
int probe_loader(void), probe_kernel(void), probe_ipc(void), probe_services(void), probe_fs(void);
int probe_gfx_abi(void);                                   // gfx_abi_probe.c
int probe_vkdevice(void);                                 // vk_device.c
int vk_memory_unified(void);                              // 1: every device-local heap is host-visible (unified memory, no private VRAM)
int probe_texup(void);                                    // vk_texture.c: the pooled texture unpack vs the serial one
int probe_hostfn(void);                                   // probe_hostfn.c: the host-call dispatch cost, counting on and off
int probe_nvn(void), probe_nvn_tex(void);                  // nvn_probe.c, nvn_tex_probe.c
int probe_window(void);                                    // gfx_window_probe.c
int probe_shader(void);                                    // gfx_shader.c
int probe_census_dir(char *dir, size_t n);                 // gfx_shader_probe.c: build/<version>/shaders for the probes
int probe_vkmem(void), probe_vkexec(void), probe_astc(void);                 // tex_probe.c, vk_exec_probe.c, astc_probe.c
int probe_racesnap(void);                                  // tex_probe.c: the run-ahead race-refresh scenario
int probe_movie(void);                                     // movie_probe.c: host VP9 movie::Decoder on one RomFS movie
int vk_pipeline_prepare_shaders(void);                     // vk_pipeline.c: --prepare-shaders (tools/prepare_shaders.py)
int vk_pipeline_warm_shaders(void);                        // vk_pipeline.c: --warm-shaders (tools/build_game.py)
