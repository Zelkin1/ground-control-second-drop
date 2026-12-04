// This file adds reinforcement near a called dropship. While the dropship stands, player squads
// with a member in range get their lost members back, one at a time, while they stand idle,
// move, attack, or guard the ship. Each new member copies the type and weapon of the member in
// range, and appears on a free point next to the ship, on the side of that member. The formation
// bridge (mod/pathfinding/) starts each new unit stopped. After a member comes back, a squad
// that neither attacks nor guards therefore gets its current move order again. This order lays
// out every member in the formation, the new one included.
//
// Addresses are locations in the game executable, and offsets are byte positions inside game
// objects. A `*_STOLEN_BYTES` value is the length of the whole instructions that a hook
// overwrites at the start of the hooked function.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"
#include "dropship.h"

// Offsets in a server squad. `SQUAD_FILLED_COUNT` is the member count of the full squad.
// `SQUAD_STATE` holds the current squad activity; members come back in the idle, moving,
// attacking, guard, and route search states, and not in the others.
#define SQUAD_NAME 4
#define SQUAD_STATE 0x30
#define SQUAD_STATE_IDLE 0
#define SQUAD_STATE_MOVING 1
#define SQUAD_STATE_ATTACKING 3
#define SQUAD_STATE_GUARDING 12               // squad that guards a called dropship and stands
                                              // by it (docs/game/squads.md, "Guard order")
#define SQUAD_STATE_SEARCHING 13
#define SQUAD_FILLED_COUNT 0xac
// Current squad destination and facing, and the pending order fields that `Squad::OrderMove`
// (0x50ab30) fills. `SQUAD_PENDING_ORDER` holds the pending order type: 0 for none, 1 for a move.
#define SQUAD_DESTINATION_X 0x1c
#define SQUAD_DESTINATION_Y 0x24
#define SQUAD_FACING_X 0x94
#define SQUAD_FACING_Y 0x98
#define SQUAD_PENDING_ORDER 0x1f0
#define SQUAD_ORDER_DESTINATION_X 0x1f4
#define SQUAD_ORDER_DESTINATION_Y 0x1f8
#define SQUAD_ORDER_FACING_X 0x1fc
#define SQUAD_ORDER_FACING_Y 0x200
#define SQUAD_ORDER_IS_QUIET 0x250
#define NO_PENDING_ORDER 0
#define PENDING_MOVE_ORDER 1
// The first field of a server entity's weapon object (`ENTITY_WEAPON` in dropship.h, constructor
// 0x50b0f0) points to the weapon data record that `SV_Session::Script_CreateEntity` takes. These
// records are 0xa8 bytes long, one per weapon in WEAPONS.TXT, in a table at 0x69d768.
#define WEAPON_DATA_RECORD 0
// Offset of the category in an entity type, and its value for infantry on foot.
#define TYPE_CATEGORY 0x38
#define FOOT_CATEGORY 1

// Waiting time before a member comes back, for vehicles, infantry, and aircraft (TODO: confirm
// how the vehicle and infantry times were chosen; the aircraft time is a chosen value). A wait
// that has not been updated for `TIMER_RESET_SECONDS` starts over; this chosen time is longer
// than a server update, and without the reset, a squad that left the ship range and came back
// would get a head start. The wait pauses until the squad has neither taken damage nor fired for
// `COMBAT_PAUSE_SECONDS` (chosen). Shots land seconds apart, and a test of single updates would
// let the wait run between two hits.
#define MEMBER_INTERVAL_SECONDS 10.0
#define FOOT_MEMBER_INTERVAL_SECONDS 2.0
#define AIRCRAFT_MEMBER_INTERVAL_SECONDS 15.0
#define TIMER_RESET_SECONDS 1.0

// Game functions that add an entity to a squad, send an entity to the clients, and send the
// member ids of a squad to its client. `SQUAD_ID` is the 16-bit squad id in a server squad.
#define ADD_MEMBER_ADDRESS 0x504af0
#define SEND_ENTITY_ADDRESS 0x4f5690
#define NO_OWNER 0
#define SEND_MEMBER_IDS_ADDRESS 0x507c60
#define SQUAD_ID 0xa8

