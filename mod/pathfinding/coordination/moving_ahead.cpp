// With `--squadscoordination`, moving squads coordinate their moves ("move ahead"). Each squad
// predicts where the other moving squads will drive, as capsules that slide along their routes
// at constant speed. When it would have to wait for another squad, it tries a new route around
// it, alone or together with that squad. When no route helps, it yields: it slows down to reach
// the meeting place only after that squad has passed.
//
// A squad that yields to a third squad is predicted at its yield speed cap until its predicted
// wait ends, and at its top speed after that. Predicted at its top speed only, it would seem to
// drive away from a squad behind it. That squad could then drive into its formation.
//
// Reroutes stamp blocking discs on the grid ("stamps") that the route search must avoid, and a
// trial search checks first that the new route would help (trial_routes.cpp). Then the real
// reroute starts.
//
// A faster squad that follows a slower one on the same way passes it on the side, and the
// slower squad does not slow down for it.

#include "sim.h"
#include "formation.h"
#include "coordination.h"
#include "tuning.h"
#include "motion_prediction.h"
#include "trial_routes.h"

using namespace std;

namespace {

constexpr int maxPairTrialsPerSide = 2;               // pair trials per pass side
constexpr float minRerouteWaitSec = 2.0f;             // shortest wait that justifies a reroute
constexpr float minYieldWaitSec = 0.5f;               // shortest wait that starts a yield
constexpr float parkingLookSec = 16.0f;               // reroute horizon for parking blocks
constexpr float waitLookSec = 10.0f;                  // later waits start no new yield or reroute
constexpr float lateYieldSpeedFraction = 0.5f;        // largest crossing cap, as a speed fraction
constexpr float yieldHoldSec = 2.0f;                  // a yield counts this long after it ends
constexpr float closePassMarginM = 4.0f;              // added to the missing sideways gap
constexpr float passRetrySec = 2.0f;                  // pass trial interval while following
constexpr float maxPassSec = 10.0f;                   // longest pass, from reroute until clear


// `isGivingWayTo` returns true while `YieldingSquad` yields to `PassingSquad`, and for
// `yieldHoldSec` after its final yield tick. A squad that ignores coordination yields to nobody.
bool isGivingWayTo(const sim::Squad_ &YieldingSquad, const sim::Squad_ &PassingSquad) {
    // The hold keeps a wait that dips below one step for a few ticks from toggling the yield.
    float ageSec = sim::NowSec - YieldingSquad.squadsRecentYieldSec[PassingSquad.index];
    bool isYielding = YieldingSquad.yieldToIndex == PassingSquad.index;
    bool hasYieldedLately = ageSec < yieldHoldSec;
    bool isIgnoring = YieldingSquad.ignoreCoordinationSec > 0;
    bool isGivingWay = !isIgnoring && (isYielding || hasYieldedLately);
    return isGivingWay;
}


// `getPassShift` returns how far a route moves sideways to pass: by the missing part of the
// needed gap, plus a margin, and at most by the whole gap.
float getPassShift(float gap, float lateralM) {
    float shift = clampFloat(gap - fabs(lateralM) + closePassMarginM, 0, gap);
    return shift;
}


// `tryRouteAround` returns whether it started a search that reroutes `ReroutingSquad` around
// `AvoidedSquad`: a full pass shift head-on, else a blocked corridor of the avoided squad.
bool tryRouteAround(sim::Squad_ &ReroutingSquad,
                    const sim::Squad_ &AvoidedSquad,
                    const coord::PredictedMotion_ &ReroutingSquadMotion,
                    const coord::PredictedMotion_ &AvoidedSquadMotion,
                    const coord::WaitPrediction_ &Prediction) {

    bool wasRerouting = ReroutingSquad.isRerouting;
    coord::beginTrial(ReroutingSquad, ReroutingSquadMotion, Prediction.totalSec);

    // A zero pass side accepts trial routes on both sides.
    float sideSign = 0;
    if (Prediction.isHeadOn) {
        // Pass away from the avoided front: 1 for the right of `vecTurnRight`, -1 for the left.
        sideSign = Prediction.lateralM > 0 ? -1.0f : 1.0f;
        float gap =
            ReroutingSquadMotion.halfWidthM + AvoidedSquadMotion.halfWidthM + coord::capsuleGapM;
        float shift = getPassShift(gap, Prediction.lateralM);
        coord::PredictedMotion_ MotionWithMargin = coord::predictSquadMotion(ReroutingSquad);
        coord::addSideStamps(ReroutingSquad, MotionWithMargin, Prediction, sideSign, shift, false);
    } else {
        coord::addCorridorStamps(ReroutingSquad, AvoidedSquad, AvoidedSquadMotion, Prediction);
    }
    // The real route search reuses the stamps of the taken trial route.
    bool areRoutesOnWrongSide[coord::trialRouteCount] = {};
    const coord::TrialRoute_ *Route =
        coord::runTrialSearches(ReroutingSquad, nullptr, ReroutingSquadMotion, AvoidedSquadMotion,
                                sideSign, areRoutesOnWrongSide);
    if (!Route) {
        coord::endRejectedTrial(ReroutingSquad, wasRerouting);
        return false;
    }
    sim::startRouteSearch(ReroutingSquad);
    return true;
}


// `tryPairRoutes` reroutes both squads of a head-on meeting to the same pass side, each by half
// the pass shift, first away from the front of `SecondSquad`, and returns whether both started.
bool tryPairRoutes(sim::Squad_ &FirstSquad,
                   sim::Squad_ &SecondSquad,
                   const coord::PredictedMotion_ &FirstSquadMotion,
                   const coord::PredictedMotion_ &SecondSquadMotion,
                   const coord::WaitPrediction_ &FirstSquadPrediction) {

    // The pair needs the waits from the second squad's view too, with the margin on the first.
    coord::PredictedMotion_ SecondMotionWithoutMargin =
        coord::predictMotionWithoutMargin(SecondSquad);
    coord::PredictedMotion_ FirstMotionWithMargin = coord::predictSquadMotion(FirstSquad);
    coord::WaitPrediction_ SecondSquadPrediction =
        coord::predictWait(SecondMotionWithoutMargin, FirstMotionWithMargin);
    if (SecondSquadPrediction.totalSec <= 0)
        return false;

    // The shift comes from the smaller sideways offset of the two views.
    float gap =
        FirstSquadMotion.halfWidthM + SecondMotionWithoutMargin.halfWidthM + coord::capsuleGapM;
    float lateralM =
        fmin(fabs(FirstSquadPrediction.lateralM), fabs(SecondSquadPrediction.lateralM));
    float halfShift = getPassShift(gap, lateralM) / 2;
    float firstSideSign = FirstSquadPrediction.lateralM > 0 ? -1.0f : 1.0f;
    bool wasFirstSquadRerouting = FirstSquad.isRerouting;
    bool wasSecondSquadRerouting = SecondSquad.isRerouting;

    // A trial route on the wrong side is retried with earlier side stamps for its squad.
    bool isTaken = false;
    for (float sideSign : {firstSideSign, -firstSideSign}) {
        bool areRoutesOnWrongSide[coord::trialRouteCount] = {};
        bool isFirstSquadEarlyStart = false;
        bool isSecondSquadEarlyStart = false;
        for (int i = 0; i < maxPairTrialsPerSide && !isTaken; i++) {
            // Each `coord::beginTrial()` clears the stamps of the previous trial.
            coord::beginTrial(FirstSquad, FirstSquadMotion, FirstSquadPrediction.totalSec);
            coord::beginTrial(SecondSquad, SecondMotionWithoutMargin,
                              SecondSquadPrediction.totalSec);
            coord::addSideStamps(FirstSquad, FirstMotionWithMargin, FirstSquadPrediction, sideSign,
                                 halfShift, isFirstSquadEarlyStart);
            coord::addSideStamps(SecondSquad, SecondSquadMotion, SecondSquadPrediction, sideSign,
                                 halfShift, isSecondSquadEarlyStart);
            isTaken = coord::runTrialSearches(FirstSquad, &SecondSquad, FirstSquadMotion,
                                              SecondMotionWithoutMargin, sideSign,
                                              areRoutesOnWrongSide) != nullptr;

            isFirstSquadEarlyStart = areRoutesOnWrongSide[coord::firstSquadTrialIndex];
            isSecondSquadEarlyStart = areRoutesOnWrongSide[coord::secondSquadTrialIndex];
            if (!isFirstSquadEarlyStart && !isSecondSquadEarlyStart)
                break;
        }
        if (isTaken)
            break;
    }
    if (!isTaken) {
        coord::endRejectedTrial(FirstSquad, wasFirstSquadRerouting);
        coord::endRejectedTrial(SecondSquad, wasSecondSquadRerouting);
        return false;
    }
    // Neither squad tries another reroute around the other during the current move order.
    FirstSquad.areMovingSquadsAvoided[SecondSquad.index] = true;
    SecondSquad.areMovingSquadsAvoided[FirstSquad.index] = true;
    sim::startRouteSearch(FirstSquad);
    sim::startRouteSearch(SecondSquad);
    return true;
}


// `isSideBySideStart` tells whether the probed squad, in a same-way meeting, already drives beside
// the nearby one: met from the first step, with the nearby front aside and the nearby rear passed.
//
//   nearby  (=========)>
//   probed  (=========)>   ----> both drive this way
//
bool isSideBySideStart(const coord::PredictedMotion_ &ProbedSquadMotion,
                       const coord::PredictedMotion_ &NearbySquadMotion,
                       const coord::WaitPrediction_ &Prediction) {

    bool isMetAtStart = Prediction.firstMeetSec <= coord::predictionStepSec;

    // A follower in the same lane still yields, or it could bump into the nearby squad.
    bool isBeside = fabs(Prediction.lateralM) > ProbedSquadMotion.halfWidthM;

    // The route length of the nearby formation stands in for its forward rear-to-front distance.
    float nearbyLengthM = NearbySquadMotion.frontStartM - NearbySquadMotion.rearStartM;
    bool isFrontPastRear = Prediction.aheadM < nearbyLengthM;
    bool isSideBySide = isMetAtStart && isBeside && isFrontPastRear;
    return isSideBySide;
}


// `doesPassKeepLanes` tells whether the formation needs no column at each `form::laneStepM` of
// the trial `Route` up to the pass end, always true with `--smoothdriving` off (no columns).
bool doesPassKeepLanes(const sim::Squad_ &Squad, const coord::TrialRoute_ &Route, float travel) {
    if (!switches::IsSmoothDrivingOn)
        return true;

    const sim::Unit_ &FrontUnit = sim::findClosestMember(Squad, Squad.destination);
    coord::Polyline_ Polyline = {
        .points = Route.points,
        .dist = Route.dist,
        .pointCount = Route.pointCount,
    };
    float endDistance = fmin(travel, Route.dist[Route.pointCount - 1]);

    // The trial marked the squad as rerouting, so that its move-ahead discs are stamped too.
    coord::stampParked(Squad, FrontUnit.position, Squad.destination);
    bool isWide = true;
    int lastSampleIndex = static_cast<int>(floor(endDistance / form::laneStepM));
    for (int i = 0; i <= lastSampleIndex && isWide; i++) {
        float d = i * form::laneStepM;
        V2 point = coord::getPolylinePoint(Polyline, d);
        V2 forward = coord::getPolylineDirection(Polyline, d);
        isWide = form::isWideEnough(Squad, point, forward);
    }
    coord::unstampParked();
    return isWide;
}


// `measureAlongExtent` returns the rear and the front of the span that `Capsule` covers along
// `forward`, measured as distances along that direction.
tuple<float, float> measureAlongExtent(const coord::Capsule_ &Capsule, V2 forward) {
    float start = vecDot(Capsule.start, forward);
    float end = vecDot(Capsule.end, forward);
    float rear = fmin(start, end) - Capsule.radius;
    float front = fmax(start, end) + Capsule.radius;
    return {rear, front};
}


// `isCapsuleBeside` returns true when the spans of both capsules along `forward` overlap, so
// that the passing capsule is level with some part of the passed one.
bool isCapsuleBeside(const coord::Capsule_ &PassingCapsule,
                     const coord::Capsule_ &PassedCapsule,
                     V2 forward) {

    auto [passingRear, passingFront] = measureAlongExtent(PassingCapsule, forward);
    auto [passedRear, passedFront] = measureAlongExtent(PassedCapsule, forward);
    bool isBeside = passingFront >= passedRear && passingRear <= passedFront;
    return isBeside;
}


// `measurePassSec` returns the predicted time when the passing squad on `Route` leaves the side
// of the passed squad, or `tuning::largeValue` if not before an arrival or the horizon.
float measurePassSec(const sim::Squad_ &PassingSquad,
                     const coord::TrialRoute_ &Route,
                     const coord::PredictedMotion_ &PassedSquadMotion) {

    coord::PredictedMotion_ PassingRouteMotion = coord::predictRouteMotion(PassingSquad, Route);
    coord::PredictedMotion_ LeadlessPassedMotion = PassedSquadMotion;
    LeadlessPassedMotion.endMarginM = 0;
    bool isBesideOnce = false;
    for (int i = 0; i <= coord::predictionStepCount; i++) {
        float t = i * coord::predictionStepSec;
        optional<coord::Capsule_> PassingCapsule = coord::predictCapsule(PassingRouteMotion, t);
        optional<coord::Capsule_> PassedCapsule = coord::predictCapsule(LeadlessPassedMotion, t);
        if (!PassingCapsule || !PassedCapsule)
            break;

        float passedTravel = coord::getTravelAfter(LeadlessPassedMotion, t);
        V2 forward = coord::getFrontDirection(LeadlessPassedMotion, passedTravel);
        bool isBeside = isCapsuleBeside(*PassingCapsule, *PassedCapsule, forward);
        if (!isBeside && isBesideOnce)
            return t;

        isBesideOnce = isBesideOnce || isBeside;
    }
    return tuning::largeValue;
}


// `tryPass` reroutes `PassingSquad` beside the slower squad ahead, first away from its front,
// keeping lanes for the whole pass, and returns whether the route search started.
//
//                         o  o  o  o  o  o  o  o  o  o  o      pass stamps
//   current route  --(= passing =)>------(= passed =)>-------------> destination
//                        \__________________________________/      pass route
//
bool tryPass(sim::Squad_ &PassingSquad,
             const coord::PredictedMotion_ &PassingSquadMotion,
             const coord::PredictedMotion_ &PassedSquadMotion,
             const coord::WaitPrediction_ &Prediction) {

    // The trial time is noted first: a squad without a pass window waits for the next retry too.
    PassingSquad.recentPassTrialSec = sim::NowSec;

    // The pass window runs from the first to the final capsule meeting, on the route without
    // waits.
    //
    //   window start:        (== passing ==)(== passed ===)   ---->
    //   window end:     (== passed ===)(== passing ==)        ---->
    //
    coord::WaitPrediction_ PassPrediction = Prediction;
    optional<float> startSec =
        coord::findMeetWindow(PassingSquadMotion, PassedSquadMotion, &PassPrediction.finalMeetSec);
    if (!startSec)
        return false;

    PassPrediction.firstMeetSec = *startSec;

    // Pass discs reach about two shifts past the pass end, and must not block the destination.
    float shift =
        PassingSquadMotion.halfWidthM + PassedSquadMotion.halfWidthM + coord::capsuleGapM;
    float endSec = PassPrediction.finalMeetSec + coord::corridorMarginSec;
    float travel = coord::getTravelAfter(PassingSquadMotion, endSec);
    float end = PassingSquadMotion.frontStartM + travel;
    if (end + 2 * shift > PassingSquad.routeLength)
        return false;

    // Each `coord::beginTrial()` clears the stamps of the previous side.
    float firstSideSign = Prediction.lateralM > 0 ? -1.0f : 1.0f;
    bool wasRerouting = PassingSquad.isRerouting;
    for (float sideSign : {firstSideSign, -firstSideSign}) {
        coord::beginTrial(PassingSquad, PassingSquadMotion, Prediction.totalSec);
        coord::addPassStamps(PassingSquad, PassingSquadMotion, PassPrediction, sideSign, shift);
        bool areRoutesOnWrongSide[coord::trialRouteCount] = {};
        const coord::TrialRoute_ *Route =
            coord::runTrialSearches(PassingSquad, nullptr, PassingSquadMotion, PassedSquadMotion,
                                    sideSign, areRoutesOnWrongSide);
        bool isTaken = Route != nullptr && doesPassKeepLanes(PassingSquad, *Route, travel) &&
                       measurePassSec(PassingSquad, *Route, PassedSquadMotion) < maxPassSec;
        if (isTaken) {
            sim::startRouteSearch(PassingSquad);
            return true;
        }
    }
    coord::endRejectedTrial(PassingSquad, wasRerouting);
    return false;
}


// `isSquadBehind` returns whether, in the current tick, the front of the nearby squad lies behind
// the rear of the probed squad, along the front direction of the probed squad.
bool isSquadBehind(const coord::PredictedMotion_ &ProbedSquadMotion,
                   const coord::PredictedMotion_ &NearbySquadMotion) {

    coord::Polyline_ ProbedRoute = coord::getMotionRoute(ProbedSquadMotion);
    coord::Polyline_ NearbyRoute = coord::getMotionRoute(NearbySquadMotion);
    V2 probedRear = coord::getPolylinePoint(ProbedRoute, ProbedSquadMotion.rearStartM);
    V2 nearbyFront = coord::getPolylinePoint(NearbyRoute, NearbySquadMotion.frontStartM);
    V2 probedDirection = coord::getFrontDirection(ProbedSquadMotion, 0);
    bool isBehind = vecDot(vecSub(nearbyFront, probedRear), probedDirection) < 0;
    return isBehind;
}


// `rerouteAroundParking` starts a route search that avoids the parking positions of
// `ParkingSquad`. The stamping then blocks them as if that squad had already parked.
void rerouteAroundParking(sim::Squad_ &ReroutingSquad, const sim::Squad_ &ParkingSquad) {
    ReroutingSquad.areParkingSquadsAvoided[ParkingSquad.index] = true;
    ReroutingSquad.isRerouting = true;
    ReroutingSquad.isMoveAheadReroute = false;
    sim::startRouteSearch(ReroutingSquad);
}


// `shouldYieldTo` tells whether `YieldingSquad`, not `PassingSquad`, yields: a shorter wait, or
// on equal waits the higher index. A wait of `PassingSquad` that would not help counts as endless.
bool shouldYieldTo(const sim::Squad_ &YieldingSquad,
                   const sim::Squad_ &PassingSquad,
                   const coord::WaitPrediction_ &YieldingSquadPrediction) {

    // The passing squad's view of the meeting moves the time margin to the yielding squad.
    coord::WaitPrediction_ PassingSquadPrediction = coord::predictWait(
        coord::predictMotionWithoutMargin(PassingSquad), coord::predictSquadMotion(YieldingSquad));
    float passingWaitSec = PassingSquadPrediction.totalSec;
    if (passingWaitSec <= 0 || PassingSquadPrediction.isMetWhileWaiting)
        passingWaitSec = tuning::largeValue;

    float yieldingWaitSec = YieldingSquadPrediction.totalSec;
    bool shouldYield = yieldingWaitSec < passingWaitSec;
    if (yieldingWaitSec == passingWaitSec)
        shouldYield = YieldingSquad.index > PassingSquad.index;
    return shouldYield;
}

}        // --------------------- END namespace ---------------------


