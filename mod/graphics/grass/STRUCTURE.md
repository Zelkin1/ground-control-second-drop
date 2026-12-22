# Structure of graphics/grass/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp            -- installHooks, finishBuild, noteMapLoaded        --> grass.cpp
core.cpp            -- installWeedHook, logHiddenWeeds                --> game_weeds.cpp
core.cpp            -- noteTrampleFrame                               --> grass_trample.cpp
dropship_visual.cpp -- noteDownwash                                   --> grass_wind.cpp

Calls between the files:
grass.cpp       -- readGroundTables, noteGroundMapLoaded,
                   prepareTerrainGridCopy                             --> grass_ground.cpp
grass.cpp       -- startBuild, waitForBuild                           --> grass_build.cpp
grass.cpp       -- drawSolidPass, drawSoftEdges                       --> grass_draw.cpp
grass.cpp       -- installShadowHook, startShadowFrame                --> grass_shadows.cpp
grass.cpp       -- clearTrampleGrid                                   --> grass_trample.cpp
grass.cpp       -- readWind                                           --> grass_wind.cpp
grass_build.cpp -- findGroundSample, findGroundHeight,
                   interpolateGroundLight, findLitGrassDensity,
                   isBlockedGround                                    --> grass_ground.cpp
grass_build.cpp -- startCacheFrame, findBlockCache                    --> grass_cache.cpp
grass_build.cpp -- pickBlockShadows                                   --> grass_shadows.cpp
grass_build.cpp -- pickBlockGusts, findGust, findDownwash             --> grass_wind.cpp
grass_build.cpp -- findTrampled                                       --> grass_trample.cpp
grass_build.cpp -- addTuft                                            --> grass_tuft.cpp
grass_build.cpp -- findPatchNoise                                     --> grass_noise.h
grass_tuft.cpp  -- findGroundHeight                                   --> grass_ground.cpp
grass_tuft.cpp  -- splitByUnitShadow                                  --> grass_shadows.cpp
grass_tuft.cpp  -- findPatchNoise                                     --> grass_noise.h

Variables shared between the files: none.

Includes between the files, besides each file's own header:
grass.cpp         -> grass_build.h, grass_draw.h, grass_ground.h, grass_shadows.h,
                     grass_trample.h, grass_view.h, grass_wind.h
grass_build.cpp   -> grass_cache.h, grass_ground.h, grass_noise.h, grass_shadows.h,
                     grass_trample.h, grass_tuft.h, grass_view.h, grass_wind.h
grass_build.h     -> grass_draw.h
grass_tuft.cpp    -> grass_noise.h
grass_tuft.h      -> grass_draw.h, grass_ground.h, grass_shadows.h, grass_trample.h,
                     grass_view.h
grass_shadows.cpp -> grass_cache.h
grass_view.h      -> grass_wind.h
```

## grass.cpp: coordinates the grass of each frame

```
installHooks: Orig, BuildAhead, BuildStatus
  |-- hookDrawLitModels (installed as the hook)
  `-- installShadowHook (grass_shadows.cpp)
finishBuild: BuildAhead, BuildStatus -- waitForBuild(BuildStatus) (grass_build.cpp)
noteMapLoaded: BuildAhead
  |-- finishBuild
  `-- noteGroundMapLoaded (grass_ground.cpp), clearTrampleGrid (grass_trample.cpp)
hookDrawLitModels: EdgeSort, BuildAhead, Orig, EdgeVertices, BuildStatus, KeptGrassTexture -- getConfig (config.cpp)
  |-- finishBuild
  |-- startShadowFrame (grass_shadows.cpp), prepareTerrainGridCopy (grass_ground.cpp)
  |-- prepareGrassDraw(BuildAhead, BuildStatus, KeptGrassTexture) -- getOrLoad (game_textures.cpp)
  |     |-- readGroundTables (grass_ground.cpp)
  |     |-- readGrassView
  |     |-- readGrassSettings -- findBareLevel
  |     |-- readWind (grass_wind.cpp)
  |     `-- startBuild(BuildStatus), waitForBuild(BuildStatus) (grass_build.cpp)
  |-- drawSolidPass (grass_draw.cpp)
  |-- drawModelsByLight (fog_of_war.cpp)
  |-- orderEdgeVertices(EdgeSort, EdgeVertices)
  |     |-- storeQuadDepths -- findQuadDepth
  |     `-- countDepthBuckets
  `-- drawSoftEdges (grass_draw.cpp)
```

## grass_build.cpp: builds the tufts in parallel jobs

```
startBuild: GrassBuild, TuftBuild, BuildView, BuildSceneView, BuildWind, BuildGround,
            VisibleBlocks, BuildJobs, JobShadows, JobGusts, JobGustCircles,
            GrassVertices -- submitJob (workers.cpp)
  |-- findVisibleBlocks(VisibleBlocks) -- submitJob, waitForJobs (workers.cpp)
  |     |-- findMaxTuftHeightM
  |     |-- runBlockSearchJob(&Search), one pool job per build job
  |     |     |-- findFlatDistanceM
  |     |     `-- isBlockVisible -- findGroundHeight (grass_ground.cpp)
  |     `-- compareBlockDistances (sort callback)
  |-- startCacheFrame, findBlockCache (grass_cache.cpp)
  `-- runBuildJob(&Job), one pool job per build job
        `-- addBlockTufts -- addStageTicks, findFlatDistanceM
              |-- pickBlockShadows (grass_shadows.cpp), pickBlockGusts (grass_wind.cpp)
              `-- addCellTufts -- addStageTicks, findFlatDistanceM, findTuftSizeFactor
                    |-- findCoverFraction -- findPatchNoise (grass_noise.h)
                    |-- findCandidateGround -- findGroundSample, findGroundHeight,
                    |                          interpolateGroundLight, findLitGrassDensity,
                    |                          isBlockedGround (grass_ground.cpp)
                    |-- interpolateGroundLight (grass_ground.cpp), findLightFactor (fog_of_war.cpp)
                    |-- findGust, findDownwash (grass_wind.cpp)
                    |-- findTrampled (grass_trample.cpp)
                    `-- addTuft (grass_tuft.cpp)
waitForBuild: BuildJobs, TuftBuild, VertexSlices -- waitForJobs (workers.cpp)
```

