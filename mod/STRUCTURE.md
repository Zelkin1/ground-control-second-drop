# Structure of mod/

This map shows the links between the folders of `mod/`. Each folder has a `STRUCTURE.md` that shows the links between its files, then the functions and variables inside each file. Together, the maps cover all the C++ code of the mod:

1. Find the folder in "Folders", and its links to other folders in "Calls between the folders".
2. Open the map of that folder. Its first diagram names the files on both sides of each call.
3. Go to the section of the file in that map. It shows the calls and the file variables of each function.

[docs/ARCHITECTURE.md](../docs/ARCHITECTURE.md) describes the include rules between the areas, the start and stop order, and the threads.

## Overview

```
gc.exe (the game)
  |  loads the DLL, and runs the hooks that it installs
  v
loader/ (wsock32.dll)
  |  ^
  |  |  up:   CoreHost_, for log lines, hook installation, and the game folder
  |  |  down: CoreApi_, for the game events (both structs are in base/core_api.h)
  v  |
main/ (gcsd_core.dll, with every folder below)
  |  installs, updates, and stops each feature
  |
  |-- gameplay/ ---- dropship/
  |-- sound/
  |-- graphics/ ---- effects/ fog/ fonts/ grass/ terrain/ textures/
  |-- interface/ --- camera/ menu/ ui/
  `-- pathfinding/ - coordination/ formation/ game/ groups/ neural/ route/

Folders that the others call:
  core/   services for the features: settings, patches, heap, HUD text, profiler, screen scale
  game/   addresses, field offsets, and functions of gc.exe
  base/   log declaration, vector math, fast math, and the interface between the DLLs
```

## Folders

| Folder | Content | Map |
|---|---|---|
| `base/` | headers that every area can use, such as vector math and the interface between the loader and the core | [map](base/STRUCTURE.md) |
| `game/` | typed access to the functions and data of gc.exe | [map](game/STRUCTURE.md) |
| `core/` | services for the features: settings and settings file, code patches, heap, HUD text, profiler, screen scale, game textures | [map](core/STRUCTURE.md) |
| `loader/` | `wsock32.dll`: proxy for the system DLL, game hooks, core reload | [map](loader/STRUCTURE.md) |
| `main/` | start and stop of the core, settings table | [map](main/STRUCTURE.md) |
| `pathfinding/` | bridge between the game and the formation movement, map clearance, worker threads | [map](pathfinding/STRUCTURE.md) |
| `pathfinding/coordination/` | routes and parking positions that avoid other squads | [map](pathfinding/coordination/STRUCTURE.md) |
| `pathfinding/formation/` | formation set-up, lanes, steering, avoidance | [map](pathfinding/formation/STRUCTURE.md) |
| `pathfinding/game/` | map grid of the game, and the steps of its movers | [map](pathfinding/game/STRUCTURE.md) |
| `pathfinding/groups/` | target positions of the squads in a group order | [map](pathfinding/groups/STRUCTURE.md) |
| `pathfinding/neural/` | neural network that drives the units, behind a switch | [map](pathfinding/neural/STRUCTURE.md) |
| `pathfinding/route/` | route geometry and route smoothing | [map](pathfinding/route/STRUCTURE.md) |
| `interface/camera/` | camera focus on a group, and camera rotation with the middle mouse button | [map](interface/camera/STRUCTURE.md) |
| `interface/menu/` | mod options, resolutions, title screen | [map](interface/menu/STRUCTURE.md) |
| `interface/ui/` | interface scale, in-game layout, ground clicks, screenshots | [map](interface/ui/STRUCTURE.md) |
| `graphics/` | view and render states of the scene, and hardware transform | [map](graphics/STRUCTURE.md) |
| `graphics/effects/` | width of the heal beams | [map](graphics/effects/STRUCTURE.md) |
| `graphics/fog/` | fog of war on the ground, the models, and the minimap | [map](graphics/fog/STRUCTURE.md) |
| `graphics/fonts/` | high resolution fonts | [map](graphics/fonts/STRUCTURE.md) |
| `graphics/grass/` | grass build, drawing, wind, shadows, and vehicle tracks | [map](graphics/grass/STRUCTURE.md) |
| `graphics/terrain/` | ground drawing and terrain detail range | [map](graphics/terrain/STRUCTURE.md) |
| `graphics/textures/` | large textures, and the switch between original and mod textures | [map](graphics/textures/STRUCTURE.md) |
| `gameplay/` | crushing, reverse orders, squad boarding, APC exits, hit slowdown, search budget, firing range rings | [map](gameplay/STRUCTURE.md) |
| `gameplay/dropship/` | dropship calls, healing, reinforcement | [map](gameplay/dropship/STRUCTURE.md) |
| `sound/` | music loop and voice volume | [map](sound/STRUCTURE.md) |

`interface/` holds only two headers next to its subfolders, so that it has no map: `interface.h` for the other folders, and `interface_internal.h` for the calls between its subfolders.

## Calls between the folders

Each line names the calling folder, the called functions, and the folder that defines them. `tools/list_function_links.py` prints the calls of each file from the code.

### Calls that most folders make

```
every folder but effects/ and base/               -- math, text, clock, and hook helpers --> base/
every folder but effects/, base/, loader/, main/,
coordination/, neural/, and route/                -- typed wrappers of gc.exe            --> game/
the core folders that write log lines             -- mod::writeLog                       --> main/ (core.cpp)
loader/                                           -- mod::writeLog                       --> loader/ (mod.cpp)
```

`mod::writeLog` has one declaration (`base/mod.h`) and one definition in each DLL. The definition in `main/` passes the line to the loader.

### Calls between the two DLLs

The loader and the core call each other only through the function pointers of `base/core_api.h` and the `start_core` export.

```
loader/ -- start_core                                                    --> main/ (core.cpp)
loader/ -- noteFrameStart, noteMapLoaded, stopCore                       --> main/ (core.cpp)
loader/ -- noteSquadUpdate, noteRoute, tickFormationMover,
           noteSquadDestroyed                                            --> pathfinding/ (bridge.cpp)
