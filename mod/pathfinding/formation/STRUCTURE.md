# Structure of pathfinding/formation/

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, and the names in parentheses after a call are the file variables that it passes. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
bridge.cpp                 -- setUp, submitThreadedSmoothing, finishThreadedSetUp,
                              noteRerouteAnchor, advanceAnchor                      --> formation.cpp
bridge.cpp                 -- stepAsideForMembers                                   --> avoidance.cpp
bridge.cpp                 -- steerMember                                           --> steering.cpp
neural_driving.cpp         -- computeTeacherLabel, steerToward                      --> steering.cpp
bridge.cpp                 -- allocateLanes                                         --> lanes.cpp
moving_ahead.cpp           -- isWideEnough                                          --> lanes.cpp
route.cpp                  -- getTuning                                             --> tuning.cpp
Builds outside mod/ make the calls of bridge.cpp, and also call getLaneCrossSection and getLanePoint.

Calls between the files:
steering.cpp      -- getSlotDistance, getTargetSlot, projectOntoRoute               --> formation.cpp
steering.cpp      -- computeOrcaVelocity                                            --> avoidance.cpp
steering.cpp      -- followDetour                                                   --> detour.cpp
formation.cpp     -- resetDetour                                                    --> detour.cpp
formation.cpp     -- findCheapestPermutation, findBottleneckPermutation             --> permutation_solver.cpp
formation.cpp     -- setUpLanes, doLanesFit, getLanePoint                           --> lanes.cpp
steering.cpp      -- getLanePoint                                                   --> lanes.cpp
detour.cpp        -- getLanePoint                                                   --> lanes.cpp
avoidance.cpp, formation.cpp, lanes.cpp, steering.cpp -- getTuning                  --> tuning.cpp

Variables shared between the files: none. Variables shared with other folders:
coord::StampBox (stamping.cpp, thread-local), read and written by formation.cpp
sim::Units, sim::UnitCount, sim::Squads, sim::TickSec, sim::PathPoints (sim.h), used by avoidance, detour,
  formation, lanes, and steering
switches:: on/off switches (switches.cpp), read by avoidance, formation, lanes, and steering
neural::ActiveTeacherMode (neural_driving.cpp), read by steering.cpp

Includes between the files: none. Every file includes the folder header formation.h, which also
declares the public functions of route/route.cpp, route/smoothing.cpp, and
coordination/coordination.cpp. formation.cpp includes
workers.h, and steering.cpp includes neural/neural.h.
```

## avoidance.cpp: keeps members apart with velocity obstacles (ORCA)

```
computeOrcaVelocity -- getTuning (tuning.cpp)
  |-- getSeparatedOffset, canReachWithin, getStopSec
  |-- makeOrcaLine -- getConeLegDirection, getCutoffCorrection
  |-- findPermittedVelocity -- findBestOnLine, getLineViolation
  `-- findLeastViolatingVelocity -- findPermittedVelocity, getLineViolation
stepAsideForMembers -- computeOrcaVelocity, isWayClear (maps.cpp), steerTo (mover_steps.cpp)
  `-- stepAside -- steerTo, accelerateTowardSpeed (mover_steps.cpp)
```

## detour.cpp: steers a stuck member around terrain along the path of a short path search

```
resetDetour
followDetour -- resetDetour, isWayClear (maps.cpp)
  |-- updateProgressCheck
  `-- findDetour -- getLanePoint (lanes.cpp), getExtendedPoint (route.cpp), isCircleClear (maps.cpp)
        `-- searchPath (mover_steps.cpp), getSearchPath, releaseSearch (gc_path_search.h)
```

## formation.cpp: sets up formations, assigns member slots, and moves the anchor

```
setUp
  |-- prepareFormationRoute -- getCornerGap (mover_steps.cpp)
  |     |-- measureMembers, measureMotion, decideReverse, prependRerouteTail
  |     |-- getReorderSpeed -- measureMotion
  |     `-- tryStartAt, moveStart, takeShorterCentered, shorten, addLeadInPoints (route.cpp)
  |-- smoothFormationRoute -- measureMembers, smooth (smoothing.cpp)
  `-- finishSetUp -- setUpLanes (lanes.cpp)
        |-- measureMembers, measureRouteDistances, applyReverse
        |-- matchParkingPositions -- findCheapestPermutation (permutation_solver.cpp)
        |-- assignSlots -- countSlotsAhead, getTuning (tuning.cpp), resetDetour (detour.cpp)
        |-- setStartOffsets
        |     `-- getSlot -- vecBlend, getSlotDistance, getLanePoint (lanes.cpp), isLineClear (maps.cpp)
        |           `-- getFormationDirection, getPoint (route.cpp)
        |-- startAnchorOnTail, projectMembersOntoTail -- projectOntoRoute
        `-- resetSquadMotion -- getReorderSpeed
noteRerouteAnchor -- getPoint (route.cpp)
  `-- storeRerouteTail -- getPoint (route.cpp)
        `-- isMemberCutOff -- isBandClear (route.cpp)
submitThreadedSmoothing: sb (stamping.cpp)
  |-- prepareFormationRoute, getTerrainGrid (gc_path_search.h), stampParked, unstampParked (stamping.cpp)
  `-- submitJob (workers.cpp) -- smoothInThread: sb (stamping.cpp)
        `-- smoothFormationRoute, useCopy (grid.cpp)
finishThreadedSetUp -- finishSetUp, stampParked, unstampParked (stamping.cpp)
advanceAnchor -- getAnchorToSlotDistance, getTuning (tuning.cpp)
  |-- measureLag -- getTargetSlot
  |-- waitForLaggards
  |-- updateColumnFormation -- doLanesFit (lanes.cpp)
  `-- swapSlots -- updateSwapTimer
        |-- swapSlotsByDistance -- findCheapestPermutation (permutation_solver.cpp), handOverSlots
        |     `-- measureSwapCoordinates -- getSlot
        |           `-- getRouteCoordinates -- projectOntoRoute, getFormationDirection, getExtendedPoint (route.cpp)
        `-- swapSlotsForReforming -- computeCatchUpCost, handOverSlots, measureSwapCoordinates,
                                     findBottleneckPermutation (permutation_solver.cpp)
getTargetSlot -- getSlot
getSlotDistance -- getAnchorToSlotDistance
projectOntoRoute
```

