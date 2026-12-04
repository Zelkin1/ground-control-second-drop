#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "game_object.h"
#include "sim.h"
#include "cloud_texture.h"
#include "sky_color.h"
#include "../scene_view.h"
#include "../grass/grass_draw.h"
#include "../grass/grass_ground.h"
#include "../../interface/ui/ui_scale.h"

// Clouds: the mod draws clouds high above the terrain, right after the game's sky model. Their
// density follows the cloud map that shades the terrain. While the `sky_cloud_detail` setting is
// on, the clouds are `sky_cloud_layer_count` stacked layers, each one coarse world-space grid with
// the cloud texture (cloud_texture.c), which adds small-scale noise detail to the cloud map
// cover. While the setting is off, or without the texture, they are one flat, soft layer with a
// screen-space vertex above each terrain vertex. One textured layer takes about 0.22 ms per
// frame, and the flat layer 2.3 to 3.8 ms.
//
// The game's sky draw (0x4477b0, thiscall with the sky model and the sky view, `ret 4`) has one
// caller: the terrain draw (0x43b7a0) calls it before it draws the terrain. The sky draw renders
// the sky model through renderer slot 28 (0x434000), without blending, depth writes, or fog, and
// with a depth test that always passes. Clouds drawn right after it without depth writes then
// lie behind everything that is drawn later. The hook replaces the first 8 bytes of the sky
// draw, the instructions `mov eax, [0x6a8094]; push esi; mov esi, ecx`.
#define DRAW_SKY_ADDRESS 0x4477b0
#define DRAW_SKY_STOLEN_BYTES 8
// The sky draw gets a copy of the camera raised by the sky height, which does not match the
// terrain. The terrain draw stores its first argument, a pointer to the main view, at this
// address before it calls the sky draw.
#define MAIN_VIEW_POINTER_ADDRESS 0x6ad5a4

// The terrain draw lights its vertices, 12.5 m apart, with the cloud level of their map cell
// (`find_cloud_level`). The flat layer has one vertex straight above each terrain vertex and
// takes the same level there, which places each cloud straight above its shadow rather than
// offset along the sun direction. The layer is cut into square blocks, each drawn with one
// call, and fades out toward the edge of its range around the eye. TODO: confirm the look
// values in this file.
#define CLOUD_CELL_METERS 12.5f
#define BLOCK_CELLS 16                        // cells along each block side
#define BLOCK_METERS (BLOCK_CELLS * CLOUD_CELL_METERS)
#define BLOCK_SIDE_VERTICES (BLOCK_CELLS + 1)
#define BLOCK_VERTICES (BLOCK_SIDE_VERTICES * BLOCK_SIDE_VERTICES)
#define CELL_CORNER_COUNT 4
#define CELL_INDICES 6                        // two triangles per cell
#define BLOCK_INDICES (BLOCK_CELLS * BLOCK_CELLS * CELL_INDICES)
#define CLOUD_RANGE_BLOCKS 12                 // layer range around the eye, in blocks
#define CLOUD_RANGE_METERS (CLOUD_RANGE_BLOCKS * BLOCK_METERS)
#define FADE_START_METERS 800.0f              // flat eye distance where the fade starts
// The blocks in range span at most `2 * CLOUD_RANGE_BLOCKS + 1` blocks along each map axis; one
// more is spare.
#define MAX_RANGE_BLOCKS (2 * CLOUD_RANGE_BLOCKS + 2)
#define MAX_BLOCKS (MAX_RANGE_BLOCKS * MAX_RANGE_BLOCKS)

// The layer is drawn with a depth test that always passes, and its depth values only have to
// stay inside the depth range. Points beyond the game's far plane would get a depth above 1,
// which `MAX_DEPTH` caps. A vertex closer than `MIN_CLIP_W` to the eye plane, or outside the
// view widened `GUARD_BAND_FACTOR` times around its center, drops each cell that it belongs
// to. Without near-plane clipping, cells straight overhead can leave holes at a steep upward
// pitch. TODO: confirm that the device's guard band covers this factor.
#define MIN_CLIP_W 1.0f
#define GUARD_BAND_FACTOR 4.0f
#define MAX_DEPTH 0.9999f

// The cloud cover of a cloud map entry runs from 0 at the brightest level of the map to 1 at
// its darkest. Cloud maps differ in level range (MISSION8 type maps: 113 to 254, median 218;
// W_MISSION13: 43 to 117), and one fixed scale for all maps would leave some maps clear and
// cover others. In both layers, the cloud alpha rises from 0 at `COVER_START` to
// `MAX_CLOUD_ALPHA` at `COVER_END` (cloud_texture.h); on the MISSION8 type maps, the median
// cover of 0.26 then stays almost clear.
#define MIN_LEVEL_SPAN 0.02f                  // smallest level range of a map with clouds
// `D3DCOLOR` holds the alpha, red, green, and blue bytes, from the highest byte down.
#define ALPHA_SHIFT 24
#define RED_SHIFT 16
#define GREEN_SHIFT 8
#define BYTE_MASK 0xff

