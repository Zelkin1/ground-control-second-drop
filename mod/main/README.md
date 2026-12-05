# main

The main area starts and stops `gcsd_core.dll`, and it holds the settings table and the code that reads and writes the settings file. It is the only area that may include every feature area.

## Files

| File | Content |
|---|---|
| `core.c` | `start_core`, the export that the loader calls after each core load: it reads the settings, installs the hooks of each feature in a fixed order, and returns the `CoreApi` functions. `stop_core` runs before each unload. The file also defines the core side of `mod_write_log`, and the HUD text of each frame. |
| `settings.c` | `SETTINGS`, the table with one row per setting: name, type, default, limits, when it takes effect, the label on the "second drop" options tab, and the help text of `docs/SWITCHES.md` |
| `config.c` | reads, applies, and writes `gcsd_settings.ini` |

The area has no public header: `mod/core/settings.h` declares the settings functions, and `mod/base/core_api.h` declares `start_core`.

## Allowed includes

`base`, `game`, `core`, `pathfinding`, `interface`, `graphics`, `gameplay`, `sound` (`mod/dependencies.txt`).

## Name prefixes

- `settings_`: the functions of `settings.c` and `config.c`
- `mod_`: `mod_write_log` and `mod_get_game_folder_path` of `core.c`

## Settings file

The game options menu writes `gcsd_settings.ini`. Each save adds the line `settings_version = 1` (`SETTINGS_VERSION` in `config.c`) when the file lacks it. A file without the line counts as version 1. A newer version is logged, and the known settings are still read.

The build generates `docs/SWITCHES.md` from `SETTINGS` with `tools/mod/write_switches_doc.c`. This tool also rejects two rows with the same name. Change the table, not the generated file.

## Set-up and teardown

`start_core` calls the install function of each area, and `stop_core` calls the matching stop functions. The loader then removes all hooks of the core.

## Threads

The area starts no threads. `stop_core` stops the worker threads of `mod/pathfinding/workers.c` before the unload.

## Owner

Zelkin1 (GitHub)
