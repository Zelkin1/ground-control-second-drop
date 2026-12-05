#include <stdlib.h>
#include <string.h>

#include "sim.h"
#include "formation.h"
#include "neural.h"
#include "distance_field.h"
#include "path_search.h"

// Squad orders: this file runs the route search at an order, sets up the move (final parking
// positions and the routes of the members), and handles the arrival. It copies the game's squad
// (see docs/game/movement.md) and adds the set-ups of the formation modes and of neural pathing.

#define SQUAD_SEARCH_BUDGET 60                    // expansions per tick, as in the game
#define SQUAD_SEARCH_TOLERANCE_METERS 0.0f        // the route ends exactly at the destination
#define MIN_FACING_LENGTH_SQUARED 1e-5f           // shorter facings become zero, as in the game
#define MIN_LAST_REACH_METERS 1.0f                // smallest reach of the final parking position
#define STRAGGLER_MIN_MEMBERS 3                   // smaller squads get no straggler timer
#define STRAGGLER_WAIT_SECONDS 20.0f              // see `update_arrival()`
#define NO_STRAGGLER_TIMER (-1.0f)
#define FULL_SEARCH_BUDGET 500        // the game ends every search at 500 expansions

// The squad route before `store_found_route()` replaced it, restored by `fail_move()`. One copy
// serves every squad: each caller restores it right after the replacement fails.
static V2 saved_route[MAX_WAYPOINTS];
static int saved_route_count;

// Per squad: the route search of the order runs again without the parked squads stamped,
// after the stamped search failed (`update_search()`)
static bool is_unstamped_search[MAX_SQUADS];

// Set-ups of `--setupthreads` on the worker threads, one per squad, and the count of those that
// `squad_finish_threaded_set_ups()` must still finish
static ThreadedSetUp threaded_set_ups[MAX_SQUADS];
static int waiting_set_up_count;

// A route search of `--neuralparallel` on a worker thread. The forward search uses the
// terrain class and corner gap of the front unit, stored at the order.
typedef struct {
    Squad *squad;
    int forward_terrain_class;
    float forward_corner_gap;
    PathSearch search;
    bool is_ready;        // route and distance field found
} RoutePlan;

// Each worker thread stamps the parked units on its own copy of the terrain grid, and gets the
// path points of a plan as x, y pairs.
static RoutePlan route_plans[MAX_SQUADS];
static _Thread_local uint8_t *plan_grid;
static _Thread_local float plan_points[2 * MAX_WAYPOINTS];

// Route searches started so far; the simulator compares it to find the ticks with an order.
int squad_route_search_count;


// `find_closest_member` returns the index of the squad member nearest to `point`.
static int find_closest_member(const Squad *squad, V2 point) {
    int best_index = squad->first_unit_index;
    float best_distance_squared = length_squared(sub(sim_units[best_index].position, point));
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        float distance_squared = length_squared(sub(sim_units[unit_index].position, point));
        if (distance_squared < best_distance_squared) {
            best_index = unit_index;
            best_distance_squared = distance_squared;
        }
    }
    return best_index;
}


// `is_parallel_planning_active` tells whether the route searches run on the worker threads:
// `--neuralparallel` with neural planning.
static bool is_parallel_planning_active(void) {
    return switches_is_neural_parallel_on && neural_is_planning_active();
}


// `sim_start_route_search` starts the route search of `squad` from its front unit, the member
// nearest to the destination, like the game's `ProcessOrder` (0x50ac20). With parallel
// planning, it only stores the search settings for `plan_route()`.
void sim_start_route_search(Squad *squad) {
    formation_note_reroute_anchor(squad);
    is_unstamped_search[squad->squad_index] = false;
    int front_unit_index = find_closest_member(squad, squad->destination);
    const Unit *front_unit = &sim_units[front_unit_index];
    squad->start_position = front_unit->position;
    squad->is_backward_search = false;

    V2 start = squad->start_position;
    V2 end = squad->destination;
    int terrain_class = front_unit->unit_type->terrain_class;
    float corner_gap = mover_get_corner_gap(front_unit);
    if (is_parallel_planning_active()) {
        RoutePlan *plan = &route_plans[squad->squad_index];
        plan->forward_terrain_class = terrain_class;
        plan->forward_corner_gap = corner_gap;
    } else {
        coordination_stamp_parked_for_search(squad, start, end);
        gc_start_search(&squad->search, GC_SEARCH_FORWARD, start.x, start.y, end.x, end.y,
                        terrain_class, corner_gap, SQUAD_SEARCH_TOLERANCE_METERS);
        coordination_unstamp_parked();
    }
    squad->state = SQUAD_SEARCHING;
    squad_route_search_count++;
}


