// Interface scale: at the modern screen sizes of resolution.cpp, and at the desktop size of its
// borderless window, the game lays out its interface in a smaller "game screen", the screen size
// divided by the `ui_scale` factor. Each 2D drawing is stretched from game screen coordinates to
// screen pixels. The hooks below stretch image copies and movie frames. They also set up the
// device hooks in screen_scale.cpp, and these stretch screen-space vertices, viewports, and
// cleared rectangles. The 3D view is drawn through the scaled viewport, at the full screen
// resolution. The grass draw sends its world-space vertices past the device hooks
// (`scale::drawPrescaledIndexedPrimitive`).
//
//   Both start at the top left corner, with y growing downward:
//
//   game screen                      screen pixels
//   (0, 0)                           (0, 0)
//     +-------------+                  +--------------------------+
//     |  * (x, y)   |   stretched      |    * (x * x_factor,      |
//     |             |   -------->      |       y * y_factor)      |
//     +-------------+                  |                          |
//          (game_width, game_height)   +--------------------------+
//                                           (screen_width, screen_height)
//
// The gc.exe addresses, field offsets, and function types are in the gc_*.h headers. Each
// `*StolenBytes` count there is the length of the whole instructions that the hook overwrites
// at its address.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "interface.h"
#include "settings.h"
#include "screen_scale.h"
#include "directx_vtables.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_input.h"
#include "gc_screen.h"
#include "gc_sessions.h"
#include "protected_memory.h"

using namespace std;

