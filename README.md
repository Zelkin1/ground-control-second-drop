# Ground Control: Second Drop

**Ground Control: Second Drop** is an unofficial remaster mod for **Ground Control Anthology v1.0.1.1**. For now, it focuses on gameplay.

The mod adds formation movement and coordination between squads, orders to move backward, tanks that crush infantry, modern display resolutions, interface scaling, and new camera controls. Incoming fire does not slow units down.

## Installation

1. Download the latest release ZIP from this repository’s Releases page.
2. Extract these three files into your game folder, next to `gc.exe`:
   - `wsock32.dll`
   - `gcmod_core.dll`
   - `gcmod.ini`
3. Start the game.

The mod loads when the game starts. It reads its settings from `gcmod.ini` and writes a log to `gcmod.log`, both in the game folder. After you change `gcmod.ini`, restart the game.

## In-game shortcuts

| Shortcut | Action |
| --- | --- |
| **F11** | Switch between the original textures and the replacements in `data/textures` during a mission. See "Large textures". |
| **F10** | Show or hide the status overlay in the upper-right corner. |
| **F12** | Save a screenshot. Requires `screenshot`. |
| **Alt + move order** | Order vehicles to drive backward, also with queued orders. Requires `reverse`. Change the key with `reverse_key`. |
| **Hold middle mouse button** | Rotate and tilt the camera in the 3D view. Requires `middlerotate`. |
| **Double press a group key (1 to 0)** | Center the camera on a squad of that group. Double press again to go to the next squad of the group. Requires `groupfocus`. |

The status overlay shows whether the mod is on, the frame rate, the local time, and when the mod was last loaded.

## Features and configuration

Configure the features below in `gcmod.ini`. For on/off settings, `off` keeps the behavior of the original game. See [docs/SWITCHES.md](docs/SWITCHES.md) for more details on most feature settings.

## Movement and combat

#### ◆ Formation movement and squad coordination

Ground squads move in formation along curved routes. Each unit follows its own path, and squad members do not block each other.

Units change their speed and direction to avoid each other. The `orca` setting turns this avoidance on or off. With `infantrymates`, members of the same infantry squad do not avoid each other. With `infantrystamp`, infantry routes pass closer to parked units. When a passage is too narrow, squads switch to a column formation.

The `avoid` setting selects the movement mode:

| Value | Behavior |
| --- | --- |
| `form` | Formation movement with avoidance between units. |
| `coord` **(default)** | Formation movement with avoidance between units and coordination between moving squads. |

In `coord` mode, squads take the routes of the other squads into account. A squad changes its route or slows down early to avoid a collision. Squads that meet head-on move to opposite sides and pass each other.

In both modes, the routes of new move orders go around parked squads.

#### ◆ Reverse movement

**Setting:** `reverse`  
**Modifier:** `reverse_key`, Alt by default. You can also set `ctrl` or `shift`.

To make a vehicle squad drive backward, hold the modifier key while you give or queue a move order. If needed, the vehicles first turn on the spot until their rear points in the direction of travel. Then they drive backward at reduced speed.

#### ◆ Whole-squad boarding

**Setting:** `squadboarding`

Once one member of an infantry squad boards an APC, the rest of the squad boards it at once, wherever its members stand. This works in single player and in multiplayer games that you host.

#### ◆ Infantry crushing

**Setting:** `crush`

A ground vehicle that moves fast enough can run over and kill enemy infantry.

Vehicles drive over enemy infantry instead of steering around it. Friendly infantry, allied infantry, and units that a mission makes invulnerable are protected.

#### ◆ Remove hit slowdown

**Setting:** `disablehitslow`, **on by default**.

With this setting on, incoming fire does not slow down a unit or the turn of its turret.

#### ◆ Dropship call

**Setting:** `dropship_call`

Once all your dropships have dropped their units, one dropship button stays available. Its corner shows how many calls are left in the mission. A mission that starts with 1 or 2 dropships gives 1 call, and a mission with 3 or 4 dropships gives 2 calls. When the calls are used up, the button is hidden for the rest of the mission. The count resets when a map loads. A restarted mission or a loaded saved game gets the full count.