// The cloud texture holds one cloud map, which repeats every 128 cells of 12.5 m (1600 m) along
// both map axes, and it scrolls along map x with the cloud offset. `draw_clouds` takes the
// offset modulo that period; the texture coordinates then stay small, and the texture does not
// jump where the offset wraps.
#define CLOUD_MAP_SIDE 128u                   // cloud map columns along map x
#define CLOUD_STEPS_PER_CELL 256u             // cloud offset steps per map cell
#define CLOUD_MAP_PERIOD_STEPS (CLOUD_MAP_SIDE * CLOUD_STEPS_PER_CELL)
#define CLOUD_MAP_METERS (CLOUD_MAP_SIDE * CLOUD_CELL_METERS)
// The texture holds the cloud shapes, and the device projects and clips the world-space grid of
// the textured layer. Its vertices then carry only the range fade, and the grid can be coarse:
// 49 cells of 100 m span the cloud range on both sides of the eye (2 x 2400 m), plus one cell
// for the grid alignment in `fill_grid_vertices`. The grid of each layer takes one draw call.
#define TEXTURED_CELL_METERS 100.0f
#define TEXTURED_GRID_CELLS 49
#define TEXTURED_GRID_SIDE_VERTICES (TEXTURED_GRID_CELLS + 1)
#define TEXTURED_GRID_VERTICES (TEXTURED_GRID_SIDE_VERTICES * TEXTURED_GRID_SIDE_VERTICES)
#define TEXTURED_GRID_INDICES (TEXTURED_GRID_CELLS * TEXTURED_GRID_CELLS * CELL_INDICES)
// `find_layer_shift` multiplies the layer index by `LAYER_SEED_FACTOR` into the random state of
// the layer shift. The odd factor (2^32 divided by the golden ratio) spreads the states of
// neighboring layers over the whole state range.
#define LAYER_SEED_FACTOR 0x9e3779b9u
#define FULL_TURN_RADIANS 6.28318531f
// Like the flat layer, the textured layer is drawn with a depth test that always passes, and it
// writes no depth. `set_constant_depth` gives each point a clip depth of `CONSTANT_DEPTH_SHARE`
// times its clip `w`, which keeps every point in front of the eye between the near and far
// planes. With the game's far plane, the device would clip the far clouds. `D3DMATRIX` holds 4
// rows of 4 floats; a row vector times the matrix gives the clip x, y, depth, and `w`, from the
// columns 0 to 3.
#define CONSTANT_DEPTH_SHARE 0.5f
#define MATRIX_SIDE 4
#define MATRIX_DEPTH_COLUMN 2
#define MATRIX_W_COLUMN 3

#define CLOUD_VERTEX_FORMAT (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)
#define TEXTURED_VERTEX_FORMAT (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1)

// Screen-space vertex of the flat layer, in the layout of `CLOUD_VERTEX_FORMAT`.
typedef struct {
    float x;                                  // screen position in pixels
    float y;
    float z;                                  // depth, 0 to `MAX_DEPTH`
    float rhw;                                // 1 / clip w
    D3DCOLOR diffuse;                         // cloud color and alpha
} CloudVertex;

// World-space vertex of the textured layer, in the layout of `TEXTURED_VERTEX_FORMAT`. Its
// position is a world point in the game's order, as in `WorldPoint`.
typedef struct {
    float x;                                  // map x, in meters
    float height;
    float y;                                  // map y
    D3DCOLOR diffuse;                         // color and alpha of the range fade
    float u;                                  // cloud texture position, in cloud map repeats
    float v;
} TexturedCloudVertex;

typedef struct {
    D3DRENDERSTATETYPE state;
    DWORD value;
} CloudRenderState;

typedef struct {
    DWORD stage;
    D3DTEXTURESTAGESTATETYPE type;
    DWORD value;
} CloudStageState;

// Values of the loaded map that the layer needs, found once for each map.
typedef struct {
    const void *heightmap;                    // heightmap of the map they were found for
    float highest_ground;                     // highest ground height in meters
    float lowest_level;                       // darkest cloud map level, 0 to 1
    float highest_level;                      // brightest cloud map level, 0 to 1
} CloudMapStats;

// Values for the cloud draw of one frame.
typedef struct {
    SceneView scene;                          // main view
    const GroundTables *ground;
    float layer_height;                       // flat or lowest textured layer height, in meters
    float clear_level;                        // cloud level with a cover of 0
    float level_span;                         // cloud level range of the map
    float light[COLOR_CHANNELS];              // cloud color without shade, 0 to 1
    float fog[COLOR_CHANNELS];                // color of the far clouds, 0 to 1
} CloudView;

// Block to draw: its vertices in `block_vertices`, and the indices of its cells with clouds.
typedef struct {
    const CloudVertex *vertices;
    WORD indices[BLOCK_INDICES];
    int index_count;
} CloudBlock;

typedef void(THISCALL *DrawSkyFunction)(void *sky_model, void *sky_view);

// Render states of both layers, and texture stage states of the flat layer, restored after each
// draw. For the flat layer, the game's texture stays bound, and stage 0 ignores it: it takes the
// color and alpha from the vertices. Unbinding the texture with a direct `SetTexture` call
// would leave the game's record of the bound texture wrong (grass_draw.c). The vertex colors
// blend toward the fog color themselves, and the device fog stays off. Culling is off, and the
// triangle winding does not matter.
static const CloudRenderState CLOUD_RENDER_STATES[] = {
    {
        .state = D3DRENDERSTATE_ZWRITEENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_ZFUNC,
        .value = D3DCMP_ALWAYS,
    },
    {
        .state = D3DRENDERSTATE_ALPHABLENDENABLE,
        .value = TRUE,
    },
    {
        .state = D3DRENDERSTATE_SRCBLEND,
        .value = D3DBLEND_SRCALPHA,
    },
    {
        .state = D3DRENDERSTATE_DESTBLEND,
        .value = D3DBLEND_INVSRCALPHA,
    },
    {
        .state = D3DRENDERSTATE_ALPHATESTENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_FOGENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_SPECULARENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_CULLMODE,
        .value = D3DCULL_NONE,
    },
};
#define CLOUD_RENDER_STATE_COUNT \
    ((int)(sizeof CLOUD_RENDER_STATES / sizeof CLOUD_RENDER_STATES[0]))

