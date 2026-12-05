#include "game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "gc_application.h"
#include "gc_movement.h"
#include "gc_path_search.h"

// The game's global pathfinder object, and the byte offsets of its fields. The terrain grid is
// stored inside the object, not behind a pointer.
#define GC_PATHFINDER ((void *)PATHFINDER_ADDRESS)
#define PATHFINDER_LAST_RAY_SIDE 0x00
#define PATHFINDER_GRID 0x0c

// The game's float constant for 1 / `GC_CELL_METERS`, stored by its static initializer
// (0x4e8130).
#define GC_INVERSE_CELL_SIZE ((const float *)INVERSE_CELL_SIZE_ADDRESS)

// Byte offsets of the status flags inside a game search request.
#define REQUEST_IS_FOUND 0x38
#define REQUEST_IS_SEARCHING 0x3a

// The game's doubly linked list of map points holds search paths and formation positions.
// The game allocates each node with its `operator new`.
typedef struct GcNode {
    float x;
    float y;
    struct GcNode *next;
    struct GcNode *previous;
} GcNode;

// List header with the game's field layout. `iterator` is the game's own cursor; the mod only
// sets it to NULL in an empty list.
typedef struct {
    GcNode *head;
    GcNode *iterator;
    GcNode *tail;
    int count;
} GcList;

static const GcList EMPTY_LIST = {
    .head = NULL,
    .iterator = NULL,
    .tail = NULL,
    .count = 0,
};

typedef void(THISCALL *RequestFunction)(GcRequest *);
typedef void(THISCALL *StartFunction)(GcRequest *, float, float, float, float, int, float, float);
typedef int(THISCALL *UpdateFunction)(void *, GcRequest *, int);
typedef void(THISCALL *GetPathFunction)(GcRequest *, GcList *);
typedef int(THISCALL *RaycastFunction)(void *, float, float, float, float, int);
typedef char (*FormationFunction)(float, float, float, float, GcList *, int, float, int, int);

// Game functions at their addresses in gc_path_search.h, gc_movement.h, and gc_application.h.
// The formation layout is a plain function, not a member.
#define REQUEST_CONSTRUCTOR ((RequestFunction)REQUEST_CONSTRUCTOR_ADDRESS)
#define REQUEST_DESTRUCTOR ((RequestFunction)REQUEST_DESTRUCTOR_ADDRESS)
#define START_FORWARD_SEARCH ((StartFunction)START_FORWARD_SEARCH_ADDRESS)
#define START_BACKWARD_SEARCH ((StartFunction)START_BACKWARD_SEARCH_ADDRESS)
#define PATHFINDER_UPDATE ((UpdateFunction)PATHFINDER_UPDATE_ADDRESS)
#define GET_PATH ((GetPathFunction)GET_PATH_ADDRESS)
#define RAYCAST ((RaycastFunction)RAYCAST_ADDRESS)
#define CALCULATE_FORMATION_POINTS ((FormationFunction)CALCULATE_FORMATION_POINTS_ADDRESS)
#define OPERATOR_DELETE ((void (*)(void *))GAME_DELETE_ADDRESS)

// Grid copy that the cell functions of this thread use instead of the game grid, or NULL. Worker
// threads mark cells in their own copy; otherwise, they would change the grid that the game and
// other threads read at the same time.
static _Thread_local uint8_t *thread_grid;


// `get_pathfinder_field` returns the address of a field inside the game's pathfinder object.
static uint8_t *get_pathfinder_field(uint32_t offset) {
    uint8_t *pathfinder = GC_PATHFINDER;
    return &pathfinder[offset];
}


// `get_game_grid` returns the terrain grid that the game itself uses, ignoring `thread_grid`.
static uint8_t *get_game_grid(void) {
    return get_pathfinder_field(PATHFINDER_GRID);
}


// `gc_is_outside_grid` checks the cell coordinates against both grid edges.
bool gc_is_outside_grid(int cell_x, int cell_y) {
    bool is_negative = cell_x < 0 || cell_y < 0;
    bool is_too_large = cell_x >= GC_GRID_SIZE || cell_y >= GC_GRID_SIZE;
    return is_negative || is_too_large;
}


