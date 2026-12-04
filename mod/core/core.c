// Entry point of the reloadable core (gcsd_core.dll): `start_core` reads gcsd_settings.ini and
// installs the hooks of each feature, and the functions in `CORE_API` receive the game events that
// the loader forwards. The core logs through the loader, and the loader owns gcsd.log.
#include <cpuid.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"

// `cpuid` leaves: 1 gives the feature bits, 0x80000000 the highest extended leaf, and the three
// leaves from 0x80000002 the CPU brand text, 16 bytes each in `eax`, `ebx`, `ecx`, `edx` order.
#define CPUID_FEATURES_LEAF 1
#define CPUID_EXTENDED_LEAF 0x80000000u
#define CPUID_BRAND_FIRST_LEAF 0x80000002u
#define CPUID_BRAND_LEAF_COUNT 3
#define CPUID_BRAND_LENGTH 48
#define LOG_LINE_SIZE 512
#define STATUS_TEXT_SIZE 64
#define KEY_TEXT_SIZE 64               // each key line has at most 26 characters
#define HUD_KEY VK_F10                 // shows or hides the HUD text
#define KEY_DOWN_BIT 0x8000            // top bit of `GetAsyncKeyState`: the key is down now

static const CoreHost *host;
static SYSTEMTIME core_load_time;
// Starting values of the settings. `start_mod_options` then applies the Mod options page
// defaults, and `read_config` the lines of gcsd_settings.ini. The loader loads a fresh copy of the
// DLL each time, so each load starts again from these values.
static ModConfig mod_config = {
    .reverse_key = VK_MENU,
    .is_log_on = true,
    .ui_scale_factor = DEFAULT_UI_SCALE,      // mod choice; its slider resets to it (ui_scale.c)
    .menu_scale_factor = DEFAULT_MENU_SCALE,  // mod choice; its slider resets to it (ui_scale.c)
    .music_loop_pause_seconds = 0,
    .is_hit_slowdown_disabled = true,
    // STALE: now 0.6, the mod default of the AI voice slider (ai_voice_volume.c)
    .ai_voice_volume = 0.6f,           // the default of the game's voice slider
    .grass_density_percent = 100,
    .grass_distance_meters = 1100,
    .grass_size_percent = 80,
    .grass_brightness_percent = 100,
    .grass_wind_percent = 200,
    .grass_gust_sheen_percent = 70,
    .grass_gust_sheen_fog_percent = 70,
    .grass_sparsity_percent = 20,
    .grass_edge_softness_percent = 80,
    .tree_wind_percent = 70,
    .tree_leaf_grass_color_percent = 50,
};
static bool is_hud_visible = true;
static bool was_hud_key_down;


// `write_log` formats a line and passes it to the loader, which writes it to gcsd.log.
void write_log(const char *format, ...) {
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
    write_log("CPU: %s; SSE2 %s, SSE4.1 %s", name, has_sse2 ? "yes" : "no",
              has_sse4_1 ? "yes" : "no");
    if (!has_sse2 || !has_sse4_1)
        write_log("CPU: the mod needs SSE2 and SSE4.1, the game could crash");
}


// `get_game_folder_path` returns the folder of gc.exe that the loader found.
const char *get_game_folder_path(void) {
    return host->game_folder_path;
}


// `update_hud_visibility` toggles the HUD text once each time the HUD key goes down. Holding the
// key down does not toggle it again.
static void update_hud_visibility(void) {
    bool is_key_down = (GetAsyncKeyState(HUD_KEY) & KEY_DOWN_BIT) != 0;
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
    // tracks, which the fog and trample updates below change.
    finish_grass_build();
    // Temporary frame profiler (profile_debug.c).
    profile_note_frame_debug();
    profile_watch_present_debug(context);
    double profile_start = profile_now_debug();
    // The 2D item draw clears the text it shows. Text that it did not show is dropped here;
    // otherwise, rows and the badge of an older frame could stay in the queue.
    clear_overlay_text();
    int frame_rate = count_frame();
    note_ui_scale_frame();
    bool is_on;
    bool is_mission = is_mission_running(&is_on);
    note_crush_frame(is_mission && is_on);
    note_squad_boarding_frame(is_mission && is_on);
    // The grass draw ignores the mod switch, and so does the track record that it uses. The fog
    // of war has its own settings instead.
    double trample_start = profile_now_debug();
    note_trample_frame(is_mission);
    profile_add_debug(PROFILE_TRAMPLE, trample_start);
    double fog_start = profile_now_debug();
    note_fog_frame(is_mission);
    profile_add_debug(PROFILE_FOG_FRAME, fog_start);
    queue_dropship_call_badge();
    profile_add_debug(PROFILE_FRAME_FEATURES, profile_start);

    // Screenshots work in the menus too, but the HUD text and the HUD and texture switch keys
    // apply only in a mission. The texture switch key is read before the visibility check;
    // otherwise, it would do nothing while the HUD text is hidden.
    note_screenshot_frame(context);
    if (!is_mission)
        return;
    update_hud_visibility();
    note_texture_switch_frame();
    // The next frame is saved as a screenshot while one is pending, and must not show the text.
    if (!is_hud_visible || is_screenshot_pending())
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
    queue_hud_text(lines, line_count);
}


