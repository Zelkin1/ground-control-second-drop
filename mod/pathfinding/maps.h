// This header declares the map functions of maps.cpp that only the pathfinding code calls: the
// clearance fields and the terrain tests that use them. pathfinding.h declares those that the
// other areas also call, such as `maps::isCircleClear`.
#pragma once

#include <cstddef>
#include <optional>
#include <span>

#include "sim.h"

namespace maps {

// `maps::selectMapClearance` selects the clearance fields of the map `name`, and builds them
// from the current game grid when they are not cached yet.
void selectMapClearance(const char *name);

// `maps::getBlockedDiscTable` returns the disc records of `maps::blockMapDisc` as writable bytes,
// which bridge.cpp copies across a core reload; write only a copy of the same size over them.
std::span<std::byte> getBlockedDiscTable();

// `maps::isLineClear` tells whether a game ray from `from` reaches `to` without hitting a cell
// that blocks `terrainClass`.
bool isLineClear(V2 from, V2 to, int terrainClass);

// `maps::isWayClear` does the same from the unit position to `point`, for its terrain class.
bool isWayClear(const sim::Unit_ &Unit, V2 point);

// `maps::getClearanceM` returns a lower bound on the distance from a cell to the nearest cell
// blocking `terrainClass` or stamped; 0 off the grid, without a field, or before a map loads.
float getClearanceM(int x, int y, int terrainClass);

// `maps::findClosestBlockedPoint` returns the closest point to `point` of the cells that block
// `terrainClass`, or nothing when none of these points is closer than `radius`.
[[nodiscard]] std::optional<V2> findClosestBlockedPoint(V2 point, float radius, int terrainClass);

}
