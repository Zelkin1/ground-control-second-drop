// The two DLLs of the mod share these declarations: the loader (wsock32.dll, mod/loader/) and
// the reloadable core (gcsd_core.dll, the other folders). Each function is defined in only one
// of them, except the first two below: each DLL defines these two for its own use.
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
#define DEFAULT_MENU_SCALE 1.94f

// Value ranges of the grass and tree settings in gcsd_settings.ini and of their Mod options sliders.
#define GRASS_DENSITY_MIN_PERCENT 0
#define GRASS_DENSITY_MAX_PERCENT 200
#define GRASS_DISTANCE_MIN_METERS 100
#define GRASS_DISTANCE_MAX_METERS 1500
#define GRASS_SIZE_MIN_PERCENT 50
#define GRASS_SIZE_MAX_PERCENT 200
#define GRASS_BRIGHTNESS_MIN_PERCENT 50
#define GRASS_BRIGHTNESS_MAX_PERCENT 200
#define GRASS_WIND_MIN_PERCENT 0
#define GRASS_WIND_MAX_PERCENT 200
#define GRASS_GUST_SHEEN_MIN_PERCENT 0
#define GRASS_GUST_SHEEN_MAX_PERCENT 300
#define GRASS_SPARSITY_MIN_PERCENT 0
#define GRASS_SPARSITY_MAX_PERCENT 100
#define GRASS_EDGE_SOFTNESS_MIN_PERCENT 0
#define GRASS_EDGE_SOFTNESS_MAX_PERCENT 100
#define TREE_WIND_MIN_PERCENT 0
#define TREE_WIND_MAX_PERCENT 200
#define TREE_LEAF_GRASS_COLOR_MIN_PERCENT 0
#define TREE_LEAF_GRASS_COLOR_MAX_PERCENT 100
#define GRASS_MIP_BIAS_MIN -1.0f              // in mipmap levels; positive values blur the tufts
#define GRASS_MIP_BIAS_MAX 3.0f

// Settings read from gcsd_settings.ini. Each load of the core starts from the values in core.c;
// `start_mod_options` then applies the Mod options page defaults, and `read_config` overwrites
// the settings that the file sets.
typedef struct {
    int reverse_key;                   // virtual key (alt, ctrl or shift) for backward moves
    bool is_log_on;
    int saved_resolution_width;        // 0: no modern size saved
    int saved_resolution_height;
    bool is_borderless_on;             // full screen at the desktop size, in a borderless window
    bool is_grass_on;                  // grass blades on the ground near the camera
    int grass_density_percent;         // tuft count, as a share of the default count
    int grass_distance_meters;         // flat distance from the camera where the grass ends
    int grass_size_percent;            // tuft height, as a share of the default height
    int grass_brightness_percent;      // tuft brightness, as a share of the default brightness
    int grass_wind_percent;            // wind strength on the tufts, as a share of the default
    int grass_gust_sheen_percent;      // tuft brightening in gusts on seen ground, as a share
    int grass_gust_sheen_fog_percent;  // the same on ground that the fog of war hides
    int grass_sparsity_percent;        // share of the ground left bare, in patches about 15 m wide
    bool is_grass_trample_on;          // vehicles and hovercraft bend the grass they drive over
    bool is_grass_soft_edges_on;       // tuft outlines blend into the scene instead of a hard cut
    int grass_edge_softness_percent;   // strength of the soft tuft edges; 0: same as a hard cut
    bool is_grass_trilinear_on;        // tuft texture filtered between mipmap levels
    float grass_mip_bias;              // mipmap level bias of the tufts, under trilinear filtering
    bool is_fog_of_war_on;             // ground hidden until the player's units have seen it
    bool is_fog_of_war_gray_on;        // explored ground out of sight darkened; off: shown as seen
    bool is_fog_of_war_gray_only_on;   // unexplored ground drawn as unseen ground, never black
    bool is_fog_of_war_fade_on;        // model light changes under the fog of war fade over 0.5 s
    bool is_terrain_renderer_on;       // terrain drawn by the mod, one draw per tile texture
    bool is_game_weeds_hidden;         // weed props of the mission maps left out at map load
    bool is_detailed_trees_on;         // tree props drawn as detailed trees built by the mod
    int tree_wind_percent;             // wind strength on tree leaves, as a share of the default
    int tree_leaf_grass_color_percent; // leaf color share taken from the grass under the tree
    float ui_scale_factor;             // at least 1; 0: the interface keeps its size in pixels
    float menu_scale_factor;           // for menus; at least 1; 0: `ui_scale_factor`
    bool is_music_loop_on;
    bool is_hit_slowdown_disabled;
    int music_loop_pause_seconds;
    bool is_dropship_reinforce_on;     // dropship call, and reinforcement and heal near called
                                       // dropships
    bool is_dropship_call_explored_on; // dropships called only onto explored ground
    bool is_camera_zoom_range_on;      // zoom heights limited to 15 to 130 m
    float ai_voice_volume;             // 0 to 1, for the computer's voice announcements
} ModConfig;

