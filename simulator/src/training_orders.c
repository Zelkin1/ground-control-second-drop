// Training orders (`--training SEED`) set up random runs for the training of the neural
// pathing. Each seed loads a random map and places squads around a random meeting point, in one
// of three run kinds: squads with ways that cross near the point, squads that follow each other
// on a long route, or a row of squads that advance side by side. Every ordered squad passes
// checks that make its parking positions reachable within a bounded route length.

#include "sim.h"
#include "simulator.h"
#include "neural.h"
#include "distance_field.h"

#define TRAINING_MAP_COUNT 56
// The seed is spread with two primes of the xxHash32 hash. Otherwise, neighboring seeds would
// start the random generator in neighboring states. TODO: confirm that this matters here.
#define SEED_MULTIPLIER 2246822519u
#define SEED_OFFSET 374761393u
#define MAX_MEETING_ATTEMPTS 200
#define MEETING_CLEARANCE_METERS 15.0f        // free space around the meeting point
#define MAP_MARGIN_METERS 300.0f              // distance of meeting points from the map edges
#define MAX_SPOT_ATTEMPTS 40
#define DESTINATION_CLEARANCE_METERS 8.0f
#define MAX_DETOUR_RATIO 1.5f          // longest route as a multiple of the straight way
#define MAX_ROUTE_SECONDS 60.0f        // longest route as seconds at top speed
#define MAX_RUN_DRAWS 50
#define FULL_SQUAD_SHARE 0.5f         // share of squads with all their members
#define LINE_LAYOUT_SHARE 0.3f        // share of squads in line formation
#define ROLE_COUNT 5

// Crossing runs: each squad starts on one side of the meeting point and goes to the other.
#define MAX_CROSSING_SQUADS 6
// Distance range of starts and destinations from the meeting point.
#define CROSSING_MIN_METERS 60.0f
#define CROSSING_RANGE_METERS 200.0f
#define CROSSING_SPREAD_RADIANS 0.8f        // largest turn of the way out from the way in
#define PARKED_SPOT_RADIUS_METERS 50.0f
#define PARKED_SHARE 0.2f        // share of squads that stand without an order
#define LATE_ORDER_SHARE 0.4f
#define MAX_ORDER_DELAY_SECONDS 3.0f
#define SECOND_ORDER_SHARE 0.2f        // share of squads ordered back to their start
#define SECOND_ORDER_MIN_SECONDS 5.0f
#define SECOND_ORDER_RANGE_SECONDS 8.0f

// Long runs: squads start one behind the other and go to destinations side by side.
#define MAX_LONG_SQUADS 3
#define LONG_MIN_METERS 300.0f
#define LONG_RANGE_METERS 500.0f
#define MAX_LONG_ATTEMPTS 20
#define FOLLOW_GAP_METERS 45.0f
#define START_SCATTER_METERS 15.0f
#define DESTINATION_SPREAD_METERS 40.0f

// Row runs: squads start in a row across their way and advance by the same distance.
#define MIN_ROW_SQUADS 3
#define MAX_ROW_SQUADS 8
#define ROW_GAP_METERS 40.0f
#define ROW_ADVANCE_MIN_METERS 150.0f
#define ROW_ADVANCE_RANGE_METERS 200.0f
#define CROSS_FACING_SHARE 0.5f        // share of runs ending with squads facing sideways

enum { CROSSING_RUN, LONG_RUN, ROW_RUN, RUN_KIND_COUNT };
static const float RUN_KIND_SHARES[RUN_KIND_COUNT] = {0.6f, 0.2f, 0.2f};

// Names of the maps that training runs load; each run draws one.
static const char *TRAINING_MAPS[TRAINING_MAP_COUNT] = {
    "MISSION1",    "MISSION2",    "MISSION3",    "MISSION4",    "MISSION5",    "MISSION6",
    "MISSION7",    "MISSION8",    "MISSION9",    "MISSION10",   "MISSION11",   "MISSION12",
    "MISSION13",   "MISSION14",   "MISSION15",   "W_MISSION1",  "W_MISSION2",  "W_MISSION3",
    "W_MISSION4",  "W_MISSION5",  "W_MISSION6",  "W_MISSION7",  "W_MISSION8",  "W_MISSION9",
    "W_MISSION10", "W_MISSION11", "W_MISSION12", "W_MISSION13", "W_MISSION14", "W_MISSION15",
    "TUTORIAL 1",  "TUTORIAL 2",  "TUTORIAL 3",  "X_1",         "DM1",         "DM2",
    "DM3",         "DM4",         "DM5",         "DM6",         "DM7",         "FZ1",
    "FZ2",         "FZ3",         "FZ4",         "FZ5",         "FZ6",         "FZ7",
    "FZ8",         "FZ9",         "SZ1",         "SZ2",         "SZ3",         "SZ4",
    "SZ5",         "SZ6",
};

