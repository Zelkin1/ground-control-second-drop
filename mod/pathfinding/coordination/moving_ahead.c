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
// Reroutes stamp blocking discs on the grid ("stamps") that the route search must avoid: along
// the corridor that the avoided squad will drive through, or beside the route of the rerouting
// squad to push that route aside. A trial search checks first that the new route would help,
// then the real reroute starts.
//
// A faster squad that follows a slower one on the same way passes it on the side, and the
// slower squad does not slow down for it.

#include "sim.h"
#include "formation.h"
#include "motion_prediction.h"

#define MIN_WAIT_SECONDS 2.0f               // shortest predicted wait that justifies a reroute
#define MIN_YIELD_WAIT_SECONDS 0.5f         // shortest predicted wait that starts a yield
#define MIN_GAIN_SECONDS 1.0f               // smallest arrival gain that justifies a reroute
#define TRIAL_ROUTE_COUNT 2                 // trial routes of the first and second squad
#define FIRST_SQUAD_TRIAL_INDEX 0           // `trial_routes` entry of the first squad
#define SECOND_SQUAD_TRIAL_INDEX 1          // `trial_routes` entry of the second squad
#define CORRIDOR_MARGIN_SECONDS 2.0f        // corridor time added before and after the wait
#define CORRIDOR_MARGIN_METERS 1.0f         // corridor stamp radius added to the half width
#define STAMP_STEP_FRACTION 0.5f            // smallest stamp spacing, per stamp radius
#define TRIAL_SEARCH_BUDGET 500             // search budget of a trial route search
#define TRIAL_SEARCH_TOLERANCE_METERS 0.0f  // trial routes must reach the destination
#define DEVIATION_STEP_METERS 4.0f          // sample spacing on trial routes
#define DEVIATION_MARGIN_CELLS 3.0f         // allowed route deviation beyond the needed gap
#define MAX_TRIAL_SEARCHES 2                // trial searches per reroute attempt
#define PASS_SIDE_ATTEMPTS 2                // pair trials per passing side
#define PARKING_LOOK_SECONDS 16.0f          // nearer parking blocks trigger a reroute
#define WAIT_LOOK_SECONDS 10.0f             // later waits are ignored until they get nearer
#define EARLY_SIDE_STAMP_RADII 3.0f         // early side stamps start this many radii ahead
#define LATE_YIELD_SPEED_FRACTION 0.5f      // late crossing yields cap below this speed share
#define YIELD_HOLD_SECONDS 2.0f             // a yield counts this long after it ends
#define CLOSE_PASS_CELLS 0.5f               // side stamp shrink toward the old route
#define CLOSE_PASS_SET_UP_CELLS 0.5f        // the same for the set-up stamp radius
#define CLOSE_PASS_MIN_RADIUS_CELLS 2.0f    // smallest side stamp radius after the shrink
#define CLOSE_PASS_MARGIN_METERS 4.0f       // added to the missing sideways gap
#define PASS_RETRY_SECONDS 2.0f             // pass trial interval while following
#define PASS_LANE_STEP_METERS 2.0f          // lane check spacing, as in lanes.c
#define MAX_PASS_SECONDS 10.0f              // longest pass, from the route change until clear

// Stamps available to each trial search; the stamp array is split evenly between them.
#define CORRIDOR_STAMPS (MAX_MOVE_AHEAD_STAMPS / MAX_TRIAL_SEARCHES)

// Trial routes of the first and second squad in a pair reroute. Single reroutes and passes use
// only the first entry.
static TrialRoute trial_routes[TRIAL_ROUTE_COUNT];

// Per squad: whether its last checked trial route kept to the wrong side of the squad it
// reroutes around.
static bool is_route_on_wrong_side[MAX_SQUADS];

typedef enum {
    TRIAL_REJECTED,
    TRIAL_TAKEN,
    TRIAL_SEARCHED_AGAIN,        // another squad was met; search again with stamps
} TrialResult;


// `can_wait_usefully` returns true when the predicted waits avoid the meeting, without the
// passing squad reaching the waiting formation.
static bool can_wait_usefully(const WaitPrediction *prediction) {
    return prediction->wait_seconds > 0 && !prediction->is_met_while_waiting;
}


// `get_yield_wait_seconds` returns the predicted waiting time of a squad that yields, or
// `LARGE_VALUE` when yielding would not help.
static float get_yield_wait_seconds(const WaitPrediction *prediction) {
    if (!can_wait_usefully(prediction))
        return LARGE_VALUE;
    return prediction->wait_seconds;
}


// `is_giving_way_to` returns true while `yielding_squad` yields to `passing_squad`, and for a
// short time after. A squad that ignores coordination gives way to nobody.
static bool is_giving_way_to(const Squad *yielding_squad, const Squad *passing_squad) {
    // The yielding squad's predicted wait can drop below one step for a few ticks. Without the
    // hold time, the yield would then swap between the two squads every second or so, and both
    // would slow down. `last_yield_seconds` is reset at each new order.
    float yield_age_seconds =
        sim_now_seconds - yielding_squad->last_yield_seconds[passing_squad->squad_index];
    bool is_yielding = yielding_squad->yield_to_index == passing_squad->squad_index;
    bool has_yielded_lately = yield_age_seconds < YIELD_HOLD_SECONDS;
    bool is_ignoring = yielding_squad->ignore_coordination_seconds > 0;
    return !is_ignoring && (is_yielding || has_yielded_lately);
}


// `find_front_member` returns the member closest to the squad destination.
static const Unit *find_front_member(const Squad *squad) {
    const Unit *front = &sim_units[squad->first_unit_index];
    float best_squared = length_squared(sub(front->position, squad->destination));
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *member = &sim_units[unit_index];
        float d_squared = length_squared(sub(member->position, squad->destination));
        if (d_squared < best_squared) {
            front = member;
            best_squared = d_squared;
        }
    }
    return front;
}


// `get_corridor_range` returns the route distances on the route of `avoided_squad` that its
// formation covers during the predicted waits. A time margin widens the range on both sides.
// `add_side_stamp_row()` passes the rerouting squad instead.
static void get_corridor_range(const Squad *avoided_squad,
                               const PredictedMotion *avoided_squad_motion,
                               const WaitPrediction *prediction, float *from_distance,
                               float *to_distance) {
    float start_seconds = fmaxf(0, prediction->first_wait_seconds - CORRIDOR_MARGIN_SECONDS);
    float end_seconds = prediction->last_wait_seconds + CORRIDOR_MARGIN_SECONDS;
    float rear = avoided_squad_motion->rear_start +
                 coordination_get_travel_after(avoided_squad_motion, start_seconds);
    float front = avoided_squad_motion->front_start +
                  coordination_get_travel_after(avoided_squad_motion, end_seconds);
    *from_distance = clamp_float(rear, 0, avoided_squad->route_length);
    *to_distance = clamp_float(front, *from_distance, avoided_squad->route_length);
}


