#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <span>

#include "mod.h"
#include "fast_math.h"
#include "graphics.h"
#include "profiler.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_dropships.h"
#include "gc_entities.h"
#include "gc_interface.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "pathfinding.h"
#include "fog_of_war.h"
#include "fog_models.h"
#include "settings.h"
#include "timer.h"

using namespace std;

// Fog of war tracks which ground the local player's team and allied teams have explored, and
// which ground they currently see. Each frame, every unit of these teams marks the map cells
// within the sight range (view range) of its unit type as explored and seen, with a soft outer
// edge. Animals reveal nothing.
//
// Unexplored ground is drawn black at its full height. Explored ground that none of their units
// sees in the current frame (hidden ground) is drawn dark.
//
// Models are affected as follows:
// - Enemy units, animals, and their grass tracks (grass_trample.cpp) are not drawn on hidden
//   ground.
// - Static props are drawn black on unexplored ground and dark on hidden ground.
// - The other models are not drawn on unexplored ground, and the animated props and buildings
//   among them are drawn dark on hidden ground.
//
// This file owns the vision levels of the map cells and the hooks, and fog_models.cpp computes the
// model light. The grass (grass_build.cpp) dims the ground through `fog::findLightFactor`, and
// the minimap (fog_minimap.cpp) through `fog::findCloudlessLightFactor`.
//
// Settings:
// - `fog_of_war_gray` off: explored ground counts as seen and is not drawn dark.
// - `fog_of_war_gray_only` on: unexplored ground is drawn as hidden ground, and nothing is drawn
//   black.
// - `fog_of_war` off: the draws are unchanged.

namespace {

// The terrain draw (0x43b7a0, thiscall with the terrain, the camera view object, and the static
// model tree, `ret 8`) and the functions that it calls (the quadtree walk 0x43bae0 and the vertex
// functions 0x43b090 and 0x43b290) read every height and lightmap byte through the heightmap
// pointer at terrain `+0x10`. Elsewhere in the game, only the map load and the ground height code
// use the heightmap, and the grass reads it through `fog::readGameHeightmap`. A copy put in place
// of the pointer during the draw changes only the drawn ground. The hook replaces the first 10
// bytes of the draw, which hold the instructions `push ebp`, `mov ebp, esp`, `push -1`, and
// `push imm32`.

constexpr float landingRevealM = 300.0f;        // radius revealed at landing points and drop zones
constexpr float revealEdgeM = 50.0f;            // width of the soft edge of a revealed circle
constexpr int maxLandingDropships = 16;         // further landing points reveal nothing
constexpr int maxDropZones = 32;                // further drop zones reveal nothing
// Light fraction of hidden ground without cloud shadows.
constexpr float hiddenLightFraction = fog::hiddenLightLevel / static_cast<float>(fog::maxLevel);
constexpr int teamValueCount = 256;        // values of a team byte
// Log text of the revealing teams: " 255" at most for each team byte, and the terminating zero.
constexpr int teamListLength = teamValueCount * 4 + 1;

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::DrawTerrainFunction drawTerrain = nullptr;
    gc::DrawModelListFunction drawSceneModels = nullptr;
};

constinit Originals_ Orig;
constinit fog::CellsVisionLevels_ CellsVisionLevels;

constinit uint8_t ShownHeightmap[gc::heightmapBytes] = {};
constinit bool IsMapLoadPending = true;
constinit bool IsFogReady = false;
constinit bool AreTeamsLogged[teamValueCount] = {};
constinit int LoggedZoneCount = -1;

constinit const uint8_t *GameHeightmap = nullptr;


