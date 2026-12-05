#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <windows.h>
#include <d3d.h>

#include "fast_math.h"
#include "grass_random.h"
#include "grass_tuft.h"
#include "fog_of_war.h"

#define MIN_TUFT_WIDTH_RATIO 1.0f        // tuft width divided by its height
#define TUFT_WIDTH_RATIO_SPREAD 0.4f
#define ROOT_SINK_METERS 0.15f        // base depth below the ground. TODO: confirm why
#define ROOT_SHADE 0.8f               // color factor at the tuft base
#define TIP_SHADE 1.1f                // color factor at the tuft top
#define MIN_BRIGHTNESS 0.85f          // random color factor of each tuft
#define BRIGHTNESS_SPREAD 0.3f
#define MIRROR_CHANCE 0.5f        // share of tufts with the texture flipped sideways

// Texture and color values. The texture v range stays just inside the edges; at exactly 0 and
// 1, filtering could blend in texels from the opposite edge (TODO: confirm).
#define TEXTURE_TOP_V 0.01f
#define TEXTURE_BOTTOM_V 0.99f
// Direct3D transforms the world-space vertices and clips the tufts at the view edges.
// `build_world_vertex` keeps the vertices inside the view widened `GUARD_BAND_FACTOR` times
// around its center. If each tuft with a vertex past the screen edges were dropped, large tufts
// would pop at the edges.
#define GUARD_BAND_FACTOR 2.0f
// `D3DTOP_MODULATE2X` draws twice the texture color times the vertex color; the tint is halved
// to make up for it.
#define MODULATE_2X_SCALE 0.5f
// Mean color levels of the W_WEEDS_02 pixels that pass the alpha test, (125, 137, 130) out of
// 255. The tint divides each channel by its level; otherwise, the tufts would take the green of
// the texture instead of the ground hue.
#define GRASS_TEXTURE_RED 0.49f
#define GRASS_TEXTURE_GREEN 0.54f
#define GRASS_TEXTURE_BLUE 0.51f
// Light factor of a tuft inside a unit shadow. The game blends each shadow polygon over the
// ground at alpha 0.5: the shadow part draw (0x450550) sets the vertex alpha, and renderer slot
// 26 the blend. TODO: confirm the shadow texture color.
#define UNIT_SHADOW_SHADE 0.5f

// Lean of the tuft top, as its flat move per tuft height: a steady lean, the gust lean at full
// gust strength and 100 % `grass_wind`, and a flutter of `FLUTTER_HERTZ`. Outside gusts, the
// flutter keeps `CALM_FLUTTER_SHARE` of its lean. The `grass_wind` setting scales only the gust
// lean. In a full gust at 100 % `grass_wind` or more, the
// brightness rises by `ROOT_GUST_SHEEN` at the base and `TIP_GUST_SHEEN` at the top. The
// `grass_gust_sheen` setting scales both rises on seen ground, and `grass_gust_sheen_fog` on
// ground that the fog of war hides; neither scales the sheen of trampled tufts.
#define STEADY_LEAN 0.03f
#define GUST_LEAN 0.3f
// At a dropship downwash push of 1, the tuft top leans by `DOWNWASH_LEAN`, twice the gust lean at
// full gust strength and 100 % `grass_wind`. The `grass_wind` setting leaves this lean alone, and
// `dropship_downwash` scales the push. The value is a first guess. TODO: confirm the look.
// STALE: now 2.4, 8 times the full gust lean
#define DOWNWASH_LEAN 2.4f
// STALE: the downwash lean now reaches 4.8 at a push of 2
// WHY: the downwash lean alone reaches 2.4 at a push of 2; past about 1.4, the second-order top
// lowering below would put the top under the root. At 1.2, the top keeps 28% of the tuft height.
#define MAX_TUFT_LEAN 1.2f
#define FLUTTER_LEAN 0.02f
#define CALM_FLUTTER_SHARE 0.3f
#define ROOT_GUST_SHEEN 0.2f
#define TIP_GUST_SHEEN 0.5f

