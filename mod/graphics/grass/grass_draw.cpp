// Grass draw: `grass::drawSolidPass` draws the tufts that the grass build jobs (grass_build.cpp)
// write each frame, one vertex slice per job. With the `grass_soft_edges` setting,
// `grass::drawSoftEdges` then blends their soft edges in a second pass. Each pass saves the
// game's Direct3D states, sets the states of the grass draw, and restores the saved states after
// the draw.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iterator>
#include <span>

#include <windows.h>
#include <d3d.h>

#include "profiler.h"
#include "gc_drawing.h"
#include "grass_draw.h"
#include "screen_scale.h"
#include "timer.h"
#include "directx_vtables.h"

using namespace std;

namespace {

constexpr int alphaReference = 0x60;        // alpha reference without soft edges, out of 255
// Solid pass alpha reference with soft edges at full `grass_edge_softness`.
constexpr int softSolidAlphaReference = 0xc0;
constexpr int maxPassStates = 8;         // saved render state array length, for both passes
constexpr int quadIndexCount = 6;        // 2 indexed triangles per quad
// Quads per draw call: `D3DMAXNUMVERTICES` also limits its index count. TODO: confirm
constexpr int quadsPerBatch = D3DMAXNUMVERTICES / quadIndexCount;
// Flexible vertex format of `grass::Vertex_`.
constexpr DWORD grassVertexFormat = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;

// Render states of the solid pass; `drawGrassPass` sets its alpha reference.
constexpr scene::RenderStateValue_ solidRenderStates[] = {
    // `D3DRENDERSTATE_ZENABLE` is not set: Z values would not match a W buffer of the game.
    {
        .state = D3DRENDERSTATE_ZWRITEENABLE,
        .value = TRUE,
    },
    {
        .state = D3DRENDERSTATE_ZFUNC,
        .value = D3DCMP_LESSEQUAL,
    },
    {
        .state = D3DRENDERSTATE_ALPHABLENDENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_ALPHATESTENABLE,
        .value = TRUE,        // keeps the transparent texels out of the depth buffer
    },
    {
        .state = D3DRENDERSTATE_ALPHAFUNC,
        .value = D3DCMP_GREATEREQUAL,
    },
    {
        .state = D3DRENDERSTATE_CULLMODE,
        .value = D3DCULL_NONE,        // both faces of each tuft
    },
};

constexpr int solidRenderStateCount = ssize(solidRenderStates);

// Render states of the soft edge pass, which blends the pixels dropped by the solid pass.
constexpr scene::RenderStateValue_ edgeRenderStates[] = {
    // A faint edge pixel must not hide the edges of tufts behind it, drawn later in the pass.
    {
        .state = D3DRENDERSTATE_ZWRITEENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_ZFUNC,
        .value = D3DCMP_LESSEQUAL,
    },
    // The transparent texels of the W_WEEDS_02 texture are bluish, not black, and texture
    // filtering can tint the edges blue. TODO: confirm whether these states counter that tint.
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
        .value = TRUE,
    },
    {
        .state = D3DRENDERSTATE_ALPHAFUNC,
        .value = D3DCMP_LESS,        // keeps the pixels below the solid pass alpha reference
    },
    {
        .state = D3DRENDERSTATE_CULLMODE,
        .value = D3DCULL_NONE,        // both faces of each tuft
    },
};

constexpr int edgeRenderStateCount = ssize(edgeRenderStates);
static_assert(edgeRenderStateCount <= maxPassStates, "pass state count");
static_assert(solidRenderStateCount <= maxPassStates, "pass state count");

