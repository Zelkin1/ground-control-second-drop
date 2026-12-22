// Vehicle tracks in the grass (grass_trample.cpp): `grass::noteTrampleFrame` (graphics.h) stamps
// the travel direction of each visible vehicle and hovercraft into a grid of small map cells along
// its path, and the grass build (grass_build.cpp) bends the tufts on these cells toward the
// stamped direction. The tufts bend down over 0.5 s after the first pass, and stand up again over
// 120 s after the most recent pass; both run slowly at the start and at the end. After a pass in
// a new direction, the lean of the grass turns smoothly toward it, and the bend shrinks with the
// length of the turning lean, so that a reversed pass takes the grass through upright.
// `grass::clearTrampleGrid` removes all tracks at each map load, and a new load of the mod core
// starts without tracks. Map positions are in meters.
#pragma once

#include <optional>

namespace grass {

// Grass state at a track point, from `grass::findTrampled`.
struct TrampledGrass_ {
    float directionX;        // grass lean, a unit map vector
    float directionY;
    float flatFraction;        // 0 for upright grass to 1 for fully bent grass
};

// `grass::clearTrampleGrid` removes all tracks and the stored positions of the previous unit
// stamps. Called at each map load.
void clearTrampleGrid();

// `grass::findTrampled` returns the grass state at map point (`x`, `y`) and game time `gameSec`,
// or nothing on upright grass. Safe on parallel threads, except during `grass::noteTrampleFrame`.
[[nodiscard]] std::optional<TrampledGrass_> findTrampled(float x, float y, float gameSec);

}
