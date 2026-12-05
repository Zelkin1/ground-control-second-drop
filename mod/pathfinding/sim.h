// This header declares the shared state and helpers of the pathfinding code, for the game mod
// (built with `GCSD` defined) and for builds without `GCSD`: the unit and squad records, grid
// helpers, and the movement, parking, and map functions. The vector helpers are declared in
// vector.h; the unit and squad limits, the on/off switches, and the map discs in pathfinding.h;
// and the worker threads in workers.h.
#ifndef SIM_H
#define SIM_H

#include <math.h>
#include <stdbool.h>
#include <stdio.h>

#include "game.h"
#include "pathfinding.h"
#include "workers.h"

// Length of one tick in seconds. Builds without `GCSD` start it at `GAME_FRAME_SECONDS`, and
// their `--tick` option changes it; the mod reads the frame length of the game at the start of
// each frame. The game moves its units once per frame, and some of its counters count frames.
extern float sim_tick_seconds;
#define GAME_FRAME_SECONDS 0.0056f        // frame length in the mod logs, 5.3 to 5.8 ms

// The mod keeps only 1 waypoint per unit, since the game mover holds the unit waypoints.
#ifdef GCSD
#define MAX_UNIT_WAYPOINTS 1
#else
#define MAX_UNIT_WAYPOINTS MAX_WAYPOINTS
#endif
#define MAX_MEMBERS 16        // the game squads have up to 12 members
#define MAX_WAYPOINTS 4096
#define MAX_DETOUR_POINTS 16
#define MAX_MOVE_AHEAD_STAMPS 128
#define MAX_REROUTE_TAIL_POINTS 512        // longer re-route tails lose their last route points

// A squad anchor within this distance of the route end counts as at the end. TODO: confirm
// why an exact comparison with the route length is not enough.
#define ROUTE_END_EPSILON_METERS 0.01f

// Value of `Squad.start_time_seconds` until the squad starts its move after an order.
#define NOT_STARTED_SECONDS (-1.0f)

// Reach distances of a unit: a waypoint within the reach counts as reached. A unit starts
// with the stop reach and gets it again when its squad arrives; the waypoints before the last
// one use the mid reach.
#define STOP_REACH_METERS 7.0f
#define MID_REACH_METERS 1.0f

// Start value of `Unit.wait_seconds` at an order. The base game avoidance counts a unit as
// having waited recently while the timer stays at or above -2 s. Below that value, a unit
// starts each order as if it had not waited.
#define WAIT_TIMER_AT_ORDER_SECONDS (-3.0f)
#define NO_BLOCKER (-1)
#define NO_TARGET_UNIT (-1)

// `sim_get_pair_point` reads point `point_index` from an array of x, y pairs, the layout that the
// game uses for paths and parking positions.
static inline V2 sim_get_pair_point(const float *pairs, int point_index) {
    int x_index = 2 * point_index;
    return v2(pairs[x_index], pairs[x_index + 1]);
}


// `sim_set_pair_point` writes `point` as point `point_index` of an array of x, y pairs.
static inline void sim_set_pair_point(float *pairs, int point_index, V2 point) {
    int x_index = 2 * point_index;
    pairs[x_index] = point.x;
    pairs[x_index + 1] = point.y;
}


// `sim_get_parking_offset` returns where a parking position lies from the route end `end`, in the
// frame of the final `facing` (x to the right, y ahead).
static inline V2 sim_get_parking_offset(const float *parking_positions, int parking_index, V2 end,
                                        V2 facing) {
    V2 parking_from_end = sub(sim_get_pair_point(parking_positions, parking_index), end);
    return get_frame_offset(parking_from_end, facing);
}


// `sim_get_cell_coordinate` converts a map coordinate into a grid cell coordinate, rounding down.
// A plain cast would round negative values up, toward 0, into the wrong cell.
static inline int sim_get_cell_coordinate(float map_meters) {
    float cells = map_meters / GC_CELL_METERS;
    int truncated = (int)cells;
    bool is_rounded_up = (float)truncated > cells;
    return is_rounded_up ? truncated - 1 : truncated;
}


