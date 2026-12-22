#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <span>
#include <tuple>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "graphics.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_entities.h"
#include "gc_screen.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "fog_models.h"
#include "directx_vtables.h"

using namespace std;

// This file draws each model in the fog of war at the light of its ground, as a light step from
// black (0) to full light (60), and leaves out the models that the fog must not show, such as
// enemies on hidden ground. fog_of_war.cpp calls its functions with the vision levels of the map
// cells in the current frame.
//
// Each frame, `fog::noteModelFrame` lists the building and unit models of the client entities
// and fades the model light of each map cell. Each draw of a model list then sorts the models
// into groups by light step and draws one group at a time, while the polygon hook dims the vertex
// colors of the static props in the group to its step.

namespace {

constexpr int maxDropshipModels = 64;        // ship and shadow models of up to 32 dropships
constexpr int maxShownModels = 8192;         // longer model lists are drawn without the fog of war
// Model light steps: black and 60 above it, so that hidden ground (light 0.4) is at step 24.
constexpr int lightStepCount = 61;
constexpr int fullLightStep = lightStepCount - 1;
constexpr float modelFadeSec = 0.5f;        // duration of a model light fade
constexpr int noLightStep = -1;             // light step of a model left out of the draw

// Original game function that the hook of this file replaces.
struct Originals_ {
    gc::DrawPolygonFunction drawPolygon = nullptr;
};

// Models of the entities, in the order added: client entities, and dropships shown at full light.
struct EntitiesModelList_ {
    // Units, buildings, and the enemy units and animals on hidden ground, found once per frame.
    const void *units[gc::maxClientEntities] = {};
    const void *buildings[gc::maxClientEntities] = {};
    const void *hiddenUnits[gc::maxClientEntities] = {};
    // Dropships shown in the current frame, and those noted since the previous `fog::noteFrame`.
    const void *dropships[maxDropshipModels] = {};
    const void *notedDropships[maxDropshipModels] = {};
};

// Model light fade of one map cell.
struct ModelLightFade_ {
    int start = 0;             // light level at the fade start
    int target = 0;            // light level at the fade end
    float startSec = 0;        // fade start on the game clock
};

constinit Originals_ Orig;
constinit EntitiesModelList_ EntitiesModelList;
constinit ModelLightFade_ CellsModelFade[gc::mapCellCount];

constinit int PolygonLightStep = fullLightStep;

constinit void *ShownModels[maxShownModels] = {};


// `hasModel` tells whether `listedModels`, which end at their first null entry, hold `model`.
bool hasModel(span<const void *const> listedModels, const void *model) {
    for (const void *listedModel : listedModels) {
        if (!listedModel)
            return false;
        if (listedModel == model)
            return true;
    }
    return false;
}


// `findFadedLightLevel` returns the model light level of `ModelLightFade` at the game clock time
// `nowSec`, blended linearly from the fade start light to the target light.
float findFadedLightLevel(const ModelLightFade_ &ModelLightFade, float nowSec) {
    float elapsedSec = nowSec - ModelLightFade.startSec;
    float doneFraction = clamp(elapsedSec / modelFadeSec, 0.0f, 1.0f);

    float level =
        ModelLightFade.start + (ModelLightFade.target - ModelLightFade.start) * doneFraction;
    return level;
}


// `updateModelFades` starts a fade at `nowSec` in each cell of `CellsModelFade` whose target light
// from `CellsVisionLevels` changed, or with `isReset` starts every cell at its target light.
void updateModelFades(span<ModelLightFade_, gc::mapCellCount> CellsModelFade,
                      const fog::CellsVisionLevels_ &CellsVisionLevels,
                      float nowSec,
                      bool isGrayOnly,
                      bool isReset) {

    // Cells fade outside the camera field of view.
    for (int i = 0; i < gc::mapCellCount; i++) {
        bool isBlack = CellsVisionLevels.explored[i] < fog::halfLevel && !isGrayOnly;
        int targetLevel =
            CellsVisionLevels.seen[i] < fog::halfLevel ? fog::hiddenLightLevel : fog::maxLevel;
        if (isBlack)
            targetLevel = fog::unexploredLightLevel;

        if (targetLevel == CellsModelFade[i].target && !isReset)
            continue;

        // Starting from the current light avoids a jump when the target changes mid-fade.
        float startLevel = targetLevel;
        if (!isReset)
            startLevel = findFadedLightLevel(CellsModelFade[i], nowSec);

        CellsModelFade[i].start = lround(startLevel);
        CellsModelFade[i].target = targetLevel;
        CellsModelFade[i].startSec = nowSec;
    }
}


// `collectEntityModels` fills `EntitiesModelList` with the models of buildings and units, and of
// animals and of units not allied to `playerTeam` on ground hidden in `CellsVisionLevels`.
void collectEntityModels(EntitiesModelList_ &EntitiesModelList,
                         const fog::CellsVisionLevels_ &CellsVisionLevels,
                         uint8_t playerTeam) {

    // The null entries end the lists; an entity goes into at most one of units and buildings.
    ranges::fill(EntitiesModelList.units, nullptr);
    ranges::fill(EntitiesModelList.buildings, nullptr);
    ranges::fill(EntitiesModelList.hiddenUnits, nullptr);
    int unitCount = 0;
    int buildingCount = 0;
    int hiddenUnitCount = 0;

    // Only client entities link a drawn model to its unit (docs/game/sessions.md).
    const gc::ClientEntity_ *const *Entities = gc::getClientEntities();
    for (int i = 0; i < gc::maxClientEntities; i++) {
        if (!Entities[i] || !Entities[i]->type || !Entities[i]->model)
            continue;

        if (Entities[i]->type->moverType == gc::moverTypeBuilding) {
            EntitiesModelList.buildings[buildingCount] = Entities[i]->model;
            buildingCount++;
            continue;
        }
        EntitiesModelList.units[unitCount] = Entities[i]->model;
        unitCount++;

        bool isAllied = gc::isAlliedTeam(&Entities[i]->team, &playerTeam);
        if (isAllied && Entities[i]->type->animalKind == 0)
            continue;

        float seenFraction = fog::interpolateLevelFraction(
            CellsVisionLevels.seen, Entities[i]->shownX, Entities[i]->shownY);
        if (seenFraction * fog::maxLevel < fog::halfLevel) {
            EntitiesModelList.hiddenUnits[hiddenUnitCount] = Entities[i]->model;
            hiddenUnitCount++;
        }
    }
}


// `findCellFadedLightStep` returns the light step in `CellsModelFade` of the cell nearest to
// (`x`, `y`) at `nowSec` on the game clock, and whether its ground is explored; black off the map.
tuple<int, bool> findCellFadedLightStep(
    span<const ModelLightFade_, gc::mapCellCount> CellsModelFade,
    float nowSec,
    float x,
    float y) {

    int cellX = lround(x / gc::mapCellM);
    int cellY = lround(y / gc::mapCellM);
    bool isInsideX = cellX >= 0 && cellX < gc::mapSideCells;
    bool isInsideY = cellY >= 0 && cellY < gc::mapSideCells;
    if (!isInsideX || !isInsideY)
        return {};

    int index = cellY * gc::mapSideCells + cellX;
    float level = findFadedLightLevel(CellsModelFade[index], nowSec);
    int step = lround(level * fullLightStep / fog::maxLevel);

    // Counted as explored from the fade start, so that a building fades in from black.
    bool isExplored = CellsModelFade[index].target != fog::unexploredLightLevel;
    return {step, isExplored};
}


// `findModelLightStep` returns the light step of `model` in the scene list (`isSceneList`) or
// another list from the light of its ground, or `noLightStep` when the fog must not show it.
int findModelLightStep(const EntitiesModelList_ &EntitiesModelList,
                       int groundStep,
                       bool isGroundExplored,
                       const void *model,
                       bool isSceneList) {

    // Dropships that land, stand, or take off show at full light on any ground, even unexplored.
    if (hasModel(EntitiesModelList.dropships, model))
        return fullLightStep;

    // A black building on unexplored ground would show where the enemy built.
    if (!isSceneList) {
        bool isHidden = hasModel(EntitiesModelList.buildings, model) && !isGroundExplored;
        int step = isHidden ? noLightStep : groundStep;
        return step;
    }
    // The scene draw (0x42a750) fully lights props on unexplored ground; hidden units never show.
    if (!isGroundExplored || hasModel(EntitiesModelList.hiddenUnits, model))
        return noLightStep;

    bool isUnit = hasModel(EntitiesModelList.units, model);
    int step = isUnit ? fullLightStep : groundStep;
    return step;
}


// `dimColor` scales the red, green, and blue bytes of the diffuse color `argb` by the fraction of
// full light that `step` gives, and leaves its alpha unchanged.
uint32_t dimColor(uint32_t argb, int step) {
    uint32_t red = RGBA_GETRED(argb) * step / fullLightStep;
    uint32_t blue = RGBA_GETBLUE(argb) * step / fullLightStep;
    uint32_t green = RGBA_GETGREEN(argb) * step / fullLightStep;
    uint32_t dimmedArgb = RGBA_MAKE(red, green, blue, RGBA_GETALPHA(argb));
    return dimmedArgb;
}


// `hookDrawPolygon` draws the polygon of the clipper in place of renderer slot 37, with its
// diffuse colors dimmed to `PolygonLightStep`: static prop colors skip the color table (0x6ade00).
void __thiscall hookDrawPolygon(gc::Renderer_ *GameRenderer) {
    const gc::GameSettings_ *GameSettings = gc::readSettings();
    int count = GameSettings->polygonVertexCount;
    bool isDimmed = PolygonLightStep < fullLightStep;

    // A count outside the pointer array would read past it and overflow `DimmedVertices`.
    bool isCountValid = count > 0 && count <= gc::maxPolygonVertices;
    if (!isDimmed || !isCountValid) {
        Orig.drawPolygon(GameRenderer);
        return;
    }
    // Like slot 37, the hook draws the copied vertices as one triangle fan through the device.
    gc::PolygonVertex_ DimmedVertices[gc::maxPolygonVertices];
    for (int i = 0; i < count; i++) {
        DimmedVertices[i] = *GameSettings->polygonVertices[i];
        DimmedVertices[i].diffuse = dimColor(DimmedVertices[i].diffuse, PolygonLightStep);
    }
    GameRenderer->device->DrawPrimitive(D3DPT_TRIANGLEFAN, gc::polygonVertexFormat, DimmedVertices,
                                        static_cast<DWORD>(count), 0);
}


// `countLightGroups` returns how many models have each light step in `modelsStep`, and the index
// in the shown model list where each group starts, after the groups of the darker steps.
tuple<array<int, lightStepCount>, array<int, lightStepCount>> countLightGroups(
    span<const int> modelsStep) {

    array<int, lightStepCount> groupsModelCount = {};
    for (int step : modelsStep) {
        if (step != noLightStep)
            groupsModelCount[step]++;
    }
    array<int, lightStepCount> groupsStartIndex = {};
    exclusive_scan(groupsModelCount.begin(), groupsModelCount.end(), groupsStartIndex.begin(), 0);
    return {groupsModelCount, groupsStartIndex};
}


// `fillShownModels` copies each shown model of `models` to the group of its step in `modelsStep`,
// in `shownModels` from the starts in `groupsStartIndex`, in list order within each group.
void fillShownModels(span<void *> shownModels,
                     span<void *const> models,
                     span<const int> modelsStep,
                     span<const int, lightStepCount> groupsStartIndex) {

    int stepsNextIndex[lightStepCount];
    ranges::copy(groupsStartIndex, stepsNextIndex);
    for (int i = 0; i < ssize(models); i++) {
        int step = modelsStep[i];
        if (step == noLightStep)
            continue;

        int shownIndex = stepsNextIndex[step];
        stepsNextIndex[step]++;
        shownModels[shownIndex] = models[i];
    }
}

}        // --------------------- END namespace ---------------------


