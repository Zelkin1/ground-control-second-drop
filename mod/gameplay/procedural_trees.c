// Procedural trees setting (`procedural_trees`, only while `remove_map_trees` is on): at each map
// load, the mod plants trees in place of the removed map trees. Each planting cell gets a tree
// share from its ground cover, slope, height, and a woods noise, and keeps one random point with
// the probability of its share times a scale from `procedural_tree_density`. The tree count then
// grows with the planted area. While `procedural_tree_clumps` is on, each kept point starts a
// clump of trees. The trees go to the mod draw (procedural_tree_draw.c), and they do not block
// units or shots. The plan and its decisions are in docs/PROCEDURAL_TREES.md.

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "mod.h"
#include "gameplay.h"
#include "graphics.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_props.h"
#include "gc_sessions.h"
#include "grass_ground.h"
#include "grass_random.h"
#include "profiler.h"

#define PLANTING_CELL_METERS 6.0f            // planting cell side; one random point per cell
#define PLANTING_MARGIN_METERS 600.0f        // planting area beyond each playfield side
#define MIN_TREE_SPACING_METERS 4.0f         // closest distance between two trees
// Share scale at the density of 100%. On W_MISSION6, a share scale of 0.02 gives 3939 trees, and
// this scale about 39,000. The highest density, 300%, gives a share scale of 0.6. TODO: confirm
// the tree counts with the current woods levels and road clearance.
#define DEFAULT_DENSITY_SHARE_SCALE 0.2f
#define PERCENT 100.0f

// The woods noise mixes two value noises of different lattice sizes. A noise simulation with
// these levels gave about 31% full woods and 60% plains without trees.
#define WOODS_START_NOISE 0.56f              // noise level where the woods start
#define WOODS_FULL_NOISE 0.62f               // noise level of full woods
#define LARGE_WOODS_METERS 300.0f            // lattice cell side of the large noise
#define SMALL_WOODS_METERS 150.0f            // lattice cell side of the small noise
#define LARGE_WOODS_WEIGHT 0.667f            // large noise weight; the small noise has the rest
// Salts added to the map seed. With the same salt, the noise lattices would repeat the random
// values of the planting cells.
#define LARGE_WOODS_SALT 1u
#define SMALL_WOODS_SALT 2u

#define SLOPE_START 0.3f                     // slope where the tree share starts to fall
#define SLOPE_END 0.7f                       // slope with no trees
#define RIDGE_BAND_METERS 25.0f              // height band below the highest ground
#define RIDGE_TREE_SHARE 0.5f                // tree share left at the highest ground
#define PROP_CLEARANCE_METERS 15.0f          // treeless ring around each prop with collision
#define FULL_TURN_RADIANS 6.2831853f
// Clump sizes, first guesses for trees at twice the model width. TODO: confirm the look.
#define MIN_CLUMP_TREES 4
#define MAX_CLUMP_TREES 8
#define CLUMP_RADIUS_METERS 5.0f             // largest distance from the clump center
#define CLUMP_SPACING_METERS 1.5f            // closest distance between two trees of a clump
// A tree foot keeps `ROAD_CLEARANCE_METERS` from the road blocks of the tile textures
// (`mark_road_blocks` in grass_ground.c), a first guess for trees at twice the model width. The
// test checks the foot and `ROAD_CHECK_POINT_COUNT` points around it. TODO: confirm the look.
#define ROAD_CLEARANCE_METERS 4.0f
#define ROAD_SHARE_LIMIT 0.5f                // road share where a block starts to count as road
#define ROAD_CHECK_POINT_COUNT 8
#define FNV_OFFSET_BASIS 2166136261u         // 32-bit FNV-1a hash constants
#define FNV_PRIME 16777619u
#define MILLISECONDS_PER_SECOND 1000.0

// `CL_Session::SetupWorld` (`SETUP_WORLD_ADDRESS`) returns false when the world set-up fails.
typedef bool(THISCALL *SetupWorldFunction)(void *session);