// A tuft that a unit drove over leans toward the unit travel, turned by up to
// `FLAT_DIRECTION_SPREAD` radians to either side; otherwise, the tufts of a track would all lie
// alike. Fully bent (a flat share of 1, grass_trample.c), it lies at `FLAT_LEAN_RADIANS`
// (70 degrees) from upright, its top is `FLAT_TIP_SHEEN` brighter, and the wind moves it
// `FLAT_SWAY_SHARE` as much as a standing tuft. In between, these changes scale with the flat
// share. These values are first guesses.
#define FLAT_LEAN_RADIANS 1.22f
#define FLAT_DIRECTION_SPREAD 0.35f
#define FLAT_TIP_SHEEN 0.22f
#define FLAT_SWAY_SHARE 0.25f
#define FLAT_ROOT_LIFT_METERS 0.1f        // root height above the ground at a flat share of 1

// Color variety: the hue patches and the shade patches have the sizes `*_PATCH_METERS`, and the
// `*_VARIETY` values are the largest changes, as shares of each ground color channel. The
// variety values are first guesses.
#define HUE_PATCH_METERS 28.0f
#define SHADE_PATCH_METERS 9.0f
#define RED_HUE_VARIETY 0.14f
#define GREEN_HUE_VARIETY 0.035f
#define BLUE_HUE_VARIETY (-0.115f)
#define SHADE_VARIETY 0.12f
#define HUE_SALT 0x51ed27u        // hash salts of the two noises; any values
#define SHADE_SALT 0xa54ff5u
// Size patches of `SIZE_PATCH_METERS` scale the tuft heights by up to `SIZE_PATCH_VARIETY`
// (grass_tuft.h) either way. With the random height of each tuft alone, every area would show
// the same mix of sizes. These values are first guesses.
#define SIZE_PATCH_METERS 18.0f
#define SIZE_SALT 0x3c6ef3u        // hash salt of the size noise; any value


// `vary_ground_color` stores in `varied` the color of `sample`, shifted by two fixed patterns at
// the map position (`x`, `y`): large patches that are warmer and yellower or cooler and greener,
// and smaller patches that are a little lighter or darker.
static void vary_ground_color(const GroundSample *sample, float x, float y, GroundSample *varied) {
    // Both noises have a mean of 0.5, and the color factors built from them a mean of 1. Over
    // the map, the mean tuft color then stays the ground color.
    float hue_level = grass_find_patch_noise(x / HUE_PATCH_METERS, y / HUE_PATCH_METERS, HUE_SALT);
    float shade_level =
        grass_find_patch_noise(x / SHADE_PATCH_METERS, y / SHADE_PATCH_METERS, SHADE_SALT);
    float hue = 2 * hue_level - 1;
    float shade_factor = 1 + SHADE_VARIETY * (2 * shade_level - 1);
    *varied = *sample;
    varied->red = sample->red * (1 + RED_HUE_VARIETY * hue) * shade_factor;
    varied->green = sample->green * (1 + GREEN_HUE_VARIETY * hue) * shade_factor;
    varied->blue = sample->blue * (1 + BLUE_HUE_VARIETY * hue) * shade_factor;
}


// `build_world_vertex` stores `point` in a world-space vertex with the color `diffuse`, the
// texture coordinates `u` and `v`, and the fog for its distance, like the game's polygon
// pipeline. Returns false when the point lies outside the view with its sides widened by
// `GUARD_BAND_FACTOR`.
static bool build_world_vertex(const GrassView *view, WorldPoint point, D3DCOLOR diffuse, float u,
                               float v, GrassVertex *vertex) {
    const SceneView *scene = &view->scene;
    ClipPoint clip = scene_view_find_clip_point(scene->world_to_clip, point);
    float clip_x = clip.x;
    float clip_y = clip.y;
    float clip_z = clip.z;
    float clip_w = clip.w;
    float guard_w = GUARD_BAND_FACTOR * clip_w;
    bool is_inside_x = clip_x >= -guard_w && clip_x <= guard_w;
    bool is_inside_y = clip_y >= -guard_w && clip_y <= guard_w;
    bool is_outside_z = clip_z <= 0 || clip_z >= clip_w;
    if (is_outside_z || !is_inside_x || !is_inside_y)
        return false;

    // The device projects the world point at the draw. The fog level comes from the clip `w`, as
    // in the game's projection.
    vertex->x = point.x;
    vertex->height = point.height;
    vertex->y = point.y;
    long fog_level = lrintf(scene->fog_scale * clip_w);
    vertex->specular = scene->fog_table[fog_level > LAST_FOG_LEVEL ? LAST_FOG_LEVEL : fog_level];
    vertex->diffuse = diffuse;
    vertex->u = u;
    vertex->v = v;
    return true;
}


