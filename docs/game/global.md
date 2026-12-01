# Global variables

This table lists the global variables of `gc.exe` that the other files describe. Each row links to the file with the details. [README.md](README.md) explains the format and the kinds of evidence.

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
| `0x6e57d8`, `0x6e57dc` | menu widget under the cursor, and the one pressed with the mouse button | [drawing.md](drawing.md#menu-dialogs-and-the-options-window) |
| `0x66f7e0` | menu sound table: per entry (8 bytes) the name, from "ERROR" to "FISH", and a second pointer (TODO: confirm, most likely the sound file) | [drawing.md](drawing.md#menu-dialogs-and-the-options-window) |
| `0x670a08` | widget id table: 0x16f entries of 0x18 bytes, each with an `ID_...` name and its handler | [drawing.md](drawing.md#menu-dialogs-and-the-options-window) |