// Unit roles of the drawn squads, with the share of squads in each role. The faction of each
// squad is drawn separately.
static const UnitType *const ROLE_TYPES[ROLE_COUNT] = {
    &LIGHT_TANK, &MEDIUM_TANK, &HEAVY_TANK, &MARINE, &COMMAND_APC,
};
static const float ROLE_SHARES[ROLE_COUNT] = {0.25f, 0.25f, 0.2f, 0.2f, 0.1f};

// `SquadShape` holds the drawn unit type, member count, and formation of a squad to place.
typedef struct {
    const UnitType *unit_type;
    int member_count;
    int formation_type;
} SquadShape;

static unsigned random_state;

// `draw_fraction` draws a random number from 0 up to, but not including, 1.
static float draw_fraction(void) {
    return sim_draw_random_fraction(&random_state);
}


// `draw_index` draws a random index from 0 to `count` - 1.
static int draw_index(int count) {
    return sim_draw_random_index(&random_state, count);
}


// `draw_share_index` draws an index from 0 to `count` - 1, where `shares` holds the chance of
// each index. The last index also takes any rest when the shares sum to less than 1.
static int draw_share_index(const float *shares, int count) {
    float fraction = draw_fraction();
    int index = 0;
    while (index < count - 1 && fraction >= shares[index]) {
        fraction -= shares[index];
        index++;
    }
    return index;
}


// `draw_direction` draws a unit vector with a uniformly random direction.
static V2 draw_direction(void) {
    float angle = draw_fraction() * 2 * PI;
    return v2(sinf(angle), cosf(angle));
}


// `draw_squad_shape` draws the unit type, faction, member count, and formation of a squad.
// The squads that are not full have from 1 to the full member count.
static SquadShape draw_squad_shape(void) {
    int role_index = draw_share_index(ROLE_SHARES, ROLE_COUNT);
    const UnitType *unit_type =
        unit_types_get_faction_type(ROLE_TYPES[role_index], draw_index(FACTION_COUNT));
    int member_count = unit_type->units_per_squad;
    if (draw_fraction() >= FULL_SQUAD_SHARE)
        member_count = 1 + draw_index(unit_type->units_per_squad);
    bool is_line = draw_fraction() < LINE_LAYOUT_SHARE;
    return (SquadShape){
        .unit_type = unit_type,
        .member_count = member_count,
        .formation_type = is_line ? LINE_FORMATION_TYPE : SQUARE_FORMATION_TYPE,
    };
}


// `get_point_clearance` returns the clearance from terrain blocking `terrain_class` at the cell
// that holds `point`.
static float get_point_clearance(V2 point, int terrain_class) {
    int cell_x = sim_get_cell_coordinate(point.x);
    int cell_y = sim_get_cell_coordinate(point.y);
    return maps_get_clearance_meters(cell_x, cell_y, terrain_class);
}


// `find_meeting_point` draws a point away from the map edges with room around it for a medium
// tank, and stores it in `meeting`. It returns false when no attempt finds one.
static bool find_meeting_point(V2 *meeting) {
    float span = MAP_SIZE_METERS - 2 * MAP_MARGIN_METERS;
    for (int attempt_index = 0; attempt_index < MAX_MEETING_ATTEMPTS; attempt_index++) {
        float x = MAP_MARGIN_METERS + draw_fraction() * span;
        float y = MAP_MARGIN_METERS + draw_fraction() * span;
        *meeting = v2(x, y);
        if (get_point_clearance(*meeting, MEDIUM_TANK.terrain_class) >= MEETING_CLEARANCE_METERS)
            return true;
    }
    return false;
}


// `is_inside_map` tells whether `point` lies at least `MAP_MARGIN_METERS` inside each map edge.
static bool is_inside_map(V2 point) {
    float high = MAP_SIZE_METERS - MAP_MARGIN_METERS;
    bool is_above_low = point.x >= MAP_MARGIN_METERS && point.y >= MAP_MARGIN_METERS;
    return is_above_low && point.x <= high && point.y <= high;
}


