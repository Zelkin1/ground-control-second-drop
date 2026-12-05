#ifndef FORMATION_H
#define FORMATION_H

// The formation files and the squad coordination use these formation movement declarations. A
// squad drives along one route, and an anchor point advances along it. Each member drives toward
// a slot placed relative to the anchor: in the final parking shape, in lanes beside the route,
// or in a column.
//
// Route distances are measured along the route from its first point, in meters. Slot offsets
// are (x, y) pairs: `x` points to the right of the forward direction (see `get_right()`), and
// `y` points forward.

#include <limits.h>

#include "sim.h"

#define LENGTH_SQUARED_EPSILON 1e-6f        // no direction below this squared length
#define LARGE_VALUE 1e9f                    // start value for minimum searches
#define NO_LIMIT 1e9f                       // speed cap value that limits nothing

// `formation_count_spacings` returns how many steps of length `spacing` fit best into `meters`,
// rounded to the nearest count and at least 1.
static inline int formation_count_spacings(float meters, float spacing) {
    int count = (int)roundf(meters / spacing);
    if (count < 1)
        return 1;
    return count;
}

#define LANE_MAX_DISTANCE_METERS 30.0f        // smallest sideways free-space probe length
#define LANE_MARGIN_METERS 1.5f               // gap kept between outer lanes and blocked cells
#define ROUTE_EPSILON_METERS 1e-3f            // shorter route segments count as zero length
#define FREE_DISTANCE_STEP_METERS 0.5f        // probe step of `route_measure_free_distance()`

// Driving parameters that can differ by faction. `formation_get_tuning()` returns the set for a
// unit's faction.
typedef struct {
    float brake_look_seconds;                   // look-ahead time of the blocked-heading brake
    float far_bend_look_seconds;                // look-ahead time of the bend speed limit
    float heading_time_constant_seconds;        // time constant of proportional steering
    float pursuit_slot_meters;                  // a member pursues above this slot distance
    float pursuit_look_seconds;                 // look-ahead time of the pursuit target
    float orca_margin_meters;                   // extra gap added to unit radii in ORCA
    float squeezed_gap_meters;                  // gap between neighbor members in narrow lanes
    float column_gap_radii;                     // column spacing, in largest member radii
    float corner_cut_margin_meters;             // extra width kept free when corners are cut
    float lag_wait_meters;                      // the anchor slows down above this member lag
} FactionTuning;

// Returns the driving parameters for the faction of `unit_type`. The result points to static
// data and is never NULL.
const FactionTuning *formation_get_tuning(const UnitType *unit_type);

// Values for the `avoided_units` argument of `formation_compute_orca_velocity()`.
enum {
    ORCA_AVOID_ALL = 0,                   // all nearby units, moving or still
    ORCA_AVOID_MOVING_MEMBERS = 1,        // only moving units of the same squad
};

// Returns the velocity closest to `preferred` that avoids collisions with nearby units, by
// optimal reciprocal collision avoidance (ORCA). The speed is limited to the unit top speed,
// and `avoided_units` selects which units are avoided (see the enum above).
V2 formation_compute_orca_velocity(int unit_index, V2 preferred, int avoided_units);

// Moves a stopped unit out of the way of moving members of its squad. When no member needs room,
// or the way aside is blocked, it turns the unit to its facing. Returns the steering command.
float formation_step_aside_for_members(int unit_index);

// Returns the route point at route `distance`, and writes the unit direction of the route
// segment there to `direction`. Distances outside the route are clamped to its ends.
V2 route_get_point(const Squad *squad, float distance, V2 *direction);

// Like `route_get_point()`, but continues the route in a straight line beyond both ends.
V2 route_get_extended_point(const Squad *squad, float distance, V2 *direction);

// Returns the forward direction of the formation at route `distance`. It follows the chord over
// a few meters before and after `distance`. The chord turns more smoothly than the segment
// direction at route corners.
V2 route_get_formation_direction(const Squad *squad, float distance);

// Returns the distance from `point` along the unit vector `direction` to the first cell that
// `terrain_class` cannot pass, or `max_distance` when there is none.
float route_measure_free_distance(V2 point, V2 direction, int terrain_class, float max_distance);

// Returns the total length of the polyline through `points`.
float route_measure_points_length(const V2 *points, int point_count);

// Moves the first route point to the squad `center`, shifted back by the mean parking offset.
// A formation placed at the new start would then be centered on the members. It falls back to
// `center`, and keeps the old point when neither position is passable with a clear line to the
// next route point.
void route_move_start(Squad *squad, const float *parking_positions, V2 facing, V2 center,
                      int terrain_class);

