// Grass ground: this file finds the ground data that the grass build (grass_build.cpp) reads at
// each tuft. After a map load, `grass::prepareGroundSamples` averages each tile texture over a
// grid of blocks, and `grass::findLitGrassDensity` turns a block color, tinted by the light at
// the tuft, into a grass density. Grass grows only where the ground looks grassy: sand, snow, ice,
// gray rock and roads stay bare. The other functions find the ground height, the slope and the
// light at a map position, and whether the terrain grid of the path search blocks it. The light
// follows the terrain draw: the lightmap, darkened by the scrolling cloud shadows, plus the
// added light.
//
// The gc.exe addresses and the object offsets are in the gc_*.h headers (mod/game/), and the
// hexadecimal numbers in the comments below name the game code and data that each step matches.
// The formats are in docs/game/drawing.md, section "Terrain".

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>

#include "mod.h"
#include "fast_math.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_path_search.h"
#include "gc_sessions.h"
#include "grass_ground.h"
#include "scene_view.h"
#include "fog_of_war.h"

using namespace std;

namespace {

constexpr int tileSideSamples = 32;        // blocks along each side of a tile texture
// Path buffer bytes; tile names have at most 254 characters.
constexpr int pathBufferSize = 300;
// Road tiles `<set>_Roa<n>`: 1 full road, 2 plain ground (docs/game/drawing.md, "Terrain").
constexpr string_view roadMaterial = "roa";        // compared in any letter case
constexpr char roadTextureNumber = '1';
constexpr char plainTextureNumber = '2';
// Color position where the road fraction starts rising; measured block positions in NOTES.md.
constexpr float roadStartPosition = 0.3f;
constexpr float roadEndPosition = 0.7f;        // color position of full road fraction
// Lowest squared distance, plain to road color.
constexpr float minRoadContrastSquared = 1e-6f;
// One grid cell left out along each playfield side, where all edge cells block (NOTES.md).
constexpr float playfieldEdgeMarginM = gc::cellSideM;
// Color limits of `findGrassDensity`; each pair bounds a transition between no and full grass.
constexpr float graySaturation = 0.12f;
constexpr float grassSaturation = 0.3f;
constexpr float darkValue = 0.1f;
constexpr float litValue = 0.25f;
constexpr float brightValue = 0.8f;
constexpr float whiteValue = 0.92f;
constexpr float sandHueDegrees = 34.0f;         // sand textures: mean hue about 30 degrees
constexpr float grassHueDegrees = 44.0f;        // grassy textures: mean hue 45 to 60 degrees
// Hue span between a primary and a secondary color.
constexpr float hueSectorDegrees = 60.0f;

// Block grid of one tile texture, row by row, row 0 at the image top.
using TileSampleArray = grass::GroundSample_[squared(tileSideSamples)];
using TileSampleGrid = span<grass::GroundSample_, squared(tileSideSamples)>;
// Mean color of a texture: red, green, and blue levels from 0 to 1.
using TextureColor = array<float, grass::colorChannels>;

// Ground data of the loaded map, stored from one grass draw to the next.
struct MapGround_ {
    int version = 0;        // number of tile samplings and grid copies
    // Tile sampling, redone after each map load:
    bool areTilesSampled[gc::maxTileIndexes] =
        {};                                    // set for tile indexes with a read texture
    uintptr_t terrainAddress = 0;              // terrain object that the samples belong to
    bool isSamplingPending = true;             // set at a map load until the next sampling
    char bumpPath[pathBufferSize] = {};        // map bump texture; empty before a map load
    float bumpLevel = 1;                       // mean bump texture level, 0 to 1
    // Terrain grid copy, taken at the first scene draw after a map load:
    bool isGridPending = true;        // set at a map load until the next copy
    uint8_t terrainGrid[gc::gridBytes] = {};
};

constinit MapGround_ MapGround;

// Tile texture samples: one block grid per tile index.
constinit TileSampleArray TilesSamples[gc::maxTileIndexes] = {};


// `findHueDegrees` returns the HSV hue of a color, from -60 to 300 degrees, given its
// brightest and darkest channels. The hue of a gray color is 0.
float findHueDegrees(float red, float green, float blue, float brightest, float darkest) {
    float range = brightest - darkest;
    if (range <= 0)
        return 0;

    float hue;
    if (brightest == red)
        hue = hueSectorDegrees * (green - blue) / range;
    else if (brightest == green)
        hue = hueSectorDegrees * (2 + (blue - red) / range);
    else
        hue = hueSectorDegrees * (4 + (red - green) / range);
    return hue;
}


// `findGrassDensity` returns the grass density, from 0 to 1, of ground of the given color, full
// only on colored, lit, yellow to green ground.
float findGrassDensity(float red, float green, float blue) {
    float brightest = fmax(red, fmax(green, blue));
    float darkest = fmin(red, fmin(green, blue));

    // Snow and ice textures are blue-white; grass on them would look wrong.
    bool isBlue = blue > red && blue >= green;
    if (brightest <= 0 || isBlue)
        return 0;

    // No grass grows on gray rock and dark ground.
    float saturation = (brightest - darkest) / brightest;
    float saturationFraction = smoothStep(graySaturation, grassSaturation, saturation);
    float litFraction = smoothStep(darkValue, litValue, brightest);

    // Sand textures are orange and bright, while the grassy textures are yellow to green and
    // darker. Without the hue and brightness limits, grass would grow on sand.
    float hue = findHueDegrees(red, green, blue, brightest, darkest);
    float hueFraction = smoothStep(sandHueDegrees, grassHueDegrees, hue);
    float nonWhiteFraction = 1 - smoothStep(brightValue, whiteValue, brightest);
    float density = saturationFraction * litFraction * hueFraction * nonWhiteFraction;
    return density;
}


// `sampleTileBlock` returns the mean color, with road fraction 0, of block (`blockX`, `blockY`)
// of a tile texture, `tileSideSamples` per side, counted from its top left corner.
grass::GroundSample_ sampleTileBlock(const gc::GameImage_ &Image,
                                     int pixelBytes,
                                     int blockX,
                                     int blockY) {

    int firstX = blockX * Image.width / tileSideSamples;
    int firstY = blockY * Image.height / tileSideSamples;
    int endX = (blockX + 1) * Image.width / tileSideSamples;
    int endY = (blockY + 1) * Image.height / tileSideSamples;

    // In an image smaller than `tileSideSamples` pixels along a side, some blocks would hold
    // no pixel; they take one pixel instead, which still lies inside the image.
    if (endX <= firstX)
        endX = firstX + 1;
    if (endY <= firstY)
        endY = firstY + 1;

    // Pixels are stored row by row, `pixelBytes` bytes each.
    float redSum = 0;
    float greenSum = 0;
    float blueSum = 0;
    int count = 0;
    for (int pixelY = firstY; pixelY < endY; pixelY++) {
        for (int pixelX = firstX; pixelX < endX; pixelX++) {
            int pixelIndex = pixelY * Image.width + pixelX;
            int byteIndex = pixelIndex * pixelBytes;
            const uint8_t *pixel = &Image.pixels[byteIndex];
            redSum += pixel[0];
            greenSum += pixel[1];
            blueSum += pixel[2];
            count++;
        }
    }
    // The scale turns the color sums into mean colors from 0 to 1. Each block holds a pixel.
    float scale = 1.0f / (scene::maxColorLevel * count);
    grass::GroundSample_ Sample = {
        .red = redSum * scale,
        .green = greenSum * scale,
        .blue = blueSum * scale,
        .roadFraction = 0,
    };
    return Sample;
}


// `freeImage` frees the pixels of an image from `loadUsableImage`, then hands the object to the
// game's `operator delete`; the mod's `delete` would use the heap of another C runtime.
void freeImage(gc::GameImage_ *Image) {
    gc::freeImagePixels(Image);
    gc::freeMemory(Image);
}


// `loadUsableImage` loads the TGA image at `path` with the game's image loaders and returns it
// with its bytes per pixel, or `nullptr` with the path logged when it is missing or has no pixels.
[[nodiscard]] tuple<gc::GameImage_ *, int> loadUsableImage(const char *path) {
    // Tile textures are 24-bit, alpha ones 32-bit. TODO: confirm the 24-bit loader rejects 32-bit.
    int pixelBytes = gc::rgbPixelBytes;
    gc::GameImage_ *Image = gc::loadRgbImage(path);
    if (!Image) {
        pixelBytes = gc::rgbaPixelBytes;
        Image = gc::loadRgbaImage(path);
    }
    bool isLoaded = (Image != nullptr) && (Image->pixels != nullptr);
    bool isUsable = isLoaded && Image->width > 0 && Image->height > 0;
    if (isUsable)
        return tuple{Image, pixelBytes};

    mod::writeLog("grass: cannot read %s", path);
    if (Image)
        freeImage(Image);
    return tuple{nullptr, 0};
}


// `sampleTexture` fills `Samples` with the block grid of the texture
// `textures/<name>.tga`. It returns false when the texture cannot be read.
[[nodiscard]] bool sampleTexture(const char *name, TileSampleGrid Samples) {
    char path[pathBufferSize];
    snprintf(path, sizeof path, "textures/%s.tga", name);
    auto [Image, pixelBytes] = loadUsableImage(path);
    if (!Image)
        return false;

    for (int y = 0; y < tileSideSamples; y++) {
        for (int x = 0; x < tileSideSamples; x++) {
            int sampleIndex = y * tileSideSamples + x;
            Samples[sampleIndex] = sampleTileBlock(*Image, pixelBytes, x, y);
        }
    }
    freeImage(Image);
    return true;
}


// `findSetTextureColor` returns the mean color of the tile set texture `tileName` with
// `textureNumber` as its last character, such as `<set>_Roa1`, or nothing when unreadable.
[[nodiscard]] optional<TextureColor> findSetTextureColor(const char *tileName,
                                                         char textureNumber) {

    // Block grid of the road or plain ground texture, stored off the stack.
    static grass::GroundSample_ Samples[squared(tileSideSamples)];

    // `markRoadBlocks` passes only road tile names, which end in a digit from 1 to 5.
    char textureName[pathBufferSize];
    snprintf(textureName, sizeof textureName, "%s", tileName);
    int length = static_cast<int>(strlen(textureName));
    textureName[length - 1] = textureNumber;
    if (!sampleTexture(textureName, Samples))
        return nullopt;

    // The texture color is the mean of its block colors.
    TextureColor color = {};
    for (const grass::GroundSample_ &Sample : Samples) {
        color[0] += Sample.red;
        color[1] += Sample.green;
        color[2] += Sample.blue;
    }
    for (float &level : color) {
        level /= squared(tileSideSamples);
    }
    return color;
}


// `markRoadBlocks` sets the road fraction of each block of road tile `name` in `Samples`, from the
// block color's place between the set's plain ground color and its road color.
void markRoadBlocks(const char *name, TileSampleGrid Samples) {
    // In a road tile name, the material after the first underscore starts with `Roa`.
    const char *material = strchr(name, '_');
    bool isRoadTile = (material != nullptr) &&
                      (_strnicmp(&material[1], roadMaterial.data(), roadMaterial.size()) == 0);
    if (!isRoadTile)
        return;

    optional<TextureColor> roadColor = findSetTextureColor(name, roadTextureNumber);
    if (!roadColor)
        return;
    optional<TextureColor> plainColor = findSetTextureColor(name, plainTextureNumber);
    if (!plainColor)
        return;

    // With almost equal colors, the block positions below would divide by almost 0.
    float axis[grass::colorChannels];
    float axisLength2 = 0;
    for (int channel = 0; channel < grass::colorChannels; channel++) {
        axis[channel] = (*roadColor)[channel] - (*plainColor)[channel];
        axisLength2 += squared(axis[channel]);
    }
    if (axisLength2 < minRoadContrastSquared)
        return;

    // The color position of a block is 0 at the plain ground color and 1 at the road color.
    for (grass::GroundSample_ &Sample : Samples) {
        float color[grass::colorChannels] = {Sample.red, Sample.green, Sample.blue};
        float projection = 0;
        for (int channel = 0; channel < grass::colorChannels; channel++) {
            projection += (color[channel] - (*plainColor)[channel]) * axis[channel];
        }
        float position = projection / axisLength2;
        Sample.roadFraction = smoothStep(roadStartPosition, roadEndPosition, position);
    }
}


// `findBumpTextureLevel` returns the mean level of the map bump texture `path`, from 0 to 1, or
// 1 when unreadable, so that the grass tint (grass_tuft.cpp) matches the bump-mapped terrain draw.
float findBumpTextureLevel(const char *path) {
    if (path[0] == 0)
        return 1;
    auto [Image, pixelBytes] = loadUsableImage(path);
    if (!Image)
        return 1;

    // The mean covers the red, green and blue levels of every pixel, without alpha.
    double sum = 0;
    int count = Image->width * Image->height;
    for (int i = 0; i < count; i++) {
        int byteIndex = i * pixelBytes;
        const uint8_t *pixel = &Image->pixels[byteIndex];
        sum += pixel[0] + pixel[1] + pixel[2];
    }
    freeImage(Image);
    float level = static_cast<float>(sum / (grass::colorChannels * scene::maxColorLevel * count));
    mod::writeLog("grass: bump texture level %.3f (%s)", level, path);
    return level;
}


// `getMapCell` returns the heightmap cell (`cellX`, `cellY`), with each coordinate clamped
// to the map. Cells are stored row by row, with row 0 at the south map edge.
const uint8_t *getMapCell(const grass::GroundTables_ &Ground, int cellX, int cellY) {
    int x = clamp(cellX, 0, gc::mapSideCells - 1);
    int y = clamp(cellY, 0, gc::mapSideCells - 1);
    int byteIndex = (y * gc::mapSideCells + x) * gc::mapCellBytes;
    return &Ground.heightmap[byteIndex];
}


// `addCellLight` adds to `light` the red, green, and blue light (0 to 1) of map cell (`x`, `y`)
// times `weight`, with the added light `addedLightFraction` times, and clouds if `isCloudUsed`.
void addCellLight(const grass::GroundTables_ &Ground,
                  int x,
                  int y,
                  float weight,
                  float addedLightFraction,
                  bool isCloudUsed,
                  span<float, grass::colorChannels> light) {

    const uint8_t *cell = getMapCell(Ground, x, y);
    float cloudFraction = 1;
    if (isCloudUsed) {
        cloudFraction = scene::findCloudLightFraction(
            Ground.cloudMap, Ground.cloudOffset, Ground.isCloudOn, Ground.cloudlessFraction, x, y);
    }
    const uint8_t *addedLight = gc::findAddedLight(Ground.addedLight, x, y);

    // The levels match the subdivision vertices (0x43b290), with their cap at 255.
    for (int channel = 0; channel < grass::colorChannels; channel++) {
        int lightmapIndex = gc::cellRed + channel;
        float addedLevel = addedLightFraction * addedLight[channel];
        float level = cloudFraction * cell[lightmapIndex] + addedLevel;
        light[channel] += weight * fmin(level, scene::maxColorLevel) / scene::maxColorLevel;
    }
}


// `readPlayfield` returns the lowest x, lowest y, and side of the playfield square of the client
// session, in meters, or zeros without a session, so that no ground counts as blocked.
tuple<float, float, float> readPlayfield() {
    const void *session = gc::findClientSession();
    if (!session)
        return tuple{0.0f, 0.0f, 0.0f};

    // The environment object of the session holds the .ENV values of the mission.
    const void *environment = gc::getFieldAddress(session, gc::clientSessionEnvironment);
    float minX = gc::readFloat(environment, gc::environmentPlayfieldX);
    float minY = gc::readFloat(environment, gc::environmentPlayfieldY);
    float side = gc::readFloat(environment, gc::environmentPlayfieldWidth);
    return tuple{minX, minY, side};
}


// `prepareGroundSamples` samples the tile textures named by the tile name array (`[0x82f4a8]`)
// into `Samples` for a new map, then its bump texture, and returns the bump level and version.
tuple<float, int> prepareGroundSamples(const grass::GroundTables_ &Ground,
                                       MapGround_ &MapGround,
                                       span<TileSampleArray, gc::maxTileIndexes> Samples) {

    // The pending flag also catches a new terrain object at the address of the previous one.
    auto terrainAddress = reinterpret_cast<uintptr_t>(Ground.terrain);
    bool isNewMap = MapGround.isSamplingPending || terrainAddress != MapGround.terrainAddress;
    if (!isNewMap)
        return tuple{MapGround.bumpLevel, MapGround.version};

    memset(MapGround.areTilesSampled, 0, sizeof MapGround.areTilesSampled);
    const gc::GameString_ *Names = gc::readTileNames();
    int tileCount = min(Ground.tileCount, gc::maxTileIndexes);
    int sampledCount = 0;
    for (int i = 0; Names && i < tileCount; i++) {
        const char *name = Names[i].text;
        MapGround.areTilesSampled[i] = (name != nullptr) && sampleTexture(name, Samples[i]);
        if (MapGround.areTilesSampled[i]) {
            markRoadBlocks(name, Samples[i]);
            sampledCount++;
        }
    }
    mod::writeLog("grass: sampled %d of %d ground textures; playfield from (%.0f, %.0f), "
                  "side %.0f m",
                  sampledCount, Ground.tileCount, Ground.playfieldMinX, Ground.playfieldMinY,
                  Ground.playfieldSideM);
    MapGround.bumpLevel = findBumpTextureLevel(MapGround.bumpPath);
    MapGround.terrainAddress = terrainAddress;
    MapGround.isSamplingPending = false;
    MapGround.version++;
    return tuple{MapGround.bumpLevel, MapGround.version};
}

}        // --------------------- END namespace ---------------------


