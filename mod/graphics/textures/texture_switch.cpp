// Texture switch: a press of `tex::switchKey` switches at once between the original game
// textures and the replacement textures in data/textures. The game file open (0x411830) first
// tries a path as a loose file with `CreateFileA`, relative to the working folder data/, and only
// then the archives. A replacement file is read instead of the archive copy. In original
// mode, the `CreateFileA` hook reports reads of `textures/...` as missing, except for the
// mod-only files, and the game reads the archive copy instead.
//
// The hook replaces the gc.exe import table slot of `CreateFileA`, since
// `loader::installHook` only redirects function starts to a hook. On a key press, the game
// textures that have a replacement are reloaded in place. docs/game/drawing.md, section
// "Textures", describes the game texture objects.
//
// Addresses are in gc.exe.

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <windows.h>

#include "mod.h"
#include "text.h"
#include "graphics.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "keyboard.h"
#include "protected_memory.h"

using namespace std;

namespace {

// Replacement files, relative to data/.
constexpr const char *looseTexturePattern = "textures\\*.tga";
constexpr const char *textureFolderName = "textures";
constexpr const char *modTexturePrefix = "gcsd_";        // name start of the mod-only files
constexpr int maxReplacedTextures = 256;         // replacement files past it are not reloaded
constexpr int textureNameBufferSize = 64;        // chars per name, with the terminating zero

using CreateFileFunction = decltype(&CreateFileA);

// State of the texture switch: the import slot hook, the key, the mode, and the replacement names.
struct TextureSwitch_ {
    bool isHooked = false;              // the import slot holds `hookCreateFile`
    bool wasKeyDown = false;            // `tex::switchKey` was down in the previous frame
    bool isOriginalMode = false;        // the game reads the archive textures
    // Base names without extension of the replacement files, found at the most recent key press
    char replacedNames[maxReplacedTextures][textureNameBufferSize] = {};
    int replacedCount = 0;
};

// Original function that the import slot hook of this file replaces.
struct Originals_ {
    CreateFileFunction createFile = nullptr;        // `CreateFileA` that the import slot held
};

constinit TextureSwitch_ TextureSwitch;
constinit Originals_ Orig;


// `isTexturePath` returns whether `path` lies in the folder `textures`, with either slash and
// in any letter case.
bool isTexturePath(const char *path) {
    int length = static_cast<int>(strlen(textureFolderName));
    if (_strnicmp(path, textureFolderName, static_cast<size_t>(length)) != 0)
        return false;

    bool isInFolder = path[length] == '/' || path[length] == '\\';
    return isInFolder;
}


// `isModTexture` returns whether the file name in `path` starts with `modTexturePrefix`, in
// any letter case: a mod-only file with no archive copy, such as the title screen logo.
bool isModTexture(const char *path) {
    int folderLength = findFolderLength(path);
    const char *baseName = &path[folderLength];
    bool isModFile = _strnicmp(baseName, modTexturePrefix, strlen(modTexturePrefix)) == 0;
    return isModFile;
}


// `hookCreateFile` replaces `CreateFileA` for gc.exe. In original mode, it fails each read of a
// replacement file in `textures`, so that the game file open (0x411830) reads the archive copy.
HANDLE WINAPI hookCreateFile(LPCSTR path,
                             DWORD access,
                             DWORD shareMode,
                             LPSECURITY_ATTRIBUTES Security,
                             DWORD disposition,
                             DWORD flags,
                             HANDLE templateFile) {

    bool isReading = access == GENERIC_READ && disposition == OPEN_EXISTING;
    bool isTextureRead = isReading && path != nullptr && isTexturePath(path);
    if (TextureSwitch.isOriginalMode && isTextureRead && !isModTexture(path)) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    HANDLE file =
        Orig.createFile(path, access, shareMode, Security, disposition, flags, templateFile);
    return file;
}


// `fillReplacedNames` fills the replacement names of `Switch` with the names of the .tga files
// in data/textures, without their extension. The working folder of the game is data/.
void fillReplacedNames(TextureSwitch_ &Switch) {
    Switch.replacedCount = 0;
    WIN32_FIND_DATAA FoundFile;
    HANDLE search = FindFirstFileA(looseTexturePattern, &FoundFile);
    if (search == INVALID_HANDLE_VALUE)
        return;

    do {
        if (Switch.replacedCount == maxReplacedTextures) {
            mod::writeLog("textures: texture switch: more than %d replacement files; the others "
                          "are not reloaded",
                          maxReplacedTextures);
            break;
        }
        char *name = Switch.replacedNames[Switch.replacedCount];

        // A name too long is skipped, because its cut copy could match another texture.
        int length = snprintf(name, textureNameBufferSize, "%s", FoundFile.cFileName);
        if (length >= textureNameBufferSize)
            continue;

        char *extension = strrchr(name, '.');
        if (extension)
            *extension = '\0';
        Switch.replacedCount++;
    } while (FindNextFileA(search, &FoundFile) != 0);
    FindClose(search);
}


// `isReplacedTexture` returns whether the game texture name `name`, such as `textures/NAME`,
// without its folder, matches a replacement name of `Switch`, in any letter case.
bool isReplacedTexture(const char *name, const TextureSwitch_ &Switch) {
    int folderLength = findFolderLength(name);
    const char *baseName = &name[folderLength];
    for (int i = 0; i < Switch.replacedCount; i++) {
        if (_stricmp(baseName, Switch.replacedNames[i]) == 0)
            return true;
    }
    return false;
}


// `reloadTexture` loads the file of the game texture `texture` again through the texture reload
// (0x44eb90), then updates its copied fields, as the renderer reload (0x44ebb0) does.
void reloadTexture(void *texture) {
    void *deviceTexture = gc::readPointer(texture, gc::textureDeviceTexture);
    if (!deviceTexture)
        return;
    gc::reloadTexture(deviceTexture);

    // The game texture stores copies of these fields, which the new file can change.
    gc::writeInt(texture, gc::textureWidth, gc::readInt(deviceTexture, gc::textureWidth));
    gc::writeInt(texture, gc::textureHeight, gc::readInt(deviceTexture, gc::textureHeight));
    gc::writeFloat(texture, gc::textureUScale, gc::readFloat(deviceTexture, gc::textureUScale));
    gc::writeFloat(texture, gc::textureVScale, gc::readFloat(deviceTexture, gc::textureVScale));
    gc::writeByte(texture, gc::textureIsOffscreenSurface,
                  gc::readByte(deviceTexture, gc::textureIsOffscreenSurface));
}


// `reloadReplacedTextures` reloads each game texture that has a replacement name in `Switch`,
// and returns their count. The game reads the replacement file in mod mode, else the archive copy.
int reloadReplacedTextures(const TextureSwitch_ &Switch) {
    const void *settings = gc::readSettings();
    if (!settings)
        return 0;

    int reloadedCount = 0;
    void *texture = gc::readPointer(settings, gc::settingsFirstTexture);
    for (; texture; texture = gc::readPointer(texture, gc::textureNext)) {
        const char *name = gc::readPointer(texture, gc::textureName);
        if (!name || !isReplacedTexture(name, Switch))
            continue;
        reloadTexture(texture);
        reloadedCount++;
    }
    // The texture bind (0x44eb30) skips `SetTexture` for the bound texture, even when reloaded.
    *gc::getBoundTextureSlot() = nullptr;
    return reloadedCount;
}

}        // --------------------- END namespace ---------------------


