# Structure of gameplay/dropship/

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables; a name in brackets is a static local of its function. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp -- drop::installCallHooks, drop::noteMapLoaded, drop::queueCallBadge --> dropship_call.cpp
core.cpp -- drop::installFactionFix --> dropship_faction.cpp
core.cpp -- drop::installHealHooks --> dropship_heal.cpp
core.cpp -- drop::storeBlockedDiscs, drop::restoreBlockedDiscs --> dropship_server.cpp
dropship_faction.cpp, dropship_server.cpp -- maps::getMapName --> maps.cpp (outside the folder)

Calls between the files:
dropship_call.cpp   -- drop::handleRetreatKey, drop::installGuardHooks, drop::isCalledUnderCursor --> dropship_guard.cpp
dropship_call.cpp   -- drop::installReinforceHook --> dropship_reinforce.cpp
dropship_call.cpp   -- drop::findStanding, drop::installServerHooks --> dropship_server.cpp
dropship_call.cpp   -- drop::installVisualHooks --> dropship_visual.cpp
dropship_guard.cpp  -- drop::isLanded --> dropship_server.cpp
dropship_heal.cpp   -- drop::isCallOn --> dropship_call.cpp
dropship_server.cpp -- drop::healNear --> dropship_heal.cpp
dropship_server.cpp -- drop::reinforceNear --> dropship_reinforce.cpp
dropship_visual.cpp -- drop::findCalledServerShip, drop::isLanded --> dropship_server.cpp

Variables shared between the files and with other folders: none.
Includes between the files:
  dropship_call.cpp includes dropship.h
  dropship_guard.cpp includes dropship.h
  dropship_heal.cpp includes dropship.h
  dropship_reinforce.cpp includes dropship.h
  dropship_server.cpp includes dropship.h
  dropship_visual.cpp includes dropship.h
```

## dropship_call.cpp: handles the player side of the dropship call

```
hookWidgetUpdate: ButtonBox, CallState, HasLoggedShownButton, Orig -- isCallOn, isMissionRunning (bridge.cpp), writeLog (mod.h)
  |-- getDropshipButtons
  |-- countRemainingCalls
  |-- hasSquadsAboard
  |-- showCallButton
  `-- readWidgetBox
hookNormalModeInput: CallConfig, CallState, IsCallPlacing, IsGuardClickOn, Orig -- isCallOn, handleRetreatKey (dropship_guard.cpp),
                     isMissionRunning (bridge.cpp)
  |-- isLandingChoiceOn -- getDropshipButtons
  `-- handleLandingClick(CallConfig, IsCallPlacing, CallState) -- isMissionRunning (bridge.cpp), writeLog (mod.h)
        |-- clearActiveDropshipButtons -- getDropshipButtons
        `-- callDropship -- blockMapDisc (maps.cpp), writeLog (mod.h)
              |-- getCursorGroundPoint
              |-- findLandingProblem [problem] -- isGroundExplored (fog_of_war.cpp)
              |     |-- isDiscOnMap
              |     |-- measureHeightRange
              |     `-- hasLandingRoom
              |-- createServerDropship -- writeLog (mod.h)
              |-- getDropshipButtons
              `-- countRemainingCalls
hookNormalModeEvents: Orig -- isCallOn, isMissionRunning (bridge.cpp), writeLog (mod.h)
  |-- hasSquadsAboard
  `-- clearActiveDropshipButtons
hookCursorUpdate: CallConfig, CallRings, IsCallPlacing, IsGuardClickOn, KeptFreeSpotTexture, KeptRangeRingTexture,
                  KeptTakenSpotTexture, Orig -- isCallOn, isCalledUnderCursor (dropship_guard.cpp), drawRings (force_fire_ring.cpp),
                  getOrLoad (game_textures.cpp), buildGroundRing, drawGroundRing (gc_markers.cpp)
  |-- getInterfaceOfCursor
  |-- isLandingChoiceOn
  |-- findSelectedKinds
  |-- findHoveredDropship -- findStanding (dropship_server.cpp)
  |     `-- getCursorGroundPoint
  |-- drawDropshipRangeRings(KeptRangeRingTexture, CallRings) -- getOrLoad (game_textures.cpp),
  |                                                              buildGroundRing, drawGroundRing (gc_markers.cpp)
  |-- getCursorGroundPoint
  `-- findLandingProblem(CallConfig, IsCallPlacing)
hookCollisionObjectConstruct: IsCallPlacing, Orig
noteMapLoaded: CallState
isCallOn: CallConfig
queueCallBadge: ButtonBox, CallState -- queueBadgeText (overlay.cpp)
installCallHooks: CallConfig, IsGuardClickOn, Orig -- installGuardHooks (dropship_guard.cpp), installReinforceHook (dropship_reinforce.cpp),
                  installServerHooks (dropship_server.cpp), installVisualHooks (dropship_visual.cpp), writeLog (mod.h)
```

## dropship_faction.cpp: fixes the dropship model of mission script dropships

```
hookServerDropshipConstruct: Orig -- getMapName (maps.cpp), writeLog (mod.h)
  `-- isWrongFactionDrop
installFactionFix: Orig -- writeLog (mod.h)
```

