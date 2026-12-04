// This file adds a guard order on called dropships, as part of the dropship call. A right click
// on a called dropship would give a move to the blocked ground under the ship, and the game
// drops such a move. The order builder hook here turns that click into the game's guard order on
// the dropship, and the squad move hook keeps the guard points of small squads off the blocked
// ground. The retreat key (R) gives the selected squads the same guard order on the called
// dropship nearest to them.
// docs/game/squads.md, section "Guard order", and docs/game/interface.md describe the game
// functions.
//
// Addresses are locations in gc.exe, and offsets are byte positions inside game objects. A
// `*_STOLEN_BYTES` value is the length of the whole instructions that a hook overwrites at the
// start of the hooked function.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <windows.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"
#include "dropship.h"

// Game order builder, and the view mouse handler, which calls it for a click in the 3D view.
// A return address between the handler start and end marks a call from that handler.
#define ORDER_BUILDER_ADDRESS 0x4b6f90
#define ORDER_BUILDER_STOLEN_BYTES 7
#define VIEW_MOUSE_HANDLER_START 0x4d09f0
#define VIEW_MOUSE_HANDLER_END 0x4d0f70
#define INTERFACE_CURSOR_ENTITY 0x9e4          // game interface: 16-bit id of the cursor entity
#define NO_ENTITY 600                          // entity id of an order or cursor without entity
// Client entity table, an array of pointers indexed by entity id, and the offsets of the
// entity type and of the position that the client shows, x, height, y floats.
#define CLIENT_ENTITY_TABLE_ADDRESS 0x6e6320
#define CLIENT_ENTITY_TYPE 4
#define CLIENT_ENTITY_SHOWN_POSITION 0x44

// Game `Squad::MoveTo`, and the guard update, which calls it to send a guarding squad to a
// random point near the guarded entity. The guarded entity is at `SQUAD_GUARDED_ENTITY` in the
// server squad.
#define SQUAD_MOVE_ADDRESS 0x504df0
#define SQUAD_MOVE_STOLEN_BYTES 6
#define GUARD_UPDATE_START 0x50a270
#define GUARD_UPDATE_END 0x50a5a0
#define SQUAD_GUARDED_ENTITY 0x1e0
// Smallest distance of a guard point from a called dropship center: the blocked disc plus a
// chosen margin, which leaves room for the formation around the point.
#define GUARD_MARGIN_METERS 15.0f
#define MIN_GUARD_DISTANCE_METERS (CALLED_DROPSHIP_OBSTACLE_METERS + GUARD_MARGIN_METERS)
// Below this distance from the center, a guard point has no usable direction away from it.
#define SAME_POINT_METERS 0.01f

// Game keyboard arrays, one byte per DirectInput key code: the key states of this frame and of
// the last frame, and the key events. The game key handlers skip all keys while the int at
// `KEY_BLOCK_ADDRESS` is set (TODO: confirm: chat text input).
#define KEY_STATES_ADDRESS 0x69bebc
#define LAST_KEY_STATES_ADDRESS 0x69bd98
#define KEY_EVENTS_ADDRESS 0x69bc74
#define KEY_BLOCK_ADDRESS 0x69bfe0
// The retreat key is R. The game range key, which shows the ranges of the unit under the cursor
// while held, is also R by default, and moves to T while the retreat key is on. The game reads
// the range key from its binding table, where its default binding function writes R (at
// 0x427adc). No other game binding uses T.
#define RETREAT_KEY_CODE 0x13                 // DirectInput code of R
#define RANGE_KEY_BINDING_ADDRESS 0x6a7fc2    // 16-bit key code of the range key
#define GAME_RANGE_KEY_CODE 0x13              // DirectInput code of R
#define MOVED_RANGE_KEY_CODE 0x14             // DirectInput code of T
// The order builder gives a boarding order instead of the guard order while the cursor shape is
// the APC shape (docs/game/interface.md, "Selection"). Shape 12 is `mouseguard`.
#define INTERFACE_CURSOR_SHAPE 4              // int cursor shape, in the input object at `+4`
#define CURSOR_SHAPE_GUARD 12
#define CLIENT_ENTITY_TEAM 0x21               // team byte of a client entity
// A client squad points to a vector of its 16-bit member entity ids.
#define CLIENT_SQUAD_ENTITY_IDS 0x2c

