# Architecture

This file gives an overview of the source tree: the programs that it builds, the feature areas, the rules for includes between areas, the start and stop order of the mod, the threads, and the time budgets. Each area folder has a `README.md` with the details of that area. [GLOSSARY.md](GLOSSARY.md) defines the project terms.

## Programs

The source tree builds these programs:

| Program | Built by | Sources |
|---|---|---|
| `wsock32.dll`, the loader | `bash mod/build.sh` | `mod/loader`, with `mod/base` and `mod/game` |
| `gcsd_core.dll`, the core | `bash mod/build.sh` | every other folder in `mod/`; the entry point is `start_core` in `mod/main/core.c` |
| `build/sim.exe`, the simulator | `bash simulator/build.sh` | `simulator/src`, and the pathfinding files that `mod/pathfinding/sources.txt` lists |
| `build/tests/test_*.exe`, the unit tests | `bash tests/run_tests.sh` | one `tests/test_*.c` file each, with the mod files that it tests |

`mod/build.sh` also writes the PDB symbol files for both DLLs to `build/mod/symbols`. The DLLs hold only the PDB file names, not the build folder.

The game loads the loader, and the loader loads the core. The loader stays loaded while the game runs. It loads the core again each time the core file changes. A new core build can then replace the old one without a game restart. `mod/base/core_api.h` defines the interface between the two DLLs. Both DLLs check its version number, `CORE_API_VERSION`, and refuse to work with the other DLL when the numbers differ.

## Areas

Each folder in `mod/` is one area. The simulator, the tests, and the tools have their own folders.

| Area | Folder | Purpose | README |
|---|---|---|---|
| base | `mod/base` | log, vector math, fast math, and the loader-core interface | [README](../mod/base/README.md) |
| game | `mod/game` | addresses, field offsets, and function types of gc.exe | [README](../mod/game/README.md) |
| core | `mod/core` | services for the core features: code patches, the core heap, the HUD text, the profiler, the screen scale, the settings types | [README](../mod/core/README.md) |
| loader | `mod/loader` | `wsock32.dll`: the proxy for the system DLL, the hooks, the core reload | [README](../mod/loader/README.md) |
| pathfinding | `mod/pathfinding` | formation movement, routes, squad coordination, group orders, neural pathing | [README](../mod/pathfinding/README.md) |
| interface | `mod/interface` | camera, menus, options pages, in-game interface | [README](../mod/interface/README.md) |
| graphics | `mod/graphics` | grass, trees, terrain, fog of war, textures, fonts, effects | [README](../mod/graphics/README.md) |
| gameplay | `mod/gameplay` | dropship calls and the other gameplay changes | [README](../mod/gameplay/README.md) |
| sound | `mod/sound` | music loop and voice volume | [README](../mod/sound/README.md) |
| main | `mod/main` | start and stop of the core, the settings table and the settings file | [README](../mod/main/README.md) |
| simulator | `simulator` | pathfinding test scenarios on the game maps, outside the game | [README](../simulator/README.md) |
| tests | `tests` | unit tests of the shared pathfinding code | [README](../tests/README.md) |
| tools | `tools` | build checks, generators, and reverse engineering scripts | [README](../tools/README.md) |

## Include rules

The areas form layers, and an area may include headers only from the areas below it:

```text
main
gameplay        sound
graphics        interface
pathfinding     core        loader
game
base
```

`mod/dependencies.txt` lists the allowed includes for each area, and no other file lists them. `mod/build.sh` runs `tools/check_dependencies.py`, and the build fails on an include that the list does not allow, on an include path with `../`, or on a cycle between areas. This command prints the includes that the code has now:

```bash
python -I tools/check_dependencies.py --map
```

The simulator and the tests use only `base`, `game`, and `pathfinding`. The code in `mod/` does not depend on the simulator.

## Start and stop

1. The game loads `wsock32.dll`. `DllMain` calls `mod_start` (`mod/loader/mod.c`): it opens `gcsd.log`, checks the gc.exe build, and installs the loader hooks (`mod/loader/hooks.c`).
2. At the first frame, `loader_update_core` loads a copy of `gcsd_core.dll` and calls its `start_core` export. `start_core` reads the settings, then installs the hooks of each feature through the loader, area by area.
3. While the game runs, the loader hooks pass the game events to the core through `CoreApi`: squad updates, new routes, mover ticks, map loads, squad deaths, shown frames, and group orders.
4. When the core file changes, the loader calls `stop_core`. `stop_core` stops the profiler, the grass build, the worker threads, and the formation movement, and it undoes each memory patch. The loader then removes every core hook, unloads the core, destroys the core heap, and loads the new copy. The new core gets the name of the current map.

