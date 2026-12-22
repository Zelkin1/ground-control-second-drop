// boarding.cpp moves units that board another unit, the carrier (`targetUnitIndex`): such a unit
// chases its carrier, boards it when close, and then rides inside it.

#include "simulator.h"
#include "fast_math.h"
#include "gc_movement.h"

using namespace std;

namespace {


// board_squad_mates puts the members of the `boarded` unit's squad that chase the same carrier
// into it as well.
void boardSquadMates(const sim::Unit_ &boarded) {
    const sim::Squad_ &squad = sim::Squads[boarded.squadIndex];
    int end_index = squad.firstUnitIndex + squad.unitCount;
    for (int i = squad.firstUnitIndex; i < end_index; i++) {
        sim::Unit_ &mate = sim::Units[i];
        if (board::isChasing(mate) && mate.targetUnitIndex == boarded.targetUnitIndex)
            mate.isCarried = true;
    }
}

}        // --------------------- END namespace ---------------------


// `board::findChasedCarrier` returns the carrier that the first member of `squad` chases, or
// `nullptr` without `--formationboarding`, for an empty squad, or without a chased carrier.
const sim::Unit_ *board::findChasedCarrier(const sim::Squad_ &squad) {
    if (!switches::IsFormationBoardingOn || squad.unitCount == 0)
        return nullptr;
    int index = sim::Units[squad.firstUnitIndex].targetUnitIndex;
    if (index == sim::noTargetUnit)
        return nullptr;
    return &sim::Units[index];
}


// `board::hasCarrierLeft` tells whether `carrier` is more than `gc::boardingRadiusFactor` carrier
// radii from the squad destination, where the formation route ends.
bool board::hasCarrierLeft(const sim::Squad_ &squad, const sim::Unit_ &carrier) {
    float distance = gc::boardingRadiusFactor * carrier.type->radius;
    float dist2 = vecLenSquared(vecSub(carrier.position, squad.destination));
    return dist2 > squared(distance);
}


// `board::isChasing` tells whether `unit` has a carrier and has not boarded it yet.
bool board::isChasing(const sim::Unit_ &unit) {
    return unit.targetUnitIndex != sim::noTargetUnit && !unit.isCarried;
}


// `board::boardIfClose` puts `unit` into its carrier within `gc::boardingRadiusFactor` carrier
// radii. With `--squadboarding`, the other members chasing the same carrier board with it.
void board::boardIfClose(sim::Unit_ &unit) {
    const sim::Unit_ &carrier = sim::Units[unit.targetUnitIndex];
    float distance = gc::boardingRadiusFactor * carrier.type->radius;
    float dist2 = vecLenSquared(vecSub(carrier.position, unit.position));
    if (dist2 > squared(distance))
        return;
    unit.isCarried = true;
    if (switches::IsSquadBoardingOn)
        boardSquadMates(unit);
}


// `board::aimAtCarrier` sets the waypoint of a chasing unit to the current carrier position.
// It runs each tick, because the carrier can move.
void board::aimAtCarrier(sim::Unit_ &unit) {
    // A stopped unit starts again by turning toward the carrier before it accelerates.
    if (unit.isStopped) {
        unit.isStopped = false;
        unit.isReorienting = true;
    }
    // The carrier is a middle waypoint, which keeps the throttle up (TODO: confirm its effect);
    // `reachMid` is 1 m, as the game's `Mover::SetReachMid` (0x50ee40) ignores its argument.
    unit.waypoint = sim::Units[unit.targetUnitIndex].position;
    unit.laterWaypointCount = 0;
    unit.isLastWaypoint = false;
    unit.reach = unit.reachMid;
}


// `board::replanCarrierChase` moves the squad destination to the carrier. The formation then
// follows a moving carrier instead of handing its members to the game chase.
bool board::replanCarrierChase(sim::Squad_ &squad) {
    const sim::Unit_ *p_Carrier = findChasedCarrier(squad);
    if (!p_Carrier || !hasCarrierLeft(squad, *p_Carrier))
        return false;

    // At the route end, the search starts at once; otherwise, the squad would stand at the old
    // route end until `carrierReplanSec` pass.
    float age = sim::NowSec - squad.recentCarrierReplanSec;
    float end_distance = squad.routeLength - sim::routeEndEpsilonM;
    bool is_at_route_end = squad.anchorDistance >= end_distance;
    if (!is_at_route_end && age < sim::carrierReplanSec)
        return false;

    // The search runs as a reroute: the anchor speed is not reset at the new route, and no
    // move-ahead stamps are added to the grid.
    squad.recentCarrierReplanSec = sim::NowSec;
    squad.destination = p_Carrier->position;
    squad.isRerouting = true;
    squad.isMoveAheadReroute = false;
    sim::startRouteSearch(squad);
    return true;
}


// `board::rideInCarrier` keeps a boarded unit stopped at the position and heading of its
// carrier.
void board::rideInCarrier(sim::Unit_ &unit) {
    const sim::Unit_ &carrier = sim::Units[unit.targetUnitIndex];
    unit.position = carrier.position;
    unit.angle = carrier.angle;
    unit.heading = carrier.heading;
    unit.velocity = V2{
        .x = 0,
        .y = 0,
    };
    unit.waypoint = carrier.position;
    unit.isStopped = true;
    unit.isReorienting = false;
}
