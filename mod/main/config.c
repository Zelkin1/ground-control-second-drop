// The core reads gcsd_settings.ini, the settings file in the game folder, at each of its loads,
// and rewrites lines of the file for the game options: each changed setting of the "second
// drop" tab (mod_options.c), the "resolution" line when the video menu applies a modern size,
// and the "ai_voice_volume" line when the player accepts the options with the AI voice slider
// moved. Each line is "name = value", and text after '#' is a comment. While the file is
// missing, the core keeps the default settings.
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "interface.h"
#include "settings.h"

#define NEW_FILE_SUFFIX ".new"        // copy that replaces the file once fully written
// First line of each settings file that the core creates.
#define CONFIG_HEADER                                                                             \
    "# Settings of Ground Control: Second Drop. The game options menu writes this file.\n"
#define LINE_BUFFER_SIZE 256        // `fgets` reads longer lines in several pieces
#define CHOICE_LIST_SIZE 128        // log text that lists the values of a choice setting
// Format version that the settings file states in its `settings_version` line. Without it, a
// later format change could not tell the files to convert. A file without the line counts as
// version 1.
#define SETTINGS_VERSION 1
#define SETTINGS_VERSION_NAME "settings_version"        // name in the version line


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
    // A size is two whole numbers joined by 'x', with no text after the height.
    char *end;
    long width = strtol(value, &end, 10);
    bool is_size = end != value && *end == 'x';
    long height = 0;
    if (is_size) {
        const char *height_text = end + 1;
        height = strtol(height_text, &end, 10);
        is_size = end != height_text && *end == '\0';
    }
    config->saved_resolution_width = 0;
    config->saved_resolution_height = 0;
    if (is_size && width > 0 && height > 0) {
        config->saved_resolution_width = (int)width;
        config->saved_resolution_height = (int)height;
        return true;
    }
    if (strcmp(value, "off") == 0)
        return true;
    mod_write_log("settings: " CONFIG_FILE_NAME
                  ": resolution '%s' is not off or a size such as 1920x1080",
                  value);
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
        mod_write_log("settings: %s %.2f", name, number);
        return true;
    }
    if (!strcmp(value, "off"))
        return true;
    mod_write_log("settings: " CONFIG_FILE_NAME
                  ": %s '%s' is not off or a number of at least 1, such as 1.5",
                  name, value);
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


// `get_setting_field` returns the address of the `ModConfig` field that `setting` sets in
// `config`. The settings table (settings.c) gives the field by its `offsetof` byte offset.
static void *get_setting_field(const Setting *setting, ModConfig *config) {
    return &((uint8_t *)config)[setting->field_offset];
}


// `apply_on_off` sets the flag of `setting` from "true" or "false". Any other value is logged,
// keeps the current flag, and makes the function return false.
static bool apply_on_off(const Setting *setting, const char *value, ModConfig *config) {
    bool is_on;
    bool is_on_or_off = read_on_off(value, &is_on);

    // A switch is a flag of pathfinding.h outside `ModConfig`, and its log lines start with
    // "switch".
    if (setting->switch_flag) {
        if (!is_on_or_off) {
            mod_write_log("settings: " CONFIG_FILE_NAME ": cannot use '%s = %s'", setting->name,
                          value);
            return false;
        }
        *setting->switch_flag = is_on;
        mod_write_log("settings: switch %s %s", setting->name, value);
        return true;
    }

    // Any other on/off setting is a `bool` field of `ModConfig`.
    if (!is_on_or_off) {
        mod_write_log("settings: " CONFIG_FILE_NAME ": %s '%s' is not true or false",
                      setting->name, value);
        return false;
    }
    bool *flag = get_setting_field(setting, config);
    *flag = is_on;
    mod_write_log("settings: %s %s", setting->name, value);
    return true;
}


// `format_choice_list` writes the values of the choice setting `setting` to `text` for a log
// line, such as "alt, ctrl or shift". A list longer than `text` is cut off at its end.
static void format_choice_list(const Setting *setting, char *text, size_t text_size) {
    size_t length = 0;
    text[0] = '\0';
    for (int choice_index = 0; choice_index < setting->choice_count; choice_index++) {
        const char *separator = ", ";
        if (choice_index == 0)
            separator = "";
        else if (choice_index == setting->choice_count - 1)
            separator = " or ";
        const char *choice_value = setting->choices[choice_index].value;
        int written = snprintf(&text[length], text_size - length, "%s%s", separator, choice_value);
        if (written < 0 || (size_t)written >= text_size - length)
            return;
        length += (size_t)written;
    }
}


