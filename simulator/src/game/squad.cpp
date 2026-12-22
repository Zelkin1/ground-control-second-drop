#include <cstring>
#include <new>
#include <span>

#include "simulator.h"
#include "formation.h"
#include "coordination.h"
#include "mover_steps.h"
#include "tuning.h"
#include "gc_movement.h"
#include "neural.h"
#include "distance_field.h"
#include "grid.h"
#include "path_search.h"
#include "segment.h"
#include "workers.h"

using namespace std;

// Squad orders: this file runs the route search at an order, sets up the move (final parking
// positions and the routes of the members), and handles the arrival. It copies the game's squad
// (see docs/game/movement.md) and adds the set-ups of the formation modes and of neural pathing.

namespace {

constexpr int squadSearchBudget = 60;        // expansions per tick, as in the game
// The route ends exactly at the destination.
constexpr float squadSearchToleranceM = 0.0f;
// Shorter facings become zero, as in the game.
constexpr float minFacingLengthSquared = 1e-5f;
// Smallest reach of the final parking position.
constexpr float minLastReachM = 1.0f;
constexpr int stragglerMinMembers = 3;           // smaller squads get no straggler timer
constexpr float stragglerWaitSec = 20.0f;        // see `updateArrival()`
constexpr float noStragglerTimer = -1.0f;
constexpr int fullSearchBudget = 500;        // the game ends every search at 500 expansions

// Buffers shared by every squad: the saved route and the count of unfinished threaded set-ups.
struct SquadBuffers {
    // The squad route before `storeFoundRoute()` replaced it, restored by `failMove()`. One copy
    // serves every squad: each caller restores it right after the replacement fails.
    V2 saved_route[sim::maxWaypoints] = {};
    int saved_route_count = 0;
    // Count of the entries of `set_ups` that `squad::finishThreadedSetUps()` must still finish.
    int waiting_set_up_count = 0;
};

// A route search of `--neuralparallel` on a worker thread. The forward search uses the
// terrain class and corner gap of the front unit, stored at the order.
struct RoutePlan {
    sim::Squad_ *p_Squad;
    int forward_terrain_class;
    float forward_corner_gap;
    bool is_ready;        // route and distance field found
};

// Buffers of the route plans of one worker thread.
struct PlanBuffers {
    uint8_t *p_Grid;                            // terrain grid copy; allocated once, reused
    float points[2 * sim::maxWaypoints];        // path points of a plan, as x, y pairs
};

constinit SquadBuffers sb;
// Each worker thread stamps the parked units on its own copy of the terrain grid, and gets the
// path points of a plan as x, y pairs.
thread_local PlanBuffers pb;

// Set-ups of `--setupthreads` on the worker threads, one per squad.
constinit form::ThreadedSetUp_ set_ups[sim::maxSquads] = {};
constinit sim::StampBox_ set_up_stamp_boxes[sim::maxSquads] = {};        // one per set-up
// Per squad: the route search of the order runs again without the parked squads stamped,
// after the stamped search failed (`stepRouteSearch`).
bool is_unstamped_search[sim::maxSquads];
RoutePlan route_plans[sim::maxSquads];
route::PathSearch_ plan_searches[sim::maxSquads];        // search of each entry of `route_plans`


// `countPathCrossings` counts the member pairs with crossing straight lines from start position
// to final parking position. The count measures how much the members cross each other's ways.
int countPathCrossings(const sim::Squad_ &squad) {
    int count = 0;
    int end_index = squad.firstUnitIndex + squad.unitCount;
    for (int i = squad.firstUnitIndex; i < end_index; i++) {
        const sim::Unit_ &first = sim::Units[i];
        for (int j = i + 1; j < end_index; j++) {
            const sim::Unit_ &second = sim::Units[j];
            if (segment::doCross(first.startPosition, first.parkingPosition, second.startPosition,
                                 second.parkingPosition))
                count++;
        }
    }
    return count;
}


// `setSpreadReference` stores the final formation spread, the largest distance of a parking
// position (x, y pairs) from their center; metrics and neural inputs count the spread beyond it.
void setSpreadReference(sim::Squad_ &squad, span<const float> parking_pos) {
    V2 center = V2{
        .x = 0,
        .y = 0,
    };
    for (int i = 0; i < squad.unitCount; i++) {
        center = vecAdd(center, sim::getPairPoint(parking_pos, i));
    }
    center = vecMult(center, 1.0f / squad.unitCount);

    squad.spreadReference = 0;
    int end_index = squad.firstUnitIndex + squad.unitCount;
    for (int i = squad.firstUnitIndex; i < end_index; i++) {
        const sim::Unit_ &unit = sim::Units[i];
        float spread = vecLen(vecSub(unit.parkingPosition, center));
        if (spread > squad.spreadReference)
            squad.spreadReference = spread;
    }
}


// `getParkingIndex` returns the index of the final parking position of member `index`.
// With `isFlipped`, the positions count from the end, as in the game's `SlotFor` (0x508030).
int getParkingIndex(const sim::Squad_ &squad, int index) {
    if (squad.isFlipped)
        return squad.unitCount - 1 - index;
    return index;
}


// `getLastReach` returns the reach of the final parking position of `unit`: its radius, at
// least `minLastReachM`, as the game's `SetReachLast` stores it.
float getLastReach(const sim::Unit_ &unit) {
    float radius = unit.type->radius;
    return radius < minLastReachM ? minLastReachM : radius;
}


// `storeFoundRoute` copies the path of the finished search to `p_Route` and returns its point
// count. The squad route becomes the search start followed by that path.
int storeFoundRoute(sim::Squad_ &squad, V2 *p_Route, SquadBuffers &buffers) {
    // The old route goes to the saved route of `buffers`, which `failMove()` restores.
    buffers.saved_route_count = squad.routeCount;
    int route_bytes = squad.routeCount * static_cast<int>(sizeof(V2));
    memcpy(buffers.saved_route, squad.route, static_cast<size_t>(route_bytes));

    // The path gets at most `maxWaypoints - 1` points: `squad.route` holds the search start
    // before them, and a full path would write one entry past the array.
    int count =
        gc::getSearchPath(squad.search, span(sim::PathPoints, 2 * (sim::maxWaypoints - 1)));
    for (int i = 0; i < count; i++) {
        p_Route[i] = sim::getPairPoint(sim::PathPoints, i);
    }
    squad.route[0] = squad.startPosition;
    int path_bytes = count * static_cast<int>(sizeof(V2));
    memcpy(&squad.route[1], &p_Route[0], static_cast<size_t>(path_bytes));
    squad.routeCount = count + 1;

    // Reset the search request for the next search.
    gc::releaseSearch(squad.search);
    gc::initSearch(squad.search);
    return count;
}


// `layOutParkingPositions` writes the parking positions at the route end (x, y pairs) and the
// normalized facing, like the formation setter (0x507ee0), or returns false on a failed layout.
bool layOutParkingPositions(sim::Squad_ &squad,
                            span<const V2> route,
                            span<float> parking_positions,
                            V2 &facing) {

    facing = squad.facing;
    if (vecLenSquared(facing) <= minFacingLengthSquared) {
        facing = V2{
            .x = 0,
            .y = 0,
        };
    } else
        facing = vecMult(facing, 1 / vecLen(facing));

    // Unless `--gamelayout` is on, parked units count as blocking terrain for the layout.
    const sim::Unit_ &first = sim::Units[squad.firstUnitIndex];
    if (!switches::IsGameLayoutOn)
        coord::stampParked(squad, squad.startPosition, squad.destination);
    bool is_laid_out = false;
    if (!route.empty()) {
        V2 end = route.back();
        float radius = first.type->radius;
        int terrain_class = first.type->terrainClass;
        span<float> positions = parking_positions.first(2 * squad.unitCount);
        is_laid_out = gc::layOutFormation(end.x, end.y, facing.x, facing.y, radius, terrain_class,
                                          squad.formationType, positions);
    }
    coord::unstampParked();
    if (!is_laid_out)
        return false;
    if (switches::IsSmoothRouteOn && sim::isFormationMode()) {
        coord::shiftParkingPositions(squad, parking_positions);
        coord::freeParkingPositions(squad, parking_positions);
    }
    // As in the game, a facing against that of the previous layout reverses the order of the
    // members for the final parking positions.
    if (vecDot(facing, squad.layoutFacing) < 0)
        squad.isFlipped = !squad.isFlipped;
    squad.layoutFacing = facing;
    return true;
}


// `failMove` denies the move of `squad` when its search or layout failed. With `--smoothroute`,
// the previous route of a failed re-route is put back from `buffers` when `has_stored_route`.
void failMove(sim::Squad_ &squad, bool has_stored_route, const SquadBuffers &buffers) {
    squad.isMoveAheadReroute = false;
    if (!switches::IsSmoothRouteOn || !squad.isRerouting) {
        squad.state = sim::SquadState::DENIED;
        return;
    }
    // `has_stored_route` tells whether `storeFoundRoute()` already replaced the old route.
    if (has_stored_route) {
        memcpy(squad.route, buffers.saved_route,
               static_cast<size_t>(buffers.saved_route_count) * sizeof(V2));
        squad.routeCount = buffers.saved_route_count;
    } else {
        gc::releaseSearch(squad.search);
        gc::initSearch(squad.search);
    }
    squad.state = sim::SquadState::MOVING;
}


// `startSquadMove` sets `squad` moving once its members have their routes, and records the
// values that the metrics compare with. A re-route does not reset the start time of the order.
void startSquadMove(sim::Squad_ &squad, span<const float> parking_pos) {
    // In a teacher mode of neural pathing, the neural inputs still need the squad distance field.
    bool has_teacher = neural::isPathingActive() && !neural::isPlanningActive();
    if (has_teacher)
        static_cast<void>(neural::computeSquadField(squad));
    squad.isMoveAheadReroute = false;
    setSpreadReference(squad, parking_pos);
    squad.crossingCount += countPathCrossings(squad);
    squad.state = sim::SquadState::MOVING;
    squad.stragglerSec = noStragglerTimer;
    if (squad.startTimeSec == sim::notStartedSec)
        squad.startTimeSec = sim::NowSec;
}


// `setUpMove` sets up the move of `squad` after its route search, with the old route saved in
// `buffers`: a formation route in formation modes, else as `SetupCalculatedMove` (0x50a7d0) does.
void setUpMove(sim::Squad_ &squad, SquadBuffers &buffers) {
    // Static: `maxWaypoints` points take 32 KB, too much for the stack. TODO: confirm.
    static V2 route[sim::maxWaypoints];
    float parking_pos[2 * sim::maxUnits];
    V2 facing;
    int count = storeFoundRoute(squad, route, buffers);
    if (!layOutParkingPositions(squad, span(route, count), parking_pos, facing)) {
        failMove(squad, true, buffers);
        return;
    }
    if (sim::isFormationMode()) {
        coord::stampParked(squad, squad.startPosition, squad.destination);
        form::setUp(squad, parking_pos, facing);
        coord::unstampParked();
    } else {
        // As in the game, every waypoint before the last counts as reached within 1 m.
        for (int i = 0; i < squad.unitCount; i++) {
            int unit_index = squad.firstUnitIndex + i;
            sim::Unit_ &unit = sim::Units[unit_index];
            int parking_index = getParkingIndex(squad, i);
            unit.parkingPosition = sim::getPairPoint(parking_pos, parking_index);
            unit.reachLast = getLastReach(unit);
            unit.reachMid = sim::midReachM;
            movement::setMove(unit, span(route, count), facing, unit.parkingPosition);
        }
    }
    startSquadMove(squad, parking_pos);
}


// `assignNeuralParking` gives each member its parking position and the final facing for neural
// pathing, which drives without waypoints, and starts it at zero target speed along its heading.
void assignNeuralParking(sim::Squad_ &squad, span<const float> parking_pos, V2 facing) {
    for (int i = 0; i < squad.unitCount; i++) {
        int unit_index = squad.firstUnitIndex + i;
        sim::Unit_ &unit = sim::Units[unit_index];
        int parking_index = getParkingIndex(squad, i);
        unit.parkingPosition = sim::getPairPoint(parking_pos, parking_index);
        unit.reachLast = getLastReach(unit);
        unit.waypoint = unit.parkingPosition;
        unit.facing = facing;
        unit.isStopped = false;
        unit.targetSpeed = 0;
        unit.targetDirection = unit.heading;
    }
}


// `startNeuralMoveOnPath` lays out the final parking positions at the end of `path` and starts
// the neural move of `squad`, or fails the move, with the old route saved in `buffers`.
void startNeuralMoveOnPath(sim::Squad_ &squad,
                           span<const V2> path,
                           bool has_stored_route,
                           const SquadBuffers &buffers) {

    float parking_pos[2 * sim::maxUnits];
    V2 facing;
    if (!layOutParkingPositions(squad, path, parking_pos, facing)) {
        failMove(squad, has_stored_route, buffers);
        return;
    }
    assignNeuralParking(squad, parking_pos, facing);
    startSquadMove(squad, parking_pos);
}


// `startNeuralMove` starts the neural move of `squad` after the game's path search found its
// route, once the distance field of its destination is computed, with the old route in `buffers`.
void startNeuralMove(sim::Squad_ &squad, SquadBuffers &buffers) {
    static V2 route[sim::maxWaypoints];
    int count = storeFoundRoute(squad, route, buffers);
    if (!neural::computeSquadField(squad)) {
        failMove(squad, true, buffers);
        return;
    }
    startNeuralMoveOnPath(squad, span(route, count), true, buffers);
}


// `planRoute` runs on a worker thread for `--neuralparallel`: it searches the route of one squad
// with the C++ game path search, computes its distance field, and sets `is_ready` on success.
void planRoute(void *p_Argument) {
    // The worker thread stores its grid copy for later plans. Without memory, the plan stays
    // not ready, and the move fails.
    auto *p_Plan = static_cast<RoutePlan *>(p_Argument);
    sim::Squad_ *p_Squad = p_Plan->p_Squad;
    p_Plan->is_ready = false;
    if (!pb.p_Grid)
        pb.p_Grid = new (nothrow) uint8_t[gc::gridBytes];
    if (!pb.p_Grid)
        return;

    memcpy(pb.p_Grid, gc::getTerrainGrid(), gc::gridBytes);
    grid::useCopy(pb.p_Grid);
    V2 start = p_Squad->startPosition;
    V2 end = p_Squad->destination;
    coord::stampParkedForSearch(*p_Squad, start, end);
    route::PathSearch_ &search = plan_searches[p_Squad->index];
    route::startSearch(search, gc::searchForward, start, end, p_Plan->forward_terrain_class,
                       p_Plan->forward_corner_gap, squadSearchToleranceM);
    gc::SearchStatus result = route::updateSearch(search, fullSearchBudget);

    // As in the game, the backward search uses the terrain class and corner gap of the first
    // member, not of the front unit.
    if (result == gc::SearchStatus::FAILED) {
        const sim::Unit_ &first = sim::Units[p_Squad->firstUnitIndex];
        int terrain_class = first.type->terrainClass;
        float gap = mover::getCornerGap(first);
        route::startSearch(search, gc::searchBackward, start, end, terrain_class, gap,
                           squadSearchToleranceM);
        p_Squad->isBackwardSearch = true;
        result = route::updateSearch(search, fullSearchBudget);
    }
    coord::unstampParked();
    grid::useCopy(nullptr);
    if (result != gc::SearchStatus::FOUND)
        return;

    // The first route entry holds the search start.
    int max_count = sim::maxWaypoints - 1;
    int count = route::getSearchPoints(search, span(pb.points, 2 * max_count));
    p_Squad->route[0] = start;
    for (int i = 0; i < count; i++) {
        p_Squad->route[i + 1] = sim::getPairPoint(pb.points, i);
    }
    p_Squad->routeCount = count + 1;
    p_Plan->is_ready = neural::computeSquadField(*p_Squad);
}


// `finishRoutePlan` starts the move of a planned squad on the main thread, or fails it.
void finishRoutePlan(const RoutePlan &plan, const SquadBuffers &buffers) {
    sim::Squad_ *p_Squad = plan.p_Squad;
    if (!plan.is_ready) {
        failMove(*p_Squad, false, buffers);
        return;
    }
    int count = p_Squad->routeCount - 1;
    startNeuralMoveOnPath(*p_Squad, span(&p_Squad->route[1], count), false, buffers);
}


// `beginThreadedSetUp` stores the route and final parking positions of `squad`, and starts its
// route smoothing in `set_up` on a worker thread; `squad::finishThreadedSetUps()` ends it.
void beginThreadedSetUp(sim::Squad_ &squad,
                        SquadBuffers &buffers,
                        form::ThreadedSetUp_ &set_up,
                        sim::StampBox_ &stamp_box) {

    static V2 route[sim::maxWaypoints];
    int count = storeFoundRoute(squad, route, buffers);
    if (!layOutParkingPositions(squad, span(route, count), squad.setUpParkingPositions,
                                squad.setUpFacing)) {
        failMove(squad, true, buffers);
        return;
    }
    set_up.isWaiting = true;
    buffers.waiting_set_up_count++;
    form::submitThreadedSmoothing(set_up, stamp_box, squad);
}


// `stepRouteSearch` runs one tick of the route search of `squad`, like the game's
// `CalculatingMoveOrderLogic` (0x50a6a0), and sets up the move once a route is found.
void stepRouteSearch(sim::Squad_ &squad,
                     SquadBuffers &buffers,
                     bool &is_unstamped,
                     form::ThreadedSetUp_ &set_up,
                     sim::StampBox_ &stamp_box) {

    // As in the game, the backward search uses the terrain class and corner gap of the first
    // member. With `--fullsearch`, it runs in the same tick.
    bool is_full_search = switches::IsFullSearchOn;
    int budget = is_full_search ? fullSearchBudget : squadSearchBudget;
    if (!is_unstamped)
        coord::stampParkedForSearch(squad, squad.startPosition, squad.destination);
    gc::SearchStatus result = gc::updateSearch(squad.search, budget);
    bool has_failed = result == gc::SearchStatus::FAILED;
    bool must_start_backward = has_failed && !squad.isBackwardSearch;
    if (must_start_backward) {
        const sim::Unit_ &first = sim::Units[squad.firstUnitIndex];
        V2 start = squad.startPosition;
        V2 end = squad.destination;
        int terrain_class = first.type->terrainClass;
        float gap = mover::getCornerGap(first);
        gc::startSearch(squad.search, gc::searchBackward, start.x, start.y, end.x, end.y,
                        terrain_class, gap, squadSearchToleranceM);
        squad.isBackwardSearch = true;
    }
    if (must_start_backward && is_full_search)
        result = gc::updateSearch(squad.search, budget);
    coord::unstampParked();

    // The set-up depends on the planning: neural, on worker threads, or at once. A backward search
    // that still has to run delays the denial.
    bool is_neural = neural::isPlanningActive();
    bool is_hand_made = neural::isHandMadePlanningActive();
    bool can_thread = is_hand_made && switches::IsSmoothRouteOn;
    bool is_threaded = switches::IsSetUpThreadsOn && can_thread;
    bool has_backward_to_run = must_start_backward && !is_full_search;
    bool is_denied = result == gc::SearchStatus::FAILED && !has_backward_to_run;

    // A destination inside the stamped cells of a parked squad has no stamped path. As in the mod
    // (`finishRouteSearch()`, bridge.cpp), a new move searches once more without stamps.
    bool can_search_unstamped =
        !is_unstamped && !squad.isRerouting && sim::ActiveAvoidMode != sim::AvoidMode::ORIGINAL;
    if (is_denied && can_search_unstamped) {
        is_unstamped = true;
        squad.isBackwardSearch = false;
        const sim::Unit_ &front_unit = sim::findClosestMember(squad, squad.destination);
        V2 start = squad.startPosition;
        V2 end = squad.destination;
        gc::startSearch(squad.search, gc::searchForward, start.x, start.y, end.x, end.y,
                        front_unit.type->terrainClass, mover::getCornerGap(front_unit),
                        squadSearchToleranceM);
        return;
    }
    if (result == gc::SearchStatus::FOUND && is_neural) {
        startNeuralMove(squad, buffers);
    } else if (result == gc::SearchStatus::FOUND && is_threaded)
        beginThreadedSetUp(squad, buffers, set_up, stamp_box);
    else if (result == gc::SearchStatus::FOUND)
        setUpMove(squad, buffers);
    else if (is_denied)
        failMove(squad, false, buffers);
}


// `updateArrival` runs the game's straggler timer and returns whether `squad` has arrived: all
// stopped, or one still moving for `stragglerWaitSec` with `stragglerMinMembers` or more.
bool updateArrival(sim::Squad_ &squad) {
    int stopped_count = 0;
    int end_index = squad.firstUnitIndex + squad.unitCount;
    for (int i = squad.firstUnitIndex; i < end_index; i++) {
        if (sim::Units[i].isStopped)
            stopped_count++;
    }
    bool has_all_stopped = stopped_count == squad.unitCount;

    if (squad.stragglerSec >= 0) {
        squad.stragglerSec -= sim::TickSec;
        return squad.stragglerSec <= 0 || has_all_stopped;
    }
    int moving_count = squad.unitCount - stopped_count;
    bool must_start_timer = squad.unitCount >= stragglerMinMembers && moving_count <= 1;
    if (must_start_timer)
        squad.stragglerSec = stragglerWaitSec;
    return has_all_stopped;
}

}        // --------------------- END namespace ---------------------


