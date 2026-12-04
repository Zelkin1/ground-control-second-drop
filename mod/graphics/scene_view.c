#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <d3d.h>

#include "game_object.h"
#include "grass/grass_ground.h"
#include "scene_view.h"
#include "../interface/ui/ui_scale.h"

// Global pointer to the renderer. Only the D3DX renderer has this vtable; the software renderer
// has its own.
#define RENDERER_POINTER_ADDRESS 0x6a8090
#define D3DX_RENDERER_VTABLE 0x611588
#define RENDERER_DEVICE 0x40                  // `IDirect3DDevice7`, NULL after a failed creation

// Game's projection: screen x = x scale * clip x / w + x offset, the same for y, and depth =
// depth scale * clip z / w. The fog table holds the specular colors of 256 fog levels, and the
// fog scale converts w to a fog level. The color table converts the color levels 0 to 255 for
// the screen.
#define VIEW_WORLD_TO_CLIP 0x4f4              // view matrix, see `build_world_vertex`
// The fog table fill (renderer slot 21, 0x433530) sets the device fog color from the camera's
// fog color. Later draws of the frame can change the device fog color before the grass draw
// (slot 31 sets black), and the tufts would then fade to that color instead.
#define VIEW_CAMERA 0x458                     // camera of the view
#define CAMERA_FOG_COLOR 0x620                // `D3DCOLOR`
#define VIEWPORT_Y_OFFSET_ADDRESS 0x6addf0
#define VIEWPORT_Y_SCALE_ADDRESS 0x6addf4
#define VIEWPORT_X_OFFSET_ADDRESS 0x6addf8
#define VIEWPORT_X_SCALE_ADDRESS 0x6addfc
#define DEPTH_SCALE_ADDRESS 0x6116c8          // double, 0.98
#define FOG_SCALE_ADDRESS 0x6ad9ec
#define FOG_TABLE_ADDRESS 0x6ad9f0
#define COLOR_TABLE_POINTER_ADDRESS 0x6ade00  // pointer to 256 bytes

#define MIN_DETERMINANT 1e-12f                // below it, `find_eye` finds no eye
#define MIN_DIRECTION_LENGTH 1e-6f            // below it, `find_screen_right` uses map x


// `read_global_float` returns the float at the gc.exe data address `address`.
static float read_global_float(uintptr_t address) {
    return read_float((const void *)address, 0);
}


// `read_global_pointer` returns the pointer at the gc.exe data address `address`.
static void *read_global_pointer(uintptr_t address) {
    return read_pointer((const void *)address, 0);
}


// `find_determinant` returns the determinant of the 3x3 matrix `rows`.
static float find_determinant(const float rows[3][3]) {
    float first = rows[0][0] * (rows[1][1] * rows[2][2] - rows[1][2] * rows[2][1]);
    float second = rows[0][1] * (rows[1][0] * rows[2][2] - rows[1][2] * rows[2][0]);
    float third = rows[0][2] * (rows[1][0] * rows[2][1] - rows[1][1] * rows[2][0]);
    return first - second + third;
}


// `solve_eye_coordinate` solves the linear system `rows` * p = `targets` for the coordinate
// `column` of p, by Cramer's rule. `determinant` is the determinant of `rows`.
static float solve_eye_coordinate(const float rows[3][3], const float targets[3], int column,
                                  float determinant) {
    float replaced[3][3];
    memcpy(replaced, rows, sizeof replaced);
    for (int row_index = 0; row_index < 3; row_index++)
        replaced[row_index][column] = targets[row_index];
    return find_determinant(replaced) / determinant;
}


// `find_eye` finds the eye position in the world from the world-to-clip `matrix`. Returns false
// when the matrix gives no single eye point.
static bool find_eye(const float *matrix, WorldPoint *eye) {
    // The eye is the one point whose clip x, y and w are all 0. These come from the matrix
    // columns 0, 1 and 3, which give three equations in x, height and y.
    const float rows[3][3] = {
        {matrix[0], matrix[4], matrix[8]},
        {matrix[1], matrix[5], matrix[9]},
        {matrix[3], matrix[7], matrix[11]},
    };
    const float targets[3] = {-matrix[12], -matrix[13], -matrix[15]};
    float determinant = find_determinant(rows);
    if (fabsf(determinant) < MIN_DETERMINANT)
        return false;
    eye->x = solve_eye_coordinate(rows, targets, 0, determinant);
    eye->height = solve_eye_coordinate(rows, targets, 1, determinant);
    eye->y = solve_eye_coordinate(rows, targets, 2, determinant);
    return true;
}


