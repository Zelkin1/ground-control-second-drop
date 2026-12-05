#ifndef PATH_SEARCH_H
#define PATH_SEARCH_H

#include <stdbool.h>
#include <stdint.h>

// The game path search (`gc_start_search()`, `gc_update_search()`, and `gc_get_path()` in
// game.h) plans squad routes, and this header declares a C copy of it. The C search matches the
// game search step by step.
//
// The search is an A* search over corner points of the terrain grid. It casts a ray from a node
// toward the target and, when the ray hits a blocked cell, traces the obstacle outline to the
// left and right to find corners to go around. All coordinates are in meters.

#include "game.h"

// One point of the search tree. Open nodes are also linked in a list sorted by
// `estimated_length`.
typedef struct {
    int previous_index;            // open node before this one in the list, or `NO_SEARCH_NODE`
    int next_index;                // open node after this one in the list, or `NO_SEARCH_NODE`
    float path_length;             // length of the path from the root node to this node
    float estimated_length;        // `path_length` plus the weighted straight distance to target
    int parent_index;              // node that this node was reached from, or `NO_SEARCH_NODE`
    float x;
    float y;
} PathSearchNode;

// Growable array of points, stored as x and y pairs.
typedef struct {
    float *points;
    int count;           // number of points, not floats
    int capacity;        // number of points that fit in `points`
} PathSearchPoints;

// State of one search. It keeps its buffers between searches; `route_free_path_search()` frees
// them.
typedef struct {
    PathSearchNode *nodes;        // every node added since the search started
    int node_count;
    int node_capacity;
    int open_head_index;              // best open node, or `NO_SEARCH_NODE` for an empty list
    float target_x;                   // point the search goes to; the start for a
    float target_y;                   // backward search
    int terrain_class;                // highest cell value that the unit can cross
    float corner_gap;                 // x and y offset of a corner point from the cell corner
    float tolerance_squared;          // square of the end distance to the target
    PathSearchPoints expanded;        // ray end points already added; rays to them are skipped
    PathSearchPoints scratch;         // corners traced for the current node, to stop loops
    bool is_found;                    // the last update reached the target
    bool is_backward;
    bool is_searching;          // the last update ran out of budget
    int expansion_count;        // expanded nodes since the search started
} PathSearch;

#define NO_SEARCH_NODE (-1)

// `route_init_path_search` sets up an empty search without buffers. Call it once before the first
// search.
void route_init_path_search(PathSearch *search);

// `route_free_path_search` frees the buffers of a search and leaves it empty, ready for reuse.
void route_free_path_search(PathSearch *search);

// `route_start_path_search` starts a search for a path from (`from_x`, `from_y`) to (`to_x`,
// `to_y`). A backward search (`is_forward` false) builds its tree from the destination toward the
// start; the path points still run from the start to the destination.
// - `terrain_class`: highest cell value the unit can cross; with `GC_AIRCRAFT_TERRAIN_CLASS`,
//   the path goes straight to the target.
// - `corner_gap`: distance from a blocked cell corner at which the path turns around it.
// - `tolerance`: the search ends at a point within this distance of the target.
// Call `route_update_path_search()` to run the search.
void route_start_path_search(PathSearch *search, bool is_forward, float from_x, float from_y,
                             float to_x, float to_y, int terrain_class, float corner_gap,
                             float tolerance);

// `route_update_path_search` runs at most `expansion_budget` more node expansions. It returns
// `GC_SEARCH_FOUND`, `GC_SEARCH_FAILED`, or `GC_SEARCH_RUNNING`; in the last case, call it
// again to continue. A search fails when no open node is left (also when
// `route_start_path_search()` ran out of memory), after 500 expansions in total, or when it runs
// out of memory.
int route_update_path_search(PathSearch *search, int expansion_budget);

// `route_get_path_search_points` writes the path to `points`, as x and y pairs, after
// `route_update_path_search()` returned `GC_SEARCH_FOUND`. It returns the number of points. The
// points run from the start toward the destination, without the start itself. A longer path
// is cut to the `max_points` points nearest the start.
int route_get_path_search_points(const PathSearch *search, float *points, int max_points);

#endif
