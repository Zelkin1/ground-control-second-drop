// This copy of the game path search rounds its arithmetic at the same steps as the game, because
// a rare rounding difference could change a path. Values that the game computes in 80-bit x87
// registers are `long double` here, and values that it stores in memory are rounded to `float`
// at the same places. Comparisons such as `!(a >= b)` give the same outcome as the x87 compare
// flags of the game, also for NaN values, and every list holds its items in the sequence of the
// matching game list.
//
// Only builds outside mod/ compile this file, so that its search tree can grow in a `vector`.

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <tuple>

#include "fast_math.h"
#include "sim.h"
#include "grid.h"
#include "path_search.h"

using namespace std;

namespace {

// The game math needs the 80-bit `long double` of x87, whose mantissa has 64 bits.
static_assert(numeric_limits<long double>::digits == 64);

constexpr int fixedPointScale = 65536;        // the game converts meters to 16.16 fixed point
// Cells added before a trace cuts a point to its cell (float at 0x61264c). TODO: confirm why.
constexpr float cellNudge = 0.001f;
// Weight of the distance to the target in `estimatedLength`, the game value (float at 0x6116c4).
constexpr float heuristicWeight = 1.5f;
constexpr int maxTraceSteps = 200;             // cells an outline trace visits before it gives up
constexpr int maxExpansions = 500;             // game cap on expansions before the search fails
constexpr float noRayDelta = 999999.0f;        // stands for an infinite step along an axis
constexpr double minRayLengthSquared = 1e-5;        // shorter rays have no direction
constexpr int lastCell = gc::gridCellsPerSide - 1;
constexpr int noSearchNode = -1;        // node index for an empty list or a missing link
// Cells per meter: the game's float (`gc::cellsPerMeterAddress`), widened for x87 math.
constexpr long double cellsPerMeter = static_cast<float>(1.0L / gc::cellSideM);


// `readCell` returns the value of a grid cell; a unit can cross cells up to its terrain class.
// Rows take `gc::gridRowBytes` bytes of `gc::cellsPerByte` cells, the lowest x in high bits.
int readCell(const uint8_t *grid, int x, int y) {
    int index = y * gc::gridRowBytes + floorDivide(x, gc::cellsPerByte);
    int indexInByte = floorModulo(x, gc::cellsPerByte);
    int shift = (gc::cellsPerByte - 1 - indexInByte) * gc::bitsPerCell;
    int value = (grid[index] >> shift) & gc::cellValueMask;
    return value;
}


// `getFixedCell` converts a coordinate to a cell coordinate through 16.16 fixed point, as the
// game does.
int getFixedCell(float meters) {
    long double fixed = cellsPerMeter * meters * fixedPointScale;
    int cell = floorDivide(static_cast<int>(fixed), fixedPointScale);
    return cell;
}


// `getPointCell` returns the value of the cell under `point`, or `gc::outsideCellValue` for a
// point outside the grid or on its edge.
int getPointCell(const uint8_t *grid, V2 point) {
    bool isAboveZero = point.x > 0 && point.y > 0;
    bool isBelowLimit = point.x < gc::mapSideM && point.y < gc::mapSideM;
    if (!isAboveZero || !isBelowLimit)
        return gc::outsideCellValue;

    int value = readCell(grid, getFixedCell(point.x), getFixedCell(point.y));
    return value;
}


// `insertOpen` inserts a node into the open list before the first node whose `estimatedLength`
// is equal or higher, so that among equal values the newest node expands first, as in the game.
void insertOpen(route::PathSearch_ &Search, int nodeIndex) {
    route::PathSearchNode_ &Node = Search.nodes[nodeIndex];
    int previousIndex = noSearchNode;
    int nextIndex = Search.openHeadIndex;
    while (nextIndex != noSearchNode &&
           !(Search.nodes[nextIndex].estimatedLength >= Node.estimatedLength)) {
        previousIndex = nextIndex;
        nextIndex = Search.nodes[nextIndex].nextIndex;
    }
    Node.previousIndex = previousIndex;
    Node.nextIndex = nextIndex;
    if (nextIndex != noSearchNode)
        Search.nodes[nextIndex].previousIndex = nodeIndex;
    if (previousIndex != noSearchNode)
        Search.nodes[previousIndex].nextIndex = nodeIndex;
    else
        Search.openHeadIndex = nodeIndex;
}


// `addNode` adds a node to the search tree and inserts it into the open list.
void addNode(route::PathSearch_ &Search,
             V2 position,
             float pathLength,
             float estimatedLength,
             int parentIndex) {

    int index = ssize(Search.nodes);
    Search.nodes.push_back(route::PathSearchNode_{
        .position = position,
        .nextIndex = noSearchNode,
        .parentIndex = parentIndex,
        .previousIndex = noSearchNode,
        .pathLength = pathLength,
        .estimatedLength = estimatedLength,
    });
    insertOpen(Search, index);
}


// `closeNode` removes a node from the open list but not from the tree, where its children link
// to it.
void closeNode(route::PathSearch_ &Search, int index) {
    route::PathSearchNode_ &Node = Search.nodes[index];
    if (Node.nextIndex != noSearchNode)
        Search.nodes[Node.nextIndex].previousIndex = Node.previousIndex;
    if (Node.previousIndex != noSearchNode)
        Search.nodes[Node.previousIndex].nextIndex = Node.nextIndex;
    else
        Search.openHeadIndex = Node.nextIndex;
}


// Ray that walks the grid cell by cell, through each cell border it crosses.
struct SearchRay_ {
    int cellX;        // cell that the ray is in
    int cellY;
    int stepX;        // +1 or -1: direction of the next cell along each axis
    int stepY;
    float nextX;             // coordinate of the next vertical cell border
    float nextY;             // coordinate of the next horizontal cell border
    float deltaX;            // ray length per meter along x, or `noRayDelta`
    float deltaY;            // ray length per meter along y, or `noRayDelta`
    float directionX;        // unit direction of the ray
    float directionY;
    float currentX;        // point where the ray entered the current cell
    float currentY;
};


// `setRayDirection` sets the unit direction of `Ray`, the ray length per meter along each axis,
// and `directionYRegister`, the y direction before rounding, whose sign the game tests.
void setRayDirection(SearchRay_ &Ray, V2 start, V2 end, long double &directionYRegister) {
    float dx = static_cast<float>(static_cast<long double>(end.x) - start.x);
    long double dyRegister =
        static_cast<long double>(end.y) - start.y;        // `dy` before rounding
    float dy = static_cast<float>(dyRegister);
    long double lengthSquared = dyRegister * dy + static_cast<long double>(dx) * dx;

    // As in the game, a very short ray has a zero direction and an infinite `deltaY`.
    if (!(lengthSquared > minRayLengthSquared)) {
        Ray.directionX = 0;
        Ray.directionY = 0;
        Ray.deltaX = noRayDelta;
        Ray.deltaY = INFINITY;
        directionYRegister = 0;
        return;
    }
    // Unlike the test above, the length comes from the rounded `dy`, as in the game.
    long double length =
        sqrtl(static_cast<long double>(dx) * dx + static_cast<long double>(dy) * dy);
    Ray.directionX = static_cast<float>(dx / length);
    directionYRegister = dy / length;
    Ray.directionY = static_cast<float>(directionYRegister);

    // `noRayDelta` replaces the division by 0 for an axis that the ray does not move along.
    Ray.deltaX = noRayDelta;
    Ray.deltaY = noRayDelta;
    if (Ray.directionX != 0)
        Ray.deltaX = static_cast<float>(1.0L / Ray.directionX);
    if (directionYRegister != 0)
        Ray.deltaY = static_cast<float>(1.0L / directionYRegister);
}


// `stepRay` moves `Ray` into the next cell, through the cell border that it reaches first.
//
//   Map view, north up, for a ray that moves toward +x and +y:
//
//                       nextX
//                        |
//    nextY  ---------*---+------   here the ray reaches the horizontal border at `nextY`
//                   /    |         first (`lengthToY` < `lengthToX`), and moves into
//                 /      |         the cell above
//     current   o        |
//                        |
//
void stepRay(SearchRay_ &Ray) {
    float dx = static_cast<float>(static_cast<long double>(Ray.nextX) - Ray.currentX);
    float dy = static_cast<float>(static_cast<long double>(Ray.nextY) - Ray.currentY);
    float lengthToX = static_cast<float>(static_cast<long double>(dx) * Ray.deltaX);
    float lengthToY = static_cast<float>(static_cast<long double>(dy) * Ray.deltaY);
    if (!(lengthToX >= 0))
        lengthToX = -lengthToX;
    if (!(lengthToY >= 0))
        lengthToY = -lengthToY;

    // As in the game, the ray crosses the horizontal border on a tie.
    if (!(lengthToX >= lengthToY)) {
        Ray.cellX += Ray.stepX;
        Ray.currentX = Ray.nextX;
        Ray.currentY = static_cast<float>(static_cast<long double>(lengthToX) * Ray.directionY +
                                          Ray.currentY);
        Ray.nextX =
            static_cast<float>(static_cast<long double>(Ray.stepX) * gc::cellSideM + Ray.nextX);
        return;
    }
    Ray.cellY += Ray.stepY;
    Ray.currentY = Ray.nextY;
    Ray.currentX =
        static_cast<float>(static_cast<long double>(lengthToY) * Ray.directionX + Ray.currentX);
    Ray.nextY =
        static_cast<float>(static_cast<long double>(Ray.stepY) * gc::cellSideM + Ray.nextY);
}


// `castSearchRay` returns the first cell from `start` (excluded) to `end` that `terrainClass`
// cannot cross, or `gc::noHitCellIndex`, and for a hit, where the ray entered the last free cell.
tuple<int, V2> castSearchRay(const uint8_t *grid, V2 start, V2 end, int terrainClass) {
    SearchRay_ Ray;
    long double directionYRegister;
    Ray.cellX = getFixedCell(start.x);
    Ray.cellY = getFixedCell(start.y);
    int endCellX = getFixedCell(end.x);
    int endCellY = getFixedCell(end.y);
    if (Ray.cellX == endCellX && Ray.cellY == endCellY)
        return {gc::noHitCellIndex, start};

    setRayDirection(Ray, start, end, directionYRegister);

    // The first borders are those of the start cell in the direction of the ray.
    bool isXPositive = Ray.directionX > 0;
    bool isYPositive = directionYRegister > 0;
    Ray.stepX = isXPositive ? 1 : -1;
    Ray.stepY = isYPositive ? 1 : -1;
    int borderX = isXPositive ? Ray.cellX + 1 : Ray.cellX;
    int borderY = isYPositive ? Ray.cellY + 1 : Ray.cellY;
    Ray.nextX = static_cast<float>(static_cast<long double>(borderX) * gc::cellSideM);
    Ray.nextY = static_cast<float>(static_cast<long double>(borderY) * gc::cellSideM);
    Ray.currentX = start.x;
    Ray.currentY = start.y;

    // Each new cell is tested before the end test, so that a blocked end cell stops the ray too.
    for (;;) {
        V2 hit = {
            .x = Ray.currentX,
            .y = Ray.currentY,
        };
        stepRay(Ray);
        if (readCell(grid, Ray.cellX, Ray.cellY) > terrainClass) {
            int cellIndex = sim::makeCellIndex(Ray.cellX, Ray.cellY);
            return {cellIndex, hit};
        }
        bool isXDone = Ray.stepX * (Ray.cellX - endCellX) >= 0;
        bool isYDone = Ray.stepY * (Ray.cellY - endCellY) >= 0;
        if (isXDone && isYDone)
            return {gc::noHitCellIndex, hit};
    }
}


// `makeCorner` returns the point near the grid corner (`borderX`, `borderY`), moved by
// `cornerGap` along x and y in the directions of `signX` and `signY` (+1 or -1).
//
//   Map view, north up, for `signX` = -1 and `signY` = +1:
//
//      *   <- returned point, `cornerGap` from the grid corner along each axis
//       \
//        +---------   <- grid corner (`borderX`, `borderY`)
//        |  blocked
//        |  cell
//
V2 makeCorner(const route::PathSearch_ &Search, int borderX, int borderY, int signX, int signY) {
    long double gap = Search.cornerGap;
    float x = static_cast<float>(static_cast<long double>(borderX) * gc::cellSideM + signX * gap);
    float y = static_cast<float>(static_cast<long double>(borderY) * gc::cellSideM + signY * gap);
    return V2{
        .x = x,
        .y = y,
    };
}


// Side of the obstacle that an outline trace follows, as seen from the point where it starts.
enum class TraceSide {
    LEFT,
    RIGHT,
};


// `readTraceCell` returns the value of the trace cell (`u`, `v`): the grid cell (`u`, `v`) on the
// left side, and the grid cell (`v`, `u`) on the right side (see `traceObstacle`).
int readTraceCell(const uint8_t *grid, TraceSide side, int u, int v) {
    bool isRight = side == TraceSide::RIGHT;
    int x = isRight ? v : u;
    int y = isRight ? u : v;
    int value = readCell(grid, x, y);
    return value;
}


// `makeTraceCorner` returns the point near the grid corner (`borderU`, `borderV`), offset toward
// `signU` and `signV`, in trace coordinates: grid (x, y) on the left side, (y, x) on the right.
V2 makeTraceCorner(const route::PathSearch_ &Search,
                   TraceSide side,
                   int borderU,
                   int borderV,
                   int signU,
                   int signV) {

    V2 corner;
    if (side == TraceSide::RIGHT)
        corner = makeCorner(Search, borderV, borderU, signV, signU);
    else
        corner = makeCorner(Search, borderU, borderV, signU, signV);
    return corner;
}


// `traceObstacle` follows the outline around the blocked cell `cellIndex` on `side`, seen from
// `from`. It returns the corner where the outline turns away, or (0, 0) on failure.
V2 traceObstacle(const route::PathSearch_ &Search,
                 const uint8_t *grid,
                 V2 from,
                 int cellIndex,
                 TraceSide side) {

    // The game's TraceRight (0x4e9620) mirrors TraceLeft (0x4e91f0) across the x = y diagonal.
    int x = sim::getCellX(cellIndex);
    int y = sim::getCellY(cellIndex);
    int fromX = static_cast<int>(cellsPerMeter * from.x + cellNudge);
    int fromY = static_cast<int>(cellsPerMeter * from.y + cellNudge);

    // Trace coordinates (`u`, `v`) are grid (x, y) on the left side, and (y, x) on the right.
    bool isRight = side == TraceSide::RIGHT;
    int u = isRight ? y : x;
    int v = isRight ? x : y;
    int fromU = isRight ? fromY : fromX;
    int fromV = isRight ? fromX : fromY;
    int terrainClass = Search.terrainClass;
    for (int i = 1;; i++) {
        // At the grid edge, the trace would read cells outside the grid.
        bool isAtEdge = u == 0 || v == 0 || u == lastCell || v == lastCell;
        if (isAtEdge || i > maxTraceSteps)
            return {};

        // Positions of the trace cell around the cell F of `from`, on the left side, north up:
        //
        //     u < fromU, v > fromV  |  v > fromV  |  u > fromU, v > fromV
        //     ----------------------+-------------+----------------------
        //           u < fromU       |      F      |       u > fromU
        //     ----------------------+-------------+----------------------
        //     u < fromU, v < fromV  |  v < fromV  |  u > fromU, v < fromV
        //
        // The first step goes clockwise around F, as drawn: up on its left, right above it.
        int stepU = 0;
        int stepV = 0;
        if (u <= fromU && v < fromV) {
            stepU = -1;
        } else if (u < fromU) {
            stepV = 1;
        } else if (v > fromV) {
            stepU = 1;
        } else if (u > fromU) {
            stepV = -1;
        } else if (readTraceCell(grid, side, u, v) <= terrainClass) {
            return from;
        } else {
            V2 fromCellCorner = makeTraceCorner(Search, side, u, v, -1, -1);
            return fromCellCorner;
        }

        // Only a cell diagonal to F has a second step to try: the first one turned clockwise.
        int turnU = stepV;
        int turnV = -stepU;
        bool isDiagonal = u != fromU && v != fromV;
        if (readTraceCell(grid, side, u + stepU, v + stepV) > terrainClass) {
            u += stepU;
            v += stepV;
        } else if (isDiagonal && readTraceCell(grid, side, u + turnU, v + turnV) > terrainClass) {
            u += turnU;
            v += turnV;
        } else {
            int signU = stepU + turnU;
            int signV = stepV + turnV;
            int borderU = signU > 0 ? u + 1 : u;
            int borderV = signV > 0 ? v + 1 : v;
            V2 corner = makeTraceCorner(Search, side, borderU, borderV, signU, signV);
            return corner;
        }
    }
}


// `getDistanceSquared` returns the squared distance between two points, with the differences
// rounded to `float` and the sum kept in x87 precision, as in the game.
long double getDistanceSquared(V2 first, V2 second) {
    float dx = static_cast<float>(static_cast<long double>(first.x) - second.x);
    float dy = static_cast<float>(static_cast<long double>(first.y) - second.y);
    long double distanceSquared =
        static_cast<long double>(dx) * dx + static_cast<long double>(dy) * dy;
    return distanceSquared;
}


// `addChildNode` adds `point` as an open child of the node `parentIndex`, which stands at `from`.
void addChildNode(route::PathSearch_ &Search, int parentIndex, V2 from, V2 point) {
    float wayLength = static_cast<float>(sqrtl(getDistanceSquared(from, point)));
    long double targetDist = sqrtl(getDistanceSquared(point, Search.target));
    float parentPathLength = Search.nodes[parentIndex].pathLength;

    // As usual in weighted A*, a weight above 1 favors nodes near the target over shorter paths.
    long double estimatedLength = targetDist * heuristicWeight + parentPathLength + wayLength;
    long double pathLength = static_cast<long double>(wayLength) + parentPathLength;
    addNode(Search, point, static_cast<float>(pathLength), static_cast<float>(estimatedLength),
            parentIndex);
}


// `findFreeCorner` traces around the blocked cell `index` on `side` until a corner lies on a free
// cell, and returns that corner, or nothing when none is found.
[[nodiscard]] optional<V2> findFreeCorner(route::PathSearch_ &Search,
                                          const uint8_t *grid,
                                          TraceSide side,
                                          V2 from,
                                          int index) {

    V2 corner = traceObstacle(Search, grid, from, index, side);
    for (;;) {
        // A corner seen before during this expansion means that the traces go in a circle.
        if (ranges::contains(Search.tracedPoints, corner))
            return nullopt;
        Search.tracedPoints.push_back(corner);

        // A corner outside the grid has no cell from which a new trace could start.
        int cellValue = getPointCell(grid, corner);
        if (cellValue == gc::outsideCellValue)
            return nullopt;
        if (cellValue <= Search.terrainClass)
            return corner;

        // A corner on a blocked cell starts a new trace from that cell.
        int x = static_cast<int>(cellsPerMeter * corner.x + cellNudge);
        int y = static_cast<int>(cellsPerMeter * corner.y + cellNudge);
        int nextCellIndex = sim::makeCellIndex(x, y);
        corner = traceObstacle(Search, grid, from, nextCellIndex, side);
    }
}


// `expandNode` adds the open children of node `nodeIndex`, which stands at `from`, on the way to
// `to`.
void expandNode(route::PathSearch_ &Search, const uint8_t *grid, int nodeIndex, V2 from, V2 to) {
    // As in the game, a search target on the grid edge at 0 is not expanded.
    if (to.x == 0 || to.y == 0)
        return;
    if (ranges::contains(Search.expandedPoints, to))
        return;

    auto [cellIndex, hit] = castSearchRay(grid, from, to, Search.terrainClass);
    if (cellIndex == gc::noHitCellIndex) {
        addChildNode(Search, nodeIndex, from, to);
        Search.expandedPoints.push_back(to);
        return;
    }

    // A ray blocked within the tolerance of the target ends there.
    if (!(getDistanceSquared(hit, Search.target) > Search.toleranceSquared)) {
        addChildNode(Search, nodeIndex, from, hit);
        return;
    }

    // The left free corner of the obstacle is expanded before the right one, as in the game.
    optional<V2> leftCorner = findFreeCorner(Search, grid, TraceSide::LEFT, from, cellIndex);
    if (leftCorner)
        expandNode(Search, grid, nodeIndex, from, *leftCorner);
    optional<V2> rightCorner = findFreeCorner(Search, grid, TraceSide::RIGHT, from, cellIndex);
    if (rightCorner)
        expandNode(Search, grid, nodeIndex, from, *rightCorner);
}

}        // --------------------- END namespace ---------------------


