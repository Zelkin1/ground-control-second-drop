#ifndef GC_SESSIONS_H
#define GC_SESSIONS_H

// This header holds the gc.exe 1.0.1.1 addresses of the session functions and globals, and the
// field offsets in the client session, client entities, client squads, and the server session.
// Offsets are in bytes from the object start. docs/game/sessions.md describes them. Each
// `*_STOLEN_BYTES` value is the length of the whole instructions at the start of a hooked
// function that the hook moves to its trampoline.

#include "game_object.h"

// Client session functions. `CL_Session::Init` (0x4a0dd0) builds the in-game interface, and the
// `CL_Session` destructor (0x4a0640) destroys it. `CL_Session::EntityDeath` (0x4a3ea0) handles
// the death of a client entity and creates its wreck. `CL_Session::SetupWorld` (0x4a1640) loads
// the mission files, builds the terrain, creates the props, and then reads the .ENV file.
#define SESSION_DESTROY_ADDRESS 0x4a0640
#define SESSION_DESTROY_STOLEN_BYTES 7
#define SESSION_INIT_ADDRESS 0x4a0dd0
#define SESSION_INIT_STOLEN_BYTES 7
#define SETUP_WORLD_ADDRESS 0x4a1640
#define SETUP_WORLD_STOLEN_BYTES 7
#define CLIENT_ENTITY_DEATH_ADDRESS 0x4a3ea0
#define CLIENT_ENTITY_DEATH_STOLEN_BYTES 7

// Client entity and client squad functions. The model creation (0x4bb730) loads the model of
// the entity type, and the hit point setter (0x4bcce0) also starts the damage animations of the
// model. `CL_Squad::SetControlledEntities` (0x4c66b0) rebuilds the member list of a client squad
// from message 0x3f. 0x4c6920 tells whether that list holds a member, and 0x4c6930 returns the
// id of the first member, or `NO_ENTITY` for an empty list.
#define CLIENT_MODEL_CREATE_ADDRESS 0x4bb730
#define CLIENT_MODEL_CREATE_STOLEN_BYTES 6
#define SET_POWER_ADDRESS 0x4bcce0
#define SET_POWER_STOLEN_BYTES 7
#define SET_CONTROLLED_ENTITIES_ADDRESS 0x4c66b0
#define SET_CONTROLLED_ENTITIES_STOLEN_BYTES 6
#define HAS_MEMBERS_ADDRESS 0x4c6920
#define GET_FIRST_MEMBER_ADDRESS 0x4c6930

// Server session functions, all thiscall on the server session. The sends write a message to
// the clients: new hit points of an entity (0x4f0480), the update of a special object
// (0x4f05d0), the boarding of an APC (0x4f1cf0, `SVCMD_ENTITYENTERAPC`), and a whole entity
// (0x4f5690). `SV_Session::Script_CreateEntity` (0x4f0bc0) creates a server entity, and
// `SV_Session::FindSquad` (0x4f2ea0) returns the server squad of a squad id, or NULL.
#define SEND_HIT_POINTS_ADDRESS 0x4f0480
#define SEND_SPECIAL_OBJECT_ADDRESS 0x4f05d0
#define CREATE_ENTITY_ADDRESS 0x4f0bc0
#define SEND_APC_ENTRY_ADDRESS 0x4f1cf0
#define FIND_SERVER_SQUAD_ADDRESS 0x4f2ea0
#define SEND_ENTITY_ADDRESS 0x4f5690

// Globals: the pointer to the `SessionClient`, the table of `CLIENT_ENTITY_COUNT` client entity
// pointers indexed by the 16-bit entity id, and the pointer to the server object. The server
// pointer is NULL when this game runs no server.
#define SESSION_CLIENT_POINTER_ADDRESS 0x6e611c
#define CLIENT_ENTITY_TABLE_ADDRESS 0x6e6320
#define SERVER_POINTER_ADDRESS 0x82f504

// The `SessionClient` holds the `CL_Session` at `CLIENT_SESSION`, and the `CL_Session` holds
// the in-game interface at `SESSION_INTERFACE`. The interface pointer is NULL while no interface
// exists. At `SESSION_MISSION_PATH`, the `CL_Session` holds the mission path as a game string;
// `CL_Session::SetupWorld` adds the extensions to it, such as `.prp`.
#define CLIENT_SESSION 0xac
#define SESSION_INTERFACE 0x38
#define SESSION_MISSION_PATH 0x4c

// Client entity fields. The shown position holds three floats: map x, height, and map y.
#define CLIENT_ENTITY_COUNT 600
#define NO_ENTITY 600               // entity id that stands for "no entity"
#define CLIENT_ENTITY_TYPE 4        // unit type
#define CLIENT_ENTITY_MODEL 0xc
#define CLIENT_ENTITY_TEAM 0x21        // team byte
#define CLIENT_ENTITY_SHOWN_POSITION 0x44
#define CLIENT_ENTITY_SHOWN_Y 0x4c        // map y of the shown position

// Client squad fields. The member list holds one node per member, and each node starts with the
// 16-bit entity id.
#define CLIENT_SQUAD_ID 2
#define CLIENT_SQUAD_ENTITY_IDS 0x2c
#define CLIENT_SQUAD_IS_SELECTED 0x34        // byte flag

// The server object holds the server session at `SERVER_SESSION`.
#define SERVER_SESSION 0x3c

// The server session points at `SESSION_CLIENT_TABLE` to its client table. The table holds client
// pointers from `CLIENT_TABLE_CLIENTS`, NULL in empty slots, and the slot count byte. A client
// holds its id byte and its team byte.
#define SESSION_CLIENT_TABLE 0
#define CLIENT_TABLE_CLIENTS 0
#define CLIENT_TABLE_SLOT_COUNT 0x20
#define CLIENT_ID 0x40
#define CLIENT_TEAM 0x7d

// `Script_AddDropzone` (0x4f1890) appends each drop zone to the linked list in the server
// session at `SESSION_DROP_ZONE_LIST`. A zone holds its team byte, `EVERY_TEAM` for a zone of
// all teams, and its map x and y as floats.
#define SESSION_DROP_ZONE_LIST 0x3b8
#define DROP_ZONE_TEAM 4
#define DROP_ZONE_X 8
#define DROP_ZONE_Y 0xc
#define EVERY_TEAM 0xff

typedef void *(THISCALL *FindServerSquadFunction)(void *session, int squad_id);


// `gc_find_server_session` returns the game session of the server, or NULL when this game runs no
// server.
static inline void *gc_find_server_session(void) {
    const void *server = gc_read_pointer((const void *)SERVER_POINTER_ADDRESS, 0);
    return server ? gc_read_pointer(server, SERVER_SESSION) : NULL;
}


// `gc_find_server_squad` returns the server squad with the id `squad_id`, or NULL when no squad
// has that id or this game runs no server.
static inline void *gc_find_server_squad(int squad_id) {
    void *session = gc_find_server_session();
    if (!session)
        return NULL;
    return ((FindServerSquadFunction)FIND_SERVER_SQUAD_ADDRESS)(session, squad_id);
}

#endif
