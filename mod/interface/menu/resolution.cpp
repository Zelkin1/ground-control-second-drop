// Modern screen sizes: the video menu lists 640x480, 800x600 and 1024x768, and the mod adds
// 1920x1080, 2560x1440 and 3840x2160. The mod resizes the D3DX renderer itself to a modern size,
// since the game's apply function would find no width for it, and saves the size in the
// `resolution` line of gcsd_settings.ini. At the next start, `hookSetRendererSize` creates the
// renderer at that saved size, and `hookApplyVideoMenu` puts it into the menu choice.
//
// Borderless full screen (`borderless` setting): the screen is a window of the desktop size, made
// with the game's own windowed mode. The game window has no border (WS_POPUP), and at the desktop
// position and size, it covers the whole desktop. `hookSetRendererSize` creates the first
// screen this way, and `hookApplyVideoMenu` enters or leaves the window right after the
// setting changes at Accept. The size chosen in the menu is applied once the window is off.
// `hookWindowProc` gives the window the cursor and Alt+Tab behavior of the full screen. The
// video menu page also shows the `borderless` check box that mod_options.cpp builds.
//
// The gc.exe addresses, field offsets, vtable slots, and function types come from the gc_*.h
// headers in mod/game/. A size row is the game's choice row widget (gc_drawing.h) that lists
// screen sizes, and "slot 3" is the slot of the D3DX renderer vtable that creates the D3DX
// context (gc_screen.h).

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <windows.h>

#include "mod.h"
#include "core.h"
#include "interface.h"
#include "settings.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_input.h"
#include "gc_screen.h"

using namespace std;

// The game's video menu apply (`applyVideoMenuAddress`) runs in the main loop (in `WinMain`,
// 0x404210) at each iteration while the renderer is active. It compares the menu choices with
// the most recently applied settings, and after a change, it releases the D3DX context and
// creates it again at the new size. The hooked choice adder (`addChoiceAddress`) adds one
// labeled entry to a row of screen sizes, and the hooked list item adder (`addListItemAddress`)
// adds a widget to a menu page.

namespace {

// Size entry indexes: 0 to 2 for the game's menu, 3 for 1600x1200 (option -1600), 4 to 6 modern.
constexpr int startSizeIndex = 2;        // the 1024x768 entry
constexpr int startWidth = 1024;
constexpr int startHeight = 768;
constexpr int firstModernSizeIndex = 4;
constexpr int noSizeIndex = -1;          // no modern size
constexpr int sizeTextBytes = 16;        // room for "3840x2160" or "off"

// A screen size that the mod adds, and the label of its entry in the size row.
struct ModernSize_ {
    int width;
    int height;
    const char *label;
};

// Modern sizes in the order of the size row; element `i` is entry `firstModernSizeIndex + i`.
constexpr ModernSize_ modernSizes[] = {
    {
        .width = 1920,
        .height = 1080,
        .label = "1920x1080",
    },
    {
        .width = 2560,
        .height = 1440,
        .label = "2560x1440",
    },
    {
        .width = 3840,
        .height = 2160,
        .label = "3840x2160",
    },
};

constexpr int modernSizeCount = ssize(modernSizes);

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::ApplyVideoMenuFunction applyVideoMenu = nullptr;
    gc::SetSizeFunction setRendererSize = nullptr;
    gc::AddChoiceFunction addSizeEntry = nullptr;
    gc::AddListItemFunction addPageWidget = nullptr;
    WNDPROC windowProc = nullptr;
};

// State shared by the hooks of this file: size rows, saved and resized sizes, borderless window.
struct ScreenSizes_ {
    // Size rows: the game row of the page that the game is building, and the modern row after it.
    void *gameRow = nullptr;
    void *modernRow = nullptr;
    array<bool, modernSizeCount> areOffered = {};        // per `modernSizes` entry
    // Size entry of the `resolution` line, and whether the first video menu apply must choose it.
    int savedIndex = noSizeIndex;
    bool isRestorePending = false;
    // Size entry index and resulting screen size of the most recent `resizeRenderer()` call.
    int resizedIndex = noSizeIndex;
    int resizedWidth = 0;
    int resizedHeight = 0;
    // Desktop size, from the display settings saved in the registry.
    int desktopWidth = 0;
    int desktopHeight = 0;
    // Borderless window; the `borderless` setting changes at Accept.
    bool wasBorderlessOn = false;            // `borderless` setting at the most recent apply
    bool isBorderlessRefused = false;        // refused by Direct3D since the setting changed
    bool isBorderlessWindow = false;         // made by the mod, not the game's windowed mode
};

