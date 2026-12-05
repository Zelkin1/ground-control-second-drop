// The arithmetic follows the game rounding step by step: values the game keeps in 80-bit x87
// registers are `long double` here, and values it stores in memory are rounded to `float` at
// the same places. Comparisons such as `!(a >= b)` give the same outcome as the game's x87
// compare flags, also for NaN values, and every list keeps the game's link order. As a result,
// the C search matches the game search step by step. Otherwise, rare differences could change
// a path.

#include <stdlib.h>
#include <string.h>

#include "fast_math.h"
#include "sim.h"
#include "path_search.h"

#define FIXED_POINT_SCALE 65536.0f        // the game converts meters to 16.16 fixed point
#define FIXED_POINT_SHIFT 16
// The game adds `CELL_NUDGE` (constant at 0x61264c), in cells, to the cell coordinates where
// an outline trace starts. TODO: confirm its purpose in the game.
#define CELL_NUDGE 0.001f
// Weight of the distance to the target in `estimated_length`, the game value (float at 0x6116c4).
#define HEURISTIC_WEIGHT 1.5f
#define MAX_TRACE_STEPS 200                // cells an outline trace visits before it gives up
#define MAX_EXPANSIONS 500                 // game cap on expansions before the search fails
#define NO_RAY_DELTA 999999.0f             // stands for an infinite step along an axis
#define MIN_RAY_LENGTH_SQUARED 1e-5        // shorter rays have no direction
#define LAST_CELL (GC_GRID_SIZE - 1)
#define FIRST_POINT_CAPACITY 64
#define FIRST_NODE_CAPACITY 256

typedef struct {
    float x;
    float y;
} SearchPoint;


// `get_inverse_cell_size` returns the number of cells per meter, rounded to `float`.
static float get_inverse_cell_size(void) {
    return (float)(1.0L / (long double)GC_CELL_METERS);
}


// `read_cell` returns the value of a grid cell; a unit can cross cells up to its terrain class.
// Each grid row takes `GC_GRID_ROW_BYTES` bytes, with `GC_CELLS_PER_BYTE` cells of
// `GC_BITS_PER_CELL` bits per byte. The cell with the lowest x is in the highest bits.
static int read_cell(const uint8_t *grid, int cell_x, int cell_y) {
    int byte_column = floor_divide(cell_x, GC_CELLS_PER_BYTE);
    int byte_index = cell_y * GC_GRID_ROW_BYTES + byte_column;
    int index_in_byte = cell_x - byte_column * GC_CELLS_PER_BYTE;
    uint32_t shift = (uint32_t)((GC_CELLS_PER_BYTE - 1 - index_in_byte) * GC_BITS_PER_CELL);
    return (int)(((uint32_t)grid[byte_index] >> shift) & GC_CELL_VALUE_MASK);
}


// `get_fixed_cell` converts a coordinate to a cell coordinate through 16.16 fixed point, as the
// game does.
static int get_fixed_cell(float meters) {
    long double fixed = (long double)get_inverse_cell_size() * meters * FIXED_POINT_SCALE;
    return floor_divide((int)fixed, 1 << FIXED_POINT_SHIFT);
}


// `get_point_cell` returns the value of the cell under a point, or `GC_CELL_OUTSIDE` for a
// point outside the grid or on its edge.
static int get_point_cell(const uint8_t *grid, float x, float y) {
    float limit = (float)((long double)GC_CELL_METERS * GC_GRID_SIZE);
    bool is_above_zero = x > 0 && y > 0;
    bool is_below_limit = x < limit && y < limit;
    if (!is_above_zero || !is_below_limit)
        return GC_CELL_OUTSIDE;
    return read_cell(grid, get_fixed_cell(x), get_fixed_cell(y));
}


// `get_nudged_cell` converts a coordinate to a cell coordinate after adding `CELL_NUDGE`. A
// coordinate just below a cell border then counts as part of the next cell.
static int get_nudged_cell(float meters) {
    return (int)((long double)get_inverse_cell_size() * meters + CELL_NUDGE);
}


// `grow_points` makes room for one more point, doubling the capacity when the array is full.
// It returns false when memory runs out.
static bool grow_points(PathSearchPoints *list) {
    if (list->count < list->capacity)
        return true;
    int capacity = list->capacity ? 2 * list->capacity : FIRST_POINT_CAPACITY;
    float *points = realloc(list->points, sizeof(float) * 2 * (size_t)capacity);
    if (!points)
        return false;
    list->points = points;
    list->capacity = capacity;
    return true;
}


