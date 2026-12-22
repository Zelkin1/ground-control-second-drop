# Folder rework status

This file tracks the rework of each folder of C++ source files to the current C++ rules. A folder is done after these three steps:

1. C++ names: the names follow the "C++ names" rules of the `naming` skill: `camelCase` locals, parameters, fields, and constants, `PascalCase` variables that hold structs and namespace-scope globals, and struct names that end in `_`. A clang-tidy rename over the whole build converts the declarations of a folder and all their uses.
2. Architect pass: an `architect` agent reviews the `STRUCTURE.md` map of the folder, and its cuts are applied.
3. Review pass: one `rules-reviewer` agent reviews each whole file of the folder, and its findings are applied.

All folders use structs and free functions, with no classes, since the C++ conversion of 2026-12-13. No `p_` pointer prefixes and no upper-case constants remain since 2026-12-19. The "Old names" column counts the `snake_case` declarations of `int`, `float`, `bool`, `double`, `auto`, and `V2` names that remain, from a Grep search on 2026-12-20. The count misses struct variables and functions, so that it is a lower bound.

## Done

| Folder | C++ names | Architect pass | Review pass | Old names |
|---|---|---|---|---|
| `mod/pathfinding/formation` | 2026-12-20 | 2026-12-19 | 2026-12-20 | 0 |
| `mod/pathfinding/coordination` | 2026-12-20 | 2026-12-20 | 2026-12-20 | 0 |
| `mod/graphics/fog` | no old names found | 2026-12-17 | 2026-12-17 | 0 |
| `mod/loader` | 2026-12-20 | 2026-12-17 | 2026-12-20 | 0 |
| `mod/main` | 2026-12-20 | 2026-12-17 | 2026-12-20 | 0 |
| `mod/sound` | 2026-12-20 | 2026-12-17 | 2026-12-20 | 0 |
| `mod/interface` (interface.h only) | 2026-12-20 | 2026-12-17 | 2026-12-20 | 0 |
| `mod/interface/camera` | 2026-12-20 | 2026-12-17 | 2026-12-20 | 0 |
| `mod/interface/menu` | 2026-12-20 | 2026-12-17 | 2026-12-20 | 0 |
| `mod/interface/ui` | 2026-12-20 | 2026-12-17 | 2026-12-20 | 0 |
| `mod/core` | 2026-12-20 | 2026-12-18 | 2026-12-20 | 0 |
| `mod/game` | 2026-12-20 | 2026-12-18 | 2026-12-20 | 0 |
| `mod/base` (headers only) | 2026-12-20 | 2026-12-19 | 2026-12-20 | 0 |
| `mod/gameplay` | 2026-12-20 | 2026-12-18 | 2026-12-20 | 0 |
| `mod/gameplay/dropship` | 2026-12-20 | 2026-12-20 | 2026-12-20 | 0 |
| `mod/graphics` | 2026-12-20 | 2026-12-20, cuts applied | 2026-12-21 | 0 |
| `mod/graphics/effects` | 2026-12-20 | 2026-12-20, no cuts | 2026-12-21 | 0 |
| `mod/graphics/fonts` | 2026-12-20 | 2026-12-20, cuts applied | 2026-12-21 | 0 |
| `mod/graphics/terrain` | 2026-12-20 | 2026-12-20, cuts applied | 2026-12-21 | 0 |
| `mod/graphics/textures` | 2026-12-20 | 2026-12-20, cuts applied | 2026-12-21 | 0 |
| `mod/graphics/grass` | 2026-12-20 | 2026-12-21, cuts applied | 2026-12-21 | 0 |
| `mod/pathfinding` | 2026-12-21 | 2026-12-21, cuts applied | 2026-12-21 | 0 |
| `mod/pathfinding/route` | 2026-12-21 | 2026-12-21, cuts applied | 2026-12-21 | 0 |
| `mod/pathfinding/groups` | 2026-12-21 | 2026-12-21, cuts applied | 2026-12-21 | 0 |
| `mod/pathfinding/neural` | 2026-12-21 | 2026-12-21, cuts applied | 2026-12-21 | 0 |
| `mod/pathfinding/game` | 2026-12-21 | 2026-12-21, cuts applied | 2026-12-21 | 0 |

