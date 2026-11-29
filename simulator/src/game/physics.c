#include "sim.h"

// STALE: docs/PATHFINDING.md is now docs/game/movement.md
// Copy of the base game unit physics (docs/PATHFINDING.md): turning, friction and the speed cap,
// then the collision push, the blocking terrain slide and the slope rescue. Two fixes and one
// change of the formation modes differ from the game; their comments say so.

#define MIN_PUSH_DISTANCE_SQUARED 1e-5f         // closer centers give no push direction
#define PUSH_GAP_METERS 0.3f                    // gap between bodies after a push
#define MIN_PUSHED_AWAY_SPEED -0.1f             // see `push_out()`
#define SLOW_PUSH_SPEED 0.1f                    // slower units get `MIN_PUSH_SPEED`
#define MIN_PUSH_SPEED 0.2f
#define SLIDE_OFFSET_CELLS 0.55f                // slide end, from the blocking cell center
#define SIDE_COOLDOWN_SECONDS 2.0f              // shortest time between two side flips
#define SLOPE_RESCUE_DIRECTION_COUNT 4          // +x, -x, +y and -y
#define SLOPE_RESCUE_STEP_CELLS 0.5f
#define SLOPE_RESCUE_MAX_CELLS 20.0f            // fix: the game searches without end
#define HIT_REACH_CELLS 1.0f                    // see `is_hit_off_ray()`
#define WORLD_MIN_METERS 10.0f                  // map bounds of the game's `Integrate`
#define WORLD_MAX_METERS 6390.0f
#define NO_UNIT -1


// `turn` turns `unit` by `steering` times its turn rate, like the game's `Turn` (0x511560). The
// steering is clamped to full lock, -1 to 1, and the angle wraps around at 2 pi.
void turn(Unit *unit, float steering) {
    float s = clamp_float(steering, -1, 1);
    unit->last_turn_rate = unit->unit_type->turn_rate * s;
    unit->angle += unit->unit_type->turn_rate * tick_seconds * s;
    if (unit->angle >= 2 * PI)
        unit->angle -= 2 * PI;
    if (unit->angle < 0)
        unit->angle += 2 * PI;

    // The angle runs from +y toward +x, clockwise in map view with north up:
    //
    //        +y (angle 0)
    //         ^    / heading
    //         |   /
    //         |  /  angle
    //         | /
    //         o------> +x (angle pi / 2)
    //
    unit->heading = v2(sinf(unit->angle), cosf(unit->angle));
}


// `apply_friction` slows `unit` by its friction and caps its speed at its top speed, like the
// game's `Friction` (0x50fdf0). A velocity component that friction would reverse becomes 0.
void apply_friction(Unit *unit) {
    float speed = len(unit->velocity);
    if (speed > 0) {
        V2 direction = mul(unit->velocity, 1 / speed);
        float loss = unit->unit_type->friction * tick_seconds;
        V2 v = sub(unit->velocity, mul(direction, loss));       // velocity after friction
        if (v.x * unit->velocity.x <= 0)
            v.x = 0;
        if (v.y * unit->velocity.y <= 0)
            v.y = 0;
        unit->velocity = v;
    }

    float top_speed = unit->top_speed;
    if (length_squared(unit->velocity) > top_speed * top_speed)
        unit->velocity = mul(unit->velocity, top_speed / len(unit->velocity));
}


// `find_overlapping_unit` returns the first unit whose body overlaps the body of `unit_index`,
// or `NO_UNIT`. Carried units are skipped.
static int find_overlapping_unit(int unit_index) {
    const Unit *unit = &units[unit_index];
    for (int other_index = 0; other_index < unit_count; other_index++) {
        const Unit *other = &units[other_index];
        if (other_index == unit_index || other->is_carried)
            continue;
        float r = unit->unit_type->radius + other->unit_type->radius;
        float d_squared = length_squared(sub(other->position, unit->position));
        if (d_squared < r * r)
            return other_index;
    }
    return NO_UNIT;
}


// `measure_segment_distance` returns the distance from `point` to the segment from `from` to
// `to`.
static float measure_segment_distance(V2 point, V2 from, V2 to) {
    V2 segment = sub(to, from);
    float l_squared = length_squared(segment);
    float t = 0;
    if (l_squared > 0)
        t = dot(sub(point, from), segment) / l_squared;
    float t_clamped = clamp_float(t, 0, 1);
    V2 closest = add(from, mul(segment, t_clamped));
    return len(sub(point, closest));
}


