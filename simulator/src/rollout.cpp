// This file writes rollout files for the training of the neural pathing (`--rollout`). For
// each unit that the network drives, `rollout::recordTick()` writes one record per network
// decision, with its inputs and outputs and the reward earned since the decision before it.
// The training scripts in `simulator/training` read the file; see `read_rollouts()` in
// `neural_model.py`.

#include <cstdio>
#include <cstring>

#include "sim.h"
#include "simulator.h"
#include "neural.h"
#include "distance_field.h"

using namespace std;

namespace {

// Record flags; they must match `rolloutFirst`, `rolloutTerminal`, and `rolloutTruncated` in
// `simulator/training/neural_model.py`. A trajectory starts at a record with `rolloutFirst`
// and ends at a record with one of the other two. The end record holds no decision.
constexpr int rolloutFirst = 1;
constexpr int rolloutTerminal = 2;         // the network stopped driving the unit
constexpr int rolloutTruncated = 4;        // the run ended while the network drove the unit
// Reward terms, per second, per event, or per meter as named. The bump and turn-on-the-spot
// costs are the highest; these behaviors are to be avoided more than the others. TODO: confirm
// how the other weights were chosen.
constexpr float topSpeedReward = 1.0f;        // per second at top speed
// Per second at top speed toward the parking position.
constexpr float progressReward = 1.0f;
constexpr float maxSlotExcessM = 20.0f;
constexpr float slotScaleM = 5.0f;
constexpr float slotFreeM = 3.0f;             // distance from the formation slot without cost
constexpr float slotCost = 1.0f;              // per second and per `slotScaleM` off the slot
constexpr float timeCost = 1.0f;              // per second
constexpr float stopCost = 2.0f;              // per stop
constexpr float bumpCost = 5.0f;              // per bump into another unit
constexpr float slideCost = 1.0f;             // per slide along terrain
constexpr float inTerrainCost = 2.0f;         // per second with the body in blocking terrain
constexpr float turnOnSpotCost = 3.0f;        // per second
constexpr float parkedReward = 5.0f;          // once, for a unit stopped at its parking position
constexpr float parkedReachM = 2.0f;
// Added to the game reach; TODO: confirm the reason.
constexpr float parkedSlideM = 1.0f;
// Limit of the progress in one tick, as a share of the distance at top speed. TODO: confirm
// which jumps in the field distance it guards against.
constexpr float maxProgressSpeedShare = 2.0f;

// `RolloutRecord` is one record of the rollout file. Its layout must match `RECORD_DTYPE` in
// `simulator/training/neural_model.py`. `unit_key` tells apart the units of all runs in one
// file, and `labels` holds the decision of the hand-made driving for imitation training.
struct RolloutRecord {
    int unit_key;
    int flags;
    float reward;
    float inputs[neural::inputCount];
    float outputs[neural::outputCount];
    float labels[neural::outputCount];
};

// `MetricMarks` holds the values of the unit metrics at one tick. The reward of a tick comes
// from the change of each value since the tick before.
struct MetricMarks {
    int stop_count;
    int bump_count;
    float way_left_m;
    float top_speed_sec;
    float in_terrain_sec;
    float turn_on_spot_sec;
    int terrain_slide_count;
};

struct UnitRollout {
    bool is_trajectory_open = false;
    bool was_driven = false;
    // Decision count at the last tick; a change in the count reveals a new decision.
    int seen_decision_count = 0;
    float reward_sum = 0;        // reward since the last record
};

int run_index;
constinit UnitRollout unit_rollouts[sim::maxUnits];          // by unit index
constinit MetricMarks unit_marks[sim::maxUnits] = {};        // marks of the tick before, by unit


// `measureWayLeft` returns the way left from `unit` to its parking position, 0 without a field:
// the field distance of the unit minus that of the parking position, plus the straight distance.
float measureWayLeft(const sim::Unit_ &unit) {
    const neural::DistanceField_ *p_Field = neural::findSquadField(sim::Squads[unit.squadIndex]);
    if (!p_Field)
        return 0;
    float from_unit = neural::getRemainingM(*p_Field, unit.position);
    float from_parking = neural::getRemainingM(*p_Field, unit.parkingPosition);
    float straight = vecLen(vecSub(unit.parkingPosition, unit.position));
    return from_unit - from_parking + straight;
}


// `isDriven` tells whether the network drives `unit` at this tick: its squad is busy with an
// order, and the unit moves on its own without a target unit.
bool isDriven(const sim::Unit_ &unit) {
    const sim::Squad_ &squad = sim::Squads[unit.squadIndex];
    bool is_free = !unit.isStopped && !unit.isCarried;
    bool has_no_target = unit.targetUnitIndex == sim::noTargetUnit;
    return neural::isPathingActive() && sim::isSquadBusy(squad) && is_free && has_no_target;
}


// `measureTickReward` returns the reward of `unit` for one tick, from the metric values
// `before` and `now` and from the distance of the unit to its formation slot.
float measureTickReward(const sim::Unit_ &unit,
                        const MetricMarks &before,
                        const MetricMarks &now) {
    float max_progress = maxProgressSpeedShare * unit.topSpeed * sim::TickSec;
    float drop = before.way_left_m - now.way_left_m;
    float progress = clampFloat(drop, -max_progress, max_progress);

    // The slot cost starts past `slotFreeM` and stops growing at
    // `maxSlotExcessM` beyond it.
    const sim::Squad_ &squad = sim::Squads[unit.squadIndex];
    V2 center = neural::getMemberCenter(squad, false);
    V2 slot_position = neural::findSlotNearCenter(unit, center);
    float slot_distance = vecLen(vecSub(slot_position, unit.position));
    float slot_excess = clampFloat(slot_distance - slotFreeM, 0, maxSlotExcessM);
    float slot_cost = slotCost * sim::TickSec * slot_excess / slotScaleM;

    // The progress counts in seconds at top speed. This unit weighs slow and fast units alike.
    float top_sec = now.top_speed_sec - before.top_speed_sec;
    float reward = topSpeedReward * top_sec;
    reward += progressReward * progress / unit.topSpeed;
    reward -= timeCost * sim::TickSec;
    reward -= slot_cost;
    reward -= slideCost * (now.terrain_slide_count - before.terrain_slide_count);
    reward -= inTerrainCost * (now.in_terrain_sec - before.in_terrain_sec);
    reward -= stopCost * (now.stop_count - before.stop_count);
    reward -= turnOnSpotCost * (now.turn_on_spot_sec - before.turn_on_spot_sec);
    reward -= bumpCost * (now.bump_count - before.bump_count);
    return reward;
}


// `writeRecord` writes to `p_File` the current network inputs, outputs, and teacher labels of the
// unit `index` in the run `run`, with the reward summed in `rollout` since its last record.
void writeRecord(FILE *p_File, int index, int flags, int run, UnitRollout &rollout) {
    RolloutRecord record = {
        .unit_key = run * sim::maxUnits + index,
        .flags = flags,
        .reward = rollout.reward_sum,
        .inputs = {},
        .outputs = {},
        .labels = {},
    };
    memcpy(record.inputs, neural::UnitsDecisionInputs[index], sizeof record.inputs);
    memcpy(record.outputs, neural::UnitsDecisionOutputs[index], sizeof record.outputs);
    memcpy(record.labels, neural::UnitsDecisionLabels[index], sizeof record.labels);
    fwrite(&record, sizeof record, 1, p_File);
    rollout.reward_sum = 0;
}


// `getParkedReach` returns the largest distance from its parking position at which a stopped
// `unit` counts as parked; with `--neuralpathing`, the reach of the stopping last waypoint.
float getParkedReach(const sim::Unit_ &unit) {
    if (switches::IsNeuralPathingOn)
        return unit.reachLast + parkedSlideM;
    return parkedReachM;
}


// `closeTrajectory` ends the open trajectory in `rollout` of the unit `index` in the run `run`,
// with a record flagged `flags`, written to `p_File`.
void closeTrajectory(FILE *p_File, int index, int flags, int run, UnitRollout &rollout) {
    // A unit that ends stopped at its parking position earns the parked reward.
    const sim::Unit_ &unit = sim::Units[index];
    float error = vecLen(vecSub(unit.parkingPosition, unit.position));
    bool is_parked = unit.isStopped && error < getParkedReach(unit);
    if (flags == rolloutTerminal && is_parked)
        rollout.reward_sum += parkedReward;
    writeRecord(p_File, index, flags, run, rollout);
    rollout.is_trajectory_open = false;
}

}        // --------------------- END namespace ---------------------


