// The dropship call feature lets the player call an empty dropship to a chosen point, and its
// files share the declarations below. The dropship lands and stays until it is destroyed. While it
// stands, it can bring lost squad members back and heal the units near it.
//
// Once a called dropship lands, the server creates a game building of the ship size at its
// position: the landed dropship (`building_cc_dropship`). This entity gives the dropship its hit
// points and a health bar in the team color, and makes it a target for enemies and for the
// game's guard order. It also owns the heal rays, and it is the entity under the cursor when the
// player points at the ship. The client hides the building model, and the player sees only the
// ship. When the landed dropship dies, the dropship is destroyed and the client removes the ship.
//
// The feature is split by side: `dropship_call.c` handles the player input, `dropship_server.c`
// the server dropship and its landed dropship, `dropship_visual.c` the client ship and the hidden
// building model, `dropship_reinforce.c` the returning squad members, and `dropship_heal.c` the
// healing.
// `dropship_faction.c` fixes the model of some mission-script dropships, and it also uses the
// server dropship constructor declared here.
//
// Addresses are locations in the game executable; offsets are byte positions inside game
// objects. Game positions are `float[3]` arrays in (x, height, y) order.
#ifndef DROPSHIP_H
#define DROPSHIP_H

#include <stdbool.h>
#include <stdint.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"

// Offset of the 16-bit id that the game gives each special object, such as a server dropship.
// The client dropship visual carries the same id at the same offset.
#define SPECIAL_OBJECT_ID 4
// Global linked list that holds the special objects of the server, and the game function that
// adds a special object to it and returns the object id. The container sends new objects to the
// clients and owns them from then on.
#define SPECIAL_OBJECT_CONTAINER_ADDRESS 0x893618
#define ADD_SPECIAL_OBJECT_ADDRESS 0x500050
// Game server dropship constructor (see `ServerDropshipConstructFunction`).
#define SERVER_DROPSHIP_CONSTRUCT_ADDRESS 0x50c970
// Name given to the server dropships and landed dropships that the mod creates. It tells called
// dropships apart from the dropships that the game creates itself.
#define CALLED_DROPSHIP_NAME "gcsd dropship"

// Offsets in a node of a game linked list: the stored object and the next node. The first node
// pointer of the special object container is at `CONTAINER_FIRST_NODE`.
#define NODE_OBJECT 0
#define NODE_NEXT 4
#define CONTAINER_FIRST_NODE 0

// The game gives a dropship a collision radius of 60 m. While the mod places a called
// dropship, it halves this radius; with the full radius, called dropships could not land as
// close to each other.
#define GAME_DROPSHIP_RADIUS_METERS 60.0f
#define CALLED_DROPSHIP_RADIUS_FACTOR 0.5f
// Radius of the ground disc that a called dropship occupies. The disc of cliff cells under the
// ship, which the game and mod route searches go around, has the same radius.
#define CALLED_DROPSHIP_OBSTACLE_METERS \
    (GAME_DROPSHIP_RADIUS_METERS * CALLED_DROPSHIP_RADIUS_FACTOR)

// Offset of the owner client in a server squad; it is 0 for squads that no player controls.
#define SQUAD_CLIENT 0xa4
// Array of `SQUAD_SLOT_COUNT` server squad pointers in the game session; empty slots are null.
#define SESSION_SQUAD_SLOTS 0x30
#define SQUAD_SLOT_COUNT 200
// Largest distance at which an entity counts as standing on the spot of a called dropship
// (chosen).
#define SAME_SPOT_METERS 1.0f
// A squad that lost hit points or fired gets no member back and no heal for this time (chosen).
#define COMBAT_PAUSE_SECONDS 3.0
// Offset of the terrain class byte in an entity type, and the class of aircraft.
#define TYPE_TERRAIN_CLASS 0xb0
#define AIRCRAFT_TERRAIN_CLASS 4
// Distances from the center of a called dropship within which it reinforces and heals ground
// units and aircraft (chosen).
#define DROPSHIP_RANGE_METERS 80.0f
#define AIRCRAFT_RANGE_METERS 180.0f
// Offsets in the game interface: the player object, which holds the player's team byte at
// `PLAYER_TEAM`, and the linked list of the player's client squads.
#define INTERFACE_PLAYER 0x1b8
#define PLAYER_TEAM 0xd
#define INTERFACE_SQUAD_LIST 0x1a4
// Offset of the selected flag, a byte, in a client squad.
#define CLIENT_SQUAD_IS_SELECTED 0x34
// Game function that creates a server entity.
#define CREATE_ENTITY_ADDRESS 0x4f0bc0
// Squad id passed to `CREATE_ENTITY_ADDRESS` for an entity outside any squad.
#define NO_SQUAD_ID (-1)
// Game function that returns the ground height at a map point.
#define GROUND_HEIGHT_ADDRESS 0x4e5e60

