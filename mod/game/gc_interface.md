# gc_interface.h

This header holds the gc.exe 1.0.1.1 addresses of the in-game interface functions and globals, the call forms of these functions, the field offsets in the interface object and the objects linked to it (widgets, minimap, modes, cursor, player), and the widget placements, with typed wrappers that call these functions and read these globals. Offsets are in bytes from the object start. docs/game/interface.md and drawing.md describe them. Each `*StolenBytes` value is the length of the whole instructions at the start of a hooked function that the hook moves to its trampoline.

- Interface functions:
  - `selectSquadsAddress`: `Ingameinterface::SelectSquads`
  - `pickNearestAddress`, `pickNearestStolenBytes`: picks the entity nearest the cursor, within a radius
  - `setCursorEntityAddress`: setter of `interfaceCursorEntityId`
  - `groupPositionsAddress`, `groupPositionsStolenBytes`: `CalculateSquadFormationPoints`
  - `widgetUpdateAddress`, `widgetUpdateStolenBytes`: updates the widgets each frame
  - `orderBuilderAddress`, `orderBuilderStolenBytes`: turns an order click into an order
  - `selectGroupAddress`, `selectGroupStolenBytes`: selects group 0 to 9
  - `placeCountdownAddress`: moves the countdown widget
  - `cursorUpdateAddress`, `cursorUpdateStolenBytes`: sets the cursor shape and the cursor point
  - `addAnnouncementAddress`: queues a voice announcement
- Order marker functions; the order markers are the destination markers of the order preview:
  - `markerSetTextureAddress`: texture setter
  - `markerSetPositionAddress`: position setter
  - `markerConstructAddress`: constructor
  - `markerDrawAddress`: draw
- Minimap functions:
  - `minimapWidthAddress`: minimap width of a state
  - `minimapHeightAddress`: minimap height of a state
  - `minimapPositionAddress`: minimap position of a state
  - `drawMinimapAddress`, `drawMinimapStolenBytes`: minimap draw, vtable slot 6 of the minimap widget
- Widget and mode functions:
  - `baseSetPositionAddress`: widget position setter, which only stores the position
  - `normalModeInputAddress`, `normalModeInputStolenBytes`: runs the view mouse and key handlers
  - `normalModeKeysAddress`: normal mode key handler
  - `viewMouseAddress`, `viewMouseStolenBytes`: mouse handler of the 3D view
  - `normalModeEventsAddress`, `normalModeEventsStolenBytes`: normal mode widget event handler

- Call forms of the interface functions, in address order. Parameters named `argumentN` have unknown meanings, and the mod passes them through or sets them to fixed values:
  - `SelectSquadsFunction`: squad selection (`selectSquadsAddress`); `isSelected` 0 deselects
  - `PickNearestFunction`: nearest entity pick (`pickNearestAddress`)
  - `SetCursorEntityFunction`: setter of the entity under the cursor (`setCursorEntityAddress`)
  - `GroupPositionsFunction`: target positions of the selected squads (`groupPositionsAddress`)
  - `WidgetUpdateFunction`: widget update (`widgetUpdateAddress`)
  - `OrderBuilderFunction`: order builder (`orderBuilderAddress`)
  - `SelectGroupFunction`: group selection (`selectGroupAddress`); `isNewSelection` 0 adds the group to the selection (docs/game/interface.md, section 'Groups')
  - `PlaceCountdownFunction`: countdown placement (`placeCountdownAddress`)
  - `CursorUpdateFunction`: cursor update (`cursorUpdateAddress`)
  - `AddAnnouncementFunction`: announcement queue add (`addAnnouncementAddress`)
  - `MinimapSizeFunction`: minimap width or height of a state (`minimapWidthAddress`, `minimapHeightAddress`)
  - `MinimapPositionFunction`: minimap position of a state (`minimapPositionAddress`)

- `Minimap_`: declared here for `DrawMinimapFunction`, and defined below.

