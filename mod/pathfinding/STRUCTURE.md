# Structure of pathfinding/

The [map of mod/](../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, the names in parentheses right after a call are the file variables whose entries it passes, and a file name in parentheses after a call names the file that defines the called function. `tools/list_function_links.py` prints the same links from the code. The subfolders route/, formation/, coordination/, groups/, game/, and neural/ have maps of their own.

```
Calls from outside the folder:
core.cpp          -- start, stop, installHoverTickHook, noteMapLoaded, isMissionRunning,
                     and through the core interface noteSquadUpdate, noteRoute,
                     tickFormationMover, noteSquadDestroyed                      --> bridge.cpp
crush.cpp, squad_boarding.cpp, fog_of_war.cpp, grass_trample.cpp -- getGameSquad --> bridge.cpp
dropship_call.cpp -- isMissionRunning                                           --> bridge.cpp
dropship_reinforce.cpp -- noteSquadRefilled                                     --> bridge.cpp
reverse_order.cpp -- noteMoveOrder                                              --> bridge.cpp
moving_ahead.cpp, reroute.cpp -- startRouteSearch (declared in sim.h)           --> bridge.cpp
dropship_call.cpp -- blockMapDisc                                               --> maps.cpp
dropship_server.cpp -- unblockMapDisc                                           --> maps.cpp
dropship_faction.cpp -- getMapName                                              --> maps.cpp
dropship_reinforce.cpp, stamping.cpp, detour.cpp, steering.cpp,
smoothing.cpp     -- isCircleClear                                              --> maps.cpp
avoidance.cpp, detour.cpp, steering.cpp, neural_inputs.cpp -- isWayClear        --> maps.cpp
formation.cpp, route.cpp -- isLineClear                                         --> maps.cpp
route.cpp, distance_field.cpp, neural_inputs.cpp -- getClearanceM               --> maps.cpp
smoothing.cpp     -- findClosestBlockedPoint                                    --> maps.cpp
avoidance.cpp, formation.cpp, lanes.cpp, route.cpp, steering.cpp -- getForType  --> tuning.cpp
core.cpp          -- stop                                                       --> workers.cpp
grass_build.cpp   -- submitJob, waitForJobs                                     --> workers.cpp
formation.cpp     -- submitJob                                                  --> workers.cpp
Builds outside mod/ replace bridge.cpp, and also call selectMapClearance, getMapName,
isCircleClear, getClearanceM, submitJob, and waitForJobs.

Calls between the files:
bridge.cpp        -- selectMapClearance, getBlockedDiscTable, getMapName        --> maps.cpp
bridge.cpp        -- waitForJobs                                                --> workers.cpp

Variables shared between the files and with other folders:
sim:: world state (Units, Squads, UnitCount, SquadCount, TickSec, NowSec,
  ActiveAvoidMode), defined in bridge.cpp and declared in sim.h: used by bridge.cpp and by the
  coordination/, formation/, game/, and neural/ folders
switches:: on/off switches (switches.cpp), written by settings.cpp (mod/main), read by
  bridge.cpp, coordination/, formation/, neural/, and core.cpp (mod/main)

Includes between the files: bridge.cpp and formation.cpp include workers.h, which core.cpp
(mod/main) includes too. sim.h, which most pathfinding files include, includes
mod/game/gc_path_search.h and the public header pathfinding.h, which declares the names that
other mod areas use; switches.cpp includes only pathfinding.h. maps.cpp and the other files that
read grid cells include game/grid.h. Each file includes the header of each folder or file whose
functions it calls: maps.h, tuning.h, coordination/coordination.h, formation/formation.h,
game/mover_steps.h, and route/route.h. bridge.cpp includes maps.h, tuning.h,
coordination/coordination.h, formation/formation.h, and game/mover_steps.h, and maps.cpp includes
maps.h and coordination/coordination.h. The `pathfinding/<subfolder>` rows of
mod/dependencies.txt list the subfolders that each subfolder may include.
```

## bridge.cpp: links the game squads to the formation movement and moves their units

The diagram leaves out the `sim::` world state, which bridge.cpp defines and most of its functions use.

```
start -- allocateLanes (lanes.cpp)
stop: RouteSearches, SquadSlots -- cancelRouteSearch, isGroundEntity
  `-- storeBlockedDiscs -- getMapName, getBlockedDiscTable (maps.cpp), writeLog (mod.h)
installHoverTickHook: Orig -- hookHoverTick: Orig -- tickFormationMover
tickFormationMover: LastClockSec, LastTeleportLogSec, UnitEntities, SquadSlots
  |-- findUnitIndex, cancelTeleport
  |-- boardCarrierIfClose -- isWithinBoardingDistance, boardMember (gc_entities.cpp)
  |-- moveFormationMember -- steerMember (steering.cpp), stepAsideForMembers (avoidance.cpp)
  |     |-- readUnitState -- getUnitType: UnitTypeCache, UnitTypes
  |     `-- applyPendingVelocity, turnMover, applyFriction, integrateMover (gc_movement.h)
  `-- beginFrameIfNew(LastClockSec) -- beginFrame: NewRoutes, NewUnits, RouteSearches, SetUpStampBoxes, SquadSlots,
        |                                          ThreadedSetUpCount, ThreadedSetUps, UnitEntities
        |-- advanceAnchor (formation.cpp), coordinateSquads (coordination.cpp), avoidMovingAhead (moving_ahead.cpp)
        |-- avoidParkingAhead, updateSettled (reroute.cpp)
        |-- clearStampLeaks -- takeStampCounts, unstampParked (stamping.cpp)
        |-- finishFrameSetUps(ThreadedSetUps, ThreadedSetUpCount) -- waitForJobs (workers.cpp), finishThreadedSetUp (formation.cpp)
        |-- freeSquadSlot(SquadSlots, RouteSearches) -- cancelRouteSearch -- releaseSearch (gc_path_search.h)
        |-- layOutUnits(SquadSlots, UnitEntities, NewUnits) -- findUnitIndex
        |     |-- listLaidOutEntities -- isGroundEntity
        |     `-- startUnit -- readUnitState
        |-- readGameState(SquadSlots, RouteSearches, UnitEntities)
        |     |-- getSquadSide, readUnitState, rerouteAroundParked (reroute.cpp)
        |     |-- findTargetUnitIndex -- findUnitIndex
        |     |-- findChaseReason -- findBoardedCarrier, isWithinBoardingDistance
        |     `-- stopForming -- cancelRouteSearch
        |-- replanCarrierChases(SquadSlots, UnitEntities) -- findBoardedCarrier, isWithinBoardingDistance, startRouteSearch
        |-- startFormation(SquadSlots, RouteSearches, NewRoutes, ThreadedSetUps, SetUpStampBoxes, ThreadedSetUpCount, UnitEntities)
        |     |-- cancelPendingRouteSearch -- cancelRouteSearch
        |     |-- findGameMovementReason -- isAnyMemberChasing
        |     |-- readParkingPositions, findBoardedCarrier
        |     |-- layOutBoardingPositions -- layOutFormation (gc_movement.h)
        |     |-- setUpOrderRoute -- submitThreadedSmoothing (formation.cpp)
        |     |     |-- fillSquadRoute -- freeParkingPositions, shiftParkingPositions (stamping.cpp)
        |     |     `-- setUpSquadRoute -- fillSquadRoute, setUp (formation.cpp), stampParked, unstampParked (stamping.cpp)
        |     `-- startSteppedRouteSearch
        |           |-- cancelRouteSearch, getCornerGap (mover_steps.cpp), initSearch, startSearch (gc_path_search.h)
        |           |-- stampParkedForSearch, unstampParked (stamping.cpp)
        |           `-- stepRouteSearch -- startSearch, updateSearch (gc_path_search.h), stampParkedForSearch, unstampParked (stamping.cpp)
        |                 `-- finishRouteSearch -- cancelRouteSearch
        |                       `-- getSearchPath (gc_path_search.h), setUpOrderRoute, setUpSquadRoute
        `-- stepRouteSearch(SquadSlots, RouteSearches, NewRoutes, ThreadedSetUps, SetUpStampBoxes, ThreadedSetUpCount)
startRouteSearch: LastClockSec, NewRoutes, RouteSearches, SquadSlots -- layOutBoardingPositions, readParkingPositions
  |-- startSteppedRouteSearch(NewRoutes, RouteSearches, SquadSlots, ThreadedSetUps, SetUpStampBoxes, ThreadedSetUpCount)
  `-- noteRerouteAnchor (formation.cpp)
noteSquadUpdate: LastClockSec, LastSquadUpdateTicks, SquadSlots -- beginFrameIfNew(LastClockSec)
  `-- findOrAddSquadSlot -- findSquadSlot
noteRoute: LastClockSec, NewRoutes, RouteSearches, SquadSlots -- findOrAddSquadSlot, isRepeatedOrder
noteMoveOrder: SquadSlots -- findOrAddSquadSlot
noteSquadRefilled: SquadSlots -- findSquadSlot
noteSquadDestroyed: RouteSearches, SquadSlots -- findSquadSlot, freeSquadSlot
noteMapLoaded: LastClockSec, RouteSearches, SquadSlots, UnitTypeCache -- freeSquadSlot, selectMapClearance (maps.cpp)
  `-- restoreBlockedDiscs -- getBlockedDiscTable (maps.cpp), writeLog (mod.h)
isMissionRunning: LastSquadUpdateTicks
getGameSquad: SquadSlots
```

## maps.cpp: keeps the map clearance fields and the map discs blocked by dropships

```
selectMapClearance: BlockedDiscs, CachedMaps, ClearanceCache, MapName
  `-- getOrBuildMapClearance(MapName, CachedMaps, ClearanceCache)
        |-- hashGrid -- getActive (grid.cpp)
        `-- buildClassClearance -- getCell (grid.cpp)
              `-- runClearanceSweeps -- getLowestNeighbor
blockMapDisc: BlockedDiscs, ClearanceCache -- addBlockedDisc, isCellInDisc, getCell, setCell (grid.cpp)
  |-- findOtherDisc(BlockedDiscs) -- isCellInDisc
  `-- lowerMapClearance(ClearanceCache) -- runClearanceSweeps, hashGrid, getCell (grid.cpp)
unblockMapDisc: BlockedDiscs, ClearanceCache, RebuiltField -- isCellInDisc, findOtherDisc, setCell (grid.cpp)
  `-- raiseMapClearance(ClearanceCache, RebuiltField) -- runClearanceSweeps, hashGrid, getCell (grid.cpp)
getMapName: MapName
getBlockedDiscTable: BlockedDiscs
getClearanceM: ClearanceCache -- getStampDistanceCells (stamping.cpp), isOutside (grid.cpp)
isCircleClear -- getClearanceM, findClosestBlockedPoint
findClosestBlockedPoint -- getCell (grid.cpp)
isWayClear -- isLineClear
isLineClear -- castRay (gc_path_search.h)
```

## switches.cpp: holds the on/off switches of the mod features

```
No functions: the file defines the switch flags and their defaults.
```

## tuning.cpp: holds the tuning values of each faction

```
getForType
```

## workers.cpp: runs jobs on a pool of worker threads

```
submitJob: Jobs, PreviousCrashFilter, WorkerPool -- readX87Control, waitForJobs
  `-- startWorkers(WorkerPool) -- stop, handleConsoleEvent, handleCrash
        `-- runWorker: Jobs, WorkerPool -- runUnclaimedJobs -- runJob -- readX87Control
waitForJobs: Jobs, WorkerPool -- runUnclaimedJobs
stop: PreviousCrashFilter, WorkerPool -- handleConsoleEvent
handleConsoleEvent -- stop
handleCrash: PreviousCrashFilter -- stop
```

## sim.h: the shared pathfinding state and its helpers

```
getPairPoint
setPairPoint
getParkingOffset -- getPairPoint, vecSub, vecToFacingFrame (vector.h)
getCellCoordinate
getCellCenter
makeCellIndex
getCellX
getCellY
getClosestCellPoint -- clampFloat (fast_math.h)
isSquadBusy
getMemberPoint
isInfantryType
getDriveDirection -- vecMult (vector.h)
isFormationMode
getSquadMembers
isBoarding
canCrush -- isInfantryType
canSquadCrush -- canCrush
isSquadBoarding -- getSquadMembers, isBoarding
findClosestMember -- getSquadMembers, vecLenSquared, vecSub (vector.h)
areSquadsCoordinated -- isSquadBoarding
```
