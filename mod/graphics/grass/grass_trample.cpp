// Vehicles and hovercraft leave tracks in the grass. At each frame, `grass::noteTrampleFrame`
// stamps the path that each of them covered since its previous stamp, and the ground under its
// body, into a grid of cells over the map. The grass build (grass_build.cpp) bends the tufts on
// the stamped cells toward the travel direction stored there, and the grass under a still vehicle
// does not rise. The grass of a cell stands up again over `recoverySec` after the most recent
// pass, and a grid tile is freed once all its grass stands. All tracks are cleared at the next map
// load or core load.
//
// The trample grid covers the terrain grid, 1024 cells of 6.25 m along each side
// (docs/game/path_search.md), with cells of `trampleCellM`. It is split into square tiles
// of `tileSideCells` cells along each side, and only the tiles that a unit crossed in the past
// `recoverySec` hold cells; a dense grid would take 2.5 GB of address space for the 6400 m
// square. The `maxTrampleTiles` tiles of 8 m and 3.8 KB (63 MB in all) cover about a square
// kilometer, a fortieth of the map. Tracks last 2 minutes, and 16 m tiles would run short: a 3 m
// track fills a fifth of each tile it crosses. The 8 m tiles hold about twice as much track per
// megabyte.
//
// The track reaches `trampleWidthFraction` of the entity radius to each side of the unit center,
// because the radius reaches about half the length of a vehicle, which is longer than it is wide.
// A unit stamps its track once it moved `minStampStepM` from its previous stamp;
// otherwise, a parked unit that shifts a little would turn the grass under it at every frame. A
// move longer than `maxStampStepM` is taken as a new unit in a reused entity, and stamps
// nothing. A still vehicle stamps no track, and without a stamp under its body at each frame, the
// grass under it would stand up again `recoverySec` after its final move. The body strip lies
// along the unit heading, the map vector (sin, cos) of the angle at `gc::entityHeadingAngle`
// (docs/game/entities.md).
//
// The tracks follow the shown position of each unit, where its model is drawn. At each frame,
// `CL_Entity::Interpolate` (0x4bbe10) moves the shown position of a client entity toward its
// dead-reckoned position by a fraction of the gap: 4 times the frame time, from the console
// variable `movement_smoothing` (docs/game/sessions.md). It adds no velocity, so that the drawn
// model trails the server position by about speed / 4: 5 m at 20 m/s. Tracks at the server
// position would flatten the grass ahead of a moving model. The client entity table holds pointers
// indexed by the entity id, which server and client entities share.
//
// After the first pass, the tufts of a cell bend down over `flattenSec`, and after the most
// recent pass, they stand up again over `recoverySec`. Both run slowly at the start and at the
// end (`smoothStep`). A pass over grass that is still rising continues the bend from its current
// lean: the cell holds the start time of a virtual bend that would reach that lean at the pass,
// found by inverting `smoothStep`. A bend that started from upright at the pass would make the
// grass spring up first.
//
// A pass in a new direction over bent grass turns its lean, a map vector of up to unit length,
// from its value at the pass to the new direction over `turnSec`, slowly at the start and at the
// end. A turn at once would make the grass jump. The vector moves along a straight line, and on a
// reversed pass it shrinks through upright on the way. Below `minLeanLength`, the lean has no
// stable direction, and the grass is drawn as untrampled grass.
//
// With the `grass_trample` setting off, the grass build bends no tufts, but the tracks are still
// recorded.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <tuple>

#include "mod.h"
#include "graphics.h"
#include "gc_application.h"
#include "gc_entities.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "pathfinding.h"
#include "grass_trample.h"
#include "fog_of_war.h"
#include "gc_path_search.h"
#include "fast_math.h"
#include "segment.h"
#include "vector.h"

using namespace std;