// Texture stage states of the grass draw, with stage 1 off.
constexpr scene::StageStateValue_ grassStageStates[] = {
    {
        .stage = 0,
        .type = D3DTSS_COLOROP,
        .value = D3DTOP_MODULATE2X,        // twice the texture color times the vertex tint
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
        .value = D3DTA_TFACTOR,        // alpha factor of the pass, set by `drawGrassPass`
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

constexpr int grassStageStateCount = ssize(grassStageStates);

// Texture filters of `grass_trilinear`: linear within and between mipmap levels.
constexpr scene::StageStateValue_ trilinearStageStates[] = {
    // With the filters that the game left set, far grass could shimmer.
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
};

constexpr int trilinearStageStateCount = ssize(trilinearStageStates);

// Triangle indices of every batch, in the quad vertex order of `grass::addTuft`.
constexpr array<WORD, quadsPerBatch * quadIndexCount> batchIndices = [] {
    // The vertices of a quad come bottom left, bottom right, top left, then top right.
    constexpr WORD quadTriangleCorners[quadIndexCount] = {0, 1, 2, 2, 1, 3};
    array<WORD, quadsPerBatch * quadIndexCount> indices = {};
    for (int i = 0; i < quadsPerBatch; i++) {
        for (int j = 0; j < quadIndexCount; j++) {
            int vertexIndex = i * grass::quadVertexCount + quadTriangleCorners[j];
            int entryIndex = i * quadIndexCount + j;
            indices[entryIndex] = static_cast<WORD>(vertexIndex);
        }
    }
    return indices;
}();


// `drawGrassPass` draws the slices in whole-quad batches with `RenderStates`, `passReference`,
// and the texture alpha scaled by `alphaFactor` (0 to 255), then restores the game's states.
void drawGrassPass(IDirect3DDevice7 *Device,
                   void *texture,
                   const grass::DrawStyle_ &Style,
                   span<const scene::RenderStateValue_> RenderStates,
                   int passReference,
                   int alphaFactor,
                   span<const grass::VertexSlice_> Slices,
                   prof::TimedSection callSection,
                   prof::TimedSection slowestSection) {

    // The Direct3D 7 draw takes the indices without `const`, but only reads them.
    WORD *indices = const_cast<WORD *>(batchIndices.data());

    DWORD savedMipBias = 0;
    DWORD savedRenderStates[maxPassStates];
    DWORD savedStageStates[grassStageStateCount];
    DWORD savedFilterStates[trilinearStageStateCount];
    scene::SavedTransformStates_ SavedTransformStates;

    // The texture is left to the game's texture bind (`gc::bindTexture`, gc_drawing.h).
    scene::setRenderStates(Device, RenderStates, savedRenderStates);
    scene::setStageStates(Device, grassStageStates, savedStageStates);
    scene::setTransformStates(Device, *Style.view, SavedTransformStates);

    // With the game's filters, the game's mip bias is used, not `grass_mip_bias`.
    if (Style.isTrilinear) {
        scene::setStageStates(Device, trilinearStageStates, savedFilterStates);
        auto biasBits = bit_cast<DWORD>(Style.mipBias);
        Device->GetTextureStageState(0, D3DTSS_MIPMAPLODBIAS, &savedMipBias);
        Device->SetTextureStageState(0, D3DTSS_MIPMAPLODBIAS, biasBits);
    }
    // The values of these states come from the camera and the pass, not from a constant list.
    DWORD savedFogColor = 0;
    DWORD savedAlphaReference = 0;
    DWORD savedTextureFactor = 0;
    Device->GetRenderState(D3DRENDERSTATE_FOGCOLOR, &savedFogColor);
    Device->GetRenderState(D3DRENDERSTATE_ALPHAREF, &savedAlphaReference);
    Device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &savedTextureFactor);

    // Without a camera fog color, the fog color of the game's device state is used.
    if (Style.view->isFogColorKnown)
        Device->SetRenderState(D3DRENDERSTATE_FOGCOLOR, Style.view->fogColor);
    Device->SetRenderState(D3DRENDERSTATE_ALPHAREF, static_cast<DWORD>(passReference));
    DWORD textureFactor = RGBA_MAKE(0, 0, 0, static_cast<DWORD>(alphaFactor));
    Device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, textureFactor);
    gc::bindTexture(texture);

    // Every batch starts at a quad and uses the indices from the start of `indices`.
    int limit = quadsPerBatch * grass::quadVertexCount;
    double slowestSec = 0;
    double callSec = 0;
    int callCount = 0;
    for (const grass::VertexSlice_ &Slice : Slices) {
        for (int i = 0; i < Slice.vertexCount; i += limit) {
            int batchVertexCount = min(Slice.vertexCount - i, limit);
            int batchIndexCount = batchVertexCount / grass::quadVertexCount * quadIndexCount;

            // The screen scale hook scales only screen-space vertices (screen_scale.cpp).
            double startSec = timer::readClockSec();
            scale::drawPrescaledIndexedPrimitive(Device, D3DPT_TRIANGLELIST, grassVertexFormat,
                                                 const_cast<grass::Vertex_ *>(&Slice.vertices[i]),
                                                 static_cast<DWORD>(batchVertexCount), indices,
                                                 static_cast<DWORD>(batchIndexCount), 0);
            double batchSec = timer::readClockSec() - startSec;
            callSec += batchSec;
            slowestSec = max(slowestSec, batchSec);
            callCount++;
        }
    }
    // Each pass runs once per frame, so that the profiler logs its slowest call per frame.
    prof::addTotals(callSection, callSec, callCount);
    if (callCount > 0)
        prof::addTotals(slowestSection, slowestSec, 1);

    Device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, savedTextureFactor);
    Device->SetRenderState(D3DRENDERSTATE_ALPHAREF, savedAlphaReference);
    Device->SetRenderState(D3DRENDERSTATE_FOGCOLOR, savedFogColor);
    if (Style.isTrilinear) {
        Device->SetTextureStageState(0, D3DTSS_MIPMAPLODBIAS, savedMipBias);
        scene::restoreStageStates(Device, trilinearStageStates, savedFilterStates);
    }
    scene::restoreTransformStates(Device, SavedTransformStates);
    scene::restoreStageStates(Device, grassStageStates, savedStageStates);
    scene::restoreRenderStates(Device, RenderStates, savedRenderStates);
}


