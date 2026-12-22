// Grass build: `grass::startBuild` finds the grass blocks in view, and fills them with tufts in
// parallel jobs of the workers.cpp pool; on one thread, the build took about 9 ms per frame on
// W_MISSION8 at the 880 m range. The jobs take the visible blocks in turn through
// `nextBlockIndex`, nearest first, and each job writes its tufts to its own slice of
// `GrassVertices`. The grass layout is described in grass.cpp.
//
// Past `fullDensityM` from the camera, the fraction of candidates that grow falls as
// 1 / distance, and the tufts grow as sqrt(distance). The tufts then cover about the same screen
// area at each distance, and the tuft count grows only linearly with the grass range. The tufts
// shrink to nothing near the camera, where they would fill the view, and over the outer
// `rangeFadeFraction` (grass.cpp) of the grass range. The layout values are first values, not
// tuned yet.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <tuple>
#include <windows.h>
#include <x86intrin.h>

#include "profiler.h"
#include "settings.h"
#include "grass_build.h"
#include "grass_cache.h"
#include "grass_ground.h"
#include "grass_noise.h"
#include "grass_shadows.h"
#include "grass_trample.h"
#include "grass_tuft.h"
#include "grass_view.h"
#include "grass_wind.h"
#include "workers.h"
#include "fog_of_war.h"
#include "fast_math.h"
#include "hashing.h"
#include "rng.h"
#include "timer.h"

using namespace std;

