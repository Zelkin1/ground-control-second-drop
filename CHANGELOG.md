# Changelog

Each release has one section here, newest first. Each GitHub release has the same notes as its section.

## v1.6-rc1 (2026-12-22)

This version is a release candidate. It is for tests of the fix for missing ground tiles.

### Fixes

- Tentative fix: single ground tiles were missing while "Fast terrain draw" was on. The mod now draws the ground and the grass in smaller parts, within the DirectX 7 limits. No test on an affected computer confirmed this fix yet.
- An order that you give to a new squad right after it arrives is no longer lost.
- A unit that a dropship brings back is no longer left out of the formation of its squad.
- A squad no longer drives a small loop at the start of some routes.
- When a squad boards an APC, the mod no longer gives the boarding order to units that the game marks as inactive.

### Diagnostics

- The setting "Debug checks in the log (slower)" loads `gcsd_core_debug.dll`, a slower core with more checks. It writes the failed checks to `gcsd.log`.

### Code

- The mod is now written in C++.

### Install

- Replace both `wsock32.dll` and `gcsd_core.dll`, and add `gcsd_core_debug.dll` and the `data` folder.

## v1.5 (2026-12-05)

### Display

- A dropship that lands or takes off blows the grass outward, up to 120 m around it. The dropships at the start of a mission do it too.
- Vehicles flatten the grass a little farther ahead of them.
- The detailed models of the large leafy trees and the mangroves were removed. The game draws its own trees again.

### Fixes

- The game no longer stops after about 20 minutes of a mission with the message "More than 4096 textures loaded".
- The game no longer stops at start with the message "Key::Create():Acquire() failed" when another window is in front.

### Diagnostics

- The mod checks the `gc.exe` build at start. With another build, it writes a line to `gcsd.log`. When the `exe_check` setting is on, it then makes no change to the game.
- The frame time log is a setting on the "second drop" tab.

### Install

- Replace both `wsock32.dll` and `gcsd_core.dll`. The `wsock32.dll` of v1.4 does not load the `gcsd_core.dll` of v1.5.

## v1.4 (2026-12-03)

### Settings

- No setting needs a restart of the game. The graphics settings apply when you click Accept, and the other settings at the next mission start.
- Borderless full screen and music on repeat are on by default.

### Pathfinding

- An infantry squad that you order into an APC walks to it in formation.
- Squads that a mission gives to you during play, such as some heavy tank squads, can now drive backward.
- Various improvements.

### Gameplay

- Fog of war: ground that your units have not explored yet is drawn darker, and enemy units on it are hidden. The settings can make it black, and can also darken explored ground that no unit sees.
- While the fog of war is on, a called dropship can land only on ground that your units have explored.

### Display

- Grass covers the ground near the camera. It sways in the wind, with gusts that sweep across it, and vehicles flatten it as they drive over it.
- The large leafy trees and the mangroves have new detailed models that move in the wind.
- Higher frame rate: the graphics card now places the triangles, and the mod draws the ground with far fewer draw calls.
- The "Terrain detail" slider goes up to 1500 m.
- The camera zooms from 15 m to 130 m above the ground, in 3 steps of the mouse wheel.
- The camera follows the APC when the squads of a group are inside it.
- The mouse wheel scrolls the menu lists.
- The heal beams are half as wide.

## v1.3 (2026-12-01)

### Settings

- All mod settings are now in the game options, on a new "second drop" tab after the Controls tab. The mod saves them in `gcsd_settings.ini` and no longer reads `gcmod.ini`.
- The mod files have new names: the core is `gcsd_core.dll` and the log is `gcsd.log`. The files of older versions can be deleted: `gcmod_core.dll`, `gcmod.ini`, `gcmod.log` and `data/textures/gfx/gcmod_second_drop_logo.tga`.

### Pathfinding

- Various improvements.

### Gameplay

- Infantry leaves an APC toward its move or attack target.

### Display

- The title screen shows the Second Drop logo and the mod version. The planet and the stars of the menus turn more slowly.
- The sliders in the game options show their values.

## v1.2 (2026-11-29)

### Pathfinding

- Order and Phoenix vehicles now move in formation properly.
- Faster squads can pass slower ones.
- Units stop more precisely on their final positions.
- Squads keep clear of each other.

### Gameplay

- Order and Phoenix vehicles can drive backward.
- When one infantry unit boards an APC, its whole squad boards.
- Support dropships can be called.
- A called dropship heals nearby units and brings back lost members over time. APCs no longer heal.
- Game fix: dropships that bring Order units now show the Order model.

### Display, controls and sound

- Press a group key twice to center the camera on that group.
- Holding the force-fire key shows how far the selected squads can shoot.
- Replacement textures in high resolution can be dropped in, and F11 switches between them and the game textures during play.
- Press F12 to save a screenshot.
- A separate volume slider sets the tactical announcements during missions.

## v1.1 (2026-11-23)

- Backward moves (`reverse`): hold Alt (`reverse_key`: alt, ctrl or shift) while you give a move order to a squad of vehicles. Each unit first turns on the spot if its rear does not point along its way, then drives backward to the destination at 30 % of its top speed, along the route of the game. At the destination, the units face away from it. Queued orders given with the key held drive backward too. Infantry and computer squads always move forward.
- Run-over kills (`crush`): a vehicle that drives at 3 m/s or faster kills the enemy infantry that it drives over, and the kill counts for its squad. Vehicles no longer steer around enemy infantry. Own and allied infantry are safe.
- No hit slowdown (`disablehitslow`, on by default): a unit hit by fire no longer drives and turns its turret slower for a few seconds. `off` keeps the game rule.
- Music on repeat (`music_loop`, off by default): the music that starts while a mission loads keeps playing during the mission and starts again each time it ends.

## v1.0 (2026-11-20)

- Squads drive in formation along a smooth route, and each unit follows its own lane beside the route. Units keep apart with ORCA avoidance (optimal reciprocal collision avoidance).
- Each moving squad predicts the paths of the other moving squads. It re-routes around them, or it slows down early to avoid collisions. These predictions replace the fixed rules of v0.1 for crossings, head-on meetings and passing.
- Two squads that meet head-on each move to their own side, and they pass each other with a much smaller gap than before.
- At a crossing, only one of the two squads slows down, and it slows down near the crossing.
- Squads re-route around parked squads, and a final formation that overlaps a parked squad moves to the nearest free spot.
- Interface: modern resolution options and an interface scale, camera turn with the middle mouse button, a left click on empty ground deselects, and squads of one group order keep their rows.

## v0.1 (2026-11-19)

First release of the movement mod and its simulator.

- Squads drive in formation along a smooth route, and each unit follows its own lane beside the route.
- Units keep apart with ORCA avoidance. Parked squads count as one box with straight sides, so moving units do not get stuck between two parked units.
- Squads coordinate when they meet at crossings, head-on or while passing, and re-route around parked squads.
- A final formation that overlaps a parked squad moves as a whole to the nearest free spot.
