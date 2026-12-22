// Title screen: the "Second Drop" logo picture is added to the start page, and the mod version
// to the game version line. The 3D movies of the menu pages (the rotating planet, the turning
// stars) run slower than the game, and the planet shows from the start of the page fade-in. While
// a page fades out, the logo is drawn opaque, like the planet. These changes have no setting. The
// dialog parser hook also serves the Mod options page of mod_options.cpp. docs/game/drawing.md,
// section "Menu dialogs and the options window", describes the dialog parser, the picture
// widget, the version line, and the movies.
//
// The gc.exe addresses, object fields, vtable slots, and hooked byte counts that this file uses
// are declared in gc_drawing.h and gc_application.h.

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "mod.h"
#include "text.h"
#include "interface.h"
#include "interface_internal.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_sessions.h"
#include "version.h"

using namespace std;

namespace {

constexpr int versionTextBytes = 256;        // version line buffer, with the terminating zero
// Logo picture, centered above the planet in page coordinates.
constexpr const char *logoFileName = "gcsd_second_drop_logo.tga";
constexpr int logoWidth = 256;        // image width set in tools/mod/make_logo.py
constexpr int logoHeight = 40;        // image height set in tools/mod/make_logo.py
constexpr int logoTop = 85;           // the planet movie shows the game logo above the buttons
// Fraction of the game speed for the movies that `isOnMenuClock` selects; chosen by eye.
constexpr double menuMovieSpeedFraction = 0.3;

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::SetTextFunction setText = nullptr;
    gc::MovieDrawFunction movieDraw = nullptr;
    gc::MovieLoadFunction movieLoad = nullptr;
    gc::MovieUpdateFunction movieUpdate = nullptr;
    gc::DrawWidgetFunction pictureDraw = nullptr;
    gc::DialogParseFunction dialogParse = nullptr;
    gc::VersionTextSetupFunction versionTextSetup = nullptr;
};

// Menu movie clock, which replaces the game time while a menu movie loads, updates, or draws.
struct MenuClock_ {
    double movieSec = 0;               // time on the menu movie clock
    double previousGameSec = 0;        // game time at the previous clock update
    bool isStarted = false;            // set once the clock holds a time
};

constinit Originals_ Orig;
constinit MenuClock_ MenuClock;

constinit bool IsVersionTextSetupRunning = false;        // set while the version line handler runs
constinit void *LogoPicture = nullptr;        // most recent logo built by `addLogo`; game-owned


// `addLogo` adds the logo picture to the start page `dialog`, and returns it, built as the
// PICTURE branch of the dialog parser (0x457d95) builds a picture line without options.
void *addLogo(void *dialog) {
    void *picture = gc::allocateMemory(gc::pictureWidgetBytes);

    // The base widget constructor sets the defaults of a PICTURE line without options.
    gc::constructPicture(picture);

    // The area goes first, because the image setter fills in the size that it leaves out.
    int x = title::findMenuPosition(gc::planetCenterX - logoWidth / 2, gc::settingsMenuOriginX);
    int y = title::findMenuPosition(logoTop, gc::settingsMenuOriginY);
    gc::setWidgetArea(picture, x, y, gc::areaFromContent, gc::areaFromContent);
    gc::setPictureImage(picture, logoFileName, false, false);
    gc::addDialogWidget(dialog, picture);
    return picture;
}


// `hookPictureDraw` draws the logo opaque while its page fades out, like the planet movie, which
// cannot fade (`hookMovieWidgetDraw`). Other pictures are drawn unchanged.
void __thiscall hookPictureDraw(void *picture) {
    float alpha = gc::readFloat(picture, gc::menuWidgetAlpha);
    const void *manager = gc::readMenuManager();
    bool isPageFadingOut =
        (manager != nullptr) && (gc::readByte(manager, gc::managerIsFadingOut) != 0);

    // A picture built after the logo was freed can reuse its address; the size tells them apart.
    bool isLogoSize = gc::readInt(picture, gc::menuWidgetWidth) == logoWidth &&
                      gc::readInt(picture, gc::menuWidgetHeight) == logoHeight;
    bool isLogo = picture == LogoPicture && isLogoSize;
    bool isKeptOpaque = alpha > 0.0f && isPageFadingOut && isLogo;
    if (!isKeptOpaque) {
        Orig.pictureDraw(picture);
        return;
    }
    // The fade alpha is restored for other game code that reads it. TODO: confirm which.
    gc::writeFloat(picture, gc::menuWidgetAlpha, gc::opaqueAlpha);
    Orig.pictureDraw(picture);
    gc::writeFloat(picture, gc::menuWidgetAlpha, alpha);
}


