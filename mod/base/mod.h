// The two DLLs of the mod share these declarations: the loader (wsock32.dll, mod/loader/) and
// the reloadable core (gcsd_core.dll, the other folders). Each DLL defines both functions for its
// own use. The declarations of each mod area are in its own header, such as graphics.h.
#ifndef MOD_H
#define MOD_H

// `mod_write_log` formats one line and appends it to gcsd.log in the game folder. In the core, it
// writes nothing while the `log` setting is off.
void mod_write_log(const char *format, ...);
// `mod_get_game_folder_path` returns the folder of gc.exe, ending with a backslash, or "" when it
// is unknown.
const char *mod_get_game_folder_path(void);

#endif
