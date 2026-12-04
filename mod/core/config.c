// The core reads gcsd_settings.ini, the settings file in the game folder, at each of its loads,
// and rewrites lines of the file for the game options: each changed setting of the "second
// drop" tab (mod_options.c), the "resolution" line when the video menu applies a modern size,
// and the "ai_voice_volume" line when the player accepts the options with the AI voice slider
// moved. Each line is "name = value", and text after '#' is a comment. While the file is
// missing, the core keeps the default settings.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "sim.h"

#define NEW_FILE_SUFFIX ".new"                 // copy that replaces the file once fully written
// First line of each settings file that the core creates.
#define CONFIG_HEADER \
    "# Settings of Ground Control: Second Drop. The game options menu writes this file.\n"
#define LINE_BUFFER_SIZE 256           // `fgets` reads longer lines in several pieces
#define SWITCH_NAME_BUFFER_SIZE 64
#define NO_KEY 0                       // key reader result for text that names no key


// `trim_spaces` removes the white space around `text` in place, and returns a pointer to its
// first character that is not white space.
static char *trim_spaces(char *text) {
    while (isspace((unsigned char)*text))
        text++;
    char *end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1]))
        end--;
    *end = '\0';
    return text;
}


// `read_modifier_key` returns the virtual key code for "alt", "ctrl" or "shift" (lower case
// only), or `NO_KEY` for any other text.
static int read_modifier_key(const char *value) {
    if (!strcmp(value, "alt"))
        return VK_MENU;
    if (!strcmp(value, "ctrl"))
        return VK_CONTROL;
    if (!strcmp(value, "shift"))
        return VK_SHIFT;
    return NO_KEY;
}


// `read_number` reads `value` as a float into `number`. Returns false when `value` is empty or
// has text after the number.
static bool read_number(const char *value, float *number) {
    char *number_end;
    *number = strtof(value, &number_end);
    return number_end != value && *number_end == '\0';
}


// `read_on_off` writes whether `value` is "true" to `is_on`. Returns false when `value` is
// neither "true" nor "false".
static bool read_on_off(const char *value, bool *is_on) {
    *is_on = !strcmp(value, "true");
    return *is_on || !strcmp(value, "false");
}


// `apply_resolution` stores the screen size of a "resolution" line, such as "1920x1080". Any
// other value, including "off", leaves no saved size. Returns false, after a log line, for values
// that are neither "off" nor a size.
static bool apply_resolution(const char *value, ModConfig *config) {
    // The `%c` matches only text after the size; a match count of 2 means that none follows.
    int width;
    int height;
    char extra;
    bool is_size = sscanf(value, "%dx%d%c", &width, &height, &extra) == 2;
    config->saved_resolution_width = 0;
    config->saved_resolution_height = 0;
    if (is_size && width > 0 && height > 0) {
        config->saved_resolution_width = width;
        config->saved_resolution_height = height;
        return true;
    }
    if (!strcmp(value, "off"))
        return true;
    write_log(CONFIG_FILE_NAME ": resolution '%s' is not off or a size such as 1920x1080", value);
    return false;
}


// `apply_scale_factor` stores the factor of the scale setting `name` ("ui_scale" or
// "menu_scale"), when it is at least 1. Any other value, including "off", turns that scale off.
// Returns false, after a log line, for values that are neither "off" nor such a number.
static bool apply_scale_factor(const char *name, const char *value, float *factor) {
    float number;
    bool is_number = read_number(value, &number);
    *factor = 0;
    if (is_number && number >= 1) {
        *factor = number;
        write_log("%s %.2f", name, number);
        return true;
    }
    if (!strcmp(value, "off"))
        return true;
    write_log(CONFIG_FILE_NAME ": %s '%s' is not off or a number of at least 1, such as 1.5", name,
              value);
    return false;
}


static bool read_whole_number(const char *value, int *number) {
    char *number_end;
    long parsed = strtol(value, &number_end, 10);
    bool is_number = number_end != value && *number_end == '\0';
    if (!is_number || parsed < 0)
        return false;
    *number = (int)parsed;
    return true;
}