// `grass::interpolateGroundLight` blends the light of the 4 nearest cells bilinearly; each cell
// is a vertex at a multiple of `mapCellM`.
array<float, grass::colorChannels> grass::interpolateGroundLight(
    const grass::GroundTables_ &Ground,
    float x,
    float y,
    float addedLightFraction,
    bool isCloudUsed) {

    float cellXPosition = x / gc::mapCellM;
    float cellYPosition = y / gc::mapCellM;
    int cellX = static_cast<int>(floor(cellXPosition));
    int cellY = static_cast<int>(floor(cellYPosition));
    float xWeight = cellXPosition - cellX;
    float yWeight = cellYPosition - cellY;

    // Each cell weight grows as the position nears that cell.
    array<float, grass::colorChannels> light = {};
    float xWeights[2] = {1 - xWeight, xWeight};
    float yWeights[2] = {1 - yWeight, yWeight};
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2; j++) {
            float weight = xWeights[j] * yWeights[i];
            addCellLight(Ground, cellX + j, cellY + i, weight, addedLightFraction, isCloudUsed,
                         light);
        }
    }
    return light;
}


// `grass::findLitGrassDensity` returns the `findGrassDensity` of `Sample` tinted by `light` over
// its brightest channel, lowered by the road fraction down to 0 on full road.
float grass::findLitGrassDensity(const grass::GroundSample_ &Sample,
                                 span<const float, grass::colorChannels> light) {

    // Only the light color counts, not its brightness. TODO: confirm why.
    float brightestLight = fmax(light[0], fmax(light[1], light[2]));
    if (brightestLight <= 0)
        return 0;

    // The drawn ground is tinted too: the green light of W_MISSION8 makes its tan tiles grassy.
    float red = Sample.red * light[0] / brightestLight;
    float green = Sample.green * light[1] / brightestLight;
    float blue = Sample.blue * light[2] / brightestLight;
    float density = findGrassDensity(red, green, blue) * (1 - Sample.roadFraction);
    return density;
}


