#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "graphics.h"
#include "game_object.h"
#include "gc_interface.h"
#include "scene_view.h"
#include "fog_of_war.h"
#include "gc_drawing.h"
#include "directx_vtables.h"

using namespace std;

// Fog of war on the minimap: while the `fog_of_war` setting is on, a grid of black quads darkens
// the minimap like the ground. Each grid corner takes the alpha 1 minus the minimap light
// (`fog::findCloudlessLightFactor`, fog_of_war.cpp). This shade pass is black over unexplored
// ground, dims the ground that no allied unit sees, and is soft at the edges. A second grid of
// gray quads, the brightening pass, brightens the seen ground, which would otherwise be hard to
// tell from hidden ground. The cover is drawn right after the map image, and the unit dots and
// the markers are drawn later, on top of it.
//
// A map image without `gc::Image2d_::isCopiedAtOnce` becomes a queued 2D item, which renderer slot
// 35 draws at the end of the frame with slot 40 (gc_drawing.h). A cover drawn in the minimap draw
// would lie under such an image; it is drawn after the slot 40 call for the item instead. The
// slot 40 hook belongs to hd_fonts.cpp, which draws the items other than large font glyphs
// through `fog::drawImageWithCover`: a second hook on that address would copy the jump of the
// first hook into its trampoline and crash the game.

namespace {

constexpr int maxQuads = 1024;            // quads per draw call; more take several calls
constexpr int quadVertexCount = 6;        // two triangles of a triangle list
constexpr int quadCornerCount = 4;        // top left, top right, bottom left, bottom right
// Side of a cover grid square, across which the vertex colors blend: 88 x 88 on the large minimap.
constexpr int gridStepPixels = 4;
// Widest minimap square that `readMinimapSquare` accepts, and its corners along one grid line.
constexpr float maxSquareWidthPixels = gc::largeMinimapWidth;
constexpr int maxRowCorners = gc::largeMinimapWidth / gridStepPixels + 1;
constexpr int coverVertexFormat = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
constexpr float seenBrightnessGain = 0.75f;        // map image brightness gain on seen ground

// Screen-space vertex of the cover, in the layout of `coverVertexFormat`.
struct CoverVertex_ {
    float x;        // game screen position in pixels
    float y;
    float z;               // depth; the depth test always passes
    float rhw;             // reciprocal of the homogeneous w; 1 for screen-space vertices
    D3DCOLOR color;        // cover color of the pass at this corner
};

// Map square that a minimap shows, read by `readMinimapSquare`.
struct MinimapSquare_ {
    float screenWidthPixels;        // size on the screen
    float screenHeightPixels;
    int screenLeft;        // top left corner in game screen pixels
    int screenTop;
    float mapLeftM;        // map corner of smallest x and y
    float mapBottomM;
    float mapSideM;        // side length of the map square
};

// Pass of the cover draw: the shade pass darkens, the brightening pass brightens seen ground.
enum class CoverPass {
    SHADE,
    BRIGHTENING,
};

// Cover colors of the corners on one grid line, from left to right.
using CoverRowColors = array<D3DCOLOR, maxRowCorners>;

// Render states of the cover draw, which `drawMinimapCover` restores after it.
constexpr scene::RenderStateValue_ coverRenderStates[] = {
    {.state = D3DRENDERSTATE_ZWRITEENABLE, .value = FALSE},
    {.state = D3DRENDERSTATE_ZFUNC, .value = D3DCMP_ALWAYS},
    {.state = D3DRENDERSTATE_ALPHABLENDENABLE, .value = TRUE},
    {.state = D3DRENDERSTATE_SRCBLEND, .value = D3DBLEND_SRCALPHA},
    {.state = D3DRENDERSTATE_DESTBLEND, .value = D3DBLEND_INVSRCALPHA},
    {.state = D3DRENDERSTATE_SHADEMODE, .value = D3DSHADE_GOURAUD},
    {.state = D3DRENDERSTATE_ALPHATESTENABLE, .value = FALSE},
    {.state = D3DRENDERSTATE_FOGENABLE, .value = FALSE},
    {.state = D3DRENDERSTATE_CULLMODE, .value = D3DCULL_NONE},
};

constexpr int coverRenderStateCount = ssize(coverRenderStates);

// Texture stage states of the cover draw: stage 0 takes the color and alpha from the vertices.
constexpr scene::StageStateValue_ coverStageStates[] = {
    {.stage = 0, .type = D3DTSS_COLOROP, .value = D3DTOP_SELECTARG1},
    {.stage = 0, .type = D3DTSS_COLORARG1, .value = D3DTA_DIFFUSE},
    {.stage = 0, .type = D3DTSS_ALPHAOP, .value = D3DTOP_SELECTARG1},
    {.stage = 0, .type = D3DTSS_ALPHAARG1, .value = D3DTA_DIFFUSE},
    {.stage = 1, .type = D3DTSS_COLOROP, .value = D3DTOP_DISABLE},
    {.stage = 1, .type = D3DTSS_ALPHAOP, .value = D3DTOP_DISABLE},
};

constexpr int coverStageStateCount = ssize(coverStageStates);

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::DrawMinimapFunction drawMinimap = nullptr;
};

