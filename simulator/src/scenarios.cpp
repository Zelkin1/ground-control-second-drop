// Test scenarios: each one loads a game map, places squads, and defines their move orders.
// With a nonzero seed, squad and unit start positions are jittered. Each scenario then gives
// many slightly different runs to average over. The command-line variants (faction,
// layout, unit profile, squad size, and speed boost) change every scenario in the same way.
//
// Positions are map coordinates in meters, with x toward the east and y toward the north.
// Angles are measured clockwise from the north, in map view: angle `a` faces `(sin a, cos a)`.

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>

#include "group_places.h"
#include "sim.h"
#include "grid.h"
#include "simulator.h"
#include "fast_math.h"
#include "rng.h"
#include "gc_movement.h"
#include "hashing.h"

using namespace std;

namespace {

constexpr int scenarioTeam = 1;            // team of the scenario squads
constexpr int allMembers = 0;              // `max_member_count` of `scen::Variant` for full squads
constexpr int maxTimedOrders = 128;        // further orders are dropped without notice
constexpr float startGapM = 0.5f;          // min gap between unit bodies at the start
constexpr int squadJitterAttempts = 50;         // random squad offsets tried before giving up
constexpr float squadJitterSpans = 1.5f;        // max squad offset, in squad spans
constexpr float unitJitterM = 1.5f;             // max unit offset along x and along y
constexpr float unitJitterRad = 0.05f;          // max unit angle offset
// Knuth's hash factor for 16 bits, near 2^16 divided by the golden ratio.
constexpr uint32_t scenarioHashMultiplier = 40503u;
// Distances and times that place the squads and time the orders of each scenario. The
// scenario descriptions below explain the layouts.
constexpr float ridgeGapM = 50.0f;                 // side gap between the two ridge squads
constexpr float followGapM = 45.0f;                // gap between squads in the corridor column
constexpr float spreadDestinationM = 40.0f;        // side gap between corridor destinations
constexpr int windingTankSquadCount = 3;
constexpr float windingGapM = 60.0f;        // gap between tank squads at start and end
constexpr int sixSquadsCount = 6;
constexpr float sixSquadsGapM = 40.0f;        // gap between squads in both rows
// Distance from the start row to the end row.
constexpr float sixSquadsAdvanceM = 250.0f;
constexpr int overtakeSquadCount = 3;
constexpr float overtakeGapM = 45.0f;           // gap between squads in the overtake column
constexpr float overtakeEndGapM = 60.0f;        // gap between overtake destinations
// Heavy destination, east of the heavy start.
constexpr float overtakeAdvanceM = 400.0f;
constexpr int groupMoveSquadCount = 4;
constexpr float groupMoveAdvanceM = 400.0f;
constexpr float diagonalNorthM = 400.0f;
constexpr int mixedGroupSquadCount = 8;
constexpr float squadWidthRounding = 0.9f;
constexpr float closeReturnSec = 16.0f;        // time of the orders back to the start
// Gap between the two marine squad centers.
constexpr float boardingSquadGapM = 18.0f;
constexpr float boardingApcBehindM = 60.0f;        // APC start, west of the marines
constexpr float boardingApcPastM = 150.0f;         // APC destination, east of the marines
constexpr float boardingApcOrderSec = 2.0f;        // delay of the APC order
// Gap between the two marine squad centers.
constexpr float marineOrdersSquadGapM = 12.0f;
constexpr float infantryOrdersPeriodSec = 8.0f;        // time between two orders
constexpr int infantryOrdersCount = 5;
// Gap between the two Faithful squad centers.
constexpr float bigSquadsSquadGapM = 20.0f;
constexpr int stressColumnCount = 8;
constexpr int stressRowCount = 4;
constexpr int stressTypeCount = 4;
constexpr float stressGapM = 40.0f;        // gap between grid places
// Distance from the start grid to the east grid.
constexpr float stressAdvanceM = 300.0f;
constexpr float stressOrderGapSec = 0.1f;        // delay between orders of one wave
constexpr float stressWaveSec = 6.0f;            // time between the starts of two waves
// Speed boost of `--boost`: top speed and acceleration are multiplied by `boosterFactor`
// for `boosterSec`. These values match the game: its speed effects function (0x4fb940)
// in gc.exe applies SPEED.ATM (`SE_SPEED`, used only by the Order light and heavy tanks) in
// the same way (NOTES.md, "Unit data").
constexpr float boosterFactor = 1.5f;
constexpr float boosterSec = 60.0f;

constexpr V2 eastDirection = {
    .x = 1,
    .y = 0,
};

constexpr V2 northDirection = {
    .x = 0,
    .y = 1,
};

constexpr int layoutFormationType[static_cast<int>(Layout::COUNT)] = {
    gc::squareFormationType,
    gc::lineFormationType,
};

// Scenario indexes; the tables indexed by scenario list their entries in this order.
enum {
    SCENARIO_HEADON,
    SCENARIO_HEADON_VALLEYS,
    SCENARIO_RIDGE,
    SCENARIO_CORRIDOR,
    SCENARIO_HEAVIES,
    SCENARIO_WINDING,
    SCENARIO_SIX_SQUADS,
    SCENARIO_SINGLE_UNITS,
    SCENARIO_CLOSE_QUARTERS,
    SCENARIO_BOARDING,
    SCENARIO_MARINE_ORDERS,
    SCENARIO_OVERTAKE,
    SCENARIO_LIGHT_DIAGONAL,
    SCENARIO_STRESS,
    SCENARIO_REVERSE,
    SCENARIO_TRAINING,
    SCENARIO_MIXED_GROUP,
    SCENARIO_MIXED_GROUP_DIAGONAL,
    SCENARIO_BIG_SQUADS,
};

// Fixed key per scenario that seeds its jitter. It does not depend on the enum position;
// otherwise, adding or reordering scenarios would change the start positions of the others.
// Keys 0, 2, 6, 10, 11, 13, 17, 22, and 23 are unused. Key 6 belonged to an `infantry`
// scenario that `closequarters` now covers (NOTES.md, scenario table).
constexpr unsigned scenarioJitterKey[scen::scenarioCount] = {
    1, 3, 4, 5, 7, 8, 9, 12, 14, 15, 16, 21, 24, 18, 19, 20, 25, 26, 27,
};

// Game map of each scenario. The training scenario picks a random map itself.
constexpr const char *scenarioMap[scen::scenarioCount] = {
    "FZ7", "MISSION10", "W_MISSION4", "MISSION10", "FZ7", "MISSION6", "FZ1", "FZ7", "FZ1", "FZ1",
    "FZ1", "FZ1",       "FZ1",        "FZ1",       "FZ1", nullptr,    "FZ1", "FZ1", "FZ1",
};

// Further order of a scenario, for scenarios that give a squad more than two orders.
struct TimedOrder {
    int squad_index;
    float sec;        // run time when the order is given
    V2 destination;
    bool is_given;
};

// Timed order list, in the order that the scenario adds the orders.
TimedOrder timed_orders[maxTimedOrders];

// Random state for start jitter; 0 turns jitter off.
uint32_t jitter_state;
int timed_order_count;
// Destinations of the first and second orders, indexed by squad.
V2 order_destinations[sim::maxSquads];
V2 second_order_destinations[sim::maxSquads];
float second_order_sec[sim::maxSquads];        // second order time
bool has_second_order[sim::maxSquads];


// `measureSquadSpan` returns the largest distance between two parking positions, and at
// least one unit diameter. One unit diameter is the span of a squad of one unit.
float measureSquadSpan(const sim::UnitType_ &type, span<const float> parking_pos) {
    int count = ssize(parking_pos) / 2;
    float span = 2 * type.radius;
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            V2 first = sim::getPairPoint(parking_pos, i);
            V2 second = sim::getPairPoint(parking_pos, j);
            float distance = vecLen(vecSub(first, second));
            span = fmax(span, distance);
        }
    }
    return span;
}


