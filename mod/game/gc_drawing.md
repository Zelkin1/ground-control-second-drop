# gc_drawing.h

The addresses below are functions and data of gc.exe for the 3D and 2D drawing, the textures, and the menus, found by reverse engineering it and described in docs/game/drawing.md. Each `*StolenBytes` count is the length of the first whole instructions of its function. A hook copies these instructions into its trampoline.

- `loadMenuOptionsAddress`, `loadMenuOptionsStolenBytes`: The copy constructor and the Back button pass 0 to the menu options load (thiscall: menu copy, byte flag; `ret 4`), and the Reset button passes 1. The menu options save (thiscall: menu copy) runs only at Accept.
- `saveMenuOptionsAddress`
- `saveMenuOptionsStolenBytes`

- `LoadMenuOptionsFunction`
- `SaveMenuOptionsFunction`

- Menu copy fields: the voice and effects volumes of the General page sliders. The French label of the voice slider, "Volume voix", holds `frenchVoiceKeyword`:
  - `menuVoiceVolume`
  - `menuEffectsVolume`
  - `frenchVoiceKeyword`
- `drawLitModelsAddress`, `drawLitModelsStolenBytes`: The scene draw (0x42ad50) first draws the static models of the settings list `+0x8f8` through the lit model draw, each with the point lights that reach it. It then draws the animated props and the entity models through the scene model draw. Both draws are cdecl with the view.
- `sceneModelDrawAddress`
- `sceneModelDrawStolenBytes`

- `DrawModelListFunction`

- `loadTextureAddress`: The texture loader (cdecl: game string pointer, five flags) returns an already loaded texture of the same name, and loads the file only when no such texture is loaded.
- `textureArrayAddress`: `Texture::GetTexture` (0x429980) finds loaded textures with a binary search in a pointer array sorted by name. The globals hold the array pointer and the entry count. The texture destructor (thiscall: texture) removes the texture from that array, and the deletion of all textures (no arguments) runs at a renderer reset, such as a mission load.
- `textureCountAddress`
- `destroyTextureAddress`
- `destroyTextureStolenBytes`
- `deleteAllTexturesAddress`
- `deleteAllTexturesStolenBytes`

- `LoadTextureFunction`
- `DestroyTextureFunction`
- `DeleteAllTexturesFunction`

- `gc::readTextureArray` returns the game's texture array, sorted by name.

- `gc::getTextureCountSlot` returns the address of the entry count of the texture array.

- `drawTextAddress`: 2D drawing and fonts (docs/game/drawing.md, "Interface layout and 2D drawing" and "Fonts"). The renderer slots are slots of the D3DX renderer vtable. Font text draw (x and y pointers, text, alpha).
- `textWidthAddress`: Returns the width that the text draw would cover.
- `setImageAlphaAddress`: Sets the alpha of an image.
- `queueImageAddress`: Queues one 2D image item, in the image color.
- `loadFontAddress`, `loadFontStolenBytes`: `VSpace2D::LoadV2D_Font` (cdecl: file name).
- `draw2dItemsAddress`, `draw2dItemsStolenBytes`: Renderer slot 35 draws the queued 2D items at the end of each frame, then empties their lists.
- `blitImageAddress`, `blitImageStolenBytes`: Renderer slot 36 copies an image from a texture surface to the render target.
- `polygonDrawAddress`, `polygonDrawStolenBytes`: Renderer slot 37 copies the clipped polygon vertices and draws them as one triangle fan (docs/game/drawing.md, "Polygon pipeline").
- `drawImageAddress`, `drawImageStolenBytes`: Renderer slot 40 draws one 2D image item (thiscall: 2D image item).

- `Renderer_`: Declared here for `DrawPolygonFunction`; gc_screen.h defines it.

- `DrawTextFunction`
- `TextWidthFunction`
- `SetImageAlphaFunction`
- `QueueImageFunction`
- `LoadFontFunction`
- `Draw2dItemsFunction`
- `BlitImageFunction`
- `DrawPolygonFunction`
- `DrawImageFunction`

