// The grass wind gives each frame a wind direction toward the cloud drift, gusts, a flutter
// phase, and the dropship downwash. Gusts are blobs that the wind carries and that swell and
// fade over their lives. The downwash pushes the grass away from landing and departing dropships.
//
// The wind carries a lattice of square gust cells. Each cell holds one blob at a time, with a
// random center, radius, and start, and the blob gives way to a new one when it has faded. Each
// blob is a cluster of overlapping circles around its center, which gives it an uneven outline
// of similar size along and across the wind; a value noise would show thin stripes instead.
//
// The grass draw (grass.cpp) reads the wind once per frame with `grass::readWind`. Its build jobs
// then look up the gust and the downwash at each tuft root, and the tufts lean by them
// (grass_tuft.cpp).
#include <cmath>
#include <cstdint>

#include "mod.h"
#include "fast_math.h"
#include "hashing.h"
#include "rng.h"
#include "gc_application.h"
#include "graphics.h"
#include "grass_wind.h"
#include "settings.h"

using namespace std;

namespace {

// Wind direction: the drift of the cloud shadows (docs/game/drawing.md, "Terrain").
constexpr float cloudDriftX = -1.0f;             // x part of the wind direction, a unit vector
constexpr float gustSpeedMPerSec = 30.0f;        // as on W_MISSION8 (NOTES.md, "Grass wind")
constexpr float downwashRadiusM = 120.0f;        // reach of the push from the ship
constexpr double downwashFadeSec = 1.5;          // fade-out of a source that is no longer noted
// Largest total push: that of one ship at 200% `dropship_downwash`, the setting maximum.
constexpr float maxDownwashPush = settings::dropshipDownwashMaxPercent / percentPerWhole;
// Gust cells, and the swell and fade of their blobs; equal times are a mod choice.
constexpr float gustCellSideM = 210.0f;
constexpr float gustRadiusSpread = 0.3f;
constexpr float minGustRadius = 0.18f;        // in gust cells: 38 to 101 m with the spread
constexpr float gustRiseSec = 4.0f;
constexpr float gustFallSec = 4.0f;
constexpr float gustLifeSec = gustRiseSec + gustFallSec;
// Cells and blob lives per period of the lattice, so that the offsets wrap without a jump.
constexpr int gustPeriod = 1024;
constexpr uint32_t gustPhaseSalt = 0x9e3779b9u;        // hash salt of the blob start; any value
constexpr uint32_t gustBlobSalt = 0x7f4a7c15u;         // hash salt of the blob shape; any value
// Offset and radius of the circles of a blob, in gust radii.
constexpr float minCircleOffset = 0.35f;
constexpr float circleOffsetSpread = 0.65f;
constexpr float minCircleRadius = 0.55f;
constexpr float circleRadiusSpread = 0.45f;
// `k` in 1 - exp(-k · field); in a preview script, 13 % of the ground had over half strength.
constexpr float gustFieldScale = 1.5f;
// Fraction of a blob life over which its strength rises.
constexpr float gustRiseFraction = gustRiseSec / gustLifeSec;
constexpr float flutterTurnsPerSec = 1.2f;        // flutter of the tuft tops (grass_tuft.cpp)
// Farthest circle edge from the blob center, in gust radii.
constexpr float maxCircleReach =
    minCircleOffset + circleOffsetSpread + minCircleRadius + circleRadiusSpread;
// Widening of the block box in `grass::pickBlockGusts`, in gust cells; above float rounding.
constexpr float blockBoxMargin = 0.01f;


// `addGustCircle` adds to `Gusts` one circle of the blob at (`centerX`, `centerY`), with a
// random offset and size, so that overlapping circles give the blob a random shape, not an oval.
void addGustCircle(grass::BlockGusts_ &Gusts,
                   float centerX,
                   float centerY,
                   float radius,
                   float strength,
                   uint32_t &randomState) {

    float angleTurns = rng::drawFraction(randomState);
    float offset =
        radius * (minCircleOffset + circleOffsetSpread * rng::drawFraction(randomState));
    float radiusFraction = rng::drawFraction(randomState);
    float circleRadius = radius * (minCircleRadius + circleRadiusSpread * radiusFraction);

    int circleIndex = Gusts.circleCount;
    Gusts.circles[circleIndex].centerX = centerX + offset * cosineTurns(angleTurns);
    Gusts.circles[circleIndex].centerY = centerY + offset * sineTurns(angleTurns);
    Gusts.circles[circleIndex].radiusSquared = squared(circleRadius);
    Gusts.circles[circleIndex].strength = strength;
    Gusts.circleCount++;
}


// A box in gust lattice coordinates (gust cells).
struct GustBox_ {
    float minX;
    float minY;
    float maxX;
    float maxY;
};


// `findBoxDistanceSquared` returns the squared distance from (`x`, `y`) to the nearest point
// of `Box`, or 0 inside it.
float findBoxDistanceSquared(const GustBox_ &Box, float x, float y) {
    float xGap = fmax(fmax(Box.minX - x, x - Box.maxX), 0.0f);
    float yGap = fmax(fmax(Box.minY - y, y - Box.maxY), 0.0f);
    float distanceSquared = squared(xGap) + squared(yGap);
    return distanceSquared;
}


// `isBlobInBox` returns true when one of the circles in `Gusts` from `firstCircleIndex` to
// the end overlaps `Box`.
bool isBlobInBox(const grass::BlockGusts_ &Gusts, int firstCircleIndex, const GustBox_ &Box) {
    for (int i = firstCircleIndex; i < Gusts.circleCount; i++) {
        float dist2 =
            findBoxDistanceSquared(Box, Gusts.circles[i].centerX, Gusts.circles[i].centerY);
        if (dist2 < Gusts.circles[i].radiusSquared)
            return true;
    }
    return false;
}


// `findBlobStrength` returns the blob strength at the fraction `lifeFraction` of its life, from 0
// to 1: a quarter sine turn up to 1 over the rise, then a quarter cosine turn back to 0.
float findBlobStrength(float lifeFraction) {
    if (lifeFraction < gustRiseFraction) {
        float riseStrength = sineTurns(quarterTurn * lifeFraction / gustRiseFraction);
        return riseStrength;
    }
    float fallFraction = (lifeFraction - gustRiseFraction) / (1.0f - gustRiseFraction);
    float fallStrength = cosineTurns(quarterTurn * fallFraction);
    return fallStrength;
}


// The most recent downwash noted by one dropship visual.
struct NotedDownwash_ {
    const void *source;        // the dropship visual; `nullptr` in a slot never used
    float x;                   // map position under the ship
    float y;
    float strength;        // push under the ship, from 0 up to `maxDownwashPush`
    double gameSec;        // game clock when the downwash was noted
};

// Downwash slots, written only on the main thread; worker threads read the copy in `grass::Wind_`.
constinit NotedDownwash_ NotedDownwashes[grass::maxDownwashSources] = {};
// Set once the full slots are logged, so that the message does not repeat at each ship update.
constinit bool IsSlotLimitLogged = false;


// `isFresh` returns true when `Noted` holds a source noted less than `downwashFadeSec` before
// `gameSec`. A negative age counts as stale. TODO: confirm when the game clock goes back.
bool isFresh(const NotedDownwash_ &Noted, double gameSec) {
    double ageSec = gameSec - Noted.gameSec;
    bool isSourceFresh = Noted.source != nullptr && ageSec >= 0 && ageSec < downwashFadeSec;
    return isSourceFresh;
}


// `wrapGustPeriod` returns `count`, a count of gust cells or blob lives, wrapped to the range
// from 0 up to `gustPeriod`, where the gust lattice and the blob lives repeat.
float wrapGustPeriod(double count) {
    float wrappedCount = static_cast<float>(count - floor(count / gustPeriod) * gustPeriod);
    return wrappedCount;
}

}        // --------------------- END namespace ---------------------


