// The tests in this file check the route geometry, capsule, and meeting functions of the motion
// prediction (motion_prediction.c). tests/run_tests.sh builds and runs them.

#include <math.h>
#include <stdbool.h>

#include "sim.h"
#include "formation.h"
#include "motion_prediction.h"
#include "check.h"

#define POSITION_TOLERANCE 1e-4f        // tolerance for positions and distances, in meters
#define LONG_ROUTE_METERS 100.0f        // length of the straight test route
#define CAPSULE_OFFSET_METERS 0.1f      // test capsule offset from the meeting distance

// motion_prediction.c uses these globals and `coordination_measure_shape` from other files. They
// are defined here; otherwise, the test would not link. The tested functions do not read them.
Unit sim_units[MAX_UNITS];
float sim_now_seconds;


// `coordination_measure_shape` stands in for the real function and returns an empty shape.
FormationShape coordination_measure_shape(const Squad *squad) {
    (void)squad;
    return (FormationShape){0};
}


// `is_near` returns true when `value` lies within `POSITION_TOLERANCE` of `expected`.
static bool is_near(float value, float expected) {
    return fabsf(value - expected) <= POSITION_TOLERANCE;
}


// `is_near_v2` returns true when the components of `value` lie within `POSITION_TOLERANCE` of
// `expected_x` and `expected_y`.
static bool is_near_v2(V2 value, float expected_x, float expected_y) {
    return is_near(value.x, expected_x) && is_near(value.y, expected_y);
}


// The test routes are a bent route with a right-angle corner, a straight route, and a route
// without length.
static const V2 BENT_POINTS[] = {{0, 0}, {10, 0}, {10, 10}};
static const float BENT_DISTANCES[] = {0, 10, 20};
static const V2 STRAIGHT_POINTS[] = {{0, 0}, {LONG_ROUTE_METERS, 0}};
static const float STRAIGHT_DISTANCES[] = {0, LONG_ROUTE_METERS};
static const V2 STILL_POINTS[] = {{4, 4}, {4, 4}};
static const float STILL_DISTANCES[] = {0, 0};


// `test_polyline_point` checks points inside each segment of the bent route, at its corner, and
// before and past its ends, where the result is clamped to the end points.
static void test_polyline_point(void) {
    Polyline route = {
        .points = BENT_POINTS,
        .distances = BENT_DISTANCES,
        .count = 3,
    };
    V2 first_segment_point = coordination_get_polyline_point(&route, 5);
    V2 second_segment_point = coordination_get_polyline_point(&route, 15);
    V2 corner_point = coordination_get_polyline_point(&route, 10);
    V2 before_start_point = coordination_get_polyline_point(&route, -3);
    V2 past_end_point = coordination_get_polyline_point(&route, 25);
    check(is_near_v2(first_segment_point, 5, 0), "polyline point", 0);
    check(is_near_v2(second_segment_point, 10, 5), "polyline point", 1);
    check(is_near_v2(corner_point, 10, 0), "polyline point", 2);
    check(is_near_v2(before_start_point, 0, 0), "polyline point", 3);
    check(is_near_v2(past_end_point, 10, 10), "polyline point", 4);

    // A route with one point returns that point at any distance.
    Polyline single_point = {
        .points = BENT_POINTS,
        .distances = BENT_DISTANCES,
        .count = 1,
    };
    V2 single_route_point = coordination_get_polyline_point(&single_point, 5);
    check(is_near_v2(single_route_point, 0, 0), "polyline point", 5);
}


// `test_polyline_direction` checks the direction on each segment of the bent route, and the zero
// vector on a route without length.
static void test_polyline_direction(void) {
    Polyline route = {
        .points = BENT_POINTS,
        .distances = BENT_DISTANCES,
        .count = 3,
    };
    V2 first_direction = coordination_get_polyline_direction(&route, 5);
    V2 second_direction = coordination_get_polyline_direction(&route, 15);
    check(is_near_v2(first_direction, 1, 0), "polyline direction", 0);
    check(is_near_v2(second_direction, 0, 1), "polyline direction", 1);

    Polyline still = {
        .points = STILL_POINTS,
        .distances = STILL_DISTANCES,
        .count = 2,
    };
    V2 still_direction = coordination_get_polyline_direction(&still, 0);
    check(is_near_v2(still_direction, 0, 0), "polyline direction", 2);
}


