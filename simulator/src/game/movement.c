#include <string.h>

#include "sim.h"
#include "formation.h"
#include "neural.h"

// This file copies the base game unit movement (the `Mover`, see docs/game/movement.md):
// waypoint following, throttle and steering, and the base game avoidance between units
// (`AvoidUnits`).
// The formation modes change the line of sight and steer squads with an order on their own.

// Waypoints and path searches
#define SIGHT_TOUCH_MARGIN_METERS 0.5f        // see `is_in_sight()`
#define SET_MOVE_SEARCH_BUDGET 200            // budget of the game's `SetMove` search
#define REPATH_SEARCH_BUDGET 100              // larger of the game's budgets, 32 and 100
#define WAYPOINT_TOLERANCE_METERS 1.0f        // search end tolerance before the last waypoint
#define LOOK_AHEAD_PHASES 3                   // phases 0 to 2 look ahead, phase 3 checks sight
#define REACH_EPSILON_METERS 0.1f             // see `repath_if_hidden()`

// Throttle and steering (the game's `Steer`, 0x50ff40)
#define ARRIVAL_STOP_DISTANCE_METERS 3.0f        // braking aims to stop this short of the waypoint
#define BRAKING_START_FRACTION 0.5f              // see `compute_arrival_factor()`
#define WAYPOINT_BEHIND_METERS (-0.2f)           // smaller along-heading offsets count as behind
#define BEHIND_THROTTLE 0.5f                     // throttle toward a far waypoint behind the unit
#define MIN_THROTTLE 0.6f                        // floor of the arrival throttle
#define REORIENT_DONE_COSINE 0.95f               // a turn on the spot ends within about 18 degrees

// Base game avoidance (the game's `AvoidUnits`, 0x5101a0)
#define QUERY_RADIUS_FACTOR 1.1f                   // widening of the unit radius in the query
#define QUERY_RADIUS_MARGIN_FACTOR 1.25f           // second widening, added by `AvoidUnits`
#define LAST_WAYPOINT_TURN_COSINE 0.7f             // see `turn_at_last_waypoint()`
#define PARKING_QUERY_SHORTFALL_METERS 1.0f        // see `turn_at_last_waypoint()`
#define LOOK_DISTANCE_FACTOR 0.6f                  // see `get_look_distance()`
#define MAX_LOOK_RADII 4.0f
#define MIN_LOOK_RADII 1.5f
#define BEHIND_LOOK_FACTOR 0.5f
#define MAX_BLOCKER_TANGENT_SQUARED 100000.0f     // farther units are never blockers, about 316 m
#define NEW_BLOCKER_RADII 2.4f                    // see `switch_blocker()`
#define DRIVING_ON_AVOID_TICKS 2                  // blockers up to this `avoid_ticks` drive on
#define AVOIDANCE_TURN_STEERING 4.0f              // full lock after the clamp in `physics_turn()`
#define WAIT_SECONDS 2.0f                         // wait behind a faster blocker
#define NEW_WAIT_TIMER_LIMIT_SECONDS (-2.0f)      // a new wait starts only below this timer value
#define AVOIDANCE_TURN_LEFT 0                     // values of `avoidance_turn_side`; physics.c
#define AVOIDANCE_TURN_RIGHT 1                    // flips between them with `!`


// `pop_waypoint` removes the first entry of the waypoint list and returns it. The list must not
// be empty: with a count of 0, the moved byte count would wrap around to a huge value.
static V2 pop_waypoint(Unit *unit) {
    V2 next = unit->waypoints[0];
    size_t moved_bytes = (size_t)(unit->waypoint_count - 1) * sizeof(V2);
    memmove(&unit->waypoints[0], &unit->waypoints[1], moved_bytes);
    unit->waypoint_count--;
    return next;
}

// `update_waypoint_state` sets the last waypoint flag and the reach that the arrival check uses
// for the current waypoint.
static void update_waypoint_state(Unit *unit) {
    unit->is_last_waypoint = unit->waypoint_count == 0;
    unit->reach = unit->is_last_waypoint ? unit->reach_last : unit->reach_mid;
}


