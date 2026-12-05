// This file installs function hooks by patching code in memory. The first bytes of a game
// function become a jump to the hook, and a trampoline runs those bytes, then jumps back into
// the function:
//
//   game function:  [jmp hook][nop...][rest of the function]
//                                     ^
//   trampoline:     [stolen bytes][jmp]
//
// gc.exe has no relocations, so its functions are always at the addresses found in the game file.
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "loader.h"

// x86 `jmp rel32`: opcode, then a 4-byte offset from the end of the jump.
#define JUMP_OPCODE 0xe9
#define JUMP_SIZE 5
#define NOP_OPCODE 0x90
// `MAX_STOLEN_BYTES` is the most instruction bytes that one hook may move, and it also sets the
// trampoline size. TODO: confirm why 16 was chosen.
#define MAX_STOLEN_BYTES 16
#define TRAMPOLINE_BYTES (MAX_STOLEN_BYTES + JUMP_SIZE)


// `write_jump` writes a 5-byte relative jump to `target` at `code`.
static void write_jump(uint8_t *code, const void *target) {
    uintptr_t next_instruction = (uintptr_t)&code[JUMP_SIZE];
    int32_t offset = (int32_t)((uintptr_t)target - next_instruction);
    code[0] = JUMP_OPCODE;
    memcpy(&code[1], &offset, sizeof offset);
}


// `loader_install_hook` redirects the function at `address` to `hook` and returns a trampoline
// that runs the original function, or NULL on failure. `stolen_length` must cover whole
// instructions, at least the 5 bytes of the jump; `loader_remove_hook()` frees the trampoline.
void *loader_install_hook(uintptr_t address, int stolen_length, const void *hook) {
    if (stolen_length < JUMP_SIZE || stolen_length > MAX_STOLEN_BYTES)
        return NULL;
    uint8_t *function_code = (uint8_t *)address;

    // The stolen bytes run unchanged at the trampoline address. A relative jump or call among
    // them would therefore reach a wrong address.
    DWORD allocation_type = MEM_COMMIT | MEM_RESERVE;
    uint8_t *trampoline =
        VirtualAlloc(NULL, TRAMPOLINE_BYTES, allocation_type, PAGE_EXECUTE_READWRITE);
    if (!trampoline)
        return NULL;
    memcpy(trampoline, function_code, (size_t)stolen_length);
    write_jump(&trampoline[stolen_length], &function_code[stolen_length]);

    // The game code is read-only and executable. The NOPs fill the rest of the last stolen
    // instruction; otherwise, that space would hold cut instruction bytes.
    DWORD old_protection;
    if (!VirtualProtect(function_code, (SIZE_T)stolen_length, PAGE_EXECUTE_READWRITE,
                        &old_protection))
        return NULL;
    write_jump(function_code, hook);
    memset(&function_code[JUMP_SIZE], NOP_OPCODE, (size_t)(stolen_length - JUMP_SIZE));
    VirtualProtect(function_code, (SIZE_T)stolen_length, old_protection, &old_protection);
    FlushInstructionCache(GetCurrentProcess(), function_code, (SIZE_T)stolen_length);
    return trampoline;
}


// `loader_remove_hook` restores the function at `address` from the stolen bytes at the trampoline
// start, then frees the trampoline. The caller must make sure that no thread runs the hook or
// the trampoline at that moment.
bool loader_remove_hook(uintptr_t address, void *trampoline, int stolen_length) {
    uint8_t *function_code = (uint8_t *)address;
    DWORD old_protection;
    if (!VirtualProtect(function_code, (SIZE_T)stolen_length, PAGE_EXECUTE_READWRITE,
                        &old_protection))
        return false;
    memcpy(function_code, trampoline, (size_t)stolen_length);
    VirtualProtect(function_code, (SIZE_T)stolen_length, old_protection, &old_protection);
    FlushInstructionCache(GetCurrentProcess(), function_code, (SIZE_T)stolen_length);
    VirtualFree(trampoline, 0, MEM_RELEASE);
    return true;
}