// Removes route points that a clear band of half width `max_radius` can skip. Then it moves
// each remaining corner along the next segment, as far as a wider band from the point before
// the corner stays clear.
void route_shorten(Squad *squad, float max_radius, int terrain_class);

// Searches a route that starts at the squad `center` instead of the front member, and takes it
// when it is clearly shorter than the current route. `corner_gap` is passed to the game path
// search.
void route_take_shorter_centered(Squad *squad, const float *parking_positions, V2 facing,
                                 V2 center, float max_radius, int terrain_class, float corner_gap);

// Inserts points on a turning arc of `turn_radius` after the first route point. A squad that
// is already moving along `motion_direction` then turns smoothly onto the new route. Nothing
// is added when the arc is blocked or the route has no room for it.
void route_add_lead_in_points(Squad *squad, V2 motion_direction, float turn_radius,
                              float max_radius, int terrain_class);

// Smooths the squad route in one call: `route_begin_smoothing()` followed by
// `route_run_smoothing()`. `half_width` is the half width of the formation, and
// `full_speed_min_radius` the smallest turn radius that the members can take at top speed.
void route_smooth(Squad *squad, float max_radius, float half_width, float full_speed_min_radius,
                  int terrain_class);

// Prepares the smoothing of the squad route, and `route_run_smoothing()` then carries it out. The
// state is kept per thread, so each thread can smooth one route at a time.
void route_begin_smoothing(Squad *squad, float max_radius, float half_width,
                           float full_speed_min_radius, int terrain_class);

// Runs the smoothing that `route_begin_smoothing()` prepared to its end. The squad route is then
// replaced by the smooth curve, unless that curve has a hairpin bend.
void route_run_smoothing(void);

// Lane layout across the route at one route distance. All `x` values are offsets to the right
// of the route.
typedef struct {
    float scale;                // lane x per slot x
    float offset;               // lane x of slot x 0
    float middle;               // center of the free space; column lane x
    float min_x;                // smallest allowed lane x
    float max_x;                // largest allowed lane x
    bool is_wide_enough;        // false where the squad must drive in a column
} LaneCrossSection;

// Allocates the lane cross-section storage for all squads. Call it once before
// `formation_set_up_lanes()`; the storage is never freed.
void formation_allocate_lanes(void);

// Measures the free space beside the squad route and lays out the member lanes along it.
// Call it after the route and the member slots are set.
void formation_set_up_lanes(Squad *squad, float max_radius);

// Returns the lane layout at route `distance`, interpolated between the stored cross sections.
LaneCrossSection formation_get_lane_cross_section(const Squad *squad, float distance);

// Returns true when the lanes are wide enough everywhere between the two route distances.
bool formation_do_lanes_fit(const Squad *squad, float from_distance, float to_distance);

// Returns true when the squad formation fits at map `point`, facing `forward`, without
// driving in a column. It tests that one point only, against the grid as it is: the caller
// stamps the obstacles to count first. It needs no lane set-up of the squad.
bool formation_is_wide_enough(const Squad *squad, V2 point, V2 forward);

// Returns the point of the lane of `unit` at route `distance`, or the middle lane while the
// squad drives in a column. Without `--smoothdriving`, it returns the route point.
V2 formation_get_lane_point(const Squad *squad, const Unit *unit, float distance);

#define END_BLEND_METERS 25.0f          // route end section where slots blend into parking
#define BEND_SPEED_MARGIN 0.8f          // share of the turn rate used to plan bends
#define BEND_FLOOR_FRACTION 0.2f        // lowest bend speed limit, share of top speed
// Share of the lowest member friction for the stop that the anchor plans at the route end.
#define END_DECELERATION_FRACTION 0.5f

// Prepares a squad to drive its route in formation, in the calling thread. `parking_positions`
// holds one (x, y) pair per member, and `facing` is the final facing at the destination.
void formation_set_up(Squad *squad, const float *parking_positions, V2 facing);

// `formation_set_up()` in two steps around the route smoothing. `formation_begin_set_up()`
// returns true when the caller must run `route_run_smoothing()` before
// `formation_finish_set_up()`.
bool formation_begin_set_up(Squad *squad, const float *parking_positions, V2 facing);
void formation_finish_set_up(Squad *squad, const float *parking_positions, V2 facing);

// A `ThreadedSetUp` holds one formation set-up, and a worker thread runs its smoothing.
typedef struct {
    Squad *squad;
    uint8_t *grid;             // grid copy for the worker; allocated once, reused
    StampBox stamp_box;        // stamped cells contained in `grid`
    bool is_waiting;           // set by the caller while the set-up is unfinished
} ThreadedSetUp;

