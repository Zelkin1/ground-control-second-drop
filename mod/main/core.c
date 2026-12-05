// This file holds the entry point of the reloadable core (gcsd_core.dll). `start_core` reads
// gcsd_settings.ini and installs the hooks of each feature, and the functions in `CORE_API`
// receive the game events that the loader forwards. The core logs through the loader, and the
// loader owns gcsd.log.
#include <cpuid.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "core.h"
#include "game_textures.h"
#include "gameplay.h"
#include "graphics.h"
#include "interface.h"
#include "overlay.h"
#include "pathfinding.h"
#include "profiler.h"
#include "settings.h"
#include "sound.h"

// `cpuid` leaves: 1 gives the feature bits, 0x80000000 the highest extended leaf, and the three
// leaves from 0x80000002 the CPU brand text, 16 bytes each in `eax`, `ebx`, `ecx`, `edx` order.
#define CPUID_FEATURES_LEAF 1
#define CPUID_EXTENDED_LEAF 0x80000000u
#define CPUID_BRAND_FIRST_LEAF 0x80000002u
#define CPUID_BRAND_LEAF_COUNT 3
#define CPUID_BRAND_LENGTH 48
#define LOG_LINE_SIZE 512
#define STATUS_TEXT_SIZE 64
#define KEY_TEXT_SIZE 64           // each key line has at most 26 characters
#define HUD_KEY VK_F10             // shows or hides the HUD text
#define KEY_DOWN_BIT 0x8000        // top bit of `GetAsyncKeyState`: the key is down now

static const CoreHost *host;
static SYSTEMTIME core_load_time;
// The settings start with only the log on. `start_core` then applies the defaults
// of the settings table (settings.c), and `settings_read_file` the lines of gcsd_settings.ini. The
// loader loads a fresh copy of the DLL each time, and each load starts again from these values.
static ModConfig mod_config = {
    .is_log_on = true,
};
static bool is_hud_visible = true;
static bool was_hud_key_down;


// `mod_write_log` formats a line and passes it to the loader. The loader writes the line to
// gcsd.log.
void mod_write_log(const char *format, ...) {
    // A line logged before `start_core` would otherwise use a NULL `host`.
    if (!host || !mod_config.is_log_on)
        return;
    char line[LOG_LINE_SIZE];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    host->write_log_line(line);
}


// `log_cpu_features` logs the CPU name and whether it has SSE2 and SSE4.1, with a warning when
// one of them is missing.
static void log_cpu_features(void) {
    unsigned int eax = 0;
    unsigned int ebx = 0;
    unsigned int ecx = 0;
    unsigned int edx = 0;

    // The brand text stays "unknown CPU" on a CPU without the brand leaves. The CPU pads the text
    // with leading spaces on some models, and `name` skips them.
    char brand[CPUID_BRAND_LENGTH + 1] = "unknown CPU";
    unsigned int highest_extended_leaf = __get_cpuid_max(CPUID_EXTENDED_LEAF, NULL);
    unsigned int last_brand_leaf = CPUID_BRAND_FIRST_LEAF + CPUID_BRAND_LEAF_COUNT - 1;
    if (highest_extended_leaf >= last_brand_leaf) {
        for (int leaf_index = 0; leaf_index < CPUID_BRAND_LEAF_COUNT; leaf_index++) {
            unsigned int registers[4] = {0};
            __get_cpuid(CPUID_BRAND_FIRST_LEAF + leaf_index, &registers[0], &registers[1],
                        &registers[2], &registers[3]);
            memcpy(&brand[leaf_index * sizeof registers], registers, sizeof registers);
        }
        brand[CPUID_BRAND_LENGTH] = '\0';
    }
    const char *name = brand;
    while (*name == ' ')
        name++;

    // build.sh compiles the core with `-msse2` and `-msse4.1`, and any core function could use
    // these instructions. On a CPU without them, the game could crash.
    __get_cpuid(CPUID_FEATURES_LEAF, &eax, &ebx, &ecx, &edx);
    bool has_sse2 = (edx & bit_SSE2) != 0;
    bool has_sse4_1 = (ecx & bit_SSE4_1) != 0;
    mod_write_log("core: CPU: %s; SSE2 %s, SSE4.1 %s", name, has_sse2 ? "yes" : "no",
                  has_sse4_1 ? "yes" : "no");
    if (!has_sse2 || !has_sse4_1)
        mod_write_log("core: CPU: the mod needs SSE2 and SSE4.1, the game could crash");
}


// `mod_get_game_folder_path` returns the folder of gc.exe that the loader found.
const char *mod_get_game_folder_path(void) {
    return host->game_folder_path;
}