namespace {

constexpr int menuDialogCount = 2;        // dialog slots that `readMenuDialogs()` reads
constexpr float noScale = 1.0f;           // smallest slider value, and the factor of `ui_scale` 0
constexpr float fallbackScaleLimit = 2.25f;        // 1080p limit, before a scaled screen starts
// Slider labels. Each French literal is split after `\xc9` (E acute), which ends the hex escape.
constexpr const char *frenchMissionLabel = "\xc9"
                                           "chelle interface";
constexpr const char *frenchMenuLabel = "\xc9"
                                        "chelle menus";
constexpr const char *englishMissionLabel = "Interface scale";
constexpr const char *englishMenuLabel = "Menu scale";

// Scale factors, layout that applies, state of the options window, and start of the scaling.
struct LayoutState_ {
    // The `menu_scale` and `ui_scale` factors, before `switchLayout()` limits them.
    float menuScale = 0;
    float missionScale = 0;
    // Whether the options window shows, and whether the mission layout applies, not the menus.
    bool isOptionsOpen = false;
    bool isMissionLayout = false;
    // From the close of the options until their fade-out ends, with the dialog slots at the close.
    bool isClosePending = false;
    array<const void *, menuDialogCount> dialogsAtClose = {};
    // From the device patch in `startGameScreen()` until the game creates a new context.
    bool isScreenStarted = false;
    // Until the next frame checks whether a core that loaded during a game finds a scaled screen.
    bool isLoadCheckPending = false;
};

// Original game functions and DirectDraw method that the hooks of this file replace.
struct Originals_ {
    directx::SurfaceBltFunction movieBlt = nullptr;
    gc::BlitImageFunction blitImage = nullptr;
    gc::SessionInitFunction sessionInit = nullptr;
    gc::ChangeDialogFunction changeDialog = nullptr;
    gc::ManagerUpdateFunction managerUpdate = nullptr;
    gc::CreateContextFunction createContext = nullptr;
    gc::SessionDestroyFunction sessionDestroy = nullptr;
    gc::ShowMovieFrameFunction showMovieFrame = nullptr;
};

// screen_scale.cpp stores the screen sizes and whether the interface is scaled
// (`scale::ScreenScaling`).
constinit LayoutState_ LayoutState;
constinit Originals_ Orig;


// `setMenuOrigin` centers the 640x480 menu pages on a layout of the given size.
void setMenuOrigin(int width, int height) {
    void *gameSettings = gc::readSettings();
    int x = width / 2 - gc::menuWidth / 2;
    int y = height / 2 - gc::menuHeight / 2;
    gc::writeFloat(gameSettings, gc::settingsMenuOriginX, x);
    gc::writeFloat(gameSettings, gc::settingsMenuOriginY, y);
}


// `setRendererSize` writes the renderer size that the game lays out the interface in.
void setRendererSize(void *renderer, int width, int height) {
    gc::writeInt(renderer, gc::rendererWidth, width);
    gc::writeInt(renderer, gc::rendererHeight, height);
}


// `setLayoutSize` gives the interface a layout size: the renderer size that the game lays out
// in, the centered position of the 640x480 menu pages, and the cursor area.
void setLayoutSize(void *renderer, int width, int height) {
    setRendererSize(renderer, width, height);
    setMenuOrigin(width, height);
    void *mouse = gc::readMouse();
    if (mouse)
        gc::setMouseArea(mouse, 0, 0, width, height);
}


// `getScaleLimit` returns the largest scale factor that leaves the game screen at least 640x480
// on the screen, or the 1080p limit before a scaled screen has started (`isStarted`).
float getScaleLimit(const scale::ScreenScaling_ &ScreenScaling, bool isStarted) {
    if (!isStarted)
        return fallbackScaleLimit;

    float widthLimit = ScreenScaling.screenWidth / static_cast<float>(gc::menuWidth);
    float heightLimit = ScreenScaling.screenHeight / static_cast<float>(gc::menuHeight);
    float limit = min(widthLimit, heightLimit);
    return limit;
}


// `reloadMenuMovie` loads the menu background movie (the turning stars) again to rebuild it at
// the current renderer size. The movie starts over.
void reloadMenuMovie() {
    const void *manager = gc::readMenuManager();
    if (!manager)
        return;
    void *movie = gc::readPointer(manager, gc::managerBackgroundMovie);
    if (!movie)
        return;
    gc::GameString_ *fileNameField = gc::getFieldAddress(movie, gc::movieFileName);
    const char *loadedName = fileNameField->text;
    if (!loadedName || (loadedName[0] == 0))
        return;

    // The load skips an unchanged file name, and clearing the name can free `loadedName`.
    char fileName[MAX_PATH];
    snprintf(fileName, sizeof fileName, "%s", loadedName);
    gc::assignGameString(*fileNameField, "");
    gc::loadMovie(movie, fileName);
}


// `switchLayout` lays out the game screen at the menu or mission scale. At a new size in the
// menus, it reloads the menu background movie; during a mission, it places the interface again.
void switchLayout(bool isMission, LayoutState_ &LayoutState) {
    LayoutState.isMissionLayout = isMission;
    void *renderer = gc::readRenderer();
    if (!LayoutState.isScreenStarted || !renderer)
        return;

    // A menu scale of 0 means that none is set: the menus then take the `ui_scale` factor.
    bool isMenuLayout = !isMission || LayoutState.isOptionsOpen;
    bool isMenuScale = isMenuLayout && LayoutState.menuScale != 0.0f;
    float factor = isMenuScale ? LayoutState.menuScale : LayoutState.missionScale;
    float limit = getScaleLimit(scale::ScreenScaling, true);
    if (factor > limit) {
        mod::writeLog("ui_scale: %.2f would leave less than 640x480 at %dx%d; %.2f instead",
                      factor, scale::ScreenScaling.screenWidth, scale::ScreenScaling.screenHeight,
                      limit);
        factor = limit;
    }
    // Factors from the rounded size, not `factor`, make the interface fill the screen exactly.
    int width = lround(scale::ScreenScaling.screenWidth / factor);
    int height = lround(scale::ScreenScaling.screenHeight / factor);
    bool isSizeChanged = width != scale::ScreenScaling.gameScreenWidth ||
                         height != scale::ScreenScaling.gameScreenHeight;
    scale::setGameSize(width, height);
    setLayoutSize(renderer, width, height);
    mod::writeLog("ui_scale: screen %dx%d, game screen %dx%d (scale %.2f, %s)",
                  scale::ScreenScaling.screenWidth, scale::ScreenScaling.screenHeight, width,
                  height, factor, isMenuLayout ? "menus" : "mission");
    if (!isMission && isSizeChanged)
        reloadMenuMovie();

    // The game places the in-game widgets only when it creates the interface.
    void *gameInterface = gc::findIngameInterface();
    if (isMission && gameInterface)
        layout::placeWidgets(gameInterface, width, height);
}


// `startGameScreen` records the screen size of a renderer at a scaled size, patches its device
// methods, and lays out the game screen for the menus or the mission that runs.
void startGameScreen(void *renderer, LayoutState_ &LayoutState) {
    scale::ScreenScaling.screenWidth = gc::readInt(renderer, gc::rendererWidth);
    scale::ScreenScaling.screenHeight = gc::readInt(renderer, gc::rendererHeight);

    // Without the device hooks, the game would draw the smaller layout unscaled.
    if (!scale::patchDevice(gc::readPointer(renderer, gc::rendererDevice)))
        return;
    LayoutState.isScreenStarted = true;
    switchLayout(LayoutState.isMissionLayout, LayoutState);
}


// `hookSessionInit` switches to the mission layout before the session init creates the in-game
// interface, so that the interface is placed on the mission game screen.
uint32_t __thiscall hookSessionInit(void *session,
                                    uint32_t argument1,
                                    uint32_t argument2,
                                    uint32_t argument3,
                                    uint32_t argument4,
                                    uint32_t argument5,
                                    uint32_t argument6,
                                    uint32_t argument7,
                                    uint32_t argument8) {

    switchLayout(true, LayoutState);
    uint32_t result = Orig.sessionInit(session, argument1, argument2, argument3, argument4,
                                       argument5, argument6, argument7, argument8);
    return result;
}


// `hookSessionDestroy` destroys the session, then switches back to the menu layout.
void __thiscall hookSessionDestroy(void *session) {
    Orig.sessionDestroy(session);
    switchLayout(false, LayoutState);
}


// `setOptionsOpen` records in `LayoutState` whether the options are open, and lays out the game
// screen again when that changes.
void setOptionsOpen(bool isOpen, LayoutState_ &LayoutState) {
    if (LayoutState.isOptionsOpen == isOpen)
        return;

    LayoutState.isOptionsOpen = isOpen;
    switchLayout(LayoutState.isMissionLayout, LayoutState);
}


// `readMenuDialogs` reads the two menu manager slots that can hold the options window: the
// overlay dialog during a mission and the current dialog in the menus (both seen at run time).
array<const void *, menuDialogCount> readMenuDialogs() {
    array<const void *, menuDialogCount> dialogs = {};
    const void *manager = gc::readMenuManager();
    if (!manager)
        return dialogs;

    dialogs[0] = gc::readPointer(manager, gc::managerOverlayDialog);
    dialogs[1] = gc::readPointer(manager, gc::managerCurrentDialog);
    return dialogs;
}


// `applyPendingClose` switches away from the options layout once a dialog slot change shows that
// the closed options faded out: a cleared overlay in a mission, the next page in the menus.
void applyPendingClose(LayoutState_ &LayoutState) {
    if (!LayoutState.isClosePending)
        return;

    if (readMenuDialogs() == LayoutState.dialogsAtClose)
        return;

    LayoutState.isClosePending = false;
    setOptionsOpen(false, LayoutState);
}


// `hookChangeDialog` switches to the menu layout when the options open, and waits for the end
// of their fade-out when they close.
uint32_t __cdecl hookChangeDialog(const char *command) {
    bool isOptionsCommand =
        (command != nullptr) && string_view(command).starts_with(gc::optionsCommandPrefix);
    bool isClosing = (command != nullptr) && LayoutState.isOptionsOpen &&
                     (strcmp(command, gc::backFromOptionsCommand) == 0);

    // The switch comes first, because the original call builds the options window.
    if (isOptionsCommand) {
        // A pending close would switch away at the next dialog slot change.
        LayoutState.isClosePending = false;
        setOptionsOpen(true, LayoutState);
    }
    // A null command builds the page shown after a close of the options (seen in a test log).
    if (!command && LayoutState.isClosePending) {
        LayoutState.isClosePending = false;
        setOptionsOpen(false, LayoutState);
    }
    uint32_t result = Orig.changeDialog(command);
    if (isClosing) {
        LayoutState.isClosePending = true;
        LayoutState.dialogsAtClose = readMenuDialogs();
    } else {
        applyPendingClose(LayoutState);
    }
    return result;
}


// `hookManagerUpdate` runs the manager update, which ends dialog fade-outs and replaces the
// current dialog in the menus, then checks whether the options have faded out.
void __thiscall hookManagerUpdate(void *manager) {
    Orig.managerUpdate(manager);
    applyPendingClose(LayoutState);
}


// `setScaleSlider` sets the label of `ScaleSlider`, and its range from no scale to `maxScale`.
void setScaleSlider(options::ModSlider_ &ScaleSlider, const char *label, float maxScale) {
    snprintf(ScaleSlider.label, sizeof ScaleSlider.label, "%s", label);
    ScaleSlider.minValue = noScale;
    ScaleSlider.maxValue = maxScale;
}


// `prepareMissionSlider` sets the label and range of the interface scale slider, in French when
// the options page found the game's voice slider label in French.
void prepareMissionSlider(options::ModSlider_ &MissionSlider, const char *) {
    const char *label = options::isFrenchMenu() ? frenchMissionLabel : englishMissionLabel;
    setScaleSlider(MissionSlider, label,
                   getScaleLimit(scale::ScreenScaling, LayoutState.isScreenStarted));
}


// `prepareMenuSlider` sets the label and range of the menu scale slider, in French when the
// options page found the game's voice slider label in French.
void prepareMenuSlider(options::ModSlider_ &MenuSlider, const char *) {
    const char *label = options::isFrenchMenu() ? frenchMenuLabel : englishMenuLabel;
    setScaleSlider(MenuSlider, label,
                   getScaleLimit(scale::ScreenScaling, LayoutState.isScreenStarted));
}


// `getMissionScale` returns the `ui_scale` factor that the interface scale slider shows.
float getMissionScale() {
    return LayoutState.missionScale;
}


// `getMenuScale` returns the menu scale that the slider shows: the `ui_scale` factor while no
// menu scale is set.
float getMenuScale() {
    float shownScale =
        LayoutState.menuScale != 0.0f ? LayoutState.menuScale : LayoutState.missionScale;
    return shownScale;
}


// `applyMissionScale` sets and saves the `ui_scale` factor of the slider, and applies it at once,
// or at the switch after the fade-out while the options are open.
void applyMissionScale(float factor) {
    LayoutState.missionScale = factor;

    // `settings::saveNumberLine` logs a failed save; the scale is used until the game exits.
    static_cast<void>(settings::saveNumberLine("ui_scale", factor));

    // Accept runs while the options page shows, and a switch would draw the page off center.
    if (!LayoutState.isOptionsOpen)
        switchLayout(LayoutState.isMissionLayout, LayoutState);
}


// `applyMenuScale` sets and saves the `menu_scale` factor of the slider, and applies it as
// `applyMissionScale` does.
void applyMenuScale(float factor) {
    LayoutState.menuScale = factor;

    // `settings::saveNumberLine` logs a failed save; the scale is used until the game exits.
    static_cast<void>(settings::saveNumberLine("menu_scale", factor));
    if (!LayoutState.isOptionsOpen)
        switchLayout(LayoutState.isMissionLayout, LayoutState);
}


// `registerScaleSliders` adds the interface and menu scale sliders at the end of the General
// options page. Their prepare functions set the label and the range each time the page is built.
void registerScaleSliders() {
    options::ModSlider_ MissionSlider = {
        .place = options::SliderPlace::PAGE_END,
        .defaultValue = settings::findDefaultNumber("ui_scale"),
        .getValue = getMissionScale,
        .apply = applyMissionScale,
        .prepare = prepareMissionSlider,
        .label = {},
        .minValue = 0,
        .maxValue = 0,
        .menuValueSlot = nullptr,
    };
    options::ModSlider_ MenuSlider = {
        .place = options::SliderPlace::PAGE_END,
        .defaultValue = settings::findDefaultNumber("menu_scale"),
        .getValue = getMenuScale,
        .apply = applyMenuScale,
        .prepare = prepareMenuSlider,
        .label = {},
        .minValue = 0,
        .maxValue = 0,
        .menuValueSlot = nullptr,
    };
    if (!options::registerSlider(MissionSlider))
        mod::writeLog("ui_scale: the interface scale slider could not be added to the General "
                      "options page");
    if (!options::registerSlider(MenuSlider))
        mod::writeLog("ui_scale: the menu scale slider could not be added to the General options "
                      "page");
}


// `isScaledScreenRenderer` returns whether `renderer` is a D3DX renderer with a scaled screen
// size: a modern size, or the desktop size of the borderless window.
bool isScaledScreenRenderer(const void *renderer) {
    if (!renderer || !gc::hasVtable(renderer, gc::d3dxRendererVtableAddress))
        return false;

    int width = gc::readInt(renderer, gc::rendererWidth);
    int height = gc::readInt(renderer, gc::rendererHeight);
    bool isScaledSize =
        res::isModernScreenSize(width, height) || res::isBorderlessScreenSize(width, height);
    return isScaledSize;
}


// `hookCreateContext` stops the scaling while the game creates the Direct3D context, and restarts
// it on a context of a scaled size. The hooked function runs only on the D3DX renderer.
HRESULT __thiscall hookCreateContext(void *renderer, int firstArgument, int secondArgument) {
    // The context is created at the renderer size; only the game screen size is replaced.
    bool isGameWidth =
        gc::readInt(renderer, gc::rendererWidth) == scale::ScreenScaling.gameScreenWidth;
    bool isGameHeight =
        gc::readInt(renderer, gc::rendererHeight) == scale::ScreenScaling.gameScreenHeight;
    if (scale::ScreenScaling.isScaled && isGameWidth && isGameHeight)
        setRendererSize(renderer, scale::ScreenScaling.screenWidth,
                        scale::ScreenScaling.screenHeight);
    scale::ScreenScaling.isScaled = false;
    LayoutState.isScreenStarted = false;

    HRESULT result = Orig.createContext(renderer, firstArgument, secondArgument);
    if (SUCCEEDED(result) && isScaledScreenRenderer(renderer))
        startGameScreen(renderer, LayoutState);
    return result;
}


// `hookBlitImage` replaces the game's image copy with a DirectDraw copy that stretches the image
// from its game screen area to the matching screen area.
void __thiscall hookBlitImage(void *renderer, const void *image) {
    if (!scale::ScreenScaling.isScaled) {
        Orig.blitImage(renderer, image);
        return;
    }
    void *context = gc::readPointer(renderer, gc::rendererContext);
    IDirectDrawSurface7 *TargetSurface = gc::getTargetSurface(context);
    const void *texture = gc::readPointer(image, gc::itemTexture);
    const void *deviceTexture = gc::readPointer(texture, gc::textureDeviceTexture);
    IDirectDrawSurface7 *SourceSurface = gc::readPointer(deviceTexture, gc::deviceTextureSurface);

    // TODO: confirm why the game screen height limits the copied texture area.
    int sourceX = gc::readInt(image, gc::itemSourceX);
    int sourceY = gc::readInt(image, gc::itemSourceY);
    RECT SourceArea = {
        .left = sourceX,
        .top = sourceY,
        .right = sourceX + gc::readInt(image, gc::itemWidth),
        .bottom = sourceY + gc::readInt(image, gc::itemHeight),
    };
    SourceArea.bottom = min<LONG>(SourceArea.bottom, scale::ScreenScaling.gameScreenHeight - 1);

    // The target area has the size of the copied area, scaled with its position on the layout.
    int left = gc::readInt(image, gc::itemX);
    int top = gc::readInt(image, gc::itemY);
    int right = left + SourceArea.right - SourceArea.left;
    int bottom = top + SourceArea.bottom - SourceArea.top;
    int width = scale::ScreenScaling.screenWidth;
    int height = scale::ScreenScaling.screenHeight;
    int gameWidth = scale::ScreenScaling.gameScreenWidth;
    int gameHeight = scale::ScreenScaling.gameScreenHeight;
    RECT TargetArea = {
        .left = MulDiv(left, width, gameWidth),
        .top = MulDiv(top, height, gameHeight),
        .right = MulDiv(right, width, gameWidth),
        .bottom = MulDiv(bottom, height, gameHeight),
    };
    HRESULT result =
        TargetSurface->Blt(&TargetArea, SourceSurface, &SourceArea, DDBLT_WAIT, nullptr);
    if (FAILED(result))
        mod::writeLog("ui_scale: image copy failed (0x%08lx)", static_cast<unsigned long>(result));
}


// `hookMovieBlt` stretches a movie frame copy from its game screen area to the matching screen
// area, as the `Blt` method of the movie's target surface during `hookShowMovieFrame()`.
HRESULT WINAPI hookMovieBlt(IDirectDrawSurface7 *Surface,
                            RECT *TargetArea,
                            IDirectDrawSurface7 *SourceSurface,
                            RECT *SourceArea,
                            DWORD flags,
                            DDBLTFX *Effects) {

    RECT ScreenArea;
    bool isGameArea =
        (TargetArea != nullptr) && scale::isInGameScreen(TargetArea->left, TargetArea->top,
                                                         TargetArea->right, TargetArea->bottom);
    if (isGameArea) {
        int width = scale::ScreenScaling.screenWidth;
        int height = scale::ScreenScaling.screenHeight;
        int gameWidth = scale::ScreenScaling.gameScreenWidth;
        int gameHeight = scale::ScreenScaling.gameScreenHeight;
        ScreenArea.left = MulDiv(TargetArea->left, width, gameWidth);
        ScreenArea.top = MulDiv(TargetArea->top, height, gameHeight);
        ScreenArea.right = MulDiv(TargetArea->right, width, gameWidth);
        ScreenArea.bottom = MulDiv(TargetArea->bottom, height, gameHeight);
        TargetArea = &ScreenArea;
    }
    HRESULT result = Orig.movieBlt(Surface, TargetArea, SourceSurface, SourceArea, flags, Effects);
    return result;
}


// `hookShowMovieFrame` shows a movie frame with `hookMovieBlt()` in place of the target surface's
// `Blt` method, only during the call, because other surfaces of its class share the vtable.
bool __thiscall hookShowMovieFrame(void *movie) {
    if (!scale::ScreenScaling.isScaled) {
        bool result = Orig.showMovieFrame(movie);
        return result;
    }
    // After a failed write back, the slot holds the hook, which would then call itself.
    IDirectDrawSurface7 *TargetSurface = gc::readPointer(movie, gc::movieTargetSurface);
    void **vtable = directx::getVtable(TargetSurface);
    void **methodSlot = &vtable[directx::bltSlot];
    auto installedBlt = reinterpret_cast<directx::SurfaceBltFunction>(*methodSlot);
    if (installedBlt != hookMovieBlt)
        Orig.movieBlt = installedBlt;
    bool isHooked =
        memory::writeFunctionPointer<directx::SurfaceBltFunction>(methodSlot, hookMovieBlt);
    bool result = Orig.showMovieFrame(movie);

    // A failure would leave the hook in the shared vtable. TODO: confirm that it cannot happen.
    if (isHooked) {
        static_cast<void>(
            memory::writeFunctionPointer<directx::SurfaceBltFunction>(methodSlot, Orig.movieBlt));
    }
    return result;
}


}        // --------------------- END namespace ---------------------