// `markMapUnexplored` marks every cell of `CellsVisionLevels` unexplored, and fills
// `shownHeightmap` with the unexplored ground of `gameHeightmap`.
void markMapUnexplored(fog::CellsVisionLevels_ &CellsVisionLevels,
                       span<uint8_t, gc::heightmapBytes> shownHeightmap,
                       const uint8_t *gameHeightmap) {

    // Unexplored ground is drawn black at its full height, which shows its shape.
    for (int i = 0; i < gc::mapCellCount; i++) {
        int byteIndex = i * gc::mapCellBytes;
        uint8_t *cellBytes = &shownHeightmap[byteIndex];

        memset(cellBytes, fog::unexploredLightLevel, gc::mapCellBytes);
        cellBytes[gc::cellHeight] = gameHeightmap[byteIndex + gc::cellHeight];
    }
    memset(CellsVisionLevels.explored, 0, sizeof CellsVisionLevels.explored);
    memset(CellsVisionLevels.seen, 0, sizeof CellsVisionLevels.seen);
    ranges::fill(CellsVisionLevels.light, fog::unexploredLightLevel);
}


// `revealCircle` raises the seen and explored levels in `CellsVisionLevels` within `radius` of
// (`x`, `y`) to `fog::maxLevel`, falling along a smoothstep to 0 over the outer `revealEdgeM`.
void revealCircle(fog::CellsVisionLevels_ &CellsVisionLevels, float x, float y, float radius) {
    // Only the cells of the circle's bounding box can lie inside the circle.
    int firstX = static_cast<int>(floor((x - radius) / gc::mapCellM));
    int firstY = static_cast<int>(floor((y - radius) / gc::mapCellM));
    int lastX = static_cast<int>(ceil((x + radius) / gc::mapCellM));
    int lastY = static_cast<int>(ceil((y + radius) / gc::mapCellM));

    int lastCell = gc::mapSideCells - 1;
    firstX = clamp(firstX, 0, lastCell);
    firstY = clamp(firstY, 0, lastCell);
    lastX = clamp(lastX, 0, lastCell);
    lastY = clamp(lastY, 0, lastCell);

    float radius2 = squared(radius);
    float innerRadius = fmax(radius - revealEdgeM, 0.0f);
    float innerRadius2 = squared(innerRadius);

    for (int cellY = firstY; cellY <= lastY; cellY++) {
        float offsetY = cellY * gc::mapCellM - y;
        for (int cellX = firstX; cellX <= lastX; cellX++) {
            float offsetX = cellX * gc::mapCellM - x;
            float dist2 = squared(offsetX) + squared(offsetY);
            if (dist2 > radius2)
                continue;

            // The soft edge blurs the sawtooth of the terrain triangles that a sharp edge shows.
            int level = fog::maxLevel;
            if (dist2 > innerRadius2) {
                float edgeDist = radius - sqrt(dist2);
                float smoothFraction = smoothStep(0.0f, revealEdgeM, edgeDist);
                level = lround(smoothFraction * fog::maxLevel);
            }
            int index = cellY * gc::mapSideCells + cellX;
            if (level > CellsVisionLevels.seen[index])
                CellsVisionLevels.seen[index] = level;
            if (level > CellsVisionLevels.explored[index])
                CellsVisionLevels.explored[index] = level;
        }
    }
}


// `findHiddenLightLevels` returns the lightmap level of hidden ground for each entry of the
// cloud map, so that hidden ground shows the mean cloud shadow instead of the moving one.
array<int, gc::cloudEntryCount> findHiddenLightLevels(const gc::Terrain_ &MapTerrain) {
    // The game's lightmap is scaled by a moving cloud level (docs/game/drawing.md, "Terrain").
    array<int, gc::cloudEntryCount> cloudsHiddenLevel;
    const uint8_t *cloudMap = MapTerrain.cloudMap;
    bool isCloudOn = cloudMap != nullptr && gc::readSettings()->isCloudOn != 0;

    // Without cloud shadows to cancel, one level is used for all hidden ground.
    if (!isCloudOn) {
        cloudsHiddenLevel.fill(fog::hiddenLightLevel);
        return cloudsHiddenLevel;
    }
    int cloudSum = reduce(cloudMap, &cloudMap[gc::cloudEntryCount], 0);
    float meanLevel = static_cast<float>(cloudSum) / gc::cloudEntryCount;

    for (int y = 0; y < gc::cloudMapSideCells; y++) {
        for (int x = 0; x < gc::cloudMapSideCells; x++) {
            int cloudLevel = gc::findCloudLevel(cloudMap, MapTerrain.cloudOffset, x, y);

            // Level 0 counts as 1, so that dividing by it to cancel the shadow stays finite.
            float lightLevel = fog::hiddenLightLevel * meanLevel / max(cloudLevel, 1);
            int roundedLevel = lround(lightLevel);

            // Under 0.4 of the mean cloud level, the cap at 255 leaves part of the shadow.
            int index = y * gc::cloudMapSideCells + x;
            cloudsHiddenLevel[index] = min(roundedLevel, fog::maxLevel);
        }
    }
    return cloudsHiddenLevel;
}


