# Structure of game/

The [map of mod/](../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
bridge.cpp          -- gc::boardMember --> gc_entities.cpp
dropship_call.cpp   -- gc::buildGroundRing, gc::drawGroundRing --> gc_markers.cpp
dropship_server.cpp -- gc::isCalledServerDropship --> gc_dropships.cpp
fog_of_war.cpp      -- gc::findDropZones, gc::findLandingGameDropships --> gc_dropships.cpp
force_fire_ring.cpp -- gc::buildGroundOutline, gc::drawGroundRing, gc::getGroundOutlinePoints --> gc_markers.cpp
game_textures.cpp   -- gc::loadGameTexture --> gc_markers.cpp
squad_boarding.cpp  -- gc::boardMember --> gc_entities.cpp

Calls between the files:
gc_application.h, gc_drawing.h, gc_entities.h, gc_input.h, gc_path_search.h, gc_sessions.h,
gc_squads.h         -- readGlobal and the field readers --> game_object.h
gc_drawing.h        -- freeGameString, makeGameString --> gc_application.h
gc_movement.h, gc_path_search.h -- copyAndFreePointList --> gc_application.h
Variables shared between the files and with other folders: none.
Includes between the files:
  gc_application.h includes game_object.h
  gc_camera.h includes game_object.h
  gc_drawing.h includes game_object.h, gc_application.h
  gc_dropships.cpp includes gc_application.h, gc_dropships.h, gc_sessions.h
  gc_dropships.h includes game_object.h, gc_application.h
  gc_entities.cpp includes gc_entities.h, gc_sessions.h
  gc_entities.h includes game_object.h, gc_application.h
  gc_input.h includes game_object.h
  gc_interface.h includes game_object.h
  gc_markers.cpp includes gc_markers.h, gc_application.h, gc_drawing.h, gc_interface.h
  gc_movement.h includes game_object.h, gc_application.h
  gc_path_search.h includes game_object.h, gc_application.h
  gc_screen.h includes game_object.h
  gc_sessions.h includes game_object.h, gc_application.h
  gc_sound.h includes game_object.h
  gc_squads.h includes gc_application.h
```

## gc_dropships.cpp: finds the called server dropships, the landing points, and the drop zones

```
isCalledServerDropship
findLandingGameDropships -- isCalledServerDropship
  `-- findClientTeam
findDropZones
```

## gc_entities.cpp: repeats the game's APC boarding steps

```
boardMember
```

## gc_markers.cpp: draws dotted rings on the ground with the game's order marker

```
loadGameTexture
buildGroundRing
  |-- buildRingShape
  `-- buildMarker
buildGroundOutline -- buildRingShape, buildMarker
getGroundOutlinePoints
drawGroundRing
```

## game_object.h: reads and writes the fields and globals of gc.exe objects

```
readFloat
writeFloat
readPointer
writePointer
readByte
writeByte
readU16
readI16
readU32
readInt
writeInt
readDouble
getFieldAddress
hasVtable -- readPointer
readMethod -- readPointer
getPointerArray -- getFieldAddress
readGlobal
```

## gc_application.h: gc.exe window, frame, string, and settings functions

```
makeGameString
freeGameString
readSettings -- readGlobal (game_object.h)
readGameClockSec -- readSettings, getFieldAddress (game_object.h)
freeMemory
copyAndFreePointList -- freeMemory
allocateMemory
assignGameString
readApplication -- readGlobal (game_object.h)
readFrameSec -- readGlobal (game_object.h)
getCreateFileSlot
```

## gc_camera.h: gc.exe camera functions

```
setFreeCameraMode
setCameraTarget
setViewport
turnTilt
turnYaw
readTiltRadPerSec
readYawRadPerSec
```

## gc_drawing.h: gc.exe drawing, texture, font, and widget functions

```
readTextureArray -- readGlobal (game_object.h)
getTextureCountSlot
getMenuFontName
findCloudLevel -- floorDivide (fast_math.h)
findAddedLight
bindTexture -- readMethod (game_object.h)
setWidgetArea -- readMethod (game_object.h)
startAnimation -- readMethod (game_object.h)
addChoice
addDialogWidget
addListItem
bindFloatSlider
bindWholeSlider
clearList
constructCheckbox
constructChoiceRow
constructPicture
constructSlider
constructText
drawText
findMenuFont
freeImagePixels
loadRgbaImage
loadRgbImage
loadTexture -- freeGameString, makeGameString (gc_application.h)
drawMovie
loadMovie
queueImage
reloadTexture
getChangeDialogHandler
setClick
setImageAlpha
setItemHeight
setLabel
setPictureImage
setText
setTextFont
getTextWidth
getBoundTextureSlot
getCameraMatrix
readCloudlessLevel -- readGlobal (game_object.h)
readColorTable -- readGlobal (game_object.h)
readDepthScale -- readGlobal (game_object.h)
readFogScale -- readGlobal (game_object.h)
getFogTable
readGameOptions -- readGlobal (game_object.h)
readGridMask -- readGlobal (game_object.h)
readGridShift -- readGlobal (game_object.h)
readMapMask -- readGlobal (game_object.h)
readMapShift -- readGlobal (game_object.h)
readMenuCopy -- readGlobal (game_object.h)
readMenuManager -- readGlobal (game_object.h)
readTextureUScale -- readGlobal (game_object.h)
readTextureVScale -- readGlobal (game_object.h)
readTileNames -- readGlobal (game_object.h)
readViewport -- readGlobal (game_object.h)
```

## gc_dropships.h: gc.exe dropship functions

```
addSpecialObject
moveToLandingSpot
constructServerDropship
getSpecialObjectContainer
```

## gc_entities.h: gc.exe entity, unit type, and mover functions

```
isOnGround -- readByte, readPointer (game_object.h)
readEntityPosition -- readFloat (game_object.h)
readMoverType -- readInt, readPointer (game_object.h)
isVehicleMoverType
addReference
killEntity
findEntityType
constructHealer
isDamageLimited -- readGlobal (game_object.h)
```

## gc_input.h: gc.exe mouse and keyboard functions

```
isOrderButtonReleased
isSelectButtonReleased
setCursor
setMouseArea
readForceFireKeyCode -- readGlobal (game_object.h)
areKeysBlocked -- readGlobal (game_object.h)
getKeyEvents
getKeyStates
getPreviousKeyStates
readMouse -- readGlobal (game_object.h)
readMouseDevice -- readGlobal (game_object.h)
getRangeKeySlot
```

## gc_interface.h: gc.exe in-game interface and minimap functions

```
addAnnouncement
storeWidgetPosition
setIngameWidgetPosition
getIngameWidth
getIngameHeight
getMinimapHeight
getMinimapPositionSlot
getMinimapWidth
handleNormalModeKeys
placeCountdown
selectSquads
setCursorEntity
getCursorPoint
getExtraButtonOffsets
getLeftClickMovementSlot
getSquadsSelectableFlags
isCameraMoveAllowed
isTiltAllowed
isSelectAllowed
isSquadTrackingAllowed
isYawAllowed
getMinimapSizeEntry
```

## gc_movement.h: gc.exe unit movement functions

```
applyPendingVelocity
stopMover
applyFriction
integrateMover
turnMover
layOutFormation -- copyAndFreePointList (gc_application.h)
```

## gc_path_search.h: gc.exe path search, ray cast, and terrain grid functions

```
getGroundHeight
getTerrainGrid
getPathfinder
readCellsPerMeter -- readGlobal (game_object.h)
initSearch
releaseSearch
startSearch
updateSearch -- getPathfinder
getSearchPath -- copyAndFreePointList (gc_application.h)
castRay -- getPathfinder
readLastRaySide -- getPathfinder, readByte (game_object.h)
```

## gc_screen.h: gc.exe screen, renderer, and movie functions

```
destroyMovie
readRenderer
getTargetSurface
releaseContext
setRendererSize
```

## gc_sessions.h: gc.exe client and server session functions

```
readServer -- readGlobal (game_object.h)
findServerSession -- readServer, readPointer (game_object.h)
findServerSquad
getClientEntities
findClientEntity -- getClientEntities
readShownPosition -- getFieldAddress (game_object.h)
getMemberIds -- readPointer (game_object.h)
createEntity
getFirstMember
hasMembers
sendApcEntry
sendEntity
sendHitPoints
sendSpecialObject
setSelected
readSessionClient -- readGlobal (game_object.h)
findClientSession -- readSessionClient, readPointer (game_object.h)
findIngameInterface -- findClientSession, readPointer (game_object.h)
```

## gc_sound.h: gc.exe sound and music functions

```
stopEmitter
playStream
convertToDirectSoundVolume
readSoundManager
readMessageVolumeFactor
readVoiceVolume
writeVoiceVolume
```

## gc_squads.h: gc.exe squad functions and member helpers

```
getSquadMembers -- readPointer (game_object.h)
getSquadTeamField -- getFieldAddress (game_object.h)
isComputerSquad -- readByte (game_object.h)
addSquadMember
isAlliedTeam
sendSquadMemberIds
```
