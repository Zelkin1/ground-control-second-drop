# Ground Control: Second Drop

**Ground Control: Second Drop** is an unofficial remaster mod for **Ground Control Anthology v1.0.1.1**. For now, it focuses on gameplay.

The mod adds formation movement, backward moves, dropship calls, new camera controls, modern resolutions and more.

## Installation

1. Download the latest release ZIP from this repository’s Releases page.
2. Extract the ZIP into your game folder, next to `gc.exe`. It holds:
   - `wsock32.dll`
   - `gcsd_core.dll`
   - `data/dialogs/OPTIONS_MOD.TXT`, `OPTIONS_MOD_OND.TXT` and `OPTIONS_MOD_PX.TXT`, the "second drop" tab of the game options
   - `data/textures/gfx/gcsd_second_drop_logo.tga`, the logo of the title screen
3. Start the game.

The mod loads when the game starts. It writes a log to `gcsd.log` in the game folder. You change its settings in the game options, and the mod saves them in `gcsd_settings.ini` in the game folder. The mod does not read the `gcmod.ini` of older versions. You can delete it with the other files of older versions: `gcmod_core.dll`, `gcmod.log` and `data/textures/gfx/gcmod_second_drop_logo.tga`.

## In-game shortcuts

| Shortcut | Action |
| --- | --- |
| **F10** | Show or hide the status overlay in the upper-right corner. |
| **F11** | Switch between the original and the replacement textures. |
| **F12** | Save a screenshot. |
| **Alt + move order** | Make vehicles drive backward. |
| **Hold middle mouse button** | Turn and tilt the camera. |
| **Double press a group key (1 to 0)** | Center the camera on a squad of that group. |

## Features and configuration

Each feature below names its setting. The "second drop" tab of the game options, after the Controls tab, has one control for each setting. A check box turns a feature on or off, and off keeps the original game. Accept saves the changed settings in `gcsd_settings.ini`, and Reset on that tab sets the defaults again. The scale and AI voice sliders are on the General tab, and the screen size is in the Video tab.

A setting applies at one of these times:

- Settings marked with `*` on the tab apply at the next start of the game.
- The movement and coordination settings apply at the next mission start. A change during a mission does not change the current mission.
- The sliders of the General tab and the screen size apply when you click Accept.

| Setting | Default | On the tab | Applies |
|---|---|---|---|
| `smoothroute`, `smoothdriving`, `orca`, `squadscoordination`, `fullsearch`, `setupthreads`, `squadboarding` | `true` | check boxes under MOVEMENT | next mission |
| `ignorebehind` | `true` | check box under MOVEMENT | next mission |
| `crush`, `disablehitslow` | `true` | check boxes under MOVEMENT | next game start |
| `reverse_key` | `alt` | Alt, Ctrl or Shift | next game start |
| `neuralpathing` | `false` | check box (not in the game yet) | next game start |
| `music_loop` | `false` | check box under SOUND | next game start |
| `music_loop_pause` | 10 | slider, 0 to 60 s | next game start |
| `dropship_reinforce` | `true` | check box under DROPSHIPS | next game start |
| `ui_scale`, `menu_scale` | 1.5, 2.25 | sliders on the General tab | Accept |
| `ai_voice_volume` | 0.9 | slider on the General tab | Accept |
| `resolution` | `off` | written by the Video tab | Accept |

## Pathfinding

#### ◆ Formation movement

**Setting:** none, always on.

Squads move in formation, steer around other units, and plan their routes around other squads. Faster squads overtake slower ones.

---

## Gameplay

#### ◆ Reverse movement

**Setting:** none, always on.

Hold Alt while giving a move order to make vehicles drive backward. `reverse_key` changes the key.

#### ◆ Whole-squad boarding

**Setting:** `squadboarding`

When one infantry unit boards an APC, its whole squad boards.

#### ◆ APC exit side

**Setting:** none, always on.

Infantry leaves an APC toward its move or attack target, 45 degrees to one side.

