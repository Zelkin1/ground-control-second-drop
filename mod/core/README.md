# core

The core area holds the services that the `gcsd_core.dll` features share besides the hooks: the writes over gc.exe code, the core heap, the HUD text and badges, the frame profiler, the screen scale for screen-space vertices, and the settings with the settings file. `debug_checks.cpp` holds the handlers of the runtime checks in the debug core, `gcsd_core_debug.dll`, which write each failed check to `gcsd.log`. It compiles to nothing in `gcsd_core.dll`.

## Public headers

| Header | Content |
|---|---|
| `core.h` | `core::getHeap` returns the private heap for all core allocations. `core::installPatches` writes a table of code patches over gc.exe code after it checks the original bytes, and `core::removeAllPatches` writes the original bytes of all tables back before a core unload. |
| `overlay.h` | HUD text and badge text, drawn over the frame in the game's bitmap font at the next 2D item draw, and the frame rate counter |
| `game_textures.h` | `game_tex::getOrLoad` returns a game texture that it stores, and loads it again after the game deletes all textures, and `game_tex::installHooks` keeps the game's texture array in name order when a texture is destroyed |
| `directx_vtables.h` | the vtable slots of the DirectX 7 methods that the hooks replace or read, `directx::getVtable`, which returns the vtable of a COM object, and the full level of a `D3DCOLOR` channel |
| `profiler.h` | the frame profiler that the `profiler` setting turns on: the timed sections and the update at each shown frame |
| `screen_scale.h` | the factors that convert game screen coordinates to screen pixels (`scale::getScaling`), the screen size (`scale::readScreenSize`), and the device vtable patch that stretches screen-space vertices |
| `settings.h` | `settings::ModConfig_`, the `settings::Setting_` row format, the settings table, and the functions for the settings and the settings file. `settings::getConfig` returns the settings, which only `config.cpp` can write. `mod/main/settings.cpp` defines the table, and `config.cpp` defines the functions. |

## Allowed includes

`base`, `game` (`mod/dependencies.txt`).

## Namespaces

- `core::`: `core.h`, `heap.cpp`, `code_patch.cpp`
- `directx::`: `directx_vtables.h`
- `game_tex::`: `game_textures.h`
- `overlay::`: `overlay.h`
- `prof::`: `profiler.h`
- `scale::`: `screen_scale.h`
- `settings::`: `settings.h`, `config.cpp`

## Settings file

The game options menu writes `gcsd_settings.ini`. Each save adds the line `settings_version = 1` (`settingsVersion` in `config.cpp`) when the file lacks it. A file without the line counts as version 1. A newer version is logged, and the known settings are still read.

## Set-up and teardown

| Set-up | Teardown |
|---|---|
| `overlay::installHook` hooks the 2D item draw | the loader removes the hook |
| `game_tex::installHooks` hooks the texture destructor and the deletion of all textures | the loader removes the hooks |
| `prof::updateFrame` hooks the present and scene methods while the profiler is on | `prof::stop` removes these vtable hooks |
| `core::installPatches` records each table of code patches | `core::removeAllPatches` |
| `scale::patchDevice` patches the device vtable | `scale::unpatchDevice` |

## Threads

The area starts no threads.

## Owner

Zelkin1 (GitHub)
