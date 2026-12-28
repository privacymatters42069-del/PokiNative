// Catalog of the text the host shows the player (ui_text.h). One array per catalog language, indexed by UiTextId: a new
// string gets an id in ui_text.h and an entry in every language that has one (a missing entry falls back to English).
// The software keyboard has every language; the menu has English and Russian, and German for its Controls page.
#include <stdatomic.h>
#include <string.h>

#include "cfg.h"
#include "ov.h"
#include "platform/platform.h"
#include "ui_text.h"

typedef struct { const char *lang; const char *const *text; } Row;

// The language names are the same in every row.
#define LANG_NAMES \
    [UI_MENU_LANGNAME_EN] = "English", [UI_MENU_LANGNAME_JA] = "日本語", [UI_MENU_LANGNAME_FR] = "Français", \
    [UI_MENU_LANGNAME_DE] = "Deutsch", [UI_MENU_LANGNAME_IT] = "Italiano", [UI_MENU_LANGNAME_ES] = "Español", \
    [UI_MENU_LANGNAME_NL] = "Nederlands", [UI_MENU_LANGNAME_RU] = "Русский", \
    [UI_MENU_LANGNAME_ZH_HANS] = "简体中文", [UI_MENU_LANGNAME_ZH_HANT] = "繁體中文", [UI_MENU_LANGNAME_KO] = "한국어"

// SWKBD: TITLE, PROMPT, DEFAULT_NAME (at most 9 UTF-16 units, no '@' '%' '\'), OK, CANCEL, PAD_HINT.
#define SWKBD(title, prompt, name, ok, cancel, hint) \
    [UI_SWKBD_TITLE] = title, [UI_SWKBD_PROMPT] = prompt, [UI_SWKBD_DEFAULT_NAME] = name, [UI_SWKBD_OK] = ok, \
    [UI_SWKBD_CANCEL] = cancel, [UI_SWKBD_PAD_HINT] = hint, LANG_NAMES

