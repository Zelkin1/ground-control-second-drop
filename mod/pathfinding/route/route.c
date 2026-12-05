#include <string.h>

#include "sim.h"
#include "formation.h"

// This file computes the route geometry for formations: points and directions along the squad
// route, and free distances beside it. It also shortens the route found by the path search and
// fits its start to the squad.

#define MIN_CHORD_LENGTH_SQUARED 1.0f             // shorter chords give the segment direction
#define CELL_SKIP_MARGIN_METERS 0.01              // cell bounds shrink by this before probes skip
#define CORNER_CUT_STEPS 6                        // bisection steps, precise to 1/64 of a segment
#define CENTERED_SEARCH_BUDGET 500                // node expansions for each search direction
#define CENTERED_SEARCH_TOLERANCE_METERS 0        // the search must reach the destination itself
#define CENTERED_ROUTE_MIN_GAIN_METERS 10.0f         // least length saving that replaces the route
#define FORMATION_DIRECTION_SPAN_METERS 10.0f        // chord reach ahead of and behind the point
#define LEAD_IN_STEP_RADIANS (PI / 4)                // largest turn angle between lead-in points
#define LEAD_IN_MIN_SWEEP_RADIANS 0.2f               // smaller turns get no lead-in arc
#define LEAD_IN_MAX_POINTS 8                         // a full turn of 2 * PI in steps of PI / 4

// A ray that `route_measure_free_distance()` marches along. `inverse_x` and `inverse_y` hold
// 1 / `direction` per axis, or 0 when that direction component is 0.
typedef struct {
    V2 start;
    V2 direction;
    double inverse_x;
    double inverse_y;
} Ray;


// `route_get_point()` returns the point at `distance` along the route, clamped to the route
// ends, and writes the direction of the route segment that holds it to `direction`.
V2 route_get_point(const Squad *squad, float distance, V2 *direction) {
    int end_index = 1;
    while (end_index < squad->route_count - 1 && distance > squad->route_distance[end_index])
        end_index++;
    int start_index = end_index - 1;

    V2 from = squad->route[start_index];
    V2 segment = sub(squad->route[end_index], from);
    float d_start = squad->route_distance[start_index];        // route distance at segment start
    float length = squad->route_distance[end_index] - d_start;
    float fraction;

    // A segment of almost zero length has no direction of its own; it would divide by zero.
    if (length > ROUTE_EPSILON_METERS) {
        *direction = mul(segment, 1 / length);
        fraction = (distance - d_start) / length;
    } else {
        *direction = squad->final_facing;
        fraction = 1;
    }
    float clamped_fraction = clamp_float(fraction, 0, 1);
    return add(from, mul(segment, clamped_fraction));
}


// `route_get_extended_point()` works like `route_get_point()`, but continues the route in a
// straight line before its start and after its end, along the first and last segments.
V2 route_get_extended_point(const Squad *squad, float distance, V2 *direction) {
    V2 point = route_get_point(squad, distance, direction);
    if (distance < 0)
        return add(point, mul(*direction, distance));
    if (distance > squad->route_length)
        return add(point, mul(*direction, distance - squad->route_length));
    return point;
}


// `route_get_formation_direction()` returns the direction of the chord between the route points
// `FORMATION_DIRECTION_SPAN_METERS` behind and ahead of `distance`. The direction then changes
// gradually through route corners instead of at once.
V2 route_get_formation_direction(const Squad *squad, float distance) {
    V2 segment_direction;
    V2 unused;
    route_get_point(squad, distance, &segment_direction);
    float d_ahead = distance + FORMATION_DIRECTION_SPAN_METERS;         // chord end distance
    float d_behind = distance - FORMATION_DIRECTION_SPAN_METERS;        // chord start distance
    V2 ahead = route_get_point(squad, d_ahead, &unused);
    V2 behind = route_get_point(squad, d_behind, &unused);
    V2 chord = sub(ahead, behind);

    // Both chord ends clamp to the same route end once `distance` is far past it, and on very
    // short routes; such a chord would have no usable direction.
    return get_direction(chord, MIN_CHORD_LENGTH_SQUARED, segment_direction);
}


