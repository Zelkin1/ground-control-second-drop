// This file loads maps and runs the terrain clearance tests of the pathfinding. A clearance
// field holds, for each grid cell, the distance in cells to the nearest cell that blocks a
// terrain class. With it, `maps_is_circle_clear` accepts most circles after one lookup, without
// testing every cell under the circle.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sim.h"

// An SLP file holds the bare grid of a map, 2 bits per cell.
#define SLP_FILE_BYTES GC_GRID_BYTES
#define MAX_PATH_LENGTH 512

// Clearance fields exist for terrain classes 1 (tanks) and 2 (infantry). Aircraft have class 4,
// above every cell value (0 to 3), and no cell blocks them; the mod leaves them to the game.
// Hover unit types have class 1 too (`SlopeBorder 1` in their ENT files).
#define FIRST_CLEARANCE_CLASS 1
#define CLEARANCE_CLASS_COUNT 2

// Largest distance that a field stores, the largest value of its bytes.
#define MAX_CLEARANCE_CELLS 255

// Taken off each clearance. It makes the one-lookup test of `maps_is_circle_clear` slightly
// stricter. TODO: confirm the reason for the margin.
#define CLEARANCE_MARGIN_METERS 0.01f

// A field row has one extra cell on each side of the grid. These border cells stay 0, so the
// area outside the grid counts as blocking, and the sweeps need no bounds checks.
#define FIELD_ROW_CELLS (GC_GRID_SIZE + 2)

// Number of maps with fields that stay in memory. The same map can be selected many times, and
// building both fields again would repeat two sweeps over the whole grid.
#define MAX_CACHED_MAPS 8

// Each sweep reads the 4 neighbors that it has already visited.
#define SWEEP_NEIGHBOR_COUNT 4

// Number of blocked discs that the table can record at the same time for unblocking. The value
// is a choice: more called dropships at the same time in one mission are unlikely.
#define MAX_BLOCKED_DISCS 32

// Largest cell box side of a recorded disc, chosen above the 11 cells of 6.25 m that a disc of
// 30 m radius covers at most along x or y.
#define MAX_DISC_BOX_CELLS 16

// Largest distance between a recorded disc center and the center given to unblock it. The
// dropship center is the blocked center, up to float rounding of the stored position.
#define SAME_DISC_METERS 1.0f

// Standard constants of the 32-bit FNV-1a hash, used to hash the grid bytes.
#define FNV_OFFSET_BASIS 2166136261u
#define FNV_PRIME 16777619u

// Marks of `maps_unblock_map_rects`: a covered cell has its center inside a freed rectangle.
#define CELL_UNCOVERED 0
#define CELL_COVERED 1

// Half sides, in cells, of the square windows that `find_nearby_value` tries in turn, from the
// smallest. The first window reaches past the 2 x 2 and 3 x 3 tree squares. The doubled windows
// serve cells deep in woods or in the 8 x 8 squares. In the 57 mission grids, every covered cell
// finds an uncovered one within 24 cells.
static const int NEARBY_WINDOW_RADII[] = {3, 6, 12, 24};

const char *maps_dir = "build/sdf/Missions";
char maps_map_name[MAP_NAME_SIZE];

// Cached clearance fields of one map, one per terrain class from `FIRST_CLEARANCE_CLASS` on.
typedef struct {
    char map_name[MAP_NAME_SIZE];
    uint32_t grid_hash;
    uint8_t *fields[CLEARANCE_CLASS_COUNT];
} MapClearance;

static MapClearance map_clearances[MAX_CACHED_MAPS];
static int cached_map_count;
static MapClearance *current_clearance;

// Disc that `maps_block_map_disc` turned into cliff cells, recorded with the cell values it
// replaced. `maps_unblock_map_disc` puts them back.
typedef struct {
    bool is_used;
    V2 center;
    float radius;
    int min_x;        // cell box around the disc, bounds included
    int min_y;
    int max_x;
    int max_y;
    // Old cell values in the box, stored row by row from (`min_x`, `min_y`), with rows
    // `MAX_DISC_BOX_CELLS` long. Only cells with centers in the disc are set.
    uint8_t cells[MAX_DISC_BOX_CELLS * MAX_DISC_BOX_CELLS];
} BlockedDisc;