constinit Originals_ Orig;
// Minimap square that waits for its queued map image; a copy, as the game can free the minimap.
constinit optional<MinimapSquare_> WaitingMinimap;
constinit CoverVertex_ CoverVertices[maxQuads * quadVertexCount] = {};

// Texture of the queued map image, compared with the texture of each item but never read.
constinit const void *WaitingTexture = nullptr;
constinit const settings::ModConfig_ *MinimapConfig = nullptr;


// `drawCoverQuads` draws the first `quadCount` cover quads of `CoverVertices`.
void drawCoverQuads(IDirect3DDevice7 &Device, span<CoverVertex_> CoverVertices, int quadCount) {
    if (quadCount == 0)
        return;

    // Game screen pixels, because `hookDrawPrimitive` (screen_scale.cpp) stretches the vertices.
    Device.DrawPrimitive(D3DPT_TRIANGLELIST, coverVertexFormat, CoverVertices.data(),
                         static_cast<DWORD>(quadCount) * quadVertexCount, 0);
}


// `fillCoverQuad` fills quad `quadIndex` of `CoverVertices` over `left` to `right` and `top` to
// `bottom` in game screen pixels, with the corner colors `cornersColor` in reading order.
void fillCoverQuad(span<CoverVertex_> CoverVertices,
                   float left,
                   float top,
                   float right,
                   float bottom,
                   span<const D3DCOLOR, quadCornerCount> cornersColor,
                   int quadIndex) {

    static constexpr bool areVerticesRight[quadVertexCount] = {false, true, false,
                                                               true,  true, false};
    static constexpr bool areVerticesBottom[quadVertexCount] = {false, false, true,
                                                                false, true,  true};

    int firstVertexIndex = quadIndex * quadVertexCount;
    for (int i = 0; i < quadVertexCount; i++) {
        int cornerIndex = (areVerticesBottom[i] ? 2 : 0) + (areVerticesRight[i] ? 1 : 0);
        int vertexIndex = firstVertexIndex + i;

        CoverVertices[vertexIndex] = CoverVertex_{
            .x = areVerticesRight[i] ? right : left,
            .y = areVerticesBottom[i] ? bottom : top,
            .z = 0.0f,
            .rhw = 1.0f,
            .color = cornersColor[cornerIndex],
        };
    }
}


// `readMinimapSquare` reads the screen square that `MapWidget` shows in its current state, and its
// map square. It returns none for an unknown state or a size that `drawCoverGrid` cannot hold.
[[nodiscard]] optional<MinimapSquare_> readMinimapSquare(const gc::Minimap_ &MapWidget) {
    int state = MapWidget.state;
    bool isKnownState = state == gc::minimapStateSmall || state == gc::minimapStateLarge;
    if (!isKnownState)
        return nullopt;

    const gc::MinimapSize_ *ShownSize = gc::getMinimapSizeEntry(state);
    float widthPixels = ShownSize->widthPixels;
    bool isWidthValid = widthPixels > 0 && widthPixels <= maxSquareWidthPixels;
    bool isHeightValid = ShownSize->heightPixels > 0;
    if (!isWidthValid || !isHeightValid)
        return nullopt;

    return MinimapSquare_{
        .screenWidthPixels = ShownSize->widthPixels,
        .screenHeightPixels = ShownSize->heightPixels,
        .screenLeft = MapWidget.widgetX,
        .screenTop = MapWidget.widgetY,
        .mapLeftM = MapWidget.mapLeftM,
        .mapBottomM = MapWidget.mapBottomM,
        .mapSideM = MapWidget.mapSideM,
    };
}


