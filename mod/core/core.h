// This header declares the core services besides the hooks: the private heap of the core,
// which the loader destroys, and the code patches that the mod features write over gc.exe code.

#pragma once

#include <cstdint>
#include <span>

namespace core {

// Private heap of the core (heap.cpp).

// `core::getHeap` returns the private heap of all core allocations, without creating it, or
// `nullptr` when the core never allocated. The loader destroys it after it unloads the core.
void *getHeap();

// Code patches of gc.exe (code_patch.cpp).

// One run of gc.exe code and the mod bytes that `core::installPatches` writes over it.
struct CodePatch_ {
    uintptr_t address;               // first byte of the run in gc.exe
    const uint8_t *gameBytes;        // bytes that the expected game build holds at `address`
    const uint8_t *modBytes;         // bytes of the same length written over them
    int byteCount;                   // length of `gameBytes` and of `modBytes`
};

// `core::installPatches` writes the mod bytes of all `Patches`, or none when an address holds
// other bytes or a write fails, which it logs after `logPrefix`, ending with `unpatchedNote`.
// The core reads `Patches` and `logPrefix` again at its unload: they must be constants.
[[nodiscard]] bool installPatches(std::span<const CodePatch_> Patches,
                                  const char *logPrefix,
                                  const char *unpatchedNote);

// `core::removeAllPatches`, called once before a core unload, writes the game bytes back over the
// patches of every successful `core::installPatches` call, and logs each failed write.
void removeAllPatches();

}
