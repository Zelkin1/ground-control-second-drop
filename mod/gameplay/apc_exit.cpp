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
// For other orders, the back exit of the game is used. docs/game/entities.md, section
// "APC boarding", describes the game unload.
//
// Addresses are locations in gc.exe, and offsets are byte positions inside game objects. A
// `*StolenBytes` value is the length of the whole instructions that a hook overwrites at the
// start of the hooked function.

#include <numbers>
#include <optional>

#include "mod.h"
#include "gameplay.h"
#include "gc_entities.h"
#include "gc_movement.h"
#include "gc_squads.h"
#include "vector.h"

using namespace std;

// The hooked game unload (`unloadSquadAddress`; thiscall: squad; returns 1 when the members
// left) starts with `mov eax, fs:[0]`. The hooked attack order (`attackOrderAddress`;
// thiscall: squad, target entity, clear-queue byte) starts with
// `push ebp; push esi; mov esi, ecx; push edi`. The unload call on the move-order path of
// `Squad::ProcessOrder` (0x50ac20), taken by player moves and queued stacked moves, returns to
// `moveUnloadReturnAddress`, and the one in the attack order to `attackUnloadReturnAddress`.

namespace {

// Square of 1 cm, in square meters (chosen); a closer target gives no stable direction.
constexpr float minTargetDistanceSquared = 0.0001f;
constexpr float cos45Degrees = numbers::sqrt2_v<float> / 2.0f;

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::UnloadSquadFunction unloadSquad = nullptr;
    gc::AttackOrderFunction attackOrder = nullptr;
};

constinit Originals_ Orig;

// Target entity of the attack order that runs, for the unload hook; `nullptr` outside the order.
constinit const void *AttackTarget = nullptr;


// `findCarrier` returns the APC that carries `squad`, or `nullptr`. Like the game unload, it
// takes the carrier of the first member in member-list order that rides in one.
const void *findCarrier(const void *squad) {
    for (const void *member : gc::getSquadMembers(squad)) {
        const void *carrier = gc::readPointer(member, gc::entityCarrier);
        if (carrier)
            return carrier;
    }
    return nullptr;
}


// `findExitTarget` returns the exit target of the infantry of `squad`, from
// `unloadReturnAddress` and `orderTarget`; none (back exit) outside move and attack orders.
[[nodiscard]] optional<V2> findExitTarget(const void *squad,
                                          uintptr_t unloadReturnAddress,
                                          const void *orderTarget) {

    // `Squad::OrderMove` (0x50ab30) writes the order destination before the unload call.
    if (unloadReturnAddress == gc::moveUnloadReturnAddress) {
        V2 destination = {
            .x = gc::readFloat(squad, gc::squadOrderDestinationX),
            .y = gc::readFloat(squad, gc::squadOrderDestinationY),
        };
        return destination;
    }
    if (unloadReturnAddress == gc::attackUnloadReturnAddress && orderTarget) {
        V2 targetPos = gc::readEntityPosition(orderTarget);
        return targetPos;
    }
    return nullopt;
}


// `hookUnloadSquad` turns the exit directions toward the target of a move or attack order, with a
// carrier heading set only during the game unload, which reads it once at its start.
bool __thiscall hookUnloadSquad(void *squad) {
    uintptr_t unloadReturnAddress = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    optional<V2> target = findExitTarget(squad, unloadReturnAddress, AttackTarget);
    const void *carrier = findCarrier(squad);
    void *mover = nullptr;
    if (carrier)
        mover = gc::readPointer(carrier, gc::entityMover);

    // The APC heading is stored in its mover; without one, the game unload exits along (0, 1).
    if (!mover || !target) {
        bool isUnloaded = Orig.unloadSquad(squad);
        return isUnloaded;
    }
    V2 toTarget = vecSub(*target, gc::readEntityPosition(carrier));
    if (vecLenSquared(toTarget) <= minTargetDistanceSquared) {
        bool isUnloaded = Orig.unloadSquad(squad);
        return isUnloaded;
    }
    // The game exits behind the APC, turning 90 degrees clockwise (0x4bdb40) per failed try.
    V2 targetDirection = vecMult(toTarget, 1.0f / vecLen(toTarget));
    V2 firstExitDirection = V2{
        .x = cos45Degrees * (targetDirection.x - targetDirection.y),
        .y = cos45Degrees * (targetDirection.x + targetDirection.y),
    };
    V2 unloadHeading = vecMult(firstExitDirection, -1.0f);

    V2 savedHeading = V2{
        .x = gc::readFloat(mover, gc::moverHeadingX),
        .y = gc::readFloat(mover, gc::moverHeadingY),
    };
    gc::writeFloat(mover, gc::moverHeadingX, unloadHeading.x);
    gc::writeFloat(mover, gc::moverHeadingY, unloadHeading.y);
    bool isUnloaded = Orig.unloadSquad(squad);
    gc::writeFloat(mover, gc::moverHeadingX, savedHeading.x);
    gc::writeFloat(mover, gc::moverHeadingY, savedHeading.y);

    // Each turned exit is logged, so that the feature can be checked in gcsd.log.
    if (isUnloaded)
        mod::writeLog("apc_exit: squad unloaded toward (%.1f, %.1f)", target->x, target->y);
    return isUnloaded;
}


// `hookAttackOrder` records the target entity of the attack order while the game order runs,
// for the unload that it calls.
bool __thiscall hookAttackOrder(void *squad, void *target, int isQueueCleared) {
    AttackTarget = target;
    bool isAccepted = Orig.attackOrder(squad, target, isQueueCleared);
    AttackTarget = nullptr;
    return isAccepted;
}

}        // --------------------- END namespace ---------------------


// `apc::installHooks` hooks the game unload, then the attack order. The attack order hook
// only serves the unload hook, and is skipped if the unload hook fails.
void apc::installHooks(api::InstallHookFunction installGameHook) {
    Orig.unloadSquad = mod::installTypedHook<&hookUnloadSquad>(
        installGameHook, gc::unloadSquadAddress, gc::unloadSquadStolenBytes);
    if (!Orig.unloadSquad) {
        mod::writeLog("apc_exit: hook of the APC unload failed: infantry leaves APCs at the back");
        return;
    }
    Orig.attackOrder = mod::installTypedHook<&hookAttackOrder>(
        installGameHook, gc::attackOrderAddress, gc::attackOrderStolenBytes);
    if (!Orig.attackOrder)
        mod::writeLog(
            "apc_exit: hook of the attack order failed: infantry leaves APCs at the back "
            "on attacks");
}
