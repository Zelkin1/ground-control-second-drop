// Server side of the dropship call. A called dropship keeps the ship on the ground: once it
// lands, the server creates a dropship building under it. While the building stands, the
// dropship can bring lost squad members back and heal units, and once the building is
// destroyed, the server marks the dropship for removal. The state lives in the dropship timer
// (see `dropship.h`).
//
// Addresses are locations in the game executable, and offsets are byte positions inside game
// objects. A `*_STOLEN_BYTES` value is the length of the whole instructions that a hook
// overwrites at the start of the hooked function.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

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
#define SERVER_DROPSHIP_POSITION 0x18
#define SERVER_DROPSHIP_DIRECTION 0x24
#define SERVER_DROPSHIP_VTABLE_ADDRESS 0x6133e0

// Game function that kills a server entity.
#define ENTITY_DIE_ADDRESS 0x4fa0f0
#define ENTITY_DIE_STOLEN_BYTES 6

// Game function that finds an entity type by file name, and the type of the building under a
// called dropship.
#define FIND_ENTITY_TYPE_ADDRESS 0x420cd0
#define LANDED_DROPSHIP_TYPE "building_cc_dropship"
// Offset of the game session in the server object.
#define SERVER_SESSION 0x3c
// Number of building spots that the client model hook can recognize, a chosen value; a later
// landing replaces the oldest spot.
#define MAX_LANDED_DROPSHIPS 32
// Game function that finds a squad by id. `find_player_client` searches the ids below the
// chosen `MAX_SQUAD_ID` only. TODO: confirm that squad ids stay below this limit.
#define FIND_SQUAD_ADDRESS 0x4f2ea0
#define MAX_SQUAD_ID 1024

// `FindEntityTypeFunction` takes the string by value and destroys it; the Microsoft calling
// convention makes the called function destroy objects passed by value.
typedef void *(*FindEntityTypeFunction)(GameString file_name);
typedef void *(THISCALL *FindSquadFunction)(void *session, int squad_id);
typedef void(THISCALL *EntityDieFunction)(void *entity, int is_shown);

// Type and ground point (x, y) of a building that the server created under a called dropship.
typedef struct {
    const void *type;
    float x;
    float y;
} LandedDropshipSpot;

static SpecialObjectUpdateFunction original_server_dropship_update;
static EntityDieFunction original_entity_die;
// Ring buffer of building spots; `next_spot_index` is the slot that the next spot overwrites.
static LandedDropshipSpot landed_spots[MAX_LANDED_DROPSHIPS];
static int next_spot_index;
// Features that `install_dropship_server_hooks` turned on: the reinforcement and the heal near
// called dropships.
static bool is_reinforcement_active;
static bool is_heal_active;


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
static uint32_t find_player_client(void *session, uint8_t team) {
    FindSquadFunction find_squad = (FindSquadFunction)FIND_SQUAD_ADDRESS;
    for (int squad_id = 0; squad_id < MAX_SQUAD_ID; squad_id++) {
        const void *squad = find_squad(session, squad_id);
        if (!squad || read_byte(squad, SQUAD_TEAM) != team)
            continue;
        uint32_t client = (uint32_t)read_int(squad, SQUAD_CLIENT);
        if (client)
            return client;
    }
    return 0;
}


// `get_server_session` returns the game session of the server.
static void *get_server_session(void) {
    const void *server = read_pointer((const void *)SERVER_POINTER_ADDRESS, 0);
    return read_pointer(server, SERVER_SESSION);
}


// `find_landed_dropship_type` returns the entity type of the building under a called dropship,
// or null if the game does not know it.
static void *find_landed_dropship_type(void) {
    GameString type_name;
    make_game_string(&type_name, LANDED_DROPSHIP_TYPE);
    // The game function destroys `type_name`; freeing it here too would free it twice.
    return ((FindEntityTypeFunction)FIND_ENTITY_TYPE_ADDRESS)(type_name);
}