// `rollout::beginRun` starts the recording of the run `new_run_index`, with no trajectory open.
// Decisions made before the run starts do not count as new.
void rollout::beginRun(int new_run_index) {
    run_index = new_run_index;
    for (UnitRollout &rollout : unit_rollouts) {
        rollout.is_trajectory_open = false;
        rollout.was_driven = false;
        rollout.reward_sum = 0;
    }
    for (int i = 0; i < sim::maxUnits; i++) {
        unit_rollouts[i].seen_decision_count = neural::UnitsDecisionCount[i];
    }
}


// `rollout::recordTick` adds the tick reward of each driven unit, writes a record at each new
// decision, and ends the trajectory of each unit that the network no longer drives.
void rollout::recordTick(FILE *p_File) {
    if (!p_File)
        return;
    for (int i = 0; i < sim::UnitCount; i++) {
        sim::Unit_ &unit = sim::Units[i];
        bool is_open = unit_rollouts[i].is_trajectory_open;
        bool is_driven_unit = isDriven(unit);
        MetricMarks now = MetricMarks{
            .stop_count = unit.stopCount,
            .bump_count = unit.ownBumpCount + unit.otherBumpCount,
            .way_left_m = is_driven_unit ? measureWayLeft(unit) : 0,
            .top_speed_sec = unit.topSpeedSec,
            .in_terrain_sec = unit.inTerrainSec,
            .turn_on_spot_sec = unit.turnOnSpotSec,
            .terrain_slide_count = unit.terrainSlideCount,
        };
        bool was_driven_unit = unit_rollouts[i].was_driven;
        unit_rollouts[i].was_driven = is_driven_unit;
        if (!is_driven_unit) {
            if (is_open)
                closeTrajectory(p_File, i, rolloutTerminal, run_index, unit_rollouts[i]);
            unit_marks[i] = now;
            continue;
        }
        // The first driven tick earns no reward. The marks of the tick before hold a way left
        // of 0; a reward from them would count the whole way as negative progress.
        float reward = 0;
        if (was_driven_unit)
            reward = measureTickReward(unit, unit_marks[i], now);
        unit_marks[i] = now;

        // The tick reward goes to the most recent decision; a new decision's record closes the
        // reward sum of the one before, and the current tick reward goes to the new one.
        bool has_decided = neural::UnitsDecisionCount[i] != unit_rollouts[i].seen_decision_count;
        unit_rollouts[i].seen_decision_count = neural::UnitsDecisionCount[i];
        if (!has_decided) {
            if (is_open)
                unit_rollouts[i].reward_sum += reward;
            continue;
        }
        int flags = is_open ? 0 : rolloutFirst;
        writeRecord(p_File, i, flags, run_index, unit_rollouts[i]);
        unit_rollouts[i].is_trajectory_open = true;
        unit_rollouts[i].reward_sum = reward;
    }
}


// `rollout::endRun` ends the open trajectories at the end of a run as truncated.
void rollout::endRun(FILE *p_File) {
    if (!p_File)
        return;
    for (int i = 0; i < sim::UnitCount; i++) {
        if (!unit_rollouts[i].is_trajectory_open)
            continue;

        // The final state inputs are built again, because the training estimates the value of a
        // truncated trajectory's final state; a terminal record holds the final decision inputs.
        neural::buildInputs(i, neural::UnitsDecisionInputs[i]);
        closeTrajectory(p_File, i, rolloutTruncated, run_index, unit_rollouts[i]);
    }
}
