// Large 3D textures: the gc.exe texture load (0x44e010) rounds each image side up to a power of
// two from 8 to 256, and loads a wider or taller image as a 2D offscreen surface. The patch below
// rewrites that rounding and both size limits in place, for sides of up to 2048 pixels.
//
// It writes code bytes rather than using `install_hook`, which runs a C function at a function
// start: the rounding sits in the middle of the function and works on registers. The written
// bytes reference no core code; otherwise, they would point into freed memory after a core
// unload. The game keeps its other texture limits: at most 6 mipmap levels, and a ratio of at
// most 8 between the sides (float at 0x6117bc).
//
// Addresses are code addresses in gc.exe.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "mod.h"

// One run of gc.exe code: the bytes that the expected game build holds at `address`, and the mod
// bytes of the same length written over them.
typedef struct {
    uintptr_t address;
    const uint8_t *game_bytes;
    const uint8_t *mod_bytes;
    size_t byte_count;
} CodePatch;

#define SIZE_ROUNDING_ADDRESS 0x44e092    // start of the rounding for the width and height
#define WIDTH_LIMIT_ADDRESS 0x44e13c      // `cmp eax, 0x100`
#define HEIGHT_LIMIT_ADDRESS 0x44e143     // `cmp edi, 0x100`

// The game rounds the width (eax) and height (edi) with chains of compares, the first starting
// at 256: `cmp eax, 0x80 / jle +7 / mov ebx, 0x100 / jmp ...`. Only the first 32 bytes are
// checked and overwritten; they end inside an instruction that the mod code never reaches.
static const uint8_t GAME_SIZE_ROUNDING[] = {
    0x3d, 0x80, 0x00, 0x00, 0x00, 0x7e, 0x07, 0xbb, 0x00, 0x01, 0x00, 0x00, 0xeb, 0x33, 0x83, 0xf8,
    0x40, 0x7e, 0x07, 0xbb, 0x80, 0x00, 0x00, 0x00, 0xeb, 0x27, 0x83, 0xf8, 0x20, 0x7e, 0x07, 0xbb,
};

// The mod rounding doubles 8 until the result reaches each side, with no upper end. It leaves the
// results where the game chains do: the width in ebx and [esp + 0x14], and the height in ecx,
// which the game stores at 0x44e119. For sides of 1 to 256, the results match those of the game.
//   mov ebx, 8 / cmp ebx, eax / jge +4 / shl ebx, 1 / jmp -8 / mov [esp + 0x14], ebx
//   mov ecx, 8 / cmp ecx, edi / jge +4 / shl ecx, 1 / jmp -8 / jmp 0x44e119
static const uint8_t MOD_SIZE_ROUNDING[] = {
    0xbb, 0x08, 0x00, 0x00, 0x00, 0x39, 0xc3, 0x7d, 0x04, 0xd1, 0xe3, 0xeb, 0xf8, 0x89, 0x5c, 0x24,
    0x14, 0xb9, 0x08, 0x00, 0x00, 0x00, 0x39, 0xf9, 0x7d, 0x04, 0xd1, 0xe1, 0xeb, 0xf8, 0xeb, 0x67,
};

// The game loads an image wider or taller than 256 (0x100) as a 2D surface, which shows white on
// a 3D model. The mod compares the width and height with 2048 (0x800) instead.
static const uint8_t GAME_WIDTH_LIMIT[] = {0x3d, 0x00, 0x01, 0x00, 0x00};
static const uint8_t MOD_WIDTH_LIMIT[] = {0x3d, 0x00, 0x08, 0x00, 0x00};
static const uint8_t GAME_HEIGHT_LIMIT[] = {0x81, 0xff, 0x00, 0x01, 0x00, 0x00};
static const uint8_t MOD_HEIGHT_LIMIT[] = {0x81, 0xff, 0x00, 0x08, 0x00, 0x00};

static const CodePatch CODE_PATCHES[] = {
    {
        .address = SIZE_ROUNDING_ADDRESS,
        .game_bytes = GAME_SIZE_ROUNDING,
        .mod_bytes = MOD_SIZE_ROUNDING,
        .byte_count = sizeof GAME_SIZE_ROUNDING,
    },
    {
        .address = WIDTH_LIMIT_ADDRESS,
        .game_bytes = GAME_WIDTH_LIMIT,
        .mod_bytes = MOD_WIDTH_LIMIT,
        .byte_count = sizeof GAME_WIDTH_LIMIT,
    },
    {
        .address = HEIGHT_LIMIT_ADDRESS,
        .game_bytes = GAME_HEIGHT_LIMIT,
        .mod_bytes = MOD_HEIGHT_LIMIT,
        .byte_count = sizeof GAME_HEIGHT_LIMIT,
    },
};

#define CODE_PATCH_COUNT (sizeof CODE_PATCHES / sizeof CODE_PATCHES[0])

// True while the mod bytes are in the game code.
static bool is_patched;


// `write_code` copies `byte_count` bytes over gc.exe code at `address`, then restores the page
// protection and flushes the instruction cache. Returns false if the code page cannot be made
// writable.
static bool write_code(uintptr_t address, const uint8_t *bytes, size_t byte_count) {
    void *target = (void *)address;
    DWORD old_protection;
    if (!VirtualProtect(target, byte_count, PAGE_EXECUTE_READWRITE, &old_protection))
        return false;
    memcpy(target, bytes, byte_count);
    VirtualProtect(target, byte_count, old_protection, &old_protection);
    FlushInstructionCache(GetCurrentProcess(), target, byte_count);
    return true;
}


// `write_all_patches` writes the mod bytes of each patch if `is_mod_code` is true, else the game
// bytes, and logs each write that fails.
static void write_all_patches(bool is_mod_code) {
    for (size_t patch_index = 0; patch_index < CODE_PATCH_COUNT; patch_index++) {
        const CodePatch *patch = &CODE_PATCHES[patch_index];
        const uint8_t *bytes = is_mod_code ? patch->mod_bytes : patch->game_bytes;
        if (!write_code(patch->address, bytes, patch->byte_count))
            write_log("large textures: could not write the code at 0x%x",
                      (unsigned)patch->address);
    }
}


void install_large_textures(void) {
    // All game bytes are checked before any write. On another gc.exe build, the mod bytes would
    // land in unknown code.
    for (size_t patch_index = 0; patch_index < CODE_PATCH_COUNT; patch_index++) {
        const CodePatch *patch = &CODE_PATCHES[patch_index];
        if (memcmp((const void *)patch->address, patch->game_bytes, patch->byte_count) != 0) {
            write_log("large textures: unexpected code at 0x%x; textures stay at most 256 pixels",
                      (unsigned)patch->address);
            return;
        }
    }
    write_all_patches(true);
    is_patched = true;
    write_log("large textures: on, up to 2048 pixels per side");
}


void stop_large_textures(void) {
    if (!is_patched)
        return;
    write_all_patches(false);
    is_patched = false;
}
