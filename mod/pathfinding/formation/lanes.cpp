#include <array>
#include <cstdlib>
#include <span>

#include "sim.h"
#include "formation.h"
#include "route.h"
#include "tuning.h"
#include "segment.h"

using namespace std;

// Lanes place each formation slot beside the route. At cross sections spaced evenly along the
// route, a linear map turns the x coordinate of a slot (its sideways offset in the formation) into
// the x coordinate of its lane (the sideways offset from the route). The map shifts and squeezes
// the lanes to keep units clear of obstacles beside the route. Positive x coordinates point to the
// right of the formation direction, as returned by `vecTurnRight`.
//
//   slots:      o       o       o           x coordinates: -4, 0, +4
//                \      |      /            lane coordinate = slot coordinate * scale + offset
//   lanes:   ###| o     o     o  |###       here scale = 0.75, offset = 0
//               |       +        |          x coordinates: -3, 0, +3
//
//   One cross section seen from behind the squad, with the formation direction into the page.
//   `+` is the route point, at x coordinate 0, and `###` is an obstacle.

namespace {

constexpr float maxFullLaneM = 8000.0f;           // longest route at `form::laneStepM` spacing
constexpr int maxLaneCrossSections = 4096;        // per squad; 8 km / 2 m = 4000 fit
constexpr float laneClampMarginM = 0.5f;          // least gap from unit edge to obstacle
constexpr float maxRangeSlope = 0.3f;             // largest sideways range change per route meter
constexpr float sameLaneM = 0.5f;                 // slots at most this far apart share a lane
constexpr float freeWindowM = 4.0f;               // reach of the minimum over free distances
constexpr float bellReachM = 40.0f;               // reach of each offset in the smoothing
constexpr float averageWindowM = 6.0f;            // reach of the moving average
constexpr float columnWindowM = 8.0f;             // reach of the "wide enough" test
constexpr int foldIterations = 3;                 // passes over all cross-section pairs
constexpr int foldAttempts = 12;                  // shrink steps per pair; 0.8^12 is about 0.07
constexpr float foldShrinkFactor = 0.8f;          // scale and offset factor per shrink step
// Least forward lane step, as a fraction of the lane spacing.
constexpr float minForwardStepFraction = 0.25f;

// Route geometry at one cross section.
struct RouteCrossSection_ {
    V2 point;          // route point
    V2 forward;        // formation direction
    V2 right;          // direction to the right of `forward`
};

// Range of the x coordinates of the slots of a squad, and the smallest scale for its lanes.
struct SlotSpread_ {
    float minX;            // smallest x coordinate of a slot
    float maxX;            // largest x coordinate of a slot
    float minScale;        // smallest lane scale, at most 1
};

// Cross sections of all squads, `maxLaneCrossSections` per squad, in squad order.
constinit form::LaneCrossSection_ *LaneCrossSections = nullptr;


// `getLaneSpacing` returns the cross-section spacing of the squad route, wider on routes longer
// than `maxFullLaneM`, so that the cross sections of a route fit in the `maxLaneCrossSections`
// reserved for the squad.
float getLaneSpacing(const sim::Squad_ &Squad) {
    float lengthScale = fmax(1.0f, Squad.routeLength / maxFullLaneM);
    float spacing = form::laneStepM * lengthScale;
    return spacing;
}


// `getSquadCrossSections` returns the first cross section in the block of the squad, among the
// cross sections of all squads, `CrossSections`.
form::LaneCrossSection_ *getSquadCrossSections(form::LaneCrossSection_ *CrossSections,
                                               const sim::Squad_ &Squad) {

    int firstIndex = Squad.index * maxLaneCrossSections;
    form::LaneCrossSection_ *SquadCrossSections = &CrossSections[firstIndex];
    return SquadCrossSections;
}


// `smoothLaneMaps` spreads each shift of the lanes or the column middle over `bellReachM` with a
// bell-shaped weight, so that lanes shift gradually around a narrow spot instead of jumping.
void smoothLaneMaps(span<form::LaneCrossSection_> RawCrossSections,
                    span<const float> minOuterX,
                    span<const float> maxOuterX,
                    float minSlotX,
                    float maxSlotX,
                    float laneSpacing) {

    int count = ssize(RawCrossSections);

    // TODO: confirm that these 32 KB are static to keep them off the stack of the game thread.
    static float smoothedOffsets[maxLaneCrossSections];
    static float smoothedMiddles[maxLaneCrossSections];

    // Spacings of at least `form::laneStepM` limit `reach` to `maxReach`.
    constexpr int maxReach = static_cast<int>(bellReachM / form::laneStepM);
    static_assert(maxReach * form::laneStepM == bellReachM);
    int reach = segment::countSpacings(bellReachM, laneSpacing);
    array<float, 2 * maxReach + 1> weights;
    for (int i = -reach; i <= reach; i++) {
        float angle = pi * i / reach;
        weights[i + reach] = 0.5f * (1 + cos(angle));
    }
    // Largest shifts each way are summed, so that nearby opposite shifts do not hide each other.
    for (int i = 0; i < count; i++) {
        float rightOffset = 0;
        float leftOffset = 0;
        float rightMiddle = 0;
        float leftMiddle = 0;
        for (int j = max(0, i - reach); j <= min(count - 1, i + reach); j++) {
            int relativeIndex = j - i;
            float weight = weights[relativeIndex + reach];
            float offset = RawCrossSections[j].offset * weight;
            float middle = RawCrossSections[j].middleX * weight;
            rightOffset = fmax(rightOffset, offset);
            leftOffset = fmin(leftOffset, offset);
            rightMiddle = fmax(rightMiddle, middle);
            leftMiddle = fmin(leftMiddle, middle);
        }
        smoothedOffsets[i] = rightOffset + leftOffset;
        smoothedMiddles[i] = rightMiddle + leftMiddle;
    }
    // Where the outer range is empty, no clamp fits, and the raw values are used.
    for (int i = 0; i < count; i++) {
        float minOffset = minOuterX[i] - minSlotX * RawCrossSections[i].scale;
        float maxOffset = maxOuterX[i] - maxSlotX * RawCrossSections[i].scale;
        if (minOffset <= maxOffset)
            RawCrossSections[i].offset = clampFloat(smoothedOffsets[i], minOffset, maxOffset);
        if (minOuterX[i] <= maxOuterX[i]) {
            RawCrossSections[i].middleX =
                clampFloat(smoothedMiddles[i], minOuterX[i], maxOuterX[i]);
        }
    }
}


// `getLaneStep` returns how far the lane of `slotX` moves forward, along the formation
// direction at the first cross section, from one cross section of the pair to the next.
float getLaneStep(span<const RouteCrossSection_> RoutePair,
                  span<const form::LaneCrossSection_> CrossSectionPair,
                  float slotX) {

    float x = slotX * CrossSectionPair[0].scale + CrossSectionPair[0].offset;
    float xNext = slotX * CrossSectionPair[1].scale + CrossSectionPair[1].offset;
    V2 point = vecAdd(RoutePair[0].point, vecMult(RoutePair[0].right, x));
    V2 pointNext = vecAdd(RoutePair[1].point, vecMult(RoutePair[1].right, xNext));
    V2 step = vecSub(pointNext, point);
    float forwardStep = vecDot(step, RoutePair[0].forward);
    return forwardStep;
}


// `unfoldCrossSectionPair` pulls the lanes of two neighboring cross sections toward the route
// until both outer lanes move forward by at least `minForwardStepFraction` of the spacing.
void unfoldCrossSectionPair(span<const RouteCrossSection_> RoutePair,
                            span<form::LaneCrossSection_> CrossSectionPair,
                            float minSlotX,
                            float maxSlotX,
                            float laneSpacing) {

    float minStep = minForwardStepFraction * laneSpacing;
    float edgesSlotX[2] = {minSlotX, maxSlotX};

    // On the inside of a tight bend, a lane far from the route can move backward ("fold").
    for (int i = 0; i < foldAttempts; i++) {
        float minEdgeStep = tuning::largeValue;
        for (float slotX : edgesSlotX) {
            float edgeStep = getLaneStep(RoutePair, CrossSectionPair, slotX);
            minEdgeStep = fmin(minEdgeStep, edgeStep);
        }
        if (minEdgeStep >= minStep)
            return;

        // Scaling scale and offset alike pulls every lane of the pair toward the route.
        for (form::LaneCrossSection_ &CrossSection : CrossSectionPair) {
            CrossSection.scale *= foldShrinkFactor;
            CrossSection.offset *= foldShrinkFactor;
        }
    }
}


// `narrowToNeighborRange` narrows the outer range at `crossSectionIndex` to the range at
// `neighborIndex`, widened by `maxChange` on each side.
void narrowToNeighborRange(span<float> minOuterX,
                           span<float> maxOuterX,
                           int crossSectionIndex,
                           int neighborIndex,
                           float maxChange) {

    float widenedMinX = minOuterX[neighborIndex] - maxChange;
    float widenedMaxX = maxOuterX[neighborIndex] + maxChange;
    minOuterX[crossSectionIndex] = fmax(minOuterX[crossSectionIndex], widenedMinX);
    maxOuterX[crossSectionIndex] = fmin(maxOuterX[crossSectionIndex], widenedMaxX);
}


// `measureSlotSpread` returns the range of the x coordinates of the slots and the smallest lane
// scale (at most 1), which squeezes the narrowest gap to twice `maxRadius` plus `squeezedGapM`.
SlotSpread_ measureSlotSpread(const sim::Squad_ &Squad, float maxRadius) {
    // Slots at most `sameLaneM` apart sideways stand one behind the other and form no gap.
    int firstIndex = Squad.firstUnitIndex;
    int endIndex = firstIndex + Squad.unitCount;
    float minX = tuning::largeValue;
    float maxX = -tuning::largeValue;
    float minGap = tuning::largeValue;
    for (int i = firstIndex; i < endIndex; i++) {
        minX = fmin(minX, sim::Units[i].slotOffset.x);
        maxX = fmax(maxX, sim::Units[i].slotOffset.x);
        for (int j = i + 1; j < endIndex; j++) {
            float gap = fabs(sim::Units[i].slotOffset.x - sim::Units[j].slotOffset.x);
            if (gap > sameLaneM)
                minGap = fmin(minGap, gap);
        }
    }
    // A squad in a single lane has no gap to squeeze, so that its scale is 1.
    float minScale = 1;
    if (minGap < tuning::largeValue) {
        float gapM = tuning::getForType(*Squad.unitType).squeezedGapM;
        float squeezedGap = 2 * maxRadius + gapM;
        minScale = fmin(1.0f, squeezedGap / minGap);
    }
    return SlotSpread_{
        .minX = minX,
        .maxX = maxX,
        .minScale = minScale,
    };
}


// `getFreeDistanceLimit` returns the longest free distance to measure beside the route:
// at least `tuning::minFreeProbeM`, and enough for the outermost slot of a wide formation.
float getFreeDistanceLimit(const SlotSpread_ &Spread, float maxRadius) {
    float outerX = fmax(-Spread.minX, Spread.maxX);
    float neededDistance = outerX + maxRadius + tuning::laneMarginM;
    float limit = fmax(tuning::minFreeProbeM, neededDistance);
    return limit;
}


// `sampleRouteCrossSections` fills the route point and directions of each cross section,
// and measures the free distance to its left and right, up to `maxDistance`.
void sampleRouteCrossSections(const sim::Squad_ &Squad,
                              float laneSpacing,
                              float maxDistance,
                              span<RouteCrossSection_> RouteCrossSections,
                              span<float> leftFreeDist,
                              span<float> rightFreeDist) {

    int terrainClass = sim::Units[Squad.firstUnitIndex].type->terrainClass;
    for (int i = 0; i < ssize(RouteCrossSections); i++) {
        float distance = i * laneSpacing;
        tie(RouteCrossSections[i].forward, RouteCrossSections[i].point) =
            route::getFormationDirection(Squad, distance);
        RouteCrossSections[i].right = vecTurnRight(RouteCrossSections[i].forward);
        V2 left = vecMult(RouteCrossSections[i].right, -1.0f);

        rightFreeDist[i] = route::measureFreeDistance(
            RouteCrossSections[i].point, RouteCrossSections[i].right, terrainClass, maxDistance);
        leftFreeDist[i] = route::measureFreeDistance(RouteCrossSections[i].point, left,
                                                     terrainClass, maxDistance);
    }
}


// `findOuterRanges` sets the outer range of each cross section: the x coordinates at which the
// centers of the outermost units stay `tuning::laneMarginM` clear of obstacles.
void findOuterRanges(int window,
                     float maxRadius,
                     float maxDistance,
                     span<const float> leftFreeDist,
                     span<const float> rightFreeDist,
                     span<float> minOuterX,
                     span<float> maxOuterX) {

    int count = ssize(leftFreeDist);
    for (int i = 0; i < count; i++) {
        // The minimum over nearby cross sections narrows the range around a narrow spot too.
        float minLeftDist = maxDistance;
        float minRightDist = maxDistance;
        for (int j = max(0, i - window); j <= min(count - 1, i + window); j++) {
            minLeftDist = fmin(minLeftDist, leftFreeDist[j]);
            minRightDist = fmin(minRightDist, rightFreeDist[j]);
        }
        minOuterX[i] = -minLeftDist + maxRadius + tuning::laneMarginM;
        maxOuterX[i] = minRightDist - maxRadius - tuning::laneMarginM;
    }
}


// `limitRangeChanges` narrows the outer ranges until neither edge moves sideways more than
// `maxRangeSlope` per meter of route, so that the lanes shift gradually toward a narrow spot.
void limitRangeChanges(float laneSpacing, span<float> minOuterX, span<float> maxOuterX) {
    int count = ssize(minOuterX);
    float maxChange = maxRangeSlope * laneSpacing;

    // A forward and a backward pass carry each narrowing both ahead and behind.
    for (int i = 1; i < count; i++) {
        narrowToNeighborRange(minOuterX, maxOuterX, i, i - 1, maxChange);
    }
    for (int i = count - 2; i >= 0; i--) {
        narrowToNeighborRange(minOuterX, maxOuterX, i, i + 1, maxChange);
    }
}


// `getLaneSqueeze` returns the lane scale that fits slots spread `span` wide into an outer range
// `width` wide: 1 or more where they fit unsqueezed, 0 where `width` is negative.
float getLaneSqueeze(float span, float width) {
    // A single-lane formation (zero `span`) needs no squeeze.
    float squeeze = 1;
    if (span > 0)
        squeeze = fmax(0.0f, width) / span;
    return squeeze;
}


// `fitRawCrossSections` fits the lane map and the column middle of each cross section to its
// outer range alone, before any smoothing.
void fitRawCrossSections(const SlotSpread_ &Spread,
                         span<const float> minOuterX,
                         span<const float> maxOuterX,
                         span<const float> leftFreeDist,
                         span<const float> rightFreeDist,
                         span<form::LaneCrossSection_> RawCrossSections) {

    float center = (Spread.minX + Spread.maxX) / 2;
    float span = Spread.maxX - Spread.minX;
    for (int i = 0; i < ssize(RawCrossSections); i++) {
        float width = maxOuterX[i] - minOuterX[i];

        // The column middle is the range center, or the free passage middle where no unit fits.
        if (minOuterX[i] <= maxOuterX[i])
            RawCrossSections[i].middleX = (minOuterX[i] + maxOuterX[i]) / 2;
        else
            RawCrossSections[i].middleX = (rightFreeDist[i] - leftFreeDist[i]) / 2;

        // A formation that fits is moved by the offset nearest 0 that puts all slots in range.
        if (span <= width) {
            float minOffset = minOuterX[i] - Spread.minX;
            float maxOffset = maxOuterX[i] - Spread.maxX;
            RawCrossSections[i].scale = 1;
            RawCrossSections[i].offset = fmax(minOffset, fmin(0.0f, maxOffset));
            RawCrossSections[i].isWideEnough = true;
        } else {
            // Below `minScale`, the lanes would be too close together, so that a column is needed.
            float squeeze = getLaneSqueeze(span, width);
            RawCrossSections[i].isWideEnough = squeeze >= Spread.minScale;
            RawCrossSections[i].scale = fmax(squeeze, Spread.minScale);
            RawCrossSections[i].offset =
                RawCrossSections[i].middleX - center * RawCrossSections[i].scale;
        }
    }
}


// `averageCrossSections` stores the final cross sections of the squad, averaged over the raw ones
// within `averageWindow`; each is wide enough only if every raw one within `columnWindow` is.
void averageCrossSections(span<const form::LaneCrossSection_> RawCrossSections,
                          int averageWindow,
                          int columnWindow,
                          float maxRadius,
                          span<const float> leftFreeDist,
                          span<const float> rightFreeDist,
                          span<form::LaneCrossSection_> SquadCrossSections) {

    int count = ssize(RawCrossSections);
    for (int i = 0; i < count; i++) {
        float scaleSum = 0;
        float offsetSum = 0;
        float middleSum = 0;
        int averagedCount = 0;        // at least 1 at the end: cross section `i` itself
        bool isWideEnough = true;
        for (int j = max(0, i - columnWindow); j <= min(count - 1, i + columnWindow); j++) {
            isWideEnough &= RawCrossSections[j].isWideEnough;
            if (abs(j - i) > averageWindow)
                continue;

            scaleSum += RawCrossSections[j].scale;
            offsetSum += RawCrossSections[j].offset;
            middleSum += RawCrossSections[j].middleX;
            averagedCount++;
        }
        // Clamp ranges come from cross section `i` alone, with the smaller `laneClampMarginM`.
        float minX = -leftFreeDist[i] + maxRadius + laneClampMarginM;
        float maxX = rightFreeDist[i] - maxRadius - laneClampMarginM;
        SquadCrossSections[i] = form::LaneCrossSection_{
            .scale = scaleSum / averagedCount,
            .offset = offsetSum / averagedCount,
            .middleX = middleSum / averagedCount,
            .minX = minX,
            .maxX = maxX,
            .isWideEnough = isWideEnough,
        };
    }
}

}        // --------------------- END namespace ---------------------


