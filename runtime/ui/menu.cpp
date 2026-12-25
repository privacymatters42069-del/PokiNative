// The in-game menu core: Dear ImGui state, the event queue the window adapter fills, gamepad navigation, the Vulkan back
// end on our device, the menu's pages and the modal software keyboard. Free of any window system (menu.h). ImGui runs on
// the present path only, under gfx_present.c's present lock; the event functions only queue.
//
// The Vulkan set-up follows LAS Recomp's runtime/nvn/vulkan/imgui_glue.cpp (https://github.com/peiikai/LASRecomp @
// da35b83a9611d046a9a681aae668d7085954d37f, MIT, Copyright (c) 2026 Peiikai): dynamic rendering into the swapchain
// image, an internal descriptor pool, vertex buffers rotated over more frames than are in flight.
//
// The look (colours, rounding, the tab bar with L / R and Q / E, the window over a dimmed game) follows
// SavageWindRecomp's runtime/ui/menu.mm (https://github.com/Revivedx/SavageWindRecomp @
// 575ad88e02f9a89a9a885d90039d48af33c982f4, MIT, Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors,
// Copyright (c) 2026 Peiikai); the pages are rows of option_rows.cpp.
#include <atomic>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" int vk_taa_describe(char *buf, size_t cap);   // vk_taa.c: the overlay's words for DLAA / DLSS
extern "C" void vk_fsr_version(char *buf, size_t cap);   // vk_fsr.c: FSR 1 shader source version
extern "C" float vk_present_fsr3_shown_fps(void);        // gfx_present.c: successful FSR3 present-call rate
#include "../vk_slfg.h"
#include "imgui.h"
#include "imgui_internal.h"   // SetFocusID, NavCursorVisible
#include "backends/imgui_impl_vulkan.h"
// A private copy of stb_truetype, the parser Dear ImGui builds its font atlas with, to check a system font before the
// atlas gets it (font_usable). Its asserts only mark the font bad here.
static int g_font_bad;
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_assert(x) ((x) ? (void)0 : (void)(g_font_bad = 1))
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "imstb_truetype.h"
#pragma clang diagnostic pop
#include "ui/binds_page.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "fs.h"
#include "input.h"
#include "input_map.h"
#include "perfmon.h"
#include "platform/platform.h"
#include "swkbd.h"
#include "sysinfo.h"
#include "ui/menu.h"
#include "ui_text.h"
// host.h and vk.h pull in cpu.h, which is C only: the functions the menu needs from them, as declared there.
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rt_fatal(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
#if defined(__linux__)
void gfx_window_text_input(int on);
#endif
void vk_queue_lock(void);
void vk_queue_unlock(void);
void res_sizes(unsigned out[2], unsigned scene[2]);
double frame_step_limit_hz(void);
// host.h (data_patch.c): pad_prompts, the controller or the layout now ask for other prompt letters than this run shows.
int data_patch_prompts_restart(void);
// fs.h (romfs.c): romfs-patches-xbox was next to romfs-index.bin at start, and was loaded.
int romfs_xbox_prompts_ready(void);
int romfs_xbox_prompts_active(void);
extern const char rt_port_version[];
extern const char rt_port_build_type[];
extern const char rt_game_version_text[];
extern const uint64_t rt_application_id;
}

// Roboto Medium (Apache-2.0, ui/fonts/LICENSE-Roboto.txt) with Latin and Cyrillic glyphs.
#if defined(__linux__)
static const unsigned char roboto_ttf[] = {
#include "roboto_ttf.inc"
};
#else
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"   // #embed in C++
static const unsigned char roboto_ttf[] = {
#embed "fonts/Roboto-Medium.ttf"
};
#pragma clang diagnostic pop
#endif

// ---- open state, any thread
static std::atomic<int> g_open;     // the menu is open
static std::atomic<int> g_reset;    // opened or closed since the last laid-out frame: drop stale input

// g_open, the input block and the log line change together under open_lock, so they cannot disagree when the window thread
// (F1), the polling thread (combo) and the present path (Continue, B) race.
static PlatMutex open_lock = PLAT_MUTEX_INIT;

// want 0 or 1 sets the state; -1 flips it. Returns the new state.
static int change_open(int want) {
    plat_mutex_lock(&open_lock);
    int open = want < 0 ? !g_open.load() : want;
    if (g_open.load() != open) {
        g_open.store(open);
        g_reset.store(1);
        input_menu(open);
        rt_log("menu: %s", open ? "open" : "closed");
    }
    plat_mutex_unlock(&open_lock);
    return open;
}

static void set_open(int open) { change_open(open); }

static int g_failed_flag();
extern "C" int menu_is_open(void) { return g_open.load(std::memory_order_relaxed); }
static std::atomic<int> g_locked;
extern "C" void menu_lock(void) { g_locked.store(1); }
extern "C" int rt_knob(const char *name, const char *def);
extern "C" void menu_open_controls(void);
// F1 opens the full settings menu; TOTK_MENU_LOCK=1 limits it to Controls for compatibility.
extern "C" void menu_toggle(void) {
    if (g_failed_flag() || menu_text_entry_active()) return;
    static int lock = -1;
    if (lock < 0) lock = cfg_from_env("TOTK_MENU_LOCK") && rt_knob("MENU_LOCK", "0");
    if (lock) g_locked.store(1);
    if (g_locked.load() && !menu_is_open()) { menu_open_controls(); return; }
    change_open(-1);
}

// ---- events from the window adapter, queued while the menu or text entry is open; the present path hands them to ImGui
enum { EV_KEY, EV_POS, EV_BUTTON, EV_WHEEL, EV_FOCUS, EV_TEXT, EV_MAX = 256 };
struct Ev { int type, a, b; float x, y; char text[32]; };
static PlatMutex ev_lock = PLAT_MUTEX_INIT;
static Ev ev_q[EV_MAX];
static int ev_n;

static std::atomic<int> g_text_entry_open;
static PlatMutex g_text_entry_lock = PLAT_MUTEX_INIT;
static PlatEvent g_text_entry_done;
static PlatOnce g_text_entry_once = PLAT_ONCE_INIT;
static SwkbdRequest g_text_entry_req;
static char g_text_entry_prompt[0x101 * 4 + 1];
static char g_text_entry_text[KB_LIMIT * 4 + 1];
static int g_text_entry_result, g_text_entry_focused;

static void text_entry_event_init(void *) { plat_event_init(&g_text_entry_done, 1, 0); }

static void text_entry_finish(int accepted) {
    plat_mutex_lock(&g_text_entry_lock);
    if (!g_text_entry_open.load(std::memory_order_relaxed)) {
        plat_mutex_unlock(&g_text_entry_lock);
        return;
    }
    g_text_entry_result = accepted;
    g_text_entry_open.store(0, std::memory_order_release);
    plat_mutex_unlock(&g_text_entry_lock);
    plat_event_set(&g_text_entry_done);
}

extern "C" int menu_text_entry_active(void) { return g_text_entry_open.load(std::memory_order_acquire); }

extern "C" int menu_text_entry_run(const SwkbdRequest *req, uint16_t *out, size_t cap, size_t *n) {
    if (!req || !out || !n) rt_fatal("swkbd: invalid SDL text-entry request");
    plat_once(&g_text_entry_once, text_entry_event_init, NULL);
    plat_mutex_lock(&g_text_entry_lock);
    if (g_text_entry_open.load(std::memory_order_relaxed)) {
        plat_mutex_unlock(&g_text_entry_lock);
        rt_fatal("swkbd: overlapping SDL text-entry requests");
    }
    g_text_entry_req = *req;
    swkbd_utf16_to_utf8(req->prompt, 0x100, g_text_entry_prompt, sizeof g_text_entry_prompt);
    swkbd_utf16_to_utf8(req->initial, KB_LIMIT, g_text_entry_text, sizeof g_text_entry_text);
    g_text_entry_focused = 0;
    g_text_entry_result = 0;
    plat_event_reset(&g_text_entry_done);
    g_text_entry_open.store(1, std::memory_order_release);
    plat_mutex_unlock(&g_text_entry_lock);

    plat_mutex_lock(&ev_lock);
    ev_n = 0;
    plat_mutex_unlock(&ev_lock);
    g_reset.store(1, std::memory_order_relaxed);
#if defined(__linux__)
    gfx_window_text_input(1);
#endif
    plat_event_wait(&g_text_entry_done);
#if defined(__linux__)
    gfx_window_text_input(0);
#endif

    plat_mutex_lock(&g_text_entry_lock);
    int accepted = g_text_entry_result;
    *n = accepted ? swkbd_utf8_to_utf16(g_text_entry_text, out, cap) : 0;
    if (*n < cap) out[*n] = 0;
    plat_mutex_unlock(&g_text_entry_lock);
    return accepted;
}

static void push(Ev e) {
    if (!menu_is_open() && !menu_text_entry_active()) return;
    plat_mutex_lock(&ev_lock);
    if (e.type == EV_POS && ev_n && ev_q[ev_n - 1].type == EV_POS) ev_q[ev_n - 1] = e;   // only the newest position
    else if (ev_n < EV_MAX) ev_q[ev_n++] = e;
    plat_mutex_unlock(&ev_lock);
}

extern "C" void menu_event_key(int key, int down) { push({EV_KEY, key, down, 0, 0}); }
extern "C" void menu_event_mouse_pos(float x, float y) { push({EV_POS, 0, 0, x, y}); }
extern "C" void menu_event_mouse_button(int button, int down) { push({EV_BUTTON, button, down, 0, 0}); }
extern "C" void menu_event_wheel(float dx, float dy) { push({EV_WHEEL, 0, 0, dx, dy}); }
extern "C" void menu_event_focus(int focused) { push({EV_FOCUS, focused, 0, 0, 0}); }
extern "C" void menu_event_text(const char *text) {
    if (!text) return;
    Ev e = {};
    e.type = EV_TEXT;
    snprintf(e.text, sizeof e.text, "%s", text);
    push(e);
}

static void drain_events(ImGuiIO &io) {
    Ev q[EV_MAX];
    plat_mutex_lock(&ev_lock);
    int n = ev_n;
    for (int i = 0; i < n; i++) q[i] = ev_q[i];
    ev_n = 0;
    plat_mutex_unlock(&ev_lock);
    for (int i = 0; i < n; i++) {
        const Ev &e = q[i];
        switch (e.type) {
        case EV_KEY: io.AddKeyEvent((ImGuiKey)e.a, e.b != 0); break;
        case EV_POS: io.AddMousePosEvent(e.x, e.y); break;
        case EV_BUTTON: io.AddMouseButtonEvent(e.a, e.b != 0); break;
        case EV_WHEEL: io.AddMouseWheelEvent(e.x, e.y); break;
        case EV_FOCUS: io.AddFocusEvent(e.a != 0); break;
        case EV_TEXT: io.AddInputCharactersUTF8(e.text); break;
        }
    }
}

// ---- gamepad navigation: the Switch buttons of our SDL3 gamepad to ImGui's gamepad keys. Nintendo layout: A (east)
// activates, B (south) cancels.
static const struct { int bit; ImGuiKey key; } pad_keys[] = {
    {B_A, ImGuiKey_GamepadFaceDown}, {B_B, ImGuiKey_GamepadFaceRight}, {B_X, ImGuiKey_GamepadFaceUp},
    {B_Y, ImGuiKey_GamepadFaceLeft}, {B_L, ImGuiKey_GamepadL1}, {B_R, ImGuiKey_GamepadR1},
    {B_ZL, ImGuiKey_GamepadL2}, {B_ZR, ImGuiKey_GamepadR2}, {B_LEFT, ImGuiKey_GamepadDpadLeft},
    {B_UP, ImGuiKey_GamepadDpadUp}, {B_RIGHT, ImGuiKey_GamepadDpadRight}, {B_DOWN, ImGuiKey_GamepadDpadDown},
};
static uint64_t pad_prev;   // buttons at the last frame; a button held when the menu opened counts once released
static int stick_dir = -1;  // the D-pad button the left stick holds, -1 none

// The left stick moves the cursor as the D-pad does (ImGui's own stick handling only scrolls the page): past half way
// it holds the D-pad direction of its larger axis, kept until that axis falls under 0.35; ImGui repeats a held one.
static int stick_to_dpad(int32_t lx, int32_t ly) {
    float x = lx / 32767.0f, y = ly / 32767.0f;   // y up
    float along = stick_dir == B_LEFT ? -x : stick_dir == B_RIGHT ? x : stick_dir == B_UP ? y : stick_dir == B_DOWN ? -y : 0;
    if (stick_dir >= 0 && along > 0.35f) return stick_dir;
    if (fmaxf(fabsf(x), fabsf(y)) < 0.5f) return -1;
    return fabsf(x) > fabsf(y) ? (x < 0 ? B_LEFT : B_RIGHT) : (y > 0 ? B_UP : B_DOWN);
}

static void pad_events(ImGuiIO &io, int reset) {
    uint64_t b;
    int32_t lx, ly;
    int have = input_pad_read(&b, &lx, &ly);
    if (have) io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    else io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
    stick_dir = stick_to_dpad(lx, ly);
    if (stick_dir >= 0) b |= 1ull << stick_dir;
    if (reset) {
        pad_prev = b;
        return;
    }
    for (const auto &k : pad_keys) {
        uint64_t m = 1ull << k.bit;
        if ((b ^ pad_prev) & m) io.AddKeyEvent(k.key, (b & m) != 0);
    }
    pad_prev = b;
}

static size_t utf8_units(const char *s, size_t n) {
    size_t units = 0;
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        size_t bytes = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : 4;
        units += bytes == 4 ? 2 : 1;
        i += bytes < n - i ? bytes : n - i;
    }
    return units;
}

static int text_entry_filter(ImGuiInputTextCallbackData *data) {
    const SwkbdRequest *req = (const SwkbdRequest *)data->UserData;
    uint32_t c = data->EventChar;
    if (c > 0x10ffff || (c > 0xffff && req->numeric) ||
        (c <= 0xffff && !swkbd_allowed((uint16_t)c, req->disabled, req->numeric))) return 1;
    int start = data->SelectionStart < 0 ? 0
              : data->SelectionStart > data->BufTextLen ? data->BufTextLen : data->SelectionStart;
    int end = data->SelectionEnd < start ? start
            : data->SelectionEnd > data->BufTextLen ? data->BufTextLen : data->SelectionEnd;
    size_t used = utf8_units(data->Buf, (size_t)start) +
                  utf8_units(data->Buf + end, (size_t)(data->BufTextLen - end));
    return used + (c > 0xffff ? 2 : 1) > (size_t)req->max_len;
}

static size_t text_entry_units(const char *text) {
    uint16_t out[KB_LIMIT * 2];
    return swkbd_utf8_to_utf16(text, out, sizeof out / sizeof *out);
}

static ImVec4 menu_accent(void);

static void layout_text_entry(uint32_t w, uint32_t h, float scale) {
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2((float)w, (float)h), IM_COL32(0, 0, 0, 160));
    float ww = fminf(640 * scale, w * 0.9f), wh = fminf(260 * scale, h * 0.8f);
    ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ww, wh), ImGuiCond_Always);
    ImGui::Begin("##software-keyboard", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::TextColored(menu_accent(), "%s", ui_text(UI_SWKBD_TITLE));
    ImGui::TextWrapped("%s", g_text_entry_prompt[0] ? g_text_entry_prompt : ui_text(UI_SWKBD_PROMPT));
    ImGui::Spacing();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (!g_text_entry_focused) ImGui::SetKeyboardFocusHere();
    ImGuiInputTextFlags flags = ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_AutoSelectAll |
                                ImGuiInputTextFlags_EnterReturnsTrue;
    if (g_text_entry_req.password) flags |= ImGuiInputTextFlags_Password;
    bool enter = ImGui::InputText("##name", g_text_entry_text, sizeof g_text_entry_text, flags, text_entry_filter,
                                  &g_text_entry_req);
    g_text_entry_focused = 1;
    ImGui::TextDisabled("%s", ui_text(UI_SWKBD_PAD_HINT));
    ImGui::Spacing();
    bool can_accept = text_entry_units(g_text_entry_text) >= (size_t)g_text_entry_req.min_len;
    if (!can_accept) ImGui::BeginDisabled();
    bool accept = ImGui::Button(ui_text(UI_SWKBD_OK), ImVec2(ww * 0.42f, 0));
    if (!can_accept) ImGui::EndDisabled();
    ImGui::SameLine();
    bool cancel = ImGui::Button(ui_text(UI_SWKBD_CANCEL), ImVec2(ww * 0.42f, 0));
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || cancel)
        text_entry_finish(0);
    else if (can_accept && (enter || accept || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false)))
        text_entry_finish(1);
    ImGui::End();
}

// ---- ImGui and its Vulkan back end (present path)
static int g_ctx_ok;              // context made
static std::atomic<int> g_failed; // set-up failed for good (the menu stays closed)
static int g_failed_flag() { return g_failed.load(std::memory_order_relaxed); }
static int g_vk_ok;               // back end initialised for g_vk_fmt
static VkFormat g_vk_fmt;
static float g_font_scale;        // the scale of the uploaded font atlas; 0 when none is uploaded
static float g_style_scale;       // the scale the style was last sized for
static ImGuiStyle g_base_style;   // the menu's style at 1080 lines
static uint64_t g_last_ns;
static uint64_t g_cost_ns, g_cost_frames;   // CPU time of layout and recording while open, logged per 600 frames

