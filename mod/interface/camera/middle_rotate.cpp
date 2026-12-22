// Middle button rotation: while the middle mouse button is held, mouse movement turns the camera
// as the screen borders did in the base game, and the cursor is put back where the button went
// down.
// The hook replaces the game's border rotation, so that the screen borders no longer turn the
// camera. The hook runs where the game calls its border rotation (`gc::borderRotationAddress`):
// at each frame while no selection box is open (docs/game/camera.md, section 'Rotation').
//
// The gc.exe addresses, stolen byte counts, and game object field offsets are in the gc_*.h
// headers (mod/game/).

// DirectInput 7, as used by the game's mouse device (docs/game/input.md, section 'Mouse object').
#define DIRECTINPUT_VERSION 0x0700
#include <dinput.h>

#include "mod.h"
#include "interface.h"
#include "game_object.h"
#include "gc_camera.h"
#include "gc_input.h"
#include "gc_interface.h"

using namespace std;

namespace {

// Turn per pixel of mouse movement, as a duration of border rotation.
constexpr float rotationSecPerPixel = 0.0018f;        // TODO: confirm how it was chosen
// Middle button index in `DIMOUSESTATE2::rgbButtons`, and the bit set while a button is down.
constexpr int middleButtonIndex = 2;
constexpr int buttonDownBit = 0x80;

// The middle button hold, stored from one hook call to the next.
struct ButtonHold_ {
    bool isActive = false;            // the middle button was down at the previous hook call
    bool isHookCalled = false;        // the hook ran since the end of the previous frame
    int cursorX = 0;                  // cursor position where the button went down, in pixels
    int cursorY = 0;
};

constinit ButtonHold_ ButtonHold;


// `isMiddleButtonDown` reads the middle button from the DirectInput mouse, or returns false on
// failure. The game's mouse object has no middle button (docs/game/input.md, 'Mouse object').
bool isMiddleButtonDown() {
    IDirectInputDevice7A *MouseDevice = gc::readMouseDevice();
    if (!MouseDevice)
        return false;

    DIMOUSESTATE2 MouseState;
    if (MouseDevice->GetDeviceState(sizeof MouseState, &MouseState) != DI_OK)
        return false;

    bool isDown = (MouseState.rgbButtons[middleButtonIndex] & buttonDownBit) != 0;
    return isDown;
}


// `turnCamera` turns the camera for a mouse movement in pixels: horizontal movement around the
// vertical axis, and vertical movement as a tilt. Axes that the game locks are not turned.
void turnCamera(void *gameInterface, int xPixels, int yPixels) {
    void *camera = gc::getFieldAddress(gameInterface, gc::interfaceCamera);

    if (xPixels != 0 && gc::isYawAllowed())
        gc::turnYaw(camera, xPixels * gc::readYawRadPerSec() * rotationSecPerPixel);
    if (yPixels != 0 && gc::isTiltAllowed())
        gc::turnTilt(camera, yPixels * gc::readTiltRadPerSec() * rotationSecPerPixel);
}


// `hookBorderRotation` replaces the game's border rotation. While the middle button is held, it
// turns the camera by the cursor movement since the previous call, then puts the cursor back.
void __thiscall hookBorderRotation(void *gameInterface) {
    ButtonHold.isHookCalled = true;
    if (!isMiddleButtonDown()) {
        ButtonHold.isActive = false;
        return;
    }
    const void *mouse = gc::readMouse();

    int x = gc::readInt(mouse, gc::mouseCursorX);
    int y = gc::readInt(mouse, gc::mouseCursorY);

    // The first call of a hold only records where the cursor is.
    if (!ButtonHold.isActive) {
        ButtonHold.isActive = true;
        ButtonHold.cursorX = x;
        ButtonHold.cursorY = y;
        return;
    }
    turnCamera(gameInterface, x - ButtonHold.cursorX, y - ButtonHold.cursorY);
    gc::setCursor(ButtonHold.cursorX, ButtonHold.cursorY);
}

}        // --------------------- END namespace ---------------------


// `middle_rotate::noteFrame` ends the hold when the hook did not run in the current frame, because
// the game skips the border rotation while a selection box is open and outside a mission.
void middle_rotate::noteFrame() {
    if (!ButtonHold.isHookCalled)
        ButtonHold.isActive = false;
    ButtonHold.isHookCalled = false;
}


// `middle_rotate::installHook` installs the hook. The hook never calls the game's border
// rotation, and the trampoline only shows whether the install worked.
void middle_rotate::installHook(api::InstallHookFunction installGameHook) {
    if (!mod::installTypedHook<hookBorderRotation>(installGameHook, gc::borderRotationAddress,
                                                   gc::borderRotationStolenBytes))
        mod::writeLog("middle_rotate: hook of the border rotation failed: the middle button does "
                      "not turn the camera");
}