// `form::allocateLanes` allocates `maxLaneCrossSections` cross sections per squad.
void form::allocateLanes() {
    int count = sim::maxSquads * maxLaneCrossSections;
    LaneCrossSections = new form::LaneCrossSection_[count];
}


// `form::setUpLanes` measures the free space beside the squad route, fits the lane map at each
// cross section, then smooths, averages, and unfolds the lanes along the route.
void form::setUpLanes(sim::Squad_ &Squad, float maxRadius) {
    SlotSpread_ Spread = measureSlotSpread(Squad, maxRadius);
    float spacing = getLaneSpacing(Squad);
    int freeWindow = segment::countSpacings(freeWindowM, spacing);
    int averageWindow = segment::countSpacings(averageWindowM, spacing);
    int columnWindow = segment::countSpacings(columnWindowM, spacing);

    // One cross section lies at or past the route end; `getLaneSpacing` limits the count to 4002.
    int count = static_cast<int>(Squad.routeLength / spacing) + 2;
    Squad.crossSectionCount = count;

    // Static to keep 260 KB off the stack of the game thread, the only thread that runs this.
    static float leftFreeBuffer[maxLaneCrossSections];
    static float rightFreeBuffer[maxLaneCrossSections];
    static float minOuterBuffer[maxLaneCrossSections];
    static float maxOuterBuffer[maxLaneCrossSections];
    static RouteCrossSection_ RouteBuffer[maxLaneCrossSections];
    static form::LaneCrossSection_ RawBuffer[maxLaneCrossSections];

    span leftFreeDist(leftFreeBuffer, count);
    span rightFreeDist(rightFreeBuffer, count);
    span minOuterX(minOuterBuffer, count);
    span maxOuterX(maxOuterBuffer, count);
    span RouteCrossSections(RouteBuffer, count);
    float maxDistance = getFreeDistanceLimit(Spread, maxRadius);
    sampleRouteCrossSections(Squad, spacing, maxDistance, RouteCrossSections, leftFreeDist,
                             rightFreeDist);
    findOuterRanges(freeWindow, maxRadius, maxDistance, leftFreeDist, rightFreeDist, minOuterX,
                    maxOuterX);
    limitRangeChanges(spacing, minOuterX, maxOuterX);

    span RawCrossSections(RawBuffer, count);
    fitRawCrossSections(Spread, minOuterX, maxOuterX, leftFreeDist, rightFreeDist,
                        RawCrossSections);
    if (switches::IsSmoothRouteOn) {
        smoothLaneMaps(RawCrossSections, minOuterX, maxOuterX, Spread.minX, Spread.maxX, spacing);
    }
    form::LaneCrossSection_ *SquadBuffer = getSquadCrossSections(LaneCrossSections, Squad);
    span SquadCrossSections(SquadBuffer, count);
    averageCrossSections(RawCrossSections, averageWindow, columnWindow, maxRadius, leftFreeDist,
                         rightFreeDist, SquadCrossSections);

    // The passes repeat because a shrink of one pair can fold the previous pair again.
    for (int i = 0; i < foldIterations; i++) {
        for (int j = 0; j + 1 < count; j++) {
            unfoldCrossSectionPair(RouteCrossSections.subspan(j, 2),
                                   SquadCrossSections.subspan(j, 2), Spread.minX, Spread.maxX,
                                   spacing);
        }
    }
}


