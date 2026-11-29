// Declarations shared by the two DLLs of the mod: the loader (wsock32.dll, mod/loader/) and the
// reloadable core (gcmod_core.dll, the other folders). Each function is defined in only one of
// them, except the first two below, which each DLL defines for its own use.
#ifndef MOD_H
#define MOD_H

#include <stdbool.h>
#include <stdint.h>

#include "core_api.h"

// `write_log` formats one line and appends it to gcmod.log in the game folder. In the core, it
// writes nothing while the `log` setting is off.
void write_log(const char *format, ...);
// `get_game_folder_path` returns the folder of gc.exe, ending with a backslash, or "" when it
// is unknown.
const char *get_game_folder_path(void);

// Loader (mod/loader/)

// `start_mod` opens the log, prepares core reloads, and installs the loader hooks. `DllMain` of
// wsock32.dll calls it once, when the game loads the DLL.
void start_mod(void);
// `write_log_line` appends `line` to the log as is; the core writes its log lines through it.
void write_log_line(const char *line);
// `install_hook` redirects the game function at `address` to `hook` with a 5-byte jump.
// `stolen_length` is the byte count of whole instructions that the jump overwrites, from 5 to
// 16. Returns a trampoline that calls the original function, or NULL on failure.
void *install_hook(uintptr_t address, int stolen_length, const void *hook);
// `remove_hook` puts back the bytes that `install_hook` overwrote and frees `trampoline`.
// Returns false when the code memory cannot be made writable.
bool remove_hook(uintptr_t address, void *trampoline, int stolen_length);
// `install_game_hooks` installs the loader hooks that forward game events to the core. Returns
// false at the first hook that fails; the hooks after it are then missing.
bool install_game_hooks(void);
// `start_core_loader` sets the paths of the core DLL and its loaded copy, and watches the game
// folder for changes.
void start_core_loader(void);
// `update_core` loads the core again when its file changed; the frame hook calls it each frame.
void update_core(void);
// `get_core` returns the functions of the loaded core, or NULL while no core is loaded.
const CoreApi *get_core(void);
// `remember_map_name` keeps the name of the last loaded map, which a newly loaded core receives.
void remember_map_name(const char *map_name);

// Settings read from gcmod.ini. Each load of the core starts from the defaults in core.c, and
// `read_config` overwrites the ones that the file sets.
typedef struct {
    int reverse_key;                   // virtual key (alt, ctrl or shift) for backward moves
    bool is_log_on;
    bool is_modern_resolution_on;      // adds sizes above 1024x768 to the video menu
    int saved_resolution_width;        // 0: no modern size saved
    int saved_resolution_height;
    float ui_scale_factor;             // above 1; 0: the interface keeps its size in pixels
    float middle_rotate_sensitivity;   // factor on the camera turn per pixel of mouse movement
    bool is_music_loop_on;
    bool is_hit_slowdown_disabled;
    bool is_dropship_call_on;
    int music_loop_pause_seconds;
    bool is_dropship_reinforce_on;
    bool is_dropship_heal_on;          // called dropships heal, and VABs do not
    bool is_screenshot_on;
    bool is_dropship_faction_fix_on;   // Order model for 10 script dropships marked Crayven
    bool is_ai_voice_slider_on;        // adds an AI voice slider to the General options page
    float ai_voice_volume;             // 0 to 1, for the computer's voice announcements
} ModConfig;

// `read_config` applies each "name = value" line of gcmod.ini to `config` and logs the lines
// that it cannot use. Other names set the movement mode and the on/off switches of sim.h.
void read_config(ModConfig *config);
// `save_config_line` writes "`name` = `value`" into gcmod.ini in place of every line that sets
// `name`, or at the end, and keeps every other line. Returns false, with the file unchanged, when
// the file is missing or cannot be replaced.
bool save_config_line(const char *name, const char *value);

// Formation following (mod/pathfinding/)

// `start_bridge` prepares the formation state when the core loads.
void start_bridge(void);
// `stop_bridge` hands the units of each squad in formation back to the game movement before a
// core unload.
void stop_bridge(void);
// `stop_workers` stops the worker threads and waits for them; extra calls do nothing.
void stop_workers(void);
// `note_squad_update` runs at each game update of a squad. It registers the squad and records
// that a mission is running.
void note_squad_update(void *squad_object);
// `note_route` copies the route that the game gave the squad, and ignores a repeat of the
// current order.
void note_route(void *squad_object, const void *route_list);
// `tick_formation_mover` moves the unit of `mover` in its formation. Returns false when the
// game should move it.
bool tick_formation_mover(void *mover);
// `install_hover_tick_hook` hooks the tick of hover movers (Order and Phoenix ground vehicles)
// with `tick_formation_mover`. A failed hook is only logged, and hover units then keep the game
// movement.
void install_hover_tick_hook(InstallHookFunction install_hook);
// `note_map_loaded` clears every squad, resets the dropship calls and the group focus, and
// selects the clearance data of `map_name`. It runs at each map load, and also when a new core
// loads during a mission.
void note_map_loaded(const char *map_name);
// `is_mission_running` returns whether a mission is running, that is, whether the game updated
// a squad within the last second. It also writes whether the mod is on to `is_on`.
bool is_mission_running(bool *is_on);
// `note_squad_destroyed` frees the slot of a squad that the game destroys.
void note_squad_destroyed(void *squad_object);
// `note_move_order` records whether the next route of the squad is a backward move, which only
// player squads get.
void note_move_order(void *squad_object, bool is_reverse_order);
// `note_squad_refilled` records that a member joined the squad. The next order then starts a
// new formation set-up that includes the new member, even when it repeats the current order.
void note_squad_refilled(void *squad_object);
// `get_game_squad` returns the game squad object in slot `slot_index`, or NULL for a free slot.
void *get_game_squad(int slot_index);

