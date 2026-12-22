// Trial reroutes of squad coordination (moving_ahead.cpp). A reroute stamps blocking discs on
// the grid ("stamps") that the route search must avoid: along the corridor that the avoided squad
// will drive through, or beside the route of the rerouting squad to push that route aside. A
// trial search checks first that the new route would help. The real reroute then reuses the
// stamps of the taken trial route.

#include "sim.h"
#include "formation.h"
#include "trial_routes.h"
#include "fast_math.h"
#include "segment.h"

using namespace std;

namespace {

constexpr float minGainSec = 1.0f;               // smallest arrival gain that justifies a reroute
constexpr float corridorMarginM = 1.0f;          // corridor stamp radius added to the half width
constexpr float stampStepFraction = 0.5f;        // smallest stamp spacing, per stamp radius
constexpr int trialSearchBudget = 500;           // search budget of a trial route search
constexpr float trialSearchToleranceM = 0.0f;        // trial routes must reach the destination
constexpr float deviationStepM = 4.0f;               // sample spacing on trial routes
constexpr float deviationMarginCells = 3.0f;         // allowed deviation beyond the needed gap
constexpr int maxTrialSearches = 2;                  // trial searches per reroute attempt
constexpr float earlySideStampRadii = 3.0f;        // early side stamps start this many radii ahead
constexpr float closePassCells = 0.5f;             // side stamp shrink toward the current route
constexpr float closePassSetUpCells = 0.5f;        // the same for the set-up stamp radius
constexpr float closePassMinRadiusCells = 2.0f;        // smallest radius of shrunk side stamps
// Stamps available to each trial search; the stamp array is split evenly between them.
constexpr int maxStampsPerSearch = sim::maxMoveAheadStamps / maxTrialSearches;

// Outcome of one trial search.
enum class TrialResult {
    REJECTED,
    TAKEN,
    SEARCHED_AGAIN,        // another squad was met; search again with stamps
};

// Trial routes of the most recent `coord::runTrialSearches`; a single reroute fills the first.
constinit coord::TrialRoute_ TrialRoutes[coord::trialRouteCount] = {};


// `getCorridorRange` returns the first and the final route distance that the formation of
// `Squad` covers during the predicted waits, plus `coord::corridorMarginSec` at both ends.
tuple<float, float> getCorridorRange(const sim::Squad_ &Squad,
                                     const coord::PredictedMotion_ &Motion,
                                     const coord::WaitPrediction_ &Prediction) {

    float startSec = fmax(0.0f, Prediction.firstMeetSec - coord::corridorMarginSec);
    float endSec = Prediction.finalMeetSec + coord::corridorMarginSec;
    float rearDist = Motion.rearStartM + coord::getTravelAfter(Motion, startSec);
    float frontDist = Motion.frontStartM + coord::getTravelAfter(Motion, endSec);
    float fromDist = clampFloat(rearDist, 0, Squad.routeLength);
    float toDist = clampFloat(frontDist, fromDist, Squad.routeLength);
    return {fromDist, toDist};
}


// `addStamps` adds up to `maxStampsPerSearch` stamps for `ReroutingSquad` along the stretch of
// the `FollowedSquad` route, `sideOffset` to its right, with search and set-up radii.
void addStamps(sim::Squad_ &ReroutingSquad,
               const sim::Squad_ &FollowedSquad,
               float fromDist,
               float toDist,
               float sideOffset,
               float radius,
               float setUpRadius) {

    // The step grows so that the stamps reach the range end. TODO: confirm the half radius.
    float span = toDist - fromDist;
    int gapCount = maxStampsPerSearch - 1;
    float minStep = span / gapCount;
    float step = fmax(stampStepFraction * radius, minStep);

    int endCount = ReroutingSquad.moveAheadStampCount + maxStampsPerSearch;
    float dist = fromDist;
    while (ReroutingSquad.moveAheadStampCount < endCount) {
        auto [point, direction] = route::getPoint(FollowedSquad, fmin(dist, toDist));
        V2 offset = vecMult(vecTurnRight(direction), sideOffset);

        int index = ReroutingSquad.moveAheadStampCount;
        ReroutingSquad.moveAheadStampCenters[index] = vecAdd(point, offset);
        ReroutingSquad.moveAheadStampRadii[index] = radius;
        ReroutingSquad.moveAheadSetUpStampRadii[index] = setUpRadius;
        ReroutingSquad.moveAheadStampCount++;
        if (dist >= toDist)
            break;
        dist += step;
    }
}


// `searchTrialRoute` searches a route from the front member to the destination, with the
// current stamps in place. It returns false when the search finds no route within its budget.
[[nodiscard]] bool searchTrialRoute(const sim::Squad_ &Squad, coord::TrialRoute_ &Route) {
    const sim::Unit_ &FrontMember = sim::findClosestMember(Squad, Squad.destination);

    // One route point is left free for the front member position.
    span points(sim::PathPoints, 2 * (sim::maxWaypoints - 1));
    optional<int> foundCount = mover::searchPath(FrontMember, Squad.destination,
                                                 trialSearchToleranceM, trialSearchBudget, points);
    int count = foundCount.value_or(0);
    if (count <= 0)
        return false;

    Route.points[0] = FrontMember.position;
    Route.dist[0] = 0;
    for (int i = 1; i <= count; i++) {
        Route.points[i] = sim::getPairPoint(sim::PathPoints, i - 1);
        float length = vecLen(vecSub(Route.points[i], Route.points[i - 1]));
        Route.dist[i] = Route.dist[i - 1] + length;
    }
    Route.pointCount = count + 1;
    return true;
}


// `canEitherWait` returns true when one squad waiting for the other solves the meeting, whether
// the first or the second squad waits. The squad that does not wait carries the time margin.
bool canEitherWait(const coord::PredictedMotion_ &FirstSquadMotion,
                   const coord::PredictedMotion_ &SecondSquadMotion) {

    coord::WaitPrediction_ FirstSquadPrediction =
        coord::predictWait(FirstSquadMotion, SecondSquadMotion);

    coord::PredictedMotion_ SecondMotionWithoutMargin = SecondSquadMotion;
    SecondMotionWithoutMargin.endMarginM = 0;
    coord::PredictedMotion_ FirstMotionWithMargin = FirstSquadMotion;
    FirstMotionWithMargin.endMarginM = FirstSquadMotion.speed * coord::timeMarginSec;
    coord::WaitPrediction_ SecondSquadPrediction =
        coord::predictWait(SecondMotionWithoutMargin, FirstMotionWithMargin);

    bool canWait = !FirstSquadPrediction.isMetWhileWaiting;
    canWait = canWait || !SecondSquadPrediction.isMetWhileWaiting;
    return canWait;
}


// `findSquadToAvoid` returns the index of the first moving squad met by `ReroutingSquadMotion`,
// except `skippedIndex`, or `noSquad`. With `isSearchedAgain`, it stamps that squad's corridor.
int findSquadToAvoid(sim::Squad_ &ReroutingSquad,
                     const coord::PredictedMotion_ &ReroutingSquadMotion,
                     int skippedIndex,
                     bool isWaitingAllowed,
                     bool isSearchedAgain) {

    for (int i = 0; i < sim::SquadCount; i++) {
        const sim::Squad_ &AvoidedSquad = sim::Squads[i];
        bool isAvoidedSquadMoving =
            &AvoidedSquad != &ReroutingSquad && AvoidedSquad.state == sim::SquadState::MOVING;
        bool isAvoidedSquadChecked = isAvoidedSquadMoving && !AvoidedSquad.isSettled;
        isAvoidedSquadChecked = isAvoidedSquadChecked && i != skippedIndex;
        if (!isAvoidedSquadChecked || !sim::areSquadsCoordinated(ReroutingSquad, AvoidedSquad))
            continue;

        coord::PredictedMotion_ AvoidedSquadMotion = coord::predictSquadMotion(AvoidedSquad);
        if (!coord::doMotionsMeet(ReroutingSquadMotion, AvoidedSquadMotion))
            continue;

        // Pair checks (`isWaitingAllowed`) ignore meetings that waiting can solve.
        if (isWaitingAllowed && canEitherWait(ReroutingSquadMotion, AvoidedSquadMotion))
            continue;

        coord::WaitPrediction_ Prediction =
            coord::predictWait(ReroutingSquadMotion, AvoidedSquadMotion);

        // Head-on meetings go to a pair trial; stamps could push its routes to the wrong side.
        if (isWaitingAllowed && Prediction.isHeadOn)
            continue;

        // Crossing meetings count too, because accepting them gave no gain.
        if (isSearchedAgain)
            coord::addCorridorStamps(ReroutingSquad, AvoidedSquad, AvoidedSquadMotion, Prediction);
        return i;
    }
    return sim::noSquad;
}


// `measurePolylineOffset` returns the distance from `point` to the nearest segment of `Route`,
// positive to the right of that segment, as given by `vecTurnRight`, and negative on its left.
float measurePolylineOffset(V2 point, const coord::Polyline_ &Route) {
    float minDist = form::largeValue;
    float side = 1.0f;
    for (int i = 1; i < Route.pointCount; i++) {
        float dist = segment::measureDistance(point, Route.points[i - 1], Route.points[i]);
        if (dist >= minDist)
            continue;
        minDist = dist;

        // A positive cross product puts the point on the left of the segment.
        V2 along = vecSub(Route.points[i], Route.points[i - 1]);
        V2 toPoint = vecSub(point, Route.points[i - 1]);
        side = vecCross(along, toPoint) > 0 ? -1.0f : 1.0f;
    }
    float offset = side * minDist;
    return offset;
}


// `isRouteCloseOnSide` tells whether the trial `Route` stays on side `sideSign` of the current
// route, within the needed gap plus a few cells, and writes `isWrongSide`; a sign of 0 accepts
// both.
bool isRouteCloseOnSide(const coord::TrialRoute_ &Route,
                        const coord::PredictedMotion_ &ReroutingSquadMotion,
                        const coord::PredictedMotion_ &AvoidedSquadMotion,
                        float sideSign,
                        bool &isWrongSide) {

    coord::Polyline_ CurrentPolyline = coord::getMotionRoute(ReroutingSquadMotion);
    coord::Polyline_ TrialPolyline = {
        .points = Route.points,
        .dist = Route.dist,
        .pointCount = Route.pointCount,
    };

    // The needed gap is the sideways distance between the formation centers, with a capsule gap
    // spare.
    float gap =
        ReroutingSquadMotion.halfWidthM + AvoidedSquadMotion.halfWidthM + coord::capsuleGapM;
    float maxDeviation = gap + deviationMarginCells * gc::cellSideM;

    // The trial route side is that of its farthest sample from the current route.
    float length = Route.dist[Route.pointCount - 1];
    float farthestOffset = 0;
    for (int i = 0; i <= static_cast<int>(length / deviationStepM); i++) {
        float trialDist = i * deviationStepM;
        V2 point = coord::getPolylinePoint(TrialPolyline, trialDist);
        float offset = measurePolylineOffset(point, CurrentPolyline);
        if (fabs(offset) > fabs(farthestOffset))
            farthestOffset = offset;
    }
    isWrongSide = farthestOffset * sideSign < 0;
    bool isCloseOnSide = fabs(farthestOffset) <= maxDeviation && !isWrongSide;
    return isCloseOnSide;
}


// `checkSingleRoute` searches the trial `Route` for `ReroutingSquad` alone. It takes the route
// when it stays close, arrives earlier, and meets no other moving squad.
TrialResult checkSingleRoute(sim::Squad_ &ReroutingSquad,
                             const coord::PredictedMotion_ &ReroutingSquadMotion,
                             const coord::PredictedMotion_ &AvoidedSquadMotion,
                             float sideSign,
                             bool isSearchedAgain,
                             coord::TrialRoute_ &Route,
                             bool &isWrongSide) {

    bool isUsable = searchTrialRoute(ReroutingSquad, Route);
    isUsable = isUsable && isRouteCloseOnSide(Route, ReroutingSquadMotion, AvoidedSquadMotion,
                                              sideSign, isWrongSide);
    if (!isUsable)
        return TrialResult::REJECTED;

    // `oldRouteArrivalSec` includes the predicted waits on the current route.
    coord::PredictedMotion_ RouteMotion = coord::predictRouteMotion(ReroutingSquad, Route);
    float latestSec = ReroutingSquad.oldRouteArrivalSec - minGainSec;
    float arrivalSec = sim::NowSec + RouteMotion.remainingTravelM / RouteMotion.speed;
    if (arrivalSec > latestSec)
        return TrialResult::REJECTED;

    // A single reroute must avoid every other squad, even where waiting could help.
    bool isWaitingAllowed = false;
    int avoidedIndex = findSquadToAvoid(ReroutingSquad, RouteMotion, sim::noSquad,
                                        isWaitingAllowed, isSearchedAgain);
    if (avoidedIndex == sim::noSquad)
        return TrialResult::TAKEN;

    TrialResult result = isSearchedAgain ? TrialResult::SEARCHED_AGAIN : TrialResult::REJECTED;
    return result;
}


// `checkPairRoutes` takes trial routes for both squads of a head-on pair when both stay close, on
// the pass side, no longer meet, and gain enough time in sum. Neither motion has the time margin.
TrialResult checkPairRoutes(sim::Squad_ &FirstSquad,
                            sim::Squad_ &SecondSquad,
                            const coord::PredictedMotion_ &FirstSquadMotion,
                            const coord::PredictedMotion_ &SecondSquadMotion,
                            float passSideSign,
                            bool isSearchedAgain,
                            span<coord::TrialRoute_, coord::trialRouteCount> Routes,
                            span<bool, coord::trialRouteCount> areRoutesOnWrongSide) {

    constexpr int firstIndex = coord::firstSquadTrialIndex;
    constexpr int secondIndex = coord::secondSquadTrialIndex;

    // Both side flags are written, because the next trial of each squad reads its own flag.
    areRoutesOnWrongSide[firstIndex] = false;
    areRoutesOnWrongSide[secondIndex] = false;
    bool areFound = searchTrialRoute(FirstSquad, Routes[firstIndex]) &&
                    searchTrialRoute(SecondSquad, Routes[secondIndex]);
    if (!areFound)
        return TrialResult::REJECTED;

    bool isFirstRouteClose =
        isRouteCloseOnSide(Routes[firstIndex], FirstSquadMotion, SecondSquadMotion, passSideSign,
                           areRoutesOnWrongSide[firstIndex]);
    bool isSecondRouteClose =
        isRouteCloseOnSide(Routes[secondIndex], SecondSquadMotion, FirstSquadMotion, passSideSign,
                           areRoutesOnWrongSide[secondIndex]);
    if (!isFirstRouteClose || !isSecondRouteClose)
        return TrialResult::REJECTED;

    coord::PredictedMotion_ FirstSquadRouteMotion =
        coord::predictRouteMotion(FirstSquad, Routes[firstIndex]);
    coord::PredictedMotion_ SecondSquadRouteMotion =
        coord::predictRouteMotion(SecondSquad, Routes[secondIndex]);

    // No waits are predicted on the trial routes, unlike in `oldRouteArrivalSec`.
    float firstSquadArrivalSec =
        sim::NowSec + FirstSquadRouteMotion.remainingTravelM / FirstSquadRouteMotion.speed;
    float secondSquadArrivalSec =
        sim::NowSec + SecondSquadRouteMotion.remainingTravelM / SecondSquadRouteMotion.speed;
    float gainSec = FirstSquad.oldRouteArrivalSec - firstSquadArrivalSec;
    gainSec += SecondSquad.oldRouteArrivalSec - secondSquadArrivalSec;
    if (gainSec < minGainSec ||
        coord::doMotionsMeet(FirstSquadRouteMotion, SecondSquadRouteMotion))
        return TrialResult::REJECTED;

    // Unlike in `checkSingleRoute`, waiting may solve third-squad meetings; TODO: confirm why.
    bool isWaitingAllowed = true;
    int firstSquadAvoidedIndex = findSquadToAvoid(
        FirstSquad, FirstSquadRouteMotion, SecondSquad.index, isWaitingAllowed, isSearchedAgain);
    int secondSquadAvoidedIndex = findSquadToAvoid(
        SecondSquad, SecondSquadRouteMotion, FirstSquad.index, isWaitingAllowed, isSearchedAgain);
    if (firstSquadAvoidedIndex == sim::noSquad && secondSquadAvoidedIndex == sim::noSquad)
        return TrialResult::TAKEN;

    TrialResult result = isSearchedAgain ? TrialResult::SEARCHED_AGAIN : TrialResult::REJECTED;
    return result;
}


// `addSideStampRow` stamps a row of discs `offset` to the right of the squad route, along the
// stretch covered during the predicted waits plus the margin, ending short of the destination.
void addSideStampRow(sim::Squad_ &Squad,
                     const coord::PredictedMotion_ &Motion,
                     const coord::WaitPrediction_ &Prediction,
                     float offset,
                     float radius,
                     float setUpRadius,
                     float cornerGap,        // corner gap of the member closest to the destination
                     bool isEarlyStart) {

    // Discs start a radius or more ahead of the front, so that none covers the formation.
    auto [fromDist, toDist] = getCorridorRange(Squad, Motion, Prediction);
    fromDist = fmax(fromDist, Motion.frontStartM + radius);
    if (isEarlyStart)
        fromDist = Motion.frontStartM + earlySideStampRadii * radius;

    // The row ends short of the destination, so that the route does not loop past it or turn back.
    float clearance = radius + cornerGap;
    float along2 = squared(clearance) - squared(offset);
    float runInM = radius;

    // A row more than `clearance` aside never comes that close, and its end is not moved.
    if (along2 > 0)
        toDist = fmin(toDist, Squad.routeLength - sqrt(along2) - runInM);
    toDist = fmax(toDist, fromDist);
    addStamps(Squad, Squad, fromDist, toDist, offset, radius, setUpRadius);
}

}        // --------------------- END namespace ---------------------


