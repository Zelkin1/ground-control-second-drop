// This file sets up formations and moves their anchors. The set-up prepares the route, matches
// members to parking positions, and assigns their slots. Each tick, `form::advanceAnchor()`
// then moves the anchor along the route at a speed the slowest and most lagging members can
// follow, and swaps member slots when another assignment would bring the members to their slots
// sooner.

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <tuple>

#include "sim.h"
#include "grid.h"
#include "formation.h"
#include "coordination.h"
#include "route.h"
#include "mover_steps.h"
#include "maps.h"
#include "tuning.h"
#include "fast_math.h"
#include "workers.h"

using namespace std;

namespace {

constexpr float largeSquaredValue = 1e30f;        // start value for minimum searches of squares
constexpr float startBlendM = 25.0f;              // start offsets fade over this anchor distance
// Column spacing added to the radius-based part.
constexpr float columnGapExtraM = 2.0f;
// Extra column spacing per member, at anchor speed.
constexpr float columnHeadwaySec = 0.3f;
// Smallest distance that counts as reaching a target.
constexpr float minFormationReachM = 2.0f;
// Route window behind the anchor for coordinates.
constexpr float coordinatesBehindM = 80.0f;
// Route window ahead of the anchor for coordinates.
constexpr float coordinatesAheadM = 40.0f;
constexpr float swapIntervalSec = 0.25f;        // time between slot swap checks
constexpr float swapSideWeight = 4.0f;          // cost weight of sideways over forward offsets
// Smallest cost saving that justifies a swap.
constexpr float swapMinSavingFraction = 0.1f;
// The same as an absolute value, in square meters.
constexpr float swapMinSavingSquared = 10.0f;
// Largest fraction of the anchor speed removed for small lags.
constexpr float lagSlowdownFraction = 0.1f;
constexpr float lagSlowdownM = 4.0f;        // lag where that slowdown is reached
constexpr float endMarginM = 10.0f;         // lane length checked beyond the squad ends
// Free lanes needed ahead to leave the column.
constexpr float columnLeaveAheadM = 20.0f;
// Extra lag where the linear slowdown reaches 0.
constexpr float lagWaitRangeM = 20.0f;
constexpr float crawlFraction = 0.25f;            // lowest anchor speed fraction of that slowdown
constexpr float lagStopM = 60.0f;                 // the anchor stops above this lag
constexpr float anchorStillSpeed = 0.2f;          // slower anchors count as waiting
constexpr float stuckWaitSec = 10.0f;             // lag is ignored after this waiting time
constexpr float ignoreLagPeriodSec = 5.0f;        // how long lag is then ignored
constexpr float reorderMinSpeed = 2.0f;           // slower squads start a new order from rest
// Braking deceleration of the anchor at the route end, as a fraction of the lowest friction.
constexpr float endDecelerationFraction = 0.5f;
// Lead-in arc radius per current turn radius.
constexpr float leadInRadiusFraction = 0.7f;
// Member search window ahead of the anchor on a tail.
constexpr float tailProgressAheadM = 30.0f;
// Anchor search window beyond the tail length.
constexpr float tailAnchorWindowM = 10.0f;

// `vecBlend` mixes two vectors linearly: `weight` 0 gives `from`, and 1 gives `to`.
V2 vecBlend(V2 from, V2 to, float weight) {
    V2 fromPart = vecMult(from, 1 - weight);
    V2 toPart = vecMult(to, weight);
    V2 blended = vecAdd(fromPart, toPart);
    return blended;
}


// `getSlot` returns the slot of `Unit`, without start offset, and its formation direction: the
// shape slot at the anchor, or with `--smoothdriving` the lane slot, blended into it at the end.
tuple<V2, V2> getSlot(const sim::Squad_ &Squad, const sim::Unit_ &Unit) {
    auto [forward, anchorPoint] = route::getFormationDirection(Squad, Squad.anchorDistance);

    // The end weight rises from 0 to 1 over the end section, for a gradual turn into parking.
    float anchorEndWeight = 1 - (Squad.routeLength - Squad.anchorDistance) / form::endBlendM;
    float endWeight = clamp(anchorEndWeight, 0.0f, 1.0f);

    // A zero final facing has no direction to turn to. TODO: confirm when orders set it.
    if (endWeight > 0 && vecLenSquared(Squad.finalFacing) > 0) {
        V2 blended = vecBlend(forward, Squad.finalFacing, endWeight);
        forward = vecNormalize(blended, tuning::lengthSquaredEpsilon, forward);
    }
    V2 offset = vecToMap(Unit.slotOffset, forward);
    V2 shapeSlot = vecAdd(anchorPoint, offset);

    // Without `--smoothdriving`, a shape slot behind blocked terrain could be unreachable.
    if (!switches::IsSmoothDrivingOn) {
        if (!maps::isLineClear(anchorPoint, shapeSlot, Unit.type->terrainClass)) {
            float distance = Squad.anchorDistance - Unit.anchorToSlotDistance;
            shapeSlot = get<0>(route::getPoint(Squad, distance));
        }
        return {shapeSlot, forward};
    }
    float slotDistance = form::getSlotDistance(Squad, Unit);
    V2 laneForward = get<0>(route::getFormationDirection(Squad, slotDistance));
    V2 laneSlot = form::getLanePoint(Squad, Unit, slotDistance);
    V2 blended = vecBlend(laneForward, forward, endWeight);
    V2 slotForward = vecNormalize(blended, tuning::lengthSquaredEpsilon, laneForward);
    V2 slot = vecBlend(laneSlot, shapeSlot, endWeight);
    return {slot, slotForward};
}


// `getRouteCoordinates` returns `point` as (sideways offset, route distance) from the nearest
// route point near the anchor, not on a far route part that passes close (TODO: confirm why).
V2 getRouteCoordinates(const sim::Squad_ &Squad, V2 point) {
    float from = fmax(0.0f, Squad.anchorDistance - coordinatesBehindM);
    float to = Squad.anchorDistance + coordinatesAheadM;
    float pointDistance = form::projectOntoRoute(Squad, point, from, to);

    // Offsets along the formation direction extend the route distance past the route ends.
    V2 forward = get<0>(route::getFormationDirection(Squad, pointDistance));
    V2 routePoint = route::getExtendedPoint(Squad, pointDistance);
    V2 fromRoute = vecSub(point, routePoint);
    float along = vecDot(fromRoute, forward);
    float sideways = vecDot(fromRoute, vecTurnRight(forward));
    float extendedDistance = pointDistance + along;

    return V2{
        .x = sideways,
        .y = extendedDistance,
    };
}


// `measureMembers` returns the largest member radius, the largest full-speed turn radius, and
// the mean member position.
tuple<float, float, V2> measureMembers(const sim::Squad_ &Squad) {
    float meanWeight = 1.0f / Squad.unitCount;
    float maxRadius = 0;
    float fullSpeedMinRadius = 0;

    V2 center = V2{
        .x = 0,
        .y = 0,
    };

    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        maxRadius = fmax(maxRadius, Member.type->radius);

        // Routes are planned for a fraction of the turn rate. TODO: confirm the reason.
        float turnRate = form::bendSpeedMargin * Member.type->turnRate;
        float turnRadius = Member.topSpeed / turnRate;
        fullSpeedMinRadius = fmax(fullSpeedMinRadius, turnRadius);
        center = vecAdd(center, vecMult(Member.position, meanWeight));
    }
    return {maxRadius, fullSpeedMinRadius, center};
}


