#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "graphics.h"
#include "game_textures.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "scene_view.h"
#include "grass_draw.h"
#include "grass_ground.h"
#include "grass_wind.h"
#include "fog_of_war.h"

// procedural_tree_draw.c draws the procedural trees of mod/gameplay/procedural_trees.c. Each tree
// is two crossed upright texture cards, like the game's texture-only tree models, but larger and
// tinted toward the grass color. The mod draws them itself. As game props, they would take no size
// or tint per tree, and the fog of war dimming (fog_of_war.c) would stop past `MAX_SHOWN_MODELS`
// static models.
//
// All lists are static arrays. Heap memory would leak at each hot reload of the core DLL; after a
// reload, the tree list stays empty until the next map load.

// Tree limits for the whole map and for one frame. TODO: confirm how these limits were chosen.
#define MAX_PROCEDURAL_TREES 200000
#define MAX_FRAME_TREES 30000
#define CARDS_PER_TREE 2
#define TREE_VERTICES (CARDS_PER_TREE * TUFT_VERTICES)
#define MAX_FRAME_VERTICES (MAX_FRAME_TREES * TREE_VERTICES)
// The map is cut into square blocks of `BLOCK_METERS` per side, and the view test culls whole
// blocks. `BLOCK_SIDE_COUNT` is the map side of 6400 meters (`MAP_SIDE_CELLS` times
// `MAP_CELL_METERS`) divided by `BLOCK_METERS`.
#define BLOCK_METERS 64.0f
#define BLOCK_SIDE_COUNT 100
#define BLOCK_COUNT (BLOCK_SIDE_COUNT * BLOCK_SIDE_COUNT)
// Shown block limit for one frame. Each shown block keeps a gust list (`BlockGusts`) of about
// 1.3 KB, and a list for each of the 10,000 map blocks would take about 13 MB. 2048 blocks cover
// about 8 km2, more than the view to the fog end holds. TODO: confirm with the profiler at long
// view ranges.
#define MAX_SHOWN_BLOCKS 2048
// Lean of the card tops, in card heights, at 100% `procedural_tree_wind`. The values are first
// guesses at two thirds of the steady and gust leans of the grass tufts (grass_tuft.c). TODO:
// confirm the look.
#define TREE_STEADY_LEAN 0.02f
#define TREE_GUST_LEAN 0.2f
// Two thirds of the full downwash lean of the grass tufts, like the gust lean. The
// `procedural_tree_wind` factor does not scale it, as `grass_wind` does not scale the grass
// downwash lean.
#define TREE_DOWNWASH_LEAN 1.6f
// STALE: the downwash lean now reaches 3.2 at a push of 2
// WHY: the downwash lean alone reaches 1.6 at a push of 2, where the second-order sink would put
// the card top under its foot. At 1, the top keeps half the card height.
#define MAX_TREE_LEAN 1.0f
#define BOX_CORNER_COUNT 8
#define COLOR_CHANNEL_COUNT 3
// `grass_draw_vertices` multiplies the texture by twice the vertex color (`D3DTOP_MODULATE2X`),
// and the vertex color is halved to cancel the doubling.
#define MODULATE_2X_SCALE 0.5f
// The cards stand upright and turn every way, and they face the sun halfway on average. TODO:
// confirm how the game lights its texture-only props.
#define MEAN_SUN_SHARE 0.5f
#define PERCENT 100.0f        // divisor from a setting percent to a share from 0 to 1

// Card size and mean texture color of one tree model.
typedef struct {
    const char *texture_path;
    float half_width;                                 // half the card width, in meters
    float height;                                     // card height, in meters
    float texture_levels[COLOR_CHANNEL_COUNT];        // mean red, green, and blue, from 0 to 1
} CardModel;

