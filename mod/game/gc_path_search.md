# gc_path_search.h

This header gives the mod, in namespace `gc`, the gc.exe addresses, call forms, and wrappers of the path search functions and data, the layout of the terrain grid that the path search reads, and the byte offsets in the path finder object and its search requests. Each `*StolenBytes` value is the length of the whole instructions that a hook overwrites at the start of the function.

- Game functions (docs/game/path_search.md, section 'Functions'):
  - `getGroundHeightAddress`: ground height at a map point
  - `staticInitializerAddress`: static initializer that sets the inverse cell size, among others
  - `loadGridAddress`, `loadGridStolenBytes`: `PathFinder::LoadGrid`, called once per mission
  - `raycastAddress`: ray cast that records the side of the hit in the path finder
  - `pathfinderUpdateAddress`, `pathfinderUpdateStolenBytes`: path finder update that expands one request by a budget of nodes
  - `requestConstructorAddress`: constructor of a search request
  - `requestDestructorAddress`: destructor of a search request
  - `startForwardSearchAddress`: starts a search from the start point to the goal
  - `startBackwardSearchAddress`: starts a search from the goal to the start point
  - `getPathAddress`: copies the path that a finished request found into a point list
- Game data of the path finder and its node expansion (docs/game/path_search.md):
  - `pathfinderAddress`: path finder object
  - `terrainGridAddress`: terrain grid inside the path finder
  - `expandGuardAddress`: one-time guard of the node expansion; its lowest bit is set after the `atexit` call
  - `cellsPerMeterAddress`: float 1 / `cellSideM`
- Terrain grid of 2-bit cell values, with rows stored by increasing y (docs/game/path_search.md):
  - `cellSideM`: cell side length
  - `gridCellsPerSide`: cells per row and per column
  - `bitsPerCell`: bits of one cell value
  - `cellsPerByte`: cell values packed in one byte
  - `cliffCellValue`: highest terrain value
  - `cellValueMask`: mask of one cell value after its shift
  - `mapSideM`: side length of the square map
  - `gridRowBytes`: byte size of a grid row
  - `gridBytes`: byte size of the grid

- `GroundHeightFunction` is the call form of the ground height function: cdecl, result in `st0`.

- `LoadGridFunction` is the call form of `PathFinder::LoadGrid`: thiscall, with the map name.

- `outsideCellValue`: never stored; returned for points off the map
- `aircraftTerrainClass`: terrain class of aircraft, above every stored cell value, so that aircraft can enter any cell
- A cell index packs both cell coordinates into one `int`: y in the high bits, x in the low 10:
  - `cellYShift`: shift of the y coordinate
  - `cellXMask`: mask of the x coordinate
- `noHitCellIndex`: `gc::castRay` reached its end without a blocked cell
- `yBorderRaySide`: hit cell entered across a border along y
- `requestBytes`: byte size of a game path search request
- Byte offsets in the path finder object:
  - `pathfinderLastRaySide`: byte: side of the most recent ray step, `yBorderRaySide` for a cell border along y
  - `pathfinderGrid`: terrain grid, held inside the object, not behind a pointer
- Byte offsets of the status flags inside a game search request:
  - `requestIsFound`: byte flag, set when the search found a path
  - `requestIsSearching`: byte flag, set while the search runs
- `searchForward`, `searchBackward`: values of `isForward` in `gc::startSearch`

- `SearchStatus`: results of `gc::updateSearch`, read from the status flags of the request.

- `SearchRequest_`: storage for one game path search request; only the game functions read its contents.

- Call forms of the ray cast, the path finder update, and the request functions: thiscall, with the path finder or the request in `ecx`:
  - `RaycastFunction`: returns a cell index or `noHitCellIndex`
  - `PathfinderUpdateFunction`: expands `request` by up to `budget` nodes
  - `RequestFunction`: constructor and destructor of a request
  - `StartSearchFunction`: forward and backward search starts
  - `GetPathFunction`: copies the found path into `Path`

- `gc::getGroundHeight` returns the ground height at the map point (`x`, `y`), computed by the game's ground height function.

- `gc::getTerrainGrid` returns the terrain grid inside the game's path finder object, which holds `gridBytes` bytes of 2-bit cell values.

- `gc::getPathfinder` returns the game's path finder object.

- `gc::readCellsPerMeter` reads the float 1 / `cellSideM` that the game's static initializer stores, which the game's point lookup multiplies in double precision.

- `gc::initSearch` zeroes the request and runs the game's request constructor, which prepares it for `gc::startSearch`. TODO: confirm why the constructor needs zeroed memory. `gc::releaseSearch` runs the request destructor, which releases the memory that the game holds for the request, but not the `SearchRequest_` itself.

- `gc::startSearch` starts a game path search from the `from` point to the `to` point, with `gap` as the offset of path corners from blocked cell corners. A forward search calls `StartSearchQuiet`, and a backward search calls `StartSearch`, which grows from the `to` point and ends within `tolerance` of the target point; no other difference is known.

- `gc::updateSearch` runs the path finder update on the request for at most `budget` node expansions, then reads its status flags. It returns `SearchStatus::RUNNING` when the budget ran out first, so that the next call continues the search; a request that is neither found nor still searching has failed.

- `gc::getSearchPath` lets the game's path function fill an empty point list with the path of a found search, then copies the points into `points` as x, y pairs and frees the nodes. It returns the number of points; a longer path is cut to the pairs that fit.

- `gc::castRay` casts a ray between two map points through the game grid, and returns the cell index of the first cell with a value above `terrainClass`, or `noHitCellIndex`. The ray cast records the side of the hit in the path finder object.

- `gc::readLastRaySide` returns `yBorderRaySide` when the most recent `gc::castRay` entered the blocked cell by crossing a cell border along y, and another value when it crossed one along x.
