# Structure of graphics/

The [map of mod/](../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp             -- hardware::install, hardware::stop --> hardware_transform.cpp
fog_minimap.cpp      -- scene::findDevice, scene::restoreRenderStates, scene::restoreStageStates, scene::setRenderStates,
                        scene::setStageStates --> scene_view.cpp
grass.cpp            -- scene::findClipPoint, scene::findDevice, scene::read --> scene_view.cpp
grass_build.cpp      -- scene::findDistance, scene::isBoxVisible --> scene_view.cpp
grass_draw.cpp       -- scene::restoreRenderStates, scene::restoreStageStates, scene::restoreTransformStates, scene::setRenderStates,
                        scene::setStageStates, scene::setTransformStates --> scene_view.cpp
grass_ground.cpp     -- scene::findCloudLightFraction --> scene_view.h
grass_tuft.cpp       -- scene::findClipPoint --> scene_view.cpp
grass_tuft.cpp       -- scene::findFogColor --> scene_view.h
terrain_renderer.cpp -- scene::findClipPoint, scene::readScreenProjection, scene::restoreTransformStates, scene::setTransformStates --> scene_view.cpp
terrain_renderer.cpp -- scene::findCloudLightFraction, scene::findFogColor --> scene_view.h

Calls between the files: none.
Variables shared between the files and with other folders: none.
Includes between the files:
  hardware_transform.cpp includes graphics.h
  scene_view.cpp includes scene_view.h
```

## hardware_transform.cpp: moves the vertex transform to the graphics card

```
hookCreateDevice: Orig -- writeLog (mod.h)
noteDevice
install: Orig, CreateDeviceEntry -- writeLog (mod.h)
  |-- createDirect3d
  |-- logGpu -- writeLog (mod.h)
  |     `-- findVendorName
  |-- hasTransformDevice -- noteDevice, writeLog (mod.h)
  `-- hookDeviceCreation(Orig) -- writeLog (mod.h)
stop: Orig, CreateDeviceEntry
```

## scene_view.cpp: reads the game view, and finds and sets up the Direct3D device

```
readScreenProjection -- getScaling (screen_scale.cpp)
read -- readScreenProjection
  `-- findCameraPos
        |-- findDeterminant
        `-- solveCoordinate
              `-- findDeterminant
findDistance
findClipPoint
isBoxVisible
findDevice
setTransformStates -- setPrescaledViewport (screen_scale.cpp)
  `-- buildProjection
restoreTransformStates -- keepDeviceHooks, setPrescaledViewport (screen_scale.cpp)
setRenderStates
restoreRenderStates
setStageStates
restoreStageStates
```

## scene_view.h: the view of the 3D scene shared by the graphics files

```
findFogColor
findCloudLightFraction -- findCloudLevel (gc_drawing.h)
```
