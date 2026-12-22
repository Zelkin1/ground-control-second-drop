// This header exposes the motion prediction (motion_prediction.cpp) to squad coordination
// (moving_ahead.cpp, trial_routes.cpp). Each moving squad formation is predicted as a capsule that
// slides along its route, at its yield speed cap until its yield ends, then at its top speed.
// Distances are in meters, and times are in seconds from the current tick. In the wait prediction
// of an overtake, the faster squad that passes on the side is the yielding squad, and the slower
// squad is the passing squad.
#pragma once

#include "sim.h"

namespace coord {

constexpr float capsuleGapM = 2.0f;               // gap kept between capsules
constexpr float predictionStepSec = 0.25f;        // time step of motion predictions
constexpr float maxPredictionSec = 120.0f;        // prediction horizon
constexpr int predictionStepCount = static_cast<int>(maxPredictionSec / predictionStepSec);
// Travel time added at both capsule ends of the second squad of a meeting.
constexpr float timeMarginSec = 0.5f;

// A view of a squad route or a trial route, without a copy.
struct Polyline_ {
    const V2 *points;
    const float *dist;        // route distance of each point from the route start
    int pointCount;           // number of points
};

// Predicted motion of a squad formation along a route: `holdSpeed` for `holdSec`, then `speed`.
struct PredictedMotion_ {
    float speed;                   // top speed of the slowest member, with a floor
    float endMarginM;              // safety length added at both capsule ends
    float holdSec;                 // time left until the yield ends
    float holdSpeed;               // yield speed cap, or `speed` for a squad not yielding
    float halfWidthM;              // capsule radius: half the formation width
    float rearStartM;              // route distance of the rear edge at the start of the motion
    float frontStartM;             // route distance of the front edge at the start of the motion
    float remainingTravelM;        // travel left until the formation stops
    // The route, a squad route or a trial route, viewed without a copy (`coord::getMotionRoute`).
    int routePointCount;        // number of route points
    const V2 *routePoints;
    const float *routeDist;                 // route distance of each route point
    const sim::Squad_ *parkingSquad;        // squad that parks at the end of the motion
};

// A segment with a radius: the area within `radius` of the segment.
struct Capsule_ {
    V2 start;
    V2 end;
    float radius;
};

// Waits of a yielding squad that stops whenever its next step would meet the passing squad.
struct WaitPrediction_ {
    float totalSec;                  // total waiting time
    float firstMeetSec;              // end time of the first step that meets the passing squad
    float finalMeetSec;              // end time of the final step that meets it
    float firstStopTravelM;          // travel before the first wait
    float firstStopLengthSec;        // length of the first unbroken wait
    bool isMetWhileWaiting;          // the passing squad reaches the waiting squad
    bool isBlockedByParking;         // the passing squad parks in the way
    float blockedSec;                // time when the yielding squad reaches the parked one
    // Meeting at the first wait, seen from the yielding front:
    bool isCrossing;        // the front directions differ by 45 to 135 degrees
    bool isHeadOn;          // the front directions differ by more than 135 degrees
    float lateralM;         // offset of the passing front to the right
    float aheadM;           // offset of the passing front forward
};

// A route found by a trial search, from the front member to the destination.
struct TrialRoute_ {
    V2 points[sim::maxWaypoints];
    float dist[sim::maxWaypoints];        // route distance of each point
    int pointCount;                       // number of points
};

// `coord::getPolylinePoint` returns the point at route `distance`, clamped to the route
// ends.
V2 getPolylinePoint(const Polyline_ &Route, float distance);

// `coord::getPolylineDirection` returns the route direction at route `distance`, or a
// zero vector where the route has no length.
V2 getPolylineDirection(const Polyline_ &Route, float distance);

// `coord::getMotionRoute` returns the route of `Motion` as a polyline.
Polyline_ getMotionRoute(const PredictedMotion_ &Motion);

// `coord::getFrontDirection` returns the route direction at the formation front after
// `travel` meters, or a zero vector where the route has no length.
V2 getFrontDirection(const PredictedMotion_ &Motion, float travel);

// `coord::getTravelAfter` returns how far the formation drives in `sec`, not limited to the
// route end.
float getTravelAfter(const PredictedMotion_ &Motion, float sec);

// `coord::predictCapsule` returns the area that the formation covers after `sec`, or nothing when
// it has reached its route end by then.
[[nodiscard]] std::optional<Capsule_> predictCapsule(const PredictedMotion_ &Motion, float sec);

// `coord::findMeetWindow` returns the first time that both formations, driving on, meet before
// a route end, or nothing, and stores the final meeting time in a non-null `finalMeetSecSlot`.
[[nodiscard]] std::optional<float> findMeetWindow(const PredictedMotion_ &First,
                                                  const PredictedMotion_ &Second,
                                                  float *finalMeetSecSlot);

// `coord::doMotionsMeet` returns true when both formations, driving on without waiting,
// would meet within `maxPredictionSec` and before either one reaches its route end.
bool doMotionsMeet(const PredictedMotion_ &First, const PredictedMotion_ &Second);

// `coord::predictSquadMotion` predicts `Squad` driving on at its yield speed cap until the yield
// ends, then at its slowest member's top speed; `timeMarginSec` lengthens its capsules.
PredictedMotion_ predictSquadMotion(const sim::Squad_ &Squad);

// `coord::predictMotionWithoutMargin` works like `coord::predictSquadMotion` without the time
// margin, for the first squad of a meeting, so that only the second squad carries the margin.
PredictedMotion_ predictMotionWithoutMargin(const sim::Squad_ &Squad);

// `coord::predictRouteMotion` predicts the motion of `Squad` along a trial route, without
// the time margin. The trial route start is treated as the current anchor position.
PredictedMotion_ predictRouteMotion(const sim::Squad_ &Squad, const TrialRoute_ &Route);

// `coord::predictWait` steps the yielding formation, which waits when its next step meets the
// passing one, up to its route end, `maxPredictionSec`, or a passing squad parked in the way.
WaitPrediction_ predictWait(const PredictedMotion_ &YieldingSquadMotion,
                            const PredictedMotion_ &PassingSquadMotion);

}