#### ◆ Infantry crushing

**Setting:** `crush`

Fast vehicles run over enemy infantry.

#### ◆ No hit slowdown

**Setting:** `disablehitslow`

Units under fire keep their speed.

#### ◆ Dropship call

**Setting:** `dropship_reinforce`

Once your dropships have dropped their units, you can call an empty dropship to land where you choose.

#### ◆ Reinforcement and healing at a called dropship

**Setting:** `dropship_reinforce`, the same setting as the dropship call.

A called dropship brings back the lost members of nearby squads and heals nearby units. Command APCs no longer heal.

#### ◆ Dropship faction fix

**Setting:** none, always on.

Dropships that bring Order units show the Order model.

---

## Display and controls

#### ◆ Modern resolutions and interface scaling

**Settings:** `resolution`, `ui_scale`, `menu_scale`. The modern sizes are always on.

Adds modern 16:9 resolutions and a larger interface for them, with a separate size for the menus.

#### ◆ Middle-mouse camera control

**Setting:** none, always on.

Hold the middle mouse button to turn and tilt the camera. Mouse wheel up zooms in.

#### ◆ Camera on a group

**Setting:** none, always on.

Press a group key twice to center the camera on that group and follow it.

#### ◆ Click to deselect

**Setting:** none, always on.

Left-click empty ground to deselect all squads.

#### ◆ Slider values

**Setting:** none, always on.

Each slider in the game options shows its position, from 0 to 100. The sliders on the "second drop" tab show their value, such as `0.5 ms` or `10 s`.

#### ◆ Mod options tab

**Setting:** none, always on.

The game options get a fourth tab, "second drop", with a scrolling list of the mod settings. For now, the tab is a text label without a tab image. The labels are in French when the game is French, and in English otherwise.

#### ◆ Title screen

**Setting:** none, always on.

The title screen shows the Second Drop logo above the planet, and the mod version after the game version. When you open another menu page, the logo does not fade out; it disappears with the planet. The planet and the turning stars of the menus run at 0.3 times their speed; the camera flight of the solo and multiplayer menus keeps its speed.

#### ◆ Weapon range for force fire

**Setting:** none, always on.

Holding the force-fire key shows how far the selected squads can hit.

#### ◆ Large textures

**Setting:** none, always on.

Sharper replacement textures in the `data/textures` folder replace the game's textures. F11 switches between the original and the replacement textures.

#### ◆ Large interface font

**Setting:** none, always on while the interface is scaled.

A game font with an installed large image, 4 times the size of the game font, draws its letters from that image, so they stay sharp at a larger interface scale. The mod ships no large font images for now, so the game fonts show. F11 shows the game fonts for comparison. The menu fonts load at the game start, and the interface font at each mission start.

#### ◆ Screenshots

**Setting:** none, always on.

F12 saves a screenshot in the `screenshots` folder.

---

## Audio

#### ◆ Loop mission music

**Setting:** `music_loop`

The loading-screen music keeps playing during the mission.

#### ◆ AI voice volume

**Setting:** none, always on. The slider saves its value as `ai_voice_volume`.

Adds a volume slider for the computer announcements.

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

The build writes `wsock32.dll` and `gcsd_core.dll` to `build/mod/dist`, and copies the files of `mod/assets` there: the title screen logo in `data/textures/gfx`, and the dialog files of the "second drop" tab in `data/dialogs`. Copy the contents of `build/mod/dist` into your game folder, alongside `gc.exe`. The mod ships no settings file, so an install keeps your `gcsd_settings.ini`. The game reads a dialog file correctly only with CR LF line ends, and `.gitattributes` keeps these line ends in `mod/assets/data/dialogs`.

`python -I tools/mod/make_logo.py` draws the logo again into `mod/assets` (it needs Pillow and the Windows font Bahnschrift).