// Client handler of a squad member list, and offsets in the client squad. The charges block
// holds the special weapon charges (+0xc to +0x17) and the special equipment charges (+0x18
// to +0x27).
#define SET_CONTROLLED_ENTITIES_ADDRESS 0x4c66b0
#define SET_CONTROLLED_ENTITIES_STOLEN_BYTES 6
#define CLIENT_SQUAD_ID 2
#define CLIENT_SQUAD_CHARGES 0xc
#define CLIENT_SQUAD_CHARGES_SIZE 0x1c
// Game function that selects or deselects a client squad.
#define SET_SELECTED_ADDRESS 0x4c6870
// Member lists sent at the same time beyond this count are handled by the game alone.
#define MAX_PENDING_MEMBER_LISTS 32

// Chosen distances: new members appear at least `SHIP_GAP_METERS` outside the ship disc, at most
// `SPAWN_SEARCH_METERS` from the ship center, and `SPAWN_GAP_METERS` away from other squad
// members.
#define SHIP_GAP_METERS 10.0f
#define SPAWN_SEARCH_METERS 100.0f
#define SPAWN_GAP_METERS 1.0f

typedef int(THISCALL *AddMemberFunction)(void *squad, void *entity);
typedef void(THISCALL *SendEntityFunction)(void *session, void *entity);
typedef void(THISCALL *SendMemberIdsFunction)(void *squad, void *client);
typedef void(THISCALL *SetControlledEntitiesFunction)(void *client_squad, void *game_interface,
                                                      void *message, const void *team);
typedef void(THISCALL *SetSelectedFunction)(void *client_squad, int is_selected);

// Wait of one squad slot for its next returning member. Clock values are game clock times.
typedef struct {
    const void *squad;      // squad that the wait belongs to; a new squad in the slot restarts it
    double start_clock;     // start of the wait, moved later while the squad takes damage or fires
    double seen_clock;      // last update of the wait
    double combat_clock;    // last time the squad lost hit points or a member fired
    int hit_point_sum;      // squad hit points at the last update
    double fire_time_sum;   // sum of the member next fire times at the last update
} MemberWait;

// One wait per server squad slot, at the same index.
static MemberWait member_waits[SQUAD_SLOT_COUNT];
// Ids of squads whose next member list on the client comes from a returning member.
static uint16_t pending_member_lists[MAX_PENDING_MEMBER_LISTS];
static int pending_member_list_count;
static SetControlledEntitiesFunction original_set_controlled_entities;


// `get_entity_ground_point` returns the map point of a server entity.
static V2 get_entity_ground_point(const void *entity) {
    return v2(read_float(entity, ENTITY_X), read_float(entity, ENTITY_Y));
}


// `find_member_in_range` returns the first member of `squad` within the dropship range of
// `center`, or null if there is none. The heal and the range ring use the same range, and an
// aircraft member counts from farther away (`get_unit_range_meters` in dropship.h).
static const void *find_member_in_range(const void *squad, V2 center) {
    int member_count;
    void *const *members = get_members(squad, &member_count);
    for (int member_index = 0; member_index < member_count; member_index++) {
        const void *member = members[member_index];
        V2 offset = sub(get_entity_ground_point(member), center);
        float range_meters = get_unit_range_meters(member, DROPSHIP_RANGE_METERS);
        if (length_squared(offset) <= range_meters * range_meters)
            return member;
    }
    return NULL;
}


// `overlaps_member` tells whether a disc of `radius` at `point` would come closer than the
// spawn gap to any squad member on the ground. Aircraft and carried members take no ground room.
static bool overlaps_member(void *session, V2 point, float radius) {
    void *const *squads = get_session_squads(session);
    for (int slot_index = 0; slot_index < SQUAD_SLOT_COUNT; slot_index++) {
        if (!squads[slot_index])
            continue;
        int member_count;
        void *const *members = get_members(squads[slot_index], &member_count);
        for (int member_index = 0; member_index < member_count; member_index++) {
            const void *member = members[member_index];
            const void *type = read_pointer(member, ENTITY_TYPE);
            if (is_aircraft_type(type) || read_pointer(member, ENTITY_CARRIER))
                continue;
            float reach = radius + read_float(type, TYPE_RADIUS) + SPAWN_GAP_METERS;
            V2 offset = sub(get_entity_ground_point(member), point);
            if (length_squared(offset) < reach * reach)
                return true;
        }
    }
    return false;
}


