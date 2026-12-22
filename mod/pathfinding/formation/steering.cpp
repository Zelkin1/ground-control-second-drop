// This file steers each squad member for one tick while its squad moves in formation. Each
// member follows its slot, and the slot moves with the squad anchor along the route. When the
// slot is far or out of sight, the member drives back to its lane instead. ORCA avoidance
// (Optimal Reciprocal Collision Avoidance between nearby units), detours, bend speed limits,
// and the final approach to the parking position are applied on top.

#include <cstring>
#include <optional>

#include "sim.h"
#include "formation.h"
#include "route.h"
#include "mover_steps.h"
#include "maps.h"
#include "tuning.h"
#include "neural.h"
#include "fast_math.h"

using namespace std;

namespace {

constexpr float progressBehindM = 10.0f;        // route progress search window behind the unit
constexpr float progressAheadM = 30.0f;         // route progress search window ahead
constexpr float rejoinBehindM = 12.0f;          // lag behind the slot that starts a rejoin
constexpr float rejoinLookM = 10.0f;            // farthest rejoin point ahead of the unit
constexpr float rejoinStepM = 2.5f;             // spacing of rejoin point candidates
constexpr float noLaneRejoinM = 60.0f;          // farthest rejoin point when lanes are off
constexpr float pursuitMinM = 6.0f;             // shortest pursuit look distance
constexpr float pursuitMaxM = 16.0f;            // longest pursuit look distance
constexpr float pursuitStepM = 2.0f;            // spacing of pursuit point candidates
constexpr float pursuitMinAheadM = 2.0f;        // nearest pursuit point candidate
constexpr float catchUpGain = 0.8f;             // extra speed per meter of lag behind the slot
// Ahead of the slot: lowest fraction of the anchor speed.
constexpr float aheadSpeedFloorFraction = 0.5f;
// Ahead of the slot: braking deceleration, fraction of friction.
constexpr float aheadDecelerationFraction = 0.2f;
constexpr float columnAheadSpeedFloorFraction = 0.2f;          // same as above, in a column
constexpr float columnAheadDecelerationFraction = 0.5f;        // same as above, in a column
// Below this friction, units brake harder ahead of the slot: only the Order light tank (30).
constexpr float lowFrictionLimit = 50.0f;
constexpr float slotGain = 0.8f;        // correction speed per meter of slot offset
// Fraction of friction planned for arrival braking.
constexpr float arrivalBrakingFraction = 0.7f;
constexpr float arrivalSlackM = 0.5f;        // arrival braking ends this far before target
// Fraction of friction planned to brake at parking.
constexpr float endBrakingFraction = 0.3f;
// Smaller ORCA changes are ignored (0.5 m/s).
constexpr float avoidanceMinChangeSquared = 0.25f;
constexpr float waitSpeedFraction = 0.25f;        // slower fraction of top speed counts as waiting
constexpr float orcaWaitLimitSec = 3.0f;          // longer ORCA waits turn avoidance off
constexpr float avoidanceOffSec = 2.0f;           // how long avoidance then stays off
constexpr float bendLookMinM = 8.0f;              // shortest look distance to the bend point
constexpr float bendMinDistanceM = 1.0f;          // nearer bend points do not limit speed
constexpr float bendMinSine = 0.05f;              // smaller bend angles count as straight
constexpr float bendFloorFraction = 0.2f;         // lowest bend speed limit, fraction of top speed
constexpr float brakeLookMarginM = 1.0f;          // shortest brake look distance past the radius
constexpr float steerMinDistanceM = 0.5f;         // nearer targets give no steering
constexpr float steerMinSpeed = 0.5f;             // slower velocities give no usable direction
constexpr float parkingSpeed = 2.0f;              // slower units stop at their parking position
constexpr float endStopReachM = 1.0f;             // nearer parking positions count as reached
// Facing within about 30 degrees of formation.
constexpr float waitAheadMinCosine = 0.87f;
constexpr float reverseAlignCosine = 0.95f;        // rear within about 18 degrees of the target

// The point a unit drives toward this tick, and how it drives there.
struct DriveTarget_ {
    V2 point;
    bool isRejoining;          // drive straight to `point` to get back onto the lane
    bool isPursuing;           // chase a lane point ahead at `pursuitSpeed`
    float pursuitSpeed;        // speed toward `point` while pursuing
};


// `isRejoinPointUsable` checks that a rejoin candidate is beyond the unit `reach` and that the
// unit fits there without touching terrain. Without `--smoothdriving`, it accepts every candidate.
bool isRejoinPointUsable(const sim::Unit_ &Unit, V2 point, float reach2) {
    if (!switches::IsSmoothDrivingOn)
        return true;

    // A candidate within `reach` would count as reached at once and leave the unit in place.
    if (vecLenSquared(vecSub(point, Unit.position)) <= reach2)
        return false;

    bool isClear = maps::isCircleClear(point, Unit.type->radius, Unit.type->terrainClass);
    return isClear;
}


// `findRejoinTarget` picks where a unit drives to get back onto its lane: the farthest usable
// point in sight, up to its slot or `rejoinLookM`, trying lane points first, then route points.
//
//   Route distances ahead of the unit, facing along the route:
//
//   unit                                   slot, or `rejoinLookM` ahead if nearer
//    o-----x-----x-----x-----x-----x-----x-----x
//          <---------- tried from the far end, every `rejoinStepM`
//
V2 findRejoinTarget(const sim::Squad_ &Squad,
                    const sim::Unit_ &Unit,
                    V2 slot,
                    float slotDistance) {

    float lag = slotDistance - Unit.routeProgress;
    float start = clampFloat(lag, 0, rejoinLookM);
    float reach2 = squared(Unit.reach);
    for (bool isOnRoute : {false, true}) {
        float ahead = start;
        while (ahead >= 0) {
            float distance = Unit.routeProgress + ahead;
            V2 point;
            if (isOnRoute)
                point = route::getExtendedPoint(Squad, distance);
            else
                point = form::getLanePoint(Squad, Unit, distance);
            bool isUsable = isRejoinPointUsable(Unit, point, reach2);
            if (isUsable && maps::isWayClear(Unit, point))
                return point;
            ahead -= rejoinStepM;
        }
    }
    // The final fallback, the route point at the unit route progress, can be out of sight.
    if (switches::IsSmoothDrivingOn) {
        if (maps::isWayClear(Unit, slot))
            return slot;
        V2 lanePoint = form::getLanePoint(Squad, Unit, Unit.routeProgress);
        if (maps::isWayClear(Unit, lanePoint))
            return lanePoint;
    }
    V2 routePoint = route::getExtendedPoint(Squad, Unit.routeProgress);
    return routePoint;
}


// `findPursuitTarget` looks for a lane point in sight at a look distance that grows with speed,
// as in pure pursuit steering, trying nearer points when hidden; empty when none is in sight.
[[nodiscard]] optional<V2> findPursuitTarget(const sim::Squad_ &Squad, const sim::Unit_ &Unit) {
    float lookSec = tuning::getForType(*Unit.type).pursuitLookSec;
    float lookDist = lookSec * vecLen(Unit.velocity);
    float ahead = clampFloat(lookDist, pursuitMinM, pursuitMaxM);
    while (ahead >= pursuitMinAheadM) {
        V2 point = form::getLanePoint(Squad, Unit, Unit.routeProgress + ahead);
        if (maps::isWayClear(Unit, point))
            return point;
        ahead -= pursuitStepM;
    }
    return {};
}


// `slowDownAhead` returns the speed of a unit ahead of its slot: at least a fraction of the anchor
// speed, braked gently from the current one. Without `--smoothdriving`, it returns `catchUpSpeed`.
float slowDownAhead(const sim::Squad_ &Squad, const sim::Unit_ &Unit, float catchUpSpeed) {
    if (!switches::IsSmoothDrivingOn)
        return catchUpSpeed;

    // In a column, members that drop back slowly would run into those merging in front of them.
    float floorFraction = aheadSpeedFloorFraction;
    float decelerationFraction = aheadDecelerationFraction;
    if (Squad.isInColumn) {
        floorFraction = columnAheadSpeedFloorFraction;
        decelerationFraction = columnAheadDecelerationFraction;
    }
    float floorSpeed = floorFraction * Squad.anchorSpeed;
    float deceleration = decelerationFraction * Unit.type->friction;

    // The mover brakes at 16% of `deceleration` toward a target speed one tick lower.
    float brakingSec = sim::TickSec;

    // Braking from the drive speed for all unit types hurt the Phoenix averages.
    float brakedSpeed = vecLen(Unit.velocity);
    if (Unit.type->friction < lowFrictionLimit) {
        // Aiming lower keeps these units from running ahead, but hurt the others' averages.
        brakingSec = tuning::speedTimeConstantSec;

        // The throttle sets only the drive speed, below the total speed of a sliding hover.
        brakedSpeed = vecDot(Unit.velocity, sim::getDriveDirection(Unit));
    }
    float gentleSpeed = brakedSpeed - deceleration * brakingSec;
    float minSpeed = fmax(floorSpeed, gentleSpeed);
    float speed = fmax(catchUpSpeed, minSpeed);
    return speed;
}


// `findRejoinTargetWithoutLanes` picks the rejoin point with lanes off: the farthest point in
// sight up to the anchor and `noLaneRejoinM` ahead, else the point at the unit route progress.
V2 findRejoinTargetWithoutLanes(const sim::Squad_ &Squad, const sim::Unit_ &Unit) {
    float maxDistance = Unit.routeProgress + noLaneRejoinM;
    float distance = fmin(Squad.anchorDistance, maxDistance);
    while (distance > Unit.routeProgress) {
        V2 point = form::getLanePoint(Squad, Unit, distance);
        if (maps::isWayClear(Unit, point))
            return point;
        distance -= rejoinStepM;
    }
    V2 progressPoint = form::getLanePoint(Squad, Unit, Unit.routeProgress);
    return progressPoint;
}


// `getVelocityToward` returns the velocity of the given speed along `toPoint`. `distance` is
// the length of `toPoint`, and a zero distance gives a zero velocity.
V2 getVelocityToward(V2 toPoint, float distance, float speed) {
    float factor = 0;
    if (distance > 0)
        factor = speed / distance;
    V2 velocity = vecMult(toPoint, factor);
    return velocity;
}


// `applyAvoidance` replaces the preferred velocity with the ORCA velocity that avoids nearby units
// (with `--orca`), and tracks how long the unit waits for others while avoiding.
V2 applyAvoidance(int index, V2 preferredVelocity) {
    if (!switches::IsOrcaOn)
        return preferredVelocity;

    V2 orcaVelocity =
        form::computeOrcaVelocity(index, preferredVelocity, form::OrcaAvoidedUnits::ALL);
    V2 aheadPoint = vecAdd(sim::Units[index].position, orcaVelocity);
    sim::Units[index].avoidanceOffSec -= sim::TickSec;

    // The ORCA velocity is used only when its point after 1 second of travel is in sight.
    float change2 = vecLenSquared(vecSub(orcaVelocity, preferredVelocity));
    bool isAvoidanceOn = sim::Units[index].avoidanceOffSec <= 0;
    bool isChanged = change2 >= avoidanceMinChangeSquared;
    if (!isAvoidanceOn || !isChanged || !maps::isWayClear(sim::Units[index], aheadPoint))
        return preferredVelocity;

    sim::Units[index].isOrcaAvoiding = true;
    sim::Units[index].orcaAvoidanceSec += sim::TickSec;

    // A unit that waits for others too long drives without avoidance. TODO: confirm the purpose.
    float waitSpeed = waitSpeedFraction * sim::Units[index].topSpeed;
    bool isSlow = vecLen(sim::Units[index].velocity) < waitSpeed;
    bool isWaiting = isSlow && vecLen(preferredVelocity) > waitSpeed;
    if (isWaiting)
        sim::Units[index].orcaWaitSec += sim::TickSec;
    else
        sim::Units[index].orcaWaitSec = 0;
    if (sim::Units[index].orcaWaitSec > orcaWaitLimitSec) {
        sim::Units[index].orcaWaitSec = 0;
        sim::Units[index].avoidanceOffSec = avoidanceOffSec;
    }
    return orcaVelocity;
}


// `limitSpeedForBend` caps the target speed so that the unit, at `speed`, can turn onto a lane
// point ahead, on the circular arc that is tangent to the heading and passes through the point:
//
//                    * bend point
//                  /
//         chord  /
//              /  theta
//   unit   o -------------> heading
//
float limitSpeedForBend(const sim::Squad_ &Squad,
                        const sim::Unit_ &Unit,
                        float speed,
                        float targetSpeed) {

    float lookSec = tuning::getForType(*Unit.type).farBendLookSec;
    float lookDist = fmax(bendLookMinM, lookSec * speed);
    V2 bendPoint = form::getLanePoint(Squad, Unit, Unit.routeProgress + lookDist);
    V2 chord = vecSub(bendPoint, Unit.position);
    float chordLength = vecLen(chord);
    if (chordLength <= bendMinDistanceM)
        return targetSpeed;

    float sine = fabs(vecCross(Unit.heading, chord)) / chordLength;
    if (sine <= bendMinSine)
        return targetSpeed;

    // The arc radius is `chordLength / (2 sine)`, and the turn rate allows `turnRate * radius`.
    float arcSpeed = Unit.type->turnRate * chordLength / (2 * sine);

    // Route smoothing applies the same margin, and the floor keeps units moving in sharp bends.
    float bendSpeed = arcSpeed * form::bendSpeedMargin;
    float floorSpeed = bendFloorFraction * Unit.topSpeed;
    float maxSpeed = fmax(bendSpeed, floorSpeed);
    float limitedSpeed = fmin(targetSpeed, maxSpeed);
    return limitedSpeed;
}


// `steerProportionally` returns a steering value proportional to the heading error, signed as in
// `mover::steerTo()`, saturating at the angle turned in the faction heading time constant.
float steerProportionally(const sim::Unit_ &Unit, V2 direction) {
    if (vecLenSquared(direction) == 0)
        return 0;

    float cross = vecCross(Unit.heading, direction);
    float alignment = vecDot(Unit.heading, direction);
    float angle = atan2(cross, alignment);
    float timeConstantSec = tuning::getForType(*Unit.type).headingTimeConstantSec;
    float saturationAngle = Unit.type->turnRate * timeConstantSec;
    float steering = clampFloat(-angle / saturationAngle, -1, 1);
    return steering;
}


// `getPursuitSpeed` returns the anchor speed plus a catch-up speed proportional to `lag`, the
// route distance by which the unit trails its slot, negative when the unit is ahead of its slot.
float getPursuitSpeed(const sim::Squad_ &Squad, const sim::Unit_ &Unit, float lag) {
    float speed = Squad.anchorSpeed + catchUpGain * lag;
    if (lag < 0)
        speed = slowDownAhead(Squad, Unit, speed);
    float pursuitSpeed = clampFloat(speed, 0, Unit.topSpeed);
    return pursuitSpeed;
}


// `getTurnInSpeed` returns the highest speed at which the unit can curve into its parking
// position, `toParking` away, without overshooting and looping back. Used with `--smoothdriving`.
float getTurnInSpeed(const sim::Unit_ &Unit, V2 toParking, float distance, float speed) {
    // The velocity gives no usable direction when the unit barely moves.
    V2 motion = sim::getDriveDirection(Unit);
    if (speed > steerMinSpeed)
        motion = vecMult(Unit.velocity, 1 / speed);

    // The turn-in circle touches `motion` at the unit and passes through the parking position.
    float sine = 1;
    if (vecDot(motion, toParking) > 0 && distance > 0)
        sine = fabs(vecCross(motion, toParking)) / distance;
    if (sine <= 0)
        return tuning::largeValue;

    // The chord to the parking position, at the angle `a` to `motion`, spans `2 radius sin a`.
    float radius = distance / (2 * sine);

    // At a higher speed, the heading turns too slowly to follow the circle.
    float turnLimitedSpeed = Unit.type->turnRate * radius;

    // At a higher speed, the throttle cannot bend the velocity enough, mostly for hovers.
    float accelerationLimitedSpeed = sqrt(Unit.acceleration * radius);
    float turnInSpeed = fmin(turnLimitedSpeed, accelerationLimitedSpeed);
    return turnInSpeed;
}


// `getEndSpeed` returns the speed that stops the unit at the parking position by `v^2 = 2 a d`,
// with `endBrakingFraction` of friction after the current tick, capped by `getTurnInSpeed`.
float getEndSpeed(const sim::Unit_ &Unit, V2 toParking, float distance, float speed) {
    float brakingDist = fmax(0.0f, distance - speed * sim::TickSec);
    float endSpeed2 = 2 * endBrakingFraction * Unit.type->friction * brakingDist;
    float endSpeed = sqrt(endSpeed2);
    if (switches::IsSmoothDrivingOn)
        endSpeed = fmin(endSpeed, getTurnInSpeed(Unit, toParking, distance, speed));
    endSpeed = fmin(Unit.topSpeed, endSpeed);
    return endSpeed;
}


// `isWaitingAhead` checks whether a unit facing along the formation, with its slot behind it and
// little forward preferred motion, should wait for the slot instead of turning around toward it.
bool isWaitingAhead(const sim::Unit_ &Unit,
                    V2 forward,
                    V2 toTarget,
                    V2 preferredVelocity,
                    bool isDrivingAtSlot) {

    if (!switches::IsSmoothDrivingOn || !isDrivingAtSlot)
        return false;

    V2 drive = sim::getDriveDirection(Unit);
    bool isFacingForward = vecDot(drive, forward) >= waitAheadMinCosine;
    bool isSlotBehind = vecDot(toTarget, drive) < 0;
    bool isSlowForward = vecDot(preferredVelocity, drive) < steerMinSpeed;
    bool isWaiting = isFacingForward && isSlotBehind && isSlowForward;
    return isWaiting;
}


// `updateRouteProgress` moves the route progress to the nearest route point in a window around
// the previous progress; only `--smoothdriving` lets it move back. TODO: confirm the reason.
void updateRouteProgress(const sim::Squad_ &Squad, sim::Unit_ &Unit) {
    float endDist = Unit.routeProgress + progressAheadM;
    if (switches::IsSmoothDrivingOn) {
        float startDist = fmax(0.0f, Unit.routeProgress - progressBehindM);
        Unit.routeProgress = form::projectOntoRoute(Squad, Unit.position, startDist, endDist);
        return;
    }
    float startDist = Unit.routeProgress;
    float projected = form::projectOntoRoute(Squad, Unit.position, startDist, endDist);
    Unit.routeProgress = fmax(Unit.routeProgress, projected);
}


// `chooseDriveTarget` picks the slot when it is in sight and not too far ahead, else a rejoin
// point; with `--smoothdriving`, a unit far from its slot pursues a forward lane point instead.
DriveTarget_ chooseDriveTarget(const sim::Squad_ &Squad,
                               const sim::Unit_ &Unit,
                               V2 slot,
                               float slotDistance,
                               bool isBeforeEndBlend) {

    DriveTarget_ Drive = {
        .point = slot,
        .isRejoining = false,
        .isPursuing = false,
        .pursuitSpeed = 0,
    };

    if (!switches::IsSmoothDrivingOn) {
        Drive.isRejoining = !maps::isWayClear(Unit, slot);
        if (Drive.isRejoining)
            Drive.point = findRejoinTargetWithoutLanes(Squad, Unit);
        return Drive;
    }
    // Within `endBlendM` of the route end, the unit drives at its slot instead of pursuing.
    float lag = slotDistance - Unit.routeProgress;
    Drive.isRejoining = lag > rejoinBehindM || !maps::isWayClear(Unit, slot);
    float pursuitSlotM = tuning::getForType(*Unit.type).pursuitSlotM;
    bool isFarFromSlot = vecLen(vecSub(slot, Unit.position)) > pursuitSlotM;
    if (Drive.isRejoining) {
        Drive.point = findRejoinTarget(Squad, Unit, slot, slotDistance);
    } else if (isBeforeEndBlend && isFarFromSlot) {
        optional<V2> pursuitPoint = findPursuitTarget(Squad, Unit);
        Drive.isPursuing = pursuitPoint.has_value();
        Drive.point = pursuitPoint.value_or(slot);
        Drive.pursuitSpeed = getPursuitSpeed(Squad, Unit, lag);
    }
    return Drive;
}


// `applyEndSection` drives the unit straight to its parking position when it is in sight, in the
// end section with `--smoothdriving` and no detour; returns true when it drives straight.
bool applyEndSection(const sim::Unit_ &Unit,
                     float anchorRemainingM,
                     bool isDetouring,
                     DriveTarget_ &Drive) {

    // In a shorter end section, low-friction units turn in too late and too fast, and loop past.
    float brakingM = squared(Unit.topSpeed) / (2 * endBrakingFraction * Unit.type->friction);
    float endSectionM = fmax(form::endBlendM, brakingM);
    bool isNearEnd = anchorRemainingM <= endSectionM;
    bool isEndSection = switches::IsSmoothDrivingOn && isNearEnd && !isDetouring;
    bool isApproaching = isEndSection && maps::isWayClear(Unit, Unit.parkingPosition);
    if (isApproaching) {
        Drive.point = Unit.parkingPosition;
        Drive.isRejoining = false;
        Drive.isPursuing = false;
    } else if (isEndSection) {
        Drive.isRejoining = true;
        Drive.isPursuing = false;
    }
    return isApproaching;
}


// `getPreferredVelocity` returns the velocity without avoidance: straight at the parking position
// or a rejoin point, or, at the slot, the anchor motion plus a correction toward the slot.
V2 getPreferredVelocity(const sim::Squad_ &Squad,
                        const sim::Unit_ &Unit,
                        const DriveTarget_ &Drive,
                        V2 forward,
                        V2 toTarget,
                        float targetDistance,
                        bool isApproaching,
                        float endSpeed) {

    // The target moves with the anchor, so that the anchor speed adds to the braking speed.
    float brakingDist = fmax(0.0f, targetDistance - arrivalSlackM);
    float brakingSpeed = sqrt(2 * arrivalBrakingFraction * Unit.type->friction * brakingDist);
    float maxSpeed = fmin(Unit.topSpeed, brakingSpeed + Squad.anchorSpeed);

    V2 velocity;
    if (isApproaching) {
        velocity = getVelocityToward(toTarget, targetDistance, endSpeed);
    } else if (Drive.isRejoining) {
        velocity = getVelocityToward(toTarget, targetDistance, maxSpeed);
    } else {
        V2 motion = vecMult(forward, Squad.anchorSpeed);
        V2 correction = vecMult(toTarget, slotGain);
        velocity = vecAdd(motion, correction);
    }
    float speed = vecLen(velocity);
    if (speed > maxSpeed)
        velocity = vecMult(velocity, maxSpeed / speed);

    // The pursuit speed is not limited by `maxSpeed`. TODO: confirm why.
    if (Drive.isPursuing)
        velocity = getVelocityToward(toTarget, targetDistance, Drive.pursuitSpeed);
    return velocity;
}


// `isHeadingBlocked` checks for terrain on the straight line ahead in the drive direction.
// The look distance grows with speed and is never shorter than the unit radius plus a margin.
bool isHeadingBlocked(const sim::Unit_ &Unit, float speed) {
    float minDist = Unit.type->radius + brakeLookMarginM;
    float lookSec = tuning::getForType(*Unit.type).brakeLookSec;
    float lookDist = fmax(speed * lookSec, minDist);
    V2 direction = sim::getDriveDirection(Unit);
    V2 point = vecAdd(Unit.position, vecMult(direction, lookDist));
    bool isBlocked = !maps::isWayClear(Unit, point);
    return isBlocked;
}


// `getTargetSpeed` turns the avoidance velocity, of length `avoidanceSpeed`, into a target speed
// along the drive direction; `--smoothdriving` slows it for bends and stops it before terrain.
float getTargetSpeed(const sim::Squad_ &Squad,
                     const sim::Unit_ &Unit,
                     V2 avoidanceVelocity,
                     float avoidanceSpeed,
                     float speed,
                     bool isApproaching,
                     float endSpeed) {

    // The throttle sets only the speed along the drive direction; none behind the unit counts.
    float targetSpeed = 0;
    if (avoidanceSpeed > 0) {
        float alignment = vecDot(sim::getDriveDirection(Unit), avoidanceVelocity) / avoidanceSpeed;
        targetSpeed = avoidanceSpeed * fmax(0.0f, alignment);
    }
    if (isApproaching)
        targetSpeed = fmin(targetSpeed, endSpeed);
    if (switches::IsSmoothDrivingOn) {
        targetSpeed = limitSpeedForBend(Squad, Unit, speed, targetSpeed);
        if (isHeadingBlocked(Unit, speed))
            targetSpeed = 0;
    }
    return targetSpeed;
}


// The motion that a unit is about to drive this tick, before avoidance.
struct DriveMotion_ {
    V2 preferredVelocity;        // velocity without avoidance
    V2 toTarget;                 // vector from the unit to its drive target
    float targetDistance;        // length of `toTarget`
    float speed;                 // current speed
    bool isApproaching;          // driving straight to the parking position
    float endSpeed;              // speed limit for stopping at the parking position
    bool isWaiting;              // waiting for its slot, without steering at the target
};


// `driveWithAvoidance` applies avoidance, sets the throttle, and returns the steering value. It
// stores the target speed and direction as `form::computeTeacherLabel()` labels, also in reverse.
float driveWithAvoidance(int index, const sim::Squad_ &Squad, const DriveMotion_ &Motion) {
    V2 avoidanceVelocity = applyAvoidance(index, Motion.preferredVelocity);
    float avoidanceSpeed = vecLen(avoidanceVelocity);
    float targetSpeed = getTargetSpeed(Squad, sim::Units[index], avoidanceVelocity, avoidanceSpeed,
                                       Motion.speed, Motion.isApproaching, Motion.endSpeed);
    mover::accelerateTowardSpeed(sim::Units[index], targetSpeed, tuning::speedTimeConstantSec);

    // Too slow an avoidance velocity gives no direction; the target direction is used instead.
    sim::Units[index].targetSpeed = targetSpeed;
    sim::Units[index].targetDirection = sim::Units[index].heading;
    if (avoidanceSpeed > steerMinSpeed) {
        sim::Units[index].targetDirection = avoidanceVelocity;
        float steering = form::steerToward(sim::Units[index], avoidanceVelocity);
        return steering;
    }
    if (Motion.isWaiting)
        return 0;
    if (Motion.targetDistance > steerMinDistanceM) {
        sim::Units[index].targetDirection = Motion.toTarget;
        float steering = form::steerToward(sim::Units[index], Motion.toTarget);
        return steering;
    }
    return 0;
}


// `findBackwardTarget` picks the lane point a reversing unit drives to: a pursuit point when
// one is in sight, and otherwise a rejoin point searched from `rejoinLookM` ahead.
V2 findBackwardTarget(const sim::Squad_ &Squad, const sim::Unit_ &Unit) {
    optional<V2> pursuitPoint = findPursuitTarget(Squad, Unit);
    if (pursuitPoint)
        return *pursuitPoint;

    V2 lanePoint = form::getLanePoint(Squad, Unit, Unit.routeProgress);
    V2 rejoinPoint = findRejoinTarget(Squad, Unit, lanePoint, Unit.routeProgress + rejoinLookM);
    return rejoinPoint;
}


// `steerBackward` drives a reversing unit along its lane to its parking position, ignoring its
// slot. The unit first stands and turns until its rear points at the target.
float steerBackward(sim::Unit_ &Unit, const sim::Squad_ &Squad, int unitIndex) {
    float speed = vecLen(Unit.velocity);
    updateRouteProgress(Squad, Unit);
    float remainingM = Squad.routeLength - Unit.routeProgress;
    bool isNearEnd = remainingM <= form::endBlendM;
    bool isApproaching = isNearEnd && maps::isWayClear(Unit, Unit.parkingPosition);

    V2 target = Unit.parkingPosition;
    if (!isApproaching)
        target = findBackwardTarget(Squad, Unit);
    Unit.waypoint = target;

    V2 toTarget = vecSub(target, Unit.position);
    float targetDistance = vecLen(toTarget);
    bool isParked = isApproaching && targetDistance < endStopReachM && speed < parkingSpeed;
    if (isParked) {
        Unit.isStopped = true;
        float steering = mover::steerTo(Unit, Unit.facing);
        return steering;
    }
    // Once ended, the alignment does not start again here when the target moves.
    if (Unit.isAligningToReverse && targetDistance > 0) {
        float alignment = vecDot(sim::getDriveDirection(Unit), toTarget) / targetDistance;
        Unit.isAligningToReverse = alignment < reverseAlignCosine;
    }
    if (Unit.isAligningToReverse) {
        mover::accelerateTowardSpeed(Unit, 0, tuning::speedTimeConstantSec);
        float steering = form::steerToward(Unit, toTarget);
        return steering;
    }
    float endSpeed = Unit.topSpeed;
    if (isApproaching)
        endSpeed = getEndSpeed(Unit, toTarget, targetDistance, speed);
    V2 preferredVelocity = getVelocityToward(toTarget, targetDistance, endSpeed);
    DriveMotion_ Motion = {
        .preferredVelocity = preferredVelocity,
        .toTarget = toTarget,
        .targetDistance = targetDistance,
        .speed = speed,
        .isApproaching = isApproaching,
        .endSpeed = endSpeed,
        .isWaiting = false,
    };

    float steering = driveWithAvoidance(unitIndex, Squad, Motion);
    return steering;
}


// `driveByHand` sets the unit throttle for one tick with the hand-made driver and returns the
// steering value, storing the target speed and direction as training labels for the neural driver.
float driveByHand(int unitIndex) {
    int squadIndex = sim::Units[unitIndex].squadIndex;
    if (sim::Units[unitIndex].isReversing) {
        float steering = steerBackward(sim::Units[unitIndex], sim::Squads[squadIndex], unitIndex);
        return steering;
    }
    float speed = vecLen(sim::Units[unitIndex].velocity);
    float anchorRemainingM =
        sim::Squads[squadIndex].routeLength - sim::Squads[squadIndex].anchorDistance;
    bool isBeforeEndBlend = anchorRemainingM > form::endBlendM;
    auto [slot, forward] = form::getTargetSlot(sim::Squads[squadIndex], sim::Units[unitIndex]);
    float slotDistance = form::getSlotDistance(sim::Squads[squadIndex], sim::Units[unitIndex]);
    updateRouteProgress(sim::Squads[squadIndex], sim::Units[unitIndex]);
    DriveTarget_ Drive = chooseDriveTarget(sim::Squads[squadIndex], sim::Units[unitIndex], slot,
                                           slotDistance, isBeforeEndBlend);

    bool isDetouring = false;
    if (switches::IsSmoothRouteOn) {
        isDetouring = form::followDetour(sim::Squads[squadIndex], sim::Units[unitIndex], slot,
                                         slotDistance, Drive.point);
    }
    if (isDetouring) {
        Drive.isRejoining = true;
        Drive.isPursuing = false;
    }
    bool isApproaching =
        applyEndSection(sim::Units[unitIndex], anchorRemainingM, isDetouring, Drive);
    sim::Units[unitIndex].waypoint = Drive.point;
    V2 toTarget = vecSub(Drive.point, sim::Units[unitIndex].position);
    float targetDistance = vecLen(toTarget);

    float endDistance = sim::Squads[squadIndex].routeLength - sim::routeEndEpsilonM;
    bool isAnchorAtEnd = sim::Squads[squadIndex].anchorDistance >= endDistance;
    float reach = isApproaching ? endStopReachM : sim::Units[unitIndex].reach;
    bool isSlowAtTarget = targetDistance < reach && speed < parkingSpeed;
    bool isOnParkingPosition = !isDetouring && isSlowAtTarget;
    if (isAnchorAtEnd && isOnParkingPosition) {
        sim::Units[unitIndex].isStopped = true;
        sim::Units[unitIndex].targetSpeed = 0;
        sim::Units[unitIndex].targetDirection = sim::Units[unitIndex].facing;
        float steering = mover::steerTo(sim::Units[unitIndex], sim::Units[unitIndex].facing);
        return steering;
    }
    float endSpeed = sim::Units[unitIndex].topSpeed;
    if (isApproaching)
        endSpeed = getEndSpeed(sim::Units[unitIndex], toTarget, targetDistance, speed);
    V2 preferredVelocity =
        getPreferredVelocity(sim::Squads[squadIndex], sim::Units[unitIndex], Drive, forward,
                             toTarget, targetDistance, isApproaching, endSpeed);
    bool isDrivingAtSlot = isBeforeEndBlend && !Drive.isRejoining && !Drive.isPursuing;
    bool isWaiting = isWaitingAhead(sim::Units[unitIndex], forward, toTarget, preferredVelocity,
                                    isDrivingAtSlot);
    if (isWaiting)
        preferredVelocity = V2{};

    DriveMotion_ Motion = {
        .preferredVelocity = preferredVelocity,
        .toTarget = toTarget,
        .targetDistance = targetDistance,
        .speed = speed,
        .isApproaching = isApproaching,
        .endSpeed = endSpeed,
        .isWaiting = isWaiting,
    };

    float steering = driveWithAvoidance(unitIndex, sim::Squads[squadIndex], Motion);
    return steering;
}


// `advanceModState` runs `driveByHand()` while the neural driver drives, then restores the unit
// except the state that `form::computeTeacherLabel()` reads: route progress, detour, and timers.
void advanceModState(int index) {
    sim::Unit_ Saved = sim::Units[index];
    driveByHand(index);

    Saved.routeProgress = sim::Units[index].routeProgress;
    memcpy(Saved.detourPoints, sim::Units[index].detourPoints, sizeof Saved.detourPoints);
    Saved.detourPointCount = sim::Units[index].detourPointCount;
    Saved.detourPointIndex = sim::Units[index].detourPointIndex;
    Saved.detourSec = sim::Units[index].detourSec;
    Saved.progressCheckPosition = sim::Units[index].progressCheckPosition;
    Saved.progressCheckSec = sim::Units[index].progressCheckSec;
    Saved.orcaWaitSec = sim::Units[index].orcaWaitSec;
    Saved.avoidanceOffSec = sim::Units[index].avoidanceOffSec;
    sim::Units[index] = Saved;
}

}        // --------------------- END namespace ---------------------