// `make_plane` builds a view plane from the world-to-clip `matrix`: `column_sign` times the
// matrix column `column`, plus the column `added_column` unless it is negative, scaled to a unit
// normal. For example, the plane clip x >= -w is column x plus column w.
static FrustumPlane make_plane(const float *matrix, int column, float column_sign,
                               int added_column) {
    // Plane factors from the matrix columns.
    FrustumPlane plane = {
        .x_factor = column_sign * matrix[column],
        .height_factor = column_sign * matrix[4 + column],
        .y_factor = column_sign * matrix[8 + column],
        .offset = column_sign * matrix[12 + column],
    };
    if (added_column >= 0) {
        plane.x_factor += matrix[added_column];
        plane.height_factor += matrix[4 + added_column];
        plane.y_factor += matrix[8 + added_column];
        plane.offset += matrix[12 + added_column];
    }

    // A unit normal makes the plane distance a distance in meters.
    float length = sqrtf(plane.x_factor * plane.x_factor +
                         plane.height_factor * plane.height_factor +
                         plane.y_factor * plane.y_factor);
    if (length > 0) {
        plane.x_factor /= length;
        plane.height_factor /= length;
        plane.y_factor /= length;
        plane.offset /= length;
    }
    return plane;
}


// `find_frustum_planes` builds the view planes clip x >= -w, x <= w, y >= -w, y <= w and
// z >= 0 from the world-to-clip `matrix`.
static void find_frustum_planes(const float *matrix, FrustumPlane *planes) {
    const int X_COLUMN = 0;
    const int Y_COLUMN = 1;
    const int Z_COLUMN = 2;
    const int W_COLUMN = 3;
    const int NO_COLUMN = -1;
    planes[0] = make_plane(matrix, X_COLUMN, 1, W_COLUMN);
    planes[1] = make_plane(matrix, X_COLUMN, -1, W_COLUMN);
    planes[2] = make_plane(matrix, Y_COLUMN, 1, W_COLUMN);
    planes[3] = make_plane(matrix, Y_COLUMN, -1, W_COLUMN);
    planes[4] = make_plane(matrix, Z_COLUMN, 1, NO_COLUMN);
}


// `find_screen_right` finds the flat map direction (`right_x`, `right_y`), a unit vector, toward
// the right of the screen from the world-to-clip `matrix`. A tuft spread along it faces the
// screen at any camera tilt.
void find_screen_right(const float *matrix, float *right_x, float *right_y) {
    // Matrix column 0 holds the factors of clip x; its map x and map y factors give the
    // direction. When both are near 0, the direction would be undefined, and map x is used.
    float length = sqrtf(matrix[0] * matrix[0] + matrix[8] * matrix[8]);
    if (length < MIN_DIRECTION_LENGTH) {
        *right_x = 1;
        *right_y = 0;
        return;
    }
    *right_x = matrix[0] / length;
    *right_y = matrix[8] / length;
}


