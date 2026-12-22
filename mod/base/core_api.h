// This header defines the interface between the loader (wsock32.dll) and the core
// (gcsd_core.dll). The loader is not unloaded while the game runs, and mod/loader/reload.cpp
// loads the core again whenever its file changes. The loader passes a `CoreHost_` to the core's
// `start_core` export, which returns a `CoreApi_`, and the game hooks of the loader call the
// functions in that `CoreApi_`.
//
// Both structs start with `apiVersion`, set to `api::layoutVersion`. The core refuses a
// `CoreHost_` of another version, and the loader refuses a `CoreApi_` of another version: with
// another field layout, each side would call wrong addresses through the other's struct. A change
// to either struct needs a new `api::layoutVersion`, and the loader and the core of a release ship
// together. Only the core can be replaced while the game runs, so that a running loader can be
// older than the core that it loads, and refuses that core when the versions differ.
#pragma once

#include <cstdint>

namespace api {

// Name of the `StartCoreFunction` the core exports.
constexpr const char *startExportName = "start_core";
constexpr int layoutVersion = 1;        // version of the `CoreHost_` and `CoreApi_` layouts
// The loader and the core read their settings from this file in the gc.exe folder.
constexpr const char *configFileName = "gcsd_settings.ini";
// Settings read by the loader: the gc.exe build check and the core with runtime checks
constexpr const char *buildCheckSettingName = "exe_check";
constexpr const char *debugModeSettingName = "debug_mode";

// Hooks the game function at `address` with a jump to `hook` over its first `stolenLength` bytes:
// 5 to 16, whole instructions, no relative jump or call. Returns its trampoline, or `nullptr`.
using InstallHookFunction = void *(*)(uintptr_t address, int stolenLength, const void *hook);

// The services that the loader gives to the core. They are valid while the core is loaded.
struct CoreHost_ {
    int apiVersion;                                // `api::layoutVersion` of the loader
    void (*writeLogLine)(const char *line);        // Appends one line to gcsd.log.
    // The folder of gc.exe, ending with a backslash, or an empty string when it is unknown.
    const char *gameFolderPath;
    // Installs a hook like `InstallHookFunction`. The loader records it and removes it before
    // it unloads the core; otherwise the game would jump into the freed core code.
    InstallHookFunction installGameHook;
};

// Functions that the game hooks of the loader (mod/loader/hooks.cpp) call while a core is loaded.
struct CoreApi_ {
    int apiVersion;        // `api::layoutVersion` of the core
    // Called before the game updates a squad (`Squad::Update`).
    void (*noteSquadUpdate)(void *squad);
    // Called after the game gives a mover a new route (`SetMove`), with the squad it belongs to.
    void (*noteRoute)(void *squad, const void *routeList);
    // Called in place of each game mover tick. Returns true when the core moved the mover;
    // otherwise, the game's own tick runs.
    bool (*tickFormationMover)(void *mover);
    // Called after the game loads a map grid. The loader also calls it right after each core
    // load when a map was loaded before.
    void (*noteMapLoaded)(const char *mapName);
    // Called before the game destroys a squad.
    void (*noteSquadDestroyed)(void *squad);
    // Called once per frame, before the game updates the frame. `context` is the argument of
    // the game's frame update, and the core passes it on to its drawing functions.
    void (*noteFrameStart)(void *context);
    // Called before the loader unloads the core. It must stop the core's threads and release
    // its resources; otherwise, a core thread could run code that is no longer loaded.
    void (*stopCore)();
    // Returns the heap that holds all core allocations, or `nullptr` when the core never
    // allocated. The loader destroys this heap after it unloads the core, and the heap destruction
    // also frees leaked blocks.
    void *(*getCoreHeap)();
    // Called after the game computes one target position per squad of a group order
    // (`CalculateSquadFormationPoints`).
    void (*noteGroupPositions)(void *gameInterface);
};

// `StartCoreFunction` is the type of the core's `start_core` export, which installs the core's
// hooks through `Host`, valid while the core is loaded, and returns the core's functions.
using StartCoreFunction = const CoreApi_ *(*)(const CoreHost_ *Host);

}

namespace mod {

// `mod::installTypedHook` installs `hook` and returns the trampoline typed as `hook`, or
// `nullptr`. A hook whose signature differs from the original function then fails to compile.
template <auto hook>
decltype(hook) installTypedHook(api::InstallHookFunction installGameHook,
                                uintptr_t address,
                                int stolenLength) {

    // `hook` is the template argument because clang mangles thiscall and cdecl types alike.
    void *trampoline =
        installGameHook(address, stolenLength, reinterpret_cast<const void *>(hook));
    auto typedTrampoline = reinterpret_cast<decltype(hook)>(trampoline);
    return typedTrampoline;
}

}