typedef struct {
    const char *name;                       // model name in graphics.sdf
    int default_weight;                     // mix weight on maps that place none of the models
    int map_prop_count;                     // props of this model in the map prop list
    ProceduralTreeModel drawn_model;        // the same model in the procedural tree draw
} TreeModel;

// The five texture-only tree models of the base game. All of them ship in graphics.sdf
// (`PACKMOD/ENTMODELS`), and the mod draw loads their textures. The default mix uses only the
// three bare trees.
static TreeModel tree_models[] = {
    {
        .name = "D_tree_02",
        .default_weight = 0,
        .drawn_model = PROCEDURAL_TREE_D_TREE_02,
    },
    {
        .name = "D_tree_03",
        .default_weight = 1,
        .drawn_model = PROCEDURAL_TREE_D_TREE_03,
    },
    {
        .name = "D_tree_14",
        .default_weight = 1,
        .drawn_model = PROCEDURAL_TREE_D_TREE_14,
    },
    {
        .name = "D_tree_15",
        .default_weight = 1,
        .drawn_model = PROCEDURAL_TREE_D_TREE_15,
    },
    {
        .name = "D_bush_01",
        .default_weight = 0,
        .drawn_model = PROCEDURAL_TREE_D_BUSH_01,
    },
};

#define TREE_MODEL_COUNT ((int)(sizeof tree_models / sizeof tree_models[0]))

// The model weights of one planting, in `tree_models` order.
typedef struct {
    int weights[TREE_MODEL_COUNT];
    int total_weight;
    bool is_map_mix;        // weights from the map prop counts, not the default weights
} ModelMix;

// Planting cells of `PLANTING_CELL_METERS`, row by row from the corner with the lowest x and y.
typedef struct {
    float min_x;
    float min_y;
    int column_count;
    int row_count;
} PlantingGrid;

// The inputs of one planting, read once at the map load.
typedef struct {
    GroundTables ground;
    PlantingGrid grid;
    uint32_t seed;               // hash of the mission path
    float highest_height;        // height of the highest heightmap cell
    ModelMix mix;
    const float *tree_shares;        // tree share of each planting cell, in `grid` order
    bool is_clumped;                 // `procedural_tree_clumps` setting
} Planting;

// The random point of one planting cell.
typedef struct {
    float x;
    float y;
    bool is_planted;
} TreeSpot;

// The hook reads `remove_map_trees`, `procedural_trees`, `procedural_tree_density`, and
// `procedural_tree_clumps` from the mod config at each map load.
static const ModConfig *planting_config;
static SetupWorldFunction original_setup_world;


// `procedural_trees_clear_map_prop_counts` sets the map prop count of each tree model to 0 before
// the prop list of a new map is counted.
void procedural_trees_clear_map_prop_counts(void) {
    for (int model_index = 0; model_index < TREE_MODEL_COUNT; model_index++)
        tree_models[model_index].map_prop_count = 0;
}


// `procedural_trees_count_map_prop` counts one map prop named `upper_name` when it uses one of
// the tree models. The counts give the model mix of the procedural trees.
void procedural_trees_count_map_prop(const char *upper_name) {
    for (int model_index = 0; model_index < TREE_MODEL_COUNT; model_index++) {
        TreeModel *model = &tree_models[model_index];
        if (_stricmp(model->name, upper_name) == 0)
            model->map_prop_count++;
    }
}


// `hash_text` returns the FNV-1a hash of `text`, without letter case. Two spellings of one
// mission path would otherwise give different trees.
static uint32_t hash_text(const char *text) {
    uint32_t hash = FNV_OFFSET_BASIS;
    for (; *text; text++) {
        hash ^= (uint32_t)toupper((unsigned char)*text);
        hash *= FNV_PRIME;
    }
    return hash;
}


