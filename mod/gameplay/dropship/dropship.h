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

#include "core_api.h"
#include "gc_application.h"
#include "gc_dropships.h"
#include "gc_entities.h"
#include "gc_interface.h"
#include "gc_path_search.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "pathfinding.h"
#include "settings.h"

// Offset of the 16-bit id that the game gives each special object, such as a server dropship.
// The client dropship visual carries the same id at the same offset.
#define SPECIAL_OBJECT_ID 4
// The special object container (`SPECIAL_OBJECT_CONTAINER_ADDRESS`) is a global linked list of
// the server special objects, and the game adder (`ADD_SPECIAL_OBJECT_ADDRESS`) adds an object to
// it and returns the object id. The container sends new objects to the clients and owns them from
// then on. Its first node pointer is at `CONTAINER_FIRST_NODE`, and each node holds its object at
// `NODE_OBJECT` and the next node at `NODE_NEXT`. The mod names the server dropships and landed
// dropships that it creates `CALLED_DROPSHIP_NAME`; the name tells them apart from the dropships
// that the game creates itself.

// The game gives a dropship a collision radius of 60 m. While the mod places a called
// dropship, it halves this radius; with the full radius, called dropships could not land as
// close to each other.
#define GAME_DROPSHIP_RADIUS_METERS 60.0f
#define CALLED_DROPSHIP_RADIUS_FACTOR 0.5f
// Radius of the ground disc that a called dropship occupies. The disc of cliff cells under the
// ship has the same radius, and the game and mod route searches go around it.
#define CALLED_DROPSHIP_OBSTACLE_METERS \
    (GAME_DROPSHIP_RADIUS_METERS * CALLED_DROPSHIP_RADIUS_FACTOR)

// Array of `SQUAD_SLOT_COUNT` server squad pointers in the game session; empty slots are null.
#define SESSION_SQUAD_SLOTS 0x30
#define SQUAD_SLOT_COUNT 200
// An entity within this distance counts as standing on the spot of a called dropship (chosen).
#define SAME_SPOT_METERS 1.0f
// A squad that lost hit points or fired gets no member back and no heal for this time (chosen).
#define COMBAT_PAUSE_SECONDS 3.0
// Terrain class of aircraft, in the entity type byte at `TYPE_TERRAIN_CLASS`.
#define AIRCRAFT_TERRAIN_CLASS 4
// A called dropship reinforces and heals ground units and aircraft within these distances from
// its center (chosen).
#define DROPSHIP_RANGE_METERS 80.0f
#define AIRCRAFT_RANGE_METERS 180.0f
// Squad id passed to the game entity creator (`CREATE_ENTITY_ADDRESS`) for an entity outside any
// squad.
#define NO_SQUAD_ID (-1)

// The server dropship holds a `float` timer at `SERVER_DROPSHIP_TIMER`. The game dropship update
// counts it down from 10 s, then places the squads. For a called dropship, the mod does not count
// it down and writes these marks into it instead, to track the state that the server and client
// hooks share:
// - `TOUCHDOWN_MARK`: the client ship has landed; the server hook creates the landed dropship.
// - `STANDING_MARK`: the dropship stands on the ground.
// - `DESTROYED_MARK`: the dropship was destroyed; the client hook removes the ship.
// - `REMOVED_MARK`: the client ship is gone; the server hook removes the server dropship.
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

// `dropship_get_session_squads` returns the squad slot array of a server session, with
// `SQUAD_SLOT_COUNT` entries.
static inline void *const *dropship_get_session_squads(const void *session) {
    return gc_get_pointer_array(session, SESSION_SQUAD_SLOTS);
}


// `dropship_is_same_spot` tells whether `point` lies within `SAME_SPOT_METERS` of `spot`.
static inline bool dropship_is_same_spot(V2 point, V2 spot) {
    return length_squared(sub(point, spot)) <= SAME_SPOT_METERS * SAME_SPOT_METERS;
}


// `dropship_is_aircraft_type` tells whether an entity type is an aircraft type.
static inline bool dropship_is_aircraft_type(const void *type) {
    return gc_read_byte(type, TYPE_TERRAIN_CLASS) == AIRCRAFT_TERRAIN_CLASS;
}


// `dropship_get_unit_range_meters` returns the range of a called dropship for a server entity:
// `AIRCRAFT_RANGE_METERS` for aircraft, and `ground_range_meters` for all other units.
static inline float dropship_get_unit_range_meters(const void *entity, float ground_range_meters) {
    bool is_aircraft = dropship_is_aircraft_type(gc_read_pointer(entity, ENTITY_TYPE));
    return is_aircraft ? AIRCRAFT_RANGE_METERS : ground_range_meters;
}


// `dropship_sum_hit_points` returns the hit points of all members of a server squad together. A
// drop between two updates means that the squad took damage.
static inline int dropship_sum_hit_points(const void *squad) {
    int member_count;
    void *const *members = gc_get_members(squad, &member_count);
    int sum = 0;
    for (int member_index = 0; member_index < member_count; member_index++)
        sum += gc_read_i16(members[member_index], ENTITY_HIT_POINTS);
    return sum;
}