The large interface font is made from game art, so the repository does not hold it. To make it, upscale the 4x preview of a game font to any size with the same aspect ratio, keeping its transparency, then run `python -I tools/mod/make_hd_font.py FONT_PATH IMAGE`. FONT_PATH is the font path in the game archives, such as `gfx/ingameinterface/_crayven/font/font_igui.tga` or `gfx/font/font_mui_white.tga`. The tool needs NumPy and Pillow, and reads the game font from the game archives. It moves each glyph of the upscaled image onto the box of the game glyph, since upscalers can shift glyphs by a few pixels, and reports the glyphs that match weakly. It writes the large image, 4 times the game font size, below `build/hd_font/data` as `gcsd_hd_<font file name>`, and a preview below `build/hd_font/preview`. Upscaled images kept in `mod/fonts/` stay out of git. The build does not ship the large images; to try one, copy it from `build/hd_font/data` into the `data` folder of the game. Before each release, set `RELEASE_VERSION` in `mod/interface/title_screen.c` to the release number; the title screen shows it.

#### ◆ Reload the core during development

The mod has two DLLs: `wsock32.dll` is the loader, and `gcsd_core.dll` contains the features.

- **Loader updates require the game to be closed.** Windows keeps `wsock32.dll` open while the game is running.
- **Core updates can be applied while the game is running.** Replace `gcsd_core.dll`; the loader loads the new core between frames. The core reads `gcsd_settings.ini` again each time it loads.

#### ◆ Game hooks

The loader `wsock32.dll` forwards the real wsock32 exports and patches game functions in memory when it loads. The file `gc.exe` on disk stays unchanged. A hook overwrites the first instructions of a function with a 5-byte jump (`mod/loader/patch.c`). The overwritten bytes, called the stolen bytes, must end on an instruction boundary, and their count comes from the disassembly. A trampoline runs those bytes and jumps back, so the hook can call the original function. A function that already has a hook cannot get a second one, because its first bytes are then the jump of the first hook.

The loader keeps its own hooks for the whole session. The core `gcsd_core.dll` installs its hooks through the loader (`install_core_hook`, `mod/loader/reload.c`), which removes them before the core unloads. So a new hook needs only a new core. The game functions themselves are described in [docs/game/](docs/game/README.md).

Hooks of the loader, all in `mod/loader/hooks.c`:

| Address | Game function | Stolen bytes | What the hook does |
|---|---|---|---|
| 0x4e8200 | `PathFinder::LoadGrid` | 6 | After the original: gives the core the map name; the core builds its clearance fields. |
| 0x50e7e0 | `Mover::SetMove` | 7 | After the original: gives the core the route of the squad. |
| 0x504950 | `Squad::Update` | 6 | Before the original: tells the core that the squad updates, and checks once that squads update on the frame thread. |
| 0x504510 | `Squad::~Squad` | 7 | Before the original: the core forgets the squad. The computer squad destructor (0x502950) calls it too. |
| 0x4085c4 | `CD3duContext::UpdateFrame` | 5 | Reloads the core between frames, then lets the core draw on the frame. |
| 0x4b1020 | `Ingameinterface::CalculateSquadFormationPoints` | 7 | After the original: the core rewrites the positions of a group order (keeps the squad order, always on). |
| 0x50e5b0 | `Mover` tick (foot units and Crayven vehicles) | 7 | The core moves formation members; other units run the original. |
| 0x431cd0 | D3DX renderer constructor | 5 | Loads the core before the first screen, if none is loaded yet. |

Seen in game: squad updates and shown frames run on one thread, so a core reload between frames is safe.

Hooks of the core:

| Address | Game function | Stolen bytes | Feature (file) |
|---|---|---|---|
| 0x513f50 | hover `Mover` tick (Order and Phoenix vehicles) | 6 | formation movement (`mod/pathfinding/bridge.c`): as the loader hook of 0x50e5b0 |
| 0x4d09f0 | mouse handler of the 3D view | 7 | click to deselect (`mod/interface/ground_click.c`), always on |
| 0x4af660 | nearest pick | 7 | click to deselect |
| 0x4b6a80 | border rotation | 7 | middle-mouse camera control (`mod/interface/middle_rotate.c`), always on |
| 0x4b0060 | key and joystick camera | 6 | inverted mouse wheel zoom (`mod/interface/group_focus.c`) |
| 0x4b8520 | group selection | 6 | camera on a group (`mod/interface/group_focus.c`), always on |
| 0x4c09d0 | camera update | 6 | camera on a group: follow of the squad |
| 0x403f20 | apply function of the video menu | 6 | modern resolutions (`mod/interface/resolution.c`), always on |
| 0x463200 | entry adder of the size row | 6 | modern resolutions |
| 0x467cc0 | page add function | 5 | modern resolutions |
| 0x431eb0 | renderer slot 2 (set size) | 8 | modern resolutions |
| 0x431ed0 | renderer slot 3 (create context) | 6 | `ui_scale` (`mod/interface/ui_scale.c`) |
| 0x434870 | renderer slot 36 (image copy) | 5 | `ui_scale` |
| 0x4189c0 | movie frame function | 6 | `ui_scale` |
| 0x4a0dd0 | `CL_Session::Init` | 7 | `menu_scale` (`mod/interface/ui_scale.c`): mission scale before the in-game interface is built |
| 0x4a0640 | client session destructor | 7 | `menu_scale`: menu scale after a mission |
| 0x459bc0 | `Management::NewChangeDialogFunc` | 7 | `menu_scale`: menu scale while the options window shows during a mission |
| 0x456150 | menu manager update | 6 | `menu_scale`: mission scale again once the options window has faded out |
| 0x462c10 | option slider draw | 6 | slider numbers (`mod/interface/options_page.c`), always on |
| 0x4574a0 | menu dialog parser | 7 | title screen logo (`mod/interface/title_screen.c`), and the "second drop" options tab and its page (`mod/interface/mod_options.c`), always on |
| 0x47f080 | version line handler of the start page | 7 | title screen mod version, always on |
| 0x46abe0 | text widget setter | 7 | title screen mod version (changes the text only during the version line handler) |
| 0x49d340 | 3D movie update | 6 | slow menu movies (`mod/interface/title_screen.c`), always on |
| 0x49da70 | 3D movie draw | 9 | slow menu movies |
| 0x49e230 | 3D movie load | 7 | slow menu movies |
| 0x4697a0 | movie widget draw | 9 | menu 3D movies show from the start of the page fade-in (`mod/interface/title_screen.c`), always on |
| 0x46c030 | picture widget draw | 6 | title screen logo stays opaque during the page fade-out (`mod/interface/title_screen.c`), always on |
| 0x4a4d00 | `SessionClient::StopLoadingMusic` | 5 | `music_loop` (`mod/sound/music_loop.c`) |
| 0x4c3070 | `IGMessageQueue::Update` | 7 | AI voice volume (`mod/sound/ai_voice_volume.c`), always on |
| 0x4748f0 | builder of the General options page | 6 | AI voice volume |
| 0x462d40 | slider binding | 11 | AI voice volume |
| 0x4206f0 | options load into the menu copy | 6 | AI voice volume, scale sliders, "second drop" options tab |
| 0x420610 | options copy-back at Accept | 6 | AI voice volume, scale sliders, "second drop" options tab |
| 0x50ab30 | `Squad::OrderMove` | 6 | reverse movement (`mod/gameplay/reverse_order.c`), always on |
| 0x505110 | `Squad::QueueMove` | 6 | reverse movement |
| 0x510b20 | *Physics* of a mover | 6 | `--crush` (`mod/gameplay/crush.c`) |
| 0x4fb940 | speed effects of an entity | 6 | `disablehitslow` (`mod/gameplay/hit_slowdown.c`) |
| 0x4b1f10 | widget update of the interface | 7 | dropship call, `dropship_reinforce` (`mod/gameplay/dropship_call.c`) |
| 0x4d04b0 | input handler of the normal mode | 6 | dropship call |
| 0x4d0f70 | event handler of the normal mode | 7 | dropship call |
| 0x4c2690 | cursor update | 7 | dropship call, and the force-fire range rings (always on) |
| 0x4efb60 | collision object constructor | 7 | dropship call |
| 0x50cb70 | server dropship update | 6 | dropship call (`mod/gameplay/dropship_server.c`) |
| 0x4fa0f0 | entity death | 6 | dropship call (`mod/gameplay/dropship_server.c`) |
| 0x4da510 | client dropship visual update | 6 | dropship call (`mod/gameplay/dropship_visual.c`) |
| 0x4bb730 | model creation of a client entity | 6 | dropship call (`mod/gameplay/dropship_visual.c`) |
| 0x4a3ea0 | `CL_Session::EntityDeath` | 7 | dropship call (`mod/gameplay/dropship_visual.c`): no wreck for a destroyed called dropship |
| 0x4b6f90 | order builder of the interface | 7 | dropship call (`mod/gameplay/dropship_guard.c`): guard order on a called dropship |
| 0x504df0 | *Squad::MoveTo* | 6 | dropship call (`mod/gameplay/dropship_guard.c`): guard moves out of the ship's blocked disc |
| 0x4c66b0 | `CL_Squad::SetControlledEntities` | 6 | `dropship_reinforce` (`mod/gameplay/dropship_reinforce.c`) |
| 0x50c970 | server dropship constructor | 7 | dropship faction fix (`mod/gameplay/dropship_faction.c`), always on |
| 0x50e100 | server healer update | 6 | `dropship_reinforce` (`mod/gameplay/dropship_heal.c`) |
| 0x5063a0 | squad unload from an APC | 6 | APC exit side (`mod/gameplay/apc_exit.c`), always on |
| 0x5056d0 | attack order of a squad | 5 | APC exit side: the attack target of the unload |
| 0x4e8760 | `PathFinder::Update` | 7 | squad route search budget of 180 expansions per frame (`mod/gameplay/search_budget.c`), always on |
| 0x434630 | renderer slot 35 (2D item draw) | 5 | mod HUD text and dropship call badge, drawn with the in-game font as 2D items (`mod/core/overlay.c`) |
| 0x431ac0 | `VSpace2D::LoadV2D_Font` | 7 | large interface font (`mod/interface/hd_fonts.c`): loads the large image next to the font file |
| 0x434ab0 | renderer slot 40 (2D image draw) | 8 | large interface font: draws the glyphs from the large image |

