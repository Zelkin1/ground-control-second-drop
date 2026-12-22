# Structure of interface/menu/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
ai_voice_volume.cpp -- options::registerSlider --> mod_options.cpp
core.cpp            -- options::applyPendingValues, options::installHooks, options::start, and
                       options::noteOptionValue as the callback of settings::load --> mod_options.cpp
core.cpp            -- res::installHook, res::stop --> resolution.cpp
core.cpp            -- title::installHooks --> title_screen.cpp
ui_scale.cpp        -- options::isFrenchMenu, options::registerSlider --> mod_options.cpp
ui_scale.cpp        -- res::isBorderlessScreenSize, res::isModernScreenSize --> resolution.cpp

Calls between the files:
mod_options.cpp  -- title::findMenuPosition --> title_screen.cpp
resolution.cpp   -- options::buildOptionWidget --> mod_options.cpp
title_screen.cpp -- options::finishPageParse, options::startPageParse --> mod_options.cpp

Variables shared between the files and with other folders: none.
Includes between the files: none. Every file includes the module headers ../interface.h and ../interface_internal.h.
```

## mod_options.cpp: adds the "second drop" Mod tab and the mod sliders to the game options

```
hookListUpdate: Orig
  |-- isCursorOverWidget
  `-- scrollListByWheel
hookBindSlider: GeneralPageInBuild, IsFrenchMenu, Orig, RegisteredSliders, SliderCount, VoiceLabel -- containsIgnoringCase (text.h)
  `-- addSliders(GeneralPageInBuild, RegisteredSliders, SliderCount, VoiceLabel, Orig)
        `-- constructOptionWidget
hookBuildGeneralPage: GeneralPageInBuild, Orig, RegisteredSliders, SliderCount, VoiceLabel
  `-- addSliders(RegisteredSliders, SliderCount, VoiceLabel, Orig)
hookLoadMenuOptions: OptionCells, Orig, RegisteredSliders, SliderCount, RowValues
  `-- fillCells(OptionCells, RowValues)
        `-- writeCell
hookSaveMenuOptions: OptionCells, Orig, RegisteredSliders, SliderCount, RowValues
  `-- saveChangedValues(OptionCells, RowValues) -- applyValue, saveLine (config.cpp)
        `-- formatCell
hookSliderDraw: OptionCells, Orig
  |-- formatOptionNumber(OptionCells)
  `-- drawSliderNumber
start: OptionCells, RowValues
  `-- storeNormalizedValue(RowValues, OptionCells) -- writeCell, formatCell
noteOptionValue: OptionCells, RowValues
  `-- storeNormalizedValue(RowValues, OptionCells)
applyPendingValues: RowValues -- applyValue (config.cpp)
buildOptionWidget: IsFrenchMenu, OptionCells -- findIndex (config.cpp)
  `-- buildSettingWidget(OptionCells)
        `-- constructOptionWidget
startPageParse: OptionCells, RowValues
  `-- fillCells(OptionCells, RowValues)
finishPageParse: IsFrenchMenu, OptionCells -- writeLog (mod.h)
  |-- isGameOptionsTab
  |-- addModTab -- findMenuPosition (title_screen.cpp)
  |     `-- getFactionIndex
  |-- findPageList
  `-- fillModList(OptionCells, IsFrenchMenu)
        `-- buildSettingWidget
isFrenchMenu: IsFrenchMenu
registerSlider: RegisteredSliders, SliderCount
installHooks: Orig -- writeLog (mod.h)
  `-- installMenuHooks(Orig) -- writeLog (mod.h)
```

## resolution.cpp: adds modern screen sizes to the video menu

```
hookSetRendererSize: Orig, ScreenSizes -- getConfig (config.cpp)
  `-- setFirstBorderlessScreen(ScreenSizes, Orig) -- writeLog (mod.h)
        |-- markWindowMode
        |-- coverDesktop
        `-- noteBorderlessRefused -- writeLog (mod.h)
hookApplyVideoMenu: Orig, ScreenSizes -- getConfig (config.cpp)
  |-- updateBorderless(ScreenSizes) -- readScreenSize (screen_scale.cpp)
  |     |-- isMoviePlaying
  |     |-- restartMovie -- writeLog (mod.h)
  |     |-- enterBorderless -- writeLog (mod.h)
  |     |     |-- markWindowMode
  |     |     |-- coverDesktop
  |     |     |-- recreateScreen
  |     |     |-- noteBorderlessRefused
  |     |     |-- leaveBorderless -- writeLog (mod.h), readScreenSize (screen_scale.cpp)
  |     |     |     |-- markWindowMode
  |     |     |     |-- recreateScreen
  |     |     |     `-- resetMouseArea
  |     |     `-- resetMouseArea
  |     `-- leaveBorderless
  |-- isDeviceChange
  |-- isMoviePlaying
  |-- isModernSizeCurrent(ScreenSizes) -- readScreenSize (screen_scale.cpp)
  |-- runGameChange(Orig)
  |-- restartMovie
  |-- getStartWidth
  |-- applyModernSize(ScreenSizes)
  |     |-- resizeRenderer -- writeLog (mod.h), readScreenSize (screen_scale.cpp)
  |     |     |-- recreateScreen
  |     |     `-- resetMouseArea
  |     `-- saveSize -- saveLine (config.cpp)
  `-- leaveModernSize(ScreenSizes) -- readScreenSize (screen_scale.cpp)
        `-- saveSize
hookAddSizeEntry: Orig, ScreenSizes
  `-- makeModernSizeRow(ScreenSizes, Orig)
hookWindowProc: Orig, ScreenSizes
  `-- placeDesktopCursor(ScreenSizes)
hookAddPageWidget: Orig, ScreenSizes -- buildOptionWidget (mod_options.cpp)
isModernScreenSize
isBorderlessScreenSize: ScreenSizes -- getConfig (config.cpp)
installHook: Orig, ScreenSizes -- getConfig (config.cpp), installPatches (code_patch.cpp), writeLog (mod.h)
  |-- findOfferedSizes -- writeLog (mod.h)
  |     `-- isDisplayMode
  `-- findSavedIndex(ScreenSizes) -- writeLog (mod.h)
stop: Orig
```

## title_screen.cpp: shows the mod logo and version on the title screen, and slows the menu movies

```
hookPictureDraw: LogoPicture, Orig
hookDialogParse: LogoPicture, Orig -- finishPageParse, startPageParse (mod_options.cpp)
  `-- addLogo -- findMenuPosition
hookVersionTextSetup: IsVersionTextSetupRunning, Orig
hookSetText: IsVersionTextSetupRunning, Orig
hookMovieUpdate: MenuClock, Orig
  |-- isOnMenuClock -- containsIgnoringCase (text.h)
  `-- enterMenuClock(MenuClock)
hookMovieDraw: MenuClock, Orig
  |-- isOnMenuClock
  `-- enterMenuClock(MenuClock)
hookMovieWidgetDraw
hookMovieLoad: MenuClock, Orig
  |-- isOnMenuClock
  `-- enterMenuClock(MenuClock)
findMenuPosition
installHooks: Orig -- writeLog (mod.h)
```
