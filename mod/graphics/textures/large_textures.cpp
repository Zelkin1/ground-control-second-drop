// Large 3D textures: the gc.exe texture load (0x44e010) rounds each image side up to a power of
// two from 8 to 256, and loads a wider or taller image as a 2D offscreen surface, which is drawn
// white on a 3D model. The patches below rewrite that rounding and both size limits in place, for
// sides of up to 2048 pixels.
//
// The mod rounding doubles 8 until the result reaches the side, with no upper end, which gives the
// results of the game for sides of 1 to 256. It stores the width in ebx and at [esp + 0x14], and
// the height in ecx, as the game rounding does, then jumps to the game code at 0x44e119, which
// stores the height. The 32 overwritten game bytes end inside an instruction that the mod code
// never reaches.
//
// The patches are written as code bytes rather than with `loader::installHook`, which runs a hook
// function at a function start, because the rounding sits in the middle of the function and works
// on registers. The written bytes reference no core code; otherwise, they would point into freed
// memory after a core unload. The other texture limits of the game apply: at most 6 mipmap levels,
// and a ratio of at most 8 between the sides (float at 0x6117bc).
//
// Addresses are locations in gc.exe.

#include <cstdint>

#include "mod.h"
#include "core.h"
#include "gc_drawing.h"
#include "graphics.h"

using namespace std;

namespace {

// Mod rounding of the width, then of the height, written over the game rounding:
//   mov ebx, 8 / cmp ebx, eax / jge +4 / shl ebx, 1 / jmp -8 / mov [esp + 0x14], ebx
//   mov ecx, 8 / cmp ecx, edi / jge +4 / shl ecx, 1 / jmp -8 / jmp 0x44e119
constexpr uint8_t modSizeRoundingCode[] = {
    0xbb, 0x08, 0x00, 0x00, 0x00, 0x39, 0xc3, 0x7d, 0x04, 0xd1, 0xe3, 0xeb, 0xf8, 0x89, 0x5c, 0x24,
    0x14, 0xb9, 0x08, 0x00, 0x00, 0x00, 0x39, 0xf9, 0x7d, 0x04, 0xd1, 0xe1, 0xeb, 0xf8, 0xeb, 0x67,
};

// Size limit tests of the width and the height, with 2048 (0x800) in place of 256 (0x100).
constexpr uint8_t modWidthLimitCode[] = {0x3d, 0x00, 0x08, 0x00, 0x00};
constexpr uint8_t modHeightLimitCode[] = {0x81, 0xff, 0x00, 0x08, 0x00, 0x00};

static_assert(sizeof modSizeRoundingCode == sizeof gc::textureSizeRoundingCode);
static_assert(sizeof modWidthLimitCode == sizeof gc::textureWidthLimitCode);
static_assert(sizeof modHeightLimitCode == sizeof gc::textureHeightLimitCode);

constexpr core::CodePatch_ textureSizePatches[] = {
    {
        .address = gc::textureSizeRoundingAddress,
        .gameBytes = gc::textureSizeRoundingCode,
        .modBytes = modSizeRoundingCode,
        .byteCount = sizeof gc::textureSizeRoundingCode,
    },
    {
        .address = gc::textureWidthLimitAddress,
        .gameBytes = gc::textureWidthLimitCode,
        .modBytes = modWidthLimitCode,
        .byteCount = sizeof gc::textureWidthLimitCode,
    },
    {
        .address = gc::textureHeightLimitAddress,
        .gameBytes = gc::textureHeightLimitCode,
        .modBytes = modHeightLimitCode,
        .byteCount = sizeof gc::textureHeightLimitCode,
    },
};

constinit bool IsPatched = false;

}        // --------------------- END namespace ---------------------


// `tex::installLarge` writes the rounding and both size limits, or none of them, and stores in
// `IsPatched` whether they were written, for `tex::stopLarge`.
void tex::installLarge() {
    IsPatched = core::installPatches(textureSizePatches, "textures: large",
                                     "textures are limited to 256 pixels");
    if (IsPatched)
        mod::writeLog("textures: large: on, up to 2048 pixels per side");
}


// `tex::stopLarge` writes the game bytes back only if `tex::installLarge` wrote the mod bytes.
void tex::stopLarge() {
    if (!IsPatched)
        return;
    core::removePatches(textureSizePatches, "textures: large");
    IsPatched = false;
}
