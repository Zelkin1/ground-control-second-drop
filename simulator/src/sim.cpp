// sim.cpp is the entry point of the simulator. It parses the command line, then runs each chosen
// scenario once per chosen avoidance mode. Each run ticks the simulated game until all squads
// have been idle for a few seconds, then prints the results and the compute time per tick. With
// `--trace`, it also writes the runs as one JSON file:
//
//   {"dt": tick, "frame_dt": frame interval, "runs": [
//       {...run header..., frames..., "squads": [...], grid}, ...]}
//
// The run header, frames, and squad results with the grid are written by
// `metrics::beginTraceRun()`, `metrics::writeTraceFrame()`, and `metrics::reportSquads()`.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <span>

#include "sim.h"
#include "simulator.h"
#include "formation.h"
#include "coordination.h"
#include "maps.h"
#include "neural.h"
#include "distance_field.h"
#include "rng.h"
#include "text.h"
#include "timer.h"
#include "hashing.h"

using namespace std;

namespace {

// Ends runs that never settle; `--maxseconds`.
constexpr float defaultMaxRunSec = 240.0f;
constexpr double microsecondsPerSec = 1e6;
constexpr float traceFrameSec = 0.12f;        // simulated time between trace frames
constexpr float settleSec = 3.0f;             // ticking time after all squads go idle
constexpr int allScenarios = -1;              // no scenario named on the command line
// Compute time budget per tick (one game frame).
constexpr double targetTickSec = 0.001;
// An SLP file holds the bare grid of a map, 2 bits per cell.
constexpr int slpFileBytes = gc::gridBytes;
constexpr int maxPathLength = 512;

// Command line name of an on/off switch, and the flag that it sets.
struct OnOffSwitch {
    const char *p_Name;
    bool *p_Value;
};

constexpr OnOffSwitch onOffSwitches[] = {
    {
        .p_Name = "--smoothroute",
        .p_Value = &switches::IsSmoothRouteOn,
    },
    {
        .p_Name = "--smoothdriving",
        .p_Value = &switches::IsSmoothDrivingOn,
    },
    {
        .p_Name = "--fullsearch",
        .p_Value = &switches::IsFullSearchOn,
    },
    {
        .p_Name = "--setupthreads",
        .p_Value = &switches::IsSetUpThreadsOn,
    },
    {
        .p_Name = "--orca",
        .p_Value = &switches::IsOrcaOn,
    },
    {
        .p_Name = "--squadboarding",
        .p_Value = &switches::IsSquadBoardingOn,
    },
    {
        .p_Name = "--formationboarding",
        .p_Value = &switches::IsFormationBoardingOn,
    },
    {
        .p_Name = "--parkedpush",
        .p_Value = &switches::IsParkedPushOn,
    },
    {
        .p_Name = "--squadfriends",
        .p_Value = &switches::IsSquadFriendOn,
    },
    {
        .p_Name = "--gamelayout",
        .p_Value = &switches::IsGameLayoutOn,
    },
    {
        .p_Name = "--squadscoordination",
        .p_Value = &switches::IsSquadCoordinationOn,
    },
    {
        .p_Name = "--crush",
        .p_Value = &switches::IsCrushOn,
    },
    {
        .p_Name = "--neuralpathing",
        .p_Value = &switches::IsNeuralPathingOn,
    },
    {
        .p_Name = "--neuralparallel",
        .p_Value = &switches::IsParallelNeuralSearchOn,
    },
};

// Options that select what `main` runs. `--find` and `--searchcheck` replace the scenario runs
// with a map tool: the map name and the try or search count come from the two values after the
// option.
struct CommandLine {
    const char *p_ExePath;
    int only_scenario_index;
    sim::AvoidMode first_mode;
    sim::AvoidMode last_mode;
    const char *p_FindMapName;
    int find_try_count;
    const char *p_CheckMapName;
    int check_search_count;
    unsigned seed;              // jitter seed; 0 places all units as the scenario defines them
    float max_run_sec;          // simulated time after which a run ends; `--maxseconds`
    FILE *p_TraceFile;          // file of the replay trace (`--trace`), or `nullptr`
    FILE *p_RolloutFile;        // file of the neural rollouts (`--rollout`), or `nullptr`
};

// Compute times of one run. Order ticks give the first orders or run route searches. They only
// count toward their own maximum; the mean and maximum for moving ticks leave them out.
// `slow_tick_count` counts ticks of both kinds that exceed `targetTickSec`.
struct TickTimes {
    double move_sum_sec;
    double move_max_sec;
    int move_tick_count;
    double order_max_sec;
    int slow_tick_count;
};


const char *p_MapDir = "build/sdf/Missions";        // maps extracted from Missions.sdf; `--maps`


// `findOnOffSwitch` returns the flag of the switch named `p_Name`, or `nullptr` when no switch
// has that name.
bool *findOnOffSwitch(const char *p_Name) {
    for (const OnOffSwitch &on_off_switch : onOffSwitches) {
        if (strcmp(p_Name, on_off_switch.p_Name) == 0)
            return on_off_switch.p_Value;
    }
    return nullptr;
}


// `addTickTime` adds the compute time of one tick to the order or moving tick statistics.
void addTickTime(TickTimes &times, double compute_sec, bool is_order_tick) {
    if (compute_sec > targetTickSec)
        times.slow_tick_count++;
    if (is_order_tick) {
        times.order_max_sec = fmax(times.order_max_sec, compute_sec);
        return;
    }
    times.move_sum_sec += compute_sec;
    times.move_max_sec = fmax(times.move_max_sec, compute_sec);
    times.move_tick_count++;
}


// `printTickTimes` prints the compute times of one run to stderr, in microseconds.
void printTickTimes(int index, const TickTimes &times) {
    // A run without moving ticks would divide by zero.
    int count = times.move_tick_count > 0 ? times.move_tick_count : 1;
    double mean_microseconds = microsecondsPerSec * times.move_sum_sec / count;
    double max_microseconds = microsecondsPerSec * times.move_max_sec;
    double order_microseconds = microsecondsPerSec * times.order_max_sec;

    // `index` comes from `scen::runOrder` or names a scenario, but the clang-tidy analyzer
    // cannot prove it. NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
    const char *p_ScenarioName = scen::scenariosName[index];
    fprintf(stderr, "timing %s %s: moving ticks mean %.0f us, max %.0f us; ", p_ScenarioName,
            sim::modeName[static_cast<int>(sim::ActiveAvoidMode)], mean_microseconds,
            max_microseconds);
    fprintf(stderr, "order ticks max %.0f us; ", order_microseconds);
    double target_microseconds = microsecondsPerSec * targetTickSec;
    fprintf(stderr, "%d ticks over %.0f us\n", times.slow_tick_count, target_microseconds);
}


// `runTick` advances the simulation by one tick: it applies speed effects and due orders,
// updates the squads, then moves every unit.
void runTick(const scen::Variant &variant, bool is_first_tick) {
    scen::updateSpeedEffects(variant);
    scen::giveDueOrders(is_first_tick);

    // Squads are coordinated only in the formation modes while neural planning is off.
    // `squad::planNeuralRoutes()` does nothing unless parallel neural planning is on.
    if (neural::isHandMadePlanningActive())
        coord::coordinateSquads();
    squad::planNeuralRoutes();

    // Formation set-ups that run on worker threads are collected before units move.
    for (int i = 0; i < sim::SquadCount; i++) {
        squad::update(sim::Squads[i]);
    }
    squad::finishThreadedSetUps();

    for (int i = 0; i < sim::UnitCount; i++) {
        movement::tickMover(i);
    }
    neural::FrameCount++;
}


// `runTicks` ticks the scenario until nothing was busy for `settleSec` or until the run time
// limit of `line`, adds each tick's compute time to `times`, and records metrics and files.
void runTicks(const scen::Variant &variant,
              const CommandLine &line,
              TickTimes &times,
              int trace_frame_ticks) {

    // The scenario added all squads and units before the first tick.
    span<const sim::Squad_> squads(sim::Squads, sim::SquadCount);
    span<const sim::Unit_> units(sim::Units, sim::UnitCount);

    bool is_settling = false;
    float idle_since_sec = 0;
    for (int i = 0;; i++) {
        // The time comes from the tick count. Adding `sim::TickSec` in each tick would
        // accumulate rounding errors.
        sim::NowSec = i * sim::TickSec;
        if (sim::NowSec >= line.max_run_sec)
            break;

        // A tick counts as an order tick when it gives the first orders, continues a route
        // search, or starts a new one.
        double start_sec = timer::readClockSec();
        bool is_any_searching = ranges::any_of(squads, [](const sim::Squad_ &squad) {
            return squad.state == sim::SquadState::SEARCHING;
        });
        bool is_order_tick = i == 0 || is_any_searching;
        int search_count_before = squad::route_search_count;
        runTick(variant, i == 0);
        double compute_sec = timer::readClockSec() - start_sec;
        is_order_tick = is_order_tick || squad::route_search_count != search_count_before;
        addTickTime(times, compute_sec, is_order_tick);

        // These records are written outside the timed section.
        metrics::measure();
        rollout::recordTick(line.p_RolloutFile);
        if (line.p_TraceFile && i % trace_frame_ticks == 0)
            metrics::writeTraceFrame(line.p_TraceFile, i == 0);

        // Settling starts on the first tick with nothing busy, and it is not canceled
        // if a squad becomes busy again in that time. TODO: confirm intended.
        bool is_any_busy = ranges::any_of(squads, sim::isSquadBusy);
        is_any_busy = is_any_busy || ranges::any_of(units, board::isChasing);
        is_any_busy = is_any_busy || scen::hasPendingOrder();
        if (!is_any_busy && !is_settling) {
            is_settling = true;
            idle_since_sec = sim::NowSec;
        }
        if (is_settling && sim::NowSec > idle_since_sec + settleSec)
            break;
    }
}


// `runScenario` sets up one scenario with the jitter seed of `line` and runs it in the current
// avoidance mode. It then prints the compute times and squad results, and closes the trace run.
void runScenario(const scen::Variant &variant,
                 const CommandLine &line,
                 int scenario_index,
                 int run_index,
                 int trace_frame_ticks) {

    neural::resetPathing();
    scen::setUp(scenario_index, line.seed, variant);

    // The wall costs are cached before the worker threads of `--neuralparallel` read them.
    if (neural::isPathingActive()) {
        static_cast<void>(neural::cacheAddedCosts(sim::vehicleTerrainClass));
        static_cast<void>(neural::cacheAddedCosts(sim::infantryTerrainClass));
    }
    // Seed 0 still gives a nonzero neural random state. Each scenario gets its own random
    // sequence for the same seed.
    neural::RandomState = rng::start((line.seed + 1) * hashing::knuthFactor + scenario_index);
    rollout::beginRun(run_index);
    if (line.p_TraceFile)
        metrics::beginTraceRun(line.p_TraceFile, scenario_index);

    TickTimes times = {
        .move_sum_sec = 0,
        .move_max_sec = 0,
        .move_tick_count = 0,
        .order_max_sec = 0,
        .slow_tick_count = 0,
    };
    runTicks(variant, line, times, trace_frame_ticks);
    rollout::endRun(line.p_RolloutFile);

    printTickTimes(scenario_index, times);
    metrics::reportSquads(line.p_TraceFile, scenario_index);
}


// `readSwitchValue` reads the on/off option `p_Argument` into `is_on`, or prints an error and
// returns false for a value other than "true" or "false", so that a typo cannot spoil a run.
bool readSwitchValue(const char *p_Argument, const char *p_Value, bool &is_on) {
    is_on = (strcmp(p_Value, "true") == 0);
    bool is_valid = is_on || (strcmp(p_Value, "false") == 0);
    if (!is_valid)
        fprintf(stderr, "%s needs true or false, not %s\n", p_Argument, p_Value);
    return is_valid;
}


// `readWholeArgument` writes the decimal whole number in `p_Text` to `number`. For other text, it
// prints an error, leaves `number` unchanged, and returns false.
bool readWholeArgument(const char *p_Text, int &number) {
    optional<int> parsed = readWholeNumber(p_Text);
    if (!parsed) {
        fprintf(stderr, "not a whole number: %s\n", p_Text);
        return false;
    }
    number = *parsed;
    return true;
}


// `readNumberArgument` writes the number in `p_Text` to `number`. For other text, it prints an
// error, leaves `number` unchanged, and returns false.
bool readNumberArgument(const char *p_Text, float &number) {
    optional<float> parsed = readNumber(p_Text);
    if (!parsed) {
        fprintf(stderr, "not a number: %s\n", p_Text);
        return false;
    }
    number = *parsed;
    return true;
}


// `findNamedValue` returns the enumeration value at the position of `p_Value` in `names`, or
// `fallback` for an unknown name, such as the current setting, so that a typo keeps it.
template <typename Enum>
Enum findNamedValue(const char *p_Value, span<const char *const> names, Enum fallback) {
    for (int i = 0; i < ssize(names); i++) {
        if (strcmp(p_Value, names[i]) == 0)
            return static_cast<Enum>(i);
    }
    return fallback;
}


// `parseVariant` reads an option of the scenario setup into `variant`, or the tick length, or
// returns false for another `p_Argument`; it sets `is_failed` when a number option gets no number.
bool parseVariant(const char *p_Argument,
                  const char *p_Value,
                  scen::Variant &variant,
                  bool &is_failed) {

    if (strcmp(p_Argument, "--faction") == 0)
        variant.faction = findNamedValue(p_Value, factionName, variant.faction);
    else if (strcmp(p_Argument, "--layout") == 0)
        variant.layout = findNamedValue(p_Value, layoutName, variant.layout);
    else if (strcmp(p_Argument, "--profile") == 0)
        variant.profile = findNamedValue(p_Value, profileName, variant.profile);
    else if (strcmp(p_Argument, "--members") == 0)
        is_failed = !readWholeArgument(p_Value, variant.max_member_count);
    else if (strcmp(p_Argument, "--boost") == 0)
        is_failed = !readNumberArgument(p_Value, variant.boost_start_sec);
    else if (strcmp(p_Argument, "--boostcycle") == 0)
        is_failed = !readNumberArgument(p_Value, variant.boost_cycle_sec);
    else if (strcmp(p_Argument, "--booststagger") == 0)
        is_failed = !readNumberArgument(p_Value, variant.boost_stagger_sec);
    else if (strcmp(p_Argument, "--tick") == 0)
        is_failed = !readNumberArgument(p_Value, sim::TickSec);
    else
        return false;
    return true;
}


// `parseNeuralOption` reads a neural pathing or rollout recording option, or returns false for
// another `p_Argument`; it sets `is_failed` on an unusable file or value.
bool parseNeuralOption(const char *p_Argument,
                       const char *p_Value,
                       CommandLine &line,
                       bool &is_failed) {

    if (strcmp(p_Argument, "--neuralweights") == 0) {
        is_failed = !neural::loadWeights(p_Value);
        if (is_failed)
            fprintf(stderr, "cannot read neural weights %s\n", p_Value);
    } else if (strcmp(p_Argument, "--rollout") == 0) {
        line.p_RolloutFile = fopen(p_Value, "wb");
        is_failed = line.p_RolloutFile == nullptr;
        if (is_failed)
            fprintf(stderr, "cannot write %s\n", p_Value);
    } else if (strcmp(p_Argument, "--neuralframes") == 0) {
        is_failed = !readWholeArgument(p_Value, neural::FramesPerDecision);
    } else if (strcmp(p_Argument, "--neuralsample") == 0) {
        is_failed = !readSwitchValue(p_Argument, p_Value, neural::IsSamplingOn);
    } else if (strcmp(p_Argument, "--neuralteacher") == 0) {
        // Values other than "drive" and "label" turn the teacher off.
        neural::ActiveTeacherMode = neural::TeacherMode::OFF;
        if (strcmp(p_Value, "drive") == 0)
            neural::ActiveTeacherMode = neural::TeacherMode::DRIVES;
        else if (strcmp(p_Value, "label") == 0)
            neural::ActiveTeacherMode = neural::TeacherMode::LABELS;
    } else {
        return false;
    }
    return true;
}


// `parseMapTool` reads `--find` or `--searchcheck` with its map name and count in `p_Values`, or
// returns false for another `p_Argument`; it sets `is_failed` when the count is no whole number.
bool parseMapTool(const char *p_Argument,
                  span<char *const, 2> p_Values,
                  CommandLine &line,
                  bool &is_failed) {

    if (strcmp(p_Argument, "--find") == 0) {
        line.p_FindMapName = p_Values[0];
        is_failed = !readWholeArgument(p_Values[1], line.find_try_count);
        return true;
    }
    if (strcmp(p_Argument, "--searchcheck") == 0) {
        line.p_CheckMapName = p_Values[0];
        is_failed = !readWholeArgument(p_Values[1], line.check_search_count);
        return true;
    }
    return false;
}


// `selectAvoidMode` limits the runs to the avoidance mode named by `--avoid`. An unknown
// mode name keeps all modes.
void selectAvoidMode(const char *p_Name, CommandLine &line) {
    sim::AvoidMode mode = findNamedValue(p_Name, sim::modeName, sim::AvoidMode::COUNT);
    if (mode != sim::AvoidMode::COUNT) {
        line.first_mode = mode;
        line.last_mode = mode;
    }
}


// `selectScenario` limits the runs to the scenario named by `p_Name`. An unknown name
// leaves the selection unchanged.
void selectScenario(const char *p_Name, CommandLine &line) {
    for (int i = 0; i < scen::scenarioCount; i++) {
        if (strcmp(p_Name, scen::scenariosName[i]) == 0)
            line.only_scenario_index = i;
    }
}


// `parseCommandLine` fills `command_line` and `variant` and sets the switches from the arguments.
// It returns false on a file it cannot open, an on/off value other than "true" or "false", or a
// bad number.
bool parseCommandLine(int argc,
                      char **p_Arguments,
                      CommandLine &command_line,
                      scen::Variant &variant) {

    // Switches, scenario variants, and neural options are matched in that order; any other
    // argument is a scenario name, so that an option missing its value is ignored as unknown.
    for (int i = 1; i < argc; i++) {
        const char *p_Argument = p_Arguments[i];
        bool has_value = i + 1 < argc;
        bool has_two_values = i + 2 < argc;
        bool *p_OnOffValue = findOnOffSwitch(p_Argument);
        bool is_failed = false;
        if (p_OnOffValue && has_value) {
            i++;
            if (!readSwitchValue(p_Argument, p_Arguments[i], *p_OnOffValue))
                return false;
        } else if (has_value &&
                   (parseVariant(p_Argument, p_Arguments[i + 1], variant, is_failed) ||
                    parseNeuralOption(p_Argument, p_Arguments[i + 1], command_line, is_failed))) {
            i++;
            if (is_failed)
                return false;
        } else if ((strcmp(p_Argument, "--exe") == 0) && has_value) {
            i++;
            command_line.p_ExePath = p_Arguments[i];
        } else if ((strcmp(p_Argument, "--maps") == 0) && has_value) {
            i++;
            p_MapDir = p_Arguments[i];
        } else if (has_two_values &&
                   parseMapTool(p_Argument, span<char *const, 2>(&p_Arguments[i + 1], 2),
                                command_line, is_failed)) {
            i += 2;
            if (is_failed)
                return false;
        } else if ((strcmp(p_Argument, "--avoid") == 0) && has_value) {
            i++;
            selectAvoidMode(p_Arguments[i], command_line);
        } else if ((strcmp(p_Argument, "--seed") == 0) && has_value) {
            i++;
            int seed_number;
            if (!readWholeArgument(p_Arguments[i], seed_number))
                return false;
            command_line.seed = static_cast<unsigned>(seed_number);
        } else if ((strcmp(p_Argument, "--maxseconds") == 0) && has_value) {
            i++;
            if (!readNumberArgument(p_Arguments[i], command_line.max_run_sec))
                return false;
        } else if ((strcmp(p_Argument, "--trace") == 0) && has_value) {
            i++;
            command_line.p_TraceFile = fopen(p_Arguments[i], "w");
            if (!command_line.p_TraceFile) {
                fprintf(stderr, "cannot write %s\n", p_Arguments[i]);
                return false;
            }
        } else {
            selectScenario(p_Argument, command_line);
        }
    }
    return true;
}


// `runChosenScenarios` runs the scenario named in `line`, or all scenarios of the run order, once
// per avoidance mode from its first to its last mode. It also writes the outer object of the trace
// JSON.
void runChosenScenarios(const CommandLine &line, const scen::Variant &variant) {
    // The trace frames are at least 1 tick apart, and their interval stays near `traceFrameSec`
    // when `--tick` changes the tick length.
    int trace_frame_ticks = lround(traceFrameSec / sim::TickSec);
    trace_frame_ticks = max(trace_frame_ticks, 1);

    FILE *p_TraceFile = line.p_TraceFile;
    if (p_TraceFile) {
        float frame_sec = trace_frame_ticks * sim::TickSec;
        fprintf(p_TraceFile, "{\"dt\":%g,\"frame_dt\":%g,\"runs\":[", sim::TickSec, frame_sec);
    }
    metrics::printResultHeader();

    // The runs started so far give the run index in the rollout file.
    bool are_all_scenarios_chosen = line.only_scenario_index == allScenarios;
    int chosen_count = are_all_scenarios_chosen ? scen::runOrderCount : 1;
    int run_count = 0;
    int first_mode = static_cast<int>(line.first_mode);
    int last_mode = static_cast<int>(line.last_mode);
    for (int i = 0; i < chosen_count; i++) {
        int scenario_index = line.only_scenario_index;
        if (are_all_scenarios_chosen)
            scenario_index = scen::runOrder[i];
        for (int mode = first_mode; mode <= last_mode; mode++) {
            sim::ActiveAvoidMode = static_cast<sim::AvoidMode>(mode);
            if (p_TraceFile && run_count > 0)
                fputc(',', p_TraceFile);
            runScenario(variant, line, scenario_index, run_count, trace_frame_ticks);
            run_count++;
        }
    }
    if (p_TraceFile)
        fputs("]}\n", p_TraceFile);
}


// `loadSlp` copies the terrain grid from the bytes of an SLP map file into the game grid. The
// file stores the rows in the opposite y order to the game grid.
void loadSlp(span<const uint8_t, gc::gridBytes> slp_bytes) {
    uint8_t *p_Grid = gc::getTerrainGrid();
    for (int i = 0; i < gc::gridCellsPerSide; i++) {
        int file_row_index = gc::gridCellsPerSide - 1 - i;
        uint8_t *p_GridRow = &p_Grid[i * gc::gridRowBytes];
        const uint8_t *p_FileRow = &slp_bytes[file_row_index * gc::gridRowBytes];
        memcpy(p_GridRow, p_FileRow, gc::gridRowBytes);
    }
}

}        // --------------------- END namespace ---------------------