// `grass::noteGroundMapLoaded` marks the samples, bump level, and grid copy as out of date, and
// stores the bump texture path: `mapPath` without its extension, plus `gc::bumpTextureSuffix`.
void grass::noteGroundMapLoaded(const char *mapPath) {
    MapGround.isSamplingPending = true;
    MapGround.isGridPending = true;

    snprintf(MapGround.bumpPath, sizeof MapGround.bumpPath, "%s", mapPath);
    char *extension = strrchr(MapGround.bumpPath, '.');
    if (extension)
        *extension = '\0';
    int length = static_cast<int>(strlen(MapGround.bumpPath));
    snprintf(&MapGround.bumpPath[length], sizeof MapGround.bumpPath - length, "%s",
             gc::bumpTextureSuffix);
}


// `grass::prepareTerrainGridCopy` copies the live terrain grid to `MapGround.terrainGrid` while
// `MapGround.isGridPending`, so that the grass ignores the ground that dropship calls block later.
void grass::prepareTerrainGridCopy() {
    if (!MapGround.isGridPending)
        return;
    memcpy(MapGround.terrainGrid, gc::getTerrainGrid(), sizeof MapGround.terrainGrid);
    MapGround.isGridPending = false;
    MapGround.version++;
}


// `grass::findGroundSample` returns the tile texture block under the map position (`x`, `y`), in
// meters. It returns `nullptr` outside the map and on tiles with an unsampled texture.
const grass::GroundSample_ *grass::findGroundSample(const grass::GroundTables_ &Ground,
                                                    float x,
                                                    float y) {

    float tileXPosition = x / gc::tileM;
    float tileYPosition = y / gc::tileM;
    int tileX = static_cast<int>(floor(tileXPosition));
    int tileY = static_cast<int>(floor(tileYPosition));
    bool isXInside = tileX >= 0 && tileX < gc::tileGridSideTiles;
    if (!isXInside || tileY < 0 || tileY >= gc::tileGridSideTiles)
        return nullptr;

    // The tile grid holds one byte per tile, row by row, like the map cells.
    int tileGridIndex = tileY * gc::tileGridSideTiles + tileX;
    uint8_t tileByte = Ground.tileGrid[tileGridIndex];
    int tileIndex = tileByte & gc::tileIndexMask;
    bool isKnownTile = tileIndex < Ground.tileCount;
    if (!isKnownTile || !MapGround.areTilesSampled[tileIndex])
        return nullptr;

    // The fractions run from 0 to 1 toward larger x and y, and `v` = 0 is the top image row.
    float xFraction = tileXPosition - tileX;
    float yFraction = tileYPosition - tileY;
    float u;
    float v;

    // Each turn case matches the texture coordinates of the tile corners in the terrain draw
    // (0x43c3ad), from its table (0x6ad5f0), because the drawn texture turns with the tile.
    switch (tileByte >> gc::tileTurnShift) {
    case 0:
        u = xFraction;
        v = 1 - yFraction;
        break;
    case 1:
        u = 1 - yFraction;
        v = 1 - xFraction;
        break;
    case 2:
        u = 1 - xFraction;
        v = yFraction;
        break;
    default:
        u = yFraction;
        v = xFraction;
        break;
    }
    int sampleX = clamp(static_cast<int>(u * tileSideSamples), 0, tileSideSamples - 1);
    int sampleY = clamp(static_cast<int>(v * tileSideSamples), 0, tileSideSamples - 1);
    int sampleIndex = sampleY * tileSideSamples + sampleX;
    return &TilesSamples[tileIndex][sampleIndex];
}


