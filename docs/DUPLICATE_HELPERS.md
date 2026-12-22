# Duplicated helpers

This list holds the functions and constants that the project defined more than once, found on 2026-12-15. A script compared the token sequences of all 1,736 functions and the names of all constants. Each entry below was then read by hand. Shape matches that do the same job by chance, such as the hook installers and the field accessors of `game_object.h`, are not listed. All entries were merged on 2026-12-15, except the matches in the last section.

## Functions that did the same job

| Job | Removed copies | Single version |
|---|---|---|
| Read the map position of an entity | `readEntityPosition` in crush.cpp and bridge.cpp, `getEntityGroundPoint` in dropship_reinforce.cpp, `getEntityPoint` in apc_exit.cpp, and inline reads in dropship_heal.cpp and dropship_server.cpp | `gc::readEntityPosition` in mod/game/gc_entities.h |
| Write to write-protected memory | `core::writeGameCode`, `scale::writeProtected`, `writeEntry` in profiler.cpp and hardware_transform.cpp, `writeMethod` in ui_scale.cpp, `writeImport` in texture_switch.cpp, and the protected writes in loader/patch.cpp | `memory::writeProtected` and `memory::writeFunctionPointer` in mod/base/protected_memory.h |
| Patch game code after a check of the original bytes, and restore it | the patch code of heal_beams.cpp, large_textures.cpp, terrain_detail.cpp, and resolution.cpp | `core::installPatches` and `core::removeAllPatches` in mod/core/core.h |
| Read the steady clock in seconds | `prof::readClockSec`, `workers::readClockSec`, and the counter reads in overlay.cpp | `timer::readClockSec` in mod/base/timer.h |
| Test whether two segments cross, and measure the distance from a point to a segment | `doSegmentsCross`, `getClosestSegmentPoint`, and `measurePointSegmentDistance` in motion_prediction.cpp, `doSegmentsCross` in simulator squad.cpp, `measureSegmentDistance` in simulator physics.cpp | `segment::doCross`, `segment::getClosestPoint`, and `segment::measureDistance` in mod/base/segment.h |
| Find the squad member closest to a point | `findFrontUnitIndex` in bridge.cpp, `coord::findFrontMember` in trial_routes.cpp, `findClosestMember` in simulator squad.cpp | `sim::findClosestMember` in mod/pathfinding/sim.h |
| Measure the length of a polyline | `route::measurePointsLength` in route.cpp, `measurePathLength` in training_orders.cpp | `segment::measureTotalLength` in mod/base/segment.h |
| Parse a number or trim a text | `trimSpaces` in loader/exe_check.cpp and main/config.cpp, `readWholeNumber` and `readNumber` in config.cpp, the number parsing in simulator sim.cpp | `trimSpaces`, `readWholeNumber`, and `readNumber` in mod/base/text.h |
| Split a settings line into its name and value | `splitSettingLine` in main/config.cpp, the loop of `readExeCheckSetting` in loader/exe_check.cpp | `splitSettingLine` in mod/base/text.h |
| Limit an index to a range | `clampCell` in fog_of_war.cpp, `clampIndex` in grass_ground.cpp, the clamp in `findCellCoordinate` in grass_trample.cpp, `getClampedCell` in simulator metrics.cpp | `std::clamp` |
| Find the fraction of light that the clouds let through at a map cell | `grass::findCloudLevel` in grass_ground.cpp, `findCloudLevel` in terrain_renderer.cpp | `scene::findCloudLightFraction` in mod/graphics/scene_view.h |
| Test whether a point lies inside the map margins | `isInsideWorld` in simulator route_finder.cpp, `isInsideMap` in training_orders.cpp | `sim::isInsideMap` in mod/pathfinding/sim.h, with the margin as a parameter |
| Find the settings field of a setting | `getSettingField` in config.cpp, and `getField` in a unit test that was later deleted | `settings::getField` in mod/core/settings.h |
| Trace the outline of blocking terrain | `traceLeft` and `traceRight` in path_search.cpp, mirror copies of about 800 tokens each | `traceObstacle` with a `TraceSide` parameter. The search check gives the same paths on 10 maps, and the search time did not change. |

## General helpers that were inside a feature