// `updateShownLight` sets the light levels in `CellsVisionLevels` from the seen and explored ones,
// and writes each changed cell's game lightmap, scaled by its light level, to `shownHeightmap`.
void updateShownLight(fog::CellsVisionLevels_ &CellsVisionLevels,
                      span<uint8_t, gc::heightmapBytes> shownHeightmap,
                      const uint8_t *gameHeightmap,
                      span<const int, gc::cloudEntryCount> cloudsHiddenLevel,
                      bool isGrayOnly) {

    for (int cellY = 0; cellY < gc::mapSideCells; cellY++) {
        // The cloud map repeats every `cloudMapSideCells` cells along each map side.
        int cloudY = cellY % gc::cloudMapSideCells;
        for (int cellX = 0; cellX < gc::mapSideCells; cellX++) {
            int cellIndex = cellY * gc::mapSideCells + cellX;
            int cloudX = cellX % gc::cloudMapSideCells;
            int cloudIndex = cloudY * gc::cloudMapSideCells + cloudX;
            int seenLevel = CellsVisionLevels.seen[cellIndex];
            int hiddenLevel = cloudsHiddenLevel[cloudIndex];

            int seenLightLevel =
                (hiddenLevel * (fog::maxLevel - seenLevel) + fog::maxLevel * seenLevel) /
                fog::maxLevel;
            int exploredLevel = isGrayOnly ? fog::maxLevel : CellsVisionLevels.explored[cellIndex];
            int lightLevel = exploredLevel * seenLightLevel / fog::maxLevel;
            if (lightLevel == CellsVisionLevels.light[cellIndex])
                continue;

            CellsVisionLevels.light[cellIndex] = lightLevel;
            for (int offset = gc::cellRed; offset < gc::mapCellBytes; offset++) {
                int lightIndex = cellIndex * gc::mapCellBytes + offset;
                int gameLightLevel = gameHeightmap[lightIndex];
                shownHeightmap[lightIndex] =
                    static_cast<uint8_t>(gameLightLevel * lightLevel / fog::maxLevel);
            }
        }
    }
}


// `findPlayerTeamField` returns the address of the local player's team byte, or `nullptr` without
// a session or a player in the in-game interface.
const uint8_t *findPlayerTeamField() {
    const gc::Interface_ *GameInterface = gc::findIngameInterface();
    const gc::Player_ *LocalPlayer = GameInterface ? GameInterface->player : nullptr;
    if (!LocalPlayer)
        return nullptr;

    const uint8_t *teamField = &LocalPlayer->team;
    return teamField;
}


// `isSeeingUnit` tells whether a squad member reveals the ground around it: alive, active, not
// carried in a vehicle, and not an animal, since animals are on a team allied to every team.
bool isSeeingUnit(const gc::Entity_ &Member) {
    bool isLive = Member.isAlive != 0 && Member.isActive != 0;
    bool isSeeing = isLive && Member.carrier == nullptr && Member.type->animalKind == 0;
    return isSeeing;
}


