// This file handles the player side of the dropship call. When no dropship carries squads and
// the mission has calls left, the mod shows a dropship button as the call button. A mission
// allows one call for every two dropship buttons, rounded up. After a click on the call button,
// the player picks a landing point on the ground, and the mod checks the point, creates a server
// dropship there, and blocks the ground under it in the pathfinding map. With squads selected,
// the cursor over a called dropship shows the range where it heals and reinforces them,
// and the guard cursor of the guard order that dropship_guard.cpp gives on a right click. The
// cursor hook here also draws the force-fire range rings of force_fire_ring.cpp, and
// gc_markers.cpp builds and draws all these rings.
//
// Addresses are locations in the game executable, and offsets are byte positions inside game
// objects. A `*StolenBytes` value is the length of the whole instructions that a hook
// overwrites at the start of the hooked function.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <tuple>

#include "mod.h"
#include "gameplay.h"
#include "gc_input.h"
#include "graphics.h"
#include "interface.h"
#include "gc_markers.h"
#include "game_textures.h"
#include "overlay.h"
#include "pathfinding.h"
#include "dropship.h"
#include "fast_math.h"
#include "gc_path_search.h"
#include "gc_dropships.h"
#include "gc_sessions.h"
#include "gc_entities.h"
#include "gc_interface.h"

using namespace std;

namespace {

// Terrain class that the game passes to the cursor update when no squad is selected.
constexpr int noSelectionTerrainClass = gc::aircraftTerrainClass;
// Game textures of the rings around a free or a taken landing point and a called dropship.
constexpr const char *freeSpotTexturePath =
    "gfx/ingameinterface/colorsandmarkers/sp_dotted_marker_owned.tga";
constexpr const char *takenSpotTexturePath =
    "gfx/ingameinterface/colorsandmarkers/sp_dotted_marker_enemy.tga";
constexpr const char *rangeRingTexturePath =
    "gfx/ingameinterface/colorsandmarkers/sp_dotted_marker_allied.tga";
// Longest move of a point by the game landing search that still counts the point as free.
constexpr float landingMoveToleranceM = 0.01f;
// Flatness check of a landing point: ground sample step, and largest height difference.
constexpr float flatSampleStepM = 5.0f;         // TODO: confirm how it was chosen
constexpr float flatHeightRangeM = 3.0f;        // chosen
// Buffer sizes for the text of a landing problem and for the badge count.
constexpr int problemTextSize = 96;
constexpr int countTextSize = 12;

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::WidgetUpdateFunction widgetUpdate = nullptr;
    gc::CursorUpdateFunction cursorUpdate = nullptr;
    gc::ModeHandlerFunction normalModeInput = nullptr;
    gc::ModeHandlerFunction normalModeEvents = nullptr;
    gc::CollisionObjectConstructFunction collisionObjectConstruct = nullptr;
};

// State of the dropship call, stored between frames.
struct CallState_ {
    // Set when the widget update shows the call button; the next overlay frame draws the badge.
    bool isButtonShown = false;
    // Calls made since the most recent map load or saved game load, and calls left for the badge.
    int usedCount = 0;
    int remainingCount = 0;
};

// Ground rings of the dropship call, built on their first draw.
struct CallRings_ {
    void *landing = nullptr;              // around a landing point
    void *groundRange = nullptr;          // ground range around a called dropship
    void *aircraftRange = nullptr;        // aircraft range around a called dropship
};

constinit Originals_ Orig;
constinit CallState_ CallState;
constinit CallRings_ CallRings;
constinit overlay::InterfaceBox_ ButtonBox = {};        // call button box, interface coordinates
constinit game_tex::KeptTexture_ KeptFreeSpotTexture = {};
constinit game_tex::KeptTexture_ KeptTakenSpotTexture = {};
constinit game_tex::KeptTexture_ KeptRangeRingTexture = {};

// True while game code builds the collision object of a called dropship, to scale its radius.
constinit bool IsCallPlacing = false;
// The log notes only the first time a hidden button becomes the call button.
constinit bool HasLoggedShownButton = false;
// True when dropship_guard.cpp hooks the order builder, for the guard order on a right click.
constinit bool IsGuardClickOn = false;
// Mod config; `drop::isCallOn` reads its `dropship_reinforce` setting at each call.
constinit const settings::ModConfig_ *CallConfig = nullptr;