// `form::getLaneCrossSection` returns the cross section at route `distance`, interpolated between
// its two neighbors. Distances outside the route use the first or the final cross section.
form::LaneCrossSection_ form::getLaneCrossSection(const sim::Squad_ &Squad, float distance) {
    const form::LaneCrossSection_ *CrossSections = getSquadCrossSections(LaneCrossSections, Squad);
    int count = Squad.crossSectionCount;
    float lastIndex = count - 1;
    float belowLast = fmin(lastIndex, distance / getLaneSpacing(Squad));
    float fractionalIndex = fmax(0.0f, belowLast);
    int index = static_cast<int>(fractionalIndex);
    int nextIndex = index + 1;
    if (nextIndex >= count)
        nextIndex = index;
    float fraction = fractionalIndex - index;

    float scaleChange = CrossSections[nextIndex].scale - CrossSections[index].scale;
    float offsetChange = CrossSections[nextIndex].offset - CrossSections[index].offset;
    float middleChange = CrossSections[nextIndex].middleX - CrossSections[index].middleX;
    float minXChange = CrossSections[nextIndex].minX - CrossSections[index].minX;
    float maxXChange = CrossSections[nextIndex].maxX - CrossSections[index].maxX;
    float scale = CrossSections[index].scale + scaleChange * fraction;
    float offset = CrossSections[index].offset + offsetChange * fraction;
    float middle = CrossSections[index].middleX + middleChange * fraction;
    float minX = CrossSections[index].minX + minXChange * fraction;
    float maxX = CrossSections[index].maxX + maxXChange * fraction;

    // A yes/no value cannot be interpolated; it comes from the nearer cross section.
    int nearerIndex = fraction < 0.5f ? index : nextIndex;
    bool isWideEnough = CrossSections[nearerIndex].isWideEnough;
    return form::LaneCrossSection_{
        .scale = scale,
        .offset = offset,
        .middleX = middle,
        .minX = minX,
        .maxX = maxX,
        .isWideEnough = isWideEnough,
    };
}


