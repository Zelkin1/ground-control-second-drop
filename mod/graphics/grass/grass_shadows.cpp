// Grass shadows: the unit shadows darken the grass tufts (grass_tuft.cpp). A hook of the shadow
// part draw records the map outline of each shadow polygon that the game draws. The grass pass
// cuts the ground line of each tuft where it crosses the outlines of the polygons that reach the
// grass block being filled, and shades the pieces inside them.
//
// The model pass of the scene draw comes after the grass, and draws the shadow mesh of each model
// right after the model. The grass tests the polygons recorded during the previous frame, so that
// the shadow of a moving unit lags it by one frame, or by two when grass.cpp builds the grass one
// frame early. The game draws the shadows of dropships called in by a player through the same
// function.
//
// The formats of the shadow meshes are in docs/game/drawing.md, section "Models".

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "mod.h"
#include "game_object.h"
#include "gc_drawing.h"
#include "gc_path_search.h"
#include "grass_cache.h"
#include "grass_shadows.h"
#include "vector.h"
#include "fast_math.h"

using namespace std;

// A shadow polygon on the map: its corners in the frame corner array, and its bounding box.
struct grass::ShadowPolygon_ {
    int firstCornerIndex;
    int cornerCount;
    float minX;
    float minY;
    float maxX;
    float maxY;
};