// `clamp_int` limits `value` to the range from `min_value` to `max_value`.
static int clamp_int(int value, int min_value, int max_value) {
    if (value < min_value)
        return min_value;
    return value > max_value ? max_value : value;
}


// `make_planting_grid` covers the playfield, grown by `PLANTING_MARGIN_METERS` on each side and
// clamped to the map, with whole planting cells.
static PlantingGrid make_planting_grid(const GroundTables *ground) {
    float map_side = MAP_SIDE_CELLS * MAP_CELL_METERS;
    float playfield_max_x = ground->playfield_min_x + ground->playfield_side;
    float playfield_max_y = ground->playfield_min_y + ground->playfield_side;
    float min_x = fmaxf(0, ground->playfield_min_x - PLANTING_MARGIN_METERS);
    float min_y = fmaxf(0, ground->playfield_min_y - PLANTING_MARGIN_METERS);
    float max_x = fminf(map_side, playfield_max_x + PLANTING_MARGIN_METERS);
    float max_y = fminf(map_side, playfield_max_y + PLANTING_MARGIN_METERS);
    return (PlantingGrid){
        .min_x = min_x,
        .min_y = min_y,
        .column_count = (int)((max_x - min_x) / PLANTING_CELL_METERS),
        .row_count = (int)((max_y - min_y) / PLANTING_CELL_METERS),
    };
}


// `prepare_model_mix` weights the tree models by their map prop counts, or by the default
// weights on a map that places none of them, and makes their name strings.
static void prepare_model_mix(ModelMix *mix) {
    int map_prop_total = 0;
    for (int model_index = 0; model_index < TREE_MODEL_COUNT; model_index++)
        map_prop_total += tree_models[model_index].map_prop_count;

    mix->is_map_mix = map_prop_total > 0;
    mix->total_weight = 0;
    for (int model_index = 0; model_index < TREE_MODEL_COUNT; model_index++) {
        const TreeModel *model = &tree_models[model_index];
        int weight = mix->is_map_mix ? model->map_prop_count : model->default_weight;
        mix->weights[model_index] = weight;
        mix->total_weight += weight;
    }
}


// `pick_model` returns the index of the tree model at `roll`, from 0 up to 1, along the summed
// model weights.
static int pick_model(const ModelMix *mix, float roll) {
    int picked_weight = (int)(roll * (float)mix->total_weight);
    int weight_sum = 0;
    for (int model_index = 0; model_index < TREE_MODEL_COUNT; model_index++) {
        weight_sum += mix->weights[model_index];
        if (picked_weight < weight_sum)
            return model_index;
    }
    // The rounded product of a roll just below 1 and the total weight could equal the total.
    return TREE_MODEL_COUNT - 1;
}


// `find_cell_spot` seeds `random_state` from the cell indexes and the map seed, and returns a
// random point in the planting cell from its first two numbers. Each pass over the cells then
// finds the same point in a cell, and the caller can draw more numbers for that cell.
static TreeSpot find_cell_spot(const Planting *planting, int column_index, int row_index,
                               uint32_t *random_state) {
    const PlantingGrid *grid = &planting->grid;
    *random_state = hash_cell(column_index, row_index, planting->seed);
    float column_position = (float)column_index + grass_next_random(random_state);
    float row_position = (float)row_index + grass_next_random(random_state);
    return (TreeSpot){
        .x = grid->min_x + column_position * PLANTING_CELL_METERS,
        .y = grid->min_y + row_position * PLANTING_CELL_METERS,
        .is_planted = false,
    };
}


