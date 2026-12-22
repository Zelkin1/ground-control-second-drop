// Motion prediction for squad coordination (moving_ahead.cpp, trial_routes.cpp). Each moving squad
// formation is predicted as a capsule that slides along its route, at its yield speed cap until
// its yield ends, then at its top speed. `coord::predictWait` steps one formation forward and lets
// it wait whenever its next step would meet the other formation.
//
// A squad that yields to a third squad is predicted at its yield speed cap until its predicted
// wait ends. Predicted at its top speed only, it would seem to drive away from a squad behind
// it. That squad could then drive into its formation.

#include "sim.h"
#include "coordination.h"
#include "tuning.h"
#include "motion_prediction.h"
#include "segment.h"

using namespace std;

namespace {

constexpr float minPredictedSpeed = 0.5f;        // slower squads are predicted at this speed
constexpr float sameWayCosine = 0.7f;            // fronts above it drive the same way (45 degrees)
constexpr float headOnCosine = -0.7f;            // fronts below it drive head-on (135 degrees)
constexpr float directionHalfSpanM = 1.0f;        // route distance on each side of a direction


// `getFormationCapsule` returns the area that the formation covers after `travel` meters, with the
// lead at both ends: a capsule as wide as the formation, on the chord from its rear to its front.
//
//    rear                          front
//    (--|------------------------|--)
//       ^ rear + radius          ^ front - radius
//
coord::Capsule_ getFormationCapsule(const coord::PredictedMotion_ &Motion, float travel) {
    float rearM = Motion.rearStartM + travel - Motion.endMarginM;
    float frontM = Motion.frontStartM + travel + Motion.endMarginM;
    float radius = Motion.halfWidthM;

    // The inset stops the round capsule ends at the formation ends.
    float segmentRearM = rearM + radius;
    float segmentFrontM = frontM - radius;

    // A formation shorter than its width becomes a circle.
    if (segmentRearM > segmentFrontM) {
        segmentRearM = (rearM + frontM) / 2;
        segmentFrontM = segmentRearM;
    }
    coord::Polyline_ Route = coord::getMotionRoute(Motion);
    coord::Capsule_ Capsule = {
        .start = coord::getPolylinePoint(Route, segmentRearM),
        .end = coord::getPolylinePoint(Route, segmentFrontM),
        .radius = radius,
    };
    return Capsule;
}


// `doesCapsuleMeetParking` returns true when the capsule comes closer than `coord::capsuleGapM`
// to a member of `ParkingSquad` standing on its parking position.
bool doesCapsuleMeetParking(const coord::Capsule_ &Capsule, const sim::Squad_ &ParkingSquad) {
    int endIndex = ParkingSquad.firstUnitIndex + ParkingSquad.unitCount;
    for (int i = ParkingSquad.firstUnitIndex; i < endIndex; i++) {
        float dist =
            segment::measureDistance(sim::Units[i].parkingPosition, Capsule.start, Capsule.end);
        if (dist < Capsule.radius + sim::Units[i].type->radius + coord::capsuleGapM)
            return true;
    }
    return false;
}


// `describeMeeting` classifies a meeting as head-on, crossing, or same way by the front angle, and
// returns both flags with the right and forward offset of the passing front from the yielding one.
tuple<bool, bool, float, float> describeMeeting(const coord::PredictedMotion_ &YieldingMotion,
                                                const coord::PredictedMotion_ &PassingMotion,
                                                float yieldingTravel,
                                                float sec) {

    float passingTravel = coord::getTravelAfter(PassingMotion, sec);
    V2 yieldingDirection = coord::getFrontDirection(YieldingMotion, yieldingTravel);
    V2 passingDirection = coord::getFrontDirection(PassingMotion, passingTravel);
    float cosine = vecDot(yieldingDirection, passingDirection);
    bool isHeadOn = cosine < headOnCosine;
    bool isCrossing = !isHeadOn && cosine < sameWayCosine;

    coord::Polyline_ YieldingRoute = coord::getMotionRoute(YieldingMotion);
    coord::Polyline_ PassingRoute = coord::getMotionRoute(PassingMotion);
    V2 yieldingFront =
        coord::getPolylinePoint(YieldingRoute, YieldingMotion.frontStartM + yieldingTravel);
    V2 passingFront =
        coord::getPolylinePoint(PassingRoute, PassingMotion.frontStartM + passingTravel);
    V2 frontOffset = vecSub(passingFront, yieldingFront);
    float lateralM = vecDot(frontOffset, vecTurnRight(yieldingDirection));
    float aheadM = vecDot(frontOffset, yieldingDirection);
    return {isHeadOn, isCrossing, lateralM, aheadM};
}


// `doCapsulesMeet` returns true when the capsules come closer than `coord::capsuleGapM`.
bool doCapsulesMeet(const coord::Capsule_ &First, const coord::Capsule_ &Second) {
    // Two segments that do not cross are closest at one of the four segment ends.
    if (segment::doCross(First.start, First.end, Second.start, Second.end))
        return true;

    float dist = segment::measureDistance(First.start, Second.start, Second.end);
    dist = fmin(dist, segment::measureDistance(First.end, Second.start, Second.end));
    dist = fmin(dist, segment::measureDistance(Second.start, First.start, First.end));
    dist = fmin(dist, segment::measureDistance(Second.end, First.start, First.end));
    bool doMeet = dist < First.radius + Second.radius + coord::capsuleGapM;
    return doMeet;
}

}        // --------------------- END namespace ---------------------


