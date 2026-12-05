#ifndef LOADER_H
#define LOADER_H

// The functions that the loader files (wsock32.dll, mod/loader/) share.

#include <stdbool.h>
#include <stdint.h>

#include "core_api.h"

// `mod_start` opens the log, prepares core reloads, and installs the loader hooks. `DllMain` of
// wsock32.dll calls it once, when the game loads the DLL.
void mod_start(void);
// `mod_write_log_line` appends `line` to the log as is; the core writes its log lines through it.
void mod_write_log_line(const char *line);
// `loader_install_hook` redirects the game function at `address` to `hook` with a 5-byte jump.
// `stolen_length` is the byte count of whole instructions that the jump overwrites, from 5 to
// 16. Returns a trampoline that calls the original function, or NULL on failure.
void *loader_install_hook(uintptr_t address, int stolen_length, const void *hook);
// `loader_remove_hook` puts back the bytes that `loader_install_hook` overwrote and frees
// `trampoline`. Returns false when the code memory cannot be made writable.
bool loader_remove_hook(uintptr_t address, void *trampoline, int stolen_length);
// `loader_install_game_hooks` installs the loader hooks that forward game events to the core.
// Returns false at the first hook that fails; the hooks after it are then missing.
bool loader_install_game_hooks(void);
// `loader_prepare_core_reloads` sets the paths of the core DLL and its loaded copy, and watches
// the game folder for changes.
void loader_prepare_core_reloads(void);
// `loader_update_core` loads the core again when its file changed; the frame hook calls it each
// frame.
void loader_update_core(void);
// `loader_get_core` returns the functions of the loaded core, or NULL while no core is loaded.
const CoreApi *loader_get_core(void);
// `loader_remember_map_name` keeps the name of the last loaded map. A newly loaded core receives
// it.
void loader_remember_map_name(const char *map_name);
// `loader_check_game_build` compares the gc.exe build timestamp with the build that the mod was
// made for, and writes one log line for another build. It returns false only for another build
// while the `exe_check` line of gcsd_settings.ini is `true`; the loader then installs no hooks,
// and the game runs without the mod. `exe_check` is off by default, and
// `loader_check_game_build` then returns true.
bool loader_check_game_build(void);

#endif