// `is_in_sight` tells whether `unit` could drive straight to `target`. As in the game, a
// zero-width ray must pass the terrain; the formation modes also check units of parked squads.
static bool is_in_sight(const Unit *unit, V2 target) {
    V2 from = unit->position;
    int terrain_class = unit->unit_type->terrain_class;
    if (gc_cast_ray(from.x, from.y, target.x, target.y, terrain_class) != GC_RAY_CLEAR)
        return false;
    if (!sim_is_formation_mode())
        return true;

    // Mod change: a line that passes within touching distance plus `SIGHT_TOUCH_MARGIN_METERS`
    // of a unit of a parked squad is hidden. Routes then go around parked squads; with the
    // zero-width ray of the game alone, they could run through them.
    V2 line = sub(target, from);
    float l_squared = length_squared(line);        // squared length of the line
    for (int other_index = 0; other_index < sim_unit_count; other_index++) {
        const Unit *other = &sim_units[other_index];
        bool is_same_squad = other->squad_index == unit->squad_index;
        bool is_skipped = is_same_squad || other->is_carried;
        if (is_skipped || sim_is_squad_busy(&sim_squads[other->squad_index]))
            continue;
        float t = 0;        // point closest to `other`, as a share of the line
        if (l_squared > 0) {
            float proj = dot(sub(other->position, from), line);
            t = clamp_float(proj / l_squared, 0, 1);
        }
        V2 closest = add(from, mul(line, t));
        float r = other->unit_type->radius + unit->unit_type->radius;        // sum of radii
        float d_touch = r + SIGHT_TOUCH_MARGIN_METERS;                       // blocking distance
        if (length_squared(sub(other->position, closest)) < d_touch * d_touch)
            return false;
    }
    return true;
}


// `find_path` searches a path from `unit` to `destination` within one call, like the game's
// `Mover::FindPath` (0x50eb60). The path goes in front of the remaining waypoints, its first
// point becomes the current waypoint, and the unit turns toward it before it accelerates again.
static bool find_path(Unit *unit, V2 destination, float tolerance, int budget) {
    GcRequest search;
    bool is_found = mover_search_path(unit, destination, tolerance, budget, &search);
    if (is_found) {
        // `sim_path_points` receives the path as x, y pairs.
        int room = MAX_UNIT_WAYPOINTS - unit->waypoint_count;
        int count = gc_get_path(&search, sim_path_points, room);
        size_t kept_bytes = (size_t)unit->waypoint_count * sizeof(V2);
        memmove(&unit->waypoints[count], &unit->waypoints[0], kept_bytes);
        for (int point_index = 0; point_index < count; point_index++)
            unit->waypoints[point_index] = sim_get_pair_point(sim_path_points, point_index);
        unit->waypoint_count += count;
        unit->is_reorienting = true;
        unit->waypoint = pop_waypoint(unit);
        update_waypoint_state(unit);
    }
    gc_free_request(&search);
    return is_found;
}


// `movement_set_move` gives `unit` the route of its squad, like the game's `Mover::SetMove`
// (0x50e7e0). The unit searches only its own way to the route, and then drives the route with
// the last route point replaced by `parking_position`. It drives to that point without a search.
void movement_set_move(Unit *unit, const V2 *route, int route_count, V2 facing,
                       V2 parking_position) {
    unit->blocker_index = NO_BLOCKER;
    unit->facing = facing;
    memcpy(&unit->waypoints[0], &route[0], (size_t)route_count * sizeof(V2));
    unit->waypoint_count = route_count;

    // As in the game, the unit skips the first route point when more points follow.
    unit->waypoint = pop_waypoint(unit);
    if (unit->waypoint_count > 0)
        unit->waypoint = pop_waypoint(unit);

    // A failed search leaves the unit standing at its own position.
    float tolerance = unit->waypoint_count == 0 ? unit->reach_last : WAYPOINT_TOLERANCE_METERS;
    if (!find_path(unit, unit->waypoint, tolerance, SET_MOVE_SEARCH_BUDGET)) {
        unit->waypoint_count = 0;
        unit->waypoint = unit->position;
    } else if (unit->waypoint_count == 0) {
        unit->waypoint = parking_position;
    } else {
        unit->waypoints[unit->waypoint_count - 1] = parking_position;
    }

    update_waypoint_state(unit);
    unit->is_stopped = false;
    unit->is_reorienting = true;
    unit->wait_seconds = WAIT_TIMER_AT_ORDER_SECONDS;
}


