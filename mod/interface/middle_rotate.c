// Middle button rotation: while the middle mouse button is held, mouse movement turns the camera
// as the screen borders did in the base game, and the cursor stays where the button went down.
// The hook replaces the game's border rotation, which therefore no longer turns the camera.
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects. `BORDER_ROTATION_STOLEN_BYTES` is the length of the whole instructions that the
// hook overwrites at its address.

#include <stdbool.h>
#include <stdint.h>

#include "mod.h"
#include "game_object.h"
#include "sim.h"

#define THISCALL __attribute__((thiscall))
#define STDCALL __attribute__((stdcall))

// Border rotation: a method of the game interface without arguments, which the interface input
// handler runs at each frame while no selection box is open. It changes the yaw at the left and
// right borders and the pitch at the top and bottom borders, at the rotation rates below.
#define BORDER_ROTATION_ADDRESS 0x4b6a80
#define BORDER_ROTATION_STOLEN_BYTES 7

// Camera inside the game interface, and the camera methods that turn it by an angle.
#define INTERFACE_CAMERA 0x1c4
#define TURN_YAW_ADDRESS 0x4c23b0             // around the vertical axis
#define TURN_PITCH_ADDRESS 0x4c2330           // tilt up or down

// Border rotation rates, which follow the rotation speed option of the game, and the camera locks.
#define YAW_RATE_ADDRESS 0x6e6138             // angle per second
#define PITCH_RATE_ADDRESS 0x6e613c           // angle per second
#define IS_YAW_UNLOCKED_ADDRESS 0x67d0c6
#define IS_PITCH_UNLOCKED_ADDRESS 0x67d0c5

// Each pixel of mouse movement turns the camera as far as the border rotation does in this many
// seconds, before the sensitivity factor. At sensitivity 1 and the default rotation rate, a full
// turn takes about 1750 pixels. TODO: confirm how this value was chosen.
#define ROTATION_SECONDS_PER_PIXEL 0.0018f

// Game mouse object: the cursor position, and the function that moves the cursor.
#define MOUSE_OBJECT_POINTER_ADDRESS 0x69b694
#define MOUSE_CURSOR_X 0x28
#define MOUSE_CURSOR_Y 0x2c
#define SET_CURSOR_ADDRESS 0x4c2aa0

// DirectInput mouse device of the game. `GET_DEVICE_STATE_OFFSET` is the byte offset of
// `GetDeviceState` in its vtable (slot 9).
#define MOUSE_DEVICE_POINTER_ADDRESS 0x69b690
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

// The `middlerotate_sensitivity` factor from gcmod.ini.
static float sensitivity;

// `is_rotating` is set while the middle button is held. The held cursor position is where the
// button went down, and the cursor goes back there after each turn.
static bool is_rotating;
static int held_cursor_x;
static int held_cursor_y;


// `is_middle_button_down` reads the DirectInput mouse state, and returns false when the game has
// no mouse device or the read fails.
static bool is_middle_button_down(void) {
    void *device = read_pointer((const void *)MOUSE_DEVICE_POINTER_ADDRESS, 0);
    if (!device)
        return false;
    const void *vtable = read_pointer(device, 0);
    GetDeviceStateFunction get_state = read_pointer(vtable, GET_DEVICE_STATE_OFFSET);
    MouseState state;

    // `GetDeviceState` returns 0 (`DI_OK`) on success.
    if (get_state(device, sizeof state, &state) != 0)
        return false;
    return (state.buttons[MIDDLE_BUTTON_INDEX] & BUTTON_DOWN_BIT) != 0;
}


// `get_camera` returns the camera, which is embedded in the game interface.
static void *get_camera(void *game_interface) {
    return &((uint8_t *)game_interface)[INTERFACE_CAMERA];
}


// `turn_camera` turns the camera for a mouse movement in pixels: horizontal movement around the
// vertical axis, and vertical movement as a tilt. Axes that the game locks stay as they are.
static void turn_camera(void *game_interface, int x_pixels, int y_pixels) {
    void *camera = get_camera(game_interface);
    float seconds_per_pixel = ROTATION_SECONDS_PER_PIXEL * sensitivity;
    bool is_yaw_unlocked = read_byte((const void *)IS_YAW_UNLOCKED_ADDRESS, 0);
    if (x_pixels != 0 && is_yaw_unlocked) {
        float rate = read_float((const void *)YAW_RATE_ADDRESS, 0);
        TurnCameraFunction turn_yaw = (TurnCameraFunction)TURN_YAW_ADDRESS;
        turn_yaw(camera, x_pixels * rate * seconds_per_pixel);
    }
    bool is_pitch_unlocked = read_byte((const void *)IS_PITCH_UNLOCKED_ADDRESS, 0);
    if (y_pixels != 0 && is_pitch_unlocked) {
        float rate = read_float((const void *)PITCH_RATE_ADDRESS, 0);
        TurnCameraFunction turn_pitch = (TurnCameraFunction)TURN_PITCH_ADDRESS;
        turn_pitch(camera, y_pixels * rate * seconds_per_pixel);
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
    const void *mouse = read_pointer((const void *)MOUSE_OBJECT_POINTER_ADDRESS, 0);
    int cursor_x = read_int(mouse, MOUSE_CURSOR_X);
    int cursor_y = read_int(mouse, MOUSE_CURSOR_Y);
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


// `install_middle_rotate_hook` installs the hook when the `middlerotate` switch is on. The hook
// never calls the game's border rotation, and the trampoline only shows whether the install
// worked.
void install_middle_rotate_hook(InstallHookFunction install_hook, const ModConfig *config) {
    if (!is_middle_rotate_on)
        return;
    sensitivity = config->middle_rotate_sensitivity;
    is_rotating = false;
    void *trampoline = install_hook(BORDER_ROTATION_ADDRESS, BORDER_ROTATION_STOLEN_BYTES,
                                    (const void *)hook_border_rotation);
    if (!trampoline)
        write_log("hook of the border rotation failed: "
                  "the middle button does not turn the camera");
}
