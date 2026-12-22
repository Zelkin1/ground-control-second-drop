// This header declares the model draws of the fog of war (fog_models.cpp), called only by
// fog_of_war.cpp, and the vision levels of the map cells, filled by fog_of_war.cpp and read by
// both files.
#pragma once

#include <cmath>
#include <cstdint>
#include <span>

#include "core_api.h"
#include "settings.h"
#include "gc_drawing.h"

namespace fog {

constexpr int maxLevel = 255;                  // full explored, seen, or light level of a cell
constexpr int halfLevel = 128;                 // lowest level of explored or seen ground
constexpr int unexploredLightLevel = 0;        // lightmap level of unexplored cells: black
constexpr int hiddenLightLevel = 102;          // 0.4 light of hidden ground; half was too bright

// Vision levels of each map cell, row by row (index `cellY * gc::mapSideCells + cellX`).
struct CellsVisionLevels_ {
    int explored[gc::mapCellCount] = {};        // highest level revealed since the map load
    int seen[gc::mapCellCount] = {};            // highest level revealed in the current frame
    int light[gc::mapCellCount] = {};           // lightmap scale in the shown heightmap
};

// `fog::interpolateLevelFraction` returns the level in `cellsLevel` (a `CellsVisionLevels_` array)
// at (`x`, `y`) in meters, blended bilinearly from the 4 nearest cells: 0 to 1, or 0 off the map.
inline float interpolateLevelFraction(std::span<const int, gc::mapCellCount> cellsLevel,
                                      float x,
                                      float y) {

    float cellXPos = x / gc::mapCellM;
    float cellYPos = y / gc::mapCellM;
    int cellX = static_cast<int>(std::floor(cellXPos));
    int cellY = static_cast<int>(std::floor(cellYPos));

    bool isInsideX = cellX >= 0 && cellX + 1 < gc::mapSideCells;
    bool isInsideY = cellY >= 0 && cellY + 1 < gc::mapSideCells;
    if (!isInsideX || !isInsideY)
        return 0.0f;

    float xWeight = cellXPos - cellX;
    float yWeight = cellYPos - cellY;

    int lowIndex = cellY * gc::mapSideCells + cellX;
    int highIndex = lowIndex + gc::mapSideCells;

    float lowRowLevel =
        cellsLevel[lowIndex] + (cellsLevel[lowIndex + 1] - cellsLevel[lowIndex]) * xWeight;
    float highRowLevel =
        cellsLevel[highIndex] + (cellsLevel[highIndex + 1] - cellsLevel[highIndex]) * xWeight;
    float levelFraction = (lowRowLevel + (highRowLevel - lowRowLevel) * yWeight) / maxLevel;
    return levelFraction;
}

// `fog::installPolygonHook` hooks the polygon draw (renderer slot 37, 0x434910), so that the
// static props of each model draw are dimmed to the light step of that draw. Logs a failure.
void installPolygonHook(api::InstallHookFunction installGameHook);

// `fog::takeNotedDropshipModels` makes the model draws show at full light the dropship models
// noted since its previous call. Called at each frame, also outside a mission.
void takeNotedDropshipModels();

// `fog::noteModelFrame` updates the model light fades from `CellsVisionLevels` and the model lists
// for the local team byte `playerTeam`, once per mission frame; `isNewMap` restarts the fades.
void noteModelFrame(const CellsVisionLevels_ &CellsVisionLevels,
                    const settings::ModConfig_ &Config,
                    uint8_t playerTeam,
                    bool isNewMap);

// `fog::drawModelsLit` draws the model list at `ModelsField` by light step through `drawModels`,
// without the models the fog must not show; a list over 8192 models is drawn unchanged.
void drawModelsLit(gc::DrawModelListFunction drawModels,
                   void *view,
                   int countOffset,
                   gc::Field_<void **> ModelsField,
                   bool isSceneList);

}
