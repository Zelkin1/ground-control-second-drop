// Test scenarios: each one loads a game map, places squads, and defines their move orders.
// With a nonzero seed, squad and unit start positions are jittered. Each scenario then gives
// many slightly different runs to average over. The command-line variants (faction,
// layout, unit profile, squad size, and speed boost) change every scenario in the same way.
//
// Positions are map coordinates in meters, with x toward the east and y toward the north.
// Angles are measured clockwise from the north, in map view: angle `a` faces `(sin a, cos a)`.

#include <stdlib.h>
#include <string.h>

#include "group_places.h"
#include "sim.h"
#include "simulator.h"

#define ALL_MEMBERS 0                           // `scenario_max_member_count` for full squads
#define START_GAP_METERS 0.5f                   // min gap between unit bodies at the start
#define SQUAD_JITTER_ATTEMPTS 50                // random squad offsets tried before giving up
#define SQUAD_JITTER_SPANS 1.5f                 // max squad offset, in squad spans
#define UNIT_JITTER_METERS 1.5f                 // max unit offset along x and along y
#define UNIT_JITTER_RADIANS 0.05f               // max unit angle offset
#define SEED_HASH_MULTIPLIER 2654435761u        // Knuth's hash factor, near 2^32 / golden ratio
#define SCENARIO_HASH_MULTIPLIER 40503u         // the same for 16 bits, near 2^16 / golden ratio

// Distances and times that place the squads and time the orders of each scenario. The
// scenario descriptions below explain the layouts.
#define RIDGE_GAP_METERS 50.0f                 // side gap between the two ridge squads
#define FOLLOW_GAP_METERS 45.0f                // gap between squads in the corridor column
#define SPREAD_DESTINATION_METERS 40.0f        // side gap between corridor destinations
#define WINDING_TANK_SQUAD_COUNT 3
#define WINDING_GAP_METERS 60.0f        // gap between tank squads at start and end
#define SIX_SQUADS_COUNT 6
#define SIX_SQUADS_GAP_METERS 40.0f             // gap between squads in both rows
#define SIX_SQUADS_ADVANCE_METERS 250.0f        // distance from the start row to the end row
#define OVERTAKE_SQUAD_COUNT 3
#define OVERTAKE_GAP_METERS 45.0f             // gap between squads in the overtake column
#define OVERTAKE_END_GAP_METERS 60.0f         // gap between overtake destinations
#define OVERTAKE_ADVANCE_METERS 400.0f        // heavy destination, east of the heavy start
#define GROUP_MOVE_SQUAD_COUNT 4
#define GROUP_MOVE_ADVANCE_METERS 400.0f
#define DIAGONAL_NORTH_METERS 400.0f
#define MIXED_GROUP_SQUAD_COUNT 8
#define GROUP_FORMATION_TYPE 5
#define SQUAD_WIDTH_ROUNDING 0.9f
#define CLOSE_RETURN_SECONDS 16.0f                  // time of the orders back to the start
#define BOARDING_SQUAD_GAP_METERS 18.0f             // gap between the two marine squad centers
#define BOARDING_APC_BEHIND_METERS 60.0f            // APC start, west of the marines
#define BOARDING_APC_PAST_METERS 150.0f             // APC destination, east of the marines
#define BOARDING_APC_ORDER_SECONDS 2.0f             // delay of the APC order
#define MARINE_ORDERS_SQUAD_GAP_METERS 12.0f        // gap between the two marine squad centers
#define INFANTRY_ORDERS_PERIOD_SECONDS 8.0f         // time between two orders
#define INFANTRY_ORDERS_COUNT 5
#define BIG_SQUADS_SQUAD_GAP_METERS 20.0f        // gap between the two Faithful squad centers
#define STRESS_COLUMN_COUNT 8
#define STRESS_ROW_COUNT 4
#define STRESS_TYPE_COUNT 4
#define STRESS_GAP_METERS 40.0f              // gap between grid places
#define STRESS_ADVANCE_METERS 300.0f         // distance from the start grid to the east grid
#define STRESS_ORDER_GAP_SECONDS 0.1f        // delay between orders of one wave
#define STRESS_WAVE_SECONDS 6.0f             // time between the starts of two waves

// Speed boost of `--boost`: top speed and acceleration are multiplied by `BOOSTER_FACTOR`
// for `BOOSTER_SECONDS`. These values match the game: its speed effects function (0x4fb940)
// in gc.exe applies SPEED.ATM (`SE_SPEED`, used only by the Order light and heavy tanks) in
// the same way (NOTES.md, "Unit data").
#define BOOSTER_FACTOR 1.5f
#define BOOSTER_SECONDS 60.0f

// Formation layouts that `--layout` accepts, and the game formation type of each.
const char *LAYOUT_NAME[LAYOUT_COUNT] = {
    [LAYOUT_SQUARE] = "square",
    [LAYOUT_LINE] = "line",
};
static const int LAYOUT_FORMATION_TYPE[LAYOUT_COUNT] = {
    [LAYOUT_SQUARE] = SQUARE_FORMATION_TYPE,
    [LAYOUT_LINE] = LINE_FORMATION_TYPE,
};

// Command-line variants that apply to all scenarios.
int scenario_faction = FACTION_CRAYVEN;
int scenario_max_member_count = ALL_MEMBERS;
int scenario_layout = LAYOUT_SQUARE;
int scenario_profile = PROFILE_BALANCED;
float scenario_boost_start_seconds = NO_BOOST;
float scenario_boost_cycle_seconds = NO_BOOST_CYCLE;
float scenario_boost_stagger_seconds = 0;

static const V2 EAST = {
    .x = 1,
    .y = 0,
};
static const V2 NORTH = {
    .x = 0,
    .y = 1,
};

enum {
    SCENARIO_HEADON,
    SCENARIO_HEADON_VALLEYS,
    SCENARIO_RIDGE,
    SCENARIO_CORRIDOR,
    SCENARIO_HEAVIES,
    SCENARIO_WINDING,
    SCENARIO_SIX_SQUADS,
    SCENARIO_SINGLE_UNITS,
    SCENARIO_CLOSE_QUARTERS,
    SCENARIO_BOARDING,
    SCENARIO_MARINE_ORDERS,
    SCENARIO_OVERTAKE,
    SCENARIO_LIGHT_DIAGONAL,
    SCENARIO_STRESS,
    SCENARIO_REVERSE,
    SCENARIO_TRAINING,
    SCENARIO_MIXED_GROUP,
    SCENARIO_MIXED_GROUP_DIAGONAL,
    SCENARIO_BIG_SQUADS,
};