// `measureMotion` returns the mean member velocity, and the largest turn radius at the current
// member speeds.
tuple<V2, float> measureMotion(const sim::Squad_ &Squad) {
    float meanWeight = 1.0f / Squad.unitCount;

    V2 meanVelocity = V2{
        .x = 0,
        .y = 0,
    };

    float turnRadius = 0;
    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        meanVelocity = vecAdd(meanVelocity, vecMult(Member.velocity, meanWeight));
        float turnRate = form::bendSpeedMargin * Member.type->turnRate;
        turnRadius = fmax(turnRadius, vecLen(Member.velocity) / turnRate);
    }
    return {meanVelocity, turnRadius};
}


// `getReorderSpeed` returns the start speed of a new order: with `--smoothdriving`, the current
// squad speed capped at the slowest top speed, so that it does not stop first; else 0.
float getReorderSpeed(const sim::Squad_ &Squad) {
    // At a re-route, the current anchor speed is used instead; see `resetSquadMotion()`.
    if (!switches::IsSmoothDrivingOn || Squad.isRerouting)
        return 0;

    V2 meanVelocity = get<0>(measureMotion(Squad));
    float speed = vecLen(meanVelocity);
    if (speed < reorderMinSpeed)
        return 0;

    float squadTopSpeed = tuning::largeValue;
    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        squadTopSpeed = fmin(squadTopSpeed, Member.topSpeed);
    }
    float reorderSpeed = fmin(speed, squadTopSpeed);
    return reorderSpeed;
}


// `decideReverse` returns true when the squad drives its route backward: the order asks for
// it, and no member is infantry.
bool decideReverse(const sim::Squad_ &Squad) {
    if (!Squad.isReverseOrder)
        return false;

    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        if (sim::isInfantryType(*Member.type))
            return false;
    }
    return true;
}


// `isMemberCutOff` returns true when `Member` lies behind the anchor on the old route, and
// a band as wide as the member cannot reach the stored re-route anchor in a straight line.
bool isMemberCutOff(const sim::Squad_ &Squad, const sim::Unit_ &Member) {
    if (Member.routeProgress >= Squad.anchorDistance)
        return false;

    float radius = Member.type->radius;
    int terrainClass = Member.type->terrainClass;
    bool isCutOff =
        !route::isBandClear(Member.position, Squad.rerouteAnchor, radius, terrainClass);
    return isCutOff;
}


// `storeRerouteTail` stores the old route from the rearmost member to the anchor, which the set-up
// puts in front of the new route for the members behind the anchor (the re-route tail).
//
//   rearmost member   old route points    anchor
//          o-------------*---------*--------A=======> new route
//          |<-------- re-route tail ------>|
//
void storeRerouteTail(sim::Squad_ &Squad) {
    float rearProgress = Squad.anchorDistance;
    bool isAnyCutOff = false;
    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        rearProgress = fmin(rearProgress, Member.routeProgress);
        isAnyCutOff = isAnyCutOff || isMemberCutOff(Squad, Member);
    }
    // Tails of squads with no cut-off member slowed the closequarters scenario in 50-seed tests.
    if (!isAnyCutOff)
        return;

    // Route points past `maxRerouteTailPoints` are dropped; the final place is for the anchor.
    V2 *tail = Squad.rerouteTailPoints;
    int count = 0;
    tail[count] = get<0>(route::getPoint(Squad, rearProgress));
    count++;
    for (int i = 0; i < Squad.routeCount; i++) {
        float pointDistance = Squad.routePointsDistance[i];
        bool isInside = pointDistance > rearProgress && pointDistance < Squad.anchorDistance;
        if (isInside && count < sim::maxRerouteTailPoints - 1) {
            tail[count] = Squad.route[i];
            count++;
        }
    }
    tail[count] = Squad.rerouteAnchor;
    count++;
    Squad.rerouteTailPointCount = count;
    Squad.rerouteTailLengthM = Squad.anchorDistance - rearProgress;
}