// `grass::pickBlockGusts` picks the blob of each gust cell that can reach the block, and its
// strength, from hashes of the cell and of the blob life.
void grass::pickBlockGusts(const grass::Wind_ &Wind,
                           grass::BlockGusts_ &Gusts,
                           float blockMinX,
                           float blockMinY,
                           float blockSide) {

    // A blob reaches at most 0.96 cells from its center: within one added cell on each side.
    float lowX = blockMinX / gustCellSideM + Wind.gustOffsetX;
    float lowY = blockMinY / gustCellSideM;
    int firstX = static_cast<int>(floor(lowX)) - 1;
    int firstY = static_cast<int>(floor(lowY)) - 1;
    float highX = lowX + blockSide / gustCellSideM;
    float highY = lowY + blockSide / gustCellSideM;
    int lastX = static_cast<int>(floor(highX)) + 1;
    int lastY = static_cast<int>(floor(highY)) + 1;

    // Tuft roots can round past the box edge by a float step: 1e-4 cells at up to 1100 cells.
    GustBox_ Box = {
        .minX = lowX - blockBoxMargin,
        .minY = lowY - blockBoxMargin,
        .maxX = highX + blockBoxMargin,
        .maxY = highY + blockBoxMargin,
    };

    Gusts.circleCount = 0;
    for (int cellY = firstY; cellY <= lastY; cellY++) {
        for (int cellX = firstX; cellX <= lastX; cellX++) {
            // Wrapped as the gust offset and life count of `Wind` are, so that no seam shows.
            int wrappedCellX = floorModulo(cellX, gustPeriod);
            int wrappedCellY = floorModulo(cellY, gustPeriod);

            // A random phase per cell, so that the blobs of all cells do not swell in step.
            uint32_t phaseState =
                rng::start(hashing::mixCell(wrappedCellX, wrappedCellY, gustPhaseSalt));
            float lifeCount = Wind.gustLifeCount + rng::drawFraction(phaseState);
            float wholeLifeCount = floor(lifeCount);
            int lifeNumber = static_cast<int>(wholeLifeCount);
            int wrappedLifeNumber = floorModulo(lifeNumber, gustPeriod);
            uint32_t salt = static_cast<uint32_t>(wrappedLifeNumber) ^ gustBlobSalt;
            uint32_t blobState = rng::start(hashing::mixCell(wrappedCellX, wrappedCellY, salt));

            float radius = minGustRadius + gustRadiusSpread * rng::drawFraction(blobState);
            float centerX = cellX + rng::drawFraction(blobState);
            float centerY = cellY + rng::drawFraction(blobState);

            // The center test leaves out far blobs before their circles are drawn.
            if (findBoxDistanceSquared(Box, centerX, centerY) >= squared(maxCircleReach * radius))
                continue;

            float strength = findBlobStrength(lifeCount - wholeLifeCount);
            int firstCircleIndex = Gusts.circleCount;
            for (int i = 0; i < grass::circlesPerGust; i++) {
                addGustCircle(Gusts, centerX, centerY, radius, strength, blobState);
            }
            // A blob whose circles all miss the block box adds 0 to its tufts.
            if (!isBlobInBox(Gusts, firstCircleIndex, Box))
                Gusts.circleCount = firstCircleIndex;
        }
    }
}


