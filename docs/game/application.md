# Application, frame time and game memory

This file covers the start of `gc.exe`, its main loop, the frame time and the game clock, the settings block, and the helpers for memory, strings and lists that many game objects share. See [README.md](README.md) for the conventions.

## Start-up and main loop

* `WinMain` (**0x404210**) creates the game window, a `WS_POPUP` window without a border. It reads `data/gcvideo.dat` at the start (0x402f50) and writes it at the exit. It creates the renderer and stores the pointer in `0x6a8090` (writes at 0x4045dc and 0x404151). After that, at 0x4045e1, it sets the menu size index from the width. Details: [screen.md](screen.md).
* The window procedure (**0x403280**, stdcall; first bytes `sub esp, 0x20; push ebp; mov ebp, [esp + 0x2c]`, 8 bytes) is the class procedure that WinMain registers (0x404315). Messages 2 to 0x1c go through a jump table (0x4035e4, byte index table 0x4035f8): WM_DESTROY and WM_CLOSE 0x403554, WM_MOVE 0x403398, WM_SIZE 0x403403, WM_ACTIVATEAPP 0x4032bb. Messages above 0x20 are compared one by one (0x24, 0x102, 0x112 and more).
  * WM_SETCURSOR (0x40342d) hides the Windows cursor (two imports at 0x60d43c and 0x60d440, each called with 0; TODO: confirm that they are SetCursor and ShowCursor) and returns 1, but only while the renderer bytes `+9` (set by slot 5 at activation, cleared by slot 4) and `+8` are set and the windowed flag `+0x10` is clear. In windowed mode the default handling shows the class cursor (IDC_ARROW, 0x404339).
  * The cursor area function (0x419330) and the activation clip both park the hidden Windows cursor at the window corner plus half the renderer size `+0x1c`/`+0x20`, the layout size.
  * WM_ACTIVATEAPP (0x4032bb) stores "wParam is not 0" as the active flag (byte `0x69b348`) and returns at once without a renderer. On activation, it centers the cursor in the client area and clips it to a 2-pixel rectangle there, calls renderer slots 7 and 5, calls 0x41f6a0 on `[0x69b6a8]`, and resumes an open movie (0x4184c0). On deactivation, it releases the cursor clip, calls renderer slot 4 and calls 0x41f6d0 on `[0x69b6a8]`. It never minimizes the window. TODO: confirm the names of the imports at 0x60d430, 0x60d434 and 0x60d438; their table entries point outside the file data.