// `ui::installHook` installs the scaling hooks, the required context hook first, and registers
// the scale sliders. A `interfaceScaleFactor` of 0 means a factor of 1.
void ui::installHook(api::InstallHookFunction installGameHook,
                     const settings::ModConfig_ &Config) {
    LayoutState.missionScale =
        Config.interfaceScaleFactor != 0.0f ? Config.interfaceScaleFactor : noScale;
    LayoutState.menuScale = Config.menuScaleFactor;

    // A core that loads during a mission misses the session init, which created the interface.
    LayoutState.isMissionLayout = gc::findIngameInterface() != nullptr;

    Orig.createContext = mod::installTypedHook<&hookCreateContext>(
        installGameHook, gc::createContextAddress, gc::createContextStolenBytes);
    if (!Orig.createContext) {
        mod::writeLog("ui_scale: hook of the D3DX context failed: the interface is not scaled");
        return;
    }
    Orig.blitImage = mod::installTypedHook<&hookBlitImage>(installGameHook, gc::blitImageAddress,
                                                           gc::blitImageStolenBytes);
    if (!Orig.blitImage)
        mod::writeLog("ui_scale: hook of the image copy failed: copied images are not scaled");

    Orig.showMovieFrame = mod::installTypedHook<&hookShowMovieFrame>(
        installGameHook, gc::showMovieFrameAddress, gc::showMovieFrameStolenBytes);
    if (!Orig.showMovieFrame)
        mod::writeLog("ui_scale: hook of the movie frames failed: movies are not scaled");

    Orig.sessionInit = mod::installTypedHook<&hookSessionInit>(
        installGameHook, gc::sessionInitAddress, gc::sessionInitStolenBytes);
    Orig.sessionDestroy = mod::installTypedHook<&hookSessionDestroy>(
        installGameHook, gc::sessionDestroyAddress, gc::sessionDestroyStolenBytes);
    if (Orig.sessionInit && Orig.sessionDestroy) {
        registerScaleSliders();
    } else {
        LayoutState.menuScale = 0;
        mod::writeLog("ui_scale: hook of the client session failed: the ui_scale size is used "
                      "for the menus, and the scale sliders are skipped");
    }
    // The options menu copy exists only while the options pages are open.
    LayoutState.isOptionsOpen = gc::readMenuCopy() != nullptr;
    Orig.changeDialog = mod::installTypedHook<&hookChangeDialog>(
        installGameHook, gc::changeDialogAddress, gc::changeDialogStolenBytes);
    Orig.managerUpdate = mod::installTypedHook<&hookManagerUpdate>(
        installGameHook, gc::managerUpdateAddress, gc::managerUpdateStolenBytes);
    if (!Orig.changeDialog || !Orig.managerUpdate)
        mod::writeLog("ui_scale: hook of the dialog change or the menu update failed: the options "
                      "during a mission are shown at the ui_scale size");

    // A core that loads during a game misses the context creation, which starts the scaling.
    LayoutState.isLoadCheckPending = true;
}


