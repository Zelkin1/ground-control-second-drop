#ifndef GC_PATH_SEARCH_H
#define GC_PATH_SEARCH_H

// This header holds the gc.exe addresses of the path search functions and data. A
// `*_STOLEN_BYTES` value is the length of the whole instructions that a hook overwrites at the
// start of the function.

// Game functions:
// - The ground height function returns the ground height at a map point.
// - The static initializer stores the inverse cell size, among other values.
// - `PathFinder::LoadGrid` reads the terrain grid of the map once per mission.
// - The ray cast reads the game grid and records the side of the hit in the path finder object.
// - The path search update (thiscall: path finder, request, budget) expands up to `budget` nodes
//   of one search request.
// - The request constructor and destructor, the forward and backward search starts, and the
//   path getter run one search request.
#define GROUND_HEIGHT_ADDRESS 0x4e5e60
#define STATIC_INITIALIZER_ADDRESS 0x4e8130
#define LOAD_GRID_ADDRESS 0x4e8200
#define LOAD_GRID_STOLEN_BYTES 6
#define RAYCAST_ADDRESS 0x4e8400
#define PATHFINDER_UPDATE_ADDRESS 0x4e8760
#define PATHFINDER_UPDATE_STOLEN_BYTES 7
#define REQUEST_CONSTRUCTOR_ADDRESS 0x4eb800
#define REQUEST_DESTRUCTOR_ADDRESS 0x4eb820
#define START_FORWARD_SEARCH_ADDRESS 0x4eb8d0
#define START_BACKWARD_SEARCH_ADDRESS 0x4eb9a0
#define GET_PATH_ADDRESS 0x4ebbb0

// Game data: the path finder object, and the terrain grid inside it. The expand guard is the
// one-time guard of the `atexit` call in the node expansion, and bit 1 is set once the call is
// done. The inverse cell size is the float 1 / `GC_CELL_METERS`.
#define PATHFINDER_ADDRESS 0x6eb470
#define TERRAIN_GRID_ADDRESS 0x6eb47c
#define EXPAND_GUARD_ADDRESS 0x82f4e8
#define INVERSE_CELL_SIZE_ADDRESS 0x82f4ec

#endif
