# game

The game area describes gc.exe 1.0.1.1 for the rest of the mod: function addresses, the byte counts that each hook overwrites (`*StolenBytes`), field offsets in game objects, game function types, and small helpers that read game objects. All other areas take these facts from here and keep no copies. The headers hold no comments: the Markdown file of the same name next to each header, such as `gc_squads.md`, explains each declaration. `docs/game/` explains how the facts were found.

## Public headers

| Header | Content |
|---|---|
| `game_object.h` | `gc::read*` and `gc::write*` field helpers, `gc::Field_` offsets of fields with a fixed type, and `gc::readGlobal` |
| `gc_application.h` | gc.exe build timestamp, window and frame functions, game strings, the settings block, game lists and vectors |
| `gc_camera.h` | camera functions and data |
| `gc_drawing.h` | 3D and 2D drawing, textures, fonts, widgets, terrain |
| `gc_dropships.h` | dropship functions and data, and the dropship and drop zone search of `gc_dropships.cpp` |
| `gc_entities.h` | entity, unit type, and mover fields, entity and healer functions, unit state helpers (`gc_entities.cpp`) |
| `gc_input.h` | mouse and keyboard functions and data |
| `gc_interface.h` | in-game interface functions, globals, and the minimap |
| `gc_markers.h` | ground rings and outlines drawn with the game marker, and game texture loads (`gc_markers.cpp`) |
| `gc_movement.h` | unit movement functions |
| `gc_path_search.h` | path search functions and data, and the terrain grid layout (`gc::gridCellsPerSide`, `gc::cellSideM`) |
| `gc_screen.h` | screen, renderer, and movie functions |
| `gc_sessions.h` | client and server session functions and fields, and the member ids of a client squad |
| `gc_sound.h` | sound and music functions and data |
| `gc_squads.h` | squad functions, fields, and member helpers |

## Game object structs

## Wrappers of game globals

A wrapper that returns the value of a game global, read at each call because the game can change it, starts with `read` (`gc::readFrameSec`). A wrapper that returns the fixed address of a global, such as a table or a slot that the mod writes, starts with `get` (`gc::getKeyStates`, `gc::getRangeKeySlot`).

## Game object structs

Some game objects also have a struct, such as `gc::Minimap_`, so that code with a typed pointer reads a field as `MapWidget->state`, not `gc::readInt(minimap, gc::minimapState)`. A struct names only the fields that the mod reads through it. Arrays named `gap1`, `gap2`, and so on fill the bytes between them. A `static_assert` checks each field against the offset constant of the same field, which stays the source of the offset and serves the code that reads the object as bytes. So far, only the fog of war files read the objects through the structs.

## Allowed includes

`base` (`mod/dependencies.txt`).

## Namespaces

- `gc::`: every function, constant, and type in this area.

## Assumptions

The addresses hold only for gc.exe 1.0.1.1; `gc::exeTimestamp` identifies that build. `tools/mod/check_hooks.py` checks each hook address and stolen byte count against the installed gc.exe.

## Set-up, teardown, and threads

None. The helpers keep no state.

## Owner

Zelkin1 (GitHub)
