// Motion prediction for squad coordination (moving_ahead.c). Each moving squad formation is
// predicted as a capsule that slides along its route, at its yield speed cap until its yield
// ends, then at its top speed. `coordination_predict_wait` steps one formation forward and lets
// it wait whenever its next step would meet the other one.
//
// A squad that yields to a third squad is predicted at its yield speed cap until its predicted
// wait ends. Predicted at its top speed only, it would seem to drive away from a squad behind
// it. That squad could then drive into its formation.

#include "sim.h"
#include "formation.h"
#include "motion_prediction.h"

#define MIN_PREDICTED_SPEED 0.5f            // slower squads are predicted at this speed
#define SAME_WAY_COSINE 0.7f                // above: same way (about 45 degrees)
#define HEAD_ON_COSINE (-0.7f)              // below: head-on (about 135 degrees)
#define DIRECTION_SPAN_METERS 1.0f          // route span for the front direction


// `coordination_get_polyline_point` returns the point at route `distance`, clamped to the route
// ends. A binary search finds the first point at or beyond `distance`.
V2 coordination_get_polyline_point(const Polyline *route, float distance) {
    if (route->count < 2)
        return route->points[0];

    // Find the segment that ends at the first point at or beyond `distance`.
    int low_index = 1;
    int high_index = route->count - 1;
    while (low_index < high_index) {
        int middle_index = (low_index + high_index) / 2;
        if (route->distances[middle_index] < distance)
            low_index = middle_index + 1;
        else
            high_index = middle_index;
    }

    // Interpolate on that segment.
    V2 from = route->points[low_index - 1];
    V2 segment = sub(route->points[low_index], from);
    float d_start = route->distances[low_index - 1];        // route distance at segment start
    float length = route->distances[low_index] - d_start;
    if (length <= 0)
        return from;
    float fraction = clamp_float((distance - d_start) / length, 0, 1);
    return add(from, mul(segment, fraction));
}


// `get_formation_capsule` returns the area that the formation covers after `travel` meters:
// a capsule from its rear to its front, as wide as the formation. The segment is the straight
// chord between two route points, so it cuts across route bends.
//
//      rear                      front
//       (|-------- radius --------|)
//        ^ rear + radius          ^ front - radius
//
static Capsule get_formation_capsule(const PredictedMotion *motion, float travel) {
    float rear = motion->rear_start + travel - motion->lead_meters;
    float front = motion->front_start + travel + motion->lead_meters;
    float radius = motion->half_width;

    // The segment ends are moved inward by the radius; otherwise, the rounded capsule ends
    // would reach beyond the formation. A formation shorter than its width becomes a circle.
    float segment_rear = rear + radius;
    float segment_front = front - radius;
    if (segment_rear > segment_front) {
        segment_rear = (rear + front) / 2;
        segment_front = segment_rear;
    }
    return (Capsule){
        .start = coordination_get_polyline_point(&motion->route, segment_rear),
        .end = coordination_get_polyline_point(&motion->route, segment_front),
        .radius = radius,
    };
}


// `coordination_get_polyline_direction` returns the route direction at route `distance`, or a
// zero vector where the route has no length.
V2 coordination_get_polyline_direction(const Polyline *route, float distance) {
    V2 behind = coordination_get_polyline_point(route, distance - DIRECTION_SPAN_METERS);
    V2 ahead = coordination_get_polyline_point(route, distance + DIRECTION_SPAN_METERS);
    return get_direction(sub(ahead, behind), LENGTH_SQUARED_EPSILON, v2(0, 0));
}


// `coordination_get_front_direction` returns the route direction at the formation front after
// `travel` meters, or a zero vector where the route has no length.
V2 coordination_get_front_direction(const PredictedMotion *motion, float travel) {
    float front = motion->front_start + travel;
    return coordination_get_polyline_direction(&motion->route, front);
}


// `coordination_get_travel_after` returns how far the formation drives in `seconds` from now: at
// the hold speed until the yield ends, then at the predicted speed. Past the route end, the
// travel keeps growing, and `coordination_predict_capsule` then sees the formation as arrived.
float coordination_get_travel_after(const PredictedMotion *motion, float seconds) {
    float held_seconds = fminf(seconds, motion->hold_seconds);
    float free_seconds = seconds - held_seconds;
    return motion->hold_speed * held_seconds + motion->speed * free_seconds;
}


