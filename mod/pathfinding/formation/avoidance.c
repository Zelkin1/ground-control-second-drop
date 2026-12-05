// This file steers units clear of each other with ORCA (optimal reciprocal collision avoidance,
// van den Berg et al. 2011), following the RVO2 library. Each nearby unit adds a half-plane of
// permitted velocities, and a small linear program picks the permitted velocity nearest to the
// preferred one.

#include "sim.h"
#include "formation.h"

#define ORCA_HORIZON_SECONDS 2.0f              // later collisions are ignored
#define ORCA_MAX_LINES 64                      // most units avoided at once
#define MEMBER_AVOID_RANGE_METERS 2.0f         // largest body gap between avoided members
#define SHARED_EFFORT 0.5f                     // share of avoidance taken from moving units
#define FULL_EFFORT 1.0f                       // share of avoidance taken from still units
#define PARALLEL_EPSILON 1e-5f                 // smaller line cross products count as parallel
#define LENGTH_EPSILON 1e-6f                   // shorter vectors have no usable direction
#define OVERLAP_METERS 0.01f                   // nearer unit centers count as coinciding
#define SPEED_TIME_CONSTANT_SECONDS 0.3f       // speed response while stepping aside
#define MIN_STEP_ASIDE_SPEED 1.0f              // slower ORCA velocities leave a stopped unit still

// A half-plane of permitted velocities. Permitted velocities lie to the left of `direction`
// (counterclockwise from it), and `direction` has unit length.
typedef struct {
    V2 point;
    V2 direction;
} Line;


// `get_line_violation` returns how far `velocity` lies outside the permitted side of `line`.
// Values of zero or less mean that the velocity is permitted.
static float get_line_violation(const Line *line, V2 velocity) {
    V2 from_velocity = sub(line->point, velocity);
    return det2(line->direction, from_velocity);
}


// `find_best_on_line` finds the velocity on line `line_index` that respects all earlier lines
// and the top speed, and returns false when there is none. It picks the point nearest to
// `preferred`, or with `is_direction_only`, the farthest point along `preferred`.
static bool find_best_on_line(const Line *lines, int line_index, float top_speed, V2 preferred,
                              bool is_direction_only, V2 *result) {
    // Points on the line are `point + t * direction`. The top speed circle limits `t` to an
    // interval, and the interval ends come from solving a quadratic equation.
    //
    //             .-'''''-.   top speed circle
    //   ---------+---------+-----> direction
    //          t_min     t_max
    //
    const Line *line = &lines[line_index];
    float proj = dot(line->point, line->direction);        // projection of `point`
    float p_squared = length_squared(line->point);
    float disc = proj * proj + top_speed * top_speed - p_squared;        // discriminant
    if (disc < 0)
        return false;
    float root = sqrtf(disc);
    float t_min = -proj - root;
    float t_max = -proj + root;

    // Each earlier line cuts the interval at the crossing of both lines. A parallel earlier
    // line either permits the whole line or none of it.
    for (int earlier_index = 0; earlier_index < line_index; earlier_index++) {
        const Line *earlier = &lines[earlier_index];
        float den = det2(line->direction, earlier->direction);                         // divisor
        float num = det2(earlier->direction, sub(line->point, earlier->point));        // dividend
        if (fabsf(den) <= PARALLEL_EPSILON) {
            if (num < 0)
                return false;
            continue;
        }
        float t_cross = num / den;
        if (den >= 0) {
            if (t_cross < t_max)
                t_max = t_cross;
        } else if (t_cross > t_min) {
            t_min = t_cross;
        }
        if (t_min > t_max)
            return false;
    }

    // Pick the point within the remaining interval.
    float t;
    if (is_direction_only) {
        float alignment = dot(preferred, line->direction);
        t = alignment > 0 ? t_max : t_min;
    } else {
        float t_preferred = dot(line->direction, sub(preferred, line->point));
        t = clamp_float(t_preferred, t_min, t_max);
    }
    *result = add(line->point, mul(line->direction, t));
    return true;
}


