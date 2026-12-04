# Ground Control: Second Drop

**Ground Control: Second Drop** is an unofficial remaster mod for **Ground Control Anthology v1.0.1.1**. For now, it focuses on gameplay.

The mod adds formation movement, backward moves, dropship calls, new camera controls, modern resolutions and more.

## Installation

1. Download the latest release ZIP from this repository’s Releases page.
2. Extract the ZIP into your game folder, next to `gc.exe`.
3. Start the game.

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

- Squads move in formation, steer around other units, and plan their routes around other squads. 
- This results in much smoother and organic units pathfinding, that removes the need for micromanaging to avoid deadlocks in the base game.
- An infantry squad that you order into an APC walks to it in formation. (**Setting:** `formationboarding`)

## Gameplay

- You can call a dropship that heals nearby squads and brings back lost members. **Command APCs no longer heal.** (**Setting:** `dropship_reinforce`)
- While the fog of war is on, a called dropship lands only on ground that your units have explored. (**Setting:** `dropship_call_explored`)
- Hold Alt while giving a move order to make vehicles drive backward. `reverse_key` changes the key.
- When one infantry unit boards an APC, its whole squad boards.
- Infantry leaves an APC toward its move or attack target.
- Fast vehicles run over enemy infantry.
- Units under fire are no longer slowed down.
- Holding the force-fire key shows the firing range of the selected squads.
- Fog of war: ground that your units have not explored yet is drawn darker, and enemy units on it are hidden. It can also be black, and explored ground that no unit sees can be darker. (**Settings:** `fog_of_war`, `fog_of_war_gray`, `fog_of_war_gray_only`, `fog_of_war_fade`)

## Display and interface

- Adds modern 16:9 resolutions and a larger interface for them, with a separate size for the menus.
- Borderless full screen at the desktop size. (**Setting:** `borderless`)
- The game options get a fourth tab, "second drop", with a list of the mod settings (work-in-progress).
- Grass covers the ground near the camera. It sways in the wind, with gusts that sweep across it, and vehicles flatten it as they drive over it. (**Settings:** `grass` and the GRASS sliders)
- The large leafy trees and the mangroves have new detailed models that move in the wind. (**Settings:** `detailed_trees`, `tree_wind`, `tree_leaf_grass_color`)
- Higher frame rate: the graphics card places the triangles, and the mod draws the ground with far fewer draw calls. (**Setting:** `terrain_renderer`)
- The "Terrain detail" slider goes up to 1500 m.
- The heal beams are half as wide.

## Controls

- Hold the middle mouse button to turn and tilt the camera. Mouse wheel up zooms in.
- The camera zooms from 15 m to 130 m above the ground, in 3 steps of the mouse wheel. (**Setting:** `camera_zoom_range`)
- Press a group key twice to center the camera on that group and follow it, also while the group is inside an APC.
- Left-click empty ground to deselect all squads.
- The mouse wheel scrolls the menu lists.

## Audio

- Music no longer fades early in the missions, and is played on repeat with customizable frequency.
- Adds a volume slider for the computer announcements.

## Textures modding

- Put high resolution textures in the `data/textures` folder. F11 switches between original and modded textures.
- Only the loader is implemented, no re-texturing work has been done for now.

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
