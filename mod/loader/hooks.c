// This file holds the game hooks of the loader DLL. They stay in place for the whole game
// session and forward each event to the reloadable core through `CoreApi`. Without a loaded
// core, the game code runs as in the base game.
#include <windows.h>
#include <string.h>

#include "mod.h"
#include "loader.h"
#include "gc_application.h"
#include "gc_interface.h"
#include "gc_movement.h"
#include "gc_path_search.h"
#include "gc_screen.h"
#include "gc_squads.h"

// `STDCALL` is the calling convention of the game's `stdcall` functions (32-bit MSVC code). These
// functions remove their arguments from the stack. `THISCALL` for the game methods comes from
// game_object.h.
#define STDCALL __attribute__((stdcall))

// The loader hooks these game functions, at the addresses and stolen byte counts of the gc_*.h
// headers (see docs/game/loader.md):
// - `Squad::Update` runs once per squad per game tick.
// - The mover tick (slot 0 of the mover vtable 0x613498) runs once per unit per game tick.
// - `Mover::SetMove` gives a unit its route after a move order.
// - `PathFinder::LoadGrid` reads the terrain grid of the map once per mission.
// - `CD3duContext::UpdateFrame` runs once per shown frame, before the picture goes to the screen.
// - `Squad::~Squad` destroys a squad; the destructor of computer squads also calls it.
// - `Ingameinterface::CalculateSquadFormationPoints` places the squads of a group order.
// - The D3DX renderer constructor runs before the first screen is shown.

typedef int(STDCALL *UpdateFrameFunction)(void *context, uint32_t flags);
typedef void(THISCALL *SquadDestructorFunction)(void *squad);
typedef int(THISCALL *SquadUpdateFunction)(void *squad);
typedef void(THISCALL *MoverTickFunction)(void *mover);
typedef void(THISCALL *SetMoveFunction)(void *mover, const void *route_list, float facing_x,
                                        float facing_y, void *squad);
typedef int(THISCALL *LoadGridFunction)(void *pathfinder, const char *map_name);
typedef void(THISCALL *GroupPositionsFunction)(void *game_interface);
typedef void *(THISCALL *CreateRendererFunction)(void *renderer, HWND window, int is_windowed,
                                                 int device_index);

// Trampolines that run the original game functions (see `loader_install_hook()`).
static SquadUpdateFunction original_squad_update;
static MoverTickFunction original_mover_tick;
static SetMoveFunction original_set_move;
static LoadGridFunction original_load_grid;
static UpdateFrameFunction original_update_frame;
static SquadDestructorFunction original_squad_destructor;
static GroupPositionsFunction original_group_positions;
static CreateRendererFunction original_create_renderer;

// `check_game_thread` compares the thread of the last shown frame once with the thread of the
// squad updates.
static DWORD frame_thread_id;
static bool is_thread_checked;


// `hook_update_frame` loads a new core file between frames, while no core code is running, then
// lets the core draw on the frame before the game shows it.
static int STDCALL hook_update_frame(void *context, uint32_t flags) {
    frame_thread_id = GetCurrentThreadId();
    loader_update_core();
    const CoreApi *core = loader_get_core();
    if (core)
        core->note_frame_shown(context);
    return original_update_frame(context, flags);
}


// `hook_create_renderer` loads the core before the first renderer exists. The core hooks are
// then in place before the first screen is shown.
static void *THISCALL hook_create_renderer(void *renderer, HWND window, int is_windowed,
                                           int device_index) {
    // Only a first load, never a reload: when the game changes the video device, it builds
    // renderers while core code is on the stack, and a reload would unload that code.
    if (!loader_get_core())
        loader_update_core();
    return original_create_renderer(renderer, window, is_windowed, device_index);
}


// `hook_squad_destructor` lets the core forget the squad before the game frees it. Otherwise,
// the core could read the destroyed squad during one more frame.
static void THISCALL hook_squad_destructor(void *squad) {
    const CoreApi *core = loader_get_core();
    if (core)
        core->note_squad_destroyed(squad);
    original_squad_destructor(squad);
}


// `check_game_thread` logs once whether squads update on the thread that shows the frames.
// Reloads run on the frame thread; a squad update on another thread could then run core code
// while that code is unloaded.
static void check_game_thread(void) {
    if (is_thread_checked || !frame_thread_id)
        return;
    is_thread_checked = true;
    DWORD squad_thread_id = GetCurrentThreadId();
    if (squad_thread_id == frame_thread_id)
        mod_write_log("loader: squads and frames on thread %lu", squad_thread_id);
    else
        mod_write_log(
            "loader: WARNING: squads on thread %lu, frames on thread %lu: a core reload is unsafe",
            squad_thread_id, frame_thread_id);
}


// `hook_squad_update` reports each squad update to the core, before the game updates the squad.
static int THISCALL hook_squad_update(void *squad) {
    check_game_thread();
    const CoreApi *core = loader_get_core();
    if (core)
        core->note_squad_update(squad);
    return original_squad_update(squad);
}