// `prependRerouteTail` puts the re-route tail, minus its anchor point, before the new route,
// unless the route would then pass `maxWaypoints` points.
void prependRerouteTail(sim::Squad_ &Squad) {
    int count = Squad.rerouteTailPointCount - 1;
    int totalCount = Squad.routeCount + count;
    if (count <= 0 || totalCount > sim::maxWaypoints)
        return;

    copy_backward(&Squad.route[0], &Squad.route[Squad.routeCount], &Squad.route[totalCount]);
    copy_n(Squad.rerouteTailPoints, count, &Squad.route[0]);
    Squad.routeCount = totalCount;
    Squad.hasRerouteTail = true;
}


// `prepareFormationRoute` adapts the found route before smoothing: reversal, start at the squad
// center or the re-route anchor and tail, shortening, and a lead-in arc for a moving squad.
void prepareFormationRoute(sim::Squad_ &Squad, span<const float> parkingPos, V2 facing) {
    span<const sim::Unit_> Members = sim::getSquadMembers(Squad);
    int terrainClass = Members[0].type->terrainClass;
    auto [maxRadius, fullSpeedMinRadius, center] = measureMembers(Squad);
    Squad.isReversing = decideReverse(Squad);

    // A member far behind would pull the mean position back, and the others would turn back.
    bool hasAnchorStart = false;
    Squad.hasRerouteTail = false;
    if (Squad.hasRerouteAnchor && Squad.routeCount > 1)
        hasAnchorStart = route::tryStartAt(Squad, Squad.rerouteAnchor, terrainClass);
    Squad.hasRerouteAnchor = false;

    // Reversing squads skip the shortening below, but not this start move. TODO: confirm why.
    if (Squad.routeCount > 1 && !hasAnchorStart)
        route::moveStart(Squad, parkingPos, facing, center, terrainClass);
    Squad.leadInPointCount = 0;
    if (Squad.isReversing)
        return;

    route::shorten(Squad, maxRadius, terrainClass);
    if (hasAnchorStart) {
        prependRerouteTail(Squad);
    } else {
        float gap = mover::getCornerGap(Members[0]);
        route::takeShorterCentered(Squad, parkingPos, facing, center, maxRadius, terrainClass,
                                   gap);
    }
    // Slowed by the bend speed limit, heavy tanks swing out 25 m on a tighter arc, not 40 m.
    if (getReorderSpeed(Squad) > 0) {
        auto [meanVelocity, turnRadius] = measureMotion(Squad);
        V2 direction = vecMult(meanVelocity, 1 / vecLen(meanVelocity));
        float leadInRadius = leadInRadiusFraction * turnRadius;
        route::addLeadInPoints(Squad, direction, leadInRadius, maxRadius, terrainClass);
    }
}


// `smoothFormationRoute` smooths the route with the formation half width, which comes from the
// sideways spread of the parking positions.
void smoothFormationRoute(sim::Squad_ &Squad, span<const float> parkingPos, V2 facing) {
    int terrainClass = sim::Units[Squad.firstUnitIndex].type->terrainClass;
    auto [maxRadius, fullSpeedMinRadius, center] = measureMembers(Squad);

    V2 end = Squad.route[Squad.routeCount - 1];
    float xMin = tuning::largeValue;
    float xMax = -tuning::largeValue;
    for (int i = 0; i < Squad.unitCount; i++) {
        float x = sim::getParkingOffset(parkingPos, i, end, facing).x;
        xMin = fmin(xMin, x);
        xMax = fmax(xMax, x);
    }
    float halfWidth = (xMax - xMin) / 2;
    route::smooth(Squad, maxRadius, halfWidth, fullSpeedMinRadius, terrainClass);
}


// `smoothInThread`, the worker job of a threaded set-up, smooths the route on the grid copy with
// the copied stamp box of its stamped cells, then restores the thread's own stamp box.
void smoothInThread(void *argument) {
    auto SetUp = static_cast<form::ThreadedSetUp_ *>(argument);
    sim::Squad_ *Squad = SetUp->squad;
    if (Squad->isReversing)
        return;

    sim::StampBox_ OwnStampBox = coord::StampBox;
    grid::useCopy(SetUp->grid);
    coord::StampBox = *SetUp->stampBox;
    smoothFormationRoute(*Squad, Squad->setUpParkingPositions, Squad->setUpFacing);
    coord::StampBox = OwnStampBox;
    grid::useCopy(nullptr);
}


// `measureRouteDistances` stores the route distance of each route point and the route
// length.
void measureRouteDistances(sim::Squad_ &Squad) {
    Squad.routePointsDistance[0] = 0;
    for (int i = 1; i < Squad.routeCount; i++) {
        V2 segment = vecSub(Squad.route[i], Squad.route[i - 1]);
        Squad.routePointsDistance[i] = Squad.routePointsDistance[i - 1] + vecLen(segment);
    }
    Squad.routeLength = Squad.routePointsDistance[Squad.routeCount - 1];
}