// `find_woods_share` returns the woods noise share at the position: 1 in full woods, and 0 in the
// plains between the woods.
static float find_woods_share(float x, float y, uint32_t seed) {
    float large_noise = grass_find_patch_noise(x / LARGE_WOODS_METERS, y / LARGE_WOODS_METERS,
                                               seed + LARGE_WOODS_SALT);
    float small_noise = grass_find_patch_noise(x / SMALL_WOODS_METERS, y / SMALL_WOODS_METERS,
                                               seed + SMALL_WOODS_SALT);
    float noise = LARGE_WOODS_WEIGHT * large_noise + (1 - LARGE_WOODS_WEIGHT) * small_noise;
    return grass_smooth_step(WOODS_START_NOISE, WOODS_FULL_NOISE, noise);
}


// `find_tree_share` returns the tree share at the position, from 0 to 1: the product of the
// ground cover, slope, height, and woods shares. Blocked ground in the playfield gets 0.
static float find_tree_share(const Planting *planting, float x, float y) {
    const GroundTables *ground = &planting->ground;
    // Ground cover: the grass density of the ground color, 0 on sand, rock, and roads.
    const GroundSample *sample = grass_find_ground_sample(ground, x, y);
    if (!sample || grass_is_blocked_ground(ground, x, y))
        return 0;
    float light[3];
    grass_find_steady_ground_light(ground, x, y, light);
    float ground_share = grass_find_lit_ground_density(sample, light);
    if (ground_share <= 0)
        return 0;

    // Steep slopes get no trees, and the highest ground gets fewer.
    float slope;
    float height = grass_find_ground_height(ground, x, y, &slope);
    float slope_share = 1 - grass_smooth_step(SLOPE_START, SLOPE_END, slope);
    float ridge_start = planting->highest_height - RIDGE_BAND_METERS;
    float ridge_level = grass_smooth_step(ridge_start, planting->highest_height, height);
    float ridge_share = 1 - (1 - RIDGE_TREE_SHARE) * ridge_level;
    float woods_share = find_woods_share(x, y, planting->seed);
    return ground_share * slope_share * ridge_share * woods_share;
}


// `find_tree_shares` writes the tree share at the random point of each planting cell, row by
// row. `place_trees` seeds each cell the same way and draws the same point.
static void find_tree_shares(const Planting *planting, float *tree_shares) {
    const PlantingGrid *grid = &planting->grid;
    for (int row_index = 0; row_index < grid->row_count; row_index++) {
        for (int column_index = 0; column_index < grid->column_count; column_index++) {
            uint32_t random_state;
            TreeSpot spot = find_cell_spot(planting, column_index, row_index, &random_state);
            int cell_index = row_index * grid->column_count + column_index;
            tree_shares[cell_index] = find_tree_share(planting, spot.x, spot.y);
        }
    }
}


// `find_grid_index` returns the column or row index at `offset_meters` from the grid corner,
// clamped to the grid.
static int find_grid_index(float offset_meters, int index_count) {
    int index = (int)floorf(offset_meters / PLANTING_CELL_METERS);
    return clamp_int(index, 0, index_count - 1);
}


// `clear_disc` sets the tree share to 0 in each planting cell with its center inside the disc.
static void clear_disc(const PlantingGrid *grid, float *tree_shares, float center_x,
                       float center_y, float radius) {
    int first_column = find_grid_index(center_x - radius - grid->min_x, grid->column_count);
    int last_column = find_grid_index(center_x + radius - grid->min_x, grid->column_count);
    int first_row = find_grid_index(center_y - radius - grid->min_y, grid->row_count);
    int last_row = find_grid_index(center_y + radius - grid->min_y, grid->row_count);
    float radius_squared = radius * radius;
    for (int row_index = first_row; row_index <= last_row; row_index++) {
        float row_center = grid->min_y + ((float)row_index + 0.5f) * PLANTING_CELL_METERS;
        float y_distance = row_center - center_y;
        for (int column_index = first_column; column_index <= last_column; column_index++) {
            float column_center =
                grid->min_x + ((float)column_index + 0.5f) * PLANTING_CELL_METERS;
            float x_distance = column_center - center_x;
            float distance_squared = x_distance * x_distance + y_distance * y_distance;
            if (distance_squared < radius_squared)
                tree_shares[row_index * grid->column_count + column_index] = 0;
        }
    }
}


