# Structure of graphics/effects/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp -- beams::installWidth --> heal_beams.cpp

Calls between the files: none.
Variables shared between the files and with other folders: none.
Includes between the files: none.
```

## heal_beams.cpp: draws the heal beams at half the game width

```
installWidth -- installPatches (code_patch.cpp), writeLog (mod.h)
```
