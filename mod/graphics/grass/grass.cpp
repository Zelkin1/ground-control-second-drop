// Grass: `hookDrawLitModels` draws grass tufts on the ground around the camera, right before the
// game draws the lit models of the scene. The `grass` setting turns it on.
//
// A tuft is an upright quad with the game's weeds texture, turned to face the screen. The ground
// is split into one fixed grid of square grass cells, out to the grass range from the camera: the
// flat map distance of the `grass_distance` setting. A hash of the cell coordinates gives each
// candidate tuft of a cell its place and a rank from 0 to 1, so that each tuft stands at the same
// place in every frame without being stored. A candidate grows when its rank lies below a
// threshold: the grass density of the lit ground color under it (grass_ground.cpp), lowered on
// steep ground and far from the camera, and scaled by the `grass_density` setting. The added light
// of weapon fire and explosions is left out of the density. As the camera moves, a tuft grows in
// or shrinks out while the threshold passes its rank, instead of popping. No tuft grows on roads
// or on the terrain grid cells that block every ground unit inside the playfield; these cells
// cover the buildings and cliffs (grass_ground.cpp). With the `fog_of_war` setting on, no tuft
// grows on unexplored ground either (fog_of_war.cpp). The `grass_size` setting scales the tuft
// sizes. The cells are grouped into square blocks. Parallel jobs test the blocks against the view
// and fill them, nearest first (grass_build.cpp).
//
// The vertex color is the ground color under the tuft, lit like the terrain: by the lightmap, the
// scrolling cloud shadows and a fraction of the added light (grass_ground.cpp). The tuft is
// darkened in pieces where it stands inside the shadows of units drawn during the previous frame
// (grass_shadows.cpp). The draw multiplies the texture colors by the vertex color, which is
// divided by the mean texture color, so that the tufts show the ground hue with the light and dark
// detail of the texture. The `grass_brightness` setting scales the vertex color. The fog fades the
// tufts to the fog color of the camera. Two fixed noise patterns over the map shift the ground
// color of each tuft a little in hue and in shade.
//
// The tuft tops lean with the wind, and the wind blows the same way as the cloud shadows drift.
// Round gusts travel with the wind, and the tufts inside a gust lean farther and look brighter.
// The `grass_wind` setting scales only the gust lean. With the `grass_trample` setting on, the
// tufts on the tracks of vehicles and hovercraft (grass_trample.cpp) bend down toward the unit
// travel, and then stand up again over time.
//
// The draw cuts the tufts out of their texture with an alpha test. With the `grass_soft_edges`
// setting on, a second pass after the lit models blends in the half-transparent outline pixels
// that the first pass left out (grass_draw.cpp). This pass writes no depth, and where the edges
// of two tufts overlap, the one drawn last shows. The jobs take the blocks in a different order
// at each frame, and edges drawn job by job would flicker on the far grass seen from close to the
// ground. Edges drawn block by block from the farthest block, in map order inside each block,
// would show the 32 m blocks as squares on the far grass. The pass draws a copy of the tufts
// sorted from far to near instead, by a counting sort over depth steps (`orderEdgeVertices`).
//
// `buildWorldVertex` (grass_tuft.cpp) tests the tuft vertices against the view, and computes
// their fog and color like the game's polygon pipeline (fog and color table). grass_draw.cpp
// draws them as world points, and the device transforms them with a projection built from the
// game view. The projection already includes the `ui_scale` stretch (ui_scale.cpp), and the draw
// bypasses the hook that would stretch each vertex again.
//
// With more than one logical processor, the build jobs of the next frame start right after the
// grass draw of the current frame, with its view, and run while the game draws the rest of the
// scene. `grass::finishBuild` waits for them at the end of the frame.
//
// The ground data of the first candidate tufts of each cell is stored per block (grass_cache.cpp),
// and the build skips a cell when its first candidate cannot grow anywhere in the block.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <thread>
#include <tuple>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "graphics.h"
#include "game_textures.h"
#include "profiler.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "grass_draw.h"
#include "grass_ground.h"
#include "grass_shadows.h"
#include "grass_trample.h"
#include "grass_build.h"
#include "grass_view.h"
#include "grass_wind.h"
#include "fog_of_war.h"
#include "fast_math.h"
#include "vector.h"
#include "timer.h"

