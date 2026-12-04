#ifndef SCENE_VIEW_H
#define SCENE_VIEW_H

#include <stdbool.h>
#include <stdint.h>
#include <windows.h>
#include <d3d.h>

#define LAST_FOG_LEVEL 255
#define MAX_COLOR_LEVEL 255.0f                // highest color level

// The view planes: the four sides and the near plane. The far plane is left out;
// `build_world_vertex` still drops the vertices beyond it.
#define FRUSTUM_PLANE_COUNT 5

// World point in the game's order: map x, height, map y, in meters.
typedef struct {
    float x;
    float height;
    float y;
} WorldPoint;

// View plane with a unit normal. Points on its inner side have a positive distance
// `x_factor * x + height_factor * height + y_factor * y + offset`.
typedef struct {
    float x_factor;
    float height_factor;
    float y_factor;
    float offset;
} FrustumPlane;

typedef struct {
    const float *world_to_clip;
    float x_scale;
    float x_offset;
    float y_scale;
    float y_offset;
    float depth_scale;
    float fog_scale;
    const D3DCOLOR *fog_table;
    const uint8_t *color_table;
    WorldPoint eye;
    FrustumPlane planes[FRUSTUM_PLANE_COUNT];
    D3DCOLOR fog_color;                       // fog color of the camera
    bool is_fog_color_known;                  // false without a camera
} SceneView;

IDirect3DDevice7 *find_scene_device(void);
bool read_scene_view(const void *game_view, SceneView *view);
void find_screen_right(const float *matrix, float *right_x, float *right_y);
bool is_box_visible(const SceneView *view, WorldPoint low_corner, WorldPoint high_corner);
uint8_t convert_color_level(const SceneView *view, float level);
float find_distance(WorldPoint from, WorldPoint to);

// Point in clip coordinates, before the division by `w`: `x` and `y` lie from -`w` to `w`
// inside the view, and `z` / `w` times `depth_scale` is the screen depth.
typedef struct {
    float x;
    float y;
    float z;
    float w;
} ClipPoint;

// `find_clip_point` returns `point` in clip coordinates, through the `world_to_clip` matrix of
// a `SceneView`.
ClipPoint find_clip_point(const float *world_to_clip, WorldPoint point);

#endif
