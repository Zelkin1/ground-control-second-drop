// Formation set-up and anchor motion. The set-up prepares the route, matches members to
// parking positions, and assigns their slots. Each tick, `advance_anchor()` then moves the
// anchor along the route at a speed the slowest and most lagging members can follow, and swaps
// member slots when another assignment would bring the members to their slots sooner.

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "sim.h"
#include "formation.h"

#define LARGE_SQUARED_VALUE 1e30f           // start value for minimum searches of squares
#define START_BLEND_METERS 25.0f            // anchor distance over which start offsets fade
#define MAX_SWAP_MEMBERS 8                  // largest squad for full permutation searches
#define COLUMN_GAP_EXTRA_METERS 2.0f        // column spacing added to the radius-based part
#define COLUMN_HEADWAY_SECONDS 0.3f         // extra column spacing per member, at anchor speed
#define MIN_FORMATION_REACH_METERS 2.0f     // smallest distance at which a target is reached
#define COORDINATES_BEHIND_METERS 80.0f     // route window behind the anchor for coordinates
#define COORDINATES_AHEAD_METERS 40.0f      // route window ahead of the anchor for coordinates
#define SWAP_INTERVAL_SECONDS 0.25f         // time between slot swap checks
#define SWAP_SIDE_WEIGHT 4.0f               // cost weight of sideways over forward offsets
#define SWAP_MIN_SAVING_FRACTION 0.1f       // smallest cost saving that justifies a swap
#define SWAP_MIN_SAVING_SQUARED 10.0f       // the same as an absolute value, in square meters

#define LAG_SLOWDOWN_FRACTION 0.1f          // largest anchor speed share removed for small lags
#define LAG_SLOWDOWN_METERS 4.0f            // lag at which that slowdown is reached
#define END_MARGIN_METERS 10.0f            // lane length checked beyond the squad ends
#define COLUMN_LEAVE_AHEAD_METERS 20.0f     // free lanes needed ahead to leave the column
#define LAG_WAIT_RANGE_METERS 20.0f         // extra lag at which the linear slowdown reaches 0
#define CRAWL_FRACTION 0.25f                // lowest anchor speed share of that slowdown
#define LAG_STOP_METERS 60.0f               // the anchor stops above this lag
#define ANCHOR_STILL_SPEED 0.2f             // slower anchors count as waiting
#define STUCK_WAIT_SECONDS 10.0f            // waiting time after which lag is ignored
#define IGNORE_LAG_SECONDS 5.0f             // how long lag is then ignored
#define REORDER_MIN_SPEED 2.0f              // slower squads start a new order from rest
#define LEAD_IN_RADIUS_FRACTION 0.7f        // lead-in arc radius per current turn radius
#define TAIL_PROGRESS_AHEAD_METERS 30.0f    // member search window ahead of the anchor on a tail
#define TAIL_ANCHOR_WINDOW_METERS 10.0f     // anchor search window beyond the tail length

// `blend` mixes two vectors linearly: `weight` 0 gives `from`, and 1 gives `to`.
static V2 blend(V2 from, V2 to, float weight) {
    V2 from_part = mul(from, 1 - weight);
    V2 to_part = mul(to, weight);
    return add(from_part, to_part);
}

// `get_end_weight` returns how far route `distance` lies inside the end section: 0 at its
// start, 1 at the route end, and negative before the section.
static float get_end_weight(const Squad *squad, float distance) {
    return 1 - (squad->route_length - distance) / END_BLEND_METERS;
}


// `get_formation_frame` returns the route point at `distance` and the formation direction
// there. In the end section, the direction turns gradually toward the final facing. Otherwise,
// the parking shape would rotate at once when the anchor reaches the destination.
static V2 get_formation_frame(const Squad *squad, float distance, V2 *forward) {
    V2 point = get_route_point(squad, distance, forward);
    *forward = get_formation_direction(squad, distance);
    float end_weight = get_end_weight(squad, distance);

    // A zero final facing has no direction to turn to. TODO: confirm when orders set it.
    if (end_weight > 0 && length_squared(squad->final_facing) > 0) {
        float facing_weight = end_weight > 1 ? 1 : end_weight;
        V2 blended = blend(*forward, squad->final_facing, facing_weight);
        *forward = get_direction(blended, LENGTH_SQUARED_EPSILON, *forward);
    }
    return point;
}


// `get_anchor_to_slot_distance` adds a speed-dependent headway to the fixed column spacing with
// `--smoothdriving`. The gaps between members then grow with speed, like a following distance in
// traffic. TODO: confirm the reason.
float get_anchor_to_slot_distance(const Squad *squad, const Unit *unit) {
    float headway = 0;
    if (is_smooth_driving_on)
        headway = unit->column_position * COLUMN_HEADWAY_SECONDS * squad->anchor_speed;
    return unit->anchor_to_slot_distance + headway;
}


// `get_slot_distance` places the slot behind the anchor by the column spacing in a column, and
// by the forward slot offset in the parking shape otherwise.
float get_slot_distance(const Squad *squad, const Unit *unit) {
    if (squad->is_in_column)
        return squad->anchor_distance - get_anchor_to_slot_distance(squad, unit);
    return squad->anchor_distance + unit->slot_position.y;
}


// `get_slot` returns the slot of `unit` without the start offset. The shape slot keeps the
// parking shape around the anchor. With `--smoothdriving`, the lane slot follows the route
// instead, and it blends into the shape slot over the end section.
static V2 get_slot(const Squad *squad, const Unit *unit, V2 *forward) {
    V2 anchor_point = get_formation_frame(squad, squad->anchor_distance, forward);
    V2 shape_offset = get_map_offset(unit->slot_position, *forward);
    V2 shape_slot = add(anchor_point, shape_offset);

    // Without `--smoothdriving`, a shape slot behind blocked terrain could be unreachable. The
    // member then follows the route at its column distance instead.
    if (!is_smooth_driving_on) {
        if (!is_line_clear(anchor_point, shape_slot, unit->unit_type->terrain_class)) {
            V2 unused;
            float column_distance = squad->anchor_distance - unit->anchor_to_slot_distance;
            shape_slot = get_route_point(squad, column_distance, &unused);
        }
        return shape_slot;
    }

    float d = get_slot_distance(squad, unit);           // route distance of the slot
    V2 lane_forward = get_formation_direction(squad, d);
    V2 lane_slot = get_lane_point(squad, unit, d);
    float end_weight = clamp_float(get_end_weight(squad, squad->anchor_distance), 0, 1);
    V2 blended = blend(lane_forward, *forward, end_weight);
    *forward = get_direction(blended, LENGTH_SQUARED_EPSILON, lane_forward);
    return blend(lane_slot, shape_slot, end_weight);
}