// `get_cell_shift` returns the bit position of a cell's value inside its byte. The cell with the
// lowest x of each byte sits in the two highest bits.
//
//   bit:     7 6     5 4     3 2     1 0
//          [ x+0 ] [ x+1 ] [ x+2 ] [ x+3 ]     x = the first cell x of the byte
//
static uint32_t get_cell_shift(int cell_x) {
    int index_in_byte = cell_x % GC_CELLS_PER_BYTE;
    return (uint32_t)((GC_CELLS_PER_BYTE - 1 - index_in_byte) * GC_BITS_PER_CELL);
}


// `get_grid` returns the grid that the cell functions use on this thread.
static uint8_t *get_grid(void) {
    if (thread_grid)
        return thread_grid;
    return get_game_grid();
}


// `get_cell_byte` returns the grid byte that holds a cell. The grid stores rows by increasing y.
static uint8_t *get_cell_byte(int cell_x, int cell_y) {
    uint8_t *grid = get_grid();
    int byte_index = cell_y * GC_GRID_ROW_BYTES + cell_x / GC_CELLS_PER_BYTE;
    return &grid[byte_index];
}


// `read_cell_value` extracts the two bits of one cell from the grid that this thread uses. The
// cell must lie inside the grid.
static int read_cell_value(int cell_x, int cell_y) {
    uint8_t cell_byte = *get_cell_byte(cell_x, cell_y);
    return (int)(((uint32_t)cell_byte >> get_cell_shift(cell_x)) & GC_CELL_VALUE_MASK);
}


// `gc_set_cell` replaces the two bits of one cell and keeps the other three cells in its byte.
void gc_set_cell(int cell_x, int cell_y, int value) {
    if (gc_is_outside_grid(cell_x, cell_y))
        return;
    uint8_t *cell_byte = get_cell_byte(cell_x, cell_y);
    uint32_t shift = get_cell_shift(cell_x);
    uint32_t mask = (uint32_t)GC_CELL_VALUE_MASK << shift;
    uint32_t others = (uint32_t)*cell_byte & ~mask;
    uint32_t bits = ((uint32_t)value & GC_CELL_VALUE_MASK) << shift;
    *cell_byte = (uint8_t)(others | bits);
}


// `gc_get_cell` reads one cell. Cells outside the grid read as cliffs, and cliffs block every
// ground unit.
int gc_get_cell(int cell_x, int cell_y) {
    if (gc_is_outside_grid(cell_x, cell_y))
        return GC_CELL_CLIFF;
    return read_cell_value(cell_x, cell_y);
}


// `gc_clear_grid` sets every cell of the game grid to 0, the value that every unit can cross.
void gc_clear_grid(void) {
    memset(get_game_grid(), 0, GC_GRID_BYTES);
}


// `gc_load_slp` copies the map file grid row by row. The `.slp` file stores the rows in the
// opposite y order to the game grid.
void gc_load_slp(const uint8_t *slp_bytes) {
    uint8_t *grid = get_game_grid();
    for (int row_index = 0; row_index < GC_GRID_SIZE; row_index++) {
        int file_row_index = GC_GRID_SIZE - 1 - row_index;
        uint8_t *grid_row = &grid[row_index * GC_GRID_ROW_BYTES];
        const uint8_t *file_row = &slp_bytes[file_row_index * GC_GRID_ROW_BYTES];
        memcpy(grid_row, file_row, GC_GRID_ROW_BYTES);
    }
}


// `gc_copy_grid` copies the game grid, even when this thread uses a grid copy.
void gc_copy_grid(uint8_t *grid_copy) {
    memcpy(grid_copy, get_game_grid(), GC_GRID_BYTES);
}


// `gc_use_grid` selects the grid for the cell functions of this thread. The `const` is dropped
// because `gc_set_cell()` writes to the selected grid, and that grid must therefore be writable.
void gc_use_grid(const uint8_t *grid_copy) {
    thread_grid = (uint8_t *)grid_copy;
}


// `gc_get_grid` gives read access to the grid that the cell functions use on this thread.
const uint8_t *gc_get_grid(void) {
    return get_grid();
}


// `gc_init_request` zeroes the request and then runs the game's request constructor.
// TODO: confirm why the constructor needs zeroed memory.
void gc_init_request(GcRequest *request) {
    memset(request, 0, sizeof *request);
    REQUEST_CONSTRUCTOR(request);
}


// `gc_free_request` runs the game's request destructor on the caller's storage.
void gc_free_request(GcRequest *request) {
    REQUEST_DESTRUCTOR(request);
}