// Sizes are tuned for 1080 lines and follow the window's height. Under 720 lines at 100% display scale they stay at the
// 720 size; that floor grows with the window's DPI, so a small window on a 150% or 200% display (sizes are physical
// pixels) still gets text as large as the display scale asks for.
static float menu_scale(uint32_t h) {
    float least = 720.0f * (float)gfx_window_dpi() / 96.0f;
    return ((float)h >= least ? (float)h : least) / 1080.0f;
}

// Edition colours: Violet uses indigo and purple; Scarlet uses wine and coral.
enum MenuEdition { MENU_EDITION_UNKNOWN, MENU_EDITION_VIOLET, MENU_EDITION_SCARLET };

static MenuEdition menu_edition(void) {
    if (rt_application_id == 0x01008F6008C5E000ULL) return MENU_EDITION_VIOLET;
    if (rt_application_id == 0x0100A3D008C5C000ULL) return MENU_EDITION_SCARLET;
    return MENU_EDITION_UNKNOWN;
}

static ImVec4 menu_accent(void) {
    switch (menu_edition()) {
    case MENU_EDITION_VIOLET: return ImVec4(0.706f, 0.604f, 1.0f, 1);
    case MENU_EDITION_SCARLET: return ImVec4(1.0f, 0.502f, 0.435f, 1);
    default: return ImVec4(0.93f, 0.76f, 0.33f, 1);
    }
}

static ImVec4 menu_accent_hover(void) {
    switch (menu_edition()) {
    case MENU_EDITION_VIOLET: return ImVec4(0.36f, 0.25f, 0.50f, 1);
    case MENU_EDITION_SCARLET: return ImVec4(0.55f, 0.18f, 0.22f, 1);
    default: return ImVec4(0.15f, 0.36f, 0.25f, 1);
    }
}

static void style_init(ImGuiStyle &s) {
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 14; s.FrameRounding = 8; s.GrabRounding = 8; s.TabRounding = 8; s.ChildRounding = 10;
    s.WindowPadding = ImVec2(28, 22); s.FramePadding = ImVec2(14, 8); s.ItemSpacing = ImVec2(14, 12);
    s.WindowBorderSize = 0; s.ScrollbarSize = 18;
    ImVec4 *c = s.Colors;
    ImVec4 accent = menu_accent(), hovered = menu_accent_hover();
    c[ImGuiCol_WindowBg] = menu_edition() == MENU_EDITION_VIOLET ? ImVec4(0.06f, 0.055f, 0.10f, 0.94f)
                          : menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.09f, 0.035f, 0.047f, 0.94f)
                          : ImVec4(0.06f, 0.09f, 0.08f, 0.94f);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Text] = ImVec4(0.96f, 0.94f, 0.88f, 1);
    c[ImGuiCol_TextDisabled] = menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.68f, 0.60f, 0.60f, 1)
                             : menu_edition() == MENU_EDITION_VIOLET ? ImVec4(0.64f, 0.62f, 0.70f, 1)
                             : ImVec4(0.62f, 0.64f, 0.58f, 1);
    c[ImGuiCol_Button] = menu_edition() == MENU_EDITION_VIOLET ? ImVec4(0.14f, 0.12f, 0.22f, 1)
                       : menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.22f, 0.09f, 0.11f, 1)
                       : ImVec4(0.14f, 0.22f, 0.18f, 1);
    c[ImGuiCol_ButtonHovered] = hovered;
    c[ImGuiCol_ButtonActive] = menu_edition() == MENU_EDITION_VIOLET ? ImVec4(0.50f, 0.36f, 0.76f, 1)
                             : menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.82f, 0.28f, 0.32f, 1)
                             : ImVec4(0.21f, 0.50f, 0.34f, 1);
    c[ImGuiCol_Tab] = menu_edition() == MENU_EDITION_VIOLET ? ImVec4(0.11f, 0.09f, 0.17f, 1)
                    : menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.16f, 0.06f, 0.08f, 1)
                    : ImVec4(0.12f, 0.18f, 0.15f, 1);
    c[ImGuiCol_TabHovered] = hovered;
    c[ImGuiCol_TabSelected] = menu_edition() == MENU_EDITION_VIOLET ? ImVec4(0.29f, 0.20f, 0.48f, 1)
                            : menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.48f, 0.14f, 0.18f, 1)
                            : ImVec4(0.21f, 0.44f, 0.31f, 1);
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_NavCursor] = accent;
    c[ImGuiCol_Separator] = menu_edition() == MENU_EDITION_VIOLET ? ImVec4(0.36f, 0.32f, 0.48f, 1)
                          : menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.42f, 0.27f, 0.29f, 1)
                          : ImVec4(0.30f, 0.36f, 0.30f, 1);
}

static void make_context(void) {
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendPlatformName = "totk_menu";
    style_init(g_base_style);
    ImGui::GetStyle() = g_base_style;
    g_ctx_ok = 1;
}

static void vk_down(void) {
    if (!g_vk_ok) return;
    ImGui_ImplVulkan_Shutdown();
    g_vk_ok = 0;
    g_font_scale = 0;
}

static int vk_up(const MenuTarget *t) {
    if (g_vk_ok && g_vk_fmt == t->format) return 1;
    if (g_vk_ok) {   // the swapchain changed format: pipelines for the new one
        vk_queue_lock();
        vkQueueWaitIdle(t->queue);
        vk_queue_unlock();
        vk_down();
    }
    ImGui_ImplVulkan_InitInfo ii = {};
    ii.ApiVersion = VK_API_VERSION_1_3;
    ii.Instance = t->instance;
    ii.PhysicalDevice = t->phys;
    ii.Device = t->device;
    ii.QueueFamily = t->queue_family;
    ii.Queue = t->queue;
    ii.DescriptorPoolSize = 16;
    ii.MinImageCount = 2;
    ii.ImageCount = 4;   // vertex buffers rotate per recorded frame: more than gfx_present.c's 2 frames in flight
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.UseDynamicRendering = true;
    g_vk_fmt = t->format;
    ii.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_vk_fmt;
    if (!ImGui_ImplVulkan_Init(&ii)) return 0;
    g_vk_ok = 1;
    return 1;
}

// Roboto Medium (Latin, Cyrillic, dashes and quotes) at 26 px per 1080 lines, with the glyphs of the Japanese, Korean
// and Chinese language names merged in from a system font when there is one (each language is named in its own script).
// Made again when the window height changes; the old texture goes after the queue is idle (CreateFontsTexture).
static const ImWchar kRanges[] = {0x0020, 0x00FF, 0x0400, 0x052F, 0x2010, 0x2027, 0};
static const struct { const char *lang; UiTextId name; } kCjk[] = {
    {"ja", UI_MENU_LANGNAME_JA}, {"ko", UI_MENU_LANGNAME_KO}, {"zh-Hans", UI_MENU_LANGNAME_ZH_HANS},
    {"zh-Hant", UI_MENU_LANGNAME_ZH_HANT},
};

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// 1 when Dear ImGui can take this font file: more than the 100 bytes AddFontFromMemoryTTF asserts on, every table of its
// directory inside the file (stb_truetype reads tables without bounds checks, so a cut-off file faults when the glyphs
// are made), and stb_truetype parses it. ImGui asserts on a font it cannot parse, and an assert ends the process with
// 0xc0000409 and no line in the log.
static int font_usable(const uint8_t *d, uint64_t n) {
    if (!d || n <= 100 || n > INT_MAX) return 0;
    int off = stbtt_GetFontOffsetForIndex(d, 0);
    if (off < 0 || (uint64_t)off + 12 > n) return 0;
    uint32_t tables = (uint32_t)d[off + 4] << 8 | d[off + 5];
    if ((uint64_t)off + 12 + 16ull * tables > n) return 0;
    for (uint32_t i = 0; i < tables; i++) {
        const uint8_t *r = d + off + 12 + 16 * i;
        if ((uint64_t)be32(r + 8) + be32(r + 12) > n) return 0;
    }
    stbtt_fontinfo fi;
    g_font_bad = 0;
    return stbtt_InitFont(&fi, d, off) && !g_font_bad;
}

extern "C" int menu_font_check(void) {
    uint64_t n = sizeof roboto_ttf;
    uint8_t *bad = (uint8_t *)malloc(n);
    if (!bad) return 0;
    memcpy(bad, roboto_ttf, n);
    uint32_t tables = (uint32_t)bad[4] << 8 | bad[5];
    for (uint32_t i = 0; i < tables; i++)
        if (!memcmp(bad + 12 + 16 * i, "cmap", 4)) memset(bad + 12 + 16 * i, 0, 4);   // no character map
    int ok = font_usable(roboto_ttf, n) && !font_usable(roboto_ttf, 4096) && !font_usable(roboto_ttf, 100) &&
             !font_usable(bad, n);
    memset(bad, 0, 4);             // an unknown font tag
    ok = ok && !font_usable(bad, n);
    free(bad);
    return ok;
}

static int fonts_up(float scale) {
    enum { N = sizeof kCjk / sizeof *kCjk };
    ImFontAtlas *fa = ImGui::GetIO().Fonts;
    fa->Clear();
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    fa->AddFontFromMemoryTTF((void *)roboto_ttf, (int)sizeof roboto_ttf, 26.0f * scale, &fc, kRanges);
    uint8_t *data[N] = {};
    ImVector<ImWchar> ranges[N];
    int merged = 0;
    for (int i = 0; i < N; i++) {
        char path[512];
        uint64_t size = 0;
        if (!plat_font_path(kCjk[i].lang, path, sizeof path) || !(data[i] = plat_file_read(path, &size))) continue;
        if (!font_usable(data[i], size)) {
            rt_log("menu: system font %s left out: the font parser cannot read it (%llu bytes)", path,
                   (unsigned long long)size);
            free(data[i]);
            data[i] = NULL;
            continue;
        }
        merged++;
        ImFontGlyphRangesBuilder b;
        b.AddText(ui_text_in("en", kCjk[i].name));
        b.BuildRanges(&ranges[i]);
        ImFontConfig mc;
        mc.MergeMode = true;
        mc.FontDataOwnedByAtlas = false;
        fa->AddFontFromMemoryTTF(data[i], (int)size, 26.0f * scale, &mc, ranges[i].Data);
    }
    vk_queue_lock();   // the upload submits on the queue and waits for it
    int ok = ImGui_ImplVulkan_CreateFontsTexture();
    vk_queue_unlock();
    fa->ClearInputData();   // the glyphs are in the texture: the font files and the pixels are not needed again
    fa->ClearTexData();
    for (uint8_t *d : data) free(d);
    rt_log("menu: font atlas at %.1f px, language names from %d of %d system fonts", 26.0f * scale, merged, (int)N);
    g_font_scale = ok ? scale : 0;
    return ok;
}

extern "C" void menu_vk_release(void) {
    if (g_ctx_ok) vk_down();
}

// ---- test hooks
// TOTK_MENU_TEST=<frame>[:<frames per page>]: at that presented frame the menu opens on its first tab; each tab stays
// <frames per page> frames (default 30) and its last frame's swapchain image goes to TOTK_MENU_TEST_DIR (default: the
// working directory) as menu-test-<frame>-<page>.png; after the last tab the menu closes.
// TOTK_MENU_TEST_SET=<frame>:<key>=<value>[,<key>=<value>...][;<frame>:...]: cfg_set of each key (TOTK_ prefix
// optional) at that presented frame; changes live settings with no input, menu open or not. totk.ini is written only by
// the pseudo-key SAVE=1 (cfg_save, as a row change does; a failed write shows the menu's save note).
enum { TAB_GRAPHICS, TAB_DISTANCE, TAB_SETTINGS, TAB_CONTROLS, TAB_ADVANCED, TAB_DEVELOPER, TAB_LOGS, TAB_SAVES, TAB_COUNT };
enum { TEST_PAGE_FRAMES = 30, TEST_SETS = 16 };
struct TestSet { uint64_t frame; char key[64], value[64]; };
static struct {
    int parsed;
    uint64_t at;          // TOTK_MENU_TEST frame; 0 none
    uint64_t per_page;
    uint64_t opened;      // the frame the hook opened the menu; 0 not yet
    int page;             // the tab being shot; -1 none
    TestSet sets[TEST_SETS];
    int n_sets, next_set; // TOTK_MENU_TEST_SET, in frame order
} g_test = {0, 0, 0, 0, -1, {}, 0, 0};

static void test_parse(void) {
    g_test.parsed = 1;
    if (const char *e = cfg_get("TOTK_MENU_TEST")) {
        long long at = atoll(e), per = 0;
        if (const char *c = strchr(e, ':')) per = atoll(c + 1);
        g_test.at = at > 0 ? (uint64_t)at : 0;
        g_test.per_page = per > 0 ? (uint64_t)per : TEST_PAGE_FRAMES;
    }
    const char *s = cfg_get("TOTK_MENU_TEST_SET");
    while (s && *s) {   // groups "<frame>:<key>=<value>,..." separated by ';'
        char *end;
        unsigned long long f = strtoull(s, &end, 10);
        if (*end != ':') break;
        s = end + 1;
        while (*s && *s != ';' && g_test.n_sets < TEST_SETS) {
            size_t n = strcspn(s, ",;");
            const char *eq = (const char *)memchr(s, '=', n);
            if (eq) {
                TestSet &t = g_test.sets[g_test.n_sets++];
                t.frame = f;
                int kn = (int)(eq - s), vn = (int)(s + n - eq - 1);
                snprintf(t.key, sizeof t.key, "%s%.*s", strncmp(s, "TOTK_", 5) ? "TOTK_" : "", kn, s);
                snprintf(t.value, sizeof t.value, "%.*s", vn, eq + 1);
            }
            s += n;
            if (*s == ',') s++;
        }
        while (*s && *s != ';') s++;
        if (*s == ';') s++;
    }
    if (g_test.at || g_test.n_sets)
        rt_log("menu: test hook: open at frame %llu, %llu frames per page, %d settings changes",
               (unsigned long long)g_test.at, (unsigned long long)g_test.per_page, g_test.n_sets);
}

static void test_apply_sets(uint64_t frame) {
    for (; g_test.next_set < g_test.n_sets && g_test.sets[g_test.next_set].frame <= frame; g_test.next_set++) {
        const TestSet &t = g_test.sets[g_test.next_set];
        rt_log("menu: test hook: frame %llu: %s=%s", (unsigned long long)frame, t.key, t.value);
        if (!strcmp(t.key, "TOTK_SAVE")) rt_log("menu: test hook: cfg_save %s", cfg_save() ? "wrote" : "failed");
        else cfg_set(t.key, t.value);
    }
}

// ---- the lists the Graphics and Settings tabs build
enum { MAX_GPUS = 8 };
static char g_gpu_names[MAX_GPUS][VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
static int g_gpu_n = -1;   // -1: not listed yet

// The Vulkan devices in vkEnumeratePhysicalDevices order, which TOTK_GPU_INDEX counts in (vk_device.c pick_device).
static void list_gpus(VkInstance inst) {
    if (g_gpu_n >= 0) return;
    VkPhysicalDevice pd[MAX_GPUS];
    uint32_t n = MAX_GPUS;
    if (vkEnumeratePhysicalDevices(inst, &n, pd) < 0) n = 0;   // VK_INCOMPLETE keeps the first MAX_GPUS
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pd[i], &p);
        snprintf(g_gpu_names[i], sizeof g_gpu_names[i], "%s", p.deviceName);
    }
    g_gpu_n = (int)n;
}

// Launcher window sizes plus the existing common 16:9 sizes.
static const int kSizes[][2] = {{800, 450},  {854, 480},  {960, 720},  {1200, 800}, {1280, 720}, {1280, 800},
                                {1366, 768}, {1440, 1080},
                                {1600, 900}, {1620, 1080}, {1920, 1080}, {1920, 1200}, {2560, 1080}, {2560, 1440},
                                {3200, 1800}, {3440, 1440}, {3840, 2160}, {5120, 1440}, {720, 1280}, {1080, 1920}};
enum { MAX_SIZES = sizeof kSizes / sizeof *kSizes + 1 };

static void row_window_size(void) {
    int sz[MAX_SIZES][2], n = 0, mw = 0, mh = 0, cw = 0, ch = 0;
    int have = gfx_window_monitor_size(&mw, &mh);
    int cur_ok = sscanf(cfg_value("TOTK_WINDOW_SIZE"), "%dx%d", &cw, &ch) == 2;
    bool listed = false;
    for (size_t i = 0; i < sizeof kSizes / sizeof *kSizes; i++) {
        int w = kSizes[i][0], h = kSizes[i][1];
        bool cur = cur_ok && w == cw && h == ch;
        if (have && (w > mw || h > mh) && !cur && !(w == 1920 && h == 1080)) continue;
        listed |= cur;
        sz[n][0] = w, sz[n][1] = h, n++;
    }
    if (cur_ok && !listed) {   // the current size where its area puts it
        int at = n;
        while (at > 0 && (long)sz[at - 1][0] * sz[at - 1][1] > (long)cw * ch) at--;
        memmove(sz[at + 1], sz[at], sizeof sz[0] * (n - at));
        sz[at][0] = cw, sz[at][1] = ch, n++;
    }
    char vals[MAX_SIZES][24], shown[MAX_SIZES][32];
    const char *pv[MAX_SIZES], *pn[MAX_SIZES];
    for (int i = 0; i < n; i++) {
        snprintf(vals[i], sizeof vals[i], "%dx%d", sz[i][0], sz[i][1]);
        snprintf(shown[i], sizeof shown[i], "%d × %d", sz[i][0], sz[i][1]);   // U+00D7, the multiplication sign
        pv[i] = vals[i];
        pn[i] = shown[i];
    }
    opt_choice_list("TOTK_WINDOW_SIZE", UI_MENU_WINDOW_SIZE, pv, pn, n, UI_MENU_WINDOW_SIZE_DESC);
}

