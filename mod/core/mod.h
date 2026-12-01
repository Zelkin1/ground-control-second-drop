// Declarations shared by the two DLLs of the mod: the loader (wsock32.dll, mod/loader/) and the
// reloadable core (gcsd_core.dll, the other folders). Each function is defined in only one of
// them, except the first two below, which each DLL defines for its own use.
#ifndef MOD_H
#define MOD_H

#include <stdbool.h>
#include <stdint.h>

#include "core_api.h"

// `write_log` formats one line and appends it to gcsd.log in the game folder. In the core, it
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

#define CONFIG_FILE_NAME "gcsd_settings.ini"   // settings file in the game folder

// Default interface scales of `ModConfig` in missions and menus (a mod choice). The options
// sliders of ui_scale.c reset to them.
#define DEFAULT_UI_SCALE 1.5f
#define DEFAULT_MENU_SCALE 2.25f

// Settings read from gcsd_settings.ini. Each load of the core starts from the values in core.c;
// `start_mod_options` then applies the Mod options page defaults, and `read_config` overwrites
// the settings that the file sets.
typedef struct {
    int reverse_key;                   // virtual key (alt, ctrl or shift) for backward moves
    bool is_log_on;
    int saved_resolution_width;        // 0: no modern size saved
    int saved_resolution_height;
    float ui_scale_factor;             // at least 1; 0: the interface keeps its size in pixels
    float menu_scale_factor;           // for menus; at least 1; 0: `ui_scale_factor`
    bool is_music_loop_on;
    bool is_hit_slowdown_disabled;
    int music_loop_pause_seconds;
    bool is_dropship_reinforce_on;     // dropship call, and reinforcement and heal near called
                                       // dropships
    float ai_voice_volume;             // 0 to 1, for the computer's voice announcements
} ModConfig;

// `read_config` applies each "name = value" line of gcsd_settings.ini to `config`, logs the lines
// that it cannot use, and passes the others to `note_mod_option_value`. Other names set the
// route set-up budget and the on/off switches of sim.h. While gcsd_settings.ini is missing,
// `config` keeps its defaults.
void read_config(ModConfig *config);
// `apply_config_setting` applies one setting, `name` set to `value`, to `config`, the route
// set-up budget, or a switch of sim.h. Returns false, after a log line, for an
// unknown name or a value that the setting cannot use; the setting then keeps its value.
bool apply_config_setting(const char *name, const char *value, ModConfig *config);
// `apply_default_setting` applies a default like `apply_config_setting`, but without log lines.
bool apply_default_setting(const char *name, const char *value, ModConfig *config);
// `save_config_line` writes "`name` = `value`" into gcsd_settings.ini in place of every line that
// sets `name`, or at the end, and keeps every other line. A missing file is created. Returns false,
// with the file unchanged, when the file cannot be written or replaced.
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

// Gameplay changes (mod/gameplay/). Each `install_*` function logs the hooks that fail. Each one
// also does nothing while its feature is off, except `install_apc_exit_hooks`,
// `install_search_budget_hook`, and `install_dropship_faction_fix`, which have no switch and
// always install their hooks.

void install_reverse_order_hook(InstallHookFunction install_hook, const ModConfig *config);
void install_crush_hook(InstallHookFunction install_hook);
void install_hit_slowdown_hook(InstallHookFunction install_hook, const ModConfig *config);
void install_search_budget_hook(InstallHookFunction install_hook);

void install_dropship_call_hooks(InstallHookFunction install_hook, const ModConfig *config);
// `install_dropship_faction_fix` gives the Order model to the base game script dropships that
// name the Crayven force but land Order units.
void install_dropship_faction_fix(InstallHookFunction install_hook);
// `queue_dropship_call_badge` queues the number of calls left as a badge on the dropship button,
// when the button was shown in this frame. The badge appears in the next frame.
void queue_dropship_call_badge(void);
// `install_dropship_heal_hook` stops the Command APC heal, and lets healed aircraft lose their
// hurt smoke on the clients, when the `dropship_reinforce` setting is on. The heal around called
// dropships runs in the dropship server hooks, which `install_dropship_call_hooks` installs.
void install_dropship_heal_hook(InstallHookFunction install_hook, const ModConfig *config);
// `reset_dropship_calls` gives the mission its full number of dropship calls, which is half the
// number of game dropships in the mission, rounded up.
// `note_map_loaded` calls it at each map load, which includes loading a saved game.
void reset_dropship_calls(void);
// `keep_blocked_discs` keeps a copy of the blocked-disc records outside the core, which a core
// reload unloads with them. Without the records, a dropship called before the reload would
// leave its ground blocked once destroyed. `stop_core` calls it; it keeps nothing before the
// first map load.
void keep_blocked_discs(void);
// `restore_blocked_discs` puts the copy from `keep_blocked_discs`, if any, back into the
// records, and frees it. `note_map_loaded` calls it after `select_map_clearance`, which clears
// them. A copy from a core with another record layout is dropped.
void restore_blocked_discs(void);
// `note_crush_frame` runs each frame. It runs the run-over kills while `is_active` and the
// `crush` switch is on, and clears their unit lists otherwise.
void note_crush_frame(bool is_active);
void note_squad_boarding_frame(bool is_active);
// `install_apc_exit_hooks` makes infantry leave a Command APC toward its move destination or
// attack target: first 45 degrees to one side of that direction, then 45 degrees to the other
// side, with the two back diagonals as fallbacks.
void install_apc_exit_hooks(InstallHookFunction install_hook);

