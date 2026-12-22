# Mouse and keyboard input

This file covers the mouse object, the DirectInput mouse device, the mouse button tests, the cursor position and area, and the key handler of the interface. The border rotation of the camera is in [camera.md](camera.md#rotation). See [README.md](README.md) for the conventions.

## Mouse object (`[0x69b694]`)

| Offset | Meaning |
|---|---|
| `+0` | flag; the full device state is read only once, after it is set |
| `+2`, `+3` | select button and order button in the last frame |
| `+4` to `+7` | flags that also make the button tests true |
| `+8`, `+0xc`, `+0x10`, `+0x14` | cursor area: left, top, right, bottom |
| `+0x18`, `+0x1c`, `+0x20` | raw totals of the x, y and wheel motion |
| `+0x24`, `+0x25` | order button and select button now |
| `+0x28`, `+0x2c` | cursor position in pixels |
| `+0x30` | wheel direction of this frame, byte: 1 when the wheel total `+0x20` grew (wheel up), 2 when it shrank, 0 without a wheel move; 0 also while `+0x3c` is 0 or the option byte `[[0x69b69c]+0x48]+0x19` is set. 0x4c2bd0 tests the value 1 and 0x4c2be0 the value 2 |
| `+0x34` | mouse sensitivity, float |
| `+0x3d` | compared with `+1`; when they differ, buttons 0 and 1 are swapped. The mouse update also swaps the two wheel directions of `+0x30` while it is set |

* The mouse update (**0x418fc0**, thiscall: mouse object; called each frame through 0x41f670 from the main loop 0x4018a0) reads the buffered events of the DirectInput device (`[0x69b690]`, `IDirectInputDevice7`, data format `DIMOUSESTATE2`; `GetDeviceData` at vtable `+0x28`): motion x (`dwOfs` 0), y (4), wheel (8), and buttons 0 and 1 (`0xc`, `0xd`). Events of button 2, the middle button, fall to the default case, so the game never reads the middle button. `GetDeviceState` (vtable `+0x24`, 0x14 bytes) is read only once.
* The cursor position grows by the motion times the sensitivity, cut to whole pixels, and stays inside the cursor area. A copy goes to `[0x6a8094]+0x1a48`/`+0x1a4c`.
* `DIMouse` is at 0x418ba0.
* Wheel readers. The list update (0x467460, slot 0 of the list vtable 0x611af0) moves the list selection by one item in each frame with a wheel direction at `+0x30`, but only while the list byte `+0x6c` is set. In the load menu (`CHANGEGAME.TXT`), the handlers of `ID_GAMELIST` (0x47c080), `ID_MISSIONLIST` (0x47c6e0) and `ID_CUSTOMCAMPAIGNLIST` (0x47b770) clear that byte, and the handler of `ID_CUSTOMMISSIONLIST` (0x47ad60) sets it to 1. The option slider update (0x462b30) reads only the cursor and the button. In the decompiled code, the only other readers of `+0x30` are the two wheel tests (0x4c2bd0, 0x4c2be0). TODO: confirm that no other code reads it.
* Button tests (thiscall on the input object `interfaceInput`, no other arguments; true when the event happened in this frame or its flag is set): order button down 0x4c2b50, up 0x4c2b80, held 0x4c2bc0; select button down 0x4c2af0, up 0x4c2b20, held 0x4c2bb0. The select button opens selection boxes and the order button starts orders, so the select button is *inferred* to be the left button and the order button the right one. Seen in game: a left click on empty ground made the select button tests true.
* The cursor setter (**0x4c2aa0**, stdcall: x, y) moves the cursor through a mouse function (0x419300).
* The cursor area function (**0x419330**, thiscall: mouse object, left, top, right, bottom) sets the area and confines the Windows cursor to one pixel at the window center; the game draws its own cursor. The drop mode confines the cursor to the minimap with 0x4c2c00.
* Seen in game: `GetDeviceState` on the game's device reports the middle button, although the update ignores its events.

## Keyboard

* The key handler of the normal mode (**0x4d04d0**) handles the hotkeys: the keys 1 to 0 select a group (0x4b8520), Ctrl with a number assigns one (0x4b8470), and the dropship hotkeys drop dropship i at the first zone of the minimap list (0x4b8b30). Its full key map: TODO: confirm.
* The key and joystick camera (0x4b0060) fills the pending camera move through 0x4c0f40 (see [camera.md](camera.md)).
* The keyboard setup `Key::Create` (0x41f7b0) asks for the DirectInput keyboard in foreground mode (`DISCL_FOREGROUND`). When another window is in front of the game window at the start, the `Acquire` call fails, and the game quits. The `jne` (`75 17`, at 0x41f91e) after that call is taken on success. The key poll (0x41fa50) acquires the keyboard again later.