using namespace std;

namespace {

constexpr const char *grassTexturePath = "textures/W_WEEDS_02.tga";
// Fraction of the candidates of a cell that can grow at 100 % `grass_density`.
constexpr float defaultCandidateFraction = 0.5f;
constexpr float rangeFadeFraction = 0.18f;        // fraction of the range; 160 m at an 880 m range
constexpr int depthBucketCount = 4096;            // depth steps of the edge sort
constexpr int bareQuantileCount = 11;        // noise mix quantiles, 0 % to 100 % in 10 % steps
// Below this squared length of `clipXFactors`, the screen's right falls back to the x axis.
constexpr float minRightLengthSquared = 1e-12f;

// Noise mix levels with 0 %, 10 %, ... 100 % of the ground below them, from 2 million points.
constexpr float bareNoiseQuantiles[bareQuantileCount] = {
    0.0255f, 0.3028f, 0.367f,  0.4151f, 0.4567f, 0.4975f,
    0.5385f, 0.5804f, 0.6307f, 0.6994f, 0.9819f,
};

// Inputs of the two grass passes from `prepareGrassDraw`, besides the scene view of the frame.
struct GrassDraw_ {
    IDirect3DDevice7 *device;                      // device of the scene draw
    void *texture;                                 // grass texture (`grassTexturePath`)
    span<const grass::VertexSlice_> slices;        // drawn tufts per build job
};

// Counting sort of the drawn tuft quads by view depth (`orderEdgeVertices`).
struct EdgeSort_ {
    // Quad count per depth bucket, then the first quad index of each bucket in `EdgeVertices`.
    int bucketsStart[depthBucketCount] = {};
    // Depth bucket of each quad, in the order of the build job slices.
    int quadsBucket[grass::maxQuads] = {};
    float quadsDepth[grass::maxQuads] = {};        // view depth of each quad, in the same order
};

// State of the build ahead: the build of the next frame, during the current one.
struct BuildAhead_ {
    bool isOn = false;           // set at install from the processor count
    bool isReady = false;        // a finished build ahead is left for the next draw
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::DrawModelListFunction drawLitModels = nullptr;
};

constinit Originals_ Orig;
constinit EdgeSort_ EdgeSort;
constinit BuildAhead_ BuildAhead;
constinit grass::BuildStatus_ BuildStatus;
constinit game_tex::KeptTexture_ KeptGrassTexture = {};

// Vertices of the drawn tuft quads, in the order that `orderEdgeVertices` gives them.
constinit grass::Vertex_ EdgeVertices[grass::maxVertices] = {};

// Settings stored by `grass::installHooks`, read at each frame.
constinit const settings::ModConfig_ *GrassConfig = nullptr;


// `findBareLevel` returns the noise mix level with the fraction `bareFraction` of the ground below
// it, interpolated in `bareNoiseQuantiles`.
float findBareLevel(float bareFraction) {
    float index = clamp(bareFraction, 0.0f, 1.0f) * (bareQuantileCount - 1);
    int lowIndex = static_cast<int>(index);

    // At a fraction of 1, `lowIndex + 1` would read past the table.
    if (lowIndex >= bareQuantileCount - 1)
        return bareNoiseQuantiles[bareQuantileCount - 1];

    float lowLevel = bareNoiseQuantiles[lowIndex];
    float highLevel = bareNoiseQuantiles[lowIndex + 1];
    float level = lowLevel + (highLevel - lowLevel) * (index - lowIndex);
    return level;
}


// `readGrassSettings` stores in `View` the `grass_*` settings of `Config`: range and fade length,
// candidate fraction, tuft size, brightness, and sheen factors, trampling, and bare patch level.
void readGrassSettings(grass::View_ &View, const settings::ModConfig_ &Config) {
    View.rangeM = Config.grassDistanceM;
    View.rangeFadeM = rangeFadeFraction * View.rangeM;
    View.candidateFraction =
        Config.grassDensityPercent / percentPerWhole * defaultCandidateFraction;
    View.sizeScale = Config.grassSizePercent / percentPerWhole;
    View.brightnessScale = Config.grassBrightnessPercent / percentPerWhole;
    View.gustSheenScale = Config.grassGustSheenPercent / percentPerWhole;
    View.gustSheenFogScale = Config.grassGustSheenFogPercent / percentPerWhole;

    View.isTrampleOn = Config.isGrassTrampleOn;
    View.hasBarePatches = Config.grassSparsityPercent > 0;
    View.bareLevel = findBareLevel(Config.grassSparsityPercent / percentPerWhole);
}


// `readGrassView` reads the scene view of `gameView` (scene_view.cpp) into `SceneView`, and the
// map direction of the screen's right edge into `View`. Returns false without a camera position.
[[nodiscard]] bool readGrassView(const void *gameView,
                                 scene::View_ &SceneView,
                                 grass::View_ &View) {

    if (!scene::read(gameView, SceneView))
        return false;
    View.scene = &SceneView;

    // On the map, the x coordinate in clip space grows fastest along (`matrix[0]`, `matrix[8]`).
    const float *matrix = SceneView.worldToClip;
    V2 clipXFactors = {
        .x = matrix[0],
        .y = matrix[8],
    };
    V2 mapX = {
        .x = 1,
        .y = 0,
    };
    V2 right = vecNormalize(clipXFactors, minRightLengthSquared, mapX);
    View.rightX = right.x;
    View.rightY = right.y;
    return true;
}


// `prepareGrassDraw` fills `SceneView`, builds the tufts of `gameView` or takes the finished build
// ahead, and starts the next build ahead. Returns the pass inputs, or nothing without tufts.
[[nodiscard]] optional<GrassDraw_> prepareGrassDraw(const void *gameView,
                                                    scene::View_ &SceneView,
                                                    const settings::ModConfig_ &Config,
                                                    BuildAhead_ &Ahead,
                                                    grass::BuildStatus_ &Status,
                                                    game_tex::KeptTexture_ &KeptTexture) {

    double setupStartSec = timer::readClockSec();
    IDirect3DDevice7 *Device = scene::findDevice();
    if (!Device)
        return nullopt;
    optional<grass::GroundTables_> Ground = grass::readGroundTables();
    if (!Ground)
        return nullopt;

    // The mission load (0x429940) frees all textures; `game_tex::getOrLoad` loads this one again.
    void *texture = game_tex::getOrLoad(KeptTexture, grassTexturePath);
    if (!texture)
        return nullopt;

    grass::View_ View;
    if (!readGrassView(gameView, SceneView, View))
        return nullopt;
    readGrassSettings(View, Config);

    // As in the terrain draw, since the table pointer at 0x6ade00 can hold the gray-mode table.
    SceneView.colorTable = Ground->worldColorTable;

    // Without bump mapping, the terrain draw does not multiply the ground by the bump texture.
    View.bumpLevel = Ground->isBumpOn ? Ground->bumpLevel : 1.0f;

    double gameSec = gc::readGameClockSec();
    grass::Wind_ Wind = grass::readWind(Config.grassWindPercent / percentPerWhole, gameSec);
    View.wind = &Wind;
    View.gameSec = static_cast<float>(gameSec);
    prof::add(prof::TimedSection::GRASS_SETUP, setupStartSec);

    // No build ahead is ready at the first frame, nor after a frame without grass.
    if (!Ahead.isOn || !Ahead.isReady) {
        grass::startBuild(Status, View, *Ground);
        grass::waitForBuild(Status);
    }
    Ahead.isReady = false;
    if (Ahead.isOn)
        grass::startBuild(Status, View, *Ground);
    if (Status.builtVertexCount == 0)
        return nullopt;

    GrassDraw_ Draw = {
        .device = Device,
        .texture = texture,
        .slices = Status.builtSlices,
    };
    return Draw;
}


// `findQuadDepth` returns the view depth of the tuft quad with the vertices `Corners`: the w
// coordinate in clip space of its center, through the `worldToClip` matrix, at least 0.
float findQuadDepth(const grass::Vertex_ *Corners, const float *worldToClip) {
    scene::WorldPoint_ Center = {};
    for (int i = 0; i < grass::quadVertexCount; i++) {
        Center.x += Corners[i].x;
        Center.height += Corners[i].height;
        Center.y += Corners[i].y;
    }
    Center.x /= grass::quadVertexCount;
    Center.height /= grass::quadVertexCount;
    Center.y /= grass::quadVertexCount;

    // Tufts built for the previous view can lie behind the camera, at depths with no bucket.
    float depth = fmax(scene::findClipPoint(worldToClip, Center).w, 0.0f);
    return depth;
}


// `storeQuadDepths` stores the depth of each tuft quad of `Slices` through `worldToClip` in
// `Sort`, and returns the largest depth and the quad count.
tuple<float, int> storeQuadDepths(span<const grass::VertexSlice_> Slices,
                                  const float *worldToClip,
                                  EdgeSort_ &Sort) {

    float maxDepth = 0;
    int quadCount = 0;
    for (const grass::VertexSlice_ &Slice : Slices) {
        for (int j = 0; j < Slice.vertexCount; j += grass::quadVertexCount) {
            float depth = findQuadDepth(&Slice.vertices[j], worldToClip);
            Sort.quadsDepth[quadCount] = depth;
            maxDepth = fmax(maxDepth, depth);
            quadCount++;
        }
    }
    return tuple{maxDepth, quadCount};
}


// `countDepthBuckets` stores in `Sort` the bucket of each of the first `count` quad depths
// and the quad count per bucket. The buckets split the depths from 0 to `maxDepth` evenly.
void countDepthBuckets(int count, float maxDepth, EdgeSort_ &Sort) {
    memset(Sort.bucketsStart, 0, sizeof Sort.bucketsStart);

    // With all quads at depth 0, a division by `maxDepth` would give no valid bucket index.
    float bucketScale = maxDepth > 0 ? (depthBucketCount - 1) / maxDepth : 0;
    for (int i = 0; i < count; i++) {
        int bucketIndex = static_cast<int>(Sort.quadsDepth[i] * bucketScale);
        Sort.quadsBucket[i] = bucketIndex;
        Sort.bucketsStart[bucketIndex]++;
    }
}


// `orderEdgeVertices` copies the quads of `Slices` to `Vertices`, sorted from far to near as seen
// from `SceneView` (in job order inside a depth bucket), and returns the copy as one slice.
grass::VertexSlice_ orderEdgeVertices(const scene::View_ &SceneView,
                                      span<const grass::VertexSlice_> Slices,
                                      EdgeSort_ &Sort,
                                      span<grass::Vertex_, grass::maxVertices> Vertices) {

    auto [maxDepth, quadCount] = storeQuadDepths(Slices, SceneView.worldToClip, Sort);
    countDepthBuckets(quadCount, maxDepth, Sort);

    // The farthest bucket starts at index 0, so that nearer quads are drawn over farther ones.
    int nextQuadIndex = 0;
    for (int i = depthBucketCount - 1; i >= 0; i--) {
        int count = Sort.bucketsStart[i];
        Sort.bucketsStart[i] = nextQuadIndex;
        nextQuadIndex += count;
    }
    int quadIndex = 0;
    for (const grass::VertexSlice_ &Slice : Slices) {
        for (int j = 0; j < Slice.vertexCount; j += grass::quadVertexCount) {
            int bucketIndex = Sort.quadsBucket[quadIndex];
            int targetQuadIndex = Sort.bucketsStart[bucketIndex];
            Sort.bucketsStart[bucketIndex]++;
            int targetVertexIndex = targetQuadIndex * grass::quadVertexCount;
            copy_n(&Slice.vertices[j], grass::quadVertexCount, &Vertices[targetVertexIndex]);
            quadIndex++;
        }
    }
    grass::Vertex_ *SortedVertices = Vertices.data();
    int vertexCount = quadCount * grass::quadVertexCount;
    return grass::VertexSlice_{
        .vertices = SortedVertices,
        .vertexCount = vertexCount,
    };
}


// `hookDrawLitModels` draws grass (`grass`), lit models, then soft edges (`grass_soft_edges`).
// Tufts are darkened by the unit shadows of the previous frame: the current ones are drawn later.
void hookDrawLitModels(void *gameView) {
    // The jobs of a pending build ahead read the shadows that `grass::startShadowFrame` replaces.
    if (BuildStatus.isPending)
        grass::finishBuild();
    double profileStartSec = timer::readClockSec();
    grass::startShadowFrame();

    // The terrain grid copy is taken even while the grass is off (grass_ground.h).
    grass::prepareTerrainGridCopy();
    prof::add(prof::TimedSection::GRASS_SETUP, profileStartSec);

    scene::View_ SceneView = {};
    optional<GrassDraw_> Draw;
    if (GrassConfig->isGrassOn) {
        Draw = prepareGrassDraw(gameView, SceneView, *GrassConfig, BuildAhead, BuildStatus,
                                KeptGrassTexture);
    }

    grass::DrawStyle_ Style = {
        .view = &SceneView,
        .isSoftEdged = GrassConfig->isGrassSoftEdgesOn,
        .edgeSoftness = GrassConfig->grassEdgeSoftnessPercent / percentPerWhole,
        .isTrilinear = GrassConfig->isGrassTrilinearOn,
        .mipBias = GrassConfig->grassMipBias,
    };

    if (Draw) {
        double drawStartSec = timer::readClockSec();
        grass::drawSolidPass(Draw->device, Draw->texture, Style, Draw->slices);
        prof::add(prof::TimedSection::GRASS_DRAW, drawStartSec);
    }
    prof::add(prof::TimedSection::GRASS, profileStartSec);

    // A second hook of the lit model draw would copy the jump of this one into its trampoline.
    profileStartSec = timer::readClockSec();
    fog::drawModelsByLight(Orig.drawLitModels, gameView, gc::settingsStaticModelCount,
                           gc::settingsStaticModels, false);
    prof::add(prof::TimedSection::STATIC_MODELS, profileStartSec);

    // The edges write no depth: a model behind them, drawn after them, would cover them.
    profileStartSec = timer::readClockSec();
    if (Draw && GrassConfig->isGrassSoftEdgesOn) {
        double sortStartSec = timer::readClockSec();
        grass::VertexSlice_ Slice =
            orderEdgeVertices(SceneView, Draw->slices, EdgeSort, EdgeVertices);
        prof::add(prof::TimedSection::EDGE_SORT, sortStartSec);
        grass::drawSoftEdges(Draw->device, Draw->texture, Style, span(&Slice, 1));
    }
    prof::add(prof::TimedSection::GRASS_EDGES, profileStartSec);
}

}        // --------------------- END namespace ---------------------


