// Distance fields of the neural pathing: for each squad, a field holds the travel cost from each
// cell near its route to the destination cell. The fields cover only a band around the route
// that the base game search found, so that they are much faster to compute than fields over the
// whole grid.
//
// Costs are counted in thirds of a cell side. A straight step costs 3 and a diagonal step 4; the
// ratio 4 / 3 approximates sqrt(2) with small whole numbers. Entering a cell near blocking
// terrain adds up to `wallCostThirds`, so that ways along walls cost more.
//
//   Step costs from the cell C to its 8 neighbors:
//
//     4 3 4
//     3 C 3
//     4 3 4

#include <algorithm>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <tuple>

#include "distance_field.h"
#include "maps.h"
#include "grid.h"
#include "fast_math.h"
#include "segment.h"

using namespace std;

// `DistanceField_` holds the costs of one squad field over a box of grid cells around its band.
struct neural::DistanceField_ {
    bool isValid;        // computed for the current route and map
    int originX;         // grid cell of the box corner with the lowest x and y
    int originY;
    int width;        // box size in cells
    int height;
    uint16_t *costThirds;        // cost of each box cell, row by row
};

namespace {

constexpr int blockedCost = 255;         // added cost of cells the class cannot enter
constexpr int wallCostThirds = 6;        // added cost at zero clearance; TODO: confirm
constexpr int straightStepThirds = 3;
constexpr int diagonalStepThirds = 4;
constexpr float routeBandM = 60.0f;                    // half width of the band around the route
constexpr float vehicleClearanceTargetM = 6.0f;        // clearance with no added cost
constexpr float infantryClearanceTargetM = 2.0f;
constexpr int cellCount = gc::gridCellsPerSide * gc::gridCellsPerSide;
// One bucket per pending cost, reused in a circle; pending costs differ by at most one step.
constexpr int bucketCount = diagonalStepThirds + wallCostThirds + 1;
constexpr int minBucketCapacity = 4096;        // cells in a bucket at its first growth
constexpr int neighborCount = 8;
constexpr int costClassCount = 4;        // terrain classes 0 to 3, one per cell value
// Costs of band cells that the field has not reached, and of cells outside the band.
constexpr int unreachedThirds = 0xffff;
constexpr int outsideBandThirds = 0xfffe;
constexpr int entryReachCells = 8;        // search radius for a band cell near a point
constexpr int noSideStep = -1;
constexpr int noStep = -1;

// `Bucket_` holds the cells that wait in Dial's algorithm with one cost; reused by later fields.
struct Bucket_ {
    int count;
    int capacity;
    int *cellIndices;        // box indexes of the cells, grown as needed
};

// `FieldStep_` describes the step from a cell to one of its 8 neighbor cells.
struct FieldStep_ {
    int offsetX;
    int offsetY;
    int costThirds;
    int sideAIndex;        // `fieldSteps` indexes of the two straight steps that a diagonal step
    int sideBIndex;        // passes between, or `noSideStep`
};

// Straight steps first, so that `relaxNeighbors` tests side cells before diagonal steps.
constexpr FieldStep_ fieldSteps[neighborCount] = {
    {
        .offsetX = 1,
        .offsetY = 0,
        .costThirds = straightStepThirds,
        .sideAIndex = noSideStep,
        .sideBIndex = noSideStep,
    },
    {
        .offsetX = -1,
        .offsetY = 0,
        .costThirds = straightStepThirds,
        .sideAIndex = noSideStep,
        .sideBIndex = noSideStep,
    },
    {
        .offsetX = 0,
        .offsetY = 1,
        .costThirds = straightStepThirds,
        .sideAIndex = noSideStep,
        .sideBIndex = noSideStep,
    },
    {
        .offsetX = 0,
        .offsetY = -1,
        .costThirds = straightStepThirds,
        .sideAIndex = noSideStep,
        .sideBIndex = noSideStep,
    },
    {
        .offsetX = 1,
        .offsetY = 1,
        .costThirds = diagonalStepThirds,
        .sideAIndex = 0,        // +x step
        .sideBIndex = 2,        // +y step
    },
    {
        .offsetX = 1,
        .offsetY = -1,
        .costThirds = diagonalStepThirds,
        .sideAIndex = 0,        // +x step
        .sideBIndex = 3,        // -y step
    },
    {
        .offsetX = -1,
        .offsetY = 1,
        .costThirds = diagonalStepThirds,
        .sideAIndex = 1,        // -x step
        .sideBIndex = 2,        // +y step
    },
    {
        .offsetX = -1,
        .offsetY = -1,
        .costThirds = diagonalStepThirds,
        .sideAIndex = 1,        // -x step
        .sideBIndex = 3,        // -y step
    },
};

// `ClassCosts_` holds the added costs of one terrain class over the whole grid.
struct ClassCosts_ {
    bool isCurrent = false;          // filled for the current map
    uint8_t *costs = nullptr;        // added cost of entering each grid cell, row by row
};

// One field per squad index, and one array of added costs per terrain class.
constinit neural::DistanceField_ Fields[sim::maxSquads] = {};
constinit ClassCosts_ ClassCosts[costClassCount];
// One set per thread, so that threads that compute fields at the same time do not share it.
constinit thread_local Bucket_ Buckets[bucketCount] = {};

// `fillAddedCosts` fills `costs` with the added cost of entering each cell for `terrainClass`:
// linear from 0 at the clearance target to `wallCostThirds` at zero; `blockedCost` if blocked.
void fillAddedCosts(uint8_t *costs, int terrainClass) {
    // The clearance target of infantry is lower. TODO: confirm the reason.
    bool isInfantry = terrainClass == sim::infantryTerrainClass;
    float target = isInfantry ? infantryClearanceTargetM : vehicleClearanceTargetM;
    for (int y = 0; y < gc::gridCellsPerSide; y++) {
        for (int x = 0; x < gc::gridCellsPerSide; x++) {
            int index = y * gc::gridCellsPerSide + x;

            // Cell values above the terrain class are terrain that the class cannot enter.
            if (grid::getCell(x, y) > terrainClass) {
                costs[index] = blockedCost;
                continue;
            }
            float clearance = maps::getClearanceM(x, y, terrainClass);
            float shortfall = fmax(0.0f, 1.0f - clearance / target);
            costs[index] = static_cast<uint8_t>(lround(wallCostThirds * shortfall));
        }
    }
}


// `pushCell` adds the box index `index` to `Bucket`, and doubles the bucket capacity when
// it is full. It returns false when memory runs out.
[[nodiscard]] bool pushCell(Bucket_ &Bucket, int index) {
    if (Bucket.count == Bucket.capacity) {
        int capacity = (Bucket.capacity != 0) ? 2 * Bucket.capacity : minBucketCapacity;
        int *grown = new (nothrow) int[capacity];
        if (!grown)
            return false;
        copy_n(Bucket.cellIndices, Bucket.count, grown);
        delete[] Bucket.cellIndices;
        Bucket.cellIndices = grown;
        Bucket.capacity = capacity;
    }
    Bucket.cellIndices[Bucket.count] = index;
    Bucket.count++;
    return true;
}


// `isInBox` tells whether the box coordinates (`x`, `y`), counted from the box
// origin, lie inside the box of `Field`.
bool isInBox(const neural::DistanceField_ &Field, int x, int y) {
    bool isPastOrigin = x >= 0 && y >= 0;
    bool isInside = isPastOrigin && x < Field.width && y < Field.height;
    return isInside;
}


// `getBoxThirds` returns the field cost of the grid cell (`cellX`, `cellY`). Cells outside
// the box count as outside the band.
int getBoxThirds(const neural::DistanceField_ &Field, int cellX, int cellY) {
    int x = cellX - Field.originX;
    int y = cellY - Field.originY;
    if (!isInBox(Field, x, y))
        return outsideBandThirds;
    int index = y * Field.width + x;
    int costThirds = Field.costThirds[index];
    return costThirds;
}


// `relaxNeighbors` lowers the cost of each neighbor that a step from box cell `cellIndex` reaches
// more cheaply, and queues the neighbor by its new cost; false when memory runs out.
[[nodiscard]] bool relaxNeighbors(neural::DistanceField_ &Field,
                                  const uint8_t *costs,
                                  int cellIndex,
                                  int costThirds,
                                  span<Bucket_, bucketCount> Queue) {

    int boxX = cellIndex % Field.width;
    int boxY = cellIndex / Field.width;
    bool isStepFree[neighborCount];
    for (int i = 0; i < neighborCount; i++) {
        const FieldStep_ &Step = fieldSteps[i];
        isStepFree[i] = false;
        int x = boxX + Step.offsetX;
        int y = boxY + Step.offsetY;
        if (!isInBox(Field, x, y))
            continue;

        // A diagonal step needs both side cells free. Otherwise, it would cut the corner of
        // blocking terrain or of the band edge.
        //
        //     a D      step from C to the diagonal neighbor D, between its side cells a and b
        //     C b
        //
        bool isDiagonal = Step.sideAIndex != noSideStep;
        if (isDiagonal && !(isStepFree[Step.sideAIndex] && isStepFree[Step.sideBIndex]))
            continue;
        int neighborIndex = y * Field.width + x;
        int gridIndex = (Field.originY + y) * gc::gridCellsPerSide + Field.originX + x;
        bool isOutsideBand = Field.costThirds[neighborIndex] == outsideBandThirds;
        if (isOutsideBand || costs[gridIndex] == blockedCost)
            continue;
        isStepFree[i] = true;

        // The step cost includes the added cost of the cell it enters.
        int reachedThirds = costThirds + Step.costThirds + costs[gridIndex];
        if (reachedThirds >= Field.costThirds[neighborIndex])
            continue;
        Field.costThirds[neighborIndex] = static_cast<uint16_t>(reachedThirds);
        int bucketIndex = reachedThirds % bucketCount;
        if (!pushCell(Queue[bucketIndex], neighborIndex))
            return false;
    }
    return true;
}


// `spreadField` computes the cheapest cost from box cell `startIndex` to each band cell with
// Dial's algorithm (Dijkstra with one `Queue` bucket per cost); false when memory runs out.
[[nodiscard]] bool spreadField(neural::DistanceField_ &Field,
                               const uint8_t *costs,
                               int startIndex,
                               span<Bucket_, bucketCount> Queue) {

    for (Bucket_ &Bucket : Queue) {
        Bucket.count = 0;
    }
    Field.costThirds[startIndex] = 0;
    if (!pushCell(Queue[0], startIndex))
        return false;

    auto isQueued = [](const Bucket_ &Bucket) { return Bucket.count > 0; };
    for (int costThirds = 0; ranges::any_of(Queue, isQueued); costThirds++) {
        int bucketIndex = costThirds % bucketCount;
        Bucket_ &Bucket = Queue[bucketIndex];
        while (Bucket.count > 0) {
            Bucket.count--;
            int index = Bucket.cellIndices[Bucket.count];

            // A cell whose cost dropped after it was queued is handled at its newer entry.
            if (Field.costThirds[index] != costThirds)
                continue;
            if (!relaxNeighbors(Field, costs, index, costThirds, Queue))
                return false;
        }
    }
    return true;
}


// `markSegmentBand` adds to the band of `Field` the box cells with centers within
// `routeBandM` of the route segment from `from` to `to`. It marks them as not reached.
//
//       .--------------------------------.
//      /                                  \
//     |     from o--------------o to       |   band: a capsule of radius `routeBandM`
//      \                                  /
//       '--------------------------------'
//
void markSegmentBand(neural::DistanceField_ &Field, V2 from, V2 to) {
    int lowX = sim::getCellCoordinate(fmin(from.x, to.x) - routeBandM) - Field.originX;
    int lowY = sim::getCellCoordinate(fmin(from.y, to.y) - routeBandM) - Field.originY;
    int highX = sim::getCellCoordinate(fmax(from.x, to.x) + routeBandM) - Field.originX;
    int highY = sim::getCellCoordinate(fmax(from.y, to.y) + routeBandM) - Field.originY;
    lowX = clamp(lowX, 0, Field.width - 1);
    lowY = clamp(lowY, 0, Field.height - 1);
    highX = clamp(highX, 0, Field.width - 1);
    highY = clamp(highY, 0, Field.height - 1);

    // Cells outside the bounding box of the capsule lie farther than `routeBandM` from the
    // segment.
    for (int y = lowY; y <= highY; y++) {
        for (int x = lowX; x <= highX; x++) {
            V2 center = sim::getCellCenter(Field.originX + x, Field.originY + y);
            V2 closest = segment::getClosestPoint(center, from, to);
            V2 offset = vecSub(closest, center);
            if (vecLenSquared(offset) > squared(routeBandM))
                continue;
            int cellIndex = y * Field.width + x;

            // `setBandBox()` makes the box at least one cell wide and high, but the clang-tidy
            // analyzer cannot prove it. NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
            Field.costThirds[cellIndex] = unreachedThirds;
        }
    }
}


// `setBandBox` sets the box of `Field` to the bounding box of `points`, widened by the band width
// plus one cell and clipped to the grid, with all cells outside the band; false when out of
// memory.
[[nodiscard]] bool setBandBox(neural::DistanceField_ &Field, span<const V2> points) {
    V2 low = points[0];
    V2 high = points[0];
    for (V2 point : points) {
        low = V2{
            .x = fmin(low.x, point.x),
            .y = fmin(low.y, point.y),
        };
        high = V2{
            .x = fmax(high.x, point.x),
            .y = fmax(high.y, point.y),
        };
    }
    float margin = routeBandM + gc::cellSideM;
    int minX = sim::getCellCoordinate(low.x - margin);
    int minY = sim::getCellCoordinate(low.y - margin);
    int maxX = sim::getCellCoordinate(high.x + margin);
    int maxY = sim::getCellCoordinate(high.y + margin);
    Field.originX = clamp(minX, 0, gc::gridCellsPerSide - 1);
    Field.originY = clamp(minY, 0, gc::gridCellsPerSide - 1);
    maxX = clamp(maxX, 0, gc::gridCellsPerSide - 1);
    maxY = clamp(maxY, 0, gc::gridCellsPerSide - 1);
    Field.width = maxX - Field.originX + 1;
    Field.height = maxY - Field.originY + 1;

    int fieldCellCount = Field.width * Field.height;
    uint16_t *costThirds = new (nothrow) uint16_t[fieldCellCount];
    if (!costThirds)
        return false;
    delete[] Field.costThirds;
    Field.costThirds = costThirds;
    fill_n(Field.costThirds, fieldCellCount, outsideBandThirds);
    return true;
}


// `findBandEntry` returns the reached cell through which cell (`cellX`, `cellY`) enters the field,
// with the cost through it: the cell itself if reached, else the cheapest one nearby, or none.
optional<tuple<int, int, int>> findBandEntry(const neural::DistanceField_ &Field,
                                             int cellX,
                                             int cellY) {

    // Only reached band cells cost less than `outsideBandThirds`.
    int ownThirds = getBoxThirds(Field, cellX, cellY);
    if (ownThirds < outsideBandThirds)
        return tuple{cellX, cellY, ownThirds};

    // The cost from the cell to a nearby reached cell is estimated by the straight distance.
    optional<tuple<int, int, int>> bestEntry;
    float bestThirds = unreachedThirds;
    for (int offsetY = -entryReachCells; offsetY <= entryReachCells; offsetY++) {
        for (int offsetX = -entryReachCells; offsetX <= entryReachCells; offsetX++) {
            int costThirds = getBoxThirds(Field, cellX + offsetX, cellY + offsetY);
            if (costThirds >= outsideBandThirds)
                continue;
            int straightCells2 = squared(offsetX) + squared(offsetY);
            float straightCells = sqrt(static_cast<float>(straightCells2));
            float throughThirds = costThirds + straightStepThirds * straightCells;
            if (throughThirds < bestThirds) {
                bestThirds = throughThirds;
                int roundedThirds = lround(throughThirds);
                bestEntry = tuple{cellX + offsetX, cellY + offsetY, roundedThirds};
            }
        }
    }
    return bestEntry;
}


// `findDownhillStep` returns the `fieldSteps` index of the step to the cheapest neighbor, or
// `noStep` when none costs less than the cell (`x`, `y`), as at the destination.
int findDownhillStep(const neural::DistanceField_ &Field, int x, int y) {
    int bestThirds = getBoxThirds(Field, x, y);
    int bestIndex = noStep;
    for (int i = 0; i < neighborCount; i++) {
        const FieldStep_ &Step = fieldSteps[i];
        int costThirds = getBoxThirds(Field, x + Step.offsetX, y + Step.offsetY);
        if (costThirds < bestThirds) {
            bestThirds = costThirds;
            bestIndex = i;
        }
    }
    return bestIndex;
}

}        // --------------------- END namespace ---------------------