// `apply_ai_voice_volume` stores an "ai_voice_volume" from 0 (silent) to 1 (full volume) for the
// computer's voice announcements. An invalid value is logged, keeps the current volume, and makes
// the function return false.
static bool apply_ai_voice_volume(const char *value, ModConfig *config) {
    float volume;
    bool is_number = read_number(value, &volume);
    if (is_number && volume >= 0 && volume <= 1) {
        config->ai_voice_volume = volume;
        write_log("ai_voice_volume %.2f", volume);
        return true;
    }
    write_log(CONFIG_FILE_NAME ": ai_voice_volume '%s' is not a number from 0 to 1", value);
    return false;
}


// `apply_grass_mip_bias` stores "grass_mip_bias", the mipmap level bias of the grass texture
// under trilinear filtering, from `GRASS_MIP_BIAS_MIN` to `GRASS_MIP_BIAS_MAX`. Returns false,
// after a log line, for a value outside that range.
static bool apply_grass_mip_bias(const char *value, ModConfig *config) {
    float bias;
    bool is_number = read_number(value, &bias);
    if (is_number && bias >= GRASS_MIP_BIAS_MIN && bias <= GRASS_MIP_BIAS_MAX) {
        config->grass_mip_bias = bias;
        write_log("grass_mip_bias %.2f", bias);
        return true;
    }
    write_log(CONFIG_FILE_NAME ": grass_mip_bias '%s' is not a number from %.0f to %.0f", value,
              GRASS_MIP_BIAS_MIN, GRASS_MIP_BIAS_MAX);
    return false;
}


// `apply_music_loop_pause` stores "music_loop_pause", the pause in seconds between two plays of
// the music. Returns false, after a log line, for a value that is not a whole number of 0 or more.
static bool apply_music_loop_pause(const char *value, ModConfig *config) {
    if (read_whole_number(value, &config->music_loop_pause_seconds)) {
        write_log("music_loop_pause %d", config->music_loop_pause_seconds);
        return true;
    }
    write_log(CONFIG_FILE_NAME ": music_loop_pause '%s' is not a whole number of 0 or more",
              value);
    return false;
}


// A setting of `ModConfig` whose value is a whole number within limits.
typedef struct {
    const char *name;                  // name in the settings file
    int *number;                       // field of `ModConfig` that the value sets
    int min_value;                     // lowest valid value
    int max_value;                     // highest valid value
} WholeSetting;


// `find_whole_setting` copies the whole-number setting `name` of `ModConfig` into `setting`,
// with its field in `config`. Returns false for other names.
static bool find_whole_setting(const char *name, ModConfig *config, WholeSetting *setting) {
    const WholeSetting settings[] = {
        {
            .name = "grass_density",
            .number = &config->grass_density_percent,
            .min_value = GRASS_DENSITY_MIN_PERCENT,
            .max_value = GRASS_DENSITY_MAX_PERCENT,
        },
        {
            .name = "grass_distance",
            .number = &config->grass_distance_meters,
            .min_value = GRASS_DISTANCE_MIN_METERS,
            .max_value = GRASS_DISTANCE_MAX_METERS,
        },
        {
            .name = "grass_size",
            .number = &config->grass_size_percent,
            .min_value = GRASS_SIZE_MIN_PERCENT,
            .max_value = GRASS_SIZE_MAX_PERCENT,
        },
        {
            .name = "grass_brightness",
            .number = &config->grass_brightness_percent,
            .min_value = GRASS_BRIGHTNESS_MIN_PERCENT,
            .max_value = GRASS_BRIGHTNESS_MAX_PERCENT,
        },
        {
            .name = "grass_wind",
            .number = &config->grass_wind_percent,
            .min_value = GRASS_WIND_MIN_PERCENT,
            .max_value = GRASS_WIND_MAX_PERCENT,
        },
        {
            .name = "grass_gust_sheen",
            .number = &config->grass_gust_sheen_percent,
            .min_value = GRASS_GUST_SHEEN_MIN_PERCENT,
            .max_value = GRASS_GUST_SHEEN_MAX_PERCENT,
        },
        {
            .name = "grass_gust_sheen_fog",
            .number = &config->grass_gust_sheen_fog_percent,
            .min_value = GRASS_GUST_SHEEN_MIN_PERCENT,
            .max_value = GRASS_GUST_SHEEN_MAX_PERCENT,
        },
        {
            .name = "grass_sparsity",
            .number = &config->grass_sparsity_percent,
            .min_value = GRASS_SPARSITY_MIN_PERCENT,
            .max_value = GRASS_SPARSITY_MAX_PERCENT,
        },
        {
            .name = "tree_wind",
            .number = &config->tree_wind_percent,
            .min_value = TREE_WIND_MIN_PERCENT,
            .max_value = TREE_WIND_MAX_PERCENT,
        },
        {
            .name = "tree_leaf_grass_color",
            .number = &config->tree_leaf_grass_color_percent,
            .min_value = TREE_LEAF_GRASS_COLOR_MIN_PERCENT,
            .max_value = TREE_LEAF_GRASS_COLOR_MAX_PERCENT,
        },
        {
            .name = "grass_edge_softness",
            .number = &config->grass_edge_softness_percent,
            .min_value = GRASS_EDGE_SOFTNESS_MIN_PERCENT,
            .max_value = GRASS_EDGE_SOFTNESS_MAX_PERCENT,
        },
    };
    int setting_count = sizeof settings / sizeof settings[0];
    for (int setting_index = 0; setting_index < setting_count; setting_index++) {
        if (!strcmp(name, settings[setting_index].name)) {
            *setting = settings[setting_index];
            return true;
        }
    }
    return false;
}