// The sizes come from the model files in graphics.sdf (`PACKMOD/ENTMODELS`). The texture levels
// are the mean red, green, and blue of the texture pixels with an alpha of at least 0x60, the
// alpha test reference.
static const CardModel CARD_MODELS[PROCEDURAL_TREE_MODEL_COUNT] = {
    [PROCEDURAL_TREE_D_TREE_02] =
        {
            .texture_path = "textures/D_tree_02.tga",
            .half_width = 21.0f,
            .height = 15.0f,
            .texture_levels = {0.234f, 0.171f, 0.040f},
        },
    [PROCEDURAL_TREE_D_TREE_03] =
        {
            .texture_path = "textures/D_tree_03.tga",
            .half_width = 3.12f,
            .height = 12.0f,
            .texture_levels = {0.341f, 0.262f, 0.150f},
        },
    [PROCEDURAL_TREE_D_TREE_14] =
        {
            .texture_path = "textures/D_tree_14.tga",
            .half_width = 3.72f,
            .height = 18.03f,
            .texture_levels = {0.295f, 0.204f, 0.085f},
        },
    [PROCEDURAL_TREE_D_TREE_15] =
        {
            .texture_path = "textures/D_tree_15.tga",
            .half_width = 2.79f,
            .height = 10.32f,
            .texture_levels = {0.286f, 0.200f, 0.081f},
        },
    [PROCEDURAL_TREE_D_BUSH_01] =
        {
            .texture_path = "textures/D_bush_01.tga",
            .half_width = 6.0f,
            .height = 10.0f,
            .texture_levels = {0.589f, 0.306f, 0.068f},
        },
};

// One tree of the map list.
typedef struct {
    float x;
    float height;        // ground height at the tree foot
    float y;
    float axis_x;        // unit map direction of the first card, along its width
    float axis_y;
    float size_deviation;        // random value from -1 to 1 for the tree size
    ProceduralTreeModel model;
} DrawnTree;

// Trees of one map block. The trees of `model` lie in `drawn_trees` from
// `first_tree_indexes[model]` up to, but not including, `first_tree_indexes[model + 1]`.
typedef struct {
    int first_tree_indexes[PROCEDURAL_TREE_MODEL_COUNT + 1];
    float lowest_height;         // lowest ground height at a tree foot in the block
    float highest_height;        // highest ground height at a tree foot in the block
} TreeBlock;

// View, light, and settings of the frame, read once per frame by `read_tree_frame`.
typedef struct {
    SceneView scene;
    float light_levels[COLOR_CHANNEL_COUNT];        // card color bytes before the halving
    const GroundTables *ground;                     // ground of the loaded map; NULL without one
    float grass_color_share;         // `procedural_tree_grass_color` share, from 0 to 1
    float grass_match_factor;        // bump texture level times the `grass_brightness` share
    float width_factor;              // `procedural_tree_width` share
    float height_factor;             // `procedural_tree_height` share
    float size_variety;              // `procedural_tree_size_variety` share
    float fog_end_depth;             // view depth where the fog table ends
    GrassWind wind;                  // wind and downwash; the gust lean factor is unused
    float wind_strength;             // `procedural_tree_wind` share; 0 skips the gusts
    float brightness_factor;         // `procedural_tree_brightness` share
} TreeFrame;

// Foot, top, and colors of one tree in the frame, the same for its two cards. The card tops lie
// `top_height` above the foot, shifted by the lean.
typedef struct {
    WorldPoint foot;
    float top_height;
    float top_x_offset;        // map shift of the card tops along x, from the lean
    float top_y_offset;
    D3DCOLOR diffuse;
    D3DCOLOR specular;        // distance fog color
} PlacedTree;

// `drawn_trees` holds the trees of the map, sorted by block, then by model, after
// `trees_sort_procedural_trees`.
static DrawnTree drawn_trees[MAX_PROCEDURAL_TREES];
static int drawn_tree_count;
// `blocks` holds the map blocks row by row, along the map `y` axis, and holds valid data only at
// the indexes of `filled_block_indexes`, the blocks with trees.
static TreeBlock blocks[BLOCK_COUNT];
static int filled_block_indexes[BLOCK_COUNT];
static int filled_block_count;
static int shown_block_indexes[MAX_SHOWN_BLOCKS];        // filled blocks in the view of the frame
// `shown_block_gusts` holds the gust blobs of each shown block, in `shown_block_indexes` order. It
// is filled only while `wind_strength` is above 0.
static BlockGusts shown_block_gusts[MAX_SHOWN_BLOCKS];
static GrassVertex frame_vertices[MAX_FRAME_VERTICES];
static bool is_full_logged;        // the frame tree limit was logged since the last map load
// `is_block_limit_logged` is true when the frame block limit was logged since the last map load.
static bool is_block_limit_logged;


