// sim.c is the entry point of the simulator. It parses the command line, then runs each chosen
// scenario once per chosen avoidance mode. Each run ticks the simulated game until all squads
// have been idle for a few seconds, then prints the results and the compute time per tick. With
// `--trace`, it also writes the runs as one JSON file:
//
//   {"dt": tick, "frame_dt": frame interval, "runs": [
//       {...run header..., frames..., "squads": [...], grid}, ...]}
//
// The run header, frames, squad results, and grid are written by `metrics_begin_trace_run()`,
// `metrics_write_trace_frame()`, `metrics_report_squad()`, and `metrics_write_trace_grid()`.

#include <stdlib.h>
#include <string.h>

#include "sim.h"
#include "simulator.h"
#include "formation.h"
#include "neural.h"
#include "distance_field.h"

#define DEFAULT_MAX_RUN_SECONDS 240.0f            // ends runs that never settle; `--maxseconds`
#define NEURAL_SEED_MULTIPLIER 2654435761u        // Knuth's hash factor, near 2^32 / golden ratio
#define SETTLE_SECONDS 3.0f                       // ticking time after all squads go idle
#define TRACE_FRAME_SECONDS 0.12f                 // simulated time between trace frames
#define ALL_SCENARIOS (-1)                        // no scenario named on the command line
#define MICROSECONDS_PER_SECOND 1e6
#define TARGET_TICK_SECONDS 0.001        // compute time budget per tick (one game frame)

// Simulated time per tick. It defaults to the game's frame length and can be changed with
// `--tick`.
float sim_tick_seconds = GAME_FRAME_SECONDS;
Unit sim_units[MAX_UNITS];
Squad sim_squads[MAX_SQUADS];
int sim_unit_count;
int sim_squad_count;
float sim_now_seconds;

// Points that path searches return, stored as x, y pairs.
float sim_path_points[2 * MAX_WAYPOINTS];
FILE *sim_trace_file;
int sim_avoid_mode;

// Avoidance mode names that `--avoid` accepts and the result lines show.
const char *MODE_NAME[] = {
    [AVOID_ORIGINAL] = "original",
    [AVOID_FORM] = "form",
    [AVOID_COORD] = "coord",
};

// Jitter seed from `--seed`; 0 places all units exactly as the scenario defines them.
static unsigned seed;
static float max_run_seconds = DEFAULT_MAX_RUN_SECONDS;

// Number of runs started so far, used as the run index in the rollout file.
static int started_run_count;

// Options that select what `main` runs. `--find` and `--searchcheck` replace the scenario runs
// with a map tool: the map name and the try or search count come from the two values after the
// option.
typedef struct {
    const char *exe_path;
    int only_scenario_index;
    int first_mode;
    int last_mode;
    const char *find_map_name;
    int find_try_count;
    const char *check_map_name;
    int check_search_count;
} CommandLine;

// Compute times of one run. Order ticks give the first orders or run route searches. They only
// count toward their own maximum; the mean and maximum for moving ticks leave them out.
// `slow_tick_count` counts ticks of both kinds that exceed `TARGET_TICK_SECONDS`.
typedef struct {
    double move_sum_seconds;
    double move_max_seconds;
    int move_tick_count;
    double order_max_seconds;
    int slow_tick_count;
} TickTimes;


// `is_any_squad_busy` tells whether any squad is moving or searching for a route.
static bool is_any_squad_busy(void) {
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        if (sim_is_squad_busy(&sim_squads[squad_index]))
            return true;
    }
    return false;
}


// `is_any_unit_chasing` tells whether any unit is still following a target unit, for example
// marines that board an APC.
static bool is_any_unit_chasing(void) {
    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++) {
        if (boarding_is_chasing(&sim_units[unit_index]))
            return true;
    }
    return false;
}


// `is_any_squad_searching` tells whether any squad is waiting for its route search to finish.
static bool is_any_squad_searching(void) {
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        if (sim_squads[squad_index].state == SQUAD_SEARCHING)
            return true;
    }
    return false;
}


