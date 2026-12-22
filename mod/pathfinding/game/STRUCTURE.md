# Structure of pathfinding/game/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, and a file name in parentheses after a function or a variable names the file that defines it. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
maps.cpp          -- getActive, getCell, setCell, isOutside                     --> grid.cpp
route.cpp         -- getCellAt, getCellAndCoordinatesAt                         --> grid.cpp
stamping.cpp      -- getCell, setCell                                           --> grid.cpp
distance_field.cpp -- getCell, isOutside                                        --> grid.cpp
formation.cpp     -- useCopy                                                    --> grid.cpp
path_search.cpp (simulator) -- getActive                                                  --> grid.cpp
bridge.cpp, formation.cpp, trial_routes.cpp -- getCornerGap                     --> mover_steps.cpp
detour.cpp, trial_routes.cpp -- searchPath                                      --> mover_steps.cpp
route.cpp         -- searchForwardThenBackward                                  --> mover_steps.cpp
avoidance.cpp, steering.cpp, neural_driving.cpp -- steerTo, accelerateTowardSpeed --> mover_steps.cpp
Builds outside mod/ also call the functions of grid.cpp, and getCornerGap, searchPath,
searchForwardThenBackward, steerTo, and accelerate.

Calls between the files: none.

Variables shared between the files: none. Variables shared with other folders:
sim::Squads, sim::TickSec (bridge.cpp, declared in sim.h), read by mover_steps.cpp

Includes between the files: none. grid.cpp includes the folder header grid.h and
mod/game/gc_path_search.h. mover_steps.cpp includes the folder header mover_steps.h,
which declares the `mover::` steps, and coordination/coordination.h.
```

## grid.cpp: reads and writes the cells of the game terrain grid or of a thread's grid copy

```
isOutside
setCell -- isOutside, getCellShift
  `-- getCellByte
        `-- getCellGrid: ThreadGrid -- getTerrainGrid (gc_path_search.h)
getCell -- isOutside
  `-- readCellValue -- getCellByte, getCellShift
useCopy: ThreadGrid
getActive -- getCellGrid
getCellAt -- getCellAndCoordinatesAt
getCellAndCoordinatesAt -- readCellValue, readCellsPerMeter (gc_path_search.h)
```

## mover_steps.cpp: path search, steering, and acceleration steps of a unit's movement

```
getCornerGap
searchForwardThenBackward -- initSearch, startSearch, updateSearch, getSearchPath, releaseSearch (gc_path_search.h)
searchPath -- getCornerGap, searchForwardThenBackward
  `-- stampParkedForSearch, unstampParked (stamping.cpp)
steerTo
accelerate
accelerateTowardSpeed -- accelerate, getDriveDirection (sim.h)
```