When you click the button, your squads are deselected, and a ring the size of the ship follows the cursor on the ground. The ring is green with the usual arrow where a ship can land. It is red with the flashing red arrow where a ship cannot land: on ground that is not flat, where there is no room, or too close to the map edge. Left-click the ground in the 3D view where the ring is green. You hear the announcement of a dropship that enters the atmosphere, and an empty dropship lands there. A right click cancels the call.

Once the dropship stands on its landing pads, it has hit points and a health bar in your color, and enemies can attack it. When the ship is destroyed, it disappears.

If squads are selected, the cursor changes to the guard cursor over a called dropship. A right click there orders the selected squads to guard the dropship, as they guard a friendly unit. Each squad stays within 45 m of the ship's center, plus 5 m for each unit in the squad. It moves back if it drifts farther away or comes closer than 20 m. If the ship was hit in the last 2 seconds, the squad attacks the attacker and then returns. The guard order ends when the ship is destroyed or when you give the squad another order.

Called dropships take half the room of regular dropships. They can land closer to each other, and units find their way around them. A dropship that still carries units drops them at a drop zone on the minimap. Dropship calls work only in a game that you host, such as a single-player mission.

#### ◆ Reinforcement at a called dropship

**Setting:** `dropship_reinforce` (acts only with `dropship_call`)

Bring a squad that lost members to one of your called dropships. While the squad stands still or drives with a unit within 80 m of the ship's center (180 m for aircraft), its lost members come back one at a time. A member comes every 10 seconds, every 2 seconds for infantry, or every 15 seconds for aircraft. The first member also comes only after this wait.

A squad that attacks gets no members. If a squad is out of range for more than 1 second, its wait starts over. While the squad loses health, and for 3 seconds after each loss, the wait stops. Each new member joins the squad's formation. The squad arranges all its units again and keeps its current order and its queued orders.

New units bring no extra uses of the squad's special weapon or equipment, and they arrive without the spawn shield. They have the same unit type and armor profile as the rest of the squad. They come out on the side of the ship that faces the squad, at least 10 m clear of the ship. Each one gets a spot where it can stand and no other unit is in the way. If no such spot is left within 100 m of the ship, the other members wait until room frees up. A squad that lost all its members gets no one back this way.

#### ◆ Healing by dropships

**Setting:** `dropship_heal` (the dropship part acts only with `dropship_call`)

With this setting on, your called dropships heal units, and the VABs (the command APCs of every faction) do not heal. Each second, every damaged unit of your team or an allied team within 80 m of the ship's center (180 m for aircraft) gets back 100 hit points, up to its full health. This includes infantry, vehicles and aircraft. A unit near two called dropships heals twice as fast. The game's flashing heal ray shows between the ship and each unit that it heals.

A squad that lost health in the last 3 seconds gets no heal. The healing stops when the ship is destroyed. A healed aircraft loses its smoke trail once it is back above half of its health.

If squads are selected, hold the cursor over a called dropship of your team or an allied team. A yellow ring on the ground shows the range for healing and reinforcement: 80 m for ground squads and 180 m for aircraft. If the selection holds both, both rings show. The deployable repair station also heals.

#### ◆ Dropship faction fix

**Setting:** `dropship_faction_fix`

With this setting on, 10 mission dropships that bring Order units show the Order model. They are in MISSION8, MISSION14 and W_MISSION15, and in missions M4 and M9 of Dark Conspiracy.

---

## Display and controls

#### ◆ Modern resolutions and interface scaling

**Settings:** `modern_resolution`, `resolution`, `ui_scale`

`modern_resolution` adds modern 16:9 resolutions to the game’s video menu. The menu offers only resolutions that the display supports and that are no larger than the Windows desktop.

With modern resolutions, `ui_scale` sets the scale of the menus, the in-game interface, and the cursor.