// `add_tick_time` adds the compute time of one tick to the order or moving tick statistics.
static void add_tick_time(TickTimes *times, double compute_seconds, bool is_order_tick) {
    if (compute_seconds > TARGET_TICK_SECONDS)
        times->slow_tick_count++;
    if (is_order_tick) {
        times->order_max_seconds = fmax(times->order_max_seconds, compute_seconds);
        return;
    }
    times->move_sum_seconds += compute_seconds;
    times->move_max_seconds = fmax(times->move_max_seconds, compute_seconds);
    times->move_tick_count++;
}


// `get_trace_frame_ticks` returns the number of ticks between two trace frames, at least 1.
// Counting in ticks keeps the frame interval near `TRACE_FRAME_SECONDS` when `--tick` changes
// the tick length.
static int get_trace_frame_ticks(void) {
    int tick_count = (int)lroundf(TRACE_FRAME_SECONDS / sim_tick_seconds);
    return tick_count > 1 ? tick_count : 1;
}


// `print_tick_times` prints the compute times of one run to stderr, in microseconds.
static void print_tick_times(int scenario_index, const TickTimes *times) {
    // A run without moving ticks would divide by zero.
    int tick_count = times->move_tick_count > 0 ? times->move_tick_count : 1;
    double mean_microseconds = MICROSECONDS_PER_SECOND * times->move_sum_seconds / tick_count;
    double max_microseconds = MICROSECONDS_PER_SECOND * times->move_max_seconds;
    double order_microseconds = MICROSECONDS_PER_SECOND * times->order_max_seconds;
    fprintf(stderr, "timing %s %s: moving ticks mean %.0f us, max %.0f us; ",
            SCENARIO_NAME[scenario_index], MODE_NAME[sim_avoid_mode], mean_microseconds,
            max_microseconds);
    fprintf(stderr, "order ticks max %.0f us; ", order_microseconds);
    double target_microseconds = MICROSECONDS_PER_SECOND * TARGET_TICK_SECONDS;
    fprintf(stderr, "%d ticks over %.0f us\n", times->slow_tick_count, target_microseconds);
}


// `give_order` sends a squad to its scenario destination. When the scenario also sets a final
// facing, it replaces the facing that the move order chose; a zero vector means no facing.
static void give_order(int squad_index) {
    Squad *squad = &sim_squads[squad_index];
    squad_order_move(squad, scenario_order_destinations[squad_index]);
    V2 order_facing = scenario_order_facings[squad_index];
    if (length_squared(order_facing) > 0)
        squad->facing = order_facing;
}


// `is_first_tick_order` tells whether a squad has a scenario order without a delay.
static bool is_first_tick_order(int squad_index) {
    return scenario_has_order[squad_index] && scenario_order_seconds[squad_index] <= 0;
}


// `give_orders` gives all undelayed scenario orders on the first tick.
static void give_orders(void) {
    // All ordered squads are marked as searching before any order is given. Route searches
    // treat squads that are not busy as parked obstacles; otherwise, a squad ordered early
    // would route around squads that are about to leave.
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        if (is_first_tick_order(squad_index))
            sim_squads[squad_index].state = SQUAD_SEARCHING;
    }
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        if (is_first_tick_order(squad_index))
            give_order(squad_index);
    }
}


// `give_late_orders` gives each delayed scenario order once its delay has passed, then clears
// the delay to mark the order as given.
static void give_late_orders(void) {
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        float order_time_seconds = scenario_order_seconds[squad_index];
        bool is_due = order_time_seconds > 0 && sim_now_seconds >= order_time_seconds;
        if (!scenario_has_order[squad_index] || !is_due)
            continue;
        scenario_order_seconds[squad_index] = 0;
        give_order(squad_index);
    }
}


// `give_second_orders` gives each squad's second order when its time comes. Unlike the first
// order, it never sets a final facing.
static void give_second_orders(void) {
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        bool is_due = sim_now_seconds >= scenario_second_order_seconds[squad_index];
        if (!scenario_has_second_order[squad_index] || !is_due)
            continue;
        scenario_has_second_order[squad_index] = false;
        squad_order_move(&sim_squads[squad_index],
                         scenario_second_order_destinations[squad_index]);
    }
}


