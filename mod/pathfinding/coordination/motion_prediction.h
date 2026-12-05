#ifndef MOTION_PREDICTION_H
#define MOTION_PREDICTION_H

// Motion prediction for squad coordination (moving_ahead.c). Each moving squad formation is
// predicted as a capsule that slides along its route, at its yield speed cap until its yield
// ends, then at its top speed. Distances are in meters, and times are in seconds from now.

#include <stdbool.h>

#include "sim.h"

#define STEP_SECONDS 0.25f                   // time step of motion predictions
#define MAX_PREDICTION_SECONDS 120.0f        // prediction horizon
#define PREDICTION_STEP_COUNT ((int)(MAX_PREDICTION_SECONDS / STEP_SECONDS))
#define GAP_METERS 2.0f                      // gap kept between capsules

// The capsules of the second squad in a meeting are lengthened at both ends by its travel in
// this time.
#define TIME_MARGIN_SECONDS 0.5f

// A route with the route distance of each point. The pointers point into a squad route or a
// trial route, without a copy.
typedef struct {
    const V2 *points;
    const float *distances;
    int count;
} Polyline;

// Predicted motion of a squad formation along a route: at `hold_speed` for `hold_seconds`, then
// at `speed`. Route distances are those of `route`.
typedef struct {
    float hold_speed;          // yield speed cap, or `speed` for a squad not yielding
    float hold_seconds;        // time left until the yield ends
    Polyline route;
    float rear_start;                  // route distance of the rear edge now
    float front_start;                 // route distance of the front edge now
    float remaining_meters;            // travel left until the formation stops
    float half_width;                  // capsule radius: half the formation width
    float speed;                       // top speed of the slowest member
    float lead_meters;                 // safety length added at both capsule ends
    const Squad *parking_squad;        // squad that parks at the end of the motion
} PredictedMotion;

// A segment with a radius: the area within `radius` of the segment.
typedef struct {
    V2 start;
    V2 end;
    float radius;
} Capsule;

// A `WaitPrediction` describes what happens when the yielding squad drives on, and waits
// whenever its next step would meet the passing squad. In an overtake, the faster squad that
// passes on the side is the yielding squad here, and the slower squad is the passing squad.
typedef struct {
    float wait_seconds;                     // total waiting time
    float first_wait_seconds;               // time when the first wait starts
    float last_wait_seconds;                // time when the last wait step starts
    float first_wait_travel;                // travel before the first wait
    float first_wait_length_seconds;        // length of the first unbroken wait
    bool is_met_while_waiting;              // the passing squad reaches the waiting squad
    bool is_head_on;                        // at the first wait, the fronts drive head-on
    bool is_crossing;                       // at the first wait, the routes cross
    float lateral_meters;                   // passing front offset to the right, at that time
    float ahead_meters;                     // passing front offset forward (> 0: ahead), same time
    bool is_blocked_by_parking;             // the passing squad parks in the way
    float blocked_seconds;                  // time when that block is reached
} WaitPrediction;

// A route found by a trial search, from the front member to the destination.
typedef struct {
    V2 points[MAX_WAYPOINTS];
    float distances[MAX_WAYPOINTS];
    int count;
} TrialRoute;

// `coordination_get_polyline_point` returns the point at route `distance`, clamped to the route
// ends.
V2 coordination_get_polyline_point(const Polyline *route, float distance);

// `coordination_get_polyline_direction` returns the route direction at route `distance`, or a
// zero vector where the route has no length.
V2 coordination_get_polyline_direction(const Polyline *route, float distance);

// `coordination_get_front_direction` returns the route direction at the formation front after
// `travel` meters, or a zero vector where the route has no length.
V2 coordination_get_front_direction(const PredictedMotion *motion, float travel);

// `coordination_get_travel_after` returns how far the formation drives in `seconds`. The result
// keeps growing past the route end.
float coordination_get_travel_after(const PredictedMotion *motion, float seconds);

// `coordination_predict_capsule` writes to `capsule` the area that the formation covers after
// `seconds` of driving. It returns false, with `capsule` unchanged, when the formation has
// reached its route end by then.
bool coordination_predict_capsule(const PredictedMotion *motion, float seconds, Capsule *capsule);

// `coordination_measure_point_segment_distance` returns the distance from `point` to the
// segment from `a` to `b`.
float coordination_measure_point_segment_distance(V2 point, V2 a, V2 b);

// `coordination_do_capsules_meet` returns true when the capsules come closer than `GAP_METERS`.
bool coordination_do_capsules_meet(const Capsule *first, const Capsule *second);

// `coordination_do_motions_meet` returns true when both formations, driving on without waiting,
// would meet within `MAX_PREDICTION_SECONDS` and before either one reaches its route end.
bool coordination_do_motions_meet(const PredictedMotion *first, const PredictedMotion *second);

// `coordination_get_squad_polyline` returns the current route of `squad` as a polyline that
// points into the squad.
Polyline coordination_get_squad_polyline(const Squad *squad);

// `coordination_get_trial_polyline` returns `route` as a polyline that points into it.
Polyline coordination_get_trial_polyline(const TrialRoute *route);

// `coordination_predict_squad_motion` predicts that `squad` drives on along its route at its
// yield speed cap until its yield ends, then at the top speed of its slowest member. Its capsules
// are lengthened at both ends by the travel in `TIME_MARGIN_SECONDS`.
PredictedMotion coordination_predict_squad_motion(const Squad *squad);

// `coordination_predict_motion_without_margin` works like `coordination_predict_squad_motion`,
// without the time margin, for the first squad of a meeting. Only the second squad motion
// carries the margin; otherwise, the margin would count twice.
PredictedMotion coordination_predict_motion_without_margin(const Squad *squad);

// `coordination_predict_route_motion` predicts the motion of `squad` along a trial route, without
// the time margin. The trial route start is treated as the current anchor position.
PredictedMotion coordination_predict_route_motion(const Squad *squad, const TrialRoute *route);

// `coordination_predict_wait` steps the yielding formation forward, and makes it wait whenever
// its next step would meet the passing formation. It stops at the yielding route end, at
// `MAX_PREDICTION_SECONDS`, or where the passing squad parks in the way.
WaitPrediction coordination_predict_wait(const PredictedMotion *yielding_squad_motion,
                                         const PredictedMotion *passing_squad_motion);

#endif