// Avoidance mode names that `--avoid` accepts and the result lines show, in `AvoidMode` order.
const char *const sim::modeName[static_cast<int>(sim::AvoidMode::COUNT)] = {
    "original",
    "form",
    "coord",
};

bool switches::IsGameLayoutOn = true;
bool switches::IsParkedPushOn = true;
bool switches::IsFullSearchOn = true;
bool switches::IsSquadFriendOn = true;
bool switches::IsSquadBoardingOn = false;
bool switches::IsParallelNeuralSearchOn = true;

// Simulated time per tick: the game's frame length, unless `--tick` sets another one.
float sim::TickSec = sim::gameFrameSec;
sim::Unit_ sim::Units[sim::maxUnits];
sim::Squad_ sim::Squads[sim::maxSquads];
int sim::UnitCount;
int sim::SquadCount;
float sim::NowSec;
// Points that path searches return, stored as x, y pairs.
float sim::PathPoints[2 * sim::maxWaypoints];
sim::AvoidMode sim::ActiveAvoidMode;


// `sim::loadMap` reads the SLP file of a map from the single-player or the multiplayer mission
// folder, in a folder of its own name. A file of the wrong size ends the search as a failure.
void sim::loadMap(const char *p_Name) {
    static uint8_t slp_bytes[slpFileBytes];
    const char *p_Formats[] = {"%s/MISSIONS/%s/%s.SLP", "%s/MULTIPLAYER/MISSIONS/%s/%s.SLP"};
    for (const char *p_Format : p_Formats) {
        char path[maxPathLength];
        snprintf(path, sizeof path, p_Format, p_MapDir, p_Name, p_Name);
        FILE *p_File = fopen(path, "rb");
        if (!p_File)
            continue;
        int byte_count = static_cast<int>(fread(slp_bytes, 1, sizeof slp_bytes, p_File));
        fclose(p_File);
        if (byte_count != slpFileBytes)
            break;
        loadSlp(slp_bytes);
        maps::selectMapClearance(p_Name);
        return;
    }
    fprintf(stderr, "cannot load map %s from %s (extract Missions.sdf with tools/common/sdf.py)\n",
            p_Name, p_MapDir);
    exit(EXIT_FAILURE);
}