// `test_segment_distance` checks points closest to the inside of a segment, to its end, and to
// its start. A last case uses a segment without length.
static void test_segment_distance(void) {
    V2 a = v2(0, 0);
    V2 b = v2(10, 0);
    float inside_distance = coordination_measure_point_segment_distance(v2(5, 3), a, b);
    float end_distance = coordination_measure_point_segment_distance(v2(13, 4), a, b);
    float start_distance = coordination_measure_point_segment_distance(v2(-3, -4), a, b);
    check(is_near(inside_distance, 3), "segment distance", 0);
    check(is_near(end_distance, 5), "segment distance", 1);
    check(is_near(start_distance, 5), "segment distance", 2);

    // Both segment ends lie on one point.
    V2 point_segment = v2(2, 2);
    float point_distance =
        coordination_measure_point_segment_distance(v2(5, 6), point_segment, point_segment);
    check(is_near(point_distance, 5), "segment distance", 3);
}


// `test_capsules_meet` checks two parallel capsules just beyond and just within the meeting
// distance, and a segment that crosses a capsule segment.
static void test_capsules_meet(void) {
    // `meet_distance` is the segment distance at which the capsule gap equals `GAP_METERS`.
    Capsule base = {
        .start = v2(0, 0),
        .end = v2(10, 0),
        .radius = 1,
    };
    float meet_distance = 2 * base.radius + GAP_METERS;
    Capsule far = {
        .start = v2(0, meet_distance + CAPSULE_OFFSET_METERS),
        .end = v2(10, meet_distance + CAPSULE_OFFSET_METERS),
        .radius = 1,
    };
    Capsule near = {
        .start = v2(0, meet_distance - CAPSULE_OFFSET_METERS),
        .end = v2(10, meet_distance - CAPSULE_OFFSET_METERS),
        .radius = 1,
    };
    Capsule crossing = {
        .start = v2(5, -20),
        .end = v2(5, 20),
        .radius = 0,
    };

    check(!coordination_do_capsules_meet(&base, &far), "capsules meet", 0);
    check(coordination_do_capsules_meet(&base, &near), "capsules meet", 1);
    check(coordination_do_capsules_meet(&base, &crossing), "capsules meet", 2);
}


// `make_straight_motion` returns a motion along the straight test route, with no yield, no
// safety length, and no parking squad. The formation stops at the route end.
static PredictedMotion make_straight_motion(float rear_start, float front_start, float speed) {
    return (PredictedMotion){
        .hold_speed = speed,
        .hold_seconds = 0,
        .route =
            {
                .points = STRAIGHT_POINTS,
                .distances = STRAIGHT_DISTANCES,
                .count = 2,
            },
        .rear_start = rear_start,
        .front_start = front_start,
        .remaining_meters = LONG_ROUTE_METERS - front_start,
        .half_width = 2,
        .speed = speed,
        .lead_meters = 0,
        .parking_squad = NULL,
    };
}


// `test_travel_and_capsule` checks the travel of a yielding formation before and after its yield
// ends, and the capsules that `coordination_predict_capsule` writes for it.
static void test_travel_and_capsule(void) {
    // The travel is 2 * 2 = 4 meters within the yield, and 3 * 2 + 2 * 5 = 16 meters after it.
    PredictedMotion motion = make_straight_motion(10, 20, 5);
    motion.hold_speed = 2;
    motion.hold_seconds = 3;
    check(is_near(coordination_get_travel_after(&motion, 2), 4), "travel after", 0);
    check(is_near(coordination_get_travel_after(&motion, 5), 16), "travel after", 1);

    // The segment ends lie the half width (2 meters) inside the rear and front edges. After 100
    // seconds, the formation has reached the route end.
    Capsule capsule;
    bool is_moving = coordination_predict_capsule(&motion, 0, &capsule);
    check(is_moving && is_near_v2(capsule.start, 12, 0) && is_near_v2(capsule.end, 18, 0),
          "predict capsule", 0);
    check(!coordination_predict_capsule(&motion, 100, &capsule), "predict capsule", 1);

    // A formation shorter than its width becomes a circle at its middle.
    PredictedMotion short_motion = make_straight_motion(10, 12, 5);
    coordination_predict_capsule(&short_motion, 0, &capsule);
    check(is_near_v2(capsule.start, 11, 0) && is_near_v2(capsule.end, 11, 0), "predict capsule",
          2);
}


// `test_motions_meet` checks that a faster formation meets a slower one ahead on the same route.
// A formation ahead at the same speed keeps its distance until it reaches the route end.
static void test_motions_meet(void) {
    PredictedMotion first = make_straight_motion(10, 20, 5);
    PredictedMotion second = make_straight_motion(60, 70, 1);
    check(coordination_do_motions_meet(&first, &second), "motions meet", 0);

    PredictedMotion ahead = make_straight_motion(60, 70, 5);
    check(!coordination_do_motions_meet(&first, &ahead), "motions meet", 1);
}


int main(void) {
    test_polyline_point();
    test_polyline_direction();
    test_segment_distance();
    test_capsules_meet();
    test_travel_and_capsule();
    test_motions_meet();
    return report_checks("test_motion_prediction");
}
