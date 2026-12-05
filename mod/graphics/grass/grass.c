// Grass: `draw_grass` draws grass tufts on the ground around the camera, right before the game
// draws the lit models of the scene. The `grass` setting turns it on.
//
// A tuft is an upright quad with the game's weeds texture, turned to face the screen. The ground
// is split into one fixed grid of square grass cells, out to the grass range from the eye: the
// flat map distance of the `grass_distance` setting. A hash of the cell coordinates gives each
// candidate tuft of a cell its place and a rank from 0 to 1; the tufts then keep their places
// from frame to frame without being stored. A candidate grows when its rank lies below a
// threshold: the grass density of the lit ground color under it (grass_ground.c), lowered on
// steep ground and far from the eye, and scaled by the `grass_density` setting. The density
// leaves out the added light of weapon fire and explosions. As the eye moves, a tuft grows in or
// shrinks out while the threshold passes its rank, instead of popping. No tuft grows on roads or
// on the terrain grid cells that block every ground unit inside the playfield; these cells cover
// the buildings (grass_ground.c). With the `fog_of_war` setting on, no tuft grows on unexplored
// ground either (fog_of_war.c). The `grass_size` setting scales the tuft sizes. The cells are
// grouped into square blocks. Parallel jobs test the blocks against the view and fill them,
// nearest first.
//
// The vertex color is the ground color under the tuft, lit like the terrain: by the lightmap, the
// scrolling cloud shadows and a share of the added light (grass_ground.c). The tuft is darkened
// in pieces where it stands inside the shadows of units that the last frame drew
// (grass_shadows.c). The draw multiplies the texture colors by the vertex color, and the vertex
// color divides out the mean texture color; the tufts then take the ground hue, with the light
// and dark detail of the texture. The `grass_brightness` setting scales the vertex color. The
// fog fades the tufts to the fog color of the camera. Two fixed noise patterns over the map
// shift the ground color of each tuft a little in hue and in shade.
//
// The tuft tops lean with the wind, and the wind blows the same way as the cloud shadows drift.
// Round gusts travel with the wind, and the tufts inside a gust lean farther and look brighter.
// The `grass_wind` setting scales only the gust lean. With the `grass_trample` setting on, the
// tufts on the tracks of vehicles and hovercraft (grass_trample.c) bend down toward the unit
// travel, and then stand up again over time.
//
// The draw cuts the tufts out of their texture with an alpha test. With the `grass_soft_edges`
// setting on, a second pass after the lit models blends in the half-transparent outline pixels
// that the first pass left out (grass_draw.c).
//
// `build_world_vertex` (grass_tuft.c) tests the tuft vertices against the view, and computes
// their fog and color like the game's polygon pipeline (fog and color table). grass_draw.c
// draws them as world points, and the device transforms them with a projection built from the
// game view. The projection already includes the `ui_scale` stretch (ui_scale.c), and the draw
// bypasses the hook that would stretch each vertex again.
//
// With more than one logical processor, the build jobs of the next frame start right after the
// grass draw of this frame, with its view, and run while the game draws the rest of the scene.
// `grass_finish_build` waits for them at the end of the frame.
//
// The ground data of each candidate tuft is kept per block (grass_cache.c), and the build skips
// a cell when its first candidate cannot grow anywhere in the block.
//
// Addresses are code and data addresses in gc.exe, and the other hexadecimal numbers below are
// byte offsets in game objects. The formats are in docs/game/drawing.md, sections "Scene draw",
// "Polygon pipeline" and "Terrain".

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d.h>
#include <x86intrin.h>

#include "mod.h"
#include "graphics.h"
#include "game_textures.h"
#include "profiler.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_entities.h"
#include "grass_draw.h"
#include "screen_scale.h"
#include "grass_ground.h"
#include "grass_shadows.h"
#include "grass_cache.h"
#include "grass_trample.h"
#include "grass_random.h"
#include "grass_tuft.h"
#include "grass_view.h"
#include "grass_wind.h"
#include "workers.h"
#include "fog_of_war.h"

#define GRASS_TEXTURE_PATH "textures/W_WEEDS_02.tga"

// Grass layout, in meters. The ground is split into square grass cells of `GRASS_CELL_METERS`
// with `TUFTS_PER_CELL` candidate tufts each, grouped into blocks of `BLOCK_CELLS` x `BLOCK_CELLS`
// cells for the view test. `MAX_BLOCKS` is more than the 95 x 95 blocks of the square around the
// eye that holds the longest grass range, `GRASS_DISTANCE_MAX_METERS`. The share of candidates
// that grow is full up to `FULL_DENSITY_METERS` from the eye, then falls as 1 / distance (see
// `find_distance_share`). The tufts shrink to nothing over the last `RANGE_FADE_SHARE` of the
// grass range, and from `NEAR_FADE_END_METERS` to `NEAR_FADE_START_METERS` from the eye; closer
// tufts would fill the view. A tuft reaches full size when the threshold lies `GROW_MARGIN`
// times the candidate share above its rank, and tufts below `MIN_SIZE_FACTOR` of their size are
// left out. A tuft's height, width ratio and brightness each range from the `MIN_*` value to
// that value plus the `*_SPREAD`. These values are first values, not tuned yet.
#define GRASS_CELL_METERS 2.0f
#define TUFTS_PER_CELL 8
// At 100 % `grass_density`, half of the candidates of a cell can grow, and at 200 %, all of them.
#define DEFAULT_CANDIDATE_SHARE 0.5f
#define PERCENT 100.0f        // a setting in percent divided by it gives a factor
#define BLOCK_CELLS 16
#define BLOCK_METERS (BLOCK_CELLS * GRASS_CELL_METERS)
#define MAX_BLOCKS 10000
#define FULL_DENSITY_METERS 80.0f
// The 160 m fade over the 880 m default range, as a share of the range.
#define RANGE_FADE_SHARE 0.18f
#define NEAR_FADE_START_METERS 1.5f
#define NEAR_FADE_END_METERS 5.0f
#define GROW_MARGIN 0.15f
// Bare patches of the `grass_sparsity` setting, about 15 m across (a mod choice). They follow a
// mix of value noise with 15 m cells and a weaker noise with 6 m cells. The weaker noise makes
// the patch edges uneven. The ground stays bare where the mix lies below the bare level, and the
// tufts thin out over `BARE_EDGE_LEVEL` on either side of it.
#define BARE_PATCH_METERS 15.0f
#define BARE_DETAIL_METERS 6.0f
#define BARE_PATCH_WEIGHT 0.7f        // weight of the 15 m noise in the mix
#define BARE_EDGE_LEVEL 0.04f
#define BARE_PATCH_SALT 0x2c1b3c6du         // hash salt of the 15 m noise
#define BARE_DETAIL_SALT 0x297a2d39u        // hash salt of the 6 m noise
// Mix levels with 0 %, 10 %, ... 100 % of the ground below them, measured on 2 million points of
// the noise mix. `find_bare_level` turns the bare share of the setting into a level with them.
#define BARE_QUANTILE_COUNT 11
static const float BARE_NOISE_QUANTILES[BARE_QUANTILE_COUNT] = {
    0.0255f, 0.3028f, 0.367f,  0.4151f, 0.4567f, 0.4975f,
    0.5385f, 0.5804f, 0.6307f, 0.6994f, 0.9819f,
};
#define MIN_SIZE_FACTOR 0.05f
#define CELL_HALF_DIAGONAL 0.71f        // half the diagonal of a square, in square sides
#define BLOCK_HEIGHT_SAMPLES 4          // ground heights along each block side
#define MAX_GROUND_HEIGHT 255.0f        // highest ground height, the largest height byte

