// metrics.c measures the units and squads after each tick, writes the replay trace as JSON, and
// prints one result row per squad at the end of a run.

#include "sim.h"
#include "simulator.h"
#include "formation.h"

#define FAST_SPEED_FRACTION 0.5f                // of top speed; reached before each counted stop
#define SLOW_SPEED_FRACTION 0.15f               // of top speed; slower units count as slow
#define TOP_SPEED_FRACTION 0.95f                // of top speed; from it on: top speed
#define PERCENT 100.0f
#define STUCK_AFTER_SECONDS 3.0f                // slow time in a row before a unit is stuck
#define ARRIVING_RADII 3.0f                     // unit radii from the parking spot: arriving
#define TURN_ON_SPOT_RADIANS_PER_SECOND 0.4f    // faster turns may count as turns on the spot
#define TURN_ON_SPOT_SPEED_FRACTION 0.2f        // of top speed; slower units may turn on the spot
#define TERRAIN_DEPTH_METERS 0.5f               // overlap with terrain that counts as in terrain
#define TOUCH_MARGIN_METERS 0.35f               // gap between units that still counts as a touch
#define LOST_RADII 3.0f                         // unit radii; a larger parking error is lost
#define TRACE_GRID_MARGIN_METERS 60.0f          // terrain written around the seen area
#define TRACE_LANE_STEP_METERS 4.0f             // distance between lane points in the trace
#define UNSEEN_EDGE_METERS 1e9f                 // start bounds; the first point replaces them
#define NO_EVENT_SECONDS (-1.0f)                // result time of an event that did not happen

// Unit state bits in each trace frame, shown by the replay. ORCA stands for optimal reciprocal
// collision avoidance.
enum {
    TRACE_STOPPED = 1,
    TRACE_WAITING = 2,
    TRACE_AVOIDANCE_TURNING = 4,
    TRACE_TURNING_ON_SPOT = 8,
    TRACE_TOUCHING = 16,        // touching another unit
    TRACE_ORCA_AVOIDING = 32,
};


// measure_turn_on_spot flags a unit of a moving squad as turning on the spot while it turns fast
// at a low speed, and adds up its time spent turning on the spot.
static void measure_turn_on_spot(Unit *unit, bool is_moving_squad, float speed) {
    float top_speed = unit->top_speed;
    float da = unit->angle - unit->previous_angle;        // angle change over this tick

    // Without wrapping the change into [-PI, PI], a small turn across the jump from PI to -PI
    // would look like an almost full turn.
    if (da > PI)
        da -= 2 * PI;
    if (da < -PI)
        da += 2 * PI;

    bool is_turning_fast = fabsf(da) > TURN_ON_SPOT_RADIANS_PER_SECOND * sim_tick_seconds;
    bool is_slow_for_turn_on_spot = speed < TURN_ON_SPOT_SPEED_FRACTION * top_speed;
    unit->is_turning_on_spot = is_moving_squad && is_turning_fast && is_slow_for_turn_on_spot;
    if (unit->is_turning_on_spot)
        unit->turn_on_spot_seconds += sim_tick_seconds;
    unit->previous_angle = unit->angle;
}


