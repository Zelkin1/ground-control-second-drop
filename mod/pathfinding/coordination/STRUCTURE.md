# Structure of pathfinding/coordination/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, and the names in parentheses after a call are the file variables that it passes. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
bridge.cpp        -- coordinateSquads                                           --> coordination.cpp
bridge.cpp        -- avoidMovingAhead                                           --> moving_ahead.cpp
bridge.cpp        -- rerouteAroundParked, avoidParkingAhead, updateSettled      --> reroute.cpp
bridge.cpp        -- stampParked, unstampParked, stampParkedForSearch,
                     freeParkingPositions, shiftParkingPositions,
                     takeStampCounts                                            --> stamping.cpp
formation.cpp     -- stampParked, unstampParked                                 --> stamping.cpp
mover_steps.cpp   -- stampParkedForSearch, unstampParked                        --> stamping.cpp
maps.cpp          -- getStampDistanceCells                                      --> stamping.cpp
Builds outside mod/ make the calls of bridge.cpp, except takeStampCounts.

Calls between the files:
moving_ahead.cpp  -- predictSquadMotion, predictMotionWithoutMargin, predictRouteMotion,
                     predictWait, predictCapsule, findMeetWindow, getMotionRoute,
                     getFrontDirection, getPolylinePoint, getPolylineDirection,
                     getTravelAfter                                             --> motion_prediction.cpp
trial_routes.cpp  -- predictSquadMotion, predictRouteMotion, predictWait, doMotionsMeet,
                     getMotionRoute, getPolylinePoint, getTravelAfter           --> motion_prediction.cpp
moving_ahead.cpp  -- beginTrial, endRejectedTrial, runTrialSearches,
                     addCorridorStamps, addSideStamps, addPassStamps            --> trial_routes.cpp
moving_ahead.cpp  -- stampParked, unstampParked                                 --> stamping.cpp
motion_prediction.cpp, reroute.cpp -- measureShape                              --> coordination.cpp

Variables shared between the files: none. Variables shared with other folders:
coord::StampBox (stamping.cpp, thread-local), read and written by formation.cpp

Includes between the files: moving_ahead.cpp includes motion_prediction.h and trial_routes.h,
and trial_routes.h includes motion_prediction.h. Every file but trial_routes.cpp includes the
folder header coordination.h. moving_ahead.cpp also includes formation/formation.h, reroute.cpp
includes route/route.h, and trial_routes.cpp includes route/route.h and game/mover_steps.h.
```

## coordination.cpp: caps the squad speeds so that the moving squads keep apart

```
coordinateSquads
measureShape
```

## motion_prediction.cpp: predicts where the moving squads will be, and when two of them meet

```
predictSquadMotion -- measureShape (coordination.cpp)
predictMotionWithoutMargin -- predictSquadMotion
predictRouteMotion -- predictMotionWithoutMargin
predictWait -- doCapsulesMeet, doesCapsuleMeetParking, predictCapsule
  |-- getFormationCapsule -- getMotionRoute, getPolylinePoint
  `-- describeMeeting -- getFrontDirection, getMotionRoute, getPolylinePoint, getTravelAfter
doMotionsMeet -- findMeetWindow -- doCapsulesMeet, predictCapsule
predictCapsule -- getFormationCapsule, getTravelAfter
getFrontDirection -- getMotionRoute, getPolylineDirection
getPolylineDirection -- getPolylinePoint
getPolylinePoint
getMotionRoute
getTravelAfter
```

## moving_ahead.cpp: lets a moving squad pass, yield to, or route around another one