// `can_place_squad` lays out the squad `shape` as the game does, with its row centered on
// `row_center` and facing `direction`, and stores the member positions in `positions` as x, y
// pairs. It tells whether the layout succeeded with every member on a free spot.
static bool can_place_squad(const SquadShape *shape, V2 row_center, V2 direction,
                            float *positions) {
    const UnitType *unit_type = shape->unit_type;
    bool is_laid_out = gc_lay_out_formation(
        row_center.x, row_center.y, direction.x, direction.y, shape->member_count,
        unit_type->radius, unit_type->terrain_class, shape->formation_type, positions);
    if (!is_laid_out)
        return false;
    for (int position_index = 0; position_index < shape->member_count; position_index++) {
        V2 position = sim_get_pair_point(positions, position_index);
        if (!scenario_is_free_spot(position, unit_type->radius, unit_type->terrain_class))
            return false;
    }
    return true;
}


// `measure_path_length` returns the length of the path from `start` through the first
// `point_count` points of `sim_path_points`. `find_search_test_route()` fills `sim_path_points`.
static float measure_path_length(V2 start, int point_count) {
    float length = 0;
    V2 from = start;
    for (int point_index = 0; point_index < point_count; point_index++) {
        V2 to = sim_get_pair_point(sim_path_points, point_index);
        length += len(sub(to, from));
        from = to;
    }
    return length;
}


// `is_parking_reachable` tells whether a field over the route in `sim_path_points`, from `start`
// to `destination`, reaches each of the `parking_positions` of the squad `shape`.
static bool is_parking_reachable(const SquadShape *shape, V2 start, V2 destination,
                                 int point_count, const float *parking_positions) {
    // The test squad takes the index of the next squad to be added. No existing squad uses
    // the field slot of that index. TODO: confirm why it is static; possibly to keep the
    // `Squad` struct off the stack.
    static Squad check_squad;

    // The route starts at `start`. It takes one waypoint and leaves the rest to the path.
    int max_count = MAX_WAYPOINTS - 1;
    int count = point_count < max_count ? point_count : max_count;
    check_squad.squad_index = sim_squad_count;
    check_squad.unit_type = shape->unit_type;
    check_squad.destination = destination;
    check_squad.route[0] = start;
    for (int point_index = 0; point_index < count; point_index++)
        check_squad.route[point_index + 1] = sim_get_pair_point(sim_path_points, point_index);
    check_squad.route_count = count + 1;
    if (!neural_compute_squad_field(&check_squad))
        return false;

    const DistanceField *field = neural_find_squad_field(&check_squad);
    for (int parking_index = 0; parking_index < shape->member_count; parking_index++) {
        V2 position = sim_get_pair_point(parking_positions, parking_index);
        if (neural_get_field_meters(field, position) >= UNREACHED_FIELD_METERS)
            return false;
    }
    return true;
}


// `try_ordered_squad` adds the squad `shape` at `start` and orders it to `destination` when the
// order passes every check, and returns the new squad index, or `NO_SQUAD` otherwise.
static int try_ordered_squad(const SquadShape *shape, V2 start, V2 destination) {
    const UnitType *unit_type = shape->unit_type;
    V2 way = sub(destination, start);
    float straight = len(way);
    V2 direction = mul(way, 1 / straight);
    float positions[2 * MAX_MEMBERS];
    if (!can_place_squad(shape, start, direction, positions))
        return NO_SQUAD;
    if (get_point_clearance(destination, unit_type->terrain_class) < DESTINATION_CLEARANCE_METERS)
        return NO_SQUAD;

    // The route must exist and stay short: no long detour, and no longer than the unit type
    // drives in `MAX_ROUTE_SECONDS` at top speed.
    int point_count = find_search_test_route(start, destination, unit_type);
    if (point_count == 0)
        return NO_SQUAD;
    float route_length = measure_path_length(start, point_count);
    bool is_detour = route_length > MAX_DETOUR_RATIO * straight;
    if (is_detour || route_length > unit_type->top_speed * MAX_ROUTE_SECONDS)
        return NO_SQUAD;

    // The layout at the destination must be free and reachable on the field. Otherwise, some
    // members would get no parking position they can reach.
    if (!can_place_squad(shape, destination, direction, positions))
        return NO_SQUAD;
    if (!is_parking_reachable(shape, start, destination, point_count, positions))
        return NO_SQUAD;
    int squad_index = sim_squad_count;
    scenario_add_squad(unit_type, shape->member_count, SCENARIO_TEAM, start, direction,
                       shape->formation_type);
    scenario_set_order(squad_index, destination);
    return squad_index;
}