// `limit_to_cell_axis()` narrows the ray interval [`from`, `to`] to the distances where the
// ray coordinate on one axis stays inside cell `cell`. `step` is the direction component on
// that axis, and `inverse_step` is 1 / `step`.
static void limit_to_cell_axis(float start, float step, double inverse_step, int cell,
                               double *from, double *to) {
    // The bounds shrink by a small margin. Otherwise a probe that lands on the cell border
    // could fall into the next cell by rounding, and that cell would be skipped untested.
    double low = cell * (double)GC_CELL_METERS + CELL_SKIP_MARGIN_METERS;
    double high = (cell + 1) * (double)GC_CELL_METERS - CELL_SKIP_MARGIN_METERS;

    // A ray parallel to this axis stays inside the cell bounds on it either always or never;
    // a negative `to` empties the interval.
    if (step == 0) {
        if (start < low || start > high)
            *to = -1;
        return;
    }

    double enter_side = step > 0 ? low : high;
    double leave_side = step > 0 ? high : low;
    double enter = (enter_side - start) * inverse_step;
    double leave = (leave_side - start) * inverse_step;
    if (enter > *from)
        *from = enter;
    if (leave < *to)
        *to = leave;
}


// `find_free_cell_skip()` returns how far the probe at `distance` can advance along `ray`. The
// probe cell was found passable; the step skips all later probes inside it and lands on the
// first probe beyond it.
static float find_free_cell_skip(const Ray *ray, int cell_x, int cell_y, float distance) {
    double from = 0;
    double to = LANE_MAX_DISTANCE_METERS;
    limit_to_cell_axis(ray->start.x, ray->direction.x, ray->inverse_x, cell_x, &from, &to);
    limit_to_cell_axis(ray->start.y, ray->direction.y, ray->inverse_y, cell_y, &from, &to);

    // `to` starts at `LANE_MAX_DISTANCE_METERS`. Probes beyond it get no cell skip, only single
    // steps or the clearance skip. TODO: confirm this cap is intended for longer rays.
    double next = distance + FREE_DISTANCE_STEP_METERS;
    if (next < from || next > to)
        return FREE_DISTANCE_STEP_METERS;
    int skips = (int)((to - distance) / FREE_DISTANCE_STEP_METERS);
    return (float)(skips + 1) * FREE_DISTANCE_STEP_METERS;
}


// `get_clearance_skip()` returns how far a probe in the given cell can advance: past every
// probe within the cell clearance. The map is known to be free up to that distance.
static float get_clearance_skip(int cell_x, int cell_y, int terrain_class) {
    float clearance = maps_get_clearance_meters(cell_x, cell_y, terrain_class);
    int free_probes = (int)(clearance / FREE_DISTANCE_STEP_METERS);
    return (float)(free_probes + 1) * FREE_DISTANCE_STEP_METERS;
}


// `get_inverse()` returns 1 / `value`, or 0 for 0. `limit_to_cell_axis()` never uses the 0.
static double get_inverse(float value) {
    if (value == 0)
        return 0;
    return 1.0 / value;
}


// `route_measure_free_distance()` returns the distance from `point` along the unit vector
// `direction` to the first cell that `terrain_class` cannot cross, or `max_distance` if there is
// none. The probes lie every `FREE_DISTANCE_STEP_METERS`, and the result is a multiple of that
// step. Probes that free cells or the clearance field show to be passable are skipped.
float route_measure_free_distance(V2 point, V2 direction, int terrain_class, float max_distance) {
    Ray ray = {
        .start = point,
        .direction = direction,
        .inverse_x = get_inverse(direction.x),
        .inverse_y = get_inverse(direction.y),
    };
    float d = 0;        // probe distance from `point`
    while (d < max_distance) {
        V2 probe = add(point, mul(direction, d));
        int cell_x;
        int cell_y;

        // Points off the map read as `GC_CELL_OUTSIDE`, above every terrain class; the
        // function returns before it would use the unset cell coordinates.
        if (gc_get_cell_and_coordinates_at(probe.x, probe.y, &cell_x, &cell_y) > terrain_class)
            return d;
        float cell_skip = find_free_cell_skip(&ray, cell_x, cell_y, d);
        float clearance_skip = get_clearance_skip(cell_x, cell_y, terrain_class);
        d += fmaxf(cell_skip, clearance_skip);
    }
    return max_distance;
}