static const char *const text_en[UI_TEXT_COUNT] = {
    [UI_MENU_KEYS] = "%s Menu\nF10 Performance overlay\nF11 Fullscreen%s",
    [UI_MENU_STATE_KEYS] = "\nF5 Save state (experimental)\nF7 Load state (experimental)",
    [UI_MENU_INPUT_KEYS] = "\nF2 Record inputs\nF3 Replay inputs",
    SWKBD("Text entry", "Enter a name", "Horse", "OK", "Cancel", "Controller: A = OK, B = Cancel"),

    [UI_MENU_TITLE] = "Settings",
    [UI_MENU_TAB_SCREEN] = "Graphics", [UI_MENU_TAB_GAME] = "Gameplay", [UI_MENU_TAB_SOUND] = "Sound",
    [UI_MENU_TAB_CONTROLS] = "Controls", [UI_MENU_TAB_MENU] = "Menu", [UI_MENU_TAB_ADVANCED] = "Advanced",
    [UI_MENU_TAB_DEVELOPER] = "Developer",
    [UI_MENU_TAB_LOGS] = "Logs", [UI_MENU_TAB_HINT] = "%s  |  Q / E or L1 / R1: switch tabs",
    [UI_MENU_CONTROLS_ONLY] = "Controls only (MENU_LOCK=1)",
    [UI_MENU_CONTINUE] = "Continue", [UI_MENU_QUIT] = "Quit game",
    [UI_MENU_QUIT_CONFIRM] = "Quit the game? Progress since your last save is lost.",
    [UI_MENU_ON] = "On", [UI_MENU_OFF] = "Off", [UI_MENU_AUTO] = "Automatic", [UI_MENU_DEFAULT_MARK] = "default",
    [UI_MENU_AFTER_RESTART] = "after restart", [UI_MENU_SET_BY_ENV] = "set by environment variable",
    [UI_MENU_SAVE_FAILED] = "could not save settings",
    [UI_MENU_VERSION] = "PokiNative %s, game %s",

    [UI_MENU_FULLSCREEN] = "Fullscreen", [UI_MENU_FULLSCREEN_DESC] = "Fills the screen with the game; F11 toggles it.",
    [UI_MENU_WINDOW_SIZE] = "Window size", [UI_MENU_WINDOW_SIZE_DESC] = "Size of the game window when not fullscreen.",
    [UI_MENU_WINDOW_SIZE_CUSTOM] = "Custom",
    [UI_MENU_PRESENT] = "Presentation", [UI_MENU_PRESENT_DESC] = "How finished frames reach the screen.",
    [UI_MENU_PRESENT_MAILBOX] = "Mailbox", [UI_MENU_PRESENT_VSYNC] = "VSync", [UI_MENU_PRESENT_IMMEDIATE] = "Immediate",
    [UI_MENU_PRESENT_IN_USE] = "in use: %s",
    [UI_MENU_GPU] = "Graphics card", [UI_MENU_GPU_DESC] = "The Vulkan device that draws the game.",
    [UI_MENU_GPU_AUTO] = "Automatic",
    [UI_MENU_PERF_OVERLAY] = "Performance overlay",
    [UI_MENU_PERF_OVERLAY_DESC] = "Frame rate in the top right corner. Full adds frame times with a graph, CPU, GPU and "
                                  "memory load, temperatures and the render thread's waits. F10 cycles the modes.",
    [UI_MENU_PERF_OFF] = "Off", [UI_MENU_PERF_FPS] = "FPS", [UI_MENU_PERF_FULL] = "Full",
    // printf format of the overlay line in FPS mode: the frame rate
    [UI_PERF_LINE_FPS] = "%.0f fps",
    [UI_MENU_GRAPHICS] = "Resolution and aspect ratio",
    [UI_MENU_GROUP_DISPLAY] = "Display and output", [UI_MENU_GROUP_SCALING] = "Image scaling",
    [UI_MENU_GROUP_TEMPORAL] = "Temporal upscaling", [UI_MENU_GROUP_FRAMEGEN] = "Frame generation",
    [UI_MENU_GROUP_DETAIL] = "Detail and lighting",
    [UI_MENU_OUTPUT_RES] = "Game resolution",
    [UI_MENU_OUTPUT_RES_DESC] = "The size the game draws its picture and interface in. Above 1920 x 1080 the game needs "
                                "more video memory and GPU time. A wider size (21:9) widens the camera's view and moves "
                                "the HUD to the screen's corners; a taller one (16:10, Steam Deck) moves it to the top "
                                "and bottom edges. Unusual aspect ratios and higher resolutions are experimental and "
                                "depend on matching render patches.",
    [UI_MENU_RENDER_SCALE] = "3D render scale",
    [UI_MENU_RENDER_SCALE_DESC] = "Size of the 3D scene relative to the game resolution; the game's FSR scales it to "
                                  "that size. Above 100 % smooths jagged edges (supersampling) at a high GPU cost.",
    [UI_MENU_RENDER_SCALE_GAME] = "Game (83 %)",
    [UI_MENU_UPSCALER] = "Scaling to the window",
    [UI_MENU_UPSCALER_DESC] = "How the picture is scaled when the window is larger than the game resolution. FSR keeps "
                              "edges and detail sharper than bilinear.",
    [UI_MENU_UPSCALER_FSR] = "AMD FSR 1", [UI_MENU_UPSCALER_BILINEAR] = "Bilinear",
    [UI_MENU_ASPECT] = "Picture shape",
    [UI_MENU_ASPECT_DESC] = "When the window's shape differs from the game resolution's (a 16:9 picture on a 21:9 "
                            "screen): keep the picture's shape with black bars, or stretch it over the window.",
    [UI_MENU_ASPECT_FIT] = "Black bars", [UI_MENU_ASPECT_STRETCH] = "Stretch",
    [UI_MENU_LOD] = "Detail in the distance",
    [UI_MENU_LOD_DESC] = "Lets trees, rocks and buildings keep finer models further away (the game's LOD bias). Takes effect after a restart.",
    [UI_MENU_LOD_BIAS] = "Detail level",
    [UI_MENU_LOD_BIAS_DESC] = "How much finer distant models are when \"Detail in the distance\" is on: 0 is the game's own, -4 is recommended; below -4 changes little and very low values make near objects vanish.",
    [UI_MENU_ANISO] = "Texture filtering",
    [UI_MENU_ANISO_DESC] = "Anisotropic filtering: keeps ground, paths and roofs seen at a slant sharp in the distance. Costs little GPU time. Takes effect after a restart.",
    [UI_MENU_FOV] = "Field of view",
    [UI_MENU_FOV_DESC] = "How much of the world the camera shows, in percent of the game's own. Game version 1.4.3 only.",
    [UI_MENU_SHARPNESS] = "FSR sharpness",
    [UI_MENU_SHARPNESS_DESC] = "Sharpening after FSR scaling; 0 turns it off.",
    [UI_MENU_DLAA] = "NVIDIA DLAA / DLSS", [UI_MENU_DLAA_DESC] = "Uses NVIDIA DLAA at the game resolution or DLSS "
        "at the selected output size. Needs an RTX GPU and NVIDIA's nvngx_dlss.dll; has no effect if either is missing.",
    [UI_MENU_FSR2] = "AMD FSR 2", [UI_MENU_FSR2_DESC] = "Temporal upscaling for compatible AMD, NVIDIA and Intel GPUs. "
        "Turn this off to use the game's own image reconstruction or DLAA / DLSS.",
    [UI_MENU_FSR3] = "AMD FSR 3.1.4", [UI_MENU_FSR3_DESC] = "Experimental Vulkan temporal upscaling; frame generation "
        "is a separate setting. Moving-object motion vectors are limited.",
    [UI_MENU_DLSS_OUT] = "DLSS output", [UI_MENU_DLSS_OUT_DESC] = "Game resolution uses DLAA; Window size upscales "
        "with DLSS; 4K renders above the window size and costs more GPU time and video memory. Frame generation forces "
        "the window size.",
    [UI_MENU_FSR2_OUT] = "FSR 2 output", [UI_MENU_FSR2_OUT_DESC] = "Choose the game resolution or the window size for "
        "AMD FSR 2.",
    [UI_MENU_FSR3_OUT] = "FSR 3 output", [UI_MENU_FSR3_OUT_DESC] = "Choose the game resolution or the window size for "
        "AMD FSR 3.1.4.",
    [UI_MENU_DLAA_PRESET] = "DLSS model", [UI_MENU_DLAA_PRESET_DESC] = "CNN is steadier; Transformer is sharper but "
        "can smear motion. Takes effect after a restart.",
    [UI_MENU_DLSS_CNN] = "CNN (steady)", [UI_MENU_DLSS_TRANSFORMER] = "Transformer (sharper)",
    [UI_MENU_FRAMEGEN] = "DLSS frame generation", [UI_MENU_FRAMEGEN_DESC] = "Creates additional displayed frames. "
        "Requires supported NVIDIA RTX hardware and Streamline; 3x and 4x require RTX 50-series. Adds latency and "
        "does not increase the game's simulation rate.",
    [UI_MENU_FRAMEGEN_2X] = "2x (DLSS)", [UI_MENU_FRAMEGEN_3X] = "3x (RTX 50)", [UI_MENU_FRAMEGEN_4X] = "4x (RTX 50)",
    [UI_MENU_FSR3_FRAMEGEN] = "AMD FSR 3 frame generation", [UI_MENU_FSR3_FRAMEGEN_2X] = "2x (AMD FSR 3)",
    [UI_MENU_FSR3_FRAMEGEN_DESC] = "Experimental Vulkan interpolation for compatible AMD, NVIDIA and Intel GPUs. "
        "2x creates one interpolated frame per game-rendered frame. Adds latency and may have visual artifacts. "
        "Requires a restart; the runtime falls back to normal presentation when frame inputs or interpolation are "
        "unavailable. Conflicts with DLSS frame generation and uses VSync.",
    [UI_MENU_AO] = "Ambient occlusion", [UI_MENU_AO_DESC] = "Adds contact shadows; higher levels cost more GPU time.",
    [UI_MENU_INDIRECT_LIGHT] = "Indirect lighting", [UI_MENU_INDIRECT_LIGHT_DESC] = "Adds bounced light; higher levels "
        "cost more GPU time.",
    [UI_MENU_SHADOW_RES] = "Sun shadow resolution", [UI_MENU_SHADOW_RES_DESC] = "Higher resolutions use more video "
        "memory and GPU time. Disabled removes sun shadows.",
    [UI_MENU_SHADOW_ORIGINAL] = "Original (1024 x 1024)", [UI_MENU_SHADOW_2X] = "2x (2048 x 2048)",
    [UI_MENU_SHADOW_3X] = "3x (3072 x 3072)", [UI_MENU_SHADOW_4X] = "4x (4096 x 4096)",
    [UI_MENU_QUALITY_LOW] = "Low", [UI_MENU_QUALITY_MEDIUM] = "Medium", [UI_MENU_QUALITY_HIGH] = "High",
    [UI_MENU_COLOR] = "Colour",
    [UI_MENU_COLOR_PRESET] = "Colour profile",
    [UI_MENU_COLOR_PRESET_DESC] = "Sets the four values below. Vivid: more contrast and saturation, shadows opened a "
                                  "little (made for OLED screens). Clarity: a little more contrast, saturation and "
                                  "brightness. Moving a value makes the profile Custom. The HUD changes with the picture; "
                                  "this menu does not.",
    [UI_MENU_COLOR_DEFAULT] = "Game's own", [UI_MENU_COLOR_VIVID] = "Vivid (OLED)", [UI_MENU_COLOR_CLARITY] = "Clarity",
    [UI_MENU_COLOR_CUSTOM] = "Custom",
    [UI_MENU_COLOR_BRIGHTNESS] = "Brightness", [UI_MENU_COLOR_BRIGHTNESS_DESC] = "Added to every colour; 0 leaves it.",
    [UI_MENU_COLOR_CONTRAST] = "Contrast",
    [UI_MENU_COLOR_CONTRAST_DESC] = "Spreads colours away from mid-grey (above 100 %) or towards it; 100 % leaves them.",
    [UI_MENU_COLOR_SATURATION] = "Saturation",
    [UI_MENU_COLOR_SATURATION_DESC] = "Colour strength against grey; 100 % leaves it.",
    [UI_MENU_COLOR_GAMMA] = "Gamma",
    [UI_MENU_COLOR_GAMMA_DESC] = "Below 1 brightens dark and middle tones, above 1 darkens them; 1 leaves them.",

    [UI_MENU_FPS_LIMIT] = "Frame rate limit",
    [UI_MENU_FPS_LIMIT_DESC] = "The most frames per second the game draws. Above 60 is experimental and needs Game speed "
                               "follows the clock.",
    [UI_MENU_FPS_30] = "30 FPS", [UI_MENU_FPS_40] = "40 FPS", [UI_MENU_FPS_45] = "45 FPS",
    [UI_MENU_FPS_60] = "60 FPS", [UI_MENU_FPS_90] = "90 FPS", [UI_MENU_FPS_120] = "120 FPS", [UI_MENU_FPS_144] = "144 FPS",
    // the monitor's refresh rate; printf format with the rate in Hz when it is known
    [UI_MENU_FPS_DISPLAY] = "Monitor rate", [UI_MENU_FPS_DISPLAY_HZ] = "Monitor rate (%.0f Hz)",
    [UI_MENU_REALTIME] = "Game speed follows the clock",
    [UI_MENU_REALTIME_DESC] = "Steps the game by real time, so a slow frame does not slow the game down.",
    [UI_MENU_CLOTH_REALTIME] = "Cloth on the clock",
    [UI_MENU_CLOTH_REALTIME_DESC] = "Steps cloth and hair by real time as well.",
    [UI_MENU_HIGHFPS_FIX] = "High frame rate fixes",
    [UI_MENU_HIGHFPS_FIX_DESC] = "Corrects physics that misbehave above 30 frames per second, and objects that stay see-through or invisible above 60.",
    [UI_MENU_GAME_LANG] = "Game language", [UI_MENU_GAME_LANG_DESC] = "Language of the game's text and voices.",
    [UI_MENU_GAME_LANG_AUTO] = "Automatic",
    [UI_MENU_OPERATION_MODE] = "Console mode",
    [UI_MENU_OPERATION_MODE_DESC] = "Whether the game thinks it runs docked or handheld.",
    [UI_MENU_MODE_DOCKED] = "Docked", [UI_MENU_MODE_HANDHELD] = "Handheld",
    [UI_MENU_ASSUME_FOCUS] = "Keep running out of focus",
    [UI_MENU_ASSUME_FOCUS_DESC] = "On (the default), the game keeps running while you are in another window, and the "
                                  "keyboard stays quiet until the window is in front again. Off, it pauses when its "
                                  "window loses focus, as on the Switch when Home is pressed; a load interrupted that "
                                  "way can stop for good.",
    [UI_MENU_GROUP_GAME] = "Game",
    [UI_MENU_TAB_DISTANCE] = "Distance & Detail",
    [UI_MENU_DIST_PRESET] = "Preset",
    [UI_MENU_DIST_PRESET_DESC] = "Changes apply during play. Original Game restores the original values. Recommended (default) improves distant scenery and keeps people and Pokémon at their original settings. Ultra maximizes every setting and can lower the frame rate.\n\nCustom lets you return to your last manual settings during this session.",
    [UI_MENU_DIST_ORIGINAL] = "Original Game",
    [UI_MENU_DIST_ORIGINAL_DEFAULT] = "Original Game (default)",
    [UI_MENU_DIST_RECOMMENDED] = "Recommended",
    [UI_MENU_DIST_ULTRA] = "Ultra",
    [UI_MENU_GROUP_WORLD] = "World",
    [UI_MENU_GROUP_CLOD] = "Combined models (CLOD)",
    [UI_MENU_POP_ZERO] = "0 (testing)",
    [UI_MENU_TREE_DETAIL] = "Tree detail distance",
    [UI_MENU_TREE_DETAIL_DESC] = "Keep detailed tree shapes farther away. This can reduce sudden changes in branches and leaves.\n\nPerformance: more geometry for the GPU.\n\nTechnical: scales terrain tree mesh thresholds. At 3x, a 50 m threshold becomes 150 m.\n\nDefault: 3x.",
    [UI_MENU_TREE_VIEW] = "Tree view distance",
    [UI_MENU_TREE_VIEW_DESC] = "Show trees farther away where the area is already loaded.\n\nPerformance: drawing more trees can increase CPU and GPU load.\n\nTechnical: scales the terrain tree visibility check (800 m plus the group radius at 1x). Streaming can limit the result.\n\nDefault: 1x.",
    [UI_MENU_ITEM_VIEW] = "Ground item view distance",
    [UI_MENU_ITEM_VIEW_DESC] = "Spot item balls and their light beams farther away. Pickup range stays the same.\n\nPerformance: more visible effects can increase GPU load.\n\nTechnical: 2x moves the appearance threshold from 55 m to 110 m.\n\nDefault: 2x.",
    [UI_MENU_CLOD_DETAIL] = "Group detail distance",
    [UI_MENU_CLOD_DETAIL_DESC] = "Show individual cliffs, buildings and bridges from farther away. This can make a whole mountain change shape less abruptly as you approach.\n\nPerformance: drawing more separate pieces can increase CPU and GPU load.\n\nTechnical: scales each group's approach and departure distances. A 480 m switch becomes 720 m at 1.5x. If a member model is missing, the original distances apply. Streaming and mesh detail still have their own limits.\n\nDefault: 1.5x.",
    [UI_MENU_GROUP_PEOPLE] = "People",
    [UI_MENU_GROUP_POKEMON] = "Pokémon",
    [UI_MENU_TERRAIN_DETAIL] = "Terrain detail distance",
    [UI_MENU_TERRAIN_DETAIL_DESC] = "How far away the ground, hills and cliffs keep their fine shape. Higher values make distant ground look less smooth and blurry.\n\nPerformance: GPU, because more ground triangles are drawn, and a little CPU.\n\nTechnical: the ground is a grid of tiles that split into smaller tiles near the camera. This multiplies the distance at which each level splits.\n\nDefault: 2x.",
    [UI_MENU_CLIFF_DETAIL] = "Cliff and mountain detail distance",
    [UI_MENU_CLIFF_DETAIL_DESC] = "Keeps large models detailed farther away. A large building can use this setting too. It does not load models earlier.\n\nPerformance: more triangles increase GPU load.\n\nTechnical: scales mesh LOD distances by bounding-sphere radius. L: 60 to under 200 m, XL: 200 to under 350 m, XXL: 350 to under 1,000 m.\n\nDefault: 2x.",
    [UI_MENU_OBJECT_DETAIL] = "Object detail distance",
    [UI_MENU_OBJECT_DETAIL_DESC] = "Keeps rocks, fences and even small cliffs detailed farther away. It does not load models earlier.\n\nPerformance: more triangles increase GPU load.\n\nTechnical: scales mesh LOD distances for unclassified models and these bounding-sphere radii. XXS: under 2 m, XS: 2 to under 5 m, S: 5 to under 25 m, M: 25 to under 60 m.\n\nDefault: 2x.",
    [UI_MENU_OBJECT_VIEW] = "Object view distance",
    [UI_MENU_OBJECT_VIEW_LARGER] = "Larger objects earlier",
    [UI_MENU_OBJECT_VIEW_FAR] = "Even earlier",
    [UI_MENU_OBJECT_VIEW_DESC] = "Show larger objects sooner as you approach. Off keeps the original distances. Tree groups have their own view distance.\n\nPerformance: loading more objects uses CPU time and memory.\n\nTechnical: for eligible objects with a 110 m range, the model radius sets the new distance. Even earlier increases that target by 50%.\n\nDefault: Larger objects earlier.",
    [UI_MENU_GROUP_POPULATION] = "Pokémon rules",
    [UI_MENU_GROUP_PERFORMANCE] = "Performance and compatibility",
    [UI_MENU_GROUP_PERFORMANCE_PRESETS] = "Performance presets",
    [UI_MENU_PRESET_BALANCED] = "Apply Balanced",
    [UI_MENU_PRESET_BALANCED_DESC] = "Uses original shadows, low screen-space lighting, aggressive stutter reduction and the default run-ahead.",
    [UI_MENU_PRESET_PERFORMANCE] = "Apply Performance",
    [UI_MENU_PRESET_PERFORMANCE_DESC] = "Disables sun shadows and screen-space lighting, with aggressive stutter reduction and the default run-ahead.",
    [UI_MENU_PRESET_QUALITY] = "Apply Quality",
    [UI_MENU_PRESET_QUALITY_DESC] = "Uses 3072-pixel shadows and high screen-space lighting; may lower the frame rate.",
    [UI_MENU_PRESET_NOTE] = "Changes save automatically. Resolution, scaling, DLSS/DLAA, FPS and frame generation stay "
                            "unchanged; environment-fixed settings are not changed.",
    [UI_MENU_GROUP_AUDIO] = "Audio", [UI_MENU_GROUP_MENU] = "Menu",
    [UI_MENU_POPULATION] = "Wild Pokémon population", [UI_MENU_POPULATION_DESC] = "Limit how many roaming wild Pokémon can be nearby at once. Set 0 to clear them and stop new spawns. Placed Pokémon and story encounters can remain.\n\nPerformance: more Pokémon increase CPU load.\n\nTechnical: above 15, Automatic increases the spawn range from 40 m to 60 m.\n\nDefault: 15 (Switch).",
    [UI_MENU_POP_SWITCH] = "15 (Switch)", [UI_MENU_POP_SWITCH2] = "40 (Switch 2)",
    [UI_MENU_POP_ENHANCED] = "80 (Enhanced)", [UI_MENU_POP_EXTREME] = "120 (Extreme)",
    [UI_MENU_PEOPLE_SHOWN] = "Town population limit", [UI_MENU_PEOPLE_SHOWN_DESC] = "Limit the number of stationary townspeople whose models can be loaded at once. Raise this limit and the view distance to see more people in busy towns.\n\nPerformance: higher limits use more CPU time and memory.\n\nDefault: 12.",
    [UI_MENU_PEOPLE_DETAIL] = "People detail distance", [UI_MENU_PEOPLE_DETAIL_DESC] = "Keep people detailed farther away. This leaves their appearance distance unchanged.\n\nPerformance: more detailed models increase GPU load in crowds.\n\nTechnical: the value is the minimum range for the most detailed model. Higher thresholds set by mods are preserved.\n\nDefault: 8 m.",
    [UI_MENU_PEOPLE_VIEW] = "People view distance",
    [UI_MENU_PEOPLE_VIEW_DESC] = "Show townspeople and placed Pokémon in towns from farther away. Trainers and roaming wild Pokémon are unaffected.\n\nPerformance: loading and animating more characters uses CPU time and memory.\n\nTechnical: shifts the loading, visibility and removal thresholds together. The original 47.5 m threshold is shown as 48 m.\n\nDefault: 48 m.",
    [UI_MENU_POKEMON_DETAIL] = "Pokémon detail distance", [UI_MENU_POKEMON_DETAIL_DESC] = "Keep Pokémon detailed farther away. This leaves their appearance distance unchanged.\n\nPerformance: more detailed models increase GPU load in crowds.\n\nTechnical: the value is the minimum range for the most detailed model. Higher thresholds set by mods are preserved.\n\nDefault: 10 m.",
    [UI_MENU_POKEMON_VIEW] = "Wild Pokémon view distance",
    [UI_MENU_POKEMON_VIEW_DESC] = "Set the outer distance at which wild Pokémon can spawn. A wider range spreads the same population over a larger area.\n\nPerformance: longer ranges can increase CPU and memory use.\n\nTechnical: Automatic uses 40 m up to a population limit of 15 and 60 m above it. Fixed distances ignore the limit when choosing the range. At 0, spawning stays off.\n\nDefault: Automatic.",
    [UI_MENU_NO_EXCLUSIVES] = "Allow both versions' exclusives", [UI_MENU_NO_EXCLUSIVES_DESC] = "Allows wild Pokémon "
        "exclusive to either edition to appear. Takes effect after a restart.",
    [UI_MENU_NO_TRADE_EVO] = "Trade evolutions without trading", [UI_MENU_NO_TRADE_EVO_DESC] = "Lets trade-only evolutions "
        "happen on level-up instead. Most that needed an item still need it held, leveling up by day. Politoed and "
        "Slowking need Leader's Crest, Huntail Prism Scale, Gorebyss Splash Plate. Onix, Scyther, Spritzee and "
        "Swirlix need no item. Takes effect after a restart.",
    [UI_MENU_ACQUIRE_AHEAD] = "Acquire display frames early", [UI_MENU_ACQUIRE_AHEAD_DESC] = "Reuses a display slot "
        "as soon as its own display time arrives. One part of the launcher's stutter-reduction options; restart required.",
    [UI_MENU_CORE_LAZY] = "Assign virtual cores on demand", [UI_MENU_CORE_LAZY_DESC] = "Keeps a thread off a virtual "
        "core until it asks for one. The launcher's aggressive stutter-reduction option; restart required.",
    [UI_MENU_SUBMIT_DEFER] = "Defer GPU submissions", [UI_MENU_SUBMIT_DEFER_DESC] = "Combines nearby GPU work to "
        "reduce submission overhead. Disable if it causes compatibility or pacing problems; restart required.",
    [UI_MENU_RUN_AHEAD] = "CPU/GPU run-ahead", [UI_MENU_RUN_AHEAD_DESC] = "Allows this many game submissions to "
        "remain unfinished at the per-frame sync, overlapping CPU work with the GPU. May increase input latency; "
        "restart required. 0 disables it.",
    [UI_MENU_HOT_MEMORY] = "Keep GPU memory hot", [UI_MENU_HOT_MEMORY_DESC] = "Prevents the runtime from cooling "
        "recently written memory. May reduce stutter but can increase video-memory use; restart required.",
    [UI_MENU_HOT_MEMORY_COOL] = "Cool after 300 submissions", [UI_MENU_HOT_MEMORY_KEEP] = "Never cool",

    [UI_MENU_VOLUME] = "Volume", [UI_MENU_VOLUME_DESC] = "Master volume of the game.",

    [UI_MENU_MOTION] = "Motion controls", [UI_MENU_MOTION_DESC] = "Uses the controller's motion sensor.",
    [UI_MENU_RUMBLE_STRENGTH] = "Vibration strength",
    [UI_MENU_RUMBLE_STRENGTH_DESC] = "How strong the controller vibrates.",
    [UI_MENU_RUMBLE_CURVE] = "Vibration curve",
    [UI_MENU_RUMBLE_CURVE_DESC] = "Lower values make weak vibration stronger.",
    [UI_MENU_RUMBLE_TRIGGERS] = "Trigger vibration (Xbox)",
    [UI_MENU_RUMBLE_TRIGGERS_DESC] = "Vibrates the triggers of an Xbox controller too.",
    [UI_MENU_PAD_LAYOUT] = "Button layout",
    [UI_MENU_PAD_LAYOUT_DESC] = "Which button is A. Nintendo: the right one, as on a Switch. Xbox: the bottom one, as "
                                "labelled on an Xbox controller (cross on a PlayStation controller). Automatic picks "
                                "Nintendo for controllers with Nintendo labels and Xbox for the others. Xbox prompts: "
                                "A is the right one as with Nintendo, and the game shows the Xbox labels (B for A, A "
                                "for B, Y for X, X for Y); the prompts change after a restart. The letters are part of the "
                                 "game's files, so a button you remap in Controls keeps the old letter on screen.",
    [UI_MENU_PAD_LAYOUT_AUTO] = "Automatic", [UI_MENU_PAD_LAYOUT_NINTENDO] = "Nintendo (A right)",
    [UI_MENU_PAD_LAYOUT_XBOX] = "Xbox (A bottom)", [UI_MENU_PAD_LAYOUT_XBOX_PROMPTS] = "Xbox prompts (A right)",
    [UI_MENU_PAD_LAYOUT_IN_USE] = "in use: %s",
    [UI_MENU_PAD_LAYOUT_PROMPTS_MISSING] = "prompt files missing: run the setup again",
    [UI_MENU_PAD_LAYOUT_PROMPTS_RESTART] = "prompts change after restart",
    [UI_MENU_PAD_PROMPTS] = "Button prompts",
    [UI_MENU_PAD_PROMPTS_DESC] = "Which letters the game's A, B, X and Y prompts show. Game's letters: as on the "
                                 "Switch. Match controller: the letter printed on the button you press (with the "
                                 "Nintendo layout a Steam, Xbox or Deck controller shows B where the game says A, "
                                 "and Y for X). Xbox letters: an Xbox controller's, wherever the layout puts the "
                                 "buttons. Chosen with the controller connected when the game starts; a change "
                                 "applies after a restart.",
    [UI_MENU_PAD_PROMPTS_AUTO] = "Match controller", [UI_MENU_PAD_PROMPTS_NINTENDO] = "Game's letters",
    [UI_MENU_PAD_PROMPTS_XBOX] = "Xbox letters",
    [UI_MENU_STICK_DEADZONE] = "Stick dead zone",
    [UI_MENU_STICK_DEADZONE_DESC] = "How far a gamepad stick moves before the game sees it. Raise it if the character or the camera moves on its own.",
    [UI_MENU_MOUSE_SENS] = "Mouse camera sensitivity",
    [UI_MENU_MOUSE_SENS_DESC] = "How fast the mouse turns the camera.",

    [UI_BINDS_HELP] = "Select a cell and press A or Enter, then the key, mouse button or controller button. Delete or "
                      "X clears a cell. A key in use moves here; a controller button swaps with the one it replaces.",
    [UI_BINDS_COL_KEY1] = "Key 1", [UI_BINDS_COL_KEY2] = "Key 2", [UI_BINDS_COL_PAD] = "Controller",
    [UI_BINDS_GROUP_BUTTONS] = "Buttons", [UI_BINDS_GROUP_MOVE] = "Movement", [UI_BINDS_GROUP_CAMERA] = "Camera",
    [UI_BINDS_PRESS_KEY] = "Press a key or mouse button for %s",
    [UI_BINDS_PRESS_PAD] = "Press a controller button for %s",
    [UI_BINDS_CANCEL_HINT] = "Esc cancels, or wait %d s",
    [UI_BINDS_TAKEN] = "%s was taken from %s", [UI_BINDS_SWAPPED] = "%s swapped with %s",
    [UI_BINDS_RESET] = "Reset all buttons",
    [UI_BINDS_RESET_DESC] = "Back to the default keys and controller buttons. The button layout above applies again: remapped controller buttons stay where you put them until this reset.",
    [UI_BIND_A] = "A", [UI_BIND_B] = "B", [UI_BIND_X] = "X", [UI_BIND_Y] = "Y",
    [UI_BIND_LCLICK] = "Left stick click", [UI_BIND_RCLICK] = "Right stick click", [UI_BIND_L] = "L",
    [UI_BIND_R] = "R", [UI_BIND_ZL] = "ZL", [UI_BIND_ZR] = "ZR", [UI_BIND_PLUS] = "Plus", [UI_BIND_MINUS] = "Minus",
    [UI_BIND_LEFT] = "D-pad left", [UI_BIND_UP] = "D-pad up", [UI_BIND_RIGHT] = "D-pad right",
    [UI_BIND_DOWN] = "D-pad down",
    [UI_BIND_LSTICK_LEFT] = "Move left", [UI_BIND_LSTICK_UP] = "Move forward", [UI_BIND_LSTICK_RIGHT] = "Move right",
    [UI_BIND_LSTICK_DOWN] = "Move back",
    [UI_BIND_RSTICK_LEFT] = "Camera left", [UI_BIND_RSTICK_UP] = "Camera up", [UI_BIND_RSTICK_RIGHT] = "Camera right",
    [UI_BIND_RSTICK_DOWN] = "Camera down",
    [UI_BIND_DESC_A] = "The Switch's A button.", [UI_BIND_DESC_B] = "The Switch's B button.",
    [UI_BIND_DESC_X] = "The Switch's X button.", [UI_BIND_DESC_Y] = "The Switch's Y button.", [UI_BIND_DESC_LCLICK] = "The left stick, pressed.",
    [UI_BIND_DESC_RCLICK] = "The right stick, pressed.", [UI_BIND_DESC_L] = "The Switch's L button.",
    [UI_BIND_DESC_R] = "The Switch's R button.", [UI_BIND_DESC_ZL] = "The Switch's ZL button.", [UI_BIND_DESC_ZR] = "The Switch's ZR button.",
    [UI_BIND_DESC_PLUS] = "The Switch's Plus button.", [UI_BIND_DESC_MINUS] = "The Switch's Minus button.",
    [UI_BIND_DESC_DPAD] = "The Switch's D-pad.",
    [UI_BIND_DESC_MOVE] = "Moves the character like the left stick. The controller's left stick always works too.",
    [UI_BIND_DESC_CAMERA] = "Turns the camera like the right stick. The mouse and the controller's right stick always "
                            "work too.",
    [UI_KEY_SPACE] = "Space", [UI_KEY_TAB] = "Tab", [UI_KEY_LSHIFT] = "Left Shift", [UI_KEY_LCTRL] = "Left Ctrl",
    [UI_KEY_UP] = "Up arrow", [UI_KEY_DOWN] = "Down arrow", [UI_KEY_LEFT] = "Left arrow",
    [UI_KEY_RIGHT] = "Right arrow",
    [UI_KEY_MOUSE_L] = "Left mouse", [UI_KEY_MOUSE_R] = "Right mouse", [UI_KEY_MOUSE_M] = "Middle mouse",
    [UI_KEY_MOUSE_X1] = "Mouse 4", [UI_KEY_MOUSE_X2] = "Mouse 5",
    [UI_KEY_ENTER] = "Enter", [UI_KEY_BACKSPACE] = "Backspace", [UI_KEY_RSHIFT] = "Right Shift",
    [UI_KEY_RCTRL] = "Right Ctrl", [UI_KEY_LALT] = "Alt", [UI_KEY_CAPSLOCK] = "Caps Lock", [UI_KEY_INSERT] = "Insert",
    [UI_KEY_DELETE] = "Delete", [UI_KEY_HOME] = "Home", [UI_KEY_END] = "End", [UI_KEY_PAGEUP] = "Page Up",
    [UI_KEY_PAGEDOWN] = "Page Down", [UI_KEY_NUM_FMT] = "Num %s",
    [UI_PAD_SOUTH] = "Bottom button", [UI_PAD_EAST] = "Right button", [UI_PAD_WEST] = "Left button",
    [UI_PAD_NORTH] = "Top button", [UI_PAD_LSTICK] = "Left stick", [UI_PAD_RSTICK] = "Right stick",
    [UI_PAD_L] = "Left bumper", [UI_PAD_R] = "Right bumper", [UI_PAD_START] = "Start", [UI_PAD_BACK] = "Back",
    [UI_PAD_DPAD_LEFT] = "D-pad left", [UI_PAD_DPAD_UP] = "D-pad up", [UI_PAD_DPAD_RIGHT] = "D-pad right",
    [UI_PAD_DPAD_DOWN] = "D-pad down", [UI_PAD_ZL] = "Left trigger", [UI_PAD_ZR] = "Right trigger",
    [UI_PAD_LPADDLE1] = "Left back button", [UI_PAD_RPADDLE1] = "Right back button",
    [UI_PAD_LPADDLE2] = "Left back button 2", [UI_PAD_RPADDLE2] = "Right back button 2",
    [UI_PAD_CROSS] = "Cross", [UI_PAD_CIRCLE] = "Circle", [UI_PAD_SQUARE] = "Square", [UI_PAD_TRIANGLE] = "Triangle",

    [UI_MENU_MENU_LANG] = "Menu language", [UI_MENU_MENU_LANG_DESC] = "Language of this menu and the overlay.",
    [UI_MENU_MENU_LANG_AUTO] = "Automatic (from Windows)",

    [UI_MENU_ADV_WARNING] = "These settings are for testing and troubleshooting. Change them only when you know why.",
    [UI_MENU_GROUP_SCHED] = "Scheduling", [UI_MENU_GROUP_SHADERS] = "Shaders and pipelines",
    [UI_MENU_GROUP_TEXMEM] = "Textures and memory", [UI_MENU_GROUP_FIXES] = "Render fixes",
    [UI_MENU_GROUP_VULKAN] = "Vulkan", [UI_MENU_GROUP_DIAG] = "Diagnostics", [UI_MENU_GROUP_LOGS] = "Game logs",
    [UI_MENU_LOGGING] = "Runtime logging",
    [UI_MENU_LOGGING_DESC] = "Stops routine messages from being written to the log and console. Fatal and crash "
                             "reports remain available; performance tracing and input recording are separate.",
    [UI_MENU_DYN_DELTA] = "Skip unchanged Vulkan state",
    [UI_MENU_DYN_DELTA_DESC] = "Records only graphics pipeline state that changed since the previous draw. Turn off if a driver renders incorrectly.",
    [UI_MENU_ASYNC_PREEMPT] = "Virtual core preemption",
    [UI_MENU_ASYNC_PREEMPT_DESC] = "Lets a game thread interrupt another one on the same virtual core.",
    [UI_MENU_PREEMPT_OFF] = "Off", [UI_MENU_PREEMPT_ON] = "On", [UI_MENU_PREEMPT_INHERIT] = "Inheritance only",
    [UI_MENU_REPLAY_ASYNC] = "GPU frame prep on its own thread",
    [UI_MENU_REPLAY_ASYNC_DESC] = "Prepares frames for the GPU on a separate thread instead of the game thread. Adds up to one frame of latency.",
    [UI_MENU_TIMER_1MS] = "1 ms Windows timer",
    [UI_MENU_TIMER_1MS_DESC] = "Raises the system timer resolution to 1 ms for steadier frame pacing.",
    [UI_MENU_PROC_PRIO] = "Game process priority",
    [UI_MENU_PROC_PRIO_DESC] = "Windows only. Above normal lets the game win CPU time from background programs. Normal turns it off.",
    [UI_MENU_PRIO_ABOVE] = "Above normal", [UI_MENU_PRIO_NORMAL] = "Normal",
    [UI_MENU_LOCK_SPIN] = "Short wait on busy locks",
    [UI_MENU_LOCK_SPIN_DESC] = "A thread that finds a lock taken watches it for 20 microseconds before sleeping, which cuts thread switches. Off sleeps at once.",
    [UI_MENU_PIPE_WAIT] = "Waiting draw handling",
    [UI_MENU_PIPE_WAIT_DESC] = "Default keeps the current scheduling with a reserved worker for waiting draws; Old (draw) uses the previous scheduling.",
    [UI_MENU_PIPE_WAIT_DEFAULT] = "Default", [UI_MENU_PIPE_WAIT_DRAW] = "Old (draw)",
    [UI_MENU_PIPE_SKIP] = "Draws skipped while a pipeline builds",
    [UI_MENU_PIPE_SKIP_DESC] = "Which draws are dropped instead of waiting for their pipeline.",
    [UI_MENU_PIPE_SKIP_STRICT] = "Strict", [UI_MENU_PIPE_SKIP_ANY] = "Any",
    [UI_MENU_PIPE_SKIP_FULLSCREEN] = "Fullscreen passes",
    [UI_MENU_LIB_PREBUILD] = "Stage library prebuild",
    [UI_MENU_LIB_PREBUILD_DESC] = "Builds shader stage libraries ahead of time in the background.",
    [UI_MENU_LIB_PREBUILD_THREADS] = "Stage library prebuild threads",
    [UI_MENU_LIB_PREBUILD_THREADS_DESC] = "Threads used for the prebuild; Automatic picks a number from your CPU.",
    [UI_MENU_PIPE_PREBUILD] = "Pipeline prebuild",
    [UI_MENU_PIPE_PREBUILD_DESC] = "Builds known pipelines ahead of time.",
    [UI_MENU_PREWARM_XLATE] = "Translator prewarm",
    [UI_MENU_PREWARM_XLATE_DESC] = "Threads that translate known shaders at start; Automatic takes half the CPU threads, at most 16.",
    [UI_MENU_GPL] = "Graphics pipeline library",
    [UI_MENU_GPL_DESC] = "Uses the Vulkan pipeline library extension; turn off if your driver misbehaves with it.",
    [UI_MENU_ASTC] = "ASTC texture decoding", [UI_MENU_ASTC_DESC] = "Where compressed ASTC textures are decoded.",
    [UI_MENU_ASTC_AUTO] = "Automatic", [UI_MENU_ASTC_GPU] = "GPU shader", [UI_MENU_ASTC_NATIVE] = "Native",
    [UI_MENU_ASTC_CPU] = "CPU",
    [UI_MENU_MEMORY] = "GPU memory mode", [UI_MENU_MEMORY_DESC] = "How game memory is shared with the GPU.",
    [UI_MENU_MEMORY_AUTO] = "Automatic", [UI_MENU_MEMORY_IMPORT] = "Import", [UI_MENU_MEMORY_MIRROR] = "Mirror",
    [UI_MENU_MEMORY_VERIFY] = "Verify",
    [UI_MENU_TEX_ALIAS] = "Texture aliasing", [UI_MENU_TEX_ALIAS_DESC] = "A new texture created over a live texture's memory starts with that content instead of empty.",
    [UI_MENU_TEX_VRAM_PRESSURE] = "Texture memory limit", [UI_MENU_TEX_VRAM_PRESSURE_DESC] = "Percent of video memory above which textures the game released are dropped (they come back from storage when used again). 0 keeps them.",
    [UI_MENU_ASTC_BC] = "Compress ASTC to BC3", [UI_MENU_ASTC_BC_DESC] = "With the GPU decoder: re-encodes decoded ASTC textures to BC3, a quarter of the video memory. For GPUs with 4 GB or less; textures look slightly blockier.",
    [UI_MENU_LOD_GUARD] = "LOD guard", [UI_MENU_LOD_GUARD_DESC] = "Prevents objects flashing in the wrong place or a flat far field for a frame, by waiting for the game to finish rewriting level-of-detail data before the GPU reads it.",
    [UI_MENU_FIX_C0] = "Constant buffer fix",
    [UI_MENU_FIX_C0_DESC] = "Fills the driver-reserved constant bank c0 (storage sizes, dispatch size, point size, base instance) instead of reading zeros.",
    [UI_MENU_FIX_ZERO] = "Zero new GPU memory",
    [UI_MENU_FIX_ZERO_DESC] = "New GPU memory pools start zero-filled, as Switch memory does.",
    [UI_MENU_BIND_SKIP] = "Skip repeated binds",
    [UI_MENU_BIND_SKIP_DESC] = "Optimisation: skips bindings that did not change.",
    [UI_MENU_SHADER_MEMO] = "Shader memo", [UI_MENU_SHADER_MEMO_DESC] = "Optimisation: remembers shader lookups.",
    [UI_MENU_PIPE_MEMO] = "Pipeline memo", [UI_MENU_PIPE_MEMO_DESC] = "Optimisation: reuses the previous draw's pipeline when its state repeats.",
    [UI_MENU_TEX_MEMO] = "Texture binding memo", [UI_MENU_TEX_MEMO_DESC] = "Optimisation: remembers texture descriptors between draws.",
    [UI_MENU_DESC_TEMPLATE] = "Descriptor templates",
    [UI_MENU_DESC_TEMPLATE_DESC] = "Optimisation: updates descriptors in bulk.",
    [UI_MENU_PUSH_SKIP] = "Skip repeated push constants",
    [UI_MENU_PUSH_SKIP_DESC] = "Optimisation: skips push constants that did not change.",
    [UI_MENU_SPLIT_DRAWS] = "Early GPU submission",
    [UI_MENU_SPLIT_DRAWS_DESC] = "Submits GPU work in parts every N draws between passes so the GPU starts earlier; "
        "0 turns it off. Off by default while run-ahead is on: a part's memory snapshot can race the GPU.",
    [UI_MENU_VK_VALIDATION] = "Validation layer",
    [UI_MENU_VK_VALIDATION_DESC] = "Checks every Vulkan call and slows the game down a lot.",
    [UI_MENU_VK_VALIDATION_MISSING] = "The validation layer is not installed.",
    [UI_MENU_VK_DYN_VERTEX] = "Dynamic vertex state",
    [UI_MENU_VK_DYN_VERTEX_DESC] = "Forces dynamic vertex input on or off; the default depends on the GPU.",
    [UI_MENU_VK_DYN_A2C] = "Dynamic alpha to coverage",
    [UI_MENU_VK_DYN_A2C_DESC] = "Forces dynamic alpha to coverage on or off. Default: off on AMD's driver for RDNA 2 and "
                                "older, which draws characters black with it, on elsewhere.",
    [UI_MENU_VK_STATIC_COLOR] = "AMD black geometry workaround",
    [UI_MENU_VK_STATIC_COLOR_DESC] = "Fixes the all black gemotery pass, where the player and terrain is all black for AMD GPU users. Experimental; may not work on every GPU.",
    [UI_MENU_VK_SUBGROUP_PIN] = "Pin subgroup size", [UI_MENU_VK_SUBGROUP_PIN_DESC] = "Fixes the shader subgroup size.",
    [UI_MENU_TRACE] = "Performance log", [UI_MENU_TRACE_DESC] = "Writes frame timings to a file.",
    [UI_MENU_FLIGHT] = "Flight recorder",
    [UI_MENU_FLIGHT_DESC] = "Keeps a short history and saves it when a frame freezes.",
    [UI_MENU_FLIGHT_SPIKE_MS] = "Freeze threshold (ms)",
    [UI_MENU_FLIGHT_SPIKE_MS_DESC] = "Frame time that counts as a freeze.",
    [UI_MENU_INPUT_RECORD] = "Input recording",
    [UI_MENU_INPUT_RECORD_DESC] = "Writes your inputs to a file for bug reports.",
    [UI_MENU_OPEN_LOG] = "Open log folder", [UI_MENU_OPEN_LOG_DESC] = "Opens the game's log folder outside the game.",
    [UI_MENU_OPEN_LOG_DONE] = "Opened", [UI_MENU_LOGS_HELP] = "When runtime logging is on, the game writes its log "
        "files to this folder. Open it to view or copy the logs while the game continues running.",
    [UI_MENU_LOG_PATH] = "Log folder:", [UI_MENU_LOG_PATH_UNAVAILABLE] = "The log folder location is unavailable.",
    [UI_MENU_COPY_INFO] = "Copy system info",
    [UI_MENU_COPY_INFO_DESC] = "Copies GPU, driver, CPU, RAM and changed settings to the clipboard.",
    [UI_MENU_COPY_INFO_DONE] = "Copied", [UI_MENU_ACTION_FAILED] = "did not work",
    [UI_MENU_RESET] = "Reset all settings to defaults", [UI_MENU_RESET_DESC] = "Applies to every tab.",
    [UI_MENU_RESET_CONFIRM] = "Reset every setting to its default?", [UI_MENU_RESET_YES] = "Reset",
    [UI_MENU_RESET_NO] = "Cancel",

    [UI_MENU_OV_FPS] = "%.0f FPS", [UI_MENU_OV_FRAME_MS] = "%.1f ms", [UI_MENU_OV_GAME_PCT] = "game %.0f%%",
    [UI_MENU_OV_MAX_MS] = "max %.1f ms",
    [UI_MENU_OV_GPU] = "GPU", [UI_MENU_OV_CPU] = "CPU", [UI_MENU_OV_RAM] = "RAM", [UI_MENU_OV_VRAM] = "VRAM",
    [UI_MENU_OV_TEMP] = "Temperature", [UI_MENU_OV_POWER] = "Power", [UI_MENU_OV_CLOCK] = "Clock",
    [UI_MENU_OV_NONE] = "-",
    [UI_MENU_OV_REPLAY] = "GPU frame prep", [UI_MENU_OV_GPU_TIME] = "GPU busy per frame",
    [UI_MENU_OV_PIPE_WAIT] = "Pipeline waits",
    [UI_MENU_OV_SHADER_WAIT] = "Shader waits", [UI_MENU_OV_TEX_UPLOADS] = "Texture uploads",
    [UI_MENU_OV_FMT_PCT] = "%.0f%%", [UI_MENU_OV_FMT_TEMP] = "%.0f °C", [UI_MENU_OV_FMT_POWER] = "%.0f W",
    [UI_MENU_OV_FMT_MHZ] = "%.0f MHz", [UI_MENU_OV_FMT_GB] = "%.1f GB", [UI_MENU_OV_FMT_GB_OF] = "/ %.1f GB",
    [UI_MENU_OV_GAME_GB] = "game %.1f GB", [UI_MENU_OV_FMT_MS] = "%.2f ms", [UI_MENU_OV_PER_FRAME] = "%.1f per frame",
    [UI_MENU_OV_WINDOW] = "Window", [UI_MENU_OV_OUTPUT] = "Game image",
    [UI_MENU_OV_SCALING] = "Presentation scaling", [UI_MENU_OV_RECONSTRUCTION] = "Temporal reconstruction",
    [UI_MENU_OV_LIMIT] = "Frame limit", [UI_MENU_OV_PRESENT] = "Presentation",
    [UI_MENU_OV_BUILD] = "PokiNative (%s) %s Build",
    [UI_MENU_OV_FMT_SIZE] = "%ux%u",
    [UI_MENU_OV_FMT_FSR] = "AMD FSR 1 shader v%s, sharpness %d%%", [UI_MENU_OV_SCALE_NONE] = "none (1:1)",
    [UI_MENU_OV_SCALE_BILINEAR] = "bilinear",
    [UI_MENU_OV_RECONSTRUCTION_NONE] = "not active",
    [UI_MENU_OV_FMT_NOT_RESOLVED] = "%s selected; no successful resolve last frame",
    [UI_SAVES_TITLE] = "SAVES",
    [UI_SAVES_SLOT] = "Save %d",
    [UI_SAVES_EMPTY] = "Empty",
    [UI_SAVES_CURRENT] = "playing now",
    [UI_SAVES_SAVED] = "saved %s",
    [UI_SAVES_HINT] = "Choose an empty slot to start a new game. Select a save to manage it.",
    [UI_SAVES_LOAD] = "Load this save",
    [UI_SAVES_NEW_GAME] = "Start a new game here",
    [UI_SAVES_COPY] = "Copy my last save here",
    [UI_SAVES_RENAME] = "Name",
    [UI_SAVES_CANCEL] = "Cancel",
    [UI_SAVES_LOAD_CONFIRM] = "Load %s? The game restarts. Progress since your last save is lost.",
    [UI_SAVES_NEW_CONFIRM] = "Start a new game in %s? The game restarts. Progress since your last save is lost.",
    [UI_SAVES_COPY_CONFIRM] = "Copy your last save to %s?",
    [UI_SAVES_COPY_OVER] = "Copy your last save to %s? The save there is replaced (it stays in that save's backups).",
    [UI_SAVES_COPIED] = "Copied to %s.",
    [UI_SAVES_COPY_FAILED] = "Copying failed; nothing changed.",
    [UI_SAVES_CONTINUE] = "Continue: %s",
    [UI_SAVES_CONTROLS] = "Controls",
    [UI_SAVES_OPEN] = "Savegames",
    [UI_SAVES_DELETE] = "Delete save",
    [UI_SAVES_RESTORE] = "Restore deleted save",
    [UI_SAVES_AVAILABLE] = "Empty · Restore available",
    [UI_SAVES_DELETE_CONFIRM] = "Delete %s? A backup will be kept. You can restore it while this slot is empty.",
    [UI_SAVES_RESTORE_CONFIRM] = "Restore the last save deleted from %s?",
    [UI_SAVES_RESTART] = "The game will restart. Unsaved progress will be lost.",
    [UI_SAVES_DELETED] = "Save deleted. Select the empty slot to restore it.",
    [UI_SAVES_RESTORED] = "Save restored.",
    [UI_SAVES_FAILED] = "Could not update the save. Wait for saving to finish and check folder permissions.",
};