// `findSolidAlphaReference` returns the solid pass alpha reference, from `alphaReference` at
// `softness` 0 (no edge pass pixels) to `softSolidAlphaReference` at 1.
int findSolidAlphaReference(float softness) {
    // With soft edges, `alphaReference` would leave a step from full to under 38 % cover.
    float range = softSolidAlphaReference - alphaReference;
    int reference = alphaReference + lrint(softness * range);
    return reference;
}

}        // --------------------- END namespace ---------------------


// `grass::drawSolidPass` draws the tufts, with soft edges only the pixels above an alpha
// reference that rises with `edgeSoftness`, and leaves the others to `grass::drawSoftEdges`.
void grass::drawSolidPass(IDirect3DDevice7 *Device,
                          void *texture,
                          const grass::DrawStyle_ &Style,
                          span<const grass::VertexSlice_> Slices) {

    int reference = alphaReference;
    if (Style.isSoftEdged)
        reference = findSolidAlphaReference(Style.edgeSoftness);
    drawGrassPass(Device, texture, Style, solidRenderStates, reference, directx::maxChannel,
                  Slices, prof::TimedSection::GRASS_SOLID_CALLS,
                  prof::TimedSection::GRASS_SOLID_SLOWEST_CALL);
}


// `grass::drawSoftEdges` blends over the scene the pixels that the solid pass of
// `grass::drawSolidPass` dropped, with their alpha scaled by `edgeSoftness`.
void grass::drawSoftEdges(IDirect3DDevice7 *Device,
                          void *texture,
                          const grass::DrawStyle_ &Style,
                          span<const grass::VertexSlice_> Slices) {

    // The reference is scaled like the alpha, so that the dropped pixels pass, up to rounding.
    float softness = Style.edgeSoftness;
    int solidReference = findSolidAlphaReference(softness);
    int edgeReference = lrint(solidReference * softness);
    int alphaFactor = lrint(directx::maxChannel * softness);
    drawGrassPass(Device, texture, Style, edgeRenderStates, edgeReference, alphaFactor, Slices,
                  prof::TimedSection::GRASS_EDGE_CALLS,
                  prof::TimedSection::GRASS_EDGE_SLOWEST_CALL);
}