// `apply_choice` stores the number of the choice of `setting` whose value text is `value`, such
// as `VK_SHIFT` for "shift". An unknown value is logged with the valid values, keeps the current
// number, and makes the function return false.
static bool apply_choice(const Setting *setting, const char *value, ModConfig *config) {
    for (int choice_index = 0; choice_index < setting->choice_count; choice_index++) {
        const SettingChoice *choice = &setting->choices[choice_index];
        if (strcmp(choice->value, value) != 0)
            continue;
        int *field = get_setting_field(setting, config);
        *field = choice->number;
        mod_write_log("settings: %s %s", setting->name, value);
        return true;
    }
    char choice_list[CHOICE_LIST_SIZE];
    format_choice_list(setting, choice_list, sizeof choice_list);
    mod_write_log("settings: " CONFIG_FILE_NAME ": %s '%s' is not %s", setting->name, value,
                  choice_list);
    return false;
}


// `apply_whole` sets the `int` field of `setting` from a whole number within its limits. Any
// other value is logged, keeps the current number, and makes the function return false.
static bool apply_whole(const Setting *setting, const char *value, ModConfig *config) {
    int number;
    bool is_whole = read_whole_number(value, &number);
    // The table stores the limits of all number settings as floats.
    int min_value = (int)setting->min_value;
    int max_value = (int)setting->max_value;
    if (is_whole && number >= min_value && number <= max_value) {
        int *field = get_setting_field(setting, config);
        *field = number;
        mod_write_log("settings: %s %d", setting->name, number);
        return true;
    }
    mod_write_log("settings: " CONFIG_FILE_NAME ": %s '%s' is not a whole number from %d to %d",
                  setting->name, value, min_value, max_value);
    return false;
}


// `apply_float` sets the `float` field of `setting` from a number within its limits. Any other
// value is logged, keeps the current number, and makes the function return false.
static bool apply_float(const Setting *setting, const char *value, ModConfig *config) {
    float number;
    bool is_number = read_number(value, &number);
    if (is_number && number >= setting->min_value && number <= setting->max_value) {
        float *field = get_setting_field(setting, config);
        *field = number;
        mod_write_log("settings: %s %.2f", setting->name, number);
        return true;
    }
    mod_write_log("settings: " CONFIG_FILE_NAME ": %s '%s' is not a number from %.0f to %.0f",
                  setting->name, value, setting->min_value, setting->max_value);
    return false;
}


// `settings_apply` finds the row of `name` in the settings table (settings.c) and reads
// `value` by the row kind. Returns false, after a log line, for an unknown name or a value that
// the row does not accept.
bool settings_apply(const char *name, const char *value, ModConfig *config) {
    int setting_index = settings_find_setting_index(name);
    if (setting_index < 0) {
        mod_write_log("settings: " CONFIG_FILE_NAME ": cannot use '%s = %s'", name, value);
        return false;
    }
    const Setting *setting = &SETTINGS[setting_index];
    switch (setting->kind) {
    case SETTING_ON_OFF:
        return apply_on_off(setting, value, config);
    case SETTING_CHOICE:
        return apply_choice(setting, value, config);
    case SETTING_WHOLE:
        return apply_whole(setting, value, config);
    case SETTING_FLOAT:
        return apply_float(setting, value, config);
    case SETTING_SCALE:
        return apply_scale_factor(name, value, get_setting_field(setting, config));
    case SETTING_RESOLUTION:
        return apply_resolution(value, config);
    case SETTING_HEADING:
        // Headings have no name, and `settings_find_setting_index` never returns them.
        break;
    }
    return false;
}


// `apply_default_setting` turns the log off around `settings_apply`: `mod_write_log` writes
// nothing while `is_log_on` is false. Each default would otherwise add a log line at every core
// load, before the lines of the settings file.
static bool apply_default_setting(const char *name, const char *value, ModConfig *config) {
    bool is_log_on = config->is_log_on;
    config->is_log_on = false;
    bool is_applied = settings_apply(name, value, config);
    config->is_log_on = is_log_on;
    return is_applied;
}


