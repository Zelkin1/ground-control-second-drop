# pathfinding

The pathfinding area moves the ground squads of a mission in formation. It plans smooth routes, gives each unit its own lane, steers the units around each other, coordinates the moving squads, and lays out the squads of a group order. The base game movement takes over for any unit that the area does not move.

## Folders and files

| Path | Content |
|---|---|
| `bridge.c` | the link to the game: it registers the game squads, copies their routes, and moves their units at each mover tick |
| `maps.c` | the map clearance fields, and the map discs blocked by called dropships |
| `switches.c` | the on/off switches of the movement features (`docs/SWITCHES.md`) |
| `workers.c` | the worker thread pool and the clock |
| `route/` | path search, route following, and route smoothing |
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
| `workers.h` | `workers_submit_job`, `workers_wait_for_jobs`, the clock, and the processor count |
| `sim.h` | the shared state (units, squads, map) and helpers of the pathfinding code |
| `formation/formation.h`, `route/path_search.h`, `game/game.h`, `groups/group_places.h`, `neural/neural.h`, `neural/distance_field.h` | the interfaces between the folders of this area |

## Allowed includes

`base`, `game` (`mod/dependencies.txt`).

## Name prefixes

| Prefix | Files |
|---|---|
| `bridge_` | `bridge.c` |
| `maps_` | `maps.c` |
| `switches_` | `switches.c` |
| `workers_` | `workers.c` |
| `route_` | `route/` |
| `formation_` | `formation/` |
| `coordination_` | `coordination/` |
| `groups_` | `groups/` |
| `gc_` | `game/game.c` |
| `mover_` | `game/mover_steps.c` |
| `neural_` | `neural/` |
| `sim_` | the globals of `sim.h` |

## Set-up and teardown

| Set-up | Teardown |
|---|---|
| `bridge_start` at each core load | `bridge_stop` hands each squad back to the game movement before a core unload |
| `bridge_install_hover_tick_hook` | the loader removes the hook |
| `bridge_note_map_loaded` at each map load clears every squad | |
| `maps_block_map_disc` | `maps_unblock_map_disc`; `maps_get_blocked_disc_table` lets the next core keep the discs |
| the first `workers_submit_job` starts the worker threads | `workers_stop`, also at exit and on a crash |

## Threads

At the first job, `workers.c` starts one worker thread fewer than the number of logical processors. With the `--setupthreads` switch, the route set-ups of several squads run as jobs. Each job writes only its own set-up record, and the game thread reads the results after `workers_wait_for_jobs`.

## Owner

Zelkin1 (GitHub)
