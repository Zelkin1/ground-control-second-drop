// Large fonts: while the interface is scaled and the mod textures show (not the original texture
// mode of F11), the game text is drawn from font images 4 times larger than the game ones, so
// that the letters stay sharp at the scaled size. tools/mod/make_hd_font.py makes these images
// from upscaled copies of the game fonts. This change has no setting.
// docs/game/drawing.md, sections "Fonts" and "Interface layout and 2D drawing", describes the
// font load and the 2D image draw.
//
// The 2D image draw hook draws the items other than large font glyphs through the fog of war
// minimap (fog_minimap.cpp). The large fonts need the deletion hook of game_textures.cpp, which
// tells whether a paired texture is still loaded. The gc.exe addresses, the field offsets, and
// the stolen byte counts of the hooks are in the gc_*.h headers (mod/game/).

#include <cstdio>
#include <cstring>
#include <span>
#include <windows.h>

#include "mod.h"
#include "text.h"
#include "game_textures.h"
#include "graphics.h"
#include "screen_scale.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "fog_of_war.h"

using namespace std;

namespace {

// The large image of `gfx/font/font_mui.tga` is `gfx/font/gcsd_hd_font_mui.tga`.
constexpr const char *hdPrefix = "gcsd_hd_";
constexpr int hdFactor = 4;           // size ratio set in tools/mod/make_hd_font.py
constexpr int maxHdFonts = 16;        // more than the count of game font files

// A game font file and its large texture.
struct HdFont_ {
    char fileName[MAX_PATH];        // font file path, as the game loaded it
    // Game texture of the most recent load, or `nullptr` when no usable large image was found.
    const void *gameTexture;
    void *hdTexture;        // drawn in place of `gameTexture`
    int generation;         // deletions of all textures before both loads, plus 1
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::LoadFontFunction loadFont = nullptr;
    gc::DrawImageFunction drawImage = nullptr;
};

constinit Originals_ Orig;
// The fonts with a large image, one per base file name, in first load order.
constinit HdFont_ Fonts[maxHdFonts] = {};
constinit int FontCount = 0;


// `makeHdFileName` writes into `hdName` the large image name of the font file `fileName`, with
// `hdPrefix` before the file name, or returns false when it does not fit.
[[nodiscard]] bool makeHdFileName(const char *fileName, span<char> hdName) {
    int folderLength = findFolderLength(fileName);
    int length = snprintf(hdName.data(), hdName.size(), "%.*s%s%s", folderLength, fileName,
                          hdPrefix, &fileName[folderLength]);
    bool isFitting = length < ssize(hdName);
    return isFitting;
}


// `findNamedEntry` returns the entry of the first `count` of `Entries` with the base file name of
// `fileName`, in any letter case and folder, or `nullptr`.
HdFont_ *findNamedEntry(const char *fileName, span<HdFont_, maxHdFonts> Entries, int count) {
    // The in-game font is loaded from each faction folder; path entries would hold stale textures.
    int folderLength = findFolderLength(fileName);
    const char *baseName = &fileName[folderLength];
    for (HdFont_ &Entry : Entries.first(count)) {
        int entryFolderLength = findFolderLength(Entry.fileName);
        if (_stricmp(&Entry.fileName[entryFolderLength], baseName) == 0)
            return &Entry;
    }
    return nullptr;
}


// `isHdSizeMatching` returns whether `hdTexture` is `hdFactor` times as wide and high as
// `gameTexture`, so that the glyph boxes of the game image match it.
bool isHdSizeMatching(const void *hdTexture, const void *gameTexture) {
    bool isWidthMatching = gc::readInt(hdTexture, gc::textureWidth) ==
                           hdFactor * gc::readInt(gameTexture, gc::textureWidth);
    bool isHeightMatching = gc::readInt(hdTexture, gc::textureHeight) ==
                            hdFactor * gc::readInt(gameTexture, gc::textureHeight);
    bool isSizeMatching = isWidthMatching && isHeightMatching;
    return isSizeMatching;
}


// `addHdFont` pairs the texture of `font` with the large image of the font file `fileName` in
// `Entries`, when that image exists in the same folder and is `hdFactor` times the game size.
void addHdFont(const void *font,
               const char *fileName,
               span<HdFont_, maxHdFonts> Entries,
               int &count) {

    // Relative to the working folder (data/), where the game prefers loose files to archives.
    char hdName[MAX_PATH];
    if (!makeHdFileName(fileName, hdName))
        return;

    // Cleared first, so that after a failed load no texture is drawn from the earlier large image.
    HdFont_ *EarlierEntry = findNamedEntry(fileName, Entries, count);
    if (EarlierEntry)
        EarlierEntry->gameTexture = nullptr;

    if (GetFileAttributesA(hdName) == INVALID_FILE_ATTRIBUTES)
        return;

    const void *image = gc::readPointer(font, gc::fontImage);
    if (!image)
        return;

    const void *gameTexture = gc::readPointer(image, gc::imageTexture);
    if (!gameTexture)
        return;

    // The flags match those that the game font load passes to the texture loader.
    void *hdTexture = gc::loadTexture(hdName, 1, 0, 0, 1, 0);
    if (!hdTexture) {
        mod::writeLog("fonts: large font: %s did not load", hdName);
        return;
    }
    if (!isHdSizeMatching(hdTexture, gameTexture)) {
        mod::writeLog("fonts: large font: %s is not %d times the size of %s", hdName, hdFactor,
                      fileName);
        return;
    }
    HdFont_ *Entry = EarlierEntry;
    if (!Entry) {
        if (count == maxHdFonts)
            return;
        Entry = &Entries[count];
        count++;
    }
    // A name that fits `hdName` with `hdPrefix` also fits `HdFont_::fileName`.
    snprintf(Entry->fileName, sizeof Entry->fileName, "%s", fileName);
    Entry->gameTexture = gameTexture;
    Entry->hdTexture = hdTexture;
    Entry->generation = game_tex::readGeneration();
    mod::writeLog("fonts: large font: %s for %s", hdName, fileName);
}


// `hookLoadFont` runs the game font load, then adds the large image of the font.
void *hookLoadFont(const char *fileName) {
    void *font = Orig.loadFont(fileName);
    if (font && fileName)
        addHdFont(font, fileName, Fonts, FontCount);
    return font;
}


// `hookDrawImage` draws the 2D image items of a game font from its large image, with the game
// sizes written into it for the call, so that the same coordinates sample 4 times the detail.
void __thiscall hookDrawImage(void *renderer, void *item) {
    void *hdTexture = nullptr;
    const void *gameTexture = gc::readPointer(item, gc::itemTexture);

    // A new texture can take the address of a font texture deleted by an earlier mission load.
    for (const HdFont_ &Font : span(Fonts).first(FontCount)) {
        bool isPaired = gameTexture != nullptr && Font.gameTexture == gameTexture;
        if (isPaired && game_tex::isGenerationCurrent(Font.generation)) {
            hdTexture = Font.hdTexture;
            break;
        }
    }
    // Without scaling, the glyphs would shrink 4 times; F11 is for comparison with the game fonts.
    gc::GameSettings_ *GameSettings = gc::readSettings();
    bool isFontItem = hdTexture != nullptr;
    bool isScaledView = scale::ScreenScaling.isScaled && !tex::isOriginalMode();
    if (!isFontItem || !GameSettings || !isScaledView) {
        // Shared with the minimap (fog_minimap.cpp): a second hook would copy this hook's jump.
        fog::drawImageWithCover(Orig.drawImage, renderer, item);
        return;
    }
    int hdWidth = gc::readInt(hdTexture, gc::textureWidth);
    int hdHeight = gc::readInt(hdTexture, gc::textureHeight);
    float gameTexelOffset = gc::readFloat(GameSettings, gc::settingsTexelOffset);

    // The texel offset is in game texels, and the large texture needs a quarter of it.
    gc::writeInt(hdTexture, gc::textureWidth, gc::readInt(gameTexture, gc::textureWidth));
    gc::writeInt(hdTexture, gc::textureHeight, gc::readInt(gameTexture, gc::textureHeight));
    gc::writeFloat(GameSettings, gc::settingsTexelOffset, gameTexelOffset / hdFactor);
    gc::writePointer(item, gc::itemTexture, hdTexture);
    Orig.drawImage(renderer, item);

    // Later draws read these fields of the 2D item, the game settings, and the large texture.
    gc::writePointer(item, gc::itemTexture, gameTexture);
    gc::writeFloat(GameSettings, gc::settingsTexelOffset, gameTexelOffset);
    gc::writeInt(hdTexture, gc::textureWidth, hdWidth);
    gc::writeInt(hdTexture, gc::textureHeight, hdHeight);
}

}        // --------------------- END namespace ---------------------


// `fonts::installHooks` installs the draw hook, then the font load hook, which needs it. After a
// core reload, large fonts show in menus from the next game start, in missions from the next one.
void fonts::installHooks(api::InstallHookFunction installGameHook) {
    Orig.drawImage = mod::installTypedHook<&hookDrawImage>(installGameHook, gc::drawImageAddress,
                                                           gc::drawImageStolenBytes);
    if (!Orig.drawImage) {
        mod::writeLog("fonts: hook of the 2D image draw failed: no large font");
        return;
    }
    Orig.loadFont = mod::installTypedHook<&hookLoadFont>(installGameHook, gc::loadFontAddress,
                                                         gc::loadFontStolenBytes);
    if (!Orig.loadFont)
        mod::writeLog("fonts: hook of the font load failed: no large font");
}
