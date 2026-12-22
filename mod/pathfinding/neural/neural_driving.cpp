#include <algorithm>

#include "neural.h"
#include "distance_field.h"
#include "formation.h"
#include "mover_steps.h"
#include "tuning.h"

using namespace std;

namespace {

// Order time of each unit's squad at its most recent decision; a changed time means a new order.
constinit float UnitsDecisionOrderSec[sim::maxUnits] = {};


// `recordDueDecision` returns whether a decision of unit `index` is due, and stores its inputs and
// teacher labels if so: when the squad order time is not `decidedOrderSec`, or every few frames.
bool recordDueDecision(int index, float &decidedOrderSec) {
    int squadIndex = sim::Units[index].squadIndex;
    float orderTimeSec = sim::Squads[squadIndex].orderTimeSec;

    // Adding the unit index spreads the decisions over the frames. TODO: confirm why.
    int frameInterval = max(neural::FramesPerDecision, 1);
    int phase = (neural::FrameCount + index) % frameInterval;
    if (orderTimeSec == decidedOrderSec && phase != 0)
        return false;

    decidedOrderSec = orderTimeSec;
    neural::buildInputs(index, neural::UnitsDecisionInputs[index]);
    if (neural::ActiveTeacherMode != neural::TeacherMode::OFF)
        form::computeTeacherLabel(index, neural::UnitsDecisionLabels[index]);

    // Builds outside mod/ detect a new decision by its changed count.
    neural::UnitsDecisionCount[index]++;
    return true;
}


// `isStopDue` tells whether `Unit` must stand still: its squad does not move, as while its
// route is searched, or the unit has reached its final parking position.
bool isStopDue(const sim::Unit_ &Unit) {
    if (sim::Squads[Unit.squadIndex].state != sim::SquadState::MOVING)
        return true;

    // The base game also stops a unit within `reachLast` of its last waypoint, at any speed.
    float distance = vecLen(vecSub(Unit.parkingPosition, Unit.position));
    bool isInReach = distance <= Unit.reachLast;
    return isInReach;
}

}        // --------------------- END namespace ---------------------


constinit int neural::FramesPerDecision = 7;
constinit int neural::FrameCount = 0;
constinit bool neural::IsSamplingOn = false;
constinit int neural::UnitsDecisionCount[sim::maxUnits] = {};
constinit float neural::UnitsDecisionInputs[sim::maxUnits][neural::inputCount] = {};
constinit float neural::UnitsDecisionLabels[sim::maxUnits][neural::outputCount] = {};
constinit float neural::UnitsDecisionOutputs[sim::maxUnits][neural::outputCount] = {};
constinit neural::TeacherMode neural::ActiveTeacherMode = neural::TeacherMode::OFF;


// `neural::isPlanningActive` returns false in both teacher modes: `driveByHand()` (steering.cpp)
// computes the labels from the set-up, anchor, coordination, and re-routes of hand-made planning.
bool neural::isPlanningActive() {
    bool isPlanning =
        neural::isPathingActive() && neural::ActiveTeacherMode == neural::TeacherMode::OFF;
    return isPlanning;
}


// `neural::isHandMadePlanningActive` returns true in the formation modes, unless neural planning
// is active.
bool neural::isHandMadePlanningActive() {
    bool isHandMade = sim::isFormationMode() && !neural::isPlanningActive();
    return isHandMade;
}


// `neural::resetPathing` forgets the distance fields, and sets each stored order time to a value
// that no order has, so that the first order of each unit triggers a decision at once.
void neural::resetPathing() {
    ranges::fill(UnitsDecisionOrderSec, sim::notStartedSec);
    neural::forgetDistanceFields();
}


// `neural::recordTeacherDecision` records decisions as often as the network makes them while it
// drives, but also within the parking reach, where the network makes none.
void neural::recordTeacherDecision(int index) {
    if (!recordDueDecision(index, UnitsDecisionOrderSec[index]))
        return;

    // Builds outside mod/ save the outputs, which could still hold those of an earlier decision.
    ranges::fill(neural::UnitsDecisionOutputs[index], 0.0f);
}


// `neural::driveWithPathing` turns a stopped unit toward its final facing. A driving unit follows
// the target speed and direction of its most recent decision, computed from the network outputs.
float neural::driveWithPathing(int index) {
    if (isStopDue(sim::Units[index])) {
        sim::Units[index].isStopped = true;
        float steering = mover::steerTo(sim::Units[index], sim::Units[index].facing);
        return steering;
    }
    if (recordDueDecision(index, UnitsDecisionOrderSec[index])) {
        neural::runNetwork(neural::UnitsDecisionInputs[index], neural::UnitsDecisionOutputs[index],
                           neural::IsSamplingOn);

        // The training bounds the outputs the same way: speed fraction 0..1, and turn -pi..pi.
        float speedFraction = (1.0f + tanhf(neural::UnitsDecisionOutputs[index][0])) / 2.0f;
        sim::Units[index].targetSpeed = speedFraction * sim::Units[index].topSpeed;

        // The product is its own statement, so that no fused multiply-add changes the angle.
        float turnRad = pi * tanhf(neural::UnitsDecisionOutputs[index][1]);
        float angle = sim::Units[index].angle + turnRad;

        sim::Units[index].targetDirection = V2{
            .x = sin(angle),
            .y = cos(angle),
        };
    }
    mover::accelerateTowardSpeed(sim::Units[index], sim::Units[index].targetSpeed,
                                 tuning::speedTimeConstantSec);
    float steering = form::steerToward(sim::Units[index], sim::Units[index].targetDirection);
    return steering;
}