// `jitterSquad` lays a squad out again at the first random offset (up to `squadJitterSpans`
// squad spans) with a valid, free layout, else leaves `parking_positions` unchanged.
void jitterSquad(const sim::UnitType_ &unit_type,
                 int member_count,
                 V2 row_center,
                 V2 direction,
                 int formation_type,
                 span<float> parking_positions,
                 uint32_t &random_state) {

    int terrain_class = unit_type.terrainClass;
    float squad_span = measureSquadSpan(unit_type, parking_positions.first(2 * member_count));
    float max_offset = squadJitterSpans * squad_span;
    for (int i = 0; i < squadJitterAttempts; i++) {
        // Offsets are drawn in a square and those outside the inscribed disc are rejected.
        // The kept offsets are then uniform over the disc. Each draw is uniform in [-1, 1).
        float x = rng::drawSignedFraction(random_state);
        float y = rng::drawSignedFraction(random_state);
        V2 offset = vecMult(
            V2{
                .x = x,
                .y = y,
            },
            max_offset);
        V2 moved_center = vecAdd(row_center, offset);
        bool is_short_enough = vecLen(offset) <= max_offset;
        if (!is_short_enough)
            continue;

        // The straight line from the scenario position must be passable. Otherwise, the
        // squad could start behind a cliff or in another valley.
        int ray_result =
            gc::castRay(row_center.x, row_center.y, moved_center.x, moved_center.y, terrain_class);
        if (ray_result != gc::noHitCellIndex)
            continue;

        // The formation is laid out again at the new center, and every spot must be free.
        float moved[2 * sim::maxUnits];
        bool is_laid_out = gc::layOutFormation(moved_center.x, moved_center.y, direction.x,
                                               direction.y, unit_type.radius, terrain_class,
                                               formation_type, span(moved, 2 * member_count));
        if (!is_laid_out)
            continue;
        bool is_free = true;
        for (int j = 0; j < member_count && is_free; j++) {
            V2 parking_pos = sim::getPairPoint(moved, j);
            is_free = scen::isFreeSpot(parking_pos, unit_type.radius, terrain_class);
        }
        if (is_free) {
            copy_n(moved, 2 * member_count, parking_positions.begin());
            return;
        }
    }
}


// `addUnit` adds a parked unit to the squad that `scen::addSquad()` is building, at
// `position` with body angle `angle` and final facing `direction`.
void addUnit(const scen::Variant &variant,
             const sim::UnitType_ &type,
             V2 position,
             float angle,
             V2 direction) {
    // Identity and speed; the profile scales the top speed.
    sim::Unit_ &unit = sim::Units[sim::UnitCount];
    sim::UnitCount++;
    unit = sim::Unit_{};
    unit.type = &type;
    unit.squadIndex = sim::SquadCount;
    unit.team = scenarioTeam;
    unit.targetUnitIndex = sim::noTargetUnit;
    unit.baseTopSpeed = type.topSpeed * profileSpeedModifier[static_cast<int>(variant.profile)];
    unit.topSpeed = unit.baseTopSpeed;
    unit.acceleration = type.acceleration;

    // Pose. Jitter can push the angle just outside [0, 2 pi), and one wrap brings it back.
    unit.position = position;
    unit.startPosition = position;
    unit.parkingPosition = position;
    unit.angle = angle;
    if (unit.angle < 0)
        unit.angle += 2 * pi;
    if (unit.angle >= 2 * pi)
        unit.angle -= 2 * pi;
    unit.heading = V2{
        .x = sin(unit.angle),
        .y = cos(unit.angle),
    };
    unit.previousAngle = unit.angle;
    unit.facing = direction;

    // The unit starts stopped, with its waypoint at its own position and no blocker.
    unit.waypoint = unit.position;
    unit.reach = sim::stopReachM;
    unit.reachLast = sim::stopReachM;
    unit.reachMid = sim::midReachM;
    unit.isStopped = true;
    unit.blockerIndex = sim::noBlocker;
    unit.waitSec = sim::waitTimerAtOrderSec;
}


// `addTimedOrder` adds an order for squad `squad_index`, given at `sec`, for scenarios that need
// more than two orders per squad.
void addTimedOrder(int squad_index, float sec, V2 destination) {
    // Orders beyond the list capacity are dropped without notice.
    if (timed_order_count == maxTimedOrders)
        return;
    timed_orders[timed_order_count] = TimedOrder{
        .squad_index = squad_index,
        .sec = sec,
        .destination = destination,
        .is_given = false,
    };
    timed_order_count++;
}


// `getDirectionBetween` returns the unit vector from `from` toward `to`. The two points
// must differ.
V2 getDirectionBetween(V2 from, V2 to) {
    V2 difference = vecSub(to, from);
    return vecMult(difference, 1 / vecLen(difference));
}


// `getDefaultMemberCount` returns the squad size of `type`, cut to the `--members`
// limit when that limit is set and smaller.
int getDefaultMemberCount(const scen::Variant &variant, const sim::UnitType_ &type) {
    int count = type.unitsPerSquad;
    bool is_reduced = variant.max_member_count > allMembers && variant.max_member_count < count;
    if (is_reduced)
        count = variant.max_member_count;
    return count;
}


// `addDefaultSquad` adds a squad of the Crayven type `unit_type`, after applying the
// faction, layout, and squad size chosen on the command line.
void addDefaultSquad(const scen::Variant &variant,
                     const sim::UnitType_ &unit_type,
                     V2 center,
                     V2 direction) {
    const sim::UnitType_ &faction_type = *units::getFactionType(unit_type, variant.faction);
    int formation_type = layoutFormationType[static_cast<int>(variant.layout)];
    int count = getDefaultMemberCount(variant, faction_type);
    scen::addSquad(variant, faction_type, count, center, direction, formation_type);
}


// `getGroupSquadWidth` copies the game's squad width function (0x4e7bb0): the unit radius times
// the members across, `(int)(sqrt(n) + 0.9)` for a square squad of `n`, else `n`.
float getGroupSquadWidth(const sim::UnitType_ &unit_type, int member_count, int formation_type) {
    int across_count = member_count;
    if (formation_type == gc::squareFormationType)
        across_count = static_cast<int>(sqrt(member_count) + squadWidthRounding);
    return across_count * unit_type.radius;
}


