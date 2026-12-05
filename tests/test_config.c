// The tests in this file check the settings parser (config.c) against the settings table
// (settings.c): the default values, each value kind, rejected values, and the read and save of the
// settings file. tests/run_tests.sh builds and runs them; the exit status is `EXIT_FAILURE` when a
// check fails. The functions above the tests replace those that config.c calls in the core and
// the Mod options page.

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pathfinding.h"
#include "settings.h"
#include "check.h"

// Folder of the test programs (`TEST_DIR` in tests/run_tests.sh), relative to the project root
// where the script runs them. It ends with '/'; config.c appends the file name to it directly.
#define TEST_FOLDER "build/tests/"
#define CONFIG_PATH TEST_FOLDER CONFIG_FILE_NAME        // settings file that the tests write
#define LOG_LINE_SIZE 512                               // longer log lines are cut
#define FILE_TEXT_SIZE 4096                             // longer settings files are read in part
#define VALUE_TEXT_SIZE 32                              // text of one whole number value

// Last line that config.c logged. The tests of rejected values and of the settings version check
// that it names the problem.
static char last_log_line[LOG_LINE_SIZE];
static int noted_value_count;        // calls of `mod_options_note_option_value`


// This `mod_write_log` replaces the one in core.c, and keeps the formatted line in
// `last_log_line` instead of passing it to the loader.
void mod_write_log(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(last_log_line, sizeof last_log_line, format, arguments);
    va_end(arguments);
}


// This `mod_get_game_folder_path` replaces the one in core.c. It returns the test folder;
// otherwise, the tests would write the settings file in the game folder.
const char *mod_get_game_folder_path(void) {
    return TEST_FOLDER;
}


// This `mod_options_note_option_value` replaces the one of the Mod options page, and only counts
// the values that `settings_read_file` gives it.
void mod_options_note_option_value(const char *name, const char *value) {
    (void)name;
    (void)value;
    noted_value_count++;
}


// `find_setting` returns the settings table row named `name`, or NULL when no row has that name.
static const Setting *find_setting(const char *name) {
    int setting_index = settings_find_setting_index(name);
    return setting_index >= 0 ? &SETTINGS[setting_index] : NULL;
}


// `get_field` returns the address of the `ModConfig` field that `setting` sets in `config`, from
// the `offsetof` byte offset in the settings table.
static void *get_field(ModConfig *config, const Setting *setting) {
    return &((uint8_t *)config)[setting->field_offset];
}


// `test_defaults` checks that `settings_apply` accepts the default value of each named row, and
// that `settings_apply_setting_defaults` stores it for the whole number, float, and on/off rows.
static void test_defaults(void) {
    ModConfig config = {0};
    settings_apply_setting_defaults(&config);
    for (int setting_index = 0; setting_index < SETTING_COUNT; setting_index++) {
        const Setting *setting = &SETTINGS[setting_index];
        if (!setting->name || !setting->default_value)
            continue;
        // The default is applied to a copy. The checks below would otherwise test this call
        // instead of `settings_apply_setting_defaults`.
        ModConfig copy = config;
        check(settings_apply(setting->name, setting->default_value, &copy), "default accepted",
              setting_index);

        // A switch row sets a flag of pathfinding.h and has no `ModConfig` field to compare.
        bool is_field_setting = !setting->switch_flag;
        if (setting->kind == SETTING_WHOLE) {
            int expected = (int)strtol(setting->default_value, NULL, 10);
            check(*(int *)get_field(&config, setting) == expected, "default whole", setting_index);
        } else if (setting->kind == SETTING_FLOAT) {
            float expected = strtof(setting->default_value, NULL);
            check(*(float *)get_field(&config, setting) == expected, "default float",
                  setting_index);
        } else if (setting->kind == SETTING_ON_OFF && is_field_setting) {
            bool expected = strcmp(setting->default_value, "true") == 0;
            check(*(bool *)get_field(&config, setting) == expected, "default on/off",
                  setting_index);
        }
    }
}