// The density falls from full at the slope (height rise per meter) `SLOPE_START` to none at
// `SLOPE_END`.
#define SLOPE_START 0.6f
#define SLOPE_END 0.9f

#define LIGHT_CHANNELS 3        // red, green, blue
// Share of the added light (weapon fire and explosions) in the tuft color. With a share of 0.5 or
// more, the tufts lit up more than the ground beside them. TODO: confirm the value.
#define FLASH_LIGHT_SHARE 0.25f

// Most tufts of a frame, with `TUFT_VERTICES` vertices each (grass_draw.h).
#define MAX_TUFTS 160000
#define MAX_GRASS_VERTICES (MAX_TUFTS * TUFT_VERTICES)
#define VERTEX_BUFFER_COUNT 2        // the drawn tufts, and the build of the next frame
#define MATRIX_VALUES 16             // values of the 4 x 4 `world_to_clip` matrix

// Grass block (`block_x`, `block_y`), counted in blocks from the map origin, and the flat
// distance from the eye to its center.
typedef struct {
    int block_x;
    int block_y;
    float flat_distance;
} GrassBlock;

// What the soft edge pass after the lit models needs from `draw_grass`: the device, the grass
// texture, the scene view of this frame, and the fog color of the camera, if known.
typedef struct {
    IDirect3DDevice7 *device;
    void *texture;
    SceneView scene;
    D3DCOLOR fog_color;
    bool is_fog_color_known;
} GrassDraw;

// The game's lit model draw (`DRAW_LIT_MODELS_ADDRESS`, gc_drawing.h) draws the models of the
// scene list `+0x8f8`, each with the point lights that reach it (cdecl: view). Its first
// instructions are `push -1; push imm32`.
typedef void (*DrawLitModelsFunction)(void *view);

static const ModConfig *grass_config;
static DrawLitModelsFunction original_draw_lit_models;

// Tuft vertices in two buffers, `TUFT_VERTICES` per tuft. One buffer holds the drawn tufts, while
// the build of the next frame fills the other.
static GrassVertex grass_vertices[VERTEX_BUFFER_COUNT][MAX_GRASS_VERTICES];
// Grass blocks of the current frame that pass the view test, nearest first.
static GrassBlock visible_blocks[MAX_BLOCKS];
// Ground cache of each block in `visible_blocks`, at the same index, or NULL when the block has no
// cache slot. Each cache holds one entry per cell of a block.
static BlockCache *visible_block_caches[MAX_BLOCKS];
_Static_assert(BLOCK_CELLS *BLOCK_CELLS == CACHE_BLOCK_CELLS, "cache cells per block");

// The tuft build runs as parallel jobs of the workers.c pool; on one thread, it took about 9 ms
// per frame on W_MISSION8 at the 880 m range. The jobs take the visible blocks in turn through
// `next_block_index`, nearest first, and each job writes its tufts to its own slice of
// `grass_vertices`. There is one job per logical processor: the pool runs one thread per
// processor but one, and the thread that waits for the jobs runs jobs too.
#define MAX_BUILD_JOBS 64        // within the 128 jobs the pool can queue

// The build of one frame that all jobs share.
typedef struct {
    const GrassView *view;
    const GroundTables *ground;
    int block_count;                       // blocks in `visible_blocks`
    volatile LONG next_block_index;        // next block that no job has taken yet
} GrassBuild;

// Profiler stages of the build jobs (profiler.c), each timed in processor ticks
// (`add_stage_ticks`).
typedef enum {
    BUILD_STAGE_BLOCK_LISTS,
    BUILD_STAGE_GROUND,
    BUILD_STAGE_FOG,
    BUILD_STAGE_LIGHT,
    BUILD_STAGE_WIND_TRACKS,
    BUILD_STAGE_TUFT,
    BUILD_STAGE_COUNT
} BuildStage;

// One build job: its slice of `grass_vertices`, and the shadow polygons and gust circles near its
// current block (grass_shadows.h, grass_wind.h).
typedef struct {
    GrassBuild *build;
    GrassVertex *vertices;        // first vertex of the slice
    int vertex_count;             // vertices written to the slice
    int vertex_limit;             // vertices the slice holds
    BlockShadows shadows;
    BlockGusts gusts;
    double busy_seconds;                            // time in `run_build_job`, for the profiler
    uint64_t stage_ticks[BUILD_STAGE_COUNT];        // processor ticks of each stage in this frame
    int stage_calls[BUILD_STAGE_COUNT];
} GrassBuildJob;

// Profiler section of each build stage.
static const ProfileSection STAGE_SECTIONS[BUILD_STAGE_COUNT] = {
    PROFILE_GRASS_STAGE_BLOCK_LISTS, PROFILE_GRASS_STAGE_GROUND,      PROFILE_GRASS_STAGE_FOG,
    PROFILE_GRASS_STAGE_LIGHT,       PROFILE_GRASS_STAGE_WIND_TRACKS, PROFILE_GRASS_STAGE_TUFT,
};

static GrassBuild grass_build;
static GrassBuildJob build_jobs[MAX_BUILD_JOBS];
// Tufts written by each build job, per vertex buffer, in job order.
static GrassVertexSlice vertex_slices[VERTEX_BUFFER_COUNT][MAX_BUILD_JOBS];
// The soft edges blend without depth writes, and where the edges of two tufts overlap, the one
// drawn last shows. The jobs take the blocks in a different order at each frame; edges drawn job
// by job would flicker on the far grass seen from close to the ground. Edges drawn block by block
// from the farthest block, but in map order inside each block, would show the 32 m blocks as
// squares on the far grass. The edge pass draws a copy of the tufts sorted from far to near
// instead, by a counting sort over `EDGE_DEPTH_BUCKETS` depth steps (`order_edge_vertices`).
#define EDGE_DEPTH_BUCKETS 4096        // fits the `uint16_t` of `quad_depth_buckets`
static GrassVertex edge_vertices[MAX_GRASS_VERTICES];
// Quad count of each depth bucket, then the first quad index of each bucket in `edge_vertices`.
static int edge_bucket_starts[EDGE_DEPTH_BUCKETS];
// Depth bucket of each quad, in the order of the job slices in `vertex_slices`.
static uint16_t quad_depth_buckets[MAX_TUFTS];
// View depth of each quad, in the same order.
static float quad_depths[MAX_TUFTS];
static int build_job_count = 1;        // set from the processor count at install
static bool is_build_ahead_on;         // builds the next frame during this one (install)