loader/ -- noteGroupPositions                                            --> pathfinding/groups/ (group_order.cpp)
loader/ -- getCoreHeap                                                   --> core/ (heap.cpp)
main/   -- writeLogLine                                                  --> loader/
main/ and the install functions that it calls -- installGameHook         --> loader/ (reload.cpp)
```

### Calls from main/ to the features

`main/core.cpp` makes these calls, except one: it passes `options::noteOptionValue` to `settings::load`, which calls it for each line of the settings file.

```
Folder                  At core start                       At each frame             At map load               At core stop
core/                   settings::load,                     settings::getConfig,                                core::removeAllPatches,
                        game_tex::installHooks,             prof::updateFrame, add,                             prof::stop
                        overlay::installHook                overlay::startFrame,
                                                            queueHudText
pathfinding/            bridge::start,                      bridge::isMissionRunning  bridge::noteMapLoaded     workers::stop,
                        installHoverTickHook                                                                    bridge::stop
interface/camera/       focus::installHook,                 middle_rotate::noteFrame  focus::noteMapLoaded
                        middle_rotate::installHook
interface/menu/         options::start, noteOptionValue,                              options::                 res::stop
                        installHooks, res::installHook,                               applyPendingValues
                        title::installHooks
interface/ui/           click::installHook,                 ui::noteFrame,                                      ui::stop
                        ui::installHook                     shot::noteFrame
graphics/               hardware::install                                                                       hardware::stop
graphics/effects/       beams::installWidth
graphics/fog/           fog::installHooks                   fog::noteFrame            fog::noteMapLoaded
graphics/fonts/         fonts::installHooks
graphics/grass/         grass::installHooks,                grass::finishBuild,       grass::noteMapLoaded,     grass::finishBuild
                        installWeedHook                     noteTrampleFrame          logHiddenWeeds
graphics/terrain/       terrain::installRenderer,
                        installDetailRange
graphics/textures/      tex::installLarge, installSwitch    tex::noteSwitchFrame                                tex::stopSwitch
gameplay/               apc::installHooks, and installHook  crush::noteFrame,
                        of crush, slow, reverse_order,      boarding::noteFrame
                        and budget
gameplay/dropship/      drop::installHooks                  drop::queueCallBadge      drop::noteMapLoaded
sound/                  music::installHook,
                        voice::installHook
```

`core::removeAllPatches` removes the patches of `effects/`, `terrain/`, `textures/`, and `menu/`, so that these folders have no stop function for them.

### Calls between the features, and from them to core/ and main/

```
core/                -- api::getGameFolderPath                                                  --> main/
gameplay/            -- settings::getConfig, game_tex::getOrLoad                                --> core/
gameplay/            -- bridge::getGameSquad, noteMoveOrder                                     --> pathfinding/
gameplay/dropship/   -- bridge::isMissionRunning, noteSquadRefilled, maps::blockMapDisc,
                        unblockMapDisc, getMapName, isCircleClear                               --> pathfinding/
gameplay/dropship/   -- fog::isGroundExplored, noteMovingDropshipModels                         --> graphics/fog/
gameplay/dropship/   -- grass::noteDownwash                                                     --> graphics/grass/
gameplay/dropship/   -- fire::drawRings                                                         --> gameplay/
gameplay/dropship/   -- settings::getConfig, game_tex::getOrLoad, overlay::queueBadgeText       --> core/

graphics/            -- scale::getScaling, keepDeviceHooks, setPrescaledViewport, getVtable     --> core/
graphics/effects/, terrain/, textures/ -- core::installPatches                                  --> core/
graphics/fog/        -- settings::getConfig, prof::add, markSceneStart                          --> core/
graphics/fog/        -- scene::findDevice, and the set and restore functions of render states   --> graphics/
graphics/fog/        -- bridge::getGameSquad                                                    --> pathfinding/
graphics/fonts/      -- game_tex::isGenerationCurrent, readGeneration, scale::getScaling        --> core/
graphics/fonts/      -- fog::drawImageWithCover                                                 --> graphics/fog/
graphics/fonts/      -- tex::isOriginalMode                                                     --> graphics/textures/
graphics/grass/      -- settings::getConfig, game_tex::getOrLoad, prof::add, addTotals,
                        scale::drawPrescaledIndexedPrimitive                                    --> core/