// `layOutGroup` writes to `target_pos` the x, y positions of a player group order, one squad per
// type of `p_Types`, at `center` and facing `facing`, and exits the program on a failed layout.
void layOutGroup(const scen::Variant &variant,
                 V2 center,
                 V2 facing,
                 span<const sim::UnitType_ *const> p_Types,
                 span<float> target_pos) {

    // `CalculateSquadFormationPoints` (0x4b1020) uses layout type 5 (4 per row), the widest squad
    // width as the radius, and the smallest terrain class (docs/game/movement.md).
    int squad_count = ssize(p_Types);
    int formation_type = layoutFormationType[static_cast<int>(variant.layout)];
    float max_width = 0;
    int terrain_class = 0;
    for (int i = 0; i < squad_count; i++) {
        const sim::UnitType_ &faction_type = *units::getFactionType(*p_Types[i], variant.faction);
        int count = getDefaultMemberCount(variant, faction_type);
        float width = getGroupSquadWidth(faction_type, count, formation_type);
        max_width = fmax(max_width, width);
        bool is_narrower_class = faction_type.terrainClass < terrain_class;
        if (i == 0 || is_narrower_class)
            terrain_class = faction_type.terrainClass;
    }
    bool is_laid_out =
        gc::layOutFormation(center.x, center.y, facing.x, facing.y, max_width, terrain_class,
                            gc::groupFormationType, target_pos.first(2 * squad_count));
    if (!is_laid_out) {
        fprintf(stderr, "cannot lay out the squad group\n");
        exit(EXIT_FAILURE);
    }
}


// `setUpPlateauHeadOn` sets up a head-on scenario on the FZ7 plateau: a squad of
// `south_type` and a squad of `north_type` swap ends.
void setUpPlateauHeadOn(const scen::Variant &variant,
                        const sim::UnitType_ &south_type,
                        const sim::UnitType_ &north_type) {
    V2 south = V2{
        .x = 3030,
        .y = 2950,
    };
    V2 north = V2{
        .x = 3100,
        .y = 3480,
    };
    addDefaultSquad(variant, south_type, south, getDirectionBetween(south, north));
    addDefaultSquad(variant, north_type, north, getDirectionBetween(north, south));
    scen::setOrder(0, north);
    scen::setOrder(1, south);
}


// `setUpHeadOnValleys` sets up the `headonvalleys` scenario: two squads swap ends through
// the MISSION10 valleys.
void setUpHeadOnValleys(const scen::Variant &variant) {
    V2 east = V2{
        .x = 2102,
        .y = 816,
    };
    V2 west = V2{
        .x = 1409,
        .y = 839,
    };
    addDefaultSquad(variant, mediumTank, east, getDirectionBetween(east, west));
    addDefaultSquad(variant, mediumTank, west, getDirectionBetween(west, east));
    scen::setOrder(0, west);
    scen::setOrder(1, east);
}


// `setUpRidge` sets up the `ridge` scenario: a medium and a heavy squad drive side by side,
// the heavy squad `ridgeGapM` to the left of the medium one.
void setUpRidge(const scen::Variant &variant) {
    V2 start = V2{
        .x = 2528,
        .y = 4265,
    };
    V2 end = V2{
        .x = 2923,
        .y = 3745,
    };
    V2 direction = getDirectionBetween(start, end);

    // `direction` turned 90 degrees to the left.
    V2 left = V2{
        .x = -direction.y,
        .y = direction.x,
    };
    V2 left_offset = vecMult(left, ridgeGapM);
    addDefaultSquad(variant, mediumTank, start, direction);
    addDefaultSquad(variant, heavyTank, vecAdd(start, left_offset), direction);
    scen::setOrder(0, end);
    scen::setOrder(1, vecAdd(end, left_offset));
}


// `setUpCorridor` sets up the `corridor` scenario: a medium, a light, and a heavy squad
// drive in a column and end side by side, the light squad on the left of the medium one.
void setUpCorridor(const scen::Variant &variant) {
    V2 start = V2{
        .x = 2407,
        .y = 1450,
    };
    V2 end = V2{
        .x = 1850,
        .y = 1778,
    };
    V2 direction = getDirectionBetween(start, end);

    // `direction` turned 90 degrees to the left.
    V2 left = V2{
        .x = -direction.y,
        .y = direction.x,
    };
    V2 destination_offset = vecMult(left, spreadDestinationM);
    V2 light_start = vecSub(start, vecMult(direction, followGapM));
    V2 heavy_start = vecSub(start, vecMult(direction, 2 * followGapM));
    addDefaultSquad(variant, mediumTank, start, direction);
    addDefaultSquad(variant, lightTank, light_start, direction);
    addDefaultSquad(variant, heavyTank, heavy_start, direction);
    scen::setOrder(0, end);
    scen::setOrder(1, vecAdd(end, destination_offset));
    scen::setOrder(2, vecSub(end, destination_offset));
}


// `setUpOvertake` sets up the `overtake` scenario: a heavy, a medium, and a light squad drive
// east in a column, the slowest first, and each faster squad passes the slower ones on its way.
//
//   start                                    destinations
//   L <-45-> M <-45-> H  ------ 400 ------>  H <-60-> M <-60-> L    ----> east
//
void setUpOvertake(const scen::Variant &variant) {
    // Squad types by squad index, from the column head (east) back.
    static constexpr const sim::UnitType_ *types[overtakeSquadCount] = {
        &heavyTank,
        &mediumTank,
        &lightTank,
    };

    // On FZ1, the line y = 2750 is open ground.
    V2 heavy_start = V2{
        .x = 2750,
        .y = 2750,
    };
    V2 heavy_end = vecAdd(heavy_start, vecMult(eastDirection, overtakeAdvanceM));
    for (int i = 0; i < overtakeSquadCount; i++) {
        V2 start = vecSub(heavy_start, vecMult(eastDirection, i * overtakeGapM));
        V2 end = vecAdd(heavy_end, vecMult(eastDirection, i * overtakeEndGapM));
        addDefaultSquad(variant, *types[i], start, eastDirection);
        scen::setOrder(i, end);
    }
}


// `setUpGroupMove` places the squads of `p_Types` in the group layout at `start_center`, facing
// east, with orders to the same layout `end_offset` away, facing the travel direction.
void setUpGroupMove(const scen::Variant &variant,
                    span<const sim::UnitType_ *const, groupMoveSquadCount> p_Types,
                    V2 start_center,
                    V2 end_offset) {

    V2 end_center = vecAdd(start_center, end_offset);
    V2 end_facing = getDirectionBetween(start_center, end_center);
    float start_positions[2 * groupMoveSquadCount];
    float end_positions[2 * groupMoveSquadCount];
    layOutGroup(variant, start_center, eastDirection, p_Types, start_positions);
    layOutGroup(variant, end_center, end_facing, p_Types, end_positions);
    for (int i = 0; i < groupMoveSquadCount; i++) {
        V2 start = sim::getPairPoint(start_positions, i);
        V2 end = sim::getPairPoint(end_positions, i);
        addDefaultSquad(variant, *p_Types[i], start, eastDirection);
        scen::setOrder(i, end);
    }
}


