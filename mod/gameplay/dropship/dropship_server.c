// This file handles the server side of the dropship call. A called dropship keeps the ship on
// the ground: once it lands, the server creates its landed dropship, the building that gives it
// hit points (see `dropship.h`). While the dropship stands, it can bring lost squad members back
// and heal units, and once it is destroyed, the server marks it for removal. The dropship timer
// holds this state.
//
// Addresses are locations in the game executable, and offsets are byte positions inside game
// objects. A `*_STOLEN_BYTES` value is the length of the whole instructions that a hook
// overwrites at the start of the hooked function.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"
#include "dropship.h"

// Server dropship update, and offsets in the server dropship. Its first field points to the
// virtual function table, which tells server dropships apart from other special objects.
#define SERVER_DROPSHIP_UPDATE_ADDRESS 0x50cb70
#define SERVER_DROPSHIP_UPDATE_STOLEN_BYTES 6
#define SERVER_DROPSHIP_NAME 0x10
#define SERVER_DROPSHIP_TEAM 0xc
// The byte that holds the team in a called dropship (dropship_call.c) holds the owner's client id
// in a game dropship. `CreateClientSquads` (0x4f1f20) looks the owner client up by this id.
#define SERVER_DROPSHIP_CLIENT_ID 0xc
#define SERVER_DROPSHIP_POSITION 0x18
#define SERVER_DROPSHIP_DIRECTION 0x24
#define SERVER_DROPSHIP_VTABLE_ADDRESS 0x6133e0

// Game function that kills a server entity.
#define ENTITY_DIE_ADDRESS 0x4fa0f0
#define ENTITY_DIE_STOLEN_BYTES 6

// Game function that finds an entity type by file name, and the building type of the landed
// dropship.
#define FIND_ENTITY_TYPE_ADDRESS 0x420cd0
#define LANDED_DROPSHIP_TYPE "building_cc_dropship"
// Number of landed dropship spots that `is_landed_dropship` can recognize, a chosen value; a
// later landing replaces the oldest spot.
#define MAX_LANDED_DROPSHIPS 32
// `find_player_client` searches the server squads (`find_server_squad`, game_entity.h) with the
// ids below the chosen `MAX_SQUAD_ID` only. TODO: confirm that squad ids stay below this limit.
#define MAX_SQUAD_ID 1024
// Environment variable that holds the address of the disc table copy across a core reload, and
// the buffer size for that address as text, with room to spare.
#define KEPT_DISCS_VARIABLE "GCSD_KEPT_DISCS"
#define ADDRESS_TEXT_SIZE 32
// The server session points at `+0` to its client table, which the client lookup (0x4f6e20)
// searches. The table holds client pointers from `+0`, NULL in empty slots, and the slot count
// byte at `+0x20`. A client holds its id byte at `+0x40` and its team byte at `+0x7d`.
#define SESSION_CLIENT_TABLE 0
#define CLIENT_TABLE_CLIENTS 0
#define CLIENT_TABLE_SLOT_COUNT 0x20
#define CLIENT_ID 0x40
#define CLIENT_TEAM 0x7d
// `Script_AddDropzone` (0x4f1890) appends each drop zone to the session list at `+0x3b8`. It sends
// the zone to the clients whose team equals the zone team byte at `+4`, or to all clients when
// that byte is `EVERY_TEAM`. The zone constructor (0x4fe4e0) puts its map x and y at `+8` and
// `+0xc`.
#define SESSION_DROP_ZONE_LIST 0x3b8
#define DROP_ZONE_TEAM 4
#define DROP_ZONE_X 8
#define DROP_ZONE_Y 0xc
#define EVERY_TEAM 0xff

// `FindEntityTypeFunction` takes the string by value and destroys it; the Microsoft calling
// convention makes the called function destroy objects passed by value.
typedef void *(*FindEntityTypeFunction)(GameString file_name);
typedef void(THISCALL *EntityDieFunction)(void *entity, int is_shown);

// Type and ground point (x, y) of a landed dropship that the server created.
typedef struct {
    const void *type;
    float x;
    float y;
} LandedDropshipSpot;

// Copy of the blocked-disc table in the process heap, kept across a core reload.
typedef struct {
    size_t byte_count;    // table size in the core that made the copy
    uint8_t bytes[];
} KeptDiscTable;