// `clamp_block_index` returns the block column or row of the map coordinate `coordinate_meters`,
// clamped to the block grid.
static int clamp_block_index(float coordinate_meters) {
    int index = (int)floorf(coordinate_meters / BLOCK_METERS);
    if (index < 0)
        return 0;
    return index >= BLOCK_SIDE_COUNT ? BLOCK_SIDE_COUNT - 1 : index;
}


// `find_block_index` returns the index in `blocks` of the block that holds the foot of `tree`.
static int find_block_index(const DrawnTree *tree) {
    return clamp_block_index(tree->y) * BLOCK_SIDE_COUNT + clamp_block_index(tree->x);
}


// `find_sort_key` returns the sort order of `tree`: by block, then by model within a block.
static int find_sort_key(const DrawnTree *tree) {
    return find_block_index(tree) * PROCEDURAL_TREE_MODEL_COUNT + (int)tree->model;
}


// `compare_trees` is the `qsort` comparison of two trees by their `find_sort_key` keys.
static int compare_trees(const void *first, const void *second) {
    int first_key = find_sort_key(first);
    int second_key = find_sort_key(second);
    return (first_key > second_key) - (first_key < second_key);
}


// `trees_clear_procedural_trees` empties the tree list before the trees of a new map are added.
void trees_clear_procedural_trees(void) {
    drawn_tree_count = 0;
    filled_block_count = 0;
    is_full_logged = false;
    is_block_limit_logged = false;
}


// `trees_add_procedural_tree` adds `tree` to the tree list. It returns false when the list is
// full. The draw skips the added trees until `trees_sort_procedural_trees` runs.
bool trees_add_procedural_tree(const ProceduralTree *tree) {
    if (drawn_tree_count >= MAX_PROCEDURAL_TREES)
        return false;
    drawn_trees[drawn_tree_count] = (DrawnTree){
        .x = tree->x,
        .height = tree->height,
        .y = tree->y,
        .axis_x = cosf(tree->angle_radians),
        .axis_y = sinf(tree->angle_radians),
        .size_deviation = tree->size_deviation,
        .model = tree->model,
    };
    drawn_tree_count++;
    return true;
}


// `is_tree_in_block` returns true when the tree at `tree_index` exists, lies in the block at
// `block_index`, and uses `model`.
static bool is_tree_in_block(int tree_index, int block_index, int model) {
    if (tree_index >= drawn_tree_count)
        return false;
    const DrawnTree *tree = &drawn_trees[tree_index];
    return find_block_index(tree) == block_index && (int)tree->model == model;
}


// `trees_sort_procedural_trees` sorts the tree list by block and model, then fills the tree
// ranges and ground height spans of the blocks with trees. It runs after the last added tree.
void trees_sort_procedural_trees(void) {
    qsort(drawn_trees, (size_t)drawn_tree_count, sizeof drawn_trees[0], compare_trees);

    // Each pass of the outer loop reads the sorted trees of one block.
    filled_block_count = 0;
    int tree_index = 0;
    while (tree_index < drawn_tree_count) {
        int block_index = find_block_index(&drawn_trees[tree_index]);
        TreeBlock *block = &blocks[block_index];
        block->lowest_height = FLT_MAX;
        block->highest_height = -FLT_MAX;
        for (int model = 0; model < PROCEDURAL_TREE_MODEL_COUNT; model++) {
            block->first_tree_indexes[model] = tree_index;
            for (; is_tree_in_block(tree_index, block_index, model); tree_index++) {
                float height = drawn_trees[tree_index].height;
                block->lowest_height = fminf(block->lowest_height, height);
                block->highest_height = fmaxf(block->highest_height, height);
            }
        }
        block->first_tree_indexes[PROCEDURAL_TREE_MODEL_COUNT] = tree_index;
        filled_block_indexes[filled_block_count] = block_index;
        filled_block_count++;
    }
}