// `grass::findGust` takes the strongest blob in `Gusts`. The cubic falloffs of a blob's circles
// add up to a field, and 1 - exp(-k · field) gives a strength with no flat core or hard edges.
float grass::findGust(const grass::Wind_ &Wind,
                      const grass::BlockGusts_ &Gusts,
                      float x,
                      float y) {

    float gustX = x / gustCellSideM + Wind.gustOffsetX;
    float gustY = y / gustCellSideM;
    float gustStrength = 0;
    for (int i = 0; i < Gusts.circleCount; i += grass::circlesPerGust) {
        float field = 0;
        for (int j = i; j < i + grass::circlesPerGust; j++) {
            float xOffset = gustX - Gusts.circles[j].centerX;
            float yOffset = gustY - Gusts.circles[j].centerY;
            float dist2 = squared(xOffset) + squared(yOffset);
            float closeness = 1.0f - dist2 / Gusts.circles[j].radiusSquared;
            if (closeness > 0)
                field += squared(closeness) * closeness;
        }
        // Out of reach of every circle, the blob adds 0 and needs no `exponential`.
        if (field <= 0)
            continue;
        float strength = Gusts.circles[i].strength;
        gustStrength =
            fmax(gustStrength, strength * (1.0f - exponential(-gustFieldScale * field)));
    }
    return gustStrength;
}


