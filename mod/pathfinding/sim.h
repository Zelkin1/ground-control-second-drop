// This header declares the shared state and helpers of the pathfinding code, for the game mod
// (built with `GCSD` defined) and for builds outside mod/: the unit and squad records, grid
// helpers, and the movement, parking, and map functions. The vector helpers are declared in
// vector.h, and the unit and squad limits, the on/off switches, and the map discs in
// pathfinding.h.
#pragma once

#include <cstdint>
#include <cmath>
#include <optional>
#include <span>

#include "gc_path_search.h"
#include "pathfinding.h"
#include "fast_math.h"

namespace sim {

constexpr int maxMembers = 16;        // the game squads have up to 12 members
constexpr int maxWaypoints = 4096;
// 1 in the mod, where the game mover holds the waypoints of its unit.
#ifdef GCSD
constexpr int maxUnitWaypoints = 1;
#else
constexpr int maxUnitWaypoints = maxWaypoints;
#endif
constexpr int maxDetourPoints = 16;
constexpr int maxMoveAheadStamps = 128;
// The final route points of longer re-route tails are dropped.
constexpr int maxRerouteTailPoints = 512;
// Anchor distance from the route end that counts as at the end. TODO: confirm why not 0.
constexpr float routeEndEpsilonM = 0.01f;
// Value of `Squad.startTimeSec` until the squad starts its move after an order.
constexpr float notStartedSec = -1.0f;
// Reach distances of a unit: a waypoint within the reach counts as reached.
constexpr float stopReachM = 7.0f;        // at the start, and again once the squad arrives
constexpr float midReachM = 1.0f;         // for the waypoints before the last one
// Start value of `Unit.waitSec` at an order, below the -2 s of a recent wait in the game.
constexpr float waitTimerAtOrderSec = -3.0f;
constexpr int noBlocker = -1;
constexpr int noTargetUnit = -1;
constexpr int noSquad = -1;
// Terrain classes of the ground units, which tell infantry from vehicles.
constexpr int vehicleTerrainClass = 1;
constexpr int infantryTerrainClass = 2;
// Fraction of the top speed while driving backward, applied at each top speed update.
constexpr float reverseSpeedFraction = 0.4f;
// Shortest time between two new routes toward a carrier. TODO: confirm why 1 s.
constexpr float carrierReplanSec = 1.0f;
// Longest move in one tick that the teleport guard lets through.
constexpr float teleportStepM = 20.0f;

// Movement values of one unit type, as the game defines them.
struct UnitType_ {
    const char *name;
    float radius;
    float topSpeed;
    float acceleration;
    float friction;          // speed lost per second to friction
    float turnRate;          // radians per second at full steering
    float closeRange;        // the base game mover changes its throttle
                             // and steering below this waypoint distance
    int terrainClass;        // highest grid cell value the unit drives on
    int unitsPerSquad;
    Faction faction;
};

// State of one unit.
struct Unit_ {
    // Identity and motion; the mod reads most of these fields from the game.
    const UnitType_ *type;
    int squadIndex;
    int team;
    int targetUnitIndex;        // unit to board, or `noTargetUnit`
    bool isCarried;             // rides inside a carrier
    V2 position;
    V2 heading;        // (sin `angle`, cos `angle`), length 1
    V2 velocity;
    bool isReversing;                // drives backward, rear first
    bool isAligningToReverse;        // turns on the spot until its rear points
                                     // along its way
    float baseTopSpeed;              // top speed without speed effects
    float topSpeed;                  // current top speed, after speed effects
    float acceleration;
    float angle;                 // radians, clockwise from the +y axis
    float recentTurnRate;        // signed, of the most recent turn; 0 in the mod
    // Base game waypoint following and avoidance.
    V2 waypoint;                                // current waypoint
    V2 laterWaypoints[maxUnitWaypoints];        // waypoints after `waypoint`
    int laterWaypointCount;
    float reach;            // reach of the current waypoint
    float reachLast;        // reach of the last waypoint
    float reachMid;         // reach of the waypoints before the last one
    bool isLastWaypoint;
    bool isStopped;
    bool isReorienting;           // turns toward its waypoint before it drives
    int lookAheadPhase;           // step in the cycle of sight checks on the
                                  // waypoints ahead
    int avoidTicks;               // ticks left for the unit to avoid others
    int avoidanceTurnSide;        // 0: left, 1: right
    int blockerIndex;             // unit that blocks the way, or `noBlocker`
    float waitSec;                // waits while above 0, then counts on down
    float sideCooldownSec;        // time until a terrain slide may switch the
                                  // avoidance turn side again
    V2 waitHeading;               // heading held while the unit waits
    V2 facing;                    // final facing at the destination
    // Measurements for the result table and trace of test runs, in builds outside mod/.
    bool wasFast;        // has driven fast since the most recent counted stop
    int stopCount;
    int waitCount;
    float slowSec;
    float stuckSec;
    float travelSec;
    float slowRunSec;        // length of the current slow stretch
    float topSpeedSec;
    V2 startPosition;
    float previousAngle;
    float turnOnSpotSec;
    bool isTurningOnSpot;        // always false in the mod
    float avoidanceTurnSec;
    bool isAvoidanceTurning;
    float inTerrainSec;
    bool isTerrainSliding;
    int terrainSlideCount;
    bool wasTerrainSliding;
    bool isInContact;
    bool isOrcaAvoiding;
    bool wasOrcaAvoiding;
    float orcaAvoidanceSec;
    int avoidanceOnsetCount;
    int ownBumpCount;                      // new touches with units of its own squad
    int otherBumpCount;                    // new touches with units of other squads
    bool areUnitsTouched[maxUnits];        // touch state with each unit of a higher index
    // Formation driving and neural pathing.
    V2 parkingPosition;        // final parking position of the current order
    float targetSpeed;
    V2 targetDirection;
    float orcaWaitSec;                 // how long the unit has waited for others while avoiding
    float avoidanceOffSec;             // avoidance is off while above 0, after a long wait
    bool hasSteppedAside;              // moved aside for squad members while stopped
    V2 slotOffset;                     // slot relative to the anchor: x to the right, y ahead
    float anchorToSlotDistance;        // route distance from the squad anchor back to
                                       // the slot of the unit
    int columnPosition;                // place of the unit in column formation
    V2 startOffset;                    // offset of the unit from its slot at the start
    float routeProgress;               // distance along the squad route reached by the
                                       // unit
    // Detour around blocking terrain, and the progress check that starts one.
    V2 detourPoints[maxDetourPoints];
    int detourPointCount;
    int detourPointIndex;
    float detourSec;                 // time since the detour started
    V2 progressCheckPosition;        // unit position at the most recent check
    float progressCheckSec;          // time since that check
    // Teleport guard of the mod, unused in builds outside mod/.
    V2 guardPosition;        // position at the most recent guard check, restored after a move
                             // longer than `teleportStepM`
    bool hasGuardPosition;
};

// Squad states; 13 matches the game state of a squad whose path search still runs.
enum class SquadState {
    IDLE = 0,
    MOVING = 1,
    ARRIVED = 2,
    DENIED = 3,        // the order failed: no path or no parking layout
    SEARCHING = 13,
};

// State of one squad, whose members are the `unitCount` units from `firstUnitIndex` on.
struct Squad_ {
    // Members and order.
    const UnitType_ *unitType;
    int firstUnitIndex;
    int formationType;
    int index;
    int unitCount;
    V2 facing;              // final facing of the order
    V2 layoutFacing;        // final facing of the most recent parking layout
    V2 destination;
    V2 startPosition;
    bool isReversing;           // drives its route backward
    bool isReverseOrder;        // the order asks for a backward move
    SquadState state;
    // Route search, re-routes, and route set-up.
    bool isBackwardSearch;        // the path search runs from the destination to the start
    bool isRerouting;
    V2 rerouteAnchor;
    bool hasRerouteAnchor;
    V2 rerouteTailPoints[maxRerouteTailPoints];        // old route points from the rearmost member
                                                       // to the re-route anchor (`--smoothroute`)
    int rerouteTailPointCount;                         // 0 when the re-route keeps no tail
    float rerouteTailLengthM;                          // old route length of the tail
    bool hasRerouteTail;                            // the set-up has put the tail in front of the
                                                    // new route
    bool areParkingSquadsAvoided[maxSquads];        // per parked squad: this squad has re-routed
                                                    // around the place where that squad parks
    bool areMovingSquadsAvoided[maxSquads];         // per moving squad: a re-route around it was
                                                    // tried
    bool isMoveAheadReroute;
    float oldRouteArrivalSec;        // predicted arrival time without the re-route on trial
    // Discs that a move-ahead re-route blocks in the grid.
    int moveAheadStampCount;
    V2 moveAheadStampCenters[maxMoveAheadStamps];
    float moveAheadStampRadii[maxMoveAheadStamps];             // for the route search
    float moveAheadSetUpStampRadii[maxMoveAheadStamps];        // for the route set-up
    float yieldSpeedCap;                          // top speed while yielding, else `form::noLimit`
    float yieldHoldEndSec;                        // moment when that cap is predicted to end
    int yieldToIndex;                             // squad this squad slows down for, or
                                                  // `noSquad`
    float squadsRecentYieldSec[maxSquads];        // per passing squad: most recent time this
                                                  // squad slowed down for that squad
    float recentPassTrialSec;                     // time of the most recent pass trial
    float recentCarrierReplanSec;                 // time of the most recent new route toward the
                                                  // carrier, with `--formationboarding`
    bool isSettled;                               // at the route end, with all members parked
    float startTimeSec;
    bool isRouteSearchPending;        // a route search around parked squads runs over frames
                                      // before the set-up (bridge.cpp)
    float setUpParkingPositions[2 * maxMembers];        // x, y pairs, for the route set-up
    V2 setUpFacing;                                     // final facing, for the route set-up
    bool isFlipped;        // toggles when the order facing turns by more
                           // than 90 degrees; outside the formation modes,
                           // members then take the parking positions in
                           // reverse order
    gc::SearchRequest_ search;
    float stragglerSec;        // time left for the last member to stop; below 0 when off
    float orderTimeSec;
    float arriveTimeSec;
    // Measurements for the result table of test runs, in builds outside mod/.
    float spreadReference;        // spread of the final parking positions,
                                  // subtracted from the measured spread
    float maxSpread;
    float spreadSum;
    int spreadCount;
    int crossingCount;        // member pairs with crossing straight ways
    // Route, as changed by the set-up.
    V2 route[maxWaypoints];
    int routeCount;
    int leadInPointCount;        // `--smoothdriving` turn points at the route start
    float routePointsDistance[maxWaypoints];        // distance along the route to each route point
    float routeLength;
    // Formation anchor and slots.
    float anchorDistance;             // distance along the route reached by the anchor
    float anchorStartDistance;        // anchor route distance at the set-up; above 0
                                      // on a re-route tail
    float anchorSpeed;
    float waitedSec;           // how long the anchor has waited for lagging members
    float ignoreLagSec;        // lag is ignored while above 0, after a long wait
    float swapSec;             // time until the next slot swap check
    int swapCount;
    bool hasFinalSwap;
    V2 finalFacing;
    int crossSectionCount;        // lane cross sections along the route (lanes.cpp)
    bool isInColumn;
    bool isReforming;        // returns from column to square formation
    // Coordination between squads.
    float speedCap;                     // cap in the current tick, from `yieldSpeedCap`
    float speedCapWaitSec;              // how long the cap has held the squad almost still
    float ignoreCoordinationSec;        // coordination is suspended while above 0
};

// Avoidance modes of the units.
enum class AvoidMode {
    ORIGINAL,        // base game behavior
    FORM,            // formation driving of the mod
    COORD,           // formation driving plus the coordination between squads
    COUNT,
};

// Bounding box of the cells that the current thread has stamped, in cell coordinates.
struct StampBox_ {
    bool hasCells;
    int minX;
    int minY;
    int maxX;
    int maxY;
};

// All units and squads. The members of each squad have consecutive unit indexes.
extern Unit_ Units[maxUnits];
extern Squad_ Squads[maxSquads];

extern int UnitCount;
extern int SquadCount;
extern float NowSec;         // time since the start of the run
extern float TickSec;        // tick length; in the mod, that of the current game frame
// Avoidance mode in use: `AvoidMode::COORD` in the mod, set before each run outside mod/.
extern AvoidMode ActiveAvoidMode;
extern float PathPoints[2 * maxWaypoints];        // x, y pairs, from `gc::getSearchPath`

// `sim::getPairPoint` reads point `index` from an array of x, y pairs, the layout that the
// game uses for paths and parking positions.
inline V2 getPairPoint(std::span<const float> pairs, int index) {
    int xIndex = 2 * index;

    V2 point = {
        .x = pairs[xIndex],
        .y = pairs[xIndex + 1],
    };

    return point;
}


// `sim::setPairPoint` writes `point` as point `index` of an array of x, y pairs.
inline void setPairPoint(std::span<float> pairs, int index, V2 point) {
    int xIndex = 2 * index;
    pairs[xIndex] = point.x;
    pairs[xIndex + 1] = point.y;
}


// `sim::getParkingOffset` returns where a parking position lies from the route end `end`, in the
// frame of the final `facing` (x to the right, y ahead).
inline V2 getParkingOffset(std::span<const float> parkingPos, int index, V2 end, V2 facing) {
    V2 parkingFromEnd = vecSub(getPairPoint(parkingPos, index), end);
    V2 parkingOffset = vecToFacingFrame(parkingFromEnd, facing);
    return parkingOffset;
}


// `sim::getCellCoordinate` converts a map coordinate into a grid cell coordinate, rounding down.
// A plain cast would round negative values up, toward 0, into the wrong cell.
inline int getCellCoordinate(float mapM) {
    return static_cast<int>(std::floor(mapM / gc::cellSideM));
}


// `sim::getCellCenter` returns the map point at the center of a cell.
inline V2 getCellCenter(int x, int y) {
    return V2{
        .x = (x + 0.5f) * gc::cellSideM,
        .y = (y + 0.5f) * gc::cellSideM,
    };
}


// `sim::makeCellIndex` packs both cell coordinates into one int: y in the bits from
// `gc::cellYShift` up, and x in the bits below.
inline int makeCellIndex(int x, int y) {
    uint32_t yBits = static_cast<uint32_t>(y) << gc::cellYShift;
    int cellIndex = static_cast<int>(yBits | static_cast<uint32_t>(x));
    return cellIndex;
}


// `sim::getCellX` unpacks x from a cell index of `sim::makeCellIndex`.
inline int getCellX(int index) {
    return static_cast<int>(static_cast<uint32_t>(index) & gc::cellXMask);
}


// `sim::getCellY` unpacks y from a cell index of `sim::makeCellIndex`.
inline int getCellY(int index) {
    return static_cast<int>(static_cast<uint32_t>(index) >> gc::cellYShift);
}


// `sim::getClosestCellPoint` returns the point of a cell square closest to `point`. When `point`
// lies inside the cell, it returns `point` itself.
inline V2 getClosestCellPoint(int cellX, int cellY, V2 point) {
    float closestX = clampFloat(point.x, cellX * gc::cellSideM, (cellX + 1) * gc::cellSideM);
    float closestY = clampFloat(point.y, cellY * gc::cellSideM, (cellY + 1) * gc::cellSideM);
    return V2{
        .x = closestX,
        .y = closestY,
    };
}


// `sim::isSquadBusy` tells whether a squad has an order that it has not finished: it searches its
// route or moves.
inline bool isSquadBusy(const Squad_ &Squad) {
    bool isBusy = Squad.state == SquadState::MOVING || Squad.state == SquadState::SEARCHING;
    return isBusy;
}


// `sim::getMemberPoint` returns the final parking position of a squad member with
// `isAtParkingPositions`, else its current position.
inline V2 getMemberPoint(const Unit_ &Member, bool isAtParkingPositions) {
    V2 point = isAtParkingPositions ? Member.parkingPosition : Member.position;
    return point;
}


// `sim::isInfantryType` tells whether a unit type is a foot unit; every other ground unit type is
// a vehicle.
inline bool isInfantryType(const UnitType_ &Type) {
    bool isInfantry = Type.terrainClass == infantryTerrainClass;
    return isInfantry;
}


// `sim::getDriveDirection` returns the direction of the unit motion under throttle: its rear
// while it reverses, else its heading.
inline V2 getDriveDirection(const Unit_ &Unit) {
    V2 direction = Unit.isReversing ? vecMult(Unit.heading, -1.0f) : Unit.heading;
    return direction;
}


// `sim::isFormationMode` tells whether the current mode uses the formation driving.
inline bool isFormationMode() {
    bool isForming = ActiveAvoidMode != AvoidMode::ORIGINAL;
    return isForming;
}


// `sim::getSquadMembers` returns the member units of `Squad`, which `sim::Units` stores in a row.
inline std::span<Unit_> getSquadMembers(const Squad_ &Squad) {
    std::span<Unit_> Members(&Units[Squad.firstUnitIndex], Squad.unitCount);
    return Members;
}


// `sim::isBoarding` tells whether `Unit` heads for the carrier `carrierIndex` of its own team to
// board it.
inline bool isBoarding(const Unit_ &Unit, int carrierIndex) {
    if (Unit.targetUnitIndex != carrierIndex)
        return false;
    bool isOwnCarrier = Unit.team == Units[carrierIndex].team;
    return isOwnCarrier;
}


// `sim::canCrush` tells whether `Vehicle` may kill `Infantry` by driving over it (`--crush`): a
// vehicle can crush only foot units of another team.
inline bool canCrush(const Unit_ &Vehicle, const Unit_ &Infantry) {
    bool isVehicle = !isInfantryType(*Vehicle.type);
    bool isFoot = isInfantryType(*Infantry.type);
    bool isCrushable = isVehicle && isFoot && Vehicle.team != Infantry.team;
    return isCrushable;
}


// `sim::canSquadCrush` tells whether `VehicleSquad` (by its first member) may run over `Infantry`
// with `--crush`; route searches, parking positions, and ORCA avoidance then ignore that infantry.
inline bool canSquadCrush(const Squad_ &VehicleSquad, const Unit_ &Infantry) {
    if (!switches::IsCrushOn || VehicleSquad.unitCount == 0)
        return false;
    bool isCrushable = canCrush(Units[VehicleSquad.firstUnitIndex], Infantry);
    return isCrushable;
}


// `sim::isSquadBoarding` tells whether any member of `BoardingSquad` heads for a member of
// `CarrierSquad` to board it.
inline bool isSquadBoarding(const Squad_ &BoardingSquad, const Squad_ &CarrierSquad) {
    int carrierEndIndex = CarrierSquad.firstUnitIndex + CarrierSquad.unitCount;
    for (const Unit_ &Member : getSquadMembers(BoardingSquad)) {
        int targetIndex = Member.targetUnitIndex;
        bool isCarrierMember =
            targetIndex >= CarrierSquad.firstUnitIndex && targetIndex < carrierEndIndex;
        if (isCarrierMember && isBoarding(Member, targetIndex))
            return true;
    }
    return false;
}


// `sim::findClosestMember` returns the member of `Squad` closest to `point`, or the first one of
// several equally close members. The squad must have a member.
inline const Unit_ &findClosestMember(const Squad_ &Squad, V2 point) {
    const Unit_ *ClosestMember = &Units[Squad.firstUnitIndex];
    float bestDist2 = vecLenSquared(vecSub(ClosestMember->position, point));
    for (const Unit_ &Member : getSquadMembers(Squad).subspan(1)) {
        float dist2 = vecLenSquared(vecSub(Member.position, point));
        if (dist2 < bestDist2) {
            ClosestMember = &Member;
            bestDist2 = dist2;
        }
    }
    return *ClosestMember;
}


// `sim::areSquadsCoordinated` tells whether two squads slow down for and re-route around each
// other: with `--squadscoordination`, only squads of one team, and none that boards the other.
inline bool areSquadsCoordinated(const Squad_ &FirstSquad, const Squad_ &SecondSquad) {
    // A squad that drives backward on its route is left out of the coordination until it parks.
    bool isFirstBackward = FirstSquad.isReversing && FirstSquad.state == SquadState::MOVING;
    bool isSecondBackward = SecondSquad.isReversing && SecondSquad.state == SquadState::MOVING;
    if (isFirstBackward || isSecondBackward)
        return false;

    if (!switches::IsSquadCoordinationOn)
        return true;
    if (isSquadBoarding(FirstSquad, SecondSquad) || isSquadBoarding(SecondSquad, FirstSquad))
        return false;

    // An empty squad has no team to compare, and coordinates with every squad.
    if (FirstSquad.unitCount == 0 || SecondSquad.unitCount == 0)
        return true;

    int firstTeam = Units[FirstSquad.firstUnitIndex].team;
    int secondTeam = Units[SecondSquad.firstUnitIndex].team;
    bool isSameTeam = firstTeam == secondTeam;
    return isSameTeam;
}

// `sim::startRouteSearch` starts the route search of `Squad` again from the current squad
// position, as a re-route does.
void startRouteSearch(Squad_ &Squad);

}

