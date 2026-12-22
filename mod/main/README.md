# main

The main area starts and stops `gcsd_core.dll`, and it holds the settings table and the code that reads and writes the settings file. It is the only area that may include every feature area.

## Files

| File | Content |
|---|---|
| `core.cpp` | `start_core`, the export that the loader calls after each core load: it reads the settings, installs the hooks of each feature in a fixed order, and returns the `CoreApi_` functions. `stopCore` runs before each unload. The file also defines the core side of `mod::writeLog`, and the HUD text of each frame. |
| `settings.cpp` | `settings::rows`, the table with one row per setting: name, type, default, limits, when it takes effect, the label on the "second drop" options tab, and the help text of `docs/SWITCHES.md` |
| `config.cpp` | reads, applies, and writes `gcsd_settings.ini` |

The area has no public header: `mod/core/settings.h` declares the settings functions, and `mod/base/core_api.h` declares `start_core`.

## Allowed includes

`base`, `game`, `core`, `pathfinding`, `interface`, `graphics`, `gameplay`, `sound` (`mod/dependencies.txt`).

## Namespaces

- `settings::`: the functions of `settings.cpp` and `config.cpp`
- `mod::`: `mod::writeLog` and `mod::getGameFolderPath` of `core.cpp`

## Settings file

The game options menu writes `gcsd_settings.ini`. Each save adds the line `settings_version = 1` (`settingsVersion` in `config.cpp`) when the file lacks it. A file without the line counts as version 1. A newer version is logged, and the known settings are still read.

The build generates `docs/SWITCHES.md` from `settings::rows` with `tools/mod/write_switches_doc.cpp`. This tool also rejects two rows with the same name. Change the table, not the generated file.

The rows at the end of the table have no control on the options tab. Other menus write the lines of the final four rows: the video menu (`resolution.cpp`), the scale sliders (`ui_scale.cpp`), and the AI voice slider (`ai_voice_volume.cpp`).

A value from `gcsd_settings.ini` takes effect when the core loads. The `applyTime` field of a row tells when a value changed on the options tab takes effect:

- `ACCEPT`: when the player clicks Accept.
- `MISSION_START`: at the next map load. The movement settings use it, because a change during a formation could meet state that the code set up under the previous value. TODO: confirm whether a change at once is safe.
- The settings of the other gameplay, sound, and dropship features also use `MISSION_START`. These features install their hooks at each core load and read the setting at each call. TODO: confirm why they do not take effect at Accept.

## Set-up and teardown

`start_core` calls the install function of each area, and `stopCore` calls the matching stop functions. The loader then removes all hooks of the core.

## Threads

The area starts no threads. `stopCore` stops the worker threads of `mod/pathfinding/workers.cpp` before the unload.

## Owner

Zelkin1 (GitHub)
