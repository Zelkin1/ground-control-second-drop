// Group focus: a double press of a group key (1 to 0) selects the group as in the base game, and
// then centers the camera on one of its squads, no farther than the game's tracking camera at
// its largest zoom level, with the turn and tilt unchanged, and follows the squad until
// another camera move. In a group of several squads, each further double press of the same key
// moves the camera to the next squad. Where this game runs the server, the camera centers on the
// APC that carries a squad instead of the squad.
//
// During the follow, a turn or tilt input orbits the camera around the unit, and each mouse
// wheel step moves it to the game's tracking camera distance at the next zoom level. In every
// camera mode, the mouse wheel zoom is inverted.
//
// Settings:
// - `camera_zoom_range` on: the zoom steps have three close levels, at heights of 15, 50, and
//   130 m, in place of the five game levels.
//
// Hexadecimal numbers in parentheses are code and data addresses in gc.exe, and `+0x...` values
// are byte offsets in game objects. docs/game/camera.md describes the camera fields and the
// camera functions of the game.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <windows.h>

#include "mod.h"
#include "interface.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_entities.h"
#include "gc_input.h"
#include "gc_interface.h"
#include "gc_path_search.h"
#include "gc_camera.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "fast_math.h"

using namespace std;

namespace {

// `gc::setCameraTarget` flags: the view moves at once, and the camera height is added.
constexpr bool isMoveSmooth = false;
constexpr bool isHeightAdded = true;
// Shortest follow distance, a mod choice, so that the orbit distance is positive.
constexpr float minFocusDistanceM = 5.0f;
// Ease rate of the follow distance, the game's rate for the camera point (docs/game/camera.md).
constexpr float zoomEasePerSec = gc::cameraPointEasePerSec;
// Camera target shifts up to this distance from the mod's most recent target count as no move.
constexpr float followTargetToleranceM = 0.01f;
// Lowest tilt that `getViewTilt` returns, about 6 degrees, a mod choice.
constexpr float minViewTiltRad = 0.1f;
constexpr int maxListedSquads = 64;        // bound of the local array; game limit unknown
constexpr int noGroup = -1;                // no group key pressed yet
// Longest gap in a double press; the 500 ms Windows double click could join separate selections.
constexpr uint32_t maxPressGapMs = 300;

// The two zoom level tables that `applyZoomLevels` writes, with the largest level last.
struct ZoomLevels_ {
    array<float, gc::zoomLevelCount> heights;             // camera heights
    array<float, gc::zoomLevelCount> trackingDist;        // tracking camera distances
};

// Base game zoom levels, written back by `applyZoomLevels` while `camera_zoom_range` is off.
constexpr ZoomLevels_ gameZoomLevels = {
    .heights = gc::defaultZoomHeights,
    .trackingDist = gc::defaultTrackingDistances,
};

// Close levels of `camera_zoom_range`, a mod choice; a repeated height acts as one zoom level.
constexpr ZoomLevels_ closeZoomLevels = {
    .heights = {15, 15, 50, 130, 130},
    .trackingDist = {23.75f, 23.75f, 50, 107.5f, 107.5f},        // interpolated game values
};

// Trampolines to the original game functions, set by `focus::installHook`.
struct Originals_ {
    gc::CameraKeysFunction cameraKeys = nullptr;
    gc::SelectGroupFunction selectGroup = nullptr;
    gc::CameraUpdateFunction cameraUpdate = nullptr;
};

// Group key presses timed by `hookSelectGroup`, and the squad cycle of the double presses.
struct GroupPresses_ {
    // The most recent group key press, timed with `GetTickCount`.
    int pressedGroupIndex = noGroup;
    uint32_t pressMs = 0;
    // Group cycled by the double presses, and the index in `listGroupSquads` of the next squad.
    int cycledGroupIndex = noGroup;
    int nextSquadIndex = 0;
};

// Camera follow of a squad of the in-game interface, ended by a camera move of other code.
struct CameraFollow_ {
    bool isOn = false;           // whether the follow runs
    float dist = 0;              // distance from the unit along the line of sight
    float targetDist = 0;        // distance that `dist` eases toward
    float zoomHeight = 0;        // camera height that the game's zoom set
    float modTargetX = 0;        // x of the target that the mod set most recently
    float modTargetY = 0;        // y of that target
    int squadNumber = 0;         // followed squad, found by number at each update
};

constinit Originals_ Orig;
constinit GroupPresses_ GroupPresses;
constinit CameraFollow_ CameraFollow;        // follow of the focused squad

constinit const settings::ModConfig_ *ZoomConfig = nullptr;        // read at each key camera call


// `findSquad` returns the squad with the number `squadNumber` in the interface squad list, or
// null when there is none.
void *findSquad(const void *gameInterface, int squadNumber) {
    const void *node = gc::readPointer(gameInterface, gc::interfaceSquadList);
    while (node) {
        void *squad = gc::readPointer(node, gc::nodeObject);
        if (gc::readByte(squad, gc::clientSquadNumber) == squadNumber)
            return squad;
        node = gc::readPointer(node, gc::nodeNext);
    }
    return nullptr;
}


// `listGroupSquads` fills `squads` with the nonempty squads of group `index` also selected by
// the group selection (0x4b8520), in list order, and returns their count.
int listGroupSquads(const void *gameInterface, int index, span<void *> squads) {
    // One byte per squad number, nonzero when the squad is selectable.
    const uint8_t *squadsSelectableFlags = gc::getSquadsSelectableFlags();
    int offset = gc::interfaceGroups + index * gc::groupBytes;
    const void *node = gc::readPointer(gameInterface, offset);

    int count = 0;
    while (node && count < ssize(squads)) {
        int squadNumber = gc::readByte(node, gc::groupNodeSquadNumber);
        void *squad = nullptr;
        if (squadsSelectableFlags[squadNumber] != 0)
            squad = findSquad(gameInterface, squadNumber);

        if (squad && gc::hasMembers(squad)) {
            squads[count] = squad;
            count++;
        }
        node = gc::readPointer(node, gc::groupNodeNext);
    }
    return count;
}


// `stopCameraMotion` sets the free angles to the angles on screen and drops the pending scroll,
// so that the free camera update (0x4c1380) neither turns nor scrolls the view.
void stopCameraMotion(void *camera) {
    gc::writeFloat(camera, gc::cameraTilt, gc::readFloat(camera, gc::cameraShownTilt));
    gc::writeFloat(camera, gc::cameraYaw, gc::readFloat(camera, gc::cameraShownYaw));
    gc::writeFloat(camera, gc::cameraScrollDistanceX, 0);
    gc::writeFloat(camera, gc::cameraScrollDistanceY, 0);
}


// `getViewTilt` returns the camera tilt at `offset`, the free or the shown tilt, replaced by
// `minViewTiltRad` when the tilt does not look down at the ground.
float getViewTilt(const void *camera, int offset) {
    float tilt = gc::readFloat(camera, offset);

    // Tilts from 0 to pi/2 look down; others would put the camera at or below the unit height.
    bool isUsable = tilt > minViewTiltRad && tilt <= pi / 2;
    if (!isUsable)
        tilt = minViewTiltRad;
    return tilt;
}


// `measureViewDist` returns the distance from the camera to the ground in the view center,
// along the line of sight given by `yaw` and `tilt`.
float measureViewDist(const void *camera, float yaw, float tilt) {
    // The camera height above the ground under the camera gives the view center for flat ground.
    float tiltSine = sin(tilt);
    float flatDist = gc::readFloat(camera, gc::cameraHeight) / tiltSine;
    float aheadDist = flatDist * cos(tilt);
    float centerX = gc::readFloat(camera, gc::cameraPointX) - sin(yaw) * aheadDist;
    float centerY = gc::readFloat(camera, gc::cameraPointY) - cos(yaw) * aheadDist;

    // The height floor makes the distance positive also for a view center above the camera point.
    float groundHeight = gc::getGroundHeight(centerX, centerY);
    float drop = gc::readFloat(camera, gc::cameraPointAltitude) - groundHeight;
    float viewDist = fmax(drop, gc::minCameraHeightM) / tiltSine;
    return viewDist;
}


// `getMaxViewDist` returns the tracking camera distance at the largest zoom level, from the
// zoom level tables in the game interface.
float getMaxViewDist(const void *gameInterface) {
    float height = gc::readFloat(gameInterface, gc::interfaceLargestZoomHeight);
    float trackingDist = gc::readFloat(gameInterface, gc::interfaceLargestTrackingDistance);
    float maxDist = hypot(height, trackingDist);
    return maxDist;
}


// `findFocusEntityId` returns the id of the entity that the camera centers on for the client
// squad `squad`: the APC that carries its first member, or else that member.
int findFocusEntityId(void *squad) {
    // Only server entities point to their APC, and a game that runs no server has none.
    int memberId = gc::getFirstMember(squad);
    void *session = gc::findServerSession();
    if (!session)
        return memberId;

    const void *serverSquad = gc::findServerSquad(session, gc::readU16(squad, gc::clientSquadId));
    if (!serverSquad)
        return memberId;

    // Server and client entities share their ids.
    for (const void *member : gc::getSquadMembers(serverSquad)) {
        if (gc::readU16(member, gc::entityId) != memberId)
            continue;
        const void *carrier = gc::readPointer(member, gc::entityCarrier);
        if (carrier) {
            int carrierId = gc::readU16(carrier, gc::entityId);
            return carrierId;
        }
        return memberId;
    }
    return memberId;
}


// `stopFollow` ends the follow and logs `reason`.
void stopFollow(CameraFollow_ &Follow, const char *reason) {
    Follow.isOn = false;
    mod::writeLog("group_focus: group camera follow stopped: %s", reason);
}


// `isCameraMovedElsewhere` tells whether other code moved the camera since the mod set it, by a
// scroll input (the key camera 0x4b0060) or a target move (such as a minimap click).
bool isCameraMovedElsewhere(const void *camera, const CameraFollow_ &Follow) {
    bool isScrolled = gc::readFloat(camera, gc::cameraScrollDistanceX) != 0 ||
                      gc::readFloat(camera, gc::cameraScrollDistanceY) != 0;

    float dx = gc::readFloat(camera, gc::cameraTargetX) - Follow.modTargetX;
    float dy = gc::readFloat(camera, gc::cameraTargetY) - Follow.modTargetY;
    bool isMoved = abs(dx) > followTargetToleranceM || abs(dy) > followTargetToleranceM;

    bool isMovedElsewhere = isScrolled || isMoved;
    return isMovedElsewhere;
}


// `moveCamera` puts the camera `Follow.dist` from `entity` along the line of sight given by
// `yaw` and `tilt`, with the unit in the view center. The camera point moves at once.
//
//   Side view, in the vertical plane through the unit and the camera:
//
//                         camera o
//                              . |
//        Follow.dist        .    |  Follow.dist * sin(tilt)
//                        .       |
//                     .  tilt    |
//               unit *-----------+ target, under the camera
//                    |<--------->|
//                    Follow.dist * cos(tilt), along (sin(yaw), cos(yaw))
//
void moveCamera(void *camera, CameraFollow_ &Follow, const void *entity, float yaw, float tilt) {
    float dist = Follow.dist;
    float groundDist = dist * cos(tilt);
    // The shown position of the unit holds its x coordinate, height, and y coordinate.
    const float *shownPos = gc::getFieldAddress(entity, gc::clientEntityShownPosition);
    float targetX = shownPos[0] + sin(yaw) * groundDist;
    float targetY = shownPos[2] + cos(yaw) * groundDist;

    float groundHeight = gc::getGroundHeight(targetX, targetY);
    float altitude = shownPos[1] + dist * sin(tilt);

    // The camera update (0x4c09d0) raises a lower height the same way.
    float height = fmax(altitude - groundHeight, gc::minCameraHeightM);
    gc::writeFloat(camera, gc::cameraHeight, height);
    gc::setCameraTarget(camera, targetX, groundHeight, targetY, isMoveSmooth, isHeightAdded);

    // `isCameraMovedElsewhere` compares these with the target in the next frame.
    Follow.modTargetX = targetX;
    Follow.modTargetY = targetY;
}


// `updateFollow` moves the camera of `gameInterface` with the followed squad's first member or
// its APC, before each camera update. It stops at another camera move, or without squad units.
void updateFollow(const void *gameInterface, void *camera, CameraFollow_ &Follow) {
    // Another mode means, for example, that a double click on a squad started the game's tracking.
    if (gc::readInt(camera, gc::cameraMode) != gc::freeCameraMode) {
        stopFollow(Follow, "the game camera mode changed");
        return;
    }
    if (isCameraMovedElsewhere(camera, Follow)) {
        stopFollow(Follow, "the camera was moved");
        return;
    }
    // Finding the squad by number in each frame avoids a stored pointer to a freed squad.
    void *squad = findSquad(gameInterface, Follow.squadNumber);
    if (!squad || !gc::hasMembers(squad)) {
        stopFollow(Follow, "the squad has no units");
        return;
    }
    // A new first member, or the APC after boarding, is orbited at the same distance and angles.
    const void *entity = gc::findClientEntity(findFocusEntityId(squad));
    if (!entity) {
        stopFollow(Follow, "the followed unit is gone");
        return;
    }
    // The shown angles keep the unit in the view center while the view on screen turns.
    float yaw = gc::readFloat(camera, gc::cameraShownYaw);
    float tilt = getViewTilt(camera, gc::cameraShownTilt);

    // A camera height change since the previous frame is a zoom input (wheel step or zoom keys).
    float height = gc::readFloat(camera, gc::cameraHeight);
    if (height != Follow.zoomHeight) {
        // Unlike a step added to `Follow.dist`, a level distance never passes the largest level.
        float trackingDist = gc::readFloat(camera, gc::cameraTrackingDistance);
        float levelDist = hypot(height, trackingDist);
        Follow.targetDist = fmax(levelDist, minFocusDistanceM);
    }
    Follow.zoomHeight = height;

    // An ease factor above 1, after a long frame, would overshoot `Follow.targetDist`.
    double frameSec = gc::readDouble(gc::readSettings(), gc::settingsFrameSec);
    float ease = fmin(zoomEasePerSec * static_cast<float>(frameSec), 1.0f);
    Follow.dist += (Follow.targetDist - Follow.dist) * ease;
    moveCamera(camera, Follow, entity, yaw, tilt);
}


// `hookCameraUpdate` replaces the camera update (0x4c09d0). During the follow, it moves the
// camera with the squad before the game's update, and restores the game's camera height after.
void __thiscall hookCameraUpdate(void *camera) {
    // The game frees its interfaces with their page, so that each call looks them up again.
    const void *gameInterface = gc::findIngameInterface();
    void *followedCamera = nullptr;
    if (gameInterface)
        followedCamera = gc::getFieldAddress(gameInterface, gc::interfaceCamera);

    bool isFollowed = CameraFollow.isOn && followedCamera != nullptr && camera == followedCamera;
    if (isFollowed)
        updateFollow(gameInterface, camera, CameraFollow);
    Orig.cameraUpdate(camera);

    // A zoom step from the follow height, just off a zoom level, would only reach that level.
    if (isFollowed && CameraFollow.isOn)
        gc::writeFloat(camera, gc::cameraHeight, CameraFollow.zoomHeight);
}


// `startFollow` centers the view on `entityId` and follows squad `squadNumber`, or returns false
// when that entity is missing. It leaves the turn and tilt that squad tracking (0x4c0fd0) resets.
[[nodiscard]] bool startFollow(void *gameInterface,
                               int squadNumber,
                               int entityId,
                               CameraFollow_ &Follow) {

    // The game also checks the table entry for null before it reads the entity.
    const void *entity = gc::findClientEntity(entityId);
    if (!entity)
        return false;

    // Free mode ends any squad tracking, which would keep moving the camera with the tracked unit.
    gc::setFreeCameraMode(gameInterface);

    // `gc::setFreeCameraMode` overwrites the free angles of a tracking camera with its tracking
    // angles.
    void *camera = gc::getFieldAddress(gameInterface, gc::interfaceCamera);
    stopCameraMotion(camera);
    float yaw = gc::readFloat(camera, gc::cameraYaw);
    float tilt = getViewTilt(camera, gc::cameraTilt);

    // The unit is centered at `viewDist` on any ground; a closer camera is not moved back.
    float currentDist = measureViewDist(camera, yaw, tilt);
    float viewDist = fmin(currentDist, getMaxViewDist(gameInterface));
    Follow = CameraFollow_{
        .isOn = true,
        .dist = viewDist,
        .targetDist = viewDist,
        .squadNumber = squadNumber,
    };

    // TODO: confirm that no zoom snap or map edge shift undoes this move or stops the follow.
    moveCamera(camera, Follow, entity, yaw, tilt);

    // The target setter does not change the camera height that `moveCamera` wrote.
    Follow.zoomHeight = gc::readFloat(camera, gc::cameraHeight);
    return true;
}


// `focusGroupSquad` centers the camera on the next squad of group `groupIndex`, at its first
// unit or the APC that carries that unit, and follows that squad. `Presses` holds the cycle.
void focusGroupSquad(void *gameInterface,
                     int groupIndex,
                     GroupPresses_ &Presses,
                     CameraFollow_ &Follow) {

    array<void *, maxListedSquads> squads;
    int count = listGroupSquads(gameInterface, groupIndex, squads);
    if (count == 0)
        return;

    // The modulo wraps after the last squad, and bounds the index when the group lost squads.
    if (groupIndex != Presses.cycledGroupIndex)
        Presses.nextSquadIndex = 0;
    int squadIndex = Presses.nextSquadIndex % count;
    Presses.cycledGroupIndex = groupIndex;
    Presses.nextSquadIndex = squadIndex + 1;

    // Squads from `listGroupSquads` have members, so that their first member id is valid.
    int entityId = findFocusEntityId(squads[squadIndex]);
    int squadNumber = gc::readByte(squads[squadIndex], gc::clientSquadNumber);
    if (startFollow(gameInterface, squadNumber, entityId, Follow))
        mod::writeLog("group_focus: group %d double press: camera on squad %d of %d", groupIndex,
                      squadIndex + 1, count);
}


// `hookSelectGroup` replaces the game's group selection (0x4b8520). It runs that selection
// unchanged, then moves the camera to a squad of the group on a double press.
void __thiscall hookSelectGroup(void *gameInterface, unsigned gameGroupIndex, int isNewSelection) {

    Orig.selectGroup(gameInterface, gameGroupIndex, isNewSelection);
    int groupIndex = static_cast<int>(gameGroupIndex);

    // A third quick press counts as another double press.
    uint32_t nowMs = GetTickCount();
    bool isSameGroup = groupIndex == GroupPresses.pressedGroupIndex;
    bool isQuick = nowMs - GroupPresses.pressMs <= maxPressGapMs;
    GroupPresses.pressedGroupIndex = groupIndex;
    GroupPresses.pressMs = nowMs;

    // The game's group selection and double click check these flags, which tutorials clear.
    bool isSelectAllowed = gc::isSelectAllowed();
    bool isTrackingAllowed = gc::isCameraMoveAllowed() && gc::isSquadTrackingAllowed();
    bool canFocus = isSelectAllowed && isTrackingAllowed;
    if (isSameGroup && isQuick && canFocus)
        focusGroupSquad(gameInterface, groupIndex, GroupPresses, CameraFollow);
}


// `applyZoomLevels` writes the zoom level tables that `isCloseRange` picks into the game
// interface, and with the close levels, clamps the camera height to their range.
void applyZoomLevels(void *gameInterface, bool isCloseRange) {
    // Without `isCloseRange`, the game levels replace the close levels written by earlier calls.
    const ZoomLevels_ &Levels = isCloseRange ? closeZoomLevels : gameZoomLevels;
    void *heightTable = gc::getFieldAddress(gameInterface, gc::interfaceZoomHeights);
    void *distTable = gc::getFieldAddress(gameInterface, gc::interfaceTrackingDistances);
    memcpy(heightTable, Levels.heights.data(), sizeof Levels.heights);
    memcpy(distTable, Levels.trackingDist.data(), sizeof Levels.trackingDist);
    if (!isCloseRange)
        return;

    // Continuous zoom keys and the mission start can leave the height outside the close levels.
    void *camera = gc::getFieldAddress(gameInterface, gc::interfaceCamera);
    float height = gc::readFloat(camera, gc::cameraHeight);
    float lowest = Levels.heights.front();
    float highest = Levels.heights.back();

    // `fmax` replaces a NaN height with `lowest`, where `clamp` would keep the NaN.
    float limited = fmin(fmax(height, lowest), highest);
    if (limited != height)
        gc::writeFloat(camera, gc::cameraHeight, limited);
}


// `hookCameraKeys` replaces the game's key camera (0x4b0060), applies the zoom levels of
// `camera_zoom_range`, and inverts the mouse wheel zoom around the game call.
void __thiscall hookCameraKeys(void *gameInterface) {
    bool isCloseRange = ZoomConfig->isCameraZoomRangeOn;
    applyZoomLevels(gameInterface, isCloseRange);
    void *mouse = gc::readMouse();
    if (!mouse) {
        Orig.cameraKeys(gameInterface);
        return;
    }
    // Swap the stored wheel direction, not the zoom steps, which the zoom keys also run.
    int gameDirection = gc::readByte(mouse, gc::mouseWheelDirection);
    bool isWheelStep = gameDirection == gc::wheelUp || gameDirection == gc::wheelDown;
    if (isWheelStep) {
        int otherDirection = gameDirection == gc::wheelUp ? gc::wheelDown : gc::wheelUp;
        gc::writeByte(mouse, gc::mouseWheelDirection, otherDirection);
    }
    Orig.cameraKeys(gameInterface);
    gc::writeByte(mouse, gc::mouseWheelDirection, gameDirection);
}

}        // --------------------- END namespace ---------------------