typedef void(THISCALL *OrderBuilderFunction)(void *game_interface, uint32_t entity_id,
                                             void *order);
typedef uint32_t(THISCALL *SquadMoveFunction)(void *squad, const float *point,
                                              int is_queue_cleared, float facing_x,
                                              float facing_y, uint32_t flag);

static OrderBuilderFunction original_order_builder;
static SquadMoveFunction original_squad_move;
// Set while the range key is on T because `update_range_key_binding` moved it there.
static bool is_range_key_moved;


// `find_client_entity` returns the client entity with `entity_id`, or NULL for an id outside
// the table or a free table slot.
static const void *find_client_entity(int entity_id) {
    if (entity_id < 0 || entity_id >= NO_ENTITY)
        return NULL;
    const void *const *table = (const void *const *)CLIENT_ENTITY_TABLE_ADDRESS;
    return table[entity_id];
}


// `is_called_dropship_under_cursor` tells whether the cursor of `game_interface` points at a
// called dropship: whether the cursor entity is a landed dropship.
bool is_called_dropship_under_cursor(const void *game_interface) {
    const void *entity = find_client_entity(read_u16(game_interface, INTERFACE_CURSOR_ENTITY));
    if (!entity)
        return false;
    const void *type = read_pointer(entity, CLIENT_ENTITY_TYPE);
    const float *position = get_field_address(entity, CLIENT_ENTITY_SHOWN_POSITION);
    return is_landed_dropship(type, position);
}


// `hook_order_builder` passes the landed dropship under the cursor to the order builder, for a
// click in the 3D view that gives no entity while the cursor is over a called dropship. For a
// friendly entity, the order builder then makes the game's guard order (type 0x19).
//
// The view mouse handler passes the cursor entity only for a non-ally or a type with a mover
// type, which is 0 for buildings such as the landed dropship. Without the hook, the click would
// give a move to the ground under the ship, which the game drops on the blocked cells there.
static void THISCALL hook_order_builder(void *game_interface, uint32_t entity_id, void *order) {
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    bool is_view_click = caller >= VIEW_MOUSE_HANDLER_START && caller < VIEW_MOUSE_HANDLER_END;
    // The entity id fills the low 16 bits of `entity_id`.
    bool is_ground_order = (uint16_t)entity_id == NO_ENTITY;
    if (is_view_click && is_ground_order && is_called_dropship_under_cursor(game_interface)) {
        entity_id = read_u16(game_interface, INTERFACE_CURSOR_ENTITY);
        write_log("dropship guard: the selected squads guard the called dropship");
    }
    original_order_builder(game_interface, entity_id, order);
}


// `is_retreat_key_pressed` tells whether R was pressed in this frame, by the same test as the
// game key handlers: a key held now but not in the last frame, or a key event.
static bool is_retreat_key_pressed(void) {
    if (*(const int *)KEY_BLOCK_ADDRESS != 0)
        return false;
    const uint8_t *key_states = (const uint8_t *)KEY_STATES_ADDRESS;
    const uint8_t *last_key_states = (const uint8_t *)LAST_KEY_STATES_ADDRESS;
    const uint8_t *key_events = (const uint8_t *)KEY_EVENTS_ADDRESS;
    bool is_fresh_press = key_states[RETREAT_KEY_CODE] && !last_key_states[RETREAT_KEY_CODE];
    return is_fresh_press || key_events[RETREAT_KEY_CODE];
}