// `hook_mover_tick` lets the core move the units that follow a mod formation, and runs the game
// tick for all other units.
static void THISCALL hook_mover_tick(void *mover) {
    const CoreApi *core = loader_get_core();
    bool is_moved_by_core = core && core->tick_formation_mover(mover);
    if (!is_moved_by_core)
        original_mover_tick(mover);
}


// `hook_set_move` passes the route of a new move order to the core. The game function runs
// first and keeps its own bookkeeping of the unit.
static void THISCALL hook_set_move(void *mover, const void *route_list, float facing_x,
                                   float facing_y, void *squad) {
    original_set_move(mover, route_list, facing_x, facing_y, squad);
    const CoreApi *core = loader_get_core();
    if (core)
        core->note_route(squad, route_list);
}


// `hook_load_grid` reports a new map to the core once the game has read its terrain grid.
static int THISCALL hook_load_grid(void *pathfinder, const char *map_name) {
    int result = original_load_grid(pathfinder, map_name);

    // A core loaded later during the mission gets the map name from the loader.
    loader_remember_map_name(map_name);
    const CoreApi *core = loader_get_core();
    if (core)
        core->note_map_loaded(map_name);
    return result;
}


// `hook_group_positions` lets the core rewrite, in place, the squad positions that the game has
// computed for a group order.
static void THISCALL hook_group_positions(void *game_interface) {
    original_group_positions(game_interface);
    const CoreApi *core = loader_get_core();
    if (core)
        core->note_group_positions(game_interface);
}


// One loader hook: game function address, stolen byte count, hook function, address of the
// variable that receives the trampoline, and the function name for the log.
typedef struct {
    uintptr_t address;
    int stolen_length;
    const void *hook;
    void *original;
    const char *name;
} GameHook;


// `loader_install_game_hooks` installs the loader hooks once, when the DLL loads. It stops at the
// first failure and returns false; the hooks installed before it stay in place.
bool loader_install_game_hooks(void) {
    // The hooks cover map loading, move orders, squad updates and destruction, shown frames,
    // group order positions, unit movement, and the first core load. The shown frames also
    // drive the core reloads.
    const GameHook hooks[] = {
        {
            .address = LOAD_GRID_ADDRESS,
            .stolen_length = LOAD_GRID_STOLEN_BYTES,
            .hook = (const void *)hook_load_grid,
            .original = (void *)&original_load_grid,
            .name = "LoadGrid",
        },
        {
            .address = SET_MOVE_ADDRESS,
            .stolen_length = SET_MOVE_STOLEN_BYTES,
            .hook = (const void *)hook_set_move,
            .original = (void *)&original_set_move,
            .name = "SetMove",
        },
        {
            .address = SQUAD_UPDATE_ADDRESS,
            .stolen_length = SQUAD_UPDATE_STOLEN_BYTES,
            .hook = (const void *)hook_squad_update,
            .original = (void *)&original_squad_update,
            .name = "Squad::Update",
        },
        {
            .address = SQUAD_DESTRUCTOR_ADDRESS,
            .stolen_length = SQUAD_DESTRUCTOR_STOLEN_BYTES,
            .hook = (const void *)hook_squad_destructor,
            .original = (void *)&original_squad_destructor,
            .name = "Squad destructor",
        },
        {
            .address = UPDATE_FRAME_ADDRESS,
            .stolen_length = UPDATE_FRAME_STOLEN_BYTES,
            .hook = (const void *)hook_update_frame,
            .original = (void *)&original_update_frame,
            .name = "UpdateFrame",
        },
        {
            .address = GROUP_POSITIONS_ADDRESS,
            .stolen_length = GROUP_POSITIONS_STOLEN_BYTES,
            .hook = (const void *)hook_group_positions,
            .original = (void *)&original_group_positions,
            .name = "CalculateSquadFormationPoints",
        },
        {
            .address = MOVER_TICK_ADDRESS,
            .stolen_length = MOVER_TICK_STOLEN_BYTES,
            .hook = (const void *)hook_mover_tick,
            .original = (void *)&original_mover_tick,
            .name = "Tick",
        },
        {
            .address = CREATE_RENDERER_ADDRESS,
            .stolen_length = CREATE_RENDERER_STOLEN_BYTES,
            .hook = (const void *)hook_create_renderer,
            .original = (void *)&original_create_renderer,
            .name = "renderer constructor",
        },
    };

    // The trampoline variables have different function pointer types. `memcpy` writes each one
    // through the untyped `original` address.
    int hook_count = sizeof hooks / sizeof hooks[0];
    for (int hook_index = 0; hook_index < hook_count; hook_index++) {
        const GameHook *game_hook = &hooks[hook_index];
        void *trampoline =
            loader_install_hook(game_hook->address, game_hook->stolen_length, game_hook->hook);
        if (!trampoline) {
            mod_write_log("loader: hook %s failed", game_hook->name);
            return false;
        }
        memcpy(game_hook->original, (const void *)&trampoline, sizeof trampoline);
    }
    mod_write_log("loader: hooks installed");
    return true;
}
