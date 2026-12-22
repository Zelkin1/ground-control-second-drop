// Squad route search budget: the game's squad route search runs `maxSearchExpansions` node
// expansions per frame instead of 60, the same budget as the mod's own route searches. This
// change has no setting.

#include "mod.h"
#include "gameplay.h"
#include "game_object.h"
#include "gc_path_search.h"
#include "gc_squads.h"
#include "pathfinding.h"

using namespace std;

// The path search update (`pathfinderUpdateAddress`, thiscall: path finder, request, budget)
// expands up to `budget` nodes of one search request. The squad route search (0x50a6a0) calls it
// at 0x50a6b3, and the call returns to `squadSearchReturnAddress` (0x50a6b8).

namespace {

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::PathfinderUpdateFunction pathfinderUpdate = nullptr;
};

constinit Originals_ Orig;


// `hookPathfinderUpdate` raises the budget of the squad route search to `maxSearchExpansions`
// nodes, above the 127 that its pushed signed byte can hold; other searches run unchanged.
int __thiscall hookPathfinderUpdate(void *pathfinder, void *request, int budget) {
    uintptr_t returnAddress = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if (returnAddress == gc::squadSearchReturnAddress)
        budget = sim::maxSearchExpansions;

    int searchStatus = Orig.pathfinderUpdate(pathfinder, request, budget);
    return searchStatus;
}

}        // --------------------- END namespace ---------------------


// `budget::installHook` hooks the path search update, and logs a failed hook.
void budget::installHook(api::InstallHookFunction installGameHook) {
    Orig.pathfinderUpdate = mod::installTypedHook<&hookPathfinderUpdate>(
        installGameHook, gc::pathfinderUpdateAddress, gc::pathfinderUpdateStolenBytes);
    if (!Orig.pathfinderUpdate) {
        mod::writeLog("search_budget: hook of the path search update failed: squad route "
                      "searches run 60 node expansions per frame");
    }
}