namespace {

constexpr float trampleCellM = 0.5f;        // cell side length
constexpr int tileSideCells = 16;           // cells along each tile side
constexpr int gridSideTiles = 800;          // tiles along each map side
constexpr int mapSideCells = gridSideTiles * tileSideCells;
static_assert(mapSideCells * trampleCellM >= gc::mapSideM, "the trample grid covers the map");
constexpr int maxTrampleTiles = 16384;
constexpr int noTile = 0;        // `TrampleState.tileNumber` entry of a tile without cells
// Direction level of a cell that no unit crossed since `getTile` took its tile.
constexpr int standingLevel = 0;
constexpr int directionSteps = 254;        // steps per turn, counterclockwise from the x axis
constexpr float turnSec = 0.5f;            // duration of a lean turn; first guess, TODO: confirm
constexpr float flattenSec = 0.5f;         // time to bend flat; first guess, TODO: confirm
constexpr float recoverySec = 120.0f;
constexpr float minLeanLength = 1e-3f;
constexpr float turnVectorScale = 127.0f;        // stored lean byte of unit length
constexpr float minStampStepM = 0.25f;
constexpr float maxStampStepM = 20.0f;
constexpr float frontReachFraction = 0.25f;         // extra reach ahead per entity radius; chosen
constexpr float trampleWidthFraction = 0.5f;        // track half width per entity radius; chosen

// Cells of one tile, row by row, each row along the x axis. The times are on the game clock.
struct TrampleTile_ {
    float bendStartSec[squared(tileSideCells)];           // start of the virtual bend
    float cellPassSec[squared(tileSideCells)];            // most recent pass over the cell
    float turnStartSec[squared(tileSideCells)];           // pass that started the turn
    int8_t turnStartLeanX[squared(tileSideCells)];        // x part of the lean at that pass
    int8_t turnStartLeanY[squared(tileSideCells)];        // y part of the lean at that pass
    // `standingLevel`, or 1 plus the most recent travel direction, in `directionSteps` steps
    uint8_t directionLevel[squared(tileSideCells)];
    int gridIndex;              // entry of the tile in `TrampleState.tileNumber`
    float latestPassSec;        // most recent pass over any cell of the tile
};

// Map position of the most recent track stamp of a unit, and the direction level of that stamp.
struct StampedUnit_ {
    uintptr_t entityAddress;        // game entity of the unit, only compared
    V2 pos;
    int directionLevel;        // travel direction, or the heading until the unit first moves
};

// Tile numbers of the trample grid, and the counts of tiles and stored unit stamps.
struct TrampleState_ {
    // For each tile of the map, row by row, its index in `TrampleTiles` plus 1, or `noTile`.
    uint16_t tileNumber[squared(gridSideTiles)] = {};
    int tileCount = 0;        // entries in use in `TrampleTiles`
    bool isFullLogged =
        false;                   // a full `TrampleTiles` was logged since the grid was cleared
    int stampedCount = 0;        // entries in use in `StampedUnits`
};

constinit TrampleState_ TrampleState;
// The first `TrampleState.tileCount` tiles are in use, in no fixed order (`freeRisenTiles`).
constinit TrampleTile_ TrampleTiles[maxTrampleTiles] = {};
// Stamps of the units listed in the previous frame, and the list that the current frame builds.
constinit StampedUnit_ StampedUnits[sim::maxUnits] = {};
constinit StampedUnit_ NextStampedUnits[sim::maxUnits] = {};


// `getTile` returns the tile of `Tiles` at column `x` and row `y` of `State`, adding it with
// standing grass when missing and `canAdd`, or `nullptr` otherwise or when all tiles are in use.
TrampleTile_ *getTile(int x,
                      int y,
                      bool canAdd,
                      TrampleState_ &State,
                      span<TrampleTile_, maxTrampleTiles> Tiles) {

    int index = y * gridSideTiles + x;
    int tileNumber = State.tileNumber[index];
    if (tileNumber != noTile) {
        TrampleTile_ *Found = &Tiles[tileNumber - 1];
        return Found;
    }
    if (!canAdd)
        return nullptr;

    if (State.tileCount == maxTrampleTiles) {
        if (!State.isFullLogged) {
            mod::writeLog("grass: trample: all %d tiles in use, tracks outside them are skipped",
                          maxTrampleTiles);
        }
        State.isFullLogged = true;
        return nullptr;
    }
    // The cell times need no reset, because `flattenCell` writes them before they are read.
    TrampleTile_ &Tile = Tiles[State.tileCount];
    memset(Tile.directionLevel, standingLevel, sizeof Tile.directionLevel);
    Tile.gridIndex = index;
    State.tileCount++;
    State.tileNumber[index] = static_cast<uint16_t>(State.tileCount);
    return &Tile;
}


// `findCell` returns the tile that holds map cell (`x`, `y`), or `nullptr` when the tile is
// missing and not added (`canAdd`, `getTile`), and the index of the cell in the tile.
tuple<TrampleTile_ *, int> findCell(int x,
                                    int y,
                                    bool canAdd,
                                    TrampleState_ &State,
                                    span<TrampleTile_, maxTrampleTiles> Tiles) {

    TrampleTile_ *Tile = getTile(x / tileSideCells, y / tileSideCells, canAdd, State, Tiles);
    int index = (y % tileSideCells) * tileSideCells + x % tileSideCells;
    return tuple{Tile, index};
}


// `findFlatFraction` returns how far the grass of a cell is bent at `gameSec`, from 0 upright to
// 1 flat: the bend fraction done, times the rise fraction left after the most recent pass.
float findFlatFraction(const TrampleTile_ &Tile, int index, float gameSec) {
    if (Tile.directionLevel[index] == standingLevel)
        return 0;

    float bendSec = gameSec - Tile.bendStartSec[index];
    float riseSec = gameSec - Tile.cellPassSec[index];
    float bendFraction = smoothStep(0, flattenSec, bendSec);
    float riseFraction = smoothStep(0, recoverySec, riseSec);
    float flatFraction = bendFraction * (1 - riseFraction);
    return flatFraction;
}


// `findLevelDirection` returns the unit map vector of the travel direction that the direction
// level `directionLevel` stands for.
V2 findLevelDirection(int directionLevel) {
    float angle = 2.0f * pi * (directionLevel - 1) / directionSteps;
    V2 direction = {
        .x = cos(angle),
        .y = sin(angle),
    };
    return direction;
}


// `findTurnedLean` returns the lean of a cell at `gameSec`, without its flat fraction: the lean at
// the turn start, moved toward the direction of the most recent pass by the turn fraction done.
V2 findTurnedLean(const TrampleTile_ &Tile, int index, float gameSec) {
    V2 target = findLevelDirection(Tile.directionLevel[index]);
    float sinceTurnSec = gameSec - Tile.turnStartSec[index];
    float turnFraction = smoothStep(0, turnSec, sinceTurnSec);

    V2 start = {
        .x = Tile.turnStartLeanX[index] / turnVectorScale,
        .y = Tile.turnStartLeanY[index] / turnVectorScale,
    };

    V2 toTarget = vecSub(target, start);
    V2 lean = vecAdd(start, vecMult(toTarget, turnFraction));
    return lean;
}


// `startCellTurn` starts a lean turn of a cell at `gameSec`, from the lean `lean`, rounded to
// the stored bytes.
void startCellTurn(TrampleTile_ &Tile, int index, V2 lean, float gameSec) {
    Tile.turnStartSec[index] = gameSec;
    Tile.turnStartLeanX[index] = static_cast<int8_t>(lrint(lean.x * turnVectorScale));
    Tile.turnStartLeanY[index] = static_cast<int8_t>(lrint(lean.y * turnVectorScale));
}


// `flattenCell` records a pass at `gameSec` in direction `directionLevel`: it moves the bend
// start back to match the current flat fraction, and turns the lean toward the new direction.
void flattenCell(TrampleTile_ &Tile, int index, int directionLevel, float gameSec) {
    float flatFraction = findFlatFraction(Tile, index, gameSec);

    // Upright grass has no lean to turn from; a pass in the same direction lets a turn go on.
    if (flatFraction <= 0) {
        V2 direction = findLevelDirection(directionLevel);
        startCellTurn(Tile, index, direction, gameSec);
    } else if (directionLevel != Tile.directionLevel[index]) {
        V2 lean = findTurnedLean(Tile, index, gameSec);
        startCellTurn(Tile, index, lean, gameSec);
    }
    // The bend start goes back to where `smoothStep` reaches `flatFraction` (cubic formula):
    //   3 t^2 - 2 t^3 = flatFraction,  0 <= t <= 1
    //   t = 1/2 - sin(asin(1 - 2 flatFraction) / 3)
    float stepFraction = 0.5f - sin(asin(1 - 2 * flatFraction) / 3);
    float bendSec = flattenSec * stepFraction;

    Tile.bendStartSec[index] = gameSec - bendSec;
    Tile.cellPassSec[index] = gameSec;
    Tile.directionLevel[index] = static_cast<uint8_t>(directionLevel);
    Tile.latestPassSec = gameSec;
}


// `findCellCoordinate` returns the cell column or row that holds the x or y coordinate
// `pos`, clamped to the map.
int findCellCoordinate(float pos) {
    int cell = static_cast<int>(floor(pos / trampleCellM));
    int coordinate = clamp(cell, 0, mapSideCells - 1);
    return coordinate;
}


// `makeDirectionLevel` returns the direction level of travel along (`x`, `y`): 1 plus the
// nearest of the `directionSteps` steps per turn.
int makeDirectionLevel(float x, float y) {
    float turns = atan2(y, x) / (2.0f * pi);
    if (turns < 0)
        turns += 1;

    // A direction just clockwise of the x axis rounds up to a full turn, which is step 0.
    int step = lround(turns * directionSteps) % directionSteps;
    int level = 1 + step;
    return level;
}


// `stampTrack` records a pass at `gameSec` in direction `directionLevel` in every cell whose
// center lies within `halfWidth` of the segment from `start` to `end`, a strip with round ends:
//
//      .-----------------------.
//     (  start ---------> end   )      `halfWidth` on each side of the segment
//      '-----------------------'
//
void stampTrack(V2 start,
                V2 end,
                float halfWidth,
                int directionLevel,
                float gameSec,
                TrampleState_ &State,
                span<TrampleTile_, maxTrampleTiles> Tiles) {

    float halfWidth2 = squared(halfWidth);

    // Only the cells in the bounding box of the strip can lie within `halfWidth` of the segment.
    int minCellX = findCellCoordinate(fmin(start.x, end.x) - halfWidth);
    int minCellY = findCellCoordinate(fmin(start.y, end.y) - halfWidth);
    int maxCellX = findCellCoordinate(fmax(start.x, end.x) + halfWidth);
    int maxCellY = findCellCoordinate(fmax(start.y, end.y) + halfWidth);
    for (int cellY = minCellY; cellY <= maxCellY; cellY++) {
        for (int cellX = minCellX; cellX <= maxCellX; cellX++) {
            V2 center = {
                .x = (cellX + 0.5f) * trampleCellM,
                .y = (cellY + 0.5f) * trampleCellM,
            };

            V2 nearest = segment::getClosestPoint(center, start, end);
            V2 offset = vecSub(center, nearest);
            if (vecLenSquared(offset) > halfWidth2)
                continue;
            auto [Tile, index] = findCell(cellX, cellY, true, State, Tiles);
            if (Tile)
                flattenCell(*Tile, index, directionLevel, gameSec);
        }
    }
}


// `findStampedUnit` returns the stamp of `entity` in the previous frame's `Units`, or `nullptr`,
// trying `likelyIndex` first, since the order changes only when units joined or left.
const StampedUnit_ *findStampedUnit(const void *entity,
                                    int likelyIndex,
                                    span<const StampedUnit_> Units) {

    auto entityAddress = reinterpret_cast<uintptr_t>(entity);
    if (likelyIndex < ssize(Units) && Units[likelyIndex].entityAddress == entityAddress)
        return &Units[likelyIndex];

    for (const StampedUnit_ &Unit : Units) {
        if (Unit.entityAddress == entityAddress)
            return &Unit;
    }
    return nullptr;
}


// `findShownPos` returns the map position where the model of `entity` is drawn: the shown
// position of its client entity, or its server position when it has no client entity.
V2 findShownPos(const void *entity) {
    const void *clientEntity = gc::findClientEntity(gc::readU16(entity, gc::entityId));
    V2 pos;
    if (clientEntity)
        pos = gc::readShownPosition(clientEntity);
    else
        pos = gc::readEntityPosition(entity);
    return pos;
}


// `findNextStamp` returns the stamp of the unit of `Current` to store for the next frame,
// `Current` when new, and whether its move from the stamp `Previous` stamps a track.
tuple<StampedUnit_, bool> findNextStamp(const StampedUnit_ &Current,
                                        const StampedUnit_ *Previous) {

    // For a unit seen for the first time, the direction level of its heading is used.
    StampedUnit_ Unit = Current;
    if (!Previous)
        return tuple{Unit, false};

    V2 move = vecSub(Unit.pos, Previous->pos);
    float length = vecLen(move);

    // The previous stamp is stored again after a shorter move, so that the moves add up.
    if (length < minStampStepM) {
        Unit.pos = Previous->pos;
        Unit.directionLevel = Previous->directionLevel;
        return tuple{Unit, false};
    }
    bool isTrack = length <= maxStampStepM;
    if (isTrack)
        Unit.directionLevel = makeDirectionLevel(move.x, move.y);
    return tuple{Unit, isTrack};
}


// `stampUnit` stamps the track of `entity` since its previous stamp `Previous` and the ground
// under its body, at its shown position, and returns the stamp to store for the next frame.
StampedUnit_ stampUnit(const void *entity,
                       const StampedUnit_ *Previous,
                       float gameSec,
                       TrampleState_ &State,
                       span<TrampleTile_, maxTrampleTiles> Tiles) {

    float radius = gc::readFloat(entity, gc::entityRadius);
    float halfWidth = trampleWidthFraction * radius;
    float angle = gc::readFloat(entity, gc::entityHeadingAngle);

    V2 heading = {
        .x = sin(angle),
        .y = cos(angle),
    };

    StampedUnit_ Current = {
        .entityAddress = reinterpret_cast<uintptr_t>(entity),
        .pos = findShownPos(entity),
        .directionLevel = makeDirectionLevel(heading.x, heading.y),
    };

    auto [Unit, isTrack] = findNextStamp(Current, Previous);
    if (isTrack) {
        stampTrack(Previous->pos, Unit.pos, halfWidth, Unit.directionLevel, gameSec, State, Tiles);
    }

    // The round ends of the body strip reach `radius` behind the center and farther ahead.
    float backDist = radius - halfWidth;
    float frontDist = radius * (1 + frontReachFraction) - halfWidth;
    V2 backEnd = vecSub(Current.pos, vecMult(heading, backDist));
    V2 frontEnd = vecAdd(Current.pos, vecMult(heading, frontDist));

    // The body strip lies under the model's current position, with the track's direction level.
    stampTrack(backEnd, frontEnd, halfWidth, Unit.directionLevel, gameSec, State, Tiles);
    return Unit;
}


// `freeRisenTiles` frees the tiles that no unit crossed in the past `recoverySec`, where all
// grass stands again. The final tile in use is moved into each freed entry, and is tested next.
void freeRisenTiles(float gameSec,
                    TrampleState_ &State,
                    span<TrampleTile_, maxTrampleTiles> Tiles) {

    int index = 0;
    while (index < State.tileCount) {
        if (gameSec - Tiles[index].latestPassSec < recoverySec) {
            index++;
            continue;
        }
        State.tileNumber[Tiles[index].gridIndex] = noTile;
        State.tileCount--;
        if (index < State.tileCount) {
            Tiles[index] = Tiles[State.tileCount];
            State.tileNumber[Tiles[index].gridIndex] = static_cast<uint16_t>(index + 1);
        }
    }
}

}        // --------------------- END namespace ---------------------