// `get_anchor_travel` returns the route distance that the anchor has driven since the set-up.
// On a kept re-route tail, the anchor starts at the old anchor position, not at the route start.
static float get_anchor_travel(const Squad *squad) {
    return squad->anchor_distance - squad->anchor_start_distance;
}


// `get_target_slot` adds the start offset, which fades out over the first meters of anchor
// travel. Without it, the slots would jump away from the members when the move starts.
V2 get_target_slot(const Squad *squad, const Unit *unit, V2 *forward) {
    V2 slot = get_slot(squad, unit, forward);
    float start_weight = fmaxf(0, 1 - get_anchor_travel(squad) / START_BLEND_METERS);
    return add(slot, mul(unit->start_offset, start_weight));
}


// `project_onto_route` checks each route segment that overlaps the distance window, and keeps
// the closest point found on the overlapping part.
float project_onto_route(const Squad *squad, V2 point, float from_distance, float to_distance) {
    float best_squared = LARGE_SQUARED_VALUE;
    float best = from_distance;
    for (int end_index = 1; end_index < squad->route_count; end_index++) {
        float d_start = squad->route_distance[end_index - 1];
        float d_end = squad->route_distance[end_index];
        float length = d_end - d_start;
        bool is_outside_range = d_end < from_distance || d_start > to_distance;
        if (is_outside_range || length <= 0)
            continue;

        // The segment fraction is clamped to the segment and to the distance window.
        V2 segment_start = squad->route[end_index - 1];
        V2 segment = sub(squad->route[end_index], segment_start);
        V2 from_start = sub(point, segment_start);
        float fraction = dot(from_start, segment) / (length * length);
        float from_fraction = (from_distance - d_start) / length;
        float to_fraction = (to_distance - d_start) / length;
        fraction = fmaxf(fmaxf(fraction, from_fraction), 0);
        fraction = fminf(fminf(fraction, to_fraction), 1);
        V2 closest = add(segment_start, mul(segment, fraction));
        float distance_squared = length_squared(sub(point, closest));
        if (distance_squared < best_squared) {
            best_squared = distance_squared;
            best = d_start + fraction * length;
        }
    }
    return best;
}


// `get_route_coordinates` returns `point` as (sideways offset, route distance), measured from
// the nearest route point. The search stays in a window around the anchor; otherwise, a point
// could snap to a far part of a route that passes near itself. TODO: confirm the reason.
static V2 get_route_coordinates(const Squad *squad, V2 point) {
    float from = fmaxf(0, squad->anchor_distance - COORDINATES_BEHIND_METERS);
    float to = squad->anchor_distance + COORDINATES_AHEAD_METERS;
    float d = project_onto_route(squad, point, from, to);        // route distance of the point

    // Offsets along the formation direction extend the route distance past the route ends.
    V2 unused;
    V2 forward = get_formation_direction(squad, d);
    V2 route_point = get_extended_route_point(squad, d, &unused);
    V2 from_route = sub(point, route_point);
    float along = dot(from_route, forward);
    float sideways = dot(from_route, get_right(forward));
    return v2(sideways, d + along);
}


// `swap_ints` exchanges two integers.
static void swap_ints(int *first, int *second) {
    int kept = *first;
    *first = *second;
    *second = kept;
}


// `advance_permutation` turns `permutation` into the next one in lexicographic order, like
// `std::next_permutation` in C++. It returns false after the last permutation.
static bool advance_permutation(int *permutation, int count) {
    // Find the rightmost entry that is smaller than its right neighbor.
    int pivot_index = count - 2;
    while (pivot_index >= 0 && permutation[pivot_index] > permutation[pivot_index + 1])
        pivot_index--;
    if (pivot_index < 0)
        return false;

    // Swap the pivot with the rightmost larger entry, then reverse the tail after the pivot.
    int larger_index = count - 1;
    while (permutation[larger_index] < permutation[pivot_index])
        larger_index--;
    swap_ints(&permutation[pivot_index], &permutation[larger_index]);
    int left_index = pivot_index + 1;
    int right_index = count - 1;
    while (left_index < right_index) {
        swap_ints(&permutation[left_index], &permutation[right_index]);
        left_index++;
        right_index--;
    }
    return true;
}


// `find_best_permutation` finds the member-to-slot assignment with the smallest total cost
// below the entry value of `best_cost`, by trying every permutation. `costs[member][slot]`
// holds the pair costs, and `best_permutation` stays the identity when nothing is cheaper.
static void find_best_permutation(float costs[][MAX_MEMBERS], int member_count, float *best_cost,
                                  int *best_permutation) {
    int permutation[MAX_MEMBERS];
    for (int member_index = 0; member_index < member_count; member_index++) {
        permutation[member_index] = member_index;
        best_permutation[member_index] = member_index;
    }

    // Each sum stops as soon as it reaches the best cost so far. Larger squads would have too
    // many permutations to try; for them, only the identity is checked.
    bool is_swappable = member_count <= MAX_SWAP_MEMBERS;
    do {
        float cost = 0;
        int member_index = 0;
        while (member_index < member_count && cost < *best_cost) {
            cost += costs[member_index][permutation[member_index]];
            member_index++;
        }
        if (cost < *best_cost) {
            *best_cost = cost;
            memcpy(best_permutation, permutation, sizeof(int) * member_count);
        }
    } while (is_swappable && advance_permutation(permutation, member_count));
}


// `set_up_formation` runs the whole set-up, including the route smoothing, in the calling
// thread.
void set_up_formation(Squad *squad, const float *parking_positions, V2 facing) {
    bool is_smoothing = begin_formation_set_up(squad, parking_positions, facing);
    if (is_smoothing)
        run_smoothing();
    finish_formation_set_up(squad, parking_positions, facing);
}


// `get_planned_turn_rate` returns the turn rate that route planning assumes for `unit`: only a
// share of its real turn rate. TODO: confirm the reason for that margin.
static float get_planned_turn_rate(const Unit *unit) {
    return BEND_SPEED_MARGIN * unit->unit_type->turn_rate;
}