// Fixed key per scenario that seeds its jitter. It does not depend on the enum position;
// otherwise, adding or reordering scenarios would change the start positions of the others.
// Keys 0, 2, 6, 10, 11, 13, 17, 22, and 23 are unused. Key 6 belonged to an `infantry`
// scenario that `closequarters` now covers (NOTES.md, scenario table).
static const unsigned SCENARIO_JITTER_KEY[SCENARIO_COUNT] = {
    [SCENARIO_HEADON] = 1,          [SCENARIO_HEADON_VALLEYS] = 3,
    [SCENARIO_RIDGE] = 4,           [SCENARIO_CORRIDOR] = 5,
    [SCENARIO_HEAVIES] = 7,         [SCENARIO_WINDING] = 8,
    [SCENARIO_SIX_SQUADS] = 9,      [SCENARIO_SINGLE_UNITS] = 12,
    [SCENARIO_CLOSE_QUARTERS] = 14, [SCENARIO_BOARDING] = 15,
    [SCENARIO_MARINE_ORDERS] = 16,  [SCENARIO_OVERTAKE] = 21,
    [SCENARIO_LIGHT_DIAGONAL] = 24, [SCENARIO_STRESS] = 18,
    [SCENARIO_REVERSE] = 19,        [SCENARIO_TRAINING] = 20,
    [SCENARIO_MIXED_GROUP] = 25,    [SCENARIO_MIXED_GROUP_DIAGONAL] = 26,
    [SCENARIO_BIG_SQUADS] = 27,
};

// Scenarios that run when none is named, in this order. The stress, reverse, training, and
// big-squad scenarios run only when named. `stress` is a timing test with 32 squads, and
// `bigsquads` a test of 12-member squads; with either, the compared totals over all scenarios
// would change. `training` holds the random training runs of the neural network (NOTES.md).
// TODO: confirm why `reverse` is left out.
const int SCENARIO_RUN_ORDER[RUN_ORDER_COUNT] = {
    SCENARIO_HEADON,         SCENARIO_HEADON_VALLEYS, SCENARIO_HEAVIES,
    SCENARIO_RIDGE,          SCENARIO_CORRIDOR,       SCENARIO_OVERTAKE,
    SCENARIO_LIGHT_DIAGONAL, SCENARIO_MIXED_GROUP,    SCENARIO_MIXED_GROUP_DIAGONAL,
    SCENARIO_WINDING,        SCENARIO_SIX_SQUADS,     SCENARIO_SINGLE_UNITS,
    SCENARIO_CLOSE_QUARTERS, SCENARIO_BOARDING,       SCENARIO_MARINE_ORDERS,
};

// Scenario names on the command line and in the results.
const char *SCENARIO_NAME[SCENARIO_COUNT] = {
    [SCENARIO_HEADON] = "headon",
    [SCENARIO_HEADON_VALLEYS] = "headonvalleys",
    [SCENARIO_RIDGE] = "ridge",
    [SCENARIO_CORRIDOR] = "corridor",
    [SCENARIO_HEAVIES] = "heavies",
    [SCENARIO_WINDING] = "winding",
    [SCENARIO_SIX_SQUADS] = "sixsquads",
    [SCENARIO_SINGLE_UNITS] = "singleunits",
    [SCENARIO_CLOSE_QUARTERS] = "closequarters",
    [SCENARIO_BOARDING] = "boarding",
    [SCENARIO_MARINE_ORDERS] = "marineorders",
    [SCENARIO_OVERTAKE] = "overtake",
    [SCENARIO_LIGHT_DIAGONAL] = "lightdiagonal",
    [SCENARIO_STRESS] = "stress",
    [SCENARIO_REVERSE] = "reverse",
    [SCENARIO_TRAINING] = "training",
    [SCENARIO_MIXED_GROUP] = "mixedgroup",
    [SCENARIO_MIXED_GROUP_DIAGONAL] = "mixedgroupdiagonal",
    [SCENARIO_BIG_SQUADS] = "bigsquads",
};

// Game map of each scenario. The training scenario picks a random map itself.
static const char *SCENARIO_MAP[SCENARIO_COUNT] = {
    [SCENARIO_HEADON] = "FZ7",         [SCENARIO_HEADON_VALLEYS] = "MISSION10",
    [SCENARIO_RIDGE] = "W_MISSION4",   [SCENARIO_CORRIDOR] = "MISSION10",
    [SCENARIO_HEAVIES] = "FZ7",        [SCENARIO_WINDING] = "MISSION6",
    [SCENARIO_SIX_SQUADS] = "FZ1",     [SCENARIO_SINGLE_UNITS] = "FZ7",
    [SCENARIO_CLOSE_QUARTERS] = "FZ1", [SCENARIO_BOARDING] = "FZ1",
    [SCENARIO_MARINE_ORDERS] = "FZ1",  [SCENARIO_OVERTAKE] = "FZ1",
    [SCENARIO_LIGHT_DIAGONAL] = "FZ1", [SCENARIO_STRESS] = "FZ1",
    [SCENARIO_REVERSE] = "FZ1",        [SCENARIO_TRAINING] = NULL,
    [SCENARIO_MIXED_GROUP] = "FZ1",    [SCENARIO_MIXED_GROUP_DIAGONAL] = "FZ1",
    [SCENARIO_BIG_SQUADS] = "FZ1",
};

// Description of each scenario, written into the trace file with each run.
const char *SCENARIO_DESCRIPTION[SCENARIO_COUNT] = {
    [SCENARIO_HEADON] = ("FZ7, on a plateau bounded by cliffs: a light-tank squad and a "
                         "medium-tank squad meet head-on as they swap ends."),
    [SCENARIO_HEADON_VALLEYS] = ("MISSION10: two medium-tank squads meet head-on in the winding "
                                 "valleys between hill ridges."),
    [SCENARIO_RIDGE] = ("W_MISSION4: medium and heavy tanks drive next to each other around a "
                        "long cliff band."),
    [SCENARIO_CORRIDOR] = ("MISSION10: medium, light and heavy tanks follow each other through "
                           "valleys with seven turns."),
    [SCENARIO_HEAVIES] = ("FZ7, on a plateau bounded by cliffs: two heavy-tank squads meet "
                          "head-on as they swap ends, and a third crosses both of their routes."),
    [SCENARIO_WINDING] = ("MISSION6: light, medium, heavy and marine squads drive one after "
                          "another, the fastest first, through wide cliff valleys with frequent, "
                          "sharp turns, and never meet."),
    [SCENARIO_SIX_SQUADS] = ("FZ1, open field: six light, medium and heavy squads stand in a "
                             "row facing east and form a new row along their way, 250 m "
                             "ahead, facing south."),
    [SCENARIO_SINGLE_UNITS] = ("FZ7, on a plateau bounded by cliffs: a medium-tank squad drives "
                               "north, and three command APCs, each a squad of one unit, meet it "
                               "head-on, cross its route and follow it. South of the plateau, a "
                               "fourth APC turns around and drives alone."),
    [SCENARIO_CLOSE_QUARTERS] = ("FZ1, open field: two marine squads meet head-on, and a medium "
                                 "and a light tank squad meet head-on across their way, all four "
                                 "at the same point and the same time; 16 s after the start, "
                                 "each squad turns back to its start, and they meet again."),
    [SCENARIO_BOARDING] = ("FZ1, open field: two marine squads stand next to each other and get "
                           "the order to board a command APC 60 m behind them. 2 s later, the APC "
                           "gets the order to drive to a point 150 m past them, so its way leads "
                           "through them."),
    [SCENARIO_MARINE_ORDERS] = ("FZ1, open field: two marine squads stand next to each other, "
                                "close to a parked light-tank squad, and get five move orders "
                                "8 s apart, each in another direction, that lead past the "
                                "tanks."),
    [SCENARIO_OVERTAKE] = ("FZ1, open field: a heavy, a medium and a light squad drive east in a "
                           "column, the slowest first, 45 m apart. Their destinations lie on the "
                           "same line, 60 m apart, the faster squads farther ahead, so the faster "
                           "squads must get past the slower ones."),
    [SCENARIO_LIGHT_DIAGONAL] = ("FZ1, open field: four light squads stand side by side facing "
                                 "east, as close as the game places squads for a group move "
                                 "order. Their target lies 400 m east and 400 m north, so each "
                                 "drives diagonally, to a row laid out facing north-east."),
    [SCENARIO_STRESS] = ("FZ1, open field, stress test: 32 light, medium, heavy and marine squads "
                         "stand in a grid of 8 columns and 4 rows. In three waves 6 s apart, the "
                         "squads get orders one after another, 0.1 s apart: to a grid 300 m east, "
                         "then to the mirrored places of that grid, then back to the start "
                         "grid."),
    [SCENARIO_REVERSE] = ("FZ1, open field: four squads face east and get backward move orders. "
                          "A medium-tank squad backs to a point behind it, a heavy-tank squad to "
                          "a point behind and to its right, and a light-tank squad turns around "
                          "on the spot and backs to a point ahead of it; a marine squad walks "
                          "forward, since infantry never reverses."),
    [SCENARIO_TRAINING] = ("Training orders for neural pathing: a random map, and random squads "
                           "whose orders cross near one point, some of them parked there."),
    [SCENARIO_MIXED_GROUP] = ("FZ1, open field: eight squads of mixed unit types stand in two "
                              "rows of four facing east, as close as the game places squads for "
                              "a group move order. Front row, from north to south: scouts, light "
                              "tanks, medium tanks and a command APC; back row: artillery, "
                              "medium tanks, Jaegers and artillery. One group order sends them "
                              "400 m east, to two rows laid out the same way, and each squad "
                              "gets the target that matches its place in the group."),
    [SCENARIO_MIXED_GROUP_DIAGONAL] = ("FZ1, open field: the eight mixed squads of mixedgroup "
                                       "stand in the same two rows facing east. Their group "
                                       "order target lies 400 m east and 400 m north, so they "
                                       "drive diagonally, to two rows laid out facing "
                                       "north-east, and each squad gets the target that matches "
                                       "its place in the group."),
    [SCENARIO_BIG_SQUADS] = ("FZ1, open field: two Faithful squads of 12 members stand next to "
                             "each other, close to a parked light-tank squad, and get five move "
                             "orders 8 s apart, each in another direction, that lead past the "
                             "tanks."),
};

