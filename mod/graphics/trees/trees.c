// Detailed trees: `trees_draw` draws trees built by tree_shape.c in place of the game's tree
// props `Nature_Treeflock_2` to `Nature_Treeflock_7`, while the `detailed_trees` setting is on.
// The lit model hook (grass.c) calls it right before the game draws the static models, and
// `trees_draw` takes the tree models that it draws out of the static model list of the frame.
//
// Each tree type has `VARIANT_COUNT` shapes, built once from the sizes of its game model. A hash
// of the tree position picks the shape, the size, the sway phase and a small change of shade and
// hue; each tree then keeps its look from frame to frame. Map patches of hue and shade, like
// those of the grass tufts, shift the tree colors further, and the `tree_leaf_grass_color`
// setting blends the leaf color toward the grass color under the tree. The placed tree takes the
// turn, scale and position of the model transform, at a smaller size. The vertex colors come from
// the ambient and sun colors of the map, by how far each normal faces the sun, through the color
// table of the terrain draw. The trees also take the fog of war light of the static props and
// the distance fog at their center. The leaf card tips lean and sway in the grass wind
// direction, and the grass wind gusts bend the whole tree and strengthen the leaf lean and sway.
// The dropship downwash bends the whole tree away from the dropship.
// The bark and the leaves are drawn in two passes, with the game textures
// `Nature_TreeTrunk_1` and `Nature_TreeLeafs_1`.
//
// Addresses are code and data addresses in gc.exe, and the other hexadecimal numbers are byte
// offsets in game objects. The formats are in docs/game/drawing.md, sections "Model instances"
// and "Scene draw".

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "graphics.h"
#include "game_textures.h"
#include "fast_math.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "tree_shape.h"
#include "scene_view.h"
#include "grass_draw.h"
#include "grass_ground.h"
#include "grass_random.h"
#include "grass_wind.h"
#include "fog_of_war.h"

// The settings object (`[0x6a8094]`) holds the static model list of the frame at `+0x8f8`, with
// its count at `+0x8f0`; the terrain draw fills it from the static model quadtree. The world
// color table at `+0x5c0` is the one that the terrain draw uses.

// The model constructor (0x443f20) keeps the root node of the model file at model `+0x10`, and
// the model loader (0x42e1e0) finds a loaded node by its name text, a C string at node `+0x8c`.
#define MODEL_NODE 0x10
#define NODE_NAME 0x8c
// STALE: `MODEL_POSITION` moved to gc_drawing.h
// The model transform at model `+0x3c` holds the 3 rows of its turn matrix at transform `+4`,
// `+0x14` and `+0x24`, 4 floats apart, and the position at transform `+0x34` (setter 0x43e450).
// The offsets below add up the two.
#define MODEL_TRANSFORM_ROWS 0x40
#define TRANSFORM_ROW_FLOATS 4
#define AXIS_COUNT 3
#define COLOR_CHANNEL_COUNT 3

#define BARK_TEXTURE_PATH "textures/Nature_TreeTrunk_1.tga"
#define LEAF_TEXTURE_PATH "textures/Nature_TreeLeafs_1.tga"
// Mean red, green, and blue levels of the `Nature_TreeLeafs_1` pixels that pass the alpha test
// (reference 0x60): (49, 56, 13) out of 255, measured on the extracted texture.
static const float LEAF_TEXTURE_LEVELS[] = {0.194f, 0.218f, 0.051f};
// `blend_leaf_grass_color` compares the grass with the leaf color at the middle light step, a sun
// share of about 0.5. TODO: confirm that the leaf cards face the sun halfway on average.
#define MEAN_LIGHT_STEP ((LIGHT_STEP_COUNT - 1) / 2)
#define VARIANT_COUNT 4        // tree shapes per tree type
// The frame vertex buffers hold `FRAME_BARK_QUADS` bark quads and `FRAME_LEAF_QUADS` leaf quads,
// enough for about 220 of the largest mangroves, with up to 800 bark and 320 leaf quads each. The
// game draws the tree models that no longer fit.
#define FRAME_BARK_QUADS 180000
#define FRAME_LEAF_QUADS 80000
#define MAX_FRAME_BARK_VERTICES (FRAME_BARK_QUADS * TREE_QUAD_VERTICES)
#define MAX_FRAME_LEAF_VERTICES (FRAME_LEAF_QUADS * TREE_QUAD_VERTICES)