// `get_full_speed_min_radius` returns the smallest turn radius of `unit` at top speed, with the
// planned turn rate.
static float get_full_speed_min_radius(const Unit *unit) {
    return unit->top_speed / get_planned_turn_rate(unit);
}


// `measure_members` finds the largest member radius, the largest full-speed turn radius, and
// the mean member position.
static void measure_members(const Squad *squad, float *max_radius, float *full_speed_min_radius,
                            V2 *center) {
    int member_count = squad->unit_count;
    const Unit *members = &units[squad->first_unit_index];
    float mean_weight = 1.0f / member_count;
    *max_radius = 0;
    *full_speed_min_radius = 0;
    *center = v2(0, 0);
    for (int member_index = 0; member_index < member_count; member_index++) {
        const Unit *member = &members[member_index];
        *max_radius = fmaxf(*max_radius, member->unit_type->radius);
        float r = get_full_speed_min_radius(member);            // full-speed turn radius
        *full_speed_min_radius = fmaxf(*full_speed_min_radius, r);
        *center = add(*center, mul(member->position, mean_weight));
    }
}


// `measure_motion` returns the mean member velocity, and writes the largest turn radius at the
// current member speeds to `turn_radius`.
static V2 measure_motion(const Squad *squad, float *turn_radius) {
    const Unit *members = &units[squad->first_unit_index];
    float mean_weight = 1.0f / squad->unit_count;
    V2 mean_velocity = v2(0, 0);
    *turn_radius = 0;
    for (int member_index = 0; member_index < squad->unit_count; member_index++) {
        const Unit *member = &members[member_index];
        mean_velocity = add(mean_velocity, mul(member->velocity, mean_weight));
        float w = get_planned_turn_rate(member);                // planned turn rate
        *turn_radius = fmaxf(*turn_radius, len(member->velocity) / w);
    }
    return mean_velocity;
}


// `get_reorder_speed` returns the speed at which a squad that is already moving starts its new
// order, or 0 when it starts from rest. With `--smoothdriving`, a new order then does
// not stop the squad first. The speed is capped at the top speed of the slowest member.
static float get_reorder_speed(const Squad *squad) {
    // A reroute keeps the current anchor speed instead; see `reset_squad_motion()`.
    if (!is_smooth_driving_on || squad->is_rerouting)
        return 0;
    float turn_radius;
    float speed = len(measure_motion(squad, &turn_radius));
    if (speed < REORDER_MIN_SPEED)
        return 0;

    float squad_top_speed = LARGE_VALUE;
    const Unit *members = &units[squad->first_unit_index];
    for (int member_index = 0; member_index < squad->unit_count; member_index++)
        squad_top_speed = fminf(squad_top_speed, members[member_index].top_speed);
    return fminf(speed, squad_top_speed);
}


// `decide_reverse` returns true when the squad drives its route backward: the order asks for
// it, and no member is infantry.
static bool decide_reverse(const Squad *squad) {
    if (!squad->is_reverse_order)
        return false;
    const Unit *members = &units[squad->first_unit_index];
    for (int member_index = 0; member_index < squad->unit_count; member_index++) {
        if (is_infantry_type(members[member_index].unit_type))
            return false;
    }
    return true;
}


// `is_member_cut_off` returns true when `member` lies behind the anchor on the old route, and
// a band as wide as the member cannot reach the stored re-route anchor in a straight line.
static bool is_member_cut_off(const Squad *squad, const Unit *member) {
    if (member->route_progress >= squad->anchor_distance)
        return false;
    float radius = member->unit_type->radius;
    int terrain_class = member->unit_type->terrain_class;
    return !is_band_clear(member->position, squad->reroute_anchor, radius, terrain_class);
}


// `keep_reroute_tail` stores the re-route tail: the old route part from the rearmost member
// to the anchor. The set-up puts it in front of the new route, and the members behind the
// anchor then follow the old route up to the anchor, which starts the new route.
//
//   rearmost member   old route points    anchor
//          o-------------*---------*--------A=======> new route
//          |<-------- re-route tail ------>|
//
static void keep_reroute_tail(Squad *squad) {
    float rear_progress = squad->anchor_distance;
    bool is_any_cut_off = false;
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *member = &units[unit_index];
        rear_progress = fminf(rear_progress, member->route_progress);
        is_any_cut_off = is_any_cut_off || is_member_cut_off(squad, member);
    }
    // A squad whose members all have a clear way to the anchor keeps no tail. In 50-seed
    // tests, such tails made the closequarters scenario slower.
    if (!is_any_cut_off)
        return;

    // Route points past `MAX_REROUTE_TAIL_POINTS` are dropped, and one place stays free for the
    // anchor.
    V2 unused;
    V2 *tail = squad->reroute_tail;
    int count = 0;
    tail[count] = get_route_point(squad, rear_progress, &unused);
    count++;
    for (int point_index = 0; point_index < squad->route_count; point_index++) {
        float d = squad->route_distance[point_index];           // route distance of the point
        bool is_inside = d > rear_progress && d < squad->anchor_distance;
        if (is_inside && count < MAX_REROUTE_TAIL_POINTS - 1) {
            tail[count] = squad->route[point_index];
            count++;
        }
    }
    tail[count] = squad->reroute_anchor;
    count++;
    squad->reroute_tail_count = count;
    squad->reroute_tail_meters = squad->anchor_distance - rear_progress;
}


// `note_reroute_anchor` stores the anchor position of a moving squad when its re-route search
// starts, and for vehicle squads also the re-route tail behind it. With `--smoothroute` on, the
// set-up then tries to start the new route at the anchor.
void note_reroute_anchor(Squad *squad) {
    squad->has_reroute_anchor = false;
    squad->reroute_tail_count = 0;
    bool is_moving_reroute = squad->is_rerouting && squad->state == SQUAD_MOVING;
    if (!is_smooth_route_on || !is_moving_reroute)
        return;
    V2 unused;
    squad->reroute_anchor = get_route_point(squad, squad->anchor_distance, &unused);
    squad->has_reroute_anchor = true;

    // Infantry squads keep no tail. In 50-seed tests, tails made the marine squads bump twice
    // as often, and some of them never arrived.
    if (!is_infantry_type(squad->unit_type))
        keep_reroute_tail(squad);
}