// `setUpMixedGroup` sets up `mixedgroup` and `mixedgroupdiagonal`: eight mixed squads in the game
// group layout facing east get one group order to that layout `end_offset` away.
void setUpMixedGroup(const scen::Variant &variant, V2 end_offset) {
    // Squad types in the order of the start layout: the front row, then the back row, each from
    // south to north.
    static constexpr const sim::UnitType_ *types[mixedGroupSquadCount] = {
        &commandApc,       &mediumTank, &lightTank,  &scoutVehicle,
        &artilleryVehicle, &jaeger,     &mediumTank, &artilleryVehicle,
    };

    // On FZ1, the 120 m wide bands from (2800, 2600) to 400 m east, and to 400 m east and 400 m
    // north, are free terrain (checked on the map file).
    V2 start_center = V2{
        .x = 2800,
        .y = 2600,
    };
    V2 end_center = vecAdd(start_center, end_offset);
    V2 end_facing = getDirectionBetween(start_center, end_center);
    float start_positions[2 * mixedGroupSquadCount];
    float end_positions[2 * mixedGroupSquadCount];
    layOutGroup(variant, start_center, eastDirection, types, start_positions);
    layOutGroup(variant, end_center, end_facing, types, end_positions);
    for (int i = 0; i < mixedGroupSquadCount; i++) {
        V2 start = sim::getPairPoint(start_positions, i);
        addDefaultSquad(variant, *types[i], start, eastDirection);
    }
    // As in `groups::noteGroupPositions` (group_order.cpp), each squad gets the target position
    // that matches the place of its first member in the group.
    V2 first_positions[mixedGroupSquadCount];
    V2 end_points[mixedGroupSquadCount];
    for (int i = 0; i < mixedGroupSquadCount; i++) {
        first_positions[i] = sim::Units[sim::Squads[i].firstUnitIndex].position;
        end_points[i] = sim::getPairPoint(end_positions, i);
    }
    array<int, groups::maxGroupSquads> position_indexes =
        groups::matchPlaces(first_positions, end_points, end_center, end_facing);
    for (int i = 0; i < mixedGroupSquadCount; i++) {
        V2 end = sim::getPairPoint(end_positions, position_indexes[i]);
        scen::setOrder(i, end);
    }
}


// `setUpHeavies` sets up the `heavies` scenario: two heavy squads swap ends on the FZ7
// plateau, and a third crosses both routes.
void setUpHeavies(const scen::Variant &variant) {
    V2 south = V2{
        .x = 3030,
        .y = 2950,
    };
    V2 north = V2{
        .x = 3100,
        .y = 3480,
    };
    V2 cross_start = V2{
        .x = 3130,
        .y = 2980,
    };
    V2 cross_end = V2{
        .x = 3040,
        .y = 3440,
    };
    addDefaultSquad(variant, heavyTank, south, getDirectionBetween(south, north));
    addDefaultSquad(variant, heavyTank, north, getDirectionBetween(north, south));
    addDefaultSquad(variant, heavyTank, cross_start, getDirectionBetween(cross_start, cross_end));
    scen::setOrder(0, north);
    scen::setOrder(1, south);
    scen::setOrder(2, cross_end);
}


// `setUpWinding` sets up the `winding` scenario: three tank squads drive in a column, the
// fastest first, and a marine squad drives elsewhere on the map.
void setUpWinding(const scen::Variant &variant) {
    static constexpr const sim::UnitType_ *tankTypes[windingTankSquadCount] = {
        &lightTank,
        &mediumTank,
        &heavyTank,
    };

    // The column starts along the first route segment, ahead of `rear_start`, and ends along
    // the last segment, behind `front_end`. Each slower squad stands one gap farther back.
    V2 rear_start = V2{
        .x = 2574,
        .y = 5566,
    };
    V2 front_end = V2{
        .x = 2237,
        .y = 5087,
    };

    // Directions of the first route segment, and back along the last segment.
    V2 first_segment = V2{
        .x = 0.25f,
        .y = -0.97f,
    };
    V2 back_from_end = V2{
        .x = 0.62f,
        .y = -0.79f,
    };
    for (int i = 0; i < windingTankSquadCount; i++) {
        int slower_count = windingTankSquadCount - 1 - i;
        V2 start = vecAdd(rear_start, vecMult(first_segment, slower_count * windingGapM));
        V2 end = vecAdd(front_end, vecMult(back_from_end, i * windingGapM));
        addDefaultSquad(variant, *tankTypes[i], start, getDirectionBetween(start, end));
        scen::setOrder(i, end);
    }
    V2 marine_start = V2{
        .x = 1872,
        .y = 5697,
    };
    V2 marine_end = V2{
        .x = 2413,
        .y = 5565,
    };
    addDefaultSquad(variant, marine, marine_start, getDirectionBetween(marine_start, marine_end));
    scen::setOrder(windingTankSquadCount, marine_end);
}


// `setUpSixSquads` sets up `sixsquads`: a north-south row facing east ends in an east-west row
// facing south, `sixSquadsAdvanceM` ahead (map view, north up):
//
//   start row      end row
//     5 ->
//     4 ->           0  1  2  3  4  5
//     3 ->           v  v  v  v  v  v
//     2 ->
//     1 ->
//     0 ->
//
void setUpSixSquads(const scen::Variant &variant) {
    static constexpr const sim::UnitType_ *types[sixSquadsCount] = {
        &lightTank, &mediumTank, &heavyTank, &lightTank, &mediumTank, &heavyTank,
    };
    V2 center = V2{
        .x = 2850,
        .y = 2700,
    };
    V2 forward = eastDirection;
    V2 right = vecTurnRight(forward);
    V2 end_center = vecAdd(center, vecMult(forward, sixSquadsAdvanceM));
    float middle_index = (sixSquadsCount - 1) / 2.0f;
    for (int i = 0; i < sixSquadsCount; i++) {
        float offset = (middle_index - i) * sixSquadsGapM;
        V2 start = vecAdd(center, vecMult(right, offset));
        V2 end = vecSub(end_center, vecMult(forward, offset));
        addDefaultSquad(variant, *types[i], start, forward);
        scen::setOrder(i, end);
        scen::order_facings[i] = right;
    }
}


// `setUpSingleUnits` sets up the `singleunits` scenario: a medium squad drives north, and
// four command APCs, each a squad of one unit, meet it, cross it, follow it, or drive alone.
void setUpSingleUnits(const scen::Variant &variant) {
    V2 medium_start = V2{
        .x = 3030,
        .y = 2950,
    };
    V2 medium_end = V2{
        .x = 3100,
        .y = 3480,
    };
    V2 medium_direction = getDirectionBetween(medium_start, medium_end);
    addDefaultSquad(variant, mediumTank, medium_start, medium_direction);
    scen::setOrder(0, medium_end);

    // The first APC starts at the medium squad's destination and drives to its start.
    V2 opposite_direction = vecMult(medium_direction, -1);
    V2 cross_start = V2{
        .x = 3210,
        .y = 3100,
    };
    V2 cross_end = V2{
        .x = 2960,
        .y = 3100,
    };
    V2 follow_start = V2{
        .x = 3024,
        .y = 2900,
    };
    V2 follow_end = V2{
        .x = 3060,
        .y = 3485,
    };
    addDefaultSquad(variant, commandApc, medium_end, opposite_direction);
    addDefaultSquad(variant, commandApc, cross_start, getDirectionBetween(cross_start, cross_end));
    addDefaultSquad(variant, commandApc, follow_start, medium_direction);
    scen::setOrder(1, medium_start);
    scen::setOrder(2, cross_end);
    scen::setOrder(3, follow_end);

    // The lone APC starts facing east, away from its destination.
    V2 lone_start = V2{
        .x = 3300,
        .y = 2715,
    };
    V2 lone_end = V2{
        .x = 2850,
        .y = 2715,
    };
    addDefaultSquad(variant, commandApc, lone_start, eastDirection);
    scen::setOrder(4, lone_end);
}


