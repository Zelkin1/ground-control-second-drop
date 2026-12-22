// game_textures.cpp removes each destroyed texture from the game's texture array, which is sorted
// by name, without breaking that order. It also stores the textures of mod features until the
// game deletes all textures. The array layout and the game functions are described in
// docs/game/drawing.md ("Texture loading").

#include <algorithm>

#include "mod.h"
#include "game_object.h"
#include "game_textures.h"
#include "gc_drawing.h"
#include "gc_markers.h"

using namespace std;

namespace {

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::DestroyTextureFunction destroyTexture = nullptr;
    gc::DeleteAllTexturesFunction deleteAllTextures = nullptr;
};

constinit Originals_ Orig;

// Count of deletions of all textures, plus 1, so that a zero-filled `KeptTexture_` never matches.
constinit int TextureGeneration = 1;


// `removeTextureInOrder` removes `texture` from the game's texture array, which is sorted by
// name, and moves each entry after it down by one index, so that the sort order is unchanged.
void removeTextureInOrder(const void *texture) {
    // The game's destructor would fill the gap with the final entry and break binary searches.
    void **textures = gc::readTextureArray();
    int *countSlot = gc::getTextureCountSlot();
    for (int i = 0; i < *countSlot; i++) {
        if (textures[i] != texture)
            continue;
        copy(&textures[i + 1], &textures[*countSlot], &textures[i]);
        (*countSlot)--;
        return;
    }
}


// `hookDestroyTexture` removes `texture` from the game's texture array, then calls the texture
// destructor (0x429e50), which releases and unlinks it and finds no entry to move (TODO: confirm).
void __thiscall hookDestroyTexture(void *texture) {
    removeTextureInOrder(texture);
    Orig.destroyTexture(texture);
}


// `hookDeleteAllTextures` replaces the deletion of all textures (0x429940). It adds 1 to the
// texture generation, so that the next `game_tex::getOrLoad` call loads each kept texture again.
void hookDeleteAllTextures() {
    TextureGeneration++;
    Orig.deleteAllTextures();
}

}        // --------------------- END namespace ---------------------


// `game_tex::installHooks` hooks the texture destructor and the deletion of all textures,
// and logs each failed hook.
void game_tex::installHooks(api::InstallHookFunction installGameHook) {
    Orig.destroyTexture = mod::installTypedHook<&hookDestroyTexture>(
        installGameHook, gc::destroyTextureAddress, gc::destroyTextureStolenBytes);
    Orig.deleteAllTextures = mod::installTypedHook<&hookDeleteAllTextures>(
        installGameHook, gc::deleteAllTexturesAddress, gc::deleteAllTexturesStolenBytes);
    if (!Orig.destroyTexture)
        mod::writeLog("game textures: texture destructor hook failed");
    if (!Orig.deleteAllTextures)
        mod::writeLog("game textures: deletion hook failed, textures looked up each frame");
}


// `game_tex::getOrLoad` returns the texture in `KeptTexture` while its generation is current, and
// otherwise loads it again with the game texture loader.
void *game_tex::getOrLoad(game_tex::KeptTexture_ &KeptTexture, const char *fileName) {
    if (KeptTexture.texture != nullptr && game_tex::isGenerationCurrent(KeptTexture.generation))
        return KeptTexture.texture;
    KeptTexture.texture = gc::loadGameTexture(fileName);
    KeptTexture.generation = TextureGeneration;
    return KeptTexture.texture;
}


// `game_tex::readGeneration` returns `TextureGeneration` to the files that load their own
// textures, so that no other file can write the variable.
int game_tex::readGeneration() {
    return TextureGeneration;
}


// `game_tex::isGenerationCurrent` returns false without the deletion hook: a mission load could
// free the textures without a change of `TextureGeneration`.
bool game_tex::isGenerationCurrent(int generation) {
    bool isCurrent = generation == TextureGeneration && Orig.deleteAllTextures != nullptr;
    return isCurrent;
}