// measure_unit updates the counters of one unit for this tick: stops, slow and stuck time,
// travel time and time at top speed, turning on the spot, time in terrain, and the onsets of
// terrain sliding and ORCA avoidance.
static void measure_unit(Unit *unit) {
    bool is_moving_squad = sim_squads[unit->squad_index].state == SQUAD_MOVING;
    float speed = len(unit->velocity);
    float top_speed = unit->top_speed;
    float slow_speed = SLOW_SPEED_FRACTION * top_speed;

    // Stops, slow time, and travel time count only while the unit heads to its parking spot.
    // Near the spot, a unit slows down to park.
    float parking_distance = len(sub(unit->position, unit->parking_position));
    float arriving_distance = ARRIVING_RADII * unit->unit_type->radius;
    bool is_away_from_parking = parking_distance > arriving_distance;
    bool is_heading_to_parking = is_moving_squad && !unit->is_stopped && is_away_from_parking;
    bool is_slow = speed < slow_speed;

    // A stop is a drop to slow speed after the unit was fast. Clearing `was_fast` counts it once;
    // otherwise each slow tick would count as a stop.
    if (speed > FAST_SPEED_FRACTION * top_speed)
        unit->was_fast = true;
    if (is_heading_to_parking && unit->was_fast && is_slow) {
        unit->stop_count++;
        unit->was_fast = false;
    }

    // Stuck time is the slow time after `STUCK_AFTER_SECONDS` of slowness in a row.
    if (is_heading_to_parking && is_slow) {
        unit->slow_seconds += sim_tick_seconds;
        unit->slow_run_seconds += sim_tick_seconds;
        if (unit->slow_run_seconds > STUCK_AFTER_SECONDS)
            unit->stuck_seconds += sim_tick_seconds;
    } else {
        unit->slow_run_seconds = 0;
    }
    if (is_heading_to_parking) {
        unit->travel_seconds += sim_tick_seconds;
        if (speed >= TOP_SPEED_FRACTION * top_speed)
            unit->top_speed_seconds += sim_tick_seconds;
    }

    measure_turn_on_spot(unit, is_moving_squad, speed);

    // A unit is in terrain when its circle, shrunk by `TERRAIN_DEPTH_METERS`, overlaps terrain
    // that blocks it.
    float inner_radius = unit->unit_type->radius - TERRAIN_DEPTH_METERS;
    int terrain_class = unit->unit_type->terrain_class;
    if (is_moving_squad && !maps_is_circle_clear(unit->position, inner_radius, terrain_class))
        unit->in_terrain_seconds += sim_tick_seconds;

    // Only the onsets count: the ticks where terrain sliding or ORCA avoidance begins.
    if (unit->is_terrain_sliding && !unit->was_terrain_sliding && is_moving_squad)
        unit->terrain_slide_count++;
    unit->was_terrain_sliding = unit->is_terrain_sliding;
    if (unit->is_orca_avoiding && !unit->was_orca_avoiding && is_moving_squad)
        unit->avoidance_onset_count++;
    unit->was_orca_avoiding = unit->is_orca_avoiding;
}


// measure_contacts checks for touch between the unit at `unit_index` and each unit with a higher
// index. It counts each new touch as a bump within the squad or with another squad, and marks
// both units as in contact.
static void measure_contacts(int unit_index) {
    Unit *unit = &sim_units[unit_index];

    // Carried units ride inside their carrier and touch nobody.
    if (unit->is_carried)
        return;
    for (int other_index = unit_index + 1; other_index < sim_unit_count; other_index++) {
        Unit *other = &sim_units[other_index];
        if (other->is_carried) {
            unit->is_touching[other_index] = false;
            continue;
        }
        float radius_sum = unit->unit_type->radius + other->unit_type->radius;
        float touch_distance = radius_sum + TOUCH_MARGIN_METERS;
        float distance_squared = length_squared(sub(unit->position, other->position));
        bool is_touching = distance_squared < touch_distance * touch_distance;

        // The touch state of a pair is kept on the unit with the lower index.
        bool is_new_touch = is_touching && !unit->is_touching[other_index];
        if (is_new_touch) {
            if (unit->squad_index == other->squad_index) {
                unit->own_bump_count++;
                other->own_bump_count++;
            } else {
                unit->other_bump_count++;
                other->other_bump_count++;
            }
        }
        unit->is_touching[other_index] = is_touching;
        if (is_touching) {
            unit->is_in_contact = true;
            other->is_in_contact = true;
        }
    }
}


// measure_spread measures the squad spread: the largest distance of a member from the squad
// center, beyond the same distance in the parking layout (`spread_reference`). It updates the
// maximum spread and the sums for the mean spread.
static void measure_spread(Squad *squad) {
    int first_index = squad->first_unit_index;
    int end_index = squad->first_unit_index + squad->unit_count;
    V2 center = v2(0, 0);
    for (int unit_index = first_index; unit_index < end_index; unit_index++)
        center = add(center, sim_units[unit_index].position);
    center = mul(center, 1.0f / (float)squad->unit_count);

    float spread = 0;
    for (int unit_index = first_index; unit_index < end_index; unit_index++) {
        float d = len(sub(sim_units[unit_index].position, center));        // member to center
        if (d > spread)
            spread = d;
    }

    // A squad as compact as its parking layout has spread 0.
    spread -= squad->spread_reference;
    if (spread < 0)
        spread = 0;
    if (spread > squad->max_spread)
        squad->max_spread = spread;
    squad->spread_sum += spread;
    squad->spread_count++;
}


