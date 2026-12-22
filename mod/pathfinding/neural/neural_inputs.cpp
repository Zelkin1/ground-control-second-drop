// This file builds the network inputs of one squad member. Each `put*` helper writes its inputs
// from `inputIndex` on, and most return the index after them. Positions and velocities are
// relative to the unit, in its reference frame: x toward its right side, y ahead.
// Most scaled positions, distances, and times are then squashed into -1..1 as `x / (1 + |x|)`,
// which is close to linear near 0 and, unlike a clamp, keeps large values distinct.
//
//          y (ahead, along the heading)
//          ^
//          |
//     unit o----> x (right side)

#include <algorithm>

#include "neural.h"
#include "distance_field.h"
#include "route.h"
#include "maps.h"
#include "tuning.h"
#include "fast_math.h"

using namespace std;

namespace {

// The `Scale` constants bring most inputs to about -1..1. TODO: confirm how they were chosen.
constexpr float positionScaleM = 50.0f;            // own way ahead, squad center, slot, parking
constexpr float neighborScaleM = 30.0f;            // positions of the nearest units
constexpr float squadScaleM = 100.0f;              // centers, areas, ways ahead of other squads
constexpr float destinationScaleM = 200.0f;        // own way left, destinations of other squads
constexpr float accelerationScale = 10.0f;         // acceleration minus friction, in m/s^2
constexpr float turnRateScale = 3.0f;              // in radians per second
constexpr float radiusScaleM = 6.0f;               // unit radius
constexpr float speedScale = 30.0f;                // unit and squad speeds, in m/s
constexpr float gapScaleM = 10.0f;                 // gap between the bodies of two units
constexpr float areaScaleM = 50.0f;                // radius of the area of another squad
constexpr float rayLengthM = 40.0f;                // terrain ray length, and the clearance cap
constexpr float spreadScaleM = 20.0f;              // spread beyond that of the parking layout
constexpr float squadSizeScale = 12.0f;            // unit count of the squad
constexpr float arrivalScaleSec = 60.0f;           // time until another squad arrives
constexpr float neighborRangeM = 80.0f;            // largest distance of a nearest unit
constexpr float slotHeadingAheadM = 20.0f;         // way from the center to the point slots face
constexpr float slotBlendM = 40.0f;                // slots move to parking over this final way
constexpr int goalAheadCount = 3;                  // points ahead on the unit's own way
constexpr int otherAheadCount = 3;                 // points ahead on the way of another squad
constexpr int noNeighbor = -1;                     // empty entry in the list of nearest units

// Distances along the way of the points ahead, from the unit or from the other squad's center.
constexpr float goalAheadM[goalAheadCount] = {8, 20, 45};
constexpr float otherAheadM[otherAheadCount] = {20, 50, 100};

// `SquadSummary_` holds the motion of one squad and the area that it occupies or will park in.
struct SquadSummary_ {
    bool isParked;                // the squad has no unfinished order
    V2 center;                    // mean position of the members
    V2 velocity;                  // mean velocity of the members
    float spread;                 // largest distance of a member from `center`
    float slowestTopSpeed;        // lowest top speed of a member
    V2 areaCenter;                // mean final parking position, or `center` while parked
    float areaRadius;             // from `areaCenter` to the farthest edge of a member body
};


// `putLocalPoint` writes the offset of `point` from `Unit`, sideways then ahead, as two inputs:
// each is divided by `scale` and squashed into -1..1 as `x / (1 + |x|)`.
int putLocalPoint(const sim::Unit_ &Unit,
                  V2 point,
                  float scale,
                  span<float, neural::inputCount> inputs,
                  int inputIndex) {

    V2 offset = vecToFacingFrame(vecSub(point, Unit.position), Unit.heading);
    float x = offset.x / scale;
    float y = offset.y / scale;
    inputs[inputIndex] = x / (1.0f + fabs(x));
    inputs[inputIndex + 1] = y / (1.0f + fabs(y));
    int nextIndex = inputIndex + 2;
    return nextIndex;
}


// `putLocalVelocity` writes `velocity` relative to the velocity of `Unit`, divided by
// `speedScale`, as two inputs: sideways, then ahead.
int putLocalVelocity(const sim::Unit_ &Unit,
                     V2 velocity,
                     span<float, neural::inputCount> inputs,
                     int inputIndex) {

    V2 local = vecToFacingFrame(vecSub(velocity, Unit.velocity), Unit.heading);
    inputs[inputIndex] = local.x / speedScale;
    inputs[inputIndex + 1] = local.y / speedScale;
    int nextIndex = inputIndex + 2;
    return nextIndex;
}


// `summarizeSquad` returns the motion and the area of `Squad`, which must have members.
SquadSummary_ summarizeSquad(const sim::Squad_ &Squad) {
    int endIndex = Squad.firstUnitIndex + Squad.unitCount;
    bool isParked = !sim::isSquadBusy(Squad);
    V2 center = neural::getMemberCenter(Squad, false);
    V2 areaCenter = neural::getMemberCenter(Squad, !isParked);
    V2 velocitySum = {};
    float slowest = tuning::largeValue;
    for (int i = Squad.firstUnitIndex; i < endIndex; i++) {
        slowest = fmin(slowest, sim::Units[i].topSpeed);
        velocitySum = vecAdd(velocitySum, sim::Units[i].velocity);
    }
    V2 velocity = vecMult(velocitySum, 1.0f / Squad.unitCount);

    float spread = 0;
    float areaRadius = 0;
    for (int i = Squad.firstUnitIndex; i < endIndex; i++) {
        V2 point = sim::getMemberPoint(sim::Units[i], !isParked);
        float dist = vecLen(vecSub(sim::Units[i].position, center));
        float edgeDist = vecLen(vecSub(point, areaCenter)) + sim::Units[i].type->radius;
        spread = fmax(spread, dist);
        areaRadius = fmax(areaRadius, edgeDist);
    }
    return SquadSummary_{
        .isParked = isParked,
        .center = center,
        .velocity = velocity,
        .spread = spread,
        .slowestTopSpeed = slowest,
        .areaCenter = areaCenter,
        .areaRadius = areaRadius,
    };
}


// `putOwnInputs` writes the motion and unit type of `Unit`: its speed ahead and sideways, top
// speed, turn rate, radius, acceleration minus friction, and 1 for infantry or 0 otherwise.
int putOwnInputs(const sim::Unit_ &Unit, span<float, neural::inputCount> inputs, int inputIndex) {
    const sim::UnitType_ *Type = Unit.type;
    V2 velocity = vecToFacingFrame(Unit.velocity, Unit.heading);
    float netAcceleration = Unit.acceleration - Type->friction;

    inputs[inputIndex] = velocity.y / speedScale;
    inputs[inputIndex + 1] = velocity.x / speedScale;
    inputs[inputIndex + 2] = Unit.topSpeed / speedScale;
    inputs[inputIndex + 3] = Type->turnRate / turnRateScale;
    inputs[inputIndex + 4] = Type->radius / radiusScaleM;
    inputs[inputIndex + 5] = netAcceleration / accelerationScale;
    inputs[inputIndex + 6] = sim::isInfantryType(*Type) ? 1.0f : 0.0f;
    int nextIndex = inputIndex + neural::ownInputCount;
    return nextIndex;
}


// `putGoalInputs` writes the way left to the destination, the points ahead on it, the direction to
// the first point, the parking position, and 1 when the straight way to that position is clear.
int putGoalInputs(const sim::Squad_ &Squad,
                  const sim::Unit_ &Unit,
                  span<float, neural::inputCount> inputs,
                  int inputIndex) {

    // Without a field, the inputs of the way ahead are the zeros from `neural::buildInputs`.
    const neural::DistanceField_ *Field = neural::findSquadField(Squad);
    if (Field) {
        float remainingM = neural::getRemainingM(*Field, Unit.position);
        float scaled = remainingM / destinationScaleM;
        inputs[inputIndex] = scaled / (1.0f + fabs(scaled));

        V2 first = Unit.position;
        int pointIndex = inputIndex + 1;
        for (int i = 0; i < goalAheadCount; i++) {
            V2 point = neural::followDistanceField(*Field, Unit.position, goalAheadM[i]);
            if (i == 0)
                first = point;
            pointIndex = putLocalPoint(Unit, point, positionScaleM, inputs, pointIndex);
        }
        // At the destination, the first point is the unit position, which gives no direction.
        V2 offset = vecSub(first, Unit.position);
        V2 direction = vecNormalize(offset, tuning::lengthSquaredEpsilon, V2{});
        V2 local = vecToFacingFrame(direction, Unit.heading);
        inputs[pointIndex] = local.x;
        inputs[pointIndex + 1] = local.y;
    }
    int nextIndex = inputIndex + 1 + 2 * goalAheadCount + 2;
    nextIndex = putLocalPoint(Unit, Unit.parkingPosition, positionScaleM, inputs, nextIndex);
    inputs[nextIndex] = maps::isWayClear(Unit, Unit.parkingPosition) ? 1.0f : 0.0f;
    nextIndex++;
    return nextIndex;
}


// `putSquadInputs` writes the center, mean velocity, spread beyond that of the parking layout, and
// unit count of `Squad`, its lowest top speed over that of `Unit`, and the slot of `Unit`.
int putSquadInputs(const sim::Squad_ &Squad,
                   const sim::Unit_ &Unit,
                   span<float, neural::inputCount> inputs,
                   int inputIndex) {

    SquadSummary_ Summary = summarizeSquad(Squad);

    // TODO: set `spreadReference` in the mod too, where it is 0, unlike in training.
    float excess = Summary.spread - Squad.spreadReference;
    float scaled = excess / spreadScaleM;
    V2 slot = neural::findSlotNearCenter(Unit, Summary.center);

    int nextIndex = putLocalPoint(Unit, Summary.center, positionScaleM, inputs, inputIndex);
    nextIndex = putLocalVelocity(Unit, Summary.velocity, inputs, nextIndex);
    inputs[nextIndex] = scaled / (1.0f + fabs(scaled));
    inputs[nextIndex + 1] = Squad.unitCount / squadSizeScale;
    inputs[nextIndex + 2] = Summary.slowestTopSpeed / Unit.topSpeed;
    nextIndex = putLocalPoint(Unit, slot, positionScaleM, inputs, nextIndex + 3);
    return nextIndex;
}


// `putTerrainInputs` casts rays evenly around `Unit`, clockwise from its heading: an input is 0
// for a free ray and 1 for terrain at the unit. The last is the distance to blocking terrain.
//
//   Ray indexes, facing along the heading (16 rays, one every 22.5 degrees, even ones shown):
//
//               0
//          14   ^   2
//               |
//      12 ------o------ 4
//               |
//          10       6
//               8
//
int putTerrainInputs(const sim::Unit_ &Unit,
                     span<float, neural::inputCount> inputs,
                     int inputIndex) {

    int terrainClass = Unit.type->terrainClass;
    float stepAngle = 2.0f * pi / neural::rayCount;
    for (int i = 0; i < neural::rayCount; i++) {
        float angle = Unit.angle + i * stepAngle;

        V2 direction = V2{
            .x = sin(angle),
            .y = cos(angle),
        };
        float freeDist =
            route::measureFreeDistance(Unit.position, direction, terrainClass, rayLengthM);
        inputs[inputIndex + i] = 1.0f - freeDist / rayLengthM;
    }
    // The clearance is capped at the ray length to keep the input within 0..1.
    int cellX = sim::getCellCoordinate(Unit.position.x);
    int cellY = sim::getCellCoordinate(Unit.position.y);
    float clearance = maps::getClearanceM(cellX, cellY, terrainClass);
    float capped = fmin(clearance, rayLengthM);
    inputs[inputIndex + neural::rayCount] = capped / rayLengthM;
    int nextIndex = inputIndex + neural::terrainInputCount;
    return nextIndex;
}


// `insertNearest` inserts `candidateIndex` into `nearestIndexes`, sorted by ascending
// `nearestDist` (`tuning::largeValue` when empty), and drops the farthest entry or the candidate.
void insertNearest(span<int> nearestIndexes,
                   span<float> nearestDist,
                   int candidateIndex,
                   float candidateDist) {

    int count = ssize(nearestIndexes);
    int placeIndex = count;
    while (placeIndex > 0 && nearestDist[placeIndex - 1] > candidateDist) {
        placeIndex--;
    }
    if (placeIndex == count)
        return;

    for (int i = count - 1; i > placeIndex; i--) {
        nearestIndexes[i] = nearestIndexes[i - 1];
        nearestDist[i] = nearestDist[i - 1];
    }
    nearestIndexes[placeIndex] = candidateIndex;
    nearestDist[placeIndex] = candidateDist;
}


// `putNeighborInputs` writes for each nearest unit: 1 for presence, position, velocity, body gap,
// radius, 1 if in the same squad, and 1 if parked. The inputs of an empty entry are all zero.
int putNeighborInputs(int index, span<float, neural::inputCount> inputs, int inputIndex) {
    int nearestIndexes[neural::neighborCount];
    float nearestGaps[neural::neighborCount];
    ranges::fill(nearestIndexes, noNeighbor);
    ranges::fill(nearestGaps, tuning::largeValue);
    for (int i = 0; i < sim::UnitCount; i++) {
        if (i == index || sim::Units[i].isCarried)
            continue;
        V2 offset = vecSub(sim::Units[i].position, sim::Units[index].position);
        if (vecLenSquared(offset) > squared(neighborRangeM))
            continue;

        // The gap is negative when two bodies overlap, so that overlapping units sort first.
        float gap = vecLen(offset) - sim::Units[index].type->radius - sim::Units[i].type->radius;
        insertNearest(nearestIndexes, nearestGaps, i, gap);
    }
    for (int i = 0; i < neural::neighborCount; i++) {
        int entryIndex = inputIndex + i * neural::neighborInputCount;
        int otherIndex = nearestIndexes[i];
        if (otherIndex == noNeighbor)
            break;

        float scaledGap = nearestGaps[i] / gapScaleM;
        int otherSquadIndex = sim::Units[otherIndex].squadIndex;
        bool isParked =
            sim::Units[otherIndex].isStopped || !sim::isSquadBusy(sim::Squads[otherSquadIndex]);

        inputs[entryIndex] = 1;
        putLocalPoint(sim::Units[index], sim::Units[otherIndex].position, neighborScaleM, inputs,
                      entryIndex + 1);
        putLocalVelocity(sim::Units[index], sim::Units[otherIndex].velocity, inputs,
                         entryIndex + 3);
        inputs[entryIndex + 5] = scaledGap / (1.0f + fabs(scaledGap));
        inputs[entryIndex + 6] = sim::Units[otherIndex].type->radius / radiusScaleM;
        inputs[entryIndex + 7] = otherSquadIndex == sim::Units[index].squadIndex ? 1.0f : 0.0f;
        inputs[entryIndex + 8] = isParked ? 1.0f : 0.0f;
    }
    int nextIndex = inputIndex + neural::neighborCount * neural::neighborInputCount;
    return nextIndex;
}


// `putOneSquadInputs` writes for squad `Other`: 1 for presence, its center, velocity, lowest top
// speed, 1 if parked, destination, area center and radius, points ahead, and arrival time.
void putOneSquadInputs(const sim::Unit_ &Unit,
                       const sim::Squad_ &Other,
                       span<float, neural::inputCount> inputs,
                       int inputIndex) {

    SquadSummary_ Summary = summarizeSquad(Other);

    // The destination and the field of a parked squad belong to its previous order.
    V2 destination = Summary.areaCenter;
    const neural::DistanceField_ *Field = nullptr;
    if (!Summary.isParked) {
        destination = Other.destination;
        Field = neural::findSquadField(Other);
    }
    inputs[inputIndex] = 1;
    int nextIndex = putLocalPoint(Unit, Summary.center, squadScaleM, inputs, inputIndex + 1);
    nextIndex = putLocalVelocity(Unit, Summary.velocity, inputs, nextIndex);
    inputs[nextIndex] = Summary.slowestTopSpeed / speedScale;
    inputs[nextIndex + 1] = Summary.isParked ? 1.0f : 0.0f;
    nextIndex = putLocalPoint(Unit, destination, destinationScaleM, inputs, nextIndex + 2);
    nextIndex = putLocalPoint(Unit, Summary.areaCenter, squadScaleM, inputs, nextIndex);
    inputs[nextIndex] = Summary.areaRadius / areaScaleM;
    nextIndex++;

    // A squad without a field counts as standing at its center, with an arrival time of 0.
    float arrivalSec = 0;
    for (int i = 0; i < otherAheadCount; i++) {
        V2 point = Summary.center;
        if (Field)
            point = neural::followDistanceField(*Field, Summary.center, otherAheadM[i]);
        nextIndex = putLocalPoint(Unit, point, squadScaleM, inputs, nextIndex);
    }
    if (Field) {
        float remainingM = neural::getRemainingM(*Field, Summary.center);
        arrivalSec = remainingM / Summary.slowestTopSpeed;
    }
    float scaled = arrivalSec / arrivalScaleSec;
    inputs[nextIndex] = scaled / (1.0f + fabs(scaled));
}


// `putOtherSquadsInputs` writes one entry for each of the nearest other squads. The inputs
// of an empty entry are all zero.
void putOtherSquadsInputs(const sim::Unit_ &Unit,
                          span<float, neural::inputCount> inputs,
                          int inputIndex) {

    int nearestIndexes[neural::otherSquadCount];
    float nearestDist[neural::otherSquadCount];
    ranges::fill(nearestIndexes, sim::noSquad);
    ranges::fill(nearestDist, tuning::largeValue);
    for (int i = 0; i < sim::SquadCount; i++) {
        // `neural::getMemberCenter` divides by the unit count, so that empty squads are skipped.
        if (i == Unit.squadIndex || sim::Squads[i].unitCount == 0)
            continue;
        V2 center = neural::getMemberCenter(sim::Squads[i], false);
        float dist = vecLen(vecSub(center, Unit.position));
        insertNearest(nearestIndexes, nearestDist, i, dist);
    }
    for (int i = 0; i < neural::otherSquadCount; i++) {
        int entryIndex = inputIndex + i * neural::otherSquadInputCount;
        int squadIndex = nearestIndexes[i];
        if (squadIndex == sim::noSquad)
            break;

        putOneSquadInputs(Unit, sim::Squads[squadIndex], inputs, entryIndex);
    }
}

}        // --------------------- END namespace ---------------------