| Helper | Old place | New place |
|---|---|---|
| `smoothStep`, a smooth step from 0 to 1 | grass_ground.h | mod/base/fast_math.h |
| `keyDownBit` and the key state tests | reverse_order.cpp, texture_switch.cpp, screenshot.cpp, core.cpp | `keyboard::isKeyDown` and `keyboard::isNewPress` in mod/base/keyboard.h |

## Constants that were defined in several files

| Constant | Single version |
|---|---|
| `TNL_HAL_DEVICE_GUID` and the other DirectX GUIDs | `directx::` in mod/core/directx_vtables.h |
| `ALPHA_SHIFT`, `ALPHA_MASK`, and the other `D3DCOLOR` channel constants | `directx::` in mod/core/directx_vtables.h |
| `opaqueAlpha` (1.0) | `gc::opaqueAlpha` in mod/game/gc_drawing.h |
| `percentPerWhole` (100) | mod/base/fast_math.h |
| `WORLD_MIN_METERS` and `WORLD_MAX_METERS` | `gc::mapEdgeMarginM` in mod/game/gc_movement.h, with `gc::mapSideM` |
| `boardingRadiusFactor` | `gc::boardingRadiusFactor` in mod/game/gc_movement.h |

## Copies found by the duplicate check

`tools/check_duplicates.py` found these copies after the first merge. They were merged on 2026-12-15 too. The match of functions that use the same names found the four rows that start with "Find when two predicted formations meet". The check also found the last two, but the accepted list had held them apart.

| Job | Removed copies | Single version |
|---|---|---|
| Side length of the map in meters | `MAP_METERS` in grass_trample.cpp, `sim::MAP_SIZE_M` in sim.h | `gc::mapSideM` in mod/game/gc_path_search.h |
| Knuth's multiplicative hash factor | `HASH_MULTIPLIER_X` in smoothing.cpp, `SEED_HASH_MULTIPLIER` in simulator scenarios.cpp, `NEURAL_SEED_MULTIPLIER` in simulator sim.cpp | `hashing::knuthFactor` in mod/base/hashing.h |
| Save a number setting with two decimals | `saveScaleLine` in ui_scale.cpp, the save in `applyVolume` in ai_voice_volume.cpp | `settings::saveNumberLine` in mod/core/settings.h |
| Find the in-game interface of the client session | `findIngameInterface` in ui_scale.cpp, the reads in overlay.cpp, fog_of_war.cpp, and grass_ground.cpp | `gc::findClientSession` and `gc::findIngameInterface` in mod/game/gc_sessions.h |
| Find when two predicted formations meet | `findPassWindow` in moving_ahead.cpp, the loop of `coord::doMotionsMeet` in motion_prediction.cpp | `coord::findMeetWindow` in mod/pathfinding/coordination/motion_prediction.h |
| Draw a random map point | the draw in `drawFreePoint` in simulator search_check.cpp | `finder::drawMapPoint` in simulator/src/simulator.h |
| Grow a cell box by the clearance limit | the box growth for each terrain class in maps.cpp | one box growth per call in `lowerMapClearance` and `raiseMapClearance` in maps.cpp, which loop over the classes since 2026-12-21 |
| Find the closest blocked point around a point | the cell scans in `maps::isCircleClear` in maps.cpp and `findAwayDirection` in smoothing.cpp | `maps::findClosestBlockedPoint` in mod/pathfinding/pathfinding.h |
| Read the seen level at a map position | `fog::findShownSeenShare` in fog_of_war.cpp, which differed only in the value while the fog is off | `fog::findSeenFraction` in mod/graphics/fog/fog_of_war.h, with that value as a parameter |
| Order places from left to right | the same comparison inside `compareFrontFirst` in group_places.cpp | `compareLeftFirst`, which `compareFrontFirst` calls |

## Matches that stay apart

`maxQuads`, `maxTiles`, `maxGroupSquads`, `NUMBER_TEXT_SIZE`, `neighborCount`, `maxSpotAttempts`, and `followGapM` appear in more than one file, but each copy is a separate choice of its file. `tools/accepted_duplicates.txt` gives the reason for each of them, and for the functions that only look alike. `tools/check_duplicates.py` reads that list ([ARCHITECTURE.md](ARCHITECTURE.md#duplicate-check)).
