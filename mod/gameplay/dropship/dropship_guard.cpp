// This file adds a guard order on called dropships, as part of the dropship call. A right click
// on a called dropship would give a move to the blocked ground under the ship, and the game
// drops such a move. The order builder hook here turns that click into the game's guard order on
// the dropship, and the squad move hook keeps the guard points of small squads off the blocked
// ground. The retreat key (R) gives the selected squads the same guard order on the called
// dropship nearest to them.
// docs/game/squads.md, section "Guard order", and docs/game/interface.md describe the game
// functions.
//
// The gc.exe addresses, the stolen byte counts of the hooks, and the byte offsets of the fields
// of game objects are in the gc_*.h headers (mod/game/).
#include <cfloat>
#include <cstdint>
#include <optional>

#include "mod.h"
#include "gc_input.h"
#include "gc_interface.h"
#include "gc_sessions.h"
#include "dropship.h"
#include "gc_squads.h"
#include "gc_entities.h"

using namespace std;

namespace {

constexpr float guardMarginM = 15.0f;        // room for the formation at a guard point; chosen
// Smallest distance of a guard point from the center of a called dropship.
constexpr float minGuardDistanceM = drop::calledDropshipObstacleM + guardMarginM;
// Below this distance from the center, a guard point has no usable direction away from it.
constexpr float samePointM = 0.01f;
// The game range key, which shows the ranges of the unit under the cursor while held, is also R
// by default, set by its binding function (0x427adc). It moves to T, unused by the game.
constexpr int retreatKeyCode = 0x13;           // DirectInput code of R
constexpr int movedRangeKeyCode = 0x14;        // DirectInput code of T

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::OrderBuilderFunction orderBuilder = nullptr;
    gc::SquadMoveFunction squadMove = nullptr;
};

constinit Originals_ Orig;

// Set while the range key is on T because `updateRangeKeyBinding` moved it there.
constinit bool IsRangeKeyMoved = false;


// `hookOrderBuilder` passes the landed dropship under the cursor, which the view mouse handler
// skips as a building, to the order builder, which then makes the game's guard order (0x19).
void __thiscall hookOrderBuilder(void *gameInterface, uint32_t entityId, void *order) {
    uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));

    // The view mouse handler, which builds the orders of view clicks, ends at the event handler.
    bool isViewClick = caller >= gc::viewMouseAddress && caller < gc::normalModeEventsAddress;

    // The entity id fills the low 16 bits of `entityId`.
    bool isGroundOrder = static_cast<uint16_t>(entityId) == gc::noEntityId;
    if (isViewClick && isGroundOrder && drop::isCalledUnderCursor(gameInterface)) {
        entityId = gc::readU16(gameInterface, gc::interfaceCursorEntityId);
        mod::writeLog("dropship: guard: the selected squads guard the called dropship");
    }
    Orig.orderBuilder(gameInterface, entityId, order);
}


// `isRetreatKeyPressed` tells whether R was pressed in the current frame, by the test of the game
// key handlers: a key held in the current frame but not in the previous one, or a key event.
bool isRetreatKeyPressed() {
    if (gc::areKeysBlocked())
        return false;
    const uint8_t *states = gc::getKeyStates();
    const uint8_t *previousStates = gc::getPreviousKeyStates();
    const uint8_t *events = gc::getKeyEvents();
    bool isFreshPress = states[retreatKeyCode] != 0 && previousStates[retreatKeyCode] == 0;
    bool isPressed = isFreshPress || events[retreatKeyCode] != 0;
    return isPressed;
}


// `findSelectionCenter` returns the mean map position of the members of the selected squads,
// counting only the members found in the client entity table, or nothing when none is found.
optional<V2> findSelectionCenter(const void *gameInterface) {
    V2 sum = {};
    int entityCount = 0;
    const void *node = gc::readPointer(gameInterface, gc::interfaceSquadList);
    while (node) {
        const void *squad = gc::readPointer(node, gc::nodeObject);
        node = gc::readPointer(node, gc::nodeNext);
        if (gc::readByte(squad, gc::clientSquadIsSelected) == 0)
            continue;
        for (int id : gc::getMemberIds(squad)) {
            const void *entity = gc::findClientEntity(id);
            if (!entity)
                continue;
            sum = vecAdd(sum, gc::readShownPosition(entity));
            entityCount++;
        }
    }
    if (entityCount == 0)
        return nullopt;
    V2 center = vecMult(sum, 1.0f / entityCount);
    return center;
}