- `alphaFromImage`: Alpha argument with which the text draw applies the alpha of the font image.
- `opaqueAlpha`: Float alpha of a fully shown image draw or menu widget (`menuWidgetAlpha`).
- `polygonVertexFormat`: Vertex format of the polygon pipeline (`PolygonVertex_`), 0x2c4 in the game code.

- `PolygonVertex_`: A Direct3D vertex of the format `polygonVertexFormat`.
- `PolygonVertex_::screenPos`: x, y, z, rhw
- `PolygonVertex_::diffuse`: color
- `PolygonVertex_::specular`: color
- `PolygonVertex_::textureCoordinates`: two (u, v) pairs

- `terrainDrawAddress`, `terrainDrawStolenBytes`: The terrain draw (thiscall: terrain, view, static model tree; `ret 8`) calls the quadtree walk once per frame. The walk calls the tile draw for each visible tile at level 2, after it binds the tile texture.
- `terrainWalkAddress`
- `terrainWalkStolenBytes`
- `tileDrawAddress`
- `tileDrawStolenBytes`

- `DrawTerrainFunction`
- `TerrainWalkFunction`
- `TileDrawFunction`

- `freeImagePixelsAddress`: The image loaders return an object from the game's `operator new`, with the pixels top row first, in red, green, blue (and alpha) order. The object must go back to the game's `operator delete`; the mod's `delete` would use the heap of another C runtime.
- `loadRgbImageAddress`: 24-bit TGA
- `loadRgbaImageAddress`: 32-bit TGA
- `textureSizeRoundingAddress`: Code locations in the texture load, each followed by its game code: the start of the rounding for the texture width and height, then the two size limit tests.

- `textureSizeRoundingCode`: The rounding compares try 256 first: `cmp eax, 0x80 / jle +7 / mov ebx, 0x100 / jmp ...`.

- `textureWidthLimitAddress`
- `textureWidthLimitCode`: `cmp eax, 0x100`
- `textureHeightLimitAddress`
- `textureHeightLimitCode`: `cmp edi, 0x100`
- `reloadTextureAddress`: The texture reload (thiscall: device texture) releases the texture surface and loads the file again.
- `rgbPixelBytes`: Bytes per pixel of the images from the 24-bit and the 32-bit image loaders.
- `rgbaPixelBytes`

- `GameImage_`: The 12-byte image object that the image loaders return (docs/game/drawing.md, "Image loaders").
- `GameImage_::width`: pixels
- `GameImage_::height`: pixels
- `GameImage_::pixels`: `rgbPixelBytes` or `rgbaPixelBytes` per pixel

- `LoadImageFunction`
- `FreeImagePixelsFunction`
- `ReloadTextureFunction`

- `drawShadowPartAddress`, `drawShadowPartStolenBytes`: The shadow part draw (thiscall: part; view, shadow, height offset; `ret 0xc`).

- `DrawShadowPartFunction`

- `managerUpdateAddress`, `managerUpdateStolenBytes`: Menu dialogs (docs/game/drawing.md, "Menu dialogs and the options window"). The menu manager update (thiscall) runs the dialog fades and replaces the current dialog at the end of a fade.
- `findMenuFontAddress`: menu font cache lookup
- `dialogParseAddress`, `dialogParseStolenBytes`: The dialog parser (cdecl: page name, dialog) builds the widgets of a page from its text file.
- `changeDialogAddress`, `changeDialogStolenBytes`: `Management::NewChangeDialogFunc` (cdecl: command name) changes the dialog. For the options, it builds the window (frame, title, Reset button) before the menu copy exists.
- `addDialogWidgetAddress`: adds a widget to a dialog

- `ManagerUpdateFunction`
- `FindMenuFontFunction`
- `DialogParseFunction`
- `ChangeDialogFunction`
- `AddDialogWidgetFunction`

