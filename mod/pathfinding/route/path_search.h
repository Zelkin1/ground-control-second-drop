// This header declares a copy of the game path search (`gc::startSearch`, `gc::updateSearch`, and
// `gc::getSearchPath` in gc_path_search.h), which plans squad routes. The copy (path_search.cpp)
// matches the game search step by step. Only builds outside mod/ compile it.
//
// The search is an A* search over corner points of the terrain grid. It casts a ray from a node
// toward the target and, when the ray hits a blocked cell, traces the obstacle outline to the
// left and right to find corners to go around. All coordinates are in meters.
#pragma once

#include <span>
#include <vector>

#include "gc_path_search.h"
#include "vector.h"

namespace route {

// Node of the search tree; open nodes (not expanded yet) form a list by rising `estimatedLength`.
struct PathSearchNode_ {
    V2 position;                  // in meters
    int nextIndex;                // open node after this one in the list, or -1
    int parentIndex;              // node that this node was reached from, or -1
    int previousIndex;            // open node before this one in the list, or -1
    float pathLength;             // length of the path from the root node to this node
    float estimatedLength;        // `pathLength` plus the weighted straight distance to target
};

// State of one search. A new search in the same instance reuses the memory of the vectors.
struct PathSearch_ {
    V2 target;                     // point the search goes to; the start for a backward search
    bool isBackward;               // whether the search runs from the destination to the start
    int openHeadIndex;             // best open node, or -1 for an empty list
    int terrainClass;              // highest cell value that the unit can cross
    int expansionCount;            // expanded nodes since the search started
    float cornerGap;               // x and y offset of a corner point from the cell corner
    float toleranceSquared;        // squared distance to the target at which the search ends
    std::vector<V2> tracedPoints;              // corners of the current expansion, to stop loops
    std::vector<V2> expandedPoints;            // ray ends added as nodes, skipped by later rays
    std::vector<PathSearchNode_> nodes;        // every node added since the search started
};

// `route::startSearch` starts a path search from `from` to `to`, two points inside the map; call
// `route::updateSearch` next. The path runs from the start also when the search runs backward.
void startSearch(PathSearch_ &Search,
                 bool isForward,
                 V2 from,
                 V2 to,
                 int terrainClass,        // highest crossable cell value; aircraft go straight
                 float gap,               // path offset from blocked cell corners
                 float tolerance);        // the search ends within this distance of the target

// `route::updateSearch` expands up to `expansionBudget` more nodes (at least 1), of 500 in total.
// After `RUNNING`, call it again; that call can fail if the previous one reached the target.
gc::SearchStatus updateSearch(PathSearch_ &Search, int expansionBudget);

// `route::getSearchPoints` writes the found path without its start to `points`, as x, y pairs,
// and returns the count of pairs. A longer path is cut to the points nearest the start.
int getSearchPoints(const PathSearch_ &Search, std::span<float> points);

}