// Offset of a `float` timer in the server dropship. The game dropship update counts it down
// from 10 s, then places the squads. For a called dropship, the mod does not count it down and
// writes these marks into it instead, to track the state that the server and client hooks
// share:
// - `TOUCHDOWN_MARK`: the client ship has landed; the server hook creates the landed dropship.
// - `STANDING_MARK`: the dropship stands on the ground.
// - `DESTROYED_MARK`: the dropship was destroyed; the client hook removes the ship.
// - `REMOVED_MARK`: the client ship is gone; the server hook removes the server dropship.
#define SERVER_DROPSHIP_TIMER 0x28
#define TOUCHDOWN_MARK 0.0f
#define STANDING_MARK (-1.0f)
#define DESTROYED_MARK (-2.0f)
#define REMOVED_MARK (-3.0f)

typedef int(THISCALL *AddSpecialObjectFunction)(void *container, void *special_object);
// Updates a special object; when it returns false, the container removes the object.
typedef bool(THISCALL *SpecialObjectUpdateFunction)(void *special_object);
// Game `SV_Session::Script_CreateEntity`. Scripts create units with `owner_client` 0 and
// `squad_id` -1. `weapon_data` is a weapon data record from WEAPONS.TXT, and may be null. A
// nonzero `is_sent` makes the game send the new entity to the clients.
typedef void *(THISCALL *CreateEntityFunction)(void *session, uint32_t owner_client, int squad_id,
                                               const void *type, const float *position,
                                               const uint8_t *team, const void *weapon_data,
                                               float direction, const void *name, int is_sent);
typedef float (*GroundHeightFunction)(float x, float y);
// Game server dropship constructor. `faction` picks the dropship model, with the same numbers
// as the `FACTION_*` values of sim.h. `team` is one byte, -1 for script dropships, and the
// upper bytes of its argument can hold anything. For a negative team, the constructor builds no
// collision object.
typedef void *(THISCALL *ServerDropshipConstructFunction)(void *dropship, const float *position,
                                                          float direction, int faction, int team,
                                                          const GameString *name, int flag,
                                                          int spawn_flag);

// `get_session_squads` returns the squad slot array of a server session, with
// `SQUAD_SLOT_COUNT` entries.
static inline void *const *get_session_squads(const void *session) {
    return get_field_address(session, SESSION_SQUAD_SLOTS);
}


// `is_same_spot` tells whether `point` lies within `SAME_SPOT_METERS` of `spot`.
static inline bool is_same_spot(V2 point, V2 spot) {
    return length_squared(sub(point, spot)) <= SAME_SPOT_METERS * SAME_SPOT_METERS;
}


// `is_aircraft_type` tells whether an entity type is an aircraft type.
static inline bool is_aircraft_type(const void *type) {
    return read_byte(type, TYPE_TERRAIN_CLASS) == AIRCRAFT_TERRAIN_CLASS;
}


// `get_unit_range_meters` returns the range of a called dropship for a server entity:
// `AIRCRAFT_RANGE_METERS` for aircraft, and `ground_range_meters` for all other units.
static inline float get_unit_range_meters(const void *entity, float ground_range_meters) {
    bool is_aircraft = is_aircraft_type(read_pointer(entity, ENTITY_TYPE));
    return is_aircraft ? AIRCRAFT_RANGE_METERS : ground_range_meters;
}


// `sum_hit_points` returns the hit points of all members of a server squad together. A drop
// between two updates means that the squad took damage.
static inline int sum_hit_points(const void *squad) {
    int member_count;
    void *const *members = get_members(squad, &member_count);
    int sum = 0;
    for (int member_index = 0; member_index < member_count; member_index++)
        sum += read_i16(members[member_index], ENTITY_HIT_POINTS);
    return sum;
}


// Offsets of the weapon object in a server entity, and of its `float` next fire time. Each shot
// sets the next fire time past the game clock (docs/game/aiming.md, "Fire and reload").
#define ENTITY_WEAPON 0x60
#define WEAPON_NEXT_FIRE_TIME 0x0c

// `sum_next_fire_times` returns the next fire times of all armed members of a server squad
// together. A rise between two updates means that a member fired.
static inline double sum_next_fire_times(const void *squad) {
    int member_count;
    void *const *members = get_members(squad, &member_count);
    double sum = 0;
    for (int member_index = 0; member_index < member_count; member_index++) {
        const void *weapon = read_pointer(members[member_index], ENTITY_WEAPON);
        if (weapon)
            sum += read_float(weapon, WEAPON_NEXT_FIRE_TIME);
    }
    return sum;
}


