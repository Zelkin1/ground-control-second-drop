// The core reads gcsd_settings.ini, the settings file in the game folder, at each of its loads,
// and rewrites lines of the file for the game options: each changed setting of the "second
// drop" tab (mod_options.cpp), the "resolution" line when the video menu applies a modern size,
// the "ui_scale" and "menu_scale" lines when the player applies an interface scale slider
// (ui_scale.cpp), and the "ai_voice_volume" line when the player accepts the options with the AI
// voice slider moved. Each line is "name = value", and text after '#' is a comment. While the
// file is missing, the default settings are used.
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <windows.h>

#include "mod.h"
#include "core_api.h"
#include "text.h"
#include "settings.h"

using namespace std;

namespace {

// Name suffix of the copy that replaces the settings file once fully written.
constexpr const char *newFileSuffix = ".new";
// First line of each settings file that the core creates.
constexpr const char *configHeader =
    "# Settings of Ground Control: Second Drop. The game options menu writes this file.\n";
constexpr int lineSize = 256;              // `fgets` reads longer lines in several pieces
constexpr int choiceListSize = 128;        // log text that lists the values of a choice setting
constexpr int numberTextSize = 16;         // text of a saved number, such as a scale or a volume
// Format version of the settings file, for later conversions; a file without one is version 1.
constexpr int settingsVersion = 1;
// Name in the version line.
constexpr const char *versionLineName = "settings_version";

// Mod settings: only the log is on until `settings::load` reads them, also in a reloaded core.
constinit settings::ModConfig_ Config = {
    .isLogOn = true,
};


// `applyResolution` stores the screen size of a "resolution" value such as "1920x1080", or no
// size for any other value, which it logs and rejects unless it is "off".
[[nodiscard]] bool applyResolution(const char *value, settings::ModConfig_ &Config) {
    // A size is two whole numbers joined by 'x', with no text after the height.
    char *end;
    errno = 0;
    int width = strtol(value, &end, 10);
    bool isSize = end != value && *end == 'x';
    int height = 0;
    if (isSize) {
        const char *heightText = &end[1];
        height = strtol(heightText, &end, 10);
        isSize = end != heightText && *end == '\0';
    }

    // For a number out of range, `strtol` returns its largest value and sets `ERANGE`.
    isSize = isSize && errno != ERANGE;
    Config.savedResolutionWidth = 0;
    Config.savedResolutionHeight = 0;
    if (isSize && width > 0 && height > 0) {
        Config.savedResolutionWidth = width;
        Config.savedResolutionHeight = height;
        return true;
    }
    if (strcmp(value, "off") == 0)
        return true;
    mod::writeLog("settings: %s: resolution '%s' is not off or a size such as 1920x1080",
                  api::configFileName, value);
    return false;
}


// `applyScaleFactor` stores the factor of the scale setting `name` when it is at least 1, and
// turns the scale off for other values, which it logs and rejects unless they are "off".
[[nodiscard]] bool applyScaleFactor(const char *name, const char *value, float &factor) {
    optional<float> number = readNumber(value);
    factor = 0;
    if (number && *number >= 1) {
        factor = *number;
        mod::writeLog("settings: %s %.2f", name, *number);
        return true;
    }
    if (strcmp(value, "off") == 0)
        return true;
    mod::writeLog("settings: %s: %s '%s' is not off or a number of at least 1, such as 1.5",
                  api::configFileName, name, value);
    return false;
}


// `applyOnOff` sets the flag of `Row` from "true" or "false". For any other value, it logs a
// line and returns false, and the flag is not changed.
[[nodiscard]] bool applyOnOff(const settings::Setting_ &Row,
                              const char *value,
                              settings::ModConfig_ &Config) {

    bool isOn = (strcmp(value, "true") == 0);
    bool isOnOrOff = isOn || (strcmp(value, "false") == 0);
    if (!isOnOrOff) {
        mod::writeLog("settings: %s: %s '%s' is not true or false", api::configFileName, Row.name,
                      value);
        return false;
    }

    // A switch is a flag of pathfinding.h outside `ModConfig_`, logged with the word "switch".
    if (Row.switchSlot) {
        *Row.switchSlot = isOn;
        mod::writeLog("settings: switch %s %s", Row.name, value);
        return true;
    }
    // Any other on/off setting is a `bool` field of `ModConfig_`.
    auto flagField = static_cast<bool *>(settings::getField(Row, Config));
    *flagField = isOn;
    mod::writeLog("settings: %s %s", Row.name, value);
    return true;
}


// `applyChoice` stores the number of the choice of `Row` named `value`, such as `VK_SHIFT` for
// "shift". For an unknown value, it logs the valid ones and returns false, with no change.
[[nodiscard]] bool applyChoice(const settings::Setting_ &Row,
                               const char *value,
                               settings::ModConfig_ &Config) {

    for (int i = 0; i < Row.choiceCount; i++) {
        if (strcmp(Row.choices[i].value, value) != 0)
            continue;
        auto numberField = static_cast<int *>(settings::getField(Row, Config));
        *numberField = Row.choices[i].number;
        mod::writeLog("settings: %s %s", Row.name, value);
        return true;
    }
    // The log line lists the valid values, such as "alt, ctrl or shift"; a longer list is cut off.
    char list[choiceListSize];
    int length = 0;
    list[0] = '\0';
    for (int i = 0; i < Row.choiceCount; i++) {
        const char *separator = ", ";
        if (i == 0)
            separator = "";
        else if (i == Row.choiceCount - 1)
            separator = " or ";
        int space = choiceListSize - length;
        int writtenLength = snprintf(&list[length], static_cast<size_t>(space), "%s%s", separator,
                                     Row.choices[i].value);
        if (writtenLength < 0 || writtenLength >= space)
            break;
        length += writtenLength;
    }
    mod::writeLog("settings: %s: %s '%s' is not %s", api::configFileName, Row.name, value, list);
    return false;
}


// `applyWholeNumber` sets the `int` field of `Row` from a whole number within its limits. For
// any other value, it logs a line and returns false, and the field is not changed.
[[nodiscard]] bool applyWholeNumber(const settings::Setting_ &Row,
                                    const char *value,
                                    settings::ModConfig_ &Config) {

    optional<int> number = readWholeNumber(value);

    // The table stores the limits of all number settings as floats.
    int minValue = static_cast<int>(Row.minValue);
    int maxValue = static_cast<int>(Row.maxValue);
    if (number && *number >= minValue && *number <= maxValue) {
        auto numberField = static_cast<int *>(settings::getField(Row, Config));
        *numberField = *number;
        mod::writeLog("settings: %s %d", Row.name, *number);
        return true;
    }
    mod::writeLog("settings: %s: %s '%s' is not a whole number from %d to %d", api::configFileName,
                  Row.name, value, minValue, maxValue);
    return false;
}


// `applyFloat` sets the `float` field of `Row` from a number within its limits. For any other
// value, it logs a line and returns false, and the field is not changed.
[[nodiscard]] bool applyFloat(const settings::Setting_ &Row,
                              const char *value,
                              settings::ModConfig_ &Config) {

    optional<float> number = readNumber(value);
    if (number && *number >= Row.minValue && *number <= Row.maxValue) {
        auto numberField = static_cast<float *>(settings::getField(Row, Config));
        *numberField = *number;
        mod::writeLog("settings: %s %.2f", Row.name, *number);
        return true;
    }
    mod::writeLog("settings: %s: %s '%s' is not a number from %.0f to %.0f", api::configFileName,
                  Row.name, value, Row.minValue, Row.maxValue);
    return false;
}


// `replaceConfigFile` closes `NewFile` and moves it from `newPath` over `path`. When a write or
// the move fails, it deletes the new file and returns false.
[[nodiscard]] bool replaceConfigFile(FILE *NewFile, const char *newPath, const char *path) {
    // `fclose` writes the buffered rest of the file, which can fail too.
    bool isWritten = ferror(NewFile) == 0;
    isWritten = fclose(NewFile) == 0 && isWritten;
    if (isWritten && (MoveFileExA(newPath, path, MOVEFILE_REPLACE_EXISTING) != 0))
        return true;
    DeleteFileA(newPath);
    return false;
}


// `checkSettingsVersion` logs a version line value that is not a whole number or is newer than
// `settingsVersion`; the known settings of a newer file are still read.
void checkSettingsVersion(const char *value) {
    optional<int> version = readWholeNumber(value);
    if (!version) {
        mod::writeLog("settings: %s: %s '%s' is not a whole number", api::configFileName,
                      versionLineName, value);
        return;
    }
    if (*version > settingsVersion) {
        mod::writeLog("settings: %s: version %d is newer than this mod (%d); its known settings "
                      "are read",
                      api::configFileName, *version, settingsVersion);
    }
}


// `applyDefaults` applies the default value of each named row of the settings table to
// `Config`, with the log off, so that the defaults add no log lines at each core load.
void applyDefaults(settings::ModConfig_ &Config) {
    // No table row writes `isLogOn`.
    bool isLogOn = Config.isLogOn;
    Config.isLogOn = false;
    for (int i = 0; i < settings::rowCount; i++) {
        // The defaults come from the table itself, so that a rejected one is a table error.
        const char *defaultValue = settings::rows[i].defaultValue;
        if (settings::rows[i].name && defaultValue)
            static_cast<void>(settings::applyValue(settings::rows[i], defaultValue));
    }
    Config.isLogOn = isLogOn;
}

}        // --------------------- END namespace ---------------------