// `find_free_point` searches rings around the ship for a point where a unit of `radius` fits,
// and writes the point and its angle seen from `center`. Returns false if no ring has room.
// On each ring, the tries start at `toward_angle` and alternate between both sides:
//
//          try 0                drawn for `toward_angle` = 0, with +x to the right and +y up;
//     try 2  |  try 1           angles grow from +y toward +x, and an angle `a` points
//         \  |  /               along (sin `a`, cos `a`)
//         center
//
static bool find_free_point(void *session, V2 center, float toward_angle, float radius,
                            int terrain_class, V2 *point, float *angle) {
    float spacing = 2 * radius + SPAWN_GAP_METERS;
    float first_ring_radius = CALLED_DROPSHIP_OBSTACLE_METERS + SHIP_GAP_METERS + radius;
    for (float ring_radius = first_ring_radius; ring_radius <= SPAWN_SEARCH_METERS;
         ring_radius += spacing) {
        // Neighbor tries on a ring lie one spacing apart along the arc, up to half a turn on
        // each side.
        float angle_step = spacing / ring_radius;
        int side_try_count = (int)(PI / angle_step);
        for (int try_index = 0; try_index <= 2 * side_try_count; try_index++) {
            int step_count = (try_index + 1) / 2;
            float side = try_index % 2 ? 1.0f : -1.0f;
            float try_angle = toward_angle + side * (float)step_count * angle_step;
            V2 try_direction = v2(sinf(try_angle), cosf(try_angle));
            V2 candidate = add(center, mul(try_direction, ring_radius));
            if (!is_circle_clear(candidate, radius + SPAWN_GAP_METERS, terrain_class))
                continue;
            if (overlaps_member(session, candidate, radius))
                continue;
            *point = candidate;
            *angle = try_angle;
            return true;
        }
    }
    return false;
}


// `add_member_at` creates a new member of `squad` with `type` and `weapon_data` on the ground at
// `point`, facing `direction`, and sends it to the clients.
static void add_member_at(void *session, void *squad, const void *type, const void *weapon_data,
                          V2 point, float direction) {
    float height = ((GroundHeightFunction)GROUND_HEIGHT_ADDRESS)(point.x, point.y);
    float position[3] = {point.x, height, point.y};
    const uint8_t *team = get_squad_team(squad);
    const void *name = get_field_address(squad, SQUAD_NAME);

    // The entity is created unsent and sent only after it joins the squad, as the game squad
    // fill makes its members.
    CreateEntityFunction create_entity = (CreateEntityFunction)CREATE_ENTITY_ADDRESS;
    void *entity = create_entity(session, NO_OWNER, NO_SQUAD_ID, type, position, team,
                                 weapon_data, direction, name, false);
    ((AddMemberFunction)ADD_MEMBER_ADDRESS)(squad, entity);
    ((SendEntityFunction)SEND_ENTITY_ADDRESS)(session, entity);
}


// `repeat_squad_order` gives `squad` its current move order again, also while it drives, which
// lays out every member in the formation. A squad that attacks or guards gets none. `note_squad_refilled`
// makes the formation bridge take this order as a new one, not as a repeat of the order the
// squad already follows.
static void repeat_squad_order(void *squad) {
    // A pending order, for example one the player gave in this frame, also lays out every
    // member, and writing over it would replace it.
    if (read_int(squad, SQUAD_PENDING_ORDER) != NO_PENDING_ORDER)
        return;
    // A move order would end the attack. TODO: confirm that the new member joins the attack.
    int squad_state = read_int(squad, SQUAD_STATE);
    if (squad_state == SQUAD_STATE_ATTACKING)
        return;
    // The guard update queues no order while the squad stands by the ship. After a repeated
    // move order, the squad would stop guarding once it reached the destination.
    if (squad_state == SQUAD_STATE_GUARDING)
        return;

    // The order is written as `Squad::OrderMove` (0x50ab30) writes it, which only stores these
    // fields. Calling the function would make the backward move hook on it (reverse_order.c)
    // read the reverse key now.
    // Every kind of move sets the current destination, and `Squad::Stop` sets it to the member
    // centroid. The order fields could still hold an older order after queued or direct moves.
    // A quiet order keeps the order queue.
    write_float(squad, SQUAD_ORDER_DESTINATION_X, read_float(squad, SQUAD_DESTINATION_X));
    write_float(squad, SQUAD_ORDER_DESTINATION_Y, read_float(squad, SQUAD_DESTINATION_Y));
    write_float(squad, SQUAD_ORDER_FACING_X, read_float(squad, SQUAD_FACING_X));
    write_float(squad, SQUAD_ORDER_FACING_Y, read_float(squad, SQUAD_FACING_Y));
    write_byte(squad, SQUAD_ORDER_IS_QUIET, 1);
    write_int(squad, SQUAD_PENDING_ORDER, PENDING_MOVE_ORDER);
    note_squad_refilled(squad);
}