// `squad_order_move` gives `squad` a move order to `destination`: it clears the coordination state
// of the last order and starts the route search. As in the game, the facing defaults to the
// direction from the search start to the destination.
void squad_order_move(Squad *squad, V2 destination) {
    squad->destination = destination;
    squad->is_rerouting = false;
    squad->is_settled = false;

    // No yields to other squads yet and no speed cap; the first pass trial and the first carrier
    // re-plan may run at once.
    memset(squad->is_avoiding_parking, 0, sizeof squad->is_avoiding_parking);
    memset(squad->is_avoiding_moving, 0, sizeof squad->is_avoiding_moving);
    for (int other_index = 0; other_index < MAX_SQUADS; other_index++)
        squad->last_yield_seconds[other_index] = -LARGE_VALUE;
    squad->last_pass_trial_seconds = -LARGE_VALUE;
    squad->last_carrier_replan_seconds = -LARGE_VALUE;
    squad->is_move_ahead_reroute = false;
    squad->yield_speed_cap = NO_LIMIT;
    squad->yield_to_index = NO_SQUAD;

    sim_start_route_search(squad);
    squad->facing = sub(destination, squad->start_position);
    squad->order_time_seconds = sim_now_seconds;
    squad->start_time_seconds = NOT_STARTED_SECONDS;
}


// `do_segments_cross` tells whether two segments cross. Segments that only touch, or that lie
// on one line, do not count.
static bool do_segments_cross(V2 first_start, V2 first_end, V2 second_start, V2 second_end) {
    V2 first = sub(first_end, first_start);
    V2 second = sub(second_end, second_start);
    float second_start_side = det2(first, sub(second_start, first_start));
    float second_end_side = det2(first, sub(second_end, first_start));
    float first_start_side = det2(second, sub(first_start, second_start));
    float first_end_side = det2(second, sub(first_end, second_start));
    return second_start_side * second_end_side < 0 && first_start_side * first_end_side < 0;
}


// `count_path_crossings` counts the member pairs with crossing straight lines from start position
// to final parking position. The count measures how much the members cross each other's ways.
static int count_path_crossings(const Squad *squad) {
    int count = 0;
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int first_index = squad->first_unit_index; first_index < end_index; first_index++) {
        const Unit *first = &sim_units[first_index];
        for (int second_index = first_index + 1; second_index < end_index; second_index++) {
            const Unit *second = &sim_units[second_index];
            count += do_segments_cross(first->start_position, first->parking_position,
                                       second->start_position, second->parking_position);
        }
    }
    return count;
}


// `set_spread_reference` stores the spread of the final formation: the largest distance of a
// final parking position from their center. The metrics and the neural inputs count only the
// spread beyond it. `parking_positions` holds x, y pairs.
static void set_spread_reference(Squad *squad, const float *parking_positions) {
    V2 center = v2(0, 0);
    for (int parking_index = 0; parking_index < squad->unit_count; parking_index++)
        center = add(center, sim_get_pair_point(parking_positions, parking_index));
    center = mul(center, 1.0f / (float)squad->unit_count);

    squad->spread_reference = 0;
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *unit = &sim_units[unit_index];
        float spread = len(sub(unit->parking_position, center));
        if (spread > squad->spread_reference)
            squad->spread_reference = spread;
    }
}