// `resetSquadMotion` puts the anchor back at the route start and clears the swap and lag
// timers.
void resetSquadMotion(sim::Squad_ &Squad, V2 facing) {
    Squad.anchorDistance = 0;
    Squad.anchorStartDistance = 0;

    // The anchor speed is not reset at a re-route, or the squad would brake at each new route.
    if (!Squad.isRerouting)
        Squad.anchorSpeed = getReorderSpeed(Squad);
    Squad.waitedSec = 0;
    Squad.ignoreLagSec = 0;
    Squad.swapSec = 0;
    Squad.swapCount = 0;
    Squad.hasFinalSwap = false;
    Squad.finalFacing = facing;
}


// `matchParkingPositions` returns the parking offsets from the route end, and for each member the
// index of the parking position whose place in the parking shape best matches its own place.
tuple<array<V2, sim::maxMembers>, array<int, sim::maxMembers>> matchParkingPositions(
    const sim::Squad_ &Squad,
    span<const float> parkingPos,
    V2 facing) {

    int memberCount = Squad.unitCount;
    span<const sim::Unit_> Members = sim::getSquadMembers(Squad);
    float meanWeight = 1.0f / memberCount;
    V2 end = Squad.route[Squad.routeCount - 1];
    V2 startDirection = facing;
    if (Squad.routeCount > 1)
        startDirection = vecSub(Squad.route[1], Squad.route[0]);
    startDirection = vecNormalize(startDirection, 0, facing);

    // Offsets of the parking positions from the route end, and of the members from the start.
    array<V2, sim::maxMembers> parkingOffsets;
    V2 memberOffsets[sim::maxMembers];

    V2 parkingMean = V2{
        .x = 0,
        .y = 0,
    };

    V2 memberMean = V2{
        .x = 0,
        .y = 0,
    };

    for (int i = 0; i < memberCount; i++) {
        parkingOffsets[i] = sim::getParkingOffset(parkingPos, i, end, facing);
        parkingMean = vecAdd(parkingMean, parkingOffsets[i]);
        V2 fromStart = vecSub(Members[i].position, Squad.route[0]);
        memberOffsets[i] = vecToFacingFrame(fromStart, startDirection);
        memberMean = vecAdd(memberMean, memberOffsets[i]);
    }
    parkingMean = vecMult(parkingMean, meanWeight);
    memberMean = vecMult(memberMean, meanWeight);

    // The cost of a pair is the squared distance between the two centered offsets.
    float costs[sim::maxMembers][sim::maxMembers];
    for (int i = 0; i < memberCount; i++) {
        V2 memberShape = vecSub(memberOffsets[i], memberMean);
        for (int j = 0; j < memberCount; j++) {
            V2 parkingShape = vecSub(parkingOffsets[j], parkingMean);
            costs[i][j] = vecLenSquared(vecSub(memberShape, parkingShape));
        }
    }
    array<int, sim::maxMembers> permutation;
    form::findCheapestPermutation(costs, memberCount, permutation);
    return {parkingOffsets, permutation};
}


// `countSlotsAhead` returns the column position of member `index`: the number of slots further
// forward in the parking shape, where a lower member index breaks ties so that positions differ.
int countSlotsAhead(span<const V2> offsets,
                    span<const int> permutation,
                    int index,
                    int memberCount) {
    float forwardOffset = offsets[permutation[index]].y;
    int count = 0;
    for (int i = 0; i < memberCount; i++) {
        float otherForwardOffset = offsets[permutation[i]].y;
        bool isAhead = otherForwardOffset > forwardOffset;
        bool isLevelAndBefore = otherForwardOffset == forwardOffset && i < index;
        if (isAhead || isLevelAndBefore)
            count++;
    }
    return count;
}


// `assignSlots` stores the matched parking position, slot offset, and column place of each
// member, and resets the member driving state for the new route.
void assignSlots(sim::Squad_ &Squad,
                 span<const float> parkingPos,
                 span<const V2> offsets,
                 span<const int> permutation,
                 float maxRadius,
                 V2 facing) {

    span<sim::Unit_> Members = sim::getSquadMembers(Squad);
    int count = Squad.unitCount;
    float gapRadii = tuning::getForType(*Squad.unitType).columnGapRadii;
    float gap = gapRadii * maxRadius + columnGapExtraM;
    for (int i = 0; i < count; i++) {
        // In a column, members are in the front-to-rear order of their parking slots.
        int parkingIndex = permutation[i];
        Members[i].parkingPosition = sim::getPairPoint(parkingPos, parkingIndex);
        Members[i].slotOffset = offsets[parkingIndex];
        int columnPosition = countSlotsAhead(offsets, permutation, i, count);
        Members[i].anchorToSlotDistance = columnPosition * gap;
        Members[i].columnPosition = columnPosition;

        // The reach of small units is raised to a fixed minimum. TODO: confirm the reason.
        Members[i].routeProgress = 0;
        Members[i].isStopped = false;
        Members[i].laterWaypointCount = 0;
        form::resetDetour(Members[i]);
        Members[i].isReorienting = false;
        Members[i].reach = fmax(Members[i].type->radius, minFormationReachM);
        Members[i].facing = facing;
    }
}


// `setStartOffsets` stores how far each member stands from its slot at the start. With
// these offsets, the target slots start on the members and only then move into the formation.
void setStartOffsets(const sim::Squad_ &Squad) {
    for (sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        V2 slot = get<0>(getSlot(Squad, Member));
        Member.startOffset = vecSub(Member.position, slot);
    }
}


