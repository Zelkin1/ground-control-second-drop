#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

#include "sim.h"
#include "route.h"
#include "maps.h"
#include "tuning.h"
#include "fast_math.h"
#include "segment.h"
#include "hashing.h"

using namespace std;

// Route smoothing turns the polyline route into a uniform cubic B-spline curve. Control points
// start evenly along the route. Where a curve position lacks clearance, nearby control points
// move away from the closest obstacle. Later passes then widen bends that are tighter than the
// squad can drive at full speed. Each smoothing runs to its end in one call.
//
// The caches and point arrays are thread-local, because the smoothing runs on worker threads
// too, one route per thread at a time.

namespace {

// Longest rerouted curve, relative to the route.
constexpr float rerouteMaxLengthFactor = 1.25f;
constexpr float controlSpacingM = 16.0f;        // control point spacing on routes up to 8 km
constexpr int controlSparePoints = 8;           // room beyond `maxWaypoints` for end repeats
// Length of each control point array.
constexpr int controlCapacity = sim::maxWaypoints + controlSparePoints;
// Curve position spacing on routes up to 8 km.
constexpr float curvePositionSpacingM = 4.0f;
constexpr float maxFullRouteM = 8000.0f;        // longer routes get wider spacings
constexpr int curvePiecePoints = 4;             // control points that shape one cubic piece
constexpr int startRepeats = 3;                 // copies of the route start among the controls
constexpr int endRepeats = 2;                   // extra copies of the route end
constexpr int fixedEndPoints = 3;               // control points at each end that never move
constexpr int smoothingIterations = 60;         // most displacement passes
// Passes before a blocked body can stop the job.
constexpr int bodyPatienceIterations = 10;
constexpr float bodyMarginM = 0.5f;        // body clearance beyond the largest unit radius
// Margin in passages narrower than the formation.
constexpr float passageMiddleMarginM = 0.25f;
// Obstacle search reach beyond target clearance.
constexpr float awaySearchMarginM = 1.0f;
constexpr float displacementStepM = 0.25f;        // largest control point move per pass
// Route reach of one displacement on each side.
constexpr float displacementSpreadM = 64.0f;
constexpr float displacementFadeM = 80.0f;        // a displacement fades to 0 at this distance
constexpr int widenIterations = 40;               // most passes that move points to widen bends
constexpr float widenStepFraction = 0.5f;         // of the curvature excess, removed per pass
// Passes without a better curve before stopping.
constexpr int widenPatienceIterations = 30;
constexpr int noBestIteration = -1;        // no widened curve was better yet
// 1^2 + 2^2 + 1^2, see `widenBends()`.
constexpr float wideningSecondDerivativeGain = 6.0f;
constexpr float tightenCurvatureFraction = 0.9f;        // of the widening curvature limit
constexpr float tightenStepFraction = 0.5f;             // of the way to the neighbors' midpoint
constexpr float tightenMinMoveM = 0.05f;                // smaller tightening moves are skipped
constexpr float tightenMinGainM = 0.5f;                 // least shortening that counts as better
constexpr float bendStencilM = 8.0f;                // reach of the points that measure curvature
constexpr float minSidesProduct = 1e-3f;            // in m^3, for the circle through three points
constexpr int clearanceKeyWords = 4;                // point x, y and tangent x, y as raw bits
constexpr int clearanceMemoStartBits = 14;          // the memo starts with 2^14 entries
constexpr float clearanceMemoMaxLoad = 0.5f;        // the memo doubles when half full
constexpr int cosineCacheBits = 12;
constexpr int cosineCacheSize = 1 << cosineCacheBits;
constexpr int hashBits = 32;
// Hash factors: the xxHash32 primes 2 to 4 (prime 1 is `hashing::knuthFactor`).
constexpr uint32_t hashMultiplierY = 2246822519u;
constexpr uint32_t hashMultiplierTangentX = 3266489917u;
constexpr uint32_t hashMultiplierTangentY = 668265263u;

// One slot of the direct-mapped cosine cache, keyed by the raw bits of the angle.
struct CosineEntry_ {
    uint32_t angleBits;
    bool isUsed;
    float cosine;
};

// Settings of one smoothing job for the clearance tests and control point moves.
struct CurveClearance_ {
    float positionSpacing;           // distance between tested curve positions
    float bodyClearance;             // radius that the largest unit body needs
    float formationClearance;        // radius that the whole formation width needs
    int terrainClass;
    int displacementSpread;              // control points moved on each side of a position
    float displacementFadePoints;        // fade length, in control points
    int bendStencilPositions;            // positions between the curvature points
};

// A memoized clearance test of one curve position.
struct ClearanceEntry_ {
    uint32_t key[clearanceKeyWords];
    uint32_t generation;        // valid only while equal to `SmoothingBuffers_.memoGeneration`
    float targetRadius;         // target clearance radius at the position
    bool isBodyClear;           // no blocked cell lies within the body clearance
    bool isTargetClear;         // no blocked cell lies within `targetRadius`
};

// Caches and point arrays of the smoothing jobs of this thread, kept between jobs.
struct SmoothingBuffers_ {
    // Open-addressing hash table of clearance tests; raising `memoGeneration` empties it.
    ClearanceEntry_ *memoEntries;
    int memoBits;        // the table has `1 << memoBits` entries
    int memoCount;
    uint32_t memoGeneration;
    CosineEntry_ *cosineEntries;        // direct-mapped cosine cache of `cosineCacheSize` entries
    // Control point arrays of `controlCapacity` entries.
    V2 *controls;                           // displaced, then widened in place
    V2 *wideningSteps;                      // target step of each point in a widening pass
    V2 *controlsBeforeDisplacements;        // widened copy before the current displacement pass
    bool *areControlsFrozen;                // points that widening must leave in place
    // Curve positions of the best curve so far and of the widened controls.
    V2 *bestCurve;
    V2 *widenedCurve;
};

// No code frees the arrays, so that a core reload leaks about 0.7 MB per thread that smoothed.
constinit thread_local SmoothingBuffers_ SmoothingBuffers = {};


// `findAwayDirection()` returns the unit vector from the closest blocked cell within
// `radius` to `point`. When no cell is that close, it returns a zero vector, and nothing moves.
V2 findAwayDirection(V2 point, float radius, int terrainClass) {
    optional<V2> closest = maps::findClosestBlockedPoint(point, radius, terrainClass);
    V2 away = vecSub(point, closest.value_or(point));
    V2 direction = vecNormalize(away, tuning::lengthSquaredEpsilon, V2{});
    return direction;
}


// `evaluateBspline()` returns the curve point at `fraction` (0 to 1) within piece `index`, shaped
// by the four control points from that index on, and the derivative per piece there.
tuple<V2, V2> evaluateBspline(span<const V2> controls, int index, float fraction) {
    float fraction2 = squared(fraction);
    float fraction3 = fraction2 * fraction;
    float rest = 1.0f - fraction;

    // The uniform cubic B-spline basis weights and their derivatives.
    float weights[curvePiecePoints] = {
        squared(rest) * rest / 6.0f,
        (3.0f * fraction3 - 6.0f * fraction2 + 4.0f) / 6.0f,
        (-3.0f * fraction3 + 3.0f * fraction2 + 3.0f * fraction + 1.0f) / 6.0f,
        fraction3 / 6.0f,
    };

    float slopes[curvePiecePoints] = {
        -squared(rest) / 2.0f,
        (3.0f * fraction2 - 4.0f * fraction) / 2.0f,
        (-3.0f * fraction2 + 2.0f * fraction + 1.0f) / 2.0f,
        fraction2 / 2.0f,
    };

    V2 point = {};
    V2 tangent = {};
    for (int i = 0; i < curvePiecePoints; i++) {
        int controlIndex = index + i;
        point = vecAdd(point, vecMult(controls[controlIndex], weights[i]));
        tangent = vecAdd(tangent, vecMult(controls[controlIndex], slopes[i]));
    }
    return {point, tangent};
}


// `getCachedCosine()` returns `std::cos(angle)` from the direct-mapped cache `Entries`, where a
// new angle replaces the old entry in its slot.
float getCachedCosine(float angle, CosineEntry_ *Entries) {
    // The key holds the exact bits, so that a stored cosine equals a new `std::cos(angle)`.
    uint32_t bits = bit_cast<uint32_t>(angle);
    uint32_t product = bits * hashing::knuthFactor;
    int slotIndex = static_cast<int>(product >> (hashBits - cosineCacheBits));
    if (Entries[slotIndex].isUsed && Entries[slotIndex].angleBits == bits)
        return Entries[slotIndex].cosine;

    Entries[slotIndex].isUsed = true;
    Entries[slotIndex].angleBits = bits;
    Entries[slotIndex].cosine = cos(angle);
    return Entries[slotIndex].cosine;
}


// `displaceControlPoints()` moves the control points around a cramped curve position along
// `away`, with a raised cosine read from `CosineEntries` (`coordinate` locates the position).
//
//   move
//   step |           .-'''-.
//        |       .-'    |    '-.
//      0 +----'---------+---------'----> control index
//           c - fade    c    c + fade      c = `coordinate`
//
//   step = `displacementStepM`, fade = `displacementFadePoints`. Only the
//   `displacementSpread` points on each side of `c` move.
//
void displaceControlPoints(span<V2> controls,
                           const CurveClearance_ &Clearance,
                           float coordinate,
                           V2 away,
                           CosineEntry_ *CosineEntries) {

    int count = ssize(controls);
    int crampedControlIndex = static_cast<int>(coordinate);

    // Moving the end points would shift the curve ends; indexes past them do not exist.
    int firstIndex = max(crampedControlIndex - Clearance.displacementSpread, fixedEndPoints);
    int lastIndex =
        min(crampedControlIndex + Clearance.displacementSpread, count - fixedEndPoints - 1);
    for (int i = firstIndex; i <= lastIndex; i++) {
        float dist = fabs(i - coordinate);        // in control points
        float unclampedFraction = dist / Clearance.displacementFadePoints;
        float fadeFraction = fmin(1.0f, unclampedFraction);
        float fade = 0.5f * (1.0f + getCachedCosine(pi * fadeFraction, CosineEntries));
        V2 displacement = vecMult(away, displacementStepM * fade);
        controls[i] = vecAdd(controls[i], displacement);
    }
}


// `putControlPoints()` places control points at most `spacing` apart, with the start and end
// tripled for the B-spline to pass through, and returns their count and the lead-in count.
//
//   route:     S -------------------- P ----------- E
//   controls:  S S S    c    c    c   P    c    c   E E E
//
tuple<int, int> putControlPoints(const sim::Squad_ &Squad, float spacing, span<V2> controls) {
    int count = startRepeats;
    fill_n(controls.begin(), startRepeats, Squad.route[0]);

    // Past `maxWaypoints` the route rest is dropped; `controlSparePoints` holds the end copies.
    int leadInControlCount = 0;
    for (int i = 1; i < Squad.routeCount && count < sim::maxWaypoints; i++) {
        V2 routeSegment = vecSub(Squad.route[i], Squad.route[i - 1]);
        int pieces = static_cast<int>(ceil(vecLen(routeSegment) / spacing));
        for (int j = 1; j <= pieces && count < sim::maxWaypoints; j++) {
            float endFraction = j / static_cast<float>(pieces);
            controls[count] = vecAdd(Squad.route[i - 1], vecMult(routeSegment, endFraction));
            count++;
        }
        if (i == Squad.leadInPointCount)
            leadInControlCount = count;
    }
    fill_n(controls.begin() + count, endRepeats, Squad.route[Squad.routeCount - 1]);
    count += endRepeats;
    return {count, leadInControlCount};
}


// `findTargetClearance()` returns the target clearance: the formation clearance where the passage
// fits the formation, else the radius of a circle centered in it, at least the body clearance.
//
//   Cross section at `point`, facing along `tangent`, with right as given by `vecTurnRight()`:
//
//   wall |<---- leftFree ----->o<---- rightFree ----->| wall
//        |<-------------- passageWidth -------------->|
//
//   The circle centered in the passage has the radius `passageWidth / 2` minus a margin.
//
float findTargetClearance(V2 point, V2 tangent, const CurveClearance_ &Clearance) {
    float formationWidth = 2.0f * (Clearance.formationClearance + passageMiddleMarginM);
    float wideWidth = formationWidth + route::freeDistanceStepM;

    V2 direction = vecNormalize(tangent, tuning::lengthSquaredEpsilon,
                                V2{
                                    .x = 1,
                                    .y = 0,
                                });

    V2 right = vecTurnRight(direction);
    V2 left = vecMult(right, -1.0f);
    float limit = fmax(tuning::minFreeProbeM, wideWidth / 2.0f);

    // Free space to the right that alone fits the formation width makes the left ray needless.
    float rightLimit = fmin(wideWidth, limit);
    float rightFree = route::measureFreeDistance(point, right, Clearance.terrainClass, rightLimit);
    float rightClearance = rightFree / 2.0f - passageMiddleMarginM;
    if (rightClearance >= Clearance.formationClearance)
        return Clearance.formationClearance;

    // The left ray measures only what the passage still lacks.
    float leftLimit = fmin(wideWidth - rightFree, limit);
    float leftFree = route::measureFreeDistance(point, left, Clearance.terrainClass, leftLimit);
    float passageWidth = rightFree + leftFree;
    float passageClearance = passageWidth / 2.0f - passageMiddleMarginM;
    float targetClearance =
        clampFloat(passageClearance, Clearance.bodyClearance, Clearance.formationClearance);
    return targetClearance;
}


// `testPositionClearance()` fills `Entry` with the target clearance at a curve position and
// whether the target and body circles are clear.
void testPositionClearance(V2 point,
                           V2 tangent,
                           const CurveClearance_ &Clearance,
                           ClearanceEntry_ &Entry) {

    Entry.targetRadius = findTargetClearance(point, tangent, Clearance);
    Entry.isTargetClear = maps::isCircleClear(point, Entry.targetRadius, Clearance.terrainClass);

    // The body circle fits in the target circle, so that a clear target circle clears both.
    Entry.isBodyClear = Entry.isTargetClear;
    bool mustTestBody = !Entry.isTargetClear && Entry.targetRadius > Clearance.bodyClearance;
    if (mustTestBody)
        Entry.isBodyClear =
            maps::isCircleClear(point, Clearance.bodyClearance, Clearance.terrainClass);
}


// `hashClearanceKey()` hashes the four key words of a curve position.
uint32_t hashClearanceKey(const uint32_t *key) {
    uint32_t pointHash = key[0] * hashing::knuthFactor ^ key[1] * hashMultiplierY;
    uint32_t tangentXHash = key[2] * hashMultiplierTangentX;
    uint32_t tangentYHash = key[3] * hashMultiplierTangentY;
    uint32_t hashValue = pointHash ^ tangentXHash ^ tangentYHash;
    return hashValue;
}


// `findClearanceEntry()` returns the entry of the memo of `Buffers` that holds `key`, or else
// the first stale entry on its probe path, where the key can be inserted.
ClearanceEntry_ *findClearanceEntry(const uint32_t *key, const SmoothingBuffers_ &Buffers) {
    // The top bits of the hash pick the first entry, because they depend on all key bits.
    int mask = (1 << Buffers.memoBits) - 1;
    int index = static_cast<int>(hashClearanceKey(key) >> (hashBits - Buffers.memoBits));

    // The loop ends, because the memo is at most half full and the other entries are stale.
    while (true) {
        ClearanceEntry_ &Entry = Buffers.memoEntries[index];
        bool isStale = Entry.generation != Buffers.memoGeneration;
        if (isStale || memcmp(Entry.key, key, sizeof Entry.key) == 0)
            return &Entry;
        index = (index + 1) & mask;
    }
}


// `growClearanceMemo()` doubles the memo of `Buffers` and inserts the entries of the current
// generation again, as their positions depend on the table size.
void growClearanceMemo(SmoothingBuffers_ &Buffers) {
    const ClearanceEntry_ *OldEntries = Buffers.memoEntries;
    int oldEntryCount = 1 << Buffers.memoBits;
    Buffers.memoBits++;
    Buffers.memoEntries = new ClearanceEntry_[1 << Buffers.memoBits]();

    for (int i = 0; i < oldEntryCount; i++) {
        if (OldEntries[i].generation != Buffers.memoGeneration)
            continue;
        ClearanceEntry_ *NewEntry = findClearanceEntry(OldEntries[i].key, Buffers);
        *NewEntry = OldEntries[i];
    }
    delete[] OldEntries;
}


// `findPositionClearance()` returns the clearance test of a curve position, from the memo of
// `Buffers` or from a new test.
const ClearanceEntry_ *findPositionClearance(V2 point,
                                             V2 tangent,
                                             const CurveClearance_ &Clearance,
                                             SmoothingBuffers_ &Buffers) {

    // The key holds the exact bits, so that a stored test equals a new test of the position.
    uint32_t key[clearanceKeyWords] = {
        bit_cast<uint32_t>(point.x),
        bit_cast<uint32_t>(point.y),
        bit_cast<uint32_t>(tangent.x),
        bit_cast<uint32_t>(tangent.y),
    };
    ClearanceEntry_ *Entry = findClearanceEntry(key, Buffers);
    if (Entry->generation == Buffers.memoGeneration)
        return Entry;

    // Growing moves the entries, so that the stale entry must be looked up in the new table.
    float maxCount = clearanceMemoMaxLoad * (1 << Buffers.memoBits);
    if (Buffers.memoCount + 1 > maxCount) {
        growClearanceMemo(Buffers);
        Entry = findClearanceEntry(key, Buffers);
    }
    Entry->generation = Buffers.memoGeneration;
    copy_n(key, clearanceKeyWords, Entry->key);
    testPositionClearance(point, tangent, Clearance, *Entry);
    Buffers.memoCount++;
    return Entry;
}


// `resetSmoothingBuffers()` allocates the caches and arrays of `Buffers` on first use, and empties
// the clearance memo by raising its generation, so that all entries, zeroed ones too, are stale.
void resetSmoothingBuffers(SmoothingBuffers_ &Buffers) {
    if (Buffers.memoEntries == nullptr) {
        Buffers.memoBits = clearanceMemoStartBits;
        Buffers.memoEntries = new ClearanceEntry_[1 << Buffers.memoBits]();
        Buffers.cosineEntries = new CosineEntry_[cosineCacheSize]();
        Buffers.controls = new V2[controlCapacity];
        Buffers.wideningSteps = new V2[controlCapacity];
        Buffers.controlsBeforeDisplacements = new V2[controlCapacity];
        Buffers.areControlsFrozen = new bool[controlCapacity];
        Buffers.bestCurve = new V2[sim::maxWaypoints];
        Buffers.widenedCurve = new V2[sim::maxWaypoints];
    }
    Buffers.memoGeneration++;
    Buffers.memoCount = 0;
}


// `runDisplacementPass()` samples the curve into `curve` and pushes control points off terrain.
// It returns whether all positions had full clearance, the position count, and body clearance.
tuple<bool, int, bool> runDisplacementPass(span<V2> controls,
                                           const CurveClearance_ &Clearance,
                                           span<V2> curve,
                                           SmoothingBuffers_ &Buffers) {

    // One entry stays free for the route end, which `route::smooth()` appends.
    int maxCurveCount = ssize(curve) - 1;
    bool hasClearance = true;
    bool isCurveClear = true;
    int curveCount = 0;
    for (int i = 0; i <= ssize(controls) - curvePiecePoints; i++) {
        // The chord between the two middle control points sets the position count of the piece.
        //
        //   controls[i] -- [startIndex] ====== [endIndex] -- [i + 3]
        //                             piece runs near here
        //
        int startIndex = i + 1;
        int endIndex = i + 2;
        V2 chord = vecSub(controls[endIndex], controls[startIndex]);
        int count = max(static_cast<int>(ceil(vecLen(chord) / Clearance.positionSpacing)), 1);
        for (int j = 0; j < count && curveCount < maxCurveCount; j++) {
            float fraction = j / static_cast<float>(count);
            auto [point, tangent] = evaluateBspline(controls, i, fraction);
            curve[curveCount] = point;
            curveCount++;

            // The pushed control points already shape the later positions of this pass.
            const ClearanceEntry_ *Test =
                findPositionClearance(point, tangent, Clearance, Buffers);
            if (Test->isTargetClear)
                continue;
            isCurveClear &= Test->isBodyClear;
            hasClearance = false;
            float radius = Test->targetRadius + awaySearchMarginM;
            V2 away = findAwayDirection(point, radius, Clearance.terrainClass);
            float coordinate = startIndex + fraction;
            displaceControlPoints(controls, Clearance, coordinate, away, Buffers.cosineEntries);
        }
    }
    return {hasClearance, curveCount, isCurveClear};
}


// `measurePolygonCurvature()` returns the polygon curvature at `index`, |x' y'' - y' x''| / |r'|^3
// with differences for derivatives, and the second difference, which points into the bend.
//
//                 here
//                 /|\
//                / | \        second difference = (before - here) + (after - here)
//               /  v  \       = 2 * (midpoint of `before` and `after` - `here`)
//         before         after
//
tuple<float, V2> measurePolygonCurvature(span<const V2> controls, int index) {
    V2 fromBefore = vecSub(controls[index - 1], controls[index]);
    V2 fromAfter = vecSub(controls[index + 1], controls[index]);
    V2 secondDifference = vecAdd(fromBefore, fromAfter);
    V2 firstDifference = vecMult(vecSub(controls[index + 1], controls[index - 1]), 0.5f);
    float length = vecLen(firstDifference);
    if (length < route::epsilonM)
        return {0.0f, secondDifference};

    float bend = fabs(vecCross(firstDifference, secondDifference));
    float curvature = bend / (squared(length) * length);
    return {curvature, secondDifference};
}


// `widenBends()` moves the free control points to spread each bend tighter than `maxCurvature`
// over more points, with `steps` as scratch space. It returns whether any point was that tight.
bool widenBends(span<V2> controls,
                float maxCurvature,
                span<const bool> areFrozen,
                span<V2> steps) {

    bool isAnyTight = false;
    int count = ssize(controls);
    int endFreeIndex = count - fixedEndPoints;
    for (int i = 0; i < count; i++) {
        steps[i] = {};
        bool isFixed = i < fixedEndPoints || i >= endFreeIndex;
        if (isFixed || areFrozen[i])
            continue;
        auto [curvature, secondDifference] = measurePolygonCurvature(controls, i);
        if (curvature <= maxCurvature)
            continue;
        isAnyTight = true;

        // Only the curvature past the limit must go, not the whole bend.
        float excessFraction = (curvature - maxCurvature) / curvature;
        steps[i] = vecMult(secondDifference, excessFraction);
    }

    // Gradient step: twice the own target minus the neighbor targets, over the weights 1, -2, 1.
    float moveScale = widenStepFraction / wideningSecondDerivativeGain;
    for (int i = fixedEndPoints; i < endFreeIndex; i++) {
        if (areFrozen[i])
            continue;
        V2 neighborSteps = vecAdd(steps[i - 1], steps[i + 1]);
        V2 change = vecSub(vecMult(steps[i], 2.0f), neighborSteps);
        controls[i] = vecAdd(controls[i], vecMult(change, moveScale));
    }
    return isAnyTight;
}


// `tightenBends()` moves each free control point halfway to its neighbors' midpoint, which
// straightens the curve, and undoes moves that bend too tightly; true when any point moved.
bool tightenBends(span<V2> controls, float maxCurvature, span<const bool> areFrozen) {
    bool hasMoved = false;
    float minMove2 = squared(tightenMinMoveM);
    for (int i = fixedEndPoints; i < ssize(controls) - fixedEndPoints; i++) {
        if (areFrozen[i])
            continue;
        V2 here = controls[i];
        V2 sum = vecAdd(controls[i - 1], controls[i + 1]);
        V2 toMidpoint = vecSub(vecMult(sum, 0.5f), here);
        V2 move = vecMult(toMidpoint, tightenStepFraction);
        if (vecLenSquared(move) < minMove2)
            continue;

        // Moving a point changes the curvature at its two neighbors too.
        float oldCurvatures[3];
        for (int offset = -1; offset <= 1; offset++) {
            int index = i + offset;
            oldCurvatures[offset + 1] = get<0>(measurePolygonCurvature(controls, index));
        }
        controls[i] = vecAdd(here, move);

        // A bend that was already tighter than `maxCurvature` may stay, but not tighten.
        bool isTooTight = false;
        for (int offset = -1; offset <= 1; offset++) {
            int index = i + offset;
            float curvature = get<0>(measurePolygonCurvature(controls, index));
            isTooTight |= curvature > fmax(maxCurvature, oldCurvatures[offset + 1]);
        }
        if (isTooTight)
            controls[i] = here;
        else
            hasMoved = true;
    }
    return hasMoved;
}


// `measureBendExcess()` sums the curvature excess over `maxCurvature` times the step along the
// curve, with each curvature from the circle through positions `stencilPositions` apart.
float measureBendExcess(span<const V2> curve, float maxCurvature, int stencilPositions) {
    float excess = 0;
    for (int i = stencilPositions; i < ssize(curve) - stencilPositions; i++) {
        int beforeIndex = i - stencilPositions;
        int afterIndex = i + stencilPositions;
        V2 beforeToHere = vecSub(curve[i], curve[beforeIndex]);
        V2 hereToAfter = vecSub(curve[afterIndex], curve[i]);
        V2 beforeToAfter = vecSub(curve[afterIndex], curve[beforeIndex]);

        // Circle through three points: curvature = 4 * triangle area / product of the sides.
        float sides = vecLen(beforeToHere) * vecLen(hereToAfter) * vecLen(beforeToAfter);
        if (sides < minSidesProduct)
            continue;
        float curvature = 2.0f * fabs(vecCross(beforeToHere, beforeToAfter)) / sides;
        if (curvature <= maxCurvature)
            continue;

        float step = vecLen(vecSub(curve[i + 1], curve[i]));
        excess += (curvature - maxCurvature) * step;
    }
    return excess;
}


// `countCrampedPositions()` returns how many inner curve positions lack the target clearance,
// and whether all of them have body clearance.
tuple<int, bool> countCrampedPositions(span<const V2> curve,
                                       const CurveClearance_ &Clearance,
                                       SmoothingBuffers_ &Buffers) {

    int count = 0;
    bool isBodyClear = true;
    for (int i = 1; i < ssize(curve) - 1; i++) {
        V2 tangent = vecSub(curve[i + 1], curve[i - 1]);
        const ClearanceEntry_ *Test = findPositionClearance(curve[i], tangent, Clearance, Buffers);
        isBodyClear &= Test->isBodyClear;
        if (!Test->isTargetClear)
            count++;
    }
    return {count, isBodyClear};
}


// `isHairpinCurve()` tests whether `curve` of a rerouting squad is more than
// `rerouteMaxLengthFactor` times as long as its polyline route of length `routeLength`.
bool isHairpinCurve(const sim::Squad_ &Squad, float routeLength, span<const V2> curve) {
    // Beside a parked squad, displacement can bend the start of a reroute into a hairpin.
    if (!Squad.isRerouting)
        return false;

    float maxLength = rerouteMaxLengthFactor * routeLength;
    float length = segment::measureTotalLength(curve);
    bool isHairpin = length > maxLength;
    return isHairpin;
}


// `displaceCurve()` runs displacement passes on `controls`, with the curve sampled into
// `Buffers.bestCurve`, and returns its position count and whether all bodies have clearance.
tuple<int, bool> displaceCurve(span<V2> controls,
                               const CurveClearance_ &Clearance,
                               SmoothingBuffers_ &Buffers) {

    span curve(Buffers.bestCurve, sim::maxWaypoints);
    for (int i = 1;; i++) {
        auto [hasClearance, curveCount, isCurveClear] =
            runDisplacementPass(controls, Clearance, curve, Buffers);

        // A body that is still blocked after `bodyPatienceIterations` rarely gets clear later.
        bool isHopeless = i >= bodyPatienceIterations && !isCurveClear;
        if (hasClearance || isHopeless || i >= smoothingIterations)
            return {curveCount, isCurveClear};
    }
}


// `isBetterCurve()` tests whether a widened curve beats the best one: by a lower bend excess, or
// by the same excess and a clearly shorter length.
bool isBetterCurve(float excess, float length, float bestExcess, float bestLength) {
    if (excess < bestExcess)
        return true;

    bool isShorter = length < bestLength - tightenMinGainM;
    bool isBetter = excess <= bestExcess && isShorter;
    return isBetter;
}


// `widenCurve()` widens and tightens the bends of `controls`, restores clearance after each pass,
// stores each better curve in `Buffers.bestCurve`, and returns the position count of the best one.
int widenCurve(span<V2> controls,
               int leadInControlCount,
               int curveCount,
               float maxCurvature,
               const CurveClearance_ &Clearance,
               SmoothingBuffers_ &Buffers) {

    // A widened curve must beat the displaced curve and keep its count of cramped positions.
    span displacedCurve(Buffers.bestCurve, curveCount);
    int stencilPositions = Clearance.bendStencilPositions;
    float bestExcess = measureBendExcess(displacedCurve, maxCurvature, stencilPositions);
    float bestLength = segment::measureTotalLength(displacedCurve);
    int maxCrampedCount = get<0>(countCrampedPositions(displacedCurve, Clearance, Buffers));

    // Widening the lead-in arc would turn the route start away from the motion of the squad.
    int controlCount = ssize(controls);
    span areFrozen(Buffers.areControlsFrozen, controlCount);
    ranges::fill(areFrozen, false);
    fill_n(Buffers.areControlsFrozen, leadInControlCount, true);

    span wideningSteps(Buffers.wideningSteps, controlCapacity);
    bool isWidening = true;
    int bestIterationIndex = noBestIteration;
    for (int i = 0;; i++) {
        // Later passes skip the widening, so that displacement can restore the full clearance.
        bool mayWiden = isWidening && i < widenIterations;
        isWidening = false;
        if (mayWiden) {
            // Tightening keeps bends below a lower limit than widening, so that it cannot undo it.
            float tightCurvature = tightenCurvatureFraction * maxCurvature;
            isWidening = widenBends(controls, maxCurvature, areFrozen, wideningSteps);
            isWidening |= tightenBends(controls, tightCurvature, areFrozen);
        }

        // Moved points stay frozen. TODO: confirm that widening would push them back to terrain.
        copy_n(Buffers.controls, controlCount, Buffers.controlsBeforeDisplacements);
        auto [hasWidenedClearance, widenedCount, isWidenedClear] = runDisplacementPass(
            controls, Clearance, span(Buffers.widenedCurve, sim::maxWaypoints), Buffers);
        for (int j = 0; j < controlCount; j++) {
            V2 displacement = vecSub(controls[j], Buffers.controlsBeforeDisplacements[j]);
            if (vecLenSquared(displacement) > 0)
                areFrozen[j] = true;
        }

        // A better curve must keep body clearance everywhere and lose no target clearance.
        span widenedCurve(Buffers.widenedCurve, widenedCount);
        float excess = measureBendExcess(widenedCurve, maxCurvature, stencilPositions);
        float length = segment::measureTotalLength(widenedCurve);
        if (isBetterCurve(excess, length, bestExcess, bestLength)) {
            auto [crampedCount, isBodyClear] =
                countCrampedPositions(widenedCurve, Clearance, Buffers);
            if (isBodyClear && crampedCount <= maxCrampedCount) {
                bestExcess = excess;
                bestLength = length;
                copy_n(Buffers.widenedCurve, widenedCount, Buffers.bestCurve);
                curveCount = widenedCount;
                bestIterationIndex = i;
            }
        }
        bool hasEnded = !isWidening && hasWidenedClearance;
        bool isStale = i - bestIterationIndex >= widenPatienceIterations;
        bool isOutOfIterations = i + 1 >= widenIterations + smoothingIterations;
        if (hasEnded || isStale || isOutOfIterations)
            return curveCount;
    }
}

}        // --------------------- END namespace ---------------------


