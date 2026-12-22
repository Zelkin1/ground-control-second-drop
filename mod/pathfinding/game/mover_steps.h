// This header declares the steps of the base game mover (mover_steps.cpp) that the formation and
// neural driving reuse: steering, acceleration, and the path search of one unit.
#pragma once

#include <optional>
#include <span>

#include "sim.h"

namespace mover {

// `mover::steerTo` returns the steering toward `direction`, from -1 (full left turn) to 1 (full
// right turn): full when `direction` points behind the unit, less the closer it points ahead.
float steerTo(const sim::Unit_ &Unit, V2 direction);

// `mover::accelerate` adds `throttle` (0 to 1) times the acceleration over one tick, along
// `direction`, the drive direction from `sim::getDriveDirection`.
void accelerate(sim::Unit_ &Unit, V2 direction, float throttle);

// `mover::accelerateTowardSpeed` picks the throttle that brings the speed along the drive
// direction to `targetSpeed` in about `timeConstantSec`, with friction; it never brakes.
void accelerateTowardSpeed(sim::Unit_ &Unit, float targetSpeed, float timeConstantSec);

// `mover::getCornerGap` returns the gap that the path search keeps from corners of blocking
// terrain for this unit: its diameter.
float getCornerGap(const sim::Unit_ &Unit);

// `mover::searchForwardThenBackward` searches a path forward, then, when none is found, backward,
// each in `budget` expansions. Returns the count of x, y pairs that fit in `points`, or nothing.
[[nodiscard]] std::optional<int> searchForwardThenBackward(V2 from,
                                                           V2 to,
                                                           int terrainClass,
                                                           float gap,
                                                           float tolerance,
                                                           int budget,
                                                           std::span<float> points);

// `mover::searchPath` runs `mover::searchForwardThenBackward` for `Unit` to `destination`, around
// parked squads, with the unit's terrain class and corner gap.
[[nodiscard]] std::optional<int> searchPath(const sim::Unit_ &Unit,
                                            V2 destination,
                                            float tolerance,
                                            int budget,
                                            std::span<float> points);

}