// `add_stamps` adds up to `CORRIDOR_STAMPS` stamps for `rerouting_squad` along the route of
// `avoided_squad`, between the two route distances and `side_offset` to the right of it.
// `radius` applies to route searches and `set_up_radius` to the formation set-up.
static void add_stamps(Squad *rerouting_squad, const Squad *avoided_squad, float from_distance,
                       float to_distance, float side_offset, float radius, float set_up_radius) {
    // The stamps are at least half a radius apart (TODO: confirm the reason). A longer range
    // spreads them wider; otherwise, they would run out before its end.
    float span = to_distance - from_distance;
    int stamp_gap_count = CORRIDOR_STAMPS - 1;
    float min_step = span / (float)stamp_gap_count;
    float step = fmaxf(STAMP_STEP_FRACTION * radius, min_step);
    int end_count = rerouting_squad->move_ahead_stamp_count + CORRIDOR_STAMPS;
    float d = from_distance;        // route distance of the next stamp
    while (rerouting_squad->move_ahead_stamp_count < end_count) {
        V2 direction;
        V2 point = route_get_point(avoided_squad, fminf(d, to_distance), &direction);
        V2 offset = mul(get_right(direction), side_offset);
        int disc_index = rerouting_squad->move_ahead_stamp_count;
        rerouting_squad->move_ahead_stamp_centers[disc_index] = add(point, offset);
        rerouting_squad->move_ahead_stamp_radii[disc_index] = radius;
        rerouting_squad->move_ahead_set_up_stamp_radii[disc_index] = set_up_radius;
        rerouting_squad->move_ahead_stamp_count++;
        if (d >= to_distance)
            break;
        d += step;
    }
}


// `add_corridor_stamps` blocks the stretch of the `avoided_squad` route that its formation
// covers around the predicted waits. A route search then has to find a way around it.
static void add_corridor_stamps(Squad *rerouting_squad, const Squad *avoided_squad,
                                const PredictedMotion *avoided_squad_motion,
                                const WaitPrediction *prediction) {
    float from_distance;
    float to_distance;
    get_corridor_range(avoided_squad, avoided_squad_motion, prediction, &from_distance,
                       &to_distance);
    float radius = avoided_squad_motion->half_width + CORRIDOR_MARGIN_METERS;
    add_stamps(rerouting_squad, avoided_squad, from_distance, to_distance, 0, radius, radius);
}


// `search_trial_route` searches a route from the front member to the destination, with the
// current stamps in place. It returns false when the search finds no route within its budget.
static bool search_trial_route(const Squad *squad, TrialRoute *route) {
    // One route point is kept free for the front member position.
    const Unit *front = find_front_member(squad);
    GcRequest search;
    bool is_found = mover_search_path(front, squad->destination, TRIAL_SEARCH_TOLERANCE_METERS,
                                      TRIAL_SEARCH_BUDGET, &search);
    int point_count = 0;
    if (is_found)
        point_count = gc_get_path(&search, sim_path_points, MAX_WAYPOINTS - 1);
    gc_free_request(&search);
    if (point_count == 0)
        return false;

    route->points[0] = front->position;
    route->distances[0] = 0;
    for (int point_index = 1; point_index <= point_count; point_index++) {
        route->points[point_index] = sim_get_pair_point(sim_path_points, point_index - 1);
        V2 previous = route->points[point_index - 1];
        float segment_length = len(sub(route->points[point_index], previous));
        route->distances[point_index] = route->distances[point_index - 1] + segment_length;
    }
    route->count = point_count + 1;
    return true;
}


// `can_either_wait` returns true when the meeting could be solved by waiting: either the first
// squad waits for the second, or the second waits for the first. The time margin then moves to
// the squad that does not wait.
static bool can_either_wait(const PredictedMotion *first_squad_motion,
                            const PredictedMotion *second_squad_motion) {
    WaitPrediction first_squad_prediction =
        coordination_predict_wait(first_squad_motion, second_squad_motion);
    PredictedMotion second_squad_without_margin = *second_squad_motion;
    second_squad_without_margin.lead_meters = 0;
    PredictedMotion first_squad_with_lead = *first_squad_motion;
    first_squad_with_lead.lead_meters = first_squad_motion->speed * TIME_MARGIN_SECONDS;
    WaitPrediction second_squad_prediction =
        coordination_predict_wait(&second_squad_without_margin, &first_squad_with_lead);
    return !first_squad_prediction.is_met_while_waiting ||
           !second_squad_prediction.is_met_while_waiting;
}


// `find_squad_to_avoid` returns the index of the first moving squad that the predicted motion
// of `rerouting_squad` would meet, or `NO_SQUAD`. With `is_searched_again`, it also stamps the
// corridor of that squad for the next trial search. The `skipped_index` squad is not checked.
static int find_squad_to_avoid(Squad *rerouting_squad,
                               const PredictedMotion *rerouting_squad_motion, int skipped_index,
                               bool is_waiting_allowed, bool is_searched_again) {
    for (int avoided_squad_index = 0; avoided_squad_index < sim_squad_count;
         avoided_squad_index++) {
        const Squad *avoided_squad = &sim_squads[avoided_squad_index];
        bool is_avoided_squad_moving =
            avoided_squad != rerouting_squad && avoided_squad->state == SQUAD_MOVING;
        bool is_avoided_squad_checked = is_avoided_squad_moving && !avoided_squad->is_settled;
        is_avoided_squad_checked =
            is_avoided_squad_checked && avoided_squad_index != skipped_index;
        if (!is_avoided_squad_checked ||
            !sim_are_squads_coordinated(rerouting_squad, avoided_squad))
            continue;
        PredictedMotion avoided_squad_motion = coordination_predict_squad_motion(avoided_squad);
        if (!coordination_do_motions_meet(rerouting_squad_motion, &avoided_squad_motion))
            continue;

        // With `is_waiting_allowed` (pair checks), meetings that waiting can solve do not
        // count. Head-on meetings do not count either, since a later pair trial with that squad
        // handles them; otherwise, the retry around its corridor could push the pair route to
        // the wrong side and reject the whole pair. Crossing meetings still count, as accepting
        // them gave no gain.
        if (is_waiting_allowed && can_either_wait(rerouting_squad_motion, &avoided_squad_motion))
            continue;
        WaitPrediction prediction =
            coordination_predict_wait(rerouting_squad_motion, &avoided_squad_motion);
        if (is_waiting_allowed && prediction.is_head_on)
            continue;
        if (is_searched_again)
            add_corridor_stamps(rerouting_squad, avoided_squad, &avoided_squad_motion,
                                &prediction);
        return avoided_squad_index;
    }
    return NO_SQUAD;
}