namespace {

constexpr int minPolygonCorners = 3;        // fewest corners of a polygon with an area
// Most polygons and corners of one frame; NOTES.md gives the counts measured on a mission map.
constexpr int maxShadowPolygons = 8192;
constexpr int maxShadowCorners = 32768;
constexpr int maxShadowCrossings = 64;        // most outline crossings on one tuft ground line
// Smallest cross product of the ground line and a polygon edge that counts as a crossing.
constexpr float minCrossingDenominator = 1e-9f;
// Shortest ground line piece, as a fraction of the line length, with a shade of its own.
constexpr float minSpanFraction = 1e-4f;
// Shadow bins: squares from the map origin, one per grass block.
constexpr float shadowBinM = grass::blockSideM;
constexpr int shadowBinGridSide = 256;        // bins per grid side, 8192 m in all
constexpr int shadowBinCount = squared(shadowBinGridSide);
static_assert(shadowBinGridSide * shadowBinM >= gc::mapSideM, "bins cover the map");
// Most bin entries of one frame; a polygon smaller than a bin enters 4 to 9 bins.
constexpr int maxBinEntries = 65536;
constexpr int noBinEntry = -1;        // end of a bin list

// The corners of the shadow polygons of one frame, which follow one another in `corners`.
struct ShadowFrame_ {
    V2 corners[maxShadowCorners];        // map positions in meters, polygon by polygon
    int polygonCount;                    // polygons stored in the matching `FramePolygons` row
    int cornerCount;                     // used entries of `corners`
};

// One polygon in a bin list. The lists are linked through `BinEntries`.
struct BinEntry_ {
    int polygonIndex;          // in `FrameRoles.testedPolygons`
    int nextEntryIndex;        // in `BinEntries`, or `noBinEntry`
};

// The bin lists of the tested frame, which hold the polygons near each grass block.
struct ShadowBins_ {
    int firstEntryIndex[shadowBinCount] = {};        // head of each bin list in `BinEntries`
    // The value of `frameNumber` when each bin list was started: a list of an earlier frame
    // counts as empty, so that the bins need no clearing at each frame.
    uint32_t listFrameNumber[shadowBinCount] = {};
    uint32_t frameNumber = 0;        // counts the calls of `sortShadowsIntoBins`
    bool isOverflow = false;         // true when the bin entries ran out for the tested frame
};

// The two shadow frames by role, swapped by `grass::startShadowFrame`.
struct FrameRoles_ {
    ShadowFrame_ *recordedFrame;                    // filled by the hook in the current frame
    ShadowFrame_ *testedFrame;                      // recorded during the previous frame
    grass::ShadowPolygon_ *recordedPolygons;        // polygons of `recordedFrame`
    grass::ShadowPolygon_ *testedPolygons;          // polygons of `testedFrame`
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::DrawShadowPartFunction drawShadowPart = nullptr;
};

constinit Originals_ Orig;
// Bin (`x`, `y`) is at index `y * shadowBinGridSide + x` of each bin array, row by row.
constinit ShadowBins_ ShadowBins;
constinit ShadowFrame_ ShadowFrames[2] = {};
constinit BinEntry_ BinEntries[maxBinEntries] = {};
constinit grass::ShadowPolygon_ FramePolygons[2][maxShadowPolygons] = {};

// `FrameRoles` follows `ShadowFrames` and `FramePolygons`, because its initializer points into
// them.
constinit FrameRoles_ FrameRoles = {
    .recordedFrame = &ShadowFrames[0],
    .testedFrame = &ShadowFrames[1],
    .recordedPolygons = FramePolygons[0],
    .testedPolygons = FramePolygons[1],
};


// `recordPolygon` adds the shadow polygon `polygon` to the recorded frame of `Roles`, moving
// the corners from the mesh vertices `vertices` to the map with the model matrix `matrix`.
void recordPolygon(const float *matrix,
                   const uint8_t *vertices,
                   const uint8_t *polygon,
                   const FrameRoles_ &Roles) {

    // A polygon with fewer than `minPolygonCorners` corners covers no ground.
    const uint8_t *corners = gc::readPointer(polygon, gc::polygonCorners);
    int cornerCount = gc::readByte(polygon, gc::polygonCornerCount);
    ShadowFrame_ *Frame = Roles.recordedFrame;
    bool isFull = Frame->polygonCount == maxShadowPolygons ||
                  Frame->cornerCount + cornerCount > maxShadowCorners;
    if (!corners || cornerCount < minPolygonCorners || isFull)
        return;

    grass::ShadowPolygon_ &Shadow = Roles.recordedPolygons[Frame->polygonCount];
    Shadow.firstCornerIndex = Frame->cornerCount;
    Shadow.cornerCount = cornerCount;
    Shadow.minX = INFINITY;
    Shadow.minY = INFINITY;
    Shadow.maxX = -INFINITY;
    Shadow.maxY = -INFINITY;
    for (int i = 0; i < cornerCount; i++) {
        int vertexIndex = gc::readU16(corners, i * gc::cornerBytes + gc::cornerVertexIndex);
        const float *vertex = static_cast<const float *>(
            gc::getFieldAddress(vertices, vertexIndex * gc::shadowVertexBytes));

        // Row 3 of the 4 by 4 matrix is the translation; columns 0 and 2 give x and y on the map.
        float vertexX = vertex[0];
        float height = vertex[1];
        float vertexY = vertex[2];
        V2 point = {
            .x = vertexX * matrix[0] + height * matrix[4] + vertexY * matrix[8] + matrix[12],
            .y = vertexX * matrix[2] + height * matrix[6] + vertexY * matrix[10] + matrix[14],
        };
        int cornerIndex = Frame->cornerCount + i;
        Frame->corners[cornerIndex] = point;
        Shadow.minX = fmin(Shadow.minX, point.x);
        Shadow.minY = fmin(Shadow.minY, point.y);
        Shadow.maxX = fmax(Shadow.maxX, point.x);
        Shadow.maxY = fmax(Shadow.maxY, point.y);
    }
    Frame->cornerCount += cornerCount;
    Frame->polygonCount++;
}


// `recordPart` records each polygon of the shadow part `part` in the recorded frame of `Roles`,
// with the vertices of `shadow` and the model matrix of `view`.
void recordPart(const void *view, const void *shadow, const void *part, const FrameRoles_ &Roles) {

    const float *matrix = gc::getFieldAddress(view, gc::viewModelMatrix);
    const uint8_t *vertices = gc::readPointer(shadow, gc::shadowVertices);
    const uint8_t *polygons = gc::readPointer(part, gc::partPolygons);
    int count = gc::readInt(part, gc::partPolygonCount);
    for (int i = 0; vertices && polygons && i < count; i++) {
        int polygonOffset = i * gc::polygonBytes;
        recordPolygon(matrix, vertices, &polygons[polygonOffset], Roles);
    }
}


// `hookDrawShadowPart` records the polygons of the shadow part, then lets the game draw it.
void __thiscall hookDrawShadowPart(void *part, void *view, void *shadow, float heightOffset) {
    recordPart(view, shadow, part, FrameRoles);
    Orig.drawShadowPart(part, view, shadow, heightOffset);
}


// `findBinCoordinate` returns the bin column or row of the map coordinate `position`, which must
// not be NaN, limited to the range from -1 to `shadowBinGridSide`, one past each grid edge.
int findBinCoordinate(float position) {
    // The clamp runs before the cast, because a far-off float would overflow the `int`.
    float bin = floor(position / shadowBinM);
    float gridEnd = shadowBinGridSide;
    int binCoordinate = static_cast<int>(clamp(bin, -1.0f, gridEnd));
    return binCoordinate;
}


// `addBinEntry` puts polygon `polygonIndex` at the front of the list of bin `binIndex` in
// `Bins`, in entry `count` of `Entries`, and counts it. A list of an earlier frame is emptied
// first.
void addBinEntry(int binIndex,
                 int polygonIndex,
                 int &count,
                 ShadowBins_ &Bins,
                 span<BinEntry_, maxBinEntries> Entries) {

    if (Bins.listFrameNumber[binIndex] != Bins.frameNumber) {
        Bins.listFrameNumber[binIndex] = Bins.frameNumber;
        Bins.firstEntryIndex[binIndex] = noBinEntry;
    }
    Entries[count] = BinEntry_{
        .polygonIndex = polygonIndex,
        .nextEntryIndex = Bins.firstEntryIndex[binIndex],
    };
    Bins.firstEntryIndex[binIndex] = count;
    count++;
}


// `sortShadowsIntoBins` lists each tested polygon of `Roles` in the `Bins` of the blocks that its
// bounding box can overlap, after emptying all bins, and sets `isOverflow` if `Entries` run out.
void sortShadowsIntoBins(const FrameRoles_ &Roles,
                         ShadowBins_ &Bins,
                         span<BinEntry_, maxBinEntries> Entries) {

    Bins.frameNumber++;
    Bins.isOverflow = false;
    int entryCount = 0;

    // Reversed for front inserts, so that the `maxBlockShadows` cut keeps the first polygons.
    for (int i = Roles.testedFrame->polygonCount - 1; i >= 0; i--) {
        const grass::ShadowPolygon_ &Polygon = Roles.testedPolygons[i];

        // `isBoxApart` counts a box that starts on a bin edge as touching the block below it.
        int firstX = max(findBinCoordinate(Polygon.minX) - 1, 0);
        int firstY = max(findBinCoordinate(Polygon.minY) - 1, 0);
        int lastX = min(findBinCoordinate(Polygon.maxX), shadowBinGridSide - 1);
        int lastY = min(findBinCoordinate(Polygon.maxY), shadowBinGridSide - 1);
        for (int y = firstY; y <= lastY; y++) {
            for (int x = firstX; x <= lastX; x++) {
                if (entryCount == maxBinEntries) {
                    Bins.isOverflow = true;
                    return;
                }
                int binIndex = y * shadowBinGridSide + x;
                addBinEntry(binIndex, i, entryCount, Bins, Entries);
            }
        }
    }
}


// `isBoxApart` returns true when the bounding box of `Polygon` does not overlap the box from
// (`minX`, `minY`) to (`maxX`, `maxY`).
bool isBoxApart(const grass::ShadowPolygon_ &Polygon,
                float minX,
                float minY,
                float maxX,
                float maxY) {

    bool isApartX = Polygon.maxX < minX || Polygon.minX > maxX;
    bool isApartY = Polygon.maxY < minY || Polygon.minY > maxY;
    bool isApart = isApartX || isApartY;
    return isApart;
}


// `addBlockShadow` adds `Polygon` to `Shadows` when the list has room and the bounding box of
// `Polygon` overlaps the block box from (`minX`, `minY`) to (`maxX`, `maxY`).
void addBlockShadow(grass::BlockShadows_ &Shadows,
                    const grass::ShadowPolygon_ &Polygon,
                    float minX,
                    float minY,
                    float maxX,
                    float maxY) {

    bool isApart = isBoxApart(Polygon, minX, minY, maxX, maxY);
    if (isApart || Shadows.polygonCount == grass::maxBlockShadows)
        return;
    Shadows.polygons[Shadows.polygonCount] = &Polygon;
    Shadows.polygonCount++;
}


// `isInPolygon` returns true when the map position (`x`, `y`) lies inside `Polygon` of the tested
// `Frame`. The bounding box test skips the corner loop for most positions.
bool isInPolygon(const grass::ShadowPolygon_ &Polygon,
                 float x,
                 float y,
                 const ShadowFrame_ &Frame) {

    if (isBoxApart(Polygon, x, y, x, y))
        return false;

    // A ray toward larger x from an inside position crosses the outline an odd number of times.
    const V2 *corners = &Frame.corners[Polygon.firstCornerIndex];
    bool isInside = false;
    int previousIndex = Polygon.cornerCount - 1;
    for (int i = 0; i < Polygon.cornerCount; i++) {
        V2 start = corners[previousIndex];
        V2 end = corners[i];
        previousIndex = i;
        if ((start.y > y) == (end.y > y))
            continue;
        float crossingX = start.x + (y - start.y) * (end.x - start.x) / (end.y - start.y);
        if (x < crossingX)
            isInside = !isInside;
    }
    return isInside;
}


// `isInUnitShadow` returns true when the map position (`x`, `y`) lies inside one of the polygons
// listed in `Shadows` by `grass::pickBlockShadows`, with the corners of the tested `Frame`.
bool isInUnitShadow(const grass::BlockShadows_ &Shadows,
                    float x,
                    float y,
                    const ShadowFrame_ &Frame) {

    for (const grass::ShadowPolygon_ *Polygon : span(Shadows.polygons, Shadows.polygonCount)) {
        if (isInPolygon(*Polygon, x, y, Frame))
            return true;
    }
    return false;
}


// `addPolygonCrossings` appends to `fractions`, after `count` entries, each fraction of the
// segment from `start` to `start + direction` where it crosses the outline of `Polygon` in
// `Frame`, and returns the new count.
int addPolygonCrossings(const grass::ShadowPolygon_ &Polygon,
                        V2 start,
                        V2 direction,
                        span<float, maxShadowCrossings> fractions,
                        int count,
                        const ShadowFrame_ &Frame) {

    const V2 *corners = &Frame.corners[Polygon.firstCornerIndex];
    int previousIndex = Polygon.cornerCount - 1;
    for (int i = 0; i < Polygon.cornerCount; i++) {
        V2 edgeStart = corners[previousIndex];
        V2 edgeEnd = corners[i];
        previousIndex = i;

        // The piece around each crossing left out takes the shade at its middle.
        if (count == maxShadowCrossings)
            return count;

        // Both fractions solve this equation, by cross products with `edge` and `direction`:
        //   start + fraction * direction = edgeStart + edgeFraction * edge
        V2 edge = vecSub(edgeEnd, edgeStart);
        float denominator = vecCross(direction, edge);

        // An almost parallel edge is skipped, since its fractions would be far off or infinite.
        if (fabs(denominator) < minCrossingDenominator)
            continue;
        V2 offset = vecSub(edgeStart, start);
        float fraction = vecCross(offset, edge) / denominator;
        float edgeFraction = vecCross(offset, direction) / denominator;

        // An edge holds its start corner only, so that a crossing at a corner counts once.
        bool isOnSegment = fraction > 0.0f && fraction < 1.0f;
        bool isOnEdge = edgeFraction >= 0.0f && edgeFraction < 1.0f;
        if (isOnSegment && isOnEdge) {
            fractions[count] = fraction;
            count++;
        }
    }
    return count;
}

}        // --------------------- END namespace ---------------------


