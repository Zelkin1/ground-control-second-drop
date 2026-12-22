// This header exposes the game camera to the grass, fog, and terrain drawing (scene_view.cpp):
// the projection, view planes, fog, and color values of a game view, the Direct3D states that
// draw world-space vertices with that camera, helpers that save and restore other Direct3D
// states, and the fraction of light that the clouds let through.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <windows.h>
#include <d3d.h>

#include "gc_drawing.h"
#include "directx_vtables.h"

namespace scene {

constexpr float maxColorLevel = directx::maxChannel;        // highest level of a color channel
// Side of the row-major 4 x 4 game and Direct3D matrices, and their column of clip-space w.
constexpr int matrixSide = 4;
constexpr int matrixWColumn = 3;
// Four sides and the near plane; `buildWorldVertex` (grass_tuft.cpp) tests the far plane.
constexpr int frustumPlaneCount = 5;

// World point in the game's order: x coordinate, height, y coordinate, in meters.
struct WorldPoint_ {
    float x;
    float height;
    float y;
};

// Projection, fog, and color values of a game view, filled by `scene::read`.
struct View_ {
    const float *worldToClip = nullptr;        // row-major 4 x 4 matrix in the game view object
    // Screen pixel of a clip point: (`xScale` x / w + `xOffset`, `yScale` y / w + `yOffset`).
    float xScale = 0;
    float yScale = 0;
    float xOffset = 0;
    float yOffset = 0;
    float depthScale = 0;                       // screen depth per unit of z / w
    float fogScale = 0;                         // fog table index per unit of clip-space w
    const uint32_t *fogTable = nullptr;         // game fog colors, by fog level from 0 to 255
    const uint8_t *colorTable = nullptr;        // 256-byte game table that converts channel levels
    WorldPoint_ cameraPos = {};                 // camera position in the world
    // View planes: x, height, and y times the factors, plus the offset, is positive inside.
    float planesXFactor[frustumPlaneCount] = {};
    float planesHeightFactor[frustumPlaneCount] = {};
    float planesYFactor[frustumPlaneCount] = {};
    float planesOffset[frustumPlaneCount] = {};
    D3DCOLOR fogColor = 0;               // fog color of the camera
    bool isFogColorKnown = false;        // false without a camera
};

// `scene::findDevice` returns the Direct3D device of the game's renderer, or `nullptr` when the
// renderer is missing, is not the D3DX one, or has no device.
IDirect3DDevice7 *findDevice();

// `scene::read` fills `View` with the projection, fog, and color values of `gameView`. It
// returns false, with only `worldToClip` set, when the matrix gives no single camera position.
[[nodiscard]] bool read(const void *gameView, View_ &View);

// `scene::readScreenProjection` reads the scales and offsets of the game's projection into
// `View`, converted to screen pixels with the interface scale factors (screen_scale.cpp).
void readScreenProjection(View_ &View);

// `scene::isBoxVisible` returns false when the axis-aligned box from `LowCorner` to
// `HighCorner` lies outside the view. Some boxes near view corners pass without being visible.
bool isBoxVisible(const View_ &View, WorldPoint_ LowCorner, WorldPoint_ HighCorner);

// `scene::findDistance` returns the distance in meters between two world points.
float findDistance(WorldPoint_ From, WorldPoint_ To);

// Point in clip coordinates, before the division by `w`.
struct ClipPoint_ {
    float x;        // from -`w` to `w` inside the view
    float y;        // from -`w` to `w` inside the view
    float z;        // `z` / `w` times `depthScale` gives the screen depth
    float w;        // divisor of `x`, `y`, and `z`; `fogScale` times it gives the fog level
};

// `scene::findClipPoint` returns `Point` in clip coordinates, through the `worldToClip`
// matrix of a `scene::View_`.
ClipPoint_ findClipPoint(const float *worldToClip, WorldPoint_ Point);

// `scene::findFogColor` returns the color of `fogTable` that the game's projection picks for a
// point at the clip-space w coordinate `w`, with `fogScale` table indexes per unit of `w`.
inline uint32_t findFogColor(const uint32_t *fogTable, float fogScale, float w) {
    // `std::lrint` rounds in the current FPU mode, like the game's projection (TODO: confirm).
    int level = std::lrint(fogScale * w);
    int fogIndex = std::clamp(level, 0, gc::lastFogLevel);
    return fogTable[fogIndex];
}

// Game viewport and render state values saved by `scene::setTransformStates`.
struct SavedTransformStates_ {
    D3DVIEWPORT7 viewport;        // in screen pixels, as `GetViewport` returns it
    DWORD lighting;               // `D3DRENDERSTATE_LIGHTING`
    DWORD fogVertexMode;          // `D3DRENDERSTATE_FOGVERTEXMODE`
    DWORD clipping;               // `D3DRENDERSTATE_CLIPPING`
};

// `scene::setTransformStates` saves the viewport and render states into `Saved`, then sets them
// and the transforms (never restored) to draw world-space vertices with the camera of `View`.
void setTransformStates(IDirect3DDevice7 *Device, const View_ &View, SavedTransformStates_ &Saved);

// `scene::restoreTransformStates` puts back the viewport and render states saved in `Saved` by
// `scene::setTransformStates`, then writes the device hooks back (screen_scale.cpp).
void restoreTransformStates(IDirect3DDevice7 *Device, SavedTransformStates_ &Saved);

// Render state that a draw sets, with its value.
struct RenderStateValue_ {
    D3DRENDERSTATETYPE state;
    DWORD value;
};

// Texture stage state that a draw sets, with its stage and value.
struct StageStateValue_ {
    DWORD stage;
    D3DTEXTURESTAGESTATETYPE type;
    DWORD value;
};

// `scene::setRenderStates` saves the current values of the render states listed in `States` into
// `savedValues`, at the same index, then sets the listed values. `savedValues` holds at least as
// many entries.
void setRenderStates(IDirect3DDevice7 *Device,
                     std::span<const RenderStateValue_> States,
                     std::span<DWORD> savedValues);

// `scene::restoreRenderStates` puts back the values that `scene::setRenderStates` saved in
// `savedValues`, in the reverse order.
void restoreRenderStates(IDirect3DDevice7 *Device,
                         std::span<const RenderStateValue_> States,
                         std::span<const DWORD> savedValues);

// `scene::setStageStates` saves the current values of the texture stage states listed in `States`
// into `savedValues`, at the same index, then sets the listed values, as
// `scene::setRenderStates` does.
void setStageStates(IDirect3DDevice7 *Device,
                    std::span<const StageStateValue_> States,
                    std::span<DWORD> savedValues);

// `scene::restoreStageStates` puts back the values that `scene::setStageStates` saved in
// `savedValues`, in the reverse order.
void restoreStageStates(IDirect3DDevice7 *Device,
                        std::span<const StageStateValue_> States,
                        std::span<const DWORD> savedValues);

// `scene::findCloudLightFraction` returns the fraction (0 to 1) of light that the clouds let
// through at map cell (`x`, `y`): from `cloudMap` scrolled by `cloudOffset`, or
// `cloudlessFraction` while `isCloudOn` is false.
inline float findCloudLightFraction(const uint8_t *cloudMap,
                                    int cloudOffset,
                                    bool isCloudOn,
                                    float cloudlessFraction,
                                    int x,
                                    int y) {

    if (!isCloudOn)
        return cloudlessFraction;

    int level = gc::findCloudLevel(cloudMap, cloudOffset, x, y);
    float fraction = level / maxColorLevel;
    return fraction;
}

}