// `find_permitted_velocity` finds the velocity nearest to `preferred` that all lines permit,
// within the top speed. With `is_direction_only`, `preferred` is a unit direction, and the
// velocity farthest along it is picked instead. Returns the index of the first line that
// could not be met, or `line_count` on success; `result` then keeps the last valid velocity.
static int find_permitted_velocity(const Line *lines, int line_count, float top_speed,
                                   V2 preferred, bool is_direction_only, V2 *result) {
    if (is_direction_only)
        *result = mul(preferred, top_speed);
    else if (length_squared(preferred) > top_speed * top_speed)
        *result = mul(preferred, top_speed / len(preferred));
    else
        *result = preferred;

    // Add lines one at a time. When the current velocity breaks a new line, the new best
    // velocity lies on that line.
    for (int line_index = 0; line_index < line_count; line_index++) {
        if (get_line_violation(&lines[line_index], *result) <= 0)
            continue;
        V2 previous = *result;
        bool is_solved =
            find_best_on_line(lines, line_index, top_speed, preferred, is_direction_only, result);
        if (!is_solved) {
            *result = previous;
            return line_index;
        }
    }
    return line_count;
}


// `find_least_violating_velocity` handles crowds where no velocity meets all lines. Starting at
// `first_failed_index`, it updates `result` to the velocity with the smallest largest line
// violation, within the top speed.
static void find_least_violating_velocity(const Line *lines, int line_count,
                                          int first_failed_index, float top_speed, V2 *result) {
    // The array is static. This function is therefore unsafe to run on several threads at
    // once. TODO: confirm why it is static.
    static Line bisectors[ORCA_MAX_LINES];
    float worst = 0;
    for (int line_index = first_failed_index; line_index < line_count; line_index++) {
        // `first_failed_index` comes from `find_permitted_velocity()` and is never negative, but
        // the clang-tidy analyzer cannot prove it. NOLINTNEXTLINE(clang-analyzer-*)
        const Line *line = &lines[line_index];
        if (get_line_violation(line, *result) <= worst)
            continue;

        // Each earlier line gives a bisector: the velocities that break it and `line` by the
        // same amount. Earlier lines that point the same way as `line` give none.
        int count = 0;
        for (int other_index = 0; other_index < line_index; other_index++) {
            const Line *other = &lines[other_index];
            float det = det2(line->direction, other->direction);
            V2 point;
            if (fabsf(det) <= PARALLEL_EPSILON) {
                if (dot(line->direction, other->direction) > 0)
                    continue;
                point = mul(add(line->point, other->point), 0.5f);
            } else {
                V2 between = sub(line->point, other->point);
                float t = det2(other->direction, between) / det;
                point = add(line->point, mul(line->direction, t));
            }
            V2 turn = sub(other->direction, line->direction);
            V2 dir = mul(turn, 1 / len(turn));
            bisectors[count] = (Line){
                .point = point,
                .direction = dir,
            };
            count++;
        }

        // Move as far as the bisectors permit along the normal of `line`. The normal points
        // into the permitted side of `line`. Rounding errors could make this search fail; the
        // velocity then stays as it was.
        V2 previous = *result;
        V2 normal = v2(-line->direction.y, line->direction.x);
        bool is_direction_only = true;
        int failed_index = find_permitted_velocity(bisectors, count, top_speed, normal,
                                                   is_direction_only, result);
        if (failed_index < count)
            *result = previous;
        worst = get_line_violation(line, *result);
    }
}


// `get_velocity_from_cutoff_center` returns the relative velocity measured from the center of
// the cutoff disc. The velocity obstacle is cut off at `time_seconds`, where it ends in a disc
// centered at `relative_position / time_seconds`.
static V2 get_velocity_from_cutoff_center(V2 relative_position, V2 relative_velocity,
                                          float time_seconds) {
    V2 cutoff_center = mul(relative_position, 1 / time_seconds);
    return sub(relative_velocity, cutoff_center);
}


// `get_cutoff_correction` returns the line direction and the smallest relative velocity change
// that moves the relative velocity onto the edge of the cutoff disc. `from_center` is the
// relative velocity measured from the disc center.
static void get_cutoff_correction(V2 from_center, float cutoff_radius, V2 *direction,
                                  V2 *correction) {
    // A relative velocity exactly at the disc center would have no direction; any direction
    // works there, and (1, 0) is used.
    float w_length = len(from_center);
    V2 w_unit = v2(1, 0);
    if (w_length > LENGTH_EPSILON)
        w_unit = mul(from_center, 1 / w_length);
    *direction = v2(w_unit.y, -w_unit.x);
    *correction = mul(w_unit, cutoff_radius - w_length);
}


