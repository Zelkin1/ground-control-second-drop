// This file measures squad shapes and applies the speed caps that coordinate moving squads with
// each other.

#include "sim.h"
#include "formation.h"

#define CAP_WAIT_SPEED 0.2f          // a lower speed cap counts as waiting
#define GIVE_UP_SECONDS 15.0f        // longer waits suspend coordination
#define IGNORE_SECONDS 5.0f          // how long coordination then stays suspended


// `coordination_measure_shape` measures the squad extent from its member slots and route progress:
// the front edge and the half width in the formation frame, the rear edge as a route distance, and
// the lowest member top speed. Each edge includes the member radius.
//
//   Formation frame, facing along the route, with the anchor A at the origin:
//
//                ^ slot y (ahead)
//         o      |      o   <- front_meters: largest slot y + r
//                A-------> slot x
//         o      |      o
//      |<------->|<------->|   half_width: largest |slot x| + r, on either side
//
FormationShape coordination_measure_shape(const Squad *squad) {
    FormationShape shape = {
        .front_meters = 0,
        .half_width = 0,
        .rear_progress = LARGE_VALUE,
        .squad_top_speed = LARGE_VALUE,
    };
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *unit = &sim_units[unit_index];
        float r = unit->unit_type->radius;        // member radius
        V2 slot = unit->slot_position;
        float front = slot.y + r;
        float side = fabsf(slot.x) + r;
        float rear = unit->route_progress - r;
        shape.front_meters = fmaxf(shape.front_meters, front);
        shape.half_width = fmaxf(shape.half_width, side);
        shape.rear_progress = fminf(shape.rear_progress, rear);
        shape.squad_top_speed = fminf(shape.squad_top_speed, unit->top_speed);
    }
    return shape;
}


// `update_give_up` suspends coordination for `IGNORE_SECONDS` after the squad speed cap has
// held the squad nearly still for `GIVE_UP_SECONDS`. Without it, two squads that give way to
// each other could block each other forever.
static void update_give_up(Squad *squad) {
    if (squad->speed_cap < CAP_WAIT_SPEED)
        squad->speed_cap_wait_seconds += sim_tick_seconds;
    else
        squad->speed_cap_wait_seconds = 0;
    if (squad->speed_cap_wait_seconds > GIVE_UP_SECONDS) {
        squad->speed_cap_wait_seconds = 0;
        squad->ignore_coordination_seconds = IGNORE_SECONDS;
    }
}


// `coordination_coordinate_squads` sets each squad speed cap for this tick, and
// `formation_advance_anchor()` applies the cap to the anchor speed. The cap comes from yielding to
// other squads with the move-ahead switch, and is lifted while coordination is suspended.
void coordination_coordinate_squads(void) {
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        Squad *squad = &sim_squads[squad_index];
        squad->ignore_coordination_seconds -= sim_tick_seconds;
        squad->speed_cap = NO_LIMIT;
        if (switches_is_squad_coordination_on)
            squad->speed_cap = squad->yield_speed_cap;

        // The wait timer runs on the yield cap even while coordination is suspended.
        update_give_up(squad);
        if (squad->ignore_coordination_seconds > 0)
            squad->speed_cap = NO_LIMIT;
    }
}
