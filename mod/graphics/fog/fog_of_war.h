// This header declares the fog of war functions shared by fog_of_war.cpp, fog_minimap.cpp, the
// grass, and the 2D image draw hook (hd_fonts.cpp). The fog of war blacks out the ground that the
// local player's team and its allies have not explored, with the models and grass on it, and
// darkens the explored ground that they do not see in the current frame (hidden ground). With
// `fog_of_war_gray_only` on, unexplored ground counts as hidden. While the `fog_of_war` setting is
// off, or outside a mission, the light fractions are 1 and nothing is hidden.
#pragma once

#include <cstdint>

#include "core_api.h"
#include "gc_drawing.h"

// Fog of war (fog_of_war.cpp and fog_minimap.cpp).
namespace fog {

// `fog::findLightFactor` returns the light fraction of the ground at (`x`, `y`) in meters: 0
// unexplored or off the map, 1 seen, and about 0.4 hidden, where it cancels the cloud shadow.
float findLightFactor(float x, float y);

// `fog::findCloudlessLightFactor` returns the light fraction without cloud shadows at (`x`, `y`):
// 0 unexplored or off the map, 0.4 hidden, 1 seen, with soft edges. Used by the minimap cover.
float findCloudlessLightFactor(float x, float y);

// `fog::findSeenFraction` returns the seen level at (`x`, `y`) in the current frame, from 0 to 1,
// or `fogOffFraction` with `fog_of_war` off or outside a mission.
float findSeenFraction(float x, float y, float fogOffFraction);

// `fog::isUnitHidden` tells whether the fog hides the unit of `team` and unit type `typeObject`
// at (`x`, `y`): an animal, or a unit not allied to the local player's team, on hidden ground.
bool isUnitHidden(uint8_t team, const void *typeObject, float x, float y);

// `fog::readGameHeightmap` returns the game's heightmap of `terrain`, also during the terrain
// draw, while the terrain heightmap pointer (`+0x10`) points to the shown copy of the fog of war.
const uint8_t *readGameHeightmap(const void *terrain);

// `fog::drawModelsByLight` draws the list at `ModelsField` lit by its ground, skipping buildings
// on unexplored ground, or with `isSceneList` all models there and hidden enemies and animals.
void drawModelsByLight(gc::DrawModelListFunction drawModels,
                       void *view,
                       int countOffset,
                       gc::Field_<void **> ModelsField,
                       bool isSceneList);

// `fog::drawImageWithCover` draws the 2D item `item` through `drawImage`; for the queued minimap
// image, with `fog_of_war` on, it draws the image opaque, then the minimap cover over it.
void drawImageWithCover(gc::DrawImageFunction drawImage, void *renderer, void *item);

// `fog::installMinimapHook` hooks the minimap draw (0x4c92f0), so that with `fog_of_war` on, a
// cover darkens the minimap as the fog darkens the terrain. Logs a failure.
void installMinimapHook(api::InstallHookFunction installGameHook);

}
