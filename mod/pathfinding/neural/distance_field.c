// Distance fields of the neural pathing: for each squad, a field holds the travel cost from each
// cell near its route to the destination cell. The fields cover only a band around the route
// that the base game search found. They are then much faster to compute than fields over the
// whole grid.
//
// Costs are counted in thirds of a cell side. A straight step costs 3 and a diagonal step 4; the
// ratio 4 / 3 approximates sqrt(2) with small whole numbers. Entering a cell near blocking
// terrain adds up to `WALL_COST_THIRDS`; ways along walls then cost more.
//
//   Step costs from the cell C to its 8 neighbors:
//
//     4 3 4
//     3 C 3
//     4 3 4

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "neural.h"
#include "distance_field.h"

#define CELL_COUNT (GC_GRID_SIZE * GC_GRID_SIZE)
#define ROUTE_BAND_METERS 60.0f        // half width of the band around the route
#define STRAIGHT_STEP_THIRDS 3
#define DIAGONAL_STEP_THIRDS 4
#define WALL_COST_THIRDS 6                          // added cost at zero clearance; TODO: confirm
#define VEHICLE_CLEARANCE_TARGET_METERS 6.0f        // clearance with no added cost
#define INFANTRY_CLEARANCE_TARGET_METERS 2.0f
#define BLOCKED_COST 255        // added cost of cells the class cannot enter
// Dial's algorithm keeps one bucket per pending cost. A step adds at most the diagonal cost
// plus the wall cost. With one bucket more than that, the buckets can be reused in a circle
// without holding two pending costs in one bucket.
#define BUCKET_COUNT (DIAGONAL_STEP_THIRDS + WALL_COST_THIRDS + 1)
#define MIN_BUCKET_CAPACITY 4096        // cells in a bucket at its first growth
#define NEIGHBOR_COUNT 8
#define COST_CLASS_COUNT 4        // terrain classes 0 to 3, one per cell value
#define VEHICLE_TERRAIN_CLASS 1
// Cost of cells outside the band. It is one below `UNREACHED_THIRDS`, and `UNREACHED_THIRDS`
// marks band cells that the field has not reached.
#define OUTSIDE_BAND_THIRDS 0xfffe
#define ENTRY_REACH_CELLS 8        // search radius for a band cell near a point
#define NO_SIDE_STEP (-1)
#define NO_STEP (-1)

// `DistanceField` holds the costs of one squad field over a box of grid cells that encloses the
// route band. The box starts at grid cell (`origin_x`, `origin_y`), and `cost_thirds` holds its
// cells row by row.
struct DistanceField {
    bool is_valid;
    int terrain_class;
    int origin_x;
    int origin_y;
    int width;
    int height;
    uint16_t *cost_thirds;
};

// `Bucket` holds the box indexes of the cells that wait in Dial's algorithm with one cost. The
// array grows as needed and is kept between fields.
typedef struct {
    int *cell_indices;
    int count;
    int capacity;
} Bucket;

// `FieldStep` describes the step to one of the 8 neighbor cells. For a diagonal step, the side
// indexes name the two straight steps that it passes between in `FIELD_STEPS`.
typedef struct {
    int offset_x;
    int offset_y;
    int cost_thirds;
    int side_a_index;
    int side_b_index;
} FieldStep;

// `BandEntry` is the band cell where a point enters a field, with the cost from the
// point to the destination through that cell.
typedef struct {
    int cell_x;
    int cell_y;
    int cost_thirds;
} BandEntry;