// Offsets of the weapon object in a server entity, and of its `float` next fire time. Each shot
// sets the next fire time past the game clock (docs/game/aiming.md, "Fire and reload").
#define ENTITY_WEAPON 0x60
#define WEAPON_NEXT_FIRE_TIME 0x0c

// `dropship_sum_next_fire_times` returns the next fire times of all armed members of a server
// squad together. A rise between two updates means that a member fired.
static inline double dropship_sum_next_fire_times(const void *squad) {
    int member_count;
    void *const *members = gc_get_members(squad, &member_count);
    double sum = 0;
    for (int member_index = 0; member_index < member_count; member_index++) {
        const void *weapon = gc_read_pointer(members[member_index], ENTITY_WEAPON);
        if (weapon)
            sum += gc_read_float(weapon, WEAPON_NEXT_FIRE_TIME);
    }
    return sum;
}


// `dropship_install_server_hooks` hooks the server dropship update and the entity death.
// Called dropships always heal nearby units, and `is_reinforcement_on` also turns on the return
// of lost squad members near them. Returns false if the dropship update hook fails; the
// dropship call cannot work then.
bool dropship_install_server_hooks(InstallHookFunction install_hook, bool is_reinforcement_on);

// `dropship_find_called_server_ship` returns the server dropship with the special object `id`, or
// null if that object does not exist or is not a called dropship.
void *dropship_find_called_server_ship(int id);

// `dropship_is_landed` tells whether an entity of `type` at `position` (a game position) is the
// landed dropship of a called dropship. It remembers only the last 32 landings.
bool dropship_is_landed(const void *type, const float *position);

// `dropship_install_visual_hook` hooks the client dropship visual update. The hook keeps called
// dropships on the ground and removes them once they are destroyed. It also notes the downwash of
// each landing or departing ship for the grass and trees, scaled by the `dropship_downwash`
// setting in `config`. The hook keeps reading `config`. Returns false if the hook fails.
bool dropship_install_visual_hook(InstallHookFunction install_hook, const ModConfig *config);

// `dropship_reinforce_near` brings lost members back to player squads of `team` that stand
// idle, move, or search a route, and have a member near `center` (a game position). The server
// calls it on each update of a standing called dropship, and it adds at most one member per
// squad each time.
void dropship_reinforce_near(void *session, const float *center, uint8_t team);

// `dropship_heal_near` heals the damaged members of squads allied to `team` within range of
// `center` (a game position), and shows a heal ray to each healed unit. The server calls it
// on each update of a standing called dropship; it heals at most once per second.
void dropship_heal_near(void *session, const float *center, uint8_t team);

// `dropship_find_standing` finds the standing called dropship with `point` in its ground disc.
// It writes the ship center and team and returns true, or returns false if there is none.
bool dropship_find_standing(V2 point, V2 *center, uint8_t *team);

// `dropship_install_reinforcement_hook` hooks the client handler of squad member lists. The hook
// keeps the squad charges and selection when a member comes back. Returns false if the hook fails.
bool dropship_install_reinforcement_hook(InstallHookFunction install_hook);

// `dropship_install_building_model_hook` hooks the client model creation to hide the building
// model of each landed dropship. Returns false if the hook fails.
bool dropship_install_building_model_hook(InstallHookFunction install_hook);

// `dropship_install_wreck_hook` hooks the client entity death, `CL_Session::EntityDeath`
// (0x4a3ea0), to keep a destroyed called dropship from leaving a wreck. Every faction's
// landed dropship is a `building_cc_dropship` entity; without the hook, it would leave the
// Crayven dropship wreck. Returns false if the hook fails.
bool dropship_install_wreck_hook(InstallHookFunction install_hook);

// `dropship_is_called_under_cursor` tells whether the mouse cursor points at a called dropship:
// whether the entity under the cursor is a landed dropship. `game_interface` holds that entity
// at offset 0x9e4.
bool dropship_is_called_under_cursor(const void *game_interface);

// `dropship_give_retreat_order` gives the selected squads of `game_interface` the game's guard
// order on the allied called dropship nearest to their center, on a fresh press of the R key. It
// builds the order into `order`, and does nothing without a selection or a called dropship.
void dropship_give_retreat_order(void *game_interface, void *order);

// `dropship_update_range_key_binding` moves the game's range key from R to T while `is_retreat_on`
// is set, and leaves R to the retreat order. It moves the key back to R once the flag is clear. A
// range key that is bound to another key stays as it is.
void dropship_update_range_key_binding(bool is_retreat_on);

// `dropship_install_guard_hooks` hooks the order builder and the squad move. A right click on a
// called dropship then gives the selected squads the game's guard order on it, and their guard
// moves stay out of the blocked 30 m disc under the ship. A failed hook is logged. Returns
// false if the order builder hook fails; the right click then stays a move, and the R key gives
// no retreat order.
bool dropship_install_guard_hooks(InstallHookFunction install_hook);

#endif