// `get_speed_after` returns the predicted formation speed at `seconds` from now.
static float get_speed_after(const PredictedMotion *motion, float seconds) {
    return seconds < motion->hold_seconds ? motion->hold_speed : motion->speed;
}


// `coordination_predict_capsule` writes the formation capsule after `seconds` of driving, first
// at the hold speed of a yielding squad. It returns false when the formation has already reached
// its route end by then.
bool coordination_predict_capsule(const PredictedMotion *motion, float seconds, Capsule *capsule) {
    float travel = coordination_get_travel_after(motion, seconds);
    if (travel > motion->remaining_meters)
        return false;
    *capsule = get_formation_capsule(motion, travel);
    return true;
}


// `do_segments_cross` returns true when the segments intersect properly: the ends of each
// segment lie strictly on opposite sides of the other segment. Touching ends do not count.
static bool do_segments_cross(V2 a_start, V2 a_end, V2 b_start, V2 b_end) {
    V2 a = sub(a_end, a_start);        // first segment vector
    V2 b = sub(b_end, b_start);        // second segment vector
    float b_start_side = det2(a, sub(b_start, a_start));
    float b_end_side = det2(a, sub(b_end, a_start));
    float a_start_side = det2(b, sub(a_start, b_start));
    float a_end_side = det2(b, sub(a_end, b_start));
    return b_start_side * b_end_side < 0 && a_start_side * a_end_side < 0;
}


// `coordination_get_closest_segment_point` projects `point` on the line through the segment, and
// clamps the projection to the segment ends.
V2 coordination_get_closest_segment_point(V2 point, V2 segment_start, V2 segment_end) {
    V2 segment = sub(segment_end, segment_start);
    float l_squared = length_squared(segment);        // squared segment length

    // A segment of zero length has a single point; the projection would divide by 0.
    if (l_squared <= 0)
        return segment_start;
    V2 to_point = sub(point, segment_start);
    float t = clamp_float(dot(to_point, segment) / l_squared, 0, 1);        // segment fraction
    return add(segment_start, mul(segment, t));
}


// `coordination_measure_point_segment_distance` returns the distance from `point` to the segment
// from `a` to `b`.
float coordination_measure_point_segment_distance(V2 point, V2 a, V2 b) {
    V2 closest = coordination_get_closest_segment_point(point, a, b);
    return len(sub(point, closest));
}


// `coordination_do_capsules_meet` returns true when the capsules come closer than `GAP_METERS`.
bool coordination_do_capsules_meet(const Capsule *first, const Capsule *second) {
    // Two segments that do not cross are closest at one of the four segment ends.
    if (do_segments_cross(first->start, first->end, second->start, second->end))
        return true;

    // `d` is the distance between the two capsule segments.
    float d =
        coordination_measure_point_segment_distance(first->start, second->start, second->end);
    d = fminf(d,
              coordination_measure_point_segment_distance(first->end, second->start, second->end));
    d = fminf(
        d, coordination_measure_point_segment_distance(second->start, first->start, first->end));
    d = fminf(d,
              coordination_measure_point_segment_distance(second->end, first->start, first->end));
    return d < first->radius + second->radius + GAP_METERS;
}


// `does_capsule_meet_parking` returns true when the capsule comes closer than `GAP_METERS` to
// a member of `parking_squad` standing on its parking position.
static bool does_capsule_meet_parking(const Capsule *capsule, const Squad *parking_squad) {
    int end_index = parking_squad->first_unit_index + parking_squad->unit_count;
    for (int unit_index = parking_squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *member = &sim_units[unit_index];
        float distance = coordination_measure_point_segment_distance(member->parking_position,
                                                                     capsule->start, capsule->end);
        if (distance < capsule->radius + member->unit_type->radius + GAP_METERS)
            return true;
    }
    return false;
}


// `coordination_do_motions_meet` returns true when both formations, driving on without waiting,
// would meet before either one reaches its route end.
bool coordination_do_motions_meet(const PredictedMotion *first, const PredictedMotion *second) {
    // `t` is the time from now.
    for (int step_index = 0; step_index <= PREDICTION_STEP_COUNT; step_index++) {
        float t = (float)step_index * STEP_SECONDS;
        Capsule first_capsule;
        Capsule second_capsule;
        if (!coordination_predict_capsule(first, t, &first_capsule))
            return false;
        if (!coordination_predict_capsule(second, t, &second_capsule))
            return false;
        if (coordination_do_capsules_meet(&first_capsule, &second_capsule))
            return true;
    }
    return false;
}