// `route_measure_points_length()` returns the length of the polyline through `points`.
float route_measure_points_length(const V2 *points, int point_count) {
    float length = 0;
    for (int point_index = 1; point_index < point_count; point_index++)
        length += len(sub(points[point_index], points[point_index - 1]));
    return length;
}


// `route_is_band_clear()` tests whether a band of `half_width` on each side of the segment from
// `from` to `to` is passable. It tests three lines only: the segment and its two parallels at
// the band edges.
bool route_is_band_clear(V2 from, V2 to, float half_width, int terrain_class) {
    V2 line = sub(to, from);
    float length = len(line);
    if (length < ROUTE_EPSILON_METERS)
        return true;
    V2 right_offset = mul(get_right(line), half_width / length);
    V2 left_from = sub(from, right_offset);
    V2 left_to = sub(to, right_offset);
    V2 right_from = add(from, right_offset);
    V2 right_to = add(to, right_offset);

    if (!maps_is_line_clear(from, to, terrain_class))
        return false;
    if (!maps_is_line_clear(right_from, right_to, terrain_class))
        return false;
    return maps_is_line_clear(left_from, left_to, terrain_class);
}


// `cut_corners()` moves each inner route corner along its outgoing segment, as far as the band
// from the previous corner stays clear. Bisection finds that point.
//
//   before ------- corner
//                    |
//                    x    <- new corner: farthest clear point on the segment
//                    |
//                  after
//
static void cut_corners(Squad *squad, float max_radius, int terrain_class) {
    float half_width =
        max_radius + formation_get_tuning(squad->unit_type)->corner_cut_margin_meters;
    for (int corner_index = 1; corner_index < squad->route_count - 1; corner_index++) {
        // `before` is the previous corner after its own cut.
        V2 before = squad->route[corner_index - 1];
        V2 corner = squad->route[corner_index];
        V2 after = squad->route[corner_index + 1];
        V2 segment = sub(after, corner);
        float clear_fraction = 0;
        float blocked_fraction = 1;
        for (int step_index = 0; step_index < CORNER_CUT_STEPS; step_index++) {
            float middle = (clear_fraction + blocked_fraction) / 2;
            V2 point = add(corner, mul(segment, middle));
            if (route_is_band_clear(before, point, half_width, terrain_class))
                clear_fraction = middle;
            else
                blocked_fraction = middle;
        }
        squad->route[corner_index] = add(corner, mul(segment, clear_fraction));
    }
}


// `route_shorten()` removes route points that the squad can pass by: from each kept point, it
// jumps to the farthest later point with a clear band of `max_radius` on each side. Then it
// cuts the remaining corners with `cut_corners()`.
void route_shorten(Squad *squad, float max_radius, int terrain_class) {
    int last_index = squad->route_count - 1;
    int kept_count = 1;
    int from_index = 0;

    // The kept points are written over the route in place; the write index never passes the
    // read index.
    while (from_index < last_index) {
        V2 from = squad->route[from_index];
        int to_index = last_index;
        while (to_index > from_index + 1) {
            V2 to = squad->route[to_index];
            if (route_is_band_clear(from, to, max_radius, terrain_class))
                break;
            to_index--;
        }
        squad->route[kept_count] = squad->route[to_index];
        kept_count++;
        from_index = to_index;
    }
    squad->route_count = kept_count;
    cut_corners(squad, max_radius, terrain_class);
}


// `can_start_route_at()` tests whether `point` is passable and has a clear line to the next
// route point.
static bool can_start_route_at(V2 point, V2 next_point, int terrain_class) {
    bool is_passable = gc_get_cell_at(point.x, point.y) <= terrain_class;
    return is_passable && maps_is_line_clear(point, next_point, terrain_class);
}


// `route_try_start_at()` moves the route start to `point` when `can_start_route_at()` accepts it.
bool route_try_start_at(Squad *squad, V2 point, int terrain_class) {
    if (!can_start_route_at(point, squad->route[1], terrain_class))
        return false;
    squad->route[0] = point;
    return true;
}