// `grass::findGroundHeight` returns the ground height at (`x`, `y`) and its steepest rise per
// meter, like the game's ground height function (0x4e5e60), which costs far more per tuft.
tuple<float, float> grass::findGroundHeight(const grass::GroundTables_ &Ground, float x, float y) {
    float cellXPosition = x / gc::mapCellM;
    float cellYPosition = y / gc::mapCellM;
    int cellX = static_cast<int>(floor(cellXPosition));
    int cellY = static_cast<int>(floor(cellYPosition));
    float xFraction = cellXPosition - cellX;
    float yFraction = cellYPosition - cellY;

    // Like the game's ground height, each cell splits into two triangles along its diagonal from
    // (x0, y0) to (x1, y1), and the height is the plane of the triangle under the position:
    //
    //   (x0, y1) +-------+ (x1, y1)
    //            |     / |
    //            |   /   |   lower triangle: y fraction <= x fraction
    //            | /     |
    //   (x0, y0) +-------+ (x1, y0)
    //
    float cornerHeight = getMapCell(Ground, cellX, cellY)[gc::cellHeight];
    float farCornerHeight = getMapCell(Ground, cellX + 1, cellY + 1)[gc::cellHeight];
    float xRise;
    float yRise;
    if (yFraction <= xFraction) {
        float eastHeight = getMapCell(Ground, cellX + 1, cellY)[gc::cellHeight];
        xRise = eastHeight - cornerHeight;
        yRise = farCornerHeight - eastHeight;
    } else {
        float northHeight = getMapCell(Ground, cellX, cellY + 1)[gc::cellHeight];
        xRise = farCornerHeight - northHeight;
        yRise = northHeight - cornerHeight;
    }
    float slope = sqrt(squared(xRise) + squared(yRise)) / gc::mapCellM;
    float height = cornerHeight + xRise * xFraction + yRise * yFraction;
    return tuple{height, slope};
}