// `focus::noteMapLoaded` stops the follow without a log line.
void focus::noteMapLoaded() {
    CameraFollow.isOn = false;
}


// `focus::installHook` hooks the key camera for the zoom, then the group selection and, if that
// hook succeeds, the camera update for the squad follow.
void focus::installHook(api::InstallHookFunction installGameHook,
                        const settings::ModConfig_ &Config) {
    ZoomConfig = &Config;
    Orig.cameraKeys = mod::installTypedHook<&hookCameraKeys>(
        installGameHook, gc::cameraKeysAddress, gc::cameraKeysStolenBytes);
    if (!Orig.cameraKeys)
        mod::writeLog("group_focus: hook of the key camera failed: the zoom levels and the zoom "
                      "direction of the mouse wheel are not changed");
    Orig.selectGroup = mod::installTypedHook<&hookSelectGroup>(
        installGameHook, gc::selectGroupAddress, gc::selectGroupStolenBytes);
    if (!Orig.selectGroup) {
        mod::writeLog("group_focus: hook of the group selection failed: the game handles the "
                      "group keys");
        return;
    }
    Orig.cameraUpdate = mod::installTypedHook<&hookCameraUpdate>(
        installGameHook, gc::cameraUpdateAddress, gc::cameraUpdateStolenBytes);
    if (!Orig.cameraUpdate)
        mod::writeLog("group_focus: hook of the camera update failed: the camera does not "
                      "follow the squad");
}