// `give_timed_orders` gives each order from the timed order list once its time comes.
static void give_timed_orders(void) {
    for (int order_index = 0; order_index < scenario_timed_order_count; order_index++) {
        TimedOrder *order = &scenario_timed_orders[order_index];
        if (order->is_given || sim_now_seconds < order->seconds)
            continue;
        order->is_given = true;
        squad_order_move(&sim_squads[order->squad_index], order->destination);
    }
}


// `has_pending_order` tells whether any scenario order is still waiting for its time. A run
// must not end while squads are idle between two orders.
static bool has_pending_order(void) {
    for (int order_index = 0; order_index < scenario_timed_order_count; order_index++) {
        if (!scenario_timed_orders[order_index].is_given)
            return true;
    }

    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        bool has_delayed_order =
            scenario_has_order[squad_index] && scenario_order_seconds[squad_index] > 0;
        if (has_delayed_order || scenario_has_second_order[squad_index])
            return true;
    }
    return false;
}


// `run_tick` advances the simulation by one tick: it applies speed effects and due orders,
// updates the squads, then moves every unit.
static void run_tick(bool is_first_tick) {
    scenario_update_speed_effects();
    if (is_first_tick)
        give_orders();
    give_late_orders();
    give_second_orders();
    give_timed_orders();

    // Squads are coordinated only in the formation modes while neural planning is off.
    // `squad_plan_neural_routes()` does nothing unless parallel neural planning is on.
    if (neural_is_hand_made_planning_active())
        coordination_coordinate_squads();
    squad_plan_neural_routes();

    // Formation set-ups that run on worker threads are collected before units move.
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++)
        squad_update(&sim_squads[squad_index]);
    squad_finish_threaded_set_ups();

    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++)
        movement_tick_mover(unit_index);
    neural_count_frame();
}


// `run_ticks` ticks the current scenario until nothing has been busy for `SETTLE_SECONDS`,
// or until `max_run_seconds`. It adds the compute time of each tick to `times`, and records
// metrics, rollouts, and trace frames after each tick.
static void run_ticks(TickTimes *times) {
    bool is_settling = false;
    float idle_since_seconds = 0;
    for (int tick_index = 0;; tick_index++) {
        // The time comes from the tick count. Adding `sim_tick_seconds` in each tick would
        // accumulate rounding errors.
        sim_now_seconds = (float)tick_index * sim_tick_seconds;
        if (sim_now_seconds >= max_run_seconds)
            break;

        // A tick counts as an order tick when it gives the first orders, continues a route
        // search, or starts a new one.
        double tick_start_seconds = workers_read_clock_seconds();
        bool is_order_tick = tick_index == 0 || is_any_squad_searching();
        int search_count_before = squad_route_search_count;
        run_tick(tick_index == 0);
        double compute_seconds = workers_read_clock_seconds() - tick_start_seconds;
        is_order_tick = is_order_tick || squad_route_search_count != search_count_before;
        add_tick_time(times, compute_seconds, is_order_tick);

        // These records are written outside the timed section.
        metrics_measure();
        rollout_record_tick();
        if (sim_trace_file && tick_index % get_trace_frame_ticks() == 0)
            metrics_write_trace_frame(tick_index == 0);

        // Settling starts on the first tick with nothing busy, and it is not canceled
        // if a squad becomes busy again in that time. TODO: confirm intended.
        bool is_any_busy = is_any_squad_busy() || is_any_unit_chasing();
        is_any_busy = is_any_busy || has_pending_order();
        if (!is_any_busy && !is_settling) {
            is_settling = true;
            idle_since_seconds = sim_now_seconds;
        }
        if (is_settling && sim_now_seconds > idle_since_seconds + SETTLE_SECONDS)
            break;
    }
}