// `applyReverse` copies the squad reverse state to the members. Reversing members park facing
// away from the final facing, and first turn on the spot until their rear points to the target.
void applyReverse(const sim::Squad_ &Squad, V2 facing) {
    for (sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        Member.isReversing = Squad.isReversing;
        Member.isAligningToReverse = Squad.isReversing;
        if (Squad.isReversing)
            Member.facing = vecMult(facing, -1);
    }
}


// `startAnchorOnTail` puts the anchor on the route point nearest the old anchor position, within
// the tail length plus a margin, so that no later route part is picked. TODO: confirm the margin.
void startAnchorOnTail(sim::Squad_ &Squad) {
    float end = Squad.rerouteTailLengthM + tailAnchorWindowM;
    float startDistance = form::projectOntoRoute(Squad, Squad.rerouteAnchor, 0, end);
    Squad.anchorDistance = startDistance;
    Squad.anchorStartDistance = startDistance;
}


// `projectMembersOntoTail` sets the route progress of each member to its nearest route point up
// to `tailProgressAheadM` past the anchor, not to the tail start at the rearmost member.
void projectMembersOntoTail(const sim::Squad_ &Squad) {
    float end = Squad.anchorDistance + tailProgressAheadM;
    for (sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        Member.routeProgress = form::projectOntoRoute(Squad, Member.position, 0, end);
    }
}


// `finishSetUp` resets the anchor on the final route (to the old anchor position on a re-route
// tail), assigns the member slots, and lays out the lanes.
void finishSetUp(sim::Squad_ &Squad, span<const float> parkingPos, V2 facing) {
    // Threaded set-ups run this step later, where the earlier measurement could differ.
    float maxRadius = get<0>(measureMembers(Squad));
    measureRouteDistances(Squad);
    resetSquadMotion(Squad, facing);
    if (Squad.hasRerouteTail)
        startAnchorOnTail(Squad);

    auto [parkingOffsets, permutation] = matchParkingPositions(Squad, parkingPos, facing);
    assignSlots(Squad, parkingPos, parkingOffsets, permutation, maxRadius, facing);
    if (Squad.hasRerouteTail)
        projectMembersOntoTail(Squad);
    Squad.hasRerouteTail = false;
    applyReverse(Squad, facing);
    Squad.isInColumn = false;
    Squad.isReforming = false;

    // The start offsets come last, because they depend on the slots and lanes.
    if (switches::IsSmoothDrivingOn)
        form::setUpLanes(Squad, maxRadius);
    setStartOffsets(Squad);
}


// `measureSwapCoordinates` returns the route coordinates of each member and of its slot,
// without the start offsets.
tuple<array<V2, sim::maxMembers>, array<V2, sim::maxMembers>> measureSwapCoordinates(
    const sim::Squad_ &Squad) {

    array<V2, sim::maxMembers> memberCoordinates;
    array<V2, sim::maxMembers> slotCoordinates;
    span<const sim::Unit_> Members = sim::getSquadMembers(Squad);
    for (int i = 0; i < Squad.unitCount; i++) {
        V2 slot = get<0>(getSlot(Squad, Members[i]));
        memberCoordinates[i] = getRouteCoordinates(Squad, Members[i].position);
        slotCoordinates[i] = getRouteCoordinates(Squad, slot);
    }
    return {memberCoordinates, slotCoordinates};
}


// `handOverSlots` gives member `i` the slot that member `bestPermutation[i]` held. The slots are
// copied first, so that no member receives a slot already overwritten in the current pass.
void handOverSlots(sim::Squad_ &Squad, span<const int, sim::maxMembers> bestPermutation) {
    struct Slot_ {
        V2 slotPosition;
        V2 parkingPosition;
        float anchorToSlotDistance;
        int columnPosition;
    };

    Slot_ Slots[sim::maxMembers];
    span<sim::Unit_> Members = sim::getSquadMembers(Squad);
    int count = Squad.unitCount;
    for (int i = 0; i < count; i++) {
        Slots[i] = Slot_{
            .slotPosition = Members[i].slotOffset,
            .parkingPosition = Members[i].parkingPosition,
            .anchorToSlotDistance = Members[i].anchorToSlotDistance,
            .columnPosition = Members[i].columnPosition,
        };
    }
    for (int i = 0; i < count; i++) {
        int slotIndex = bestPermutation[i];
        Members[i].slotOffset = Slots[slotIndex].slotPosition;
        Members[i].parkingPosition = Slots[slotIndex].parkingPosition;
        Members[i].anchorToSlotDistance = Slots[slotIndex].anchorToSlotDistance;
        Members[i].columnPosition = Slots[slotIndex].columnPosition;
    }
    Squad.swapCount++;
}


// `computeCatchUpCost` estimates how far a member drives to reach a slot. A slot behind the
// member costs only the sideways distance, because the formation advance brings it to the member.
float computeCatchUpCost(V2 member, V2 slot) {
    float dy = slot.y - member.y;
    float dx = slot.x - member.x;
    float cost = hypot(dy, dx);
    if (dy <= 0)
        cost = fabs(dx);
    return cost;
}