- Menu manager fields. The dialog slots were seen at run time:
  - `managerOverlayDialog`: the options window during a mission
  - `managerCurrentDialog`: menu page or options window; null in a mission
  - `managerBackgroundMovie`: movie player of the turning stars
  - `managerIsFadingOut`: byte, 1 while a page fades out
- `startPageName`: Dialog names: the start page, and the commands that open the options or one of their tabs (`OPTIONS*`) and leave them (the Accept handler at 0x474db3).
- `optionsCommandPrefix`
- `backFromOptionsCommand`
- `menuWidth`: Menu pages have a fixed size of 640x480, with their top left corner on the layout at `settingsMenuOriginX` and `settingsMenuOriginY`.
- `menuHeight`
- Menu widget functions:
  - `setClickAddress`: click handler setter (thiscall: widget, click handler, command)
  - `setLabelAddress`: label setter (thiscall on the label part), which copies the text
  - `constructCheckboxAddress`: check box constructor
  - `constructSliderAddress`: slider constructor
  - `sliderDrawAddress`, `sliderDrawStolenBytes`: slider draw, slot 2 of the slider vtable (0x6118e0)
  - `bindFloatSliderAddress`, `bindFloatSliderStolenBytes`: binds a float value to a slider
  - `bindWholeSliderAddress`: binds an int value to a slider
  - `constructChoiceRowAddress`: constructor of a row of labeled choices, such as screen sizes
  - `addChoiceAddress`, `addChoiceStolenBytes`: choice adder (thiscall: row, text, value), which widens the row
  - `listUpdateAddress`, `listUpdateStolenBytes`: list update, slot 0 of `listVtableAddress`
  - `addListItemAddress`, `addListItemStolenBytes`: adds a widget to a list, such as a menu page
  - `clearListAddress`: removes the items of a list
  - `setItemHeightAddress`: sets the item height of a list
  - `movieWidgetDrawAddress`, `movieWidgetDrawStolenBytes`: movie widget draw (thiscall: movie widget)
  - `constructTextAddress`: text widget constructor
  - `setTextFontAddress`: sets the font file of a text widget
  - `setTextAddress`, `setTextStolenBytes`: sets the text of a text widget (thiscall: text widget, text)
  - `constructPictureAddress`: picture widget constructor
  - `pictureDrawAddress`, `pictureDrawStolenBytes`: picture draw (slot 2 of vtable 0x611c70), which tints the image with the widget alpha
  - `setPictureImageAddress`: sets the image file of a picture widget
  - `buildGeneralPageAddress`, `buildGeneralPageStolenBytes`: builds the General page of the options
  - `versionTextSetupAddress`, `versionTextSetupStolenBytes`: `ID_VERSIONTEXT` handler (cdecl: text widget)

- `SetClickFunction`
- `SetLabelFunction`

- `ConstructOptionWidgetFunction`: Constructor of an option widget: a check box, a slider, or a choice row.

- `DrawWidgetFunction`: Widget draw in vtable slot 2, such as the slider draw and the picture draw.

- `BindFloatSliderFunction`, `BindSliderFunction`: `BindFloatSliderFunction` is the float slider binding; `BindSliderFunction` serves both bindings, with a pointer to a value of the bound type.

- `AddChoiceFunction`
- `ListUpdateFunction`
- `AddListItemFunction`
- `ClearListFunction`
- `SetItemHeightFunction`
- `ConstructTextFunction`
- `SetTextFontFunction`
- `SetTextFunction`
- `ConstructPictureFunction`
- `SetPictureImageFunction`
- `BuildPageFunction`
- `VersionTextSetupFunction`

- `movieUpdateAddress`, `movieUpdateStolenBytes`: The 3D movie player update, draw, and load (thiscall: player).
- `movieDrawAddress`
- `movieDrawStolenBytes`
- `movieLoadAddress`
- `movieLoadStolenBytes`