// `settings_apply_setting_defaults` applies the default value of each named row of the settings
// table to `config`. The core runs it at each load, before `settings_read_file`.
void settings_apply_setting_defaults(ModConfig *config) {
    for (int setting_index = 0; setting_index < SETTING_COUNT; setting_index++) {
        const Setting *setting = &SETTINGS[setting_index];
        if (setting->name && setting->default_value)
            apply_default_setting(setting->name, setting->default_value, config);
    }
}


// `get_config_path` writes the path of the file `file_name` in the game folder to `path`.
static void get_config_path(const char *file_name, char *path, size_t path_size) {
    snprintf(path, path_size, "%s%s", mod_get_game_folder_path(), file_name);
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


// `check_settings_version` logs a `settings_version` value that is not a whole number, or a
// version newer than `SETTINGS_VERSION`. The settings of a newer file are still read, and the
// mod uses those that it knows.
static void check_settings_version(const char *value) {
    int version;
    if (!read_whole_number(value, &version)) {
        mod_write_log("settings: " CONFIG_FILE_NAME ": %s '%s' is not a whole number",
                      SETTINGS_VERSION_NAME, value);
        return;
    }
    if (version > SETTINGS_VERSION)
        mod_write_log("settings: " CONFIG_FILE_NAME
                      ": version %d is newer than this mod (%d); its known settings are read",
                      version, SETTINGS_VERSION);
}


// `settings_read_file` applies each line of gcsd_settings.ini to `config`, and gives the values
// it uses to the Mod options page. Without that file, the defaults stay.
void settings_read_file(ModConfig *config) {
    char config_path[MAX_PATH];
    get_config_path(CONFIG_FILE_NAME, config_path, sizeof config_path);
    FILE *config_file = fopen(config_path, "r");
    if (!config_file) {
        mod_write_log("settings: no %s: default settings", CONFIG_FILE_NAME);
        return;
    }

    // Lines that `split_setting_line` rejects are skipped without a log line. Lines with a value
    // that `settings_apply` rejects are logged there, and the Mod options page does not
    // get them.
    char line[LINE_BUFFER_SIZE];
    while (fgets(line, sizeof line, config_file)) {
        char *name;
        char *value;
        if (!split_setting_line(line, &name, &value))
            continue;
        // The version line has no settings table row; `settings_apply` would log it as unknown.
        if (!strcmp(name, SETTINGS_VERSION_NAME)) {
            check_settings_version(value);
            continue;
        }
        if (!settings_apply(name, value, config))
            continue;
        mod_options_note_option_value(name, value);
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


// `settings_save_config_line` copies gcsd_settings.ini to gcsd_settings.ini.new with each line
// that sets `name` replaced, or one added at the end, then replaces the file with the copy; a
// failed write would otherwise cut the file short.
bool settings_save_config_line(const char *name, const char *value) {
    char config_path[MAX_PATH];
    char new_path[MAX_PATH];
    get_config_path(CONFIG_FILE_NAME, config_path, sizeof config_path);
    snprintf(new_path, sizeof new_path, "%s" NEW_FILE_SUFFIX, config_path);
    FILE *new_file = fopen(new_path, "w");
    if (!new_file) {
        mod_write_log("settings: %s %s not saved: cannot write %s", name, value, CONFIG_FILE_NAME);
        return false;
    }

    // A missing file is created, starting with `CONFIG_HEADER`. A file without a version line,
    // new or older, gets one after its existing lines.
    FILE *config_file = fopen(config_path, "r");
    if (!config_file)
        fputs(CONFIG_HEADER, new_file);
    char line[LINE_BUFFER_SIZE];
    bool is_line_found = false;
    bool is_version_found = false;
    while (config_file && fgets(line, sizeof line, config_file)) {
        is_version_found = is_version_found || is_setting_line(line, SETTINGS_VERSION_NAME);
        if (is_setting_line(line, name)) {
            fprintf(new_file, "%s = %s\n", name, value);
            is_line_found = true;
        } else {
            fputs(line, new_file);
        }
    }
    if (!is_version_found)
        fprintf(new_file, SETTINGS_VERSION_NAME " = %d\n", SETTINGS_VERSION);
    if (!is_line_found)
        fprintf(new_file, "%s = %s\n", name, value);
    if (config_file)
        fclose(config_file);

    if (!replace_config_file(new_file, new_path, config_path)) {
        mod_write_log("settings: %s %s not saved: cannot replace %s", name, value,
                      CONFIG_FILE_NAME);
        return false;
    }
    mod_write_log("settings: " CONFIG_FILE_NAME ": %s = %s saved", name, value);
    return true;
}
