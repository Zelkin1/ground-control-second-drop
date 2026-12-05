# core

The core area holds the services that the `gcsd_core.dll` features share besides the hooks: the writes over gc.exe code, the core heap, the HUD text and badges, the frame profiler, the screen scale for screen-space vertices, and the settings table types.

## Public headers

| Header | Content |
|---|---|
| `core.h` | `core_get_heap` returns the private heap for all core allocations, and `core_write_game_code` copies bytes over gc.exe code |
| `overlay.h` | HUD text and badge text, drawn over the frame in the game's bitmap font at the next 2D item draw, and the frame rate counter |
| `game_textures.h` | `game_textures_get` returns a game texture that it keeps until the game deletes all textures, and `game_textures_install_hooks` keeps the game's texture array in name order when a texture is destroyed |
| `frame_dc.h` | GDI access to the render buffer of the frame that the game is about to show |
| `profiler.h` | the frame profiler that the `profiler` setting turns on: the timed sections, the clock, and the update at each shown frame |
| `screen_scale.h` | the factors that convert game screen coordinates to screen pixels, and the device vtable patch that stretches screen-space vertices |
| `settings.h` | `ModConfig`, the `Setting` row format, and the functions for the settings table and the settings file. `mod/main/settings.c` and `mod/main/config.c` define them. |

## Allowed includes

`base`, `game` (`mod/dependencies.txt`).

## Name prefixes

- `core_`: `core.h`, `heap.c`, `code_patch.c`
- `game_textures_`: `game_textures.h`
- `overlay_`: `overlay.h`, `frame_dc.h`
- `profiler_`: `profiler.h`
- `screen_scale_`: `screen_scale.h`
- `settings_`: `settings.h`

## Set-up and teardown

| Set-up | Teardown |
|---|---|
| `overlay_install_hook` hooks the 2D item draw | the loader removes the hook |
| `game_textures_install_hooks` hooks the texture destructor and the deletion of all textures | the loader removes the hooks |
| `profiler_update_frame` hooks the present and scene methods while the profiler is on | `profiler_stop` removes these vtable hooks |
| `screen_scale_patch_device` patches the device vtable | `screen_scale_unpatch_device` |

## Threads

The area starts no threads.

## Owner

Zelkin1 (GitHub)