// `find_prop_radius` returns the collision radius of the prop record, half the diagonal for a
// box, or 0 for a prop without collision.
static float find_prop_radius(const void *record) {
    int collision_type = gc_read_int(record, PROP_COLLISION_TYPE);
    if (collision_type == PROP_COLLISION_BOX) {
        float size_x = gc_read_float(record, PROP_BOX_SIZE_X);
        float size_y = gc_read_float(record, PROP_BOX_SIZE_Y);
        return hypotf(size_x, size_y) / 2;
    }
    if (collision_type == PROP_COLLISION_SINGLE)
        return gc_read_float(record, PROP_RADIUS);
    return 0;
}


// `clear_around_props` keeps the ground clear within `PROP_CLEARANCE_METERS` of each prop with
// collision in the map prop list, such as a building or a wall.
static void clear_around_props(const PlantingGrid *grid, float *tree_shares) {
    const void *node = gc_read_pointer((const void *)PROP_LIST_HEAD_ADDRESS, 0);
    for (; node; node = gc_read_pointer(node, PROP_NODE_NEXT)) {
        const void *record = gc_read_pointer(node, PROP_NODE_RECORD);
        float prop_radius = find_prop_radius(record);
        if (prop_radius <= 0)
            continue;
        float x = gc_read_float(record, PROP_X);
        float y = gc_read_float(record, PROP_Y);
        clear_disc(grid, tree_shares, x, y, prop_radius + PROP_CLEARANCE_METERS);
    }
}


// `is_close_tree` returns true when `other` holds a tree closer than `MIN_TREE_SPACING_METERS`
// to `spot`.
static bool is_close_tree(TreeSpot spot, const TreeSpot *other) {
    if (!other->is_planted)
        return false;
    float x_distance = spot.x - other->x;
    float y_distance = spot.y - other->y;
    float distance_squared = x_distance * x_distance + y_distance * y_distance;
    return distance_squared < MIN_TREE_SPACING_METERS * MIN_TREE_SPACING_METERS;
}


// `is_near_planted_tree` returns true when a tree stands too close to `spot` in a neighbor cell
// that the loop has passed: the three cells in the row above, or the cell to the left.
static bool is_near_planted_tree(TreeSpot spot, const TreeSpot *previous_row,
                                 const TreeSpot *current_row, int column_index, int column_count) {
    int first_column = column_index > 0 ? column_index - 1 : 0;
    int last_column = column_index + 1 < column_count ? column_index + 1 : column_index;
    for (int neighbor_index = first_column; neighbor_index <= last_column; neighbor_index++) {
        if (is_close_tree(spot, &previous_row[neighbor_index]))
            return true;
    }
    return column_index > 0 && is_close_tree(spot, &current_row[column_index - 1]);
}


// `add_tree` adds a tree of the model at `model_index` to the procedural tree list, on the ground
// at `x` and `y`, with a random rotation and size factor. It returns false when the list is full.
static bool add_tree(const Planting *planting, float x, float y, int model_index,
                     uint32_t *random_state) {
    float slope;        // unused output of the ground height search
    ProceduralTree tree = {
        .x = x,
        .height = grass_find_ground_height(&planting->ground, x, y, &slope),
        .y = y,
        .angle_radians = FULL_TURN_RADIANS * grass_next_random(random_state),
        .size_deviation = grass_next_signed_random(random_state),
        .model = tree_models[model_index].drawn_model,
    };
    return trees_add_procedural_tree(&tree);
}