// `metrics_measure` updates the unit and squad metrics after a tick. Only moving squads add to
// the spread.
void metrics_measure(void) {
    // The contact flags are cleared in a separate loop: measure_contacts() also sets the flag of
    // the unit with the higher index, and clearing each flag in the main loop would undo that.
    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++)
        sim_units[unit_index].is_in_contact = false;

    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++) {
        measure_unit(&sim_units[unit_index]);
        measure_contacts(unit_index);
    }
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        if (sim_squads[squad_index].state == SQUAD_MOVING)
            measure_spread(&sim_squads[squad_index]);
    }
}


// Corners of the box around the unit positions in the trace frames and the squad routes.
// `metrics_write_trace_grid()` writes the terrain in this box.
static V2 seen_min;
static V2 seen_max;


// extend_seen_area grows the seen box to hold `point`.
static void extend_seen_area(V2 point) {
    seen_min.x = fminf(seen_min.x, point.x);
    seen_min.y = fminf(seen_min.y, point.y);
    seen_max.x = fmaxf(seen_max.x, point.x);
    seen_max.y = fmaxf(seen_max.y, point.y);
}


// get_separator returns the JSON separator to write before a list item: none before the first.
static const char *get_separator(bool is_first_item) {
    return is_first_item ? "" : ",";
}


// get_trace_bits packs the unit states that the replay shows into the `TRACE_*` bits.
static int get_trace_bits(const Unit *unit) {
    int bits = 0;
    if (unit->is_stopped)
        bits += TRACE_STOPPED;
    if (unit->wait_seconds > 0)
        bits += TRACE_WAITING;
    if (unit->is_avoidance_turning)
        bits += TRACE_AVOIDANCE_TURNING;
    if (unit->is_turning_on_spot)
        bits += TRACE_TURNING_ON_SPOT;
    if (unit->is_in_contact)
        bits += TRACE_TOUCHING;
    if (unit->is_orca_avoiding)
        bits += TRACE_ORCA_AVOIDING;
    return bits;
}


// `metrics_write_trace_frame` writes one trace frame: the time, then for each unit its position,
// angle, waypoint, and state bits. `is_first` tells whether it is the first frame of the run.
void metrics_write_trace_frame(bool is_first) {
    // At the default tick, frames lie 21 ticks (0.1176 s) apart. With two decimals, most printed
    // gaps would be 0.12 s and every fourth or fifth 0.11 s, and the replay speeds at the short
    // gaps would be about 7 % too high. Four decimals avoid this.
    fprintf(sim_trace_file, "%s[%.4f", get_separator(is_first), sim_now_seconds);
    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++) {
        const Unit *unit = &sim_units[unit_index];
        V2 position = unit->position;
        V2 waypoint = unit->waypoint;
        fprintf(sim_trace_file, ",%.1f,%.1f,%.2f", position.x, position.y, unit->angle);
        fprintf(sim_trace_file, ",%.1f,%.1f,%d", waypoint.x, waypoint.y, get_trace_bits(unit));
        extend_seen_area(unit->position);
    }
    fputc(']', sim_trace_file);
}


// get_clamped_cell converts a map coordinate in meters to the coordinate of a cell in the grid,
// clamped to the grid edges.
static int get_clamped_cell(float world_meters) {
    int cell = sim_get_cell_coordinate(world_meters);
    if (cell < 0)
        return 0;
    return cell >= GC_GRID_SIZE ? GC_GRID_SIZE - 1 : cell;
}


