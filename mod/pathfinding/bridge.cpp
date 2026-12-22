// The bridge connects the game to the formation movement code of this folder (sim.h). The
// game hooks call the `bridge::note*` functions, and the bridge copies the game squads and their
// ground units into `sim::Squads` and `sim::Units`. Once per game frame, `beginFrame()` starts
// and updates the formations; `bridge::tickFormationMover()` then moves each formation member
// in place of the game.
//
// The game addresses and the field offsets of game objects, found by reverse engineering the game
// executable, are in the mod/game/gc_*.h headers.

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <span>
#include <windows.h>

#include "mod.h"
#include "gc_application.h"
#include "gc_entities.h"
#include "gc_movement.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "sim.h"
#include "formation.h"
#include "coordination.h"
#include "mover_steps.h"
#include "maps.h"
#include "tuning.h"
#include "fast_math.h"
#include "workers.h"

using namespace std;

namespace {

// Values of `Unit.team`.
constexpr int playerSide = 0;
constexpr int computerSide = 1;
// The route searches around parked squads end on the destination itself.
constexpr float routeSearchToleranceM = 0.0f;
// A destination closer than this to the current one repeats the order.
constexpr float repeatedOrderM = 1.0f;
constexpr int maxUnitTypes = 128;        // most unit types that the bridge keeps
// A mission runs while a squad updated more recently than this.
constexpr int missionUpdateMs = 1000;
constexpr float teleportLogIntervalSec = 1.0f;
// Environment variable with the address of the `KeptDiscTable_` as text, and its buffer size.
constexpr const char *keptDiscsVariable = "GCSD_KEPT_DISCS";
constexpr int addressTextSize = 32;

// Links a game squad to the pathfinding squad with the same index in `sim::Squads`.
struct SquadSlot_ {
    void *squadObject;            // game squad, or `nullptr` for a free slot
    bool wasUpdated;              // the game updated the squad since the frame began
    bool isForming;               // the mod moves the members in formation
    bool hasNewRoute;             // `bridge::noteRoute()` stored a route for the next frame
    bool hasLoggedRepeat;         // the current repeated order was already logged
    bool isReversePending;        // the next formation drives in reverse
    bool isRefilled;              // a member joined the squad after the last formation set-up
    bool isBoarding;              // the formation drives the squad to a carrier that it boards
    // Reason in the most recent game movement log line, or `nullptr`.
    const char *loggedGameMovementReason;
    int loggedGameState;        // game squad state in that log line
};

// Game type objects of the unit types already read, whose values are in `UnitTypes`.
struct UnitTypeCache_ {
    const void *typeObjects[maxUnitTypes] = {};
    int count = 0;        // entries of `typeObjects` and `UnitTypes` in use
};

// State of a path search around parked squads that runs over frames, for an order or a re-route.
struct RouteSearch_ {
    V2 from;        // front unit position when the search started
    V2 destination;
    int terrainClass;        // of the front unit
    float cornerGap;         // of the front unit, from `mover::getCornerGap()`
    bool isReroute;          // false for the search of a new order
    bool isBackward;         // the search grows from `destination` to `from`
    gc::SearchRequest_ request;
    bool hasSteppedThisFrame;
    float parkingPositions[2 * sim::maxMembers];        // x, y of each member, for the set-up
};

// A route that the game gave a squad, read by `bridge::noteRoute()`.
struct NewRoute_ {
    V2 points[sim::maxWaypoints] = {};        // ends at the destination, without the start
    int count = 0;                            // points in use
};

// Copy of the blocked disc records in the process heap, which outlives a core reload.
struct KeptDiscTable_ {
    int byteCount;        // table size in the core that made the copy
    std::byte bytes[];
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::MoverFunction hoverTick = nullptr;        // game hover tick, `nullptr` if the hook failed
};

constinit UnitTypeCache_ UnitTypeCache;
constinit Originals_ Orig;

constinit SquadSlot_ SquadSlots[sim::maxSquads] = {};
constinit NewRoute_ NewRoutes[sim::maxSquads];        // most recent game route of each squad
constinit RouteSearch_ RouteSearches[sim::maxSquads] = {};        // indexed by squad slot
constinit sim::Unit_ NewUnits[sim::maxUnits] = {};                // new layout of `sim::Units`
constinit sim::UnitType_ UnitTypes[maxUnitTypes] = {};            // unit types already read
// Formation set-ups sent to the worker threads during the current frame.
constinit form::ThreadedSetUp_ ThreadedSetUps[sim::maxSquads] = {};
constinit sim::StampBox_ SetUpStampBoxes[sim::maxSquads] = {};        // one per set-up

constinit int ThreadedSetUpCount = 0;            // entries of `ThreadedSetUps` in use
constinit double LastClockSec = -1;              // -1 until the first frame of a map
constinit DWORD LastSquadUpdateTicks = 0;        // `GetTickCount()` value, 0 before any update
constinit float LastTeleportLogSec = -teleportLogIntervalSec;
constinit void *UnitEntities[sim::maxUnits] = {};        // entity of each `sim::Units` entry


// `getUnitType` returns the pathfinding unit type for a game type object. It reads the type
// from the game the first time and keeps it for later calls.
const sim::UnitType_ *getUnitType(const void *typeObject) {
    for (int i = 0; i < UnitTypeCache.count; i++) {
        if (UnitTypeCache.typeObjects[i] == typeObject)
            return &UnitTypes[i];
    }
    // A full table replaces its last type, still used by units. TODO: confirm it never fills.
    if (UnitTypeCache.count < maxUnitTypes)
        UnitTypeCache.count++;
    int index = UnitTypeCache.count - 1;
    int force = gc::readByte(typeObject, gc::typeFaction);
    UnitTypeCache.typeObjects[index] = typeObject;

    // The squad size is not read from the game. TODO: confirm why.
    UnitTypes[index] = sim::UnitType_{
        .name = "game unit",
        .radius = gc::readFloat(typeObject, gc::typeRadius),
        .topSpeed = gc::readFloat(typeObject, gc::typeTopSpeed),
        .acceleration = gc::readFloat(typeObject, gc::typeAcceleration),
        .friction = gc::readFloat(typeObject, gc::typeFriction),
        .turnRate = gc::readFloat(typeObject, gc::typeTurnRate),
        .closeRange = gc::readFloat(typeObject, gc::typeCloseRange),
        .terrainClass = gc::readByte(typeObject, gc::typeTerrainClass),
        .unitsPerSquad = 0,
        .faction = force < static_cast<int>(sim::Faction::COUNT) ? static_cast<sim::Faction>(force)
                                                                 : sim::Faction::CRAYVEN,
    };

    return &UnitTypes[index];
}


// `isGroundEntity` tells whether the formation code moves a squad member: a unit with a mover,
// without a carrier, and not an aircraft, which blocks no ground unit.
bool isGroundEntity(const void *entity) {
    // A carried unit would block its APC, and the avoidance would push the APC away from it.
    if (!gc::readPointer(entity, gc::entityMover) || gc::readPointer(entity, gc::entityCarrier))
        return false;

    const void *type = gc::readPointer(entity, gc::entityType);
    bool isGround = gc::readByte(type, gc::typeTerrainClass) != gc::aircraftTerrainClass;
    return isGround;
}


// `findSquadSlot` returns the index in `Slots` of the slot of a game squad, or -1 when it has
// none. With `nullptr`, it returns the first free slot.
int findSquadSlot(const void *squad, span<const SquadSlot_, sim::maxSquads> Slots) {
    for (int i = 0; i < sim::maxSquads; i++) {
        if (Slots[i].squadObject == squad)
            return i;
    }
    return -1;
}


// `findOrAddSquadSlot` returns the index in `Slots` of the slot of a game squad. A new squad gets
// a free slot, whose pathfinding squad is reset. It returns -1 when all slots are in use.
int findOrAddSquadSlot(void *squad, span<SquadSlot_, sim::maxSquads> Slots) {
    int slotIndex = findSquadSlot(squad, Slots);
    if (slotIndex >= 0)
        return slotIndex;

    slotIndex = findSquadSlot(nullptr, Slots);
    if (slotIndex < 0)
        return -1;

    // Marked as updated, a squad that gets an order before its first update stays in its slot.
    Slots[slotIndex] = SquadSlot_{
        .squadObject = squad,
        .wasUpdated = true,
        .isForming = false,
        .hasNewRoute = false,
        .hasLoggedRepeat = false,
        .isReversePending = false,
        .isRefilled = false,
        .isBoarding = false,
        .loggedGameMovementReason = nullptr,
        .loggedGameState = 0,
    };

    // The pathfinding squad starts empty and idle; `layOutUnits()` adds its members.
    sim::Squads[slotIndex] = sim::Squad_{};
    sim::Squads[slotIndex].index = slotIndex;
    sim::Squads[slotIndex].state = sim::SquadState::IDLE;
    mod::writeLog("bridge: squad %d: team %d", slotIndex, gc::readByte(squad, gc::squadTeam));
    return slotIndex;
}


// `findUnitIndex` returns the index in `sim::Units` of a game entity, or -1 when the entity is
// not a laid out unit, with the entity of each unit in `entities`.
int findUnitIndex(const void *entity, span<void *const, sim::maxUnits> entities) {
    for (int i = 0; i < sim::UnitCount; i++) {
        if (entities[i] == entity)
            return i;
    }
    return -1;
}


// `cancelRouteSearch` ends the pending route search `Search` of `Squad`, if any, and frees its
// request.
void cancelRouteSearch(sim::Squad_ &Squad, RouteSearch_ &Search) {
    if (!Squad.isRouteSearchPending)
        return;

    gc::releaseSearch(Search.request);
    Squad.isRouteSearchPending = false;
}


// `freeSquadSlot` releases `Slot`, cancels its route `Search`, and leaves its pathfinding squad
// `Squad` idle and empty.
void freeSquadSlot(sim::Squad_ &Squad, SquadSlot_ &Slot, RouteSearch_ &Search) {
    Slot.squadObject = nullptr;
    Slot.isForming = false;
    Slot.isBoarding = false;
    Slot.hasNewRoute = false;
    Squad.state = sim::SquadState::IDLE;
    Squad.unitCount = 0;
    cancelRouteSearch(Squad, Search);
}


// `listLaidOutEntities` lists the ground members of `Slots` in `entities`, slot by slot, returns
// their count, and sets the unit range of each squad and `sim::SquadCount`, past the final slot.
int listLaidOutEntities(span<const SquadSlot_, sim::maxSquads> Slots,
                        span<void *, sim::maxUnits> entities) {

    int laidOutCount = 0;
    sim::SquadCount = 0;
    for (int i = 0; i < sim::maxSquads; i++) {
        int memberCount = 0;
        sim::Squads[i].firstUnitIndex = laidOutCount;
        sim::Squads[i].unitCount = 0;
        if (!Slots[i].squadObject)
            continue;
        sim::SquadCount = i + 1;

        // Members that do not fit are left out, and the game keeps moving them.
        for (void *entity : gc::getSquadMembers(Slots[i].squadObject)) {
            bool hasRoom = laidOutCount < sim::maxUnits && memberCount < sim::maxMembers;
            if (!hasRoom || !isGroundEntity(entity))
                continue;
            entities[laidOutCount] = entity;
            laidOutCount++;
            memberCount++;
        }
        sim::Squads[i].unitCount = memberCount;
    }
    return laidOutCount;
}


// `getSquadSide` returns `playerSide` for squads allied to the player team, and
// `computerSide` for the others. Without a player team, it reads the computer control byte.
int getSquadSide(const void *squad, const void *playerTeam) {
    bool isPlayerSide = false;
    if (playerTeam)
        isPlayerSide = gc::isAlliedTeam(gc::getSquadTeamField(squad), playerTeam);
    else
        isPlayerSide = !gc::isComputerSquad(squad);
    int side = isPlayerSide ? playerSide : computerSide;
    return side;
}


// `readUnitState` copies the position and movement state of a game entity and its mover into
// `Unit`.
void readUnitState(sim::Unit_ &Unit, const void *entity) {
    const void *mover = gc::readPointer(entity, gc::entityMover);
    Unit.type = getUnitType(gc::readPointer(entity, gc::entityType));
    Unit.position = gc::readEntityPosition(entity);
    Unit.angle = gc::readFloat(entity, gc::entityHeadingAngle);
    Unit.heading = V2{
        .x = gc::readFloat(mover, gc::moverHeadingX),
        .y = gc::readFloat(mover, gc::moverHeadingY),
    };
    Unit.velocity = V2{
        .x = gc::readFloat(mover, gc::moverVelocityX),
        .y = gc::readFloat(mover, gc::moverVelocityY),
    };
    Unit.baseTopSpeed = gc::readFloat(mover, gc::moverBaseTopSpeed);
    Unit.topSpeed = gc::readFloat(mover, gc::moverTopSpeed);
    Unit.acceleration = gc::readFloat(mover, gc::moverAcceleration);
    if (Unit.isReversing)
        Unit.topSpeed *= sim::reverseSpeedFraction;
}


// `startUnit` sets up a unit that is new to the layout: it stands stopped, and its start,
// parking position, and waypoint are where it stands.
void startUnit(sim::Unit_ &Unit, const void *entity) {
    Unit = sim::Unit_{};
    readUnitState(Unit, entity);
    Unit.startPosition = Unit.position;
    Unit.parkingPosition = Unit.position;
    Unit.previousAngle = Unit.angle;
    Unit.waypoint = Unit.position;

    Unit.reach = sim::stopReachM;
    Unit.reachLast = sim::stopReachM;
    Unit.reachMid = sim::midReachM;
    Unit.isStopped = true;
    Unit.blockerIndex = sim::noBlocker;
    Unit.targetUnitIndex = sim::noTargetUnit;
    Unit.waitSec = sim::waitTimerAtOrderSec;
}


// `layOutUnits`, a frame step, rebuilds `sim::Units` and `entities` in squad order when the ground
// members of `Slots` changed, and moves the state of each known unit to its new index.
void layOutUnits(span<const SquadSlot_, sim::maxSquads> Slots,
                 span<void *, sim::maxUnits> entities,
                 span<sim::Unit_, sim::maxUnits> NewLayout) {

    void *newEntities[sim::maxUnits];
    int laidOutCount = listLaidOutEntities(Slots, newEntities);
    if (ranges::equal(span(newEntities, laidOutCount), entities.first(sim::UnitCount)))
        return;

    // Copying within one buffer could overwrite the state of a unit that has not moved yet.
    for (int i = 0; i < laidOutCount; i++) {
        int oldIndex = findUnitIndex(newEntities[i], entities);
        if (oldIndex >= 0)
            NewLayout[i] = sim::Units[oldIndex];
        else
            startUnit(NewLayout[i], newEntities[i]);
    }
    copy_n(NewLayout.begin(), laidOutCount, sim::Units);
    copy_n(newEntities, laidOutCount, entities.begin());
    sim::UnitCount = laidOutCount;
}


// `stopForming` gives `Squad` in `Slot` back to the game: its units stop reversing, its route
// `Search` ends, and it becomes idle. `gameState` and the game clock `clockSec` are only logged.
void stopForming(sim::Squad_ &Squad,
                 SquadSlot_ &Slot,
                 RouteSearch_ &Search,
                 int gameState,
                 double clockSec) {

    for (sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        Member.isReversing = false;
    }
    Slot.isForming = false;
    Slot.isBoarding = false;
    Squad.state = sim::SquadState::IDLE;
    cancelRouteSearch(Squad, Search);
    mod::writeLog("bridge: t %.1f squad %d: formation following ends (game state %d)", clockSec,
                  Squad.index, gameState);
}


// `findTargetUnitIndex` returns the index of the unit that a mover chases, or `noTargetUnit`
// when the mover has no target or the target is not a laid out unit of `entities`.
int findTargetUnitIndex(const void *mover, span<void *const, sim::maxUnits> entities) {
    const void *target = gc::readPointer(mover, gc::moverTarget);
    if (!target)
        return sim::noTargetUnit;

    int index = findUnitIndex(target, entities);
    if (index < 0)
        return sim::noTargetUnit;
    return index;
}


// `findBoardedCarrier` returns the carrier that all members of a squad, with their entities in
// `entities`, drive to board, or `nullptr` when a member boards nothing or another carrier.
void *findBoardedCarrier(const sim::Squad_ &Squad, span<void *const, sim::maxUnits> entities) {
    void *carrier = nullptr;
    for (const void *entity : entities.subspan(Squad.firstUnitIndex, Squad.unitCount)) {
        const void *mover = gc::readPointer(entity, gc::entityMover);
        void *target = gc::readPointer(mover, gc::moverTarget);
        bool isBoarding = gc::readByte(mover, gc::moverIsBoarding) != 0;
        bool isOtherCarrier = (carrier != nullptr) && target != carrier;
        if (!target || !isBoarding || isOtherCarrier)
            return nullptr;
        carrier = target;
    }
    return carrier;
}


// `isWithinBoardingDistance` tells whether `point` is closer to the carrier center than the
// distance at which the game boards a unit.
bool isWithinBoardingDistance(const void *carrier, V2 point) {
    float distance = gc::boardingRadiusFactor * gc::readFloat(carrier, gc::entityRadius);
    V2 offset = vecSub(gc::readEntityPosition(carrier), point);
    bool isWithin = vecLenSquared(offset) < squared(distance);
    return isWithin;
}


// `findChaseReason` returns why the game should drive the members of a boarding formation into
// the carrier from now on, or `nullptr` while the formation drives them.
const char *findChaseReason(const SquadSlot_ &Slot,
                            const sim::Squad_ &Squad,
                            span<void *const, sim::maxUnits> entities) {

    // The text goes to the log.
    bool isDriving = Squad.state == sim::SquadState::MOVING && !Squad.isRouteSearchPending;
    if (!Slot.isForming || !Slot.isBoarding || !isDriving)
        return nullptr;

    // Two squads that board one carrier would block each other if they parked around it.
    float endDistance = Squad.routeLength - sim::routeEndEpsilonM;
    if (Squad.anchorDistance < endDistance)
        return nullptr;

    // The carrier has left when it is out of boarding distance from the squad destination.
    const void *carrier = findBoardedCarrier(Squad, entities);
    if (carrier && !isWithinBoardingDistance(carrier, Squad.destination))
        return nullptr;
    return "reached the carrier";
}


// `replanCarrierChases`, a frame step, starts a route search to the carrier of each boarding
// formation once the carrier has left its route end. The game clock `clockSec` is only logged.
void replanCarrierChases(span<const SquadSlot_, sim::maxSquads> Slots,
                         span<void *const, sim::maxUnits> entities,
                         double clockSec) {

    // The formation follows a moving carrier instead of handing its members to the game chase.
    for (int i = 0; i < sim::SquadCount; i++) {
        bool isMoving = sim::Squads[i].state == sim::SquadState::MOVING;
        bool isDriving = isMoving && !sim::Squads[i].isRouteSearchPending;
        if (!Slots[i].isForming || !Slots[i].isBoarding || !isDriving)
            continue;
        const void *carrier = findBoardedCarrier(sim::Squads[i], entities);
        if (!carrier || isWithinBoardingDistance(carrier, sim::Squads[i].destination))
            continue;

        // At the route end, the squad would stand still. TODO: confirm why other replans wait.
        float endDistance = sim::Squads[i].routeLength - sim::routeEndEpsilonM;
        bool isAtRouteEnd = sim::Squads[i].anchorDistance >= endDistance;
        float sinceReplanSec = sim::NowSec - sim::Squads[i].recentCarrierReplanSec;
        if (!isAtRouteEnd && sinceReplanSec < sim::carrierReplanSec)
            continue;

        V2 carrierPos = gc::readEntityPosition(carrier);
        float distM = vecLen(vecSub(carrierPos, sim::Squads[i].destination));
        mod::writeLog("bridge: t %.1f boarding: squad %d plans a new route to its carrier, %.0f m "
                      "from the old route end",
                      clockSec, i, distM);

        // As a re-route, the search neither resets the anchor speed nor stamps move-ahead discs.
        sim::Squads[i].recentCarrierReplanSec = sim::NowSec;
        sim::Squads[i].destination = carrierPos;
        sim::Squads[i].isRerouting = true;
        sim::Squads[i].isMoveAheadReroute = false;
        sim::startRouteSearch(sim::Squads[i]);
    }
}


// `readGameState`, a frame step, copies the side, unit states, and formation type of each squad
// from the game, and ends the formations that the game takes back. `clockSec` is only logged.
void readGameState(span<SquadSlot_, sim::maxSquads> Slots,
                   span<RouteSearch_, sim::maxSquads> Searches,
                   span<void *const, sim::maxUnits> entities,
                   double clockSec) {

    // The side of each squad is its side toward the team of the first player squad.
    const void *playerTeam = nullptr;
    for (int i = 0; i < sim::SquadCount; i++) {
        const void *squad = Slots[i].squadObject;
        if (squad && !gc::isComputerSquad(squad)) {
            playerTeam = gc::getSquadTeamField(squad);
            break;
        }
    }
    bool isNewlyParked[sim::maxSquads] = {false};
    for (int i = 0; i < sim::SquadCount; i++) {
        const void *squad = Slots[i].squadObject;
        if (!squad)
            continue;
        int side = getSquadSide(squad, playerTeam);
        int firstIndex = sim::Squads[i].firstUnitIndex;
        int memberCount = sim::Squads[i].unitCount;
        for (int j = firstIndex; j < firstIndex + memberCount; j++) {
            const void *mover = gc::readPointer(entities[j], gc::entityMover);
            readUnitState(sim::Units[j], entities[j]);
            sim::Units[j].squadIndex = i;
            sim::Units[j].team = side;
            sim::Units[j].targetUnitIndex = findTargetUnitIndex(mover, entities);

            // In formation, the formation code sets both fields. TODO: confirm a read undoes it.
            if (Slots[i].isForming)
                continue;
            sim::Units[j].isStopped = gc::readByte(mover, gc::moverIsStopped) != 0;
            sim::Units[j].facing = V2{
                .x = gc::readFloat(mover, gc::moverFacingX),
                .y = gc::readFloat(mover, gc::moverFacingY),
            };
        }
        if (memberCount > 0)
            sim::Squads[i].unitType = sim::Units[firstIndex].type;
        sim::Squads[i].formationType = gc::readByte(squad, gc::squadFormationType);

        // While the game searches a route for the squad, its formation goes on.
        int gameState = gc::readInt(squad, gc::squadState);
        int orderState = Slots[i].isBoarding ? gc::squadStateBoarding : gc::squadStateMoving;
        bool isMovedByGame = gameState == orderState || gameState == gc::squadStateSearching;
        const char *reason = findChaseReason(Slots[i], sim::Squads[i], entities);
        if (reason)
            mod::writeLog("bridge: t %.1f boarding: squad %d %s, the game drives its %d units "
                          "outside the carrier to it",
                          clockSec, i, reason, memberCount);
        bool isKept = isMovedByGame && memberCount > 0 && reason == nullptr;
        if (Slots[i].isForming && !isKept) {
            stopForming(sim::Squads[i], Slots[i], Searches[i], gameState, clockSec);
            isNewlyParked[i] = memberCount > 0;
        }
    }
    // The re-routes wait until every unit has its position of the current frame.
    for (int i = 0; i < sim::SquadCount; i++) {
        if (isNewlyParked[i])
            coord::rerouteAroundParked(sim::Squads[i]);
    }
}


// `readParkingPositions` copies the final parking positions of a game squad into
// `parkingPos`, as x and y pairs, as many as fit, and returns their count.
int readParkingPositions(const void *squad, span<float> parkingPos) {
    const void *list = gc::readPointer(squad, gc::squadParkingList);
    if (!list)
        return 0;

    int maxCount = ssize(parkingPos) / 2;
    int count = 0;
    const void *node = gc::readPointer(list, gc::pointListHead);
    while (node && count < maxCount) {
        V2 position = V2{
            .x = gc::readFloat(node, gc::pointNodeX),
            .y = gc::readFloat(node, gc::pointNodeY),
        };
        sim::setPairPoint(parkingPos, count, position);
        count++;
        node = gc::readPointer(node, gc::pointNodeNext);
    }
    return count;
}


// `isAnyMemberChasing` tells whether a game mover of the squad, with the member entities in
// `entities`, has a target entity.
bool isAnyMemberChasing(const sim::Squad_ &Squad, span<void *const, sim::maxUnits> entities) {
    for (const void *entity : entities.subspan(Squad.firstUnitIndex, Squad.unitCount)) {
        const void *mover = gc::readPointer(entity, gc::entityMover);
        if (gc::readPointer(mover, gc::moverTarget))
            return true;
    }
    return false;
}


// `layOutBoardingPositions` lays out the final parking positions of a boarding squad around
// `center`, and returns their count, or 0 when not all fit.
int layOutBoardingPositions(const sim::Squad_ &Squad,
                            V2 center,
                            V2 facing,
                            span<float> parkingPositions) {

    // For a target entity, the game parking list still holds the positions of the previous order.
    const sim::UnitType_ *Type = sim::Units[Squad.firstUnitIndex].type;
    span<float> positions = parkingPositions.first(2 * Squad.unitCount);
    bool isLaidOut = gc::layOutFormation(center.x, center.y, facing.x, facing.y, Type->radius,
                                         Type->terrainClass, Squad.formationType, positions);
    int positionCount = isLaidOut ? Squad.unitCount : 0;
    return positionCount;
}


// `findGameMovementReason` returns why the game, not the formation code, should move `Squad` in
// the squad state `gameState` after a new order, or `nullptr` when the formation code can.
const char *findGameMovementReason(const sim::Squad_ &Squad,
                                   int gameState,
                                   int parkingCount,
                                   int routeCount,
                                   bool isBoarding,
                                   span<void *const, sim::maxUnits> entities) {

    // A boarding squad also chases a target, its carrier, but the formation code can move it.
    int orderState = isBoarding ? gc::squadStateBoarding : gc::squadStateMoving;
    if (gameState != orderState)
        return "squad not moving";
    if (Squad.unitCount == 0)
        return "no ground members";
    if (!isBoarding && isAnyMemberChasing(Squad, entities))
        return "target entity (attack or APC boarding)";
    if (parkingCount != Squad.unitCount || routeCount == 0)
        return "no route, or not one final parking position per member";
    return nullptr;
}


// `fillSquadRoute` gives a squad a route from its front unit through `routePoints`. With
// `--smoothroute`, it also moves `parkingPositions` away from parked units.
void fillSquadRoute(sim::Squad_ &Squad, span<const V2> routePoints, span<float> parkingPositions) {
    int count = ssize(routePoints);
    V2 destination = routePoints[count - 1];
    Squad.startPosition = sim::findClosestMember(Squad, destination).position;
    Squad.destination = destination;
    Squad.route[0] = Squad.startPosition;
    memcpy(&Squad.route[1], routePoints.data(), routePoints.size_bytes());
    Squad.routeCount = count + 1;

    // The shift runs first, because it leaves the shape of the formation unchanged.
    if (switches::IsSmoothRouteOn) {
        coord::shiftParkingPositions(Squad, parkingPositions);
        coord::freeParkingPositions(Squad, parkingPositions);
    }
}


// `setUpSquadRoute` gives a squad a route from its front unit through `routePoints`, then sets
// up the formation on it on this thread.
void setUpSquadRoute(sim::Squad_ &Squad,
                     span<const V2> routePoints,
                     span<float> parkingPositions) {

    fillSquadRoute(Squad, routePoints, parkingPositions);

    // Parked units are marked as blocked cells in the grid during the set-up only.
    coord::stampParked(Squad, Squad.startPosition, Squad.destination);
    form::setUp(Squad, parkingPositions, Squad.facing);
    coord::unstampParked();
}


// `cancelPendingRouteSearch` drops the pending route `Search` of the squad of `Slot` that the game
// moves. A squad that drives its old route keeps it; one that waits for its first route goes idle.
void cancelPendingRouteSearch(sim::Squad_ &Squad, SquadSlot_ &Slot, RouteSearch_ &Search) {
    if (!Squad.isRouteSearchPending)
        return;

    cancelRouteSearch(Squad, Search);
    if (Squad.state == sim::SquadState::SEARCHING) {
        Slot.isForming = false;
        Squad.state = sim::SquadState::IDLE;
    }
}


// `finishFrameSetUps`, a frame step, waits for the worker threads and completes the formation
// set-ups sent to them during the current frame, the first `setUpCount` of `SetUps`.
void finishFrameSetUps(span<form::ThreadedSetUp_, sim::maxSquads> SetUps, int &setUpCount) {
    if (setUpCount == 0)
        return;

    workers::waitForJobs();
    for (int i = 0; i < setUpCount; i++) {
        form::finishThreadedSetUp(SetUps[i]);
    }
    setUpCount = 0;
}


// `setUpOrderRoute` lays out the formation of `Squad` on the route of a new order and starts its
// move. A threaded set-up takes the entries `setUpCount` of `SetUps` and `StampBoxes`.
void setUpOrderRoute(sim::Squad_ &Squad,
                     SquadSlot_ &Slot,
                     span<form::ThreadedSetUp_, sim::maxSquads> SetUps,
                     span<sim::StampBox_, sim::maxSquads> StampBoxes,
                     int &setUpCount,
                     span<const V2> routePoints,
                     span<float> parkingPositions) {

    // Only route smoothing runs on worker threads; without it, the set-up stays on this thread.
    bool isThreaded = switches::IsSetUpThreadsOn && switches::IsSmoothRouteOn;
    if (isThreaded) {
        fillSquadRoute(Squad, routePoints, parkingPositions);

        // The worker reads copies, because the caller's array can be gone when the worker runs.
        copy_n(parkingPositions.begin(), 2 * Squad.unitCount, Squad.setUpParkingPositions);
        Squad.setUpFacing = Squad.facing;
        form::submitThreadedSmoothing(SetUps[setUpCount], StampBoxes[setUpCount], Squad);
        setUpCount++;
    } else {
        setUpSquadRoute(Squad, routePoints, parkingPositions);
    }
    Squad.state = sim::SquadState::MOVING;
    Slot.isForming = true;
}


// `finishRouteSearch` ends the route `Search` of `Squad` and sets up the route it found. Without
// a path around the parked squads, the game route `GameRoute` or the current route is used.
void finishRouteSearch(sim::Squad_ &Squad,
                       SquadSlot_ &Slot,
                       RouteSearch_ &Search,
                       const NewRoute_ &GameRoute,
                       span<form::ThreadedSetUp_, sim::maxSquads> SetUps,
                       span<sim::StampBox_, sim::maxSquads> StampBoxes,
                       int &setUpCount,
                       double clockSec,
                       bool isFound) {

    // One route point stays free for the start position that the set-up adds.
    float searchPath[2 * (sim::maxWaypoints - 1)];
    V2 routePoints[sim::maxWaypoints];
    int pointCount = 0;
    if (isFound)
        pointCount = gc::getSearchPath(Search.request, searchPath);
    for (int i = 0; i < pointCount; i++) {
        routePoints[i] = sim::getPairPoint(searchPath, i);
    }
    cancelRouteSearch(Squad, Search);

    // TODO: confirm why a re-route is set up on this thread instead of a worker thread.
    if (Search.isReroute) {
        if (pointCount > 0)
            setUpSquadRoute(Squad, span(routePoints, pointCount), Search.parkingPositions);
        else
            mod::writeLog("bridge: t %.1f re-route: squad %d found no path, its route is not "
                          "changed",
                          clockSec, Squad.index);
        Squad.isMoveAheadReroute = false;
        return;
    }
    span<const V2> route(GameRoute.points, GameRoute.count);
    if (pointCount > 0) {
        // The last route point is the order point, as in the game route.
        routePoints[pointCount - 1] = Search.destination;
        route = span<const V2>(routePoints, pointCount);
    }
    setUpOrderRoute(Squad, Slot, SetUps, StampBoxes, setUpCount, route, Search.parkingPositions);
}


// `stepRouteSearch` runs up to `maxSearchExpansions` more expansions of the route `Search` of
// `Squad`, around the stamped parked squads, and finishes it once it ends.
void stepRouteSearch(sim::Squad_ &Squad,
                     SquadSlot_ &Slot,
                     RouteSearch_ &Search,
                     const NewRoute_ &GameRoute,
                     span<form::ThreadedSetUp_, sim::maxSquads> SetUps,
                     span<sim::StampBox_, sim::maxSquads> StampBoxes,
                     int &setUpCount,
                     double clockSec) {

    Search.hasSteppedThisFrame = true;
    V2 from = Search.from;
    V2 to = Search.destination;
    coord::stampParkedForSearch(Squad, from, to);
    gc::SearchStatus status = gc::updateSearch(Search.request, sim::maxSearchExpansions);

    // A backward search follows a failed forward one, as in `mover::searchPath()`.
    bool mustStartBackward = status == gc::SearchStatus::FAILED && !Search.isBackward;
    if (mustStartBackward) {
        gc::startSearch(Search.request, gc::searchBackward, from.x, from.y, to.x, to.y,
                        Search.terrainClass, Search.cornerGap, routeSearchToleranceM);
        Search.isBackward = true;
    }
    coord::unstampParked();
    if (status == gc::SearchStatus::RUNNING || mustStartBackward)
        return;

    bool isFound = status == gc::SearchStatus::FOUND;
    finishRouteSearch(Squad, Slot, Search, GameRoute, SetUps, StampBoxes, setUpCount, clockSec,
                      isFound);
}


// `startSteppedRouteSearch` starts the route `Search` around parked squads from the front unit of
// `Squad` to `destination`, and takes its first step.
void startSteppedRouteSearch(sim::Squad_ &Squad,
                             SquadSlot_ &Slot,
                             RouteSearch_ &Search,
                             const NewRoute_ &GameRoute,
                             span<form::ThreadedSetUp_, sim::maxSquads> SetUps,
                             span<sim::StampBox_, sim::maxSquads> StampBoxes,
                             int &setUpCount,
                             double clockSec,
                             V2 destination,
                             span<const float> parkingPositions,
                             bool isReroute) {

    // The search is spread over frames, like the game squad search.
    cancelRouteSearch(Squad, Search);
    const sim::Unit_ &Front = sim::findClosestMember(Squad, destination);
    Search.from = Front.position;
    Search.terrainClass = Front.type->terrainClass;
    Search.cornerGap = mover::getCornerGap(Front);
    Search.destination = destination;
    Search.isReroute = isReroute;
    Search.isBackward = false;

    // The caller's array will be gone when a later frame sets up the formation.
    copy_n(parkingPositions.begin(), 2 * Squad.unitCount, Search.parkingPositions);

    bool hasOldRoute = Slot.isForming && Squad.state == sim::SquadState::MOVING;
    if (!hasOldRoute) {
        Squad.state = sim::SquadState::SEARCHING;
        for (sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
            Member.isStopped = true;
        }
    }
    Slot.isForming = true;
    Squad.isRouteSearchPending = true;

    // Stamps left in the grid between frames would block the line of sight of the game's aiming.
    gc::initSearch(Search.request);
    coord::stampParkedForSearch(Squad, Search.from, destination);
    gc::startSearch(Search.request, gc::searchForward, Search.from.x, Search.from.y, destination.x,
                    destination.y, Search.terrainClass, Search.cornerGap, routeSearchToleranceM);
    coord::unstampParked();
    stepRouteSearch(Squad, Slot, Search, GameRoute, SetUps, StampBoxes, setUpCount, clockSec);
}


// `startFormation`, a frame step, lets the formation code take over `Squad` in `Slot` on its new
// route `GameRoute`, unless `findGameMovementReason()` returns a reason.
void startFormation(sim::Squad_ &Squad,
                    SquadSlot_ &Slot,
                    RouteSearch_ &Search,
                    const NewRoute_ &GameRoute,
                    span<form::ThreadedSetUp_, sim::maxSquads> SetUps,
                    span<sim::StampBox_, sim::maxSquads> StampBoxes,
                    int &setUpCount,
                    double clockSec,
                    span<void *const, sim::maxUnits> entities) {

    Slot.hasNewRoute = false;
    Squad.isReverseOrder = Slot.isReversePending;
    Slot.isReversePending = false;

    float parkingPositions[2 * sim::maxMembers];

    V2 facing = V2{
        .x = gc::readFloat(Slot.squadObject, gc::squadFacingX),
        .y = gc::readFloat(Slot.squadObject, gc::squadFacingY),
    };

    const void *carrier =
        switches::IsFormationBoardingOn ? findBoardedCarrier(Squad, entities) : nullptr;
    bool isBoarding = carrier != nullptr;
    int parkingCount = 0;
    if (isBoarding)
        parkingCount = layOutBoardingPositions(Squad, gc::readEntityPosition(carrier), facing,
                                               parkingPositions);
    else
        parkingCount = readParkingPositions(Slot.squadObject, parkingPositions);

    bool isComputer = gc::isComputerSquad(Slot.squadObject);
    const char *source = isComputer ? "computer" : "player";
    int routeCount = GameRoute.count;
    int gameState = gc::readInt(Slot.squadObject, gc::squadState);
    const char *reason =
        findGameMovementReason(Squad, gameState, parkingCount, routeCount, isBoarding, entities);
    if (reason) {
        cancelPendingRouteSearch(Squad, Slot, Search);

        // Repeats would fill the log: the computer player orders some standing squads each frame.
        bool isLoggedRepeat =
            reason == Slot.loggedGameMovementReason && gameState == Slot.loggedGameState;
        if (!isLoggedRepeat)
            mod::writeLog("bridge: t %.1f order: squad %d (%s), game movement: %s (game state %d)",
                          clockSec, Squad.index, source, reason, gameState);
        Slot.loggedGameMovementReason = reason;
        Slot.loggedGameState = gameState;
        return;
    }
    // A later order left to the game movement is then logged again.
    Slot.loggedGameMovementReason = nullptr;

    // A member that joins during the route search needs another set-up, so its mark must stay.
    Slot.isRefilled = false;

    // With the trial times reset, the squad can try a pass at once, without the retry interval.
    Squad.isRerouting = false;
    Squad.isSettled = false;
    ranges::fill(Squad.areParkingSquadsAvoided, false);
    ranges::fill(Squad.areMovingSquadsAvoided, false);
    ranges::fill(Squad.squadsRecentYieldSec, -tuning::largeValue);
    Squad.recentPassTrialSec = -tuning::largeValue;
    Squad.recentCarrierReplanSec = -tuning::largeValue;
    Squad.isMoveAheadReroute = false;
    Squad.yieldSpeedCap = tuning::noLimit;
    Squad.yieldToIndex = sim::noSquad;

    Squad.facing = facing;
    Slot.isBoarding = isBoarding;
    if (isBoarding)
        mod::writeLog("bridge: t %.1f order: squad %d (%s) boards a carrier in formation",
                      clockSec, Squad.index, source);

    // With `--smoothroute`, a route around parked squads replaces the game route.
    if (switches::IsSmoothRouteOn && routeCount > 0) {
        V2 destination = GameRoute.points[routeCount - 1];
        startSteppedRouteSearch(Squad, Slot, Search, GameRoute, SetUps, StampBoxes, setUpCount,
                                clockSec, destination, parkingPositions, false);
        return;
    }
    setUpOrderRoute(Squad, Slot, SetUps, StampBoxes, setUpCount,
                    span(GameRoute.points, routeCount), parkingPositions);
}


// `clearStampLeaks`, a frame step, logs the stamp calls that replaced stamps still in the grid,
// and restores the cells still stamped at the start of a frame. `clockSec` is only logged.
void clearStampLeaks(double clockSec) {
    coord::UndoLog_ Counts = coord::takeStampCounts();
    if (Counts.nestedCount > 0)
        mod::writeLog("bridge: t %.1f stamp leak: %d stamp calls replaced stamps that were still "
                      "in the grid",
                      clockSec, Counts.nestedCount);

    // Stamps left in the game grid would block the line of sight of the game's aiming.
    if (Counts.count > 0) {
        mod::writeLog("bridge: t %.1f stamp leak: %d stamped cells were still in the grid, "
                      "restored",
                      clockSec, Counts.count);
        coord::unstampParked();
    }
}


// `beginFrame`, the frame step that runs the others, updates the pathfinding state once per game
// frame, before any formation member moves. `clockSec` is the game clock of the frame.
void beginFrame(double clockSec) {
    sim::TickSec = gc::readFrameSec();
    sim::NowSec += sim::TickSec;
    clearStampLeaks(clockSec);

    // Each route search takes at most one step per frame.
    for (int i = 0; i < sim::maxSquads; i++) {
        RouteSearches[i].hasSteppedThisFrame = false;

        // The game updates no squad that it destroyed, nor any squad once the mission ends.
        bool isStale = SquadSlots[i].squadObject != nullptr && !SquadSlots[i].wasUpdated;
        if (isStale)
            freeSquadSlot(sim::Squads[i], SquadSlots[i], RouteSearches[i]);
    }
    layOutUnits(SquadSlots, UnitEntities, NewUnits);
    readGameState(SquadSlots, RouteSearches, UnitEntities, clockSec);

    // After the new orders, it could set up a squad whose set-up still runs on a worker thread.
    replanCarrierChases(SquadSlots, UnitEntities, clockSec);

    // All new formations are set up before the squads are coordinated with each other.
    for (int i = 0; i < sim::SquadCount; i++) {
        if (SquadSlots[i].hasNewRoute)
            startFormation(sim::Squads[i], SquadSlots[i], RouteSearches[i], NewRoutes[i],
                           ThreadedSetUps, SetUpStampBoxes, ThreadedSetUpCount, clockSec,
                           UnitEntities);
    }

    // A search that started in the current frame has taken its first step already.
    for (int i = 0; i < sim::SquadCount; i++) {
        bool isStepDue =
            sim::Squads[i].isRouteSearchPending && !RouteSearches[i].hasSteppedThisFrame;
        if (isStepDue)
            stepRouteSearch(sim::Squads[i], SquadSlots[i], RouteSearches[i], NewRoutes[i],
                            ThreadedSetUps, SetUpStampBoxes, ThreadedSetUpCount, clockSec);
    }
    finishFrameSetUps(ThreadedSetUps, ThreadedSetUpCount);

    coord::coordinateSquads();
    for (int i = 0; i < sim::SquadCount; i++) {
        // The pending search will replace the old route, which needs no arrival check or re-route.
        bool isPending = sim::Squads[i].isRouteSearchPending;
        bool isDriving = !isPending || sim::Squads[i].state == sim::SquadState::MOVING;
        if (SquadSlots[i].isForming && isDriving)
            form::advanceAnchor(sim::Squads[i]);
        if (SquadSlots[i].isForming && !isPending) {
            coord::updateSettled(sim::Squads[i]);
            coord::avoidParkingAhead(sim::Squads[i]);
            coord::avoidMovingAhead(sim::Squads[i]);
        }
        // `bridge::noteSquadUpdate()` sets it again for each squad that the game still updates.
        SquadSlots[i].wasUpdated = false;
    }
}


// `beginFrameIfNew` calls `beginFrame()` on the first hook call of each game frame, which it
// detects by a change of the game clock from `frameClockSec`, the clock of the previous frame.
void beginFrameIfNew(double &frameClockSec) {
    // Without a settings object, nothing happens.
    if (!gc::readSettings())
        return;

    double clockSec = gc::readGameClockSec();
    if (clockSec == frameClockSec)
        return;

    frameClockSec = clockSec;
    beginFrame(clockSec);
}


// `isRepeatedOrder` tells whether a new order sends the squad of `Slot` in formation to its
// current destination again, within `repeatedOrderM`, with its pending route `Search`.
bool isRepeatedOrder(const sim::Squad_ &Squad,
                     const SquadSlot_ &Slot,
                     const RouteSearch_ &Search,
                     V2 destination) {

    // After a refill, only a new set-up adds the new member to the formation.
    if (!Slot.isForming || Slot.isRefilled)
        return false;

    // Repeats of computer orders would restart the search if compared with the old destination.
    V2 currentDestination = Squad.destination;
    if (Squad.isRouteSearchPending)
        currentDestination = Search.destination;
    V2 offset = vecSub(destination, currentDestination);
    bool isRepeated = vecLenSquared(offset) < squared(repeatedOrderM);
    return isRepeated;
}


// `moveFormationMember` replaces the game mover tick of a formation member: the formation code
// sets velocity, stop state, and steering, and the game turn, friction, and integration move it.
void moveFormationMember(void *mover, const void *entity, int index) {
    // The base game avoidance counts down here, as in the game mover tick.
    int ticksLeft = gc::readInt(mover, gc::moverAvoidTicksLeft) - 1;
    gc::writeInt(mover, gc::moverAvoidTicksLeft, max(ticksLeft, 0));
    gc::applyPendingVelocity(mover);

    // The game skips the steering while the active byte is 0 (inferred).
    if (gc::readByte(entity, gc::entityIsActive) != 0) {
        readUnitState(sim::Units[index], entity);
        float steering = 0;
        if (sim::Units[index].isStopped)
            steering = form::stepAsideForMembers(index);
        else
            steering = form::steerMember(index);
        gc::writeFloat(mover, gc::moverVelocityX, sim::Units[index].velocity.x);
        gc::writeFloat(mover, gc::moverVelocityY, sim::Units[index].velocity.y);
        gc::writeByte(mover, gc::moverIsStopped, sim::Units[index].isStopped ? 1 : 0);

        // The game turns a stopped unit to its mover facing, which holds the order facing.
        if (sim::Units[index].isReversing) {
            gc::writeFloat(mover, gc::moverFacingX, sim::Units[index].facing.x);
            gc::writeFloat(mover, gc::moverFacingY, sim::Units[index].facing.y);
        }
        gc::turnMover(mover, steering);
    }
    // The unit state is read again; the formation code then sees where the game moved it.
    gc::applyFriction(mover);
    gc::integrateMover(mover);
    readUnitState(sim::Units[index], entity);
}


// `cancelTeleport` puts the entity of `Unit` back where it stood at the previous check, if it
// moved more than `teleportStepM` since that check, and records the position for the next check.
void cancelTeleport(sim::Unit_ &Unit, void *entity, double clockSec, float &lastLogSec) {
    V2 position = gc::readEntityPosition(entity);
    if (Unit.hasGuardPosition) {
        V2 step = vecSub(position, Unit.guardPosition);
        if (vecLenSquared(step) > squared(sim::teleportStepM)) {
            gc::writeFloat(entity, gc::entityX, Unit.guardPosition.x);
            gc::writeFloat(entity, gc::entityY, Unit.guardPosition.y);
            position = Unit.guardPosition;

            // At most one log line per interval; a unit that kept jumping would fill the log.
            if (sim::NowSec - lastLogSec >= teleportLogIntervalSec) {
                lastLogSec = sim::NowSec;
                mod::writeLog("bridge: t %.1f teleport guard: a unit moved %.1f m in one tick, "
                              "moved back",
                              clockSec, vecLen(step));
            }
        }
    }
    Unit.guardPosition = position;
    Unit.hasGuardPosition = true;
}


// `boardCarrierIfClose` boards a formation member into its alive, close target carrier and tells
// whether it did, copying the mover update test (0x50f5df to 0x50f652) that members skip.
bool boardCarrierIfClose(const void *mover, void *entity) {
    void *carrier = gc::readPointer(mover, gc::moverTarget);
    void *session = gc::findServerSession();
    bool isActive = gc::readByte(entity, gc::entityIsActive) != 0;
    if (!carrier || !session || !isActive)
        return false;

    bool isAlive = gc::readByte(carrier, gc::entityIsAlive) != 0;
    if (!isAlive || !isWithinBoardingDistance(carrier, gc::readEntityPosition(entity)))
        return false;

    gc::boardMember(entity, carrier, session);
    return true;
}


// `hookHoverTick` replaces the hover mover tick of Order and Phoenix vehicles, as the loader hook
// replaces the base mover tick (0x50e5b0); otherwise the game would keep moving hover squads.
void __thiscall hookHoverTick(void *mover) {
    // The lean copy of the hover tick can be skipped, because the hover integration overwrites it.
    if (!bridge::tickFormationMover(mover))
        Orig.hoverTick(mover);
}


// `storeBlockedDiscs` copies the records of the ground discs blocked under called dropships to the
// process heap, with the address in an environment variable: the core unload empties them.
void storeBlockedDiscs() {
    // Without a map, the copy would be restored at the next map load, into another grid.
    if (maps::getMapName()[0] == 0)
        return;

    span<std::byte> table = maps::getBlockedDiscTable();
    void *allocation = HeapAlloc(GetProcessHeap(), 0, sizeof(KeptDiscTable_) + table.size());
    auto Copy = static_cast<KeptDiscTable_ *>(allocation);
    if (!Copy) {
        mod::writeLog("bridge: no memory to keep the blocked ground records across the "
                      "core reload");
        return;
    }
    Copy->byteCount = ssize(table);
    memcpy(Copy->bytes, table.data(), table.size());

    // The address is stored as text, since environment variables hold strings.
    char text[addressTextSize];
    snprintf(text, sizeof text, "%p", static_cast<void *>(Copy));
    SetEnvironmentVariableA(keptDiscsVariable, text);
}


// `restoreBlockedDiscs` moves the copy that `storeBlockedDiscs` made before a core reload into the
// disc records, and frees it. Only the first map load after a reload finds a copy.
void restoreBlockedDiscs() {
    char text[addressTextSize];
    int length = static_cast<int>(GetEnvironmentVariableA(keptDiscsVariable, text, sizeof text));
    if (length == 0 || length >= addressTextSize)
        return;

    // Cleared first, so that a later map load cannot find the address of the freed copy.
    SetEnvironmentVariableA(keptDiscsVariable, nullptr);
    void *address = nullptr;
    if (sscanf(text, "%p", &address) != 1 || !address)
        return;
    auto Copy = static_cast<KeptDiscTable_ *>(address);

    // A copy from a core built with another table layout would be misread; it is dropped.
    span<std::byte> table = maps::getBlockedDiscTable();
    bool isSameLayout = Copy->byteCount == ssize(table);
    if (isSameLayout)
        memcpy(table.data(), Copy->bytes, table.size());
    HeapFree(GetProcessHeap(), 0, Copy);
    mod::writeLog("bridge: blocked ground records %s after the core load",
                  isSameLayout ? "restored" : "dropped (other layout)");
}

}        // --------------------- END namespace ---------------------


