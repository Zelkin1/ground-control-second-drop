# gc_input.h

This header holds the gc.exe addresses of the mouse and keyboard functions and data, the field offsets in the game mouse object, in bytes from the object start, and typed wrappers that call those functions and read that data.

- `IDirectInputDevice7A`: DirectInput mouse device of `gc::mouseDevicePointerAddress`, defined in dinput.h. The declaration keeps windows.h and the `DIRECTINPUT_VERSION` choice out of this header.

- Mouse functions (docs/game/input.md, section 'Mouse object'):
  - `setMouseAreaAddress`: limits the cursor to a rectangle
  - `setCursorAddress`: moves the cursor
- Tests of whether a mouse button was released:
  - `selectButtonReleasedAddress`: test of the select button
  - `orderButtonReleasedAddress`: test of the order button

- `SetMouseAreaFunction` is the call form of `setMouseAreaAddress`, on the game mouse object, with the rectangle edges in layout pixels, the units of the renderer size.

- `ButtonTestFunction` is the call form of the button release tests, on the input object of the interface (`interfaceInput`). Both set the whole `EAX` register to 1 for released and 0 else.

- `keyCreateAcquireJumpAddress`: the keyboard setup `Key::Create` (0x41f7b0) acquires the DirectInput keyboard. Its 2-byte `jne` at this address is taken on `Acquire` success (docs/game/input.md, section 'Keyboard').
- `keyCreateAcquireJumpCode`: `jne` past the game exit
- `mouseDevicePointerAddress`: pointer to the DirectInput mouse device
- Arrays of one byte per DirectInput key code:
  - `keyEventsAddress`: key events
  - `previousKeyStatesAddress`: key states of the previous frame
  - `keyStatesAddress`: key states of the current frame
- `keyBlockAddress`: the game key handlers skip all keys while this int is set (TODO: confirm: chat text input).
- Key bindings, 16-bit key codes in the key binding table:
  - `forceFireKeyBindingAddress`: binding of the force fire key
  - `rangeKeyBindingAddress`: binding of the range key
- `gameRangeKeyCode`: default range key: DirectInput code of R
- `mousePointerAddress`: pointer to the game mouse object
- Fields of the game mouse object (docs/game/input.md, section 'Mouse object'):
  - `mouseCursorX`: x coordinate of the cursor, in pixels
  - `mouseCursorY`: y coordinate of the cursor, in pixels
  - `mouseWheelDirection`: wheel direction byte of the current frame: 0 (no wheel move), `wheelUp`, or `wheelDown`
- `wheelUp`, `wheelDown`: values of `mouseWheelDirection`

- `SetCursorFunction` is the call form of `setCursorAddress`; `x` and `y` are the cursor position in pixels, as in `mouseCursorX` and `mouseCursorY`.

- `gc::isOrderButtonReleased` tells whether the order button was released in the current frame; `input` is the input object of the interface (`interfaceInput`).

- `gc::isSelectButtonReleased` tells whether the select button was released in the current frame; `input` is the input object of the interface (`interfaceInput`).

- `gc::setCursor` moves the game cursor to (`x`, `y`), in pixels as in `mouseCursorX`.

- `gc::setMouseArea` limits the cursor of the mouse object `mouse` to the given edges, in layout pixels (the units of the renderer size), and centers the hidden Windows cursor in the window.

- `gc::readForceFireKeyCode` returns the DirectInput key code bound to force fire.

- `gc::areKeysBlocked` tells whether the game key handlers skip all keys.

- `gc::getKeyEvents` returns the key event bytes, one per DirectInput key code; the game key handlers count a nonzero byte as a key press (TODO: confirm what sets a byte).

- `gc::getKeyStates` returns the key states of the current frame, one byte per DirectInput key code, nonzero for a held key.

- `gc::getPreviousKeyStates` returns the key states of the previous frame, laid out as those of `gc::getKeyStates`.

- `gc::readMouse` returns the game mouse object, read from its game global at each call.

- `gc::readMouseDevice` returns the DirectInput mouse device of the game.

- `gc::getRangeKeySlot` returns the slot of the range key binding, a 16-bit DirectInput key code that the caller may overwrite.
