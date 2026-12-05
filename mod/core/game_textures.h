#ifndef GAME_TEXTURES_H
#define GAME_TEXTURES_H

// The functions of game_textures.c keep game textures for the mod features. They also keep the
// game's texture array in name order. Without that order, the game's texture lookup would miss
// loaded textures and load copies of them, until it stops at its limit of 4096 textures.

#include "core_api.h"

// Texture that a mod feature keeps between frames. `generation` identifies the period between two
// deletions of all textures in which `texture` was loaded. A zero-filled `KeptTexture` holds no
// texture.
typedef struct {
    void *texture;
    int generation;
} KeptTexture;

// `game_textures_install_hooks` hooks the game texture destructor and the deletion of all
// textures. It writes a log line for each hook that fails.
void game_textures_install_hooks(InstallHookFunction install_hook);

// `game_textures_get` returns the game texture of the image file `file_name`, or NULL when it
// cannot be loaded. It returns the texture in `kept` while no deletion of all textures has run
// since its load, and otherwise loads the texture and stores it in `kept`. Without the deletion
// hook, it loads the texture at each call.
void *game_textures_get(KeptTexture *kept, const char *file_name);

#endif