Each install function has a matching stop function where the feature changes game memory outside its hooks. The loader removes the hooks themselves.

## Threads

The game and all hooks run on the game thread. The only other threads are the worker threads of `mod/pathfinding/workers.c`: one fewer than the number of logical processors, because the game thread also runs jobs while it waits for them. These modules submit jobs to them:

- the route set-ups of several squads (`--setupthreads` switch, `mod/pathfinding/formation/formation.c`)
- the grass build of the next frame (`mod/graphics/grass/grass.c`)

Each job gets its own input and output data. The game thread waits for all jobs with `workers_wait_for_jobs` before it reads the results.

## Names and log lines

Each public function and global starts with the prefix of its module, such as `grass_` or `dropship_`. Each area README lists its prefixes. The vector helpers of `mod/base/vector.h` and `mod/base/fast_math.h` keep their short names. Each log line starts with the module word as a tag, such as `grass:` or `dropship:`.

## Budgets

**Frame time.** A frame may take 10.0 ms (100 frames per second), for the game and the mod together. The profiler (`profiler` setting) logs the frame times and counts the frames over 10 ms. The 10 ms are shared as below. The shares come from one profiler log of a mission on an older build (19 windows of 5 s): the mean frame time was 8.85 ms, and the longest frame took 13.9 ms. The profiler section "outside the scene" measures the time from the present call that ends one frame to the terrain draw in the next frame. The game logic and the mod updates run in that time.

| Share | Budget | Measured mean |
|---|---|---|
| game drawing and update: terrain, models, present, game logic | 3.0 ms | about 2 ms of drawing, plus part of the 1.2 ms outside the scene |
| graphics: grass (build, solid draw, soft edges, sort, tracks) | 4.0 ms | 4.9 ms |
| graphics: fog of war | 1.0 ms | 1.0 ms |
| graphics: terrain renderer | 0.5 ms | 0.5 ms |
| pathfinding, gameplay, interface, and sound | 1.0 ms | part of the 1.2 ms outside the scene |
| reserve | 0.5 ms | |

The grass took more than its share in that log. The detailed trees (0.4 ms) count in the reserve.

**Build time.** The budgets are about twice the times measured on the development computer:

| Build | Measured | Budget |
|---|---|---|
| mod, all 90 files | 6 s | 12 s |
| mod, one changed file | 1.4 s | 3 s |
| simulator, all 38 files | 1.2 s | 3 s |
| simulator, one changed file | 0.4 s | 1 s |

`mod/build.sh` and `simulator/build.sh` print their run time at the end.

**Test time.** `bash tests/run_tests.sh` builds and runs all unit tests in 1 to 4 s on the development computer. The budget is 10 s. The script prints its run time at the end.

**Simulator speed.** `tools/simulator/benchmark.py` compares the mean time per moving tick of two simulator builds. It runs the scenarios in coord mode on 3 seeds with each build, one run at a time. `tools/check_release.sh` runs the benchmark against the simulator of the last release, and fails when the new build is more than 30% slower. The GitHub build does not run the benchmark, because the benchmark needs `gc.exe`.

## Formatting and lint

`.clang-format` holds the code format, and `tools/check_format.py` checks all C files with the clang-format of the toolchain. To format all files, run:

```bash
python -I tools/check_format.py --fix
```

`.clang-tidy` selects the lint checks: all `bugprone` and `clang-analyzer` checks, except these:

| Check left out | Reason |
|---|---|
| `bugprone-easily-swappable-parameters` | It flags every function with two neighboring parameters of one type. |
| `clang-analyzer-optin.core.FixedAddressDereference` | The mod reads gc.exe data at fixed addresses on purpose. |
| `clang-analyzer-optin.performance.Padding` | The game structs have fixed layouts. |
| `clang-analyzer-security.FloatLoopCounter` | `bugprone-float-loop-counter` gives the same finding. |
| `clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling` | It asks for the `_s` functions of C11 Annex K in place of `memcpy` and `snprintf`. |

Two check options make the checks less strict: `bugprone-signed-bitwise` accepts positive number literals, and `bugprone-signed-char-misuse` accepts `int8_t` values. The mod reads signed game bytes as `int8_t`.

`tools/check_lint.py` runs clang-tidy of the toolchain on the mod, simulator, and test sources, with the include folders that their build scripts use. The check needs the generated headers of a mod build. Run it after `bash mod/build.sh`:

```bash
python -I tools/check_lint.py
```

The GitHub build and `tools/check_release.sh` run both checks.