// `install_dropship_server_hooks` hooks the server dropship update and the entity death.
// Called dropships always heal nearby units, and `is_reinforcement_on` also turns on the return
// of lost squad members near them. Returns false if the dropship update hook fails; the
// dropship call cannot work then.
bool install_dropship_server_hooks(InstallHookFunction install_hook, bool is_reinforcement_on);

// `find_called_server_dropship` returns the server dropship with the special object `id`, or
// null if that object does not exist or is not a called dropship.
void *find_called_server_dropship(int id);

// `is_landed_dropship` tells whether an entity of `type` at `position` (a game position) is the
// landed dropship of a called dropship. It remembers only the last 32 landings.
bool is_landed_dropship(const void *type, const float *position);

// `install_dropship_visual_hook` hooks the client dropship visual update, which keeps called
// dropships on the ground and removes them once they are destroyed. Returns false if the hook
// fails.
bool install_dropship_visual_hook(InstallHookFunction install_hook);

// `reinforce_near_dropship` brings lost members back to player squads of `team` that stand
// idle, move, or search a route, and have a member near `center` (a game position). The server
// calls it on each update of a standing called dropship, and it adds at most one member per
// squad each time.
void reinforce_near_dropship(void *session, const float *center, uint8_t team);

// `heal_near_dropship` heals the damaged members of squads allied to `team` within range of
// `center` (a game position), and shows a heal ray to each healed unit. The server calls it
// on each update of a standing called dropship; it heals at most once per second.
void heal_near_dropship(void *session, const float *center, uint8_t team);

// `find_standing_dropship` finds the standing called dropship whose ground disc holds `point`.
// It writes the ship center and team and returns true, or returns false if there is none.
bool find_standing_dropship(V2 point, V2 *center, uint8_t *team);

// `find_landing_game_dropships` writes into `landing_points` the map positions (x, y) of the
// game dropships whose owner client is on `team`, those not called by the mod, from their drop
// order until their squads are on the ground. It writes at most `max_count` points and returns
// their count.
int find_landing_game_dropships(uint8_t team, V2 *landing_points, int max_count);

// `find_drop_zones` writes into `zone_points` the map positions (x, y) of the drop zones that the
// mission script added for `team` or for every team. It writes at most `max_count` points and
// returns their count, 0 without a server session.
int find_drop_zones(uint8_t team, V2 *zone_points, int max_count);

// `log_landing_test_container` logs the first objects of the special object container, with the
// owner client, timer, and position of each server dropship. TEMPORARY landing delay test; remove
// after the test.
void log_landing_test_container(void);

// `install_reinforcement_hook` hooks the client handler of squad member lists, which keeps the
// squad charges and selection when a member comes back. Returns false if the hook fails.
bool install_reinforcement_hook(InstallHookFunction install_hook);

// `install_building_model_hook` hooks the client model creation, which hides the building
// model of each landed dropship. Returns false if the hook fails.
bool install_building_model_hook(InstallHookFunction install_hook);

// `install_dropship_wreck_hook` hooks the client entity death, `CL_Session::EntityDeath`
// (0x4a3ea0), which keeps a destroyed called dropship from leaving a wreck. Every faction's
// landed dropship is a `building_cc_dropship` entity; without the hook, it would leave the
// Crayven dropship wreck. Returns false if the hook fails.
bool install_dropship_wreck_hook(InstallHookFunction install_hook);

// `is_called_dropship_under_cursor` tells whether the mouse cursor points at a called dropship:
// whether the entity under the cursor, which `game_interface` holds at offset 0x9e4, is a
// landed dropship.
bool is_called_dropship_under_cursor(const void *game_interface);

// `give_retreat_order` gives the selected squads of `game_interface` the game's guard order on
// the allied called dropship nearest to their center, on a fresh press of the R key. It builds
// the order into `order`, and does nothing without a selection or a called dropship.
void give_retreat_order(void *game_interface, void *order);

// `update_range_key_binding` moves the game's range key from R to T while `is_retreat_on` is
// set, which leaves R to the retreat order, and back to R once it is clear. A range key that is
// bound to another key stays as it is.
void update_range_key_binding(bool is_retreat_on);

// `install_dropship_guard_hooks` hooks the order builder and the squad move. A right click on a
// called dropship then gives the selected squads the game's guard order on it, and their guard
// moves stay out of the blocked 30 m disc under the ship. A failed hook is logged. Returns
// false if the order builder hook fails; the right click then stays a move, and the R key gives
// no retreat order.
bool install_dropship_guard_hooks(InstallHookFunction install_hook);

#endif