// `swapSlotsForReforming` reassigns slots while the squad spreads from a column into lanes. A
// forced swap, right after the column ends, takes any better assignment; others need a saving.
void swapSlotsForReforming(sim::Squad_ &Squad, bool isForced) {
    int count = Squad.unitCount;
    auto [memberCoordinates, slotCoordinates] = measureSwapCoordinates(Squad);
    float costs[sim::maxMembers][sim::maxMembers];
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < count; j++) {
            costs[i][j] = computeCatchUpCost(memberCoordinates[i], slotCoordinates[j]);
        }
    }
    // Making the largest cost smallest brings all members to their slots soonest.
    int bestPermutation[sim::maxMembers];
    form::findBottleneckPermutation(costs, count, bestPermutation);

    // The current assignment is the identity, on the diagonal of `costs`.
    float currentMax = 0;
    float bestMax = 0;
    bool isChanged = false;
    for (int i = 0; i < count; i++) {
        currentMax = fmax(currentMax, costs[i][i]);
        bestMax = fmax(bestMax, costs[i][bestPermutation[i]]);
        isChanged = isChanged || bestPermutation[i] != i;
    }
    float minSaving = swapMinSavingFraction * currentMax;
    bool isSavingEnough = bestMax <= currentMax - minSaving;
    if (isChanged && (isForced || isSavingEnough))
        handOverSlots(Squad, bestPermutation);
}


// `swapSlotsByDistance` reassigns slots to the smallest total of squared distances, sideways ones
// weighted more, or in the end section once to the parking positions, without a minimum saving.
void swapSlotsByDistance(sim::Squad_ &Squad, bool isEndSection) {
    int memberCount = Squad.unitCount;
    span<const sim::Unit_> Members = sim::getSquadMembers(Squad);
    float costs[sim::maxMembers][sim::maxMembers];
    if (isEndSection) {
        for (int i = 0; i < memberCount; i++) {
            for (int j = 0; j < memberCount; j++) {
                V2 toParking = vecSub(Members[j].parkingPosition, Members[i].position);
                costs[i][j] = vecLenSquared(toParking);
            }
        }
    } else {
        // TODO: confirm the weight of sideways distance from the route.
        auto [memberCoordinates, slotCoordinates] = measureSwapCoordinates(Squad);
        for (int i = 0; i < memberCount; i++) {
            for (int j = 0; j < memberCount; j++) {
                float dy2 = squared(memberCoordinates[i].y - slotCoordinates[j].y);
                float dx2 = squared(memberCoordinates[i].x - slotCoordinates[j].x);
                costs[i][j] = dy2 + swapSideWeight * dx2;
            }
        }
    }
    // The current assignment is the identity, on the diagonal of `costs`.
    int bestPermutation[sim::maxMembers];
    form::findCheapestPermutation(costs, memberCount, bestPermutation);
    float currentCost = 0;
    float bestCost = 0;
    for (int i = 0; i < memberCount; i++) {
        currentCost += costs[i][i];
        bestCost += costs[i][bestPermutation[i]];
    }
    // The end swap needs no minimum saving, but an equal-cost assignment must not trade slots.
    if (isEndSection) {
        Squad.hasFinalSwap = true;
        if (bestCost < currentCost)
            handOverSlots(Squad, bestPermutation);
        return;
    }
    // Small savings could make members trade slots back and forth. TODO: confirm the reason.
    float relativeMinSaving = swapMinSavingFraction * currentCost;
    float minSaving = fmax(swapMinSavingSquared, relativeMinSaving);
    if (bestCost <= currentCost - minSaving)
        handOverSlots(Squad, bestPermutation);
}


// `updateSwapTimer` counts down the swap timer and returns true when a swap check is due. It
// restarts the timer for each due check.
bool updateSwapTimer(sim::Squad_ &Squad, bool isEndSection) {
    Squad.swapSec -= sim::TickSec;

    // No swaps while the start offsets fade out, since the slots are not in formation yet.
    float anchorTravel = Squad.anchorDistance - Squad.anchorStartDistance;
    bool isTooEarly = anchorTravel < startBlendM || Squad.swapSec > 0;

    // In the end section, only one final swap is checked, whatever the timer.
    if (isEndSection)
        isTooEarly = Squad.hasFinalSwap;
    if (isTooEarly)
        return false;

    Squad.swapSec = swapIntervalSec;
    return true;
}


// `swapSlots` checks whether members should trade slots, on the swap timer, or at once when
// the squad has just left a column. Swaps need `--smoothdriving`.
void swapSlots(sim::Squad_ &Squad, bool hasLeftColumn) {
    if (!switches::IsSmoothDrivingOn || Squad.unitCount < 2)
        return;

    // Leaving a column in the end section triggers no swap.
    float remainingDistance = Squad.routeLength - Squad.anchorDistance;
    bool isEndSection = remainingDistance <= form::endBlendM;
    bool isDue = !isEndSection;
    if (!hasLeftColumn)
        isDue = updateSwapTimer(Squad, isEndSection);
    if (!isDue)
        return;

    if (Squad.isReforming && !isEndSection)
        swapSlotsForReforming(Squad, hasLeftColumn);
    else
        swapSlotsByDistance(Squad, isEndSection);
}


// `measureLag` returns how far the most lagging member is behind its target slot, measured
// along the formation direction. Members ahead of their slots count as no lag.
float measureLag(const sim::Squad_ &Squad) {
    float lag = 0;
    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        auto [target, forward] = form::getTargetSlot(Squad, Member);
        V2 toTarget = vecSub(target, Member.position);
        lag = fmax(lag, vecDot(toTarget, forward));
    }
    return lag;
}