// `measure_polyline_offset` returns the distance from `point` to the nearest segment of
// `route`. The sign is positive when the point lies to the right of that segment, as given by
// `get_right()`, and negative on its left.
static float measure_polyline_offset(V2 point, const Polyline *route) {
    float d_min = LARGE_VALUE;        // distance to the nearest segment so far
    float side = 1;
    for (int point_index = 1; point_index < route->count; point_index++) {
        V2 a = route->points[point_index - 1];
        V2 b = route->points[point_index];
        // `d` is the distance to this segment.
        float d = coordination_measure_point_segment_distance(point, a, b);
        if (d >= d_min)
            continue;
        d_min = d;

        // A positive cross product puts the point on the left of the segment.
        side = det2(sub(b, a), sub(point, a)) > 0 ? -1 : 1;
    }
    return side * d_min;
}


// `get_needed_gap` returns the sideways distance between two formation centers when they
// pass each other with `GAP_METERS` to spare.
static float get_needed_gap(const PredictedMotion *first_squad_motion,
                            const PredictedMotion *second_squad_motion) {
    return first_squad_motion->half_width + second_squad_motion->half_width + GAP_METERS;
}


// `is_route_close` returns true when the trial route stays near the current route, and keeps
// to the passing side. The allowed deviation is the needed gap plus a few cells. It writes to
// `is_wrong_side` whether the route passed on the wrong side; a `pass_side` of 0 accepts both.
static bool is_route_close(const Squad *rerouting_squad, const TrialRoute *route,
                           const PredictedMotion *rerouting_squad_motion,
                           const PredictedMotion *avoided_squad_motion, float pass_side,
                           bool *is_wrong_side) {
    Polyline current = coordination_get_squad_polyline(rerouting_squad);
    Polyline trial = coordination_get_trial_polyline(route);
    float needed_gap = get_needed_gap(rerouting_squad_motion, avoided_squad_motion);
    float max_deviation = needed_gap + DEVIATION_MARGIN_CELLS * GC_CELL_METERS;
    // The trial route side is that of its farthest sample from the current route.
    float length = route->distances[route->count - 1];
    float farthest_offset = 0;
    int last_sample_index = (int)floorf(length / DEVIATION_STEP_METERS);
    for (int sample_index = 0; sample_index <= last_sample_index; sample_index++) {
        float d = (float)sample_index * DEVIATION_STEP_METERS;        // d: trial route distance
        V2 point = coordination_get_polyline_point(&trial, d);
        float offset = measure_polyline_offset(point, &current);
        if (fabsf(offset) > fabsf(farthest_offset))
            farthest_offset = offset;
    }
    *is_wrong_side = farthest_offset * pass_side < 0;
    return fabsf(farthest_offset) <= max_deviation && !*is_wrong_side;
}


// `predict_arrival_seconds` returns the time when the formation reaches its route end,
// driving without waits.
static float predict_arrival_seconds(const PredictedMotion *motion) {
    return sim_now_seconds + motion->remaining_meters / motion->speed;
}


// `get_arrival_gain_seconds` returns how much earlier the squad would arrive on the trial
// route than on the current route with its predicted waits.
static float get_arrival_gain_seconds(const Squad *squad, const PredictedMotion *motion) {
    return squad->old_route_arrival_seconds - predict_arrival_seconds(motion);
}


// `is_route_earlier` returns true when the trial route arrives at least `MIN_GAIN_SECONDS`
// earlier than the current route with its predicted waits.
static bool is_route_earlier(const Squad *squad, const PredictedMotion *motion) {
    float latest_seconds = squad->old_route_arrival_seconds - MIN_GAIN_SECONDS;
    return predict_arrival_seconds(motion) <= latest_seconds;
}


// `begin_trial` stores the arrival time on the current route, including the predicted waits,
// and switches the squad to a move-ahead reroute with no stamps yet. It returns the previous
// rerouting state, and `end_rejected_trial()` restores that state.
static bool begin_trial(Squad *squad, const PredictedMotion *motion, float wait_seconds) {
    squad->old_route_arrival_seconds = predict_arrival_seconds(motion) + wait_seconds;
    bool was_rerouting = squad->is_rerouting;
    squad->is_rerouting = true;
    squad->is_move_ahead_reroute = true;
    squad->move_ahead_stamp_count = 0;
    return was_rerouting;
}


// `end_rejected_trial` restores the rerouting state from before `begin_trial()`, and turns the
// move-ahead stamps off.
static void end_rejected_trial(Squad *squad, bool was_rerouting) {
    squad->is_rerouting = was_rerouting;
    squad->is_move_ahead_reroute = false;
}


// `check_single_route` searches a trial route for `rerouting_squad` alone. It takes the route
// when it stays close, arrives earlier, and meets no other moving squad.
static TrialResult check_single_route(Squad *rerouting_squad,
                                      const PredictedMotion *rerouting_squad_motion,
                                      const PredictedMotion *avoided_squad_motion, float pass_side,
                                      bool is_searched_again) {
    TrialRoute *route = &trial_routes[FIRST_SQUAD_TRIAL_INDEX];
    bool *is_wrong_side = &is_route_on_wrong_side[rerouting_squad->squad_index];
    bool is_usable = search_trial_route(rerouting_squad, route);
    is_usable = is_usable && is_route_close(rerouting_squad, route, rerouting_squad_motion,
                                            avoided_squad_motion, pass_side, is_wrong_side);
    if (!is_usable)
        return TRIAL_REJECTED;
    PredictedMotion route_motion = coordination_predict_route_motion(rerouting_squad, route);
    if (!is_route_earlier(rerouting_squad, &route_motion))
        return TRIAL_REJECTED;

    // A single reroute must avoid every other squad, even where waiting could help.
    if (find_squad_to_avoid(rerouting_squad, &route_motion, NO_SQUAD, false, is_searched_again) ==
        NO_SQUAD)
        return TRIAL_TAKEN;
    return is_searched_again ? TRIAL_SEARCHED_AGAIN : TRIAL_REJECTED;
}