// Gameplay changes (mod/gameplay/). Each `install_*` function does nothing while its feature is
// off, and logs the hooks that fail.

void install_reverse_order_hook(InstallHookFunction install_hook, const ModConfig *config);
void install_crush_hook(InstallHookFunction install_hook);
void install_hit_slowdown_hook(InstallHookFunction install_hook, const ModConfig *config);
void install_dropship_call_hooks(InstallHookFunction install_hook, const ModConfig *config);
// `install_dropship_faction_fix` gives the Order model to the base game script dropships that
// name the Crayven force but land Order units.
void install_dropship_faction_fix(InstallHookFunction install_hook, const ModConfig *config);
// `draw_dropship_call_frame` draws the number of calls left on the dropship button when the
// button was shown in this frame.
void draw_dropship_call_frame(void *context);
// `install_dropship_heal_hook` stops the VAB heal, and lets healed aircraft lose their hurt
// smoke on the clients. The heal around called dropships runs in the dropship server hooks,
// which `install_dropship_call_hooks` installs.
void install_dropship_heal_hook(InstallHookFunction install_hook, const ModConfig *config);
// `reset_dropship_calls` gives the mission its full number of dropship calls, which is half the
// number of game dropships in the mission, rounded up.
// `note_map_loaded` calls it at each map load, which includes loading a saved game.
void reset_dropship_calls(void);
// `note_crush_frame` runs each frame. It runs the run-over kills while `is_active` and the
// `crush` switch is on, and clears their unit lists otherwise.
void note_crush_frame(bool is_active);
void note_squad_boarding_frame(bool is_active);

// Text drawn over the frame (mod/core/overlay.c). `context` is the D3DX context of the game.

// `draw_hud_text` draws `lines` in grey at the top right of the frame, one below the other.
void draw_hud_text(void *context, const char *const *lines, int line_count);
// Rectangle in screen pixels, with the fields of a Windows `RECT`.
typedef struct {
    int left;
    int top;
    int right;
    int bottom;
} ScreenBox;

// `draw_badge_text` draws `text` in white with a black outline in the bottom right corner of
// `box`, with letters sized to the box height.
void draw_badge_text(void *context, const char *text, const ScreenBox *box);
// `count_frame` counts one frame and returns the frame rate, updated every half second.
int count_frame(void);
// `release_overlay_fonts` deletes the overlay fonts; they would leak at each core unload.
void release_overlay_fonts(void);
// `note_screenshot_frame` runs each frame. It saves a screenshot when `is_on` and the
// screenshot key is pressed, and shows the path of the last saved file.
void note_screenshot_frame(void *context, bool is_on);

// `note_group_positions` runs after the game places the squads of a group order, and keeps each
// squad on its own side of the row.
void note_group_positions(void *game_interface);

// Interface changes (mod/interface/, mod/sound/). As above, each `install_*` function does
// nothing while its feature is off, and logs the hooks that fail.

void install_ground_click_hook(InstallHookFunction install_hook);

// Ring markers on the ground (mod/interface/ground_ring.c).
// `load_game_texture` returns the game texture of the image file `file_name`, or NULL when it
// cannot be loaded. The game frees all textures at a renderer reset, such as a mission load, and
// a texture kept from before would then be invalid.
void *load_game_texture(const char *file_name);
// `build_ground_ring` creates a dotted ring marker of `radius_meters` on the game heap. The ring
// is never freed; callers keep it and draw it again in later frames.
void *build_ground_ring(float radius_meters);
// `draw_ground_ring` draws `ring` with `texture` around the map point (`x`, `y`) in this frame.
// Each ring can be drawn only once per frame: the game queues pointers to the ring lines, which
// a second draw would change.
void draw_ground_ring(void *ring, float x, float y, void *texture);
// `build_ground_outline` creates a dotted outline marker on the game heap: a closed line through
// as many points as a ring of `radius_meters` has segments. The outline does not turn, and its
// points lie on a 1 m circle until `set_ground_outline_point` moves them. It is never freed and
// is drawn with `draw_ground_ring`.
void *build_ground_outline(float radius_meters);
// `get_ground_outline_point_count` returns the number of points in `outline`.
int get_ground_outline_point_count(const void *outline);
// `set_ground_outline_point` moves the point `point_index` of `outline` to the map offset
// (`x_offset`, `y_offset`) in meters from the position that `draw_ground_ring` gets.
void set_ground_outline_point(void *outline, int point_index, float x_offset, float y_offset);
// `draw_force_fire_rings` draws a red ring around each selected squad while the force-fire key is
// held. Around the mean member position, the ring shows where the first armed member can hit: a
// circle of its weapon range, or for artillery an outline that shrinks where the ground rises
// above the shell launch height. The cursor hook in mod/gameplay/dropship_call.c calls it.
void draw_force_fire_rings(const void *game_interface);