// `sim_get_cell_center` returns the map point at the center of a cell.
static inline V2 sim_get_cell_center(int cell_x, int cell_y) {
    return v2(((float)cell_x + 0.5f) * GC_CELL_METERS, ((float)cell_y + 0.5f) * GC_CELL_METERS);
}


// `sim_clamp_int` limits `value` to the range from `low` to `high`.
static inline int sim_clamp_int(int value, int low, int high) {
    if (value < low)
        return low;
    return value > high ? high : value;
}


// A cell index packs both cell coordinates into one int: y in the bits from `GC_CELL_Y_SHIFT`
// up, and x in the bits below. `sim_make_cell_index` packs them, and `sim_get_cell_x` and
// `sim_get_cell_y` unpack them.
static inline int sim_make_cell_index(int cell_x, int cell_y) {
    return (int)((uint32_t)cell_y << GC_CELL_Y_SHIFT | (uint32_t)cell_x);
}


static inline int sim_get_cell_x(int cell_index) {
    return (int)((uint32_t)cell_index & GC_CELL_X_MASK);
}


static inline int sim_get_cell_y(int cell_index) {
    return (int)((uint32_t)cell_index >> GC_CELL_Y_SHIFT);
}


// `sim_get_closest_cell_point` returns the point of a cell square closest to `point`. When `point`
// lies inside the cell, it returns `point` itself.
static inline V2 sim_get_closest_cell_point(int cell_x, int cell_y, V2 point) {
    float closest_x =
        clamp_float(point.x, (float)cell_x * GC_CELL_METERS, (float)(cell_x + 1) * GC_CELL_METERS);
    float closest_y =
        clamp_float(point.y, (float)cell_y * GC_CELL_METERS, (float)(cell_y + 1) * GC_CELL_METERS);
    return v2(closest_x, closest_y);
}


// Linear congruential random generator, with the multiplier and increment of the sample
// `rand()` in the C standard. Each call returns 16 bits of the state, from bit 8 up. The lowest
// bits of such a generator repeat with short periods; TODO: confirm that this is why they are
// skipped.
#define RANDOM_MULTIPLIER 1103515245u
#define RANDOM_INCREMENT 12345u
#define RANDOM_SHIFT 8
#define RANDOM_MASK 0xffff
#define RANDOM_RANGE 65536.0f        // number of values that `sim_next_random` returns

// `sim_next_random` advances the generator `state` and returns a number from 0 up to
// `RANDOM_RANGE` - 1.
static inline unsigned sim_next_random(unsigned *state) {
    *state = *state * RANDOM_MULTIPLIER + RANDOM_INCREMENT;
    return (*state >> RANDOM_SHIFT) & RANDOM_MASK;
}


// `sim_draw_random_fraction` draws a number from 0 up to, but not including, 1.
static inline float sim_draw_random_fraction(unsigned *state) {
    return (float)sim_next_random(state) / RANDOM_RANGE;
}


// `sim_draw_random_index` draws an index from 0 to `count` - 1, each about equally likely. The
// final check is a safeguard: float rounding could otherwise return `count`.
static inline int sim_draw_random_index(unsigned *state, int count) {
    int index = (int)(sim_draw_random_fraction(state) * (float)count);
    return index < count ? index : count - 1;
}

// Width and height of the square map.
#define MAP_SIZE_METERS (GC_GRID_SIZE * GC_CELL_METERS)

// Movement values of one unit type, as the game defines them.
typedef struct {
    const char *name;
    float radius;
    float top_speed;
    float acceleration;
    float friction;           // speed lost per second to friction
    float turn_rate;          // radians per second at full steering
    float close_range;        // the base game mover changes its throttle
                              // and steering below this waypoint distance
    int terrain_class;        // highest grid cell value the unit drives on
    int units_per_squad;
    int faction;
} UnitType;

// Terrain class of foot units; the code tells infantry from vehicles by it.
#define INFANTRY_TERRAIN_CLASS 2