// `make_tree_light` computes the vertex color levels once per frame, for `LIGHT_STEP_COUNT` sun
// shares from 0 to 1, and each vertex takes the nearest step.
#define LIGHT_STEP_COUNT 64
// The sun share rises from 0 at the facing `-LIGHT_WRAP` to 1 at the facing 1, where the facing
// is the dot product of the normal and the sun direction. Without the wrap, the faces turned
// slightly away from the sun would get the ambient color alone.
#define LIGHT_WRAP 0.3f
// Both texture passes use `grass_draw_vertices`. It multiplies the texture by twice the vertex
// color (`D3DTOP_MODULATE2X`), and the vertex color is halved to cancel the doubling.
#define MODULATE_2X_SCALE 0.5f
#define TREE_BRIGHTNESS 1.4f        // factor on the lit color level of the trees
#define SHADE_VARIETY 0.08f         // largest change of the tree shade, up or down
#define GREEN_VARIETY 0.06f         // largest shift toward or away from green
// Hash cells per meter of the tree position. Trees in the same cell would share their look.
#define POSITION_HASH_SCALE 8.0f
// Distinct salts keep the shape and the tint of a tree independent.
#define VARIANT_SALT 0x7ee5u
#define TINT_SALT 0x51a7u
// Larger than `VARIANT_COUNT`; each tree type and variant then gets its own template seed.
#define TEMPLATE_SEED_FACTOR 31
// The trees are drawn at `TREE_SIZE_SCALE` times the game model size, and each tree takes a
// random change of up to `TREE_SIZE_VARIETY` of that size, up or down.
#define TREE_SIZE_SCALE 0.9f
#define TREE_SIZE_VARIETY 0.1f
#define SIZE_SALT 0x3d29u
// The map patches use the patch sizes and color shifts of the grass tufts (grass_tuft.c,
// `vary_ground_color`). Their salts differ from the grass salts; the tree patches then do not
// line up with the grass patches.
#define HUE_PATCH_METERS 28.0f
#define SHADE_PATCH_METERS 9.0f
#define RED_HUE_VARIETY 0.14f
#define GREEN_HUE_VARIETY 0.035f
#define BLUE_HUE_VARIETY (-0.115f)
#define PATCH_SHADE_VARIETY 0.12f
#define HUE_SALT 0x7a3du
#define SHADE_SALT 0x2b91u
// At a `tree_wind` of 100 %, a leaf card tip moves downwind by `LEAF_STEADY_LEAN` of its card
// length, plus a sway of up to `LEAF_SWAY_LEAN` either way at `LEAF_SWAY_HERTZ`. A gust of full
// strength adds `LEAF_GUST_LEAN` to the steady lean and doubles the sway. It also moves the tree
// top downwind by `TREE_GUST_BEND` of the tree height. These values are first guesses.
#define LEAF_STEADY_LEAN 0.04f
#define LEAF_SWAY_LEAN 0.08f
#define LEAF_SWAY_HERTZ 0.25f
#define LEAF_GUST_LEAN 0.1f
#define TREE_GUST_BEND 0.04f
// At a dropship downwash push of 1, the tree top moves away from the dropship by
// `TREE_DOWNWASH_BEND` of the tree height, 2.5 times `TREE_GUST_BEND`. The `tree_wind` setting
// leaves this move alone. The value is a first guess. TODO: confirm the look.
// STALE: now 0.4, 10 times `TREE_GUST_BEND`
#define TREE_DOWNWASH_BEND 0.4f
#define SWAY_SALT 0x6c07u
#define PERCENT 100.0f

typedef struct {
    const char *model_name;        // end of the root node name, in lowercase
    TreeSize size;
} TreeType;

// The sizes were measured offline from the trunk and leaf surfaces of each model file
// (`PACKMOD/ENTMODELS/<name>.MOD` in graphics.sdf), in model units. The file format is in
// docs/game/drawing.md, "Model files". The trunk meshes of `_2` to `_4` end at the foot in a
// square pyramid of stilt roots: `stilt_root_top` is the height where the pyramid meets the
// trunk, and `stilt_root_spread` the flat reach of its 4 foot corners. TODO: confirm whether the
// reach is measured from the trunk axis.
static const TreeType TREE_TYPES[] = {
    {
        .model_name = "nature_treeflock_2",
        .size =
            {
                .trunk_bottom = -9.8f,
                .crown_bottom = 10.8f,
                .crown_top = 65.8f,
                .crown_radius = 49.2f,
                .crown_x = 4.9f,
                .crown_y = -0.1f,
                .stilt_root_top = 16.4f,
                .stilt_root_spread = 19.6f,
            },
    },
    {
        .model_name = "nature_treeflock_3",
        .size =
            {
                .trunk_bottom = -9.6f,
                .crown_bottom = 12.6f,
                .crown_top = 71.3f,
                .crown_radius = 73.7f,
                .crown_x = 6.5f,
                .crown_y = 0.2f,
                .stilt_root_top = 13.8f,
                .stilt_root_spread = 17.2f,
            },
    },
    {
        .model_name = "nature_treeflock_4",
        .size =
            {
                .trunk_bottom = -9.6f,
                .crown_bottom = 12.7f,
                .crown_top = 78.7f,
                .crown_radius = 71.6f,
                .crown_x = 6.1f,
                .crown_y = 0.6f,
                .stilt_root_top = 13.8f,
                .stilt_root_spread = 17.3f,
            },
    },
    {
        .model_name = "nature_treeflock_5",
        .size =
            {
                .trunk_bottom = -9.0f,
                .crown_bottom = 6.2f,
                .crown_top = 59.1f,
                .crown_radius = 21.6f,
                .crown_x = 7.7f,
                .crown_y = -0.7f,
            },
    },
    {
        .model_name = "nature_treeflock_6",
        .size =
            {
                .trunk_bottom = -9.1f,
                .crown_bottom = 3.2f,
                .crown_top = 61.5f,
                .crown_radius = 33.2f,
                .crown_x = 0.7f,
                .crown_y = -3.6f,
            },
    },
    {
        .model_name = "nature_treeflock_7",
        .size =
            {
                .trunk_bottom = -8.4f,
                .crown_bottom = 15.4f,
                .crown_top = 63.5f,
                .crown_radius = 62.0f,
                .crown_x = 0.4f,
                .crown_y = -1.0f,
            },
    },
};
#define TREE_TYPE_COUNT ((int)(sizeof TREE_TYPES / sizeof TREE_TYPES[0]))