// `check_pair_routes` searches trial routes for both squads of a head-on pair. It takes them
// when both stay close and on the passing side, the two routes no longer meet, and the sum of
// both arrival gains is large enough. Neither motion carries the time margin.
static TrialResult check_pair_routes(Squad *first_squad, Squad *second_squad,
                                     const PredictedMotion *first_squad_motion,
                                     const PredictedMotion *second_squad_motion, float pass_side,
                                     bool is_searched_again) {
    TrialRoute *first_squad_route = &trial_routes[FIRST_SQUAD_TRIAL_INDEX];
    TrialRoute *second_squad_route = &trial_routes[SECOND_SQUAD_TRIAL_INDEX];
    bool *is_first_squad_wrong_side = &is_route_on_wrong_side[first_squad->squad_index];
    bool *is_second_squad_wrong_side = &is_route_on_wrong_side[second_squad->squad_index];
    bool is_usable = search_trial_route(first_squad, first_squad_route);
    is_usable = is_usable && search_trial_route(second_squad, second_squad_route);
    is_usable =
        is_usable && is_route_close(first_squad, first_squad_route, first_squad_motion,
                                    second_squad_motion, pass_side, is_first_squad_wrong_side);
    is_usable =
        is_usable && is_route_close(second_squad, second_squad_route, second_squad_motion,
                                    first_squad_motion, pass_side, is_second_squad_wrong_side);
    if (!is_usable)
        return TRIAL_REJECTED;

    PredictedMotion first_squad_route_motion =
        coordination_predict_route_motion(first_squad, first_squad_route);
    PredictedMotion second_squad_route_motion =
        coordination_predict_route_motion(second_squad, second_squad_route);
    float gain = get_arrival_gain_seconds(first_squad, &first_squad_route_motion);
    gain += get_arrival_gain_seconds(second_squad, &second_squad_route_motion);
    if (gain < MIN_GAIN_SECONDS ||
        coordination_do_motions_meet(&first_squad_route_motion, &second_squad_route_motion))
        return TRIAL_REJECTED;

    // Meetings with third squads that waiting can solve are accepted here, unlike in
    // `check_single_route()`. TODO: confirm the reason.
    bool is_waiting_allowed = true;
    int first_squad_avoided_index =
        find_squad_to_avoid(first_squad, &first_squad_route_motion, second_squad->squad_index,
                            is_waiting_allowed, is_searched_again);
    int second_squad_avoided_index =
        find_squad_to_avoid(second_squad, &second_squad_route_motion, first_squad->squad_index,
                            is_waiting_allowed, is_searched_again);
    if (first_squad_avoided_index == NO_SQUAD && second_squad_avoided_index == NO_SQUAD)
        return TRIAL_TAKEN;
    return is_searched_again ? TRIAL_SEARCHED_AGAIN : TRIAL_REJECTED;
}


// `run_trial_searches` runs trial searches until a route is taken or rejected. A search that
// meets another squad adds stamps for it and searches again, up to `MAX_TRIAL_SEARCHES`
// searches. `second_squad` is NULL for a single reroute, where `first_squad` reroutes alone.
static bool run_trial_searches(Squad *first_squad, Squad *second_squad,
                               const PredictedMotion *first_squad_motion,
                               const PredictedMotion *second_squad_motion, float pass_side) {
    TrialResult result = TRIAL_SEARCHED_AGAIN;
    for (int search_index = 0; result == TRIAL_SEARCHED_AGAIN; search_index++) {
        bool is_again = search_index + 1 < MAX_TRIAL_SEARCHES;
        if (second_squad)
            result = check_pair_routes(first_squad, second_squad, first_squad_motion,
                                       second_squad_motion, pass_side, is_again);
        else
            result = check_single_route(first_squad, first_squad_motion, second_squad_motion,
                                        pass_side, is_again);
    }
    return result == TRIAL_TAKEN;
}


// `get_pass_side` returns the side where a squad passes the squad it would wait for: 1 for
// the right, as given by `get_right()`, and -1 for the left. It passes on the side away from the
// front of that squad.
static float get_pass_side(const WaitPrediction *prediction) {
    return prediction->lateral_meters > 0 ? -1 : 1;
}


// `get_pass_shift` returns how far a route moves sideways to pass: by the missing part of the
// needed gap, plus a margin, and at most by the whole gap.
static float get_pass_shift(float needed_gap, float lateral_meters) {
    float shift = needed_gap - fabsf(lateral_meters) + CLOSE_PASS_MARGIN_METERS;
    return clamp_float(shift, 0, needed_gap);
}


// `add_side_stamp_row` stamps a row of discs `side_offset` to the right of the squad route,
// along the stretch that its formation covers during the predicted waits, plus the time margin.
// The row ends short of the destination.
static void add_side_stamp_row(Squad *squad, const PredictedMotion *motion,
                               const WaitPrediction *prediction, float side_offset, float radius,
                               float set_up_radius, bool is_early_start) {
    // The row starts at least one radius ahead of the front; otherwise, discs could cover the
    // formation itself. An early start begins the row at a fixed distance ahead of the front.
    float from_distance;
    float to_distance;
    get_corridor_range(squad, motion, prediction, &from_distance, &to_distance);
    from_distance = fmaxf(from_distance, motion->front_start + radius);
    if (is_early_start)
        from_distance = motion->front_start + EARLY_SIDE_STAMP_RADII * radius;

    // A disc that covered or touched the destination would leave the route search only a way
    // around the row end, past the destination and back. The last disc center therefore keeps
    // `clearance` from the destination, sqrt(clearance^2 - side_offset^2) back along the route,
    // and the row ends one more disc radius earlier as a run-in. With the clearance alone, the
    // route would still turn back sharply at its end. A row more than `clearance` aside keeps
    // its end.
    float clearance = radius + mover_get_corner_gap(find_front_member(squad));
    float along_squared = clearance * clearance - side_offset * side_offset;
    float run_in_meters = radius;
    if (along_squared > 0)
        to_distance =
            fminf(to_distance, squad->route_length - sqrtf(along_squared) - run_in_meters);
    to_distance = fmaxf(to_distance, from_distance);
    add_stamps(squad, squad, from_distance, to_distance, side_offset, radius, set_up_radius);
}


// `add_side_stamps` stamps discs beside the squad route, opposite to the pass side, to push the
// route aside by `shift`. The gap is the corner gap for route searches, and the formation half
// width plus the lane margin for the formation set-up. Across the route:
//
//   disc center     old route      disc edge new route
//        +--------------+--------------+---------+----> toward the pass side
//        |<-- shift --->|<- shift-gap->|<- gap ->|
//        |<----------- radius -------->|
//
static void add_side_stamps(Squad *squad, const PredictedMotion *motion,
                            const WaitPrediction *prediction, float pass_side, float shift,
                            bool is_early_start) {
    float center_offset = shift;
    float radius = 2 * shift - mover_get_corner_gap(find_front_member(squad));
    float set_up_radius = 2 * shift - (motion->half_width + LANE_MARGIN_METERS);

    // The disc edges move half a cell back toward the old route, for a closer pass.
    // The radius stays at least two cells, with the center moved to keep the edges in place.
    // TODO: confirm why small discs are avoided.
    float shrink = CLOSE_PASS_CELLS * GC_CELL_METERS;
    float set_up_shrink = CLOSE_PASS_SET_UP_CELLS * GC_CELL_METERS;
    float edge = radius - center_offset - shrink;
    float set_up_edge = set_up_radius - center_offset - set_up_shrink;
    radius = fmaxf(center_offset + edge, CLOSE_PASS_MIN_RADIUS_CELLS * GC_CELL_METERS);
    center_offset = radius - edge;
    set_up_radius = center_offset + set_up_edge;
    add_side_stamp_row(squad, motion, prediction, -pass_side * center_offset, radius,
                       set_up_radius, is_early_start);
}