// `route::startSearch` empties the tree and open list but keeps their memory, then adds the
// root node: the start for a forward search, and the destination for a backward one.
void route::startSearch(PathSearch_ &Search,
                        bool isForward,
                        V2 from,
                        V2 to,
                        int terrainClass,
                        float gap,
                        float tolerance) {

    Search.nodes.clear();
    Search.expandedPoints.clear();
    Search.openHeadIndex = noSearchNode;
    Search.expansionCount = 0;

    V2 root = isForward ? from : to;
    Search.target = isForward ? to : from;
    Search.terrainClass = terrainClass;
    Search.cornerGap = gap;
    Search.toleranceSquared = static_cast<float>(static_cast<long double>(tolerance) * tolerance);
    Search.isBackward = !isForward;
    addNode(Search, root, 0, 0, noSearchNode);
}


// `route::updateSearch` expands the best open node (lowest `estimatedLength`) toward the target,
// one per budget unit, until the best open node is done, the search fails, or the budget runs out.
gc::SearchStatus route::updateSearch(PathSearch_ &Search, int expansionBudget) {
    const uint8_t *grid = grid::getActive();

    // Aircraft fly straight: the target becomes a child of the best open node.
    int headIndex = Search.openHeadIndex;
    if (Search.terrainClass == gc::aircraftTerrainClass) {
        addNode(Search, Search.target, 0, 0, headIndex);
        return gc::SearchStatus::FOUND;
    }

    // Each expansion closes the best open node and starts a new list of traced corners.
    int budget = expansionBudget;
    for (;;) {
        closeNode(Search, headIndex);
        Search.tracedPoints.clear();
        V2 from = Search.nodes[headIndex].position;
        expandNode(Search, grid, headIndex, from, Search.target);
        headIndex = Search.openHeadIndex;
        budget--;
        Search.expansionCount++;
        if (budget <= 0 || headIndex == noSearchNode)
            break;
        long double headDist2 =
            getDistanceSquared(Search.nodes[headIndex].position, Search.target);
        if (!(headDist2 > Search.toleranceSquared))
            break;
        if (Search.expansionCount >= maxExpansions)
            break;
    }

    // As in the game, reaching the target with the final expansion of the budget reports RUNNING.
    if (headIndex == noSearchNode || Search.expansionCount >= maxExpansions)
        return gc::SearchStatus::FAILED;
    if (budget > 0)
        return gc::SearchStatus::FOUND;
    return gc::SearchStatus::RUNNING;
}


