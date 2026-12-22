// This header declares the functions shared by the loader files (wsock32.dll, mod/loader/).
#pragma once

#include <cstdint>

#include "core_api.h"

namespace mod {

// `mod::start` opens the log and, unless `loader::checkGameBuild` rejects the gc.exe build,
// prepares core reloads and installs the loader hooks. `DllMain` of wsock32.dll calls it once.
void start();

}

namespace loader {

// `loader::installHook` redirects `address` to `hook` and returns a trampoline to the original,
// or `nullptr`. `stolenLength` (5 to 16 bytes): whole instructions, no relative jump or call.
[[nodiscard]] void *installHook(uintptr_t address, int stolenLength, const void *hook);

// `loader::removeHook` puts back the bytes that `loader::installHook` overwrote and frees
// `trampoline`, or returns false and frees nothing when the code memory cannot be made writable.
[[nodiscard]] bool removeHook(uintptr_t address, void *trampoline, int stolenLength);

// `loader::installGameHooks` installs the loader hooks that forward game events to the core. It
// stops at the first hook that fails, and logs it; the hooks after it are not installed.
void installGameHooks();

// `loader::prepareCoreReloads` sets the paths of the core DLL and its loaded copy, and watches
// `gameFolder` (the gc.exe folder, ending in `\`) for changes; the cores store a pointer to it.
void prepareCoreReloads(const char *gameFolder);

// `loader::updateCore`, called on the thread of the core hooks, loads the core at its first call,
// after each change of its file, and after a change of the `debug_mode` setting, which picks the
// core with runtime checks. It passes `mapName`, the most recent map or "", to the core.
void updateCore(const char *mapName);

// `loader::getCore` returns the functions of the loaded core, or `nullptr` while no core is
// loaded.
const api::CoreApi_ *getCore();

// `loader::checkGameBuild` logs a gc.exe build other than the mod's, and returns false for one
// only while `exe_check` is `true` in gcsd_settings.ini of `gameFolder` (ending in `\`).
[[nodiscard]] bool checkGameBuild(const char *gameFolder);

// `loader::isSettingOn` tells whether the settings file at `settingsPath` sets the on-off
// setting `name` to `true`, for the settings that the loader reads before or without a core.
[[nodiscard]] bool isSettingOn(const char *settingsPath, const char *name);

}
