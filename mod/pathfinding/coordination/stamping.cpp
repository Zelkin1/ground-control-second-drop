#include "sim.h"
#include "coordination.h"
#include "grid.h"
#include "fast_math.h"
#include "segment.h"

using namespace std;

// Stamping marks the cells around parked units as cliffs in the game grid. Path searches and
// route set-up then treat parked squads as obstacles. Each stamp is logged and undone by
// `coord::unstampParked()`. This file also moves parking positions off parked squads.

namespace {

constexpr int maxStampedCells = 4096;             // further cells are not stamped
constexpr float parkedStampMarginM = 1.0f;        // added to the radius of each stamped disc
constexpr int freeParkingMaxRings = 12;
constexpr int firstRingCandidateCount = 6;        // ring n has n times as many candidates
constexpr int noParkedUnit = -1;
constexpr int noParkedArea = -1;
constexpr float formationShiftRingSpacingM = 2.0f;
constexpr int formationShiftMaxRings = 25;           // shifts reach up to 50 m
constexpr int noStampDistanceCells = 1000000;        // nothing stamped; beyond any grid cell

// Direction away from an overlap when the two points coincide.
constexpr V2 defaultAwayDirection = {
    .x = 1.0f,
    .y = 0.0f,
};

// Undo log entry: one stamped cell, with the value that `coord::unstampParked()` restores.
struct UndoEntry_ {
    int cellIndex;
    int restoredValue;        // cell value before the stamp
};

// Undo log counts of the current thread.
constinit thread_local coord::UndoLog_ UndoLog = {};
// Entries of the undo log `UndoLog` on the current thread, in stamp order.
constinit thread_local UndoEntry_ UndoEntries[maxStampedCells] = {};


// `getCellIndex()` returns the index of the grid cell that holds `point`, as the game finds it.
int getCellIndex(V2 point) {
    // As in `grid::getCellAndCoordinatesAt()`, a double product with the float inverse, truncated.
    double inverse = 1.0f / gc::cellSideM;
    int x = static_cast<int>(point.x * inverse);
    int y = static_cast<int>(point.y * inverse);
    int cellIndex = sim::makeCellIndex(x, y);
    return cellIndex;
}


// `growStampBox()` grows `StampBox` to hold the cell at `x`, `y`.
void growStampBox(sim::StampBox_ &StampBox, int x, int y) {
    if (!StampBox.hasCells) {
        StampBox = sim::StampBox_{
            .hasCells = true,
            .minX = x,
            .minY = y,
            .maxX = x,
            .maxY = y,
        };
        return;
    }
    StampBox.minX = min(StampBox.minX, x);
    StampBox.minY = min(StampBox.minY, y);
    StampBox.maxX = max(StampBox.maxX, x);
    StampBox.maxY = max(StampBox.maxY, y);
}


// `stampCell()` turns a cell into a cliff, logs its prior value in `UndoEntries` and `UndoLog`,
// and grows `StampBox`. It skips cliffs and the start and end cells of the path search.
void stampCell(int x,
               int y,
               int startCellIndex,
               int endCellIndex,
               span<UndoEntry_, maxStampedCells> UndoEntries,
               coord::UndoLog_ &UndoLog,
               sim::StampBox_ &StampBox) {

    int index = sim::makeCellIndex(x, y);
    int value = grid::getCell(x, y);

    // A stamped start or end cell would block the path search at its start or end.
    bool isSearchEnd = index == startCellIndex || index == endCellIndex;
    bool isSkipped = isSearchEnd || value == gc::cliffCellValue;

    // Cells past a full log are not stamped, because they could not be restored.
    if (isSkipped || UndoLog.count >= maxStampedCells)
        return;

    UndoEntries[UndoLog.count].cellIndex = index;
    UndoEntries[UndoLog.count].restoredValue = value;
    growStampBox(StampBox, x, y);
    UndoLog.count++;
    grid::setCell(x, y, gc::cliffCellValue);
}


// `stampDisc()` stamps with `stampCell()` every cell that overlaps the disc around `center`, or
// with `isCenterTest`, only the cells whose center lies inside the disc.
//
//   Stamped cells (x) around the disc center (o):
//
//   overlap test     center test
//    . x x x .        . . x . .
//    x x x x x        . x x x .
//    x x o x x        x x o x x
//    x x x x x        . x x x .
//    . x x x .        . . x . .
//
void stampDisc(V2 center,
               float radius,
               bool isCenterTest,
               int startCellIndex,
               int endCellIndex,
               span<UndoEntry_, maxStampedCells> UndoEntries,
               coord::UndoLog_ &UndoLog,
               sim::StampBox_ &StampBox) {

    // The box corners are truncated toward 0, as in `getCellIndex()`.
    int minCellX = static_cast<int>((center.x - radius) / gc::cellSideM);
    int minCellY = static_cast<int>((center.y - radius) / gc::cellSideM);
    int maxCellX = static_cast<int>((center.x + radius) / gc::cellSideM);
    int maxCellY = static_cast<int>((center.y + radius) / gc::cellSideM);
    for (int y = minCellY; y <= maxCellY; y++) {
        for (int x = minCellX; x <= maxCellX; x++) {
            V2 testedPoint;
            if (isCenterTest)
                testedPoint = sim::getCellCenter(x, y);
            else
                testedPoint = sim::getClosestCellPoint(x, y, center);
            if (vecLenSquared(vecSub(testedPoint, center)) < squared(radius))
                stampCell(x, y, startCellIndex, endCellIndex, UndoEntries, UndoLog, StampBox);
        }
    }
}


// `getClosestHullPoint()` returns the point of the convex hull with `corners` closest to `point`,
// or `point` inside it. The inside test needs counterclockwise corners (`findParkedArea()`).
V2 getClosestHullPoint(V2 point, span<const V2> corners) {
    int count = ssize(corners);

    // A hull with fewer than three corners is a point or a segment and has no inside.
    bool isInside = count >= 3;
    V2 closest = corners[0];
    float closestDist2 = vecLenSquared(vecSub(point, closest));
    for (int i = 0; i < count; i++) {
        int nextIndex = (i + 1) % count;
        V2 edge = vecSub(corners[nextIndex], corners[i]);

        // A point to the right of any edge lies outside.
        if (vecCross(edge, vecSub(point, corners[i])) < 0)
            isInside = false;
        V2 onEdge = segment::getClosestPoint(point, corners[i], corners[nextIndex]);
        float edgeDist2 = vecLenSquared(vecSub(point, onEdge));
        if (edgeDist2 < closestDist2) {
            closest = onEdge;
            closestDist2 = edgeDist2;
        }
    }
    V2 hullPoint = isInside ? point : closest;
    return hullPoint;
}


// `stampParkedDisc()` stamps the disc of a parked body at `center` with `radius`, grown by the
// margin that the path of `MovingSquad` leaves around the body.
void stampParkedDisc(const sim::Squad_ &MovingSquad,
                     V2 center,
                     float radius,
                     int startCellIndex,
                     int endCellIndex,
                     span<UndoEntry_, maxStampedCells> UndoEntries,
                     coord::UndoLog_ &UndoLog,
                     sim::StampBox_ &StampBox) {

    // With `--smoothroute`, an infantry path passes parked bodies one infantry width away.
    bool isTight = switches::IsSmoothRouteOn && sim::isInfantryType(*MovingSquad.unitType);
    float margin = isTight ? 2.0f * MovingSquad.unitType->radius : parkedStampMarginM;
    stampDisc(center, radius + margin, isTight, startCellIndex, endCellIndex, UndoEntries, UndoLog,
              StampBox);
}


// `stampSquadDisc()` stamps one disc that covers the squad `OtherSquad`, centered on the mean of
// its parking positions with `isAtParkingPositions`, or else of its current positions.
void stampSquadDisc(const sim::Squad_ &OtherSquad,
                    bool isAtParkingPositions,
                    const sim::Squad_ &MovingSquad,
                    int startCellIndex,
                    int endCellIndex,
                    span<UndoEntry_, maxStampedCells> UndoEntries,
                    coord::UndoLog_ &UndoLog,
                    sim::StampBox_ &StampBox) {

    // An empty squad has no body, and its mean position would divide by zero.
    if (OtherSquad.unitCount == 0)
        return;

    V2 sum = {};
    for (const sim::Unit_ &Member : sim::getSquadMembers(OtherSquad)) {
        sum = vecAdd(sum, sim::getMemberPoint(Member, isAtParkingPositions));
    }
    V2 center = vecMult(sum, 1.0f / OtherSquad.unitCount);

    // The radius reaches the outer edge of the farthest member.
    float maxEdgeDistance = 0;
    for (const sim::Unit_ &Member : sim::getSquadMembers(OtherSquad)) {
        V2 memberPoint = sim::getMemberPoint(Member, isAtParkingPositions);
        float distance = vecLen(vecSub(memberPoint, center)) + Member.type->radius;
        maxEdgeDistance = fmax(maxEdgeDistance, distance);
    }
    stampParkedDisc(MovingSquad, center, maxEdgeDistance, startCellIndex, endCellIndex,
                    UndoEntries, UndoLog, StampBox);
}


// `stampReroutingObstacles()` stamps the obstacles of a rerouting squad: one disc per coordinated
// squad, and the move-ahead discs of a move-ahead reroute, with search radii for `isSearch`.
void stampReroutingObstacles(const sim::Squad_ &MovingSquad,
                             int startCellIndex,
                             int endCellIndex,
                             bool isSearch,
                             span<UndoEntry_, maxStampedCells> UndoEntries,
                             coord::UndoLog_ &UndoLog,
                             sim::StampBox_ &StampBox) {

    // The disc of a squad that has not parked yet is centered on its parking positions.
    for (int i = 0; i < sim::SquadCount; i++) {
        bool isOther = &sim::Squads[i] != &MovingSquad;
        bool isCoordinated = isOther && sim::areSquadsCoordinated(MovingSquad, sim::Squads[i]);
        bool isParked = !sim::isSquadBusy(sim::Squads[i]) || sim::Squads[i].isSettled;
        bool isParkingAhead = MovingSquad.areParkingSquadsAvoided[i];
        if (isCoordinated && (isParked || isParkingAhead)) {
            stampSquadDisc(sim::Squads[i], !isParked, MovingSquad, startCellIndex, endCellIndex,
                           UndoEntries, UndoLog, StampBox);
        }
    }
    // A move-ahead reroute adds its discs, with radii for the path search or the route set-up.
    if (!MovingSquad.isMoveAheadReroute)
        return;

    for (int i = 0; i < MovingSquad.moveAheadStampCount; i++) {
        V2 center = MovingSquad.moveAheadStampCenters[i];
        float radius = isSearch ? MovingSquad.moveAheadStampRadii[i]
                                : MovingSquad.moveAheadSetUpStampRadii[i];
        stampDisc(center, radius, false, startCellIndex, endCellIndex, UndoEntries, UndoLog,
                  StampBox);
    }
}


// `isBoardedCarrier()` tests whether, with `--formationboarding`, a member of `MovingSquad`
// heads for unit `carrierIndex` to board it.
bool isBoardedCarrier(const sim::Squad_ &MovingSquad, int carrierIndex) {
    if (!switches::IsFormationBoardingOn)
        return false;

    int endIndex = MovingSquad.firstUnitIndex + MovingSquad.unitCount;
    for (int i = MovingSquad.firstUnitIndex; i < endIndex; i++) {
        if (sim::isBoarding(sim::Units[i], carrierIndex))
            return true;
    }
    return false;
}


// `stampParkedUnits()` stamps a disc around each parked unit of the other idle squads. It skips
// carried units, and with their switches, boarders, boarded carriers, and infantry run over.
void stampParkedUnits(const sim::Squad_ &MovingSquad,
                      int startCellIndex,
                      int endCellIndex,
                      span<UndoEntry_, maxStampedCells> UndoEntries,
                      coord::UndoLog_ &UndoLog,
                      sim::StampBox_ &StampBox) {

    for (int i = 0; i < sim::UnitCount; i++) {
        int squadIndex = sim::Units[i].squadIndex;
        bool isOtherUnit = &sim::Squads[squadIndex] != &MovingSquad && !sim::Units[i].isCarried;
        bool isBoardingSquad = sim::isSquadBoarding(sim::Squads[squadIndex], MovingSquad);
        bool isIgnoredBoarder = switches::IsSquadCoordinationOn && isBoardingSquad;
        bool isIgnoredCarrier = isBoardedCarrier(MovingSquad, i);
        bool isStampedOther = isOtherUnit && !isIgnoredBoarder && !isIgnoredCarrier;
        bool isParked = sim::Units[i].isStopped && !sim::isSquadBusy(sim::Squads[squadIndex]);
        if (isStampedOther && isParked && !sim::canSquadCrush(MovingSquad, sim::Units[i])) {
            stampParkedDisc(MovingSquad, sim::Units[i].position, sim::Units[i].type->radius,
                            startCellIndex, endCellIndex, UndoEntries, UndoLog, StampBox);
        }
    }
}


// `stampPathObstacles()` stamps the obstacles of the path of `MovingSquad` from `start` to `end`:
// the rerouting obstacles, with search radii for `isSearch`, or the parked units.
void stampPathObstacles(const sim::Squad_ &MovingSquad,
                        V2 start,
                        V2 end,
                        bool isSearch,
                        span<UndoEntry_, maxStampedCells> UndoEntries,
                        coord::UndoLog_ &UndoLog,
                        sim::StampBox_ &StampBox) {

    // Earlier stamps are forgotten, not undone; callers undo them first. TODO: confirm.
    if (UndoLog.count > 0)
        UndoLog.nestedCount++;
    UndoLog.count = 0;
    StampBox.hasCells = false;
    if (sim::ActiveAvoidMode == sim::AvoidMode::ORIGINAL)
        return;

    int startCellIndex = getCellIndex(start);
    int endCellIndex = getCellIndex(end);
    if (MovingSquad.isRerouting) {
        stampReroutingObstacles(MovingSquad, startCellIndex, endCellIndex, isSearch, UndoEntries,
                                UndoLog, StampBox);
    } else {
        stampParkedUnits(MovingSquad, startCellIndex, endCellIndex, UndoEntries, UndoLog,
                         StampBox);
    }
}


// `findParkedOverlap()` returns the index of the first parked unit of another squad that the
// circle around `point` overlaps with the stamp margin, or `noParkedUnit`.
int findParkedOverlap(const sim::Squad_ &MovingSquad, V2 point, float radius) {
    for (int i = 0; i < sim::UnitCount; i++) {
        int squadIndex = sim::Units[i].squadIndex;
        bool isOtherUnit = &sim::Squads[squadIndex] != &MovingSquad && !sim::Units[i].isCarried;
        bool isParked = sim::Units[i].isStopped && !sim::isSquadBusy(sim::Squads[squadIndex]);

        // Infantry that `MovingSquad` can run over with `--crush` is no obstacle.
        if (!isOtherUnit || !isParked || sim::canSquadCrush(MovingSquad, sim::Units[i]))
            continue;
        if (isBoardedCarrier(MovingSquad, i))
            continue;

        float gap = sim::Units[i].type->radius + radius + parkedStampMarginM;
        if (vecLenSquared(vecSub(sim::Units[i].position, point)) < squared(gap))
            return i;
    }
    return noParkedUnit;
}


// `isFreeParkingSpot()` tests whether `point` can take parking position `index`:
// away from the other parking positions of the squad, off parked units, and on clear terrain.
bool isFreeParkingSpot(const sim::Squad_ &Squad,
                       span<const float> parkingPos,
                       int index,
                       V2 point,
                       float radius,
                       int terrainClass) {

    for (int i = 0; i < Squad.unitCount; i++) {
        // Circles of `radius` overlap closer than 2 * `radius`, whose square is 4 * `radius`^2.
        V2 otherPoint = sim::getPairPoint(parkingPos, i);
        bool isTooClose = vecLenSquared(vecSub(otherPoint, point)) < 4.0f * squared(radius);
        if (i != index && isTooClose)
            return false;
    }
    if (findParkedOverlap(Squad, point, radius) != noParkedUnit)
        return false;

    bool isClear = maps::isCircleClear(point, radius, terrainClass);
    return isClear;
}


// `getRingOffset()` returns candidate `pointIndex` of `count` on ring `ringIndex`, of radius
// `ringIndex` * `spacing`. Candidates alternate around `angleRad`, one step farther each time.
//
//   Order of the 6 candidates on the first ring, in map view with `angleRad` pointing east.
//   Candidate 0 lies at `angleRad`; odd indexes turn counterclockwise from it, and the other
//   even indexes clockwise:
//
//          3       1
//
//      5       o       0  ---> angleRad
//
//          4       2
//
V2 getRingOffset(float angleRad, int ringIndex, int pointIndex, int count, float spacing) {
    float stepRad = 2 * pi / count;
    int stepCount = (pointIndex + 1) / 2;
    float side = pointIndex % 2 == 1 ? 1.0f : -1.0f;
    float candidateRad = angleRad + side * stepCount * stepRad;
    V2 direction = {
        .x = cos(candidateRad),
        .y = sin(candidateRad),
    };
    V2 offset = vecMult(direction, ringIndex * spacing);
    return offset;
}


// `findFreeParkingSpot()` returns a free spot for parking position `index`, or nothing, searching
// rings around `position` spaced by `radius`, nearest first and starting toward `away`.
optional<V2> findFreeParkingSpot(const sim::Squad_ &Squad,
                                 span<const float> parkingPos,
                                 int index,
                                 V2 position,
                                 V2 away,
                                 float radius,
                                 int terrainClass) {

    float angleRad = atan2(away.y, away.x);
    for (int i = 1; i <= freeParkingMaxRings; i++) {
        int count = firstRingCandidateCount * i;
        for (int j = 0; j < count; j++) {
            V2 offset = getRingOffset(angleRad, i, j, count, radius);
            V2 candidate = vecAdd(position, offset);
            if (isFreeParkingSpot(Squad, parkingPos, index, candidate, radius, terrainClass))
                return candidate;
        }
    }
    return nullopt;
}


// The area of a parked squad: the convex hull of its parked members, grown by `reachM`.
struct ParkedArea_ {
    V2 corners[sim::maxMembers];        // counterclockwise
    int cornerCount;
    float reachM;        // largest member radius plus the stamp margin
};


// `findParkedArea()` returns the area of `ParkedSquad`: the convex hull of the positions of its
// parked members, counterclockwise, and their largest radius plus the stamp margin.
ParkedArea_ findParkedArea(const sim::Squad_ &ParkedSquad) {
    V2 points[sim::maxMembers];
    int pointCount = 0;
    int leftmostIndex = 0;
    float maxRadius = 0;
    int endIndex = ParkedSquad.firstUnitIndex + ParkedSquad.unitCount;
    for (int i = ParkedSquad.firstUnitIndex; i < endIndex; i++) {
        // A member counts as parked when it is stopped and not riding in a carrier.
        bool isParked = sim::Units[i].isStopped && !sim::Units[i].isCarried;
        if (!isParked)
            continue;

        points[pointCount] = sim::Units[i].position;
        if (sim::Units[i].position.x < points[leftmostIndex].x)
            leftmostIndex = pointCount;
        maxRadius = fmax(maxRadius, sim::Units[i].type->radius);
        pointCount++;
    }
    ParkedArea_ Area = {};
    Area.reachM = maxRadius + parkedStampMarginM;
    if (pointCount == 0)
        return Area;

    // Gift wrapping from the leftmost position; the corner count limit is a safeguard.
    int currentIndex = leftmostIndex;
    do {
        Area.corners[Area.cornerCount] = points[currentIndex];
        Area.cornerCount++;
        int nextIndex = (currentIndex + 1) % pointCount;
        for (int i = 0; i < pointCount; i++) {
            V2 toNext = vecSub(points[nextIndex], points[currentIndex]);
            V2 toCandidate = vecSub(points[i], points[currentIndex]);
            float side = vecCross(toNext, toCandidate);
            bool isFarther = vecLenSquared(toCandidate) > vecLenSquared(toNext);
            if (side < 0 || (side == 0 && isFarther))
                nextIndex = i;
        }
        currentIndex = nextIndex;
    } while (currentIndex != leftmostIndex && Area.cornerCount < pointCount);
    return Area;
}


// `findParkedAreas()` writes to `Areas` the areas of the other idle squads with parked members,
// and returns their count. It skips the squads that `Squad` can run over or boards.
int findParkedAreas(const sim::Squad_ &Squad, span<ParkedArea_, sim::maxSquads> Areas) {
    int count = 0;
    for (int i = 0; i < sim::SquadCount; i++) {
        if (&sim::Squads[i] == &Squad || sim::isSquadBusy(sim::Squads[i]))
            continue;

        // The first member stands for the squad. TODO: confirm no mix of infantry and vehicles.
        bool hasMembers = sim::Squads[i].unitCount > 0;
        int firstIndex = sim::Squads[i].firstUnitIndex;
        if (hasMembers && sim::canSquadCrush(Squad, sim::Units[firstIndex]))
            continue;
        if (switches::IsFormationBoardingOn && sim::isSquadBoarding(Squad, sim::Squads[i]))
            continue;

        Areas[count] = findParkedArea(sim::Squads[i]);
        if (Areas[count].cornerCount > 0)
            count++;
    }
    return count;
}


// `findOverlappedArea()` returns the index of the first parked area that the circle around
// `point` overlaps, or `noParkedArea`.
int findOverlappedArea(span<const ParkedArea_> Areas, V2 point, float radius) {
    for (int i = 0; i < ssize(Areas); i++) {
        span<const V2> corners(Areas[i].corners, Areas[i].cornerCount);
        V2 closest = getClosestHullPoint(point, corners);        // `point` itself when inside
        float distance = vecLen(vecSub(point, closest));
        if (distance < Areas[i].reachM + radius)
            return i;
    }
    return noParkedArea;
}


// `getAreaCenter()` returns the mean of the hull corners of `Area`.
V2 getAreaCenter(const ParkedArea_ &Area) {
    V2 sum = {};
    for (int i = 0; i < Area.cornerCount; i++) {
        sum = vecAdd(sum, Area.corners[i]);
    }
    V2 center = vecMult(sum, 1.0f / Area.cornerCount);
    return center;
}


// `isFormationSpotFree()` tests whether all parking positions, shifted by `offset`, are off
// the parked areas and on clear terrain.
bool isFormationSpotFree(const sim::Squad_ &Squad,
                         span<const float> parkingPos,
                         V2 offset,
                         span<const ParkedArea_> Areas) {

    float radius = sim::Units[Squad.firstUnitIndex].type->radius;
    int terrainClass = sim::Units[Squad.firstUnitIndex].type->terrainClass;
    for (int i = 0; i < Squad.unitCount; i++) {
        V2 point = vecAdd(sim::getPairPoint(parkingPos, i), offset);
        if (findOverlappedArea(Areas, point, radius) != noParkedArea)
            return false;
        if (!maps::isCircleClear(point, radius, terrainClass))
            return false;
    }
    return true;
}


// `findOverlapAwayDirection()` returns the direction from the center of the first parked area
// overlapped by a parking position to the mean parking position, or nothing without overlap.
optional<V2> findOverlapAwayDirection(const sim::Squad_ &Squad,
                                      span<const float> parkingPos,
                                      span<const ParkedArea_> Areas) {

    float radius = sim::Units[Squad.firstUnitIndex].type->radius;
    int areaIndex = noParkedArea;
    V2 sum = {};
    for (int i = 0; i < Squad.unitCount; i++) {
        V2 position = sim::getPairPoint(parkingPos, i);
        sum = vecAdd(sum, position);
        if (areaIndex == noParkedArea)
            areaIndex = findOverlappedArea(Areas, position, radius);
    }
    if (areaIndex == noParkedArea)
        return nullopt;

    V2 formationCenter = vecMult(sum, 1.0f / Squad.unitCount);
    V2 areaCenter = getAreaCenter(Areas[areaIndex]);
    V2 fromArea = vecSub(formationCenter, areaCenter);
    V2 away = vecNormalize(fromArea, 0.0f, defaultAwayDirection);
    return away;
}


// `moveFormationEnd()` shifts all parking positions and the route end by `offset`.
void moveFormationEnd(sim::Squad_ &Squad, span<float> parkingPos, V2 offset) {
    for (int i = 0; i < Squad.unitCount; i++) {
        V2 moved = vecAdd(sim::getPairPoint(parkingPos, i), offset);
        sim::setPairPoint(parkingPos, i, moved);
    }
    int endIndex = Squad.routeCount - 1;
    Squad.route[endIndex] = vecAdd(Squad.route[endIndex], offset);
}

}        // --------------------- END namespace ---------------------

