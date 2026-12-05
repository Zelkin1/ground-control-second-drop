// The settings table in settings.c lists each line that gcsd_settings.ini can hold: its name,
// value type, default, value range, and the place and labels of its control on the "second drop"
// tab of the game options. The settings file reader (config.c), the options tab (mod_options.c),
// and the generator of docs/SWITCHES.md (tools/mod/write_switches_doc.c) all read this table.
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stddef.h>

#include "core_api.h"

// Value ranges of the grass, tree, and music settings, in gcsd_settings.ini and on the sliders of
// the options tab.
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
#define PROCEDURAL_TREE_DENSITY_MIN_PERCENT 10
#define PROCEDURAL_TREE_DENSITY_MAX_PERCENT 300
#define PROCEDURAL_TREE_SIZE_MIN_PERCENT 50
#define PROCEDURAL_TREE_SIZE_MAX_PERCENT 400
#define PROCEDURAL_TREE_SIZE_VARIETY_MIN_PERCENT 0
#define PROCEDURAL_TREE_SIZE_VARIETY_MAX_PERCENT 50
#define PROCEDURAL_TREE_GRASS_COLOR_MIN_PERCENT 0
#define PROCEDURAL_TREE_GRASS_COLOR_MAX_PERCENT 100
#define PROCEDURAL_TREE_BRIGHTNESS_MIN_PERCENT 50
#define PROCEDURAL_TREE_BRIGHTNESS_MAX_PERCENT 200
#define PROCEDURAL_TREE_WIND_MIN_PERCENT 0
#define PROCEDURAL_TREE_WIND_MAX_PERCENT 200
#define DROPSHIP_DOWNWASH_MIN_PERCENT 0
#define DROPSHIP_DOWNWASH_MAX_PERCENT 200
#define GRASS_MIP_BIAS_MIN -1.0f        // in mipmap levels; positive values blur the tufts
#define GRASS_MIP_BIAS_MAX 3.0f
#define MUSIC_LOOP_PAUSE_MAX_SECONDS 60

// Upper bound on `SETTING_COUNT`, for arrays with one entry per table row. `SETTING_COUNT` is not
// a compile-time constant, and settings.c checks this bound at compile time.
#define MAX_SETTINGS 128

// Settings read from gcsd_settings.ini. Each load of the core starts from the values in core.c;
// `settings_apply_setting_defaults` then applies the table defaults, and `settings_read_file`
// overwrites the settings that the file sets.
typedef struct {
    int reverse_key;                   // virtual key (alt, ctrl or shift) for backward moves
    bool is_log_on;                    // false: `mod_write_log` writes nothing
    int saved_resolution_width;        // 0: no modern size saved
    int saved_resolution_height;
    bool is_borderless_on;               // full screen at the desktop size, in a borderless window
    bool is_grass_on;                    // grass blades on the ground near the camera
    int grass_density_percent;           // tuft count, as a share of the default count
    int grass_distance_meters;           // flat distance from the camera where the grass ends
    int grass_size_percent;              // tuft height, as a share of the default height
    int grass_brightness_percent;        // tuft brightness, as a share of the default brightness
    int grass_wind_percent;              // wind strength on the tufts, as a share of the default
    int grass_gust_sheen_percent;        // tuft brightening in gusts on seen ground, as a share
    int grass_gust_sheen_fog_percent;        // the same on ground that the fog of war hides
    int grass_sparsity_percent;        // share of the ground left bare, in patches about 15 m wide
    bool is_grass_trample_on;          // vehicles and hovercraft bend the grass they drive over
    bool is_grass_soft_edges_on;        // tuft outlines blend into the scene instead of a hard cut
    int grass_edge_softness_percent;        // strength of the soft tuft edges; 0: same as a hard
                                            // cut
    bool is_grass_trilinear_on;             // tuft texture filtered between mipmap levels
    float grass_mip_bias;              // mipmap level bias of the tufts, under trilinear filtering
    bool is_fog_of_war_on;             // ground hidden until the player's units have seen it
    bool is_fog_of_war_gray_on;        // explored ground out of sight darkened; off: shown as seen
    bool is_fog_of_war_gray_only_on;        // unexplored ground shown as unseen ground, not black
    bool is_fog_of_war_fade_on;         // model light changes under the fog of war fade over 0.5 s
    bool is_terrain_renderer_on;        // terrain drawn by the mod, one draw per tile texture
    bool is_game_weeds_hidden;          // weed props of the mission maps left out at map load
    bool is_detailed_trees_on;          // tree props drawn as detailed trees built by the mod
    int tree_wind_percent;              // wind strength on tree leaves, as a share of the default
    int tree_leaf_grass_color_percent;        // leaf color share taken from the grass under the
                                              // tree
    bool is_map_trees_removed;          // trees, and the map cells they block, removed at map load
    bool is_procedural_trees_on;        // texture-only trees placed at map load, in woods with
                                        // plains between them; only with `is_map_trees_removed`
    int procedural_tree_density_percent;             // tree share scale, as a share of the default
    bool is_procedural_tree_clumps_on;               // trees planted in clumps of 4 to 8
    int procedural_tree_width_percent;               // tree width, as a share of the model width
    int procedural_tree_height_percent;              // tree height, as a share of the model height
    int procedural_tree_size_variety_percent;        // largest random change of the tree size
    int procedural_tree_grass_color_percent;         // tree color share taken from the grass
                                                     // under the tree
    int procedural_tree_brightness_percent;          // tree brightness, as a share of the default
    int procedural_tree_wind_percent;                // tree lean in the wind, as a share of the
                                                     // default; the downwash keeps its strength
    float ui_scale_factor;          // at least 1; 0: the interface keeps its size in pixels
    float menu_scale_factor;        // for menus; at least 1; 0: `ui_scale_factor`
    bool is_music_loop_on;          // loading music kept playing in the mission (music_loop.c)
    bool is_hit_slowdown_disabled;        // units that take damage keep their speed
    int music_loop_pause_seconds;         // silence before the kept music starts again; 0: none
    bool is_dropship_reinforce_on;        // dropship call, and reinforcement and heal near called
                                          // dropships
    bool is_dropship_call_explored_on;        // dropships called only onto explored ground
    int dropship_downwash_percent;            // outward push on the grass and trees around
                                              // landing and departing dropships; 0: none
    bool is_camera_zoom_range_on;             // zoom heights limited to 15 to 130 m
    float ai_voice_volume;                    // 0 to 1, for the computer's voice announcements
    bool is_profiler_on;                      // frame time log (profiler.c)
    bool is_exe_check_on;        // no hooks for other gc.exe builds; the loader reads this
                                 // line from the file itself (exe_check.c)
} ModConfig;