// `grass::readGroundTables` reads the tables from the settings, terrain, and client session, with
// the terrain grid copy, and returns nothing without terrain, tile grid, heightmap, or tiles.
optional<grass::GroundTables_> grass::readGroundTables() {
    const void *settings = gc::readSettings();
    if (!settings)
        return nullopt;
    const void *terrain = gc::readPointer(settings, gc::settingsTerrain);
    if (!terrain)
        return nullopt;

    grass::GroundTables_ Ground = {};
    Ground.terrain = terrain;
    Ground.tileCount = gc::readInt(terrain, gc::terrainTileCount);
    Ground.tileGrid = gc::readPointer(terrain, gc::terrainTileGrid);

    // During the terrain draw, the heightmap pointer (`+0x10`) points to the fog of war copy.
    Ground.heightmap = fog::readGameHeightmap(terrain);
    Ground.cloudMap = gc::readPointer(terrain, gc::terrainCloudMap);
    Ground.cloudOffset = gc::readInt(terrain, gc::terrainCloudOffset);

    // Without a cloud map, the cloud light would read through a null pointer.
    Ground.isCloudOn =
        (Ground.cloudMap != nullptr) && (gc::readByte(settings, gc::settingsIsCloudOn) != 0);
    Ground.cloudlessFraction = gc::readCloudlessLevel();
    Ground.addedLight = gc::getFieldAddress(terrain, gc::terrainAddedLight);
    Ground.terrainGrid = MapGround.terrainGrid;
    Ground.worldColorTable = gc::getFieldAddress(settings, gc::settingsWorldColorTable);
    Ground.isBumpOn = (gc::readByte(settings, gc::settingsIsBumpOn) != 0) &&
                      (gc::readPointer(terrain, gc::terrainBumpTexture) != nullptr);
    tie(Ground.playfieldMinX, Ground.playfieldMinY, Ground.playfieldSideM) = readPlayfield();
    bool isUsable = (Ground.tileGrid != nullptr) && (Ground.heightmap != nullptr);
    if (!isUsable || Ground.tileCount <= 0)
        return nullopt;

    tie(Ground.bumpLevel, Ground.version) = prepareGroundSamples(Ground, MapGround, TilesSamples);
    return Ground;
}


