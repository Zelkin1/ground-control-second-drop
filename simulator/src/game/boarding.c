// boarding.c moves units that board another unit, the carrier (`target_unit_index`): such a unit
// chases its carrier, boards it when close, and then rides inside it.

#include "sim.h"

#define BOARDING_RADII 2.0f        // center distance for boarding, in carrier radii


// is_chasing tells whether `unit` has a carrier and has not boarded it yet.
bool is_chasing(const Unit *unit) {
    return unit->target_unit_index != NO_TARGET_UNIT && !unit->is_carried;
}


// board_squad_mates puts the members of the `boarded` unit's squad that chase the same carrier
// into it as well.
static void board_squad_mates(const Unit *boarded) {
    const Squad *squad = &squads[boarded->squad_index];
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        Unit *mate = &units[unit_index];
        if (is_chasing(mate) && mate->target_unit_index == boarded->target_unit_index)
            mate->is_carried = true;
    }
}


// board_if_close puts `unit` into its carrier when it is within `BOARDING_RADII` carrier radii.
// With `--squadboarding`, the other members chasing the same carrier board with it.
void board_if_close(Unit *unit) {
    const Unit *carrier = &units[unit->target_unit_index];
    float boarding_distance = BOARDING_RADII * carrier->unit_type->radius;
    float distance_squared = length_squared(sub(carrier->position, unit->position));
    if (distance_squared > boarding_distance * boarding_distance)
        return;
    unit->is_carried = true;
    if (is_squad_boarding_on)
        board_squad_mates(unit);
}


// aim_at_carrier sets the waypoint of a chasing unit to the current carrier position, each tick,
// because the carrier can move.
void aim_at_carrier(Unit *unit) {
    // A stopped unit starts again by turning toward the carrier before it accelerates.
    if (unit->is_stopped) {
        unit->is_stopped = false;
        unit->is_reorienting = true;
    }

    // Queued waypoints are dropped, and the carrier counts as a middle waypoint, not as the route
    // end. The game reduces the throttle only near the last waypoint, the final parking spot.
    // `reach_mid` is 1 m, because the game's `Mover::SetReachMid` (0x50ee40) ignores its argument.
    // TODO: confirm the effect on the unit's speed near the carrier.
    unit->waypoint = units[unit->target_unit_index].position;
    unit->waypoint_count = 0;
    unit->is_last_waypoint = false;
    unit->reach = unit->reach_mid;
}


bool is_carrier_chase_due(const Squad *squad) {
    if (!is_formation_boarding_on || squad->unit_count == 0)
        return false;
    int carrier_index = units[squad->first_unit_index].target_unit_index;
    if (carrier_index == NO_TARGET_UNIT)
        return false;
    float end_distance = squad->route_length - ROUTE_END_EPSILON_METERS;
    if (squad->anchor_distance >= end_distance)
        return true;
    const Unit *carrier = &units[carrier_index];
    float boarding_distance = BOARDING_RADII * carrier->unit_type->radius;
    float distance_squared = length_squared(sub(carrier->position, squad->destination));
    return distance_squared > boarding_distance * boarding_distance;
}


// ride_in_carrier keeps a boarded unit at the position and heading of its carrier, stopped.
void ride_in_carrier(Unit *unit) {
    const Unit *carrier = &units[unit->target_unit_index];
    unit->position = carrier->position;
    unit->angle = carrier->angle;
    unit->heading = carrier->heading;
    unit->velocity = v2(0, 0);
    unit->waypoint = carrier->position;
    unit->is_stopped = true;
    unit->is_reorienting = false;
}