// The straight steps come first. Otherwise, `relax_neighbors()` would test a diagonal step
// before it knows whether its two side cells are free.
static const FieldStep FIELD_STEPS[NEIGHBOR_COUNT] = {
    {
        .offset_x = 1,
        .offset_y = 0,
        .cost_thirds = STRAIGHT_STEP_THIRDS,
        .side_a_index = NO_SIDE_STEP,
        .side_b_index = NO_SIDE_STEP,
    },
    {
        .offset_x = -1,
        .offset_y = 0,
        .cost_thirds = STRAIGHT_STEP_THIRDS,
        .side_a_index = NO_SIDE_STEP,
        .side_b_index = NO_SIDE_STEP,
    },
    {
        .offset_x = 0,
        .offset_y = 1,
        .cost_thirds = STRAIGHT_STEP_THIRDS,
        .side_a_index = NO_SIDE_STEP,
        .side_b_index = NO_SIDE_STEP,
    },
    {
        .offset_x = 0,
        .offset_y = -1,
        .cost_thirds = STRAIGHT_STEP_THIRDS,
        .side_a_index = NO_SIDE_STEP,
        .side_b_index = NO_SIDE_STEP,
    },
    {
        .offset_x = 1,
        .offset_y = 1,
        .cost_thirds = DIAGONAL_STEP_THIRDS,
        .side_a_index = 0,        // +x step
        .side_b_index = 2,        // +y step
    },
    {
        .offset_x = 1,
        .offset_y = -1,
        .cost_thirds = DIAGONAL_STEP_THIRDS,
        .side_a_index = 0,        // +x step
        .side_b_index = 3,        // -y step
    },
    {
        .offset_x = -1,
        .offset_y = 1,
        .cost_thirds = DIAGONAL_STEP_THIRDS,
        .side_a_index = 1,        // -x step
        .side_b_index = 2,        // +y step
    },
    {
        .offset_x = -1,
        .offset_y = -1,
        .cost_thirds = DIAGONAL_STEP_THIRDS,
        .side_a_index = 1,        // -x step
        .side_b_index = 3,        // -y step
    },
};

// One field per squad index, and one array of added costs per terrain class over the whole
// grid. The costs stay allocated for the life of the process and are filled again after
// `neural_forget_distance_fields()`. The buckets are per thread. Otherwise, worker threads that
// compute the fields of several squads at the same time would share them.
static DistanceField fields[MAX_SQUADS];
static uint8_t *added_costs[COST_CLASS_COUNT];
static bool are_costs_current[COST_CLASS_COUNT];
static _Thread_local Bucket buckets[BUCKET_COUNT];

// `get_grid_cell_index` returns the index of a cell in arrays that cover the whole grid row by
// row, such as the added costs.
static int get_grid_cell_index(int cell_x, int cell_y) {
    return cell_y * GC_GRID_SIZE + cell_x;
}


// `get_clearance_target` returns the clearance from blocking terrain for `terrain_class`; above
// it, a cell gets no added cost. Infantry gets a lower target; TODO: confirm the reason.
static float get_clearance_target(int terrain_class) {
    if (terrain_class == INFANTRY_TERRAIN_CLASS)
        return INFANTRY_CLEARANCE_TARGET_METERS;
    return VEHICLE_CLEARANCE_TARGET_METERS;
}


// `fill_added_costs` fills `costs` with the added cost of entering each grid cell for
// `terrain_class`. The cost grows linearly from 0 at the clearance target to
// `WALL_COST_THIRDS` at zero clearance, and cells the class cannot enter get `BLOCKED_COST`.
static void fill_added_costs(uint8_t *costs, int terrain_class) {
    float target = get_clearance_target(terrain_class);
    for (int cell_y = 0; cell_y < GC_GRID_SIZE; cell_y++) {
        for (int cell_x = 0; cell_x < GC_GRID_SIZE; cell_x++) {
            int i = get_grid_cell_index(cell_x, cell_y);

            // Cell values above the terrain class are terrain that the class cannot enter.
            if (gc_get_cell(cell_x, cell_y) > terrain_class) {
                costs[i] = BLOCKED_COST;
                continue;
            }
            float c = maps_get_clearance_meters(cell_x, cell_y, terrain_class);        // clearance
            float shortfall = fmaxf(0, 1 - c / target);
            costs[i] = (uint8_t)lroundf(WALL_COST_THIRDS * shortfall);
        }
    }
}


// `get_added_costs` returns the added costs of `terrain_class` for the current map, or NULL
// for an unknown class or when memory runs out. It allocates and fills the array on first use
// after a map change.
static const uint8_t *get_added_costs(int terrain_class) {
    if (terrain_class < 0 || terrain_class >= COST_CLASS_COUNT)
        return NULL;
    if (!added_costs[terrain_class])
        added_costs[terrain_class] = malloc(CELL_COUNT);

    // The array is filled again only after `neural_forget_distance_fields()` marked it stale.
    uint8_t *costs = added_costs[terrain_class];
    if (costs && !are_costs_current[terrain_class]) {
        fill_added_costs(costs, terrain_class);
        are_costs_current[terrain_class] = true;
    }
    return costs;
}