// `grass::noteTrampleFrame` stamps the visible vehicles and hovercraft on the ground and frees
// the tiles where all grass stands again. Outside a mission, it only clears the previous stamps.
void grass::noteTrampleFrame(bool isMission) {
    if (!isMission) {
        TrampleState.stampedCount = 0;
        return;
    }
    float gameSec = static_cast<float>(gc::readGameClockSec());

    // In slot order, most units sit at the list index of the previous frame (`findStampedUnit`).
    span<const StampedUnit_> PreviousUnits(StampedUnits, TrampleState.stampedCount);
    int nextCount = 0;
    for (int i = 0; i < sim::maxSquads; i++) {
        const void *squad = bridge::getGameSquad(i);
        if (!squad)
            continue;
        uint8_t team = gc::readByte(squad, gc::squadTeam);
        for (const void *entity : gc::getSquadMembers(squad)) {
            // Units beyond the first `sim::maxUnits` leave no tracks.
            if (nextCount == sim::maxUnits || !gc::isOnGround(entity))
                continue;
            if (!gc::isVehicleMoverType(gc::readMoverType(entity)))
                continue;

            // Hidden units are left off the list, so that no track reveals them, also once seen.
            V2 pos = gc::readEntityPosition(entity);
            const void *unitType = gc::readPointer(entity, gc::entityType);
            if (fog::isUnitHidden(team, unitType, pos.x, pos.y))
                continue;
            const StampedUnit_ *Previous = findStampedUnit(entity, nextCount, PreviousUnits);
            NextStampedUnits[nextCount] =
                stampUnit(entity, Previous, gameSec, TrampleState, TrampleTiles);
            nextCount++;
        }
    }
    copy_n(NextStampedUnits, nextCount, StampedUnits);
    TrampleState.stampedCount = nextCount;
    freeRisenTiles(gameSec, TrampleState, TrampleTiles);
}