// `setUpReverse` sets up the `reverse` scenario: four squads facing east get backward move
// orders. Squad 3, the light squad, gets a destination ahead of it.
void setUpReverse(const scen::Variant &variant) {
    addDefaultSquad(variant, mediumTank,
                    V2{
                        .x = 3100,
                        .y = 2700,
                    },
                    eastDirection);
    addDefaultSquad(variant, heavyTank,
                    V2{
                        .x = 3100,
                        .y = 2560,
                    },
                    eastDirection);
    addDefaultSquad(variant, marine,
                    V2{
                        .x = 3100,
                        .y = 2830,
                    },
                    eastDirection);
    addDefaultSquad(variant, lightTank,
                    V2{
                        .x = 3100,
                        .y = 2960,
                    },
                    eastDirection);
    scen::setOrder(0, V2{
                          .x = 2900,
                          .y = 2700,
                      });
    scen::setOrder(1, V2{
                          .x = 2960,
                          .y = 2440,
                      });
    scen::setOrder(2, V2{
                          .x = 2950,
                          .y = 2830,
                      });
    scen::setOrder(3, V2{
                          .x = 3300,
                          .y = 2960,
                      });
    for (int i = 0; i < sim::SquadCount; i++) {
        sim::Squads[i].isReverseOrder = true;
    }
}


// `setUpCloseQuarters` sets up the `closequarters` scenario: four squads meet at one point
// from four sides, and at `closeReturnSec` each drives back to its start.
void setUpCloseQuarters(const scen::Variant &variant) {
    // Each start lies about 7.5 s from the meeting point at top speed, so that all four squads
    // arrive together. Marine and light tank routes miss the point by 3 to 4 m; TODO: confirm why.
    V2 meeting_point = V2{
        .x = 3100,
        .y = 2700,
    };
    V2 west_marines = vecAdd(meeting_point, V2{
                                                .x = -60,
                                                .y = -3,
                                            });
    V2 east_marines = vecAdd(meeting_point, V2{
                                                .x = 60,
                                                .y = 3,
                                            });
    V2 south_medium = vecAdd(meeting_point, V2{
                                                .x = 0,
                                                .y = -150,
                                            });
    V2 north_light = vecAdd(meeting_point, V2{
                                               .x = 4,
                                               .y = 200,
                                           });
    V2 starts[] = {west_marines, east_marines, south_medium, north_light};
    V2 ends[] = {
        vecAdd(meeting_point,
               V2{
                   .x = 60,
                   .y = -3,
               }),
        vecAdd(meeting_point,
               V2{
                   .x = -60,
                   .y = 3,
               }),
        vecAdd(meeting_point,
               V2{
                   .x = 0,
                   .y = 150,
               }),
        vecAdd(meeting_point,
               V2{
                   .x = 4,
                   .y = -200,
               }),
    };
    addDefaultSquad(variant, marine, starts[0], eastDirection);
    addDefaultSquad(variant, marine, starts[1], vecMult(eastDirection, -1));
    addDefaultSquad(variant, mediumTank, starts[2], northDirection);
    addDefaultSquad(variant, lightTank, starts[3], vecMult(northDirection, -1));
    for (int i = 0; i < sim::SquadCount; i++) {
        scen::setOrder(i, ends[i]);
        scen::setSecondOrder(i, closeReturnSec, starts[i]);
    }
}


// `setBoarding` makes every unit of a squad target the first unit of the carrier squad. The
// units then follow that carrier to board it.
void setBoarding(int squad_index, int carrier_squad_index) {
    int carrier_index = sim::Squads[carrier_squad_index].firstUnitIndex;
    const sim::Squad_ &squad = sim::Squads[squad_index];
    int end_index = squad.firstUnitIndex + squad.unitCount;
    for (int i = squad.firstUnitIndex; i < end_index; i++) {
        sim::Units[i].targetUnitIndex = carrier_index;
    }
}


// `setUpBoarding` sets up the `boarding` scenario: two marine squads board an APC behind
// them, and the APC gets a delayed order to a point past them.
void setUpBoarding(const scen::Variant &variant) {
    V2 marine_center = V2{
        .x = 3100,
        .y = 2700,
    };
    V2 north_offset = vecMult(northDirection, boardingSquadGapM / 2);
    V2 apc_start = vecSub(marine_center, vecMult(eastDirection, boardingApcBehindM));
    V2 apc_end = vecAdd(marine_center, vecMult(eastDirection, boardingApcPastM));
    addDefaultSquad(variant, marine, vecAdd(marine_center, north_offset), eastDirection);
    addDefaultSquad(variant, marine, vecSub(marine_center, north_offset), eastDirection);
    addDefaultSquad(variant, commandApc, apc_start, eastDirection);
    scen::setOrder(2, apc_end);
    scen::order_sec[2] = boardingApcOrderSec;
    setBoarding(0, 2);
    setBoarding(1, 2);
    if (switches::IsFormationBoardingOn && sim::isFormationMode()) {
        scen::setOrder(0, apc_start);
        scen::setOrder(1, apc_start);
    }
}


// `setUpInfantryOrders` sets up `marineorders` and `bigsquads`: two infantry squads beside parked
// light tanks get `infantryOrdersCount` orders past them, `infantryOrdersPeriodSec` apart.
void setUpInfantryOrders(const scen::Variant &variant,
                         const sim::UnitType_ &infantry_type,
                         float squad_gap_m) {
    // Order points relative to the center between the two infantry squads.
    static constexpr V2 orderOffsets[infantryOrdersCount] = {
        {
            .x = 70,
            .y = 0,
        },
        {
            .x = 40,
            .y = 45,
        },
        {
            .x = -10,
            .y = 30,
        },
        {
            .x = 20,
            .y = -15,
        },
        {
            .x = 60,
            .y = 40,
        },
    };
    V2 infantry_center = V2{
        .x = 3100,
        .y = 2700,
    };
    V2 tank_center = vecAdd(infantry_center, V2{
                                                 .x = 30,
                                                 .y = 20,
                                             });
    V2 north_offset = vecMult(northDirection, squad_gap_m / 2);
    addDefaultSquad(variant, infantry_type, vecAdd(infantry_center, north_offset), eastDirection);
    addDefaultSquad(variant, infantry_type, vecSub(infantry_center, north_offset), eastDirection);
    addDefaultSquad(variant, lightTank, tank_center, eastDirection);

    // The north-south gap of the two squads is equal at each order point. The first orders start
    // the run; the others go to the timed order list.
    for (int i = 0; i < infantryOrdersCount; i++) {
        V2 order_point = vecAdd(infantry_center, orderOffsets[i]);
        V2 north_point = vecAdd(order_point, north_offset);
        V2 south_point = vecSub(order_point, north_offset);
        float sec = i * infantryOrdersPeriodSec;
        if (i == 0) {
            scen::setOrder(0, north_point);
            scen::setOrder(1, south_point);
            continue;
        }
        addTimedOrder(0, sec, north_point);
        addTimedOrder(1, sec, south_point);
    }
}


