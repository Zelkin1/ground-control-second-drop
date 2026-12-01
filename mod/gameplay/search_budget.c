// Squad route search budget: the game's squad route search runs `SQUAD_SEARCH_EXPANSIONS` node
// expansions per frame instead of 60, the same budget as the mod's own route searches. This
// change has no setting.

#include "mod.h"
#include "game_object.h"
#include "sim.h"

// The path search update (thiscall: path finder, request, budget) expands up to `budget` nodes
// of one search request. The squad route search (0x50a6a0) calls it at 0x50a6b3, and the call
// returns to 0x50a6b8.
#define PATHFINDER_UPDATE_ADDRESS 0x4e8760
#define PATHFINDER_UPDATE_STOLEN_BYTES 7
#define SQUAD_SEARCH_RETURN_ADDRESS 0x50a6b8

typedef int(THISCALL *PathFinderUpdateFunction)(void *path_finder, void *request, int budget);

static PathFinderUpdateFunction original_path_finder_update;


// `hook_path_finder_update` runs the path search update with `SQUAD_SEARCH_EXPANSIONS` when the
// squad route search calls it, and with the caller's budget otherwise. The squad route search
// pushes its budget as a one-byte signed value, which cannot hold more than 127.
static int THISCALL hook_path_finder_update(void *path_finder, void *request, int budget) {
    if (__builtin_return_address(0) == (void *)SQUAD_SEARCH_RETURN_ADDRESS)
        budget = SQUAD_SEARCH_EXPANSIONS;
    return original_path_finder_update(path_finder, request, budget);
}


// `install_search_budget_hook` hooks the path search update, and logs a failed hook.
void install_search_budget_hook(InstallHookFunction install_hook) {
    original_path_finder_update = install_hook(PATHFINDER_UPDATE_ADDRESS,
                                               PATHFINDER_UPDATE_STOLEN_BYTES,
                                               (const void *)hook_path_finder_update);
    if (!original_path_finder_update)
        write_log("hook of the path search update failed: squad searches keep 60 expansions "
                  "per frame");
}