// `get_slide_coordinate` returns the coordinate on one axis where a blocking terrain slide puts
// the unit: `SLIDE_OFFSET_CELLS` from the blocking cell center, just outside the cell, on the
// side that the move `move` along this axis came from.
//
//   One axis, for a move toward higher coordinates (`move` > 0):
//
//     slide end          blocking cell
//         x     [------------o------------]
//         |<-- 0.55 cell --->|
//                        cell center
//
static float get_slide_coordinate(float cell_center, float move) {
    float offset = GC_CELL_METERS * SLIDE_OFFSET_CELLS;
    if (move <= 0)
        return cell_center + offset;
    return cell_center - offset;
}


// `is_hit_off_ray` tells whether the hit cell center lies farther than `HIT_REACH_CELLS` from
// the ray. Fix: for a tiny move along a cell edge, the game's ray can return a blocking cell
// hundreds of meters away, and the slide would move the unit there in one tick.
static bool is_hit_off_ray(V2 hit_center, V2 from, V2 to) {
    float hit_reach = HIT_REACH_CELLS * GC_CELL_METERS;
    return measure_segment_distance(hit_center, from, to) > hit_reach;
}


// `try_move_without_slide` casts the game's ray from `old_position` to `*new_position` and
// returns true when nothing blocks it. Otherwise it slides like the game's `WallSlide`
// (0x511170) and returns false: the velocity across the hit cell side becomes 0, and
// `*new_position` moves beside the cell.
static bool try_move_without_slide(Unit *unit, V2 old_position, V2 *new_position) {
    V2 from = old_position;
    V2 to = *new_position;
    int terrain_class = unit->unit_type->terrain_class;
    int hit_cell_index = gc_cast_ray(from.x, from.y, to.x, to.y, terrain_class);
    if (hit_cell_index == GC_RAY_CLEAR)
        return true;

    // The formation modes treat a move as clear when the hit cell lies far from the ray.
    int hit_cell_x = get_cell_x(hit_cell_index);
    int hit_cell_y = get_cell_y(hit_cell_index);
    V2 hit_center = get_cell_center(hit_cell_x, hit_cell_y);
    if (is_formation_mode() && is_hit_off_ray(hit_center, from, to))
        return true;

    // A last ray step along y means that the ray entered the cell across an edge of constant y.
    if (gc_get_last_ray_side() == GC_RAY_STEP_ALONG_Y) {
        unit->velocity.y = 0;
        new_position->y = get_slide_coordinate(hit_center.y, new_position->y - old_position.y);
    } else {
        unit->velocity.x = 0;
        new_position->x = get_slide_coordinate(hit_center.x, new_position->x - old_position.x);
    }
    return false;
}


// `push_out` pushes `unit_index` out of `other` along the line between their centers, to
// touching distance plus `PUSH_GAP_METERS`, like the game's collision push. Only this unit moves.
// When it then overlaps a unit, it goes back to `old_position`, and `push_out` returns false.
static bool push_out(int unit_index, const Unit *other, V2 old_position) {
    // With coincident centers, `away` stays zero and the unit lands on the center of `other`.
    Unit *unit = &units[unit_index];
    V2 offset = sub(unit->position, other->position);
    float d = len(offset);                                                  // center distance
    V2 away = v2(0, 0);
    if (d * d > MIN_PUSH_DISTANCE_SQUARED)
        away = mul(offset, 1 / d);
    float r = other->unit_type->radius + unit->unit_type->radius;           // sum of radii
    float d_push = r + PUSH_GAP_METERS;                                     // distance after push
    unit->position = add(other->position, mul(away, d_push));

    // A unit that moves toward `other` faster than 0.1 m/s loses that velocity component.
    // Otherwise it gains its own speed away from `other`, or `MIN_PUSH_SPEED` when nearly still.
    float v_away = dot(away, unit->velocity);           // speed away from `other`
    if (v_away >= MIN_PUSHED_AWAY_SPEED) {
        float speed = len(unit->velocity);
        float v_push = speed < SLOW_PUSH_SPEED ? MIN_PUSH_SPEED : speed;
        unit->velocity = add(unit->velocity, mul(away, v_push));
    } else {
        unit->velocity = sub(unit->velocity, mul(away, v_away));
    }

    if (find_overlapping_unit(unit_index) != NO_UNIT) {
        unit->position = old_position;
        return false;
    }
    return true;
}