// `settings::getConfig` gives the other files read access to `Config`, which only this file
// changes.
const settings::ModConfig_ &settings::getConfig() {
    return Config;
}


// `settings::findIndex` compares `name` with the name of each table row in turn. Heading
// rows have no name and never match.
int settings::findIndex(const char *name) {
    for (int i = 0; i < settings::rowCount; i++) {
        const char *rowName = settings::rows[i].name;
        if (rowName && (strcmp(rowName, name) == 0))
            return i;
    }
    return -1;
}


// `settings::findDefaultNumber` gives option sliders their reset value. It parses the
// default text of the setting `name` with `strtof`.
float settings::findDefaultNumber(const char *name) {
    int index = settings::findIndex(name);
    if (index < 0)
        return 0;
    float defaultNumber = strtof(settings::rows[index].defaultValue, nullptr);
    return defaultNumber;
}


// `settings::applyValue` reads `value` by the kind of the table row `Row` (settings.cpp).
// Returns false, after a log line, for a value that the row does not accept.
bool settings::applyValue(const settings::Setting_ &Row, const char *value) {
    bool isApplied = false;
    switch (Row.kind) {
    case settings::SettingValueKind::ON_OFF:
        isApplied = applyOnOff(Row, value, Config);
        break;
    case settings::SettingValueKind::CHOICE:
        isApplied = applyChoice(Row, value, Config);
        break;
    case settings::SettingValueKind::WHOLE:
        isApplied = applyWholeNumber(Row, value, Config);
        break;
    case settings::SettingValueKind::FLOAT:
        isApplied = applyFloat(Row, value, Config);
        break;
    case settings::SettingValueKind::SCALE: {
        auto factorField = static_cast<float *>(settings::getField(Row, Config));
        isApplied = applyScaleFactor(Row.name, value, *factorField);
        break;
    }
    case settings::SettingValueKind::RESOLUTION:
        isApplied = applyResolution(value, Config);
        break;

    // A heading has no name and no value.
    case settings::SettingValueKind::HEADING:
        break;
    }
    return isApplied;
}