// `neural::cacheAddedCosts` allocates the cost array of `terrainClass` at the first call for the
// class, and never frees it.
const uint8_t *neural::cacheAddedCosts(int terrainClass) {
    if (terrainClass < 0 || terrainClass >= costClassCount)
        return nullptr;
    if (!ClassCosts[terrainClass].costs)
        ClassCosts[terrainClass].costs = new (nothrow) uint8_t[cellCount];

    // The array is filled again only after `neural::forgetDistanceFields()` marked it stale.
    uint8_t *costs = ClassCosts[terrainClass].costs;
    if (costs && !ClassCosts[terrainClass].isCurrent) {
        fillAddedCosts(costs, terrainClass);
        ClassCosts[terrainClass].isCurrent = true;
    }
    return costs;
}


// `neural::computeSquadField` computes the distance field of `Squad` over a band around its route.
// On failure, it leaves no field for the squad.
bool neural::computeSquadField(const sim::Squad_ &Squad) {
    neural::DistanceField_ &Field = Fields[Squad.index];
    Field.isValid = false;
    const uint8_t *costs = neural::cacheAddedCosts(Squad.unitType->terrainClass);
    int destX = sim::getCellCoordinate(Squad.destination.x);
    int destY = sim::getCellCoordinate(Squad.destination.y);
    bool isOutsideGrid = grid::isOutside(destX, destY);
    if (!costs || Squad.routeCount < 1 || isOutsideGrid)
        return false;
    int destIndex = destY * gc::gridCellsPerSide + destX;
    if (costs[destIndex] == blockedCost)
        return false;

    // The band covers each route segment and the segment from the route end to the destination.
    if (!setBandBox(Field, span(Squad.route, Squad.routeCount)))
        return false;
    for (int i = 1; i < Squad.routeCount; i++) {
        markSegmentBand(Field, Squad.route[i - 1], Squad.route[i]);
    }
    markSegmentBand(Field, Squad.route[Squad.routeCount - 1], Squad.destination);

    // The destination cell lies outside the box when the route ends far from it.
    int startX = destX - Field.originX;
    int startY = destY - Field.originY;
    if (!isInBox(Field, startX, startY))
        return false;
    int startIndex = startY * Field.width + startX;
    Field.isValid = spreadField(Field, costs, startIndex, Buckets);
    return Field.isValid;
}


