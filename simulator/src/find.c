// find.c lists random test routes on a map: it draws route ends in open terrain, searches a path
// between them with the game search, and prints how long, winding, and narrow each path is.
// The list helps pick route ends for test scenarios.

#include <stdlib.h>

#include "sim.h"
#include "simulator.h"

#define WORLD_MIN_METERS 10.0f                 // route ends stay this far inside the map edges
#define WORLD_MAX_METERS 6390.0f               // map size (6400 m) minus the same margin
#define FIND_RANDOM_SEED 12345u                // fixed seed: each call lists the same routes
#define MIN_SPOT_CLEARANCE_METERS 25.0f        // clearance needed at both route ends
#define MAX_START_ATTEMPTS 1000                // start draws before the last one is kept
#define MAX_SPOT_ATTEMPTS 2000                 // failed start and end draws together
#define MIN_ROUTE_METERS 250.0f                // shortest straight distance between route ends
#define ROUTE_RANGE_METERS 450.0f              // random part: route ends lie 250 to 700 m apart
#define FIND_SEARCH_BUDGET 500                 // node expansions; slower searches count as failed
#define TURN_DEGREES 30.0f                     // smallest direction change that counts as a turn
#define HALF_TURN_DEGREES 180
#define MEASURE_STEP_METERS 2.0f          // distance between width samples along the path
#define END_EXCLUSION_METERS 30.0f        // no width samples this close to a route end
#define HALF_WIDTH_SEARCH_CELLS 4         // radius of the disk searched by get_half_width()
#define MIN_SEGMENT_METERS 1e-3f          // shorter path segments have no usable direction
#define NO_PASSAGE_METERS 1e9f            // narrowest half width before the first sample

// Chamfer distance costs: a straight step costs 3 and a diagonal step 4. The ratio 3 : 4
// approximates 1 : sqrt(2). Distances are thus counted in thirds of a cell.
#define STRAIGHT_STEP_COST 3
#define DIAGONAL_STEP_COST 4
#define FAR_COST (1 << 28)        // distance of a cell not reached yet; far from overflow
#define NEIGHBOR_COUNT 4          // neighbors that each sweep has already visited

// Cell visit order of relax_distances(): `FORWARD_SWEEP` starts at cell (0, 0) and goes row by
// row, and `BACKWARD_SWEEP` starts at the last cell and goes the other way.
enum { FORWARD_SWEEP = 0, BACKWARD_SWEEP = 1 };

// Offset from a cell to one neighbor, and the chamfer cost of that step.
typedef struct {
    int offset_x;
    int offset_y;
    int cost;
} NeighborStep;

// Shape of a found path, computed by measure_route().
typedef struct {
    float length_meters;                      // path length from the start to the last path point
    int turn_count;                           // direction changes larger than `TURN_DEGREES`
    float narrowest_half_width_meters;        // smallest passage half width along the path
} RouteShape;

// Distance in meters from each cell to the nearest cell that blocks the measured terrain class,
// row by row (see get_cell_index()). compute_clearance() fills it.
static float *cell_clearance;


// get_cell_index returns the position of a cell in the row-by-row grid array `cell_clearance`.
static int get_cell_index(int cell_x, int cell_y) {
    return cell_y * GC_GRID_SIZE + cell_x;
}


