#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "gc_application.h"
#include "gc_dropships.h"
#include "gc_sessions.h"


// `is_server_dropship` tells whether a special object is a server dropship, by its virtual
// function table.
static bool is_server_dropship(const void *object) {
    return gc_read_pointer(object, 0) == (const void *)SERVER_DROPSHIP_VTABLE_ADDRESS;
}


// `gc_is_called_server_dropship` tells whether a special object is a server dropship that the
// mod created, by its virtual function table and its name.
bool gc_is_called_server_dropship(const void *dropship) {
    if (!is_server_dropship(dropship))
        return false;
    const GameString *name = gc_get_field_address(dropship, SERVER_DROPSHIP_NAME);
    return name->text && !strcmp(name->text, CALLED_DROPSHIP_NAME);
}


// `find_client_team` writes into `team` the team byte of the server client whose id is
// `client_id`, and returns true. It returns false without a server session or such a client.
static bool find_client_team(uint8_t client_id, uint8_t *team) {
    const void *session = gc_find_server_session();
    const void *client_table = session ? gc_read_pointer(session, SESSION_CLIENT_TABLE) : NULL;
    if (!client_table)
        return false;
    int slot_count = gc_read_byte(client_table, CLIENT_TABLE_SLOT_COUNT);
    void *const *clients = gc_get_pointer_array(client_table, CLIENT_TABLE_CLIENTS);
    for (int slot_index = 0; slot_index < slot_count; slot_index++) {
        const void *client = clients[slot_index];
        if (client && gc_read_byte(client, CLIENT_ID) == client_id) {
            *team = gc_read_byte(client, CLIENT_TEAM);
            return true;
        }
    }
    return false;
}


// `gc_find_landing_game_dropships` writes into `landing_points` the map positions (x, y) of the
// game dropships of `team` that the mod did not call, up to `max_count`, and returns their count.
int gc_find_landing_game_dropships(uint8_t team, V2 *landing_points, int max_count) {
    // A game dropship stays in the special object container from the drop order until its update
    // creates the squads around its landing point (docs/game/dropships.md, "Server dropship").
    // Its team is the team of its owner client. Script dropships have no owner client and never
    // match a player team.
    int point_count = 0;
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = gc_read_pointer(container, CONTAINER_FIRST_NODE);
    while (node && point_count < max_count) {
        const void *dropship = gc_read_pointer(node, NODE_OBJECT);
        node = gc_read_pointer(node, NODE_NEXT);
        if (!is_server_dropship(dropship) || gc_is_called_server_dropship(dropship))
            continue;
        uint8_t client_team;
        uint8_t client_id = gc_read_byte(dropship, SERVER_DROPSHIP_CLIENT_ID);
        if (!find_client_team(client_id, &client_team) || client_team != team)
            continue;
        const float *position = gc_get_field_address(dropship, SERVER_DROPSHIP_POSITION);
        landing_points[point_count] = v2(position[0], position[2]);
        point_count++;
    }
    return point_count;
}


// `gc_find_drop_zones` writes into `zone_points` the map positions (x, y) of the drop zones that
// the mission script added for `team` or for every team. It writes at most `max_count` points and
// returns their count, 0 without a server session.
int gc_find_drop_zones(uint8_t team, V2 *zone_points, int max_count) {
    const void *session = gc_find_server_session();
    const void *node = session ? gc_read_pointer(session, SESSION_DROP_ZONE_LIST) : NULL;
    int point_count = 0;
    while (node && point_count < max_count) {
        const void *zone = gc_read_pointer(node, NODE_OBJECT);
        node = gc_read_pointer(node, NODE_NEXT);
        uint8_t zone_team = gc_read_byte(zone, DROP_ZONE_TEAM);
        if (zone_team != team && zone_team != EVERY_TEAM)
            continue;
        float x = gc_read_float(zone, DROP_ZONE_X);
        float y = gc_read_float(zone, DROP_ZONE_Y);
        zone_points[point_count] = v2(x, y);
        point_count++;
    }
    return point_count;
}
