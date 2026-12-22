# Structure of loader/

The [map of mod/](../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder: none.

Calls between the files:
exe_check.cpp -- mod::writeLog --> mod.cpp
hooks.cpp     -- mod::writeLog --> mod.cpp
hooks.cpp     -- loader::installHook --> patch.cpp
hooks.cpp     -- loader::getCore, loader::updateCore --> reload.cpp
mod.cpp       -- loader::checkGameBuild --> exe_check.cpp
mod.cpp       -- loader::installGameHooks --> hooks.cpp
mod.cpp       -- loader::prepareCoreReloads --> reload.cpp
patch.cpp     -- mod::writeLog --> mod.cpp
proxy.cpp     -- mod::start --> mod.cpp
reload.cpp    -- mod::writeLog --> mod.cpp
reload.cpp    -- loader::installHook, loader::removeHook --> patch.cpp
reload.cpp    -- loader::isSettingOn --> exe_check.cpp

Variables shared between the files and with other folders:
  RealExportAddresses (proxy.cpp), read by the export stubs of proxy_exports.S, which tools/mod/gen_proxy.py writes
Includes between the files:
  exe_check.cpp includes loader.h
  hooks.cpp includes loader.h
  mod.cpp includes loader.h
  patch.cpp includes loader.h
  proxy.cpp includes loader.h
  reload.cpp includes loader.h
```

## exe_check.cpp: checks at start-up that gc.exe is the build of the mod addresses, and reads the loader settings

```
checkGameBuild -- isSettingOn, writeLog (mod.cpp)
  `-- readExeTimestamp
isSettingOn -- splitSettingLine (text.h)
```

## hooks.cpp: holds the game hooks of the loader, which forward each event to the core

```
hookUpdateFrame: FrameThreadId, MapName, Orig -- getCore, updateCore (reload.cpp)
hookCreateRenderer: MapName, Orig -- getCore, updateCore (reload.cpp)
hookSquadDestructor: Orig -- getCore (reload.cpp)
hookSquadUpdate: FrameThreadId, IsThreadChecked, Orig -- getCore (reload.cpp)
  `-- checkGameThread(FrameThreadId, IsThreadChecked) -- writeLog (mod.cpp)
hookMoverTick: Orig -- getCore (reload.cpp)
hookSetMove: Orig -- getCore (reload.cpp)
hookLoadGrid: MapName, Orig -- getCore (reload.cpp)
hookGroupPositions: Orig -- getCore (reload.cpp)
installGameHooks: Orig -- installTypedHook (core_api.h), installHook (patch.cpp), writeLog (mod.cpp)
```

## mod.cpp: starts the loader and writes the log file

```
writeLog: KeptLines, LogLineCount, LogPath, NextKeptLineIndex, LogFile
  `-- rewriteLog(LogFile, LogPath, KeptLines, NextKeptLineIndex)
start: GameFolderPath, LogPath, LogFile -- writeLog, checkGameBuild (exe_check.cpp), installGameHooks (hooks.cpp),
       prepareCoreReloads (reload.cpp)
  `-- findGameFolder
```

## patch.cpp: installs function hooks by patching code in memory

```
installHook -- writeLog (mod.cpp)
  `-- writeJump
removeHook
```

## proxy.cpp: is the entry point of the loader, a proxy of wsock32.dll

```
DllMain: RealExportAddresses -- start (mod.cpp)
  `-- loadRealDll(RealExportAddresses)
```

## reload.cpp: loads the core DLL, and loads it again when its file changes

```
writeLogLine -- writeLog (mod.cpp)
installCoreHook: InstalledHooks, LoadedCore -- installHook (patch.cpp), writeLog (mod.cpp)
prepareCoreReloads: CoreHost, CorePath, DebugCorePath, SettingsPath, FolderChangeNotification, LoadedCorePath -- installCoreHook,
                    writeLogLine, writeLog (mod.cpp)
getCore: LoadedCore
updateCore: CoreHost, InstalledHooks, CorePath, DebugCorePath, SettingsPath, FolderChangeNotification, IsChangePending,
            IsDebugCoreChosen, LoadedCore, LoadedCorePath, TriedWriteTime, ReadSettingsWriteTime -- isSettingOn (exe_check.cpp),
            writeLog (mod.cpp)
  |-- readWriteTime(SettingsPath, CorePath or DebugCorePath)
  |-- readCompleteWriteTime(CorePath or DebugCorePath)
  |-- unloadCore(LoadedCore, InstalledHooks) -- writeLog (mod.cpp)
  |     `-- removeCoreHooks -- removeHook (patch.cpp), writeLog (mod.cpp)
  `-- loadCore(CorePath or DebugCorePath, LoadedCorePath, CoreHost, LoadedCore, InstalledHooks) -- writeLog (mod.cpp)
        `-- removeCoreHooks
```