// `bring_back_member` adds a copy of `member` to `squad` at a free point next to the ship
// around `center`, facing away from the ship. Returns false if no free point is found.
static bool bring_back_member(void *session, void *squad, const void *member, V2 center) {
    const void *type = read_pointer(member, ENTITY_TYPE);
    const void *weapon = read_pointer(member, ENTITY_WEAPON);
    const void *weapon_data = NULL;
    if (weapon)
        weapon_data = read_pointer(weapon, WEAPON_DATA_RECORD);

    // Search first on the side of the ship where `member` stands.
    float radius = read_float(type, TYPE_RADIUS);
    int terrain_class = read_byte(type, TYPE_TERRAIN_CLASS);
    V2 to_member = sub(get_entity_ground_point(member), center);
    float toward_angle = atan2f(to_member.x, to_member.y);
    V2 point;
    float angle;
    if (!find_free_point(session, center, toward_angle, radius, terrain_class, &point, &angle))
        return false;

    // The filled count is restored after the member joins. Adding a member raises it; the lost
    // count would otherwise not drop, and the squad would get new members without end.
    uint8_t filled_count = read_byte(squad, SQUAD_FILLED_COUNT);
    add_member_at(session, squad, type, weapon_data, point, angle);
    write_byte(squad, SQUAD_FILLED_COUNT, filled_count);

    // Note the squad before its member list goes out; the client hook then keeps the squad
    // charges and selection. A full list leaves the game handling unchanged.
    if (pending_member_list_count < MAX_PENDING_MEMBER_LISTS) {
        pending_member_lists[pending_member_list_count] = read_u16(squad, SQUAD_ID);
        pending_member_list_count++;
    }
    void *client = read_pointer(squad, SQUAD_CLIENT);
    ((SendMemberIdsFunction)SEND_MEMBER_IDS_ADDRESS)(squad, client);
    write_log("dropship reinforcement: 1 member back at (%.1f, %.1f)", point.x, point.y);
    repeat_squad_order(squad);
    return true;
}


// `take_pending_member_list` removes `squad_id` from the pending member lists, and tells
// whether it was there. The last entry fills the gap, since the order does not matter.
static bool take_pending_member_list(uint16_t squad_id) {
    for (int list_index = 0; list_index < pending_member_list_count; list_index++) {
        if (pending_member_lists[list_index] != squad_id)
            continue;
        pending_member_list_count--;
        pending_member_lists[list_index] = pending_member_lists[pending_member_list_count];
        return true;
    }
    return false;
}


// `hook_set_controlled_entities` runs the client handler of a squad member list. The game
// handler refills the squad charges with a new time and deselects the squad. For a list caused
// by a returning member, the hook keeps both; the server refills charges only for whole squads.
static void THISCALL hook_set_controlled_entities(void *client_squad, void *game_interface,
                                                  void *message, const void *team) {
    if (!take_pending_member_list(read_u16(client_squad, CLIENT_SQUAD_ID))) {
        original_set_controlled_entities(client_squad, game_interface, message, team);
        return;
    }

    // Save the charges and selection, run the game handler, then restore them.
    uint8_t charges[CLIENT_SQUAD_CHARGES_SIZE];
    uint8_t *squad_charges = get_field_address(client_squad, CLIENT_SQUAD_CHARGES);
    memcpy(charges, squad_charges, sizeof charges);
    bool is_selected = read_byte(client_squad, CLIENT_SQUAD_IS_SELECTED) != 0;
    original_set_controlled_entities(client_squad, game_interface, message, team);
    memcpy(squad_charges, charges, sizeof charges);
    if (is_selected)
        ((SetSelectedFunction)SET_SELECTED_ADDRESS)(client_squad, true);
}


bool install_reinforcement_hook(InstallHookFunction install_hook) {
    original_set_controlled_entities = install_hook(SET_CONTROLLED_ENTITIES_ADDRESS,
                                                    SET_CONTROLLED_ENTITIES_STOLEN_BYTES,
                                                    (const void *)hook_set_controlled_entities);
    return original_set_controlled_entities != NULL;
}