// `read_config` applies each "name = value" line of gcsd_settings.ini to `config`, logs the lines
// that it cannot use, and passes the others to `note_mod_option_value`. Other names set the
// on/off switches of sim.h. While gcsd_settings.ini is missing,
// `config` keeps its defaults.
void read_config(ModConfig *config);
// `apply_config_setting` applies one setting, `name` set to `value`, to `config` or a switch of
// sim.h. Returns false, after a log line, for an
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

// Gameplay changes (mod/gameplay/). Each `install_*` function logs the hooks that fail. The hooks
// are installed with the feature off too, and each one reads its setting at each call. A setting
// changed in the options then needs no game restart. `install_apc_exit_hooks`,
// `install_search_budget_hook`, and `install_dropship_faction_fix` have no setting.

void install_reverse_order_hook(InstallHookFunction install_hook, const ModConfig *config);
void install_crush_hook(InstallHookFunction install_hook);
void install_hit_slowdown_hook(InstallHookFunction install_hook, const ModConfig *config);
void install_search_budget_hook(InstallHookFunction install_hook);

void install_dropship_call_hooks(InstallHookFunction install_hook, const ModConfig *config);
// `is_dropship_call_on` returns whether the `dropship_reinforce` setting is on: the dropship call,
// the reinforcement and heal near called dropships, and their range rings. It returns false
// before `install_dropship_call_hooks` runs.
bool is_dropship_call_on(void);
// `install_dropship_faction_fix` gives the Order model to the base game script dropships that
// name the Crayven force but land Order units.
void install_dropship_faction_fix(InstallHookFunction install_hook);
// `queue_dropship_call_badge` queues the number of calls left as a badge on the dropship button,
// when the button was shown in this frame. The badge appears in the next frame.
void queue_dropship_call_badge(void);
// `install_dropship_heal_hook` installs the hooks that stop the Command APC heal, and let healed
// aircraft lose their hurt smoke on the clients, while `is_dropship_call_on`. The heal around
// called dropships runs in the dropship server hooks, which `install_dropship_call_hooks`
// installs.
void install_dropship_heal_hook(InstallHookFunction install_hook);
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
void board_member(void *entity, void *carrier, void *session);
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

// Ring markers on the ground (mod/interface/ui/ground_ring.c).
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
// `draw_force_fire_rings` draws a red ring around each selected artillery squad while the
// force-fire key is held. Around the mean member position, the ring shows where the first armed
// member can hit: an outline that shrinks where the ground rises above the shell launch height.
// Other squads get no ring. The cursor hook in mod/gameplay/dropship/dropship_call.c calls it.
void draw_force_fire_rings(const void *game_interface);

// `install_middle_rotate_hook` lets the held middle mouse button turn the camera. The rotation
// speed option of the game scales the turn.
void install_middle_rotate_hook(InstallHookFunction install_hook);