// Scenario orders, indexed by squad. Each squad has at most one first order, given at
// `scenario_order_seconds` (0 for the first tick), and one second order. Further orders go to the
// timed order list. A zero `scenario_order_facings` entry leaves the facing to the move order.
V2 scenario_order_destinations[MAX_SQUADS];
V2 scenario_order_facings[MAX_SQUADS];
bool scenario_has_order[MAX_SQUADS];
float scenario_order_seconds[MAX_SQUADS];
V2 scenario_second_order_destinations[MAX_SQUADS];
float scenario_second_order_seconds[MAX_SQUADS];
bool scenario_has_second_order[MAX_SQUADS];
TimedOrder scenario_timed_orders[MAX_TIMED_ORDERS];
int scenario_timed_order_count;

// Random state for start jitter; 0 turns jitter off.
static unsigned jitter_state;


// `draw_jitter` returns a uniform random value in [-1, 1).
static float draw_jitter(void) {
    return (float)sim_next_random(&jitter_state) / (RANDOM_RANGE / 2) - 1;
}


// `scenario_is_free_spot` tells whether a unit of the given radius and terrain class can start at
// `point`: the map cell must be passable for the class, and the unit must keep
// `START_GAP_METERS` from all units placed so far.
bool scenario_is_free_spot(V2 point, float radius, int terrain_class) {
    // Cell values above the terrain class are impassable for it.
    if (gc_get_cell_at(point.x, point.y) > terrain_class)
        return false;
    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++) {
        float min_distance = radius + sim_units[unit_index].unit_type->radius + START_GAP_METERS;
        float distance_squared = length_squared(sub(sim_units[unit_index].position, point));
        if (distance_squared < min_distance * min_distance)
            return false;
    }
    return true;
}


// `measure_squad_span` returns the largest distance between two parking positions, and at
// least one unit diameter. One unit diameter is the span of a squad of one unit.
static float measure_squad_span(const UnitType *unit_type, const float *parking_positions,
                                int parking_count) {
    float span = 2 * unit_type->radius;
    for (int first_index = 0; first_index < parking_count; first_index++) {
        for (int second_index = first_index + 1; second_index < parking_count; second_index++) {
            V2 first = sim_get_pair_point(parking_positions, first_index);
            V2 second = sim_get_pair_point(parking_positions, second_index);
            float distance = len(sub(first, second));
            span = fmaxf(span, distance);
        }
    }
    return span;
}


// `jitter_squad` moves a laid-out squad by a random offset of up to `SQUAD_JITTER_SPANS`
// squad spans, and lays it out again there. It keeps the first offset with a valid and free
// layout; if no attempt succeeds, `parking_positions` stay unchanged.
static void jitter_squad(const UnitType *unit_type, int member_count, V2 row_center, V2 direction,
                         int formation_type, float *parking_positions) {
    int terrain_class = unit_type->terrain_class;
    float span = measure_squad_span(unit_type, parking_positions, member_count);
    float max_offset = SQUAD_JITTER_SPANS * span;
    for (int attempt_index = 0; attempt_index < SQUAD_JITTER_ATTEMPTS; attempt_index++) {
        // Offsets are drawn in a square and those outside the inscribed disc are rejected.
        // The kept offsets are then uniform over the disc.
        float offset_x = draw_jitter();
        float offset_y = draw_jitter();
        V2 offset = mul(v2(offset_x, offset_y), max_offset);
        V2 moved_center = add(row_center, offset);
        bool is_short_enough = len(offset) <= max_offset;
        if (!is_short_enough)
            continue;

        // The straight line from the scenario position must be passable. Otherwise, the
        // squad could start behind a cliff or in another valley.
        int ray_result =
            gc_cast_ray(row_center.x, row_center.y, moved_center.x, moved_center.y, terrain_class);
        if (ray_result != GC_RAY_CLEAR)
            continue;

        // The formation is laid out again at the new center, and every spot must be free.
        float moved[2 * MAX_UNITS];
        bool is_laid_out = gc_lay_out_formation(moved_center.x, moved_center.y, direction.x,
                                                direction.y, member_count, unit_type->radius,
                                                terrain_class, formation_type, moved);
        if (!is_laid_out)
            continue;
        bool is_free = true;
        for (int parking_index = 0; parking_index < member_count && is_free; parking_index++) {
            V2 parking_position = sim_get_pair_point(moved, parking_index);
            is_free = scenario_is_free_spot(parking_position, unit_type->radius, terrain_class);
        }
        if (is_free) {
            memcpy(parking_positions, moved, sizeof(float) * 2 * member_count);
            return;
        }
    }
}