constinit Originals_ Orig;
constinit ScreenSizes_ ScreenSizes;

constinit const settings::ModConfig_ *ResolutionConfig = nullptr;

void restartMovie();


// `getStartWidth` returns the start width of 1024, limited to the largest width that the device
// chosen in the menu supports.
int getStartWidth(const void *gameSettings) {
    int deviceIndex = gc::readInt(gameSettings, gc::settingsMenuDeviceIndex);
    int deviceOffset = gc::settingsDeviceTable + deviceIndex * gc::deviceEntryBytes;
    int maxWidth = gc::readInt(gameSettings, deviceOffset + gc::deviceMaxWidth);
    int width = min(startWidth, maxWidth);
    return width;
}


// `isDeviceChange` returns whether the menu chooses another Direct3D device or another window
// mode than the ones in use. A size change in place cannot apply such a change.
bool isDeviceChange(const void *gameSettings) {
    bool isSameDevice = gc::readInt(gameSettings, gc::settingsMenuDeviceIndex) ==
                        gc::readInt(gameSettings, gc::settingsAppliedDeviceIndex);
    bool isFullscreen = gc::readByte(gameSettings, gc::settingsMenuIsFullscreen) != 0;
    bool isWindowed = gc::readByte(gameSettings, gc::settingsAppliedIsWindowed) != 0;

    // A full-screen choice on a windowed screen, or the reverse, changes the window mode.
    bool isChange = !isSameDevice || isFullscreen == isWindowed;
    return isChange;
}


// `isMoviePlaying` returns whether the application plays one of the start-up movies.
bool isMoviePlaying() {
    const void *app = gc::readApplication();
    bool isPlaying = (app != nullptr) && (gc::readPointer(app, gc::applicationMovie) != nullptr);
    return isPlaying;
}


// `saveSize` writes a modern size, or "off" for `noSizeIndex`, to the `resolution` line in
// gcsd_settings.ini, and stores `index` in `savedIndex`, unless `savedIndex` already holds it.
void saveSize(int index, int &savedIndex) {
    if (index == savedIndex)
        return;

    char text[sizeTextBytes] = "off";
    if (index != noSizeIndex) {
        int modernIndex = index - firstModernSizeIndex;
        snprintf(text, sizeof text, "%dx%d", modernSizes[modernIndex].width,
                 modernSizes[modernIndex].height);
    }
    if (settings::saveLine("resolution", text))
        savedIndex = index;
}


// `runGameChange` lets the game apply the video menu with the 1024x768 entry in place of a modern
// entry, for which the game finds no width, and puts the modern entry back after the call.
bool runGameChange(void *gameSettings, const Originals_ &Orig) {
    int index = gc::readInt(gameSettings, gc::settingsMenuSizeIndex);
    bool isModernSize = index >= firstModernSizeIndex;
    if (isModernSize)
        gc::writeInt(gameSettings, gc::settingsMenuSizeIndex, startSizeIndex);
    bool isRunning = Orig.applyVideoMenu();
    if (isModernSize)
        gc::writeInt(gameSettings, gc::settingsMenuSizeIndex, index);
    return isRunning;
}


// `recreateScreen` releases the D3DX context and creates it again at a new size, as the game's
// size change does. It returns whether Direct3D created the context.
[[nodiscard]] bool recreateScreen(void *renderer, int width, int height) {
    gc::releaseContext(renderer);
    HRESULT result = gc::setRendererSize(renderer, width, height, gc::sizeChangeFlag);
    bool isCreated = SUCCEEDED(result);
    return isCreated;
}


// `resetMouseArea` limits the game cursor to the layout size of the renderer: the size that the
// game lays out its interface at, smaller than the screen while the interface is scaled.
void resetMouseArea(const void *renderer) {
    int width = gc::readInt(renderer, gc::rendererWidth);
    int height = gc::readInt(renderer, gc::rendererHeight);
    void *mouse = gc::readMouse();
    gc::setMouseArea(mouse, 0, 0, width, height);
}