// `coord::addCorridorStamps` blocks the stretch of the `AvoidedSquad` route that its formation
// covers around the predicted waits. A route search then has to find a way around it.
void coord::addCorridorStamps(sim::Squad_ &ReroutingSquad,
                              const sim::Squad_ &AvoidedSquad,
                              const coord::PredictedMotion_ &AvoidedSquadMotion,
                              const coord::WaitPrediction_ &Prediction) {

    auto [fromDist, toDist] = getCorridorRange(AvoidedSquad, AvoidedSquadMotion, Prediction);
    float radius = AvoidedSquadMotion.halfWidthM + corridorMarginM;
    addStamps(ReroutingSquad, AvoidedSquad, fromDist, toDist, 0, radius, radius);
}


// `coord::beginTrial` stores the arrival time on the current route, including the predicted waits,
// and starts a move-ahead reroute with no stamps.
void coord::beginTrial(sim::Squad_ &Squad, const coord::PredictedMotion_ &Motion, float waitSec) {
    Squad.oldRouteArrivalSec = sim::NowSec + Motion.remainingTravelM / Motion.speed + waitSec;
    Squad.isRerouting = true;
    Squad.isMoveAheadReroute = true;
    Squad.moveAheadStampCount = 0;
}


// `coord::endRejectedTrial` restores the rerouting state from before `coord::beginTrial()`, and
// turns the move-ahead stamps off.
void coord::endRejectedTrial(sim::Squad_ &Squad, bool wasRerouting) {
    Squad.isRerouting = wasRerouting;
    Squad.isMoveAheadReroute = false;
}