// `coordination_get_squad_polyline` views the current squad route as a polyline, without copying
// it.
Polyline coordination_get_squad_polyline(const Squad *squad) {
    return (Polyline){
        .points = squad->route,
        .distances = squad->route_distance,
        .count = squad->route_count,
    };
}


// `coordination_get_trial_polyline` views a trial route as a polyline, without copying it.
Polyline coordination_get_trial_polyline(const TrialRoute *route) {
    return (Polyline){
        .points = route->points,
        .distances = route->distances,
        .count = route->count,
    };
}


// `coordination_predict_squad_motion` predicts that `squad` drives on along its route at its
// yield speed cap until its yield ends, then at the top speed of its slowest member. The capsule
// is lengthened at both ends by the travel of a short time margin.
PredictedMotion coordination_predict_squad_motion(const Squad *squad) {
    // The arrival times divide by the predicted speed. The speed floor keeps them finite for a
    // squad with a zero top speed.
    FormationShape shape = coordination_measure_shape(squad);
    float predicted_speed = fmaxf(MIN_PREDICTED_SPEED, shape.squad_top_speed);

    // A yielding squad keeps its yield speed cap until its predicted wait ends (see the file
    // overview). `coordination_avoid_moving_ahead` clears the cap of the probed squad before it
    // predicts the motion of that squad; otherwise, its own yield would feed back into the wait
    // that sets the cap.
    float hold_seconds = squad->yield_hold_end_seconds - sim_now_seconds;
    bool is_holding = squad->yield_speed_cap < predicted_speed && hold_seconds > 0;
    float capped_speed = fmaxf(0, squad->yield_speed_cap);
    PredictedMotion motion = {
        .hold_speed = is_holding ? capped_speed : predicted_speed,
        .hold_seconds = is_holding ? hold_seconds : 0,
        .route = coordination_get_squad_polyline(squad),
        .rear_start = shape.rear_progress,
        .front_start = squad->anchor_distance + shape.front_meters,
        .remaining_meters = squad->route_length - squad->anchor_distance,
        .half_width = shape.half_width,
        .speed = predicted_speed,
        .lead_meters = predicted_speed * TIME_MARGIN_SECONDS,
        .parking_squad = squad,
    };
    return motion;
}


// `coordination_predict_motion_without_margin` predicts the squad motion without the time
// margin, for the first squad of a meeting. Only the second squad capsule carries the margin;
// otherwise, the margin would count twice.
PredictedMotion coordination_predict_motion_without_margin(const Squad *squad) {
    PredictedMotion motion = coordination_predict_squad_motion(squad);
    motion.lead_meters = 0;
    return motion;
}


// `coordination_predict_route_motion` predicts the motion of `squad` along a trial route, without
// the time margin. The trial route starts at the front member, and its start is treated as the
// current anchor position. TODO: confirm that this approximation is intended.
PredictedMotion coordination_predict_route_motion(const Squad *squad, const TrialRoute *route) {
    PredictedMotion motion = coordination_predict_motion_without_margin(squad);
    motion.route = coordination_get_trial_polyline(route);
    motion.rear_start -= squad->anchor_distance;
    motion.front_start -= squad->anchor_distance;
    motion.remaining_meters = route->distances[route->count - 1];
    return motion;
}