// `resizeRenderer` changes the screen of the D3DX renderer to a modern size in place, and falls
// back to 1024x768 when Direct3D refuses that size. It returns whether Direct3D accepted it.
[[nodiscard]] bool resizeRenderer(void *renderer, int index, ScreenSizes_ &Sizes) {
    int modernIndex = index - firstModernSizeIndex;
    bool isResized =
        recreateScreen(renderer, modernSizes[modernIndex].width, modernSizes[modernIndex].height);

    // Without a fallback, the game would go on without a Direct3D device and crash.
    if (!isResized) {
        mod::writeLog("resolution: Direct3D refused %s; back to %dx%d",
                      modernSizes[modernIndex].label, startWidth, startHeight);
        if (!recreateScreen(renderer, startWidth, startHeight))
            mod::writeLog("resolution: Direct3D also refused %dx%d", startWidth, startHeight);
    }
    // `isModernSizeCurrent()` accepts the result for the entry, so that the resize is not retried.
    Sizes.resizedIndex = index;
    ui::readScreenSize(renderer, Sizes.resizedWidth, Sizes.resizedHeight);

    // The game's own size change, which this resize bypasses, also resets the cursor area.
    resetMouseArea(renderer);
    mod::writeLog("resolution: screen now %dx%d", Sizes.resizedWidth, Sizes.resizedHeight);
    return isResized;
}


// `markWindowMode` sets the windowed flag that slot 3 reads, and the window mode in both video
// settings fields, so that the apply function (0x403f20) builds no new renderer for a mode change.
void markWindowMode(void *gameSettings, void *renderer, bool isWindowed) {
    int windowedByte = static_cast<int>(isWindowed);
    int fullscreenByte = static_cast<int>(!isWindowed);
    gc::writeByte(renderer, gc::rendererIsWindowed, windowedByte);
    gc::writeByte(gameSettings, gc::settingsAppliedIsWindowed, windowedByte);
    gc::writeByte(gameSettings, gc::settingsMenuIsFullscreen, fullscreenByte);
}


// `noteBorderlessRefused` logs that Direct3D refused the borderless window, and sets
// `isBorderlessRefused` in `Sizes`.
void noteBorderlessRefused(ScreenSizes_ &Sizes) {
    mod::writeLog("resolution: borderless: Direct3D refused a %dx%d window", Sizes.desktopWidth,
                  Sizes.desktopHeight);
    Sizes.isBorderlessRefused = true;
}


// `coverDesktop` gives the game window the desktop size of `Sizes` at the top left corner. Slot 3
// does not resize the window (SWP_NOSIZE) and would show a larger context shrunk into the window.
void coverDesktop(void *renderer, const ScreenSizes_ &Sizes) {
    gc::writeInt(renderer, gc::rendererWindowX, 0);
    gc::writeInt(renderer, gc::rendererWindowY, 0);
    HWND window = gc::readPointer(renderer, gc::rendererWindow);
    SetWindowPos(window, HWND_TOP, 0, 0, Sizes.desktopWidth, Sizes.desktopHeight, SWP_SHOWWINDOW);
}


// `leaveBorderless` turns the borderless window back into a full screen at 1024x768, in place.
// The next apply of the video menu moves the screen on to the size chosen in the menu.
void leaveBorderless(void *gameSettings, void *renderer, ScreenSizes_ &Sizes) {
    markWindowMode(gameSettings, renderer, false);
    if (!recreateScreen(renderer, startWidth, startHeight))
        mod::writeLog("resolution: borderless: Direct3D refused the full screen at %dx%d",
                      startWidth, startHeight);
    int width;
    int height;
    ui::readScreenSize(renderer, width, height);

    // The next video menu apply must compare the menu size with this screen, not an earlier one.
    gc::writeInt(gameSettings, gc::settingsAppliedWidth, width);
    Sizes.resizedIndex = noSizeIndex;
    Sizes.isBorderlessWindow = false;
    resetMouseArea(renderer);
    mod::writeLog("resolution: borderless: off, full screen %dx%d", width, height);
}


// `enterBorderless` turns the screen into a borderless window of the desktop size, in place.
// When Direct3D refuses the window, it goes back to full screen.
void enterBorderless(void *gameSettings, void *renderer, ScreenSizes_ &Sizes) {
    markWindowMode(gameSettings, renderer, true);
    coverDesktop(renderer, Sizes);
    bool isCreated = recreateScreen(renderer, Sizes.desktopWidth, Sizes.desktopHeight);

    // On a failed windowed context, slot 3 clears the windowed flag and goes full screen.
    if (!isCreated || gc::readByte(renderer, gc::rendererIsWindowed) == 0) {
        noteBorderlessRefused(Sizes);
        leaveBorderless(gameSettings, renderer, Sizes);
        return;
    }
    Sizes.resizedIndex = noSizeIndex;
    Sizes.isBorderlessWindow = true;
    resetMouseArea(renderer);
    mod::writeLog("resolution: borderless: window now %dx%d", Sizes.desktopWidth,
                  Sizes.desktopHeight);
}


