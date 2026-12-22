// Code patch sets (recomp/patches.py, gen.py --patches). The generator lifts both the original and the replacement
// instructions of every patched site, and rt_patch_on[set] picks one when the site runs, so a set is switched at start
// without touching code, and also while the game runs (rt_patch_switch: the frame-limit setting of the menu). The sets,
// their environment switches and defaults, and the patch page come from the generated patches.h; without it (C
// generated without --patches) there are no sets and every site runs the original.
//
// The patch page is the first 4 KiB page after main's image, inside the module window memory.c reserved: replacement
// code reaches it with one adrp, as MacNativeGames' data page after main (games/totk/runtime/game_patches.c). Its
// layout belongs to the sets that use it (frame_rate.c: +0 the 30 Hz ratio, +4 the frame step in seconds, +8 the
// step in 60 Hz ticks).
// Probe modes never call rt_patches_init: every set stays off.
#include "cfg.h"
#include "platform/platform.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifndef RT_PATCH_COUNT
#define RT_PATCH_COUNT 0
#endif

uint8_t rt_patch_on[RT_PATCH_COUNT > 0 ? RT_PATCH_COUNT : 1];   // read by the generated C at every patched site

#if RT_PATCH_COUNT
static const struct { const char *name, *env; int on; } sets[] = {
#define X(i, n, e, d) {#n, e, d},
    RT_PATCH_SETS(X)
#undef X
};
static void *page;
#endif

void rt_patches_init(void) {
#if RT_PATCH_COUNT
    if (!plat_mem_commit(RT_PATCH_PAGE, 0x1000))
        rt_fatal("patches: cannot commit the patch page at %#llx", RT_PATCH_PAGE);
    page = (void *)(uintptr_t)RT_PATCH_PAGE;
    char list[512];
    size_t n = 0;
    list[0] = 0;
    for (int i = 0; i < RT_PATCH_COUNT; i++) {
        const char *e = cfg_get(sets[i].env);
        // a set with a row in the settings table takes its default from there; the generated default serves the rest
        rt_patch_on[i] = (uint8_t)(cfg_meta(sets[i].env) ? cfg_bool(sets[i].env) : e && *e ? strcmp(e, "0") != 0 : sets[i].on);
    }
    // PokiNative: the hook set of each exefs plugin that loaded (loader.c: its mod pack runs) is on unless its switch
    // says 0; it routes the sites the plugin's init wrote (tools/plugin_hooks.py) to the plugin's code.
    for (int p = 0; p < rt_plugin_count; p++) {
        int k = rt_plugins[p].set ? rt_patch_set(rt_plugins[p].set) : -1;
        if (k < 0 || !ldr_find(rt_plugins[p].module)) continue;
        const char *e = cfg_get(sets[k].env);
        if (e && !strcmp(e, "0")) continue;
        if (!rt_patch_on[k]) rt_log("patches: %s on (exefs plugin %s of mod %s loaded)", sets[k].name,
                                    rt_plugins[p].module, rt_plugins[p].mod);
        rt_patch_on[k] = 1;
    }
    for (int i = 0; i < RT_PATCH_COUNT; i++) {
        n += (size_t)snprintf(list + n, sizeof list - n, "%s%s %s", i ? ", " : "", sets[i].name,
                              rt_patch_on[i] ? "on" : "off");
        if (n >= sizeof list) n = sizeof list - 1;
    }
    rt_log("patches: %s (page %#llx)", list, RT_PATCH_PAGE);
    frame_dt_init();   // frame_dt.c: the frame time word of set fps_dt before the game first reads it
    lod_init();        // lod.c: the LOD bias of set lod_bias
    cmd_trace_init();  // cmd_trace.c: the command registrar dump of set cmd_trace (before hostfn_seal)
    rewind_init();     // rewind.c: the storm-window savestate of set rewind (after cmd_trace_init: needs
                       // the storm guard's knob decision)
    data_watch_init(); // data_watch.c: the host entry of set data_watch (before hostfn_seal)
    lua_mod_init();    // lua_mod.c: the host entry of set lua_mod (before hostfn_seal)
    sv_move_arrival_init();
    res_sv_wide_init(); // resolution.c: perspective camera aspect at ultrawide output
#endif
}

int rt_patch_set(const char *name) {
#if RT_PATCH_COUNT
    for (int i = 0; i < RT_PATCH_COUNT; i++)
        if (!strcmp(sets[i].name, name)) return i;
#endif
    (void)name;
    return -1;
}

int rt_patch_count(void) { return RT_PATCH_COUNT; }

const char *rt_patch_name(int set) {
#if RT_PATCH_COUNT
    if (set >= 0 && set < RT_PATCH_COUNT) return sets[set].name;
#endif
    (void)set;
    return NULL;
}

void rt_patch_enable(int set) {
#if RT_PATCH_COUNT
    if (set >= 0 && set < RT_PATCH_COUNT) rt_patch_on[set] = 1;
#else
    (void)set;
#endif
}
int rt_patch_enabled(int set) { return set >= 0 && set < RT_PATCH_COUNT && rt_patch_on[set]; }

void rt_patch_disable(int set) {
    if (set >= 0 && set < RT_PATCH_COUNT) rt_patch_on[set] = 0;
}

void rt_patch_switch(int set, int on) {
    if (set >= 0 && set < RT_PATCH_COUNT) __atomic_store_n(&rt_patch_on[set], (uint8_t)(on != 0), __ATOMIC_RELAXED);
}

void *rt_patch_page(void) {
#if RT_PATCH_COUNT
    return page;
#else
    return NULL;
#endif
}
