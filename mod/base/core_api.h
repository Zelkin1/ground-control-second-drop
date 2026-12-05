// This header defines the interface between the loader (wsock32.dll) and the core
// (gcsd_core.dll). The loader stays loaded while the game runs, and mod/loader/reload.c loads
// the core again whenever its file changes. The loader passes a `CoreHost` to the core's
// `start_core` export and gets back a `CoreApi`. The loader's game hooks then call the
// functions in this `CoreApi`.
//
// Both structs start with `api_version`, set to `CORE_API_VERSION`. The core refuses a
// `CoreHost` of another version, and the loader refuses a `CoreApi` of another version: with
// another field layout, each side would call wrong addresses through the other's struct. A change
// to either struct therefore needs a new `CORE_API_VERSION`, and the loader and the core of a
// release ship together. A running loader can be older than the core it loads, since only the
// core can be replaced while the game runs; it then refuses a core of another version.
#ifndef CORE_API_H
#define CORE_API_H

#include <stdbool.h>
#include <stdint.h>

#define CORE_START_EXPORT "start_core"        // Name of the `StartCoreFunction` the core exports.
#define CORE_API_VERSION 1                    // version of the `CoreHost` and `CoreApi` layouts
// The loader and the core read their settings from this file in the gc.exe folder.
#define CONFIG_FILE_NAME "gcsd_settings.ini"

// Replaces the first `stolen_length` bytes of the game function at `address` with a jump to
// `hook`. `stolen_length` must cover whole instructions, from 5 to 16 bytes (see
// mod/loader/patch.c). Returns a trampoline that runs the original function, or NULL on failure.
typedef void *(*InstallHookFunction)(uintptr_t address, int stolen_length, const void *hook);

// The services that the loader gives to the core. They stay valid while the core is loaded.
typedef struct {
    int api_version;                                 // `CORE_API_VERSION` of the loader
    void (*write_log_line)(const char *line);        // Appends one line to gcsd.log.

    // The folder of gc.exe, ending with a backslash, or an empty string when it is unknown.
    const char *game_folder_path;

    // Installs a hook like `InstallHookFunction`. The loader records it and removes it before
    // it unloads the core; otherwise the game would jump into the freed core code.
    InstallHookFunction install_hook;
} CoreHost;

// The functions that the loader calls from its game hooks (mod/loader/hooks.c) while a core is
// loaded.
typedef struct {
    int api_version;        // `CORE_API_VERSION` of the core

    // Called before the game updates a squad (`Squad::Update`).
    void (*note_squad_update)(void *squad_object);

    // Called after the game gives a mover a new route (`SetMove`), with the squad it belongs to.
    void (*note_route)(void *squad_object, const void *route_list);

    // Called in place of each game mover tick. Returns true when the core moved the mover;
    // otherwise, the game's own tick runs.
    bool (*tick_formation_mover)(void *mover);

    // Called after the game loads a map grid. The loader also calls it right after each core
    // load when a map was loaded before.
    void (*note_map_loaded)(const char *map_name);

    // Called before the game destroys a squad.
    void (*note_squad_destroyed)(void *squad_object);

    // Called once per frame, before the game updates the frame. `context` is the argument of
    // the game's frame update, and the core passes it on to its drawing functions.
    void (*note_frame_shown)(void *context);

    // Called before the loader unloads the core. It must stop the core's threads and release
    // its resources; otherwise, a core thread could run code that is no longer loaded.
    void (*stop_core)(void);

    // Returns the heap that holds all core allocations, or NULL when the core never allocated.
    // The loader destroys this heap after it unloads the core, and the heap destruction also
    // frees leaked blocks.
    void *(*get_core_heap)(void);

    // Called after the game computes the formation points of a group order
    // (`CalculateSquadFormationPoints`).
    void (*note_group_positions)(void *game_interface);
} CoreApi;

// `StartCoreFunction` is the type of the core's `start_core` export. The export installs the
// core's hooks through `host` and returns the core's functions. `host` must stay valid while the
// core is loaded.
typedef const CoreApi *(*StartCoreFunction)(const CoreHost *host);

#endif
