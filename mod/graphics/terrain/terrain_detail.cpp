// Terrain detail range: the "Terrain detail" slider of the video options sets the settings float
// `+0x810`, the full-detail distance of the terrain draw (0x43b7a0). The game limits the slider
// to 100 to 500 m, and the patch below raises its upper end to 1500 m, the upper end of the
// horizon slider.
//
// Like large_textures.cpp, the patch writes code bytes in place: the upper end is an operand of
// one instruction in the video page builder (0x47e380). The patch address and the game code are
// in gc_screen.h, and docs/game/drawing.md, section "Terrain", describes the slider.

#include <cstdint>

#include "mod.h"
#include "core.h"
#include "gc_screen.h"
#include "graphics.h"

using namespace std;

namespace {

// `mov dword ptr [edi + 0x54], 1500.0`, with the float in little-endian order
constexpr uint8_t modTerrainDetailMaxCode[] = {0xc7, 0x47, 0x54, 0x00, 0x80, 0xbb, 0x44};
static_assert(sizeof modTerrainDetailMaxCode == sizeof gc::terrainDetailMaxCode);

constexpr core::CodePatch_ sliderPatch[] = {
    {
        .address = gc::terrainDetailMaxAddress,
        .gameBytes = gc::terrainDetailMaxCode,
        .modBytes = modTerrainDetailMaxCode,
        .byteCount = sizeof gc::terrainDetailMaxCode,
    },
};

constinit bool IsPatched = false;

}        // --------------------- END namespace ---------------------


// `terrain::installDetailRange` writes the mod bytes over the instruction that sets the upper
// end of the slider, and stores whether they were written, for `terrain::stopDetailRange`.
void terrain::installDetailRange() {
    IsPatched = core::installPatches(sliderPatch, "terrain: detail", "the slider ends at 500 m");
    if (IsPatched)
        mod::writeLog("terrain: detail: slider up to 1500 m");
}


// `terrain::stopDetailRange` writes the game bytes back only when `terrain::installDetailRange`
// wrote the mod bytes, so that the slider ends at 500 m again.
void terrain::stopDetailRange() {
    if (!IsPatched)
        return;
    core::removePatches(sliderPatch, "terrain: detail");
    IsPatched = false;
}