static SpecialObjectUpdateFunction original_server_dropship_update;
static EntityDieFunction original_entity_die;
// Ring buffer of landed dropship spots; `next_spot_index` is the slot that the next spot
// overwrites.
static LandedDropshipSpot landed_spots[MAX_LANDED_DROPSHIPS];
static int next_spot_index;
// Whether `install_dropship_server_hooks` turned on the reinforcement near called dropships. The
// heal near them has no switch.
static bool is_reinforcement_active;


// `is_called_server_dropship` tells whether a special object is a server dropship that the
// mod created, by its virtual function table and its name.
static bool is_called_server_dropship(const void *dropship) {
    if (read_pointer(dropship, 0) != (const void *)SERVER_DROPSHIP_VTABLE_ADDRESS)
        return false;
    const GameString *name = get_field_address(dropship, SERVER_DROPSHIP_NAME);
    return name->text && !strcmp(name->text, CALLED_DROPSHIP_NAME);
}


// `find_player_client` returns the client that controls the first squad of `team` with an
// owner, or 0 if no player controls a squad of that team.
static uint32_t find_player_client(uint8_t team) {
    for (int squad_id = 0; squad_id < MAX_SQUAD_ID; squad_id++) {
        const void *squad = find_server_squad(squad_id);
        if (!squad || read_byte(squad, SQUAD_TEAM) != team)
            continue;
        uint32_t client = (uint32_t)read_int(squad, SQUAD_CLIENT);
        if (client)
            return client;
    }
    return 0;
}


// `find_landed_dropship_type` returns the building type of the landed dropship, or null if the
// game does not know it.
static void *find_landed_dropship_type(void) {
    GameString type_name;
    make_game_string(&type_name, LANDED_DROPSHIP_TYPE);
    // The game function destroys `type_name`; freeing it here too would free it twice.
    return ((FindEntityTypeFunction)FIND_ENTITY_TYPE_ADDRESS)(type_name);
}


// `record_landed_spot` stores the building type and the ground point of a called dropship in
// the ring buffer of landed dropship spots, in place of the oldest spot once the buffer is full.
static void record_landed_spot(const void *type, const void *dropship) {
    const float *position = get_field_address(dropship, SERVER_DROPSHIP_POSITION);
    landed_spots[next_spot_index] = (LandedDropshipSpot){
        .type = type,
        .x = position[0],
        .y = position[2],
    };
    next_spot_index = (next_spot_index + 1) % MAX_LANDED_DROPSHIPS;
}


// `create_landed_dropship` creates the landed dropship, a building under a called dropship that
// has just landed, owned by a player of the dropship team. It also records the spot for the
// client model hook, which hides the building model.
static void create_landed_dropship(const void *dropship) {
    void *type = find_landed_dropship_type();
    if (!type) {
        write_log("dropship call: entity type %s not found", LANDED_DROPSHIP_TYPE);
        return;
    }

    // The spot is recorded before the entity exists. In single player, the client could
    // otherwise create its entity, and with it the model, while the server still creates the
    // building.
    record_landed_spot(type, dropship);

    // The building has the dropship position, direction, and team, and the game sends it to
    // the clients.
    const float *position = get_field_address(dropship, SERVER_DROPSHIP_POSITION);
    void *session = find_server_session();
    uint8_t team = read_byte(dropship, SERVER_DROPSHIP_TEAM);
    float direction = read_float(dropship, SERVER_DROPSHIP_DIRECTION);
    uint32_t owner = find_player_client(team);
    GameString name;
    make_game_string(&name, CALLED_DROPSHIP_NAME);
    CreateEntityFunction create_entity = (CreateEntityFunction)CREATE_ENTITY_ADDRESS;
    void *entity = create_entity(session, owner, NO_SQUAD_ID, type, position, &team, NULL,
                                 direction, &name, true);
    free_game_string(&name);
    write_log("dropship call: landed dropship at (%.1f, %.1f) %s, team %d, owner %#x",
              position[0], position[2], entity ? "created" : "not created", team, owner);
}


