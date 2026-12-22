// This file holds the clearance fields of the maps, the terrain clearance tests of the
// pathfinding, and the ground discs blocked under called dropships. A clearance field holds, for
// each grid cell, the distance in cells (the larger of the x and y distances) to the nearest cell
// that blocks a terrain class. With it, `maps::isCircleClear` accepts most circles after one
// lookup, without testing every cell under the circle.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>
#include <optional>

#include "sim.h"
#include "coordination.h"
#include "maps.h"
#include "grid.h"
#include "fast_math.h"

using namespace std;

namespace {

// Terrain classes with clearance fields: 1 (tanks, hover units) and 2 (infantry).
constexpr int firstClearanceClass = 1;
constexpr int clearanceClassCount = 2;
constexpr int maxClearanceCells = 255;        // largest distance that a field byte holds
// Taken off each clearance, so that the one-lookup test is stricter. TODO: confirm why.
constexpr float clearanceMarginM = 0.01f;
// Cells of a field row: a grid row between two border cells that always block.
constexpr int fieldRowCells = gc::gridCellsPerSide + 2;
constexpr int maxCachedMaps = 8;             // maps whose fields are stored for a later load
constexpr int sweepNeighborCount = 4;        // neighbors of a cell that a sweep visited before it
constexpr int maxBlockedDiscs = 32;          // discs recorded at once for unblocking; a choice
constexpr int maxDiscBoxCells = 16;          // box side; a 30 m disc covers up to 11 cells
constexpr int mapNameSize = 64;              // stored name with terminator; longer names are cut
constexpr float sameDiscM = 1.0f;            // largest gap of an unblocked center to its disc
// Standard constants of the 32-bit FNV-1a hash, used to hash the grid bytes.
constexpr uint32_t fnvOffsetBasis = 2166136261u;
constexpr uint32_t fnvPrime = 16777619u;

// Cached clearance fields of one map, one per terrain class from `firstClearanceClass` on.
struct MapClearance_ {
    uint32_t gridHash;        // hash of the game grid that the fields describe
    char mapName[mapNameSize];
    uint8_t *fields[clearanceClassCount];        // distances row by row, border included
};

// State of the clearance field cache.
struct ClearanceCache_ {
    int count = 0;                           // entries of `CachedMaps` in use
    MapClearance_ *current = nullptr;        // entry of the selected map, or `nullptr`
};

// Disc that `maps::blockMapDisc` turned into cliff cells, with the cell values it replaced.
struct BlockedDisc_ {
    bool isUsed;
    V2 center;
    float radius;
    int minX;        // cell box around the disc, bounds included
    int minY;
    int maxX;
    int maxY;
    // Values from before any disc blocked the cell, in box rows of `maxDiscBoxCells` values.
    uint8_t oldCellValues[squared(maxDiscBoxCells)];
};

constinit ClearanceCache_ ClearanceCache;

constinit MapClearance_ CachedMaps[maxCachedMaps] = {};
constinit BlockedDisc_ BlockedDiscs[maxBlockedDiscs] = {};
constinit char MapName[mapNameSize] = {};                           // name of the loaded map
constinit uint8_t RebuiltField[squared(fieldRowCells)] = {};        // field copy to rebuild


// `getLowestNeighbor` returns the lowest distance among the neighbors that `offsets` selects,
// given as index offsets from `fieldIndex`.
int getLowestNeighbor(const uint8_t *field, int fieldIndex, const int *offsets) {
    int lowest = maxClearanceCells;
    for (int i = 0; i < sweepNeighborCount; i++) {
        int neighborIndex = fieldIndex + offsets[i];
        lowest = min(lowest, static_cast<int>(field[neighborIndex]));
    }
    return lowest;
}


// `runClearanceSweeps` lowers each distance of a field box to 1 more than the lowest of its 8
// neighbors, in a sweep from the corner of lowest x and y, then one back from the opposite corner.
void runClearanceSweeps(uint8_t *field, int minX, int minY, int maxX, int maxY) {
    // Each sweep reads only the neighbors n of cell C that it visited before C (y grows upward):
    //
    //   forward     backward
    //    . . .       n n n
    //    n C .       . C n
    //    n n n       . . .
    //
    const int forwardOffsets[sweepNeighborCount] = {
        -1,
        -fieldRowCells - 1,
        -fieldRowCells,
        -fieldRowCells + 1,
    };
    const int backwardOffsets[sweepNeighborCount] = {
        1,
        fieldRowCells + 1,
        fieldRowCells,
        fieldRowCells - 1,
    };

    // The distances are exact when the cells outside the box already hold their final values.
    for (int cellY = minY; cellY <= maxY; cellY++) {
        for (int cellX = minX; cellX <= maxX; cellX++) {
            int fieldIndex = (cellY + 1) * fieldRowCells + cellX + 1;
            int distanceCells = getLowestNeighbor(field, fieldIndex, forwardOffsets) + 1;
            if (distanceCells < field[fieldIndex])
                field[fieldIndex] = static_cast<uint8_t>(distanceCells);
        }
    }
    for (int cellY = maxY; cellY >= minY; cellY--) {
        for (int cellX = maxX; cellX >= minX; cellX--) {
            int fieldIndex = (cellY + 1) * fieldRowCells + cellX + 1;
            int distanceCells = getLowestNeighbor(field, fieldIndex, backwardOffsets) + 1;
            if (distanceCells < field[fieldIndex])
                field[fieldIndex] = static_cast<uint8_t>(distanceCells);
        }
    }
}


// `buildClassClearance` builds the clearance field of `terrainClass` from the game grid:
// blocking cells start at 0 and all others at the maximum, before the sweeps lower them.
void buildClassClearance(uint8_t *field, int terrainClass) {
    memset(field, 0, squared(fieldRowCells));
    for (int y = 0; y < gc::gridCellsPerSide; y++) {
        for (int x = 0; x < gc::gridCellsPerSide; x++) {
            bool isBlocking = grid::getCell(x, y) > terrainClass;
            int fieldIndex = (y + 1) * fieldRowCells + x + 1;
            field[fieldIndex] = isBlocking ? 0 : maxClearanceCells;
        }
    }
    runClearanceSweeps(field, 0, 0, gc::gridCellsPerSide - 1, gc::gridCellsPerSide - 1);
}


// `hashGrid` returns the FNV-1a hash of the game grid bytes.
uint32_t hashGrid() {
    const uint8_t *grid = grid::getActive();
    uint32_t hash = fnvOffsetBasis;
    for (int i = 0; i < gc::gridBytes; i++) {
        hash ^= grid[i];
        hash *= fnvPrime;
    }
    return hash;
}


// `getOrBuildMapClearance` returns the entry of `Maps`, `count` of them in use, with the fields
// of `mapName` and the current grid hash, or builds them in a free entry, else in the final one.
MapClearance_ *getOrBuildMapClearance(const char *mapName,
                                      span<MapClearance_, maxCachedMaps> Maps,
                                      int &count) {

    // One map name can come with two grids. TODO: confirm that the game loads such maps.
    uint32_t gridHash = hashGrid();
    for (int i = 0; i < count; i++) {
        bool isSameGrid = Maps[i].gridHash == gridHash;
        if (strcmp(Maps[i].mapName, mapName) == 0 && isSameGrid)
            return &Maps[i];
    }
    if (count < maxCachedMaps) {
        bool isAllocated = true;
        for (uint8_t *&field : Maps[count].fields) {
            field = new (nothrow) uint8_t[squared(fieldRowCells)];
            isAllocated = isAllocated && field != nullptr;
        }
        if (isAllocated) {
            count++;
        } else {
            for (uint8_t *&field : Maps[count].fields) {
                delete[] field;
                field = nullptr;
            }
        }
    }
    // Without memory for a first entry, the callers get null: a map without clearance data.
    if (count == 0)
        return nullptr;

    int entryIndex = count - 1;
    snprintf(Maps[entryIndex].mapName, sizeof Maps[entryIndex].mapName, "%s", mapName);
    Maps[entryIndex].gridHash = gridHash;
    for (int classOffset = 0; classOffset < clearanceClassCount; classOffset++) {
        int terrainClass = firstClearanceClass + classOffset;
        buildClassClearance(Maps[entryIndex].fields[classOffset], terrainClass);
    }
    return &Maps[entryIndex];
}


// `lowerMapClearance` updates the fields of `Clearance` after the cells of a box became blocking,
// with sweeps over the box grown by `maxClearanceCells`, the farthest that blocking cells reach.
void lowerMapClearance(MapClearance_ &Clearance, int minX, int minY, int maxX, int maxY) {
    int grownMinX = max(minX - maxClearanceCells, 0);
    int grownMinY = max(minY - maxClearanceCells, 0);
    int grownMaxX = min(maxX + maxClearanceCells, gc::gridCellsPerSide - 1);
    int grownMaxY = min(maxY + maxClearanceCells, gc::gridCellsPerSide - 1);

    for (int classOffset = 0; classOffset < clearanceClassCount; classOffset++) {
        int terrainClass = firstClearanceClass + classOffset;
        for (int y = minY; y <= maxY; y++) {
            for (int x = minX; x <= maxX; x++) {
                int fieldIndex = (y + 1) * fieldRowCells + x + 1;
                if (grid::getCell(x, y) > terrainClass)
                    Clearance.fields[classOffset][fieldIndex] = 0;
            }
        }
        runClearanceSweeps(Clearance.fields[classOffset], grownMinX, grownMinY, grownMaxX,
                           grownMaxY);
    }
    // With the old hash, a later load of the map without the blocked cells would match the entry.
    Clearance.gridHash = hashGrid();
}


// `raiseMapClearance` updates the fields of `Clearance` after the cells of a box stopped blocking,
// by rebuilding in `rebuiltField` the box grown by `maxClearanceCells`; sweeps only lower values.
void raiseMapClearance(MapClearance_ &Clearance,
                       int minX,
                       int minY,
                       int maxX,
                       int maxY,
                       span<uint8_t, squared(fieldRowCells)> rebuiltField) {

    // No field value reaches past the grown box, so that no distance outside it changes.
    int grownMinX = max(minX - maxClearanceCells, 0);
    int grownMinY = max(minY - maxClearanceCells, 0);
    int grownMaxX = min(maxX + maxClearanceCells, gc::gridCellsPerSide - 1);
    int grownMaxY = min(maxY + maxClearanceCells, gc::gridCellsPerSide - 1);
    int grownRowCells = grownMaxX - grownMinX + 1;

    for (int classOffset = 0; classOffset < clearanceClassCount; classOffset++) {
        int terrainClass = firstClearanceClass + classOffset;

        // A rebuild in place would show the worker threads the reset maximum (no obstacle).
        memcpy(rebuiltField.data(), Clearance.fields[classOffset], rebuiltField.size_bytes());
        for (int y = grownMinY; y <= grownMaxY; y++) {
            for (int x = grownMinX; x <= grownMaxX; x++) {
                bool isBlocking = grid::getCell(x, y) > terrainClass;
                int fieldIndex = (y + 1) * fieldRowCells + x + 1;
                rebuiltField[fieldIndex] = isBlocking ? 0 : maxClearanceCells;
            }
        }
        // The copied distances outside the grown box are final, as exact sweeps require.
        runClearanceSweeps(rebuiltField.data(), grownMinX, grownMinY, grownMaxX, grownMaxY);

        for (int y = grownMinY; y <= grownMaxY; y++) {
            int rowIndex = (y + 1) * fieldRowCells + grownMinX + 1;
            memcpy(&Clearance.fields[classOffset][rowIndex], &rebuiltField[rowIndex],
                   static_cast<size_t>(grownRowCells));
        }
    }
    // With the restored cells, a later load of the map matches the entry again.
    Clearance.gridHash = hashGrid();
}


// `isCellInDisc` tells whether the center of a grid cell lies within the disc.
bool isCellInDisc(V2 center, float radius, int x, int y) {
    V2 offset = vecSub(sim::getCellCenter(x, y), center);
    bool isInDisc = vecLenSquared(offset) <= squared(radius);
    return isInDisc;
}


// `findOtherDisc` returns a used entry of `Discs` other than `Disc` that blocks a grid cell, or
// `nullptr`.
const BlockedDisc_ *findOtherDisc(const BlockedDisc_ &Disc,
                                  int x,
                                  int y,
                                  span<const BlockedDisc_, maxBlockedDiscs> Discs) {

    for (const BlockedDisc_ &Other : Discs) {
        if (&Other != &Disc && Other.isUsed && isCellInDisc(Other.center, Other.radius, x, y))
            return &Other;
    }
    return nullptr;
}


// `addBlockedDisc` records a disc and its cell box in a free entry of `Discs`, and returns the
// entry, or `nullptr` when the box is too large to store or the table is full.
BlockedDisc_ *addBlockedDisc(V2 center,
                             float radius,
                             int minX,
                             int minY,
                             int maxX,
                             int maxY,
                             span<BlockedDisc_, maxBlockedDiscs> Discs) {

    // A disc left out of the table is still blocked, but cannot be unblocked.
    bool doesBoxFit = maxX - minX < maxDiscBoxCells && maxY - minY < maxDiscBoxCells;
    if (!doesBoxFit)
        return nullptr;

    for (BlockedDisc_ &Disc : Discs) {
        if (Disc.isUsed)
            continue;

        Disc = BlockedDisc_{
            .isUsed = true,
            .center = center,
            .radius = radius,
            .minX = minX,
            .minY = minY,
            .maxX = maxX,
            .maxY = maxY,
            .oldCellValues = {},
        };

        return &Disc;
    }
    return nullptr;
}

}        // --------------------- END namespace ---------------------


