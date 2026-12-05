// game_textures.c fixes the removal of a texture from the game's texture array, and keeps the
// textures of mod features until the game deletes all textures. The array layout and the game
// functions are described in docs/game/drawing.md ("Texture loading").

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "mod.h"
#include "game_object.h"
#include "game_textures.h"
#include "gc_drawing.h"
#include "gc_markers.h"

typedef void(THISCALL *DestroyTextureFunction)(void *texture);
typedef void (*DeleteAllTexturesFunction)(void);

static DestroyTextureFunction game_destroy_texture;
static DeleteAllTexturesFunction game_delete_all_textures;
// Number of deletions of all textures, plus 1. A zero-filled `KeptTexture` then never matches it.
static int texture_generation = 1;


// `remove_texture_in_order` removes `texture` from the game's texture array and moves the later
// entries down by one. The array then stays in name order.
static void remove_texture_in_order(const void *texture) {
    // The array holds `*texture_count` texture pointers, sorted by texture name. The game
    // destructor would move the last entry into the gap. The binary search of
    // `Texture::GetTexture` (0x429980) would then miss loaded textures and load copies of them,
    // until the game stops at its limit of 4096 textures.
    void **textures = *(void ***)TEXTURE_ARRAY_ADDRESS;
    int *texture_count = (int *)TEXTURE_COUNT_ADDRESS;
    for (int texture_index = 0; texture_index < *texture_count; texture_index++) {
        if (textures[texture_index] != texture)
            continue;
        size_t moved_bytes = (size_t)(*texture_count - texture_index - 1) * sizeof(void *);
        memmove((void *)&textures[texture_index], (const void *)&textures[texture_index + 1],
                moved_bytes);
        (*texture_count)--;
        return;
    }
}


// `hook_destroy_texture` replaces the game texture destructor (0x429e50). It removes `texture`
// from the array in name order first. The game destructor then finds no array entry to move, and
// it still releases the device texture and unlinks the texture (TODO: confirm).
static void THISCALL hook_destroy_texture(void *texture) {
    remove_texture_in_order(texture);
    game_destroy_texture(texture);
}


// `hook_delete_all_textures` replaces the deletion of all textures (0x429940). It starts a new
// texture generation, and `game_textures_get` then loads each kept texture again.
static void hook_delete_all_textures(void) {
    texture_generation++;
    game_delete_all_textures();
}


// `game_textures_install_hooks` hooks the texture destructor and the deletion of all textures,
// and logs each failed hook.
void game_textures_install_hooks(InstallHookFunction install_hook) {
    game_destroy_texture =
        install_hook(DESTROY_TEXTURE_ADDRESS, DESTROY_TEXTURE_STOLEN_BYTES, hook_destroy_texture);
    game_delete_all_textures = install_hook(
        DELETE_ALL_TEXTURES_ADDRESS, DELETE_ALL_TEXTURES_STOLEN_BYTES, hook_delete_all_textures);
    if (!game_destroy_texture)
        mod_write_log("game textures: texture destructor hook failed");
    if (!game_delete_all_textures)
        mod_write_log("game textures: deletion hook failed, textures looked up each frame");
}


// `game_textures_get` returns the texture in `kept` while its generation is current, and
// otherwise loads it again with the game texture loader.
void *game_textures_get(KeptTexture *kept, const char *file_name) {
    // Without the deletion hook, a mission load could free the kept texture without a change of
    // `texture_generation`, and `kept` would then point to freed memory.
    bool is_kept_valid =
        kept->texture && kept->generation == texture_generation && game_delete_all_textures;
    if (is_kept_valid)
        return kept->texture;
    kept->texture = gc_load_game_texture(file_name);
    kept->generation = texture_generation;
    return kept->texture;
}