// `append_point` adds a point at the end of `list`, and returns false when memory runs out.
static bool append_point(PathSearchPoints *list, float x, float y) {
    if (!grow_points(list))
        return false;
    list->points[2 * list->count] = x;
    list->points[2 * list->count + 1] = y;
    list->count++;
    return true;
}


// `has_point` tells whether `list` holds a point with exactly these coordinates.
static bool has_point(const PathSearchPoints *list, float x, float y) {
    for (int point_index = 0; point_index < list->count; point_index++) {
        bool is_same_x = list->points[2 * point_index] == x;
        if (is_same_x && list->points[2 * point_index + 1] == y)
            return true;
    }
    return false;
}


// `add_node` adds a node to the search tree, outside the open list, and returns its index, or
// `NO_SEARCH_NODE` when memory runs out. The node array doubles when it is full.
static int add_node(PathSearch *search, float x, float y, float path_length,
                    float estimated_length, int parent_index) {
    if (search->node_count == search->node_capacity) {
        int capacity = search->node_capacity ? 2 * search->node_capacity : FIRST_NODE_CAPACITY;
        size_t bytes = sizeof(PathSearchNode) * (size_t)capacity;
        PathSearchNode *nodes = realloc(search->nodes, bytes);
        if (!nodes)
            return NO_SEARCH_NODE;
        search->nodes = nodes;
        search->node_capacity = capacity;
    }
    int node_index = search->node_count;
    search->node_count++;
    search->nodes[node_index] = (PathSearchNode){
        .previous_index = NO_SEARCH_NODE,
        .next_index = NO_SEARCH_NODE,
        .path_length = path_length,
        .estimated_length = estimated_length,
        .parent_index = parent_index,
        .x = x,
        .y = y,
    };
    return node_index;
}


// `insert_open` inserts a node into the open list, sorted by increasing `estimated_length`. The
// node goes before the first node with an equal or higher value. Among equal values, the newest
// node comes first, as in the game; the order decides which node expands next.
static void insert_open(PathSearch *search, int node_index) {
    PathSearchNode *node = &search->nodes[node_index];
    int place_index = search->open_head_index;
    if (place_index == NO_SEARCH_NODE) {
        search->open_head_index = node_index;
        return;
    }
    for (;;) {
        PathSearchNode *other = &search->nodes[place_index];
        bool is_not_below = other->estimated_length >= node->estimated_length;
        if (is_not_below) {
            node->next_index = place_index;
            node->previous_index = other->previous_index;
            other->previous_index = node_index;
            if (node->previous_index != NO_SEARCH_NODE)
                search->nodes[node->previous_index].next_index = node_index;
            else
                search->open_head_index = node_index;
            return;
        }
        if (other->next_index == NO_SEARCH_NODE) {
            node->next_index = NO_SEARCH_NODE;
            node->previous_index = place_index;
            other->next_index = node_index;
            return;
        }
        place_index = other->next_index;
    }
}


// `close_node` removes a node from the open list. It stays in the tree as a parent of others.
static void close_node(PathSearch *search, int node_index) {
    PathSearchNode *node = &search->nodes[node_index];
    if (node->next_index != NO_SEARCH_NODE)
        search->nodes[node->next_index].previous_index = node->previous_index;
    if (node->previous_index != NO_SEARCH_NODE)
        search->nodes[node->previous_index].next_index = node->next_index;
    else
        search->open_head_index = node->next_index;
}


// Ray that walks the grid cell by cell, through each cell border it crosses.
typedef struct {
    int cell_x;        // cell that the ray is in
    int cell_y;
    int step_x;        // +1 or -1: direction of the next cell along each axis
    int step_y;
    float next_x;             // coordinate of the next vertical cell border
    float next_y;             // coordinate of the next horizontal cell border
    float delta_x;            // ray length per meter along x, or `NO_RAY_DELTA`
    float delta_y;            // ray length per meter along y, or `NO_RAY_DELTA`
    float direction_x;        // unit direction of the ray
    float direction_y;
    float current_x;        // point where the ray entered the current cell
    float current_y;
} SearchRay;