## dropship_guard.cpp: turns a right click on a called dropship into a guard order

```
hookOrderBuilder: Orig -- isCalledUnderCursor, writeLog (mod.h)
hookSquadMove: Orig -- isLanded (dropship_server.cpp)
  `-- pushOutOfDropshipDisc
isCalledUnderCursor -- isLanded (dropship_server.cpp)
handleRetreatKey: IsRangeKeyMoved, Orig
  |-- updateRangeKeyBinding(IsRangeKeyMoved) -- writeLog (mod.h)
  `-- giveRetreatOrder(Orig) -- writeLog (mod.h)
        |-- isRetreatKeyPressed
        |-- findSelectionCenter
        `-- findNearestCalledDropship -- isLanded (dropship_server.cpp)
installGuardHooks: Orig -- writeLog (mod.h)
```

## dropship_heal.cpp: heals the allied units around standing called dropships

```
hookHealerUpdate: HasLoggedCommandApcSkip, Orig -- isCallOn (dropship_call.cpp), writeLog (mod.h)
hookSetPower: Orig -- isCallOn (dropship_call.cpp)
  `-- startModelAnimation
healNear: HealRoundStartSec, SquadsDamage -- sumCombatTotals (dropship.h), writeLog (mod.h)
  |-- findHealRays
  |-- updateSquadDamage(SquadsDamage) -- sumCombatTotals (dropship.h)
  |-- healMember
  `-- showHealRay
        |-- findLandedDropship
        `-- createHealRay
installHealHooks: Orig -- writeLog (mod.h)
```

## dropship_reinforce.cpp: brings back lost squad members near a standing called dropship

```
hookSetControlledEntities: Orig, PendingMemberLists
  `-- takePendingMemberList(PendingMemberLists)
installReinforceHook: Orig
reinforceNear: MemberWaits, PendingMemberLists
  |-- isReinforcingState
  |-- findMemberInRange
  |-- updateMemberWait(MemberWaits) -- sumCombatTotals (dropship.h)
  |     `-- getMemberIntervalSec
  `-- bringBackMember(PendingMemberLists) -- writeLog (mod.h)
        |-- findFreePoint -- isCircleClear (maps.cpp)
        |     `-- overlapsMember
        |-- addMemberAt
        `-- repeatSquadOrder -- noteSquadRefilled (bridge.cpp)
```

## dropship_server.cpp: handles the server side of the dropship call

```
hookServerDropshipUpdate: IsReinforcementActive, NextSpotIndex, Orig, Spots -- healNear (dropship_heal.cpp),
                          reinforceNear (dropship_reinforce.cpp), isCalledServerDropship (gc_dropships.cpp), writeLog (mod.h)
  `-- createLandedDropship(Spots, NextSpotIndex) -- writeLog (mod.h)
        |-- findLandedDropshipType
        |-- recordLandedSpot
        `-- findPlayerClient
hookEntityDie: Orig
  `-- markDestroyedDropship -- isCalledServerDropship (gc_dropships.cpp), unblockMapDisc (maps.cpp), writeLog (mod.h)
        `-- findLandedDropshipType
findStanding -- isCalledServerDropship (gc_dropships.cpp)
findCalledServerShip -- isCalledServerDropship (gc_dropships.cpp)
isLanded: Spots
storeBlockedDiscs -- getMapName, getBlockedDiscTable (maps.cpp)
restoreBlockedDiscs -- getBlockedDiscTable (maps.cpp), writeLog (mod.h)
installServerHooks: IsReinforcementActive, NextSpotIndex, Orig, Spots -- writeLog (mod.h)
  `-- restoreLandedSpots(Spots, NextSpotIndex) -- isCalledServerDropship (gc_dropships.cpp), writeLog (mod.h)
        |-- findLandedDropshipType
        `-- recordLandedSpot
```

## dropship_visual.cpp: keeps the visual of a called dropship on the ground

```
hookDropshipVisualUpdate: EngineFades, Orig, SilentEmitterVtable, VisualConfig -- findCalledServerShip (dropship_server.cpp)
  |-- noteMovingVisual(VisualConfig) -- noteMovingDropshipModels (fog_models.cpp), noteDownwash (grass_wind.cpp)
  |-- forgetEngineFade(EngineFades)
  |-- fadeEngineSound(EngineFades, SilentEmitterVtable)
  |     |-- updateEngineFade
  |     |-- copyVtableWithSlot
  |     `-- findEngineChannel
  |-- holdModelAnimation
  `-- detachModelEffects
hookClientModelCreate: NoDrawModelVtable, Orig -- isLanded (dropship_server.cpp), writeLog (mod.h)
  `-- copyVtableWithSlot
hookClientEntityDeath: Orig -- isLanded (dropship_server.cpp), writeLog (mod.h)
installVisualHooks: Orig, VisualConfig -- writeLog (mod.h)
```

## dropship.h: the squad and spot helpers shared by the dropship files

```
getSessionSquads -- getPointerArray (game_object.h)
isSameSpot -- squared (fast_math.h), vecLenSquared, vecSub (vector.h)
isAircraftType -- readByte (game_object.h)
sumCombatTotals -- getSquadMembers (gc_squads.h), readFloat, readI16, readPointer (game_object.h)
```
