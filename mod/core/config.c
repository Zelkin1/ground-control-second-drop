// Reads gcmod.ini, the settings file in the game folder, at each load of the core. Rewrites its
// "resolution" line when the video menu applies a modern size, and its "ai_voice_volume" line
// when the player accepts the options with the AI voice slider moved. Each line is
// "name = value", and text after '#' is a comment.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "sim.h"

#define CONFIG_FILE_NAME "gcmod.ini"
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


// `read_on_off` writes whether `value` is "on" to `is_on`. Returns false when `value` is
// neither "on" nor "off".
static bool read_on_off(const char *value, bool *is_on) {
    *is_on = !strcmp(value, "on");
    return *is_on || !strcmp(value, "off");
}


// `apply_resolution` stores the screen size of a "resolution" line, such as "1920x1080". Any
// other value, including "off", leaves no saved size; values other than "off" are logged as
// errors.
static void apply_resolution(const char *value, ModConfig *config) {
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
    } else if (strcmp(value, "off")) {
        write_log("gcmod.ini: resolution '%s' is not off or a size such as 1920x1080", value);
    }
}


// `apply_ui_scale` stores a "ui_scale" factor above 1. Any other value, including "off", turns
// the interface scale off; only values other than "off" are logged as errors.
static void apply_ui_scale(const char *value, ModConfig *config) {
    float factor;
    bool is_number = read_number(value, &factor);
    config->ui_scale_factor = 0;
    if (is_number && factor > 1) {
        config->ui_scale_factor = factor;
        write_log("ui_scale %.2f", factor);
    } else if (strcmp(value, "off")) {
        write_log("gcmod.ini: ui_scale '%s' is not off or a number above 1, such as 1.5", value);
    }
}


// `apply_middle_rotate_sensitivity` stores a factor above 0 for the camera turn. An invalid value
// keeps the default.
static void apply_middle_rotate_sensitivity(const char *value, ModConfig *config) {
    float factor;
    bool is_number = read_number(value, &factor);
    if (is_number && factor > 0) {
        config->middle_rotate_sensitivity = factor;
        write_log("middlerotate_sensitivity %.2f", factor);
    } else {
        write_log("gcmod.ini: middlerotate_sensitivity '%s' is not a number above 0", value);
    }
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
// computer's voice announcements. An invalid value keeps the default.
static void apply_ai_voice_volume(const char *value, ModConfig *config) {
    float volume;
    bool is_number = read_number(value, &volume);
    if (is_number && volume >= 0 && volume <= 1) {
        config->ai_voice_volume = volume;
        write_log("ai_voice_volume %.2f", volume);
    } else {
        write_log("gcmod.ini: ai_voice_volume '%s' is not a number from 0 to 1", value);
    }
}


static void apply_music_loop_pause(const char *value, ModConfig *config) {
    if (read_whole_number(value, &config->music_loop_pause_seconds))
        write_log("music_loop_pause %d", config->music_loop_pause_seconds);
    else
        write_log("gcmod.ini: music_loop_pause '%s' is not a whole number of 0 or more", value);
}


// A setting of `ModConfig` whose value is "on" or "off".
typedef struct {
    const char *name;                  // name in gcmod.ini
    bool *flag;                        // field of `ModConfig` that the value sets
    bool is_logged;                    // whether `apply_on_off` logs the value it reads
} OnOffSetting;


// `apply_on_off` sets the flag of `setting` from "on" or "off", and logs any other value.
static void apply_on_off(const OnOffSetting *setting, const char *value) {
    bool is_on;
    if (!read_on_off(value, &is_on)) {
        write_log("gcmod.ini: %s '%s' is not on or off", setting->name, value);
        return;
    }
    *setting->flag = is_on;
    if (setting->is_logged)
        write_log("%s %s", setting->name, value);
}


// `apply_on_off_setting` applies `value` when `name` is an on/off setting of `ModConfig`.
// Returns false for other names.
static bool apply_on_off_setting(const char *name, const char *value, ModConfig *config) {
    // The values of "log" and "modern_resolution" are not logged. TODO: confirm why.
    const OnOffSetting settings[] = {
        {
            .name = "log",
            .flag = &config->is_log_on,
            .is_logged = false,
        },
        {
            .name = "modern_resolution",
            .flag = &config->is_modern_resolution_on,
            .is_logged = false,
        },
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
            .name = "dropship_call",
            .flag = &config->is_dropship_call_on,
            .is_logged = true,
        },
        {
            .name = "dropship_reinforce",
            .flag = &config->is_dropship_reinforce_on,
            .is_logged = true,
        },
        {
            .name = "dropship_heal",
            .flag = &config->is_dropship_heal_on,
            .is_logged = true,
        },
        {
            .name = "dropship_faction_fix",
            .flag = &config->is_dropship_faction_fix_on,
            .is_logged = true,
        },
        {
            .name = "screenshot",
            .flag = &config->is_screenshot_on,
            .is_logged = true,
        },
        {
            .name = "ai_voice_slider",
            .flag = &config->is_ai_voice_slider_on,
            .is_logged = true,
        },
    };
    int setting_count = sizeof settings / sizeof settings[0];
    for (int setting_index = 0; setting_index < setting_count; setting_index++) {
        if (!strcmp(name, settings[setting_index].name)) {
            apply_on_off(&settings[setting_index], value);
            return true;
        }
    }
    return false;
}


