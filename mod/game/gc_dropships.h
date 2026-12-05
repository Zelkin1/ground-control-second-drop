#ifndef GC_DROPSHIPS_H
#define GC_DROPSHIPS_H

// This header holds the gc.exe addresses of the dropship functions and data, the field offsets in
// the server dropship, and the functions of gc_dropships.c that find dropships and drop zones.
// Offsets are in bytes from the object start; docs/game/dropships.md describes them. A
// `*_STOLEN_BYTES` value is the length of the whole instructions that a hook overwrites at the
// start of the function.

#include <stdbool.h>
#include <stdint.h>

#include "vector.h"

// Game functions and data:
// - `DROPSHIP_VISUAL_UPDATE_ADDRESS` updates the client dropship visual.
// - `ADD_SPECIAL_OBJECT_ADDRESS` adds an object to the special object container and returns its
//   16-bit id.
// - The server dropship constructor starts with `push -1` and `push 0x600499`.
// - The landing search moves a point to the nearest spot where a dropship can land.
// - The server dropship vtable tells server dropships apart from other special objects.
// - The special object container is a linked list of the server's special objects. It sends new
//   objects to the clients and owns them from then on.
#define DROPSHIP_VISUAL_UPDATE_ADDRESS 0x4da510
#define DROPSHIP_VISUAL_UPDATE_STOLEN_BYTES 6
#define ADD_SPECIAL_OBJECT_ADDRESS 0x500050
#define SERVER_DROPSHIP_CONSTRUCT_ADDRESS 0x50c970
#define SERVER_DROPSHIP_CONSTRUCT_STOLEN_BYTES 7
#define SERVER_DROPSHIP_UPDATE_ADDRESS 0x50cb70
#define SERVER_DROPSHIP_UPDATE_STOLEN_BYTES 6
#define LANDING_SEARCH_ADDRESS 0x50cca0
#define SERVER_DROPSHIP_VTABLE_ADDRESS 0x6133e0
#define SPECIAL_OBJECT_CONTAINER_ADDRESS 0x893618

// Offset of the first node pointer in the special object container, and server dropship fields.
// The byte at `SERVER_DROPSHIP_TEAM` holds the team in a dropship that the mod called, and the
// owner's client id in a game dropship. `CreateClientSquads` (0x4f1f20) looks the owner client up
// by this id. `SERVER_DROPSHIP_TIMER` is a float timer that the game dropship update counts down
// from 10 s before it places the squads (dropship.h).
#define CONTAINER_FIRST_NODE 0
#define SERVER_DROPSHIP_TEAM 0xc
#define SERVER_DROPSHIP_CLIENT_ID 0xc
#define SERVER_DROPSHIP_NAME 0x10
#define SERVER_DROPSHIP_POSITION 0x18
#define SERVER_DROPSHIP_DIRECTION 0x24
#define SERVER_DROPSHIP_TIMER 0x28

// Name that the mod gives to the server dropships and landed dropships that it creates. It tells
// called dropships apart from the dropships that the game creates itself.
#define CALLED_DROPSHIP_NAME "gcsd dropship"

// `gc_is_called_server_dropship` tells whether the special object `dropship` is a server dropship
// that the mod created, by its vtable and its name.
bool gc_is_called_server_dropship(const void *dropship);

// `gc_find_landing_game_dropships` writes into `landing_points` the map positions (x, y) of the
// game dropships whose owner client is on `team`, those not called by the mod, from their drop
// order until their squads are on the ground. It writes at most `max_count` points and returns
// their count.
int gc_find_landing_game_dropships(uint8_t team, V2 *landing_points, int max_count);

// `gc_find_drop_zones` writes into `zone_points` the map positions (x, y) of the drop zones that
// the mission script added for `team` or for every team. It writes at most `max_count` points and
// returns their count, 0 without a server session.
int gc_find_drop_zones(uint8_t team, V2 *zone_points, int max_count);

#endif