static const CloudStageState CLOUD_STAGE_STATES[] = {
    {
        .stage = 0,
        .type = D3DTSS_COLOROP,
        .value = D3DTOP_SELECTARG1,
    },
    {
        .stage = 0,
        .type = D3DTSS_COLORARG1,
        .value = D3DTA_DIFFUSE,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAOP,
        .value = D3DTOP_SELECTARG1,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAARG1,
        .value = D3DTA_DIFFUSE,
    },
    {
        .stage = 1,
        .type = D3DTSS_COLOROP,
        .value = D3DTOP_DISABLE,
    },
    {
        .stage = 1,
        .type = D3DTSS_ALPHAOP,
        .value = D3DTOP_DISABLE,
    },
};
#define CLOUD_STAGE_STATE_COUNT ((int)(sizeof CLOUD_STAGE_STATES / sizeof CLOUD_STAGE_STATES[0]))

// Texture stage states of the textured layer, with the cloud texture bound to stage 0. Stage 0
// multiplies the texel color and alpha by the vertex color and alpha. The texture repeats across
// the map, and it is filtered between its mipmap levels.
static const CloudStageState TEXTURED_STAGE_STATES[] = {
    {
        .stage = 0,
        .type = D3DTSS_COLOROP,
        .value = D3DTOP_MODULATE,
    },
    {
        .stage = 0,
        .type = D3DTSS_COLORARG1,
        .value = D3DTA_TEXTURE,
    },
    {
        .stage = 0,
        .type = D3DTSS_COLORARG2,
        .value = D3DTA_DIFFUSE,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAOP,
        .value = D3DTOP_MODULATE,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAARG1,
        .value = D3DTA_TEXTURE,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAARG2,
        .value = D3DTA_DIFFUSE,
    },
    {
        .stage = 0,
        .type = D3DTSS_TEXCOORDINDEX,
        .value = 0,
    },
    {
        .stage = 0,
        .type = D3DTSS_ADDRESS,
        .value = D3DTADDRESS_WRAP,
    },
    {
        .stage = 0,
        .type = D3DTSS_MAGFILTER,
        .value = D3DTFG_LINEAR,
    },
    {
        .stage = 0,
        .type = D3DTSS_MINFILTER,
        .value = D3DTFN_LINEAR,
    },
    {
        .stage = 0,
        .type = D3DTSS_MIPFILTER,
        .value = D3DTFP_LINEAR,
    },
    {
        .stage = 1,
        .type = D3DTSS_COLOROP,
        .value = D3DTOP_DISABLE,
    },
    {
        .stage = 1,
        .type = D3DTSS_ALPHAOP,
        .value = D3DTOP_DISABLE,
    },
};
#define TEXTURED_STAGE_STATE_COUNT \
    ((int)(sizeof TEXTURED_STAGE_STATES / sizeof TEXTURED_STAGE_STATES[0]))
#define MAX_SAVED_STATES 20                   // at least the largest state count above
_Static_assert(CLOUD_RENDER_STATE_COUNT <= MAX_SAVED_STATES, "too many cloud render states");
_Static_assert(CLOUD_STAGE_STATE_COUNT <= MAX_SAVED_STATES, "too many cloud stage states");
_Static_assert(TEXTURED_STAGE_STATE_COUNT <= MAX_SAVED_STATES, "too many textured stage states");

// State tables of one cloud draw, and the device values that `apply_cloud_states` saved before
// it set them.
typedef struct {
    const CloudRenderState *render_states;
    int render_state_count;
    const CloudStageState *stage_states;
    int stage_state_count;
    DWORD saved_render_states[MAX_SAVED_STATES];
    DWORD saved_stage_states[MAX_SAVED_STATES];
} CloudStates;

static const ModConfig *cloud_config;
static DrawSkyFunction original_draw_sky;
static CloudMapStats map_stats;
// Vertices of each block drawn in the frame, row by row from the block corner with the lowest
// map x and y.
static CloudVertex block_vertices[MAX_BLOCKS][BLOCK_VERTICES];
// Whether each vertex of the block projected last lies inside the view, in the same order.
static bool is_block_vertex_shown[BLOCK_VERTICES];
static CloudBlock blocks[MAX_BLOCKS];
static TexturedCloudVertex grid_vertices[TEXTURED_GRID_VERTICES];
static WORD grid_indices[TEXTURED_GRID_INDICES];
static bool is_grid_index_built;


// `prepare_map_stats` finds the highest ground and the cloud level range of the map in `ground`
// when the map changed since the last call, or after `note_cloud_map_loaded`.
static void prepare_map_stats(const GroundTables *ground) {
    if (map_stats.heightmap == ground->heightmap)
        return;
    map_stats.heightmap = ground->heightmap;
    map_stats.highest_ground = find_highest_ground(ground);
    find_cloud_level_range(ground, &map_stats.lowest_level, &map_stats.highest_level);
    write_log("clouds: highest ground %.0f m, cloud levels %.2f to %.2f",
              map_stats.highest_ground, map_stats.lowest_level, map_stats.highest_level);
}


// `find_flat_eye_distance` returns the distance from the eye of `scene` to the map point (`x`,
// `y`), measured along the ground and ignoring the height.
static float find_flat_eye_distance(const SceneView *scene, float x, float y) {
    return hypotf(x - scene->eye.x, y - scene->eye.y);
}