// `install_group_focus_hook` hooks the group selection of the game. A double press of a group key
// then moves the camera to a squad of that group, and each further double press moves it to the
// next squad. The camera centers on the squad, keeps its turn and tilt, and follows the squad
// until another camera move. It keeps `config` for the `camera_zoom_range` setting. While that
// setting is on, the zoom levels span 15 to 130 m instead of the game's 2.5 to 180 m.
void install_group_focus_hook(InstallHookFunction install_hook, const ModConfig *config);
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
// `is_borderless_screen_size` returns whether `width` x `height` is the desktop size while the
// `borderless` setting is on. It returns false before `install_resolution_hook()` runs.
bool is_borderless_screen_size(int width, int height);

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
// `install_hd_font_hooks` hooks the font load and the 2D image draw
// (mod/graphics/fonts/hd_fonts.c). While the interface is scaled and the mod textures show,
// the game text is then drawn from the large font images `gcsd_hd_<font file name>`, 4 times
// the game size, next to the game fonts.
void install_hd_font_hooks(InstallHookFunction install_hook);

// Mod sliders on the General page of the game options (mod/interface/menu/options_page.c). Each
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

// Mod options page, the "second drop" tab of the game options (mod/interface/menu/mod_options.c).
// Each setting saves to gcsd_settings.ini at Accept, and applies then or at the next mission
// start, as each setting marks.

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
// `build_mod_option_widget` builds, in the game heap, the option widget of the page setting
// `name`, for a page other than the Mod page, with its area set. The page that adds it deletes
// it. A choice row gets no entries. Returns NULL for an unknown name, or when the game heap has
// no room.
void *build_mod_option_widget(const char *name);
// `install_mod_options_hook` hooks the update of the game list widgets (0x467460), which then
// scrolls the Mod page list by the mouse wheel. A failed hook is only logged, and the wheel then
// leaves that list in place.
void install_mod_options_hook(InstallHookFunction install_hook);

// `relayout_ingame_interface` places the in-game interface widgets of `game_interface` for a
// layout of `width` x `height`, as the game places them at the interface creation
// (mod/interface/ui/ingame_layout.c).
void relayout_ingame_interface(void *game_interface, int width, int height);

// Grass near the camera (mod/graphics/grass/grass.c).

// `install_grass_hook` hooks the draw of the lit models, which then draws grass blades first
// while the `grass` setting is on. A failed hook is only logged.
void install_grass_hook(InstallHookFunction install_hook, const ModConfig *config);
// `note_grass_map_loaded` makes the next grass draw sample the ground tiles and the bump
// texture of the new map file `map_name` again, and clears the unit tracks in the grass. It runs
// at each map load.
void note_grass_map_loaded(const char *map_name);
// `finish_grass_build` waits for the grass build jobs of the next frame, which the grass draw
// starts with more than one logical processor. It runs at the end of each shown frame, before
// the fog of war and the tracks change, and before a core unload.
void finish_grass_build(void);
// `note_trample_frame` records the tracks that the vehicles and hovercraft left since the last
// call (mod/graphics/grass/grass_trample.c); the grass draw bends the tufts on them. It runs at
// each shown frame. Outside a mission (`is_mission` false), it only forgets the last unit
// positions.
void note_trample_frame(bool is_mission);

// Fog of war (mod/graphics/fog/fog_of_war.c and fog_minimap.c).