// `get_member_interval_seconds` returns the wait before the next member of a squad comes back,
// picked by the type of `member`: aircraft wait the longest, and infantry on foot the shortest.
static double get_member_interval_seconds(const void *member) {
    const void *type = read_pointer(member, ENTITY_TYPE);
    if (is_aircraft_type(type))
        return AIRCRAFT_MEMBER_INTERVAL_SECONDS;
    bool is_foot = read_int(type, TYPE_CATEGORY) == FOOT_CATEGORY;
    return is_foot ? FOOT_MEMBER_INTERVAL_SECONDS : MEMBER_INTERVAL_SECONDS;
}


// `update_member_wait` updates the wait of the squad in `slot_index` at game time `clock`,
// and tells whether the wait is over. Its length depends on the type of `member`
// (`get_member_interval_seconds`).
static bool update_member_wait(int slot_index, const void *squad, const void *member,
                               double clock) {
    MemberWait *wait = &member_waits[slot_index];
    int hit_point_sum = sum_hit_points(squad);
    double fire_time_sum = sum_next_fire_times(squad);

    // A wait restarts for a new squad in the slot, or after updates stopped, for example while
    // the squad was out of range or busy. A new wait starts without a pause for damage.
    bool is_new_wait = wait->squad != squad || clock - wait->seen_clock > TIMER_RESET_SECONDS;
    if (is_new_wait) {
        wait->squad = squad;
        wait->start_clock = clock;
        wait->seen_clock = clock;
        wait->combat_clock = clock - COMBAT_PAUSE_SECONDS;
        wait->hit_point_sum = hit_point_sum;
        wait->fire_time_sum = fire_time_sum;
    }

    // Lost hit points and member shots pause the wait: moving its start by the time since the
    // last update leaves the waited time unchanged.
    if (hit_point_sum < wait->hit_point_sum || fire_time_sum > wait->fire_time_sum)
        wait->combat_clock = clock;
    wait->hit_point_sum = hit_point_sum;
    wait->fire_time_sum = fire_time_sum;
    if (clock - wait->combat_clock < COMBAT_PAUSE_SECONDS)
        wait->start_clock += clock - wait->seen_clock;
    wait->seen_clock = clock;

    return clock - wait->start_clock >= get_member_interval_seconds(member);
}


// `is_reinforcing_state` tells whether a squad in `squad_state` can get members back: while it
// stands idle, moves, searches a route, attacks, or guards the dropship. A squad that does anything else gets none.
static bool is_reinforcing_state(int squad_state) {
    bool is_driving = squad_state == SQUAD_STATE_MOVING || squad_state == SQUAD_STATE_SEARCHING;
    bool is_idle_or_attacking =
        squad_state == SQUAD_STATE_IDLE || squad_state == SQUAD_STATE_ATTACKING;
    bool is_guarding = squad_state == SQUAD_STATE_GUARDING;
    return is_idle_or_attacking || is_driving || is_guarding;
}


void reinforce_near_dropship(void *session, const float *center, uint8_t team) {
    V2 center_point = v2(center[0], center[2]);
    double clock = get_game_clock();
    void *const *squads = get_session_squads(session);
    for (int slot_index = 0; slot_index < SQUAD_SLOT_COUNT; slot_index++) {
        // Only player squads of the dropship team qualify, in the states that
        // `is_reinforcing_state` accepts.
        void *squad = squads[slot_index];
        if (!squad || read_byte(squad, SQUAD_TEAM) != team || !read_pointer(squad, SQUAD_CLIENT))
            continue;
        if (!is_reinforcing_state(read_int(squad, SQUAD_STATE)))
            continue;

        // A squad with no member left has none to copy, and a full squad needs none.
        int member_count;
        get_members(squad, &member_count);
        int lost_count = read_byte(squad, SQUAD_FILLED_COUNT) - member_count;
        if (member_count == 0 || lost_count <= 0)
            continue;

        // After a member comes back, the next wait starts. If no free point is found, the wait
        // stays over, and the next update tries again.
        const void *member = find_member_in_range(squad, center_point);
        if (!member)
            continue;
        bool is_wait_over = update_member_wait(slot_index, squad, member, clock);
        if (!is_wait_over)
            continue;
        if (bring_back_member(session, squad, member, center_point))
            member_waits[slot_index].start_clock = clock;
    }
}