// `read_color_levels` writes the red, green, and blue levels of `color`, from 0 to 1, into
// `levels`.
static void read_color_levels(D3DCOLOR color, float levels[COLOR_CHANNELS]) {
    levels[0] = ((color >> RED_SHIFT) & BYTE_MASK) / MAX_COLOR_LEVEL;
    levels[1] = ((color >> GREEN_SHIFT) & BYTE_MASK) / MAX_COLOR_LEVEL;
    levels[2] = (color & BYTE_MASK) / MAX_COLOR_LEVEL;
}


// `read_cloud_view` fills `view` for the cloud draw of this frame: the main view `game_view`,
// the layer height, the cover scale of the map, and the cloud and fog colors. Returns false
// when the view matrix gives no eye.
static bool read_cloud_view(const void *game_view, const GroundTables *ground, CloudView *view) {
    if (!read_scene_view(game_view, &view->scene))
        return false;

    // The layer lies `sky_cloud_height` meters above the highest ground of the map, which keeps
    // it above every hill.
    view->ground = ground;
    view->layer_height = map_stats.highest_ground + (float)cloud_config->sky_cloud_height_meters;
    view->clear_level = map_stats.highest_level;
    view->level_span = map_stats.highest_level - map_stats.lowest_level;

    // Like the models, the clouds are lit by the ambient light plus the sun light of the
    // mission, and stay white without a session. The terrain takes its light from the lightmap
    // instead. While the `sky_cloud_skybox_color` setting is on, the color of the sky textures
    // (sky_color.c) replaces that light once it is known. It skips the game's color table
    // (`convert_color_level`), since the sky texels reach the screen without it (inferred, TODO:
    // confirm). Without a camera fog color, the far clouds keep their light color.
    float ambient[COLOR_CHANNELS] = {1, 1, 1};
    float sun[COLOR_CHANNELS] = {0, 0, 0};
    read_environment_light(ambient, sun);
    for (int channel = 0; channel < COLOR_CHANNELS; channel++) {
        float level = clamp_unit(ambient[channel] + sun[channel]);
        view->light[channel] = convert_color_level(&view->scene, level) / MAX_COLOR_LEVEL;
    }
    float sky_color[COLOR_CHANNELS];
    bool is_sky_color_known = find_sky_cloud_color(sky_color);
    if (cloud_config->is_sky_cloud_skybox_color_on && is_sky_color_known)
        memcpy(view->light, sky_color, sizeof view->light);
    if (view->scene.is_fog_color_known)
        read_color_levels(view->scene.fog_color, view->fog);
    else
        memcpy(view->fog, view->light, sizeof view->fog);
    return true;
}


// `project_cloud_point` projects a world point to the screen position and depth of `vertex`,
// like the game's projection, and leaves its color unchanged. Returns false when the point lies
// closer than `MIN_CLIP_W` to the eye plane or outside the view widened by `GUARD_BAND_FACTOR`.
static bool project_cloud_point(const SceneView *scene, WorldPoint point, CloudVertex *vertex) {
    ClipPoint clip = find_clip_point(scene->world_to_clip, point);
    float guard_w = GUARD_BAND_FACTOR * clip.w;
    bool is_inside_x = fabsf(clip.x) <= guard_w;
    bool is_inside_y = fabsf(clip.y) <= guard_w;
    if (clip.w < MIN_CLIP_W || !is_inside_x || !is_inside_y)
        return false;

    // Screen position and depth, with the depth kept inside the depth range.
    float reciprocal_w = 1 / clip.w;
    float depth = clip.z * reciprocal_w * scene->depth_scale;
    vertex->x = scene->x_scale * clip.x * reciprocal_w + scene->x_offset;
    vertex->y = scene->y_scale * clip.y * reciprocal_w + scene->y_offset;
    vertex->z = clamp_float(depth, 0, MAX_DEPTH);
    vertex->rhw = reciprocal_w;
    return true;
}


// `make_channel_byte` converts a level from 0 to 1 into a color byte, and limits levels outside
// that range to it.
static uint8_t make_channel_byte(float level) {
    return (uint8_t)lrintf(clamp_unit(level) * MAX_COLOR_LEVEL);
}


// `pack_cloud_color` returns the `D3DCOLOR` with the alpha byte `alpha_byte` and the red, green,
// and blue bytes in `channel_bytes`.
static D3DCOLOR pack_cloud_color(uint8_t alpha_byte, const uint8_t channel_bytes[COLOR_CHANNELS]) {
    return (D3DCOLOR)alpha_byte << ALPHA_SHIFT | (D3DCOLOR)channel_bytes[0] << RED_SHIFT |
           (D3DCOLOR)channel_bytes[1] << GREEN_SHIFT | channel_bytes[2];
}


// `make_cloud_color` returns the color and alpha of the flat layer vertex above the map cell
// (`cell_x`, `cell_y`), at the flat distance `flat_distance` from the eye. The alpha follows the
// cloud cover there and fades out between `FADE_START_METERS` and the range edge.
static D3DCOLOR make_cloud_color(const CloudView *view, int cell_x, int cell_y,
                                 float flat_distance) {
    float level = find_cloud_level(view->ground, cell_x, cell_y);
    float cover = (view->clear_level - level) / view->level_span;
    float fade = smooth_step(FADE_START_METERS, CLOUD_RANGE_METERS, flat_distance);
    float alpha = find_cloud_alpha(cover) * (1 - fade);

    // Denser clouds are darker from below. Far clouds blend into the fog color, which the lower
    // part of the sky model also takes near the horizon; the layer edge then fades into the sky.
    float shade = find_cloud_shade(cover);
    uint8_t channel_bytes[COLOR_CHANNELS];
    for (int channel = 0; channel < COLOR_CHANNELS; channel++) {
        float lit = view->light[channel] * shade;
        channel_bytes[channel] = make_channel_byte(lit + (view->fog[channel] - lit) * fade);
    }
    return pack_cloud_color(make_channel_byte(alpha), channel_bytes);
}