// `ui::noteFrame` starts the scaling at the first frame after the core loads, when the
// screen already has a scaled size: a modern size, or the desktop size of the borderless window.
void ui::noteFrame() {
    if (!LayoutState.isLoadCheckPending)
        return;
    LayoutState.isLoadCheckPending = false;

    void *renderer = gc::readRenderer();
    if (!LayoutState.isScreenStarted && isScaledScreenRenderer(renderer))
        startGameScreen(renderer, LayoutState);
}


// `ui::readScreenSize` reads the screen size in pixels. While the interface is scaled, the
// renderer holds the game screen size instead.
void ui::readScreenSize(const void *renderer, int &width, int &height) {
    if (scale::ScreenScaling.isScaled) {
        width = scale::ScreenScaling.screenWidth;
        height = scale::ScreenScaling.screenHeight;
        return;
    }
    width = gc::readInt(renderer, gc::rendererWidth);
    height = gc::readInt(renderer, gc::rendererHeight);
}


// `ui::stop` gives the renderer and the in-game interface the screen size back, and restores the
// device methods, which would otherwise point into the unloaded core.
void ui::stop() {
    void *renderer = gc::readRenderer();
    void *gameInterface = gc::findIngameInterface();
    if (scale::ScreenScaling.isScaled && renderer) {
        setLayoutSize(renderer, scale::ScreenScaling.screenWidth,
                      scale::ScreenScaling.screenHeight);
        if (gameInterface)
            layout::placeWidgets(gameInterface, scale::ScreenScaling.screenWidth,
                                 scale::ScreenScaling.screenHeight);
    }
    scale::ScreenScaling.isScaled = false;
    scale::unpatchDevice();
}
