# Architecture

This file gives an overview of the source tree: the programs that it builds, the feature areas, the rules for includes between areas, the start and stop order of the mod, the threads, and the time budgets. Each area folder has a `README.md` with the details of that area. [GLOSSARY.md](GLOSSARY.md) defines the project terms.

## Programs

The source tree builds these programs:

| Program | Built by | Sources |
|---|---|---|
| `wsock32.dll`, the loader | `bash mod/build.sh` | `mod/loader`, with `mod/base` and `mod/game` |
| `gcsd_core.dll`, the core | `bash mod/build.sh` | every other folder in `mod/`; the entry point is `start_core` in `mod/main/core.cpp` |
| `gcsd_core_debug.dll`, the debug core | `bash mod/build.sh` | the sources of the core, compiled with the runtime checks (see "Runtime checks") |
| `build/sim.exe`, the simulator | `bash simulator/build.sh` | `simulator/src`, and the pathfinding files that `mod/pathfinding/sources.txt` lists |

`mod/build.sh` also writes the PDB symbol files for the DLLs to `build/mod/symbols`. The DLLs hold only the PDB file names, not the build folder.

The game loads the loader, and the loader loads the core, or the debug core while the `debug_mode` setting is on. The loader stays loaded while the game runs. It loads the core again each time the core file changes, and loads the other core when `debug_mode` changes. A new core build can then replace the old one without a game restart. `mod/base/core_api.h` defines the interface between the two DLLs. Both DLLs check its version number, `api::layoutVersion`, and refuse to work with the other DLL when the numbers differ.

## Areas

Each folder in `mod/` is one area. The simulator and the tools have their own folders.

| Area | Folder | Purpose | README |
|---|---|---|---|
| base | `mod/base` | log, vector math, fast math, and the loader-core interface | [README](../mod/base/README.md) |
| game | `mod/game` | addresses, field offsets, and function types of gc.exe | [README](../mod/game/README.md) |
| core | `mod/core` | services for the core features: code patches, the core heap, the HUD text, the profiler, the screen scale, the settings and the settings file | [README](../mod/core/README.md) |
| loader | `mod/loader` | `wsock32.dll`: the proxy for the system DLL, the hooks, the core reload | [README](../mod/loader/README.md) |
| pathfinding | `mod/pathfinding` | formation movement, routes, squad coordination, group orders, neural pathing | [README](../mod/pathfinding/README.md) |
| interface | `mod/interface` | camera, menus, options pages, in-game interface | [README](../mod/interface/README.md) |
| graphics | `mod/graphics` | grass, terrain, fog of war, textures, fonts, effects | [README](../mod/graphics/README.md) |
| gameplay | `mod/gameplay` | dropship calls and the other gameplay changes | [README](../mod/gameplay/README.md) |
| sound | `mod/sound` | music loop and voice volume | [README](../mod/sound/README.md) |
| main | `mod/main` | start and stop of the core, the settings table | [README](../mod/main/README.md) |
| simulator | `simulator` | pathfinding test scenarios on the game maps, outside the game | [README](../simulator/README.md) |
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

`mod/dependencies.txt` lists the allowed includes for each area, and no other file lists them. `mod/build.sh` runs `tools/check_dependencies.py`, and the build fails on an include that the list does not allow, on an include path with `../`, or on a cycle between areas. A row such as `pathfinding/route` lists the subfolders of the area that the files of one subfolder may include. The subfolders of `pathfinding` include each other in cycles, except `groups`, so that the cycle check covers only the areas.

One link goes up in the layers without an include: `core/config.cpp` reads the settings table `settings::rows`, which `main` defines and `core/settings.h` declares.

This command prints the includes that the code has now:

```bash
python -I tools/check_dependencies.py --map
```

The simulator uses only `base`, `game`, and `pathfinding`. The code in `mod/` does not depend on the simulator.

## Start and stop

1. The game loads `wsock32.dll`. `DllMain` calls `mod::start` (`mod/loader/mod.cpp`): it opens `gcsd.log`, checks the gc.exe build, and installs the loader hooks (`mod/loader/hooks.cpp`).
2. At the first frame, `loader::updateCore` loads a copy of `gcsd_core.dll` and calls its `start_core` export. `start_core` reads the settings, then installs the hooks of each feature through the loader, area by area.
3. While the game runs, the loader hooks pass the game events to the core through `CoreApi_`: squad updates, new routes, mover ticks, map loads, squad deaths, shown frames, and group orders.
4. When the core file changes, the loader calls `stopCore`. `stopCore` stops the profiler, the grass build, the worker threads, and the formation movement, and it undoes each memory patch, the code patches with one call of `core::removeAllPatches`. The loader then removes every core hook, unloads the core, destroys the core heap, and loads the new copy. The new core gets the name of the current map.

Each install function has a matching stop function where the feature changes game memory outside its hooks and its code patches. The loader removes the hooks themselves. `loader::installHook` refuses a second hook on the same function, and logs its address.

## Threads

The game and all hooks run on the game thread. The only other threads are the worker threads of `mod/pathfinding/workers.cpp`: one fewer than the number of logical processors, because the game thread also runs jobs while it waits for them. These modules submit jobs to them:

- the route set-ups of several squads (`--setupthreads` switch, `mod/pathfinding/formation/formation.cpp`)
- the grass build of the next frame (`mod/graphics/grass/grass_build.cpp`)

Each job gets its own input and output data. The game thread waits for all jobs with `workers::waitForJobs` before it reads the results.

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

The grass took more than its share in that log.

**Build time.** The budgets are about twice the times measured on the development computer:

| Build | Measured | Budget |
|---|---|---|
| mod, all 92 files, compiled once more for the debug core (178 object files) | 13 s | 26 s |
| mod, one changed file, compiled for both cores | 1 s | 3 s |
| simulator, all 39 files | 1.2 s | 3 s |
| simulator, one changed file | 0.4 s | 1 s |

`mod/build.sh` and `simulator/build.sh` print their run time at the end.

**Simulator speed.** `tools/simulator/benchmark.py` compares the mean time per moving tick of two simulator builds. It runs the scenarios in coord mode on 3 seeds with each build, one run at a time. `tools/check_release.sh` runs the benchmark against the simulator of the last release, and fails when the new build is more than 30% slower. It times `build/sim_unchecked.exe`, the build without the runtime checks (see "Runtime checks"). The GitHub build does not run the benchmark, because the benchmark needs `gc.exe`.

## Formatting and lint

`.clang-format` holds the code format, and `tools/check_format.py` checks all C++ files with the clang-format of the toolchain. To format all files, run:

```bash
python -I tools/check_format.py --fix
```

`.clang-tidy` selects the lint checks: all `bugprone` and `clang-analyzer` checks, except these:

| Check left out | Reason |
|---|---|
| `bugprone-easily-swappable-parameters` | It flags every function with two neighboring parameters of one type. |
| `bugprone-signed-bitwise` | C++20 defines the shifts of signed integers, and the flagged lines are bit operations of data formats. |
| `clang-analyzer-optin.core.FixedAddressDereference` | The mod reads gc.exe data at fixed addresses on purpose. |
| `clang-analyzer-optin.performance.Padding` | The game structs have fixed layouts. |
| `clang-analyzer-security.FloatLoopCounter` | `bugprone-float-loop-counter` gives the same finding. |
| `clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling` | It asks for the `_s` functions of C11 Annex K in place of `memcpy` and `snprintf`. |

Three check options make the checks less strict. `bugprone-narrowing-conversions` accepts an integer converted to a float. `bugprone-signed-char-misuse` accepts `int8_t` values, because the mod reads signed game bytes as `int8_t`. `readability-implicit-bool-conversion` accepts a pointer as a condition.

The custom check `custom-stored-game-pointer` rejects a global or static variable that holds a pointer to a `gc::` type, also in a field or an array. gc.exe can free such an object between two calls of the mod, and a later read would use freed memory. Constants are not checked. A pointer that the code stores as `void *` or as bytes is not seen. The check uses the clang-query custom checks of clang-tidy, which `tools/check_lint.py` turns on with `--experimental-custom-checks`.

`tools/check_lint.py` runs clang-tidy of the toolchain on the mod and simulator sources, with the include folders that their build scripts use. The check needs the generated headers of a mod build. Run it after `bash mod/build.sh`:

```bash
python -I tools/check_lint.py
```

The GitHub build and `tools/check_release.sh` run both checks.

## Runtime checks

The checked builds report a memory error or another undefined operation, in place of a silent wrong result:

| Build | Checks |
|---|---|
| `build/sim.exe` | UBSan (undefined behavior sanitizer): out-of-bounds indexes into fixed arrays, null and misaligned pointers, signed overflow, and bad casts, with the source line. The libc++ checks of the extensive mode: bad indexes into a `span`, an `array`, or a `string_view`, and the use of an empty `optional`. A failed check stops the program. |
| `gcsd_core_debug.dll` | UBSan, without the check of calls through function pointers, and the libc++ checks of the debug mode. The handlers in `mod/core/debug_checks.cpp` write each UBSan finding to `gcsd.log` once, and the core goes on. A failed libc++ check writes its message, then stops gc.exe. |
| `gcsd_core.dll`, `wsock32.dll`, `build/sim_unchecked.exe` | None. `SANITIZE=0 bash simulator/build.sh` builds the unchecked simulator, for timing runs. |

The checks slow the simulator by about a third. The toolchain has no AddressSanitizer runtime, so that no build checks for use after free. The lint checks (see "Formatting and lint") run on all sources, whatever the build.

## Map check

Each folder of C++ sources has a map, `STRUCTURE.md`, and [mod/STRUCTURE.md](../mod/STRUCTURE.md) connects the maps of `mod/`. `tools/check_structure.py` compares the maps with the calls in the code. It fails in these cases:

- A folder has no map, or a source file has no section in its map.
- The first diagram of a map does not name a function that another folder calls, or the file that calls it.
- `mod/STRUCTURE.md` has no link to a map, or shows no call between two folders that call each other.

The check does not compare the calls inside a folder. `tools/list_function_links.py` prints them, to update a file diagram.

```bash
python -I tools/check_structure.py
```

The GitHub build and `tools/check_release.sh` run the check.

## Duplicate check

`tools/check_duplicates.py` looks for copies in the same C++ files as the format check. It reports two functions when at least half of their 6-token sequences are the same, after it replaces names with `ID` and numbers with `NUM`. It also reports two functions that use mostly the same names: the called functions, the fields, and the names with a namespace or an uppercase letter. Each function must use at least 4 such names, and at least 70% of the names that the two functions use must be in both. This finds copies written another way. It also reports two `constexpr` constants with the same name in two files, and two constants with the same distinctive value: an expression that names other constants, a hex value above 0xFFFF, a decimal value with at least 4 significant digits that is not a power of two, or a braced list that holds such a number.

`tools/accepted_duplicates.txt` lists the matches that stay apart, in groups, each with the reason. The check fails on each match that no group holds, and on each list entry that names no definition. When the check fails, merge the copies, or add them to the list with a reason:

```bash
python -I tools/check_duplicates.py
```

The GitHub build and `tools/check_release.sh` run the check.