// `getDropshipButtons` returns the dropship button widgets of the game interface.
span<void *const> getDropshipButtons(const void *gameInterface) {
    void *const *slots = gc::getPointerArray(gameInterface, gc::interfaceDropshipButtons);
    int count = gc::readByte(gameInterface, gc::interfaceDropshipButtonCount);
    span<void *const> buttons(slots, count);
    return buttons;
}


// `hasSquadsAboard` tells whether the dropship of `button` still carries a squad.
bool hasSquadsAboard(const void *button) {
    const void *node = gc::readPointer(button, gc::buttonSquadIcons);
    while (node) {
        const void *icon = gc::readPointer(node, gc::nodeObject);
        if (gc::readByte(icon, gc::squadIconState) == gc::squadIconStateAboard)
            return true;
        node = gc::readPointer(node, gc::nodeNext);
    }
    return false;
}


// `readWidgetBox` returns the box of an in-game interface widget, in interface coordinates.
overlay::InterfaceBox_ readWidgetBox(const void *widget) {
    int left = gc::readInt(widget, gc::ingameWidgetX);
    int top = gc::readInt(widget, gc::ingameWidgetY);
    int right = left + gc::readInt(widget, gc::ingameWidgetWidth);
    int bottom = top + gc::readInt(widget, gc::ingameWidgetHeight);
    return overlay::InterfaceBox_{
        .left = left,
        .top = top,
        .right = right,
        .bottom = bottom,
    };
}


// `countRemainingCalls` returns the calls left in the mission: one call for every two of the
// `buttonCount` dropship buttons, rounded up, minus the `usedCount` calls since the map load.
int countRemainingCalls(int buttonCount, int usedCount) {
    int missionCallCount = (buttonCount + 1) / 2;
    int remainingCount = missionCallCount - usedCount;
    return remainingCount;
}


// `showCallButton` turns the first of `buttons`, of which there is at least one, into the call
// button. Returns whether the game had hidden it.
bool showCallButton(span<void *const> buttons) {
    // The squad panels would show the squads that the dropships carried at the mission start.
    for (void *button : buttons) {
        void *panel = gc::readPointer(button, gc::buttonSquadPanel);
        gc::writeByte(panel, gc::buttonIsShown, 0);
    }

    // Only the first button is shown; the game sets the state of the others.
    bool wasHidden = gc::readByte(buttons[0], gc::buttonIsShown) == 0;
    gc::writeByte(buttons[0], gc::buttonIsShown, 1);
    return wasHidden;
}


// `hookWidgetUpdate` runs after the game updates the interface widgets, and shows the call
// button while the mod is active and `dropship_reinforce` is on.
void __thiscall hookWidgetUpdate(void *gameInterface) {
    Orig.widgetUpdate(gameInterface);
    bool isModActive = bridge::isMissionRunning();
    if (!isModActive || !drop::isCallOn())
        return;

    // The game button update (0x4ce7b0) hides the button of an empty dropship in each frame.
    span<void *const> buttons = getDropshipButtons(gameInterface);
    CallState.remainingCount = countRemainingCalls(ssize(buttons), CallState.usedCount);
    if (CallState.remainingCount <= 0 || ranges::any_of(buttons, hasSquadsAboard))
        return;

    // The next overlay frame draws the badge in the button box.
    bool wasHidden = showCallButton(buttons);
    ButtonBox = readWidgetBox(buttons[0]);
    CallState.isButtonShown = true;
    if (wasHidden && !HasLoggedShownButton) {
        mod::writeLog("dropship: call: hidden dropship button shown as the call button");
        HasLoggedShownButton = true;
    }
}


// `isLandingChoiceOn` tells whether the player picks a landing point: the mod marks the call
// button active during the choice.
bool isLandingChoiceOn(const void *gameInterface) {
    for (const void *button : getDropshipButtons(gameInterface)) {
        if (gc::readByte(button, gc::buttonIsActive) != 0)
            return true;
    }
    return false;
}


