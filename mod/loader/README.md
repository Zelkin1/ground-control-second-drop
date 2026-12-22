# loader

The loader area builds `wsock32.dll`. The game loads it in place of the Windows DLL of the same name, and the loader passes every Windows socket call on to the real DLL. It installs the few game hooks that pass game events to the core, and it loads `gcsd_core.dll` again each time the core file changes. While the `debug_mode` setting is on, it loads the debug core `gcsd_core_debug.dll` instead. Features go into the core, because the core reloads while the game runs and the loader does not.

## Files

| File | Content |
|---|---|
| `proxy.cpp` | `DllMain`, and the load of the real `wsock32.dll` |
| `mod.cpp` | `mod::start`, the log file `gcsd.log`, and the game folder path |
| `exe_check.cpp` | the gc.exe build check (`exe_check` setting), and `loader::isSettingOn`, which reads an on-off setting of the loader |
| `patch.cpp` | `loader::installHook` and `loader::removeHook`: the 5-byte jump hooks and their trampolines. `loader::installHook` refuses, with a log line, a function that already starts with a jump, such as one that another hook patched |
| `hooks.cpp` | the loader's game hooks; they call the `CoreApi_` functions of the loaded core |
| `reload.cpp` | the core load, unload, and reload, and the choice between the core and the debug core (`debug_mode` setting) |

`loader.h` declares the functions that these files share. No other area includes it.

## Allowed includes

`base`, `game` (`mod/dependencies.txt`).

## Namespaces

- `loader::`: the functions of `loader.h`
- `mod::`: `mod::start` and `mod::writeLog` in `mod.cpp`

## Set-up and teardown

`mod::start` runs once, from `DllMain`. It opens the log, checks the gc.exe build, prepares the core reloads (`loader::prepareCoreReloads`), and installs the loader hooks (`loader::installGameHooks`). The loader stays loaded until the game exits.

Before each core unload, `reload.cpp` calls the core's `stopCore`, removes every hook that the core installed through `CoreHost_.installGameHook` (at most 128), unloads the core, and destroys the core heap.

## Threads

The area starts no threads. The loader watches the game folder with a change notification and checks the notification at each frame.

## Owner

Zelkin1 (GitHub)
