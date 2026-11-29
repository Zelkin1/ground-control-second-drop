// Keeps the relative order of squads in a group order (`--keeporder`). When the player sends
// several selected squads to one point, `Ingameinterface::CalculateSquadFormationPoints`
// (0x4b1020) lays out one target position per squad, in rows of up to 4 across the order
// facing. The game hands the positions to the squads in list order, whatever their places,
// and squads could then cross each other on the way. `note_group_positions()` gives each squad
// the position that matches its place in the group: the front squads get the front row, and
// the squads on the left get the left positions. The order preview and the order sent to the
// game both read the position list after it.
//
// The offsets below are fields of game objects, and the addresses lie in the game executable;
// both come from reverse engineering it.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "mod.h"
#include "game_object.h"
#include "sim.h"

// Offsets in the game interface object, which holds the selected squads and the order.
#define INTERFACE_SQUAD_LIST 0x1a4          // linked list of squads
#define INTERFACE_ORDER_POINT 0x10cb8       // point of the order on the ground
#define INTERFACE_FACING 0x10cc8            // facing direction of the order, not normalized
#define INTERFACE_POSITION_LIST 0x10cd0     // linked list of the computed target positions
#define INTERFACE_POSITION_COUNT 0x10cdc    // number of target positions

// Offsets of the next pointer in the list nodes, and of `y` after `x` in a game point.
#define SQUAD_NODE_NEXT 4
#define POSITION_NODE_NEXT 8
#define POINT_Y 4

// Offsets in the game squad object and its member list.
#define SQUAD_IS_SELECTED 0x34
#define SQUAD_MEMBER_LIST 0x2c
#define MEMBER_LIST_COUNT 8

// Table of client entities, indexed by entity id, and the displayed position of an entity,
// stored as x, height, y (`CL_Entity::Interpolate` (0x4bbe10) updates it). The game function
// (0x4c6930) reads the first member id of a squad the same way as `find_squad_point`, and
// returns `CLIENT_ENTITY_COUNT` for an empty member list.
#define CLIENT_ENTITY_TABLE_ADDRESS 0x6e6320
#define CLIENT_ENTITY_COUNT 600
#define ENTITY_SHOWN_X 0x44
#define ENTITY_SHOWN_Y 0x4c

#define MAX_GROUP_SQUADS 64                 // larger groups keep the game order
#define ROW_TOLERANCE_METERS 0.5f           // positions closer along the facing share a row
#define LOG_CHARS_PER_SQUAD 4               // space and two digits, plus room for the terminator

// Place of a squad or target position relative to the order point, in the order frame. Right
// is the facing turned by a quarter turn clockwise, with map x to the right and y up.
//
//            ^ facing
//            |   * place (`along` ahead, `across` to the right)
//            |
//   ---------O--------> right
//      order point
//
typedef struct {
    float across;         // distance to the right of the order point
    float along;          // distance ahead of the order point, along the facing
    int list_index;       // index of the squad or position in its game list
} GroupPlace;

// Last logged assignment; an unchanged assignment is not logged again.
static int logged_position_indexes[MAX_GROUP_SQUADS];
static int logged_count;


// `read_point` reads a game point, an x and y pair of floats, at `offset` in `object`.
static V2 read_point(const void *object, int offset) {
    float x = read_float(object, offset);
    float y = read_float(object, offset + POINT_Y);
    return v2(x, y);
}


// `get_client_entity` returns the client entity with id `entity_id`, or NULL for an id outside
// the table. A table entry can also be NULL.
static const void *get_client_entity(int entity_id) {
    if (entity_id >= CLIENT_ENTITY_COUNT)
        return NULL;
    const void *const *table = (const void *const *)CLIENT_ENTITY_TABLE_ADDRESS;
    return table[entity_id];
}


// `find_squad_point` writes the displayed position of the first squad member to `point`. The
// member list nodes start with the 16-bit entity id. It returns false for a squad without
// members or with an unknown entity.
static bool find_squad_point(const void *squad, V2 *point) {
    const void *member_list = read_pointer(squad, SQUAD_MEMBER_LIST);
    if (read_int(member_list, MEMBER_LIST_COUNT) == 0)
        return false;
    const void *first_node = read_pointer(member_list, 0);
    const void *entity = get_client_entity(read_u16(first_node, 0));
    if (!entity)
        return false;
    *point = v2(read_float(entity, ENTITY_SHOWN_X), read_float(entity, ENTITY_SHOWN_Y));
    return true;
}


