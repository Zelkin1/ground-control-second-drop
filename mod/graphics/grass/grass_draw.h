#ifndef GRASS_DRAW_H
#define GRASS_DRAW_H

// The Direct3D draw of the grass tufts: it sets the render states of the grass draw, draws the
// tufts as indexed triangles, and then puts the game's states back.

#include <stdbool.h>
#include <windows.h>
#include <d3d.h>

#include "scene_view.h"

// Vertices of one tuft, in this order: bottom left, bottom right, top left, and top right.
#define TUFT_VERTICES 4

// World-space vertex. The device transforms it at the draw. Its position is a world point in
// the game's order, as in `WorldPoint`.
typedef struct {
    float x;        // map x, in meters
    float height;
    float y;        // map y
    D3DCOLOR diffuse;
    D3DCOLOR specular;        // fog, from the game's fog table
    float u;                  // texture coordinates of the grass texture
    float v;
} GrassVertex;

// A vertex slice is the first `vertex_count` entries of `vertices` and holds a whole number of
// tufts. Each grass build job fills its own slice.
typedef struct {
    const GrassVertex *vertices;
    int vertex_count;
} GrassVertexSlice;

typedef struct {
    const SceneView *scene;        // camera that projects the vertices
    const D3DCOLOR *fog_color;
    bool is_soft_edged;
    float edge_softness;        // 0 to 1, used with `is_soft_edged`
    bool is_trilinear;
    float mip_bias;
} GrassDrawStyle;

// Game viewport and render state values that `grass_set_transform_states` saves and
// `grass_restore_transform_states` puts back.
typedef struct {
    D3DVIEWPORT7 viewport;
    DWORD lighting;               // `D3DRENDERSTATE_LIGHTING`
    DWORD fog_vertex_mode;        // `D3DRENDERSTATE_FOGVERTEXMODE`
    DWORD clipping;               // `D3DRENDERSTATE_CLIPPING`
} SavedTransformStates;

// `grass_set_transform_states` saves the game viewport and render states into `saved`, then sets
// up the device to project world-space vertices, such as `GrassVertex`, with the camera of
// `scene`, with lighting and vertex fog off and clipping on. The world, view, and projection
// transforms stay set after `grass_restore_transform_states`; the game draws screen-space
// vertices, and those skip them.
void grass_set_transform_states(IDirect3DDevice7 *device, const SceneView *scene,
                                SavedTransformStates *saved);
// `grass_restore_transform_states` puts back the viewport and render states that
// `grass_set_transform_states` saved in `saved`.
void grass_restore_transform_states(IDirect3DDevice7 *device, SavedTransformStates *saved);

// `grass_draw_vertices` draws the `slice_count` slices in `slices` as two triangles per tuft,
// with the game texture `texture`. The device projects the world-space vertices with the camera
// of `style->scene` and clips them at the view edges. It draws with the fog color
// `*style->fog_color`, or with the game's fog color when `fog_color` is NULL. With
// `is_soft_edged` set, it draws only the texture pixels above an alpha that rises with
// `edge_softness`, and `grass_draw_soft_edges` adds the rest. With `is_trilinear` set, it filters
// the texture trilinearly, with the mip bias `mip_bias`. Afterward, it puts back the viewport,
// render states and texture stage states that it changed, but leaves `texture` bound and its
// world, view and projection transforms set.
void grass_draw_vertices(IDirect3DDevice7 *device, void *texture, const GrassDrawStyle *style,
                         const GrassVertexSlice *slices, int slice_count);

// `grass_draw_soft_edges` draws the same tufts as a `grass_draw_vertices` call with
// `is_soft_edged` set, but only the texture pixels that the call left out, blended over the scene
// by their alpha times `edge_softness` and without depth writes. It takes the same inputs,
// ignores `is_soft_edged`, and has the same effects on the device states and on the texture
// binding.
void grass_draw_soft_edges(IDirect3DDevice7 *device, void *texture, const GrassDrawStyle *style,
                           const GrassVertexSlice *slices, int slice_count);

#endif
