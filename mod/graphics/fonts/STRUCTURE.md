# Structure of graphics/fonts/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp     -- fonts::installHooks      --> hd_fonts.cpp

Calls into other folders:
hd_fonts.cpp -- fog::drawImageWithCover  --> fog_minimap.cpp
hd_fonts.cpp -- tex::isOriginalMode      --> texture_switch.cpp
hd_fonts.cpp -- game_tex::isGenerationCurrent, game_tex::readGeneration --> game_textures.cpp
hd_fonts.cpp -- scale::getScaling        --> screen_scale.cpp

Variables shared with other folders: none.
```

## hd_fonts.cpp: draws the game fonts from large images

```
installHooks: Orig -- installTypedHook (core_api.h), writeLog (mod.h)
hookLoadFont: Orig, Fonts, FontCount
  `-- addHdFont(Fonts, FontCount) -- readGeneration (game_textures.cpp), writeLog (mod.h)
        |-- makeHdFileName -- findFolderLength (text.h)
        |-- findNamedEntry -- findFolderLength (text.h)
        `-- isHdSizeMatching
hookDrawImage: Orig, Fonts, FontCount -- isGenerationCurrent (game_textures.cpp), isOriginalMode (texture_switch.cpp),
               drawImageWithCover (fog_minimap.cpp), getScaling (screen_scale.cpp)
```
