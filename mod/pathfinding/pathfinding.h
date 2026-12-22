// This header declares what the rest of the mod uses from the pathfinding code in
// mod/pathfinding/: the unit and squad limits, the feature switches, the blocked map discs, and
// the functions that pass game events to the formation movement and the group orders. sim.h
// declares the rest.
#pragma once

#include <cstddef>
#include <span>

#include "core_api.h"
#include "vector.h"

namespace sim {

// The mod build (`GCSD`) needs higher limits: it moves the squads of player and computer.
#ifdef GCSD
constexpr int maxUnits = 512;
constexpr int maxSquads = 128;
#else
constexpr int maxUnits = 256;
constexpr int maxSquads = 32;
#endif

// Node expansions per frame of each squad route search, a mod choice; the game runs 60.
constexpr int maxSearchExpansions = 180;
constexpr int mapNameSize = 64;        // stored map name with terminator; longer names are cut

// Factions of the unit types, numbered as in the game. `UnitType.faction` (sim.h) holds one.
enum class Faction { CRAYVEN, ORDER, PHOENIX, COUNT };

}

// On/off switches of the mod features (switches.cpp). docs/SWITCHES.md describes most of them.
namespace switches {

extern bool IsOrcaOn;
extern bool IsCrushOn;
extern bool IsGameLayoutOn;         // final positions ignore parked units, as in the game
extern bool IsParkedPushOn;         // units without an order are pushed out of overlaps
extern bool IsFullSearchOn;         // each path search finishes within one tick
extern bool IsSquadFriendOn;        // base game avoidance: only squad members are friends
extern bool IsSmoothRouteOn;
extern bool IsSmoothDrivingOn;
extern bool IsSetUpThreadsOn;
extern bool IsNeuralPathingOn;        // a small neural network drives the units
extern bool
    IsParallelNeuralSearchOn;        // neural route searches run on several processor cores
extern bool IsSquadBoardingOn;
extern bool IsBoardingActiveTestOn;        // squad boarding skips units marked inactive
extern bool IsFormationBoardingOn;
extern bool IsSquadCoordinationOn;

}

// Map name and blocked map discs (maps.cpp).
namespace maps {

// `maps::getMapName` returns the name of the loaded map, or an empty text before the first map.
const char *getMapName();

// `maps::blockMapDisc` turns the cells whose centers lie in the disc into cliffs. At most 32
// discs of up to 16 x 16 cells can be unblocked later; the others stay blocked.
void blockMapDisc(V2 center, float radius);

// `maps::unblockMapDisc` restores the old cells of the recorded disc centered within 1 m of
// `center`, except cells in other recorded discs. Returns false when no such disc is recorded.
[[nodiscard]] bool unblockMapDisc(V2 center);

// `maps::getBlockedDiscTable` returns the disc records of `maps::blockMapDisc` as writable bytes,
// which the mod copies across a core reload; overwrite them only with a copy of the same size.
std::span<std::byte> getBlockedDiscTable();

// `maps::isCircleClear` tells whether a circle overlaps no cell that blocks `terrainClass`.
bool isCircleClear(V2 center, float radius, int terrainClass);

}

// Formation movement driven by game events (bridge.cpp).
namespace bridge {

// `bridge::start` allocates the buffers for the member lanes along the squad routes. Called once,
// at the core load.
void start();

// `bridge::stop` cancels the route searches and stops the units of each squad in formation where
// they stand. Called before each core unload.
void stop();

// `bridge::noteSquadUpdate` registers the squad and marks the mission as running. Called before
// each game update of a squad; the first hook call of a frame also updates all formations.
void noteSquadUpdate(void *squad);

// `bridge::noteRoute` copies the route `routeList` of the squad for the next frame, and ignores a
// repeat of the current order. Called after the game gives a mover of the squad a new route.
void noteRoute(void *squad, const void *routeList);

// `bridge::tickFormationMover` moves the unit of the game object `mover` when its squad is in
// formation. Called in place of each game mover tick, which runs only when this returns false.
bool tickFormationMover(void *mover);

// `bridge::installHoverTickHook` hooks the hover mover tick (Order and Phoenix ground vehicles)
// with `bridge::tickFormationMover`; on failure, it logs, and the game moves hover units.
void installHoverTickHook(api::InstallHookFunction installGameHook);

// `bridge::noteMapLoaded` clears the squads, units, and disc records, resets the neural pathing,
// and selects the clearance data of map `name`. Called at each map load and after a core reload.
void noteMapLoaded(const char *name);

// `bridge::isMissionRunning` tells whether the game updated a squad within the past second.
bool isMissionRunning();

// `bridge::noteSquadDestroyed` frees the slot of the squad. Called before the game destroys it.
void noteSquadDestroyed(void *squad);

// `bridge::noteMoveOrder` records whether the next route of the squad is a backward move. Only
// player squads get backward moves.
void noteMoveOrder(void *squad, bool isReverseOrder);

// `bridge::noteSquadRefilled` records that a member joined the squad. The next order starts a new
// formation set-up that includes the new member, even when it repeats the current order.
void noteSquadRefilled(const void *squad);

// `bridge::getGameSquad` returns the game squad in slot `slotIndex`, or `nullptr` when it is free.
const void *getGameSquad(int slotIndex);

}

// Group orders (groups/group_order.cpp).
namespace groups {

// `groups::noteGroupPositions` gives the front squads of a group order the front row, and the
// squads on the left the left positions. Called after the game lays out the target positions.
void noteGroupPositions(void *gameInterface);

}