// `clearActiveDropshipButtons` ends the choice of a landing point by making all dropship
// buttons inactive.
void clearActiveDropshipButtons(const void *gameInterface) {
    for (void *button : getDropshipButtons(gameInterface)) {
        gc::writeByte(button, gc::buttonIsActive, 0);
    }
}


// `measureHeightRange` returns the difference between the highest and lowest ground inside
// the disc that a called dropship would occupy at (`x`, `y`).
float measureHeightRange(float x, float y) {
    float radius = drop::calledDropshipObstacleM;
    float lowest = gc::getGroundHeight(x, y);
    float highest = lowest;

    // Whole step counts set the sample positions; a float counter would accumulate rounding.
    int stepCount = static_cast<int>(floor(2 * radius / flatSampleStepM));
    for (int i = 0; i <= stepCount; i++) {
        float dy = -radius + i * flatSampleStepM;
        for (int j = 0; j <= stepCount; j++) {
            float dx = -radius + j * flatSampleStepM;

            V2 offset = V2{
                .x = dx,
                .y = dy,
            };

            if (vecLenSquared(offset) > squared(radius))
                continue;
            float height = gc::getGroundHeight(x + dx, y + dy);
            lowest = min(lowest, height);
            highest = max(highest, height);
        }
    }
    float heightRange = highest - lowest;
    return heightRange;
}


// `hasLandingRoom` tells whether a called dropship fits at (`x`, `y`): the game landing search
// leaves a free point in place and moves a blocked one.
bool hasLandingRoom(float x, float y, bool &isPlacing) {
    float spot[2] = {x, y};

    // The search builds a test collision object, whose radius `isPlacing` scales down.
    isPlacing = true;
    bool isFound = gc::moveToLandingSpot(spot);
    isPlacing = false;
    if (!isFound)
        return false;

    V2 move = V2{
        .x = spot[0] - x,
        .y = spot[1] - y,
    };
    float tolerance2 = squared(landingMoveToleranceM);
    bool hasRoom = vecLenSquared(move) <= tolerance2;
    return hasRoom;
}


// `createServerDropship` creates a called dropship for the local player at (`x`, `y`) and
// adds it to the server special objects, where the game takes it over.
void createServerDropship(const void *gameInterface, float x, float y, bool &isPlacing) {
    const void *player = gc::readPointer(gameInterface, gc::interfacePlayer);
    int faction = gc::readInt(player, gc::playerFaction);
    int team = static_cast<int8_t>(gc::readByte(player, gc::playerTeam));

    // The name marks the dropship as called.
    gc::GameString_ Name;
    gc::makeGameString(Name, gc::calledDropshipName);
    void *dropship = gc::allocateMemory(gc::serverDropshipBytes);

    // The constructor reads the height from the ground; `isPlacing` scales the collision radius.
    float position[3] = {x, 0, y};
    isPlacing = true;
    gc::constructServerDropship(dropship, position, 0, faction, team, Name, 0, 0);
    isPlacing = false;
    gc::freeGameString(Name);

    // The container owns the dropship from here on.
    void *container = gc::getSpecialObjectContainer();
    int id = gc::addSpecialObject(container, dropship);
    mod::writeLog("dropship: call: dropship %d lands at (%.1f, %.1f), faction %d, team %d", id, x,
                  y, faction, team);
}


// `getCursorGroundPoint` returns the map point under the cursor. Its coordinates are
// negative when no ground lies under the cursor.
V2 getCursorGroundPoint() {
    const float *point = gc::getCursorPoint();
    return V2{
        .x = point[0],
        .y = point[2],
    };
}


// `isDiscOnMap` tells whether the disc of `radius` around `point` lies fully inside the
// square map.
bool isDiscOnMap(const void *gameInterface, V2 point, float radius) {
    const void *minimap = gc::readPointer(gameInterface, gc::interfaceMinimap);
    float left = gc::readFloat(minimap, gc::minimapMapLeftM);
    float bottom = gc::readFloat(minimap, gc::minimapMapBottomM);
    float side = gc::readFloat(minimap, gc::minimapMapSideM);
    bool isXInside = point.x - radius >= left && point.x + radius <= left + side;
    bool isYInside = point.y - radius >= bottom && point.y + radius <= bottom + side;
    bool isInside = isXInside && isYInside;
    return isInside;
}


