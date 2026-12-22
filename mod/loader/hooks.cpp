// This file holds the game hooks of the loader DLL. They stay in place for the whole game
// session and forward each event to the reloadable core through `api::CoreApi_`. Without a loaded
// core, the game code runs as in the base game.
#include <cstdio>
#include <windows.h>

#include "mod.h"
#include "loader.h"
#include "gc_application.h"
#include "gc_interface.h"
#include "gc_movement.h"
#include "gc_path_search.h"
#include "gc_screen.h"
#include "gc_squads.h"

using namespace std;

namespace {

constexpr int mapNameBytes = 64;        // longer map names are cut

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

// Trampolines that run the original game functions (see `loader::installHook()`).
struct Originals_ {
    gc::MoverFunction moverTick = nullptr;
    gc::SetMoveFunction setMove = nullptr;
    gc::LoadGridFunction loadGrid = nullptr;
    gc::SquadUpdateFunction squadUpdate = nullptr;
    gc::UpdateFrameFunction updateFrame = nullptr;
    gc::GroupPositionsFunction groupPositions = nullptr;
    gc::CreateRendererFunction createRenderer = nullptr;
    gc::SquadDestructorFunction squadDestructor = nullptr;
};

constinit Originals_ Orig;

// Thread that showed the most recent frame, and whether `checkGameThread` has compared it.
constinit DWORD FrameThreadId = 0;
constinit bool IsThreadChecked = false;
// Most recently loaded map, empty before the first; each newly loaded core receives it.
constinit char MapName[mapNameBytes] = {};


// `hookUpdateFrame` loads a new core file between frames, while no core code is running, then
// lets the core draw on the frame before the game shows it.
int __stdcall hookUpdateFrame(void *context, uint32_t flags) {
    FrameThreadId = GetCurrentThreadId();
    loader::updateCore(MapName);
    const api::CoreApi_ *Core = loader::getCore();
    if (Core)
        Core->noteFrameStart(context);
    int frameResult = Orig.updateFrame(context, flags);
    return frameResult;
}


// `hookCreateRenderer` loads the core before the first renderer exists, so that the core hooks
// are in place before the first screen is shown.
void *__thiscall hookCreateRenderer(void *renderer, HWND window, int isWindowed, int deviceIndex) {
    // Never a reload: video device changes build renderers while core code is on the stack.
    if (!loader::getCore())
        loader::updateCore(MapName);
    void *builtRenderer = Orig.createRenderer(renderer, window, isWindowed, deviceIndex);
    return builtRenderer;
}


// `hookSquadDestructor` reports the squad to the core before the game frees it, so that the core
// does not read the freed squad during the next frame.
void __thiscall hookSquadDestructor(void *squad) {
    const api::CoreApi_ *Core = loader::getCore();
    if (Core)
        Core->noteSquadDestroyed(squad);
    Orig.squadDestructor(squad);
}


// `checkGameThread` logs once whether squads update on the thread `frameThreadId`, which runs
// the core reloads; a squad update on another thread could run core code while it is unloaded.
void checkGameThread(DWORD frameThreadId, bool &isChecked) {
    if (isChecked || (frameThreadId == 0))
        return;

    isChecked = true;
    DWORD squadThreadId = GetCurrentThreadId();
    if (squadThreadId == frameThreadId)
        mod::writeLog("loader: squads and frames on thread %lu", squadThreadId);
    else
        mod::writeLog("loader: WARNING: squads on thread %lu, frames on thread %lu: a core "
                      "reload is unsafe",
                      squadThreadId, frameThreadId);
}


// `hookSquadUpdate` reports each squad update to the core, before the game updates the squad.
int __thiscall hookSquadUpdate(void *squad) {
    checkGameThread(FrameThreadId, IsThreadChecked);
    const api::CoreApi_ *Core = loader::getCore();
    if (Core)
        Core->noteSquadUpdate(squad);
    int updateResult = Orig.squadUpdate(squad);
    return updateResult;
}


// `hookMoverTick` lets the core move the units that follow a mod formation, and runs the game
// tick for all other units.
void __thiscall hookMoverTick(void *mover) {
    const api::CoreApi_ *Core = loader::getCore();
    bool isMovedByCore = (Core != nullptr) && Core->tickFormationMover(mover);
    if (!isMovedByCore)
        Orig.moverTick(mover);
}


// `hookSetMove` passes the route of a new move order to the core. The game function runs
// first and updates the game records of the unit.
void __thiscall hookSetMove(void *mover,
                            const void *routeList,
                            float facingX,
                            float facingY,
                            void *squad) {

    Orig.setMove(mover, routeList, facingX, facingY, squad);
    const api::CoreApi_ *Core = loader::getCore();
    if (Core)
        Core->noteRoute(squad, routeList);
}


// `hookLoadGrid` reports a new map to the core once the game has read its terrain grid.
int __thiscall hookLoadGrid(void *pathfinder, const char *mapName) {
    int loadResult = Orig.loadGrid(pathfinder, mapName);

    // `loader::updateCore` passes the map name to each core loaded later in the mission.
    snprintf(MapName, sizeof MapName, "%s", mapName);
    const api::CoreApi_ *Core = loader::getCore();
    if (Core)
        Core->noteMapLoaded(mapName);
    return loadResult;
}


// `hookGroupPositions` lets the core rewrite, in place, the squad positions that the game has
// computed for a group order.
void __thiscall hookGroupPositions(void *gameInterface) {
    Orig.groupPositions(gameInterface);
    const api::CoreApi_ *Core = loader::getCore();
    if (Core)
        Core->noteGroupPositions(gameInterface);
}

}        // --------------------- END namespace ---------------------