// `make_faded_color` returns the color and alpha of a textured layer vertex at the flat distance
// `flat_distance` from the eye, with the alpha times `alpha_scale`. The cloud texture holds the
// cover alpha and the dense shade, and the device multiplies them by this color. As on the flat
// layer, far clouds fade out and take the fog color.
static D3DCOLOR make_faded_color(const CloudView *view, float flat_distance, float alpha_scale) {
    float fade = smooth_step(FADE_START_METERS, CLOUD_RANGE_METERS, flat_distance);
    uint8_t channel_bytes[COLOR_CHANNELS];
    for (int channel = 0; channel < COLOR_CHANNELS; channel++) {
        float light = view->light[channel];
        channel_bytes[channel] = make_channel_byte(light + (view->fog[channel] - light) * fade);
    }
    return pack_cloud_color(make_channel_byte((1 - fade) * alpha_scale), channel_bytes);
}


// `is_block_shown` returns true when the block (`block_x`, `block_y`) reaches within the cloud
// range of the eye, in flat distance, and may lie inside the view (`is_box_visible`).
static bool is_block_shown(const CloudView *view, int block_x, int block_y) {
    WorldPoint low_corner = {
        .x = block_x * BLOCK_METERS,
        .height = view->layer_height,
        .y = block_y * BLOCK_METERS,
    };
    WorldPoint high_corner = {
        .x = low_corner.x + BLOCK_METERS,
        .height = view->layer_height,
        .y = low_corner.y + BLOCK_METERS,
    };

    // Flat distance from the eye to the nearest block point.
    float nearest_x = clamp_float(view->scene.eye.x, low_corner.x, high_corner.x);
    float nearest_y = clamp_float(view->scene.eye.y, low_corner.y, high_corner.y);
    float near_distance = find_flat_eye_distance(&view->scene, nearest_x, nearest_y);
    if (near_distance >= CLOUD_RANGE_METERS)
        return false;
    return is_box_visible(&view->scene, low_corner, high_corner);
}


// `project_block_vertices` projects the vertices of the block (`block_x`, `block_y`) into
// `vertices`, and sets the color of each vertex inside the view. It records in
// `is_block_vertex_shown` which vertices lie inside the view.
static void project_block_vertices(const CloudView *view, int block_x, int block_y,
                                   CloudVertex *vertices) {
    for (int row = 0; row < BLOCK_SIDE_VERTICES; row++) {
        for (int column = 0; column < BLOCK_SIDE_VERTICES; column++) {
            int vertex_index = row * BLOCK_SIDE_VERTICES + column;
            int cell_x = block_x * BLOCK_CELLS + column;
            int cell_y = block_y * BLOCK_CELLS + row;
            WorldPoint point = {
                .x = cell_x * CLOUD_CELL_METERS,
                .height = view->layer_height,
                .y = cell_y * CLOUD_CELL_METERS,
            };
            CloudVertex *vertex = &vertices[vertex_index];
            is_block_vertex_shown[vertex_index] = project_cloud_point(&view->scene, point, vertex);
            if (!is_block_vertex_shown[vertex_index])
                continue;
            float flat_distance = find_flat_eye_distance(&view->scene, point.x, point.y);
            vertex->diffuse = make_cloud_color(view, cell_x, cell_y, flat_distance);
        }
    }
}


// `find_cell_corners` writes into `corners` the vertex indexes of the corners of the cell at
// (`row`, `column`), in a grid of rows of `side_vertices` vertices. The corner order, with the
// map y growing upward:
//
//   2 +---+ 3
//     | \ |
//   0 +---+ 1
//
static void find_cell_corners(int row, int column, int side_vertices,
                              int corners[CELL_CORNER_COUNT]) {
    int low_left_index = row * side_vertices + column;
    int high_left_index = low_left_index + side_vertices;
    corners[0] = low_left_index;
    corners[1] = low_left_index + 1;
    corners[2] = high_left_index;
    corners[3] = high_left_index + 1;
}


// `write_cell_indices` writes into `indices` the two triangles of a cell, (0, 1, 2) and
// (2, 1, 3) in the corner order of `find_cell_corners`, as `CELL_INDICES` vertex indexes.
static void write_cell_indices(const int corners[CELL_CORNER_COUNT], WORD *indices) {
    const int CELL_CORNERS[CELL_INDICES] = {0, 1, 2, 2, 1, 3};
    for (int corner_index = 0; corner_index < CELL_INDICES; corner_index++)
        indices[corner_index] = (WORD)corners[CELL_CORNERS[corner_index]];
}


// `is_cell_drawn` returns true when all corners of a cell lie inside the view and at least one
// of them has clouds. `corners` holds their indexes in `vertices`, and `is_block_vertex_shown`
// must hold the flags of the same block. A corner outside the view has no screen position.
static bool is_cell_drawn(const CloudVertex *vertices, const int corners[CELL_CORNER_COUNT]) {
    bool is_any_cloud = false;
    for (int corner_index = 0; corner_index < CELL_CORNER_COUNT; corner_index++) {
        int vertex_index = corners[corner_index];
        if (!is_block_vertex_shown[vertex_index])
            return false;
        is_any_cloud = is_any_cloud || vertices[vertex_index].diffuse >> ALPHA_SHIFT != 0;
    }
    return is_any_cloud;
}