// `add_unit` adds a parked unit to the squad that `scenario_add_squad()` is building, at
// `position` with body angle `angle` and final facing `direction`.
static void add_unit(const UnitType *unit_type, int team, V2 position, float angle, V2 direction) {
    // Identity and speed; the profile scales the top speed.
    Unit *unit = &sim_units[sim_unit_count];
    sim_unit_count++;
    memset(unit, 0, sizeof *unit);
    unit->unit_type = unit_type;
    unit->squad_index = sim_squad_count;
    unit->team = team;
    unit->target_unit_index = NO_TARGET_UNIT;
    unit->base_top_speed = unit_type->top_speed * PROFILE_SPEED_MODIFIER[scenario_profile];
    unit->top_speed = unit->base_top_speed;
    unit->acceleration = unit_type->acceleration;

    // Pose. Jitter can push the angle just outside [0, 2 pi), and one wrap brings it back.
    unit->position = position;
    unit->start_position = position;
    unit->parking_position = position;
    unit->angle = angle;
    if (unit->angle < 0)
        unit->angle += 2 * PI;
    if (unit->angle >= 2 * PI)
        unit->angle -= 2 * PI;
    unit->heading = v2(sinf(unit->angle), cosf(unit->angle));
    unit->previous_angle = unit->angle;
    unit->facing = direction;

    // The unit starts stopped, with its waypoint at its own position and no blocker.
    unit->waypoint = unit->position;
    unit->reach = STOP_REACH_METERS;
    unit->reach_last = STOP_REACH_METERS;
    unit->reach_mid = MID_REACH_METERS;
    unit->is_stopped = true;
    unit->blocker_index = NO_BLOCKER;
    unit->wait_seconds = WAIT_TIMER_AT_ORDER_SECONDS;
}


// `scenario_add_squad` adds a parked squad with a formation centered on `row_center` and facing
// `direction`. When jitter is on, it moves the whole squad first, then each unit a little.
void scenario_add_squad(const UnitType *unit_type, int member_count, int team, V2 row_center,
                        V2 direction, int formation_type) {
    Squad *squad = &sim_squads[sim_squad_count];
    memset(squad, 0, sizeof *squad);
    squad->unit_type = unit_type;
    squad->squad_index = sim_squad_count;
    squad->first_unit_index = sim_unit_count;
    squad->unit_count = member_count;
    squad->formation_type = formation_type;
    squad->last_facing = direction;
    gc_init_request(&squad->search);

    // A failed layout means a wrong scenario position, and the program stops. Otherwise, the
    // units would start at undefined parking positions.
    float parking_positions[2 * MAX_UNITS];
    bool is_laid_out = gc_lay_out_formation(
        row_center.x, row_center.y, direction.x, direction.y, member_count, unit_type->radius,
        unit_type->terrain_class, formation_type, parking_positions);
    if (!is_laid_out) {
        fprintf(stderr, "cannot lay out squad %d\n", sim_squad_count);
        exit(EXIT_FAILURE);
    }
    if (jitter_state)
        jitter_squad(unit_type, member_count, row_center, direction, formation_type,
                     parking_positions);

    // Each unit starts at its parking position, facing `direction`. A jittered unit position
    // is kept only if the spot is free; the angle jitter always applies.
    float direction_angle = atan2f(direction.x, direction.y);
    for (int parking_index = 0; parking_index < member_count; parking_index++) {
        V2 position = sim_get_pair_point(parking_positions, parking_index);
        float angle = direction_angle;
        if (jitter_state) {
            float offset_x = draw_jitter() * UNIT_JITTER_METERS;
            float offset_y = draw_jitter() * UNIT_JITTER_METERS;
            V2 moved = add(position, v2(offset_x, offset_y));
            if (scenario_is_free_spot(moved, unit_type->radius, unit_type->terrain_class))
                position = moved;
            angle += draw_jitter() * UNIT_JITTER_RADIANS;
        }
        add_unit(unit_type, team, position, angle, direction);
    }
    sim_squad_count++;
}


// `scenario_set_order` sets the first order of a squad, given on the first tick unless the
// scenario also sets a delay in `scenario_order_seconds`.
void scenario_set_order(int squad_index, V2 destination) {
    scenario_order_destinations[squad_index] = destination;
    scenario_has_order[squad_index] = true;
}


// `scenario_set_second_order` sets an order that replaces the current one at `seconds`.
void scenario_set_second_order(int squad_index, float seconds, V2 destination) {
    scenario_second_order_destinations[squad_index] = destination;
    scenario_second_order_seconds[squad_index] = seconds;
    scenario_has_second_order[squad_index] = true;
}


// `add_timed_order` adds an order given at `seconds`, for scenarios that need more than two
// orders per squad.
static void add_timed_order(int squad_index, float seconds, V2 destination) {
    // Orders beyond the list capacity are dropped without notice.
    if (scenario_timed_order_count == MAX_TIMED_ORDERS)
        return;
    scenario_timed_orders[scenario_timed_order_count] = (TimedOrder){
        .squad_index = squad_index,
        .seconds = seconds,
        .destination = destination,
        .is_given = false,
    };
    scenario_timed_order_count++;
}


// `get_direction_between` returns the unit vector from `from` toward `to`. The two points
// must differ.
static V2 get_direction_between(V2 from, V2 to) {
    V2 difference = sub(to, from);
    return mul(difference, 1 / len(difference));
}


// `get_default_member_count` returns the squad size of `faction_type`, cut to the `--members`
// limit when that limit is set and smaller.
static int get_default_member_count(const UnitType *faction_type) {
    int member_count = faction_type->units_per_squad;
    bool is_reduced =
        scenario_max_member_count > ALL_MEMBERS && scenario_max_member_count < member_count;
    if (is_reduced)
        member_count = scenario_max_member_count;
    return member_count;
}


// `add_default_squad` adds a squad of the Crayven type `unit_type`, after applying the
// faction, layout, and squad size chosen on the command line.
static void add_default_squad(const UnitType *unit_type, V2 row_center, V2 direction) {
    const UnitType *faction_type = unit_types_get_faction_type(unit_type, scenario_faction);
    int formation_type = LAYOUT_FORMATION_TYPE[scenario_layout];
    int member_count = get_default_member_count(faction_type);
    scenario_add_squad(faction_type, member_count, SCENARIO_TEAM, row_center, direction,
                       formation_type);
}


static float get_group_squad_width(const UnitType *unit_type, int member_count,
                                   int formation_type) {
    // WHY: as the squad width function of the game (0x4e7bb0): a square squad counts
    // (int)(sqrt(n) + 0.9) members across, every other layout n.
    int across_count = member_count;
    if (formation_type == SQUARE_FORMATION_TYPE)
        across_count = (int)(sqrt((double)member_count) + SQUAD_WIDTH_ROUNDING);
    return (float)across_count * unit_type->radius;
}