static const char *const text_ru[UI_TEXT_COUNT] = {
    [UI_SAVES_TITLE] = "СОХРАНЕНИЯ", [UI_SAVES_OPEN] = "Сохранения", [UI_SAVES_SLOT] = "Ячейка %d",
    [UI_SAVES_EMPTY] = "Пусто", [UI_SAVES_CURRENT] = "текущая", [UI_SAVES_SAVED] = "сохранено %s",
    [UI_SAVES_HINT] = "Для новой игры выберите пустую ячейку. Для управления выберите сохранение.",
    [UI_SAVES_LOAD] = "Загрузить", [UI_SAVES_NEW_GAME] = "Начать новую игру",
    [UI_SAVES_COPY] = "Скопировать сюда текущее сохранение", [UI_SAVES_RENAME] = "Название",
    [UI_SAVES_CANCEL] = "Отмена", [UI_SAVES_CONTINUE] = "Продолжить: %s", [UI_SAVES_CONTROLS] = "Управление",
    [UI_SAVES_LOAD_CONFIRM] = "Загрузить %s? Игра перезапустится. Несохранённый прогресс будет потерян.",
    [UI_SAVES_NEW_CONFIRM] = "Начать новую игру (%s)? Игра перезапустится. Несохранённый прогресс будет потерян.",
    [UI_SAVES_COPY_CONFIRM] = "Скопировать текущее сохранение в %s?",
    [UI_SAVES_COPY_OVER] = "Заменить %s текущим сохранением? Прежняя версия останется в резервных копиях.",
    [UI_SAVES_COPIED] = "Скопировано: %s.", [UI_SAVES_COPY_FAILED] = "Не удалось скопировать сохранение.",
    [UI_SAVES_DELETE] = "Удалить сохранение", [UI_SAVES_RESTORE] = "Восстановить сохранение",
    [UI_SAVES_AVAILABLE] = "Пусто · Доступно восстановление",
    [UI_SAVES_DELETE_CONFIRM] = "Удалить сохранение (%s)? Резервную копию можно восстановить, пока ячейка пуста.",
    [UI_SAVES_RESTORE_CONFIRM] = "Восстановить последнее удалённое сохранение (%s)?",
    [UI_SAVES_RESTART] = "Игра перезапустится. Несохранённый прогресс будет потерян.",
    [UI_SAVES_DELETED] = "Сохранение удалено. Для восстановления выберите пустую ячейку.",
    [UI_SAVES_RESTORED] = "Сохранение восстановлено.",
    [UI_SAVES_FAILED] = "Не удалось изменить сохранение. Дождитесь окончания записи и проверьте права доступа.",
    [UI_MENU_KEYS] = "%s Меню\nF10 Производительность\nF11 Полный экран%s",
    [UI_MENU_STATE_KEYS] = "\nF5 Сохранить состояние (экспериментально)\nF7 Загрузить состояние (экспериментально)",
    [UI_MENU_INPUT_KEYS] = "\nF2 Запись ввода\nF3 Повтор ввода",
    SWKBD("Ввод текста", "Введите имя", "Лошадь", "ОК", "Отмена", "Контроллер: A — ОК, B — отмена"),

    [UI_MENU_TITLE] = "Настройки",
    [UI_MENU_TAB_SCREEN] = "Графика", [UI_MENU_TAB_GAME] = "Игра", [UI_MENU_TAB_SOUND] = "Звук",
    [UI_MENU_TAB_CONTROLS] = "Управление", [UI_MENU_TAB_MENU] = "Меню", [UI_MENU_TAB_ADVANCED] = "Дополнительно",
    [UI_MENU_TAB_DEVELOPER] = "Разработчик",
    [UI_MENU_TAB_LOGS] = "Журналы", [UI_MENU_TAB_HINT] = "%s  |  Q / E или L1 / R1: сменить вкладку",
    [UI_MENU_CONTROLS_ONLY] = "Только управление (MENU_LOCK=1)",
    [UI_MENU_CONTINUE] = "Продолжить", [UI_MENU_QUIT] = "Выйти из игры",
    [UI_MENU_QUIT_CONFIRM] = "Выйти из игры? Прогресс после последнего сохранения будет потерян.",
    [UI_MENU_ON] = "Вкл.", [UI_MENU_OFF] = "Выкл.", [UI_MENU_AUTO] = "Автоматически",
    [UI_MENU_DEFAULT_MARK] = "по умолчанию",
    [UI_MENU_AFTER_RESTART] = "после перезапуска", [UI_MENU_SET_BY_ENV] = "задано переменной окружения",
    [UI_MENU_SAVE_FAILED] = "не удалось сохранить настройки",
    [UI_MENU_VERSION] = "PokiNative %s, игра %s",

    [UI_MENU_FULLSCREEN] = "Полный экран", [UI_MENU_FULLSCREEN_DESC] = "Игра на весь экран; F11 переключает режим.",
    [UI_MENU_WINDOW_SIZE] = "Размер окна", [UI_MENU_WINDOW_SIZE_DESC] = "Размер окна игры вне полноэкранного режима.",
    [UI_MENU_WINDOW_SIZE_CUSTOM] = "Другой",
    [UI_MENU_PRESENT] = "Вывод кадров", [UI_MENU_PRESENT_DESC] = "Как готовые кадры попадают на экран.",
    [UI_MENU_PRESENT_MAILBOX] = "Mailbox", [UI_MENU_PRESENT_VSYNC] = "Вертикальная синхронизация",
    [UI_MENU_PRESENT_IMMEDIATE] = "Без ожидания",
    [UI_MENU_PRESENT_IN_USE] = "сейчас: %s",
    [UI_MENU_GPU] = "Видеокарта", [UI_MENU_GPU_DESC] = "Устройство Vulkan, которое рисует игру.",
    [UI_MENU_GPU_AUTO] = "Автоматически",
    [UI_MENU_PERF_OVERLAY] = "Индикатор производительности",
    [UI_MENU_PERF_OVERLAY_DESC] = "Частота кадров в правом верхнем углу. «Полный» добавляет время кадров с графиком, "
                                  "загрузку ЦП, GPU и памяти, температуры и ожидания потока отрисовки. F10 переключает "
                                  "режимы.",
    [UI_MENU_PERF_OFF] = "Выкл.", [UI_MENU_PERF_FPS] = "FPS", [UI_MENU_PERF_FULL] = "Полный",
    [UI_PERF_LINE_FPS] = "%.0f к/с",
    [UI_MENU_GRAPHICS] = "Разрешение и пропорции",
    [UI_MENU_GROUP_DISPLAY] = "Экран и вывод", [UI_MENU_GROUP_SCALING] = "Масштабирование картинки",
    [UI_MENU_GROUP_TEMPORAL] = "Временное масштабирование", [UI_MENU_GROUP_FRAMEGEN] = "Генерация кадров",
    [UI_MENU_GROUP_DETAIL] = "Детализация и освещение",
    [UI_MENU_OUTPUT_RES] = "Разрешение игры",
    [UI_MENU_OUTPUT_RES_DESC] = "Размер, в котором игра рисует картинку и интерфейс. Выше 1920 × 1080 игре нужно больше "
                                "видеопамяти и времени GPU. Более широкий размер (21:9) расширяет обзор камеры и "
                                "переносит интерфейс в углы экрана, более высокий (16:10, Steam Deck) переносит его к "
                                "верхнему и нижнему краям. Необычные пропорции и высокое разрешение экспериментальны "
                                "и зависят от подходящих патчей отрисовки.",
    [UI_MENU_RENDER_SCALE] = "Масштаб 3D-отрисовки",
    [UI_MENU_RENDER_SCALE_DESC] = "Размер 3D-сцены относительно разрешения игры; FSR игры доводит её до этого размера. "
                                  "Выше 100 % сглаживает лесенки на краях (суперсэмплинг) ценой большой нагрузки на GPU.",
    [UI_MENU_RENDER_SCALE_GAME] = "Как в игре (83 %)",
    [UI_MENU_UPSCALER] = "Масштабирование под окно",
    [UI_MENU_UPSCALER_DESC] = "Как картинка растягивается, когда окно больше разрешения игры. FSR сохраняет края и "
                              "детали чётче билинейного.",
    [UI_MENU_UPSCALER_FSR] = "AMD FSR 1", [UI_MENU_UPSCALER_BILINEAR] = "Билинейное",
    [UI_MENU_ASPECT] = "Форма картинки",
    [UI_MENU_ASPECT_DESC] = "Когда форма окна отличается от разрешения игры (картинка 16:9 на экране 21:9): сохранить "
                            "форму картинки с чёрными полосами или растянуть её на всё окно.",
    [UI_MENU_ASPECT_FIT] = "Чёрные полосы", [UI_MENU_ASPECT_STRETCH] = "Растянуть",
    [UI_MENU_LOD] = "Детализация вдали",
    [UI_MENU_LOD_DESC] = "Деревья, камни и здания дольше сохраняют подробные модели на расстоянии (LOD-смещение игры). Действует после перезапуска.",
    [UI_MENU_LOD_BIAS] = "Уровень детализации",
    [UI_MENU_LOD_BIAS_DESC] = "Насколько подробнее дальние модели при включённой «Детализации вдали»: 0 — как в игре, рекомендуется -4; ниже -4 почти ничего не меняет, а очень низкие значения скрывают близкие объекты.",
    [UI_MENU_ANISO] = "Фильтрация текстур",
    [UI_MENU_ANISO_DESC] = "Анизотропная фильтрация: земля, дороги и крыши под углом остаются чёткими вдали. Почти не нагружает GPU. Действует после перезапуска.",
    [UI_MENU_FOV] = "Поле зрения",
    [UI_MENU_FOV_DESC] = "Сколько мира показывает камера, в процентах от игрового. Только для версии игры 1.4.3.",
    [UI_MENU_SHARPNESS] = "Резкость FSR",
    [UI_MENU_SHARPNESS_DESC] = "Повышение резкости после масштабирования FSR; 0 выключает его.",
    [UI_MENU_DLAA] = "NVIDIA DLAA / DLSS", [UI_MENU_DLAA_DESC] = "Использует NVIDIA DLAA в разрешении игры или DLSS "
        "в выбранном разрешении вывода. Нужны видеокарта RTX и nvngx_dlss.dll от NVIDIA; без них функция не работает.",
    [UI_MENU_FSR2] = "AMD FSR 2", [UI_MENU_FSR2_DESC] = "Временное масштабирование для совместимых видеокарт AMD, "
        "NVIDIA и Intel. Выключите, чтобы использовать обработку изображения игры или DLAA / DLSS.",
    [UI_MENU_FSR3] = "AMD FSR 3.1.4", [UI_MENU_FSR3_DESC] = "Экспериментальное временное масштабирование Vulkan; "
        "генерация кадров — отдельная настройка. Векторы движения объектов ограничены.",
    [UI_MENU_DLSS_OUT] = "Вывод DLSS", [UI_MENU_DLSS_OUT_DESC] = "Разрешение игры использует DLAA; размер окна — "
        "DLSS; 4K рисует изображение выше размера окна и требует больше времени GPU и видеопамяти. Генерация кадров "
        "всегда использует размер окна.",
    [UI_MENU_FSR2_OUT] = "Вывод FSR 2", [UI_MENU_FSR2_OUT_DESC] = "Разрешение игры или размер окна для AMD FSR 2.",
    [UI_MENU_FSR3_OUT] = "Вывод FSR 3", [UI_MENU_FSR3_OUT_DESC] = "Разрешение игры или размер окна для AMD FSR 3.1.4.",
    [UI_MENU_DLAA_PRESET] = "Модель DLSS", [UI_MENU_DLAA_PRESET_DESC] = "CNN стабильнее; Transformer резче, но может "
        "размазывать движение. Действует после перезапуска.",
    [UI_MENU_DLSS_CNN] = "CNN (стабильная)", [UI_MENU_DLSS_TRANSFORMER] = "Transformer (резче)",
    [UI_MENU_FRAMEGEN] = "Генерация кадров DLSS", [UI_MENU_FRAMEGEN_DESC] = "Создаёт дополнительные отображаемые кадры. "
        "Нужны совместимая NVIDIA RTX и Streamline; для 3x и 4x нужна RTX 50. Добавляет задержку и не ускоряет симуляцию игры.",
    [UI_MENU_FRAMEGEN_2X] = "2x (DLSS)", [UI_MENU_FRAMEGEN_3X] = "3x (RTX 50)", [UI_MENU_FRAMEGEN_4X] = "4x (RTX 50)",
    [UI_MENU_FSR3_FRAMEGEN] = "Генерация кадров AMD FSR 3", [UI_MENU_FSR3_FRAMEGEN_2X] = "2x (AMD FSR 3)",
    [UI_MENU_FSR3_FRAMEGEN_DESC] = "Экспериментальная интерполяция Vulkan для совместимых видеокарт AMD, NVIDIA и "
        "Intel. Режим 2x создаёт один интерполированный кадр на каждый кадр игры. Добавляет задержку и может давать "
        "артефакты. Требуется перезапуск; при отсутствии входных данных или интерполяции используется обычный вывод. "
        "Несовместима с DLSS Frame Generation и включает VSync.",
    [UI_MENU_AO] = "Затенение контакта", [UI_MENU_AO_DESC] = "Добавляет контактные тени; высокие уровни сильнее нагружают GPU.",
    [UI_MENU_INDIRECT_LIGHT] = "Отражённый свет", [UI_MENU_INDIRECT_LIGHT_DESC] = "Добавляет отражённый свет; высокие "
        "уровни сильнее нагружают GPU.",
    [UI_MENU_SHADOW_RES] = "Разрешение теней солнца", [UI_MENU_SHADOW_RES_DESC] = "Высокое разрешение требует больше "
        "видеопамяти и времени GPU. Отключение убирает тени солнца.",
    [UI_MENU_SHADOW_ORIGINAL] = "Исходное (1024 x 1024)", [UI_MENU_SHADOW_2X] = "2x (2048 x 2048)",
    [UI_MENU_SHADOW_3X] = "3x (3072 x 3072)", [UI_MENU_SHADOW_4X] = "4x (4096 x 4096)",
    [UI_MENU_QUALITY_LOW] = "Низкое", [UI_MENU_QUALITY_MEDIUM] = "Среднее", [UI_MENU_QUALITY_HIGH] = "Высокое",
    [UI_MENU_COLOR] = "Цвет",
    [UI_MENU_COLOR_PRESET] = "Цветовой профиль",
    [UI_MENU_COLOR_PRESET_DESC] = "Задаёт четыре значения ниже. «Яркий»: больше контраста и насыщенности, тени немного "
                                  "светлее (для OLED-экранов). «Чёткость»: немного больше контраста, насыщенности и "
                                  "яркости. Изменение любого значения делает профиль «Своим». Интерфейс игры меняется "
                                  "вместе с картинкой, это меню — нет.",
    [UI_MENU_COLOR_DEFAULT] = "Как в игре", [UI_MENU_COLOR_VIVID] = "Яркий (OLED)", [UI_MENU_COLOR_CLARITY] = "Чёткость",
    [UI_MENU_COLOR_CUSTOM] = "Свой",
    [UI_MENU_COLOR_BRIGHTNESS] = "Яркость", [UI_MENU_COLOR_BRIGHTNESS_DESC] = "Прибавляется к каждому цвету; 0 — без изменений.",
    [UI_MENU_COLOR_CONTRAST] = "Контраст",
    [UI_MENU_COLOR_CONTRAST_DESC] = "Отдаляет цвета от среднего серого (выше 100 %) или приближает к нему; 100 % — без "
                                    "изменений.",
    [UI_MENU_COLOR_SATURATION] = "Насыщенность",
    [UI_MENU_COLOR_SATURATION_DESC] = "Сила цвета относительно серого; 100 % — без изменений.",
    [UI_MENU_COLOR_GAMMA] = "Гамма",
    [UI_MENU_COLOR_GAMMA_DESC] = "Ниже 1 осветляет тёмные и средние тона, выше 1 затемняет их; 1 — без изменений.",

    [UI_MENU_FPS_LIMIT] = "Ограничение частоты кадров",
    [UI_MENU_FPS_LIMIT_DESC] = "Наибольшее число кадров в секунду. Выше 60 — экспериментальный режим, нужна «Скорость "
                               "игры по часам».",
    [UI_MENU_FPS_30] = "30 FPS", [UI_MENU_FPS_40] = "40 FPS", [UI_MENU_FPS_45] = "45 FPS",
    [UI_MENU_FPS_60] = "60 FPS", [UI_MENU_FPS_90] = "90 FPS", [UI_MENU_FPS_120] = "120 FPS", [UI_MENU_FPS_144] = "144 FPS",
    [UI_MENU_FPS_DISPLAY] = "Как у монитора", [UI_MENU_FPS_DISPLAY_HZ] = "Как у монитора (%.0f Гц)",
    [UI_MENU_REALTIME] = "Скорость игры по часам",
    [UI_MENU_REALTIME_DESC] = "Игра идёт по реальному времени, медленный кадр её не замедляет.",
    [UI_MENU_CLOTH_REALTIME] = "Ткань по часам",
    [UI_MENU_CLOTH_REALTIME_DESC] = "Ткань и волосы тоже идут по реальному времени.",
    [UI_MENU_HIGHFPS_FIX] = "Исправления для высокого FPS",
    [UI_MENU_HIGHFPS_FIX_DESC] = "Исправляет физику, которая ломается при частоте выше 30 кадров в секунду, и объекты, которые выше 60 остаются полупрозрачными или невидимыми.",
    [UI_MENU_GAME_LANG] = "Язык игры", [UI_MENU_GAME_LANG_DESC] = "Язык текста и озвучки игры.",
    [UI_MENU_GAME_LANG_AUTO] = "Автоматически",
    [UI_MENU_OPERATION_MODE] = "Режим консоли",
    [UI_MENU_OPERATION_MODE_DESC] = "Игра считает, что консоль в док-станции или в портативном режиме.",
    [UI_MENU_MODE_DOCKED] = "В док-станции", [UI_MENU_MODE_HANDHELD] = "Портативный",
    [UI_MENU_ASSUME_FOCUS] = "Работать без фокуса",
    [UI_MENU_ASSUME_FOCUS_DESC] = "Включено (по умолчанию): игра идёт, пока вы в другом окне, а клавиатура не "
                                  "действует, пока окно не вернётся на передний план. Выключено: игра встаёт на паузу, "
                                  "когда окно теряет фокус, как на Switch при нажатии Home; прерванная так загрузка "
                                  "может остановиться насовсем.",
    [UI_MENU_GROUP_GAME] = "Игра",
    [UI_MENU_TAB_DISTANCE] = "Дальность",
    [UI_MENU_DIST_PRESET] = "Профиль",
    [UI_MENU_DIST_PRESET_DESC] = "Изменения действуют без перезапуска. «Как в игре» возвращает исходные значения. «Рекомендуемый» (по умолчанию) улучшает вид вдали и сохраняет исходные настройки людей и покемонов. «Ультра» выставляет максимум и может снизить частоту кадров.\n\n«Свой» возвращает последние ручные настройки текущего сеанса.",
    [UI_MENU_DIST_ORIGINAL] = "Как в игре",
    [UI_MENU_DIST_ORIGINAL_DEFAULT] = "Как в игре (по умолчанию)",
    [UI_MENU_DIST_RECOMMENDED] = "Рекомендуемый",
    [UI_MENU_DIST_ULTRA] = "Ультра",
    [UI_MENU_GROUP_WORLD] = "Мир",
    [UI_MENU_GROUP_CLOD] = "Объединённые модели (CLOD)",
    [UI_MENU_POP_ZERO] = "0 (для тестов)",
    [UI_MENU_TREE_DETAIL] = "Дальность детализации деревьев",
    [UI_MENU_TREE_DETAIL_DESC] = "Ветки и листья сохраняют форму на большем расстоянии.\n\nПроизводительность: больше геометрии для GPU.\n\nТехнически: множитель порогов смены моделей деревьев на местности. При 3x порог 50 м станет 150 м.\n\nПо умолчанию: 3x.",
    [UI_MENU_TREE_VIEW] = "Дальность видимости деревьев",
    [UI_MENU_TREE_VIEW_DESC] = "Показывает деревья дальше в уже загруженных областях.\n\nПроизводительность: больше нагрузки на CPU и GPU.\n\nТехнически: при 1x предел видимости равен 800 м плюс радиус группы. Дальность зависит от загрузки области.\n\nПо умолчанию: 1x.",
    [UI_MENU_ITEM_VIEW] = "Дальность видимости предметов",
    [UI_MENU_ITEM_VIEW_DESC] = "Показывает покеболы с предметами и лучи света издалека. Дальность подбора не меняется.\n\nПроизводительность: больше эффектов повышает нагрузку на GPU.\n\nТехнически: при 2x предметы появляются на расстоянии 110 м вместо 55 м.\n\nПо умолчанию: 2x.",
    [UI_MENU_CLOD_DETAIL] = "Дальность детализации групп",
    [UI_MENU_CLOD_DETAIL_DESC] = "Показывает отдельные части скал, зданий и мостов издалека. При приближении форма горы меняется менее заметно.\n\nПроизводительность: отрисовка отдельных частей может увеличить нагрузку на CPU и GPU.\n\nТехнически: множитель расстояний переключения при приближении и удалении для каждой группы. При 1.5x порог 480 м станет 720 м. Если модель не загружена, действуют исходные пороги. Загрузка и детализация отдельных моделей регулируются отдельно.\n\nПо умолчанию: 1.5x.",
    [UI_MENU_GROUP_PEOPLE] = "Люди",
    [UI_MENU_GROUP_POKEMON] = "Покемоны",
    [UI_MENU_TERRAIN_DETAIL] = "Дальность детализации рельефа",
    [UI_MENU_TERRAIN_DETAIL_DESC] = "На каком расстоянии земля, холмы и скалы сохраняют точную форму. При высоких значениях дальний рельеф выглядит менее сглаженным и размытым.\n\nПроизводительность: GPU, так как рисуется больше треугольников земли, и немного CPU.\n\nТехнически: земля состоит из плиток, которые вблизи камеры делятся на меньшие. Параметр умножает расстояние, на котором делится каждый уровень.\n\nПо умолчанию: 2x.",
    [UI_MENU_CLIFF_DETAIL] = "Дальность детализации скал и гор",
    [UI_MENU_CLIFF_DETAIL_DESC] = "Сохраняет детализацию крупных моделей вдали, в том числе больших зданий. Не ускоряет их появление.\n\nПроизводительность: больше треугольников повышает нагрузку на GPU.\n\nТехнически: меняет дальность переключения LOD по радиусу ограничивающей сферы. L: от 60 до 200 м, XL: от 200 до 350 м, XXL: от 350 до 1000 м. Верхняя граница не включается.\n\nПо умолчанию: 2x.",
    [UI_MENU_OBJECT_DETAIL] = "Дальность детализации объектов",
    [UI_MENU_OBJECT_DETAIL_DESC] = "Сохраняет детализацию камней, заборов и небольших скал вдали. Не ускоряет их появление.\n\nПроизводительность: больше треугольников повышает нагрузку на GPU.\n\nТехнически: меняет дальность переключения LOD для моделей без класса и по радиусу ограничивающей сферы. XXS: до 2 м, XS: 2–5 м, S: 5–25 м, M: 25–60 м. Верхняя граница не включается.\n\nПо умолчанию: 2x.",
    [UI_MENU_OBJECT_VIEW] = "Дальность видимости объектов",
    [UI_MENU_OBJECT_VIEW_LARGER] = "Крупные раньше",
    [UI_MENU_OBJECT_VIEW_FAR] = "Ещё раньше",
    [UI_MENU_OBJECT_VIEW_DESC] = "Крупные объекты появляются раньше при приближении. «Выкл.» сохраняет исходную дальность. Для групп деревьев есть отдельная настройка.\n\nПроизводительность: загрузка объектов требует ресурсов CPU и памяти.\n\nТехнически: для подходящих объектов с дальностью 110 м новый порог зависит от радиуса модели. «Ещё раньше» повышает этот порог на 50%.\n\nПо умолчанию: Крупные раньше.",
    [UI_MENU_GROUP_POPULATION] = "Правила для покемонов",
    [UI_MENU_GROUP_PERFORMANCE] = "Производительность и совместимость",
    [UI_MENU_GROUP_PERFORMANCE_PRESETS] = "Профили производительности",
    [UI_MENU_PRESET_BALANCED] = "Применить «Баланс»",
    [UI_MENU_PRESET_BALANCED_DESC] = "Исходные тени, низкие настройки экранного освещения, агрессивное снижение подёргиваний и стандартное опережение.",
    [UI_MENU_PRESET_PERFORMANCE] = "Применить «Производительность»",
    [UI_MENU_PRESET_PERFORMANCE_DESC] = "Выключает солнечные тени и экранное освещение; агрессивное снижение подёргиваний и стандартное опережение.",
    [UI_MENU_PRESET_QUALITY] = "Применить «Качество»",
    [UI_MENU_PRESET_QUALITY_DESC] = "Тени 3072 пикселя и высокие настройки экранного освещения; может снизить FPS.",
    [UI_MENU_PRESET_NOTE] = "Изменения сохраняются автоматически. Разрешение, масштабирование, DLSS/DLAA, FPS и генерация "
                            "кадров не меняются; настройки из переменных окружения остаются без изменений.",
    [UI_MENU_GROUP_AUDIO] = "Звук", [UI_MENU_GROUP_MENU] = "Меню",
    [UI_MENU_POPULATION] = "Количество диких покемонов", [UI_MENU_POPULATION_DESC] = "Ограничивает число диких покемонов рядом. При 0 они исчезают и новые не появляются. Размещённые вручную покемоны и сюжетные встречи могут остаться.\n\nПроизводительность: больше покемонов повышает нагрузку на CPU.\n\nТехнически: при лимите выше 15 автоматическая дальность появления возрастает с 40 до 60 м.\n\nПо умолчанию: 15 (Switch).",
    [UI_MENU_POP_SWITCH] = "15 (Switch)", [UI_MENU_POP_SWITCH2] = "40 (Switch 2)",
    [UI_MENU_POP_ENHANCED] = "80 (Повышенный)", [UI_MENU_POP_EXTREME] = "120 (Максимум)",
    [UI_MENU_PEOPLE_SHOWN] = "Лимит горожан", [UI_MENU_PEOPLE_SHOWN_DESC] = "Ограничивает число одновременно загруженных моделей стоящих горожан. Чтобы видеть больше людей в оживлённых городах, увеличьте лимит и дальность видимости.\n\nПроизводительность: высокий лимит повышает нагрузку на CPU и память.\n\nПо умолчанию: 12.",
    [UI_MENU_PEOPLE_DETAIL] = "Дальность детализации людей", [UI_MENU_PEOPLE_DETAIL_DESC] = "Сохраняет детализацию людей вдали. Дальность появления не меняется.\n\nПроизводительность: много детальных моделей повышают нагрузку на GPU.\n\nТехнически: задаёт минимальную дальность самой подробной модели. Более высокие пороги из модов сохраняются.\n\nПо умолчанию: 8 м.",
    [UI_MENU_PEOPLE_VIEW] = "Дальность видимости людей",
    [UI_MENU_PEOPLE_VIEW_DESC] = "Показывает горожан и размещённых в городе покемонов издалека. Не влияет на тренеров и диких покемонов.\n\nПроизводительность: загрузка и анимация персонажей требуют ресурсов CPU и памяти.\n\nТехнически: вместе сдвигает пороги загрузки, показа и удаления. Исходный порог 47,5 м округлён в меню до 48 м.\n\nПо умолчанию: 48 м.",
    [UI_MENU_POKEMON_DETAIL] = "Дальность детализации покемонов", [UI_MENU_POKEMON_DETAIL_DESC] = "Сохраняет детализацию покемонов вдали. Дальность появления не меняется.\n\nПроизводительность: много детальных моделей повышают нагрузку на GPU.\n\nТехнически: задаёт минимальную дальность самой подробной модели. Более высокие пороги из модов сохраняются.\n\nПо умолчанию: 10 м.",
    [UI_MENU_POKEMON_VIEW] = "Дальность видимости диких покемонов",
    [UI_MENU_POKEMON_VIEW_DESC] = "Задаёт внешний радиус появления диких покемонов. При увеличении радиуса то же число покемонов распределяется по большей площади.\n\nПроизводительность: возможен рост нагрузки на CPU и память.\n\nТехнически: автоматический радиус равен 40 м при лимите до 15 включительно и 60 м при более высоком лимите. Фиксированный радиус от лимита не зависит. При 0 покемоны не появляются.\n\nПо умолчанию: Автоматически.",
    [UI_MENU_NO_EXCLUSIVES] = "Эксклюзивы обеих версий", [UI_MENU_NO_EXCLUSIVES_DESC] = "Позволяет появляться диким "
        "покемонам, эксклюзивным для любой версии. Действует после перезапуска.",
    [UI_MENU_NO_TRADE_EVO] = "Эволюция без обмена", [UI_MENU_NO_TRADE_EVO_DESC] = "Покемоны, эволюционирующие только "
        "при обмене, смогут эволюционировать при повышении уровня. Большинству из тех, кому был нужен предмет, он нужен "
        "и теперь: повышайте уровень днём, держа его. Politoed и Slowking — Leader's Crest, Huntail — Prism Scale, "
        "Gorebyss — Splash Plate. Onix, Scyther, Spritzee и Swirlix обходятся без предмета. Действует после "
        "перезапуска.",
    [UI_MENU_ACQUIRE_AHEAD] = "Заранее получать кадры экрана", [UI_MENU_ACQUIRE_AHEAD_DESC] = "Повторно использует "
        "слот вывода сразу по наступлении его времени. Один из параметров снижения подёргиваний в лаунчере; нужен перезапуск.",
    [UI_MENU_CORE_LAZY] = "Назначать виртуальные ядра по запросу", [UI_MENU_CORE_LAZY_DESC] = "Не назначает потоку "
        "виртуальное ядро, пока тот его не запросит. Агрессивный режим снижения подёргиваний в лаунчере; нужен перезапуск.",
    [UI_MENU_SUBMIT_DEFER] = "Откладывать отправку GPU", [UI_MENU_SUBMIT_DEFER_DESC] = "Объединяет близкие команды GPU, "
        "снижая накладные расходы. Выключите при проблемах совместимости или плавности; нужен перезапуск.",
    [UI_MENU_RUN_AHEAD] = "Опережение CPU/GPU", [UI_MENU_RUN_AHEAD_DESC] = "Позволяет этому числу отправок игры "
        "оставаться незавершёнными при ожидании кадра, чтобы работа CPU шла параллельно с GPU. Может увеличить "
        "задержку ввода; нужен перезапуск. 0 — выключено.",
    [UI_MENU_HOT_MEMORY] = "Сохранять память GPU активной", [UI_MENU_HOT_MEMORY_DESC] = "Не охлаждает недавно "
        "записанную память. Может уменьшить подёргивания, но увеличить использование видеопамяти; нужен перезапуск.",
    [UI_MENU_HOT_MEMORY_COOL] = "Охлаждать через 300 отправок", [UI_MENU_HOT_MEMORY_KEEP] = "Не охлаждать",

    [UI_MENU_VOLUME] = "Громкость", [UI_MENU_VOLUME_DESC] = "Общая громкость игры.",

    [UI_MENU_MOTION] = "Управление движением", [UI_MENU_MOTION_DESC] = "Прицеливание гироскопом контроллера.",
    [UI_MENU_RUMBLE_STRENGTH] = "Сила вибрации",
    [UI_MENU_RUMBLE_STRENGTH_DESC] = "Насколько сильно вибрирует контроллер.",
    [UI_MENU_RUMBLE_CURVE] = "Кривая вибрации",
    [UI_MENU_RUMBLE_CURVE_DESC] = "Чем ниже значение, тем сильнее слабая вибрация.",
    [UI_MENU_RUMBLE_TRIGGERS] = "Вибрация триггеров (Xbox)",
    [UI_MENU_RUMBLE_TRIGGERS_DESC] = "Вибрация и в триггерах контроллера Xbox.",
    [UI_MENU_PAD_LAYOUT] = "Раскладка кнопок",
    [UI_MENU_PAD_LAYOUT_DESC] = "Какая кнопка работает как A. Nintendo: правая, как на Switch. Xbox: нижняя, как "
                                "подписано на контроллере Xbox (крест на контроллере PlayStation). Автоматически: "
                                "Nintendo для контроллеров с подписями Nintendo, Xbox для остальных. Подсказки Xbox: "
                                "A справа, как в Nintendo, а игра показывает надписи Xbox (B вместо A, A вместо B, Y "
                                "вместо X, X вместо Y); подсказки меняются после перезапуска. Буквы записаны в файлах "
                                 "игры, поэтому у кнопки, переназначенной на вкладке управления, на экране остаётся "
                                 "прежняя буква.",
    [UI_MENU_PAD_LAYOUT_AUTO] = "Автоматически", [UI_MENU_PAD_LAYOUT_NINTENDO] = "Nintendo (A справа)",
    [UI_MENU_PAD_LAYOUT_XBOX] = "Xbox (A снизу)", [UI_MENU_PAD_LAYOUT_XBOX_PROMPTS] = "Подсказки Xbox (A справа)",
    [UI_MENU_PAD_LAYOUT_IN_USE] = "сейчас: %s",
    [UI_MENU_PAD_LAYOUT_PROMPTS_MISSING] = "нет файлов подсказок: запустите установку снова",
    [UI_MENU_PAD_LAYOUT_PROMPTS_RESTART] = "подсказки сменятся после перезапуска",
    [UI_MENU_PAD_PROMPTS] = "Подсказки кнопок",
    [UI_MENU_PAD_PROMPTS_DESC] = "Какие буквы показывают подсказки A, B, X и Y в игре. Буквы игры: как на Switch. "
                                 "Как на контроллере: буква, напечатанная на нажимаемой кнопке (при раскладке "
                                 "Nintendo контроллер Steam, Xbox или Deck показывает B там, где игра пишет A, и Y "
                                 "вместо X). Буквы Xbox: буквы контроллера Xbox, где бы раскладка ни размещала "
                                 "кнопки. Выбирается по контроллеру, подключённому при запуске игры; изменение "
                                 "действует после перезапуска.",
    [UI_MENU_PAD_PROMPTS_AUTO] = "Как на контроллере", [UI_MENU_PAD_PROMPTS_NINTENDO] = "Буквы игры",
    [UI_MENU_PAD_PROMPTS_XBOX] = "Буквы Xbox",
    [UI_MENU_STICK_DEADZONE] = "Мёртвая зона стиков",
    [UI_MENU_STICK_DEADZONE_DESC] = "Насколько нужно отклонить стик геймпада, чтобы игра это заметила. Увеличьте, если персонаж или камера двигаются сами.",
    [UI_MENU_MOUSE_SENS] = "Чувствительность мыши",
    [UI_MENU_MOUSE_SENS_DESC] = "Как быстро мышь поворачивает камеру.",

    [UI_BINDS_HELP] = "Выберите ячейку и нажмите A или Enter, затем клавишу, кнопку мыши или кнопку контроллера. "
                      "Delete или X очищает ячейку. Занятая клавиша переходит сюда; кнопка контроллера меняется "
                      "местами с той, которую заменяет.",
    [UI_BINDS_COL_KEY1] = "Клавиша 1", [UI_BINDS_COL_KEY2] = "Клавиша 2", [UI_BINDS_COL_PAD] = "Контроллер",
    [UI_BINDS_GROUP_BUTTONS] = "Кнопки", [UI_BINDS_GROUP_MOVE] = "Движение", [UI_BINDS_GROUP_CAMERA] = "Камера",
    [UI_BINDS_PRESS_KEY] = "Нажмите клавишу или кнопку мыши для «%s»",
    [UI_BINDS_PRESS_PAD] = "Нажмите кнопку контроллера для «%s»",
    [UI_BINDS_CANCEL_HINT] = "Esc отменяет, или подождите %d с",
    [UI_BINDS_TAKEN] = "%s: убрано с «%s»", [UI_BINDS_SWAPPED] = "«%s» и «%s» поменялись местами",
    [UI_BINDS_RESET] = "Сбросить все кнопки",
    [UI_BINDS_RESET_DESC] = "Вернуть клавиши и кнопки контроллера по умолчанию. Снова действует раскладка кнопок выше: "
                            "переназначенные кнопки контроллера остаются на своих местах до "
                            "этого сброса.",
    [UI_BIND_A] = "A", [UI_BIND_B] = "B", [UI_BIND_X] = "X", [UI_BIND_Y] = "Y",
    [UI_BIND_LCLICK] = "Нажатие левого стика", [UI_BIND_RCLICK] = "Нажатие правого стика", [UI_BIND_L] = "L",
    [UI_BIND_R] = "R", [UI_BIND_ZL] = "ZL", [UI_BIND_ZR] = "ZR", [UI_BIND_PLUS] = "Плюс", [UI_BIND_MINUS] = "Минус",
    [UI_BIND_LEFT] = "Крестовина влево", [UI_BIND_UP] = "Крестовина вверх", [UI_BIND_RIGHT] = "Крестовина вправо",
    [UI_BIND_DOWN] = "Крестовина вниз",
    [UI_BIND_LSTICK_LEFT] = "Влево", [UI_BIND_LSTICK_UP] = "Вперёд", [UI_BIND_LSTICK_RIGHT] = "Вправо",
    [UI_BIND_LSTICK_DOWN] = "Назад",
    [UI_BIND_RSTICK_LEFT] = "Камера влево", [UI_BIND_RSTICK_UP] = "Камера вверх",
    [UI_BIND_RSTICK_RIGHT] = "Камера вправо", [UI_BIND_RSTICK_DOWN] = "Камера вниз",
    [UI_BIND_DESC_A] = "Взаимодействие, подобрать, поговорить.", [UI_BIND_DESC_B] = "Бег, отмена, назад.",
    [UI_BIND_DESC_X] = "Прыжок.", [UI_BIND_DESC_Y] = "Атака.", [UI_BIND_DESC_LCLICK] = "Присесть.",
    [UI_BIND_DESC_RCLICK] = "Вид от первого лица.", [UI_BIND_DESC_L] = "Способности.",
    [UI_BIND_DESC_R] = "Бросок оружия.", [UI_BIND_DESC_ZL] = "Щит, захват цели.", [UI_BIND_DESC_ZR] = "Лук.",
    [UI_BIND_DESC_PLUS] = "Меню, инвентарь.", [UI_BIND_DESC_MINUS] = "Карта.",
    [UI_BIND_DESC_DPAD] = "Быстрый выбор.",
    [UI_BIND_DESC_MOVE] = "Двигает Линка, как левый стик. Левый стик контроллера тоже всегда работает.",
    [UI_BIND_DESC_CAMERA] = "Поворачивает камеру, как правый стик. Мышь и правый стик контроллера тоже всегда "
                            "работают.",
    [UI_KEY_SPACE] = "Пробел", [UI_KEY_TAB] = "Tab", [UI_KEY_LSHIFT] = "Левый Shift", [UI_KEY_LCTRL] = "Левый Ctrl",
    [UI_KEY_UP] = "Стрелка вверх", [UI_KEY_DOWN] = "Стрелка вниз", [UI_KEY_LEFT] = "Стрелка влево",
    [UI_KEY_RIGHT] = "Стрелка вправо",
    [UI_KEY_MOUSE_L] = "ЛКМ", [UI_KEY_MOUSE_R] = "ПКМ", [UI_KEY_MOUSE_M] = "СКМ", [UI_KEY_MOUSE_X1] = "Мышь 4",
    [UI_KEY_MOUSE_X2] = "Мышь 5",
    [UI_KEY_ENTER] = "Enter", [UI_KEY_BACKSPACE] = "Backspace", [UI_KEY_RSHIFT] = "Правый Shift",
    [UI_KEY_RCTRL] = "Правый Ctrl", [UI_KEY_LALT] = "Alt", [UI_KEY_CAPSLOCK] = "Caps Lock", [UI_KEY_INSERT] = "Insert",
    [UI_KEY_DELETE] = "Delete", [UI_KEY_HOME] = "Home", [UI_KEY_END] = "End", [UI_KEY_PAGEUP] = "Page Up",
    [UI_KEY_PAGEDOWN] = "Page Down", [UI_KEY_NUM_FMT] = "Num %s",
    [UI_PAD_SOUTH] = "Нижняя кнопка", [UI_PAD_EAST] = "Правая кнопка", [UI_PAD_WEST] = "Левая кнопка",
    [UI_PAD_NORTH] = "Верхняя кнопка", [UI_PAD_LSTICK] = "Левый стик", [UI_PAD_RSTICK] = "Правый стик",
    [UI_PAD_L] = "Левый бампер", [UI_PAD_R] = "Правый бампер", [UI_PAD_START] = "Start", [UI_PAD_BACK] = "Back",
    [UI_PAD_DPAD_LEFT] = "Крестовина влево", [UI_PAD_DPAD_UP] = "Крестовина вверх",
    [UI_PAD_DPAD_RIGHT] = "Крестовина вправо", [UI_PAD_DPAD_DOWN] = "Крестовина вниз", [UI_PAD_ZL] = "Левый курок",
    [UI_PAD_ZR] = "Правый курок",
    [UI_PAD_LPADDLE1] = "Левая задняя кнопка", [UI_PAD_RPADDLE1] = "Правая задняя кнопка",
    [UI_PAD_LPADDLE2] = "Левая задняя кнопка 2", [UI_PAD_RPADDLE2] = "Правая задняя кнопка 2",
    [UI_PAD_CROSS] = "Крест", [UI_PAD_CIRCLE] = "Круг", [UI_PAD_SQUARE] = "Квадрат", [UI_PAD_TRIANGLE] = "Треугольник",

    [UI_MENU_MENU_LANG] = "Язык меню", [UI_MENU_MENU_LANG_DESC] = "Язык этого меню и индикатора.",
    [UI_MENU_MENU_LANG_AUTO] = "Автоматически (из Windows)",

    [UI_MENU_ADV_WARNING] = "Эти настройки нужны для тестов и поиска неполадок. Меняйте их, только если знаете зачем.",
    [UI_MENU_GROUP_SCHED] = "Планирование", [UI_MENU_GROUP_SHADERS] = "Шейдеры и конвейеры",
    [UI_MENU_GROUP_TEXMEM] = "Текстуры и память", [UI_MENU_GROUP_FIXES] = "Исправления графики",
    [UI_MENU_GROUP_VULKAN] = "Vulkan", [UI_MENU_GROUP_DIAG] = "Диагностика", [UI_MENU_GROUP_LOGS] = "Журналы игры",
    [UI_MENU_LOGGING] = "Журналирование игры",
    [UI_MENU_LOGGING_DESC] = "Отключает запись обычных сообщений в журнал и консоль. Сообщения о критических "
                             "ошибках и сбоях остаются; запись производительности и ввода настраивается отдельно.",
    [UI_MENU_DYN_DELTA] = "Пропуск неизменённых состояний Vulkan",
    [UI_MENU_DYN_DELTA_DESC] = "Записывает только состояние графического конвейера, изменившееся с прошлого вызова. Выключите, если драйвер неверно отображает графику.",
    [UI_MENU_ASYNC_PREEMPT] = "Вытеснение на виртуальных ядрах",
    [UI_MENU_ASYNC_PREEMPT_DESC] = "Позволяет потоку игры прервать другой поток на том же виртуальном ядре.",
    [UI_MENU_PREEMPT_OFF] = "Выкл.", [UI_MENU_PREEMPT_ON] = "Вкл.", [UI_MENU_PREEMPT_INHERIT] = "Только наследование",
    [UI_MENU_REPLAY_ASYNC] = "Подготовка кадра для GPU в отдельном потоке",
    [UI_MENU_REPLAY_ASYNC_DESC] = "Кадр для GPU готовится в отдельном потоке, а не в потоке игры. Добавляет до одного кадра задержки.",
    [UI_MENU_TIMER_1MS] = "Таймер Windows 1 мс",
    [UI_MENU_TIMER_1MS_DESC] = "Повышает точность системного таймера до 1 мс для ровного темпа кадров.",
    [UI_MENU_PROC_PRIO] = "Приоритет процесса игры",
    [UI_MENU_PROC_PRIO_DESC] = "Только Windows. Выше обычного: игра получает процессорное время раньше фоновых программ. Обычный отключает это.",
    [UI_MENU_PRIO_ABOVE] = "Выше обычного", [UI_MENU_PRIO_NORMAL] = "Обычный",
    [UI_MENU_LOCK_SPIN] = "Короткое ожидание занятых блокировок",
    [UI_MENU_LOCK_SPIN_DESC] = "Поток, нашедший блокировку занятой, следит за ней 20 мкс, прежде чем уснуть, что сокращает переключения потоков. Выкл. усыпляет сразу.",
    [UI_MENU_PIPE_WAIT] = "Обработка ожидающих отрисовок",
    [UI_MENU_PIPE_WAIT_DESC] = "«По умолчанию» — текущее планирование с отдельным потоком для ожидающих отрисовок; «Старый способ» — прежнее планирование.",
    [UI_MENU_PIPE_WAIT_DEFAULT] = "По умолчанию", [UI_MENU_PIPE_WAIT_DRAW] = "Старый способ",
    [UI_MENU_PIPE_SKIP] = "Пропуск отрисовок при сборке конвейера",
    [UI_MENU_PIPE_SKIP_DESC] = "Какие отрисовки отбрасываются, а не ждут свой конвейер.",
    [UI_MENU_PIPE_SKIP_STRICT] = "Строго", [UI_MENU_PIPE_SKIP_ANY] = "Любые",
    [UI_MENU_PIPE_SKIP_FULLSCREEN] = "Полноэкранные проходы",
    [UI_MENU_LIB_PREBUILD] = "Предсборка библиотек стадий",
    [UI_MENU_LIB_PREBUILD_DESC] = "Заранее собирает библиотеки стадий шейдеров в фоне.",
    [UI_MENU_LIB_PREBUILD_THREADS] = "Потоки предсборки библиотек",
    [UI_MENU_LIB_PREBUILD_THREADS_DESC] = "Сколько потоков занято предсборкой; «Автоматически» — по числу ядер процессора.",
    [UI_MENU_PIPE_PREBUILD] = "Предсборка конвейеров",
    [UI_MENU_PIPE_PREBUILD_DESC] = "Заранее собирает известные конвейеры.",
    [UI_MENU_PREWARM_XLATE] = "Прогрев транслятора",
    [UI_MENU_PREWARM_XLATE_DESC] = "Потоки, которые при запуске переводят известные шейдеры; «Автоматически» — половина потоков процессора, не больше 16.",
    [UI_MENU_GPL] = "Библиотека графических конвейеров",
    [UI_MENU_GPL_DESC] = "Использует расширение Vulkan для библиотек конвейеров; выключите, если драйвер с ним сбоит.",
    [UI_MENU_ASTC] = "Распаковка текстур ASTC", [UI_MENU_ASTC_DESC] = "Где распаковываются сжатые текстуры ASTC.",
    [UI_MENU_ASTC_AUTO] = "Автоматически", [UI_MENU_ASTC_GPU] = "Шейдер GPU", [UI_MENU_ASTC_NATIVE] = "Аппаратно",
    [UI_MENU_ASTC_CPU] = "Процессор",
    [UI_MENU_MEMORY] = "Режим памяти GPU", [UI_MENU_MEMORY_DESC] = "Как память игры передаётся видеокарте.",
    [UI_MENU_MEMORY_AUTO] = "Автоматически", [UI_MENU_MEMORY_IMPORT] = "Импорт", [UI_MENU_MEMORY_MIRROR] = "Зеркало",
    [UI_MENU_MEMORY_VERIFY] = "Проверка",
    [UI_MENU_TEX_ALIAS] = "Наследование содержимого текстур", [UI_MENU_TEX_ALIAS_DESC] = "Новая текстура поверх памяти живой текстуры получает её содержимое, а не пустую.",
    [UI_MENU_TEX_VRAM_PRESSURE] = "Предел памяти текстур", [UI_MENU_TEX_VRAM_PRESSURE_DESC] = "Процент видеопамяти, выше которого освобождённые игрой текстуры удаляются (при повторном использовании загружаются снова). 0 — не удалять.",
    [UI_MENU_ASTC_BC] = "Сжатие ASTC в BC3", [UI_MENU_ASTC_BC_DESC] = "С декодером на GPU: декодированные текстуры ASTC пересжимаются в BC3 и занимают вчетверо меньше видеопамяти. Для видеокарт с 4 ГБ и меньше; текстуры чуть более блочные.",
    [UI_MENU_LOD_GUARD] = "Защита LOD", [UI_MENU_LOD_GUARD_DESC] = "Не даёт объектам мелькать не на своём месте, а дальнему плану — на кадр становиться плоским: ждёт, пока игра допишет данные уровней детализации, и только потом их читает GPU.",
    [UI_MENU_FIX_C0] = "Исправление константного буфера",
    [UI_MENU_FIX_C0_DESC] = "Заполняет зарезервированный драйвером банк констант c0 (размеры хранилищ, размер запуска, размер точки, базовый экземпляр) вместо чтения нулей.",
    [UI_MENU_FIX_ZERO] = "Обнулять новую память GPU",
    [UI_MENU_FIX_ZERO_DESC] = "Новые пулы памяти GPU заполняются нулями, как память Switch.",
    [UI_MENU_BIND_SKIP] = "Пропуск повторных привязок",
    [UI_MENU_BIND_SKIP_DESC] = "Оптимизация: пропускает неизменившиеся привязки.",
    [UI_MENU_SHADER_MEMO] = "Память шейдеров", [UI_MENU_SHADER_MEMO_DESC] = "Оптимизация: запоминает поиск шейдеров.",
    [UI_MENU_PIPE_MEMO] = "Память конвейера", [UI_MENU_PIPE_MEMO_DESC] = "Оптимизация: повторяет конвейер прошлой отрисовки, если её состояние не изменилось.",
    [UI_MENU_TEX_MEMO] = "Память привязок текстур", [UI_MENU_TEX_MEMO_DESC] = "Оптимизация: запоминает дескрипторы текстур между отрисовками.",
    [UI_MENU_DESC_TEMPLATE] = "Шаблоны дескрипторов",
    [UI_MENU_DESC_TEMPLATE_DESC] = "Оптимизация: обновляет дескрипторы пачками.",
    [UI_MENU_PUSH_SKIP] = "Пропуск повторных push-констант",
    [UI_MENU_PUSH_SKIP_DESC] = "Оптимизация: пропускает неизменившиеся push-константы.",
    [UI_MENU_SPLIT_DRAWS] = "Ранняя отправка работы GPU",
    [UI_MENU_SPLIT_DRAWS_DESC] = "Отправляет работу GPU частями через каждые N отрисовок между проходами, чтобы GPU начинал раньше; 0 — выключено. При включённом опережении по умолчанию выключено: снимок памяти части может состязаться с GPU.",
    [UI_MENU_VK_VALIDATION] = "Слой проверки",
    [UI_MENU_VK_VALIDATION_DESC] = "Проверяет каждый вызов Vulkan и сильно замедляет игру.",
    [UI_MENU_VK_VALIDATION_MISSING] = "Слой проверки не установлен.",
    [UI_MENU_VK_DYN_VERTEX] = "Динамическое состояние вершин",
    [UI_MENU_VK_DYN_VERTEX_DESC] = "Принудительно включает или выключает динамический ввод вершин; по умолчанию зависит от GPU.",
    [UI_MENU_VK_DYN_A2C] = "Динамический alpha to coverage",
    [UI_MENU_VK_DYN_A2C_DESC] = "Принудительно включает или выключает динамический alpha to coverage. По умолчанию "
                                "выключен на драйвере AMD для RDNA 2 и старше, где с ним персонажи чёрные, и включён "
                                "на остальных.",
    [UI_MENU_VK_STATIC_COLOR] = "Исправление чёрной геометрии AMD",
    [UI_MENU_VK_STATIC_COLOR_DESC] = "Исправляет полностью чёрную геометрию, из-за которой персонаж и местность становятся чёрными на GPU AMD. Экспериментально; может помочь не на всех GPU.",
    [UI_MENU_VK_SUBGROUP_PIN] = "Фиксировать размер подгруппы",
    [UI_MENU_VK_SUBGROUP_PIN_DESC] = "Фиксирует размер подгруппы шейдера.",
    [UI_MENU_TRACE] = "Журнал производительности", [UI_MENU_TRACE_DESC] = "Пишет время кадров в файл.",
    [UI_MENU_FLIGHT] = "Запись последних кадров (для отчёта о фризе)",
    [UI_MENU_FLIGHT_DESC] = "Хранит короткую историю и сохраняет её, когда кадр подвисает.",
    [UI_MENU_FLIGHT_SPIKE_MS] = "Порог подвисания (мс)",
    [UI_MENU_FLIGHT_SPIKE_MS_DESC] = "Время кадра, которое считается подвисанием.",
    [UI_MENU_INPUT_RECORD] = "Запись ввода",
    [UI_MENU_INPUT_RECORD_DESC] = "Пишет ваш ввод в файл для отчёта об ошибке.",
    [UI_MENU_OPEN_LOG] = "Открыть папку журналов", [UI_MENU_OPEN_LOG_DESC] = "Открывает папку журналов игры вне игры.",
    [UI_MENU_OPEN_LOG_DONE] = "Открыта", [UI_MENU_LOGS_HELP] = "Когда журналирование включено, игра записывает "
        "журналы в эту папку. Откройте её, чтобы просмотреть или скопировать их, пока игра работает.",
    [UI_MENU_LOG_PATH] = "Папка журналов:", [UI_MENU_LOG_PATH_UNAVAILABLE] = "Расположение папки журналов недоступно.",
    [UI_MENU_COPY_INFO] = "Копировать сведения о системе",
    [UI_MENU_COPY_INFO_DESC] = "Копирует в буфер обмена видеокарту, драйвер, процессор, память и изменённые настройки.",
    [UI_MENU_COPY_INFO_DONE] = "Скопировано", [UI_MENU_ACTION_FAILED] = "не получилось",
    [UI_MENU_RESET] = "Сбросить все настройки", [UI_MENU_RESET_DESC] = "Действует на все вкладки.",
    [UI_MENU_RESET_CONFIRM] = "Сбросить все настройки к значениям по умолчанию?", [UI_MENU_RESET_YES] = "Сбросить",
    [UI_MENU_RESET_NO] = "Отмена",

    [UI_MENU_OV_FPS] = "%.0f FPS", [UI_MENU_OV_FRAME_MS] = "%.1f мс", [UI_MENU_OV_GAME_PCT] = "игра %.0f%%",
    [UI_MENU_OV_MAX_MS] = "макс. %.1f мс",
    [UI_MENU_OV_GPU] = "GPU", [UI_MENU_OV_CPU] = "ЦП", [UI_MENU_OV_RAM] = "ОЗУ", [UI_MENU_OV_VRAM] = "Видеопамять",
    [UI_MENU_OV_TEMP] = "Температура", [UI_MENU_OV_POWER] = "Мощность", [UI_MENU_OV_CLOCK] = "Частота",
    [UI_MENU_OV_NONE] = "-",
    [UI_MENU_OV_REPLAY] = "Подготовка кадра для GPU", [UI_MENU_OV_GPU_TIME] = "Занятость GPU за кадр",
    [UI_MENU_OV_PIPE_WAIT] = "Ожидания конвейеров",
    [UI_MENU_OV_SHADER_WAIT] = "Ожидания шейдеров", [UI_MENU_OV_TEX_UPLOADS] = "Загрузки текстур",
    [UI_MENU_OV_FMT_PCT] = "%.0f%%", [UI_MENU_OV_FMT_TEMP] = "%.0f °C", [UI_MENU_OV_FMT_POWER] = "%.0f Вт",
    [UI_MENU_OV_FMT_MHZ] = "%.0f МГц", [UI_MENU_OV_FMT_GB] = "%.1f ГБ", [UI_MENU_OV_FMT_GB_OF] = "/ %.1f ГБ",
    [UI_MENU_OV_GAME_GB] = "игра %.1f ГБ", [UI_MENU_OV_FMT_MS] = "%.2f мс", [UI_MENU_OV_PER_FRAME] = "%.1f за кадр",
    [UI_MENU_OV_WINDOW] = "Окно", [UI_MENU_OV_OUTPUT] = "Изображение игры",
    [UI_MENU_OV_SCALING] = "Масштабирование вывода", [UI_MENU_OV_RECONSTRUCTION] = "Временная реконструкция",
    [UI_MENU_OV_LIMIT] = "Лимит кадров", [UI_MENU_OV_PRESENT] = "Вывод кадров",
    [UI_MENU_OV_BUILD] = "PokiNative (%s) Сборка %s",
    [UI_MENU_OV_FMT_SIZE] = "%ux%u",
    [UI_MENU_OV_FMT_FSR] = "Шейдер AMD FSR 1 v%s, резкость %d%%", [UI_MENU_OV_SCALE_NONE] = "нет (1:1)",
    [UI_MENU_OV_SCALE_BILINEAR] = "билинейное",
    [UI_MENU_OV_RECONSTRUCTION_NONE] = "не активна",
    [UI_MENU_OV_FMT_NOT_RESOLVED] = "%s выбрано; реконструкции не было в последнем кадре",
};