// The formation code shares this state, and sim.h declares it.
constinit sim::Unit_ sim::Units[sim::maxUnits] = {};
constinit sim::Squad_ sim::Squads[sim::maxSquads] = {};
constinit float sim::NowSec = 0;
constinit float sim::TickSec = 0;
constinit int sim::UnitCount = 0;
constinit int sim::SquadCount = 0;
constinit sim::AvoidMode sim::ActiveAvoidMode = sim::AvoidMode::COORD;


// `bridge::start` allocates the lane buffers when the core DLL loads.
void bridge::start() {
    form::allocateLanes();
}


// `sim::startRouteSearch` starts a search over frames for a route around parked units to the
// destination of a moving squad. Without a path or parking positions, its route is not changed.
void sim::startRouteSearch(sim::Squad_ &Squad) {
    // A re-route would throw away the new route that a pending route search is finding.
    if (Squad.isRouteSearchPending)
        return;

    form::noteRerouteAnchor(Squad);
    int slotIndex = Squad.index;
    float parkingPositions[2 * sim::maxMembers];
    int parkingCount = 0;
    if (SquadSlots[slotIndex].isBoarding)
        parkingCount =
            layOutBoardingPositions(Squad, Squad.destination, Squad.facing, parkingPositions);
    else
        parkingCount = readParkingPositions(SquadSlots[slotIndex].squadObject, parkingPositions);
    if (parkingCount != Squad.unitCount)
        return;

    startSteppedRouteSearch(Squad, SquadSlots[slotIndex], RouteSearches[slotIndex],
                            NewRoutes[slotIndex], ThreadedSetUps, SetUpStampBoxes,
                            ThreadedSetUpCount, LastClockSec, Squad.destination, parkingPositions,
                            true);
}