// `get_parking_index` returns the index of the final parking position of member `member_index`.
// With `is_flipped`, the positions count from the end, as in the game's `SlotFor` (0x508030).
static int get_parking_index(const Squad *squad, int member_index) {
    if (squad->is_flipped)
        return squad->unit_count - 1 - member_index;
    return member_index;
}


// `get_last_reach` returns the reach of the final parking position of `unit`: its radius, at
// least `MIN_LAST_REACH_METERS`, as the game's `SetReachLast` stores it.
static float get_last_reach(const Unit *unit) {
    float radius = unit->unit_type->radius;
    return radius < MIN_LAST_REACH_METERS ? MIN_LAST_REACH_METERS : radius;
}


// `store_found_route` copies the path of the finished search to `route` and returns its point
// count. The squad route becomes the search start followed by that path; the old route goes to
// `saved_route`, and the search request is reset for the next search.
static int store_found_route(Squad *squad, V2 *route) {
    saved_route_count = squad->route_count;
    memcpy(saved_route, squad->route, (size_t)squad->route_count * sizeof(V2));

    // The path gets at most `MAX_WAYPOINTS - 1` points: `squad->route` holds the search start
    // before them, and a full path would write one entry past the array.
    int count = gc_get_path(&squad->search, sim_path_points, MAX_WAYPOINTS - 1);
    for (int point_index = 0; point_index < count; point_index++)
        route[point_index] = sim_get_pair_point(sim_path_points, point_index);
    squad->route[0] = squad->start_position;
    size_t path_bytes = (size_t)count * sizeof(V2);
    memcpy(&squad->route[1], &route[0], path_bytes);
    squad->route_count = count + 1;
    gc_free_request(&squad->search);
    gc_init_request(&squad->search);
    return count;
}


// `lay_out_parking_positions` lays out the final parking positions at the route end, like the
// game's formation setter (0x507ee0), and returns false when the layout fails. It writes the
// positions as x, y pairs to `parking_positions`, and the normalized squad facing to `facing`.
static bool lay_out_parking_positions(Squad *squad, const V2 *route, int point_count,
                                      float *parking_positions, V2 *facing) {
    *facing = squad->facing;
    if (length_squared(*facing) <= MIN_FACING_LENGTH_SQUARED)
        *facing = v2(0, 0);
    else
        *facing = mul(*facing, 1 / len(*facing));

    // Unless `--gamelayout` is on, parked units count as blocking terrain for the layout.
    const Unit *first = &sim_units[squad->first_unit_index];
    if (!switches_is_game_layout_on)
        coordination_stamp_parked(squad, squad->start_position, squad->destination);
    bool is_laid_out = false;
    if (point_count > 0) {
        V2 end = route[point_count - 1];
        float radius = first->unit_type->radius;
        int terrain_class = first->unit_type->terrain_class;
        is_laid_out =
            gc_lay_out_formation(end.x, end.y, facing->x, facing->y, squad->unit_count, radius,
                                 terrain_class, squad->formation_type, parking_positions);
    }
    coordination_unstamp_parked();
    if (!is_laid_out)
        return false;
    if (switches_is_smooth_route_on && sim_is_formation_mode()) {
        coordination_shift_parking_positions(squad, parking_positions);
        coordination_free_parking_positions(squad, parking_positions);
    }

    // As in the game, a facing against the last one reverses the order of the members for the
    // final parking positions.
    if (dot(*facing, squad->last_facing) < 0)
        squad->is_flipped = !squad->is_flipped;
    squad->last_facing = *facing;
    return true;
}


// `fail_move` denies the move of `squad` when its search or layout failed. With
// `--smoothroute`, a failed re-route instead keeps the old route; `has_stored_route` tells
// whether `store_found_route()` already replaced that route.
static void fail_move(Squad *squad, bool has_stored_route) {
    squad->is_move_ahead_reroute = false;
    if (!switches_is_smooth_route_on || !squad->is_rerouting) {
        squad->state = SQUAD_DENIED;
        return;
    }

    if (has_stored_route) {
        memcpy(squad->route, saved_route, (size_t)saved_route_count * sizeof(V2));
        squad->route_count = saved_route_count;
    } else {
        gc_free_request(&squad->search);
        gc_init_request(&squad->search);
    }
    squad->state = SQUAD_MOVING;
}