// `push_cell` adds the box index `cell_index` to `bucket`, and doubles the bucket capacity when
// it is full. It returns false when memory runs out.
static bool push_cell(Bucket *bucket, int cell_index) {
    if (bucket->count == bucket->capacity) {
        int capacity = bucket->capacity ? 2 * bucket->capacity : MIN_BUCKET_CAPACITY;
        int *grown = realloc(bucket->cell_indices, sizeof(int) * (size_t)capacity);
        if (!grown)
            return false;
        bucket->cell_indices = grown;
        bucket->capacity = capacity;
    }
    bucket->cell_indices[bucket->count] = cell_index;
    bucket->count++;
    return true;
}


// `is_in_box` tells whether the box coordinates (`box_x`, `box_y`), counted from the box
// origin, lie inside the box of `field`.
static bool is_in_box(const DistanceField *field, int box_x, int box_y) {
    bool is_above_origin = box_x >= 0 && box_y >= 0;
    return is_above_origin && box_x < field->width && box_y < field->height;
}


// `get_box_thirds` returns the field cost of the grid cell (`cell_x`, `cell_y`). Cells outside
// the box count as outside the band.
static int get_box_thirds(const DistanceField *field, int cell_x, int cell_y) {
    int x = cell_x - field->origin_x;
    int y = cell_y - field->origin_y;
    if (!is_in_box(field, x, y))
        return OUTSIDE_BAND_THIRDS;
    return field->cost_thirds[y * field->width + x];
}


// `relax_neighbors` lowers the cost of each neighbor of the box cell `cell_index` that a step
// from it reaches more cheaply, and queues the neighbor in the bucket of its new cost. It adds
// the number of queued cells to `pushed_count`, and returns false when memory runs out.
static bool relax_neighbors(DistanceField *field, const uint8_t *costs, int cell_index,
                            int cost_thirds, int *pushed_count) {
    int box_x = cell_index % field->width;
    int box_y = cell_index / field->width;
    bool is_step_free[NEIGHBOR_COUNT];
    for (int step_index = 0; step_index < NEIGHBOR_COUNT; step_index++) {
        const FieldStep *step = &FIELD_STEPS[step_index];
        is_step_free[step_index] = false;
        int x = box_x + step->offset_x;
        int y = box_y + step->offset_y;
        if (!is_in_box(field, x, y))
            continue;

        // A diagonal step needs both side cells free. Otherwise, it would cut the corner of
        // blocking terrain or of the band edge.
        //
        //     a D      step from C to the diagonal neighbor D, between its side cells a and b
        //     C b
        //
        bool is_diagonal = step->side_a_index != NO_SIDE_STEP;
        bool are_sides_free = is_diagonal && is_step_free[step->side_a_index];
        are_sides_free = are_sides_free && is_step_free[step->side_b_index];
        if (is_diagonal && !are_sides_free)
            continue;
        int n = y * field->width + x;        // box index of the neighbor cell
        int grid_index = get_grid_cell_index(field->origin_x + x, field->origin_y + y);
        bool is_outside = field->cost_thirds[n] == OUTSIDE_BAND_THIRDS;
        if (is_outside || costs[grid_index] == BLOCKED_COST)
            continue;
        is_step_free[step_index] = true;

        // The step cost includes the added cost of the cell it enters.
        int reached_thirds = cost_thirds + step->cost_thirds + costs[grid_index];
        if (reached_thirds >= field->cost_thirds[n])
            continue;
        field->cost_thirds[n] = (uint16_t)reached_thirds;
        if (!push_cell(&buckets[reached_thirds % BUCKET_COUNT], n))
            return false;
        (*pushed_count)++;
    }
    return true;
}