static void row_gpu(void) {
    const char *vals[MAX_GPUS + 1], *names[MAX_GPUS + 1];
    char idx[MAX_GPUS][4];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_GPU_AUTO);
    for (int i = 0; i < g_gpu_n; i++) {
        snprintf(idx[i], sizeof idx[i], "%d", i);
        vals[i + 1] = idx[i];
        names[i + 1] = g_gpu_names[i];
    }
    opt_choice_list("TOTK_GPU_INDEX", UI_MENU_GPU, vals, names, g_gpu_n + 1, UI_MENU_GPU_DESC);
}

// The game language: one entry per language TotK ships (a Switch code that names it), each under its own name. The
// Switch's Portuguese is not among them.
static void row_game_lang(void) {
    static const struct { const char *code; UiTextId name; } langs[] = {
        {"en-US", UI_MENU_LANGNAME_EN}, {"ja", UI_MENU_LANGNAME_JA}, {"fr", UI_MENU_LANGNAME_FR},
        {"de", UI_MENU_LANGNAME_DE}, {"it", UI_MENU_LANGNAME_IT}, {"es", UI_MENU_LANGNAME_ES},
        {"nl", UI_MENU_LANGNAME_NL}, {"ru", UI_MENU_LANGNAME_RU},
        {"zh-Hans", UI_MENU_LANGNAME_ZH_HANS}, {"zh-Hant", UI_MENU_LANGNAME_ZH_HANT}, {"ko", UI_MENU_LANGNAME_KO},
    };
    enum { N = sizeof langs / sizeof *langs + 1 };
    const char *vals[N], *names[N];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_GAME_LANG_AUTO);
    const char *now = cfg_value("TOTK_LANG");
    int cur = *now ? -1 : 0;
    for (int i = 1; i < N; i++) {
        vals[i] = langs[i - 1].code;
        names[i] = menu_text(langs[i - 1].name);
        if (*now && !strcmp(ui_text_lang(now), ui_text_lang(vals[i]))) cur = i;   // en-GB is English too
    }
    opt_choice_list("TOTK_LANG", UI_MENU_GAME_LANG, vals, names, N, UI_MENU_GAME_LANG_DESC, cur);
}

// The frame limit (frame_rate.c): unset, the older fps60 = 0 still means 30. The monitor choice shows the rate it gives.
static void row_fps_limit() {
    // 40 and 45: the Steam Deck's screen runs at 40 to 60 Hz (the OLED to 90); 40 divides 40 and 120 Hz evenly
    static const char *const vals[] = {"30", "40", "45", "60", "90", "120", "144", "display"};
    static const UiTextId ids[] = {UI_MENU_FPS_30, UI_MENU_FPS_40,  UI_MENU_FPS_45,  UI_MENU_FPS_60,
                                   UI_MENU_FPS_90, UI_MENU_FPS_120, UI_MENU_FPS_144, UI_MENU_FPS_DISPLAY};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    for (int i = 0; i < N; i++) names[i] = menu_text(ids[i]);
    static char display[64];
    double hz = gfx_window_refresh_hz();
    if (hz > 0) {
        snprintf(display, sizeof display, menu_text(UI_MENU_FPS_DISPLAY_HZ), hz);
        names[N - 1] = display;
    }
    const char *set = cfg_get("TOTK_FPS_LIMIT"), *old = cfg_get("TOTK_FPS60");
    int cur = (!set || !*set) && old && !strcmp(old, "0") ? 0 : -1;
    opt_choice_list("TOTK_FPS_LIMIT", UI_MENU_FPS_LIMIT, vals, names, N, UI_MENU_FPS_LIMIT_DESC, cur);
}

// The menu's name of a TOTK_VK_PRESENT mode (gfx_window_present_mode); NULL for another.
static const char *present_name(const char *mode) {
    static const struct { const char *mode; UiTextId name; } names[] = {
        {"mailbox", UI_MENU_PRESENT_MAILBOX}, {"fifo", UI_MENU_PRESENT_VSYNC}, {"immediate", UI_MENU_PRESENT_IMMEDIATE},
    };
    for (const auto &n : names)
        if (!strcmp(n.mode, mode)) return menu_text(n.name);
    return nullptr;
}

// "in use: VSync" under the Presentation value when the swapchain got another mode than the setting (a driver without
// mailbox gets fifo); NULL when they agree or before the first swapchain.
static const char *present_note(void) {
    const char *got = gfx_window_present_mode(), *name = present_name(got);
    if (!*got || !strcmp(got, cfg_value("TOTK_VK_PRESENT")) || !name) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PRESENT_IN_USE), name);
    return note;
}

// The output resolution with the current value inserted where its area puts it when the fixed list lacks it (the Deck
// profile ships 1280x800): without this the row shows the raw value and the first step lands on the first entry,
// because opt_choice_list cannot find the value in its list. Also "in use: W x H" when the running scene still has
// another size than the setting (res_init read TOTK_OUTPUT_RES at start; a change needs a restart).
static bool row_output_res(void) {
    static const char *const kRes[] = {
        "800x450", "854x480", "1280x720", "1920x1080", "2560x1440", "3840x2160", "2560x1080",
        "3440x1440", "5120x1440", "1440x1080", "1620x1080", "1280x800", "1920x1200", "1080x1920"};
    static const char *const kResNames[] = {
        "450p (800 x 450)", "480p (854 x 480)", "720p (1280 x 720)", "1920 x 1080", "1440p (2560 x 1440)",
        "2160p / 4K (3840 x 2160)", "2560 x 1080 (21:9)", "3440 x 1440 (21:9)", "5120 x 1440 (32:9)",
        "1440 x 1080 (4:3)", "1620 x 1080 (3:2)", "1280 x 800 (16:10)", "1920 x 1200 (16:10)",
        "1080 x 1920 (9:16)"};
    const int K = (int)(sizeof kRes / sizeof *kRes);
    int sz[K + 1][2], src[K + 1], n = 0, cw = 0, ch = 0;
    int cur_ok = sscanf(cfg_value("TOTK_OUTPUT_RES"), "%dx%d", &cw, &ch) == 2;
    bool listed = false;
    for (int i = 0; i < K; i++) {
        int w = 0, h = 0;
        sscanf(kRes[i], "%dx%d", &w, &h);
        if (cur_ok && w == cw && h == ch) listed = true;
        sz[n][0] = w, sz[n][1] = h, src[n] = i, n++;
    }
    if (cur_ok && !listed) {   // the current size where its area puts it (row_window_size's pattern)
        int at = n;
        while (at > 0 && (long)sz[at - 1][0] * sz[at - 1][1] > (long)cw * ch) at--;
        memmove(sz[at + 1], sz[at], sizeof sz[0] * (n - at));
        memmove(src + at + 1, src + at, sizeof src[0] * (n - at));
        sz[at][0] = cw, sz[at][1] = ch, src[at] = K, n++;
    }
    char vals[K + 1][24], shown[K + 1][40];
    const char *pv[K + 1], *pn[K + 1];
    for (int i = 0; i < n; i++) {
        snprintf(vals[i], sizeof vals[i], "%dx%d", sz[i][0], sz[i][1]);
        if (src[i] == K) snprintf(shown[i], sizeof shown[i], "%d × %d", sz[i][0], sz[i][1]);
        else snprintf(shown[i], sizeof shown[i], "%s", kResNames[src[i]]);
        pv[i] = vals[i], pn[i] = shown[i];
    }
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    char now[24];
    snprintf(now, sizeof now, "%ux%u", out[0], out[1]);
    static char note[64];
    const char *in_use = nullptr;
    if (strcmp(now, cfg_value("TOTK_OUTPUT_RES"))) {
        snprintf(note, sizeof note, menu_text(UI_MENU_PRESENT_IN_USE), now);
        in_use = note;
    }
    return opt_choice_list("TOTK_OUTPUT_RES", UI_MENU_OUTPUT_RES, pv, pn, n, UI_MENU_OUTPUT_RES_DESC, -1, in_use);
}

// ---- the tabs
// Colour adjustment (vk_color.c): a profile writes the four values (STS78721's presets, issue #136); moving one of them
// makes the profile Custom.
static void rows_color(void) {
    static const struct { const char *name, *b, *c, *s, *g; } presets[] = {
        {"default", "0", "100", "100", "1"}, {"vivid", "0", "115", "135", "0.95"}, {"clarity", "2", "110", "115", "1"}};
    static const UiTextId names[] = {UI_MENU_COLOR_DEFAULT, UI_MENU_COLOR_VIVID, UI_MENU_COLOR_CLARITY,
                                     UI_MENU_COLOR_CUSTOM};
    opt_group(UI_MENU_COLOR);
    if (opt_choice("TOTK_COLOR_PRESET", UI_MENU_COLOR_PRESET, names, 4, UI_MENU_COLOR_PRESET_DESC)) {
        const char *p = cfg_value("TOTK_COLOR_PRESET");
        for (const auto &e : presets)
            if (!strcmp(p, e.name)) {
                cfg_set("TOTK_COLOR_BRIGHTNESS", e.b), cfg_set("TOTK_COLOR_CONTRAST", e.c);
                cfg_set("TOTK_COLOR_SATURATION", e.s), cfg_set("TOTK_COLOR_GAMMA", e.g);
                cfg_save();
            }
    }
    bool moved = opt_slider("TOTK_COLOR_BRIGHTNESS", UI_MENU_COLOR_BRIGHTNESS, -30, 30, UI_MENU_COLOR_BRIGHTNESS_DESC, 1,
                            "%+.0f %%");
    moved |= opt_slider("TOTK_COLOR_CONTRAST", UI_MENU_COLOR_CONTRAST, 70, 150, UI_MENU_COLOR_CONTRAST_DESC, 5, "%.0f %%");
    moved |= opt_slider("TOTK_COLOR_SATURATION", UI_MENU_COLOR_SATURATION, 50, 200, UI_MENU_COLOR_SATURATION_DESC, 5,
                        "%.0f %%");
    moved |= opt_slider("TOTK_COLOR_GAMMA", UI_MENU_COLOR_GAMMA, 0.8f, 1.2f, UI_MENU_COLOR_GAMMA_DESC, 0.02f, "%.2f");
    if (moved && strcmp(cfg_value("TOTK_COLOR_PRESET"), "custom")) {
        cfg_set("TOTK_COLOR_PRESET", "custom");
        cfg_save();
    }
}

struct MenuPresetSetting {
    const char *key;
    const char *values[3];
};

static const MenuPresetSetting kPerformancePresetSettings[] = {
    {"TOTK_SHADOW_RES", {"0", "off", "3072"}},
    {"TOTK_AO", {"1", "0", "3"}},
    {"TOTK_INDIRECT_LIGHT", {"1", "0", "3"}},
    {"TOTK_CORE_LAZY", {"1", "1", "1"}},
    {"TOTK_ACQUIRE_AHEAD", {"1", "1", "1"}},
#ifdef _WIN32
    {"TOTK_RUN_AHEAD", {"0", "0", "0"}},
#else
    {"TOTK_RUN_AHEAD", {"1", "1", "1"}},
#endif
};

static bool preset_set_value(const char *key, const char *value) {
    if (cfg_from_env(key) || !strcmp(cfg_value(key), value)) return false;
    cfg_set(key, value);
    return true;
}

static void apply_performance_preset(int preset) {
    bool changed = false;
    for (const MenuPresetSetting &setting : kPerformancePresetSettings)
        changed |= preset_set_value(setting.key, setting.values[preset]);
    if (changed) opt_save_soon();
}

static void tab_graphics(float scale) {
    opt_begin("##graphics", scale);
    opt_group(UI_MENU_GROUP_DISPLAY);
    opt_toggle("TOTK_FULLSCREEN", UI_MENU_FULLSCREEN, UI_MENU_FULLSCREEN_DESC);
    row_window_size();
    static const UiTextId present[] = {UI_MENU_PRESENT_MAILBOX, UI_MENU_PRESENT_VSYNC, UI_MENU_PRESENT_IMMEDIATE};
    opt_choice("TOTK_VK_PRESENT", UI_MENU_PRESENT, present, 3, UI_MENU_PRESENT_DESC, present_note());
    row_gpu();

    opt_group(UI_MENU_GRAPHICS);
    if (row_output_res()) {
        if (!cfg_from_env("TOTK_SVHOST_TEST")) cfg_set("TOTK_SVHOST_TEST", "1");
        opt_save_soon();
    }
    static const UiTextId aspect[] = {UI_MENU_ASPECT_FIT, UI_MENU_ASPECT_STRETCH};
    opt_choice("TOTK_ASPECT", UI_MENU_ASPECT, aspect, 2, UI_MENU_ASPECT_DESC);

    opt_group(UI_MENU_GROUP_SCALING);
    static const UiTextId up[] = {UI_MENU_UPSCALER_FSR, UI_MENU_UPSCALER_BILINEAR};
    opt_choice("TOTK_UPSCALER", UI_MENU_UPSCALER, up, 2, UI_MENU_UPSCALER_DESC);
    opt_slider("TOTK_SHARPNESS", UI_MENU_SHARPNESS, 0, 100, UI_MENU_SHARPNESS_DESC, 5, "%.0f %%");

    opt_group(UI_MENU_GROUP_TEMPORAL);
    static const UiTextId on_off[] = {UI_MENU_OFF, UI_MENU_ON};
    if (opt_choice("TOTK_DLAA", UI_MENU_DLAA, on_off, 2, UI_MENU_DLAA_DESC)) {
        if (cfg_bool("TOTK_DLAA")) {
            if (!cfg_from_env("TOTK_FSR2")) cfg_set("TOTK_FSR2", "0");
            if (!cfg_from_env("TOTK_FSR3")) cfg_set("TOTK_FSR3", "0");
        }
        opt_save_soon();
    }
    if (opt_choice("TOTK_FSR2", UI_MENU_FSR2, on_off, 2, UI_MENU_FSR2_DESC)) {
        if (cfg_bool("TOTK_FSR2")) {
            if (!cfg_from_env("TOTK_DLAA")) cfg_set("TOTK_DLAA", "0");
            if (!cfg_from_env("TOTK_FSR3")) cfg_set("TOTK_FSR3", "0");
        }
        opt_save_soon();
    }
    if (opt_choice("TOTK_FSR3", UI_MENU_FSR3, on_off, 2, UI_MENU_FSR3_DESC)) {
        if (cfg_bool("TOTK_FSR3")) {
            if (!cfg_from_env("TOTK_DLAA")) cfg_set("TOTK_DLAA", "0");
            if (!cfg_from_env("TOTK_FSR2")) cfg_set("TOTK_FSR2", "0");
        }
        opt_save_soon();
    }
    static const char *const dlss_values[] = {"game", "window", "3840x2160"};
    const char *dlss_names[] = {menu_text(UI_MENU_OUTPUT_RES), menu_text(UI_MENU_WINDOW_SIZE), "4K (3840 x 2160)"};
    opt_choice_list("TOTK_DLSS_OUT", UI_MENU_DLSS_OUT, dlss_values, dlss_names, 3, UI_MENU_DLSS_OUT_DESC);
    static const char *const fsr2_values[] = {"game", "window"};
    const char *fsr2_names[] = {menu_text(UI_MENU_OUTPUT_RES), menu_text(UI_MENU_WINDOW_SIZE)};
    opt_choice_list("TOTK_FSR2_OUT", UI_MENU_FSR2_OUT, fsr2_values, fsr2_names, 2, UI_MENU_FSR2_OUT_DESC);
    opt_choice_list("TOTK_FSR3_OUT", UI_MENU_FSR3_OUT, fsr2_values, fsr2_names, 2, UI_MENU_FSR3_OUT_DESC);
    static const char *const preset_values[] = {"5", "11"};
    const char *preset_names[] = {menu_text(UI_MENU_DLSS_CNN), menu_text(UI_MENU_DLSS_TRANSFORMER)};
    opt_choice_list("TOTK_DLAA_PRESET", UI_MENU_DLAA_PRESET, preset_values, preset_names, 2,
                    UI_MENU_DLAA_PRESET_DESC);

    opt_group(UI_MENU_GROUP_FRAMEGEN);
    static const char *const framegen_values[] = {"0", "2", "3", "4"};
    const char *framegen_names[] = {menu_text(UI_MENU_OFF), menu_text(UI_MENU_FRAMEGEN_2X),
                                    menu_text(UI_MENU_FRAMEGEN_3X), menu_text(UI_MENU_FRAMEGEN_4X)};
    if (opt_choice_list("TOTK_FRAMEGEN", UI_MENU_FRAMEGEN, framegen_values, framegen_names, 4, UI_MENU_FRAMEGEN_DESC)) {
        if (cfg_int("TOTK_FRAMEGEN") >= 2 && !cfg_from_env("TOTK_FSR3_FG")) cfg_set("TOTK_FSR3_FG", "0");
        opt_save_soon();
    }
    static const char *const fsr3_framegen_values[] = {"0", "1"};
    const char *fsr3_framegen_names[] = {menu_text(UI_MENU_OFF), menu_text(UI_MENU_FSR3_FRAMEGEN_2X)};
    if (opt_choice_list("TOTK_FSR3_FG", UI_MENU_FSR3_FRAMEGEN, fsr3_framegen_values, fsr3_framegen_names, 2,
                        UI_MENU_FSR3_FRAMEGEN_DESC)) {
        if (cfg_bool("TOTK_FSR3_FG") && cfg_int("TOTK_FRAMEGEN") >= 2 && !cfg_from_env("TOTK_FRAMEGEN"))
            cfg_set("TOTK_FRAMEGEN", "0");
        opt_save_soon();
    }

    opt_group(UI_MENU_GROUP_DETAIL);
    static const UiTextId levels[] = {UI_MENU_OFF, UI_MENU_QUALITY_LOW, UI_MENU_QUALITY_MEDIUM, UI_MENU_QUALITY_HIGH};
    opt_choice("TOTK_AO", UI_MENU_AO, levels, 4, UI_MENU_AO_DESC);
    opt_choice("TOTK_INDIRECT_LIGHT", UI_MENU_INDIRECT_LIGHT, levels, 4, UI_MENU_INDIRECT_LIGHT_DESC);
    static const char *const shadow_values[] = {"0", "2048", "3072", "4096", "off"};
    const char *shadow_names[] = {menu_text(UI_MENU_SHADOW_ORIGINAL), menu_text(UI_MENU_SHADOW_2X),
                                  menu_text(UI_MENU_SHADOW_3X), menu_text(UI_MENU_SHADOW_4X),
                                  menu_text(UI_MENU_OFF)};
    opt_choice_list("TOTK_SHADOW_RES", UI_MENU_SHADOW_RES, shadow_values, shadow_names, 5, UI_MENU_SHADOW_RES_DESC);
    // Violet has no resolution or field-of-view patch sets. LOD bias stays hidden because it makes trees flicker.
    {
        static const char *const vals[] = {"0", "2", "4", "8", "16"};
        const char *names[] = {menu_text(UI_MENU_OFF), "2x", "4x", "8x", "16x"};
        opt_choice_list("TOTK_ANISO", UI_MENU_ANISO, vals, names, 5, UI_MENU_ANISO_DESC);
    }
    rows_color();
    opt_end();
}