// A direction or axis vector in world axes, in the game's order: map x, height, map y.
typedef struct {
    float x;
    float height;
    float y;
} WorldDirection;

// Tree light of the frame. `levels[step]` holds the red, green and blue vertex color levels for
// the sun share `step / (LIGHT_STEP_COUNT - 1)`, already halved for the doubling of the draw.
// `blend_leaf_grass_color` reads the other fields to match the leaf color to the grass.
typedef struct {
    float levels[LIGHT_STEP_COUNT][COLOR_CHANNEL_COUNT];
    WorldDirection sun_direction;        // unit vector in world axes, toward the sun in the sky
    const GroundTables *ground;          // ground of the loaded map; NULL without one
    float grass_color_share;             // `tree_leaf_grass_color` share, from 0 to 1
    float grass_match_factor;            // bump texture level times the `grass_brightness` share
} TreeLight;

// Placement of one tree model in the frame.
typedef struct {
    // `scale_tree_placement` multiplies the rows and their lengths by the mod size factor.
    WorldDirection rows[AXIS_COUNT];        // turn matrix rows: the model axes in world axes
    float row_lengths[AXIS_COUNT];          // model scale along each model axis
    WorldPoint position;
    ModelPoint model_sun;                                 // sun direction in model axes
    float bark_color_factors[COLOR_CHANNEL_COUNT];        // the fog of war light alone
    float leaf_color_factors[COLOR_CHANNEL_COUNT];        // tint times the fog of war light
    D3DCOLOR specular;              // distance fog, from the game's fog table
    float sway_scale;               // world length of one model unit, for the leaf sway
    float sway_phase;               // tree sway phase in turns, from 0 to 1
    float leaf_steady_lean;         // steady leaf tip lean, in card lengths, with the gust
    float leaf_sway_lean;           // largest leaf tip sway either way, in card lengths
    float bend_base_height;         // model height where the gust bend starts
    float bend_inverse_span;        // 1 / the template height span, in model units
    float bend_length;              // flat world move of the template top in the gust
    float downwash_bend_x;          // map x move of the template top in the dropship downwash
    float downwash_bend_y;          // map y move of the same top
} TreePlacement;

// Tree wind of the frame.
typedef struct {
    GrassWind grass_wind;        // wind direction and gusts; its lean factor is unused
    float strength;              // lean factor from `tree_wind`, 1 at 100 %
    float sway_offset;           // sway phase in turns, from 0 to 1
} TreeWind;

// Tree templates, indexed [type_index][variant_index].
static TreeTemplate templates[TREE_TYPE_COUNT][VARIANT_COUNT];
static bool are_templates_built;
// Placed vertices of all trees of the frame, one quad after another.
static GrassVertex bark_vertices[MAX_FRAME_BARK_VERTICES];
static GrassVertex leaf_vertices[MAX_FRAME_LEAF_VERTICES];
static int bark_vertex_count;
static int leaf_vertex_count;
// The log line in the first frame with trees shows the sun direction of each map. The sign of
// that direction is not known (`make_tree_light`).
static bool is_map_log_pending = true;


// `ends_with_ignoring_case` tells whether `text` ends with `ending`, ignoring the case of `text`.
// `ending` must be in lowercase.
static bool ends_with_ignoring_case(const char *text, const char *ending) {
    size_t text_length = strlen(text);
    size_t ending_length = strlen(ending);
    if (text_length < ending_length)
        return false;
    const char *text_ending = &text[text_length - ending_length];
    for (size_t char_index = 0; char_index < ending_length; char_index++) {
        if (tolower((unsigned char)text_ending[char_index]) != ending[char_index])
            return false;
    }
    return true;
}


// `find_tree_type` returns the `TREE_TYPES` index of `model`, found by the end of its root node
// name, or -1 for the other models. TODO: confirm what the name text holds before the model name.
static int find_tree_type(const void *model) {
    const void *node = gc_read_pointer(model, MODEL_NODE);
    if (!node)
        return -1;
    const char *name = gc_read_pointer(node, NODE_NAME);
    if (!name)
        return -1;
    for (int type_index = 0; type_index < TREE_TYPE_COUNT; type_index++) {
        if (ends_with_ignoring_case(name, TREE_TYPES[type_index].model_name))
            return type_index;
    }
    return -1;
}