// `findLandingProblem` returns a description of the first problem for a called dropship landing
// at `point`, or null. A static buffer may hold the text until the next call.
const char *findLandingProblem(const void *gameInterface,
                               V2 point,
                               const settings::ModConfig_ &Config,
                               bool &isPlacing) {

    static char problem[problemTextSize];

    // Only the game that runs the server can create a server dropship.
    if (!gc::readServer())
        return "no server in this game, so no dropship can be called";
    if (point.x < 0 || point.y < 0)
        return "no ground under the cursor";

    // Ground counts as explored once seen, also when no unit sees it in the current frame.
    if (Config.isDropshipCallExploredOnly && !fog::isGroundExplored(point.x, point.y)) {
        snprintf(problem, sizeof problem, "unexplored ground at (%.1f, %.1f)", point.x, point.y);
        return problem;
    }
    // The cheap map boundary test runs first, and the game landing search last.
    if (!isDiscOnMap(gameInterface, point, drop::calledDropshipObstacleM)) {
        snprintf(problem, sizeof problem,
                 "a ship at (%.1f, %.1f) would reach past the map boundary", point.x, point.y);
        return problem;
    }
    float range = measureHeightRange(point.x, point.y);
    if (range > flatHeightRangeM) {
        snprintf(problem, sizeof problem,
                 "ground not flat at (%.1f, %.1f): heights differ by %.1f m", point.x, point.y,
                 range);
        return problem;
    }
    if (!hasLandingRoom(point.x, point.y, isPlacing)) {
        snprintf(problem, sizeof problem, "no room to land at (%.1f, %.1f)", point.x, point.y);
        return problem;
    }
    return nullptr;
}


// `callDropship` sends a called dropship to the ground point under the cursor, adds the call to
// `usedCount`, and turns the ship disc into cliff cells. Returns false and logs why if the ship
// cannot land.
bool callDropship(const void *gameInterface,
                  const settings::ModConfig_ &Config,
                  bool &isPlacing,
                  int &usedCount) {

    V2 point = getCursorGroundPoint();
    const char *problem = findLandingProblem(gameInterface, point, Config, isPlacing);
    if (problem) {
        mod::writeLog("dropship: call: %s", problem);
        return false;
    }
    createServerDropship(gameInterface, point.x, point.y, isPlacing);
    void *queue = gc::readPointer(gameInterface, gc::interfaceAnnouncements);
    gc::addAnnouncement(queue, gc::announcementEnteringAtmosphere);
    maps::blockMapDisc(point, drop::calledDropshipObstacleM);

    usedCount++;
    int buttonCount = ssize(getDropshipButtons(gameInterface));
    int remainingCount = countRemainingCalls(buttonCount, usedCount);
    mod::writeLog("dropship: call: %d left in this mission", remainingCount);
    return true;
}


// `handleLandingClick` handles the mouse during the landing choice: the order button cancels it,
// and a successful call on a view click, or an inactive mod, ends it.
void handleLandingClick(const void *gameInterface,
                        const settings::ModConfig_ &Config,
                        bool &isPlacing,
                        int &usedCount) {

    bool isModActive = bridge::isMissionRunning();
    if (!isModActive) {
        clearActiveDropshipButtons(gameInterface);
        return;
    }
    void *input = gc::getFieldAddress(gameInterface, gc::interfaceInput);
    if (gc::isOrderButtonReleased(input)) {
        mod::writeLog("dropship: call: canceled");
        clearActiveDropshipButtons(gameInterface);
        return;
    }
    // The game view mouse handler also ignores clicks while widget events are pending (inferred).
    bool hasEvent = gc::readInt(gameInterface, gc::interfaceEventCount) != 0;
    bool isReleased = gc::isSelectButtonReleased(input);
    if (!hasEvent && isReleased && callDropship(gameInterface, Config, isPlacing, usedCount))
        clearActiveDropshipButtons(gameInterface);
}