// `settings::load` applies the table defaults to `Config`, then each line of gcsd_settings.ini.
// Without that file, the defaults are used.
void settings::load(void (*noteValue)(int index, const char *value)) {
    applyDefaults(Config);

    // A cut path would open another file or none, and the log would blame a missing file.
    char path[MAX_PATH];
    int length =
        snprintf(path, sizeof path, "%s%s", mod::getGameFolderPath(), api::configFileName);
    if (length >= MAX_PATH) {
        mod::writeLog("settings: %s not read: the game folder path is too long",
                      api::configFileName);
        return;
    }
    FILE *File = fopen(path, "r");
    if (!File) {
        mod::writeLog("settings: no %s: default settings", api::configFileName);
        return;
    }
    // Lines without '=' are comments or blank lines, which need no log line.
    char line[lineSize];
    bool isLineStart = true;        // the next text read by `fgets` starts a line
    while (fgets(line, sizeof line, File)) {
        // `fgets` cuts a line longer than `lineSize`, and only its first piece holds a setting.
        bool isPieceAtLineStart = isLineStart;
        isLineStart = string_view(line).ends_with('\n');
        if (!isPieceAtLineStart)
            continue;
        optional<tuple<const char *, const char *>> settingLine = splitSettingLine(line);
        if (!settingLine)
            continue;
        auto [lineName, lineValue] = *settingLine;

        // The version line has no settings table row.
        if (strcmp(lineName, versionLineName) == 0) {
            checkSettingsVersion(lineValue);
            continue;
        }
        int index = settings::findIndex(lineName);
        if (index < 0) {
            mod::writeLog("settings: %s: cannot use '%s = %s'", api::configFileName, lineName,
                          lineValue);
            continue;
        }
        if (settings::applyValue(settings::rows[index], lineValue))
            noteValue(index, lineValue);
    }
    fclose(File);
}