// `run_scenario` sets up one scenario and runs it in the current avoidance mode. It then
// prints the compute times and the squad results, and closes the run in the trace file.
static void run_scenario(int scenario_index) {
    neural_reset_pathing();
    scenario_set_up(scenario_index, seed);
    if (neural_is_pathing_active())
        neural_prepare_distance_fields();

    // Seed 0 still gives a nonzero neural random state. Each scenario gets its own random
    // sequence for the same seed.
    neural_random_state = (seed + 1) * NEURAL_SEED_MULTIPLIER + (unsigned)scenario_index;
    rollout_begin_run(started_run_count);
    started_run_count++;
    if (sim_trace_file)
        metrics_begin_trace_run(scenario_index);

    TickTimes times = {
        .move_sum_seconds = 0,
        .move_max_seconds = 0,
        .move_tick_count = 0,
        .order_max_seconds = 0,
        .slow_tick_count = 0,
    };
    run_ticks(&times);
    rollout_end_run();

    // In the trace, the squad results follow the frame list and close the run object.
    print_tick_times(scenario_index, &times);
    if (sim_trace_file)
        fprintf(sim_trace_file, "],\"squads\":[");
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++)
        metrics_report_squad(scenario_index, squad_index);
    if (sim_trace_file) {
        fputc(']', sim_trace_file);
        metrics_write_trace_grid();
        fputc('}', sim_trace_file);
    }
}


// `read_switch_value` reads the value of the on/off option `argument` into `is_on`. For a value
// other than "true" or "false", it prints an error and returns false. A typo would otherwise set
// the switch silently and spoil the comparison runs.
static bool read_switch_value(const char *argument, const char *value, bool *is_on) {
    *is_on = !strcmp(value, "true");
    bool is_valid = *is_on || !strcmp(value, "false");
    if (!is_valid)
        fprintf(stderr, "%s needs true or false, not %s\n", argument, value);
    return is_valid;
}


// `read_whole_number` writes the decimal whole number in `text` to `number`. For other text, it
// prints an error, leaves `number` unchanged, and returns false.
static bool read_whole_number(const char *text, int *number) {
    char *end;
    long parsed = strtol(text, &end, 10);
    bool is_number = end != text && *end == '\0';
    if (!is_number) {
        fprintf(stderr, "not a whole number: %s\n", text);
        return false;
    }
    *number = (int)parsed;
    return true;
}


// `read_float_number` writes the number in `text` to `number`. For other text, it prints an
// error, leaves `number` unchanged, and returns false.
static bool read_float_number(const char *text, float *number) {
    char *end;
    double parsed = strtod(text, &end);
    bool is_number = end != text && *end == '\0';
    if (!is_number) {
        fprintf(stderr, "not a number: %s\n", text);
        return false;
    }
    *number = (float)parsed;
    return true;
}


// `find_name_index` returns the index of `value` in `names`, or `fallback` for an unknown
// name. Callers pass the current setting as `fallback`, so a misspelled name keeps it.
static int find_name_index(const char *value, const char *const *names, int name_count,
                           int fallback) {
    for (int name_index = 0; name_index < name_count; name_index++) {
        if (!strcmp(value, names[name_index]))
            return name_index;
    }
    return fallback;
}


// `parse_variant` reads an option that changes the scenario setup or the tick length, and
// returns false if `argument` is not such an option. It sets `is_failed` when a number option
// gets text that is not a number.
static bool parse_variant(const char *argument, const char *value, bool *is_failed) {
    if (!strcmp(argument, "--faction"))
        scenario_faction = find_name_index(value, FACTION_NAME, FACTION_COUNT, scenario_faction);
    else if (!strcmp(argument, "--layout"))
        scenario_layout = find_name_index(value, LAYOUT_NAME, LAYOUT_COUNT, scenario_layout);
    else if (!strcmp(argument, "--profile"))
        scenario_profile = find_name_index(value, PROFILE_NAME, PROFILE_COUNT, scenario_profile);
    else if (!strcmp(argument, "--members"))
        *is_failed = !read_whole_number(value, &scenario_max_member_count);
    else if (!strcmp(argument, "--boost"))
        *is_failed = !read_float_number(value, &scenario_boost_start_seconds);
    else if (!strcmp(argument, "--boostcycle"))
        *is_failed = !read_float_number(value, &scenario_boost_cycle_seconds);
    else if (!strcmp(argument, "--booststagger"))
        *is_failed = !read_float_number(value, &scenario_boost_stagger_seconds);
    else if (!strcmp(argument, "--tick"))
        *is_failed = !read_float_number(value, &sim_tick_seconds);
    else
        return false;
    return true;
}