// `waitForLaggards` slows the anchor down for large lags, and returns the new speed. The
// speed fraction falls from 1 to `crawlFraction`, then drops to 0:
//
//   1      ------.
//                 \
//   crawl           '-----.
//   0                     '------
//          +-----+--+-----+-----> lag
//          0     A  B     C
//
//   A = lagWaitM, B = A + (1 - crawlFraction) * lagWaitRangeM,
//   C = lagStopM
//
float waitForLaggards(sim::Squad_ &Squad, float lag, float speed, float lagWaitM) {
    Squad.ignoreLagSec -= sim::TickSec;
    if (Squad.ignoreLagSec <= 0 && lag > lagWaitM) {
        float speedFraction = 0;
        if (lag <= lagStopM) {
            float linearFraction = 1 - (lag - lagWaitM) / lagWaitRangeM;
            speedFraction = fmax(crawlFraction, linearFraction);
        }
        speed *= speedFraction;
    }
    // After a long wait, lag is ignored, or a member that cannot catch up would hold the squad.
    if (speed < anchorStillSpeed)
        Squad.waitedSec += sim::TickSec;
    else
        Squad.waitedSec = 0;
    if (Squad.waitedSec > stuckWaitSec) {
        Squad.ignoreLagSec = ignoreLagPeriodSec;
        Squad.waitedSec = 0;
    }
    return speed;
}


// `updateColumnFormation` switches the squad into a column where the lanes are too narrow, and
// back where they are wide enough. `yMin` and `yMax` bound the forward slot offsets.
void updateColumnFormation(sim::Squad_ &Squad, float depth, float yMin, float yMax) {
    float distance = Squad.anchorDistance;

    // Infantry squads are never laid out in a column, even where the passage is narrow.
    bool isInfantry = sim::isInfantryType(*Squad.unitType);
    if (!switches::IsSmoothDrivingOn || isInfantry)
        return;

    // Leaving checks a longer stretch than entering, so that the squad does not flip-flop.
    float front = distance + yMax;
    if (!Squad.isInColumn) {
        float rear = distance + yMin - endMarginM;
        Squad.isInColumn = !form::doLanesFit(Squad, rear, front + endMarginM);
    } else {
        float columnRear = distance - depth - endMarginM;
        float columnFront = front + columnLeaveAheadM;
        Squad.isInColumn = !form::doLanesFit(Squad, columnRear, columnFront);
    }
}


// `getAnchorToSlotDistance` returns how far the column slot of `Unit` lies behind the anchor,
// with `--smoothdriving` plus a headway that grows with speed. TODO: confirm the reason.
float getAnchorToSlotDistance(const sim::Squad_ &Squad, const sim::Unit_ &Unit) {
    float headway = 0;
    if (switches::IsSmoothDrivingOn)
        headway = Unit.columnPosition * columnHeadwaySec * Squad.anchorSpeed;

    float distance = Unit.anchorToSlotDistance + headway;
    return distance;
}

}        // --------------------- END namespace ---------------------


// `form::getSlotDistance` places the slot behind the anchor by the column spacing in a
// column, and by the forward slot offset in the parking shape otherwise.
float form::getSlotDistance(const sim::Squad_ &Squad, const sim::Unit_ &Unit) {
    float slotDistance = Squad.anchorDistance + Unit.slotOffset.y;
    if (Squad.isInColumn)
        slotDistance = Squad.anchorDistance - getAnchorToSlotDistance(Squad, Unit);
    return slotDistance;
}


// `form::getTargetSlot` adds the start offset. The offset fades out over the first meters of
// anchor travel. Without it, the slots would jump away from the members when the move starts.
tuple<V2, V2> form::getTargetSlot(const sim::Squad_ &Squad, const sim::Unit_ &Unit) {
    auto [slot, forward] = getSlot(Squad, Unit);

    // On a re-route tail, the anchor started at the old anchor position, not at the route start.
    float anchorTravel = Squad.anchorDistance - Squad.anchorStartDistance;
    float startWeight = fmax(0.0f, 1 - anchorTravel / startBlendM);
    V2 target = vecAdd(slot, vecMult(Unit.startOffset, startWeight));
    return {target, forward};
}


// `form::projectOntoRoute` checks each route segment that overlaps the distance window, and
// returns the route distance of the closest point found on the overlapping parts.
float form::projectOntoRoute(const sim::Squad_ &Squad,
                             V2 point,
                             float fromDistance,
                             float toDistance) {

    float bestDist2 = largeSquaredValue;
    float bestDistance = fromDistance;
    for (int i = 1; i < Squad.routeCount; i++) {
        float startDistance = Squad.routePointsDistance[i - 1];
        float endDistance = Squad.routePointsDistance[i];
        float length = endDistance - startDistance;
        bool isOutsideRange = endDistance < fromDistance || startDistance > toDistance;
        if (isOutsideRange || length <= 0)
            continue;

        // The fraction range also ends at the window edges, so that the result lies in the window.
        V2 segmentStart = Squad.route[i - 1];
        V2 segment = vecSub(Squad.route[i], segmentStart);
        V2 fromStart = vecSub(point, segmentStart);
        float fraction = vecDot(fromStart, segment) / squared(length);
        float fromFraction = (fromDistance - startDistance) / length;
        float toFraction = (toDistance - startDistance) / length;
        fraction = fmax(fmax(fraction, fromFraction), 0.0f);
        fraction = fmin(fmin(fraction, toFraction), 1.0f);
        V2 closest = vecAdd(segmentStart, vecMult(segment, fraction));
        float dist2 = vecLenSquared(vecSub(point, closest));
        if (dist2 < bestDist2) {
            bestDist2 = dist2;
            bestDistance = startDistance + fraction * length;
        }
    }
    return bestDistance;
}