// Distance & Detail presets: Original Game, Recommended, Ultra. The row shows Custom when the settings match none.
static const MenuPresetSetting kDistancePresetSettings[] = {
    {"TOTK_TERRAIN_DETAIL", {"1", "2", "3"}},
    {"TOTK_CLOD_DETAIL", {"1", "1.5", "3"}},
    {"TOTK_TREE_DETAIL", {"1", "3", "3"}},
    {"TOTK_ITEM_VIEW", {"1", "2", "3"}},
    {"TOTK_TREE_VIEW", {"1", "1", "3"}},
    {"TOTK_CLIFF_DETAIL", {"1", "2", "3"}},
    {"TOTK_OBJECT_DETAIL", {"1", "2", "3"}},
    {"TOTK_FIELD_PROMOTION", {"0", "1", "2"}},
    {"TOTK_PEOPLE_SHOWN", {"12", "12", "48"}},
    {"TOTK_PEOPLE_DETAIL", {"1", "1", "10"}},
    {"TOTK_PEOPLE_VIEW", {"48", "48", "100"}},
    {"TOTK_POPULATION", {"switch", "switch", "extreme"}},
    {"TOTK_POKEMON_DETAIL", {"1", "1", "8"}},
    {"TOTK_POKEMON_VIEW", {"auto", "auto", "150"}},
};
enum { DISTANCE_KEYS = sizeof kDistancePresetSettings / sizeof *kDistancePresetSettings, DISTANCE_CUSTOM = 3 };

// The preset the settings match; a setting the environment fixes does not count.
static int distance_preset(void) {
    for (int p = 0; p < DISTANCE_CUSTOM; p++) {
        bool same = true;
        for (const MenuPresetSetting &s : kDistancePresetSettings)
            same &= cfg_from_env(s.key) || !strcmp(cfg_value(s.key), s.values[p]);
        if (same) return p;
    }
    return DISTANCE_CUSTOM;
}

static void row_distance_preset(void) {
    static char custom[DISTANCE_KEYS][16];   // the player's own values, kept while they try the presets
    static bool have_custom;
    int cur = distance_preset();
    if (cur == DISTANCE_CUSTOM) {
        for (int i = 0; i < DISTANCE_KEYS; i++)
            snprintf(custom[i], sizeof custom[i], "%s", cfg_value(kDistancePresetSettings[i].key));
        have_custom = true;
    }
    const char *names[] = {menu_text(UI_MENU_DIST_ORIGINAL), menu_text(UI_MENU_DIST_RECOMMENDED),
                           menu_text(UI_MENU_DIST_ULTRA), menu_text(UI_MENU_COLOR_CUSTOM)};
    int next = opt_pick("##distance_preset", UI_MENU_DIST_PRESET, names, have_custom ? 4 : 3, cur, UI_MENU_DIST_PRESET_DESC);
    if (next == cur) return;
    bool changed = false;
    for (int i = 0; i < DISTANCE_KEYS; i++)
        changed |= preset_set_value(kDistancePresetSettings[i].key,
                                    next == DISTANCE_CUSTOM ? custom[i] : kDistancePresetSettings[i].values[next]);
    if (changed) opt_save_soon();
}

// Keep the value between the arrows and put the original-game tag on the default line.
static const char *distance_note(const char *key) {
    const char *value = cfg_value(key);
    for (const MenuPresetSetting &setting : kDistancePresetSettings) {
        if (strcmp(key, setting.key)) continue;
        bool original = !strcmp(value, setting.values[0]);
        if (!strcmp(key, "TOTK_POKEMON_VIEW")) {
            const char *population = cfg_value("TOTK_POPULATION");
            original = !strcmp(value, "40") ||
                       (original && (!strcmp(population, "switch") || !strcmp(population, "0")));
        }
        if (!original) return nullptr;
        return menu_text(!strcmp(value, cfg_meta(key)->def) ? UI_MENU_DIST_ORIGINAL_DEFAULT : UI_MENU_DIST_ORIGINAL);
    }
    return nullptr;
}

static void tab_distance(float scale) {
    opt_begin("##distance", scale);
    row_distance_preset();

    opt_group(UI_MENU_GROUP_WORLD);
    static const char *const scale_values[] = {"1", "1.5", "2", "2.5", "3"};
    const char *scale_names[] = {"1x", "1.5x", "2x", "2.5x", "3x"};
    opt_choice_list("TOTK_TERRAIN_DETAIL", UI_MENU_TERRAIN_DETAIL, scale_values, scale_names, 5,
                    UI_MENU_TERRAIN_DETAIL_DESC, -1, distance_note("TOTK_TERRAIN_DETAIL"));
    opt_choice_list("TOTK_CLIFF_DETAIL", UI_MENU_CLIFF_DETAIL, scale_values, scale_names, 5,
                    UI_MENU_CLIFF_DETAIL_DESC, -1, distance_note("TOTK_CLIFF_DETAIL"));
    opt_choice_list("TOTK_OBJECT_DETAIL", UI_MENU_OBJECT_DETAIL, scale_values, scale_names, 5,
                    UI_MENU_OBJECT_DETAIL_DESC, -1, distance_note("TOTK_OBJECT_DETAIL"));
    static const UiTextId object_view[] = {UI_MENU_OFF, UI_MENU_OBJECT_VIEW_LARGER, UI_MENU_OBJECT_VIEW_FAR};
    opt_choice("TOTK_FIELD_PROMOTION", UI_MENU_OBJECT_VIEW, object_view, 3, UI_MENU_OBJECT_VIEW_DESC,
               distance_note("TOTK_FIELD_PROMOTION"));

    opt_choice_list("TOTK_TREE_DETAIL", UI_MENU_TREE_DETAIL, scale_values, scale_names, 5,
                    UI_MENU_TREE_DETAIL_DESC, -1, distance_note("TOTK_TREE_DETAIL"));
    opt_choice_list("TOTK_TREE_VIEW", UI_MENU_TREE_VIEW, scale_values, scale_names, 5,
                    UI_MENU_TREE_VIEW_DESC, -1, distance_note("TOTK_TREE_VIEW"));
    opt_choice_list("TOTK_ITEM_VIEW", UI_MENU_ITEM_VIEW, scale_values, scale_names, 5,
                    UI_MENU_ITEM_VIEW_DESC, -1, distance_note("TOTK_ITEM_VIEW"));
    opt_group(UI_MENU_GROUP_CLOD);
    static const char *const clod_values[] = {"1", "1.25", "1.5", "2", "3"};
    const char *clod_names[] = {"1x", "1.25x", "1.5x", "2x", "3x"};
    opt_choice_list("TOTK_CLOD_DETAIL", UI_MENU_CLOD_DETAIL, clod_values, clod_names, 5,
                    UI_MENU_CLOD_DETAIL_DESC, -1, distance_note("TOTK_CLOD_DETAIL"));

    opt_group(UI_MENU_GROUP_PEOPLE);
    static const char *const shown_values[] = {"12", "24", "36", "48"};
    const char *shown_names[] = {"12", "24", "36", "48"};
    opt_choice_list("TOTK_PEOPLE_SHOWN", UI_MENU_PEOPLE_SHOWN, shown_values, shown_names, 4,
                    UI_MENU_PEOPLE_SHOWN_DESC, -1, distance_note("TOTK_PEOPLE_SHOWN"));
    static const char *const people_detail_values[] = {"1", "2", "4", "6", "8", "10"};
    const char *people_detail_names[] = {"8 m", "16 m", "32 m", "48 m", "64 m", "80 m"};
    opt_choice_list("TOTK_PEOPLE_DETAIL", UI_MENU_PEOPLE_DETAIL, people_detail_values, people_detail_names, 6,
                    UI_MENU_PEOPLE_DETAIL_DESC, -1, distance_note("TOTK_PEOPLE_DETAIL"));
    static const char *const people_view_values[] = {"48", "70", "100"};
    const char *people_view_names[] = {"48 m", "70 m", "100 m"};
    opt_choice_list("TOTK_PEOPLE_VIEW", UI_MENU_PEOPLE_VIEW, people_view_values, people_view_names, 3,
                    UI_MENU_PEOPLE_VIEW_DESC, -1, distance_note("TOTK_PEOPLE_VIEW"));

    opt_group(UI_MENU_GROUP_POKEMON);
    static const UiTextId population[] = {UI_MENU_POP_ZERO, UI_MENU_POP_SWITCH, UI_MENU_POP_SWITCH2, UI_MENU_POP_ENHANCED,
                                          UI_MENU_POP_EXTREME};
    opt_choice("TOTK_POPULATION", UI_MENU_POPULATION, population, 5, UI_MENU_POPULATION_DESC,
               distance_note("TOTK_POPULATION"));
    static const char *const pokemon_detail_values[] = {"1", "2", "4", "6", "8"};
    const char *pokemon_detail_names[] = {"10 m", "20 m", "40 m", "60 m", "80 m"};
    opt_choice_list("TOTK_POKEMON_DETAIL", UI_MENU_POKEMON_DETAIL, pokemon_detail_values, pokemon_detail_names, 5,
                    UI_MENU_POKEMON_DETAIL_DESC, -1, distance_note("TOTK_POKEMON_DETAIL"));
    static const char *const pokemon_view_values[] = {"auto", "40", "60", "100", "150"};
    const char *pokemon_view_names[] = {menu_text(UI_MENU_AUTO), "40 m", "60 m", "100 m", "150 m"};
    opt_choice_list("TOTK_POKEMON_VIEW", UI_MENU_POKEMON_VIEW, pokemon_view_values, pokemon_view_names, 5,
                    UI_MENU_POKEMON_VIEW_DESC, -1, distance_note("TOTK_POKEMON_VIEW"));
    opt_end();
}

static void tab_settings(float scale) {
    opt_begin("##settings", scale);
    opt_group(UI_MENU_GROUP_GAME);
    row_fps_limit();   // Violet keeps its speed at any rate through the patch set fps_dt (frame_dt.c)
    row_game_lang();
    static const UiTextId mode[] = {UI_MENU_MODE_DOCKED, UI_MENU_MODE_HANDHELD};
    opt_choice("TOTK_OPERATION_MODE", UI_MENU_OPERATION_MODE, mode, 2, UI_MENU_OPERATION_MODE_DESC);
    opt_toggle("TOTK_ASSUME_FOCUS", UI_MENU_ASSUME_FOCUS, UI_MENU_ASSUME_FOCUS_DESC);

    opt_group(UI_MENU_GROUP_POPULATION);
    opt_toggle("TOTK_NO_EXCLUSIVES", UI_MENU_NO_EXCLUSIVES, UI_MENU_NO_EXCLUSIVES_DESC);
    opt_toggle("TOTK_NO_TRADE_EVO", UI_MENU_NO_TRADE_EVO, UI_MENU_NO_TRADE_EVO_DESC);

    opt_group(UI_MENU_GROUP_PERFORMANCE);
    opt_toggle("TOTK_ACQUIRE_AHEAD", UI_MENU_ACQUIRE_AHEAD, UI_MENU_ACQUIRE_AHEAD_DESC);
    opt_toggle("TOTK_CORE_LAZY", UI_MENU_CORE_LAZY, UI_MENU_CORE_LAZY_DESC);
    opt_toggle("TOTK_SUBMIT_DEFER", UI_MENU_SUBMIT_DEFER, UI_MENU_SUBMIT_DEFER_DESC);
    opt_slider("TOTK_RUN_AHEAD", UI_MENU_RUN_AHEAD, 0, 3, UI_MENU_RUN_AHEAD_DESC, 1, "%.0f");
    static const char *const hot_values[] = {"300", "0"};
    const char *hot_names[] = {menu_text(UI_MENU_HOT_MEMORY_COOL), menu_text(UI_MENU_HOT_MEMORY_KEEP)};
    opt_choice_list("TOTK_HOT_COOL", UI_MENU_HOT_MEMORY, hot_values, hot_names, 2, UI_MENU_HOT_MEMORY_DESC);
    static const UiTextId perf[] = {UI_MENU_PERF_OFF, UI_MENU_PERF_FPS, UI_MENU_PERF_FULL};
    opt_choice("TOTK_PERF_OVERLAY", UI_MENU_PERF_OVERLAY, perf, 3, UI_MENU_PERF_OVERLAY_DESC);

    opt_group(UI_MENU_GROUP_PERFORMANCE_PRESETS);
    if (opt_button("##preset_balanced", UI_MENU_PRESET_BALANCED, UI_MENU_PRESET_BALANCED_DESC))
        apply_performance_preset(0);
    if (opt_button("##preset_performance", UI_MENU_PRESET_PERFORMANCE, UI_MENU_PRESET_PERFORMANCE_DESC))
        apply_performance_preset(1);
    if (opt_button("##preset_quality", UI_MENU_PRESET_QUALITY, UI_MENU_PRESET_QUALITY_DESC))
        apply_performance_preset(2);
    opt_text(UI_MENU_PRESET_NOTE);

    opt_group(UI_MENU_GROUP_AUDIO);
    opt_slider("TOTK_VOLUME", UI_MENU_VOLUME, 0, 100, UI_MENU_VOLUME_DESC, 5, "%.0f %%");
    opt_group(UI_MENU_GROUP_MENU);
    static const UiTextId langs[] = {UI_MENU_MENU_LANG_AUTO, UI_MENU_LANGNAME_EN, UI_MENU_LANGNAME_RU,
                                     UI_MENU_LANGNAME_DE};
    opt_choice("TOTK_MENU_LANG", UI_MENU_MENU_LANG, langs, 4, UI_MENU_MENU_LANG_DESC);
    opt_end();
}

// The note under the layout. Xbox prompts (the Nintendo layout with the A/B and X/Y prompts swapped, romfs.c
// overlay_init) change the buttons at once but the prompts only at the next start: "files missing" without
// romfs-patches-xbox, "prompts change after restart" while the prompts in use differ from the choice. Automatic with a
// gamepad connected: "in use: Xbox". NULL otherwise.
static const char *pad_layout_note(void) {
    bool want = !strcasecmp(cfg_value("TOTK_PAD_LAYOUT"), "xbox_prompts");
    if (want && !romfs_xbox_prompts_ready()) return menu_text(UI_MENU_PAD_LAYOUT_PROMPTS_MISSING);
    if (want != (romfs_xbox_prompts_active() != 0)) return menu_text(UI_MENU_PAD_LAYOUT_PROMPTS_RESTART);
    int got = input_pad_layout();
    if (got < 0 || strcmp(cfg_value("TOTK_PAD_LAYOUT"), "auto")) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PAD_LAYOUT_IN_USE),
             menu_text(got == PAD_LAYOUT_XBOX ? UI_MENU_PAD_LAYOUT_XBOX : UI_MENU_PAD_LAYOUT_NINTENDO));
    return note;
}