// `coord::getPolylinePoint` returns the point at route `distance`, clamped to the route ends, on
// the first segment that ends at or beyond that distance.
V2 coord::getPolylinePoint(const coord::Polyline_ &Route, float distance) {
    if (Route.pointCount < 2)
        return Route.points[0];

    span<const float> dist(Route.dist, Route.pointCount);
    auto segmentEnd = lower_bound(dist.begin() + 1, dist.end() - 1, distance);
    int endIndex = static_cast<int>(segmentEnd - dist.begin());
    V2 from = Route.points[endIndex - 1];
    V2 along = vecSub(Route.points[endIndex], from);
    float startDistance = Route.dist[endIndex - 1];
    float length = Route.dist[endIndex] - startDistance;
    if (length <= 0)
        return from;
    float fraction = clampFloat((distance - startDistance) / length, 0, 1);
    V2 point = vecAdd(from, vecMult(along, fraction));
    return point;
}


// `coord::getPolylineDirection` returns the route direction at route `distance`, or a
// zero vector where the route has no length.
V2 coord::getPolylineDirection(const coord::Polyline_ &Route, float distance) {
    V2 spanStart = coord::getPolylinePoint(Route, distance - directionHalfSpanM);
    V2 spanEnd = coord::getPolylinePoint(Route, distance + directionHalfSpanM);
    V2 direction = vecNormalize(vecSub(spanEnd, spanStart), tuning::lengthSquaredEpsilon, V2{});
    return direction;
}


// `coord::getFrontDirection` returns the route direction at the formation front after
// `travel` meters, or a zero vector where the route has no length.
V2 coord::getFrontDirection(const coord::PredictedMotion_ &Motion, float travel) {
    float frontM = Motion.frontStartM + travel;
    V2 direction = coord::getPolylineDirection(coord::getMotionRoute(Motion), frontM);
    return direction;
}


// `coord::getMotionRoute` views the route of `Motion` as a polyline, without copying it.
coord::Polyline_ coord::getMotionRoute(const coord::PredictedMotion_ &Motion) {
    return coord::Polyline_{
        .points = Motion.routePoints,
        .dist = Motion.routeDist,
        .pointCount = Motion.routePointCount,
    };
}


