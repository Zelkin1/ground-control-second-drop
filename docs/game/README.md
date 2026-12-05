# Ground Control game code: reverse-engineering reference

These files describe every part of `gc.exe` that was decompiled, complete or not, with one file per game subsystem. The movement code (orders, squad states, path search, steering, avoidance, physics) is in [movement.md](movement.md); the other files link to it instead of repeating it.

Target: `gc.exe` 1.0.1.1, Steam "Ground Control Anthology", sha256 `4f5db3501f7f1fd611c98fca00db66cfb690e04e4e810da8883575c3b83a2797`. The GOG copy has the same hash. The image base is `0x400000` and the file has no relocations, so every address is fixed. The game was built with MSVC 6. Methods use `thiscall`: the object pointer `this` is in `ecx`, and the called function removes its stack arguments (`ret N`).

The installed `gc.exe` can differ from this hash by 4 bytes in the first 1 KB of the file when a resolution changer was applied (`gc.resolution-changer-backup.exe` is then the original). Those bytes are most likely the size constants of the 800x600 branch of the application constructor (0x401140, see [screen.md](screen.md#screen-resolution)); the rest of the code is the same.

## Files

| File | Subsystem |
|---|---|
| [movement.md](movement.md) | Movement: orders, squad states, arrival, formation layout, computer squads, path search, `Mover` steering, avoidance and physics |
| [application.md](application.md) | Start-up, main loop, frame time and game clock, settings block, game memory, strings and lists, archive format |
| [aiming.md](aiming.md) | Aiming and firing: sight, target choice, the firing decision of the aimer, fire and reload |
| [entities.md](entities.md) | Server entities, unit types, armor profiles, speed effects, damage and death, special equipment, collision objects, APC boarding; catalog of the `Mover` functions |
| [squads.md](squads.md) | Server squads: orders, states, queue, formation layout, members, refills, teams, computer squads |
| [path_search.md](path_search.md) | Terrain grid, ray cast, path search requests |
| [sessions.md](sessions.md) | Server and client sessions, messages, special objects, client entities and squads |
| [interface.md](interface.md) | In-game interface: modes, widgets, selection, groups, order preview, cursor shapes, minimap, announcements |
| [input.md](input.md) | Mouse object, DirectInput, mouse button tests, cursor area, key handler |
| [camera.md](camera.md) | Camera object, free and tracking modes, rotation, zoom |
| [screen.md](screen.md) | Screen resolution, video menu, D3DX renderer, windowed mode, start-up movies |
| [drawing.md](drawing.md) | Interface layout, 2D drawing, frame overlay, models, textures and their limits, 3D lines |
| [sound.md](sound.md) | MP3 streams, loading music, mission soundtrack, sound manager, voice announcements |
| [dropships.md](dropships.md) | Dropship buttons, drop orders, server dropship, client dropship visual, script dropships |
| [loader.md](loader.md) | How Windows loads `gc.exe` and the DLLs that it imports |
| [global.md](global.md) | Global variables, each with a link to the file that describes it |

## How to read these files

The format follows [movement.md](movement.md):

* In prose, the name of a function or field comes first and its address follows in parentheses, for example `Squad::OrderMove` (0x50ab30). A function without a known name is described by what it does, such as "the landing spot search (0x50cca0)".
* Names come from the debug strings in the game (`python -I tools/decompilation/gcdis.py names`). Names in *italics* are guesses.
* Offsets such as `+0x30` are byte offsets inside the object named in the same sentence or table.
* A call form such as "thiscall: squad, destination, facing x, facing y; `ret 0x10`" lists the arguments after `this` in order. The `ret` value is the byte count of the stack arguments.
* Game positions are three floats in the order x, height, y. The map plane is the (x, y) pair, which is the game's (x, z).
* Distances are in meters, times in seconds, angles in radians.

Each fact has one of these kinds of evidence:

* Read from the code: from the Ghidra decompile or the disassembly. This is the default and has no mark.
* *Inferred*: a conclusion from the code that the code does not show directly, for example a field purpose that fits all its uses.
* Seen in game: from a log or a test in a running mission. These facts say so.
* `TODO: confirm`: an open question. The text says what is known and what is not.

Caller lists come from direct `call` instructions (`gcdis.py calls`). Calls through a vtable or a function pointer are not in them, so "the only caller" means "the only direct caller".

## Sources and tools

* `tools/decompilation/ghidra_decompile.py` writes a full Ghidra 12.2 decompile of the 8820 functions to `decompilation/gc_decompiled.c` (pseudo-C, one `// ==== <address>` header per function). The file is not in the repository because it holds copyrighted game code. `tools/decompilation/fix_pe_header.py` first writes a copy of `gc.exe` whose NT header Ghidra and REA can read.
* `tools/decompilation/gcdis.py` lists function names from debug strings, finds strings and their references, and disassembles functions, callers and references.
* `tools/decompilation/minidump.py` reads crash dumps of `gc.exe`.
