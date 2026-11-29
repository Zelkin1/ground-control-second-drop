#include "neural.h"
#include "distance_field.h"
#include "formation.h"

int neural_decision_frames = DEFAULT_NEURAL_DECISION_FRAMES;
bool is_neural_sampling_on = false;
unsigned neural_random_state = 1;
int neural_teacher_mode = NEURAL_TEACHER_OFF;
float neural_inputs[MAX_UNITS][NEURAL_INPUT_COUNT];
float neural_outputs[MAX_UNITS][NEURAL_OUTPUT_COUNT];
float neural_labels[MAX_UNITS][NEURAL_OUTPUT_COUNT];
int neural_decision_counts[MAX_UNITS];

// Frames counted by `count_neural_frame()`. `reset_neural_pathing()` does not reset it.
static unsigned frame_count;
// Order time of the squad order for which each unit made its last decision. Another order
// time means a new order, which needs a decision at once.
static float decision_order_seconds[MAX_UNITS];


// `is_neural_planning_active` leaves the planning to the hand-made formation code in both
// teacher modes. The teacher labels come from `drive_by_hand()` in steering.c, which needs the
// hand-made planning state: set-up, anchor, coordination, and re-routes.
bool is_neural_planning_active(void) {
    return is_neural_pathing_active() && neural_teacher_mode == NEURAL_TEACHER_OFF;
}


// `is_hand_made_planning_active` needs formation mode and no neural planning.
bool is_hand_made_planning_active(void) {
    return is_formation_mode() && !is_neural_planning_active();
}


// `reset_neural_pathing` sets the recorded order times to `NOT_STARTED_SECONDS`, which makes
// the first order of each unit trigger a decision at once, and forgets the distance fields.
void reset_neural_pathing(void) {
    for (int unit_index = 0; unit_index < MAX_UNITS; unit_index++)
        decision_order_seconds[unit_index] = NOT_STARTED_SECONDS;
    forget_distance_fields();
}


// `count_neural_frame` advances the frame count that `is_neural_decision_due()` reads.
void count_neural_frame(void) {
    frame_count++;
}


// `is_neural_decision_due` tells whether unit `unit_index` decides in this frame: at once after
// a new squad order, and otherwise every `neural_decision_frames` frames. Adding the unit index
// staggers the units over the frames. TODO: confirm the reason for staggering (spreading the
// network cost over frames?).
static bool is_neural_decision_due(int unit_index) {
    const Unit *unit = &units[unit_index];
    const Squad *squad = &squads[unit->squad_index];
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
    const Unit *unit = &units[unit_index];
    decision_order_seconds[unit_index] = squads[unit->squad_index].order_time_seconds;
    build_neural_inputs(unit_index, neural_inputs[unit_index]);
    if (neural_teacher_mode != NEURAL_TEACHER_OFF)
        compute_teacher_label(unit_index, neural_labels[unit_index]);
    neural_decision_counts[unit_index]++;
}


// `record_teacher_decision` records decisions in the same frames as the network would make
// them while it drives.
void record_teacher_decision(int unit_index) {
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
    Unit *unit = &units[unit_index];
    float *inputs = neural_inputs[unit_index];
    float *outputs = neural_outputs[unit_index];
    record_decision_inputs(unit_index);
    run_neural_net(inputs, outputs);
    if (is_neural_sampling_on)
        add_sampling_noise(outputs);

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
    if (squads[unit->squad_index].state != SQUAD_MOVING)
        return true;

    // `--neuralgamereach` stops as the base game does on its last waypoint: within `reach_last`
    // at any speed. Otherwise, the unit must also be close and slow, as in the mod.
    float parking_distance = len(sub(unit->parking_position, unit->position));
    if (is_neural_game_reach_on)
        return parking_distance <= unit->reach_last;
    return parking_distance < END_STOP_REACH_METERS && len(unit->velocity) < PARKING_SPEED;
}


// `drive_with_neural_pathing` steers a unit that has stopped toward its facing. A driving unit
// follows the target speed and direction of its latest decision.
float drive_with_neural_pathing(int unit_index) {
    Unit *unit = &units[unit_index];
    if (is_at_parking_stop(unit)) {
        unit->is_stopped = true;
        return steer_to(unit, unit->facing);
    }

    if (is_neural_decision_due(unit_index))
        decide_targets(unit_index);
    accelerate_toward_speed(unit, unit->target_speed, FORM_SPEED_TIME_CONSTANT_SECONDS);
    return steer_toward(unit, unit->target_direction);
}
