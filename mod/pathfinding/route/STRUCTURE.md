# Structure of pathfinding/route/

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, and the names in parentheses after a call are the file variables that it passes. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
formation.cpp     -- getPoint, getExtendedPoint, getFormationDirection, isBandClear,
                     tryStartAt, moveStart, shorten, takeShorterCentered,
                     addLeadInPoints                                        --> route.cpp
formation.cpp     -- smooth                                                 --> smoothing.cpp
lanes.cpp         -- getExtendedPoint, getFormationDirection,
                     measureFreeDistance                                    --> route.cpp
detour.cpp        -- getExtendedPoint                                       --> route.cpp
steering.cpp      -- getExtendedPoint                                       --> route.cpp
reroute.cpp       -- getPoint                                               --> route.cpp
trial_routes.cpp  -- getPoint                                               --> route.cpp
neural_inputs.cpp -- measureFreeDistance                                    --> route.cpp

Calls between the files:
smoothing.cpp     -- measureFreeDistance                                    --> route.cpp

Variables shared between the files: none.

Includes between the files: none. route.cpp and smoothing.cpp declare their public functions in
formation/formation.h, and path_search.cpp in its own header, path_search.h.
```

path_search.cpp is not in mod/pathfinding/sources.txt: no mod code calls it. Builds outside mod/ compile it and call `route::startSearch`, `route::updateSearch`, and `route::getSearchPoints`.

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

## route.cpp: computes the route geometry for formations and fits the route to the squad

```
getPoint
getExtendedPoint -- getPoint
getFormationDirection -- getPoint
measureFreeDistance -- getCellAndCoordinatesAt (grid.cpp), getClearanceM (maps.cpp), getInverse, limitToCellAxis
isBandClear -- isLineClear (maps.cpp)
shorten -- isBandClear
  `-- cutCorners -- isBandClear, getTuning (tuning.cpp)
tryStartAt -- canStartRouteAt -- getCellAt (grid.cpp), isLineClear (maps.cpp)
moveStart -- tryStartAt, getParkingOffset (sim.h)
addLeadInPoints -- isBandClear
  `-- findLeadInPoints -- wrapAngle
takeShorterCentered -- moveStart, shorten, getPairPoint (sim.h), measureTotalLength (segment.h)
  `-- searchForwardThenBackward (mover_steps.cpp)
```

## smoothing.cpp: bends the route into a B-spline curve that keeps clear of terrain

```
smooth: SmoothingBuffers
  |-- resetSmoothingBuffers(SmoothingBuffers), putControlPoints
  |-- measureTotalLength (segment.h), countSpacings (formation.h)
  |-- displaceCurve(SmoothingBuffers)
  |     `-- runDisplacementPass
  |           |-- evaluateBspline
  |           |-- findPositionClearance -- findClearanceEntry -- hashClearanceKey
  |           |     |-- growClearanceMemo -- findClearanceEntry
  |           |     `-- testPositionClearance -- isCircleClear (maps.cpp)
  |           |           `-- findTargetClearance -- measureFreeDistance (route.cpp)
  |           |-- findAwayDirection -- findClosestBlockedPoint (maps.cpp)
  |           `-- displaceControlPoints -- getCachedCosine
  |-- widenCurve(SmoothingBuffers) -- runDisplacementPass, measureBendExcess, measureTotalLength (segment.h)
  |     |-- countCrampedPositions -- findPositionClearance
  |     |-- widenBends, tightenBends -- measurePolygonCurvature
  |     `-- isBetterCurve
  `-- isHairpinCurve -- measureTotalLength (segment.h)
```
