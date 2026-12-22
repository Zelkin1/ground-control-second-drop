#include <cstring>
#include <span>

#include "simulator.h"
#include "formation.h"
#include "mover_steps.h"
#include "neural.h"
#include "fast_math.h"

using namespace std;

// This file copies the base game unit movement (the `Mover`, see docs/game/movement.md):
// waypoint following, throttle and steering, and the base game avoidance between units
// (`AvoidUnits`).
// The formation modes change the line of sight and steer squads with an order on their own.

namespace {

// Waypoints and path searches
constexpr float sightTouchMarginM = 0.5f;        // see `isInSight()`
constexpr int setMoveSearchBudget = 200;         // budget of the game's `SetMove` search
constexpr int repathSearchBudget = 100;          // larger of the game's budgets, 32 and 100
// Search end tolerance before the last waypoint.
constexpr float waypointToleranceM = 1.0f;
constexpr int lookAheadPhases = 3;           // phases 0 to 2 look ahead, phase 3 checks sight
constexpr float reachEpsilonM = 0.1f;        // see `repathIfHidden()`
// Throttle and steering (the game's `Steer`, 0x50ff40)
// Braking aims to stop this short of the waypoint.
constexpr float arrivalStopDistanceM = 3.0f;
constexpr float brakingStartFraction = 0.5f;        // see `computeArrivalFactor()`
// Smaller along-heading offsets count as behind.
constexpr float waypointBehindM = -0.2f;
constexpr float behindThrottle = 0.5f;        // throttle toward a far waypoint behind the unit
constexpr float minThrottle = 0.6f;           // floor of the arrival throttle
// A turn on the spot ends within about 18 degrees.
constexpr float reorientDoneCosine = 0.95f;
// Base game avoidance (the game's `AvoidUnits`, 0x5101a0)
constexpr float queryRadiusFactor = 1.1f;        // widening of the unit radius in the query
// Second widening, added by `AvoidUnits`.
constexpr float queryRadiusMarginFactor = 1.25f;
constexpr float lastWaypointTurnCosine = 0.7f;        // see `turnAtLastWaypoint()`
constexpr float parkingQueryShortfallM = 1.0f;        // see `turnAtLastWaypoint()`
constexpr float lookDistanceFactor = 0.6f;            // see `getLookDistance()`
constexpr float maxLookRadii = 4.0f;
constexpr float minLookRadii = 1.5f;
constexpr float behindLookFactor = 0.5f;
// Farther units are never blockers, about 316 m.
constexpr float maxBlockerTangentSquared = 100000.0f;
constexpr float newBlockerRadii = 2.4f;        // see `switchBlocker()`
constexpr int drivingOnAvoidTicks = 2;         // blockers up to this `avoidTicks` drive on
// Full lock after the clamp in `physics::turn()`.
constexpr float avoidanceTurnSteering = 4.0f;
constexpr float waitSec = 2.0f;        // wait behind a faster blocker
// A new wait starts only below this timer value.
constexpr float newWaitTimerLimitSec = -2.0f;
constexpr int avoidanceTurnLeft = 0;         // values of `avoidanceTurnSide`; physics.cpp
constexpr int avoidanceTurnRight = 1;        // flips between them with `!`


// `popWaypoint` removes the first entry of the waypoint list and returns it. The list must not
// be empty: with a count of 0, the moved byte count is negative, and `memmove` gets a huge size.
V2 popWaypoint(sim::Unit_ &unit) {
    V2 next = unit.laterWaypoints[0];
    int moved_bytes = (unit.laterWaypointCount - 1) * static_cast<int>(sizeof(V2));
    memmove(&unit.laterWaypoints[0], &unit.laterWaypoints[1], static_cast<size_t>(moved_bytes));
    unit.laterWaypointCount--;
    return next;
}

// `updateWaypointState` sets the last waypoint flag and the reach that the arrival check uses
// for the current waypoint.
void updateWaypointState(sim::Unit_ &unit) {
    unit.isLastWaypoint = unit.laterWaypointCount == 0;
    unit.reach = unit.isLastWaypoint ? unit.reachLast : unit.reachMid;
}


// `isInSight` tells whether `unit` could drive straight to `target`. As in the game, a
// zero-width ray must pass the terrain; the formation modes also check units of parked squads.
bool isInSight(const sim::Unit_ &unit, V2 target) {
    V2 from = unit.position;
    int terrain_class = unit.type->terrainClass;
    if (gc::castRay(from.x, from.y, target.x, target.y, terrain_class) != gc::noHitCellIndex)
        return false;
    if (!sim::isFormationMode())
        return true;

    // Mod change: a line within touching distance plus `sightTouchMarginM` of a parked squad
    // unit is hidden, so that routes go around parked squads, not through them.
    V2 line = vecSub(target, from);
    float l2 = vecLenSquared(line);        // squared length of the line
    for (int i = 0; i < sim::UnitCount; i++) {
        const sim::Unit_ &other = sim::Units[i];
        bool is_same_squad = other.squadIndex == unit.squadIndex;
        bool is_skipped = is_same_squad || other.isCarried;
        if (is_skipped || sim::isSquadBusy(sim::Squads[other.squadIndex]))
            continue;
        float t = 0;        // point closest to `other`, as a share of the line
        if (l2 > 0) {
            float proj = vecDot(vecSub(other.position, from), line);
            t = clampFloat(proj / l2, 0, 1);
        }
        V2 closest = vecAdd(from, vecMult(line, t));
        float r = other.type->radius + unit.type->radius;        // sum of radii
        float d_touch = r + sightTouchMarginM;                   // blocking distance
        if (vecLenSquared(vecSub(other.position, closest)) < squared(d_touch))
            return false;
    }
    return true;
}


// `findPath` searches a path from `unit` to `destination` in one call, like `Mover::FindPath`
// (0x50eb60), puts it before the remaining waypoints, and turns the unit to its first point.
bool findPath(sim::Unit_ &unit, V2 destination, float tolerance, int budget) {
    // `sim::PathPoints` receives the path as x, y pairs.
    int room = sim::maxUnitWaypoints - unit.laterWaypointCount;
    span points(sim::PathPoints, 2 * room);
    optional<int> found_count = mover::searchPath(unit, destination, tolerance, budget, points);
    if (!found_count)
        return false;

    int count = *found_count;
    int kept_bytes = unit.laterWaypointCount * static_cast<int>(sizeof(V2));
    memmove(&unit.laterWaypoints[count], &unit.laterWaypoints[0], static_cast<size_t>(kept_bytes));
    for (int i = 0; i < count; i++) {
        unit.laterWaypoints[i] = sim::getPairPoint(sim::PathPoints, i);
    }
    unit.laterWaypointCount += count;
    unit.isReorienting = true;
    unit.waypoint = popWaypoint(unit);
    updateWaypointState(unit);
    return true;
}


// `lookAhead` checks the waypoint at `index` in the waypoint list. When it is in sight,
// the unit drops the current waypoint and those before it, and drives straight to it.
void lookAhead(sim::Unit_ &unit, int index, float &dist2) {
    bool has_waypoint = unit.laterWaypointCount > index;
    if (has_waypoint && isInSight(unit, unit.laterWaypoints[index])) {
        for (int i = 0; i < index; i++) {
            popWaypoint(unit);
        }
        unit.waypoint = popWaypoint(unit);
        updateWaypointState(unit);

        // Store a squared distance just beyond the reach, so that the arrival check in
        // `updateMover()` does not test the new waypoint with the distance to the old one.
        dist2 = squared(unit.reach) + 1;
    }
}


// `repathIfHidden` searches a new path when the current waypoint is out of sight, like the
// visibility check in the game's `Mover::Update` (0x50eec0).
void repathIfHidden(sim::Unit_ &unit, float &dist2) {
    // With no waypoint left, the check is skipped when the reach is larger than the reach of
    // the last waypoint. TODO: confirm when that happens in the game (air units get 20 m?).
    float reach = unit.reachLast + reachEpsilonM;
    bool is_skipped = unit.laterWaypointCount == 0 && !(reach > unit.reach);
    if (is_skipped || isInSight(unit, unit.waypoint))
        return;

    // A hidden waypoint before the last one is dropped, and the search goes to the next one.
    // TODO: confirm why.
    if (unit.laterWaypointCount > 0)
        unit.waypoint = popWaypoint(unit);
    findPath(unit, unit.waypoint, 0, repathSearchBudget);
    dist2 = squared(unit.reach) + 1;        // just beyond the reach, as in `lookAhead`
}


// `updateMover` follows the waypoint list like the game's `Mover::Update` (0x50eec0). A phase
// counter spreads the checks over 4 ticks: 3 look-ahead phases, then the visibility check.
void updateMover(sim::Unit_ &unit) {
    float d2 = vecLenSquared(vecSub(unit.waypoint, unit.position));
    if (!unit.isStopped) {
        int phase = unit.lookAheadPhase;
        unit.lookAheadPhase++;
        if (phase < lookAheadPhases) {
            lookAhead(unit, phase, d2);
        } else {
            unit.lookAheadPhase = 0;
            repathIfHidden(unit, d2);
        }
    }
    // Within the reach, the unit takes the next waypoint only when it is in sight, and stops on
    // the last one.
    if (d2 <= squared(unit.reach)) {
        if (unit.laterWaypointCount == 0) {
            unit.isStopped = true;
        } else if (isInSight(unit, unit.laterWaypoints[0])) {
            unit.waypoint = popWaypoint(unit);
            updateWaypointState(unit);
        }
    }
}


// `computeArrivalFactor` returns the throttle that brakes a unit toward its last waypoint,
// like the game's arrival factor (0x511280). Before the last waypoint it is 1, or 0 once stopped.
float computeArrivalFactor(const sim::Unit_ &unit) {
    if (!unit.isLastWaypoint)
        return unit.isStopped ? 0.0f : 1.0f;
    V2 to_waypoint = vecSub(unit.waypoint, unit.position);
    float d = vecLen(to_waypoint);        // distance to the waypoint
    if (d < unit.reach)
        return 0;

    // `k` compares the deceleration that stops the unit `arrivalStopDistanceM` short of
    // the waypoint with friction alone. Closer than that, `d_stop` and `k` are negative.
    V2 direction = vecMult(to_waypoint, 1 / d);
    float v = vecDot(direction, unit.velocity);        // speed toward the waypoint
    float d_stop = d - arrivalStopDistanceM;           // braking distance
    float decel = squared(v) / (2 * d_stop);           // deceleration needed
    float k = decel / unit.type->friction;
    if (k < brakingStartFraction)
        return 1;

    // The throttle force equals friction at `k` = `brakingStartFraction` and drops linearly
    // to 0 at `k` = 1, where friction alone brakes.
    float excess = (k - brakingStartFraction) / (1 - brakingStartFraction);
    if (excess < 1)
        return (1 - excess) * unit.type->friction / unit.acceleration;
    return 0;
}


// `computeGameThrottle` returns the throttle of the game's `Steer` (0x50ff40): a fixed share
// toward a far waypoint behind the unit, otherwise the arrival factor, never below 0.6.
float computeGameThrottle(const sim::Unit_ &unit) {
    V2 to_waypoint = vecSub(unit.waypoint, unit.position);
    float close2 = squared(unit.type->closeRange);
    bool is_avoiding = unit.avoidTicks >= 1;
    bool is_behind = vecDot(unit.heading, to_waypoint) < waypointBehindM;
    bool is_far = close2 < vecLenSquared(to_waypoint);
    if (!is_avoiding && is_behind && is_far)
        return behindThrottle;

    // With the real unit data, `minThrottle` times acceleration is below friction for almost
    // every unit, so the floor still decelerates (docs/game/movement.md).
    float throttle = computeArrivalFactor(unit);
    return throttle <= minThrottle ? minThrottle : throttle;
}


// `computeGameSteering` returns the steering toward the current waypoint, or 0 near a
// waypoint that lies beside or behind the velocity of the unit.
float computeGameSteering(const sim::Unit_ &unit) {
    V2 to_waypoint = vecSub(unit.waypoint, unit.position);
    float d2 = vecLenSquared(to_waypoint);
    float close2 = squared(unit.type->closeRange);

    // The game stops steering there, probably to keep the unit from circling a close waypoint.
    // TODO: confirm. It still steers while it turns on the spot or avoids.
    bool is_steering_freely = !unit.isReorienting && unit.avoidTicks < 1;
    bool is_close = d2 <= close2;
    bool is_not_ahead = vecDot(to_waypoint, unit.velocity) <= 0;
    if (is_steering_freely && is_close && is_not_ahead)
        return 0;
    if (d2 > 0)
        return mover::steerTo(unit, to_waypoint);
    return 0;
}


// `endReorient` ends the turn on the spot once the heading points within about 18 degrees of
// the current waypoint.
void endReorient(sim::Unit_ &unit) {
    V2 to_waypoint = vecSub(unit.waypoint, unit.position);
    float d2 = vecLenSquared(to_waypoint);
    if (d2 > 0) {
        V2 direction = vecMult(to_waypoint, 1 / sqrt(d2));
        if (vecDot(unit.heading, direction) > reorientDoneCosine)
            unit.isReorienting = false;
    }
}


// `steer` accelerates `unit` and returns its steering, like `Steer` (0x50ff40), except while it
// waits (no throttle, saved heading, friction stops it) or turns on the spot.
float steer(sim::Unit_ &unit) {
    unit.waitSec -= sim::TickSec;
    if (unit.waitSec > 0)
        return mover::steerTo(unit, unit.waitHeading);
    if (!unit.isReorienting)
        mover::accelerate(unit, sim::getDriveDirection(unit), computeGameThrottle(unit));
    else
        endReorient(unit);
    return computeGameSteering(unit);
}


// `areGameFriends` tells whether the game avoidance treats `other` as a friend of `unit`: units
// of one squad with `--squadfriends` (the game compares entity +0x3e), else of one team.
bool areGameFriends(const sim::Unit_ &unit, const sim::Unit_ &other) {
    if (switches::IsSquadFriendOn)
        return unit.squadIndex == other.squadIndex;
    return unit.team == other.team;
}


// `queryCorridor` stands in for the game's collision map query (0x4fef30): it writes to
// `indices` the units whose bodies reach into the corridor below, and returns their count.
//
//   Facing along `direction`, with the center of the unit at `index` at o:
//
//          +-------------------------------+   ^
//          |              ( other )        |   | r_query
//          o - - - - - - - - - - - - - - - +   v
//          |                               |
//          +-------------------------------+
//          |<---------- length ----------->|
//
//   A body counts when its center lies ahead of o, at most `r_query` plus its radius from the
//   center line, and its near edge, as the game estimates it, lies within `length`.
//
int queryCorridor(int index, V2 direction, float length, span<int, sim::maxUnits> indices) {

    const sim::Unit_ &unit = sim::Units[index];
    float radius = unit.type->radius;
    float r_query = radius * queryRadiusFactor * queryRadiusMarginFactor;
    int count = 0;
    for (int i = 0; i < sim::UnitCount; i++) {
        if (i == index || sim::Units[i].isCarried)
            continue;

        // Only units with a center ahead of the center of `unit` count.
        const sim::Unit_ &other = sim::Units[i];
        V2 to_other = vecSub(other.position, unit.position);
        float ahead = vecDot(to_other, direction);
        if (ahead <= 0)
            continue;

        // `near_edge` is the game estimate (0x4fef30) of where `other` starts along the corridor,
        // `ahead - sqrt(r^2 + side^2)`; the exact edge of the body would use `r^2 - side^2`.
        V2 closest = vecAdd(unit.position, vecMult(direction, ahead));
        float side2 = vecLenSquared(vecSub(other.position, closest));
        float half_width = r_query + other.type->radius;
        float r2 = squared(other.type->radius);
        float near_edge = ahead - sqrt(r2 + side2);
        bool is_within_width = side2 <= squared(half_width);
        if (is_within_width && near_edge <= length) {
            indices[count] = i;
            count++;
        }
    }
    return count;
}


// `turnAtLastWaypoint` turns a unit on its last waypoint on the spot toward its parking position
// beyond about 45.6 degrees off, unless an enemy unit is in the way; it returns whether it turns.
bool turnAtLastWaypoint(int index, V2 direction, float distance) {
    sim::Unit_ &unit = sim::Units[index];
    if (!unit.isLastWaypoint || vecDot(direction, unit.heading) >= lastWaypointTurnCosine)
        return false;

    // Enemy units that cover the final parking position or overlap the unit do not prevent the
    // turn. TODO: confirm why.
    int indices[sim::maxUnits];
    float length = distance - parkingQueryShortfallM;
    int count = queryCorridor(index, direction, length, indices);
    for (int i = 0; i < count; i++) {
        const sim::Unit_ &other = sim::Units[indices[i]];
        float r = unit.type->radius + other.type->radius;        // sum of radii
        float r2 = squared(other.type->radius);
        float d_parking2 = vecLenSquared(vecSub(other.position, unit.waypoint));
        float d2 = vecLenSquared(vecSub(other.position, unit.position));
        bool is_enemy = !areGameFriends(unit, other);
        bool is_off_parking_position = d_parking2 - r2 > 0;
        bool is_apart = d2 - squared(r) > 0;
        if (is_enemy && is_off_parking_position && is_apart)
            return false;
    }
    unit.isReorienting = true;
    unit.blockerIndex = sim::noBlocker;
    return true;
}


// `findBlocker` returns the unit among `indices` with the body nearest to `unit`, measured
// by the length of a tangent from the center of `unit` to that body, or `sim::noBlocker`.
//
//   unit o------------------* tangent point
//          `-.   d          |
//              `-.          | r
//                  `-.      |
//                      `-.  |
//                          other center         tangent^2 = d^2 - r^2
//
int findBlocker(const sim::Unit_ &unit, span<const int> indices) {
    int best_index = sim::noBlocker;
    float best_tangent2 = maxBlockerTangentSquared;
    for (int other_index : indices) {
        const sim::Unit_ &other = sim::Units[other_index];
        float r2 = squared(other.type->radius);
        float d2 = vecLenSquared(vecSub(other.position, unit.position));
        float tangent2 = d2 - r2;
        float d_parking2 = vecLenSquared(vecSub(other.position, unit.waypoint));

        // On the last waypoint, an enemy over the parking position is no blocker (TODO: confirm
        // why), nor a body that holds the center of `unit` (negative squared tangent).
        bool is_friend = areGameFriends(unit, other);
        bool is_off_parking_position = d_parking2 - r2 > 0;
        bool is_relevant = !unit.isLastWaypoint || is_friend || is_off_parking_position;
        bool is_closer = tangent2 < best_tangent2 && tangent2 >= 0;
        if (is_relevant && is_closer) {
            best_index = other_index;
            best_tangent2 = tangent2;
        }
    }
    return best_index;
}


// `endWait` ends a running wait. A negative timer is not reset: after a wait, the timer keeps
// counting down, and `avoidUnits()` compares it with `newWaitTimerLimitSec`.
void endWait(sim::Unit_ &unit) {
    if (unit.waitSec > 0)
        unit.waitSec = 0;
}


// `getLookDistance` returns the corridor length of `avoidUnits()`: 0.6 of the waypoint distance,
// at most 4 unit radii, halved when facing away from the waypoint, and at least 1.5 radii.
float getLookDistance(const sim::Unit_ &unit, V2 direction, float distance) {
    float d = distance * lookDistanceFactor;
    float d_max = unit.type->radius * maxLookRadii;
    if (d > d_max)
        d = d_max;
    if (vecDot(direction, unit.heading) < 0)
        d *= behindLookFactor;
    float d_min = unit.type->radius * minLookRadii;
    if (d < d_min)
        d = d_min;
    return d;
}


// `switchBlocker` stores `blocker_index` as the blocker of `unit`, ends a running wait when
// the blocker changes, and returns whether the unit must pick a new side for its avoidance turn.
bool switchBlocker(sim::Unit_ &unit, int blocker_index) {
    if (blocker_index == unit.blockerIndex)
        return false;
    endWait(unit);

    // Two blockers with bodies less than `newBlockerRadii` radii of `unit` apart count as
    // one obstacle, and the side of the avoidance turn does not change.
    bool is_new_side = true;
    if (unit.blockerIndex >= 0) {
        const sim::Unit_ &previous = sim::Units[unit.blockerIndex];
        const sim::Unit_ &blocker = sim::Units[blocker_index];
        float own_spacing = unit.type->radius * newBlockerRadii;
        float previous_radius = previous.type->radius;
        float spacing = own_spacing + previous_radius + blocker.type->radius;
        V2 between = vecSub(previous.position, blocker.position);
        float d2 = vecLenSquared(between);
        is_new_side = squared(spacing) <= d2;
    }
    unit.blockerIndex = blocker_index;
    return is_new_side;
}


// `makeAvoidanceTurn` returns full steering lock away from `blocker`, or 0 while the unit
// waits, and marks the unit as avoiding for `sim::avoidTicks` ticks.
float makeAvoidanceTurn(int index, const sim::Unit_ &blocker, bool is_new_side) {
    sim::Unit_ &unit = sim::Units[index];

    // Right is clockwise from the heading (y up), the way positive steering turns in
    // `physics::turn()`. As in the game, the unit copies the side of a blocker that avoids it.
    if (is_new_side) {
        V2 to_blocker = vecSub(blocker.position, unit.position);
        bool is_blocker_right = to_blocker.y * unit.heading.x <= to_blocker.x * unit.heading.y;
        unit.avoidanceTurnSide = is_blocker_right ? avoidanceTurnLeft : avoidanceTurnRight;
    }
    if (blocker.blockerIndex == index)
        unit.avoidanceTurnSide = blocker.avoidanceTurnSide;

    unit.avoidTicks = sim::avoidTicks;
    if (unit.waitSec <= 0) {
        unit.avoidanceTurnSec += sim::TickSec;
        unit.isAvoidanceTurning = true;
        bool is_left = unit.avoidanceTurnSide == avoidanceTurnLeft;
        return is_left ? -avoidanceTurnSteering : avoidanceTurnSteering;
    }
    return 0;
}


// `avoidUnits` returns the steering bias of the game avoidance `AvoidUnits` (0x5101a0): from the
// current positions, it drives on, waits behind, or turns away from the nearest unit in the way.
float avoidUnits(int unit_index) {
    // `sideCooldownSec` limits the side flips of the blocking terrain slide in physics.cpp.
    sim::Unit_ &unit = sim::Units[unit_index];
    unit.sideCooldownSec -= sim::TickSec;
    if (unit.isReorienting)
        return 0;
    V2 to_waypoint = vecSub(unit.waypoint, unit.position);
    float d = vecLen(to_waypoint);        // distance to the waypoint
    V2 direction = V2{
        .x = 0,
        .y = 0,
    };
    if (d > 0)
        direction = vecMult(to_waypoint, 1 / d);
    if (turnAtLastWaypoint(unit_index, direction, d))
        return 0;

    // Find the blocker in the corridor along the heading.
    int indices[sim::maxUnits];
    float look = getLookDistance(unit, direction, d);
    int count = queryCorridor(unit_index, unit.heading, look, indices);
    if (count == 0) {
        unit.blockerIndex = sim::noBlocker;
        endWait(unit);
        return 0;
    }
    int blocker_index = findBlocker(unit, span(indices, count));
    if (blocker_index == sim::noBlocker) {
        endWait(unit);
        return 0;
    }
    bool is_new_side = switchBlocker(unit, blocker_index);

    // The unit keeps driving behind a friendly blocker that drives on.
    const sim::Unit_ &blocker = sim::Units[blocker_index];
    bool is_friend = areGameFriends(unit, blocker);
    bool is_blocker_moving = !blocker.isStopped && blocker.waitSec <= 0;
    bool is_driving_on = is_blocker_moving && blocker.avoidTicks <= drivingOnAvoidTicks;
    if (is_friend && is_driving_on)
        return 0;

    // It waits only behind a faster moving blocker, and only when its last wait ended more than
    // 2 s ago; otherwise it turns away.
    bool has_waited_recently = unit.waitSec >= newWaitTimerLimitSec;
    bool is_blocker_not_faster = blocker.topSpeed <= unit.topSpeed;
    if (has_waited_recently || blocker.isStopped || is_blocker_not_faster)
        return makeAvoidanceTurn(unit_index, blocker, is_new_side);
    unit.waitSec = waitSec;
    unit.waitHeading = unit.heading;
    unit.waitCount++;
    return 0;
}


// `steerUnit` returns the steering of the unit at `index` for the current tick. A moving unit
// follows the formation steering, or the game steering plus the game avoidance.
float steerUnit(int index, bool is_forming) {
    sim::Unit_ &unit = sim::Units[index];
    if (!unit.isStopped) {
        if (is_forming)
            return form::steerMember(index);
        float steering = steer(unit);
        return steering + avoidUnits(index);
    }
    // A stopped unit of a moving squad steps aside for the other members in the hand-made
    // planning; otherwise it turns on the spot toward its final facing.
    sim::SquadState state = sim::Squads[unit.squadIndex].state;
    bool is_hand_made = neural::isHandMadePlanningActive();
    if (is_hand_made && state == sim::SquadState::MOVING)
        return form::stepAsideForMembers(index);
    float steering = 0;
    if (vecLenSquared(unit.facing) > 0)
        steering = mover::steerTo(unit, unit.facing);
    return steering;
}


// `cancelTeleport` moves `unit` back to `old_position`, where it stood before the current tick,
// when the current tick moved it farther than `sim::teleportStepM` (the mod teleport guard).
void cancelTeleport(sim::Unit_ &unit, V2 old_position) {
    V2 step = vecSub(unit.position, old_position);
    if (vecLenSquared(step) > squared(sim::teleportStepM))
        unit.position = old_position;
}

}        // --------------------- END namespace ---------------------