// `bridge::isMissionRunning` returns whether a squad update happened within the last
// `missionUpdateMs`, which marks a running mission.
bool bridge::isMissionRunning() {
    DWORD sinceUpdateMs = GetTickCount() - LastSquadUpdateTicks;
    bool isRunning = LastSquadUpdateTicks != 0 && sinceUpdateMs < missionUpdateMs;
    return isRunning;
}


// `bridge::noteSquadUpdate` runs before the game updates a squad. It begins a new frame when
// needed, gives a new squad a slot, and marks the squad as still present.
void bridge::noteSquadUpdate(void *squad) {
    LastSquadUpdateTicks = GetTickCount();
    beginFrameIfNew(LastClockSec);
    int slotIndex = findOrAddSquadSlot(squad, SquadSlots);
    if (slotIndex >= 0)
        SquadSlots[slotIndex].wasUpdated = true;
}


// `bridge::noteSquadRefilled` marks the slot of a squad that got a new member.
// `startFormation()` clears the mark.
void bridge::noteSquadRefilled(const void *squad) {
    int slotIndex = findSquadSlot(squad, SquadSlots);
    if (slotIndex >= 0)
        SquadSlots[slotIndex].isRefilled = true;
}


// `bridge::noteRoute` runs after the game gives a mover of the squad a route. It stores the route
// for `startFormation()` at the next frame, unless the order repeats the current one.
void bridge::noteRoute(void *squad, const void *routeList) {
    int slotIndex = findOrAddSquadSlot(squad, SquadSlots);
    if (slotIndex < 0)
        return;

    // One entry stays free for the start position that `fillSquadRoute()` adds.
    int count = 0;
    const void *node = gc::readPointer(routeList, gc::pointListHead);
    while (node && count < sim::maxWaypoints - 1) {
        NewRoutes[slotIndex].points[count] = V2{
            .x = gc::readFloat(node, gc::pointNodeX),
            .y = gc::readFloat(node, gc::pointNodeY),
        };
        count++;
        node = gc::readPointer(node, gc::pointNodeNext);
    }
    // A pending search that fails uses the stored route, also after a repeated order.
    NewRoutes[slotIndex].count = count;

    // For a repeated order, the current formation is not started again.
    if (count > 0 &&
        isRepeatedOrder(sim::Squads[slotIndex], SquadSlots[slotIndex], RouteSearches[slotIndex],
                        NewRoutes[slotIndex].points[count - 1])) {
        bool isComputer = gc::isComputerSquad(squad);
        if (!SquadSlots[slotIndex].hasLoggedRepeat)
            mod::writeLog("bridge: t %.1f order: repeat for squad %d (%s), formation not "
                          "restarted",
                          LastClockSec, slotIndex, isComputer ? "computer" : "player");
        SquadSlots[slotIndex].hasLoggedRepeat = true;
        return;
    }
    SquadSlots[slotIndex].hasNewRoute = true;
    SquadSlots[slotIndex].hasLoggedRepeat = false;
}


