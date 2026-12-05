// The mod draws heal beams at half the game width. On the client, each heal shows a flashing
// beam between the healer and the healed unit (docs/game/entities.md, "Healers"). The mod
// rewrites the two game instructions that set the beam width at its ends, and writes the game
// bytes back at a core unload.
//
// Addresses are locations in gc.exe.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mod.h"
#include "core.h"
#include "gc_drawing.h"
#include "graphics.h"

// The client heal beam constructor (0x4d8ba0) sets the width 1.5 at the healer with
// `mov dword ptr [esi + 0x20], 1.5` at `HEAL_BEAM_START_WIDTH_ADDRESS`. Its update (0x4d8d70)
// sets the width at the healed unit to the unit radius times the float at 0x6116c4 (1.5), with
// the `fmul` at `HEAL_BEAM_END_WIDTH_FACTOR_ADDRESS`.

// `CodePatch` is one rewritten game instruction: its address, and its game and mod bytes.
typedef struct {
    uintptr_t address;
    const uint8_t *game_bytes;
    const uint8_t *mod_bytes;
    size_t byte_count;
} CodePatch;

// The mod start width is the float 0.75 (0x3f400000). The mod `fmul` reads a read-only game
// float of 0.75 (0x611f30) instead of the 1.5. The path search uses the float at 0x6116c4 as its
// heuristic weight. Writing 0.75 into that float would also change the path search.
static const uint8_t GAME_START_WIDTH[] = {0xc7, 0x46, 0x20, 0x00, 0x00, 0xc0, 0x3f};
static const uint8_t MOD_START_WIDTH[] = {0xc7, 0x46, 0x20, 0x00, 0x00, 0x40, 0x3f};
static const uint8_t GAME_END_WIDTH_FACTOR[] = {0xd8, 0x0d, 0xc4, 0x16, 0x61, 0x00};
static const uint8_t MOD_END_WIDTH_FACTOR[] = {0xd8, 0x0d, 0x30, 0x1f, 0x61, 0x00};

static const CodePatch BEAM_PATCHES[] = {
    {
        .address = HEAL_BEAM_START_WIDTH_ADDRESS,
        .game_bytes = GAME_START_WIDTH,
        .mod_bytes = MOD_START_WIDTH,
        .byte_count = sizeof GAME_START_WIDTH,
    },
    {
        .address = HEAL_BEAM_END_WIDTH_FACTOR_ADDRESS,
        .game_bytes = GAME_END_WIDTH_FACTOR,
        .mod_bytes = MOD_END_WIDTH_FACTOR,
        .byte_count = sizeof GAME_END_WIDTH_FACTOR,
    },
};
#define BEAM_PATCH_COUNT (sizeof BEAM_PATCHES / sizeof BEAM_PATCHES[0])

static bool is_patched;


// `heal_beams_install_beam_width` writes the mod bytes of both patches, only when both places hold
// the game bytes. Other bytes there would be other instructions, and the mod bytes could break
// them.
void heal_beams_install_beam_width(void) {
    for (size_t patch_index = 0; patch_index < BEAM_PATCH_COUNT; patch_index++) {
        const CodePatch *patch = &BEAM_PATCHES[patch_index];
        if (memcmp((const void *)patch->address, patch->game_bytes, patch->byte_count) != 0) {
            mod_write_log("heal_beams: unexpected code at 0x%x; the beams keep the game width",
                          (unsigned)patch->address);
            return;
        }
    }
    for (size_t patch_index = 0; patch_index < BEAM_PATCH_COUNT; patch_index++) {
        const CodePatch *patch = &BEAM_PATCHES[patch_index];
        core_write_game_code(patch->address, patch->mod_bytes, patch->byte_count);
    }
    is_patched = true;
    mod_write_log("heal_beams: half width");
}


// `heal_beams_stop_beam_width` writes the game bytes back before a core unload, if
// `heal_beams_install_beam_width` wrote the mod bytes.
void heal_beams_stop_beam_width(void) {
    if (!is_patched)
        return;
    for (size_t patch_index = 0; patch_index < BEAM_PATCH_COUNT; patch_index++) {
        const CodePatch *patch = &BEAM_PATCHES[patch_index];
        core_write_game_code(patch->address, patch->game_bytes, patch->byte_count);
    }
    is_patched = false;
}
