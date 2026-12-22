// Click deselect: a left click on ground with no unit under the cursor deselects every squad, and
// moves no squad, even with the game option "leftclickmovement" on. A unit counts as under the
// cursor only when the cursor is on its body, not anywhere within the game's pick distance.

#include "mod.h"
#include "interface.h"
#include "game_object.h"
#include "gc_entities.h"
#include "gc_input.h"
#include "gc_interface.h"
#include "gc_sessions.h"
#include "fast_math.h"

using namespace std;

namespace {

constexpr float pickMarginM = 1.0f;         // distance past the body radius that still picks
constexpr int positionAxisCount = 3;        // x coordinate, height, and y coordinate

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::ViewMouseFunction viewMouse = nullptr;
    gc::PickNearestFunction pickNearest = nullptr;
};

constinit Originals_ Orig;

// Set while the game's view mouse handler runs for a click on empty ground.
constinit bool IsGroundClickRunning = false;


// `isCursorOnBody` returns whether the ground point under the cursor lies no farther from the
// shown position of `entity` than its body radius plus `pickMarginM`.
bool isCursorOnBody(const void *entity) {
    const float *cursorPoint = gc::getCursorPoint();
    const float *shownPos = gc::getFieldAddress(entity, gc::clientEntityShownPosition);
    float dist2 = 0;
    for (int i = 0; i < positionAxisCount; i++) {
        float difference = cursorPoint[i] - shownPos[i];
        dist2 += squared(difference);
    }
    const void *unitType = gc::readPointer(entity, gc::clientEntityType);
    float pickDist = gc::readFloat(unitType, gc::typeRadius) + pickMarginM;
    bool isOnBody = dist2 <= squared(pickDist);
    return isOnBody;
}


// `isGroundClick` returns whether a button release ends a click on empty ground: a selection
// box opened by the select button but not dragged, with no entity under the cursor.
bool isGroundClick(const void *gameInterface) {
    bool isOpen = gc::readByte(gameInterface, gc::interfaceIsBoxOpen) != 0;
    bool isSelectBox = gc::readByte(gameInterface, gc::interfaceIsSelectBox) != 0;
    bool isDragged = gc::readByte(gameInterface, gc::interfaceIsBoxDragged) != 0;
    bool isClick = isOpen && isSelectBox && !isDragged;

    void *input = gc::getFieldAddress(gameInterface, gc::interfaceInput);
    bool isReleased = gc::isSelectButtonReleased(input) || gc::isOrderButtonReleased(input);

    int cursorEntityId = gc::readU16(gameInterface, gc::interfaceCursorEntityId);
    bool hasCursorEntity = gc::findClientEntity(cursorEntityId) != nullptr;
    bool isEmptyGroundClick = isClick && isReleased && !hasCursorEntity;
    return isEmptyGroundClick;
}


// `finishGroundClick` restores the game option "leftclickmovement" to `savedOption`, then
// deselects every squad when the game handler closed the selection box and picked no entity.
void finishGroundClick(void *gameInterface, int savedOption) {
    *gc::getLeftClickMovementSlot() = savedOption;

    // A handler branch for another case, such as a held order key, leaves the box open.
    bool isOpen = gc::readByte(gameInterface, gc::interfaceIsBoxOpen) != 0;

    // `hookPickNearest` cleared the cursor entity of a click that missed every unit body.
    int cursorEntityId = gc::readU16(gameInterface, gc::interfaceCursorEntityId);
    bool hasCursorEntity = gc::findClientEntity(cursorEntityId) != nullptr;
    if (isOpen || hasCursorEntity)
        return;

    gc::selectSquads(gameInterface, gc::allSquadsNumber, false);
    mod::writeLog("ground_click: left click on empty ground: squads deselected");
}


// `hookViewMouse` runs the game's mouse handler of the 3D view, wrapped in the click deselect
// steps when the event is a click on empty ground.
void __thiscall hookViewMouse(void *viewHandler, void *order) {
    void *gameInterface = gc::readPointer(viewHandler, gc::viewHandlerInterface);
    bool isClick = isGroundClick(gameInterface);

    // With "leftclickmovement" off, the handler moves no squad to the clicked ground.
    int savedOption = 0;
    if (isClick) {
        int *optionSlot = gc::getLeftClickMovementSlot();
        savedOption = *optionSlot;
        *optionSlot = 0;
    }
    IsGroundClickRunning = isClick;
    Orig.viewMouse(viewHandler, order);
    IsGroundClickRunning = false;
    if (isClick)
        finishGroundClick(gameInterface, savedOption);
}


// `hookPickNearest` drops the entity that the game pick found nearest to the cursor, within
// `radius`, during a click on empty ground, unless the cursor is on its body.
void __thiscall hookPickNearest(void *gameInterface, float radius) {
    Orig.pickNearest(gameInterface, radius);
    if (!IsGroundClickRunning)
        return;

    int cursorEntityId = gc::readU16(gameInterface, gc::interfaceCursorEntityId);
    const void *entity = gc::findClientEntity(cursorEntityId);
    if (!entity || isCursorOnBody(entity))
        return;

    gc::setCursorEntity(gameInterface, gc::noEntityId);
}

}        // --------------------- END namespace ---------------------


// `click::installHook` installs both hooks. The pick hook acts only during the clicks
// that the view mouse hook marks.
void click::installHook(api::InstallHookFunction installGameHook) {
    Orig.viewMouse = mod::installTypedHook<&hookViewMouse>(installGameHook, gc::viewMouseAddress,
                                                           gc::viewMouseStolenBytes);
    if (!Orig.viewMouse)
        mod::writeLog("ground_click: hook of the view mouse handler failed: the game handles left "
                      "clicks");

    Orig.pickNearest = mod::installTypedHook<&hookPickNearest>(
        installGameHook, gc::pickNearestAddress, gc::pickNearestStolenBytes);
    if (!Orig.pickNearest)
        mod::writeLog("ground_click: hook of the nearest-entity pick failed: a click within 30 m "
                      "selects a unit");
}