// `form::steerToward` steers the unit along `direction`, or its rear there while it reverses. With
// `--smoothdriving`, it steers proportionally instead of by `mover::steerTo()`.
float form::steerToward(const sim::Unit_ &Unit, V2 direction) {
    V2 target = direction;
    if (Unit.isReversing)
        target = vecMult(direction, -1);

    float steering = 0;
    if (switches::IsSmoothDrivingOn)
        steering = steerProportionally(Unit, target);
    else
        steering = mover::steerTo(Unit, target);
    return steering;
}


// `form::computeTeacherLabel` writes the fraction of top speed to `label[0]` and the turn to the
// target direction over `pi` to `label[1]`, by running `driveByHand()` and restoring the unit.
void form::computeTeacherLabel(int index, span<float, 2> label) {
    sim::Unit_ Saved = sim::Units[index];
    driveByHand(index);
    float speedFraction = 0;
    if (sim::Units[index].topSpeed > 0)
        speedFraction = sim::Units[index].targetSpeed / sim::Units[index].topSpeed;

    // As for the unit angle and the neural driver outputs, angles run from the +y axis toward +x:
    //
    //        +y (north)
    //         ^    / direction
    //         |   /
    //         |  /  angle, clockwise
    //         | /
    //         o------> +x (east)
    //
    float angle = atan2(sim::Units[index].targetDirection.x, sim::Units[index].targetDirection.y);
    float turnAngle = remainder(angle - sim::Units[index].angle, 2 * pi);
    label[0] = clampFloat(speedFraction, 0, 1);
    label[1] = clampFloat(turnAngle / pi, -1, 1);
    sim::Units[index] = Saved;
}


// `form::steerMember` steers a moving squad member for one tick and returns the steering value.
// The hand-made driver drives without neural pathing, and in teacher-drives mode while recording.
float form::steerMember(int index) {
    if (!neural::isPathingActive()) {
        float steering = driveByHand(index);
        return steering;
    }
    if (neural::ActiveTeacherMode == neural::TeacherMode::DRIVES) {
        neural::recordTeacherDecision(index);
        float steering = driveByHand(index);
        return steering;
    }
    if (neural::ActiveTeacherMode == neural::TeacherMode::LABELS)
        advanceModState(index);
    float steering = neural::driveWithPathing(index);
    return steering;
}