// `set_ray_direction` sets the unit direction of `ray` and the ray length per meter along each
// axis. `direction_y_register` receives the y direction before rounding to `float`; the game
// tests its sign in that form.
static void set_ray_direction(SearchRay *ray, float start_x, float start_y, float end_x,
                              float end_y, long double *direction_y_register) {
    float dx = (float)((long double)end_x - start_x);
    long double dy_register = (long double)end_y - start_y;        // `dy` before rounding
    float dy = (float)dy_register;
    long double length_squared = dy_register * dy + (long double)dx * dx;

    // A very short ray has no direction. Dividing by the zero y direction gives an infinite
    // `delta_y`, as in the game.
    if (!(length_squared > MIN_RAY_LENGTH_SQUARED)) {
        ray->direction_x = 0;
        ray->direction_y = 0;
        ray->delta_x = NO_RAY_DELTA;
        *direction_y_register = 0;
        ray->delta_y = (float)(1.0L / *direction_y_register);
        return;
    }

    // An axis that the ray does not move along gets `NO_RAY_DELTA`.
    long double length = sqrtl((long double)dx * dx + (long double)dy * dy);
    ray->direction_x = (float)(dx / length);
    *direction_y_register = dy / length;
    ray->direction_y = (float)*direction_y_register;
    if (ray->direction_x == 0) {
        ray->delta_x = NO_RAY_DELTA;
        ray->delta_y = (float)(1.0L / *direction_y_register);
        return;
    }
    ray->delta_x = (float)(1.0L / ray->direction_x);
    if (*direction_y_register == 0)
        ray->delta_y = NO_RAY_DELTA;
    else
        ray->delta_y = (float)(1.0L / *direction_y_register);
}


// `step_ray` moves `ray` into the next cell, through the cell border that it reaches first.
//
//   Map view, north up, for a ray that moves toward +x and +y:
//
//                      next_x
//                        |
//   next_y  ---------*---+------   here the ray reaches the horizontal border at `next_y`
//                   /    |         first (`t_y` < `t_x`), and moves into the cell above
//                 /      |
//     current   o        |
//                        |
//
static void step_ray(SearchRay *ray) {
    float to_x = (float)((long double)ray->next_x - ray->current_x);
    float to_y = (float)((long double)ray->next_y - ray->current_y);
    float t_x = (float)((long double)to_x * ray->delta_x);        // ray length to the x border
    float t_y = (float)((long double)to_y * ray->delta_y);        // ray length to the y border
    if (!(t_x >= 0))
        t_x = -t_x;
    if (!(t_y >= 0))
        t_y = -t_y;

    // On a tie, the ray crosses the horizontal border and moves along y.
    if (!(t_x >= t_y)) {
        ray->cell_x += ray->step_x;
        ray->current_x = ray->next_x;
        ray->current_y = (float)((long double)t_x * ray->direction_y + ray->current_y);
        ray->next_x = (float)((long double)ray->step_x * GC_CELL_METERS + ray->next_x);
        return;
    }
    ray->cell_y += ray->step_y;
    ray->current_y = ray->next_y;
    ray->current_x = (float)((long double)t_y * ray->direction_x + ray->current_x);
    ray->next_y = (float)((long double)ray->step_y * GC_CELL_METERS + ray->next_y);
}


// `is_cell_reached` tells whether the cell coordinate `cell` has reached or passed `end_cell`,
// moving in the direction of `step` (+1 or -1).
static bool is_cell_reached(int step, int end_cell, int cell) {
    if (step == 1)
        return end_cell <= cell;
    return end_cell >= cell;
}


// `has_ray_reached_end` tells whether the ray cell has reached or passed the end cell along
// both axes, in the direction of the ray.
static bool has_ray_reached_end(const SearchRay *ray, int end_cell_x, int end_cell_y) {
    bool is_x_done = is_cell_reached(ray->step_x, end_cell_x, ray->cell_x);
    bool is_y_done = is_cell_reached(ray->step_y, end_cell_y, ray->cell_y);
    return is_x_done && is_y_done;
}