// State of one unit. The first group holds its identity and motion; the mod reads most of these
// fields from the game. The groups below it hold the base game waypoints and avoidance, the
// measurements for test runs, the formation driving, and the detours.
typedef struct {
    const UnitType *unit_type;
    int squad_index;
    int team;
    int target_unit_index;        // unit to board, or `NO_TARGET_UNIT`
    bool is_carried;              // rides inside a carrier
    V2 position;
    V2 heading;        // (sin `angle`, cos `angle`), length 1
    V2 velocity;
    bool is_reversing;                  // drives backward, rear first
    bool is_aligning_to_reverse;        // turns on the spot until its rear points
                                        // along its way
    float base_top_speed;               // top speed without speed effects
    float top_speed;                    // current top speed, after speed effects
    float acceleration;
    float angle;                 // radians, clockwise from the +y axis
    float last_turn_rate;        // signed turn rate of the last tick

    // Base game waypoint following and avoidance.
    V2 waypoint;                             // current waypoint
    V2 waypoints[MAX_UNIT_WAYPOINTS];        // waypoints after `waypoint`
    int waypoint_count;
    float reach;             // reach of the current waypoint
    float reach_last;        // reach of the last waypoint
    float reach_mid;         // reach of the waypoints before the last one
    bool is_last_waypoint;
    bool is_stopped;
    bool is_reorienting;         // turns toward its waypoint before it drives
    int look_ahead_phase;        // step in the cycle of sight checks on the
                                 // waypoints ahead
    int avoid_ticks;             // ticks left for the unit to avoid others
    int avoidance_turn_side;
    int blocker_index;                  // unit that blocks the way, or `NO_BLOCKER`
    float wait_seconds;                 // waits while above 0, then counts on down
    float side_cooldown_seconds;        // time until a terrain slide may switch the
                                        // avoidance turn side again
    V2 wait_heading;                    // heading held while the unit waits
    V2 facing;                          // final facing at the destination

    // Measurements for the result table and trace of test runs, in builds without `GCSD`.
    V2 start_position;
    V2 parking_position;        // final parking position of the current order
    bool was_fast;              // has driven fast since the last counted stop
    int stop_count;
    int wait_count;
    int own_bump_count;                 // new touches with units of its own squad
    int other_bump_count;               // new touches with units of other squads
    bool is_touching[MAX_UNITS];        // touch state with each unit of a higher index
    float slow_seconds;
    float slow_run_seconds;        // length of the current slow stretch
    float stuck_seconds;
    float travel_seconds;
    float top_speed_seconds;
    float avoidance_turn_seconds;
    float turn_on_spot_seconds;
    float previous_angle;
    bool is_turning_on_spot;
    bool is_terrain_sliding;
    bool was_terrain_sliding;
    int terrain_slide_count;
    float in_terrain_seconds;
    bool is_avoidance_turning;
    bool is_in_contact;
    bool is_orca_avoiding;
    float orca_wait_seconds;
    float avoidance_off_seconds;
    float orca_avoidance_seconds;
    bool was_orca_avoiding;
    int avoidance_onset_count;

    // Formation driving and neural pathing.
    float target_speed;
    V2 target_direction;
    bool has_stepped_aside;
    V2 slot_position;
    float anchor_to_slot_distance;        // route distance from the squad anchor back to
                                          // the slot of the unit
    int column_position;                  // place of the unit in column formation
    V2 start_offset;                      // offset of the unit from its slot at the start
    float route_progress;                 // distance along the squad route reached by the
                                          // unit

    // Detour around blocking terrain, and the progress check that starts one.
    V2 detour[MAX_DETOUR_POINTS];
    int detour_count;
    int detour_index;
    float detour_seconds;
    V2 progress_check_position;
    float progress_check_seconds;

    // Position at the last check of the mod teleport guard, where the guard
    // puts the unit back after a move longer than `TELEPORT_STEP_METERS`. Builds without `GCSD`
    // do not use it.
    V2 guard_position;
    bool has_guard_position;
} Unit;

// Squad states. The value 13 matches the game state of a squad with a path search that is
// still running.
enum {
    SQUAD_IDLE = 0,
    SQUAD_MOVING = 1,
    SQUAD_ARRIVED = 2,
    SQUAD_DENIED = 3,        // the order failed: no path or no parking layout
    SQUAD_SEARCHING = 13,
};

// Phases of a route set-up that waits over several frames, kept in `Squad.set_up_phase`. Only
// the route search around parked squads in bridge.c leaves `SET_UP_NONE`.
enum {
    SET_UP_NONE = 0,        // no set-up pending
    // Before the set-up starts: a route search around parked squads still runs over frames.
    SET_UP_WAITING,
};

