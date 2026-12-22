#pragma once

#include <array>
#include <cstddef>

#include "game_object.h"

namespace gc {

constexpr uintptr_t selectSquadsAddress = 0x4aee70;
constexpr uintptr_t pickNearestAddress = 0x4af660;
constexpr int pickNearestStolenBytes = 7;
constexpr uintptr_t setCursorEntityAddress = 0x4af810;
constexpr uintptr_t groupPositionsAddress = 0x4b1020;
constexpr int groupPositionsStolenBytes = 7;
constexpr uintptr_t widgetUpdateAddress = 0x4b1f10;
constexpr int widgetUpdateStolenBytes = 7;
constexpr uintptr_t orderBuilderAddress = 0x4b6f90;
constexpr int orderBuilderStolenBytes = 7;
constexpr uintptr_t selectGroupAddress = 0x4b8520;
constexpr int selectGroupStolenBytes = 6;
constexpr uintptr_t placeCountdownAddress = 0x4b8b90;
constexpr uintptr_t cursorUpdateAddress = 0x4c2690;
constexpr int cursorUpdateStolenBytes = 7;
constexpr uintptr_t addAnnouncementAddress = 0x4c2f50;
constexpr uintptr_t markerSetTextureAddress = 0x4c35b0;
constexpr uintptr_t markerSetPositionAddress = 0x4c3600;
constexpr uintptr_t markerConstructAddress = 0x4c73d0;
constexpr uintptr_t markerDrawAddress = 0x4c7470;
constexpr uintptr_t minimapWidthAddress = 0x4c8ea0;
constexpr uintptr_t minimapHeightAddress = 0x4c8eb0;
constexpr uintptr_t minimapPositionAddress = 0x4c8ec0;
constexpr uintptr_t drawMinimapAddress = 0x4c92f0;
constexpr int drawMinimapStolenBytes = 6;
constexpr uintptr_t baseSetPositionAddress = 0x4cc850;
constexpr uintptr_t normalModeInputAddress = 0x4d04b0;
constexpr int normalModeInputStolenBytes = 6;
constexpr uintptr_t normalModeKeysAddress = 0x4d04d0;
constexpr uintptr_t viewMouseAddress = 0x4d09f0;
constexpr int viewMouseStolenBytes = 7;
constexpr uintptr_t normalModeEventsAddress = 0x4d0f70;
constexpr int normalModeEventsStolenBytes = 7;

using SelectSquadsFunction = void(__thiscall *)(void *gameInterface,
                                                int squadNumber,
                                                int isSelected);

using PickNearestFunction = void(__thiscall *)(void *gameInterface, float radius);
using SetCursorEntityFunction = void(__thiscall *)(void *gameInterface, unsigned entityId);
using GroupPositionsFunction = void(__thiscall *)(void *gameInterface);
using WidgetUpdateFunction = void(__thiscall *)(void *gameInterface);

using OrderBuilderFunction = void(__thiscall *)(void *gameInterface,
                                                uint32_t entityId,
                                                void *order);

using SelectGroupFunction = void(__thiscall *)(void *gameInterface,
                                               unsigned groupIndex,
                                               int isNewSelection);

using PlaceCountdownFunction = void(__thiscall *)(void *gameInterface, int isTop);

using CursorUpdateFunction = void(__thiscall *)(void *cursor,
                                                uint32_t argument1,
                                                uint32_t terrainClass,
                                                uint32_t argument3,
                                                const void *minimap,
                                                uint32_t isOnInterface,
                                                const void *interfaceMode,
                                                uint32_t argument7);

using AddAnnouncementFunction = unsigned(__thiscall *)(void *queue, unsigned announcement);
using MinimapSizeFunction = int(__thiscall *)(void *minimap, int state);
using MinimapPositionFunction = int *(__thiscall *)(void *minimap, int state);

struct Minimap_;

using DrawMinimapFunction = void(__thiscall *)(Minimap_ *MapWidget);

using ModeHandlerFunction = int(__thiscall *)(void *interfaceMode, void *order);
using ViewMouseFunction = void(__thiscall *)(void *viewHandler, void *order);

constexpr uintptr_t leftClickMovementAddress = 0x67773c;
constexpr uintptr_t cameraMoveAllowedAddress = 0x67d0c4;
constexpr uintptr_t tiltAllowedAddress = 0x67d0c5;
constexpr uintptr_t yawAllowedAddress = 0x67d0c6;
constexpr uintptr_t squadTrackingAllowedAddress = 0x67d0c7;
constexpr uintptr_t selectAllowedAddress = 0x67d0c8;
constexpr uintptr_t extraButtonOffsetsAddress = 0x6e61e0;
constexpr uintptr_t cursorPointAddress = 0x6e7748;
constexpr uintptr_t ringShapePointerAddress = 0x6e7770;
constexpr uintptr_t minimapSizesAddress = 0x6eb028;
constexpr uintptr_t squadsSelectableFlagsAddress = 0x6eb09c;
constexpr int interfaceInput = 4;
constexpr int interfaceFont = 0x19c;
constexpr int interfaceSquadList = 0x1a4;
constexpr int interfacePlayer = 0x1b8;
constexpr int interfaceCamera = 0x1c4;
constexpr int interfaceUpperCharge = 0x8bc;
constexpr int interfaceLowerCharge = 0x8c0;
constexpr int interfaceDropshipButtons = 0x8c4;
constexpr int interfaceDropshipButtonCount = 0x8d0;
constexpr int interfaceClickedDropshipButton = 0x8d4;
constexpr int interfaceMinimap = 0x8e0;
constexpr int interfaceTaskbar = 0x8e4;
constexpr int interfaceOptionsButton = 0x8ec;
constexpr int interfaceResumeButton = 0x8f0;
constexpr int interfaceExitButton = 0x8f4;
constexpr int interfaceConfirmButton = 0x8f8;
constexpr int interfaceYesButton = 0x8fc;
constexpr int interfaceNoButton = 0x900;
constexpr int interfaceLargeMapButton = 0x904;
constexpr int interfaceSmallMapButton = 0x908;
constexpr int interfaceExtraButtons = 0x92c;
constexpr int interfaceFeedbackText = 0x990;
constexpr int interfaceTooltip = 0x998;
constexpr int interfaceTeamInfo = 0x99c;
constexpr int interfaceChatBox = 0x9a0;
constexpr int interfaceCountdown = 0x9a4;
constexpr int interfaceNextButton = 0x9a8;
constexpr int interfaceZoomHeights = 0x9bc;
constexpr int interfaceLargestZoomHeight = 0x9cc;
constexpr int interfaceTrackingDistances = 0x9d0;
constexpr int interfaceLargestTrackingDistance = 0x9e0;
constexpr int interfaceCursorEntityId = 0x9e4;
constexpr int interfaceEventCount = 0x9f4;
constexpr int interfaceAnnouncements = 0x10c8c;
constexpr int interfaceOrderPoint = 0x10cb8;
constexpr int interfaceFacing = 0x10cc8;
constexpr int interfacePositionList = 0x10cd0;
constexpr int interfacePositionCount = 0x10cdc;
constexpr int interfaceIsBoxOpen = 0x10d04;
constexpr int interfaceIsSelectBox = 0x10d05;
constexpr int interfaceIsBoxDragged = 0x10d10;
constexpr int interfaceGroups = 0x10d40;
constexpr int interfaceLoweringState = 0x10de8;
constexpr int interfaceLoweringFactor = 0x10dec;
constexpr int loweringStateLowered = 1;
constexpr int loweringStateRising = 2;
constexpr int announcementEnteringAtmosphere = 1;
constexpr int playerFaction = 8;
constexpr int playerTeam = 0xd;
constexpr int zoomLevelCount = 5;
constexpr std::array<float, zoomLevelCount> defaultZoomHeights = {2.5f, 10, 50, 100, 180};
constexpr std::array<float, zoomLevelCount> defaultTrackingDistances = {5, 20, 50, 100, 120};
constexpr int groupBytes = 0x10;
constexpr int groupNodeSquadNumber = 0;
constexpr int groupNodeNext = 4;
constexpr int pointY = 4;
constexpr int ingameWidgetX = 8;
constexpr int ingameWidgetY = 0xc;
constexpr int ingameWidgetWidth = 0x10;
constexpr int ingameWidgetHeight = 0x14;
constexpr int widgetSetPositionSlot = 1;
constexpr int widgetGetWidthSlot = 3;
constexpr int widgetGetHeightSlot = 4;

using SetPositionFunction = void(__thiscall *)(void *widget, int x, int y);
using GetSizeFunction = int(__thiscall *)(void *widget);

constexpr int buttonIsShown = 0x21;
constexpr int buttonIsActive = 0x24;
constexpr int buttonSquadPanel = 0x78;
constexpr int buttonSquadIcons = 0x7c;
constexpr int squadIconState = 0x59;
constexpr int squadIconStateAboard = 0xff;
constexpr int extraButtonCount = 25;
constexpr int smallMinimapX = 0x10;
constexpr int smallMinimapBottomGap = 0x90;
constexpr int largeMinimapWidth = 0x160;
constexpr int largeMinimapY = 0x10;
constexpr int optionsButtonTopGap = 0x10;
constexpr int chargeRightGap = 0x2a;
constexpr int lowerChargeBottomGap = 0x30;
constexpr int upperChargeBottomGap = 0x50;
constexpr int nextButtonGap = 8;
constexpr int countdownTopY = 8;
constexpr int teamInfoWidth = 0x150;
constexpr int teamInfoY = 0x8a;
constexpr int chatBoxY = 0;
constexpr int minimapSmallImage = 4;
constexpr int minimapMapLeftM = 0x24;
constexpr int minimapMapBottomM = 0x28;
constexpr int minimapMapSideM = 0x2c;
constexpr int minimapState = 0x40;
constexpr int minimapLargeImage = 0x11c;
constexpr int minimapStateSmall = 0;
constexpr int minimapStateLarge = 1;
constexpr int minimapSizeBytes = 8;
constexpr int minimapSizeWidthPixels = 0;
constexpr int minimapSizeHeightPixels = 4;
constexpr int allSquadsNumber = -1;
constexpr int viewHandlerInterface = 4;
constexpr int modeInterface = 4;
constexpr int modeType = 8;
constexpr int modeTypeNormal = 2;
constexpr int modeStays = 7;
constexpr int modeDrop = 3;
constexpr int cursorShape = 0;
constexpr int cursorShapeInvalid = 1;
constexpr int cursorShapeGround = 2;
constexpr int cursorShapeGuard = 12;
constexpr gc::Field_<int> interfaceCursorShape{.offset = interfaceInput + cursorShape};

struct Image2d_;

struct Player_ {
    std::byte gap1[0xd];
    uint8_t team;
};

struct Interface_ {
    std::byte gap1[0x1b8];
    Player_ *player;
};

struct Minimap_ {
    std::byte gap1[4];
    Image2d_ *smallImage;
    int widgetX;
    int widgetY;
    std::byte gap2[0x14];
    float mapLeftM;
    float mapBottomM;
    float mapSideM;
    std::byte gap3[0x10];
    int state;
    std::byte gap4[0xd8];
    Image2d_ *largeImage;
};

struct MinimapSize_ {
    float widthPixels;
    float heightPixels;
};

static_assert(offsetof(Player_, team) == playerTeam);
static_assert(offsetof(Interface_, player) == interfacePlayer);
static_assert(offsetof(Minimap_, smallImage) == minimapSmallImage);
static_assert(offsetof(Minimap_, widgetX) == ingameWidgetX);
static_assert(offsetof(Minimap_, widgetY) == ingameWidgetY);
static_assert(offsetof(Minimap_, mapLeftM) == minimapMapLeftM);
static_assert(offsetof(Minimap_, mapBottomM) == minimapMapBottomM);
static_assert(offsetof(Minimap_, mapSideM) == minimapMapSideM);
static_assert(offsetof(Minimap_, state) == minimapState);
static_assert(offsetof(Minimap_, largeImage) == minimapLargeImage);
static_assert(offsetof(MinimapSize_, widthPixels) == minimapSizeWidthPixels);
static_assert(offsetof(MinimapSize_, heightPixels) == minimapSizeHeightPixels);
static_assert(sizeof(MinimapSize_) == minimapSizeBytes);


inline unsigned addAnnouncement(void *queue, unsigned announcement) {
    auto addToQueue = reinterpret_cast<AddAnnouncementFunction>(addAnnouncementAddress);
    unsigned result = addToQueue(queue, announcement);
    return result;
}


inline void storeWidgetPosition(void *widget, int x, int y) {
    reinterpret_cast<SetPositionFunction>(baseSetPositionAddress)(widget, x, y);
}


inline void setIngameWidgetPosition(void *widget, int x, int y) {
    readMethod<SetPositionFunction>(widget, widgetSetPositionSlot)(widget, x, y);
}


inline int getIngameWidth(void *widget) {
    int width = readMethod<GetSizeFunction>(widget, widgetGetWidthSlot)(widget);
    return width;
}


inline int getIngameHeight(void *widget) {
    int height = readMethod<GetSizeFunction>(widget, widgetGetHeightSlot)(widget);
    return height;
}


inline int getMinimapHeight(void *minimap, int state) {
    auto getHeight = reinterpret_cast<MinimapSizeFunction>(minimapHeightAddress);
    int height = getHeight(minimap, state);
    return height;
}


inline int *getMinimapPositionSlot(void *minimap, int state) {
    auto getPosition = reinterpret_cast<MinimapPositionFunction>(minimapPositionAddress);
    int *position = getPosition(minimap, state);
    return position;
}


inline int getMinimapWidth(void *minimap, int state) {
    auto getWidth = reinterpret_cast<MinimapSizeFunction>(minimapWidthAddress);
    int width = getWidth(minimap, state);
    return width;
}


inline int handleNormalModeKeys(void *interfaceMode, void *order) {
    auto handleKeys = reinterpret_cast<ModeHandlerFunction>(normalModeKeysAddress);
    int nextMode = handleKeys(interfaceMode, order);
    return nextMode;
}


inline void placeCountdown(void *gameInterface, bool isTop) {
    auto place = reinterpret_cast<PlaceCountdownFunction>(placeCountdownAddress);
    place(gameInterface, static_cast<int>(isTop));
}


inline void selectSquads(void *gameInterface, int squadNumber, bool isSelected) {
    auto select = reinterpret_cast<SelectSquadsFunction>(selectSquadsAddress);
    select(gameInterface, squadNumber, static_cast<int>(isSelected));
}


inline void setCursorEntity(void *gameInterface, unsigned id) {
    reinterpret_cast<SetCursorEntityFunction>(setCursorEntityAddress)(gameInterface, id);
}


inline const float *getCursorPoint() {
    auto point = reinterpret_cast<const float *>(cursorPointAddress);
    return point;
}


inline const int *getExtraButtonOffsets() {
    auto offsets = reinterpret_cast<const int *>(extraButtonOffsetsAddress);
    return offsets;
}


inline int *getLeftClickMovementSlot() {
    auto optionSlot = reinterpret_cast<int *>(leftClickMovementAddress);
    return optionSlot;
}


inline const uint8_t *getSquadsSelectableFlags() {
    auto flags = reinterpret_cast<const uint8_t *>(squadsSelectableFlagsAddress);
    return flags;
}


inline bool isCameraMoveAllowed() {
    bool isAllowed = readGlobal<uint8_t>(cameraMoveAllowedAddress) != 0;
    return isAllowed;
}


inline bool isTiltAllowed() {
    bool isAllowed = readGlobal<uint8_t>(tiltAllowedAddress) != 0;
    return isAllowed;
}


inline bool isSelectAllowed() {
    bool isAllowed = readGlobal<uint8_t>(selectAllowedAddress) != 0;
    return isAllowed;
}


inline bool isSquadTrackingAllowed() {
    bool isAllowed = readGlobal<uint8_t>(squadTrackingAllowedAddress) != 0;
    return isAllowed;
}


inline bool isYawAllowed() {
    bool isAllowed = readGlobal<uint8_t>(yawAllowedAddress) != 0;
    return isAllowed;
}


inline const MinimapSize_ *getMinimapSizeEntry(int state) {
    auto Sizes = reinterpret_cast<const MinimapSize_ *>(minimapSizesAddress);
    const MinimapSize_ *SizeEntry = &Sizes[state];
    return SizeEntry;
}

}
