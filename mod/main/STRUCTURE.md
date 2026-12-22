# Structure of main/

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, and a file name in parentheses after a call names the file that defines the called function. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
reload.cpp (loader)  -- start_core, and through the core interface stopCore,
                        noteMapLoaded                                       --> core.cpp
hooks.cpp (loader)   -- through the core interface noteFrameStart, noteMapLoaded --> core.cpp
most mod files       -- writeLog                                                  --> core.cpp
screenshot.cpp       -- getGameFolderPath                                         --> core.cpp
mod_options.cpp      -- saveLine, applyValue                                           --> config.cpp
resolution.cpp       -- saveLine                                                  --> config.cpp
ui_scale.cpp, ai_voice_volume.cpp -- saveNumberLine                               --> config.cpp
mod_options.cpp      -- findIndex                                                 --> settings.cpp
ui_scale.cpp, ai_voice_volume.cpp -- findDefaultNumber                            --> settings.cpp

Calls between the files:
core.cpp   -- load                                                                --> config.cpp
config.cpp -- writeLog, getGameFolderPath                                         --> core.cpp
config.cpp -- findIndex                                                           --> settings.cpp

Variables shared between the files and with other folders:
settings::rows, rowCount (settings.cpp), the settings table, read by config.cpp,
  mod_options.cpp, and write_switches_doc.cpp (tools/mod)
Config (core.cpp), the mod settings, passed to config.cpp and the install functions; mod_options.cpp
  keeps its address and writes it when an option changes
switches:: on/off switches (switches.cpp, mod/pathfinding), written through the table rows;
  core.cpp reads is_crush_on, is_squad_boarding_on, and is_boarding_active_test_on for the frame
  steps of crush and squad_boarding

Includes between the files: none; each file includes settings.h (mod/core).
```

## core.cpp: starts the core DLL, installs the hooks, and runs the frame and map load steps

```
start_core: Host, Config, LoadTime
  |-- start (mod_options.cpp), load (config.cpp), start (bridge.cpp)
  |-- logCpuFeatures -- writeLog
  `-- the install function of each mod area (installHook and similar, about 30 files)
noteFrameStart: HudToggle, Config, LoadTime
  |-- finishBuild (grass), isMissionRunning (bridge.cpp), updateFrame, add (profiler.cpp),
  |   startFrame, queueHudText (overlay.cpp)
  `-- the frame step of each mod area: noteFrame (ui, middle_rotate, crush, squad_boarding, fog, screenshot),
      noteTrampleFrame (grass), queueCallBadge (dropship), noteSwitchFrame (game_textures.cpp)
stopCore -- finishBuild (grass), storeBlockedDiscs (dropship), and the stop function of each mod
            area (profiler, workers, bridge, resolution, ui, hardware, textures, terrain, beams)
noteMapLoaded
  `-- applyPendingValues (mod_options.cpp), noteMapLoaded (grass.cpp, dropship_call.cpp,
      group_focus.cpp, bridge.cpp, fog_of_war.cpp), logHiddenWeeds (game_weeds.cpp),
      restoreBlockedDiscs (dropship)
writeLog: Host, Config
getGameFolderPath: Host
```

## config.cpp: reads and writes the settings file and applies its values

```
applyValue -- writeLog (core.cpp)
  `-- applyResolution, applyScaleFactor, applyOnOff, applyWholeNumber, applyFloat, applyChoice,
      readNumber, readWholeNumber (text.h)
load -- getGameFolderPath, writeLog (core.cpp), splitSettingLine (text.h), findIndex (settings.cpp),
  |     noteOptionValue (mod_options.cpp)
  |-- applyDefaults -- applyValue
  |-- checkSettingsVersion -- readWholeNumber (text.h)
  `-- applyValue
saveLine -- replaceConfigFile, getGameFolderPath, writeLog (core.cpp), splitSettingLine (text.h)
saveNumberLine -- saveLine
```

## settings.cpp: holds the settings table, one row per setting in options tab order

```
findIndex
findDefaultNumber -- findIndex
```
