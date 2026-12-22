# Structure of simulator/src/game/

In the diagrams, `--` is a call, and the names after a colon are the file variables that a function reads or writes. `tools/list_function_links.py` prints the same links from the code. Every function also uses the `sim::` world state and the `switches::` of mod/pathfinding/sim.h and ../simulator.h, which the diagrams leave out.

```
Calls from outside the folder:
sim.cpp      -- isChasing                                                      --> boarding.cpp
sim.cpp      -- load                                                           --> game_image.cpp
sim.cpp      -- tickMover                                                      --> movement.cpp
sim.cpp      -- update, planNeuralRoutes, finishThreadedSetUps                 --> squad.cpp
scenarios.cpp -- orderMove                                                     --> squad.cpp
The mod pathfinding code calls sim::startRouteSearch, which squad.cpp defines in place of bridge.cpp.

Calls between the files:
movement.cpp -- aimAtCarrier, boardIfClose, isChasing, rideInCarrier           --> boarding.cpp
movement.cpp -- applyFriction, integrate, turn                                 --> physics.cpp
squad.cpp    -- findChasedCarrier, hasCarrierLeft, replanCarrierChase          --> boarding.cpp
squad.cpp    -- setMove, stopAt                                                --> movement.cpp
boarding.cpp -- startRouteSearch                                               --> squad.cpp

Variables shared between the files and with other folders:
squad::route_search_count (squad.cpp), read by sim.cpp

Includes between the files: none; the files include ../simulator.h, which declares their public
functions, and the headers of mod/pathfinding. squad.cpp also includes ../path_search.h.
```

## boarding.cpp: moves infantry into carriers and lets the carriers chase them

```
findChasedCarrier
hasCarrierLeft
isChasing
boardIfClose -- boardSquadMates -- isChasing
aimAtCarrier
replanCarrierChase -- findChasedCarrier, hasCarrierLeft, startRouteSearch (squad.cpp)
rideInCarrier
```

## game_image.cpp: maps the code of gc.exe into the simulator

```
allocateGameMemory
freeGameMemory
getImageAddress
load: game_image_space -- allocateGameMemory, freeGameMemory, getImageAddress, writeJump
  `-- mapImage -- getImageAddress
```

## movement.cpp: moves the units the way the base game does, or with the formation steering

```
setMove -- findPath, popWaypoint, updateWaypointState
stopAt
tickMover -- cancelTeleport, aimAtCarrier, boardIfClose, isChasing, rideInCarrier (boarding.cpp)
  |-- updateMover -- isInSight, lookAhead, popWaypoint, updateWaypointState
  |     |-- isInSight -- castRay (gc_path_search.h)
  |     |-- lookAhead -- isInSight, popWaypoint, updateWaypointState
  |     `-- repathIfHidden -- isInSight, popWaypoint
  |           `-- findPath -- searchPath (mover_steps.cpp)
  |-- steerUnit -- steerMember (steering.cpp), stepAsideForMembers (avoidance.cpp),
  |     |          isHandMadePlanningActive (neural_driving.cpp), steerTo (mover_steps.cpp)
  |     |-- steer -- endReorient, accelerate, steerTo (mover_steps.cpp), getDriveDirection (sim.h)
  |     |     |-- computeGameThrottle -- computeArrivalFactor
  |     |     `-- computeGameSteering -- steerTo (mover_steps.cpp)
  |     `-- avoidUnits -- areGameFriends, endWait, getLookDistance, makeAvoidanceTurn
  |           |-- queryCorridor
  |           |-- turnAtLastWaypoint -- areGameFriends, queryCorridor
  |           |-- findBlocker -- areGameFriends
  |           `-- switchBlocker -- endWait
  `-- turn, applyFriction, integrate (physics.cpp)
```

## physics.cpp: turns, slows, and moves the units, and pushes them out of each other and the terrain

```
turn
applyFriction
integrate -- applyPhysics -- findOverlappingUnit, getCellAt (grid.cpp)
  |-- tryMoveWithoutSlide -- getSlideCoordinate, castRay, readLastRaySide (gc_path_search.h)
  |-- pushOut -- findOverlappingUnit
  `-- rescueFromSlope -- getCellAt (grid.cpp)
```

## squad.cpp: plans the squad routes and sets up the formation moves

```
update: is_unstamped_search, sb, set_up_stamp_boxes, set_ups -- updateArrival, stopAt (movement.cpp)
  |-- advanceAnchor (formation.cpp), avoidMovingAhead (moving_ahead.cpp)
  |-- avoidParkingAhead, rerouteAroundParked, updateSettled (reroute.cpp)
  |-- findChasedCarrier, hasCarrierLeft, replanCarrierChase (boarding.cpp)
  |-- isPlanningActive, isHandMadePlanningActive (neural_driving.cpp)
  |-- finishThreadedSetUps
  `-- stepRouteSearch -- getCornerGap (mover_steps.cpp), startSearch, updateSearch (gc_path_search.h)
        |   `-- stampParkedForSearch, unstampParked (stamping.cpp)
        |-- setUpMove -- getLastReach, getParkingIndex, setMove (movement.cpp), setUp (formation.cpp)
        |     |-- storeFoundRoute -- getSearchPath, initSearch, releaseSearch (gc_path_search.h)
        |     |-- layOutParkingPositions -- layOutFormation (gc_movement.h), freeParkingPositions,
        |     |                             shiftParkingPositions, stampParked, unstampParked (stamping.cpp)
        |     |-- failMove -- initSearch, releaseSearch (gc_path_search.h)
        |     `-- startSquadMove -- countPathCrossings, setSpreadReference, computeSquadField (distance_field.cpp)
        |                           isPathingActive (neural_net.cpp), isPlanningActive (neural_driving.cpp)
        |-- beginThreadedSetUp -- failMove, layOutParkingPositions, storeFoundRoute,
        |                         submitThreadedSmoothing (formation.cpp)
        `-- startNeuralMove -- failMove, storeFoundRoute, computeSquadField (distance_field.cpp)
              `-- startNeuralMoveOnPath -- failMove, layOutParkingPositions, startSquadMove
                    `-- assignNeuralParking -- getLastReach, getParkingIndex
finishThreadedSetUps: sb, set_ups -- startSquadMove, finishThreadedSetUp (formation.cpp), waitForJobs (workers.cpp)
startRouteSearch: is_unstamped_search, route_plans, route_search_count -- isPlanningActive (neural_driving.cpp)
  `-- getCornerGap (mover_steps.cpp), startSearch (gc_path_search.h), stampParkedForSearch, unstampParked (stamping.cpp),
      noteRerouteAnchor (formation.cpp)
orderMove -- startRouteSearch
planNeuralRoutes: route_plans, sb -- cacheAddedCosts (distance_field.cpp), isPlanningActive (neural_driving.cpp),
  |                                  submitJob, waitForJobs (workers.cpp)
  |-- planRoute: pb, plan_searches -- computeSquadField (distance_field.cpp), getTerrainGrid (gc_path_search.h), useCopy (grid.cpp),
  |                                   getCornerGap (mover_steps.cpp), stampParkedForSearch, unstampParked (stamping.cpp),
  |                                   getSearchPoints, startSearch, updateSearch (path_search.cpp)
  `-- finishRoutePlan -- failMove, startNeuralMoveOnPath
```