// `apply_setting` applies one "name = value" line: first the settings of `ModConfig`, then the
// movement mode, and last the on/off switches of formation following. Logs the lines it cannot
// use.
static void apply_setting(const char *name, const char *value, ModConfig *config) {
    if (apply_on_off_setting(name, value, config))
        return;
    if (!strcmp(name, "reverse_key")) {
        int key = read_modifier_key(value);
        if (key != NO_KEY) {
            config->reverse_key = key;
            write_log("reverse_key %s", value);
        } else {
            write_log("gcmod.ini: reverse_key '%s' is not alt, ctrl or shift", value);
        }
        return;
    }
    if (!strcmp(name, "resolution")) {
        apply_resolution(value, config);
        return;
    }
    if (!strcmp(name, "ui_scale")) {
        apply_ui_scale(value, config);
        return;
    }
    if (!strcmp(name, "middlerotate_sensitivity")) {
        apply_middle_rotate_sensitivity(value, config);
        return;
    }
    if (!strcmp(name, "music_loop_pause")) {
        apply_music_loop_pause(value, config);
        return;
    }
    if (!strcmp(name, "ai_voice_volume")) {
        apply_ai_voice_volume(value, config);
        return;
    }
    if (!strcmp(name, "avoid")) {
        bool is_form = !strcmp(value, "form");
        bool is_coord = !strcmp(value, "coord");
        if (is_form || is_coord) {
            avoid_mode = is_coord ? AVOID_COORD : AVOID_FORM;
            write_log("avoid %s", value);
        } else {
            write_log("gcmod.ini: avoid '%s' is not form or coord", value);
        }
        return;
    }

    // The switches carry the names of the simulator options, such as "--lanes"; gcmod.ini
    // leaves out the dashes.
    char switch_name[SWITCH_NAME_BUFFER_SIZE];
    snprintf(switch_name, sizeof switch_name, "--%s", name);
    bool *flag = find_on_off_switch(switch_name);
    bool is_on;
    bool is_on_or_off = read_on_off(value, &is_on);
    if (!flag || !is_on_or_off) {
        write_log("gcmod.ini: cannot use '%s = %s'", name, value);
        return;
    }
    *flag = is_on;
    write_log("switch %s %s", name, value);
}


// `get_config_path` writes the path of gcmod.ini in the game folder to `path`.
static void get_config_path(char *path, size_t path_size) {
    snprintf(path, path_size, "%s%s", get_game_folder_path(), CONFIG_FILE_NAME);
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


// `read_config` applies each line of gcmod.ini to `config`. Without the file, the defaults stay.
void read_config(ModConfig *config) {
    char config_path[MAX_PATH];
    get_config_path(config_path, sizeof config_path);
    FILE *config_file = fopen(config_path, "r");
    if (!config_file) {
        write_log("no %s: default settings", CONFIG_FILE_NAME);
        return;
    }

    // Lines that `split_setting_line` rejects are skipped without a log line.
    char line[LINE_BUFFER_SIZE];
    while (fgets(line, sizeof line, config_file)) {
        char *name;
        char *value;
        if (split_setting_line(line, &name, &value))
            apply_setting(name, value, config);
    }
    fclose(config_file);
}


// `is_setting_line` returns whether a line of gcmod.ini sets `setting_name`. It splits a copy;
// `split_setting_line` writes into the text, and the caller still copies `line` unchanged.
static bool is_setting_line(const char *line, const char *setting_name) {
    char setting[LINE_BUFFER_SIZE];
    snprintf(setting, sizeof setting, "%s", line);
    char *name;
    char *value;
    return split_setting_line(setting, &name, &value) && !strcmp(name, setting_name);
}


// `save_config_line` copies gcmod.ini to gcmod.ini.new with each line that sets `name` replaced,
// or with one added at the end, and then replaces gcmod.ini with the copy. A failed write would
// otherwise leave gcmod.ini cut short.
bool save_config_line(const char *name, const char *value) {
    char config_path[MAX_PATH];
    char new_path[MAX_PATH];
    get_config_path(config_path, sizeof config_path);
    snprintf(new_path, sizeof new_path, "%s.new", config_path);
    // Without gcmod.ini, nothing is saved. TODO: confirm why no new file is created then.
    FILE *config_file = fopen(config_path, "r");
    FILE *new_file = config_file ? fopen(new_path, "w") : NULL;
    if (!new_file) {
        if (config_file)
            fclose(config_file);
        write_log("%s %s not saved: cannot write %s", name, value, CONFIG_FILE_NAME);
        return false;
    }

    char line[LINE_BUFFER_SIZE];
    bool is_line_found = false;
    while (fgets(line, sizeof line, config_file)) {
        if (is_setting_line(line, name)) {
            fprintf(new_file, "%s = %s\n", name, value);
            is_line_found = true;
        } else {
            fputs(line, new_file);
        }
    }
    if (!is_line_found)
        fprintf(new_file, "%s = %s\n", name, value);
    // `fclose` writes the buffered rest of the file; without its result, a failure there would
    // go unnoticed.
    fclose(config_file);
    bool is_written = !ferror(new_file);
    is_written = fclose(new_file) == 0 && is_written;

    if (!is_written || !MoveFileExA(new_path, config_path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(new_path);
        write_log("%s %s not saved: cannot replace %s", name, value, CONFIG_FILE_NAME);
        return false;
    }
    write_log("gcmod.ini: %s = %s saved", name, value);
    return true;
}
