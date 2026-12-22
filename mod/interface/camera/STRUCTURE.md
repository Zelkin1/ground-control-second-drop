# Structure of interface/camera/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp -- focus::installHook, focus::noteMapLoaded --> group_focus.cpp
core.cpp -- middle_rotate::installHook, middle_rotate::noteFrame --> middle_rotate.cpp

Calls between the files: none.
Variables shared between the files and with other folders: none.
Includes between the files: none.
```

## group_focus.cpp: centers the camera on a group at a double press of its key, and sets the zoom levels

```
hookCameraUpdate: CameraFollow, Orig -- findIngameInterface (gc_sessions.h)
  `-- updateFollow(CameraFollow)
        |-- stopFollow -- writeLog (mod.h)
        |-- isCameraMovedElsewhere
        |-- findSquad
        |-- findFocusEntityId
        |-- getViewTilt
        `-- moveCamera
hookSelectGroup: CameraFollow, GroupPresses, Orig
  `-- focusGroupSquad(GroupPresses, CameraFollow) -- writeLog (mod.h)
        |-- listGroupSquads
        |     `-- findSquad
        |-- findFocusEntityId
        `-- startFollow
              |-- stopCameraMotion
              |-- getViewTilt
              |-- measureViewDist
              |-- getMaxViewDist
              `-- moveCamera
hookCameraKeys: Orig -- getConfig (config.cpp)
  `-- applyZoomLevels
installHook: Orig -- writeLog (mod.h)
noteMapLoaded: CameraFollow
```

## middle_rotate.cpp: turns the camera while the middle mouse button is held

```
hookBorderRotation: ButtonHold
  |-- isMiddleButtonDown
  `-- turnCamera
noteFrame: ButtonHold
installHook -- writeLog (mod.h)
```