// `prepend_reroute_tail` puts the kept re-route tail in front of the new route, without its
// last point: the new route already starts at the anchor. A route that would then pass
// `MAX_WAYPOINTS` points keeps no tail.
static void prepend_reroute_tail(Squad *squad) {
    int tail_count = squad->reroute_tail_count - 1;
    int total_count = squad->route_count + tail_count;
    if (tail_count <= 0 || total_count > MAX_WAYPOINTS)
        return;
    size_t route_bytes = (size_t)squad->route_count * sizeof(V2);
    memmove(&squad->route[tail_count], &squad->route[0], route_bytes);
    memcpy(&squad->route[0], squad->reroute_tail, (size_t)tail_count * sizeof(V2));
    squad->route_count = total_count;
    squad->has_reroute_tail = true;
}


// `prepare_formation_route` adapts the found route to the formation before smoothing: it
// decides whether the squad reverses, starts the route at the squad center or at the re-route
// anchor and tail, shortens it, and adds a lead-in arc when the squad is moving.
static void prepare_formation_route(Squad *squad, const float *parking_positions, V2 facing) {
    Unit *members = &units[squad->first_unit_index];
    int terrain_class = members[0].unit_type->terrain_class;
    float max_radius;
    float full_speed_min_radius;
    V2 center;
    measure_members(squad, &max_radius, &full_speed_min_radius, &center);
    squad->is_reversing = decide_reverse(squad);

    // WHY: with one member far behind, the mean member position lies far behind the others,
    // and the members ahead would turn back to their slots at the restarted anchor.
    bool has_anchor_start = false;
    squad->has_reroute_tail = false;
    if (squad->has_reroute_anchor && squad->route_count > 1)
        has_anchor_start = try_start_route_at(squad, squad->reroute_anchor, terrain_class);
    squad->has_reroute_anchor = false;

    // A reversing squad keeps the found route apart from its start. TODO: confirm why it
    // skips the shortening.
    if (squad->route_count > 1 && !has_anchor_start)
        move_route_start(squad, parking_positions, facing, center, terrain_class);
    squad->lead_in_point_count = 0;
    if (squad->is_reversing)
        return;
    shorten_route(squad, max_radius, terrain_class);
    float corner_gap = get_corner_gap(&members[0]);
    if (!has_anchor_start)
        take_shorter_centered_route(squad, parking_positions, facing, center, max_radius,
                                    terrain_class, corner_gap);
    if (has_anchor_start)
        prepend_reroute_tail(squad);

    // The lead-in arc is a bit tighter than the current turn radius, and the members slow down
    // in it through the bend speed limit in steering.c. With the full turn radius, the turns
    // would hardly change, and heavy tanks would swing out about 40 m instead of about 25 m.
    if (get_reorder_speed(squad) > 0) {
        float turn_radius;
        V2 motion = measure_motion(squad, &turn_radius);
        V2 motion_direction = mul(motion, 1 / len(motion));
        float lead_in_radius = LEAD_IN_RADIUS_FRACTION * turn_radius;
        add_lead_in_points(squad, motion_direction, lead_in_radius, max_radius, terrain_class);
    }
}


// `begin_formation_smoothing` starts the route smoothing with the formation half width, taken
// from the sideways spread of the parking positions.
static void begin_formation_smoothing(Squad *squad, const float *parking_positions, V2 facing) {
    int member_count = squad->unit_count;
    int terrain_class = units[squad->first_unit_index].unit_type->terrain_class;
    float max_radius;
    float full_speed_min_radius;
    V2 center;
    measure_members(squad, &max_radius, &full_speed_min_radius, &center);

    V2 end = squad->route[squad->route_count - 1];
    float x_min = LARGE_VALUE;
    float x_max = -LARGE_VALUE;
    for (int parking_index = 0; parking_index < member_count; parking_index++) {
        float x = get_parking_offset(parking_positions, parking_index, end, facing).x;
        x_min = fminf(x_min, x);
        x_max = fmaxf(x_max, x);
    }
    float half_width = (x_max - x_min) / 2;
    begin_smoothing(squad, max_radius, half_width, full_speed_min_radius, terrain_class);
}


// `begin_formation_set_up` prepares the route and starts its smoothing. Reversing squads are
// not smoothed.
bool begin_formation_set_up(Squad *squad, const float *parking_positions, V2 facing) {
    prepare_formation_route(squad, parking_positions, facing);
    if (!is_smooth_route_on || squad->is_reversing)
        return false;
    begin_formation_smoothing(squad, parking_positions, facing);
    return true;
}


// `smooth_in_thread` is the worker job of a threaded set-up. It smooths the route on the grid
// copy, whose stamped cells are described by the copied stamp box. The stamp box is per thread,
// and the worker restores its own afterward.
static void smooth_in_thread(void *argument) {
    ThreadedSetUp *set_up = argument;
    Squad *squad = set_up->squad;
    if (squad->is_reversing)
        return;
    StampBox own_stamp_box = get_stamp_box();
    gc_use_grid(set_up->grid);
    set_stamp_box(set_up->stamp_box);
    begin_formation_smoothing(squad, squad->set_up_parking_positions, squad->set_up_facing);
    run_smoothing();
    set_stamp_box(own_stamp_box);
    gc_use_grid(NULL);
}


// `submit_threaded_smoothing` prepares the route on the shared grid with the parked units
// stamped, then copies that grid for the worker. Copying lets the main thread unstamp the
// grid and set up other squads while the worker runs.
void submit_threaded_smoothing(ThreadedSetUp *set_up, Squad *squad) {
    if (!set_up->grid)
        set_up->grid = malloc(GC_GRID_BYTES);
    stamp_parked(squad, squad->start_position, squad->destination);
    prepare_formation_route(squad, squad->set_up_parking_positions, squad->set_up_facing);
    gc_copy_grid(set_up->grid);
    set_up->stamp_box = get_stamp_box();
    unstamp_parked();

    set_up->squad = squad;
    submit_job(smooth_in_thread, set_up);
}


// `finish_threaded_set_up` finishes the set-up with the parked units stamped again, as in the
// single-thread set-up.
void finish_threaded_set_up(const ThreadedSetUp *set_up) {
    Squad *squad = set_up->squad;
    stamp_parked(squad, squad->start_position, squad->destination);
    finish_formation_set_up(squad, squad->set_up_parking_positions, squad->set_up_facing);
    unstamp_parked();
}