static void tab_controls(float scale) {
    opt_begin("##controls", scale);
    static const UiTextId layout[] = {UI_MENU_PAD_LAYOUT_AUTO, UI_MENU_PAD_LAYOUT_NINTENDO, UI_MENU_PAD_LAYOUT_XBOX,
                                      UI_MENU_PAD_LAYOUT_XBOX_PROMPTS};
    opt_choice("TOTK_PAD_LAYOUT", UI_MENU_PAD_LAYOUT, layout, 4, UI_MENU_PAD_LAYOUT_DESC, pad_layout_note());
    static const UiTextId prompts[] = {UI_MENU_PAD_PROMPTS_NINTENDO, UI_MENU_PAD_PROMPTS_AUTO, UI_MENU_PAD_PROMPTS_XBOX};
    opt_choice("TOTK_PAD_PROMPTS", UI_MENU_PAD_PROMPTS, prompts, 3, UI_MENU_PAD_PROMPTS_DESC,
               data_patch_prompts_restart() ? menu_text(UI_MENU_PAD_LAYOUT_PROMPTS_RESTART) : nullptr);
    opt_toggle("TOTK_MOTION", UI_MENU_MOTION, UI_MENU_MOTION_DESC);
    opt_slider("TOTK_RUMBLE_STRENGTH", UI_MENU_RUMBLE_STRENGTH, 0, 300, UI_MENU_RUMBLE_STRENGTH_DESC, 10, "%.0f %%");
    opt_slider("TOTK_RUMBLE_CURVE", UI_MENU_RUMBLE_CURVE, 0.2f, 1.5f, UI_MENU_RUMBLE_CURVE_DESC, 0.05f, "%.2f");
    opt_toggle("TOTK_RUMBLE_TRIGGERS", UI_MENU_RUMBLE_TRIGGERS, UI_MENU_RUMBLE_TRIGGERS_DESC);
    opt_slider("TOTK_STICK_DEADZONE", UI_MENU_STICK_DEADZONE, 0, 50, UI_MENU_STICK_DEADZONE_DESC, 1, "%.0f %%");
    opt_slider("TOTK_MOUSE_SENS", UI_MENU_MOUSE_SENS, 0, 10, UI_MENU_MOUSE_SENS_DESC, 0.1f, "%.1f");
    binds_rows(scale);
    opt_end();
    binds_after_page();
}

// ---- Advanced: the testing and troubleshooting keys, the bug report helpers and the reset of every setting
static bool g_modal;   // the reset confirmation is open: B and Esc close it, not the menu; L / R stay on the page

// A thread count with no fixed default: Automatic (unset), then the common counts.
static void row_threads(const char *key, UiTextId label, UiTextId desc) {
    static const char *const vals[] = {"", "1", "2", "4", "6", "8", "12", "16", "24", "32", "48", "64"};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    names[0] = menu_text(UI_MENU_AUTO);
    for (int i = 1; i < N; i++) names[i] = vals[i];
    opt_choice_list(key, label, vals, names, N, desc);
}

// A free-text key shown as Off (unset) / On (value set): On writes on_value, any set value reads as On.
static void row_set_or_not(const char *key, UiTextId label, UiTextId desc, const char *on_value) {
    const char *vals[] = {"", on_value}, *names[] = {menu_text(UI_MENU_OFF), menu_text(UI_MENU_ON)};
    opt_choice_list(key, label, vals, names, 2, desc, *cfg_value(key) ? 1 : 0);
}

static bool validation_layer_present(void) {
    static int have = -1;
    if (have < 0) {
        uint32_t n = 0;
        vkEnumerateInstanceLayerProperties(&n, nullptr);
        VkLayerProperties *l = (VkLayerProperties *)calloc(n ? n : 1, sizeof *l);
        if (l && vkEnumerateInstanceLayerProperties(&n, l) >= 0)
            for (uint32_t i = 0; i < n && have <= 0; i++) have = !strcmp(l[i].layerName, "VK_LAYER_KHRONOS_validation");
        free(l);
        if (have < 0) have = 0;
    }
    return have != 0;
}

// Every setting the menu shows back to its default (the environment's keys stay), written to totk.ini.
static void reset_all(void) {
    const char *keys[128];
    int n = 0;
    for (const CfgMeta *m; n < 128 && (m = cfg_meta_at(n)); n++) keys[n] = m->key;
    if (n < 128) keys[n++] = "SVHOST_TEST";   // output-resolution selection enables this internal host path
    int done = cfg_reset(keys, n);
    opt_save_soon();
    rt_log("menu: reset %d settings to their defaults", done);
}

// A button's result shown in its value for a few seconds: 1 done (done_text), -1 failed.
struct ActionNote { uint64_t until; int result; };

static const char *action_value(const ActionNote &a, UiTextId done_text) {
    if (!a.result || plat_now_ns() > a.until) return "";
    return menu_text(a.result > 0 ? done_text : UI_MENU_ACTION_FAILED);
}

static void action_done(ActionNote &a, bool ok) { a = {plat_now_ns() + 3000000000ull, ok ? 1 : -1}; }

static void tab_advanced(float scale) {
    opt_begin("##advanced", scale);
    opt_text(UI_MENU_ADV_WARNING, true);

    opt_group(UI_MENU_GROUP_SCHED);
    static const UiTextId preempt[] = {UI_MENU_PREEMPT_OFF, UI_MENU_PREEMPT_ON, UI_MENU_PREEMPT_INHERIT};   // 0|1|2
    opt_choice("TOTK_ASYNC_PREEMPT", UI_MENU_ASYNC_PREEMPT, preempt, 3, UI_MENU_ASYNC_PREEMPT_DESC);
    opt_toggle("TOTK_REPLAY_ASYNC", UI_MENU_REPLAY_ASYNC, UI_MENU_REPLAY_ASYNC_DESC);
    opt_toggle("TOTK_TIMER_1MS", UI_MENU_TIMER_1MS, UI_MENU_TIMER_1MS_DESC);
    static const UiTextId prio[] = {UI_MENU_PRIO_ABOVE, UI_MENU_PRIO_NORMAL};   // above|normal
    opt_choice("TOTK_PROCESS_PRIORITY", UI_MENU_PROC_PRIO, prio, 2, UI_MENU_PROC_PRIO_DESC);
    static const char *const spin_vals[] = {"20", "0"};
    const char *spin_names[] = {menu_text(UI_MENU_ON), menu_text(UI_MENU_OFF)};
    opt_choice_list("TOTK_LOCK_SPIN_US", UI_MENU_LOCK_SPIN, spin_vals, spin_names, 2, UI_MENU_LOCK_SPIN_DESC);

    opt_group(UI_MENU_GROUP_SHADERS);
    static const UiTextId wait[] = {UI_MENU_PIPE_WAIT_DEFAULT, UI_MENU_PIPE_WAIT_DRAW};
    opt_choice("TOTK_PIPE_WAIT", UI_MENU_PIPE_WAIT, wait, 2, UI_MENU_PIPE_WAIT_DESC);
    static const UiTextId skip[] = {UI_MENU_PIPE_SKIP_STRICT, UI_MENU_PIPE_SKIP_ANY, UI_MENU_PIPE_SKIP_FULLSCREEN};
    opt_choice("TOTK_PIPE_SKIP", UI_MENU_PIPE_SKIP, skip, 3, UI_MENU_PIPE_SKIP_DESC);
    opt_toggle("TOTK_LIB_PREBUILD", UI_MENU_LIB_PREBUILD, UI_MENU_LIB_PREBUILD_DESC);
    row_threads("TOTK_LIB_PREBUILD_THREADS", UI_MENU_LIB_PREBUILD_THREADS, UI_MENU_LIB_PREBUILD_THREADS_DESC);
    opt_toggle("TOTK_PIPE_PREBUILD", UI_MENU_PIPE_PREBUILD, UI_MENU_PIPE_PREBUILD_DESC);
    row_threads("TOTK_PREWARM_XLATE", UI_MENU_PREWARM_XLATE, UI_MENU_PREWARM_XLATE_DESC);
    opt_toggle("TOTK_GPL", UI_MENU_GPL, UI_MENU_GPL_DESC);

    opt_group(UI_MENU_GROUP_TEXMEM);
    static const UiTextId astc[] = {UI_MENU_ASTC_AUTO, UI_MENU_ASTC_GPU, UI_MENU_ASTC_NATIVE, UI_MENU_ASTC_CPU};
    opt_choice("TOTK_ASTC", UI_MENU_ASTC, astc, 4, UI_MENU_ASTC_DESC);
    static const UiTextId mem[] = {UI_MENU_MEMORY_AUTO, UI_MENU_MEMORY_IMPORT, UI_MENU_MEMORY_MIRROR,
                                   UI_MENU_MEMORY_VERIFY};
    opt_choice("TOTK_MEMORY", UI_MENU_MEMORY, mem, 4, UI_MENU_MEMORY_DESC);
    opt_toggle("TOTK_TEX_ALIAS", UI_MENU_TEX_ALIAS, UI_MENU_TEX_ALIAS_DESC);
    opt_slider("TOTK_TEX_VRAM_PRESSURE", UI_MENU_TEX_VRAM_PRESSURE, 0, 100, UI_MENU_TEX_VRAM_PRESSURE_DESC, 1, "%.0f%%");
    opt_toggle("TOTK_ASTC_BC", UI_MENU_ASTC_BC, UI_MENU_ASTC_BC_DESC);

    opt_group(UI_MENU_GROUP_FIXES);
    opt_toggle("TOTK_LOD_GUARD", UI_MENU_LOD_GUARD, UI_MENU_LOD_GUARD_DESC);
    opt_toggle("TOTK_FIX_C0", UI_MENU_FIX_C0, UI_MENU_FIX_C0_DESC);
    opt_toggle("TOTK_FIX_ZERO", UI_MENU_FIX_ZERO, UI_MENU_FIX_ZERO_DESC);
    opt_toggle("TOTK_BIND_SKIP", UI_MENU_BIND_SKIP, UI_MENU_BIND_SKIP_DESC);
    opt_toggle("TOTK_SHADER_MEMO", UI_MENU_SHADER_MEMO, UI_MENU_SHADER_MEMO_DESC);
    opt_toggle("TOTK_PIPE_MEMO", UI_MENU_PIPE_MEMO, UI_MENU_PIPE_MEMO_DESC);
    opt_toggle("TOTK_TEX_MEMO", UI_MENU_TEX_MEMO, UI_MENU_TEX_MEMO_DESC);
    opt_toggle("TOTK_DESC_TEMPLATE", UI_MENU_DESC_TEMPLATE, UI_MENU_DESC_TEMPLATE_DESC);
    opt_toggle("TOTK_PUSH_SKIP", UI_MENU_PUSH_SKIP, UI_MENU_PUSH_SKIP_DESC);
    opt_slider("TOTK_SPLIT_DRAWS", UI_MENU_SPLIT_DRAWS, 0, 1000, UI_MENU_SPLIT_DRAWS_DESC, 8, "%.0f");

    opt_group(UI_MENU_GROUP_VULKAN);
    opt_toggle("TOTK_DYN_DELTA", UI_MENU_DYN_DELTA, UI_MENU_DYN_DELTA_DESC);
    if (!validation_layer_present() && !cfg_bool("TOTK_VK_VALIDATION")) opt_disable_next(UI_MENU_VK_VALIDATION_MISSING);
    opt_toggle("TOTK_VK_VALIDATION", UI_MENU_VK_VALIDATION, UI_MENU_VK_VALIDATION_DESC);
    static const UiTextId dyn[] = {UI_MENU_AUTO, UI_MENU_OFF, UI_MENU_ON};   // unset, 0, 1
    opt_choice("TOTK_VK_DYN_VERTEX", UI_MENU_VK_DYN_VERTEX, dyn, 3, UI_MENU_VK_DYN_VERTEX_DESC);
    opt_choice("TOTK_VK_DYN_A2C", UI_MENU_VK_DYN_A2C, dyn, 3, UI_MENU_VK_DYN_A2C_DESC);
    opt_toggle("TOTK_VK_STATIC_COLOR", UI_MENU_VK_STATIC_COLOR, UI_MENU_VK_STATIC_COLOR_DESC);
    opt_toggle("TOTK_VK_SUBGROUP_PIN", UI_MENU_VK_SUBGROUP_PIN, UI_MENU_VK_SUBGROUP_PIN_DESC);

    bool ask = opt_button("##reset", UI_MENU_RESET, UI_MENU_RESET_DESC);
    opt_end();
    if (ask) ImGui::OpenPopup("##reset_confirm");   // at the level BeginPopupModal looks it up

    // the confirmation, over the menu; Cancel has the cursor first
    g_modal = false;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##reset_confirm", nullptr,
                               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) {
        g_modal = true;
        ImGui::TextUnformatted(menu_text(UI_MENU_RESET_CONFIRM));
        ImGui::Spacing();
        const char *yes = menu_text(UI_MENU_RESET_YES), *no = menu_text(UI_MENU_RESET_NO);
        const ImGuiStyle &st = ImGui::GetStyle();
        float bw = fmaxf(ImGui::CalcTextSize(yes).x, ImGui::CalcTextSize(no).x) + st.FramePadding.x * 4;
        bool close = false;
        if (ImGui::Button(no, ImVec2(bw, 0))) close = true;
        if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button(yes, ImVec2(bw, 0))) {
            reset_all();
            close = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
            close = true;
        if (close) {
            ImGui::CloseCurrentPopup();
            opt_focus_key("##reset");   // back on the row it came from
        }
        ImGui::EndPopup();
    }
}

static void tab_developer(float scale) {
    static ActionNote copy_note;
    opt_begin("##developer", scale);
    opt_text(UI_MENU_ADV_WARNING, true);
    opt_group(UI_MENU_GROUP_DIAG);
    opt_toggle("TOTK_LOGGING", UI_MENU_LOGGING, UI_MENU_LOGGING_DESC);
    row_set_or_not("TOTK_TRACE", UI_MENU_TRACE, UI_MENU_TRACE_DESC, "perf");
    opt_toggle("TOTK_FLIGHT", UI_MENU_FLIGHT, UI_MENU_FLIGHT_DESC);
    opt_slider("TOTK_FLIGHT_SPIKE_MS", UI_MENU_FLIGHT_SPIKE_MS, 20, 1000, UI_MENU_FLIGHT_SPIKE_MS_DESC, 10, "%.0f");
    static char rec_path[600];   // the recording goes beside the log
    if (!rec_path[0]) {
        char dir[512];
        snprintf(rec_path, sizeof rec_path, "%s/input-record.txt", sysinfo_log_folder(dir, sizeof dir) ? dir : ".");
    }
    row_set_or_not("TOTK_INPUT_RECORD", UI_MENU_INPUT_RECORD, UI_MENU_INPUT_RECORD_DESC, rec_path);
    if (opt_button("##copy_info", UI_MENU_COPY_INFO, UI_MENU_COPY_INFO_DESC,
                   action_value(copy_note, UI_MENU_COPY_INFO_DONE))) {
        static char text[16384];
        action_done(copy_note, sysinfo_text(text, sizeof text) > 0 && plat_clipboard_set(text));
    }
    opt_end();
}

static void tab_logs(float scale) {
    static ActionNote log_note;
    opt_begin("##logs", scale);
    opt_group(UI_MENU_GROUP_LOGS);
    opt_text(UI_MENU_LOGS_HELP);
    char dir[512];
    if (sysinfo_log_folder(dir, sizeof dir)) {
        opt_text(UI_MENU_LOG_PATH);
        ImGui::TextWrapped("%s", dir);
    } else {
        opt_text(UI_MENU_LOG_PATH_UNAVAILABLE, true);
    }
    if (opt_button("##open_log_folder", UI_MENU_OPEN_LOG, UI_MENU_OPEN_LOG_DESC,
                   action_value(log_note, UI_MENU_OPEN_LOG_DONE))) {
        char path[512];
        action_done(log_note, sysinfo_log_folder(path, sizeof path) && plat_open_folder(path));
    }
    opt_end();
}

static const UiTextId kTabNames[TAB_COUNT] = {UI_MENU_TAB_SCREEN, UI_MENU_TAB_DISTANCE, UI_MENU_TAB_GAME, UI_MENU_TAB_CONTROLS,
                                              UI_MENU_TAB_ADVANCED, UI_MENU_TAB_DEVELOPER, UI_MENU_TAB_LOGS, UI_SAVES_OPEN};
static int g_tab;               // the tab shown
static int g_tab_request = -1;  // select this tab at the next layout; -1 none
static std::atomic<int> g_tab_wanted{-1};   // menu_open_controls, from another thread
static std::atomic<int> g_saves_view;   // the Saves page (TOTK_SAVE_SLOTS=1) takes the menu's place
extern "C" void menu_open_controls(void) {
    if (g_failed_flag()) return;
    g_saves_view.store(0);
    g_tab_wanted.store(TAB_CONTROLS);
    set_open(1);
}
extern "C" void menu_open_saves(void) {
    if (g_failed_flag() || !fs_slots_enabled()) return;
    if (g_locked.load()) g_saves_view.store(1);
    else g_tab_wanted.store(TAB_SAVES);
    set_open(1);
}
static int g_focus_page = -1;   // this tab's first row takes the cursor once it is shown; -1 none

