// This file steers units clear of each other with ORCA (optimal reciprocal collision avoidance,
// van den Berg et al. 2011), following the RVO2 library. Each nearby unit adds a half-plane of
// permitted velocities, and a small linear program picks the permitted velocity nearest to the
// preferred one.

#include <optional>
#include <tuple>

#include "sim.h"
#include "formation.h"
#include "mover_steps.h"
#include "maps.h"
#include "tuning.h"
#include "fast_math.h"

using namespace std;

namespace {

constexpr float orcaHorizonSec = 2.0f;           // later collisions are ignored
constexpr int orcaMaxLines = 64;                 // most units avoided at once
constexpr float memberAvoidRangeM = 2.0f;        // largest body gap between avoided members
constexpr float sharedEffort = 0.5f;             // avoidance fraction for moving units
constexpr float fullEffort = 1.0f;               // avoidance fraction for still units and crushers
constexpr float parallelEpsilon = 1e-5f;         // smaller line cross products count as parallel
constexpr float lengthEpsilon = 1e-6f;           // shorter vectors have no usable direction
constexpr float overlapM = 0.01f;                // nearer unit centers count as coinciding
constexpr float stepAsideSpeedTimeConstantSec = 0.3f;        // speed response while stepping aside
// A stopped unit steps aside only at ORCA speeds above this, in meters per second.
constexpr float minStepAsideSpeed = 1.0f;

// Half-plane of permitted velocities, bounded by a directed line.
struct OrcaLine_ {
    V2 point;            // velocity on the boundary line
    V2 direction;        // unit vector along the boundary; permitted velocities lie to its left
};


// `getLineViolation` returns how far `velocity` lies outside the permitted side of `Line`.
// Values of zero or less mean that the velocity is permitted.
float getLineViolation(const OrcaLine_ &Line, V2 velocity) {
    V2 fromVelocity = vecSub(Line.point, velocity);
    float violation = vecCross(Line.direction, fromVelocity);
    return violation;
}


// `findBestOnLine` returns the velocity on line `lineIndex`, permitted by the earlier lines and up
// to `topSpeed`, nearest `preferred` or farthest along it with `isDirectionOnly`; none if empty.
[[nodiscard]] optional<V2> findBestOnLine(span<const OrcaLine_> Lines,
                                          int lineIndex,
                                          float topSpeed,
                                          V2 preferred,
                                          bool isDirectionOnly) {

    // The points `point + t * direction` inside the top speed circle form an interval of `t`.
    //
    //             .-'''''-.   top speed circle
    //   ---------+---------+-----> direction
    //          tMin      tMax
    //
    float pointAlong = vecDot(Lines[lineIndex].point, Lines[lineIndex].direction);
    float originDist2 = vecLenSquared(Lines[lineIndex].point);
    float discriminant = squared(pointAlong) + squared(topSpeed) - originDist2;
    if (discriminant < 0)
        return {};

    float root = sqrt(discriminant);
    float tMin = -pointAlong - root;
    float tMax = -pointAlong + root;

    // A parallel earlier line permits either the whole line or none of it.
    for (int i = 0; i < lineIndex; i++) {
        float divisor = vecCross(Lines[lineIndex].direction, Lines[i].direction);
        V2 between = vecSub(Lines[lineIndex].point, Lines[i].point);
        float dividend = vecCross(Lines[i].direction, between);
        if (fabs(divisor) <= parallelEpsilon) {
            if (dividend < 0)
                return {};
            continue;
        }
        float tCross = dividend / divisor;
        if (divisor >= 0) {
            if (tCross < tMax)
                tMax = tCross;
        } else if (tCross > tMin) {
            tMin = tCross;
        }
        if (tMin > tMax)
            return {};
    }
    float t;
    if (isDirectionOnly) {
        float alignment = vecDot(preferred, Lines[lineIndex].direction);
        t = alignment > 0 ? tMax : tMin;
    } else {
        V2 fromPoint = vecSub(preferred, Lines[lineIndex].point);
        float tPreferred = vecDot(Lines[lineIndex].direction, fromPoint);
        t = clampFloat(tPreferred, tMin, tMax);
    }
    V2 velocity = vecAdd(Lines[lineIndex].point, vecMult(Lines[lineIndex].direction, t));
    return velocity;
}


// `findPermittedVelocity` returns the count of lines met, from the first, and the velocity within
// `topSpeed` that meets them, nearest `preferred` or farthest along it with `isDirectionOnly`.
tuple<int, V2> findPermittedVelocity(span<const OrcaLine_> Lines,
                                     float topSpeed,
                                     V2 preferred,
                                     bool isDirectionOnly) {

    int count = ssize(Lines);
    V2 velocity;
    if (isDirectionOnly)
        velocity = vecMult(preferred, topSpeed);
    else if (vecLenSquared(preferred) > squared(topSpeed))
        velocity = vecMult(preferred, topSpeed / vecLen(preferred));
    else
        velocity = preferred;

    // When the velocity breaks a new line, the best velocity for the lines so far lies on it.
    for (int i = 0; i < count; i++) {
        if (getLineViolation(Lines[i], velocity) <= 0)
            continue;
        optional<V2> lineVelocity = findBestOnLine(Lines, i, topSpeed, preferred, isDirectionOnly);
        if (!lineVelocity)
            return {i, velocity};

        velocity = *lineVelocity;
    }
    return {count, velocity};
}


// `findLeastViolatingVelocity`, for crowds that no velocity satisfies, returns `velocity` moved
// within `topSpeed` to minimize the largest violation of the lines from `firstFailedIndex` on.
V2 findLeastViolatingVelocity(span<const OrcaLine_> Lines,
                              int firstFailedIndex,
                              float topSpeed,
                              V2 velocity) {

    OrcaLine_ Bisectors[orcaMaxLines];
    float worstViolation = 0;
    for (int i = firstFailedIndex; i < ssize(Lines); i++) {
        // The analyzer cannot prove `firstFailedIndex` >= 0. NOLINTNEXTLINE(clang-analyzer-*)
        if (getLineViolation(Lines[i], velocity) <= worstViolation)
            continue;

        // A bisector holds the velocities that break line `i` and an earlier line equally.
        int bisectorCount = 0;
        for (int j = 0; j < i; j++) {
            float divisor = vecCross(Lines[i].direction, Lines[j].direction);
            V2 point;
            if (fabs(divisor) <= parallelEpsilon) {
                // Parallel lines that point the same way have no bisector.
                if (vecDot(Lines[i].direction, Lines[j].direction) > 0)
                    continue;
                point = vecMult(vecAdd(Lines[i].point, Lines[j].point), 0.5f);
            } else {
                V2 between = vecSub(Lines[i].point, Lines[j].point);
                float t = vecCross(Lines[j].direction, between) / divisor;
                point = vecAdd(Lines[i].point, vecMult(Lines[i].direction, t));
            }
            V2 turn = vecSub(Lines[j].direction, Lines[i].direction);
            V2 direction = vecMult(turn, 1 / vecLen(turn));

            Bisectors[bisectorCount] = OrcaLine_{
                .point = point,
                .direction = direction,
            };

            bisectorCount++;
        }
        // The search goes as far into the permitted side of line `i` as the bisectors permit.
        V2 normal = V2{
            .x = -Lines[i].direction.y,
            .y = Lines[i].direction.x,
        };

        bool isDirectionOnly = true;

        auto [failedIndex, bisectorVelocity] = findPermittedVelocity(
            span(Bisectors, bisectorCount), topSpeed, normal, isDirectionOnly);

        // When rounding errors fail the search, the velocity is not changed.
        if (failedIndex == bisectorCount)
            velocity = bisectorVelocity;
        worstViolation = getLineViolation(Lines[i], velocity);
    }
    return velocity;
}


// `getCutoffCorrection` returns the ORCA line direction and the smallest change that moves a
// relative velocity onto the edge of the cutoff disc; `fromCenter` is its offset from the center.
tuple<V2, V2> getCutoffCorrection(V2 fromCenter, float radius) {
    // A relative velocity at the disc center has no direction, and any one works there.
    float dist = vecLen(fromCenter);

    V2 outward = V2{
        .x = 1,
        .y = 0,
    };

    if (dist > lengthEpsilon)
        outward = vecMult(fromCenter, 1 / dist);

    V2 direction = vecTurnRight(outward);
    V2 correction = vecMult(outward, radius - dist);
    return {direction, correction};
}


// `getConeLegDirection` returns the unit direction of a leg of the velocity obstacle: a tangent
// to the disc of `radius`, reversed for the right leg so that the permitted side is to its left.
//
//              left leg
//            /
//   this  o -----  ( other )
//            \
//              right leg
//
V2 getConeLegDirection(V2 relativePosition, float radius, bool isLeftLeg) {
    float dist2 = vecLenSquared(relativePosition);
    float legLength = sqrt(dist2 - squared(radius));
    float side = isLeftLeg ? 1.0f : -1.0f;
    float x = relativePosition.x;
    float y = relativePosition.y;
    float legX = x * legLength - side * y * radius;
    float legY = side * x * radius + y * legLength;

    V2 leg = V2{
        .x = legX,
        .y = legY,
    };

    V2 direction = vecMult(leg, side / dist2);
    return direction;
}


// `makeOrcaLine` builds the half-plane of velocities that avoid another unit for `orcaHorizonSec`:
// this unit takes the fraction `effort` of `u`, the smallest change out of the velocity obstacle.
//
//   Relative velocity space, with x to the right and y up:
//
//                             left leg
//                         _.-'
//                     _.-'
//                 _.-'.---.
//   origin  o _.-'   /  c  \           c = relativePosition / cutoffSec
//             '-._   \     /           cutoff disc radius = combinedRadius / cutoffSec
//                 '-._'---'
//                     '-._
//                         '-._
//                             right leg
//
//   The legs run from the origin and touch the cutoff disc. The velocity obstacle is the disc
//   plus the part of the cone between the legs beyond it.
//
OrcaLine_ makeOrcaLine(V2 relativePosition,
                       V2 relativeVelocity,
                       float combinedRadius,
                       float effort,
                       V2 velocity) {

    // Overlapping units must separate fully within one tick, so that their horizon is one tick.
    float radius2 = squared(combinedRadius);
    bool isApart = vecLenSquared(relativePosition) > radius2;
    float cutoffSec = isApart ? orcaHorizonSec : sim::TickSec;
    V2 cutoffCenter = vecMult(relativePosition, 1 / cutoffSec);
    V2 fromCenter = vecSub(relativeVelocity, cutoffCenter);
    float cutoffRadius = combinedRadius / cutoffSec;

    // The disc edge is nearest between the tangent points on the origin side, a leg elsewhere.
    float alongOffset = vecDot(fromCenter, relativePosition);
    float limit2 = radius2 * vecLenSquared(fromCenter);
    bool isOnCutoffDisc = alongOffset < 0 && squared(alongOffset) > limit2;
    V2 direction;
    V2 u;
    if (!isApart || isOnCutoffDisc) {
        tie(direction, u) = getCutoffCorrection(fromCenter, cutoffRadius);
    } else {
        // On a leg, `u` moves the relative velocity onto its projection on the leg.
        bool isLeftLeg = vecCross(relativePosition, fromCenter) > 0;
        direction = getConeLegDirection(relativePosition, combinedRadius, isLeftLeg);
        float along = vecDot(relativeVelocity, direction);
        u = vecSub(vecMult(direction, along), relativeVelocity);
    }
    V2 point = vecAdd(velocity, vecMult(u, effort));

    return OrcaLine_{
        .point = point,
        .direction = direction,
    };
}


// `getSeparatedOffset` returns `relativePosition`, or for one too short to give a direction, a
// small offset along x whose sign follows the index order, so that the two units move apart.
V2 getSeparatedOffset(V2 relativePosition, int unitIndex, int otherIndex) {
    if (vecLenSquared(relativePosition) >= squared(overlapM))
        return relativePosition;

    float side = unitIndex < otherIndex ? 1.0f : -1.0f;

    V2 separated = V2{
        .x = side * overlapM,
        .y = 0,
    };

    return separated;
}


// `canReachWithin` tells whether two units come nearer than `reach` within `horizonSec`, from
// the closest approach of `relativePosition` shrinking by `relativeVelocity` per second.
bool canReachWithin(V2 relativePosition, V2 relativeVelocity, float reach, float horizonSec) {
    float speed2 = vecLenSquared(relativeVelocity);
    float closestSec = 0;
    if (speed2 > squared(lengthEpsilon))
        closestSec = vecDot(relativePosition, relativeVelocity) / speed2;
    closestSec = clampFloat(closestSec, 0, horizonSec);
    V2 closestOffset = vecSub(relativePosition, vecMult(relativeVelocity, closestSec));
    bool isReached = vecLenSquared(closestOffset) < squared(reach);
    return isReached;
}


// `getStopSec` returns when `Unit` at `preferred` comes level with a parking position ahead and
// within one radius of its travel line, capped at `orcaHorizonSec`, else `orcaHorizonSec` itself.
float getStopSec(const sim::Unit_ &Unit, V2 preferred) {
    float speed2 = vecLenSquared(preferred);
    if (speed2 <= squared(lengthEpsilon))
        return orcaHorizonSec;

    V2 toParking = vecSub(Unit.parkingPosition, Unit.position);
    float abreastSec = vecDot(toParking, preferred) / speed2;
    V2 abreastOffset = vecSub(toParking, vecMult(preferred, abreastSec));
    float radius = Unit.type->radius;

    bool isParkingAhead = abreastSec > 0;
    bool isParkingOnPath = vecLenSquared(abreastOffset) <= squared(radius);
    if (!isParkingAhead || !isParkingOnPath)
        return orcaHorizonSec;

    float stopSec = fmin(abreastSec, orcaHorizonSec);
    return stopSec;
}


// `stepAside` drives `Unit` along `newVelocity` (of length `newSpeed`) and returns the steering;
// the target speed is the part of that velocity along the drive direction, 0 when it points back.
float stepAside(sim::Unit_ &Unit, V2 newVelocity, float newSpeed) {
    Unit.isOrcaAvoiding = true;
    Unit.orcaAvoidanceSec += sim::TickSec;
    float alignment = vecDot(sim::getDriveDirection(Unit), newVelocity) / newSpeed;
    float targetSpeed = newSpeed * fmax(0.0f, alignment);
    mover::accelerateTowardSpeed(Unit, targetSpeed, stepAsideSpeedTimeConstantSec);

    // A reversing unit points its rear along the velocity.
    V2 heading = Unit.isReversing ? vecMult(newVelocity, -1.0f) : newVelocity;
    float steering = mover::steerTo(Unit, heading);
    return steering;
}

}        // --------------------- END namespace ---------------------