- `MovieUpdateFunction`
- `MovieDrawFunction`
- `MovieLoadFunction`

- `movieFileName`: Movie player field, and a part of the file name of the camera flight movie.
- `cameraFlightMovie`
- `planetCenterX`: The planet movie of dialogs/STARTUP.TXT covers the x coordinates 12 to 640 of the page, and its center is right of the page center (320).
- `createPropsReturnAddress`: `CL_Session::CreateProps` (0x4a1b30) creates each prop of the `<mission>.PRP` list with `CL_Session::CreateProp` (thiscall: session, name, position, angle; `ret 0xc`). A call from that loop returns at `createPropsReturnAddress`.
- `createPropAddress`
- `createPropStolenBytes`

- `CreatePropFunction`

- `healBeamStartWidthAddress`: The client heal beam constructor (0x4d8ba0) sets the beam width 1.5 at the healer with the `mov` at `healBeamStartWidthAddress`. Its update (0x4d8d70) sets the width at the healed unit to the unit radius times 1.5 (float at 0x6116c4), with the `fmul` at the second address.
- `healBeamStartWidthCode`, `healBeamEndWidthFactorAddress`: `mov dword ptr [esi + 0x20], 1.5`
- `healBeamEndWidthFactorCode`: `fmul dword ptr [0x6116c4]`
- `threeQuartersAddress`: read-only game float 0.75
- `noDrawFunctionAddress`: game function that only returns
- `cloudlessLevelAddress`: Float 150 / 255: the cloud level with clouds off.
- `depthScaleAddress`: double 0.98: tile depth = 0.98 z / w
- `modelVtableAddress`: The draw passes reach a model only through slot 1 of the model class vtable.
- `listVtableAddress`: list widget vtable
- `mapShiftAddress`: The quadtree walk and the subdivision vertices (0x43b290) index the heightmap and the tile grid with the shifts and masks in these globals.
- `textureUScaleAddress`: Scale factors of the texture coordinates in the tile draw.
- `textureVScaleAddress`
- `menuFontNameAddress`: Game string `gfx/font/font_mui.tga`.

- `gc::getMenuFontName` returns the file name of the menu font, a game string.

- `gameOptionsPointerAddress`: pointer to the game options, such as the faction
- `menuCopyPointerAddress`: The options menu copy exists while the options pages are open (0x420580 creates it, and 0x4205e0 frees it).
- `cameraMatrixAddress`: The quadtree walk copies the camera matrix (view `+0x474`) here. It works on row vectors: clip point = (x, height, y, 1) * matrix.
- `gridShiftAddress`
- `gridMaskAddress`
- `mapMaskAddress`
- `fogScaleAddress`: The tile draw takes the fog color from the fog table (256 colors, from renderer slot 21) at index round(`[fog_scale_address]` * w), at most 255.
- `fogTableAddress`
- `lastFogLevel`: highest fog level in the fog table
- `viewportAddress`: `Viewport_` of the tile draw

- `Viewport_`, `Viewport_::yOffset`, `Viewport_::yScale`, `Viewport_::xOffset`, `Viewport_::xScale`: Screen projection of the tile draw, in gc.exe order: each clip point goes to the screen point (`xScale` * x / w + `xOffset`, `yScale` * y / w + `yOffset`).

- `colorTablePointerAddress`: Pointer to the 256-byte table that converts each color channel in the draws.
- `boundTextureAddress`: Device texture that the texture bind set most recently.
- `menuManagerPointerAddress`: Pointer to the menu manager, which owns the menu font cache.
- `tileNamesPointerAddress`: tile name array of the map
- `gameFaction`: Game options field: the faction of the player (0 Crayven, 1 Order, 2 Phoenix).
- `factionCount`
- Menu widget fields (docs/game/drawing.md, "Menu dialogs and the options window"). Each widget holds its area (ints) and its alpha (float, set each frame from the page fade). The sound fields hold indexes in the menu sound table (0x66f7e0):
  - `menuWidgetX`
  - `menuWidgetY`
  - `menuWidgetWidth`
  - `menuWidgetHeight`
  - `menuWidgetAlpha`
  - `menuWidgetClickSoundIndex`
  - `menuWidgetHoverSoundIndex`
  - `hoverSoundIndex`: "MOUSEOVER1", the hover sound of the game tabs
  - `clickSoundIndex`: "BUTTONPRESS3", the click sound of the game tabs
