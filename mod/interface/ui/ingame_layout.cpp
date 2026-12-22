// This file places the in-game interface again after the interface scale changes during a
// mission. The game reads the layout size (renderer getters 0x4294b0 and 0x430140) again in
// each frame for drawing, but it places the widgets only once: in `IngameInterface::Init`
// (0x4a98b0), the minimap constructor (0x4c8890), `CL_Squad::SetupIGComponents` (0x4c64f0) and
// the button adders (0x4b5540, 0x4b5850, 0x4ae660). The functions below repeat those
// placements, with the formulas read from the disassembly. Positions are in layout pixels, with
// the y coordinate growing downward.

#include "mod.h"
#include "interface.h"
#include "interface_internal.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_camera.h"
#include "gc_interface.h"
#include "gc_sessions.h"

using namespace std;

namespace {

// `centerWidget` places `widget`, if not null, at `y` and centered on a layout `width` wide.
// Integer `/` truncates toward zero like the game division (`cdq; sub; sar`), for the same pixel.
void centerWidget(void *widget, int width, int y) {
    if (widget)
        gc::setIngameWidgetPosition(widget, (width - gc::getIngameWidth(widget)) / 2, y);
}


// `placeMinimap` updates the small and large map positions of the minimap, moves it to the
// position of its current state, and places the two buttons that switch between the states.
void placeMinimap(void *gameInterface, int width, int height) {
    void *minimap = gc::readPointer(gameInterface, gc::interfaceMinimap);
    if (!minimap)
        return;

    int *smallMapPos = gc::getMinimapPositionSlot(minimap, gc::minimapStateSmall);
    int *largeMapPos = gc::getMinimapPositionSlot(minimap, gc::minimapStateLarge);
    smallMapPos[0] = gc::smallMinimapX;
    smallMapPos[1] = height - gc::smallMinimapBottomGap;
    largeMapPos[0] = (width - gc::largeMinimapWidth) / 2;
    largeMapPos[1] = gc::largeMinimapY;

    // TODO: confirm what the minimap's own `SetPosition` adds to the base one called below.
    int *currentPos = gc::getMinimapPositionSlot(minimap, gc::readInt(minimap, gc::minimapState));
    gc::storeWidgetPosition(minimap, currentPos[0], currentPos[1]);

    // As in `IngameInterface::Init`, each button touches a corner of the map it switches from.
    void *largeMapButton = gc::readPointer(gameInterface, gc::interfaceLargeMapButton);
    if (largeMapButton) {
        int x = smallMapPos[0] + gc::getMinimapWidth(minimap, gc::minimapStateSmall);
        int y = smallMapPos[1] - gc::getIngameHeight(largeMapButton);
        gc::setIngameWidgetPosition(largeMapButton, x, y);
    }
    void *smallMapButton = gc::readPointer(gameInterface, gc::interfaceSmallMapButton);
    if (smallMapButton) {
        int y = largeMapPos[1] + gc::getMinimapHeight(minimap, gc::minimapStateLarge);
        int x = largeMapPos[0] - gc::getIngameWidth(smallMapButton);
        gc::setIngameWidgetPosition(smallMapButton, x, y);
    }
}


// `placeEscapeMenu` places the buttons of the menu that Esc opens during a mission: a column
// centered horizontally that starts a gap below a quarter of the layout height.
void placeEscapeMenu(void *gameInterface, int width, int height) {
    void *optionsButton = gc::readPointer(gameInterface, gc::interfaceOptionsButton);
    void *resumeButton = gc::readPointer(gameInterface, gc::interfaceResumeButton);
    void *exitButton = gc::readPointer(gameInterface, gc::interfaceExitButton);
    void *confirmButton = gc::readPointer(gameInterface, gc::interfaceConfirmButton);
    void *yesButton = gc::readPointer(gameInterface, gc::interfaceYesButton);
    void *noButton = gc::readPointer(gameInterface, gc::interfaceNoButton);

    bool hasColumn =
        (optionsButton != nullptr) && (resumeButton != nullptr) && (exitButton != nullptr);
    bool hasConfirmation =
        (confirmButton != nullptr) && (yesButton != nullptr) && (noButton != nullptr);
    if (!hasColumn || !hasConfirmation)
        return;

    // As in `IngameInterface::Init`, exit and confirmation share a row below the resume button.
    centerWidget(optionsButton, width, height / 4 + gc::optionsButtonTopGap);
    int optionsBottom =
        gc::readInt(optionsButton, gc::ingameWidgetY) + gc::getIngameHeight(optionsButton);
    centerWidget(resumeButton, width, optionsBottom);
    int resumeBottom =
        gc::readInt(resumeButton, gc::ingameWidgetY) + gc::getIngameHeight(resumeButton);
    centerWidget(exitButton, width, resumeBottom);
    centerWidget(confirmButton, width, resumeBottom);

    int confirmBottom =
        gc::readInt(confirmButton, gc::ingameWidgetY) + gc::getIngameHeight(confirmButton);
    int yesX = (width - gc::getIngameWidth(yesButton) - gc::getIngameWidth(noButton)) / 2;
    gc::setIngameWidgetPosition(yesButton, yesX, confirmBottom);
    gc::setIngameWidgetPosition(
        noButton, gc::readInt(yesButton, gc::ingameWidgetX) + gc::getIngameWidth(yesButton),
        gc::readInt(yesButton, gc::ingameWidgetY));
}


// `placeCornerWidgets` places the widgets at the layout corners: the two charge widgets at the
// bottom right, the "next" button at the top right, and the countdown at the top or bottom left.
void placeCornerWidgets(void *gameInterface, int width, int height) {
    void *lowerCharge = gc::readPointer(gameInterface, gc::interfaceLowerCharge);
    void *upperCharge = gc::readPointer(gameInterface, gc::interfaceUpperCharge);
    if (lowerCharge) {
        gc::setIngameWidgetPosition(lowerCharge, width - gc::chargeRightGap,
                                    height - gc::lowerChargeBottomGap);
    }
    if (upperCharge) {
        gc::setIngameWidgetPosition(upperCharge, width - gc::chargeRightGap,
                                    height - gc::upperChargeBottomGap);
    }

    void *nextButton = gc::readPointer(gameInterface, gc::interfaceNextButton);
    if (nextButton) {
        int x = width - gc::nextButtonGap - gc::getIngameWidth(nextButton);
        gc::setIngameWidgetPosition(nextButton, x, gc::nextButtonGap);
    }
    void *countdown = gc::readPointer(gameInterface, gc::interfaceCountdown);
    if (countdown) {
        bool isTop = gc::readInt(countdown, gc::ingameWidgetY) == gc::countdownTopY;
        gc::placeCountdown(gameInterface, isTop);
    }
}


// `placeCenteredWidgets` centers the feedback text, the tooltip, the chat box, and the team info
// horizontally, so that a shown text does not wait for the game's centering (0x4b5ba0, 0x4b5c30).
void placeCenteredWidgets(void *gameInterface, int width) {
    void *feedbackText = gc::readPointer(gameInterface, gc::interfaceFeedbackText);
    void *tooltip = gc::readPointer(gameInterface, gc::interfaceTooltip);
    void *chatBox = gc::readPointer(gameInterface, gc::interfaceChatBox);
    void *teamInfo = gc::readPointer(gameInterface, gc::interfaceTeamInfo);

    if (feedbackText)
        centerWidget(feedbackText, width, gc::readInt(feedbackText, gc::ingameWidgetY));
    if (tooltip)
        centerWidget(tooltip, width, gc::readInt(tooltip, gc::ingameWidgetY));
    centerWidget(chatBox, width, gc::chatBoxY);
    if (teamInfo)
        gc::setIngameWidgetPosition(teamInfo, (width - gc::teamInfoWidth) / 2, gc::teamInfoY);
}


// `placeExtraButtons` moves each extra button that exists to its place in the game table,
// with x measured from the layout right edge.
void placeExtraButtons(void *gameInterface, int width) {
    void *const *buttons = gc::getPointerArray(gameInterface, gc::interfaceExtraButtons);
    const int *offsets = gc::getExtraButtonOffsets();
    for (int i = 0; i < gc::extraButtonCount; i++) {
        int xIndex = 2 * i;
        if (buttons[i])
            gc::setIngameWidgetPosition(buttons[i], width + offsets[xIndex], offsets[xIndex + 1]);
    }
}


// `placeSquadIcons` moves the icon of each client squad `dy` pixels downward, because
// `CL_Squad::SetupIGComponents` (0x4c64f0) places it a fixed gap above the layout bottom.
void placeSquadIcons(void *gameInterface, int dy) {
    const void *node = gc::readPointer(gameInterface, gc::interfaceSquadList);
    while (node) {
        const void *squad = gc::readPointer(node, gc::nodeObject);
        void *icon = gc::readPointer(squad, gc::clientSquadIcon);
        if (icon) {
            gc::setIngameWidgetPosition(icon, gc::readInt(icon, gc::ingameWidgetX),
                                        gc::readInt(icon, gc::ingameWidgetY) + dy);
        }
        node = gc::readPointer(node, gc::nodeNext);
    }
}


// `findHeightChange` returns `height` minus the layout height that the widgets were placed
// for, or 0 without a lower charge widget.
int findHeightChange(const void *gameInterface, int height) {
    // A height stored by the mod would be lost when the core reloads during a mission.
    const void *lowerCharge = gc::readPointer(gameInterface, gc::interfaceLowerCharge);
    if (!lowerCharge)
        return 0;
    int placedHeight = gc::readInt(lowerCharge, gc::ingameWidgetY) + gc::lowerChargeBottomGap;
    int heightChange = height - placedHeight;
    return heightChange;
}

}        // --------------------- END namespace ---------------------


// `layout::placeWidgets` places the widgets and the camera viewport of `gameInterface`
// again for a layout `width` by `height`, with the game placement formulas.
void layout::placeWidgets(void *gameInterface, int width, int height) {
    // The height change is read before `placeCornerWidgets` moves the lower charge widget.
    int heightChange = findHeightChange(gameInterface, height);

    // The camera viewport covers the whole layout, as the camera constructor (0x4c07f0) sets it.
    void *camera = gc::getFieldAddress(gameInterface, gc::interfaceCamera);
    gc::setViewport(camera, 0, 0, width, height);

    placeMinimap(gameInterface, width, height);

    // The taskbar `SetPosition` (0x4cc490) places the children from the layout size alone.
    void *taskbar = gc::readPointer(gameInterface, gc::interfaceTaskbar);
    if (taskbar)
        gc::setIngameWidgetPosition(taskbar, width / 2, height / 2);

    placeEscapeMenu(gameInterface, width, height);
    placeCornerWidgets(gameInterface, width, height);
    placeCenteredWidgets(gameInterface, width);
    placeExtraButtons(gameInterface, width);
    placeSquadIcons(gameInterface, heightChange);
    mod::writeLog("ingame_layout: ui scale: in-game interface placed for %dx%d", width, height);
}