// `prepare_tree_templates` builds the tree shapes of all tree types and variants at the first
// call, and logs their count and the quad counts of the first shape.
static void prepare_tree_templates(void) {
    if (are_templates_built)
        return;
    for (int type_index = 0; type_index < TREE_TYPE_COUNT; type_index++) {
        for (int variant_index = 0; variant_index < VARIANT_COUNT; variant_index++) {
            uint32_t seed = (uint32_t)(type_index * TEMPLATE_SEED_FACTOR + variant_index);
            trees_build_tree_template(&TREE_TYPES[type_index].size, seed,
                                      &templates[type_index][variant_index]);
        }
    }
    are_templates_built = true;
    const TreeTemplate *first = &templates[0][0];
    mod_write_log("trees: %d tree shapes built, the first with %d bark and %d leaf quads",
                  TREE_TYPE_COUNT * VARIANT_COUNT, first->bark_vertex_count / TREE_QUAD_VERTICES,
                  first->leaf_vertex_count / TREE_QUAD_VERTICES);
}


// `make_tree_light` fills `light` with the vertex color levels of each light step and the sun
// direction of the map. Without a client session, the trees take a white ambient color alone.
static void make_tree_light(const SceneView *scene, TreeLight *light) {
    float ambient[COLOR_CHANNEL_COUNT] = {1, 1, 1};
    float sun[COLOR_CHANNEL_COUNT] = {0, 0, 0};
    grass_read_environment_light(ambient, sun);

    // Each light step adds its share of the sun color to the ambient color. The color table of
    // `scene`, the one of the terrain draw, then converts the sum to a drawn level.
    for (int step = 0; step < LIGHT_STEP_COUNT; step++) {
        float sun_share = (float)step / (LIGHT_STEP_COUNT - 1);
        for (int channel = 0; channel < COLOR_CHANNEL_COUNT; channel++) {
            float level = ambient[channel] + sun[channel] * sun_share;
            float screen_level = scene_view_convert_color_level(scene, level);
            light->levels[step][channel] = screen_level * MODULATE_2X_SCALE * TREE_BRIGHTNESS;
        }
    }

    // The environment load (0x4b8ed0) stores the sun vector at environment `+0x18`, and its sign
    // is not known (TODO: confirm). The vector is turned to its side with the positive height,
    // up toward the sky. Without a session, or with a zero vector, the sun stands straight above.
    float direction[AXIS_COUNT] = {0, 1, 0};
    grass_read_environment_sun_direction(direction);
    float sign = direction[1] < 0 ? -1.0f : 1.0f;        // turns the vector up toward the sky
    float length = sqrtf(direction[0] * direction[0] + direction[1] * direction[1] +
                         direction[2] * direction[2]);
    light->sun_direction = (WorldDirection){
        .height = 1,
    };
    if (length > 0) {
        light->sun_direction = (WorldDirection){
            .x = sign * direction[0] / length,
            .height = sign * direction[1] / length,
            .y = sign * direction[2] / length,
        };
    }
}


// `make_tree_wind` fills `wind` with the grass wind direction and gusts, the lean factor of the
// `tree_wind` setting in `config`, and the sway phase of this frame, from the game clock.
static void make_tree_wind(const ModConfig *config, TreeWind *wind) {
    // Only the direction and the gusts of the grass wind are used; the lean factor passed to
    // `grass_read_wind` plays no part.
    GrassWind grass_wind;
    grass_read_wind(&grass_wind, 0);
    double sway_turns = gc_get_game_clock() * LEAF_SWAY_HERTZ;
    *wind = (TreeWind){
        .grass_wind = grass_wind,
        .strength = (float)config->tree_wind_percent / PERCENT,
        // The turn count is wrapped in double. In float, it would step visibly after some hours
        // of play.
        .sway_offset = (float)(sway_turns - floor(sway_turns)),
    };
}


// `find_row_length` returns the length of a turn matrix row: the model scale along its axis.
static float find_row_length(WorldDirection row) {
    return sqrtf(row.x * row.x + row.height * row.height + row.y * row.y);
}


// `find_tree_fog` returns the game's fog table entry for the clip depth `w` of `center`; depths
// past the end of the table take its last entry. The whole tree takes this fog.
static D3DCOLOR find_tree_fog(const SceneView *scene, WorldPoint center) {
    ClipPoint clip = scene_view_find_clip_point(scene->world_to_clip, center);
    return scene_view_find_depth_fog(scene, clip.w);
}


// `read_tree_placement` reads the turn matrix and position of `model` into `placement`, with the
// row lengths and the sun direction of `light` in model axes.
static void read_tree_placement(const void *model, const TreeLight *light,
                                TreePlacement *placement) {
    const float *row_values = gc_get_field_address(model, MODEL_TRANSFORM_ROWS);
    for (int row_index = 0; row_index < AXIS_COUNT; row_index++) {
        const float *row = &row_values[row_index * TRANSFORM_ROW_FLOATS];
        placement->rows[row_index] = (WorldDirection){
            .x = row[0],
            .height = row[1],
            .y = row[2],
        };
    }
    const float *position = gc_get_field_address(model, MODEL_POSITION);
    placement->position = (WorldPoint){
        .x = position[0],
        .height = position[1],
        .y = position[2],
    };

    // Each row divided by its length is a unit model axis in world axes, also on a scaled model.
    // Its dot product with the sun direction gives one component of the sun in model axes.
    const WorldDirection *sun = &light->sun_direction;
    float sun_components[AXIS_COUNT];
    for (int row_index = 0; row_index < AXIS_COUNT; row_index++) {
        WorldDirection row = placement->rows[row_index];
        float length = find_row_length(row);
        placement->row_lengths[row_index] = length;
        float dot = row.x * sun->x + row.height * sun->height + row.y * sun->y;
        sun_components[row_index] = length > 0 ? dot / length : 0;
    }
    placement->model_sun = (ModelPoint){
        .x = sun_components[0],
        .height = sun_components[1],
        .y = sun_components[2],
    };
}


