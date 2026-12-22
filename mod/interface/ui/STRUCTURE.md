# Structure of interface/ui/

In the diagrams, `--` is a call, and the names after a colon are the file variables that a function reads or writes. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
dropship_call.cpp -- fire::drawRings                              --> force_fire_ring.cpp
core.cpp          -- click::installHook                           --> ground_click.cpp
core.cpp          -- shot::noteFrame                              --> screenshot.cpp
core.cpp          -- ui::installHook, ui::noteFrame, ui::stop     --> ui_scale.cpp
resolution.cpp    -- ui::readScreenSize                           --> ui_scale.cpp
mod_options.cpp   -- the slider callbacks of registerScaleSliders --> ui_scale.cpp

Calls between the files:
ui_scale.cpp      -- layout::placeWidgets                    --> ingame_layout.cpp

Variables shared between the files and with other folders:
scale::ScreenScaling (screen_scale.cpp), read and written by ui_scale.cpp

Includes between the files: none. Every file includes the module header ../interface.h.
```

## force_fire_ring.cpp: draws the reach rings of the selected artillery squads while the force-fire key is held

```
drawRings: KeptRingTexture, RingSetCount, RingSets -- getOrLoad (game_textures.cpp)
  |-- isForceFireKeyDown, drawGroundRing (gc_markers.cpp)
  |-- measureSquadReach -- getLaunchHeightM
  |-- shapeArcOutline -- findArcReachM, getGroundOutlinePoints (gc_markers.cpp)
  `-- takeRing -- buildGroundOutline (gc_markers.cpp)
```

## ground_click.cpp: deselects every squad on a left click on empty ground

```
installHook: Orig -- writeLog (mod.h)
hookViewMouse: IsGroundClickRunning, Orig -- isGroundClick
  `-- finishGroundClick -- writeLog (mod.h)
hookPickNearest: IsGroundClickRunning, Orig -- isCursorOnBody
```

## ingame_layout.cpp: places the in-game interface widgets again after a scale change

```
placeWidgets -- findHeightChange, placeMinimap, placeCornerWidgets, placeExtraButtons, placeSquadIcons, writeLog (mod.h)
  |-- placeEscapeMenu -- centerWidget
  `-- placeCenteredWidgets -- centerWidget
```

## screenshot.cpp: saves a screenshot when the screenshot key is pressed

```
noteFrame: IsSavePending, SavedMessage, WasKeyDown -- isScreenshotKeyPressed, returns IsSavePending to core.cpp
  |-- saveScreenshot -- writeLog (mod.h)
  |     |-- copyFrame -- writeLog (mod.h)
  |     |-- createScreenshotFile -- getGameFolderPath, writeLog (mod.h)
  |     `-- writeBitmapFile
  |           `-- writeBytes -- writeLog (mod.h)
  `-- queueMessage -- queueHudText (overlay.cpp)
```

## ui_scale.cpp: scales the interface to the game screen size, and adds the scale sliders

```
installHook: LayoutState, Orig -- writeLog (mod.h)
  `-- registerScaleSliders -- findDefaultNumber (settings.cpp), registerSlider (mod_options.cpp), writeLog (mod.h)
prepareMissionSlider, prepareMenuSlider: LayoutState, ScreenScaling (screen_scale.cpp) -- isFrenchMenu (mod_options.cpp), setScaleSlider
  `-- getScaleLimit
getMissionScale, getMenuScale: LayoutState
applyMissionScale, applyMenuScale: LayoutState -- saveNumberLine (config.cpp)
  `-- switchLayout: ScreenScaling (screen_scale.cpp) -- getScaleLimit, setGameSize (screen_scale.cpp), writeLog (mod.h)
        |-- setLayoutSize -- setMenuOrigin, setRendererSize
        |-- reloadMenuMovie
        `-- placeWidgets (ingame_layout.cpp)
hookSessionInit, hookSessionDestroy: LayoutState, Orig -- switchLayout
hookChangeDialog: LayoutState, Orig -- readMenuDialogs
  |-- setOptionsOpen -- switchLayout
  `-- applyPendingClose -- readMenuDialogs, setOptionsOpen
hookManagerUpdate: LayoutState, Orig -- applyPendingClose
hookCreateContext: LayoutState, Orig, ScreenScaling (screen_scale.cpp) -- setRendererSize
  |-- isScaledScreenRenderer -- isBorderlessScreenSize, isModernScreenSize (resolution.cpp)
  `-- startGameScreen: ScreenScaling (screen_scale.cpp) -- switchLayout, patchDevice (screen_scale.cpp)
hookBlitImage: Orig, ScreenScaling (screen_scale.cpp) -- writeLog (mod.h)
hookShowMovieFrame: Orig, ScreenScaling (screen_scale.cpp), writes hookMovieBlt into the surface vtable
hookMovieBlt: Orig, ScreenScaling (screen_scale.cpp) -- isInGameScreen (screen_scale.cpp)
noteFrame: LayoutState -- isScaledScreenRenderer, startGameScreen
readScreenSize: ScreenScaling (screen_scale.cpp)
stop: ScreenScaling (screen_scale.cpp) -- setLayoutSize, placeWidgets (ingame_layout.cpp), unpatchDevice (screen_scale.cpp)
```