// `updateBorderless` enters or leaves the borderless window to match the `borderless` setting
// `isBorderlessOn`, and returns whether the screen is a borderless window.
bool updateBorderless(void *gameSettings,
                      void *renderer,
                      bool isBorderlessOn,
                      ScreenSizes_ &Sizes) {

    // A window that Direct3D refused is tried again only after the setting changes at Accept.
    if (isBorderlessOn != Sizes.wasBorderlessOn) {
        Sizes.wasBorderlessOn = isBorderlessOn;
        Sizes.isBorderlessRefused = false;
    }
    // A full screen, such as after a device change of the game, ends the borderless window.
    if (gc::readByte(renderer, gc::rendererIsWindowed) == 0)
        Sizes.isBorderlessWindow = false;

    int width;
    int height;
    ui::readScreenSize(renderer, width, height);
    bool isTargetBorderless = isBorderlessOn && !Sizes.isBorderlessRefused;
    bool isDesktopSize = width == Sizes.desktopWidth && height == Sizes.desktopHeight;
    bool isEntering = isTargetBorderless && (!Sizes.isBorderlessWindow || !isDesktopSize);
    bool isLeaving = !isTargetBorderless && Sizes.isBorderlessWindow;
    if (!isEntering && !isLeaving)
        return Sizes.isBorderlessWindow;

    // The movie draws with surfaces of the D3DX context that the change releases.
    if (isMoviePlaying())
        restartMovie();
    if (isEntering)
        enterBorderless(gameSettings, renderer, Sizes);
    else
        leaveBorderless(gameSettings, renderer, Sizes);
    return Sizes.isBorderlessWindow;
}


// `isModernSizeCurrent` returns whether the screen shows the modern size of `index`, or the
// screen size of the most recent resize to that entry, at the color depth chosen in the menu.
bool isModernSizeCurrent(const void *gameSettings,
                         const void *renderer,
                         int index,
                         const ScreenSizes_ &Sizes) {

    bool isSameColor = gc::readByte(gameSettings, gc::settingsMenuIs32Bit) ==
                       gc::readByte(gameSettings, gc::settingsAppliedIs32Bit);

    int modernIndex = index - firstModernSizeIndex;
    int width;
    int height;
    ui::readScreenSize(renderer, width, height);
    bool isTarget =
        width == modernSizes[modernIndex].width && height == modernSizes[modernIndex].height;
    bool isResultOfIndex = index == Sizes.resizedIndex;
    bool isResult =
        isResultOfIndex && width == Sizes.resizedWidth && height == Sizes.resizedHeight;
    bool isCurrent = isSameColor && (isTarget || isResult);
    return isCurrent;
}


// `applyModernSize` resizes the screen to a modern size and saves it in gcsd_settings.ini. When
// Direct3D refuses the size, it is removed from the size row, and 1024x768 is chosen.
void applyModernSize(void *gameSettings, void *renderer, int index, ScreenSizes_ &Sizes) {
    gc::writeByte(gameSettings, gc::settingsAppliedIs32Bit,
                  gc::readByte(gameSettings, gc::settingsMenuIs32Bit));
    if (resizeRenderer(renderer, index, Sizes)) {
        saveSize(index, Sizes.savedIndex);
        return;
    }
    // `resizeRenderer()` fell back to 1024x768, and the next size row leaves the refused size out.
    int modernIndex = index - firstModernSizeIndex;
    Sizes.areOffered[modernIndex] = false;
    gc::writeInt(gameSettings, gc::settingsMenuSizeIndex, startSizeIndex);
    gc::writeInt(gameSettings, gc::settingsAppliedWidth, gc::readInt(renderer, gc::rendererWidth));
    saveSize(noSizeIndex, Sizes.savedIndex);
}


// `leaveModernSize` prepares the game to apply one of its own sizes after a modern size, and
// saves "off" in gcsd_settings.ini and in `savedIndex`.
void leaveModernSize(void *gameSettings, const void *renderer, int &savedIndex) {
    int width;
    int height;
    ui::readScreenSize(renderer, width, height);

    // The game writes `settingsAppliedWidth` only for its own sizes, and applies its size again
    // after a 0.
    if (width != gc::readInt(gameSettings, gc::settingsAppliedWidth))
        gc::writeInt(gameSettings, gc::settingsAppliedWidth, 0);
    saveSize(noSizeIndex, savedIndex);
}


