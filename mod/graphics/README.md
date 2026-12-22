# graphics

The graphics area changes the 3D scene and the fonts of the game. It changes the grass, the terrain renderer and detail range, and the fog of war. It also loads large textures and large fonts, draws the heal beams narrower, and uses the Direct3D hardware transform.

## Folders and files

| Path | Content |
|---|---|
| `grass/` | grass tufts around the camera: the build (`grass_build.cpp`, on worker threads), the draw (`grass.cpp`), the ground data, wind, shadows, vehicle tracks, and the hidden game weeds (`game_weeds.cpp`) |
| `terrain/` | the terrain renderer (`terrain_renderer` setting) and the terrain detail range |
| `fog/` | the fog of war on the ground and on the minimap |
| `textures/` | 3D textures larger than 256 pixels, and the switch between the original and the mod textures |
| `fonts/hd_fonts.cpp` | large copies of the game fonts |
| `effects/heal_beams.cpp` | heal beams at half the game width |
| `hardware_transform.cpp` | the T&L HAL device (hardware transform) in place of the HAL device, when the graphics card has it |
| `scene_view.cpp` | reads the game's view planes, world-to-clip matrix, and fog and color levels at each frame for the mod's own 3D draws |

## Public header

`graphics.h` declares each feature's install, stop, and map load functions, and the functions that other areas call. The other headers are internal.

## Allowed includes

`base`, `game`, `core`, `pathfinding` (`mod/dependencies.txt`).

## Namespaces

| Namespace | Path |
|---|---|
| `grass::` | `grass/` |
| `terrain::` | `terrain/` |
| `fog::` | `fog/` |
| `tex::` | `textures/` |
| `fonts::` | `fonts/` |
| `beams::` | `effects/heal_beams.cpp` |
| `hardware::` | `hardware_transform.cpp` |
| `scene::` | `scene_view.cpp` |

## Set-up and teardown

`start_core` calls each `install*` function, and the loader removes the hooks. Features that patch game memory outside their hooks undo the patch in a stop function before a core unload: `hardware::stop` and `tex::stopSwitch`. `core::removeAllPatches` removes the code patches of `tex::installLarge`, `terrain::installDetailRange`, and `beams::installWidth`. `grass::finishBuild` waits for the grass jobs before the unload. At each map load, the core calls `grass::noteMapLoaded` and `fog::noteMapLoaded` to prepare the new map. It also calls `grass::logHiddenWeeds`, which logs the weed props left out on the previous map.

## Threads

The next frame's grass build runs as jobs on the worker threads in `mod/pathfinding/workers.cpp`, when the computer has more than one logical processor. Each job fills its own slice of the vertex buffer. `grass::finishBuild` waits for the jobs at the end of each shown frame, before the fog of war and the tracks change.

## Owner

Zelkin1 (GitHub)