// `install_fog_hook` hooks the terrain draw (0x43b7a0), which then draws the unexplored ground
// black and the unseen ground at half light while the `fog_of_war` setting is on. While
// `fog_of_war_gray_only` is on, the unexplored ground is drawn as unseen ground. It also hooks
// the scene model draw (0x42a750), which then leaves out the entity models and animated props on
// unexplored ground, and the enemy units on unseen ground. It keeps `config` for the settings. A
// failed hook is only logged.
void install_fog_hook(InstallHookFunction install_hook, const ModConfig *config);
// `install_fog_minimap_hook` hooks the minimap draw (0x4c92f0). While the `fog_of_war` setting
// is on, the map image then gets a black cover that darkens the ground as the terrain draw does,
// and a second pass that brightens the seen ground. A queued map image is also drawn opaque. A
// failed hook is only logged.
void install_fog_minimap_hook(InstallHookFunction install_hook, const ModConfig *config);
// `note_fog_map_loaded` makes the next mission frame mark all the ground of the new map as
// unexplored. It runs at each map load.
void note_fog_map_loaded(void);
// `note_fog_frame` marks the ground within the view range of each unit of the local player's
// team and its allied teams as explored and as seen in this frame; dead, inactive, and carried
// units are left out. The ground around the landing point of each game dropship of the team is
// seen too. Explored ground outside the seen ground is unseen. It runs at each shown frame.
// Outside a mission (`is_mission` false), the draws show all the ground.
void note_fog_frame(bool is_mission);
// `note_moving_dropship_models` notes the ship and shadow models of a dropship visual that lands,
// stands, or takes off. The draws after the next `note_fog_frame` show them at full light on any
// ground. It runs at each update of such a visual (dropship_visual.c).
void note_moving_dropship_models(void *ship_model, void *shadow_model);

// Terrain detail slider (mod/graphics/terrain/terrain_detail.c).

// `install_terrain_detail_range` patches the video options page builder (0x47e380), which then
// gives the "Terrain detail" slider an upper end of 1500 m instead of 500 m. The slider sets the
// distance of full terrain detail. It logs whether the patch went in, and leaves the game code
// alone when its bytes differ from the expected ones.
void install_terrain_detail_range(void);
// `stop_terrain_detail_range` writes the game bytes back before a core unload.
void stop_terrain_detail_range(void);

// Heal beam width (mod/graphics/effects/heal_beams.c).

// `install_heal_beam_width` patches the client heal beam constructor (0x4d8ba0) and update
// (0x4d8d70), which then draw the beams at half the game width. It logs whether the patch went
// in, and leaves the game code alone when its bytes differ from the expected ones.
void install_heal_beam_width(void);
// `stop_heal_beam_width` writes the game bytes back before a core unload.
void stop_heal_beam_width(void);

// Terrain renderer (mod/graphics/terrain/terrain_renderer.c).

// `install_terrain_renderer` hooks the terrain tile draw and the quadtree walk, which draw the
// visible tiles with one Direct3D draw per tile texture while `terrain_renderer` in `config` is
// on. It keeps `config` and reads the setting at each frame.
void install_terrain_renderer(InstallHookFunction install_hook, const ModConfig *config);

// Hardware transform (mod/graphics/hardware_transform.c).

// `install_hardware_transform` logs the graphics card. When the card lists the T&L HAL device
// with hardware transform, it hooks the Direct3D device creation, and the next device that the
// game creates is the T&L HAL device instead of the HAL device. It takes no setting.
void install_hardware_transform(void);
// `stop_hardware_transform` removes the device creation hook before a core unload. The device
// already created stays.
void stop_hardware_transform(void);

// Game weeds (mod/graphics/grass/game_weeds.c).

// `install_game_weed_hook` hooks the prop creation (0x4a4280), which then leaves out the weed
// props of the mission prop list while the `grass_hide_game_weeds` setting is on. The setting
// takes effect at the next map load. A failed hook is only logged.
void install_game_weed_hook(InstallHookFunction install_hook, const ModConfig *config);
// `note_game_weeds_map_loaded` logs how many weed props were left out since its last call, and
// resets the count. It runs at each map load.
void note_game_weeds_map_loaded(void);

// Detailed trees (mod/graphics/trees/trees.c).

// `draw_trees` draws the tree models of the frame's static model list as detailed trees, built by
// the mod, and takes those models out of the list, while the `detailed_trees` setting in
// `config` is on. It runs in the lit model draw hook (grass.c), before the game draws the list.
void draw_trees(const void *game_view, const ModConfig *config);
// `note_trees_map_loaded` makes the next frame with trees log how many tree models it replaced.
// It runs at each map load.
void note_trees_map_loaded(void);

