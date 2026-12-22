// Wind in the grass (grass_wind.cpp): the wind direction, gust blobs that travel with the wind,
// the flutter of the tuft tops, and the downwash under landing dropships. Once per frame,
// `grass::readWind` reads the wind on the main thread, and the grass build jobs use it to pick
// the gusts of each grass block and to find the gust and the downwash at each tuft root.
#pragma once

#include "vector.h"

namespace grass {

constexpr int circlesPerGust = 5;        // circles per gust blob (grass_wind.cpp)
// Gust cells of 210 m that can reach a 32 m block: 2 x 2 under it, widened by one per side.
constexpr int maxBlockGustCells = 16;
constexpr int maxBlockGustCircles = maxBlockGustCells * circlesPerGust;
// Most downwash sources stored, for all teams landing at once. TODO: confirm the most ships.
constexpr int maxDownwashSources = 32;

// One circle of a gust blob, in gust lattice coordinates (gust cells).
struct GustCircle_ {
    float centerX;
    float centerY;
    float radiusSquared;
    float strength;        // strength of the blob in the current frame, from 0 to 1
};

// Gust blobs that can reach one grass block, from `grass::pickBlockGusts`.
struct BlockGusts_ {
    GustCircle_ *circles;        // blob after blob, `circlesPerGust` each; storage of the caller
    int circleCount;             // at most `maxBlockGustCircles`, the size of `circles`
};

// Wind of one frame, from `grass::readWind`; the build jobs read only this copy.
struct Wind_ {
    // Wind direction, gusts, and flutter of the tuft tops.
    float directionX;           // x part of the unit vector toward which the wind blows; y is 0
    float gustLeanScale;        // factor of the gust lean (`grass_wind` setting in grass.cpp)
    float gustOffsetX;          // shift of the gust lattice along the x axis in cells, wrapped
    float gustLifeCount;        // game clock in gust lives, wrapped
    float flutterPhase;         // flutter phase in turns, from 0 to 1
    // Downwash sources noted in the past 1.5 s, at the same index in the three arrays.
    float downwashXs[maxDownwashSources];        // map position under the ship
    float downwashYs[maxDownwashSources];
    float downwashStrengths[maxDownwashSources];        // push, faded since its most recent note
    int downwashSourceCount;
};

// `grass::readWind` returns the wind at the game clock `gameSec` and a copy of the downwash
// sources. Call it on the main thread, since `grass::noteDownwash` writes them without a lock.
Wind_ readWind(float gustLeanScale, double gameSec);

// `grass::pickBlockGusts` fills `Gusts` with the current blobs that can reach the square from
// (`blockMinX`, `blockMinY`) of side `blockSide`, at most 32 m: the side of one grass block.
void pickBlockGusts(const Wind_ &Wind,
                    BlockGusts_ &Gusts,
                    float blockMinX,
                    float blockMinY,
                    float blockSide);

// `grass::findGust` returns the gust strength (0 to 1) at (`x`, `y`), from the blobs in `Gusts`,
// which `grass::pickBlockGusts` must fill for the block that holds the position.
float findGust(const Wind_ &Wind, const BlockGusts_ &Gusts, float x, float y);

// `grass::findDownwash` returns the sum of the downwash pushes of `Wind` at (`x`, `y`), at most 2
// long: map directions away from each ship, scaled by a strength that fades to 0 at 120 m.
V2 findDownwash(const Wind_ &Wind, float x, float y);

}