// `parse_neural_option` reads an option for neural pathing or rollout recording, and returns
// false if `argument` is not such an option. It sets `is_failed` when the weights file cannot
// be read, the rollout file cannot be created, `--neuralframes` is not a whole number, or
// `--neuralsample` is not "true" or "false".
static bool parse_neural_option(const char *argument, const char *value, bool *is_failed) {
    if (!strcmp(argument, "--neuralweights")) {
        *is_failed = !neural_load_weights(value);
        if (*is_failed)
            fprintf(stderr, "cannot read neural weights %s\n", value);
    } else if (!strcmp(argument, "--rollout")) {
        *is_failed = !rollout_open_file(value);
        if (*is_failed)
            fprintf(stderr, "cannot write %s\n", value);
    } else if (!strcmp(argument, "--neuralframes")) {
        *is_failed = !read_whole_number(value, &neural_decision_frames);
    } else if (!strcmp(argument, "--neuralsample")) {
        *is_failed = !read_switch_value(argument, value, &neural_is_sampling_on);
    } else if (!strcmp(argument, "--neuralteacher")) {
        // Values other than "drive" and "label" turn the teacher off.
        neural_teacher_mode = NEURAL_TEACHER_OFF;
        if (!strcmp(value, "drive"))
            neural_teacher_mode = NEURAL_TEACHER_DRIVES;
        else if (!strcmp(value, "label"))
            neural_teacher_mode = NEURAL_TEACHER_LABELS;
    } else {
        return false;
    }
    return true;
}


// `parse_map_tool` reads `--find` or `--searchcheck` with its two `values`, the map name and
// the try or search count, and returns false if `argument` is neither option. It sets
// `is_failed` when the count is not a whole number.
static bool parse_map_tool(const char *argument, char *const *values, CommandLine *command_line,
                           bool *is_failed) {
    if (!strcmp(argument, "--find")) {
        command_line->find_map_name = values[0];
        *is_failed = !read_whole_number(values[1], &command_line->find_try_count);
        return true;
    }
    if (!strcmp(argument, "--searchcheck")) {
        command_line->check_map_name = values[0];
        *is_failed = !read_whole_number(values[1], &command_line->check_search_count);
        return true;
    }
    return false;
}


// `select_avoid_mode` limits the runs to the avoidance mode named by `--avoid`. An unknown
// mode name keeps all modes.
static void select_avoid_mode(const char *mode_name, CommandLine *command_line) {
    for (int mode = AVOID_ORIGINAL; mode <= AVOID_COORD; mode++) {
        if (!strcmp(mode_name, MODE_NAME[mode])) {
            command_line->first_mode = mode;
            command_line->last_mode = mode;
        }
    }
}


// `select_scenario` limits the runs to the scenario named by `scenario_name`. An unknown name
// leaves the selection unchanged.
static void select_scenario(const char *scenario_name, CommandLine *command_line) {
    for (int scenario_index = 0; scenario_index < SCENARIO_COUNT; scenario_index++) {
        if (!strcmp(scenario_name, SCENARIO_NAME[scenario_index]))
            command_line->only_scenario_index = scenario_index;
    }
}