// relax_distances runs one sweep of a two-pass chamfer distance transform: each cell takes the
// smallest distance through the 4 neighbors that the sweep has already visited. In the sketch,
// `C` is the cell, `x` marks the neighbors, and the cell row index grows downward.
//
//   forward sweep:   x x x      backward sweep:  . . .
//                    x C .                       . C x
//                    . . .                       x x x
//
static void relax_distances(int *distance_thirds, int sweep) {
    // A step of `visited_step` points back along the sweep, toward the visited cells.
    bool is_backward = sweep == BACKWARD_SWEEP;
    int visited_step = is_backward ? 1 : -1;
    const NeighborStep neighbors[NEIGHBOR_COUNT] = {
        {
            .offset_x = visited_step,
            .offset_y = 0,
            .cost = STRAIGHT_STEP_COST,
        },
        {
            .offset_x = 0,
            .offset_y = visited_step,
            .cost = STRAIGHT_STEP_COST,
        },
        {
            .offset_x = visited_step,
            .offset_y = visited_step,
            .cost = DIAGONAL_STEP_COST,
        },
        {
            .offset_x = -visited_step,
            .offset_y = visited_step,
            .cost = DIAGONAL_STEP_COST,
        },
    };

    // The backward sweep visits the cells in reverse index order.
    int cell_count = GC_GRID_SIZE * GC_GRID_SIZE;
    for (int visit_index = 0; visit_index < cell_count; visit_index++) {
        int cell_index = visit_index;
        if (is_backward)
            cell_index = cell_count - 1 - visit_index;
        int cell_x = cell_index % GC_GRID_SIZE;
        int cell_y = cell_index / GC_GRID_SIZE;
        for (int neighbor_index = 0; neighbor_index < NEIGHBOR_COUNT; neighbor_index++) {
            const NeighborStep *step = &neighbors[neighbor_index];
            int neighbor_x = cell_x + step->offset_x;
            int neighbor_y = cell_y + step->offset_y;
            if (gc_is_outside_grid(neighbor_x, neighbor_y))
                continue;
            int neighbor_cell_index = get_cell_index(neighbor_x, neighbor_y);
            int distance_via_neighbor = distance_thirds[neighbor_cell_index] + step->cost;
            if (distance_via_neighbor < distance_thirds[cell_index])
                distance_thirds[cell_index] = distance_via_neighbor;
        }
    }
}


// compute_clearance fills `cell_clearance` with the distance from each cell to the nearest cell
// that blocks units of `terrain_class`. The map edge does not count as blocking.
static void compute_clearance(int terrain_class) {
    int cell_count = GC_GRID_SIZE * GC_GRID_SIZE;
    int *distance_thirds = malloc(sizeof(int) * cell_count);
    if (!cell_clearance)
        cell_clearance = malloc(sizeof(float) * cell_count);

    // A cell blocks a unit when its terrain value exceeds the unit's terrain class.
    for (int cell_index = 0; cell_index < cell_count; cell_index++) {
        int cell_x = cell_index % GC_GRID_SIZE;
        int cell_y = cell_index / GC_GRID_SIZE;
        bool is_blocking = gc_get_cell(cell_x, cell_y) > terrain_class;
        distance_thirds[cell_index] = is_blocking ? 0 : FAR_COST;
    }

    // Two sweeps in opposite directions reach every cell from all sides. Then the distances are
    // converted from thirds of a cell to meters.
    relax_distances(distance_thirds, FORWARD_SWEEP);
    relax_distances(distance_thirds, BACKWARD_SWEEP);
    for (int cell_index = 0; cell_index < cell_count; cell_index++) {
        float cells = (float)distance_thirds[cell_index] / (float)STRAIGHT_STEP_COST;
        cell_clearance[cell_index] = cells * GC_CELL_METERS;
    }
    free(distance_thirds);
}


// get_clearance returns the clearance of the cell that holds `point`, or 0 outside the grid.
static float get_clearance(V2 point) {
    int cell_x = sim_get_cell_coordinate(point.x);
    int cell_y = sim_get_cell_coordinate(point.y);
    if (gc_is_outside_grid(cell_x, cell_y))
        return 0;
    int cell_index = get_cell_index(cell_x, cell_y);
    return cell_clearance[cell_index];
}