// Steps of the base game mover (game/mover_steps.cpp).
namespace mover {

// `mover::steerTo` returns the steering toward `direction`, from -1 (full left turn) to 1 (full
// right turn): full when `direction` points behind the unit, less the closer it points ahead.
float steerTo(const sim::Unit_ &Unit, V2 direction);

// `mover::accelerate` adds `throttle` (0 to 1) times the acceleration over one tick, along
// `direction`, the drive direction from `sim::getDriveDirection`.
void accelerate(sim::Unit_ &Unit, V2 direction, float throttle);

// `mover::accelerateTowardSpeed` picks the throttle that brings the speed along the drive
// direction to `targetSpeed` in about `timeConstantSec`, with friction; it never brakes.
void accelerateTowardSpeed(sim::Unit_ &Unit, float targetSpeed, float timeConstantSec);

// `mover::getCornerGap` returns the gap that the path search keeps from corners of blocking
// terrain for this unit: its diameter.
float getCornerGap(const sim::Unit_ &Unit);

// `mover::searchForwardThenBackward` searches a path forward, then, when none is found, backward,
// each in `budget` expansions. Returns the count of x, y pairs that fit in `points`, or nothing.
[[nodiscard]] std::optional<int> searchForwardThenBackward(V2 from,
                                                           V2 to,
                                                           int terrainClass,
                                                           float gap,
                                                           float tolerance,
                                                           int budget,
                                                           std::span<float> points);

// `mover::searchPath` runs `mover::searchForwardThenBackward` for `Unit` to `destination`, around
// parked squads, with the unit's terrain class and corner gap.
[[nodiscard]] std::optional<int> searchPath(const sim::Unit_ &Unit,
                                            V2 destination,
                                            float tolerance,
                                            int budget,
                                            std::span<float> points);

}