// `cast_search_ray` walks the grid from the start point to the end point. It returns the cell
// index of the first cell that `terrain_class` cannot cross, or `GC_RAY_CLEAR`. `hit` receives
// the point where the ray entered the last free cell. The start cell itself is not tested.
static int cast_search_ray(const uint8_t *grid, float start_x, float start_y, float end_x,
                           float end_y, int terrain_class, SearchPoint *hit) {
    SearchRay ray;
    long double direction_y_register;
    hit->x = start_x;
    hit->y = start_y;
    ray.cell_x = get_fixed_cell(start_x);
    ray.cell_y = get_fixed_cell(start_y);
    int end_cell_x = get_fixed_cell(end_x);
    int end_cell_y = get_fixed_cell(end_y);
    if (ray.cell_x == end_cell_x && ray.cell_y == end_cell_y)
        return GC_RAY_CLEAR;
    set_ray_direction(&ray, start_x, start_y, end_x, end_y, &direction_y_register);

    // The first borders are those of the start cell in the direction of the ray.
    bool is_x_positive = ray.direction_x > 0;
    bool is_y_positive = direction_y_register > 0;
    ray.step_x = is_x_positive ? 1 : -1;
    ray.step_y = is_y_positive ? 1 : -1;
    int border_x = is_x_positive ? ray.cell_x + 1 : ray.cell_x;
    int border_y = is_y_positive ? ray.cell_y + 1 : ray.cell_y;
    ray.next_x = (float)((long double)border_x * GC_CELL_METERS);
    ray.next_y = (float)((long double)border_y * GC_CELL_METERS);
    ray.current_x = start_x;
    ray.current_y = start_y;

    // Each new cell is tested before the end test; a blocked end cell stops the ray too.
    for (;;) {
        hit->x = ray.current_x;
        hit->y = ray.current_y;
        step_ray(&ray);
        if (read_cell(grid, ray.cell_x, ray.cell_y) > terrain_class)
            return sim_make_cell_index(ray.cell_x, ray.cell_y);
        if (has_ray_reached_end(&ray, end_cell_x, end_cell_y))
            return GC_RAY_CLEAR;
    }
}


// `make_corner` returns the point near the grid corner (`border_x`, `border_y`), moved by
// `corner_gap` along x and y in the directions of `sign_x` and `sign_y` (+1 or -1).
//
//   Map view, north up, for `sign_x` = -1 and `sign_y` = +1:
//
//      *   <- returned point, `corner_gap` from the grid corner along each axis
//       \
//        +---------   <- grid corner (`border_x`, `border_y`)
//        |  blocked
//        |  cell
//
static SearchPoint make_corner(const PathSearch *search, int border_x, int sign_x, int border_y,
                               int sign_y) {
    long double gap = search->corner_gap;
    return (SearchPoint){
        .x = (float)((long double)border_x * GC_CELL_METERS + sign_x * gap),
        .y = (float)((long double)border_y * GC_CELL_METERS + sign_y * gap),
    };
}


// Grid cell that an outline trace is on.
typedef struct {
    int x;
    int y;
} TraceCell;


// `get_trace_cell` splits a cell index into its cell coordinates.
static TraceCell get_trace_cell(int cell_index) {
    return (TraceCell){
        .x = sim_get_cell_x(cell_index),
        .y = sim_get_cell_y(cell_index),
    };
}


// `is_free` tells whether the unit of the search can cross a cell.
static bool is_free(const PathSearch *search, const uint8_t *grid, int cell_x, int cell_y) {
    return read_cell(grid, cell_x, cell_y) <= search->terrain_class;
}


