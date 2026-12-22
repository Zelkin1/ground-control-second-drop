# Structure of simulator/src/

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, and the names in parentheses after a call are the file variables that it passes. A file name in parentheses applies to all the names before it, back to the previous file name or `--`. `tools/list_function_links.py` prints the same links from the code. The subfolder game/ holds the copy of the game unit and squad mechanics, which sim.cpp calls each tick. It has a map of its own, game/STRUCTURE.md.

```
Calls from outside the folder: squad.cpp (game/) calls path_search.cpp. sim.cpp holds `main`.

Calls between the files:
sim.cpp              -- setUp, updateSpeedEffects, giveDueOrders, hasPendingOrder --> scenarios.cpp
sim.cpp              -- beginTraceRun, writeTraceFrame, reportSquads, measure,
                        printResultHeader                                       --> metrics.cpp
sim.cpp              -- beginRun, recordTick, endRun                            --> rollout.cpp
sim.cpp              -- listTestRoutes                                          --> route_finder.cpp
sim.cpp              -- checkPath                                               --> search_check.cpp
scenarios.cpp        -- setUpOrders                                             --> training_orders.cpp
training_orders.cpp  -- clear, addSquad, isFreeSpot, setOrder, setSecondOrder   --> scenarios.cpp
training_orders.cpp  -- searchTestRoute                                         --> route_finder.cpp
search_check.cpp     -- drawMapPoint                                            --> route_finder.cpp
search_check.cpp, squad.cpp (game/) -- startSearch, updateSearch, getSearchPoints --> path_search.cpp
scenarios.cpp, training_orders.cpp -- getFactionType                            --> units.cpp
route_finder.cpp, scenarios.cpp, search_check.cpp, training_orders.cpp -- loadMap       --> sim.cpp

Variables shared between the files:
sim:: world state of the run (Units, Squads, UnitCount, SquadCount, TickSec, NowSec, ActiveAvoidMode),
  defined in sim.cpp and declared in mod/pathfinding/sim.h: used by every file but units.cpp and
  path_search.cpp, by game/, and by the pathfinding code
sim::PathPoints (sim.cpp), the points of the most recent game path search, declared in simulator.h:
  used by route_finder.cpp, search_check.cpp, training_orders.cpp, and game/
neural:: settings (FramesPerDecision, IsSamplingOn, ActiveTeacherMode, RandomState, FrameCount)
  (neural_driving.cpp), written by sim.cpp; neural:: decision records (UnitsDecisionInputs,
  UnitsDecisionOutputs, UnitsDecisionLabels, UnitsDecisionCount), read by rollout.cpp, which also rebuilds
  UnitsDecisionInputs at the end of a run
switches:: on/off switches, written by sim.cpp through its switch table, read by scenarios.cpp,
  metrics.cpp, rollout.cpp, and game/: those of the mod (switches.cpp), and those of the simulator
  alone, defined in sim.cpp and declared in simulator.h
squad::route_search_count (squad.cpp), read by sim.cpp
scen:: first orders (order_facings, has_order, order_sec) (scenarios.cpp), written by scenarios.cpp
  and training_orders.cpp, has_order also read by metrics.cpp

Includes between the files: search_check.cpp and game/squad.cpp include path_search.h. Every file but
path_search.cpp includes the folder header simulator.h.
```

## metrics.cpp: measures the squads, writes the replay trace, and prints the result rows

```
measure -- measureContacts, measureSpread
  `-- measureUnit -- isCircleClear (maps.cpp), measureTurnOnSpot
writeTraceFrame: sb -- extendSeenArea, getTraceBits
beginTraceRun: sb -- getMapName (maps.cpp)
printResultHeader
reportSquads
  |-- reportSquad -- writeTraceResult
  |     |-- makeResultRow -- addUpMembers, getStateText
  |     |-- printResultRow
  |     `-- writeTraceSquadShape -- writeTraceLane -- getLaneCrossSection, getLanePoint (lanes.cpp)
  `-- writeTraceGrid: sb -- getCell (grid.cpp), extendSeenArea