namespace {

constexpr int tuftsPerCell = 8;               // candidate tufts per cell
constexpr int maxBlocks = 10000;              // above the 95 x 95 blocks of a 1500 m range
constexpr float fullDensityM = 80.0f;         // thinning and growth start beyond it
constexpr float nearFadeStartM = 1.5f;        // camera distance of zero-size tufts
constexpr float nearFadeEndM = 5.0f;          // camera distance of full-size tufts
// Excess of the threshold over the rank at which a tuft reaches full size, in candidate fractions.
constexpr float growMargin = 0.15f;
constexpr float minSizeFactor = 0.05f;        // smaller tufts are left out
// Bare patches of the `grass_sparsity` setting: a mix of two value noises (`findCoverFraction`).
constexpr float barePatchM = 15.0f;                     // noise cell, about the patch width
constexpr float bareDetailM = 6.0f;                     // weaker noise cell, for uneven edges
constexpr float barePatchWeight = 0.7f;                 // weight of the 15 m noise in the mix
constexpr float bareEdgeLevel = 0.04f;                  // thinning range around the bare level
constexpr uint32_t barePatchSalt = 0x2c1b3c6du;         // hash salt of the 15 m noise
constexpr uint32_t bareDetailSalt = 0x297a2d39u;        // hash salt of the 6 m noise
constexpr float halfDiagonalPerSide =
    0.71f;                                        // half the diagonal of a square, in square sides
constexpr int heightSamplesPerSide = 4;           // ground heights along each block side
constexpr float maxGroundHeightM = 255.0f;        // highest ground height, the largest height byte
constexpr float slopeStart = 0.6f;        // slope (rise per meter) where grass starts to thin
constexpr float slopeEnd = 0.9f;          // slope where no grass grows
// Fraction of the added light in the tuft color; 0.5 lit tufts above the ground. TODO: confirm
// value
constexpr float flashLightFraction = 0.25f;
constexpr int vertexBufferCount = 2;        // the drawn tufts, and the build of the next frame
// Values of the 4 x 4 `worldToClip` matrix.
constexpr int matrixValueCount = squared(scene::matrixSide);
// Side in blocks of the square around the camera at the longest range, plus a partial block per
// side.
constexpr float rangeSideBlocks = 2 * settings::grassDistanceMaxM / grass::blockSideM + 2;
static_assert(squared(rangeSideBlocks) <= maxBlocks);

// Grass block in `VisibleBlocks`.
struct GrassBlock_ {
    int blockX;        // counted in blocks from the map origin
    int blockY;
    float flatDistanceM;        // from the camera to the block center
};

// The build of one frame that all jobs share.
struct GrassBuild_ {
    int blockCount;                      // blocks in `blocks`
    volatile LONG nextBlockIndex;        // next block that no job has taken yet
    const grass::View_ *view;
    const grass::GroundTables_ *ground;
    const GrassBlock_ *blocks;        // visible blocks, nearest first
    // Ground cache of each entry of `blocks`, at the same index, or `nullptr`
    grass::BlockCache_ *const *blocksCache;
};

// Profiler stages of the build jobs, timed in processor ticks (`addStageTicks`).
enum class BuildStage { BLOCK_LISTS, GROUND, FOG, LIGHT, WIND_TRACKS, TUFT, COUNT };

constexpr int stageCount = static_cast<int>(BuildStage::COUNT);

// One build job and its slice of `GrassVertices`.
struct GrassBuildJob_ {
    GrassBuild_ *build;
    int vertexCount;                        // vertices written to the slice
    int vertexLimit;                        // vertices the slice holds
    grass::Vertex_ *vertices;               // first vertex of the slice
    grass::BlockGusts_ *gusts;              // gust circles near the current block
    grass::BlockShadows_ *shadows;          // shadow polygons near the current block
    double busySec;                         // time in `runBuildJob`, for the profiler
    int stagesCallCount[stageCount];        // calls of each stage in the current frame
    uint64_t
        stagesTickCount[stageCount];        // processor ticks of each stage in the current frame
};

// Profiler section of each build stage.
constexpr prof::TimedSection stageSections[stageCount] = {
    prof::TimedSection::GRASS_STAGE_BLOCK_LISTS, prof::TimedSection::GRASS_STAGE_GROUND,
    prof::TimedSection::GRASS_STAGE_FOG,         prof::TimedSection::GRASS_STAGE_LIGHT,
    prof::TimedSection::GRASS_STAGE_WIND_TRACKS, prof::TimedSection::GRASS_STAGE_TUFT,
};

// More build data of one frame: the block caches, the matrix copy, and the profiler start.
struct TuftBuild_ {
    // Ground cache of each entry of `VisibleBlocks`, at the same index, or `nullptr` when the
    // block has no cache slot. Each cache holds one entry per cell of a block.
    grass::BlockCache_ *blocksCache[maxBlocks] = {};
    float worldToClip[matrixValueCount] = {};        // copy of the matrix of `BuildView`
    double startSec = 0;                             // start of the job run, for the profiler
    uint64_t startTicks = 0;                         // processor ticks at the same time
};

constinit GrassBuild_ GrassBuild = {};
// Copies of the view, its scene view and wind, and the ground tables, read by the build jobs.
constinit grass::View_ BuildView = {};
constinit scene::View_ BuildSceneView = {};
constinit grass::Wind_ BuildWind = {};
constinit grass::GroundTables_ BuildGround = {};
constinit TuftBuild_ TuftBuild;

// Tuft vertices in two buffers, `quadVertexCount` per quad and one quad or more per tuft.
constinit grass::Vertex_ GrassVertices[vertexBufferCount][grass::maxVertices] = {};
// Tufts written by each build job, per vertex buffer, in job order.
constinit grass::VertexSlice_ VertexSlices[vertexBufferCount][grass::maxBuildJobs] = {};
// Grass blocks of the current frame that pass the view test, nearest first.
constinit GrassBlock_ VisibleBlocks[maxBlocks] = {};
constinit GrassBuildJob_ BuildJobs[grass::maxBuildJobs] = {};
// Shadow polygons and gust circles near the current block of each entry of `BuildJobs`.
constinit grass::BlockShadows_ JobShadows[grass::maxBuildJobs] = {};
constinit grass::BlockGusts_ JobGusts[grass::maxBuildJobs] = {};
constinit grass::GustCircle_ JobGustCircles[grass::maxBuildJobs][grass::maxBlockGustCircles] = {};


// `findCoverFraction` returns the fraction of candidate tufts left by the bare patches at (`x`,
// `y`): 0 inside, 1 outside, and a smooth step of the noise mix around `bareLevel` at the edge.
float findCoverFraction(const grass::View_ &View, float x, float y) {
    if (!View.hasBarePatches)
        return 1;

    float patchLevel = grass::findPatchNoise(x / barePatchM, y / barePatchM, barePatchSalt);
    float detailLevel = grass::findPatchNoise(x / bareDetailM, y / bareDetailM, bareDetailSalt);
    float level = barePatchWeight * patchLevel + (1 - barePatchWeight) * detailLevel;
    float coverFraction =
        smoothStep(View.bareLevel - bareEdgeLevel, View.bareLevel + bareEdgeLevel, level);
    return coverFraction;
}


// `addStageTicks` adds the `__rdtsc` ticks since `startTicks` and one call to `stage` of `Job`.
// `__rdtsc` costs less than the performance counter. TODO: confirm equal rates on all processors.
void addStageTicks(GrassBuildJob_ &Job, BuildStage stage, uint64_t startTicks) {
    int stageIndex = static_cast<int>(stage);
    Job.stagesTickCount[stageIndex] += __rdtsc() - startTicks;
    Job.stagesCallCount[stageIndex]++;
}


// `findFlatDistanceM` returns the distance on the map, without the height, from the camera to the
// map position (`x`, `y`).
float findFlatDistanceM(const grass::View_ &View, float x, float y) {
    float dx = x - View.scene->cameraPos.x;
    float dy = y - View.scene->cameraPos.y;
    float distanceM = sqrt(squared(dx) + squared(dy));
    return distanceM;
}


// `findMaxTuftHeightM` returns an upper limit of the tuft heights: the tallest random height times
// the tuft size factor and the tallest size patch factor, grown as at the grass range.
float findMaxTuftHeightM(const grass::View_ &View) {
    float maxPatchFactor = 1 + grass::maxPatchHeightFraction;
    float maxRandomHeight = grass::minTuftHeightM + grass::tuftHeightSpreadM;
    float maxGrowth = sqrt(fmax(View.rangeM / fullDensityM, 1.0f));
    float maxHeightM = maxRandomHeight * View.sizeScale * maxGrowth * maxPatchFactor;
    return maxHeightM;
}


// `isBlockVisible` returns false when the grass block at (`blockMinX`, `blockMinY`) can hold no
// visible tuft: its ground box, grown by `tuftReachM` and `maxTuftHeightM`, is out of view.
bool isBlockVisible(const grass::View_ &View,
                    const grass::GroundTables_ &Ground,
                    float blockMinX,
                    float blockMinY,
                    float maxTuftHeightM,
                    float tuftReachM) {

    float side = grass::blockSideM;
    float sampleStep = side / (heightSamplesPerSide - 1);
    float minX = blockMinX - tuftReachM;
    float minY = blockMinY - tuftReachM;
    float maxX = blockMinX + side + tuftReachM;
    float maxY = blockMinY + side + tuftReachM;

    // Most blocks fail this test of a box over every map height, and skip the height samples.
    scene::WorldPoint_ MapLowCorner = {
        .x = minX,
        .height = 0,
        .y = minY,
    };

    scene::WorldPoint_ MapHighCorner = {
        .x = maxX,
        .height = maxGroundHeightM + maxTuftHeightM,
        .y = maxY,
    };

    if (!scene::isBoxVisible(*View.scene, MapLowCorner, MapHighCorner))
        return false;

    float lowest = INFINITY;
    float highest = -INFINITY;
    for (int i = 0; i < heightSamplesPerSide; i++) {
        for (int j = 0; j < heightSamplesPerSide; j++) {
            float x = blockMinX + j * sampleStep;
            float y = blockMinY + i * sampleStep;
            float height = get<0>(grass::findGroundHeight(Ground, x, y));
            lowest = fmin(lowest, height);
            highest = fmax(highest, height);
        }
    }
    // On ground with grass, missed cell corners rise at most `slopeEnd` times a sample step.
    float margin = slopeEnd * sampleStep;

    scene::WorldPoint_ LowCorner = {
        .x = minX,
        .height = lowest - margin,
        .y = minY,
    };

    scene::WorldPoint_ HighCorner = {
        .x = maxX,
        .height = highest + margin + maxTuftHeightM,
        .y = maxY,
    };

    bool isVisible = scene::isBoxVisible(*View.scene, LowCorner, HighCorner);
    return isVisible;
}


// `compareBlockDistances` orders two `GrassBlock_` entries for `qsort` by their flat distance
// from the camera, nearest first.
int compareBlockDistances(const void *first, const void *second) {
    float firstDistanceM = static_cast<const GrassBlock_ *>(first)->flatDistanceM;
    float secondDistanceM = static_cast<const GrassBlock_ *>(second)->flatDistanceM;
    if (firstDistanceM > secondDistanceM)
        return 1;
    if (firstDistanceM < secondDistanceM)
        return -1;
    return 0;
}


// Block search of one frame, shared by all search jobs (`runBlockSearchJob`).
struct BlockSearch_ {
    int firstX;        // first block column and row of the square around the camera
    int firstY;
    int lastX;        // last block column of the square
    int rowCount;
    volatile LONG blockCount;          // blocks found, can pass `maxBlocks`
    volatile LONG nextRowIndex;        // next row that no job has taken yet
    GrassBlock_ *blocks;
    const grass::View_ *view;
    const grass::GroundTables_ *ground;
    float maxTuftHeightM;        // upper limit of the tuft heights, from `findMaxTuftHeightM`
    float tuftReachM;            // farthest reach of a tuft past its root along the map
};


// `runBlockSearchJob` is a pool job on `argument`, a `BlockSearch_`, that takes block rows until
// none is left, and adds their blocks in range and in view to `blocks` of the search.
void runBlockSearchJob(void *argument) {
    auto Search = static_cast<BlockSearch_ *>(argument);
    const grass::View_ *View = Search->view;
    float side = grass::blockSideM;
    float blockHalfDiagonal = halfDiagonalPerSide * side;

    while (true) {
        int rowIndex = InterlockedIncrement(&Search->nextRowIndex) - 1;
        if (rowIndex >= Search->rowCount)
            return;

        int y = Search->firstY + rowIndex;

        for (int x = Search->firstX; x <= Search->lastX; x++) {
            float blockMinX = x * side;
            float blockMinY = y * side;
            float centerX = blockMinX + 0.5f * side;
            float centerY = blockMinY + 0.5f * side;
            float flatDistanceM = findFlatDistanceM(*View, centerX, centerY);

            // A block reaches the range when its center lies at most half a diagonal beyond it.
            bool isInRange = flatDistanceM - blockHalfDiagonal <= View->rangeM;
            if (!isInRange)
                continue;
            if (!isBlockVisible(*View, *Search->ground, blockMinX, blockMinY,
                                Search->maxTuftHeightM, Search->tuftReachM))
                continue;

            // `maxBlocks` covers the longest range, so that this test only guards the array end.
            int blockIndex = InterlockedIncrement(&Search->blockCount) - 1;
            if (blockIndex >= maxBlocks)
                return;

            Search->blocks[blockIndex].blockX = x;
            Search->blocks[blockIndex].blockY = y;
            Search->blocks[blockIndex].flatDistanceM = flatDistanceM;
        }
    }
}


// `findVisibleBlocks` fills `Blocks` with the grass blocks in range and view, sorted nearest
// first, and returns their count. `jobCount` search jobs split the block rows.
int findVisibleBlocks(const grass::View_ &View,
                      const grass::GroundTables_ &Ground,
                      int jobCount,
                      span<GrassBlock_, maxBlocks> Blocks) {

    // Block rows of the square around the camera that holds the grass range.
    float side = grass::blockSideM;
    int firstX = static_cast<int>(floor((View.scene->cameraPos.x - View.rangeM) / side));
    int firstY = static_cast<int>(floor((View.scene->cameraPos.y - View.rangeM) / side));
    int lastX = static_cast<int>(floor((View.scene->cameraPos.x + View.rangeM) / side));
    int lastY = static_cast<int>(floor((View.scene->cameraPos.y + View.rangeM) / side));

    // A tuft reaches past its root by its half width and by its lean, a trampled bend included.
    float maxTuftHeightM = findMaxTuftHeightM(View);
    float maxHalfWidth = 0.5f * (grass::minTuftWidthRatio + grass::tuftWidthRatioSpread);
    float maxLean = grass::maxTuftLean + sin(grass::flatLeanRad);
    float tuftReachM = (maxHalfWidth + maxLean) * maxTuftHeightM;

    BlockSearch_ Search = {
        .firstX = firstX,
        .firstY = firstY,
        .lastX = lastX,
        .rowCount = lastY - firstY + 1,
        .blockCount = 0,
        .nextRowIndex = 0,
        .blocks = Blocks.data(),
        .view = &View,
        .ground = &Ground,
        .maxTuftHeightM = maxTuftHeightM,
        .tuftReachM = tuftReachM,
    };

    // The search jobs count every block they find, also past the end of `Blocks`.
    double searchStartSec = timer::readClockSec();
    for (int i = 0; i < jobCount; i++) {
        workers::submitJob(runBlockSearchJob, &Search);
    }
    workers::waitForJobs();
    prof::add(prof::TimedSection::GRASS_BLOCK_JOBS, searchStartSec);
    int foundCount = Search.blockCount;
    int blockCount = min(foundCount, maxBlocks);

    // With the nearest blocks first, full vertex slices leave out mostly the farthest tufts.
    double sortStartSec = timer::readClockSec();
    qsort(Blocks.data(), static_cast<size_t>(blockCount), sizeof Blocks[0], compareBlockDistances);
    double sortSec = timer::readClockSec() - sortStartSec;
    prof::addTotals(prof::TimedSection::GRASS_BLOCK_SORT, sortSec, blockCount);
    return blockCount;
}


// `findTuftSizeFactor` returns the size factor of a tuft grown to `growthFraction` of its size:
// larger with `flatDistanceM`, zero at the range end, and smaller at a short `cameraDistanceM`.
float findTuftSizeFactor(const grass::View_ &View,
                         float flatDistanceM,
                         float cameraDistanceM,
                         float growthFraction) {

    float fadeStartM = View.rangeM - View.rangeFadeM;
    float rangeFade = 1 - smoothStep(fadeStartM, View.rangeM, flatDistanceM);
    float nearFade = smoothStep(nearFadeStartM, nearFadeEndM, cameraDistanceM);
    float distanceGrowth = sqrt(fmax(flatDistanceM / fullDensityM, 1.0f));
    float sizeFactor = growthFraction * distanceGrowth * rangeFade * nearFade;
    return sizeFactor;
}


// `findCandidateGround` returns the tile sample, ground height, and density fraction (lit grass
// density times slope fraction, 0 on blocked or grassless ground) of a root at (`x`, `y`).
grass::CandidateGround_ findCandidateGround(const grass::GroundTables_ &Ground, float x, float y) {
    grass::CandidateGround_ CandidateGround = {
        .densityFraction = 0,
        .heightM = 0,
        .sample = grass::findGroundSample(Ground, x, y),
    };

    if (!CandidateGround.sample)
        return CandidateGround;

    // Flashes would turn lit ground into bare sand; clouds scale all channels alike, not the hue.
    float addedLightFraction = 0;
    bool isCloudUsed = false;
    array<float, grass::colorChannels> steadyLight =
        grass::interpolateGroundLight(Ground, x, y, addedLightFraction, isCloudUsed);
    float density = grass::findLitGrassDensity(*CandidateGround.sample, steadyLight);
    if (density <= 0 || grass::isBlockedGround(Ground, x, y))
        return CandidateGround;

    // The height lookup gives the slope too, and runs only for the roots that can hold grass.
    auto [height, slope] = grass::findGroundHeight(Ground, x, y);
    float slopeFraction = 1 - smoothStep(slopeStart, slopeEnd, slope);
    CandidateGround.heightM = height;
    CandidateGround.densityFraction = density * slopeFraction;
    return CandidateGround;
}


// `addCellTufts` appends the tufts of grass cell (`cellX`, `cellY`) to the slice of `Job`, and
// returns their vertex count. Candidates grow where their random rank is below their threshold.
int addCellTufts(const grass::View_ &View,
                 const grass::GroundTables_ &Ground,
                 GrassBuildJob_ &Job,
                 grass::BlockCache_ *Cache,
                 int cellIndex,
                 int cellX,
                 int cellY,
                 float blockMaxFraction) {

    grass::Vertex_ *Vertices = &Job.vertices[Job.vertexCount];
    int freeVertexCount = Job.vertexLimit - Job.vertexCount;

    // Later candidates rank higher, so that a first rank past `blockMaxFraction` rules out the
    // cell.
    uint32_t firstRandomState = rng::start(hashing::mixCell(cellX, cellY, 0));
    float firstRank = rng::drawFraction(firstRandomState) / tuftsPerCell;
    if (firstRank >= blockMaxFraction)
        return 0;

    // The cell point nearest the camera has the highest distance fraction of the cell.
    float cellSide = grass::cellSideM;
    float centerX = (cellX + 0.5f) * cellSide;
    float centerY = (cellY + 0.5f) * cellSide;
    float nearestDistanceM =
        findFlatDistanceM(View, centerX, centerY) - halfDiagonalPerSide * cellSide;
    if (nearestDistanceM > View.rangeM)
        return 0;

    float cellDistanceFraction = fullDensityM / fmax(nearestDistanceM, fullDensityM);
    float maxFraction = cellDistanceFraction * View.candidateFraction;

    // The ranks rise with `i`, so that the loop stops at the first that reaches `maxFraction`.
    int vertexCount = 0;
    for (int i = 0; i < tuftsPerCell; i++) {
        float lowestRank = i / static_cast<float>(tuftsPerCell);
        if (lowestRank >= maxFraction || freeVertexCount - vertexCount < grass::quadVertexCount)
            break;
        uint32_t randomState =
            rng::start(hashing::mixCell(cellX, cellY, static_cast<uint32_t>(i)));
        float rank = (i + rng::drawFraction(randomState)) / tuftsPerCell;

        // With density fractions at most 1, this rank and the later ones fail the ground test
        // below.
        if (rank >= maxFraction)
            break;

        scene::WorldPoint_ Root = {
            .x = (cellX + rng::drawFraction(randomState)) * cellSide,
            .height = 0,
            .y = (cellY + rng::drawFraction(randomState)) * cellSide,
        };

        // `Cache`, `nullptr` for an uncached block, holds the first candidates of each cell.
        bool isCached = Cache != nullptr && i < grass::cachedCandidatesPerCell;
        grass::CandidateGround_ UncachedGround;
        grass::CandidateGround_ *CandidateGround = &UncachedGround;
        if (isCached)
            CandidateGround = &Cache->grounds[cellIndex][i];
        if (!isCached || CandidateGround->densityFraction == grass::unknownDensityFraction) {
            uint64_t groundStart = __rdtsc();
            *CandidateGround = findCandidateGround(Ground, Root.x, Root.y);
            addStageTicks(Job, BuildStage::GROUND, groundStart);
        }
        const grass::GroundSample_ *Sample = CandidateGround->sample;
        float densityFraction = CandidateGround->densityFraction;
        if (!Sample || rank >= maxFraction * densityFraction)
            continue;

        // The fog light changes during a mission, so that the ground cache cannot hold it.
        uint64_t fogStart = __rdtsc();
        float fogLight = fog::findLightFactor(Root.x, Root.y);
        addStageTicks(Job, BuildStage::FOG, fogStart);
        if (fogLight <= 0)
            continue;

        // The flat distance is used, or a raised camera would see thinner grass than a low one.
        Root.height = CandidateGround->heightM;
        float cover = findCoverFraction(View, Root.x, Root.y);
        float flatDistanceM = findFlatDistanceM(View, Root.x, Root.y);
        float distanceFraction = fullDensityM / fmax(flatDistanceM, fullDensityM);
        float threshold = distanceFraction * densityFraction * cover * View.candidateFraction;
        if (rank >= threshold)
            continue;

        // The margin scales like the threshold, or a low `grass_density` would stretch the growth.
        float margin = growMargin * View.candidateFraction;

        // With a plain cut at the threshold, tufts would pop in and out as the camera moves.
        float growthFraction = clamp((threshold - rank) / margin, 0.0f, 1.0f);
        float cameraDistanceM = scene::findDistance(View.scene->cameraPos, Root);
        float sizeFactor =
            findTuftSizeFactor(View, flatDistanceM, cameraDistanceM, growthFraction);
        if (sizeFactor < minSizeFactor)
            continue;

        // Unlike the density, the tuft color includes the clouds and a part of the added light.
        uint64_t lightStart = __rdtsc();
        bool isCloudUsed = true;
        array<float, grass::colorChannels> light =
            grass::interpolateGroundLight(Ground, Root.x, Root.y, flashLightFraction, isCloudUsed);
        addStageTicks(Job, BuildStage::LIGHT, lightStart);

        // The fog of war dims the drawn ground too, or tufts would stand out on hidden ground.
        for (float &level : light) {
            level *= fogLight;
        }
        // With `grass_trample` off, no tuft is trampled.
        uint64_t windStart = __rdtsc();
        float gustStrength = grass::findGust(*View.wind, *Job.gusts, Root.x, Root.y);
        V2 downwash = grass::findDownwash(*View.wind, Root.x, Root.y);
        optional<grass::TrampledGrass_> Trampled;
        if (View.isTrampleOn)
            Trampled = grass::findTrampled(Root.x, Root.y, View.gameSec);
        addStageTicks(Job, BuildStage::WIND_TRACKS, windStart);

        uint64_t tuftStart = __rdtsc();
        vertexCount +=
            grass::addTuft(View, *Sample, light, Root, randomState, sizeFactor, gustStrength,
                           downwash, Trampled ? &*Trampled : nullptr, Ground, *Job.shadows,
                           span(&Vertices[vertexCount], freeVertexCount - vertexCount));
        addStageTicks(Job, BuildStage::TUFT, tuftStart);
    }
    return vertexCount;
}


// `addBlockTufts` adds the tufts of the cells in `Block` to the vertex slice of `Job`, and
// stops when the slice is full. `Cache` is the ground cache of the block, or `nullptr`.
void addBlockTufts(const grass::View_ &View,
                   const grass::GroundTables_ &Ground,
                   GrassBuildJob_ &Job,
                   const GrassBlock_ &Block,
                   grass::BlockCache_ *Cache) {

    // Without the block list, each tuft would be tested against every shadow polygon of the frame.
    float side = grass::blockSideM;
    float blockMinX = Block.blockX * side;
    float blockMinY = Block.blockY * side;
    uint64_t listsStart = __rdtsc();
    grass::pickBlockShadows(*Job.shadows, Block.blockX, Block.blockY);
    grass::pickBlockGusts(*View.wind, *Job.gusts, blockMinX, blockMinY, side);
    addStageTicks(Job, BuildStage::BLOCK_LISTS, listsStart);

    // The nearest block point gives the highest distance fraction; the other factors are at
    // most 1.
    float nearestX = clamp(View.scene->cameraPos.x, blockMinX, blockMinX + side);
    float nearestY = clamp(View.scene->cameraPos.y, blockMinY, blockMinY + side);
    float nearestDistanceM = findFlatDistanceM(View, nearestX, nearestY);
    float distanceFraction = fullDensityM / fmax(nearestDistanceM, fullDensityM);
    float blockMaxFraction = distanceFraction * View.candidateFraction;

    // The cache holds the cells of the block row by row, from its lowest map corner.
    int sideCells = grass::blockSideCells;
    int firstCellX = Block.blockX * sideCells;
    int firstCellY = Block.blockY * sideCells;
    for (int cellY = firstCellY; cellY < firstCellY + sideCells; cellY++) {
        for (int cellX = firstCellX; cellX < firstCellX + sideCells; cellX++) {
            int cellIndex = (cellY - firstCellY) * sideCells + cellX - firstCellX;
            Job.vertexCount +=
                addCellTufts(View, Ground, Job, Cache, cellIndex, cellX, cellY, blockMaxFraction);
            if (Job.vertexLimit - Job.vertexCount < grass::quadVertexCount)
                return;
        }
    }
}


// `runBuildJob` is the build job that the pool runs with `argument`, a `GrassBuildJob_`. It
// takes the next visible block that no job has taken, until no block is left or its slice is full.
void runBuildJob(void *argument) {
    auto Job = static_cast<GrassBuildJob_ *>(argument);
    GrassBuild_ *Build = Job->build;
    double startSec = timer::readClockSec();

    while (Job->vertexLimit - Job->vertexCount >= grass::quadVertexCount) {
        int blockIndex = InterlockedIncrement(&Build->nextBlockIndex) - 1;
        if (blockIndex >= Build->blockCount)
            break;
        addBlockTufts(*Build->view, *Build->ground, *Job, Build->blocks[blockIndex],
                      Build->blocksCache[blockIndex]);
    }
    Job->busySec = timer::readClockSec() - startSec;
}

}        // --------------------- END namespace ---------------------