// `neural::findSquadField` returns the distance field of `Squad`, or `nullptr` when it has none.
const neural::DistanceField_ *neural::findSquadField(const sim::Squad_ &Squad) {
    const neural::DistanceField_ &Field = Fields[Squad.index];
    const neural::DistanceField_ *ValidField = Field.isValid ? &Field : nullptr;
    return ValidField;
}


// `neural::forgetDistanceFields` drops the fields of all squads and marks the added costs stale.
// Call it after a map load. Otherwise, the fields and costs of the previous map would be used.
void neural::forgetDistanceFields() {
    for (neural::DistanceField_ &Field : Fields) {
        Field.isValid = false;
    }
    for (ClassCosts_ &Costs : ClassCosts) {
        Costs.isCurrent = false;
    }
}


// `neural::getRemainingM` returns the field distance from `point` to the destination, or
// `unreachedM` when no band cell is nearby. Three thirds make one cell side.
float neural::getRemainingM(const neural::DistanceField_ &Field, V2 point) {
    int x = sim::getCellCoordinate(point.x);
    int y = sim::getCellCoordinate(point.y);
    optional<tuple<int, int, int>> entry = findBandEntry(Field, x, y);
    if (!entry)
        return neural::unreachedM;
    int entryThirds = get<2>(*entry);
    float fieldM = entryThirds * gc::cellSideM / straightStepThirds;
    return fieldM;
}


// `neural::followDistanceField` walks from `point` down the field, cell center to cell center,
// until the walked length reaches `lengthM` or the destination, and returns the point reached.
V2 neural::followDistanceField(const neural::DistanceField_ &Field, V2 point, float lengthM) {
    int x = sim::getCellCoordinate(point.x);
    int y = sim::getCellCoordinate(point.y);
    optional<tuple<int, int, int>> entry = findBandEntry(Field, x, y);
    if (!entry)
        return point;

    // A point outside the band first walks straight to the center of its entry cell.
    auto [entryX, entryY, entryThirds] = *entry;
    V2 reachedPos = point;
    if (entryX != x || entryY != y)
        reachedPos = sim::getCellCenter(entryX, entryY);
    float walkedM = vecLen(vecSub(reachedPos, point));
    x = entryX;
    y = entryY;
    while (walkedM < lengthM) {
        int index = findDownhillStep(Field, x, y);
        if (index == noStep)
            break;
        const FieldStep_ &Step = fieldSteps[index];
        x += Step.offsetX;
        y += Step.offsetY;
        V2 center = sim::getCellCenter(x, y);
        walkedM += vecLen(vecSub(center, reachedPos));
        reachedPos = center;
    }
    return reachedPos;
}
