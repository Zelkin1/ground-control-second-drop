// This header exposes formation driving, squad routes, and squad coordination to the other
// pathfinding files. A squad drives along one route, and an anchor point advances along it. Each
// member drives toward a slot placed relative to the anchor: in the final parking shape, in lanes
// beside the route, or in a column.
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

constexpr float speedTimeConstantSec = 0.1f;         // time to reach a target speed
constexpr float largeValue = 1e9f;                   // start value for minimum searches
constexpr float noLimit = 1e9f;                      // speed cap value that limits nothing
constexpr float lengthSquaredEpsilon = 1e-6f;        // no direction below this squared length
constexpr float bendSpeedMargin = 0.8f;              // fraction of the turn rate used for bends
constexpr float endBlendM = 25.0f;                   // route end where slots blend into parking
// Member lanes beside the route.
constexpr float minFreeProbeM = 30.0f;        // smallest sideways free-space probe length
constexpr float laneStepM = 2.0f;             // cross-section spacing on routes up to 8 km
constexpr float laneMarginM = 1.5f;           // gap kept between outer lanes and blocked cells

// Driving parameters that can differ by faction, returned by `form::getTuning()`.
struct FactionTuning_ {
    float brakeLookSec;                  // look-ahead time of the blocked-heading brake
    float farBendLookSec;                // look-ahead time of the bend speed limit
    float headingTimeConstantSec;        // time constant of proportional steering
    float pursuitSlotM;                  // a member pursues above this slot distance
    float pursuitLookSec;                // look-ahead time of the pursuit target
    float orcaMarginM;                   // extra gap added to unit radii in ORCA
    float squeezedGapM;                  // gap between neighbor members in narrow lanes
    float columnGapRadii;                // column spacing, in largest member radii
    float cornerCutMarginM;              // extra width kept free when corners are cut
    float lagWaitM;                      // the anchor slows down above this member lag
};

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

// `form::countSpacings` returns how many steps of `spacing` fit best into `length`, rounded to
// the nearest count and at least 1.
inline int countSpacings(float length, float spacing) {
    int count = static_cast<int>(std::round(length / spacing));
    if (count < 1)
        return 1;
    return count;
}

// `form::getTuning` returns the driving parameters for the faction of `Type`, as a reference
// into a constant table that is valid for the whole run.
const FactionTuning_ &getTuning(const sim::UnitType_ &Type);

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

// Squad routes: lookup, shortening, and smoothing (route/route.cpp and route/smoothing.cpp).
namespace route {

constexpr float epsilonM = 1e-3f;                // shorter route segments count as zero length
constexpr float freeDistanceStepM = 0.5f;        // probe step of `route::measureFreeDistance()`

// `route::getPoint` returns the route point at route `distance` and the unit direction of the
// route segment there. Distances outside the route are clamped to its ends.
std::tuple<V2, V2> getPoint(const sim::Squad_ &Squad, float distance);

// `route::getExtendedPoint` returns the route point at route `distance`; beyond both ends, the
// route continues in a straight line.
V2 getExtendedPoint(const sim::Squad_ &Squad, float distance);

// `route::getFormationDirection` returns the formation forward direction at route `distance`, the
// chord over a few meters around it, and the route point there.
std::tuple<V2, V2> getFormationDirection(const sim::Squad_ &Squad, float distance);

// `route::measureFreeDistance` returns the distance from `point` along the unit vector `direction`
// to the first cell that `terrainClass` cannot pass, or `maxDistance` when there is none.
float measureFreeDistance(V2 point, V2 direction, int terrainClass, float maxDistance);

// `route::moveStart` moves the route start behind `center` by the mean parking offset, to center
// the formation, else to `center`. If neither point can start the route, the start is not moved.
void moveStart(sim::Squad_ &Squad,
               std::span<const float> parkingPos,
               V2 facing,
               V2 center,
               int terrainClass);

// `route::shorten` drops route points that a clear band of half width `maxRadius` skips, then
// slides each corner along the next segment while a wider band from the preceding point is clear.
void shorten(sim::Squad_ &Squad, float maxRadius, int terrainClass);

// `route::takeShorterCentered` searches a route from `center`, not the front member, and takes it
// when clearly shorter than the current route. `cornerGap` goes to the game path search.
void takeShorterCentered(sim::Squad_ &Squad,
                         std::span<const float> parkingPos,
                         V2 facing,
                         V2 center,
                         float maxRadius,
                         int terrainClass,
                         float cornerGap);

// `route::addLeadInPoints` inserts a turning arc of `turnRadius` after the route start, so that a
// squad moving along `direction` turns smoothly. A blocked arc, or one with no room, is not added.
void addLeadInPoints(sim::Squad_ &Squad,
                     V2 direction,
                     float turnRadius,
                     float maxRadius,
                     int terrainClass);

// `route::smooth` replaces the squad route with a smooth curve, unless it lacks body clearance or
// has a hairpin bend. `fullSpeedMinRadius` is the members' smallest turn radius at top speed.
void smooth(sim::Squad_ &Squad,
            float maxRadius,
            float halfWidth,        // half width of the formation
            float fullSpeedMinRadius,
            int terrainClass);

// `route::tryStartAt` replaces the first route point with `point` when `terrainClass` can pass
// it and the line to the second route point is clear. Returns true when the start was moved.
bool tryStartAt(sim::Squad_ &Squad, V2 point, int terrainClass);

// `route::isBandClear` returns whether `terrainClass` can pass a band of `halfWidth` around the
// segment from `from` to `to`, testing only the center line and the two edges, not between them.
bool isBandClear(V2 from, V2 to, float halfWidth, int terrainClass);

}

// Squad coordination (coordination/coordination.cpp).
namespace coord {

// `coord::measureShape` returns the forward reach and half width of the slots of `Squad`, the
// route distance of its rear member edge, and the top speed of its slowest member.
std::tuple<float, float, float, float> measureShape(const sim::Squad_ &Squad);

// `coord::coordinateSquads` sets the speed cap of each squad for the current tick from its yield
// speed cap, and pauses coordination for a squad that the cap held nearly still for too long.
void coordinateSquads();

}