// Route searches started so far; the simulator compares it to find the ticks with an order.
int squad::route_search_count;


// `sim::startRouteSearch` starts the search of `squad` from the member nearest the destination,
// like `ProcessOrder` (0x50ac20), or with parallel planning stores the settings for `planRoute()`.
void sim::startRouteSearch(sim::Squad_ &squad) {
    form::noteRerouteAnchor(squad);
    is_unstamped_search[squad.index] = false;
    const sim::Unit_ &front_unit = sim::findClosestMember(squad, squad.destination);
    squad.startPosition = front_unit.position;
    squad.isBackwardSearch = false;

    V2 start = squad.startPosition;
    V2 end = squad.destination;
    int terrain_class = front_unit.type->terrainClass;
    float gap = mover::getCornerGap(front_unit);
    if (switches::IsParallelNeuralSearchOn && neural::isPlanningActive()) {
        RoutePlan &plan = route_plans[squad.index];
        plan.forward_terrain_class = terrain_class;
        plan.forward_corner_gap = gap;
    } else {
        coord::stampParkedForSearch(squad, start, end);
        gc::startSearch(squad.search, gc::searchForward, start.x, start.y, end.x, end.y,
                        terrain_class, gap, squadSearchToleranceM);
        coord::unstampParked();
    }
    squad.state = sim::SquadState::SEARCHING;
    squad::route_search_count++;
}