// `maps::getMapName` returns the name that `maps::selectMapClearance` stored at the most recent
// map load.
const char *maps::getMapName() {
    return MapName;
}


// `maps::getClearanceM` converts the smaller of two distances in cells to meters: the one in the
// clearance field, and the one to the box of the cells stamped on the current thread.
float maps::getClearanceM(int x, int y, int terrainClass) {
    int classOffset = terrainClass - firstClearanceClass;
    bool isKnownClass = classOffset >= 0 && classOffset < clearanceClassCount;
    if (!isKnownClass || !ClearanceCache.current || grid::isOutside(x, y))
        return 0.0f;

    // The field leaves out the stamped cells: obstacles, such as parked units, marked for a while.
    const uint8_t *field = ClearanceCache.current->fields[classOffset];
    int fieldIndex = (y + 1) * fieldRowCells + x + 1;
    int fieldCells = field[fieldIndex];
    int stampCells = coord::getStampDistanceCells(x, y);
    int distanceCells = min(fieldCells, stampCells);

    // Every point of the cell lies at least `distanceCells` - 1 cell sides from the blocking cell:
    //
    //   [ cell ][ free ][ free ][ blocking ]       `distanceCells` = 3
    //          |<-- 2 cells --->|
    //
    if (distanceCells <= 1)
        return 0.0f;
    float clearance = (distanceCells - 1) * gc::cellSideM - clearanceMarginM;
    return clearance;
}