// State of one squad. The members are the `unit_count` units from `first_unit_index` on. The
// groups hold the order and its route search, the measurements for test runs, the route
// and formation anchor, and the speed cap of the coordination between squads.
typedef struct {
    const UnitType *unit_type;
    int squad_index;
    int first_unit_index;
    int unit_count;
    int formation_type;
    V2 destination;
    V2 facing;        // final facing of the order
    bool is_reverse_order;
    bool is_reversing;
    V2 start_position;
    V2 last_facing;        // final facing of the previous order
    int state;

    // Route search, re-routes, and route set-up.
    bool is_backward_search;
    bool is_rerouting;
    V2 reroute_anchor;
    bool has_reroute_anchor;
    V2 reroute_tail[MAX_REROUTE_TAIL_POINTS];        // old route points from the rearmost member
                                                     // to the re-route anchor (`--smoothroute`)
    int reroute_tail_count;                          // 0 when the re-route keeps no tail
    float reroute_tail_meters;                       // old route length of the tail
    bool has_reroute_tail;                           // the set-up has put the tail in front of the
                                                     // new route
    bool is_avoiding_parking[MAX_SQUADS];            // per parked squad: this squad has re-routed
                                                     // around the place where that squad parks
    bool is_avoiding_moving[MAX_SQUADS];
    bool is_move_ahead_reroute;
    float old_route_arrival_seconds;        // predicted arrival time on the current route
    // Discs that a move-ahead re-route blocks in the grid: the route search uses the
    // search radii, and the route set-up uses the set-up radii.
    V2 move_ahead_stamp_centers[MAX_MOVE_AHEAD_STAMPS];
    int move_ahead_stamp_count;
    float move_ahead_stamp_radii[MAX_MOVE_AHEAD_STAMPS];
    float move_ahead_set_up_stamp_radii[MAX_MOVE_AHEAD_STAMPS];
    float yield_speed_cap;
    float yield_hold_end_seconds;
    int yield_to_index;                          // squad this squad slows down for, or
                                                 // `NO_SQUAD`
    float last_yield_seconds[MAX_SQUADS];        // per passing squad: last time this squad slowed
                                                 // down for that squad
    float last_pass_trial_seconds;               // last pass trial of this squad; a waiting
                                                 // squad tries again every 2 s
    float last_carrier_replan_seconds;           // time of the last new route toward the
                                                 // carrier, with `--formationboarding`
    bool is_settled;                             // at the route end, with all members parked
    float start_time_seconds;
    int set_up_phase;
    float set_up_parking_positions[2 * MAX_MEMBERS];
    V2 set_up_facing;
    bool is_flipped;        // toggles when the order facing turns by more
                            // than 90 degrees; outside the formation modes,
                            // members then take the parking positions in
                            // reverse order
    GcRequest search;
    float straggler_seconds;
    float order_time_seconds;
    float arrive_time_seconds;

    // Measurements for the result table of test runs, and the route.
    float spread_reference;        // spread of the final parking positions,
                                   // subtracted from the measured spread
    float max_spread;
    float spread_sum;
    int spread_count;
    int crossing_count;        // member pairs with crossing straight ways
    V2 route[MAX_WAYPOINTS];
    int route_count;
    int lead_in_point_count;        // turn points at the route start, added by
                                    // `--smoothdriving`

    // Formation anchor and slots.
    float route_distance[MAX_WAYPOINTS];        // distance along the route to each route point
    float route_length;
    float anchor_distance;              // distance along the route reached by the anchor
    float anchor_start_distance;        // anchor route distance at the set-up; above 0
                                        // on a re-route tail
    float anchor_speed;
    float waited_seconds;
    float ignore_lag_seconds;
    float swap_seconds;        // time until the next slot swap check
    int swap_count;
    bool has_final_swap;
    V2 final_facing;
    float full_speed_min_radius;        // smallest turn radius that still lets all
                                        // members drive at full speed
    int cross_section_count;
    bool is_in_column;
    bool is_reforming;        // returns from column to square formation

    // Coordination between squads.
    float speed_cap;
    float speed_cap_wait_seconds;
    float ignore_coordination_seconds;
} Squad;