// `coord::runTrialSearches` runs trial searches until a route is taken or rejected. A search that
// meets another squad stamps its corridor and searches again, up to `maxTrialSearches` in all.
const coord::TrialRoute_ *coord::runTrialSearches(
    sim::Squad_ &FirstSquad,
    sim::Squad_ *SecondSquad,
    const coord::PredictedMotion_ &FirstSquadMotion,
    const coord::PredictedMotion_ &SecondSquadMotion,
    float sideSign,
    span<bool, coord::trialRouteCount> areRoutesOnWrongSide) {

    constexpr int firstIndex = coord::firstSquadTrialIndex;

    TrialResult result = TrialResult::SEARCHED_AGAIN;
    for (int i = 0; result == TrialResult::SEARCHED_AGAIN; i++) {
        bool isSearchedAgain = i + 1 < maxTrialSearches;
        if (SecondSquad) {
            result = checkPairRoutes(FirstSquad, *SecondSquad, FirstSquadMotion, SecondSquadMotion,
                                     sideSign, isSearchedAgain, TrialRoutes, areRoutesOnWrongSide);
        } else {
            result = checkSingleRoute(FirstSquad, FirstSquadMotion, SecondSquadMotion, sideSign,
                                      isSearchedAgain, TrialRoutes[firstIndex],
                                      areRoutesOnWrongSide[firstIndex]);
        }
    }
    const coord::TrialRoute_ *TakenRoute = nullptr;
    if (result == TrialResult::TAKEN)
        TakenRoute = &TrialRoutes[firstIndex];
    return TakenRoute;
}