// `add_pass_stamps` stamps discs beside the passing squad route, opposite to the pass side,
// along the pass `window`. Unlike in `add_side_stamps`, the disc edge itself lies the needed
// gap away from the current route, toward the pass side. Across the route:
//
//   disc center   current route    disc edge = new route
//        +--------------+--------------+----> toward the pass side
//        |<--- gap ---->|<--- gap ---->|
//        |<---------- radius --------->|
//        |<------ set-up radius --->|<>| half width + lane margin
//
static void add_pass_stamps(Squad *passing_squad, const PredictedMotion *passing_squad_motion,
                            const WaitPrediction *window, float pass_side, float needed_gap) {
    // The search radius keeps no corner gap. The game path search keeps that gap only at route
    // corners, and straight route segments run right along the stamped cells. With the corner
    // gap subtracted, the trial route would lie only the gap minus the corner gap off the
    // current route, and would still meet the passed squad.
    float radius = 2 * needed_gap;

    // The set-up discs end the formation half width plus the lane margin short of the new
    // route; otherwise, the formation lanes would not fit beside them.
    float set_up_radius = radius - (passing_squad_motion->half_width + LANE_MARGIN_METERS);
    add_side_stamp_row(passing_squad, passing_squad_motion, window, -pass_side * needed_gap,
                       radius, set_up_radius, false);
}


// `predict_second_squad_wait` predicts the waits of `second_squad` for `first_squad`, from the
// second squad's view: the margin moves to `first_squad`. It also returns both motions used.
static WaitPrediction predict_second_squad_wait(const Squad *first_squad,
                                                const Squad *second_squad,
                                                PredictedMotion *second_squad_without_margin,
                                                PredictedMotion *first_squad_with_margin) {
    *second_squad_without_margin = coordination_predict_motion_without_margin(second_squad);
    *first_squad_with_margin = coordination_predict_squad_motion(first_squad);
    return coordination_predict_wait(second_squad_without_margin, first_squad_with_margin);
}


// `try_route_around` reroutes `rerouting_squad` alone around `avoided_squad`, and returns true
// when a new route search has started. Head-on, it pushes its route aside by the full pass
// shift. Otherwise, it blocks the corridor that the avoided squad drives through.
static bool try_route_around(Squad *rerouting_squad, const Squad *avoided_squad,
                             const PredictedMotion *rerouting_squad_motion,
                             const PredictedMotion *avoided_squad_motion,
                             const WaitPrediction *prediction) {
    bool was_rerouting =
        begin_trial(rerouting_squad, rerouting_squad_motion, prediction->wait_seconds);

    // A zero pass side accepts trial routes on both sides.
    float pass_side = 0;
    if (prediction->is_head_on) {
        pass_side = get_pass_side(prediction);
        float needed_gap = get_needed_gap(rerouting_squad_motion, avoided_squad_motion);
        float shift = get_pass_shift(needed_gap, prediction->lateral_meters);
        PredictedMotion rerouting_squad_with_margin =
            coordination_predict_squad_motion(rerouting_squad);
        add_side_stamps(rerouting_squad, &rerouting_squad_with_margin, prediction, pass_side,
                        shift, false);
    } else {
        add_corridor_stamps(rerouting_squad, avoided_squad, avoided_squad_motion, prediction);
    }

    // The real route search keeps the stamps of the taken trial route.
    bool is_taken = run_trial_searches(rerouting_squad, NULL, rerouting_squad_motion,
                                       avoided_squad_motion, pass_side);
    if (!is_taken) {
        end_rejected_trial(rerouting_squad, was_rerouting);
        return false;
    }
    sim_start_route_search(rerouting_squad);
    return true;
}


// `try_pair_routes` reroutes both squads of a head-on meeting, each one shifted by half the
// pass shift to the same side of its route. It tries the side away from the second squad front
// first, then the opposite side, and returns true when both route searches have started.
static bool try_pair_routes(Squad *first_squad, Squad *second_squad,
                            const PredictedMotion *first_squad_motion,
                            const PredictedMotion *second_squad_motion,
                            const WaitPrediction *first_squad_prediction) {
    // The pair needs a wait prediction from the second squad's view too.
    PredictedMotion second_squad_without_margin;
    PredictedMotion first_squad_with_margin;
    WaitPrediction second_squad_prediction = predict_second_squad_wait(
        first_squad, second_squad, &second_squad_without_margin, &first_squad_with_margin);
    if (second_squad_prediction.wait_seconds <= 0)
        return false;

    // The smaller sideways offset of the two views decides the shift.
    float needed_gap = get_needed_gap(first_squad_motion, &second_squad_without_margin);
    float lateral = fminf(fabsf(first_squad_prediction->lateral_meters),
                          fabsf(second_squad_prediction.lateral_meters));
    float half_gap = get_pass_shift(needed_gap, lateral) / 2;
    float first_pass_side = get_pass_side(first_squad_prediction);
    bool was_first_squad_rerouting = first_squad->is_rerouting;
    bool was_second_squad_rerouting = second_squad->is_rerouting;

    // On each side, a trial that passes on the wrong side is repeated with side stamps that
    // start earlier for the squad concerned. Each `begin_trial()` clears the old stamps.
    bool is_taken = false;
    for (int side_index = 0; side_index < 2 && !is_taken; side_index++) {
        float pass_side = side_index == 0 ? first_pass_side : -first_pass_side;
        is_route_on_wrong_side[first_squad->squad_index] = false;
        is_route_on_wrong_side[second_squad->squad_index] = false;
        bool is_first_squad_early_start = false;
        bool is_second_squad_early_start = false;
        for (int attempt_index = 0; attempt_index < PASS_SIDE_ATTEMPTS && !is_taken;
             attempt_index++) {
            begin_trial(first_squad, first_squad_motion, first_squad_prediction->wait_seconds);
            begin_trial(second_squad, &second_squad_without_margin,
                        second_squad_prediction.wait_seconds);
            add_side_stamps(first_squad, &first_squad_with_margin, first_squad_prediction,
                            pass_side, half_gap, is_first_squad_early_start);
            add_side_stamps(second_squad, second_squad_motion, &second_squad_prediction, pass_side,
                            half_gap, is_second_squad_early_start);
            is_taken = run_trial_searches(first_squad, second_squad, first_squad_motion,
                                          &second_squad_without_margin, pass_side);

            is_first_squad_early_start = is_route_on_wrong_side[first_squad->squad_index];
            is_second_squad_early_start = is_route_on_wrong_side[second_squad->squad_index];
            if (!is_first_squad_early_start && !is_second_squad_early_start)
                break;
        }
    }
    if (!is_taken) {
        end_rejected_trial(first_squad, was_first_squad_rerouting);
        end_rejected_trial(second_squad, was_second_squad_rerouting);
        return false;
    }

    // Each squad avoids the other only once; see `coordination_avoid_moving_ahead()`.
    first_squad->is_avoiding_moving[second_squad->squad_index] = true;
    second_squad->is_avoiding_moving[first_squad->squad_index] = true;
    sim_start_route_search(first_squad);
    sim_start_route_search(second_squad);
    return true;
}


// `is_same_way_meeting` returns true when `prediction` contains a wait, and the fronts drive the
// same way at the first wait.
static bool is_same_way_meeting(const WaitPrediction *prediction) {
    bool is_other_way = prediction->is_head_on || prediction->is_crossing;
    return prediction->wait_seconds > 0 && !is_other_way;
}