// `route::smooth()` places the control points, moves them away from terrain, then widens the
// tight bends. A curve that lacks body clearance or has a hairpin does not replace the route.
void route::smooth(sim::Squad_ &Squad,
                   float maxRadius,
                   float halfWidth,
                   float fullSpeedMinRadius,
                   int terrainClass) {

    resetSmoothingBuffers(SmoothingBuffers);
    float totalLength = segment::measureTotalLength(span(Squad.route, Squad.routeCount));

    // Longer routes get wider spacings, so that the arrays hold the whole curve.
    float lengthScale = fmax(1.0f, totalLength / maxFullRouteM);
    float controlSpacing = controlSpacingM * lengthScale;
    float positionSpacing = curvePositionSpacingM * lengthScale;
    span allControls(SmoothingBuffers.controls, controlCapacity);
    auto [controlCount, leadInControlCount] = putControlPoints(Squad, controlSpacing, allControls);

    CurveClearance_ Clearance = CurveClearance_{
        .positionSpacing = positionSpacing,
        .bodyClearance = maxRadius + bodyMarginM,
        .formationClearance = halfWidth + maxRadius + tuning::laneMarginM,
        .terrainClass = terrainClass,
        .displacementSpread = segment::countSpacings(displacementSpreadM, controlSpacing),
        .displacementFadePoints = displacementFadeM / controlSpacing,
        .bendStencilPositions = segment::countSpacings(bendStencilM, positionSpacing),
    };

    span controls(SmoothingBuffers.controls, controlCount);
    auto [curveCount, isCurveClear] = displaceCurve(controls, Clearance, SmoothingBuffers);
    if (!isCurveClear)
        return;

    // The route runs through the formation middle, so that its inner edge keeps the full speed.
    float turnRadius = fullSpeedMinRadius + halfWidth;
    float maxCurvature = 1.0f / turnRadius;
    int bestCount = widenCurve(controls, leadInControlCount, curveCount, maxCurvature, Clearance,
                               SmoothingBuffers);

    // The sampled positions stop short of the curve end; the exact route end closes the curve.
    SmoothingBuffers.bestCurve[bestCount] = Squad.route[Squad.routeCount - 1];
    bestCount++;
    span bestCurve(SmoothingBuffers.bestCurve, bestCount);
    if (isHairpinCurve(Squad, totalLength, bestCurve))
        return;
    copy_n(SmoothingBuffers.bestCurve, bestCount, Squad.route);
    Squad.routeCount = bestCount;
}