// `coord::getTravelAfter` returns how far the formation drives in `sec`: at the hold speed until
// the yield ends, then at the predicted speed. The result is not limited to the route end.
float coord::getTravelAfter(const coord::PredictedMotion_ &Motion, float sec) {
    float heldSec = fmin(sec, Motion.holdSec);
    float freeSec = sec - heldSec;
    float travel = Motion.holdSpeed * heldSec + Motion.speed * freeSec;
    return travel;
}


// `coord::predictCapsule` returns the formation capsule after `sec` of driving, first at the hold
// speed of a yielding squad, or nothing when the formation has reached its route end.
optional<coord::Capsule_> coord::predictCapsule(const coord::PredictedMotion_ &Motion, float sec) {
    float travel = coord::getTravelAfter(Motion, sec);
    if (travel > Motion.remainingTravelM)
        return nullopt;
    coord::Capsule_ Capsule = getFormationCapsule(Motion, travel);
    return Capsule;
}


// `coord::findMeetWindow` steps both formations until one reaches its route end, returns the time
// of their first meeting, or nothing, and stores the time of the final one in a non-null
// `finalMeetSecSlot`.
optional<float> coord::findMeetWindow(const coord::PredictedMotion_ &First,
                                      const coord::PredictedMotion_ &Second,
                                      float *finalMeetSecSlot) {

    optional<float> startSec;
    for (int i = 0; i <= coord::predictionStepCount; i++) {
        float sec = i * coord::predictionStepSec;
        optional<coord::Capsule_> FirstCapsule = coord::predictCapsule(First, sec);
        optional<coord::Capsule_> SecondCapsule = coord::predictCapsule(Second, sec);
        if (!FirstCapsule || !SecondCapsule)
            break;
        if (!doCapsulesMeet(*FirstCapsule, *SecondCapsule))
            continue;
        if (!startSec)
            startSec = sec;
        if (!finalMeetSecSlot)
            break;
        *finalMeetSecSlot = sec;
    }
    return startSec;
}


// `coord::doMotionsMeet` returns true when both formations, driving on without waiting,
// would meet before either one reaches its route end.
bool coord::doMotionsMeet(const coord::PredictedMotion_ &First,
                          const coord::PredictedMotion_ &Second) {

    bool doMeet = coord::findMeetWindow(First, Second, nullptr).has_value();
    return doMeet;
}


// `coord::predictSquadMotion` predicts `Squad` driving on at its yield speed cap until the yield
// ends, then at its slowest member's top speed, with capsules lengthened by a time margin.
coord::PredictedMotion_ coord::predictSquadMotion(const sim::Squad_ &Squad) {
    // The floor avoids a division by zero where callers divide by the speed for arrival times.
    auto [frontM, halfWidthM, rearProgress, topSpeed] = coord::measureShape(Squad);
    float predictedSpeed = fmax(minPredictedSpeed, topSpeed);

    // `coord::avoidMovingAhead` clears the cap of the probed squad, whose yield would feed back.
    float holdSec = Squad.yieldHoldEndSec - sim::NowSec;
    bool isHolding = Squad.yieldSpeedCap < predictedSpeed && holdSec > 0;
    coord::PredictedMotion_ Motion = {
        .speed = predictedSpeed,
        .endMarginM = predictedSpeed * coord::timeMarginSec,
        .holdSec = isHolding ? holdSec : 0,
        .holdSpeed = isHolding ? Squad.yieldSpeedCap : predictedSpeed,
        .halfWidthM = halfWidthM,
        .rearStartM = rearProgress,
        .frontStartM = Squad.anchorDistance + frontM,
        .remainingTravelM = Squad.routeLength - Squad.anchorDistance,
        .routePointCount = Squad.routeCount,
        .routePoints = Squad.route,
        .routeDist = Squad.routePointsDistance,
        .parkingSquad = &Squad,
    };
    return Motion;
}