## lanes.cpp: lays out the member lanes along the route, narrowed where terrain closes in

```
allocateLanes: LaneCrossSections
setUpLanes: LaneCrossSections
  |-- getLaneSpacing, getSquadCrossSections, getFreeDistanceLimit, findOuterRanges, averageCrossSections
  |-- smoothLaneMaps
  |-- measureSlotSpread -- getTuning (tuning.cpp)
  |-- sampleRouteCrossSections -- getFormationDirection, measureFreeDistance (route.cpp)
  |-- limitRangeChanges -- narrowToNeighborRange
  |-- fitRawCrossSections -- getLaneSqueeze
  `-- unfoldCrossSectionPair -- getLaneStep
getLaneCrossSection: LaneCrossSections -- getLaneSpacing, getSquadCrossSections
doLanesFit -- getLaneCrossSection, getLaneSpacing
isWideEnough -- getFreeDistanceLimit, getLaneSqueeze, measureSlotSpread, measureFreeDistance (route.cpp)
getLanePoint -- getLaneCrossSection, getExtendedPoint, getFormationDirection (route.cpp)
```

## permutation_solver.cpp: assigns members to slots at the lowest total cost or the smallest largest cost

```
findCheapestPermutation -- solveAssignment -- findFreeSlot, shiftMembersAlongPath
findBottleneckPermutation -- solveAssignment
  `-- findBottleneckCost -- hasAssignmentWithin -- solveAssignment
```

## steering.cpp: drives each member toward its slot by hand-written rules or the neural driver

```
steerMember: teacher_mode (neural_driving.cpp) -- driveWithPathing, recordTeacherDecision (neural_driving.cpp),
             isPathingActive (neural_net.cpp)
  |-- advanceModState -- driveByHand
  `-- driveByHand -- followDetour (detour.cpp), getSlotDistance, getTargetSlot (formation.cpp), steerTo (mover_steps.cpp)
        |-- updateRouteProgress -- projectOntoRoute (formation.cpp)
        |-- isWaitingAhead
        |-- getPreferredVelocity -- getVelocityToward
        |-- applyEndSection -- isWayClear (maps.cpp)
        |-- getEndSpeed -- getTurnInSpeed
        |-- chooseDriveTarget -- getTuning (tuning.cpp), isWayClear (maps.cpp)
        |     |-- findRejoinTarget -- getExtendedPoint (route.cpp), getLanePoint (lanes.cpp), isWayClear (maps.cpp)
        |     |     `-- isRejoinPointUsable -- isCircleClear (maps.cpp)
        |     |-- findPursuitTarget -- getLanePoint (lanes.cpp), getTuning (tuning.cpp), isWayClear (maps.cpp)
        |     |-- findRejoinTargetWithoutLanes -- getLanePoint (lanes.cpp), isWayClear (maps.cpp)
        |     `-- getPursuitSpeed -- slowDownAhead
        |-- driveWithAvoidance -- steerToward, accelerateTowardSpeed (mover_steps.cpp)
        |     |-- applyAvoidance -- computeOrcaVelocity (avoidance.cpp), isWayClear (maps.cpp)
        |     `-- getTargetSpeed
        |           |-- isHeadingBlocked -- getTuning (tuning.cpp), isWayClear (maps.cpp)
        |           `-- limitSpeedForBend -- getLanePoint (lanes.cpp), getTuning (tuning.cpp)
        `-- steerBackward -- driveWithAvoidance, getEndSpeed, getVelocityToward, steerToward, updateRouteProgress
              |-- findBackwardTarget -- findPursuitTarget, findRejoinTarget, getLanePoint (lanes.cpp)
              `-- steerTo, accelerateTowardSpeed (mover_steps.cpp), isWayClear (maps.cpp)
computeTeacherLabel -- driveByHand
steerToward -- steerTo (mover_steps.cpp)
  `-- steerProportionally -- getTuning (tuning.cpp)
```

## tuning.cpp: holds the tuning values of each faction

```
getTuning
```

## formation.h: the formation types, limits, and spacing count

```
countSpacings
```