// `squad::orderMove` gives `squad` a move order to `destination`: it clears the coordination state
// of the previous order and starts the route search; the facing defaults to the search direction.
void squad::orderMove(sim::Squad_ &squad, V2 destination) {
    squad.destination = destination;
    squad.isRerouting = false;
    squad.isSettled = false;

    // No yields to other squads yet and no speed cap; the first pass trial and the first carrier
    // re-plan may run at once.
    memset(squad.areParkingSquadsAvoided, 0, sizeof squad.areParkingSquadsAvoided);
    memset(squad.areMovingSquadsAvoided, 0, sizeof squad.areMovingSquadsAvoided);
    for (int i = 0; i < sim::maxSquads; i++) {
        squad.squadsRecentYieldSec[i] = -tuning::largeValue;
    }
    squad.recentPassTrialSec = -tuning::largeValue;
    squad.recentCarrierReplanSec = -tuning::largeValue;
    squad.isMoveAheadReroute = false;
    squad.yieldSpeedCap = tuning::noLimit;
    squad.yieldToIndex = sim::noSquad;

    sim::startRouteSearch(squad);
    squad.facing = vecSub(destination, squad.startPosition);
    squad.orderTimeSec = sim::NowSec;
    squad.startTimeSec = sim::notStartedSec;
}


