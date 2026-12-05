# graphics

The graphics area changes the game's 3D scene and fonts: grass, the terrain renderer and detail range, the fog of war, large textures, large fonts, heal beams, and the Direct3D hardware transform.

## Folders and files

| Path | Content |
|---|---|
| `grass/` | grass tufts around the camera: the build (`grass.c`, on worker threads), the draw, the ground data, wind, shadows, vehicle tracks, and the hidden game weeds (`game_weeds.c`) |
| `terrain/` | the terrain renderer (`terrain_renderer` setting) and the terrain detail range |
| `fog/` | the fog of war on the ground and on the minimap |
| `textures/` | 3D textures larger than 256 pixels, and the switch between the original and the mod textures |
| `fonts/hd_fonts.c` | large copies of the game fonts |
| `effects/heal_beams.c` | heal beams at half the game width |
| `hardware_transform.c` | the T&L HAL device (hardware transform) in place of the HAL device, when the graphics card has it |
| `scene_view.c` | reads the game's view planes, world-to-clip matrix, and fog and color levels at each frame for the mod's own 3D draws |

## Public header

`graphics.h` declares each feature's install, stop, and map load functions, and the functions that other areas call. The other headers are internal.

## Allowed includes

`base`, `game`, `core`, `pathfinding` (`mod/dependencies.txt`).

## Name prefixes

| Prefix | Path |
|---|---|
| `grass_` | `grass/` |
| `terrain_` | `terrain/` |
| `fog_` | `fog/` |
| `textures_` | `textures/` |
| `fonts_` | `fonts/` |
| `heal_beams_` | `effects/heal_beams.c` |
| `hardware_transform_` | `hardware_transform.c` |
| `scene_view_` | `scene_view.c` |

## Set-up and teardown

`start_core` calls each `*_install*` function, and the loader removes the hooks. Features that patch game memory outside their hooks undo the patch in a stop function before a core unload: `hardware_transform_stop`, `textures_stop_large`, `textures_stop_texture_switch`, `terrain_stop_detail_range`, and `heal_beams_stop_beam_width`. `grass_finish_build` waits for the grass jobs before the unload. At each map load, `grass_note_map_loaded`, `fog_note_map_loaded`, and `grass_note_game_weeds_map_loaded` prepare the new map.

## Threads

The next frame's grass build runs as jobs on the worker threads in `mod/pathfinding/workers.c`, when the computer has more than one logical processor. Each job fills its own slice of the vertex buffer. `grass_finish_build` waits for the jobs at the end of each shown frame, before the fog of war and the tracks change.

## Owner

Zelkin1 (GitHub)
