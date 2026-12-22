// This file plans detours for formation members that get stuck behind terrain. When a member
// stops making progress and its target is out of sight, a short path search finds a way to a
// point ahead on its lane, and the member follows that path until its target is in sight again.

#include "sim.h"
#include "formation.h"
#include "route.h"
#include "mover_steps.h"
#include "maps.h"

using namespace std;

namespace {

constexpr float progressCheckIntervalSec = 2.0f;        // interval between progress checks
constexpr float minProgressM = 1.0f;                    // less movement per check counts as stuck
constexpr float minStuckSlotDistanceM = 6.0f;           // units nearer to the slot are not stuck
constexpr float detourAheadM = 20.0f;                   // farthest detour end ahead of the unit
constexpr int detourSearchBudget = 500;                 // budget of `mover::searchPath()`
constexpr float detourToleranceM = 2.0f;                // farthest path end from the detour end
constexpr float detourLimitSec = 20.0f;                 // longer detours are dropped


// `updateProgressCheck` advances the progress check, and every `progressCheckIntervalSec` restarts
// it and returns whether the unit moved less than `minProgressM` since the previous check.
bool updateProgressCheck(sim::Unit_ &Unit, V2 slot) {
    Unit.progressCheckSec += sim::TickSec;
    if (Unit.progressCheckSec < progressCheckIntervalSec)
        return false;

    float movedDist = vecLen(vecSub(Unit.position, Unit.progressCheckPosition));
    Unit.progressCheckPosition = Unit.position;
    Unit.progressCheckSec = 0;

    // TODO: confirm why a unit within `minStuckSlotDistanceM` of its slot never counts as stuck.
    float slotDist = vecLen(vecSub(slot, Unit.position));
    bool isStuck = movedDist < minProgressM && slotDist > minStuckSlotDistanceM;
    return isStuck;
}


// `findDetour` stores in `Unit.detourPoints` a searched path to the lane point at the route
// distance of the slot, at most `detourAheadM` ahead of the unit, or an empty detour when no path
// is found.
void findDetour(const sim::Squad_ &Squad, sim::Unit_ &Unit, float slotDistance) {
    // The route point at the same distance replaces a lane point where the unit does not fit.
    float maxDistance = Unit.routeProgress + detourAheadM;
    float endDistance = clamp(slotDistance, Unit.routeProgress, maxDistance);
    V2 end = form::getLanePoint(Squad, Unit, endDistance);
    if (!maps::isCircleClear(end, Unit.type->radius, Unit.type->terrainClass)) {
        end = route::getExtendedPoint(Squad, endDistance);
    }
    // The path is cut to the `sim::maxDetourPoints` points that `Unit.detourPoints` holds.
    float searchPath[2 * sim::maxDetourPoints];
    optional<int> foundCount =
        mover::searchPath(Unit, end, detourToleranceM, detourSearchBudget, searchPath);
    int count = foundCount.value_or(0);
    for (int i = 0; i < count; i++) {
        Unit.detourPoints[i] = sim::getPairPoint(searchPath, i);
    }
    Unit.detourPointCount = count;
    Unit.detourPointIndex = 0;
    Unit.detourSec = 0;
}

}        // --------------------- END namespace ---------------------


// `form::resetDetour` drops the detour of `Unit` and restarts its progress check at its position.
void form::resetDetour(sim::Unit_ &Unit) {
    Unit.detourPointCount = 0;
    Unit.detourPointIndex = 0;
    Unit.progressCheckPosition = Unit.position;
    Unit.progressCheckSec = 0;
}


// `form::followDetour` returns true with the next detour point in `target` during a detour:
// from a stuck unit out of sight of `target` until `target` is in sight, `detourLimitSec` at most.
bool form::followDetour(const sim::Squad_ &Squad,
                        sim::Unit_ &Unit,
                        V2 slot,
                        float slotDistance,
                        V2 &target) {

    // The progress check pauses during a detour.
    bool isStuck =
        Unit.detourPointIndex >= Unit.detourPointCount && updateProgressCheck(Unit, slot);
    if (isStuck && !maps::isWayClear(Unit, target))
        findDetour(Squad, Unit, slotDistance);
    if (Unit.detourPointIndex >= Unit.detourPointCount)
        return false;

    Unit.detourSec += sim::TickSec;
    while (Unit.detourPointIndex < Unit.detourPointCount) {
        if (vecLen(vecSub(Unit.detourPoints[Unit.detourPointIndex], Unit.position)) > Unit.reach)
            break;
        Unit.detourPointIndex++;
    }
    // Ending the detour, also after its last point, restarts the progress check.
    bool isTargetInSight = maps::isWayClear(Unit, target);
    bool isDetourDone = Unit.detourPointIndex >= Unit.detourPointCount;
    if (isDetourDone || isTargetInSight || Unit.detourSec > detourLimitSec) {
        form::resetDetour(Unit);
        return false;
    }
    target = Unit.detourPoints[Unit.detourPointIndex];
    return true;
}