// `form::computeOrcaVelocity` returns the velocity nearest `preferredVelocity`, up to top speed,
// that avoids `avoidedUnits` (all, or moving squad members) within the ORCA horizon.
V2 form::computeOrcaVelocity(int unitIndex,
                             V2 preferredVelocity,
                             form::OrcaAvoidedUnits avoidedUnits) {

    OrcaLine_ Lines[orcaMaxLines];
    float speed = vecLen(sim::Units[unitIndex].velocity);
    float margin = tuning::getForType(*sim::Units[unitIndex].type).orcaMarginM;
    int lineCount = 0;

    // Units past the line limit are ignored in index order, not by distance.
    for (int i = 0; i < sim::UnitCount && lineCount < orcaMaxLines; i++) {
        if (i == unitIndex || sim::Units[i].isCarried)
            continue;

        // The unit drives through units that board it (with `--squadscoordination`), and
        // through enemy infantry that it can crush (with `--crush`), instead of avoiding them.
        if (switches::IsSquadCoordinationOn && sim::isBoarding(sim::Units[i], unitIndex))
            continue;
        if (switches::IsCrushOn && sim::canCrush(sim::Units[unitIndex], sim::Units[i]))
            continue;

        V2 offset = vecSub(sim::Units[i].position, sim::Units[unitIndex].position);
        V2 relativePosition = getSeparatedOffset(offset, unitIndex, i);
        float radiusSum = sim::Units[unitIndex].type->radius + sim::Units[i].type->radius;
        float combinedRadius = radiusSum + margin;
        float otherSpeed = vecLen(sim::Units[i].velocity);
        bool isSameSquad = sim::Units[i].squadIndex == sim::Units[unitIndex].squadIndex;

        // Infantry members of one squad add no ORCA lines for each other. TODO: confirm why.
        bool isUnitInfantry = sim::isInfantryType(*sim::Units[unitIndex].type);
        bool isOtherInfantry = sim::isInfantryType(*sim::Units[i].type);
        if (isSameSquad && isUnitInfantry && isOtherInfantry)
            continue;

        // Squad members count only at gaps up to `memberAvoidRangeM`. TODO: confirm why.
        float range = combinedRadius + (speed + otherSpeed) * orcaHorizonSec;
        if (isSameSquad)
            range = combinedRadius + memberAvoidRangeM;
        if (vecLenSquared(relativePosition) > squared(range))
            continue;

        // Still units (stopped or reorienting) and other squads need `OrcaAvoidedUnits::ALL`.
        bool isStill = sim::Units[i].isStopped || sim::Units[i].isReorienting;
        bool isWrongSquad = avoidedUnits == form::OrcaAvoidedUnits::MOVING_MEMBERS && !isSameSquad;
        if (avoidedUnits != form::OrcaAvoidedUnits::ALL && (isStill || isWrongSquad))
            continue;

        V2 otherVelocity = sim::Units[i].velocity;
        if (isStill) {
            otherVelocity = V2{
                .x = 0,
                .y = 0,
            };
        }
        // Current velocities would add lines across paths that are clear at `preferredVelocity`.
        V2 preferredRelative = vecSub(preferredVelocity, otherVelocity);
        float checkSec = orcaHorizonSec;
        if (isStill)
            checkSec = getStopSec(sim::Units[unitIndex], preferredVelocity);
        bool isSafe =
            !canReachWithin(relativePosition, preferredRelative, combinedRadius, checkSec);
        if (isSafe)
            continue;

        // Still units and crushers (with `--crush`) do not take their half of the avoidance.
        bool isCrusher =
            switches::IsCrushOn && sim::canCrush(sim::Units[i], sim::Units[unitIndex]);
        float effort = isStill || isCrusher ? fullEffort : sharedEffort;
        V2 currentRelative = vecSub(sim::Units[unitIndex].velocity, otherVelocity);
        Lines[lineCount] = makeOrcaLine(relativePosition, currentRelative, combinedRadius, effort,
                                        sim::Units[unitIndex].velocity);
        lineCount++;
    }
    // Without a velocity that meets all lines, take the one that breaks them the least.
    float topSpeed = sim::Units[unitIndex].topSpeed;
    bool isDirectionOnly = false;

    auto [failedIndex, velocity] = findPermittedVelocity(span(Lines, lineCount), topSpeed,
                                                         preferredVelocity, isDirectionOnly);

    if (failedIndex < lineCount) {
        velocity =
            findLeastViolatingVelocity(span(Lines, lineCount), failedIndex, topSpeed, velocity);
    }
    return velocity;
}


