#pragma once

// This header exposes the Direct3D draw of the grass tufts to the other grass files: the vertex
// layout that the build jobs fill (grass_build.cpp, grass_tuft.cpp), and the passes called by
// grass.cpp, which set the grass render states, draw the tufts as indexed triangles, and then put
// the game's states back.

#include <span>
#include <windows.h>
#include <d3d.h>

#include "scene_view.h"

namespace grass {

// Vertices of one tuft quad, in this order: bottom left, bottom right, top left, top right.
constexpr int quadVertexCount = 4;

// World-space vertex of a tuft, with its position in the order of `scene::WorldPoint_`.
struct Vertex_ {
    float x;        // x coordinate, in meters
    float height;
    float y;                  // y coordinate
    D3DCOLOR diffuse;         // lit tuft color
    D3DCOLOR specular;        // fog, from the game's fog table
    float u;                  // texture coordinates of the grass texture
    float v;
};

static_assert(sizeof(Vertex_) == 28, "`grassVertexFormat` (grass_draw.cpp) reads 28 bytes");

// Whole tuft quads in a vertex buffer, such as those written by one grass build job.
struct VertexSlice_ {
    const Vertex_ *vertices;        // first vertex of the slice
    int vertexCount;                // a multiple of `quadVertexCount`
};

// Camera, edge, and texture filter choices of the two grass passes.
struct DrawStyle_ {
    const scene::View_ *view;        // camera that projects the vertices, with its fog color
    bool isSoftEdged;                // low-alpha pixels left to `grass::drawSoftEdges`
    float edgeSoftness;              // 0 to 1, used with `isSoftEdged`
    bool isTrilinear;                // trilinear texture filtering
    float mipBias;                   // added to the mipmap level; used with `isTrilinear`
};

// `grass::drawSolidPass` draws `Slices` with the game texture `texture`; with `isSoftEdged`, only
// pixels above an alpha set by `edgeSoftness` are drawn. Texture and transforms are not restored.
void drawSolidPass(IDirect3DDevice7 *Device,
                   void *texture,
                   const DrawStyle_ &Style,
                   std::span<const VertexSlice_> Slices);

// `grass::drawSoftEdges` blends the pixels that `grass::drawSolidPass` left out with `isSoftEdged`
// and the same inputs over the scene, at alpha times `edgeSoftness`, without depth writes.
void drawSoftEdges(IDirect3DDevice7 *Device,
                   void *texture,
                   const DrawStyle_ &Style,
                   std::span<const VertexSlice_> Slices);

}