// `setFirstBorderlessScreen` creates the first screen of the D3DX renderer as a borderless
// window of the desktop size, with the set-size `flag` that the game passed.
HRESULT setFirstBorderlessScreen(void *renderer,
                                 int flag,
                                 ScreenSizes_ &Sizes,
                                 const Originals_ &Orig) {

    int width = Sizes.desktopWidth;
    int height = Sizes.desktopHeight;
    void *gameSettings = gc::readSettings();
    markWindowMode(gameSettings, renderer, true);
    coverDesktop(renderer, Sizes);
    HRESULT result = Orig.setRendererSize(renderer, width, height, flag);
    if (gc::readByte(renderer, gc::rendererIsWindowed) != 0) {
        Sizes.isBorderlessWindow = true;
        mod::writeLog("resolution: borderless: window %dx%d", width, height);
        return result;
    }
    // Slot 3 went full screen; an applied width of 0 makes the next apply set the menu size.
    noteBorderlessRefused(Sizes);
    markWindowMode(gameSettings, renderer, false);
    gc::writeInt(gameSettings, gc::settingsAppliedWidth, 0);
    return result;
}


// `hookSetRendererSize` creates the first screen of the D3DX renderer as a borderless window, or
// at the size saved in gcsd_settings.ini (data/gcvideo.dat holds only the game's sizes).
HRESULT __thiscall hookSetRendererSize(void *renderer, int width, int height, int flag) {
    bool isD3dxRenderer = gc::hasVtable(renderer, gc::d3dxRendererVtableAddress);
    bool isFirstScreen = isD3dxRenderer && flag != gc::sizeChangeFlag;
    if (isFirstScreen && ResolutionConfig->isBorderlessOn && !ScreenSizes.isBorderlessRefused) {
        HRESULT result = setFirstBorderlessScreen(renderer, flag, ScreenSizes, Orig);
        return result;
    }
    // The first screen takes the modern size saved in gcsd_settings.ini, if any.
    if (isFirstScreen && ScreenSizes.savedIndex != noSizeIndex) {
        int modernIndex = ScreenSizes.savedIndex - firstModernSizeIndex;
        width = modernSizes[modernIndex].width;
        height = modernSizes[modernIndex].height;
    }
    HRESULT result = Orig.setRendererSize(renderer, width, height, flag);
    return result;
}


// `restartMovie` frees the open start-up movie, as the game does when the player skips it, and
// sets the application state back to the state that opens the same movie again.
void restartMovie() {
    void *app = gc::readApplication();
    void *movie = gc::readPointer(app, gc::applicationMovie);
    gc::destroyMovie(movie);
    gc::freeMemory(movie);
    gc::writePointer(app, gc::applicationMovie, nullptr);

    // Movie states 0 to 2 each set the next state, entered after the movie, to their own plus 1.
    gc::writeInt(app, gc::applicationState, gc::readInt(app, gc::applicationNextState) - 1);
    mod::writeLog("resolution: intro movie restarted at the new size");
}


// `hookApplyVideoMenu` enters or leaves the borderless window, applies a modern size in place
// when the D3DX renderer can resize without a device change, and lets the game apply the rest.
bool hookApplyVideoMenu() {
    void *gameSettings = gc::readSettings();
    void *renderer = gc::readRenderer();

    // The game chose its start size from data/gcvideo.dat, which holds only the game's sizes.
    if (ScreenSizes.isRestorePending) {
        gc::writeInt(gameSettings, gc::settingsMenuSizeIndex, ScreenSizes.savedIndex);
        ScreenSizes.isRestorePending = false;
    }
    int sizeIndex = gc::readInt(gameSettings, gc::settingsMenuSizeIndex);
    bool isD3dxRenderer = gc::hasVtable(renderer, gc::d3dxRendererVtableAddress);

    // While the borderless window is on, the game and `applyModernSize()` must not resize it.
    bool isBorderlessOn = ResolutionConfig->isBorderlessOn;
    if (isD3dxRenderer && updateBorderless(gameSettings, renderer, isBorderlessOn, ScreenSizes))
        return true;

    bool canResize = isD3dxRenderer && !isDeviceChange(gameSettings);
    bool isModernSize = sizeIndex >= firstModernSizeIndex;
    bool isModernChange = isModernSize && canResize;

    // `isModernSizeCurrent()` indexes `modernSizes`, which holds only the modern sizes.
    bool isModernPending =
        isModernChange && !isModernSizeCurrent(gameSettings, renderer, sizeIndex, ScreenSizes);

    // The movie draws with surfaces of the D3DX context that a modern resize releases.
    if (isMoviePlaying()) {
        if (!isModernPending) {
            bool isRunning = runGameChange(gameSettings, Orig);
            return isRunning;
        }
        restartMovie();
    }
    // The game saves this width in data/gcvideo.dat and quits at start on a width not its own.
    if (isModernChange) {
        gc::writeInt(gameSettings, gc::settingsAppliedWidth, getStartWidth(gameSettings));
        if (isModernPending)
            applyModernSize(gameSettings, renderer, sizeIndex, ScreenSizes);
        return true;
    }
    if (!isModernSize && canResize)
        leaveModernSize(gameSettings, renderer, ScreenSizes.savedIndex);
    bool isRunning = runGameChange(gameSettings, Orig);
    return isRunning;
}