// `squad::planNeuralRoutes` runs the route searches of all searching squads on the worker threads
// at once. It then starts their moves one after the other, in squad order.
void squad::planNeuralRoutes() {
    if (!switches::IsParallelNeuralSearchOn || !neural::isPlanningActive())
        return;

    // The worker threads read the cached wall costs, which only one thread may fill.
    static_cast<void>(neural::cacheAddedCosts(sim::vehicleTerrainClass));
    static_cast<void>(neural::cacheAddedCosts(sim::infantryTerrainClass));

    int count = 0;
    for (int i = 0; i < sim::SquadCount; i++) {
        sim::Squad_ &squad = sim::Squads[i];
        if (squad.state != sim::SquadState::SEARCHING)
            continue;
        RoutePlan &plan = route_plans[i];
        plan.p_Squad = &squad;
        workers::submitJob(planRoute, &plan);
        count++;
    }
    if (count == 0)
        return;

    workers::waitForJobs();
    for (int i = 0; i < sim::SquadCount; i++) {
        if (sim::Squads[i].state == sim::SquadState::SEARCHING)
            finishRoutePlan(route_plans[i], sb);
    }
}


// `squad::finishThreadedSetUps` waits for the threaded set-ups, finishes them, and starts the
// moves of their squads, in squad order.
void squad::finishThreadedSetUps() {
    if (sb.waiting_set_up_count == 0)
        return;
    workers::waitForJobs();

    for (int i = 0; i < sim::SquadCount; i++) {
        form::ThreadedSetUp_ &set_up = set_ups[i];
        if (!set_up.isWaiting)
            continue;
        sim::Squad_ *p_Squad = set_up.squad;
        form::finishThreadedSetUp(set_up);
        startSquadMove(*p_Squad, p_Squad->setUpParkingPositions);
        set_up.isWaiting = false;
    }
    sb.waiting_set_up_count = 0;
}


