// `core::installPatches` writes code patches over gc.exe instructions, and `core::removePatches`
// writes the game bytes back. The features that rewrite game instructions in place
// (heal_beams.cpp, large_textures.cpp, terrain_detail.cpp, resolution.cpp) call them while gc.exe
// runs a single thread, so that no thread executes the code during a write.

#include <cstddef>
#include <cstring>
#include <span>

#include "mod.h"
#include "core.h"
#include "protected_memory.h"

using namespace std;

namespace {

// `getPatchCode` returns the gc.exe code that `Patch` rewrites. gc.exe has no relocations, so
// that its code is always at the address found in the game file.
void *getPatchCode(const core::CodePatch_ &Patch) {
    void *code = reinterpret_cast<void *>(Patch.address);
    return code;
}

}        // --------------------- END namespace ---------------------


// `core::installPatches` checks all patches before it writes any. After a failed write, it writes
// the game bytes back over the patches that it wrote, so that no half-patched code runs.
bool core::installPatches(span<const core::CodePatch_> Patches,
                          const char *logPrefix,
                          const char *unpatchedNote) {

    for (const core::CodePatch_ &Patch : Patches) {
        bool isGameCode = memcmp(getPatchCode(Patch), Patch.gameBytes,
                                 static_cast<size_t>(Patch.byteCount)) == 0;
        if (!isGameCode) {
            mod::writeLog("%s: unexpected code at 0x%x; %s", logPrefix, Patch.address,
                          unpatchedNote);
            return false;
        }
    }
    for (int i = 0; i < ssize(Patches); i++) {
        if (memory::writeProtected(getPatchCode(Patches[i]), Patches[i].modBytes,
                                   Patches[i].byteCount))
            continue;
        mod::writeLog("%s: could not write the code at 0x%x; %s", logPrefix, Patches[i].address,
                      unpatchedNote);
        core::removePatches(Patches.first(static_cast<size_t>(i)), logPrefix);
        return false;
    }
    return true;
}


// `core::removePatches` writes the game bytes back over each patch, and logs each failed write
// without stopping, so that the other patches are still removed.
void core::removePatches(span<const core::CodePatch_> Patches, const char *logPrefix) {
    for (const core::CodePatch_ &Patch : Patches) {
        if (!memory::writeProtected(getPatchCode(Patch), Patch.gameBytes, Patch.byteCount))
            mod::writeLog("%s: could not write the game code back at 0x%x", logPrefix,
                          Patch.address);
    }
}