// `trace_left` follows the outline of the obstacle around the blocked cell `cell_index`, on one
// side as seen from the point (`from_x`, `from_y`); `trace_right()` takes the other side. It
// returns the corner point where the outline turns away, or (0, 0) when the trace fails.
static SearchPoint trace_left(const PathSearch *search, const uint8_t *grid, float from_x,
                              float from_y, int cell_index) {
    TraceCell c = get_trace_cell(cell_index);        // cell that the trace is on
    int fx = get_nudged_cell(from_x);                // cell of the point, along x
    int fy = get_nudged_cell(from_y);                // cell of the point, along y
    for (int step_count = 1;; step_count++) {
        // The trace fails at the grid edge or after `MAX_TRACE_STEPS`. The edge tests keep the
        // form of the game's TraceLeft function (0x4e91f0).
        bool is_at_edge = c.x - 1 == -1 || c.y == 0 || c.x - 1 == LAST_CELL - 1;
        if (is_at_edge || c.y == LAST_CELL || step_count > MAX_TRACE_STEPS)
            return (SearchPoint){
                .x = 0,
                .y = 0,
            };

        // Each branch handles one position of the trace cell relative to the cell of the
        // point. The trace moves along blocked cells until a free cell lies past a corner.
        // Positions in map view, north up, with F the cell of the point:
        //
        //     x < fx, y > fy  |  y > fy  |  x > fx, y > fy
        //     ----------------+----------+----------------
        //         x < fx      |    F     |     x > fx
        //     ----------------+----------+----------------
        //     x < fx, y < fy  |  y < fy  |  x > fx, y < fy
        //
        if (c.x < fx && c.y < fy) {
            if (!is_free(search, grid, c.x - 1, c.y)) {
                c.x--;
                continue;
            }
            if (is_free(search, grid, c.x, c.y + 1))
                return make_corner(search, c.x, -1, c.y + 1, 1);
            c.y++;
        } else if (c.x < fx && c.y > fy) {
            if (!is_free(search, grid, c.x, c.y + 1)) {
                c.y++;
                continue;
            }
            if (is_free(search, grid, c.x + 1, c.y))
                return make_corner(search, c.x + 1, 1, c.y + 1, 1);
            c.x++;
        } else if (c.x < fx) {
            if (is_free(search, grid, c.x, c.y + 1))
                return make_corner(search, c.x + 1, 1, c.y + 1, 1);
            c.y++;
        } else if (c.x > fx && c.y < fy) {
            if (!is_free(search, grid, c.x, c.y - 1)) {
                c.y--;
                continue;
            }
            if (is_free(search, grid, c.x - 1, c.y))
                return make_corner(search, c.x, -1, c.y, -1);
            c.x--;
        } else if (c.x > fx && c.y > fy) {
            if (!is_free(search, grid, c.x + 1, c.y)) {
                c.x++;
                continue;
            }
            if (is_free(search, grid, c.x, c.y - 1))
                return make_corner(search, c.x + 1, 1, c.y, -1);
            c.y--;
        } else if (c.x > fx) {
            if (is_free(search, grid, c.x, c.y - 1))
                return make_corner(search, c.x, -1, c.y, -1);
            c.y--;
        } else if (c.y < fy) {
            if (is_free(search, grid, c.x - 1, c.y))
                return make_corner(search, c.x, -1, c.y + 1, 1);
            c.x--;
        } else if (c.y > fy) {
            if (is_free(search, grid, c.x + 1, c.y))
                return make_corner(search, c.x + 1, 1, c.y, -1);
            c.x++;
        } else {
            // The trace reached the cell of the point itself.
            if (is_free(search, grid, c.x, c.y))
                return (SearchPoint){
                    .x = from_x,
                    .y = from_y,
                };
            return make_corner(search, c.x, -1, c.y, -1);
        }
    }
}