// ---- the Controls-only compatibility page. It covers the screen in the look of the game's own option pages: a purple
// bar with the title on top and one with the way back below, the rows on dark blue. TOTK_MENU_LOCK=1 selects this page.
static void layout_controls(uint32_t w, uint32_t h, float scale) {
    const float bar = floorf(84 * scale), foot = floorf(72 * scale), fw = (float)w, fh = (float)h;
    const ImU32 purple = menu_edition() == MENU_EDITION_SCARLET ? IM_COL32(255, 128, 111, 255)
                       : menu_edition() == MENU_EDITION_VIOLET ? IM_COL32(180, 154, 255, 255)
                       : IM_COL32(122, 40, 176, 255);
    const ImU32 yellow = menu_edition() == MENU_EDITION_SCARLET ? IM_COL32(244, 166, 133, 255)
                       : menu_edition() == MENU_EDITION_VIOLET ? IM_COL32(211, 196, 255, 255)
                       : IM_COL32(238, 194, 10, 255);
    const ImU32 white = IM_COL32(255, 255, 255, 255);
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(fw, fh), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(64 * scale, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.13f, 0.045f, 0.06f, 1)
                        : ImVec4(0.11f, 0.11f, 0.26f, 1));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.23f, 0.09f, 0.11f, 1)
                        : ImVec4(0.16f, 0.16f, 0.34f, 1));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, ImVec4(1, 1, 1, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, ImVec4(1, 1, 1, 0.9f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, menu_accent());
    ImGui::PushStyleColor(ImGuiCol_NavCursor, menu_accent());
    ImGui::PushStyleColor(ImGuiCol_Button, menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.48f, 0.16f, 0.20f, 1)
                        : ImVec4(0.48f, 0.16f, 0.69f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, menu_accent_hover());
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, menu_accent());
    ImGui::Begin("##controls_page", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                                 ImGuiWindowFlags_NoSavedSettings);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *font = ImGui::GetFont();
    float fs = ImGui::GetFontSize();
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(fw, bar), purple);
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(fw, 4 * scale), yellow);
    dl->AddRectFilled(ImVec2(0, fh - foot), ImVec2(fw, fh), purple);
    dl->AddRectFilled(ImVec2(0, fh - 4 * scale), ImVec2(fw, fh), yellow);
    dl->AddText(font, fs * 1.6f, ImVec2(64 * scale, (bar - fs * 1.6f) * 0.5f + 2 * scale), white,
                menu_text(UI_MENU_TAB_CONTROLS));
    ImGui::SetCursorPosY(bar + 24 * scale);
    if (g_tab_wanted.exchange(-1) >= 0) opt_focus_first();
    g_tab = TAB_CONTROLS;
    g_modal = false;
    opt_game_look(true);
    opt_reserve_bottom(foot + 24 * scale);
    tab_controls(scale);
    opt_game_look(false);
    {
        char hint[192];
        if (fs_slots_enabled())
            snprintf(hint, sizeof hint, "%s  |  L / R  %s", menu_text(UI_MENU_CONTROLS_ONLY),
                     menu_text(UI_SAVES_OPEN));
        else
            snprintf(hint, sizeof hint, "%s", menu_text(UI_MENU_CONTROLS_ONLY));
        dl->AddText(ImVec2(fw - 64 * scale - ImGui::CalcTextSize(hint).x, (bar - fs) * 0.5f), white, hint);
    }
    if (fs_slots_enabled()) {   // L / R opens the Saves page from Controls-only mode
        if (!binds_modal() && !g_modal &&
            (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) ||
             ImGui::IsKeyPressed(ImGuiKey_Q, false) || ImGui::IsKeyPressed(ImGuiKey_E, false)))
            g_saves_view.store(1);
    }

    // the way back, right in the lower bar: the button's sign and the word, both click
    if (!cfg_last_save_ok())   // stays until a save succeeds; the settings hold for the session
        dl->AddText(ImVec2(64 * scale, fh - foot + (foot - fs) * 0.5f), IM_COL32(255, 200, 170, 255), menu_text(UI_MENU_SAVE_FAILED));
    const char *back = menu_text(UI_MENU_CONTINUE);
    float tw = ImGui::CalcTextSize(back).x, rad = fs * 0.62f, cy = fh - foot * 0.5f, x = fw - 64 * scale - tw;
    float cx = x - rad - fs * 0.45f;
    dl->AddCircleFilled(ImVec2(cx, cy), rad, white);
    // centred on the letter's own outline: the line height of the font has room above it
    const ImFontGlyph *b = font->FindGlyph('B');
    float k = fs / font->FontSize, text_y = cy - (b->Y0 + b->Y1) * 0.5f * k;
    dl->AddText(ImVec2(cx - (b->X0 + b->X1) * 0.5f * k, text_y), IM_COL32(122, 40, 176, 255), "B");
    dl->AddText(ImVec2(x, text_y), white, back);
    ImGui::SetCursorScreenPos(ImVec2(cx - rad, fh - foot));
    if (ImGui::InvisibleButton("##back", ImVec2(fw - 64 * scale - (cx - rad), foot))) set_open(0);

    // "Quit game" on the left of the lower bar (issue #25: the window's X was the only way out in fullscreen), the Y
    // button's sign and the word, both click; it asks first, as progress since the last save is lost
    const char *quit = menu_text(UI_MENU_QUIT);
    float qx = 64 * scale + rad * 2 + fs * 0.45f, qcx = 64 * scale + rad;
    if (cfg_last_save_ok()) {   // the save warning takes the left side while it shows
        dl->AddCircleFilled(ImVec2(qcx, cy), rad, white);
        const ImFontGlyph *yg = font->FindGlyph('Y');
        dl->AddText(ImVec2(qcx - (yg->X0 + yg->X1) * 0.5f * k, text_y), IM_COL32(122, 40, 176, 255), "Y");
        dl->AddText(ImVec2(qx, text_y), white, quit);
        ImGui::SetCursorScreenPos(ImVec2(64 * scale, fh - foot));
        if (ImGui::InvisibleButton("##quit", ImVec2(qx + ImGui::CalcTextSize(quit).x - 64 * scale, foot)) ||
            (!binds_modal() && !g_modal && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false)))
            ImGui::OpenPopup("##quit_confirm");
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##quit_confirm", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) {
        g_modal = true;
        ImGui::TextUnformatted(menu_text(UI_MENU_QUIT_CONFIRM));
        ImGui::Spacing();
        const char *no = menu_text(UI_MENU_RESET_NO);
        const ImGuiStyle &st = ImGui::GetStyle();
        float bw = fmaxf(ImGui::CalcTextSize(quit).x, ImGui::CalcTextSize(no).x) + st.FramePadding.x * 4;
        bool close = false;
        if (ImGui::Button(no, ImVec2(bw, 0))) close = true;   // Cancel has the cursor first
        if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button(quit, ImVec2(bw, 0))) gfx_window_request_close();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) close = true;
        if (close) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    } else if (!binds_modal() && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
        set_open(0);
    }
    ImGui::End();
    ImGui::PopStyleColor(10);
    ImGui::PopStyleVar(2);
}

// ---- the Saves page (TOTK_SAVE_SLOTS=1, fs_host.c "save slots"): the eight slots in the look of the Controls page.
// A row opens its actions: load it or start a new game there (both restart the game), copy the last save there, name
// it. L / R go back to the Controls page, B closes the menu ("Continue" with the slot in use).
enum { SA_NONE, SA_LOAD, SA_NEW, SA_COPY, SA_DELETE, SA_RESTORE };
static int g_slot_sel = -1;    // the slot whose actions are open
static int g_slot_ask;         // SA_*: the action waiting for its confirmation
static char g_slot_msg[160];   // the last copy's result, under the list
static char g_slot_edit[FS_SLOT_NAME];

static void slot_label(int n, const FsSlotInfo *s, char *out, size_t cap) {
    char base[64];
    snprintf(base, sizeof base, menu_text(UI_SAVES_SLOT), n);
    if (s->name[0]) snprintf(out, cap, "%s - %s", base, s->name);
    else snprintf(out, cap, "%s", base);
}

static void slot_detail(const FsSlotInfo *s, char *out, size_t cap) {
    *out = 0;
    if (!s->used) {
        snprintf(out, cap, "%s", menu_text(s->restorable ? UI_SAVES_AVAILABLE : UI_SAVES_EMPTY));
        if (s->active) snprintf(out + strlen(out), cap - strlen(out), ",  %s", menu_text(UI_SAVES_CURRENT));
        return;
    }
    char when[64] = "";
    if (s->saved > 1) {
        time_t t = (time_t)s->saved;
        struct tm tm;
#ifdef _WIN32
        if (localtime_s(&tm, &t) == 0) strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm);
#else
        if (localtime_r(&t, &tm)) strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm);
#endif
    }
    if (*when) snprintf(out, cap, menu_text(UI_SAVES_SAVED), when);
    if (s->active) {
        size_t n = strlen(out);
        snprintf(out + n, cap - n, "%s%s", n ? ",  " : "", menu_text(UI_SAVES_CURRENT));
    }
}

static void save_rows(float scale, bool standalone);
static void layout_saves(uint32_t w, uint32_t h, float scale) {
    const float bar = floorf(84 * scale), foot = floorf(72 * scale), fw = (float)w, fh = (float)h;
    const ImU32 purple = menu_edition() == MENU_EDITION_SCARLET ? IM_COL32(255, 128, 111, 255)
                       : menu_edition() == MENU_EDITION_VIOLET ? IM_COL32(180, 154, 255, 255)
                       : IM_COL32(122, 40, 176, 255);
    const ImU32 yellow = menu_edition() == MENU_EDITION_SCARLET ? IM_COL32(244, 166, 133, 255)
                       : menu_edition() == MENU_EDITION_VIOLET ? IM_COL32(211, 196, 255, 255)
                       : IM_COL32(238, 194, 10, 255);
    const ImU32 white = IM_COL32(255, 255, 255, 255);
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(fw, fh), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(64 * scale, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.13f, 0.045f, 0.06f, 1)
                        : ImVec4(0.11f, 0.11f, 0.26f, 1));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.23f, 0.09f, 0.11f, 1)
                        : ImVec4(0.16f, 0.16f, 0.34f, 1));
    ImGui::PushStyleColor(ImGuiCol_NavCursor, menu_accent());
    ImGui::PushStyleColor(ImGuiCol_Button, menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.48f, 0.16f, 0.20f, 1)
                        : ImVec4(0.48f, 0.16f, 0.69f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, menu_accent_hover());
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, menu_accent());
    ImGui::PushStyleColor(ImGuiCol_Header, menu_edition() == MENU_EDITION_SCARLET ? ImVec4(0.28f, 0.10f, 0.13f, 1)
                        : ImVec4(0.18f, 0.18f, 0.40f, 1));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, menu_accent_hover());
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, menu_accent());
    ImGui::Begin("##saves_page", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                              ImGuiWindowFlags_NoSavedSettings);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *font = ImGui::GetFont();
    float fs = ImGui::GetFontSize();
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(fw, bar), purple);
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(fw, 4 * scale), yellow);
    dl->AddRectFilled(ImVec2(0, fh - foot), ImVec2(fw, fh), purple);
    dl->AddRectFilled(ImVec2(0, fh - 4 * scale), ImVec2(fw, fh), yellow);
    dl->AddText(font, fs * 1.6f, ImVec2(64 * scale, (bar - fs * 1.6f) * 0.5f + 2 * scale), white, menu_text(UI_SAVES_TITLE));
    {
        char hint[96];
        snprintf(hint, sizeof hint, "L / R  %s", menu_text(UI_SAVES_CONTROLS));
        dl->AddText(ImVec2(fw - 64 * scale - ImGui::CalcTextSize(hint).x, (bar - fs) * 0.5f), white, hint);
    }
    ImGui::SetCursorPosY(bar + 24 * scale);
    save_rows(scale, true);
    ImGui::End();
    ImGui::PopStyleColor(9);
    ImGui::PopStyleVar(2);
}

static void save_rows(float scale, bool standalone) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *font = ImGui::GetFont();
    float fs = ImGui::GetFontSize();
    const ImU32 white = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 yellow = ImGui::GetColorU32(menu_accent());
    ImGui::TextWrapped("%s", menu_text(UI_SAVES_HINT));
    ImGui::Spacing();

    static bool focus_row = true;
    if (ImGui::IsWindowAppearing()) focus_row = true;
    static FsSlotInfo slots[FS_SLOTS + 1];   // read again twice a second and after every action, not every frame
    static uint64_t slots_read_ns;
    static int slots_stamp = -1;
    int active = fs_slot_active();
    uint64_t now = plat_now_ns();
    int stamp = g_slot_ask * 100 + g_slot_sel + (int)strlen(g_slot_msg) * 1000;
    if (ImGui::IsWindowAppearing() || now - slots_read_ns > 500000000ull || stamp != slots_stamp) {
        for (int n = 1; n <= FS_SLOTS; n++) fs_slot_info(n, &slots[n]);
        slots_read_ns = now, slots_stamp = stamp;
    }
    float row_h = fs * (standalone ? 2.2f : 1.65f);
    for (int n = 1; n <= FS_SLOTS; n++) {
        char label[128], detail[128], id[16];
        slot_label(n, &slots[n], label, sizeof label);
        slot_detail(&slots[n], detail, sizeof detail);
        snprintf(id, sizeof id, "##slot%d", n);
        ImVec2 at = ImGui::GetCursorScreenPos();
        float avail = ImGui::GetContentRegionAvail().x;
        if (ImGui::Selectable(id, n == active, 0, ImVec2(0, row_h))) {
            g_slot_sel = n;
            *g_slot_msg = 0;
            g_slot_ask = SA_NONE;
            snprintf(g_slot_edit, sizeof g_slot_edit, "%s", slots[n].name);
            ImGui::OpenPopup("##slot_actions");
        }
        if (focus_row && n == active) {
            ImGui::SetItemDefaultFocus();
            ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
            ImGui::SetNavCursorVisible(true);
            focus_row = false;
        }
        float ty = at.y + (row_h - fs) * 0.5f;
        float right = at.x + avail - ImGui::CalcTextSize(detail).x - 16 * scale;
        dl->PushClipRect(at, ImVec2(right - 8 * scale, at.y + row_h), true);
        dl->AddText(ImVec2(at.x + 16 * scale, ty), slots[n].used ? white : IM_COL32(170, 170, 200, 255), label);
        dl->PopClipRect();
        dl->AddText(ImVec2(right, ty),
                    slots[n].active ? yellow : IM_COL32(200, 200, 225, 255), detail);
    }
    if (*g_slot_msg) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", g_slot_msg);
    }

    // a slot's actions, then the confirmation of the one chosen
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    bool modal = false;
    if (ImGui::BeginPopupModal("##slot_actions", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) {
        modal = true;
        int n = g_slot_sel >= 1 && g_slot_sel <= FS_SLOTS ? g_slot_sel : 1;
        const FsSlotInfo *s = &slots[n];
        char name[128];
        slot_label(n, s, name, sizeof name);
        const ImGuiStyle &st = ImGui::GetStyle();
        float bw = fs * 22;
        bool close = false;
        static int ask_seen = SA_NONE;   // the confirmation just replaced the actions: Cancel takes the cursor
        if (g_slot_ask == SA_NONE) {
            ask_seen = SA_NONE;
            ImGui::TextUnformatted(name);
            ImGui::Spacing();
            bool first = true;
            auto button = [&](const char *text) {
                bool hit = ImGui::Button(text, ImVec2(bw, 0));
                if (first && ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
                first = false;
                return hit;
            };
            if (s->active && button(menu_text(UI_MENU_CONTINUE))) { close = true; set_open(0); }
            if (s->used && !s->active && button(menu_text(UI_SAVES_LOAD))) g_slot_ask = SA_LOAD;
            if (!s->used && button(menu_text(UI_SAVES_NEW_GAME))) g_slot_ask = SA_NEW;
            if (s->restorable && button(menu_text(UI_SAVES_RESTORE))) g_slot_ask = SA_RESTORE;
            if (!s->active && slots[active].used && button(menu_text(UI_SAVES_COPY))) g_slot_ask = SA_COPY;
            ImGui::Spacing();
            ImGui::SetNextItemWidth(bw - ImGui::CalcTextSize(menu_text(UI_SAVES_RENAME)).x - st.ItemInnerSpacing.x);
            ImGui::InputText(menu_text(UI_SAVES_RENAME), g_slot_edit, sizeof g_slot_edit);
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                if (fs_slot_rename(n, g_slot_edit)) snprintf(g_slot_msg, sizeof g_slot_msg, "%s", menu_text(UI_SAVES_FAILED));
                slots_read_ns = 0;
            }
            ImGui::Spacing();
            if (s->used && button(menu_text(UI_SAVES_DELETE))) g_slot_ask = SA_DELETE;
            if (button(menu_text(UI_SAVES_CANCEL))) close = true;
        } else {
            char q[320];
            UiTextId ask = g_slot_ask == SA_LOAD ? UI_SAVES_LOAD_CONFIRM
                         : g_slot_ask == SA_DELETE ? UI_SAVES_DELETE_CONFIRM
                         : g_slot_ask == SA_RESTORE ? UI_SAVES_RESTORE_CONFIRM
                         : g_slot_ask == SA_NEW  ? UI_SAVES_NEW_CONFIRM
                         : s->used               ? UI_SAVES_COPY_OVER
                                                 : UI_SAVES_COPY_CONFIRM;
            snprintf(q, sizeof q, menu_text(ask), name);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + bw * 1.6f);
            ImGui::TextUnformatted(q);
            if (s->active && (g_slot_ask == SA_DELETE || g_slot_ask == SA_RESTORE))
                ImGui::TextUnformatted(menu_text(UI_SAVES_RESTART));
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            const char *no = menu_text(UI_MENU_RESET_NO);
            const char *yes = g_slot_ask == SA_LOAD ? menu_text(UI_SAVES_LOAD)
                            : g_slot_ask == SA_DELETE ? menu_text(UI_SAVES_DELETE)
                            : g_slot_ask == SA_RESTORE ? menu_text(UI_SAVES_RESTORE)
                            : g_slot_ask == SA_NEW  ? menu_text(UI_SAVES_NEW_GAME)
                                                    : menu_text(UI_SAVES_COPY);
            float cw = fmaxf(ImGui::CalcTextSize(yes).x, ImGui::CalcTextSize(no).x) + st.FramePadding.x * 4;
            if (ImGui::Button(no, ImVec2(cw, 0))) close = true;   // Cancel has the cursor first
            if (ask_seen != g_slot_ask) {
                ask_seen = g_slot_ask;
                ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
                ImGui::SetNavCursorVisible(true);
            }
            ImGui::SameLine();
            if (ImGui::Button(yes, ImVec2(cw, 0))) {
                slots_read_ns = 0;
                FsSlotInfo current;
                if (!fs_slot_info(n, &current) || current.used != s->used ||
                    (g_slot_ask == SA_NEW && current.used)) {
                    snprintf(g_slot_msg, sizeof g_slot_msg, "%s", menu_text(UI_SAVES_FAILED));
                } else if (g_slot_ask == SA_DELETE || g_slot_ask == SA_RESTORE) {
                    bool restore = g_slot_ask == SA_RESTORE;
                    if (fs_slot_archive(n, restore)) snprintf(g_slot_msg, sizeof g_slot_msg, "%s", menu_text(UI_SAVES_FAILED));
                    else if (s->active) gfx_window_request_close();
                    else snprintf(g_slot_msg, sizeof g_slot_msg, "%s", menu_text(restore ? UI_SAVES_RESTORED : UI_SAVES_DELETED));
                } else if (g_slot_ask == SA_COPY) {
                    if (fs_slot_copy(n) == 0) snprintf(g_slot_msg, sizeof g_slot_msg, menu_text(UI_SAVES_COPIED), name);
                    else snprintf(g_slot_msg, sizeof g_slot_msg, "%s", menu_text(UI_SAVES_COPY_FAILED));
                } else if (fs_slot_switch(n) == 0) {
                    gfx_window_request_close();
                }
                close = true;
            }
        }
        if (!ImGui::IsAnyItemActive() &&
            (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))
            close = true;
        if (close) {
            g_slot_ask = SA_NONE;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (!standalone) {
        g_modal = modal;
        return;
    }
    float fw = ImGui::GetWindowWidth(), fh = ImGui::GetWindowHeight(), foot = floorf(72 * scale);
    const ImU32 purple = ImGui::GetColorU32(ImGuiCol_WindowBg);
    // the lower bar: "Continue: Save n" (B) on the right
    char cont[160], cur[128];
    slot_label(active, &slots[active], cur, sizeof cur);
    snprintf(cont, sizeof cont, menu_text(UI_SAVES_CONTINUE), cur);
    float tw = ImGui::CalcTextSize(cont).x, rad = fs * 0.62f, cy = fh - foot * 0.5f, x = fw - 64 * scale - tw;
    float cx = x - rad - fs * 0.45f;
    dl->AddCircleFilled(ImVec2(cx, cy), rad, white);
    const ImFontGlyph *b = font->FindGlyph('B');
    float k = fs / font->FontSize, text_y = cy - (b->Y0 + b->Y1) * 0.5f * k;
    dl->AddText(ImVec2(cx - (b->X0 + b->X1) * 0.5f * k, text_y), purple, "B");
    dl->AddText(ImVec2(x, text_y), white, cont);
    ImGui::SetCursorScreenPos(ImVec2(cx - rad, fh - foot));
    if (ImGui::InvisibleButton("##saves_back", ImVec2(fw - 64 * scale - (cx - rad), foot))) set_open(0);
    if (!modal) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
            set_open(0);
        else if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) ||
                 ImGui::IsKeyPressed(ImGuiKey_Q, false) || ImGui::IsKeyPressed(ImGuiKey_E, false)) {
            g_saves_view.store(0);
            g_tab_wanted.store(TAB_CONTROLS);
        }
    }
}

