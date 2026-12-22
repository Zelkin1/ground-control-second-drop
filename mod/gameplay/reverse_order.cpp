// Backward moves: hooks on the game's move order and move queue tell the pathfinding bridge
// (`bridge::noteMoveOrder`) which orders were given with the reverse key held, and those squads
// drive backward. For a queued order, the key state at the moment it was queued is used.

#include <algorithm>
#include <cstdint>
#include <span>

#include "mod.h"
#include "gameplay.h"
#include "game_object.h"
#include "gc_squads.h"
#include "keyboard.h"
#include "pathfinding.h"

using namespace std;

namespace {

constexpr int maxReverseMoves = 256;        // most queued moves stored in `ReverseQueuedMoves`

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::OrderMoveFunction orderMove = nullptr;
    gc::QueueMoveFunction queueMove = nullptr;
};

constinit Originals_ Orig;

// Addresses of the queued move items added while the reverse key was held, oldest first.
constinit uintptr_t ReverseQueuedMoves[maxReverseMoves] = {};
constinit int ReverseQueuedMoveCount = 0;
// The hooks read `reverse_key` at each key check, so that a change needs no game restart.
constinit const settings::ModConfig_ *HookConfig = nullptr;


// `takeReverseMove` removes `itemAddress` from the first `count` entries of `itemAddresses`, the
// queued move items added with the reverse key held, and tells whether it was there.
bool takeReverseMove(uintptr_t itemAddress,
                     span<uintptr_t, maxReverseMoves> itemAddresses,
                     int &count) {

    for (int i = 0; i < count; i++) {
        if (itemAddresses[i] != itemAddress)
            continue;
        shift_left(itemAddresses.begin() + i, itemAddresses.begin() + count, 1);
        count--;
        return true;
    }
    return false;
}


// `addReverseMove` appends `itemAddress`, queued with the reverse key held, after the `count`
// entries of `itemAddresses`. When it is full, the oldest move is dropped and will drive forward.
void addReverseMove(uintptr_t itemAddress,
                    span<uintptr_t, maxReverseMoves> itemAddresses,
                    int &count) {

    if (count == maxReverseMoves)
        takeReverseMove(itemAddresses[0], itemAddresses, count);
    itemAddresses[count] = itemAddress;
    count++;
}


// `hookOrderMove` runs the game move order, then tells the bridge whether the squad should
// drive backward. Quiet orders start queued moves; others are backward with the reverse key held.
void __thiscall hookOrderMove(void *squad,
                              const void *destination,
                              float facingX,
                              float facingY,
                              uint8_t isQuiet) {

    Orig.orderMove(squad, destination, facingX, facingY, isQuiet);

    // A quiet order passes its queued item as `destination`, whose first field is the point.
    bool isReverseOrder = false;
    if (isQuiet != 0) {
        auto itemAddress = reinterpret_cast<uintptr_t>(destination);
        isReverseOrder = takeReverseMove(itemAddress, ReverseQueuedMoves, ReverseQueuedMoveCount);
    } else {
        isReverseOrder = keyboard::isKeyDown(HookConfig->reverseKeyCode);
    }
    bridge::noteMoveOrder(squad, isReverseOrder);
}


// `hookQueueMove` runs the game move queue and, when it accepts the move, records the new
// queued item in the reverse list if the reverse key is held.
uint8_t __thiscall hookQueueMove(void *squad, const void *point, const void *facing) {
    uint8_t isQueued = Orig.queueMove(squad, point, facing);
    if (isQueued == 0)
        return isQueued;
    const void *tail = gc::readPointer(squad, gc::squadQueueTail);
    auto itemAddress = reinterpret_cast<uintptr_t>(gc::readPointer(tail, gc::nodeObject));

    // The new item can take the address of a listed item that was freed before it started.
    takeReverseMove(itemAddress, ReverseQueuedMoves, ReverseQueuedMoveCount);
    if (keyboard::isKeyDown(HookConfig->reverseKeyCode))
        addReverseMove(itemAddress, ReverseQueuedMoves, ReverseQueuedMoveCount);
    return isQueued;
}

}        // --------------------- END namespace ---------------------


// `reverse_order::installHook` hooks the game move order and move queue. It stores the address of
// `Config`, and the hooks read the reverse key from it.
void reverse_order::installHook(api::InstallHookFunction installGameHook,
                                const settings::ModConfig_ &Config) {
    HookConfig = &Config;
    ReverseQueuedMoveCount = 0;
    Orig.orderMove = mod::installTypedHook<&hookOrderMove>(installGameHook, gc::orderMoveAddress,
                                                           gc::orderMoveStolenBytes);
    if (!Orig.orderMove)
        mod::writeLog("reverse_order: hook of the move order failed: no backward moves");
    Orig.queueMove = mod::installTypedHook<&hookQueueMove>(installGameHook, gc::queueMoveAddress,
                                                           gc::queueMoveStolenBytes);
    if (!Orig.queueMove)
        mod::writeLog("reverse_order: hook of the move queue failed: queued orders drive "
                      "forward");
}