// `trace_right` is the mirror image of `trace_left()`: it follows the obstacle outline on the
// other side as seen from the point.
static SearchPoint trace_right(const PathSearch *search, const uint8_t *grid, float from_x,
                               float from_y, int cell_index) {
    TraceCell c = get_trace_cell(cell_index);        // cell that the trace is on
    int fx = get_nudged_cell(from_x);                // cell of the point, along x
    int fy = get_nudged_cell(from_y);                // cell of the point, along y
    for (int step_count = 1;; step_count++) {
        // The edge tests keep the form of the game's TraceRight function (0x4e9620).
        bool is_at_edge = c.x == 0 || c.y - 1 == -1 || c.x == LAST_CELL;
        if (is_at_edge || c.y - 1 == LAST_CELL - 1 || step_count > MAX_TRACE_STEPS)
            return (SearchPoint){
                .x = 0,
                .y = 0,
            };

        if (c.x < fx && c.y < fy) {
            if (!is_free(search, grid, c.x, c.y - 1)) {
                c.y--;
                continue;
            }
            if (is_free(search, grid, c.x + 1, c.y))
                return make_corner(search, c.x + 1, 1, c.y, -1);
            c.x++;
        } else if (c.x < fx && c.y > fy) {
            if (!is_free(search, grid, c.x - 1, c.y)) {
                c.x--;
                continue;
            }
            if (is_free(search, grid, c.x, c.y - 1))
                return make_corner(search, c.x, -1, c.y, -1);
            c.y--;
        } else if (c.x < fx) {
            if (is_free(search, grid, c.x, c.y - 1))
                return make_corner(search, c.x + 1, 1, c.y, -1);
            c.y--;
        } else if (c.x > fx && c.y < fy) {
            if (!is_free(search, grid, c.x + 1, c.y)) {
                c.x++;
                continue;
            }
            if (is_free(search, grid, c.x, c.y + 1))
                return make_corner(search, c.x + 1, 1, c.y + 1, 1);
            c.y++;
        } else if (c.x > fx && c.y > fy) {
            if (!is_free(search, grid, c.x, c.y + 1)) {
                c.y++;
                continue;
            }
            if (is_free(search, grid, c.x - 1, c.y))
                return make_corner(search, c.x, -1, c.y + 1, 1);
            c.x--;
        } else if (c.x > fx) {
            if (is_free(search, grid, c.x, c.y + 1))
                return make_corner(search, c.x, -1, c.y + 1, 1);
            c.y++;
        } else if (c.y < fy) {
            if (is_free(search, grid, c.x + 1, c.y))
                return make_corner(search, c.x + 1, 1, c.y + 1, 1);
            c.x++;
        } else if (c.y > fy) {
            if (is_free(search, grid, c.x - 1, c.y))
                return make_corner(search, c.x, -1, c.y, -1);
            c.x--;
        } else {
            // The trace reached the cell of the point itself.
            if (is_free(search, grid, c.x, c.y))
                return (SearchPoint){
                    .x = from_x,
                    .y = from_y,
                };
            return make_corner(search, c.x, -1, c.y, -1);
        }
    }
}


// `get_point_distance` returns the distance between two points, without rounding it to `float`.
static long double get_point_distance(float first_x, float first_y, float second_x,
                                      float second_y) {
    float dx = (float)((long double)first_x - second_x);
    float dy = (float)((long double)first_y - second_y);
    return sqrtl((long double)dx * dx + (long double)dy * dy);
}


// `add_open_node` adds the point (`x`, `y`) as an open child of `parent_index`. The parent
// stands at (`from_x`, `from_y`). It returns false when memory runs out.
static bool add_open_node(PathSearch *search, int parent_index, float from_x, float from_y,
                          float x, float y) {
    // As usual in weighted A*, a weight above 1 favors nodes near the target over shorter
    // paths.
    float way_length = (float)get_point_distance(from_x, from_y, x, y);
    long double to_target = get_point_distance(x, y, search->target_x, search->target_y);
    float parent_path_length = search->nodes[parent_index].path_length;
    long double estimated_length = to_target * HEURISTIC_WEIGHT + parent_path_length + way_length;
    long double path_length = (long double)way_length + parent_path_length;
    int node_index =
        add_node(search, x, y, (float)path_length, (float)estimated_length, parent_index);
    if (node_index == NO_SEARCH_NODE)
        return false;
    insert_open(search, node_index);
    return true;
}


// Signature of `trace_left()` and `trace_right()`.
typedef SearchPoint TraceFunction(const PathSearch *search, const uint8_t *grid, float from_x,
                                  float from_y, int cell_index);


// `find_free_corner` traces around the blocked cell `cell_index` with `trace` until the corner
// point lies on a free cell, and writes it to `corner`. When that corner lies on a blocked cell,
// the trace starts again from that cell. It returns false when no free corner is found.
static bool find_free_corner(PathSearch *search, const uint8_t *grid, TraceFunction *trace,
                             float from_x, float from_y, int cell_index, SearchPoint *corner,
                             bool *is_out_of_memory) {
    *corner = trace(search, grid, from_x, from_y, cell_index);
    for (;;) {
        // A corner seen before during this expansion means that the traces go in a circle.
        if (has_point(&search->scratch, corner->x, corner->y))
            return false;
        if (!append_point(&search->scratch, corner->x, corner->y)) {
            *is_out_of_memory = true;
            return false;
        }

        // The outside test matters when `terrain_class` is at least `GC_CELL_OUTSIDE`.
        int cell_value = get_point_cell(grid, corner->x, corner->y);
        if (cell_value <= search->terrain_class)
            return cell_value != GC_CELL_OUTSIDE;
        if (cell_value == GC_CELL_OUTSIDE)
            return false;
        int nudged_y = get_nudged_cell(corner->y);
        int nudged_x = get_nudged_cell(corner->x);
        int next_cell_index = sim_make_cell_index(nudged_x, nudged_y);
        *corner = trace(search, grid, from_x, from_y, next_cell_index);
    }
}