// `test_on_off` checks a `ModConfig` on/off field and a switch: "true" and "false" set them, and
// any other value is rejected and keeps the current flag.
static void test_on_off(void) {
    ModConfig config = {.is_grass_on = true};
    check(settings_apply("grass", "false", &config) && !config.is_grass_on, "on/off", 0);
    check(!settings_apply("grass", "maybe", &config) && !config.is_grass_on, "on/off", 1);
    check(settings_apply("grass", "true", &config) && config.is_grass_on, "on/off", 2);

    // The switch is a global flag. It is restored at the end; otherwise, the later tests would
    // run with the switch off.
    bool old_switch = switches_is_smooth_driving_on;
    check(settings_apply("smoothdriving", "false", &config) && !switches_is_smooth_driving_on,
          "switch", 0);
    check(!settings_apply("smoothdriving", "off", &config) && !switches_is_smooth_driving_on,
          "switch", 1);
    switches_is_smooth_driving_on = old_switch;
}


// `test_choice` checks that a choice setting stores the number of a listed value, and that a
// value missing from its list ("space" for `reverse_key`) is rejected and keeps the number.
static void test_choice(void) {
    const Setting *setting = find_setting("reverse_key");
    const SettingChoice *last_choice = &setting->choices[setting->choice_count - 1];
    ModConfig config = {0};
    check(settings_apply("reverse_key", last_choice->value, &config) &&
              config.reverse_key == last_choice->number,
          "choice", 0);
    check(!settings_apply("reverse_key", "space", &config) &&
              config.reverse_key == last_choice->number,
          "choice", 1);
}


// `test_whole` checks that a whole number setting accepts both limits of its table row, and
// rejects a value above the upper limit, a negative value, text after the number, and no text.
static void test_whole(void) {
    const Setting *setting = find_setting("grass_density");
    int min_value = (int)setting->min_value;
    int max_value = (int)setting->max_value;
    char text[VALUE_TEXT_SIZE];
    ModConfig config = {0};

    // Values at the limits are stored. A rejected value keeps the stored one.
    snprintf(text, sizeof text, "%d", min_value);
    check(settings_apply("grass_density", text, &config) &&
              config.grass_density_percent == min_value,
          "whole", 0);
    snprintf(text, sizeof text, "%d", max_value);
    check(settings_apply("grass_density", text, &config) &&
              config.grass_density_percent == max_value,
          "whole", 1);
    snprintf(text, sizeof text, "%d", max_value + 1);
    check(!settings_apply("grass_density", text, &config) &&
              config.grass_density_percent == max_value,
          "whole", 2);
    check(strstr(last_log_line, "grass_density") != NULL, "whole log", 2);

    // Text that is not a whole number of 0 or more is rejected.
    check(!settings_apply("grass_density", "-5", &config), "whole", 3);
    check(!settings_apply("grass_density", "50x", &config), "whole", 4);
    check(!settings_apply("grass_density", "", &config), "whole", 5);
}


// `test_float` checks that a float setting stores a value inside its limits (0 to 1 for
// `ai_voice_volume`), and that a value above them or text keeps the stored value.
static void test_float(void) {
    ModConfig config = {0};
    check(settings_apply("ai_voice_volume", "0.25", &config) && config.ai_voice_volume == 0.25f,
          "float", 0);
    check(!settings_apply("ai_voice_volume", "1.5", &config) && config.ai_voice_volume == 0.25f,
          "float", 1);
    check(!settings_apply("ai_voice_volume", "abc", &config), "float", 2);
}


// `test_scale` checks that a scale setting stores a factor of at least 1, and that "off" turns
// the scale off.
static void test_scale(void) {
    ModConfig config = {0};
    check(settings_apply("ui_scale", "2", &config) && config.ui_scale_factor == 2, "scale", 0);
    check(settings_apply("ui_scale", "off", &config) && config.ui_scale_factor == 0, "scale", 1);
    // A rejected factor (below 1) also turns the scale off.
    config.ui_scale_factor = 2;
    check(!settings_apply("ui_scale", "0.5", &config) && config.ui_scale_factor == 0, "scale", 2);
}