static BlockedDisc blocked_discs[MAX_BLOCKED_DISCS];

// One mark per grid cell, stored row by row from cell (0, 0), with rows `GC_GRID_SIZE` long.
static uint8_t cell_marks[GC_GRID_SIZE * GC_GRID_SIZE];

static int min_int(int first, int second) {
    return first < second ? first : second;
}


// `get_field_index` returns the field index of a grid cell. The field is stored row by row,
// and the border shifts each cell by 1 row and 1 column.
static int get_field_index(int cell_x, int cell_y) {
    return (cell_y + 1) * FIELD_ROW_CELLS + cell_x + 1;
}


// `get_lowest_neighbor` returns the lowest distance among the neighbors that `offsets` selects,
// given as index offsets from `field_index`.
static int get_lowest_neighbor(const uint8_t *field, int field_index, const int *offsets) {
    int lowest = field[field_index + offsets[0]];
    for (int offset_index = 1; offset_index < SWEEP_NEIGHBOR_COUNT; offset_index++)
        lowest = min_int(lowest, field[field_index + offsets[offset_index]]);
    return lowest;
}


// `run_clearance_sweeps` lowers each distance of a field box to 1 more than the lowest of its
// 8 neighbors, with two sweeps: the first from the box corner of lowest x and y, and the
// second from the opposite corner back. The result is the distance to the nearest blocking
// cell, as the larger of its x and y distances, and is exact when the cells outside the box
// already hold their final values.
static void run_clearance_sweeps(uint8_t *field, int min_x, int min_y, int max_x, int max_y) {
    // The forward sweep reads the neighbor of lower x and the three neighbors in the row of
    // lower y, and the backward sweep the mirrored ones. Read neighbors (n) of the cell C, with
    // x growing to the right and y growing upward:
    //
    //   forward     backward
    //    . . .       n n n
    //    n C .       . C n
    //    n n n       . . .
    //
    const int row_cells = FIELD_ROW_CELLS;
    const int forward_offsets[SWEEP_NEIGHBOR_COUNT] = {-1, -row_cells - 1, -row_cells,
                                                       -row_cells + 1};
    const int backward_offsets[SWEEP_NEIGHBOR_COUNT] = {1, row_cells + 1, row_cells,
                                                        row_cells - 1};

    for (int cell_y = min_y; cell_y <= max_y; cell_y++) {
        for (int cell_x = min_x; cell_x <= max_x; cell_x++) {
            int field_index = get_field_index(cell_x, cell_y);
            int distance_cells = get_lowest_neighbor(field, field_index, forward_offsets) + 1;
            if (distance_cells < field[field_index])
                field[field_index] = (uint8_t)distance_cells;
        }
    }

    for (int cell_y = max_y; cell_y >= min_y; cell_y--) {
        for (int cell_x = max_x; cell_x >= min_x; cell_x--) {
            int field_index = get_field_index(cell_x, cell_y);
            int distance_cells = get_lowest_neighbor(field, field_index, backward_offsets) + 1;
            if (distance_cells < field[field_index])
                field[field_index] = (uint8_t)distance_cells;
        }
    }
}


// `build_class_clearance` builds the clearance field of `terrain_class` from the game grid:
// blocking cells start at 0 and all others at the maximum, before the sweeps lower them.
static void build_class_clearance(uint8_t *field, int terrain_class) {
    memset(field, 0, FIELD_ROW_CELLS * FIELD_ROW_CELLS);
    for (int cell_y = 0; cell_y < GC_GRID_SIZE; cell_y++) {
        for (int cell_x = 0; cell_x < GC_GRID_SIZE; cell_x++) {
            bool is_blocking = gc_get_cell(cell_x, cell_y) > terrain_class;
            field[get_field_index(cell_x, cell_y)] = is_blocking ? 0 : MAX_CLEARANCE_CELLS;
        }
    }
    run_clearance_sweeps(field, 0, 0, GC_GRID_SIZE - 1, GC_GRID_SIZE - 1);
}


