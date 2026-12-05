// Neural pathing: a small neural network drives each squad member in place of the hand-made
// formation steering. At each decision, it maps the inputs of one unit to a target speed and a
// target direction. The throttle and the steering follow these targets in every frame until the
// next decision. The network layout matches the training model that produces the weights file.
#ifndef NEURAL_H
#define NEURAL_H

#include "sim.h"

// Sizes of the input groups, in their order in the input vector. The training model repeats
// them, and `neural_load_weights()` rejects a weights file with other layer sizes.
#define NEURAL_OWN_INPUT_COUNT 7          // motion and unit type of the unit itself
#define NEURAL_GOAL_INPUT_COUNT 12        // way to the destination, final parking position
#define NEURAL_SQUAD_INPUT_COUNT 9        // squad center, motion, spread, formation slot
#define NEURAL_RAY_COUNT 16               // terrain rays, evenly spaced around the unit
#define NEURAL_TERRAIN_INPUT_COUNT (NEURAL_RAY_COUNT + 1)        // rays, then the unit clearance
#define NEURAL_NEIGHBOR_COUNT 8                  // nearest units described in the inputs
#define NEURAL_NEIGHBOR_INPUT_COUNT 9            // inputs for each nearest unit
#define NEURAL_OTHER_SQUAD_COUNT 4               // nearest other squads described in the inputs
#define NEURAL_OTHER_SQUAD_INPUT_COUNT 19        // inputs for each other squad
#define NEURAL_INPUT_COUNT                                                                        \
    (NEURAL_OWN_INPUT_COUNT + NEURAL_GOAL_INPUT_COUNT + NEURAL_SQUAD_INPUT_COUNT +                \
     NEURAL_TERRAIN_INPUT_COUNT + NEURAL_NEIGHBOR_COUNT * NEURAL_NEIGHBOR_INPUT_COUNT +           \
     NEURAL_OTHER_SQUAD_COUNT * NEURAL_OTHER_SQUAD_INPUT_COUNT)
#define NEURAL_HIDDEN_COUNT 192        // neurons in each of the two hidden layers

// The raw outputs `u` set the target speed to `(1 + tanh(u[0])) / 2` of the top speed, and the
// target direction to the heading turned toward the unit's right side by `PI * tanh(u[1])`.
#define NEURAL_OUTPUT_COUNT 2
#define DEFAULT_NEURAL_DECISION_FRAMES 7        // frames between two decisions of a unit

// Frames between two decisions of a unit (`--neuralframes`); values below 1 count as 1.
extern int neural_decision_frames;
// When on (`--neuralsample`), each decision adds random noise to the network outputs. Training
// runs use it to try actions that differ from the mean outputs of the network.
extern bool neural_is_sampling_on;
// State of the random generator for the sampling noise, seeded for each training run.
extern unsigned neural_random_state;

// Teacher modes (`--neuralteacher`). The teacher is the hand-made formation steering; at each
// decision, it labels the inputs with its own target speed and direction.
//   NEURAL_TEACHER_OFF     the network drives, and no labels are recorded.
//   NEURAL_TEACHER_DRIVES  the teacher drives, and the network does not run.
//   NEURAL_TEACHER_LABELS  the network drives, and the teacher only labels its decisions.
// Both teacher modes keep the hand-made route planning (`neural_is_hand_made_planning_active()`).
enum {
    NEURAL_TEACHER_OFF,
    NEURAL_TEACHER_DRIVES,
    NEURAL_TEACHER_LABELS,
};
extern int neural_teacher_mode;

// Latest decision of each unit, indexed by unit index. Training runs save it to a rollout
// file. The outputs are the raw `u` values, after any sampling noise, and stay zero while the
// teacher drives. The labels are the teacher's speed share (0..1) and turn share (-1..1). Each
// decision increments the unit's decision count. The count tells the rollout writer that the
// arrays hold a new decision.
extern float neural_inputs[MAX_UNITS][NEURAL_INPUT_COUNT];
extern float neural_outputs[MAX_UNITS][NEURAL_OUTPUT_COUNT];
extern float neural_labels[MAX_UNITS][NEURAL_OUTPUT_COUNT];
extern int neural_decision_counts[MAX_UNITS];

// `neural_load_weights` reads the network weights from the file `path`. It returns false, and
// neural pathing stays inactive, when the file is missing or short, or when its format version
// or layer sizes differ from the ones above.
bool neural_load_weights(const char *path);
// `neural_is_pathing_active` tells whether neural pathing is on (`--neuralpathing`) and has
// loaded weights.
bool neural_is_pathing_active(void);

// `neural_is_planning_active` tells whether squads plan their moves for neural pathing. This
// planning needs neural pathing to be active and the teacher to be off.
// `neural_is_hand_made_planning_active` tells whether the hand-made formation planning runs
// instead.
bool neural_is_planning_active(void);
bool neural_is_hand_made_planning_active(void);

// `neural_run_net` computes the `NEURAL_OUTPUT_COUNT` raw outputs from `NEURAL_INPUT_COUNT`
// inputs. It needs loaded weights.
void neural_run_net(const float *inputs, float *outputs);
// `neural_add_sampling_noise` adds normal noise to each output, with the standard deviation that
// the weights file stores for that output. It advances `neural_random_state`.
void neural_add_sampling_noise(float *outputs);

// `neural_reset_pathing` clears the decision state of all units and forgets the distance
// fields. Call it at the start of each run.
void neural_reset_pathing(void);
// `neural_count_frame` advances the frame count that spaces decisions. Call it once per frame.
void neural_count_frame(void);

// `neural_build_inputs` fills `inputs` with the `NEURAL_INPUT_COUNT` inputs of unit
// `unit_index`. Positions and velocities are in the unit's frame (x to its right, y ahead) and
// scaled to about -1..1.
void neural_build_inputs(int unit_index, float *inputs);

// `neural_find_formation_slot` returns the place of `unit` in the formation of its squad: the
// final parking layout, centered on the squad and turned toward its way ahead. Over the last
// 40 m of the way, the slot moves to the unit's final parking position.
V2 neural_find_formation_slot(const Unit *unit);

// `neural_drive_with_pathing` drives unit `unit_index` for one frame: it makes a decision when
// one is due, sets the throttle, and returns the steering input as `formation_steer_toward()`
// does.
float neural_drive_with_pathing(int unit_index);

// `neural_record_teacher_decision` records the inputs and teacher labels of unit `unit_index`
// when its decision is due. Use it in `NEURAL_TEACHER_DRIVES` mode, where the teacher drives the
// unit.
void neural_record_teacher_decision(int unit_index);

#endif