// `revealAroundAlliedUnits` reveals in `CellsVisionLevels` the sight range (view range) around the
// seeing units of `playerTeam` and allies, and returns which team bytes have a seeing unit.
array<bool, teamValueCount> revealAroundAlliedUnits(fog::CellsVisionLevels_ &CellsVisionLevels,
                                                    uint8_t playerTeam) {

    array<bool, teamValueCount> areTeamsRevealing = {};

    // Allied units count too, as in the game's sight test (0x4f55c0; docs/game/aiming.md).
    for (int i = 0; i < sim::maxSquads; i++) {
        auto GameSquad = static_cast<const gc::Squad_ *>(bridge::getGameSquad(i));
        if (!GameSquad || !gc::isAlliedTeam(&GameSquad->team, &playerTeam))
            continue;

        for (const void *entity : gc::getSquadMembers(GameSquad)) {
            auto Member = static_cast<const gc::Entity_ *>(entity);
            if (!isSeeingUnit(*Member))
                continue;

            areTeamsRevealing[GameSquad->team] = true;
            revealCircle(CellsVisionLevels, Member->x, Member->y, Member->type->viewRange);
        }
    }
    return areTeamsRevealing;
}


// `revealDropZones` reveals in `CellsVisionLevels` the ground within `landingRevealM` of each drop
// zone of `playerTeam`, and returns the zone count.
int revealDropZones(fog::CellsVisionLevels_ &CellsVisionLevels, uint8_t playerTeam) {
    V2 DropZonesPos[maxDropZones];
    int zoneCount = gc::findDropZones(playerTeam, DropZonesPos);
    for (int i = 0; i < zoneCount; i++) {
        revealCircle(CellsVisionLevels, DropZonesPos[i].x, DropZonesPos[i].y, landingRevealM);
    }
    return zoneCount;
}


// `revealLandingPoints` reveals in `CellsVisionLevels` the ground within `landingRevealM` of the
// landing point of each game dropship of `playerTeam` that has not set its squads down yet.
void revealLandingPoints(fog::CellsVisionLevels_ &CellsVisionLevels, uint8_t playerTeam) {
    V2 DropshipsLandingPoint[maxLandingDropships];
    int count = gc::findLandingGameDropships(playerTeam, DropshipsLandingPoint);
    for (int i = 0; i < count; i++) {
        revealCircle(CellsVisionLevels, DropshipsLandingPoint[i].x, DropshipsLandingPoint[i].y,
                     landingRevealM);
    }
}


// `hookDrawTerrain` draws the terrain from `ShownHeightmap` in place of the game's heightmap.
// With the fog off or not ready, or for a terrain of another map, the draw is unchanged.
void __thiscall hookDrawTerrain(gc::Terrain_ *MapTerrain, void *view, void *modelTree) {
    uint8_t *heightmap = MapTerrain->heightmap;
    bool isFogShown =
        settings::getConfig().isFogOfWarOn && IsFogReady && heightmap == GameHeightmap;

    double startSec = timer::readClockSec();
    prof::markSceneStart(startSec);
    if (!isFogShown) {
        Orig.drawTerrain(MapTerrain, view, modelTree);
        prof::add(prof::TimedSection::TERRAIN_DRAW, startSec);
        return;
    }
    // While the terrain holds the copy, `fog::readGameHeightmap` returns `GameHeightmap`.
    MapTerrain->heightmap = ShownHeightmap;
    Orig.drawTerrain(MapTerrain, view, modelTree);

    MapTerrain->heightmap = heightmap;
    prof::add(prof::TimedSection::TERRAIN_DRAW, startSec);
}


// `hookDrawSceneModels` skips the animated props and entities on unexplored ground, and enemies
// and animals on hidden ground, and dims the drawn animated props and buildings on hidden ground.
void hookDrawSceneModels(void *view) {
    double startSec = timer::readClockSec();
    fog::drawModelsByLight(Orig.drawSceneModels, view, gc::settingsSceneModelCount,
                           gc::settingsSceneModels, true);
    prof::add(prof::TimedSection::SCENE_MODELS, startSec);
}

}        // --------------------- END namespace ---------------------


// `fog::drawModelsByLight` draws the list through `fog::drawModelsLit` while the fog of war is on
// and ready, and unchanged otherwise.
void fog::drawModelsByLight(gc::DrawModelListFunction drawModels,
                            void *view,
                            int countOffset,
                            gc::Field_<void **> ModelsField,
                            bool isSceneList) {

    if (!IsFogReady || !settings::getConfig().isFogOfWarOn) {
        drawModels(view);
        return;
    }
    fog::drawModelsLit(drawModels, view, countOffset, ModelsField, isSceneList);
}


