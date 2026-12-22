#pragma once

// Capture of the unit shadows for the grass draw: a hook on the game's shadow part draw records
// the ground outline of each shadow polygon, and the grass draw darkens each tuft piece whose
// ground line lies inside one. Because the game draws the model shadows after the grass, the
// grass draw tests the shadows recorded during the previous scene draw. The shadow of a moving
// unit reaches the grass one frame late, or two frames late when the grass of the current frame
// was built during the previous frame (grass.cpp). Positions are map positions in meters.

#include <span>

#include "core_api.h"

namespace grass {

constexpr int maxShadowSpans = 32;           // most spans of one tuft ground line
constexpr int maxBlockShadows = 2048;        // most shadow polygons picked for one grass block

// A recorded shadow polygon, defined in grass_shadows.cpp.
struct ShadowPolygon_;

// The shadow polygons near one grass block, valid until the next `grass::startShadowFrame`.
struct BlockShadows_ {
    const ShadowPolygon_ *polygons[maxBlockShadows];        // from `grass::pickBlockShadows`
    int polygonCount;
};

// A piece of a tuft ground line that lies wholly inside or outside the unit shadows.
struct ShadowSpan_ {
    float startFraction;        // fraction of the line length, from 0 at its start to 1 at its end
    float endFraction;
    bool isShaded;
};

// `grass::installShadowHook` hooks the game's shadow part draw (0x450550) once at core load. A
// failed hook is logged, and the grass is drawn without unit shadows.
void installShadowHook(api::InstallHookFunction installGameHook);

// `grass::startShadowFrame` selects the shadows recorded since the previous call for the grass
// tests, and starts a new recording. Called before each grass draw, while no build job runs.
void startShadowFrame();

// `grass::pickBlockShadows` fills `Shadows` with up to `maxBlockShadows` polygons whose bounding
// box overlaps block (`blockX`, `blockY`), counted in blocks of `blockSideM` from the map origin.
void pickBlockShadows(BlockShadows_ &Shadows, int blockX, int blockY);

// `grass::splitByUnitShadow` cuts the line from (`startX`, `startY`) to (`endX`, `endY`) into
// gapless `Spans` of alternating shade, and returns their count, 1 to `maxShadowSpans`.
int splitByUnitShadow(const BlockShadows_ &Shadows,
                      float startX,
                      float startY,
                      float endX,
                      float endY,
                      std::span<ShadowSpan_, maxShadowSpans> Spans);

}
