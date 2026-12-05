// This file handles the server side of the dropship call. A called dropship keeps the ship on
// the ground. Once it lands, the server creates its landed dropship; this building gives it hit
// points (see `dropship.h`). While the dropship stands, it can bring lost squad members back
// and heal units, and once it is destroyed, the server marks it for removal. The dropship timer
// holds this state.
//
// The gc.exe addresses, the stolen byte counts of the hooks, and the server dropship offsets are
// in the gc_*.h headers (mod/game/).
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "gameplay.h"
#include "pathfinding.h"
#include "dropship.h"

// The byte that holds the team in a called dropship (dropship_call.c) holds the owner's client id
// in a game dropship. `CreateClientSquads` (0x4f1f20) looks the owner client up by this id.

// Building type of the landed dropship; the game finds it by its file name.
#define LANDED_DROPSHIP_TYPE "building_cc_dropship"
// Number of landed dropship spots that `dropship_is_landed` can recognize (chosen); a later
// landing replaces the oldest spot.
#define MAX_LANDED_DROPSHIPS 32
// `find_player_client` searches the server squads (`gc_find_server_squad`, gc_sessions.h) with the
// ids below the chosen `MAX_SQUAD_ID` only. TODO: confirm that squad ids stay below this limit.
#define MAX_SQUAD_ID 1024
// Environment variable that holds the address of the disc table copy across a core reload, and
// the buffer size for that address as text, with room to spare.
#define KEPT_DISCS_VARIABLE "GCSD_KEPT_DISCS"
#define ADDRESS_TEXT_SIZE 32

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
    size_t byte_count;        // table size in the core that made the copy
    uint8_t bytes[];
} KeptDiscTable;

static SpecialObjectUpdateFunction original_server_dropship_update;
static EntityDieFunction original_entity_die;
// Ring buffer of landed dropship spots; `next_spot_index` is the slot that the next spot
// overwrites.
static LandedDropshipSpot landed_spots[MAX_LANDED_DROPSHIPS];
static int next_spot_index;
// Whether `dropship_install_server_hooks` turned on the reinforcement near called dropships. The
// heal near them has no switch.
static bool is_reinforcement_active;


// `find_player_client` returns the client that controls the first squad of `team` with an
// owner, or 0 if no player controls a squad of that team.
static uint32_t find_player_client(uint8_t team) {
    for (int squad_id = 0; squad_id < MAX_SQUAD_ID; squad_id++) {
        const void *squad = gc_find_server_squad(squad_id);
        if (!squad || gc_read_byte(squad, SQUAD_TEAM) != team)
            continue;
        uint32_t client = (uint32_t)gc_read_int(squad, SQUAD_CLIENT);
        if (client)
            return client;
    }
    return 0;
}


// `find_landed_dropship_type` returns the building type of the landed dropship, or null if the
// game does not know it.
static void *find_landed_dropship_type(void) {
    GameString type_name;
    gc_make_game_string(&type_name, LANDED_DROPSHIP_TYPE);
    // The game function destroys `type_name`; freeing it here too would free it twice.
    return ((FindEntityTypeFunction)FIND_ENTITY_TYPE_ADDRESS)(type_name);
}


// `record_landed_spot` stores the building type and the ground point of a called dropship in
// the ring buffer of landed dropship spots, in place of the oldest spot once the buffer is full.
static void record_landed_spot(const void *type, const void *dropship) {
    const float *position = gc_get_field_address(dropship, SERVER_DROPSHIP_POSITION);
    landed_spots[next_spot_index] = (LandedDropshipSpot){
        .type = type,
        .x = position[0],
        .y = position[2],
    };
    next_spot_index = (next_spot_index + 1) % MAX_LANDED_DROPSHIPS;
}


// `create_landed_dropship` creates the landed dropship: a building under a called dropship that
// has just landed, owned by a player of the dropship team. It also records the spot for the
// client model hook; this hook hides the building model.
static void create_landed_dropship(const void *dropship) {
    void *type = find_landed_dropship_type();
    if (!type) {
        mod_write_log("dropship: call: entity type %s not found", LANDED_DROPSHIP_TYPE);
        return;
    }

    // The spot is recorded before the entity exists. In single player, the client could
    // otherwise create its entity, and with it the model, while the server still creates the
    // building.
    record_landed_spot(type, dropship);

    // The building has the dropship position, direction, and team, and the game sends it to
    // the clients.
    const float *position = gc_get_field_address(dropship, SERVER_DROPSHIP_POSITION);
    void *session = gc_find_server_session();
    uint8_t team = gc_read_byte(dropship, SERVER_DROPSHIP_TEAM);
    float direction = gc_read_float(dropship, SERVER_DROPSHIP_DIRECTION);
    uint32_t owner = find_player_client(team);
    GameString name;
    gc_make_game_string(&name, CALLED_DROPSHIP_NAME);
    CreateEntityFunction create_entity = (CreateEntityFunction)CREATE_ENTITY_ADDRESS;
    void *entity = create_entity(session, owner, NO_SQUAD_ID, type, position, &team, NULL,
                                 direction, &name, true);
    gc_free_game_string(&name);
    mod_write_log("dropship: call: landed dropship at (%.1f, %.1f) %s, team %d, owner %#x",
                  position[0], position[2], entity ? "created" : "not created", team, owner);
}


