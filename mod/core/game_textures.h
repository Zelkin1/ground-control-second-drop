// The functions of game_textures.cpp store game textures for the mod features. They also keep the
// game's texture array in name order. Without that order, the game's texture lookup would miss
// loaded textures and load copies of them, until the game stops with an error at 4096 textures.
#pragma once

#include "core_api.h"

namespace game_tex {

// Texture that a mod feature stores between frames. A zero-filled `KeptTexture_` holds none.
struct KeptTexture_ {
    void *texture;         // game texture, or `nullptr` when none is loaded
    int generation;        // deletions of all textures before the load of `texture`, plus 1
};

// `game_tex::installHooks` hooks the texture destructor (0x429e50) and the deletion of all
// textures (0x429940), and logs each hook that fails. Called at each core load.
void installHooks(api::InstallHookFunction installGameHook);

// `game_tex::getOrLoad` returns the game texture of the image file `fileName`, or `nullptr`, and
// stores it in `KeptTexture` until all textures are deleted, or for one call without the deletion
// hook.
void *getOrLoad(KeptTexture_ &KeptTexture, const char *fileName);

// `game_tex::readGeneration` returns the texture generation, 1 plus the count of deletions of all
// textures, to store with a texture that a mod feature loads itself.
int readGeneration();

// `game_tex::isGenerationCurrent` returns whether the textures loaded in `generation` are still
// loaded; always false without the deletion hook.
bool isGenerationCurrent(int generation);

}