// `form::setUp` runs the whole set-up, including the route smoothing, in the calling thread.
// Reversing squads are not smoothed.
void form::setUp(sim::Squad_ &Squad, span<const float> parkingPos, V2 facing) {
    prepareFormationRoute(Squad, parkingPos, facing);
    if (switches::IsSmoothRouteOn && !Squad.isReversing)
        smoothFormationRoute(Squad, parkingPos, facing);
    finishSetUp(Squad, parkingPos, facing);
}


// `form::noteRerouteAnchor` stores the anchor position (and the tail of vehicle squads) when a
// re-route search starts, so that with `--smoothroute` the set-up can start the new route there.
void form::noteRerouteAnchor(sim::Squad_ &Squad) {
    Squad.hasRerouteAnchor = false;
    Squad.rerouteTailPointCount = 0;
    bool isMovingReroute = Squad.isRerouting && Squad.state == sim::SquadState::MOVING;
    if (!switches::IsSmoothRouteOn || !isMovingReroute)
        return;

    Squad.rerouteAnchor = get<0>(route::getPoint(Squad, Squad.anchorDistance));
    Squad.hasRerouteAnchor = true;

    // In 50-seed tests, tails made marine squads bump twice as often, and some never arrived.
    if (!sim::isInfantryType(*Squad.unitType))
        storeRerouteTail(Squad);
}


// `form::submitThreadedSmoothing` prepares the route on the grid stamped with parked units, then
// copies the grid for the worker, so that the main thread can unstamp it and set up other squads.
void form::submitThreadedSmoothing(form::ThreadedSetUp_ &SetUp,
                                   sim::StampBox_ &StampBox,
                                   sim::Squad_ &Squad) {

    if (!SetUp.grid)
        SetUp.grid = new uint8_t[gc::gridBytes];
    coord::stampParked(Squad, Squad.startPosition, Squad.destination);
    prepareFormationRoute(Squad, Squad.setUpParkingPositions, Squad.setUpFacing);
    memcpy(SetUp.grid, gc::getTerrainGrid(), gc::gridBytes);

    // The worker reads the stamped cells of the grid copy from `StampBox`, which the caller owns.
    StampBox = coord::StampBox;
    SetUp.stampBox = &StampBox;
    coord::unstampParked();

    SetUp.squad = &Squad;
    workers::submitJob(smoothInThread, &SetUp);
}


// `form::finishThreadedSetUp` finishes the set-up with the parked units stamped again, as
// in the single-thread set-up.
void form::finishThreadedSetUp(const form::ThreadedSetUp_ &SetUp) {
    sim::Squad_ *Squad = SetUp.squad;
    coord::stampParked(*Squad, Squad->startPosition, Squad->destination);
    finishSetUp(*Squad, Squad->setUpParkingPositions, Squad->setUpFacing);
    coord::unstampParked();
}


// `form::advanceAnchor` limits the anchor speed by the slowest member, member lag, braking
// distance, and coordination cap. Reversing squads do not swap slots or wait for lagging members.
void form::advanceAnchor(sim::Squad_ &Squad) {
    bool isKeepingFormation = !Squad.isReversing;
    if (isKeepingFormation)
        swapSlots(Squad, false);

    float minTopSpeed = tuning::largeValue;
    float friction = tuning::largeValue;
    float depth = 0;
    float yMin = 0;
    float yMax = 0;
    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        minTopSpeed = fmin(minTopSpeed, Member.topSpeed);
        friction = fmin(friction, Member.type->friction);
        depth = fmax(depth, getAnchorToSlotDistance(Squad, Member));
        yMin = fmin(yMin, Member.slotOffset.y);
        yMax = fmax(yMax, Member.slotOffset.y);
    }
    // Leaving a column starts the reforming into lanes, with an immediate slot swap.
    bool wasInColumn = Squad.isInColumn;
    updateColumnFormation(Squad, depth, yMin, yMax);
    bool hasLeftColumn = wasInColumn && !Squad.isInColumn;
    if (hasLeftColumn && isKeepingFormation) {
        Squad.isReforming = true;
        swapSlots(Squad, true);
    }
    // The reforming ends once the members are close to their slots, or in a new column.
    float lag = measureLag(Squad);
    float lagWaitM = tuning::getForType(*Squad.unitType).lagWaitM;
    bool isLagSmall = lag <= lagWaitM;
    if (Squad.isReforming && (isLagSmall || Squad.isInColumn))
        Squad.isReforming = false;
    float waitedLag = 0;
    if (switches::IsSmoothDrivingOn && isKeepingFormation)
        waitedLag = lag;

    // Small lags cut the anchor speed in proportion, by `lagSlowdownFraction` at `lagSlowdownM`.
    float lagFraction = fmin(1.0f, waitedLag / lagSlowdownM);
    float speed = minTopSpeed * (1 - lagSlowdownFraction * lagFraction);

    // v^2 = 2 a d, with the deceleration `a` a fraction of the lowest friction.
    float remainingDistance = Squad.routeLength - Squad.anchorDistance;
    float twiceDeceleration = 2 * endDecelerationFraction * friction;
    float stoppingSpeed = sqrt(twiceDeceleration * remainingDistance);
    speed = fmin(speed, stoppingSpeed);
    speed = waitForLaggards(Squad, waitedLag, speed, lagWaitM);
    speed = fmin(speed, Squad.speedCap);
    Squad.anchorSpeed = speed;
    Squad.anchorDistance = fmin(Squad.routeLength, Squad.anchorDistance + speed * sim::TickSec);
}
