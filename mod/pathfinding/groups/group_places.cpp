#include <cstdlib>

#include "group_places.h"

using namespace std;

namespace {

constexpr float rowToleranceM = 0.5f;        // limit of the distance along the facing in a row

// Place of a squad or target position, in meters from the point that the group is ordered to.
//
//            ^ facing
//            |   * place (`along` ahead, `across` to the right)
//            |
//   ---------O--------> right
//      order point
//
struct GroupPlace_ {
    float across;         // distance to the right of the order point
    float along;          // distance ahead of the order point, along the facing
    int listIndex;        // index of the squad or position in its list
};


// `compareLeftFirst` compares two places for `qsort`, which sorts them from left to right.
int compareLeftFirst(const void *first, const void *second) {
    auto FirstPlace = static_cast<const GroupPlace_ *>(first);
    auto SecondPlace = static_cast<const GroupPlace_ *>(second);
    if (FirstPlace->across != SecondPlace->across)
        return FirstPlace->across < SecondPlace->across ? -1 : 1;
    return 0;
}


// `compareFrontFirst` compares two places for `qsort`, which sorts the farthest ahead first, and
// places at the same distance ahead from left to right.
int compareFrontFirst(const void *first, const void *second) {
    auto FirstPlace = static_cast<const GroupPlace_ *>(first);
    auto SecondPlace = static_cast<const GroupPlace_ *>(second);
    if (FirstPlace->along != SecondPlace->along)
        return FirstPlace->along > SecondPlace->along ? -1 : 1;

    int leftFirstOrder = compareLeftFirst(first, second);
    return leftFirstOrder;
}


// `measurePlace` returns the place of `point` relative to the order point `origin`, along the
// normalized `facing`, with the list index `index`.
GroupPlace_ measurePlace(V2 point, V2 origin, V2 facing, int index) {
    V2 offset = vecToFacingFrame(vecSub(point, origin), facing);
    return GroupPlace_{
        .across = offset.x,
        .along = offset.y,
        .listIndex = index,
    };
}

}        // --------------------- END namespace ---------------------


// `groups::matchPlaces` splits the positions into rows across the facing. The frontmost squads get
// the front row, the squads behind them the next row, each row matched from left to right.
array<int, groups::maxGroupSquads> groups::matchPlaces(span<const V2> squadPoints,
                                                       span<const V2> positions,
                                                       V2 origin,
                                                       V2 facing) {

    int count = ssize(squadPoints);
    GroupPlace_ SquadPlaces[maxGroupSquads];
    GroupPlace_ PositionPlaces[maxGroupSquads];
    for (int i = 0; i < count; i++) {
        SquadPlaces[i] = measurePlace(squadPoints[i], origin, facing, i);
        PositionPlaces[i] = measurePlace(positions[i], origin, facing, i);
    }

    // `std::sort` can order equal places differently than `qsort`, which changes the assignment.
    qsort(SquadPlaces, squadPoints.size(), sizeof(GroupPlace_), compareFrontFirst);
    qsort(PositionPlaces, squadPoints.size(), sizeof(GroupPlace_), compareFrontFirst);

    array<int, maxGroupSquads> positionIndexes = {};
    int startIndex = 0;
    while (startIndex < count) {
        int endIndex = startIndex + 1;
        float rowAlong = PositionPlaces[startIndex].along;

        // Measured from the front of the row, so that a chain of small steps does not extend it.
        while (endIndex < count && rowAlong - PositionPlaces[endIndex].along < rowToleranceM) {
            endIndex++;
        }
        auto rowSize = static_cast<size_t>(endIndex - startIndex);
        qsort(&SquadPlaces[startIndex], rowSize, sizeof(GroupPlace_), compareLeftFirst);
        qsort(&PositionPlaces[startIndex], rowSize, sizeof(GroupPlace_), compareLeftFirst);
        for (int i = startIndex; i < endIndex; i++) {
            int squadIndex = SquadPlaces[i].listIndex;
            positionIndexes[squadIndex] = PositionPlaces[i].listIndex;
        }
        startIndex = endIndex;
    }
    return positionIndexes;
}