// `hash_grid` returns the FNV-1a hash of the game grid bytes.
static uint32_t hash_grid(void) {
    const uint8_t *grid = gc_get_grid();
    uint32_t hash = FNV_OFFSET_BASIS;
    for (int byte_index = 0; byte_index < GC_GRID_BYTES; byte_index++) {
        hash ^= grid[byte_index];
        hash *= FNV_PRIME;
    }
    return hash;
}


// `get_or_build_map_clearance` returns the cached fields of the map `maps_map_name` with the
// current game grid, matched by name and grid hash. Without a match, it builds new fields from
// the grid; when the cache is full, they replace the fields of the last cached map.
static MapClearance *get_or_build_map_clearance(void) {
    // The name alone could match fields of another grid: `tree_removal.c` frees cells of a map
    // after the grid load, and the same map can load again with its setting off.
    uint32_t grid_hash = hash_grid();
    for (int cache_index = 0; cache_index < cached_map_count; cache_index++) {
        MapClearance *cached = &map_clearances[cache_index];
        bool is_same_grid = cached->grid_hash == grid_hash;
        if (strcmp(cached->map_name, maps_map_name) == 0 && is_same_grid)
            return cached;
    }

    // Fields of a new map: a free cache entry while one is left, else the last entry.
    if (cached_map_count < MAX_CACHED_MAPS) {
        MapClearance *added = &map_clearances[cached_map_count];
        for (int class_offset = 0; class_offset < CLEARANCE_CLASS_COUNT; class_offset++)
            added->fields[class_offset] = malloc(FIELD_ROW_CELLS * FIELD_ROW_CELLS);
        cached_map_count++;
    }
    MapClearance *entry = &map_clearances[cached_map_count - 1];
    snprintf(entry->map_name, sizeof entry->map_name, "%s", maps_map_name);
    entry->grid_hash = grid_hash;
    for (int class_offset = 0; class_offset < CLEARANCE_CLASS_COUNT; class_offset++)
        build_class_clearance(entry->fields[class_offset], FIRST_CLEARANCE_CLASS + class_offset);
    return entry;
}


float maps_get_clearance_meters(int cell_x, int cell_y, int terrain_class) {
    int class_offset = terrain_class - FIRST_CLEARANCE_CLASS;
    bool is_known_class = class_offset >= 0 && class_offset < CLEARANCE_CLASS_COUNT;
    if (!is_known_class || !current_clearance || gc_is_outside_grid(cell_x, cell_y))
        return 0;

    // Stamped parked units block cells that the field does not know about, so the nearer of
    // the field distance and the stamp box distance counts.
    const uint8_t *field = current_clearance->fields[class_offset];
    int field_cells = field[get_field_index(cell_x, cell_y)];
    int stamp_cells = coordination_get_stamp_distance_cells(cell_x, cell_y);
    int distance_cells = min_int(field_cells, stamp_cells);

    // A blocking cell `distance_cells` away along x or y leaves `distance_cells` - 1 free cells
    // between it and this cell, so every point of this cell is at least that far from it.
    //
    //   [ this ][ free ][ free ][ blocking ]       distance_cells = 3
    //          |<-- 2 cells --->|
    //
    if (distance_cells <= 1)
        return 0;
    return (float)(distance_cells - 1) * GC_CELL_METERS - CLEARANCE_MARGIN_METERS;
}


void maps_select_map_clearance(const char *name) {
    snprintf(maps_map_name, sizeof maps_map_name, "%s", name);
    current_clearance = get_or_build_map_clearance();

    // Discs recorded on the previous map are dropped. Putting their old cell values back would
    // change cells of the new grid.
    memset(blocked_discs, 0, sizeof blocked_discs);
}


static int clamp_cell_coordinate(int coordinate) {
    return sim_clamp_int(coordinate, 0, GC_GRID_SIZE - 1);
}