// `fog::noteMapLoaded` makes the next mission frame mark all the ground as unexplored.
void fog::noteMapLoaded() {
    IsMapLoadPending = true;
}


// `fog::noteFrame` updates the explored and seen levels, the ground light, and the model lists
// once per mission frame. Without a mission, terrain, or local player, it clears `IsFogReady`.
void fog::noteFrame(bool isMission) {
    // Called before the mission test, so that no dropship models of older frames stay listed.
    fog::takeNotedDropshipModels();
    IsFogReady = false;
    if (!isMission)
        return;

    // The settings are `nullptr` before the game creates them.
    const gc::GameSettings_ *GameSettings = gc::readSettings();
    const gc::Terrain_ *MapTerrain = GameSettings ? GameSettings->terrain : nullptr;
    const uint8_t *heightmap = MapTerrain ? MapTerrain->heightmap : nullptr;
    const uint8_t *playerTeamField = findPlayerTeamField();
    if (!heightmap || !playerTeamField)
        return;

    // A pending map load catches a new map whose heightmap lies at the previous map's address.
    bool isNewMap = heightmap != GameHeightmap || IsMapLoadPending;
    if (isNewMap) {
        GameHeightmap = heightmap;
        markMapUnexplored(CellsVisionLevels, ShownHeightmap, GameHeightmap);
        IsMapLoadPending = false;
        mod::writeLog("fog: new map");
    }
    // The seen levels hold only the current frame, unlike the explored levels.
    memset(CellsVisionLevels.seen, 0, sizeof CellsVisionLevels.seen);
    uint8_t playerTeam = *playerTeamField;
    array<bool, teamValueCount> areTeamsRevealing =
        revealAroundAlliedUnits(CellsVisionLevels, playerTeam);

    // A log line only when the revealing teams change; a line per frame would flood the log.
    if (!ranges::equal(areTeamsRevealing, AreTeamsLogged)) {
        char teamList[teamListLength] = "";
        int length = 0;
        for (int i = 0; i < teamValueCount; i++) {
            if (areTeamsRevealing[i])
                length += snprintf(&teamList[length], teamListLength - length, " %d", i);
        }
        mod::writeLog("fog: teams that reveal the ground:%s; player team %d", teamList,
                      playerTeam);
        ranges::copy(areTeamsRevealing, AreTeamsLogged);
    }
    // Without a seeing unit, as before deployment, the drop zones would be black.
    bool hasSeeingUnit = areTeamsRevealing[playerTeam];
    if (!hasSeeingUnit) {
        int zoneCount = revealDropZones(CellsVisionLevels, playerTeam);
        if (zoneCount != LoggedZoneCount) {
            mod::writeLog("fog: %d drop zones of team %d revealed", zoneCount, playerTeam);
            LoggedZoneCount = zoneCount;
        }
    }
    revealLandingPoints(CellsVisionLevels, playerTeam);

    // Without `fog_of_war_gray`, explored ground must look as without fog of war.
    if (!settings::getConfig().isExploredGroundGray)
        memcpy(CellsVisionLevels.seen, CellsVisionLevels.explored, sizeof CellsVisionLevels.seen);

    array<int, gc::cloudEntryCount> cloudsHiddenLevel = findHiddenLightLevels(*MapTerrain);
    updateShownLight(CellsVisionLevels, ShownHeightmap, GameHeightmap, cloudsHiddenLevel,
                     settings::getConfig().isUnexploredGroundGray);

    fog::noteModelFrame(CellsVisionLevels, settings::getConfig(), playerTeam, isNewMap);
    IsFogReady = true;
}


// `fog::readGameHeightmap` returns the heightmap of the map, also during the terrain draw, while
// the terrain holds `ShownHeightmap`.
const uint8_t *fog::readGameHeightmap(const void *terrain) {
    const uint8_t *heightmap = gc::readPointer(terrain, gc::terrainHeightmap);
    if (heightmap == ShownHeightmap)
        return GameHeightmap;

    return heightmap;
}