// `measure_route_distances` stores the route distance of each route point and the route
// length.
static void measure_route_distances(Squad *squad) {
    squad->route_distance[0] = 0;
    for (int point_index = 1; point_index < squad->route_count; point_index++) {
        V2 segment = sub(squad->route[point_index], squad->route[point_index - 1]);
        squad->route_distance[point_index] = squad->route_distance[point_index - 1] + len(segment);
    }
    squad->route_length = squad->route_distance[squad->route_count - 1];
}


// `reset_squad_motion` puts the anchor back at the route start and clears the swap and lag
// timers.
static void reset_squad_motion(Squad *squad, V2 facing, float full_speed_min_radius) {
    squad->anchor_distance = 0;
    squad->anchor_start_distance = 0;

    // A reroute keeps the anchor speed. Otherwise, the squad would brake at each new route.
    if (!squad->is_rerouting)
        squad->anchor_speed = get_reorder_speed(squad);
    squad->waited_seconds = 0;
    squad->ignore_lag_seconds = 0;
    squad->swap_seconds = 0;
    squad->swap_count = 0;
    squad->has_final_swap = false;
    squad->final_facing = facing;
    squad->full_speed_min_radius = full_speed_min_radius;
}


// `match_parking_positions` gives each member the parking position whose place in the parking
// shape best matches the member's place in the current group. Both shapes are compared in
// their own frame, centered on their mean: the parking shape facing the final facing, and the
// group facing along the first route segment.
static void match_parking_positions(const Squad *squad, const float *parking_positions, V2 facing,
                                    V2 *parking_offsets, int *best_permutation) {
    int member_count = squad->unit_count;
    const Unit *members = &units[squad->first_unit_index];
    float mean_weight = 1.0f / member_count;
    V2 end = squad->route[squad->route_count - 1];
    V2 start_direction = facing;
    if (squad->route_count > 1)
        start_direction = sub(squad->route[1], squad->route[0]);
    start_direction = get_direction(start_direction, 0, facing);

    // Offsets of the parking positions from the route end, and of the members from the start.
    V2 member_offsets[MAX_MEMBERS];
    V2 parking_mean = v2(0, 0);
    V2 member_mean = v2(0, 0);
    for (int member_index = 0; member_index < member_count; member_index++) {
        parking_offsets[member_index] = get_parking_offset(parking_positions, member_index, end,
                                                           facing);
        parking_mean = add(parking_mean, parking_offsets[member_index]);
        V2 from_start = sub(members[member_index].position, squad->route[0]);
        member_offsets[member_index] = get_frame_offset(from_start, start_direction);
        member_mean = add(member_mean, member_offsets[member_index]);
    }
    parking_mean = mul(parking_mean, mean_weight);
    member_mean = mul(member_mean, mean_weight);

    // The cost of a pair is the squared distance between the two centered offsets.
    float costs[MAX_MEMBERS][MAX_MEMBERS];
    for (int member_index = 0; member_index < member_count; member_index++) {
        V2 member_shape = sub(member_offsets[member_index], member_mean);
        for (int parking_index = 0; parking_index < member_count; parking_index++) {
            V2 parking_shape = sub(parking_offsets[parking_index], parking_mean);
            costs[member_index][parking_index] = length_squared(sub(member_shape, parking_shape));
        }
    }
    float best_cost = LARGE_SQUARED_VALUE;
    find_best_permutation(costs, member_count, &best_cost, best_permutation);
}


// `count_slots_ahead` returns the column position of a member: the number of slots further
// forward in the parking shape. Among slots at the same forward offset, members with a lower
// index count as ahead, which gives every member a distinct position.
static int count_slots_ahead(const V2 *parking_offsets, const int *permutation, int member_index,
                             int member_count) {
    float y = parking_offsets[permutation[member_index]].y;         // forward offset of the slot
    int count = 0;
    for (int other_index = 0; other_index < member_count; other_index++) {
        float y_other = parking_offsets[permutation[other_index]].y;
        bool is_ahead = y_other > y;
        bool is_level = y_other == y;
        bool is_level_and_before = is_level && other_index < member_index;
        if (is_ahead || is_level_and_before)
            count++;
    }
    return count;
}


// `assign_slots` stores the matched parking position, slot offset, and column place of each
// member, and resets the member driving state for the new route.
static void assign_slots(Squad *squad, const float *parking_positions, const V2 *parking_offsets,
                         const int *permutation, float max_radius, V2 facing) {
    Unit *members = &units[squad->first_unit_index];
    int member_count = squad->unit_count;
    float column_gap_radii = get_tuning(squad->unit_type)->column_gap_radii;
    float column_gap = column_gap_radii * max_radius + COLUMN_GAP_EXTRA_METERS;
    for (int member_index = 0; member_index < member_count; member_index++) {
        // In a column, members keep the front-to-rear order of their parking slots.
        Unit *member = &members[member_index];
        int parking_index = permutation[member_index];
        member->parking_position = get_pair_point(parking_positions, parking_index);
        member->slot_position = parking_offsets[parking_index];
        int column_position = count_slots_ahead(parking_offsets, permutation, member_index,
                                                member_count);
        member->anchor_to_slot_distance = column_position * column_gap;
        member->column_position = column_position;

        // Reset the driving state. The reach is at least a fixed distance, even for small
        // units. TODO: confirm the reason.
        member->route_progress = 0;
        member->is_stopped = false;
        member->waypoint_count = 0;
        reset_detour(member);
        member->is_reorienting = false;
        member->reach = member->unit_type->radius;
        if (member->reach < MIN_FORMATION_REACH_METERS)
            member->reach = MIN_FORMATION_REACH_METERS;
        member->facing = facing;
    }
}


// `set_start_offsets` stores how far each member stands from its slot at the start. With
// these offsets, the target slots start on the members and only then move into the formation.
static void set_start_offsets(const Squad *squad) {
    Unit *members = &units[squad->first_unit_index];
    for (int member_index = 0; member_index < squad->unit_count; member_index++) {
        Unit *member = &members[member_index];
        V2 forward;
        V2 slot = get_slot(squad, member, &forward);
        member->start_offset = sub(member->position, slot);
    }
}


