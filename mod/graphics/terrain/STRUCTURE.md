# Structure of graphics/terrain/

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp -- terrain::installDetailRange, terrain::stopDetailRange --> terrain_detail.cpp
core.cpp -- terrain::installRenderer --> terrain_renderer.cpp

Calls between the files: none.
Variables shared between the files and with other folders: none.
Includes between the files: none.
```

## terrain_detail.cpp: raises the upper end of the terrain detail slider

```
installDetailRange: IsPatched -- installPatches (code_patch.cpp), writeLog (mod.h)
stopDetailRange: IsPatched -- removePatches (code_patch.cpp)
```

## terrain_renderer.cpp: draws the visible terrain Tiles at full detail

```
hookTileDraw: Orig, TerrainDraw, Tiles
hookWalk: Orig, RendererConfig, TerrainDraw, TileVertices, Tiles -- add (profiler.cpp)
  |-- findUsableDevice(RendererConfig)
  `-- drawCollectedTiles(TerrainDraw, Tiles, TileVertices) -- readScreenProjection, restoreTransformStates,
        |                                                      setTransformStates (scene_view.cpp)
        |-- logDeviceCaps -- writeLog (mod.h)
        |-- readFrameInputs
        |-- sortTilesByTexture
        `-- drawTileGroup -- writeLog (mod.h), add (profiler.cpp)
              |-- buildTileVertices -- findClipPoint (scene_view.cpp), findFogColor (scene_view.h)
              |     `-- findVertexColor -- findCloudLightFraction (scene_view.h)
              `-- buildTileIndices
installRenderer: Orig, RendererConfig -- installTypedHook (core_api.h), writeLog (mod.h)
```