// `getStressPlace` returns a place of the stress grid centered on `center`. Places
// are numbered row by row, from the south-west corner: `place_index` = row * columns + column.
V2 getStressPlace(V2 center, int place_index) {
    float middle_column = (stressColumnCount - 1) / 2.0f;
    float middle_row = (stressRowCount - 1) / 2.0f;
    int column_index = place_index % stressColumnCount;
    int row_index = place_index / stressColumnCount;
    float east_offset = (column_index - middle_column) * stressGapM;
    float north_offset = (row_index - middle_row) * stressGapM;
    return vecAdd(center, V2{
                              .x = east_offset,
                              .y = north_offset,
                          });
}


// `setUpStress` sets up the `stress` scenario: a grid of squads gets three waves of orders,
// to a grid farther east, to the mirrored places of that grid, and back to the start.
void setUpStress(const scen::Variant &variant) {
    static constexpr const sim::UnitType_ *types[stressTypeCount] = {
        &lightTank,
        &mediumTank,
        &heavyTank,
        &marine,
    };

    // The unit types repeat along the grid places.
    V2 start_center = V2{
        .x = 2900,
        .y = 2700,
    };
    V2 east_center = vecAdd(start_center, vecMult(eastDirection, stressAdvanceM));
    int count = stressColumnCount * stressRowCount;
    for (int i = 0; i < count; i++) {
        const sim::UnitType_ *p_Type = types[i % stressTypeCount];
        addDefaultSquad(variant, *p_Type, getStressPlace(start_center, i), eastDirection);
    }
    // Within each wave, squad orders are `stressOrderGapSec` apart. The mirrored place
    // is the place on the opposite side of the grid center.
    int last_index = count - 1;
    for (int i = 0; i < count; i++) {
        float delay_sec = i * stressOrderGapSec;
        scen::setOrder(i, getStressPlace(east_center, i));
        scen::order_sec[i] = delay_sec;
        V2 mirrored_place = getStressPlace(east_center, last_index - i);
        addTimedOrder(i, stressWaveSec + delay_sec, mirrored_place);
        V2 start_place = getStressPlace(start_center, i);
        addTimedOrder(i, 2 * stressWaveSec + delay_sec, start_place);
    }
}


// `isSquadBoosted` tells whether squad `index` is boosted: each boost starts a stagger after the
// previous one, then lasts `boosterSec`, or with `--boostcycle` turns on and off each cycle.
bool isSquadBoosted(const scen::Variant &variant, int index) {
    if (variant.boost_start_sec == noBoost)
        return false;
    float start_sec = variant.boost_start_sec + index * variant.boost_stagger_sec;
    float sec_since_start = sim::NowSec - start_sec;
    if (sec_since_start < 0)
        return false;
    if (variant.boost_cycle_sec == noBoostCycle)
        return sec_since_start < boosterSec;
    return fmod(sec_since_start, 2 * variant.boost_cycle_sec) < variant.boost_cycle_sec;
}


// `giveOrder` sends a squad to its scenario destination. When the scenario also sets a final
// facing, it replaces the facing that the move order chose; a zero vector means no facing.
void giveOrder(int index) {
    sim::Squad_ &squad = sim::Squads[index];
    squad::orderMove(squad, order_destinations[index]);
    V2 facing = scen::order_facings[index];
    if (vecLenSquared(facing) > 0)
        squad.facing = facing;
}


// `giveOrders` gives all undelayed scenario orders on the first tick.
void giveOrders() {
    // All ordered squads are marked as searching before any order, because route searches treat
    // idle squads as parked obstacles, which squads about to leave are not.
    for (int i = 0; i < sim::SquadCount; i++) {
        if (scen::has_order[i] && scen::order_sec[i] <= 0)
            sim::Squads[i].state = sim::SquadState::SEARCHING;
    }
    for (int i = 0; i < sim::SquadCount; i++) {
        if (scen::has_order[i] && scen::order_sec[i] <= 0)
            giveOrder(i);
    }
}


// `giveLateOrders` gives each delayed scenario order once its delay has passed, then clears
// the delay to mark the order as given.
void giveLateOrders() {
    for (int i = 0; i < sim::SquadCount; i++) {
        float time_sec = scen::order_sec[i];
        bool is_due = time_sec > 0 && sim::NowSec >= time_sec;
        if (!scen::has_order[i] || !is_due)
            continue;
        scen::order_sec[i] = 0;
        giveOrder(i);
    }
}


// `giveSecondOrders` gives each squad's second order when its time comes. Unlike the first
// order, it never sets a final facing.
void giveSecondOrders() {
    for (int i = 0; i < sim::SquadCount; i++) {
        bool is_due = sim::NowSec >= second_order_sec[i];
        if (!has_second_order[i] || !is_due)
            continue;
        has_second_order[i] = false;
        squad::orderMove(sim::Squads[i], second_order_destinations[i]);
    }
}


// `giveTimedOrders` gives each order from the timed order list once its time comes.
void giveTimedOrders() {
    for (int i = 0; i < timed_order_count; i++) {
        TimedOrder &order = timed_orders[i];
        if (order.is_given || sim::NowSec < order.sec)
            continue;
        order.is_given = true;
        squad::orderMove(sim::Squads[order.squad_index], order.destination);
    }
}

}        // --------------------- END namespace ---------------------


// Layout names that `--layout` accepts, in the order of the `Layout` values they stand for.
const char *const layoutName[static_cast<int>(Layout::COUNT)] = {
    "square",
    "line",
};

// Scenarios that run when none is named, in this order. The stress, reverse, training, and
// big-squad scenarios run only when named. `stress` is a timing test with 32 squads, and
// `bigsquads` a test of 12-member squads; with either, the compared totals over all scenarios
// would change. `training` holds the random training runs of the neural network (NOTES.md).
// TODO: confirm why `reverse` is left out.
const int scen::runOrder[scen::runOrderCount] = {
    SCENARIO_HEADON,         SCENARIO_HEADON_VALLEYS, SCENARIO_HEAVIES,
    SCENARIO_RIDGE,          SCENARIO_CORRIDOR,       SCENARIO_OVERTAKE,
    SCENARIO_LIGHT_DIAGONAL, SCENARIO_MIXED_GROUP,    SCENARIO_MIXED_GROUP_DIAGONAL,
    SCENARIO_WINDING,        SCENARIO_SIX_SQUADS,     SCENARIO_SINGLE_UNITS,
    SCENARIO_CLOSE_QUARTERS, SCENARIO_BOARDING,       SCENARIO_MARINE_ORDERS,
};