```

## path_search.cpp: a copy of the game path search that matches it step by step

```
startSearch -- addNode -- insertOpen
updateSearch -- getActive (grid.cpp), addNode, closeNode, getDistanceSquared
  `-- expandNode
        |-- addChildNode -- addNode, getDistanceSquared
        |-- castSearchRay -- getFixedCell, readCell, setRayDirection, stepRay, makeCellIndex (sim.h)
        |-- getDistanceSquared
        `-- findFreeCorner -- makeCellIndex (sim.h)
              |-- getPointCell -- getFixedCell, readCell
              `-- traceObstacle -- getCellX, getCellY (sim.h)
                    |-- readTraceCell -- readCell
                    `-- makeTraceCorner -- makeCorner
getSearchPoints
```

## rollout.cpp: writes the rollout files for the neural pathing training (`--rollout`)

```
beginRun: run_index, unit_rollouts
recordTick: run_index, unit_marks, unit_rollouts -- writeRecord
  |-- measureWayLeft -- findSquadField, getRemainingM (distance_field.cpp)
  |-- isDriven -- isPathingActive (neural_net.cpp)
  |-- measureTickReward -- findSlotNearCenter, getMemberCenter (neural_inputs.cpp)
  `-- closeTrajectory -- getParkedReach, writeRecord
endRun: run_index, unit_rollouts -- buildInputs (neural_inputs.cpp), closeTrajectory
```

## route_finder.cpp: lists random test routes on a map (`--find`)

```
listTestRoutes -- loadMap (sim.cpp)
  |-- computeClearance -- getCell (grid.cpp)
  |     `-- relaxDistances -- isOutside (grid.cpp)
  |-- drawRouteEnds -- drawMapPoint
  |     `-- getClearance -- isOutside (grid.cpp)
  |-- measureRoute -- getHalfWidth -- getClearance
  `-- searchTestRoute
searchTestRoute -- searchForwardThenBackward (mover_steps.cpp)
drawMapPoint
```

## scenarios.cpp: places the squads of each test scenario and defines their orders

```
setUp: jitter_state -- loadMap (sim.cpp), setUpOrders (training_orders.cpp), clear
  |-- setUpPlateauHeadOn, setUpHeadOnValleys, setUpRidge, setUpCorridor, setUpOvertake, setUpHeavies,
  |   setUpWinding, setUpSingleUnits, setUpReverse, setUpCloseQuarters, setUpInfantryOrders
  |     |-- addDefaultSquad -- getFactionType (units.cpp), addSquad
  |     |     `-- getDefaultMemberCount
  |     |-- getDirectionBetween, setOrder, setSecondOrder
  |     `-- addTimedOrder: timed_orders, timed_order_count
  |-- setUpSixSquads: order_facings -- addDefaultSquad, setOrder
  |-- setUpStress: order_sec -- addDefaultSquad, addTimedOrder, getStressPlace, setOrder
  |-- setUpBoarding: order_sec -- addDefaultSquad, setBoarding, setOrder
  `-- setUpGroupMove, setUpMixedGroup -- addDefaultSquad, getDirectionBetween, setOrder
        |-- layOutGroup -- getDefaultMemberCount, getGroupSquadWidth
        |     `-- getFactionType (units.cpp), layOutFormation (gc_movement.h)
        `-- matchPlaces (group_places.cpp), from setUpMixedGroup
addSquad: jitter_state -- initSearch (gc_path_search.h), layOutFormation (gc_movement.h), isFreeSpot
  |-- addUnit
  `-- jitterSquad(jitter_state) -- castRay (gc_path_search.h), layOutFormation (gc_movement.h), isFreeSpot, measureSquadSpan
isFreeSpot -- getCellAt (grid.cpp)
setOrder: has_order, order_destinations
setSecondOrder: has_second_order, second_order_destinations, second_order_sec
clear: has_order, has_second_order, order_facings, order_sec, timed_order_count
updateSpeedEffects -- isSquadBoosted
giveDueOrders
  |-- giveOrders: has_order, order_sec -- giveOrder: order_destinations, order_facings -- orderMove (squad.cpp)
  |-- giveLateOrders: has_order, order_sec -- giveOrder
  |-- giveSecondOrders: has_second_order, second_order_destinations, second_order_sec -- orderMove (squad.cpp)
  `-- giveTimedOrders: timed_orders, timed_order_count -- orderMove (squad.cpp)
hasPendingOrder: has_order, has_second_order, order_sec, timed_orders, timed_order_count
```

