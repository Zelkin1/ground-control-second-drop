// Only the simulator uses these declarations: the game image and map loads, the unit and squad
// mechanics of game/, map tools, unit types and profiles, scenarios, rollout recording, the
// result table, and the replay trace. They are kept out of sim.h, because the game mod also
// compiles sim.h.
#pragma once

#include <cstdio>

#include "sim.h"

namespace gc {

// `gc::load` maps `gc.exe` at its base address and runs its setup, so that game code can run
// (game/game_image.cpp). Returns false when the file cannot be read or mapped.
[[nodiscard]] bool load(const char *p_Path);

}

// On/off switches that only the simulator reads (sim.cpp; docs/SIMULATOR_SWITCHES.md).
namespace switches {

extern bool IsGameLayoutOn;           // final positions ignore parked units, as in the game
extern bool IsParkedPushOn;           // units without an order are pushed out of overlaps
extern bool IsFullSearchOn;           // each path search finishes within one tick
extern bool IsSquadFriendOn;          // base game avoidance: only squad members are friends
extern bool IsSquadBoardingOn;        // a whole squad boards a carrier with its first member
extern bool
    IsParallelNeuralSearchOn;        // neural route searches run on several processor cores

}

// Unit movement along routes (game/movement.cpp).
namespace movement {

// `movement::setMove` starts `unit` on `route`, with `parking_pos` in place of the route end.
// A unit without a path to the first waypoint stays where it is.
void setMove(sim::Unit_ &unit, std::span<const V2> route, V2 facing, V2 parking_pos);

// `movement::stopAt` makes `unit` drive to `point` and stop there, within its last waypoint reach.
void stopAt(sim::Unit_ &unit, V2 point);

// `movement::tickMover` steers and accelerates one unit for one tick, in the current avoidance
// mode.
void tickMover(int index);

}

// Boarding of carriers (game/boarding.cpp).
namespace board {

// `board::isChasing` tells whether a unit still heads for its carrier.
bool isChasing(const sim::Unit_ &unit);

// `board::boardIfClose` puts the unit inside its carrier once it comes within 2 carrier radii.
void boardIfClose(sim::Unit_ &unit);

// `board::aimAtCarrier` sets the carrier position as the unit waypoint.
void aimAtCarrier(sim::Unit_ &unit);

// `board::rideInCarrier` moves the unit along with its carrier.
void rideInCarrier(sim::Unit_ &unit);

// `board::findChasedCarrier` returns the carrier that the first member of `squad` chases with
// `--formationboarding`, or `nullptr`.
const sim::Unit_ *findChasedCarrier(const sim::Squad_ &squad);

// `board::hasCarrierLeft` tells whether the carrier is more than 2 carrier radii from the squad
// destination.
bool hasCarrierLeft(const sim::Squad_ &squad, const sim::Unit_ &carrier);

// `board::replanCarrierChase` starts a route search toward the carrier once it has left, at most
// once per `carrierReplanSec` before the route end, and returns true when it starts one.
bool replanCarrierChase(sim::Squad_ &squad);

}

// Unit physics (game/physics.cpp).
namespace physics {

// `physics::turn` turns the unit by `steering` (clamped to -1..1) times its turn rate per tick.
void turn(sim::Unit_ &unit, float steering);

// `physics::applyFriction` slows the unit down and caps its speed at the top speed.
void applyFriction(sim::Unit_ &unit);

// `physics::integrate` moves the unit by its velocity and pushes it out of other units and
// blocking terrain.
void integrate(int index);

}

// Squad orders and updates (game/squad.cpp).
namespace squad {

// `squad::orderMove` gives `squad` a move order to `destination` and starts its
// route search. `squad::route_search_count` counts the started searches.
void orderMove(sim::Squad_ &squad, V2 destination);

extern int route_search_count;

// `squad::update` runs one tick of a squad: its route search and set-up, its anchor, its
// re-routes, and its arrival.
void update(sim::Squad_ &squad);

// `squad::finishThreadedSetUps` waits for the route set-ups that run on worker threads
// (`--setupthreads`) and starts the moves of their squads.
void finishThreadedSetUps();

// `squad::planNeuralRoutes` runs the route searches of all squads that got an order in the current
// tick on the worker threads (`--neuralparallel`), and starts their moves.
void planNeuralRoutes();

}