// `metrics_write_trace_grid` writes the terrain cells of the seen box, with a margin, as one
// digit per cell and row by row. It runs after the last frame, when the box holds all unit
// positions.
void metrics_write_trace_grid(void) {
    // The routes are added to the box too; otherwise, a route could leave the written terrain.
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        const Squad *squad = &sim_squads[squad_index];
        for (int point_index = 0; point_index < squad->route_count; point_index++)
            extend_seen_area(squad->route[point_index]);
    }

    // Cell bounds of the written terrain, inclusive.
    int min_cell_x = get_clamped_cell(seen_min.x - TRACE_GRID_MARGIN_METERS);
    int min_cell_y = get_clamped_cell(seen_min.y - TRACE_GRID_MARGIN_METERS);
    int max_cell_x = get_clamped_cell(seen_max.x + TRACE_GRID_MARGIN_METERS);
    int max_cell_y = get_clamped_cell(seen_max.y + TRACE_GRID_MARGIN_METERS);
    int width_cells = max_cell_x - min_cell_x + 1;
    int height_cells = max_cell_y - min_cell_y + 1;

    // Each digit is the terrain value that gc_get_cell() returns.
    fprintf(sim_trace_file, ",\"grid\":{\"x0\":%d,\"y0\":%d,", min_cell_x, min_cell_y);
    fprintf(sim_trace_file, "\"w\":%d,\"h\":%d,\"cells\":\"", width_cells, height_cells);
    for (int cell_y = min_cell_y; cell_y <= max_cell_y; cell_y++) {
        for (int cell_x = min_cell_x; cell_x <= max_cell_x; cell_x++)
            fputc('0' + gc_get_cell(cell_x, cell_y), sim_trace_file);
    }
    fputc('"', sim_trace_file);
    fputc('}', sim_trace_file);
}


// `metrics_begin_trace_run` starts the trace object of a run with the scenario, mode, map, cell
// size, and each unit's squad, radius, and top speed. It resets the seen box and leaves the frame
// list open for `metrics_write_trace_frame()`.
void metrics_begin_trace_run(int scenario_index) {
    seen_min = v2(UNSEEN_EDGE_METERS, UNSEEN_EDGE_METERS);
    seen_max = v2(-UNSEEN_EDGE_METERS, -UNSEEN_EDGE_METERS);

    // Run header, then the unit list.
    const char *scenario_name = SCENARIO_NAME[scenario_index];
    const char *description = SCENARIO_DESCRIPTION[scenario_index];
    const char *mode_name = MODE_NAME[sim_avoid_mode];
    fprintf(sim_trace_file, "{\"name\":\"%s\",\"mode\":\"%s\",", scenario_name, mode_name);
    fprintf(sim_trace_file, "\"map\":\"%s\",", maps_map_name);
    fprintf(sim_trace_file, "\"desc\":\"%s\",\"cell\":%g,", description, GC_CELL_METERS);
    fprintf(sim_trace_file, "\"units\":[");
    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++) {
        const Unit *unit = &sim_units[unit_index];
        const char *separator = get_separator(unit_index == 0);
        float radius = unit->unit_type->radius;
        float top_speed = unit->top_speed;
        fprintf(sim_trace_file, "%s{\"squad\":%d,\"r\":%g,", separator, unit->squad_index, radius);
        fprintf(sim_trace_file, "\"v\":%g}", top_speed);
    }
    fprintf(sim_trace_file, "],\"frames\":[");
}


// write_trace_lane writes the lane points of `unit` every `TRACE_LANE_STEP_METERS` along the
// squad route. Where the passage is too narrow for the lanes, it writes null; the null breaks
// the lane line in the replay.
static void write_trace_lane(const Squad *squad, const Unit *unit) {
    float route_length = squad->route_length;
    int last_sample_index = (int)floorf(route_length / TRACE_LANE_STEP_METERS);
    for (int sample_index = 0; sample_index <= last_sample_index; sample_index++) {
        float d = (float)sample_index * TRACE_LANE_STEP_METERS;        // route distance
        const char *separator = get_separator(d <= 0);
        V2 point = formation_get_lane_point(squad, unit, d);
        LaneCrossSection cs = formation_get_lane_cross_section(squad, d);        // lanes across it
        if (cs.is_wide_enough)
            fprintf(sim_trace_file, "%s[%.1f,%.1f]", separator, point.x, point.y);
        else
            fprintf(sim_trace_file, "%snull", separator);
    }
}