// `tex::isOriginalMode` returns whether the game reads the archive textures, for the large fonts.
bool tex::isOriginalMode() {
    return TextureSwitch.isOriginalMode;
}


// `tex::installSwitch` stores the `CreateFileA` of the import slot, for the calls that the hook
// passes on and for `tex::stopSwitch`, then writes the hook into the slot.
void tex::installSwitch() {
    void **slot = gc::getCreateFileSlot();
    Orig.createFile = reinterpret_cast<CreateFileFunction>(*slot);
    TextureSwitch.isHooked =
        memory::writeFunctionPointer<CreateFileFunction>(slot, hookCreateFile);

    // The codes of the keys F1 to F12 are consecutive.
    if (!TextureSwitch.isHooked)
        mod::writeLog("textures: texture switch: could not hook CreateFileA; F%d shows the mod "
                      "textures only",
                      tex::switchKey - VK_F1 + 1);
}


// `tex::stopSwitch` writes the stored `CreateFileA` back into the import slot, so that the game
// does not call into the unloaded core.
void tex::stopSwitch() {
    // TODO: confirm that the write back cannot fail once the hook write worked.
    if (TextureSwitch.isHooked)
        static_cast<void>(memory::writeFunctionPointer<CreateFileFunction>(gc::getCreateFileSlot(),
                                                                           Orig.createFile));
    TextureSwitch.isHooked = false;
}


// `tex::noteSwitchFrame` switches between the original and the mod textures at each press of
// `tex::switchKey`, a held key counting once, and logs the count of reloaded textures.
void tex::noteSwitchFrame() {
    bool isPress = keyboard::isNewPress(tex::switchKey, TextureSwitch.wasKeyDown);
    if (!isPress || !TextureSwitch.isHooked)
        return;

    TextureSwitch.isOriginalMode = !TextureSwitch.isOriginalMode;

    // Listing at each press finds the replacement files added while the game runs.
    fillReplacedNames(TextureSwitch);
    int reloadedCount = reloadReplacedTextures(TextureSwitch);
    mod::writeLog("textures: texture switch: %s textures, %d reloaded",
                  TextureSwitch.isOriginalMode ? "original" : "mod", reloadedCount);
}