// `bridge::tickFormationMover` replaces the game mover tick: it moves the mover and returns true
// for an entity in a formation, else false, so that the game tick runs.
bool bridge::tickFormationMover(void *mover) {
    beginFrameIfNew(LastClockSec);
    void *entity = gc::readPointer(mover, gc::moverEntity);
    int unitIndex = findUnitIndex(entity, UnitEntities);
    if (unitIndex < 0)
        return false;

    cancelTeleport(sim::Units[unitIndex], entity, LastClockSec, LastTeleportLogSec);
    int squadIndex = sim::Units[unitIndex].squadIndex;
    if (!SquadSlots[squadIndex].isForming)
        return false;

    // The game tick would board the unit a second time in the current frame.
    if (SquadSlots[squadIndex].isBoarding && boardCarrierIfClose(mover, entity)) {
        mod::writeLog("bridge: t %.1f boarding: a unit of squad %d boarded in formation",
                      LastClockSec, squadIndex);
        return true;
    }
    // Marked as stopped, the squad would turn idle, and the computer player would order it again.
    if (sim::Squads[squadIndex].isRouteSearchPending &&
        sim::Squads[squadIndex].state == sim::SquadState::SEARCHING) {
        gc::writeFloat(mover, gc::moverVelocityX, 0);
        gc::writeFloat(mover, gc::moverVelocityY, 0);
        gc::writeByte(mover, gc::moverIsStopped, 0);
        return true;
    }
    moveFormationMember(mover, entity, unitIndex);
    return true;
}