#define SWKBD_ONLY(name, ...) static const char *const name[UI_TEXT_COUNT] = {SWKBD(__VA_ARGS__)}
SWKBD_ONLY(text_ja, "文字入力", "名前を入力してください", "ウマ", "OK", "キャンセル", "コントローラー: A = OK、B = キャンセル");
SWKBD_ONLY(text_fr, "Saisie de texte", "Entrez un nom", "Cheval", "OK", "Annuler", "Manette : A = OK, B = Annuler");
SWKBD_ONLY(text_it, "Inserimento testo", "Inserisci un nome", "Cavallo", "OK", "Annulla", "Controller: A = OK, B = Annulla");
SWKBD_ONLY(text_es, "Introducir texto", "Introduce un nombre", "Caballo", "Aceptar", "Cancelar",
           "Mando: A = Aceptar, B = Cancelar");
SWKBD_ONLY(text_nl, "Tekstinvoer", "Voer een naam in", "Paard", "OK", "Annuleren", "Controller: A = OK, B = Annuleren");
SWKBD_ONLY(text_pt, "Inserir texto", "Introduz um nome", "Cavalo", "OK", "Cancelar", "Comando: A = OK, B = Cancelar");
SWKBD_ONLY(text_zh_hans, "文字输入", "请输入名字", "马儿", "确定", "取消", "手柄：A 确定，B 取消");
SWKBD_ONLY(text_zh_hant, "文字輸入", "請輸入名字", "馬兒", "確定", "取消", "手把：A 確定，B 取消");
SWKBD_ONLY(text_ko, "문자 입력", "이름을 입력하세요", "말", "확인", "취소", "컨트롤러: A 확인, B 취소");