// Value type of a setting. It sets how `settings_apply` reads the value, and which control
// the options tab shows.
typedef enum {
    SETTING_HEADING,           // section title on the options tab, without a value
    SETTING_ON_OFF,            // "true" or "false"; a check box
    SETTING_CHOICE,            // one of `choices`; a choice row
    SETTING_WHOLE,             // whole number from `min_value` to `max_value`; a slider
    SETTING_FLOAT,             // number from `min_value` to `max_value`; a slider
    SETTING_SCALE,             // interface scale factor of at least 1, or "off"
    SETTING_RESOLUTION,        // saved screen size such as "1920x1080", or "off"
} SettingKind;

// Options page that shows the control of a setting.
typedef enum {
    SETTING_ON_MOD_PAGE,          // the "second drop" page
    SETTING_ON_VIDEO_PAGE,        // the Video page, below the screen sizes (resolution.c)
    SETTING_OFF_PAGE,             // no control; set only by a line of gcsd_settings.ini
} SettingPage;

// Time when a value changed on the options tab takes effect. A value read from gcsd_settings.ini
// takes effect when the core loads. Movement settings wait for the next map load: a change during
// a formation could meet state set up under the old value (TODO: confirm whether a change at once
// is safe). The settings of the other gameplay, sound and dropship features also wait for the
// next map load. These features install their hooks at each core load and read the setting at
// each call. TODO: confirm why they do not apply at Accept.
typedef enum {
    APPLY_AT_MISSION_START,        // at the next map load (`mod_options_apply_mission_start`)
    APPLY_AT_ACCEPT,               // when the player clicks Accept
} ApplyTime;

// One value of a `SETTING_CHOICE` setting.
typedef struct {
    const char *value;        // text of the value in gcsd_settings.ini
    const char *english_label;
    const char *french_label;
    int number;        // number stored in the `ModConfig` field, such as a key
} SettingChoice;

// One row of the settings table. Fields that a row does not need stay 0 or NULL.
typedef struct {
    SettingKind kind;
    SettingPage page;
    const char *name;                 // name in gcsd_settings.ini; NULL for a heading
    size_t field_offset;              // `ModConfig` field that the setting sets
    bool *switch_flag;                // on/off switch of the formation following (pathfinding.h)
                                      // that the setting sets instead of a `ModConfig` field
    const char *default_value;        // applied at each core load; NULL keeps the current value
    float min_value;                  // range of `SETTING_WHOLE` and `SETTING_FLOAT` values
    float max_value;
    const SettingChoice *choices;        // values of a `SETTING_CHOICE` setting
    int choice_count;
    ApplyTime apply_time;
    const char *english_label;        // control label on the options tab, per game language
    const char *french_label;
    const char *unit;               // text after the slider number, such as " %"
    const char *doc_section;        // section of docs/SWITCHES.md; NULL leaves the setting out
    const char *help;               // "What it does" text of docs/SWITCHES.md, in Markdown
    const char *code_files;         // "Code" text of docs/SWITCHES.md
} Setting;

// The settings table, in the order of the options tab controls. Heading rows start its sections.
extern const Setting SETTINGS[];
extern const int SETTING_COUNT;

// `settings_find_setting_index` returns the table index of the setting `name`, or -1 for an
// unknown name.
int settings_find_setting_index(const char *name);
// `settings_find_setting_default_number` returns the default of the setting `name` as a number, or
// 0 for an unknown name. The setting must have a default.
float settings_find_setting_default_number(const char *name);
// `settings_apply_setting_defaults` applies each table default to `config` or its switch, without
// log lines. The core calls it at each load, before `settings_read_file`.
void settings_apply_setting_defaults(ModConfig *config);

// `settings_read_file` applies each "name = value" line of gcsd_settings.ini to `config`, logs the
// lines that it cannot use, and passes the others to `mod_options_note_option_value`. While
// gcsd_settings.ini is missing, `config` keeps its values.
void settings_read_file(ModConfig *config);
// `settings_apply` applies one setting, `name` set to `value`, to `config` or a switch, by
// the kind of its table row. Returns false, after a log line, for an unknown name or a value that
// the setting cannot use; the setting then keeps its value.
bool settings_apply(const char *name, const char *value, ModConfig *config);
// `settings_save_config_line` writes "`name` = `value`" into gcsd_settings.ini in place of every
// line that sets `name`, or at the end, and keeps every other line. A missing file is created.
// Returns false, with the file unchanged, when the file cannot be written or replaced.
bool settings_save_config_line(const char *name, const char *value);

#endif