// `find_selection_center` writes to `center` the mean map position of the members of the
// selected squads that the client entity table holds. It returns false when there is none.
static bool find_selection_center(const void *game_interface, V2 *center) {
    V2 sum = v2(0, 0);
    int entity_count = 0;
    const void *node = read_pointer(game_interface, INTERFACE_SQUAD_LIST);
    while (node) {
        const void *client_squad = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        if (!read_byte(client_squad, CLIENT_SQUAD_IS_SELECTED))
            continue;
        const void *ids = read_pointer(client_squad, CLIENT_SQUAD_ENTITY_IDS);
        const uint16_t *id = read_pointer(ids, VECTOR_BEGIN);
        const uint16_t *end = read_pointer(ids, VECTOR_END);
        for (; id != end; id++) {
            const void *entity = find_client_entity(*id);
            if (!entity)
                continue;
            const float *position = get_field_address(entity, CLIENT_ENTITY_SHOWN_POSITION);
            sum = add(sum, v2(position[0], position[2]));
            entity_count++;
        }
    }
    if (entity_count == 0)
        return false;
    *center = mul(sum, 1.0f / (float)entity_count);
    return true;
}


// `find_nearest_called_dropship` returns the entity id of the landed dropship of an allied team
// that is nearest to the map `point`, or `NO_ENTITY` when there is none.
static int find_nearest_called_dropship(const void *game_interface, V2 point) {
    const void *player = read_pointer(game_interface, INTERFACE_PLAYER);
    const void *player_team = get_field_address(player, PLAYER_TEAM);
    IsAlliedTeamFunction is_allied_team = (IsAlliedTeamFunction)IS_ALLIED_TEAM_ADDRESS;
    int nearest_id = NO_ENTITY;
    float nearest_distance_squared = 0;
    for (int entity_id = 0; entity_id < NO_ENTITY; entity_id++) {
        const void *entity = find_client_entity(entity_id);
        if (!entity)
            continue;
        const void *type = read_pointer(entity, CLIENT_ENTITY_TYPE);
        const float *position = get_field_address(entity, CLIENT_ENTITY_SHOWN_POSITION);
        if (!is_landed_dropship(type, position))
            continue;
        if (!is_allied_team(get_field_address(entity, CLIENT_ENTITY_TEAM), player_team))
            continue;
        V2 offset = sub(v2(position[0], position[2]), point);
        float distance_squared = length_squared(offset);
        if (nearest_id == NO_ENTITY || distance_squared < nearest_distance_squared) {
            nearest_id = entity_id;
            nearest_distance_squared = distance_squared;
        }
    }
    return nearest_id;
}


// `update_range_key_binding` moves the game range key from R to T while `is_retreat_on` is set,
// and back to R when it is cleared. It moves only a range key on R, and moves back only a key
// that it moved and that is still on T; otherwise, it would undo a key that the player bound.
void update_range_key_binding(bool is_retreat_on) {
    uint16_t *binding = (uint16_t *)RANGE_KEY_BINDING_ADDRESS;
    if (is_retreat_on && *binding == GAME_RANGE_KEY_CODE) {
        *binding = MOVED_RANGE_KEY_CODE;
        is_range_key_moved = true;
        write_log("dropship retreat: the game range key moved from R to T");
    } else if (!is_retreat_on && is_range_key_moved && *binding == MOVED_RANGE_KEY_CODE) {
        *binding = GAME_RANGE_KEY_CODE;
        is_range_key_moved = false;
        write_log("dropship retreat: the game range key back on R");
    }
}


// `give_retreat_order` fills `order` with the game's guard order on the called dropship nearest
// to the selected squads when R was pressed in this frame. It leaves `order` unchanged without
// a press, a selected squad member, or a called dropship.
void give_retreat_order(void *game_interface, void *order) {
    if (!original_order_builder || !is_retreat_key_pressed())
        return;
    V2 center;
    if (!find_selection_center(game_interface, &center))
        return;
    int dropship_id = find_nearest_called_dropship(game_interface, center);
    if (dropship_id == NO_ENTITY) {
        write_log("dropship retreat: no called dropship");
        return;
    }

    // The order builder reads the cursor shape, which the guard shape replaces during the call.
    // Under the APC shape, it would give a boarding order instead.
    int *cursor_shape = get_field_address(game_interface, INTERFACE_CURSOR_SHAPE);
    int game_cursor_shape = *cursor_shape;
    *cursor_shape = CURSOR_SHAPE_GUARD;
    original_order_builder(game_interface, (uint32_t)dropship_id, order);
    *cursor_shape = game_cursor_shape;
    write_log("dropship retreat: the selected squads guard the called dropship %d", dropship_id);
}