// German: what the Controls page shows (ui/menu.cpp layout_controls); the rest of the menu falls back to English.
static const char *const text_de[UI_TEXT_COUNT] = {
    [UI_SAVES_TITLE] = "SPIELSTÄNDE", [UI_SAVES_OPEN] = "Spielstände", [UI_SAVES_SLOT] = "Platz %d",
    [UI_SAVES_EMPTY] = "Leer", [UI_SAVES_CURRENT] = "aktiv", [UI_SAVES_SAVED] = "gespeichert %s",
    [UI_SAVES_HINT] = "Wähle einen leeren Platz für ein neues Spiel oder einen Spielstand zum Verwalten.",
    [UI_SAVES_LOAD] = "Spielstand laden", [UI_SAVES_NEW_GAME] = "Neues Spiel starten",
    [UI_SAVES_COPY] = "Aktuellen Spielstand hierher kopieren", [UI_SAVES_RENAME] = "Name",
    [UI_SAVES_CANCEL] = "Abbrechen", [UI_SAVES_CONTINUE] = "Fortsetzen: %s", [UI_SAVES_CONTROLS] = "Steuerung",
    [UI_SAVES_LOAD_CONFIRM] = "%s laden? Das Spiel startet neu. Ungespeicherter Fortschritt geht verloren.",
    [UI_SAVES_NEW_CONFIRM] = "Neues Spiel auf %s beginnen? Das Spiel startet neu. Ungespeicherter Fortschritt geht verloren.",
    [UI_SAVES_COPY_CONFIRM] = "Aktuellen Spielstand auf %s kopieren?",
    [UI_SAVES_COPY_OVER] = "%s überschreiben? Der bisherige Spielstand bleibt als Sicherung erhalten.",
    [UI_SAVES_COPIED] = "Auf %s kopiert.", [UI_SAVES_COPY_FAILED] = "Kopieren fehlgeschlagen.",
    [UI_SAVES_DELETE] = "Spielstand löschen", [UI_SAVES_RESTORE] = "Spielstand wiederherstellen",
    [UI_SAVES_AVAILABLE] = "Leer · Sicherung vorhanden",
    [UI_SAVES_DELETE_CONFIRM] = "%s löschen? Eine Sicherung bleibt erhalten. Du kannst sie wiederherstellen, solange der Platz leer ist.",
    [UI_SAVES_RESTORE_CONFIRM] = "Zuletzt gelöschten Spielstand auf %s wiederherstellen?",
    [UI_SAVES_RESTART] = "Das Spiel startet neu. Ungespeicherter Fortschritt geht verloren.",
    [UI_SAVES_DELETED] = "Spielstand gelöscht. Zum Wiederherstellen den leeren Platz auswählen.",
    [UI_SAVES_RESTORED] = "Spielstand wiederhergestellt.",
    [UI_SAVES_FAILED] = "Änderung fehlgeschlagen. Warte, bis das Speichern abgeschlossen ist, und prüfe die Zugriffsrechte.",
    [UI_MENU_KEYS] = "%s Menü\nF10 Leistungsanzeige\nF11 Vollbild%s",
    [UI_MENU_STATE_KEYS] = "\nF5 Zustand speichern (experimentell)\nF7 Zustand laden (experimentell)",
    [UI_MENU_INPUT_KEYS] = "\nF2 Eingaben aufnehmen\nF3 Eingaben abspielen",
    SWKBD("Texteingabe", "Gib einen Namen ein", "Pferd", "OK", "Abbrechen", "Controller: A = OK, B = Abbrechen"),
    [UI_MENU_TAB_CONTROLS] = "Steuerung", [UI_MENU_CONTINUE] = "Zurück", [UI_MENU_QUIT] = "Spiel beenden",
    [UI_MENU_QUIT_CONFIRM] = "Spiel beenden? Was seit dem letzten Speichern passiert ist, geht verloren.", [UI_MENU_RESET_NO] = "Abbrechen",
    [UI_MENU_ON] = "An", [UI_MENU_OFF] = "Aus", [UI_MENU_AUTO] = "Automatisch", [UI_MENU_DEFAULT_MARK] = "Standard",
    [UI_MENU_AFTER_RESTART] = "nach Neustart", [UI_MENU_SET_BY_ENV] = "durch Umgebungsvariable gesetzt",
    [UI_MENU_SAVE_FAILED] = "Einstellungen konnten nicht gespeichert werden",

    [UI_MENU_TAB_DISTANCE] = "Distanz & Details",
    [UI_MENU_COLOR_CUSTOM] = "Eigene",
    [UI_MENU_DIST_PRESET] = "Voreinstellung",
    [UI_MENU_DIST_PRESET_DESC] = "Alle Änderungen wirken ohne Neustart. Originalspiel stellt die ursprünglichen Werte wieder her. Empfohlen (Standard) verbessert die Fernsicht und behält die Originalwerte für Menschen und Pokémon bei. Ultra setzt alle Werte auf das Maximum und kann die Bildrate senken.\n\nEigene stellt die letzten manuellen Werte dieser Spielsitzung wieder her.",
    [UI_MENU_DIST_ORIGINAL] = "Originalspiel",
    [UI_MENU_DIST_ORIGINAL_DEFAULT] = "Originalspiel (Standard)",
    [UI_MENU_DIST_RECOMMENDED] = "Empfohlen",
    [UI_MENU_DIST_ULTRA] = "Ultra",
    [UI_MENU_GROUP_WORLD] = "Welt",
    [UI_MENU_GROUP_CLOD] = "Zusammengefasste Modelle (CLOD)",
    [UI_MENU_CLOD_DETAIL] = "Detaildistanz für Gruppen",
    [UI_MENU_POP_ZERO] = "0 (zum Testen)",
    [UI_MENU_TREE_DETAIL] = "Detaildistanz für Bäume",
    [UI_MENU_TREE_DETAIL_DESC] = "Äste und Blätter behalten auf größere Entfernung ihre Form.\n\nLeistung: Mehr Geometrie belastet die GPU.\n\nTechnisch: Skaliert die Abstände für Modellwechsel bei Geländebäumen. Bei 3x werden aus 50 m 150 m.\n\nStandard: 3x.",
    [UI_MENU_TREE_VIEW] = "Sichtweite für Bäume",
    [UI_MENU_TREE_VIEW_DESC] = "Zeigt Bäume in geladenen Gebieten aus größerer Entfernung.\n\nLeistung: Mehr Bäume können CPU und GPU stärker belasten.\n\nTechnisch: Bei 1x liegt die Sichtgrenze bei 800 m plus Gruppenradius. Die Ladeweite kann sie begrenzen.\n\nStandard: 1x.",
    [UI_MENU_ITEM_VIEW] = "Sichtweite für Bodenitems",
    [UI_MENU_ITEM_VIEW_DESC] = "Zeigt Item-Bälle und ihre Lichtstrahlen früher. Die Reichweite zum Aufheben bleibt gleich.\n\nLeistung: Mehr Effekte können die GPU stärker belasten.\n\nTechnisch: Bei 2x erscheinen Items ab 110 m statt 55 m.\n\nStandard: 2x.",
    [UI_MENU_CLOD_DETAIL_DESC] = "Zeigt die einzelnen Teile von Klippen, Gebäuden und Brücken aus größerer Entfernung. So fällt es weniger auf, wenn sich die Form eines Berges beim Näherkommen ändert.\n\nLeistung: Mehr Einzelteile können CPU und GPU stärker belasten.\n\nTechnisch: Skaliert je Gruppe beide Schaltabstände beim Näherkommen und Entfernen. Aus 480 m werden bei 1.5x 720 m. Fehlt ein Modell, gelten die Originalabstände. Ladeabstände und Detailstufen der Einzelmodelle bleiben unabhängig.\n\nStandard: 1.5x.",
    [UI_MENU_GROUP_PEOPLE] = "Menschen",
    [UI_MENU_GROUP_POKEMON] = "Pokémon",
    [UI_MENU_TERRAIN_DETAIL] = "Detaildistanz für Gelände",
    [UI_MENU_TERRAIN_DETAIL_DESC] = "Bis zu welcher Entfernung Boden, Hügel und Klippen ihre feine Form behalten. Mit höheren Werten wirkt fernes Gelände weniger glatt und verwaschen.\n\nLeistung: GPU, weil mehr Bodendreiecke gezeichnet werden, und etwas CPU.\n\nTechnisch: der Boden besteht aus Kacheln, die sich nahe der Kamera in kleinere teilen. Der Wert vervielfacht die Entfernung, ab der sich jede Stufe teilt.\n\nStandard: 2x.",
    [UI_MENU_CLIFF_DETAIL] = "Detaildistanz für Klippen und Berge",
    [UI_MENU_CLIFF_DETAIL_DESC] = "Erhält Details großer Modelle auf größere Entfernung. Dazu können auch große Gebäude gehören. Sie erscheinen dadurch nicht früher.\n\nLeistung: Mehr Dreiecke belasten die GPU.\n\nTechnisch: Skaliert die LOD-Wechsel je nach Radius der umschließenden Kugel. L: 60 bis unter 200 m, XL: 200 bis unter 350 m, XXL: 350 bis unter 1.000 m.\n\nStandard: 2x.",
    [UI_MENU_OBJECT_DETAIL] = "Detaildistanz für Objekte",
    [UI_MENU_OBJECT_DETAIL_DESC] = "Erhält Details von Felsen, Zäunen und kleinen Klippen auf größere Entfernung. Sie erscheinen dadurch nicht früher.\n\nLeistung: Mehr Dreiecke belasten die GPU.\n\nTechnisch: Skaliert die LOD-Wechsel für Modelle ohne Klasse und nach Radius der umschließenden Kugel. XXS: unter 2 m, XS: 2 bis unter 5 m, S: 5 bis unter 25 m, M: 25 bis unter 60 m.\n\nStandard: 2x.",
    [UI_MENU_OBJECT_VIEW] = "Sichtweite für Objekte",
    [UI_MENU_OBJECT_VIEW_LARGER] = "Größere früher",
    [UI_MENU_OBJECT_VIEW_FAR] = "Noch früher",
    [UI_MENU_OBJECT_VIEW_DESC] = "Zeigt größere Objekte beim Näherkommen früher. Aus behält die ursprünglichen Entfernungen bei. Baumgruppen haben eine eigene Sichtweite.\n\nLeistung: Mehr Objekte belasten CPU und Speicher.\n\nTechnisch: Bei geeigneten Objekten mit 110 m Sichtweite bestimmt der Modellradius den neuen Abstand. Noch früher erhöht diesen Zielwert um 50 %.\n\nStandard: Größere früher.",
    [UI_MENU_POPULATION] = "Anzahl wilder Pokémon",
    [UI_MENU_POP_SWITCH] = "15 (Switch)",
    [UI_MENU_POP_SWITCH2] = "40 (Switch 2)",
    [UI_MENU_POP_ENHANCED] = "80 (Erhöht)",
    [UI_MENU_POP_EXTREME] = "120 (Extrem)",
    [UI_MENU_POPULATION_DESC] = "Begrenzt die Zahl frei laufender wilder Pokémon in deiner Nähe. Bei 0 verschwinden sie und es erscheinen keine neuen. Fest platzierte Pokémon und Story-Begegnungen bleiben möglich.\n\nLeistung: Mehr Pokémon belasten die CPU.\n\nTechnisch: Über 15 steigt die automatische Sichtweite von 40 m auf 60 m.\n\nStandard: 15 (Switch).",
    [UI_MENU_PEOPLE_SHOWN] = "Limit für Stadtbewohner",
    [UI_MENU_PEOPLE_SHOWN_DESC] = "Begrenzt die Zahl gleichzeitig geladener Modelle stehender Stadtbewohner. Erhöhe das Limit und die Sichtweite, um in belebten Städten mehr Menschen zu sehen.\n\nLeistung: Höhere Werte beanspruchen mehr CPU-Zeit und Speicher.\n\nStandard: 12.",
    [UI_MENU_PEOPLE_DETAIL] = "Detaildistanz für Menschen",
    [UI_MENU_PEOPLE_DETAIL_DESC] = "Zeigt Menschen aus größerer Entfernung detailliert. Der Abstand, ab dem sie erscheinen, bleibt gleich.\n\nLeistung: Viele detaillierte Modelle belasten die GPU.\n\nTechnisch: Legt die Mindestreichweite der höchsten Detailstufe fest. Höhere Werte aus Mods bleiben erhalten.\n\nStandard: 8 m.",
    [UI_MENU_PEOPLE_VIEW] = "Sichtweite für Menschen",
    [UI_MENU_PEOPLE_VIEW_DESC] = "Zeigt Stadtbewohner und fest platzierte Pokémon in Städten aus größerer Entfernung. Trainer und wilde Pokémon bleiben unverändert.\n\nLeistung: Mehr Figuren benötigen CPU-Zeit und Speicher für Laden und Animation.\n\nTechnisch: Verschiebt die Abstände für Laden, Anzeigen und Entfernen gemeinsam. Das Menü rundet den Originalwert von 47,5 m auf 48 m.\n\nStandard: 48 m.",
    [UI_MENU_POKEMON_DETAIL] = "Detaildistanz für Pokémon",
    [UI_MENU_POKEMON_DETAIL_DESC] = "Zeigt Pokémon aus größerer Entfernung detailliert. Der Abstand, ab dem sie erscheinen, bleibt gleich.\n\nLeistung: Viele detaillierte Modelle belasten die GPU.\n\nTechnisch: Legt die Mindestreichweite der höchsten Detailstufe fest. Höhere Werte aus Mods bleiben erhalten.\n\nStandard: 10 m.",
    [UI_MENU_POKEMON_VIEW] = "Sichtweite für wilde Pokémon",
    [UI_MENU_POKEMON_VIEW_DESC] = "Legt fest, wie weit entfernt wilde Pokémon entstehen können. Ein größerer Radius verteilt dieselbe Anzahl auf eine größere Fläche.\n\nLeistung: Größere Radien können CPU und Speicher stärker belasten.\n\nTechnisch: Automatisch wählt bis zu einem Limit von 15 einen Radius von 40 m, darüber 60 m. Feste Werte bleiben unabhängig vom Limit. Bei 0 erscheinen keine wilden Pokémon.\n\nStandard: Automatisch.",

    [UI_MENU_MOTION] = "Bewegungssteuerung", [UI_MENU_MOTION_DESC] = "Nutzt den Bewegungssensor des Controllers.",
    [UI_MENU_RUMBLE_STRENGTH] = "Vibrationsstärke", [UI_MENU_RUMBLE_STRENGTH_DESC] = "Wie stark der Controller vibriert.",
    [UI_MENU_RUMBLE_CURVE] = "Vibrationskurve",
    [UI_MENU_RUMBLE_CURVE_DESC] = "Niedrigere Werte machen schwache Vibration stärker.",
    [UI_MENU_RUMBLE_TRIGGERS] = "Trigger-Vibration (Xbox)",
    [UI_MENU_RUMBLE_TRIGGERS_DESC] = "Lässt auch die Trigger eines Xbox-Controllers vibrieren.",
    [UI_MENU_PAD_LAYOUT] = "Tastenlayout",
    [UI_MENU_PAD_LAYOUT_DESC] = "Welche Taste A ist. Nintendo: die rechte, wie auf der Switch. Xbox: die untere, wie auf "
                                "einem Xbox-Controller beschriftet (Kreuz auf einem PlayStation-Controller). Automatisch "
                                "wählt Nintendo für Controller mit Nintendo-Beschriftung und sonst Xbox. Xbox-Symbole: A "
                                "ist die rechte wie bei Nintendo, und das Spiel zeigt die Xbox-Beschriftung (B für A, A "
                                "für B, Y für X, X für Y); die Symbole ändern sich nach einem Neustart. Die Buchstaben "
                                "gehören zu den Dateien des Spiels: Eine umbelegte Taste behält auf dem Bildschirm "
                                "ihren alten Buchstaben.",
    [UI_MENU_PAD_LAYOUT_AUTO] = "Automatisch", [UI_MENU_PAD_LAYOUT_NINTENDO] = "Nintendo (A rechts)",
    [UI_MENU_PAD_LAYOUT_XBOX] = "Xbox (A unten)", [UI_MENU_PAD_LAYOUT_XBOX_PROMPTS] = "Xbox-Symbole (A rechts)",
    [UI_MENU_PAD_LAYOUT_IN_USE] = "aktiv: %s",
    [UI_MENU_PAD_LAYOUT_PROMPTS_MISSING] = "Symbol-Dateien fehlen: Einrichtung erneut ausführen",
    [UI_MENU_PAD_LAYOUT_PROMPTS_RESTART] = "Symbole ändern sich nach Neustart",
    [UI_MENU_PAD_PROMPTS] = "Tastensymbole",
    [UI_MENU_PAD_PROMPTS_DESC] = "Welche Buchstaben die A-, B-, X- und Y-Symbole des Spiels zeigen. Buchstaben des "
                                 "Spiels: wie auf der Switch. Wie am Controller: der Buchstabe auf der Taste, die du "
                                 "drückst (mit dem Nintendo-Layout zeigt ein Steam-, Xbox- oder Deck-Controller B, "
                                 "wo das Spiel A sagt, und Y statt X). Xbox-Buchstaben: die eines Xbox-Controllers, "
                                 "wo immer das Layout die Tasten hinlegt. Gewählt mit dem Controller, der beim "
                                 "Spielstart verbunden ist; eine Änderung gilt nach einem Neustart.",
    [UI_MENU_PAD_PROMPTS_AUTO] = "Wie am Controller", [UI_MENU_PAD_PROMPTS_NINTENDO] = "Buchstaben des Spiels",
    [UI_MENU_PAD_PROMPTS_XBOX] = "Xbox-Buchstaben",
    [UI_MENU_STICK_DEADZONE] = "Stick-Totzone",
    [UI_MENU_STICK_DEADZONE_DESC] = "Wie weit ein Controller-Stick bewegt werden muss, bevor das Spiel reagiert. Erhöhe "
                                    "den Wert, wenn sich Figur oder Kamera von allein bewegen.",
    [UI_MENU_MOUSE_SENS] = "Mausempfindlichkeit", [UI_MENU_MOUSE_SENS_DESC] = "Wie schnell die Maus die Kamera dreht.",

    [UI_BINDS_HELP] = "Wähle ein Feld und drücke A oder Enter, dann die Taste, Maustaste oder Controller-Taste. Entf oder "
                      "X leert ein Feld. Eine belegte Taste wandert hierher; eine Controller-Taste tauscht mit der, die "
                      "sie ersetzt.",
    [UI_BINDS_COL_KEY1] = "Taste 1", [UI_BINDS_COL_KEY2] = "Taste 2", [UI_BINDS_COL_PAD] = "Controller",
    [UI_BINDS_GROUP_BUTTONS] = "Tasten", [UI_BINDS_GROUP_MOVE] = "Bewegung", [UI_BINDS_GROUP_CAMERA] = "Kamera",
    [UI_BINDS_PRESS_KEY] = "Drücke eine Taste oder Maustaste für %s",
    [UI_BINDS_PRESS_PAD] = "Drücke eine Controller-Taste für %s",
    [UI_BINDS_CANCEL_HINT] = "Esc bricht ab, oder warte %d s",
    [UI_BINDS_TAKEN] = "%s wurde von %s übernommen", [UI_BINDS_SWAPPED] = "%s getauscht mit %s",
    [UI_BINDS_RESET] = "Alle Tasten zurücksetzen",
    [UI_BINDS_RESET_DESC] = "Zurück zu den Standardtasten. Das Tastenlayout oben gilt dann wieder: Umbelegte "
                            "Controller-Tasten bleiben bis zu diesem Zurücksetzen, wo du sie hingelegt hast.",
    [UI_BIND_A] = "A", [UI_BIND_B] = "B", [UI_BIND_X] = "X", [UI_BIND_Y] = "Y",
    [UI_BIND_LCLICK] = "Linker Stick drücken", [UI_BIND_RCLICK] = "Rechter Stick drücken", [UI_BIND_L] = "L",
    [UI_BIND_R] = "R", [UI_BIND_ZL] = "ZL", [UI_BIND_ZR] = "ZR", [UI_BIND_PLUS] = "Plus", [UI_BIND_MINUS] = "Minus",
    [UI_BIND_LEFT] = "Steuerkreuz links", [UI_BIND_UP] = "Steuerkreuz oben", [UI_BIND_RIGHT] = "Steuerkreuz rechts",
    [UI_BIND_DOWN] = "Steuerkreuz unten",
    [UI_BIND_LSTICK_LEFT] = "Nach links", [UI_BIND_LSTICK_UP] = "Nach vorn", [UI_BIND_LSTICK_RIGHT] = "Nach rechts",
    [UI_BIND_LSTICK_DOWN] = "Nach hinten",
    [UI_BIND_RSTICK_LEFT] = "Kamera links", [UI_BIND_RSTICK_UP] = "Kamera hoch", [UI_BIND_RSTICK_RIGHT] = "Kamera rechts",
    [UI_BIND_RSTICK_DOWN] = "Kamera runter",
    [UI_BIND_DESC_A] = "Die A-Taste der Switch.", [UI_BIND_DESC_B] = "Die B-Taste der Switch.",
    [UI_BIND_DESC_X] = "Die X-Taste der Switch.", [UI_BIND_DESC_Y] = "Die Y-Taste der Switch.",
    [UI_BIND_DESC_LCLICK] = "Der linke Stick, gedrückt.", [UI_BIND_DESC_RCLICK] = "Der rechte Stick, gedrückt.",
    [UI_BIND_DESC_L] = "Die L-Taste der Switch.", [UI_BIND_DESC_R] = "Die R-Taste der Switch.",
    [UI_BIND_DESC_ZL] = "Die ZL-Taste der Switch.", [UI_BIND_DESC_ZR] = "Die ZR-Taste der Switch.",
    [UI_BIND_DESC_PLUS] = "Die Plus-Taste der Switch.", [UI_BIND_DESC_MINUS] = "Die Minus-Taste der Switch.",
    [UI_BIND_DESC_DPAD] = "Das Steuerkreuz der Switch.",
    [UI_BIND_DESC_MOVE] = "Bewegt die Figur wie der linke Stick. Der linke Stick des Controllers funktioniert immer auch.",
    [UI_BIND_DESC_CAMERA] = "Dreht die Kamera wie der rechte Stick. Die Maus und der rechte Stick des Controllers "
                            "funktionieren immer auch.",
    [UI_KEY_SPACE] = "Leertaste", [UI_KEY_TAB] = "Tab", [UI_KEY_LSHIFT] = "Umschalt links", [UI_KEY_LCTRL] = "Strg links",
    [UI_KEY_UP] = "Pfeil hoch", [UI_KEY_DOWN] = "Pfeil runter", [UI_KEY_LEFT] = "Pfeil links",
    [UI_KEY_RIGHT] = "Pfeil rechts",
    [UI_KEY_MOUSE_L] = "Linke Maustaste", [UI_KEY_MOUSE_R] = "Rechte Maustaste", [UI_KEY_MOUSE_M] = "Mittlere Maustaste",
    [UI_KEY_MOUSE_X1] = "Maustaste 4", [UI_KEY_MOUSE_X2] = "Maustaste 5",
    [UI_KEY_ENTER] = "Enter", [UI_KEY_BACKSPACE] = "Rücktaste", [UI_KEY_RSHIFT] = "Umschalt rechts",
    [UI_KEY_RCTRL] = "Strg rechts", [UI_KEY_LALT] = "Alt", [UI_KEY_CAPSLOCK] = "Feststelltaste", [UI_KEY_INSERT] = "Einfg",
    [UI_KEY_DELETE] = "Entf", [UI_KEY_HOME] = "Pos1", [UI_KEY_END] = "Ende", [UI_KEY_PAGEUP] = "Bild hoch",
    [UI_KEY_PAGEDOWN] = "Bild runter", [UI_KEY_NUM_FMT] = "Num %s",
    [UI_PAD_SOUTH] = "Untere Taste", [UI_PAD_EAST] = "Rechte Taste", [UI_PAD_WEST] = "Linke Taste",
    [UI_PAD_NORTH] = "Obere Taste", [UI_PAD_LSTICK] = "Linker Stick", [UI_PAD_RSTICK] = "Rechter Stick",
    [UI_PAD_L] = "Linke Schultertaste", [UI_PAD_R] = "Rechte Schultertaste", [UI_PAD_START] = "Start", [UI_PAD_BACK] = "Back",
    [UI_PAD_DPAD_LEFT] = "Steuerkreuz links", [UI_PAD_DPAD_UP] = "Steuerkreuz oben", [UI_PAD_DPAD_RIGHT] = "Steuerkreuz rechts",
    [UI_PAD_DPAD_DOWN] = "Steuerkreuz unten", [UI_PAD_ZL] = "Linker Trigger", [UI_PAD_ZR] = "Rechter Trigger",
    [UI_PAD_LPADDLE1] = "Linke Rücktaste", [UI_PAD_RPADDLE1] = "Rechte Rücktaste",
    [UI_PAD_LPADDLE2] = "Linke Rücktaste 2", [UI_PAD_RPADDLE2] = "Rechte Rücktaste 2",
    [UI_PAD_CROSS] = "Kreuz", [UI_PAD_CIRCLE] = "Kreis", [UI_PAD_SQUARE] = "Quadrat", [UI_PAD_TRIANGLE] = "Dreieck",
};