// `create_landed_dropship` creates the building under a landed called dropship, owned by a
// player of the dropship team. It also records the building spot for the client model hook,
// which hides the building model under the ship.
static void create_landed_dropship(const void *dropship) {
    void *type = find_landed_dropship_type();
    if (!type) {
        write_log("dropship call: entity type %s not found", LANDED_DROPSHIP_TYPE);
        return;
    }

    // The spot is recorded before the entity exists. In single player, the client could
    // otherwise create its entity, and with it the model, while the server still creates the
    // building.
    const float *position = get_field_address(dropship, SERVER_DROPSHIP_POSITION);
    landed_spots[next_spot_index] = (LandedDropshipSpot){
        .type = type,
        .x = position[0],
        .y = position[2],
    };
    next_spot_index = (next_spot_index + 1) % MAX_LANDED_DROPSHIPS;

    // The building has the dropship position, direction, and team, and the game sends it to
    // the clients.
    void *session = get_server_session();
    uint8_t team = read_byte(dropship, SERVER_DROPSHIP_TEAM);
    float direction = read_float(dropship, SERVER_DROPSHIP_DIRECTION);
    uint32_t owner = find_player_client(session, team);
    GameString name;
    make_game_string(&name, CALLED_DROPSHIP_NAME);
    CreateEntityFunction create_entity = (CreateEntityFunction)CREATE_ENTITY_ADDRESS;
    void *entity = create_entity(session, owner, NO_SQUAD_ID, type, position, &team, NULL,
                                 direction, &name, true);
    free_game_string(&name);
    write_log("dropship call: building under the dropship at (%.1f, %.1f) %s, team %d, owner %#x",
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
        write_float(dropship, SERVER_DROPSHIP_TIMER, BUILDING_MARK);
    } else if (timer == BUILDING_MARK) {
        uint8_t team = read_byte(dropship, SERVER_DROPSHIP_TEAM);
        if (is_reinforcement_active)
            reinforce_near_dropship(get_server_session(), position, team);
        if (is_heal_active)
            heal_near_dropship(get_server_session(), position, team);
    } else if (timer == REMOVED_MARK) {
        write_log("dropship call: dropship at (%.1f, %.1f) removed", position[0], position[2]);
        return false;
    }
    return true;
}


// If `entity` is the building under a called dropship, `mark_destroyed_building` marks that
// dropship as destroyed. Other entities, even on a building spot, change nothing.
static void mark_destroyed_building(const void *entity) {
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = read_pointer(container, CONTAINER_FIRST_NODE);
    while (node) {
        void *dropship = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        if (!is_called_server_dropship(dropship))
            continue;
        if (read_float(dropship, SERVER_DROPSHIP_TIMER) != BUILDING_MARK)
            continue;

        // An entity on the spot that is not the building ends the search, since no other
        // dropship can stand on the same spot.
        const float *position = get_field_address(dropship, SERVER_DROPSHIP_POSITION);
        V2 entity_point = v2(read_float(entity, ENTITY_X), read_float(entity, ENTITY_Y));
        if (!is_same_spot(entity_point, v2(position[0], position[2])))
            continue;
        if (read_pointer(entity, ENTITY_TYPE) != find_landed_dropship_type())
            return;

        write_float(dropship, SERVER_DROPSHIP_TIMER, DESTROYED_MARK);
        write_log("dropship call: building under the dropship at (%.1f, %.1f) destroyed",
                  position[0], position[2]);
        return;
    }
}


// `hook_entity_die` checks each dying server entity for a building under a called dropship,
// before the game kills it. Only entities still alive count; a second death call for the same
// entity would otherwise be checked again (TODO: confirm that the game makes such calls).
static void THISCALL hook_entity_die(void *entity, int is_shown) {
    if (read_byte(entity, ENTITY_ALIVE))
        mark_destroyed_building(entity);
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
        if (read_float(dropship, SERVER_DROPSHIP_TIMER) != BUILDING_MARK)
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


bool is_called_dropship_building(const void *type, const float *position) {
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


bool install_dropship_server_hooks(InstallHookFunction install_hook, bool is_reinforcement_on,
                                   bool is_heal_on) {
    is_reinforcement_active = is_reinforcement_on;
    is_heal_active = is_heal_on;
    original_server_dropship_update = install_hook(SERVER_DROPSHIP_UPDATE_ADDRESS,
                                                   SERVER_DROPSHIP_UPDATE_STOLEN_BYTES,
                                                   (const void *)hook_server_dropship_update);
    if (!original_server_dropship_update) {
        write_log("hook of the server dropship update failed: no dropship call");
        return false;
    }

    // Without the death hook, the dropship stays after its building is destroyed.
    original_entity_die = install_hook(ENTITY_DIE_ADDRESS, ENTITY_DIE_STOLEN_BYTES,
                                       (const void *)hook_entity_die);
    if (!original_entity_die)
        write_log("hook of the entity death failed: the ship of a destroyed called dropship "
                  "stays");
    return true;
}