// `grass::startBuild` finds the grass blocks visible in `FrameView`, and submits the jobs that
// fill the other vertex buffer than the previous build with their tufts, nearest block first.
void grass::startBuild(grass::BuildStatus_ &Status,
                       const grass::View_ &FrameView,
                       const grass::GroundTables_ &FrameGround) {

    // The jobs can still run in the next frame, after the inputs of the caller are gone.
    BuildSceneView = *FrameView.scene;
    BuildWind = *FrameView.wind;
    memcpy(TuftBuild.worldToClip, FrameView.scene->worldToClip, sizeof TuftBuild.worldToClip);
    BuildSceneView.worldToClip = TuftBuild.worldToClip;
    BuildView = FrameView;
    BuildView.scene = &BuildSceneView;
    BuildView.wind = &BuildWind;
    BuildGround = FrameGround;

    // The tufts of the previous build can still be drawn from its buffer.
    Status.bufferIndex = 1 - Status.bufferIndex;
    double blocksStartSec = timer::readClockSec();
    int blockCount = findVisibleBlocks(BuildView, BuildGround, Status.jobCount, VisibleBlocks);

    // `grass::findBlockCache` takes no lock; with too few slots, the farthest blocks go uncached.
    double cacheStartSec = timer::readClockSec();
    grass::startCacheFrame(BuildGround.version);
    for (int i = 0; i < blockCount; i++) {
        TuftBuild.blocksCache[i] =
            grass::findBlockCache(VisibleBlocks[i].blockX, VisibleBlocks[i].blockY);
    }
    prof::add(prof::TimedSection::GRASS_CACHE_LOOKUP, cacheStartSec);

    GrassBuild = GrassBuild_{
        .blockCount = blockCount,
        .nextBlockIndex = 0,
        .view = &BuildView,
        .ground = &BuildGround,
        .blocks = VisibleBlocks,
        .blocksCache = TuftBuild.blocksCache,
    };

    prof::add(prof::TimedSection::GRASS_BLOCK_SEARCH, blocksStartSec);

    // Each job gets an equal slice of the vertex buffer.
    TuftBuild.startSec = timer::readClockSec();
    TuftBuild.startTicks = __rdtsc();
    int sliceVertexCount = grass::maxVertices / Status.jobCount;
    for (int i = 0; i < Status.jobCount; i++) {
        BuildJobs[i].build = &GrassBuild;
        BuildJobs[i].shadows = &JobShadows[i];
        BuildJobs[i].gusts = &JobGusts[i];
        JobGusts[i].circles = JobGustCircles[i];

        int firstVertexIndex = i * sliceVertexCount;
        BuildJobs[i].vertexLimit = sliceVertexCount;
        BuildJobs[i].vertices = &GrassVertices[Status.bufferIndex][firstVertexIndex];

        BuildJobs[i].vertexCount = 0;
        BuildJobs[i].busySec = 0;
        memset(BuildJobs[i].stagesTickCount, 0, sizeof BuildJobs[i].stagesTickCount);
        memset(BuildJobs[i].stagesCallCount, 0, sizeof BuildJobs[i].stagesCallCount);
        workers::submitJob(runBuildJob, &BuildJobs[i]);
    }
    Status.isPending = true;
}