// `rescue_from_slope` moves a unit on a cell that blocks it to the first free point on the
// lines +x, -x, +y and -y, in steps of half a cell, like the game (0x511000). Fix: the search
// ends at `SLOPE_RESCUE_MAX_CELLS`; the game's search never ends when all four lines are blocked.
//
//   Order of the candidates at each distance, in map view with north up:
//
//             3 (+y)
//      2 (-x) o  1 (+x)
//             4 (-y)
//
static void rescue_from_slope(Unit *unit) {
    int terrain_class = unit->unit_type->terrain_class;
    float d_cells = SLOPE_RESCUE_STEP_CELLS;                // search distance in cells
    while (d_cells < SLOPE_RESCUE_MAX_CELLS) {
        float d = GC_CELL_METERS * d_cells;
        V2 position = unit->position;
        V2 candidates[SLOPE_RESCUE_DIRECTION_COUNT] = {
            v2(position.x + d, position.y),
            v2(position.x - d, position.y),
            v2(position.x, position.y + d),
            v2(position.x, position.y - d),
        };
        for (int direction_index = 0; direction_index < SLOPE_RESCUE_DIRECTION_COUNT;
             direction_index++) {
            V2 candidate = candidates[direction_index];
            if (gc_get_cell_at(candidate.x, candidate.y) <= terrain_class) {
                unit->position = candidate;
                return;
            }
        }
        d_cells += SLOPE_RESCUE_STEP_CELLS;
    }
}


// `apply_physics` resolves the collisions of `unit_index` after its move from `old_position`,
// like the game's `Physics` (0x510b20): collision push, blocking terrain slide, slope rescue.
static void apply_physics(int unit_index, V2 old_position) {
    // Change of the formation modes: units of parked squads are never pushed, unless
    // `--parkedpush` is on. A failed push ends the physics of this tick.
    Unit *unit = &units[unit_index];
    int other_index = find_overlapping_unit(unit_index);
    bool is_parked = !is_squad_busy(&squads[unit->squad_index]);
    bool is_never_pushed = !is_parked_push_on && is_formation_mode() && is_parked;
    bool must_push = other_index != NO_UNIT && !is_never_pushed;
    if (must_push && !push_out(unit_index, &units[other_index], old_position))
        return;

    // As in the game, the slide is tried up to three times. When the third try is still
    // blocked, the integrated position stays and the slope rescue is skipped. TODO: confirm.
    V2 new_position = unit->position;
    unit->is_terrain_sliding = false;
    if (!try_move_without_slide(unit, old_position, &new_position)) {
        unit->is_terrain_sliding = true;
        bool is_clear = try_move_without_slide(unit, old_position, &new_position);
        if (!is_clear)
            is_clear = try_move_without_slide(unit, old_position, &new_position);
        if (!is_clear)
            return;

        // A slide flips the preferred avoidance side, at most once per `SIDE_COOLDOWN_SECONDS`;
        // `!` swaps `AVOIDANCE_TURN_LEFT` (0) and `AVOIDANCE_TURN_RIGHT` (1) of movement.c.
        if (unit->side_cooldown_seconds < 0) {
            unit->side_cooldown_seconds = SIDE_COOLDOWN_SECONDS;
            unit->avoidance_turn_side = !unit->avoidance_turn_side;
        }
        unit->avoid_ticks = AVOID_TICKS;
        unit->position = new_position;
    }

    // A cell value above the terrain class of the unit blocks it.
    int cell_value = gc_get_cell_at(unit->position.x, unit->position.y);
    if (cell_value > unit->unit_type->terrain_class)
        rescue_from_slope(unit);
}


// `integrate` moves `unit_index` by its velocity for one tick, keeps it within the map bounds
// like the game's `Integrate` (0x5109e0), and then resolves its collisions.
void integrate(int unit_index) {
    Unit *unit = &units[unit_index];
    V2 old_position = unit->position;
    unit->position = add(unit->position, mul(unit->velocity, tick_seconds));
    unit->position.x = clamp_float(unit->position.x, WORLD_MIN_METERS, WORLD_MAX_METERS);
    unit->position.y = clamp_float(unit->position.y, WORLD_MIN_METERS, WORLD_MAX_METERS);
    apply_physics(unit_index, old_position);
}