// `find_point_share` returns the tree share of the planting cell at `x` and `y`, or 0 outside the
// planting area.
static float find_point_share(const Planting *planting, float x, float y) {
    const PlantingGrid *grid = &planting->grid;
    float column_offset = x - grid->min_x;
    float row_offset = y - grid->min_y;
    bool is_inside_columns =
        column_offset >= 0 && column_offset < (float)grid->column_count * PLANTING_CELL_METERS;
    bool is_inside_rows =
        row_offset >= 0 && row_offset < (float)grid->row_count * PLANTING_CELL_METERS;
    if (!is_inside_columns || !is_inside_rows)
        return 0;
    int column_index = find_grid_index(column_offset, grid->column_count);
    int row_index = find_grid_index(row_offset, grid->row_count);
    return planting->tree_shares[row_index * grid->column_count + column_index];
}


// `is_road_point` returns true when the tile texture block at `x` and `y` is mostly road. It
// returns false where no block was sampled.
static bool is_road_point(const Planting *planting, float x, float y) {
    const GroundSample *sample = grass_find_ground_sample(&planting->ground, x, y);
    return sample && sample->road_share > ROAD_SHARE_LIMIT;
}


// `is_near_road` returns true when the point at `x` and `y`, or one of 8 points at
// `ROAD_CLEARANCE_METERS` around it, lies on a road. Roads narrower than the gap between two
// check points could slip through.
static bool is_near_road(const Planting *planting, float x, float y) {
    // Unit map directions at every eighth of a turn; 0.7071 is the square root of 1/2.
    static const float CHECK_DIRECTIONS[ROAD_CHECK_POINT_COUNT][2] = {
        {1, 0},  {0.7071f, 0.7071f},   {0, 1},  {-0.7071f, 0.7071f},
        {-1, 0}, {-0.7071f, -0.7071f}, {0, -1}, {0.7071f, -0.7071f},
    };
    if (is_road_point(planting, x, y))
        return true;
    for (int point_index = 0; point_index < ROAD_CHECK_POINT_COUNT; point_index++) {
        const float *direction = CHECK_DIRECTIONS[point_index];
        float point_x = x + ROAD_CLEARANCE_METERS * direction[0];
        float point_y = y + ROAD_CLEARANCE_METERS * direction[1];
        if (is_road_point(planting, point_x, point_y))
            return true;
    }
    return false;
}


// `is_clump_point_bare` returns true when a clump point at `x` and `y` must stay empty: its
// planting cell or the point itself has a tree share of 0, or a road lies near. The cell share
// comes from the random point of the cell, and a clump point can lie in the plains next to it.
static bool is_clump_point_bare(const Planting *planting, float x, float y) {
    if (find_point_share(planting, x, y) <= 0 || find_tree_share(planting, x, y) <= 0)
        return true;
    return is_near_road(planting, x, y);
}


// `is_close_to_clump_tree` returns true when one of the first `clump_tree_count` clump trees, at
// `clump_xs` and `clump_ys`, stands closer than `CLUMP_SPACING_METERS` to `x` and `y`.
static bool is_close_to_clump_tree(float x, float y, const float *clump_xs, const float *clump_ys,
                                   int clump_tree_count) {
    for (int tree_index = 0; tree_index < clump_tree_count; tree_index++) {
        float x_distance = x - clump_xs[tree_index];
        float y_distance = y - clump_ys[tree_index];
        float distance_squared = x_distance * x_distance + y_distance * y_distance;
        if (distance_squared < CLUMP_SPACING_METERS * CLUMP_SPACING_METERS)
            return true;
    }
    return false;
}