// Code patches (mod/core/code_patch.c).

// `write_game_code` copies `byte_count` bytes from `bytes` over the gc.exe code at `address`,
// without checking the bytes that it overwrites. Returns false, with the code unchanged, when
// the code pages cannot be made writable.
bool write_game_code(uintptr_t address, const uint8_t *bytes, size_t byte_count);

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

// Temporary frame profiler (profile_debug.c): sections of the frame time, logged every few
// seconds of a mission.
typedef enum {
    PROFILE_FRAME_FEATURES,
    PROFILE_TRAMPLE,
    PROFILE_FOG_FRAME,
    PROFILE_TERRAIN_DRAW,
    PROFILE_TERRAIN_RENDERER,
    PROFILE_GRASS,
    PROFILE_GRASS_SETUP,
    PROFILE_GRASS_BLOCKS,
    PROFILE_GRASS_BLOCK_JOBS,
    PROFILE_GRASS_BLOCK_SORT,
    PROFILE_GRASS_CACHE_LOOKUP,
    PROFILE_GRASS_BUILD,
    PROFILE_GRASS_JOB_BUSY,
    PROFILE_GRASS_STAGE_BLOCK_LISTS,
    PROFILE_GRASS_STAGE_GROUND,
    PROFILE_GRASS_STAGE_FOG,
    PROFILE_GRASS_STAGE_LIGHT,
    PROFILE_GRASS_STAGE_WIND_TRACKS,
    PROFILE_GRASS_STAGE_TUFT,
    PROFILE_GRASS_TUFTS,
    PROFILE_GRASS_DRAW,
    PROFILE_GRASS_SOLID_CALLS,
    PROFILE_GRASS_SOLID_SLOWEST_CALL,
    PROFILE_TREES,
    PROFILE_STATIC_MODELS,
    PROFILE_GRASS_EDGES,
    PROFILE_GRASS_EDGE_CALLS,
    PROFILE_GRASS_EDGE_SLOWEST_CALL,
    PROFILE_SCENE_MODELS,
    PROFILE_DRAW_CALLS,
    PROFILE_PRESENT,
    PROFILE_CLEAR,
    PROFILE_BEGIN_SCENE,
    PROFILE_END_SCENE,
    PROFILE_RENDERER_DRAW_CALLS,
    PROFILE_EDGE_SORT,
    PROFILE_GRASS_BUILD_WAIT,
    PROFILE_SCENE,
    PROFILE_OUTSIDE_SCENE,
    PROFILE_SECTION_COUNT
} ProfileSection;
double profile_now_debug(void);
void profile_add_debug(ProfileSection section, double start_seconds);
// `profile_add_amount_debug` adds a time measured elsewhere, `seconds`, and `call_count` calls to
// `section` for this frame. Code that runs on several threads sums its times first; calls from
// several threads at once would lose additions.
void profile_add_amount_debug(ProfileSection section, double seconds, int call_count);
void profile_note_frame_debug(void);
// `profile_watch_present_debug` times the present, `BeginScene`, and `EndScene` from the D3DX
// `context`. It runs at each shown frame and puts back the hooks that Direct3D replaced. At the
// first frame with a device, it also logs the Direct3D device list.
void profile_watch_present_debug(void *context);
// `profile_is_test_window_debug` returns whether code under test runs its test variant in the
// current log window. Odd windows are test windows, and even windows keep the reference variant.
bool profile_is_test_window_debug(void);
// `profile_mark_scene_start_debug` marks the terrain draw start at `start_seconds` as the scene
// start of this frame. The scene section ends at the next `profile_note_frame_debug` call.
void profile_mark_scene_start_debug(double start_seconds);
// `stop_profile_debug` removes the profiler hooks from the device and surface vtables. It must
// run before the loader unloads the core; the vtables would otherwise point into freed code.
void stop_profile_debug(void);

#endif