// `spread_field` computes the cost of the cheapest way from the box cell `start_index` to each
// band cell with Dial's algorithm, and returns false when memory runs out. Dial's algorithm is
// a Dijkstra search with one queue bucket per cost, emptied in order of increasing cost.
static bool spread_field(DistanceField *field, const uint8_t *costs, int start_index) {
    for (int bucket_index = 0; bucket_index < BUCKET_COUNT; bucket_index++)
        buckets[bucket_index].count = 0;
    field->cost_thirds[start_index] = 0;
    if (!push_cell(&buckets[0], start_index))
        return false;

    // `waiting_count` counts the queued cells in all buckets, and the search ends when it
    // reaches 0. A cell is skipped as a stale entry when its cost dropped after it was queued.
    int waiting_count = 1;
    for (int cost_thirds = 0; waiting_count > 0; cost_thirds++) {
        Bucket *bucket = &buckets[cost_thirds % BUCKET_COUNT];
        while (bucket->count > 0) {
            bucket->count--;
            waiting_count--;
            int cell_index = bucket->cell_indices[bucket->count];
            if (field->cost_thirds[cell_index] != cost_thirds)
                continue;
            if (!relax_neighbors(field, costs, cell_index, cost_thirds, &waiting_count))
                return false;
        }
    }
    return true;
}


// `mark_segment_band` adds to the band of `field` the box cells with centers within
// `ROUTE_BAND_METERS` of the route segment from `from` to `to`. It marks them as not reached.
//
//       .--------------------------------.
//      /                                  \
//     |     from o--------------o to       |   band: a capsule of radius `ROUTE_BAND_METERS`
//      \                                  /
//       '--------------------------------'
//
static void mark_segment_band(DistanceField *field, V2 from, V2 to) {
    float band_meters = ROUTE_BAND_METERS;
    int low_x = sim_get_cell_coordinate(fminf(from.x, to.x) - band_meters) - field->origin_x;
    int high_x = sim_get_cell_coordinate(fmaxf(from.x, to.x) + band_meters) - field->origin_x;
    int low_y = sim_get_cell_coordinate(fminf(from.y, to.y) - band_meters) - field->origin_y;
    int high_y = sim_get_cell_coordinate(fmaxf(from.y, to.y) + band_meters) - field->origin_y;
    low_x = sim_clamp_int(low_x, 0, field->width - 1);
    low_y = sim_clamp_int(low_y, 0, field->height - 1);
    high_x = sim_clamp_int(high_x, 0, field->width - 1);
    high_y = sim_clamp_int(high_y, 0, field->height - 1);

    // Test only the cells in the bounding box of the segment, widened by the band width.
    for (int y = low_y; y <= high_y; y++) {
        for (int x = low_x; x <= high_x; x++) {
            V2 center = sim_get_cell_center(field->origin_x + x, field->origin_y + y);
            V2 closest = coordination_get_closest_segment_point(center, from, to);
            V2 offset = sub(closest, center);
            if (length_squared(offset) <= band_meters * band_meters)
                field->cost_thirds[y * field->width + x] = UNREACHED_THIRDS;
        }
    }
}


// `set_band_box` sets the box of `field` to the bounding box of the route `points`, widened by
// the band width plus one cell and clipped to the grid. It sizes the cost array for the box and
// marks every cell as outside the band. It returns false when memory runs out.
static bool set_band_box(DistanceField *field, const V2 *points, int point_count) {
    V2 low = points[0];
    V2 high = points[0];
    for (int point_index = 1; point_index < point_count; point_index++) {
        const V2 *point = &points[point_index];
        low = v2(fminf(low.x, point->x), fminf(low.y, point->y));
        high = v2(fmaxf(high.x, point->x), fmaxf(high.y, point->y));
    }
    float margin = ROUTE_BAND_METERS + GC_CELL_METERS;
    int min_x = sim_get_cell_coordinate(low.x - margin);
    int min_y = sim_get_cell_coordinate(low.y - margin);
    int max_x = sim_get_cell_coordinate(high.x + margin);
    int max_y = sim_get_cell_coordinate(high.y + margin);
    field->origin_x = sim_clamp_int(min_x, 0, GC_GRID_SIZE - 1);
    field->origin_y = sim_clamp_int(min_y, 0, GC_GRID_SIZE - 1);
    max_x = sim_clamp_int(max_x, 0, GC_GRID_SIZE - 1);
    max_y = sim_clamp_int(max_y, 0, GC_GRID_SIZE - 1);
    field->width = max_x - field->origin_x + 1;
    field->height = max_y - field->origin_y + 1;

    size_t cell_count = (size_t)field->width * (size_t)field->height;
    uint16_t *cost_thirds = realloc(field->cost_thirds, sizeof(uint16_t) * cell_count);
    if (!cost_thirds)
        return false;
    field->cost_thirds = cost_thirds;
    for (size_t cell_index = 0; cell_index < cell_count; cell_index++)
        field->cost_thirds[cell_index] = OUTSIDE_BAND_THIRDS;
    return true;
}


