#include <math.h>
#include <stdlib.h>

#include "group_places.h"

#define ROW_TOLERANCE_METERS 0.5f        // positions closer along the facing share a row


// `groups_measure_place` projects the offset from the order point on the facing and on its right.
GroupPlace groups_measure_place(V2 point, V2 origin, V2 facing, int list_index) {
    V2 right = get_right(facing);
    V2 offset = sub(point, origin);
    return (GroupPlace){
        .across = dot(offset, right),
        .along = dot(offset, facing),
        .list_index = list_index,
    };
}


// `compare_front_first` orders places for `qsort()`: the farthest ahead first, and from left to
// right at the same distance ahead.
static int compare_front_first(const void *first, const void *second) {
    const GroupPlace *a = first;
    const GroupPlace *b = second;
    if (a->along != b->along)
        return a->along > b->along ? -1 : 1;
    if (a->across != b->across)
        return a->across < b->across ? -1 : 1;
    return 0;
}


// `compare_left_first` orders places for `qsort()` from left to right.
static int compare_left_first(const void *first, const void *second) {
    const GroupPlace *a = first;
    const GroupPlace *b = second;
    if (a->across != b->across)
        return a->across < b->across ? -1 : 1;
    return 0;
}


// `groups_match_places` splits the positions into rows across the facing. Each row, from the
// front, goes to the same number of squads farthest ahead, and within a row, squads and
// positions match left to right.
void groups_match_places(GroupPlace *squad_places, GroupPlace *position_places, int count,
                         int *position_indexes) {
    qsort(squad_places, (size_t)count, sizeof(GroupPlace), compare_front_first);
    qsort(position_places, (size_t)count, sizeof(GroupPlace), compare_front_first);

    // A row ends at the first position that is `ROW_TOLERANCE_METERS` or more behind the first
    // position of the row.
    int row_start = 0;
    while (row_start < count) {
        int row_end = row_start + 1;
        float row_along = position_places[row_start].along;
        while (row_end < count &&
               fabsf(position_places[row_end].along - row_along) < ROW_TOLERANCE_METERS)
            row_end++;
        size_t row_size = (size_t)(row_end - row_start);
        qsort(&squad_places[row_start], row_size, sizeof(GroupPlace), compare_left_first);
        qsort(&position_places[row_start], row_size, sizeof(GroupPlace), compare_left_first);
        for (int place_index = row_start; place_index < row_end; place_index++) {
            int squad_index = squad_places[place_index].list_index;
            position_indexes[squad_index] = position_places[place_index].list_index;
        }
        row_start = row_end;
    }
}