// `grass::clearTrampleGrid` removes all tracks and frees all tiles. The tile contents are reset
// only when `getTile` takes them again.
void grass::clearTrampleGrid() {
    memset(TrampleState.tileNumber, noTile, sizeof TrampleState.tileNumber);
    TrampleState.tileCount = 0;
    TrampleState.isFullLogged = false;
    TrampleState.stampedCount = 0;
}


// `grass::findTrampled` reads the cell under the position without adding a tile, and splits the
// turned lean of the cell into its unit direction and a length that scales the flat fraction.
optional<grass::TrampledGrass_> grass::findTrampled(float x, float y, float gameSec) {
    // Clamped like the stamps, so that a root off the map reads no cell outside the grid.
    int cellX = findCellCoordinate(x);
    int cellY = findCellCoordinate(y);
    auto [Tile, index] = findCell(cellX, cellY, false, TrampleState, TrampleTiles);
    if (!Tile)
        return nullopt;

    float flatFraction = findFlatFraction(*Tile, index, gameSec);
    if (flatFraction <= 0)
        return nullopt;

    // Scaling by the lean length takes the grass through upright during a reversed turn.
    V2 lean = findTurnedLean(*Tile, index, gameSec);
    float length = vecLen(lean);
    if (length < minLeanLength)
        return nullopt;

    grass::TrampledGrass_ Trampled = {
        .directionX = lean.x / length,
        .directionY = lean.y / length,
        .flatFraction = flatFraction * length,
    };
    return Trampled;
}