// `lay_out_group` computes the target positions of a player group order for `group_size` squads
// of `unit_types`, centered on `center` and facing `facing`. It writes x, y pairs to
// `group_positions` and exits the program when the layout fails.
static void lay_out_group(V2 center, V2 facing, const UnitType *const *unit_types, int group_size,
                          float *group_positions) {
    // `Ingameinterface::CalculateSquadFormationPoints` (0x4b1020) places the squads of a player
    // group order with formation layout type 5 (4 positions per row). It uses the widest squad
    // width as the radius and the smallest terrain class (docs/game/movement.md).
    int formation_type = LAYOUT_FORMATION_TYPE[scenario_layout];
    float max_width = 0;
    int terrain_class = 0;
    for (int group_index = 0; group_index < group_size; group_index++) {
        const UnitType *faction_type =
            unit_types_get_faction_type(unit_types[group_index], scenario_faction);
        int member_count = get_default_member_count(faction_type);
        float width = get_group_squad_width(faction_type, member_count, formation_type);
        max_width = fmaxf(max_width, width);
        bool is_narrower_class = faction_type->terrain_class < terrain_class;
        if (group_index == 0 || is_narrower_class)
            terrain_class = faction_type->terrain_class;
    }
    bool is_laid_out =
        gc_lay_out_formation(center.x, center.y, facing.x, facing.y, group_size, max_width,
                             terrain_class, GROUP_FORMATION_TYPE, group_positions);
    if (!is_laid_out) {
        fprintf(stderr, "cannot lay out the squad group\n");
        exit(EXIT_FAILURE);
    }
}


// `set_up_plateau_head_on` sets up a head-on scenario on the FZ7 plateau: a squad of
// `south_type` and a squad of `north_type` swap ends.
static void set_up_plateau_head_on(const UnitType *south_type, const UnitType *north_type) {
    V2 south = v2(3030, 2950);
    V2 north = v2(3100, 3480);
    add_default_squad(south_type, south, get_direction_between(south, north));
    add_default_squad(north_type, north, get_direction_between(north, south));
    scenario_set_order(0, north);
    scenario_set_order(1, south);
}


// `set_up_head_on_valleys` sets up the `headonvalleys` scenario: two squads swap ends through
// the MISSION10 valleys.
static void set_up_head_on_valleys(void) {
    V2 east = v2(2102, 816);
    V2 west = v2(1409, 839);
    add_default_squad(&MEDIUM_TANK, east, get_direction_between(east, west));
    add_default_squad(&MEDIUM_TANK, west, get_direction_between(west, east));
    scenario_set_order(0, west);
    scenario_set_order(1, east);
}


// `set_up_ridge` sets up the `ridge` scenario: a medium and a heavy squad drive side by side,
// the heavy squad `RIDGE_GAP_METERS` to the left of the medium one.
static void set_up_ridge(void) {
    V2 start = v2(2528, 4265);
    V2 end = v2(2923, 3745);
    V2 direction = get_direction_between(start, end);
    V2 left = v2(-direction.y, direction.x);        // `direction` turned 90 degrees to the left
    V2 left_offset = mul(left, RIDGE_GAP_METERS);
    add_default_squad(&MEDIUM_TANK, start, direction);
    add_default_squad(&HEAVY_TANK, add(start, left_offset), direction);
    scenario_set_order(0, end);
    scenario_set_order(1, add(end, left_offset));
}


// `set_up_corridor` sets up the `corridor` scenario: a medium, a light, and a heavy squad
// drive in a column and end side by side, the light squad on the left of the medium one.
static void set_up_corridor(void) {
    V2 start = v2(2407, 1450);
    V2 end = v2(1850, 1778);
    V2 direction = get_direction_between(start, end);
    V2 left = v2(-direction.y, direction.x);        // `direction` turned 90 degrees to the left
    V2 destination_offset = mul(left, SPREAD_DESTINATION_METERS);
    V2 light_start = sub(start, mul(direction, FOLLOW_GAP_METERS));
    V2 heavy_start = sub(start, mul(direction, 2 * FOLLOW_GAP_METERS));
    add_default_squad(&MEDIUM_TANK, start, direction);
    add_default_squad(&LIGHT_TANK, light_start, direction);
    add_default_squad(&HEAVY_TANK, heavy_start, direction);
    scenario_set_order(0, end);
    scenario_set_order(1, add(end, destination_offset));
    scenario_set_order(2, sub(end, destination_offset));
}


// `set_up_overtake` sets up the `overtake` scenario: a heavy, a medium, and a light squad drive
// east in a column, the slowest first. Each faster squad has its destination farther east on
// the same line, and must get past the slower squads ahead of it.
//
//   start                                    destinations
//   L <-45-> M <-45-> H  ------ 400 ------>  H <-60-> M <-60-> L    ----> east
//
static void set_up_overtake(void) {
    // Squad types by squad index, from the column head (east) back.
    static const UnitType *const overtake_types[OVERTAKE_SQUAD_COUNT] = {
        &HEAVY_TANK,
        &MEDIUM_TANK,
        &LIGHT_TANK,
    };

    // On FZ1, the line y = 2750 is open ground.
    V2 heavy_start = v2(2750, 2750);
    V2 heavy_end = add(heavy_start, mul(EAST, OVERTAKE_ADVANCE_METERS));
    for (int squad_index = 0; squad_index < OVERTAKE_SQUAD_COUNT; squad_index++) {
        V2 start = sub(heavy_start, mul(EAST, (float)squad_index * OVERTAKE_GAP_METERS));
        V2 end = add(heavy_end, mul(EAST, (float)squad_index * OVERTAKE_END_GAP_METERS));
        add_default_squad(overtake_types[squad_index], start, EAST);
        scenario_set_order(squad_index, end);
    }
}


// `set_up_group_move` places `GROUP_MOVE_SQUAD_COUNT` squads of `unit_types` in the group layout
// around `start_center`, facing east. Each squad gets an order to its place in the same layout
// `end_offset` away, facing the travel direction.
static void set_up_group_move(const UnitType *const *unit_types, V2 start_center, V2 end_offset) {
    V2 end_center = add(start_center, end_offset);
    V2 end_facing = get_direction_between(start_center, end_center);
    float start_positions[2 * GROUP_MOVE_SQUAD_COUNT];
    float end_positions[2 * GROUP_MOVE_SQUAD_COUNT];
    lay_out_group(start_center, EAST, unit_types, GROUP_MOVE_SQUAD_COUNT, start_positions);
    lay_out_group(end_center, end_facing, unit_types, GROUP_MOVE_SQUAD_COUNT, end_positions);
    for (int squad_index = 0; squad_index < GROUP_MOVE_SQUAD_COUNT; squad_index++) {
        V2 start = sim_get_pair_point(start_positions, squad_index);
        V2 end = sim_get_pair_point(end_positions, squad_index);
        add_default_squad(unit_types[squad_index], start, EAST);
        scenario_set_order(squad_index, end);
    }
}


// `set_up_light_group_move` runs `set_up_group_move()` with four light tank squads.
static void set_up_light_group_move(V2 start_center, V2 end_offset) {
    static const UnitType *const light_types[GROUP_MOVE_SQUAD_COUNT] = {
        &LIGHT_TANK,
        &LIGHT_TANK,
        &LIGHT_TANK,
        &LIGHT_TANK,
    };
    set_up_group_move(light_types, start_center, end_offset);
}


