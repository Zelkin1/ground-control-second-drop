# simulator

The simulator, `build/sim.exe`, runs pathfinding test scenarios on the game maps outside the game. It maps the real gc.exe into its own memory and calls the game path search directly. It runs its own copy of the rest of the base game movement, together with the mod pathfinding code from `mod/pathfinding`. Old and new movement can then be compared on the same scenario and seed. The main `README.md` explains how to build and run it.

## Folders and files

| Path | Content |
|---|---|
| `src/sim.cpp` | the entry point: it parses the command line and runs each chosen scenario once per chosen avoidance mode |
| `src/Units.cpp` | the unit types of the three factions |
| `src/scenarios.cpp` | the test scenarios: the map, the squads, and their move orders |
| `src/metrics.cpp` | measures the units and squads after each tick, writes the replay trace, and prints one result row per squad |
| `src/rollout.cpp` | writes rollout files for the neural pathing training (`--rollout`) |
| `src/training_orders.cpp` | random training runs (`--training SEED`) |
| `src/route_finder.cpp` | lists random test routes on a map |
| `src/search_check.cpp` | compares the game path search with its copy (`--searchcheck`) |
| `src/path_search.cpp` | the C++ copy of the game path search, which several threads can run at once |
| `src/game/game_image.cpp` | maps gc.exe at its image base |
| `src/game/movement.cpp`, `physics.cpp`, `squad.cpp`, `boarding.cpp` | the copies of the base game movement, physics, squads, and APC boarding |
| `replay/` | the replay page generator (`build_replay.sh`, `make_replay.py`) |
| `training/` | Python scripts for the neural pathing training |
| `build.sh` | builds `build/sim.exe` with the runtime checks, or `build/sim_unchecked.exe` without them for timing runs (`SANITIZE=0`), with the shared files listed in `mod/pathfinding/sources.txt` |

`src/simulator.h` declares what the simulator files share.

## Allowed includes

Simulator files may include headers from the `base`, `game`, and `pathfinding` folders (`mod/dependencies.txt`). No mod file includes a simulator file.

## Namespaces

| Namespace | File |
|---|---|
| `sim::` | `sim.cpp`, `simulator.h` |
| `Units::` | `Units.cpp` |
| `scen::` | `scenarios.cpp` |
| `metrics::` | `metrics.cpp` |
| `rollout::` | `rollout.cpp` |
| `train::` | `training_orders.cpp` |
| `finder::` | `route_finder.cpp` |
| `check::` | `search_check.cpp` |
| `route::` | `path_search.cpp` |
| `gc::` | `game/game_image.cpp` |
| `movement::` | `game/movement.cpp` |
| `physics::` | `game/physics.cpp` |
| `squad::` | `game/squad.cpp` |
| `board::` | `game/boarding.cpp` |

## Set-up and teardown

`gc::load` maps gc.exe at start. The map of each scenario is loaded from `build/sdf/Missions` when the scenario starts. The rest of the memory is freed when the process exits.

## Threads

The worker threads of `mod/pathfinding/workers.cpp` run the route set-ups (`--setupthreads`) and, with neural pathing, the route searches of one tick (`--neuralparallel`). Each job gets its own input and output data.

## Results

`docs/SIMULATOR_SWITCHES.md` lists the switches that exist only in the simulator. `tools/simulator/compare.py` compares variants over the same seeds, and `tools/simulator/compare_builds.py` checks that two builds give the same output.

## Owner

Zelkin1 (GitHub)
