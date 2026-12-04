#ifndef GAME_H
#define GAME_H

// These functions access the game's terrain grid and call the game functions for path search,
// ray casts, and formation layout. They use `gc.exe` code and data at fixed addresses. They work
// inside the game, and in another process after `gc_load()` has mapped `gc.exe` into it.

#include <stdbool.h>
#include <stdint.h>

// The terrain grid has 1024 x 1024 square cells. Each cell holds a 2-bit terrain value, and the
// rows are stored by increasing y, 4 cells per byte. A unit can enter a cell whose value is at
// most its terrain class.
#define GC_CELL_METERS 6.25f        // cell side length
#define GC_GRID_SIZE 1024           // cells per row and per column
#define GC_CELLS_PER_BYTE 4
#define GC_BITS_PER_CELL 2
#define GC_GRID_ROW_BYTES (GC_GRID_SIZE / GC_CELLS_PER_BYTE)
#define GC_GRID_BYTES (GC_GRID_SIZE * GC_GRID_ROW_BYTES)
#define GC_CELL_VALUE_MASK 3
#define GC_CELL_CLIFF 3             // highest terrain value
#define GC_CELL_OUTSIDE 4           // never stored; returned for points off the map
// Terrain class of aircraft. It is above every cell value; aircraft can therefore enter any cell.
#define GC_AIRCRAFT_TERRAIN_CLASS 4

// A cell index packs both cell coordinates into one `int`: y in the high bits, x in the low 10.
#define GC_CELL_Y_SHIFT 10
#define GC_CELL_X_MASK 0x3ff

#define GC_SEARCH_FORWARD true        // values of `is_forward` in `gc_start_search()`
#define GC_SEARCH_BACKWARD false
#define GC_RAY_CLEAR (-1)             // `gc_cast_ray()` reached its end without a blocked cell
#define GC_RAY_STEP_ALONG_Y 0         // see `gc_get_last_ray_side()`

// Size of the game's path search request object, and addresses of the game's `operator new` and
// `operator delete`. The game allocates path and formation points with them.
#define GC_REQUEST_SIZE 0x40
#define GC_OPERATOR_NEW 0x5e89be
#define GC_OPERATOR_DELETE 0x5e89e7

// Storage for one game path search request. Only the game functions read its contents.
typedef struct GcRequest {
    uint8_t bytes[GC_REQUEST_SIZE];
} GcRequest;

// Maps `gc.exe` at its base address and runs its setup, so that the other functions can call
// game code. Only programs other than the game need this, and they define `gc_load()`
// themselves. Returns false when the file cannot be read or mapped.
bool gc_load(const char *exe_path);

// Returns true when the cell lies outside the 1024 x 1024 grid.
bool gc_is_outside_grid(int cell_x, int cell_y);

// Writes the terrain value of one cell, in the grid that `gc_get_grid()` returns. Cells outside
// the grid are ignored.
void gc_set_cell(int cell_x, int cell_y, int value);

// Reads the terrain value of one cell, in the grid that `gc_get_grid()` returns. Cells outside
// the grid read as `GC_CELL_CLIFF`.
int gc_get_cell(int cell_x, int cell_y);

// Sets every cell of the game grid to 0.
void gc_clear_grid(void);

// Copies the terrain grid from the bytes of a `.slp` map file into the game grid.
// `slp_bytes` must hold `GC_GRID_BYTES` bytes.
void gc_load_slp(const uint8_t *slp_bytes);

// Copies the game grid into `grid_copy`, which must hold `GC_GRID_BYTES` bytes.
void gc_copy_grid(uint8_t *grid_copy);

// Makes the cell functions of the calling thread read and write `grid_copy` instead of the game
// grid, until the thread passes NULL. The caller keeps ownership of the copy. The game functions
// (search, ray cast, formation layout) still read the game grid.
void gc_use_grid(const uint8_t *grid_copy);

// Returns the grid that the cell functions use on the calling thread.
const uint8_t *gc_get_grid(void);

// Prepares `request` for `gc_start_search()`. Release it with `gc_free_request()`.
void gc_init_request(GcRequest *request);

// Releases the memory that the game holds for `request`, but not the `GcRequest` itself.
void gc_free_request(GcRequest *request);

// Starts a game path search between two map points. A forward search grows from the `from`
// point toward the `to` point, and a backward one the other way; both directions take the points
// in the same order. `corner_gap` is the distance between blocked cell corners and the path
// corners placed next to them. The search ends when a path point lies within `tolerance` of the
// target point.
void gc_start_search(GcRequest *request, bool is_forward, float from_x, float from_y, float to_x,
                     float to_y, int terrain_class, float corner_gap, float tolerance);

// Results of `gc_update_search()`.
enum {
    GC_SEARCH_FAILED = -1,
    GC_SEARCH_RUNNING = 0,
    GC_SEARCH_FOUND = 1,
};

// Runs the search for at most `expansion_budget` node expansions. Returns `GC_SEARCH_RUNNING`
// when the budget ran out before the search ended; another call then continues it.
int gc_update_search(GcRequest *request, int expansion_budget);

// Copies the path of a found search into `points` as x, y pairs, and returns the number of
// points. At most `max_points` points are copied.
int gc_get_path(GcRequest *request, float *points, int max_points);

// Casts a ray between two map points through the game grid. Returns the cell index of the first
// cell whose value is above `terrain_class`, or `GC_RAY_CLEAR`.
int gc_cast_ray(float from_x, float from_y, float to_x, float to_y, int terrain_class);

// Returns `GC_RAY_STEP_ALONG_Y` when the last `gc_cast_ray()` entered the blocked cell by
// crossing a cell border along y, and another value when it crossed one along x.
int gc_get_last_ray_side(void);

// Returns the terrain value at a map point, or `GC_CELL_OUTSIDE` when the point lies on or
// outside the map edge.
int gc_get_cell_at(float x, float y);

// Same as `gc_get_cell_at()`, and also writes the cell coordinates of the point. The
// coordinates are left unchanged when the point lies outside the map.
int gc_get_cell_and_coordinates_at(float x, float y, int *cell_x, int *cell_y);

// Computes the unit positions of a formation with the game's layout function. The row center and
// direction place the formation on the map, and `formation_type` selects its shape. Writes
// `position_count` x, y pairs to `positions`, and returns false when the game function could not
// place all of them.
bool gc_lay_out_formation(float row_center_x, float row_center_y, float direction_x,
                          float direction_y, int position_count, float unit_radius,
                          int terrain_class, int formation_type, float *positions);

#endif