- `DrawMinimapFunction`: the minimap draw (`drawMinimapAddress`) draws only the map image of the minimap state, at the widget position.

- `ModeHandlerFunction`: interface mode handler, such as `normalModeKeysAddress`, which returns the next mode
- `ViewMouseFunction`: mouse handler of the 3D view (`viewMouseAddress`)

- Interface globals, with the byte flags set by the mission scripts (docs/game/interface.md):
  - `leftClickMovementAddress`: console variable `leftclickmovement`, int
  - `cameraMoveAllowedAddress`: set by `EnableCameraMovement`
  - `tiltAllowedAddress`: set by `EnableXRotation`
  - `yawAllowedAddress`: set by `EnableYRotation`
  - `squadTrackingAllowedAddress`: set by `EnableTrackSquad`
  - `selectAllowedAddress`: set by `EnableSelect`
  - `extraButtonOffsetsAddress`: int pairs, one per extra button: x from the right edge, then y
  - `cursorPointAddress`: ground point under the cursor: x, height, y
  - `ringShapePointerAddress`: ring shape of the order markers
  - `minimapSizesAddress`: float width and height per minimap state
  - `squadsSelectableFlagsAddress`: byte per squad number; nonzero: selectable
- Interface object fields (docs/game/interface.md). A field named after a widget points to it:
  - `interfaceInput`: embedded input object, also the cursor object
  - `interfaceFont`: font of the in-game interface
  - `interfaceSquadList`: linked list of the player's client squads
  - `interfacePlayer`: player object
  - `interfaceCamera`: embedded camera object
  - `interfaceUpperCharge`: upper charge widget
  - `interfaceLowerCharge`: lower charge widget
  - `interfaceDropshipButtons`: array of dropship button pointers
  - `interfaceDropshipButtonCount`: number of dropship buttons
  - `interfaceClickedDropshipButton`: dropship button clicked most recently
  - `interfaceMinimap`
  - `interfaceTaskbar`
  - `interfaceOptionsButton`
  - `interfaceResumeButton`
  - `interfaceExitButton`
  - `interfaceConfirmButton`
  - `interfaceYesButton`
  - `interfaceNoButton`
  - `interfaceLargeMapButton`
  - `interfaceSmallMapButton`
  - `interfaceExtraButtons`: array of `extraButtonCount` widget pointers
  - `interfaceFeedbackText`
  - `interfaceTooltip`
  - `interfaceTeamInfo`: multiplayer only, else `nullptr`
  - `interfaceChatBox`: multiplayer only, else `nullptr`
  - `interfaceCountdown`
  - `interfaceNextButton`: multiplayer only, else `nullptr`
  - `interfaceZoomHeights`: camera heights (`cameraHeight`)
  - `interfaceLargestZoomHeight`
  - `interfaceTrackingDistances`: `cameraTrackingDistance` values
  - `interfaceLargestTrackingDistance`
  - `interfaceCursorEntityId`: 16-bit entity id under the cursor, or `noEntityId`
  - `interfaceEventCount`: number of pending interface events
  - `interfaceAnnouncements`: announcement queue
  - `interfaceOrderPoint`: point of the order on the ground
  - `interfaceFacing`: facing direction of the order, not normalized
  - `interfacePositionList`: linked list of the computed target positions
  - `interfacePositionCount`: number of target positions
  - `interfaceIsBoxOpen`: byte, the selection box is open
  - `interfaceIsSelectBox`: byte, opened by the select button
  - `interfaceIsBoxDragged`: byte, grown into a drag
  - `interfaceGroups`: group lists, one `groupBytes` entry per group 0 to 9
  - `interfaceLoweringState`: voice lowering for mission messages
  - `interfaceLoweringFactor`: volume factor while voices rise
- Values of `interfaceLoweringState`:
  - `loweringStateLowered`
  - `loweringStateRising`
- `announcementEnteringAtmosphere`: announcement that a dropship enters the atmosphere, for the queue at `interfaceAnnouncements`.
- Fields of the player object:
  - `playerFaction`: faction of the player
  - `playerTeam`: team byte