// `fog::drawModelsLit` finds the light step of each model, sorts the models into one group per
// step in `ShownModels`, and draws each group with `PolygonLightStep` set to its step.
void fog::drawModelsLit(gc::DrawModelListFunction drawModels,
                        void *view,
                        int countOffset,
                        gc::Field_<void **> ModelsField,
                        bool isSceneList) {

    gc::GameSettings_ *GameSettings = gc::readSettings();
    int modelCount = gc::readInt(GameSettings, countOffset);

    // A count outside `modelSlotsStep` and `ShownModels` would read and write past them.
    bool isCountValid = modelCount >= 0 && modelCount <= maxShownModels;
    if (!isCountValid) {
        drawModels(view);
        return;
    }
    void **gameModels = gc::readPointer(GameSettings, ModelsField);
    float nowSec = static_cast<float>(gc::readGameClockSec());

    int modelSlotsStep[maxShownModels];
    auto modelsStep = span(modelSlotsStep, modelCount);
    for (int i = 0; i < modelCount; i++) {
        auto DrawnModel = static_cast<const gc::Model_ *>(gameModels[i]);
        auto [groundStep, isGroundExplored] =
            findCellFadedLightStep(CellsModelFade, nowSec, DrawnModel->x, DrawnModel->y);
        modelsStep[i] = findModelLightStep(EntitiesModelList, groundStep, isGroundExplored,
                                           gameModels[i], isSceneList);
    }
    auto models = span(gameModels, modelCount);
    auto [groupsModelCount, groupsStartIndex] = countLightGroups(modelsStep);
    fillShownModels(ShownModels, models, modelsStep, groupsStartIndex);

    // The polygon hook dims a whole draw to one light step, so that each step needs its own draw.
    for (int step = 0; step < lightStepCount; step++) {
        int count = groupsModelCount[step];
        if (count == 0)
            continue;

        PolygonLightStep = step;
        int startIndex = groupsStartIndex[step];
        gc::writePointer(GameSettings, ModelsField, &ShownModels[startIndex]);
        gc::writeInt(GameSettings, countOffset, count);
        drawModels(view);
    }
    // The game reuses the scene list in the next frames.
    PolygonLightStep = fullLightStep;
    gc::writePointer(GameSettings, ModelsField, gameModels);
    gc::writeInt(GameSettings, countOffset, modelCount);
}


