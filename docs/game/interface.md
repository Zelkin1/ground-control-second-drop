# In-game interface

This file covers the in-game interface object (`IngameInterface`, also written `Ingameinterface` in the debug strings): its modes, widget events, selection, groups, order preview, cursor, minimap and announcements. The mouse and keyboard input is in [input.md](input.md), the camera in [camera.md](camera.md) and the dropship buttons in [dropships.md](dropships.md). See [README.md](README.md) for the conventions.

## Interface object

`IngameInterface::Init` is at 0x4a98b0. The interface constructor builds the order markers, the cursor images and the zoom tables.

| Offset | Meaning | See |
|---|---|---|
| `+4` | input object; the cursor update runs on it | [Cursor](#cursor) |
| `+0x1a0` | color scheme (marker textures from `+0x80`) | [drawing.md](drawing.md#textures) |
| `+0x1a4` | list of the player's client squads (node: squad, next) | [sessions.md](sessions.md#client-squads-cl_squad) |
| `+0x1b8` | player object: faction `+8`, team byte `+0xd` | |
| `+0x1c4` | camera | [camera.md](camera.md) |
| `+0x808`, `+0x80c` | zoom values; `+0x808` is the camera height | [camera.md](camera.md) |
| `+0x810` | id of the tracked entity, 600 for none | [camera.md](camera.md) |
| `+0x8c4`, `+0x8d0`, `+0x8d4` | dropship buttons, their count (byte), the clicked button | [dropships.md](dropships.md) |
| `+0x8e0` | minimap widget | [Minimap](#minimap) |
| `+0x9ac` | flag that lets the event step run | [Modes and widget events](#modes-and-widget-events) |
| `+0x9bc`–`+0x9cc` | zoom heights 2.5, 10, 50, 100, 180 m | [camera.md](camera.md#zoom) |
| `+0x9d0`–`+0x9e0` | tracking distances 5, 20, 50, 100, 120 m | [camera.md](camera.md#zoom) |
| `+0x9e4` | 16-bit id of the entity under the cursor, 600 for none | [Selection](#selection) |
| `+0x9e8`–`+0x9f4` | widget events of the frame: head, iterator, tail, count | [Modes and widget events](#modes-and-widget-events) |
| `+0xbdc8` | 156 order destination markers | [Order preview and markers](#order-preview-and-markers) |
| `+0x10c8c` | announcement queue | [Announcements](#announcements) |
| `+0x10cac` | mode object | [Modes and widget events](#modes-and-widget-events) |
| `+0x10cb0` | interface state; automatic drops run while it is 1 | [dropships.md](dropships.md) |
| `+0x10cb8`, `+0x10cc8` | point and facing of the group order (facing not normalized) | [Order preview and markers](#order-preview-and-markers) |
| `+0x10cd0`, `+0x10cdc` | positions of the group order and their count | [Order preview and markers](#order-preview-and-markers) |
| `+0x10d04`–`+0x10d10` | selection box | [Selection](#selection) |
| `+0x10d40` | group lists, 0x10 bytes per group | [Groups](#groups) |

## Modes and widget events

* The frame update (**0x4a31c0**) runs the input step (0x4afe50), which calls slot 3 of the mode object, and then the event step (**0x4b0760**), which calls slot 4 while `+0x9ac` is set. Both slots return the next mode; 7 keeps the mode. 7 is also the default return of the event handler and of the event step.
* The mode object is at `+0x10cac`: interface at `+4`, mode type at `+8` (2 normal, 3 drop, 4 special weapon, 5 special equipment). Two functions (0x4b2e60, 0x4b2ee0) switch to the normal and the drop mode.
* The normal mode (vtable 0x61243c) has the input handler (**0x4d04b0**, slot 3), which runs the view mouse handler (0x4d09f0) and then the key handler (0x4d04d0), and the widget event handler (**0x4d0f70**, slot 4). A click on a dropship button makes the event handler return 3 (drop mode). The drop mode: [dropships.md](dropships.md).
* The widget update (**0x4b1f10**, thiscall: interface) updates the widgets each frame. Widget updates add their events to the list `+0x9e8`. The view mouse handler does nothing while the count `+0x9f4` is not 0. A widget holds its box at `+8` (left), `+0xc` (top), `+0x10` (width) and `+0x14` (height), in layout pixels.
* The input step (0x4afe50) also runs the key and joystick camera (0x4b0060) and the border rotation (0x4b6a80, call at 0x4aff31, only while no selection box is open).

## Selection

The mouse buttons and their tests are in [input.md](input.md).

* Mouse handler of the 3D view (**0x4d09f0**, virtual thiscall method, the interface object at `+4`, one argument: the order that the interface builds; `ret 4`). Interface fields: `+0x9e4` = 16-bit id of the entity under the cursor (600 = none); selection box `+0x10d04` open, `+0x10d05` opened by the select button, `+0x10d08/+0x10d0c` start pixel, `+0x10d10` grown into a drag.
  * A press of the select button with no modifier key opens a box (0x4b6050(interface, 1)).
  * At the release of either button, a dragged box selects the squads inside it (0x4b6550). A box that is not dragged counts as a click: an entity of a player squad under the cursor selects that squad (0x4b6de0, which also handles double clicks), and an enemy gives an order on it when the option `leftclickattack` (32-bit console variable 0x677740) is on.
  * A click with no entity under the cursor: with the option `leftclickmovement` (32-bit console variable 0x67773c) on, the selected squads get a move order to the clicked point (0x4b6750, 0x4b6820, 0x4b1020, 0x4b6f90). Otherwise the nearest pick(interface, 30.0) (0x4af660, thiscall; the handler pushes 30.0 at 0x4d0b75) looks for the entity nearest the cursor, and a player squad found there gets selected; with nothing found, the selection stays as it is. So the base game never deselects on a ground click.
  * The nearest pick (0x4af660) measures in 3D, in meters: from the shown position of each client entity (`+0x44`, x, height, y) to the point of the ground under the cursor (0x6e7748, x, height, y), and keeps the nearest one within the radius. It then calls the cursor entity setter(interface, id) (0x4af810, thiscall), which writes the id to `+0x9e4`; with id 600, the setter (0x4af810) clears `+0x9e4` and resets the hover state. The radius of 30 m is the same for every unit, while unit bodies have radii of 1 to 6.5 m (client entity `+4` → type `+0x88`).
* `Ingameinterface::SelectSquads(char number, bool selected)` (**0x4aee70**, thiscall, `ret 8`): number −1 = every squad with members (0x4c6920). `CL_Squad::SetSelected` (0x4c6870) sets squad `+0x34` and the state of the squad icon (widget `+0x30`).
* An order click (release of the order button, no box) passes the entity under the cursor to the order builder (**0x4b6f90**, thiscall: interface, entity id or 600, order; `ret 8`) only when the entity is not an ally (0x4e6950) or its type has a mover type (`+0x38`, nonzero for units, 0 for buildings), and it is not in a selected squad. Otherwise it passes 600, which makes a move to the ground point. So a click on a friendly building gives a move to the ground under it.
* The order builder (0x4b6f90): for an allied entity, the order type 0x14 with the selected squads that can board (cursor shape 8, `mouseapc`, at interface `+4`), else 0x19, a guard order for each selected squad, when the entity is not in a selected squad; for an enemy entity, 2 (attack) or 1 with the stack key; with 600, a move to the cursor point through the group positions (0x4b1020).
* Only squads with `+0x34` get orders: the order builder (0x4b6f90) and the keys take the squad ids from the id reader (0x4b16c0). With no squad selected, a move order has no squad and is not sent.
* The mouse pick (0x4aefe0) skips entities with a hidden model.
* The double click on a squad (0x4b6de0) centers the camera and tracks the squad (see [camera.md](camera.md#updates)).
* Seen in game: the 30 m nearest pick selects units far from a ground click.
* Four game callers deselect every squad with `SelectSquads(-1, 0)`.

## Groups

* The key handler (0x4d04d0) selects a group with the keys 1 to 0 through the group selection (**0x4b8520**, thiscall: interface, group 0 to 9, byte flag; `ret 8`; first bytes `push ebx; push esi; mov esi, [esp+0xc]`); the flag is 1 for a new selection (Shift not held) and 0 adds the group to the selection. This is its only caller. Ctrl with a number assigns a group (0x4b8470).
* The group lists are at `+0x10d40` + 0x10 × group: first node `+0`, game iterator `+4`, count `+0xc`. A node holds a squad number (byte) and the next node at `+4`.
* The group selection and the click selection (0x4b6de0) select a squad only when its byte in the table `0x6eb09c` is set. What the byte means: TODO: confirm.

## Order preview and markers

* Group order positions: `Ingameinterface::CalculateSquadFormationPoints` (0x4b1020), [movement.md](movement.md#positions-of-squads-in-a-group-order-of-the-player). The order preview (**0x4b1200**) draws one marker per selected squad at its position.
* The order destination marker (vtable 0x612188, 0x34 bytes; base class constructor 0x4c3350 with vtable 0x612124). Constructor **0x4c73d0** (thiscall: position or NULL, radius, fade time, turn rate, line half width, fade flag byte, shape number; `ret 0x1c`). The interface builds 156 of them at `+0xbdc8` with (NULL, 5, 0, π (0x611f64), 0.25 (0x611f68), 0, 0), at 0x4abaeb.
* Marker functions: texture setter 0x4c35b0 (thiscall: marker, texture), position 0x4c3600 (x, y), radius 0x4c35f0, and the draw 0x4c7470 (slot 1).
* The order preview sets the radius to 1.0 (`0x67cb34`) × the radius of the first member (`+0x88` of its type). The draw turns the shape by the turn rate × frame time, lays its points on the ground (0x4c3620, terrain height 0x4e5e60), lifts the lines by 1 m (`0x67cb30`), uses the alpha 0.7 (`0x677730`), and queues each segment as a 3D line (0x4c37a0 → 0x42b540; see [drawing.md](drawing.md#3d-lines)).
* Shape 0 (0x4dc5d0) is a ring of 12 points on the unit circle (directions (0, −2), (1, −1.75), (1.75, −1), (2, 0) and so on, normalized). Shape 1 (0x4dc6c0) has 28 points; its figure is unknown.
* The shapes are global objects, shared by all markers: the pointer to shape 0 is at 0x6e7770, and the pointer to shape 1 at 0x6e7774. A shape holds an array of unit points (two floats x, y each) at `+0`, the point count (byte) at `+4`, an array of segments at `+8`, each a pair of point indexes (bytes), and the segment count (byte) at `+0xc`.
* The shapes live as long as the game interface. Its setup (0x4ab890) calls 0x4c3260, which frees both shapes (0x4c3300) and builds new ones, and its teardown (0x4a941f) frees them too. A marker keeps its shape pointer at `+4`, so a marker built during an earlier interface reads freed memory in its draw (0x4c3717). Whether the setup runs at each mission start: TODO: confirm.
* The base class constructor (0x4c3350, thiscall: marker, shape number, line half width) stores the shape at marker `+4`. It then allocates the marker point array at `+8` (12 bytes per point: x, height, y) and the line array at `+0xc` (one 3D line of 0x4c bytes per segment, constructor 0x42df60), both sized by the segment count of the shape. The ring constructor stores the position at `+0x10` and `+0x14`, the radius × `[0x67cb34]` at `+0x18`, the angle 0 at `+0x20`, and the turn rate at `+0x30`.
* The draw adds the turn rate × frame time to the angle `+0x20` and wraps it by `[0x612198]`. 0x4c3620 (thiscall: marker, angle) rotates each unit point by the angle, scales it by the radius, adds the position, and sets its height from the ground. It then copies the end points of each segment into its line.
* The line texture is the color scheme entry `[interface+0x1a0]+0x80` + 4 × team: `sp_dotted_marker_owned.tga` (green) for the player, `sp_dotted_marker_enemy.tga` (red) for enemies.
* Whether a marker queued during the interface update is drawn in the same or the next frame: TODO: confirm.

## Cursor

* The cursor update (**0x4c2690**, thiscall on the input object at interface `+4`, 7 arguments, `ret 0x1c`; called by 0x4b0870) sets the cursor shape (int at `+0`) and the ground point under the cursor (`0x6e7748`; x, height, y) while the cursor is not on the interface. The second argument is a terrain class; the fourth is the minimap; the fifth tells whether the cursor is on the interface; the sixth is the mode. On the 3D view, at a ground point within the map square of the minimap (0x4ca5d0) and whose cell (`CellAt` 0x4e82e0) does not block the terrain class, the shape depends on the mode type: 2 normal, 6 special weapon (mode type 4, prompt `IGS_SPECWEAP`), 7 special equipment (mode type 5, `IGS_SPECEQ`); elsewhere on the 3D view it is 1. On the interface, the drop mode shows shape 5. The caller (0x4b0870) passes the smallest terrain class (squad `+4`) of the selected squads, or 4 when none is selected, so shape 1 shows on ground that blocks a selected squad.
* The interface constructor loads one image per shape (0x4c2620), all in `gfx/ingameinterface/mouse/` (`.tga`): 0 `mousecomponent`, 1 `mouseinvalid`, 2 `mousemove`, 3 `mouseattack`, 4 `mousefriendlyunit`, 5 `mousedrop`, 6 `mousespecialweapon`, 7 `mousespecialequipment`, 8 `mouseapc`, 9 `mouseoutofrange`, 10 `mouseforcefire`, 11 `mouseforcefireoutofrange`, 12 `mouseguard`, 13 `mouseguardinvalid`, 14 `mousestackmove`. Shape 1 has 2 frames (orange-red); shapes 0 and 2 show the same image.
* The value of the cursor point when no ground is under the cursor: negative coordinates were seen in a test log ((−1, −1) in the drop mode); the general rule: TODO: confirm.
* Force fire (attack ground): the normal mode handlers (around 0x4d0b00 and 0x4d1000) set the shape 10 (`mouseforcefire`) while the force-fire key is held. The key test reads the byte array of key states at 0x69bebc at the index of the bound key code, a 16-bit value at 0x6a7f8e. It also needs the int at 0x69bfe0 to be 0 (meaning TODO: confirm). With the key held, a release of the select button gives the force fire order through 0x4b6050 (thiscall: interface, flag). The server handles it in `SV_Session::ParseForceFire` (0x4f43d0, see [movement.md](movement.md)).
* Out of range: the cursor draw (0x4c2960, thiscall: cursor, in-range byte; only caller 0x4afd70 with interface `+0x9e6`) shows shape 9 for shape 3 (attack) and shape 11 for shape 10 (force fire) while the byte is 0. With shape 2 and the key at 0x6a7f8c held (with 0x69bfe0 at 0), it shows shape 14 (`mousestackmove`).
* The in-range byte `+0x9e6` comes from the range test (0x4af9d0, thiscall: interface, point x, height, y): with the force-fire key held, at the cursor point 0x6e7748; when attacking, at the shown position of the target entity. The test walks the selected client squads (`+0x34`) and the entity ids in each squad's vector at `+0x2c` (16-bit ids, begin `+0`, end `+0xc`; client entity table 0x6e6320). It returns 1 as soon as one entity with weapon data (client entity `+8`) has the point within its weapon `Range` (weapon data `+0x20`). The distance is the 3D distance from the entity's shown position (`+0x44`: x, height, y) to the point, height included, so a point far above or below a unit is out of range before its flat distance reaches `Range`.
* The server keeps the same range at `+4` of its weapon object (entity `+0x60`), a copy of `Range` (see [aiming.md](aiming.md)).
* On the server, the force fire handler (0x505cc0, thiscall: squad, point, flag) needs a first member whose weapon is not `Homing` and has `GroundAttackFlag`. It refuses a point closer than 1.8 (0x61333c) × `MinFireRange` on the ground plane. In the hold stance (squad `+0x54` = 2), 0x505bc0 gives every member the point as its aim target, without a move, and reports success only when a member is within 0.9 (0x6132b0) × range in 3D. Otherwise 0x505840 moves the squad toward the point with `Squad::MoveDirect` (0x505200), whose distance argument sets each mover's last reach (`SetReachLast` 0x50ee10). That distance is 0.6 (0x612f6c) × range for `Ballistic` weapons, such as artillery, and 0.8 (0x611844) × range for the others, so a squad farther from the point than that drives closer first (*inferred* from the reach). Both paths set the squad state 4. The state 4 handler (0x507a10, from the state jump table at 0x504ab0) only starts the next queued order when one waits; the move and the aim targets stay, and the aimers fire whenever their tests pass. So the reach of a force fire is set by the aimer, not by the 0.6 or 0.8 share: seen in game, artillery fired from well beyond 0.6 × range.
* Aimer reach for `Ballistic` weapons: the pitch solver (0x4fb770) starts the shell at the unit height plus the type `ChildOffset` height (`+0x44`), plus, with a barrel (`+0x58`), the `BarrelOffset` height (`+0x50`) and the muzzle `FireOffset` height. It solves the arc with the launch speed v = √(g · `Range`) of the mover data (`+0xc`). Both solvers (0x4fb5a0 high-angle form, 0x4fb680 low-angle form) need v⁴ − g² d² − 2 g v² h ≥ 0, with d the ground-plane distance and h the target height above the launch point. That is d ≤ √(`Range`² − 2 · `Range` · h): a target 10 m above the launch point is out of reach about 10 m inside `Range`, and a lower target could be farther, but the range test (0x4fb1e0) caps d below `Range`. Other weapons aim straight (pitch from `atan2`) within `Range`.

## Minimap

* The minimap widget (`+0x8e0`) shows a square of the map: the corner of smallest x and y at `+0x24`, `+0x28` and the side at `+0x2c` (floats, meters). A minimap function (0x4c9b90) maps a minimap pixel into it (the pixel y axis points the other way), and 0x4ca5d0 (thiscall: minimap, x, y) tests whether a point lies in it, edges included. The reverse function (0x4c9b00, thiscall: minimap, map point, pixel) rounds ((x − `+0x24`) / side · width, (1 − (y − `+0x28`) / side) · height). Its callers include the entity functions 0x4d71e0 and 0x4d8170 (*inferred*: the unit dots).
* The square size in pixels comes from the float table at 0x6eb028, 8 bytes per state (width, height), which 0x4c8820 fills: 128 for state 0, 352 for state 1.
* The draw (vtable 0x612240, slot 6, 0x4c92f0, thiscall: minimap; `ret`) draws one image at the widget position (`+8`, `+0xc`, ints) with the 2D image draw (0x431780): the image at `+4` in state 0, and at `+0x11c` in state 1. The constructor loads the `+0x11c` image with `VSpace2D::LoadV2D_Surface` (0x4319f0) and clears its byte `+0x1c`, so 0x44ccf0 queues it in the first 2D item layer (settings `+0x938`), which slot 35 draws at the end of the frame ([drawing.md](drawing.md#interface-layout-and-2d-drawing), "2D items"). No other vtable holds 0x4c92f0.
* Drop zone markers sit in its list `+0xa8` (zone name at marker `+0x24`; hit test 0x4c9eb0).
* The square is *inferred* to be the map boundary: the cursor shows shape 1 outside it. That units cannot leave it: TODO: confirm.

## Announcements

* The announcement function (**0x4c2f50**, thiscall: queue at interface `+0x10c8c`, number) queues one. The number picks a voice file in the table 0x6129a4 (0 `newdropzoneavailable.wav`, 1 `dropshipenteringatmosphere.wav`, 2 `dropzoneoccupied.wav`, …) and a text id in the table 0x612ba4 (number 1: text 19).
* The message handler 0x4ae110 queues 1 when the server confirms a drop; 0x4ae210 queues 2 when it enables a dropship button again.
* The queue is an `IGMessageQueue`. `IGMessageQueue::Update` (0x4c3070, thiscall: queue, interface; `ret 4`) plays the next queued announcement once the last one has ended, and shows its text. [sound.md](sound.md#voices-and-their-volume) describes the voice that plays it and its volume.

## Options and script flags

| Address | Kind | Meaning |
|---|---|---|
| `0x67773c` | console variable, 32-bit | `leftclickmovement`: a left click on the ground moves the selected squads |
| `0x677740` | console variable, 32-bit | `leftclickattack`: a left click on an enemy attacks it |
| `0x67d0c4` | script flag, byte | camera movement allowed (`EnableCameraMovement`) |
| `0x67d0c5` | script flag, byte | pitch rotation allowed (`EnableXRotation`) |
| `0x67d0c6` | script flag, byte | yaw rotation allowed (`EnableYRotation`) |
| `0x67d0c7` | script flag, byte | squad tracking allowed (`EnableTrackSquad`) |
| `0x67d0c8` | script flag, byte | selection allowed (`EnableSelect`) |

The script flags are 1 by default; only tutorial scripts are known to clear them.
