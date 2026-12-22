// Moving squads re-route around squads that park on their route (part of `--smoothroute`).
// A squad re-routes when a squad on its route has parked, or early when a squad will park on its
// route before it gets there. The route search then treats those squads as blocked cells.

#include "sim.h"
#include "coordination.h"
#include "route.h"
#include "tuning.h"
#include "fast_math.h"

using namespace std;

namespace {

constexpr float parkedRouteStepM = 2.0f;            // spacing of the checked route points
constexpr float parkedRouteMarginM = 2.0f;          // gap beyond touching that counts as close
constexpr float tightCircleRadii = 2.0f;            // largest tight turning radius, in unit radii
constexpr float parkingLookAheadSec = 16.0f;        // look-ahead time for squads that will park
constexpr float noGoPastDistance = -1.0f;           // go-past result when nothing comes close


// `getFinalDepth` returns how far the parking shape of `Squad` reaches behind the anchor at
// the route end, member radii included.
float getFinalDepth(const sim::Squad_ &Squad) {
    float depth = 0;
    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        depth = fmax(depth, Member.type->radius - Member.slotOffset.y);
    }
    return depth;
}


// `doesFinalFormationMeet` tells whether a member of `MovingSquad` at its parking position would
// come close to a member of `ParkedSquad`, at its parking position or where it stands.
bool doesFinalFormationMeet(const sim::Squad_ &MovingSquad,
                            const sim::Squad_ &ParkedSquad,
                            bool isAtParkingPositions) {

    for (const sim::Unit_ &MovingMember : sim::getSquadMembers(MovingSquad)) {
        for (const sim::Unit_ &ParkedMember : sim::getSquadMembers(ParkedSquad)) {
            V2 parkedPoint = sim::getMemberPoint(ParkedMember, isAtParkingPositions);
            float touchDistance = MovingMember.type->radius + ParkedMember.type->radius;
            float passDistance = touchDistance + parkedRouteMarginM;
            V2 offset = vecSub(parkedPoint, MovingMember.parkingPosition);
            if (vecLenSquared(offset) < squared(passDistance))
                return true;
        }
    }
    return false;
}


// `findGoPastDistance` returns the first route distance from `fromDistance` to `toDistance` where
// `MovingSquad` comes close to a member of `ParkedSquad`, else `noGoPastDistance`.
float findGoPastDistance(const sim::Squad_ &MovingSquad,
                         float halfWidth,
                         const sim::Squad_ &ParkedSquad,
                         bool isAtParkingPositions,
                         float fromDistance,
                         float toDistance) {

    // Within the parking shape depth of the route end, members are tested at parking positions.
    float discEndDistance = fmin(toDistance, MovingSquad.routeLength - getFinalDepth(MovingSquad));

    float distance = fromDistance;
    while (distance <= discEndDistance) {
        V2 routePoint = get<0>(route::getPoint(MovingSquad, distance));
        for (const sim::Unit_ &Member : sim::getSquadMembers(ParkedSquad)) {
            V2 memberPoint = sim::getMemberPoint(Member, isAtParkingPositions);
            float touchDistance = halfWidth + Member.type->radius;
            float passDistance = touchDistance + parkedRouteMarginM;
            if (vecLenSquared(vecSub(memberPoint, routePoint)) < squared(passDistance))
                return distance;
        }
        distance += parkedRouteStepM;
    }

    // A meeting at the parking positions counts at the end of the checked route points.
    bool isEndChecked = toDistance > discEndDistance;
    if (isEndChecked && doesFinalFormationMeet(MovingSquad, ParkedSquad, isAtParkingPositions)) {
        float goPastDistance = fmax(fromDistance, discEndDistance);
        return goPastDistance;
    }
    return noGoPastDistance;
}


// `findParkingPointDistance` returns the distance along the route of `MovingSquad` to its point
// nearest the parking positions of `ParkedSquad`: the first local minimum after `goPastDistance`.
float findParkingPointDistance(const sim::Squad_ &MovingSquad,
                               const sim::Squad_ &ParkedSquad,
                               float goPastDistance) {

    float parkingPointDistance = goPastDistance;
    float bestDist2 = tuning::largeValue;

    // An integer step count, unlike a float sum, cannot add or drop the final step by rounding.
    float length = MovingSquad.routeLength - goPastDistance;
    int lastStepIndex = static_cast<int>(floor(length / parkedRouteStepM));
    for (int i = 0; i <= lastStepIndex; i++) {
        float distance = goPastDistance + i * parkedRouteStepM;
        V2 routePoint = get<0>(route::getPoint(MovingSquad, distance));
        float nearestDist2 = tuning::largeValue;
        for (const sim::Unit_ &Member : sim::getSquadMembers(ParkedSquad)) {
            float dist2 = vecLenSquared(vecSub(Member.parkingPosition, routePoint));
            nearestDist2 = fmin(nearestDist2, dist2);
        }
        if (nearestDist2 >= bestDist2)
            break;
        parkingPointDistance = distance;
        bestDist2 = nearestDist2;
    }
    return parkingPointDistance;
}


// `doesRouteGoPastSquad` checks whether the route of `MovingSquad`, from the rear of its
// formation to the route end, comes close to a member of `ParkedSquad` where it stands.
bool doesRouteGoPastSquad(const sim::Squad_ &MovingSquad, const sim::Squad_ &ParkedSquad) {
    auto [frontM, halfWidthM, rearProgress, topSpeed] = coord::measureShape(MovingSquad);
    float rearDistance = fmax(0.0f, rearProgress);
    float goPastDistance = findGoPastDistance(MovingSquad, halfWidthM, ParkedSquad, false,
                                              rearDistance, MovingSquad.routeLength);
    bool doesGoPast = goPastDistance != noGoPastDistance;
    return doesGoPast;
}


