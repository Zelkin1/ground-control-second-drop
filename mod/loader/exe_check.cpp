// This file checks at start-up that gc.exe is the build that the mod addresses come from. The
// addresses in mod/game/gc_*.h hold only for gc.exe 1.0.1.1; in another build, a hook could
// patch code at the wrong place and crash the game. The `exe_check` setting is off by default,
// and the loader then only logs a mismatch and installs its hooks anyway. With it on, the loader
// installs no hooks, and the game runs without the mod. The check runs once, when the loader
// starts, and a changed setting takes effect at the next game start. The file also reads the
// on-off settings of the loader from the settings file, as no core has read them yet.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <tuple>
#include <windows.h>

#include "mod.h"
#include "text.h"
#include "loader.h"
#include "gc_application.h"

using namespace std;

namespace {

constexpr int settingLineBytes = 256;        // bytes per settings line; `fgets` splits longer ones


// `readExeTimestamp` returns the `TimeDateStamp` of the PE file header of the running gc.exe,
// in the NT headers, which start at the image offset stored in `e_lfanew` of the DOS header.
uint32_t readExeTimestamp() {
    auto image = reinterpret_cast<const uint8_t *>(GetModuleHandleA(nullptr));
    auto DosHeader = reinterpret_cast<const IMAGE_DOS_HEADER *>(image);
    auto NtHeaders = reinterpret_cast<const IMAGE_NT_HEADERS *>(&image[DosHeader->e_lfanew]);
    return NtHeaders->FileHeader.TimeDateStamp;
}

}        // --------------------- END namespace ---------------------


// `loader::isSettingOn` tells whether the line of the setting `name` in the settings file at
// `settingsPath` says `true`. A missing file or line counts as `false`.
bool loader::isSettingOn(const char *settingsPath, const char *name) {
    unique_ptr<FILE, decltype(&fclose)> SettingsFile(fopen(settingsPath, "r"), &fclose);
    if (!SettingsFile)
        return false;

    // When the setting appears more than once, its last line counts.
    bool isOn = false;
    char line[settingLineBytes];
    while (fgets(line, sizeof line, SettingsFile.get())) {
        optional<tuple<const char *, const char *>> settingLine = splitSettingLine(line);
        if (!settingLine)
            continue;
        auto [lineName, lineValue] = *settingLine;
        if (strcmp(lineName, name) == 0)
            isOn = (strcmp(lineValue, "true") == 0);
    }
    return isOn;
}


// `loader::checkGameBuild` identifies the gc.exe build by its PE timestamp, and reads the
// settings file only for a build whose timestamp differs from `gc::exeTimestamp`.
bool loader::checkGameBuild(const char *gameFolder) {
    uint32_t timestamp = readExeTimestamp();
    if (timestamp == gc::exeTimestamp)
        return true;

    // A cut path names another file, whose missing `exe_check` line would let the hooks in.
    char settingsPath[MAX_PATH];
    int pathLength =
        snprintf(settingsPath, sizeof settingsPath, "%s%s", gameFolder, api::configFileName);
    if (pathLength >= MAX_PATH) {
        mod::writeLog("loader: gc.exe build 0x%08x differs from the build of the mod, and the "
                      "settings path is too long: no hooks, the game runs without the mod",
                      timestamp);
        return false;
    }
    bool isBuildCheckOn = loader::isSettingOn(settingsPath, api::buildCheckSettingName);
    mod::writeLog("loader: gc.exe build 0x%08x differs from the build of the mod (0x%08x): %s",
                  timestamp, gc::exeTimestamp,
                  isBuildCheckOn ? "no hooks, the game runs without the mod"
                                 : "the mod starts anyway, since exe_check is off");
    bool isInstallAllowed = !isBuildCheckOn;
    return isInstallAllowed;
}