// `maps::selectMapClearance` stores the map name, takes the fields of the map from the cache or
// builds them, and clears the records of the blocked discs.
void maps::selectMapClearance(const char *name) {
    // The cache compares names cut to `mapNameSize`, so that it needs the stored copy.
    snprintf(MapName, sizeof MapName, "%s", name);
    ClearanceCache.current = getOrBuildMapClearance(MapName, CachedMaps, ClearanceCache.count);

    // Restoring the old cell values of a disc of the previous map would change the new grid.
    memset(BlockedDiscs, 0, sizeof BlockedDiscs);
}


// `maps::blockMapDisc` records the old values of the cells that it turns into cliffs, so that
// `maps::unblockMapDisc` can restore them, then lowers the clearance fields around the disc.
void maps::blockMapDisc(V2 center, float radius) {
    int minX = clamp(sim::getCellCoordinate(center.x - radius), 0, gc::gridCellsPerSide - 1);
    int minY = clamp(sim::getCellCoordinate(center.y - radius), 0, gc::gridCellsPerSide - 1);
    int maxX = clamp(sim::getCellCoordinate(center.x + radius), 0, gc::gridCellsPerSide - 1);
    int maxY = clamp(sim::getCellCoordinate(center.y + radius), 0, gc::gridCellsPerSide - 1);

    // `Disc` is null when the table cannot hold the disc, which then stays blocked.
    BlockedDisc_ *Disc = addBlockedDisc(center, radius, minX, minY, maxX, maxY, BlockedDiscs);
    for (int y = minY; y <= maxY; y++) {
        for (int x = minX; x <= maxX; x++) {
            if (!isCellInDisc(center, radius, x, y))
                continue;
            if (Disc) {
                int oldValue = grid::getCell(x, y);

                // A cell that another disc blocks already holds a cliff, not its old value.
                const BlockedDisc_ *Other = findOtherDisc(*Disc, x, y, BlockedDiscs);
                if (Other) {
                    int otherIndex = (y - Other->minY) * maxDiscBoxCells + x - Other->minX;
                    oldValue = Other->oldCellValues[otherIndex];
                }
                int cellIndex = (y - minY) * maxDiscBoxCells + x - minX;
                Disc->oldCellValues[cellIndex] = static_cast<uint8_t>(oldValue);
            }
            grid::setCell(x, y, gc::cliffCellValue);
        }
    }
    // No fields exist before the first map load, or after a failed allocation.
    if (ClearanceCache.current)
        lowerMapClearance(*ClearanceCache.current, minX, minY, maxX, maxY);
}