// `hook_server_dropship_update` replaces the game update for called dropships, and moves them
// through the states marked in the dropship timer. It returns false to remove the dropship.
// Game dropships keep the game update.
static bool THISCALL hook_server_dropship_update(void *dropship) {
    if (!gc_is_called_server_dropship(dropship))
        return original_server_dropship_update(dropship);

    // The game update counts the timer down, places the squads, and the ship takes off again.
    // A called dropship has no squads to place, and it stays: its collision object keeps later
    // landings away.
    float timer = gc_read_float(dropship, SERVER_DROPSHIP_TIMER);
    const float *position = gc_get_field_address(dropship, SERVER_DROPSHIP_POSITION);
    if (timer == TOUCHDOWN_MARK) {
        create_landed_dropship(dropship);
        gc_write_float(dropship, SERVER_DROPSHIP_TIMER, STANDING_MARK);
    } else if (timer == STANDING_MARK) {
        uint8_t team = gc_read_byte(dropship, SERVER_DROPSHIP_TEAM);
        void *session = gc_find_server_session();
        if (is_reinforcement_active)
            dropship_reinforce_near(session, position, team);
        dropship_heal_near(session, position, team);
    } else if (timer == REMOVED_MARK) {
        mod_write_log("dropship: call: dropship at (%.1f, %.1f) removed", position[0],
                      position[2]);
        return false;
    }
    return true;
}


// If `entity` is a landed dropship, `mark_destroyed_dropship` marks its called dropship as
// destroyed, and unblocks the ground disc under the ship for route searches. Other entities,
// even on the dropship spot, change nothing.
static void mark_destroyed_dropship(const void *entity) {
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = gc_read_pointer(container, CONTAINER_FIRST_NODE);
    while (node) {
        void *dropship = gc_read_pointer(node, NODE_OBJECT);
        node = gc_read_pointer(node, NODE_NEXT);
        if (!gc_is_called_server_dropship(dropship))
            continue;
        if (gc_read_float(dropship, SERVER_DROPSHIP_TIMER) != STANDING_MARK)
            continue;

        // An entity on the spot that is not the landed dropship ends the search, since no other
        // dropship can stand on the same spot.
        const float *position = gc_get_field_address(dropship, SERVER_DROPSHIP_POSITION);
        V2 entity_point = v2(gc_read_float(entity, ENTITY_X), gc_read_float(entity, ENTITY_Y));
        if (!dropship_is_same_spot(entity_point, v2(position[0], position[2])))
            continue;
        if (gc_read_pointer(entity, ENTITY_TYPE) != find_landed_dropship_type())
            return;

        gc_write_float(dropship, SERVER_DROPSHIP_TIMER, DESTROYED_MARK);

        // The call blocked a disc of cliff cells under the ship; the game and mod route
        // searches go around it. A core reload keeps the disc records
        // (`dropship_keep_blocked_discs`), but a map load clears them, and a ship called before
        // one keeps its disc blocked.
        bool is_unblocked = maps_unblock_map_disc(v2(position[0], position[2]));
        const char *ground_state = is_unblocked ? "free again" : "still blocked";
        mod_write_log("dropship: call: dropship at (%.1f, %.1f) destroyed, ground %s", position[0],
                      position[2], ground_state);
        return;
    }
}


// `hook_entity_die` checks whether each dying server entity is a landed dropship, before the
// game kills it. Only entities still alive count; a second death call for the same entity
// would otherwise be checked again (TODO: confirm that the game makes such calls).
static void THISCALL hook_entity_die(void *entity, int is_shown) {
    if (gc_read_byte(entity, ENTITY_ALIVE))
        mark_destroyed_dropship(entity);
    original_entity_die(entity, is_shown);
}


bool dropship_find_standing(V2 point, V2 *center, uint8_t *team) {
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = gc_read_pointer(container, CONTAINER_FIRST_NODE);
    while (node) {
        const void *dropship = gc_read_pointer(node, NODE_OBJECT);
        node = gc_read_pointer(node, NODE_NEXT);
        if (!gc_is_called_server_dropship(dropship))
            continue;
        if (gc_read_float(dropship, SERVER_DROPSHIP_TIMER) != STANDING_MARK)
            continue;
        const float *position = gc_get_field_address(dropship, SERVER_DROPSHIP_POSITION);
        V2 ship_center = v2(position[0], position[2]);
        float radius_squared = CALLED_DROPSHIP_OBSTACLE_METERS * CALLED_DROPSHIP_OBSTACLE_METERS;
        if (length_squared(sub(point, ship_center)) > radius_squared)
            continue;
        *center = ship_center;
        *team = gc_read_byte(dropship, SERVER_DROPSHIP_TEAM);
        return true;
    }
    return false;
}