constinit thread_local sim::StampBox_ coord::StampBox = {};


// `coord::getStampDistanceCells()` returns the distance in cells from a cell to the stamp
// box, as the larger of the two axis distances. No stamped cell is closer than that.
int coord::getStampDistanceCells(int x, int y) {
    if (!coord::StampBox.hasCells)
        return noStampDistanceCells;

    int dx = max({coord::StampBox.minX - x, x - coord::StampBox.maxX, 0});
    int dy = max({coord::StampBox.minY - y, y - coord::StampBox.maxY, 0});
    int distanceCells = max(dx, dy);
    return distanceCells;
}


// `coord::stampParked()` stamps the obstacles of the path of `MovingSquad` from `start` to `end`:
// the rerouting obstacles or the parked units, and nothing in `sim::AvoidMode::ORIGINAL` mode.
void coord::stampParked(const sim::Squad_ &MovingSquad, V2 start, V2 end) {
    stampPathObstacles(MovingSquad, start, end, false, UndoEntries, UndoLog, coord::StampBox);
}


// `coord::freeParkingPositions()` moves each parking position that overlaps a parked unit to the
// nearest free spot, preferring the side away from that unit; positions without one are not moved.
void coord::freeParkingPositions(const sim::Squad_ &Squad, span<float> parkingPos) {
    // All members are taken to have the radius and terrain class of the first one.
    float radius = sim::Units[Squad.firstUnitIndex].type->radius;
    int terrainClass = sim::Units[Squad.firstUnitIndex].type->terrainClass;
    for (int i = 0; i < Squad.unitCount; i++) {
        V2 position = sim::getPairPoint(parkingPos, i);
        int parkedIndex = findParkedOverlap(Squad, position, radius);
        if (parkedIndex == noParkedUnit)
            continue;

        V2 fromParked = vecSub(position, sim::Units[parkedIndex].position);
        V2 away = vecNormalize(fromParked, 0.0f, defaultAwayDirection);
        optional<V2> spot =
            findFreeParkingSpot(Squad, parkingPos, i, position, away, radius, terrainClass);
        if (spot)
            sim::setPairPoint(parkingPos, i, *spot);
    }
}