// `update_hud_visibility` toggles the HUD text once each time the HUD key goes down. Holding the
// key down does not toggle it again.
static void update_hud_visibility(void) {
    bool is_key_down = ((uint16_t)GetAsyncKeyState(HUD_KEY) & KEY_DOWN_BIT) != 0;
    if (is_key_down && !was_hud_key_down)
        is_hud_visible = !is_hud_visible;
    was_hud_key_down = is_key_down;
}


// `get_function_key_number` returns the number shown on a function key, such as 9 for `VK_F9`.
// It relies on the codes of F1 to F12 being consecutive.
static int get_function_key_number(int virtual_key) {
    return virtual_key - VK_F1 + 1;
}


// `note_frame_shown` runs the per-frame work of each feature, and queues the HUD text for the
// next frame during a mission: mod state, frame rate, clock, time of the last core load, and the
// keys of the mod.
static void note_frame_shown(void *context) {
    // The grass build jobs of the next frame must finish first. They read the fog of war and the
    // tracks, and the fog and trample updates below change both.
    grass_finish_build();

    // The frame profiler (profiler.c) measures the frames only while the `profiler` setting is on,
    // and logs its reports only during a mission.
    bool is_on;
    bool is_mission = bridge_is_mission_running(&is_on);
    profiler_update_frame(context, mod_config.is_profiler_on, is_mission);
    double profile_start = profiler_now();
    // The 2D item draw clears the text it shows. Text that it did not show is dropped here;
    // otherwise, rows and the badge of an older frame could stay in the queue.
    overlay_clear_text();
    int frame_rate = overlay_count_frame();
    ui_scale_note_frame();
    crush_note_frame(is_mission && is_on);
    squad_boarding_note_frame(is_mission && is_on);
    // The grass draw ignores the mod switch, and so does the track record that it uses. The fog
    // of war has its own settings instead.
    double trample_start = profiler_now();
    grass_note_trample_frame(is_mission);
    profiler_add(PROFILE_TRAMPLE, trample_start);
    double fog_start = profiler_now();
    fog_note_frame(is_mission);
    profiler_add(PROFILE_FOG_FRAME, fog_start);
    dropship_queue_call_badge();
    profiler_add(PROFILE_FRAME_FEATURES, profile_start);

    // Screenshots work in the menus too, but the HUD text and the HUD and texture switch keys
    // apply only in a mission. The texture switch key is read before the visibility check;
    // otherwise, it would do nothing while the HUD text is hidden.
    screenshot_note_frame(context);
    if (!is_mission)
        return;
    update_hud_visibility();
    textures_note_texture_switch_frame();
    // The next frame is saved as a screenshot while one is pending, and must not show the text.
    if (!is_hud_visible || screenshot_is_pending())
        return;

    SYSTEMTIME now;
    GetLocalTime(&now);
    char status_text[STATUS_TEXT_SIZE];
    snprintf(status_text, sizeof status_text,
             "GC Second Drop: %s   %d fps   %02d:%02d:%02d   updated %02d:%02d:%02d",
             is_on ? "on" : "off", frame_rate, now.wHour, now.wMinute, now.wSecond,
             core_load_time.wHour, core_load_time.wMinute, core_load_time.wSecond);

    // One line per key, in key order.
    char hud_key_text[KEY_TEXT_SIZE];
    char texture_key_text[KEY_TEXT_SIZE];
    char screenshot_key_text[KEY_TEXT_SIZE];
    snprintf(hud_key_text, sizeof hud_key_text, "F%d: show/hide this text",
             get_function_key_number(HUD_KEY));
    snprintf(texture_key_text, sizeof texture_key_text, "F%d: original/mod textures",
             get_function_key_number(TEXTURE_SWITCH_KEY));
    snprintf(screenshot_key_text, sizeof screenshot_key_text, "F%d: screenshot",
             get_function_key_number(SCREENSHOT_KEY));
    const char *lines[] = {status_text, hud_key_text, texture_key_text, screenshot_key_text};
    int line_count = sizeof lines / sizeof lines[0];
    overlay_queue_hud_text(lines, line_count);
}


// `stop_core` undoes what the core changed in the game before the loader unloads it, and keeps
// the blocked-disc records for the next core. Worker threads stop before the unload; they would
// crash if they ran core code after it. TODO: confirm whether the order of the steps matters.
static void stop_core(void) {
    profiler_stop();
    grass_finish_build();
    workers_stop();
    bridge_stop();
    resolution_stop();
    ui_scale_stop();
    hardware_transform_stop();
    textures_stop_large();
    terrain_stop_detail_range();
    heal_beams_stop_beam_width();
    // The gc.exe import slot of `CreateFileA` points into the core until this step restores it.
    textures_stop_texture_switch();
    dropship_keep_blocked_discs();
}


