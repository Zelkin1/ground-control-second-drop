// metrics.cpp measures the units and squads after each tick, writes the replay trace as JSON, and
// prints one result row per squad at the end of a run.

#include <algorithm>
#include <cstdio>

#include "sim.h"
#include "grid.h"
#include "simulator.h"
#include "formation.h"
#include "fast_math.h"

using namespace std;

namespace {

// Share of top speed that a unit reaches before each counted stop.
constexpr float fastSpeedFraction = 0.5f;
constexpr float slowSpeedFraction = 0.15f;        // of top speed; slower units count as slow
constexpr float topSpeedFraction = 0.95f;         // of top speed; from it on: top speed
constexpr float stuckAfterSec = 3.0f;             // slow time in a row before a unit is stuck
constexpr float arrivingRadii = 3.0f;             // unit radii from the parking spot: arriving
// Turn rate above which a slow unit counts as turning on the spot.
constexpr float turnOnSpotRadPerSec = 0.4f;
// Share of top speed below which a fast turning unit counts as turning on the spot.
constexpr float turnOnSpotSpeedFraction = 0.2f;
// Overlap with terrain that counts as in terrain.
constexpr float terrainDepthM = 0.5f;
// Gap between units that still counts as a touch.
constexpr float touchMarginM = 0.35f;
constexpr float lostRadii = 3.0f;                // unit radii; a larger parking error is lost
constexpr float traceGridMarginM = 60.0f;        // terrain written around the seen area
constexpr float traceLaneStepM = 4.0f;           // distance between lane points in the trace
constexpr float unseenEdgeM = 1e9f;              // start bounds; the first point replaces them
constexpr float noEventSec = -1.0f;              // result time of an event that did not happen

// Unit state bits in each trace frame, shown by the replay. ORCA stands for optimal reciprocal
// collision avoidance.
enum {
    TRACE_STOPPED = 1,
    TRACE_WAITING = 2,
    TRACE_AVOIDANCE_TURNING = 4,
    TRACE_TURNING_ON_SPOT = 8,
    TRACE_TOUCHING = 16,        // touching another unit
    TRACE_ORCA_AVOIDING = 32,
};


// `measureTurnOnSpot` flags a unit of a moving squad as turning on the spot while it turns fast
// at a low speed, and adds up its time spent turning on the spot.
void measureTurnOnSpot(sim::Unit_ &unit, bool is_moving_squad, float speed) {
    float top_speed = unit.topSpeed;
    float da = unit.angle - unit.previousAngle;        // angle change over this tick

    // Without wrapping the change into [-pi, pi], a small turn across the jump from pi to -pi
    // would look like an almost full turn.
    if (da > pi)
        da -= 2 * pi;
    if (da < -pi)
        da += 2 * pi;

    bool is_turning_fast = fabs(da) > turnOnSpotRadPerSec * sim::TickSec;
    bool is_slow_for_turn_on_spot = speed < turnOnSpotSpeedFraction * top_speed;
    unit.isTurningOnSpot = is_moving_squad && is_turning_fast && is_slow_for_turn_on_spot;
    if (unit.isTurningOnSpot)
        unit.turnOnSpotSec += sim::TickSec;
    unit.previousAngle = unit.angle;
}


// `measureUnit` updates the tick counters of `unit`: stops, slow, stuck, travel, top speed, spot
// turn, and terrain times, and the onsets of terrain sliding and ORCA avoidance.
void measureUnit(sim::Unit_ &unit) {
    bool is_moving_squad = sim::Squads[unit.squadIndex].state == sim::SquadState::MOVING;
    float speed = vecLen(unit.velocity);
    float top_speed = unit.topSpeed;
    float slow_speed = slowSpeedFraction * top_speed;

    // Stops, slow time, and travel time count only while the unit heads to its parking spot.
    // Near the spot, a unit slows down to park.
    float parking_distance = vecLen(vecSub(unit.position, unit.parkingPosition));
    float arriving_distance = arrivingRadii * unit.type->radius;
    bool is_away_from_parking = parking_distance > arriving_distance;
    bool is_heading_to_parking = is_moving_squad && !unit.isStopped && is_away_from_parking;
    bool is_slow = speed < slow_speed;

    // A stop is a drop to slow speed after the unit was fast. Clearing `wasFast` counts it once;
    // otherwise each slow tick would count as a stop.
    if (speed > fastSpeedFraction * top_speed)
        unit.wasFast = true;
    if (is_heading_to_parking && unit.wasFast && is_slow) {
        unit.stopCount++;
        unit.wasFast = false;
    }
    // Stuck time is the slow time after `stuckAfterSec` of slowness in a row.
    if (is_heading_to_parking && is_slow) {
        unit.slowSec += sim::TickSec;
        unit.slowRunSec += sim::TickSec;
        if (unit.slowRunSec > stuckAfterSec)
            unit.stuckSec += sim::TickSec;
    } else {
        unit.slowRunSec = 0;
    }
    if (is_heading_to_parking) {
        unit.travelSec += sim::TickSec;
        if (speed >= topSpeedFraction * top_speed)
            unit.topSpeedSec += sim::TickSec;
    }
    measureTurnOnSpot(unit, is_moving_squad, speed);

    // A unit is in terrain when its circle, shrunk by `terrainDepthM`, overlaps terrain
    // that blocks it.
    float inner_radius = unit.type->radius - terrainDepthM;
    int terrain_class = unit.type->terrainClass;
    if (is_moving_squad && !maps::isCircleClear(unit.position, inner_radius, terrain_class))
        unit.inTerrainSec += sim::TickSec;

    // Only the onsets count: the ticks where terrain sliding or ORCA avoidance begins.
    if (unit.isTerrainSliding && !unit.wasTerrainSliding && is_moving_squad)
        unit.terrainSlideCount++;
    unit.wasTerrainSliding = unit.isTerrainSliding;
    if (unit.isOrcaAvoiding && !unit.wasOrcaAvoiding && is_moving_squad)
        unit.avoidanceOnsetCount++;
    unit.wasOrcaAvoiding = unit.isOrcaAvoiding;
}


// `measureContacts` counts each new touch of the unit at `index` with a higher-index unit as a
// bump within its squad or with another squad, and marks both units as in contact.
void measureContacts(int index) {
    sim::Unit_ &unit = sim::Units[index];

    // Carried units ride inside their carrier and touch nobody.
    if (unit.isCarried)
        return;
    for (int i = index + 1; i < sim::UnitCount; i++) {
        sim::Unit_ &other = sim::Units[i];
        if (other.isCarried) {
            unit.areUnitsTouched[i] = false;
            continue;
        }
        float sum = unit.type->radius + other.type->radius;
        float touch_distance = sum + touchMarginM;
        float dist2 = vecLenSquared(vecSub(unit.position, other.position));
        bool is_touching = dist2 < squared(touch_distance);

        // The touch state of a pair is kept on the unit with the lower index.
        bool is_new_touch = is_touching && !unit.areUnitsTouched[i];
        if (is_new_touch) {
            if (unit.squadIndex == other.squadIndex) {
                unit.ownBumpCount++;
                other.ownBumpCount++;
            } else {
                unit.otherBumpCount++;
                other.otherBumpCount++;
            }
        }
        unit.areUnitsTouched[i] = is_touching;
        if (is_touching) {
            unit.isInContact = true;
            other.isInContact = true;
        }
    }
}


// `measureSpread` updates the maximum and the mean sums of the squad spread: the largest member
// distance from the center, beyond that of the parking layout (`spreadReference`).
void measureSpread(sim::Squad_ &squad) {
    int first_index = squad.firstUnitIndex;
    int end_index = squad.firstUnitIndex + squad.unitCount;
    V2 center = V2{
        .x = 0,
        .y = 0,
    };
    for (int i = first_index; i < end_index; i++) {
        center = vecAdd(center, sim::Units[i].position);
    }
    center = vecMult(center, 1.0f / squad.unitCount);

    float spread = 0;
    for (int i = first_index; i < end_index; i++) {
        float dist = vecLen(vecSub(sim::Units[i].position, center));
        if (dist > spread)
            spread = dist;
    }
    // A squad as compact as its parking layout has spread 0.
    spread -= squad.spreadReference;
    if (spread < 0)
        spread = 0;
    if (spread > squad.maxSpread)
        squad.maxSpread = spread;
    squad.spreadSum += spread;
    squad.spreadCount++;
}


// Corners of the box around the unit positions in the trace frames and the squad routes.
struct SeenBox {
    V2 min = {};
    V2 max = {};
};

// Seen box of the current run; `writeTraceGrid()` writes the terrain in it.
constinit SeenBox sb;


// `extendSeenArea` grows the seen `box` to hold `point`.
void extendSeenArea(V2 point, SeenBox &box) {
    box.min.x = fmin(box.min.x, point.x);
    box.min.y = fmin(box.min.y, point.y);
    box.max.x = fmax(box.max.x, point.x);
    box.max.y = fmax(box.max.y, point.y);
}


// `getTraceBits` packs the unit states that the replay shows into the `TRACE_*` bits.
int getTraceBits(const sim::Unit_ &unit) {
    int bits = 0;
    if (unit.isStopped)
        bits += TRACE_STOPPED;
    if (unit.waitSec > 0)
        bits += TRACE_WAITING;
    if (unit.isAvoidanceTurning)
        bits += TRACE_AVOIDANCE_TURNING;
    if (unit.isTurningOnSpot)
        bits += TRACE_TURNING_ON_SPOT;
    if (unit.isInContact)
        bits += TRACE_TOUCHING;
    if (unit.isOrcaAvoiding)
        bits += TRACE_ORCA_AVOIDING;
    return bits;
}


// `writeTraceLane` writes the lane points of `unit` every `traceLaneStepM` along the squad
// route, and a null, which breaks the replay lane line, where the passage is too narrow.
void writeTraceLane(FILE *p_TraceFile, const sim::Squad_ &squad, const sim::Unit_ &unit) {
    float length = squad.routeLength;
    int last_sample_index = static_cast<int>(floor(length / traceLaneStepM));
    for (int i = 0; i <= last_sample_index; i++) {
        float route_dist = i * traceLaneStepM;
        const char *p_Separator = (route_dist <= 0) ? "" : ",";
        V2 point = form::getLanePoint(squad, unit, route_dist);
        form::LaneCrossSection_ cross_section = form::getLaneCrossSection(squad, route_dist);
        if (cross_section.isWideEnough)
            fprintf(p_TraceFile, "%s[%.1f,%.1f]", p_Separator, point.x, point.y);
        else
            fprintf(p_TraceFile, "%snull", p_Separator);
    }
}


// `writeTraceSquadShape` opens the trace object of a squad, left open for the results: unit type,
// boarding and order flags, route, parking spots, and each member's lane with lanes on.
void writeTraceSquadShape(FILE *p_TraceFile, sim::Squad_ &squad, int squad_index) {
    // The boarding flag marks a squad with members that head to a carrier.
    const char *p_Name = squad.unitType->name;
    fprintf(p_TraceFile, "%s{\"type\":\"%s\",", (squad_index == 0) ? "" : ",", p_Name);
    if (sim::Units[squad.firstUnitIndex].targetUnitIndex != sim::noTargetUnit)
        fprintf(p_TraceFile, "\"boarding\":1,");
    fprintf(p_TraceFile, "\"moving\":%d,\"route\":[", scen::has_order[squad_index] ? 1 : 0);
    for (int i = 0; i < squad.routeCount; i++) {
        V2 point = squad.route[i];
        const char *p_Separator = (i == 0) ? "" : ",";
        fprintf(p_TraceFile, "%s[%.1f,%.1f]", p_Separator, point.x, point.y);
    }
    // Parking spots, in member order.
    int first_index = squad.firstUnitIndex;
    int end_index = squad.firstUnitIndex + squad.unitCount;
    fprintf(p_TraceFile, "],\"parking\":[");
    for (int i = first_index; i < end_index; i++) {
        V2 parking_pos = sim::Units[i].parkingPosition;
        const char *p_Separator = (i == first_index) ? "" : ",";
        fprintf(p_TraceFile, "%s[%.1f,%.1f]", p_Separator, parking_pos.x, parking_pos.y);
    }
    fprintf(p_TraceFile, "]");

    // Lanes exist only in formation mode, with `--smoothdriving` on, for a squad with an order.
    bool has_lanes =
        sim::isFormationMode() && switches::IsSmoothDrivingOn && scen::has_order[squad_index];
    if (!has_lanes)
        return;

    // In a column, `form::getLanePoint()` would put every member on the middle line. The
    // flag is cleared while the lanes are written and restored after.
    bool was_in_column = squad.isInColumn;
    squad.isInColumn = false;
    fprintf(p_TraceFile, ",\"lanes\":[");
    for (int i = first_index; i < end_index; i++) {
        fprintf(p_TraceFile, "%s[", (i == first_index) ? "" : ",");
        writeTraceLane(p_TraceFile, squad, sim::Units[i]);
        fputc(']', p_TraceFile);
    }
    fputc(']', p_TraceFile);
    squad.isInColumn = was_in_column;
}


// Results of one squad for a run, as printed and written to the trace. Fields ending in
// `_per_member` are means over the members; the other counts and times are sums over them.
struct ResultRow {
    float arrive_sec;        // from the order to the arrival
    float stops_per_member;
    float slow_sec_per_member;
    float stuck_sec_per_member;
    float turn_on_spot_sec_per_member;
    int wait_count;
    float avoidance_turn_sec;
    float orca_avoidance_sec;
    int own_bump_count;          // bumps between members, each counted once
    int other_bump_count;        // bumps with units of other squads
    int terrain_slide_count;
    float in_terrain_sec_per_member;
    float avoidance_onset_count_per_member;
    float top_speed_percent;        // share of travel time at top speed
    float start_sec;                // from the order to the squad start
    float mean_spread;
    float parking_error_per_member;        // distance from the parking spot at the end
    float parking_error_max;
    int lost_count;                 // members too far from their parking spot
    const char *p_StateText;        // suffix for a squad that did not arrive
};

// Totals over the members of one squad, computed by `addUpMembers`.
struct MemberSums {
    int stop_count;
    int wait_count;
    int lost_count;
    int own_bump_sum;        // each bump within the squad counted twice
    int other_bump_count;
    int terrain_slide_count;
    int avoidance_onset_count;
    float slow_sec;
    float stuck_sec;
    float travel_sec;
    float top_speed_sec;
    float in_terrain_sec;
    float turn_on_spot_sec;
    float parking_error_sum;
    float parking_error_max;
    float avoidance_turn_sec;
    float orca_avoidance_sec;
};


// `getStateText` returns the row suffix for a squad that was denied its order or did not arrive,
// and an empty string for a squad that arrived.
const char *getStateText(const sim::Squad_ &squad) {
    if (squad.state == sim::SquadState::DENIED)
        return " DENIED";
    if (squad.state != sim::SquadState::ARRIVED)
        return " NOT ARRIVED";
    return "";
}


// `addUpMembers` adds up the counters of the squad members, and their parking errors: the
// distance of each member from its parking spot at the end of the run.
MemberSums addUpMembers(const sim::Squad_ &squad) {
    MemberSums sums = {};
    int end_index = squad.firstUnitIndex + squad.unitCount;
    for (int i = squad.firstUnitIndex; i < end_index; i++) {
        // Parking error and lost members.
        const sim::Unit_ &unit = sim::Units[i];
        float parking_error = vecLen(vecSub(unit.position, unit.parkingPosition));
        sums.parking_error_sum += parking_error;
        if (parking_error > sums.parking_error_max)
            sums.parking_error_max = parking_error;
        bool is_lost = parking_error > lostRadii * unit.type->radius;
        if (is_lost)
            sums.lost_count++;

        // Counters that `metrics::measure()` updated over the run.
        sums.stop_count += unit.stopCount;
        sums.wait_count += unit.waitCount;
        sums.own_bump_sum += unit.ownBumpCount;
        sums.other_bump_count += unit.otherBumpCount;
        sums.terrain_slide_count += unit.terrainSlideCount;
        sums.avoidance_onset_count += unit.avoidanceOnsetCount;
        sums.in_terrain_sec += unit.inTerrainSec;
        sums.slow_sec += unit.slowSec;
        sums.stuck_sec += unit.stuckSec;
        sums.travel_sec += unit.travelSec;
        sums.top_speed_sec += unit.topSpeedSec;
        sums.avoidance_turn_sec += unit.avoidanceTurnSec;
        sums.orca_avoidance_sec += unit.orcaAvoidanceSec;
        sums.turn_on_spot_sec += unit.turnOnSpotSec;
    }
    return sums;
}


// `makeResultRow` computes the results of one squad from its members' totals: times counted
// from the order, means per member, and the share of travel time at top speed.
ResultRow makeResultRow(const sim::Squad_ &squad) {
    MemberSums sums = addUpMembers(squad);

    // Times of events that did not happen stay at `noEventSec`.
    float start_sec = noEventSec;
    if (squad.startTimeSec != sim::notStartedSec)
        start_sec = squad.startTimeSec - squad.orderTimeSec;
    float arrive_sec = noEventSec;
    if (squad.state == sim::SquadState::ARRIVED)
        arrive_sec = squad.arriveTimeSec - squad.orderTimeSec;

    // A squad that never moved has no spread samples, and a squad without travel time has no
    // top speed share.
    float mean_spread = 0;
    if (squad.spreadCount != 0)
        mean_spread = squad.spreadSum / squad.spreadCount;
    float top_speed_percent = 0;
    if (sums.travel_sec > 0)
        top_speed_percent = percentPerWhole * sums.top_speed_sec / sums.travel_sec;

    // The sum of bumps within the squad is halved, because each was counted on both members.
    float member_count = squad.unitCount;
    return ResultRow{
        .arrive_sec = arrive_sec,
        .stops_per_member = sums.stop_count / member_count,
        .slow_sec_per_member = sums.slow_sec / member_count,
        .stuck_sec_per_member = sums.stuck_sec / member_count,
        .turn_on_spot_sec_per_member = sums.turn_on_spot_sec / member_count,
        .wait_count = sums.wait_count,
        .avoidance_turn_sec = sums.avoidance_turn_sec,
        .orca_avoidance_sec = sums.orca_avoidance_sec,
        .own_bump_count = sums.own_bump_sum / 2,
        .other_bump_count = sums.other_bump_count,
        .terrain_slide_count = sums.terrain_slide_count,
        .in_terrain_sec_per_member = sums.in_terrain_sec / member_count,
        .avoidance_onset_count_per_member = sums.avoidance_onset_count / member_count,
        .top_speed_percent = top_speed_percent,
        .start_sec = start_sec,
        .mean_spread = mean_spread,
        .parking_error_per_member = sums.parking_error_sum / member_count,
        .parking_error_max = sums.parking_error_max,
        .lost_count = sums.lost_count,
        .p_StateText = getStateText(squad),
    };
}


// `printResultRow` prints the result table row of one squad.
void printResultRow(int scenario_index,
                    int squad_index,
                    const sim::Squad_ &squad,
                    const ResultRow &row) {

    printf("%-13s %-8s %d ", scen::scenariosName[scenario_index],
           sim::modeName[static_cast<int>(sim::ActiveAvoidMode)], squad_index);
    printf("%-13s %2d ", squad.unitType->name, squad.unitCount);

    // Result columns, in the order of the header.
    printf("%6.1f %5.2f ", row.arrive_sec, row.stops_per_member);
    printf("%6.1f %6.1f ", row.slow_sec_per_member, row.stuck_sec_per_member);
    printf("%6.1f %5d ", row.turn_on_spot_sec_per_member, row.wait_count);
    printf("%6.1f %6.1f ", row.avoidance_turn_sec, row.orca_avoidance_sec);
    printf("%4d %4d %7d ", row.own_bump_count, row.other_bump_count, row.terrain_slide_count);
    printf("%9.1f %5.1f ", row.in_terrain_sec_per_member, row.mean_spread);
    printf("%6.1f %5.1f ", squad.maxSpread, row.parking_error_per_member);
    printf("%5.1f %4d ", row.parking_error_max, row.lost_count);
    printf("%4d %5d ", squad.crossingCount, squad.swapCount);
    printf("%5.1f %5.1f ", row.avoidance_onset_count_per_member, row.top_speed_percent);
    printf("%5.2f%s\n", row.start_sec, row.p_StateText);
}


// `writeTraceResult` writes the results of a squad into its trace object and closes the object.
void writeTraceResult(FILE *p_TraceFile, const sim::Squad_ &squad, const ResultRow &row) {
    fprintf(p_TraceFile, ",\"arrive\":%.1f", row.arrive_sec);
    fprintf(p_TraceFile, ",\"stops\":%.2f", row.stops_per_member);
    fprintf(p_TraceFile, ",\"slow\":%.1f", row.slow_sec_per_member);
    fprintf(p_TraceFile, ",\"stuck\":%.1f", row.stuck_sec_per_member);
    fprintf(p_TraceFile, ",\"onspot\":%.1f", row.turn_on_spot_sec_per_member);
    fprintf(p_TraceFile, ",\"waits\":%d", row.wait_count);
    fprintf(p_TraceFile, ",\"avoid_turn\":%.1f", row.avoidance_turn_sec);
    fprintf(p_TraceFile, ",\"orca\":%.1f", row.orca_avoidance_sec);
    fprintf(p_TraceFile, ",\"bumps_own\":%d", row.own_bump_count);
    fprintf(p_TraceFile, ",\"bumps_other\":%d", row.other_bump_count);
    fprintf(p_TraceFile, ",\"terrain\":%d", row.terrain_slide_count);
    fprintf(p_TraceFile, ",\"in_terrain\":%.1f", row.in_terrain_sec_per_member);
    fprintf(p_TraceFile, ",\"spread\":%.1f", row.mean_spread);
    fprintf(p_TraceFile, ",\"spread_max\":%.1f", squad.maxSpread);
    fprintf(p_TraceFile, ",\"park_err\":%.1f", row.parking_error_per_member);
    fprintf(p_TraceFile, ",\"park_err_max\":%.1f", row.parking_error_max);
    fprintf(p_TraceFile, ",\"lost\":%d", row.lost_count);
    fprintf(p_TraceFile, ",\"onset_count\":%.1f", row.avoidance_onset_count_per_member);
    fprintf(p_TraceFile, ",\"top_speed\":%.1f", row.top_speed_percent);
    fprintf(p_TraceFile, ",\"start\":%.2f", row.start_sec);
    fprintf(p_TraceFile, ",\"swaps\":%d}", squad.swapCount);
}


// `writeTraceGrid` writes the terrain cells of the seen box and a margin, one digit per cell, row
// by row; it runs after the final frame, when the box holds all unit positions.
void writeTraceGrid(FILE *p_TraceFile) {
    // The routes are added to the box too; otherwise, a route could leave the written terrain.
    for (int i = 0; i < sim::SquadCount; i++) {
        const sim::Squad_ &squad = sim::Squads[i];
        for (int j = 0; j < squad.routeCount; j++) {
            extendSeenArea(squad.route[j], sb);
        }
    }
    // Cell bounds of the written terrain, inclusive, limited to the grid.
    int last_cell = gc::gridCellsPerSide - 1;
    int min_cell_x = sim::getCellCoordinate(sb.min.x - traceGridMarginM);
    int min_cell_y = sim::getCellCoordinate(sb.min.y - traceGridMarginM);
    int max_cell_x = sim::getCellCoordinate(sb.max.x + traceGridMarginM);
    int max_cell_y = sim::getCellCoordinate(sb.max.y + traceGridMarginM);
    min_cell_x = clamp(min_cell_x, 0, last_cell);
    min_cell_y = clamp(min_cell_y, 0, last_cell);
    max_cell_x = clamp(max_cell_x, 0, last_cell);
    max_cell_y = clamp(max_cell_y, 0, last_cell);
    int width_cells = max_cell_x - min_cell_x + 1;
    int height_cells = max_cell_y - min_cell_y + 1;

    // Each digit is the terrain value that `grid::getCell` returns.
    fprintf(p_TraceFile, ",\"grid\":{\"x0\":%d,\"y0\":%d,", min_cell_x, min_cell_y);
    fprintf(p_TraceFile, "\"w\":%d,\"h\":%d,\"cells\":\"", width_cells, height_cells);
    for (int y = min_cell_y; y <= max_cell_y; y++) {
        for (int x = min_cell_x; x <= max_cell_x; x++) {
            fputc('0' + grid::getCell(x, y), p_TraceFile);
        }
    }
    fputc('"', p_TraceFile);
    fputc('}', p_TraceFile);
}


// `reportSquad` writes the trace object of a squad, when a trace is written, and prints its result
// row. A squad without an order gets only its shape in the trace and no result row.
void reportSquad(FILE *p_TraceFile, int scenario_index, int squad_index) {
    sim::Squad_ &squad = sim::Squads[squad_index];
    if (p_TraceFile)
        writeTraceSquadShape(p_TraceFile, squad, squad_index);
    if (!scen::has_order[squad_index]) {
        if (p_TraceFile)
            fputc('}', p_TraceFile);
        return;
    }
    ResultRow row = makeResultRow(squad);
    printResultRow(scenario_index, squad_index, squad, row);
    if (p_TraceFile)
        writeTraceResult(p_TraceFile, squad, row);
}

}        // --------------------- END namespace ---------------------


