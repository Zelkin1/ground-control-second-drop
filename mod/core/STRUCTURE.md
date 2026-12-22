# Structure of core/

The [map of mod/](../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp             -- core::getHeap (passed to the loader as getCoreHeap) --> heap.cpp
each debug core file -- the UBSan handlers and __libcpp_verbose_abort, through the compiler checks --> debug_checks.cpp
core.cpp             -- game_tex::installHooks --> game_textures.cpp
core.cpp             -- core::removeAllPatches --> code_patch.cpp
core.cpp             -- settings::load, settings::getConfig --> config.cpp
core.cpp             -- overlay::installHook, overlay::queueHudText, overlay::startFrame --> overlay.cpp
core.cpp             -- prof::add, prof::stop, prof::updateFrame --> profiler.cpp
dropship_call.cpp    -- overlay::queueBadgeText --> overlay.cpp
fog_of_war.cpp       -- prof::add, prof::markSceneStart --> profiler.cpp
ai_voice_volume.cpp  -- settings::getConfig, settings::findDefaultNumber, settings::saveNumberLine --> config.cpp
dropship_call.cpp, dropship_heal.cpp, dropship_visual.cpp -- settings::getConfig --> config.cpp
fog_minimap.cpp, fog_of_war.cpp, game_weeds.cpp, grass.cpp -- settings::getConfig --> config.cpp
group_focus.cpp, hit_slowdown.cpp, music_loop.cpp         -- settings::getConfig --> config.cpp
reverse_order.cpp, terrain_renderer.cpp                   -- settings::getConfig --> config.cpp
mod_options.cpp      -- settings::applyValue, settings::findIndex, settings::saveLine --> config.cpp
resolution.cpp       -- settings::getConfig, settings::saveLine --> config.cpp
ui_scale.cpp         -- settings::getConfig, settings::findDefaultNumber, settings::saveNumberLine --> config.cpp
force_fire_ring.cpp  -- game_tex::getOrLoad --> game_textures.cpp
grass.cpp            -- game_tex::getOrLoad --> game_textures.cpp
grass.cpp            -- prof::add --> profiler.cpp
grass_build.cpp      -- prof::add, prof::addTotals --> profiler.cpp
grass_draw.cpp       -- prof::addTotals --> profiler.cpp
grass_draw.cpp       -- scale::drawPrescaledIndexedPrimitive --> screen_scale.cpp
hd_fonts.cpp         -- game_tex::isGenerationCurrent, game_tex::readGeneration --> game_textures.cpp
hd_fonts.cpp         -- scale::getScaling --> screen_scale.cpp
heal_beams.cpp, large_textures.cpp, resolution.cpp, terrain_detail.cpp -- core::installPatches --> code_patch.cpp
resolution.cpp       -- scale::readScreenSize --> screen_scale.cpp
scene_view.cpp       -- scale::getScaling, scale::keepDeviceHooks, scale::setPrescaledViewport --> screen_scale.cpp
screenshot.cpp       -- overlay::queueHudText --> overlay.cpp
terrain_renderer.cpp -- prof::add --> profiler.cpp
ui_scale.cpp         -- scale::getScaling, scale::isInGameScreen, scale::patchDevice, scale::setGameSize,
                        scale::stopScaling, scale::unpatchDevice --> screen_scale.cpp

Calls between the files:
screen_scale.cpp -- prof::add --> profiler.cpp

Calls out of the folder:
config.cpp       -- api::getGameFolderPath --> core.cpp (main)

Variables shared between the files and with other folders:
  settings::rows, rowCount (settings.cpp in main), read by config.cpp
Includes between the files:
  code_patch.cpp includes core.h
  config.cpp includes core_api.h, settings.h
  game_textures.cpp includes game_textures.h
  heap.cpp includes core.h
  overlay.cpp includes overlay.h
  profiler.cpp includes profiler.h, directx_vtables.h
  screen_scale.cpp includes profiler.h, screen_scale.h, directx_vtables.h
```

## code_patch.cpp: writes and removes the code patches over gc.exe instructions

```
installPatches: InstalledPatchTables, InstalledTableCount -- writeLog (mod.h)
  |-- getPatchCode
  `-- removePatches -- getPatchCode, writeLog (mod.h)
removeAllPatches: InstalledPatchTables, InstalledTableCount
  `-- removePatches
```

## config.cpp: holds the settings, and reads and writes the settings file

```
getConfig: Config
findIndex
findDefaultNumber -- findIndex
applyValue: Config -- getField (settings.h)
  |-- applyResolution, applyOnOff, applyChoice -- writeLog (mod.h)
  `-- applyScaleFactor, applyWholeNumber, applyFloat -- writeLog (mod.h), readNumber, readWholeNumber (text.h)
load: Config -- applyValue, findIndex, getGameFolderPath (core.cpp), writeLog (mod.h), splitSettingLine (text.h),
  |             and the noteValue callback (noteOptionValue, mod_options.cpp)
  |-- applyDefaults(Config) -- applyValue
  `-- checkSettingsVersion(Config) -- writeLog (mod.h), readWholeNumber (text.h)
saveLine -- getGameFolderPath (core.cpp), writeLog (mod.h), splitSettingLine (text.h)
  `-- replaceConfigFile
saveNumberLine -- saveLine
```

## debug_checks.cpp: logs the failed runtime checks of the debug core

```
__ubsan_handle_type_mismatch_v1, __ubsan_handle_out_of_bounds, and the other 10 UBSan handlers, called by the compiler checks
  `-- logFinding -- writeLog (mod.h)
__ubsan_handle_builtin_unreachable
  `-- logFinding
__libcpp_verbose_abort, called by the libc++ checks -- writeLog (mod.h)
```

## game_textures.cpp: fixes the texture removal, and stores the textures of mod features

```
hookDestroyTexture: Orig
  `-- removeTextureInOrder
hookDeleteAllTextures: Orig, TextureGeneration
installHooks: Orig -- writeLog (mod.h)
getOrLoad: TextureGeneration -- isGenerationCurrent, loadGameTexture (gc_markers.cpp)
readGeneration: TextureGeneration
isGenerationCurrent: Orig, TextureGeneration
```

## heap.cpp: replaces the C allocator of the core with a private heap

```
getHeap: CoreHeap
malloc: CoreHeap
  `-- getOrCreateHeap(CoreHeap)
calloc: CoreHeap
  `-- getOrCreateHeap(CoreHeap)
realloc: CoreHeap -- malloc
free: CoreHeap
```

## overlay.cpp: draws mod text, and measures the frame rate

```
hookDraw2dItems: Overlay, BadgeBox, Orig
  |-- findTextFont
  |-- queueHudRows(Overlay)
  |     |-- fitTextWidth
  |     `-- queueText -- setImageColor
  `-- queueBadge(Overlay, BadgeBox)
        `-- queueText
startFrame: Overlay
queueHudText: Overlay
queueBadgeText: Overlay, BadgeBox
installHook: Orig -- writeLog (mod.h)
```

## profiler.cpp: sums and logs the time of marked frame sections

```
hookFlip: VtableHooks, Orig, Profiler
  `-- notePresentEnd(Profiler) -- add
hookBlt: VtableHooks, Orig, Profiler
  `-- notePresentEnd(Profiler)
hookBeginScene: Orig -- add
hookEndScene: Orig -- add
add: Profiler, SectionsTimes
addTotals: Profiler, SectionsTimes
markSceneStart: Profiler, SectionsTimes
isTestWindow: Profiler
stop: VtableHooks, Orig, Profiler, SectionsTimes
  `-- restoreSceneEntries(VtableHooks, Orig)
updateFrame: VtableHooks, Orig, Profiler, SectionsTimes -- stop
  |-- noteFrame(Profiler, SectionsTimes)
  |     |-- logWindow -- isTestWindow, writeLog (mod.h)
  |     `-- clearWindowTotals
  |-- rewriteSceneHooks(VtableHooks, Orig)
  |     `-- restoreSceneEntries
  `-- installPresentHooks(VtableHooks, Orig) -- writeLog (mod.h)
```

## screen_scale.cpp: stretches the scaled game screen to the screen pixels

```
hookDrawPrimitive: Orig, ScreenScaling, ScaledVertexCopy -- keepDeviceHooks, add (profiler.cpp)
  `-- scaleScreenVertices(ScreenScaling, ScaledVertexCopy)
        `-- getVertexSize
hookDrawIndexedPrimitive: Orig, ScreenScaling, ScaledVertexCopy -- keepDeviceHooks, add (profiler.cpp)
  `-- scaleScreenVertices(ScreenScaling, ScaledVertexCopy)
hookSetViewport: Orig, ScreenScaling -- isInGameScreen, keepDeviceHooks
hookClear: Orig, ScreenScaling -- keepDeviceHooks, isInGameScreen, add (profiler.cpp)
getScaling: ScreenScaling
readScreenSize: ScreenScaling
setGameSize: ScreenScaling
isInGameScreen: ScreenScaling
drawPrescaledIndexedPrimitive: Orig, PatchedVtable -- keepDeviceHooks, add (profiler.cpp)
setPrescaledViewport: Orig, PatchedVtable -- keepDeviceHooks
keepDeviceHooks: Orig, PatchedVtable
  `-- writeDeviceHooks(PatchedVtable, Orig) -- copyVtable
stopScaling: ScreenScaling
unpatchDevice: Orig, PatchedVtable, ScreenScaling -- writeLog (mod.h)
  `-- copyVtable(PatchedVtable)
patchDevice: Orig, PatchedVtable, ScreenScaling -- unpatchDevice, writeLog (mod.h)
  `-- writeDeviceHooks(Orig)
```

## directx_vtables.h: the vtable slots and method types of DirectX 7

```
getVtable
```

## settings.h: the settings types and the functions of the settings table

```
getField
```
