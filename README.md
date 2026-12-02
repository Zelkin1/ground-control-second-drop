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
| **Double press a group key** | Center the camera on a squad of that group. |

## Pathfinding

#### ◆ Formation movement

Squads move in formation, steer around other units, and plan their routes around other squads. Faster squads overtake slower ones.

## Gameplay

#### ◆ Reinforcement and healing at a called dropship

You can call a dropship that heals nearby squads and brings back lost members. **Command APCs no longer heal.** (**Setting:** `dropship_reinforce`)

#### ◆ Reverse movement

Hold Alt while giving a move order to make vehicles drive backward. `reverse_key` changes the key.

#### ◆ Infantry behavior

When one infantry unit boards an APC, its whole squad boards.
Infantry leaves an APC toward its move or attack target.

Fast vehicles run over enemy infantry.

#### ◆ No hit slowdown

Units under fire are no longer slowed down.

#### ◆ Weapon range for force fire

Holding the force-fire key shows the firing range of the selected squads.

## Display and interface

#### ◆ Modern resolutions and interface scaling

Adds modern 16:9 resolutions and a larger interface for them, with a separate size for the menus.

#### ◆ Mod options tab (Still work-in-progress)

The game options get a fourth tab, "second drop", with a list of the mod settings.

## Controls

Hold the middle mouse button to turn and tilt the camera. Mouse wheel up zooms in.

Press a group key twice to center the camera on that group and follow it.

Left-click empty ground to deselect all squads.

#### ◆ Large textures

Sharper replacement textures in the `data/textures` folder replace the game's textures. F11 switches between the original and the replacement textures.

## Audio

The loading-screen music keeps playing during the mission.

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

The build writes `wsock32.dll` and `gcsd_core.dll` to `build/mod/dist`, and copies the files of `mod/assets` there: the title screen logo in `data/textures/gfx`, and the dialog files of the "second drop" tab in `data/dialogs`. Copy the contents of `build/mod/dist` into your game folder, alongside `gc.exe`.
`python -I tools/mod/make_logo.py` draws the logo again into `mod/assets` (it needs Pillow and the Windows font Bahnschrift).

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
