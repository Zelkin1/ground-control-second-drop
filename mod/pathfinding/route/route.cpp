// This file computes the route geometry for formations: points and directions along the squad
// route, and free distances beside it. It also shortens the route found by the path search and
// fits its start to the squad.

#include <algorithm>
#include <span>

#include "sim.h"
#include "grid.h"
#include "route.h"
#include "mover_steps.h"
#include "maps.h"
#include "tuning.h"
#include "segment.h"

using namespace std;

namespace {

constexpr float minChordLengthSquared = 1.0f;           // shorter chords give no direction
constexpr double cellSkipMarginM = 0.01;                // taken off each side of a skipped cell
constexpr int cornerCutSteps = 6;                       // bisection to 1/64 of a segment
constexpr int centeredSearchBudget = 500;               // node expansions per search direction
constexpr int centeredSearchToleranceM = 0;             // the search must reach the destination
constexpr float centeredRouteMinGainM = 10.0f;          // smallest saving that replaces the route
constexpr float formationDirectionSpanM = 10.0f;        // from the point to each chord end
constexpr float leadInStepRad = pi / 4;                 // largest turn between lead-in points
constexpr float leadInMinSweepRad = 0.2f;               // smaller turns get no lead-in arc
constexpr float fullTurnToleranceRad = 1e-3f;           // float error of a sweep of 0, wrapped
constexpr int leadInMaxPoints = 8;                      // a full turn in steps of `leadInStepRad`

// `limitToCellAxis` narrows the interval of ray distances from `fromDist` to `toDist` to where the
// ray stays in cell `cell` on one axis; `step` is the axis part of the unit ray direction.
void limitToCellAxis(float start,
                     float step,
                     double inverseStep,        // 1 / `step`, unused when `step` is 0
                     int cell,
                     double &fromDist,
                     double &toDist) {

    // Without the margin, a probe on the cell border could round into the next, untested cell.
    double lowSide = cell * static_cast<double>(gc::cellSideM) + cellSkipMarginM;
    double highSide = (cell + 1) * static_cast<double>(gc::cellSideM) - cellSkipMarginM;

    // A ray at a right angle to the axis is in the cell always or never; -1 empties the interval.
    if (step == 0.0f) {
        if (start < lowSide || start > highSide)
            toDist = -1.0;
        return;
    }
    double enterSide = step > 0.0f ? lowSide : highSide;
    double leaveSide = step > 0.0f ? highSide : lowSide;
    double enterDist = (enterSide - start) * inverseStep;
    double leaveDist = (leaveSide - start) * inverseStep;
    fromDist = max(fromDist, enterDist);
    toDist = min(toDist, leaveDist);
}


// `getInverse` returns 1 / `value`, or 0 for 0, which `limitToCellAxis` never uses.
double getInverse(float value) {
    double inverse = value == 0.0f ? 0.0 : 1.0 / value;
    return inverse;
}


// `cutCorners` moves each inner route corner along its outgoing segment, as far as the band
// from the previous corner stays clear. Bisection finds that point.
//
//   before ------- corner
//                    |
//                    x    <- new corner: farthest clear point on the segment
//                    |
//                  after
//
void cutCorners(sim::Squad_ &Squad, float maxRadius, int terrainClass) {
    float halfWidth = maxRadius + tuning::getForType(*Squad.unitType).cornerCutMarginM;
    for (int i = 1; i < Squad.routeCount - 1; i++) {
        float clearFraction = 0.0f;
        float blockedFraction = 1.0f;
        V2 alongSegment = vecSub(Squad.route[i + 1], Squad.route[i]);
        for (int j = 0; j < cornerCutSteps; j++) {
            float middleFraction = (clearFraction + blockedFraction) / 2.0f;
            V2 point = vecAdd(Squad.route[i], vecMult(alongSegment, middleFraction));

            // The band starts at the previous corner after its own cut.
            if (route::isBandClear(Squad.route[i - 1], point, halfWidth, terrainClass))
                clearFraction = middleFraction;
            else
                blockedFraction = middleFraction;
        }
        Squad.route[i] = vecAdd(Squad.route[i], vecMult(alongSegment, clearFraction));
    }
}


// `canStartRouteAt` tests whether `point` is passable and has a clear line to the next
// route point.
bool canStartRouteAt(V2 point, V2 nextPoint, int terrainClass) {
    bool isPassable = grid::getCellAt(point.x, point.y) <= terrainClass;
    bool canStart = isPassable && maps::isLineClear(point, nextPoint, terrainClass);
    return canStart;
}


// `wrapAngle` returns `angle`, in radians, wrapped into the range from 0 to 2 * pi.
float wrapAngle(float angle) {
    float wrappedAngle = fmod(angle, 2 * pi);
    if (wrappedAngle < 0.0f)
        wrappedAngle += 2 * pi;
    return wrappedAngle;
}


// `findLeadInPoints` fills `points` with the turn arc around `center` from `start` to the tangent
// toward `nextPoint`, and returns the point count: 0 for a small turn or without a tangent.
//
//   start ---> motion
//          `.
//            `. arc on the turn circle       o center
//              x  <- tangent point: last lead-in point
//               \
//                nextPoint
//
int findLeadInPoints(V2 start,
                     V2 center,
                     V2 nextPoint,
                     float turnRadius,
                     float side,        // 1 for a left turn, -1 for a right turn
                     span<V2, leadInMaxPoints> points) {

    V2 toNext = vecSub(nextPoint, center);
    float nextDist = vecLen(toNext);

    // A point inside the circle has no tangent line through it.
    if (nextDist <= turnRadius)
        return 0;

    float startAngle = atan2(start.y - center.y, start.x - center.x);
    float tangentAngle = atan2(toNext.y, toNext.x) - side * acos(turnRadius / nextDist);
    float sweepAngle = wrapAngle(side * (tangentAngle - startAngle));
    if (sweepAngle < leadInMinSweepRad)
        return 0;

    // For a point straight ahead, a rounding error below 0 wraps to a full turn.
    if (sweepAngle > 2 * pi - fullTurnToleranceRad)
        return 0;

    // The arc start is already a route point, so that the first arc point lies one step past it.
    int pointCount = static_cast<int>(ceil(sweepAngle / leadInStepRad));
    for (int i = 0; i < pointCount; i++) {
        float angle = startAngle + side * sweepAngle * (i + 1) / pointCount;
        V2 radialDirection = V2{
            .x = cos(angle),
            .y = sin(angle),
        };

        points[i] = vecAdd(center, vecMult(radialDirection, turnRadius));
    }
    return pointCount;
}

}        // --------------------- END namespace ---------------------