// `hook_server_dropship_update` replaces the game update for called dropships, and moves them
// through the states marked in the dropship timer. It returns false to remove the dropship.
// Game dropships keep the game update.
static bool THISCALL hook_server_dropship_update(void *dropship) {
    if (!is_called_server_dropship(dropship))
        return original_server_dropship_update(dropship);

    // The game update counts the timer down, places the squads, and the ship takes off again.
    // A called dropship has no squads to place, and it stays: its collision object keeps later
    // landings away.
    float timer = read_float(dropship, SERVER_DROPSHIP_TIMER);
    const float *position = get_field_address(dropship, SERVER_DROPSHIP_POSITION);
    if (timer == TOUCHDOWN_MARK) {
        create_landed_dropship(dropship);
        write_float(dropship, SERVER_DROPSHIP_TIMER, STANDING_MARK);
    } else if (timer == STANDING_MARK) {
        uint8_t team = read_byte(dropship, SERVER_DROPSHIP_TEAM);
        void *session = find_server_session();
        if (is_reinforcement_active)
            reinforce_near_dropship(session, position, team);
        heal_near_dropship(session, position, team);
    } else if (timer == REMOVED_MARK) {
        write_log("dropship call: dropship at (%.1f, %.1f) removed", position[0], position[2]);
        return false;
    }
    return true;
}


// If `entity` is a landed dropship, `mark_destroyed_dropship` marks its called dropship as
// destroyed, and unblocks the ground disc under the ship for route searches. Other entities,
// even on the dropship spot, change nothing.
static void mark_destroyed_dropship(const void *entity) {
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = read_pointer(container, CONTAINER_FIRST_NODE);
    while (node) {
        void *dropship = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        if (!is_called_server_dropship(dropship))
            continue;
        if (read_float(dropship, SERVER_DROPSHIP_TIMER) != STANDING_MARK)
            continue;

        // An entity on the spot that is not the landed dropship ends the search, since no other
        // dropship can stand on the same spot.
        const float *position = get_field_address(dropship, SERVER_DROPSHIP_POSITION);
        V2 entity_point = v2(read_float(entity, ENTITY_X), read_float(entity, ENTITY_Y));
        if (!is_same_spot(entity_point, v2(position[0], position[2])))
            continue;
        if (read_pointer(entity, ENTITY_TYPE) != find_landed_dropship_type())
            return;

        write_float(dropship, SERVER_DROPSHIP_TIMER, DESTROYED_MARK);

        // The call blocked a disc of cliff cells under the ship, which the game and mod route
        // searches go around. A core reload keeps the disc records (`keep_blocked_discs`), but
        // a map load clears them, and a ship called before one keeps its disc blocked.
        bool is_unblocked = unblock_map_disc(v2(position[0], position[2]));
        const char *ground_state = is_unblocked ? "free again" : "still blocked";
        write_log("dropship call: dropship at (%.1f, %.1f) destroyed, ground %s", position[0],
                  position[2], ground_state);
        return;
    }
}


// `hook_entity_die` checks whether each dying server entity is a landed dropship, before the
// game kills it. Only entities still alive count; a second death call for the same entity
// would otherwise be checked again (TODO: confirm that the game makes such calls).
static void THISCALL hook_entity_die(void *entity, int is_shown) {
    if (read_byte(entity, ENTITY_ALIVE))
        mark_destroyed_dropship(entity);
    original_entity_die(entity, is_shown);
}


bool find_standing_dropship(V2 point, V2 *center, uint8_t *team) {
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = read_pointer(container, CONTAINER_FIRST_NODE);
    while (node) {
        const void *dropship = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        if (!is_called_server_dropship(dropship))
            continue;
        if (read_float(dropship, SERVER_DROPSHIP_TIMER) != STANDING_MARK)
            continue;
        const float *position = get_field_address(dropship, SERVER_DROPSHIP_POSITION);
        V2 ship_center = v2(position[0], position[2]);
        float radius_squared = CALLED_DROPSHIP_OBSTACLE_METERS * CALLED_DROPSHIP_OBSTACLE_METERS;
        if (length_squared(sub(point, ship_center)) > radius_squared)
            continue;
        *center = ship_center;
        *team = read_byte(dropship, SERVER_DROPSHIP_TEAM);
        return true;
    }
    return false;
}


// `find_client_team` writes into `team` the team byte of the server client whose id is
// `client_id`, and returns true. It returns false without a server session or such a client.
static bool find_client_team(uint8_t client_id, uint8_t *team) {
    const void *session = find_server_session();
    const void *client_table = session ? read_pointer(session, SESSION_CLIENT_TABLE) : NULL;
    if (!client_table)
        return false;
    int slot_count = read_byte(client_table, CLIENT_TABLE_SLOT_COUNT);
    void *const *clients = get_field_address(client_table, CLIENT_TABLE_CLIENTS);
    for (int slot_index = 0; slot_index < slot_count; slot_index++) {
        const void *client = clients[slot_index];
        if (client && read_byte(client, CLIENT_ID) == client_id) {
            *team = read_byte(client, CLIENT_TEAM);
            return true;
        }
    }
    return false;
}


