# loader

The loader area builds `wsock32.dll`. The game loads it in place of the Windows DLL of the same name, and the loader passes every Windows socket call on to the real DLL. It installs the few game hooks that pass game events to the core, and it loads `gcsd_core.dll` again each time the core file changes. Features go into the core; the loader changes only when the loader-core interface needs it.

## Files

| File | Content |
|---|---|
| `proxy.c` | `DllMain`, and the load of the real `wsock32.dll` |
| `mod.c` | `mod_start`, the log file `gcsd.log`, and the game folder path |
| `exe_check.c` | the gc.exe build check (`exe_check` setting) |
| `patch.c` | `loader_install_hook` and `loader_remove_hook`: the 5-byte jump hooks and their trampolines |
| `hooks.c` | the loader's game hooks; they call the `CoreApi` functions of the loaded core |
| `reload.c` | the core load, unload, and reload |

`loader.h` declares the functions that these files share. No other area includes it.

## Allowed includes

`base`, `game` (`mod/dependencies.txt`).

## Name prefixes

- `loader_`: the functions of `loader.h`
- `mod_`: `mod_start`, `mod_write_log`, `mod_write_log_line`, and `mod_get_game_folder_path` in `mod.c`

## Set-up and teardown

`mod_start` runs once, from `DllMain`. It opens the log, checks the gc.exe build, prepares the core reloads (`loader_prepare_core_reloads`), and installs the loader hooks (`loader_install_game_hooks`). The loader stays loaded until the game exits.

Before each core unload, `reload.c` calls the core's `stop_core`, removes every hook that the core installed through `CoreHost.install_hook` (at most 128), unloads the core, and destroys the core heap.

## Threads

The area starts no threads. The loader watches the game folder with a change notification and checks the notification at each frame.

## Owner

Zelkin1 (GitHub)