// `hash_tree_position` returns the hash of the hash cell at `position`, for `salt`.
static uint32_t hash_tree_position(WorldPoint position, uint32_t salt) {
    int32_t cell_x = (int32_t)lrintf(position.x * POSITION_HASH_SCALE);
    int32_t cell_y = (int32_t)lrintf(position.y * POSITION_HASH_SCALE);
    return hash_cell(cell_x, cell_y, salt);
}


// `start_tree_random` returns the first xorshift state of the random numbers of the tree at
// `position`, for `salt`.
static uint32_t start_tree_random(WorldPoint position, uint32_t salt) {
    // A zero xorshift state would stay zero; the set low bit prevents it.
    return hash_tree_position(position, salt) | 1;
}


// `find_tree_tint` writes to `tints` the red, green and blue factors of the tree at `position`:
// a random shade, a random shift of green against red and blue, and the map patch colors.
static void find_tree_tint(WorldPoint position, float *tints) {
    uint32_t random_state = start_tree_random(position, TINT_SALT);
    float shade = 1 + SHADE_VARIETY * grass_next_signed_random(&random_state);
    float green = GREEN_VARIETY * grass_next_signed_random(&random_state);

    // The map patches add a hue shift and a shade, as on the grass tufts. Both noises have a mean
    // of 0.5, and the factors built from them a mean of 1.
    float hue_level = grass_find_patch_noise(position.x / HUE_PATCH_METERS,
                                             position.y / HUE_PATCH_METERS, HUE_SALT);
    float shade_level = grass_find_patch_noise(position.x / SHADE_PATCH_METERS,
                                               position.y / SHADE_PATCH_METERS, SHADE_SALT);
    float hue = 2 * hue_level - 1;
    float patch_shade = 1 + PATCH_SHADE_VARIETY * (2 * shade_level - 1);
    float tree_shade = shade * patch_shade;
    tints[0] = tree_shade * (1 - green) * (1 + RED_HUE_VARIETY * hue);
    tints[1] = tree_shade * (1 + green) * (1 + GREEN_HUE_VARIETY * hue);
    tints[2] = tree_shade * (1 - green) * (1 + BLUE_HUE_VARIETY * hue);
}


// `blend_leaf_grass_color` blends the leaf factors in `tints` toward the factors that would give
// the leaves the grass tuft color at `position`, by the `tree_leaf_grass_color` share. It leaves
// `tints` unchanged at a share of 0, without ground tables, and outside the tile grid.
static void blend_leaf_grass_color(const SceneView *scene, const TreeLight *light,
                                   WorldPoint position, float *tints) {
    if (!light->ground || light->grass_color_share <= 0)
        return;
    const GroundSample *sample = grass_find_ground_sample(light->ground, position.x, position.y);
    if (!sample)
        return;
    // Unlike the tuft color (grass.c, `FLASH_LIGHT_SHARE`), the match leaves out the added light
    // of weapon fire and explosions. TODO: confirm the reason.
    float ground_light[COLOR_CHANNEL_COUNT];
    grass_find_ground_light(light->ground, position.x, position.y, 0, ground_light);

    // The grass tufts show the ground color lit like the terrain, times the bump texture level and
    // the `grass_brightness` share (grass_tuft.c, `make_tint_level`). The leaves show their mean
    // texture level times twice the vertex level of the middle light step.
    const float ground_levels[COLOR_CHANNEL_COUNT] = {sample->red, sample->green, sample->blue};
    const float *mean_levels = light->levels[MEAN_LIGHT_STEP];
    float share = light->grass_color_share;
    for (int channel = 0; channel < COLOR_CHANNEL_COUNT; channel++) {
        float lit_level =
            (float)scene_view_convert_color_level(scene, ground_light[channel]) / MAX_COLOR_LEVEL;
        // The light levels of the leaves, and thus `leaf_level`, include `TREE_BRIGHTNESS`. The
        // grass level takes the same factor; without it, the grass color share would cancel the
        // tree brightness gain.
        float grass_level =
            ground_levels[channel] * lit_level * light->grass_match_factor * TREE_BRIGHTNESS;
        float vertex_level = mean_levels[channel] / MAX_COLOR_LEVEL / MODULATE_2X_SCALE;
        float leaf_level = LEAF_TEXTURE_LEVELS[channel] * vertex_level;
        if (leaf_level > 0)
            tints[channel] *= 1 - share + share * grass_level / leaf_level;
    }
}


// `find_tree_size_factor` returns the mod size factor of the tree at `position`, from
// `TREE_SIZE_SCALE` and a random change of up to `TREE_SIZE_VARIETY` of it.
static float find_tree_size_factor(WorldPoint position) {
    uint32_t random_state = start_tree_random(position, SIZE_SALT);
    float size_random = grass_next_signed_random(&random_state);
    return TREE_SIZE_SCALE * (1 + TREE_SIZE_VARIETY * size_random);
}