// `route::getPoint` returns the point at `distance` along the route, clamped to the route
// ends, and the direction of the route segment that holds it.
tuple<V2, V2> route::getPoint(const sim::Squad_ &Squad, float distance) {
    int endIndex = 1;
    while (endIndex < Squad.routeCount - 1 && distance > Squad.routePointsDistance[endIndex]) {
        endIndex++;
    }
    int startIndex = endIndex - 1;

    V2 alongSegment = vecSub(Squad.route[endIndex], Squad.route[startIndex]);
    float startDist = Squad.routePointsDistance[startIndex];
    float length = Squad.routePointsDistance[endIndex] - startDist;
    V2 direction;
    float fraction;

    // A segment of almost zero length has no direction of its own; it would divide by zero.
    if (length > route::epsilonM) {
        direction = vecMult(alongSegment, 1.0f / length);
        fraction = (distance - startDist) / length;
    } else {
        direction = Squad.finalFacing;
        fraction = 1.0f;
    }
    float clampedFraction = clampFloat(fraction, 0.0f, 1.0f);
    V2 point = vecAdd(Squad.route[startIndex], vecMult(alongSegment, clampedFraction));
    return {point, direction};
}


// `route::getExtendedPoint` returns the point at `distance` along the route, which continues in a
// straight line beyond its start and its end, along the first and the last segment.
V2 route::getExtendedPoint(const sim::Squad_ &Squad, float distance) {
    auto [point, direction] = route::getPoint(Squad, distance);
    if (distance < 0.0f)
        point = vecAdd(point, vecMult(direction, distance));
    else if (distance > Squad.routeLength)
        point = vecAdd(point, vecMult(direction, distance - Squad.routeLength));
    return point;
}


// `route::getFormationDirection` returns the direction of the chord from `formationDirectionSpanM`
// behind `distance` to as far ahead of it, which turns gradually at corners, and the route point.
tuple<V2, V2> route::getFormationDirection(const sim::Squad_ &Squad, float distance) {
    auto [point, segmentDirection] = route::getPoint(Squad, distance);
    float aheadDist = distance + formationDirectionSpanM;
    float behindDist = distance - formationDirectionSpanM;
    V2 ahead = get<0>(route::getPoint(Squad, aheadDist));
    V2 behind = get<0>(route::getPoint(Squad, behindDist));
    V2 chord = vecSub(ahead, behind);

    // Far past a route end, or on a very short route, both chord ends meet and give no direction.
    V2 direction = vecNormalize(chord, minChordLengthSquared, segmentDirection);
    return {direction, point};
}


