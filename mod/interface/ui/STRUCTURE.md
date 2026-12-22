# Structure of interface/ui/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, and the names after a colon are the file variables that a function reads or writes. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp          -- click::installHook                           --> ground_click.cpp
core.cpp          -- shot::noteFrame                              --> screenshot.cpp
core.cpp          -- ui::installHook, ui::noteFrame, ui::stop     --> ui_scale.cpp
mod_options.cpp   -- the slider callbacks of registerScaleSliders --> ui_scale.cpp

Calls between the files:
ui_scale.cpp      -- layout::placeWidgets                    --> ingame_layout.cpp

Variables shared between the files and with other folders: none.

Includes between the files: none. Every file includes the module header ../interface.h, and
ingame_layout.cpp and ui_scale.cpp also include ../interface_internal.h.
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
installHook: LayoutState, Orig -- getConfig (config.cpp), writeLog (mod.h)
  `-- registerScaleSliders -- findDefaultNumber (config.cpp), registerSlider (mod_options.cpp), writeLog (mod.h)
prepareMissionSlider, prepareMenuSlider: LayoutState -- getScaling (screen_scale.cpp), isFrenchMenu (mod_options.cpp), setScaleSlider
  `-- getScaleLimit
getMissionScale, getMenuScale: LayoutState
applyMissionScale, applyMenuScale: LayoutState -- saveNumberLine (config.cpp)
  `-- switchLayout -- getScaleLimit, getScaling, setGameSize (screen_scale.cpp), writeLog (mod.h)
        |-- setLayoutSize -- setMenuOrigin, setRendererSize
        |-- reloadMenuMovie
        `-- placeWidgets (ingame_layout.cpp)
hookSessionInit, hookSessionDestroy: LayoutState, Orig -- switchLayout
hookChangeDialog: LayoutState, Orig -- readMenuDialogs
  |-- setOptionsOpen -- switchLayout
  `-- applyPendingClose -- readMenuDialogs, setOptionsOpen
hookManagerUpdate: LayoutState, Orig -- applyPendingClose
hookCreateContext: LayoutState, Orig -- setRendererSize, getScaling, stopScaling (screen_scale.cpp)
  |-- isScaledScreenRenderer -- isBorderlessScreenSize, isModernScreenSize (resolution.cpp)
  `-- startGameScreen -- switchLayout, patchDevice (screen_scale.cpp)
hookBlitImage: Orig -- getScaling (screen_scale.cpp), writeLog (mod.h)
hookShowMovieFrame: Orig, writes hookMovieBlt into the surface vtable -- getScaling (screen_scale.cpp)
hookMovieBlt: Orig -- getScaling, isInGameScreen (screen_scale.cpp)
noteFrame: LayoutState -- isScaledScreenRenderer, startGameScreen
stop -- setLayoutSize, placeWidgets (ingame_layout.cpp), getScaling, unpatchDevice (screen_scale.cpp)
```