Other patches in game memory:

- `ui_scale` replaces four entries in the vtable of the Direct3D device: `DrawPrimitive`, `DrawIndexedPrimitive`, `SetViewport` and `Clear`. The vtable is shared by every device object of its class. Seen in game: the Direct3D runtime replaced its own `DrawPrimitive` entry after the first draw, so the mod writes its entries back whenever one changes.
- The dropship call gives single objects their own copy of a vtable in the game heap. The sound emitter of a landed dropship gets a copy whose slot 5 plays no sound (0x53f4c0). The building model under a called dropship gets a copy whose draw slot only returns (0x50bb10).
- The large textures (`mod/interface/large_textures.c`) rewrite code bytes of the texture load (0x44e010): its size rounding at 0x44e092, and the 256-pixel limits at 0x44e13c and 0x44e143. The core writes the game bytes back before it unloads.
- The texture switch (`mod/interface/texture_switch.c`) replaces the `CreateFileA` entry of the gc.exe import table (0x60d124) with a function that, while the original textures are shown, reports texture files in `data/textures` as missing. The core writes the entry back before it unloads.
- Click to deselect sets the console variable `leftclickmovement` (0x67773c) to 0 while the game handles a ground click, and restores it after.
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
python -I tools/simulator/compare.py 20 "off=--smoothroute,false" "on=" -- --avoid coord
```

This example turns off `--smoothroute` in the `off` configuration and keeps the defaults in the `on` configuration. A switch takes the value `true` or `false`.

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