// `findNearestCalledDropship` returns the entity id of the landed dropship of an allied team
// that is nearest to the map `point`, or `noEntityId` when there is none.
int findNearestCalledDropship(const void *gameInterface, V2 point) {
    const void *player = gc::readPointer(gameInterface, gc::interfacePlayer);
    const void *teamField = gc::getFieldAddress(player, gc::playerTeam);
    int nearestId = gc::noEntityId;
    float nearestDist2 = FLT_MAX;
    for (int id = 0; id < gc::maxClientEntities; id++) {
        const void *entity = gc::findClientEntity(id);
        if (!entity)
            continue;
        const void *type = gc::readPointer(entity, gc::clientEntityType);
        const float *position = gc::getFieldAddress(entity, gc::clientEntityShownPosition);
        if (!drop::isLanded(type, position))
            continue;
        if (!gc::isAlliedTeam(gc::getFieldAddress(entity, gc::clientEntityTeam), teamField))
            continue;
        V2 offset = vecSub(gc::readShownPosition(entity), point);
        float dist2 = vecLenSquared(offset);
        if (dist2 < nearestDist2) {
            nearestId = id;
            nearestDist2 = dist2;
        }
    }
    return nearestId;
}


// `pushOutOfDropshipDisc` returns the map `point`, moved out to `minGuardDistanceM` from the
// dropship `center` in the same direction when it lies closer.
V2 pushOutOfDropshipDisc(V2 point, V2 center) {
    V2 offset = vecSub(point, center);
    float distance = vecLen(offset);
    if (distance >= minGuardDistanceM)
        return point;

    // A point on the center has no direction from it, and any direction works; x is chosen.
    V2 xDirection = V2{
        .x = 1,
        .y = 0,
    };
    V2 direction = vecNormalize(offset, squared(samePointM), xDirection);
    V2 pushed = vecAdd(center, vecMult(direction, minGuardDistanceM));
    return pushed;
}


// `hookSquadMove` replaces `Squad::MoveTo`: for a guard update move of a squad that guards a
// called dropship, it pushes the target out of the blocked disc under the ship.
uint32_t __thiscall hookSquadMove(void *squad,
                                  const float *point,
                                  int isQueueCleared,
                                  float facingX,
                                  float facingY,
                                  uint32_t flag) {

    // Outside the guard update, `squadGuardedEntity` may hold no valid pointer. TODO: confirm
    uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    bool isGuardMove = caller >= gc::guardUpdateStartAddress && caller < gc::guardUpdateEndAddress;
    const void *guarded = isGuardMove ? gc::readPointer(squad, gc::squadGuardedEntity) : nullptr;
    if (!guarded) {
        uint32_t moveResult = Orig.squadMove(squad, point, isQueueCleared, facingX, facingY, flag);
        return moveResult;
    }
    const float *center = static_cast<const float *>(gc::getFieldAddress(guarded, gc::entityX));
    if (!drop::isLanded(gc::readPointer(guarded, gc::entityType), center)) {
        uint32_t moveResult = Orig.squadMove(squad, point, isQueueCleared, facingX, facingY, flag);
        return moveResult;
    }

    // A guard point (45 m + 5 m per member) * 0.5 away lies in the cliff disc for 1 or 2 members.
    V2 target = V2{
        .x = point[0],
        .y = point[2],
    };
    V2 moved = pushOutOfDropshipDisc(target, gc::readEntityPosition(guarded));
    float movedPoint[3] = {moved.x, point[1], moved.y};
    uint32_t moveResult =
        Orig.squadMove(squad, movedPoint, isQueueCleared, facingX, facingY, flag);
    return moveResult;
}