- `setAreaSlot`, `areaFromContent`: The area setter (vtable slot `setAreaSlot`) takes x, y, width, and height. A width or height of `areaFromContent` is left to the widget. TODO: confirm `areaFromContent`.

- `SetAreaFunction`

- `checkboxBytes`: Option widgets (check box, slider, choice row): byte sizes and fields. The label part at `optionWidgetLabel`, which the label setter takes, starts with the pointer to the widget value.
- `sliderBytes`
- `choiceRowBytes`
- `optionWidgetLabel`
- `optionWidgetValue`: pointer to the widget value
- `optionWidgetLabelText`
- `labelOnLeft`: constructor flag: label ends left of the control
- Slider fields. The slider draw shows the bar image at the widget place, the button along the bar at the value, and the label left of the bar, centered on the button height:
  - `sliderFont`
  - `sliderBarImage`
  - `sliderButtonImage`
  - `sliderMinValue`: float slider range, for both value types
  - `sliderMaxValue`
  - `sliderValueType`: `floatValueType`, `intValueType`, or none
  - `floatValueType`
  - `intValueType`
- `textWidgetBytes`: Byte sizes of the text and picture widgets, the text flags left aligned (0) and vertically middle (8), and the movie player of a movie widget.
- `pictureWidgetBytes`
- `textLeftMiddle`
- `movieWidgetPlayer`
- List widget fields, and the first node of the widget list of a dialog, a linked list of nodes that hold a widget each. The list update reads the wheel only while `listIsSelectable` is set:
  - `listItemCount`: int: items in the list
  - `listIsSelectable`: byte: keys and clicks select list items
  - `listPassesClicks`: byte: a click on an item stays with that item
  - `listFirstShownItem`: int: index of the top item in view
  - `listShownItemCount`: int: items that fit in the list area
  - `dialogFirstNode`
- Game texture fields. A device texture holds the fields from `textureWidth` to `textureIsOffscreenSurface` at the same offsets, and the game texture copies them:
  - `textureWidth`
  - `textureHeight`
  - `textureUScale`: fraction of the surface width that the image covers
  - `textureVScale`: fraction of the surface height that the image covers
  - `textureIsOffscreenSurface`: set when the load made a 2D offscreen surface
  - `textureName`: name without extension, such as `textures/NAME`
  - `textureNext`: next game texture in the list, or null
  - `textureDeviceTexture`: device texture; it holds the surface
- `deviceTextureSurface`: Device texture field: the DirectDraw surface.
- Terrain object fields (settings `+0x850`). The tile name array (`tileNamesPointerAddress`) holds one game string per tile of the mission map:
  - `terrainTileCount`: int, number of tile names and tile textures
  - `terrainTileGrid`
  - `terrainCloudMap`: 128 x 128 bytes
  - `terrainHeightmap`
  - `terrainBumpTexture`: pointer, null when the map has no bump texture
  - `terrainTileTextures`: array of game textures, by tile name index
  - `terrainCloudOffset`: int, in 1/256 cells along the x axis
  - `terrainIsLevel9Walk`: byte: the walk starts at level 9 while it is set, and at level 7 otherwise (TODO: confirm its meaning)
  - `terrainAddedLight`: added light table, held inside the terrain object, not through a pointer
