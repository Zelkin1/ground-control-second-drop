// This file keeps the relative order of squads in a group order. When the player sends
// several selected squads to one point, `Ingameinterface::CalculateSquadFormationPoints`
// (0x4b1020) lays out one target position per squad, in rows of up to 4 across the order
// facing. The game hands the positions to the squads in list order, whatever their places,
// and squads could then cross each other on the way. `groups_note_group_positions()` gives each
// squad the position that matches its place in the group: the front squads get the front row, and
// the squads on the left get the left positions. The order preview and the order sent to the
// game both read the position list after it.
//
// The offsets below are fields of game objects, and the addresses lie in the game executable;
// both come from reverse engineering it.

#include <stdio.h>

#include "mod.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_interface.h"
#include "gc_sessions.h"
#include "group_places.h"
#include "sim.h"

// Offsets in the game interface object. This object holds the selected squads and the order.
#define INTERFACE_ORDER_POINT 0x10cb8           // point of the order on the ground
#define INTERFACE_FACING 0x10cc8                // facing direction of the order, not normalized
#define INTERFACE_POSITION_LIST 0x10cd0         // linked list of the computed target positions
#define INTERFACE_POSITION_COUNT 0x10cdc        // number of target positions

// Offsets of the next pointer in the position list nodes, and of `y` after `x` in a game point.
#define POSITION_NODE_NEXT 8
#define POINT_Y 4

// Offset of the member count in the member list of a client squad.
#define MEMBER_LIST_COUNT 8

// The client entity table (`CLIENT_ENTITY_TABLE_ADDRESS`) is indexed by entity id. A client
// entity holds its displayed position as x, height, y at `CLIENT_ENTITY_SHOWN_POSITION`
// (`CL_Entity::Interpolate` (0x4bbe10) updates it). The game function (0x4c6930) reads the first
// member id of a squad the same way as `find_squad_point`, and returns `CLIENT_ENTITY_COUNT` for
// an empty member list.

#define MAX_GROUP_SQUADS 64          // larger groups keep the game order
#define LOG_CHARS_PER_SQUAD 4        // space and two digits, plus room for the terminator

// Last logged assignment; an unchanged assignment is not logged again.
static int logged_position_indexes[MAX_GROUP_SQUADS];
static int logged_count;


// `read_point` reads a game point, an x and y pair of floats, at `offset` in `object`.
static V2 read_point(const void *object, int offset) {
    float x = gc_read_float(object, offset);
    float y = gc_read_float(object, offset + POINT_Y);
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
    const void *member_list = gc_read_pointer(squad, CLIENT_SQUAD_ENTITY_IDS);
    if (gc_read_int(member_list, MEMBER_LIST_COUNT) == 0)
        return false;
    const void *first_node = gc_read_pointer(member_list, 0);
    const void *entity = get_client_entity(gc_read_u16(first_node, 0));
    if (!entity)
        return false;
    float x = gc_read_float(entity, CLIENT_ENTITY_SHOWN_POSITION);
    float y = gc_read_float(entity, CLIENT_ENTITY_SHOWN_Y);
    *point = v2(x, y);
    return true;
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
    mod_write_log("groups: group order: %d squads, position of each selected squad:%s", count,
                  text);
}


// `groups_note_group_positions` runs after the game computes the target positions of a group
// order, and reorders them to keep the squad order. It leaves the game positions unchanged when
// the game data does not match one position per selected squad.
void groups_note_group_positions(void *game_interface) {
    int count = gc_read_int(game_interface, INTERFACE_POSITION_COUNT);
    if (count < 2 || count > MAX_GROUP_SQUADS)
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
    const void *squad_node = gc_read_pointer(game_interface, INTERFACE_SQUAD_LIST);
    for (; squad_node; squad_node = gc_read_pointer(squad_node, NODE_NEXT)) {
        const void *squad = gc_read_pointer(squad_node, NODE_OBJECT);
        if (!gc_read_byte(squad, CLIENT_SQUAD_IS_SELECTED))
            continue;
        V2 point;
        if (squad_count == count || !find_squad_point(squad, &point))
            return;
        squad_places[squad_count] = groups_measure_place(point, origin, facing, squad_count);
        squad_count++;
    }
    if (squad_count != count)
        return;

    // Target positions, in the order of the game position list.
    void *position_nodes[MAX_GROUP_SQUADS];
    V2 positions[MAX_GROUP_SQUADS];
    GroupPlace position_places[MAX_GROUP_SQUADS];
    void *position_node = gc_read_pointer(game_interface, INTERFACE_POSITION_LIST);
    for (int position_index = 0; position_index < count; position_index++) {
        if (!position_node)
            return;
        position_nodes[position_index] = position_node;
        positions[position_index] = read_point(position_node, 0);
        V2 position = positions[position_index];
        position_places[position_index] =
            groups_measure_place(position, origin, facing, position_index);
        position_node = gc_read_pointer(position_node, POSITION_NODE_NEXT);
    }

    // The game hands position node `i` to selected squad `i`. The positions were copied first;
    // otherwise, writing a node could overwrite a position that another squad still needs.
    int position_indexes[MAX_GROUP_SQUADS];
    groups_match_places(squad_places, position_places, count, position_indexes);
    for (int squad_index = 0; squad_index < count; squad_index++) {
        V2 position = positions[position_indexes[squad_index]];
        gc_write_float(position_nodes[squad_index], 0, position.x);
        gc_write_float(position_nodes[squad_index], POINT_Y, position.y);
    }
    log_new_assignment(position_indexes, count);
}
