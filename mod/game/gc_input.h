#ifndef GC_INPUT_H
#define GC_INPUT_H

// This header holds the gc.exe addresses of the mouse and keyboard functions and data, and the
// field offsets in the game mouse object, in bytes from the object start.

// Game functions: `SET_MOUSE_AREA_ADDRESS` keeps the cursor inside a rectangle in layout pixels,
// `SET_CURSOR_ADDRESS` moves the cursor, and the two button functions tell whether the select or
// order mouse button was released.
#define SET_MOUSE_AREA_ADDRESS 0x419330
#define SET_CURSOR_ADDRESS 0x4c2aa0
#define SELECT_BUTTON_RELEASED_ADDRESS 0x4c2b20
#define ORDER_BUTTON_RELEASED_ADDRESS 0x4c2b80

// The keyboard setup `Key::Create` (0x41f7b0) acquires the DirectInput keyboard. The 2-byte `jne`
// at this address follows the Acquire call and jumps to the success path when the call succeeds.
#define KEY_CREATE_ACQUIRE_JUMP_ADDRESS 0x41f91e

// The DirectInput mouse device of the game, and the keyboard arrays, one byte per DirectInput key
// code: the key events, and the key states of the last frame and of this frame. The game key
// handlers skip all keys while the int at `KEY_BLOCK_ADDRESS` is set (TODO: confirm: chat text
// input). The force-fire key and the range key are 16-bit key codes in the key binding table.
#define MOUSE_DEVICE_POINTER_ADDRESS 0x69b690
#define KEY_EVENTS_ADDRESS 0x69bc74
#define LAST_KEY_STATES_ADDRESS 0x69bd98
#define KEY_STATES_ADDRESS 0x69bebc
#define KEY_BLOCK_ADDRESS 0x69bfe0
#define FORCE_FIRE_KEY_ADDRESS 0x6a7f8e
#define RANGE_KEY_BINDING_ADDRESS 0x6a7fc2

// Pointer to the game mouse object, and its fields: the cursor position, and the wheel direction
// that the mouse update (0x418fc0) stores, `WHEEL_UP` or `WHEEL_DOWN`.
#define MOUSE_POINTER_ADDRESS 0x69b694
#define MOUSE_CURSOR_X 0x28
#define MOUSE_CURSOR_Y 0x2c
#define MOUSE_WHEEL_DIRECTION 0x30
#define WHEEL_UP 1
#define WHEEL_DOWN 2

#endif