// `get_cone_leg_direction` returns the unit direction of one leg of the velocity obstacle cone.
// The legs are the tangents from this unit to the disc of `combined_radius` around the other
// unit. The right leg is reversed. The permitted side then stays to the left of the line.
//
//              left leg
//            /
//   this  o -----  ( other )
//            \
//              right leg
//
static V2 get_cone_leg_direction(V2 relative_position, float combined_radius, bool is_left_leg) {
    float d_squared = length_squared(relative_position);
    float leg = sqrtf(d_squared - combined_radius * combined_radius);        // tangent length
    float side = is_left_leg ? 1.0f : -1.0f;
    float x = relative_position.x;
    float y = relative_position.y;
    float leg_x = x * leg - side * y * combined_radius;
    float leg_y = side * x * combined_radius + y * leg;
    return mul(v2(leg_x, leg_y), side / d_squared);
}


// `make_orca_line` builds the half-plane of velocities that avoid a collision with one other
// unit within `horizon_seconds`. It finds the smallest relative velocity change `u` that leaves
// the velocity obstacle, and this unit takes the `effort` share of it.
//
//   Relative velocity space, with x to the right and y up:
//
//                             left leg
//                         _.-'
//                     _.-'
//                 _.-'.---.
//   origin  o _.-'   /  c  \           c = relative_position / tau
//             '-._   \     /           cutoff disc radius = combined_radius / tau
//                 '-._'---'
//                     '-._
//                         '-._
//                             right leg
//
//   The legs run from the origin and touch the cutoff disc. The velocity obstacle is the disc
//   plus the part of the cone between the legs beyond it.
//
static Line make_orca_line(V2 relative_position, V2 relative_velocity, float combined_radius,
                           float effort, V2 velocity, float horizon_seconds) {
    // Overlapping units use a horizon of one tick. This horizon asks for full separation within
    // one tick.
    float r_squared = combined_radius * combined_radius;
    bool is_apart = length_squared(relative_position) > r_squared;
    float tau = is_apart ? horizon_seconds : sim_tick_seconds;        // cutoff time
    V2 w = get_velocity_from_cutoff_center(relative_position, relative_velocity, tau);
    float r_cut = combined_radius / tau;        // cutoff disc radius

    // The relative velocity is nearest to the cutoff disc edge when it lies on the origin side
    // of the disc, between the tangent points. Otherwise, it is nearest to one of the legs.
    float proj = dot(w, relative_position);
    float limit_squared = r_squared * length_squared(w);
    bool is_on_cutoff_disc = proj < 0 && proj * proj > limit_squared;
    V2 dir;        // line direction
    V2 u;          // velocity change
    if (!is_apart || is_on_cutoff_disc) {
        get_cutoff_correction(w, r_cut, &dir, &u);
    } else {
        // On a leg, `u` moves the relative velocity onto its projection on the leg.
        bool is_left_leg = det2(relative_position, w) > 0;
        dir = get_cone_leg_direction(relative_position, combined_radius, is_left_leg);
        float along = dot(relative_velocity, dir);
        u = sub(mul(dir, along), relative_velocity);
    }

    V2 velocity_change = mul(u, effort);
    return (Line){
        .point = add(velocity, velocity_change),
        .direction = dir,
    };
}


// `separate_overlap` replaces a near-zero offset between two unit centers by a small offset
// along x. A near-zero offset would give no direction to avoid in. The sign of the new offset
// depends on which unit has the lower index. The two units then get opposite offsets that push
// them apart.
static V2 separate_overlap(V2 relative_position, int unit_index, int other_index) {
    if (length_squared(relative_position) >= OVERLAP_METERS * OVERLAP_METERS)
        return relative_position;

    float side = unit_index < other_index ? 1.0f : -1.0f;
    return v2(side * OVERLAP_METERS, 0);
}