// `hookDialogParse` runs the dialog parser between the page hooks of mod_options.cpp, then adds
// the logo when the page is the start page.
void hookDialogParse(const char *name, void *dialog) {
    const char *pageName = options::startPageParse(name);
    Orig.dialogParse(pageName, dialog);
    if (!pageName || !dialog)
        return;
    if (_stricmp(pageName, gc::startPageName) == 0)
        LogoPicture = addLogo(dialog);
    options::finishPageParse(pageName, dialog);
}


// `hookVersionTextSetup` runs the version line handler with `IsVersionTextSetupRunning` set, so
// that `hookSetText` changes only the text of that handler.
void hookVersionTextSetup(void *widget) {
    IsVersionTextSetupRunning = true;
    Orig.versionTextSetup(widget);
    IsVersionTextSetupRunning = false;
}


// `hookSetText` appends the mod version to the text that the version line handler sets, and
// passes every other text unchanged.
void __thiscall hookSetText(void *textWidget, const char *text) {
    if (!IsVersionTextSetupRunning || !text) {
        Orig.setText(textWidget, text);
        return;
    }
    char versionText[versionTextBytes];
    snprintf(versionText, sizeof versionText, "%s - Second Drop v%s", text, RELEASE_VERSION);
    Orig.setText(textWidget, versionText);
}


// `isOnMenuClock` tells whether the movie file `fileName` runs on the menu movie clock: all menu
// movies but the camera flight.
bool isOnMenuClock(const char *fileName) {
    // The test is on the in-game interface, because squads already run on the briefing pages.
    bool isMenuMovie = gc::findIngameInterface() == nullptr;

    // Slowed, the camera flight (`mngm_main.cut`, 15 to 35 s per path) would look still.
    bool isCameraFlight =
        (fileName != nullptr) && containsIgnoringCase(fileName, gc::cameraFlightMovie);
    bool isOnClock = isMenuMovie && !isCameraFlight;
    return isOnClock;
}


// `enterMenuClock` advances the menu movie clock by the game time step times
// `menuMovieSpeedFraction`, and writes it into `gameSecField`. The caller writes the game time
// back after the movie call.
void enterMenuClock(double *gameSecField, MenuClock_ &Clock) {
    double gameSec = *gameSecField;
    if (!Clock.isStarted) {
        Clock.movieSec = gameSec;
        Clock.isStarted = true;
    } else if (gameSec > Clock.previousGameSec) {
        // Only the first movie call of a frame advances the clock; the start page runs two movies.
        Clock.movieSec += (gameSec - Clock.previousGameSec) * menuMovieSpeedFraction;
    }
    Clock.previousGameSec = gameSec;
    *gameSecField = Clock.movieSec;
}


// `hookMovieUpdate` runs the update of a menu movie with the menu movie clock and a frame time
// slowed by `menuMovieSpeedFraction`, which sets the pace of the `.cut` file events.
void __thiscall hookMovieUpdate(void *movie) {
    const char *fileName = gc::getFieldAddress(movie, gc::movieFileName)->text;
    if (!isOnMenuClock(fileName)) {
        Orig.movieUpdate(movie);
        return;
    }
    // Both times are restored after the update, so that the rest of the frame runs at game speed.
    void *settings = gc::readSettings();
    double *gameSecField = gc::getFieldAddress(settings, gc::settingsGameClockSec);
    double *frameSecField = gc::getFieldAddress(settings, gc::settingsTimeStepSec);
    double gameFrameSec = *frameSecField;
    double gameSec = *gameSecField;

    enterMenuClock(gameSecField, MenuClock);
    *frameSecField = gameFrameSec * menuMovieSpeedFraction;
    Orig.movieUpdate(movie);
    *frameSecField = gameFrameSec;
    *gameSecField = gameSec;
}


// `hookMovieDraw` draws a menu movie with the menu movie clock in place of the game time.
void __thiscall hookMovieDraw(void *movie) {
    const char *fileName = gc::getFieldAddress(movie, gc::movieFileName)->text;
    if (!isOnMenuClock(fileName)) {
        Orig.movieDraw(movie);
        return;
    }
    double *gameSecField = gc::getFieldAddress(gc::readSettings(), gc::settingsGameClockSec);
    double gameSec = *gameSecField;
    enterMenuClock(gameSecField, MenuClock);
    Orig.movieDraw(movie);
    *gameSecField = gameSec;
}


