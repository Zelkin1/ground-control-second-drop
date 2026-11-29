// Re-routes of moving squads around squads that park on their route (`--parkreroute`). A squad
// re-routes when a squad on its route has parked, or early when a squad will park on its route
// before it gets there. The route search then treats those squads as blocked cells.

#include "sim.h"
#include "formation.h"

#define PARKED_ROUTE_STEP_METERS 2.0f      // spacing of the route points that are checked
#define PARKED_ROUTE_MARGIN_METERS 2.0f    // extra gap beyond touching that still counts as close
#define TIGHT_CIRCLE_RADII 2.0f            // largest turning radius of a circling unit, in radii
#define PARK_AHEAD_SECONDS 16.0f           // how far ahead `avoid_parking_ahead()` looks
#define NO_GO_PAST_DISTANCE (-1.0f)        // `find_go_past_distance()` found no close point


// `is_park_reroute_used` returns true when `--parkreroute` is on and the coordinated avoidance
// mode (`AVOID_COORD`) is active.
static bool is_park_reroute_used(void) {
    return is_park_reroute_on && avoid_mode == AVOID_COORD;
}


// `find_go_past_distance` walks the moving squad's route from `from_distance` to `to_distance`,
// and returns the first route distance at which the formation would come close to a member of
// `parked`. The members are taken at their parking positions or where they stand now.
static float find_go_past_distance(const Squad *moving, float half_width, const Squad *parked,
                                   bool is_at_parking_positions, float from_distance,
                                   float to_distance) {
    float d = from_distance;                                         // route distance checked
    int end_index = parked->first_unit_index + parked->unit_count;
    while (d <= to_distance) {
        V2 unused;
        V2 route_point = get_route_point(moving, d, &unused);
        for (int unit_index = parked->first_unit_index; unit_index < end_index; unit_index++) {
            const Unit *member = &units[unit_index];
            V2 member_point = get_member_point(member, is_at_parking_positions);
            float touch_distance = half_width + member->unit_type->radius;
            float pass_distance = touch_distance + PARKED_ROUTE_MARGIN_METERS;
            if (length_squared(sub(member_point, route_point)) < pass_distance * pass_distance)
                return d;
        }
        d += PARKED_ROUTE_STEP_METERS;
    }
    return NO_GO_PAST_DISTANCE;
}


// `find_parking_point_distance` returns the route distance at which the moving squad's route
// passes nearest to the parking positions of `parker`. It walks on from `go_past_distance` while
// the route still gets closer, and stops at the first local minimum.
static float find_parking_point_distance(const Squad *moving, const Squad *parker,
                                         float go_past_distance) {
    float parking_distance = go_past_distance;
    float best_squared = LARGE_VALUE;
    int end_index = parker->first_unit_index + parker->unit_count;
    for (float d = go_past_distance; d <= moving->route_length; d += PARKED_ROUTE_STEP_METERS) {
        V2 unused;
        V2 route_point = get_route_point(moving, d, &unused);
        float nearest_squared = LARGE_VALUE;
        for (int unit_index = parker->first_unit_index; unit_index < end_index; unit_index++) {
            V2 parking_position = units[unit_index].parking_position;
            float parking_squared = length_squared(sub(parking_position, route_point));
            nearest_squared = fminf(nearest_squared, parking_squared);
        }

        if (nearest_squared >= best_squared)
            break;
        parking_distance = d;
        best_squared = nearest_squared;
    }
    return parking_distance;
}


// `does_route_go_past_squad` checks whether the rest of the moving squad's route, from the rear
// of its formation to the route end, comes close to a member of `parked` where it stands now.
static bool does_route_go_past_squad(const Squad *moving, const Squad *parked) {
    FormationShape shape = measure_shape(moving);
    float from = fmaxf(0, shape.rear_progress);
    float to = moving->route_length;
    float d = find_go_past_distance(moving, shape.half_width, parked, false, from, to);
    return d != NO_GO_PAST_DISTANCE;
}


// `reroute_around_parked` starts a new route search for each moving squad whose route comes close
// to the squad that has just parked. Only coordinated squads re-route. The new search treats the
// parked squad as blocked cells.
void reroute_around_parked(const Squad *parked) {
    if (!is_park_reroute_used())
        return;
    for (int squad_index = 0; squad_index < squad_count; squad_index++) {
        Squad *rerouting_squad = &squads[squad_index];
        bool is_rerouting_squad_moving = rerouting_squad != parked
                                         && rerouting_squad->state == SQUAD_MOVING;
        bool is_rerouting_squad_coordinated = is_rerouting_squad_moving
                                              && are_squads_coordinated(rerouting_squad, parked);
        if (!is_rerouting_squad_coordinated || !does_route_go_past_squad(rerouting_squad, parked))
            continue;
        rerouting_squad->is_rerouting = true;
        rerouting_squad->is_move_ahead_reroute = false;
        start_route_search(rerouting_squad);
    }
}


