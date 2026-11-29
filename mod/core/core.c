// Entry point of the reloadable core (gcmod_core.dll): `start_core` reads gcmod.ini and installs
// the hooks of each feature, and the functions in `CORE_API` receive the game events that the
// loader forwards. The core logs through the loader, which owns gcmod.log.
#include <stdarg.h>
#include <stdio.h>
#include <windows.h>

#include "mod.h"

#define LOG_LINE_SIZE 512
#define STATUS_TEXT_SIZE 64
#define KEY_TEXT_SIZE 64               // each key line has at most 26 characters
#define HUD_KEY VK_F10                 // shows or hides the HUD text
#define KEY_DOWN_BIT 0x8000            // top bit of `GetAsyncKeyState`: the key is down now

static const CoreHost *host;
static SYSTEMTIME core_load_time;
// Defaults for the settings that gcmod.ini leaves out. The loader loads a fresh copy of the DLL
// each time, so each load starts again from these values.
static ModConfig mod_config = {
    .reverse_key = VK_MENU,
    .is_log_on = true,
    .middle_rotate_sensitivity = 1,
    .music_loop_pause_seconds = 10,
    .is_hit_slowdown_disabled = true,
    .is_screenshot_on = true,
    .ai_voice_volume = 0.9f,           // the default of the game's voice slider
};
static bool is_hud_visible = true;
static bool was_hud_key_down;


// `write_log` formats a line and passes it to the loader, which writes it to gcmod.log.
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


// `note_frame_shown` runs the per-frame work of each feature, and draws the HUD text during a
// mission: mod state, frame rate, clock, time of the last core load, and the keys of the mod.
static void note_frame_shown(void *context) {
    int frame_rate = count_frame();
    note_ui_scale_frame();
    bool is_on;
    bool is_mission = is_mission_running(&is_on);
    note_crush_frame(is_mission && is_on);
    note_squad_boarding_frame(is_mission && is_on);
    draw_dropship_call_frame(context);

    // Screenshots work in the menus too, but the HUD text and the HUD and texture switch keys
    // apply only in a mission. The texture switch key is read before the visibility check;
    // otherwise, it would do nothing while the HUD text is hidden.
    note_screenshot_frame(context, mod_config.is_screenshot_on);
    if (!is_mission)
        return;
    update_hud_visibility();
    note_texture_switch_frame();
    if (!is_hud_visible)
        return;

    SYSTEMTIME now;
    GetLocalTime(&now);
    char status_text[STATUS_TEXT_SIZE];
    snprintf(status_text, sizeof status_text,
             "GC Second Drop: %s   %d fps   %02d:%02d:%02d   updated %02d:%02d:%02d",
             is_on ? "on" : "off", frame_rate, now.wHour, now.wMinute, now.wSecond,
             core_load_time.wHour, core_load_time.wMinute, core_load_time.wSecond);

    // One line per key, in key order. The screenshot key comes last; with the screenshot
    // setting off, its line is dropped from the end.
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
    if (!mod_config.is_screenshot_on)
        line_count--;
    draw_hud_text(context, lines, line_count);
}


// `stop_core` undoes what the core changed in the game before the loader unloads it. Worker
// threads stop first; they would crash if they ran core code after the unload.
// TODO: confirm whether the order of the other steps matters.
static void stop_core(void) {
    stop_workers();
    stop_bridge();
    stop_resolution();
    stop_ui_scale();
    stop_large_textures();
    // The gc.exe import slot of `CreateFileA` points into the core until this step restores it.
    stop_texture_switch();
    // The fonts are GDI objects outside the core heap; destroying that heap would not free them.
    release_overlay_fonts();
}


static const CoreApi CORE_API = {
    .note_squad_update = note_squad_update,
    .note_route = note_route,
    .tick_formation_mover = tick_formation_mover,
    .note_map_loaded = note_map_loaded,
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
    read_config(&mod_config);
    start_bridge();

    // The loader records each hook installed through `install_hook` and removes it at unload.
    // It hooks only the base mover tick (0x50e5b0). Order and Phoenix ground vehicles are hover
    // movers with their own tick (0x513f50); without the hover tick hook, the mod would not
    // drive them.
    install_hover_tick_hook(host->install_hook);
    install_ground_click_hook(host->install_hook);
    install_reverse_order_hook(host->install_hook, &mod_config);
    install_crush_hook(host->install_hook);
    install_hit_slowdown_hook(host->install_hook, &mod_config);
    install_dropship_call_hooks(host->install_hook, &mod_config);
    install_dropship_heal_hook(host->install_hook, &mod_config);
    install_dropship_faction_fix(host->install_hook, &mod_config);
    install_middle_rotate_hook(host->install_hook, &mod_config);
    install_group_focus_hook(host->install_hook);
    install_music_loop_hook(host->install_hook, &mod_config);
    install_ai_voice_hooks(host->install_hook, &mod_config);
    install_resolution_hook(host->install_hook, &mod_config);
    install_ui_scale_hook(host->install_hook, &mod_config);
    install_large_textures();
    install_texture_switch();
    return &CORE_API;
}