// `find_sheen_scale` returns the gust sheen factor at the map position (`x`, `y`), blended from
// the factor of hidden ground to the factor of seen ground by the seen level there. With equal
// factors, it skips the seen level lookup; the lookup would otherwise cost time on each tuft.
static float find_sheen_scale(const GrassView *view, float x, float y) {
    if (view->gust_sheen_fog_scale == view->gust_sheen_scale)
        return view->gust_sheen_scale;
    float seen_share = fog_find_shown_seen_share(x, y);
    return view->gust_sheen_fog_scale +
           (view->gust_sheen_scale - view->gust_sheen_fog_scale) * seen_share;
}


// `make_tint_level` returns the vertex color byte of one channel: the ground level
// `ground_level`, lit by `light_level` like the terrain, divided by the mean texture level
// `texture_level`, and times the gust sheen factor `sheen_factor`, the bump texture level, and
// the `grass_brightness` share. The levels range from 0 to 1.
static uint8_t make_tint_level(const GrassView *view, float ground_level, float light_level,
                               float sheen_factor, float texture_level) {
    // The terrain draw passes the light through the color table, and the tint does the same. The
    // gust sheen multiplies the table result. The table input is limited to 1, and bright light
    // times the tip shade already reaches that limit; a sheen applied before the table would not
    // show there.
    float table_level =
        (float)scene_view_convert_color_level(&view->scene, light_level) / MAX_COLOR_LEVEL;
    float lit_level = table_level * sheen_factor;
    // With bump mapping on, the terrain draw multiplies the ground by the bump texture in stage 1
    // (docs/game/drawing.md, "Slot 29"), on average by its mean level.
    float match_factor = view->bump_level * view->brightness_scale;
    float tint = ground_level * lit_level * match_factor * MODULATE_2X_SCALE / texture_level;
    return (uint8_t)lrintf(grass_clamp_unit(tint) * MAX_COLOR_LEVEL);
}


// `make_tuft_color` returns the opaque vertex color of a tuft: the ground color of `sample`, lit
// by `light` (red, green, blue) times `shade`, and brightened by the gust sheen `sheen_factor`.
static D3DCOLOR make_tuft_color(const GrassView *view, const GroundSample *sample,
                                const float light[3], float shade, float sheen_factor) {
    uint8_t red =
        make_tint_level(view, sample->red, light[0] * shade, sheen_factor, GRASS_TEXTURE_RED);
    uint8_t green =
        make_tint_level(view, sample->green, light[1] * shade, sheen_factor, GRASS_TEXTURE_GREEN);
    uint8_t blue =
        make_tint_level(view, sample->blue, light[2] * shade, sheen_factor, GRASS_TEXTURE_BLUE);
    return RGBA_MAKE(red, green, blue, 0xff);
}


// `offset_point` returns `point` moved by `side_offset` toward the right of the screen and by
// `height_offset` up.
static WorldPoint offset_point(WorldPoint point, float side_offset, float height_offset,
                               const GrassView *view) {
    WorldPoint moved = {
        .x = point.x + view->right_x * side_offset,
        .height = point.height + height_offset,
        .y = point.y + view->right_y * side_offset,
    };
    return moved;
}