## search_check.cpp: compares the game path search with its copy (`--searchcheck`)

```
checkPath: cc -- loadMap (sim.cpp)
  |-- drawSearch -- drawFreePoint -- drawMapPoint (route_finder.cpp), getCellAt (grid.cpp)
  `-- runCheckSearch(cc) -- readGameExpansions
        |-- initSearch, startSearch, updateSearch, releaseSearch (gc_path_search.h)
        |-- startSearch, updateSearch (path_search.cpp)
        `-- arePathsEqual -- getSearchPath (gc_path_search.h), getSearchPoints (path_search.cpp)
```

## sim.cpp: parses the command line and runs the chosen scenarios tick by tick

```
main -- load (game_image.cpp), allocateLanes (lanes.cpp), listTestRoutes (route_finder.cpp), checkPath (search_check.cpp)
  |-- parseCommandLine: p_MapDir -- findOnOffSwitch
  |     |-- readSwitchValue, readWholeArgument, readNumberArgument, parseMapTool, selectScenario
  |     |-- parseVariant: TickSec -- findNamedValue, readNumberArgument, readWholeArgument
  |     |-- parseNeuralOption -- loadWeights (neural_net.cpp), readSwitchValue, readWholeArgument
  |     `-- selectAvoidMode -- findNamedValue
  `-- runChosenScenarios: ActiveAvoidMode, TickSec -- printResultHeader (metrics.cpp)
        `-- runScenario -- setUp (scenarios.cpp), beginRun, endRun (rollout.cpp)
              |-- beginTraceRun, reportSquads (metrics.cpp)
              |-- cacheAddedCosts (distance_field.cpp), resetPathing (neural_driving.cpp), isPathingActive (neural_net.cpp)
              |-- printTickTimes: ActiveAvoidMode
              `-- runTicks: NowSec, Squads, SquadCount, TickSec, Units, UnitCount -- addTickTime
                    |-- measure, writeTraceFrame (metrics.cpp), recordTick (rollout.cpp)
                    |-- hasPendingOrder (scenarios.cpp), isSquadBusy (sim.h), isChasing (boarding.cpp)
                    `-- runTick: FrameCount (neural_driving.cpp), Squads, SquadCount, UnitCount -- updateSpeedEffects, giveDueOrders (scenarios.cpp)
                          |-- coordinateSquads (coordination.cpp), isHandMadePlanningActive (neural_driving.cpp)
                          `-- update, planNeuralRoutes, finishThreadedSetUps (squad.cpp), tickMover (movement.cpp)
loadMap: p_MapDir -- loadSlp, selectMapClearance (maps.cpp)
```

## training_orders.cpp: sets up random runs for the neural pathing training (`--training`)

```
setUpOrders -- clear (scenarios.cpp), hasOrderedSquad
  `-- drawTrainingRun -- loadMap (sim.cpp), forgetDistanceFields (distance_field.cpp), drawShareIndex
        |-- findMeetingPoint -- getPointClearance -- getClearanceM (maps.cpp)
        |-- setUpCrossingRun -- drawSquadShape -- getFactionType (units.cpp), drawShareIndex
        |     |-- addParkedSquad -- addSquad (scenarios.cpp), drawDirection
        |     |     `-- canPlaceSquad -- isFreeSpot (scenarios.cpp), layOutFormation (gc_movement.h)
        |     `-- addCrossingSquad -- setSecondOrder (scenarios.cpp)
        |           `-- tryOrderedSquad -- addSquad, setOrder (scenarios.cpp), canPlaceSquad, getPointClearance
        |                 |-- searchTestRoute (route_finder.cpp)
        |                 `-- isParkingReachable -- computeSquadField, findSquadField, getRemainingM (distance_field.cpp)
        |-- setUpLongRun -- searchTestRoute (route_finder.cpp), drawDirection, drawSquadShape, tryOrderedSquad
        `-- setUpRowRun -- drawDirection, drawSquadShape, tryOrderedSquad
```

## units.cpp: defines the unit types of the three factions

```
getFactionType
```

## simulator.h: the declarations shared by the simulator files

```
isInsideMap
```