// `build_block_indices` writes into `indices` two triangles for each block cell that
// `is_cell_drawn` accepts, and returns the index count.
static int build_block_indices(const CloudVertex *vertices, WORD *indices) {
    int index_count = 0;
    for (int row = 0; row < BLOCK_CELLS; row++) {
        for (int column = 0; column < BLOCK_CELLS; column++) {
            int corners[CELL_CORNER_COUNT];
            find_cell_corners(row, column, BLOCK_SIDE_VERTICES, corners);
            if (!is_cell_drawn(vertices, corners))
                continue;
            write_cell_indices(corners, &indices[index_count]);
            index_count += CELL_INDICES;
        }
    }
    return index_count;
}


// `build_cloud_blocks` projects the blocks that `is_block_shown` accepts into `block_vertices`,
// builds their cell indices in `blocks`, and returns the count of blocks with cells to draw.
static int build_cloud_blocks(const CloudView *view) {
    // Square of blocks around the eye that covers the cloud range.
    float eye_x = view->scene.eye.x;
    float eye_y = view->scene.eye.y;
    int first_block_x = (int)floorf((eye_x - CLOUD_RANGE_METERS) / BLOCK_METERS);
    int first_block_y = (int)floorf((eye_y - CLOUD_RANGE_METERS) / BLOCK_METERS);
    int last_block_x = (int)floorf((eye_x + CLOUD_RANGE_METERS) / BLOCK_METERS);
    int last_block_y = (int)floorf((eye_y + CLOUD_RANGE_METERS) / BLOCK_METERS);

    int block_count = 0;
    for (int block_y = first_block_y; block_y <= last_block_y; block_y++) {
        for (int block_x = first_block_x; block_x <= last_block_x; block_x++) {
            if (block_count == MAX_BLOCKS || !is_block_shown(view, block_x, block_y))
                continue;
            CloudVertex *vertices = block_vertices[block_count];
            project_block_vertices(view, block_x, block_y, vertices);
            CloudBlock *block = &blocks[block_count];
            block->vertices = vertices;
            block->index_count = build_block_indices(vertices, block->indices);
            // The next block overwrites a block without cells to draw.
            if (block->index_count > 0)
                block_count++;
        }
    }
    return block_count;
}


// `apply_cloud_states` saves the device value of each render and texture stage state in the
// tables of `states`, then sets the table value.
static void apply_cloud_states(IDirect3DDevice7 *device, CloudStates *states) {
    for (int state_index = 0; state_index < states->render_state_count; state_index++) {
        const CloudRenderState *setting = &states->render_states[state_index];
        device->lpVtbl->GetRenderState(device, setting->state,
                                       &states->saved_render_states[state_index]);
        device->lpVtbl->SetRenderState(device, setting->state, setting->value);
    }
    for (int state_index = 0; state_index < states->stage_state_count; state_index++) {
        const CloudStageState *setting = &states->stage_states[state_index];
        device->lpVtbl->GetTextureStageState(device, setting->stage, setting->type,
                                             &states->saved_stage_states[state_index]);
        device->lpVtbl->SetTextureStageState(device, setting->stage, setting->type,
                                             setting->value);
    }
}


// `restore_cloud_states` sets the states of `states` back to the device values that
// `apply_cloud_states` saved, in reverse order.
static void restore_cloud_states(IDirect3DDevice7 *device, const CloudStates *states) {
    for (int state_index = states->stage_state_count - 1; state_index >= 0; state_index--) {
        const CloudStageState *setting = &states->stage_states[state_index];
        device->lpVtbl->SetTextureStageState(device, setting->stage, setting->type,
                                             states->saved_stage_states[state_index]);
    }
    for (int state_index = states->render_state_count - 1; state_index >= 0; state_index--) {
        device->lpVtbl->SetRenderState(device, states->render_states[state_index].state,
                                       states->saved_render_states[state_index]);
    }
}


// `draw_cloud_blocks` draws the first `block_count` entries of `blocks`, one draw call for each
// block, with the device states and texture that are set.
static void draw_cloud_blocks(IDirect3DDevice7 *device, int block_count) {
    for (int block_index = 0; block_index < block_count; block_index++) {
        CloudBlock *block = &blocks[block_index];
        draw_prescaled_indexed_primitive(device, D3DPT_TRIANGLELIST, CLOUD_VERTEX_FORMAT,
                                      (void *)block->vertices, BLOCK_VERTICES, block->indices,
                                      (DWORD)block->index_count, 0);
    }
}


// `draw_flat_layer` draws the clouds of `view` as one flat layer with alpha blending, at
// `view->layer_height`. It sets no device state when no block has clouds to draw.
static void draw_flat_layer(IDirect3DDevice7 *device, CloudView *view) {
    int block_count = build_cloud_blocks(view);
    if (block_count == 0)
        return;

    // Draw the blocks with the flat layer states.
    CloudStates states = {
        .render_states = CLOUD_RENDER_STATES,
        .render_state_count = CLOUD_RENDER_STATE_COUNT,
        .stage_states = CLOUD_STAGE_STATES,
        .stage_state_count = CLOUD_STAGE_STATE_COUNT,
    };
    apply_cloud_states(device, &states);
    draw_cloud_blocks(device, block_count);
    restore_cloud_states(device, &states);
}