// Copies of the view, its `world_to_clip` matrix, and the ground tables that the build jobs read.
// The jobs of a build ahead run after `draw_grass` returns, when the originals would be gone.
static GrassView build_view;
static float build_world_to_clip[MATRIX_VALUES];
static GroundTables build_ground;
static int build_buffer_index;            // vertex buffer of the last started build
static int drawn_buffer_index;            // vertex buffer of the drawn tufts
static int built_vertex_count;            // vertices of the last finished build
static bool is_build_pending;             // jobs submitted and not yet waited for
static bool is_build_ready;               // a finished build ahead waits for the next draw
static double build_start_seconds;        // start of the job run, for the profiler
static uint64_t build_start_ticks;        // processor ticks at the same time


// `find_bare_level` returns the noise mix level with the share `bare_share` of the ground below
// it, interpolated in `BARE_NOISE_QUANTILES`.
static float find_bare_level(float bare_share) {
    float position = grass_clamp_unit(bare_share) * (BARE_QUANTILE_COUNT - 1);
    int low_index = (int)floorf(position);
    if (low_index >= BARE_QUANTILE_COUNT - 1)
        return BARE_NOISE_QUANTILES[BARE_QUANTILE_COUNT - 1];
    float low_level = BARE_NOISE_QUANTILES[low_index];
    float high_level = BARE_NOISE_QUANTILES[low_index + 1];
    return low_level + (high_level - low_level) * (position - (float)low_index);
}


// `find_cover_share` returns the share of the candidate tufts at the map position (`x`, `y`)
// that the bare patches leave, from 0 inside a patch to 1 outside. The share follows a smooth
// step of the noise mix around `bare_level`. Near the patch edge, the tufts then thin out and
// shrink through the threshold; a plain cut would show hard edges.
static float find_cover_share(const GrassView *view, float x, float y) {
    if (!view->has_bare_patches)
        return 1;
    float patch_level =
        grass_find_patch_noise(x / BARE_PATCH_METERS, y / BARE_PATCH_METERS, BARE_PATCH_SALT);
    float detail_level =
        grass_find_patch_noise(x / BARE_DETAIL_METERS, y / BARE_DETAIL_METERS, BARE_DETAIL_SALT);
    float level = BARE_PATCH_WEIGHT * patch_level + (1 - BARE_PATCH_WEIGHT) * detail_level;
    return grass_smooth_step(view->bare_level - BARE_EDGE_LEVEL,
                             view->bare_level + BARE_EDGE_LEVEL, level);
}


// `read_grass_settings` stores in `view` the grass range and its fade length, the candidate
// share, the factors of the tuft size, brightness, and gust sheen on seen and hidden ground, and
// the bare patch level, from the `grass_*` settings.
static void read_grass_settings(GrassView *view) {
    view->range_meters = (float)grass_config->grass_distance_meters;
    view->range_fade_meters = RANGE_FADE_SHARE * view->range_meters;
    view->candidate_share =
        (float)grass_config->grass_density_percent / PERCENT * DEFAULT_CANDIDATE_SHARE;
    view->size_scale = (float)grass_config->grass_size_percent / PERCENT;
    view->brightness_scale = (float)grass_config->grass_brightness_percent / PERCENT;
    view->gust_sheen_scale = (float)grass_config->grass_gust_sheen_percent / PERCENT;
    view->gust_sheen_fog_scale = (float)grass_config->grass_gust_sheen_fog_percent / PERCENT;
    view->is_trample_on = grass_config->is_grass_trample_on;
    view->has_bare_patches = grass_config->grass_sparsity_percent > 0;
    view->bare_level = find_bare_level((float)grass_config->grass_sparsity_percent / PERCENT);
}


// `read_grass_view` reads the scene view of `game_view` (scene_view.c) and the grass settings into
// `view`, and finds the screen right direction. Returns false when the view matrix gives no eye.
static bool read_grass_view(const void *game_view, GrassView *view) {
    if (!scene_view_read(game_view, &view->scene))
        return false;
    scene_view_find_screen_right(view->scene.world_to_clip, &view->right_x, &view->right_y);
    read_grass_settings(view);
    return true;
}


// `add_stage_ticks` adds the processor ticks since `start_ticks` and one call to `stage` of `job`.
// The stage timers run several times per tuft, and `__rdtsc` costs less to read than the
// performance counter. TODO: confirm the tick rate is the same on all processors.
static void add_stage_ticks(GrassBuildJob *job, BuildStage stage, uint64_t start_ticks) {
    job->stage_ticks[stage] += __rdtsc() - start_ticks;
    job->stage_calls[stage]++;
}


// `is_job_full` returns true when the vertex slice of `job` has no room for another tuft.
static bool is_job_full(const GrassBuildJob *job) {
    return job->vertex_limit - job->vertex_count < TUFT_VERTICES;
}


// `find_flat_distance` returns the distance on the map, without the height, from the eye to the
// map position (`x`, `y`).
static float find_flat_distance(const GrassView *view, float x, float y) {
    float eye_x_offset = x - view->scene.eye.x;
    float eye_y_offset = y - view->scene.eye.y;
    return sqrtf(eye_x_offset * eye_x_offset + eye_y_offset * eye_y_offset);
}


// `find_distance_share` returns the share of candidate tufts that grow at `distance` from the
// eye: all of them up to `FULL_DENSITY_METERS`, then a share that falls as 1 / distance.
static float find_distance_share(float distance) {
    // `find_distance_growth` makes the far tufts taller as sqrt(distance). The screen area that
    // the tufts cover then stays about the same at each distance, and the tuft count grows only
    // linearly with the grass range.
    return distance <= FULL_DENSITY_METERS ? 1 : FULL_DENSITY_METERS / distance;
}


// `find_distance_growth` returns the size factor of the tufts at `distance` from the eye: 1 up to
// `FULL_DENSITY_METERS`, then growing as the square root of the distance.
static float find_distance_growth(float distance) {
    return distance <= FULL_DENSITY_METERS ? 1 : sqrtf(distance / FULL_DENSITY_METERS);
}


// `find_max_tuft_height` returns an upper limit of the tuft heights: the tallest random height,
// scaled by the tuft size factor and the factor of the tallest size patch, and grown as at the
// grass range.
static float find_max_tuft_height(const GrassView *view) {
    float max_growth = find_distance_growth(view->range_meters);
    float max_patch_factor = 1 + SIZE_PATCH_VARIETY;
    float max_random_height = MIN_TUFT_HEIGHT + TUFT_HEIGHT_SPREAD;
    return max_random_height * view->size_scale * max_growth * max_patch_factor;
}