// `lower_class_clearance` updates a field after the cells of a box became blocking. Blocking
// cells can lower distances only up to `MAX_CLEARANCE_CELLS` cells away, so the sweeps cover
// the box grown by that much instead of the whole grid.
static void lower_class_clearance(uint8_t *field, int terrain_class, int min_x, int min_y,
                                  int max_x, int max_y) {
    for (int cell_y = min_y; cell_y <= max_y; cell_y++) {
        for (int cell_x = min_x; cell_x <= max_x; cell_x++) {
            if (gc_get_cell(cell_x, cell_y) > terrain_class)
                field[get_field_index(cell_x, cell_y)] = 0;
        }
    }

    int grown_min_x = clamp_cell_coordinate(min_x - MAX_CLEARANCE_CELLS);
    int grown_min_y = clamp_cell_coordinate(min_y - MAX_CLEARANCE_CELLS);
    int grown_max_x = clamp_cell_coordinate(max_x + MAX_CLEARANCE_CELLS);
    int grown_max_y = clamp_cell_coordinate(max_y + MAX_CLEARANCE_CELLS);
    run_clearance_sweeps(field, grown_min_x, grown_min_y, grown_max_x, grown_max_y);
}


// `raise_class_clearance` updates a field after the cells of a box stopped blocking. It resets
// the box grown by `MAX_CLEARANCE_CELLS` and rebuilds it, since the sweeps can only lower
// distances. Farther cells keep their distances: no field value is high enough to reach the box.
static void raise_class_clearance(uint8_t *field, int terrain_class, int min_x, int min_y,
                                  int max_x, int max_y) {
    // Worker threads of the formation set-up can read a field while the frame thread updates
    // it. A rebuild in place would show them the reset maximum (no obstacle) for a moment.
    static uint8_t scratch[FIELD_ROW_CELLS * FIELD_ROW_CELLS];
    int grown_min_x = clamp_cell_coordinate(min_x - MAX_CLEARANCE_CELLS);
    int grown_min_y = clamp_cell_coordinate(min_y - MAX_CLEARANCE_CELLS);
    int grown_max_x = clamp_cell_coordinate(max_x + MAX_CLEARANCE_CELLS);
    int grown_max_y = clamp_cell_coordinate(max_y + MAX_CLEARANCE_CELLS);

    // The copy gives the sweeps the final distances of the cells outside the grown box. With
    // them, the rebuilt distances are exact.
    memcpy(scratch, field, sizeof scratch);
    for (int cell_y = grown_min_y; cell_y <= grown_max_y; cell_y++) {
        for (int cell_x = grown_min_x; cell_x <= grown_max_x; cell_x++) {
            bool is_blocking = gc_get_cell(cell_x, cell_y) > terrain_class;
            scratch[get_field_index(cell_x, cell_y)] = is_blocking ? 0 : MAX_CLEARANCE_CELLS;
        }
    }
    run_clearance_sweeps(scratch, grown_min_x, grown_min_y, grown_max_x, grown_max_y);

    // Only the grown box goes back to the field, row by row.
    int grown_row_cells = grown_max_x - grown_min_x + 1;
    for (int cell_y = grown_min_y; cell_y <= grown_max_y; cell_y++) {
        int row_index = get_field_index(grown_min_x, cell_y);
        memcpy(&field[row_index], &scratch[row_index], (size_t)grown_row_cells);
    }
}


// `is_cell_in_disc` tells whether the center of a grid cell lies within a recorded disc.
static bool is_cell_in_disc(const BlockedDisc *disc, int cell_x, int cell_y) {
    V2 offset = sub(sim_get_cell_center(cell_x, cell_y), disc->center);
    return length_squared(offset) <= disc->radius * disc->radius;
}


// `is_cell_in_other_disc` tells whether the center of a grid cell lies within a recorded disc
// other than `disc`.
static bool is_cell_in_other_disc(const BlockedDisc *disc, int cell_x, int cell_y) {
    for (int disc_index = 0; disc_index < MAX_BLOCKED_DISCS; disc_index++) {
        const BlockedDisc *other = &blocked_discs[disc_index];
        if (other != disc && other->is_used && is_cell_in_disc(other, cell_x, cell_y))
            return true;
    }
    return false;
}


