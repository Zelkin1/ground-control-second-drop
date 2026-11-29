# DLL loading of gc.exe

This file covers how Windows loads `gc.exe` and the DLLs that it imports. The load order decides which DLL names a file in the game folder can replace. See [README.md](README.md) for the conventions.

## Import order and compatibility shims

Steam sets the compatibility layers `RUNASADMIN HIGHDPIAWARE` for gc.exe (`installscript.vdf`), so Windows loads the shim engine (`apphelp.dll`, `AcGenral.dll`, `AcLayers.dll`). This happens *before* the imports of gc.exe are resolved. `AcGenral.dll` imports **winmm.dll** and **version.dll** from System32, so a file with one of those names in the game folder is never used. Seen in a test: a crash dump showed that the system winmm.dll was loaded, not the one in the game folder.

The imports of the game itself are resolved after that, application directory first: `binkw32.dll`, `ijl11.dll`, `WSOCK32.DLL`, `COMCTL32`, and others. **wsock32.dll** is outside the shim dependency closure. Seen in a test: a wsock32.dll in the game folder loaded. The later dynamic loads (`dinput.dll`, `dsound.dll`, `ddraw.dll`) would also take a DLL from the game folder, but other game fixes commonly ship DLLs with those names.

* The GOG install adds a shim database (`gc.sdb`) that matches every `gc.exe` with the version 1,0,1,1 and applies the layer `WinXPSp3`, which forces elevation. A renamed copy of the game escapes it. The static import closure of the shim DLLs holds no `wsock32.dll` (`AcSpecfc` imports `ws2_32.dll`), and `wsock32.dll` is not a KnownDLL. Seen in a test: a wsock32.dll in the game folder loaded into such a renamed copy. Whether it loads under `WinXPSp3`: TODO: confirm in game.
* DirectX is loaded dynamically. The static imports include WINMM (3 functions), BINKW32 and IJL11.