// `apply_reverse` copies the squad reverse state to the members. Reversing members park facing
// away from the final facing, and first turn on the spot until their rear points to the target.
static void apply_reverse(const Squad *squad, V2 facing) {
    Unit *members = &units[squad->first_unit_index];
    for (int member_index = 0; member_index < squad->unit_count; member_index++) {
        Unit *member = &members[member_index];
        member->is_reversing = squad->is_reversing;
        member->is_aligning_to_reverse = squad->is_reversing;
        if (squad->is_reversing)
            member->facing = mul(facing, -1);
    }
}


// `start_anchor_on_tail` puts the anchor back at the old anchor position: on the nearest route
// point within the tail length plus a margin. Without the window end, a later route part that
// passes near the anchor could be picked. TODO: confirm the margin size.
static void start_anchor_on_tail(Squad *squad) {
    float window_end = squad->reroute_tail_meters + TAIL_ANCHOR_WINDOW_METERS;
    float start_distance = project_onto_route(squad, squad->reroute_anchor, 0, window_end);
    squad->anchor_distance = start_distance;
    squad->anchor_start_distance = start_distance;
}


// `project_members_onto_tail` sets the route progress of each member to its nearest route
// point up to `TAIL_PROGRESS_AHEAD_METERS` past the anchor. Otherwise, all members would start
// at progress 0 at the tail start, where only the rearmost member stands.
static void project_members_onto_tail(const Squad *squad) {
    float window_end = squad->anchor_distance + TAIL_PROGRESS_AHEAD_METERS;
    Unit *members = &units[squad->first_unit_index];
    for (int member_index = 0; member_index < squad->unit_count; member_index++) {
        Unit *member = &members[member_index];
        member->route_progress = project_onto_route(squad, member->position, 0, window_end);
    }
}


// `finish_formation_set_up` completes the set-up on the final route: it resets the anchor
// (to the old anchor position on a re-route tail), assigns the member slots, and lays out the
// lanes.
void finish_formation_set_up(Squad *squad, const float *parking_positions, V2 facing) {
    // The members are measured again, since this step can run later than the route preparation
    // (threaded set-ups). Reusing the earlier measurement could change results.
    float max_radius;
    float full_speed_min_radius;
    V2 center;
    measure_members(squad, &max_radius, &full_speed_min_radius, &center);
    measure_route_distances(squad);
    reset_squad_motion(squad, facing, full_speed_min_radius);
    if (squad->has_reroute_tail)
        start_anchor_on_tail(squad);

    V2 parking_offsets[MAX_MEMBERS];
    int permutation[MAX_MEMBERS];
    match_parking_positions(squad, parking_positions, facing, parking_offsets, permutation);
    assign_slots(squad, parking_positions, parking_offsets, permutation, max_radius, facing);
    if (squad->has_reroute_tail)
        project_members_onto_tail(squad);
    squad->has_reroute_tail = false;
    apply_reverse(squad, facing);
    squad->is_in_column = false;
    squad->is_reforming = false;

    // The start offsets come last, because they depend on the slots and lanes.
    if (is_smooth_driving_on)
        set_up_lanes(squad, max_radius);
    set_start_offsets(squad);
}


// `compute_slot_cost` returns the cost of a member taking a slot, from their route
// coordinates. Sideways distance costs more than distance along the route. TODO: confirm the
// reason for the weight.
static float compute_slot_cost(V2 member, V2 slot) {
    float dy = member.y - slot.y;
    float dx = member.x - slot.x;
    float dy_squared = dy * dy;
    float weighted_dx_squared = SWAP_SIDE_WEIGHT * dx * dx;
    return dy_squared + weighted_dx_squared;
}


// `measure_swap_coordinates` returns the route coordinates of each member and of its slot,
// without the start offsets.
static void measure_swap_coordinates(const Squad *squad, V2 *member_coordinates,
                                     V2 *slot_coordinates) {
    const Unit *members = &units[squad->first_unit_index];
    for (int member_index = 0; member_index < squad->unit_count; member_index++) {
        const Unit *member = &members[member_index];
        V2 forward;
        V2 slot = get_slot(squad, member, &forward);
        member_coordinates[member_index] = get_route_coordinates(squad, member->position);
        slot_coordinates[member_index] = get_route_coordinates(squad, slot);
    }
}

// `hand_over_slots` moves the slot data between members: member `i` takes the slot that member
// `best_permutation[i]` held. The old slots are copied first; otherwise, a member could receive
// a slot that was already overwritten in this pass.
static void hand_over_slots(Squad *squad, const int *best_permutation) {
    typedef struct {
        V2 slot_position;
        V2 parking_position;
        float anchor_to_slot_distance;
        int column_position;
    } Slot;
    Slot slots[MAX_MEMBERS];
    Unit *members = &units[squad->first_unit_index];
    int member_count = squad->unit_count;
    for (int member_index = 0; member_index < member_count; member_index++) {
        const Unit *member = &members[member_index];
        slots[member_index] = (Slot){
            .slot_position = member->slot_position,
            .parking_position = member->parking_position,
            .anchor_to_slot_distance = member->anchor_to_slot_distance,
            .column_position = member->column_position,
        };
    }

    for (int member_index = 0; member_index < member_count; member_index++) {
        Unit *member = &members[member_index];
        int slot_index = best_permutation[member_index];
        member->slot_position = slots[slot_index].slot_position;
        member->parking_position = slots[slot_index].parking_position;
        member->anchor_to_slot_distance = slots[slot_index].anchor_to_slot_distance;
        member->column_position = slots[slot_index].column_position;
    }
    squad->swap_count++;
}


// `compute_catch_up_cost` estimates how far a member must drive to reach a slot, from their
// route coordinates. A slot behind the member costs only the sideways distance, because the
// formation advance brings that slot to the member.
static float compute_catch_up_cost(V2 member, V2 slot) {
    float dy = slot.y - member.y;
    float dx = slot.x - member.x;
    if (dy <= 0)
        return fabsf(dx);
    return hypotf(dy, dx);
}


