// This header defines the interface between the loader (wsock32.dll) and the core
// (gcsd_core.dll). The loader stays loaded while the game runs, and mod/loader/reload.c loads
// the core again whenever its file changes. The loader passes a `CoreHost` to the core's
// `start_core` export and gets back a `CoreApi`. The loader's game hooks then call the
// functions in this `CoreApi`.
//
// A running loader can be older than the core it loads, since only the core can be replaced
// while the game runs. A field added in the middle of `CoreApi` would make an older loader call
// the wrong functions of a newer core; add new fields at the end, as `note_group_positions` was.
// Loaders before gcsd 0.3.0 pass a `CoreHost` without `install_hook`: core 0.3.0 and later
// need loader 0.3.0 or later, while loader 0.3.0 runs older cores.
#ifndef CORE_API_H
#define CORE_API_H

#include <stdbool.h>
#include <stdint.h>

#define CORE_START_EXPORT "start_core"  // Name of the `StartCoreFunction` the core exports.

// Replaces the first `stolen_length` bytes of the game function at `address` with a jump to
// `hook`. `stolen_length` must cover whole instructions, from 5 to 16 bytes (see
// mod/loader/patch.c). Returns a trampoline that runs the original function, or NULL on failure.
typedef void *(*InstallHookFunction)(uintptr_t address, int stolen_length, const void *hook);

// The services that the loader gives to the core. They stay valid while the core is loaded.
typedef struct {
    void (*write_log_line)(const char *line);  // Appends one line to gcsd.log.

    // The folder of gc.exe, ending with a backslash, or an empty string when it is unknown.
    const char *game_folder_path;

    // Installs a hook like `InstallHookFunction`. The loader records it and removes it before
    // it unloads the core; otherwise the game would jump into the freed core code.
    InstallHookFunction install_hook;
} CoreHost;

// The functions that the loader calls from its game hooks (mod/loader/hooks.c) while a core is
// loaded.
typedef struct {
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
    // the game's frame update, which the core passes on to its drawing functions.
    void (*note_frame_shown)(void *context);

    // Called before the loader unloads the core. It must stop the core's threads and release
    // its resources; otherwise, a core thread could run code that is no longer loaded.
    void (*stop_core)(void);

    // Returns the heap that holds all core allocations, or NULL when the core never allocated.
    // The loader destroys this heap after it unloads the core, which also frees leaked blocks.
    void *(*get_core_heap)(void);

    // Called after the game computes the formation points of a group order
    // (`CalculateSquadFormationPoints`).
    void (*note_group_positions)(void *game_interface);
} CoreApi;

// The core's `start_core` export. It installs the core's hooks through `host`, which must stay
// valid while the core is loaded, and returns the core's functions.
typedef const CoreApi *(*StartCoreFunction)(const CoreHost *host);

#endif