// `makeModernSizeRow` builds a second size row with the modern sizes that the display offers,
// as marked in `Sizes`, or returns `nullptr` when it offers none of them.
void *makeModernSizeRow(const void *gameRow, const ScreenSizes_ &Sizes, const Originals_ &Orig) {

    if (!ranges::contains(Sizes.areOffered, true))
        return nullptr;

    // The game's allocator and constructor let the page delete the row with its other widgets.
    void *memory = gc::allocateMemory(gc::choiceRowBytes);
    if (!memory)
        return nullptr;
    void *sizeRow = gc::constructChoiceRow(memory, gc::labelOnLeft);

    // Both rows write the choice to the same menu size index.
    void *sizeIndexField = gc::readPointer(gameRow, gc::optionWidgetValue);
    gc::writePointer(sizeRow, gc::optionWidgetValue, sizeIndexField);
    gc::setWidgetArea(sizeRow, 0, 0, gc::areaFromContent, gc::areaFromContent);

    for (int i = 0; i < modernSizeCount; i++) {
        if (!Sizes.areOffered[i])
            continue;
        Orig.addSizeEntry(sizeRow, modernSizes[i].label, firstModernSizeIndex + i);
    }
    return sizeRow;
}


// `hookAddSizeEntry` builds the modern size row after the 1024x768 entry, which only the video
// page builder adds (docs/game/screen.md); Mod page values start at 100 (mod_options.cpp).
void __thiscall hookAddSizeEntry(void *sizeRow, const char *label, int sizeIndex) {
    Orig.addSizeEntry(sizeRow, label, sizeIndex);
    if (sizeIndex != startSizeIndex)
        return;

    ScreenSizes.gameRow = sizeRow;
    ScreenSizes.modernRow = makeModernSizeRow(sizeRow, ScreenSizes, Orig);
}


// `placeDesktopCursor` moves the Windows cursor from the layout center, where the game parks it,
// to the desktop point under the game cursor, so that it shows there when the game loses focus.
void placeDesktopCursor(const ScreenSizes_ &Sizes) {
    const void *mouse = gc::readMouse();
    const void *renderer = gc::readRenderer();
    if (!mouse || !renderer)
        return;

    // A focus loss can come before the first screen, while the renderer has no size yet.
    int width = gc::readInt(renderer, gc::rendererWidth);
    int height = gc::readInt(renderer, gc::rendererHeight);
    if (width <= 0 || height <= 0)
        return;

    int x = gc::readInt(mouse, gc::mouseCursorX) * Sizes.desktopWidth / width;
    int y = gc::readInt(mouse, gc::mouseCursorY) * Sizes.desktopHeight / height;
    SetCursorPos(x, y);
}


// `hookWindowProc` gives the borderless window the full screen's hidden cursor and Alt+Tab
// minimize, and places the Windows cursor under the game cursor when the game loses the focus.
LRESULT CALLBACK hookWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    // In the windowed mode of the game, the cursor and Alt+Tab behave as in any window.
    const void *renderer = gc::readRenderer();
    bool isWindowed = (renderer != nullptr) && gc::readByte(renderer, gc::rendererIsWindowed) != 0;
    bool isBorderless = isWindowed && ScreenSizes.isBorderlessWindow;
    bool isActivationChange = message == WM_ACTIVATEAPP;
    bool isActivated = isActivationChange && (wparam != 0);
    bool isDeactivated = isActivationChange && (wparam == 0);

    // The game hides the Windows cursor only in full screen (its WM_SETCURSOR case, 0x40342d).
    bool isClientCursor = message == WM_SETCURSOR && LOWORD(lparam) == HTCLIENT;
    if (isBorderless && isClientCursor) {
        SetCursor(nullptr);
        return TRUE;
    }
    // At activation, the game clips the cursor to the client area, which a minimized window lacks.
    if (isBorderless && isActivated && (IsIconic(window) != 0))
        ShowWindow(window, SW_RESTORE);
    LRESULT result = Orig.windowProc(window, message, wparam, lparam);
    bool isDesktopScreen = !isWindowed || isBorderless;
    if (isDeactivated && isDesktopScreen)
        placeDesktopCursor(ScreenSizes);

    // DirectDraw minimizes a full-screen window that loses the focus, but not a borderless one.
    if (isBorderless && isDeactivated)
        ShowWindow(window, SW_MINIMIZE);
    return result;
}