// `findCoverColor` returns the color of `pass` at the map position (`x`, `y`): black with the
// alpha 1 minus the minimap light, or a gray that grows with the fraction of seen ground.
D3DCOLOR findCoverColor(CoverPass pass, float x, float y) {
    if (pass == CoverPass::SHADE) {
        float alpha = 1.0f - fog::findCloudlessLightFactor(x, y);
        D3DCOLOR alphaLevel = static_cast<D3DCOLOR>(lround(alpha * directx::maxChannel));
        D3DCOLOR shade = RGBA_MAKE(0, 0, 0, alphaLevel);
        return shade;
    }
    float gain = fog::findSeenFraction(x, y, 0) * seenBrightnessGain;
    D3DCOLOR level = static_cast<D3DCOLOR>(lround(gain * directx::maxChannel));
    D3DCOLOR gray = RGB_MAKE(level, level, level);
    return gray;
}


// `findRowColors` returns the cover colors of `pass` at the first `count` grid corners on grid
// line `row`.
CoverRowColors findRowColors(const MinimapSquare_ &MinimapSquare,
                             int row,
                             int count,
                             CoverPass pass) {

    // The top pixel row shows the largest y coordinate; clamping narrows an uneven final square.
    float pixelY = min<float>(row * gridStepPixels, MinimapSquare.screenHeightPixels);
    float topFraction = pixelY / MinimapSquare.screenHeightPixels;
    float mapY = MinimapSquare.mapBottomM + (1.0f - topFraction) * MinimapSquare.mapSideM;

    CoverRowColors cornersColor = {};
    for (int column = 0; column < count; column++) {
        float pixelX = min<float>(column * gridStepPixels, MinimapSquare.screenWidthPixels);
        float leftFraction = pixelX / MinimapSquare.screenWidthPixels;
        float mapX = MinimapSquare.mapLeftM + leftFraction * MinimapSquare.mapSideM;
        cornersColor[column] = findCoverColor(pass, mapX, mapY);
    }
    return cornersColor;
}


// `drawCoverGrid` draws a cover quad of `pass` for each grid square of `MinimapSquare`, in batches
// of `maxQuads` built in `CoverVertices`, and leaves out the squares of color 0 at all corners.
void drawCoverGrid(IDirect3DDevice7 &Device,
                   span<CoverVertex_> CoverVertices,
                   const MinimapSquare_ &MinimapSquare,
                   CoverPass pass) {

    int columnCount = static_cast<int>(ceil(MinimapSquare.screenWidthPixels / gridStepPixels));
    int rowCount = static_cast<int>(ceil(MinimapSquare.screenHeightPixels / gridStepPixels));
    int cornerCount = columnCount + 1;

    // Reusing the bottom colors as the next top colors computes each grid line once.
    CoverRowColors topCornersColor = findRowColors(MinimapSquare, 0, cornerCount, pass);
    int quadCount = 0;
    for (int row = 0; row < rowCount; row++) {
        CoverRowColors bottomCornersColor =
            findRowColors(MinimapSquare, row + 1, cornerCount, pass);

        // Clamped as in `findRowColors`, so that each corner lies where its color was found.
        float top = min<float>(row * gridStepPixels, MinimapSquare.screenHeightPixels);
        float bottom = min<float>((row + 1) * gridStepPixels, MinimapSquare.screenHeightPixels);
        for (int column = 0; column < columnCount; column++) {
            D3DCOLOR cornersColor[quadCornerCount] = {
                topCornersColor[column],
                topCornersColor[column + 1],
                bottomCornersColor[column],
                bottomCornersColor[column + 1],
            };

            // A square of color 0 at all corners leaves the map image unchanged in both passes.
            bool isClear = ranges::count(cornersColor, D3DCOLOR{0}) == quadCornerCount;
            if (isClear)
                continue;

            float left = min<float>(column * gridStepPixels, MinimapSquare.screenWidthPixels);
            float right =
                min<float>((column + 1) * gridStepPixels, MinimapSquare.screenWidthPixels);

            if (quadCount == maxQuads) {
                drawCoverQuads(Device, CoverVertices, quadCount);
                quadCount = 0;
            }
            fillCoverQuad(CoverVertices, MinimapSquare.screenLeft + left,
                          MinimapSquare.screenTop + top, MinimapSquare.screenLeft + right,
                          MinimapSquare.screenTop + bottom, cornersColor, quadCount);
            quadCount++;
        }
        topCornersColor = bottomCornersColor;
    }
    drawCoverQuads(Device, CoverVertices, quadCount);
}