// `add_parked_squad` adds the squad `shape` without an order at a random free spot near
// `meeting`, facing a random direction. It adds nothing when no attempt finds a free spot.
static void add_parked_squad(const SquadShape *shape, V2 meeting) {
    for (int attempt_index = 0; attempt_index < MAX_SPOT_ATTEMPTS; attempt_index++) {
        V2 offset = mul(draw_direction(), draw_fraction() * PARKED_SPOT_RADIUS_METERS);
        V2 center = add(meeting, offset);
        V2 direction = draw_direction();
        float positions[2 * MAX_MEMBERS];
        if (!can_place_squad(shape, center, direction, positions))
            continue;
        scenario_add_squad(shape->unit_type, shape->member_count, SCENARIO_TEAM, center, direction,
                           shape->formation_type);
        return;
    }
}


// `add_crossing_squad` adds the squad `shape` with an order that passes near `meeting`: it
// starts on one side of the point and goes to the far side, with its way out turned by up to
// `CROSSING_SPREAD_RADIANS` from its way in. Some squads get a late or a second order.
//
//      start *
//             \  way in
//              * meeting
//              |  way out, turned from the way in by up to the spread angle
//              * destination
//
static void add_crossing_squad(const SquadShape *shape, V2 meeting) {
    for (int attempt_index = 0; attempt_index < MAX_SPOT_ATTEMPTS; attempt_index++) {
        float angle = draw_fraction() * 2 * PI;
        float turn = (2 * draw_fraction() - 1) * CROSSING_SPREAD_RADIANS;
        float start_distance = CROSSING_MIN_METERS + draw_fraction() * CROSSING_RANGE_METERS;
        float end_distance = CROSSING_MIN_METERS + draw_fraction() * CROSSING_RANGE_METERS;
        V2 start_direction = v2(cosf(angle), sinf(angle));
        V2 start = add(meeting, mul(start_direction, start_distance));
        V2 end_direction = v2(cosf(angle + turn), sinf(angle + turn));
        V2 destination = sub(meeting, mul(end_direction, end_distance));
        int squad_index = try_ordered_squad(shape, start, destination);
        if (squad_index == NO_SQUAD)
            continue;

        // A late order starts after a random delay, and a second order sends the squad back
        // to its start.
        if (draw_fraction() < LATE_ORDER_SHARE)
            scenario_order_seconds[squad_index] = draw_fraction() * MAX_ORDER_DELAY_SECONDS;
        if (draw_fraction() < SECOND_ORDER_SHARE) {
            float delay_seconds = draw_fraction() * SECOND_ORDER_RANGE_SECONDS;
            float second_order_seconds = SECOND_ORDER_MIN_SECONDS + delay_seconds;
            scenario_set_second_order(squad_index, second_order_seconds, start);
        }
        return;
    }
}


// `set_up_crossing_run` adds 1 to `MAX_CROSSING_SQUADS` squads around `meeting`, most with
// crossing orders and some parked near the point. The first squad is never parked; each run
// thus has at least one attempt at an ordered squad.
static void set_up_crossing_run(V2 meeting) {
    int target_count = 1 + draw_index(MAX_CROSSING_SQUADS);
    for (int added_index = 0; added_index < target_count; added_index++) {
        SquadShape shape = draw_squad_shape();
        bool is_parked = added_index > 0 && draw_fraction() < PARKED_SHARE;
        if (is_parked)
            add_parked_squad(&shape, meeting);
        else
            add_crossing_squad(&shape, meeting);
    }
}