// `metrics::measure` updates the unit and squad metrics after a tick. Only moving squads add to
// the spread.
void metrics::measure() {
    // The contact flags are cleared in a separate loop: `measureContacts` also sets the flag of
    // the unit with the higher index, and clearing each flag in the main loop would undo that.
    for (int i = 0; i < sim::UnitCount; i++) {
        sim::Units[i].isInContact = false;
    }
    for (int i = 0; i < sim::UnitCount; i++) {
        measureUnit(sim::Units[i]);
        measureContacts(i);
    }
    for (int i = 0; i < sim::SquadCount; i++) {
        if (sim::Squads[i].state == sim::SquadState::MOVING)
            measureSpread(sim::Squads[i]);
    }
}


// `metrics::writeTraceFrame` writes one trace frame: the time, then for each unit its position,
// angle, waypoint, and state bits. `is_first` tells whether it is the first frame of the run.
void metrics::writeTraceFrame(FILE *p_TraceFile, bool is_first) {
    // Four decimals: frames lie 21 ticks (0.1176 s) apart, and two decimals would print some gaps
    // as 0.11 s, which would make the replay speeds at those gaps about 7 % too high.
    fprintf(p_TraceFile, "%s[%.4f", is_first ? "" : ",", sim::NowSec);
    for (int i = 0; i < sim::UnitCount; i++) {
        const sim::Unit_ &unit = sim::Units[i];
        V2 position = unit.position;
        V2 waypoint = unit.waypoint;
        fprintf(p_TraceFile, ",%.1f,%.1f,%.2f", position.x, position.y, unit.angle);
        fprintf(p_TraceFile, ",%.1f,%.1f,%d", waypoint.x, waypoint.y, getTraceBits(unit));
        extendSeenArea(unit.position, sb);
    }
    fputc(']', p_TraceFile);
}