// `is_block_visible` returns false when the grass block with its lowest map corner at
// (`block_min_x`, `block_min_y`) can hold no visible tuft. It tests a box against the view:
// from the lowest ground height in the block up to the highest one plus the tallest tuft.
static bool is_block_visible(const GrassView *view, const GroundTables *ground, float block_min_x,
                             float block_min_y) {
    float block_side = BLOCK_METERS;
    float sample_step = block_side / (BLOCK_HEIGHT_SAMPLES - 1);
    float max_tuft_height = find_max_tuft_height(view);

    // A first box spans every ground height of the map. Most blocks lie beside or behind the
    // view and fail this test; they then skip the height samples. The samples only shrink the box.
    WorldPoint map_low_corner = {
        .x = block_min_x,
        .height = 0,
        .y = block_min_y,
    };
    WorldPoint map_high_corner = {
        .x = block_min_x + block_side,
        .height = MAX_GROUND_HEIGHT + max_tuft_height,
        .y = block_min_y + block_side,
    };
    if (!scene_view_is_box_visible(&view->scene, map_low_corner, map_high_corner))
        return false;

    // Lowest and highest ground height over a grid of samples across the block.
    float lowest = INFINITY;
    float highest = -INFINITY;
    for (int sample_y = 0; sample_y < BLOCK_HEIGHT_SAMPLES; sample_y++) {
        for (int sample_x = 0; sample_x < BLOCK_HEIGHT_SAMPLES; sample_x++) {
            float slope;
            float height =
                grass_find_ground_height(ground, block_min_x + (float)sample_x * sample_step,
                                         block_min_y + (float)sample_y * sample_step, &slope);
            lowest = fminf(lowest, height);
            highest = fmaxf(highest, height);
        }
    }

    // The height samples can miss the map cell corners between them. The margin is the rise
    // over one sample step at `SLOPE_END`, the steepest slope that still holds grass.
    float relief_margin = SLOPE_END * sample_step;
    WorldPoint low_corner = {
        .x = block_min_x,
        .height = lowest - relief_margin,
        .y = block_min_y,
    };
    WorldPoint high_corner = {
        .x = block_min_x + block_side,
        .height = highest + relief_margin + max_tuft_height,
        .y = block_min_y + block_side,
    };
    return scene_view_is_box_visible(&view->scene, low_corner, high_corner);
}


// `compare_block_distances` orders two `GrassBlock` entries for `qsort` by their flat distance
// from the eye, nearest first.
static int compare_block_distances(const void *first, const void *second) {
    float first_distance = ((const GrassBlock *)first)->flat_distance;
    float second_distance = ((const GrassBlock *)second)->flat_distance;
    return (first_distance > second_distance) - (first_distance < second_distance);
}


// All search jobs share the block search of one frame. On the game thread alone, it took
// about 0.34 ms per frame. The jobs take the block rows in turn through `next_row_index` and add
// the blocks in any order; `find_visible_blocks` sorts them afterward.
typedef struct {
    const GrassView *view;
    const GroundTables *ground;
    int first_x;        // block x range of the square around the eye
    int last_x;
    int first_y;        // block y of the first row
    int row_count;
    volatile LONG next_row_index;        // next row that no job has taken yet
    volatile LONG block_count;           // blocks found, can pass `MAX_BLOCKS`
} BlockSearch;

static BlockSearch block_search;


// `run_block_search_job` is the search job that the pool runs with `argument`, a `BlockSearch`.
// It takes the next block row that no job has taken, until no row is left, and adds the blocks of
// the row that can reach within the grass range and pass the view test to `visible_blocks`.
static void run_block_search_job(void *argument) {
    BlockSearch *search = argument;
    const GrassView *view = search->view;
    float block_side = BLOCK_METERS;
    float block_half_diagonal = CELL_HALF_DIAGONAL * block_side;
    while (true) {
        LONG row_index = InterlockedIncrement(&search->next_row_index) - 1;
        if (row_index >= search->row_count)
            return;
        int block_y = search->first_y + (int)row_index;

        // A block can reach within the range when its center lies at most half its diagonal
        // beyond it. `MAX_BLOCKS` holds the whole square at the longest grass range; the last
        // test only guards the end of `visible_blocks`.
        for (int block_x = search->first_x; block_x <= search->last_x; block_x++) {
            float block_min_x = (float)block_x * block_side;
            float block_min_y = (float)block_y * block_side;
            float center_x = block_min_x + 0.5f * block_side;
            float center_y = block_min_y + 0.5f * block_side;
            float flat_distance = find_flat_distance(view, center_x, center_y);
            bool is_in_range = flat_distance - block_half_diagonal <= view->range_meters;
            if (!is_in_range)
                continue;
            if (!is_block_visible(view, search->ground, block_min_x, block_min_y))
                continue;
            LONG block_index = InterlockedIncrement(&search->block_count) - 1;
            if (block_index >= MAX_BLOCKS)
                return;
            GrassBlock *block = &visible_blocks[block_index];
            block->block_x = block_x;
            block->block_y = block_y;
            block->flat_distance = flat_distance;
        }
    }
}


// `find_visible_blocks` fills `visible_blocks` with the grass blocks that can reach within the
// grass range and pass the view test, sorted nearest first, and returns their count. One search
// job per build job shares the block rows (`run_block_search_job`).
static int find_visible_blocks(const GrassView *view, const GroundTables *ground) {
    // Block rows of the square around the eye that holds the grass range.
    float block_side = BLOCK_METERS;
    int first_x = (int)floorf((view->scene.eye.x - view->range_meters) / block_side);
    int last_x = (int)floorf((view->scene.eye.x + view->range_meters) / block_side);
    int first_y = (int)floorf((view->scene.eye.y - view->range_meters) / block_side);
    int last_y = (int)floorf((view->scene.eye.y + view->range_meters) / block_side);
    block_search = (BlockSearch){
        .view = view,
        .ground = ground,
        .first_x = first_x,
        .last_x = last_x,
        .first_y = first_y,
        .row_count = last_y - first_y + 1,
        .next_row_index = 0,
        .block_count = 0,
    };

    // The search jobs count every block they find, also past the end of `visible_blocks`.
    double search_start = profiler_now();
    for (int job_index = 0; job_index < build_job_count; job_index++)
        workers_submit_job(run_block_search_job, &block_search);
    workers_wait_for_jobs();
    profiler_add(PROFILE_GRASS_BLOCK_JOBS, search_start);
    int block_count =
        block_search.block_count < MAX_BLOCKS ? block_search.block_count : MAX_BLOCKS;

    // With the nearest blocks first, a full vertex array would leave out only the farthest tufts.
    double sort_start = profiler_now();
    qsort(visible_blocks, (size_t)block_count, sizeof visible_blocks[0], compare_block_distances);
    profiler_add_amount(PROFILE_GRASS_BLOCK_SORT, profiler_now() - sort_start, block_count);
    return block_count;
}


// `find_tuft_size_factor` returns the size factor of a tuft that has grown to `growth_share` of
// its size. By the flat distance `flat_distance`, the distance growth enlarges far tufts and the
// range fade shrinks them to nothing at the grass range. By `eye_distance`, the near fade
// shrinks the tufts close to the eye.
static float find_tuft_size_factor(const GrassView *view, float flat_distance, float eye_distance,
                                   float growth_share) {
    float fade_start_meters = view->range_meters - view->range_fade_meters;
    float range_fade = 1 - grass_smooth_step(fade_start_meters, view->range_meters, flat_distance);
    float near_fade =
        grass_smooth_step(NEAR_FADE_START_METERS, NEAR_FADE_END_METERS, eye_distance);
    return growth_share * find_distance_growth(flat_distance) * range_fade * near_fade;
}


