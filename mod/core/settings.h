// This header exposes the mod settings to the rest of the mod: the `ModConfig_` values, the
// settings table (mod/main/settings.cpp), and the functions that read and write gcsd_settings.ini
// (config.cpp). Each table row gives the name, value type, default, and value range of a setting,
// and the page and labels of its control in the game options. The options pages
// (mod_options.cpp) and the generator of docs/SWITCHES.md
// (tools/mod/write_switches_doc.cpp) also read the table.
#pragma once

#include <cstdint>

namespace settings {

// Value ranges of the grass, dropship downwash, and music pause settings.
constexpr int grassDistanceMinM = 100;
constexpr int grassDistanceMaxM = 1500;
constexpr int grassWindMinPercent = 0;
constexpr int grassWindMaxPercent = 200;
constexpr int grassSizeMinPercent = 50;
constexpr int grassSizeMaxPercent = 200;
constexpr int grassDensityMinPercent = 0;
constexpr int grassDensityMaxPercent = 200;
constexpr int grassSparsityMinPercent = 0;
constexpr int grassSparsityMaxPercent = 100;
constexpr int grassGustSheenMinPercent = 0;
constexpr int grassGustSheenMaxPercent = 300;
constexpr int grassBrightnessMinPercent = 50;
constexpr int grassBrightnessMaxPercent = 200;
constexpr int grassEdgeSoftnessMinPercent = 0;
constexpr int grassEdgeSoftnessMaxPercent = 100;
constexpr int dropshipDownwashMinPercent = 0;
constexpr int dropshipDownwashMaxPercent = 200;
constexpr int musicLoopPauseMaxSec = 60;
// Grass mipmap bias range, in mipmap levels; positive values blur the tufts.
constexpr float grassMipBiasMin = -1.0f;
constexpr float grassMipBiasMax = 3.0f;
// Largest `rowCount`, for arrays sized at compile time; settings.cpp checks it.
constexpr int maxRows = 128;

// Mod settings, which `settings::load` sets from the table defaults and gcsd_settings.ini.
struct ModConfig_ {
    // Input and camera
    int reverseKeyCode = {};              // virtual key (alt, ctrl or shift) for backward moves
    bool isCameraZoomRangeOn = {};        // zoom heights limited to 15 to 130 m
    // Screen and interface
    bool isBorderlessOn = {};        // full screen at the desktop size, in a borderless window
    float interfaceScaleFactor = {};        // at least 1; 0: the interface is not scaled
    float menuScaleFactor = {};             // for menus; at least 1; 0: `interfaceScaleFactor`
    int savedResolutionWidth = {};          // screen size of the "resolution" line; 0: none
    int savedResolutionHeight = {};
    // Grass
    bool isGrassOn = {};                    // grass blades on the ground near the camera
    int grassDensityPercent = {};           // tuft count, in percent of the default count
    int grassDistanceM = {};                // flat distance from the camera where the grass ends
    int grassSizePercent = {};              // tuft height, in percent of the default height
    int grassBrightnessPercent = {};        // tuft brightness, in percent of the default
    int grassWindPercent = {};             // wind strength on the tufts, in percent of the default
    int grassGustSheenPercent = {};        // tuft brightening in gusts on seen ground, in percent
    int grassGustSheenFogPercent = {};        // the same on ground that the fog of war hides
    int grassSparsityPercent = {};            // percent of bare ground, in patches about 15 m wide
    bool isGrassTrampleOn = {};          // vehicles and hovercraft bend the grass they drive over
    bool isGrassSoftEdgesOn = {};        // tuft outlines blend into the scene, not a hard cut
    int grassEdgeSoftnessPercent = {};        // strength of the soft tuft edges; 0: same as a
                                              // hard cut
    bool isGrassTrilinearOn = {};             // tuft texture filtered between mipmap levels
    float grassMipBias = {};        // mipmap level bias of the tufts, under trilinear filtering
    // Fog of war and terrain
    bool isFogOfWarOn = {};                  // ground hidden until the player's units have seen it
    bool isExploredGroundGray = {};          // hidden explored ground darkened; off: shown as seen
    bool isUnexploredGroundGray = {};        // unexplored ground shown as hidden, not black
    bool isTerrainRendererOn = {};           // terrain drawn by the mod, one draw per tile texture
    bool areGameWeedsHidden = {};            // weed props of the mission maps left out at map load
    // Gameplay and dropships
    bool isSquadBoardingOn = {};             // a whole squad boards an APC with its first member
    bool isBoardingActiveTestOn = {};        // squad boarding skips units marked inactive
    bool isHitSlowdownDisabled = {};         // damage does not slow units
    bool areCalledDropshipsOn = {};          // dropship call, and reinforcement and heal near
                                             // called dropships
    bool isDropshipCallExploredOnly = {};        // dropships called only onto explored ground
    int dropshipDownwashPercent = {};            // outward push on the grass around landing and
                                                 // departing dropships; 0: none
    // Music and sound
    bool isMusicLoopOn = {};           // loading music played on in missions (music_loop.cpp)
    int musicLoopPauseSec = {};        // silence before the looped music restarts; 0: none
    float aiVoiceVolume = {};          // 0 to 1, for the computer's voice announcements
    // Logs and checks
    bool isLogOn = {};               // false: `mod::writeLog` writes nothing; no table row sets it
    bool isProfilerOn = {};          // frame time log (profiler.cpp)
    bool isBuildCheckOn = {};        // no hooks for other gc.exe builds; the loader reads its line
                                     // of gcsd_settings.ini itself (exe_check.cpp)
    bool isDebugModeOn = {};         // core with runtime checks loaded; read by the loader too
};

// Value type of a setting, for `settings::applyValue` and the control on the options page.
enum class SettingValueKind {
    HEADING,           // section title on the options page, without a value
    ON_OFF,            // "true" or "false"; a check box
    CHOICE,            // one of `choices`; a choice row
    WHOLE,             // whole number from `minValue` to `maxValue`; a slider
    FLOAT,             // number from `minValue` to `maxValue`; a slider
    SCALE,             // interface scale factor of at least 1, or "off"
    RESOLUTION,        // saved screen size such as "1920x1080", or "off"
};

// Options page that shows the control of a setting.
enum class OptionsPage {
    MOD,          // the "second drop" page
    VIDEO,        // the Video page, below the screen sizes (resolution.cpp)
    OFF,          // no control; set only by a line of gcsd_settings.ini
};

// Moment when a value changed on the options page takes effect (mod/main/README.md).
enum class ApplyTime {
    MISSION_START,        // at the next map load (`options::applyPendingValues`)
    ACCEPT,               // when the player clicks Accept
};

// One value of a `SettingValueKind::CHOICE` setting.
struct SettingChoice_ {
    const char *value;        // text of the value in gcsd_settings.ini
    const char *englishLabel;
    const char *frenchLabel;
    int number;        // number stored in the `ModConfig_` field, such as a key
};

// One row of the settings table. Fields that a row does not need are 0 or `nullptr`.
struct Setting_ {
    SettingValueKind kind = SettingValueKind::HEADING;
    OptionsPage page = OptionsPage::MOD;
    const char *name = nullptr;        // name in gcsd_settings.ini; `nullptr` for a heading
    int fieldOffset = 0;               // byte offset of the `ModConfig_` field that the row sets
    bool *switchSlot = nullptr;        // pathfinding switch set instead of a `ModConfig_` field
    // Value text applied at each core load; with `nullptr`, the current value is not changed.
    const char *defaultValue = nullptr;
    float minValue =
        0;        // range of `SettingValueKind::WHOLE` and `SettingValueKind::FLOAT` values
    float maxValue = 0;
    const SettingChoice_ *choices =
        nullptr;        // values of a `SettingValueKind::CHOICE` setting
    int choiceCount = 0;
    ApplyTime applyTime = ApplyTime::MISSION_START;
    // Control label on the options page, per game language.
    const char *englishLabel = nullptr;
    const char *frenchLabel = nullptr;
    const char *unitText = nullptr;        // text after the slider number, such as " %"
    // Section of docs/SWITCHES.md; `nullptr` leaves the setting out.
    const char *docSection = nullptr;
    const char *help = nullptr;             // "What it does" text of docs/SWITCHES.md, in Markdown
    const char *codeFiles = nullptr;        // "Code" text of docs/SWITCHES.md
};

// The settings table, in the order of the controls on the options page, with section headings.
extern const Setting_ rows[];
extern const int rowCount;

// `settings::getField` returns the address of the `ModConfig_` field that the table row `Row` sets
// in `Config`. The row gives the field by its `offsetof` byte offset.
inline void *getField(const Setting_ &Row, ModConfig_ &Config) {
    auto configBytes = reinterpret_cast<std::uint8_t *>(&Config);
    void *field = &configBytes[Row.fieldOffset];
    return field;
}

// `settings::getConfig` returns the settings in use. A hook calls it at each of its runs, so that
// a change in the options needs no game restart. Before `settings::load`, only the log is on.
const ModConfig_ &getConfig();

// `settings::findIndex` returns the table index of the setting `name`, or -1 for an
// unknown name.
int findIndex(const char *name);

// `settings::findDefaultNumber` returns the default of the setting `name` as a number, or
// 0 for an unknown name. The setting must have a default.
float findDefaultNumber(const char *name);

// `settings::load` applies each table default without log lines, then each "name = value" line of
// gcsd_settings.ini, and passes the row index and value of each line it applied to `noteValue`.
void load(void (*noteValue)(int index, const char *value));

// `settings::applyValue` sets the setting or switch of the table row `Row` to `value`. It logs and
// returns false for an unusable value; only a scale or resolution setting is then turned off.
[[nodiscard]] bool applyValue(const Setting_ &Row, const char *value);

// `settings::saveLine` writes "`name` = `value`" into gcsd_settings.ini over each line that sets
// `name`, or at the end. On a failed write, it logs and returns false, with the file unchanged.
[[nodiscard]] bool saveLine(const char *name, const char *value);

// `settings::saveNumberLine` saves `value` with two decimals as the line of `name`, through
// `settings::saveLine`, and returns its result.
[[nodiscard]] bool saveNumberLine(const char *name, float value);

}