// `maps::getBlockedDiscTable` returns the table as raw bytes. The heap copy that outlives a core
// reload is kept in `dropship_server.cpp`, since this file has no Windows code.
span<std::byte> maps::getBlockedDiscTable() {
    span<std::byte> table = as_writable_bytes(span(BlockedDiscs));
    return table;
}


// `maps::unblockMapDisc` restores the recorded cell values of a disc and frees its record, then
// raises the clearance fields around the disc.
bool maps::unblockMapDisc(V2 center) {
    BlockedDisc_ *Disc = nullptr;
    for (BlockedDisc_ &Candidate : BlockedDiscs) {
        V2 offset = vecSub(Candidate.center, center);
        bool isNear = vecLenSquared(offset) <= squared(sameDiscM);
        if (Candidate.isUsed && isNear) {
            Disc = &Candidate;
            break;
        }
    }
    if (!Disc)
        return false;

    // Restoring a cell shared with another recorded disc would open the ground under its dropship.
    for (int y = Disc->minY; y <= Disc->maxY; y++) {
        for (int x = Disc->minX; x <= Disc->maxX; x++) {
            if (!isCellInDisc(Disc->center, Disc->radius, x, y))
                continue;
            if (findOtherDisc(*Disc, x, y, BlockedDiscs))
                continue;
            int cellIndex = (y - Disc->minY) * maxDiscBoxCells + x - Disc->minX;
            grid::setCell(x, y, Disc->oldCellValues[cellIndex]);
        }
    }
    Disc->isUsed = false;

    // No fields exist before the first map load, or after a failed allocation.
    if (ClearanceCache.current)
        raiseMapClearance(*ClearanceCache.current, Disc->minX, Disc->minY, Disc->maxX, Disc->maxY,
                          RebuiltField);
    return true;
}