#### ◆ Middle-mouse camera control

**Settings:** `middlerotate`, `middlerotate_sensitivity`

Hold the middle mouse button in the 3D view and move the mouse to control the camera:

- Move left or right to rotate.
- Move up or down to tilt.

`middlerotate_sensitivity` sets the camera sensitivity.

#### ◆ Camera on a group

**Setting:** `groupfocus`, **on by default**.

Press a group key (1 to 0) twice quickly to center the camera on a squad of that group. A single press only selects the group. If the group has several squads, each new double press of the same key goes to the next squad of the group.

With `groupcenter` on (the default), the camera stops turning and keeps its turn and tilt. It puts the unit in the middle of the screen at its current distance, up to the farthest distance of the game's tracking camera (about 216 m). This also works on higher or lower ground. The camera then follows the squad until you scroll the camera or the squad has no units left. While it follows, turning or tilting the camera moves it in a circle around the unit, which stays in the middle of the screen. Each mouse wheel step moves the camera to the next zoom distance of the tracking camera (about 6, 22, 71, 141 or 216 m).

Set `groupcenter = off` to track the squad as a double click on a squad does. The camera then turns behind the unit and moves with it.

In every camera mode, mouse wheel up moves the camera closer, and wheel down moves it away. The zoom keys keep their direction.

#### ◆ Click to deselect

**Setting:** `clickdeselect`

Left-click empty ground to deselect all squads. Your next orders go only to the squads that you select after that.

#### ◆ Weapon range for force fire

**Setting:** none, always on.

Select squads and hold the force-fire key (attack ground). A red line on the ground around the middle of each selected squad shows how far its weapon can hit. For most units, the line is a circle at the full weapon range. Artillery reaches its full range only on ground at the height of the gun. On higher ground, its range is about 1 m shorter for each meter that the ground is above the gun. The artillery line follows the terrain and comes in where the ground rises. A force-fire order beyond the line makes the squad drive closer.

#### ◆ Large textures

**Setting:** none, always on.

You can replace the game's 3D textures with sharper copies of up to 2048 pixels per side. Put each replacement in the `data/textures` folder inside the game folder. Give it the name of the texture that it replaces, such as `NIGHTSKY.TGA`. The game uses a file in that folder in place of the texture in its archives. Save the file in the TGA format of the original texture. The sky textures are uncompressed 24-bit TGA.

During a mission, press F11 to switch at once between the original textures and the replacements, for a comparison. Each new mission starts with the replacements.

#### ◆ Screenshots

**Setting:** `screenshot`, **on by default**.

Press F12 to save the screen as a BMP file in the `screenshots` folder inside the game folder. This works in menus and during missions. The picture does not show the mod's status overlay. The path of the saved file then shows in the upper-right corner for 3 seconds. Each file name holds the date and time of the screenshot, such as `gc_2026-11-24_21-05-33.bmp`. A new screenshot never replaces an older one. Each screenshot adds a line to `gcmod.log`.

---

## Audio

#### ◆ Loop mission music

**Setting:** `music_loop`, **off by default**.

Set `music_loop = on` to keep the random music track of the mission loading screen playing during the mission. The track plays together with the ambient sound and repeats until the mission ends. `music_loop_pause` sets the silence between two plays of the track, 10 seconds by default. With 0, the track repeats without a pause.

#### ◆ AI voice volume

**Setting:** `ai_voice_slider`, **on in the supplied `gcmod.ini`**.

This setting adds an AI voice slider right below the voice slider, on the General page of the game options. The AI voice slider sets the volume of the computer announcements, such as "squad 1 taking friendly fire" or "enemy infantry destroyed". At 0, they are silent. The voice slider sets the other voices: the replies of your squads and the voices of the mission messages. While a mission message plays, the announcements are quieter.

The slider label uses the language of the game, for example "Volume voix IA" in the French version. When you accept the options, the mod saves the value in the `ai_voice_volume` line of `gcmod.ini`. The value goes from 0 to 1, and the default is 0.9, like the game's voice slider.