// `find_candidate_ground` stores in `found` the ground data of a candidate root at (`x`, `y`):
// the tile sample, the ground height, and the ground share. The ground share is the density of
// the lit ground times the slope share. It is 0 on blocked ground or ground without grass.
static void find_candidate_ground(const GroundTables *ground, float x, float y,
                                  CachedGround *found) {
    found->ground_share = 0;
    found->height = 0;
    found->sample = grass_find_ground_sample(ground, x, y);
    if (!found->sample)
        return;
    float steady_light[LIGHT_CHANNELS];
    grass_find_steady_ground_light(ground, x, y, steady_light);
    float density = grass_find_lit_ground_density(found->sample, steady_light);
    if (density <= 0 || grass_is_blocked_ground(ground, x, y))
        return;

    // The height lookup gives the slope too, and runs only for the roots that can hold grass.
    float slope;
    found->height = grass_find_ground_height(ground, x, y, &slope);
    float slope_share = 1 - grass_smooth_step(SLOPE_START, SLOPE_END, slope);
    found->ground_share = density * slope_share;
}


// `add_cell_tufts` writes the tufts of the grass cell (`cell_x`, `cell_y`) to the vertex slice of
// `job`, after its vertices and up to its end, and returns the vertex count it wrote. `cache` is
// the ground cache of the block, or NULL for a block without one, and holds the cell at
// `cell_index`.
static int add_cell_tufts(const GrassView *view, const GroundTables *ground, GrassBuildJob *job,
                          BlockCache *cache, int cell_index, int cell_x, int cell_y,
                          float block_max_share) {
    GrassVertex *vertices = &job->vertices[job->vertex_count];
    int free_vertex_count = job->vertex_limit - job->vertex_count;

    // No root in the block lies nearer the eye than the block point nearest to it, and the
    // distance share does not rise with the distance. With a ground share of at most 1, no
    // threshold in the block passes `block_max_share`. When the first candidate ranks at or past
    // it, the later candidates rank higher and cannot grow either; the cell distance test below
    // is then skipped.
    uint32_t first_random_state = hash_cell(cell_x, cell_y, 0);
    float first_rank = grass_next_random(&first_random_state) / TUFTS_PER_CELL;
    if (first_rank >= block_max_share)
        return 0;

    // The cell point nearest the eye has the highest distance share of the cell. A cell wholly
    // beyond the grass range holds no tufts.
    float center_x = ((float)cell_x + 0.5f) * GRASS_CELL_METERS;
    float center_y = ((float)cell_y + 0.5f) * GRASS_CELL_METERS;
    float nearest_distance =
        find_flat_distance(view, center_x, center_y) - CELL_HALF_DIAGONAL * GRASS_CELL_METERS;
    if (nearest_distance > view->range_meters)
        return 0;
    float max_share = find_distance_share(fmaxf(nearest_distance, 0)) * view->candidate_share;

    // Candidate `tuft_index` draws its rank from `tuft_index` / `TUFTS_PER_CELL` up to the lowest
    // rank of the next candidate. The ranks then rise with the index, and the loop stops at the
    // first candidate that could not grow; in far cells, it skips most candidates.
    int vertex_count = 0;
    for (int tuft_index = 0; tuft_index < TUFTS_PER_CELL; tuft_index++) {
        float lowest_rank = (float)tuft_index / TUFTS_PER_CELL;
        if (lowest_rank >= max_share || free_vertex_count - vertex_count < TUFT_VERTICES)
            break;
        uint32_t random_state = hash_cell(cell_x, cell_y, (uint32_t)tuft_index);
        float rank = ((float)tuft_index + grass_next_random(&random_state)) / TUFTS_PER_CELL;
        // The ground share is at most 1. A rank at or past `max_share` would fail the ground share
        // test below, and so would the higher ranks of the later candidates.
        if (rank >= max_share)
            break;
        WorldPoint root = {
            .x = ((float)cell_x + grass_next_random(&random_state)) * GRASS_CELL_METERS,
            .y = ((float)cell_y + grass_next_random(&random_state)) * GRASS_CELL_METERS,
        };
        // The first candidates of a cached block compute their ground data once and keep it in
        // the cache (grass_cache.h). The test with the highest distance share of the cell skips
        // the threshold for most candidates that cannot grow.
        bool is_cached = cache && tuft_index < CACHED_CANDIDATES_PER_CELL;
        CachedGround uncached_ground;
        CachedGround *candidate_ground = &uncached_ground;
        if (is_cached)
            candidate_ground = &cache->grounds[cell_index][tuft_index];
        if (!is_cached || !grass_is_cached_ground_known(candidate_ground)) {
            uint64_t ground_start = __rdtsc();
            find_candidate_ground(ground, root.x, root.y, candidate_ground);
            add_stage_ticks(job, BUILD_STAGE_GROUND, ground_start);
        }
        const GroundSample *sample = candidate_ground->sample;
        float ground_share = candidate_ground->ground_share;
        if (!sample || rank >= max_share * ground_share)
            continue;
        // The fog light changes during a mission, and the test stays out of the ground cache. No
        // tuft grows on unexplored ground.
        uint64_t fog_start = __rdtsc();
        float fog_light = fog_find_light_factor(root.x, root.y);
        add_stage_ticks(job, BUILD_STAGE_FOG, fog_start);
        if (fog_light <= 0)
            continue;

        // Threshold at the root: the distance share times the ground share, the bare patch cover
        // share, and the candidate share. The distance share follows the flat distance from the
        // eye. With the eye distance, a raised camera would see thinner grass than a low one.
        root.height = candidate_ground->height;
        float flat_distance = find_flat_distance(view, root.x, root.y);
        float cover_share = find_cover_share(view, root.x, root.y);
        float threshold = find_distance_share(flat_distance) * ground_share * cover_share *
                          view->candidate_share;
        if (rank >= threshold)
            continue;

        // A tuft grows from nothing to full size while its threshold rises the growth margin past
        // its rank. With a plain cut at the threshold, tufts would pop in and out as the eye
        // moves. Like the threshold, the margin scales with the candidate share; otherwise, a
        // lower `grass_density` would make the tufts grow in over a longer distance.
        float growth_margin = GROW_MARGIN * view->candidate_share;
        float growth_share = grass_clamp_unit((threshold - rank) / growth_margin);
        float eye_distance = scene_view_find_distance(view->scene.eye, root);
        float size_factor = find_tuft_size_factor(view, flat_distance, eye_distance, growth_share);
        if (size_factor < MIN_SIZE_FACTOR)
            continue;

        // Unlike the density, the tuft color follows the cloud level and `FLASH_LIGHT_SHARE` of
        // the added light. `grass_add_tuft` darkens the pieces that stand inside a unit shadow.
        uint64_t light_start = __rdtsc();
        float light[LIGHT_CHANNELS];
        grass_find_ground_light(ground, root.x, root.y, FLASH_LIGHT_SHARE, light);
        add_stage_ticks(job, BUILD_STAGE_LIGHT, light_start);
        // The fog of war darkens the lightmap of the drawn ground (fog_of_war.c). Without the same
        // factor, the tufts would stay bright on the dark edges and the half-lit unseen ground.
        for (int channel = 0; channel < LIGHT_CHANNELS; channel++)
            light[channel] *= fog_light;

        // Gust strength, downwash push, and track state at the root. With `grass_trample` off, no
        // tuft is trampled.
        uint64_t wind_start = __rdtsc();
        RootWind root_wind = {
            .gust = grass_find_gust(&view->wind, &job->gusts, root.x, root.y),
            .downwash = grass_find_downwash(&view->wind, root.x, root.y),
        };
        TrampledGrass trampled;
        bool is_trampled = view->is_trample_on &&
                           grass_find_trampled(root.x, root.y, view->game_seconds, &trampled);
        add_stage_ticks(job, BUILD_STAGE_WIND_TRACKS, wind_start);
        uint64_t tuft_start = __rdtsc();
        vertex_count +=
            grass_add_tuft(view, sample, light, root, &random_state, size_factor, &root_wind,
                           is_trampled ? &trampled : NULL, ground, &job->shadows,
                           &vertices[vertex_count], free_vertex_count - vertex_count);
        add_stage_ticks(job, BUILD_STAGE_TUFT, tuft_start);
    }
    return vertex_count;
}