// `find_sway_share` returns the factor on the wind lean of a tuft with the flat share
// `flat_share`: 1 for standing grass, down to `FLAT_SWAY_SHARE` for flat grass.
static float find_sway_share(float flat_share) {
    return 1 - (1 - FLAT_SWAY_SHARE) * flat_share;
}


// Top edge of a tuft: its center rises `height` above `base`, the map position of the top at the
// height of the tuft root, or of the sunk ground under the top for a trampled tuft.
typedef struct {
    WorldPoint base;
    float height;
} TuftTop;

// `find_tuft_top` returns the top of a tuft at `root`, `height` tall and `root_sink` below the
// ground, leaned by the wind, the gust and the downwash in `root_wind`, and the track state
// `trampled` (NULL off tracks).
static TuftTop find_tuft_top(const GrassView *view, const GroundTables *ground, WorldPoint root,
                             float root_sink, float height, const RootWind *root_wind,
                             const TrampledGrass *trampled, uint32_t *random_state) {
    float gust = root_wind->gust;
    // The top leans with the wind: a steady lean, the lean of the gust it stands in, and a quick
    // flutter of its own that grows in the gust. The tufts around it share the gust lean, and the
    // downwash adds a lean away from the dropships. The top is lowered by 1 - cos, to second order
    // in the lean; this keeps the tuft length about the same.
    float flutter_phase = grass_next_random(random_state);
    float flutter = sine_turns(view->wind.flutter_offset + flutter_phase);
    float flutter_lean = FLUTTER_LEAN * (CALM_FLUTTER_SHARE + gust) * flutter;
    float gust_lean = GUST_LEAN * gust * view->wind.gust_lean_scale;
    float wind_lean = STEADY_LEAN + gust_lean + flutter_lean;
    float flat_share = trampled ? trampled->flat_share : 0;
    float sway_share = find_sway_share(flat_share);
    float lean = sway_share * wind_lean;
    float downwash_lean = sway_share * DOWNWASH_LEAN;
    float lean_x = view->wind.wind_x * lean + root_wind->downwash.x * downwash_lean;
    float lean_y = view->wind.wind_y * lean + root_wind->downwash.y * downwash_lean;
    float lean_squared = lean_x * lean_x + lean_y * lean_y;
    if (lean_squared > MAX_TUFT_LEAN * MAX_TUFT_LEAN) {
        float lean_scale = MAX_TUFT_LEAN / sqrtf(lean_squared);
        lean_x *= lean_scale;
        lean_y *= lean_scale;
        lean_squared = MAX_TUFT_LEAN * MAX_TUFT_LEAN;
    }
    TuftTop top = {
        .base = root,
        .height = height * (1 - 0.5f * lean_squared),
    };

    // A trampled tuft leans toward the track direction, turned by a random angle. Its angle from
    // upright is the flat lean times its flat share. The flat share changes with the time since
    // the passes (grass_trample.c). The scaled-down wind lean adds to this flat move of the top.
    if (trampled) {
        float turn = FLAT_DIRECTION_SPREAD * (2 * grass_next_random(random_state) - 1);
        float turn_cosine = cosine(turn);
        float turn_sine = sine(turn);
        float flat_x = trampled->direction_x * turn_cosine - trampled->direction_y * turn_sine;
        float flat_y = trampled->direction_x * turn_sine + trampled->direction_y * turn_cosine;
        float flat_angle = FLAT_LEAN_RADIANS * flat_share;
        float flat_sine = sine(flat_angle);
        lean_x += flat_x * flat_sine;
        lean_y += flat_y * flat_sine;
        top.height *= cosine(flat_angle);
    }
    top.base.x = root.x + lean_x * height;
    top.base.y = root.y + lean_y * height;

    // A trampled tuft takes the ground height under its top, at the root depth; at the root
    // height, a lying tuft would cut into rising ground. The top of a standing tuft moves too
    // little for the slope to matter, and keeps the root height.
    if (trampled) {
        float slope;
        float top_ground = grass_find_ground_height(ground, top.base.x, top.base.y, &slope);
        top.base.height = top_ground - root_sink;
    }
    return top;
}