// `grass::installShadowHook` hooks the shadow part draw with `installGameHook`.
// Without the hook, no shadow polygons are recorded, and the grass is drawn without unit shadows.
void grass::installShadowHook(api::InstallHookFunction installGameHook) {
    Orig.drawShadowPart = mod::installTypedHook<&hookDrawShadowPart>(
        installGameHook, gc::drawShadowPartAddress, gc::drawShadowPartStolenBytes);
    if (!Orig.drawShadowPart) {
        mod::writeLog("grass: hook of the shadow draw failed: the grass is drawn without unit "
                      "shadows");
    }
}


// `grass::startShadowFrame` makes the polygons recorded since the previous call the tested ones,
// empties the recorded frame for the current scene draw, and sorts the tested ones into bins.
void grass::startShadowFrame() {
    swap(FrameRoles.recordedFrame, FrameRoles.testedFrame);
    swap(FrameRoles.recordedPolygons, FrameRoles.testedPolygons);
    FrameRoles.recordedFrame->polygonCount = 0;
    FrameRoles.recordedFrame->cornerCount = 0;
    sortShadowsIntoBins(FrameRoles, ShadowBins, BinEntries);
}


// `grass::pickBlockShadows` tests the polygons of the block bin, or all of them when the block
// lies outside the bin grid or the bin entries ran out. Each build job passes its own `Shadows`.
void grass::pickBlockShadows(grass::BlockShadows_ &Shadows, int blockX, int blockY) {
    // Each bin is one grass block, so that the block indexes are the bin coordinates.
    float minX = blockX * shadowBinM;
    float minY = blockY * shadowBinM;
    float maxX = minX + shadowBinM;
    float maxY = minY + shadowBinM;
    bool isInsideX = blockX >= 0 && blockX < shadowBinGridSide;
    bool isInsideY = blockY >= 0 && blockY < shadowBinGridSide;

    Shadows.polygonCount = 0;
    if (!isInsideX || !isInsideY || ShadowBins.isOverflow) {
        span TestedPolygons(FrameRoles.testedPolygons, FrameRoles.testedFrame->polygonCount);
        for (const grass::ShadowPolygon_ &Polygon : TestedPolygons) {
            addBlockShadow(Shadows, Polygon, minX, minY, maxX, maxY);
        }
        return;
    }

    // A bin without a polygon in the tested frame still holds the list of an earlier frame.
    int binIndex = blockY * shadowBinGridSide + blockX;
    if (ShadowBins.listFrameNumber[binIndex] != ShadowBins.frameNumber)
        return;
    for (int i = ShadowBins.firstEntryIndex[binIndex]; i != noBinEntry;
         i = BinEntries[i].nextEntryIndex) {
        int polygonIndex = BinEntries[i].polygonIndex;
        addBlockShadow(Shadows, FrameRoles.testedPolygons[polygonIndex], minX, minY, maxX, maxY);
    }
}