// write_trace_squad_shape writes the trace object of a squad: unit type, boarding and order
// flags, route, parking spots, and, with lanes on, each member's lane. It leaves the object open
// for the results.
static void write_trace_squad_shape(Squad *squad, int squad_index) {
    // The boarding flag marks a squad with members that head to a carrier.
    const char *unit_type_name = squad->unit_type->name;
    fprintf(sim_trace_file, "%s{\"type\":\"%s\",", get_separator(squad_index == 0),
            unit_type_name);
    if (sim_units[squad->first_unit_index].target_unit_index != NO_TARGET_UNIT)
        fprintf(sim_trace_file, "\"boarding\":1,");
    fprintf(sim_trace_file, "\"moving\":%d,\"route\":[", scenario_has_order[squad_index]);
    for (int point_index = 0; point_index < squad->route_count; point_index++) {
        V2 point = squad->route[point_index];
        const char *separator = get_separator(point_index == 0);
        fprintf(sim_trace_file, "%s[%.1f,%.1f]", separator, point.x, point.y);
    }

    // Parking spots, in member order.
    int first_index = squad->first_unit_index;
    int end_index = squad->first_unit_index + squad->unit_count;
    fprintf(sim_trace_file, "],\"parking\":[");
    for (int unit_index = first_index; unit_index < end_index; unit_index++) {
        V2 parking_position = sim_units[unit_index].parking_position;
        const char *separator = get_separator(unit_index == first_index);
        fprintf(sim_trace_file, "%s[%.1f,%.1f]", separator, parking_position.x,
                parking_position.y);
    }
    fprintf(sim_trace_file, "]");

    // Lanes exist only in formation mode, with `--smoothdriving` on, for a squad with an order.
    bool has_lanes = sim_is_formation_mode() && switches_is_smooth_driving_on &&
                     scenario_has_order[squad_index];
    if (!has_lanes)
        return;

    // In a column, `formation_get_lane_point()` would put every member on the middle line. The
    // flag is cleared while the lanes are written and restored after.
    bool was_in_column = squad->is_in_column;
    squad->is_in_column = false;
    fprintf(sim_trace_file, ",\"lanes\":[");
    for (int unit_index = first_index; unit_index < end_index; unit_index++) {
        fprintf(sim_trace_file, "%s[", get_separator(unit_index == first_index));
        write_trace_lane(squad, &sim_units[unit_index]);
        fputc(']', sim_trace_file);
    }
    fputc(']', sim_trace_file);
    squad->is_in_column = was_in_column;
}


// Results of one squad for a run, as printed and written to the trace. Fields ending in
// `_per_member` are means over the members; the other counts and times are sums over them.
typedef struct {
    float arrive_seconds;        // from the order to the arrival
    float stops_per_member;
    float slow_seconds_per_member;
    float stuck_seconds_per_member;
    float turn_on_spot_seconds_per_member;
    int wait_count;
    float avoidance_turn_seconds;
    float orca_avoidance_seconds;
    int own_bump_count;          // bumps between members, each counted once
    int other_bump_count;        // bumps with units of other squads
    int terrain_slide_count;
    float in_terrain_seconds_per_member;
    float avoidance_onset_count_per_member;
    float top_speed_percent;        // share of travel time at top speed
    float start_seconds;            // from the order to the squad start
    float mean_spread;
    float parking_error_per_member;        // distance from the parking spot at the end
    float parking_error_max;
    int lost_count;                // members too far from their parking spot
    const char *state_text;        // suffix for a squad that did not arrive
} ResultRow;

// Totals over the members of one squad, computed by add_up_members().
typedef struct {
    float parking_error_sum;
    float parking_error_max;
    int stop_count;
    int wait_count;
    int own_bump_sum;        // each bump within the squad counted twice
    int other_bump_count;
    int lost_count;
    int terrain_slide_count;
    int avoidance_onset_count;
    float slow_seconds;
    float stuck_seconds;
    float travel_seconds;
    float top_speed_seconds;
    float avoidance_turn_seconds;
    float orca_avoidance_seconds;
    float turn_on_spot_seconds;
    float in_terrain_seconds;
} MemberSums;


// get_state_text returns the row suffix for a squad that was denied its order or did not arrive,
// and an empty string for a squad that arrived.
static const char *get_state_text(const Squad *squad) {
    if (squad->state == SQUAD_DENIED)
        return " DENIED";
    if (squad->state != SQUAD_ARRIVED)
        return " NOT ARRIVED";
    return "";
}


