// Only the simulator uses these declarations: map tools, unit types and profiles, scenarios,
// rollout recording, the result table, the replay trace, and the clock. They are kept out of
// sim.h, because the game mod also compiles sim.h.
#ifndef SIMULATOR_H
#define SIMULATOR_H

#include "sim.h"

// `find_spots` loads the map `searched_map_name` and tries `try_count` random medium tank
// routes on it. For each route with a path, it prints the route ends, the ratio of path length
// to straight distance, the turn count, and the narrowest passage.
void find_spots(const char *searched_map_name, int try_count);

// `find_search_test_route` searches a path for `unit_type` from `start` to `end` with the game
// search, backward only when the forward search fails. It stores the path in `sim_path_points`
// and returns its point count, or 0 when no path is found.
int find_search_test_route(V2 start, V2 end, const UnitType *unit_type);

// `search_check_path` loads the map `map_name_to_check` and compares `search_count` random
// searches of the game code with its C copy. It prints the totals and the number of
// differences. The totals are not reset; a second call would add to those of the first.
void search_check_path(const char *map_name_to_check, int search_count);

// Unit profiles (`--profile`), the armor profiles of the game. `PROFILE_SPEED_MODIFIER` holds
// the factor that each profile applies to the top speed of a unit when the unit spawns.
enum { PROFILE_BALANCED, PROFILE_DEFENSIVE, PROFILE_OFFENSIVE, PROFILE_SPEED, PROFILE_COUNT };

// Names that `--faction` and `--profile` accept, indexed by the faction values of sim.h and
// by the profile values.
extern const char *FACTION_NAME[FACTION_COUNT];
extern const char *PROFILE_NAME[PROFILE_COUNT];
extern const float PROFILE_SPEED_MODIFIER[PROFILE_COUNT];

// Unit types that the scenarios use: Crayven types, and the Order type `FAITHFUL`. No Crayven
// type has the same squad size as `FAITHFUL`. The other types of the other factions are reached
// through `unit_types_get_faction_type`.
extern const UnitType MEDIUM_TANK;
extern const UnitType LIGHT_TANK;
extern const UnitType HEAVY_TANK;
extern const UnitType MARINE;
extern const UnitType COMMAND_APC;
extern const UnitType SCOUT_VEHICLE;
extern const UnitType ARTILLERY_VEHICLE;
extern const UnitType JAEGER;
extern const UnitType FAITHFUL;

// `unit_types_get_faction_type` returns the unit type of `faction` that has the same role as the
// Crayven type `unit_type`. A type that is not a Crayven type is returned unchanged.
const UnitType *unit_types_get_faction_type(const UnitType *unit_type, int faction);

// Number of scenarios, and number of those that run when no scenario is named.
#define SCENARIO_COUNT 19
#define RUN_ORDER_COUNT 15

// Formation layouts of the scenario squads (`--layout`).
enum { LAYOUT_SQUARE, LAYOUT_LINE, LAYOUT_COUNT };

// Speed boost of the scenarios (`--boost`, `--boostcycle`, `--booststagger`). `NO_BOOST` as
// the start time turns the boost off, and `NO_BOOST_CYCLE` as the cycle length gives one
// boost of fixed length instead of a cycle of boosts and pauses.
#define NO_BOOST (-1e9f)
#define NO_BOOST_CYCLE 0.0f

// Command-line variants that apply to all scenarios.
extern const char *LAYOUT_NAME[LAYOUT_COUNT];        // names that `--layout` accepts
extern int scenario_faction;                         // `--faction` value
extern int scenario_max_member_count;                // `--members` limit, or 0 for full squads
extern int scenario_layout;                          // `--layout` value
extern int scenario_profile;                         // `--profile` value
extern float scenario_boost_start_seconds;           // start of the first squad boost
extern float scenario_boost_cycle_seconds;           // length of each boost and of each pause
extern float scenario_boost_stagger_seconds;         // delay of each squad boost after the boost
                                                     // of the squad with the next lower index

// `scenario_update_speed_effects` sets the top speed and acceleration of each unit for this tick,
// from the base values, the boosts, and the reverse speed limit.
void scenario_update_speed_effects(void);

// Scenario names on the command line and in the results, the description of each scenario
// in the trace, and the scenarios that run when none is named, in their order.
extern const char *SCENARIO_NAME[SCENARIO_COUNT];
extern const char *SCENARIO_DESCRIPTION[SCENARIO_COUNT];
extern const int SCENARIO_RUN_ORDER[RUN_ORDER_COUNT];