// `set_up_mixed_group` sets up the `mixedgroup` and `mixedgroupdiagonal` scenarios: eight squads
// of mixed types stand in the group layout of the game, facing east, and one group order sends
// them `end_offset` away, to the same layout facing their travel direction.
static void set_up_mixed_group(V2 end_offset) {
    // Squad types in the order of the start layout: the front row, then the back row, each from
    // south to north.
    static const UnitType *const mixed_types[MIXED_GROUP_SQUAD_COUNT] = {
        &COMMAND_APC,       &MEDIUM_TANK, &LIGHT_TANK,  &SCOUT_VEHICLE,
        &ARTILLERY_VEHICLE, &JAEGER,      &MEDIUM_TANK, &ARTILLERY_VEHICLE,
    };

    // On FZ1, the 120 m wide bands from (2800, 2600) to 400 m east, and to 400 m east and 400 m
    // north, are free terrain (checked on the map file).
    V2 start_center = v2(2800, 2600);
    V2 end_center = add(start_center, end_offset);
    V2 end_facing = get_direction_between(start_center, end_center);
    float start_positions[2 * MIXED_GROUP_SQUAD_COUNT];
    float end_positions[2 * MIXED_GROUP_SQUAD_COUNT];
    lay_out_group(start_center, EAST, mixed_types, MIXED_GROUP_SQUAD_COUNT, start_positions);
    lay_out_group(end_center, end_facing, mixed_types, MIXED_GROUP_SQUAD_COUNT, end_positions);
    for (int squad_index = 0; squad_index < MIXED_GROUP_SQUAD_COUNT; squad_index++) {
        V2 start = sim_get_pair_point(start_positions, squad_index);
        add_default_squad(mixed_types[squad_index], start, EAST);
    }

    // As in the group order matching of the mod (`groups_note_group_positions` in group_order.c),
    // each squad gets the target position that matches the place of its first member in the
    // group.
    GroupPlace squad_places[MIXED_GROUP_SQUAD_COUNT];
    GroupPlace position_places[MIXED_GROUP_SQUAD_COUNT];
    for (int squad_index = 0; squad_index < MIXED_GROUP_SQUAD_COUNT; squad_index++) {
        V2 first_position = sim_units[sim_squads[squad_index].first_unit_index].position;
        V2 end_position = sim_get_pair_point(end_positions, squad_index);
        squad_places[squad_index] =
            groups_measure_place(first_position, end_center, end_facing, squad_index);
        position_places[squad_index] =
            groups_measure_place(end_position, end_center, end_facing, squad_index);
    }
    int position_indexes[MIXED_GROUP_SQUAD_COUNT];
    groups_match_places(squad_places, position_places, MIXED_GROUP_SQUAD_COUNT, position_indexes);
    for (int squad_index = 0; squad_index < MIXED_GROUP_SQUAD_COUNT; squad_index++) {
        V2 end = sim_get_pair_point(end_positions, position_indexes[squad_index]);
        scenario_set_order(squad_index, end);
    }
}


// `set_up_heavies` sets up the `heavies` scenario: two heavy squads swap ends on the FZ7
// plateau, and a third crosses both routes.
static void set_up_heavies(void) {
    V2 south = v2(3030, 2950);
    V2 north = v2(3100, 3480);
    V2 cross_start = v2(3130, 2980);
    V2 cross_end = v2(3040, 3440);
    add_default_squad(&HEAVY_TANK, south, get_direction_between(south, north));
    add_default_squad(&HEAVY_TANK, north, get_direction_between(north, south));
    add_default_squad(&HEAVY_TANK, cross_start, get_direction_between(cross_start, cross_end));
    scenario_set_order(0, north);
    scenario_set_order(1, south);
    scenario_set_order(2, cross_end);
}


// `set_up_winding` sets up the `winding` scenario: three tank squads drive in a column, the
// fastest first, and a marine squad drives elsewhere on the map.
static void set_up_winding(void) {
    static const UnitType *const tank_types[WINDING_TANK_SQUAD_COUNT] = {
        &LIGHT_TANK,
        &MEDIUM_TANK,
        &HEAVY_TANK,
    };

    // The column starts along the first route segment, ahead of `rear_start`, and ends along
    // the last segment, behind `front_end`. Each slower squad stands one gap farther back.
    V2 rear_start = v2(2574, 5566);
    V2 first_segment = v2(0.25f, -0.97f);        // direction of the first route segment
    V2 front_end = v2(2237, 5087);
    V2 back_from_end = v2(0.62f, -0.79f);        // direction back along the last segment
    for (int squad_index = 0; squad_index < WINDING_TANK_SQUAD_COUNT; squad_index++) {
        int slower_count = WINDING_TANK_SQUAD_COUNT - 1 - squad_index;
        V2 start = add(rear_start, mul(first_segment, (float)slower_count * WINDING_GAP_METERS));
        V2 end = add(front_end, mul(back_from_end, (float)squad_index * WINDING_GAP_METERS));
        add_default_squad(tank_types[squad_index], start, get_direction_between(start, end));
        scenario_set_order(squad_index, end);
    }

    V2 marine_start = v2(1872, 5697);
    V2 marine_end = v2(2413, 5565);
    add_default_squad(&MARINE, marine_start, get_direction_between(marine_start, marine_end));
    scenario_set_order(WINDING_TANK_SQUAD_COUNT, marine_end);
}


// `set_up_six_squads` sets up the `sixsquads` scenario. The squads stand in a north-south row
// facing east, and end in an east-west row facing south, `SIX_SQUADS_ADVANCE_METERS` ahead
// (map view, north up):
//
//   start row      end row
//     5 ->
//     4 ->           0  1  2  3  4  5
//     3 ->           v  v  v  v  v  v
//     2 ->
//     1 ->
//     0 ->
//
static void set_up_six_squads(void) {
    static const UnitType *const six_squads_types[SIX_SQUADS_COUNT] = {
        &LIGHT_TANK, &MEDIUM_TANK, &HEAVY_TANK, &LIGHT_TANK, &MEDIUM_TANK, &HEAVY_TANK,
    };
    V2 center = v2(2850, 2700);
    V2 forward = EAST;
    V2 right = get_right(forward);
    V2 end_center = add(center, mul(forward, SIX_SQUADS_ADVANCE_METERS));
    float middle_index = (SIX_SQUADS_COUNT - 1) / 2.0f;
    for (int squad_index = 0; squad_index < SIX_SQUADS_COUNT; squad_index++) {
        float offset = (middle_index - (float)squad_index) * SIX_SQUADS_GAP_METERS;
        V2 start = add(center, mul(right, offset));
        V2 end = sub(end_center, mul(forward, offset));
        add_default_squad(six_squads_types[squad_index], start, forward);
        scenario_set_order(squad_index, end);
        scenario_order_facings[squad_index] = right;
    }
}


// `set_up_single_units` sets up the `singleunits` scenario: a medium squad drives north, and
// four command APCs, each a squad of one unit, meet it, cross it, follow it, or drive alone.
static void set_up_single_units(void) {
    V2 medium_start = v2(3030, 2950);
    V2 medium_end = v2(3100, 3480);
    V2 medium_direction = get_direction_between(medium_start, medium_end);
    add_default_squad(&MEDIUM_TANK, medium_start, medium_direction);
    scenario_set_order(0, medium_end);

    // The first APC starts at the medium squad's destination and drives to its start.
    V2 opposite_direction = mul(medium_direction, -1);
    V2 cross_start = v2(3210, 3100);
    V2 cross_end = v2(2960, 3100);
    V2 follow_start = v2(3024, 2900);
    V2 follow_end = v2(3060, 3485);
    add_default_squad(&COMMAND_APC, medium_end, opposite_direction);
    add_default_squad(&COMMAND_APC, cross_start, get_direction_between(cross_start, cross_end));
    add_default_squad(&COMMAND_APC, follow_start, medium_direction);
    scenario_set_order(1, medium_start);
    scenario_set_order(2, cross_end);
    scenario_set_order(3, follow_end);

    // The lone APC starts facing east, away from its destination.
    V2 lone_start = v2(3300, 2715);
    V2 lone_end = v2(2850, 2715);
    add_default_squad(&COMMAND_APC, lone_start, EAST);
    scenario_set_order(4, lone_end);
}