// `describe_meeting` classifies a predicted meeting by the angle between the two front
// directions: head-on, crossing, or same way. It also stores the offset of the passing squad
// front from the yielding squad front, to the right (for the pass side) and forward.
static void describe_meeting(const PredictedMotion *yielding_squad_motion,
                             const PredictedMotion *passing_squad_motion,
                             float yielding_squad_travel, float seconds,
                             WaitPrediction *prediction) {
    float passing_squad_travel = coordination_get_travel_after(passing_squad_motion, seconds);
    V2 yielding_squad_direction =
        coordination_get_front_direction(yielding_squad_motion, yielding_squad_travel);
    V2 passing_squad_direction =
        coordination_get_front_direction(passing_squad_motion, passing_squad_travel);
    float cosine = dot(yielding_squad_direction, passing_squad_direction);
    prediction->is_head_on = cosine < HEAD_ON_COSINE;
    prediction->is_crossing = !prediction->is_head_on && cosine < SAME_WAY_COSINE;

    // The offset is measured along and across the yielding squad direction at its front.
    V2 yielding_squad_front = coordination_get_polyline_point(
        &yielding_squad_motion->route, yielding_squad_motion->front_start + yielding_squad_travel);
    V2 passing_squad_front = coordination_get_polyline_point(
        &passing_squad_motion->route, passing_squad_motion->front_start + passing_squad_travel);
    V2 front_offset = sub(passing_squad_front, yielding_squad_front);
    prediction->lateral_meters = dot(front_offset, get_right(yielding_squad_direction));
    prediction->ahead_meters = dot(front_offset, yielding_squad_direction);
}


// `coordination_predict_wait` steps the yielding formation forward while the passing one drives
// on. The yielding formation waits whenever its next step would meet the passing capsule. The
// prediction ends at the yielding route end, at the horizon, or where the passing squad parks.
WaitPrediction coordination_predict_wait(const PredictedMotion *yielding_squad_motion,
                                         const PredictedMotion *passing_squad_motion) {
    WaitPrediction prediction = {
        .wait_seconds = 0,
        .first_wait_seconds = 0,
        .last_wait_seconds = 0,
        .first_wait_travel = 0,
        .first_wait_length_seconds = 0,
        .is_met_while_waiting = false,
        .is_head_on = false,
        .is_crossing = false,
        .lateral_meters = 0,
        .ahead_meters = 0,
        .is_blocked_by_parking = false,
        .blocked_seconds = 0,
    };
    // `t` is the time from now at the end of each step.
    float travel = 0;
    bool is_first_wait_over = false;
    for (int step_index = 1; step_index <= PREDICTION_STEP_COUNT; step_index++) {
        float t = (float)step_index * STEP_SECONDS;
        if (travel >= yielding_squad_motion->remaining_meters)
            break;

        // The formation stops at its route end. Without the limit, the last step would place
        // the yielding capsule beyond its parking positions.
        float step_speed = get_speed_after(yielding_squad_motion, t - STEP_SECONDS);
        float step_end_travel = travel + step_speed * STEP_SECONDS;
        float next_travel = fminf(step_end_travel, yielding_squad_motion->remaining_meters);
        Capsule yielding_squad_capsule = get_formation_capsule(yielding_squad_motion, next_travel);

        // Once the passing squad has reached its route end, its members stand on their parking
        // positions, and waiting would not clear the way.
        Capsule passing_squad_capsule;
        bool is_passing_squad_moving =
            coordination_predict_capsule(passing_squad_motion, t, &passing_squad_capsule);
        bool is_blocked = !is_passing_squad_moving &&
                          does_capsule_meet_parking(&yielding_squad_capsule,
                                                    passing_squad_motion->parking_squad);
        bool is_met =
            is_passing_squad_moving &&
            coordination_do_capsules_meet(&yielding_squad_capsule, &passing_squad_capsule);
        if (is_blocked) {
            prediction.blocked_seconds = t;
            prediction.is_blocked_by_parking = true;
            break;
        }
        if (!is_met) {
            travel = next_travel;
            is_first_wait_over = prediction.wait_seconds > 0;
            continue;
        }

        // Wait for one step; the first wait also records the meeting geometry.
        if (prediction.wait_seconds == 0) {
            prediction.first_wait_seconds = t;
            prediction.first_wait_travel = travel;
            describe_meeting(yielding_squad_motion, passing_squad_motion, travel, t, &prediction);
        }
        if (!is_first_wait_over)
            prediction.first_wait_length_seconds += STEP_SECONDS;
        prediction.last_wait_seconds = t;
        prediction.wait_seconds += STEP_SECONDS;

        // The passing squad could still run into the waiting formation.
        Capsule waiting_capsule = get_formation_capsule(yielding_squad_motion, travel);
        if (coordination_do_capsules_meet(&waiting_capsule, &passing_squad_capsule))
            prediction.is_met_while_waiting = true;
    }
    return prediction;
}
