#include "neural.h"
#include "distance_field.h"
#include "formation.h"

int neural_decision_frames = DEFAULT_NEURAL_DECISION_FRAMES;
bool neural_is_sampling_on = false;
unsigned neural_random_state = 1;
int neural_teacher_mode = NEURAL_TEACHER_OFF;
float neural_inputs[MAX_UNITS][NEURAL_INPUT_COUNT];
float neural_outputs[MAX_UNITS][NEURAL_OUTPUT_COUNT];
float neural_labels[MAX_UNITS][NEURAL_OUTPUT_COUNT];
int neural_decision_counts[MAX_UNITS];

// Frames counted by `neural_count_frame()`. `neural_reset_pathing()` does not reset it.
static unsigned frame_count;
// Order time of the squad order at the last decision of each unit. Another order time means a
// new order, and a new order needs a decision at once.
static float decision_order_seconds[MAX_UNITS];


// `neural_is_planning_active` leaves the planning to the hand-made formation code in both
// teacher modes. The teacher labels come from `drive_by_hand()` in steering.c, and this driver
// needs the hand-made planning state: set-up, anchor, coordination, and re-routes.
bool neural_is_planning_active(void) {
    return neural_is_pathing_active() && neural_teacher_mode == NEURAL_TEACHER_OFF;
}


// `neural_is_hand_made_planning_active` needs formation mode and no neural planning.
bool neural_is_hand_made_planning_active(void) {
    return sim_is_formation_mode() && !neural_is_planning_active();
}


// `neural_reset_pathing` sets the recorded order times to `NOT_STARTED_SECONDS` and forgets the
// distance fields. The first order of each unit then triggers a decision at once.
void neural_reset_pathing(void) {
    for (int unit_index = 0; unit_index < MAX_UNITS; unit_index++)
        decision_order_seconds[unit_index] = NOT_STARTED_SECONDS;
    neural_forget_distance_fields();
}


// `neural_count_frame` advances the frame count that `is_neural_decision_due()` reads.
void neural_count_frame(void) {
    frame_count++;
}


// `is_neural_decision_due` tells whether unit `unit_index` decides in this frame: at once after
// a new squad order, and otherwise every `neural_decision_frames` frames. Adding the unit index
// staggers the units over the frames. TODO: confirm the reason for staggering (spreading the
// network cost over frames?).
static bool is_neural_decision_due(int unit_index) {
    const Unit *unit = &sim_units[unit_index];
    const Squad *squad = &sim_squads[unit->squad_index];
    bool is_new_order = decision_order_seconds[unit_index] != squad->order_time_seconds;

    // An interval below 1 would make the modulo divide by zero.
    int interval_frames = neural_decision_frames < 1 ? 1 : neural_decision_frames;
    unsigned phase = (frame_count + (unsigned)unit_index) % (unsigned)interval_frames;
    return is_new_order || phase == 0;
}


// `record_decision_inputs` stores the order time of the decision and the inputs of unit
// `unit_index`, and in teacher modes the teacher labels. The decision count tells rollout.c
// that a new decision exists.
static void record_decision_inputs(int unit_index) {
    const Unit *unit = &sim_units[unit_index];
    decision_order_seconds[unit_index] = sim_squads[unit->squad_index].order_time_seconds;
    neural_build_inputs(unit_index, neural_inputs[unit_index]);
    if (neural_teacher_mode != NEURAL_TEACHER_OFF)
        formation_compute_teacher_label(unit_index, neural_labels[unit_index]);
    neural_decision_counts[unit_index]++;
}


// `neural_record_teacher_decision` records decisions in the same frames as the network would make
// them while it drives.
void neural_record_teacher_decision(int unit_index) {
    if (!is_neural_decision_due(unit_index))
        return;
    record_decision_inputs(unit_index);

    // The network did not run; zero outputs keep values of an earlier decision out of the
    // rollout file.
    for (int output_index = 0; output_index < NEURAL_OUTPUT_COUNT; output_index++)
        neural_outputs[unit_index][output_index] = 0;
}


// `decide_targets` runs the network for unit `unit_index` and sets its target speed and target
// direction from the raw outputs.
static void decide_targets(int unit_index) {
    Unit *unit = &sim_units[unit_index];
    float *inputs = neural_inputs[unit_index];
    float *outputs = neural_outputs[unit_index];
    record_decision_inputs(unit_index);
    neural_run_net(inputs, outputs);
    if (neural_is_sampling_on)
        neural_add_sampling_noise(outputs);

    // `tanhf()` bounds the speed share to 0..1 and the turn from the current angle to -PI..PI,
    // as the training maps them. A positive turn goes toward the unit's right side.
    float speed_share = (1 + tanhf(outputs[0])) / 2;
    float turn = PI * tanhf(outputs[1]);
    float direction_angle = unit->angle + turn;
    unit->target_speed = speed_share * unit->top_speed;
    unit->target_direction = v2(sinf(direction_angle), cosf(direction_angle));
}


// `is_at_parking_stop` tells whether `unit` stops: its squad does not move (also while it
// searches its path), or the unit has reached its final parking position.
static bool is_at_parking_stop(const Unit *unit) {
    if (sim_squads[unit->squad_index].state != SQUAD_MOVING)
        return true;

    // The unit stops as the base game does on its last waypoint: within `reach_last` at any
    // speed.
    float parking_distance = len(sub(unit->parking_position, unit->position));
    return parking_distance <= unit->reach_last;
}


// `neural_drive_with_pathing` steers a unit that has stopped toward its facing. A driving unit
// follows the target speed and direction of its latest decision.
float neural_drive_with_pathing(int unit_index) {
    Unit *unit = &sim_units[unit_index];
    if (is_at_parking_stop(unit)) {
        unit->is_stopped = true;
        return mover_steer_to(unit, unit->facing);
    }

    if (is_neural_decision_due(unit_index))
        decide_targets(unit_index);
    mover_accelerate_toward_speed(unit, unit->target_speed, FORM_SPEED_TIME_CONSTANT_SECONDS);
    return formation_steer_toward(unit, unit->target_direction);
}