// `add_blocked_disc` records a disc and its cell box in a free table entry, and returns the
// entry. It returns `NULL` when the box is too large to store or the table is full; the disc
// is then still blocked, but cannot be unblocked.
static BlockedDisc *add_blocked_disc(V2 center, float radius, int min_x, int min_y, int max_x,
                                     int max_y) {
    bool does_box_fit = max_x - min_x < MAX_DISC_BOX_CELLS && max_y - min_y < MAX_DISC_BOX_CELLS;
    if (!does_box_fit)
        return NULL;
    for (int disc_index = 0; disc_index < MAX_BLOCKED_DISCS; disc_index++) {
        BlockedDisc *disc = &blocked_discs[disc_index];
        if (disc->is_used)
            continue;
        *disc = (BlockedDisc){
            .is_used = true,
            .center = center,
            .radius = radius,
            .min_x = min_x,
            .min_y = min_y,
            .max_x = max_x,
            .max_y = max_y,
        };
        return disc;
    }
    return NULL;
}


// `get_disc_cell_index` returns the index of a grid cell in the old cell values of `disc`.
static int get_disc_cell_index(const BlockedDisc *disc, int cell_x, int cell_y) {
    return (cell_y - disc->min_y) * MAX_DISC_BOX_CELLS + cell_x - disc->min_x;
}


void maps_block_map_disc(V2 center, float radius) {
    int min_x = clamp_cell_coordinate(sim_get_cell_coordinate(center.x - radius));
    int min_y = clamp_cell_coordinate(sim_get_cell_coordinate(center.y - radius));
    int max_x = clamp_cell_coordinate(sim_get_cell_coordinate(center.x + radius));
    int max_y = clamp_cell_coordinate(sim_get_cell_coordinate(center.y + radius));

    // The replaced cell values are recorded for `maps_unblock_map_disc`, unless the table cannot
    // hold the disc (`disc` is `NULL`).
    BlockedDisc *disc = add_blocked_disc(center, radius, min_x, min_y, max_x, max_y);
    float radius_squared = radius * radius;
    for (int cell_y = min_y; cell_y <= max_y; cell_y++) {
        for (int cell_x = min_x; cell_x <= max_x; cell_x++) {
            V2 offset = sub(sim_get_cell_center(cell_x, cell_y), center);
            if (length_squared(offset) > radius_squared)
                continue;
            if (disc)
                disc->cells[get_disc_cell_index(disc, cell_x, cell_y)] =
                    (uint8_t)gc_get_cell(cell_x, cell_y);
            gc_set_cell(cell_x, cell_y, GC_CELL_CLIFF);
        }
    }

    // Without a loaded map there are no fields to update.
    if (!current_clearance)
        return;
    for (int class_offset = 0; class_offset < CLEARANCE_CLASS_COUNT; class_offset++)
        lower_class_clearance(current_clearance->fields[class_offset],
                              FIRST_CLEARANCE_CLASS + class_offset, min_x, min_y, max_x, max_y);
}


// `maps_get_blocked_disc_table` returns the table as raw bytes. The heap copy that outlives a core
// reload is kept in `dropship_server.c`, since this file has no Windows code.
void *maps_get_blocked_disc_table(size_t *byte_count) {
    *byte_count = sizeof blocked_discs;
    return blocked_discs;
}


bool maps_unblock_map_disc(V2 center) {
    // The recorded disc has its center within `SAME_DISC_METERS` of `center`.
    BlockedDisc *disc = NULL;
    for (int disc_index = 0; disc_index < MAX_BLOCKED_DISCS && !disc; disc_index++) {
        BlockedDisc *candidate = &blocked_discs[disc_index];
        V2 offset = sub(candidate->center, center);
        bool is_near = length_squared(offset) <= SAME_DISC_METERS * SAME_DISC_METERS;
        if (candidate->is_used && is_near)
            disc = candidate;
    }
    if (!disc)
        return false;

    // The old values go back, except in cells that another recorded disc covers: restoring them
    // would open the ground under a dropship that still stands.
    for (int cell_y = disc->min_y; cell_y <= disc->max_y; cell_y++) {
        for (int cell_x = disc->min_x; cell_x <= disc->max_x; cell_x++) {
            if (!is_cell_in_disc(disc, cell_x, cell_y) ||
                is_cell_in_other_disc(disc, cell_x, cell_y))
                continue;
            gc_set_cell(cell_x, cell_y, disc->cells[get_disc_cell_index(disc, cell_x, cell_y)]);
        }
    }
    disc->is_used = false;

    // Without a loaded map there are no fields to update.
    if (!current_clearance)
        return true;
    for (int class_offset = 0; class_offset < CLEARANCE_CLASS_COUNT; class_offset++)
        raise_class_clearance(current_clearance->fields[class_offset],
                              FIRST_CLEARANCE_CLASS + class_offset, disc->min_x, disc->min_y,
                              disc->max_x, disc->max_y);
    return true;
}