// `plant_clump` plants a clump of trees of one random model around `center`, and returns the
// number of trees planted. It tries `MIN_CLUMP_TREES` to `MAX_CLUMP_TREES` points, the first one
// at `center` and the others within `CLUMP_RADIUS_METERS`.
static int plant_clump(const Planting *planting, TreeSpot center, uint32_t *random_state) {
    int model_index = pick_model(&planting->mix, grass_next_random(random_state));
    int count_range = MAX_CLUMP_TREES - MIN_CLUMP_TREES + 1;
    int target_count =
        MIN_CLUMP_TREES + (int)(grass_next_random(random_state) * (float)count_range);
    // The roll stays below 1. The clamp is a safeguard: a product rounded up to `count_range`
    // would overrun the clump arrays.
    target_count = clamp_int(target_count, MIN_CLUMP_TREES, MAX_CLUMP_TREES);
    float clump_xs[MAX_CLUMP_TREES];
    float clump_ys[MAX_CLUMP_TREES];
    int planted_count = 0;
    for (int try_index = 0; try_index < target_count; try_index++) {
        // The square root spreads the points evenly over the disc area. Without it, they would
        // gather near the center.
        float distance = CLUMP_RADIUS_METERS * sqrtf(grass_next_random(random_state));
        float direction = FULL_TURN_RADIANS * grass_next_random(random_state);
        float x = center.x;
        float y = center.y;
        if (try_index > 0) {
            x += distance * cosf(direction);
            y += distance * sinf(direction);
        }

        // Points on bare ground, such as the plains, the rings around props, and the road
        // sides, stay empty. A full tree list ends the clump.
        bool is_bare_ground = is_clump_point_bare(planting, x, y);
        if (is_bare_ground || is_close_to_clump_tree(x, y, clump_xs, clump_ys, planted_count))
            continue;
        if (!add_tree(planting, x, y, model_index, random_state))
            break;
        clump_xs[planted_count] = x;
        clump_ys[planted_count] = y;
        planted_count++;
    }
    return planted_count;
}


// `plant_at_spot` plants a clump at `spot` while `is_clumped` is set, and otherwise one tree of a
// random model, unless a road lies within `ROAD_CLEARANCE_METERS`. It returns the number of trees
// planted.
static int plant_at_spot(const Planting *planting, TreeSpot spot, uint32_t *random_state) {
    if (planting->is_clumped)
        return plant_clump(planting, spot, random_state);
    if (is_near_road(planting, spot.x, spot.y))
        return 0;
    int model_index = pick_model(&planting->mix, grass_next_random(random_state));
    return add_tree(planting, spot.x, spot.y, model_index, random_state) ? 1 : 0;
}


// `place_trees` keeps the point of each planting cell with the chance of its tree share times
// `share_scale`, unless a tree stands too close, and plants a tree or a clump there. It returns
// the number of trees added to the procedural tree list.
static int place_trees(const Planting *planting, int cell_count, float share_scale) {
    // The spacing is smaller than a cell side. A close tree can only stand in a neighbor cell
    // of this row or the row above, and the loop keeps only these two rows.
    const PlantingGrid *grid = &planting->grid;
    TreeSpot *previous_row = calloc((size_t)grid->column_count, sizeof *previous_row);
    TreeSpot *current_row = calloc((size_t)grid->column_count, sizeof *current_row);
    // With clumps, fewer points are kept. Without the division, the tree count would grow by
    // about the mean clump size.
    float mean_clump_size = (float)(MIN_CLUMP_TREES + MAX_CLUMP_TREES) / 2;
    float spot_share_scale = planting->is_clumped ? share_scale / mean_clump_size : share_scale;
    int planted_count = 0;
    int row_index = 0;
    int column_index = 0;

    // One flat loop over the cells, with running row and column indexes: with nested loops, the
    // clang static analyzer reported array bound findings.
    for (int cell_index = 0; cell_index < cell_count; cell_index++) {
        uint32_t random_state;
        TreeSpot spot = find_cell_spot(planting, column_index, row_index, &random_state);
        float keep_roll = grass_next_random(&random_state);
        bool is_kept = keep_roll < planting->tree_shares[cell_index] * spot_share_scale;
        spot.is_planted = is_kept && !is_near_planted_tree(spot, previous_row, current_row,
                                                           column_index, grid->column_count);
        current_row[column_index] = spot;
        if (spot.is_planted)
            planted_count += plant_at_spot(planting, spot, &random_state);

        // At the end of a row, the finished row becomes the row above.
        column_index++;
        if (column_index < grid->column_count)
            continue;
        column_index = 0;
        row_index++;
        TreeSpot *finished_row = current_row;
        current_row = previous_row;
        previous_row = finished_row;
    }
    free(previous_row);
    free(current_row);
    return planted_count;
}


