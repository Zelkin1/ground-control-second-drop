// `core_write_game_code` writes bytes over gc.exe code. The features that rewrite game
// instructions in place (large_textures.c, terrain_detail.c) call it.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "core.h"


// `core_write_game_code` makes the code pages writable for the copy, then restores their
// protection. It also flushes the instruction cache; otherwise, the processor could still run the
// old instructions.
bool core_write_game_code(uintptr_t address, const uint8_t *bytes, size_t byte_count) {
    void *target = (void *)address;
    DWORD old_protection;
    if (!VirtualProtect(target, byte_count, PAGE_EXECUTE_READWRITE, &old_protection))
        return false;
    memcpy(target, bytes, byte_count);
    VirtualProtect(target, byte_count, old_protection, &old_protection);
    FlushInstructionCache(GetCurrentProcess(), target, byte_count);
    return true;
}
