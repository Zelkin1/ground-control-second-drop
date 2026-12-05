// This file holds the building blocks of a unit's movement for one tick: path search, steering
// toward a direction, and acceleration along the direction the unit drives in.

#include "sim.h"


// `mover_get_corner_gap` returns the distance that a unit's path search keeps between blocked cell
// corners and the path corners next to them: one unit diameter, as in the base game.
// TODO: confirm why the game uses a diameter.
float mover_get_corner_gap(const Unit *unit) {
    return 2 * unit->unit_type->radius;
}


// `mover_search_path` runs a game path search from the unit's position to `destination`, with
// parked squads marked as blocked cells for the time of the search. It returns true when a path
// was found within `expansion_budget` node expansions; the path stays in `search`.
bool mover_search_path(const Unit *unit, V2 destination, float tolerance, int expansion_budget,
                       GcRequest *search) {
    gc_init_request(search);
    V2 from = unit->position;
    int terrain_class = unit->unit_type->terrain_class;
    float corner_gap = mover_get_corner_gap(unit);
    coordination_stamp_parked_for_search(&sim_squads[unit->squad_index], from, destination);

    // When the forward search fails or uses up its budget, a second search grows from the
    // destination back to the unit. TODO: confirm in which cases it finds a path.
    gc_start_search(search, GC_SEARCH_FORWARD, from.x, from.y, destination.x, destination.y,
                    terrain_class, corner_gap, tolerance);
    bool is_found = gc_update_search(search, expansion_budget) == GC_SEARCH_FOUND;
    if (!is_found) {
        gc_start_search(search, GC_SEARCH_BACKWARD, from.x, from.y, destination.x, destination.y,
                        terrain_class, corner_gap, tolerance);
        is_found = gc_update_search(search, expansion_budget) == GC_SEARCH_FOUND;
    }

    coordination_unstamp_parked();
    return is_found;
}


// `mover_steer_to` returns the steering input in [-1, 1] that turns the unit's heading toward
// `direction`, as the game's `SteerTo` (0x511400) does. The sign is -1 when `direction` lies
// counterclockwise from the heading, with y pointing up.
//
//   Map view, north up, with the heading pointing north:
//
//   direction to the left   \     ^ heading     /   direction to the right
//   gives -1                 \    |           /     gives +1
//                             \   |         /
//                                 o
//
float mover_steer_to(const Unit *unit, V2 direction) {
    bool is_left = direction.x * unit->heading.y < direction.y * unit->heading.x;
    float side = is_left ? -1.0f : 1.0f;
    float alignment = dot(direction, unit->heading);

    // A direction behind the unit gets full lock. For one ahead, the size is 1 - c^6, where `c`
    // is the cosine of the angle; it stays small near alignment and reaches 1 at 90 degrees.
    if (alignment >= 0) {
        float cos_squared = alignment * alignment / length_squared(direction);
        return side * (1 - cos_squared * cos_squared * cos_squared);
    }
    return side;
}


// `mover_steer_to_facing` steers toward the unit's facing direction, or returns 0 when the unit
// has none.
float mover_steer_to_facing(const Unit *unit) {
    if (length_squared(unit->facing) > 0)
        return mover_steer_to(unit, unit->facing);
    return 0;
}


// `mover_accelerate` adds one tick of acceleration along the drive direction, scaled by
// `throttle`. The drive direction points backward while the unit reverses.
void mover_accelerate(Unit *unit, float throttle) {
    float gain = unit->acceleration * sim_tick_seconds * throttle;
    V2 drive_direction = sim_get_drive_direction(unit);
    unit->velocity = add(unit->velocity, mul(drive_direction, gain));
}


// `mover_accelerate_toward_speed` picks the throttle that would close the gap to `target_speed`
// over `time_constant_seconds`. It never brakes: the throttle is clamped to [0, 1], and only
// friction slows the unit down.
void mover_accelerate_toward_speed(Unit *unit, float target_speed, float time_constant_seconds) {
    float v =
        dot(unit->velocity, sim_get_drive_direction(unit));        // speed along drive direction
    float rate = (target_speed - v) / time_constant_seconds;

    // The friction that `physics_apply_friction()` removes each tick is added back. Otherwise, the
    // unit would settle below `target_speed`.
    float a = rate + unit->unit_type->friction;        // acceleration needed
    float throttle = a / unit->acceleration;
    mover_accelerate(unit, clamp_float(throttle, 0, 1));
}
