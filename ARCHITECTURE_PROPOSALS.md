# Architecture proposals

This file holds the results of the review of the whole `mod/` folder on 2026-12-22. The review started from [mod/STRUCTURE.md](mod/STRUCTURE.md) and looked at the links between the folders. All 13 proposals are applied.

## Is the code ready for future changes?

| Future change | Resilience | Reason |
|---|---|---|
| Add a feature | good | It needs a source file, a declaration in the area header, an install call in `main/core.cpp`, and a settings row with its field. The build finds the source file on its own. |
| Add a setting | good | One table row gives the default, the limits, the control, and the documentation. A feature reads the setting with `settings::getConfig`. |
| Break an include rule between areas | good | `mod/build.sh` fails on a forbidden include and on a cycle between areas. |
| Replace the core while the game runs | good | The two DLLs share one small interface with a version number. |
| Hook a game function that is already hooked | good | `loader::installHook` refuses the second hook and logs its address. `tools/mod/check_hooks.py` finds hooks that overlap. |
| Patch game code | good | `core::removeAllPatches` removes every patch, so that a new patch needs no stop function. |
| Keep the maps correct | medium | `tools/check_structure.py` finds missing files and missing calls between folders. It does not compare the calls inside a folder. |
| Change the movement code | medium | The simulator runs the same code, but its comparison needs `gc.exe`, so that GitHub cannot run it. |
| Change shared state | medium | The settings and the screen scale are private to one file. The headers still declare the `sim::`, `switches::`, and `neural::` variables, which every pathfinding file can write. |

## Applied changes

1. `loader::installHook` refuses a second hook on the same code, and `check_hooks.py` compares the hooks with each other.
2. `tools/check_structure.py` compares the maps with the code, on GitHub and before a release.
3. `mod/dependencies.txt` limits the includes between the subfolders of `pathfinding/`. `route/` no longer includes `formation/`.
4. Each folder of `pathfinding/` declares its functions in a header of its own, and `interface/interface_internal.h` holds the names that only `interface/` uses.
5. `core/config.cpp` owns the settings, and no other file can write them.
6. The screen scale is private to `core/screen_scale.cpp`.
7. The switches that only the simulator reads are in the simulator, and the two boarding switches are settings fields.
8. The simulator owns `sim::PathPoints`, and the mod uses local buffers.
9. `bridge.cpp` keeps the blocked map discs over a core reload.
10. `core::removeAllPatches` removes all code patches.
11. `drop::installHooks` and `fog::installHooks` install the hooks of their folders.
12. `force_fire_ring.cpp` is in `gameplay/`, which no longer depends on `interface/`.
13. The path search copy is in the simulator, and the unused includes and calls are gone.

## Cycles that remain in pathfinding/

```
formation/ <--> coordination/
formation/ <--> neural/
game/      <--> coordination/
game/      --> coordination/ --> route/ --> game/
```

The rows of `mod/dependencies.txt` allow these links. Remove the cycles one at a time, with a simulator comparison for each. The first candidate is `game/`: only `mover::searchPath` calls `coordination/`, to stamp the parked units before a search.

## What to leave as it is

- `main/core.cpp` calls each feature by name. Keep this list, because it shows the order of the calls, and a registration system would hide it.
- The project has no unit tests, by your decision. The simulator comparison is then the only check of the movement results, so run it for each change to `pathfinding/`.
- The state in `bridge.cpp` belongs together. Do not split the file for its length alone.