// `drawMinimapCover` draws the shade and brightening passes of the cover over `MinimapSquare`,
// built in `CoverVertices` and blended onto the map image, then restores the game's device states.
void drawMinimapCover(const MinimapSquare_ &MinimapSquare, span<CoverVertex_> CoverVertices) {
    IDirect3DDevice7 *Device = scene::findDevice();
    if (!Device)
        return;

    // No `SetTexture`, or the game's `gc::textureBindSlot` would name a wrong texture.
    DWORD savedRenderStates[coverRenderStateCount];
    DWORD savedStageStates[coverStageStateCount];
    scene::setRenderStates(Device, coverRenderStates, savedRenderStates);
    scene::setStageStates(Device, coverStageStates, savedStageStates);

    drawCoverGrid(*Device, CoverVertices, MinimapSquare, CoverPass::SHADE);

    // Multiplying the screen color by 1 plus the quad color brightens without a change of hue.
    Device->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_DESTCOLOR);
    Device->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
    drawCoverGrid(*Device, CoverVertices, MinimapSquare, CoverPass::BRIGHTENING);

    scene::restoreStageStates(Device, coverStageStates, savedStageStates);
    scene::restoreRenderStates(Device, coverRenderStates, savedRenderStates);
}


// `hookDrawMinimap` draws the map image of `MapWidget`, then with `fog_of_war` the cover: at once
// for an image copied at once, else after its queued 2D item (`fog::drawImageWithCover`).
void __thiscall hookDrawMinimap(gc::Minimap_ *MapWidget) {
    Orig.drawMinimap(MapWidget);
    if (!MinimapConfig->isFogOfWarOn)
        return;

    // The image of the current minimap state, as in the minimap draw.
    bool isSmall = MapWidget->state == gc::minimapStateSmall;
    const gc::Image2d_ *MapImage = isSmall ? MapWidget->smallImage : MapWidget->largeImage;
    optional<MinimapSquare_> ShownMinimap = readMinimapSquare(*MapWidget);
    if (!MapImage || !ShownMinimap)
        return;

    if (MapImage->isCopiedAtOnce != 0) {
        drawMinimapCover(*ShownMinimap, CoverVertices);
        return;
    }
    // Without a texture, every 2D item without one would match the queued image.
    if (!MapImage->texture)
        return;

    WaitingMinimap = ShownMinimap;
    WaitingTexture = MapImage->texture;
}

}        // --------------------- END namespace ---------------------


// `fog::drawImageWithCover` draws the 2D item `item` through `drawImage`. When the item holds the
// queued map image, it draws the image opaque, then the minimap cover after it.
void fog::drawImageWithCover(gc::DrawImageFunction drawImage, void *renderer, void *item) {
    bool isQueuedImage =
        WaitingMinimap && gc::readPointer(item, gc::itemTexture) == WaitingTexture;
    if (!isQueuedImage) {
        drawImage(renderer, item);
        return;
    }
    // Slot 35 (0x434630) blends items by texture alpha, which would let the scene show through.
    IDirect3DDevice7 *Device = scene::findDevice();
    DWORD savedAlphaOperation = 0;
    DWORD savedAlphaArgument = 0;
    if (Device) {
        Device->GetTextureStageState(0, D3DTSS_ALPHAOP, &savedAlphaOperation);
        Device->GetTextureStageState(0, D3DTSS_ALPHAARG2, &savedAlphaArgument);
        Device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        Device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    }
    drawImage(renderer, item);
    if (Device) {
        Device->SetTextureStageState(0, D3DTSS_ALPHAOP, savedAlphaOperation);
        Device->SetTextureStageState(0, D3DTSS_ALPHAARG2, savedAlphaArgument);
    }
    drawMinimapCover(*WaitingMinimap, CoverVertices);
    WaitingMinimap = nullopt;
}


// `fog::installMinimapHook` hooks the minimap draw, and stores a pointer to `Config`, whose
// `fog_of_war` setting the hook reads at each call.
void fog::installMinimapHook(api::InstallHookFunction installGameHook,
                             const settings::ModConfig_ &Config) {

    MinimapConfig = &Config;
    Orig.drawMinimap = mod::installTypedHook<&hookDrawMinimap>(
        installGameHook, gc::drawMinimapAddress, gc::drawMinimapStolenBytes);
    if (!Orig.drawMinimap)
        mod::writeLog("fog: hook of the minimap draw failed: the minimap shows unexplored ground");
}