// `route::measureFreeDistance` returns the free distance along `direction` in steps of
// `route::freeDistanceStepM`, up to `maxDistance`, skipping probes known to be passable.
float route::measureFreeDistance(V2 point, V2 direction, int terrainClass, float maxDistance) {
    double inverseX = getInverse(direction.x);
    double inverseY = getInverse(direction.y);
    float probeDist = 0.0f;
    while (probeDist < maxDistance) {
        V2 probe = vecAdd(point, vecMult(direction, probeDist));
        auto [cellValue, cellX, cellY] = grid::getCellAndCoordinatesAt(probe.x, probe.y);

        // Points off the map read as `gc::outsideCellValue`, above every terrain class.
        if (cellValue > terrainClass)
            return probeDist;

        // All probes in one cell read the same value, so that the rest of them can be skipped.
        double fromDist = 0.0;
        double toDist = tuning::minFreeProbeM;
        limitToCellAxis(point.x, direction.x, inverseX, cellX, fromDist, toDist);
        limitToCellAxis(point.y, direction.y, inverseY, cellY, fromDist, toDist);
        double nextDist = probeDist + route::freeDistanceStepM;
        bool isPastCell = nextDist < fromDist || nextDist > toDist;
        float cellSkipDist = route::freeDistanceStepM;

        // Probes past `tuning::minFreeProbeM` get no cell skip. TODO: confirm the cap for long
        // rays.
        if (!isPastCell) {
            int skipCount = static_cast<int>((toDist - probeDist) / route::freeDistanceStepM);
            cellSkipDist = (skipCount + 1) * route::freeDistanceStepM;
        }

        // No blocking cell lies within the clearance, so that the probes inside it are skipped.
        float clearance = maps::getClearanceM(cellX, cellY, terrainClass);
        int freeProbeCount = static_cast<int>(clearance / route::freeDistanceStepM);
        float clearanceSkipDist = (freeProbeCount + 1) * route::freeDistanceStepM;
        probeDist += fmax(cellSkipDist, clearanceSkipDist);
    }
    return maxDistance;
}


// `route::isBandClear` tests whether a band of `halfWidth` on each side of the segment from
// `from` to `to` is passable, on three lines only: the segment and its parallels at the edges.
bool route::isBandClear(V2 from, V2 to, float halfWidth, int terrainClass) {
    V2 line = vecSub(to, from);
    float length = vecLen(line);
    if (length < route::epsilonM)
        return true;

    V2 rightOffset = vecMult(vecTurnRight(line), halfWidth / length);
    V2 leftFrom = vecSub(from, rightOffset);
    V2 leftTo = vecSub(to, rightOffset);
    V2 rightFrom = vecAdd(from, rightOffset);
    V2 rightTo = vecAdd(to, rightOffset);

    bool isClear = maps::isLineClear(from, to, terrainClass) &&
                   maps::isLineClear(rightFrom, rightTo, terrainClass) &&
                   maps::isLineClear(leftFrom, leftTo, terrainClass);
    return isClear;
}


// `route::shorten` jumps from each kept point to the farthest later point with a clear band
// of `maxRadius` on each side, then cuts the remaining corners with `cutCorners`.
void route::shorten(sim::Squad_ &Squad, float maxRadius, int terrainClass) {
    int lastIndex = Squad.routeCount - 1;
    int keptCount = 1;
    int fromIndex = 0;

    // The write index never passes the read index, so that writing in place loses no unread point.
    while (fromIndex < lastIndex) {
        int toIndex = lastIndex;
        while (toIndex > fromIndex + 1 &&
               !route::isBandClear(Squad.route[fromIndex], Squad.route[toIndex], maxRadius,
                                   terrainClass)) {
            toIndex--;
        }
        Squad.route[keptCount] = Squad.route[toIndex];
        keptCount++;
        fromIndex = toIndex;
    }
    Squad.routeCount = keptCount;
    cutCorners(Squad, maxRadius, terrainClass);
}


// `route::tryStartAt` moves the route start to `point` when it is passable and has a clear line to
// the next route point, and returns whether it did.
bool route::tryStartAt(sim::Squad_ &Squad, V2 point, int terrainClass) {
    if (!canStartRouteAt(point, Squad.route[1], terrainClass))
        return false;

    Squad.route[0] = point;
    return true;
}