// `coord::addSideStamps` sizes the discs to push the route `shift` aside. The gap is the corner
// gap for searches, and the half width plus the lane margin for the set-up. Across the route:
//
//   disc center   current route    disc edge new route
//        +--------------+--------------+---------+----> toward the pass side
//        |<-- shift --->|<- shift-gap->|<- gap ->|
//        |<----------- radius -------->|
//
void coord::addSideStamps(sim::Squad_ &Squad,
                          const coord::PredictedMotion_ &Motion,
                          const coord::WaitPrediction_ &Prediction,
                          float sideSign,
                          float shift,
                          bool isEarlyStart) {

    float centerOffset = shift;
    float cornerGap = mover::getCornerGap(sim::findClosestMember(Squad, Squad.destination));
    float radius = 2 * shift - cornerGap;
    float setUpRadius = 2 * shift - (Motion.halfWidthM + form::laneMarginM);

    // The disc edges move half a cell back toward the current route, for a closer pass.
    float shrink = closePassCells * gc::cellSideM;
    float setUpShrink = closePassSetUpCells * gc::cellSideM;
    float edgeOffset = radius - centerOffset - shrink;
    float setUpEdgeOffset = setUpRadius - centerOffset - setUpShrink;

    // At the smallest radius, the center moves and the edges do not. TODO: confirm the minimum.
    radius = fmax(centerOffset + edgeOffset, closePassMinRadiusCells * gc::cellSideM);
    centerOffset = radius - edgeOffset;
    setUpRadius = centerOffset + setUpEdgeOffset;
    addSideStampRow(Squad, Motion, Prediction, -sideSign * centerOffset, radius, setUpRadius,
                    cornerGap, isEarlyStart);
}