// `can_reach_within` returns true when two units come nearer than `reach` within
// `horizon_seconds`. Their offset starts at `relative_position` and shrinks by
// `relative_velocity` each second, and the check uses the time of closest approach.
static bool can_reach_within(V2 relative_position, V2 relative_velocity, float reach,
                             float horizon_seconds) {
    float speed_squared = length_squared(relative_velocity);
    float closest_seconds = 0;
    if (speed_squared > LENGTH_EPSILON)
        closest_seconds = dot(relative_position, relative_velocity) / speed_squared;
    closest_seconds = clamp_float(closest_seconds, 0, horizon_seconds);
    V2 closest_offset = sub(relative_position, mul(relative_velocity, closest_seconds));
    return length_squared(closest_offset) < reach * reach;
}


// `get_stop_seconds` returns when `unit`, driving at `preferred`, comes level with its parking
// position, at most `horizon_seconds`. The unit stops there only when the parking position lies
// ahead and within one unit radius of its line of travel; otherwise, it returns the horizon.
static float get_stop_seconds(const Unit *unit, V2 preferred, float horizon_seconds) {
    float speed_squared = length_squared(preferred);
    if (speed_squared <= LENGTH_EPSILON)
        return horizon_seconds;
    V2 to_parking = sub(unit->parking_position, unit->position);
    float abreast_seconds = dot(to_parking, preferred) / speed_squared;
    V2 abreast_offset = sub(to_parking, mul(preferred, abreast_seconds));
    float radius = unit->unit_type->radius;
    bool is_parking_ahead = abreast_seconds > 0;
    bool is_parking_on_path = length_squared(abreast_offset) <= radius * radius;
    if (!is_parking_ahead || !is_parking_on_path)
        return horizon_seconds;
    return fminf(abreast_seconds, horizon_seconds);
}


// `formation_compute_orca_velocity` returns the velocity nearest to `preferred` that avoids
// collisions with nearby units within the ORCA horizon, limited to the unit top speed.
// `avoided_units` selects all units or only moving members of the unit squad.
V2 formation_compute_orca_velocity(int unit_index, V2 preferred, int avoided_units) {
    // The array is static. This function is therefore unsafe to run on several threads at
    // once. TODO: confirm why it is static.
    static Line lines[ORCA_MAX_LINES];
    const Unit *unit = &sim_units[unit_index];
    float speed = len(unit->velocity);
    float margin = formation_get_tuning(unit->unit_type)->orca_margin_meters;
    float horizon = ORCA_HORIZON_SECONDS;
    int count = 0;
    for (int other_index = 0; other_index < sim_unit_count; other_index++) {
        // Units past the line limit are ignored in index order, not by distance.
        if (count == ORCA_MAX_LINES)
            break;
        if (other_index == unit_index || sim_units[other_index].is_carried)
            continue;

        // The unit drives through units that board it (with `--squadscoordination`), and
        // through enemy infantry that it can crush (with `--crush`), instead of avoiding them.
        if (switches_is_squad_coordination_on &&
            sim_is_boarding(&sim_units[other_index], unit_index))
            continue;
        if (switches_is_crush_on && sim_can_crush(unit, &sim_units[other_index]))
            continue;

        // Skip units that cannot be reached within the horizon. Squad members count only at
        // body gaps up to `MEMBER_AVOID_RANGE_METERS` plus the margin. TODO: confirm why.
        const Unit *other = &sim_units[other_index];
        V2 offset = sub(other->position, unit->position);
        V2 relative_position = separate_overlap(offset, unit_index, other_index);
        float r_sum = unit->unit_type->radius + other->unit_type->radius;
        float r = r_sum + margin;        // combined radius plus faction margin
        float v_other = len(other->velocity);
        bool is_same_squad = other->squad_index == unit->squad_index;
        bool is_foot_pair =
            sim_is_infantry_type(unit->unit_type) && sim_is_infantry_type(other->unit_type);

        // Infantry members of one squad add no ORCA lines for each other. TODO: confirm why.
        if (is_same_squad && is_foot_pair)
            continue;
        float range = r + (speed + v_other) * horizon;
        if (is_same_squad)
            range = r + MEMBER_AVOID_RANGE_METERS;
        if (length_squared(relative_position) > range * range)
            continue;

        // Stopped and reorienting units count as still, and this unit does all the avoiding
        // for them and for a vehicle that can run it over; with other moving units, each side
        // does half. Only `ORCA_AVOID_ALL` avoids still
        // units and other squads.
        bool is_still = other->is_stopped || other->is_reorienting;
        bool is_wrong_squad = avoided_units == ORCA_AVOID_MOVING_MEMBERS && !is_same_squad;
        if (avoided_units != ORCA_AVOID_ALL && (is_still || is_wrong_squad))
            continue;

        V2 velocity = other->velocity;
        if (is_still)
            velocity = v2(0, 0);

        // A nearby unit adds no ORCA line when this unit, at its preferred velocity, stays at
        // least `r` away from it over the horizon. The lines are built from current velocities;
        // without the check, they would limit a unit that is just starting, or still at full
        // speed short of its parking position, although its preferred path is clear. Toward a
        // still unit, the check ends where this unit would stop to park.
        V2 preferred_relative = sub(preferred, velocity);
        float check_seconds = horizon;
        if (is_still)
            check_seconds = get_stop_seconds(unit, preferred, horizon);
        bool is_safe = !can_reach_within(relative_position, preferred_relative, r, check_seconds);
        if (is_safe)
            continue;

        // The ORCA line itself comes from the current velocities. With `--crush`, a vehicle
        // that can run this unit over adds no ORCA line for it and would not take its half.
        bool is_crusher = switches_is_crush_on && sim_can_crush(other, unit);
        float effort = is_still || is_crusher ? FULL_EFFORT : SHARED_EFFORT;
        V2 v_rel = sub(unit->velocity, velocity);
        lines[count] =
            make_orca_line(relative_position, v_rel, r, effort, unit->velocity, horizon);
        count++;
    }

    // Without a velocity that meets all lines, take the one that breaks them the least.
    V2 result;
    float top_speed = unit->top_speed;
    bool is_direction_only = false;
    int failed_index =
        find_permitted_velocity(lines, count, top_speed, preferred, is_direction_only, &result);
    if (failed_index < count)
        find_least_violating_velocity(lines, count, failed_index, top_speed, &result);
    return result;
}