// `route_move_start()` moves the route start to the point that relates to the squad `center`
// as the route end relates to the mean parking position, with the formation turned along the
// first route segment. If that point cannot start the route, it tries `center` itself, and
// otherwise keeps the old start.
void route_move_start(Squad *squad, const float *parking_positions, V2 facing, V2 center,
                      int terrain_class) {
    // Mean parking offset from the route end, in the frame of the final `facing`.
    V2 end = squad->route[squad->route_count - 1];
    V2 mean_offset = v2(0, 0);
    float mean_weight = 1.0f / (float)squad->unit_count;
    for (int parking_index = 0; parking_index < squad->unit_count; parking_index++) {
        V2 offset = sim_get_parking_offset(parking_positions, parking_index, end, facing);
        mean_offset = add(mean_offset, mul(offset, mean_weight));
    }

    // The same offset, turned along the first segment, places the start behind `center`.
    V2 next_point = squad->route[1];
    V2 first_direction = get_direction(sub(next_point, center), LENGTH_SQUARED_EPSILON, facing);
    V2 best_fit = sub(center, get_map_offset(mean_offset, first_direction));
    if (can_start_route_at(best_fit, next_point, terrain_class))
        squad->route[0] = best_fit;
    else if (can_start_route_at(center, next_point, terrain_class))
        squad->route[0] = center;
}


// `wrap_angle()` returns `angle` wrapped into [0, 2 * PI).
static float wrap_angle(float angle) {
    float wrapped = fmodf(angle, 2 * PI);
    if (wrapped < 0)
        wrapped += 2 * PI;
    return wrapped;
}


// `get_turn_center()` returns the center of the turn circle through `start`, tangent to
// `motion_direction`. A `side` of 1 puts it to the left of the motion, and -1 to the right,
// with left and right as returned by `get_right()`.
static V2 get_turn_center(V2 start, V2 motion_direction, float turn_radius, float side) {
    V2 left = v2(-motion_direction.y, motion_direction.x);
    return add(start, mul(left, side * turn_radius));
}


// `find_lead_in_points()` fills `points` with the arc on the turn circle that leaves `start`
// along `motion_direction` and ends where the tangent line from the circle reaches
// `next_point`. It returns the point count, or 0 when there is no tangent or the turn is small.
//
//   start ---> motion_direction
//          `.
//            `. arc on the turn circle
//              x  <- tangent point: last lead-in point
//               \
//                next_point
//
static int find_lead_in_points(V2 start, V2 motion_direction, V2 next_point, float turn_radius,
                               float side, V2 *points) {
    V2 center = get_turn_center(start, motion_direction, turn_radius, side);
    V2 q = sub(next_point, center);        // vector from the turn center to `next_point`
    float q_length = len(q);

    // A point inside the circle has no tangent line through it.
    if (q_length <= turn_radius)
        return 0;

    // Angles around `center`: `a_start` of the route start, `a_tangent` of the tangent point.
    float a_start = atan2f(start.y - center.y, start.x - center.x);
    float a_tangent = atan2f(q.y, q.x) - side * acosf(turn_radius / q_length);
    float sweep = wrap_angle(side * (a_tangent - a_start));
    if (sweep < LEAD_IN_MIN_SWEEP_RADIANS)
        return 0;

    // Equal angle steps; the arc start is already the route start, and the last point is the
    // tangent point.
    int count = (int)ceilf(sweep / LEAD_IN_STEP_RADIANS);
    for (int point_index = 0; point_index < count; point_index++) {
        float a =
            a_start + side * sweep * (float)(point_index + 1) / (float)count;        // point angle
        V2 radial = v2(cosf(a), sinf(a));        // unit vector from the center at angle `a`
        points[point_index] = add(center, mul(radial, turn_radius));
    }
    return count;
}


