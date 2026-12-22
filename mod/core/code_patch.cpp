// `core::installPatches` writes code patches over gc.exe instructions, and
// `core::removeAllPatches` writes the game bytes back. The features that rewrite game instructions
// in place (heal_beams.cpp, large_textures.cpp, terrain_detail.cpp, resolution.cpp) install their
// patches, and core.cpp removes them all, while gc.exe runs a single thread, so that no thread
// executes the code during a write.

#include <array>
#include <cstddef>
#include <cstring>
#include <span>

#include "mod.h"
#include "core.h"
#include "protected_memory.h"

using namespace std;

namespace {

constexpr int maxPatchTables = 8;        // `core::installPatches` calls at one core load; chosen

// Patches of one successful `core::installPatches` call.
struct InstalledPatchTable_ {
    span<const core::CodePatch_> patches;
    const char *logPrefix = nullptr;
};

constinit array<InstalledPatchTable_, maxPatchTables> InstalledPatchTables = {};

constinit int InstalledTableCount = 0;


// `getPatchCode` returns the gc.exe code that `Patch` rewrites. gc.exe has no relocations, so
// that its code is always at the address found in the game file.
void *getPatchCode(const core::CodePatch_ &Patch) {
    void *code = reinterpret_cast<void *>(Patch.address);
    return code;
}


// `removePatches` writes the game bytes back over each patch, and logs each failed write
// without stopping, so that the other patches are still removed.
void removePatches(span<const core::CodePatch_> Patches, const char *logPrefix) {
    for (const core::CodePatch_ &Patch : Patches) {
        if (!memory::writeProtected(getPatchCode(Patch), Patch.gameBytes, Patch.byteCount))
            mod::writeLog("%s: could not write the game code back at 0x%x", logPrefix,
                          Patch.address);
    }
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
        removePatches(Patches.first(static_cast<size_t>(i)), logPrefix);
        return false;
    }
    InstalledPatchTables[InstalledTableCount] = {
        .patches = Patches,
        .logPrefix = logPrefix,
    };
    InstalledTableCount++;
    return true;
}


// `core::removeAllPatches` removes the patch tables that `core::installPatches` recorded, and
// clears the record.
void core::removeAllPatches() {
    for (int i = 0; i < InstalledTableCount; i++) {
        removePatches(InstalledPatchTables[i].patches, InstalledPatchTables[i].logPrefix);
    }
    InstalledTableCount = 0;
}