// `hookMovieWidgetDraw` replaces the movie widget draw (slot 2 of vtable 0x611b58) to show
// the movie above alpha 0, not 0.5, so that the planet appears at the start of the page fade-in.
void __thiscall hookMovieWidgetDraw(void *widget) {
    void *movie = gc::readPointer(widget, gc::movieWidgetPlayer);
    if (movie && gc::readFloat(widget, gc::menuWidgetAlpha) > 0.0f)
        gc::drawMovie(movie);
}


// `hookMovieLoad` loads a menu movie with the menu movie clock in place of the game time, which
// the load stores as the start time of each model (docs/game/drawing.md, "Menu background movie").
uint8_t __thiscall hookMovieLoad(void *movie,
                                 const char *fileName,
                                 uint32_t secondArgument,
                                 uint32_t thirdArgument) {

    // The file name field of the player holds the previous movie until the load sets it.
    if (!isOnMenuClock(fileName)) {
        uint8_t result = Orig.movieLoad(movie, fileName, secondArgument, thirdArgument);
        return result;
    }
    double *gameSecField = gc::getFieldAddress(gc::readSettings(), gc::settingsGameClockSec);
    double gameSec = *gameSecField;
    enterMenuClock(gameSecField, MenuClock);
    uint8_t result = Orig.movieLoad(movie, fileName, secondArgument, thirdArgument);
    *gameSecField = gameSec;
    return result;
}

}        // --------------------- END namespace ---------------------


// `title::findMenuPosition` adds the menu origin field at `originField` of the video settings to
// `position`.
int title::findMenuPosition(int position, int originField) {
    const void *settings = gc::readSettings();
    int menuPosition = static_cast<int>(position + gc::readFloat(settings, originField));
    return menuPosition;
}


// `title::installHooks` installs the movie, dialog parser, picture draw, and version line
// hooks, and logs each failed hook with the change that is skipped.
void title::installHooks(api::InstallHookFunction installGameHook) {
    Orig.movieUpdate = mod::installTypedHook<&hookMovieUpdate>(
        installGameHook, gc::movieUpdateAddress, gc::movieUpdateStolenBytes);
    if (!Orig.movieUpdate)
        mod::writeLog("title_screen: hook of the movie update failed: the game speed is used for "
                      "the menu movie");
    Orig.movieDraw = mod::installTypedHook<&hookMovieDraw>(installGameHook, gc::movieDrawAddress,
                                                           gc::movieDrawStolenBytes);
    if (!Orig.movieDraw)
        mod::writeLog("title_screen: hook of the movie draw failed: the menu movie models run at "
                      "the game speed");
    Orig.movieLoad = mod::installTypedHook<&hookMovieLoad>(installGameHook, gc::movieLoadAddress,
                                                           gc::movieLoadStolenBytes);
    if (!Orig.movieLoad)
        mod::writeLog("title_screen: hook of the movie load failed: the menu movie models run at "
                      "the game speed");
    if (!mod::installTypedHook<&hookMovieWidgetDraw>(installGameHook, gc::movieWidgetDrawAddress,
                                                     gc::movieWidgetDrawStolenBytes))
        mod::writeLog("title_screen: hook of the movie widget draw failed: the planet shows "
                      "halfway through the page fade-in");

    Orig.dialogParse = mod::installTypedHook<&hookDialogParse>(
        installGameHook, gc::dialogParseAddress, gc::dialogParseStolenBytes);
    if (!Orig.dialogParse)
        mod::writeLog("title_screen: hook of the dialog parser failed: no Second Drop logo on the "
                      "title screen and no Mod options tab");
    Orig.pictureDraw = mod::installTypedHook<&hookPictureDraw>(
        installGameHook, gc::pictureDrawAddress, gc::pictureDrawStolenBytes);
    if (!Orig.pictureDraw)
        mod::writeLog("title_screen: hook of the picture draw failed: the logo fades out before "
                      "the planet");

    // Without the text setter hook, the version line hook would change nothing.
    Orig.setText = mod::installTypedHook<&hookSetText>(installGameHook, gc::setTextAddress,
                                                       gc::setTextStolenBytes);
    if (!Orig.setText) {
        mod::writeLog("title_screen: hook of the text setter failed: no mod version on the title "
                      "screen");
        return;
    }
    Orig.versionTextSetup = mod::installTypedHook<&hookVersionTextSetup>(
        installGameHook, gc::versionTextSetupAddress, gc::versionTextSetupStolenBytes);
    if (!Orig.versionTextSetup)
        mod::writeLog("title_screen: hook of the version line failed: no mod version on the title "
                      "screen");
}