- `bumpTextureSuffix`: The bump texture of a map lies next to its .SLP file and is named `<map>BUMPMAP.TGA`.
- `mapSideCells`: A map cell is 4 bytes: the height, then the red, green, and blue lightmap bytes. Each cell is one terrain vertex, 12.5 m from the next.
- `mapCellBytes`
- `cellHeight`
- `cellRed`: green and blue follow at the next two bytes
- `mapCellM`
- `mapCellCount`: cells, row by row
- `heightmapBytes`
- `cloudMapSideCells`
- `cloudMapMask`: for modulo
- `cloudEntryCount`: bytes, row by row
- `cloudStepShift`: cloud offset bits below a whole cell
- `cloudFractionMask`: offset steps past a whole cloud map column
- `cloudStepsPerCell`
- `tileGridSideTiles`: A tile covers 4 x 4 map cells. Bits 0 to 5 of a tile grid byte select the tile, and bits 6 and 7 turn its texture; tiles along each map side
- `tileSideCells`: map cells along each tile side
- `tileLevel`: quadtree level of a tile in the terrain walk
- `tileM`
- `tileIndexMask`
- `maxTileIndexes`: tile indexes a grid byte can select
- `tileTurnShift`
- The added light table holds 128 x 128 entries, and repeats every 128 map cells along each map side:
  - `addedLightSideCells`
  - `addedLightMask`: for modulo
  - `addedLightEntryBytes`: red, green, blue, unused
- `vertexCellX`, `vertexCellY`: Corner record of the terrain walk and the tile draw: the map cell of the corner (ints).
- View fields:
  - `viewCamera`: camera of the view
  - `viewModelMatrix`: 4x4 float model matrix (row vector times matrix)
  - `viewWorldToClip`: 4x4 float matrix from world to clip space
- Shadow fields. The shadow part draw moves each vertex of the shadow mesh to the world with `viewModelMatrix`, then lays it on the ground. A part holds an array of polygons, and each polygon a list of corners that index the vertices of the shadow mesh:
  - `shadowVertices`: shadow mesh
  - `shadowVertexBytes`: floats: x, height, y
  - `partPolygonCount`: int
  - `partPolygons`: polygon array
  - `polygonBytes`
  - `polygonCorners`: corner list
  - `polygonCornerCount`: byte
  - `cornerBytes`
  - `cornerVertexIndex`: 16-bit index into the shadow mesh vertices
- `textureBindSlot`: Mod draws bind game textures through slot 1 of the game texture vtable (`gc::bindTexture`), as the game's terrain draw (0x43c3de) does. The bind also updates the game's record of the most recently bound texture (`boundTextureAddress`). After a direct `SetTexture` call, that record would be wrong, and the game would skip its next bind of the recorded texture.

- `Terrain_`: Terrain object, with the fields of the `terrain*` constants of the same names (README.md, "Game object structs").
- `Terrain_::cloudMap`, `Terrain_::heightmap`, `Terrain_::cloudOffset`

- `BindTextureFunction`: Game texture method in `textureBindSlot`, which binds `texture` to the device.

- `gc::findCloudLevel` returns the cloud level (0 to 255) at map cell (`x`, `y`) of the cloud map `cloudMap` shifted along the x axis by `offset`, as the subdivision vertices (0x43b290) compute it. The game shifts the level change right, which rounds it down. A plain division would round a negative change toward zero instead.

- `gc::findAddedLight` returns the red, green, and blue bytes at map cell (`x`, `y`) of the added light table `table`, whose rows each hold one column `x` of the cells, unlike the cloud map.

- `gc::bindTexture` binds the game texture `texture` to the device through the bind slot of its vtable. A bind through that slot also updates the game's record of the most recently bound texture.

- Font fields. The glyph index table holds one 16-bit word per character code, -1 for a code without a glyph. The source corner and size tables hold two ints per character code: the x and y coordinates of the glyph corner in the font image, and the width and height of the glyph:
  - `fontImage`
  - `fontGlyphHeight`
  - `fontSpaceWidth`: byte
  - `fontGlyphIndexes`
  - `fontSourceCorners`
  - `fontGlyphSizes`
  - `fontLetterSpacing`: byte
  - `glyphIndexBytes`: size of one glyph index entry
  - `glyphPairBytes`: size of one source corner or size entry
  - `pairSecondInt`: offset of the y coordinate or the height