// `isCirclingTightly` checks whether `Unit` drives a circle whose radius is less than
// `tightCircleRadii` unit radii.
bool isCirclingTightly(const sim::Unit_ &Unit) {
    // The turning radius is the speed divided by the turn rate.
    float maxSpeed = tightCircleRadii * Unit.type->radius * fabs(Unit.recentTurnRate);
    bool isTight = vecLen(Unit.velocity) < maxSpeed;
    return isTight;
}

}        // --------------------- END namespace ---------------------


// `coord::rerouteAroundParked` re-routes each coordinated moving squad whose route comes close to
// the newly parked `ParkedSquad`, which the new route search treats as blocked cells.
void coord::rerouteAroundParked(const sim::Squad_ &ParkedSquad) {
    if (!switches::IsSmoothRouteOn || sim::ActiveAvoidMode != sim::AvoidMode::COORD)
        return;

    for (sim::Squad_ &ReroutingSquad : span(sim::Squads, sim::SquadCount)) {
        // A re-route would discard the new route that a pending route search is finding.
        bool canReroute = &ReroutingSquad != &ParkedSquad &&
                          ReroutingSquad.state == sim::SquadState::MOVING &&
                          !ReroutingSquad.isRouteSearchPending;
        if (!canReroute || !sim::areSquadsCoordinated(ReroutingSquad, ParkedSquad) ||
            !doesRouteGoPastSquad(ReroutingSquad, ParkedSquad))
            continue;
        ReroutingSquad.isRerouting = true;
        ReroutingSquad.isMoveAheadReroute = false;
        sim::startRouteSearch(ReroutingSquad);
    }
}


// `coord::avoidParkingAhead` re-routes `Squad` early when another squad will park near the
// checked range of its route, sketched below, before `Squad` gets there.
//
//   Route distances, facing along the route:
//
//   anchor     front                                   look end      route end
//     A----------|============ checked range ==============|---------------|
//     |<-------->|<------------ lookAheadM --------------->|
//       frontM          (cut off at the route end)
//
void coord::avoidParkingAhead(sim::Squad_ &Squad) {
    // `coord::avoidMovingAhead()` predicts these re-routes with `--squadscoordination`.
    bool isUsed = switches::IsSmoothRouteOn && sim::ActiveAvoidMode == sim::AvoidMode::COORD &&
                  !switches::IsSquadCoordinationOn;
    if (!isUsed)
        return;

    auto [frontM, halfWidthM, rearProgress, topSpeed] = coord::measureShape(Squad);
    float frontDistance = Squad.anchorDistance + frontM;
    float lookAheadM = parkingLookAheadSec * Squad.anchorSpeed;
    float lookEndDistance = fmin(frontDistance + lookAheadM, Squad.routeLength);

    for (int i = 0; i < sim::SquadCount; i++) {
        const sim::Squad_ *ParkedSquad = &sim::Squads[i];

        // Settled squads are skipped: `coord::rerouteAroundParked()` re-routes around them.
        bool isOtherMoving =
            ParkedSquad != &Squad && ParkedSquad->state == sim::SquadState::MOVING;
        bool isUnsettled = isOtherMoving && !ParkedSquad->isSettled;
        if (!isUnsettled || Squad.areParkingSquadsAvoided[i] ||
            !sim::areSquadsCoordinated(Squad, *ParkedSquad))
            continue;
        float goPastDistance = findGoPastDistance(Squad, halfWidthM, *ParkedSquad, true,
                                                  frontDistance, lookEndDistance);
        if (goPastDistance == noGoPastDistance)
            continue;

        // The other squad blocks the route only if it can park before `Squad` gets there.
        float parkedTopSpeed = get<3>(coord::measureShape(*ParkedSquad));
        float parkedRemainingM = ParkedSquad->routeLength - ParkedSquad->anchorDistance;
        float parkedArrivalSec = parkedRemainingM / parkedTopSpeed;
        float parkingPointDistance = findParkingPointDistance(Squad, *ParkedSquad, goPastDistance);
        float arrivalSec = (parkingPointDistance - frontDistance) / topSpeed;
        if (parkedArrivalSec >= arrivalSec)
            continue;

        // Each parked squad is avoided at most once per order.
        Squad.areParkingSquadsAvoided[i] = true;
        Squad.isRerouting = true;
        Squad.isMoveAheadReroute = false;
        sim::startRouteSearch(Squad);
        return;
    }
}


// `coord::updateSettled` marks `Squad` settled at its route end once each member has stopped or
// turns in place, and calls `coord::rerouteAroundParked()` in the tick when it settles.
void coord::updateSettled(sim::Squad_ &Squad) {
    bool isUsed = switches::IsSmoothRouteOn && sim::ActiveAvoidMode == sim::AvoidMode::COORD;
    float endDistance = Squad.routeLength - sim::routeEndEpsilonM;
    bool isAtRouteEnd = Squad.anchorDistance >= endDistance;
    if (!isUsed || !isAtRouteEnd) {
        Squad.isSettled = false;
        return;
    }
    // Turning members count too, for earlier re-routes. TODO: set their turn fields in the mod.
    bool areMembersParked = true;
    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        bool isTurning = Member.isTurningOnSpot || isCirclingTightly(Member);
        if (!Member.isStopped && !isTurning)
            areMembersParked = false;
    }
    bool hasJustSettled = areMembersParked && !Squad.isSettled;
    Squad.isSettled = areMembersParked;
    if (hasJustSettled)
        coord::rerouteAroundParked(Squad);
}
