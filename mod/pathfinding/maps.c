// Map loading, and the terrain clearance tests of the simulator and the mod. A clearance field
// holds, for each grid cell, the distance in cells to the nearest cell that blocks a terrain
// class. With it, `is_circle_clear` accepts most circles after one lookup, without testing
// every cell under the circle.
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

// Taken off each clearance, which makes the one-lookup test of `is_circle_clear` slightly
// stricter. TODO: confirm the reason for the margin.
#define CLEARANCE_MARGIN_METERS 0.01f

// A field row has one extra cell on each side of the grid. These border cells stay 0, so the
// area outside the grid counts as blocking, and the sweeps need no bounds checks.
#define FIELD_ROW_CELLS (GC_GRID_SIZE + 2)

// Number of maps whose fields stay in memory. A scenario run loads its map each time, and
// building both fields again would repeat two sweeps over the whole grid.
#define MAX_CACHED_MAPS 8

// Each sweep reads the 4 neighbors that it has already visited.
#define SWEEP_NEIGHBOR_COUNT 4

const char *maps_dir = "build/sdf/Missions";
char map_name[MAP_NAME_SIZE];

// Cached clearance fields of one map, one per terrain class from `FIRST_CLEARANCE_CLASS` on.
typedef struct {
    char map_name[MAP_NAME_SIZE];
    uint8_t *fields[CLEARANCE_CLASS_COUNT];
} MapClearance;

static MapClearance map_clearances[MAX_CACHED_MAPS];
static int cached_map_count;
static MapClearance *current_clearance;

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


// `get_or_build_map_clearance` returns the cached fields of the map `map_name`. A map that is
// not cached gets new fields, built from the game grid; when the cache is full, they replace
// the fields of the last cached map.
static MapClearance *get_or_build_map_clearance(void) {
    for (int cache_index = 0; cache_index < cached_map_count; cache_index++) {
        MapClearance *cached = &map_clearances[cache_index];
        if (strcmp(cached->map_name, map_name) == 0)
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
    snprintf(entry->map_name, sizeof entry->map_name, "%s", map_name);
    for (int class_offset = 0; class_offset < CLEARANCE_CLASS_COUNT; class_offset++)
        build_class_clearance(entry->fields[class_offset], FIRST_CLEARANCE_CLASS + class_offset);
    return entry;
}


float get_clearance_meters(int cell_x, int cell_y, int terrain_class) {
    int class_offset = terrain_class - FIRST_CLEARANCE_CLASS;
    bool is_known_class = class_offset >= 0 && class_offset < CLEARANCE_CLASS_COUNT;
    if (!is_known_class || !current_clearance || gc_is_outside_grid(cell_x, cell_y))
        return 0;

    // Stamped parked units block cells that the field does not know about, so the nearer of
    // the field distance and the stamp box distance counts.
    const uint8_t *field = current_clearance->fields[class_offset];
    int field_cells = field[get_field_index(cell_x, cell_y)];
    int stamp_cells = get_stamp_distance_cells(cell_x, cell_y);
    int distance_cells = min_int(field_cells, stamp_cells);

    // A blocking cell `distance_cells` away along x or y leaves `distance_cells` - 1 free cells
    // between it and this cell, so every point of this cell is at least that far from it.
    //
    //   [ this ][ free ][ free ][ blocking ]       distance_cells = 3
    //          |<-- 2 cells --->|
    //
    if (distance_cells <= 1)
        return 0;
    return (distance_cells - 1) * GC_CELL_METERS - CLEARANCE_MARGIN_METERS;
}


void select_map_clearance(const char *name) {
    snprintf(map_name, sizeof map_name, "%s", name);
    current_clearance = get_or_build_map_clearance();
}


static int clamp_cell_coordinate(int coordinate) {
    return clamp_int(coordinate, 0, GC_GRID_SIZE - 1);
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


void block_map_disc(V2 center, float radius) {
    int min_x = clamp_cell_coordinate(get_cell_coordinate(center.x - radius));
    int min_y = clamp_cell_coordinate(get_cell_coordinate(center.y - radius));
    int max_x = clamp_cell_coordinate(get_cell_coordinate(center.x + radius));
    int max_y = clamp_cell_coordinate(get_cell_coordinate(center.y + radius));
    float radius_squared = radius * radius;
    for (int cell_y = min_y; cell_y <= max_y; cell_y++) {
        for (int cell_x = min_x; cell_x <= max_x; cell_x++) {
            V2 offset = sub(get_cell_center(cell_x, cell_y), center);
            if (length_squared(offset) <= radius_squared)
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

void load_map(const char *name) {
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
        select_map_clearance(name);
        return;
    }

    fprintf(stderr, "cannot load map %s from %s (extract Missions.sdf with tools/common/sdf.py)\n",
            name,
            maps_dir);
    exit(EXIT_FAILURE);
}


bool is_circle_clear(V2 point, float radius, int terrain_class) {
    // Fast test: the clearance of the center cell already holds the whole circle.
    int point_cell_x = get_cell_coordinate(point.x);
    int point_cell_y = get_cell_coordinate(point.y);
    if (radius < get_clearance_meters(point_cell_x, point_cell_y, terrain_class))
        return true;

    // Exact test against each blocking cell under the bounding box of the circle.
    int min_cell_x = get_cell_coordinate(point.x - radius);
    int max_cell_x = get_cell_coordinate(point.x + radius);
    int min_cell_y = get_cell_coordinate(point.y - radius);
    int max_cell_y = get_cell_coordinate(point.y + radius);
    float radius_squared = radius * radius;
    for (int cell_y = min_cell_y; cell_y <= max_cell_y; cell_y++) {
        for (int cell_x = min_cell_x; cell_x <= max_cell_x; cell_x++) {
            if (gc_get_cell(cell_x, cell_y) <= terrain_class)
                continue;
            V2 closest = get_closest_cell_point(cell_x, cell_y, point);
            V2 to_closest = sub(closest, point);
            if (length_squared(to_closest) < radius_squared)
                return false;
        }
    }
    return true;
}


bool is_line_clear(V2 from, V2 to, int terrain_class) {
    return gc_cast_ray(from.x, from.y, to.x, to.y, terrain_class) == GC_RAY_CLEAR;
}


bool is_way_clear(const Unit *unit, V2 point) {
    return is_line_clear(unit->position, point, unit->unit_type->terrain_class);
}
