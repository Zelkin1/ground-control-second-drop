# Camera

This file covers the camera of the in-game interface: its fields, its free and tracking modes, the rotation, the zoom, and the functions that move it. See [README.md](README.md) for the conventions.

## Camera object (interface `+0x1c4`)

| Offset | Meaning |
|---|---|
| `+0x620` | fog color (`D3DCOLOR`). The fog table fill (renderer slot 21, 0x433530) sets the Direct3D fog color from it; later draws, such as slot 31, can change the device fog color again |
| `+0x644` | camera height above the ground; also the zoom (interface `+0x808`). The camera update (0x4c09d0) raises a height below 3 m to 3 m |
| `+0x648` | tracking distance along the ground (interface `+0x80c`, set by the zoom pick); the camera update raises a value below 5 m to 5 m. The tracking update also reads it for the tilt: atan2(`+0x644`, `+0x648`) |
| `+0x64c` | id of the tracked entity, stored by the tracking start (0x4c0dc0) |
| `+0x654` | mode: 1 free; another value tracks a squad |
| `+0x658`, `+0x65c` | shown tilt and yaw: the angles of the view on screen |
| `+0x664`, `+0x668` | free tilt (pitch) and yaw, which the shown angles ease toward at 6/s |
| `+0x680`, `+0x688` | target point x and y; the altitude between them at `+0x684` is *inferred* from the camera point |
| `+0x68c`, `+0x690`, `+0x694` | camera point x, altitude, y; eased toward the target at 3.2/s (float `0x6120d4`) |
| `+0x6a4`, `+0x6a8` | pending scroll move; the free update adds it to the target and clears it |
| `+0x6e4` | shown tracking distance; the camera update eases it toward `+0x648` each frame, in every mode |
| `+0x6e8`–`+0x6f4` | map edge limits of the target (TODO: confirm) |

* The view points along −(sin yaw, cos yaw) in (x, y): the yaw turns clockwise from north, and the camera sits at the looked-at point plus (sin yaw, cos yaw) times a distance. Both modes build the view matrix from the yaw plus π (double `0x611fb0`). A tilt from 0 to π/2 looks down.

## Updates

* The camera update (**0x4c09d0**, thiscall: camera; first bytes `mov eax, fs:[0]`) runs each frame. Its only caller (0x4afc00) passes the interface camera.
* The free update (**0x4c1380**) sets the target height to the ground height (0x4e5e60) + `+0x644`, adds the scroll move and eases the shown angles and the camera point.
* The tracking update (**0x4c0fd0**) puts the camera point `+0x644` above the tracked point and the camera `+0x6e4` farther along (sin yaw, cos yaw), and looks back at the unit. So the camera is √(`+0x644`² + `+0x648`²) from the unit once `+0x6e4` has eased: about 5.6, 22, 71, 141 and 216 m at the five zoom levels. It turns the yaw toward the unit heading and the tilt to atan2(`+0x644`, `+0x648`). The tracking camera (0x4c20c0) reads the shown position of the tracked client entity (`+0x44`).
* The free mode (**0x4aee50**, thiscall: interface) sets the mode to 1 and clears the tracked entity id at interface `+0x810` (600 = none). A tracking camera gets its tracking angles copied into the free ones (free mode start 0x4c0c70), so the view does not jump.
* The target setter (**0x4c0d00**, thiscall: camera, x, height, y, byte smooth, byte add height) sets the target and leaves the angles and the zoom. With smooth 0 it also moves the camera point to the target at once; with add height 1 it adds `+0x644` to the height, as the tracking start (0x4c0dc0) does. The game calls the free mode and this setter with the same flags when the player clicks an object in a side panel list.
* The follow function (**0x4aee10**, thiscall: interface, entity id, flag) starts the tracking of an entity; the double click on a squad (0x4b6de0) passes the flag 0, which moves the view at once. What a nonzero flag does: TODO: confirm.

## Rotation

* The border rotation (**0x4b6a80**, thiscall: interface, no arguments; first bytes `push -1; push imm32`): cursor x < 1 turns the yaw by −rate·dt and x ≥ screen width − 2 by +rate·dt; cursor y < 1 turns the pitch by −rate·dt and y ≥ screen height − 2 by +rate·dt. dt is the frame time (double `[0x6a8094]+0x1a8`). Its only caller is the input step of the interface (0x4afe50, call at 0x4aff31), which runs it after the key and joystick camera (0x4b0060) and only while no selection box is open (`+0x10d04` = 0).
* The yaw turn (**0x4c23b0**, thiscall: camera, float angle; `ret 4`) adds to `+0x668` and keeps it in [0, 2π). The pitch turn (**0x4c2330**, same form) adds to `+0x664`, keeps it in [0, 2π) and keeps it out of (π/2, 3π/2): a pitch between the limits (0x612040, 0x6120e8) moves to π/2 when it is below π (0x611fb0), else to 3π/2.
* Rates: the yaw float `0x6e6138` and the pitch float `0x6e613c`, both 2.0 rad/s by default, set from one game option by 0x4ac240. The script flags `0x67d0c6` (yaw) and `0x67d0c5` (pitch) lock them.

## Zoom

* The zoom pick (**0x4b5ea0**, thiscall: interface) sets the zoom at `+0x808` and `+0x80c` from 5 levels. The wheel zoom steps (0x4b5e00 up, 0x4b5e50 down) set the height to the next level above or below the present one. The interface constructor (0x4a8370) fills the tables: heights at interface `+0x9bc`–`+0x9cc` (2.5, 10, 50, 100, 180 m) and tracking distances at `+0x9d0`–`+0x9e0` (5, 20, 50, 100, 120 m). The step up takes the first level, from the lowest, above the present height, and the step down the first level, from the highest, below it; with no such level, the zoom stays. The interface init (0x4a98b0) starts the zoom at level 2 (`+0x9c4`, `+0x9d8`). The continuous zoom keys and the analog zoom input (float `0x6a8040`) keep `+0x808` between 0 and `+0x9cc`.
* The key camera (0x4b0060) fills the scroll move through 0x4c0f40. It also runs the zoom: the step up (0x4b5e00, the next level above, farther) on wheel direction 1 (mouse `+0x30`, see [input.md](input.md)) or the step-up key (binding `0x6a7fac`, low word), and the step down (0x4b5e50, closer) on wheel direction 2 or the step-down key (high word). The continuous zoom keys (binding `0x6a7fa8`) change `+0x808` by a rate × frame time. Its first instructions are `push ebp; mov ebp, esp; and esp, -8` (6 bytes); its only caller is the input step (0x4afe50).
* Seen in game: when `+0x644` holds a height between two zoom levels, a wheel step often goes to the nearest level and seems to do nothing. Whether a zoom input snaps the height back to a level: TODO: confirm.
* On rising ground, the minimum height of 3 m that the camera update applies could lift the camera off its line of sight (TODO: confirm).