// `coord::avoidMovingAhead` decides each tick, with `--squadscoordination` and `--smoothroute`,
// how `Squad` meets nearby squads: reroute around parking ones, pass, reroute, or yield.
void coord::avoidMovingAhead(sim::Squad_ &Squad) {
    Squad.yieldSpeedCap = tuning::noLimit;
    bool isCoordinationOn = switches::IsSquadCoordinationOn && switches::IsSmoothRouteOn;
    if (!isCoordinationOn || sim::ActiveAvoidMode != sim::AvoidMode::COORD ||
        Squad.state != sim::SquadState::MOVING) {
        Squad.yieldToIndex = sim::noSquad;
        return;
    }
    coord::PredictedMotion_ ProbedSquadMotion = coord::predictMotionWithoutMargin(Squad);
    bool hasTried = false;
    bool isYieldKept = false;

    // The loop writes the target of the current tick to `Squad.yieldToIndex` once it finds it.
    int previousYieldIndex = Squad.yieldToIndex;
    for (sim::Squad_ &NearbySquad : span(sim::Squads, sim::SquadCount)) {
        bool isOtherSquadMoving =
            &NearbySquad != &Squad && NearbySquad.state == sim::SquadState::MOVING;
        if (!isOtherSquadMoving || !sim::areSquadsCoordinated(Squad, NearbySquad))
            continue;

        // Squads that give way to the probed squad are left out, or both could yield and stop.
        if (isGivingWayTo(NearbySquad, Squad))
            continue;
        coord::PredictedMotion_ NearbySquadMotion = coord::predictSquadMotion(NearbySquad);
        coord::WaitPrediction_ Prediction =
            coord::predictWait(ProbedSquadMotion, NearbySquadMotion);

        // A squad behind the probed rear could not reach its blocking parking positions in time.
        bool isParkingFromBehind =
            Prediction.isBlockedByParking && isSquadBehind(ProbedSquadMotion, NearbySquadMotion);
        if (isParkingFromBehind)
            continue;

        // A parking squad that is already avoided triggers no further reroute.
        bool isParkingNear =
            Prediction.isBlockedByParking && Prediction.blockedSec <= parkingLookSec;
        if (isParkingNear && !Squad.areParkingSquadsAvoided[NearbySquad.index]) {
            rerouteAroundParking(Squad, NearbySquad);
            return;
        }

        // A faster same-way squad behind may pass the probed squad, which then needs no yield.
        bool isSameWay = Prediction.totalSec > 0 && !Prediction.isHeadOn && !Prediction.isCrossing;
        bool isSlower = ProbedSquadMotion.speed < NearbySquadMotion.speed;
        if (isSameWay && isSlower && Prediction.aheadM < 0)
            continue;

        // A squad side by side from the start would be held by a short wait predicted each tick.
        if (isSameWay && isSideBySideStart(ProbedSquadMotion, NearbySquadMotion, Prediction))
            continue;

        // Looser limits for a running yield keep it from switching on and off (hysteresis).
        bool wasYielding = previousYieldIndex == NearbySquad.index;
        float shortestWaitSec = wasYielding ? coord::predictionStepSec : minYieldWaitSec;
        if (Prediction.totalSec < shortestWaitSec)
            continue;
        if (!wasYielding && Prediction.firstMeetSec > waitLookSec)
            continue;

        // The probed squad may pass a slower nearby squad ahead of it that goes the same way.
        //
        //   probed (fast)        nearby (slow)
        //   (=========)>   ...   (=========)>   ----> both drive this way
        //
        bool isFaster = ProbedSquadMotion.speed > NearbySquadMotion.speed;
        bool isPassing = isSameWay && isFaster && Prediction.aheadM > 0;

        // One reroute try per tick, nearby squad, and order; passes retry while following.
        bool isLongWait = Prediction.totalSec >= minRerouteWaitSec;
        float trialAgeSec = sim::NowSec - Squad.recentPassTrialSec;
        bool isTrialDue = !Squad.areMovingSquadsAvoided[NearbySquad.index];
        if (isPassing)
            isTrialDue = trialAgeSec >= passRetrySec;
        bool canTry = isLongWait && !hasTried && isTrialDue;
        if (canTry && isPassing &&
            tryPass(Squad, ProbedSquadMotion, NearbySquadMotion, Prediction))
            return;

        // Crossings are left to yielding (TODO: confirm the reason).
        bool canReroute = canTry && !isPassing && !Prediction.isCrossing;

        // No pair reroute with a squad that has already tried a reroute around this one.
        bool canPair =
            canReroute && Prediction.isHeadOn && !NearbySquad.areMovingSquadsAvoided[Squad.index];
        if (canPair &&
            tryPairRoutes(Squad, NearbySquad, ProbedSquadMotion, NearbySquadMotion, Prediction))
            return;

        if (canReroute) {
            Squad.areMovingSquadsAvoided[NearbySquad.index] = true;
            if (tryRouteAround(Squad, NearbySquad, ProbedSquadMotion, NearbySquadMotion,
                               Prediction))
                return;
        }
        bool didTry = canReroute || (canTry && isPassing);
        hasTried = hasTried || didTry;
        if (Prediction.isMetWhileWaiting)
            continue;
        if (!wasYielding && !shouldYieldTo(Squad, NearbySquad, Prediction))
            continue;

        // The yield speed brings the formation to the first wait place as that wait ends.
        float firstStopStartSec = Prediction.firstMeetSec - coord::predictionStepSec;
        float holdSec = firstStopStartSec + Prediction.firstStopLengthSec;
        float holdSpeed = Prediction.firstStopTravelM / holdSec;

        // A crossing caps only below a fraction of the squad speed, so that the cap comes later.
        float lateSpeed = lateYieldSpeedFraction * ProbedSquadMotion.speed;
        bool isCapEarly = Prediction.isCrossing && holdSpeed > lateSpeed;

        // `coord::predictSquadMotion` predicts the squad at its lowest cap until that cap ends.
        if (!isCapEarly && holdSpeed < Squad.yieldSpeedCap) {
            Squad.yieldHoldEndSec = sim::NowSec + holdSec;
            Squad.yieldSpeedCap = holdSpeed;
        }

        // The speed cap covers all nearby squads, but only one is recorded as yielded to.
        if (wasYielding || !isYieldKept) {
            Squad.yieldToIndex = NearbySquad.index;
            Squad.squadsRecentYieldSec[NearbySquad.index] = sim::NowSec;
            isYieldKept = true;
        }
    }
    if (!isYieldKept)
        Squad.yieldToIndex = sim::noSquad;
}