void *dropship_find_called_server_ship(int id) {
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = gc_read_pointer(container, CONTAINER_FIRST_NODE);
    while (node) {
        void *special_object = gc_read_pointer(node, NODE_OBJECT);
        bool is_same_id = gc_read_u16(special_object, SPECIAL_OBJECT_ID) == id;
        if (is_same_id && gc_is_called_server_dropship(special_object))
            return special_object;
        // Ids are unique; the object with this id is not a called dropship.
        if (is_same_id)
            return NULL;
        node = gc_read_pointer(node, NODE_NEXT);
    }
    return NULL;
}


bool dropship_is_landed(const void *type, const float *position) {
    for (int spot_index = 0; spot_index < MAX_LANDED_DROPSHIPS; spot_index++) {
        const LandedDropshipSpot *spot = &landed_spots[spot_index];
        // Unused slots have a null type; it must not match an entity without a type.
        if (!spot->type || spot->type != type)
            continue;
        if (dropship_is_same_spot(v2(position[0], position[2]), v2(spot->x, spot->y)))
            return true;
    }
    return false;
}


// `restore_landed_spots` rebuilds the landed dropship spots from the standing and destroyed
// called dropships in the special object container. A core reload empties the spots; without
// them, a ship called before the reload would leave a wreck and refuse the guard order.
static void restore_landed_spots(void) {
    void *type = NULL;
    int restored_count = 0;
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = gc_read_pointer(container, CONTAINER_FIRST_NODE);

    // The search stops when the ring buffer is full. Further spots would replace the first ones.
    while (node && restored_count < MAX_LANDED_DROPSHIPS) {
        const void *dropship = gc_read_pointer(node, NODE_OBJECT);
        node = gc_read_pointer(node, NODE_NEXT);
        if (!gc_is_called_server_dropship(dropship))
            continue;
        float timer = gc_read_float(dropship, SERVER_DROPSHIP_TIMER);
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
        mod_write_log("dropship: call: %d landed dropships found after the core load",
                      restored_count);
}


// `dropship_keep_blocked_discs` copies the blocked-disc table to the process heap, and stores the
// copy address in the `GCSD_KEPT_DISCS` environment variable. The heap and the environment outlive
// the core DLL. Its unload empties the table, while the game grid keeps the cliff cells.
void dropship_keep_blocked_discs(void) {
    // Without a map, the loader calls no `bridge_note_map_loaded` right after the reload. A copy
    // would then go to the next map load, and that load would put records of another grid into its
    // table.
    if (!maps_map_name[0])
        return;

    size_t byte_count;
    const void *table = maps_get_blocked_disc_table(&byte_count);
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


// `dropship_restore_blocked_discs` puts the table copy that `dropship_keep_blocked_discs` left
// into the blocked-disc table, and frees the copy. The first `bridge_note_map_loaded` call after
// a core reload finds it, after `maps_select_map_clearance` has cleared the table.
void dropship_restore_blocked_discs(void) {
    char address_text[ADDRESS_TEXT_SIZE];
    DWORD length = GetEnvironmentVariableA(KEPT_DISCS_VARIABLE, address_text, sizeof address_text);
    if (length == 0 || length >= sizeof address_text)
        return;

    // The variable is cleared before the copy is read. A later map load would otherwise find
    // the address of a freed copy.
    SetEnvironmentVariableA(KEPT_DISCS_VARIABLE, NULL);
    void *address = NULL;
    if (sscanf(address_text, "%p", &address) != 1 || !address)
        return;
    KeptDiscTable *copy = address;

    // The byte count guards against a copy from a core built with another table layout. This
    // core would misread such a copy; the copy is dropped, and its discs stay blocked.
    size_t byte_count;
    void *table = maps_get_blocked_disc_table(&byte_count);
    bool is_same_layout = copy->byte_count == byte_count;
    if (is_same_layout)
        memcpy(table, copy->bytes, byte_count);
    HeapFree(GetProcessHeap(), 0, copy);
    mod_write_log("dropship: call: blocked ground records %s after the core load",
                  is_same_layout ? "restored" : "dropped (other layout)");
}


bool dropship_install_server_hooks(InstallHookFunction install_hook, bool is_reinforcement_on) {
    is_reinforcement_active = is_reinforcement_on;
    restore_landed_spots();
    original_server_dropship_update =
        install_hook(SERVER_DROPSHIP_UPDATE_ADDRESS, SERVER_DROPSHIP_UPDATE_STOLEN_BYTES,
                     (const void *)hook_server_dropship_update);
    if (!original_server_dropship_update) {
        mod_write_log("dropship: hook of the server dropship update failed: no dropship call");
        return false;
    }

    // Without the death hook, a called dropship could not be destroyed: the ship would stay
    // after its landed dropship dies.
    original_entity_die =
        install_hook(ENTITY_DIE_ADDRESS, ENTITY_DIE_STOLEN_BYTES, (const void *)hook_entity_die);
    if (!original_entity_die)
        mod_write_log("dropship: hook of the entity death failed: the ship of a destroyed called "
                      "dropship stays");
    return true;
}