// `settings::saveLine` writes a copy, gcsd_settings.ini.new, with the line of `name` set,
// then replaces the file with it, so that a failed write cannot cut the file short.
bool settings::saveLine(const char *name, const char *value) {
    char configPath[MAX_PATH];
    char newPath[MAX_PATH];
    int configLength = snprintf(configPath, sizeof configPath, "%s%s", mod::getGameFolderPath(),
                                api::configFileName);
    int newLength = snprintf(newPath, sizeof newPath, "%s%s", configPath, newFileSuffix);

    // A cut copy path could equal the settings path, and opening it would empty the settings.
    if (configLength >= MAX_PATH || newLength >= MAX_PATH) {
        mod::writeLog("settings: %s %s not saved: the game folder path is too long", name, value);
        return false;
    }

    // Only a missing file is replaced by a new one: a locked file would lose its lines.
    unique_ptr<FILE, decltype(&fclose)> ConfigFile(fopen(configPath, "r"), &fclose);
    if (!ConfigFile && errno != ENOENT) {
        mod::writeLog("settings: %s %s not saved: cannot read %s", name, value,
                      api::configFileName);
        return false;
    }
    FILE *NewFile = fopen(newPath, "w");
    if (!NewFile) {
        mod::writeLog("settings: %s %s not saved: cannot write %s", name, value,
                      api::configFileName);
        return false;
    }
    if (!ConfigFile)
        fputs(configHeader, NewFile);
    char line[lineSize];
    bool isLineFound = false;
    bool isVersionFound = false;
    bool isLineStart = true;            // the next text read by `fgets` starts a line
    bool isLineReplaced = false;        // the text of the current line is dropped
    while (ConfigFile && fgets(line, sizeof line, ConfigFile.get())) {
        bool isPieceAtLineStart = isLineStart;
        isLineStart = string_view(line).ends_with('\n');

        // `fgets` cuts a line longer than `lineSize`, and only its first piece holds the name.
        if (!isPieceAtLineStart) {
            if (!isLineReplaced)
                fputs(line, NewFile);
            continue;
        }

        // `splitSettingLine` writes into its input, and `line` must be copied unchanged.
        char splitText[lineSize];
        snprintf(splitText, sizeof splitText, "%s", line);
        optional<tuple<const char *, const char *>> settingLine = splitSettingLine(splitText);

        // For a line without '=', an empty name is used, which matches no setting name.
        const char *lineName = settingLine ? get<0>(*settingLine) : "";
        bool isVersion = strcmp(lineName, versionLineName) == 0;
        isVersionFound = isVersionFound || isVersion;
        isLineReplaced = strcmp(lineName, name) == 0;
        isLineFound = isLineFound || isLineReplaced;
        if (isLineReplaced)
            fprintf(NewFile, "%s = %s\n", name, value);
        else
            fputs(line, NewFile);
    }

    // A read error would drop the lines after it from the new file.
    if (ConfigFile && ferror(ConfigFile.get()) != 0) {
        fclose(NewFile);
        DeleteFileA(newPath);
        mod::writeLog("settings: %s %s not saved: cannot read %s", name, value,
                      api::configFileName);
        return false;
    }

    // A final line without a line end, as after a hand edit, would join the added lines.
    bool isFinalLineOpen = !isLineStart && !isLineReplaced;
    if (isFinalLineOpen)
        fputc('\n', NewFile);

    // A file from an older mod has no version line, and a new file has none yet.
    if (!isVersionFound)
        fprintf(NewFile, "%s = %d\n", versionLineName, settingsVersion);
    if (!isLineFound)
        fprintf(NewFile, "%s = %s\n", name, value);

    // An open settings file cannot be replaced.
    ConfigFile.reset();
    if (!replaceConfigFile(NewFile, newPath, configPath)) {
        mod::writeLog("settings: %s %s not saved: cannot replace %s", name, value,
                      api::configFileName);
        return false;
    }
    mod::writeLog("settings: %s: %s = %s saved", api::configFileName, name, value);
    return true;
}


// `settings::saveNumberLine` formats `value` with two decimals, as the log lines of number
// settings show it, and saves it as the line of `name`.
bool settings::saveNumberLine(const char *name, float value) {
    char text[numberTextSize];
    snprintf(text, sizeof text, "%.2f", value);
    bool isSaved = settings::saveLine(name, text);
    return isSaved;
}