// `find_card_light` writes the card color bytes, red, green, and blue, for the ambient light plus
// the mean sun share of the map environment light.
static void find_card_light(const SceneView *scene, float *light_levels) {
    // Without a client session, the environment light read leaves these values: full ambient
    // light and no sun.
    float ambient[COLOR_CHANNEL_COUNT] = {1, 1, 1};
    float sun[COLOR_CHANNEL_COUNT] = {0, 0, 0};
    grass_read_environment_light(ambient, sun);
    for (int channel = 0; channel < COLOR_CHANNEL_COUNT; channel++) {
        float level = ambient[channel] + sun[channel] * MEAN_SUN_SHARE;
        light_levels[channel] = scene_view_convert_color_level(scene, level);
    }
}


// `find_largest_card` writes the largest card half width as `largest_half_width`, and the largest
// card height as `tallest_height`, over all models at the largest random size of the frame
// settings.
static void find_largest_card(const TreeFrame *frame, float *largest_half_width,
                              float *tallest_height) {
    float largest_size = 1 + frame->size_variety;
    *largest_half_width = 0;
    *tallest_height = 0;
    for (int model = 0; model < PROCEDURAL_TREE_MODEL_COUNT; model++) {
        *largest_half_width = fmaxf(*largest_half_width, CARD_MODELS[model].half_width);
        *tallest_height = fmaxf(*tallest_height, CARD_MODELS[model].height);
    }
    *largest_half_width *= frame->width_factor * largest_size;
    *tallest_height *= frame->height_factor * largest_size;
}


// `find_lowest_depth` returns the lowest view depth (clip `w`) over the 8 corners of the box from
// `low_corner` to `high_corner`.
static float find_lowest_depth(const SceneView *scene, WorldPoint low_corner,
                               WorldPoint high_corner) {
    float lowest_depth = FLT_MAX;
    // Bits 0, 1, and 2 of `corner_index` pick the high or low `x`, height, and `y` of the corner.
    for (unsigned corner_index = 0; corner_index < BOX_CORNER_COUNT; corner_index++) {
        WorldPoint corner = {
            .x = corner_index & 1u ? high_corner.x : low_corner.x,
            .height = corner_index & 2u ? high_corner.height : low_corner.height,
            .y = corner_index & 4u ? high_corner.y : low_corner.y,
        };
        ClipPoint clip = scene_view_find_clip_point(scene->world_to_clip, corner);
        lowest_depth = fminf(lowest_depth, clip.w);
    }
    return lowest_depth;
}


static void find_block_min_corner(int block_index, float *min_x, float *min_y) {
    int column_index = block_index % BLOCK_SIDE_COUNT;
    int row_index = block_index / BLOCK_SIDE_COUNT;
    *min_x = (float)column_index * BLOCK_METERS;
    *min_y = (float)row_index * BLOCK_METERS;
}


// `is_block_shown` returns true when the block at `block_index` may hold trees in the view and
// before the fog end. The test box widens the block by `largest_half_width` on each map side, and
// raises its top by `tallest_height`; otherwise, cards that stick out of the block could vanish.
static bool is_block_shown(const TreeFrame *frame, int block_index, float largest_half_width,
                           float tallest_height) {
    const TreeBlock *block = &blocks[block_index];
    float min_x;
    float min_y;
    find_block_min_corner(block_index, &min_x, &min_y);

    // The box spans the block trees from the lowest tree foot to the top of the tallest card.
    WorldPoint low_corner = {
        .x = min_x - largest_half_width,
        .height = block->lowest_height,
        .y = min_y - largest_half_width,
    };
    WorldPoint high_corner = {
        .x = min_x + BLOCK_METERS + largest_half_width,
        .height = block->highest_height + tallest_height,
        .y = min_y + BLOCK_METERS + largest_half_width,
    };

    // The block is also left out when its nearest corner lies past the fog end (`fog_end_depth`).
    if (!scene_view_is_box_visible(&frame->scene, low_corner, high_corner))
        return false;
    return find_lowest_depth(&frame->scene, low_corner, high_corner) <= frame->fog_end_depth;
}