// `add_block_tufts` adds the tufts of the cells in `block` to the vertex slice of `job`, and
// stops when the slice is full. `cache` is the ground cache of the block, or NULL.
static void add_block_tufts(const GrassView *view, const GroundTables *ground, GrassBuildJob *job,
                            const GrassBlock *block, BlockCache *cache) {
    // Without the block list, each tuft would be tested against every shadow polygon of the frame.
    float block_min_x = (float)block->block_x * BLOCK_METERS;
    float block_min_y = (float)block->block_y * BLOCK_METERS;
    uint64_t lists_start = __rdtsc();
    grass_pick_block_shadows(&job->shadows, block_min_x, block_min_y, BLOCK_METERS);
    grass_pick_block_gusts(&view->wind, &job->gusts, block_min_x, block_min_y, BLOCK_METERS);
    add_stage_ticks(job, BUILD_STAGE_BLOCK_LISTS, lists_start);

    // Highest threshold in the block, at the block point nearest the eye (`add_cell_tufts`).
    float nearest_x = fminf(fmaxf(view->scene.eye.x, block_min_x), block_min_x + BLOCK_METERS);
    float nearest_y = fminf(fmaxf(view->scene.eye.y, block_min_y), block_min_y + BLOCK_METERS);
    float block_distance = find_flat_distance(view, nearest_x, nearest_y);
    float block_max_share = find_distance_share(block_distance) * view->candidate_share;

    // The cache holds the cells of the block row by row, from its lowest map corner.
    int first_cell_x = block->block_x * BLOCK_CELLS;
    int first_cell_y = block->block_y * BLOCK_CELLS;
    for (int cell_y = first_cell_y; cell_y < first_cell_y + BLOCK_CELLS; cell_y++) {
        for (int cell_x = first_cell_x; cell_x < first_cell_x + BLOCK_CELLS; cell_x++) {
            int cell_index = (cell_y - first_cell_y) * BLOCK_CELLS + cell_x - first_cell_x;
            job->vertex_count += add_cell_tufts(view, ground, job, cache, cell_index, cell_x,
                                                cell_y, block_max_share);
            if (is_job_full(job))
                return;
        }
    }
}


// `run_build_job` is the build job that the pool runs with `argument`, a `GrassBuildJob`. It
// takes the next visible block that no job has taken, until no block is left or its slice is full.
static void run_build_job(void *argument) {
    GrassBuildJob *job = argument;
    GrassBuild *build = job->build;
    double busy_start = profiler_now();
    while (!is_job_full(job)) {
        LONG block_index = InterlockedIncrement(&build->next_block_index) - 1;
        if (block_index >= build->block_count)
            break;
        add_block_tufts(build->view, build->ground, job, &visible_blocks[block_index],
                        visible_block_caches[block_index]);
    }
    job->busy_seconds = profiler_now() - busy_start;
}


// `start_build` finds the visible grass blocks of `frame_view`, and submits the build jobs that
// fill the vertex buffer `buffer_index` of `grass_vertices` with their tufts. The jobs fill their
// slices of the buffer in parallel, nearest block first; `finish_build` waits for them.
static void start_build(const GrassView *frame_view, const GroundTables *frame_ground,
                        int buffer_index) {
    build_view = *frame_view;
    memcpy(build_world_to_clip, frame_view->scene.world_to_clip, sizeof build_world_to_clip);
    build_view.scene.world_to_clip = build_world_to_clip;
    build_ground = *frame_ground;
    build_buffer_index = buffer_index;
    const GrassView *view = &build_view;
    const GroundTables *ground = &build_ground;
    double blocks_start = profiler_now();
    int block_count = find_visible_blocks(view, ground);

    // `grass_find_block_cache` takes no lock and runs before the jobs start. The nearest blocks
    // get the cache slots first; with more visible blocks than slots, the farthest ones go
    // uncached.
    double cache_start = profiler_now();
    grass_start_cache_frame(grass_read_ground_version());
    for (int block_index = 0; block_index < block_count; block_index++) {
        const GrassBlock *block = &visible_blocks[block_index];
        visible_block_caches[block_index] = grass_find_block_cache(block->block_x, block->block_y);
    }
    profiler_add(PROFILE_GRASS_CACHE_LOOKUP, cache_start);
    grass_build = (GrassBuild){
        .view = view,
        .ground = ground,
        .block_count = block_count,
        .next_block_index = 0,
    };
    profiler_add(PROFILE_GRASS_BLOCKS, blocks_start);

    // Each job gets an equal slice of the vertex buffer.
    build_start_seconds = profiler_now();
    build_start_ticks = __rdtsc();
    for (int job_index = 0; job_index < build_job_count; job_index++) {
        GrassBuildJob *job = &build_jobs[job_index];
        job->build = &grass_build;
        job->vertex_limit = MAX_GRASS_VERTICES / build_job_count;
        job->vertices = &grass_vertices[buffer_index][job_index * job->vertex_limit];
        job->vertex_count = 0;
        job->busy_seconds = 0;
        memset(job->stage_ticks, 0, sizeof job->stage_ticks);
        memset(job->stage_calls, 0, sizeof job->stage_calls);
        workers_submit_job(run_build_job, job);
    }
    is_build_pending = true;
}


