// The functions of this header read the state of keyboard keys from Windows, for the mod hotkeys.
#pragma once

#include <windows.h>

namespace keyboard {

constexpr int keyDownBit = 0x8000;        // `GetAsyncKeyState` bit set while the key is down


// `keyboard::isKeyDown` tells whether the key with the Windows virtual-key code `key` is down at
// the time of the call.
inline bool isKeyDown(int key) {
    bool isDown = (GetAsyncKeyState(key) & keyDownBit) != 0;
    return isDown;
}


// `keyboard::isNewPress` tells whether `key` went down since the previous call with the same
// `wasDown`, one per key, where it stores the key state: a held key counts as one press.
inline bool isNewPress(int key, bool &wasDown) {
    bool isDown = keyboard::isKeyDown(key);
    bool isNew = isDown && !wasDown;
    wasDown = isDown;
    return isNew;
}

}