// `step_aside` drives the unit along `new_velocity` and returns the steering value. `new_speed`
// is the length of `new_velocity`. The speed counts only the part of the velocity along the
// drive direction.
static float step_aside(Unit *unit, V2 new_velocity, float new_speed) {
    unit->is_orca_avoiding = true;
    unit->orca_avoidance_seconds += sim_tick_seconds;
    float target_speed = new_speed * sim_get_forward_share(unit, new_velocity, new_speed);
    mover_accelerate_toward_speed(unit, target_speed, SPEED_TIME_CONSTANT_SECONDS);
    return mover_steer_to(unit, sim_get_heading_target(unit, new_velocity));
}


// `formation_step_aside_for_members` moves a stopped unit aside for the moving members of its
// squad and returns the steering value. When no member comes near, or with `--orca` off, the
// unit turns to its facing.
float formation_step_aside_for_members(int unit_index) {
    // ORCA with a zero preferred velocity gives the velocity that makes room. The unit only
    // moves when it is fast enough and the point it reaches in 1 second is in sight.
    Unit *unit = &sim_units[unit_index];
    if (switches_is_orca_on) {
        V2 v = formation_compute_orca_velocity(unit_index, v2(0, 0), ORCA_AVOID_MOVING_MEMBERS);
        V2 ahead = add(unit->position, v);
        float speed = len(v);
        if (speed > MIN_STEP_ASIDE_SPEED && maps_is_way_clear(unit, ahead)) {
            unit->has_stepped_aside = true;
            return step_aside(unit, v, speed);
        }
    }

    // A unit that stepped aside drives again once it is farther than `reach` from its waypoint.
    float d_squared = length_squared(sub(unit->waypoint, unit->position));
    if (unit->has_stepped_aside && d_squared > unit->reach * unit->reach) {
        unit->has_stepped_aside = false;
        unit->is_stopped = false;
    }
    return mover_steer_to_facing(unit);
}