// `find_tree_sway_phase` returns the random sway phase of the tree at `position`, in turns. With
// a shared phase, all trees would sway in step.
static float find_tree_sway_phase(WorldPoint position) {
    uint32_t random_state = start_tree_random(position, SWAY_SALT);
    return grass_next_random(&random_state);
}


// `scale_tree_placement` multiplies the turn matrix rows of `placement` and their lengths by
// `size_factor`, the mod size factor on top of the model scale.
static void scale_tree_placement(TreePlacement *placement, float size_factor) {
    for (int row_index = 0; row_index < AXIS_COUNT; row_index++) {
        WorldDirection *row = &placement->rows[row_index];
        row->x *= size_factor;
        row->height *= size_factor;
        row->y *= size_factor;
        placement->row_lengths[row_index] *= size_factor;
    }
}


// `find_tree_variant` picks one of the `VARIANT_COUNT` shapes for the tree at `position`.
static int find_tree_variant(WorldPoint position) {
    return (int)(hash_tree_position(position, VARIANT_SALT) % VARIANT_COUNT);
}


// `is_tree_visible` tests a box around the placed tree against the view of `scene`. The box
// assumes an upright tree: the angle setter (0x43e050) turns the model about the vertical axis.
static bool is_tree_visible(const SceneView *scene, const TreeTemplate *tree,
                            const TreePlacement *placement) {
    const float *row_lengths = placement->row_lengths;
    float flat_scale = fmaxf(row_lengths[0], row_lengths[2]);
    float height_scale = row_lengths[1];
    float flat_radius = tree->flat_radius * flat_scale;
    WorldPoint position = placement->position;
    WorldPoint low_corner = {
        .x = position.x - flat_radius,
        .height = position.height + tree->lowest_height * height_scale,
        .y = position.y - flat_radius,
    };
    WorldPoint high_corner = {
        .x = position.x + flat_radius,
        .height = position.height + tree->highest_height * height_scale,
        .y = position.y + flat_radius,
    };
    return scene_view_is_box_visible(scene, low_corner, high_corner);
}


// `make_color_byte` rounds a color level to a byte, limited to the range from 0 to 255.
static uint8_t make_color_byte(float level) {
    if (level <= 0)
        return 0;
    return level >= MAX_COLOR_LEVEL ? (uint8_t)MAX_COLOR_LEVEL : (uint8_t)lrintf(level);
}


// `find_tree_gust` returns the grass wind gust strength at the tree `position`, from 0 to 1.
static float find_tree_gust(const TreeWind *wind, WorldPoint position) {
    // `grass_pick_block_gusts` takes the tree position as a block of side 0, and picks the blobs
    // of the 3 x 3 gust cells around it.
    BlockGusts gusts;
    grass_pick_block_gusts(&wind->grass_wind, &gusts, position.x, position.y, 0);
    return grass_find_gust(&wind->grass_wind, &gusts, position.x, position.y);
}


// `set_tree_wind_move` stores in `placement` the leaf lean factors, the gust bend, and the
// downwash bend of `tree`, from the gust and the downwash at the tree position. Both bends are
// measured from the template bottom, as flat moves of the template top.
static void set_tree_wind_move(const TreeWind *wind, const TreeTemplate *tree,
                               TreePlacement *placement) {
    float gust = find_tree_gust(wind, placement->position);
    float height_span = tree->highest_height - tree->lowest_height;
    float bend_lean = wind->strength * TREE_GUST_BEND * gust;
    placement->leaf_steady_lean = wind->strength * (LEAF_STEADY_LEAN + LEAF_GUST_LEAN * gust);
    placement->leaf_sway_lean = wind->strength * LEAF_SWAY_LEAN * (1 + gust);
    placement->bend_base_height = tree->lowest_height;
    placement->bend_inverse_span = 1 / height_span;
    placement->bend_length = bend_lean * height_span * placement->row_lengths[1];

    // The `tree_wind` lean factor scales only the gust bend and the leaf moves. As in the grass,
    // only `dropship_downwash` scales the downwash bend.
    WorldPoint position = placement->position;
    DownwashPush push = grass_find_downwash(&wind->grass_wind, position.x, position.y);
    float downwash_length = TREE_DOWNWASH_BEND * height_span * placement->row_lengths[1];
    placement->downwash_bend_x = push.x * downwash_length;
    placement->downwash_bend_y = push.y * downwash_length;
}