// `hookNormalModeInput` runs the normal mode input and the retreat order on the R key. During the
// landing choice, it runs only the keyboard handler, so that a click selects or moves no squads.
int __thiscall hookNormalModeInput(void *mode, void *order) {
    void *gameInterface = gc::readPointer(mode, gc::modeInterface);
    if (!isLandingChoiceOn(gameInterface)) {
        int nextMode = Orig.normalModeInput(mode, order);
        bool isModActive = bridge::isMissionRunning();
        bool canRetreat = IsGuardClickOn && isModActive && drop::isCallOn();
        drop::handleRetreatKey(gameInterface, order, canRetreat, nextMode);
        return nextMode;
    }
    handleLandingClick(gameInterface, *CallConfig, IsCallPlacing, CallState.usedCount);
    int nextMode = gc::handleNormalModeKeys(mode, order);
    return nextMode;
}


// `hookNormalModeEvents` marks the clicked button of an empty dropship active and starts the
// landing choice in place of the drop mode, while `dropship_reinforce` is on.
int __thiscall hookNormalModeEvents(void *mode, void *order) {
    int nextMode = Orig.normalModeEvents(mode, order);
    bool isModActive = bridge::isMissionRunning();
    if (nextMode != gc::modeDrop || !isModActive || !drop::isCallOn())
        return nextMode;

    void *gameInterface = gc::readPointer(mode, gc::modeInterface);
    void *button = gc::readPointer(gameInterface, gc::interfaceClickedDropshipButton);

    // The game drops the squads of a dropship with squads aboard.
    if (hasSquadsAboard(button))
        return nextMode;

    // TODO: confirm why the squads are deselected.
    clearActiveDropshipButtons(gameInterface);
    gc::writeByte(button, gc::buttonIsActive, 1);
    gc::selectSquads(gameInterface, gc::allSquadsNumber, false);
    mod::writeLog("dropship: call: waiting for a landing point");
    return gc::modeStays;
}


// `getInterfaceOfCursor` returns the game interface that holds `cursor`. The cursor update
// receives the input object at offset `interfaceInput` inside the interface.
void *getInterfaceOfCursor(void *cursor) {
    void *gameInterface = static_cast<char *>(cursor) - gc::interfaceInput;
    return gameInterface;
}


// `findSelectedKinds` returns whether the selected squads include ground squads, and whether they
// include aircraft squads.
tuple<bool, bool> findSelectedKinds(const void *gameInterface) {
    bool hasGround = false;
    bool hasAircraft = false;
    const void *node = gc::readPointer(gameInterface, gc::interfaceSquadList);
    while (node) {
        const void *squad = gc::readPointer(node, gc::nodeObject);
        node = gc::readPointer(node, gc::nodeNext);
        if (gc::readByte(squad, gc::clientSquadIsSelected) == 0)
            continue;
        int terrainClass = static_cast<int8_t>(gc::readByte(squad, gc::clientSquadTerrainClass));
        if (terrainClass == gc::aircraftTerrainClass)
            hasAircraft = true;
        else
            hasGround = true;
    }
    return {hasGround, hasAircraft};
}


// `findHoveredDropship` returns the center of the standing called dropship under the cursor, if
// one stands there and belongs to the player team or an allied team.
optional<V2> findHoveredDropship(const void *gameInterface) {
    V2 point = getCursorGroundPoint();
    if (point.x < 0 || point.y < 0)
        return nullopt;

    optional<tuple<V2, uint8_t>> standingShip = drop::findStanding(point);
    if (!standingShip)
        return nullopt;

    auto [center, team] = *standingShip;
    const void *player = gc::readPointer(gameInterface, gc::interfacePlayer);
    const void *playerTeamField = gc::getFieldAddress(player, gc::playerTeam);
    if (!gc::isAlliedTeam(&team, playerTeamField))
        return nullopt;
    return center;
}