// `loader::installGameHooks` installs the loader hooks once, when the DLL loads. It stops at the
// first hook that fails, and does not remove the hooks installed before it.
void loader::installGameHooks() {
    Orig.loadGrid = mod::installTypedHook<&hookLoadGrid>(loader::installHook, gc::loadGridAddress,
                                                         gc::loadGridStolenBytes);
    if (!Orig.loadGrid) {
        mod::writeLog("loader: hook LoadGrid failed");
        return;
    }
    Orig.setMove = mod::installTypedHook<&hookSetMove>(loader::installHook, gc::setMoveAddress,
                                                       gc::setMoveStolenBytes);
    if (!Orig.setMove) {
        mod::writeLog("loader: hook SetMove failed");
        return;
    }
    Orig.squadUpdate = mod::installTypedHook<&hookSquadUpdate>(
        loader::installHook, gc::squadUpdateAddress, gc::squadUpdateStolenBytes);
    if (!Orig.squadUpdate) {
        mod::writeLog("loader: hook Squad::Update failed");
        return;
    }
    Orig.squadDestructor = mod::installTypedHook<&hookSquadDestructor>(
        loader::installHook, gc::squadDestructorAddress, gc::squadDestructorStolenBytes);
    if (!Orig.squadDestructor) {
        mod::writeLog("loader: hook Squad destructor failed");
        return;
    }
    Orig.updateFrame = mod::installTypedHook<&hookUpdateFrame>(
        loader::installHook, gc::updateFrameAddress, gc::updateFrameStolenBytes);
    if (!Orig.updateFrame) {
        mod::writeLog("loader: hook UpdateFrame failed");
        return;
    }
    Orig.groupPositions = mod::installTypedHook<&hookGroupPositions>(
        loader::installHook, gc::groupPositionsAddress, gc::groupPositionsStolenBytes);
    if (!Orig.groupPositions) {
        mod::writeLog("loader: hook CalculateSquadFormationPoints failed");
        return;
    }
    Orig.moverTick = mod::installTypedHook<&hookMoverTick>(
        loader::installHook, gc::moverTickAddress, gc::moverTickStolenBytes);
    if (!Orig.moverTick) {
        mod::writeLog("loader: hook mover tick failed");
        return;
    }
    Orig.createRenderer = mod::installTypedHook<&hookCreateRenderer>(
        loader::installHook, gc::createRendererAddress, gc::createRendererStolenBytes);
    if (!Orig.createRenderer) {
        mod::writeLog("loader: hook renderer constructor failed");
        return;
    }
    mod::writeLog("loader: hooks installed");
}