## Building from source

The project includes two programs that share most of their code:

- **The mod**
- **The simulator** (`build/sim.exe`), which runs pathfinding test scenarios on game maps outside the game.

The simulator calls the pathfinding and formation code from `gc.exe` and recreates the rest of the base game’s movement system. It also runs the mod’s formation movement code, allowing repeated comparisons between the original and modified behavior.

---

## Development setup

Run all commands below in **Git Bash**, from the project root.

1. **Install Ground Control from GOG or Steam.** Both editions use the same `gc.exe`.
   - The simulator looks for the game in `C:\Program Files\GOG Galaxy\Games\Ground Control` by default. Use `--exe PATH` to specify another executable.
   - `tools/decompilation/gcdis.py` uses the default Steam installation folder.
2. **Install Git for Windows** to provide Git Bash.
3. **Install Python 3** and make sure `python` works in Git Bash. To use a different Python executable, set the `PYTHON` environment variable; the build scripts use it when set.
4. **Install Capstone** for the disassembler, `tools/decompilation/gcdis.py`:

   ```bash
   pip install --target tools/decompilation/pylib capstone==5.0.9
   ```

5. **Download llvm-mingw release 20261006** from the [llvm-mingw releases page](https://github.com/mstorsjo/llvm-mingw/releases). Use `llvm-mingw-20261006-msvcrt-x86_64.zip`.
6. **Extract the toolchain** to `tools/toolchain/llvm-mingw`. The compiler should be at:

   ```text
   tools/toolchain/llvm-mingw/bin/i686-w64-mingw32-clang.exe
   ```

7. **Extract the game maps** for the simulator, replacing `<game folder>` with your installation path:

   ```bash
   python -I tools/common/sdf.py extract "<game folder>/Missions.sdf" build/sdf/Missions
   ```

   The simulator reads maps from `build/sdf/Missions` by default. Use `--maps DIR` to specify another directory.

---

## Mod

#### ◆ Build and install the mod

```bash
bash mod/build.sh
```

The build writes `wsock32.dll`, `gcmod_core.dll`, and `gcmod.ini` to `build/mod/dist`. Copy all three files into your game folder, alongside `gc.exe`. If you have customized `gcmod.ini`, transfer your settings to the new configuration file.

#### ◆ Reload the core during development

The mod has two DLLs: `wsock32.dll` is the loader, and `gcmod_core.dll` contains the features.

- **Loader updates require the game to be closed.** Windows keeps `wsock32.dll` open while the game is running.
- **Core updates can be applied while the game is running.** Replace `gcmod_core.dll`; the loader loads the new core between frames. The core rereads `gcmod.ini` each time it loads.

#### ◆ Game hooks

The loader `wsock32.dll` forwards the real wsock32 exports and patches game functions in memory when it loads. The file `gc.exe` on disk stays unchanged. A hook overwrites the first instructions of a function with a 5-byte jump (`mod/loader/patch.c`). The overwritten bytes, called the stolen bytes, must end on an instruction boundary, and their count comes from the disassembly. A trampoline runs those bytes and jumps back, so the hook can call the original function. A function that already has a hook cannot get a second one, because its first bytes are then the jump of the first hook.

The loader keeps its own hooks for the whole session. The core `gcmod_core.dll` installs its hooks through the loader (`install_core_hook`, `mod/loader/reload.c`), which removes them before the core unloads. So a new hook needs only a new core. The game functions themselves are described in [docs/game/](docs/game/README.md).

Hooks of the loader, all in `mod/loader/hooks.c`:

| Address | Game function | Stolen bytes | What the hook does |
|---|---|---|---|
| 0x4e8200 | `PathFinder::LoadGrid` | 6 | After the original: gives the core the map name; the core builds its clearance fields. |
| 0x50e7e0 | `Mover::SetMove` | 7 | After the original: gives the core the route of the squad. |
| 0x504950 | `Squad::Update` | 6 | Before the original: tells the core that the squad updates, and checks once that squads update on the frame thread. |
| 0x504510 | `Squad::~Squad` | 7 | Before the original: the core forgets the squad. The computer squad destructor (0x502950) calls it too. |
| 0x4085c4 | `CD3duContext::UpdateFrame` | 5 | Reloads the core between frames, then lets the core draw on the frame. |
| 0x4b1020 | `Ingameinterface::CalculateSquadFormationPoints` | 7 | After the original: the core rewrites the positions of a group order (`--keeporder`). |
| 0x50e5b0 | `Mover` tick (foot units and Crayven vehicles) | 7 | The core moves formation members; other units run the original. |
| 0x431cd0 | D3DX renderer constructor | 5 | Loads the core before the first screen, if none is loaded yet. |

Seen in game: squad updates and shown frames run on one thread, so a core reload between frames is safe.

Hooks of the core:

| Address | Game function | Stolen bytes | Feature (file) |
|---|---|---|---|
| 0x513f50 | hover `Mover` tick (Order and Phoenix vehicles) | 6 | formation movement (`mod/pathfinding/bridge.c`): as the loader hook of 0x50e5b0 |
| 0x4d09f0 | mouse handler of the 3D view | 7 | `--clickdeselect` (`mod/interface/ground_click.c`) |
| 0x4af660 | nearest pick | 7 | `--clickdeselect` |
| 0x4b6a80 | border rotation | 7 | `--middlerotate` (`mod/interface/middle_rotate.c`) |
| 0x4b0060 | key and joystick camera | 6 | inverted mouse wheel zoom (`mod/interface/group_focus.c`) |
| 0x4b8520 | group selection | 6 | `--groupfocus` (`mod/interface/group_focus.c`) |
| 0x4c09d0 | camera update | 6 | `--groupcenter` (`mod/interface/group_focus.c`) |
| 0x403f20 | apply function of the video menu | 6 | `modern_resolution` (`mod/interface/resolution.c`) |
| 0x463200 | entry adder of the size row | 6 | `modern_resolution` |
| 0x467cc0 | page add function | 5 | `modern_resolution` |
| 0x431eb0 | renderer slot 2 (set size) | 8 | `modern_resolution` |
| 0x431ed0 | renderer slot 3 (create context) | 6 | `ui_scale` (`mod/interface/ui_scale.c`) |
| 0x434870 | renderer slot 36 (image copy) | 5 | `ui_scale` |
| 0x4189c0 | movie frame function | 6 | `ui_scale` |
| 0x4a4d00 | `SessionClient::StopLoadingMusic` | 5 | `music_loop` (`mod/sound/music_loop.c`) |
| 0x4c3070 | `IGMessageQueue::Update` | 7 | `ai_voice_slider` (`mod/sound/ai_voice_volume.c`) |
| 0x4748f0 | builder of the General options page | 6 | `ai_voice_slider` |
| 0x462d40 | slider binding | 11 | `ai_voice_slider` |
| 0x4206f0 | options load into the menu copy | 6 | `ai_voice_slider` |
| 0x420610 | options copy-back at Accept | 6 | `ai_voice_slider` |
| 0x50ab30 | `Squad::OrderMove` | 6 | `--reverse` (`mod/gameplay/reverse_order.c`) |
| 0x505110 | `Squad::QueueMove` | 6 | `--reverse` |
| 0x510b20 | *Physics* of a mover | 6 | `--crush` (`mod/gameplay/crush.c`) |
| 0x4fb940 | speed effects of an entity | 6 | `disablehitslow` (`mod/gameplay/hit_slowdown.c`) |
| 0x4b1f10 | widget update of the interface | 7 | `dropship_call` (`mod/gameplay/dropship_call.c`) |
| 0x4d04b0 | input handler of the normal mode | 6 | `dropship_call` |
| 0x4d0f70 | event handler of the normal mode | 7 | `dropship_call` |
| 0x4c2690 | cursor update | 7 | `dropship_call` |
| 0x4efb60 | collision object constructor | 7 | `dropship_call` |
| 0x50cb70 | server dropship update | 6 | `dropship_call` (`mod/gameplay/dropship_server.c`) |
| 0x4fa0f0 | entity death | 6 | `dropship_call` (`mod/gameplay/dropship_server.c`) |
| 0x4da510 | client dropship visual update | 6 | `dropship_call` (`mod/gameplay/dropship_visual.c`) |
| 0x4bb730 | model creation of a client entity | 6 | `dropship_call` (`mod/gameplay/dropship_visual.c`) |
| 0x4b6f90 | order builder of the interface | 7 | `dropship_call` (`mod/gameplay/dropship_guard.c`): guard order on a called dropship |
| 0x504df0 | *Squad::MoveTo* | 6 | `dropship_call` (`mod/gameplay/dropship_guard.c`): guard moves out of the ship's blocked disc |
| 0x4c66b0 | `CL_Squad::SetControlledEntities` | 6 | `dropship_reinforce` (`mod/gameplay/dropship_reinforce.c`) |
| 0x50c970 | server dropship constructor | 7 | `dropship_faction_fix` (`mod/gameplay/dropship_faction.c`) |
| 0x50e100 | server healer update | 6 | `dropship_heal` (`mod/gameplay/dropship_heal.c`) |

Other patches in game memory:

- `ui_scale` replaces four entries in the vtable of the Direct3D device: `DrawPrimitive`, `DrawIndexedPrimitive`, `SetViewport` and `Clear`. The vtable is shared by every device object of its class. Seen in game: the Direct3D runtime replaced its own `DrawPrimitive` entry after the first draw, so the mod writes its entries back whenever one changes.
- The dropship call gives single objects their own copy of a vtable in the game heap. The sound emitter of a landed dropship gets a copy whose slot 5 plays no sound (0x53f4c0). The building model under a called dropship gets a copy whose draw slot only returns (0x50bb10).
- The large textures (`mod/interface/large_textures.c`) rewrite code bytes of the texture load (0x44e010): its size rounding at 0x44e092, and the 256-pixel limits at 0x44e13c and 0x44e143. The core writes the game bytes back before it unloads.
- The texture switch (`mod/interface/texture_switch.c`) replaces the `CreateFileA` entry of the gc.exe import table (0x60d124) with a function that, while the original textures are shown, reports texture files in `data/textures` as missing. The core writes the entry back before it unloads.
- `--clickdeselect` sets the console variable `leftclickmovement` (0x67773c) to 0 while the game handles a ground click, and restores it after.
- The screenshots, the squad boarding (`mod/gameplay/squad_boarding.c`) and the run-over kills at the end of a frame use no hook of their own: they run from the frame hook and call game functions directly.

---

## Simulator

#### ◆ Build and run the simulator

Build the simulator:

```bash
bash simulator/build.sh
```

Run the `ridge` scenario with coordination enabled and random seed 3:

```bash
build/sim.exe --avoid coord --seed 3 ridge
```

The simulator’s `--avoid` option accepts `original` for base-game movement, `form` for formation movement, or `coord` for formation movement with squad coordination.

#### ◆ Compare simulations

Compare two configurations across seeds 1–20 and print their average results:

```bash
python -I tools/simulator/compare.py 20 "off=--wholeparked,off" "on=" -- --avoid coord
```

This example disables `--wholeparked` in the `off` configuration and retains the defaults in the `on` configuration.

Check that two simulator builds produce identical output for the same arguments:

```bash
python -I tools/simulator/compare_builds.py OLD.exe build/sim.exe
```

#### ◆ Generate a replay page

```bash
bash simulator/replay/build_replay.sh build/replay 3 ridge
```

This generates new simulator traces and writes `build/replay/replay.html`, including an additional tab for the `ridge` scenario with seed 3.

See [docs/SWITCHES.md](docs/SWITCHES.md) for the on/off switches of the simulator and the mod.