// `build_grid_indices` writes two triangles for each textured grid cell into `grid_indices`. The
// grid always has the same cells, and its indices are built once.
static void build_grid_indices(void) {
    int index_count = 0;
    for (int row = 0; row < TEXTURED_GRID_CELLS; row++) {
        for (int column = 0; column < TEXTURED_GRID_CELLS; column++) {
            int corners[CELL_CORNER_COUNT];
            find_cell_corners(row, column, TEXTURED_GRID_SIDE_VERTICES, corners);
            write_cell_indices(corners, &grid_indices[index_count]);
            index_count += CELL_INDICES;
        }
    }
    is_grid_index_built = true;
}


// `fill_grid_vertices` fills `grid_vertices` with the textured grid around the eye at `height`,
// with the range fade colors times the alpha factor `alpha_scale`. The texture positions are
// shifted by `u_offset` along map x and `v_offset` along map y, in cloud map repeats.
// The grid vertices lie on a fixed 100 m lattice of the map, not at fixed offsets from the eye.
// Otherwise, the range fade at each vertex would move with the camera, and the cloud edge would
// swim.
static void fill_grid_vertices(const CloudView *view, float u_offset, float v_offset,
                               float height, float alpha_scale) {
    float first_column = floorf((view->scene.eye.x - CLOUD_RANGE_METERS) / TEXTURED_CELL_METERS);
    float first_row = floorf((view->scene.eye.y - CLOUD_RANGE_METERS) / TEXTURED_CELL_METERS);
    for (int row = 0; row < TEXTURED_GRID_SIDE_VERTICES; row++) {
        for (int column = 0; column < TEXTURED_GRID_SIDE_VERTICES; column++) {
            float x = (first_column + column) * TEXTURED_CELL_METERS;
            float y = (first_row + row) * TEXTURED_CELL_METERS;
            int vertex_index = row * TEXTURED_GRID_SIDE_VERTICES + column;
            TexturedCloudVertex *vertex = &grid_vertices[vertex_index];
            float flat_distance = find_flat_eye_distance(&view->scene, x, y);
            vertex->x = x;
            vertex->height = height;
            vertex->y = y;
            vertex->diffuse = make_faded_color(view, flat_distance, alpha_scale);
            vertex->u = x / CLOUD_MAP_METERS + u_offset;
            vertex->v = y / CLOUD_MAP_METERS + v_offset;
        }
    }
}


// `find_layer_shift` writes into `u_shift` and `v_shift` the texture shift of the layer
// `layer_index`, in cloud map repeats: a random direction and length up to
// `sky_cloud_layer_shift`, the same in every frame. The lowest layer (index 0) is not shifted; it
// then stays straight above the cloud shadows on the ground.
static void find_layer_shift(int layer_index, float *u_shift, float *v_shift) {
    *u_shift = 0;
    *v_shift = 0;
    if (layer_index == 0)
        return;
    unsigned state = (unsigned)layer_index * LAYER_SEED_FACTOR;
    float angle = FULL_TURN_RADIANS * draw_random_fraction(&state);
    float distance_share = draw_random_fraction(&state);
    float distance = (float)cloud_config->sky_cloud_layer_shift_meters * distance_share;
    *u_shift = distance * cosf(angle) / CLOUD_MAP_METERS;
    *v_shift = distance * sinf(angle) / CLOUD_MAP_METERS;
}


// `find_layer_alpha_scale` returns the alpha factor of each layer in a stack of `layer_count`
// layers. Where every layer is at its densest, the stack then blends to `MAX_CLOUD_ALPHA`, as one
// layer does: 1 - (1 - a)^n = `MAX_CLOUD_ALPHA` gives the layer alpha `a` for `n` layers.
static float find_layer_alpha_scale(int layer_count) {
    float layer_alpha = 1 - powf(1 - MAX_CLOUD_ALPHA, 1.0f / (float)layer_count);
    return layer_alpha / MAX_CLOUD_ALPHA;
}


// `set_constant_depth` changes the projection transform of `device` to give each point the clip
// depth `CONSTANT_DEPTH_SHARE` times its clip `w`.
static void set_constant_depth(IDirect3DDevice7 *device) {
    D3DMATRIX projection;
    float values[MATRIX_SIDE * MATRIX_SIDE];
    device->lpVtbl->GetTransform(device, D3DTRANSFORMSTATE_PROJECTION, &projection);
    memcpy(values, &projection, sizeof values);
    for (int row = 0; row < MATRIX_SIDE; row++) {
        float *row_values = &values[row * MATRIX_SIDE];
        row_values[MATRIX_DEPTH_COLUMN] = CONSTANT_DEPTH_SHARE * row_values[MATRIX_W_COLUMN];
    }
    memcpy(&projection, values, sizeof values);
    device->lpVtbl->SetTransform(device, D3DTRANSFORMSTATE_PROJECTION, &projection);
}