// `coord::shiftParkingPositions()` moves the whole formation end, with its shape unchanged, off
// parked squads to the nearest ring offset, trying first the side away from the overlapped area.
void coord::shiftParkingPositions(sim::Squad_ &Squad, span<float> parkingPos) {
    ParkedArea_ ParkedAreas[sim::maxSquads];
    int areaCount = findParkedAreas(Squad, ParkedAreas);
    span<const ParkedArea_> Areas(ParkedAreas, areaCount);
    optional<V2> away = findOverlapAwayDirection(Squad, parkingPos, Areas);
    if (!away)
        return;

    float angleRad = atan2(away->y, away->x);
    for (int i = 1; i <= formationShiftMaxRings; i++) {
        int count = firstRingCandidateCount * i;
        for (int j = 0; j < count; j++) {
            V2 offset = getRingOffset(angleRad, i, j, count, formationShiftRingSpacingM);
            if (!isFormationSpotFree(Squad, parkingPos, offset, Areas))
                continue;
            moveFormationEnd(Squad, parkingPos, offset);
            return;
        }
    }
}


// `coord::stampParkedForSearch()` works like `coord::stampParked()`, but stamps
// move-ahead discs with their path search radii.
void coord::stampParkedForSearch(const sim::Squad_ &MovingSquad, V2 start, V2 end) {
    stampPathObstacles(MovingSquad, start, end, true, UndoEntries, UndoLog, coord::StampBox);
}


// `coord::unstampParked()` restores each stamped cell to its value from before the stamp, newest
// first, and clears the stamp box.
void coord::unstampParked() {
    while (UndoLog.count > 0) {
        UndoLog.count--;
        int index = UndoEntries[UndoLog.count].cellIndex;
        int x = sim::getCellX(index);
        int y = sim::getCellY(index);
        grid::setCell(x, y, UndoEntries[UndoLog.count].restoredValue);
    }
    coord::StampBox.hasCells = false;
}


// `coord::takeStampCounts()` returns a copy of the undo log counts, and resets the count of
// stamps that started while cells were still stamped.
coord::UndoLog_ coord::takeStampCounts() {
    coord::UndoLog_ Counts = UndoLog;
    UndoLog.nestedCount = 0;
    return Counts;
}