graphics/grass/      -- scene::read, findDevice, findClipPoint, findDistance, isBoxVisible,
                        findCloudLightFraction, findFogColor, and the set and restore
                        functions of render states                                              --> graphics/
graphics/grass/      -- fog::drawModelsByLight, findLightFactor, findSeenFraction,
                        isUnitHidden, readGameHeightmap                                         --> graphics/fog/
graphics/grass/      -- bridge::getGameSquad, workers::submitJob, waitForJobs                   --> pathfinding/
graphics/terrain/    -- settings::getConfig, prof::add                                          --> core/
graphics/terrain/    -- scene::findClipPoint, readScreenProjection, findCloudLightFraction,
                        findFogColor, setTransformStates, restoreTransformStates                --> graphics/

interface/camera/    -- settings::getConfig                                                     --> core/
interface/menu/      -- settings::getConfig, saveLine, applyValue, findIndex,
                        core::installPatches, scale::readScreenSize                             --> core/
interface/ui/        -- options::isFrenchMenu, registerSlider, res::isBorderlessScreenSize,
                        isModernScreenSize                                                      --> interface/menu/
interface/ui/        -- settings::getConfig, saveNumberLine, findDefaultNumber,
                        overlay::queueHudText, getVtable, scale::getScaling, patchDevice,
                        stopScaling, unpatchDevice, setGameSize, isInGameScreen                 --> core/
interface/ui/        -- api::getGameFolderPath                                                  --> main/

sound/               -- options::registerSlider                                                 --> interface/menu/
sound/               -- settings::getConfig, saveNumberLine, findDefaultNumber                  --> core/
```

`interface/ui/` and `sound/` pass callbacks to `options::registerSlider`, and `interface/menu/` calls them when it shows or moves a slider.

### Calls inside pathfinding/

```
pathfinding/   -- set-up, lanes, anchor, steering, and step-aside functions                     --> formation/
pathfinding/   -- coordination, reroute, and parking stamp functions                            --> coordination/
pathfinding/   -- grid cell functions, getCornerGap                                             --> game/

formation/     -- clearance tests of maps.cpp, tuning::getForType, workers::submitJob           --> pathfinding/
formation/     -- route point functions, smooth                                                 --> route/
formation/     -- useCopy, searchPath, getCornerGap, steerTo, accelerateTowardSpeed             --> game/
formation/     -- driveWithPathing, recordTeacherDecision, isPathingActive                      --> neural/
formation/     -- stampParked, unstampParked                                                    --> coordination/

coordination/  -- startRouteSearch, isCircleClear                                               --> pathfinding/
coordination/  -- isWideEnough                                                                  --> formation/
coordination/  -- getPoint                                                                      --> route/
coordination/  -- getCell, setCell, getCornerGap, searchPath                                    --> game/

route/         -- clearance tests of maps.cpp, tuning::getForType                               --> pathfinding/
route/         -- grid cell functions, searchForwardThenBackward                                --> game/

neural/        -- getClearanceM, isWayClear                                                     --> pathfinding/
neural/        -- steerToward, computeTeacherLabel                                              --> formation/
neural/        -- measureFreeDistance                                                           --> route/
neural/        -- getCell, isOutside, steerTo, accelerateTowardSpeed                            --> game/

game/          -- stampParkedForSearch, unstampParked                                           --> coordination/
```

`coordination/`, `formation/`, `game/`, `neural/`, and `route/` also call the inline functions of `pathfinding/sim.h`. `groups/` calls no other folder of `pathfinding/`.

## Variables shared between the folders

| Variable | Defined in | Written by | Read by |
|---|---|---|---|
| `settings::rows` and `rowCount`, the settings table | `main/settings.cpp` | none (constant) | `core/`, `interface/menu/` |
| `switches::`, the on/off switches | `pathfinding/switches.cpp` | `core/`, through the settings table | `main/`, `pathfinding/`, `coordination/`, `formation/`, `neural/` |
| `sim::`, the state of the units and squads | `pathfinding/bridge.cpp` | see the maps of the readers | `pathfinding/`, `coordination/`, `formation/`, `game/`, `neural/` |
| `coord::StampBox`, one per thread | `pathfinding/coordination/stamping.cpp` | `coordination/`, `formation/` | `coordination/`, `formation/` |
| `neural::FrameCount` | `pathfinding/neural/neural_driving.cpp` | builds outside `mod/` | `neural/` |
| `neural::ActiveTeacherMode` | `pathfinding/neural/neural_driving.cpp` | builds outside `mod/` | `neural/`, `formation/` |

`Config` (`core/config.cpp`), the mod settings, and `ScreenScaling` (`core/screen_scale.cpp`), the screen sizes and scale factors, are private to their files: other folders read them through `settings::getConfig` and `scale::getScaling`.
