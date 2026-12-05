// This file writes rollout files for the training of the neural pathing (`--rollout`). For
// each unit that the network drives, `rollout_record_tick()` writes one record per network
// decision, with its inputs and outputs and the reward earned since the decision before it.
// The training scripts in `simulator/training` read the file; see `read_rollouts()` in
// `neural_model.py`.

#include <string.h>

#include "sim.h"
#include "simulator.h"
#include "neural.h"
#include "distance_field.h"

// Record flags; they must match `ROLLOUT_FIRST`, `ROLLOUT_TERMINAL`, and `ROLLOUT_TRUNCATED` in
// `simulator/training/neural_model.py`. A trajectory starts at a record with `ROLLOUT_FIRST`
// and ends at a record with one of the other two. The end record holds no decision.
#define ROLLOUT_FIRST 1
#define ROLLOUT_TERMINAL 2         // the network stopped driving the unit
#define ROLLOUT_TRUNCATED 4        // the run ended while the network drove the unit

// Reward terms, per second, per event, or per meter as named. The bump and turn-on-the-spot
// costs are the highest; these behaviors are to be avoided more than the others. TODO: confirm
// how the other weights were chosen.
#define TOP_SPEED_REWARD 1.0f        // per second at top speed
#define PROGRESS_REWARD 1.0f         // per second at top speed toward the parking position
#define TIME_COST 1.0f               // per second
#define SLOT_COST 1.0f               // per second and per `SLOT_SCALE_METERS` off the slot
#define SLOT_SCALE_METERS 5.0f
#define SLOT_FREE_METERS 3.0f        // distance from the formation slot without cost
#define MAX_SLOT_EXCESS_METERS 20.0f
#define SLIDE_COST 1.0f               // per slide along terrain
#define IN_TERRAIN_COST 2.0f          // per second with the body in blocking terrain
#define STOP_COST 2.0f                // per stop
#define TURN_ON_SPOT_COST 3.0f        // per second
#define BUMP_COST 5.0f                // per bump into another unit
#define PARKED_REWARD 5.0f            // once, for a unit stopped at its parking position
#define PARKED_REACH_METERS 2.0f
#define PARKED_SLIDE_METERS 1.0f        // added to the game reach; TODO: confirm the reason
// Limit of the progress in one tick, as a share of the distance at top speed. TODO: confirm
// which jumps in the field distance it guards against.
#define MAX_PROGRESS_SPEED_SHARE 2.0f

// `RolloutRecord` is one record of the rollout file. Its layout must match `RECORD_DTYPE` in
// `simulator/training/neural_model.py`. `unit_key` tells apart the units of all runs in one
// file, and `labels` holds the decision of the hand-made driving for imitation training.
typedef struct {
    int unit_key;
    int flags;
    float reward;
    float inputs[NEURAL_INPUT_COUNT];
    float outputs[NEURAL_OUTPUT_COUNT];
    float labels[NEURAL_OUTPUT_COUNT];
} RolloutRecord;

// `MetricMarks` holds the values of the unit metrics at one tick. The reward of a tick comes
// from the change of each value since the tick before.
typedef struct {
    float top_speed_seconds;
    float way_left_meters;
    int terrain_slide_count;
    float in_terrain_seconds;
    int stop_count;
    float turn_on_spot_seconds;
    int bump_count;
} MetricMarks;

// State per unit index. `seen_decision_counts` holds the decision counts at the last tick; a
// change in a count reveals a new decision. `reward_sums` holds the reward since the last
// record.
static FILE *rollout_file;
static int run_index;
static bool is_trajectory_open[MAX_UNITS];
static bool was_driven[MAX_UNITS];
static int seen_decision_counts[MAX_UNITS];
static float reward_sums[MAX_UNITS];
static MetricMarks marks[MAX_UNITS];

// `rollout_open_file` turns the recording on: it creates the rollout file `path`. It returns
// false when the file cannot be created.
bool rollout_open_file(const char *path) {
    rollout_file = fopen(path, "wb");
    return rollout_file != NULL;
}


// `rollout_close_file` closes the rollout file, if open, and turns the recording off.
void rollout_close_file(void) {
    if (rollout_file)
        fclose(rollout_file);
    rollout_file = NULL;
}