static const Row rows[] = {
    {"en", text_en}, {"ja", text_ja}, {"fr", text_fr}, {"de", text_de}, {"it", text_it}, {"es", text_es},
    {"nl", text_nl}, {"pt", text_pt}, {"ru", text_ru}, {"zh-Hans", text_zh_hans}, {"zh-Hant", text_zh_hant},
    {"ko", text_ko},
};

const char *ui_text_lang(const char *code) {
    static const struct { const char *code, *lang; } map[] = {
        {"en-US", "en"}, {"en-GB", "en"}, {"fr-CA", "fr"}, {"es-419", "es"}, {"pt-BR", "pt"},
        {"zh-CN", "zh-Hans"}, {"zh-TW", "zh-Hant"},
    };
    for (size_t i = 0; i < sizeof map / sizeof *map; i++)
        if (!strcmp(code, map[i].code)) return map[i].lang;
    return code;
}

static const Row *find_row(const char *lang) {
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++)
        if (!strcmp(rows[i].lang, lang)) return &rows[i];
    return NULL;
}

int ui_text_defined(const char *lang, UiTextId id) {
    const Row *r = find_row(lang);
    return (unsigned)id < UI_TEXT_COUNT && r && r->text[id] && *r->text[id];
}

const char *ui_text_in(const char *lang, UiTextId id) {
    if ((unsigned)id >= UI_TEXT_COUNT) return "";
    return ui_text_defined(lang, id) ? find_row(lang)->text[id] : rows[0].text[id];
}