// `grass::noteDownwash` stores the downwash in the fresh slot of `source`, or logs a new source
// and stores it in a stale slot. It drops a strength <= 0, and a new source with no stale slot.
void grass::noteDownwash(const void *source, float x, float y, float strength) {
    // Ships high up are noted at 0 (docs/game/dropships.md): no slot, and their push fades.
    if (strength <= 0)
        return;

    double gameSec = gc::readGameClockSec();
    NotedDownwash_ *Slot = nullptr;

    // A stale slot can hold a freed visual whose address the game reused for a new dropship.
    for (NotedDownwash_ &Noted : NotedDownwashes) {
        if (isFresh(Noted, gameSec) && Noted.source == source) {
            Slot = &Noted;
            break;
        }
    }
    bool isNewSource = Slot == nullptr;

    // A new source takes the first slot that holds no fresh source.
    for (NotedDownwash_ &Noted : NotedDownwashes) {
        if (Slot)
            break;
        if (!isFresh(Noted, gameSec))
            Slot = &Noted;
    }
    if (!Slot) {
        if (!IsSlotLimitLogged) {
            mod::writeLog("grass: downwash: all %d sources in use, a dropship is left out",
                          grass::maxDownwashSources);
        }
        IsSlotLimitLogged = true;
        return;
    }
    if (isNewSource)
        mod::writeLog("grass: downwash: dropship at (%.1f, %.1f)", x, y);

    *Slot = NotedDownwash_{
        .source = source,
        .x = x,
        .y = y,
        .strength = strength,
        .gameSec = gameSec,
    };
}


// `grass::findDownwash` adds a push away from each source, of its strength times the squared
// closeness (1 under the ship, 0 at `downwashRadiusM`), up to `maxDownwashPush` in all.
V2 grass::findDownwash(const grass::Wind_ &Wind, float x, float y) {
    V2 push = {};
    float radius2 = squared(downwashRadiusM);
    for (int i = 0; i < Wind.downwashSourceCount; i++) {
        float xOffset = x - Wind.downwashXs[i];
        float yOffset = y - Wind.downwashYs[i];
        float dist2 = squared(xOffset) + squared(yOffset);

        // At the source itself, the push has no direction and `sqrt(dist2)` is 0.
        if (dist2 >= radius2 || dist2 <= 0)
            continue;
        float closeness = 1.0f - dist2 / radius2;
        float offsetScale = Wind.downwashStrengths[i] * squared(closeness) / sqrt(dist2);
        push.x += offsetScale * xOffset;
        push.y += offsetScale * yOffset;
    }
    // Without the limit, overlapping ships would add up to a lean that turns the tufts over.
    float length = vecLen(push);
    if (length > maxDownwashPush)
        push = vecMult(push, maxDownwashPush / length);
    return push;
}


// `grass::readWind` derives the gust lattice shift, gust life count, and flutter phase from the
// game clock, and copies the fresh downwash sources, each faded linearly over `downwashFadeSec`.
grass::Wind_ grass::readWind(float gustLeanScale, double gameSec) {
    // Computed and wrapped in double, because floats would step visibly after hours of play.
    double travelCells = gameSec * gustSpeedMPerSec / gustCellSideM;
    double flutterTurns = gameSec * flutterTurnsPerSec;

    grass::Wind_ Wind = {
        .directionX = cloudDriftX,
        .gustLeanScale = gustLeanScale,
        .gustOffsetX = wrapGustPeriod(-cloudDriftX * travelCells),
        .gustLifeCount = wrapGustPeriod(gameSec / gustLifeSec),
        .flutterPhase = static_cast<float>(flutterTurns - floor(flutterTurns)),
        .downwashXs = {},
        .downwashYs = {},
        .downwashStrengths = {},
        .downwashSourceCount = 0,
    };

    // Removed or grounded dropships are no longer noted, and the fade raises the grass slowly.
    for (const NotedDownwash_ &Noted : NotedDownwashes) {
        if (!isFresh(Noted, gameSec))
            continue;

        double ageSec = gameSec - Noted.gameSec;
        float fade = 1.0f - static_cast<float>(ageSec / downwashFadeSec);
        int sourceIndex = Wind.downwashSourceCount;
        Wind.downwashXs[sourceIndex] = Noted.x;
        Wind.downwashYs[sourceIndex] = Noted.y;
        Wind.downwashStrengths[sourceIndex] = Noted.strength * fade;
        Wind.downwashSourceCount++;
    }
    return Wind;
}