// `is_passing_squad` returns true when a squad may pass a slower squad: a
// same-way meeting where the passing squad has the higher top speed and the passed squad front
// is ahead.
//
//   passing (fast)        passed (slow)
//   (=========)>   ...   (=========)>   ----> both drive this way
//
static bool is_passing_squad(const PredictedMotion *passing_squad_motion,
                             const PredictedMotion *passed_squad_motion,
                             const WaitPrediction *prediction) {
    bool is_faster = passing_squad_motion->speed > passed_squad_motion->speed;
    return is_same_way_meeting(prediction) && is_faster && prediction->ahead_meters > 0;
}


// `is_passed_by` returns true in the mirror case of `is_passing_squad`, for the passed squad:
// the passing squad is faster and behind, and may pass it.
static bool is_passed_by(const PredictedMotion *passed_squad_motion,
                         const PredictedMotion *passing_squad_motion,
                         const WaitPrediction *prediction) {
    bool is_slower = passed_squad_motion->speed < passing_squad_motion->speed;
    return is_same_way_meeting(prediction) && is_slower && prediction->ahead_meters < 0;
}


// `is_side_by_side_start` returns true when the probed squad already drives beside the nearby
// squad. The meeting then goes the same way, its first wait starts at the first prediction
// step, the nearby squad front is farther to the side than the probed squad half width, and the
// probed squad front is past the nearby squad rear.
//
//   nearby  (=========)>
//   probed  (=========)>   ----> both drive this way
//
static bool is_side_by_side_start(const PredictedMotion *probed_squad_motion,
                                  const PredictedMotion *nearby_squad_motion,
                                  const WaitPrediction *prediction) {
    bool is_met_at_start = prediction->first_wait_seconds <= STEP_SECONDS;

    // A squad that follows the nearby squad in the same lane is not beside it and still yields;
    // otherwise, it could bump into the nearby squad from behind.
    bool is_beside = fabsf(prediction->lateral_meters) > probed_squad_motion->half_width;

    // While the squad front has not passed the nearby squad rear, the squad also follows the
    // nearby squad, in its lane or not. The nearby squad length along its route stands in for the
    // forward distance from its rear to its front.
    float nearby_length = nearby_squad_motion->front_start - nearby_squad_motion->rear_start;
    bool is_front_past_rear = prediction->ahead_meters < nearby_length;
    if (!is_front_past_rear)
        is_beside = false;
    return is_same_way_meeting(prediction) && is_met_at_start && is_beside;
}


// `find_pass_window` finds the first and last prediction times when the passing and passed
// squad capsules meet, with the passing squad on its current route without waiting. It returns
// false when the capsules never meet before one of the squads reaches its route end.
//
//   window start:        (== passing ==)(== passed ===)   ---->
//   window end:     (== passed ===)(== passing ==)        ---->
//
static bool find_pass_window(const PredictedMotion *passing_squad_motion,
                             const PredictedMotion *passed_squad_motion, float *start_seconds,
                             float *end_seconds) {
    bool is_met_once = false;
    for (int step_index = 0; step_index <= PREDICTION_STEP_COUNT; step_index++) {
        float t = (float)step_index * STEP_SECONDS;
        Capsule passing_squad_capsule;
        Capsule passed_squad_capsule;
        if (!coordination_predict_capsule(passing_squad_motion, t, &passing_squad_capsule))
            break;
        if (!coordination_predict_capsule(passed_squad_motion, t, &passed_squad_capsule))
            break;
        if (!coordination_do_capsules_meet(&passing_squad_capsule, &passed_squad_capsule))
            continue;
        if (!is_met_once)
            *start_seconds = t;
        *end_seconds = t;
        is_met_once = true;
    }
    return is_met_once;
}


// `does_pass_keep_lanes` returns true when the formation fits without driving in a column at
// every `PASS_LANE_STEP_METERS` along the trial `route`, from the front member up to the pass
// end. With `--smoothdriving` off, the squad never drives in a column.
static bool does_pass_keep_lanes(Squad *squad, const TrialRoute *route, float pass_travel) {
    if (!switches_is_smooth_driving_on)
        return true;
    const Unit *front = find_front_member(squad);
    Polyline trial = coordination_get_trial_polyline(route);
    float end_distance = fminf(pass_travel, route->distances[route->count - 1]);

    // The grid gets the stamps that the set-up of the new route would see: parked squads and,
    // because the trial has marked the squad as rerouting, the move-ahead discs with their
    // set-up radii.
    coordination_stamp_parked(squad, front->position, squad->destination);
    bool is_wide_enough = true;
    int last_sample_index = (int)floorf(end_distance / PASS_LANE_STEP_METERS);
    for (int sample_index = 0; sample_index <= last_sample_index && is_wide_enough;
         sample_index++) {
        float d = (float)sample_index * PASS_LANE_STEP_METERS;
        V2 point = coordination_get_polyline_point(&trial, d);
        V2 forward = coordination_get_polyline_direction(&trial, d);
        is_wide_enough = formation_is_wide_enough(squad, point, forward);
    }
    coordination_unstamp_parked();
    return is_wide_enough;
}


// `try_pass` reroutes `passing_squad` beside the slower passed squad ahead, and returns true
// when the new route search has started. It tries the side away from the passed squad front
// first, then the opposite side. The formation must keep its lanes during the whole pass.
//
//                         o  o  o  o  o  o  o  o  o  o  o      pass stamps
//   current route  --(= passing =)>------(= passed =)>-------------> destination
//                        \__________________________________/      pass route
//
static void measure_along_extent(const Capsule *capsule, V2 forward, float *rear, float *front) {
    float start = dot(capsule->start, forward);
    float end = dot(capsule->end, forward);
    *rear = fminf(start, end) - capsule->radius;
    *front = fmaxf(start, end) + capsule->radius;
}


static bool is_capsule_beside(const Capsule *passing_capsule, const Capsule *passed_capsule,
                              V2 forward) {
    float passing_rear;
    float passing_front;
    float passed_rear;
    float passed_front;
    measure_along_extent(passing_capsule, forward, &passing_rear, &passing_front);
    measure_along_extent(passed_capsule, forward, &passed_rear, &passed_front);
    return passing_front >= passed_rear && passing_rear <= passed_front;
}