// `grass::finishBuild` waits for a pending build ahead, whose tufts the next grass draw will show.
// Without one, the next draw builds its own tufts.
void grass::finishBuild() {
    if (!BuildStatus.isPending) {
        BuildAhead.isReady = false;
        return;
    }
    double waitStartSec = timer::readClockSec();
    grass::waitForBuild(BuildStatus);
    prof::add(prof::TimedSection::GRASS_BUILD_WAIT, waitStartSec);
    BuildAhead.isReady = true;
}


// `grass::noteMapLoaded` makes the next grass draw average the tile and bump textures of map file
// `name`, clears the unit tracks, and waits for and drops a pending build ahead.
void grass::noteMapLoaded(const char *name) {
    grass::finishBuild();
    BuildAhead.isReady = false;
    grass::noteGroundMapLoaded(name);
    grass::clearTrampleGrid();
}


// `grass::installHooks` hooks the lit model draw, which draws the grass first, and the shadow part
// draw, which records the unit shadows. The hooks read `grass` from `Config` at each frame.
void grass::installHooks(api::InstallHookFunction installGameHook,
                         const settings::ModConfig_ &Config) {

    GrassConfig = &Config;

    // The pool has a thread on each logical processor but one; the waiting thread runs jobs too.
    int processorCount = static_cast<int>(thread::hardware_concurrency());
    BuildStatus.jobCount = min(processorCount, grass::maxBuildJobs);

    // With one logical processor, the pool has no threads, and a build ahead would only add lag.
    BuildAhead.isOn = processorCount > 1;
    mod::writeLog("grass: build one frame ahead %s (%d logical processors)",
                  BuildAhead.isOn ? "on" : "off", processorCount);

    Orig.drawLitModels = mod::installTypedHook<&hookDrawLitModels>(
        installGameHook, gc::drawLitModelsAddress, gc::drawLitModelsStolenBytes);
    if (!Orig.drawLitModels)
        mod::writeLog("grass: hook of the lit model draw failed: no grass");
    grass::installShadowHook(installGameHook);
}
