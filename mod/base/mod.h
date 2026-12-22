// The two DLLs of the mod share these declarations: the loader (wsock32.dll, mod/loader/) and
// the reloadable core (gcsd_core.dll, the other folders). Each DLL defines `mod::writeLog` for its
// own use, and only the core defines `mod::getGameFolderPath`. The declarations of each mod area
// are in its own header, such as graphics.h.
#pragma once

namespace mod {

// `mod::writeLog` formats one line and appends it to gcsd.log in the game folder. In the core, it
// writes nothing while the `log` setting is off.
[[gnu::format(printf, 1, 2)]] void writeLog(const char *format, ...);

// `mod::getGameFolderPath` returns the folder of gc.exe, ending with a backslash, or "" when it
// is unknown.
const char *getGameFolderPath();

}