// `maps::isCircleClear` compares the radius with the clearance of the center cell first, and
// tests the cells under the circle only when that clearance is too small.
bool maps::isCircleClear(V2 center, float radius, int terrainClass) {
    int cellX = sim::getCellCoordinate(center.x);
    int cellY = sim::getCellCoordinate(center.y);
    if (radius < maps::getClearanceM(cellX, cellY, terrainClass))
        return true;

    // The clearance is only a lower bound, so that a circle that exceeds it can still be clear.
    optional<V2> blockedPoint = maps::findClosestBlockedPoint(center, radius, terrainClass);
    bool isClear = !blockedPoint.has_value();
    return isClear;
}


// `maps::findClosestBlockedPoint` tests each blocking cell under the bounding box of the circle.
optional<V2> maps::findClosestBlockedPoint(V2 point, float radius, int terrainClass) {
    float minDist2 = squared(radius);
    optional<V2> closest;
    int minCellX = sim::getCellCoordinate(point.x - radius);
    int minCellY = sim::getCellCoordinate(point.y - radius);
    int maxCellX = sim::getCellCoordinate(point.x + radius);
    int maxCellY = sim::getCellCoordinate(point.y + radius);

    for (int y = minCellY; y <= maxCellY; y++) {
        for (int x = minCellX; x <= maxCellX; x++) {
            if (grid::getCell(x, y) <= terrainClass)
                continue;

            V2 cellPoint = sim::getClosestCellPoint(x, y, point);
            float dist2 = vecLenSquared(vecSub(cellPoint, point));
            if (dist2 < minDist2) {
                minDist2 = dist2;
                closest = cellPoint;
            }
        }
    }
    return closest;
}


// `maps::isLineClear` runs the ray cast of the game, which returns the index of the first
// blocking cell on the line.
bool maps::isLineClear(V2 from, V2 to, int terrainClass) {
    int hitCellIndex = gc::castRay(from.x, from.y, to.x, to.y, terrainClass);
    bool isClear = hitCellIndex == gc::noHitCellIndex;
    return isClear;
}


// `maps::isWayClear` tests the line for the center of the unit only, not for its radius.
bool maps::isWayClear(const sim::Unit_ &Unit, V2 point) {
    bool isClear = maps::isLineClear(Unit.position, point, Unit.type->terrainClass);
    return isClear;
}