// `measure_place` returns the place of `point` relative to the order point `origin`, with a
// normalized `facing`. `list_index` is stored with it.
static GroupPlace measure_place(V2 point, V2 origin, V2 facing, int list_index) {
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


// `match_places` gives each squad a target position, written to `position_indexes` by squad
// index. The positions form rows across the facing. Each row, from the front, goes to the same
// number of squads farthest ahead, and within a row, squads and positions match left to right.
static void match_places(GroupPlace *squad_places, GroupPlace *position_places, int count,
                         int *position_indexes) {
    qsort(squad_places, (size_t)count, sizeof(GroupPlace), compare_front_first);
    qsort(position_places, (size_t)count, sizeof(GroupPlace), compare_front_first);

    // A row ends at the first position that is more than `ROW_TOLERANCE_METERS` behind the
    // first position of the row.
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


// `log_new_assignment` logs the position chosen for each squad, unless every squad keeps the
// game position or the assignment equals the last logged one.
static void log_new_assignment(const int *position_indexes, int count) {
    bool is_game_order = true;
    bool is_logged = count == logged_count;
    for (int squad_index = 0; squad_index < count; squad_index++) {
        int position_index = position_indexes[squad_index];
        is_game_order = is_game_order && position_index == squad_index;
        is_logged = is_logged && position_index == logged_position_indexes[squad_index];
    }
    if (is_game_order || is_logged)
        return;

    // The assignment is also kept for the next comparison.
    char text[MAX_GROUP_SQUADS * LOG_CHARS_PER_SQUAD];
    int length = 0;
    for (int squad_index = 0; squad_index < count; squad_index++) {
        length += snprintf(&text[length], sizeof text - (size_t)length, " %d",
                           position_indexes[squad_index]);
        logged_position_indexes[squad_index] = position_indexes[squad_index];
    }
    logged_count = count;
    write_log("group order: %d squads, position of each selected squad:%s", count, text);
}


// `note_group_positions` runs after the game computes the target positions of a group order,
// and reorders them to keep the squad order. It leaves the game positions unchanged when the
// switch is off or the game data does not match one position per selected squad.
void note_group_positions(void *game_interface) {
    int count = read_int(game_interface, INTERFACE_POSITION_COUNT);
    if (!is_keep_order_on || count < 2 || count > MAX_GROUP_SQUADS)
        return;

    // The places are measured along the normalized facing of the order.
    V2 origin = read_point(game_interface, INTERFACE_ORDER_POINT);
    V2 facing = read_point(game_interface, INTERFACE_FACING);
    float facing_length = len(facing);
    if (facing_length == 0)
        return;
    facing = mul(facing, 1 / facing_length);

    // Selected squads, in the order of the game squad list.
    GroupPlace squad_places[MAX_GROUP_SQUADS];
    int squad_count = 0;
    const void *squad_node = read_pointer(game_interface, INTERFACE_SQUAD_LIST);
    for (; squad_node; squad_node = read_pointer(squad_node, SQUAD_NODE_NEXT)) {
        const void *squad = read_pointer(squad_node, 0);
        if (!read_byte(squad, SQUAD_IS_SELECTED))
            continue;
        V2 point;
        if (squad_count == count || !find_squad_point(squad, &point))
            return;
        squad_places[squad_count] = measure_place(point, origin, facing, squad_count);
        squad_count++;
    }
    if (squad_count != count)
        return;

    // Target positions, in the order of the game position list.
    void *position_nodes[MAX_GROUP_SQUADS];
    V2 positions[MAX_GROUP_SQUADS];
    GroupPlace position_places[MAX_GROUP_SQUADS];
    void *position_node = read_pointer(game_interface, INTERFACE_POSITION_LIST);
    for (int position_index = 0; position_index < count; position_index++) {
        if (!position_node)
            return;
        position_nodes[position_index] = position_node;
        positions[position_index] = read_point(position_node, 0);
        V2 position = positions[position_index];
        position_places[position_index] = measure_place(position, origin, facing, position_index);
        position_node = read_pointer(position_node, POSITION_NODE_NEXT);
    }

    // The game hands position node `i` to selected squad `i`. The positions were copied first;
    // otherwise, writing a node could overwrite a position that another squad still needs.
    int position_indexes[MAX_GROUP_SQUADS];
    match_places(squad_places, position_places, count, position_indexes);
    for (int squad_index = 0; squad_index < count; squad_index++) {
        V2 position = positions[position_indexes[squad_index]];
        write_float(position_nodes[squad_index], 0, position.x);
        write_float(position_nodes[squad_index], POINT_Y, position.y);
    }
    log_new_assignment(position_indexes, count);
}