#define NO_SQUAD (-1)

// `sim_is_squad_busy` tells whether a squad has an order that it has not finished: it searches its
// route or moves.
static inline bool sim_is_squad_busy(const Squad *squad) {
    return squad->state == SQUAD_MOVING || squad->state == SQUAD_SEARCHING;
}


// `sim_get_member_point` returns the final parking position of a squad member, or its current
// position.
static inline V2 sim_get_member_point(const Unit *member, bool is_at_parking_positions) {
    return is_at_parking_positions ? member->parking_position : member->position;
}


// `sim_is_infantry_type` tells whether a unit type is a foot unit; every other ground unit type is
// a vehicle.
static inline bool sim_is_infantry_type(const UnitType *unit_type) {
    return unit_type->terrain_class == INFANTRY_TERRAIN_CLASS;
}


// `sim_get_drive_direction` returns the direction of the unit motion under throttle: its rear
// while it reverses, else its heading.
static inline V2 sim_get_drive_direction(const Unit *unit) {
    return unit->is_reversing ? mul(unit->heading, -1) : unit->heading;
}


// `sim_get_heading_target` returns the heading that makes the unit move along `motion_direction`.
// A reversing unit points its rear that way.
static inline V2 sim_get_heading_target(const Unit *unit, V2 motion_direction) {
    return unit->is_reversing ? mul(motion_direction, -1) : motion_direction;
}


// Share of the top speed that a unit keeps while it drives backward.
#define REVERSE_SPEED_FRACTION 0.4f

// `sim_limit_reverse_speed` scales the current top speed of a reversing unit by
// `REVERSE_SPEED_FRACTION`. It must run after each update of `Unit.top_speed`.
static inline void sim_limit_reverse_speed(Unit *unit) {
    if (unit->is_reversing)
        unit->top_speed *= REVERSE_SPEED_FRACTION;
}


// `sim_get_forward_share` returns the cosine of the angle between the drive direction and
// `direction`, or 0 when `direction` points behind the unit. `direction_length` is the length
// of `direction`.
static inline float sim_get_forward_share(const Unit *unit, V2 direction, float direction_length) {
    float alignment = dot(sim_get_drive_direction(unit), direction) / direction_length;
    return fmaxf(0, alignment);
}

// All units and squads. The members of each squad have consecutive unit indexes.
extern Unit sim_units[MAX_UNITS];
extern Squad sim_squads[MAX_SQUADS];
extern int sim_unit_count;
extern int sim_squad_count;
extern float sim_now_seconds;                           // time since the start of the run
extern float sim_path_points[2 * MAX_WAYPOINTS];        // x, y pairs, filled by `gc_get_path`

// Avoidance modes: the base game behavior; the formation driving of the mod; and the formation
// driving plus the coordination between squads. `MODE_NAME` holds the mode names that the
// command line and the output use.
enum { AVOID_ORIGINAL, AVOID_FORM, AVOID_COORD };
extern int sim_avoid_mode;
extern const char *MODE_NAME[];

// `sim_is_formation_mode` tells whether the current mode uses the formation driving.
static inline bool sim_is_formation_mode(void) {
    return sim_avoid_mode != AVOID_ORIGINAL;
}

// `sim_is_boarding` tells whether `unit` heads for the carrier `carrier_index` of its own team to
// board it.
static inline bool sim_is_boarding(const Unit *unit, int carrier_index) {
    if (unit->target_unit_index != carrier_index)
        return false;
    return unit->team == sim_units[carrier_index].team;
}


// `sim_can_crush` tells whether `vehicle` may kill `infantry` by driving over it (`--crush`): a
// vehicle can crush only foot units of another team.
static inline bool sim_can_crush(const Unit *vehicle, const Unit *infantry) {
    bool is_vehicle = !sim_is_infantry_type(vehicle->unit_type);
    bool is_foot = sim_is_infantry_type(infantry->unit_type);
    return is_vehicle && is_foot && vehicle->team != infantry->team;
}