namespace finder {

// `finder::listTestRoutes` tries `try_count` random medium tank routes on the map `p_Name`, and
// prints each path's ends, path-to-straight length ratio, turn count, and narrowest passage.
void listTestRoutes(const char *p_Name, int try_count);

// `finder::searchTestRoute` searches a path for `type` from `start` to `end` with the game search,
// backward when forward fails, into `sim::PathPoints`, and returns its point count or 0.
int searchTestRoute(V2 start, V2 end, const sim::UnitType_ &type);

// `finder::drawMapPoint` returns a random point on the map, drawn uniformly, and advances
// `random_state`.
V2 drawMapPoint(uint32_t &random_state);

}

namespace check {

// `check::checkPath` compares `search_count` random searches of the game code and its C++ copy
// on `p_MapNameToCheck`, and prints the totals and differences, never reset between calls.
void checkPath(const char *p_MapNameToCheck, int search_count);

}

// Unit profiles (`--profile`), the armor profiles of the game.
enum class Profile { BALANCED, DEFENSIVE, OFFENSIVE, SPEED, COUNT };

// Names that `--faction` and `--profile` accept, indexed by `Faction` and `Profile`.
extern const char *const factionName[static_cast<int>(sim::Faction::COUNT)];
extern const char *const profileName[static_cast<int>(Profile::COUNT)];

// Factor that each profile applies to the top speed of a unit when the unit spawns.
extern const float profileSpeedModifier[static_cast<int>(Profile::COUNT)];

// Unit types that the scenarios use: Crayven types, and the Order type `faithful`. No Crayven
// type has the same squad size as `faithful`. The other types of the other factions are reached
// through `units::getFactionType`.
extern const sim::UnitType_ mediumTank;
extern const sim::UnitType_ lightTank;
extern const sim::UnitType_ heavyTank;
extern const sim::UnitType_ marine;
extern const sim::UnitType_ commandApc;
extern const sim::UnitType_ scoutVehicle;
extern const sim::UnitType_ artilleryVehicle;
extern const sim::UnitType_ jaeger;
extern const sim::UnitType_ faithful;

namespace units {

// `units::getFactionType` returns the unit type of `faction` that has the same role as the
// Crayven type `type`. A type that is not a Crayven type is returned unchanged.
const sim::UnitType_ *getFactionType(const sim::UnitType_ &type, sim::Faction faction);

}

// Formation layouts of the scenario squads (`--layout`).
enum class Layout { SQUARE, LINE, COUNT };

// Names that `--layout` accepts, indexed by `Layout`.
extern const char *const layoutName[static_cast<int>(Layout::COUNT)];

// Speed boost of the scenarios (`--boost`, `--boostcycle`, `--booststagger`).
constexpr float noBoost = -1e9f;            // start time that turns the boost off
constexpr float noBoostCycle = 0.0f;        // cycle length for one boost, without pauses