// get_half_width estimates the passage half width at `point` as the largest clearance within
// `HALF_WIDTH_SEARCH_CELLS` cells. On the center line of a passage, the clearance equals the half
// width, and the search finds that line from a point near a wall when the line is in the disk.
//
//   Cross section of a passage, with o = `point` and : = the passage center line:
//
//   wall |  o      :         | wall
//        |<------->|
//        half width = clearance on the center line
//
static float get_half_width(V2 point) {
    float half_width = 0;
    int r = HALF_WIDTH_SEARCH_CELLS;        // search radius in cells
    int r_squared = r * r;
    for (int offset_y = -r; offset_y <= r; offset_y++) {
        for (int offset_x = -r; offset_x <= r; offset_x++) {
            if (offset_x * offset_x + offset_y * offset_y > r_squared)
                continue;
            V2 offset = v2((float)offset_x * GC_CELL_METERS, (float)offset_y * GC_CELL_METERS);
            float clearance = get_clearance(add(point, offset));
            if (clearance > half_width)
                half_width = clearance;
        }
    }
    return half_width;
}


// draw_map_point returns a random point on the map, drawn uniformly.
static V2 draw_map_point(unsigned *random_state) {
    float x = sim_draw_random_fraction(random_state) * MAP_SIZE_METERS;
    float y = sim_draw_random_fraction(random_state) * MAP_SIZE_METERS;
    return v2(x, y);
}


// is_inside_world tells whether `point` lies on the map, at least `WORLD_MIN_METERS` from each
// edge.
static bool is_inside_world(V2 point) {
    bool is_above_min = point.x >= WORLD_MIN_METERS && point.y >= WORLD_MIN_METERS;
    bool is_below_max = point.x <= WORLD_MAX_METERS && point.y <= WORLD_MAX_METERS;
    return is_above_min && is_below_max;
}


// draw_route_ends draws a random start, and an end 250 to 700 m away from it, both with enough
// clearance for a test route. It returns false when no end is found before the draws for both
// ends together reach `MAX_SPOT_ATTEMPTS`.
static bool draw_route_ends(unsigned *random_state, V2 *start, V2 *end) {
    int failed_count = 0;

    // After `MAX_START_ATTEMPTS` failed draws, the last start is kept even without enough
    // clearance. TODO: confirm that such a start is acceptable.
    for (;;) {
        *start = draw_map_point(random_state);
        if (get_clearance(*start) >= MIN_SPOT_CLEARANCE_METERS)
            break;
        failed_count++;
        if (failed_count >= MAX_START_ATTEMPTS)
            break;
    }

    // The end lies in a random direction from the start, on the map and in open terrain.
    for (;;) {
        float angle = sim_draw_random_fraction(random_state) * 2 * PI;
        float range_fraction = sim_draw_random_fraction(random_state);
        float d = MIN_ROUTE_METERS + range_fraction * ROUTE_RANGE_METERS;        // start to end
        V2 offset = v2(cosf(angle) * d, sinf(angle) * d);
        *end = add(*start, offset);
        if (is_inside_world(*end) && get_clearance(*end) >= MIN_SPOT_CLEARANCE_METERS)
            break;
        failed_count++;
        if (failed_count >= MAX_SPOT_ATTEMPTS)
            break;
    }
    return failed_count < MAX_SPOT_ATTEMPTS;
}


// run_test_search runs one game path search for `unit_type` from `start` to `end`, forward or
// backward as `is_forward` tells. It returns true when the search finds a path within
// `FIND_SEARCH_BUDGET` node expansions.
static bool run_test_search(GcRequest *search, bool is_forward, V2 start, V2 end,
                            const UnitType *unit_type) {
    // The game search keeps a corner gap of 2 unit radii, the value that get_corner_gap() in
    // game/mover_steps.c returns for a unit.
    float corner_gap = 2 * unit_type->radius;
    int terrain_class = unit_type->terrain_class;
    float tolerance = 0;        // the search must reach `end` itself
    gc_start_search(search, is_forward, start.x, start.y, end.x, end.y, terrain_class, corner_gap,
                    tolerance);
    return gc_update_search(search, FIND_SEARCH_BUDGET) == GC_SEARCH_FOUND;
}