void install_middle_rotate_hook(InstallHookFunction install_hook, const ModConfig *config);

// `install_group_focus_hook` hooks the group selection of the game. A double press of a group key
// then moves the camera to a squad of that group, and each further double press moves it to the
// next squad. With `is_group_center_on` (gcmod.ini `groupcenter`), the camera centers on the
// squad; otherwise, it tracks the squad. It reads this switch and `is_group_focus_on` (gcmod.ini
// `groupfocus`) from sim.h, not from `ModConfig`.
void install_group_focus_hook(InstallHookFunction install_hook);
// `reset_group_focus` stops the camera from tracking a squad. `note_map_loaded` calls it, since
// a new mission has a new game interface and other squads.
void reset_group_focus(void);

void install_music_loop_hook(InstallHookFunction install_hook, const ModConfig *config);
// `install_ai_voice_hooks` adds the AI voice slider, which sets the volume for the computer's
// voice announcements and saves it as `ai_voice_volume` in gcmod.ini. The game's voice slider
// then sets only the other voices.
void install_ai_voice_hooks(InstallHookFunction install_hook, const ModConfig *config);

void install_resolution_hook(InstallHookFunction install_hook, const ModConfig *config);
// `stop_resolution` sets a modern size in the video menu back to a size of the game before a
// core unload. Otherwise, the game would hold a menu index that only the mod knows.
void stop_resolution(void);
// `is_modern_screen_size` returns whether `width` x `height` is one of the sizes that the mod
// adds to the video menu.
bool is_modern_screen_size(int width, int height);

void install_ui_scale_hook(InstallHookFunction install_hook, const ModConfig *config);
// `read_screen_size` writes the screen size in pixels, even while the game draws its interface
// at a smaller size.
void read_screen_size(const void *renderer, int *width, int *height);
// `stop_ui_scale` gives the renderer its screen size back and removes the device hooks before a
// core unload.
void stop_ui_scale(void);
// `note_ui_scale_frame` runs each frame. On the first frame after `install_ui_scale_hook`, it
// starts the interface scaling if the renderer already runs at a modern size.
void note_ui_scale_frame(void);
// `scale_x_to_screen` and `scale_y_to_screen` convert an interface coordinate of the game to
// screen pixels, and return it unchanged while the interface is not scaled.
int scale_x_to_screen(int x);
int scale_y_to_screen(int y);

// `install_large_textures` patches the gc.exe texture load (0x44e010), which then loads 3D
// textures of up to 2048 pixels per side. The game limit is 256, and a larger image would show
// pure white on the model. The patch takes no setting and is always on. `install_large_textures`
// logs whether it went in, and leaves the game code alone when its bytes differ from the expected
// ones, as in another gc.exe build. docs/game/drawing.md, section "Textures", describes the load.
void install_large_textures(void);
// `stop_large_textures` writes the game bytes back before a core unload. A core without the
// feature then gets the game limit.
void stop_large_textures(void);

// Virtual key that switches between the original game textures and the replacement textures in
// data/textures. It has no gcmod.ini setting, and the HUD text in core.c shows it.
#define TEXTURE_SWITCH_KEY VK_F11
// Virtual key that saves a screenshot (screenshot.c). The HUD text in core.c lists it while the
// `screenshot` setting is on.
#define SCREENSHOT_KEY VK_F12
// `install_texture_switch` hooks the gc.exe import of `CreateFileA`. In original mode, the hook
// reports the replacement files as missing, and the game reads the originals from its archives.
// Each core load starts in mod mode. If the hook fails, `TEXTURE_SWITCH_KEY` does nothing.
void install_texture_switch(void);
// `note_texture_switch_frame` runs each frame of a mission. A press of `TEXTURE_SWITCH_KEY` flips
// the mode, and reloads at once each game texture that has a replacement .tga file.
void note_texture_switch_frame(void);
// `stop_texture_switch` writes the game `CreateFileA` back into the import table before a core
// unload. Otherwise, the game would call into the freed core.
void stop_texture_switch(void);

// `get_core_heap` returns the private heap of the core (heap.c), or NULL before the first
// allocation. The loader destroys it after it unloads the core.
void *get_core_heap(void);

#endif