// `set_up_long_run` draws a long route from `meeting` that a medium tank can drive, and sends
// 1 to `MAX_LONG_SQUADS` squads along it. Each squad starts `FOLLOW_GAP_METERS` behind the one
// before, and the destinations alternate to the right and left of the route end.
//
//   Facing along the route, with right as given by `get_right()`:
//
//      dest 2    dest 0    dest 1      destinations, `DESTINATION_SPREAD_METERS` apart
//         *         *         *
//                   ^
//                   |  route
//                   |
//                   o  start 0, at `meeting`
//                   o  start 1, `FOLLOW_GAP_METERS` behind start 0
//                   o  start 2
//
static void set_up_long_run(V2 meeting) {
    for (int attempt_index = 0; attempt_index < MAX_LONG_ATTEMPTS; attempt_index++) {
        // The route end must lie inside the map margins, and a medium tank must find a route.
        V2 direction = draw_direction();
        float distance = LONG_MIN_METERS + draw_fraction() * LONG_RANGE_METERS;
        V2 destination = add(meeting, mul(direction, distance));
        bool is_usable = is_inside_map(destination) &&
                         find_search_test_route(meeting, destination, &MEDIUM_TANK) > 0;
        if (!is_usable)
            continue;
        V2 right = get_right(direction);
        int target_count = 1 + draw_index(MAX_LONG_SQUADS);
        for (int added_index = 0; added_index < target_count; added_index++) {
            SquadShape shape = draw_squad_shape();

            // `side` counts destination spreads to the right: 0, +1, -1, +2, -2, and so on.
            int spread_steps = (added_index + 1) / 2;
            float side = (added_index % 2 ? 1.0f : -1.0f) * (float)spread_steps;
            V2 behind = mul(direction, -FOLLOW_GAP_METERS * (float)added_index);
            V2 spread = mul(right, side * DESTINATION_SPREAD_METERS);

            // Each start is scattered around its place in the column.
            for (int spot_index = 0; spot_index < MAX_SPOT_ATTEMPTS; spot_index++) {
                float scatter_x = (2 * draw_fraction() - 1) * START_SCATTER_METERS;
                float scatter_y = (2 * draw_fraction() - 1) * START_SCATTER_METERS;
                V2 column_place = add(meeting, behind);
                V2 start = add(column_place, v2(scatter_x, scatter_y));
                if (try_ordered_squad(&shape, start, add(destination, spread)) != NO_SQUAD)
                    break;
            }
        }
        return;
    }
}


// `set_up_row_run` places `MIN_ROW_SQUADS` to `MAX_ROW_SQUADS` squads in a row centered on
// `meeting`, across a random direction, and orders each to advance the same distance in that
// direction. In some runs, all squads end facing the same way along the row.
//
//   Facing along `direction`, with right as given by `get_right()`:
//
//      *       *       *       *       destinations, `advance` ahead of the starts
//      ^       ^       ^       ^
//      |       |       |       |
//      o-------o---+---o-------o       starts, `ROW_GAP_METERS` apart
//               meeting
//
static void set_up_row_run(V2 meeting) {
    V2 direction = draw_direction();
    V2 right = get_right(direction);
    float advance = ROW_ADVANCE_MIN_METERS + draw_fraction() * ROW_ADVANCE_RANGE_METERS;
    bool is_cross_facing = draw_fraction() < CROSS_FACING_SHARE;
    V2 left = mul(right, -1);
    V2 facing = draw_fraction() < 0.5f ? right : left;
    int row_squad_count = MIN_ROW_SQUADS + draw_index(MAX_ROW_SQUADS - MIN_ROW_SQUADS + 1);

    // A squad that fails the order checks leaves a gap in the row.
    for (int place_index = 0; place_index < row_squad_count; place_index++) {
        SquadShape shape = draw_squad_shape();
        float offset = ((float)place_index - (float)(row_squad_count - 1) / 2.0f) * ROW_GAP_METERS;
        V2 start = add(meeting, mul(right, offset));
        V2 destination = add(start, mul(direction, advance));
        int squad_index = try_ordered_squad(&shape, start, destination);
        if (squad_index != NO_SQUAD && is_cross_facing)
            scenario_order_facings[squad_index] = facing;
    }
}


// `draw_training_run` loads a random map and sets up a run of a random kind on it. The run
// stays empty when no attempt finds a meeting point.
static void draw_training_run(void) {
    // The order checks compute fields from the added costs of the map. Without the forget
    // call, they would use the costs of the map before.
    maps_load_map(TRAINING_MAPS[draw_index(TRAINING_MAP_COUNT)]);
    neural_forget_distance_fields();
    V2 meeting;
    if (!find_meeting_point(&meeting))
        return;
    int run_kind = draw_share_index(RUN_KIND_SHARES, RUN_KIND_COUNT);
    if (run_kind == LONG_RUN)
        set_up_long_run(meeting);
    else if (run_kind == ROW_RUN)
        set_up_row_run(meeting);
    else
        set_up_crossing_run(meeting);
}


// `has_ordered_squad` tells whether any squad of the scenario has an order.
static bool has_ordered_squad(void) {
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        if (scenario_has_order[squad_index])
            return true;
    }
    return false;
}


// `training_set_up_orders` sets up the training run of `seed`. It draws the run again, up to
// `MAX_RUN_DRAWS` times, until at least one squad has an order; a run without one would train
// nothing. The last draw stays even when it has no order.
void training_set_up_orders(unsigned seed) {
    random_state = seed * SEED_MULTIPLIER + SEED_OFFSET;
    for (int attempt_index = 0; attempt_index < MAX_RUN_DRAWS; attempt_index++) {
        scenario_clear();
        draw_training_run();
        if (has_ordered_squad())
            return;
    }
}