// Prepares the squad route in the calling thread and starts its smoothing in a worker. The
// squad must hold its parking positions and facing in `set_up_parking_positions` and
// `set_up_facing`. Call `formation_finish_threaded_set_up()` after `workers_wait_for_jobs()`.
void formation_submit_threaded_smoothing(ThreadedSetUp *set_up, Squad *squad);
// Finishes the formation set-up in the calling thread after the worker is done.
void formation_finish_threaded_set_up(const ThreadedSetUp *set_up);

// Moves the squad anchor along the route for one tick, and swaps member slots when it helps.
void formation_advance_anchor(Squad *squad);

// The functions in `permutation_solver.c` assign members to slots, for squads of up to
// `MAX_MEMBERS`.
// `costs[member][slot]` holds the cost of each pair, and `permutation[member]` receives the slot
// of each member. `formation_find_cheapest_permutation()` finds the smallest total cost, and
// `formation_find_bottleneck_permutation()` the smallest largest cost, with ties going to the
// smallest sum of squared costs.
void formation_find_cheapest_permutation(float costs[][MAX_MEMBERS], int member_count,
                                         int *permutation);
void formation_find_bottleneck_permutation(float costs[][MAX_MEMBERS], int member_count,
                                           int *permutation);

// Returns how far the column slot of `unit` stays behind the anchor along the route.
float formation_get_anchor_to_slot_distance(const Squad *squad, const Unit *unit);

// Returns the route distance of the slot of `unit`.
float formation_get_slot_distance(const Squad *squad, const Unit *unit);

// Returns the point that `unit` drives toward, and writes the formation direction there to
// `forward`.
V2 formation_get_target_slot(const Squad *squad, const Unit *unit, V2 *forward);

// Returns the route distance of the route point closest to `point`, looking only between
// `from_distance` and `to_distance`.
float formation_project_onto_route(const Squad *squad, V2 point, float from_distance,
                                   float to_distance);

// With `--smoothroute` on, stores the anchor position of a moving squad when its re-route search
// starts, and for vehicle squads also the route tail behind it. The formation set-up then tries
// to start the new route at the anchor. Otherwise, it clears both.
void formation_note_reroute_anchor(Squad *squad);

// Replaces the first route point with `point` when `terrain_class` can pass it and the line to
// the second route point is clear. Returns true when the start was moved.
bool route_try_start_at(Squad *squad, V2 point, int terrain_class);

// Returns whether a band of `half_width` on each side of the segment from `from` to `to` is
// passable for `terrain_class`. Only the segment and its two parallels at the band edges are
// tested, and narrow obstacles between these lines could be missed.
bool route_is_band_clear(V2 from, V2 to, float half_width, int terrain_class);

#define FORM_SPEED_TIME_CONSTANT_SECONDS 0.1f       // time to reach a target speed
#define PARKING_SPEED 2.0f                          // slower units can stop on their parking spot
#define END_STOP_REACH_METERS 1.0f                  // parking spot distance that counts as reached
#define STEER_MIN_SPEED 0.5f                        // slower velocities give no usable heading

// `formation_steer_member` drives one squad member for one tick, by hand-written rules or by the
// neural driver, depending on the neural switches. It returns the steering command.
float formation_steer_member(int unit_index);

// Writes the speed share (0 to 1) and the turn angle (-1 to 1, in units of pi) that the
// hand-written rules would choose for the unit to `label[0]` and `label[1]`. The unit state is
// left unchanged.
void formation_compute_teacher_label(int unit_index, float *label);

// Returns the steering command that turns `unit` toward the motion `direction`. A reversing
// unit turns its rear toward it.
float formation_steer_toward(const Unit *unit, V2 direction);

// A `FormationShape` holds the extent and speed of a squad, for predicting where it will drive.
typedef struct {
    float front_meters;           // largest forward reach of a slot past the anchor
    float half_width;             // largest sideways reach of a slot
    float rear_progress;          // route distance of the rear member edge
    float squad_top_speed;        // top speed of the slowest member
} FormationShape;

// Measures the formation extent from the member slots and route progress.
FormationShape coordination_measure_shape(const Squad *squad);

// Sets the speed cap of each squad for this tick from its yield speed cap, and makes a squad
// ignore coordination for a while when the cap has held it nearly still for too long.
void coordination_coordinate_squads(void);

// Clears the detour of `unit` and restarts its progress check.
void formation_reset_detour(Unit *unit);

// Steers a member that makes no progress toward its slot around the obstacle, along a path
// found by a short search. Returns true and replaces `target` with the next detour point while
// the detour is in use.
bool formation_follow_detour(const Squad *squad, Unit *unit, V2 slot, float slot_distance,
                             V2 *target);

#endif