// `fog::noteMovingDropshipModels` notes the ship and shadow models of one dropship, or neither
// when full. The noted list is separate, since dropships update before and after `fog::noteFrame`.
void fog::noteMovingDropshipModels(const void *shipModel, const void *shadowModel) {
    // The list fills from its start, so that its null entries are the free ones at its end.
    int freeCount = ranges::count(EntitiesModelList.notedDropships, nullptr);
    if (freeCount < 2)
        return;

    int notedCount = maxDropshipModels - freeCount;
    EntitiesModelList.notedDropships[notedCount] = shipModel;
    EntitiesModelList.notedDropships[notedCount + 1] = shadowModel;
}


// `fog::takeNotedDropshipModels` makes the draws show the dropship models noted since its previous
// call, and clears the noted list.
void fog::takeNotedDropshipModels() {
    ranges::copy(EntitiesModelList.notedDropships, EntitiesModelList.dropships);
    ranges::fill(EntitiesModelList.notedDropships, nullptr);
}


// `fog::noteModelFrame` fades each cell's model light toward its target from `CellsVisionLevels`,
// and lists the client entity models, with animals and enemies of `playerTeam` on hidden ground.
void fog::noteModelFrame(const fog::CellsVisionLevels_ &CellsVisionLevels,
                         const settings::ModConfig_ &Config,
                         uint8_t playerTeam,
                         bool isNewMap) {

    float nowSec = static_cast<float>(gc::readGameClockSec());
    updateModelFades(CellsModelFade, CellsVisionLevels, nowSec, Config.isUnexploredGroundGray,
                     isNewMap);
    collectEntityModels(EntitiesModelList, CellsVisionLevels, playerTeam);
}


// `fog::installPolygonHook` hooks the polygon draw of renderer slot 37. A failed hook is logged,
// and the static props are drawn at full light.
void fog::installPolygonHook(api::InstallHookFunction installGameHook) {
    Orig.drawPolygon = mod::installTypedHook<&hookDrawPolygon>(
        installGameHook, gc::polygonDrawAddress, gc::polygonDrawStolenBytes);
    if (!Orig.drawPolygon)
        mod::writeLog("fog: hook of the polygon draw failed: static props drawn at full light");
}