// `note_map_loaded_in_core` prepares the features for the new map: the Mod options that wait for
// a mission start, the grass, the fog of war, the game weed count, the trees, the dropship calls,
// and the group focus. It then passes the map load to `bridge_note_map_loaded`.
static void note_map_loaded_in_core(const char *map_name) {
    mod_options_apply_mission_start();
    grass_note_map_loaded(map_name);
    fog_note_map_loaded();
    grass_note_game_weeds_map_loaded();
    trees_note_map_loaded();
    dropship_reset_calls();
    group_focus_reset();
    bridge_note_map_loaded(map_name);
    // After a core reload, the loader calls this function for the current map, and the disc
    // records that the old core kept are restored. `bridge_note_map_loaded` clears the
    // blocked-disc table (`maps_select_map_clearance`); restored before it, the records would be
    // lost.
    dropship_restore_blocked_discs();
}


static const CoreApi CORE_API = {
    .api_version = CORE_API_VERSION,
    .note_squad_update = bridge_note_squad_update,
    .note_route = bridge_note_route,
    .tick_formation_mover = bridge_tick_formation_mover,
    .note_map_loaded = note_map_loaded_in_core,
    .note_squad_destroyed = bridge_note_squad_destroyed,
    .note_frame_shown = note_frame_shown,
    .stop_core = stop_core,
    .get_core_heap = core_get_heap,
    .note_group_positions = groups_note_group_positions,
};


// `start_core` is the export that the loader calls after each load of the core. It reads the
// settings, installs the hooks of each feature through the loader, and returns the functions
// for the game events, or NULL when the loader has another interface version.
__declspec(dllexport) const CoreApi *start_core(const CoreHost *core_host) {
    // A loader of another version could pass a `CoreHost` with another field layout, and the core
    // would then call wrong addresses through it.
    if (core_host->api_version != CORE_API_VERSION)
        return NULL;

    // The load time shows in the HUD text as the time of the last core update.
    host = core_host;
    GetLocalTime(&core_load_time);
    // The defaults of the settings table come first; the settings file then overwrites the ones
    // that it sets.
    settings_apply_setting_defaults(&mod_config);
    mod_options_start(&mod_config);
    settings_read_file(&mod_config);
    bridge_start();
    log_cpu_features();

    // The loader records each hook installed through `loader_install_hook` and removes it at
    // unload. The loader itself hooks only the base mover tick (0x50e5b0). Order and Phoenix
    // ground vehicles are hover movers with their own tick (0x513f50); without the hover tick
    // hook, the mod would not drive them.
    bridge_install_hover_tick_hook(host->install_hook);
    ground_click_install_hook(host->install_hook);
    reverse_order_install_hook(host->install_hook, &mod_config);
    crush_install_hook(host->install_hook);
    hit_slowdown_install_hook(host->install_hook, &mod_config);
    search_budget_install_hook(host->install_hook);
    tree_removal_install_hook(host->install_hook, &mod_config);
    procedural_trees_install_hook(host->install_hook, &mod_config);
    apc_exit_install_hooks(host->install_hook);
    dropship_install_call_hooks(host->install_hook, &mod_config);
    dropship_install_heal_hook(host->install_hook);
    dropship_install_faction_fix(host->install_hook);
    middle_rotate_install_hook(host->install_hook);
    group_focus_install_hook(host->install_hook, &mod_config);
    music_loop_install_hook(host->install_hook, &mod_config);
    ai_voice_install_hooks(host->install_hook, &mod_config);
    resolution_install_hook(host->install_hook, &mod_config);
    ui_scale_install_hook(host->install_hook, &mod_config);
    options_page_install_hooks(host->install_hook);
    mod_options_install_hook(host->install_hook);
    title_screen_install_hooks(host->install_hook);
    // The game loads its fonts at start, and the font load hook (0x431ac0) must be in place by
    // then. The mod would have no large copy of a font that the game loaded before the hook.
    fonts_install_hd_font_hooks(host->install_hook);
    overlay_install_hook(host->install_hook);
    grass_install_hook(host->install_hook, &mod_config);
    grass_install_game_weed_hook(host->install_hook, &mod_config);
    terrain_install_renderer(host->install_hook, &mod_config);
    hardware_transform_install();
    fog_install_hook(host->install_hook, &mod_config);
    fog_install_minimap_hook(host->install_hook, &mod_config);
    terrain_install_detail_range();
    heal_beams_install_beam_width();
    textures_install_large();
    textures_install_texture_switch();
    game_textures_install_hooks(host->install_hook);
    return &CORE_API;
}