// `movement_stop_at` makes `unit` stop at `point`, like the game's stop of a mover (0x50e690): the
// point becomes its only waypoint, reached within the reach of the last waypoint.
void movement_stop_at(Unit *unit, V2 point) {
    unit->waypoint = point;
    unit->is_stopped = false;
    unit->reach = unit->reach_last;

    // Without the last waypoint flag, the unit neither brakes for arrival nor turns on the spot
    // in `turn_at_last_waypoint()`. TODO: confirm that the game clears the flag too.
    unit->is_last_waypoint = false;
    unit->blocker_index = NO_BLOCKER;
    unit->waypoint_count = 0;
}


// `get_unreached_distance_squared` returns a squared distance just beyond the reach. Callers
// store it after a waypoint change; otherwise the arrival check in `update_mover()` would test
// the new waypoint with the distance to the old one.
static float get_unreached_distance_squared(const Unit *unit) {
    return unit->reach * unit->reach + 1;
}


// `look_ahead` checks the waypoint at `ahead_index` in the waypoint list. When it is in sight,
// the unit drops the current waypoint and those before it, and drives straight to it.
static void look_ahead(Unit *unit, int ahead_index, float *distance_squared) {
    bool has_waypoint = unit->waypoint_count > ahead_index;
    if (has_waypoint && is_in_sight(unit, unit->waypoints[ahead_index])) {
        for (int skip_index = 0; skip_index < ahead_index; skip_index++)
            pop_waypoint(unit);
        unit->waypoint = pop_waypoint(unit);
        update_waypoint_state(unit);
        *distance_squared = get_unreached_distance_squared(unit);
    }
}


// `repath_if_hidden` searches a new path when the current waypoint is out of sight, like the
// visibility check in the game's `Mover::Update` (0x50eec0).
static void repath_if_hidden(Unit *unit, float *distance_squared) {
    // With no waypoint left, the check is skipped when the reach is larger than the reach of
    // the last waypoint. TODO: confirm when that happens in the game (air units get 20 m?).
    float skip_reach = unit->reach_last + REACH_EPSILON_METERS;
    bool is_skipped = unit->waypoint_count == 0 && !(skip_reach > unit->reach);
    if (is_skipped || is_in_sight(unit, unit->waypoint))
        return;

    // A hidden waypoint before the last one is dropped, and the search goes to the next one.
    // TODO: confirm why.
    if (unit->waypoint_count > 0)
        unit->waypoint = pop_waypoint(unit);
    find_path(unit, unit->waypoint, 0, REPATH_SEARCH_BUDGET);
    *distance_squared = get_unreached_distance_squared(unit);
}


// `update_mover` follows the waypoint list like the game's `Mover::Update` (0x50eec0). A phase
// counter spreads the checks over 4 ticks: 3 look-ahead phases, then the visibility check.
static void update_mover(Unit *unit) {
    float d_squared = length_squared(sub(unit->waypoint, unit->position));
    if (!unit->is_stopped) {
        int phase = unit->look_ahead_phase;
        unit->look_ahead_phase++;
        if (phase < LOOK_AHEAD_PHASES) {
            look_ahead(unit, phase, &d_squared);
        } else {
            unit->look_ahead_phase = 0;
            repath_if_hidden(unit, &d_squared);
        }
    }

    // Within the reach, the unit takes the next waypoint only when it is in sight, and stops on
    // the last one.
    if (d_squared <= unit->reach * unit->reach) {
        if (unit->waypoint_count == 0) {
            unit->is_stopped = true;
        } else if (is_in_sight(unit, unit->waypoints[0])) {
            unit->waypoint = pop_waypoint(unit);
            update_waypoint_state(unit);
        }
    }
}