// `grass::waitForBuild` waits for the jobs of `grass::startBuild`, points `Status.builtSlices` to
// the filled part of each job slice, and stores their vertex count in `Status`.
void grass::waitForBuild(grass::BuildStatus_ &Status) {
    workers::waitForJobs();
    Status.isPending = false;

    // The processor tick rate is not known, so that it is measured over the build time.
    double buildSec = timer::readClockSec() - TuftBuild.startSec;
    double ticksPerSec = (__rdtsc() - TuftBuild.startTicks) / buildSec;
    prof::add(prof::TimedSection::GRASS_BUILD, TuftBuild.startSec);
    double busySec = 0;
    for (int i = 0; i < Status.jobCount; i++) {
        busySec += BuildJobs[i].busySec;
    }
    prof::addTotals(prof::TimedSection::GRASS_JOB_BUSY, busySec, Status.jobCount);
    for (int i = 0; i < stageCount; i++) {
        uint64_t ticks = 0;
        int callCount = 0;
        for (int j = 0; j < Status.jobCount; j++) {
            ticks += BuildJobs[j].stagesTickCount[i];
            callCount += BuildJobs[j].stagesCallCount[i];
        }
        prof::addTotals(stageSections[i], ticks / ticksPerSec, callCount);
    }
    // The slices are drawn in place, with gaps: moving them together took about 0.14 ms per frame.
    int vertexCount = 0;
    for (int i = 0; i < Status.jobCount; i++) {
        VertexSlices[Status.bufferIndex][i] = grass::VertexSlice_{
            .vertices = BuildJobs[i].vertices,
            .vertexCount = BuildJobs[i].vertexCount,
        };

        vertexCount += BuildJobs[i].vertexCount;
    }
    // The tuft section counts the tuft quads as its calls.
    prof::addTotals(prof::TimedSection::GRASS_TUFTS, 0, vertexCount / grass::quadVertexCount);
    Status.builtVertexCount = vertexCount;
    Status.builtSlices = span(VertexSlices[Status.bufferIndex], Status.jobCount);
}