// `grass_add_tuft` writes a tuft at `root` to `vertices`, leaning by the wind, the gust and the
// downwash in `root_wind`, and the track state `trampled` (NULL off tracks), and returns the
// vertex count, or 0 when a vertex lies outside the view. The quad across the screen is cut at the
// unit shadows `shadows`:
//
//         top left *-------*---* top right      texture v = `TEXTURE_TOP_V`
//                  |       |///|
//                  |  lit  |///| height         /// = inside a unit shadow
//                  |       |///|
//      bottom left *-----+-*---* bottom right   texture v = `TEXTURE_BOTTOM_V`
//                      root
//                  <- width ->   height * width ratio, toward the right of the screen
//
int grass_add_tuft(const GrassView *view, const GroundSample *sample, const float light[3],
                   WorldPoint root, uint32_t *random_state, float size_factor,
                   const RootWind *root_wind, const TrampledGrass *trampled,
                   const GroundTables *ground, const BlockShadows *shadows, GrassVertex *vertices,
                   int free_vertex_count) {
    // The downwash brightens the tufts it bends like a gust of the same strength, up to the full
    // gust strength of 1.
    float downwash_x = root_wind->downwash.x;
    float downwash_y = root_wind->downwash.y;
    float downwash_strength = sqrtf(downwash_x * downwash_x + downwash_y * downwash_y);
    float sheen_gust = fmaxf(root_wind->gust, fminf(downwash_strength, 1));

    // Size from a random height and the size patch at the root, then random brightness and
    // mirroring of the tuft.
    float height_random = grass_next_random(random_state);
    float base_height = MIN_TUFT_HEIGHT + TUFT_HEIGHT_SPREAD * height_random;
    float size_level =
        grass_find_patch_noise(root.x / SIZE_PATCH_METERS, root.y / SIZE_PATCH_METERS, SIZE_SALT);
    float patch_size_factor = 1 + SIZE_PATCH_VARIETY * (2 * size_level - 1);
    float height = base_height * view->size_scale * size_factor * patch_size_factor;
    float width_ratio =
        MIN_TUFT_WIDTH_RATIO + TUFT_WIDTH_RATIO_SPREAD * grass_next_random(random_state);
    float half_width = 0.5f * height * width_ratio;
    float brightness = MIN_BRIGHTNESS + BRIGHTNESS_SPREAD * grass_next_random(random_state);
    bool is_mirrored = grass_next_random(random_state) < MIRROR_CHANCE;
    float left_u = is_mirrored ? 1 : 0;
    float right_u = 1 - left_u;

    // Ground color of the tuft, with the color variety at its root.
    GroundSample varied_sample;
    vary_ground_color(sample, root.x, root.y, &varied_sample);
    sample = &varied_sample;

    // Tint for the ground color, lit like the ground, darker at the base than at the top. Grass
    // that a gust bends over shows more of its sunlit side, the top the most, and a trampled
    // tuft shows more of it at its top, by its flat share. Without wind, no gust bends the grass.
    float flat_share = trampled ? trampled->flat_share : 0;
    float sway_share = find_sway_share(flat_share);
    float flat_sheen = FLAT_TIP_SHEEN * flat_share;
    float sheen_scale = find_sheen_scale(view, root.x, root.y);
    float sheen = fminf(view->wind.gust_lean_scale, 1) * sheen_gust * sway_share * sheen_scale;
    float root_shade = ROOT_SHADE;
    float top_shade = TIP_SHADE * (1 + flat_sheen);
    float root_sheen = 1 + ROOT_GUST_SHEEN * sheen;
    float top_sheen = 1 + TIP_GUST_SHEEN * sheen;
    D3DCOLOR root_color =
        make_tuft_color(view, sample, light, root_shade * brightness, root_sheen);
    D3DCOLOR top_color = make_tuft_color(view, sample, light, top_shade * brightness, top_sheen);
    float shadow_brightness = UNIT_SHADOW_SHADE * brightness;
    D3DCOLOR shadow_root_color = root_color;
    D3DCOLOR shadow_top_color = top_color;

    // The root rises with the flat share, from `ROOT_SINK_METERS` below the ground to
    // `FLAT_ROOT_LIFT_METERS` above it. A lying tuft with a sunk root would run within a few
    // centimeters of the ground near its root, where the depth test could flicker between the
    // tuft and the ground or the unit shadows on it (TODO: confirm that this causes the flicker
    // on tracks).
    float root_sink = ROOT_SINK_METERS - (ROOT_SINK_METERS + FLAT_ROOT_LIFT_METERS) * flat_share;
    root.height -= root_sink;
    TuftTop top =
        find_tuft_top(view, ground, root, root_sink, height, root_wind, trampled, random_state);
    WorldPoint top_root = top.base;
    float top_height = top.height;

    // The tuft is cut where the unit shadow outlines cross its base line, and each piece takes
    // the shade of the ground under it. A tuft that is dark or lit as a whole would switch at
    // once as a shadow edge crosses its root.
    WorldPoint left_root = offset_point(root, -half_width, 0, view);
    WorldPoint right_root = offset_point(root, half_width, 0, view);
    ShadowSpan spans[MAX_SHADOW_SPANS];
    int span_count = grass_split_by_unit_shadow(shadows, left_root.x, left_root.y, right_root.x,
                                                right_root.y, spans);
    // When the pieces would not fit in `vertices`, the tuft stays whole, with the shade of its
    // leftmost piece.
    if (span_count * TUFT_VERTICES > free_vertex_count) {
        span_count = 1;
        spans[0].end_share = 1;
    }
    bool is_any_shaded = false;
    for (int span_index = 0; span_index < span_count; span_index++)
        is_any_shaded = is_any_shaded || spans[span_index].is_shaded;
    if (is_any_shaded) {
        shadow_root_color =
            make_tuft_color(view, sample, light, root_shade * shadow_brightness, root_sheen);
        shadow_top_color =
            make_tuft_color(view, sample, light, top_shade * shadow_brightness, top_sheen);
    }

    // Each piece is one quad, with the vertex order of `build_tuft_indices` (grass_draw.c), and
    // takes its share of the tuft width and texture. A tuft is drawn only when all its vertices
    // are in the view.
    for (int span_index = 0; span_index < span_count; span_index++) {
        const ShadowSpan *span = &spans[span_index];
        D3DCOLOR span_root_color = span->is_shaded ? shadow_root_color : root_color;
        D3DCOLOR span_top_color = span->is_shaded ? shadow_top_color : top_color;
        float left_offset = (2 * span->start_share - 1) * half_width;
        float right_offset = (2 * span->end_share - 1) * half_width;
        float span_left_u = left_u + (right_u - left_u) * span->start_share;
        float span_right_u = left_u + (right_u - left_u) * span->end_share;
        GrassVertex *quad = &vertices[span_index * TUFT_VERTICES];
        WorldPoint bottom_left = offset_point(root, left_offset, 0, view);
        WorldPoint bottom_right = offset_point(root, right_offset, 0, view);
        WorldPoint top_left = offset_point(top_root, left_offset, top_height, view);
        WorldPoint top_right = offset_point(top_root, right_offset, top_height, view);
        bool is_shown = build_world_vertex(view, bottom_left, span_root_color, span_left_u,
                                           TEXTURE_BOTTOM_V, &quad[0]);
        is_shown = is_shown && build_world_vertex(view, bottom_right, span_root_color,
                                                  span_right_u, TEXTURE_BOTTOM_V, &quad[1]);
        is_shown = is_shown && build_world_vertex(view, top_left, span_top_color, span_left_u,
                                                  TEXTURE_TOP_V, &quad[2]);
        is_shown = is_shown && build_world_vertex(view, top_right, span_top_color, span_right_u,
                                                  TEXTURE_TOP_V, &quad[3]);
        if (!is_shown)
            return 0;
    }
    return span_count * TUFT_VERTICES;
}