```
avoidMovingAhead -- isGivingWayTo, isSideBySideStart
  |-- predictSquadMotion, predictMotionWithoutMargin, predictWait (motion_prediction.cpp)
  |-- isSquadBehind -- getFrontDirection, getMotionRoute, getPolylinePoint (motion_prediction.cpp)
  |-- rerouteAroundParking -- startRouteSearch (bridge.cpp)
  |-- shouldYieldTo -- predictMotionWithoutMargin, predictSquadMotion, predictWait (motion_prediction.cpp)
  |-- tryPass -- findMeetWindow, getTravelAfter (motion_prediction.cpp), startRouteSearch (bridge.cpp)
  |     |-- beginTrial, addPassStamps, runTrialSearches, endRejectedTrial (trial_routes.cpp)
  |     |-- doesPassKeepLanes -- getPolylineDirection, getPolylinePoint (motion_prediction.cpp), isWideEnough (lanes.cpp)
  |     |     `-- stampParked, unstampParked (stamping.cpp)
  |     `-- measurePassSec -- getFrontDirection, getTravelAfter, predictCapsule, predictRouteMotion (motion_prediction.cpp)
  |           `-- isCapsuleBeside -- measureAlongExtent
  |-- tryPairRoutes -- getPassShift, predictMotionWithoutMargin, predictSquadMotion, predictWait (motion_prediction.cpp)
  |     |-- beginTrial, addSideStamps, runTrialSearches, endRejectedTrial (trial_routes.cpp)
  |     `-- startRouteSearch (bridge.cpp)
  `-- tryRouteAround -- getPassShift, predictSquadMotion (motion_prediction.cpp), startRouteSearch (bridge.cpp)
        `-- beginTrial, addCorridorStamps, addSideStamps, runTrialSearches, endRejectedTrial (trial_routes.cpp)
```

## reroute.cpp: re-routes squads whose route runs through parked squads

```
rerouteAroundParked -- startRouteSearch (bridge.cpp)
  `-- doesRouteGoPastSquad -- measureShape (coordination.cpp)
        `-- findGoPastDistance -- getFinalDepth, doesFinalFormationMeet, getPoint (route.cpp)
avoidParkingAhead -- findGoPastDistance, measureShape (coordination.cpp), startRouteSearch (bridge.cpp)
  `-- findParkingPointDistance -- getPoint (route.cpp)
updateSettled -- rerouteAroundParked, isCirclingTightly
```

## stamping.cpp: marks parked units as blocked cells on the grid, and moves parking positions off parked squads

```
stampParked: StampBox, UndoLog, UndoEntries
  `-- stampPathObstacles(UndoEntries, UndoLog, StampBox) -- getCellIndex
        |-- stampReroutingObstacles
        |     |-- stampDisc -- stampCell -- getCell, setCell (grid.cpp), growStampBox
        |     `-- stampSquadDisc -- stampParkedDisc -- stampDisc
        `-- stampParkedUnits -- isBoardedCarrier, stampParkedDisc
stampParkedForSearch: StampBox, UndoLog, UndoEntries -- stampPathObstacles(UndoEntries, UndoLog, StampBox)
unstampParked: StampBox, UndoLog, UndoEntries -- setCell (grid.cpp)
takeStampCounts: UndoLog
getStampDistanceCells: StampBox
freeParkingPositions -- findParkedOverlap -- isBoardedCarrier
  `-- findFreeParkingSpot -- getRingOffset
        `-- isFreeParkingSpot -- findParkedOverlap, isCircleClear (maps.cpp)
shiftParkingPositions -- getRingOffset, moveFormationEnd
  |-- findParkedAreas -- findParkedArea
  |-- isFormationSpotFree -- isCircleClear (maps.cpp)
  |     `-- findOverlappedArea -- getClosestHullPoint
  `-- findOverlapAwayDirection -- findOverlappedArea, getAreaCenter
```

## trial_routes.cpp: tries candidate routes on a stamped grid before a squad takes one

```
beginTrial
endRejectedTrial
addCorridorStamps -- addStamps -- getPoint (route.cpp)
  `-- getCorridorRange -- getTravelAfter (motion_prediction.cpp)
addSideStamps -- getCornerGap (mover_steps.cpp)
  `-- addSideStampRow -- addStamps, getCorridorRange
addPassStamps -- addSideStampRow, getCornerGap (mover_steps.cpp)
runTrialSearches: TrialRoutes
  |-- checkSingleRoute(TrialRoutes) -- predictRouteMotion (motion_prediction.cpp)
  |     |-- searchTrialRoute -- searchPath (mover_steps.cpp)
  |     |-- isRouteCloseOnSide -- measurePolylineOffset, getMotionRoute, getPolylinePoint (motion_prediction.cpp)
  |     `-- findSquadToAvoid -- addCorridorStamps, doMotionsMeet, predictSquadMotion, predictWait (motion_prediction.cpp)
  |           `-- canEitherWait -- predictWait (motion_prediction.cpp)
  `-- checkPairRoutes(TrialRoutes) -- findSquadToAvoid, isRouteCloseOnSide, searchTrialRoute
        `-- doMotionsMeet, predictRouteMotion (motion_prediction.cpp)
```
