// The loader loads the core (gcsd_core.dll), and loads it again whenever its file changes while
// the game runs. It runs a copy of the file from the temporary folder, so that the file in the
// game folder stays unlocked and a new build can replace it. Before each reload, the loader stops
// the running core, removes its hooks, and frees its memory. While the `debug_mode` setting is on,
// the loader loads gcsd_core_debug.dll instead: the same core built with runtime checks, which
// write each finding to gcsd.log (mod/core/debug_checks.cpp).
#include <algorithm>
#include <cstdio>
#include <optional>
#include <span>
#include <windows.h>

#include "mod.h"
#include "loader.h"

using namespace std;

namespace {

constexpr int maxCoreHooks = 128;                                       // 67 with every feature on
constexpr const char *coreFileName = "gcsd_core.dll";                   // in the game folder
constexpr const char *debugCoreFileName = "gcsd_core_debug.dll";        // in the game folder
// The copy of the core file in the temporary folder.
constexpr const char *loadedCoreFileName = "gcsd_core_loaded.dll";

// A hook that the core installed, with what `loader::removeHook()` needs to restore the game code.
struct CoreHook_ {
    uintptr_t address;        // hooked game function
    void *trampoline;         // runs the replaced instructions; `loader::removeHook()` frees it
    int stolenLength;         // bytes of game code replaced by the jump
};

// The loaded core, and the count of its hooks in `InstalledHooks`.
struct LoadedCore_ {
    int hookCount = 0;
    int loadCount = 0;                         // count of core loads, written to the log
    HMODULE module = nullptr;                  // also set for a stopped core kept in memory
    const api::CoreApi_ *api = nullptr;        // `nullptr` while no core is loaded
};

constinit api::CoreHost_ CoreHost = {};
constinit LoadedCore_ LoadedCore;
// The hooks of the loaded core, in installation order, up to `LoadedCore.hookCount`.
constinit CoreHook_ InstalledHooks[maxCoreHooks] = {};

constinit char CorePath[MAX_PATH] = {};
constinit char DebugCorePath[MAX_PATH] = {};
constinit char SettingsPath[MAX_PATH] = {};
constinit char LoadedCorePath[MAX_PATH] = {};
constinit bool IsChangePending = true;        // starts true: the first load needs no folder change
constinit bool IsDebugCoreChosen = false;        // `debug_mode` was on at the most recent read
// Write time of the chosen core file at the most recent load attempt, whether it worked or not.
constinit optional<FILETIME> TriedWriteTime;
// Write time of the settings file at the most recent read of `debug_mode`.
constinit optional<FILETIME> ReadSettingsWriteTime;
// Watch on file changes in the game folder, or `INVALID_HANDLE_VALUE` when it is not watched.
HANDLE FolderChangeNotification = INVALID_HANDLE_VALUE;


// `writeLogLine` appends `line` to gcsd.log as it is, for the core, which logs through
// `api::CoreHost_.writeLogLine`; `%` signs in `line` are not read as format codes.
void writeLogLine(const char *line) {
    mod::writeLog("%s", line);
}


// `installCoreHook` installs a hook for the core, like `loader::installHook()`, and records it for
// `removeCoreHooks()`. Beyond `maxCoreHooks` hooks, it logs the hook and installs nothing.
void *installCoreHook(uintptr_t address, int stolenLength, const void *hook) {
    if (LoadedCore.hookCount == maxCoreHooks) {
        mod::writeLog("loader: core hook at 0x%x refused: the core already has %d hooks",
                      static_cast<unsigned>(address), maxCoreHooks);
        return nullptr;
    }
    void *trampoline = loader::installHook(address, stolenLength, hook);
    if (!trampoline)
        return nullptr;

    InstalledHooks[LoadedCore.hookCount] = CoreHook_{
        .address = address,
        .trampoline = trampoline,
        .stolenLength = stolenLength,
    };
    LoadedCore.hookCount++;
    return trampoline;
}


// `removeCoreHooks` restores the game code under the first `hookCount` of `Hooks`, frees their
// trampolines, and sets `hookCount` to 0. Returns false when a hook could not be removed.
[[nodiscard]] bool removeCoreHooks(span<const CoreHook_, maxCoreHooks> Hooks, int &hookCount) {
    bool areAllRemoved = true;
    for (const CoreHook_ &Hook : Hooks.first(hookCount)) {
        if (loader::removeHook(Hook.address, Hook.trampoline, Hook.stolenLength))
            continue;
        mod::writeLog("loader: cannot remove the core hook at 0x%x",
                      static_cast<unsigned>(Hook.address));
        areAllRemoved = false;
    }
    hookCount = 0;
    return areAllRemoved;
}


// `readWriteTime` returns the most recent write time of the file at `path`, or no value. It does
// not open the file: an open at each folder change, mostly log writes, could block a build.
[[nodiscard]] optional<FILETIME> readWriteTime(const char *path) {
    WIN32_FILE_ATTRIBUTE_DATA Attributes;
    if (GetFileAttributesExA(path, GetFileExInfoStandard, &Attributes) == 0)
        return nullopt;

    return Attributes.ftLastWriteTime;
}


// `readCompleteWriteTime` returns the most recent write time of the file at `path`, or no value
// while another program, such as a build, has it open and could leave a partly written DLL.
[[nodiscard]] optional<FILETIME> readCompleteWriteTime(const char *path) {
    // Share mode 0 makes the open fail while another program has the file open.
    HANDLE file =
        CreateFileA(path, GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return nullopt;

    FILETIME WriteTime;
    bool isRead = GetFileTime(file, nullptr, nullptr, &WriteTime) != 0;
    CloseHandle(file);
    if (!isRead)
        return nullopt;

    return WriteTime;
}


// `unloadCore` stops the loaded `Core`, removes its `Hooks`, unloads its DLL, and destroys its
// heap. Destroying the heap frees all the core's memory, including blocks the core never freed.
void unloadCore(LoadedCore_ &Core, span<const CoreHook_, maxCoreHooks> Hooks) {
    if (!Core.api)
        return;

    // The heap is read before `FreeLibrary()`, which removes the functions of the core.
    HANDLE heap = Core.api->getCoreHeap();
    Core.api->stopCore();
    bool areHooksRemoved = removeCoreHooks(Hooks, Core.hookCount);
    Core.api = nullptr;

    // A remaining hook jumps into the core DLL, so that its locked copy blocks any later reload.
    if (!areHooksRemoved) {
        mod::writeLog("loader: core stopped but kept in memory: a hook stays in place");
        return;
    }
    // The heap outlives the DLL, whose C runtime can still free memory while it unloads.
    FreeLibrary(Core.module);
    if (heap)
        HeapDestroy(heap);
    Core.module = nullptr;
    mod::writeLog("loader: core unloaded");
}


// `loadCore` copies the core file `corePath` to `loadedPath`, loads the copy into `Core`,
// starts it with `Host`, and passes `mapName` to it; on failure, it logs why and loads no core.
void loadCore(const char *corePath,
              const char *loadedPath,
              const api::CoreHost_ &Host,
              LoadedCore_ &Core,
              span<const CoreHook_, maxCoreHooks> Hooks,
              const char *mapName) {

    // Overwriting the copy works because `unloadCore()` has already released it.
    if (CopyFileA(corePath, loadedPath, FALSE) == 0) {
        mod::writeLog("loader: cannot copy %s to %s (error %lu)", corePath, loadedPath,
                      GetLastError());
        return;
    }
    Core.module = LoadLibraryA(loadedPath);
    if (!Core.module) {
        mod::writeLog("loader: cannot load %s (error %lu)", loadedPath, GetLastError());
        return;
    }
    auto startCore = reinterpret_cast<api::StartCoreFunction>(
        GetProcAddress(Core.module, api::startExportName));
    if (!startCore) {
        mod::writeLog("loader: %s has no %s", corePath, api::startExportName);
        FreeLibrary(Core.module);
        Core.module = nullptr;
        return;
    }
    Core.loadCount++;
    mod::writeLog("loader: core load %d from %s", Core.loadCount, corePath);
    Core.api = startCore(&Host);

    // A core of another interface version returns `nullptr` or a `api::CoreApi_` of another
    // layout.
    if (!Core.api || Core.api->apiVersion != api::layoutVersion) {
        mod::writeLog("loader: %s refused: its interface version differs from the loader's (%d)",
                      corePath, api::layoutVersion);
        Core.api = nullptr;
        if (!removeCoreHooks(Hooks, Core.hookCount)) {
            mod::writeLog("loader: refused core kept in memory: a hook stays in place");
            return;
        }
        FreeLibrary(Core.module);
        Core.module = nullptr;
        return;
    }
    // A core loaded during a mission gets the current map here, not at the next map load.
    if (mapName[0] != '\0')
        Core.api->noteMapLoaded(mapName);
}

}        // --------------------- END namespace ---------------------


// `loader::prepareCoreReloads` sets up the core file paths, the services for the core, and the
// watch on the game folder, but loads no core; `loader::updateCore()` does.
void loader::prepareCoreReloads(const char *gameFolder) {
    // Without a temporary folder, the copy goes into the current folder.
    char temporaryFolder[MAX_PATH];
    int length = static_cast<int>(GetTempPathA(MAX_PATH, temporaryFolder));
    if (length == 0 || length >= MAX_PATH)
        temporaryFolder[0] = '\0';

    // A cut path names another file, which `loader::updateCore()` would not find, without a log.
    int pathLengths[] = {
        snprintf(CorePath, sizeof CorePath, "%s%s", gameFolder, coreFileName),
        snprintf(DebugCorePath, sizeof DebugCorePath, "%s%s", gameFolder, debugCoreFileName),
        snprintf(SettingsPath, sizeof SettingsPath, "%s%s", gameFolder, api::configFileName),
        snprintf(LoadedCorePath, sizeof LoadedCorePath, "%s%s", temporaryFolder,
                 loadedCoreFileName),
    };
    if (ranges::max(pathLengths) >= MAX_PATH)
        mod::writeLog("loader: the path of a core file or of the settings file was cut at %d "
                      "characters: the file may not be found",
                      MAX_PATH - 1);

    CoreHost = api::CoreHost_{
        .apiVersion = api::layoutVersion,
        .writeLogLine = writeLogLine,
        .gameFolderPath = gameFolder,
        .installGameHook = installCoreHook,
    };

    // Without a watch, the core still loads once, at the first `loader::updateCore()` call.
    DWORD filter = FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME;
    FolderChangeNotification = FindFirstChangeNotificationA(gameFolder, FALSE, filter);
    if (FolderChangeNotification == INVALID_HANDLE_VALUE)
        mod::writeLog(
            "loader: no change notification for the game folder (error %lu): no core reloads",
            GetLastError());
}


// `loader::getCore` returns the functions of the loaded core, or `nullptr` when no core is loaded.
// The game hooks then run only the game code.
const api::CoreApi_ *loader::getCore() {
    return LoadedCore.api;
}


// `loader::updateCore` reloads the core when its file is rewritten or `debug_mode` changes. It
// runs each frame on the thread of the core hooks, so that no core hook runs at the unload.
void loader::updateCore(const char *mapName) {
    bool hasFolderChanged = FolderChangeNotification != INVALID_HANDLE_VALUE &&
                            WaitForSingleObject(FolderChangeNotification, 0) == WAIT_OBJECT_0;
    if (hasFolderChanged) {
        FindNextChangeNotification(FolderChangeNotification);
        IsChangePending = true;
    }
    if (!IsChangePending)
        return;

    // Most folder changes are log writes; the settings file is opened only after its own change.
    optional<FILETIME> SettingsWriteTime = readWriteTime(SettingsPath);
    bool isSettingsRead = SettingsWriteTime && ReadSettingsWriteTime &&
                          CompareFileTime(&*SettingsWriteTime, &*ReadSettingsWriteTime) == 0;
    if (SettingsWriteTime && !isSettingsRead) {
        ReadSettingsWriteTime = SettingsWriteTime;
        bool isDebugModeOn = loader::isSettingOn(SettingsPath, api::debugModeSettingName);

        // `TriedWriteTime` was read from the other core file; an equal time would skip the load.
        if (isDebugModeOn != IsDebugCoreChosen) {
            IsDebugCoreChosen = isDebugModeOn;
            TriedWriteTime = nullopt;
            mod::writeLog("loader: %s chosen by the debug_mode setting",
                          isDebugModeOn ? debugCoreFileName : coreFileName);
        }
    }
    const char *corePath = IsDebugCoreChosen ? DebugCorePath : CorePath;

    optional<FILETIME> WriteTime = readWriteTime(corePath);
    bool isTried =
        WriteTime && TriedWriteTime && CompareFileTime(&*WriteTime, &*TriedWriteTime) == 0;
    if (!WriteTime || isTried) {
        IsChangePending = false;
        return;
    }
    // While a build still writes the file, the change is left pending for the next frame.
    optional<FILETIME> CompleteWriteTime = readCompleteWriteTime(corePath);
    if (!CompleteWriteTime)
        return;

    IsChangePending = false;

    // The write time of the open file is checked too (TODO: confirm when it matters).
    bool isCompleteTried =
        TriedWriteTime && CompareFileTime(&*CompleteWriteTime, &*TriedWriteTime) == 0;
    if (isCompleteTried)
        return;

    // Recorded before the load, so that a file that fails to load is not tried at each change.
    TriedWriteTime = CompleteWriteTime;
    unloadCore(LoadedCore, InstalledHooks);
    loadCore(corePath, LoadedCorePath, CoreHost, LoadedCore, InstalledHooks, mapName);
}