// `start_squad_move` sets `squad` moving once its members have their routes, and records the
// values that the metrics compare with. A re-route keeps the start time of the order.
static void start_squad_move(Squad *squad, const float *parking_positions) {
    // In a teacher mode of neural pathing, the neural inputs still need the squad distance field.
    bool has_teacher = neural_is_pathing_active() && !neural_is_planning_active();
    if (has_teacher)
        neural_compute_squad_field(squad);
    squad->is_move_ahead_reroute = false;
    set_spread_reference(squad, parking_positions);
    squad->crossing_count += count_path_crossings(squad);
    squad->state = SQUAD_MOVING;
    squad->straggler_seconds = NO_STRAGGLER_TIMER;
    if (squad->start_time_seconds == NOT_STARTED_SECONDS)
        squad->start_time_seconds = sim_now_seconds;
}


// `set_up_move` sets up the move of `squad` once its search found a route. The formation modes
// plan the formation route; otherwise each member gets the route as in the game's
// `SetupCalculatedMove` (0x50a7d0).
static void set_up_move(Squad *squad) {
    // Static: `MAX_WAYPOINTS` points take 32 KB, too much for the stack. TODO: confirm.
    static V2 route[MAX_WAYPOINTS];
    float parking_positions[2 * MAX_UNITS];
    V2 facing;
    int count = store_found_route(squad, route);
    if (!lay_out_parking_positions(squad, route, count, parking_positions, &facing)) {
        fail_move(squad, true);
        return;
    }

    if (sim_is_formation_mode()) {
        coordination_stamp_parked(squad, squad->start_position, squad->destination);
        formation_set_up(squad, parking_positions, facing);
        coordination_unstamp_parked();
    } else {
        // As in the game, every waypoint before the last counts as reached within 1 m.
        for (int member_index = 0; member_index < squad->unit_count; member_index++) {
            int unit_index = squad->first_unit_index + member_index;
            Unit *unit = &sim_units[unit_index];
            int parking_index = get_parking_index(squad, member_index);
            unit->parking_position = sim_get_pair_point(parking_positions, parking_index);
            unit->reach_last = get_last_reach(unit);
            unit->reach_mid = MID_REACH_METERS;
            movement_set_move(unit, route, count, facing, unit->parking_position);
        }
    }
    start_squad_move(squad, parking_positions);
}


// `assign_neural_parking` gives each member its final parking position and the final facing
// for neural pathing, and starts it from a zero target speed along its heading. Neural pathing
// drives without a waypoint list.
static void assign_neural_parking(Squad *squad, const float *parking_positions, V2 facing) {
    for (int member_index = 0; member_index < squad->unit_count; member_index++) {
        int unit_index = squad->first_unit_index + member_index;
        Unit *unit = &sim_units[unit_index];
        int parking_index = get_parking_index(squad, member_index);
        unit->parking_position = sim_get_pair_point(parking_positions, parking_index);
        unit->reach_last = get_last_reach(unit);
        unit->waypoint = unit->parking_position;
        unit->facing = facing;
        unit->is_stopped = false;
        unit->target_speed = 0;
        unit->target_direction = unit->heading;
    }
}


// `start_neural_move_on_path` lays out the final parking positions at the end of `path` and
// starts the neural move of `squad`, or fails the move.
static void start_neural_move_on_path(Squad *squad, const V2 *path, int point_count,
                                      bool has_stored_route) {
    float parking_positions[2 * MAX_UNITS];
    V2 facing;
    if (!lay_out_parking_positions(squad, path, point_count, parking_positions, &facing)) {
        fail_move(squad, has_stored_route);
        return;
    }
    assign_neural_parking(squad, parking_positions, facing);
    start_squad_move(squad, parking_positions);
}