// `route::getSearchPoints` follows the parent links from the best open node, which ends the path,
// to the root. A backward tree already runs from the start; a forward tree is written in reverse.
int route::getSearchPoints(const PathSearch_ &Search, span<float> points) {
    int headIndex = Search.openHeadIndex;
    if (headIndex == noSearchNode)
        return 0;
    int maxPoints = ssize(points) / 2;
    int count = 0;

    // The best open node lies at or near the start and is left out.
    if (Search.isBackward) {
        int nodeIndex = Search.nodes[headIndex].parentIndex;
        for (; nodeIndex != noSearchNode && count < maxPoints;
             nodeIndex = Search.nodes[nodeIndex].parentIndex) {
            int xIndex = 2 * count;
            points[xIndex] = Search.nodes[nodeIndex].position.x;
            points[xIndex + 1] = Search.nodes[nodeIndex].position.y;
            count++;
        }
        return count;
    }
    // The root lies at the start and is left out of the count.
    int nodeCount = 0;
    for (int i = headIndex; Search.nodes[i].parentIndex != noSearchNode;
         i = Search.nodes[i].parentIndex) {
        nodeCount++;
    }
    count = min(nodeCount, maxPoints);

    // The links run toward the start, so that the points are visited from the final one back.
    int nodeIndex = headIndex;
    for (int i = nodeCount - 1; i >= 0; i--) {
        int xIndex = 2 * i;
        if (i < count) {
            points[xIndex] = Search.nodes[nodeIndex].position.x;
            points[xIndex + 1] = Search.nodes[nodeIndex].position.y;
        }
        nodeIndex = Search.nodes[nodeIndex].parentIndex;
    }
    return count;
}