// `coord::addPassStamps` puts the disc edge on the new route, `gap` aside toward the pass side.
// Unlike in `coord::addSideStamps`, no gap separates the two. Across the route:
//
//   disc center   current route    disc edge = new route
//        +--------------+--------------+----> toward the pass side
//        |<--- gap ---->|<--- gap ---->|
//        |<---------- radius --------->|
//        |<------ set-up radius --->|<>| half width + lane margin
//
void coord::addPassStamps(sim::Squad_ &PassingSquad,
                          const coord::PredictedMotion_ &PassingSquadMotion,
                          const coord::WaitPrediction_ &PassPrediction,
                          float sideSign,
                          float gap) {

    // No corner gap is subtracted: the path search leaves it at corners only, not along segments.
    float radius = 2 * gap;

    // The set-up discs end short of the new route, so that the formation lanes fit beside them.
    float setUpRadius = radius - (PassingSquadMotion.halfWidthM + form::laneMarginM);
    const sim::Unit_ &ClosestMember =
        sim::findClosestMember(PassingSquad, PassingSquad.destination);
    float cornerGap = mover::getCornerGap(ClosestMember);
    addSideStampRow(PassingSquad, PassingSquadMotion, PassPrediction, -sideSign * gap, radius,
                    setUpRadius, cornerGap, false);
}