// `route_add_lead_in_points()` inserts a turn arc after the route start. The route then leaves
// along the current `motion_direction` of the squad instead of turning sharply at its start. The
// arc is added only if it fits in the route and its whole band of `max_radius` is clear.
void route_add_lead_in_points(Squad *squad, V2 motion_direction, float turn_radius,
                              float max_radius, int terrain_class) {
    if (squad->route_count < 2)
        return;

    // Turn toward the side of the next point, unless that point lies inside the turn circle
    // there and only the longer turn the other way can reach it.
    V2 start = squad->route[0];
    V2 next_point = squad->route[1];
    float side = 1;
    if (det2(motion_direction, sub(next_point, start)) < 0)
        side = -1;
    V2 first_center = get_turn_center(start, motion_direction, turn_radius, side);
    if (len(sub(next_point, first_center)) <= turn_radius)
        side = -side;

    V2 points[LEAD_IN_MAX_POINTS];
    int count =
        find_lead_in_points(start, motion_direction, next_point, turn_radius, side, points);
    bool has_room = count > 0 && squad->route_count + count <= MAX_WAYPOINTS;
    if (!has_room)
        return;

    // Test the band along the arc and from the tangent point on to the next point.
    bool is_clear = route_is_band_clear(start, points[0], max_radius, terrain_class);
    for (int point_index = 1; point_index < count && is_clear; point_index++)
        is_clear = route_is_band_clear(points[point_index - 1], points[point_index], max_radius,
                                       terrain_class);
    is_clear =
        is_clear && route_is_band_clear(points[count - 1], next_point, max_radius, terrain_class);
    if (!is_clear)
        return;

    // Insert the arc after the start. `lead_in_point_count` lets the smoothing keep the arc out
    // of bend widening.
    size_t moved_bytes = (size_t)(squad->route_count - 1) * sizeof(V2);
    memmove(&squad->route[1 + count], &squad->route[1], moved_bytes);
    memcpy(&squad->route[1], points, (size_t)count * sizeof(V2));
    squad->route_count += count;
    squad->lead_in_point_count = count;
}


// `route_take_shorter_centered()` searches a new path from the squad `center` instead of the
// current route start, prepares it like the current route, and takes it if it is at least
// `CENTERED_ROUTE_MIN_GAIN_METERS` shorter.
void route_take_shorter_centered(Squad *squad, const float *parking_positions, V2 facing,
                                 V2 center, float max_radius, int terrain_class,
                                 float corner_gap) {
    // A backward search, from the destination toward `center`, follows a failed or unfinished
    // forward search. TODO: confirm in which cases it finds a path.
    GcRequest search;
    gc_init_request(&search);
    V2 end = squad->destination;
    gc_start_search(&search, GC_SEARCH_FORWARD, center.x, center.y, end.x, end.y, terrain_class,
                    corner_gap, CENTERED_SEARCH_TOLERANCE_METERS);
    bool is_found = gc_update_search(&search, CENTERED_SEARCH_BUDGET) == GC_SEARCH_FOUND;
    if (!is_found) {
        gc_start_search(&search, GC_SEARCH_BACKWARD, center.x, center.y, end.x, end.y,
                        terrain_class, corner_gap, CENTERED_SEARCH_TOLERANCE_METERS);
        is_found = gc_update_search(&search, CENTERED_SEARCH_BUDGET) == GC_SEARCH_FOUND;
    }
    // One waypoint stays free for `center`. It goes in front of the path.
    int count = 0;
    if (is_found)
        count = gc_get_path(&search, sim_path_points, MAX_WAYPOINTS - 1);
    gc_free_request(&search);
    if (count <= 0)
        return;

    // The candidate copy of the squad is static. TODO: confirm that this keeps the large `Squad`
    // off the stack. Two threads that ran this function at once would overwrite each other's
    // candidate.
    static Squad candidate;
    candidate = *squad;
    candidate.route[0] = center;
    for (int point_index = 0; point_index < count; point_index++)
        candidate.route[point_index + 1] = sim_get_pair_point(sim_path_points, point_index);
    candidate.route_count = count + 1;
    route_move_start(&candidate, parking_positions, facing, center, terrain_class);
    route_shorten(&candidate, max_radius, terrain_class);

    // Only a clear saving replaces the route.
    float length = route_measure_points_length(squad->route, squad->route_count);
    float candidate_length = route_measure_points_length(candidate.route, candidate.route_count);
    float gain = length - candidate_length;
    if (gain < CENTERED_ROUTE_MIN_GAIN_METERS)
        return;
    size_t route_bytes = (size_t)candidate.route_count * sizeof(V2);
    memcpy(squad->route, candidate.route, route_bytes);
    squad->route_count = candidate.route_count;
}
