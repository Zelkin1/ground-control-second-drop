# Structure of sound/

The [map of mod/](../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, and the names in parentheses right after a call are the file variables that it passes to a helper. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp         -- music::installHook                                  --> music_loop.cpp
core.cpp         -- voice::installHook                                  --> ai_voice_volume.cpp
mod_options.cpp -- getVolume, applyVolume, makeSliderLabel (through options::ModSlider_) --> ai_voice_volume.cpp

Calls between the files: none.
Variables shared between the files and with other folders: none.
Includes between the files: both files include the folder header sound.h.
```

## ai_voice_volume.cpp: gives the AI voice announcements their own volume and options slider

```
installHook: AiVoiceVolume, Orig -- installTypedHook (core_api.h), getConfig, findDefaultNumber (config.cpp),
                                    registerSlider (mod_options.cpp), writeLog (mod.h)
hookUpdateAnnouncements: AiVoiceVolume, Orig -- readVoiceVolume, writeVoiceVolume (gc_sound.h)
  `-- findAnnouncementVolume(AiVoiceVolume)
makeSliderLabel -- containsIgnoringCase (text.h)
getVolume: AiVoiceVolume
applyVolume: AiVoiceVolume -- saveNumberLine (config.cpp)
```

## music_loop.cpp: repeats the ambient music track after a pause

```
installHook: Orig -- installTypedHook (core_api.h), writeLog (mod.h)
hookStopLoadingMusic: Orig, StreamState -- getConfig (config.cpp), copyStreamVolume, writeLog (mod.h)
  |-- isAmbientTrack -- findFolderLength (text.h)
  `-- repeatAfterPause(StreamState) -- writeLog (mod.h)
```
