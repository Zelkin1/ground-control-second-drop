// boarding.c moves units that board another unit, the carrier (`target_unit_index`): such a unit
// chases its carrier, boards it when close, and then rides inside it.

#include "sim.h"

#define BOARDING_RADII 2.0f        // center distance for boarding, in carrier radii


// `boarding_is_chasing` tells whether `unit` has a carrier and has not boarded it yet.
bool boarding_is_chasing(const Unit *unit) {
    return unit->target_unit_index != NO_TARGET_UNIT && !unit->is_carried;
}


// board_squad_mates puts the members of the `boarded` unit's squad that chase the same carrier
// into it as well.
static void board_squad_mates(const Unit *boarded) {
    const Squad *squad = &sim_squads[boarded->squad_index];
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        Unit *mate = &sim_units[unit_index];
        if (boarding_is_chasing(mate) && mate->target_unit_index == boarded->target_unit_index)
            mate->is_carried = true;
    }
}


// `boarding_board_if_close` puts `unit` into its carrier when it is within `BOARDING_RADII`
// carrier radii.
// With `--squadboarding`, the other members chasing the same carrier board with it.
void boarding_board_if_close(Unit *unit) {
    const Unit *carrier = &sim_units[unit->target_unit_index];
    float boarding_distance = BOARDING_RADII * carrier->unit_type->radius;
    float distance_squared = length_squared(sub(carrier->position, unit->position));
    if (distance_squared > boarding_distance * boarding_distance)
        return;
    unit->is_carried = true;
    if (switches_is_squad_boarding_on)
        board_squad_mates(unit);
}


// `boarding_aim_at_carrier` sets the waypoint of a chasing unit to the current carrier position.
// It runs each tick, because the carrier can move.
void boarding_aim_at_carrier(Unit *unit) {
    // A stopped unit starts again by turning toward the carrier before it accelerates.
    if (unit->is_stopped) {
        unit->is_stopped = false;
        unit->is_reorienting = true;
    }

    // Queued waypoints are dropped, and the carrier counts as a middle waypoint, not as the route
    // end. The game reduces the throttle only near the last waypoint, the final parking spot.
    // `reach_mid` is 1 m, because the game's `Mover::SetReachMid` (0x50ee40) ignores its argument.
    // TODO: confirm the effect on the unit's speed near the carrier.
    unit->waypoint = sim_units[unit->target_unit_index].position;
    unit->waypoint_count = 0;
    unit->is_last_waypoint = false;
    unit->reach = unit->reach_mid;
}


// `find_chased_carrier` returns the carrier that the first member of `squad` chases. It returns
// NULL without `--formationboarding`, for an empty squad, or when the member chases no carrier.
static const Unit *find_chased_carrier(const Squad *squad) {
    if (!switches_is_formation_boarding_on || squad->unit_count == 0)
        return NULL;
    int carrier_index = sim_units[squad->first_unit_index].target_unit_index;
    if (carrier_index == NO_TARGET_UNIT)
        return NULL;
    return &sim_units[carrier_index];
}


// `has_carrier_left` tells whether `carrier` is more than `BOARDING_RADII` carrier radii from the
// squad destination, where the formation route ends.
static bool has_carrier_left(const Squad *squad, const Unit *carrier) {
    float boarding_distance = BOARDING_RADII * carrier->unit_type->radius;
    float distance_squared = length_squared(sub(carrier->position, squad->destination));
    return distance_squared > boarding_distance * boarding_distance;
}


// `is_at_route_end` tells whether the squad anchor is within `ROUTE_END_EPSILON_METERS` of the
// route end.
static bool is_at_route_end(const Squad *squad) {
    float end_distance = squad->route_length - ROUTE_END_EPSILON_METERS;
    return squad->anchor_distance >= end_distance;
}


// `boarding_is_carrier_chase_due` ends the formation at the route end, before its members park.
// Two squads that board one carrier get final parking positions around the same point, and
// members that drove into these positions would block each other.
bool boarding_is_carrier_chase_due(const Squad *squad) {
    const Unit *carrier = find_chased_carrier(squad);
    return carrier && is_at_route_end(squad) && !has_carrier_left(squad, carrier);
}


// `boarding_replan_carrier_chase` moves the squad destination to the carrier. The formation then
// follows a moving carrier instead of handing its members to the game chase.
bool boarding_replan_carrier_chase(Squad *squad) {
    const Unit *carrier = find_chased_carrier(squad);
    if (!carrier || !has_carrier_left(squad, carrier))
        return false;

    // At the route end, the search starts at once; otherwise, the squad would stand at the old
    // route end until `CARRIER_REPLAN_SECONDS` pass.
    float replan_age = sim_now_seconds - squad->last_carrier_replan_seconds;
    if (!is_at_route_end(squad) && replan_age < CARRIER_REPLAN_SECONDS)
        return false;

    // The search runs as a reroute: the anchor keeps its speed instead of braking at the new
    // route, and the grid gets no move-ahead stamps.
    squad->last_carrier_replan_seconds = sim_now_seconds;
    squad->destination = carrier->position;
    squad->is_rerouting = true;
    squad->is_move_ahead_reroute = false;
    sim_start_route_search(squad);
    return true;
}


// `boarding_ride_in_carrier` keeps a boarded unit stopped at the position and heading of its
// carrier.
void boarding_ride_in_carrier(Unit *unit) {
    const Unit *carrier = &sim_units[unit->target_unit_index];
    unit->position = carrier->position;
    unit->angle = carrier->angle;
    unit->heading = carrier->heading;
    unit->velocity = v2(0, 0);
    unit->waypoint = carrier->position;
    unit->is_stopped = true;
    unit->is_reorienting = false;
}
