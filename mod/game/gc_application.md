# gc_application.h

This header gives the mod, in namespace `gc`, the gc.exe 1.0.1.1 build timestamp, the addresses of the window, frame, logger, memory and string functions, the fields of the application object and the settings block, including the video settings, and the layout of the game lists and vectors. Offsets are in bytes from the object start. docs/game/application.md describes them. Each `*StolenBytes` value is the length of the whole instructions that a hook moves from the start of the hooked function to its trampoline.

- `exeTimestamp`: `TimeDateStamp` of gc.exe 1.0.1.1 (GOG and Steam), the only build that gc_*.h addresses fit.
- Game functions:
  - `windowProcedureAddress`: procedure of the game window
  - `windowProcedureStolenBytes`
  - `updateFrameAddress`: `CD3duContext::UpdateFrame`
  - `updateFrameStolenBytes`
  - `loggerAddress`: start of the game logger
  - `stringDestroyAddress`: game string destructor
  - `stringConstructAddress`: game string constructor
  - `stringAssignAddress`: game string assignment
  - `gameNewAddress`: game `operator new`
  - `gameDeleteAddress`: game `operator delete`
- Game globals: the `CreateFileA` import slot, the application pointer, and the frame duration:
  - `createFileImportAddress`
  - `applicationPointerAddress`
  - `gameFrameSecAddress`: float, in seconds
- Fields of the application object (`applicationPointerAddress`), which plays the start-up movies:
  - `applicationMovie`: open start-up movie, or `nullptr`
  - `applicationState`: states 0 to 2 open the start-up movies, 7 plays one
  - `applicationNextState`: state after the open movie
- `settingsPointerAddress`: Pointer to the settings block, which holds the timing values, video settings and draw queues.
- Fields of the settings block; in the video settings (docs/game/screen.md), `settingsMenu*` are the menu choices, and `settingsApplied*` those in use:
  - `settingsPolygonVertices`: vertex pointers of the clipped polygon
  - `settingsPolygonVertexCount`: count of the pointers in `settingsPolygonVertices`
  - `settingsGameClockSec`: game clock, in seconds
  - `settingsTimeStepSec`: time step of the game clock in the current tick, in seconds; 0 while paused
  - `settingsFrameSec`: double, in seconds
  - `settingsWorldColorTable`: 256-byte table that turns the color levels of the world draw into bytes (docs/game/drawing.md)
  - `settingsMenuDeviceIndex`: index in `settingsDeviceTable`
  - `settingsMenuSizeIndex`: index of the chosen size entry
  - `settingsMenuIsFullscreen`: byte
  - `settingsIsBumpOn`: byte, nonzero with bump mapping on
  - `settingsIsCloudOn`: byte, nonzero with cloud shadows on
  - `settingsTexelOffset`: float, added to the 2D source coordinates
  - `settingsMenuIs32Bit`: byte, nonzero for 32-bit color
  - `settingsMenuOriginX`, `settingsMenuOriginY`: top left corner of the 640x480 menu pages on the layout, as floats
  - `settingsTerrain`: terrain object
  - `settingsFirstTexture`: head of the game texture list
  - `settingsSceneModelCount`, `settingsSceneModels`: scene model list: the animated props and the entity models
  - `settingsStaticModelCount`, `settingsStaticModels`: static model list of the frame, filled by the terrain draw from the static model quadtree
  - `settingsDeviceTable`: array of Direct3D device entries
  - `settingsAppliedDeviceIndex`: index in `settingsDeviceTable`
  - `settingsAppliedWidth`: screen width; the game applies its size again after a 0
  - `settingsAppliedIsWindowed`: byte
  - `settingsAppliedIs32Bit`: byte, nonzero for 32-bit color
- `maxPolygonVertices`: The vertex pointer array ends at the count: 0x190 bytes hold 100 pointers.
- Entries of `settingsDeviceTable`:
  - `deviceEntryBytes`: byte size of an entry
  - `deviceMaxWidth`: largest screen width that the device supports
- Node of a game linked list:
  - `nodeObject`: the stored object
  - `nodeNext`: the next node, or null
- Game vector:
  - `vectorBegin`: pointer to the first entry of an array
  - `vectorEnd`: pointer just past the last entry

- `PointNode_`, `PointNode_::x`, `PointNode_::y`, `PointNode_::next`, `PointNode_::previous`: Node of a `PointList_`, allocated with the game `operator new`.

- `PointList_`, `PointList_::head`: Doubly linked game list of map points, such as a search path or formation positions.
- `PointList_::iterator`: cursor of the game; the mod only clears it in an empty list
- `PointList_::tail`: last node, or null in an empty list
- `PointList_::count`: count of nodes

- Field offsets of the point lists, for the code that reads them as bytes:
  - `pointListHead`
  - `pointNodeX`
  - `pointNodeY`
  - `pointNodeNext`

- `GameString_`, `GameString_::text`: Game string object, built and freed only through the game string functions.

- `PolygonVertex_`, `Terrain_`: Declared here for the `GameSettings_` fields; gc_drawing.h defines them.

- `GameSettings_`: Settings block (`settingsPointerAddress`), with the fields of the `settings*` constants of the same names (README.md, "Game object structs").
- `GameSettings_::polygonVertices`, `GameSettings_::polygonVertexCount`, `GameSettings_::isCloudOn`, `GameSettings_::terrain`

- `GameNewFunction`: Call forms of the game memory and string functions above.
- `GameDeleteFunction`
- `StringConstructFunction`
- `StringDestroyFunction`
- `StringAssignFunction`

- `UpdateFrameFunction`: Call form of `CD3duContext::UpdateFrame` (`updateFrameAddress`): stdcall, with the context. The game calls it once per shown frame, before the picture goes to the screen.

- `gc::makeGameString` builds a game string that holds a copy of `text`. The caller frees it with `gc::freeGameString`, unless a game function takes it over.

- `gc::freeGameString` frees a string built by `gc::makeGameString`.

- `gc::readSettings` returns the settings block as a `GameSettings_` struct, or `nullptr` before the game creates it.

- `gc::readGameClockSec` returns the game clock in seconds. The settings block must exist.

- `gc::freeMemory` frees `object` with the game `operator delete`.

- `gc::copyAndFreePointList` copies up to `points.size() / 2` points of a game point list into x, y pairs and returns their number. It frees every node with `gc::freeMemory`, also the nodes past the copied ones, so that none leaks.

- `gc::allocateMemory` allocates `size` bytes with the game `operator new`. An object that game code later frees must come from it; otherwise, the game would free memory of another heap.

- `gc::assignGameString` replaces the text of the game string `String` with a copy of `text`.

- `gc::readApplication` returns the application object, read from its game global at each call.

- `gc::readFrameSec` returns the duration of the current game frame in seconds.

- `gc::getCreateFileSlot` returns the import table slot of `CreateFileA`, for a hook to replace.
