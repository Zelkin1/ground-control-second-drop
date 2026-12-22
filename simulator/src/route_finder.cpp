// route_finder.cpp lists random test routes on a map: it draws route ends in open terrain,
// searches a path between them with the game search, and prints how long, winding, and narrow each
// path is. The list helps pick route ends for test scenarios.

#include <cstdio>
#include <memory>
#include <span>
#include <vector>

#include "sim.h"
#include "mover_steps.h"
#include "grid.h"
#include "gc_path_search.h"
#include "simulator.h"
#include "fast_math.h"
#include "gc_movement.h"
#include "hashing.h"
#include "rng.h"

using namespace std;

namespace {

constexpr uint32_t findRandomSeed = 12345u;        // fixed seed: each call lists the same routes
constexpr float minSpotClearanceM = 25.0f;         // clearance needed at both route ends
constexpr int maxStartAttempts = 1000;             // start draws before the last one is kept
constexpr int maxSpotAttempts = 2000;              // failed start and end draws together
constexpr float minRouteM = 250.0f;                // shortest straight distance between route ends
// Random part: route ends lie 250 to 700 m apart.
constexpr float routeRangeM = 450.0f;
constexpr int findSearchBudget = 500;        // node expansions; slower searches count as failed
constexpr float turnDegrees = 30.0f;         // smallest direction change that counts as a turn
constexpr int halfTurnDegrees = 180;
constexpr float measureStepM = 2.0f;          // distance between width samples along the path
constexpr float endExclusionM = 30.0f;        // no width samples this close to a route end
// Radius of the disk searched by `getHalfWidth`.
constexpr int halfWidthSearchCells = 4;
// Shorter path segments have no usable direction.
constexpr float minSegmentM = 1e-3f;
constexpr float noPassageM = 1e9f;        // narrowest half width before the first sample
// Chamfer distance costs: a straight step costs 3 and a diagonal step 4. The ratio 3 : 4
// approximates 1 : sqrt(2). Distances are thus counted in thirds of a cell.
constexpr int straightStepCost = 3;
constexpr int diagonalStepCost = 4;
constexpr int farCost = 1 << 28;        // distance of a cell not reached yet; far from overflow
constexpr int neighborCount = 4;        // neighbors that each sweep has already visited

// Cell visit order of `relaxDistances`: `FORWARD_SWEEP` starts at cell (0, 0) and goes row by
// row, and `BACKWARD_SWEEP` starts at the last cell and goes the other way.
enum { FORWARD_SWEEP = 0, BACKWARD_SWEEP = 1 };

// Offset from a cell to one neighbor, and the chamfer cost of that step.
struct NeighborStep {
    int offset_x;
    int offset_y;
    int cost;
};

// Shape of a found path, computed by `measureRoute`.
struct RouteShape {
    float length_m;                      // path length from the start to the last path point
    int turn_count;                      // direction changes larger than `turnDegrees`
    float narrowest_half_width_m;        // smallest passage half width along the path
};


// `relaxDistances` runs one sweep of a two-pass chamfer distance transform: each cell `C` takes
// the smallest distance through its 4 visited neighbors `x` (row index growing downward).
//
//   forward sweep:   x x x      backward sweep:  . . .
//                    x C .                       . C x
//                    . . .                       x x x
//
void relaxDistances(int *p_DistanceThirds, int sweep) {
    // A step of `visited_step` points back along the sweep, toward the visited cells.
    bool is_backward = sweep == BACKWARD_SWEEP;
    int visited_step = is_backward ? 1 : -1;
    const NeighborStep neighbors[neighborCount] = {
        {
            .offset_x = visited_step,
            .offset_y = 0,
            .cost = straightStepCost,
        },
        {
            .offset_x = 0,
            .offset_y = visited_step,
            .cost = straightStepCost,
        },
        {
            .offset_x = visited_step,
            .offset_y = visited_step,
            .cost = diagonalStepCost,
        },
        {
            .offset_x = -visited_step,
            .offset_y = visited_step,
            .cost = diagonalStepCost,
        },
    };

    // The backward sweep visits the cells in reverse index order.
    int count = gc::gridCellsPerSide * gc::gridCellsPerSide;
    for (int i = 0; i < count; i++) {
        int cell_index = i;
        if (is_backward)
            cell_index = count - 1 - i;
        int cell_x = cell_index % gc::gridCellsPerSide;
        int cell_y = cell_index / gc::gridCellsPerSide;
        for (int j = 0; j < neighborCount; j++) {
            const NeighborStep &step = neighbors[j];
            int neighbor_x = cell_x + step.offset_x;
            int neighbor_y = cell_y + step.offset_y;
            if (grid::isOutside(neighbor_x, neighbor_y))
                continue;
            int neighbor_cell_index = neighbor_y * gc::gridCellsPerSide + neighbor_x;
            int distance_via_neighbor = p_DistanceThirds[neighbor_cell_index] + step.cost;
            if (distance_via_neighbor < p_DistanceThirds[cell_index])
                p_DistanceThirds[cell_index] = distance_via_neighbor;
        }
    }
}


// `computeClearance` returns the distance in meters from each cell to the nearest cell that blocks
// units of `terrain_class`, row by row, at index `y * gc::gridCellsPerSide + x`.
vector<float> computeClearance(int terrain_class) {
    // The map edge does not count as blocking.
    int count = gc::gridCellsPerSide * gc::gridCellsPerSide;
    auto distance_thirds = make_unique_for_overwrite<int[]>(count);
    vector<float> clearances(static_cast<size_t>(count));

    // A cell blocks a unit when its terrain value exceeds the unit's terrain class.
    for (int i = 0; i < count; i++) {
        int x = i % gc::gridCellsPerSide;
        int y = i / gc::gridCellsPerSide;
        bool is_blocking = grid::getCell(x, y) > terrain_class;
        distance_thirds[i] = is_blocking ? 0 : farCost;
    }
    // Two sweeps in opposite directions reach every cell from all sides. Then the distances are
    // converted from thirds of a cell to meters.
    relaxDistances(distance_thirds.get(), FORWARD_SWEEP);
    relaxDistances(distance_thirds.get(), BACKWARD_SWEEP);
    for (int i = 0; i < count; i++) {
        float cells = distance_thirds[i] / static_cast<float>(straightStepCost);
        clearances[i] = cells * gc::cellSideM;
    }
    return clearances;
}


// `getClearance` returns the clearance in `clearances` of the cell that holds `point`, or 0
// outside the grid.
float getClearance(V2 point, span<const float> clearances) {
    int x = sim::getCellCoordinate(point.x);
    int y = sim::getCellCoordinate(point.y);
    if (grid::isOutside(x, y))
        return 0;
    int index = y * gc::gridCellsPerSide + x;
    return clearances[index];
}


// `getHalfWidth` estimates the passage half width at `point` as the largest of `clearances` within
// `halfWidthSearchCells` cells: the clearance on the center line, when the disk reaches it.
//
//   Cross section of a passage, with o = `point` and : = the passage center line:
//
//   wall |  o      :         | wall
//        |<------->|
//        half width = clearance on the center line
//
float getHalfWidth(V2 point, span<const float> clearances) {
    float half_width = 0;
    int r = halfWidthSearchCells;        // search radius in cells
    int r2 = squared(r);
    for (int y = -r; y <= r; y++) {
        for (int x = -r; x <= r; x++) {
            if (squared(x) + squared(y) > r2)
                continue;
            V2 offset = V2{
                .x = x * gc::cellSideM,
                .y = y * gc::cellSideM,
            };
            float clearance = getClearance(vecAdd(point, offset), clearances);
            if (clearance > half_width)
                half_width = clearance;
        }
    }
    return half_width;
}


// `drawRouteEnds` draws a start and an end 250 to 700 m away, both with enough `clearances`, and
// returns false when the draws for both ends reach `maxSpotAttempts` first.
bool drawRouteEnds(uint32_t &random_state, V2 &start, V2 &end, span<const float> clearances) {
    int failed_count = 0;

    // After `maxStartAttempts` failed draws, the last start is kept even without enough
    // clearance. TODO: confirm that such a start is acceptable.
    for (;;) {
        start = finder::drawMapPoint(random_state);
        if (getClearance(start, clearances) >= minSpotClearanceM)
            break;
        failed_count++;
        if (failed_count >= maxStartAttempts)
            break;
    }
    // The end lies in a random direction from the start, in open terrain and inside the map
    // bounds of the game movement.
    for (;;) {
        float angle = rng::drawFraction(random_state) * 2 * pi;
        float range_fraction = rng::drawFraction(random_state);
        float d = minRouteM + range_fraction * routeRangeM;        // start to end
        V2 offset = V2{
            .x = cos(angle) * d,
            .y = sin(angle) * d,
        };
        end = vecAdd(start, offset);
        bool is_inside = sim::isInsideMap(end, gc::mapEdgeMarginM);
        if (is_inside && getClearance(end, clearances) >= minSpotClearanceM)
            break;
        failed_count++;
        if (failed_count >= maxSpotAttempts)
            break;
    }
    return failed_count < maxSpotAttempts;
}


// `measureRoute` measures the path that `sim::PathPoints` holds, with `point_count` points after
// `start`: its length, its turns, and the narrowest passage along it, from the cell `clearances`.
RouteShape measureRoute(V2 start, V2 end, int point_count, span<const float> clearances) {
    // Two segment directions with a smaller dot product than `turn_cosine` form a turn.
    float turn_cosine = cos(turnDegrees * pi / halfTurnDegrees);
    RouteShape shape = {
        .length_m = 0,
        .turn_count = 0,
        .narrowest_half_width_m = noPassageM,
    };
    V2 previous_point = start;
    V2 previous_direction = V2{
        .x = 0,
        .y = 0,
    };
    for (int i = 0; i < point_count; i++) {
        V2 point = sim::getPairPoint(sim::PathPoints, i);
        V2 segment = vecSub(point, previous_point);
        float length = vecLen(segment);
        if (length < minSegmentM)
            continue;
        V2 direction = vecMult(segment, 1 / length);
        bool has_previous_segment = vecLenSquared(previous_direction) > 0;
        if (has_previous_segment && vecDot(direction, previous_direction) < turn_cosine)
            shape.turn_count++;

        // A float accumulator could add or drop a sample through rounding; an integer count
        // cannot. Points near the route ends are not sampled. TODO: confirm why.
        int count = static_cast<int>(ceil(length / measureStepM));
        for (int j = 0; j < count; j++) {
            float along = j * measureStepM;
            V2 measured = vecAdd(previous_point, vecMult(direction, along));
            float d_start =
                vecLen(vecSub(measured, start));                // distance from the route start
            float d_end = vecLen(vecSub(measured, end));        // distance from the route end
            bool is_away_from_start = d_start > endExclusionM;
            bool is_away_from_end = d_end > endExclusionM;
            if (!is_away_from_start || !is_away_from_end)
                continue;
            float half_width = getHalfWidth(measured, clearances);
            if (half_width < shape.narrowest_half_width_m)
                shape.narrowest_half_width_m = half_width;
        }
        shape.length_m += length;
        previous_point = point;
        previous_direction = direction;
    }
    return shape;
}

}        // --------------------- END namespace ---------------------