// `measure_pass_seconds` returns the predicted time when the passing squad, on the trial
// `route`, is no longer beside the passed squad after it has been beside it. It returns
// `LARGE_VALUE` when that does not happen before a squad arrives or the horizon ends.
static float measure_pass_seconds(const Squad *passing_squad, const TrialRoute *route,
                                  const PredictedMotion *passed_squad_motion) {
    PredictedMotion passing_route_motion = coordination_predict_route_motion(passing_squad, route);
    PredictedMotion passed_without_margin = *passed_squad_motion;
    passed_without_margin.lead_meters = 0;
    bool is_beside_once = false;
    for (int step_index = 0; step_index <= PREDICTION_STEP_COUNT; step_index++) {
        float t = (float)step_index * STEP_SECONDS;
        Capsule passing_capsule;
        Capsule passed_capsule;
        if (!coordination_predict_capsule(&passing_route_motion, t, &passing_capsule))
            break;
        if (!coordination_predict_capsule(&passed_without_margin, t, &passed_capsule))
            break;
        float passed_travel = coordination_get_travel_after(&passed_without_margin, t);
        V2 forward = coordination_get_front_direction(&passed_without_margin, passed_travel);
        bool is_beside = is_capsule_beside(&passing_capsule, &passed_capsule, forward);
        if (!is_beside && is_beside_once)
            return t;
        is_beside_once = is_beside_once || is_beside;
    }
    return LARGE_VALUE;
}


static bool try_pass(Squad *passing_squad, const PredictedMotion *passing_squad_motion,
                     const PredictedMotion *passed_squad_motion,
                     const WaitPrediction *prediction) {
    // The trial time is noted first: a squad without a pass window waits for the next retry too.
    passing_squad->last_pass_trial_seconds = sim_now_seconds;
    WaitPrediction window = *prediction;
    if (!find_pass_window(passing_squad_motion, passed_squad_motion, &window.first_wait_seconds,
                          &window.last_wait_seconds))
        return false;

    // The pass ends with the pass window plus the corridor margin. The last disc covers the
    // route up to about twice the shift beyond the pass end; a pass that ended nearer the route
    // end would cover the destination, and the trial search would find no route.
    float shift = get_needed_gap(passing_squad_motion, passed_squad_motion);
    float pass_end_seconds = window.last_wait_seconds + CORRIDOR_MARGIN_SECONDS;
    float pass_travel = coordination_get_travel_after(passing_squad_motion, pass_end_seconds);
    float pass_end = passing_squad_motion->front_start + pass_travel;
    if (pass_end + 2 * shift > passing_squad->route_length)
        return false;

    // Each `begin_trial()` clears the stamps of the side tried before.
    float first_pass_side = get_pass_side(prediction);
    bool was_rerouting = passing_squad->is_rerouting;
    for (int side_index = 0; side_index < 2; side_index++) {
        float pass_side = side_index == 0 ? first_pass_side : -first_pass_side;
        begin_trial(passing_squad, passing_squad_motion, prediction->wait_seconds);
        add_pass_stamps(passing_squad, passing_squad_motion, &window, pass_side, shift);
        bool is_taken = run_trial_searches(passing_squad, NULL, passing_squad_motion,
                                           passed_squad_motion, pass_side);
        const TrialRoute *route = &trial_routes[FIRST_SQUAD_TRIAL_INDEX];
        is_taken = is_taken && does_pass_keep_lanes(passing_squad, route, pass_travel);
        float pass_seconds = LARGE_VALUE;
        if (is_taken)
            pass_seconds = measure_pass_seconds(passing_squad, route, passed_squad_motion);
        if (is_taken && pass_seconds < MAX_PASS_SECONDS) {
            sim_start_route_search(passing_squad);
            return true;
        }
    }
    end_rejected_trial(passing_squad, was_rerouting);
    return false;
}


// `is_squad_behind` returns whether the nearby squad front is now behind the probed squad rear,
// along the probed squad front direction.
static bool is_squad_behind(const PredictedMotion *probed_squad_motion,
                            const PredictedMotion *nearby_squad_motion) {
    V2 probed_rear = coordination_get_polyline_point(&probed_squad_motion->route,
                                                     probed_squad_motion->rear_start);
    V2 nearby_front = coordination_get_polyline_point(&nearby_squad_motion->route,
                                                      nearby_squad_motion->front_start);
    V2 probed_direction = coordination_get_front_direction(probed_squad_motion, 0);
    return dot(sub(nearby_front, probed_rear), probed_direction) < 0;
}


// `reroute_around_parking` starts a route search that avoids the parking positions of
// `parked_squad`. The stamping then blocks them as if that squad had already parked.
static void reroute_around_parking(Squad *rerouting_squad, const Squad *parked_squad) {
    rerouting_squad->is_avoiding_parking[parked_squad->squad_index] = true;
    rerouting_squad->is_rerouting = true;
    rerouting_squad->is_move_ahead_reroute = false;
    sim_start_route_search(rerouting_squad);
}


// `should_yield_to` returns true when `yielding_squad` should yield to `passing_squad`, rather
// than the reverse: when its yield would be shorter, or on equal waits when it has the higher
// index. When waiting would not help a squad, the squad counts as having an endless wait.
static bool should_yield_to(const Squad *yielding_squad, const Squad *passing_squad,
                            const WaitPrediction *yielding_squad_prediction) {
    PredictedMotion passing_squad_without_margin;
    PredictedMotion yielding_squad_with_margin;
    WaitPrediction passing_squad_prediction = predict_second_squad_wait(
        yielding_squad, passing_squad, &passing_squad_without_margin, &yielding_squad_with_margin);
    float yielding_squad_wait = get_yield_wait_seconds(yielding_squad_prediction);
    float passing_squad_wait = get_yield_wait_seconds(&passing_squad_prediction);
    if (yielding_squad_wait != passing_squad_wait)
        return yielding_squad_wait < passing_squad_wait;
    return yielding_squad->squad_index > passing_squad->squad_index;
}


// `try_reroutes` tries a pair reroute for head-on meetings, then a single reroute, and returns
// true when a reroute has started. Crossings are left to yielding (TODO: confirm the reason).
static bool try_reroutes(Squad *rerouting_squad, Squad *avoided_squad,
                         const PredictedMotion *rerouting_squad_motion,
                         const PredictedMotion *avoided_squad_motion,
                         const WaitPrediction *prediction) {
    if (prediction->is_crossing)
        return false;

    // No pair reroute with a squad that has already tried a reroute around this one.
    bool can_pair = prediction->is_head_on;
    can_pair = can_pair && !avoided_squad->is_avoiding_moving[rerouting_squad->squad_index];
    if (can_pair && try_pair_routes(rerouting_squad, avoided_squad, rerouting_squad_motion,
                                    avoided_squad_motion, prediction))
        return true;
    rerouting_squad->is_avoiding_moving[avoided_squad->squad_index] = true;
    return try_route_around(rerouting_squad, avoided_squad, rerouting_squad_motion,
                            avoided_squad_motion, prediction);
}


// A nearby moving squad, and the predicted waits of the probed squad for it.
typedef struct {
    Squad *nearby_squad;
    PredictedMotion nearby_squad_motion;
    WaitPrediction prediction;
} PairPrediction;

// `collect_pairs()` fills these pairs of the probed squad for `coordination_avoid_moving_ahead()`.
static PairPrediction pair_predictions[MAX_SQUADS];