// `test_resolution` checks that a "resolution" line stores a size such as "1920x1080", that "off"
// clears it, and that each malformed size is rejected.
static void test_resolution(void) {
    ModConfig config = {0};
    check(settings_apply("resolution", "1920x1080", &config) &&
              config.saved_resolution_width == 1920 && config.saved_resolution_height == 1080,
          "resolution", 0);
    check(settings_apply("resolution", "off", &config) && config.saved_resolution_width == 0 &&
              config.saved_resolution_height == 0,
          "resolution", 1);

    // A rejected value also clears the saved size. The width is set to 1 before each value;
    // otherwise, a value that left the size unchanged would pass as cleared.
    const char *const BAD_VALUES[] = {"1920x", "x1080", "1920x1080x", "0x1080", "abcx1080",
                                      "1920",  ""};
    int bad_count = sizeof BAD_VALUES / sizeof BAD_VALUES[0];
    for (int value_index = 0; value_index < bad_count; value_index++) {
        config.saved_resolution_width = 1;
        bool is_applied = settings_apply("resolution", BAD_VALUES[value_index], &config);
        check(!is_applied && config.saved_resolution_width == 0, "bad resolution", value_index);
    }
}


// `test_unknown_name` checks that `settings_apply` rejects a name without a settings table row.
static void test_unknown_name(void) {
    ModConfig config = {0};
    check(!settings_apply("no_such_setting", "true", &config), "unknown name", 0);
}


// `count_text` returns how many times `part` appears in `text`, overlaps included.
static int count_text(const char *text, const char *part) {
    int count = 0;
    for (const char *found = strstr(text, part); found; found = strstr(found + 1, part))
        count++;
    return count;
}


// `read_config_text` reads the test settings file into `text`, up to `text_size - 1` characters.
// Without the file, `text` stays empty.
static void read_config_text(char *text, size_t text_size) {
    text[0] = '\0';
    FILE *file = fopen(CONFIG_PATH, "r");
    if (!file)
        return;
    size_t length = fread(text, 1, text_size - 1, file);
    text[length] = '\0';
    fclose(file);
}


// `write_config_text` replaces the test settings file with `text`.
static void write_config_text(const char *text) {
    FILE *file = fopen(CONFIG_PATH, "w");
    if (!file)
        return;
    fputs(text, file);
    fclose(file);
}


// `test_settings_file` checks that `settings_save_config_line` creates the settings file and
// replaces a saved line, and that `settings_read_file` applies the lines it can use.
static void test_settings_file(void) {
    // The first save creates the file with the header, the version line, and the value.
    remove(CONFIG_PATH);
    char text[FILE_TEXT_SIZE];
    check(settings_save_config_line("grass_density", "50"), "save line", 0);
    read_config_text(text, sizeof text);
    check(text[0] == '#', "save line header", 0);
    check(count_text(text, "settings_version = 1") == 1, "save line version", 0);
    check(count_text(text, "grass_density = 50") == 1, "save line value", 0);

    // A second save of the same setting replaces its line and adds no second version line.
    check(settings_save_config_line("grass_density", "60"), "save line", 1);
    read_config_text(text, sizeof text);
    check(count_text(text, "grass_density") == 1 && count_text(text, "= 60") == 1,
          "save line replaces", 0);
    check(count_text(text, "settings_version") == 1, "save line version once", 0);

    // The version line is not a setting. Only the `grass_density` value reaches the Mod options
    // page.
    ModConfig config = {.is_grass_on = true};
    noted_value_count = 0;
    settings_read_file(&config);
    check(config.grass_density_percent == 60 && noted_value_count == 1, "read file", 0);

    // A newer version is only logged, and the comment after "false" is cut off. The line without
    // '=' is skipped, and the density above the upper limit (200) keeps the value 60. Only the
    // `grass` value reaches the Mod options page.
    write_config_text("# comment\nsettings_version = 2\ngrass = false # off\nbad line\n"
                      "grass_density = 999\n");
    config = (ModConfig){.is_grass_on = true, .grass_density_percent = 60};
    noted_value_count = 0;
    settings_read_file(&config);
    check(!config.is_grass_on && config.grass_density_percent == 60, "read file", 1);
    check(noted_value_count == 1, "read file notes", 1);

    // A newer version is logged. The file holds only the version line; otherwise, the log line of
    // a later rejected value would replace the version message.
    write_config_text("settings_version = 2\n");
    settings_read_file(&config);
    check(strstr(last_log_line, "newer") != NULL, "read file version log", 0);
    remove(CONFIG_PATH);
}


// `main` runs each test and returns `EXIT_FAILURE` when a check failed.
int main(void) {
    test_defaults();
    test_on_off();
    test_choice();
    test_whole();
    test_float();
    test_scale();
    test_resolution();
    test_unknown_name();
    test_settings_file();
    return report_checks("test_config");
}
