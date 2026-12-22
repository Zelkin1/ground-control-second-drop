// This file holds the building blocks of a unit's movement for one tick: path search, steering
// toward a direction, and acceleration along the direction the unit drives in.

#include <optional>
#include <span>

#include "sim.h"
#include "coordination.h"
#include "mover_steps.h"
#include "fast_math.h"

using namespace std;


// `mover::getCornerGap` returns the gap that a unit's path search keeps from blocked cell corners:
// one unit diameter, as in the base game. TODO: confirm why the game uses a diameter.
float mover::getCornerGap(const sim::Unit_ &Unit) {
    float gap = 2.0f * Unit.type->radius;
    return gap;
}


// `mover::searchForwardThenBackward` runs a game path search, then a backward one when the first
// fails or expands `budget` nodes, as in the base game. TODO: confirm when the second succeeds.
optional<int> mover::searchForwardThenBackward(V2 from,
                                               V2 to,
                                               int terrainClass,
                                               float gap,
                                               float tolerance,
                                               int budget,
                                               span<float> points) {

    gc::SearchRequest_ Search;
    gc::initSearch(Search);
    gc::startSearch(Search, gc::searchForward, from.x, from.y, to.x, to.y, terrainClass, gap,
                    tolerance);
    bool isFound = gc::updateSearch(Search, budget) == gc::SearchStatus::FOUND;
    if (!isFound) {
        gc::startSearch(Search, gc::searchBackward, from.x, from.y, to.x, to.y, terrainClass, gap,
                        tolerance);
        isFound = gc::updateSearch(Search, budget) == gc::SearchStatus::FOUND;
    }

    optional<int> pointCount;
    if (isFound)
        pointCount = gc::getSearchPath(Search, points);
    gc::releaseSearch(Search);
    return pointCount;
}


// `mover::searchPath` runs `mover::searchForwardThenBackward` from the unit to `destination`,
// with the cells of parked squads blocked during the search.
optional<int> mover::searchPath(const sim::Unit_ &Unit,
                                V2 destination,
                                float tolerance,
                                int budget,
                                span<float> points) {

    float gap = mover::getCornerGap(Unit);
    coord::stampParkedForSearch(sim::Squads[Unit.squadIndex], Unit.position, destination);
    optional<int> pointCount = mover::searchForwardThenBackward(
        Unit.position, destination, Unit.type->terrainClass, gap, tolerance, budget, points);
    coord::unstampParked();
    return pointCount;
}


// `mover::steerTo` returns the steering input in [-1, 1] that turns the heading to `direction`
// like the game's `SteerTo` (0x511400): -1 when `direction` is counterclockwise, with y up.
//
//   Map view, north up, with the heading pointing north:
//
//   direction to the left   \     ^ heading     /   direction to the right
//   gives -1                 \    |           /     gives +1
//                             \   |         /
//                                 o
//
float mover::steerTo(const sim::Unit_ &Unit, V2 direction) {
    // The final facing of an order can be zero. TODO: confirm when.
    float length2 = vecLenSquared(direction);
    if (length2 == 0.0f)
        return 0.0f;

    bool isLeft = direction.x * Unit.heading.y < direction.y * Unit.heading.x;
    float side = isLeft ? -1.0f : 1.0f;
    float alignment = vecDot(direction, Unit.heading);

    // As in `SteerTo`, 1 - cos^6 of the angle is small near alignment and is 1 at 90 degrees.
    if (alignment >= 0.0f) {
        float cos2 = squared(alignment) / length2;
        float steering = side * (1.0f - squared(cos2) * cos2);
        return steering;
    }
    return side;
}


// `mover::accelerate` adds one tick of acceleration along `direction`, the drive direction of the
// unit, scaled by `throttle`.
void mover::accelerate(sim::Unit_ &Unit, V2 direction, float throttle) {
    float speedGain = Unit.acceleration * sim::TickSec * throttle;
    Unit.velocity = vecAdd(Unit.velocity, vecMult(direction, speedGain));
}


// `mover::accelerateTowardSpeed` picks the throttle that would close the gap to `targetSpeed`
// over `timeConstantSec`, clamped to [0, 1], so that only friction slows the unit.
void mover::accelerateTowardSpeed(sim::Unit_ &Unit, float targetSpeed, float timeConstantSec) {
    V2 direction = sim::getDriveDirection(Unit);
    float speed = vecDot(Unit.velocity, direction);
    float closingAcceleration = (targetSpeed - speed) / timeConstantSec;

    // The friction applied later in the tick would otherwise hold the speed below `targetSpeed`.
    float neededAcceleration = closingAcceleration + Unit.type->friction;
    float throttle = neededAcceleration / Unit.acceleration;
    mover::accelerate(Unit, direction, clampFloat(throttle, 0.0f, 1.0f));
}