// `read_scene_view` reads the matrix of `game_view`, the game's projection values in screen
// pixels, and its depth, fog and color values into `view`, and finds the eye and the view planes.
// Returns false when the matrix gives no eye.
bool read_scene_view(const void *game_view, SceneView *view) {
    view->world_to_clip = get_field_address(game_view, VIEW_WORLD_TO_CLIP);
    if (!find_eye(view->world_to_clip, &view->eye))
        return false;
    find_frustum_planes(view->world_to_clip, view->planes);

    view->x_scale = read_global_float(VIEWPORT_X_SCALE_ADDRESS);
    view->x_offset = read_global_float(VIEWPORT_X_OFFSET_ADDRESS);
    view->y_scale = read_global_float(VIEWPORT_Y_SCALE_ADDRESS);
    view->y_offset = read_global_float(VIEWPORT_Y_OFFSET_ADDRESS);

    // The game's projection gives game screen coordinates. With the `ui_scale` factors applied
    // here, it gives screen pixels, and the draw skips the copy and stretch of each vertex in the
    // `DrawIndexedPrimitive` hook (ui_scale.c).
    float x_screen_scale;
    float y_screen_scale;
    find_screen_vertex_scale(&x_screen_scale, &y_screen_scale);
    view->x_scale *= x_screen_scale;
    view->x_offset *= x_screen_scale;
    view->y_scale *= y_screen_scale;
    view->y_offset *= y_screen_scale;

    // Depth, fog and color values, and the camera's fog color.
    view->depth_scale = (float)read_double((const void *)DEPTH_SCALE_ADDRESS, 0);
    view->fog_scale = read_global_float(FOG_SCALE_ADDRESS);
    view->fog_table = (const D3DCOLOR *)FOG_TABLE_ADDRESS;
    view->color_table = read_global_pointer(COLOR_TABLE_POINTER_ADDRESS);
    const void *camera = read_pointer(game_view, VIEW_CAMERA);
    view->is_fog_color_known = camera != NULL;
    view->fog_color = camera ? (D3DCOLOR)read_int(camera, CAMERA_FOG_COLOR) : 0;
    return true;
}


// `convert_color_level` converts a color level from 0 to 1 into a screen byte through the
// game's color table, or into the plain byte when the table is missing.
uint8_t convert_color_level(const SceneView *view, float level) {
    long index = lrintf(clamp_unit(level) * MAX_COLOR_LEVEL);
    return view->color_table ? view->color_table[index] : (uint8_t)index;
}


// `find_distance` returns the distance between two world points.
float find_distance(WorldPoint from, WorldPoint to) {
    float x_offset = to.x - from.x;
    float height_offset = to.height - from.height;
    float y_offset = to.y - from.y;
    return sqrtf(x_offset * x_offset + height_offset * height_offset + y_offset * y_offset);
}


// `find_clip_point` returns the clip coordinates of `point` through the 4 by 4 matrix `matrix`.
// The game's matrices take row vectors: clip = (x, height, y, 1) * `matrix`, with the element
// (row, column) at row * 4 + column.
ClipPoint find_clip_point(const float *matrix, WorldPoint point) {
    return (ClipPoint){
        .x = point.x * matrix[0] + point.height * matrix[4] + point.y * matrix[8] + matrix[12],
        .y = point.x * matrix[1] + point.height * matrix[5] + point.y * matrix[9] + matrix[13],
        .z = point.x * matrix[2] + point.height * matrix[6] + point.y * matrix[10] + matrix[14],
        .w = point.x * matrix[3] + point.height * matrix[7] + point.y * matrix[11] + matrix[15],
    };
}


// `is_box_visible` returns false when the box from `low_corner` to `high_corner` lies wholly
// outside one of the view planes. Each plane is tested with the box corner farthest along its
// normal, toward the inner side. A box near a corner of the view can still pass without being
// visible.
bool is_box_visible(const SceneView *view, WorldPoint low_corner, WorldPoint high_corner) {
    for (int plane_index = 0; plane_index < FRUSTUM_PLANE_COUNT; plane_index++) {
        const FrustumPlane *plane = &view->planes[plane_index];
        float x = plane->x_factor >= 0 ? high_corner.x : low_corner.x;
        float height = plane->height_factor >= 0 ? high_corner.height : low_corner.height;
        float y = plane->y_factor >= 0 ? high_corner.y : low_corner.y;
        float distance = plane->x_factor * x + plane->height_factor * height +
                         plane->y_factor * y + plane->offset;
        if (distance < 0)
            return false;
    }
    return true;
}


// `find_scene_device` returns the Direct3D device of the game's renderer, or NULL when there is no
// device or the renderer is not the D3DX one.
IDirect3DDevice7 *find_scene_device(void) {
    const void *renderer = read_global_pointer(RENDERER_POINTER_ADDRESS);
    if (!renderer || (uintptr_t)read_pointer(renderer, 0) != D3DX_RENDERER_VTABLE)
        return NULL;
    return read_pointer(renderer, RENDERER_DEVICE);
}