// Scenario names on the command line and in the results.
const char *const scen::scenariosName[scen::scenarioCount] = {
    "headon",        "headonvalleys", "ridge",
    "corridor",      "heavies",       "winding",
    "sixsquads",     "singleunits",   "closequarters",
    "boarding",      "marineorders",  "overtake",
    "lightdiagonal", "stress",        "reverse",
    "training",      "mixedgroup",    "mixedgroupdiagonal",
    "bigsquads",
};

// Description of each scenario, written into the trace file with each run.
const char *const scen::scenariosDescription[scen::scenarioCount] = {
    "FZ7, on a plateau bounded by cliffs: a light-tank squad and a "
    "medium-tank squad meet head-on as they swap ends.",
    "MISSION10: two medium-tank squads meet head-on in the winding "
    "valleys between hill ridges.",
    "W_MISSION4: medium and heavy tanks drive next to each other around a "
    "long cliff band.",
    "MISSION10: medium, light and heavy tanks follow each other through "
    "valleys with seven turns.",
    "FZ7, on a plateau bounded by cliffs: two heavy-tank squads meet "
    "head-on as they swap ends, and a third crosses both of their routes.",
    "MISSION6: light, medium, heavy and marine squads drive one after "
    "another, the fastest first, through wide cliff valleys with frequent, "
    "sharp turns, and never meet.",
    "FZ1, open field: six light, medium and heavy squads stand in a "
    "row facing east and form a new row along their way, 250 m "
    "ahead, facing south.",
    "FZ7, on a plateau bounded by cliffs: a medium-tank squad drives "
    "north, and three command APCs, each a squad of one unit, meet it "
    "head-on, cross its route and follow it. South of the plateau, a "
    "fourth APC turns around and drives alone.",
    "FZ1, open field: two marine squads meet head-on, and a medium "
    "and a light tank squad meet head-on across their way, all four "
    "at the same point and the same time; 16 s after the start, "
    "each squad turns back to its start, and they meet again.",
    "FZ1, open field: two marine squads stand next to each other and get "
    "the order to board a command APC 60 m behind them. 2 s later, the APC "
    "gets the order to drive to a point 150 m past them, so its way leads "
    "through them.",
    "FZ1, open field: two marine squads stand next to each other, "
    "close to a parked light-tank squad, and get five move orders "
    "8 s apart, each in another direction, that lead past the "
    "tanks.",
    "FZ1, open field: a heavy, a medium and a light squad drive east in a "
    "column, the slowest first, 45 m apart. Their destinations lie on the "
    "same line, 60 m apart, the faster squads farther ahead, so the faster "
    "squads must get past the slower ones.",
    "FZ1, open field: four light squads stand side by side facing "
    "east, as close as the game places squads for a group move "
    "order. Their target lies 400 m east and 400 m north, so each "
    "drives diagonally, to a row laid out facing north-east.",
    "FZ1, open field, stress test: 32 light, medium, heavy and marine squads "
    "stand in a grid of 8 columns and 4 rows. In three waves 6 s apart, the "
    "squads get orders one after another, 0.1 s apart: to a grid 300 m east, "
    "then to the mirrored places of that grid, then back to the start "
    "grid.",
    "FZ1, open field: four squads face east and get backward move orders. "
    "A medium-tank squad backs to a point behind it, a heavy-tank squad to "
    "a point behind and to its right, and a light-tank squad turns around "
    "on the spot and backs to a point ahead of it; a marine squad walks "
    "forward, since infantry never reverses.",
    "Training orders for neural pathing: a random map, and random squads "
    "whose orders cross near one point, some of them parked there.",
    "FZ1, open field: eight squads of mixed unit types stand in two "
    "rows of four facing east, as close as the game places squads for "
    "a group move order. Front row, from north to south: scouts, light "
    "tanks, medium tanks and a command APC; back row: artillery, "
    "medium tanks, Jaegers and artillery. One group order sends them "
    "400 m east, to two rows laid out the same way, and each squad "
    "gets the target that matches its place in the group.",
    "FZ1, open field: the eight mixed squads of mixedgroup "
    "stand in the same two rows facing east. Their group "
    "order target lies 400 m east and 400 m north, so they "
    "drive diagonally, to two rows laid out facing "
    "north-east, and each squad gets the target that matches "
    "its place in the group.",
    "FZ1, open field: two Faithful squads of 12 members stand next to "
    "each other, close to a parked light-tank squad, and get five move "
    "orders 8 s apart, each in another direction, that lead past the "
    "tanks.",
};

// First orders of the scenario, indexed by squad. Each squad has at most one first order, given
// at `scen::order_sec` (0 for the first tick), and one second order. Further orders go to the
// timed order list. A zero `scen::order_facings` entry leaves the facing to the move order.
V2 scen::order_facings[sim::maxSquads];
bool scen::has_order[sim::maxSquads];
float scen::order_sec[sim::maxSquads];


// `scen::giveDueOrders` gives the undelayed first orders on the first tick, then the delayed
// first orders, the second orders, and the timed orders whose time has come.
void scen::giveDueOrders(bool is_first_tick) {
    if (is_first_tick)
        giveOrders();
    giveLateOrders();
    giveSecondOrders();
    giveTimedOrders();
}


// `scen::hasPendingOrder` tells whether any scenario order is still waiting for its time. A run
// must not end while squads are idle between two orders.
bool scen::hasPendingOrder() {
    for (int i = 0; i < timed_order_count; i++) {
        if (!timed_orders[i].is_given)
            return true;
    }
    for (int i = 0; i < sim::SquadCount; i++) {
        bool has_delayed_order = scen::has_order[i] && scen::order_sec[i] > 0;
        if (has_delayed_order || has_second_order[i])
            return true;
    }
    return false;
}


// `scen::isFreeSpot` tells whether a unit of `radius` and `terrain_class` can start at `point`:
// on a cell passable for its class, `startGapM` from all units placed so far.
bool scen::isFreeSpot(V2 point, float radius, int terrain_class) {
    // Cell values above the terrain class are impassable for it.
    if (grid::getCellAt(point.x, point.y) > terrain_class)
        return false;
    for (int i = 0; i < sim::UnitCount; i++) {
        float min_distance = radius + sim::Units[i].type->radius + startGapM;
        float dist2 = vecLenSquared(vecSub(sim::Units[i].position, point));
        if (dist2 < squared(min_distance))
            return false;
    }
    return true;
}