// add_up_members adds up the counters of the squad members, and their parking errors: the
// distance of each member from its parking spot at the end of the run.
static MemberSums add_up_members(const Squad *squad) {
    MemberSums sums = {0};
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        // Parking error and lost members.
        const Unit *unit = &sim_units[unit_index];
        float parking_error = len(sub(unit->position, unit->parking_position));
        sums.parking_error_sum += parking_error;
        if (parking_error > sums.parking_error_max)
            sums.parking_error_max = parking_error;
        bool is_lost = parking_error > LOST_RADII * unit->unit_type->radius;
        sums.lost_count += is_lost;

        // Counters that `metrics_measure()` updated over the run.
        sums.stop_count += unit->stop_count;
        sums.wait_count += unit->wait_count;
        sums.own_bump_sum += unit->own_bump_count;
        sums.other_bump_count += unit->other_bump_count;
        sums.terrain_slide_count += unit->terrain_slide_count;
        sums.avoidance_onset_count += unit->avoidance_onset_count;
        sums.in_terrain_seconds += unit->in_terrain_seconds;
        sums.slow_seconds += unit->slow_seconds;
        sums.stuck_seconds += unit->stuck_seconds;
        sums.travel_seconds += unit->travel_seconds;
        sums.top_speed_seconds += unit->top_speed_seconds;
        sums.avoidance_turn_seconds += unit->avoidance_turn_seconds;
        sums.orca_avoidance_seconds += unit->orca_avoidance_seconds;
        sums.turn_on_spot_seconds += unit->turn_on_spot_seconds;
    }
    return sums;
}


// make_result_row computes the results of one squad from its members' totals: times counted
// from the order, means per member, and the share of travel time at top speed.
static ResultRow make_result_row(const Squad *squad) {
    MemberSums sums = add_up_members(squad);

    // Times of events that did not happen stay at `NO_EVENT_SECONDS`.
    float start_seconds = NO_EVENT_SECONDS;
    if (squad->start_time_seconds != NOT_STARTED_SECONDS)
        start_seconds = squad->start_time_seconds - squad->order_time_seconds;
    float arrive_seconds = NO_EVENT_SECONDS;
    if (squad->state == SQUAD_ARRIVED)
        arrive_seconds = squad->arrive_time_seconds - squad->order_time_seconds;

    // A squad that never moved has no spread samples, and a squad without travel time has no
    // top speed share.
    float mean_spread = 0;
    if (squad->spread_count)
        mean_spread = squad->spread_sum / (float)squad->spread_count;
    float top_speed_percent = 0;
    if (sums.travel_seconds > 0)
        top_speed_percent = PERCENT * sums.top_speed_seconds / sums.travel_seconds;

    // Each bump within the squad was counted on both members, hence the halved sum.
    float n = (float)squad->unit_count;        // member count
    return (ResultRow){
        .arrive_seconds = arrive_seconds,
        .stops_per_member = (float)sums.stop_count / n,
        .slow_seconds_per_member = sums.slow_seconds / n,
        .stuck_seconds_per_member = sums.stuck_seconds / n,
        .turn_on_spot_seconds_per_member = sums.turn_on_spot_seconds / n,
        .wait_count = sums.wait_count,
        .avoidance_turn_seconds = sums.avoidance_turn_seconds,
        .orca_avoidance_seconds = sums.orca_avoidance_seconds,
        .own_bump_count = sums.own_bump_sum / 2,
        .other_bump_count = sums.other_bump_count,
        .terrain_slide_count = sums.terrain_slide_count,
        .in_terrain_seconds_per_member = sums.in_terrain_seconds / n,
        .avoidance_onset_count_per_member = (float)sums.avoidance_onset_count / n,
        .top_speed_percent = top_speed_percent,
        .start_seconds = start_seconds,
        .mean_spread = mean_spread,
        .parking_error_per_member = sums.parking_error_sum / n,
        .parking_error_max = sums.parking_error_max,
        .lost_count = sums.lost_count,
        .state_text = get_state_text(squad),
    };
}


// `metrics_print_result_header` prints the column names of the result table, in the order of
// `print_result_row()`.
void metrics_print_result_header(void) {
    printf("%-13s %-8s %s %-13s %2s ", "scen", "mode", "q", "type", "n");
    printf("%6s %5s %6s %6s %6s ", "arrive", "stops", "slow_s", "stuck", "onspot");
    printf("%5s %6s %6s ", "waits", "avturn", "orca");
    printf("%4s %4s %7s ", "bmpo", "bmpx", "terrain");
    printf("%9s %5s %6s %5s %5s ", "interrain", "sep", "sepmax", "park", "parkx");
    printf("%4s %4s %5s %5s %5s %5s\n", "lost", "xing", "swaps", "onset", "top", "start");
}