- Zoom level tables, `zoomLevelCount` floats each, largest last:
  - `zoomLevelCount`: number of zoom levels
  - `defaultZoomHeights`: initial `interfaceZoomHeights`
  - `defaultTrackingDistances`: initial `interfaceTrackingDistances`
- Group lists:
  - `groupBytes`: bytes of one group entry, which starts with the first node of the group
  - `groupNodeSquadNumber`: byte
  - `groupNodeNext`: next node, or `nullptr` after the last one
- `pointY`: offset of `y` after `x` in a game point.
- In-game widget box in interface coordinates, before scaling to the screen:
  - `ingameWidgetX`, `ingameWidgetY`: position
  - `ingameWidgetWidth`, `ingameWidgetHeight`: size
- Vtable slots of an in-game widget:
  - `widgetSetPositionSlot`: position setter
  - `widgetGetWidthSlot`: width getter
  - `widgetGetHeightSlot`: height getter

- `SetPositionFunction`: the widget position setter takes the point (`x`, `y`) on the stack (`ret 8`).
- `GetSizeFunction`: the widget width and height getters (`widgetGetWidthSlot`, `widgetGetHeightSlot`)

- Offsets in a dropship button widget and in its squad icons:
  - `buttonIsShown`: whether the button is shown
  - `buttonIsActive`: whether the button is active
  - `buttonSquadPanel`: squad panel widget of the button
  - `buttonSquadIcons`: linked list of the squad icons
  - `squadIconState`: state of a squad icon
  - `squadIconStateAboard`: `squadIconState` of a squad still aboard
- `extraButtonCount`: number of extra buttons (demo charges, deployed structures) and of their offset pairs.
- Places and gaps of the game's widget placements, in layout pixels with y growing downward:
  - `smallMinimapX`: x of the small map
  - `smallMinimapBottomGap`: gap from small map top to layout bottom
  - `largeMinimapWidth`: width that the large map is centered with
  - `largeMinimapY`: y of the large map
  - `optionsButtonTopGap`: gap below a quarter of the layout height
  - `chargeRightGap`: gap from widget left edge to layout right edge
  - `lowerChargeBottomGap`: gap from widget top to layout bottom
  - `upperChargeBottomGap`: gap from widget top to layout bottom
  - `nextButtonGap`: gap to the layout top and right edges
  - `countdownTopY`: y of the countdown at the top left corner
  - `teamInfoWidth`: width that the team info is centered with
  - `teamInfoY`: y of the team info
  - `chatBoxY`: y of the chat box
- Minimap widget fields and states (docs/game/interface.md, section 'Minimap'):
  - `minimapSmallImage`: map image of the small map
  - `minimapMapLeftM`: smallest x of the shown square, in meters
  - `minimapMapBottomM`: smallest y of the shown square
  - `minimapMapSideM`: side of the shown square
  - `minimapState`: `minimapStateSmall` or `minimapStateLarge`
  - `minimapLargeImage`: map image of the large map
  - `minimapStateSmall`: state of the small map
  - `minimapStateLarge`: state of the large map
- Entry per minimap state at `minimapSizesAddress`, the float size of the shown square in pixels:
  - `minimapSizeBytes`: bytes of one entry
  - `minimapSizeWidthPixels`: width
  - `minimapSizeHeightPixels`: height
- `allSquadsNumber`: squad number of `gc::selectSquads` that selects every squad with members.
- `viewHandlerInterface`: field of the view handler, the object of the 3D view mouse handler (`viewMouseAddress`): its game interface
- Offsets in an interface mode object:
  - `modeInterface`: game interface of the mode
  - `modeType`: mode type
  - `modeTypeNormal`: `modeType` of the normal mode
- Next modes returned by a mode handler:
  - `modeStays`: keep the current mode
  - `modeDrop`: enter the mode that places the squads of a dropship