// `finish_build` waits for the jobs of `start_build`, stores the filled part of each job slice in
// `vertex_slices`, and the vertex count in `built_vertex_count`.
static void finish_build(void) {
    workers_wait_for_jobs();
    is_build_pending = false;

    // Profiler sums over the jobs. The ticks over the build time give the tick rate
    // that turns the stage ticks into seconds.
    double build_seconds = profiler_now() - build_start_seconds;
    double ticks_per_second = (double)(__rdtsc() - build_start_ticks) / build_seconds;
    profiler_add(PROFILE_GRASS_BUILD, build_start_seconds);
    double busy_seconds = 0;
    for (int job_index = 0; job_index < build_job_count; job_index++)
        busy_seconds += build_jobs[job_index].busy_seconds;
    profiler_add_amount(PROFILE_GRASS_JOB_BUSY, busy_seconds, build_job_count);
    for (int stage = 0; stage < BUILD_STAGE_COUNT; stage++) {
        uint64_t stage_ticks = 0;
        int stage_calls = 0;
        for (int job_index = 0; job_index < build_job_count; job_index++) {
            stage_ticks += build_jobs[job_index].stage_ticks[stage];
            stage_calls += build_jobs[job_index].stage_calls[stage];
        }
        profiler_add_amount(STAGE_SECTIONS[stage], (double)stage_ticks / ticks_per_second,
                            stage_calls);
    }

    // The slices are drawn where the jobs wrote them, with gaps between them. Moving them
    // together took about 0.14 ms per frame.
    int vertex_count = 0;
    for (int job_index = 0; job_index < build_job_count; job_index++) {
        GrassBuildJob *job = &build_jobs[job_index];
        vertex_slices[build_buffer_index][job_index] = (GrassVertexSlice){
            .vertices = job->vertices,
            .vertex_count = job->vertex_count,
        };
        vertex_count += job->vertex_count;
    }
    // The tuft section counts the tufts as its calls, with no time.
    profiler_add_amount(PROFILE_GRASS_TUFTS, 0, vertex_count / TUFT_VERTICES);
    built_vertex_count = vertex_count;
}


// `grass_finish_build` waits for a pending build ahead. The next `draw_grass` then draws it.
// Without one, the next draw builds its own tufts.
void grass_finish_build(void) {
    if (!is_build_pending) {
        is_build_ready = false;
        return;
    }
    double wait_start = profiler_now();
    finish_build();
    profiler_add(PROFILE_GRASS_BUILD_WAIT, wait_start);
    is_build_ready = true;
}


static GrassDrawStyle make_draw_style(const GrassDraw *draw) {
    return (GrassDrawStyle){
        .scene = &draw->scene,
        .fog_color = draw->is_fog_color_known ? &draw->fog_color : NULL,
        .is_soft_edged = grass_config->is_grass_soft_edges_on,
        .edge_softness = (float)grass_config->grass_edge_softness_percent / PERCENT,
        .is_trilinear = grass_config->is_grass_trilinear_on,
        .mip_bias = grass_config->grass_mip_bias,
    };
}


// `draw_grass` draws the tufts in `game_view`, the view of the scene draw, stores in `draw` what
// the soft edge pass needs, and returns false when it drew no tufts. After a map load or a change
// of the terrain object, it first averages the tile textures again.
static bool draw_grass(const void *game_view, GrassDraw *draw) {
    double setup_start = profiler_now();
    IDirect3DDevice7 *device = scene_view_find_device();
    GroundTables ground;
    if (!device || !grass_read_ground_tables(&ground))
        return false;
    grass_prepare_ground_samples(&ground);

    // The game frees all its textures at a mission load (0x429940), and a texture kept from
    // before would be invalid. `game_textures_get` keeps the texture until that deletion, and
    // then loads it again (game_textures.h).
    static KeptTexture kept_grass_texture;
    void *texture = game_textures_get(&kept_grass_texture, GRASS_TEXTURE_PATH);
    if (!texture)
        return false;

    GrassView view;
    if (!read_grass_view(game_view, &view))
        return false;
    // While the grass draws, the color table pointer (`[0x6ade00]`) can point at the gray-mode
    // table (settings `+0x6c0`). That table keeps the levels unchanged. The terrain draw uses the
    // world table (`+0x5c0`); it multiplies the levels by about 3, up to 255. With the
    // gray-mode table, the grass would stay dark on dark maps and turn too bright on bright ones.
    view.scene.color_table = ground.world_color_table;
    // Without bump mapping, the terrain draw does not multiply the ground by the bump texture.
    view.bump_level = ground.is_bump_on ? grass_read_bump_texture_level() : 1;
    grass_read_wind(&view.wind, (float)grass_config->grass_wind_percent / PERCENT);
    view.game_seconds = (float)gc_get_game_clock();
    profiler_add(PROFILE_GRASS_SETUP, setup_start);

    // The tufts of a build ahead were picked with the view of the frame before. The device
    // transforms them with the camera of this frame, and they stay in place when the camera
    // moves. Without a finished build ahead, as at the first frame, this frame builds and waits.
    // With the build ahead on, the jobs of the next frame then start with this view.
    if (!is_build_ahead_on || !is_build_ready) {
        start_build(&view, &ground, 1 - drawn_buffer_index);
        finish_build();
    }
    is_build_ready = false;
    drawn_buffer_index = build_buffer_index;
    int vertex_count = built_vertex_count;
    if (is_build_ahead_on)
        start_build(&view, &ground, 1 - drawn_buffer_index);
    if (vertex_count == 0)
        return false;
    *draw = (GrassDraw){
        .device = device,
        .texture = texture,
        .scene = view.scene,
        .fog_color = view.scene.fog_color,
        .is_fog_color_known = view.scene.is_fog_color_known,
    };
    GrassDrawStyle style = make_draw_style(draw);
    double draw_start = profiler_now();
    grass_draw_vertices(device, texture, &style, vertex_slices[drawn_buffer_index],
                        build_job_count);
    profiler_add(PROFILE_GRASS_DRAW, draw_start);
    return true;
}


// `find_quad_depth` returns the view depth of a tuft quad: the clip w of the quad center, through
// the `world_to_clip` matrix of the drawn frame.
static float find_quad_depth(const GrassVertex *quad, const float *world_to_clip) {
    WorldPoint center = {0};
    for (int vertex_index = 0; vertex_index < TUFT_VERTICES; vertex_index++) {
        center.x += quad[vertex_index].x;
        center.height += quad[vertex_index].height;
        center.y += quad[vertex_index].y;
    }
    center.x /= TUFT_VERTICES;
    center.height /= TUFT_VERTICES;
    center.y /= TUFT_VERTICES;
    // A tuft built with the camera of the frame before can lie behind this camera. Its negative
    // depth would give a negative bucket index in `count_depth_buckets`.
    return fmaxf(scene_view_find_clip_point(world_to_clip, center).w, 0);
}


// `store_quad_depths` stores the depth of each drawn tuft quad in `vertex_slices`, through
// `world_to_clip`, to `quad_depths`. It writes the quad count to `*quad_count`, and returns the
// largest quad depth.
static float store_quad_depths(const float *world_to_clip, int *quad_count) {
    float max_depth = 0;
    int count = 0;
    for (int job_index = 0; job_index < build_job_count; job_index++) {
        const GrassVertexSlice *slice = &vertex_slices[drawn_buffer_index][job_index];
        for (int first_index = 0; first_index < slice->vertex_count;
             first_index += TUFT_VERTICES) {
            float depth = find_quad_depth(&slice->vertices[first_index], world_to_clip);
            quad_depths[count] = depth;
            max_depth = fmaxf(max_depth, depth);
            count++;
        }
    }
    *quad_count = count;
    return max_depth;
}


