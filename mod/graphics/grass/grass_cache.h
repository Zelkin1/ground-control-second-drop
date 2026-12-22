#pragma once

// The ground cache of the grass build (grass_cache.cpp) stores, for the grass blocks near the
// camera, the ground data of the first candidate tufts of each cell (the possible tufts, tried in
// a fixed order): the tile texture block, the ground height, and the density fraction, the
// fraction of full grass density that the ground allows at the tuft root. Without the cache, the
// tuft build (grass_build.cpp) would look up this data again in every frame, and these lookups
// took most of the build time. The cached values are dropped when the ground version
// (`grass::GroundTables_::version`) changes; the lightmap and the ground heights are taken as
// fixed within a map.
//
// `grass::startCacheFrame` and `grass::findBlockCache` take no lock and must run on one thread
// while no build job runs. Each job then fills only the caches of the blocks it takes.

namespace grass {

struct GroundSample_;        // defined in grass_ground.h; the cache stores pointers to samples

// Grass blocks: squares of grass cells, for the view test, the ground cache, and the shadow bins.
constexpr float cellSideM = 2.0f;        // side of a square grass cell
constexpr int blockSideCells = 16;
constexpr float blockSideM = blockSideCells * cellSideM;
// Candidates per cell with cached ground data: those that can grow at 100 % `grass_density`.
constexpr int cachedCandidatesPerCell = 4;
// Density fraction of an entry that holds no data yet; the computed fractions range from 0 to 1.
constexpr float unknownDensityFraction = -1.0f;

// Ground data at the root of one candidate tuft, from `findCandidateGround` (grass_build.cpp).
struct CandidateGround_ {
    float densityFraction;              // lit grass density, lowered on steep slopes; 0 to 1
    float heightM;                      // ground height; valid where `densityFraction` is positive
    const GroundSample_ *sample;        // tile texture block, or `nullptr` where none is sampled
};

// Ground data of the cached candidates of one cell.
using CellGrounds = CandidateGround_[cachedCandidatesPerCell];

// Cache of one grass block (`blockX`, `blockY`), counted in blocks of 32 m from the map origin.
struct BlockCache_ {
    int blockX;
    int blockY;
    unsigned
        usedFrameNumber;        // most recent frame in which `grass::findBlockCache` returned it
    // One entry per cell of the block, ordered by the y coordinate, then the x coordinate, from
    // the block corner nearest the map origin, in storage owned by grass_cache.cpp.
    CellGrounds *grounds;
};

// `grass::startCacheFrame` starts a frame, before its `grass::findBlockCache` calls, and drops
// every cached block when the ground version `version` differs from that of the cached values.
void startCacheFrame(int version);

// `grass::findBlockCache` returns the cache of grass block (`blockX`, `blockY`), with no data for
// a new block, or `nullptr` outside the map or when the current frame uses every pooled cache.
BlockCache_ *findBlockCache(int blockX, int blockY);

}