// `parse_command_line` fills `command_line` and sets the global options from the arguments.
// It returns false when a file named by an option cannot be opened, when an on/off switch has
// a value other than "true" or "false", or when a number option gets text that is not a number.
static bool parse_command_line(int argc, char **argv, CommandLine *command_line) {
    // On/off switches are matched first, then scenario variants and neural options. An
    // argument that matches no option is taken as a scenario name. An option without its
    // value is therefore ignored, like an unknown name.
    for (int argument_index = 1; argument_index < argc; argument_index++) {
        const char *argument = argv[argument_index];
        bool has_value = argument_index + 1 < argc;
        bool has_two_values = argument_index + 2 < argc;
        bool *on_off_value = switches_find_on_off_switch(argument);
        bool is_failed = false;
        if (on_off_value && has_value) {
            argument_index++;
            if (!read_switch_value(argument, argv[argument_index], on_off_value))
                return false;
        } else if (has_value &&
                   (parse_variant(argument, argv[argument_index + 1], &is_failed) ||
                    parse_neural_option(argument, argv[argument_index + 1], &is_failed))) {
            argument_index++;
            if (is_failed)
                return false;
        } else if (!strcmp(argument, "--exe") && has_value) {
            argument_index++;
            command_line->exe_path = argv[argument_index];
        } else if (!strcmp(argument, "--maps") && has_value) {
            argument_index++;
            maps_dir = argv[argument_index];
        } else if (has_two_values &&
                   parse_map_tool(argument, &argv[argument_index + 1], command_line, &is_failed)) {
            argument_index += 2;
            if (is_failed)
                return false;
        } else if (!strcmp(argument, "--avoid") && has_value) {
            argument_index++;
            select_avoid_mode(argv[argument_index], command_line);
        } else if (!strcmp(argument, "--seed") && has_value) {
            argument_index++;
            int seed_number;
            if (!read_whole_number(argv[argument_index], &seed_number))
                return false;
            seed = (unsigned)seed_number;
        } else if (!strcmp(argument, "--maxseconds") && has_value) {
            argument_index++;
            if (!read_float_number(argv[argument_index], &max_run_seconds))
                return false;
        } else if (!strcmp(argument, "--trace") && has_value) {
            argument_index++;
            sim_trace_file = fopen(argv[argument_index], "w");
            if (!sim_trace_file) {
                fprintf(stderr, "cannot write %s\n", argv[argument_index]);
                return false;
            }
        } else {
            select_scenario(argument, command_line);
        }
    }
    return true;
}


// `run_chosen_scenarios` runs the named scenario, or all scenarios of the run order, once per
// avoidance mode from `first_mode` to `last_mode`. It also opens and closes the trace JSON.
static void run_chosen_scenarios(int only_scenario_index, int first_mode, int last_mode) {
    if (sim_trace_file) {
        float frame_seconds = (float)get_trace_frame_ticks() * sim_tick_seconds;
        fprintf(sim_trace_file, "{\"dt\":%g,\"frame_dt\":%g,\"runs\":[", sim_tick_seconds,
                frame_seconds);
    }
    metrics_print_result_header();

    bool are_all_scenarios_chosen = only_scenario_index == ALL_SCENARIOS;
    int chosen_count = are_all_scenarios_chosen ? RUN_ORDER_COUNT : 1;
    int run_count = 0;
    for (int order_index = 0; order_index < chosen_count; order_index++) {
        int scenario_index = only_scenario_index;
        if (are_all_scenarios_chosen)
            scenario_index = SCENARIO_RUN_ORDER[order_index];
        for (sim_avoid_mode = first_mode; sim_avoid_mode <= last_mode; sim_avoid_mode++) {
            if (sim_trace_file && run_count > 0)
                fputc(',', sim_trace_file);
            run_count++;
            run_scenario(scenario_index);
        }
    }

    if (sim_trace_file) {
        fputs("]}\n", sim_trace_file);
        fclose(sim_trace_file);
    }
}


// `main` loads the game executable, then runs either one of the map tools or the scenarios.
// The game is read from its default GOG install path unless `--exe` names another one.
int main(int argc, char **argv) {
    CommandLine command_line = {
        .exe_path = "C:\\Program Files\\GOG Galaxy\\Games\\Ground Control\\gc.exe",
        .only_scenario_index = ALL_SCENARIOS,
        .first_mode = AVOID_ORIGINAL,
        .last_mode = AVOID_COORD,
        .find_map_name = NULL,
        .find_try_count = 0,
        .check_map_name = NULL,
        .check_search_count = 0,
    };
    if (!parse_command_line(argc, argv, &command_line))
        return EXIT_FAILURE;

    if (!gc_load(command_line.exe_path))
        return EXIT_FAILURE;
    formation_allocate_lanes();

    // `--find` lists random routes on a map; `--searchcheck` tests path searches on a map.
    if (command_line.find_map_name) {
        find_spots(command_line.find_map_name, command_line.find_try_count);
        return EXIT_SUCCESS;
    }
    if (command_line.check_map_name) {
        search_check_path(command_line.check_map_name, command_line.check_search_count);
        return EXIT_SUCCESS;
    }

    int only_scenario_index = command_line.only_scenario_index;
    run_chosen_scenarios(only_scenario_index, command_line.first_mode, command_line.last_mode);
    rollout_close_file();
    return EXIT_SUCCESS;
}