// `get_mark_index` returns the index of a grid cell in `cell_marks`.
static int get_mark_index(int cell_x, int cell_y) {
    return cell_y * GC_GRID_SIZE + cell_x;
}


// `get_first_center_cell` returns the lowest cell coordinate with a cell center at or above
// `min_meters`. The center of cell `i` lies at (`i` + 0.5) cells.
static int get_first_center_cell(float min_meters) {
    return (int)ceilf(min_meters / GC_CELL_METERS - 0.5f);
}


// `get_last_center_cell` returns the highest cell coordinate with a cell center at or below
// `max_meters`.
static int get_last_center_cell(float max_meters) {
    return (int)floorf(max_meters / GC_CELL_METERS - 0.5f);
}


// `mark_rect_cells` marks the cells with centers inside `rect` as covered.
static void mark_rect_cells(MapRect rect) {
    // Each bound may lie one cell past the grid: a first cell up to `GC_GRID_SIZE`, a last cell
    // down to -1. Clamped to the edges, a rectangle outside the grid would mark an edge row.
    int min_x = sim_clamp_int(get_first_center_cell(rect.min_corner.x), 0, GC_GRID_SIZE);
    int min_y = sim_clamp_int(get_first_center_cell(rect.min_corner.y), 0, GC_GRID_SIZE);
    int max_x = sim_clamp_int(get_last_center_cell(rect.max_corner.x), -1, GC_GRID_SIZE - 1);
    int max_y = sim_clamp_int(get_last_center_cell(rect.max_corner.y), -1, GC_GRID_SIZE - 1);
    for (int cell_y = min_y; cell_y <= max_y; cell_y++) {
        for (int cell_x = min_x; cell_x <= max_x; cell_x++)
            cell_marks[get_mark_index(cell_x, cell_y)] = CELL_COVERED;
    }
}


// `find_nearby_value` returns the most common value of the uncovered cells around a cell. It
// tries the square windows of `NEARBY_WINDOW_RADII` and stops at the first window that holds
// any. When even the largest window holds none, it returns the cell value unchanged.
static int find_nearby_value(int cell_x, int cell_y) {
    int radius_count = sizeof NEARBY_WINDOW_RADII / sizeof NEARBY_WINDOW_RADII[0];
    for (int radius_index = 0; radius_index < radius_count; radius_index++) {
        // Uncovered cells in the window, counted per cell value from 0 to `GC_CELL_CLIFF`.
        int radius = NEARBY_WINDOW_RADII[radius_index];
        int value_counts[GC_CELL_CLIFF + 1] = {0};
        bool has_uncovered_cell = false;
        int max_near_x = clamp_cell_coordinate(cell_x + radius);
        int max_near_y = clamp_cell_coordinate(cell_y + radius);
        for (int near_y = clamp_cell_coordinate(cell_y - radius); near_y <= max_near_y; near_y++) {
            for (int near_x = clamp_cell_coordinate(cell_x - radius); near_x <= max_near_x;
                 near_x++) {
                if (cell_marks[get_mark_index(near_x, near_y)] != CELL_UNCOVERED)
                    continue;
                value_counts[gc_get_cell(near_x, near_y)]++;
                has_uncovered_cell = true;
            }
        }
        if (!has_uncovered_cell)
            continue;

        // A tie goes to the lower value. A lower value never blocks more terrain classes.
        int common_value = 0;
        for (int value = 1; value <= GC_CELL_CLIFF; value++) {
            if (value_counts[value] > value_counts[common_value])
                common_value = value;
        }
        return common_value;
    }

    // A test of the tree removal rules over the 57 mission grids never reached this case.
    return gc_get_cell(cell_x, cell_y);
}