// `compute_arrival_factor` returns the throttle that brakes a unit toward its last waypoint,
// like the game's arrival factor (0x511280). Before the last waypoint it is 1, or 0 once stopped.
static float compute_arrival_factor(const Unit *unit) {
    if (!unit->is_last_waypoint)
        return unit->is_stopped ? 0.0f : 1.0f;
    V2 to_waypoint = sub(unit->waypoint, unit->position);
    float d = len(to_waypoint);        // distance to the waypoint
    if (d < unit->reach)
        return 0;

    // `k` compares the deceleration that stops the unit `ARRIVAL_STOP_DISTANCE_METERS` short of
    // the waypoint with friction alone. Closer than that, `d_stop` and `k` are negative.
    float v = dot(mul(to_waypoint, 1 / d), unit->velocity);        // speed toward the waypoint
    float d_stop = d - ARRIVAL_STOP_DISTANCE_METERS;               // braking distance
    float decel = v * v / (2 * d_stop);                            // deceleration needed
    float k = decel / unit->unit_type->friction;
    if (k < BRAKING_START_FRACTION)
        return 1;

    // The throttle force equals friction at `k` = `BRAKING_START_FRACTION` and drops linearly
    // to 0 at `k` = 1, where friction alone brakes.
    float excess = (k - BRAKING_START_FRACTION) / (1 - BRAKING_START_FRACTION);
    if (excess < 1)
        return (1 - excess) * unit->unit_type->friction / unit->acceleration;
    return 0;
}


// `compute_game_throttle` returns the throttle of the game's `Steer` (0x50ff40): a fixed share
// toward a far waypoint behind the unit, otherwise the arrival factor, never below 0.6.
static float compute_game_throttle(const Unit *unit) {
    V2 to_waypoint = sub(unit->waypoint, unit->position);
    float close_squared = unit->unit_type->close_range * unit->unit_type->close_range;
    bool is_avoiding = unit->avoid_ticks >= 1;
    bool is_behind = dot(unit->heading, to_waypoint) < WAYPOINT_BEHIND_METERS;
    bool is_far = close_squared < length_squared(to_waypoint);
    if (!is_avoiding && is_behind && is_far)
        return BEHIND_THROTTLE;

    // With the real unit data, `MIN_THROTTLE` times acceleration is below friction for almost
    // every unit, so the floor still decelerates (docs/game/movement.md).
    float throttle = compute_arrival_factor(unit);
    return throttle <= MIN_THROTTLE ? MIN_THROTTLE : throttle;
}


// `compute_game_steering` returns the steering toward the current waypoint, or 0 near a
// waypoint that lies beside or behind the velocity of the unit.
static float compute_game_steering(const Unit *unit) {
    V2 to_waypoint = sub(unit->waypoint, unit->position);
    float d_squared = length_squared(to_waypoint);
    float close_squared = unit->unit_type->close_range * unit->unit_type->close_range;

    // The game stops steering there, probably to keep the unit from circling a close waypoint.
    // TODO: confirm. It still steers while it turns on the spot or avoids.
    bool is_steering_freely = !unit->is_reorienting && unit->avoid_ticks < 1;
    bool is_close = d_squared <= close_squared;
    bool is_not_ahead = dot(to_waypoint, unit->velocity) <= 0;
    if (is_steering_freely && is_close && is_not_ahead)
        return 0;
    if (d_squared > 0)
        return mover_steer_to(unit, to_waypoint);
    return 0;
}