// print_result_row prints the result table row of one squad.
static void print_result_row(int scenario_index, int squad_index, const Squad *squad,
                             const ResultRow *row) {
    printf("%-13s %-8s %d ", SCENARIO_NAME[scenario_index], MODE_NAME[sim_avoid_mode],
           squad_index);
    printf("%-13s %2d ", squad->unit_type->name, squad->unit_count);

    // Result columns, in the order of the header.
    printf("%6.1f %5.2f ", row->arrive_seconds, row->stops_per_member);
    printf("%6.1f %6.1f ", row->slow_seconds_per_member, row->stuck_seconds_per_member);
    printf("%6.1f %5d ", row->turn_on_spot_seconds_per_member, row->wait_count);
    printf("%6.1f %6.1f ", row->avoidance_turn_seconds, row->orca_avoidance_seconds);
    printf("%4d %4d %7d ", row->own_bump_count, row->other_bump_count, row->terrain_slide_count);
    printf("%9.1f %5.1f ", row->in_terrain_seconds_per_member, row->mean_spread);
    printf("%6.1f %5.1f ", squad->max_spread, row->parking_error_per_member);
    printf("%5.1f %4d ", row->parking_error_max, row->lost_count);
    printf("%4d %5d ", squad->crossing_count, squad->swap_count);
    printf("%5.1f %5.1f ", row->avoidance_onset_count_per_member, row->top_speed_percent);
    printf("%5.2f%s\n", row->start_seconds, row->state_text);
}


// write_trace_result writes the results of a squad into its trace object and closes the object.
static void write_trace_result(const Squad *squad, const ResultRow *row) {
    fprintf(sim_trace_file, ",\"arrive\":%.1f", row->arrive_seconds);
    fprintf(sim_trace_file, ",\"stops\":%.2f", row->stops_per_member);
    fprintf(sim_trace_file, ",\"slow\":%.1f", row->slow_seconds_per_member);
    fprintf(sim_trace_file, ",\"stuck\":%.1f", row->stuck_seconds_per_member);
    fprintf(sim_trace_file, ",\"onspot\":%.1f", row->turn_on_spot_seconds_per_member);
    fprintf(sim_trace_file, ",\"waits\":%d", row->wait_count);
    fprintf(sim_trace_file, ",\"avoid_turn\":%.1f", row->avoidance_turn_seconds);
    fprintf(sim_trace_file, ",\"orca\":%.1f", row->orca_avoidance_seconds);
    fprintf(sim_trace_file, ",\"bumps_own\":%d", row->own_bump_count);
    fprintf(sim_trace_file, ",\"bumps_other\":%d", row->other_bump_count);
    fprintf(sim_trace_file, ",\"terrain\":%d", row->terrain_slide_count);
    fprintf(sim_trace_file, ",\"in_terrain\":%.1f", row->in_terrain_seconds_per_member);
    fprintf(sim_trace_file, ",\"spread\":%.1f", row->mean_spread);
    fprintf(sim_trace_file, ",\"spread_max\":%.1f", squad->max_spread);
    fprintf(sim_trace_file, ",\"park_err\":%.1f", row->parking_error_per_member);
    fprintf(sim_trace_file, ",\"park_err_max\":%.1f", row->parking_error_max);
    fprintf(sim_trace_file, ",\"lost\":%d", row->lost_count);
    fprintf(sim_trace_file, ",\"onset_count\":%.1f", row->avoidance_onset_count_per_member);
    fprintf(sim_trace_file, ",\"top_speed\":%.1f", row->top_speed_percent);
    fprintf(sim_trace_file, ",\"start\":%.2f", row->start_seconds);
    fprintf(sim_trace_file, ",\"swaps\":%d}", squad->swap_count);
}


// `metrics_report_squad` writes the trace object of a squad, when a trace is written, and prints
// its result row. A squad without an order gets only its shape in the trace and no result row.
void metrics_report_squad(int scenario_index, int squad_index) {
    Squad *squad = &sim_squads[squad_index];
    if (sim_trace_file)
        write_trace_squad_shape(squad, squad_index);
    if (!scenario_has_order[squad_index]) {
        if (sim_trace_file)
            fputc('}', sim_trace_file);
        return;
    }

    ResultRow row = make_result_row(squad);
    print_result_row(scenario_index, squad_index, squad, &row);
    if (sim_trace_file)
        write_trace_result(squad, &row);
}