// `apply_whole_setting` sets the field of `setting` from a whole number within its limits. Any
// other value is logged, keeps the current number, and makes the function return false.
static bool apply_whole_setting(const WholeSetting *setting, const char *value) {
    int number;
    bool is_whole = read_whole_number(value, &number);
    if (is_whole && number >= setting->min_value && number <= setting->max_value) {
        *setting->number = number;
        write_log("%s %d", setting->name, number);
        return true;
    }
    write_log(CONFIG_FILE_NAME ": %s '%s' is not a whole number from %d to %d", setting->name,
              value, setting->min_value, setting->max_value);
    return false;
}


// `apply_reverse_key` stores the modifier key for backward moves. Returns false, after a log line,
// for a value other than "alt", "ctrl" or "shift".
static bool apply_reverse_key(const char *value, ModConfig *config) {
    int key = read_modifier_key(value);
    if (key == NO_KEY) {
        write_log(CONFIG_FILE_NAME ": reverse_key '%s' is not alt, ctrl or shift", value);
        return false;
    }
    config->reverse_key = key;
    write_log("reverse_key %s", value);
    return true;
}


// A setting of `ModConfig` whose value is "true" or "false".
typedef struct {
    const char *name;                  // name in the settings file
    bool *flag;                        // field of `ModConfig` that the value sets
    bool is_logged;                    // whether `apply_on_off` logs the value it reads
} OnOffSetting;


// `apply_on_off` sets the flag of `setting` from "true" or "false". Any other value is logged,
// keeps the current flag, and makes the function return false.
static bool apply_on_off(const OnOffSetting *setting, const char *value) {
    bool is_on;
    if (!read_on_off(value, &is_on)) {
        write_log(CONFIG_FILE_NAME ": %s '%s' is not true or false", setting->name, value);
        return false;
    }
    *setting->flag = is_on;
    if (setting->is_logged)
        write_log("%s %s", setting->name, value);
    return true;
}


