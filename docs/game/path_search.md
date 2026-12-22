# Terrain grid and path search

This file lists the functions of the terrain grid, the ray cast and the path search. The search itself is described in [movement.md](movement.md#the-path-search-pathfinder). See [README.md](README.md) for the conventions.

## Global `PathFinder` object (`0x6eb470`)

| Offset | Meaning |
|---|---|
| `+0x00` | byte: side of the last ray step, 0 = a cell border along y; the blocking terrain slide reads it |
| `+0x04`, `+0x08` | last hit point of the ray cast |
| `+0x0c` | terrain grid (`0x6eb47c`): 1024 × 1024 cells, 2 bits per cell, 256 bytes per row; the cell with the lowest x of each byte is in its two highest bits |
| `+0x4000c` | scratch list of *Expand* |

* A cell blocks a unit when its value is above the terrain class of the unit: 0 and 1 block nothing on the ground, 2 (hills) blocks vehicles (class 1) but not infantry (class 2), 3 (cliffs) blocks every ground unit. Aircraft have class 4.
* `PathFinder::LoadGrid` (**0x4e8200**, thiscall: path finder, map name; `ret 4`) reads `<mission>/<mission>.SLP` (256 KB) and stores its rows in reverse order. The client (0x4a1640) and the server (0x4ef660) call it once per mission. Nothing else in the game writes the grid.
* The .SLP files mark the ground under the buildings of a mission as blocking (3). On W_MISSION8, 64 of the 66 building places of the mission script (`AddEntity` with `building_*` types) lie on blocking cells, and the blocking cells form rectangles there. The other two, both `Building_cc_hangar_light`, have a value-2 cell at the center and blocking cells around it. Those cells have a median ground slope of 0.01, while the other blocking cells inside the playfield (cliffs) have a median slope of 1.54. Outside the playfield square of the .ENV file (see [drawing.md](drawing.md)), every cell blocks: 66 % of the W_MISSION8 grid.
* The inverse cell size 1 / 6.25 is a float at `0x82f4ec`, set by the static initializer (0x4e8130). The cell size 6.25 is at `0x6130b8`.

## Functions

| Address | Function | Call form and result |
|---|---|---|
| 0x4e83d0 | `GetCell` | cell value from cell coordinates |
| 0x4e82e0 | *CellAt* / *CellCoords* | value of the cell under a map point; points on or outside the map edge count as outside |
| 0x4e8380 | *CellPos* | |
| 0x4e8400 | `Raycast` | thiscall: path finder, x0, y0, x1, y1, terrain class. Returns −1 when the line is clear, or the cell index (y << 10) \| x of the first blocking cell |
| 0x4e868b | *GridDDA variant* | |
| 0x4eb800, 0x4eb820 | request constructor and destructor | thiscall: request (0x40 bytes) |
| 0x4eb8d0 | `StartSearchQuiet`, the forward search | thiscall: request, x0, y0, x1, y1, terrain class, corner gap, tolerance; `ret 0x1c` |
| 0x4eb9a0 | `StartSearch`, the backward search | same arguments, root and target swapped |
| 0x4e8760 | `PathFinder::Update` | thiscall: path finder, request, budget; `ret 8` |
| 0x4e8920 | `PathFinder::Expand` (recursive) | |
| 0x4e91f0, 0x4e9620 | *TraceLeft*, *TraceRight* | outline traces to the corners of blocking terrain |
| 0x4ebbb0 | `GetPath` | thiscall: request, list; fills an empty point list |
| 0x4ebb10 | `Reset` | frees the open and closed lists |
| 0x4eba70, 0x4db9d0, 0x4ebad0 | open list insert, head, move to the closed list | |
| 0x4e5e60 | terrain height | cdecl: x, y; returns the height in `st0` |

Facts that an exact copy of the search needs:

* The heuristic weight 1.5 is the float at `0x6116c4`.
* The game adds 0.001 cell (constant `0x61264c`) to the cell coordinates where an outline trace starts. Its purpose: TODO: confirm.
* An outline trace gives up after 200 cells, and a search fails after 500 expansions in total.
* *TraceRight* is *TraceLeft* with the x and y axes swapped, which mirrors the trace across the line x = y. One function with a side parameter gives the same paths as the two game functions.
* Coordinates go to cells through 16.16 fixed point. Values that the game keeps in x87 registers must stay in 80-bit precision, and values that it stores must be rounded to float at the same places; otherwise, rare differences change a path. The game sets the x87 precision mode itself.
* *Expand* runs a one-time `atexit` call, guarded by the bit 1 of `0x82f4e8`. What the call registers: TODO: confirm.
* The corner gap that the game passes is twice the unit radius. Why a diameter: TODO: confirm.
* `Reset` frees every path node in the open and closed lists, so a node must come from the game's `operator new`.
* `PathFinder::Update` runs every search of the game: squads, units and the computer.
* Seen in game: cliff cells that stay in the grid make the slope rescue move the units that stand on them. No aiming or sight code reads the grid ([aiming.md](aiming.md)).