// `route::moveStart` moves the start to `center` plus the offset of the route end from the mean
// parking position, turned along the first segment, else to `center`, else leaves it unchanged.
void route::moveStart(sim::Squad_ &Squad,
                      span<const float> parkingPos,
                      V2 facing,
                      V2 center,
                      int terrainClass) {

    // The parking positions need not center on the route end, so that their mean offset is needed.
    V2 meanOffset = {};
    int endIndex = Squad.routeCount - 1;
    float meanWeight = 1.0f / Squad.unitCount;
    for (int i = 0; i < Squad.unitCount; i++) {
        V2 offset = sim::getParkingOffset(parkingPos, i, Squad.route[endIndex], facing);
        meanOffset = vecAdd(meanOffset, vecMult(offset, meanWeight));
    }
    // From this start, a formation facing along the first segment has its middle at `center`.
    V2 firstDirection =
        vecNormalize(vecSub(Squad.route[1], center), tuning::lengthSquaredEpsilon, facing);
    V2 bestFit = vecSub(center, vecToMap(meanOffset, firstDirection));
    if (!route::tryStartAt(Squad, bestFit, terrainClass))
        route::tryStartAt(Squad, center, terrainClass);
}


// `route::addLeadInPoints` inserts a turn arc after the start, so that the route leaves along
// the squad `direction`, if the arc fits in the route and its band of `maxRadius` is clear.
void route::addLeadInPoints(sim::Squad_ &Squad,
                            V2 direction,
                            float turnRadius,
                            float maxRadius,
                            int terrainClass) {

    if (Squad.routeCount < 2)
        return;

    float side = 1.0f;        // 1 for a left turn, -1 for a right turn
    if (vecCross(direction, vecSub(Squad.route[1], Squad.route[0])) < 0.0f)
        side = -1.0f;

    V2 right = vecTurnRight(direction);
    V2 center = vecAdd(Squad.route[0], vecMult(right, -side * turnRadius));

    // Only the longer turn the other way can reach a next point inside the turn circle.
    if (vecLen(vecSub(Squad.route[1], center)) <= turnRadius) {
        side = -side;
        center = vecAdd(Squad.route[0], vecMult(right, -side * turnRadius));
    }
    V2 points[leadInMaxPoints];
    int pointCount =
        findLeadInPoints(Squad.route[0], center, Squad.route[1], turnRadius, side, points);
    if (pointCount <= 0 || Squad.routeCount + pointCount > sim::maxWaypoints)
        return;

    // The arc leaves the straight line to the next point, so that its band needs a test.
    bool isClear = route::isBandClear(Squad.route[0], points[0], maxRadius, terrainClass);
    for (int i = 1; i < pointCount && isClear; i++) {
        isClear = route::isBandClear(points[i - 1], points[i], maxRadius, terrainClass);
    }
    isClear = isClear &&
              route::isBandClear(points[pointCount - 1], Squad.route[1], maxRadius, terrainClass);
    if (!isClear)
        return;

    int oldCount = Squad.routeCount;
    int newCount = oldCount + pointCount;
    copy_backward(&Squad.route[1], &Squad.route[oldCount], &Squad.route[newCount]);
    copy_n(points, pointCount, &Squad.route[1]);
    Squad.routeCount = newCount;

    // `route::smooth` reads this count, so that its bend widening leaves the arc unchanged.
    Squad.leadInPointCount = pointCount;
}


// `route::takeShorterCentered` searches and prepares a path from the squad `center` instead of
// the route start, and takes it if it is at least `centeredRouteMinGainM` shorter.
void route::takeShorterCentered(sim::Squad_ &Squad,
                                span<const float> parkingPos,
                                V2 facing,
                                V2 center,
                                float maxRadius,
                                int terrainClass,
                                float cornerGap) {

    // Static: too large for the stack (TODO: confirm). Two threads must not run this at once.
    static float path[2 * (sim::maxWaypoints - 1)];        // one waypoint stays free for `center`
    static sim::Squad_ Candidate;

    optional<int> foundCount =
        mover::searchForwardThenBackward(center, Squad.destination, terrainClass, cornerGap,
                                         centeredSearchToleranceM, centeredSearchBudget, path);
    int count = foundCount.value_or(0);
    if (count <= 0)
        return;

    Candidate = Squad;
    Candidate.route[0] = center;
    for (int i = 0; i < count; i++) {
        Candidate.route[i + 1] = sim::getPairPoint(path, i);
    }
    Candidate.routeCount = count + 1;
    route::moveStart(Candidate, parkingPos, facing, center, terrainClass);
    route::shorten(Candidate, maxRadius, terrainClass);

    float length = segment::measureTotalLength(span(Squad.route, Squad.routeCount));
    float candidateLength =
        segment::measureTotalLength(span(Candidate.route, Candidate.routeCount));
    float gain = length - candidateLength;
    if (gain < centeredRouteMinGainM)
        return;

    copy_n(Candidate.route, Candidate.routeCount, Squad.route);
    Squad.routeCount = Candidate.routeCount;
}
