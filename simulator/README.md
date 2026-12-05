# simulator

The simulator, `build/sim.exe`, runs pathfinding test scenarios on the game maps outside the game. It maps the real gc.exe into its own memory and calls the game path search directly. It runs its own C copy of the rest of the base game movement, together with the mod pathfinding code from `mod/pathfinding`. Old and new movement can then be compared on the same scenario and seed. The main `README.md` explains how to build and run it.

## Folders and files

| Path | Content |
|---|---|
| `src/sim.c` | the entry point: it parses the command line and runs each chosen scenario once per chosen avoidance mode |
| `src/units.c` | the unit types of the three factions |
| `src/scenarios.c` | the test scenarios: the map, the squads, and their move orders |
| `src/metrics.c` | measures the units and squads after each tick, writes the replay trace, and prints one result row per squad |
| `src/rollout.c` | writes rollout files for the neural pathing training (`--rollout`) |
| `src/training_orders.c` | random training runs (`--training SEED`) |
| `src/find.c` | lists random test routes on a map |
| `src/search_check.c` | compares the game path search with its C copy, `mod/pathfinding/route/path_search.c` (`--searchcheck`) |
| `src/game/game_image.c` | maps gc.exe at its image base |
| `src/game/movement.c`, `physics.c`, `squad.c`, `boarding.c` | the C copies of the base game movement, physics, squads, and APC boarding |
| `replay/` | the replay page generator (`build_replay.sh`, `make_replay.py`) |
| `training/` | Python scripts for the neural pathing training |
| `build.sh` | builds `build/sim.exe`, with the shared files listed in `mod/pathfinding/sources.txt` |

`src/simulator.h` declares what the simulator files share.

## Allowed includes

Simulator files may include headers from the `base`, `game`, and `pathfinding` folders (`mod/dependencies.txt`). No mod file includes a simulator file.

## Name prefixes

| Prefix | File |
|---|---|
| `sim_` | `sim.c`, `simulator.h` |
| `unit_types_` | `units.c` |
| `scenario_` | `scenarios.c` |
| `metrics_` | `metrics.c` |
| `rollout_` | `rollout.c` |
| `training_` | `training_orders.c` |
| `find_` | `find.c` |
| `search_check_` | `search_check.c` |
| `gc_` | `game/game_image.c` |
| `movement_` | `game/movement.c` |
| `physics_` | `game/physics.c` |
| `squad_` | `game/squad.c` |
| `boarding_` | `game/boarding.c` |

## Set-up and teardown

`gc_load` maps gc.exe at start. The map of each scenario is loaded from `build/sdf/Missions` when the scenario starts. The rest of the memory is freed when the process exits.

## Threads

The worker threads of `mod/pathfinding/workers.c` run the route set-ups (`--setupthreads`) and, with neural pathing, the route searches of one tick (`--neuralparallel`). Each job gets its own input and output data.

## Results

`docs/SIMULATOR_SWITCHES.md` lists the switches that exist only in the simulator. `tools/simulator/compare.py` compares variants over the same seeds, and `tools/simulator/compare_builds.py` checks that two builds give the same output.

## Owner

Zelkin1 (GitHub)