// `find_reforming_permutation` finds the member-to-slot assignment with the smallest largest
// cost, which brings the last member to its slot soonest. Ties go to the smallest sum of
// squared costs. The caller limits the squad size, as all permutations are tried.
static void find_reforming_permutation(float costs[][MAX_MEMBERS], int member_count,
                                       int *best_permutation, float *best_max_cost) {
    int permutation[MAX_MEMBERS];
    for (int member_index = 0; member_index < member_count; member_index++)
        permutation[member_index] = member_index;
    float best_sum_squared = LARGE_VALUE;
    *best_max_cost = LARGE_VALUE;
    do {
        float max_cost = 0;
        float sum_squared = 0;
        for (int member_index = 0; member_index < member_count; member_index++) {
            float cost = costs[member_index][permutation[member_index]];
            max_cost = fmaxf(max_cost, cost);
            sum_squared += cost * cost;
        }

        bool is_better = max_cost < *best_max_cost;
        bool is_tie = max_cost == *best_max_cost;
        if (is_better || (is_tie && sum_squared < best_sum_squared)) {
            *best_max_cost = max_cost;
            best_sum_squared = sum_squared;
            memcpy(best_permutation, permutation, sizeof(int) * member_count);
        }
    } while (advance_permutation(permutation, member_count));
}


// `swap_slots_for_reforming` reassigns slots while the squad spreads from a column back into
// lanes, to bring the last member into place soonest. A forced swap, right after the column
// ends, takes any better assignment; later swaps need a minimum saving.
static void swap_slots_for_reforming(Squad *squad, bool is_forced) {
    int member_count = squad->unit_count;
    V2 member_coordinates[MAX_MEMBERS];
    V2 slot_coordinates[MAX_MEMBERS];
    measure_swap_coordinates(squad, member_coordinates, slot_coordinates);
    float costs[MAX_MEMBERS][MAX_MEMBERS];
    for (int member_index = 0; member_index < member_count; member_index++) {
        V2 member_at = member_coordinates[member_index];
        for (int slot_index = 0; slot_index < member_count; slot_index++) {
            V2 slot_at = slot_coordinates[slot_index];
            costs[member_index][slot_index] = compute_catch_up_cost(member_at, slot_at);
        }
    }

    // The current assignment is the identity, on the diagonal of `costs`.
    float current_max = 0;
    for (int member_index = 0; member_index < member_count; member_index++)
        current_max = fmaxf(current_max, costs[member_index][member_index]);
    int best_permutation[MAX_MEMBERS];
    float best_max = 0;
    find_reforming_permutation(costs, member_count, best_permutation, &best_max);
    float min_saving = SWAP_MIN_SAVING_FRACTION * current_max;
    bool is_saving_enough = best_max <= current_max - min_saving;
    bool is_change = false;
    for (int member_index = 0; member_index < member_count; member_index++)
        is_change = is_change || best_permutation[member_index] != member_index;
    if (is_change && (is_forced || is_saving_enough))
        hand_over_slots(squad, best_permutation);
}


// `swap_slots_by_distance` reassigns slots to the smallest total cost when that saves enough.
// In the end section, the cost is the squared distance to each parking position, and the swap
// happens once and without a minimum saving. Elsewhere, it is `compute_slot_cost()`.
static void swap_slots_by_distance(Squad *squad, bool is_end_section) {
    int member_count = squad->unit_count;
    Unit *members = &units[squad->first_unit_index];
    float costs[MAX_MEMBERS][MAX_MEMBERS];
    if (is_end_section) {
        for (int member_index = 0; member_index < member_count; member_index++) {
            V2 member_at = members[member_index].position;
            for (int slot_index = 0; slot_index < member_count; slot_index++) {
                V2 to_parking = sub(members[slot_index].parking_position, member_at);
                costs[member_index][slot_index] = length_squared(to_parking);
            }
        }
    } else {
        V2 member_coordinates[MAX_MEMBERS];
        V2 slot_coordinates[MAX_MEMBERS];
        measure_swap_coordinates(squad, member_coordinates, slot_coordinates);
        for (int member_index = 0; member_index < member_count; member_index++) {
            V2 member_at = member_coordinates[member_index];
            for (int slot_index = 0; slot_index < member_count; slot_index++) {
                V2 slot_at = slot_coordinates[slot_index];
                costs[member_index][slot_index] = compute_slot_cost(member_at, slot_at);
            }
        }
    }

    // The current assignment is the identity, on the diagonal of `costs`. Small savings are
    // ignored; otherwise, members could trade slots back and forth. TODO: confirm the reason.
    float current_cost = 0;
    for (int member_index = 0; member_index < member_count; member_index++)
        current_cost += costs[member_index][member_index];
    float best_cost = current_cost;
    int best_permutation[MAX_MEMBERS];
    find_best_permutation(costs, member_count, &best_cost, best_permutation);
    float fraction_saving = SWAP_MIN_SAVING_FRACTION * current_cost;
    float min_saving = fmaxf(SWAP_MIN_SAVING_SQUARED, fraction_saving);
    if (is_end_section)
        squad->has_final_swap = true;
    else if (best_cost > current_cost - min_saving)
        return;
    hand_over_slots(squad, best_permutation);
}


// `is_swap_due` counts down the swap timer and returns true when a swap check is due. It
// restarts the timer for each due check.
static bool is_swap_due(Squad *squad, bool is_end_section) {
    // No swaps while the start offsets fade out, since the slots are not in formation yet.
    // In the end section, only one final swap is checked, whatever the timer.
    squad->swap_seconds -= tick_seconds;
    bool is_too_early = get_anchor_travel(squad) < START_BLEND_METERS || squad->swap_seconds > 0;
    if (is_end_section)
        is_too_early = squad->has_final_swap;
    if (is_too_early)
        return false;
    squad->swap_seconds = SWAP_INTERVAL_SECONDS;
    return true;
}


// `swap_slots` checks whether members should trade slots, on the swap timer, or at once when
// the squad has just left a column. Swaps need `--smoothdriving`.
static void swap_slots(Squad *squad, bool has_left_column) {
    int member_count = squad->unit_count;
    bool is_swappable = member_count >= 2 && member_count <= MAX_SWAP_MEMBERS;
    if (!is_smooth_driving_on || !is_swappable)
        return;

    // Leaving a column in the end section triggers no swap.
    float remaining = squad->route_length - squad->anchor_distance;
    bool is_end_section = remaining <= END_BLEND_METERS;
    bool is_due = !is_end_section;
    if (!has_left_column)
        is_due = is_swap_due(squad, is_end_section);
    if (!is_due)
        return;
    if (squad->is_reforming && !is_end_section)
        swap_slots_for_reforming(squad, has_left_column);
    else
        swap_slots_by_distance(squad, is_end_section);
}


