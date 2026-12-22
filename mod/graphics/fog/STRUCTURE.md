# Structure of graphics/fog/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp            -- fog::installHooks, fog::noteFrame, fog::noteMapLoaded         --> fog_of_war.cpp
dropship_call.cpp   -- fog::isGroundExplored                                      --> fog_of_war.cpp
dropship_visual.cpp -- fog::noteMovingDropshipModels                              --> fog_models.cpp
grass.cpp           -- fog::drawModelsByLight                                     --> fog_of_war.cpp
grass_build.cpp     -- fog::findLightFactor                                       --> fog_of_war.cpp
grass_ground.cpp    -- fog::readGameHeightmap                                     --> fog_of_war.cpp
grass_trample.cpp   -- fog::isUnitHidden                                          --> fog_of_war.cpp
grass_tuft.cpp      -- fog::findSeenFraction                                      --> fog_of_war.cpp
hd_fonts.cpp        -- fog::drawImageWithCover                                    --> fog_minimap.cpp

Calls between the files:
fog_of_war.cpp      -- fog::installPolygonHook, fog::takeNotedDropshipModels,
                       fog::noteModelFrame, fog::drawModelsLit                    --> fog_models.cpp
fog_of_war.cpp      -- fog::installMinimapHook                                    --> fog_minimap.cpp
fog_minimap.cpp     -- fog::findCloudlessLightFactor, fog::findSeenFraction       --> fog_of_war.cpp

Variables shared between the files and with other folders: none.
Includes between the files: all three files include graphics.h, and fog_of_war.cpp and fog_minimap.cpp fog_of_war.h.
fog_of_war.cpp and fog_models.cpp include fog_models.h: `fog::CellsVisionLevels_`, the levels, and `fog::interpolateLevelFraction`.
```

## fog_of_war.cpp: tracks the explored and seen ground, and darkens or hides the ground on the rest

```
installHooks: Orig -- installTypedHook, writeLog (mod.h), installPolygonHook (fog_models.cpp),
                      installMinimapHook (fog_minimap.cpp)
hookDrawTerrain: IsFogReady, Orig, GameHeightmap, ShownHeightmap -- getConfig (config.cpp), readClockSec (timer.h),
                 markSceneStart, add (profiler.cpp)
hookDrawSceneModels: Orig -- drawModelsByLight, readClockSec (timer.h), add (profiler.cpp)
drawModelsByLight: IsFogReady -- getConfig (config.cpp), drawModelsLit (fog_models.cpp)
noteMapLoaded: IsMapLoadPending
noteFrame: CellsVisionLevels, IsFogReady, IsMapLoadPending, AreTeamsLogged, LoggedZoneCount, ShownHeightmap, GameHeightmap
           -- getConfig (config.cpp), writeLog (mod.h), takeNotedDropshipModels, noteModelFrame (fog_models.cpp)
  |-- findPlayerTeamField
  |-- markMapUnexplored(CellsVisionLevels, ShownHeightmap, GameHeightmap)
  |-- revealAroundAlliedUnits(CellsVisionLevels) -- isSeeingUnit, getGameSquad (bridge.cpp)
  |     `-- revealCircle(CellsVisionLevels)
  |-- revealDropZones(CellsVisionLevels) -- revealCircle, findDropZones (gc_dropships.cpp)
  |-- revealLandingPoints(CellsVisionLevels) -- revealCircle, findLandingGameDropships (gc_dropships.cpp)
  |-- findHiddenLightLevels
  `-- updateShownLight(CellsVisionLevels, ShownHeightmap, GameHeightmap)
readGameHeightmap: ShownHeightmap, GameHeightmap
isGroundExplored: CellsVisionLevels, IsFogReady -- getConfig (config.cpp), interpolateLevelFraction (fog_models.h)
findLightFactor: CellsVisionLevels, IsFogReady -- getConfig (config.cpp), interpolateLevelFraction (fog_models.h)
findCloudlessLightFactor: CellsVisionLevels, IsFogReady -- getConfig (config.cpp), interpolateLevelFraction (fog_models.h)
findSeenFraction: CellsVisionLevels, IsFogReady -- getConfig (config.cpp), interpolateLevelFraction (fog_models.h)
isUnitHidden: CellsVisionLevels, IsFogReady -- getConfig (config.cpp), findPlayerTeamField, interpolateLevelFraction (fog_models.h)
```

## fog_models.cpp: lights, dims, and hides the models by the light of their ground

```
installPolygonHook: Orig -- installTypedHook, writeLog (mod.h)
hookDrawPolygon: Orig, PolygonLightStep -- dimColor
takeNotedDropshipModels: EntitiesModelList
noteMovingDropshipModels: EntitiesModelList
noteModelFrame: EntitiesModelList, CellsModelFade
  |-- updateModelFades(CellsModelFade) -- findFadedLightLevel
  `-- collectEntityModels(EntitiesModelList) -- interpolateLevelFraction (fog_models.h)
drawModelsLit: EntitiesModelList, CellsModelFade, PolygonLightStep, ShownModels
  |-- findCellFadedLightStep(CellsModelFade) -- findFadedLightLevel
  |-- findModelLightStep(EntitiesModelList) -- hasModel
  |-- countLightGroups
  `-- fillShownModels(ShownModels)
```

## fog_minimap.cpp: darkens the minimap like the ground

```
installMinimapHook: Orig -- installTypedHook, writeLog (mod.h)
hookDrawMinimap: WaitingMinimap, WaitingTexture, Orig, CoverVertices -- getConfig (config.cpp)
  |-- readMinimapSquare
  `-- drawMinimapCover(CoverVertices) -- findDevice, setRenderStates, setStageStates, restoreStageStates,
        |                                restoreRenderStates (scene_view.cpp)
        `-- drawCoverGrid(CoverVertices)
              |-- findRowColors -- findCoverColor -- findCloudlessLightFactor, findSeenFraction (fog_of_war.cpp)
              |-- drawCoverQuads(CoverVertices)
              `-- fillCoverQuad(CoverVertices)
drawImageWithCover: WaitingMinimap, WaitingTexture, CoverVertices -- drawMinimapCover, findDevice (scene_view.cpp)
```

## fog_models.h: the vision levels shared by the fog files

```
interpolateLevelFraction
```