// `gc_start_search` calls one of the game's two search start functions, chosen by the search
// direction: `StartSearchQuiet` for a forward search and `StartSearch` for a backward one. The
// backward function swaps the search root and target; no other difference is known.
void gc_start_search(GcRequest *request, bool is_forward, float from_x, float from_y, float to_x,
                     float to_y, int terrain_class, float corner_gap, float tolerance) {
    StartFunction start_search = is_forward ? START_FORWARD_SEARCH : START_BACKWARD_SEARCH;
    start_search(request, from_x, from_y, to_x, to_y, terrain_class, corner_gap, tolerance);
}


// `gc_update_search` runs the game's pathfinder on the request, then reads its status flags. A
// request that is neither found nor still searching has failed.
int gc_update_search(GcRequest *request, int expansion_budget) {
    PATHFINDER_UPDATE(GC_PATHFINDER, request, expansion_budget);
    if (request->bytes[REQUEST_IS_FOUND])
        return GC_SEARCH_FOUND;
    return request->bytes[REQUEST_IS_SEARCHING] ? GC_SEARCH_RUNNING : GC_SEARCH_FAILED;
}


// `copy_and_free_list` copies up to `max_points` points of a game list into x, y pairs and
// returns their number. It frees every node, including the ones past `max_points`; otherwise,
// they would leak.
static int copy_and_free_list(const GcList *list, float *points, int max_points) {
    int count = 0;
    GcNode *node = list->head;
    while (node) {
        GcNode *next = node->next;
        if (count < max_points) {
            int x_index = 2 * count;
            points[x_index] = node->x;
            points[x_index + 1] = node->y;
            count++;
        }
        OPERATOR_DELETE(node);
        node = next;
    }
    return count;
}


// `gc_get_path` lets the game's path function fill an empty list, then copies the points out and
// frees the nodes.
int gc_get_path(GcRequest *request, float *points, int max_points) {
    GcList list = EMPTY_LIST;
    GET_PATH(request, &list);
    return copy_and_free_list(&list, points, max_points);
}


// `gc_cast_ray` runs the game's ray cast. The ray cast reads the game grid and records the side
// of the hit in the pathfinder object.
int gc_cast_ray(float from_x, float from_y, float to_x, float to_y, int terrain_class) {
    return RAYCAST(GC_PATHFINDER, from_x, from_y, to_x, to_y, terrain_class);
}


// `gc_get_last_ray_side` reads the hit side that the game's ray cast stored in the pathfinder
// object.
int gc_get_last_ray_side(void) {
    return *get_pathfinder_field(PATHFINDER_LAST_RAY_SIDE);
}


// `gc_get_cell_at` looks up the terrain value at a map point and discards its cell coordinates.
int gc_get_cell_at(float x, float y) {
    int cell_x;
    int cell_y;
    return gc_get_cell_and_coordinates_at(x, y, &cell_x, &cell_y);
}


// `gc_get_cell_and_coordinates_at` converts a map point to cell coordinates and reads that cell.
// Points on the map edge count as outside, as in the game's own point lookup.
int gc_get_cell_and_coordinates_at(float x, float y, int *cell_x, int *cell_y) {
    float grid_meters = GC_GRID_SIZE * GC_CELL_METERS;
    bool is_x_inside = x > 0 && x < grid_meters;
    bool is_y_inside = y > 0 && y < grid_meters;
    if (!is_x_inside || !is_y_inside)
        return GC_CELL_OUTSIDE;

    // The game multiplies by this float constant in double precision. With any other factor,
    // points near a cell border could land in a different cell than in the game.
    double inverse = *GC_INVERSE_CELL_SIZE;
    *cell_x = (int)(x * inverse);
    *cell_y = (int)(y * inverse);
    return read_cell_value(*cell_x, *cell_y);
}


// `gc_lay_out_formation` lets the game's layout function fill an empty list, then copies the
// positions out and frees the nodes. A list shorter than `position_count` counts as a failure
// even when the game function reported success.
bool gc_lay_out_formation(float row_center_x, float row_center_y, float direction_x,
                          float direction_y, int position_count, float unit_radius,
                          int terrain_class, int formation_type, float *positions) {
    GcList list = EMPTY_LIST;
    bool is_laid_out =
        CALCULATE_FORMATION_POINTS(row_center_x, row_center_y, direction_x, direction_y, &list,
                                   position_count, unit_radius, terrain_class, formation_type);
    int count = copy_and_free_list(&list, positions, position_count);
    return is_laid_out && count == position_count;
}