// `place_tree_vertices` writes the `vertex_count` template vertices of `source` to `target`, as
// world-space vertices of the tree at `placement`, lit by `light`, colored by `color_factors`,
// and bent by `wind`. The quads keep the template vertex order, and that order is the tuft order
// of `grass_draw_vertices`.
static void place_tree_vertices(const TreeVertex *source, int vertex_count,
                                const TreePlacement *placement, const float *color_factors,
                                const TreeLight *light, const TreeWind *wind,
                                GrassVertex *target) {
    const WorldDirection *rows = placement->rows;
    const ModelPoint sun = placement->model_sun;
    float tree_sway_turns = wind->sway_offset + placement->sway_phase;
    float wind_x = wind->grass_wind.wind_x;
    float wind_y = wind->grass_wind.wind_y;
    for (int vertex_index = 0; vertex_index < vertex_count; vertex_index++) {
        const TreeVertex *vertex = &source[vertex_index];
        ModelPoint point = vertex->position;
        GrassVertex *placed = &target[vertex_index];

        // The model point is moved to world axes through the scaled rows and the position.
        placed->x = placement->position.x + point.x * rows[0].x + point.height * rows[1].x +
                    point.y * rows[2].x;
        placed->height = placement->position.height + point.x * rows[0].height +
                         point.height * rows[1].height + point.y * rows[2].height;
        placed->y = placement->position.y + point.x * rows[0].y + point.height * rows[1].y +
                    point.y * rows[2].y;

        // The whole tree bends flat along the wind, and away from the dropships in the downwash.
        // The bend move grows with the square of the height share above the template bottom, and
        // a branch and the card bases on it move alike; they then stay together.
        // Leaf card tips also lean and sway, by a share of their card length. The base corners
        // and the bark have a zero sway length and take the bend alone.
        float bend_share =
            (point.height - placement->bend_base_height) * placement->bend_inverse_span;
        float bend_share_squared = bend_share * bend_share;
        float flat_move = placement->bend_length * bend_share_squared;
        if (vertex->sway_length > 0) {
            float sway = sine_turns(tree_sway_turns + vertex->sway_phase);
            float lean = placement->leaf_steady_lean + placement->leaf_sway_lean * sway;
            flat_move += lean * vertex->sway_length * placement->sway_scale;
        }
        placed->x += wind_x * flat_move + placement->downwash_bend_x * bend_share_squared;
        placed->y += wind_y * flat_move + placement->downwash_bend_y * bend_share_squared;

        // The light step follows how far the normal faces the sun, and `color_factors` and the
        // vertex shade scale its levels.
        ModelPoint normal = vertex->normal;
        float facing = normal.x * sun.x + normal.height * sun.height + normal.y * sun.y;
        float sun_share = grass_clamp_unit((facing + LIGHT_WRAP) / (1 + LIGHT_WRAP));
        int step = (int)(sun_share * (LIGHT_STEP_COUNT - 1) + 0.5f);
        const float *levels = light->levels[step];
        uint8_t red = make_color_byte(levels[0] * color_factors[0] * vertex->shade);
        uint8_t green = make_color_byte(levels[1] * color_factors[1] * vertex->shade);
        uint8_t blue = make_color_byte(levels[2] * color_factors[2] * vertex->shade);
        placed->diffuse = RGBA_MAKE(red, green, blue, 0xff);
        placed->specular = placement->specular;
        placed->u = vertex->u;
        placed->v = vertex->v;
    }
}


// `add_tree_vertices` adds the placed vertices of the tree `model`, of the tree type
// `type_index`, to the frame vertices. It returns true when the tree is added or out of view,
// and false when the frame vertices are full; the game then draws its model.
static bool add_tree_vertices(const void *model, int type_index, const SceneView *scene,
                              const TreeLight *light, const TreeWind *wind) {
    TreePlacement placement;
    read_tree_placement(model, light, &placement);
    // The sway scale takes the model scale along the model `x` axis alone. TODO: confirm that the
    // game models are scaled the same along their flat axes.
    scale_tree_placement(&placement, find_tree_size_factor(placement.position));
    placement.sway_scale = placement.row_lengths[0];
    placement.sway_phase = find_tree_sway_phase(placement.position);
    int variant_index = find_tree_variant(placement.position);
    const TreeTemplate *tree = &templates[type_index][variant_index];
    if (!is_tree_visible(scene, tree, &placement))
        return true;
    bool is_bark_full = bark_vertex_count + tree->bark_vertex_count > MAX_FRAME_BARK_VERTICES;
    bool is_leaf_full = leaf_vertex_count + tree->leaf_vertex_count > MAX_FRAME_LEAF_VERTICES;
    if (is_bark_full || is_leaf_full)
        return false;
    set_tree_wind_move(wind, tree, &placement);

    // The tree takes the fog of war light of the static props at its position (fog_of_war.c),
    // and the distance fog at the middle height of its shape.
    float tints[COLOR_CHANNEL_COUNT];
    find_tree_tint(placement.position, tints);
    blend_leaf_grass_color(scene, light, placement.position, tints);
    float fog_of_war_light =
        fog_find_static_model_light_share(placement.position.x, placement.position.y);
    // The tree tint colors the leaf cards alone, and all trunks keep the same bark color.
    for (int channel = 0; channel < COLOR_CHANNEL_COUNT; channel++) {
        placement.bark_color_factors[channel] = fog_of_war_light;
        placement.leaf_color_factors[channel] = tints[channel] * fog_of_war_light;
    }
    WorldPoint center = placement.position;
    float middle_height = (tree->lowest_height + tree->highest_height) / 2;
    center.height += middle_height * placement.row_lengths[1];
    placement.specular = find_tree_fog(scene, center);

    place_tree_vertices(tree->bark_vertices, tree->bark_vertex_count, &placement,
                        placement.bark_color_factors, light, wind,
                        &bark_vertices[bark_vertex_count]);
    bark_vertex_count += tree->bark_vertex_count;
    place_tree_vertices(tree->leaf_vertices, tree->leaf_vertex_count, &placement,
                        placement.leaf_color_factors, light, wind,
                        &leaf_vertices[leaf_vertex_count]);
    leaf_vertex_count += tree->leaf_vertex_count;
    return true;
}


