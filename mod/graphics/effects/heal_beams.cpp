// The mod draws heal beams at half the game width. On the client, each heal shows a flashing
// beam between the healer and the healed unit (docs/game/entities.md, "Healers"). The mod
// rewrites the two game instructions that set the beam width at its ends, and writes the game
// bytes back at a core unload.
//
// The game instructions are in gc_drawing.h. At the healer, the mod `mov` writes the width 0.75
// in place of 1.5. At the healed unit, the mod `fmul` multiplies the unit radius by the game
// float 0.75 (`gc::threeQuartersAddress`), because the factor 1.5 that the game reads there
// (0x6116c4) is also the heuristic weight of the path search.
//
// Addresses are locations in gc.exe.

#include <cstdint>

#include "mod.h"
#include "core.h"
#include "gc_drawing.h"
#include "graphics.h"

using namespace std;

namespace {

// Mod code: `mov dword ptr [esi + 0x20], 0.75` and `fmul dword ptr [0x611f30]`
constexpr uint8_t modStartWidthCode[] = {0xc7, 0x46, 0x20, 0x00, 0x00, 0x40, 0x3f};
constexpr uint8_t modEndWidthFactorCode[] = {0xd8, 0x0d, 0x30, 0x1f, 0x61, 0x00};

static_assert(sizeof modStartWidthCode == sizeof gc::healBeamStartWidthCode);
static_assert(sizeof modEndWidthFactorCode == sizeof gc::healBeamEndWidthFactorCode);
static_assert(modEndWidthFactorCode[2] + 0x100 * modEndWidthFactorCode[3] +
                      0x10000 * modEndWidthFactorCode[4] ==
                  gc::threeQuartersAddress,
              "the mod fmul reads the game float 0.75");

constexpr core::CodePatch_ beamPatches[] = {
    {
        .address = gc::healBeamStartWidthAddress,
        .gameBytes = gc::healBeamStartWidthCode,
        .modBytes = modStartWidthCode,
        .byteCount = sizeof gc::healBeamStartWidthCode,
    },
    {
        .address = gc::healBeamEndWidthFactorAddress,
        .gameBytes = gc::healBeamEndWidthFactorCode,
        .modBytes = modEndWidthFactorCode,
        .byteCount = sizeof gc::healBeamEndWidthFactorCode,
    },
};

constinit bool IsPatched = false;

}        // --------------------- END namespace ---------------------


// `beams::installWidth` records in `IsPatched` whether the mod bytes went in, because
// `beams::stopWidth` writes the game bytes back only then.
void beams::installWidth() {
    IsPatched =
        core::installPatches(beamPatches, "heal_beams", "the beams are drawn at the game width");
    if (IsPatched)
        mod::writeLog("heal_beams: half width");
}


// `beams::stopWidth` writes the game bytes back before a core unload, if `beams::installWidth`
// wrote the mod bytes.
void beams::stopWidth() {
    if (!IsPatched)
        return;
    core::removePatches(beamPatches, "heal_beams");
    IsPatched = false;
}