// `end_reorient` ends the turn on the spot once the heading points within about 18 degrees of
// the current waypoint.
static void end_reorient(Unit *unit) {
    V2 to_waypoint = sub(unit->waypoint, unit->position);
    float d_squared = length_squared(to_waypoint);
    if (d_squared > 0) {
        V2 direction = mul(to_waypoint, 1 / sqrtf(d_squared));
        if (dot(unit->heading, direction) > REORIENT_DONE_COSINE)
            unit->is_reorienting = false;
    }
}


// `steer` accelerates `unit` and returns its steering, like the game's `Steer` (0x50ff40). While
// the wait timer is positive, the unit keeps its saved heading without throttle, and friction
// stops it; while it turns on the spot, it does not accelerate either.
static float steer(Unit *unit) {
    unit->wait_seconds -= sim_tick_seconds;
    if (unit->wait_seconds > 0)
        return mover_steer_to(unit, unit->wait_heading);
    if (!unit->is_reorienting)
        mover_accelerate(unit, compute_game_throttle(unit));
    else
        end_reorient(unit);
    return compute_game_steering(unit);
}


// `are_game_friends` tells whether the game avoidance treats `other` as a friend of `unit`. With
// `--squadfriends`, only units of one squad are friends, as the game compares entity +0x3e;
// otherwise all units of one team are.
static bool are_game_friends(const Unit *unit, const Unit *other) {
    if (switches_is_squad_friend_on)
        return unit->squad_index == other->squad_index;
    return unit->team == other->team;
}


// `query_corridor` stands in for the game's collision map query (0x4fef30). It writes to
// `hit_indices` the units ahead of `unit_index` with bodies that reach into a corridor along
// `direction`, `length` long, and returns their count; `hit_indices` must hold `MAX_UNITS`.
//
//   Facing along `direction`, with the center of `unit_index` at o:
//
//          +-------------------------------+   ^
//          |              ( other )        |   | r_query
//          o - - - - - - - - - - - - - - - +   v
//          |                               |
//          +-------------------------------+
//          |<---------- length ----------->|
//
//   A body counts when its center lies ahead of o, at most `r_query` plus its radius from the
//   center line, and its near edge, as the game estimates it, lies within `length`.
//
static int query_corridor(int unit_index, V2 direction, float length, int *hit_indices) {
    const Unit *unit = &sim_units[unit_index];
    float radius = unit->unit_type->radius;
    float r_query = radius * QUERY_RADIUS_FACTOR * QUERY_RADIUS_MARGIN_FACTOR;
    int count = 0;
    for (int other_index = 0; other_index < sim_unit_count; other_index++) {
        if (other_index == unit_index || sim_units[other_index].is_carried)
            continue;

        // Only units with a center ahead of the center of `unit` count.
        const Unit *other = &sim_units[other_index];
        V2 to_other = sub(other->position, unit->position);
        float ahead = dot(to_other, direction);
        if (ahead <= 0)
            continue;

        // `near_edge` estimates where the body of `other` starts along the corridor. It copies
        // the game query (0x4fef30), `ahead - sqrt(r^2 + side^2)`; the exact edge of the body
        // would use `r^2 - side^2`.
        V2 closest = add(unit->position, mul(direction, ahead));
        float side_squared = length_squared(sub(other->position, closest));
        float half_width = r_query + other->unit_type->radius;
        float r_squared = other->unit_type->radius * other->unit_type->radius;
        float near_edge = ahead - sqrtf(r_squared + side_squared);
        bool is_within_width = side_squared <= half_width * half_width;
        if (is_within_width && near_edge <= length) {
            hit_indices[count] = other_index;
            count++;
        }
    }
    return count;
}