// `find_on_off_setting` copies the on/off setting `name` of `ModConfig` into `setting`, with its
// flag in `config`. Returns false for other names.
static bool find_on_off_setting(const char *name, ModConfig *config, OnOffSetting *setting) {
    const OnOffSetting settings[] = {
        {
            .name = "disablehitslow",
            .flag = &config->is_hit_slowdown_disabled,
            .is_logged = true,
        },
        {
            .name = "music_loop",
            .flag = &config->is_music_loop_on,
            .is_logged = true,
        },
        {
            .name = "dropship_reinforce",
            .flag = &config->is_dropship_reinforce_on,
            .is_logged = true,
        },
        {
            .name = "dropship_call_explored",
            .flag = &config->is_dropship_call_explored_on,
            .is_logged = true,
        },
        {
            .name = "camera_zoom_range",
            .flag = &config->is_camera_zoom_range_on,
            .is_logged = true,
        },
        {
            .name = "borderless",
            .flag = &config->is_borderless_on,
            .is_logged = true,
        },
        {
            .name = "grass",
            .flag = &config->is_grass_on,
            .is_logged = true,
        },
        {
            .name = "grass_trample",
            .flag = &config->is_grass_trample_on,
            .is_logged = true,
        },
        {
            .name = "grass_soft_edges",
            .flag = &config->is_grass_soft_edges_on,
            .is_logged = true,
        },
        {
            .name = "grass_trilinear",
            .flag = &config->is_grass_trilinear_on,
            .is_logged = true,
        },
        {
            .name = "fog_of_war",
            .flag = &config->is_fog_of_war_on,
            .is_logged = true,
        },
        {
            .name = "fog_of_war_gray",
            .flag = &config->is_fog_of_war_gray_on,
            .is_logged = true,
        },
        {
            .name = "fog_of_war_gray_only",
            .flag = &config->is_fog_of_war_gray_only_on,
            .is_logged = true,
        },
        {
            .name = "fog_of_war_fade",
            .flag = &config->is_fog_of_war_fade_on,
            .is_logged = true,
        },
        {
            .name = "terrain_renderer",
            .flag = &config->is_terrain_renderer_on,
            .is_logged = true,
        },
        {
            .name = "grass_hide_game_weeds",
            .flag = &config->is_game_weeds_hidden,
            .is_logged = true,
        },
        {
            .name = "detailed_trees",
            .flag = &config->is_detailed_trees_on,
            .is_logged = true,
        },
    };
    int setting_count = sizeof settings / sizeof settings[0];
    for (int setting_index = 0; setting_index < setting_count; setting_index++) {
        if (!strcmp(name, settings[setting_index].name)) {
            *setting = settings[setting_index];
            return true;
        }
    }
    return false;
}


// `apply_switch` sets an on/off switch of sim.h from "true" or "false". The switches are named
// like command-line options, such as "--smoothroute", and the settings file leaves out the
// dashes. Returns false, after a log line, for an unknown name or another value.
static bool apply_switch(const char *name, const char *value) {
    char switch_name[SWITCH_NAME_BUFFER_SIZE];
    snprintf(switch_name, sizeof switch_name, "--%s", name);
    bool *flag = find_on_off_switch(switch_name);
    bool is_on;
    bool is_on_or_off = read_on_off(value, &is_on);
    if (!flag || !is_on_or_off) {
        write_log(CONFIG_FILE_NAME ": cannot use '%s = %s'", name, value);
        return false;
    }
    *flag = is_on;
    write_log("switch %s %s", name, value);
    return true;
}


// `apply_config_setting` looks for `name` first among the settings of `ModConfig`, and last
// among the on/off switches of formation following.
bool apply_config_setting(const char *name, const char *value, ModConfig *config) {
    OnOffSetting on_off_setting;
    if (find_on_off_setting(name, config, &on_off_setting))
        return apply_on_off(&on_off_setting, value);
    WholeSetting whole_setting;
    if (find_whole_setting(name, config, &whole_setting))
        return apply_whole_setting(&whole_setting, value);
    if (!strcmp(name, "reverse_key"))
        return apply_reverse_key(value, config);
    if (!strcmp(name, "resolution"))
        return apply_resolution(value, config);
    if (!strcmp(name, "ui_scale"))
        return apply_scale_factor(name, value, &config->ui_scale_factor);
    if (!strcmp(name, "menu_scale"))
        return apply_scale_factor(name, value, &config->menu_scale_factor);
    if (!strcmp(name, "music_loop_pause"))
        return apply_music_loop_pause(value, config);
    if (!strcmp(name, "ai_voice_volume"))
        return apply_ai_voice_volume(value, config);
    if (!strcmp(name, "grass_mip_bias"))
        return apply_grass_mip_bias(value, config);
    return apply_switch(name, value);
}


// `apply_default_setting` turns the log off around `apply_config_setting`: `write_log` writes
// nothing while `is_log_on` is false. Each default would otherwise add a log line at every core
// load, before the lines of the settings file.
bool apply_default_setting(const char *name, const char *value, ModConfig *config) {
    bool is_log_on = config->is_log_on;
    config->is_log_on = false;
    bool is_applied = apply_config_setting(name, value, config);
    config->is_log_on = is_log_on;
    return is_applied;
}


// `get_config_path` writes the path of the file `file_name` in the game folder to `path`.
static void get_config_path(const char *file_name, char *path, size_t path_size) {
    snprintf(path, path_size, "%s%s", get_game_folder_path(), file_name);
}


