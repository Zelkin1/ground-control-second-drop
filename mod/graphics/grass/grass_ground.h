#pragma once

// The ground sampling for the grass draw: it reads the game's terrain tables, averages the
// colors of the tile textures, and finds the color, grass density, light, height, and slope of
// the ground at a map position, and whether buildings or cliffs block it. The table formats are
// in docs/game/drawing.md, "Terrain".
// Map positions (`x`, `y`) are in meters, with `x` growing toward the east map edge and `y`
// toward the north edge.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <tuple>

namespace grass {

constexpr int colorChannels = 3;        // red, green, blue

// Mean color and road fraction of a block of a tile texture, 1/32 of its width and height.
struct GroundSample_ {
    float red;        // average block color, 0 to 1
    float green;
    float blue;
    float roadFraction;        // road part of the block, 0 to 1; 0 outside road tiles
};

// Terrain tables, cloud and bump settings, and playfield square of the loaded map.
struct GroundTables_ {
    const void *terrain;              // terrain object (settings `+0x850`)
    const uint8_t *tileGrid;          // 128x128 bytes, row by row: tile index and texture turn
    const uint8_t *heightmap;         // 512x512 cells of 4 bytes: height, then lightmap RGB
    const uint8_t *cloudMap;          // 128x128 cloud levels, row by row (terrain `+0xc`)
    int cloudOffset;                  // cloud shift along the x axis, in 1/256 cells
    bool isCloudOn;                   // clouds option on (settings `+0x7e4`) and a cloud map set
    float cloudlessFraction;          // cloud level while the clouds are off (0x6116ec), 0 to 1
    const uint8_t *addedLight;        // 128x128 entries of 4 bytes (RGB, unused), column by column
    int tileCount;                    // number of tile names, and of tile textures
    // copy of the path search grid, taken at the first scene draw after the map load (mod-owned)
    const uint8_t *terrainGrid;
    float playfieldMinX;        // playfield corner with the lowest x and y coordinates
    float playfieldMinY;
    float playfieldSideM;        // playfield side in meters; 0 without a client session
    // color table of the terrain draw (settings `+0x5c0`)
    const uint8_t *worldColorTable;
    bool isBumpOn;        // bump mapping on (settings `+0x7dd`) with a bump texture
    // From the most recent tile sampling:
    float bumpLevel;        // mean level of the map's bump texture, 0 to 1; 1 when unreadable
    int version;            // number of samplings and grid copies, which clear the ground cache
};

// `grass::readGroundTables` returns the tables, after averaging the tile textures of a new map, or
// nothing without a map, terrain table, or tile. Call it while no build job reads the samples.
[[nodiscard]] std::optional<GroundTables_> readGroundTables();

// `grass::noteGroundMapLoaded` makes the next ground sampling and grid copy run again, even for
// a terrain object at the old address. The bump texture is `<map>BUMPMAP.TGA` beside `mapPath`.
void noteGroundMapLoaded(const char *mapPath);

// `grass::prepareTerrainGridCopy` copies the live terrain grid once per map load, before any
// dropship call blocks it. Call it each scene draw while no build job runs, also with grass off.
void prepareTerrainGridCopy();

// `grass::findGroundSample` returns the block of the tile texture under the position, with the
// texture turned as drawn, or `nullptr` outside the tile grid or on an unreadable tile texture.
const GroundSample_ *findGroundSample(const GroundTables_ &Ground, float x, float y);

// `grass::findLitGrassDensity` returns the grass density (0 to 1) of `Sample` tinted by `light`
// (RGB, no added light or clouds; black gives 0), lowered by the road fraction to 0 on full road.
float findLitGrassDensity(const GroundSample_ &Sample,
                          std::span<const float, colorChannels> light);

// `grass::interpolateGroundLight` returns the ground light (0 to 1 per channel) from the 4 nearest
// cells: lightmap, times clouds with `isCloudUsed`, plus added light times `addedLightFraction`.
std::array<float, colorChannels> interpolateGroundLight(const GroundTables_ &Ground,
                                                        float x,
                                                        float y,
                                                        float addedLightFraction,
                                                        bool isCloudUsed);

// `grass::findGroundHeight` returns the ground height in meters and its steepest rise per meter,
// from the two triangles of each map cell, like the game's ground height function (0x4e5e60).
std::tuple<float, float> findGroundHeight(const GroundTables_ &Ground, float x, float y);

// `grass::isBlockedGround` returns true where the copy of the terrain grid blocks every ground
// unit, but false outside the playfield and on its outermost cells. (`x`, `y`) lies on the map.
bool isBlockedGround(const GroundTables_ &Ground, float x, float y);

}
