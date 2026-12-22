// This header gives group_order.cpp and builds outside mod/ the matching of the squads of a group
// order to its target positions: the front squads get the front row of positions, and within each
// row, the squads on the left get the left positions. Front and left are relative to the facing
// of the order.
#pragma once

#include <array>
#include <span>

#include "vector.h"

namespace groups {

constexpr int maxGroupSquads = 64;        // most squads in a matched group order

// `groups::matchPlaces` returns the index in `positions` of each squad's target, for an order to
// `origin` with the normalized `facing`. Both spans have one length, at most `maxGroupSquads`.
std::array<int, maxGroupSquads> matchPlaces(std::span<const V2> squadPoints,
                                            std::span<const V2> positions,
                                            V2 origin,
                                            V2 facing);

}