// `list_shown_blocks` writes the filled blocks that pass the view test to `shown_block_indexes`,
// up to `MAX_SHOWN_BLOCKS`, and returns their count. While the trees take wind, it also picks the
// gust blobs of each shown block.
static int list_shown_blocks(const TreeFrame *frame) {
    float largest_half_width;
    float tallest_height;
    find_largest_card(frame, &largest_half_width, &tallest_height);
    int shown_count = 0;
    for (int filled_index = 0; filled_index < filled_block_count; filled_index++) {
        int block_index = filled_block_indexes[filled_index];
        if (!is_block_shown(frame, block_index, largest_half_width, tallest_height))
            continue;
        // The blocks past the limit are left out, and the first such frame since the map load
        // writes a log line.
        if (shown_count >= MAX_SHOWN_BLOCKS) {
            if (!is_block_limit_logged)
                mod_write_log("procedural trees: frame limit of %d blocks reached",
                              MAX_SHOWN_BLOCKS);
            is_block_limit_logged = true;
            break;
        }
        shown_block_indexes[shown_count] = block_index;
        // `BlockGusts` holds enough blobs for a 64 m block. The block spans at most 2 x 2 gust
        // cells of 210 m, like a 32 m grass block (`MAX_BLOCK_GUST_CELLS` in grass_wind.h).
        if (frame->wind_strength > 0) {
            float min_x;
            float min_y;
            find_block_min_corner(block_index, &min_x, &min_y);
            grass_pick_block_gusts(&frame->wind, &shown_block_gusts[shown_count], min_x, min_y,
                                   BLOCK_METERS);
        }
        shown_count++;
    }
    return shown_count;
}


// `find_ground_tint` writes the color factors that blend the card color of `tree` toward the grass
// tuft color at its foot, by the `procedural_tree_grass_color` share. The factors are 1 at a share
// of 0, without ground tables, and outside the tile grid.
static void find_ground_tint(const TreeFrame *frame, const DrawnTree *tree, float *tints) {
    for (int channel = 0; channel < COLOR_CHANNEL_COUNT; channel++)
        tints[channel] = 1;
    if (!frame->ground || frame->grass_color_share <= 0)
        return;
    const GroundSample *sample = grass_find_ground_sample(frame->ground, tree->x, tree->y);
    if (!sample)
        return;
    float ground_light[COLOR_CHANNEL_COUNT];
    grass_find_ground_light(frame->ground, tree->x, tree->y, 0, ground_light);

    // The match follows the leaf color match of the detailed trees (trees.c,
    // `blend_leaf_grass_color`), without the `TREE_BRIGHTNESS` factor of those trees. The grass
    // tufts show the ground color lit like the terrain, times the bump texture level and the
    // `grass_brightness` share. The cards show their mean texture level times the card light.
    const float ground_levels[COLOR_CHANNEL_COUNT] = {sample->red, sample->green, sample->blue};
    const float *texture_levels = CARD_MODELS[tree->model].texture_levels;
    float share = frame->grass_color_share;
    for (int channel = 0; channel < COLOR_CHANNEL_COUNT; channel++) {
        uint8_t lit_byte = scene_view_convert_color_level(&frame->scene, ground_light[channel]);
        float lit_level = (float)lit_byte / MAX_COLOR_LEVEL;
        float grass_level = ground_levels[channel] * lit_level * frame->grass_match_factor;
        float card_level =
            texture_levels[channel] * frame->light_levels[channel] / MAX_COLOR_LEVEL;
        if (card_level > 0)
            tints[channel] = 1 - share + share * grass_level / card_level;
    }
}