// `metrics::beginTraceRun` resets the seen box and starts the run trace: scenario, mode, map,
// cell size, each unit's squad, radius, and top speed, then the open list of frames.
void metrics::beginTraceRun(FILE *p_TraceFile, int scenario_index) {
    sb.min = V2{
        .x = unseenEdgeM,
        .y = unseenEdgeM,
    };
    sb.max = V2{
        .x = -unseenEdgeM,
        .y = -unseenEdgeM,
    };

    // Run header, then the unit list.
    const char *p_ScenarioName = scen::scenariosName[scenario_index];
    const char *p_Description = scen::scenariosDescription[scenario_index];
    const char *p_ModeName = sim::modeName[static_cast<int>(sim::ActiveAvoidMode)];
    fprintf(p_TraceFile, "{\"name\":\"%s\",\"mode\":\"%s\",", p_ScenarioName, p_ModeName);
    fprintf(p_TraceFile, "\"map\":\"%s\",", maps::getMapName());
    fprintf(p_TraceFile, "\"desc\":\"%s\",\"cell\":%g,", p_Description, gc::cellSideM);
    fprintf(p_TraceFile, "\"units\":[");
    for (int i = 0; i < sim::UnitCount; i++) {
        const sim::Unit_ &unit = sim::Units[i];
        const char *p_Separator = (i == 0) ? "" : ",";
        float radius = unit.type->radius;
        float top_speed = unit.topSpeed;
        fprintf(p_TraceFile, "%s{\"squad\":%d,\"r\":%g,", p_Separator, unit.squadIndex, radius);
        fprintf(p_TraceFile, "\"v\":%g}", top_speed);
    }
    fprintf(p_TraceFile, "],\"frames\":[");
}