// `set_up_reverse` sets up the `reverse` scenario: four squads facing east get backward move
// orders. Squad 3, the light squad, gets a destination ahead of it.
static void set_up_reverse(void) {
    add_default_squad(&MEDIUM_TANK, v2(3100, 2700), EAST);
    add_default_squad(&HEAVY_TANK, v2(3100, 2560), EAST);
    add_default_squad(&MARINE, v2(3100, 2830), EAST);
    add_default_squad(&LIGHT_TANK, v2(3100, 2960), EAST);
    scenario_set_order(0, v2(2900, 2700));
    scenario_set_order(1, v2(2960, 2440));
    scenario_set_order(2, v2(2950, 2830));
    scenario_set_order(3, v2(3300, 2960));
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++)
        sim_squads[squad_index].is_reverse_order = true;
}


// `set_up_close_quarters` sets up the `closequarters` scenario: four squads meet at one point
// from four sides, and at `CLOSE_RETURN_SECONDS` each drives back to its start.
static void set_up_close_quarters(void) {
    // Each start lies about 7.5 s from the meeting point at the squad's top speed, and all
    // four squads arrive there together. The marine and light tank routes pass 3 to 4 m beside
    // the point. TODO: confirm why.
    V2 meeting_point = v2(3100, 2700);
    V2 west_marines = add(meeting_point, v2(-60, -3));
    V2 east_marines = add(meeting_point, v2(60, 3));
    V2 south_medium = add(meeting_point, v2(0, -150));
    V2 north_light = add(meeting_point, v2(4, 200));
    V2 starts[] = {west_marines, east_marines, south_medium, north_light};
    V2 ends[] = {
        add(meeting_point, v2(60, -3)),
        add(meeting_point, v2(-60, 3)),
        add(meeting_point, v2(0, 150)),
        add(meeting_point, v2(4, -200)),
    };
    add_default_squad(&MARINE, starts[0], EAST);
    add_default_squad(&MARINE, starts[1], mul(EAST, -1));
    add_default_squad(&MEDIUM_TANK, starts[2], NORTH);
    add_default_squad(&LIGHT_TANK, starts[3], mul(NORTH, -1));
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        scenario_set_order(squad_index, ends[squad_index]);
        scenario_set_second_order(squad_index, CLOSE_RETURN_SECONDS, starts[squad_index]);
    }
}


// `set_boarding` makes every unit of a squad target the first unit of the carrier squad. The
// units then follow that carrier to board it.
static void set_boarding(int squad_index, int carrier_squad_index) {
    int carrier_index = sim_squads[carrier_squad_index].first_unit_index;
    const Squad *squad = &sim_squads[squad_index];
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++)
        sim_units[unit_index].target_unit_index = carrier_index;
}


// `set_up_boarding` sets up the `boarding` scenario: two marine squads board an APC behind
// them, and the APC gets a delayed order to a point past them.
static void set_up_boarding(void) {
    V2 marine_center = v2(3100, 2700);
    V2 north_offset = mul(NORTH, BOARDING_SQUAD_GAP_METERS / 2);
    V2 apc_start = sub(marine_center, mul(EAST, BOARDING_APC_BEHIND_METERS));
    V2 apc_end = add(marine_center, mul(EAST, BOARDING_APC_PAST_METERS));
    add_default_squad(&MARINE, add(marine_center, north_offset), EAST);
    add_default_squad(&MARINE, sub(marine_center, north_offset), EAST);
    add_default_squad(&COMMAND_APC, apc_start, EAST);
    scenario_set_order(2, apc_end);
    scenario_order_seconds[2] = BOARDING_APC_ORDER_SECONDS;
    set_boarding(0, 2);
    set_boarding(1, 2);
    if (switches_is_formation_boarding_on && sim_is_formation_mode()) {
        scenario_set_order(0, apc_start);
        scenario_set_order(1, apc_start);
    }
}

// `set_up_infantry_orders` sets up the `marineorders` and `bigsquads` scenarios: two squads of
// `infantry_type`, `squad_gap_meters` apart, next to a parked light-tank squad get
// `INFANTRY_ORDERS_COUNT` orders, `INFANTRY_ORDERS_PERIOD_SECONDS` apart, that lead past the
// tanks.
static void set_up_infantry_orders(const UnitType *infantry_type, float squad_gap_meters) {
    // Order points relative to the center between the two infantry squads.
    static const V2 order_offsets[INFANTRY_ORDERS_COUNT] = {
        {.x = 70, .y = 0},   {.x = 40, .y = 45}, {.x = -10, .y = 30},
        {.x = 20, .y = -15}, {.x = 60, .y = 40},
    };
    V2 infantry_center = v2(3100, 2700);
    V2 tank_center = add(infantry_center, v2(30, 20));
    V2 north_offset = mul(NORTH, squad_gap_meters / 2);
    add_default_squad(infantry_type, add(infantry_center, north_offset), EAST);
    add_default_squad(infantry_type, sub(infantry_center, north_offset), EAST);
    add_default_squad(&LIGHT_TANK, tank_center, EAST);

    // The two squads keep their north-south gap at each order point. The first orders start
    // the run; the others go to the timed order list.
    for (int order_index = 0; order_index < INFANTRY_ORDERS_COUNT; order_index++) {
        V2 order_point = add(infantry_center, order_offsets[order_index]);
        V2 north_point = add(order_point, north_offset);
        V2 south_point = sub(order_point, north_offset);
        float seconds = (float)order_index * INFANTRY_ORDERS_PERIOD_SECONDS;
        if (order_index == 0) {
            scenario_set_order(0, north_point);
            scenario_set_order(1, south_point);
            continue;
        }
        add_timed_order(0, seconds, north_point);
        add_timed_order(1, seconds, south_point);
    }
}


// `get_stress_place` returns a place of the stress grid centered on `grid_center`. Places
// are numbered row by row, from the south-west corner: `place_index` = row * columns + column.
static V2 get_stress_place(V2 grid_center, int place_index) {
    float middle_column = (STRESS_COLUMN_COUNT - 1) / 2.0f;
    float middle_row = (STRESS_ROW_COUNT - 1) / 2.0f;
    int column_index = place_index % STRESS_COLUMN_COUNT;
    int row_index = place_index / STRESS_COLUMN_COUNT;
    float east_offset = ((float)column_index - middle_column) * STRESS_GAP_METERS;
    float north_offset = ((float)row_index - middle_row) * STRESS_GAP_METERS;
    return add(grid_center, v2(east_offset, north_offset));
}