// Orders of the scenario, per squad. An order with `scenario_order_seconds` above 0 comes at
// that time, and the others at the start. A zero `scenario_order_facings` entry leaves the
// facing to the move order. The second order comes at `scenario_second_order_seconds`.
extern V2 scenario_order_destinations[MAX_SQUADS];
extern V2 scenario_order_facings[MAX_SQUADS];
extern bool scenario_has_order[MAX_SQUADS];
extern float scenario_order_seconds[MAX_SQUADS];
extern V2 scenario_second_order_destinations[MAX_SQUADS];
extern float scenario_second_order_seconds[MAX_SQUADS];
extern bool scenario_has_second_order[MAX_SQUADS];

// Further order of a scenario, for scenarios that give a squad more than two orders.
typedef struct {
    int squad_index;
    float seconds;        // run time when the order is given
    V2 destination;
    bool is_given;
} TimedOrder;

// Timed order list. Orders beyond `MAX_TIMED_ORDERS` are dropped without notice.
#define MAX_TIMED_ORDERS 128
extern TimedOrder scenario_timed_orders[MAX_TIMED_ORDERS];
extern int scenario_timed_order_count;

// `scenario_set_up` loads the map of a scenario and places its squads and orders. A nonzero
// `seed` moves the squads and units by small random amounts, with a different random sequence
// for each scenario; seed 0 places them exactly.
void scenario_set_up(int scenario_index, unsigned seed);

// Team of the scenario squads, and the game formation types of the square and line layouts.
#define SCENARIO_TEAM 1
#define SQUARE_FORMATION_TYPE 1
#define LINE_FORMATION_TYPE 0

// `scenario_add_squad` adds a parked squad of `member_count` units, laid out by the game layout
// for `formation_type`, centered on `row_center` and facing `direction`. It exits the program
// when the layout fails.
void scenario_add_squad(const UnitType *unit_type, int member_count, int team, V2 row_center,
                        V2 direction, int formation_type);
// `scenario_is_free_spot` tells whether a unit of `radius` and `terrain_class` can start at
// `point`: the map cell must be passable for the class, and the unit must keep a small gap from
// all units placed so far.
bool scenario_is_free_spot(V2 point, float radius, int terrain_class);
// `scenario_set_order` sets the first order of a squad, given on the first tick unless the
// scenario also sets a delay in `scenario_order_seconds`.
void scenario_set_order(int squad_index, V2 destination);
// `scenario_set_second_order` sets an order that replaces the current one at `seconds`.
void scenario_set_second_order(int squad_index, float seconds, V2 destination);
// `scenario_clear` removes all units, squads, and scenario orders.
void scenario_clear(void);

// `training_set_up_orders` places random squads and orders for the neural network training
// run of `seed`. It draws the run again, up to a limit, until at least one squad has an order.
void training_set_up_orders(unsigned seed);

// Rollout file (`--rollout`) for training the neural network. For each unit that the network
// drives, it holds one record per network decision, with the network inputs and outputs, the
// decision of the hand-made driving as labels, and the reward since the decision before it.
// `rollout_open_file` creates the file and returns false when it cannot.
// `rollout_record_tick` and `rollout_end_run` write nothing while no file is open.
bool rollout_open_file(const char *path);
void rollout_close_file(void);
void rollout_begin_run(int run_index);
void rollout_record_tick(void);
void rollout_end_run(void);

// `metrics_measure` updates the measurements of all units and squads after a tick, for the
// result table.
void metrics_measure(void);

// `metrics_print_result_header` prints the column names of the result table.
void metrics_print_result_header(void);

extern FILE *sim_trace_file;        // file of the replay trace, or NULL for none

// Replay trace and result table. `metrics_begin_trace_run` starts the trace object of a run, and
// `metrics_write_trace_frame` adds the unit positions of one frame. `metrics_report_squad` prints
// the result row of a squad and, while `sim_trace_file` is open, adds the squad to the trace; a
// squad without an order gets no result row. After the last frame, `metrics_write_trace_grid`
// adds the terrain cells of the box that holds all unit positions of the run, with a margin. The
// caller writes the JSON brackets between these parts (`run_scenario()` in sim.c).
void metrics_begin_trace_run(int scenario_index);
void metrics_write_trace_frame(bool is_first);
void metrics_report_squad(int scenario_index, int squad_index);
void metrics_write_trace_grid(void);

#endif