- 2D image fields. The image queue (`queueImageAddress`) packs the red, green, and blue factors (floats) into the color of each item that it queues:
  - `imageRed`
  - `imageGreen`
  - `imageBlue`
  - `imageTexture`
  - `imageWidth`: texture width
  - `imageHeight`: texture height
- `imageIsCopiedAtOnce`: Byte: while it is set, the image is copied to the screen at once (renderer slot 36); otherwise, the image queue adds a 2D item to the layer that its last argument selects.
- `lastLayer`: image queue layer: 0 first layer, else last layer
- Queued 2D item fields: its texture, its position on the layout, its size, and the top left corner of the copied area in the texture. The image copy (`blitImageAddress`) reads the same fields:
  - `itemTexture`
  - `itemX`
  - `itemY`
  - `itemWidth`
  - `itemHeight`
  - `itemSourceX`
  - `itemSourceY`
- `modelStartAnimationSlot`: Slot of the model vtable function that starts an animation by name.

- `StartAnimationFunction`

- Model fields. The position (x, height, y) is the transform (`+0x3c`) plus the position in the transform (`+0x34`, written by the position setter 0x43e450):
  - `modelAnimationTime`
  - `modelEffects`: linked list of particle effects
  - `modelPartCount`: parts: models with own animations
  - `modelParts`
  - `modelPosition`
- Particle effect node fields. `noAnimation` is an index that no animation has: a node with it emits no more, and what it emitted before plays to its end:
  - `effectNodeAnimation`
  - `effectNodeNext`
  - `noAnimation`
- `modelVtableSlotCount`: Slot count of the model class vtable (`modelVtableAddress`), and its draw slot, whose result the draw passes ignore.
- `modelDrawSlot`

- `Image2d_`: 2D image, with the fields of the `image*` constants of the same names (README.md, "Game object structs"); not the loaded `GameImage_`.
- `Image2d_::texture`, `Image2d_::isCopiedAtOnce`

- `Model_`: Model, with the three floats of `modelPosition` (README.md, "Game object structs").
- `Model_::x`, `Model_::height`, `Model_::y`

- `gc::setWidgetArea` sets the area of the menu widget `widget` through its area setter slot. A width or height of `areaFromContent` is left to the widget.

- `gc::startAnimation` starts the animation named `Name` on the model `model`.

- `gc::addChoice` adds the entry `text` to the choice row `row` and widens the row. A click on the entry writes `value` to the row value.

- `gc::addDialogWidget` adds the widget `widget` to the dialog `dialog`.

- `gc::addListItem` adds the widget `widget` to the list `list` of a menu page, as an item that holds `value`.

- `gc::bindFloatSlider` binds the float at `valueSlot` to `slider`.

- `gc::bindWholeSlider` binds the int at `valueSlot` to `slider`.

- `gc::clearList` removes all items from the list `list`.

- `gc::constructCheckbox` builds a check box in the `checkboxBytes` of memory at `widget` and returns it. With `flag` `labelOnLeft`, the label ends left of the box.

- `gc::constructChoiceRow` builds a choice row in the `choiceRowBytes` of memory at `widget` and returns it. With `flag` `labelOnLeft`, the label ends left of the row.

- `gc::constructPicture` builds a picture widget in the `pictureWidgetBytes` of memory at `picture` and returns it.

- `gc::constructSlider` builds a slider in the `sliderBytes` of memory at `widget` and returns it. With `flag` `labelOnLeft`, the label ends left of the slider.

- `gc::constructText` builds a text widget with the alignment `flags`, such as `textLeftMiddle`, in the `textWidgetBytes` of memory at `widget`, and returns it.

- `gc::drawText` draws `text` with the font `font` at (`*xSlot`, `*ySlot`) and `alpha`; at `alphaFromImage`, it draws with the alpha of the font image.

