// This file plans detours for formation members that get stuck behind terrain. When a member
// stops making progress and its target is out of sight, a short path search finds a way to a
// point ahead on its lane, and the member follows that path until its target is in sight again.

#include "sim.h"
#include "formation.h"

#define PROGRESS_CHECK_SECONDS 2.0f         // interval between progress checks
#define MIN_PROGRESS_METERS 1.0f            // less movement in one interval counts as stuck
#define STUCK_SLOT_METERS 6.0f              // units nearer to their slot never count as stuck
#define DETOUR_AHEAD_METERS 20.0f           // farthest detour end ahead of the unit
#define DETOUR_SEARCH_BUDGET 500            // search budget passed to `mover_search_path()`
#define DETOUR_TOLERANCE_METERS 2.0f        // the path may end this far from the detour end
#define DETOUR_LIMIT_SECONDS 20.0f          // longer detours are dropped


// `formation_reset_detour` drops the unit detour and restarts the progress check at the unit
// position.
void formation_reset_detour(Unit *unit) {
    unit->detour_count = 0;
    unit->detour_index = 0;
    unit->progress_check_position = unit->position;
    unit->progress_check_seconds = 0;
}


// `is_on_detour` checks whether the unit still has detour points left to drive to.
static bool is_on_detour(const Unit *unit) {
    return unit->detour_index < unit->detour_count;
}


// `has_made_no_progress` checks every `PROGRESS_CHECK_SECONDS` whether the unit has moved less
// than `MIN_PROGRESS_METERS` since the previous check. A unit within `STUCK_SLOT_METERS` of its
// slot never counts as stuck. TODO: confirm why.
static bool has_made_no_progress(Unit *unit, V2 slot) {
    unit->progress_check_seconds += sim_tick_seconds;
    if (unit->progress_check_seconds < PROGRESS_CHECK_SECONDS)
        return false;

    float moved = len(sub(unit->position, unit->progress_check_position));
    unit->progress_check_position = unit->position;
    unit->progress_check_seconds = 0;
    float d_slot = len(sub(slot, unit->position));
    return moved < MIN_PROGRESS_METERS && d_slot > STUCK_SLOT_METERS;
}


// `find_detour` searches a path to a lane point ahead of the unit and stores it as the unit
// detour. The end lies at the slot, but within `DETOUR_AHEAD_METERS` ahead of the unit. When
// no path is found, the detour stays empty.
static void find_detour(const Squad *squad, Unit *unit, float slot_distance) {
    // A lane point where the unit does not fit is replaced by the route point at the same
    // distance.
    float progress = unit->route_progress;
    float d_max = progress + DETOUR_AHEAD_METERS;
    float d_end = clamp_float(slot_distance, progress, d_max);
    V2 end = formation_get_lane_point(squad, unit, d_end);
    if (!maps_is_circle_clear(end, unit->unit_type->radius, unit->unit_type->terrain_class)) {
        V2 unused;
        end = route_get_extended_point(squad, d_end, &unused);
    }

    // The path comes back as x, y pairs in the shared `sim_path_points` buffer, and at most
    // `MAX_DETOUR_POINTS` points are kept.
    GcRequest search;
    bool is_found =
        mover_search_path(unit, end, DETOUR_TOLERANCE_METERS, DETOUR_SEARCH_BUDGET, &search);
    int count = 0;
    if (is_found)
        count = gc_get_path(&search, sim_path_points, MAX_DETOUR_POINTS);
    gc_free_request(&search);
    for (int point_index = 0; point_index < count; point_index++)
        unit->detour[point_index] = sim_get_pair_point(sim_path_points, point_index);
    unit->detour_count = count;
    unit->detour_index = 0;
    unit->detour_seconds = 0;
}


// `formation_follow_detour` replaces `target` with the next detour point while the unit is on a
// detour, and returns true then. A detour starts when the unit is stuck and its target is out of
// sight, and ends when the target is in sight again or after `DETOUR_LIMIT_SECONDS`.
bool formation_follow_detour(const Squad *squad, Unit *unit, V2 slot, float slot_distance,
                             V2 *target) {
    // The progress check pauses during a detour.
    bool is_stuck = !is_on_detour(unit) && has_made_no_progress(unit, slot);
    if (is_stuck && !maps_is_way_clear(unit, *target))
        find_detour(squad, unit, slot_distance);
    if (!is_on_detour(unit))
        return false;

    // Advance past the next detour points while they are within `reach` of the unit.
    unit->detour_seconds += sim_tick_seconds;
    while (is_on_detour(unit)) {
        V2 point = unit->detour[unit->detour_index];
        if (len(sub(point, unit->position)) > unit->reach)
            break;
        unit->detour_index++;
    }

    // Ending the detour, also after its last point, restarts the progress check.
    bool is_target_in_sight = maps_is_way_clear(unit, *target);
    if (is_target_in_sight || unit->detour_seconds > DETOUR_LIMIT_SECONDS)
        unit->detour_index = unit->detour_count;
    if (!is_on_detour(unit)) {
        formation_reset_detour(unit);
        return false;
    }
    *target = unit->detour[unit->detour_index];
    return true;
}
