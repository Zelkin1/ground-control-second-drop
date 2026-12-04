// Backward moves: hooks on the game's move order and move queue tell the
// pathfinding bridge which orders were given with the reverse key held; those squads drive
// backward. A queued order keeps the key state from the moment it was queued.

#include <windows.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"

// Game functions that start a squad move and append a move to the squad order queue. The
// player move orders (with or without a facing) start a move directly; the queue starts its
// next move as a quiet order.
#define ORDER_MOVE_ADDRESS 0x50ab30
#define ORDER_MOVE_STOLEN_BYTES 6
#define QUEUE_MOVE_ADDRESS 0x505110
#define QUEUE_MOVE_STOLEN_BYTES 6
#define SQUAD_QUEUE_TAIL 0x40                       // last node of the order queue
#define NODE_ITEM 0x00                              // queued item of a queue node
#define KEY_DOWN_BIT 0x8000                         // `GetAsyncKeyState` bit: key held now
#define MAX_REVERSE_ITEMS 256

typedef void(THISCALL *OrderMoveFunction)(void *squad_object, const void *destination,
                                          float facing_x, float facing_y, uint8_t is_quiet);
typedef uint8_t(THISCALL *QueueMoveFunction)(void *squad_object, const void *point,
                                             const void *facing);

static OrderMoveFunction original_order_move;
static QueueMoveFunction original_queue_move;
// Each key check reads `reverse_key` from the mod config. A change in the options then needs no
// game restart.
static const ModConfig *reverse_config;

// Addresses of the queued items that were queued with the reverse key held, oldest first.
static const void *reverse_items[MAX_REVERSE_ITEMS];
static int reverse_item_count;


// `is_reverse_key_down` tells whether the reverse key is held at the time of the call.
static bool is_reverse_key_down(void) {
    return (GetAsyncKeyState(reverse_config->reverse_key) & KEY_DOWN_BIT) != 0;
}


// `take_reverse_item` removes a queued item from the reverse list and tells whether it was in
// the list.
static bool take_reverse_item(const void *item) {
    for (int item_index = 0; item_index < reverse_item_count; item_index++) {
        if (reverse_items[item_index] != item)
            continue;
        int later_count = reverse_item_count - item_index - 1;
        memmove(&reverse_items[item_index], &reverse_items[item_index + 1],
                (size_t)later_count * sizeof reverse_items[0]);
        reverse_item_count--;
        return true;
    }
    return false;
}


// `add_reverse_item` appends a queued item to the reverse list. When the list is full, the
// oldest item is dropped, and that queued order would then drive forward.
static void add_reverse_item(const void *item) {
    if (reverse_item_count == MAX_REVERSE_ITEMS)
        take_reverse_item(reverse_items[0]);
    reverse_items[reverse_item_count] = item;
    reverse_item_count++;
}


// `hook_order_move` runs the game move order, then tells the bridge whether the squad should
// drive backward. An order that is not quiet is backward when the reverse key is held.
static void THISCALL hook_order_move(void *squad_object, const void *destination, float facing_x,
                                     float facing_y, uint8_t is_quiet) {
    original_order_move(squad_object, destination, facing_x, facing_y, is_quiet);
    bool is_reverse_order = is_reverse_key_down();

    // A quiet order passes its queued item as the destination, as the point is the item's
    // first field; the key state recorded at queue time replaces the current one.
    if (is_quiet)
        is_reverse_order = take_reverse_item(destination);
    note_move_order(squad_object, is_reverse_order);
}


// `hook_queue_move` runs the game move queue and, when it accepts the move, records the new
// queued item in the reverse list if the reverse key is held.
static uint8_t THISCALL hook_queue_move(void *squad_object, const void *point,
                                        const void *facing) {
    uint8_t is_queued = original_queue_move(squad_object, point, facing);
    if (!is_queued)
        return is_queued;
    const void *tail = read_pointer(squad_object, SQUAD_QUEUE_TAIL);
    const void *item = read_pointer(tail, NODE_ITEM);

    // The game could place the new item at the address of an older item that was never
    // started; that stale entry would make a forward order drive backward.
    take_reverse_item(item);
    if (is_reverse_key_down())
        add_reverse_item(item);
    return is_queued;
}


// `install_reverse_order_hook` hooks the game move order and move queue, and keeps `config`, from
// which the hooks read the reverse key.
void install_reverse_order_hook(InstallHookFunction install_hook, const ModConfig *config) {
    reverse_config = config;
    reverse_item_count = 0;
    original_order_move = install_hook(ORDER_MOVE_ADDRESS, ORDER_MOVE_STOLEN_BYTES,
                                       (const void *)hook_order_move);
    if (!original_order_move)
        write_log("hook of the move order failed: no backward moves");
    original_queue_move = install_hook(QUEUE_MOVE_ADDRESS, QUEUE_MOVE_STOLEN_BYTES,
                                       (const void *)hook_queue_move);
    if (!original_queue_move)
        write_log("hook of the queued move order failed: queued orders drive forward");
}