// TEMPORARY landing delay test; remove after the test. Objects past the first
// `LANDING_TEST_MAX_OBJECTS` of the container are not logged.
#define LANDING_TEST_MAX_OBJECTS 8


void log_landing_test_container(void) {
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = read_pointer(container, CONTAINER_FIRST_NODE);
    int object_count = 0;
    while (node && object_count < LANDING_TEST_MAX_OBJECTS) {
        const void *object = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        object_count++;
        const void *vtable = read_pointer(object, 0);
        if (vtable != (const void *)SERVER_DROPSHIP_VTABLE_ADDRESS) {
            write_log("landing test: object vtable %p", vtable);
            continue;
        }
        const float *position = get_field_address(object, SERVER_DROPSHIP_POSITION);
        uint8_t client_id = read_byte(object, SERVER_DROPSHIP_CLIENT_ID);
        uint8_t client_team = 0xff;     // logged when no client has the id
        bool has_client = find_client_team(client_id, &client_team);
        write_log("landing test: dropship client %d (%s team %d) timer %.2f at (%.0f, %.0f)%s",
                  client_id, has_client ? "found," : "missing,", client_team,
                  read_float(object, SERVER_DROPSHIP_TIMER), position[0], position[2],
                  is_called_server_dropship(object) ? " called" : "");
    }
    if (!object_count)
        write_log("landing test: special object container empty");
}


int find_landing_game_dropships(uint8_t team, V2 *landing_points, int max_count) {
    // A game dropship stays in the special object container from the drop order until its update
    // creates the squads around its landing point (docs/game/dropships.md, "Server dropship").
    // Its team is the team of its owner client. Script dropships have no owner client and never
    // match a player team.
    int point_count = 0;
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = read_pointer(container, CONTAINER_FIRST_NODE);
    while (node && point_count < max_count) {
        const void *dropship = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        const void *vtable = read_pointer(dropship, 0);
        bool is_dropship = vtable == (const void *)SERVER_DROPSHIP_VTABLE_ADDRESS;
        if (!is_dropship || is_called_server_dropship(dropship))
            continue;
        uint8_t client_team;
        uint8_t client_id = read_byte(dropship, SERVER_DROPSHIP_CLIENT_ID);
        if (!find_client_team(client_id, &client_team) || client_team != team)
            continue;
        const float *position = get_field_address(dropship, SERVER_DROPSHIP_POSITION);
        landing_points[point_count] = v2(position[0], position[2]);
        point_count++;
    }
    return point_count;
}


int find_drop_zones(uint8_t team, V2 *zone_points, int max_count) {
    const void *session = find_server_session();
    const void *node = session ? read_pointer(session, SESSION_DROP_ZONE_LIST) : NULL;
    int point_count = 0;
    while (node && point_count < max_count) {
        const void *zone = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        uint8_t zone_team = read_byte(zone, DROP_ZONE_TEAM);
        if (zone_team != team && zone_team != EVERY_TEAM)
            continue;
        float x = read_float(zone, DROP_ZONE_X);
        float y = read_float(zone, DROP_ZONE_Y);
        zone_points[point_count] = v2(x, y);
        point_count++;
    }
    return point_count;
}


void *find_called_server_dropship(int id) {
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = read_pointer(container, CONTAINER_FIRST_NODE);
    while (node) {
        void *special_object = read_pointer(node, NODE_OBJECT);
        bool is_same_id = read_u16(special_object, SPECIAL_OBJECT_ID) == id;
        if (is_same_id && is_called_server_dropship(special_object))
            return special_object;
        // Ids are unique; the object with this id is not a called dropship.
        if (is_same_id)
            return NULL;
        node = read_pointer(node, NODE_NEXT);
    }
    return NULL;
}


bool is_landed_dropship(const void *type, const float *position) {
    for (int spot_index = 0; spot_index < MAX_LANDED_DROPSHIPS; spot_index++) {
        const LandedDropshipSpot *spot = &landed_spots[spot_index];
        // Unused slots have a null type, which must not match an entity without a type.
        if (!spot->type || spot->type != type)
            continue;
        if (is_same_spot(v2(position[0], position[2]), v2(spot->x, spot->y)))
            return true;
    }
    return false;
}