// `avoid_parking_ahead` re-routes the squad early when a moving squad will park close to its
// route before the squad gets there. It checks the route ahead of the formation front, up to
// `PARK_AHEAD_SECONDS` of travel, against the other squads' parking positions.
//
//   Route distances, facing along the route:
//
//   anchor     front                                  look_end       route end
//     A----------|=========== checked range ==============|-------------|
//     |<-------->|<-- PARK_AHEAD_SECONDS * anchor_speed ->|
//     front_meters      (cut off at the route end)
//
void avoid_parking_ahead(Squad *squad) {
    // With `--moveahead` and `--parkrobust`, `avoid_moving_ahead()` predicts these re-routes
    // instead.
    bool is_move_ahead_used = is_move_ahead_on && is_park_robust_on;
    bool is_used = is_park_reroute_used() && !is_move_ahead_used;
    if (!is_used)
        return;

    FormationShape shape = measure_shape(squad);
    float front_distance = squad->anchor_distance + shape.front_meters;
    float look_ahead_meters = PARK_AHEAD_SECONDS * squad->anchor_speed;
    float look_end = fminf(front_distance + look_ahead_meters, squad->route_length);

    // STALE: the role name is now "parked squad" (user), also in the comment further down.
    // Each parking squad is avoided at most once per order. Settled squads are skipped;
    // `reroute_around_parked()` re-routes around them when they settle.
    for (int parked_squad_index = 0; parked_squad_index < squad_count; parked_squad_index++) {
        const Squad *parked_squad = &squads[parked_squad_index];
        bool is_parked_squad_moving = parked_squad != squad
                                       && parked_squad->state == SQUAD_MOVING;
        bool is_parked_squad_coordinated = is_parked_squad_moving
                                            && are_squads_coordinated(squad, parked_squad);
        bool is_parked_squad_unsettled = is_parked_squad_coordinated
                                          && !parked_squad->is_settled;
        if (!is_parked_squad_unsettled || squad->is_avoiding_parking[parked_squad_index])
            continue;
        float go_past_distance = find_go_past_distance(squad, shape.half_width, parked_squad,
                                                       true, front_distance, look_end);
        if (go_past_distance == NO_GO_PAST_DISTANCE)
            continue;

        // The parking squad parks first when its time to its route end is shorter than this
        // squad's time to the route point nearest to the parking positions, both at top speed.
        // Otherwise, this squad would pass the parking positions first, and it keeps its route.
        float parked_squad_top_speed = measure_shape(parked_squad).squad_top_speed;
        float parked_squad_remaining = parked_squad->route_length
                                        - parked_squad->anchor_distance;
        float parked_squad_seconds = parked_squad_remaining / parked_squad_top_speed;
        float parking_distance = find_parking_point_distance(squad, parked_squad,
                                                             go_past_distance);
        float squad_seconds = (parking_distance - front_distance) / shape.squad_top_speed;
        if (parked_squad_seconds >= squad_seconds)
            continue;
        squad->is_avoiding_parking[parked_squad_index] = true;
        squad->is_rerouting = true;
        squad->is_move_ahead_reroute = false;
        start_route_search(squad);
        return;
    }
}


// `is_circling_tightly` checks whether the unit drives a circle smaller than
// `TIGHT_CIRCLE_RADII` unit radii. The turning radius is speed divided by turn rate.
static bool is_circling_tightly(const Unit *unit) {
    float radius = unit->unit_type->radius;
    float circle_speed_limit = TIGHT_CIRCLE_RADII * radius * fabsf(unit->last_turn_rate);
    return len(unit->velocity) < circle_speed_limit;
}


// `update_settled` marks the squad as settled once its anchor has reached the route end and each
// member has stopped or turns in place (`--parkrobust`). When the squad has just settled, it
// calls `reroute_around_parked()` for the moving squads whose routes come close to it.
void update_settled(Squad *squad) {
    bool is_used = is_park_robust_on && is_park_reroute_used();
    float end_distance = squad->route_length - ROUTE_END_EPSILON_METERS;
    bool is_at_route_end = squad->anchor_distance >= end_distance;
    if (!is_used || !is_at_route_end) {
        squad->is_settled = false;
        return;
    }

    // Members that still turn into their final parking positions count as parked. Without this,
    // the re-routes of other squads would wait until every member has finished turning.
    bool are_members_parked = true;
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *member = &units[unit_index];
        bool is_turning = member->is_turning_on_spot || is_circling_tightly(member);
        if (!member->is_stopped && !is_turning)
            are_members_parked = false;
    }
    bool has_just_settled = are_members_parked && !squad->is_settled;
    squad->is_settled = are_members_parked;
    if (has_just_settled)
        reroute_around_parked(squad);
}