// Stamps of parked squads and re-routes around squads (coordination/stamping.cpp, reroute.cpp,
// and moving_ahead.cpp).
namespace coord {

// `coord::stampParked` marks the cells under parked units (or, in a re-route of `MovingSquad`,
// parked and move-ahead discs) as cliffs, except `start` and `end` and crushable infantry.
void stampParked(const sim::Squad_ &MovingSquad, V2 start, V2 end);

// `coord::stampParkedForSearch` does the same with the search radii of the move-ahead discs.
void stampParkedForSearch(const sim::Squad_ &MovingSquad, V2 start, V2 end);

// `coord::unstampParked` restores the stamped cells.
void unstampParked();

// Undo log of the stamps of one thread.
struct UndoLog_ {
    int count;              // stamped cells that `coord::unstampParked` will restore
    int nestedCount;        // stamps that started while cells were still stamped
};

// `coord::takeStampCounts` returns the undo log counts of the current thread, and resets the
// nested count, so that each call counts the nested stamps since the previous one.
UndoLog_ takeStampCounts();

// `coord::freeParkingPositions` moves each final parking position that overlaps a parked
// unit to the nearest free spot (part of `--smoothroute`).
void freeParkingPositions(const sim::Squad_ &Squad, std::span<float> parkingPos);

// `coord::shiftParkingPositions` moves the final formation and route end to the nearest spot
// within 50 m clear of the parked squads (part of `--smoothroute`), else moves nothing.
void shiftParkingPositions(sim::Squad_ &Squad, std::span<float> parkingPos);

// Box of the cells stamped on the current thread; a worker of `--setupthreads` takes a copy.
extern thread_local sim::StampBox_ StampBox;

// `coord::getStampDistanceCells` returns the larger of the x and y cell distances from a cell
// to the stamp box, a lower bound on the distance to any stamped cell.
int getStampDistanceCells(int x, int y);

// `coord::rerouteAroundParked` re-routes the moving squads whose routes pass `ParkedSquad` (part
// of `--smoothroute`).
void rerouteAroundParked(const sim::Squad_ &ParkedSquad);

// `coord::avoidParkingAhead` re-routes `Squad` early around a squad that will park on its way
// (part of `--smoothroute`).
void avoidParkingAhead(sim::Squad_ &Squad);

// `coord::updateSettled` marks a squad settled once all its members park at the route end, and
// then re-routes the moving squads that would pass it.
void updateSettled(sim::Squad_ &Squad);

// `coord::avoidMovingAhead` predicts the waits of `Squad` for other moving squads, and
// re-routes it or slows it down early (`--squadscoordination`, with `--smoothroute`).
void avoidMovingAhead(sim::Squad_ &Squad);

}

// Map clearance fields and grid queries (maps.cpp).
namespace maps {

// `maps::selectMapClearance` selects the clearance fields of the map `name`, and builds them
// from the current game grid when they are not cached yet.
void selectMapClearance(const char *name);

// `maps::isLineClear` tells whether a game ray from `from` reaches `to` without hitting a cell
// that blocks `terrainClass`.
bool isLineClear(V2 from, V2 to, int terrainClass);

// `maps::isWayClear` does the same from the unit position to `point`, for its terrain class.
bool isWayClear(const sim::Unit_ &Unit, V2 point);

// `maps::getClearanceM` returns a lower bound on the distance from a cell to the nearest cell
// blocking `terrainClass` or stamped; 0 off the grid, without a field, or before a map loads.
float getClearanceM(int x, int y, int terrainClass);

// `maps::findClosestBlockedPoint` returns the closest point to `point` of the cells that block
// `terrainClass`, or nothing when none of these points is closer than `radius`.
[[nodiscard]] std::optional<V2> findClosestBlockedPoint(V2 point, float radius, int terrainClass);

}