// `sim_can_squad_crush` tells whether the members of `vehicle_squad` may run over `infantry` while
// `--crush` is on. The route searches and the parking positions then ignore that infantry, as
// the ORCA avoidance of the vehicles does. The first member stands for the whole squad.
static inline bool sim_can_squad_crush(const Squad *vehicle_squad, const Unit *infantry) {
    if (!switches_is_crush_on || vehicle_squad->unit_count == 0)
        return false;
    return sim_can_crush(&sim_units[vehicle_squad->first_unit_index], infantry);
}


// `sim_is_squad_boarding` tells whether any member of the squad `boarding` heads for a member of
// the squad `carrier` to board it.
static inline bool sim_is_squad_boarding(const Squad *boarding, const Squad *carrier) {
    int carrier_end_index = carrier->first_unit_index + carrier->unit_count;
    int end_index = boarding->first_unit_index + boarding->unit_count;
    for (int unit_index = boarding->first_unit_index; unit_index < end_index; unit_index++) {
        int target_index = sim_units[unit_index].target_unit_index;
        bool is_carrier_member =
            target_index >= carrier->first_unit_index && target_index < carrier_end_index;
        if (is_carrier_member && sim_is_boarding(&sim_units[unit_index], target_index))
            return true;
    }
    return false;
}


// `sim_is_driving_backward` tells whether a squad drives backward on its route now.
static inline bool sim_is_driving_backward(const Squad *squad) {
    return squad->is_reversing && squad->state == SQUAD_MOVING;
}


// `sim_are_squads_coordinated` tells whether the coordination between squads acts between `first`
// and `second`: whether they slow down for each other and re-route around each other.
static inline bool sim_are_squads_coordinated(const Squad *first, const Squad *second) {
    // A squad that drives backward keeps out of the coordination until it parks.
    if (sim_is_driving_backward(first) || sim_is_driving_backward(second))
        return false;

    // With `--squadscoordination`, a squad that boards an APC and the APC squad do not
    // coordinate.
    bool has_boarding =
        sim_is_squad_boarding(first, second) || sim_is_squad_boarding(second, first);
    if (switches_is_squad_coordination_on && has_boarding)
        return false;

    // With `--squadscoordination`, only squads of one team coordinate. An empty squad
    // coordinates with every squad, since it has no team to compare.
    bool has_members = first->unit_count > 0 && second->unit_count > 0;
    if (!switches_is_squad_coordination_on || !has_members)
        return true;
    int first_team = sim_units[first->first_unit_index].team;
    int second_team = sim_units[second->first_unit_index].team;
    return first_team == second_team;
}

// Steps of the base game mover. A steering value runs from -1 (full turn to the left) to 1
// (full turn to the right). `mover_steer_to` returns the steering toward `direction`: full
// steering when `direction` points behind the unit, and less the closer it points ahead.
// `mover_steer_to_facing` steers toward `Unit.facing`, or returns 0 when it is unset.
float mover_steer_to(const Unit *unit, V2 direction);

float mover_steer_to_facing(const Unit *unit);

// `mover_accelerate` adds `throttle` (0 to 1) times the acceleration over one tick, along the
// drive direction. `mover_accelerate_toward_speed` picks the throttle that brings the speed along
// the drive direction to `target_speed` within about `time_constant_seconds`, with friction taken
// into account. It never brakes: only friction slows the unit down.
void mover_accelerate(Unit *unit, float throttle);

void mover_accelerate_toward_speed(Unit *unit, float target_speed, float time_constant_seconds);

// `mover_get_corner_gap` returns the gap that the path search keeps from corners of blocking
// terrain for this unit: its diameter.
float mover_get_corner_gap(const Unit *unit);

// `TELEPORT_STEP_METERS` is the longest move in one tick that the teleport guard lets through.
// A unit that moves farther is put back where it stood before the tick. The limit stays well
// above slope rescues (3.12 m) and member pushes. A limit tied to the top speed would cancel
// them; a cancelled push could keep a squad from arriving.
#define TELEPORT_STEP_METERS 20.0f

// `mover_search_path` searches a path for `unit` to `destination`, with the parked squads blocked
// in the grid. It runs a forward search, then a backward one if the first finds nothing, each
// with up to `expansion_budget` expansions, and returns true when one finds a path. The caller
// reads the path from `search` and frees it with `gc_free_request`.
bool mover_search_path(const Unit *unit, V2 destination, float tolerance, int expansion_budget,
                       GcRequest *search);