// `squad::update` advances `squad` by one tick: its route search, or while it moves, the
// formation anchor, the coordination with other squads, and the arrival check.
void squad::update(sim::Squad_ &squad) {
    if (squad.state == sim::SquadState::SEARCHING) {
        int index = squad.index;
        stepRouteSearch(squad, sb, is_unstamped_search[index], set_ups[index],
                        set_up_stamp_boxes[index]);
        return;
    }
    if (squad.state != sim::SquadState::MOVING)
        return;

    // The threaded set-ups begun in the current tick by squads updated earlier end before the
    // current squad moves, as without threads. `runTick()` in sim.cpp ends the remaining ones.
    squad::finishThreadedSetUps();

    bool is_hand_made = neural::isHandMadePlanningActive();
    if (is_hand_made)
        form::advanceAnchor(squad);

    // With `--formationboarding`, a squad at its route end goes back to the game chase while the
    // carrier waits; members parked around it would block those of a second boarding squad.
    const sim::Unit_ *p_Carrier = board::findChasedCarrier(squad);
    bool is_carrier_waiting = (p_Carrier != nullptr) && !board::hasCarrierLeft(squad, *p_Carrier);
    float end_distance = squad.routeLength - sim::routeEndEpsilonM;
    bool is_at_route_end = squad.anchorDistance >= end_distance;
    if (is_carrier_waiting && is_at_route_end) {
        squad.state = sim::SquadState::ARRIVED;
        squad.arriveTimeSec = sim::NowSec;
        squad.isSettled = false;
        if (!neural::isPlanningActive())
            coord::rerouteAroundParked(squad);
        return;
    }
    if (board::replanCarrierChase(squad))
        return;
    if (!updateArrival(squad)) {
        if (is_hand_made) {
            coord::updateSettled(squad);
            coord::avoidParkingAhead(squad);
            coord::avoidMovingAhead(squad);
        }
        return;
    }
    // On arrival, the members stop where they stand with the reach of the game's `Squad::Stop`.
    // Outside neural planning, `coord::rerouteAroundParked()` then updates the other squads.
    int end_index = squad.firstUnitIndex + squad.unitCount;
    for (int i = squad.firstUnitIndex; i < end_index; i++) {
        sim::Unit_ &unit = sim::Units[i];
        unit.reachLast = sim::stopReachM;
        movement::stopAt(unit, unit.position);
    }
    squad.state = sim::SquadState::ARRIVED;
    squad.arriveTimeSec = sim::NowSec;
    squad.isSettled = false;
    if (!neural::isPlanningActive())
        coord::rerouteAroundParked(squad);
}