// `movement::setMove` gives `unit` the route of its squad, like `Mover::SetMove` (0x50e7e0). The
// unit searches only its way to the route, then drives it with `parking_pos` as its last point.
void movement::setMove(sim::Unit_ &unit, span<const V2> route, V2 facing, V2 parking_pos) {
    int count = ssize(route);
    unit.blockerIndex = sim::noBlocker;
    unit.facing = facing;
    memcpy(&unit.laterWaypoints[0], &route[0], static_cast<size_t>(count) * sizeof(V2));
    unit.laterWaypointCount = count;

    // As in the game, the unit skips the first route point when more points follow.
    unit.waypoint = popWaypoint(unit);
    if (unit.laterWaypointCount > 0)
        unit.waypoint = popWaypoint(unit);

    // A failed search leaves the unit standing at its own position.
    float tolerance = unit.laterWaypointCount == 0 ? unit.reachLast : waypointToleranceM;
    if (!findPath(unit, unit.waypoint, tolerance, setMoveSearchBudget)) {
        unit.laterWaypointCount = 0;
        unit.waypoint = unit.position;
    } else if (unit.laterWaypointCount == 0) {
        unit.waypoint = parking_pos;
    } else {
        unit.laterWaypoints[unit.laterWaypointCount - 1] = parking_pos;
    }
    updateWaypointState(unit);
    unit.isStopped = false;
    unit.isReorienting = true;
    unit.waitSec = sim::waitTimerAtOrderSec;
}


