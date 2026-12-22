// This file installs function hooks by patching code in memory. The first bytes of a game
// function become a jump to the hook, and a trampoline runs those bytes, then jumps back into
// the function:
//
//   game function:  [jmp hook][nop...][rest of the function]
//                                     ^
//   trampoline:     [stolen bytes][jmp]
//
// gc.exe has no relocations, so that its functions always load at the addresses in its file.
#include <cstdint>
#include <cstring>
#include <windows.h>

#include "loader.h"
#include "mod.h"
#include "protected_memory.h"

using namespace std;

namespace {

// x86 `jmp rel32`: opcode, then a 4-byte offset from the end of the jump.
constexpr int jumpOpcode = 0xe9;
constexpr int jumpLength = 5;
constexpr int nopOpcode = 0x90;            // x86 one-byte `nop`
constexpr int maxStolenLength = 16;        // most code bytes one hook may move; TODO: confirm 16
constexpr int trampolineLength = maxStolenLength + jumpLength;
static_assert(sizeof(void *) == 4, "a rel32 jump reaches every address only in 32-bit code");


// `writeJump` writes a 5-byte relative jump to `target` into `code`, for the jump to run at
// `jumpAddress`.
void writeJump(uint8_t *code, uintptr_t jumpAddress, const void *target) {
    uintptr_t nextAddress = jumpAddress + jumpLength;
    int32_t offset = static_cast<int32_t>(reinterpret_cast<uintptr_t>(target) - nextAddress);
    code[0] = jumpOpcode;
    memcpy(&code[1], &offset, sizeof offset);
}

}        // --------------------- END namespace ---------------------


// `loader::installHook` redirects the function at `address` to `hook`, and returns a trampoline
// that runs the original function, or `nullptr` on failure. `loader::removeHook` frees it.
void *loader::installHook(uintptr_t address, int stolenLength, const void *hook) {
    if (stolenLength < jumpLength || stolenLength > maxStolenLength)
        return nullptr;

    // The trampoline of a second hook would hold a copy of the first jump, with a wrong target.
    auto code = reinterpret_cast<uint8_t *>(address);
    if (code[0] == jumpOpcode) {
        mod::writeLog("loader: 0x%x starts with a jump: it is already hooked, and the new hook is "
                      "not installed",
                      address);
        return nullptr;
    }

    auto trampoline = static_cast<uint8_t *>(
        VirtualAlloc(nullptr, trampolineLength, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!trampoline)
        return nullptr;

    // Copied unchanged, a relative jump or call among the stolen bytes would miss its target.
    memcpy(trampoline, code, static_cast<size_t>(stolenLength));
    uint8_t *returnJump = &trampoline[stolenLength];
    writeJump(returnJump, reinterpret_cast<uintptr_t>(returnJump), &code[stolenLength]);

    // NOPs fill the stolen bytes after the jump, so that they hold no cut instruction.
    uint8_t patch[maxStolenLength];
    writeJump(patch, address, hook);
    memset(&patch[jumpLength], nopOpcode, static_cast<size_t>(stolenLength - jumpLength));
    if (!memory::writeProtected(code, patch, stolenLength)) {
        VirtualFree(trampoline, 0, MEM_RELEASE);
        return nullptr;
    }
    return trampoline;
}


// `loader::removeHook` copies the bytes that the hook overwrote from the trampoline back to
// `address`, then frees the trampoline. No thread may run it or the hook during the call.
bool loader::removeHook(uintptr_t address, void *trampoline, int stolenLength) {
    auto code = reinterpret_cast<void *>(address);
    if (!memory::writeProtected(code, trampoline, stolenLength))
        return false;
    VirtualFree(trampoline, 0, MEM_RELEASE);
    return true;
}