// `measure_way_left` returns the length of the way left from `unit` to its parking position:
// the field distance from the unit minus the field distance from the parking position, plus
// the straight distance between them. It returns 0 when the squad has no field.
static float measure_way_left(const Unit *unit) {
    const DistanceField *field = neural_find_squad_field(&sim_squads[unit->squad_index]);
    if (!field)
        return 0;
    float from_unit = neural_get_field_meters(field, unit->position);
    float from_parking = neural_get_field_meters(field, unit->parking_position);
    float straight = len(sub(unit->parking_position, unit->position));
    return from_unit - from_parking + straight;
}


// `read_marks` reads the metrics of `unit` at this tick. The way left is measured only for a
// driven unit, and is 0 for others.
static MetricMarks read_marks(const Unit *unit, bool is_driven_unit) {
    return (MetricMarks){
        .top_speed_seconds = unit->top_speed_seconds,
        .way_left_meters = is_driven_unit ? measure_way_left(unit) : 0,
        .terrain_slide_count = unit->terrain_slide_count,
        .in_terrain_seconds = unit->in_terrain_seconds,
        .stop_count = unit->stop_count,
        .turn_on_spot_seconds = unit->turn_on_spot_seconds,
        .bump_count = unit->own_bump_count + unit->other_bump_count,
    };
}


// `rollout_begin_run` starts the recording of the run `new_run_index`, with no trajectory open.
// Decisions made before the run starts do not count as new.
void rollout_begin_run(int new_run_index) {
    run_index = new_run_index;
    memset(is_trajectory_open, 0, sizeof is_trajectory_open);
    memset(was_driven, 0, sizeof was_driven);
    memset(reward_sums, 0, sizeof reward_sums);
    for (int unit_index = 0; unit_index < MAX_UNITS; unit_index++)
        seen_decision_counts[unit_index] = neural_decision_counts[unit_index];
}


// `is_driven` tells whether the network drives `unit` at this tick: its squad is busy with an
// order, and the unit moves on its own without a target unit.
static bool is_driven(const Unit *unit) {
    const Squad *squad = &sim_squads[unit->squad_index];
    bool is_free = !unit->is_stopped && !unit->is_carried;
    bool has_no_target = unit->target_unit_index == NO_TARGET_UNIT;
    return neural_is_pathing_active() && sim_is_squad_busy(squad) && is_free && has_no_target;
}


// `measure_tick_reward` returns the reward of `unit` for one tick, from the metric values
// `before` and `now` and from the distance of the unit to its formation slot.
static float measure_tick_reward(const Unit *unit, const MetricMarks *before,
                                 const MetricMarks *now) {
    float max_progress = MAX_PROGRESS_SPEED_SHARE * unit->top_speed * sim_tick_seconds;
    float drop = before->way_left_meters - now->way_left_meters;
    float progress = clamp_float(drop, -max_progress, max_progress);

    // The slot cost starts past `SLOT_FREE_METERS` and stops growing at
    // `MAX_SLOT_EXCESS_METERS` beyond it.
    V2 slot_position = neural_find_formation_slot(unit);
    float slot_distance = len(sub(slot_position, unit->position));
    float slot_excess = clamp_float(slot_distance - SLOT_FREE_METERS, 0, MAX_SLOT_EXCESS_METERS);
    float slot_cost = SLOT_COST * sim_tick_seconds * slot_excess / SLOT_SCALE_METERS;

    // The progress counts in seconds at top speed. This unit weighs slow and fast units alike.
    float top_seconds = now->top_speed_seconds - before->top_speed_seconds;
    float reward = TOP_SPEED_REWARD * top_seconds;
    reward += PROGRESS_REWARD * progress / unit->top_speed;
    reward -= TIME_COST * sim_tick_seconds;
    reward -= slot_cost;
    reward -= SLIDE_COST * (float)(now->terrain_slide_count - before->terrain_slide_count);
    reward -= IN_TERRAIN_COST * (now->in_terrain_seconds - before->in_terrain_seconds);
    reward -= STOP_COST * (float)(now->stop_count - before->stop_count);
    reward -= TURN_ON_SPOT_COST * (now->turn_on_spot_seconds - before->turn_on_spot_seconds);
    reward -= BUMP_COST * (float)(now->bump_count - before->bump_count);
    return reward;
}