// `expand` adds the open children of node `node_index`, at (`from_x`, `from_y`), on the way to
// (`to_x`, `to_y`). A clear ray adds the end point; a blocked ray recurses toward the corners
// on both sides of the obstacle. It returns false when memory runs out.
static bool expand(PathSearch *search, const uint8_t *grid, int node_index, float from_x,
                   float from_y, float to_x, float to_y) {
    // A zero coordinate marks a failed trace in `trace_left()` and `trace_right()`.
    if (to_x == 0 || to_y == 0)
        return true;
    if (has_point(&search->expanded, to_x, to_y))
        return true;

    SearchPoint hit;
    int cell_index =
        cast_search_ray(grid, from_x, from_y, to_x, to_y, search->terrain_class, &hit);
    if (cell_index == GC_RAY_CLEAR) {
        if (!add_open_node(search, node_index, from_x, from_y, to_x, to_y))
            return false;
        return append_point(&search->expanded, to_x, to_y);
    }

    // A ray blocked within the tolerance of the target ends there.
    float hit_dx = (float)((long double)hit.x - search->target_x);
    float hit_dy = (float)((long double)hit.y - search->target_y);
    long double hit_distance_squared = (long double)hit_dx * hit_dx + (long double)hit_dy * hit_dy;
    if (!(hit_distance_squared > search->tolerance_squared))
        return add_open_node(search, node_index, from_x, from_y, hit.x, hit.y);

    // The left corner is expanded before the right one, as in the game.
    SearchPoint corner;
    bool is_out_of_memory = false;
    bool is_left_found = find_free_corner(search, grid, trace_left, from_x, from_y, cell_index,
                                          &corner, &is_out_of_memory);
    if (is_out_of_memory)
        return false;
    if (is_left_found && !expand(search, grid, node_index, from_x, from_y, corner.x, corner.y))
        return false;
    bool is_right_found = find_free_corner(search, grid, trace_right, from_x, from_y, cell_index,
                                           &corner, &is_out_of_memory);
    if (is_out_of_memory)
        return false;
    if (is_right_found)
        return expand(search, grid, node_index, from_x, from_y, corner.x, corner.y);
    return true;
}


void route_init_path_search(PathSearch *search) {
    memset(search, 0, sizeof *search);
    search->open_head_index = NO_SEARCH_NODE;
}


void route_free_path_search(PathSearch *search) {
    free(search->nodes);
    free(search->expanded.points);
    free(search->scratch.points);
    route_init_path_search(search);
}


// `route_start_path_search` empties the tree and open list but keeps the buffers, then adds the
// root node: the start for a forward search, and the destination for a backward one.
void route_start_path_search(PathSearch *search, bool is_forward, float from_x, float from_y,
                             float to_x, float to_y, int terrain_class, float corner_gap,
                             float tolerance) {
    search->node_count = 0;
    search->open_head_index = NO_SEARCH_NODE;
    search->expanded.count = 0;
    search->expansion_count = 0;

    float root_x = is_forward ? from_x : to_x;
    float root_y = is_forward ? from_y : to_y;
    search->target_x = is_forward ? to_x : from_x;
    search->target_y = is_forward ? to_y : from_y;
    search->terrain_class = terrain_class;
    search->corner_gap = corner_gap;
    search->tolerance_squared = (float)((long double)tolerance * tolerance);
    search->is_backward = !is_forward;
    int root_index = add_node(search, root_x, root_y, 0, 0, NO_SEARCH_NODE);
    if (root_index != NO_SEARCH_NODE)
        insert_open(search, root_index);
}


// `get_search_result` turns the search flags into a `GC_SEARCH_*` result.
static int get_search_result(const PathSearch *search) {
    if (search->is_found)
        return GC_SEARCH_FOUND;
    return search->is_searching ? GC_SEARCH_RUNNING : GC_SEARCH_FAILED;
}