// ---- the window: title, tabs (L / R or Q / E switch), the page, and the bottom row with "Continue" and "Quit game".
// B on the gamepad and Esc close it.
static void layout_menu(uint32_t w, uint32_t h, float scale) {
    if (g_saves_view.load() && fs_slots_enabled()) return layout_saves(w, h, scale);
    if (g_locked.load()) return layout_controls(w, h, scale);
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2((float)w, (float)h), IM_COL32(0, 0, 0, 120));
    float ww = fminf(w * 0.88f, 1400 * scale), wh = fminf(h * 0.86f, 820 * scale);
    ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ww, wh), ImGuiCond_Always);
    ImGui::Begin("##menu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextColored(menu_accent(), "%s", menu_text(UI_MENU_TITLE));
    // the port version and the game update, right-aligned on the title line: what a bug report needs first
    char version[96];
    snprintf(version, sizeof version, menu_text(UI_MENU_VERSION), rt_port_version, rt_game_version_text);
    ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - ImGui::CalcTextSize(version).x);
    ImGui::TextDisabled("%s", version);

    int step = g_modal || binds_modal()                                                                  ? 0
             : ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_E, false) ? 1
             : ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_Q, false) ? -1
                                                                                                         : 0;
    int tabs = fs_slots_enabled() ? TAB_COUNT : TAB_SAVES;
    if (step) g_tab_request = (g_tab + step + tabs) % tabs;
    if (int wanted = g_tab_wanted.exchange(-1); wanted >= 0) g_tab_request = wanted;
    if (g_tab_request >= 0) g_focus_page = g_tab_request;   // the new page's first row takes the cursor

    const ImGuiStyle &st = ImGui::GetStyle();
    float bottom = ImGui::GetFrameHeight() + st.ItemSpacing.y * 2 + ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_NoTabListScrollingButtons)) {
        for (int k = 0; k < tabs; k++) {
            char label[128];
            snprintf(label, sizeof label, "  %s  ###tab%d", menu_text(kTabNames[k]), k);   // the id stays per language
            if (!ImGui::BeginTabItem(label, nullptr, g_tab_request == k ? ImGuiTabItemFlags_SetSelected : 0)) continue;
            g_tab = k;
            if (g_focus_page == k) {
                opt_focus_first();
                g_focus_page = -1;
            }
            ImGui::Spacing();
            // the page's rows are a NavFlattened child of this window itself: ImGui clips the items of a direct child
            // only, so behind a second child level the rows scrolled out above the tabs won D-pad moves from the
            // buttons and the tabs (up from "Continue" went to the tabs, down from the tabs to "Continue")
            opt_reserve_bottom(bottom);
            switch (k) {
            case TAB_GRAPHICS: tab_graphics(scale); break;
            case TAB_DISTANCE: tab_distance(scale); break;
            case TAB_SETTINGS: tab_settings(scale); break;
            case TAB_CONTROLS: tab_controls(scale); break;
            case TAB_ADVANCED: tab_advanced(scale); break;
            case TAB_DEVELOPER: tab_developer(scale); break;
            case TAB_LOGS: tab_logs(scale); break;
            case TAB_SAVES:
                ImGui::BeginChild("##save_rows", ImVec2(0, -bottom), ImGuiChildFlags_NavFlattened);
                save_rows(scale, false);
                ImGui::EndChild();
                break;
            }
            ImGui::EndTabItem();
        }
        g_tab_request = -1;
        ImGui::EndTabBar();
    }
    ImGui::TextDisabled(menu_text(UI_MENU_TAB_HINT), menu_text(kTabNames[g_tab]));

    // bottom row: the save status on the left, the two buttons on the right
    ImGui::Spacing();
    float y = ImGui::GetCursorPosY();
    if (!cfg_last_save_ok()) {   // stays until a save succeeds; the settings hold for the session
        ImGui::SetCursorPosY(y + st.FramePadding.y);
        ImGui::TextColored(menu_accent(), "%s", menu_text(UI_MENU_SAVE_FAILED));
    }
    const char *cont = menu_text(UI_MENU_CONTINUE), *quit = menu_text(UI_MENU_QUIT);
    float bw = fmaxf(ImGui::CalcTextSize(cont).x, ImGui::CalcTextSize(quit).x) + st.FramePadding.x * 4;
    ImGui::SetCursorPos(ImVec2(ImGui::GetWindowWidth() - st.WindowPadding.x - bw * 2 - st.ItemSpacing.x, y));
    if (ImGui::Button(cont, ImVec2(bw, 0))) set_open(0);
    ImGui::SameLine();
    if (ImGui::Button(quit, ImVec2(bw, 0))) gfx_window_request_close();
    bool was_modal = g_modal || binds_modal();
    if (g_tab != TAB_ADVANCED && g_tab != TAB_SAVES) g_modal = false;
    if (!was_modal && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))
        set_open(0);
    ImGui::End();
}

static int g_save_pending;   // a changed setting still waits for its write to totk.ini (opt_save_tick)

// ---- the performance overlay (TOTK_PERF_OVERLAY), in the top right corner. "fps": the frame rate over the presents of
// the last half second, or DLSS's reported output rate. "full": a panel of perfmon.c's
// numbers, in the style of SavageWindRecomp's perf_overlay_draw (menu.mm): the machine's load and temperatures, the
// frame rate and frame times with a graph, the render thread's waits. Off, it costs a cfg_version load per present.
static unsigned g_perf_ver = ~0u;
static int g_perf_mode;                  // 0 off, 1 fps, 2 full
static std::atomic<int> g_perf_save;     // F10 changed the mode: totk.ini is written on the present thread
static uint64_t g_perf_last_ns, g_perf_win_ns, g_perf_max_ns;
static int g_perf_frames;
static char g_perf_text[96];

static int perf_mode_of(const char *s) { return !strcmp(s, "full") ? 2 : !strcmp(s, "fps") ? 1 : 0; }

extern "C" void menu_perf_cycle(void) {
    static const char *const modes[] = {"off", "fps", "full"};
    cfg_set("TOTK_PERF_OVERLAY", modes[(perf_mode_of(cfg_value("TOTK_PERF_OVERLAY")) + 1) % 3]);
    g_perf_save.store(1);
}

// The device the game renders on, for perfmon's GPU counters (by LUID), NVML (by name) and ADL (by PCI bus, else
// name); once, before full mode.
static void perf_gpu_once(const MenuTarget *t) {
    static bool done;
    if (done) return;
    done = true;
    uint32_t ne = 0;
    vkEnumerateDeviceExtensionProperties(t->phys, NULL, &ne, NULL);
    VkExtensionProperties *ep = (VkExtensionProperties *)calloc(ne ? ne : 1, sizeof *ep);
    bool has_bus = false;
    if (ep && vkEnumerateDeviceExtensionProperties(t->phys, NULL, &ne, ep) >= 0)
        for (uint32_t i = 0; i < ne && !has_bus; i++) has_bus = !strcmp(ep[i].extensionName, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME);
    free(ep);
    VkPhysicalDevicePCIBusInfoPropertiesEXT bus = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT};
    VkPhysicalDeviceIDProperties id = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, has_bus ? &bus : nullptr};
    VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
    vkGetPhysicalDeviceProperties2(t->phys, &p2);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(t->phys, &mp);
    uint64_t vram = 0;
    for (uint32_t h = 0; h < mp.memoryHeapCount; h++)
        if (mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) vram += mp.memoryHeaps[h].size;
    perfmon_set_gpu(p2.properties.deviceName, id.deviceLUIDValid ? id.deviceLUID : NULL, has_bus ? (int)bus.pciBus : -1,
                    (float)(vram >> 20));
}

static void perf_tick(uint64_t now, const MenuTarget *t) {
    if (cfg_version() != g_perf_ver) {
        g_perf_ver = cfg_version();
        int m = perf_mode_of(cfg_value("TOTK_PERF_OVERLAY"));
        if (m != g_perf_mode) {
            g_perf_last_ns = 0, g_perf_text[0] = 0;
            if (m == 2) perf_gpu_once(t);
            perfmon_mode(m);
        }
        g_perf_mode = m;
    }
    if (g_perf_mode != 1) return;
    float shown = slfg_shown_fps();
    if (shown > 0) {
        snprintf(g_perf_text, sizeof g_perf_text, menu_text(UI_PERF_LINE_FPS), shown);
        g_perf_last_ns = now;
        g_perf_win_ns = g_perf_max_ns = 0;
        g_perf_frames = 0;
        return;
    }
    uint64_t d = now - g_perf_last_ns;
    if (!g_perf_last_ns || d > 2000000000ull) {   // first frame, or a stall the window should not average in
        g_perf_win_ns = g_perf_max_ns = 0;
        g_perf_frames = 0;
    } else {
        g_perf_win_ns += d;
        g_perf_frames++;
        if (d > g_perf_max_ns) g_perf_max_ns = d;
        if (g_perf_win_ns >= 500000000ull) {
            snprintf(g_perf_text, sizeof g_perf_text, menu_text(UI_PERF_LINE_FPS), g_perf_frames * 1e9 / g_perf_win_ns);
            g_perf_win_ns = g_perf_max_ns = 0;
            g_perf_frames = 0;
        }
    }
    g_perf_last_ns = now;
}

// The panel keeps its width while the numbers change: every column is as wide as the widest text it can show, measured
// on samples of 8s (Roboto's digits share one width), and the numbers are right-aligned in it.
struct PerfCol { UiTextId fmt; float sample; };

static float perf_text_w(UiTextId fmt, float v) {
    char b[64];
    snprintf(b, sizeof b, menu_text(fmt), v);
    return ImGui::CalcTextSize(b).x;
}

// A fixed column as wide as the widest of the formats (with their samples) and labels given.
static void perf_column(const char *id, const PerfCol *cols, int n, const UiTextId *labels = nullptr, int nl = 0) {
    float w = ImGui::CalcTextSize(menu_text(UI_MENU_OV_NONE)).x;
    for (int i = 0; i < n; i++) w = fmaxf(w, perf_text_w(cols[i].fmt, cols[i].sample));
    for (int i = 0; i < nl; i++) w = fmaxf(w, ImGui::CalcTextSize(menu_text(labels[i])).x);
    ImGui::TableSetupColumn(id, ImGuiTableColumnFlags_WidthFixed, w);
}