// `take_tree_models` adds the vertices of the tree models in the static model list of the frame,
// then removes those models from the list and keeps the order of the others. It returns the
// count of removed models. The terrain draw fills the list again in the next frame.
static int take_tree_models(void *settings, const SceneView *scene, const TreeLight *light,
                            const TreeWind *wind) {
    int model_count = gc_read_int(settings, SETTINGS_STATIC_MODEL_COUNT);
    void **models = (void **)gc_read_pointer(settings, SETTINGS_STATIC_MODELS);
    if (!models)
        return 0;
    int kept_count = 0;
    int taken_count = 0;
    for (int model_index = 0; model_index < model_count; model_index++) {
        void *model = models[model_index];
        int type_index = find_tree_type(model);
        if (type_index >= 0 && add_tree_vertices(model, type_index, scene, light, wind)) {
            taken_count++;
            continue;
        }
        models[kept_count] = model;
        kept_count++;
    }
    gc_write_int(settings, SETTINGS_STATIC_MODEL_COUNT, kept_count);
    return taken_count;
}


// `trees_draw` draws the detailed trees in place of the tree models in the static model list,
// and takes those models out of the list, while the `detailed_trees` setting is on. It reads
// `config` at each frame; the Accept button of the options then applies the setting at once.
void trees_draw(const void *game_view, const ModConfig *config) {
    if (!config->is_detailed_trees_on)
        return;
    void *settings = gc_read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    IDirect3DDevice7 *device = scene_view_find_device();
    if (!settings || !device)
        return;

    // The textures are kept until the game deletes all textures, at a renderer reset such as a
    // mission load. `game_textures_get` then loads them again (game_textures.h).
    static KeptTexture kept_bark_texture;
    static KeptTexture kept_leaf_texture;
    void *bark_texture = game_textures_get(&kept_bark_texture, BARK_TEXTURE_PATH);
    void *leaf_texture = game_textures_get(&kept_leaf_texture, LEAF_TEXTURE_PATH);
    SceneView scene;
    if (!bark_texture || !leaf_texture || !scene_view_read(game_view, &scene))
        return;
    // During the lit model draw, the color table pointer can still point at the gray-mode table
    // (settings `+0x6c0`). The trees take the world table of the terrain draw instead, like the
    // grass (grass.c, `draw_grass`).
    scene.color_table = gc_get_field_address(settings, SETTINGS_WORLD_COLOR_TABLE);

    // The vertices of the frame are built while the tree models are taken out of the list.
    prepare_tree_templates();
    TreeLight light;
    make_tree_light(&scene, &light);
    // The leaf color match takes the factors of the grass tuft color (grass.c, `draw_grass`):
    // the bump texture level while bump mapping is on, and the `grass_brightness` share.
    GroundTables ground;
    bool has_ground = grass_read_ground_tables(&ground);
    if (has_ground)
        grass_prepare_ground_samples(&ground);
    light.ground = has_ground ? &ground : NULL;
    light.grass_color_share = (float)config->tree_leaf_grass_color_percent / PERCENT;
    float bump_level = has_ground && ground.is_bump_on ? grass_read_bump_texture_level() : 1;
    light.grass_match_factor = bump_level * (float)config->grass_brightness_percent / PERCENT;
    TreeWind wind;
    make_tree_wind(config, &wind);
    bark_vertex_count = 0;
    leaf_vertex_count = 0;
    int taken_count = take_tree_models(settings, &scene, &light, &wind);
    if (is_map_log_pending && taken_count > 0) {
        mod_write_log(
            "trees: %d tree models replaced in the first frame with trees, sun (%.2f, %.2f, %.2f)",
            taken_count, light.sun_direction.x, light.sun_direction.height, light.sun_direction.y);
        is_map_log_pending = false;
    }
    if (bark_vertex_count == 0 && leaf_vertex_count == 0)
        return;

    // `grass_draw_vertices` draws the bark, then the leaves, each in one pass with its texture.
    GrassDrawStyle style = {
        .scene = &scene,
        .fog_color = scene.is_fog_color_known ? &scene.fog_color : NULL,
        .is_soft_edged = false,
        .edge_softness = 0,
        .is_trilinear = true,
        .mip_bias = 0,
    };
    GrassVertexSlice bark_slice = {
        .vertices = bark_vertices,
        .vertex_count = bark_vertex_count,
    };
    GrassVertexSlice leaf_slice = {
        .vertices = leaf_vertices,
        .vertex_count = leaf_vertex_count,
    };
    grass_draw_vertices(device, bark_texture, &style, &bark_slice, 1);
    grass_draw_vertices(device, leaf_texture, &style, &leaf_slice, 1);
}


// `trees_note_map_loaded` makes `trees_draw` log the tree count and the sun direction again, in
// the first frame with trees after a map load.
void trees_note_map_loaded(void) {
    is_map_log_pending = true;
}