// `push_out_of_dropship_disc` moves a guard `point` that lies closer than
// `MIN_GUARD_DISTANCE_METERS` to the dropship `center` out to that distance, in the same
// direction from the center. Both are game positions: x, height, y floats.
//
// The guard update sends a guarding squad to a random point at (45 m + 5 m per member) * 0.5
// from the guarded entity. For squads of 1 or 2 members, that point can lie inside the 30 m disc
// of cliff cells under a called dropship, and the move to it would fail.
static void push_out_of_dropship_disc(float *point, const float *center) {
    V2 offset = sub(v2(point[0], point[2]), v2(center[0], center[2]));
    float distance = len(offset);
    if (distance >= MIN_GUARD_DISTANCE_METERS)
        return;
    // A point on the center gets an arbitrary direction, along x.
    V2 direction = distance > SAME_POINT_METERS ? mul(offset, 1 / distance) : v2(1, 0);
    point[0] = center[0] + direction.x * MIN_GUARD_DISTANCE_METERS;
    point[2] = center[2] + direction.y * MIN_GUARD_DISTANCE_METERS;
}


// `hook_squad_move` replaces `Squad::MoveTo`. For a move from the guard update of a squad that
// guards a called dropship, it pushes the target point out of the blocked disc under the ship;
// it passes all other moves on unchanged.
static uint32_t THISCALL hook_squad_move(void *squad, const float *point, int is_queue_cleared,
                                         float facing_x, float facing_y, uint32_t flag) {
    // The guarded entity is read only for moves from the guard update. TODO: confirm whether
    // the field holds a valid pointer in other squad states.
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    bool is_guard_move = caller >= GUARD_UPDATE_START && caller < GUARD_UPDATE_END;
    const void *guarded = is_guard_move ? read_pointer(squad, SQUAD_GUARDED_ENTITY) : NULL;
    if (!guarded)
        return original_squad_move(squad, point, is_queue_cleared, facing_x, facing_y, flag);
    const float *center = get_field_address(guarded, ENTITY_X);
    if (!is_landed_dropship(read_pointer(guarded, ENTITY_TYPE), center))
        return original_squad_move(squad, point, is_queue_cleared, facing_x, facing_y, flag);

    // `point` is read-only; the pushed point is a copy.
    float moved_point[3] = {point[0], point[1], point[2]};
    push_out_of_dropship_disc(moved_point, center);
    return original_squad_move(squad, moved_point, is_queue_cleared, facing_x, facing_y, flag);
}


// `install_dropship_guard_hooks` hooks the order builder, then `Squad::MoveTo`. The squad move
// hook only serves guard orders on called dropships, and is skipped if the order builder hook
// fails. The result tells whether a right click can give the guard order.
bool install_dropship_guard_hooks(InstallHookFunction install_hook) {
    original_order_builder = install_hook(ORDER_BUILDER_ADDRESS, ORDER_BUILDER_STOLEN_BYTES,
                                          (const void *)hook_order_builder);
    if (!original_order_builder) {
        write_log("hook of the order builder failed: a move click on a called dropship stays a "
                  "move");
        return false;
    }
    original_squad_move = install_hook(SQUAD_MOVE_ADDRESS, SQUAD_MOVE_STOLEN_BYTES,
                                       (const void *)hook_squad_move);
    if (!original_squad_move)
        write_log("hook of the squad move failed: small squads guarding a called dropship may "
                  "not move");
    return true;
}