// `start_neural_move` starts the neural move of `squad` after the game's path search found its
// route, once the distance field of its destination is computed.
static void start_neural_move(Squad *squad) {
    static V2 route[MAX_WAYPOINTS];
    int count = store_found_route(squad, route);
    if (!neural_compute_squad_field(squad)) {
        fail_move(squad, true);
        return;
    }
    start_neural_move_on_path(squad, route, count, true);
}


// `plan_route` runs on a worker thread for `--neuralparallel`. It searches the route of one
// squad within the call, with the C copy of the game's path search, then computes the squad
// distance field, and sets `is_ready` when both succeed.
static void plan_route(void *argument) {
    // The worker thread keeps its grid copy for later plans. Without memory, the plan stays
    // not ready, and the move fails.
    RoutePlan *plan = argument;
    Squad *squad = plan->squad;
    plan->is_ready = false;
    if (!plan_grid)
        plan_grid = malloc(GC_GRID_BYTES);
    if (!plan_grid)
        return;

    gc_copy_grid(plan_grid);
    gc_use_grid(plan_grid);
    V2 start = squad->start_position;
    V2 end = squad->destination;
    coordination_stamp_parked_for_search(squad, start, end);
    PathSearch *search = &plan->search;
    route_start_path_search(search, GC_SEARCH_FORWARD, start.x, start.y, end.x, end.y,
                            plan->forward_terrain_class, plan->forward_corner_gap,
                            SQUAD_SEARCH_TOLERANCE_METERS);
    int result = route_update_path_search(search, FULL_SEARCH_BUDGET);

    // As in the game, the backward search uses the terrain class and corner gap of the first
    // member, not of the front unit.
    if (result == GC_SEARCH_FAILED) {
        const Unit *first = &sim_units[squad->first_unit_index];
        int terrain_class = first->unit_type->terrain_class;
        float corner_gap = mover_get_corner_gap(first);
        route_start_path_search(search, GC_SEARCH_BACKWARD, start.x, start.y, end.x, end.y,
                                terrain_class, corner_gap, SQUAD_SEARCH_TOLERANCE_METERS);
        squad->is_backward_search = true;
        result = route_update_path_search(search, FULL_SEARCH_BUDGET);
    }
    coordination_unstamp_parked();
    gc_use_grid(NULL);
    if (result != GC_SEARCH_FOUND)
        return;

    // The first route entry holds the search start.
    int max_count = MAX_WAYPOINTS - 1;
    int count = route_get_path_search_points(search, plan_points, max_count);
    squad->route[0] = start;
    for (int point_index = 0; point_index < count; point_index++)
        squad->route[point_index + 1] = sim_get_pair_point(plan_points, point_index);
    squad->route_count = count + 1;
    plan->is_ready = neural_compute_squad_field(squad);
}


// `finish_route_plan` starts the move of a planned squad on the main thread, or fails it.
static void finish_route_plan(const RoutePlan *plan) {
    Squad *squad = plan->squad;
    if (!plan->is_ready) {
        fail_move(squad, false);
        return;
    }

    int count = squad->route_count - 1;
    start_neural_move_on_path(squad, &squad->route[1], count, false);
}


// `squad_plan_neural_routes` runs the route searches of all searching squads on the worker threads
// at once. It then starts their moves one after the other, in squad order.
void squad_plan_neural_routes(void) {
    if (!is_parallel_planning_active())
        return;

    neural_prepare_distance_fields();

    int plan_count = 0;
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        Squad *squad = &sim_squads[squad_index];
        if (squad->state != SQUAD_SEARCHING)
            continue;
        RoutePlan *plan = &route_plans[squad_index];
        plan->squad = squad;
        workers_submit_job(plan_route, plan);
        plan_count++;
    }
    if (plan_count == 0)
        return;

    workers_wait_for_jobs();
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        if (sim_squads[squad_index].state == SQUAD_SEARCHING)
            finish_route_plan(&route_plans[squad_index]);
    }
}


