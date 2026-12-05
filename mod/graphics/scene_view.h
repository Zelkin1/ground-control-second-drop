#ifndef SCENE_VIEW_H
#define SCENE_VIEW_H

#include <stdbool.h>
#include <stdint.h>
#include <windows.h>
#include <d3d.h>

#define LAST_FOG_LEVEL 255
#define MAX_COLOR_LEVEL 255.0f        // highest color level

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
    D3DCOLOR fog_color;             // fog color of the camera
    bool is_fog_color_known;        // false without a camera
} SceneView;

// `scene_view_find_device` returns the Direct3D device of the game's renderer, or NULL when the
// game has no D3DX renderer device.
IDirect3DDevice7 *scene_view_find_device(void);

// `scene_view_read` fills `view` with the projection, fog, and color values of the game view
// `game_view`. It returns false when the view matrix gives no single eye point; the other fields
// of `view` are then not set.
bool scene_view_read(const void *game_view, SceneView *view);

// `scene_view_find_screen_right` writes the unit map direction toward the right of the screen to
// `right_x` and `right_y`, from the world-to-clip `matrix`.
void scene_view_find_screen_right(const float *matrix, float *right_x, float *right_y);

// `scene_view_is_box_visible` returns false when the axis-aligned box from `low_corner` to
// `high_corner` lies outside the view. Some boxes near the view corners pass the test without
// being visible.
bool scene_view_is_box_visible(const SceneView *view, WorldPoint low_corner,
                               WorldPoint high_corner);

// `scene_view_convert_color_level` converts a color `level` from 0 to 1 into a screen color byte.
// Levels outside that range are clamped.
uint8_t scene_view_convert_color_level(const SceneView *view, float level);

// `scene_view_find_distance` returns the distance in meters between two world points.
float scene_view_find_distance(WorldPoint from, WorldPoint to);

// Point in clip coordinates, before the division by `w`: `x` and `y` lie from -`w` to `w`
// inside the view, and `z` / `w` times `depth_scale` is the screen depth.
typedef struct {
    float x;
    float y;
    float z;
    float w;
} ClipPoint;

// `scene_view_find_clip_point` returns `point` in clip coordinates, through the `world_to_clip`
// matrix of a `SceneView`.
ClipPoint scene_view_find_clip_point(const float *world_to_clip, WorldPoint point);

// `scene_view_find_depth_fog` returns the entry of the game's fog table for the clip depth
// `depth`, the `w` of a `ClipPoint`. Negative depths take the first entry, and depths past the end
// of the table take its last entry.
D3DCOLOR scene_view_find_depth_fog(const SceneView *view, float depth);

#endif