// `finder::drawMapPoint` draws each coordinate as a fraction of the map side length.
V2 finder::drawMapPoint(uint32_t &random_state) {
    float x = rng::drawFraction(random_state) * gc::mapSideM;
    float y = rng::drawFraction(random_state) * gc::mapSideM;
    return V2{
        .x = x,
        .y = y,
    };
}


// `finder::searchTestRoute` searches a path for `type` from `start` to `end` with the game search,
// stores it in `sim::PathPoints`, and returns its point count, or 0 without a path.
int finder::searchTestRoute(V2 start, V2 end, const sim::UnitType_ &type) {
    // The corner gap of 2 unit radii is the one that `mover::getCornerGap()` gives a unit.
    float gap = 2 * type.radius;
    float tolerance = 0;        // the search must reach `end` itself
    optional<int> found_count = mover::searchForwardThenBackward(
        start, end, type.terrainClass, gap, tolerance, findSearchBudget, sim::PathPoints);
    int count = found_count.value_or(0);
    return count;
}


// `finder::listTestRoutes` tries `try_count` random medium tank routes on the map `p_Name`. It
// prints each path's ends, straight distance, path-to-straight ratio, turns, and narrowest half
// width.
void finder::listTestRoutes(const char *p_Name, int try_count) {
    sim::loadMap(p_Name);
    vector<float> clearances = computeClearance(mediumTank.terrainClass);
    uint32_t random_state = rng::start(hashing::mixBits(findRandomSeed));
    printf("map %s: sx sy dx dy straight ratio turns narrowest(m)\n", p_Name);

    // Tries without route ends or without a path print nothing.
    for (int i = 0; i < try_count; i++) {
        V2 start;
        V2 end;
        if (!drawRouteEnds(random_state, start, end, clearances))
            continue;
        int point_count = finder::searchTestRoute(start, end, mediumTank);
        if (point_count < 1)
            continue;

        RouteShape shape = measureRoute(start, end, point_count, clearances);
        float straight = vecLen(vecSub(end, start));
        float ratio = shape.length_m / straight;
        printf("%s %.0f %.0f %.0f %.0f ", p_Name, start.x, start.y, end.x, end.y);
        printf("%.0f %.2f ", straight, ratio);
        printf("%d %.1f\n", shape.turn_count, shape.narrowest_half_width_m);
    }
}