// `make_color_byte` rounds the color `level` to a byte, clamped to the range from 0 to 255.
static uint8_t make_color_byte(float level) {
    if (level <= 0)
        return 0;
    return level >= MAX_COLOR_LEVEL ? (uint8_t)MAX_COLOR_LEVEL : (uint8_t)lrintf(level);
}


// `find_tree_diffuse` returns the vertex color of `tree`: the card light, halved for the doubling
// of the draw, times the ground tint, the brightness factor, and the fog of war light of the
// static props (fog_of_war.c).
static D3DCOLOR find_tree_diffuse(const TreeFrame *frame, const DrawnTree *tree) {
    float tints[COLOR_CHANNEL_COUNT];
    find_ground_tint(frame, tree, tints);
    float fog_of_war_light = fog_find_static_model_light_share(tree->x, tree->y);
    uint8_t levels[COLOR_CHANNEL_COUNT];
    for (int channel = 0; channel < COLOR_CHANNEL_COUNT; channel++) {
        float level = frame->light_levels[channel] * MODULATE_2X_SCALE * tints[channel];
        levels[channel] = make_color_byte(level * frame->brightness_factor * fog_of_war_light);
    }
    return RGBA_MAKE(levels[0], levels[1], levels[2], 0xff);
}


// `write_card` writes the 4 vertices of one card of the tree `placed` into `card`. The card bottom
// edge runs through the tree foot, from the foot minus (`side_x`, `side_y`) to the foot plus that
// offset, and the top edge follows the leaning tree top.
static void write_card(GrassVertex *card, const PlacedTree *placed, float side_x, float side_y) {
    // The corners follow the tuft order (grass_draw.h): bottom left, bottom right, top left, and
    // top right. The texture `v` runs from 0 at the image top to 1 at its bottom.
    const float corner_sides[TUFT_VERTICES] = {-1, 1, -1, 1};
    const float corner_tops[TUFT_VERTICES] = {0, 0, 1, 1};
    const float corner_us[TUFT_VERTICES] = {0, 1, 0, 1};
    const float corner_vs[TUFT_VERTICES] = {1, 1, 0, 0};
    for (int corner_index = 0; corner_index < TUFT_VERTICES; corner_index++) {
        float side = corner_sides[corner_index];
        float top = corner_tops[corner_index];
        card[corner_index] = (GrassVertex){
            .x = placed->foot.x + side * side_x + top * placed->top_x_offset,
            .height = placed->foot.height + top * placed->top_height,
            .y = placed->foot.y + side * side_y + top * placed->top_y_offset,
            .diffuse = placed->diffuse,
            .specular = placed->specular,
            .u = corner_us[corner_index],
            .v = corner_vs[corner_index],
        };
    }
}


// `find_tree_lean` returns the steady and gust lean of `tree` along the wind, in card heights and
// scaled by `procedural_tree_wind`. `gusts` must hold the gust blobs of the tree block.
static float find_tree_lean(const TreeFrame *frame, const BlockGusts *gusts,
                            const DrawnTree *tree) {
    // Without wind, `list_shown_blocks` leaves `gusts` unfilled.
    if (frame->wind_strength <= 0)
        return 0;
    float gust = grass_find_gust(&frame->wind, gusts, tree->x, tree->y);
    return frame->wind_strength * (TREE_STEADY_LEAN + TREE_GUST_LEAN * gust);
}