// `scen::addSquad` adds a parked squad with a formation centered on `row_center` and facing
// `direction`. When jitter is on, it moves the whole squad first, then each unit a little.
void scen::addSquad(const scen::Variant &variant,
                    const sim::UnitType_ &unit_type,
                    int member_count,
                    V2 row_center,
                    V2 direction,
                    int formation_type) {

    sim::Squad_ &squad = sim::Squads[sim::SquadCount];
    squad = sim::Squad_{};
    squad.unitType = &unit_type;
    squad.index = sim::SquadCount;
    squad.firstUnitIndex = sim::UnitCount;
    squad.unitCount = member_count;
    squad.formationType = formation_type;
    squad.layoutFacing = direction;
    gc::initSearch(squad.search);

    // A failed layout means a wrong scenario position, and the program stops. Otherwise, the
    // units would start at undefined parking positions.
    float parking_pos[2 * sim::maxUnits];
    bool is_laid_out = gc::layOutFormation(row_center.x, row_center.y, direction.x, direction.y,
                                           unit_type.radius, unit_type.terrainClass,
                                           formation_type, span(parking_pos, 2 * member_count));
    if (!is_laid_out) {
        fprintf(stderr, "cannot lay out squad %d\n", sim::SquadCount);
        exit(EXIT_FAILURE);
    }
    if (jitter_state != 0)
        jitterSquad(unit_type, member_count, row_center, direction, formation_type, parking_pos,
                    jitter_state);

    // Each unit starts at its parking position, facing `direction`. A jittered unit position
    // is kept only if the spot is free; the angle jitter always applies.
    float direction_angle = atan2(direction.x, direction.y);
    for (int i = 0; i < member_count; i++) {
        V2 position = sim::getPairPoint(parking_pos, i);
        float angle = direction_angle;
        if (jitter_state != 0) {
            // Each jitter is a uniform draw in [-1, 1).
            float x_jitter = rng::drawSignedFraction(jitter_state);
            float y_jitter = rng::drawSignedFraction(jitter_state);
            float angle_jitter = rng::drawSignedFraction(jitter_state);
            V2 moved = vecAdd(position, V2{
                                            .x = x_jitter * unitJitterM,
                                            .y = y_jitter * unitJitterM,
                                        });
            if (scen::isFreeSpot(moved, unit_type.radius, unit_type.terrainClass))
                position = moved;
            angle += angle_jitter * unitJitterRad;
        }
        addUnit(variant, unit_type, position, angle, direction);
    }
    sim::SquadCount++;
}


// `scen::setOrder` sets the first order of a squad, given on the first tick unless the
// scenario also sets a delay in `scen::order_sec`.
void scen::setOrder(int index, V2 destination) {
    order_destinations[index] = destination;
    scen::has_order[index] = true;
}


// `scen::setSecondOrder` sets an order that replaces the current one at `sec`.
void scen::setSecondOrder(int index, float sec, V2 destination) {
    second_order_destinations[index] = destination;
    second_order_sec[index] = sec;
    has_second_order[index] = true;
}


// `scen::clear` removes all units, squads, and scenario orders. Destinations are left as
// they are, since they are only read for orders that are set again.
void scen::clear() {
    sim::UnitCount = 0;
    sim::SquadCount = 0;
    memset(scen::has_order, 0, sizeof scen::has_order);
    memset(scen::order_sec, 0, sizeof scen::order_sec);
    memset(has_second_order, 0, sizeof has_second_order);
    timed_order_count = 0;
    memset(scen::order_facings, 0, sizeof scen::order_facings);
}


// `scen::setUp` loads the map of a scenario, places its squads, and sets their orders. A nonzero
// `seed` turns on start jitter, with a random sequence of its own for each scenario.
void scen::setUp(int scenario_index, unsigned seed, const scen::Variant &variant) {
    uint32_t key = scenarioJitterKey[scenario_index];
    uint32_t scenario_hash = key * scenarioHashMultiplier + 1;
    jitter_state = 0;
    if (seed != 0)
        jitter_state = rng::start((seed * hashing::knuthFactor) ^ scenario_hash);

    scen::clear();
    if (scenarioMap[scenario_index])
        sim::loadMap(scenarioMap[scenario_index]);

    // Squads are numbered in the order each setup adds them; orders refer to these numbers.
    switch (scenario_index) {
    case SCENARIO_HEADON:
        setUpPlateauHeadOn(variant, lightTank, mediumTank);
        break;
    case SCENARIO_HEADON_VALLEYS:
        setUpHeadOnValleys(variant);
        break;
    case SCENARIO_RIDGE:
        setUpRidge(variant);
        break;
    case SCENARIO_CORRIDOR:
        setUpCorridor(variant);
        break;
    case SCENARIO_HEAVIES:
        setUpHeavies(variant);
        break;
    case SCENARIO_WINDING:
        setUpWinding(variant);
        break;
    case SCENARIO_SIX_SQUADS:
        setUpSixSquads(variant);
        break;
    case SCENARIO_SINGLE_UNITS:
        setUpSingleUnits(variant);
        break;
    case SCENARIO_CLOSE_QUARTERS:
        setUpCloseQuarters(variant);
        break;
    case SCENARIO_BOARDING:
        setUpBoarding(variant);
        break;
    case SCENARIO_MARINE_ORDERS:
        setUpInfantryOrders(variant, marine, marineOrdersSquadGapM);
        break;
    case SCENARIO_BIG_SQUADS:
        setUpInfantryOrders(variant, faithful, bigSquadsSquadGapM);
        break;
    case SCENARIO_OVERTAKE:
        setUpOvertake(variant);
        break;
    case SCENARIO_LIGHT_DIAGONAL: {
        static constexpr const sim::UnitType_ *lightTypes[groupMoveSquadCount] = {
            &lightTank,
            &lightTank,
            &lightTank,
            &lightTank,
        };

        // On FZ1, a 140 m wide band along the diagonal from (2800, 2600) is free terrain (map
        // file); from (2800, 2700), the target row would lie on blocking terrain.
        V2 east_offset = vecMult(eastDirection, groupMoveAdvanceM);
        V2 north_offset = vecMult(northDirection, diagonalNorthM);
        setUpGroupMove(variant, lightTypes,
                       V2{
                           .x = 2800,
                           .y = 2600,
                       },
                       vecAdd(east_offset, north_offset));
        break;
    }
    case SCENARIO_MIXED_GROUP:
        setUpMixedGroup(variant, vecMult(eastDirection, groupMoveAdvanceM));
        break;
    case SCENARIO_MIXED_GROUP_DIAGONAL: {
        V2 east_offset = vecMult(eastDirection, groupMoveAdvanceM);
        V2 north_offset = vecMult(northDirection, diagonalNorthM);
        setUpMixedGroup(variant, vecAdd(east_offset, north_offset));
        break;
    }
    case SCENARIO_STRESS:
        setUpStress(variant);
        break;
    case SCENARIO_REVERSE:
        setUpReverse(variant);
        break;
    case SCENARIO_TRAINING:
        train::setUpOrders(variant, seed);
        break;
    default:
        break;
    }
}


// `scen::updateSpeedEffects` recomputes the top speed and acceleration of every unit for the
// current tick from the base values: first the boost, then the reverse speed limit.
void scen::updateSpeedEffects(const scen::Variant &variant) {
    for (int i = 0; i < sim::UnitCount; i++) {
        sim::Unit_ &unit = sim::Units[i];
        unit.topSpeed = unit.baseTopSpeed;
        unit.acceleration = unit.type->acceleration;
        if (isSquadBoosted(variant, unit.squadIndex)) {
            unit.topSpeed *= boosterFactor;
            unit.acceleration *= boosterFactor;
        }
        if (unit.isReversing)
            unit.topSpeed *= sim::reverseSpeedFraction;
    }
}
