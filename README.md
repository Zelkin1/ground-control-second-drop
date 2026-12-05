# Ground Control: Second Drop

**Ground Control: Second Drop** is an unofficial remaster mod for **Ground Control Anthology v1.0.1.1**.

The mod adds formation movement, backward moves, dropship calls, new camera controls, modern resolutions, improved graphics, and more.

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
| **R** | The selected squads retreat to the nearest dropship for reinforcements |

## Pathfinding

- Squads move in formation, steer around other units, and plan their routes around other squads. 
- This results in much smoother and organic units pathfinding, that removes the need for micromanaging to avoid deadlocks in the base game.

## Gameplay

- You can call a dropship that heals nearby squads and brings back lost members. **Command APCs no longer heal.**
- Hold Alt while giving a move order to make vehicles drive backward.
- When one infantry unit boards an APC, its whole squad boards.
- Infantry leaves an APC toward its move or attack target.
- Fast vehicles run over enemy infantry.
- Units under fire are no longer slowed down.
- Holding the force-fire key shows the firing range of selected artillery squads.
- Fog of war, scouts are finally good to something!
- The trees that the maps place can be removed, and the mod can fill the map with new trees, in woods with empty plains between them.

## Display and interface

- Adds modern 16:9 resolutions with UI scaling.
- Borderless full screen at the desktop size.
- The mod settings are in a dedicated "second drop" tab.

## Graphics
- Grass now covers the ground. It sways in the wind, with gusts that sweep across it, and vehicles flatten it as they drive over it.
- A dropship that lands or takes off blows the grass outward, up to 120 m around it.
- The large leafy trees and the mangroves have new detailed models that move in the wind.
- Higher frame rate: the graphics card places the triangles, and the mod draws the ground with far fewer draw calls.
- The "Terrain detail" slider goes up to 1500 m.

## Controls

- Hold the middle mouse button to turn and tilt the camera. Mouse wheel up zooms in.
- The camera zooms from 15 m to 130 m above the ground, in 3 steps of the mouse wheel.
- Press a group key twice to center the camera on that group and follow it, also while the group is inside an APC.
- Left-click empty ground to deselect all squads.
- The mouse wheel scrolls the menu lists.

## Audio

- Music no longer fades early in the missions, and is played on repeat with customizable frequency.
- Adds a volume slider for the computer announcements.

## Textures modding

- Put high resolution textures in the `data/textures` folder. F11 switches between original and modded textures.
- Only the loader is implemented, no re-texturing work has been done for now.

## Diagnostics

- The mod can write frame times to `gcsd.log` in the game folder: every 5 seconds of a mission, the mean and the longest time of each frame and of each marked drawing or update step. (**Setting:** `profiler`)
- The mod was made for one build of `gc.exe`. With another build, it writes a line to `gcsd.log`. When `exe_check` is on, it then installs none of its changes, and the game runs as the original. The setting takes effect at the next game start. (**Setting:** `exe_check`)

## Building from source

The project includes two programs that share most of their code:

- **The mod**
- **The simulator** (`build/sim.exe`), which runs pathfinding test scenarios on game maps outside the game.

The simulator calls the pathfinding and formation code from `gc.exe` and recreates the rest of the base game’s movement system. It also runs the mod’s formation movement code, allowing repeated comparisons between the original and modified behavior.

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) describes the source folders, the include rules between them, the start and stop order of the mod, the threads, the time budgets, and the lint checks. Each source folder has a `README.md` with its details. [docs/GLOSSARY.md](docs/GLOSSARY.md) defines the project terms, and [CHANGELOG.md](CHANGELOG.md) lists the changes in each release.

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

Each mod setting is one row of the settings table in `mod/main/settings.c`. The build writes [docs/SWITCHES.md](docs/SWITCHES.md) from this table, so change the table, not that file. The loader and the core of one build must be used together: each one refuses the other when their interface versions differ.

#### ◆ Tests and checks

These commands need no game files:

```bash
bash tests/run_tests.sh
python -I tools/list_markers.py
python -I tools/check_format.py
python -I tools/check_lint.py
```

`tests/run_tests.sh` builds and runs the unit tests. They check the pathfinding solvers, the motion prediction, the settings parser, the vector and fast math helpers, and the grass random number and noise functions. `tools/list_markers.py` lists the `TODO`, `FIXME`, `STALE` and "temporary" notes by folder. `tools/check_format.py` checks the C files against `.clang-format`, and `--fix` formats them. `tools/check_lint.py` runs the clang-tidy checks listed in `.clang-tidy`; it needs a mod build first. On GitHub, `.github/workflows/build.yml` checks the format, builds the mod, runs the lint check, builds the simulator, and runs the unit tests at each push.

The build scripts and the test script print their run time; [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#budgets) gives the time budgets.

This command checks each hook of the mod against your `gc.exe`: the stolen byte count must end at an instruction end, and the stolen bytes must hold no relative jump or call.

```bash
python -I tools/mod/check_hooks.py
```

To make a release:

1. Add a section for the new version to [CHANGELOG.md](CHANGELOG.md).
2. Create the version tag, such as `v1.5`. The build takes the version number from it.
3. Run all checks, with the `sim.exe` of the last release for the simulator comparison and the speed benchmark:

   ```bash
   bash tools/check_release.sh LAST_RELEASE_SIM.exe
   ```

   The script builds the mod from scratch. When all checks pass, it saves the PDB symbol files and the build log in `releases/<version>`. Keep that folder: a crash report from that release can only be traced with these files. Git ignores the folder.
4. Zip the contents of `build/mod/dist`, and publish the zip in a GitHub release, with the changelog section as its notes.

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

See [docs/SWITCHES.md](docs/SWITCHES.md) for the on/off switches of the simulator and the mod, and [docs/SIMULATOR_SWITCHES.md](docs/SIMULATOR_SWITCHES.md) for the switches that act only in the simulator. [docs/ARCHIVE.md](docs/ARCHIVE.md) lists the features that were taken out of the mod, and how to get their code back.