// `hookAddPageWidget` adds the modern size row to the menu page right after the game size row,
// then the `borderless` check box.
void __thiscall hookAddPageWidget(void *page, void *widget, int flag) {
    Orig.addPageWidget(page, widget, flag);
    if (widget != ScreenSizes.gameRow)
        return;

    ScreenSizes.gameRow = nullptr;
    if (ScreenSizes.modernRow) {
        Orig.addPageWidget(page, ScreenSizes.modernRow, flag);
        ScreenSizes.modernRow = nullptr;
    }
    // The `borderless` check box, a mod setting, goes below the size rows.
    void *borderlessBox = options::buildOptionWidget("borderless");
    if (borderlessBox)
        Orig.addPageWidget(page, borderlessBox, flag);
}


// `isDisplayMode` returns whether the current display offers a mode of `width` x `height`, at any
// color depth and refresh rate.
bool isDisplayMode(int width, int height) {
    DEVMODEA Mode = {};
    Mode.dmSize = sizeof Mode;
    for (int i = 0; EnumDisplaySettingsA(nullptr, static_cast<DWORD>(i), &Mode) != 0; i++) {
        bool isSameWidth = static_cast<int>(Mode.dmPelsWidth) == width;
        if (isSameWidth && static_cast<int>(Mode.dmPelsHeight) == height)
            return true;
    }
    return false;
}


// `findOfferedSizes` returns, for each entry of `modernSizes`, whether the size row shows it on
// a desktop of the given size, and logs the reason for each size left out.
array<bool, modernSizeCount> findOfferedSizes(int desktopWidth, int desktopHeight) {
    array<bool, modernSizeCount> areSizesOffered = {};
    for (int i = 0; i < modernSizeCount; i++) {
        bool isDisplaySize = isDisplayMode(modernSizes[i].width, modernSizes[i].height);

        // Some displays list modes larger than their panel, and Direct3D can refuse those modes.
        bool isWidthInDesktop = modernSizes[i].width <= desktopWidth;
        bool isInDesktop = isWidthInDesktop && modernSizes[i].height <= desktopHeight;
        areSizesOffered[i] = isDisplaySize && isInDesktop;

        const char *offerText = "in the video menu";
        if (!isInDesktop)
            offerText = "larger than the desktop";
        else if (!isDisplaySize)
            offerText = "not offered by the display";
        mod::writeLog("resolution: modern resolution %s: %s (desktop %dx%d)", modernSizes[i].label,
                      offerText, desktopWidth, desktopHeight);
    }
    return areSizesOffered;
}


// `findSavedIndex` returns the size entry of the `resolution` line in gcsd_settings.ini, or
// `noSizeIndex` for "off" (a width of 0) or a size that the row leaves out (`areSizesOffered`).
int findSavedIndex(const settings::ModConfig_ &Config,
                   const array<bool, modernSizeCount> &areSizesOffered) {

    if (Config.savedResolutionWidth == 0)
        return noSizeIndex;
    for (int i = 0; i < modernSizeCount; i++) {
        bool isSameWidth = modernSizes[i].width == Config.savedResolutionWidth;
        if (!isSameWidth || modernSizes[i].height != Config.savedResolutionHeight)
            continue;

        // `findOfferedSizes()` already logged why the row leaves this size out.
        if (!areSizesOffered[i])
            return noSizeIndex;
        int savedIndex = firstModernSizeIndex + i;
        return savedIndex;
    }
    mod::writeLog("resolution: %s: resolution %dx%d is not a size of the video menu",
                  api::configFileName, Config.savedResolutionWidth, Config.savedResolutionHeight);
    return noSizeIndex;
}


// A `jmp` in place of the keyboard setup's `jne` always takes its success path, so that the game
// does not quit when a window covers it at the start (docs/game/input.md, section 'Keyboard').
constexpr uint8_t modAcquireJump[] = {0xeb, 0x17};

constexpr core::CodePatch_ acquireCheckPatches[] = {
    {
        .address = gc::keyCreateAcquireJumpAddress,
        .gameBytes = gc::keyCreateAcquireJumpCode,
        .modBytes = modAcquireJump,
        .byteCount = sizeof gc::keyCreateAcquireJumpCode,
    },
};

constinit bool IsAcquireCheckPatched = false;

}        // --------------------- END namespace ---------------------