The folders from `mod/loader` down had their architect passes before the `camelCase` rule of 2026-12-19. Their names were converted on 2026-12-20, and a folder `.clang-tidy` now rejects `snake_case` names. The `.clang-tidy` of `mod/gameplay` came with the conversion of its `dropship` subfolder, which inherits it, and `mod/graphics` has one since the conversion of its folders. `mod/pathfinding` has one since 2026-12-21, which its subfolders inherit. Their whole-file reviews of 2026-12-20 applied all current rules, and so did those of the graphics folders on 2026-12-21. The findings that need your decision are in PENDING_REVIEW.md.

The struct `V2` (mod/base/vector.h) keeps its name, without `_`, by your choice.

## Left to do, in the order of the current pass

| Folder | C++ names | Architect pass | Review pass | Old names |
|---|---|---|---|---|
| `simulator/src` | not done | not done | not done | 387 |
| `simulator/src/game` | not done | not done | not done | 136 |

## Proposals waiting for your choice

The architect and file reviews of the graphics and pathfinding folders proposed these changes, which change behavior or need your choice. All their other findings are applied or rejected with a reason.

| Cut | Change |
|---|---|
| texture_switch.cpp | Replace `fillReplacedNames` and its name buffers with a `GetFileAttributesA` test per texture name. This removes the limit of 256 files and its log line, and reloads textures with long names too. |
| code_patch.cpp | `removePatches` writes back only the bytes where it finds the mod bytes; delete `IsPatched` and `IsAcquireCheckPatched`. |
| terrain_renderer.cpp | Get the device with `scene::findDevice`, which adds the test of the D3DX renderer vtable. |
| scene_view.cpp | Move `scene::findDistance` into the anonymous namespace of grass_build.cpp, its only user. |
| grid.cpp, gc_path_search.h | Replace `gc::readCellsPerMeter` with a constant float 1 / `cellSideM`, as path_search.cpp does. TODO: confirm that the game static initializer (0x4e8130) stores that value. |
| distance_field.cpp | Bug found by the file review: `findDownhillStep` can step diagonally between two blocked cells, which `relaxNeighbors` forbids, so that `neural::followDistanceField` cuts the corner of a wall. Skipping such steps changes the inputs of the trained network. |
| reroute.cpp, bridge.cpp | Bug found by the file review: `coord::updateSettled` counts members that turn in place or in a tight circle as parked, but no mod file sets `Unit_.isTurningOnSpot` or `Unit_.recentTurnRate`, so that a squad settles only once every member has stopped. Setting both fields makes other squads re-route sooner, behind a new switch. |
| grass_build.cpp | Replace `qsort` and `compareBlockDistances` with `ranges::sort` by `flatDistanceM`. Blocks at equal distance can sort in another order, so that a full vertex slice can leave out other tufts among them. |

## Last step: whole-project architect review

After all folders of the current pass are done, one `architect` agent reviews the links between the areas of `mod/` and the simulator (status: not done). The folder reviews see only the links into and out of one folder. The most recent review of the whole project was on 2026-12-04, before the C++ conversion.

The review reads these inputs, and not the file diagrams:

- The area dependency map: the output of `python -I tools/check_dependencies.py --map`, and `mod/dependencies.txt`.
- The README of each area, with its public interface.
- The calls from outside the folder and the shared variables at the top of each `STRUCTURE.md`.

It looks for includes between areas that the code no longer needs, jobs that belong to another area, patterns that several areas repeat, such as the kept config pointer in the hook files, and state shared between areas, such as `switches::` and `sim::`.