// `neural::getMemberCenter` returns the mean position of the squad members, or the mean of their
// final parking positions when `isAtParkingPositions` is true. The squad must have members.
V2 neural::getMemberCenter(const sim::Squad_ &Squad, bool isAtParkingPositions) {
    int endIndex = Squad.firstUnitIndex + Squad.unitCount;
    V2 sum = {};
    for (int i = Squad.firstUnitIndex; i < endIndex; i++) {
        sum = vecAdd(sum, sim::getMemberPoint(sim::Units[i], isAtParkingPositions));
    }
    V2 center = vecMult(sum, 1.0f / Squad.unitCount);
    return center;
}


// `neural::findSlotNearCenter` moves the unit's parking position with the whole parking layout
// to `center`, turned from the final facing toward the heading along the way ahead.
V2 neural::findSlotNearCenter(const sim::Unit_ &Unit, V2 center) {
    int squadIndex = Unit.squadIndex;
    V2 parkingCenter = neural::getMemberCenter(sim::Squads[squadIndex], true);

    V2 finalFacing =
        vecNormalize(sim::Squads[squadIndex].layoutFacing, tuning::lengthSquaredEpsilon,
                     V2{
                         .x = 0,
                         .y = 1,
                     });

    // Without a field, the way ahead is unknown, and the final facing replaces its heading.
    V2 heading = finalFacing;
    float blendFraction = 0;
    const neural::DistanceField_ *Field = neural::findSquadField(sim::Squads[squadIndex]);
    if (Field) {
        V2 ahead = neural::followDistanceField(*Field, center, slotHeadingAheadM);
        heading = vecNormalize(vecSub(ahead, center), tuning::lengthSquaredEpsilon, finalFacing);
        float remainingM = neural::getRemainingM(*Field, center);
        blendFraction = clampFloat(1.0f - remainingM / slotBlendM, 0.0f, 1.0f);
    }
    // The blend brings the slot to the parking position by the time the squad arrives.
    V2 offset = vecToFacingFrame(vecSub(Unit.parkingPosition, parkingCenter), finalFacing);
    V2 movingSlot = vecAdd(center, vecToMap(offset, heading));
    V2 toParking = vecSub(Unit.parkingPosition, movingSlot);
    V2 slot = vecAdd(movingSlot, vecMult(toParking, blendFraction));
    return slot;
}


// `neural::buildInputs` writes the input groups in the sequence in which neural.h declares their
// sizes, because the trained network expects each input at a fixed index.
void neural::buildInputs(int index, span<float, neural::inputCount> inputs) {
    // The helpers below skip the inputs of missing fields, units, and squads, which must be 0.
    ranges::fill(inputs, 0.0f);

    int squadIndex = sim::Units[index].squadIndex;
    int nextIndex = putOwnInputs(sim::Units[index], inputs, 0);
    nextIndex = putGoalInputs(sim::Squads[squadIndex], sim::Units[index], inputs, nextIndex);
    nextIndex = putSquadInputs(sim::Squads[squadIndex], sim::Units[index], inputs, nextIndex);
    nextIndex = putTerrainInputs(sim::Units[index], inputs, nextIndex);
    nextIndex = putNeighborInputs(index, inputs, nextIndex);
    putOtherSquadsInputs(sim::Units[index], inputs, nextIndex);
}