// `form::stepAsideForMembers` moves a stopped unit aside for moving squad members and returns
// the steering; with no member near, or with `--orca` off, the unit turns to its facing.
float form::stepAsideForMembers(int index) {
    if (switches::IsOrcaOn) {
        // With a zero preferred velocity, ORCA returns the velocity that makes room.
        V2 velocity = form::computeOrcaVelocity(index,
                                                V2{
                                                    .x = 0,
                                                    .y = 0,
                                                },
                                                form::OrcaAvoidedUnits::MOVING_MEMBERS);

        // The unit moves only when the position that it reaches in 1 second is in sight.
        V2 ahead = vecAdd(sim::Units[index].position, velocity);
        float speed = vecLen(velocity);
        if (speed > minStepAsideSpeed && maps::isWayClear(sim::Units[index], ahead)) {
            sim::Units[index].hasSteppedAside = true;
            float steering = stepAside(sim::Units[index], velocity, speed);
            return steering;
        }
    }
    // A unit that stepped aside drives again once it is farther than `reach` from its waypoint.
    float dist2 = vecLenSquared(vecSub(sim::Units[index].waypoint, sim::Units[index].position));
    if (sim::Units[index].hasSteppedAside && dist2 > squared(sim::Units[index].reach)) {
        sim::Units[index].hasSteppedAside = false;
        sim::Units[index].isStopped = false;
    }
    float steering = mover::steerTo(sim::Units[index], sim::Units[index].facing);
    return steering;
}
