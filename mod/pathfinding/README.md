# pathfinding

The pathfinding area moves the ground squads of a mission in formation. It plans smooth routes, gives each unit its own lane, steers the units around each other, coordinates the moving squads, and lays out the squads of a group order. The base game movement takes over for any unit that the area does not move.

## Folders and files

| Path | Content |
|---|---|
| `bridge.cpp` | the link to the game: it registers the game squads, copies their routes, and moves their units at each mover tick |
| `maps.cpp` | the map clearance fields, and the map discs blocked by called dropships |
| `tuning.cpp` | the tuning values of each faction |
| `switches.cpp` | the on/off switches of the movement features (`docs/SWITCHES.md`) |
| `workers.cpp` | the worker thread pool |
| `route/` | route following and route smoothing |
| `formation/` | formation following, lanes, steering, avoidance (ORCA), detours, and the matching of members to slots |
| `coordination/` | the predicted motion of the moving squads, and the re-routes and waits between them |
| `groups/` | the matching of squads to the target positions of a group order |
| `game/` | access to the game terrain grid, calls to the game path search, ray casts, and formation layout, and the base game mover steps |
| `neural/` | neural pathing: a small neural network drives the squad members (`--neuralpathing`, off by default) |

`sources.txt` lists the files that are shared with other programs; `mod/build.sh` reads it.

## Public headers

| Header | Content |
|---|---|
| `pathfinding.h` | what the other mod areas use: unit and squad limits, the switches, the blocked map discs, the unblocked map rectangles, and the functions that pass game events to the formation movement |
| `workers.h` | `workers::submitJob`, `workers::waitForJobs`, and `workers::stop` |
| `sim.h` | the shared state (units, squads) and helpers of the pathfinding code |
| `maps.h`, `tuning.h` | the clearance tests, and the tuning values and limits that several folders of this area use |
| `coordination/coordination.h`, `formation/formation.h`, `route/route.h`, `game/grid.h`, `game/mover_steps.h`, `groups/group_places.h`, `neural/neural.h`, `neural/distance_field.h` | the interfaces between the folders of this area |

## Allowed includes

`base`, `game` (`mod/dependencies.txt`). The `pathfinding/` rows of that file also list the subfolders that each subfolder may include. A file includes the header of each folder that it calls.

## Namespaces

| Namespace | Files |
|---|---|
| `bridge::` | `bridge.cpp` |
| `maps::` | `maps.cpp` |
| `switches::` | `switches.cpp` |
| `tuning::` | `tuning.cpp`, `tuning.h` |
| `workers::` | `workers.cpp` |
| `route::` | `route/` |
| `form::` | `formation/`, and the formation types and limits of `formation/formation.h` |
| `coord::` | `coordination/` |
| `groups::` | `groups/` |
| `grid::` | `game/grid.cpp` |
| `mover::` | `game/mover_steps.cpp` |
| `neural::` | `neural/` |
| `sim::` | the shared types, limits, and globals of `sim.h` and `pathfinding.h`, such as `sim::Squad_` and `sim::maxUnits` |

Only `V2` and the vector helpers of `base/vector.h` are in the global namespace.

## Set-up and teardown

| Set-up | Teardown |
|---|---|
| `bridge::start` at each core load | `bridge::stop` hands each squad back to the game movement before a core unload |
| `bridge::installHoverTickHook` | the loader removes the hook |
| `bridge::noteMapLoaded` at each map load clears every squad | |
| `maps::blockMapDisc` | `maps::unblockMapDisc`; `bridge::stop` stores the discs, and `bridge::noteMapLoaded` of the next core puts them back |
| the first `workers::submitJob` starts the worker threads | `workers::stop`, also at exit and on a crash |

## Threads

At the first job, `workers.cpp` starts one worker thread fewer than the number of logical processors. With the `--setupthreads` switch, the route set-ups of several squads run as jobs. Each job writes only its own set-up record, and the game thread reads the results after `workers::waitForJobs`.

## Owner

Zelkin1 (GitHub)