// `coord::predictMotionWithoutMargin` predicts the motion of the first squad of a meeting
// without the time margin, which only the second squad carries, so that it counts once.
coord::PredictedMotion_ coord::predictMotionWithoutMargin(const sim::Squad_ &Squad) {
    coord::PredictedMotion_ Motion = coord::predictSquadMotion(Squad);
    Motion.endMarginM = 0;
    return Motion;
}


// `coord::predictRouteMotion` predicts `Squad` along a trial route without the time margin, with
// the route start (the front member) as the anchor. TODO: confirm this approximation.
coord::PredictedMotion_ coord::predictRouteMotion(const sim::Squad_ &Squad,
                                                  const coord::TrialRoute_ &Route) {

    coord::PredictedMotion_ Motion = coord::predictMotionWithoutMargin(Squad);
    Motion.routePoints = Route.points;
    Motion.routeDist = Route.dist;
    Motion.routePointCount = Route.pointCount;
    Motion.rearStartM -= Squad.anchorDistance;
    Motion.frontStartM -= Squad.anchorDistance;
    Motion.remainingTravelM = Route.dist[Route.pointCount - 1];
    return Motion;
}


// `coord::predictWait` steps the yielding formation, which waits when its next step meets the
// passing capsule, up to its route end, the horizon, or where the passing squad parks.
coord::WaitPrediction_ coord::predictWait(const coord::PredictedMotion_ &YieldingSquadMotion,
                                          const coord::PredictedMotion_ &PassingSquadMotion) {

    coord::WaitPrediction_ Prediction = {};
    float travel = 0;
    bool isFirstWaitOver = false;
    for (int i = 1; i <= coord::predictionStepCount; i++) {
        float stepEndSec = i * coord::predictionStepSec;
        if (travel >= YieldingSquadMotion.remainingTravelM)
            break;

        // The limit stops the final step at the parking positions of the yielding formation.
        bool isInHold = stepEndSec - coord::predictionStepSec < YieldingSquadMotion.holdSec;
        float speed = isInHold ? YieldingSquadMotion.holdSpeed : YieldingSquadMotion.speed;
        float nextTravel =
            fmin(travel + speed * coord::predictionStepSec, YieldingSquadMotion.remainingTravelM);
        coord::Capsule_ YieldingCapsule = getFormationCapsule(YieldingSquadMotion, nextTravel);

        // Waiting does not clear the way when the passing squad stands on its parking positions.
        optional<coord::Capsule_> PassingCapsule =
            coord::predictCapsule(PassingSquadMotion, stepEndSec);
        bool isPassingSquadMoving = PassingCapsule.has_value();
        bool isBlocked = !isPassingSquadMoving &&
                         doesCapsuleMeetParking(YieldingCapsule, *PassingSquadMotion.parkingSquad);
        bool isMet = isPassingSquadMoving && doCapsulesMeet(YieldingCapsule, *PassingCapsule);
        if (isBlocked) {
            Prediction.blockedSec = stepEndSec;
            Prediction.isBlockedByParking = true;
            break;
        }
        if (!isMet) {
            travel = nextTravel;
            isFirstWaitOver = Prediction.totalSec > 0;
            continue;
        }
        if (Prediction.totalSec == 0) {
            Prediction.firstMeetSec = stepEndSec;
            Prediction.firstStopTravelM = travel;
            tie(Prediction.isHeadOn, Prediction.isCrossing, Prediction.lateralM,
                Prediction.aheadM) =
                describeMeeting(YieldingSquadMotion, PassingSquadMotion, travel, stepEndSec);
        }
        if (!isFirstWaitOver)
            Prediction.firstStopLengthSec += coord::predictionStepSec;
        Prediction.finalMeetSec = stepEndSec;
        Prediction.totalSec += coord::predictionStepSec;

        // The passing squad could still run into the waiting formation.
        coord::Capsule_ WaitingCapsule = getFormationCapsule(YieldingSquadMotion, travel);
        if (doCapsulesMeet(WaitingCapsule, *PassingCapsule))
            Prediction.isMetWhileWaiting = true;
    }
    return Prediction;
}
