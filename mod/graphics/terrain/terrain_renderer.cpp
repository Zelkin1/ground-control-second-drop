// Terrain renderer: with the `terrain_renderer` setting on, the mod draws the visible terrain
// tiles at full detail, with one indexed Direct3D draw per tile texture.
//
// The terrain draw of each frame walks a quadtree over the map. A hook on that walk wraps it, and
// a hook on the tile draw records each visible tile instead of drawing it. After the walk,
// `drawCollectedTiles` builds 5 x 5 vertices per tile with the game's vertex colors, fog and
// texture coordinates, and lets Direct3D project them to the screen positions that the game would
// compute. The game's detail steps and height blending at distance are left out. With the setting
// off, or with maps and settings that the renderer does not handle, the game draws the terrain
// itself. The game functions are described in docs/game/drawing.md, "Terrain". Addresses are
// locations in gc.exe.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <span>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "fast_math.h"
#include "graphics.h"
#include "profiler.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_screen.h"
#include "scene_view.h"
#include "timer.h"

using namespace std;

namespace {

constexpr int cornerCount = 4;
constexpr int cellTriangleCorners = 6;        // 2 triangles per cell
constexpr int tileSideVertices = gc::tileSideCells + 1;
constexpr int tileVertexCount = squared(tileSideVertices);
constexpr int tileIndexCount = squared(gc::tileSideCells) * cellTriangleCorners;
// Index shifts and masks of the handled maps: 512 x 512 cells, 128 x 128 tiles.
constexpr int mapShift = 9;
constexpr int gridShift = 7;
constexpr int mapMask = gc::mapSideCells - 1;
constexpr int gridMask = gc::tileGridSideTiles - 1;
constexpr int colorChannelCount = 3;        // red, green, blue
// Untransformed vertices with diffuse and fog colors, and two texture coordinate pairs.
constexpr DWORD terrainVertexFormat = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2;
// Tiles per draw; a draw takes at most `D3DMAXNUMVERTICES` indices (TODO: confirm).
constexpr int maxDrawTiles = D3DMAXNUMVERTICES / tileIndexCount;
constexpr int maxTiles = squared(gc::tileGridSideTiles);

// Vertex in `terrainVertexFormat`, in world coordinates (meters).
struct TerrainVertex_ {
    float x;
    float height;
    float y;
    uint32_t diffuse;
    uint32_t specular;        // fog color
    float u;                  // tile texture coordinates
    float v;
    float bumpU;        // bump texture, added by renderer slot 29 in stage 1 with bump mapping on
    float bumpV;
};

// Visible tile recorded by `hookTileDraw`.
struct TileRecord_ {
    int firstCellX;        // lowest x coordinate of the map cells of the tile
    int firstCellY;
    int textureIndex;        // tile name index into the terrain's tile textures
    // Per corner of the game's tile draw: 0 at the first cell, 1 at the other side of the tile.
    int cornersColumn[cornerCount];
    int cornersRow[cornerCount];
    float uvsBySide[2][2][2];            // texture coordinates (u, v) by [column][row]
    float bumpUvsBySide[2][2][2];        // bump texture coordinates by [column][row]
};

// Bump texture coordinates of the tile draw (0x43c4c0) at corners 0 to 3, in tile sides.
constexpr float bumpCornerUvs[cornerCount][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};

// Game values that the vertices of one frame need, read once per terrain draw.
struct FrameInputs_ {
    const uint8_t *heightmap;
    const uint8_t *cloudMap;
    const uint8_t *addedLight;
    const uint8_t *colorTable;
    const uint32_t *fogTable;
    int cloudOffset;        // in 1/256 cells along the x axis of the map
    bool isCloudOn;
    float cloudlessFraction;        // cloud light fraction with clouds off
    float fogScale;                 // fog table index per unit of clip-space w
    float uScale;                   // tile texture coordinate factors
    float vScale;
    float cameraMatrix[scene::matrixSide * scene::matrixSide];        // world to clip
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::TerrainWalkFunction walk = nullptr;
    gc::TileDrawFunction tileDraw = nullptr;
};

// Walk state, tile order, and indices of the terrain draw of the current frame.
struct TerrainDraw_ {
    int walkDepth = 0;        // depth of the walk calls; the walk calls itself per child
    // Set while the walk records its tiles in `Tiles` instead of drawing them.
    bool isCollecting = false;
    int tileCount = 0;        // entries of `Tiles` in use
    // Indices into `Tiles`, grouped by texture by `sortTilesByTexture`.
    int tileOrder[maxTiles] = {};
    WORD indices[maxDrawTiles * tileIndexCount] = {};        // `tileIndexCount` per tile
    // One log line each: the device caps, and the first failed draw.
    bool isCapsLogged = false;
    bool isDrawErrorLogged = false;
};

constinit Originals_ Orig;
constinit TerrainDraw_ TerrainDraw;

constinit TileRecord_ Tiles[maxTiles] = {};        // tiles recorded by the walk
// Vertices of one draw, `tileVertexCount` per tile, indexed by `TerrainDraw.indices`.
constinit TerrainVertex_ TileVertices[maxDrawTiles * tileVertexCount] = {};

// Mod config. The walk hook reads its `terrain_renderer` setting at each terrain draw.
const settings::ModConfig_ *RendererConfig;


// `findUsableDevice` returns the Direct3D device for the current terrain draw, or `nullptr` when
// the setting of `Config` is off, a game object is missing, or the walk or map is not handled.
IDirect3DDevice7 *findUsableDevice(const void *terrain, const settings::ModConfig_ &Config) {
    const void *gameSettings = gc::readSettings();
    const void *renderer = gc::readRenderer();
    if (!Config.isTerrainRendererOn || !gameSettings || !renderer)
        return nullptr;

    // The renderer handles only the walks that start at level 9.
    if (gc::readByte(terrain, gc::terrainIsLevel9Walk) == 0)
        return nullptr;

    // The game's index shifts and masks must match the fixed values that the renderer uses.
    bool isMapLayout = gc::readMapShift() == mapShift && gc::readMapMask() == mapMask;
    bool isGridLayout = gc::readGridShift() == gridShift && gc::readGridMask() == gridMask;
    if (!isMapLayout || !isGridLayout)
        return nullptr;

    IDirect3DDevice7 *Device = gc::readPointer(renderer, gc::rendererDevice);
    return Device;
}


// `hookTileDraw` records a visible tile in `Tiles` instead of drawing it, while the walk of the
// current frame collects the tiles.
void __thiscall hookTileDraw(void *terrain,
                             void *corner0,
                             void *corner1,
                             void *corner2,
                             void *corner3,
                             const float *uv0,
                             const float *uv1,
                             const float *uv2,
                             const float *uv3,
                             int level,
                             int detailMode,
                             int clipFlags) {

    // The game's tile draw calls itself at lower levels for the parts of a tile that it splits.
    if (!TerrainDraw.isCollecting || level != gc::tileLevel || TerrainDraw.tileCount >= maxTiles) {
        Orig.tileDraw(terrain, corner0, corner1, corner2, corner3, uv0, uv1, uv2, uv3, level,
                      detailMode, clipFlags);
        return;
    }
    // The first cell of the tile is the one with the lowest x and y coordinates among its corners.
    const void *corners[cornerCount] = {corner0, corner1, corner2, corner3};
    const float *uvs[cornerCount] = {uv0, uv1, uv2, uv3};
    int cornersX[cornerCount];
    int cornersY[cornerCount];
    int firstCellX = INT_MAX;
    int firstCellY = INT_MAX;
    for (int i = 0; i < cornerCount; i++) {
        cornersX[i] = gc::readInt(corners[i], gc::vertexCellX);
        cornersY[i] = gc::readInt(corners[i], gc::vertexCellY);
        firstCellX = min(firstCellX, cornersX[i]);
        firstCellY = min(firstCellY, cornersY[i]);
    }
    // The game's corner order sets the cell diagonal (corner 0 to 2) and the triangle winding.
    int tileIndex = TerrainDraw.tileCount;
    Tiles[tileIndex].firstCellX = firstCellX;
    Tiles[tileIndex].firstCellY = firstCellY;
    for (int i = 0; i < cornerCount; i++) {
        int column = cornersX[i] > firstCellX ? 1 : 0;
        int row = cornersY[i] > firstCellY ? 1 : 0;
        Tiles[tileIndex].cornersColumn[i] = column;
        Tiles[tileIndex].cornersRow[i] = row;
        Tiles[tileIndex].uvsBySide[column][row][0] = uvs[i][0];
        Tiles[tileIndex].uvsBySide[column][row][1] = uvs[i][1];

        // The bump texture repeats once per cell (docs/game/drawing.md, "Corner records").
        Tiles[tileIndex].bumpUvsBySide[column][row][0] = bumpCornerUvs[i][0] * gc::tileSideCells;
        Tiles[tileIndex].bumpUvsBySide[column][row][1] = bumpCornerUvs[i][1] * gc::tileSideCells;
    }
    // The tile grid byte of the tile selects its texture by tile name index.
    const uint8_t *grid = gc::readPointer(terrain, gc::terrainTileGrid);
    int gridRow = (firstCellY >> gc::tileLevel) & gridMask;
    int gridColumn = (firstCellX >> gc::tileLevel) & gridMask;
    int index = (gridRow << gridShift) + gridColumn;
    Tiles[tileIndex].textureIndex = grid[index] & gc::tileIndexMask;
    TerrainDraw.tileCount++;
}


// `readFrameInputs` returns the game values that the vertices of the current terrain draw need.
FrameInputs_ readFrameInputs(const void *terrain) {
    const void *gameSettings = gc::readSettings();
    const uint8_t *cloudMap = gc::readPointer(terrain, gc::terrainCloudMap);
    bool isCloudSettingOn = gc::readByte(gameSettings, gc::settingsIsCloudOn) != 0;

    FrameInputs_ Inputs = {
        .heightmap = gc::readPointer(terrain, gc::terrainHeightmap),
        .cloudMap = cloudMap,
        .addedLight = gc::getFieldAddress(terrain, gc::terrainAddedLight),
        .colorTable = gc::readColorTable(),
        .fogTable = gc::getFogTable(),
        .cloudOffset = gc::readInt(terrain, gc::terrainCloudOffset),
        .isCloudOn = isCloudSettingOn && cloudMap != nullptr,
        .cloudlessFraction = gc::readCloudlessLevel(),
        .fogScale = gc::readFogScale(),
        .uScale = gc::readTextureUScale(),
        .vScale = gc::readTextureVScale(),
        .cameraMatrix = {},
    };
    memcpy(Inputs.cameraMatrix, gc::getCameraMatrix(), sizeof Inputs.cameraMatrix);
    return Inputs;
}


// `findVertexColor` returns the opaque color of map cell (`x`, `y`), heightmap entry `cell`.
// Each channel converts the level of the subdivision vertices (0x43b290) through the color table.
uint32_t findVertexColor(const FrameInputs_ &Inputs, const uint8_t *cell, int x, int y) {
    float cloudFraction = scene::findCloudLightFraction(
        Inputs.cloudMap, Inputs.cloudOffset, Inputs.isCloudOn, Inputs.cloudlessFraction, x, y);
    const uint8_t *addedLight = gc::findAddedLight(Inputs.addedLight, x, y);
    const uint8_t *lightmap = &cell[gc::cellRed];
    int channelLevels[colorChannelCount];        // red to blue, the order of `RGB_MAKE`
    for (int i = 0; i < colorChannelCount; i++) {
        float level = min(cloudFraction * lightmap[i] + addedLight[i], scene::maxColorLevel);
        int tableIndex = lrint(level);
        channelLevels[i] = Inputs.colorTable[tableIndex];
    }
    uint32_t color = RGB_TORGBA(RGB_MAKE(channelLevels[0], channelLevels[1], channelLevels[2]));
    return color;
}


// `buildTileVertices` writes the 5 x 5 vertices of `Tile` to `Vertices`, row by row from its
// first cell. The texture coordinates are interpolated bilinearly between the tile corners.
void buildTileVertices(const FrameInputs_ &Inputs,
                       const TileRecord_ &Tile,
                       TerrainVertex_ *Vertices) {

    for (int row = 0; row < tileSideVertices; row++) {
        for (int column = 0; column < tileSideVertices; column++) {
            int cellX = Tile.firstCellX + column;
            int cellY = Tile.firstCellY + row;
            int mapRow = cellY & mapMask;
            int mapColumn = cellX & mapMask;
            int index = (mapRow << mapShift) + mapColumn;
            int cellOffset = index * gc::mapCellBytes;
            const uint8_t *cell = &Inputs.heightmap[cellOffset];

            float columnFraction = column / static_cast<float>(gc::tileSideCells);
            float rowFraction = row / static_cast<float>(gc::tileSideCells);
            float u = 0;
            float v = 0;
            float bumpU = 0;
            float bumpV = 0;
            float columnWeights[2] = {1 - columnFraction, columnFraction};
            float rowWeights[2] = {1 - rowFraction, rowFraction};
            for (int sideColumn = 0; sideColumn < 2; sideColumn++) {
                for (int sideRow = 0; sideRow < 2; sideRow++) {
                    float weight = columnWeights[sideColumn] * rowWeights[sideRow];
                    u += weight * Tile.uvsBySide[sideColumn][sideRow][0];
                    v += weight * Tile.uvsBySide[sideColumn][sideRow][1];
                    bumpU += weight * Tile.bumpUvsBySide[sideColumn][sideRow][0];
                    bumpV += weight * Tile.bumpUvsBySide[sideColumn][sideRow][1];
                }
            }
            int vertexIndex = row * tileSideVertices + column;

            // The height byte is in meters; the game's blend toward coarser heights is left out.
            Vertices[vertexIndex].x = cellX * gc::mapCellM;
            Vertices[vertexIndex].height = cell[gc::cellHeight];
            Vertices[vertexIndex].y = cellY * gc::mapCellM;
            scene::WorldPoint_ Point = {
                .x = Vertices[vertexIndex].x,
                .height = Vertices[vertexIndex].height,
                .y = Vertices[vertexIndex].y,
            };

            // The game's tile draw picks the fog color by the clip-space w coordinate.
            float w = scene::findClipPoint(Inputs.cameraMatrix, Point).w;
            Vertices[vertexIndex].diffuse = findVertexColor(Inputs, cell, cellX, cellY);
            Vertices[vertexIndex].specular =
                scene::findFogColor(Inputs.fogTable, Inputs.fogScale, w);
            Vertices[vertexIndex].u = u * Inputs.uScale;
            Vertices[vertexIndex].v = v * Inputs.vScale;
            Vertices[vertexIndex].bumpU = bumpU;
            Vertices[vertexIndex].bumpV = bumpV;
        }
    }
}


// `buildTileIndices` writes the triangles (0, 1, 2) and (2, 3, 0) of each `Tile` cell, in the
// game's corner order, to `indices`, where the first tile vertex is draw vertex `firstVertex`.
void buildTileIndices(const TileRecord_ &Tile, int firstVertex, WORD *indices) {
    static constexpr int triangleCorners[cellTriangleCorners] = {0, 1, 2, 2, 3, 0};

    int count = 0;
    for (int row = 0; row < gc::tileSideCells; row++) {
        for (int column = 0; column < gc::tileSideCells; column++) {
            for (int i = 0; i < cellTriangleCorners; i++) {
                int cornerIndex = triangleCorners[i];
                int vertexRow = row + Tile.cornersRow[cornerIndex];
                int vertexColumn = column + Tile.cornersColumn[cornerIndex];
                int vertexIndex = vertexRow * tileSideVertices + vertexColumn;
                indices[count] = static_cast<WORD>(firstVertex + vertexIndex);
                count++;
            }
        }
    }
}


// `logDeviceCaps` logs once whether the device transforms vertices in hardware and whether it
// is the TnL HAL device, with the tile count of `Draw` in the first frame that the renderer draws.
void logDeviceCaps(IDirect3DDevice7 *Device, TerrainDraw_ &Draw) {
    if (Draw.isCapsLogged)
        return;

    Draw.isCapsLogged = true;
    D3DDEVICEDESC7 Description = {};
    if (FAILED(Device->GetCaps(&Description))) {
        mod::writeLog("terrain: renderer: device caps unknown");
        return;
    }
    bool isHardware = (Description.dwDevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0;
    bool isTnlDevice = Description.deviceGUID == IID_IDirect3DTnLHalDevice;
    mod::writeLog("terrain: renderer: %s transform, %s device, %d tiles in the first frame",
                  isHardware ? "hardware" : "software", isTnlDevice ? "TnL HAL" : "other",
                  Draw.tileCount);
}


// `sortTilesByTexture` fills the tile order of `Draw` with the indices of `Records`, grouped by
// texture index with a counting sort. Group `i` starts at `starts[i]` and holds `counts[i]` tiles.
void sortTilesByTexture(TerrainDraw_ &Draw,
                        span<const TileRecord_, maxTiles> Records,
                        span<int, gc::maxTileIndexes> starts,
                        span<int, gc::maxTileIndexes> counts) {

    ranges::fill(counts, 0);
    for (int i = 0; i < Draw.tileCount; i++) {
        counts[Records[i].textureIndex]++;
    }
    // The groups follow each other in texture order, and the tiles of each are in walk order.
    exclusive_scan(counts.begin(), counts.end(), starts.begin(), 0);
    int nextPositions[gc::maxTileIndexes];
    ranges::copy(starts, nextPositions);
    for (int i = 0; i < Draw.tileCount; i++) {
        int textureIndex = Records[i].textureIndex;
        int position = nextPositions[textureIndex];
        Draw.tileOrder[position] = i;
        nextPositions[textureIndex]++;
    }
}


// `drawTileGroup` draws the tiles of one texture, indexed into `Records` by `groupTiles`, with
// one draw per `maxDrawTiles` tiles from `Vertices` in user memory, which Direct3D copies.
void drawTileGroup(IDirect3DDevice7 *Device,
                   const FrameInputs_ &Inputs,
                   span<const int> groupTiles,
                   TerrainDraw_ &Draw,
                   span<const TileRecord_, maxTiles> Records,
                   span<TerrainVertex_, maxDrawTiles * tileVertexCount> Vertices) {

    int groupTileCount = ssize(groupTiles);
    for (int first = 0; first < groupTileCount; first += maxDrawTiles) {
        int drawTileCount = min(groupTileCount - first, maxDrawTiles);
        for (int i = 0; i < drawTileCount; i++) {
            int groupIndex = first + i;
            int tileIndex = groupTiles[groupIndex];
            int firstVertex = i * tileVertexCount;
            int firstIndex = i * tileIndexCount;

            buildTileVertices(Inputs, Records[tileIndex], &Vertices[firstVertex]);
            buildTileIndices(Records[tileIndex], firstVertex, &Draw.indices[firstIndex]);
        }
        double start = timer::readClockSec();
        int vertexCount = drawTileCount * tileVertexCount;
        int indexCount = drawTileCount * tileIndexCount;
        HRESULT result = Device->DrawIndexedPrimitive(
            D3DPT_TRIANGLELIST, terrainVertexFormat, Vertices.data(),
            static_cast<DWORD>(vertexCount), Draw.indices, static_cast<DWORD>(indexCount), 0);
        prof::add(prof::TimedSection::RENDERER_DRAW_CALLS, start);

        // Only the first failure is logged, so that a failing draw does not add a line each frame.
        if (FAILED(result) && !Draw.isDrawErrorLogged) {
            mod::writeLog("terrain: renderer: draw failed (0x%08lx)",
                          static_cast<unsigned long>(result));
            Draw.isDrawErrorLogged = true;
        }
    }
}


// `drawCollectedTiles` draws the walk's tiles in `Records` per texture, and restores the states
// it changed. Renderer slot 29 set the others before the walk (TODO: confirm models leave them).
void drawCollectedTiles(const void *terrain,
                        IDirect3DDevice7 *Device,
                        TerrainDraw_ &Draw,
                        span<const TileRecord_, maxTiles> Records,
                        span<TerrainVertex_, maxDrawTiles * tileVertexCount> Vertices) {

    void *const *textures = gc::readPointer(terrain, gc::terrainTileTextures);
    int textureCount = gc::readInt(terrain, gc::terrainTileCount);
    logDeviceCaps(Device, Draw);
    FrameInputs_ Inputs = readFrameInputs(terrain);

    // `scene::setTransformStates` reads only the matrix, screen projection, and depth scale.
    scene::View_ View = {
        .worldToClip = Inputs.cameraMatrix,
        .depthScale = static_cast<float>(gc::readDepthScale()),
    };
    scene::readScreenProjection(View);
    scene::SavedTransformStates_ SavedStates;
    scene::setTransformStates(Device, View, SavedStates);

    // A tile byte past the `terrainTileCount` textures of the terrain selects no texture.
    int starts[gc::maxTileIndexes];
    int counts[gc::maxTileIndexes];
    sortTilesByTexture(Draw, Records, starts, counts);
    int usedCount = min(textureCount, gc::maxTileIndexes);
    for (int i = 0; i < usedCount; i++) {
        void *texture = textures ? textures[i] : nullptr;
        if (counts[i] == 0 || !texture)
            continue;
        gc::bindTexture(texture);
        span groupTiles(&Draw.tileOrder[starts[i]], counts[i]);
        drawTileGroup(Device, Inputs, groupTiles, Draw, Records, Vertices);
    }
    scene::restoreTransformStates(Device, SavedStates);
}


// `hookWalk` runs the game's walk. Around the outermost call of a frame, while the renderer is
// usable, it makes the tile draw hook collect the visible tiles, and then draws them.
void __thiscall hookWalk(void *terrain,
                         void *corner0,
                         void *corner1,
                         void *corner2,
                         void *corner3,
                         int level,
                         float size,
                         void *modelNode) {

    // Only the outermost call finds a device, so that the nested calls only collect.
    bool isRoot = TerrainDraw.walkDepth == 0;
    IDirect3DDevice7 *Device = nullptr;
    if (isRoot) {
        TerrainDraw.tileCount = 0;
        Device = findUsableDevice(terrain, *RendererConfig);
        TerrainDraw.isCollecting = Device != nullptr;
    }
    TerrainDraw.walkDepth++;
    Orig.walk(terrain, corner0, corner1, corner2, corner3, level, size, modelNode);
    TerrainDraw.walkDepth--;
    if (!Device)
        return;

    TerrainDraw.isCollecting = false;
    double start = timer::readClockSec();
    drawCollectedTiles(terrain, Device, TerrainDraw, Tiles, TileVertices);
    prof::add(prof::TimedSection::TERRAIN_RENDERER, start);
}

}        // --------------------- END namespace ---------------------


// `terrain::installRenderer` hooks the tile draw and walk even with `terrain_renderer` off, so
// that an options change needs no restart. The walk is not hooked when the tile draw hook fails.
void terrain::installRenderer(api::InstallHookFunction installGameHook,
                              const settings::ModConfig_ &Config) {

    RendererConfig = &Config;
    Orig.tileDraw = mod::installTypedHook<&hookTileDraw>(installGameHook, gc::tileDrawAddress,
                                                         gc::tileDrawStolenBytes);
    if (!Orig.tileDraw) {
        mod::writeLog("terrain: hook of the terrain tile draw failed: the game draws the terrain");
        return;
    }
    Orig.walk = mod::installTypedHook<&hookWalk>(installGameHook, gc::terrainWalkAddress,
                                                 gc::terrainWalkStolenBytes);
    if (!Orig.walk)
        mod::writeLog("terrain: hook of the terrain walk failed: the game draws the terrain");
}
