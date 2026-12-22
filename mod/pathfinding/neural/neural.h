// Neural pathing: a small neural network drives each squad member in place of the hand-made
// formation steering. At each decision, it maps the inputs of one unit to a target speed and a
// target direction. The throttle and the steering follow these targets in every frame until the
// next decision. The network layout matches the training model that produces the weights file.
#pragma once

#include <span>

#include "sim.h"

namespace neural {

// Input groups in the sequence of the input vector; the training model must repeat their sizes.
constexpr int ownInputCount = 7;          // motion and unit type of the unit itself
constexpr int goalInputCount = 12;        // way to the destination, final parking position
constexpr int squadInputCount = 9;        // center, motion, spread, unit count, top speed, slot
constexpr int rayCount = 16;              // terrain rays, evenly spaced around the unit
constexpr int terrainInputCount = rayCount + 1;        // rays, then the unit clearance
constexpr int neighborCount = 8;                       // nearest units described in the inputs
constexpr int neighborInputCount = 9;                  // inputs for each nearest unit
constexpr int otherSquadCount = 4;              // nearest other squads described in the inputs
constexpr int otherSquadInputCount = 19;        // inputs for each other squad

constexpr int inputCount = ownInputCount + goalInputCount + squadInputCount + terrainInputCount +
                           neighborCount * neighborInputCount +
                           otherSquadCount * otherSquadInputCount;

constexpr int outputCount = 2;        // target speed, then turn from the heading to the right

// The teacher, the hand-made steering, labels decisions with its own targets (`--neuralteacher`).
enum class TeacherMode {
    OFF,           // the network drives, and no labels are recorded
    DRIVES,        // the teacher drives, and the network does not run
    LABELS,        // the network drives, and the teacher only labels its decisions
};

// Frames between two decisions of a unit (`--neuralframes`); values below 1 count as 1.
extern int FramesPerDecision;
// Frames that space the decisions; the caller adds 1 per frame, and runs never reset it.
extern int FrameCount;
// When on, noise is added to the outputs, so that training tries other actions (`--neuralsample`).
extern bool IsSamplingOn;
// State of the random generator for the sampling noise, seeded for each training run.
extern uint32_t RandomState;
extern TeacherMode ActiveTeacherMode;
// Inputs of the latest decision of each unit; training runs save each decision to a rollout file.
extern float UnitsDecisionInputs[sim::maxUnits][inputCount];
// Raw network outputs of that decision, with any sampling noise; zero while the teacher drives.
extern float UnitsDecisionOutputs[sim::maxUnits][outputCount];
// Teacher labels of that decision: fraction of the top speed (0..1), then turn over `pi` (-1..1).
extern float UnitsDecisionLabels[sim::maxUnits][outputCount];
// Decisions made by each unit; the rollout writer finds a new decision by a changed count.
extern int UnitsDecisionCount[sim::maxUnits];

// `neural::loadWeights` reads the network weights from `filePath`. It returns false, and neural
// pathing is inactive, when the file is missing or short, or its version or layer sizes differ.
[[nodiscard]] bool loadWeights(const char *filePath);

// `neural::isPathingActive` tells whether neural pathing is on (`--neuralpathing`) and has
// loaded weights.
bool isPathingActive();

// `neural::isPlanningActive` tells whether squads plan for neural pathing: it is active, and the
// teacher is off, because the teacher needs the state of the hand-made planning.
bool isPlanningActive();

// `neural::isHandMadePlanningActive` tells whether the hand-made formation planning runs: in the
// formation modes, unless squads plan for neural pathing.
bool isHandMadePlanningActive();

// `neural::runNetwork` computes the raw outputs with the loaded weights. With `isSampling`, it
// adds normal noise from `neural::RandomState`, with the standard deviation stored for each
// output.
void runNetwork(std::span<const float, inputCount> inputs,
                std::span<float, outputCount> outputs,
                bool isSampling);

// `neural::resetPathing` makes a decision due at the next order of each unit, and forgets the
// distance fields. Call it at the start of each run.
void resetPathing();

// `neural::buildInputs` fills `inputs` with the inputs of unit `index`, scaled to about -1..1.
// Positions and velocities are in the unit's reference frame: x toward its right side, y ahead.
void buildInputs(int index, std::span<float, inputCount> inputs);

// `neural::getMemberCenter` returns the mean position of the squad members, or of their final
// parking positions when `isAtParkingPositions`. The squad must have members.
V2 getMemberCenter(const sim::Squad_ &Squad, bool isAtParkingPositions);

// `neural::findSlotNearCenter` returns the slot of `Unit` in the parking layout moved to `center`
// and turned along the way. Over the final 40 m, the slot blends into the parking position.
V2 findSlotNearCenter(const sim::Unit_ &Unit, V2 center);

// `neural::driveWithPathing` drives unit `index` for one frame: it runs the network when a
// decision is due, sets the throttle, and returns the steering command.
float driveWithPathing(int index);

// `neural::recordTeacherDecision` records the inputs and teacher labels of unit `index` when its
// decision is due, in `TeacherMode::DRIVES`, where the teacher drives the unit.
void recordTeacherDecision(int index);

}