// `updateRangeKeyBinding` moves the range key from R to T while `isRetreatOn`, and back to R once
// it is false. Only a key on R is moved, and only a move recorded in `isKeyMoved` is undone.
void updateRangeKeyBinding(bool isRetreatOn, bool &isKeyMoved) {
    uint16_t *bindingSlot = gc::getRangeKeySlot();
    if (isRetreatOn && *bindingSlot == gc::gameRangeKeyCode) {
        *bindingSlot = movedRangeKeyCode;
        isKeyMoved = true;
        mod::writeLog("dropship: retreat: the game range key moved from R to T");
    } else if (!isRetreatOn && isKeyMoved && *bindingSlot == movedRangeKeyCode) {
        *bindingSlot = gc::gameRangeKeyCode;
        isKeyMoved = false;
        mod::writeLog("dropship: retreat: the game range key moved back to R");
    }
}


// `giveRetreatOrder` fills `order` through `orderBuilder` with the guard order on the called
// dropship nearest to the selected squads, after an R press in the current frame.
void giveRetreatOrder(void *gameInterface, void *order, gc::OrderBuilderFunction orderBuilder) {
    if (!isRetreatKeyPressed())
        return;
    optional<V2> center = findSelectionCenter(gameInterface);
    if (!center)
        return;
    int id = findNearestCalledDropship(gameInterface, *center);
    if (id == gc::noEntityId) {
        mod::writeLog("dropship: retreat: no called dropship");
        return;
    }

    // Under the APC cursor shape, the order builder would give a boarding order instead.
    int *cursorShapeField = gc::getFieldAddress(gameInterface, gc::interfaceCursorShape);
    int gameCursorShape = *cursorShapeField;
    *cursorShapeField = gc::cursorShapeGuard;
    orderBuilder(gameInterface, static_cast<uint32_t>(id), order);
    *cursorShapeField = gameCursorShape;
    mod::writeLog("dropship: retreat: the selected squads guard the called dropship %d", id);
}

}        // --------------------- END namespace ---------------------


// `drop::isCalledUnderCursor` tells whether the entity under the cursor of `gameInterface` is the
// landed dropship of a called dropship.
bool drop::isCalledUnderCursor(const void *gameInterface) {
    int id = gc::readU16(gameInterface, gc::interfaceCursorEntityId);
    const void *entity = gc::findClientEntity(id);
    if (!entity)
        return false;
    const void *type = gc::readPointer(entity, gc::clientEntityType);
    const float *position = gc::getFieldAddress(entity, gc::clientEntityShownPosition);
    bool isCalled = drop::isLanded(type, position);
    return isCalled;
}


// `drop::handleRetreatKey` moves the game range key off R while `isRetreatOn`, and gives the
// retreat order on an R press when `nextMode` leaves the input in the normal mode.
void drop::handleRetreatKey(void *gameInterface, void *order, bool isRetreatOn, int nextMode) {
    updateRangeKeyBinding(isRetreatOn, IsRangeKeyMoved);

    // TODO: confirm what another next mode would do with the order.
    if (isRetreatOn && nextMode == gc::modeStays)
        giveRetreatOrder(gameInterface, order, Orig.orderBuilder);
}


// `drop::installGuardHooks` hooks the order builder and, if that works, `Squad::MoveTo`. Returns
// whether a right click can give the guard order.
bool drop::installGuardHooks(api::InstallHookFunction installGameHook) {
    Orig.orderBuilder = mod::installTypedHook<&hookOrderBuilder>(
        installGameHook, gc::orderBuilderAddress, gc::orderBuilderStolenBytes);
    if (!Orig.orderBuilder) {
        mod::writeLog("dropship: hook of the order builder failed: a move click on a called "
                      "dropship is read as a move order");
        return false;
    }
    Orig.squadMove = mod::installTypedHook<&hookSquadMove>(installGameHook, gc::squadMoveAddress,
                                                           gc::squadMoveStolenBytes);
    if (!Orig.squadMove)
        mod::writeLog("dropship: hook of the squad move failed: small squads guarding a called "
                      "dropship may not move");
    return true;
}