// `form::doLanesFit` tests whether the formation is wide enough at every cross-section
// spacing from `fromDistance` to `toDistance` along the route.
bool form::doLanesFit(const sim::Squad_ &Squad, float fromDistance, float toDistance) {
    float spacing = getLaneSpacing(Squad);
    int lastStepIndex = static_cast<int>(floor((toDistance - fromDistance) / spacing));
    for (int i = 0; i <= lastStepIndex; i++) {
        float distance = fromDistance + i * spacing;
        if (!form::getLaneCrossSection(Squad, distance).isWideEnough)
            return false;
    }
    return true;
}


// `form::isWideEnough` runs the "wide enough" test of `fitRawCrossSections` at a single cross
// section through `point`, without set-up lanes, so that a trial route can be tested first.
//
//   ###|<-- leftFreeDist --->+<-- rightFreeDist --->|###
//      |<- r + m ->|                    |<- r + m ->|
//                minX                 maxX
//                  |<--- outer range -->|
//
//   Cross section seen from behind the squad, with `forward` into the page. `+` is `point`,
//   `###` an obstacle, `r` the largest unit radius, and `m` the margin `tuning::laneMarginM`.
//   The outer range holds the centers of the outermost units.
//
bool form::isWideEnough(const sim::Squad_ &Squad, V2 point, V2 forward) {
    // The largest unit radius is measured here; `form::setUpLanes` gets it from its caller.
    float maxRadius = 0;
    for (int i = Squad.firstUnitIndex; i < Squad.firstUnitIndex + Squad.unitCount; i++) {
        maxRadius = fmax(maxRadius, sim::Units[i].type->radius);
    }
    SlotSpread_ Spread = measureSlotSpread(Squad, maxRadius);
    float maxDistance = getFreeDistanceLimit(Spread, maxRadius);
    int terrainClass = sim::Units[Squad.firstUnitIndex].type->terrainClass;

    // This point alone: no `freeWindowM` minimum, `maxRangeSlope` limit, or `columnWindowM` test.
    V2 right = vecTurnRight(forward);
    V2 left = vecMult(right, -1.0f);
    float rightFreeDist = route::measureFreeDistance(point, right, terrainClass, maxDistance);
    float leftFreeDist = route::measureFreeDistance(point, left, terrainClass, maxDistance);
    float minX = -leftFreeDist + maxRadius + tuning::laneMarginM;
    float maxX = rightFreeDist - maxRadius - tuning::laneMarginM;

    // The outer range must hold the slots, squeezed by no less than `minScale`.
    float span = Spread.maxX - Spread.minX;
    bool doSlotsFit = getLaneSqueeze(span, maxX - minX) >= Spread.minScale;
    return doSlotsFit;
}


// `form::getLanePoint` returns the map point of the `Unit` lane at route `distance`, the column
// middle in a column, or the route point with `switches::IsSmoothDrivingOn` off.
V2 form::getLanePoint(const sim::Squad_ &Squad, const sim::Unit_ &Unit, float distance) {
    V2 point = route::getExtendedPoint(Squad, distance);
    if (!switches::IsSmoothDrivingOn)
        return point;

    form::LaneCrossSection_ CrossSection = form::getLaneCrossSection(Squad, distance);
    float x;
    if (Squad.isInColumn)
        x = CrossSection.middleX;
    else
        x = Unit.slotOffset.x * CrossSection.scale + CrossSection.offset;

    // Where the clamp range is empty, its middle is equally far from both obstacles.
    if (CrossSection.minX > CrossSection.maxX)
        x = (CrossSection.minX + CrossSection.maxX) / 2;
    else
        x = clampFloat(x, CrossSection.minX, CrossSection.maxX);

    V2 forward = get<0>(route::getFormationDirection(Squad, distance));
    V2 right = vecTurnRight(forward);
    V2 lanePoint = vecAdd(point, vecMult(right, x));
    return lanePoint;
}