// `drawDropshipRangeRings` draws, around the called dropship at `center`, the ground range for a
// selected ground squad and the aircraft range for a selected aircraft squad.
void drawDropshipRangeRings(V2 center,
                            bool hasGround,
                            bool hasAircraft,
                            game_tex::KeptTexture_ &KeptTexture,
                            CallRings_ &Rings) {

    void *texture = game_tex::getOrLoad(KeptTexture, rangeRingTexturePath);
    if (!texture)
        return;

    if (hasGround) {
        if (!Rings.groundRange)
            Rings.groundRange = gc::buildGroundRing(drop::groundRangeM);
        gc::drawGroundRing(Rings.groundRange, center.x, center.y, texture);
    }
    if (hasAircraft) {
        if (!Rings.aircraftRange)
            Rings.aircraftRange = gc::buildGroundRing(drop::aircraftRangeM);
        gc::drawGroundRing(Rings.aircraftRange, center.x, center.y, texture);
    }
}


// `hookCursorUpdate` shows the aiming or invalid cursor and the landing ring during the landing
// choice. Otherwise, it draws the range rings and the guard cursor over a called dropship.
void __thiscall hookCursorUpdate(void *cursor,
                                 uint32_t argument1,
                                 uint32_t terrainClass,
                                 uint32_t argument3,
                                 const void *minimap,
                                 uint32_t isOnInterface,
                                 const void *mode,
                                 uint32_t argument7) {

    const void *gameInterface = getInterfaceOfCursor(cursor);
    bool isNormalMode = gc::readInt(mode, gc::modeType) == gc::modeTypeNormal;
    bool isWaiting = isNormalMode && isLandingChoiceOn(gameInterface);

    // The cursor would show invalid where the selected squads cannot drive but a ship can land.
    if (isWaiting)
        terrainClass = noSelectionTerrainClass;
    Orig.cursorUpdate(cursor, argument1, terrainClass, argument3, minimap, isOnInterface, mode,
                      argument7);

    // The flag fills only the low byte of `isOnInterface`.
    bool isViewCursor = static_cast<uint8_t>(isOnInterface) == 0;
    bool isGroundShape = gc::readInt(cursor, gc::cursorShape) == gc::cursorShapeGround;

    // Outside the landing choice, the range rings show only over the game view.
    bool isRingCursor = !isWaiting && isNormalMode && isViewCursor;
    if (isRingCursor) {
        auto [hasGround, hasAircraft] = findSelectedKinds(gameInterface);
        bool hasSelection = hasGround || hasAircraft;
        optional<V2> center;
        if (hasSelection && drop::isCallOn())
            center = findHoveredDropship(gameInterface);
        if (center)
            drawDropshipRangeRings(*center, hasGround, hasAircraft, KeptRangeRingTexture,
                                   CallRings);
        fire::drawRings(gameInterface);

        // A right click there gives the guard order of dropship_guard.cpp; the cursor shows it.
        if (IsGuardClickOn && hasSelection && drop::isCalledUnderCursor(gameInterface))
            gc::writeInt(cursor, gc::cursorShape, gc::cursorShapeGuard);
    }

    // Only the ground shape is replaced; the other cursor shapes chosen by the game are left.
    if (!isWaiting || !isViewCursor || !isGroundShape)
        return;

    V2 point = getCursorGroundPoint();
    const char *problem = findLandingProblem(gameInterface, point, *CallConfig, IsCallPlacing);
    bool canLand = problem == nullptr;
    if (!canLand)
        gc::writeInt(cursor, gc::cursorShape, gc::cursorShapeInvalid);

    void *freeTexture = game_tex::getOrLoad(KeptFreeSpotTexture, freeSpotTexturePath);
    void *takenTexture = game_tex::getOrLoad(KeptTakenSpotTexture, takenSpotTexturePath);
    void *texture = canLand ? freeTexture : takenTexture;
    if (!texture)
        return;

    if (!CallRings.landing)
        CallRings.landing = gc::buildGroundRing(drop::calledDropshipObstacleM);
    gc::drawGroundRing(CallRings.landing, point.x, point.y, texture);
}