// `write_record` writes the current network inputs, outputs, and teacher labels of the unit
// `unit_index` with the reward summed since its last record, and clears that sum.
static void write_record(int unit_index, int flags) {
    RolloutRecord record = {
        .unit_key = run_index * MAX_UNITS + unit_index,
        .flags = flags,
        .reward = reward_sums[unit_index],
    };
    memcpy(record.inputs, neural_inputs[unit_index], sizeof record.inputs);
    memcpy(record.outputs, neural_outputs[unit_index], sizeof record.outputs);
    memcpy(record.labels, neural_labels[unit_index], sizeof record.labels);
    fwrite(&record, sizeof record, 1, rollout_file);
    reward_sums[unit_index] = 0;
}


// `get_parked_reach` returns the largest distance from its parking position for a stopped
// `unit` to count as parked. With `--neuralpathing`, it follows the reach of the last waypoint
// that stops the unit.
static float get_parked_reach(const Unit *unit) {
    if (switches_is_neural_pathing_on)
        return unit->reach_last + PARKED_SLIDE_METERS;
    return PARKED_REACH_METERS;
}


// `close_trajectory` ends the open trajectory of the unit `unit_index` with a record flagged
// `flags`. A unit that ends stopped at its parking position earns the parked reward.
static void close_trajectory(int unit_index, int flags) {
    const Unit *unit = &sim_units[unit_index];
    float parking_error = len(sub(unit->parking_position, unit->position));
    bool is_parked = unit->is_stopped && parking_error < get_parked_reach(unit);
    if (flags == ROLLOUT_TERMINAL && is_parked)
        reward_sums[unit_index] += PARKED_REWARD;
    write_record(unit_index, flags);
    is_trajectory_open[unit_index] = false;
}


// `rollout_record_tick` updates the trajectories of all units after a tick. It adds the tick
// reward of each driven unit, writes a record at each new decision, and ends the trajectory
// of a unit that the network no longer drives.
void rollout_record_tick(void) {
    if (!rollout_file)
        return;
    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++) {
        Unit *unit = &sim_units[unit_index];
        bool is_open = is_trajectory_open[unit_index];
        bool is_driven_unit = is_driven(unit);
        MetricMarks now = read_marks(unit, is_driven_unit);
        bool was_driven_unit = was_driven[unit_index];
        was_driven[unit_index] = is_driven_unit;
        if (!is_driven_unit) {
            if (is_open)
                close_trajectory(unit_index, ROLLOUT_TERMINAL);
            marks[unit_index] = now;
            continue;
        }

        // The first driven tick earns no reward. The marks of the tick before hold a way left
        // of 0; a reward from them would count the whole way as negative progress.
        float tick_reward = 0;
        if (was_driven_unit)
            tick_reward = measure_tick_reward(unit, &marks[unit_index], &now);
        marks[unit_index] = now;

        // Between decisions, the tick reward goes to the last decision. At a new decision, the
        // record closes the reward sum of the last decision, and the reward of this tick goes
        // to the new one.
        bool has_decided = neural_decision_counts[unit_index] != seen_decision_counts[unit_index];
        seen_decision_counts[unit_index] = neural_decision_counts[unit_index];
        if (!has_decided) {
            if (is_open)
                reward_sums[unit_index] += tick_reward;
            continue;
        }
        int flags = is_open ? 0 : ROLLOUT_FIRST;
        write_record(unit_index, flags);
        is_trajectory_open[unit_index] = true;
        reward_sums[unit_index] = tick_reward;
    }
}


// `rollout_end_run` ends the open trajectories at the end of a run as truncated.
void rollout_end_run(void) {
    if (!rollout_file)
        return;
    for (int unit_index = 0; unit_index < sim_unit_count; unit_index++) {
        if (!is_trajectory_open[unit_index])
            continue;

        // The inputs of the final state are built again. For a truncated trajectory, the
        // training estimates the value of this state; a terminal record needs no value and
        // keeps the inputs of the last decision.
        neural_build_inputs(unit_index, neural_inputs[unit_index]);
        close_trajectory(unit_index, ROLLOUT_TRUNCATED);
    }
}