namespace scen {

// Number of scenarios, and number of those that run when no scenario is named.
constexpr int scenarioCount = 19;
constexpr int runOrderCount = 15;

// Command-line variants that apply to all scenarios.
struct Variant {
    sim::Faction faction = sim::Faction::CRAYVEN;        // `--faction` value
    int max_member_count = 0;                            // `--members` limit, or 0 for full squads
    Layout layout = Layout::SQUARE;                      // `--layout` value
    Profile profile = Profile::BALANCED;                 // `--profile` value
    float boost_start_sec = noBoost;                     // start of the first squad boost
    float boost_cycle_sec = noBoostCycle;                // length of each boost and of each pause
    // Delay of each squad boost after the boost of the squad with the next lower index.
    float boost_stagger_sec = 0;
};

// `scen::updateSpeedEffects` sets the top speed and acceleration of each unit for the current
// tick, from the base values, the boosts of `variant`, and the reverse speed limit.
void updateSpeedEffects(const Variant &variant);

// Scenario names, descriptions, and the scenarios that run when none is named.
extern const char *const
    scenariosName[scenarioCount];        // name on the command line and in the results
extern const char *const scenariosDescription[scenarioCount];        // description in the trace
extern const int runOrder[runOrderCount];        // scenarios in their run order

// First orders of the scenario, indexed by squad.
extern V2 order_facings[sim::maxSquads];        // zero: the move order sets the facing
extern bool has_order[sim::maxSquads];
extern float order_sec[sim::maxSquads];        // order time if above 0, else the start

// `scen::setUp` loads the map of a scenario and places its squads and orders, as `variant` sets
// them: exactly for seed 0, else moved by small random amounts, in a sequence per scenario.
void setUp(int scenario_index, unsigned seed, const Variant &variant);

// `scen::giveDueOrders` gives the scenario orders that are due in the current tick, and on the
// first tick (`is_first_tick`) also the first orders without a delay.
void giveDueOrders(bool is_first_tick);

// `scen::hasPendingOrder` tells whether any scenario order is still waiting for its time.
bool hasPendingOrder();

// `scen::addSquad` adds a parked squad in the game layout of `formation_type` at `row_center`,
// facing `direction`, and exits the program when the layout fails.
void addSquad(const Variant &variant,
              const sim::UnitType_ &unit_type,
              int member_count,
              V2 row_center,
              V2 direction,
              int formation_type);

// `scen::isFreeSpot` tells whether a unit of `radius` and `terrain_class` can start at `point`:
// on a cell passable for its class, a small gap from all units placed so far.
bool isFreeSpot(V2 point, float radius, int terrain_class);

// `scen::setOrder` sets the first order of a squad, given on the first tick unless the
// scenario also sets a delay in `order_sec`.
void setOrder(int index, V2 destination);

// `scen::setSecondOrder` sets an order that replaces the current one at `sec`.
void setSecondOrder(int index, float sec, V2 destination);

// `scen::clear` removes all units, squads, and scenario orders.
void clear();

}

namespace train {

// `train::setUpOrders` places random squads and orders for the neural network training
// run of `seed`. It draws the run again, up to a limit, until at least one squad has an order.
void setUpOrders(const scen::Variant &variant, unsigned seed);

}

// Rollout file (`--rollout`) for training the neural network. For each unit that the network
// drives, it holds one record per network decision, with the network inputs and outputs, the
// decision of the hand-made driving as labels, and the reward since the previous decision.
namespace rollout {

// `rollout::recordTick` and `rollout::endRun` write to the open rollout file `p_File`, and do
// nothing when it is `nullptr`.
void beginRun(int run_index);
void recordTick(FILE *p_File);
void endRun(FILE *p_File);

}

namespace sim {

// Default tick length: the frame length in the mod logs, 5.3 to 5.8 ms.
constexpr float gameFrameSec = 0.0056f;
// A unit keeps avoiding for this many ticks after it meets a blocker or slides along terrain.
constexpr int avoidTicks = 5;

extern float PathPoints[2 * maxWaypoints];        // x, y pairs, from `gc::getSearchPath`

// Mode names that the command line and the output use.
extern const char *const modeName[static_cast<int>(AvoidMode::COUNT)];

// `sim::loadMap` loads the grid of the map `p_Name` into the game grid and selects its clearance
// fields (sim.cpp). It exits the program when the map file is missing or has the wrong size.
void loadMap(const char *p_Name);

// `sim::isInsideMap` tells whether `point` lies at least `margin` inside each map edge.
inline bool isInsideMap(V2 point, float margin) {
    float high = gc::mapSideM - margin;
    bool is_above_low = point.x >= margin && point.y >= margin;
    return is_above_low && point.x <= high && point.y <= high;
}

}

namespace metrics {

// `metrics::measure` updates the measurements of all units and squads after a tick, for the
// result table.
void measure();

// `metrics::printResultHeader` prints the column names of the result table.
void printResultHeader();

// Replay trace: `metrics::beginTraceRun` starts the run object, `metrics::writeTraceFrame` adds
// one frame of unit positions, and `metrics::reportSquads` closes the run object.
void beginTraceRun(FILE *p_TraceFile, int scenario_index);
void writeTraceFrame(FILE *p_TraceFile, bool is_first);

// `metrics::reportSquads` prints the result row of each squad with an order. While `p_TraceFile`
// is open, it adds the squads and the terrain cells around the run to the trace.
void reportSquads(FILE *p_TraceFile, int scenario_index);

}