// `hookCollisionObjectConstruct` scales down the collision radius while the mod places a
// called dropship, and leaves all other collision objects as they are.
void *__thiscall hookCollisionObjectConstruct(void *object,
                                              float x,
                                              float height,
                                              float y,
                                              float radius,
                                              float size1,
                                              float size2,
                                              uint32_t flag1,
                                              uint32_t flag2,
                                              uint32_t flag3,
                                              uint32_t valueObject) {

    if (IsCallPlacing)
        radius *= drop::calledDropshipRadiusFactor;
    return Orig.collisionObjectConstruct(object, x, height, y, radius, size1, size2, flag1, flag2,
                                         flag3, valueObject);
}

}        // --------------------- END namespace ---------------------


// `drop::noteMapLoaded` gives the new map all its calls again.
void drop::noteMapLoaded() {
    CallState.usedCount = 0;
}


// `drop::isCallOn` tells whether `dropship_reinforce` is on. It reads the setting at each call,
// so that a change in the options reaches the installed hooks at the next map load.
bool drop::isCallOn() {
    return CallConfig->areCalledDropshipsOn;
}


// `drop::queueCallBadge` queues a badge with the calls left on the call button, if the widget
// update showed it since the previous overlay frame. The badge is queued in interface coordinates.
void drop::queueCallBadge() {
    if (!CallState.isButtonShown)
        return;

    CallState.isButtonShown = false;
    char text[countTextSize];
    snprintf(text, sizeof text, "%d", CallState.remainingCount);
    overlay::queueBadgeText(text, ButtonBox);
}


// `drop::installCallHooks` installs the cursor, call, reinforcement, heal, client model, and guard
// hooks, also with `dropship_reinforce` off. It logs failed hooks and stops at a required one.
void drop::installCallHooks(api::InstallHookFunction installGameHook,
                            const settings::ModConfig_ &Config) {

    CallConfig = &Config;

    // The force-fire range rings, which have no setting, need this hook also with the call off.
    Orig.cursorUpdate = mod::installTypedHook<&hookCursorUpdate>(
        installGameHook, gc::cursorUpdateAddress, gc::cursorUpdateStolenBytes);
    if (!Orig.cursorUpdate)
        mod::writeLog("dropship: hook of the cursor update failed: no aiming cursor for the "
                      "landing point and no force-fire range rings");

    // The reinforcement hook comes first: if it fails, the server hooks start with the
    // reinforcement turned off.
    bool isReinforcementOn = drop::installReinforceHook(installGameHook);
    if (!isReinforcementOn)
        mod::writeLog(
            "dropship: hook of the client member lists failed: no dropship reinforcement");

    // Only the server update hook is required; the heal needs no client member list hook.
    if (!drop::installServerHooks(installGameHook, isReinforcementOn))
        return;

    Orig.collisionObjectConstruct = mod::installTypedHook<&hookCollisionObjectConstruct>(
        installGameHook, gc::collisionObjectConstructAddress,
        gc::collisionObjectConstructStolenBytes);
    if (!Orig.collisionObjectConstruct)
        mod::writeLog(
            "dropship: hook of the collision object failed: called dropships have a 60 m radius");

    drop::installVisualHooks(installGameHook, Config);
    IsGuardClickOn = drop::installGuardHooks(installGameHook);

    // Interface hooks; the call needs both normal mode handlers.
    Orig.widgetUpdate = mod::installTypedHook<&hookWidgetUpdate>(
        installGameHook, gc::widgetUpdateAddress, gc::widgetUpdateStolenBytes);
    if (!Orig.widgetUpdate)
        mod::writeLog(
            "dropship: hook of the widget update failed: hidden dropship buttons are not shown");
    Orig.normalModeInput = mod::installTypedHook<&hookNormalModeInput>(
        installGameHook, gc::normalModeInputAddress, gc::normalModeInputStolenBytes);
    if (!Orig.normalModeInput) {
        mod::writeLog("dropship: hook of the normal mode input failed: no dropship call");
        return;
    }
    Orig.normalModeEvents = mod::installTypedHook<&hookNormalModeEvents>(
        installGameHook, gc::normalModeEventsAddress, gc::normalModeEventsStolenBytes);
    if (!Orig.normalModeEvents) {
        mod::writeLog("dropship: hook of the normal mode events failed: no dropship call");
        return;
    }
}