// `fog::isGroundExplored` compares the explored level, interpolated between the cells around the
// position, with one half.
bool fog::isGroundExplored(float x, float y) {
    if (!IsFogReady || !settings::getConfig().isFogOfWarOn)
        return true;

    float exploredFraction = fog::interpolateLevelFraction(CellsVisionLevels.explored, x, y);
    bool isExplored = exploredFraction * fog::maxLevel >= fog::halfLevel;
    return isExplored;
}


// `fog::findLightFactor` blends the light levels of the cells around the map position (`x`,
// `y`), and returns 1 while the fog of war is off or not ready.
float fog::findLightFactor(float x, float y) {
    if (!IsFogReady || !settings::getConfig().isFogOfWarOn)
        return 1;

    float lightFactor = fog::interpolateLevelFraction(CellsVisionLevels.light, x, y);
    return lightFactor;
}


// `fog::findCloudlessLightFactor` computes the light fraction from the explored and seen levels,
// with `hiddenLightFraction` on all hidden ground, or returns 1 while the fog is off or not ready.
float fog::findCloudlessLightFactor(float x, float y) {
    if (!IsFogReady || !settings::getConfig().isFogOfWarOn)
        return 1;

    float exploredFraction = 1;
    if (!settings::getConfig().isUnexploredGroundGray)
        exploredFraction = fog::interpolateLevelFraction(CellsVisionLevels.explored, x, y);

    float seenFraction = fog::interpolateLevelFraction(CellsVisionLevels.seen, x, y);
    float lightFactor =
        exploredFraction * (hiddenLightFraction + (1.0f - hiddenLightFraction) * seenFraction);
    return lightFactor;
}


// `fog::findSeenFraction` blends the seen levels of the cells around the map position (`x`, `y`),
// and returns `fogOffFraction` while the fog of war is off or not ready.
float fog::findSeenFraction(float x, float y, float fogOffFraction) {
    if (!IsFogReady || !settings::getConfig().isFogOfWarOn)
        return fogOffFraction;

    float seenFraction = fog::interpolateLevelFraction(CellsVisionLevels.seen, x, y);
    return seenFraction;
}


// `fog::isUnitHidden` tells whether the unit is an animal or not allied with the local player's
// team, and stands on ground that the team does not see.
bool fog::isUnitHidden(uint8_t team, const void *typeObject, float x, float y) {
    if (!IsFogReady || !settings::getConfig().isFogOfWarOn)
        return false;

    const uint8_t *playerTeamField = findPlayerTeamField();
    if (!playerTeamField)
        return false;

    bool isAlliedUnit = gc::isAlliedTeam(&team, playerTeamField) &&
                        gc::readByte(typeObject, gc::typeAnimalKind) == 0;
    bool isSeen = fog::interpolateLevelFraction(CellsVisionLevels.seen, x, y) * fog::maxLevel >=
                  fog::halfLevel;
    bool isHidden = !isAlliedUnit && !isSeen;
    return isHidden;
}


// `fog::installHooks` hooks the terrain draw, the scene model draw, the polygon draw of slot 37,
// and the minimap draw. A failed hook is logged, and its draw is left unchanged.
void fog::installHooks(api::InstallHookFunction installGameHook) {
    Orig.drawTerrain = mod::installTypedHook<&hookDrawTerrain>(
        installGameHook, gc::terrainDrawAddress, gc::terrainDrawStolenBytes);
    if (!Orig.drawTerrain)
        mod::writeLog("fog: hook of the terrain draw failed: no fog of war");

    Orig.drawSceneModels = mod::installTypedHook<&hookDrawSceneModels>(
        installGameHook, gc::sceneModelDrawAddress, gc::sceneModelDrawStolenBytes);
    if (!Orig.drawSceneModels)
        mod::writeLog("fog: hook of the scene model draw failed: entity models and animated props "
                      "shown on unexplored ground");

    fog::installPolygonHook(installGameHook);
    fog::installMinimapHook(installGameHook);
}