// `add_tree_vertices` writes the vertices of the two crossed cards of `tree` into `vertices`, with
// the tree size, lean, colors, and distance fog. It returns false when the tree lies past the fog
// end, and writes nothing then.
static bool add_tree_vertices(const TreeFrame *frame, const BlockGusts *gusts,
                              const DrawnTree *tree, GrassVertex *vertices) {
    const CardModel *model = &CARD_MODELS[tree->model];
    float size_factor = 1 + frame->size_variety * tree->size_deviation;
    float half_width = model->half_width * frame->width_factor * size_factor;
    float card_height = model->height * frame->height_factor * size_factor;
    WorldPoint foot = {
        .x = tree->x,
        .height = tree->height,
        .y = tree->y,
    };

    // The tree takes the distance fog at the middle height of its cards, and is skipped past the
    // fog end.
    WorldPoint center = foot;
    center.height += card_height / 2;
    ClipPoint clip = scene_view_find_clip_point(frame->scene.world_to_clip, center);
    if (clip.w > frame->fog_end_depth)
        return false;

    // Like the grass tuft tops (`find_tuft_top` in grass_tuft.c), the card tops shift along the
    // wind and the downwash push, and sink by half the squared lean, the second-order term of
    // 1 - cos. Without the sink, the cards would grow longer as they lean.
    float lean = find_tree_lean(frame, gusts, tree);
    DownwashPush push = grass_find_downwash(&frame->wind, tree->x, tree->y);
    float lean_x = frame->wind.wind_x * lean + push.x * TREE_DOWNWASH_LEAN;
    float lean_y = frame->wind.wind_y * lean + push.y * TREE_DOWNWASH_LEAN;
    float lean_squared = lean_x * lean_x + lean_y * lean_y;
    if (lean_squared > MAX_TREE_LEAN * MAX_TREE_LEAN) {
        float lean_scale = MAX_TREE_LEAN / sqrtf(lean_squared);
        lean_x *= lean_scale;
        lean_y *= lean_scale;
        lean_squared = MAX_TREE_LEAN * MAX_TREE_LEAN;
    }
    PlacedTree placed = {
        .foot = foot,
        .top_height = card_height * (1 - 0.5f * lean_squared),
        .top_x_offset = lean_x * card_height,
        .top_y_offset = lean_y * card_height,
        .diffuse = find_tree_diffuse(frame, tree),
        .specular = scene_view_find_depth_fog(&frame->scene, clip.w),
    };

    // The second card is the first one turned by a quarter turn about the vertical axis.
    float side_x = tree->axis_x * half_width;
    float side_y = tree->axis_y * half_width;
    write_card(&vertices[0], &placed, side_x, side_y);
    write_card(&vertices[TUFT_VERTICES], &placed, -side_y, side_x);
    return true;
}


// `add_model_vertices` adds the card vertices of the `model` trees in the shown blocks to
// `frame_vertices`, after the first `vertex_count` vertices, and returns the new vertex count.
// The trees that no longer fit in the frame buffer are left out, and the first such frame since
// the map load writes a log line.
static int add_model_vertices(const TreeFrame *frame, int model, int shown_block_count,
                              int vertex_count) {
    for (int shown_index = 0; shown_index < shown_block_count; shown_index++) {
        const TreeBlock *block = &blocks[shown_block_indexes[shown_index]];
        const BlockGusts *gusts = &shown_block_gusts[shown_index];
        int last_index = block->first_tree_indexes[model + 1];
        for (int tree_index = block->first_tree_indexes[model]; tree_index < last_index;
             tree_index++) {
            if (vertex_count + TREE_VERTICES > MAX_FRAME_VERTICES) {
                if (!is_full_logged)
                    mod_write_log("procedural trees: frame limit of %d trees reached",
                                  MAX_FRAME_TREES);
                is_full_logged = true;
                return vertex_count;
            }
            const DrawnTree *tree = &drawn_trees[tree_index];
            if (add_tree_vertices(frame, gusts, tree, &frame_vertices[vertex_count]))
                vertex_count += TREE_VERTICES;
        }
    }
    return vertex_count;
}