// `movement::stopAt` makes `unit` stop at `point`, like the game's stop of a mover (0x50e690): the
// point becomes its only waypoint, reached within the reach of the last waypoint.
void movement::stopAt(sim::Unit_ &unit, V2 point) {
    unit.waypoint = point;
    unit.isStopped = false;
    unit.reach = unit.reachLast;

    // Without the last waypoint flag, the unit neither brakes for arrival nor turns on the spot
    // in `turnAtLastWaypoint()`. TODO: confirm that the game clears the flag too.
    unit.isLastWaypoint = false;
    unit.blockerIndex = sim::noBlocker;
    unit.laterWaypointCount = 0;
}


// `movement::tickMover` advances the unit at `index` by one tick, like the game's `Tick`
// (0x50e5b0): waypoints, steering, turn, friction, and move; a carried unit only rides along.
void movement::tickMover(int index) {
    // The steering of this tick sets the avoidance flags again.
    sim::Unit_ &unit = sim::Units[index];
    unit.isAvoidanceTurning = false;
    unit.isOrcaAvoiding = false;
    unit.avoidTicks--;
    if (unit.avoidTicks < 0)
        unit.avoidTicks = 0;

    if (board::isChasing(unit))
        board::boardIfClose(unit);
    if (unit.isCarried) {
        board::rideInCarrier(unit);
        return;
    }
    // In the formation modes, the formation steering replaces the waypoint list of the game
    // for squads that are not idle.
    const sim::Squad_ &squad = sim::Squads[unit.squadIndex];
    bool is_forming = sim::isFormationMode() && squad.state != sim::SquadState::IDLE;
    bool is_formation_boarder = switches::IsFormationBoardingOn && board::isChasing(unit);

    // With `--formationboarding`, the members still outside the carrier when their squad
    // arrives chase it with the game movement, as the mod lets them do in the game.
    if (is_formation_boarder)
        is_forming = is_forming && sim::isSquadBusy(squad);
    if (board::isChasing(unit) && !(is_formation_boarder && is_forming))
        board::aimAtCarrier(unit);
    else if (!is_forming)
        updateMover(unit);
    float steering = steerUnit(index, is_forming);
    physics::turn(unit, steering);
    physics::applyFriction(unit);
    V2 old_position = unit.position;
    physics::integrate(index);
    cancelTeleport(unit, old_position);
}