// `begin_threaded_set_up` stores the route and the final parking positions of `squad`, and
// hands its route smoothing to a worker thread; `squad_finish_threaded_set_ups()` ends the set-up.
static void begin_threaded_set_up(Squad *squad) {
    static V2 route[MAX_WAYPOINTS];
    int count = store_found_route(squad, route);
    if (!lay_out_parking_positions(squad, route, count, squad->set_up_parking_positions,
                                   &squad->set_up_facing)) {
        fail_move(squad, true);
        return;
    }
    ThreadedSetUp *set_up = &threaded_set_ups[squad->squad_index];
    set_up->is_waiting = true;
    waiting_set_up_count++;
    formation_submit_threaded_smoothing(set_up, squad);
}


// `squad_finish_threaded_set_ups` waits for the threaded set-ups, finishes them, and starts the
// moves of their squads, in squad order.
void squad_finish_threaded_set_ups(void) {
    if (waiting_set_up_count == 0)
        return;
    workers_wait_for_jobs();

    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        ThreadedSetUp *set_up = &threaded_set_ups[squad_index];
        if (!set_up->is_waiting)
            continue;
        Squad *squad = set_up->squad;
        formation_finish_threaded_set_up(set_up);
        start_squad_move(squad, squad->set_up_parking_positions);
        set_up->is_waiting = false;
    }
    waiting_set_up_count = 0;
}


// `update_search` runs one tick of the route search of `squad`, like the game's
// `CalculatingMoveOrderLogic` (0x50a6a0), and sets up the move once a route is found. A failed
// forward search starts the backward search. When both fail, the order of a new move searches
// once more without stamps; otherwise, the move fails.
static void update_search(Squad *squad) {
    // As in the game, the backward search uses the terrain class and corner gap of the first
    // member. With `--fullsearch`, it runs in the same tick.
    bool is_full_search = switches_is_full_search_on;
    int budget = is_full_search ? FULL_SEARCH_BUDGET : SQUAD_SEARCH_BUDGET;
    bool is_unstamped = is_unstamped_search[squad->squad_index];
    if (!is_unstamped)
        coordination_stamp_parked_for_search(squad, squad->start_position, squad->destination);
    int result = gc_update_search(&squad->search, budget);
    bool has_failed = result == GC_SEARCH_FAILED;
    bool must_start_backward = has_failed && !squad->is_backward_search;
    if (must_start_backward) {
        const Unit *first = &sim_units[squad->first_unit_index];
        V2 start = squad->start_position;
        V2 end = squad->destination;
        int terrain_class = first->unit_type->terrain_class;
        float corner_gap = mover_get_corner_gap(first);
        gc_start_search(&squad->search, GC_SEARCH_BACKWARD, start.x, start.y, end.x, end.y,
                        terrain_class, corner_gap, SQUAD_SEARCH_TOLERANCE_METERS);
        squad->is_backward_search = true;
    }
    if (must_start_backward && is_full_search)
        result = gc_update_search(&squad->search, budget);
    coordination_unstamp_parked();

    // The set-up depends on the planning: neural, on worker threads, or at once. A backward search
    // that still has to run delays the denial.
    bool is_neural = neural_is_planning_active();
    bool is_hand_made = neural_is_hand_made_planning_active();
    bool can_thread = is_hand_made && switches_is_smooth_route_on;
    bool is_threaded = switches_is_set_up_threads_on && can_thread;
    bool has_backward_to_run = must_start_backward && !is_full_search;
    bool is_denied = result == GC_SEARCH_FAILED && !has_backward_to_run;

    // A destination inside the stamped cells of a parked squad has no stamped path. The mod
    // then keeps the game route; the game searched it without stamps
    // (`take_route_around_parked()`, bridge.c). The simulator would otherwise deny moves that
    // the mod lets through. A re-route still fails, and with `--smoothroute`, `fail_move()` keeps
    // its old route.
    bool can_search_unstamped =
        !is_unstamped && !squad->is_rerouting && sim_avoid_mode != AVOID_ORIGINAL;
    if (is_denied && can_search_unstamped) {
        is_unstamped_search[squad->squad_index] = true;
        squad->is_backward_search = false;
        const Unit *front_unit = &sim_units[find_closest_member(squad, squad->destination)];
        V2 start = squad->start_position;
        V2 end = squad->destination;
        gc_start_search(&squad->search, GC_SEARCH_FORWARD, start.x, start.y, end.x, end.y,
                        front_unit->unit_type->terrain_class, mover_get_corner_gap(front_unit),
                        SQUAD_SEARCH_TOLERANCE_METERS);
        return;
    }
    if (result == GC_SEARCH_FOUND && is_neural) {
        start_neural_move(squad);
    } else if (result == GC_SEARCH_FOUND && is_threaded)
        begin_threaded_set_up(squad);
    else if (result == GC_SEARCH_FOUND)
        set_up_move(squad);
    else if (is_denied)
        fail_move(squad, false);
}