// `split_setting_line` cuts the comment off `line` and splits the rest at '=' into `name` and
// `value`, without the spaces around them. It writes into `line`, and the two results point into
// it. Returns false for a line without '=', such as an empty or comment line.
static bool split_setting_line(char *line, char **name, char **value) {
    char *comment = strchr(line, '#');
    if (comment)
        *comment = '\0';
    char *separator = strchr(line, '=');
    if (!separator)
        return false;
    *separator = '\0';
    *name = trim_spaces(line);
    *value = trim_spaces(separator + 1);
    return true;
}


// `replace_config_file` closes `new_file` and moves it from `new_path` over `config_path`. When
// a write or the move fails, it deletes the new file and returns false.
static bool replace_config_file(FILE *new_file, const char *new_path, const char *config_path) {
    // `fclose` writes the buffered rest of the file; without its result, a failure there would
    // go unnoticed.
    bool is_written = !ferror(new_file);
    is_written = fclose(new_file) == 0 && is_written;
    if (is_written && MoveFileExA(new_path, config_path, MOVEFILE_REPLACE_EXISTING))
        return true;
    DeleteFileA(new_path);
    return false;
}


// `read_config` applies each line of gcsd_settings.ini to `config`, and gives the values it uses
// to the Mod options page. Without that file, the defaults stay.
void read_config(ModConfig *config) {
    char config_path[MAX_PATH];
    get_config_path(CONFIG_FILE_NAME, config_path, sizeof config_path);
    FILE *config_file = fopen(config_path, "r");
    if (!config_file) {
        write_log("no %s: default settings", CONFIG_FILE_NAME);
        return;
    }

    // Lines that `split_setting_line` rejects are skipped without a log line. Lines with a value
    // that `apply_config_setting` rejects are logged there, and the Mod options page does not
    // get them.
    char line[LINE_BUFFER_SIZE];
    while (fgets(line, sizeof line, config_file)) {
        char *name;
        char *value;
        if (!split_setting_line(line, &name, &value) || !apply_config_setting(name, value, config))
            continue;
        note_mod_option_value(name, value);
    }
    fclose(config_file);
}


// `is_setting_line` returns whether a line of the settings file sets `setting_name`. It splits a
// copy; `split_setting_line` writes into the text, and the caller still copies `line` unchanged.
static bool is_setting_line(const char *line, const char *setting_name) {
    char setting[LINE_BUFFER_SIZE];
    snprintf(setting, sizeof setting, "%s", line);
    char *name;
    char *value;
    return split_setting_line(setting, &name, &value) && !strcmp(name, setting_name);
}


// `save_config_line` copies gcsd_settings.ini to gcsd_settings.ini.new with each line that sets
// `name` replaced, or one added at the end, then replaces the file with the copy; a failed write
// would otherwise cut the file short. A missing file is created, starting with `CONFIG_HEADER`.
bool save_config_line(const char *name, const char *value) {
    char config_path[MAX_PATH];
    char new_path[MAX_PATH];
    get_config_path(CONFIG_FILE_NAME, config_path, sizeof config_path);
    snprintf(new_path, sizeof new_path, "%s" NEW_FILE_SUFFIX, config_path);
    FILE *new_file = fopen(new_path, "w");
    if (!new_file) {
        write_log("%s %s not saved: cannot write %s", name, value, CONFIG_FILE_NAME);
        return false;
    }

    FILE *config_file = fopen(config_path, "r");
    if (!config_file)
        fputs(CONFIG_HEADER, new_file);
    char line[LINE_BUFFER_SIZE];
    bool is_line_found = false;
    while (config_file && fgets(line, sizeof line, config_file)) {
        if (is_setting_line(line, name)) {
            fprintf(new_file, "%s = %s\n", name, value);
            is_line_found = true;
        } else {
            fputs(line, new_file);
        }
    }
    if (!is_line_found)
        fprintf(new_file, "%s = %s\n", name, value);
    if (config_file)
        fclose(config_file);

    if (!replace_config_file(new_file, new_path, config_path)) {
        write_log("%s %s not saved: cannot replace %s", name, value, CONFIG_FILE_NAME);
        return false;
    }
    write_log(CONFIG_FILE_NAME ": %s = %s saved", name, value);
    return true;
}