// `find_search_test_route` searches a path for `unit_type` from `start` to `end` with the game
// search. It stores the path in `sim_path_points` and returns its point count, or 0 when no path
// is found.
int find_search_test_route(V2 start, V2 end, const UnitType *unit_type) {
    GcRequest search;
    gc_init_request(&search);

    // As in the game (see search_path() in game/mover_steps.c), the backward search runs only
    // when the forward one fails.
    bool is_found = run_test_search(&search, GC_SEARCH_FORWARD, start, end, unit_type);
    if (!is_found)
        is_found = run_test_search(&search, GC_SEARCH_BACKWARD, start, end, unit_type);
    int point_count = 0;
    if (is_found)
        point_count = gc_get_path(&search, sim_path_points, MAX_WAYPOINTS);
    gc_free_request(&search);
    return point_count;
}


// measure_route measures the path that `sim_path_points` holds, with `point_count` points after
// `start`: its length, its turns, and the narrowest passage along it.
static RouteShape measure_route(V2 start, V2 end, int point_count) {
    // Two segment directions with a smaller dot product than `turn_cosine` form a turn.
    float turn_cosine = cosf(TURN_DEGREES * PI / HALF_TURN_DEGREES);
    RouteShape shape = {
        .length_meters = 0,
        .turn_count = 0,
        .narrowest_half_width_meters = NO_PASSAGE_METERS,
    };
    V2 previous_point = start;
    V2 previous_direction = v2(0, 0);
    for (int point_index = 0; point_index < point_count; point_index++) {
        V2 point = sim_get_pair_point(sim_path_points, point_index);
        V2 segment = sub(point, previous_point);
        float length = len(segment);
        if (length < MIN_SEGMENT_METERS)
            continue;
        V2 direction = mul(segment, 1 / length);
        bool has_previous_segment = length_squared(previous_direction) > 0;
        if (has_previous_segment && dot(direction, previous_direction) < turn_cosine)
            shape.turn_count++;

        // A float accumulator could add or drop a sample through rounding; an integer count
        // cannot. Points near the route ends are not sampled. TODO: confirm why.
        int sample_count = (int)ceilf(length / MEASURE_STEP_METERS);
        for (int sample_index = 0; sample_index < sample_count; sample_index++) {
            float along = (float)sample_index * MEASURE_STEP_METERS;
            V2 measured = add(previous_point, mul(direction, along));
            float d_start = len(sub(measured, start));        // distance from the route start
            float d_end = len(sub(measured, end));            // distance from the route end
            bool is_away_from_start = d_start > END_EXCLUSION_METERS;
            bool is_away_from_end = d_end > END_EXCLUSION_METERS;
            if (!is_away_from_start || !is_away_from_end)
                continue;
            float half_width = get_half_width(measured);
            if (half_width < shape.narrowest_half_width_meters)
                shape.narrowest_half_width_meters = half_width;
        }
        shape.length_meters += length;
        previous_point = point;
        previous_direction = direction;
    }
    return shape;
}


// find_spots tries `try_count` random medium tank routes on the map `searched_map_name`. For each
// route with a path, it prints the route ends, the straight distance, the ratio of path length to
// straight distance, the turn count, and the narrowest passage half width.
void find_spots(const char *searched_map_name, int try_count) {
    maps_load_map(searched_map_name);
    compute_clearance(MEDIUM_TANK.terrain_class);
    unsigned random_state = FIND_RANDOM_SEED;
    printf("map %s: sx sy dx dy straight ratio turns narrowest(m)\n", searched_map_name);

    // Tries without route ends or without a path print nothing.
    for (int try_index = 0; try_index < try_count; try_index++) {
        V2 start;
        V2 end;
        if (!draw_route_ends(&random_state, &start, &end))
            continue;
        int point_count = find_search_test_route(start, end, &MEDIUM_TANK);
        if (point_count < 1)
            continue;

        RouteShape shape = measure_route(start, end, point_count);
        float straight = len(sub(end, start));
        float ratio = shape.length_meters / straight;
        printf("%s %.0f %.0f %.0f %.0f ", searched_map_name, start.x, start.y, end.x, end.y);
        printf("%.0f %.2f ", straight, ratio);
        printf("%d %.1f\n", shape.turn_count, shape.narrowest_half_width_meters);
    }
}