// `maps_unblock_map_rects` gives each cell with its center inside one of `rects` the most common
// value of the nearby cells outside all of them, when that value blocks less. It returns the
// number of changed cells.
int maps_unblock_map_rects(const MapRect *rects, int rect_count) {
    memset(cell_marks, CELL_UNCOVERED, sizeof cell_marks);
    for (int rect_index = 0; rect_index < rect_count; rect_index++)
        mark_rect_cells(rects[rect_index]);

    // Only covered cells change, and `find_nearby_value` reads only uncovered cells. The new
    // values then do not depend on the order of the cell scan.
    int changed_count = 0;
    for (int cell_y = 0; cell_y < GC_GRID_SIZE; cell_y++) {
        for (int cell_x = 0; cell_x < GC_GRID_SIZE; cell_x++) {
            if (cell_marks[get_mark_index(cell_x, cell_y)] != CELL_COVERED)
                continue;
            int old_value = gc_get_cell(cell_x, cell_y);
            int target_value = min_int(old_value, find_nearby_value(cell_x, cell_y));
            if (target_value == old_value)
                continue;
            gc_set_cell(cell_x, cell_y, target_value);
            changed_count++;
        }
    }

    // The changed grid has a new hash and gets its own fields. The fields of the unchanged grid
    // stay cached for a later load of the map with the tree removal off.
    if (changed_count > 0)
        current_clearance = get_or_build_map_clearance();
    return changed_count;
}


void maps_load_map(const char *name) {
    // A map lies in the single-player or the multiplayer mission folder, in a folder of its
    // own name. A file of the wrong size ends the search as a failure.
    static uint8_t slp_bytes[SLP_FILE_BYTES];
    const char *path_formats[] = {"%s/MISSIONS/%s/%s.SLP", "%s/MULTIPLAYER/MISSIONS/%s/%s.SLP"};
    int format_count = sizeof path_formats / sizeof path_formats[0];
    for (int format_index = 0; format_index < format_count; format_index++) {
        char path[MAX_PATH_LENGTH];
        snprintf(path, sizeof path, path_formats[format_index], maps_dir, name, name);
        FILE *file = fopen(path, "rb");
        if (!file)
            continue;
        size_t byte_count = fread(slp_bytes, 1, sizeof slp_bytes, file);
        fclose(file);
        if (byte_count != sizeof slp_bytes)
            break;
        gc_load_slp(slp_bytes);
        maps_select_map_clearance(name);
        return;
    }

    fprintf(stderr, "cannot load map %s from %s (extract Missions.sdf with tools/common/sdf.py)\n",
            name, maps_dir);
    exit(EXIT_FAILURE);
}


bool maps_is_circle_clear(V2 point, float radius, int terrain_class) {
    // Fast test: the clearance of the center cell already holds the whole circle.
    int point_cell_x = sim_get_cell_coordinate(point.x);
    int point_cell_y = sim_get_cell_coordinate(point.y);
    if (radius < maps_get_clearance_meters(point_cell_x, point_cell_y, terrain_class))
        return true;

    // Exact test against each blocking cell under the bounding box of the circle.
    int min_cell_x = sim_get_cell_coordinate(point.x - radius);
    int max_cell_x = sim_get_cell_coordinate(point.x + radius);
    int min_cell_y = sim_get_cell_coordinate(point.y - radius);
    int max_cell_y = sim_get_cell_coordinate(point.y + radius);
    float radius_squared = radius * radius;
    for (int cell_y = min_cell_y; cell_y <= max_cell_y; cell_y++) {
        for (int cell_x = min_cell_x; cell_x <= max_cell_x; cell_x++) {
            if (gc_get_cell(cell_x, cell_y) <= terrain_class)
                continue;
            V2 closest = sim_get_closest_cell_point(cell_x, cell_y, point);
            V2 to_closest = sub(closest, point);
            if (length_squared(to_closest) < radius_squared)
                return false;
        }
    }
    return true;
}


bool maps_is_line_clear(V2 from, V2 to, int terrain_class) {
    return gc_cast_ray(from.x, from.y, to.x, to.y, terrain_class) == GC_RAY_CLEAR;
}


bool maps_is_way_clear(const Unit *unit, V2 point) {
    return maps_is_line_clear(unit->position, point, unit->unit_type->terrain_class);
}
