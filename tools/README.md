# tools

The tools folder holds the scripts that check and generate project files, the simulator helpers, and the reverse engineering scripts. Run Python scripts with `python -I`, from the project root.

## Checks

| Script | Content |
|---|---|
| `check_dependencies.py` | fails on an include that `mod/dependencies.txt` does not allow, on a `../` include, or on a cycle between areas; `--map` prints the current includes. `mod/build.sh` runs it. |
| `check_format.py` | checks all C files against `.clang-format`; `--fix` formats them |
| `check_lint.py` | runs the clang-tidy checks listed in `.clang-tidy` on the mod, simulator, and test sources |
| `check_release.sh` | runs every check before a release, compares the simulator output and speed with the last release, and saves the symbol files and the build log in `releases/<version>` |
| `list_markers.py` | lists the `TODO`, `FIXME`, `STALE`, and "temporary" notes by folder |
| `mod/check_hooks.py` | checks each mod hook against the installed gc.exe |

## Generators

| Script | Content |
|---|---|
| `mod/write_switches_doc.c` | writes `docs/SWITCHES.md` from the settings table; `mod/build.sh` builds and runs it |
| `mod/gen_proxy.py` | writes the `wsock32.dll` proxy export stubs |
| `mod/make_hd_font.py`, `mod/make_logo.py` | draw the large fonts and the title screen logo |
| `mod/dump_textures.py` | copies every texture in the game archives into `game_textures/base_game/`, sorted by category; Git ignores `game_textures/`, since the textures belong to the game |
| `rename_symbols.py` | renames functions and globals in C files from a table of old and new names |

## Simulator helpers

| Script | Content |
|---|---|
| `simulator/average.py` | runs the simulator for many seeds and prints the metric averages |
| `simulator/compare.py` | compares simulator setups over the same seeds |
| `simulator/compare_builds.py` | checks that two simulator builds give the same output |
| `simulator/benchmark.py` | compares the mean moving tick time of two simulator builds, and fails when the new one is more than 30% slower |
| `simulator/check_lanes.py` | checks a simulator trace for lanes that cross |
| `simulator/run_doxygen.py`, `simulator/doxygen_filter.py` | build the HTML documentation for the simulator sources |

## Reverse engineering

`decompilation/` holds the disassembler `gcdis.py`, the Ghidra decompile script, and helpers for PE headers and minidumps. `common/` holds the readers for the game archives (`sdf.py`) and binary files. `docs/game/` holds the findings.

## Toolchain

`toolchain/` holds the pinned llvm-mingw and Ghidra; it is not in the repository. The main `README.md` explains where to get them.

## Allowed includes

`tools/mod/write_switches_doc.c` includes `mod/core/settings.h` and `mod/pathfinding/pathfinding.h`.

## Set-up, teardown, and threads

None.

## Owner

Zelkin1 (GitHub)
