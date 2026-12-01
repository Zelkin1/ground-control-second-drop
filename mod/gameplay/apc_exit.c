// APC exit side: infantry that leaves an APC on a move or attack order exits toward the move
// destination or the attack target, instead of at the back of the APC. The game unload tries up
// to 4 exit directions, 90 degrees apart, starting behind the APC. A hook on it turns these
// directions to +45, -45, -135, and +135 degrees from the direction to the target, in that
// order (seen from above, x right, y up):
//
//                target
//       1          ^          2
//         \        |        /
//                 APC
//         /                 \
//       4                     3
//
// Other orders keep the game's back exit. docs/game/entities.md, section "APC boarding",
// describes the game unload.
//
// Addresses are locations in gc.exe, and offsets are byte positions inside game objects. A
// `*_STOLEN_BYTES` value is the length of the whole instructions that a hook overwrites at the
// start of the hooked function.

#include "mod.h"
#include "game_entity.h"
#include "sim.h"

// Game unload (thiscall: squad; returns 1 when the members left), which starts with
// `mov eax, fs:[0]`, and the attack order (thiscall: squad, target entity, clear-queue byte),
// which starts with `push ebp; push esi; mov esi, ecx; push edi`.
#define UNLOAD_SQUAD_ADDRESS 0x5063a0
#define UNLOAD_SQUAD_STOLEN_BYTES 6
#define ATTACK_ORDER_ADDRESS 0x5056d0
#define ATTACK_ORDER_STOLEN_BYTES 5
// Return addresses of the unload calls on the move-order path of `Squad::ProcessOrder`
// (0x50ac20), and in the attack order.
#define MOVE_ORDER_UNLOAD_RETURN 0x50ace8
#define ATTACK_ORDER_UNLOAD_RETURN 0x5056ea
// Offsets of the move destination in a squad, and of the heading, a unit vector, in a mover.
#define SQUAD_ORDER_DESTINATION_X 0x1f4
#define SQUAD_ORDER_DESTINATION_Y 0x1f8
#define MOVER_HEADING_X 0x18
#define MOVER_HEADING_Y 0x1c
// Square of 1 cm, in square meters (chosen); a closer target gives no stable direction.
#define MIN_TARGET_DISTANCE_SQUARED 0.0001f
#define COS_45_DEGREES 0.70710678f              // equal to sin 45 degrees

typedef bool(THISCALL *UnloadSquadFunction)(void *squad);
typedef bool(THISCALL *AttackOrderFunction)(void *squad, void *target, int is_queue_cleared);

static UnloadSquadFunction original_unload_squad;
static AttackOrderFunction original_attack_order;
// Target entity of the attack order that runs, or NULL outside of it. The unload gets only the
// squad, and the attack order hook records the target for it.
static const void *attack_target;


// `get_entity_point` returns the map position of a server entity, without its height.
static V2 get_entity_point(const void *entity) {
    return v2(read_float(entity, ENTITY_X), read_float(entity, ENTITY_Y));
}


// `find_carrier` returns the APC that carries `squad`, or NULL. Like the game unload, it takes
// the carrier of the first member in member-list order that rides in one.
static void *find_carrier(const void *squad) {
    int member_count;
    void **members = get_members(squad, &member_count);
    for (int member_index = 0; member_index < member_count; member_index++) {
        void *carrier = read_pointer(members[member_index], ENTITY_CARRIER);
        if (carrier)
            return carrier;
    }
    return NULL;
}


// `find_exit_target` finds the point that the infantry of `squad` exits toward, from the return
// address `caller` of the unload call. It returns false for callers other than the move and
// attack orders, such as Stop, force fire, or guard, which keep the game's back exit.
static bool find_exit_target(const void *squad, uintptr_t caller, V2 *target) {
    // The move-order path covers player moves and queued stacked moves. `Squad::OrderMove` (0x50ab30)
    // writes the destination before the unload.
    if (caller == MOVE_ORDER_UNLOAD_RETURN) {
        float x = read_float(squad, SQUAD_ORDER_DESTINATION_X);
        float y = read_float(squad, SQUAD_ORDER_DESTINATION_Y);
        *target = v2(x, y);
        return true;
    }
    if (caller == ATTACK_ORDER_UNLOAD_RETURN && attack_target) {
        *target = get_entity_point(attack_target);
        return true;
    }
    return false;
}


// `hook_unload_squad` runs the game unload with a temporary carrier heading, which turns the
// exit directions toward the target of a move or attack order. The game unload reads the
// heading once, at its start; the hook restores the old heading after the call.
static bool THISCALL hook_unload_squad(void *squad) {
    // Without a carrier mover, the game exits along the direction (0, 1), which stays as it is.
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    void *carrier = find_carrier(squad);
    void *mover = carrier ? read_pointer(carrier, ENTITY_MOVER) : NULL;
    V2 target;
    if (!mover || !find_exit_target(squad, caller, &target))
        return original_unload_squad(squad);
    V2 to_target = sub(target, get_entity_point(carrier));
    if (length_squared(to_target) <= MIN_TARGET_DISTANCE_SQUARED)
        return original_unload_squad(squad);

    // The game puts the first exit point against the heading, 3.5 APC radii from the APC, and
    // turns the exit direction 90 degrees clockwise (0x4bdb40) for each try whose member spots
    // do not fit. A first exit direction 45 degrees counterclockwise of the target direction
    // gives the order shown in the sketch at the top of the file.
    V2 target_direction = mul(to_target, 1 / len(to_target));
    V2 first_exit_direction = v2(COS_45_DEGREES * (target_direction.x - target_direction.y),
                                 COS_45_DEGREES * (target_direction.x + target_direction.y));
    V2 unload_heading = mul(first_exit_direction, -1);

    V2 saved_heading = v2(read_float(mover, MOVER_HEADING_X), read_float(mover, MOVER_HEADING_Y));
    write_float(mover, MOVER_HEADING_X, unload_heading.x);
    write_float(mover, MOVER_HEADING_Y, unload_heading.y);
    bool is_unloaded = original_unload_squad(squad);
    write_float(mover, MOVER_HEADING_X, saved_heading.x);
    write_float(mover, MOVER_HEADING_Y, saved_heading.y);

    // The log line confirms in game that the feature works.
    if (is_unloaded)
        write_log("apc exit: squad unloaded toward (%.1f, %.1f)", target.x, target.y);
    return is_unloaded;
}


// `hook_attack_order` records the target entity of the attack order while the game order runs,
// for the unload that it calls.
static bool THISCALL hook_attack_order(void *squad, void *target, int is_queue_cleared) {
    attack_target = target;
    bool is_accepted = original_attack_order(squad, target, is_queue_cleared);
    attack_target = NULL;
    return is_accepted;
}


// `install_apc_exit_hooks` hooks the game unload, then the attack order. The attack order hook
// only serves the unload hook, and is skipped if the unload hook fails.
void install_apc_exit_hooks(InstallHookFunction install_hook) {
    original_unload_squad = install_hook(UNLOAD_SQUAD_ADDRESS, UNLOAD_SQUAD_STOLEN_BYTES,
                                         (const void *)hook_unload_squad);
    if (!original_unload_squad) {
        write_log("hook of the APC unload failed: infantry leaves APCs at the back");
        return;
    }
    original_attack_order = install_hook(ATTACK_ORDER_ADDRESS, ATTACK_ORDER_STOLEN_BYTES,
                                         (const void *)hook_attack_order);
    if (!original_attack_order)
        write_log("hook of the attack order failed: infantry leaves APCs at the back on attacks");
}