// `draw_textured_layers` draws the clouds of `view` as `sky_cloud_layer_count` stacked world-space
// grids with the cloud texture `texture`, shifted by `u_offset` cloud map repeats along map x, and
// binds the game's texture again after.
static void draw_textured_layers(IDirect3DDevice7 *device, IDirectDrawSurface7 *texture,
                                 const CloudView *view, float u_offset) {
    if (!is_grid_index_built)
        build_grid_indices();

    // Bind the cloud texture, and set the states and transforms. The game's texture bind
    // (0x44eb30) skips `SetTexture` for the texture that it bound last (texture_switch.c).
    // Without the rebind at the end, the next game draw with that texture would show the cloud
    // texture. `GetTexture` adds a reference to the game's texture, which `Release` returns.
    IDirectDrawSurface7 *game_texture = NULL;
    device->lpVtbl->GetTexture(device, 0, &game_texture);
    device->lpVtbl->SetTexture(device, 0, texture);
    CloudStates states = {
        .render_states = CLOUD_RENDER_STATES,
        .render_state_count = CLOUD_RENDER_STATE_COUNT,
        .stage_states = TEXTURED_STAGE_STATES,
        .stage_state_count = TEXTURED_STAGE_STATE_COUNT,
    };
    apply_cloud_states(device, &states);
    SavedTransformStates saved_transform_states;
    set_transform_states(device, &view->scene, &saved_transform_states);
    set_constant_depth(device);

    // Seen from below, a lower layer lies in front of the higher ones. The layers write no depth,
    // and they are drawn from the highest down; otherwise, a higher layer would blend over a
    // lower one in front of it. Each layer lies `sky_cloud_layer_spacing` above the one below.
    int layer_count = cloud_config->sky_cloud_layer_count;
    float alpha_scale = find_layer_alpha_scale(layer_count);
    float spacing_meters = (float)cloud_config->sky_cloud_layer_spacing_meters;
    for (int layer_index = layer_count - 1; layer_index >= 0; layer_index--) {
        float height = view->layer_height + layer_index * spacing_meters;
        float u_shift;
        float v_shift;
        find_layer_shift(layer_index, &u_shift, &v_shift);
        fill_grid_vertices(view, u_offset + u_shift, v_shift, height, alpha_scale);
        draw_prescaled_indexed_primitive(device, D3DPT_TRIANGLELIST, TEXTURED_VERTEX_FORMAT,
                                         grid_vertices, TEXTURED_GRID_VERTICES, grid_indices,
                                         TEXTURED_GRID_INDICES, 0);
    }

    restore_transform_states(device, &saved_transform_states);
    restore_cloud_states(device, &states);
    device->lpVtbl->SetTexture(device, 0, game_texture);
    if (game_texture)
        game_texture->lpVtbl->Release(game_texture);
}


// `draw_clouds` draws the clouds of this frame with the main view. It draws nothing without
// the scene device, the main view, or the terrain tables.
static void draw_clouds(void) {
    IDirect3DDevice7 *device = find_scene_device();
    const void *game_view = read_pointer((const void *)MAIN_VIEW_POINTER_ADDRESS, 0);
    GroundTables ground;
    if (!device || !game_view || !read_ground_tables(&ground))
        return;

    // With the game's cloud option off, the terrain shows no cloud shadows for the layer to
    // match. A map whose cloud levels span less than `MIN_LEVEL_SPAN` shades the terrain almost
    // evenly; its cover would still reach full clouds over barely visible shadows.
    if (!ground.is_cloud_on)
        return;
    prepare_map_stats(&ground);
    if (map_stats.highest_level - map_stats.lowest_level < MIN_LEVEL_SPAN)
        return;

    // Draw the textured layer while the `sky_cloud_detail` setting is on, and the flat layer
    // while it is off or the cloud texture is missing. The texture is filled again when the
    // cover scale of the map changes.
    CloudView view;
    if (!read_cloud_view(game_view, &ground, &view))
        return;
    IDirectDrawSurface7 *texture = NULL;
    if (cloud_config->is_sky_cloud_detail_on) {
        CloudCover cover = {
            .cloud_map = ground.cloud_map,
            .clear_level = view.clear_level,
            .level_span = view.level_span,
        };
        texture = find_cloud_texture(device, &cover);
    }
    if (!texture) {
        draw_flat_layer(device, &view);
        return;
    }
    uint32_t offset_steps = (uint32_t)ground.cloud_offset % CLOUD_MAP_PERIOD_STEPS;
    draw_textured_layers(device, texture, &view, (float)offset_steps / CLOUD_MAP_PERIOD_STEPS);
}


// `hook_draw_sky` replaces the sky draw: it draws the sky, then the cloud layer while the
// `sky_clouds` setting is on. With `sky_cloud_skybox_color` on too, it records the textures that
// the sky draw binds; sky_color.c reads the cloud light color from them.
static void THISCALL hook_draw_sky(void *sky_model, void *sky_view) {
    bool is_sky_capture_on =
        cloud_config->is_sky_clouds_on && cloud_config->is_sky_cloud_skybox_color_on;
    if (is_sky_capture_on)
        begin_sky_texture_capture();
    original_draw_sky(sky_model, sky_view);
    if (is_sky_capture_on)
        end_sky_texture_capture();
    double profile_start = profile_now_debug();
    if (cloud_config->is_sky_clouds_on)
        draw_clouds();
    profile_add_debug(PROFILE_CLOUDS, profile_start);
}


// `note_cloud_map_loaded` makes the next cloud draw find the map values, fill the cloud texture,
// and sample the sky textures again. Without it, a new map whose heightmap or cloud map has the
// old address would keep the old values, and the clouds would keep the sky color of the old map.
void note_cloud_map_loaded(void) {
    map_stats.heightmap = NULL;
    forget_cloud_texture_fill();
    forget_sky_cloud_color();
}


// `install_cloud_hook` hooks the sky draw and the texture bind, and keeps `config` for the
// `sky_clouds`, `sky_cloud_detail`, `sky_cloud_skybox_color`, and `sky_cloud_height` settings.
// Without the sky draw hook, no clouds are drawn.
void install_cloud_hook(InstallHookFunction install_hook, const ModConfig *config) {
    cloud_config = config;
    original_draw_sky = install_hook(DRAW_SKY_ADDRESS, DRAW_SKY_STOLEN_BYTES,
                                     (const void *)hook_draw_sky);
    if (!original_draw_sky)
        write_log("hook of the sky draw failed: no clouds");
    install_sky_texture_hook(install_hook);
}