static void perf_right(const char *s, bool dim) {
    float pad = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(s).x;
    if (pad > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
    if (dim) ImGui::TextDisabled("%s", s);
    else ImGui::TextUnformatted(s);
}

// One cell of the full panel's table: fmt (a catalog format, one number) with v, or "-" when the machine gives none.
static void perf_cell(UiTextId fmt, float v) {
    ImGui::TableNextColumn();
    if (v < 0) return perf_right(menu_text(UI_MENU_OV_NONE), true);
    char b[64];
    snprintf(b, sizeof b, menu_text(fmt), v);
    perf_right(b, false);
}

static void perf_label(UiTextId label, const ImVec4 &c) {
    ImGui::TableNextColumn();
    ImGui::TextColored(c, "%s", menu_text(label));
}

static float perf_gb(float mb) { return mb < 0 ? -1 : mb / 1024; }

// The picture lines report the final presentation scaling separately from temporal reconstruction, plus the frame
// limit and presentation mode. The 3D scene's own size (resolution.c) is left out: Violet/Scarlet has no patch set yet
// to make it differ from the game image, so the row only ever repeated "100%".
static void perf_picture(const MenuTarget *t, const ImVec4 &c) {
    char v[6][128];
    snprintf(v[0], sizeof v[0], menu_text(UI_MENU_OV_FMT_SIZE), t->width, t->height);
    snprintf(v[1], sizeof v[1], menu_text(UI_MENU_OV_FMT_SIZE), (unsigned)t->image_w, (unsigned)t->image_h);
    char taa[128];
    int taa_kind = vk_taa_describe(taa, sizeof taa);
    if (t->scaler == 2) {
        int s = cfg_int("TOTK_SHARPNESS");
        char version[24];
        vk_fsr_version(version, sizeof version);
        snprintf(v[2], sizeof v[2], menu_text(UI_MENU_OV_FMT_FSR), version, s < 0 ? 0 : s > 100 ? 100 : s);
    } else {
        snprintf(v[2], sizeof v[2], "%s", menu_text(t->scaler ? UI_MENU_OV_SCALE_BILINEAR : UI_MENU_OV_SCALE_NONE));
    }
    if (taa_kind > 0) {
        snprintf(v[3], sizeof v[3], "%s", taa);
    } else if (taa_kind < 0) {
        snprintf(v[3], sizeof v[3], menu_text(UI_MENU_OV_FMT_NOT_RESOLVED), taa);
    } else {
        snprintf(v[3], sizeof v[3], "%s", menu_text(UI_MENU_OV_RECONSTRUCTION_NONE));
    }
    double hz = frame_step_limit_hz();
    snprintf(v[4], sizeof v[4], "%s", menu_text(UI_MENU_OV_NONE));
    if (hz > 0) snprintf(v[4], sizeof v[4], menu_text(UI_MENU_OV_FPS), hz);
    const char *pm = present_name(gfx_window_present_mode());
    snprintf(v[5], sizeof v[5], "%s", pm ? pm : menu_text(UI_MENU_OV_NONE));
    float fg = slfg_shown_fps();
    if (fg > 0) snprintf(v[5], sizeof v[5], "%s, FG %.0f FPS", pm ? pm : menu_text(UI_MENU_OV_NONE), fg);
    else {
        fg = vk_present_fsr3_shown_fps();
        if (fg > 0) snprintf(v[5], sizeof v[5], "%s, FG submits %.0f/s", pm ? pm : menu_text(UI_MENU_OV_NONE), fg);
    }
    static const UiTextId labels[6] = {UI_MENU_OV_WINDOW, UI_MENU_OV_OUTPUT, UI_MENU_OV_SCALING,
                                       UI_MENU_OV_RECONSTRUCTION, UI_MENU_OV_LIMIT, UI_MENU_OV_PRESENT};
    if (!ImGui::BeginTable("##perfp", 2, ImGuiTableFlags_SizingFixedFit)) return;
    float vw = 0;
    for (auto &s : v) vw = fmaxf(vw, ImGui::CalcTextSize(s).x);
    ImGui::TableSetupColumn("##p0", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##p1", ImGuiTableColumnFlags_WidthFixed, vw);
    for (int i = 0; i < 6; i++) {
        perf_label(labels[i], c);
        ImGui::TableNextColumn();
        perf_right(v[i], false);
    }
    ImGui::EndTable();
}

static void perf_full_draw(const MenuTarget *t, float scale) {
    float w = (float)t->width;
    PerfStats s;
    perfmon_snapshot(&s);
    ImGui::SetNextWindowPos(ImVec2(w - 12 * scale, 12 * scale), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##perf", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    // under the menu while it is open (the settings stay readable), else over everything
    if (g_open.load(std::memory_order_relaxed)) ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
    else ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImGui::SetWindowFontScale(0.72f);
    const ImVec4 gpu_c(0.55f, 0.83f, 0.31f, 1), cpu_c(0.18f, 0.59f, 0.80f, 1), ram_c(0.80f, 0.45f, 0.70f, 1),
        fps_c(0.95f, 0.95f, 0.95f, 1), wait_c(0.93f, 0.76f, 0.33f, 1), pic_c(0.62f, 0.70f, 0.95f, 1);
    if (ImGui::BeginTable("##perft", 4, ImGuiTableFlags_SizingFixedFit)) {
        static const UiTextId labels[] = {UI_MENU_OV_GPU, UI_MENU_OV_VRAM, UI_MENU_OV_CPU, UI_MENU_OV_RAM};
        static const PerfCol c0[] = {{UI_MENU_OV_FPS, 888}};
        static const PerfCol c1[] = {{UI_MENU_OV_FMT_PCT, 100}, {UI_MENU_OV_FMT_GB, 888.8f}, {UI_MENU_OV_FRAME_MS, 888.8f}};
        static const PerfCol c2[] = {{UI_MENU_OV_FMT_TEMP, 188}, {UI_MENU_OV_FMT_GB_OF, 888.8f}, {UI_MENU_OV_MAX_MS, 8888.8f}};
        static const PerfCol c3[] = {{UI_MENU_OV_FMT_POWER, 888}, {UI_MENU_OV_FMT_MHZ, 8888}, {UI_MENU_OV_GAME_PCT, 100},
                                     {UI_MENU_OV_GAME_GB, 888.8f}};
        perf_column("##c0", c0, 1, labels, 4);
        perf_column("##c1", c1, 3);
        perf_column("##c2", c2, 3);
        perf_column("##c3", c3, 4);
        perf_label(UI_MENU_OV_GPU, gpu_c);
        perf_cell(UI_MENU_OV_FMT_PCT, s.gpu_pct);
        perf_cell(UI_MENU_OV_FMT_TEMP, s.gpu_temp_c);
        perf_cell(UI_MENU_OV_FMT_POWER, s.gpu_power_w);
        perf_label(UI_MENU_OV_VRAM, gpu_c);
        perf_cell(UI_MENU_OV_FMT_GB, perf_gb(s.vram_used_mb));
        perf_cell(UI_MENU_OV_FMT_GB_OF, perf_gb(s.vram_total_mb));
        perf_cell(UI_MENU_OV_FMT_MHZ, s.gpu_clock_mhz);
        perf_label(UI_MENU_OV_CPU, cpu_c);
        perf_cell(UI_MENU_OV_FMT_PCT, s.cpu_total_pct);
        perf_cell(UI_MENU_OV_FMT_TEMP, s.cpu_temp_c);
        perf_cell(UI_MENU_OV_GAME_PCT, s.cpu_game_pct);
        perf_label(UI_MENU_OV_RAM, ram_c);
        perf_cell(UI_MENU_OV_FMT_GB, perf_gb(s.ram_used_mb));
        perf_cell(UI_MENU_OV_FMT_GB_OF, perf_gb(s.ram_total_mb));
        perf_cell(UI_MENU_OV_GAME_GB, perf_gb(s.ram_game_mb));
        ImGui::TableNextColumn();   // the frame row: no label, the rate in its place
        char b[64];
        snprintf(b, sizeof b, menu_text(UI_MENU_OV_FPS), s.fps);
        ImGui::TextColored(fps_c, "%s", b);
        perf_cell(UI_MENU_OV_FRAME_MS, s.frame_ms_avg);
        perf_cell(UI_MENU_OV_MAX_MS, s.frame_ms_max);
        ImGui::EndTable();
    }
    float top = s.frame_ms_max > 50 ? s.frame_ms_max : 50;
    // as wide as the panel the tables size; the plot does not count toward that width, so the panel can still shrink
    ImGuiWindow *win = ImGui::GetCurrentWindow();
    float max_x = win->DC.CursorMaxPos.x;
    ImGui::PlotLines("##ft", s.frame_ms, PERF_HISTORY, 0, nullptr, 0, top, ImVec2(-FLT_MIN, 48 * scale));
    win->DC.CursorMaxPos.x = max_x;
    // per frame, averaged over the last half second; the labels' column stretches, so the numbers end at the panel's
    // right edge, and the table still asks for no more than its widest label and number
    if (ImGui::BeginTable("##perfw", 2, ImGuiTableFlags_SizingFixedFit)) {
        static const PerfCol c1[] = {{UI_MENU_OV_FMT_MS, 888.88f}, {UI_MENU_OV_PER_FRAME, 888.8f}};
        ImGui::TableSetupColumn("##w0", ImGuiTableColumnFlags_WidthStretch);
        perf_column("##w1", c1, 2);
        perf_label(UI_MENU_OV_REPLAY, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.replay_ms);
        perf_label(UI_MENU_OV_GPU_TIME, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.gpu_ms);
        perf_label(UI_MENU_OV_PIPE_WAIT, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.pipe_wait_ms);
        perf_label(UI_MENU_OV_SHADER_WAIT, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.xlate_ms);
        perf_label(UI_MENU_OV_TEX_UPLOADS, wait_c);
        perf_cell(UI_MENU_OV_PER_FRAME, s.tex_uploads);
        ImGui::EndTable();
    }
    perf_picture(t, pic_c);
    if (s.gpu_name[0]) ImGui::TextDisabled("%s", s.gpu_name);
    if (s.cpu_name[0]) ImGui::TextDisabled("%s", s.cpu_name);
    char build[128];
    snprintf(build, sizeof build, menu_text(UI_MENU_OV_BUILD), rt_port_version, rt_port_build_type);
    ImGui::TextDisabled("%s", build);
    ImGui::End();
}

// ---- the toast (rewind status, any thread): a top-center card for a few seconds. menu_toast stores the
// text from any thread; toast_draw paints it inside the present path's ImGui frame (the foreground draw
// list, over everything). A live toast keeps the frame machinery running even with the menu closed and
// the perf overlay off - the early return below yields to it.
static PlatMutex toast_lock = PLAT_MUTEX_INIT;
static char toast_text[320];
static uint64_t toast_until;
static bool startup_pending, startup_savestates;

extern "C" void menu_startup_hint(int savestates) {
    startup_pending = true;
    startup_savestates = savestates != 0;
}

static void show_startup_hint() {
    const char *key = "F1";
    const char *recording = "";
#ifdef _WIN32
    recording = menu_text(UI_MENU_INPUT_KEYS);
#else
    if (input_deck_mode() && input_deck_paddle_available()) key = "L4";
#endif
    char keys[sizeof toast_text];
    snprintf(keys, sizeof keys, menu_text(UI_MENU_KEYS), key, startup_savestates ? menu_text(UI_MENU_STATE_KEYS) : "");
    plat_mutex_lock(&toast_lock);
    uint64_t now = plat_now_ns();
    if (now >= toast_until) {
        snprintf(toast_text, sizeof toast_text, "%s%s", keys, recording);
        toast_until = now + 6000000000ull;
        startup_pending = false;
    }
    plat_mutex_unlock(&toast_lock);
}

extern "C" void menu_toast(const char *text) {
    if (!text || !*text) return;
    plat_mutex_lock(&toast_lock);
    snprintf(toast_text, sizeof toast_text, "%s", text);
    toast_until = plat_now_ns() + 5ull * 1000000000ull;
    plat_mutex_unlock(&toast_lock);
}

static int toast_live(void) {
    plat_mutex_lock(&toast_lock);
    int live = plat_now_ns() < toast_until;
    plat_mutex_unlock(&toast_lock);
    return live;
}

static void toast_draw(float scale) {
    char text[sizeof toast_text];
    plat_mutex_lock(&toast_lock);
    int live = plat_now_ns() < toast_until;
    if (live) memcpy(text, toast_text, sizeof text);
    plat_mutex_unlock(&toast_lock);
    if (!live) return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImVec2 sz = ImGui::CalcTextSize(text);
    float pad = 10 * scale;
    float w = ImGui::GetIO().DisplaySize.x;
    ImVec2 p(w * 0.5f - (sz.x + pad * 2) * 0.5f, 64 * scale);
    dl->AddRectFilled(p, ImVec2(p.x + sz.x + pad * 2, p.y + sz.y + pad * 2), IM_COL32(8, 8, 14, 205), 8 * scale);
    dl->AddRect(p, ImVec2(p.x + sz.x + pad * 2, p.y + sz.y + pad * 2), IM_COL32(110, 190, 255, 230), 8 * scale, 0,
                1.5f * scale);
    dl->AddText(ImVec2(p.x + pad, p.y + pad), IM_COL32(235, 242, 255, 255), text);
}

static void perf_draw(const MenuTarget *t, float scale) {
    if (g_perf_mode == 2) return perf_full_draw(t, scale);
    float w = (float)t->width;
    if (!g_perf_mode || !g_perf_text[0]) return;
    // with the menu open: under its window, over the dimming layout_menu drew before
    ImDrawList *dl = g_open.load(std::memory_order_relaxed) ? ImGui::GetBackgroundDrawList() : ImGui::GetForegroundDrawList();
    char build[128];
    snprintf(build, sizeof build, menu_text(UI_MENU_OV_BUILD), rt_port_version, rt_port_build_type);
    ImVec2 fps_sz = ImGui::CalcTextSize(g_perf_text);
    ImVec2 build_sz = ImGui::CalcTextSize(build);
    float pad = 6 * scale;
    float width = fmaxf(fps_sz.x, build_sz.x);
    float gap = 2 * scale;
    float height = fps_sz.y + gap + build_sz.y;
    ImVec2 p(w - 12 * scale - width - pad * 2, 12 * scale);   // the top right corner: the game's HUD leaves it empty
    dl->AddRectFilled(p, ImVec2(p.x + width + pad * 2, p.y + height + pad * 2), IM_COL32(0, 0, 0, 150), 4 * scale);
    dl->AddText(ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, 235), g_perf_text);
    dl->AddText(ImVec2(p.x + pad, p.y + pad + fps_sz.y + gap), IM_COL32(190, 190, 190, 235), build);
}

extern "C" int menu_overlay_frame(uint64_t frame, int sample_game_frame, const MenuTarget *t, const char **shot) {
    *shot = NULL;
    if (!g_test.parsed) test_parse();
    if (g_test.next_set < g_test.n_sets && frame >= g_test.sets[g_test.next_set].frame) test_apply_sets(frame);
#ifdef _WIN32
    static int console_hidden = -1;
    int hide_console = cfg_bool("TOTK_HIDE_CONSOLE");
    if (hide_console != console_hidden) {
        console_hidden = hide_console;
        plat_console_hide(hide_console);
    }
#endif
    if (g_perf_save.exchange(0)) cfg_save();
    if (sample_game_frame) perf_tick(plat_now_ns(), t);
    bool text_entry = menu_text_entry_active();
    bool open = g_open.load(std::memory_order_relaxed);
    if (!open && !text_entry) {
        if (g_save_pending) g_save_pending = opt_save_tick(1);   // closed: the last change goes to totk.ini now
        static bool saves_shown;   // TOTK_SAVE_SLOTS: with two saves or more the Saves page greets the title screen once
        if (!saves_shown && frame >= 90 && fs_slots_enabled()) {
            saves_shown = true;
            int used = 0;
            for (int n = 1; n <= FS_SLOTS; n++) {
                FsSlotInfo s;
                used += fs_slot_info(n, &s) && s.used;
            }
            if (used >= 2 && !getenv("TOTK_SAVE_SLOT") && !getenv("TOTK_SAVE_SLOTS_QUIET")) {
                menu_open_saves();
                open = g_open.load(std::memory_order_relaxed);
            }
        }
        if (open) {
        } else if (g_test.at && !g_test.opened && frame >= g_test.at) {
            g_test.opened = frame;
            g_test.page = 0;
            g_tab_request = 0;
            set_open(1);
            open = true;
        } else if (!g_perf_mode && !text_entry) {
            if (!(startup_pending && sample_game_frame) && !toast_live()) return 0;
        }
    }
    if (g_failed_flag()) {
        text_entry_finish(0);
        set_open(0);
        return 0;
    }
    uint64_t t0 = plat_now_ns();
    if (!g_ctx_ok) make_context();
    float scale = menu_scale(t->height);
    if (!vk_up(t) || (g_font_scale != scale && !fonts_up(scale))) {
        rt_log("menu: Dear ImGui Vulkan back end set-up failed; the menu stays closed");
        g_failed.store(1);
        text_entry_finish(0);
        set_open(0);
        return 0;
    }
    if (g_style_scale != scale) {
        ImGui::GetStyle() = g_base_style;
        ImGui::GetStyle().ScaleAllSizes(scale);
        g_style_scale = scale;
    }
    list_gpus(t->instance);
    ImGuiIO &io = ImGui::GetIO();
    int reset = g_reset.exchange(0);
    if (reset) {
        io.ClearInputKeys();
        io.ClearInputMouse();
        g_last_ns = 0;
        g_focus_page = g_tab_request >= 0 ? g_tab_request : g_tab;   // opening: the first row has the cursor
        if (GImGui->OpenPopupStack.Size) ImGui::ClosePopupToLevel(0, false);   // a confirmation left open on closing
        g_modal = false;
    }
    io.DisplaySize = ImVec2((float)t->width, (float)t->height);
    double dt = g_last_ns ? (t0 - g_last_ns) / 1e9 : 1 / 60.0;
    io.DeltaTime = (float)(dt < 1e-4 ? 1e-4 : dt > 0.1 ? 0.1 : dt);
    g_last_ns = t0;
    if (text_entry) {
        drain_events(io);
        pad_events(io, reset);
    } else if (!open) {   // the overlay alone: no input reaches ImGui
    } else if (g_test.page < 0) {
        drain_events(io);
        pad_events(io, reset);
    } else {   // the test hook's pages: the user's input in a background test window must not change settings
        plat_mutex_lock(&ev_lock);
        ev_n = 0;
        plat_mutex_unlock(&ev_lock);
    }
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    if (startup_pending && sample_game_frame && !open && !text_entry) show_startup_hint();
    if (text_entry) {
        perf_draw(t, scale);
        toast_draw(scale);
        layout_text_entry(t->width, t->height, scale);
    } else {
        if (open) layout_menu(t->width, t->height, scale);
        perf_draw(t, scale);
        toast_draw(scale);
    }
    ImGui::Render();
    if (open) g_save_pending = opt_save_tick(0);
    g_cost_ns += plat_now_ns() - t0;
    if (g_test.page >= 0 && frame >= g_test.opened + g_test.per_page * (uint64_t)(g_test.page + 1)) {
        static char path[512];   // this frame's image goes to a file; then the next tab, or the menu closes
        const char *dir = cfg_get("TOTK_MENU_TEST_DIR");
        snprintf(path, sizeof path, "%s/menu-test-%llu-%d.png", dir ? dir : ".", (unsigned long long)frame, g_test.page);
        *shot = path;
        if (++g_test.page >= (fs_slots_enabled() ? TAB_COUNT : TAB_SAVES)) {
            g_test.page = -1;
            set_open(0);   // the next frame lays out nothing
        } else {
            g_tab_request = g_test.page;
        }
    }
    return ImGui::GetDrawData()->TotalVtxCount > 0;
}

extern "C" void menu_overlay_draw(VkCommandBuffer cb) {
    uint64_t t0 = plat_now_ns();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cb);
    g_cost_ns += plat_now_ns() - t0;
    if (++g_cost_frames == 600) {
        rt_log("menu: %.3f ms CPU per open frame (layout and recording, mean of 600)", g_cost_ns / 600 / 1e6);
        g_cost_ns = g_cost_frames = 0;
    }
}