// `is_head_done` tells whether the open node `head` lies on the target or within the tolerance.
static bool is_head_done(const PathSearch *search, const PathSearchNode *head) {
    bool is_on_target = head->x == search->target_x && head->y == search->target_y;
    if (is_on_target)
        return true;
    float dx = (float)((long double)head->x - search->target_x);
    float dy = (float)((long double)head->y - search->target_y);
    long double distance_squared = (long double)dx * dx + (long double)dy * dy;
    return !(distance_squared > search->tolerance_squared);
}


// `route_update_path_search` expands the open node with the lowest `estimated_length` toward the
// target, one node per budget unit, until the best open node is done or the search fails or
// runs out of budget.
int route_update_path_search(PathSearch *search, int expansion_budget) {
    const uint8_t *grid = gc_get_grid();
    search->is_found = false;
    if (expansion_budget < 1)
        return get_search_result(search);

    // Aircraft fly straight: the target becomes a child of the best open node.
    int head_index = search->open_head_index;
    if (search->terrain_class == GC_AIRCRAFT_TERRAIN_CLASS) {
        int node_index = add_node(search, search->target_x, search->target_y, 0, 0, head_index);
        if (node_index != NO_SEARCH_NODE)
            insert_open(search, node_index);
        search->is_found = true;
        return GC_SEARCH_FOUND;
    }

    // The open list is empty when `route_start_path_search()` could not add the root node, or
    // after a failed search. Otherwise, `close_node()` would read `nodes[-1]`.
    if (head_index == NO_SEARCH_NODE) {
        search->is_searching = false;
        return GC_SEARCH_FAILED;
    }

    // Each expansion closes the best open node and starts a new list of traced corners.
    int budget = expansion_budget;
    for (;;) {
        close_node(search, head_index);
        search->scratch.count = 0;
        PathSearchNode *node = &search->nodes[head_index];
        float x = node->x;
        float y = node->y;
        if (!expand(search, grid, head_index, x, y, search->target_x, search->target_y)) {
            search->is_searching = false;
            return GC_SEARCH_FAILED;
        }
        head_index = search->open_head_index;
        budget--;
        search->expansion_count++;
        if (budget <= 0 || head_index == NO_SEARCH_NODE)
            break;
        if (is_head_done(search, &search->nodes[head_index]))
            break;
        if (search->expansion_count >= MAX_EXPANSIONS)
            break;
    }

    // The budget test comes first. When the last allowed expansion makes the best open node
    // done, the search still reports `GC_SEARCH_RUNNING`.
    bool has_failed = head_index == NO_SEARCH_NODE || search->expansion_count >= MAX_EXPANSIONS;
    if (has_failed)
        search->is_searching = false;
    else if (budget > 0)
        search->is_found = true;
    else
        search->is_searching = true;
    return get_search_result(search);
}


// `route_get_path_search_points` follows the parent links from the best open node to the root. The
// best open node ends the path. A backward tree already runs from the start to the
// destination; a forward tree is written in reverse order.
int route_get_path_search_points(const PathSearch *search, float *points, int max_points) {
    int head_index = search->open_head_index;
    if (head_index == NO_SEARCH_NODE)
        return 0;
    const PathSearchNode *nodes = search->nodes;
    int count = 0;

    // The best open node lies at or near the start and is left out.
    if (search->is_backward) {
        int node_index = nodes[head_index].parent_index;
        for (; node_index != NO_SEARCH_NODE && count < max_points;
             node_index = nodes[node_index].parent_index) {
            points[2 * count] = nodes[node_index].x;
            points[2 * count + 1] = nodes[node_index].y;
            count++;
        }
        return count;
    }

    // The root lies at the start and is left out. The path is counted first; each point then
    // goes to its index from the start, and points past `max_points` are skipped.
    int node_count = 0;
    for (int node_index = head_index; nodes[node_index].parent_index != NO_SEARCH_NODE;
         node_index = nodes[node_index].parent_index)
        node_count++;
    count = node_count < max_points ? node_count : max_points;

    int node_index = head_index;
    for (int point_index = node_count - 1; point_index >= 0; point_index--) {
        if (point_index < count) {
            points[2 * point_index] = nodes[node_index].x;
            points[2 * point_index + 1] = nodes[node_index].y;
        }
        node_index = nodes[node_index].parent_index;
    }
    return count;
}