// `restore_landed_spots` rebuilds the landed dropship spots, which a core reload empties, from
// the standing and destroyed called dropships in the special object container. Without the
// spots, a ship called before the reload would leave a wreck and refuse the guard order.
static void restore_landed_spots(void) {
    void *type = NULL;
    int restored_count = 0;
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = read_pointer(container, CONTAINER_FIRST_NODE);

    // The search stops when the ring buffer is full. Further spots would replace the first ones.
    while (node && restored_count < MAX_LANDED_DROPSHIPS) {
        const void *dropship = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        if (!is_called_server_dropship(dropship))
            continue;
        float timer = read_float(dropship, SERVER_DROPSHIP_TIMER);
        if (timer != STANDING_MARK && timer != DESTROYED_MARK)
            continue;

        // The type is looked up at the first called dropship found. A core load in the menus
        // then never asks the game for an entity type. TODO: confirm why it must not ask there.
        if (!type)
            type = find_landed_dropship_type();
        if (!type)
            return;
        record_landed_spot(type, dropship);
        restored_count++;
    }
    if (restored_count > 0)
        write_log("dropship call: %d landed dropships found after the core load", restored_count);
}


// `keep_blocked_discs` copies the blocked-disc table to the process heap, and stores the copy
// address in the `GCSD_KEPT_DISCS` environment variable. The heap and the environment outlive
// the core DLL, whose unload empties the table while the game grid keeps the cliff cells.
void keep_blocked_discs(void) {
    // Without a map, the loader calls no `note_map_loaded` right after the reload. A copy would
    // then go to the next map load, which would put records of another grid into its table.
    if (!map_name[0])
        return;

    size_t byte_count;
    const void *table = get_blocked_disc_table(&byte_count);
    KeptDiscTable *copy = HeapAlloc(GetProcessHeap(), 0, sizeof *copy + byte_count);
    if (!copy)
        return;
    copy->byte_count = byte_count;
    memcpy(copy->bytes, table, byte_count);

    // The address is stored as text, since environment variables hold strings.
    char address_text[ADDRESS_TEXT_SIZE];
    snprintf(address_text, sizeof address_text, "%p", (void *)copy);
    SetEnvironmentVariableA(KEPT_DISCS_VARIABLE, address_text);
}


// `restore_blocked_discs` puts the table copy that `keep_blocked_discs` left before a core
// reload into the blocked-disc table, and frees it. It runs after `select_map_clearance`, which
// clears the table; the first `note_map_loaded` call after a reload is the one that finds a copy.
void restore_blocked_discs(void) {
    char address_text[ADDRESS_TEXT_SIZE];
    DWORD length = GetEnvironmentVariableA(KEPT_DISCS_VARIABLE, address_text,
                                           sizeof address_text);
    if (length == 0 || length >= sizeof address_text)
        return;

    // The variable is cleared before the copy is read. A later map load would otherwise find
    // the address of a freed copy.
    SetEnvironmentVariableA(KEPT_DISCS_VARIABLE, NULL);
    void *address = NULL;
    if (sscanf(address_text, "%p", &address) != 1 || !address)
        return;
    KeptDiscTable *copy = address;

    // The byte count guards against a copy from a core built with another table layout, which
    // this core would misread. Such a copy is dropped, and its discs stay blocked.
    size_t byte_count;
    void *table = get_blocked_disc_table(&byte_count);
    bool is_same_layout = copy->byte_count == byte_count;
    if (is_same_layout)
        memcpy(table, copy->bytes, byte_count);
    HeapFree(GetProcessHeap(), 0, copy);
    write_log("dropship call: blocked ground records %s after the core load",
              is_same_layout ? "restored" : "dropped (other layout)");
}


bool install_dropship_server_hooks(InstallHookFunction install_hook, bool is_reinforcement_on) {
    is_reinforcement_active = is_reinforcement_on;
    restore_landed_spots();
    original_server_dropship_update = install_hook(SERVER_DROPSHIP_UPDATE_ADDRESS,
                                                   SERVER_DROPSHIP_UPDATE_STOLEN_BYTES,
                                                   (const void *)hook_server_dropship_update);
    if (!original_server_dropship_update) {
        write_log("hook of the server dropship update failed: no dropship call");
        return false;
    }

    // Without the death hook, a called dropship could not be destroyed: the ship would stay
    // after its landed dropship dies.
    original_entity_die = install_hook(ENTITY_DIE_ADDRESS, ENTITY_DIE_STOLEN_BYTES,
                                       (const void *)hook_entity_die);
    if (!original_entity_die)
        write_log("hook of the entity death failed: the ship of a destroyed called dropship "
                  "stays");
    return true;
}