// `movement_set_move` starts `unit` on `route`, with `parking_position` in place of the route end.
// A unit without a path to the first waypoint stays where it is.
void movement_set_move(Unit *unit, const V2 *route, int route_count, V2 facing,
                       V2 parking_position);

// `movement_stop_at` makes `unit` drive to `point` and stop there, within its last waypoint reach.
void movement_stop_at(Unit *unit, V2 point);

// `movement_tick_mover` steers and accelerates one unit for one tick, in the current avoidance
// mode.
void movement_tick_mover(int unit_index);

// A unit keeps avoiding for this many ticks after it meets a blocker or slides along terrain.
#define AVOID_TICKS 5

// Boarding of carriers. `boarding_is_chasing` tells whether a unit still heads for its carrier;
// `boarding_board_if_close` puts it inside once it comes within 2 carrier radii;
// `boarding_aim_at_carrier` sets the carrier position as its waypoint; and
// `boarding_ride_in_carrier` moves it along with the carrier.
bool boarding_is_chasing(const Unit *unit);

void boarding_board_if_close(Unit *unit);

void boarding_aim_at_carrier(Unit *unit);

void boarding_ride_in_carrier(Unit *unit);

// `boarding_is_carrier_chase_due` tells whether a squad that boards a carrier with
// `--formationboarding` goes back to the game chase. This happens once its anchor reaches the
// route end while the carrier is still within 2 carrier radii of the squad destination.
bool boarding_is_carrier_chase_due(const Squad *squad);

// Shortest time between two new routes toward a carrier that has left the squad destination, while
// the squad has not reached its route end. TODO: confirm why 1 second.
#define CARRIER_REPLAN_SECONDS 1.0f

// `boarding_replan_carrier_chase` starts a route search toward the carrier of a boarding squad
// once the carrier is more than 2 carrier radii from the squad destination. It returns true when
// it starts one, at most once per `CARRIER_REPLAN_SECONDS` before the squad reaches its route end.
bool boarding_replan_carrier_chase(Squad *squad);

// Unit physics. `physics_turn` turns the unit by `steering` (clamped to -1..1) times its turn rate
// for one tick; `physics_apply_friction` slows it down and caps its speed at the top speed;
// `physics_integrate` moves it by its velocity and pushes it out of other units and blocking
// terrain.
void physics_turn(Unit *unit, float steering);

void physics_apply_friction(Unit *unit);

void physics_integrate(int unit_index);

// Stamping marks the cells under parked squads as cliff cells in the game grid. The route
// search and the route set-up then go around the parked squads as around blocking terrain.
// With `--crush`, a vehicle squad stamps no infantry that it can run over.
// `coordination_stamp_parked` stamps the units of the parked squads, or the discs of the parked
// squads and the move-ahead discs during a re-route of `moving_squad`. It never stamps the cells
// of `start` and `end`; otherwise, a search could start or end in a blocked cell.
// `coordination_stamp_parked_for_search` does the same with the search radii of the move-ahead
// discs. `coordination_unstamp_parked` restores the stamped cells.
void coordination_stamp_parked(const Squad *moving_squad, V2 start, V2 end);
void coordination_stamp_parked_for_search(const Squad *moving_squad, V2 start, V2 end);
void coordination_unstamp_parked(void);
int coordination_get_stamped_cell_count(void);
int coordination_take_nested_stamp_count(void);

// `coordination_find_stopped_hull` writes the convex hull of the stopped members of `parked` to
// `hull` (room for `MAX_MEMBERS` points), and their largest radius to `max_radius`. It returns the
// number of hull corners, or 0 when no member has stopped.
int coordination_find_stopped_hull(const Squad *parked, V2 *hull, float *max_radius);

// `coordination_free_parking_positions` moves each final parking position that overlaps a parked
// unit to the nearest free spot (part of `--smoothroute`).
void coordination_free_parking_positions(const Squad *squad, float *parking_positions);