// `measure_lag` returns how far the most lagging member is behind its target slot, measured
// along the formation direction. Members ahead of their slots count as no lag.
static float measure_lag(const Squad *squad) {
    float lag = 0;
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *unit = &units[unit_index];
        V2 forward;
        V2 target = get_target_slot(squad, unit, &forward);
        V2 to_target = sub(target, unit->position);
        lag = fmaxf(lag, dot(to_target, forward));
    }
    return lag;
}


// `get_lag_factor` returns the anchor speed share for small lags. It falls linearly with the
// lag, and stays at its lowest value beyond `LAG_SLOWDOWN_METERS`.
static float get_lag_factor(float lag) {
    float lag_fraction = fminf(1, lag / LAG_SLOWDOWN_METERS);
    return 1 - LAG_SLOWDOWN_FRACTION * lag_fraction;
}


// `wait_for_laggards` slows the anchor down for large lags, and returns the new speed. The
// speed share falls from 1 to `CRAWL_FRACTION`, then drops to 0:
//
//   1      ------.
//                 \
//   crawl           '-----.
//   0                     '------
//          +-----+--+-----+-----> lag
//          0     A  B     C
//
//   A = lag_wait_meters, B = A + (1 - CRAWL_FRACTION) * LAG_WAIT_RANGE_METERS,
//   C = LAG_STOP_METERS
//
static float wait_for_laggards(Squad *squad, float lag, float speed) {
    float lag_wait_meters = get_tuning(squad->unit_type)->lag_wait_meters;
    squad->ignore_lag_seconds -= tick_seconds;
    if (squad->ignore_lag_seconds <= 0 && lag > lag_wait_meters) {
        float factor = 0;
        if (lag <= LAG_STOP_METERS) {
            float slowdown = 1 - (lag - lag_wait_meters) / LAG_WAIT_RANGE_METERS;
            factor = fmaxf(CRAWL_FRACTION, slowdown);
        }
        speed *= factor;
    }

    // A member that cannot catch up would hold the squad forever. After a long wait, the lag
    // is therefore ignored for a while.
    if (speed < ANCHOR_STILL_SPEED)
        squad->waited_seconds += tick_seconds;
    else
        squad->waited_seconds = 0;
    if (squad->waited_seconds > STUCK_WAIT_SECONDS) {
        squad->ignore_lag_seconds = IGNORE_LAG_SECONDS;
        squad->waited_seconds = 0;
    }
    return speed;
}


// `update_column_formation` switches the squad into a column where the lanes are too narrow,
// and back when they are wide enough again. `column_depth` is the largest column spacing, and
// `y_min` and `y_max` the smallest and largest forward slot offsets.
static void update_column_formation(Squad *squad, float column_depth, float y_min, float y_max) {
    float anchor_distance = squad->anchor_distance;
    float column_rear = anchor_distance - column_depth - END_MARGIN_METERS;

    // Infantry squads keep their shape everywhere and never form a column.
    bool is_square_kept = is_infantry_type(squad->unit_type);
    if (!is_smooth_driving_on || is_square_kept)
        return;

    // Leaving the column needs free lanes over the whole column and further ahead than
    // entering it. This hysteresis keeps the squad from switching back and forth.
    float front = anchor_distance + y_max;
    if (!squad->is_in_column) {
        float rear = anchor_distance + y_min - END_MARGIN_METERS;
        squad->is_in_column = !do_lanes_fit(squad, rear, front + END_MARGIN_METERS);
    } else {
        float column_front = front + COLUMN_LEAVE_AHEAD_METERS;
        squad->is_in_column = !do_lanes_fit(squad, column_rear, column_front);
    }
}

// `advance_anchor` limits the anchor speed by the slowest member, the member lag, the braking
// distance left to the route end, and the coordination speed cap. Reversing squads do not swap
// slots or wait for lagging members.
void advance_anchor(Squad *squad) {
    bool is_keeping_formation = !squad->is_reversing;
    if (is_keeping_formation)
        swap_slots(squad, false);

    // Measure the slowest member, the lowest friction, and the formation depth.
    float v_top = LARGE_VALUE;                  // top speed of the slowest member
    float friction = LARGE_VALUE;
    float column_depth = 0;
    float y_min = 0;                            // smallest forward slot offset
    float y_max = 0;                            // largest forward slot offset
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *unit = &units[unit_index];
        v_top = fminf(v_top, unit->top_speed);
        friction = fminf(friction, unit->unit_type->friction);
        column_depth = fmaxf(column_depth, get_anchor_to_slot_distance(squad, unit));
        y_min = fminf(y_min, unit->slot_position.y);
        y_max = fmaxf(y_max, unit->slot_position.y);
    }

    // Leaving a column starts the reforming into lanes, with an immediate slot swap.
    float anchor_distance = squad->anchor_distance;
    bool was_in_column = squad->is_in_column;
    update_column_formation(squad, column_depth, y_min, y_max);
    bool has_left_column = was_in_column && !squad->is_in_column;
    if (has_left_column && is_keeping_formation) {
        squad->is_reforming = true;
        swap_slots(squad, true);
    }

    // The reforming ends once the members are close to their slots, or in a new column.
    float lag = measure_lag(squad);
    bool is_lag_small = lag <= get_tuning(squad->unit_type)->lag_wait_meters;
    if (squad->is_reforming && (is_lag_small || squad->is_in_column))
        squad->is_reforming = false;
    float waited_lag = 0;
    if (is_smooth_driving_on && is_keeping_formation)
        waited_lag = lag;

    // `v_stop` is the speed from which the anchor can still stop at the route end, from
    // v^2 = 2 a d with the deceleration `a` taken as a share of the friction.
    float speed = v_top * get_lag_factor(waited_lag);
    float remaining = squad->route_length - anchor_distance;
    float twice_deceleration = 2 * END_DECELERATION_FRACTION * friction;
    float v_stop = sqrtf(twice_deceleration * remaining);
    speed = fminf(speed, v_stop);
    speed = wait_for_laggards(squad, waited_lag, speed);
    speed = fminf(speed, squad->speed_cap);
    squad->anchor_speed = speed;
    squad->anchor_distance = fminf(squad->route_length, anchor_distance + speed * tick_seconds);
}