// Text drawn over the frame (mod/core/overlay.c), in the bitmap font of the game. The queue
// functions keep the text until the next 2D item draw of the game, which shows it in the next
// frame, on top of the game interface. Text that is not queued again in a frame disappears.

// `queue_hud_text` queues `lines` in grey at the top right of the frame, one below the other.
// Several calls in one frame fill the same rows: an empty line keeps the row text that an
// earlier call queued. At most 8 rows are kept, each cut to 159 characters.
void queue_hud_text(const char *const *lines, int line_count);
// Rectangle in interface pixels, with the fields of a Windows `RECT`.
typedef struct {
    int left;
    int top;
    int right;
    int bottom;
} InterfaceBox;

// `queue_badge_text` queues `text` in white with a black outline in the bottom right corner of
// `box`. A later call in the same frame replaces it. The text is cut to 15 characters.
void queue_badge_text(const char *text, const InterfaceBox *box);
// `clear_overlay_text` drops the queued HUD text and badge.
void clear_overlay_text(void);
// `install_overlay_hook` hooks the 2D item draw of the game, which then draws the queued text.
// Without it, no queued text is shown.
void install_overlay_hook(InstallHookFunction install_hook);
// `count_frame` counts one frame and returns the frame rate, updated every half second.
int count_frame(void);
// `note_screenshot_frame` runs each frame. It saves a screenshot in the frame after a press of
// the screenshot key, and shows the path of the last saved file.
void note_screenshot_frame(void *context);
// `is_screenshot_pending` returns whether `note_screenshot_frame` saves a screenshot in the
// next frame. No HUD text should be queued then; otherwise, it would show in the picture.
bool is_screenshot_pending(void);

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

// `install_middle_rotate_hook` lets the held middle mouse button turn the camera. The rotation
// speed option of the game scales the turn.
void install_middle_rotate_hook(InstallHookFunction install_hook);

// `install_group_focus_hook` hooks the group selection of the game. A double press of a group key
// then moves the camera to a squad of that group, and each further double press moves it to the
// next squad. The camera centers on the squad, keeps its turn and tilt, and follows the squad
// until another camera move.
void install_group_focus_hook(InstallHookFunction install_hook);
// `reset_group_focus` stops the camera from tracking a squad. `note_map_loaded` calls it, since
// a new mission has a new game interface and other squads.
void reset_group_focus(void);

void install_music_loop_hook(InstallHookFunction install_hook, const ModConfig *config);
// `install_ai_voice_hooks` adds the AI voice slider, which sets the volume for the computer's
// voice announcements and saves it as `ai_voice_volume` in gcsd_settings.ini. The game's voice
// slider then sets only the other voices.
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
// `stop_ui_scale` gives the renderer and the in-game interface the screen size back, and removes
// the device hooks before a core unload.
void stop_ui_scale(void);
// `note_ui_scale_frame` runs each frame. On the first frame after `install_ui_scale_hook`, it
// starts the interface scaling if the renderer already runs at a modern size.
void note_ui_scale_frame(void);
// `has_ingame_interface` returns whether a mission runs, with its in-game interface.
bool has_ingame_interface(void);
// `is_interface_scaled` returns whether the game lays out its interface at a game screen size
// other than the screen size, which the mod then scales to the screen.
bool is_interface_scaled(void);
// `install_hd_font_hooks` hooks the font load and the 2D image draw (mod/interface/hd_fonts.c).
// While the interface is scaled and the mod textures show, the game text is then drawn from the
// large font images `gcsd_hd_<font file name>`, 4 times the game size, next to the game fonts.
void install_hd_font_hooks(InstallHookFunction install_hook);

