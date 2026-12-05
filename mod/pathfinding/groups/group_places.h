#ifndef GROUP_PLACES_H
#define GROUP_PLACES_H

// These functions match the squads of a group order to its target positions by their places in
// the group: the front squads get the front row, and the squads on the left get the left
// positions.

#include "sim.h"

// Place of a squad or target position relative to the order point, in the order frame. Right
// is the facing turned by a quarter turn clockwise, with map x to the right and y up.
//
//            ^ facing
//            |   * place (`along` ahead, `across` to the right)
//            |
//   ---------O--------> right
//      order point
//
typedef struct {
    float across;          // distance to the right of the order point
    float along;           // distance ahead of the order point, along the facing
    int list_index;        // index of the squad or position in its list
} GroupPlace;

// `groups_measure_place` returns the place of `point` relative to the order point `origin`.
// `facing` must be normalized. `list_index` is stored with the place and read back by
// `groups_match_places()`.
GroupPlace groups_measure_place(V2 point, V2 origin, V2 facing, int list_index);

// `groups_match_places` gives each of the `count` squads a target position, and writes the
// position list index to `position_indexes`, indexed by squad list index. The squad list indexes
// must lie in 0 to `count` - 1. It sorts both place arrays in place.
void groups_match_places(GroupPlace *squad_places, GroupPlace *position_places, int count,
                         int *position_indexes);

#endif