// `res::isModernScreenSize` compares the size with each entry of `modernSizes`, whether
// the size row shows it or not.
bool res::isModernScreenSize(int width, int height) {
    for (int i = 0; i < modernSizeCount; i++) {
        if (modernSizes[i].width == width && modernSizes[i].height == height)
            return true;
    }
    return false;
}


// `res::isBorderlessScreenSize` compares the size with the desktop size from the registry, and
// reads the `borderless` setting from the config stored by `res::installHook()`.
bool res::isBorderlessScreenSize(int width, int height) {
    bool isOn = (ResolutionConfig != nullptr) && ResolutionConfig->isBorderlessOn;
    bool isBorderlessSize =
        isOn && width == ScreenSizes.desktopWidth && height == ScreenSizes.desktopHeight;
    return isBorderlessSize;
}


// `res::installHook` patches the keyboard Acquire check and, when Windows reports the desktop
// size, hooks the video menu, then the renderer size, window procedure, menu pages, and entries.
void res::installHook(api::InstallHookFunction installGameHook,
                      const settings::ModConfig_ &Config) {
    ResolutionConfig = &Config;
    ScreenSizes.wasBorderlessOn = Config.isBorderlessOn;
    IsAcquireCheckPatched =
        core::installPatches(acquireCheckPatches, "resolution: keyboard",
                             "a keyboard refused at the start still stops the game");

    // The registry holds the desktop mode; the current mode can already be the game's.
    DEVMODEA Mode = {};
    Mode.dmSize = sizeof Mode;
    if (EnumDisplaySettingsA(nullptr, ENUM_REGISTRY_SETTINGS, &Mode) == 0) {
        mod::writeLog("resolution: no desktop size found; only the sizes of the game are offered");
        return;
    }
    ScreenSizes.desktopWidth = static_cast<int>(Mode.dmPelsWidth);
    ScreenSizes.desktopHeight = static_cast<int>(Mode.dmPelsHeight);

    // The first apply of the video menu restores the saved size.
    ScreenSizes.areOffered = findOfferedSizes(ScreenSizes.desktopWidth, ScreenSizes.desktopHeight);
    ScreenSizes.savedIndex = findSavedIndex(Config, ScreenSizes.areOffered);
    ScreenSizes.isRestorePending = ScreenSizes.savedIndex != noSizeIndex;
    Orig.applyVideoMenu = mod::installTypedHook<&hookApplyVideoMenu>(
        installGameHook, gc::applyVideoMenuAddress, gc::applyVideoMenuStolenBytes);
    if (!Orig.applyVideoMenu) {
        mod::writeLog("resolution: hook of the video menu failed: only the sizes of the game "
                      "are offered");
        return;
    }
    Orig.setRendererSize = mod::installTypedHook<&hookSetRendererSize>(
        installGameHook, gc::setRendererSizeAddress, gc::setRendererSizeStolenBytes);
    if (!Orig.setRendererSize) {
        mod::writeLog(
            "resolution: hook of the renderer size failed: the game starts at its own size");
    }
    Orig.windowProc = mod::installTypedHook<&hookWindowProc>(
        installGameHook, gc::windowProcedureAddress, gc::windowProcedureStolenBytes);
    if (!Orig.windowProc) {
        mod::writeLog("resolution: hook of the window procedure failed: the borderless window "
                      "is not minimized at Alt+Tab");
    }
    // Without the page hook, the entry hook would build rows that no page shows.
    Orig.addPageWidget = mod::installTypedHook<&hookAddPageWidget>(
        installGameHook, gc::addListItemAddress, gc::addListItemStolenBytes);
    if (!Orig.addPageWidget) {
        mod::writeLog("resolution: hook of the menu pages failed: the video menu shows only the "
                      "sizes of the game");
        return;
    }
    Orig.addSizeEntry = mod::installTypedHook<&hookAddSizeEntry>(
        installGameHook, gc::addChoiceAddress, gc::addChoiceStolenBytes);
    if (!Orig.addSizeEntry) {
        mod::writeLog("resolution: hook of the size list failed: the video menu shows only the "
                      "sizes of the game");
    }
}


// `res::stop` restores the keyboard Acquire check, and sets the menu from a modern entry back to
// 1024x768, an index the game can read without the hook. The screen size is not changed.
void res::stop() {
    if (IsAcquireCheckPatched)
        core::removePatches(acquireCheckPatches, "resolution: keyboard");
    if (!Orig.applyVideoMenu)
        return;

    void *gameSettings = gc::readSettings();
    if (gc::readInt(gameSettings, gc::settingsMenuSizeIndex) >= firstModernSizeIndex)
        gc::writeInt(gameSettings, gc::settingsMenuSizeIndex, startSizeIndex);
}