- `gc::findMenuFont` looks up the font of the file `name` in the menu font cache of `manager`.

- `gc::freeImagePixels` frees the pixels of the image `Image`. The caller frees the image object itself with `gc::freeMemory`.

- `gc::loadRgbaImage` loads the 32-bit TGA file `path`, or returns null when it cannot load it. The caller frees the image with `gc::freeImagePixels` and `gc::freeMemory`.

- `gc::loadRgbImage` loads the 24-bit TGA file `path`, or returns null when it cannot load it. The caller frees the image with `gc::freeImagePixels` and `gc::freeMemory`.

- `gc::loadTexture` returns the texture of the file `fileName`, and loads the file only when no texture of that name is loaded. The loader takes the name as a game string, which it does not free.

- `gc::drawMovie` draws the 3D movie player `movie`.

- `gc::loadMovie` loads the `.cut` file `name` into the 3D movie player `movie`, unless the player holds that file already. It passes 0 for the two other arguments, as the game does, and drops the result byte, whose meaning is unknown (TODO: confirm).

- `gc::queueImage` queues a `width` x `height` 2D item of the image `image`, from (`sourceX`, `sourceY`) in its texture to (`x`, `y`) on the layout, with `alpha`, on the layer `layer`.

- `gc::reloadTexture` releases the surface of the device texture `texture` and loads its file again.

- `gc::getChangeDialogHandler` returns the dialog change, as a click handler for `gc::setClick` whose command names the page to open.

- `gc::setClick` makes a click on the widget `widget` call the handler `handler` with the command `command`.

- `gc::setImageAlpha` sets the alpha of the 2D image `image`.

- `gc::setItemHeight` sets the item height of the list `list` to `height`.

- `gc::setLabel` copies `text` to the game heap as the text of the label part `label` of an option widget (`optionWidgetLabel`).

- `gc::setPictureImage` sets the image file `name` of the picture widget `picture`. Without `isFullPath`, the name is in textures/gfx/, or in its faction folder with `isFactionColor`.

- `gc::setText` sets the text of the text widget `widget` to `text`.

- `gc::setTextFont` sets the font of the text widget `widget` to the font file `fontFile`.

- `gc::getTextWidth` returns the width that `gc::drawText` covers with `text` in `font`.

- `gc::getBoundTextureSlot` returns the game's slot of the most recently bound device texture. Storing null in it makes the next texture bind reach the device.

- `gc::getCameraMatrix` returns the camera matrix (4x4 floats, row vectors) that the quadtree walk copies from the view.

- `gc::readCloudlessLevel` returns the cloud level of the game with clouds off (150 / 255).

- `gc::readColorTable` returns the 256-byte table that converts each color channel in the draws.

- `gc::readDepthScale` returns the factor of the tile depth: depth = factor * z / w (0.98).

- `gc::readFogScale` returns the factor of w that gives the fog table index in the tile draw.

- `gc::getFogTable` returns the 256 fog colors of the tile draw, from renderer slot 21.

- `gc::readGameOptions` returns the game options, such as the player faction at `gameFaction`.

- `gc::readGridMask` returns the tile grid mask of the quadtree walk.

- `gc::readGridShift` returns the tile grid shift of the quadtree walk.

- `gc::readMapMask` returns the map mask of the quadtree walk.

- `gc::readMapShift` returns the map shift of the quadtree walk.

- `gc::readMenuCopy` returns the options menu copy, which exists only while the options pages are open.

- `gc::readMenuManager` returns the menu manager, which owns the menu font cache.

- `gc::readTextureUScale` returns the scale factor of the u texture coordinates in the tile draw.

- `gc::readTextureVScale` returns the scale factor of the v texture coordinates in the tile draw.

- `gc::readTileNames` returns the tile name array of the map, one game string per tile.

- `gc::readViewport` returns the scales and offsets of the screen projection in the tile draw.
