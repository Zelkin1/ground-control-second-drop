# game

The game area describes gc.exe 1.0.1.1 for the rest of the mod: function addresses, the byte counts that each hook overwrites (`*_STOLEN_BYTES`), field offsets in game objects, game function types, and small helpers that read game objects. All other areas take these facts from here and keep no copies. `docs/game/` explains how the facts were found.

## Public headers

| Header | Content |
|---|---|
| `game_object.h` | `gc_read_*` and `gc_write_*` field helpers, and `THISCALL`, the calling convention of the game methods |
| `gc_application.h` | gc.exe build timestamp, window and frame functions, game strings, the settings block, game lists and vectors |
| `gc_camera.h` | camera functions and data |
| `gc_drawing.h` | 3D and 2D drawing, textures, fonts, widgets, terrain |
| `gc_dropships.h` | dropship functions and data, and the dropship and drop zone search of `gc_dropships.c` |
| `gc_entities.h` | entity, unit type, and mover fields, entity and healer functions, unit state helpers (`gc_entities.c`) |
| `gc_input.h` | mouse and keyboard functions and data |
| `gc_interface.h` | in-game interface functions, globals, and the minimap |
| `gc_markers.h` | ground rings and outlines drawn with the game marker, and game texture loads (`gc_markers.c`) |
| `gc_movement.h` | unit movement functions |
| `gc_path_search.h` | path search functions and data |
| `gc_props.h` | the mission prop list: its load, nodes, and records |
| `gc_screen.h` | screen, renderer, and movie functions |
| `gc_sessions.h` | client and server session functions and fields |
| `gc_sound.h` | sound and music functions and data |
| `gc_squads.h` | squad functions, fields, and member helpers |

## Allowed includes

`base` (`mod/dependencies.txt`).

## Name prefixes

- `gc_`: every function in this area

## Assumptions

The addresses hold only for gc.exe 1.0.1.1; `GC_EXE_TIMESTAMP` identifies that build. `tools/mod/check_hooks.py` checks each hook address and stolen byte count against the installed gc.exe.

## Set-up, teardown, and threads

None. The helpers keep no state.

## Owner

Zelkin1 (GitHub)