// `plant_trees` computes the tree share of each planting cell, scales the shares in proportion to
// `procedural_tree_density`, and fills and sorts the procedural tree list. It logs the tree count
// and the time.
static void plant_trees(void *session) {
    double start_seconds = profiler_now();
    Planting planting = {
        .is_clumped = planting_config->is_procedural_tree_clumps_on,
    };
    if (!grass_read_ground_tables(&planting.ground)) {
        mod_write_log("procedural_trees: terrain tables missing: no trees planted");
        return;
    }
    // The scene draw prepares the terrain grid copy and the tile samples, but the first scene
    // draw of the map has not run yet.
    grass_read_session_playfield(&planting.ground, session);
    grass_prepare_terrain_grid_copy();
    grass_prepare_ground_samples(&planting.ground);

    // The mission path seeds all random numbers. Each load of a map places the same trees.
    const GameString *mission_path = gc_get_field_address(session, SESSION_MISSION_PATH);
    planting.seed = hash_text(mission_path->text);
    planting.grid = make_planting_grid(&planting.ground);
    planting.highest_height = grass_find_highest_ground(&planting.ground);
    int cell_count = planting.grid.column_count * planting.grid.row_count;
    float *tree_shares = calloc((size_t)cell_count, sizeof *tree_shares);
    find_tree_shares(&planting, tree_shares);
    clear_around_props(&planting.grid, tree_shares);
    planting.tree_shares = tree_shares;

    int density_percent = planting_config->procedural_tree_density_percent;
    float share_scale = DEFAULT_DENSITY_SHARE_SCALE * (float)density_percent / PERCENT;
    prepare_model_mix(&planting.mix);
    int planted_count = place_trees(&planting, cell_count, share_scale);
    free(tree_shares);
    trees_sort_procedural_trees();

    double elapsed_milliseconds = (profiler_now() - start_seconds) * MILLISECONDS_PER_SECOND;
    mod_write_log("procedural_trees: %d trees planted on %d cells (density %d%%, share scale "
                  "%.2f, %s models, %s), %.0f ms",
                  planted_count, cell_count, density_percent, share_scale,
                  planting.mix.is_map_mix ? "map" : "default",
                  planting.is_clumped ? "clumps" : "single trees", elapsed_milliseconds);
}


// `hook_setup_world` plants the trees after the world set-up of each map load, while
// `remove_map_trees` and `procedural_trees` are on. `CL_Session::CreateProps` (0x4a1b30) runs
// too early: the game reads the playfield square from the `.ENV` file after it.
static bool THISCALL hook_setup_world(void *session) {
    bool is_set_up = original_setup_world(session);
    // The list is cleared even while the settings are off; otherwise, the trees of the last map
    // would stay drawn on this one.
    trees_clear_procedural_trees();
    bool is_planting_on =
        planting_config->is_map_trees_removed && planting_config->is_procedural_trees_on;
    if (is_set_up && is_planting_on)
        plant_trees(session);
    return is_set_up;
}


// `procedural_trees_install_hook` hooks `CL_Session::SetupWorld` (0x4a1640). The hook reads the
// settings at each map load.
void procedural_trees_install_hook(InstallHookFunction install_hook, const ModConfig *config) {
    planting_config = config;
    original_setup_world = install_hook(SETUP_WORLD_ADDRESS, SETUP_WORLD_STOLEN_BYTES,
                                        (const void *)hook_setup_world);
    if (!original_setup_world)
        mod_write_log("procedural_trees: hook of the world setup failed: no procedural trees");
}