const char *ui_text(UiTextId id) { return ui_text_in(ui_text_lang(ov_language()), id); }

// The menu language, re-read when cfg_version changes. TOTK_MENU_LANG "ru", "de" or "en"; anything else (unset
// included) follows the system UI language: Russian for "ru", "ru-RU", ..., German for "de", "de-DE", ..., else English.
static const char *resolve_menu_lang(void) {
    const char *v = cfg_value("TOTK_MENU_LANG");
    if (v && !strcmp(v, "ru")) return "ru";
    if (v && !strcmp(v, "de")) return "de";
    if (v && !strcmp(v, "en")) return "en";
    const char *sys = plat_ui_language();
    if (sys && (!strcmp(sys, "de") || !strncmp(sys, "de-", 3))) return "de";
    return sys && (!strcmp(sys, "ru") || !strncmp(sys, "ru-", 3)) ? "ru" : "en";
}

const char *menu_text(UiTextId id) {
    static _Atomic(const char *) lang = "en";
    static _Atomic unsigned seen = ~0u;
    unsigned v = cfg_version();
    if (v != atomic_load_explicit(&seen, memory_order_relaxed)) {
        atomic_store_explicit(&lang, resolve_menu_lang(), memory_order_relaxed);
        atomic_store_explicit(&seen, v, memory_order_relaxed);
    }
    return ui_text_in(atomic_load_explicit(&lang, memory_order_relaxed), id);
}