// `stop_core` undoes what the core changed in the game before the loader unloads it, and keeps
// the blocked-disc records for the next core. Worker threads stop before the unload; they would
// crash if they ran core code after it. TODO: confirm whether the order of the steps matters.
static void stop_core(void) {
    stop_profile_debug();
    finish_grass_build();
    stop_workers();
    stop_bridge();
    stop_resolution();
    stop_ui_scale();
    stop_hardware_transform();
    stop_large_textures();
    stop_terrain_detail_range();
    stop_heal_beam_width();
    // The gc.exe import slot of `CreateFileA` points into the core until this step restores it.
    stop_texture_switch();
    keep_blocked_discs();
}


// STALE: the cloud layer is removed
// `note_map_loaded_in_core` applies the accepted Mod options that wait for a mission start, and
// has the grass, the cloud layer, the fog of war, and the game weed count prepare for the new
// map. It then passes the map load to `note_map_loaded`.
static void note_map_loaded_in_core(const char *map_name) {
    apply_mission_start_options();
    note_grass_map_loaded(map_name);
    note_fog_map_loaded();
    note_game_weeds_map_loaded();
    note_trees_map_loaded();
    note_map_loaded(map_name);
}


static const CoreApi CORE_API = {
    .note_squad_update = note_squad_update,
    .note_route = note_route,
    .tick_formation_mover = tick_formation_mover,
    .note_map_loaded = note_map_loaded_in_core,
    .note_squad_destroyed = note_squad_destroyed,
    .note_frame_shown = note_frame_shown,
    .stop_core = stop_core,
    .get_core_heap = get_core_heap,
    .note_group_positions = note_group_positions,
};


// `start_core` is the export that the loader calls after each load of the core. It reads the
// settings, installs the hooks of each feature through the loader, and returns the functions
// for the game events.
__declspec(dllexport) const CoreApi *start_core(const CoreHost *core_host) {
    // The load time shows in the HUD text as the time of the last core update.
    host = core_host;
    GetLocalTime(&core_load_time);
    // The Mod page defaults come first; the settings file then overwrites the ones that it sets.
    start_mod_options(&mod_config);
    read_config(&mod_config);
    start_bridge();
    log_cpu_features();

    // The loader records each hook installed through `install_hook` and removes it at unload.
    // The loader itself hooks only the base mover tick (0x50e5b0). Order and Phoenix ground
    // vehicles are hover movers with their own tick (0x513f50); without the hover tick hook, the
    // mod would not drive them.
    install_hover_tick_hook(host->install_hook);
    install_ground_click_hook(host->install_hook);
    install_reverse_order_hook(host->install_hook, &mod_config);
    install_crush_hook(host->install_hook);
    install_hit_slowdown_hook(host->install_hook, &mod_config);
    install_search_budget_hook(host->install_hook);
    install_apc_exit_hooks(host->install_hook);
    install_dropship_call_hooks(host->install_hook, &mod_config);
    install_dropship_heal_hook(host->install_hook);
    install_dropship_faction_fix(host->install_hook);
    install_middle_rotate_hook(host->install_hook);
    install_group_focus_hook(host->install_hook, &mod_config);
    install_music_loop_hook(host->install_hook, &mod_config);
    install_ai_voice_hooks(host->install_hook, &mod_config);
    install_resolution_hook(host->install_hook, &mod_config);
    install_ui_scale_hook(host->install_hook, &mod_config);
    install_options_page_hooks(host->install_hook);
    install_mod_options_hook(host->install_hook);
    install_title_screen_hooks(host->install_hook);
    // The game loads its fonts at start, and the font load hook (0x431ac0) must be in place by
    // then. The mod would have no large copy of a font that the game loaded before the hook.
    install_hd_font_hooks(host->install_hook);
    install_overlay_hook(host->install_hook);
    install_grass_hook(host->install_hook, &mod_config);
    install_game_weed_hook(host->install_hook, &mod_config);
    install_terrain_renderer(host->install_hook, &mod_config);
    install_hardware_transform();
    install_fog_hook(host->install_hook, &mod_config);
    install_fog_minimap_hook(host->install_hook, &mod_config);
    install_terrain_detail_range();
    install_heal_beam_width();
    install_large_textures();
    install_texture_switch();
    return &CORE_API;
}