// `neural_compute_squad_field` computes the distance field of `squad` toward its destination
// over a band around its route of at least one point. It returns false, and leaves no field for
// the squad, when the destination is off the grid, blocked, or outside the band box, or when
// memory runs out.
bool neural_compute_squad_field(const Squad *squad) {
    DistanceField *field = &fields[squad->squad_index];
    field->is_valid = false;
    field->terrain_class = squad->unit_type->terrain_class;
    const uint8_t *costs = get_added_costs(field->terrain_class);
    int dest_x = sim_get_cell_coordinate(squad->destination.x);
    int dest_y = sim_get_cell_coordinate(squad->destination.y);
    bool is_outside_grid = gc_is_outside_grid(dest_x, dest_y);
    if (!costs || squad->route_count < 1 || is_outside_grid)
        return false;
    if (costs[get_grid_cell_index(dest_x, dest_y)] == BLOCKED_COST)
        return false;

    // The band covers each route segment and the segment from the route end to the destination.
    if (!set_band_box(field, squad->route, squad->route_count))
        return false;
    for (int point_index = 1; point_index < squad->route_count; point_index++)
        mark_segment_band(field, squad->route[point_index - 1], squad->route[point_index]);
    mark_segment_band(field, squad->route[squad->route_count - 1], squad->destination);

    // The field spreads from the destination cell. The box encloses only the route points,
    // widened by the band width and one cell. A route that ends far from the destination would
    // put this cell outside the box, and `spread_field` would write outside `cost_thirds`.
    int start_x = dest_x - field->origin_x;
    int start_y = dest_y - field->origin_y;
    if (!is_in_box(field, start_x, start_y))
        return false;
    int start_index = start_y * field->width + start_x;
    field->is_valid = spread_field(field, costs, start_index);
    return field->is_valid;
}


// `neural_find_squad_field` returns the distance field of `squad`, or NULL when it has none.
const DistanceField *neural_find_squad_field(const Squad *squad) {
    const DistanceField *field = &fields[squad->squad_index];
    return field->is_valid ? field : NULL;
}


// `neural_prepare_distance_fields` fills the added costs of vehicles and infantry for the current
// map. Call it before several threads compute fields at once, as `--neuralparallel` does on
// worker threads. Otherwise, the threads could fill the shared added costs at the same time.
void neural_prepare_distance_fields(void) {
    get_added_costs(VEHICLE_TERRAIN_CLASS);
    get_added_costs(INFANTRY_TERRAIN_CLASS);
}


// `neural_forget_distance_fields` drops the fields of all squads and marks the added costs stale.
// Call it after a map load. Otherwise, the fields and costs of the old map would stay in use.
void neural_forget_distance_fields(void) {
    for (int squad_index = 0; squad_index < MAX_SQUADS; squad_index++)
        fields[squad_index].is_valid = false;
    for (int class_index = 0; class_index < COST_CLASS_COUNT; class_index++)
        are_costs_current[class_index] = false;
}


// `is_reached` tells whether `cost_thirds` is the cost of a band cell that the field reached.
// It is false both outside the band and on band cells with no way to the destination.
static bool is_reached(int cost_thirds) {
    return cost_thirds < OUTSIDE_BAND_THIRDS;
}