// `bridge::installHoverTickHook` hooks the hover mover tick. The hook lives in the core rather
// than the loader: the loader stays unchanged, and cores can then reload during a game.
void bridge::installHoverTickHook(api::InstallHookFunction installGameHook) {
    Orig.hoverTick = mod::installTypedHook<&hookHoverTick>(
        installGameHook, gc::hoverMoverTickAddress, gc::hoverMoverTickStolenBytes);
    if (!Orig.hoverTick)
        mod::writeLog("bridge: hook of the hover mover tick failed: the game moves hover units");
}


// `bridge::noteMoveOrder` records whether the next formation of a squad drives in reverse. Only
// player orders can be reverse orders.
void bridge::noteMoveOrder(void *squad, bool isReverseOrder) {
    int slotIndex = findOrAddSquadSlot(squad, SquadSlots);
    if (slotIndex < 0)
        return;

    bool isPlayerOrder = !gc::isComputerSquad(squad);
    SquadSlots[slotIndex].isReversePending = isReverseOrder && isPlayerOrder;
}


// `bridge::getGameSquad` returns the game squad in a slot, or `nullptr` for a free slot.
const void *bridge::getGameSquad(int slotIndex) {
    return SquadSlots[slotIndex].squadObject;
}


// `bridge::noteSquadDestroyed` frees the slot of a game squad before the game destroys it.
// Otherwise, the bridge would keep reading the freed squad object.
void bridge::noteSquadDestroyed(void *squad) {
    int slotIndex = findSquadSlot(squad, SquadSlots);
    if (slotIndex >= 0)
        freeSquadSlot(sim::Squads[slotIndex], SquadSlots[slotIndex], RouteSearches[slotIndex]);
}