// `count_depth_buckets` stores the depth bucket of each of the first `quad_count` quads in
// `quad_depths` to `quad_depth_buckets`, and counts the quads of each bucket in
// `edge_bucket_starts`. The buckets split the depths from 0 to `max_depth` evenly.
static void count_depth_buckets(int quad_count, float max_depth) {
    memset(edge_bucket_starts, 0, sizeof edge_bucket_starts);
    // When all quads lie at depth 0, they all go to bucket 0; a division by `max_depth` would
    // give no valid bucket index.
    float bucket_scale = max_depth > 0 ? (EDGE_DEPTH_BUCKETS - 1) / max_depth : 0;
    for (int quad_index = 0; quad_index < quad_count; quad_index++) {
        int bucket_index = (int)(quad_depths[quad_index] * bucket_scale);
        quad_depth_buckets[quad_index] = (uint16_t)bucket_index;
        edge_bucket_starts[bucket_index]++;
    }
}


// `order_edge_vertices` copies the drawn tuft quads of `vertex_slices` to `edge_vertices`, sorted
// from the farthest depth bucket to the nearest as seen from the camera of `scene`, and returns
// the copy as one slice. Inside a bucket, the quads keep the order of the job slices.
static GrassVertexSlice order_edge_vertices(const SceneView *scene) {
    int quad_count;
    float max_depth = store_quad_depths(scene->world_to_clip, &quad_count);
    count_depth_buckets(quad_count, max_depth);

    // The bucket counts become the first quad index of each bucket, the farthest bucket first.
    int next_quad_index = 0;
    for (int bucket_index = EDGE_DEPTH_BUCKETS - 1; bucket_index >= 0; bucket_index--) {
        int bucket_quad_count = edge_bucket_starts[bucket_index];
        edge_bucket_starts[bucket_index] = next_quad_index;
        next_quad_index += bucket_quad_count;
    }

    // Each quad goes to the next free place of its bucket.
    int quad_index = 0;
    size_t quad_bytes = TUFT_VERTICES * sizeof edge_vertices[0];
    for (int job_index = 0; job_index < build_job_count; job_index++) {
        const GrassVertexSlice *slice = &vertex_slices[drawn_buffer_index][job_index];
        for (int first_index = 0; first_index < slice->vertex_count;
             first_index += TUFT_VERTICES) {
            int bucket_index = quad_depth_buckets[quad_index];
            int target_quad_index = edge_bucket_starts[bucket_index];
            edge_bucket_starts[bucket_index]++;
            memcpy(&edge_vertices[target_quad_index * TUFT_VERTICES],
                   &slice->vertices[first_index], quad_bytes);
            quad_index++;
        }
    }
    return (GrassVertexSlice){
        .vertices = edge_vertices,
        .vertex_count = quad_count * TUFT_VERTICES,
    };
}


// `hook_draw_lit_models` draws the grass while the `grass` setting is on, then the detailed trees,
// the procedural trees (procedural_tree_draw.c), and the lit models, and then, with the
// `grass_soft_edges` setting on, the soft tuft edges. At this point of the scene draw, the terrain
// is already drawn, and the unit shadows of the frame are still to come; the grass tests the
// shadows of the last frame. The terrain grid copy is taken even while the grass is off
// (grass_ground.h).
static void hook_draw_lit_models(void *view) {
    // A pending build ahead is finished first. Its jobs read the shadows that
    // `grass_start_shadow_frame` replaces; otherwise, they could read them during the replacement.
    if (is_build_pending)
        grass_finish_build();
    double profile_start = profiler_now();
    grass_start_shadow_frame();
    grass_prepare_terrain_grid_copy();
    profiler_add(PROFILE_GRASS_SETUP, profile_start);
    GrassDraw draw;
    bool is_drawn = grass_config->is_grass_on && draw_grass(view, &draw);
    profiler_add(PROFILE_GRASS, profile_start);

    // With the `detailed_trees` setting on, `trees_draw` (trees.c) draws the trees and takes
    // their models out of the static model list. Called after the game's draw below, it would
    // leave the game's tree models drawn as well.
    profile_start = profiler_now();
    trees_draw(view, grass_config);
    profiler_add(PROFILE_TREES, profile_start);
    // The procedural tree list is empty unless the map load planted trees.
    profile_start = profiler_now();
    trees_draw_procedural_trees(view, grass_config);
    profiler_add(PROFILE_PROCEDURAL_TREES, profile_start);

    // With the `fog_of_war` setting on, the static models are darkened by the fog light, and the
    // buildings on unexplored ground are left out (fog_of_war.c). The fog of war changes the
    // models here because this hook is the only one of the lit model draw.
    profile_start = profiler_now();
    fog_draw_dimmed_static_models(original_draw_lit_models, view);
    profiler_add(PROFILE_STATIC_MODELS, profile_start);

    // The soft edges write no depth. Drawn before the models, they would vanish where a model
    // behind the grass is drawn over them; drawn after, they blend over the models.
    profile_start = profiler_now();
    if (is_drawn && grass_config->is_grass_soft_edges_on) {
        double sort_start = profiler_now();
        GrassVertexSlice edge_slice = order_edge_vertices(&draw.scene);
        profiler_add(PROFILE_EDGE_SORT, sort_start);
        GrassDrawStyle style = make_draw_style(&draw);
        grass_draw_soft_edges(draw.device, draw.texture, &style, &edge_slice, 1);
    }
    profiler_add(PROFILE_GRASS_EDGES, profile_start);
}


// `grass_note_map_loaded` makes the next grass draw average the tile textures and the bump
// texture of the map file `map_name`, and clears the unit tracks of the last map. It waits for
// a pending build ahead and drops it; those tufts would stand on the ground of the last map.
void grass_note_map_loaded(const char *map_name) {
    grass_finish_build();
    is_build_ready = false;
    grass_note_ground_map_loaded(map_name);
    grass_clear_trample_grid();
}


// `grass_install_hook` hooks the lit model draw of the scene and the shadow part draw. The lit
// model hook draws the grass first, and the shadow part hook records the unit shadows. The hook
// reads the `grass` setting from `config` at each frame.
void grass_install_hook(InstallHookFunction install_hook, const ModConfig *config) {
    grass_config = config;

    // One build job per logical processor, at most `MAX_BUILD_JOBS`. On W_MISSION8, the build
    // took 1.23 ms with these jobs and 1.34 ms with one job per physical core.
    int processor_count = workers_get_processor_count();
    build_job_count = processor_count < MAX_BUILD_JOBS ? processor_count : MAX_BUILD_JOBS;
    // With one logical processor, the worker pool has no threads, and `workers_wait_for_jobs` at
    // the frame end would run every build job. The build ahead would then add a frame of lag for
    // no gain. On W_MISSION8, the build ahead lowered the frame time from 8.99 to 8.20 ms.
    is_build_ahead_on = processor_count > 1;
    mod_write_log("grass: build one frame ahead %s (%d logical processors)",
                  is_build_ahead_on ? "on" : "off", processor_count);

    // Hooks of the lit model draw and the shadow part draw.
    original_draw_lit_models = install_hook(DRAW_LIT_MODELS_ADDRESS, DRAW_LIT_MODELS_STOLEN_BYTES,
                                            (const void *)hook_draw_lit_models);
    if (!original_draw_lit_models)
        mod_write_log("grass: hook of the model draw failed: no grass");
    grass_install_shadow_capture_hook(install_hook);
}