// `main` loads the game executable, then runs either one of the map tools or the scenarios.
// The game is read from its default GOG install path unless `--exe` names another one.
int main(int argc, char **argv) {
    CommandLine command_line = {
        .p_ExePath = "C:\\Program Files\\GOG Galaxy\\Games\\Ground Control\\gc.exe",
        .only_scenario_index = allScenarios,
        .first_mode = sim::AvoidMode::ORIGINAL,
        .last_mode = sim::AvoidMode::COORD,
        .p_FindMapName = nullptr,
        .find_try_count = 0,
        .p_CheckMapName = nullptr,
        .check_search_count = 0,
        .seed = 0,
        .max_run_sec = defaultMaxRunSec,
        .p_TraceFile = nullptr,
        .p_RolloutFile = nullptr,
    };

    scen::Variant variant;
    bool isParsed = parseCommandLine(argc, argv, command_line, variant);

    // The parse can open both files and still fail, so that the owners close them at every return.
    unique_ptr<FILE, decltype(&fclose)> traceFileOwner(command_line.p_TraceFile, &fclose);
    unique_ptr<FILE, decltype(&fclose)> rolloutFileOwner(command_line.p_RolloutFile, &fclose);
    if (!isParsed || !gc::load(command_line.p_ExePath))
        return EXIT_FAILURE;

    form::allocateLanes();

    // `--find` lists random routes on a map; `--searchcheck` tests path searches on a map.
    if (command_line.p_FindMapName) {
        finder::listTestRoutes(command_line.p_FindMapName, command_line.find_try_count);
        return EXIT_SUCCESS;
    }
    if (command_line.p_CheckMapName) {
        check::checkPath(command_line.p_CheckMapName, command_line.check_search_count);
        return EXIT_SUCCESS;
    }
    runChosenScenarios(command_line, variant);
    return EXIT_SUCCESS;
}