// `set_up_stress` sets up the `stress` scenario: a grid of squads gets three waves of orders,
// to a grid farther east, to the mirrored places of that grid, and back to the start.
static void set_up_stress(void) {
    static const UnitType *const stress_types[STRESS_TYPE_COUNT] = {
        &LIGHT_TANK,
        &MEDIUM_TANK,
        &HEAVY_TANK,
        &MARINE,
    };

    // The unit types repeat along the grid places.
    V2 start_center = v2(2900, 2700);
    V2 east_center = add(start_center, mul(EAST, STRESS_ADVANCE_METERS));
    int stress_squad_count = STRESS_COLUMN_COUNT * STRESS_ROW_COUNT;
    for (int squad_index = 0; squad_index < stress_squad_count; squad_index++) {
        const UnitType *unit_type = stress_types[squad_index % STRESS_TYPE_COUNT];
        add_default_squad(unit_type, get_stress_place(start_center, squad_index), EAST);
    }

    // Within each wave, squad orders are `STRESS_ORDER_GAP_SECONDS` apart. The mirrored place
    // is the place on the opposite side of the grid center.
    int last_index = stress_squad_count - 1;
    for (int squad_index = 0; squad_index < stress_squad_count; squad_index++) {
        float delay_seconds = (float)squad_index * STRESS_ORDER_GAP_SECONDS;
        scenario_set_order(squad_index, get_stress_place(east_center, squad_index));
        scenario_order_seconds[squad_index] = delay_seconds;
        V2 mirrored_place = get_stress_place(east_center, last_index - squad_index);
        add_timed_order(squad_index, STRESS_WAVE_SECONDS + delay_seconds, mirrored_place);
        V2 start_place = get_stress_place(start_center, squad_index);
        add_timed_order(squad_index, 2 * STRESS_WAVE_SECONDS + delay_seconds, start_place);
    }
}


// `scenario_clear` removes all units, squads, and scenario orders. Destinations are left as
// they are, since they are only read for orders that are set again.
void scenario_clear(void) {
    sim_unit_count = 0;
    sim_squad_count = 0;
    memset(scenario_has_order, 0, sizeof scenario_has_order);
    memset(scenario_order_seconds, 0, sizeof scenario_order_seconds);
    memset(scenario_has_second_order, 0, sizeof scenario_has_second_order);
    scenario_timed_order_count = 0;
    memset(scenario_order_facings, 0, sizeof scenario_order_facings);
}


// `scenario_set_up` loads the map of a scenario, then places its squads and sets their
// orders. A nonzero `seed` turns on start jitter, with a different random sequence for each
// scenario.
void scenario_set_up(int scenario_index, unsigned seed) {
    unsigned scenario_key = SCENARIO_JITTER_KEY[scenario_index];
    unsigned scenario_hash = scenario_key * SCENARIO_HASH_MULTIPLIER + 1;
    jitter_state = 0;
    if (seed)
        jitter_state = (seed * SEED_HASH_MULTIPLIER) ^ scenario_hash;

    scenario_clear();
    if (SCENARIO_MAP[scenario_index])
        maps_load_map(SCENARIO_MAP[scenario_index]);

    // Squads are numbered in the order each setup adds them; orders refer to these numbers.
    switch (scenario_index) {
    case SCENARIO_HEADON:
        set_up_plateau_head_on(&LIGHT_TANK, &MEDIUM_TANK);
        break;
    case SCENARIO_HEADON_VALLEYS:
        set_up_head_on_valleys();
        break;
    case SCENARIO_RIDGE:
        set_up_ridge();
        break;
    case SCENARIO_CORRIDOR:
        set_up_corridor();
        break;
    case SCENARIO_HEAVIES:
        set_up_heavies();
        break;
    case SCENARIO_WINDING:
        set_up_winding();
        break;
    case SCENARIO_SIX_SQUADS:
        set_up_six_squads();
        break;
    case SCENARIO_SINGLE_UNITS:
        set_up_single_units();
        break;
    case SCENARIO_CLOSE_QUARTERS:
        set_up_close_quarters();
        break;
    case SCENARIO_BOARDING:
        set_up_boarding();
        break;
    case SCENARIO_MARINE_ORDERS:
        set_up_infantry_orders(&MARINE, MARINE_ORDERS_SQUAD_GAP_METERS);
        break;
    case SCENARIO_BIG_SQUADS:
        set_up_infantry_orders(&FAITHFUL, BIG_SQUADS_SQUAD_GAP_METERS);
        break;
    case SCENARIO_OVERTAKE:
        set_up_overtake();
        break;
    case SCENARIO_LIGHT_DIAGONAL: {
        // On FZ1, a 140 m wide band along the diagonal from (2800, 2600) is free terrain
        // (checked on the map file). From (2800, 2700), the target row would lie on blocking
        // terrain.
        V2 east_offset = mul(EAST, GROUP_MOVE_ADVANCE_METERS);
        V2 north_offset = mul(NORTH, DIAGONAL_NORTH_METERS);
        set_up_light_group_move(v2(2800, 2600), add(east_offset, north_offset));
        break;
    }
    case SCENARIO_MIXED_GROUP:
        set_up_mixed_group(mul(EAST, GROUP_MOVE_ADVANCE_METERS));
        break;
    case SCENARIO_MIXED_GROUP_DIAGONAL: {
        V2 east_offset = mul(EAST, GROUP_MOVE_ADVANCE_METERS);
        V2 north_offset = mul(NORTH, DIAGONAL_NORTH_METERS);
        set_up_mixed_group(add(east_offset, north_offset));
        break;
    }
    case SCENARIO_STRESS:
        set_up_stress();
        break;
    case SCENARIO_REVERSE:
        set_up_reverse();
        break;
    case SCENARIO_TRAINING:
        training_set_up_orders(seed);
        break;
    default:
        break;
    }
}


// `is_squad_boosted` tells whether a squad's speed boost is active now. Each squad's boost
// starts `scenario_boost_stagger_seconds` after the previous squad's. Without `--boostcycle`, the
// boost lasts `BOOSTER_SECONDS`; with it, the boost turns on and off every
// `scenario_boost_cycle_seconds`.
static bool is_squad_boosted(int squad_index) {
    if (scenario_boost_start_seconds == NO_BOOST)
        return false;
    float squad_start_seconds =
        scenario_boost_start_seconds + (float)squad_index * scenario_boost_stagger_seconds;
    float seconds_since_start = sim_now_seconds - squad_start_seconds;
    if (seconds_since_start < 0)
        return false;
    if (scenario_boost_cycle_seconds == NO_BOOST_CYCLE)
        return seconds_since_start < BOOSTER_SECONDS;
    return fmodf(seconds_since_start, 2 * scenario_boost_cycle_seconds) <
           scenario_boost_cycle_seconds;
}


// `scenario_update_speed_effects` recomputes the top speed and acceleration of every unit for
// this tick, starting from the base values. The boost applies first, then the reverse speed
// limit.
void scenario_update_speed_effects(void) {
    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++) {
        Unit *unit = &sim_units[unit_index];
        unit->top_speed = unit->base_top_speed;
        unit->acceleration = unit->unit_type->acceleration;
        if (is_squad_boosted(unit->squad_index)) {
            unit->top_speed *= BOOSTER_FACTOR;
            unit->acceleration *= BOOSTER_FACTOR;
        }
        sim_limit_reverse_speed(unit);
    }
}