// `coordination_shift_parking_positions` moves the whole final formation, and the route end with
// it, to the nearest spot clear of the parked squads (part of `--smoothroute`). Without such a
// spot within 50 m, nothing moves.
void coordination_shift_parking_positions(Squad *squad, float *parking_positions);

// Bounding box of the cells that the current thread has stamped, in cell coordinates.
typedef struct {
    bool has_cells;
    int min_x;
    int min_y;
    int max_x;
    int max_y;
} StampBox;

// `coordination_get_stamp_box` and `coordination_set_stamp_box` read and replace the stamp box of
// the current thread. The threaded route set-ups (`--setupthreads`) need them: the main thread
// stamps the parked squads, copies the grid and its stamp box for a worker thread, and unstamps.
// The worker job then sets the copied box, smooths the route on the grid copy, and restores its
// own box.
StampBox coordination_get_stamp_box(void);
void coordination_set_stamp_box(StampBox box);

// Stamp distance when nothing is stamped, beyond any distance on the grid.
#define NO_STAMP_DISTANCE_CELLS 1000000

// `coordination_get_stamp_distance_cells` returns the distance in cells from a cell to the stamp
// box, as the larger of the x and y distances. It is a lower bound on the distance to any stamped
// cell.
int coordination_get_stamp_distance_cells(int cell_x, int cell_y);

// Squad orders. `squad_order_move` gives `squad` a move order to `destination` and starts its
// route search; `sim_start_route_search` starts the search again from the current squad position,
// as a re-route does. `squad_route_search_count` counts the started searches.
void squad_order_move(Squad *squad, V2 destination);

void sim_start_route_search(Squad *squad);
extern int squad_route_search_count;

// `squad_update` runs one tick of a squad: its route search and set-up, its anchor, its
// re-routes, and its arrival.
void squad_update(Squad *squad);

// Re-routes around parked squads (part of `--smoothroute`). `coordination_reroute_around_parked`
// re-routes the moving squads with routes that pass `parked`; `coordination_avoid_parking_ahead`
// re-routes `squad` early around a squad that will park on its way before it gets there;
// `coordination_update_settled` marks a squad settled once all its members park at the route end.
void coordination_reroute_around_parked(const Squad *parked);
void coordination_avoid_parking_ahead(Squad *squad);
void coordination_update_settled(Squad *squad);

// `coordination_avoid_moving_ahead` predicts the waits of `squad` for other moving squads, and
// re-routes it or slows it down early (`--squadscoordination`, with `--smoothroute`).
void coordination_avoid_moving_ahead(Squad *squad);

// `coordination_get_closest_segment_point` returns the point of the segment from `segment_start`
// to `segment_end` closest to `point`.
V2 coordination_get_closest_segment_point(V2 point, V2 segment_start, V2 segment_end);

// `squad_finish_threaded_set_ups` waits for the route set-ups that run on worker threads
// (`--setupthreads`) and starts the moves of their squads.
void squad_finish_threaded_set_ups(void);

// `squad_plan_neural_routes` runs the route searches of all squads that got an order in this tick
// on the worker threads (`--neuralparallel`), and starts their moves.
void squad_plan_neural_routes(void);

// Folder with the maps extracted from Missions.sdf.
extern const char *maps_dir;

// `maps_load_map` loads the grid of the map `name` into the game grid and selects its clearance
// fields. It exits the program when the map file is missing or has the wrong size.
void maps_load_map(const char *name);

// `maps_select_map_clearance` selects the clearance fields of the map `name`, and builds them from
// the current game grid when they are not cached yet.
void maps_select_map_clearance(const char *name);

// `maps_is_line_clear` and `maps_is_way_clear` cast a ray of the game through the grid, from
// `from` or from the unit position, and tell whether it reaches `to` or `point` without hitting a
// cell that blocks the terrain class.
bool maps_is_line_clear(V2 from, V2 to, int terrain_class);

bool maps_is_way_clear(const Unit *unit, V2 point);

// `maps_get_clearance_meters` returns a lower bound on the distance from any point of a cell to
// the nearest cell that blocks `terrain_class`, or to a stamped cell. It returns 0 for cells
// outside the grid, for terrain classes without a clearance field, and before a map is loaded.
float maps_get_clearance_meters(int cell_x, int cell_y, int terrain_class);

#endif
