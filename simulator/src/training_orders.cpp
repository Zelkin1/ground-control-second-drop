// Training orders (`--training SEED`) set up random runs for the training of the neural
// pathing. Each seed loads a random map and places squads around a random meeting point, in one
// of three run kinds: squads with ways that cross near the point, squads that follow each other
// on a long route, or a row of squads that advance side by side. Every ordered squad passes
// checks that make its parking positions reachable within a bounded route length.

#include "sim.h"
#include "maps.h"
#include "gc_path_search.h"
#include "simulator.h"
#include "distance_field.h"
#include "gc_movement.h"
#include "hashing.h"
#include "rng.h"
#include "segment.h"

using namespace std;

namespace {

constexpr int roleCount = 5;
constexpr int maxRunDraws = 50;
constexpr int trainingMapCount = 56;
constexpr float mapMarginM = 300.0f;           // distance of meeting points from the map edges
constexpr float maxRouteSec = 60.0f;           // longest route as seconds at top speed
constexpr float maxDetourRatio = 1.5f;         // longest route as a multiple of the straight way
constexpr float fullSquadShare = 0.5f;         // share of squads with all their members
constexpr float lineLayoutShare = 0.3f;        // share of squads in line formation
constexpr int maxMeetingAttempts = 200;
constexpr float meetingClearanceM = 15.0f;        // free space around the meeting point
constexpr int maxSpotAttempts = 40;
constexpr float destinationClearanceM = 8.0f;
// Crossing runs: each squad starts on one side of the meeting point and goes to the other.
constexpr int maxCrossingSquads = 6;
// Distance range of starts and destinations from the meeting point.
constexpr float crossingMinM = 60.0f;
constexpr float crossingRangeM = 200.0f;
constexpr float crossingSpreadRad = 0.8f;        // largest turn of the way out from the way in
constexpr float parkedSpotRadiusM = 50.0f;
constexpr float parkedShare = 0.2f;        // share of squads that stand without an order
constexpr float lateOrderShare = 0.4f;
constexpr float maxOrderDelaySec = 3.0f;
constexpr float secondOrderShare = 0.2f;        // share of squads ordered back to their start
constexpr float secondOrderMinSec = 5.0f;
constexpr float secondOrderRangeSec = 8.0f;
// Long runs: squads start one behind the other and go to destinations side by side.
constexpr int maxLongSquads = 3;
constexpr float longMinM = 300.0f;
constexpr float longRangeM = 500.0f;
constexpr int maxLongAttempts = 20;
constexpr float followGapM = 45.0f;
constexpr float startScatterM = 15.0f;
constexpr float destinationSpreadM = 40.0f;
// Row runs: squads start in a row across their way and advance by the same distance.
constexpr int minRowSquads = 3;
constexpr int maxRowSquads = 8;
constexpr float rowGapM = 40.0f;
constexpr float rowAdvanceMinM = 150.0f;
constexpr float rowAdvanceRangeM = 200.0f;
// Share of runs ending with squads facing sideways.
constexpr float crossFacingShare = 0.5f;

enum { CROSSING_RUN, LONG_RUN, ROW_RUN, RUN_KIND_COUNT };
constexpr float runKindShares[RUN_KIND_COUNT] = {0.6f, 0.2f, 0.2f};

// Names of the maps that training runs load; each run draws one.
constexpr const char *trainingMaps[trainingMapCount] = {
    "MISSION1",    "MISSION2",    "MISSION3",    "MISSION4",    "MISSION5",    "MISSION6",
    "MISSION7",    "MISSION8",    "MISSION9",    "MISSION10",   "MISSION11",   "MISSION12",
    "MISSION13",   "MISSION14",   "MISSION15",   "W_MISSION1",  "W_MISSION2",  "W_MISSION3",
    "W_MISSION4",  "W_MISSION5",  "W_MISSION6",  "W_MISSION7",  "W_MISSION8",  "W_MISSION9",
    "W_MISSION10", "W_MISSION11", "W_MISSION12", "W_MISSION13", "W_MISSION14", "W_MISSION15",
    "TUTORIAL 1",  "TUTORIAL 2",  "TUTORIAL 3",  "X_1",         "DM1",         "DM2",
    "DM3",         "DM4",         "DM5",         "DM6",         "DM7",         "FZ1",
    "FZ2",         "FZ3",         "FZ4",         "FZ5",         "FZ6",         "FZ7",
    "FZ8",         "FZ9",         "SZ1",         "SZ2",         "SZ3",         "SZ4",
    "SZ5",         "SZ6",
};

// Unit roles of the drawn squads, with the share of squads in each role. The faction of each
// squad is drawn separately.
constexpr const sim::UnitType_ *const roleTypes[roleCount] = {
    &lightTank, &mediumTank, &heavyTank, &marine, &commandApc,
};

constexpr float roleShares[roleCount] = {0.25f, 0.25f, 0.2f, 0.2f, 0.1f};

// `SquadShape` holds the drawn unit type, member count, and formation of a squad to place.
struct SquadShape {
    const sim::UnitType_ *p_UnitType;
    int member_count;
    int formation_type;
};


// `drawShareIndex` draws an index from 0 to `count` - 1, where `shares` holds the chance of
// each index. The last index also takes any rest when the shares sum to less than 1.
int drawShareIndex(span<const float> shares, uint32_t &random_state) {
    int count = ssize(shares);
    float fraction = rng::drawFraction(random_state);
    int index = 0;
    while (index < count - 1 && fraction >= shares[index]) {
        fraction -= shares[index];
        index++;
    }
    return index;
}


// `drawDirection` draws a unit vector with a uniformly random direction.
V2 drawDirection(uint32_t &random_state) {
    float angle = rng::drawFraction(random_state) * 2.0f * pi;
    return V2{
        .x = sin(angle),
        .y = cos(angle),
    };
}


// `drawSquadShape` draws the unit type, faction, member count, and formation of a squad.
// The squads that are not full have from 1 to the full member count.
SquadShape drawSquadShape(uint32_t &random_state) {
    int index = drawShareIndex(roleShares, random_state);
    auto faction = static_cast<sim::Faction>(
        rng::drawIndex(random_state, static_cast<int>(sim::Faction::COUNT)));
    const sim::UnitType_ *p_Type = units::getFactionType(*roleTypes[index], faction);
    int count = p_Type->unitsPerSquad;
    if (rng::drawFraction(random_state) >= fullSquadShare)
        count = 1 + rng::drawIndex(random_state, p_Type->unitsPerSquad);
    bool is_line = rng::drawFraction(random_state) < lineLayoutShare;
    return SquadShape{
        .p_UnitType = p_Type,
        .member_count = count,
        .formation_type = is_line ? gc::lineFormationType : gc::squareFormationType,
    };
}


// `getPointClearance` returns the clearance from terrain blocking `terrain_class` at the cell
// that holds `point`.
float getPointClearance(V2 point, int terrain_class) {
    int x = sim::getCellCoordinate(point.x);
    int y = sim::getCellCoordinate(point.y);
    return maps::getClearanceM(x, y, terrain_class);
}


// `findMeetingPoint` draws a point away from the map edges with room around it for a medium
// tank, and stores it in `meeting`. It returns false when no attempt finds one.
bool findMeetingPoint(V2 &meeting, uint32_t &random_state) {
    float span = gc::mapSideM - 2.0f * mapMarginM;
    for (int i = 0; i < maxMeetingAttempts; i++) {
        float x = mapMarginM + rng::drawFraction(random_state) * span;
        float y = mapMarginM + rng::drawFraction(random_state) * span;
        meeting = V2{
            .x = x,
            .y = y,
        };
        if (getPointClearance(meeting, mediumTank.terrainClass) >= meetingClearanceM)
            return true;
    }
    return false;
}


// `canPlaceSquad` lays out `shape` like the game at `center`, facing `direction`, into the x, y
// pairs of `positions`, and tells whether the layout worked with every member on a free spot.
bool canPlaceSquad(const SquadShape &shape, V2 center, V2 direction, span<float> positions) {
    const sim::UnitType_ *p_Type = shape.p_UnitType;
    bool is_laid_out = gc::layOutFormation(
        center.x, center.y, direction.x, direction.y, p_Type->radius, p_Type->terrainClass,
        shape.formation_type, positions.first(2 * shape.member_count));
    if (!is_laid_out)
        return false;
    for (int i = 0; i < shape.member_count; i++) {
        V2 position = sim::getPairPoint(positions, i);
        if (!scen::isFreeSpot(position, p_Type->radius, p_Type->terrainClass))
            return false;
    }
    return true;
}


// `isParkingReachable` tells whether a field over the route in `sim::PathPoints`, from
// `start` to `destination`, reaches each of the `parking_pos` of the squad `shape`.
bool isParkingReachable(const SquadShape &shape,
                        V2 start,
                        V2 destination,
                        int point_count,
                        span<const float> parking_pos) {

    // The test squad takes the next squad index, whose field slot no squad uses yet. TODO:
    // confirm why it is static, maybe to keep the `Squad` struct off the stack.
    static sim::Squad_ squad;

    // The route starts at `start`. It takes one waypoint and leaves the rest to the path.
    int max_count = sim::maxWaypoints - 1;
    int count = point_count < max_count ? point_count : max_count;
    squad.index = sim::SquadCount;
    squad.unitType = shape.p_UnitType;
    squad.destination = destination;
    squad.route[0] = start;
    for (int i = 0; i < count; i++) {
        squad.route[i + 1] = sim::getPairPoint(sim::PathPoints, i);
    }
    squad.routeCount = count + 1;
    if (!neural::computeSquadField(squad))
        return false;

    const neural::DistanceField_ *p_Field = neural::findSquadField(squad);
    for (int i = 0; i < shape.member_count; i++) {
        V2 position = sim::getPairPoint(parking_pos, i);
        if (neural::getRemainingM(*p_Field, position) >= neural::unreachedM)
            return false;
    }
    return true;
}


// `tryOrderedSquad` adds the squad `shape` at `start` and orders it to `destination` when the
// order passes every check, and returns the new squad index, or `noSquad` otherwise.
int tryOrderedSquad(const scen::Variant &variant,
                    const SquadShape &shape,
                    V2 start,
                    V2 destination) {
    const sim::UnitType_ *p_UnitType = shape.p_UnitType;
    V2 way = vecSub(destination, start);
    float straight = vecLen(way);
    V2 direction = vecMult(way, 1.0f / straight);
    float positions[2 * sim::maxMembers];
    if (!canPlaceSquad(shape, start, direction, positions))
        return sim::noSquad;
    if (getPointClearance(destination, p_UnitType->terrainClass) < destinationClearanceM)
        return sim::noSquad;

    // The route must exist and stay short: no long detour, and no longer than the unit type
    // drives in `maxRouteSec` at top speed.
    int count = finder::searchTestRoute(start, destination, *p_UnitType);
    if (count == 0)
        return sim::noSquad;

    // The search wrote the path after `start` to `sim::PathPoints`.
    V2 path[sim::maxWaypoints + 1];
    path[0] = start;
    for (int i = 0; i < count; i++) {
        path[i + 1] = sim::getPairPoint(sim::PathPoints, i);
    }
    float length = segment::measureTotalLength(span(path, count + 1));
    bool is_detour = length > maxDetourRatio * straight;
    if (is_detour || length > p_UnitType->topSpeed * maxRouteSec)
        return sim::noSquad;

    // The layout at the destination must be free and reachable on the field. Otherwise, some
    // members would get no parking position they can reach.
    if (!canPlaceSquad(shape, destination, direction, positions))
        return sim::noSquad;
    if (!isParkingReachable(shape, start, destination, count, positions))
        return sim::noSquad;
    int index = sim::SquadCount;
    scen::addSquad(variant, *p_UnitType, shape.member_count, start, direction,
                   shape.formation_type);
    scen::setOrder(index, destination);
    return index;
}


// `addParkedSquad` adds the squad `shape` without an order at a random free spot near
// `meeting`, facing a random direction. It adds nothing when no attempt finds a free spot.
void addParkedSquad(const scen::Variant &variant,
                    const SquadShape &shape,
                    V2 meeting,
                    uint32_t &random_state) {
    for (int i = 0; i < maxSpotAttempts; i++) {
        V2 offset = vecMult(drawDirection(random_state),
                            rng::drawFraction(random_state) * parkedSpotRadiusM);
        V2 center = vecAdd(meeting, offset);
        V2 direction = drawDirection(random_state);
        float positions[2 * sim::maxMembers];
        if (!canPlaceSquad(shape, center, direction, positions))
            continue;
        scen::addSquad(variant, *shape.p_UnitType, shape.member_count, center, direction,
                       shape.formation_type);
        return;
    }
}


// `addCrossingSquad` adds `shape` with an order across `meeting`, its way out turned by up to
// `crossingSpreadRad` from its way in; some squads get a late or a second order.
//
//      start *
//             \  way in
//              * meeting
//              |  way out, turned from the way in by up to the spread angle
//              * destination
//
void addCrossingSquad(const scen::Variant &variant,
                      const SquadShape &shape,
                      V2 meeting,
                      uint32_t &random_state) {
    for (int i = 0; i < maxSpotAttempts; i++) {
        float angle = rng::drawFraction(random_state) * 2.0f * pi;
        float turn = (2.0f * rng::drawFraction(random_state) - 1.0f) * crossingSpreadRad;
        float start_distance = crossingMinM + rng::drawFraction(random_state) * crossingRangeM;
        float end_distance = crossingMinM + rng::drawFraction(random_state) * crossingRangeM;
        V2 start_direction = V2{
            .x = cos(angle),
            .y = sin(angle),
        };
        V2 start = vecAdd(meeting, vecMult(start_direction, start_distance));
        V2 end_direction = V2{
            .x = cos(angle + turn),
            .y = sin(angle + turn),
        };
        V2 destination = vecSub(meeting, vecMult(end_direction, end_distance));
        int index = tryOrderedSquad(variant, shape, start, destination);
        if (index == sim::noSquad)
            continue;

        // A late order starts after a random delay, and a second order sends the squad back
        // to its start.
        if (rng::drawFraction(random_state) < lateOrderShare)
            scen::order_sec[index] = rng::drawFraction(random_state) * maxOrderDelaySec;
        if (rng::drawFraction(random_state) < secondOrderShare) {
            float delay_sec = rng::drawFraction(random_state) * secondOrderRangeSec;
            float second_order_sec = secondOrderMinSec + delay_sec;
            scen::setSecondOrder(index, second_order_sec, start);
        }
        return;
    }
}


// `setUpCrossingRun` adds 1 to `maxCrossingSquads` squads around `meeting`, most with crossing
// orders, some parked; the first is never parked, so that each run tries an ordered squad.
void setUpCrossingRun(const scen::Variant &variant, V2 meeting, uint32_t &random_state) {
    int target_count = 1 + rng::drawIndex(random_state, maxCrossingSquads);
    for (int i = 0; i < target_count; i++) {
        SquadShape shape = drawSquadShape(random_state);
        bool is_parked = i > 0 && rng::drawFraction(random_state) < parkedShare;
        if (is_parked)
            addParkedSquad(variant, shape, meeting, random_state);
        else
            addCrossingSquad(variant, shape, meeting, random_state);
    }
}


// `setUpLongRun` sends 1 to `maxLongSquads` squads, `followGapM` apart, along a medium tank
// route drawn from `meeting`, to destinations alternating right and left of the route end.
//
//   Facing along the route, with right as given by `vecTurnRight`:
//
//      dest 2    dest 0    dest 1      destinations, `destinationSpreadM` apart
//         *         *         *
//                   ^
//                   |  route
//                   |
//                   o  start 0, at `meeting`
//                   o  start 1, `followGapM` behind start 0
//                   o  start 2
//
void setUpLongRun(const scen::Variant &variant, V2 meeting, uint32_t &random_state) {
    for (int i = 0; i < maxLongAttempts; i++) {
        // The route end must lie inside the map margins, and a medium tank must find a route.
        V2 direction = drawDirection(random_state);
        float distance = longMinM + rng::drawFraction(random_state) * longRangeM;
        V2 destination = vecAdd(meeting, vecMult(direction, distance));
        bool is_usable = sim::isInsideMap(destination, mapMarginM) &&
                         finder::searchTestRoute(meeting, destination, mediumTank) > 0;
        if (!is_usable)
            continue;
        V2 right = vecTurnRight(direction);
        int target_count = 1 + rng::drawIndex(random_state, maxLongSquads);
        for (int j = 0; j < target_count; j++) {
            SquadShape shape = drawSquadShape(random_state);

            // `side` counts destination spreads to the right: 0, +1, -1, +2, -2, and so on.
            const float side_signs[2] = {-1.0f, 1.0f};
            int parity = j % 2;
            int steps = (j + 1) / 2;
            float side = side_signs[parity] * steps;
            V2 behind = vecMult(direction, -followGapM * j);
            V2 spread = vecMult(right, side * destinationSpreadM);

            // Each start is scattered around its place in the column.
            for (int k = 0; k < maxSpotAttempts; k++) {
                float x = (2.0f * rng::drawFraction(random_state) - 1.0f) * startScatterM;
                float y = (2.0f * rng::drawFraction(random_state) - 1.0f) * startScatterM;
                V2 place = vecAdd(meeting, behind);
                V2 start = vecAdd(place, V2{
                                             .x = x,
                                             .y = y,
                                         });
                if (tryOrderedSquad(variant, shape, start, vecAdd(destination, spread)) !=
                    sim::noSquad)
                    break;
            }
        }
        return;
    }
}


// `setUpRowRun` orders a row of `minRowSquads` to `maxRowSquads` squads at `meeting` to
// advance in a random direction; in some runs, all end facing the same way along the row.
//
//   Facing along `direction`, with right as given by `vecTurnRight`:
//
//      *       *       *       *       destinations, `advance` ahead of the starts
//      ^       ^       ^       ^
//      |       |       |       |
//      o-------o---+---o-------o       starts, `rowGapM` apart
//               meeting
//
void setUpRowRun(const scen::Variant &variant, V2 meeting, uint32_t &random_state) {
    V2 direction = drawDirection(random_state);
    V2 right = vecTurnRight(direction);
    float advance = rowAdvanceMinM + rng::drawFraction(random_state) * rowAdvanceRangeM;
    bool is_cross_facing = rng::drawFraction(random_state) < crossFacingShare;
    V2 left = vecMult(right, -1.0f);
    V2 facing = rng::drawFraction(random_state) < 0.5f ? right : left;
    int count = minRowSquads + rng::drawIndex(random_state, maxRowSquads - minRowSquads + 1);

    // A squad that fails the order checks leaves a gap in the row.
    for (int i = 0; i < count; i++) {
        SquadShape shape = drawSquadShape(random_state);
        float offset = (i - (count - 1) / 2.0f) * rowGapM;
        V2 start = vecAdd(meeting, vecMult(right, offset));
        V2 destination = vecAdd(start, vecMult(direction, advance));
        int index = tryOrderedSquad(variant, shape, start, destination);
        if (index != sim::noSquad && is_cross_facing)
            scen::order_facings[index] = facing;
    }
}


// `drawTrainingRun` loads a random map and sets up a run of a random kind on it. The run
// stays empty when no attempt finds a meeting point.
void drawTrainingRun(const scen::Variant &variant, uint32_t &random_state) {
    // The order checks compute fields from the added costs of the map. Without the forget
    // call, they would use the costs of the previously loaded map.
    int map_index = rng::drawIndex(random_state, trainingMapCount);
    sim::loadMap(trainingMaps[map_index]);
    neural::forgetDistanceFields();
    V2 meeting;
    if (!findMeetingPoint(meeting, random_state))
        return;
    int kind = drawShareIndex(runKindShares, random_state);
    if (kind == LONG_RUN)
        setUpLongRun(variant, meeting, random_state);
    else if (kind == ROW_RUN)
        setUpRowRun(variant, meeting, random_state);
    else
        setUpCrossingRun(variant, meeting, random_state);
}


// `hasOrderedSquad` tells whether any squad of the scenario has an order.
bool hasOrderedSquad() {
    for (int i = 0; i < sim::SquadCount; i++) {
        if (scen::has_order[i])
            return true;
    }
    return false;
}

}        // --------------------- END namespace ---------------------


// `train::setUpOrders` sets up the training run of `seed`, drawn up to `maxRunDraws` times
// until a squad has an order, because a run without one trains nothing; the final draw is used.
void train::setUpOrders(const scen::Variant &variant, unsigned seed) {
    uint32_t random_state = rng::start(hashing::mixBits(seed));
    for (int i = 0; i < maxRunDraws; i++) {
        scen::clear();
        drawTrainingRun(variant, random_state);
        if (hasOrderedSquad())
            return;
    }
}
