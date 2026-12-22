# tools

The tools folder holds the scripts that check and generate project files, the simulator helpers, and the reverse engineering scripts. Run Python scripts with `python -I`, from the project root.

## Checks

| Script | Content |
|---|---|
| `check_dependencies.py` | fails on an include that `mod/dependencies.txt` does not allow, on a `../` include, or on a cycle between areas. Rows such as `pathfinding/route` limit the includes between the subfolders of an area; `--map` prints the current includes. `mod/build.sh` runs it. |
| `check_format.py` | checks all C++ files against `.clang-format`; `--fix` formats them |
| `check_lint.py` | runs the clang-tidy checks listed in `.clang-tidy` on the mod, simulator, and test sources |
| `check_duplicates.py` | fails on similar functions, on functions that use the same names, and on constants with the same name or distinctive value, unless `accepted_duplicates.txt` accepts them ([docs/ARCHITECTURE.md](../docs/ARCHITECTURE.md#duplicate-check)) |
| `check_structure.py` | fails when a `STRUCTURE.md` map misses a source file, a call that enters its folder, or a pair of folders that call each other ([docs/ARCHITECTURE.md](../docs/ARCHITECTURE.md#map-check)) |
| `check_release.sh` | runs every check before a release, compares the simulator output and speed with the last release, and saves the symbol files and the build log in `releases/<version>` |
| `list_markers.py` | lists the `TODO`, `FIXME`, and "temporary" notes by folder |
| `list_short_functions.py` | lists the functions with one or two statements, with their calls from their own file and from other files, for the code style rule on short functions |
| `list_long_comments.py` | lists the function overviews, docstrings, and comments inside function bodies that take more than 2 lines, for the line limits of the code comments; `--show PATH_PREFIX` prints those comments with the 2 code lines after each |
| `list_module_state.py` | lists the helpers that read or write the private variables of their file, which only the entry points of a module may touch, and the declarations out of the order of the code style rules: constants, types and tables, struct instances in a block of their own, other variables, data pointers |
| `list_function_links.py` | prints, for each given C or C++ source or header, its functions with the functions of the same file that each one calls, the public functions of the other given sources that it calls, the functions of the project headers that it calls, and the file variables that it reads or writes, for the diagrams of `STRUCTURE.md`; a header block lists the inline and template functions of the header; a variable of another given file counts when that file does not keep it private |
| `list_length_jumps.py` | lists the runs of one-line declarations (struct fields, globals, constants) whose line lengths jump at least 15 characters more than in an order by length; `--min N` sets another bound |
| `mod/check_hooks.py` | checks each mod hook against the installed gc.exe, and fails when two hooks overlap |

## Generators

| Script | Content |
|---|---|
| `mod/write_switches_doc.cpp` | writes `docs/SWITCHES.md` from the settings table; `mod/build.sh` builds and runs it |
| `mod/gen_proxy.py` | writes the `wsock32.dll` proxy export stubs |
| `mod/make_hd_font.py`, `mod/make_logo.py` | draw the large fonts and the title screen logo |
| `mod/dump_textures.py` | copies every texture in the game archives into `game_textures/base_game/`, sorted by category; Git ignores `game_textures/`, since the textures belong to the game |
| `rename_symbols.py` | renames functions, globals, and constants in C and C++ files from a table of old and new names |
| `reorder_lines.py` | reorders line ranges of text files from a spec file: by position in the range, or designated initializers by field name; `--dry` only prints the result |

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

`tools/mod/write_switches_doc.cpp` includes `mod/core/settings.h` and `mod/pathfinding/pathfinding.h`.

## Set-up, teardown, and threads

None.

## Owner

Zelkin1 (GitHub)