// `update_arrival` runs the game's straggler timer and returns whether `squad` has arrived:
// when every member has stopped, or `STRAGGLER_WAIT_SECONDS` after at most one member still
// moves, in squads of at least `STRAGGLER_MIN_MEMBERS` members.
static bool update_arrival(Squad *squad) {
    int stopped_count = 0;
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++)
        stopped_count += sim_units[unit_index].is_stopped;
    bool has_all_stopped = stopped_count == squad->unit_count;

    if (squad->straggler_seconds >= 0) {
        squad->straggler_seconds -= sim_tick_seconds;
        return squad->straggler_seconds <= 0 || has_all_stopped;
    }
    int moving_count = squad->unit_count - stopped_count;
    bool must_start_timer = squad->unit_count >= STRAGGLER_MIN_MEMBERS && moving_count <= 1;
    if (must_start_timer)
        squad->straggler_seconds = STRAGGLER_WAIT_SECONDS;
    return has_all_stopped;
}


// `squad_update` advances `squad` by one tick: its route search, or while it moves, the
// formation anchor, the coordination with other squads, and the arrival check.
void squad_update(Squad *squad) {
    if (squad->state == SQUAD_SEARCHING) {
        update_search(squad);
        return;
    }
    if (squad->state != SQUAD_MOVING)
        return;

    // The threaded set-ups that squads updated earlier began in this tick end before this squad
    // moves, as they would without threads. `run_tick()` in sim.c also ends them after the
    // squad loop, for the set-ups that the last squads began.
    squad_finish_threaded_set_ups();

    bool is_hand_made = neural_is_hand_made_planning_active();
    if (is_hand_made)
        formation_advance_anchor(squad);
    // With `--formationboarding`, the mod gives a squad back to the game chase once its anchor
    // reaches the route end and the carrier still stands within two carrier radii of the order
    // point; the members keep their speed. When the carrier has left that point,
    // `boarding_replan_carrier_chase()` starts a new route search to the carrier instead, at the
    // route end or at most once per `CARRIER_REPLAN_SECONDS` before it.
    if (boarding_is_carrier_chase_due(squad)) {
        squad->state = SQUAD_ARRIVED;
        squad->arrive_time_seconds = sim_now_seconds;
        squad->is_settled = false;
        if (!neural_is_planning_active())
            coordination_reroute_around_parked(squad);
        return;
    }
    if (boarding_replan_carrier_chase(squad))
        return;
    if (!update_arrival(squad)) {
        if (is_hand_made) {
            coordination_update_settled(squad);
            coordination_avoid_parking_ahead(squad);
            coordination_avoid_moving_ahead(squad);
        }
        return;
    }

    // On arrival, the members stop where they stand with the reach of the game's `Squad::Stop`.
    // Outside neural planning, `coordination_reroute_around_parked()` then updates the other
    // squads.
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        Unit *unit = &sim_units[unit_index];
        unit->reach_last = STOP_REACH_METERS;
        movement_stop_at(unit, unit->position);
    }
    squad->state = SQUAD_ARRIVED;
    squad->arrive_time_seconds = sim_now_seconds;
    squad->is_settled = false;
    if (!neural_is_planning_active())
        coordination_reroute_around_parked(squad);
}