// `grass::isBlockedGround` tests the terrain grid copy only `playfieldEdgeMarginM` inside the
// playfield sides, because every cell outside blocks, and the grass should not vanish there.
bool grass::isBlockedGround(const grass::GroundTables_ &Ground, float x, float y) {
    float playfieldX = x - Ground.playfieldMinX;
    float playfieldY = y - Ground.playfieldMinY;
    float innerEnd = Ground.playfieldSideM - playfieldEdgeMarginM;
    bool isInsideX = playfieldX >= playfieldEdgeMarginM && playfieldX < innerEnd;
    bool isInsideY = playfieldY >= playfieldEdgeMarginM && playfieldY < innerEnd;
    if (!isInsideX || !isInsideY)
        return false;

    int cellX = static_cast<int>(x / gc::cellSideM);
    int cellY = static_cast<int>(y / gc::cellSideM);
    int byteIndex = cellY * gc::gridRowBytes + cellX / gc::cellsPerByte;
    int slot = cellX % gc::cellsPerByte;
    int shift = (gc::cellsPerByte - 1 - slot) * gc::bitsPerCell;
    int cellValue = (Ground.terrainGrid[byteIndex] >> shift) & gc::cellValueMask;
    bool isBlocked = cellValue == gc::cliffCellValue;
    return isBlocked;
}