- Cursor object fields and shapes (docs/game/interface.md, section 'Cursor'):
  - `cursorShape`: cursor shape field of the cursor object
  - `cursorShapeInvalid`: 3D view, on blocked ground or off the map square
  - `cursorShapeGround`: normal mode, on ground open to the terrain class
  - `cursorShapeGuard`: cursor shape `mouseguard`
- `interfaceCursorShape`: the `cursorShape` field reached from the interface object, through its embedded input object (docs/game/interface.md, 'Selection').

- `Image2d_`: declared here for the `Minimap_` fields; gc_drawing.h defines it.

- `Player_`, `Player_::team`: player object, with the field of `playerTeam` (README.md, "Game object structs").

- `Interface_`, `Interface_::player`: in-game interface, with the field of `interfacePlayer`.

- `Minimap_`: minimap widget, with the fields of the `minimap*` constants of the same names, and `widgetX` and `widgetY` at `ingameWidgetX` and `ingameWidgetY`.
  - `Minimap_::smallImage`, `Minimap_::widgetX`, `Minimap_::widgetY`, `Minimap_::mapLeftM`, `Minimap_::mapBottomM`, `Minimap_::mapSideM`, `Minimap_::state`, `Minimap_::largeImage`

- `MinimapSize_`, `MinimapSize_::widthPixels`, `MinimapSize_::heightPixels`: entry of `minimapSizesAddress`, with the fields of `minimapSizeWidthPixels` and `minimapSizeHeightPixels`.

- `gc::addAnnouncement` queues the voice announcement `announcement` in the queue `queue` (`interfaceAnnouncements`). TODO: confirm the meaning of the result.

- `gc::storeWidgetPosition` calls the base widget position setter, which only stores (`x`, `y`) in `widget`, in place of the setter of the widget type.

- `gc::setIngameWidgetPosition` moves the in-game widget `widget` to (`x`, `y`) in interface coordinates, through the position setter of its type (vtable slot `widgetSetPositionSlot`).

- `gc::getIngameWidth` returns the width of the in-game widget `widget` in interface coordinates, from the width getter of its type.

- `gc::getIngameHeight` returns the height of the in-game widget `widget` in interface coordinates, from the height getter of its type.

- `gc::getMinimapHeight` returns the height of the minimap `minimap` in the minimap state `state` (`minimapStateSmall` or `minimapStateLarge`).

- `gc::getMinimapPositionSlot` returns a pointer to the stored position (`x`, `y`) of `minimap` in the minimap state `state`, through which the caller can change the position.

- `gc::getMinimapWidth` returns the width of the minimap `minimap` in the minimap state `state`.

- `gc::handleNormalModeKeys` runs the normal mode key handler of the game, without the view mouse handler, and returns the next mode, such as `modeStays`.

- `gc::placeCountdown` moves the countdown widget to the top left corner of the layout, or to the bottom left corner when `isTop` is false.

- `gc::selectSquads` selects or deselects the squad `squadNumber`, or every squad with members for `allSquadsNumber`.

- `gc::setCursorEntity` sets the entity under the cursor (`interfaceCursorEntityId`) to `id`, or to none for `noEntityId`.

- `gc::getCursorPoint` returns the ground point under the cursor: x, height, y.

- `gc::getExtraButtonOffsets` returns `extraButtonCount` pairs: x from the right edge, then y.

- `gc::getLeftClickMovementSlot` returns a pointer to the console variable `leftclickmovement`, through which the caller can change the variable.

- `gc::getSquadsSelectableFlags` returns a byte per squad number, nonzero when the squad is selectable.

- `gc::isCameraMoveAllowed`, `gc::isTiltAllowed`, `gc::isSelectAllowed`, `gc::isSquadTrackingAllowed`, and `gc::isYawAllowed` return whether the byte flags set by the mission scripts, such as `EnableCameraMovement`, are nonzero.

- `gc::getMinimapSizeEntry` returns the entry of the minimap state `state` in the table of shown square sizes (`minimapSizesAddress`).