// `metrics::printResultHeader` prints the column names of the result table, in the order of
// `printResultRow()`.
void metrics::printResultHeader() {
    printf("%-13s %-8s %s %-13s %2s ", "scen", "mode", "q", "type", "n");
    printf("%6s %5s %6s %6s %6s ", "arrive", "stops", "slow_s", "stuck", "onspot");
    printf("%5s %6s %6s ", "waits", "avturn", "orca");
    printf("%4s %4s %7s ", "bmpo", "bmpx", "terrain");
    printf("%9s %5s %6s %5s %5s ", "interrain", "sep", "sepmax", "park", "parkx");
    printf("%4s %4s %5s %5s %5s %5s\n", "lost", "xing", "swaps", "onset", "top", "start");
}


// `metrics::reportSquads` prints the result rows of the squads. With a trace, it also writes the
// squad list and the terrain grid after the frame list, and closes the run object.
void metrics::reportSquads(FILE *p_TraceFile, int scenario_index) {
    if (p_TraceFile)
        fprintf(p_TraceFile, "],\"squads\":[");
    for (int i = 0; i < sim::SquadCount; i++) {
        reportSquad(p_TraceFile, scenario_index, i);
    }
    if (p_TraceFile) {
        fputc(']', p_TraceFile);
        writeTraceGrid(p_TraceFile);
        fputc('}', p_TraceFile);
    }
}