// `turn_at_last_waypoint` makes a unit on its last waypoint turn on the spot toward its final
// parking position when that lies more than about 45.6 degrees off its heading. It returns
// whether the turn starts; an enemy unit in the corridor toward the position prevents it.
static bool turn_at_last_waypoint(int unit_index, V2 direction, float distance) {
    Unit *unit = &sim_units[unit_index];
    if (!unit->is_last_waypoint || dot(direction, unit->heading) >= LAST_WAYPOINT_TURN_COSINE)
        return false;

    // Enemy units that cover the final parking position or overlap the unit do not prevent the
    // turn. TODO: confirm why.
    int hit_indices[MAX_UNITS];
    float query_length = distance - PARKING_QUERY_SHORTFALL_METERS;
    int count = query_corridor(unit_index, direction, query_length, hit_indices);
    for (int hit_index = 0; hit_index < count; hit_index++) {
        const Unit *other = &sim_units[hit_indices[hit_index]];
        float r = unit->unit_type->radius + other->unit_type->radius;        // sum of radii
        float r_squared = other->unit_type->radius * other->unit_type->radius;
        float d_parking_squared = length_squared(sub(other->position, unit->waypoint));
        float d_squared = length_squared(sub(other->position, unit->position));
        bool is_enemy = !are_game_friends(unit, other);
        bool is_off_parking_position = d_parking_squared - r_squared > 0;
        bool is_apart = d_squared - r * r > 0;
        if (is_enemy && is_off_parking_position && is_apart)
            return false;
    }
    unit->is_reorienting = true;
    unit->blocker_index = NO_BLOCKER;
    return true;
}


// `find_blocker` returns the unit among `hit_indices` with the body nearest to `unit`, measured
// by the length of a tangent from the center of `unit` to that body, or `NO_BLOCKER`.
//
//   unit o------------------* tangent point
//          `-.   d          |
//              `-.          | r
//                  `-.      |
//                      `-.  |
//                          other center         tangent^2 = d^2 - r^2
//
static int find_blocker(const Unit *unit, const int *hit_indices, int hit_count) {
    int best_index = NO_BLOCKER;
    float best_tangent_squared = MAX_BLOCKER_TANGENT_SQUARED;
    for (int hit_index = 0; hit_index < hit_count; hit_index++) {
        int other_index = hit_indices[hit_index];
        const Unit *other = &sim_units[other_index];
        float r_squared = other->unit_type->radius * other->unit_type->radius;
        float d_squared = length_squared(sub(other->position, unit->position));
        float tangent_squared = d_squared - r_squared;
        float d_parking_squared = length_squared(sub(other->position, unit->waypoint));

        // On the last waypoint, an enemy unit that covers the final parking position is no
        // blocker; TODO: confirm why. A negative squared tangent means that the center of
        // `unit` lies inside the other body, and that unit is skipped too.
        bool is_friend = are_game_friends(unit, other);
        bool is_off_parking_position = d_parking_squared - r_squared > 0;
        bool is_relevant = !unit->is_last_waypoint || is_friend || is_off_parking_position;
        bool is_closer = tangent_squared < best_tangent_squared && tangent_squared >= 0;
        if (is_relevant && is_closer) {
            best_index = other_index;
            best_tangent_squared = tangent_squared;
        }
    }
    return best_index;
}


// `end_wait` ends a running wait. A negative timer stays: after a wait, the timer keeps
// counting down, and `avoid_units()` compares it with `NEW_WAIT_TIMER_LIMIT_SECONDS`.
static void end_wait(Unit *unit) {
    if (unit->wait_seconds > 0)
        unit->wait_seconds = 0;
}


// `get_look_distance` returns the length of the corridor that `avoid_units()` checks: 0.6 of
// the distance to the waypoint, clamped to 1.5 to 4 unit radii. The corridor is halved when the
// unit faces away from the waypoint, before the lower clamp.
static float get_look_distance(const Unit *unit, V2 direction, float distance) {
    float d = distance * LOOK_DISTANCE_FACTOR;
    float d_max = unit->unit_type->radius * MAX_LOOK_RADII;
    if (d > d_max)
        d = d_max;
    if (dot(direction, unit->heading) < 0)
        d *= BEHIND_LOOK_FACTOR;
    float d_min = unit->unit_type->radius * MIN_LOOK_RADII;
    if (d < d_min)
        d = d_min;
    return d;
}


