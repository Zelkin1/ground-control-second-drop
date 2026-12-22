// This header exposes formation driving to the other pathfinding files. A squad drives along one
// route, and an anchor point advances along it. Each member drives toward a slot placed relative
// to the anchor: in the final parking shape, in lanes beside the route, or in a column.
//
// Route distances are measured along the route from its first point, in meters. Slot offsets
// are (x, y) pairs: `x` points to the right of the forward direction (see `vecTurnRight()`), and
// `y` points forward.
#pragma once

#include <span>
#include <tuple>

#include "sim.h"

// Formation driving: set-up, slots, lanes, steering, and avoidance (the files in formation/).
namespace form {

constexpr float bendSpeedMargin = 0.8f;        // fraction of the turn rate used for bends
constexpr float endBlendM = 25.0f;             // route end where slots blend into parking
constexpr float laneStepM = 2.0f;              // cross-section spacing on routes up to 8 km

// Values for the `avoidedUnits` argument of `form::computeOrcaVelocity()`.
enum class OrcaAvoidedUnits {
    ALL,                   // all nearby units, moving or still
    MOVING_MEMBERS,        // only moving units of the same squad
};

// Lane layout at one route distance; x coordinates are offsets to the right of the route.
struct LaneCrossSection_ {
    float scale;              // x coordinate of the lane per x coordinate of the slot
    float offset;             // x coordinate of the lane for a slot at x coordinate 0
    float middleX;            // x coordinate of the free-space center, and of the column lane
    float minX;               // smallest allowed x coordinate of a lane
    float maxX;               // largest allowed x coordinate of a lane
    bool isWideEnough;        // false where the squad must drive in a column
};

// A `ThreadedSetUp_` holds one formation set-up, and a worker thread runs its smoothing.
struct ThreadedSetUp_ {
    sim::Squad_ *squad;              // squad of the set-up
    uint8_t *grid;                   // grid copy for the worker; allocated once, reused
    sim::StampBox_ *stampBox;        // stamped cells contained in `grid`
    bool isWaiting;                  // set by the caller while the set-up is unfinished
};

// `form::computeOrcaVelocity` returns the velocity nearest `preferredVelocity`, up to top speed,
// that avoids nearby `avoidedUnits` (ORCA, optimal reciprocal collision avoidance).
V2 computeOrcaVelocity(int unitIndex, V2 preferredVelocity, OrcaAvoidedUnits avoidedUnits);

// `form::stepAsideForMembers` returns the steering command that moves the stopped unit `index`
// aside for moving squad members, else turns it to its facing, as always with `--orca` off.
float stepAsideForMembers(int index);

// `form::allocateLanes` allocates the cross sections of all squads. Call it once, before the first
// `form::setUpLanes`; the cross sections are never freed.
void allocateLanes();

// `form::setUpLanes` measures the free space beside the squad route and lays out the member
// lanes along it. Call it after the route and the member slots are set.
void setUpLanes(sim::Squad_ &Squad, float maxRadius);

// `form::getLaneCrossSection` returns the lane layout at route `distance`, interpolated
// between the stored cross sections.
LaneCrossSection_ getLaneCrossSection(const sim::Squad_ &Squad, float distance);

// `form::doLanesFit` returns true when the lanes are wide enough everywhere between the two
// route distances.
bool doLanesFit(const sim::Squad_ &Squad, float fromDistance, float toDistance);

// `form::isWideEnough` returns true when the formation fits at `point`, facing `forward`, without
// a column. It tests that point alone, on the grid as the caller stamped it, and needs no lanes.
bool isWideEnough(const sim::Squad_ &Squad, V2 point, V2 forward);

// `form::getLanePoint` returns the lane point of `Unit` at route `distance`, or the middle lane
// point in a column. Without `--smoothdriving`, it returns the route point.
V2 getLanePoint(const sim::Squad_ &Squad, const sim::Unit_ &Unit, float distance);

// `form::setUp` prepares a squad to drive its route in formation, in the calling thread, with one
// (x, y) pair per member in `parkingPos` and the final facing at the destination in `facing`.
void setUp(sim::Squad_ &Squad, std::span<const float> parkingPos, V2 facing);

// `form::submitThreadedSmoothing` prepares the squad route and smooths it in a worker, which reads
// `StampBox` when it starts. Set the squad `setUpParkingPositions` and `setUpFacing` first.
void submitThreadedSmoothing(ThreadedSetUp_ &SetUp, sim::StampBox_ &StampBox, sim::Squad_ &Squad);

// `form::finishThreadedSetUp` finishes the formation set-up in the calling thread. Call it
// after `workers::waitForJobs()` returns.
void finishThreadedSetUp(const ThreadedSetUp_ &SetUp);

// `form::advanceAnchor` moves the squad anchor along the route for one tick, and swaps
// member slots when it helps.
void advanceAnchor(sim::Squad_ &Squad);

// `form::findCheapestPermutation` writes the slot of each member to `permutation[member]`,
// so that the total of `costs[member][slot]` is smallest (permutation_solver.cpp).
void findCheapestPermutation(const float costs[][sim::maxMembers],
                             int count,
                             std::span<int, sim::maxMembers> permutation);

// `form::findBottleneckPermutation` writes the slot of each member to `permutation[member]`, so
// that the largest `costs[member][slot]` is smallest; ties go to the smallest sum of squares.
void findBottleneckPermutation(const float costs[][sim::maxMembers],
                               int count,
                               std::span<int, sim::maxMembers> permutation);

// `form::getSlotDistance` returns the route distance of the slot of `Unit`.
float getSlotDistance(const sim::Squad_ &Squad, const sim::Unit_ &Unit);

// `form::getTargetSlot` returns the point that `Unit` drives toward, and the formation direction
// there.
std::tuple<V2, V2> getTargetSlot(const sim::Squad_ &Squad, const sim::Unit_ &Unit);

// `form::projectOntoRoute` returns the route distance of the route point closest to `point`,
// looking only between `fromDistance` and `toDistance`.
float projectOntoRoute(const sim::Squad_ &Squad, V2 point, float fromDistance, float toDistance);

// `form::noteRerouteAnchor` stores the anchor point, and the route tail of vehicles, for the next
// set-up to start at, for a moving re-routing squad with `--smoothroute` on; else it clears both.
void noteRerouteAnchor(sim::Squad_ &Squad);

// `form::steerMember` drives one squad member for one tick, by hand-written rules or by the
// neural driver, depending on the neural switches. It returns the steering command.
float steerMember(int index);

// `form::computeTeacherLabel` writes to `label` the choice of the hand-written rules for unit
// `index`, without changing it: the fraction of top speed (0 to 1) and turn angle / pi (-1 to 1).
void computeTeacherLabel(int index, std::span<float, 2> label);

// `form::steerToward` returns the steering command that turns `Unit` toward the motion
// `direction`. A reversing unit turns its rear toward it.
float steerToward(const sim::Unit_ &Unit, V2 direction);

// `form::resetDetour` clears the detour of `Unit` and restarts its progress check.
void resetDetour(sim::Unit_ &Unit);

// `form::followDetour` steers a member that makes no progress toward `slot` around the obstacle
// along a path from a short search; while on it, it returns true with the next point in `target`.
bool followDetour(const sim::Squad_ &Squad,
                  sim::Unit_ &Unit,
                  V2 slot,
                  float slotDistance,
                  V2 &target);

}