* The application constructor (**0x401140**) picks the screen height from the width and ends the game with "Unsupported resolution: %d" for any width other than 640, 800, 1024 or 1600. It then calls slot 2 of the renderer vtable. See [screen.md](screen.md#screen-resolution).
* The main loop (**0x4018a0**) runs the states of the application object, calls the mouse update (0x418fc0) through 0x41f670 each frame, and calls the apply function of the video menu (0x403f20) once per pass while the renderer is active.
* A fatal error function (**0x42b8e0**) shows a fatal error and exits.
* The game logger starts at **0x4e13c0**.
* The static initializer (**0x4e8130**) sets the inverse cell size (`0x82f4ec`). Without it, every map position would fall into cell 0 (see [path_search.md](path_search.md)). The Ghidra output hides that read; the disassembly shows it.

### Application object (`0x6997cc`)

| Offset | Meaning |
|---|---|
| `+0` | open start-up movie (Bink movie object), NULL without a movie |
| `+4` | state |
| `+8` | next state |

States 0, 1 and 2 open the movies `sierra`, `massive` and `intro`, with the next states 1, 2 and 3. State 7 plays a movie. When the player skips a movie, the game calls the movie function (0x418460, thiscall on the movie) and then `operator delete` (0x5e89e7). The movie object is in [screen.md](screen.md#start-up-movies).

Seen in game: when the movie is freed as a skip does and the state is set back to the next state minus 1, the game opens the same movie again, at the screen size that is current then.

## Frame time

Movement runs once per rendered frame with the measured frame time: *Timing::CalculateTime* (**0x428550**) reads `timeGetTime` or `QueryPerformanceCounter`; a timing function (**0x428670**) stores the frame time (`[0x6a8094]+0x1a8`), the game time step (`+0x1a0`, 0 while paused) and the game clock (`+0x198`). A fixed-step mode (flag `0x69b6ac`) uses exactly 0.04 s. The search budgets (60 expansions for a squad) are per frame, so searches finish sooner at higher frame rates.

* The step of the current game frame is also a float at `0x82f5cc`. The mover code reads it (see [movement.md](movement.md)), and the speed effects function (0x4fb940) counts the hit slowdown timer down by it. That the movers use exactly this value: TODO: confirm.
* Seen in game: frame times of 5.3 to 5.8 ms.

## Settings block (`[0x6a8094]`)

The global pointer `0x6a8094` leads to one large block that holds the timing values, the video settings and the draw queues. Its name in the game is unknown.

| Offset | Meaning | See |
|---|---|---|
| `+0x198` | game clock, double, seconds | above |
| `+0x1a0` | game time step, 0 while paused | above |
| `+0x1a8` | frame time, double | above |
| `+0x7c0` | start of the 0x6c bytes that the video menu edits and a player profile saves | [screen.md](screen.md) |
| `+0x7c4`, `+0x7c8`, `+0x7cc` | menu choices: device index, size index, full screen | [screen.md](screen.md) |
| `+0x7d5` | byte option that the model effects read (particle emission) | [drawing.md](drawing.md#models) |
| `+0x7d6` | byte that lets the 3D line queue take lines | [drawing.md](drawing.md#3d-lines) |
| `+0x818` | menu choice: 32-bit color | [screen.md](screen.md) |
| `+0x82c`, `+0x830` | origin of the 640x480 menu layout on the screen (floats) | [drawing.md](drawing.md#interface-layout-and-2d-drawing) |
| `+0x84c` | quadtree of static models | [drawing.md](drawing.md#models) |
| `+0x868` | list of the loaded textures | [drawing.md](drawing.md#textures) |
| `+0x86c` | detail level that the model effects compare with their range | [drawing.md](drawing.md#models) |
| `+0x894` | list of models | [drawing.md](drawing.md#models) |
| `+0x8a8`, `+0x8b4`, `+0x8bc` | queues of 3D lines and their count | [drawing.md](drawing.md#3d-lines) |
| `+0x930` to `+0x988` | queues of 2D items | [drawing.md](drawing.md#interface-layout-and-2d-drawing) |
| `+0x98c` | device table, 16 bytes per device | [screen.md](screen.md) |
| `+0xd00`, `+0xd08`, `+0xd0c`, `+0xd0d` | applied settings: device, width, windowed, 32-bit color | [screen.md](screen.md) |
| `+0x1a48`, `+0x1a4c` | copy of the cursor position | [input.md](input.md) |

## Game memory, strings and lists

* `operator new` (**0x5e89be**, cdecl: byte count) and `operator delete` (**0x5e89e7**) use the heap of the game's C runtime. An object that game code later frees must come from `operator new`; otherwise, the game would free memory of another heap.
* The game string class has a constructor (**0x5e8599**, thiscall: string, text) and a destructor (**0x5e852b**, thiscall). The object holds one pointer to the text. A function that takes a string by value destroys it itself, as the MSVC calling convention requires (for example the type lookup 0x420cd0).
* A case-insensitive string compare is at 0x5407a3 (TODO: confirm).
* A text function (**0x420110**, thiscall: localization file, n) returns text number n of a `.loc` file.
* Thread start: the stream update threads start through 0x5e8b35. Whether the handle must be closed is unknown (TODO: confirm; see [sound.md](sound.md)).

### Point lists

Paths, routes, final parking positions and formation layouts are doubly linked lists of points.

| Object | Layout |
|---|---|
| list header | `+0` head, `+4` iterator (the game's own cursor), `+8` tail, `+0xc` count |
| node (0x10 bytes) | `+0` x, `+4` y, `+8` next, `+0xc` previous |

`push_back` (**0x4b8d80**) and `push_front` (**0x4ebc20**) add a node. Every node comes from `operator new`.

Other game lists (entity types, special objects, squad lists of the interface) use nodes of two pointers: the object at `+0` and the next node at `+4`.

## Archive format (.sdf)

Read by *Archive::Open* (0x410dc0), *Archive::Find* (0x4110c0), *ReadBlock* (0x410d60), *ReadFile* (0x410cb0). `tools/common/sdf.py` lists and extracts archives.

* **Header:** `u32 magic`: the low 24 bits are `"RYS"`, bits 24–29 are the version (7 in the Anthology files), the top byte selects the mode:

  | top byte | mode `+0x10` | meaning |
  |---|---|---|
  | 0x07 | 0x40 | plain files; the archive may be memory-mapped |
  | 0x87 | 0x80 | files are zlib-compressed (all Anthology archives) |
  | 0xc7 | 0x88 | files are encrypted and compressed |
  | 0x47 | 0x08 | files are encrypted |

  Version > 5: `u32 file size` follows (checked against the real size). The root directory starts right after (offset 8, or 4 for old versions).
* **Encryption** (*Decrypt* 0x410b80), used for every directory read and for file data in modes 0x08/0x88. A rolling XOR over 32-bit words, keyed by the length n of the block being read:
  `key = ~n ^ 0x6d3ae31b` (version 7; versions 5 and 6 use `0x7e183c5a`); for each word, with `rem` = bytes left before this word: `word ^= key; key = rotr(key, key & 31) ^ rem`. A trailing partial word is not encrypted. (So the first header words decrypt with `0x92c51ce0`, which is why they look XORed with `0x92c51ceX`.)
* **Directory:** the root is `u32 count`, `u32 block size`, then the block. A subdirectory, at the offset of its entry, is `u32 block size` and the block. Each block starts with `count` `u32` offsets (relative to the block) to its entries. Entry: `u32 size`, `u32 offset` (absolute in the file), `u8 flags` (bit 0 = directory; for a directory `size` is its entry count), then the name, NUL-terminated. Lookup splits the path on `/` or `\` and compares names case-sensitively (names are upper case).
* **File data:** `size` bytes at `offset`. Compressed files start with `u32 uncompressed size`, then a zlib stream (the game links zlib 1.1.3 and calls `uncompress`, 0x4129e0).
* Archives: `Data0.sdf` (game data, 396 files: `ENTFILES`, dialogs, localization, briefings), `DATA1.sdf` and `DATA2.sdf` (later data: more entity files and multiplayer missions), `Missions.sdf` (missions), `graphics.sdf`, `sounds.sdf`, `music.sdf`, `cutscenes.sdf`. Mods load with `gc.exe -mod NAME` from `data/mods/NAME/NAME0.sdf`, else `NAME1.sdf` (0x403c50; only the first `-mod ` on the command line counts).
* **Mounting:** the archive mount (**0x412870**, cdecl: path, flag) opens an archive (0x410dc0) and puts it at the head of the archive list at `0x69b688` (8-byte nodes: archive, next). So the archive mounted last is searched first. Callers: the start-up mount of the base archives (0x403620), the mod archives (0x403c50), and a mount at run time of a downloaded file (0x4958b0).
* **File lookup:** the file open (**0x411830**, thiscall: file, path, flags; `ret 8`) for reading first calls `CreateFileA` on the path as a loose file, relative to the working folder (`data/`, *inferred* from the relative archive paths). Only when that fails does it walk the archive list from its head (entry lookup 0x4110c0). So a loose file, such as `data/textures/NAME.TGA`, replaces the file of the same path in every archive. With flag 4, it opens only the loose file, for reading and writing.

The unit files (`ENTFILES/*.ENT`) are in [entities.md](entities.md#unit-data-entfiles). The mission script of a mission is `<mission>.sct`; the format string is at `0x6817ec`.