// `switch_blocker` stores `blocker_index` as the blocker of `unit`, ends a running wait when
// the blocker changes, and returns whether the unit must pick a new side for its avoidance turn.
static bool switch_blocker(Unit *unit, int blocker_index) {
    if (blocker_index == unit->blocker_index)
        return false;
    end_wait(unit);

    // Two blockers with bodies less than `NEW_BLOCKER_RADII` radii of `unit` apart count as
    // one obstacle, and the avoidance turn keeps its side.
    bool is_new_side = true;
    if (unit->blocker_index >= 0) {
        const Unit *previous = &sim_units[unit->blocker_index];
        const Unit *blocker = &sim_units[blocker_index];
        float own_spacing = unit->unit_type->radius * NEW_BLOCKER_RADII;
        float previous_radius = previous->unit_type->radius;
        float spacing = own_spacing + previous_radius + blocker->unit_type->radius;
        V2 between = sub(previous->position, blocker->position);
        float d_squared = length_squared(between);
        is_new_side = spacing * spacing <= d_squared;
    }
    unit->blocker_index = blocker_index;
    return is_new_side;
}


// `make_avoidance_turn` returns full steering lock away from `blocker`, or 0 while the unit
// waits, and marks the unit as avoiding for `AVOID_TICKS` ticks.
static float make_avoidance_turn(int unit_index, const Unit *blocker, bool is_new_side) {
    Unit *unit = &sim_units[unit_index];

    // Right means clockwise from the heading, with y pointing up; positive steering turns that
    // way in `physics_turn()`. As in the game, the unit copies the side of a blocker that
    // avoids it.
    if (is_new_side) {
        V2 to_blocker = sub(blocker->position, unit->position);
        bool is_blocker_right = to_blocker.y * unit->heading.x <= to_blocker.x * unit->heading.y;
        unit->avoidance_turn_side = is_blocker_right ? AVOIDANCE_TURN_LEFT : AVOIDANCE_TURN_RIGHT;
    }
    if (blocker->blocker_index == unit_index)
        unit->avoidance_turn_side = blocker->avoidance_turn_side;

    unit->avoid_ticks = AVOID_TICKS;
    if (unit->wait_seconds <= 0) {
        unit->avoidance_turn_seconds += sim_tick_seconds;
        unit->is_avoidance_turning = true;
        bool is_left = unit->avoidance_turn_side == AVOIDANCE_TURN_LEFT;
        return is_left ? -AVOIDANCE_TURN_STEERING : AVOIDANCE_TURN_STEERING;
    }
    return 0;
}


// `avoid_units` returns the steering bias of the game avoidance `AvoidUnits` (0x5101a0). It
// finds the nearest unit in the way along the heading, then drives on, waits behind that unit,
// or turns away from it. The decision uses only current positions.
static float avoid_units(int unit_index) {
    // `side_cooldown_seconds` limits the side flips of the blocking terrain slide in physics.c.
    Unit *unit = &sim_units[unit_index];
    unit->side_cooldown_seconds -= sim_tick_seconds;
    if (unit->is_reorienting)
        return 0;
    V2 to_waypoint = sub(unit->waypoint, unit->position);
    float d = len(to_waypoint);        // distance to the waypoint
    V2 direction = v2(0, 0);
    if (d > 0)
        direction = mul(to_waypoint, 1 / d);
    if (turn_at_last_waypoint(unit_index, direction, d))
        return 0;

    // Find the blocker in the corridor along the heading.
    int hit_indices[MAX_UNITS];
    float look = get_look_distance(unit, direction, d);
    int count = query_corridor(unit_index, unit->heading, look, hit_indices);
    if (count == 0) {
        unit->blocker_index = NO_BLOCKER;
        end_wait(unit);
        return 0;
    }
    int blocker_index = find_blocker(unit, hit_indices, count);
    if (blocker_index == NO_BLOCKER) {
        end_wait(unit);
        return 0;
    }
    bool is_new_side = switch_blocker(unit, blocker_index);

    // The unit keeps driving behind a friendly blocker that drives on.
    const Unit *blocker = &sim_units[blocker_index];
    bool is_friend = are_game_friends(unit, blocker);
    bool is_blocker_moving = !blocker->is_stopped && blocker->wait_seconds <= 0;
    bool is_driving_on = is_blocker_moving && blocker->avoid_ticks <= DRIVING_ON_AVOID_TICKS;
    if (is_friend && is_driving_on)
        return 0;

    // It waits only behind a faster moving blocker, and only when its last wait ended more than
    // 2 s ago; otherwise it turns away.
    bool has_waited_recently = unit->wait_seconds >= NEW_WAIT_TIMER_LIMIT_SECONDS;
    bool is_blocker_not_faster = blocker->top_speed <= unit->top_speed;
    if (has_waited_recently || blocker->is_stopped || is_blocker_not_faster)
        return make_avoidance_turn(unit_index, blocker, is_new_side);
    unit->wait_seconds = WAIT_SECONDS;
    unit->wait_heading = unit->heading;
    unit->wait_count++;
    return 0;
}


