// Middle button rotation: while the middle mouse button is held, mouse movement turns the camera
// as the screen borders did in the base game, and the cursor stays where the button went down.
// The hook replaces the game's border rotation, and the screen borders therefore no longer turn
// the camera.
//
// The gc.exe addresses and stolen byte counts are in the gc_*.h headers (mod/game/), and the
// numbers below are byte offsets in game objects.

#include <stdbool.h>
#include <stdint.h>

#include "mod.h"
#include "interface.h"
#include "game_object.h"
#include "gc_camera.h"
#include "gc_input.h"
#include "gc_interface.h"

#define STDCALL __attribute__((stdcall))

// The game's border rotation (`BORDER_ROTATION_ADDRESS`) is a method of the game interface
// without arguments. The interface input handler runs it at each frame while no selection box is
// open. It changes the yaw at the left and right borders and the pitch at the top and bottom
// borders. Its rates (`YAW_RATE_ADDRESS`, `PITCH_RATE_ADDRESS`, angle per second) follow the
// rotation speed option of the game. The camera lies inside the game interface.

// Each pixel of mouse movement turns the camera as far as the border rotation does in this many
// seconds; only the rotation speed option of the game scales the turn. At the default rotation
// rate, a full turn takes about 1750 pixels. TODO: confirm how this value was chosen.
#define ROTATION_SECONDS_PER_PIXEL 0.0018f

// DirectInput mouse device of the game. `GET_DEVICE_STATE_OFFSET` is the byte offset of
// `GetDeviceState` in its vtable (slot 9).
#define GET_DEVICE_STATE_OFFSET 0x24
#define MIDDLE_BUTTON_INDEX 2
#define BUTTON_DOWN_BIT 0x80
#define MOUSE_BUTTON_COUNT 8

// Same layout as DirectInput's `DIMOUSESTATE2`.
typedef struct {
    int32_t x_motion;
    int32_t y_motion;
    int32_t wheel_motion;
    uint8_t buttons[MOUSE_BUTTON_COUNT];
} MouseState;

typedef void(THISCALL *TurnCameraFunction)(void *camera, float angle);
typedef void(STDCALL *SetCursorFunction)(int x, int y);
typedef long(STDCALL *GetDeviceStateFunction)(void *device, unsigned long size, void *state);

// `is_rotating` is set while the middle button is held. The held cursor position is where the
// button went down, and the cursor goes back there after each turn.
static bool is_rotating;
static int held_cursor_x;
static int held_cursor_y;


// `is_middle_button_down` reads the DirectInput mouse state, and returns false when the game has
// no mouse device or the read fails.
static bool is_middle_button_down(void) {
    void *device = gc_read_pointer((const void *)MOUSE_DEVICE_POINTER_ADDRESS, 0);
    if (!device)
        return false;
    const void *vtable = gc_read_pointer(device, 0);
    GetDeviceStateFunction get_state = gc_read_pointer(vtable, GET_DEVICE_STATE_OFFSET);
    MouseState state;

    // `GetDeviceState` returns 0 (`DI_OK`) on success.
    if (get_state(device, sizeof state, &state) != 0)
        return false;
    return (state.buttons[MIDDLE_BUTTON_INDEX] & BUTTON_DOWN_BIT) != 0;
}


// `get_camera` returns the camera embedded in the game interface.
static void *get_camera(void *game_interface) {
    return &((uint8_t *)game_interface)[INTERFACE_CAMERA];
}


// `turn_camera` turns the camera for a mouse movement in pixels: horizontal movement around the
// vertical axis, and vertical movement as a tilt. Axes that the game locks stay as they are.
static void turn_camera(void *game_interface, int x_pixels, int y_pixels) {
    void *camera = get_camera(game_interface);
    bool is_yaw_allowed = gc_read_byte((const void *)YAW_ALLOWED_ADDRESS, 0);
    if (x_pixels != 0 && is_yaw_allowed) {
        float rate = gc_read_float((const void *)YAW_RATE_ADDRESS, 0);
        TurnCameraFunction turn_yaw = (TurnCameraFunction)TURN_YAW_ADDRESS;
        turn_yaw(camera, (float)x_pixels * rate * ROTATION_SECONDS_PER_PIXEL);
    }
    bool is_pitch_allowed = gc_read_byte((const void *)PITCH_ALLOWED_ADDRESS, 0);
    if (y_pixels != 0 && is_pitch_allowed) {
        float rate = gc_read_float((const void *)PITCH_RATE_ADDRESS, 0);
        TurnCameraFunction turn_pitch = (TurnCameraFunction)TURN_PITCH_ADDRESS;
        turn_pitch(camera, (float)y_pixels * rate * ROTATION_SECONDS_PER_PIXEL);
    }
}


// `hook_border_rotation` replaces the game's border rotation. While the middle button is held, it
// turns the camera by the cursor movement since the last call, then puts the cursor back.
static void THISCALL hook_border_rotation(void *game_interface) {
    if (!is_middle_button_down()) {
        is_rotating = false;
        return;
    }

    // The first call of a hold only records where the cursor is.
    const void *mouse = gc_read_pointer((const void *)MOUSE_POINTER_ADDRESS, 0);
    int cursor_x = gc_read_int(mouse, MOUSE_CURSOR_X);
    int cursor_y = gc_read_int(mouse, MOUSE_CURSOR_Y);
    if (!is_rotating) {
        is_rotating = true;
        held_cursor_x = cursor_x;
        held_cursor_y = cursor_y;
        return;
    }

    turn_camera(game_interface, cursor_x - held_cursor_x, cursor_y - held_cursor_y);
    SetCursorFunction set_cursor = (SetCursorFunction)SET_CURSOR_ADDRESS;
    set_cursor(held_cursor_x, held_cursor_y);
}


// `middle_rotate_install_hook` installs the hook. The hook never calls the game's border
// rotation, and the trampoline only shows whether the install worked.
void middle_rotate_install_hook(InstallHookFunction install_hook) {
    is_rotating = false;
    void *trampoline = install_hook(BORDER_ROTATION_ADDRESS, BORDER_ROTATION_STOLEN_BYTES,
                                    (const void *)hook_border_rotation);
    if (!trampoline)
        mod_write_log("middle_rotate: hook of the border rotation failed: the middle button does "
                      "not turn the camera");
}
