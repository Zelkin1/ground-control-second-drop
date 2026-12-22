# Structure of main/

The [map of mod/](../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, and a file name in parentheses after a call names the file that defines the called function. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
reload.cpp (loader)  -- start_core, and through the core interface stopCore,
                        noteMapLoaded                                       --> core.cpp
hooks.cpp (loader)   -- through the core interface noteFrameStart, noteMapLoaded --> core.cpp
most mod files       -- writeLog                                                  --> core.cpp
screenshot.cpp, config.cpp (core) -- getGameFolderPath                            --> core.cpp

Calls between the files: none.

Variables shared between the files and with other folders:
settings::rows, rowCount (settings.cpp), the settings table, read by config.cpp (mod/core),
  mod_options.cpp, and write_switches_doc.cpp (tools/mod)
switches:: on/off switches (switches.cpp, mod/pathfinding), written through the table rows;
  core.cpp reads IsCrushOn for the frame step of crush

Includes between the files: none; each file includes settings.h (mod/core).
```

## core.cpp: starts the core DLL, installs the hooks, and runs the frame and map load steps

```
start_core: Host, LoadTime
  |-- start (mod_options.cpp), load (config.cpp, with noteOptionValue of mod_options.cpp as callback),
  |   start (bridge.cpp)
  |-- logCpuFeatures -- writeLog
  `-- the install function of each mod area (installHook and similar, about 30 files)
noteFrameStart: HudToggle, LoadTime
  |-- getConfig (config.cpp), finishBuild (grass), isMissionRunning (bridge.cpp), updateFrame, add (profiler.cpp),
  |   startFrame, queueHudText (overlay.cpp)
  `-- the frame step of each mod area: noteFrame (ui, middle_rotate, crush, squad_boarding, fog, screenshot),
      noteTrampleFrame (grass), queueCallBadge (dropship), noteSwitchFrame (texture_switch.cpp)
stopCore -- finishBuild (grass), removeAllPatches (code_patch.cpp), and the stop function of each area that
            keeps other state in the game (profiler, workers, bridge, resolution, ui, hardware, texture_switch)
noteMapLoaded
  `-- applyPendingValues (mod_options.cpp), noteMapLoaded (grass.cpp, dropship_call.cpp,
      group_focus.cpp, bridge.cpp, fog_of_war.cpp), logHiddenWeeds (game_weeds.cpp)
writeLog: Host -- getConfig (config.cpp)
getGameFolderPath: Host
```

## settings.cpp: holds the settings table, one row per setting in options tab order

No functions. `config.cpp` (mod/core) reads and applies the rows.
