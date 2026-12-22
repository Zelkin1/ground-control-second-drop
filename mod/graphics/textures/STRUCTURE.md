# Structure of graphics/textures/

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp     -- tex::installLarge, tex::stopLarge --> large_textures.cpp
core.cpp     -- tex::installSwitch, tex::noteSwitchFrame, tex::stopSwitch --> texture_switch.cpp
hd_fonts.cpp -- tex::isOriginalMode --> texture_switch.cpp

Calls between the files: none.
Variables shared between the files and with other folders: none.
Includes between the files: none.
```

## large_textures.cpp: raises the size limits of the 3D texture load

```
installLarge: IsPatched -- installPatches (code_patch.cpp), writeLog (mod.h)
stopLarge: IsPatched -- removePatches (code_patch.cpp)
```

## texture_switch.cpp: switches between the game textures and the replacement textures

```
hookCreateFile: Orig, TextureSwitch
  |-- isTexturePath
  `-- isModTexture -- findFolderLength (text.h)
isOriginalMode: TextureSwitch
installSwitch: Orig, TextureSwitch -- writeLog (mod.h)
stopSwitch: Orig, TextureSwitch
noteSwitchFrame: TextureSwitch -- isNewPress (keyboard.h), writeLog (mod.h)
  |-- fillReplacedNames(TextureSwitch) -- writeLog (mod.h)
  `-- reloadReplacedTextures(TextureSwitch)
        |-- isReplacedTexture -- findFolderLength (text.h)
        `-- reloadTexture
```