// `bridge::stop` ends the route searches before a core reload, stops every formation member in
// place, so that the game sees it arrive instead of taking over, and stores the blocked discs.
void bridge::stop() {
    for (int i = 0; i < sim::maxSquads; i++) {
        cancelRouteSearch(sim::Squads[i], RouteSearches[i]);
        if (!SquadSlots[i].squadObject || !SquadSlots[i].isForming)
            continue;

        // `UnitEntities` could still hold a unit that was destroyed during the previous frame.
        for (void *entity : gc::getSquadMembers(SquadSlots[i].squadObject)) {
            if (!isGroundEntity(entity))
                continue;

            // The entity stores its x and y coordinates next to each other, as a game point.
            const void *position = gc::getFieldAddress(entity, gc::entityX);
            gc::stopMover(gc::readPointer(entity, gc::entityMover), position);
        }
        mod::writeLog("bridge: squad %d: stopped for the core reload", i);
    }
    storeBlockedDiscs();
}


// `bridge::noteMapLoaded` clears all squads and units after the game loads the grid of a new map,
// and selects the clearance data of that map.
void bridge::noteMapLoaded(const char *name) {
    for (int i = 0; i < sim::maxSquads; i++) {
        freeSquadSlot(sim::Squads[i], SquadSlots[i], RouteSearches[i]);
    }
    sim::UnitCount = 0;
    sim::SquadCount = 0;
    LastClockSec = -1;

    // The game could reuse the address of a type object. TODO: confirm when it frees them.
    UnitTypeCache.count = 0;
    maps::selectMapClearance(name);
    mod::writeLog("bridge: map %s loaded", name);

    // `maps::selectMapClearance` clears the disc records, which a restore before it would lose.
    restoreBlockedDiscs();
}
