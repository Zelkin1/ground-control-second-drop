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
| [drawing.md](drawing.md) | Interface layout, 2D drawing, frame overlay, models, textures, 3D lines |
| [sound.md](sound.md) | MP3 streams, loading music, mission soundtrack, sound manager, voice announcements |
| [dropships.md](dropships.md) | Dropship buttons, drop orders, server dropship, client dropship visual, script dropships |
| [loader.md](loader.md) | How Windows loads `gc.exe` and the DLLs that it imports |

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

## Global variables

| Address | Contents | See |
|---|---|---|
| `0x6a8094` | pointer to the settings block, which holds the game clock, the frame time, the video settings and the draw queues | [application.md](application.md#settings-block-0x6a8094) |
| `0x6a8090` | pointer to the renderer | [screen.md](screen.md) |
| `0x6997cc` | pointer to the application object (start-up movies) | [application.md](application.md#application-object-0x6997cc) |
| `0x69b694` | pointer to the mouse object | [input.md](input.md) |
| `0x69b690` | pointer to the DirectInput mouse device | [input.md](input.md) |
| `0x69b69c` | pointer to an object whose block at `+0x48` holds options: music volume `+8`, voice volume `+0xc`, effects volume `+0x10`, movie stretch flag `+0xa0` (TODO: confirm the name of the object) | [sound.md](sound.md#volume-options), [drawing.md](drawing.md) |
| `0x69c018` | pointer to the copy of the settings that the options menu edits: the video settings copy at `+0`, the options block copy at `+0x68` | [screen.md](screen.md), [sound.md](sound.md#volume-options) |
| `0xc09740`, `0xc09738` | voice and effects volumes in hundredths of a decibel | [sound.md](sound.md#voices-and-their-volume) |
| `0x69c028` | list of the loaded entity types | [entities.md](entities.md#unit-data-entfiles) |
| `0x69c048` | armor table (16-byte entries) | [entities.md](entities.md#armor-profiles-and-the-mover-top-speed) |
| `0x69d768` | weapon data table (0xa8 bytes per record) | [aiming.md](aiming.md), [entities.md](entities.md#armor-profiles-and-the-mover-top-speed) |
| `0x66c820` | force names: `CRAYVEN` 0, `WRATH` 1, `PHOENIX` 2 | [entities.md](entities.md#unit-data-entfiles) |
| `0x6eb470` | the `PathFinder` object; the terrain grid is inside it at `+0x0c` (`0x6eb47c`) | [path_search.md](path_search.md) |
| `0x82f4ec` | float 1 / 6.25, the inverse cell size | [path_search.md](path_search.md) |
| `0x82f4e8` | one-time guard of the `atexit` call in *Expand* | [path_search.md](path_search.md) |
| `0x82f5cc` | float step of the current game frame | [application.md](application.md#frame-time) |
| `0x69b6ac` | flag of the fixed-step mode (0.04 s per frame) | [application.md](application.md#frame-time) |
| `0x82f504` | pointer to the server object, NULL when this game runs no server | [sessions.md](sessions.md) |
| `0x893618` | container of the server special objects (dropships) | [sessions.md](sessions.md#special-objects) |
| `0x8936f0` | collision grid of the placed drop objects | [dropships.md](dropships.md) |
| `0x6e6320` | client entities by id, 600 pointers | [sessions.md](sessions.md#client-entities) |
| `0x6e7748` | ground point under the cursor (x, height, y) | [interface.md](interface.md#cursor) |
| `0x6eb09c` | one byte per squad number; the group and click selections select a squad only when it is set (TODO: confirm its meaning) | [interface.md](interface.md#groups) |
| `0x6eb424` | byte that limits damage to some squads (TODO: confirm its meaning) | [entities.md](entities.md#damage-and-death) |
| `0x67faa4` | game mode, read by the alliance test | [squads.md](squads.md#teams-and-alliances) |
| `0x67773c` | console variable `leftclickmovement` (32-bit) | [interface.md](interface.md#options-and-script-flags) |
| `0x677740` | console variable `leftclickattack` (32-bit) | [interface.md](interface.md#options-and-script-flags) |
| `0x67af84` | console variable `movement_smoothing` (float, default 4.0/s) | [sessions.md](sessions.md#client-entities) |
| `0x67d0c4`–`0x67d0c8` | script flags: camera movement, pitch, yaw, squad tracking, selection | [interface.md](interface.md#options-and-script-flags) |
| `0x6e6138`, `0x6e613c` | yaw and pitch rates of the border rotation (2.0 rad/s by default) | [camera.md](camera.md#rotation) |
| `0xc09724` | pointer to the sound manager | [sound.md](sound.md#sound-manager-and-emitters) |