// Mod sliders on the General page of the game options (mod/interface/options_page.c). Each
// slider shows a mod value, which the Reset button sets to `default_value` and the Accept button
// applies when it changed.

#define OPTIONS_LABEL_SIZE 64

typedef enum {
    SLIDER_BEFORE_EFFECTS,                 // between the voice and the effects volume sliders
    SLIDER_PAGE_END,
} SliderPlace;

typedef struct OptionsSlider OptionsSlider;
struct OptionsSlider {
    SliderPlace place;
    float default_value;                   // value that the Reset button sets
    float (*get_value)(void);              // current mod value, shown when the page opens
    void (*apply)(float value);            // runs at Accept, only for a changed value
    // `prepare` sets `label`, `min_value`, and `max_value` each time the page is built. Its
    // `voice_label` is the label of the game's voice slider, in the game language, or NULL.
    void (*prepare)(OptionsSlider *slider, const char *voice_label);
    char label[OPTIONS_LABEL_SIZE];
    float min_value;
    float max_value;
    float *menu_value;                     // value on the page, in the game heap; set by
                                           // `register_options_slider`
};

// `register_options_slider` adds `slider` to the General options page, and keeps the pointer. It
// returns false when the page already holds 4 mod sliders. Call it before
// `install_options_page_hooks`.
bool register_options_slider(OptionsSlider *slider);
// `install_options_page_hooks` hooks the General page build, the slider draw, and the options
// load and save. The load and save hooks also fill and save the Mod options page.
void install_options_page_hooks(InstallHookFunction install_hook);
// `is_french_options_menu` returns whether the options menu is in French, as read from the label
// of the game's voice slider at the last General page build.
bool is_french_options_menu(void);
// `install_title_screen_hooks` adds the Second Drop logo and the mod version to the title
// screen, and slows the menu background movie. A hook that fails loses only its own change.
void install_title_screen_hooks(InstallHookFunction install_hook);
// `find_menu_x` and `find_menu_y` turn a coordinate on the 640x480 menu page into a layout
// coordinate, from the menu origin in the video settings.
int find_menu_x(int page_x);
int find_menu_y(int page_y);

// Mod options page, the "second drop" tab of the game options (mod/interface/mod_options.c).
// Each setting saves to gcsd_settings.ini at Accept, and applies then, at the next mission start,
// or at the next game start, as each setting marks.

// `start_mod_options` applies the page defaults to `config`, without log lines, and keeps
// `config` for the later changes. `start_core` calls it before `read_config`.
void start_mod_options(ModConfig *config);
// `note_mod_option_value` records `value` as the saved value of the page setting `name`, and
// ignores other names. `read_config` calls it for each line that it applied.
void note_mod_option_value(const char *name, const char *value);
// `start_options_page_parse` and `finish_options_page_parse` wrap the dialog parser hook of
// title_screen.c. The first returns the page name to parse: the Mod page in place of its Reset
// command, which also sets the page values to the defaults. The second adds the "second drop" tab
// to the options pages, and the settings to the Mod page.
const char *start_options_page_parse(const char *name);
void finish_options_page_parse(const char *name, void *dialog);
// `load_mod_options` sets the page values to the saved values. The options load hook calls it,
// except for the Reset button of the General page.
void load_mod_options(void);
// `save_mod_options` saves each changed page value to gcsd_settings.ini, and applies the ones
// that apply at Accept. The Accept hook calls it.
void save_mod_options(void);
// `apply_mission_start_options` applies the settings that were accepted since the last map load
// and wait for a mission start. It runs at each map load.
void apply_mission_start_options(void);
// `format_mod_option_number` writes the value and unit of the Mod page slider whose value is at
// `value` into `text`. Returns false for sliders that are not on the Mod page.
bool format_mod_option_number(const void *value, char *text, int text_size);

// `relayout_ingame_interface` places the in-game interface widgets of `game_interface` for a
// layout of `width` x `height`, as the game places them at the interface creation
// (mod/interface/ingame_layout.c).
void relayout_ingame_interface(void *game_interface, int width, int height);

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
// data/textures. It has no setting in gcsd_settings.ini, and the HUD text in core.c shows it.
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
// `is_original_texture_mode` returns whether `TEXTURE_SWITCH_KEY` has switched to the original
// game textures. Each core load starts with the mod textures.
bool is_original_texture_mode(void);

// `get_core_heap` returns the private heap of the core (heap.c), or NULL before the first
// allocation. The loader destroys it after it unloads the core.
void *get_core_heap(void);

#endif