## grass_ground.cpp: reads the ground tables and samples the tile textures

```
readGroundTables: MapGround, TilesSamples -- readGameHeightmap (fog_of_war.cpp)
  |-- readPlayfield
  `-- prepareGroundSamples(MapGround, TilesSamples)
        |-- sampleTexture -- sampleTileBlock, freeImage
        |     `-- loadUsableImage -- freeImage
        |-- markRoadBlocks -- findSetTextureColor -- sampleTexture
        `-- findBumpTextureLevel -- loadUsableImage, freeImage
noteGroundMapLoaded: MapGround
prepareTerrainGridCopy: MapGround
findGroundSample: MapGround, TilesSamples
findGroundHeight -- getMapCell
interpolateGroundLight -- addCellLight -- getMapCell, findCloudLightFraction (scene_view.h)
findLitGrassDensity -- findGrassDensity -- findHueDegrees
isBlockedGround
```

## grass_shadows.cpp: records the unit shadows and tests the tufts against them

```
installShadowHook: Orig
  `-- hookDrawShadowPart (installed as the hook)
hookDrawShadowPart: FrameRoles, Orig
  `-- recordPart(FrameRoles) -- recordPolygon
startShadowFrame: FrameRoles, ShadowBins, BinEntries
  `-- sortShadowsIntoBins -- findBinCoordinate, addBinEntry
pickBlockShadows: FrameRoles, ShadowBins, BinEntries
  `-- addBlockShadow -- isBoxApart
splitByUnitShadow: FrameRoles
  |-- isBoxApart, addPolygonCrossings
  `-- isInUnitShadow -- isInPolygon -- isBoxApart
```

## grass_trample.cpp: stamps the unit tracks into the grass

```
noteTrampleFrame: TrampleState, TrampleTiles, StampedUnits, NextStampedUnits
  |-- getGameSquad (bridge.cpp), isUnitHidden (fog_of_war.cpp)
  |-- findStampedUnit
  |-- stampUnit(TrampleState, TrampleTiles) -- findShownPos, makeDirectionLevel
  |     |-- findNextStamp -- makeDirectionLevel
  |     `-- stampTrack
  |           |-- findCellCoordinate
  |           |-- findCell -- getTile
  |           `-- flattenCell -- findFlatFraction, findLevelDirection, startCellTurn
  |                 `-- findTurnedLean -- findLevelDirection
  `-- freeRisenTiles(TrampleState, TrampleTiles)
clearTrampleGrid: TrampleState
findTrampled: TrampleState, TrampleTiles
  |-- findCellCoordinate
  `-- findCell(TrampleState, TrampleTiles), findFlatFraction, findTurnedLean
```

## grass_tuft.cpp: builds the quads of one tuft

```
addTuft
  |-- findPatchNoise (grass_noise.h)
  |-- varyGroundColor -- findPatchNoise (grass_noise.h)
  |-- findSheenScale -- findSeenFraction (fog_of_war.cpp)
  |-- offsetPoint, buildWorldVertex -- findFogColor (scene_view.h)
  |-- makeTuftColor -- makeTintLevel
  |-- findTuftTop -- findGroundHeight (grass_ground.cpp)
  `-- splitByUnitShadow (grass_shadows.cpp)
```

## grass_wind.cpp: computes the gusts and the dropship downwash

```
noteDownwash: NotedDownwashes, IsSlotLimitLogged
  `-- isFresh
readWind: NotedDownwashes -- isFresh, wrapGustPeriod
pickBlockGusts
  |-- findBoxDistanceSquared, findBlobStrength, addGustCircle
  `-- isBlobInBox -- findBoxDistanceSquared
findGust
findDownwash
```

## grass_draw.cpp: draws the tuft quads in two passes

```
drawSolidPass
  |-- findSolidAlphaReference
  `-- drawGrassPass
drawSoftEdges
  |-- findSolidAlphaReference
  `-- drawGrassPass
```

## grass_cache.cpp: keeps the ground data of the blocks between frames

```
startCacheFrame: SlotPool
findBlockCache: SlotPool, Caches, CachedGrounds
  `-- takeSlot(SlotPool, Caches)
```

## game_weeds.cpp: leaves the weed props of the game out of the map load

```
installWeedHook: Orig
  `-- hookCreateProp (installed as the hook)
hookCreateProp: Orig, HiddenWeedCount -- getConfig (config.cpp)
logHiddenWeeds: HiddenWeedCount
```

## grass_noise.h: the patch noise of the grass density

```
findPatchNoise -- drawFraction, start (rng.h), mixCell (hashing.h), smoothStep (fast_math.h)
```