// `grass::splitByUnitShadow` cuts the segment from (`startX`, `startY`) to (`endX`, `endY`) where
// it crosses the outlines of `Shadows`, and fills `Spans` with the lit and shaded pieces.
//
//   start                                      end
//     *------------+===============+-----------*
//     0     lit   0.33   shaded   0.83   lit   1
//
int grass::splitByUnitShadow(const grass::BlockShadows_ &Shadows,
                             float startX,
                             float startY,
                             float endX,
                             float endY,
                             span<grass::ShadowSpan_, grass::maxShadowSpans> Spans) {

    V2 start = {
        .x = startX,
        .y = startY,
    };
    V2 direction = {
        .x = endX - startX,
        .y = endY - startY,
    };
    float minX = fmin(startX, endX);
    float minY = fmin(startY, endY);
    float maxX = fmax(startX, endX);
    float maxY = fmax(startY, endY);

    // Crossings go to `fractions` from index 1, so that the segment ends, 0 and 1, enclose them.
    const ShadowFrame_ &Frame = *FrameRoles.testedFrame;
    float fractions[maxShadowCrossings + 2];
    span<float, maxShadowCrossings> crossingFractions(&fractions[1], maxShadowCrossings);
    int crossingCount = 0;
    for (const grass::ShadowPolygon_ *Polygon : span(Shadows.polygons, Shadows.polygonCount)) {
        if (isBoxApart(*Polygon, minX, minY, maxX, maxY))
            continue;
        crossingCount = addPolygonCrossings(*Polygon, start, direction, crossingFractions,
                                            crossingCount, Frame);
    }
    // Without crossings, the whole segment lies inside or outside the shadows.
    if (crossingCount == 0) {
        float middleX = startX + 0.5f * direction.x;
        float middleY = startY + 0.5f * direction.y;
        bool isShaded = isInUnitShadow(Shadows, middleX, middleY, Frame);
        Spans[0] = grass::ShadowSpan_{
            .startFraction = 0.0f,
            .endFraction = 1.0f,
            .isShaded = isShaded,
        };
        return 1;
    }
    // Pieces between crossings have one shade each; hard span ends match the game's shadows.
    ranges::sort(crossingFractions.first(crossingCount));
    fractions[0] = 0.0f;
    fractions[crossingCount + 1] = 1.0f;
    int spanCount = 0;
    for (int i = 0; i <= crossingCount; i++) {
        float pieceStart = fractions[i];
        float pieceEnd = fractions[i + 1];

        // Touching polygons cross the line twice at one place, with an empty piece between them.
        if (pieceEnd - pieceStart < minSpanFraction)
            continue;
        float middle = 0.5f * (pieceStart + pieceEnd);
        bool isShaded = isInUnitShadow(Shadows, startX + middle * direction.x,
                                       startY + middle * direction.y, Frame);
        bool isSameShade = spanCount > 0 && Spans[spanCount - 1].isShaded == isShaded;

        // When `Spans` is full, the remaining pieces join the final span and take its shade.
        if (isSameShade || spanCount == grass::maxShadowSpans) {
            Spans[spanCount - 1].endFraction = pieceEnd;
            continue;
        }
        // Each span starts at the end of the previous one, so that skipped pieces leave no gap.
        Spans[spanCount] = grass::ShadowSpan_{
            .startFraction = spanCount == 0 ? 0.0f : Spans[spanCount - 1].endFraction,
            .endFraction = pieceEnd,
            .isShaded = isShaded,
        };
        spanCount++;
    }
    Spans[spanCount - 1].endFraction = 1.0f;
    return spanCount;
}
