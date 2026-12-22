# Namespace layout ideas

This file keeps four ideas for the layout of the C++ namespaces in `mod/`, with the costs of each. None of them is in the code. The work waits for a decision on which ideas to keep.

Two problems lead to these ideas:

- Most named namespaces are declared in several headers, so that a search for one namespace finds several files.
- Many namespace names are short abbreviations, such as `res::` or `coord::`. The name does not tell the reader which area or subsystem the namespace belongs to.

## Current layout

An area is a top-level folder of `mod/`, such as `mod/graphics/`. Each area has a public header that the other areas include, and internal headers that only the area includes. `mod/dependencies.txt` lists which area can include which other area.

The C++ style rules (`cpp-style.md`) set these limits on namespaces:

- A namespace name is short and comes from the words of its file name.
- Each name from another file is written with its namespace, also inside the same module.
- No file uses `using namespace`.

These namespaces are declared in more than one header:

| Namespace | Declared in |
| --- | --- |
| `grass::` | 10 `grass_*.h` headers in `mod/graphics/grass/` (646 lines in total), and `mod/graphics/graphics.h` |
| `gc::` | 15 headers in `mod/game/` (about 2,900 lines in total) |
| `coord::` | `mod/pathfinding/coordination/motion_prediction.h`, `mod/pathfinding/coordination/trial_routes.h`, `mod/pathfinding/formation/formation.h`, and `mod/pathfinding/sim.h` |
| `mod::` | `mod/base/core_api.h`, `mod/base/mod.h`, and `mod/loader/loader.h` |

Some headers declare many namespaces:

| Header | Namespaces |
| --- | --- |
| `mod/graphics/graphics.h` | `fonts`, `grass`, `fog`, `terrain`, `beams`, `hardware`, `tex` |
| `mod/interface/interface.h` | `shot`, `click`, `fire`, `rotate`, `focus`, `res`, `ui`, `layout`, `page`, `title`, `options` |
| `mod/gameplay/gameplay.h` | `reverse`, `crush`, `slow`, `budget`, `apc`, `boarding`, `drop` |
| `mod/pathfinding/pathfinding.h` | `sim`, `switches`, `maps`, `bridge`, `workers`, `groups` |
| `mod/pathfinding/sim.h` | `sim`, `mover`, `move`, `board`, `physics`, `coord`, `squad`, `maps` |

Other facts that the ideas below use:

- `gc::` has 2,083 uses in 93 files.
- The pathfinding namespaces (`sim`, `coord`, `form`, `route`, `maps`, `groups`, `neural`, `workers`, `bridge`, `switches`, `mover`, `move`, `board`, `physics`, `squad`) have 2,964 uses in 70 files.
- Ten area READMEs list their namespaces in a "Namespaces" section. No file lists all the namespaces of the project.
- A full build of the mod takes about 11 seconds.

## Idea 1: one header per namespace

Each namespace gets one header with all its declarations, in the folder of the namespace, such as `grass.h` in `mod/graphics/grass/`.

Advantages:

- A search for `grass::` finds one header, and each source file needs one include for it.
- The duplicate forward declarations go away.
- The extra rebuilds cost little, because a full mod build takes about 11 seconds.

Costs:

- `graphics.h` is the public interface of the graphics area, and the `grass_*.h` headers are internal. One `grass.h` either shows the internal declarations to the other areas, or `grass::` stays in two files.
- `grass.h` has about 650 lines and stays readable. One `gc.h` has about 2,900 lines, brings `windows.h` into every file that includes it, and loses the split by game subsystem that matches `docs/game/`.
- `coord::`, `route::`, `maps::`, `sim::`, and `mod::` are declared in more than one folder. Each of these namespaces first needs one folder that owns it.

Proposed scope: merge the internal headers of each namespace into one header, keep the area headers as the public interface, and keep `gc::` split by subsystem.

## Idea 2: nested namespaces that follow the folders

The namespace path follows the folder path: `graphics::grass::`, `pathfinding::coord::`, or `gc::input::` for `gc_input.h`.

Advantages:

- Each call shows the area of the name, such as `graphics::grass::installHook(...)`.
- Short names such as `res::`, `page::`, and `fire::` get the context that they lack.
- `gc::input::` follows the rule that a namespace name comes from the file name.

Costs:

- The style rules forbid `using namespace`, so that every call from another file carries the full path. The pathfinding namespaces have about 3,000 uses, and many of these lines go past the limit of 100 columns.
- The area names are long (`pathfinding`, `interface`). A short top level, such as `pf::`, uses a word that is not in a file name, and the style rules forbid that.
- `interface` cannot be a namespace name, because the Windows COM headers define `interface` as a macro.
- The `gc::` constants already name their game object with a prefix (`ENTITY_`, `RENDERER_`, `MOVIE_`). A name such as `gc::screen::RENDERER_DEVICE` repeats the subsystem.
- The helpers of `mod/game/game_object.h` stay in `gc::`, so that one call mixes two levels: `gc::readPointer(renderer, gc::screen::RENDERER_DEVICE)`.
- The rename changes almost every source file.

## Idea 3: namespace aliases

With nested namespaces (idea 2), each file can give a long path a short name: `namespace grass = graphics::grass;`. The calls then keep a short prefix (`grass::installHook`).

Costs:

- The prefix at a call does not show the full path. The reader must find the alias at the top of the file.
- The aliases bring back the short names that idea 2 removes, unless a rule sets the alias names.
- The style rules say nothing about aliases. They need a rule that allows or forbids them.

## Idea 4: descriptive names and one namespace table

This idea fixes most of the tracking problem at a lower cost than idea 2:

1. Give each namespace whose name is an unclear abbreviation the word for its feature, such as `resolution::` instead of `res::`.
2. Keep one table of all the namespaces of the project, with the folder and the headers of each. Today the "Namespaces" sections of ten area READMEs hold this information.

Advantages:

- Each call keeps a prefix of one level.
- The rename changes only the files that use a renamed namespace.

Costs:

- The style rules ask for a short namespace name and forbid a long word, such as `configuration::`. Names such as `resolution::` need an exception or a change of the rule.
- The table must stay current with the code. A check script in `tools/` can compare the table with the namespaces that the headers declare.

## Next steps

1. Decide which ideas to keep.
2. For idea 4, list the namespaces to rename, with the new name of each.
3. Try the chosen layout on one area, such as `mod/graphics/`, and check the result before the other areas.