// `steer_unit` returns the steering of `unit_index` for this tick. A moving unit follows the
// formation steering, or the game steering plus the game avoidance.
static float steer_unit(int unit_index, bool is_forming) {
    Unit *unit = &sim_units[unit_index];
    if (!unit->is_stopped) {
        if (is_forming)
            return formation_steer_member(unit_index);
        float steering = steer(unit);
        return steering + avoid_units(unit_index);
    }

    // A stopped unit of a moving squad steps aside for the other members in the hand-made
    // planning; otherwise it turns on the spot toward its final facing.
    int squad_state = sim_squads[unit->squad_index].state;
    bool is_hand_made = neural_is_hand_made_planning_active();
    if (is_hand_made && squad_state == SQUAD_MOVING)
        return formation_step_aside_for_members(unit_index);
    return mover_steer_to_facing(unit);
}


// `cancel_teleport` moves `unit` back to `old_position`, where it stood before this tick, when
// the tick moved it farther than `TELEPORT_STEP_METERS` (the mod teleport guard).
static void cancel_teleport(Unit *unit, V2 old_position) {
    V2 step = sub(unit->position, old_position);
    if (length_squared(step) > TELEPORT_STEP_METERS * TELEPORT_STEP_METERS)
        unit->position = old_position;
}


// `movement_tick_mover` advances `unit_index` by one tick, like the game's `Tick` (0x50e5b0): it
// follows the waypoints, steers, turns, applies friction and moves. A carried unit only rides
// along.
void movement_tick_mover(int unit_index) {
    // The steering of this tick sets the avoidance flags again.
    Unit *unit = &sim_units[unit_index];
    unit->is_avoidance_turning = false;
    unit->is_orca_avoiding = false;
    unit->avoid_ticks--;
    if (unit->avoid_ticks < 0)
        unit->avoid_ticks = 0;

    if (boarding_is_chasing(unit))
        boarding_board_if_close(unit);
    if (unit->is_carried) {
        boarding_ride_in_carrier(unit);
        return;
    }

    // In the formation modes, the formation steering replaces the waypoint list of the game
    // for squads that are not idle.
    const Squad *squad = &sim_squads[unit->squad_index];
    bool is_forming = sim_is_formation_mode() && squad->state != SQUAD_IDLE;
    bool is_formation_boarder = switches_is_formation_boarding_on && boarding_is_chasing(unit);
    // With `--formationboarding`, the members still outside the carrier when their squad
    // arrives chase it with the game movement, as the mod lets them do in the game.
    if (is_formation_boarder)
        is_forming = is_forming && sim_is_squad_busy(squad);
    if (boarding_is_chasing(unit) && !(is_formation_boarder && is_forming))
        boarding_aim_at_carrier(unit);
    else if (!is_forming)
        update_mover(unit);
    float steering = steer_unit(unit_index, is_forming);
    physics_turn(unit, steering);
    physics_apply_friction(unit);
    V2 old_position = unit->position;
    physics_integrate(unit_index);
    cancel_teleport(unit, old_position);
}
