// Guard order on called dropships, part of the dropship call. A right click on a called
// dropship would give a move to the blocked ground under the ship, which the game drops. The
// order builder hook here turns that click into the game's guard order on the dropship, and the
// squad move hook keeps the guard points of small squads off the blocked ground.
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

typedef void(THISCALL *OrderBuilderFunction)(void *game_interface, uint32_t entity_id,
                                             void *order);
typedef uint32_t(THISCALL *SquadMoveFunction)(void *squad, const float *point,
                                              int is_queue_cleared, float facing_x,
                                              float facing_y, uint32_t flag);

static OrderBuilderFunction original_order_builder;
static SquadMoveFunction original_squad_move;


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