// `read_tree_frame` reads the view, light, wind, and settings of the frame into `frame`. It fills
// `ground` with the ground tables, and `frame` points to them while they could be read. It returns
// false when the view could not be read.
static bool read_tree_frame(const void *game_view, const ModConfig *config, void *settings,
                            GroundTables *ground, TreeFrame *frame) {
    if (!scene_view_read(game_view, &frame->scene))
        return false;
    // During the lit model draw, the color table pointer can still point at the gray-mode table.
    // The trees take the world table of the terrain draw instead, like the detailed trees
    // (trees.c).
    frame->scene.color_table = gc_get_field_address(settings, SETTINGS_WORLD_COLOR_TABLE);
    find_card_light(&frame->scene, frame->light_levels);

    // The ground tables and settings give the grass color match and the tree sizes.
    bool has_ground = grass_read_ground_tables(ground);
    if (has_ground)
        grass_prepare_ground_samples(ground);
    frame->ground = has_ground ? ground : NULL;
    frame->grass_color_share = (float)config->procedural_tree_grass_color_percent / PERCENT;
    float bump_level = has_ground && ground->is_bump_on ? grass_read_bump_texture_level() : 1;
    frame->grass_match_factor = bump_level * (float)config->grass_brightness_percent / PERCENT;
    frame->width_factor = (float)config->procedural_tree_width_percent / PERCENT;
    frame->height_factor = (float)config->procedural_tree_height_percent / PERCENT;
    frame->size_variety = (float)config->procedural_tree_size_variety_percent / PERCENT;
    frame->brightness_factor = (float)config->procedural_tree_brightness_percent / PERCENT;
    frame->wind_strength = (float)config->procedural_tree_wind_percent / PERCENT;
    // The trees scale their gust lean by `wind_strength`, and the grass gust lean factor stays 0.
    grass_read_wind(&frame->wind, 0);

    // The depths past the end of the fog table take its last entry, and the trees there are
    // skipped. TODO: confirm that this entry is full fog; otherwise, the trees would pop in at the
    // fog end.
    float fog_scale = frame->scene.fog_scale;
    frame->fog_end_depth = fog_scale > 0 ? LAST_FOG_LEVEL / fog_scale : FLT_MAX;
    return true;
}


// `trees_draw_procedural_trees` draws the trees of the shown blocks, one draw call per model.
// It runs in the lit model draw hook (grass.c), and skips the models whose texture could not be
// loaded.
void trees_draw_procedural_trees(const void *game_view, const ModConfig *config) {
    if (filled_block_count == 0)
        return;
    void *settings = gc_read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    IDirect3DDevice7 *device = scene_view_find_device();
    if (!settings || !device)
        return;

    // The kept textures stay loaded across frames, until the game deletes all textures.
    static KeptTexture kept_textures[PROCEDURAL_TREE_MODEL_COUNT];
    void *textures[PROCEDURAL_TREE_MODEL_COUNT];
    for (int model = 0; model < PROCEDURAL_TREE_MODEL_COUNT; model++) {
        const char *path = CARD_MODELS[model].texture_path;
        textures[model] = game_textures_get(&kept_textures[model], path);
    }
    GroundTables ground;
    TreeFrame frame;
    if (!read_tree_frame(game_view, config, settings, &ground, &frame))
        return;

    // The vertices are grouped by model. The vertices of `model` run from `slice_starts[model]`
    // up to `slice_starts[model + 1]`.
    int shown_block_count = list_shown_blocks(&frame);
    int slice_starts[PROCEDURAL_TREE_MODEL_COUNT + 1];
    int vertex_count = 0;
    for (int model = 0; model < PROCEDURAL_TREE_MODEL_COUNT; model++) {
        slice_starts[model] = vertex_count;
        if (textures[model])
            vertex_count = add_model_vertices(&frame, model, shown_block_count, vertex_count);
    }
    slice_starts[PROCEDURAL_TREE_MODEL_COUNT] = vertex_count;

    // The cards are drawn without soft edges, with trilinear texture filtering.
    GrassDrawStyle style = {
        .scene = &frame.scene,
        .fog_color = frame.scene.is_fog_color_known ? &frame.scene.fog_color : NULL,
        .is_soft_edged = false,
        .edge_softness = 0,
        .is_trilinear = true,
        .mip_bias = 0,
    };
    for (int model = 0; model < PROCEDURAL_TREE_MODEL_COUNT; model++) {
        GrassVertexSlice slice = {
            .vertices = &frame_vertices[slice_starts[model]],
            .vertex_count = slice_starts[model + 1] - slice_starts[model],
        };
        if (slice.vertex_count > 0)
            grass_draw_vertices(device, textures[model], &style, &slice, 1);
    }
}