// `collect_pairs` lists the coordinated moving squads that `probed_squad` must consider, and
// returns their count. Squads that give way to it are left out; otherwise, both squads could
// yield to each other and stop.
static int collect_pairs(const Squad *probed_squad) {
    int pair_count = 0;
    for (int nearby_squad_index = 0; nearby_squad_index < sim_squad_count; nearby_squad_index++) {
        Squad *nearby_squad = &sim_squads[nearby_squad_index];
        bool is_nearby_squad_moving =
            nearby_squad != probed_squad && nearby_squad->state == SQUAD_MOVING;
        if (!is_nearby_squad_moving || !sim_are_squads_coordinated(probed_squad, nearby_squad))
            continue;
        if (is_giving_way_to(nearby_squad, probed_squad))
            continue;
        PairPrediction *pair = &pair_predictions[pair_count];
        pair->nearby_squad = nearby_squad;
        pair_count++;
    }
    return pair_count;
}


// `predict_pair` predicts the motion of the nearby squad, and the waits of the probed squad
// for it.
static void predict_pair(PairPrediction *pair, const PredictedMotion *probed_squad_motion) {
    pair->nearby_squad_motion = coordination_predict_squad_motion(pair->nearby_squad);
    pair->prediction = coordination_predict_wait(probed_squad_motion, &pair->nearby_squad_motion);
}


// `coordination_avoid_moving_ahead` decides once per tick how `squad` deals with the nearby moving
// squads: it reroutes around a parked squad ahead, tries a pass or a reroute around a squad it
// would wait for, or yields with a speed cap. It needs `--squadscoordination` and `--smoothroute`;
// `--smoothroute` holds the reroutes around parked squads.
void coordination_avoid_moving_ahead(Squad *squad) {
    squad->yield_speed_cap = NO_LIMIT;
    bool is_used = switches_is_squad_coordination_on && switches_is_smooth_route_on;
    if (!is_used || sim_avoid_mode != AVOID_COORD || squad->state != SQUAD_MOVING) {
        squad->yield_to_index = NO_SQUAD;
        return;
    }

    PredictedMotion probed_squad_motion = coordination_predict_motion_without_margin(squad);
    int pair_count = collect_pairs(squad);
    bool has_tried = false;
    bool is_yield_kept = false;
    for (int pair_index = 0; pair_index < pair_count; pair_index++) {
        PairPrediction *pair = &pair_predictions[pair_index];
        predict_pair(pair, &probed_squad_motion);
        Squad *nearby_squad = pair->nearby_squad;
        int nearby_squad_index = nearby_squad->squad_index;
        const PredictedMotion *nearby_squad_motion = &pair->nearby_squad_motion;
        WaitPrediction prediction = pair->prediction;

        // A nearby squad does not count when its front is behind the probed squad rear and its
        // parking blocks the probed squad. It could not get past the probed squad to its parking
        // positions ahead in time.
        bool is_parking_from_behind = prediction.is_blocked_by_parking &&
                                      is_squad_behind(&probed_squad_motion, nearby_squad_motion);
        if (is_parking_from_behind)
            continue;

        // A parked squad that is already avoided triggers no further reroute.
        bool is_parking_near =
            prediction.is_blocked_by_parking && prediction.blocked_seconds <= PARKING_LOOK_SECONDS;
        if (is_parking_near && !squad->is_avoiding_parking[nearby_squad_index]) {
            reroute_around_parking(squad, nearby_squad);
            return;
        }

        // A slower squad neither yields to nor reroutes around a faster squad behind it. The
        // faster squad may pass it.
        if (is_passed_by(&probed_squad_motion, nearby_squad_motion, &prediction))
            continue;

        // A squad that starts beside a nearby squad going the same way neither yields to it nor
        // reroutes around it. Their capsules already overlap at the start; otherwise, each tick
        // would predict a short wait with a hold speed of 0, and the squad would stand still
        // until the nearby squad was far ahead.
        if (is_side_by_side_start(&probed_squad_motion, nearby_squad_motion, &prediction))
            continue;

        // A running yield continues down to shorter waits than a new one needs, and also for
        // waits far ahead. This hysteresis keeps the yield from switching on and off.
        bool was_yielding = squad->yield_to_index == nearby_squad_index;
        float min_wait = was_yielding ? STEP_SECONDS : MIN_YIELD_WAIT_SECONDS;
        if (prediction.wait_seconds < min_wait)
            continue;
        if (!was_yielding && prediction.first_wait_seconds > WAIT_LOOK_SECONDS)
            continue;

        // At most one reroute attempt per tick, and one per nearby squad and order. A passing
        // squad instead tries a pass every `PASS_RETRY_SECONDS` while it follows the passed one.
        bool is_long_wait = prediction.wait_seconds >= MIN_WAIT_SECONDS;
        bool is_passing = is_passing_squad(&probed_squad_motion, nearby_squad_motion, &prediction);
        float pass_trial_age = sim_now_seconds - squad->last_pass_trial_seconds;
        bool is_trial_due = !squad->is_avoiding_moving[nearby_squad_index];
        if (is_passing)
            is_trial_due = pass_trial_age >= PASS_RETRY_SECONDS;
        bool can_try = is_long_wait && !has_tried && is_trial_due;
        if (can_try && is_passing &&
            try_pass(squad, &probed_squad_motion, nearby_squad_motion, &prediction))
            return;
        if (can_try && !is_passing &&
            try_reroutes(squad, nearby_squad, &probed_squad_motion, nearby_squad_motion,
                         &prediction))
            return;
        has_tried = has_tried || can_try;

        // The yield speed brings the formation to the first wait place just as that wait
        // would end.
        if (!can_wait_usefully(&prediction))
            continue;
        if (!was_yielding && !should_yield_to(squad, nearby_squad, &prediction))
            continue;
        float hold_seconds = prediction.first_wait_seconds + prediction.first_wait_length_seconds;
        float hold_speed = prediction.first_wait_travel / hold_seconds;

        // A crossing caps the speed only once the yield speed has fallen below a share of the
        // probed squad speed. The squad then keeps its speed longer.
        float late_speed = LATE_YIELD_SPEED_FRACTION * probed_squad_motion.speed;
        bool is_cap_early = prediction.is_crossing && hold_speed > late_speed;

        // The end time of the lowest cap is recorded for the predictions of other squads
        // (`coordination_predict_squad_motion`).
        if (!is_cap_early && hold_speed < squad->yield_speed_cap)
            squad->yield_hold_end_seconds = sim_now_seconds + hold_seconds;
        if (!is_cap_early)
            squad->yield_speed_cap = fminf(squad->yield_speed_cap, hold_speed);

        // The speed cap covers all nearby squads, but only one is recorded as yielded to.
        if (was_yielding || squad->yield_to_index == NO_SQUAD) {
            squad->yield_to_index = nearby_squad_index;
            squad->last_yield_seconds[nearby_squad_index] = sim_now_seconds;
            is_yield_kept = true;
        }
    }
    if (!is_yield_kept)
        squad->yield_to_index = NO_SQUAD;
}
