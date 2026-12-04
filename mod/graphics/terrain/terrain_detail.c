// Terrain detail range: the "Terrain detail" slider of the video options sets the settings float
// `+0x810`, the full-detail distance of the terrain draw (0x43b7a0). The game limits the slider
// to 100 to 500 m, and the patch below raises its upper end to 1500 m, the upper end of the
// horizon slider.
//
// Like large_textures.c, it writes code bytes in place: the upper end is an operand of one
// instruction in the video page builder (0x47e380). Addresses are code addresses in gc.exe, and
// the formats are in docs/game/drawing.md, section "Terrain".

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mod.h"

// The video page builder sets the upper end of the slider with
// `mov dword ptr [edi + 0x54], 500.0`. The mod bytes hold 1500.0 (0x44bb8000) as the operand,
// in the same little-endian order.
#define TERRAIN_DETAIL_MAX_ADDRESS 0x47e54a

static const uint8_t GAME_TERRAIN_DETAIL_MAX[] = {0xc7, 0x47, 0x54, 0x00, 0x00, 0xfa, 0x43};
static const uint8_t MOD_TERRAIN_DETAIL_MAX[] = {0xc7, 0x47, 0x54, 0x00, 0x80, 0xbb, 0x44};

// True while the mod bytes are in the game code.
static bool is_patched;


// `install_terrain_detail_range` writes the mod bytes over the slider limit. On another gc.exe
// build, the game bytes would differ, and it then leaves the code unchanged and logs it.
void install_terrain_detail_range(void) {
    const void *code = (const void *)TERRAIN_DETAIL_MAX_ADDRESS;
    if (memcmp(code, GAME_TERRAIN_DETAIL_MAX, sizeof GAME_TERRAIN_DETAIL_MAX) != 0) {
        write_log("terrain detail: unexpected code at 0x%x; the slider keeps 500 m",
                  (unsigned)TERRAIN_DETAIL_MAX_ADDRESS);
        return;
    }
    if (!write_game_code(TERRAIN_DETAIL_MAX_ADDRESS, MOD_TERRAIN_DETAIL_MAX,
                         sizeof MOD_TERRAIN_DETAIL_MAX)) {
        write_log("terrain detail: could not write the code; the slider keeps 500 m");
        return;
    }
    is_patched = true;
    write_log("terrain detail: slider up to 1500 m");
}


// `stop_terrain_detail_range` writes the game bytes back after `install_terrain_detail_range`
// patched the code, and the slider ends at 500 m again.
void stop_terrain_detail_range(void) {
    if (!is_patched)
        return;
    write_game_code(TERRAIN_DETAIL_MAX_ADDRESS, GAME_TERRAIN_DETAIL_MAX,
                    sizeof GAME_TERRAIN_DETAIL_MAX);
    is_patched = false;
}