// `find_band_entry` finds the reached cell where the grid cell (`cell_x`, `cell_y`)
// enters the field: the cell itself when reached, else the nearby reached cell with the lowest
// sum of its cost and the straight distance to it. It returns false when there is none.
static bool find_band_entry(const DistanceField *field, int cell_x, int cell_y, BandEntry *entry) {
    entry->cell_x = cell_x;
    entry->cell_y = cell_y;
    entry->cost_thirds = get_box_thirds(field, cell_x, cell_y);
    if (is_reached(entry->cost_thirds))
        return true;

    // Search a square of cells around the cell. The straight distance ignores terrain.
    float best_thirds = (float)UNREACHED_THIRDS;
    int r = ENTRY_REACH_CELLS;        // search radius in cells
    for (int offset_y = -r; offset_y <= r; offset_y++) {
        for (int offset_x = -r; offset_x <= r; offset_x++) {
            int cost_thirds = get_box_thirds(field, cell_x + offset_x, cell_y + offset_y);
            if (!is_reached(cost_thirds))
                continue;
            float straight_cells = sqrtf((float)(offset_x * offset_x + offset_y * offset_y));
            float through_thirds = (float)cost_thirds + STRAIGHT_STEP_THIRDS * straight_cells;
            if (through_thirds < best_thirds) {
                best_thirds = through_thirds;
                entry->cell_x = cell_x + offset_x;
                entry->cell_y = cell_y + offset_y;
                entry->cost_thirds = (int)lroundf(through_thirds);
            }
        }
    }
    return best_thirds < (float)UNREACHED_THIRDS;
}


// `neural_get_field_meters` returns the field distance from `point` to the destination, or
// `UNREACHED_FIELD_METERS` when the point has no band cell nearby. Three thirds make one cell
// side.
float neural_get_field_meters(const DistanceField *field, V2 point) {
    int cell_x = sim_get_cell_coordinate(point.x);
    int cell_y = sim_get_cell_coordinate(point.y);
    BandEntry entry;
    if (!find_band_entry(field, cell_x, cell_y, &entry))
        return UNREACHED_FIELD_METERS;
    return (float)entry.cost_thirds * GC_CELL_METERS / STRAIGHT_STEP_THIRDS;
}


// `find_downhill_step` returns the index in `FIELD_STEPS` of the step to the neighbor with the
// lowest cost, or `NO_STEP` when no neighbor costs less than the cell (`cell_x`, `cell_y`), as
// at the destination.
static int find_downhill_step(const DistanceField *field, int cell_x, int cell_y) {
    int best_thirds = get_box_thirds(field, cell_x, cell_y);
    int best_index = NO_STEP;
    for (int step_index = 0; step_index < NEIGHBOR_COUNT; step_index++) {
        const FieldStep *step = &FIELD_STEPS[step_index];
        int cost_thirds = get_box_thirds(field, cell_x + step->offset_x, cell_y + step->offset_y);
        if (cost_thirds < best_thirds) {
            best_thirds = cost_thirds;
            best_index = step_index;
        }
    }
    return best_index;
}


// `neural_follow_distance_field` walks from `point` down the field toward the destination, from
// cell center to cell center, and returns the point reached once the walked length reaches
// `meters`. The walk ends earlier at the destination, and stays at `point` when it has no
// band cell nearby.
V2 neural_follow_distance_field(const DistanceField *field, V2 point, float meters) {
    BandEntry entry;
    int cell_x = sim_get_cell_coordinate(point.x);
    int cell_y = sim_get_cell_coordinate(point.y);
    if (!find_band_entry(field, cell_x, cell_y, &entry))
        return point;

    // A point outside the band first walks straight to the center of its entry cell.
    V2 reached = point;
    if (entry.cell_x != cell_x || entry.cell_y != cell_y)
        reached = sim_get_cell_center(entry.cell_x, entry.cell_y);
    float walked = len(sub(reached, point));
    cell_x = entry.cell_x;
    cell_y = entry.cell_y;
    while (walked < meters) {
        int step_index = find_downhill_step(field, cell_x, cell_y);
        if (step_index == NO_STEP)
            break;
        const FieldStep *step = &FIELD_STEPS[step_index];
        cell_x += step->offset_x;
        cell_y += step->offset_y;
        V2 center = sim_get_cell_center(cell_x, cell_y);
        walked += len(sub(center, reached));
        reached = center;
    }
    return reached;
}
